// ORIGINAL_HASH: ba4c81e1f2d4e250 (point light without shadow map; Fox: SSLighting2_Point_NoShadow)
// With LL_SPOT = 1: the spot light without shadow map (Fox: SSLighting2_Spot_NoShadow_ps, e.g. the flashlight); hash found at run
// time by source name. Same bindings and inputs; attenuation and cone from the shadowed twin 9cc3e1a202c8a662.
// GAME_BUILD: 1.0.15.4
// Our copy of Fox's unshadowed point light (ADR-0035 B1 route 2), written from the disassembly of the shadowed twin
// SSLighting2_Point_ps (analysis/raw: 226e94c143753ba4) with its shadow-map code removed, checked against Fox's own
// DXBC in tests/emu/light_emu.cpp. With g_llP0.x = 0 (strength) it is Fox's light. With strength > 0 the light is
// shadowed by a short screen-space march through the depth buffer toward the light centre: lanterns, lamps and
// fires that Fox draws without a shadow map then shade the things around them.
//
// Bindings (same as Fox's): t0 view normal, t1 specular/material, t2 depth, t8 specular-power 3D LUT, t9 fresnel LUT,
// t10 material table; s8 point wrap, s9 point clamp, s11 linear clamp; cb2 cPSScene, cb3 cPSLight, cb4 cPSMaterial.
// Ours: b12 settings; ray-traced lamp shadows (ADR-0042): b13 (origin of the ray positions, on), t13 lamp ray result,
// t14 its positions, t15 the lamp memory (voxel_lamps_cs.hlsl).

cbuffer cPSScene : register(b2)
{
    float4 g_scene[30];   // [21] projection param, [23].z exposure, [28].xy centre offset
};
cbuffer cPSLight : register(b3)
{
    float4 g_light[9];    // [3].xyz light position (view space), [4] colour (w = size), [6] x add_dist, w falloff, [8] rates
};
cbuffer cPSMaterial : register(b4)
{
    float4 g_mat[8];      // [7].x inner range
};
cbuffer cMgsvcsLocalLight : register(b12)
{
    float4 g_llP0;        // x shadow strength (0 = Fox), y max ray length (m), z occluder thickness (m), w steps
    float4 g_llP1;        // x light body radius (m): occluders closer than this to the light are ignored, y bias (m),
                          // z voxel shadow amount (0 = off), w light source radius (m) for the soft voxel penumbra
    float4 g_llP2;        // BRDF (sun_brdf.hlsli, shared [sun_brdf] settings): x GGX on, y skin dual lobe, z Burley, w grazing
};

SamplerState g_samplerPoint_Wrap : register(s8);
SamplerState g_samplerPoint_Clamp : register(s9);
SamplerState g_samplerLinear_Clamp : register(s11);

cbuffer cMgsvcsRtLamp : register(b13)
{
    float4 g_rtLE;   // xyz origin of the ray positions (world - E), w = 1 valid
    float4 g_rtLP;   // x = 1 ray lamp shadows on, y,z half-res size
};
Texture2D<uint4> g_rtLamp : register(t13);
Texture2D<float4> g_rtLPos : register(t14);
ByteAddressBuffer g_rtLampMem : register(t15);

Texture2D g_NormalTexture : register(t0);
Texture2D g_SpecularTexture : register(t1);
Texture2D g_DepthTexture : register(t2);
Texture3D g_lut2 : register(t8);
Texture2D g_lut1 : register(t9);
Texture2D g_MaterialTexture : register(t10);

struct Output
{
    float4 diffuse : SV_Target0;
    float4 specular : SV_Target1;
};

// Voxel world (ADR-0038 / ADR-0039): four nested levels around the camera (0.25 .. 2 m cells, up to 256 m), filtered into a
// density volume (voxel_dens_cs.hlsl). Lamp shadows traced through it see every static mesh and character, on screen or not.
#include "voxel_gi.hlsli"
#include "voxel_trace.hlsli"
#include "sun_brdf.hlsli"
Texture3D<float> g_voxDens : register(t20);
SamplerState g_voxSmp : register(s13);

float LlIgn(float2 p)
{
    return frac(52.9829189 * frac(dot(p, float2(0.06711056, 0.00583715))));
}

