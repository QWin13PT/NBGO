#ifndef MGSVCS_RIVER_TERRAIN_HLSLI
#define MGSVCS_RIVER_TERRAIN_HLSLI

// GAME_BUILD: 1.0.15.4
// River v3 (ADR-0037): Fox's terrain height at any world (x, z), so rivers know their bed, banks and slope.
//
// Port of the height fetch in Fox's terrain vertex shader (NewTerrain_Depth_vs, hash d5c49820e663fd0e;
// FINDINGS "River v3 recon"). The VS turns a grid vertex into a height like this:
//     p      = grid * localParam[0].xy + localParam[0].zw          (tile-table space, 0..1 over the whole map)
//     p      = min(p, 0.999756)
//     tile   = floor(tileMap.SamplePoint(p).rgb * 255.4)           (atlas tile x, y, lod; asm round_ni)
//     a      = frac(p * materials[0].xy * 2^-lod) + tile.xy
//     h      = heightAtlas.SampleLinear(a * materials[0].zw + materials[1].xy).r
//     world  = (p.x, h, p.y) * localParam[1].xyz + localParam[2].xyz     (m_world = identity for terrain)
// Here we go the other way: world xz -> p by undoing localParam[1].xz / localParam[2].xz, then the same lookup.
// Verified against the depth buffer in tools/terrain_height.py (82 % of pixels within 10 cm).
//
// Inputs (copied from Fox's bound resources at a terrain draw by the plugin, mgsvcs_river.h):
//   b6 = copy of Fox's cVSObject (208 B: rows 10, 11 = localParam[1], [2] = map size / height scale and offset)
//   b7 = copy of Fox's cVSMaterial (128 B: rows 0, 1 = tile geometry of the atlas)
//   t4 = samplerTileMapTexture (128x128 BGRA8), t5 = samplerHeightMapTexture (1024x2048 R16_UNORM)
//   s4 = linear wrap sampler

cbuffer cTerrainObj : register(b6)
{
    float4 t_obj[13];
};

cbuffer cTerrainMat : register(b7)
{
    float4 t_mat[8];
};

Texture2D<float4> g_tileMap : register(t4);
Texture2D<float> g_heightAtlas : register(t5);
SamplerState g_terrainSampler : register(s4);

// False until the plugin has copied a terrain draw's constants (all zero before): callers fall back to "no terrain".
bool TerrainValid()
{
    return t_obj[10].x > 1.0 && t_obj[10].z > 1.0 && t_mat[0].x > 0.5;
}

float TerrainHeight(float2 xz)
{
    float2 p = (xz - float2(t_obj[11].x, t_obj[11].z)) / float2(t_obj[10].x, t_obj[10].z);
    p = min(p, 0.999756);
    uint2 size;
    g_tileMap.GetDimensions(size.x, size.y);
    int2 tc = clamp(int2(floor(p * float2(size))), int2(0, 0), int2(size) - 1);
    float3 tile = floor(g_tileMap.Load(int3(tc, 0)).rgb * 255.4);   // the VS uses round_ni (floor)
    float2 a = frac(p * t_mat[0].xy * exp2(-tile.z)) + tile.xy;
    a = a * t_mat[0].zw + t_mat[1].xy;
    float h = g_heightAtlas.SampleLevel(g_terrainSampler, a, 0);
    return h * t_obj[10].y + t_obj[11].y;
}

#endif
