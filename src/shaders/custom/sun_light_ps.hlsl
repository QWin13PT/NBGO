// ORIGINAL_HASH: 94ebfbaef8847e35 (MGSVCS_SUN_ES 1, SunLight_DL_CS_ES_ps) / 88bb7688e2536007 (MGSVCS_SUN_ES 0, SunLight_DL_CS_ps)
// GAME_BUILD: 1.0.15.4
// Our copy of Fox's sun light pass (ADR-0032), written from the annotated disassembly
// (analysis/raw/mgsvcs_asm_94ebfbaef8847e35.txt, 539 instructions). Same bindings, same outputs:
//   o0 = sun diffuse (shadow * N.L * colour), o1 = sun specular (+ sky reflection when ES).
// With MGSVCS_SHADOW_MODE 0 (g_sunP0.x = 0) the maths is Fox's, line by line, so the emulator
// (tests/emu/sun_emu.cpp) can compare it with Fox's own DXBC pixel for pixel. Mode 1 swaps only the
// shadow factor for a contact-hardening (PCSS) filter on the same cascaded shadow atlas.
//
// Bindings (VERIFIED, FINDINGS Lighting): t0 view normal, t1 specular/material, t2 depth, t3 shadow atlas
// (8192^2, 4 cascades in a 2x2 layout), t4 cloud shadow, t8 specular-power 3D LUT, t9 fresnel LUT,
// t10 material table, t12 random, t15 sky reflection; s8..s11 samplers, s15 comparison; cb2 cPSScene,
// cb3 cPSLight, cb5 cPSObject. Ours: b12 = settings; ray-traced sun shadows (ADR-0042): t13 ray result, t14 its positions (t5..t7 belong to the contact-shadow composite),
// b13 their origin and switches.

#ifndef MGSVCS_SUN_ES
#define MGSVCS_SUN_ES 1
#endif
// 1 = our copy of Fox's DISTANT sun (Lighting v1 S5): SunLight_DL_ES_ps ed19abbea3709f3e (ES) / SunLight_DL_ps 5be2263f291b5ed3
// (rain), which light every non-sky pixel beyond the cascade box (stencil split, 74-112 m) with the same BRDF and shadow = 1:
// no shadow map, no ray shadows, no Fox cloud texture, no distance fade, cPSLight rows 0-3 only
// (analysis/rain_combine_distant_sun_recon.md 2.1). Ours adds the clouds' shadow map and the sun colour through our air, so
// cloud shadows no longer end at the box (human 2026-10-19: "a dark shadow follows the player").
#ifndef MGSVCS_SUN_DISTANT
#define MGSVCS_SUN_DISTANT 0
#endif

cbuffer cPSScene : register(b2)
{
    float4 g_scene[30];   // [12..14] m_shadowProjection, [16..19] cascade params, [21] projection param,
                          // [23].z exposure, [28].xy centre offset, [29].x shadow atlas resolution
};
cbuffer cPSLight : register(b3)
{
    float4 g_light[9];    // [0] dir, [1] colour (w = disc radius), [2] env spec, [3] sky tint, [6] shadow fade,
                          // [7].x spec shadow floor, [8] shadow range
};
cbuffer cPSObject : register(b5)
{
    float4 g_obj[13];     // [9],[10] cloud shadow projection, [11] fade, [12] cloud params
};
cbuffer cMgsvcsSun : register(b12)
{
    float4 g_sunP0;       // x shadow mode (0 Fox, 1 soft, 2 Phantom FX's PCSS: pfx_pcss.hlsli), y softness (x the sun disc radius), z max penumbra (m),
                          // w edge contrast (Fox squares: 2)
    float4 g_sunP1;       // x blocker taps, y filter taps, z bias (m), w debug view (0 off, 1 penumbra, 2 blocker distance)
    float4 g_sunP2;       // BRDF (sun_brdf.hlsli): x mode (0 Fox LUT, 1 GGX matched to Fox), y skin dual-lobe amount,
                          // z Burley diffuse amount, w grazing (Smith visibility) amount
    float4 g_sunP3;       // atmosphere (ADR-0030 extended, mgsvcs_atmo.h): x = shadow fade (0 = full shadows; overcast / fog
                          // spread the sun's light over the sky, so its shadows weaken), y = sunlight colour through the
                          // model's air (0 = Fox's colour; 0 at night: the pass draws the moon), z = haze of the air (1 = clear),
                          // w = 1: the volumetric clouds' shadow map (t16) replaces Fox's cloud shadow texture (ADR-0044 B2)
    float4 g_sunP4;       // the clouds' shadow map: x, z origin (world m), z 1 / size (m), w cloud base plane y (world m)
    float4 g_sunP5;       // x the height (sin) of the visible sun for the sunlight colour ([lighting] true_sun: Fox's sky sun,
                          // lower than its light at dusk), -2 = the light's own; y = tan(sun size / 2) and z = the disc turn
                          // for shadow mode 2 (Phantom FX's PCSS); w unused
};

