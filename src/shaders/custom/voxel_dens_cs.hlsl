// Voxel world -> smooth density volume (ADR-0038 step 3, ADR-0039 step 2: four levels). The occupancy bits are binary and blocky;
// rays traced through a filtered density volume (trilinear) give soft, non-blocky occlusion. density = self + 0.25 per occupied
// face neighbour, so a one-voxel wall fades over its neighbouring voxels instead of ending in a hard step.
// t4 occupancy bits (raw), u0 density (R8, 128 x 64 x 768: levels stacked along z). Dispatch 32 x 16 x 192 groups of 4x4x4.
#include "voxel_gi.hlsli"

ByteAddressBuffer g_occ : register(t4);
RWTexture3D<float> g_dens : register(u0);

float Occ(int3 c, int level)
{
    if (!VgInside(c))
    {
        return 0.0;
    }
    uint idx = VgIndex(c, level);
    return ((g_occ.Load((idx >> 5) * 4) >> (idx & 31)) & 1u) != 0u ? 1.0 : 0.0;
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
    float faces = Occ(c + int3(1, 0, 0), level) + Occ(c - int3(1, 0, 0), level) + Occ(c + int3(0, 1, 0), level) +
        Occ(c - int3(0, 1, 0), level) + Occ(c + int3(0, 0, 1), level) + Occ(c - int3(0, 0, 1), level);
    g_dens[id] = saturate(Occ(c, level) + 0.25 * faces);
}
