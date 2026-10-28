// Keeps the persistent static voxel layer honest (ADR-0039). One thread per 32-bit word of the static occupancy (32 voxels along x).
// A set bit is cleared when
//  - its slot now stands for a world cell that was not inside the level's window last frame (the window moved: the slot held a cell
//    from the other side of the world), or
//  - the camera sees through it: its centre is on screen, in front of the visible surface by more than about a cell (empty space).
//    Moved or destroyed objects are erased as soon as the place they left is looked at.
// Everything else stays, so geometry behind the camera or outside the view keeps occluding and reflecting light.
//
// t0 depth (this frame), u0 static occupancy bits; b2 cPSScene (deferred style: rows 8..10 inverse view, [20] eye, [21], [28]),
// b12 previous origin cells per level (int4 x 6), b13 sizes (z, w full res).
#include "voxel_gi.hlsli"

cbuffer cPSScene : register(b2)
{
    float4 g_scene[30];
};
cbuffer cMgsvcsCarve : register(b12)
{
    int4 g_prevOrg[VG_LEVELS];
};
cbuffer cMgsvcsGi : register(b13)
{
    float4 g_size;   // x,y half-res size, z,w full-res size
};

Texture2D<float> g_depth : register(t0);
RWByteAddressBuffer g_occ : register(u0);
#ifdef VXCARVE_BRICK
RWByteAddressBuffer g_brick : register(u1);   // ADR-0064 P4-1: levels 0-1, 64 bits per cell, cleared with the cell
#endif

float3 ToView(float3 w)
{
    float3 d = w - float3(g_scene[8].w, g_scene[9].w, g_scene[10].w);
    return float3(g_scene[8].x * d.x + g_scene[9].x * d.y + g_scene[10].x * d.z,
        g_scene[8].y * d.x + g_scene[9].y * d.y + g_scene[10].y * d.z,
        g_scene[8].z * d.x + g_scene[9].z * d.y + g_scene[10].z * d.z);
}

[numthreads(64, 1, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
    uint word = id.x;
    if (word >= (uint)(VG_COUNT * VG_LEVELS / 32))
    {
        return;
    }
    uint bits = g_occ.Load(word * 4);
    if (bits == 0u)
    {
        return;
    }
    uint first = word * 32u;
    int level = (int)(first / (uint)VG_COUNT);
    uint inLevel = first - (uint)level * VG_COUNT;
    int sz = (int)(inLevel / (uint)(VG_DIMX * VG_DIMY));
    int sy = (int)((inLevel / (uint)VG_DIMX) % (uint)VG_DIMY);
    int sx0 = (int)(inLevel % (uint)VG_DIMX);
    float3 eye = g_scene[20].xyz;
    int3 org = VgOriginCell(eye, level);
    int3 prev = g_prevOrg[level].xyz;
    float cell = kVgCell[level];
    float4 proj = g_scene[21];
    uint keep = bits;
    [loop]
    for (uint b = 0; b < 32u; ++b)
    {
        if (((bits >> b) & 1u) == 0u)
        {
            continue;
        }
        int3 slot = int3(sx0 + (int)b, sy, sz);
        int3 v = (slot - org) & int3(VG_DIMX - 1, VG_DIMY - 1, VG_DIMZ - 1);   // window voxel this slot stands for now
        int3 wc = org + v;                                                     // its world cell
        int3 pv = wc - prev;                                                   // where it was in last frame's window
        bool stale = any(pv < 0) || pv.x >= VG_DIMX || pv.y >= VG_DIMY || pv.z >= VG_DIMZ;
        bool seenThrough = false;
        if (!stale)
        {
            float3 vp = ToView((float3(wc) + 0.5) * cell);
            if (vp.z > 0.3)
            {
                float2 ndc = vp.xy / (vp.z * proj.xy) + g_scene[28].xy;
                if (all(abs(ndc) < 0.95))
                {
                    // conservative: the NEAREST surface over the voxel's footprint on screen (5 taps) must lie well behind it,
                    // so voxels at silhouettes (centre landing on the background) are not erased and re-added every frame
                    int2 pc = int2((ndc.x * 0.5 + 0.5) * g_size.z, (0.5 - ndc.y * 0.5) * g_size.w);
                    int rad = clamp((int)(cell / (vp.z * abs(proj.x)) * 0.5 * g_size.z), 1, 24);   // Fox's x scale is negative
                    float surfZ = 1e9;
                    [unroll]
                    for (int t = 0; t < 5; ++t)
                    {
                        int2 o = t == 0 ? int2(0, 0) : (t == 1 ? int2(rad, rad) : (t == 2 ? int2(-rad, rad) : (t == 3 ? int2(rad, -rad) : int2(-rad, -rad))));
                        int2 q = clamp(pc + o, int2(0, 0), int2(g_size.zw) - 1);
                        float d = g_depth.Load(int3(q, 0));
                        surfZ = min(surfZ, d > 0.0 ? proj.z / (d - proj.w) : 1e9);
                    }
                    seenThrough = vp.z < surfZ - (2.5 * cell + 0.03 * vp.z);
                }
            }
        }
        if (stale || seenThrough)
        {
            keep &= ~(1u << b);
#ifdef VXCARVE_BRICK
            if (level < 2)
            {
                g_brick.Store2((first + b) * 8u, uint2(0u, 0u));
            }
#endif
        }
    }
    if (keep != bits)
    {
        g_occ.Store(word * 4, keep);
    }
}