cbuffer cMgsvcsRtSun : register(b13)
{
    float4 g_rtSunE;      // xyz origin of the ray result's positions (world - E), w = 1 when valid
    float4 g_rtSunP;      // x = 1 ray sun shadows on, y,z half-res size of the ray result, w = 1 R2a: far shadows only (the
                          // near copy fades from its maps to the rays where Fox fades to lit; the distant copy takes the rays)
};

SamplerState g_samplerPoint_Wrap : register(s8);
SamplerState g_samplerPoint_Clamp : register(s9);
SamplerState g_samplerLinear_Wrap : register(s10);
SamplerState g_samplerLinear_Clamp : register(s11);
SamplerComparisonState g_samplerShadowCmp : register(s15);

Texture2D g_NormalTexture : register(t0);
Texture2D g_SpecularTexture : register(t1);
Texture2D g_DepthTexture : register(t2);
Texture2D g_ShadowTexture : register(t3);
Texture2D g_CloudTexture : register(t4);
Texture3D g_lut2 : register(t8);
Texture2D g_lut1 : register(t9);
Texture2D g_MaterialTexture : register(t10);
Texture2D g_RandomTexture : register(t12);
Texture2D<float4> g_atmoTrans : register(t11);   // the model's transmittance (atmo_sky_cs.hlsl pass 1)
Texture2D<uint4> g_rtOut : register(t13);   // ray pass, packed (rt_vis_cs.hlsl): y high half = sun visibility (-1 = not traced)
Texture2D<float4> g_rtPos : register(t14);   // ray pass: world - E of each half-res pixel, w = distance (0 = sky)
Texture2D g_SkyReflectTexture : register(t15);
Texture2D<float> g_cloudShadow : register(t16);   // ADR-0044 B2 (atmo_cloudshadow_cs.hlsl): transmittance toward the sun

// ADR-0056 T1: terrain sun visibility at every distance (the shared lookup; b10 / t17 bound round our sun draws)
#include "sunvis.hlsli"
// ADR-0056 S1: the cached far sun map (objects; b11 / t18): where it answers, the far shadows come from it (FarSunVis below)
#include "sunvis_s1.hlsli"

// ADR-0061 X1 (2026-10-23, [sun_shadow] screen_far, NOW TESTING, off by default; mgsvcs_ssfar.h): screen-space far sun shadows.
// The contact shadows' Bend march once more with a longer reach (120 samples, full resolution), made at the near sun draw; this
// pass keeps the darker of its own shadow and that mask, faded in with the view distance. Unbound (switch off): b9 reads zeros.
cbuffer cMgsvcsSsFar : register(b9)
{
    float4 g_ssfP;   // x = 1 on, y start (m), z ramp (m), w strength (1 = the mask in full)
};
Texture2D<float> g_ssfMask : register(t19);   // 1 = lit, full res (bend_sss_cs.hlsl)

// ADR-0069 L2b (ray-traced lighting v4, [rt_world] rt4_sun_apply; mgsvcs_rt4.h): the sun's shadow traced by the vendored
// Phantom FX core through Fox's own scene (every loaded model, vegetation with its real alpha, characters, terrain to 16 km),
// denoised (AMD FidelityFX Shadow Denoiser), at the render size, 1 = sunlit. x = 1: the rays are the shadow (in place of the
// game's maps, the far rays / S1, the screen-space far mask and T1, which they all hold); x = 2: the darker of the game's
// maps and the rays (the maps' contact detail kept near). y = 1: the rays hold the terrain (T1 skipped). Unbound: zeros = off.
cbuffer cMgsvcsRt4Sun : register(b7)
{
    float4 g_rt4P;
};
Texture2D<float> g_rt4Shadow : register(t20);

float SsFarVis(float2 pxy, float dist)
{
    if (g_ssfP.x < 0.5)
    {
        return 1.0;
    }
    const float w = saturate((dist - g_ssfP.y) / max(g_ssfP.z, 1e-3)) * saturate(g_ssfP.w);
    if (w <= 0.0)
    {
        return 1.0;
    }
    const float m = g_ssfMask.Load(int3(int2(pxy), 0));
    return m == m ? lerp(1.0, saturate(m), w) : 1.0;
}

