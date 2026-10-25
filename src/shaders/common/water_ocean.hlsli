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
#include "voxel_water.hlsli"   // lighting session (ADR-0039): voxel reflections behind the SSR
#include "water_reflect.hlsli" // the reflection chain shared with the rivers: SSR -> voxel world -> sky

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
// The sun pass's shadow filter on the sea (b9 = the sun settings; unbound = the nine single taps below)
#define WSHADOW_TEX g_foxShadow
#include "water_shadow.hlsli"

Texture2D g_sceneCopy : register(t20);
Texture2DArray g_fftDisp : register(t21);
Texture2DArray g_fftSlope : register(t22);
Texture2DArray g_fftFoam : register(t23);    // x dDx/dz, y threshold term, zw remembered squeeze (assemble CS)
Texture2D g_field : register(t24);
Texture2DArray g_fftDeriv : register(t26);   // (dDy/dx, dDy/dz, dDx/dx, dDz/dz) per cascade
Texture2D<float4> g_skyPano : register(t27);   // the real sky (water_skypano_cs.hlsl; unbound = Fox's palette sky)
Texture2D<float4> g_skyRows : register(t28);   // its mean per elevation row, filled from the nearest seen row (rows_main)

// Sea look (ocean lab 2026-10-25, step 3 of the Crest / Sea of Thieves look). Only the lab compiles with
// MGSVCS_SEA_LOOK: the game's sea is unchanged until a look is picked and the plugin binds b11.
#ifndef MGSVCS_SEA_LOOK
#define MGSVCS_SEA_LOOK 0
#endif
#if MGSVCS_SEA_LOOK
#include "water_sea_look.hlsli"
#endif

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

// Screen-space reflection: the chain's first link (water_reflect.hlsli WaterReflect: the shared march WSsrTrace, 40 steps
// to a distance that grows with the view distance, 40..600 m, softened by the local wave roughness; a ray still behind
// something solid at the end of the march (the platform's underside, a leg) takes what is in front, a bit dimmer).

// Sun glint: a tiny wave facet that mirrors the sun straight into the eye. Each 11 cm cell of sea holds a few
// micro-facets whose normals scatter around the wave normal with the sub-pixel slope variance; a cell glints
// when one of its facets lands within a few sun-disc radii of the mirror direction. Facets live ~0.12 s
// (cross-faded). Returns the glint radiance factor (x sun colour by the caller).
float SunGlint(float3 wpos, float3 N, float3 V, float3 L, float slopeVar, float time, float cellsPerM = 9.0, float lobeW = 2.0e-5)
{
    float2 cell = floor(wpos.xz * cellsPerM);
    float tt = time * 8.0;
    float slot = floor(tt);
    float fr = tt - slot;
    float3 H = normalize(V + L);
    float sigma = sqrt(max(slopeVar, 0.002)) * 0.6;
    float g = 0.0;
    [unroll]
    for (int k = 0; k < 2; ++k)
    {
        float sl = slot + k;
        float w = k == 0 ? 1.0 - fr : fr;
        float2 jit = float2(WHash12(cell + sl * 0.37), WHash12(cell.yx + sl * 1.13)) * 2.0 - 1.0;
        float3 n = normalize(N + float3(jit.x, 0.0, jit.y) * sigma * 2.5);
        float c = dot(n, H);
        // sun disc ~0.0047 rad, widened x4 (pixel footprint + eye): tight lobe on the mirror direction
        float lobe = exp(-(1.0 - c) / lobeW);
        float present = step(0.55, WHash12(cell * 1.7 + sl));   // ~45 % of the cells hold a facet this slot
        g += lobe * present * w;
    }
    return g;
}

