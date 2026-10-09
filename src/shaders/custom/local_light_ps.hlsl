// ORIGINAL_HASH: ba4c81e1f2d4e250 (point light without shadow map; Fox: SSLighting2_Point_NoShadow)
// GAME_BUILD: 1.0.15.4
// Our copy of Fox's unshadowed point light (ADR-0035 B1 route 2), written from the disassembly of the shadowed twin
// SSLighting2_Point_ps (analysis/raw: 226e94c143753ba4) with its shadow-map code removed, checked against Fox's own
// DXBC in tests/emu/light_emu.cpp. With g_llP0.x = 0 (strength) it is Fox's light. With strength > 0 the light is
// shadowed by a short screen-space march through the depth buffer toward the light centre: lanterns, lamps and
// fires that Fox draws without a shadow map then shade the things around them.
//
// Bindings (same as Fox's): t0 view normal, t1 specular/material, t2 depth, t8 specular-power 3D LUT, t9 fresnel LUT,
// t10 material table; s8 point wrap, s9 point clamp, s11 linear clamp; cb2 cPSScene, cb3 cPSLight, cb4 cPSMaterial.
// Ours: b12 settings.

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
};

SamplerState g_samplerPoint_Wrap : register(s8);
SamplerState g_samplerPoint_Clamp : register(s9);
SamplerState g_samplerLinear_Clamp : register(s11);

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

// 1 = the light is visible from the point through the voxel world (g_llP1.w = how much it counts, 0 = off).
float VoxelVisibility(float3 viewPos, float3 lightPosV, float3 N, float2 pxy)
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
float LocalLightVisibility(float3 viewPos, float3 lightPos, float3 N, float2 pxy)
{
    float strength = g_llP0.x;
    float3 toLight = lightPos - viewPos;
    float len = length(toLight);
    float3 L = toLight / max(len, 1e-4);
    float rayLen = min(len - g_llP1.x, g_llP0.y);     // stop at the light body: its own housing must not shadow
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
    dist += g_light[6].x;
    float d2 = dist * dist;
    float att = max(1.0 / d2 - d2 * g_light[6].w, 0.0);
    float3 lightColor = att * g_light[4].xyz * g_scene[23].z;
    float lightSize = saturate(max(g_light[4].w * 1.0 / dist * 0.9, 0.0));

    // the shadow term: Fox's NoShadow variant has none (1.0)
    float shadow = min(LocalLightVisibility(viewPos, lightPos, N, pxy), VoxelVisibility(viewPos, lightPos, N, pxy));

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

    float3 pv = float3(HN, roughness, anisoRoughness);
    pv = pv * pv;
    pv = pv * float3(0.984375, 0.9375, 0.9375) + float3(0.0078125, 0.03125, 0.03125);
    float2 lut = g_lut2.Sample(g_samplerLinear_Clamp, pv).xy;
    lut = lut * lut;
    float specPower = (lut.x / lut.y) * Fs;
    float specErrorMask = saturate(LN * 4.0);
    float3 specular = lightColor * Ks * (specErrorMask * specPower);
    float3 diffuse = lightColor * LNtrans;

    // composite: Fox's unshadowed variant multiplies by cb3[8].y (diffuse) / cb3[8].x (specular) only; ours also by the
    // screen-space visibility
    o.diffuse = float4(shadow * diffuse * g_light[8].y, 1.0);
    o.specular = float4(shadow * specular * g_light[8].x, 1.0);
    return o;
}
