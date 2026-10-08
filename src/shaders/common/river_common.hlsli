#ifndef MGSVCS_RIVER_COMMON_HLSLI
#define MGSVCS_RIVER_COMMON_HLSLI

// GAME_BUILD: 1.0.15.4
// River v3 (ADR-0037): grid, constants and river-map access shared by the river compute passes and the
// tessellated surface.
//
// The simulation grid is world-anchored and toroidal: RN x RN cells of r0.x metres (256 x 0.5 m = 128 m)
// around the camera, texel = world cell & 255. The window is [lo, lo + 255] with lo = cameraCell - 128; a
// texel outside it holds data from 256 cells away and must never be read as neighbour data.

#include "river_terrain.hlsli"

#define RN 256
#define RMASK 255

// Fox's VS scene constants (bound at b2 while Fox draws a river: identical to the PS ones, FINDINGS).
cbuffer cVSScene : register(b2)
{
    float4 g_pv[4];
    float4 g_proj[4];
    float4 g_view[4];
    float4 g_shadowProj[4];
    float4 g_shadowProj2[4];
    float4 g_eyepos;
    float4 g_projParam;
    float4 g_viewportSize;
};

// Our river constants.
cbuffer cRiverSim : register(b8)
{
    float4 r0;   // x cell size (m), y gravity, z minimum depth used for speeds (m), w red-black colour (0 / 1)
    float4 r1;   // x SOR omega, y leak kappa, z-w unused
    float4 r2;   // x obstacle minimum height above the terrain (m), y obstacle top at most this far above the surface (m),
                 // z Bernoulli exaggeration, w bank taper strength (0..1)
    float4 r3;   // x wake strength (0..1), y speed cap (m/s), z obstacle persistence (frames), w unused
};

// Camera from the (rigid) view matrix: eye = -R^T t. (m_eyepos did not match the river's world in-game.)
float3 FoxEye()
{
    float3 t = float3(g_view[0].w, g_view[1].w, g_view[2].w);
    return -(g_view[0].xyz * t.x + g_view[1].xyz * t.y + g_view[2].xyz * t.z);
}

int2 WinLo()
{
    return int2(floor(FoxEye().xz / r0.x)) - RN / 2;
}

// World cell held by texel t for a window starting at lo.
int2 WorldCell(int2 t, int2 lo)
{
    return lo + ((t - lo) & RMASK);
}

bool InWindow(int2 c, int2 lo)
{
    int2 d = c - lo;
    return all(d >= 0) && all(d < RN);
}

uint2 TexelOf(int2 c)
{
    return uint2(c & RMASK);
}

float2 CellCentre(int2 c)
{
    return (float2(c) + 0.5) * r0.x;
}

uint EncodeH(float y)
{
    return (uint)clamp((y + 3000.0) * 256.0, 2.0, 4294967040.0);
}

float DecodeH(uint e)
{
    return e / 256.0 - 3000.0;
}

// River map (the flow-map pass of water_river_flow_*): xy = flow (m/s), z = tile stamp, w = surface height.
// Same grid (256 x 0.5 m) and same tile stamps as water_river_tess.hlsli: a texel is valid only if it was written
// for the 128 m world tile its cell belongs to.
Texture2D<float4> g_riverMap : register(t0);

float RiverStamp(int2 tile)
{
    return 1.0 + float((tile.x + 2048) * 4096 + (tile.y + 2048));   // exact in float32 (< 2^24)
}

// xy = flow, z = 1 if a river mesh covered this cell, w = surface height there.
float4 RiverCell(int2 c)
{
    float4 f = g_riverMap.Load(int3(c & RMASK, 0));
    int2 tile = int2(floor(float2(c) / RN));
    bool ok = abs(f.z - RiverStamp(tile)) < 0.5;
    return ok ? float4(f.xy, 1.0, f.w) : float4(0.0, 0.0, 0.0, 0.0);
}

// Cell kinds in geom.y
#define KIND_NONE 0.0       // no river mesh here
#define KIND_WATER 1.0
#define KIND_BANK 2.0       // under the river polygon but dry (terrain above the surface)
#define KIND_OBSTACLE 3.0   // a prop or body that breaks the surface

#endif