// Sky seen in direction r. Fox draws its sky after the ocean (VERIFIED, water2_ocean_mb pre-ocean frame),
// so the scene copy has no sky. Instead: Fox's own far fog in that screen direction (the haze the sky
// fades into at the horizon) over Fox's hand-tuned sky reflection colours (palette kept).
float3 SkyRadiance(float3 r, float3 foxSkyZenith, float3 foxSkyHorizon, float3 tmParam, out float seen)
{
    float up = saturate(r.y);
    float3 sky = lerp(foxSkyHorizon, foxSkyZenith, sqrt(up));
    float2 uv;
    float vz;
    WProjectToUv(g_eyepos.xyz + r * 20000.0, uv, vz);
    uv = clamp(uv, 0.002, 0.998);
    float4 fog = WFoxFog(g_foxFog, uv * g_renderInfo.xy, 20000.0);
    float haze = saturate(1.0 - up * 3.0);
    sky = lerp(sky, fog.rgb + sky * fog.a, haze);
    // the real sky (sun glow, clouds, dusk colours) wherever the sky map has seen this direction (water_skypano_cs.hlsl)
    return WSkyPanoOver(g_skyPano, g_skyRows, r, sky, W_REFL_HDR, tmParam, seen);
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

    // ---- surface normal and slope variance
    // FFT textures are indexed by the UNdisplaced position (our grid VS passes it in uvz.xy; on Fox's
    // tiles uvz.xy is the world position / 32 too).
    float2 xz0 = i.uvz.xy * max(g_mat[1].w, 1.0);
    float2 slope = 0.0;
    float slopeVar = 0.0;
    float height = 0.0;
    float jac = 1.0;
    float4 turb = 0.0;   // foam: (sum dDx/dz, 1 - threshold, remembered squeeze - threshold), see the assemble CS
    float4 dsum = 0.0;   // summed (dDy/dx, dDy/dz, dDx/dx, dDz/dz) over the cascades
    float fieldFoam = 0.0;
    if (s.fft)
    {
        // Cascades fade out with distance once their waves are too small to resolve (Ocean-URP's LOD weights:
        // a cascade of tile L is gone by 2 x 8 L); what they would have added to the roughness is put back as
        // slope variance from their coarsest mip (the whole tile's mean square slope), so distant water keeps
        // the right glitter width without the sparkle of undersampled ripples.
        float wsum = 0.0;
        [unroll]
        for (int c = 0; c < 3; ++c)
        {
            float3 uvc = float3(xz0 / s.tiles[c], c);
            float lx = saturate((dist - s.tiles[c] * 8.0) / (s.tiles[c] * 8.0));
            float w = c == 0 ? 1.0 : 1.0 - lx * lx * (3.0 - 2.0 * lx);
            float4 dp = g_fftDisp.SampleLevel(g_samplerLinearWrap, uvc, 0);
            height += dp.y;
            jac = min(jac, lerp(1.0, dp.w, w));
            if (w > 0.01)
            {
                float4 sl = g_fftSlope.Sample(g_samplerAnisoWrap, uvc);
                dsum += g_fftDeriv.Sample(g_samplerAnisoWrap, uvc) * w;
                slopeVar += (max(sl.z - sl.x * sl.x, 0.0) + max(sl.w - sl.y * sl.y, 0.0)) * w;
                float4 t = g_fftFoam.Sample(g_samplerLinearWrap, uvc);   // trilinear: foam needs no anisotropy
                turb += t * w;
                wsum += w;
            }
            if (w < 0.99)
            {
                float4 top = g_fftSlope.SampleLevel(g_samplerLinearWrap, uvc, 8.0);
                slopeVar += (top.z + top.w) * (1.0 - w);
            }
        }
        // normal of the displaced surface from all cascades together (Ocean-URP NormalFromDerivatives)
        slope = dsum.xy / max(1.0 + dsum.zw, 0.05);
#if MGSVCS_SEA_LOOK
        slope *= SeaSkewSlopeScale(height);   // peaked crests: steeper near the top, flatter in the troughs
#endif
    }
    else
    {
        float2 gs;
        GerstnerSlope(xz0, s.time, gs, height);
        slope = gs;
        jac = 1.0 - saturate(length(gs) * 2.0 - 0.6);
        turb = float4(0.0, 0.35, -1.0, -1.0);
        dsum = float4(0.0, 0.0, jac - 1.0, 0.0);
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
            fieldFoam = f.w;
        }
    }
    // rest position of this bit of sea (undisplaced): stable anchor for the shadow lookups
    float2 xzRest = xz0;
#if MGSVCS_SEA_LOOK
    float yRest = wp.y - SeaSkewHeight(height);   // the VS raised the crests by the same shape
#else
    float yRest = wp.y - height;