// Fox's cascade pick for a view-space position (shadow_pos = cascade 0 clip position). Returns the cascade
// level (0..3) in .x, the cascade-local clip xy in .yz and the comparison depth in .w. Instruction for
// instruction from the disassembly (CalcCascadeShadowUVWithCascadeBlend).
// The ray pass's sun visibility here (rt_vis_cs.hlsl output y high half; ADR-0042 / R2a). The result is a few frames old: the
// point is found where it was on screen in the frame the rays were traced for (that frame's camera, the positions' extra row, as
// rt_resolve_cs.hlsl does; 2026-10-21, human: "as I move the camera or get near / far the shadows keep disappearing and
// appearing": the lookup at this pixel's own place matched nothing while the view moved or zoomed), then the stored points that
// are still this pixel's surface are averaged over the 3 x 3 half-res neighbourhood, nearer ones weighing more. False when none
// (moving things, newly seen surfaces, not traced: nearer than the rays' start, facing away): the caller keeps its own.
bool RaySunVis(float3 viewPos, float2 pxy, out float vis)
{
    vis = 1.0;
    float3 pw = float3(dot(g_scene[8].xyz, viewPos), dot(g_scene[9].xyz, viewPos), dot(g_scene[10].xyz, viewPos)) +
        (float3(g_scene[8].w, g_scene[9].w, g_scene[10].w) - g_rtSunE.xyz);
    float dist = length(viewPos);
    float tol = 0.03 + 0.01 * dist;   // the resolve's
    int2 q0 = int2(pxy * 0.5);
    int2 qmax = int2(g_rtSunP.yz) - 1;
    {
        // extra row (rt_prep_cs.hlsl): 1..3 that frame's camera rows, 4 its projection, 5 (centre offset, full-res size),
        // 6 its camera - E (w = 1 valid)
        uint hr = (uint)g_rtSunP.z;
        float4 r8 = g_rtPos.Load(int3(1, hr, 0));
        float4 r9 = g_rtPos.Load(int3(2, hr, 0));
        float4 r10 = g_rtPos.Load(int3(3, hr, 0));
        float4 pj = g_rtPos.Load(int3(4, hr, 0));
        float4 c28 = g_rtPos.Load(int3(5, hr, 0));
        float4 ce = g_rtPos.Load(int3(6, hr, 0));
        if (ce.w > 0.5 && c28.z > 0.0)
        {
            float3 dd = pw - ce.xyz;
            float3 vv = dd.x * r8.xyz + dd.y * r9.xyz + dd.z * r10.xyz;   // world -> that frame's view (orthonormal rows)
            if (vv.z > 0.01)
            {
                float2 cl = vv.xy / (pj.xy * vv.z) + c28.xy;
                float2 pf = float2((cl.x * 0.5 + 0.5) * c28.z, (0.5 - cl.y * 0.5) * c28.w);
                float2 hq = (pf - 1.0) * 0.5 + 0.5;
                q0 = all(abs(hq) < 1e6) ? int2(floor(hq)) : q0;
            }
        }
    }
    float sum = 0.0;
    float wsum = 0.0;
    [unroll]
    for (int oy = -1; oy <= 1; ++oy)
    {
        [unroll]
        for (int ox = -1; ox <= 1; ++ox)
        {
            int2 q = q0 + int2(ox, oy);
            if (any(q < 0) || any(q > qmax))
            {
                continue;
            }
            float4 P = g_rtPos.Load(int3(q, 0));
            float e = P.w > 0.0 ? length(P.xyz - pw) : 1e9;
            if (e < tol)
            {
                float sv = f16tof32(g_rtOut.Load(int3(q, 0)).y >> 16);
                if (sv >= 0.0)
                {
                    float w = 1.0 - e / tol;
                    sum += w * sv;
                    wsum += w;
                }
            }
        }
    }
    if (wsum > 0.0)
    {
        vis = sum / wsum;
        return true;
    }
    // A surface the rays' frame did not see here (2026-10-22, human: "snake leaves a trail if he's blocking the rt shadows at
    // the distance"): the camera turned past Snake, a tree or a wall since that frame, so its point lies under the near
    // object's silhouette there and the 3 x 3 finds only that object. Without an answer the far shadow fell back to lit for
    // the frames until the next rays: a lit strip trailing every near silhouette. The nearest stored point of the same surface
    // further out (rings of 2 / 4 / 6 / 8 half-res pixels, within 1.5 x the tolerance) answers instead.
    static const int2 kRing[8] = { int2(1, 0), int2(-1, 0), int2(0, 1), int2(0, -1), int2(1, 1), int2(-1, 1), int2(1, -1),
        int2(-1, -1) };
    float best = tol * 1.5;
    bool found = false;
    [loop]
    for (int r = 2; r <= 8 && !found; r += 2)
    {
        [unroll]
        for (int k = 0; k < 8; ++k)
        {
            int2 q = q0 + kRing[k] * r;
            if (any(q < 0) || any(q > qmax))
            {
                continue;
            }
            float4 P = g_rtPos.Load(int3(q, 0));
            float e = P.w > 0.0 ? length(P.xyz - pw) : 1e9;
            if (e < best)
            {
                float sv = f16tof32(g_rtOut.Load(int3(q, 0)).y >> 16);
                if (sv >= 0.0)
                {
                    best = e;
                    vis = sv;
                    found = true;
                }
            }
        }
    }
    return found;
}

