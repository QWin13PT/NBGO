// GAME_BUILD: 1.0.15.4
// Ground field (grass placement from the real ground, analysis/grass_placement_recon.md): one texel per world cell in a
// window round the camera saying what the ground is like for plants. The grass shaders and the terrain PS read it
// through grass_place.hlsli. Built in three steps:
//   cs_base   per cell: Fox's terrain height (river_terrain.hlsli), its dominant layer -> kind (rock / sand / soil /
//             grass), the water level drawn into t9 (ground_field_draw.hlsl: Fox's water surfaces seen from above) and
//             the track mask in t10 (Fox's terrain decals drawn from above, as the ground relief's road mask)
//   cs_blur   separable box blur of the base (water share, water level x share, height, track); run for a near and a
//             far radius
//   cs_level  (in the game) the water levels from river v3's river map (surface height per 0.5 m cell, tile-stamped):
//             fills t9's texture in place of the emulator's water surfaces drawn from above
//   cs_final  wet = near water (both radii), not high above it, plus hollows (height below the far average);
//             harsh = slope + rock / sand; track; under water = depth / 1 m  -> RGBA8 (r wet, g harsh, b track, a water)
// Offline test: tests/emu/run_grass_place_emu.bat. Not wired into the plugin.

#include "river_common.hlsli"   // b6 / b7 / t4 / t5 / s4 Fox's terrain height; b8 river constants, t0 river map (cs_level)

cbuffer cField : register(b0)
{
    float4 f0;   // xy window origin (m, world x / z), z cell size (m), w cells across
    float4 f1;   // x blur radius (cells), y blur axis (0 = x, 1 = y), zw -
    float4 f2;   // x wet strip (fraction of the near box that is water for full wet), y the same for the far box,
                 // z height above the water where wetness is gone (m), w hollow depth for full wet (m)
    float4 f3;   // x slope (rise / run) for full harsh, y rock harsh, z sand harsh, w track gain
};

cbuffer cTerrainPsMat : register(b4)   // copy of Fox's terrain cPSMaterial: [0] tiles / atlas tile, [1].xy offset, [3].xy tile-map size
{
    float4 g_tpm[4];
};

Texture2D<float4> t_weightMap : register(t6);
Texture2D<float4> t_selectMap : register(t7);
Texture2D<float4> t_layerClass : register(t8);   // 16 x 1: layer -> G-buffer class (R x 255)
Texture2D<float> t_waterLevel : register(t9);    // field-sized, world y of the water surface, < -1e3 where none
Texture2D<float4> t_track : register(t10);       // field-sized, a = Fox's decal opacity
Texture2D<float4> t_in : register(t11);          // blur input / near blur (final)
Texture2D<float4> t_far : register(t12);         // far blur (final)
Texture2D<float4> t_base : register(t13);        // base (final)
SamplerState s_point : register(s2);
SamplerState s_linear : register(s3);

RWTexture2D<float4> u_out : register(u0);
RWTexture2D<float> u_level : register(u0);   // cs_level only

// Dominant terrain layer at a world point (Fox's NSelectMaterials, as ground_terrain_ps.hlsl SelectMaterials and
// ground_prints.hlsl TerrainLayer): the class of that layer.
float LayerClass(float2 xz)
{
    float2 p = (xz - float2(t_obj[11].x, t_obj[11].z)) / float2(t_obj[10].x, t_obj[10].z);
    float2 snap = floor(p * g_tpm[3].xy) / g_tpm[3].xy;
    float3 tile = floor(g_tileMap.SampleLevel(s_point, snap, 0).xyz * 255.4);
    float2 a = frac(p * g_tpm[0].xy * exp2(-tile.z)) + tile.xy;
    a = a * g_tpm[0].zw + g_tpm[1].xy;
    float4 ids = floor(t_selectMap.SampleLevel(s_point, p, 0) * 255.4);
    float4 w = floor(t_weightMap.SampleLevel(s_linear, a, 0) * 256.0);
    float4 key = w + ids / 256.0;
    float best = max(max(key.x, key.y), max(key.z, key.w));
    float layer = round(frac(best) * 256.0);
    return round(t_layerClass.Load(int3((int)layer, 0, 0)).r * 255.0);
}