#endif
#if MGSVCS_OCEAN_SHADOW
    // Per-pixel, at the wave's REST position (undisplaced xz AND height): the waves move the surface point
    // sideways by up to ~0.5 m and up / down by up to ~1 m every frame; along a slanted sun ray either one
    // slides the lookup across shadow edges (flicker). The shadow seen on water lives in the water body
    // anyway. 9 taps in a fixed rotated pattern, 0.3 m radius (stable in the world, no screen noise). The
    // water body uses a softer shadow below (shadowBody).
    float shadow = 0.0;
    if (g_sunP1.x >= 1.0)
    {
        // the sun pass's own filter (water_shadow.hlsli) at the rest position: the same edge on the sea as on the struts
        // and the platform (soft, or Fox's 4 taps), with the same settings
        shadow = WSunShadowSoft(WShadowPosOfWorld(float3(xzRest.x, yRest, xzRest.y)), viewZ, pixel);
    }
    else
    {
        const float2 o[9] = { float2(0, 0), float2(0.30, 0.08), float2(-0.08, 0.30), float2(-0.30, -0.08), float2(0.08, -0.30),
                              float2(0.15, 0.15), float2(-0.15, 0.15), float2(-0.15, -0.15), float2(0.15, -0.15) };
        [unroll]
        for (int k = 0; k < 9; ++k)
        {
            shadow += WFoxSunShadow(g_foxShadow, WShadowPosOfWorld(float3(xzRest.x + o[k].x, yRest, xzRest.y + o[k].y)), viewZ);
        }
        shadow *= 1.0 / 9.0;
    }
#else
    float shadow = 1.0;
#endif
    float3 N = normalize(float3(-slope.x, 1.0, -slope.y));
    float3 R = reflect(-V, N);
    R.y = max(R.y, 0.01);
    R = normalize(R);
    float nv = saturate(dot(N, V));
    // Fresnel averaged over the slopes inside the pixel (Bruneton et al. 2010 "mean Fresnel", as in Ocean-URP):
    // far away a pixel covers many tilted facets; per-pixel Schlick on one normal flickered between them.
    float sigmaV = sqrt(max(slopeVar * 0.5, 0.0));
    float F = 0.02 + 0.98 * pow(1.0 - nv, 5.0 * exp(-2.69 * sigmaV)) / (1.0 + 22.7 * pow(sigmaV, 1.5));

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
    float shadowBody = shadow;
    float3 aW = max(g_w14.xyz, 1e-4);
    float3 bW = max(g_w15.xyz, 0.0);
    float3 bbW = float3(0.0003, 0.0009, 0.0024) + 0.018 * bW;
    float3 KdW = (aW + bbW) * 1.2;
    if (physBody)
    {
        float Ls = saturate(L.y);
        float Fs = WFresnelSchlick(Ls, 0.02);
#if MGSVCS_OCEAN_SHADOW
        {
            // light scattered back up comes from 1-6 m down, where the shadow is blurred and displaced along
            // the refracted sun ray
            float3 Lr = -refract(-L, float3(0.0, 1.0, 0.0), 1.0 / 1.333);
            float3 dn = -Lr / max(Lr.y, 0.2);
            float3 pr = float3(xzRest.x, yRest, xzRest.y);   // from the rest position, as the surface shadow
            shadowBody = (WFoxSunShadow(g_foxShadow, WShadowPosOfWorld(pr + dn * 1.0), viewZ) +
                          WFoxSunShadow(g_foxShadow, WShadowPosOfWorld(pr + dn * 3.0), viewZ) +
                          WFoxSunShadow(g_foxShadow, WShadowPosOfWorld(pr + dn * 6.0), viewZ) + shadow) * 0.25;
        }
#endif
        float3 Ed = sunColor * Ls * (1.0 - Fs) * shadowBody * dayNight + sunColor * 0.35 * float3(0.75, 0.9, 1.15) * dayNight;
        body = Ed * 0.33 * bbW / (aW + bbW) * g_w15.w;
    }
#if MGSVCS_SEA_LOOK
    // a chosen colour at the body's own lighting level, then thicker (darker) troughs and thinner (lighter) crests
    if (g_lookBody.w > 0.0)
    {
        const float3 lw = float3(0.2126, 0.7152, 0.0722);
        float3 tint = g_lookBody.rgb / max(dot(g_lookBody.rgb, lw), 1e-3);
        body = lerp(body, dot(body, lw) * tint * max(g_lookShade.x, 0.0), g_lookBody.w);
    }
    float crestAmp;
    float crestH = SeaCrestHeight(height, g_fftDisp, g_samplerLinearWrap, xz0, s.tiles[0], crestAmp);
    body *= lerp(1.0 - g_lookShade.y, 1.0 + g_lookShade.z, saturate(crestH / crestAmp * 0.5 + 0.5));