// Fox's view depth of a depth-buffer value (NGetViewPos): z = param.z / (depth - param.w).
float LlViewZ(float d)
{
    return g_scene[21].z / (d - g_scene[21].w);
}

// Distance along a ray (origin o, unit direction d) at which it enters the light body: the sphere of radius g_llP1.x around
// the light's own centre c (view space). Large when the ray misses it. The shadow target may be lifted out of a housing
// (VgFreeLightPos, up to 75 cm), so excluding only the last g_llP1.x before the target let a lantern's frame and cap shadow
// the wall behind it (snapshot 20261014_155239): occluders inside the body never count, wherever the target is.
float LlBodyEntry(float3 o, float3 d, float3 c)
{
    float3 oc = c - o;
    float tc = dot(oc, d);
    float h2 = dot(oc, oc) - tc * tc;
    float r2 = g_llP1.x * g_llP1.x;
    return h2 < r2 ? max(tc - sqrt(r2 - h2), 0.0) : 1e30;
}

// 1 = the light is visible from the point through the voxel world (g_llP1.w = how much it counts, 0 = off).
float VoxelVisibility(float3 viewPos, float3 lightPosV, float3 lightCentreV, float3 N, float2 pxy)
{
    if (g_llP1.z <= 0.0)
    {
        return 1.0;
    }
    float3 world = float3(dot(g_scene[8].xyz, viewPos) + g_scene[8].w, dot(g_scene[9].xyz, viewPos) + g_scene[9].w,
        dot(g_scene[10].xyz, viewPos) + g_scene[10].w);
    float3 lw = float3(dot(g_scene[8].xyz, lightPosV) + g_scene[8].w, dot(g_scene[9].xyz, lightPosV) + g_scene[9].w,
        dot(g_scene[10].xyz, lightPosV) + g_scene[10].w);
    float3 Nw = float3(dot(g_scene[8].xyz, N), dot(g_scene[9].xyz, N), dot(g_scene[10].xyz, N));
    float3 eye = g_scene[20].xyz;
    float3 start = world + Nw * (VgCellAt(eye, world) * 0.75);
    float3 toL = lw - start;
    float len = length(toL);
    float3 dir = toL / max(len, 1e-4);
    float stop = len - max(g_llP1.x, VgCellAt(eye, lw) * 1.5);   // skip the lantern's own voxels
    float3 cw = float3(dot(g_scene[8].xyz, lightCentreV) + g_scene[8].w, dot(g_scene[9].xyz, lightCentreV) + g_scene[9].w,
        dot(g_scene[10].xyz, lightCentreV) + g_scene[10].w);
    stop = min(stop, LlBodyEntry(start, dir, cw) - VgCellAt(eye, cw) * 0.5);   // and the body round the real centre
    if (stop <= 0.05)
    {
        return 1.0;
    }
    float tr = VgConeTransmittance(g_voxDens, g_voxSmp, eye, start, dir, stop, max(g_llP1.w, 0.02), 3.0);
    return lerp(1.0, tr, saturate(g_llP1.z));
}

