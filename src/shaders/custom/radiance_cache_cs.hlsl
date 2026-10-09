// World-space radiance cache, milestone 1 (ADR-0036 "pseudo-Lumen"), PER-FRAME: no history, nothing to smear.
//
// A camera-centred 3D grid anchored to the WORLD (the window origin snaps to whole cells, so a voxel never moves
// while you walk). Three levels (cell 1 m / 3 m / 9 m, 64 x 32 x 64 cells each). Every frame the plugin clears it and
// runs RC_INJECT: each sampled screen pixel adds its lit colour (Fox diffuse light x albedo, the same radiance the
// SSILVB gather reads) to the voxel it lies in. Later milestones read it back with cone marches (M2).
// RC_DEBUG writes, per half-res pixel, what the cache holds at that surface (with 1 m grid lines) into the GI
// target, so the "bounce only" view (F3) shows whether world positions and voxel anchoring are right.
//
// Bindings: t0 depth (D32 reversed-Z), t2 Fox diffuse light, t3 Fox albedo, t4 cache (raw, read) / u0 cache (raw, write),
//           b2 cPSScene (inverse view rows 8..10 in deferred passes, [20] eye, [21] projection param, [28] centre offset),
//           b13 sizes (x,y half-res, z,w full-res), b12 first float4 = (debug mode, 0, 0, 0) is not used here.

#include "radiance_cache.hlsli"

Texture2D<float> g_depth : register(t0);
Texture2D g_diffuse : register(t2);
Texture2D g_albedo : register(t3);

// World position of a full-res pixel (Fox view space as the sun pass builds it, then camera -> world).
float3 RcWorldPos(int2 px, out float vz, out float rawDepth)
{
    rawDepth = g_depth.Load(int3(px, 0));
    float4 proj = g_scene[21];
    vz = proj.z / (rawDepth - proj.w);
    float2 clip = float2((px.x + 0.5) / g_size.z * 2.0 - 1.0, 1.0 - (px.y + 0.5) / g_size.w * 2.0);
    float2 screen = clip - g_scene[28].xy;
    float3 v = float3(screen * proj.xy * vz, vz);
    return float3(dot(g_scene[8].xyz, v) + g_scene[8].w, dot(g_scene[9].xyz, v) + g_scene[9].w,
        dot(g_scene[10].xyz, v) + g_scene[10].w);
}

#ifndef RC_DEBUG

RWByteAddressBuffer g_cache : register(u0);

[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
    int2 px = int2(id.xy) * RC_STRIDE + int2(RC_STRIDE / 2, RC_STRIDE / 2);
    if (any(px >= int2(g_size.zw)))
    {
        return;
    }
    float vz;
    float d;
    float3 world = RcWorldPos(px, vz, d);
    if (d <= 0.0 || vz <= 0.0)
    {
        return;   // sky
    }
    float3 radiance = g_diffuse.Load(int3(px, 0)).rgb * g_albedo.Load(int3(px, 0)).rgb;
    radiance = min(radiance, 32.0);
    uint3 q = (uint3)(radiance * RC_SCALE);
    [unroll]
    for (int level = 0; level < RC_LEVELS; ++level)
    {
        int3 v = RcVoxel(world, level);
        if (v.x >= 0)
        {
            uint a = RcAddr(v, level);
            g_cache.InterlockedAdd(a, q.x);
            g_cache.InterlockedAdd(a + 4, q.y);
            g_cache.InterlockedAdd(a + 8, q.z);
            g_cache.InterlockedAdd(a + 12, 1u);
        }
    }
}

#else

ByteAddressBuffer g_cacheRead : register(t4);
RWTexture2D<float4> g_out : register(u0);

[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
    uint2 hw = uint2(g_size.xy);
    if (any(id.xy >= hw))
    {
        return;
    }
    int2 px = clamp(int2(id.xy) * 2 + 1, int2(0, 0), int2(g_size.zw) - 1);
    float vz;
    float d;
    float3 world = RcWorldPos(px, vz, d);
    float3 col = float3(0.0, 0.0, 0.0);
    if (d > 0.0 && vz > 0.0)
    {
        col = float3(1.0, 0.0, 1.0) * 0.25;   // magenta = surface seen but no cache voxel holds it
        [unroll]
        for (int level = 0; level < RC_LEVELS; ++level)
        {
            int3 v = RcVoxel(world, level);
            if (v.x >= 0)
            {
                uint4 s = g_cacheRead.Load4(RcAddr(v, level));
                if (s.w > 0u)
                {
                    col = float3(s.xyz) / (RC_SCALE * (float)s.w);
                    if (level == 0)
                    {
                        // 1 m grid lines on the surface: they must stay glued to the world when you move
                        float3 f = frac((world - RcOrigin(0)) / kCell[0]);
                        float3 e = min(f, 1.0 - f) * kCell[0];
                        float w = max(vz * 0.004, 0.01);
                        if (min(min(e.x, e.y), e.z) < w)
                        {
                            col *= 0.25;
                        }
                    }
                    else
                    {
                        col *= level == 1 ? float3(0.6, 1.0, 0.6) : float3(0.6, 0.6, 1.0);   // green = 3 m level, blue = 9 m
                    }
                    break;
                }
            }
        }
    }
    g_out[id.xy] = float4(col, 0.0);
}

#endif
