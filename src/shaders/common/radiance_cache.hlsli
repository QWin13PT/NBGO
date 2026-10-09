// Shared by radiance_cache_cs.hlsl and sky_vis_cs.hlsl (ADR-0036): grid layout and addressing of the world radiance cache.
// Grid: 3 levels (cell 1 / 3 / 9 m), 64 x 32 x 64 cells each, centred on the camera, origin snapped to whole cells so a
// voxel never moves while the camera walks. Voxel = 16 bytes (r, g, b fixed point sums, count) in a raw buffer.
#define RC_DIMX 64
#define RC_DIMY 32
#define RC_DIMZ 64
#define RC_LEVELS 3
#define RC_COUNT (RC_DIMX * RC_DIMY * RC_DIMZ)
#define RC_STRIDE 4
#define RC_SCALE 2048.0

cbuffer cPSScene : register(b2)
{
    float4 g_scene[30];
};

cbuffer cMgsvcsGi : register(b13)
{
    float4 g_size;   // x,y half-res size, z,w full-res size
};

static const float kCell[RC_LEVELS] = { 1.0, 3.0, 9.0 };

float3 RcEye()
{
    return float3(g_scene[8].w, g_scene[9].w, g_scene[10].w);
}

float3 RcOrigin(int level)
{
    float cell = kCell[level];
    return floor(RcEye() / cell) * cell - float3(RC_DIMX, RC_DIMY, RC_DIMZ) * cell * 0.5;
}

// Voxel coordinates of a world position in a level, or (-1) when outside the window.
int3 RcVoxel(float3 world, int level)
{
    float3 g = (world - RcOrigin(level)) / kCell[level];
    int3 v = int3(floor(g));
    if (any(v < 0) || v.x >= RC_DIMX || v.y >= RC_DIMY || v.z >= RC_DIMZ)
    {
        return int3(-1, -1, -1);
    }
    return v;
}

uint RcAddr(int3 v, int level)
{
    return ((uint)level * RC_COUNT + (uint)((v.z * RC_DIMY + v.y) * RC_DIMX + v.x)) * 16u;
}

