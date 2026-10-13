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
            break;
        }
    }
    g_out[id.xy] = float4(col, 0.0);
}
