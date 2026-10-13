// Voxel lighting, input side (ADR-0039 steps 3 + 5): this frame's visible pixels -> the per-frame accumulation of the radiance grid
// (voxel_rad.hlsli). Every second pixel adds, in every level that contains it: its outgoing light (Fox diffuse light x albedo, after
// lamps and sun: exact light for cells seen this frame), its albedo and its world normal. voxel_light_cs.hlsl then stores colour and
// direction in the persistent surface grid and lights every known surface cell, seen this frame or not.
//
// t0 depth, t1 Fox G-buffer normal, t2 Fox diffuse light, t3 Fox albedo, u0 accumulation (VR_ACC_STRIDE bytes per cell),
// b2 cPSScene (deferred style), b13 sizes.
#include "voxel_gi.hlsli"
#include "voxel_rad.hlsli"

cbuffer cPSScene : register(b2)
{
    float4 g_scene[30];
};
cbuffer cMgsvcsGi : register(b13)
{
    float4 g_size;   // x,y half-res size, z,w full-res size
};

Texture2D<float> g_depth : register(t0);
Texture2D g_normal : register(t1);
Texture2D g_diffuse : register(t2);
Texture2D g_albedo : register(t3);
ByteAddressBuffer g_occStatic : register(t4);   // voxel occupancy, static layer
ByteAddressBuffer g_occDyn : register(t5);      // voxel occupancy, dynamic layer (skinned meshes)
RWByteAddressBuffer g_acc : register(u0);

[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
    int2 px = int2(id.xy) * 2;
    if (any(px >= int2(g_size.zw)))
    {
        return;
    }
    float d = g_depth.Load(int3(px, 0));
    if (d <= 0.0)
    {
        return;
    }
    float4 proj = g_scene[21];
    float vz = proj.z / (d - proj.w);
    float2 clip = float2((px.x + 0.5) / g_size.z * 2.0 - 1.0, 1.0 - (px.y + 0.5) / g_size.w * 2.0);
    float3 v = float3((clip - g_scene[28].xy) * proj.xy * vz, vz);
    float3 world = float3(dot(g_scene[8].xyz, v) + g_scene[8].w, dot(g_scene[9].xyz, v) + g_scene[9].w,
        dot(g_scene[10].xyz, v) + g_scene[10].w);
    float3 enc = g_normal.Load(int3(px, 0)).xyz;
    float2 nxy = enc.xy * 2.0 - 1.0;
    float nz = 2.0 * enc.z * enc.z - 1.0;
    float k = 1.0 - nz * nz;
    float2 n2 = (k * nxy) * rsqrt(max(dot(nxy, nxy) * k, 1e-12));
    float3 nv = float3(n2, nz);
    float3 N = normalize(float3(dot(g_scene[8].xyz, nv), dot(g_scene[9].xyz, nv), dot(g_scene[10].xyz, nv)));
    float3 albedo = saturate(g_albedo.Load(int3(px, 0)).rgb);
    // fixed point x256, radiance clamped at 8: a 16 m cell near the camera can collect most of the screen without overflow
    float3 radiance = min(g_diffuse.Load(int3(px, 0)).rgb * albedo, 8.0);
    uint3 q = (uint3)(radiance * 256.0);
    uint3 qa = (uint3)(albedo * 256.0);
    uint3 qn = (uint3)((N + 1.0) * 256.0);
    float3 eye = g_scene[20].xyz;
    // a character (dynamic voxel without static geometry at this point): not remembered as a surface
    {
        uint wDyn;
        g_occDyn.GetDimensions(wDyn);
        [unroll]
        for (int lv = 0; lv < VG_LEVELS; ++lv)
        {
            int3 vc = int3(floor((world - VgOrigin(eye, lv)) / kVgCell[lv]));
            if (VgInside(vc))
            {
                uint vi = VgSlotIndex(vc, lv, VgOriginCell(eye, lv));
                if (wDyn > 0u && VgBit(g_occDyn, vi) && !VgBit(g_occStatic, vi))
                {
                    return;
                }
                break;
            }
        }
    }
    [unroll]
    for (int level = 0; level < VG_LEVELS; ++level)
    {
        int3 c = VrCellOf(eye, world, level);
        if (VrInside(c))
        {
            uint a = VrIndex(c, level) * VR_ACC_STRIDE;
            g_acc.InterlockedAdd(a, q.x);
            g_acc.InterlockedAdd(a + 4, q.y);
            g_acc.InterlockedAdd(a + 8, q.z);
            g_acc.InterlockedAdd(a + 12, 1u);
            g_acc.InterlockedAdd(a + 16, qa.x);
            g_acc.InterlockedAdd(a + 20, qa.y);
            g_acc.InterlockedAdd(a + 24, qa.z);
            g_acc.InterlockedAdd(a + 28, qn.x);
            g_acc.InterlockedAdd(a + 32, qn.y);
            g_acc.InterlockedAdd(a + 36, qn.z);
        }
    }
}
