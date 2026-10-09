// Sky visibility from the world radiance cache (ADR-0036 M2, "Skylighting" idea: Community Shaders, Nexus SSE 139352).
// PER-FRAME, no history. The cache (radiance_cache_cs.hlsl) says which voxels hold a visible surface this frame.
//
// SV_BUILD: one thread per voxel of levels 0 and 1 (1 m and 3 m cells). Marches 16 cosine-weighted directions of the upward
//           hemisphere through the cache (finest level that contains the sample, coarser as the ray gets longer) and
//           stores the fraction that reaches the sky: 1 = open sky, 0 = fully covered (roof, canopy, overhang).
//           Voxels with no occupied neighbour are skipped (value 1): only the air in front of surfaces matters.
// SV_APPLY: half-res; reads the blurred GI target, looks the visibility up in front of each surface (world position +
//           normal), and writes the same target with the occluded fraction (alpha) raised: the combine already multiplies
//           Fox's ambient light by (1 - alpha), the sun is split out by the existing ao_indirect_only path.
//
// Bindings (BUILD): t4 cache (raw), u0 visibility (R16F 3D, 64 x 32 x 128: level 1 stacked after level 0 along z), b2, b13.
//           (APPLY): t0 depth, t1 Fox G-buffer normal, t2 blurred GI (half res), t3 visibility, s0 linear clamp,
//                    u0 half-res output, b2, b12 (g_p3.z = sky strength), b13.

#include "radiance_cache.hlsli"

#define SV_LEVELS 2
#define SV_DIRS 16
#define SV_STEPS 28

static const float kPi = 3.14159265;

#ifdef SV_BUILD

ByteAddressBuffer g_cacheRead : register(t4);
RWTexture3D<float> g_vis : register(u0);

bool Occupied(float3 p, out bool inside)
{
    inside = false;
    [unroll]
    for (int lv = 0; lv < RC_LEVELS; ++lv)
    {
        int3 v = RcVoxel(p, lv);
        if (v.x >= 0)
        {
            inside = true;
            return g_cacheRead.Load(RcAddr(v, lv) + 12) != 0u;
        }
    }
    return false;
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
    int level = (int)(id.z >> 6u);   // RC_DIMZ = 64
    int3 v = int3(id.x, id.y, (int)(id.z & 63u));
    if (level >= SV_LEVELS || id.x >= RC_DIMX || id.y >= RC_DIMY)
    {
        return;
    }
    // only air next to a surface matters
    bool hasNeighbour = false;
    [loop]
    for (int dz = -1; dz <= 1 && !hasNeighbour; ++dz)
    {
        for (int dy = -1; dy <= 1 && !hasNeighbour; ++dy)
        {
            for (int dx = -1; dx <= 1; ++dx)
            {
                int3 n = v + int3(dx, dy, dz);
                if (all(n >= 0) && n.x < RC_DIMX && n.y < RC_DIMY && n.z < RC_DIMZ &&
                    g_cacheRead.Load(RcAddr(n, level) + 12) != 0u)
                {
                    hasNeighbour = true;
                    break;
                }
            }
        }
    }
    if (!hasNeighbour)
    {
        g_vis[int3(id)] = 1.0;
        return;
    }
    float cell = kCell[level];
    float3 center = RcOrigin(level) + (float3(v) + 0.5) * cell;
    float spin = Hash(uint3(v) + (uint)level * 7u) * 2.0 * kPi;
    float visible = 0.0;
    [loop]
    for (int i = 0; i < SV_DIRS; ++i)
    {
        float u = (i + 0.5) / SV_DIRS;
        float cosT = sqrt(1.0 - u);
        float sinT = sqrt(u);
        float phi = i * 2.39996323 + spin;
        float3 dir = float3(sinT * cos(phi), cosT, sinT * sin(phi));
        float t = cell * 1.5;
        float open = 1.0;
        [loop]
        for (int s = 0; s < SV_STEPS; ++s)
        {
            float3 p = center + dir * t;
            bool inside;
            if (Occupied(p, inside))
            {
                open = 0.0;
                break;
            }
            if (!inside)
            {
                break;   // left the whole cache: open sky as far as we know
            }
            // step about one voxel of the level this sample falls in
            float stepLen = t < 10.0 ? 1.0 : (t < 30.0 ? 3.0 : 9.0);
            t += stepLen * 0.9;
        }
        visible += open;
    }
    g_vis[int3(id)] = visible / SV_DIRS;
}

#endif

#ifdef SV_APPLY

cbuffer cMgsvcsGiParams : register(b12)
{
    float4 g_p0;
    float4 g_p1;
    float4 g_p2;
    float4 g_p3;   // z = sky strength
};

Texture2D<float> g_depth : register(t0);
Texture2D g_normal : register(t1);
Texture2D g_gi : register(t2);
Texture3D<float> g_visTex : register(t3);
SamplerState g_lin : register(s0);
RWTexture2D<float4> g_out : register(u0);

[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
    if (any(id.xy >= uint2(g_size.xy)))
    {
        return;
    }
    float4 gi = g_gi.Load(int3(id.xy, 0));
    int2 px = clamp(int2(id.xy) * 2 + 1, int2(0, 0), int2(g_size.zw) - 1);
    float d = g_depth.Load(int3(px, 0));
    float vis = 1.0;
    if (d > 0.0)
    {
        float4 proj = g_scene[21];
        float vz = proj.z / (d - proj.w);
        float2 clip = float2((px.x + 0.5) / g_size.z * 2.0 - 1.0, 1.0 - (px.y + 0.5) / g_size.w * 2.0);
        float3 v = float3((clip - g_scene[28].xy) * proj.xy * vz, vz);
        float3 world = float3(dot(g_scene[8].xyz, v) + g_scene[8].w, dot(g_scene[9].xyz, v) + g_scene[9].w,
            dot(g_scene[10].xyz, v) + g_scene[10].w);
        // Fox view-space normal -> world (rotation rows of the inverse view)
        float3 enc = g_normal.Load(int3(px, 0)).xyz;
        float2 nxy = enc.xy * 2.0 - 1.0;
        float nz = 2.0 * enc.z * enc.z - 1.0;
        float k = 1.0 - nz * nz;
        float2 n2 = (k * nxy) * rsqrt(max(dot(nxy, nxy) * k, 1e-12));
        float3 nv = float3(n2, nz);
        float3 nw = float3(dot(g_scene[8].xyz, nv), dot(g_scene[9].xyz, nv), dot(g_scene[10].xyz, nv));
        int level = vz < 22.0 ? 0 : (vz < 66.0 ? 1 : 2);
        if (level < SV_LEVELS)
        {
            float cell = kCell[level];
            float3 pt = world + nw * cell * 0.9;
            float3 g = (pt - RcOrigin(level)) / cell;
            if (all(g > 0.5) && g.x < RC_DIMX - 0.5 && g.y < RC_DIMY - 0.5 && g.z < RC_DIMZ - 0.5)
            {
                float3 uvw = float3(g.x / RC_DIMX, g.y / RC_DIMY, (g.z + level * RC_DIMZ) / (RC_DIMZ * SV_LEVELS));
                vis = g_visTex.SampleLevel(g_lin, uvw, 0);
            }
        }
    }
    float strength = saturate(g_p3.z);
    float shade = lerp(1.0, vis, strength);
    g_out[id.xy] = float4(gi.rgb, 1.0 - (1.0 - gi.a) * shade);
}

#endif
