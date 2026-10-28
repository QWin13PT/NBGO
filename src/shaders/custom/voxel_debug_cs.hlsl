// Voxel world debug view (ADR-0038 / ADR-0039 step 2): for each half-res pixel, is the visible surface inside an occupied voxel of
// the finest level that contains it? Green / yellow (a neighbour is) / red (hole) as before, tinted by level: brighter = finer
// (0.25 m), darker = coarser (8 m). Black = sky or beyond the coarsest level (512 m out). Painted into the GI target (F3 "bounce only").
#include "voxel_gi.hlsli"

cbuffer cPSScene : register(b2)
{
    float4 g_scene[30];
};
cbuffer cMgsvcsGi : register(b13)
{
    float4 g_size;   // x,y half-res size, z,w full-res size
};

Texture2D<float> g_depth : register(t0);
ByteAddressBuffer g_occ : register(t4);   // static layer
ByteAddressBuffer g_dyn : register(t3);   // dynamic layer
#ifdef VXDBG_BRICK
// ADR-0064 P4-1: the bricks (levels 0-1). On those levels: GREEN = the 6 cm sub-cell at the surface is set, CYAN = a neighbouring
// sub-cell of the same cell is, BLUE = the cell is occupied but has no brick bits (marked before the bricks were on, a character
// or a tessellated draw: the probes treat it as solid), RED = the cell is empty (a hole), as the normal view. Coarser levels: grey.
ByteAddressBuffer g_brick : register(t5);
#endif
RWTexture2D<float4> g_out : register(u0);

bool Bit(int3 c, int level)
{
    if (!VgInside(c))
    {
        return false;
    }
    uint idx = VgSlotIndex(c, level, VgOriginCell(g_scene[20].xyz, level));
    return VgBit(g_occ, idx) || VgBit(g_dyn, idx);
}

[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
    if (any(id.xy >= uint2(g_size.xy)))
    {
        return;
    }
    int2 px = clamp(int2(id.xy) * 2 + 1, int2(0, 0), int2(g_size.zw) - 1);
    float d = g_depth.Load(int3(px, 0));
    float3 col = float3(0.0, 0.0, 0.0);
    if (d > 0.0)
    {
        float4 proj = g_scene[21];
        float vz = proj.z / (d - proj.w);
        float2 clip = float2((px.x + 0.5) / g_size.z * 2.0 - 1.0, 1.0 - (px.y + 0.5) / g_size.w * 2.0);
        float3 v = float3((clip - g_scene[28].xy) * proj.xy * vz, vz);
        float3 world = float3(dot(g_scene[8].xyz, v) + g_scene[8].w, dot(g_scene[9].xyz, v) + g_scene[9].w,
            dot(g_scene[10].xyz, v) + g_scene[10].w);
        [loop]
        for (int level = 0; level < VG_LEVELS; ++level)
        {
            int3 c = int3(floor((world - VgOrigin(g_scene[20].xyz, level)) / kVgCell[level]));
            if (!VgInside(c))
            {
                continue;
            }
            bool neighbour = false;
            [loop]
            for (int dz = -1; dz <= 1; ++dz)
            {
                for (int dy = -1; dy <= 1; ++dy)
                {
                    for (int dx = -1; dx <= 1; ++dx)
                    {
                        neighbour = neighbour || Bit(c + int3(dx, dy, dz), level);
                    }
                }
            }
            col = Bit(c, level) ? float3(0.1, 0.8, 0.15) : (neighbour ? float3(0.9, 0.8, 0.1) : float3(0.9, 0.05, 0.05));
            col *= 1.0 - 0.13 * level;
#ifdef VXDBG_BRICK
            if (level >= 2)
            {
                col = float3(0.35, 0.35, 0.35) * (1.0 - 0.1 * level);
            }
            else if (Bit(c, level))
            {
                uint idx = VgSlotIndex(c, level, VgOriginCell(g_scene[20].xyz, level));
                uint2 bm = g_brick.Load2(idx * 8u);
                float3 g = (world - VgOrigin(g_scene[20].xyz, level)) / kVgCell[level] - float3(c);
                int3 sb = clamp(int3(floor(g * 4.0)), int3(0, 0, 0), int3(3, 3, 3));
                uint bit = (uint)((sb.z * 4 + sb.y) * 4 + sb.x);
                bool here = (((bit < 32u ? bm.x : bm.y) >> (bit & 31u)) & 1u) != 0u;
                bool near = false;
                [loop]
                for (uint k = 0; k < 27u && !here; ++k)
                {
                    int3 nb = sb + int3((int)(k % 3u) - 1, (int)((k / 3u) % 3u) - 1, (int)(k / 9u) - 1);
                    if (any(nb < 0) || any(nb > 3))
                    {
                        continue;
                    }
                    uint b2 = (uint)((nb.z * 4 + nb.y) * 4 + nb.x);
                    near = near || ((((b2 < 32u ? bm.x : bm.y) >> (b2 & 31u)) & 1u) != 0u);
                }
                col = (bm.x | bm.y) == 0u ? float3(0.1, 0.25, 0.95) : (here ? float3(0.1, 0.85, 0.2) : (near ? float3(0.1, 0.8, 0.8) : float3(0.9, 0.05, 0.05)));
            }
#endif
            break;
        }
    }
    g_out[id.xy] = float4(col, 0.0);
}