#endif

    // ---- reflection: the chain shared with the rivers (water_reflect.hlsli): SSR -> voxel world -> sky
    float skySeen;
    float3 sky = SkyRadiance(R, skyZenith, skyHorizon, tmParam, skySeen);
    WReflIn ri;
    ri.wp = wp;
    ri.R = R;
    ri.space = W_REFL_HDR;
    ri.tm = tmParam;
    // SSR only where the reflection is strong enough to see (Fresnel): looking down at the sea the water reflects ~2-4 % and
    // the march would cost the most for nothing (preview: 12 of 20 ms). Softened by the sub-pixel wave roughness.
    ri.ssrOn = s.copy && s.ssr > 0.5;
    ri.texScale = float2(1.0, 1.0);
    ri.jitter = 0.5;
    ri.ssrSteps = 40;
    ri.ssrMax = clamp(viewZ * 2.0, 40.0, 600.0);
    ri.ssrBlur = saturate(sqrt(slopeVar) * 0.08);
    ri.ssrScale = 1.0;
    // the sea's own rays in RT stage R1's ray pass where they have answered (ADR-0037 amendment 35; cRtWater says), and this water
    // surface left for the next ray pass
    ri.rtOn = true;
    WRtWaterWrite(pixel, wp, R, -V);
    // voxel world (lighting session, ADR-0039): cliffs, platforms and legs off screen or behind the camera
    ri.voxCone = 0.02 + sqrt(slopeVar) * 0.5;
    ri.voxMax = 120.0;
    ri.voxSteps = 40;
    ri.voxScale = 1.0;
    ri.sky = sky;
    ri.skyShare = 1.0;
    ri.skySeen = skySeen;
    // Reflection occlusion: where the reflected ray runs into something the sun's shadow map knows (the platform above, a
    // leg), the water mirrors that thing's shaded underside, not the bright sky (screen space cannot see the underside of the
    // platform from above). From a mostly flat reflection at the wave's rest position: occlusion is a large-scale property,
    // and the per-wave ray made neighbouring pixels flip between "platform" and "sky" every frame (flicker inside the shadow).
    ri.occlusion = MGSVCS_OCEAN_SHADOW && W_ONLINE && g_w11.z > 0.5;
    ri.occP = float3(xzRest.x, yRest, xzRest.y);
    ri.occR = normalize(lerp(normalize(float3(-V.x, abs(V.y), -V.z)), R, 0.25));
    ri.L = L;
    ri.blocked = skyHorizon * 0.15;
    float4 links;
    float skyVis;
    float4 rc = WaterReflect(g_foxDepth, g_sceneCopy, g_foxShadow, ri, links, skyVis);
    float3 refl = rc.rgb;   // coverage 1: the sea's sky share is whole
    float ssrHit = links.x;

    // ---- refraction and absorption (what is under the surface)
    // Depth exaggeration: g_w13.y carries the ocean-present flag and, as its value, the depth scale (>= 1). Light path
    // lengths below the surface are multiplied by it, so short submerged structures (Mother Base legs) fade into the
    // deep colour as if they were as long as they feel.
    float depthScale = max(g_w13.y, 1.0);
    float thickness = max(sceneZ - viewZ, 0.0) * dist / max(viewZ, 1e-3) * depthScale;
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
    // Light only gets through where the wave is thin: the tip of a crest being squeezed into a peak. The FFT's
    // Jacobian (< 1 where the surface is compressed, 0 where it folds) marks exactly that, and it must also
    // be a raised part of the wave. Before, any above-average height glowed teal (about half the sea).
    float squeeze = saturate((0.92 - jac) * 2.5);
    float crest = squeeze * saturate(height * 1.5 + 0.1);
    float back = pow(saturate(dot(-V, L) * 0.5 + 0.5), 3.0);
    float facing = pow(saturate(1.0 - nv), 2.0);
    float3 sss = sunColor * float3(0.05, 0.22, 0.15) * crest * (back * 0.8 + facing * 0.4) * s.sss * shadow * 1.6;
    float3 crestGlow = 0.0;
#if MGSVCS_SEA_LOOK
    // crest glow: the raised part of each wave (height over the crest amplitude), optionally only its steep faces (thin
    // water), lit by the sun through the wave (strongest with the sun behind it) and by the sky
    if (g_lookCrest.x > 0.0)
    {
        float cm = smoothstep(g_lookCrest.y, max(g_lookCrest.z, g_lookCrest.y + 0.01), crestH / crestAmp);
        float thin = lerp(1.0, saturate(length(slope) * 2.5), saturate(g_lookCrestCol.w));
        float toward = pow(saturate(dot(normalize(-V.xz + 1e-5), normalize(L.xz + 1e-5))), max(g_lookCrest.w, 0.5)) * saturate(L.y * 4.0 + 0.2);
        float3 through = sunColor * shadow * dayNight * (0.25 + 1.5 * toward) + ambient * 4.0;
        crestGlow = g_lookCrestCol.rgb * through * cm * thin * g_lookCrest.x;
    }
