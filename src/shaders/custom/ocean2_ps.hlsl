// Ocean v2 sea pixel shader in the game: the GodotOceanWaves port's surface (ocean2_surface.hlsli: normals and foam from
// the v2 maps, the Atlas light model) lit by the game instead of Godot's environment:
//   sun        Fox's sun direction (cPSObject) and colour (cPSMaterial), the sun pass's shadow at the wave's rest position
//              (water_shadow.hlsli). Its strength (b11 D.y = 1, default): Godot's demo has the sun (energy 1 x pi) ~9.8 x
//              its sky's mean (0.322, the demo panorama's cosine-weighted upper hemisphere); the game's sun colour is far
//              weaker than that against its sky, so the crest light, highlights and foam went dim (human 2026-10-25: "react
//              better to game lighting"). The sun is set to that ratio x the game's own sky brightness here (zenith +
//              horizon), with Fox's sun colour (hue) and day / night: it follows the game's exposure, time of day and weather.
//              D.y = 0: Fox's sun colour x pi as is.
//   sky        the real sky (our sky map from the frame, t27 / t28) over Fox's palette (water_ocean.hlsli SkyRadiance) for
//              the ambient (Godot: sky irradiance x albedo)
//   reflection our chain (water_reflect.hlsli: SSR -> voxel world -> sky; the platform and the legs show) x the mean
//              Fresnel of the rough surface (Bruneton 2010, as our previous sea): Godot's environment BRDF (<= ~25 % at
//              grazing, its fog hides the rest) left the game's sea with almost no reflections
//   contact    foam where the water meets anything in Fox's depth buffer (the legs), rising and falling with each wave
//   fog / tone Fox's fog (t12), Fox's tone curve and gamma, the soft edge: exactly as our previous sea (water_ocean.hlsli)
// Bound by mgsvcs_ocean2.h in place of our previous sea PS (same Fox state, same extra slots), plus b11 (v2 settings) and
// t31 (the v2 normal / foam maps, mipmapped).

#define MGSVCS_OCEAN_SHADOW 1
#include "water_ocean.hlsli"
// the single-scattering march (ocean2_surface.hlsli) takes the sun's shadow at each of its points: Fox's cascades at the
// surface's view distance (the points are a few metres below it)
static float s_o2ViewZ = 0.0;
#define OCEAN2_SUN_SHADOW(x) WFoxSunShadow(g_foxShadow, WShadowPosOfWorld(x), s_o2ViewZ)
#include "ocean2_game.hlsli"

Texture2DArray g_o2Normals : register(t31);   // t29 / t30: the ray pass (water_reflect.hlsli); t20-t26: the shared draw helper
Texture2DArray g_o2DispPs : register(t32);    // the v2 displacement maps (the scattering march walks the wave heights)

