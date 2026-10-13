// Voxel world (ADR-0038 / ADR-0039 step 2): layout shared by the voxelizer (voxel_vox_gs.hlsl, voxel_occ_ps.hlsl), the density
// volume (voxel_dens_cs.hlsl), the tracers (voxel_ao_cs.hlsl, local_light_ps.hlsl) and the debug view (voxel_debug_cs.hlsl).
//
// Six nested levels, each 128 x 64 x 128 cells, centred on the camera: cell 0.25 / 0.5 / 1 / 2 / 4 / 8 m, so 32 .. 1024 m across
// (512 m up and down at the coarsest).
// A level's origin is snapped to whole cells of that level, so a voxel never moves while the camera walks.
// Occupancy = one BIT per voxel in two raw buffers set with InterlockedOr by the voxelizer: STATIC geometry persists (world-locked,
// toroidal slots: world cell & (size - 1)) and is erased only where the camera sees empty space (voxel_carve_cs.hlsl) or when a slot
// is re-used by a cell entering the window; DYNAMIC geometry (skinned meshes: characters) is cleared every frame.
// Density = one R8 3D texture 128 x 64 x 768: the six levels stacked along z.
#define VG_DIMX 128
#define VG_DIMY 64
#define VG_DIMZ 128
#define VG_LEVELS 6
#define VG_COUNT (VG_DIMX * VG_DIMY * VG_DIMZ)

static const float kVgCell[VG_LEVELS] = { 0.25, 0.5, 1.0, 2.0, 4.0, 8.0 };

float3 VgDims()
{
    return float3(VG_DIMX, VG_DIMY, VG_DIMZ);
}

float3 VgOrigin(float3 eye, int level)
{
    float c = kVgCell[level];
    return floor(eye / c) * c - VgDims() * c * 0.5;
}

uint VgIndex(int3 v, int level)
{
    return (uint)level * VG_COUNT + (uint)((v.z * VG_DIMY + v.y) * VG_DIMX + v.x);
}

bool VgInside(int3 v)
{
    return all(v >= 0) && v.x < VG_DIMX && v.y < VG_DIMY && v.z < VG_DIMZ;
}

// Density volume coordinate of a world position in a level (texel centres at +0.5), level stacked along z.
float3 VgDensUvw(float3 g, int level)
{
    return float3(g.x / VG_DIMX, g.y / VG_DIMY, (clamp(g.z, 0.5, VG_DIMZ - 0.5) + level * VG_DIMZ) / (VG_DIMZ * VG_LEVELS));
}

// Toroidal occupancy addressing (static and dynamic layers): the bit of window voxel v in a level lives at slot (origin cell + v)
// & (size - 1), so the window can move without copying. orgCell = VgOrigin / cell (whole cells).
int3 VgOriginCell(float3 eye, int level)
{
    return int3(floor(VgOrigin(eye, level) / kVgCell[level] + 0.5));
}

uint VgSlotIndex(int3 v, int level, int3 orgCell)
{
    int3 s = (orgCell + v) & int3(VG_DIMX - 1, VG_DIMY - 1, VG_DIMZ - 1);
    return (uint)level * VG_COUNT + (uint)((s.z * VG_DIMY + s.y) * VG_DIMX + s.x);
}

bool VgBit(ByteAddressBuffer b, uint idx)
{
    return ((b.Load((idx >> 5) * 4) >> (idx & 31)) & 1u) != 0u;
}