#endif

    // ---- sun specular: GGX with LEAN variance (aureole widens with distance), plus glitter
    float a2 = clamp(0.0035 + slopeVar, 0.0006, 0.6);
    float3 spec = WSunSpecular(N, V, L, a2, 0.02, sunColor) * s.specBoost;
    float glitterFade = saturate(1.0 - viewZ / 400.0);
    float3 dWx = ddx(wp);   // screen derivatives outside the branch (undefined in divergent flow)
    float3 dWy = ddy(wp);
    if (s.glitter > 0.0 && glitterFade > 0.0)
    {
        // sun glints (facets mirroring the sun) + the four-point star they make in an eye / camera
        // (diffraction spikes): neighbours along the screen axes 2..24 px away that glint add a fading spike.
        float Fg = WFresnelSchlick(saturate(dot(normalize(V + L), V)), 0.02);
        float glC = 9.0, glW = 2.0e-5, glK = 1.0;
#if MGSVCS_SEA_LOOK
        // sparkle size / width / strength (lab)
        glC = g_lookMisc.x > 0.0 ? g_lookMisc.x : glC;
        glW *= g_lookMisc.y > 0.0 ? g_lookMisc.y : 1.0;
        glK = g_lookMisc.z > 0.0 ? g_lookMisc.z : 1.0;
#endif
        float glint = SunGlint(wp, N, V, L, slopeVar, s.time, glC, glW);
        float star = 0.0;
        [unroll]
        for (int k = 1; k <= 4; ++k)
        {
            float px = k * k * 1.5;                       // 1.5, 6, 13.5, 24 px
            float fall = exp(-float(k) * 0.9);
            star += (SunGlint(wp + dWx * px, N, V, L, slopeVar, s.time, glC, glW) + SunGlint(wp - dWx * px, N, V, L, slopeVar, s.time, glC, glW) +
                     SunGlint(wp + dWy * px, N, V, L, slopeVar, s.time, glC, glW) + SunGlint(wp - dWy * px, N, V, L, slopeVar, s.time, glC, glW)) * fall;
        }
        // glints need the sun disc itself: none in the soft edge of a shadow (Fox's PCF blurs edges over
        // metres far away, and a 40x-sun glint at 30 % shadow still flashed inside the shadow)
        spec += sunColor * Fg * (glint * 40.0 + star * 6.0) * glK * s.glitter * glitterFade * smoothstep(0.7, 1.0, shadow);
    }
    float aureole = pow(saturate(dot(R, L)), 6.0) * 0.06 * s.glitter;
    spec += sunColor * aureole * F;
    spec *= shadow * shadow * dayNight;   // penumbra: the visible part of the sun disc, not the blurred rate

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
    // Whitecaps after Ocean-URP (Ivan Pensionerov, MIT): foam where the waves are squeezed beyond the whitecap
    // threshold NOW (sharpness: Jacobian's smallest eigenvalue = thin lines on the crests, vs determinant =
    // area), plus the REMEMBERED squeeze, which decays after the crest has passed (foam lingers and trails behind
    // it), broken into lace by a wind-stretched trail pattern as it fades. Foam just below the surface (bubbles
    // pushed down by the breaking crest) shows through the water around it.
    float sharp = W_ONLINE ? g_w10.y : 0.7;
    // Jacobian of the SUMMED horizontal displacement (all cascades): determinant = area squeeze, smallest
    // eigenvalue = squeeze along the wave (thin lines on the crests); foam where it drops below the threshold
    float jxx = 1.0 + dsum.z;
    float jzz = 1.0 + dsum.w;
    float jDet = jxx * jzz - turb.x * turb.x;
    float jMin = 0.5 * (jxx + jzz) - 0.5 * sqrt((jxx - jzz) * (jxx - jzz) + 4.0 * turb.x * turb.x);
    float foamNow = 1.0 - lerp(jDet, jMin, sharp) - turb.y;
    float foamKept = lerp(turb.w, turb.z, sharp);
    // trail pattern: Fox's foam texture stretched 3:1 along the wind (the scroll direction of Fox's material)
    float2 wdir = dot(g_mat[0].xy, g_mat[0].xy) > 1e-8 ? normalize(g_mat[0].xy) : float2(0.8, 0.6);
    float2 tuv = float2(dot(xz0, wdir), dot(xz0, float2(-wdir.y, wdir.x))) / float2(24.0, 8.0);
    float trail = g_foxFoam2.Sample(g_samplerLinearWrap, tuv).y;
    // lace: only at the fading edge of a trail (open water stays clean)
    foamKept += saturate((foamKept + 0.15) / 0.15) * (trail - 0.5) * 0.3;
    float foamValue = max(foamKept, foamNow);
    float capFoam = saturate(foamValue * 8.4);
    // Far away the small waves that make whitecaps are inside the pixel (faded cascades, filtered mips) and the
    // averaged squeeze never crosses the threshold: foam vanished with distance. Keep the whitecap COVERAGE
    // instead: the squeeze lost to filtering has a spread of ~0.75 x choppiness x sqrt(unresolved slope variance)
    // (for a wave a cos kx, dDx/dx and the slope both have amplitude a k; 0.75 fitted on the FFT test spectrum,
    // coverage within 15 % of the real one at thresholds 0.6..0.7), so the share of the pixel in foam is
    // Phi(mean / spread). Near the camera nothing is unresolved and this fades out.
    {
        float sigmaS = 0.75 * s.chop * sqrt(max(slopeVar, 0.0));
        float z = foamNow / max(sigmaS, 1e-3);
        float cover = 0.5 * (1.0 + tanh(0.7978846 * (z + 0.044715 * z * z * z)));   // normal CDF
        capFoam = max(capFoam, cover * saturate((sigmaS - 0.04) / 0.08) * (0.6 + 0.8 * pattern));
    }
    float underFoam = saturate((foamValue + 0.05) * 8.4) * 20.0 / (20.0 + dist);
    capFoam = max(capFoam, fieldFoam * saturate(pattern * 1.6));   // impacts at the legs (interaction field)
    float foamCov = saturate((capFoam + shoreFoam) * s.foam);
    // Fox's foam colour, times the middle of Fox's foam intensity range (1..11): foam is the brightest
    // thing on the sea (albedo ~0.8), not a grey patch.
    float3 foamColor = (sunColor * 0.15 * (0.6 + 0.4 * shadow) + ambient + 0.05) * 6.0;

    // ---- compose (linear, exposure-adjusted like Fox)