// The far sun shadow at this pixel: the cached far sun map (ADR-0056 S1) where it holds the point, else the far rays (R2a,
// RaySunVis) when they are on. False when neither answers (the caller keeps its own).
bool FarSunVis(float3 viewPos, float3 N, float2 pxy, bool raysOn, out float vis)
{
    vis = 1.0;
    bool got = false;
    if (g_s1P.x > 0.5)
    {
        const float3 pW = float3(dot(g_scene[8].xyz, viewPos), dot(g_scene[9].xyz, viewPos), dot(g_scene[10].xyz, viewPos)) +
            float3(g_scene[8].w, g_scene[9].w, g_scene[10].w);
        const float3 nW = float3(dot(g_scene[8].xyz, N), dot(g_scene[9].xyz, N), dot(g_scene[10].xyz, N));
        bool ok = false;
        const float sv = SunCacheVis(pW, nW, ok);
        if (ok)
        {
            vis = sv;
            got = true;
        }
    }
    if (!got && raysOn)
    {
        float rv = 1.0;
        got = RaySunVis(viewPos, pxy, rv);
        vis = got ? rv : vis;
    }
    return got;
}

float4 PickCascade(float3 shadowPos, float2 pxy, float res)
{
    float uvArea = 1.0 - 8.0 / res;
    float areaLv0 = uvArea * uvArea;
    float rv = 0.0;
    float areaOth = areaLv0;
    if (g_scene[19].w != 0.0)
    {
        float2 n = g_RandomTexture.SampleLevel(g_samplerLinear_Wrap, pxy * 0.03125, 0).xy;
        float m = max(n.y, n.x);
        rv = m * 0.0025;
        float t = (1.0 / res) * (m * res / 4.0);
        float a = uvArea - t;
        areaOth = a * a;
    }
    float shadowDepth = g_scene[16].w;
    float4 lv1 = float4(g_scene[16].x, g_scene[17].x, g_scene[18].x, g_scene[19].x);
    float4 lv2 = float4(g_scene[16].y, g_scene[17].y, g_scene[18].y, g_scene[19].y);
    float4 lv3 = float4(g_scene[16].z, g_scene[17].z, g_scene[18].z, g_scene[19].z);
    float4 p0 = float4(shadowPos, 0.0);
    float4 p1 = float4(lv1.xyz + shadowPos * lv1.w, 1.0);
    float4 p2 = float4(lv2.xyz + shadowPos * lv2.w, 2.0);
    float4 p3 = float4(lv3.xyz + shadowPos * lv3.w, 3.0);
    p0.z = shadowDepth * (p0.z + 1.0);
    p1.z = shadowDepth * (p1.z + 1.0);
    p2.z = shadowDepth * (p2.z + 1.0);
    p3.z = shadowDepth * (p3.z + 1.0);

    float4 j1 = float4(areaLv0 >= p0.x * p0.x ? 1.0 : 0.0, areaLv0 >= p0.y * p0.y ? 1.0 : 0.0, p0.z >= rv ? 1.0 : 0.0, 0.0);
    float4 j2 = float4(areaOth >= p1.x * p1.x ? 1.0 : 0.0, areaOth >= p1.y * p1.y ? 1.0 : 0.0, p1.z >= rv ? 1.0 : 0.0, 0.0);
    float4 j3 = float4(areaOth >= p2.x * p2.x ? 1.0 : 0.0, areaOth >= p2.y * p2.y ? 1.0 : 0.0, p2.z >= rv ? 1.0 : 0.0, 0.0);

    float mask0 = j1.x * j1.y * j1.z;
    float hit0 = 1.0 - mask0;
    float mask1 = j2.x * j2.y * j2.z * hit0;
    float hit1 = (1.0 - mask1) * hit0;
    float mask2 = hit1 * (j3.x * j3.y * j3.z);
    float hit2 = hit1 * (1.0 - mask2);
    float mask3 = hit2;
    float4 r = p0 * mask0 + p1 * mask1 + p2 * mask2 + p3 * mask3;   // (x, y, z, level)
    return float4(r.w, r.x, r.y, max(r.z, 0.000001));
}

// Cascade-local clip xy -> atlas uv (4 cascades in a 2x2 layout, y flipped), as in the disassembly.
float2 CascadeAtlasUv(float level, float2 clipXY, float halfPix)
{
    float2 uv = clipXY * 0.5 + 0.5;
    uv.y = 1.0 - uv.y;
    uv *= 0.5;
    uv = min(uv, 1.0 - halfPix * 2.0);
    float oy = saturate(level - 1.0);
    float2 offs = float2(level * 0.5 - oy, oy * 0.5);
    return uv + offs + halfPix;
}

