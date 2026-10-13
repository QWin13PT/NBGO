// Multi-bounce for the voxel lighting (ADR-0039). Same frame, no history: after voxel_light_cs.hlsl has lit every remembered
// surface cell (lit grid), each surface cell traces BOUNCE_RAYS cosine rays through the voxel density and adds the light those rays
// reach, x its albedo x strength. The result (lit2) is what the RTGI gather and the reflections read, so light that bounced once
// bounces again (rooms lit only indirectly get brighter and take on the colour of their walls).
//
// t5 density (3D), s0 linear clamp, t6 lit grid (direct), t9 surface grid (persistent, raw), u0 lit2 grid;
// b2 cPSScene (deferred style), b12 (x strength, y reach m).
#include "voxel_gi.hlsli"
#include "voxel_trace.hlsli"
#include "voxel_rad.hlsli"

#define BOUNCE_RAYS 6

cbuffer cPSScene : register(b2)
{
    float4 g_scene[30];
};
cbuffer cMgsvcsBounce : register(b12)
{
    float4 g_mb;   // x strength, y reach (m)
};

Texture3D<float> g_dens : register(t5);
SamplerState g_lin : register(s0);
ByteAddressBuffer g_lit : register(t6);
ByteAddressBuffer g_surf : register(t9);
RWByteAddressBuffer g_lit2 : register(u0);

static const float kPi = 3.14159265;

float3 LoadLit(uint idx)
{
    uint2 h = g_lit.Load2(idx * 8u);
    return f16tof32(uint3(h.x & 65535u, h.x >> 16, h.y & 65535u));
}

void StoreLit2(uint idx, float3 v)
{
    uint3 h = f32tof16(min(v, 60000.0));
    g_lit2.Store2(idx * 8u, uint2(h.x | (h.y << 16), h.z));
}

float3 UnpackRgb8(uint v)
{
    return float3(v & 255u, (v >> 8) & 255u, (v >> 16) & 255u) / 255.0;
}

float Hash(uint3 v)
{
    uint h = v.x * 73856093u ^ v.y * 19349663u ^ v.z * 83492791u;
    h ^= h >> 13;
    h *= 0x5bd1e995u;
    h ^= h >> 15;
    return (h & 0xffffffu) / 16777216.0;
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
    float3 direct = LoadLit(idx);
    int3 w = VrWorldCell(eye, c, level);
    uint4 s = g_surf.Load4(VrIndex(VrWrap(w), level) * 32u);   // 32-byte slots (surface + remembered ambient)
    if (g_mb.x <= 0.0 || s.w != 1u || s.z != VrTag(w))
    {
        StoreLit2(idx, direct);
        return;
    }
    float3 albedo = UnpackRgb8(s.x);
    float3 n = OctDecode(float2(s.y & 65535u, s.y >> 16) / 65535.0);
    float cell = VrCell(level);
    float3 p0 = VrOrigin(eye, level) + (float3(c) + 0.5) * cell + n * (cell * 0.6);
    float3 up = abs(n.y) < 0.95 ? float3(0.0, 1.0, 0.0) : float3(1.0, 0.0, 0.0);
    float3 T = normalize(cross(up, n));
    float3 B = cross(n, T);
    float spin = Hash(uint3(w)) ;
    float reach = max(g_mb.y, 2.0);
    float3 sum = 0.0;
    [loop]
    for (int i = 0; i < BOUNCE_RAYS; ++i)
    {
        float u1 = (i + 0.5) / BOUNCE_RAYS;
        float u2 = frac(i * 0.61803399 + spin);
        float r = sqrt(u1);
        float3 dir = normalize(T * (r * cos(2.0 * kPi * u2)) + B * (r * sin(2.0 * kPi * u2)) + n * sqrt(1.0 - u1));
        float t = cell * 0.5;
        [loop]
        for (int k = 0; k < 32 && t < reach; ++k)
        {
            float stepLen;
            bool inside;
            int lv;
            float3 p = p0 + dir * t;
            float d = VgSample(g_dens, g_lin, eye, p, max(t * kVgConeSlope, cell * 0.5), stepLen, inside, lv);
            if (!inside)
            {
                break;
            }
            if (d > 0.35)
            {
                sum += VrLitSmooth(g_lit, eye, p, lv).rgb;
                break;
            }
            t += stepLen;
        }
    }
    StoreLit2(idx, direct + albedo * (sum / BOUNCE_RAYS) * g_mb.x);
}