// Rain rings per pixel: the rivers' R3RainRings (river3_surface_ps.hlsl, ADR-0037 amendment 37) with the sea's slope:
// 25 cm cells, two layers; a drop's ring runs out at 0.26 m/s to ~12 cm in 0.45 s, three crests, merging into one ring as
// wide as ~2.5 pixels far away and fading once the whole ring is under ~1.5 pixels. Returns the tilt of the surface.
float2 Ocean2RainRings(float2 xz, float t, float rate, float px, float slope)
{
    const float C = 0.25;
    const float P = 0.5;
    const float life = 0.45;
    const float speed = 0.26;
    const float lam = 0.015;
    float far = saturate(0.12 / max(1.5 * px, 1e-5) - 1.0);
    if (far <= 0.0 || rate <= 0.0)
    {
        return 0.0;
    }
    float lamE = max(lam, 2.5 * px);
    float crests = lamE > lam * 1.5 ? 0.0 : 1.0;
    float amp = sqrt(sqrt(lam / lamE)) * far;
    float p = saturate(rate * C * C * P * 0.5);
    float2 tilt = 0.0;
    [loop]
    for (int layer = 0; layer < 2; ++layer)
    {
        float off = layer == 1 ? 0.5 : 0.0;
        float2 q = xz / C + off;
        int2 c0 = int2(floor(q));
        [loop]
        for (int j = -1; j <= 1; ++j)
        {
            [loop]
            for (int k = -1; k <= 1; ++k)
            {
                float2 cf = float2(c0 + int2(k, j));
                float tt = t / P + WHash12(cf * 0.7311 + float(layer) * 17.13);
                float n = floor(tt);
                float age = (tt - n) * P;
                if (age > life || WHash12(cf * 2.173 + n * 1.131 + float(layer) * 7.7) > p)
                {
                    continue;
                }
                float2 hs = float2(WHash12(cf + n * 0.371 + float(layer) * 3.1), WHash12(cf.yx * 1.37 + n * 0.713 + float(layer) * 5.3));
                float2 d = q - (cf + hs);
                float r = length(d) * C;
                float x = (r - (0.005 + speed * age)) / lamE;
                if (abs(x) > 3.0)
                {
                    continue;
                }
                float fade = 1.0 - age / life;
                float env = exp(-x * x * lerp(1.2, 0.35, crests)) * fade * fade;
                float sl = lerp(-x * 1.6, cos(6.2832 * x), crests) * env;
                tilt += d / max(length(d), 1e-4) * sl;
            }
        }
    }
    return tilt * (slope * amp);
}   // t29 / t30: the ray pass (water_reflect.hlsli); t20-t26: the shared draw helper

struct O2In
{
    float4 pos : SV_Position;
    float3 uvz : TEXCOORD0;
    float4 world : TEXCOORD1;
    float4 shadow : TEXCOORD2;
    float4 rest : TEXCOORD3;
};

