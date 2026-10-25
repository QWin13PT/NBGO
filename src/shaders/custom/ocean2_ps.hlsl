// Ocean v2 sea pixel shader in the game: the GodotOceanWaves port's surface (ocean2_surface.hlsli: normals and foam from
// the v2 maps, the Atlas light model) lit by the game instead of Godot's environment:
//   sun        Fox's sun direction (cPSObject) and colour x exposure (cPSMaterial), the sun pass's shadow at the wave's
//              rest position (water_shadow.hlsli); Godot's light energy (x pi) maps to Fox's sun colour x pi
//   sky        the real sky (our sky map from the frame, t27 / t28) over Fox's palette (water_ocean.hlsli SkyRadiance) for
//              the ambient (Godot: sky irradiance x albedo)
//   reflection our chain (water_reflect.hlsli: SSR -> voxel world -> sky; the platform and the legs show) x Godot's
//              environment BRDF at the surface roughness
//   contact    foam where the water meets anything in Fox's depth buffer (the legs), rising and falling with each wave
//   fog / tone Fox's fog (t12), Fox's tone curve and gamma, the soft edge: exactly as our previous sea (water_ocean.hlsli)
// Bound by mgsvcs_ocean2.h in place of our previous sea PS (same Fox state, same extra slots), plus b11 (v2 settings) and
// t31 (the v2 normal / foam maps, mipmapped).

#define MGSVCS_OCEAN_SHADOW 1
#include "water_ocean.hlsli"
#include "ocean2_game.hlsli"

Texture2DArray g_o2Normals : register(t31);   // t29 / t30: the ray pass (water_reflect.hlsli); t20-t26: the shared draw helper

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
    Ocean2Surface srf = Ocean2ReadSurface(g_o2Normals, g_samplerAnisoWrap, p, i.uvz.xy, length(viewPos.xz), V);

    // contact foam: the water meeting anything solid in Fox's depth (legs, hulls), broken up by the finest cascade
    float shoreDepth = max(sceneZ - viewZ, 0.0);
    if (g_o2Foam.w > 0.0 && sceneZ < 1e5)
    {
        float band = saturate(1.0 - shoreDepth / max(g_o2Water.w, 0.05));
        uint fc = max(p.numCascades, 1u) - 1u;
        float2 fine = g_o2Normals.SampleLevel(g_samplerLinearWrap, float3(i.uvz.xy * p.scales[fc].xy * 2.7, float(fc)), 0).xy;
        float contact = saturate(band * band * (0.55 + 0.9 * saturate(0.45 + length(fine) * 2.0)) * g_o2Foam.w);
        srf.foamFactor = max(srf.foamFactor, contact);
        srf.albedo = lerp(p.waterColor, p.foamColor, srf.foamFactor);
    }

    // ---- sun shadow at the wave's rest position (stable: the waves do not slide the lookup across shadow edges)
    float shadow = 1.0;
    if (g_sunP1.x >= 1.0)
    {
        shadow = WSunShadowSoft(WShadowPosOfWorld(i.rest.xyz), viewZ, pixel);
    }
    else
    {
        shadow = WFoxSunShadow(g_foxShadow, WShadowPosOfWorld(i.rest.xyz), viewZ);
    }

    // ---- light: Atlas direct light (Godot's light()) with Fox's sun; Godot's energy x pi -> Fox's sun colour x pi
    float3 diffuse = 0.0, specular = 0.0;
    Ocean2DirectLight(srf, p, i.rest.w, L, V, sunColor * 3.14159265 * g_o2B.z, shadow * dayNight, diffuse, specular);
    specular *= sunColor * g_o2B.z;   // Godot's specular has no light colour (energy 1): Fox's sun colour stands in
    float3 N = srf.normal;
    float skySeen;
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
    float3 reflection = rc.rgb * Ocean2EnvBrdf(0.04, srf.roughness, nv) * g_o2C.x;

    float3 col = (diffuse + ambient) * srf.albedo + specular + reflection;
    col *= s.intensity;

    int dbg = (int)g_o2C.z;
    if (dbg == 1) col = N * 0.5 + 0.5;
    else if (dbg == 2) col = srf.foamFactor.xxx;
    else if (dbg == 3) col = saturate(i.rest.w * 0.25 + 0.5).xxx;
    else if (dbg == 4) col = shadow.xxx;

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
