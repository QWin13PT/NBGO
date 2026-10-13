// Hardware ray tracing (ADR-0042): streams out one G-buffer draw's triangles for the D3D12 ray pass. Fox's own VS runs with the
// voxelizer's private cVSScene, so its SV_Position is (world - E, 1); w is replaced by this draw's flag (b13 x): 1 = static
// one-sided (buildings, rocks, terrain: casts ray sun / lamp shadows, kept by the persistent world), 2 = static two-sided (leaf /
// grass cards: sky rays only, kept), 0 = skinned characters (sky rays only; never kept: they move).
// Created with CreateGeometryShaderWithStreamOutput (stream 0, "POSITION" xyzw, 16-byte stride, nothing rasterized).
// The input struct must match the vertex shader's output signature register for register (VSOUT_FIELDS / VSOUT_POS, as
// snap_so_gs.hlsl and voxel_vox_gs.hlsl).
#ifndef VSOUT_FIELDS
#define VSOUT_FIELDS float4 f0 : SV_Position;
#define VSOUT_POS f0
#endif

cbuffer cMgsvcsRtDraw : register(b13)
{
    float4 g_draw;   // x = 1 one-sided static, 2 two-sided static (leaf / grass cards), 3 skinned (characters; never kept)
};

struct VsOut
{
    VSOUT_FIELDS
};

struct SoOut
{
    float4 pos : POSITION;
};

[maxvertexcount(3)]
void main(triangle VsOut v[3], inout TriangleStream<SoOut> stream)
{
    [unroll]
    for (int i = 0; i < 3; ++i)
    {
        SoOut o;
        o.pos = float4(v[i].VSOUT_POS.xyz / v[i].VSOUT_POS.w, g_draw.x);
        stream.Append(o);
    }
}
