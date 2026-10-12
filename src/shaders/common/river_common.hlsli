#ifndef MGSVCS_RIVER_COMMON_HLSLI
#define MGSVCS_RIVER_COMMON_HLSLI

// GAME_BUILD: 1.0.15.4
// River v3 (ADR-0037): grid, constants and river-map access shared by the river compute passes and the
// tessellated surface.
//
// The simulation grid is world-anchored and toroidal: RN x RN cells of r0.x metres (256 x 0.5 m = 128 m)
// around the camera, texel = world cell & 255. The window is [lo, lo + 255] with lo = cameraCell - 128; a
// texel outside it holds data from 256 cells away and must never be read as neighbour data.

// Pixel shaders that bind their own t0 / t4 / t5 define RIVER_NO_TERRAIN / RIVER_NO_MAP first.
#ifndef RIVER_NO_TERRAIN
#include "river_terrain.hlsli"
#endif
#include "river_constants.hlsli"

#define RN 256
#define RMASK 255

// Fox's VS scene constants (bound at b2 while Fox draws a river: identical to the PS ones, FINDINGS).
// Pixel shaders that also include water_common.hlsli get the same buffer (cPSScene) from there: same field names.
#ifndef MGSVCS_WATER_COMMON_HLSLI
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
#endif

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

// Cell kinds in geom.y
#define KIND_NONE 0.0       // no river mesh here
#define KIND_WATER 1.0
#define KIND_BANK 2.0       // under the river polygon but dry (terrain above the surface)
#define KIND_OBSTACLE 3.0   // a prop or body that breaks the surface

#ifndef RIVER_NO_MAP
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
#endif

// ---- eddies (water review 2026-10-12, visual item F; ADR-0037 amendment 12). Behind a rock the solved current is dead water
// (the solver's wake term), but real water there swirls: vortices shed by the obstacle drift downstream and slowly turn. The swirl
// is the curl of a smooth noise stream function (divergence free, so it moves ripples and foam around without piling them up),
// drifting with the free stream, scaled by how much slower the solved flow is than the authored one (the wake) and by the free
// stream speed. Used by river3_surface_ps.hlsl (the flow-following ripples) and river_foam_cs.hlsl (foam advection), identically.
// r10.w = strength (0 = off).
float R3Hash3(float3 p)
{
    p = frac(p * 0.1031);
    p += dot(p, p.zyx + 31.32);
    return frac((p.x + p.y) * p.z);
}

float R3Noise3(float3 p)
{
    float3 i = floor(p);
    float3 f = p - i;
    f = f * f * (3.0 - 2.0 * f);
    float a = lerp(lerp(R3Hash3(i), R3Hash3(i + float3(1, 0, 0)), f.x), lerp(R3Hash3(i + float3(0, 1, 0)), R3Hash3(i + float3(1, 1, 0)), f.x), f.y);
    float b = lerp(lerp(R3Hash3(i + float3(0, 0, 1)), R3Hash3(i + float3(1, 0, 1)), f.x),
                   lerp(R3Hash3(i + float3(0, 1, 1)), R3Hash3(i + float3(1, 1, 1)), f.x), f.y);
    return lerp(a, b, f.z);
}

float R3EddyPsi(float2 p, float t)
{
    return R3Noise3(float3(p * 0.9, t * 0.35)) + 0.5 * R3Noise3(float3(p * 2.1 + 7.3, t * 0.6 + 3.1));
}

// How dead the water is here (0 = free stream, 1 = still behind an obstacle), from the solved (v) and authored (a) flow.
float R3Wake(float2 v, float2 a)
{
    float sa = length(a);
    float w = saturate(1.0 - length(v) / max(sa, 1e-3));
    return w * w * saturate((sa - 0.2) / 0.3);
}

// Swirl velocity (m/s, world xz) to add to the solved flow at xz.
float2 R3EddyVel(float2 xz, float2 v, float2 a, float time)
{
    float wake = R3Wake(v, a) * r10.w;
    if (wake < 0.01)
    {
        return 0.0;
    }
    float2 p = xz - a * (time * 0.5);    // shed vortices drift downstream at about half the free stream
    const float e = 0.12;
    float psi = R3EddyPsi(p, time);
    float dx = (R3EddyPsi(p + float2(e, 0.0), time) - psi) / e;
    float dz = (R3EddyPsi(p + float2(0.0, e), time) - psi) / e;
    return float2(dz, -dx) * (length(a) * 0.45 * wake);
}

// ---- waterfall plunge (water review 2026-10-12, visual item D; ADR-0037 amendment 13). Fox draws a waterfall as part of a river mesh
// whose steep section the river map leaves out (water_river_flow_ps discards steep triangles), so the map holds the upper river and
// the pool at their own levels, a cell or two apart. Water cell c is at the foot of a fall when a river surface within ~1 m is much
// higher than its own: returns 0..1 (0 below a 0.8 m drop, 1 from about 4 m). Same answer in the foam and the wave passes.
float R3Plunge(Texture2D<float> bedTex, Texture2D<float4> geomTex, int2 c, int2 lo)
{
    if (!InWindow(c, lo))
    {
        return 0.0;
    }
    float4 G = geomTex.Load(int3(TexelOf(c), 0));
    if (G.y != KIND_WATER)
    {
        return 0.0;
    }
    float s = bedTex.Load(int3(TexelOf(c), 0)) + G.x;
    float top = s;
    [unroll]
    for (int j = -2; j <= 2; ++j)
    {
        [unroll]
        for (int i = -2; i <= 2; ++i)
        {
            int2 n = c + int2(i, j);
            if ((i != 0 || j != 0) && InWindow(n, lo))
            {
                float4 g = geomTex.Load(int3(TexelOf(n), 0));
                if (g.y == KIND_WATER)
                {
                    top = max(top, bedTex.Load(int3(TexelOf(n), 0)) + g.x);
                }
            }
        }
    }
    return saturate((top - s - 0.8) / 3.2);
}


#endif
