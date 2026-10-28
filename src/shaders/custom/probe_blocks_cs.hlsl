// ADR-0064 (probe GI, in game): which 4 x 4 x 4 blocks of the voxel world's static layer hold anything, so the probes' rays can
// jump over empty blocks in one step (the offline trace's empty-space skipping, P4-0b). Blocks are world-aligned (slot >> 2:
// the occupancy's toroidal slots keep groups of 4 together), 32 x 16 x 32 per level. One thread per output word: the 32 blocks
// along x of one (y, z) block row of a level, read as 16 rows of 128 occupancy bits.
// t0 occupancy (static layer, voxel_gi.hlsli), u0 block bits (6 x 16384 bits; bit (z * 16 + y) * 32 + x of a level).
#include "voxel_gi.hlsli"

ByteAddressBuffer g_occ : register(t0);
RWByteAddressBuffer g_blk : register(u0);

[numthreads(64, 1, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
    const uint w = id.x;   // L x 512 + bz x 16 + by
    if (w >= VG_LEVELS * 512u)
    {
        return;
    }
    const uint L = w >> 9;
    const uint bz = (w >> 4) & 31u;
    const uint by = w & 15u;
    uint4 acc = uint4(0u, 0u, 0u, 0u);
    [unroll]
    for (uint dz = 0; dz < 4u; ++dz)
    {
        [unroll]
        for (uint dy = 0; dy < 4u; ++dy)
        {
            const uint row = L * VG_COUNT + ((bz * 4u + dz) * VG_DIMY + (by * 4u + dy)) * VG_DIMX;   // multiple of 128
            acc |= g_occ.Load4((row >> 5) * 4u);
        }
    }
    uint bits = 0u;
    [unroll]
    for (uint bx = 0; bx < 32u; ++bx)
    {
        const uint word = bx < 8u ? acc.x : (bx < 16u ? acc.y : (bx < 24u ? acc.z : acc.w));
        bits |= ((word >> ((bx & 7u) * 4u)) & 15u) != 0u ? (1u << bx) : 0u;
    }
    g_blk.Store(w * 4u, bits);
}