float2 CellXz(uint2 c)
{
    return f0.xy + (float2(c) + 0.5) * f0.z;
}

// water level per field cell from the river map (cell size r0.x, world-anchored, valid where the tile stamp matches)
[numthreads(8, 8, 1)]
void cs_level(uint3 id : SV_DispatchThreadID)
{
    uint n = (uint)f0.w;
    if (id.x >= n || id.y >= n)
    {
        return;
    }
    float2 xz = CellXz(id.xy);
    float level = -1e4;
    if (r0.x > 0.0)
    {
        float4 c = RiverCell(int2(floor(xz / r0.x)));
        level = c.z > 0.5 ? c.w : -1e4;
    }
    u_level[id.xy] = level;
}

// base: x water (0 / 1), y water level x water, z terrain height, w track
[numthreads(8, 8, 1)]
void cs_base(uint3 id : SV_DispatchThreadID)
{
    uint n = (uint)f0.w;
    if (id.x >= n || id.y >= n)
    {
        return;
    }
    float2 xz = CellXz(id.xy);
    float h = TerrainValid() ? TerrainHeight(xz) : 0.0;
    float level = t_waterLevel.Load(int3(id.xy, 0));
    float water = level > h + 0.02 ? 1.0 : 0.0;
    float track = t_track.Load(int3(id.xy, 0)).a;
    u_out[id.xy] = float4(water, water * level, h, track);
}

[numthreads(8, 8, 1)]
void cs_blur(uint3 id : SV_DispatchThreadID)
{
    int n = (int)f0.w;
    if ((int)id.x >= n || (int)id.y >= n)
    {
        return;
    }
    int r = (int)f1.x;
    int2 axis = f1.y < 0.5 ? int2(1, 0) : int2(0, 1);
    float4 sum = 0.0;
    for (int k = -r; k <= r; ++k)
    {
        int2 c = clamp(int2(id.xy) + axis * k, 0, n - 1);
        sum += t_in.Load(int3(c, 0));
    }
    u_out[id.xy] = sum / (2 * r + 1);
}

[numthreads(8, 8, 1)]
void cs_final(uint3 id : SV_DispatchThreadID)
{
    int n = (int)f0.w;
    if ((int)id.x >= n || (int)id.y >= n)
    {
        return;
    }
    float4 b = t_base.Load(int3(id.xy, 0));
    float4 nearB = t_in.Load(int3(id.xy, 0));
    float4 farB = t_far.Load(int3(id.xy, 0));
    float h = b.z;
    float2 xz = CellXz(id.xy);

    // water nearby, and how high above it this cell is (the average level of the water in the far box)
    float level = farB.x > 1e-3 ? farB.y / farB.x : -1e4;
    float above = h - level;
    float nearWater = max(saturate(nearB.x / f2.x), saturate(farB.x / f2.y) * 0.7);
    float wet = nearWater * (1.0 - smoothstep(0.0, f2.z, above));
    float hollow = saturate((farB.z - h) / f2.w);
    wet = saturate(max(wet, hollow * 0.8));

    // slope from the near-blurred heights two cells either side (Fox's heights are 2 m texels: one-cell differences
    // are speckle)
    int2 c = int2(id.xy);
    float hx0 = t_in.Load(int3(clamp(c - int2(2, 0), 0, n - 1), 0)).z;
    float hx1 = t_in.Load(int3(clamp(c + int2(2, 0), 0, n - 1), 0)).z;
    float hz0 = t_in.Load(int3(clamp(c - int2(0, 2), 0, n - 1), 0)).z;
    float hz1 = t_in.Load(int3(clamp(c + int2(0, 2), 0, n - 1), 0)).z;
    float slope = length(float2(hx1 - hx0, hz1 - hz0)) / (4.0 * f0.z);
    float cls = TerrainValid() ? LayerClass(xz) : 21.0;
    float kind = cls == 19.0 ? f3.y : (cls == 20.0 ? f3.z : 0.0);   // 19 rock / pebbles, 20 sand (Afghanistan)
    float harsh = saturate(max(slope / f3.x, kind));

    float track = saturate(nearB.w * f3.w);
    float under = b.x > 0.5 ? saturate((b.y - h) / 1.0) : 0.0;
    u_out[id.xy] = float4(wet, harsh, track, under);
}