#if MGSVCS_SEA_LOOK
    F *= g_lookRefl.x > 0.0 ? g_lookRefl.x : 1.0;   // stylised: less mirror, more water colour (Sea of Thieves)
#endif
    float3 col = lerp(under, refl, F) + sss + crestGlow * (1.0 - F);
    // foam under the surface: seen through ~0.8 m of water (absorbed: turquoise-white), fading with distance
    float3 foamTint = physBody ? exp(-(aW + 0.3 * bW) * 0.8) : float3(0.55, 0.85, 0.9);
    col = lerp(col, foamColor * foamTint * foamTint * 0.8, saturate(underFoam - capFoam) * s.foam * (1.0 - F));
    // surface foam: lace detail from Fox's texture as its albedo
    col = lerp(col, foamColor * (0.7 + 0.3 * pattern), foamCov);
    col += spec * (1.0 - foamCov) * pow(1.0 - saturate(underFoam), 5.0);
    col *= s.intensity;

    // ---- debug views
    if (s.debugView == 1) col = N * 0.5 + 0.5;
    else if (s.debugView == 2) col = float3(foamCov, saturate(underFoam), saturate(foamKept * 8.4));   // R surface, G under, B lingering
    else if (s.debugView == 3) col = float3(ssrHit, 0.0, 0.0) + refl * 0.5;
    else if (s.debugView == 4) col = transmit;
    else if (s.debugView == 5) col = float3(slopeVar * 20.0, jac < 0.5 ? 1.0 : 0.0, height * 0.5 + 0.5);
    else if (s.debugView == 8) col = float3(shadow, shadowBody, shadow);   // sun shadow (grey: surface, green: water body)
    else if (s.debugView == 9) col = float3(skyVis, ssrHit, 0.0);          // reflection: R = sky visible, G = SSR hit
    else if (s.debugView == 10) col = WReflLinksColour(links);              // reflection chain: R SSR, G voxel, B real sky, grey Fox's sky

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
