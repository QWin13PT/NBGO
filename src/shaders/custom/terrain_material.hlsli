#ifndef MGSVCS_TERRAIN_MATERIAL_HLSLI
#define MGSVCS_TERRAIN_MATERIAL_HLSLI

// GAME_BUILD: 1.0.15.4
// The ground's material at any map position, outside Fox's terrain draws (terrain blending, ADR-0072): Fox's
// NSelectMaterials and NFetchTerrainMaterial2 as src/shaders/custom/ground_terrain_ps.hlsl rewrites them (matched to
// Fox's NewTerrain_PackedMaterial[_Near]_ps in tests/emu/terrain_ps_emu.cpp), with the texture gradients passed in
// instead of taken from the screen: a pixel of a rock face is not a pixel of the ground, so its derivatives would pick
// the wrong mip. Keep the two in step until ground_terrain_ps.hlsl uses this file. Lives next to the shaders (not in
// common\): the plugin's shader folder is flat.
//
// Fox's bindings at its terrain colour draws, on the same registers (the plugin re-binds what it captured there):
// b4 cPSMaterial ([0] tiles per map / weight-map tile, [1].xy offset, [2].xy texture repeats per map, [3].xy tile-map
// size), s8 point wrap, s10 linear wrap, s11 linear clamp, s13 anisotropic clamp, t0 albedo / t1 normal / t2 srm atlases
// (4 x 4 layers + packed mips), t4 tile map (also the height lookup's table), t6 weight map, t7 select map, t8 layer ->
// G-buffer class.

cbuffer cPSMaterial : register(b4)
{
    float4 m_materials[8];
};

SamplerState s_pointWrap : register(s8);
SamplerState s_linearWrap : register(s10);
SamplerState s_linearClamp : register(s11);
SamplerState s_anisoClamp : register(s13);
Texture2D t_albedo : register(t0);
Texture2D t_normal : register(t1);
Texture2D t_srm : register(t2);
Texture2D t_tileMap : register(t4);
Texture2D t_weight : register(t6);
Texture2D t_select : register(t7);
Texture2D t_indices : register(t8);

#define MATERIAL_TEXTURE_RESOLUTION 960.0   // Fox: the period of a layer tile at full texture size
#define SIMPLE_MIP_LEVELS 5.0               // Fox: past this lod the packed low-mip tile is read

float3 DecodeNormalTexture(float4 c)
{
    float3 n = c.agb * 2.0 - 1.0;
    float t = saturate(1.0 - n.x * n.x - n.y * n.y) + 0.0001;
    n.z = t * rsqrt(t);
    return n;
}

// Fox's NSelectMaterials: the two strongest of the four layers at this point and their weights (sum 1), and the
// G-buffer class of the strongest.
void SelectMaterials(float2 uv, float2 tileUv, out float4 index, out float4 weight, out float topClass)
{
    tileUv = floor(tileUv * m_materials[3].xy) / m_materials[3].xy;
    float4 tile = floor(t_tileMap.SampleLevel(s_pointWrap, tileUv, 0) * 255.4);
    float2 tuv = uv * m_materials[0].xy * exp2(-tile.z);
    float2 physical = (tile.xy + frac(tuv)) * m_materials[0].zw + m_materials[1].xy;
    float4 lists = floor(t_select.SampleLevel(s_pointWrap, uv, 0) * 255.4);
    float4 w = t_weight.SampleLevel(s_linearWrap, physical, 0);
    float4 k = lists * (1.0 / 256.0) + floor(w * 256.0);
    k.xy = k.x > k.y ? k.xy : k.yx;
    k.zw = k.z > k.w ? k.zw : k.wz;
    k.xz = k.x > k.z ? k.xz : k.zx;
    k.yw = k.y > k.w ? k.yw : k.wy;
    k.yz = k.y > k.z ? k.yz : k.zy;
    index = frac(k) * 256.0;
    weight = floor(k) / 256.0;
    topClass = t_indices.SampleLevel(s_pointWrap, float2(index.x * (1.0 / 16.0) + 0.5 / 16.0, 0.0), 0).x;
    weight.x += 0.001;
    weight.xy = weight.xy / (weight.x + weight.y);
}

// Fox's NFetchTerrainMaterial2 with the map-uv gradients given (ddxMap, ddyMap: how far the map uv moves per pixel).
void FetchMaterialGrad(float2 uv, float2 ddxMap, float2 ddyMap, float4 index, float4 alpha, out float4 albedo,
    out float3 nrm, out float2 srm)
{
    float2 texcoord = uv * m_materials[2].xy;
    float2 ddxUv = ddxMap * m_materials[2].xy;
    float2 ddyUv = ddyMap * m_materials[2].xy;
    float2 base = frac(texcoord);
    float maxD = max(dot(ddxUv, ddxUv), dot(ddyUv, ddyUv));
    float lod = max(0.0, log2(maxD * MATERIAL_TEXTURE_RESOLUTION * MATERIAL_TEXTURE_RESOLUTION) * 0.5);
    float4 atlas = float4(32.0 / 1024.0 * 0.25, 0.25, 960.0 / 1024.0 * 0.25, lod);
    {
        float packedLod = max(lod - SIMPLE_MIP_LEVELS, 0.0);
        float4 packedAtlas = float4(98.0 / 256.0 / 16.0 + 0.75, 1.0 / 16.0, 60.0 / 256.0 / 16.0, packedLod);
        float packed = step(SIMPLE_MIP_LEVELS, lod);
        atlas = (1.0 - packed) * atlas + packed * packedAtlas;
    }
    float2 high = floor(index.xy / 4.0);
    float4 layer = float4(index.xy - high * 4.0, high);
    float4 offset = layer * atlas.y + atlas.x;
    float2 scaled = base * atlas.z;
    float4 tc = scaled.xxyy + offset;
    float4 tc0 = float4(tc.xz, 0.0, atlas.w);
    float4 tc1 = float4(tc.yw, 0.0, atlas.w);
    ddxUv *= atlas.z;
    ddyUv *= atlas.z;
    albedo = t_albedo.SampleGrad(s_anisoClamp, tc0.xy, ddxUv, ddyUv) * alpha.x;
    nrm = DecodeNormalTexture(t_normal.SampleGrad(s_anisoClamp, tc0.xy, ddxUv, ddyUv)) * alpha.x;
    srm = t_srm.SampleLevel(s_linearWrap, tc0.xy, tc0.w).xy * alpha.x;
    albedo += t_albedo.SampleGrad(s_anisoClamp, tc1.xy, ddxUv, ddyUv) * alpha.y;
    nrm += DecodeNormalTexture(t_normal.SampleGrad(s_anisoClamp, tc1.xy, ddxUv, ddyUv)) * alpha.y;
    srm += t_srm.SampleLevel(s_linearClamp, tc1.xy, tc1.w).xy * alpha.y;
}

#endif