[earlydepthstencil]
OceanOut main(O2In i)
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
    s_o2ViewZ = viewZ;

    // ---- sun / Fox palette (as water_ocean.hlsli)
    float3 L = normalize(g_objLocal[0].xyz);
    float3 sunColor = g_exposure.z * g_mat[7].xyz;
    float exposureAdapt = max(saturate(0.0001 / max(g_exposure.z, 1e-8)), 0.35);
    float3 sunDirAtm = g_mat[3].xyz;
    float dayNight = saturate((sunDirAtm.y - 0.04) * 14.0 + 1.0) + saturate(1.0 - (sunDirAtm.y + 0.24) * 14.0) * 0.5;
    dayNight *= dayNight;
    float3 eyeFlat = normalize(float3(-V.x, L.y, -V.z));
    float3 sunNorm = normalize(max(sunColor, 1e-6));
    float3 sunFactor = lerp(0.35, sunNorm, saturate(dot(eyeFlat, L)));
    float3 skyZenith = float3(0.06, 0.105, 0.195) * exposureAdapt * sunFactor * 3.5;
    float3 skyHorizon = float3(0.135, 0.22, 0.28) * exposureAdapt * sunFactor * 4.2;

    // ---- the v2 surface
    Ocean2Params p = Ocean2GameParams();
    float3 viewPos = WWorldToView(wp);
    float3 dWx = ddx(wp);   // screen derivatives outside the branches (undefined in divergent flow)
    float3 dWy = ddy(wp);
    Ocean2Surface srf = Ocean2ReadSurface(g_o2Normals, g_samplerAnisoWrap, p, i.uvz.xy, length(viewPos.xz), V);
    float rain = g_o2E.w;
    // where on its wave this point is: 0 trough .. 1 crest (the sea's crest amplitude from the plugin)
    float crestN = saturate(i.rest.w / max(g_o2E.z, 0.05) * 0.5 + 0.5);

    // rain (weather): drop rings on the surface and a duller, rougher sea
    if (rain > 0.001)
    {
        float px = max(length(dWx.xz), length(dWy.xz));
        float2 t = Ocean2RainRings(wp.xz, s.time, g_o2F.w, px, 0.35);
        srf.normal = normalize(srf.normal + float3(-t.x, 0.0, -t.y));
        srf.roughness += 0.2 * rain;
    }

    // leg waves (ADR-0077, leg_waves_cs.hlsl): the legs' ripples tilt the surface; their foam joins the waves' foam below
    float legFoam = 0.0;
    if (g_o2I.w > 0.0)
    {
        float c = g_o2I.z;
        float4 lw = Ocean2LegWaves(g_samplerLinearWrap, wp.xz);
        float hx = Ocean2LegWaves(g_samplerLinearWrap, wp.xz + float2(c, 0.0)).x - Ocean2LegWaves(g_samplerLinearWrap, wp.xz - float2(c, 0.0)).x;
        float hz = Ocean2LegWaves(g_samplerLinearWrap, wp.xz + float2(0.0, c)).x - Ocean2LegWaves(g_samplerLinearWrap, wp.xz - float2(0.0, c)).x;
        float2 tilt = float2(hx, hz) / (2.0 * c) * g_o2J.x * g_o2J.z;
        srf.normal = normalize(srf.normal + float3(-tilt.x, 0.0, -tilt.y));
        legFoam = lw.w * g_o2J.y;
    }

    // contact foam: the water meeting anything solid in Fox's depth (legs, hulls). It is the waves' own foam (human
    // 2026-10-26: "foam generated on the legs should be the same foam created by the waves"): added into the same foam signal
    // before the same transfer (smoothstep x 0.75), textured by the finest cascade's foam and slopes, and thrown higher when a
    // crest reaches the leg.
    float shoreDepth = max(sceneZ - viewZ, 0.0);
    if ((g_o2Foam.w > 0.0 && sceneZ < 1e5) || legFoam > 0.0)
    {
        float band = g_o2Foam.w > 0.0 && sceneZ < 1e5 ? saturate(1.0 - shoreDepth / max(g_o2Water.w, 0.05)) : 0.0;
        uint fc = max(p.numCascades, 1u) - 1u;
        float4 fine = g_o2Normals.SampleLevel(g_samplerLinearWrap, float3(i.uvz.xy * p.scales[fc].xy * 2.7, float(fc)), 0);
        float pattern = saturate(0.35 + length(fine.xy) * 2.0 + fine.w);
        float add = band * band * (0.7 + 0.6 * pattern) * (0.6 + 0.8 * crestN) * g_o2Foam.w * 2.5;
        add += legFoam * (0.7 + 0.6 * pattern) * 2.5;
        band = max(band, saturate(legFoam * 4.0));
        float before = srf.foamFactor;
        srf.foamFactor = smoothstep(0.0, 1.0, (srf.foamRaw + add) * 0.75) * max(srf.foamFade, band);
        srf.albedo = lerp(p.waterColor, p.foamColor, srf.foamFactor);
        srf.roughness += (1.0 - srf.fresnel) * (srf.foamFactor - before);
    }

    // ---- sun shadow on the real (displaced) surface. The previous sea looked it up at the wave's rest position (sea level)
    // against flicker with its ~1 m waves; v2's waves are metres high, so a rest-position shadow lands metres off along a low
    // sun and the platform's shadows did not sit on the water (human 2026-10-26). The sun pass's soft filter keeps it steady.
    float shadow = 1.0;
    if (g_sunP1.x >= 1.0)
    {
        shadow = WSunShadowSoft(WShadowPosOfWorld(wp), viewZ, pixel);
    }
    else
    {
        shadow = WFoxSunShadow(g_foxShadow, WShadowPosOfWorld(wp), viewZ);
    }

    // ---- light: Atlas direct light (Godot's light()) with the game's sun (see the header)
    float skySeen;
    const float3 lumW = float3(0.2126, 0.7152, 0.0722);
    float3 sunLight = sunColor * 3.14159265;   // D.y = 0: Fox's sun colour x pi
    float3 sunSpec = sunColor;                 // Godot's specular has no light colour (energy 1)
    if (g_o2D.y > 0.5)
    {
        float skyLum = 0.5 * (dot(SkyRadiance(float3(0.0, 1.0, 0.0), skyZenith, skyHorizon, tmParam, skySeen), lumW) +
                              dot(SkyRadiance(normalize(float3(-V.x, 0.25, -V.z)), skyZenith, skyHorizon, tmParam, skySeen), lumW));
        float3 hue = sunColor / max(dot(sunColor, lumW), 1e-6);
        float unit = skyLum / 0.322;   // Godot's demo sky mean -> the game's sky
        sunLight = hue * 3.14159265 * unit;
        sunSpec = hue * unit;
    }
    float3 diffuse = 0.0, specular = 0.0;
    Ocean2DirectLight(srf, p, i.rest.w, L, V, sunLight * g_o2B.z, shadow * dayNight, diffuse, specular);
    specular *= sunSpec * g_o2B.z;
    float3 N = srf.normal;
    float3 ambient = SkyRadiance(normalize(N + float3(0.0, 1.0, 0.0)), skyZenith, skyHorizon, tmParam, skySeen) * g_o2B.w;

    // ---- reflection: our chain (SSR -> voxel world -> sky), weighted by Godot's environment BRDF at the roughness
    float3 R = reflect(-V, N);
    R.y = max(R.y, 0.01);
    R = normalize(R);
    float nv = saturate(dot(N, V));
    float3 sky = SkyRadiance(R, skyZenith, skyHorizon, tmParam, skySeen);
    WReflIn ri;
    ri.wp = wp;
    ri.R = R;
    ri.space = W_REFL_HDR;
    ri.tm = tmParam;
    ri.ssrOn = s.copy && s.ssr > 0.5;
    ri.texScale = float2(1.0, 1.0);
    ri.jitter = 0.5;
    ri.ssrSteps = 40;
    ri.ssrMax = clamp(viewZ * 2.0, 40.0, 600.0);
    ri.ssrBlur = saturate(srf.roughness * 0.1);
    ri.ssrScale = 1.0;
    ri.rtOn = true;
    WRtWaterWrite(pixel, wp, R, -V);
    ri.voxCone = 0.02 + srf.roughness * 0.2;
    ri.voxMax = 120.0;
    ri.voxSteps = 40;
    ri.voxScale = 1.0;
    ri.sky = sky;
    ri.skyShare = 1.0;
    ri.skySeen = skySeen;
    ri.occlusion = W_ONLINE && g_w11.z > 0.5;
    ri.occP = i.rest.xyz;
    ri.occR = normalize(lerp(normalize(float3(-V.x, abs(V.y), -V.z)), R, 0.25));
    ri.L = L;
    ri.blocked = skyHorizon * 0.15;
    float4 links;
    float skyVis;
    float4 rc = WaterReflect(g_foxDepth, g_sceneCopy, g_foxShadow, ri, links, skyVis);
    // mean Fresnel over the sub-pixel slopes (Bruneton et al. 2010, as water_ocean.hlsli): its roughness grows with the far
    // field's filtering (the port's surface roughness above its 0.4 base)
    float sigmaV = 0.06 + max(srf.roughness - 0.4, 0.0) * 0.35;
    float F = 0.02 + 0.98 * pow(1.0 - nv, 5.0 * exp(-2.69 * sigmaV)) / (1.0 + 22.7 * pow(sigmaV, 1.5));
    F = saturate(F * g_o2C.x) * (1.0 - srf.foamFactor);
    float3 reflection = rc.rgb * F;

    // ---- sun glint (human 2026-10-26): the sun's own mirror path (a sharp GGX lobe; the port's 0.65 roughness only gives a dull
    // sheen) and the sparkle of the facets that catch it near the camera (our previous sea's glints + star, water_ocean.hlsli)
    float glintK = g_o2E.x;
    if (glintK > 0.0 && dayNight > 0.0)
    {
        float extra = max(srf.roughness - 0.4, 0.0);   // filtering (far field), foam, rain
        float a2 = clamp(0.002 + extra * 0.08, 0.0006, 0.3);
        specular += WSunSpecular(N, V, L, a2, 0.02, sunSpec) * glintK * shadow * shadow * dayNight;
        float glitterFade = saturate(1.0 - viewZ / 400.0) * (1.0 - srf.foamFactor);
        if (glitterFade > 0.0)
        {
            float slopeVar = 0.004 + extra * 0.05;
            float Fg = WFresnelSchlick(saturate(dot(normalize(V + L), V)), 0.02);
            float glint = SunGlint(wp, N, V, L, slopeVar, s.time);
            float star = 0.0;
            [loop]
            for (int k = 1; k <= 4; ++k)
            {
                float pxo = k * k * 1.5;
                float fall = exp(-float(k) * 0.9);
                star += (SunGlint(wp + dWx * pxo, N, V, L, slopeVar, s.time) + SunGlint(wp - dWx * pxo, N, V, L, slopeVar, s.time) +
                         SunGlint(wp + dWy * pxo, N, V, L, slopeVar, s.time) + SunGlint(wp - dWy * pxo, N, V, L, slopeVar, s.time)) * fall;
            }
            specular += sunSpec * Fg * (glint * 40.0 + star * 6.0) * glintK * glitterFade * smoothstep(0.7, 1.0, shadow) * dayNight;
        }
    }

    float3 col;
    float3 dbgScatter = 0.0;
    float dbgExit = 0.0;
    if (g_o2G.x > 0.5)
    {
        // ---- physical water light (human 2026-10-26: the translucency "looks like a flat thing applied at the top of the ocean";
        // "do it" = the physical way): the sun scattered once inside the water along the refracted view ray through the real
        // wave heights (ocean2_surface.hlsli Ocean2SingleScatter: thin crests glow blue-green toward the sun, troughs stay dark,
        // shadows fall through the water), the deep body lit by the sky (multiple scattering, R = 0.33 bb / (a + bb): the
        // previous sea's Jerlov water of the ocean preset, its a and b), and the sky seen through a crest the ray left by
        float3 aW = W_ONLINE ? max(g_w14.xyz, 1e-4) : float3(0.40, 0.065, 0.022);
        float3 bW = W_ONLINE ? max(g_w15.xyz, 0.0) : float3(0.045, 0.055, 0.065);
        float g = g_o2G.w;
        float3 T = refract(-V, N, 1.0 / 1.333);
        float3 Lw = -refract(-L, float3(0.0, 1.0, 0.0), 1.0 / 1.333);
        float kFar = 1.0 + abs(T.y) / max(Lw.y, 0.15);
        // far away (and past the march's fade): the closed form for a flat surface
        float3 sc = bW * Ocean2Hg(dot(Lw, T), g) / ((aW + bW) * kFar) * shadow;
        float3 viewT = 0.0;
        float exited = 0.0;
        // the march only where the light can glow: within ~70 deg of the forward direction (HG g 0.9 is ~1000 x weaker past it,
        // where the flat closed form is exact enough), and fading out with distance
        float near = saturate(1.0 - viewZ / max(g_o2H.z, 1.0)) * saturate((dot(Lw, T) - 0.25) / 0.25);
        if (near > 0.0)
        {
            float3 m = Ocean2SingleScatter(g_o2DispPs, g_samplerLinearWrap, p, i.rest.y, wp, V, N, L, aW, bW, g, (int)g_o2G.y,
                g_o2G.z, viewT, exited);
            sc = lerp(sc, m, near);
            exited *= near;
        }
        float Fs = WFresnelSchlick(saturate(L.y), 0.02);
        float3 inscatter = sunLight * sc * (1.0 - Fs) * dayNight * g_o2H.x;
        float3 bbW = float3(0.0003, 0.0009, 0.0024) + 0.018 * bW;
        float3 body = ambient * 0.33 * bbW / (aW + bbW) * g_o2H.y;
        float3 through = exited > 0.0 ? SkyRadiance(normalize(T + float3(0.0, 0.15, 0.0)), skyZenith, skyHorizon, tmParam, skySeen) * viewT * exited : 0.0;
        float3 waterLight = inscatter + body + through * (1.0 - Fs);
        // what is under the surface (a leg below the waterline, with the lighting combine's caustics on it): seen through the water
        // (refracted, Beer-Lambert over the view path, the depth exaggeration of the previous sea); the scattered light above
        // only comes from the water in front of it
        if (s.copy && s.refraction > 0.0 && sceneZ < 1e5 && sceneZ > viewZ)
        {
            float thick = (sceneZ - viewZ) * dist / max(viewZ, 1e-3) * max(g_w13.y, 1.0);
            float2 ruv = suv + N.xz * s.refraction * 0.06 * saturate(thick / 3.0) / max(sqrt(viewZ), 1.0);
            float rd = g_foxDepth.SampleLevel(g_samplerPointClamp, ruv, 0).x;
            ruv = (rd > 0.0 && WViewZFromDepth(rd) > viewZ) ? ruv : suv;
            float3 trans = exp(-(aW + 0.3 * bW) * thick);
            waterLight = SceneLinear(ruv, tmParam) * trans + waterLight * (1.0 - trans);
        }
        dbgScatter = inscatter / max(dot(sunLight, float3(0.2126, 0.7152, 0.0722)), 1e-6);   // per unit sun
        dbgExit = exited;
        float3 foamLit = p.foamColor * (sunLight * saturate(dot(N, L)) / 3.14159265 * shadow * dayNight + ambient);
        col = lerp(waterLight * (1.0 - F) + reflection, foamLit, srf.foamFactor) + specular;
    }
    else
    {
        col = (diffuse + ambient) * srf.albedo * (1.0 - F) + specular + reflection;
    }

    // ---- the old translucency (archived 2026-10-26: a tint on the wave tops, "a flat thing applied at the top of the ocean";
    // the physical water light above replaces it; only with the port's own water light and translucency > 0)
    if (g_o2G.x < 0.5 && g_o2E.y > 0.0)
    {
        float toward = pow(saturate(dot(normalize(-V.xz + 1e-5), normalize(L.xz + 1e-5))), 3.0) * saturate(L.y * 3.0 + 0.15);
        float facing = pow(1.0 - nv, 2.0);
        float crest = smoothstep(0.55, 1.0, crestN);   // only the top of each wave is thin enough
        float3 transl = sunLight * g_o2F.rgb * g_o2E.y * crest * (0.05 + toward) * (0.35 + facing) * shadow * dayNight;
        col += transl * (1.0 - F) * (1.0 - srf.foamFactor);
    }
    col *= s.intensity;

    int dbg = (int)g_o2C.z;
    if (dbg == 1) col = N * 0.5 + 0.5;
    else if (dbg == 2) col = srf.foamFactor.xxx;
    else if (dbg == 3) col = saturate(i.rest.w * 0.25 + 0.5).xxx;
    else if (dbg == 4) col = shadow.xxx;
    else if (dbg == 5) col = dbgScatter * 4.0;   // single-scattered light per unit sun (x 4)
    else if (dbg == 6) col = float3(dbgExit, F, 0.0);   // R: the view ray left through a crest, G: Fresnel

    // ---- Fox fog, tonemap, gamma, soft edge (as water_ocean.hlsli)
    float4 fog = WFoxFog(g_foxFog, pixel, viewZ);
    if (dbg == 0)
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
