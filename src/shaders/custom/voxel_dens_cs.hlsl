// Voxel world -> smooth density volume (ADR-0038 step 3, ADR-0039 step 2: four levels). The occupancy bits are binary and blocky;
// rays traced through a filtered density volume (trilinear) give soft, non-blocky occlusion. density = self + 0.25 per occupied
// face neighbour, so a one-voxel wall fades over its neighbouring voxels instead of ending in a hard step.
// b2 cPSScene (eye [20]), t4 static occupancy bits, t3 dynamic occupancy bits, u0 density (R8, 128 x 64 x 768: levels stacked along z). Dispatch 32 x 16 x 192 groups of 4x4x4.
#include "voxel_gi.hlsli"

cbuffer cPSScene : register(b2)
{
    float4 g_scene[30];
};

ByteAddressBuffer g_occ : register(t4);   // static layer (persistent)
ByteAddressBuffer g_dyn : register(t3);   // dynamic layer (this frame)
RWTexture3D<float> g_dens : register(u0);

static int3 s_org;

float Occ(int3 c, int level)
{
    if (!VgInside(c))
    {
        return 0.0;
    }
    uint idx = VgSlotIndex(c, level, s_org);
    return (VgBit(g_occ, idx) || VgBit(g_dyn, idx)) ? 1.0 : 0.0;
}

[numthreads(4, 4, 4)]
void main(uint3 id : SV_DispatchThreadID)
{
    int level = (int)(id.z >> 7);   // VG_DIMZ = 128
    int3 c = int3(id.x, id.y, (int)(id.z & 127u));
    if (id.x >= VG_DIMX || id.y >= VG_DIMY || level >= VG_LEVELS)
    {
        return;
    }
    s_org = VgOriginCell(g_scene[20].xyz, level);
    float faces = Occ(c + int3(1, 0, 0), level) + Occ(c - int3(1, 0, 0), level) + Occ(c + int3(0, 1, 0), level) +
        Occ(c - int3(0, 1, 0), level) + Occ(c + int3(0, 0, 1), level) + Occ(c - int3(0, 0, 1), level);
    // coarse levels (1 m and up) without the face spread: a 2 - 8 m cell beside a surface read as a quarter-solid wall and cones
    // leaving a wall or the ground were stopped by their own surface (human 2026-10-10: shade far too dark)
    float spread = level < 2 ? 0.25 : 0.0;
    g_dens[id] = saturate(Occ(c, level) + spread * faces);
}
