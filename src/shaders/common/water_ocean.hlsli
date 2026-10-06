#ifndef MGSVCS_WATER_OCEAN_HLSLI
#define MGSVCS_WATER_OCEAN_HLSLI

// GAME_BUILD: 1.0.15.4
// Our ocean pixel shader (ADR-0031 W1/W2/W4). Same input/output signature and Fox bindings as
// Primitive_TppFourierOceanHQ_ps (a0f7776719426909 near, 30a362a39da5b301 far without shadow), plus:
//   t20 scene colour copy taken just before the ocean (LDR, Fox tonemap + gamma)
//   t21 FFT displacement (3 cascades)   t22 FFT slopes + squared slopes (mipmapped)   t23 foam
//   t24 interaction field (ripples, obstacle foam; see water_field_cs)   b12 live settings
// Output: premultiplied colour in Fox's post-combine encoding (TppTonemap with cPSMaterial[4].xyz,
// then gamma), exactly like Fox's shader, so everything after the ocean is unchanged.

#include "water_common.hlsli"

#ifndef MGSVCS_OCEAN_SHADOW
#define MGSVCS_OCEAN_SHADOW 1
#endif

Texture2D g_foxGradient : register(t1);
Texture2D g_foxWhitecap : register(t2);
Texture2D g_foxFoamNoise : register(t3);
Texture2D g_foxNormalDetail : register(t4);
Texture2D g_foxFoam2 : register(t5);
Texture2D g_foxFog : register(t12);
Texture2D g_foxDepth : register(t13);
Texture2D g_foxShadow : register(t14);

Texture2D g_sceneCopy : register(t20);
Texture2DArray g_fftDisp : register(t21);
Texture2DArray g_fftSlope : register(t22);
Texture2DArray<float> g_fftFoam : register(t23);
Texture2D g_field : register(t24);

struct OceanIn
{
    float4 pos : SV_Position;
    float3 uvz : TEXCOORD0;     // xy = world xz / 32 (Fox), z = view distance
    float4 world : TEXCOORD1;   // xyz world position, w wind-direction attenuation
    float4 shadow : TEXCOORD2;  // xyz cascade-0 shadow position
};

struct OceanOut
{
    float4 c0 : SV_Target0;   // Fox also writes SV_Target1 (unbound); slot 1 is our marks UAV
};

// ---------------------------------------------------------------- settings with offline defaults
struct OceanSettings
{
    float intensity, chop, detail, ssr, refraction, foam, sss, glitter, clarity, shoreWidth, specBoost, caustics;
    float3 tiles;
    float time;
    bool fft, copy, field;
    int debugView;
};

OceanSettings LoadSettings()
{
    OceanSettings s;
    if (W_ONLINE)
    {
        s.intensity = g_w0.w; s.chop = g_w1.y; s.detail = g_w1.z;
        s.ssr = g_w2.x; s.refraction = g_w2.y; s.foam = g_w2.z; s.sss = g_w2.w;
        s.glitter = g_w3.x; s.clarity = max(g_w3.y, 0.5); s.shoreWidth = max(g_w3.z, 0.05); s.specBoost = g_w3.w;
        s.tiles = max(g_w4.xyz, 0.1);
        s.caustics = g_w5.y;
        s.time = W_TIME;
        s.fft = g_w7.z > 0.5; s.copy = g_w7.y > 0.5; s.field = g_w5.x > 0.5;
        s.debugView = W_DEBUG;
    }
    else
    {
        s.intensity = 1.0; s.chop = 1.0; s.detail = 0.3;
        s.ssr = 0.0; s.refraction = 0.0; s.foam = 1.0; s.sss = 1.0;
        s.glitter = 1.0; s.clarity = 8.0; s.shoreWidth = 1.5; s.specBoost = 1.0;
        s.tiles = float3(250.0, 37.0, 5.5);
        s.caustics = 0.0;
        s.time = g_mat[0].x * 40.0;   // Fox's own scrolling offset stands in for time offline
        s.fft = false; s.copy = false; s.field = false;
        s.debugView = 0;
    }
    return s;
}

