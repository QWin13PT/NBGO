// RT terrain heightfield (Lighting, after the Lighting v1 freeze, 2026-10-21; mgsvcs_rt_terrain.h). Human: "Do far sun shadows,
// part 2 and reflections that see off-screen". The ray pass traces only this frame's draws (and the persistent world, off), so a
// ridge behind the camera never shades the valley in front and a reflection never finds the hill behind the camera. Fox's whole
// terrain is one height lookup (river_terrain.hlsli, the port of its terrain vertex shader, VERIFIED 82 % within 10 cm): here it
// is baked into a grid around the camera that the ray pass (rt_vis_cs.hlsl t8) marches.
//   TERR_PASS0: g_fine[i, j] = the terrain height at node (origin + (i, j) x cell), 512 x 512 nodes, 16 m apart (8.2 km).
//   TERR_PASS1: the shared texture (128 x 521 float4, the ray pass's buffer row by row): rows 0..511 = 4 nodes per texel; rows
//               512..519 = the coarse blocks' maxima (64 x 64 blocks of 8 x 8 cells, the 9 x 9 nodes that bound a block's
//               bilinear patches), 4 per texel; row 520 = header: (origin x, origin z, cell, 1 valid), (block size, nodes per
//               side, blocks per side, flags: 1 sun shadows, 2 reflections).
// b0 g_tp: x, y = origin (world x, z of node 0, 0), z = cell (m), w = flags. b6 / b7 / t4 / t5 / s4: river_terrain.hlsli.
#include "river_terrain.hlsli"

cbuffer cRtTerrain : register(b0)
{
    float4 g_tp;
};

static const uint kN = 512u;     // nodes per side
static const uint kB = 8u;       // cells per coarse block
static const uint kNB = 64u;     // blocks per side
static const uint kRows = 521u;  // 512 fine rows + 8 coarse rows + the header row

#ifdef TERR_PASS0
RWTexture2D<float> g_fine : register(u0);

[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
    if (any(id.xy >= kN))
    {
        return;
    }
    float h = -1e6;   // no terrain: never occludes
    if (TerrainValid())
    {
        h = TerrainHeight(g_tp.xy + float2(id.xy) * g_tp.z);
        h = h == h ? h : -1e6;
    }
    g_fine[id.xy] = h;
}
#endif

#ifdef TERR_PASS1
Texture2D<float> g_fineIn : register(t0);
RWTexture2D<float4> g_out : register(u1);

float BlockMax(uint b)
{
    uint bx = b % kNB;
    uint bz = b / kNB;
    float m = -1e6;
    for (uint z = 0; z <= kB; ++z)
    {
        for (uint x = 0; x <= kB; ++x)
        {
            uint2 c = min(uint2(bx * kB + x, bz * kB + z), uint2(kN - 1, kN - 1));
            m = max(m, g_fineIn.Load(int3(c, 0)));
        }
    }
    return m;
}

[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
    if (id.x >= kN / 4u || id.y >= kRows)
    {
        return;
    }
    float4 o = 0.0;
    if (id.y < kN)
    {
        [unroll]
        for (uint k = 0; k < 4; ++k)
        {
            o[k] = g_fineIn.Load(int3(id.x * 4u + k, id.y, 0));
        }
    }
    else if (id.y < kN + 8u)   // 64 x 64 maxima, 4 per texel, 128 texels per row: 8 rows
    {
        uint first = ((id.y - kN) * (kN / 4u) + id.x) * 4u;
        [unroll]
        for (uint k = 0; k < 4; ++k)
        {
            o[k] = first + k < kNB * kNB ? BlockMax(first + k) : -1e6;
        }
    }
    else if (id.y == kRows - 1u)
    {
        if (id.x == 0)
        {
            o = float4(g_tp.xy, g_tp.z, 1.0);
        }
        else if (id.x == 1)
        {
            o = float4(g_tp.z * kB, (float)kN, (float)kNB, g_tp.w);
        }
    }
    g_out[id.xy] = o;
}
#endif
