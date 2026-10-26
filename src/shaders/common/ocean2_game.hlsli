#ifndef MGSVCS_OCEAN2_GAME_HLSLI
#define MGSVCS_OCEAN2_GAME_HLSLI

// Ocean v2 in the game (the GodotOceanWaves port, ocean2_surface.hlsli): the settings the plugin binds at b11 for the
// grid VS (ocean2_grid_vs.hlsl) and the sea PS (ocean2_ps.hlsl). Filled by mgsvcs_ocean2.h ocean2_fill_cb.

#include "ocean2_surface.hlsli"

cbuffer cMgsvcsOcean2 : register(b11)
{
    float4 g_o2Scales[OCEAN2_MAX_CASCADES];   // per cascade: 1 / tile, 1 / tile, displacement scale x wave height, normal scale
    float4 g_o2A;                             // x cascades, y map size, z waves to (m, 0 = Godot's 150 m falloff), w far roughness
    float4 g_o2B;                             // x roughness, y normal strength, z sun strength, w sky strength
    float4 g_o2Water;                         // rgb water colour (linear), w contact foam width (m)
    float4 g_o2Foam;                          // rgb foam colour (linear), w contact foam strength
    float4 g_o2C;                             // x reflection strength, y sea level (0 = Fox's tile), z debug view, w 1 = on
    float4 g_o2D;                             // x tiling breakup (0 = off), y light from the sky (1 = the sun's strength follows the
                                              // game's sky brightness at Godot's sun : sky ratio; 0 = Fox's sun colour x pi)
    float4 g_o2E;                             // x sun glint, y translucency, z crest amplitude (m, the sea's Hs / 2), w rain (0-1)
    float4 g_o2F;                             // rgb translucency colour (linear), w rain drops per m^2 per second
    float4 g_o2G;                             // x water light: 1 = physical (single scattering + deep body), 0 = the port's, y march
                                              // steps, z march length (m), w phase g (Henyey-Greenstein)
    float4 g_o2H;                             // x scattering strength, y deep body brightness, z march fade end (m), w unused
};

Ocean2Params Ocean2GameParams()
{
    Ocean2Params p;
    [unroll]
    for (int i = 0; i < OCEAN2_MAX_CASCADES; ++i) p.scales[i] = g_o2Scales[i];
    p.numCascades = (uint)g_o2A.x;
    p.mapSize = g_o2A.y;
    p.farEnd = g_o2A.z;
    p.farRoughness = g_o2A.w;
    p.roughness = g_o2B.x;
    p.normalStrength = g_o2B.y;
    p.waterColor = g_o2Water.rgb;
    p.foamColor = g_o2Foam.rgb;
    p.antiTile = g_o2D.x;
    return p;
}

#endif