// ---------------------------------------------------------------- analytic fallback waves (offline only)
void GerstnerSlope(float2 xz, float t, out float2 slope, out float height)
{
    slope = 0.0;
    height = 0.0;
    const float4 waves[6] = {
        float4(0.8, 0.6, 60.0, 0.55), float4(0.6, 0.8, 31.0, 0.30), float4(0.95, 0.3, 17.0, 0.16),
        float4(0.3, 0.95, 9.0, 0.08), float4(0.7, -0.7, 4.3, 0.035), float4(-0.2, 0.98, 2.1, 0.015) };
    [unroll]
    for (int i = 0; i < 6; ++i)
    {
        float2 d = normalize(waves[i].xy);
        float k = 2.0 * W_PI / waves[i].z;
        float w = sqrt(9.81 * k);
        float ph = k * dot(d, xz) - w * t;
        height += waves[i].w * sin(ph);
        slope += waves[i].w * k * cos(ph) * d;
    }
}

// ---------------------------------------------------------------- reflections
float3 SceneLinear(float2 uv, float3 tmParam)
{
    float3 s = g_sceneCopy.SampleLevel(g_samplerLinearClamp, uv, 0).rgb;
    return WTppTonemapInverse(WGammaDecode(s), tmParam);
}

// Screen-space reflection against Fox's scene depth (t13, no water in it). Returns rgb + hit weight.
float4 TraceSsr(float3 wp, float3 r, float viewZ, float jitter, float3 tmParam)
{
    const int kSteps = 12;
    float maxDist = clamp(viewZ * 1.5, 30.0, 300.0);
    float tPrev = 0.0;
    float2 uvHit = 0.0;
    float hit = 0.0;
    [loop]
    for (int i = 1; i <= kSteps; ++i)
    {
        float f = (float(i) - jitter) / float(kSteps);
        float t = maxDist * f * f + 0.3;
        float3 p = wp + r * t;
        float2 uv;
        float rz;
        if (!WProjectToUv(p, uv, rz) || any(uv < 0.0) || any(uv > 1.0))
        {
            break;
        }
        float d = g_foxDepth.SampleLevel(g_samplerPointClamp, uv, 0).x;
        if (d <= 0.0)
        {
            tPrev = t;
            continue;   // sky: keep marching (sky is handled by SkyRadiance)
        }
        float sz = WViewZFromDepth(d);
        float thick = max(1.5, t * 0.08);
        if (rz > sz + 0.05 && rz - sz < thick)
        {
            // binary refine between tPrev and t
            float a = tPrev;
            float b = t;
            [unroll]
            for (int j = 0; j < 4; ++j)
            {
                float m = 0.5 * (a + b);
                float2 uvm;
                float rzm;
                WProjectToUv(wp + r * m, uvm, rzm);
                float szm = WViewZFromDepth(max(g_foxDepth.SampleLevel(g_samplerPointClamp, uvm, 0).x, 1e-6));
                if (rzm > szm)
                {
                    b = m;
                    uvHit = uvm;
                }
                else
                {
                    a = m;
                }
            }
            if (all(uvHit == 0.0))
            {
                uvHit = uv;
            }
            float2 e = saturate(min(uvHit, 1.0 - uvHit) * 12.0);
            hit = e.x * e.y * saturate(1.0 - f * f);
            break;
        }
        tPrev = t;
    }
    float3 c = hit > 0.0 ? SceneLinear(uvHit, tmParam) : 0.0;
    return float4(c, hit);
}

// Sky seen in direction r. Fox draws its sky after the ocean (VERIFIED, water2_ocean_mb pre-ocean frame),
// so the scene copy has no sky. Instead: Fox's own far fog in that screen direction (the haze the sky
// fades into at the horizon) over Fox's hand-tuned sky reflection colours (palette kept).
float3 SkyRadiance(float3 r, float3 foxSkyZenith, float3 foxSkyHorizon)
{
    float up = saturate(r.y);
    float3 sky = lerp(foxSkyHorizon, foxSkyZenith, sqrt(up));
    float2 uv;
    float vz;
    WProjectToUv(g_eyepos.xyz + r * 20000.0, uv, vz);
    uv = clamp(uv, 0.002, 0.998);
    float4 fog = WFoxFog(g_foxFog, uv * g_renderInfo.xy, 20000.0);
    float haze = saturate(1.0 - up * 3.0);
    return lerp(sky, fog.rgb + sky * fog.a, haze);
}

