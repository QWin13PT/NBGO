// Voxelizer pixel shader (ADR-0038 / ADR-0039 step 2): SV_Position IS the voxel. Sets one occupancy bit.
// Two ways in:
//   VXPS_GS   - after voxel_vox_gs.hlsl: SV_ViewportArrayIndex = axis, VXLEVEL = level.
//   otherwise - the 3-axis path for draws that use tessellation (no GS can follow Fox's domain shaders): b12 x = axis, y = level,
//               one re-issued draw per level and axis with an orthographic matrix in cVSScene.
// Target size per axis: x-axis view (z across, y up), y-axis view (x across, z up), z-axis view (x across, y up).
#include "voxel_gi.hlsli"

cbuffer cMgsvcsVox : register(b12)
{
    float4 g_vox;   // 3-axis path: x axis, y level
};

RWByteAddressBuffer g_occ : register(u0);

void Mark(float4 pos, int axis, int level)
{
    int px = (int)pos.x;
    int py = (int)pos.y;
    int3 v;
    if (axis == 2)
    {
        v = int3(px, VG_DIMY - 1 - py, (int)(pos.z * VG_DIMZ));
    }
    else if (axis == 0)
    {
        v = int3((int)(pos.z * VG_DIMX), VG_DIMY - 1 - py, px);
    }
    else
    {
        v = int3(px, (int)(pos.z * VG_DIMY), VG_DIMZ - 1 - py);
    }
    if (!VgInside(v) || level < 0 || level >= VG_LEVELS)
    {
        return;
    }
    uint idx = VgIndex(v, level);
    g_occ.InterlockedOr((idx >> 5) * 4, 1u << (idx & 31));
}

#ifdef VXPS_GS
void main(float4 pos : SV_Position, nointerpolation uint level : VXLEVEL, nointerpolation uint vp : SV_ViewportArrayIndex)
{
    Mark(pos, (int)vp, (int)level);
}
#else
void main(float4 pos : SV_Position)
{
    Mark(pos, (int)g_vox.x, (int)g_vox.y);
}
#endif