// 1 = the light is visible from the point, 0 = something in the depth buffer is in the way. Marches from the surface
// toward the light centre in Fox's view space (x left, y up, z forward, VERIFIED with the sun pass); a ray sample
// counts as blocked when the visible surface at its screen position is nearer to the camera than the sample by
// more than the bias but less than the thickness (so thin things shadow, large far walls behind do not).
float LocalLightVisibility(float3 viewPos, float3 lightPos, float3 lightCentre, float3 N, float2 pxy)
{
    float strength = g_llP0.x;
    float3 toLight = lightPos - viewPos;
    float len = length(toLight);
    float3 L = toLight / max(len, 1e-4);
    float rayLen = min(len - g_llP1.x, g_llP0.y);     // stop at the light body: its own housing must not shadow
    rayLen = min(rayLen, LlBodyEntry(viewPos, L, lightCentre));   // round the real centre too (the target may be lifted)
    if (strength <= 0.0 || rayLen <= 0.05)
    {
        return 1.0;
    }
    int steps = clamp((int)g_llP0.w, 4, 48);
    float jitter = LlIgn(pxy);
    float thick = g_llP0.z;
    float bias = g_llP1.y;
    float4 proj = g_scene[21];
    uint tw;
    uint th;
    g_DepthTexture.GetDimensions(tw, th);
    float occ = 0.0;
    // start slightly off the surface along the normal and the light direction (receiver bias)
    float3 start = viewPos + N * (bias * 0.5) + L * bias;
    [loop]
    for (int i = 0; i < steps; ++i)
    {
        float u = (i + 0.25 + jitter * 0.5) / steps;   // half-step jitter only: less grain than full-step
        float t = rayLen * u * u + bias;             // denser near the surface (contact detail)
        float3 p = start + L * t;
        if (p.z <= 0.05)
        {
            break;
        }
        float2 ndc = p.xy / (p.z * proj.xy) + g_scene[28].xy;
        float2 uv = float2(ndc.x * 0.5 + 0.5, 0.5 - ndc.y * 0.5);
        if (any(uv < 0.0) || any(uv > 1.0))
        {
            break;                                    // left the screen: unknown, treat as open
        }
        float d = g_DepthTexture.Load(int3(int2(uv * float2(tw, th)), 0)).x;
        if (d > 0.0)
        {
            float sz = LlViewZ(d);
            float behind = p.z - sz;                  // > 0: the visible surface is nearer the camera than the sample
            // soft hit: ramps in over a few biases and out near the thickness, so the shadow edge is not binary noise
            float hit = smoothstep(bias, bias * 4.0, behind) * (1.0 - smoothstep(thick * 0.5, thick, behind));
            occ = max(occ, hit);
            if (occ >= 0.999)
            {
                break;
            }
        }
    }
    return lerp(1.0, 1.0 - occ, saturate(strength));
}

// Ray-traced visibility of the lamp at lightWorld (absolute world position) from viewPos (ADR-0042), or -1 when the ray result
// has nothing for this point / this lamp. The result is a few frames old: only stored points that are still this pixel's surface
// count (3x3 half-res neighbourhood); the lamp is found among each point's 4 traced lamps by its position in the lamp memory.
float RtLampVisibility(float3 viewPos, float3 lightWorld, float2 pxy)
{
    if (g_rtLP.x < 0.5 || g_rtLE.w < 0.5)
    {
        return -1.0;
    }
    float3 pw = float3(dot(g_scene[8].xyz, viewPos), dot(g_scene[9].xyz, viewPos), dot(g_scene[10].xyz, viewPos)) +
        (float3(g_scene[8].w, g_scene[9].w, g_scene[10].w) - g_rtLE.xyz);
    float tol = 0.05 + 0.004 * length(viewPos);
    int2 q0 = int2(pxy * 0.5);
    int2 qmax = int2(g_rtLP.yz) - 1;
    float sum = 0.0;
    float n = 0.0;
    [unroll]
    for (int oy = -1; oy <= 1; ++oy)
    {
        [unroll]
        for (int ox = -1; ox <= 1; ++ox)
        {
            int2 q = clamp(q0 + int2(ox, oy), int2(0, 0), qmax);
            float4 P = g_rtLPos.Load(int3(q, 0));
            if (P.w <= 0.0 || length(P.xyz - pw) > tol)
            {
                continue;
            }
            uint4 e = g_rtLamp.Load(int3(q, 0));
            [unroll]
            for (int k = 0; k < 4; ++k)
            {
                uint id = (e.x >> (8 * k)) & 255u;
                uint v8 = (e.y >> (8 * k)) & 255u;
                if (id == 255u || v8 == 255u)
                {
                    continue;
                }
                float3 lp = asfloat(g_rtLampMem.Load3(id * 96));
                if (length(lp - lightWorld) < 1.0)
                {
                    sum += v8 / 254.0;
                    n += 1.0;
                    break;
                }
            }
        }
    }
    return n > 0.0 ? sum / n : -1.0;
}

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

    float2 nxy = encN.xy * 2.0 - 1.0;
    float nz = 2.0 * encN.z * encN.z - 1.0;
    float oneMinusZz = 1.0 - nz * nz;
    float2 N2 = (oneMinusZz * nxy) * rsqrt(dot(nxy, nxy) * oneMinusZz + 0.0);
    float3 N = float3(N2, nz);

    float2 screen = clipPos.xy / clipPos.w - g_scene[28].xy;
    float4 proj = g_scene[21];
    float vz = proj.z / (depth - proj.w);
    float3 viewPos = float3(screen * proj.xy * vz, vz);
    float3 E = viewPos * rsqrt(dot(viewPos, viewPos));

    // light vector, distance falloff and colour (GetLightParam)
    float3 lightPos = g_light[3].xyz;
    float3 lightVec = lightPos - viewPos;
    float lightLen = sqrt(dot(lightVec, lightVec));
    float dist = max(g_mat[7].x, lightLen);
    float3 L = lightVec / lightLen;
