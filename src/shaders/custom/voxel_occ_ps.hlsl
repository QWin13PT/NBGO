// Voxelizer pixel shader (ADR-0038 / ADR-0039 step 2): SV_Position IS the voxel. Sets one occupancy bit (toroidal slot, b11) in the
// buffer the plugin binds: the persistent static layer, or the per-frame dynamic layer for skinned meshes.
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
cbuffer cMgsvcsVoxOrg : register(b11)
{
    int4 g_orgCell[VG_LEVELS];   // each level's window origin in whole cells (toroidal slots)
};

RWByteAddressBuffer g_occ : register(u0);
#ifdef VXPS_BRICK
// ADR-0064 P4-1: levels 0-1, 64 bits per cell (4 x 4 x 4 sub-cells, bit (z * 4 + y) * 4 + x), the same toroidal slots
RWByteAddressBuffer g_brick : register(u1);

// A fragment of the 4x target (viewport 3 + axis) is a 6 cm column: the sub-cells the triangle spans along the axis inside it
void MarkBrick(float4 pos, int axis, int level)
{
    int px = (int)pos.x;
    int py = (int)pos.y;
    float dim = (axis == 2 ? VG_DIMZ : (axis == 0 ? VG_DIMX : VG_DIMY)) * 4.0;
    float zc = pos.z * dim;
    float dz = 0.5 * (abs(ddx(pos.z)) + abs(ddy(pos.z))) * dim + 0.25;
    int z0 = (int)floor(zc - dz);
    int z1 = min((int)floor(zc + dz), z0 + 3);
    [loop]
    for (int z = z0; z <= z1; ++z)
    {
        int3 s4;
        if (axis == 2)
        {
            s4 = int3(px, VG_DIMY * 4 - 1 - py, z);
        }
        else if (axis == 0)
        {
            s4 = int3(z, VG_DIMY * 4 - 1 - py, px);
        }
        else
        {
            s4 = int3(px, z, VG_DIMZ * 4 - 1 - py);
        }
        int3 v = s4 >> 2;
        int3 sb = s4 & 3;
        if (!VgInside(v) || any(s4 < 0) || level < 0 || level >= 2)
        {
            continue;
        }
        uint idx = VgSlotIndex(v, level, g_orgCell[level].xyz);
        uint bit = (uint)((sb.z * 4 + sb.y) * 4 + sb.x);
        g_brick.InterlockedOr((idx * 2u + (bit >> 5)) * 4u, 1u << (bit & 31u));
    }
}
#endif

// Marks every voxel layer the triangle spans along the view axis inside this pixel (depth +- half its change across the pixel,
// plus the GS widening): a surface tilted against the grid crosses two layers per pixel, and marking only the centre one left
// stripes and triangles of holes that light leaked through.
void Mark(float4 pos, int axis, int level)
{
    int px = (int)pos.x;
    int py = (int)pos.y;
    float dim = axis == 2 ? VG_DIMZ : (axis == 0 ? VG_DIMX : VG_DIMY);
    float zc = pos.z * dim;
    float dz = 0.5 * (abs(ddx(pos.z)) + abs(ddy(pos.z))) * dim + 0.25;
    int z0 = (int)floor(zc - dz);
    int z1 = min((int)floor(zc + dz), z0 + 3);
    [loop]
    for (int z = z0; z <= z1; ++z)
    {
        int3 v;
        if (axis == 2)
        {
            v = int3(px, VG_DIMY - 1 - py, z);
        }
        else if (axis == 0)
        {
            v = int3(z, VG_DIMY - 1 - py, px);
        }
        else
        {
            v = int3(px, z, VG_DIMZ - 1 - py);
        }
        if (!VgInside(v) || level < 0 || level >= VG_LEVELS)
        {
            continue;
        }
        uint idx = VgSlotIndex(v, level, g_orgCell[level].xyz);
        g_occ.InterlockedOr((idx >> 5) * 4, 1u << (idx & 31));
    }
}

#ifdef VXPS_GS
void main(float4 pos : SV_Position, nointerpolation uint level : VXLEVEL, nointerpolation uint vp : SV_ViewportArrayIndex)
{
#ifdef VXPS_BRICK
    if ((level & 0x80u) != 0u)
    {
        MarkBrick(pos, (int)vp - 3, (int)(level & 0x7Fu));
        return;
    }
#endif
    Mark(pos, (int)vp, (int)level);
}
#else
void main(float4 pos : SV_Position)
{
    Mark(pos, (int)g_vox.x, (int)g_vox.y);
}
#endif