// Fox's filtered shadow: four comparison taps (each a hardware 2x2 PCF) at +-0.375..0.625 px, the offsets
// alternating per pixel (2x2 dither), then (1 - mean)^2. Returns 1 = lit.
float FoxShadow(float2 uv, float z, float2 pxy, float res)
{
    float4 d = step(0.3, frac(pxy.xyxy * 0.5)) * 2.0 - 1.0;
    float4 off = (d * 0.125 + float4(0.5, 0.5, -0.5, -0.5)) * (1.0 / res);
    float s = g_ShadowTexture.SampleCmpLevelZero(g_samplerShadowCmp, uv + off.xy, z);
    s += g_ShadowTexture.SampleCmpLevelZero(g_samplerShadowCmp, uv + off.zy, z);
    s += g_ShadowTexture.SampleCmpLevelZero(g_samplerShadowCmp, uv + off.xw, z);
    s += g_ShadowTexture.SampleCmpLevelZero(g_samplerShadowCmp, uv + off.zw, z);
    s = 1.0 - s * 0.25;
    return s * s;
}

#include "sun_shadow_soft.hlsli"
#include "pfx_pcss.hlsli"   // ADR-0069 am. 12: Phantom FX's PCSS, shadow mode 2 (side-by-side with ours)
#include "sun_brdf.hlsli"
#include "atmo_sky.hlsli"

struct Output
{
    float4 diffuse : SV_Target0;
    float4 specular : SV_Target1;
};

