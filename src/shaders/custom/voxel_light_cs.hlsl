// Voxel lighting (ADR-0039 steps 3 + 4): one thread per radiance-grid cell (6 levels x 64 x 32 x 64). PER-FRAME light, no history.
//  1. Surface memory: where visible pixels fell this frame, store the cell's average colour and direction in the persistent
//     surface grid (toroidal slot + world tag, voxel_rad.hlsli). Surface data only, never light.
//  2. Light: every cell with a known surface (seen now or before) is lit this frame by the sun (direction and colour from Fox's sun
//     light constants, shadow traced through the voxel world), the sky (Fox's sky tint, sky visibility traced upward) and every lamp
//     in the lamp memory (drawn this frame or in the last seconds, shadow cone-traced). lit = albedo x incoming light,
//     in Fox's diffuse-light units, stored as f16 for voxel_gi_cs.hlsl. Cells seen this frame store the light Fox gave them instead.
//
// t5 density (3D, stacked), s0 linear clamp, t6 accumulation (this frame), t7 lamp memory (128 x 96 bytes, world space, voxel_lamps_cs.hlsl),
// u0 surface grid (persistent), u1 lit grid; b2 cPSScene (deferred style), b11 sun cPSLight copy, b12 (x sky, y lamps, z sun scale).
#include "voxel_gi.hlsli"
#include "voxel_rad.hlsli"
#include "voxel_trace.hlsli"

#define LAMP_TABLE 128
#define LAMP_ENTRY 96

cbuffer cPSScene : register(b2)
{
    float4 g_scene[30];
};
cbuffer cSunLight : register(b11)
{
    float4 g_sun[9];   // [0] direction to the sun (view space), [1] colour, [3] sky tint
};
cbuffer cMgsvcsVoxLight : register(b12)
{
    float4 g_lp;   // x sky scale, y lamp scale, z sun scale
};

Texture3D<float> g_dens : register(t5);
SamplerState g_lin : register(s0);
ByteAddressBuffer g_acc : register(t6);
ByteAddressBuffer g_lamps : register(t7);
RWByteAddressBuffer g_surf : register(u0);
RWByteAddressBuffer g_lit : register(u1);

float3 ToWorldDir(float3 v)
{
    return float3(dot(g_scene[8].xyz, v), dot(g_scene[9].xyz, v), dot(g_scene[10].xyz, v));
}

float3 ToWorldPos(float3 v)
{
    return ToWorldDir(v) + float3(g_scene[8].w, g_scene[9].w, g_scene[10].w);
}

uint PackRgb8(float3 c)
{
    uint3 q = (uint3)(saturate(c) * 255.0 + 0.5);
    return q.x | (q.y << 8) | (q.z << 16);
}

float3 UnpackRgb8(uint v)
{
    return float3(v & 255u, (v >> 8) & 255u, (v >> 16) & 255u) / 255.0;
}