#if LL_SPOT
    // SSLighting2_Spot (disassembly analysis/raw/mgsvcs_asm_9cc3e1a202c8a662.txt): att = 1/len^2 - len^2 x falloff, clamped to the
    // material's maxAttenuate; cone cut = pow(saturate((dot(spotDir, -toLight) - umbra) x 1/penumbra), e); no add distance.
    float l2 = lightLen * lightLen;
    float att = clamp(1.0 / l2 - l2 * g_light[6].w, 0.0, g_mat[7].w);
    float cut = pow(saturate((dot(g_light[5].xyz, -L) - g_light[7].x) * g_light[7].y), g_light[7].z);
    float3 lightColor = att * cut * g_light[4].xyz * g_scene[23].z;
#else
    dist += g_light[6].x;
    float d2 = dist * dist;
    float att = max(1.0 / d2 - d2 * g_light[6].w, 0.0);
    float3 lightColor = att * g_light[4].xyz * g_scene[23].z;
#endif
    float lightSize = saturate(max(g_light[4].w * 1.0 / dist * 0.9, 0.0));

    // the shadow term: Fox's NoShadow variant has none (1.0)
    // shadow rays aim at where the light leaves its housing (VgFreeLightPos: a fire inside its barrel is lifted above the rim)
    float3 shadowPos = lightPos;
    if (g_llP1.z > 0.0)
    {
        float3 lw = float3(dot(g_scene[8].xyz, lightPos) + g_scene[8].w, dot(g_scene[9].xyz, lightPos) + g_scene[9].w,
            dot(g_scene[10].xyz, lightPos) + g_scene[10].w);
        float lift = VgFreeLightPos(g_voxDens, g_voxSmp, g_scene[20].xyz, lw).y - lw.y;
        shadowPos = lightPos + g_scene[9].xyz * lift;   // world up, seen from the camera
    }
    float shadow = min(LocalLightVisibility(viewPos, shadowPos, lightPos, N, pxy),
        VoxelVisibility(viewPos, shadowPos, lightPos, N, pxy));
    {
        float3 lightWorld = float3(dot(g_scene[8].xyz, lightPos) + g_scene[8].w, dot(g_scene[9].xyz, lightPos) + g_scene[9].w,
            dot(g_scene[10].xyz, lightPos) + g_scene[10].w);
        float rtv = RtLampVisibility(viewPos, lightWorld, pxy);
        shadow = rtv >= 0.0 ? min(shadow, rtv) : shadow;   // ADR-0042: the darker of the two
    }

    // lightCalculate (as the sun pass)
    float LN = dot(L, N);
    float3 refl = E + 2.0 * dot(-E, N) * N;
    float len = length(refl - L);
    float rate = saturate(lightSize / len);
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
    // Our BRDF (as the sun pass): GGX with Fox's width and energy, dual lobe on skin; anisotropic materials keep Fox's lobe.
    if (g_llP2.x > 0.5 && anisoRoughness < 0.02)
    {
        lobe = SunSpecLobe(HN, LN, NV, roughness, round(materialIndex * 255.0), g_llP2.y, g_llP2.w);
    }
    float specPower = lobe * Fs;
    float specErrorMask = saturate(LN * 4.0);
    float3 specular = lightColor * Ks * (specErrorMask * specPower);
    if (g_llP2.z > 0.0)
    {
        LNtrans *= SunBurleyRatio(LN, NV, LH, roughness, g_llP2.z);
    }
    float3 diffuse = lightColor * LNtrans;

    // composite: Fox's unshadowed variant multiplies by cb3[8].y (diffuse) / cb3[8].x (specular) only; ours also by the
    // screen-space visibility
    o.diffuse = float4(shadow * diffuse * g_light[8].y, 1.0);
    o.specular = float4(shadow * specular * g_light[8].x, 1.0);
    return o;
}