Output main(float4 position : SV_Position, float4 clipPos : TEXCOORD0, float4 samplePos : TEXCOORD1)
{
    Output o;
    float2 pxy = position.xy - 0.5;
    float2 uv = samplePos.xy / samplePos.w;
    float3 encN = g_NormalTexture.Sample(g_samplerPoint_Wrap, uv).xyz;
    float4 specTex = g_SpecularTexture.Sample(g_samplerPoint_Wrap, uv);
    float depth = g_DepthTexture.Sample(g_samplerPoint_Wrap, uv).x;
    float roughness = specTex.x;
    float specularMap = specTex.y;
    float materialIndex = specTex.z;
    float translucent = specTex.w;

    // Fox's view-space normal decode: xy = rg * 2 - 1, z = 2 b^2 - 1, xy rescaled to sqrt(1 - z^2).
    float2 nxy = encN.xy * 2.0 - 1.0;
    float nz = 2.0 * encN.z * encN.z - 1.0;
    float oneMinusZz = 1.0 - nz * nz;
    float2 N2 = (oneMinusZz * nxy) * rsqrt(dot(nxy, nxy) * oneMinusZz + 0.0);
    float3 N = float3(N2, nz);

    // View position (NGetViewPos): screen = clip.xy / clip.w - centre offset, z = param.z / (depth - param.w).
    float2 screen = clipPos.xy / clipPos.w - g_scene[28].xy;
    float4 proj = g_scene[21];
    float2 vxy = screen * proj.xy;
    float vz = proj.z / (depth - proj.w);
    float3 viewPos = float3(vxy * vz, vz);
    const float2 pixelStep = float2(ddx(screen.x), ddy(screen.y));   // shadow mode 2's receiver plane (outside any branch)
    float4 vp4 = float4(viewPos, 1.0);
    float3 E = viewPos * rsqrt(dot(viewPos, viewPos));

    float3 L = g_light[0].xyz;
    float3 lightColor = g_scene[23].z * g_light[1].xyz;
    if (g_sunP3.y > 0.0)
    {
        // ADR-0030 extended (B): the sun's colour = what reaches the ground through the model's air (more air at a low sun ->
        // orange-red); brightness = Fox's, dimmed by the extra haze of bad weather (vertical Mie depth ~0.0106 per haze unit,
        // x the air mass of the sun's path, Kasten-Young)
        float3 Lw = normalize(float3(dot(g_scene[8].xyz, L), dot(g_scene[9].xyz, L), dot(g_scene[10].xyz, L)));
        float muS = g_sunP5.x > -1.5 ? g_sunP5.x : Lw.y;
        float3 T = g_atmoTrans.SampleLevel(g_samplerLinear_Clamp, AtmoTransUv(kAtmoRg + ATMO_CAM_H, muS), 0).rgb;
        float lumT = dot(T, float3(0.2126, 0.7152, 0.0722));
        float lumF = dot(lightColor, float3(0.2126, 0.7152, 0.0722));
        float elevDeg = degrees(asin(clamp(muS, -1.0, 1.0)));
        float airMass = 1.0 / (max(muS, 0.0) + 0.50572 * pow(max(elevDeg + 6.07995, 0.01), -1.6364));
        float dim = exp(-(max(g_sunP3.z, 1.0) - 1.0) * 0.0106 * min(airMass, 40.0));
        float3 phys = lumT > 1e-6 ? T * (lumF / lumT) * dim : lightColor;
        lightColor = lerp(lightColor, all(phys == phys) ? phys : lightColor, saturate(g_sunP3.y));
    }
    float discRadius = g_light[1].w;

    // developer test view "where each shadow comes from" (g_sunP1.w = 5): how much shade each source gives this pixel
    float dbgRay = 0.0;    // the far rays (R2a)
    float dbgFox = 0.0;    // the game's shadow map
    float dbgMiss = 0.0;   // the far rays were wanted here but had no answer (lit)
    float dbgT1 = 0.0;     // the terrain (ADR-0056 T1)
#if MGSVCS_SUN_DISTANT
    float outShadow = 1.0;   // Fox's distant pass: shadow fixed at 1
    // past the cascades: the cached far sun map (ADR-0056 S1) or the rays' visibility (R2a, and the archived ray sun shadows)
    const bool raysOnD = g_rtSunP.x > 0.5 && g_rtSunE.w > 0.5;
    if (raysOnD || g_s1P.x > 0.5)
    {
        float rv;
        if (FarSunVis(viewPos, N, pxy, raysOnD, rv))
        {
            outShadow = rv;
            dbgRay = 1.0 - rv;
        }
        else
        {
            dbgMiss = 1.0;
        }
    }
#else
    // ---- shadow ----
    // Distance fade first (it only needs the view position): where it reaches 1 the shadow term drops out of
    // outShadow = shadow + (1 - shadow) * range, so the shadow lookups can be skipped there (exact, also in mode 0).
    float3 baseV = viewPos - float3(0.0, 0.0, g_light[8].x);
    float lenStart = max(length(baseV) - g_light[8].y, 0.0);
    float range = saturate(lenStart * g_light[6].x) * (baseV.z >= 0.0 ? 1.0 : 0.0);
    range *= range;
    float LN0 = dot(L, N);
    float shadow = 1.0;
    [branch]
    if (range < 0.999)
    {
        float res = g_scene[29].x;
        float3 shadowPos = float3(dot(vp4, g_scene[12]), dot(vp4, g_scene[13]), dot(vp4, g_scene[14]));
        float4 cas = PickCascade(shadowPos, pxy, res);
        float2 atlasUv = CascadeAtlasUv(cas.x, cas.yz, 0.5 / res);
        // soft shadows only where the shadow can show: facing the sun, or translucent (leaves)
        if (g_sunP0.x > 0.5 && (LN0 > 0.0 || translucent > 0.05))
        {
            float4 dbg;
            if (g_sunP0.x > 1.5)
            {
                // ADR-0069 am. 12: Phantom FX's PCSS in place of ours, everything else in this pass the same
                shadow = PfxSunPcss(cas, atlasUv, viewPos, screen, pixelStep, pxy, g_sunP5.y, g_sunP5.z);
                dbg = float4(0.0, 0.0, 0.0, 0.0);
            }
            else
            {
                shadow = SoftSunShadow(atlasUv, cas, N, L, discRadius, pxy, res, dbg);
            }
            if (g_sunP1.w > 0.5 && g_sunP1.w < 4.5)
            {
                // debug (emulator): 1 = blocker count / taps, 2 = mean blocker distance (m, /20), 3 = penumbra / max, 4 = radius in texels / 16
                float v = g_sunP1.w < 1.5 ? dbg.x / max(g_sunP1.x, 1.0) : (g_sunP1.w < 2.5 ? dbg.y / 20.0 : (g_sunP1.w < 3.5 ? dbg.z / max(g_sunP0.z, 0.001) : dbg.w / 16.0));
                Output od;
                od.diffuse = float4(v, v, v, 1.0);
                od.specular = float4(0, 0, 0, 1);
                return od;
            }
        }
        else
        {
            shadow = FoxShadow(atlasUv, cas.w, pxy, res);
        }
    }

    float outShadow = shadow + (1.0 - shadow) * range;
    dbgFox = (1.0 - shadow) * (1.0 - range);
    // R2a (RT stage, 2026-10-20, [lighting] rt_sun_far): where Fox fades its maps out (range 0 -> 1, the last cascade's
    // sphere), it fades to the rays' visibility instead of to lit, so the far shadows continue the near ones (one source each)
    // ADR-0056 S1 (2026-10-22): the cached far sun map first where it holds the point, the far rays elsewhere
    const bool raysOnF = g_rtSunP.x > 0.5 && g_rtSunP.w > 0.5 && g_rtSunE.w > 0.5;
    if ((raysOnF || g_s1P.x > 0.5) && range > 0.0)
    {
        float rv;
        if (FarSunVis(viewPos, N, pxy, raysOnF, rv))
        {
            outShadow = shadow + (rv - shadow) * range;
            dbgRay = (1.0 - rv) * range;
        }
        else
        {
            dbgMiss = range;
        }
    }
    outShadow = saturate(outShadow - g_light[6].w);

    // ---- ray-traced sun shadow (ADR-0042): archived mode (g_rtSunP.w = 0, the developer switch): static one-sided geometry
    // traced toward the sun at any distance, the darker of the two wins (the maps keep leaves, grass, characters and off-screen
    // casters). R2a (g_rtSunP.w = 1) is above: no stacking, the rays only where the maps end.
    if (g_rtSunP.x > 0.5 && g_rtSunP.w < 0.5 && g_rtSunE.w > 0.5)
    {
        float rv;
        if (RaySunVis(viewPos, pxy, rv))
        {
            outShadow = min(outShadow, rv);
        }
    }
#endif
    // ADR-0069 L2b: the ray-traced shadow through the engine scene (one source for objects, leaves, characters and terrain)
    const bool rt4On = g_rt4P.x > 0.5;
    if (rt4On)
    {
        const float rv = g_rt4Shadow.Load(int3(position.xy, 0));
        if (rv == rv)
        {
            outShadow = g_rt4P.x < 1.5 ? saturate(rv) : min(outShadow, saturate(rv));
        }
    }
    // ADR-0061 X1: the screen-space far shadows, the darker of the two (both see objects); before the weather, which fades both.
    // The rays (mode 1) already hold every caster it could see.
    if (!(rt4On && g_rt4P.x < 1.5))
    {
        outShadow = min(outShadow, SsFarVis(pxy, length(viewPos)));
    }
    outShadow = lerp(outShadow, 1.0, saturate(g_sunP3.x));   // atmosphere: diffuse sky -> weaker sun shadows

#if MGSVCS_SUN_DISTANT
    float cloudMask = 1.0;   // Fox's distant pass has no cloud texture (and cPSObject is not its)
#else
    float2 cloudPos = float2(dot(g_obj[9], vp4), dot(g_obj[10], vp4));
    float cloudTex = g_CloudTexture.Sample(g_samplerLinear_Wrap, cloudPos).x;
    float cs = saturate((1.0 / g_obj[12].z) * cloudTex);
    cs = cs * cs * (3.0 - 2.0 * cs);
    float cloudMask = saturate(g_obj[12].w * cs);
#endif
    // ADR-0056 T1: the terrain's own shadow at every distance (Fox's maps hold no terrain, so nothing is counted twice; the far
    // sun rays skip terrain casters while this is on). Before the clouds and the specular share, so both follow it
    if (g_svP.x > 0.5 && !(rt4On && g_rt4P.y > 0.5))   // ADR-0069: the rays hold the terrain (no double terrain shadow)
    {
        float3 svPw = float3(dot(g_scene[8].xyz, viewPos), dot(g_scene[9].xyz, viewPos), dot(g_scene[10].xyz, viewPos)) +
            float3(g_scene[8].w, g_scene[9].w, g_scene[10].w);
        const float tv = TerrainSunVis(svPw, length(viewPos));
        outShadow *= lerp(tv, 1.0, saturate(g_sunP3.x));   // the weather fades it as the rest
        dbgT1 = 1.0 - tv;
    }
    if (g_sunP1.w > 4.5 && g_sunP1.w < 5.5)
    {
        // the test view: shade from the far rays in red, the game's shadow map in green, the terrain (T1) in blue; white where
        // the far rays were wanted but had no answer (that part fell back to lit). Unshaded = dark.
        Output od;
        od.diffuse = float4(0.04 + float3(dbgRay + dbgMiss, dbgFox + dbgMiss, dbgT1 + dbgMiss), 1.0);
        od.specular = float4(0.0, 0.0, 0.0, 1.0);
        return od;
    }
    float3 dbgCloud = float3(-1.0, -1.0, -1.0);   // g_sunP3.w = 2 (developer debug): the lookup's u, v and the mask
    if (g_sunP3.w > 0.5)
    {
        // ADR-0044 B2: the volumetric clouds' own shadow. The point's world position, then where its ray toward the sun crosses
        // the cloud-base plane, looked up in the clouds' shadow map (past it: the map's mean)
        float3 eyeW = float3(g_scene[8].w, g_scene[9].w, g_scene[10].w);
        float3 pW = float3(dot(g_scene[8].xyz, viewPos), dot(g_scene[9].xyz, viewPos), dot(g_scene[10].xyz, viewPos)) + eyeW;
        float3 Lw = float3(dot(g_scene[8].xyz, g_light[0].xyz), dot(g_scene[9].xyz, g_light[0].xyz),
            dot(g_scene[10].xyz, g_light[0].xyz));
        float ll = length(Lw);
        Lw = ll > 1e-5 ? Lw / ll : float3(0.0, 1.0, 0.0);
        cloudMask = 1.0;
        if (Lw.y > 0.02)
        {
            float2 xz = pW.xz + Lw.xz / Lw.y * (g_sunP4.w - pW.y);
            float2 uv = (xz - g_sunP4.xy) * g_sunP4.z;
            // past the map (land ~7.5-17.5 km away and more: the far mountains) the map's mean, its 1 x 1 mip, faded in over
            // its outer 10 %; was no cloud shadow there, so far land stayed sunlit under a rain deck (screenshot 20261019130625)
            float tMean = g_cloudShadow.SampleLevel(g_samplerLinear_Clamp, float2(0.5, 0.5), 8.0);
            float edge = saturate(min(min(uv.x, uv.y), min(1.0 - uv.x, 1.0 - uv.y)) * 10.0);
            float t = edge > 0.0 ? g_cloudShadow.SampleLevel(g_samplerLinear_Clamp, uv, 0.0) : tMean;
            t = lerp(tMean, t, edge);
            cloudMask = t == t ? saturate(t) : 1.0;
            dbgCloud = float3(uv, cloudMask);
        }
    }
    outShadow *= cloudMask;
#if MGSVCS_SUN_DISTANT
    // no distance fade; Fox's distant pass has no shadow floor row (shadow 1): our cloud shadow dims the specular as well
    float shadowRateSpec = outShadow;
#else
    float fadePower = 1.0 - saturate((viewPos.z - g_obj[11].x) * g_obj[11].y);
    outShadow *= fadePower * fadePower;

    float shadowRateSpec = max(outShadow, g_light[7].x);
#endif

    // ---- light ----
    float LN = dot(L, N);
    float3 refl = E + 2.0 * dot(-E, N) * N;     // reflect(E, N)
    float len = length(refl - L);
    float rate = saturate(discRadius / len);
    float3 Ln2 = normalize(L + (refl - L) * rate);
    float3 H = normalize(-E + Ln2);
    float HN = saturate(dot(H, N));
    float LH = dot(H, L);

    float4 material1 = g_MaterialTexture.Sample(g_samplerPoint_Clamp, float2(materialIndex, 0.25));
    float4 material0 = g_MaterialTexture.Sample(g_samplerPoint_Clamp, float2(materialIndex, 0.75));
    float3 specColor = material1.xyz;
    float F0 = material0.x;
    float anisoRoughness = material0.w;
    float Fs = g_lut1.Sample(g_samplerLinear_Clamp, float2(LH, F0)).x;

    float LNtrans = saturate(max(translucent * material1.w, LN + translucent * (1.0 - LN * LN)));
    float3 Ks = specularMap * specColor;

    float NV = saturate(dot(N, -E));
    float3 pv = float3(HN, roughness, anisoRoughness);
    pv = pv * pv;
    pv = pv * float3(0.984375, 0.9375, 0.9375) + float3(0.0078125, 0.03125, 0.03125);
    float2 lut = g_lut2.Sample(g_samplerLinear_Clamp, pv).xy;
    lut = lut * lut;
    float lobe = lut.x / lut.y;
    // Our BRDF: GGX with Fox's width and energy (hair / anisotropic materials keep Fox's lobe), dual lobe on skin.
    if (g_sunP2.x > 0.5 && anisoRoughness < 0.02)
    {
        lobe = SunSpecLobe(HN, LN, NV, roughness, round(materialIndex * 255.0), g_sunP2.y, g_sunP2.w);
    }
    float specPower = lobe * Fs;
    float specErrorMask = saturate(LN * 4.0);
    float3 specular = lightColor * Ks * (specErrorMask * specPower);
    if (g_sunP2.z > 0.0)
    {
        LNtrans *= SunBurleyRatio(LN, NV, LH, roughness, g_sunP2.z);
    }
    float3 diffuse = lightColor * LNtrans;

    float3 outDiffuse = outShadow * diffuse;
    float3 outSpecular = shadowRateSpec * specular;

#if MGSVCS_SUN_ES
    // sky reflection (dual-paraboloid sky map in the top-left of t15), scaled by the sun shadow
    float3 R = E - 2.0 * dot(E, N) * N;
    float EH = saturate(dot(-E, N));
    float fres = g_lut1.Sample(g_samplerLinear_Clamp, float2(EH, max(F0, g_light[2].z))).x;
    float2 cc = -R.xy;
    cc = cc * 0.96875 * 0.5 + 0.5;
    float2 skyUv = cc * float2(0.25, 0.125);
    if (R.z > 0.0)
    {
        skyUv.x += 0.25;
    }
    float2 skyRate = g_SkyReflectTexture.Sample(g_samplerLinear_Clamp, skyUv).xy * 4.0;
    float roughSky = saturate(roughness * 1.428 - 0.3);
    float3 skyRefColor = (skyRate.x + roughSky * (skyRate.y - skyRate.x)) * g_light[3].xyz;
    float spcRate = specularMap * (fres * ((1.0 - roughness) * 0.5));
    float3 envSpecular = specColor * (spcRate * skyRefColor);
    float envRate = max(outShadow, g_light[2].x) * g_light[2].y;
    outSpecular += envRate * envSpecular;
#endif

    o.diffuse = float4(outDiffuse, 1.0);
    o.specular = float4(outSpecular, 1.0);
    if (g_sunP3.w > 1.5)
    {
        // developer debug (ADR-0044 B2): the cloud shadow lookup instead of sunlight, for a snapshot to read back
        o.diffuse = float4(dbgCloud, 1.0);
        o.specular = float4(0.0, 0.0, 0.0, 1.0);
    }
    return o;
}