[numthreads(4, 4, 4)]
void main(uint3 id : SV_DispatchThreadID)
{
    int level = (int)(id.z >> 6);   // VR_DZ = 64
    int3 c = int3(id.x, id.y, (int)(id.z & 63u));
    if (id.x >= VR_DX || id.y >= VR_DY || level >= VG_LEVELS)
    {
        return;
    }
    float3 eye = g_scene[20].xyz;
    uint idx = VrIndex(c, level);
    int3 w = VrWorldCell(eye, c, level);
    int3 sc = VrWrap(w);
    uint sAddr = VrIndex(sc, level) * 16u;
    uint tag = VrTag(w);
    uint aAddr = idx * VR_ACC_STRIDE;
    uint count = g_acc.Load(aAddr + 12);
    float3 albedo;
    float3 n;
    if (count > 0u)
    {
        float inv = 1.0 / (VR_FIXED * (float)count);
        albedo = float3(g_acc.Load3(aAddr + 16)) * inv;
        n = normalize(float3(g_acc.Load3(aAddr + 28)) * inv - 1.0 + 1e-5);
        float2 o = OctEncode(n);
        uint2 qo = (uint2)(saturate(o) * 65535.0 + 0.5);
        g_surf.Store4(sAddr, uint4(PackRgb8(albedo), qo.x | (qo.y << 16), tag, 1u));
        // seen this frame: Fox's own light on it is exact (ambient, every lamp, sun with its real shadows)
        float3 seen = float3(g_acc.Load3(aAddr)) * inv;
        uint3 hs = f32tof16(seen);
        g_lit.Store2(idx * 8u, uint2(hs.x | (hs.y << 16), hs.z));
        return;
    }
    else
    {
        uint4 s = g_surf.Load4(sAddr);
        if (s.w != 1u || s.z != tag)
        {
            g_lit.Store2(idx * 8u, uint2(0u, 0u));
            return;
        }
        albedo = UnpackRgb8(s.x);
        n = OctDecode(float2(s.y & 65535u, s.y >> 16) / 65535.0);
    }
    float cell = VrCell(level);
    float3 center = VrOrigin(eye, level) + (float3(c) + 0.5) * cell;
    float3 p0 = center + n * (cell * 0.6);
    float exposure = g_scene[23].z;
    float3 E = 0.0;
    // sun (or moon)
    float3 Ls = normalize(ToWorldDir(g_sun[0].xyz));
    float ndl = saturate(dot(n, Ls));
    if (ndl > 0.0 && g_lp.z > 0.0)
    {
        float vis = VgTransmittance(g_dens, g_lin, eye, p0, Ls, 150.0, 0.5, 3.0, false);
        E += exposure * g_sun[1].xyz * ndl * vis * g_lp.z;
    }
    // sky
    if (g_lp.x > 0.0)
    {
        float3 skyDir = normalize(n + float3(0.0, 1.0, 0.0) + 1e-4);
        float vis = VgTransmittance(g_dens, g_lin, eye, p0, skyDir, 60.0, 0.5, 3.0, false);
        E += g_sun[3].xyz * vis * (0.5 + 0.5 * n.y) * g_lp.x;   // Fox uses the sky tint without exposure (its sky reflection)
    }
    // lamps from the lamp memory (voxel_lamps_cs.hlsl): world space, drawn this frame or remembered for a few seconds.
    // Entry: +0 position, type (0 SS point, 1 SS spot, 2 NA spot); +16 colour, diffuse rate; +32 spot direction; +48 attenuation
    // (x add distance, z NA falloff, w SS falloff); +64 cone (x umbra cos, y 1 / penumbra range, z exponent).
    if (g_lp.y > 0.0)
    {
        [loop]
        for (int i = 0; i < LAMP_TABLE; ++i)
        {
            uint b = (uint)i * LAMP_ENTRY;
            float4 cr = asfloat(g_lamps.Load4(b + 16));
            if (dot(cr.xyz, 1.0) <= 0.0)
            {
                continue;
            }
            float4 pt = asfloat(g_lamps.Load4(b));
            int type = (int)pt.w;
            float4 p6 = asfloat(g_lamps.Load4(b + 48));
            float4 p7 = asfloat(g_lamps.Load4(b + 64));
            float3 toL = pt.xyz - center;
            float len = length(toL);
            float3 Ld = toL / max(len, 1e-4);
            float l2 = max(len * len, 1e-4);
            float att;
            if (type == 0)
            {
                float dist = len + p6.x;
                float d2 = dist * dist;
                att = 1.0 / d2 - d2 * p6.w;
            }
            else if (type == 1)
            {
                att = 1.0 / l2 - l2 * p6.w;
            }
            else
            {
                float q = l2 * l2;
                q = q * q;
                q = q * q;   // (len^2)^8, as Lighting_Spot_NA
                att = (1.0 - q * p6.z) / l2;
            }
            att = clamp(att, 0.0, 100.0);
            if (type > 0)
            {
                float3 sd = normalize(asfloat(g_lamps.Load3(b + 32)) + 1e-6);
                float cosa = dot(sd, -Ld);
                att *= pow(saturate((cosa - p7.x) * p7.y), max(p7.z, 1e-3));
            }
            float nl = saturate(dot(n, Ld));
            if (att * nl * dot(cr.xyz, 1.0) < 1e-5)
            {
                continue;
            }
            float vis = VgConeTransmittance(g_dens, g_lin, eye, p0, Ld, max(len - 0.5, 0.0), 0.15, 3.0);
            E += exposure * cr.xyz * att * nl * vis * cr.w * g_lp.y;
        }
    }
    float3 lit = albedo * E;
    uint3 h = f32tof16(min(lit, 60000.0));
    g_lit.Store2(idx * 8u, uint2(h.x | (h.y << 16), h.z));
}
