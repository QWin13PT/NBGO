// One sun-visibility system (ADR-0056), layer T1: terrain sun visibility at every distance (mgsvcs_sunvis.h).
// Fox's sun-shadow map holds no terrain (FINDINGS 2026-10-20: its terrain shadow draws write 0 texels), so no hill ever shaded the
// land inside the maps' range, and past it only the per-frame rays did: terrain shadows appeared and vanished as the game refit
// its range or the camera moved (human 2026-10-21). Here the terrain shades by itself, world-anchored and cached:
//
//   SV_PASS_H  heights: level k's 512 x 512 nodes (cell 2 / 8 / 16 m round the camera, origin snapped) = Fox's terrain height
//              there (river_terrain.hlsli, the port of its terrain vertex shader the river code captures; -1e6 = no terrain),
//              into slice k of g_hOut; the level's highest point into g_max[k] (for the march's early exit).
//   SV_PASS_S  shadow top: for every node of level k (a block of rows per pass), the height below which the terrain blocks the
//              light: top = max over s of H(p + s d) - s tan(e), marching toward the light (d its direction on the ground, e its
//              elevation) through the finest level that holds each point, from s_min (2 cells: the slope at the point itself
//              is Fox's N.L) until no remaining height can rise above the best so far. Also the distance s* of that occluder,
//              which sets the penumbra (the sun disc seen from s*). Written as (top, width) into the build slice of g_sOut.
//
// A point (any surface: ground, a building, a tree) is in terrain shadow when it lies below the top at its (x, z): the lookup in
// sun_light_ps.hlsl (TerrainSunVis) needs one texture read, no screen sampling and no dice, so it does not move with the view.
// b0 below; SV_PASS_H also b6 / b7 / t4 / t5 / s4 (river_terrain.hlsli). Compiled at start-up (fxc-style D3DCompile, cs_5_0).

cbuffer cSunVisCs : register(b0)
{
    float4 g_lvl[3];   // per level: origin x, origin z (world, node (0, 0)), cell (m), 1 when its heights are valid
    float4 g_job;      // x = level, y = first row, z = rows, w = slice written (SV_PASS_H: the level's height slice; SV_PASS_S:
                       // its shadow build slice)
    float4 g_light;    // xyz = world direction toward the light, w = 1 valid
    float4 g_misc;     // x = width per metre of occluder distance (the sun disc), y = smallest width (m per cell), z = s_min
                       // (cells), w = nodes per side
};

static const uint kN = 512u;
static const float kNoTerrain = -1e6;

#ifdef SV_PASS_H
#include "river_terrain.hlsli"
RWTexture2DArray<float> g_hOut : register(u0);
RWByteAddressBuffer g_max : register(u1);   // per level: asuint(highest height + 20000) (positive, so uint order = float order)

[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
    if (any(id.xy >= kN))
    {
        return;
    }
    uint k = (uint)g_job.x;
    float h = kNoTerrain;
    if (TerrainValid())
    {
        h = TerrainHeight(g_lvl[k].xy + float2(id.xy) * g_lvl[k].z);
        h = h == h && abs(h) < 1e5 ? h : kNoTerrain;
    }
    g_hOut[uint3(id.xy, (uint)g_job.w)] = h;
    if (h > kNoTerrain * 0.5)
    {
        uint dummy;
        g_max.InterlockedMax(k * 4u, asuint(clamp(h + 20000.0, 0.0, 1e6)), dummy);
    }
}
#endif

#ifdef SV_PASS_S
Texture2DArray<float> g_h : register(t0);      // heights, slice = level
ByteAddressBuffer g_maxIn : register(t1);      // per level highest height (SV_PASS_H)
RWTexture2DArray<float2> g_sOut : register(u0);

// bilinear height of level k at world (x, z); false outside its nodes or where it has no terrain
bool LevelHeight(uint k, float2 xz, out float h)
{
    h = kNoTerrain;
    if (g_lvl[k].w < 0.5)
    {
        return false;
    }
    float2 f = (xz - g_lvl[k].xy) / g_lvl[k].z;
    if (any(f < 0.0) || any(f > float(kN - 1u) - 0.001))
    {
        return false;
    }
    int2 i0 = int2(floor(f));
    float2 t = f - float2(i0);
    float h00 = g_h.Load(int4(i0, k, 0));
    float h10 = g_h.Load(int4(i0 + int2(1, 0), k, 0));
    float h01 = g_h.Load(int4(i0 + int2(0, 1), k, 0));
    float h11 = g_h.Load(int4(i0 + int2(1, 1), k, 0));
    if (min(min(h00, h10), min(h01, h11)) < kNoTerrain * 0.5)
    {
        return false;
    }
    h = lerp(lerp(h00, h10, t.x), lerp(h01, h11, t.x), t.y);
    return true;
}

[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
    uint k = (uint)g_job.x;
    uint row = (uint)g_job.y + id.y;
    if (id.x >= kN || id.y >= (uint)g_job.z || row >= kN)
    {
        return;
    }
    float2 res = float2(kNoTerrain, 1.0);   // (top, width): no terrain shadow here
    float3 L = g_light.xyz;
    float lh = length(L.xz);
    if (g_light.w > 0.5 && lh > 1e-4 && g_lvl[k].w > 0.5)
    {
        float2 d = L.xz / lh;
        // a light at or below the horizon shades as one 1 deg up (long shadows), not as none: no jump at sunrise / sunset or at
        // the switch to the moon
        float tanE = max(L.y, 0.0175) / lh;
        float2 p0 = g_lvl[k].xy + float2(id.x, row) * g_lvl[k].z;
        float hmax = kNoTerrain;
        [unroll]
        for (uint j = 0; j < 3u; ++j)
        {
            if (g_lvl[j].w > 0.5)
            {
                hmax = max(hmax, asfloat(g_maxIn.Load(j * 4u)) - 20000.0);
            }
        }
        float best = kNoTerrain;
        float sBest = 0.0;
        float s = g_misc.z * g_lvl[k].z;
        [loop]
        for (uint it = 0; it < 768u; ++it)
        {
            float2 q = p0 + d * s;
            float hq = kNoTerrain;
            float cellQ = g_lvl[2].z;
            bool ok = false;
            [unroll]
            for (uint m = 0; m < 3u; ++m)
            {
                if (!ok && m >= k && LevelHeight(m, q, hq))
                {
                    ok = true;
                    cellQ = g_lvl[m].z;
                }
            }
            if (!ok)
            {
                break;   // past every level that has terrain: nothing further is known
            }
            float v = hq - s * tanE;
            if (v > best)
            {
                best = v;
                sBest = s;
            }
            if (hmax - s * tanE <= best)
            {
                break;   // no height left on the map can rise above the best so far
            }
            s += max(cellQ * 0.75, s * 0.012);
        }
        if (best > kNoTerrain * 0.5)
        {
            res = float2(best, max(g_misc.y * g_lvl[k].z, sBest * g_misc.x));
        }
    }
    g_sOut[uint3(id.x, row, (uint)g_job.w)] = res;
}
#endif
