// Water rays for RT stage R1 (ADR-0037 amendment 35; the water session's file, included by rt_vis_cs.hlsl just before main).
// The sea and the rivers are drawn after the ray inputs (rt_prep_cs.hlsl: the depth buffer right after Fox's ambient upsample), so no
// water pixel is ever a ray origin of its own. The water shaders leave, per half-res cell, the water surface they drew there
// (water_reflect.hlsli WRtWaterWrite -> the slot's water origins, mgsvcs_rt_water.h); here one reflection ray starts from that water
// point instead of from the bed below it. Uses rt_vis_cs.hlsl's SkyRayHit, HitRadiance, CacheRead, CacheKey, HitNormal, Sample2,
// HashU and OctDecode, and rt_refl.hlsli's ReflRayDir, unchanged.
// g_water (t7, one uint4 per half-res cell, the grid of g_pos): xyz = asuint(the water surface's world position, absolute), w = packed:
// bits 0-11 / 12-23 the octahedral normal the water mirrors about (x, y in -1..1), 24-30 roughness (x 127), 31 = 1 (water here);
// 0 = no water in this cell.
// Result (the lamp output's zw, R1's slot; a < 0 marks a water ray, which the R1 resolve rt_refl_cs.hlsl ignores): a = -2 the ray
// landed on a surface seen this frame or kept in the light memory (rgb = its light), -3 it reached the sky, -1 it landed on a surface
// nobody has seen (no answer: the water keeps its own chain there).
#ifndef RT_WATER_REFL_HLSLI
#define RT_WATER_REFL_HLSLI

StructuredBuffer<uint4> g_water : register(t7);

float3 RtWaterNormal(uint w)
{
    float2 e = float2(float(w & 0xfffu), float((w >> 12) & 0xfffu)) * (2.0 / 4095.0) - 1.0;
    return OctDecode(e);
}

// The water ray of half-res cell i (pixel px), if water was drawn there. refl = (rgb, a) as above.
bool RtWaterRefl(uint i, uint2 px, out float4 refl)
{
    refl = 0.0;
    if ((g_reflOn & 2u) == 0u)
    {
        return false;   // water rays off ([water] rt_reflections): stale water origins are never traced
    }
    uint4 wv = g_water[i];
    if ((wv.w >> 31) == 0u)
    {
        return false;
    }
    // this pass's camera (extra row of g_pos): without it neither the screen nor the light memory can answer
    uint er = g_h * g_pitch;
    float4 camE = g_pos[er + 6];
    if (camE.w < 0.5)
    {
        return false;
    }
    float3 rows0 = g_pos[er + 1].xyz, rows1 = g_pos[er + 2].xyz, rows2 = g_pos[er + 3].xyz;
    float4 proj = g_pos[er + 4];
    float4 c28fs = g_pos[er + 5];
    float3 pw = asfloat(wv.xyz) - g_E;   // the water point, world - E
    float3 n = RtWaterNormal(wv.w);
    float rough = float((wv.w >> 24) & 127u) * (1.0 / 127.0);
    const float3 gn = float3(0.0, 1.0, 0.0);   // the water's plane: a reflection never dives under it
    float dist = length(pw - camE.xyz);
    float3 V = (pw - camE.xyz) / max(dist, 1e-4);
    float3 Rd = ReflRayDir(V, n, gn, rough, Sample2(px, 121u));
    RayDesc ray;
    ray.Origin = pw + gn * (0.01 + 0.0005 * dist);
    ray.Direction = Rd;
    ray.TMin = 0.02 + 0.001 * dist;
    ray.TMax = 1e5;
    float tHit;
    uint hitInst, hitPrim;
    if (!SkyRayHit(ray, HashU(i * 7919u + 977u * 104729u + g_seed * 15485863u), true, tHit, hitInst, hitPrim))
    {
        refl = float4(0.0, 0.0, 0.0, -3.0);   // open sky along the mirror ray
        return true;
    }
    float3 hp = ray.Origin + Rd * tHit;
    bool seen;
    float3 L = HitRadiance(hp, rows0, rows1, rows2, proj, c28fs, camE.xyz, seen);
    if (!seen)
    {
        float3 Lc;
        if (CacheRead(CacheKey(hp + g_E, HitNormal(hitInst, hitPrim, Rd), length(hp - camE.xyz)), Lc))
        {
            L = Lc;
            seen = true;
        }
    }
    refl = (seen && all(L == L) && all(L < 6e4)) ? float4(max(L, 0.0), -2.0) : float4(0.0, 0.0, 0.0, -1.0);
    return true;
}

#endif