// ---------------------------------------------------------------- main
OceanOut OceanMain(OceanIn i)
{
    OceanSettings s = LoadSettings();
    float2 pixel = i.pos.xy - 0.5;
    float viewZ = i.uvz.z;
    float3 wp = i.world.xyz;
    float3 toEye = g_eyepos.xyz - wp;
    float dist = max(length(toEye), 1e-3);
    float3 V = toEye / dist;
    float2 suv = (pixel + 0.496094) * g_renderBuffer.zw;
    float rawDepth = g_foxDepth.SampleLevel(g_samplerPointClamp, suv, 0).x;
    float sceneZ = rawDepth > 0.0 ? WViewZFromDepth(rawDepth) : 1e6;
    float3 tmParam = g_mat[4].xyz;

    // ---- sun / Fox palette (same inputs Fox uses)
    float3 L = normalize(g_objLocal[0].xyz);
    float3 sunColor = g_exposure.z * g_mat[7].xyz;
    float exposureAdapt = max(saturate(0.0001 / max(g_exposure.z, 1e-8)), 0.35);
    float3 sunDirAtm = g_mat[3].xyz;
    float dayNight = saturate((sunDirAtm.y - 0.04) * 14.0 + 1.0) + saturate(1.0 - (sunDirAtm.y + 0.24) * 14.0) * 0.5;
    dayNight *= dayNight;
#if MGSVCS_OCEAN_SHADOW
    float shadow = WFoxSunShadow(g_foxShadow, i.shadow.xyz, viewZ);
#else
    float shadow = 1.0;
#endif

    // ---- surface normal and slope variance
    // FFT textures are indexed by the UNdisplaced position (our grid VS passes it in uvz.xy; on Fox's
    // tiles uvz.xy is the world position / 32 too).
    float2 xz0 = i.uvz.xy * max(g_mat[1].w, 1.0);
    float2 slope = 0.0;
    float slopeVar = 0.0;
    float height = 0.0;
    float jac = 1.0;
    float whitecap = 0.0;
    if (s.fft)
    {
        [unroll]
        for (int c = 0; c < 3; ++c)
        {
            float3 uvc = float3(xz0 / s.tiles[c], c);
            float4 sl = g_fftSlope.Sample(g_samplerAnisoWrap, uvc);
            float4 dp = g_fftDisp.SampleLevel(g_samplerLinearWrap, uvc, 0);
            slope += sl.xy;
            slopeVar += max(sl.z - sl.x * sl.x, 0.0) + max(sl.w - sl.y * sl.y, 0.0);
            height += dp.y;
            jac = min(jac, dp.w);
            if (c < 2)
            {
                whitecap = max(whitecap, g_fftFoam.SampleLevel(g_samplerLinearWrap, uvc, 0));
            }
        }
    }
    else
    {
        float2 gs;
        GerstnerSlope(xz0, s.time, gs, height);
        slope = gs;
        jac = 1.0 - saturate(length(gs) * 2.0 - 0.6);
        whitecap = saturate((0.55 - jac) * 3.0);
    }
    // Fox's detail normal map adds the finest ripples (same uv and scroll as Fox).
    float2 detailUv = (g_mat[0].xy + i.uvz.xy) * 4.0;
    float2 dn = g_foxNormalDetail.Sample(g_samplerLinearWrap, detailUv).yw * 2.0 - 1.0;
    float detailFade = saturate(1.0 - viewZ / 150.0);
    slope += dn * s.detail * 0.25 * detailFade;
    if (s.field)
    {
        // Toroidal world-space field (water_field_cs): uv = world / size, valid within the window.
        float valid = saturate((g_w5.w * 0.5 - 2.0 - max(abs(wp.x - g_eyepos.x), abs(wp.z - g_eyepos.z))) / 4.0);
        if (valid > 0.0)
        {
            float4 f = g_field.SampleLevel(g_samplerLinearWrap, wp.xz / g_w5.w, 0) * valid;
            slope += f.yz;
            whitecap = max(whitecap, f.w);
        }
    }
    float3 N = normalize(float3(-slope.x, 1.0, -slope.y));
    float3 R = reflect(-V, N);
    R.y = max(R.y, 0.01);
    R = normalize(R);
    float nv = saturate(dot(N, V));
    float F = WFresnelSchlick(nv, 0.02);

    // ---- Fox's hand-tuned colours (kept as the palette): water body / ambient / sky reflection
    float noise = g_foxFoamNoise.Sample(g_samplerAnisoWrap, i.uvz.xy * 0.2 + g_mat[0].xy).x;
    float3 composited = lerp(float3(0.135, 0.195, 0.255), float3(0.06, 0.105, 0.195), saturate(noise * 0.5));
    composited *= exposureAdapt;
    float3 eyeFlat = normalize(float3(-V.x, L.y, -V.z));
    float3 sunNorm = normalize(max(sunColor, 1e-6));
    float3 sunFactor = lerp(0.35, sunNorm, saturate(dot(eyeFlat, L)));
    float3 ambient = composited * sunFactor * float3(0.096, 0.2, 0.38);
    float3 skyZenith = float3(0.06, 0.105, 0.195) * exposureAdapt * sunFactor * 3.5;
    float3 skyHorizon = float3(0.135, 0.22, 0.28) * exposureAdapt * sunFactor * 4.2;
    float3 body = ambient * 1.85;

    // ---- physical water body (ocean preset, Jerlov water type): sunlight enters, is absorbed (red first,
    // blue last) and partly scattered back up. Deep water leaves R = 0.33 bb / (a + bb) of the downwelling
    // irradiance (Morel & Prieur 1977; bb = pure-water + 1.8 % of particle scattering). Downwelling = sun
    // through the surface (Fresnel) + skylight (~35 % of the sun, bluer); x brightness (compensates the
    // single-scattering / sky approximations). Gives the deep navy of clear tropical water, greens for
    // particle-rich seas, and with depth below (refraction block) the turquoise of sunlit shallows.
    bool physBody = W_ONLINE && g_w14.w > 0.5;
    float3 aW = max(g_w14.xyz, 1e-4);
    float3 bW = max(g_w15.xyz, 0.0);
    float3 bbW = float3(0.0003, 0.0009, 0.0024) + 0.018 * bW;
    float3 KdW = (aW + bbW) * 1.2;
    if (physBody)
    {
        float Ls = saturate(L.y);
        float Fs = WFresnelSchlick(Ls, 0.02);
        float3 Ed = sunColor * Ls * (1.0 - Fs) * shadow * dayNight + sunColor * 0.35 * float3(0.75, 0.9, 1.15) * dayNight;
        body = Ed * 0.33 * bbW / (aW + bbW) * g_w15.w;
    }

    // ---- reflection: SSR, then sky
    float3 sky = SkyRadiance(R, skyZenith, skyHorizon);
    float3 refl = sky;
    float ssrHit = 0.0;
    // SSR only where the reflection is strong enough to see (Fresnel): looking down at the sea the
    // water reflects ~2-4 % and the march would cost the most for nothing (preview: 12 of 20 ms).
    if (s.copy && s.ssr > 0.5 && F > 0.05)
    {
        float4 ssr = TraceSsr(wp, R, viewZ, WIgn(pixel), tmParam);
        refl = lerp(sky, ssr.rgb, ssr.a);
        ssrHit = ssr.a;
    }

    // ---- refraction and absorption (what is under the surface)
    float thickness = max(sceneZ - viewZ, 0.0) * dist / max(viewZ, 1e-3);
    float3 sigma = (3.0 / s.clarity) * float3(1.6, 0.45, 0.28);
    float3 transmit = exp(-sigma * thickness);
    if (physBody)
    {
        // what is under the surface: seen through the water (view path, beam attenuation with forward
        // scattering kept) and lit by sunlight that crossed the same depth on the way down
        float depthV = thickness * saturate(V.y + 0.15);
        transmit = exp(-(aW + 0.3 * bW) * thickness - KdW * depthV);
    }
    float3 under = body;
    if (s.copy && s.refraction > 0.0)
    {
        float2 ruv = suv + N.xz * s.refraction * 0.06 * saturate(thickness / 3.0) / max(sqrt(viewZ), 1.0);
        float rd = g_foxDepth.SampleLevel(g_samplerPointClamp, ruv, 0).x;
        float rz = rd > 0.0 ? WViewZFromDepth(rd) : 1e6;
        ruv = rz > viewZ ? ruv : suv;
        float3 bg = SceneLinear(ruv, tmParam);
        // caustics on whatever is under the water (struts, seabed), from the FFT slopes
        if (s.caustics > 0.0 && s.fft && thickness > 0.05)
        {
            float3 bed = wp - V * thickness;
            float3 bedSp = WShadowPosOfWorld(bed);
            float bedLit = WFoxSunShadow(g_foxShadow, bedSp, viewZ + thickness);
            float3 dsdx = 0.0;
            [unroll]
            for (int c = 1; c < 3; ++c)
            {
                float e = s.tiles[c] / 256.0;
                float2 bxz = bed.xz + L.xz / max(L.y, 0.2) * (wp.y - bed.y);   // follow the sun ray up
                float3 u0 = float3(bxz / s.tiles[c], c);
                float2 sc0 = g_fftSlope.SampleLevel(g_samplerLinearWrap, u0, 1).xy;
                float2 sx = g_fftSlope.SampleLevel(g_samplerLinearWrap, u0 + float3(e / s.tiles[c], 0, 0), 1).xy;
                float2 sz = g_fftSlope.SampleLevel(g_samplerLinearWrap, u0 + float3(0, e / s.tiles[c], 0), 1).xy;
                dsdx += float3(sx.x - sc0.x, sz.y - sc0.y, sz.x - sc0.x) / e;
            }
            float caustic = WCausticFromSlopeDerivs(dsdx, min(wp.y - bed.y, 20.0) + 0.5);
            float fadeDepth = saturate(thickness * 1.5) * exp(-thickness * 0.12);
            bg *= 1.0 + (caustic - 1.0) * s.caustics * fadeDepth * bedLit * saturate(L.y * 3.0) * dayNight;
        }
        float3 inscatter = physBody ? body : body * (1.0 + 0.35 * sunColor * shadow * saturate(L.y));
        under = bg * transmit + inscatter * (1.0 - transmit);
    }

    // ---- subsurface glow through thin wave crests (strongest looking towards the sun)
    float crest = saturate(height * 0.6 + 0.35);
    float back = pow(saturate(dot(-V, L) * 0.5 + 0.5), 3.0);
    float facing = pow(saturate(1.0 - nv), 2.0);
    float3 sss = sunColor * float3(0.05, 0.22, 0.15) * (crest * crest) * (back * 0.8 + facing * 0.4) * s.sss * shadow;

    // ---- sun specular: GGX with LEAN variance (aureole widens with distance), plus glitter
    float a2 = clamp(0.0035 + slopeVar, 0.0006, 0.6);
    float3 spec = WSunSpecular(N, V, L, a2, 0.02, sunColor) * s.specBoost;
    float glitterFade = saturate(1.0 - viewZ / 400.0);
    if (s.glitter > 0.0)
    {
        float2 cell = floor(wp.xz * 9.0);
        float flick = floor(s.time * 6.0);
        float2 jit = float2(WHash12(cell + flick * 0.37), WHash12(cell.yx + flick * 1.13)) * 2.0 - 1.0;
        float3 Ng = normalize(N + float3(jit.x, 0.0, jit.y) * 0.12);
        float3 g = WSunSpecular(Ng, V, L, 0.0008, 0.02, sunColor);
        float mask = step(0.82, WHash12(cell * 1.7 + flick));
        spec += g * mask * s.glitter * glitterFade * 0.6;
    }
    float aureole = pow(saturate(dot(R, L)), 6.0) * 0.06 * s.glitter;
    spec += sunColor * aureole * F;
    spec *= shadow * dayNight;

    // ---- foam: whitecaps (FFT Jacobian), shore / contact foam (depth difference)
    float2 foamUv = i.uvz.xy + g_mat[0].xy * g_mat[1].z * 2.0;
    float3 foamTex = g_foxFoam2.Sample(g_samplerLinearWrap, foamUv).xyz;
    // two scales of Fox's foam texture (bubbles inside streaks), both riding with the water (rest coordinates)
    float foamFine = g_foxFoam2.Sample(g_samplerLinearWrap, foamUv * 2.7 + 0.37).y;
    float pattern = saturate(foamTex.y * 0.75 + foamFine * 0.45 + foamTex.x * 0.2);
    float shoreDepth = max(sceneZ - viewZ, 0.0);
    float shore = saturate(1.0 - shoreDepth / s.shoreWidth);
    // surf: shore foam pulses with the waves arriving (more as a crest reaches the shallows)
    float surf = saturate(0.35 + height * 1.2);
    float shoreFoam = shore * surf * saturate(pattern * 1.5 + shore * shore - 0.2);
    // Whitecaps (Sea of Thieves / AC IV approach): foam is born where the FFT waves fold (Jacobian, at the
    // crests), rides with the wave and decays (whitecap = persistent coverage, 1 = fresh). Ageing dissolves
    // it against the foam pattern: fresh foam is a solid white sheet, old foam breaks into thin lace.
    float crestMask = saturate(height * 0.8 + 0.6);
    float fresh = saturate(whitecap * crestMask * 1.15);
    float capFoam = smoothstep(1.0 - fresh, 1.0 - fresh + 0.22, pattern) * saturate(fresh * 4.0);
    float foamCov = saturate((capFoam + shoreFoam) * s.foam);
    // Fox's foam colour, times the middle of Fox's foam intensity range (1..11): foam is the brightest
    // thing on the sea (albedo ~0.8), not a grey patch.
    float3 foamColor = (sunColor * 0.15 * (0.6 + 0.4 * shadow) + ambient + 0.05) * 6.0;

    // ---- compose (linear, exposure-adjusted like Fox)
    float3 col = lerp(under, refl, F) + sss;
    // aerated water under and around fresh foam: bubbles scatter light back up (turquoise glow)
    col += sunColor * (0.35 + 0.65 * shadow) * float3(0.03, 0.13, 0.12) * saturate(fresh * 1.5) * (1.0 - capFoam) * s.sss * dayNight;
    col = lerp(col, foamColor, foamCov);
    col += spec * (1.0 - foamCov);
    col *= s.intensity;

    // ---- debug views
    if (s.debugView == 1) col = N * 0.5 + 0.5;
    else if (s.debugView == 2) col = float3(foamCov, capFoam, shoreFoam);
    else if (s.debugView == 3) col = float3(ssrHit, 0.0, 0.0) + refl * 0.5;
    else if (s.debugView == 4) col = transmit;
    else if (s.debugView == 5) col = float3(slopeVar * 20.0, jac < 0.5 ? 1.0 : 0.0, height * 0.5 + 0.5);

    // ---- Fox fog, tonemap, gamma, soft edge
    float4 fog = WFoxFog(g_foxFog, pixel, viewZ);
    if (s.debugView == 0)
    {
        col = fog.rgb + col * fog.a;
    }
    col = WTppTonemap(max(col, 0.0), tmParam);
    col = WFoxGammaEncode(col);
    float edge = s.copy ? saturate((sceneZ - viewZ) * 4.0) : saturate((sceneZ - viewZ) * 0.5);
    OceanOut o;
    o.c0 = float4(col * edge, edge);
    WMarkContact(wp, sceneZ - viewZ);
    return o;
}

#endif
