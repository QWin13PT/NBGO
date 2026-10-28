// Voxelizer geometry shader (ADR-0039 step 2): ONE re-issued draw fills all four levels.
// The plugin binds a private cVSScene whose matrices make Fox's own vertex shader output (world - E, 1), E = the eye snapped to
// 2 m. This GS picks each triangle's dominant axis, projects it orthographically into every level whose window it touches, and
// sends it to viewport = axis with the level as an attribute; the target sizes are the level's size on the two other axes. Thin triangles are
// widened by about one cell in screen space (hardware conservative rasterization is not available on the game's device).
//
// The input struct must match the vertex shader's output signature register for register: the plugin builds it per Fox VS
// from reflection and passes it as VSOUT_FIELDS ("float4 f0 : TEXCOORD0; ...") with VSOUT_POS = the SV_Position field.
// VXGS_BRICK (ADR-0064 P4-1, probe GI on; mgsvcs_probes.h): levels 0-1 are sent once more to viewport 3 + axis, four times the
// resolution, with VXLEVEL | 0x80: voxel_occ_ps.hlsl (VXPS_BRICK) sets the 6 cm sub-cell bits from those.
#include "voxel_gi.hlsli"

#ifndef VSOUT_FIELDS
#define VSOUT_FIELDS float4 f0 : SV_Position;
#define VSOUT_POS f0
#endif

struct VsOut
{
    VSOUT_FIELDS
};

struct GsOut
{
    float4 pos : SV_Position;
    nointerpolation uint level : VXLEVEL;
    uint vp : SV_ViewportArrayIndex;   // = axis: the target size depends only on the axis
};

cbuffer cMgsvcsVox : register(b12)
{
    float4 g_org[VG_LEVELS];   // xyz = level origin relative to E (metres), w = cell size
};

float3 Project(float3 g, int axis)
{
    // g in 0..1 across the level; returns (screen x, screen y (up), depth)
    if (axis == 0)
    {
        return float3(g.z, g.y, g.x);
    }
    if (axis == 1)
    {
        return float3(g.x, g.z, g.y);
    }
    return g;
}

float2 TargetSize(int axis)
{
    return axis == 0 ? float2(VG_DIMZ, VG_DIMY) : (axis == 1 ? float2(VG_DIMX, VG_DIMZ) : float2(VG_DIMX, VG_DIMY));
}

#ifdef VXGS_BRICK
[maxvertexcount(24)]
#else
[maxvertexcount(18)]
#endif
void main(triangle VsOut tri[3], inout TriangleStream<GsOut> stream)
{
    float3 p[3];
    p[0] = tri[0].VSOUT_POS.xyz / tri[0].VSOUT_POS.w;
    p[1] = tri[1].VSOUT_POS.xyz / tri[1].VSOUT_POS.w;
    p[2] = tri[2].VSOUT_POS.xyz / tri[2].VSOUT_POS.w;
    float3 n = abs(cross(p[1] - p[0], p[2] - p[0]));
    int axis = (n.x > n.y && n.x > n.z) ? 0 : (n.y > n.z ? 1 : 2);
    float3 lo = min(p[0], min(p[1], p[2]));
    float3 hi = max(p[0], max(p[1], p[2]));
    float2 ts = TargetSize(axis);
    [unroll]
    for (int level = 0; level < VG_LEVELS; ++level)
    {
        float3 o = g_org[level].xyz;
        float3 size = VgDims() * g_org[level].w;
        if (any(hi < o) || any(lo > o + size))
        {
            continue;
        }
        float3 q[3];
        float2 c = 0.0;
        [unroll]
        for (int i = 0; i < 3; ++i)
        {
            q[i] = Project((p[i] - o) / size, axis);
            c += q[i].xy;
        }
        c /= 3.0;
        [unroll]
        for (int j = 0; j < 3; ++j)
        {
            GsOut v;
            float2 d = q[j].xy - c;
            float len = length(d * ts);
            // push each corner out by ~0.75 cell from the centroid so sub-cell triangles still cover a pixel centre
            float2 xy = q[j].xy + (len > 1e-5 ? d * (0.75 / len) : 0.0);
            v.pos = float4(xy * 2.0 - 1.0, q[j].z, 1.0);   // depth outside 0..1 is clipped by the rasterizer
            v.level = (uint)level;
            v.vp = (uint)axis;
            stream.Append(v);
        }
        stream.RestartStrip();
#ifdef VXGS_BRICK
        if (level < 2)
        {
            // the bricks: the same triangle on the 4x target, widened by ~0.75 sub-cell (so a sub-cell it touches is covered)
            [unroll]
            for (int j2 = 0; j2 < 3; ++j2)
            {
                GsOut v;
                float2 d = q[j2].xy - c;
                float len = length(d * ts * 4.0);
                float2 xy = q[j2].xy + (len > 1e-5 ? d * (0.75 / len) : 0.0);
                v.pos = float4(xy * 2.0 - 1.0, q[j2].z, 1.0);
                v.level = (uint)level | 0x80u;
                v.vp = 3u + (uint)axis;
                stream.Append(v);
            }
            stream.RestartStrip();
        }
#endif
    }
}
