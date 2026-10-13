// Snapshot geometry (ADR-0040 U2b): streams out the clip-space position of every triangle of one Fox draw, so the offline
// reference renderer gets the frame's own triangles without RenderDoc. Created with CreateGeometryShaderWithStreamOutput
// (stream 0, "POSITION" xyzw, 16-byte stride, nothing rasterized); tools/ref_scene_build.py maps the positions back to world
// space with the draw's own cVSScene rows 0..3, exactly as for a RenderDoc post-VS export.
//
// The input struct must match the vertex shader's output signature register for register: the plugin passes the same
// VSOUT_FIELDS / VSOUT_POS it builds for the voxelizer GS (voxel_vox_gs.hlsl).
#ifndef VSOUT_FIELDS
#define VSOUT_FIELDS float4 f0 : SV_Position;
#define VSOUT_POS f0
#endif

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
        o.pos = v[i].VSOUT_POS;
        stream.Append(o);
    }
}
