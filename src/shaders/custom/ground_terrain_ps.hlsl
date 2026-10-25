// GAME_BUILD: 1.0.15.4
// ORIGINAL_HASH: b712a123bdfffa62 (NewTerrain_PackedMaterial_Near_ps), 4ee9adc038d68116 (NewTerrain_PackedMaterial_ps:
//                compile with TERRAIN_FAR)
// Ground relief, parallax mode (ADR-0054 amendment 1): Fox's two terrain pixel shaders rewritten from their debug source
// (scratch only; nothing pasted). Same inputs, outputs, registers and maths as Fox's (3-target G-buffer profile, DX11
// gradient path); tests/emu/terrain_ps_emu.cpp draws the exported terrain patches with Fox's shader and with this one
// and compares the three targets. With RELIEF_POM the material is read where a parallax march through the relief
// heights (ground_relief_cs.hlsl, the same array the geometry mode carves with) meets the view ray: the ground looks
// carved, the triangles stay Fox's (the depth pre-pass and the EQUAL test are untouched). With RELIEF_POM_DETAIL as well
// (amendment 4, the geometry mode's pixel shader): the triangles already carry the heights blurred to their size, the
// march adds only the finer detail the blur dropped.
//
// Fox's bindings, all left as Fox set them: b4 cPSMaterial ([0] tiles per map / weight-map tile, [1].xy offset,
// [2].xy texture repeats per map, [3].xy tile-map size), b5 cPSObject (far: world texture uv), s8 point wrap, s10 linear
// wrap, s11 linear clamp, s13 anisotropic clamp, t0 albedo / t1 normal / t2 srm atlases (4 x 4 layers + packed mips),
// t4 tile map, t6 weight map, t7 select map, t8 layer -> class, t9 world texture (far).
// Ours (RELIEF_POM only): b11 cRelief (mgsvcs_ground.h GroundReliefParams), b13 copy of the terrain VS cVSObject
// (localParam[1].x = metres per map), t12 the relief array.
// Ours (GRASS_PLACE, offline test 2026-10-25): b12 cGrassPlace, b13 the same VS copy, t13 / s12 the ground field.

cbuffer cPSMaterial : register(b4)
{
    float4 m_materials[8];
};
#ifdef TERRAIN_FAR
cbuffer cPSObject : register(b5)
{
    float4 m_viewWorld[4];
    float4 m_world[4];
    float4 m_useWeightCount;
    float4 m_localParam[4];
};
#endif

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
#ifdef TERRAIN_FAR
Texture2D t_world : register(t9);
#endif

#define MATERIAL_TEXTURE_RESOLUTION 960.0   // Fox: the period of a layer tile at full texture size
#define SIMPLE_MIP_LEVELS 5.0               // Fox: past this lod the packed low-mip tile is read

struct PsIn
{
    float4 uv : TEXCOORD0;          // map uv (xy), again for the tile map (zw)
    float lod : TEXCOORD1;          // far: world-texture blend (Fox's distance fade)
    float3 physical : TEXCOORD2;    // unused (height atlas uv + lod)
    float3 tangentX : TEXCOORD5;    // view-space frame: +u, -v, normal
    float3 tangentZ : TEXCOORD6;
    float3 normal : TEXCOORD7;
#ifdef RELIEF_POM
    float4 pos : SV_Position;
#endif
};

struct PsOut
{
    float4 c0 : SV_Target0;
    float4 c1 : SV_Target1;
    float4 c2 : SV_Target2;
};

float3 DecodeNormalTexture(float4 c)
{
    float3 n = c.agb * 2.0 - 1.0;
    float t = saturate(1.0 - n.x * n.x - n.y * n.y) + 0.0001;
    n.z = t * rsqrt(t);
    return n;
}

// Fox's NSelectMaterials: the two strongest of the four layers at this point and their weights (sum 1).
void SelectMaterials(float2 uv, float2 tileUv, out float4 index, out float4 weight, out float topClass)
{
    tileUv = floor(tileUv * m_materials[3].xy) / m_materials[3].xy;
    float4 tile = floor(t_tileMap.Sample(s_pointWrap, tileUv) * 255.4);
    float2 tuv = uv * m_materials[0].xy * exp2(-tile.z);
    float2 physical = (tile.xy + frac(tuv)) * m_materials[0].zw + m_materials[1].xy;
    float4 lists = floor(t_select.Sample(s_pointWrap, uv) * 255.4);
    float4 w = t_weight.Sample(s_linearWrap, physical);
    float4 k = lists * (1.0 / 256.0) + floor(w * 256.0);
    k.xy = k.x > k.y ? k.xy : k.yx;
    k.zw = k.z > k.w ? k.zw : k.wz;
    k.xz = k.x > k.z ? k.xz : k.zx;
    k.yw = k.y > k.w ? k.yw : k.wy;
    k.yz = k.y > k.z ? k.yz : k.zy;
    index = frac(k) * 256.0;
    weight = floor(k) / 256.0;
    topClass = t_indices.Sample(s_pointWrap, float2(index.x * (1.0 / 16.0) + 0.5 / 16.0, 0.0)).x;
    weight.x += 0.001;
    weight.xy = weight.xy / (weight.x + weight.y);
}

// Fox's NFetchTerrainMaterial2, with the material uv shifted by `shift` (repeats; 0 = Fox). The gradients come from the
// unshifted uv, so the march does not change the mip choice.
void FetchMaterial(float2 uv, float2 shift, float4 index, float4 alpha, out float4 albedo, out float3 nrm, out float2 srm)
{
    float2 texcoord = uv * m_materials[2].xy;
    float2 ddxUv = ddx(texcoord);
    float2 ddyUv = ddy(texcoord);
    float2 base = frac(texcoord + shift);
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

#if defined(RELIEF_POM) || defined(GRASS_PLACE)
cbuffer cTerrainVsCopy : register(b13)
{
    float4 g_tvo[13];    // copy of the terrain VS cVSObject: row 10 = localParam[1] (map size in metres), 11 = offset
};
#endif

#ifdef GRASS_PLACE
// The ground's own grass layer follows the grass copies (grass_place.hlsli): straw where the grass is dry, darker damp
// ground near water. cGrassPlace b12, the ground field t13 / s12 (Fox's terrain PS leaves those free).
#define GRASS_PLACE_CB b12
#define GRASS_PLACE_FIELD_T t13
#define GRASS_PLACE_FIELD_S s12
#include "grass_place.hlsli"

// Share of the pixel's two blended layers whose class is `cls` (t8: layer -> G-buffer class; grass = 42 on both maps).
float LayerShare(float4 index, float4 weight, float cls)
{
    float c0 = round(t_indices.Sample(s_pointWrap, float2(index.x * (1.0 / 16.0) + 0.5 / 16.0, 0.0)).x * 255.0);
    float c1 = round(t_indices.Sample(s_pointWrap, float2(index.y * (1.0 / 16.0) + 0.5 / 16.0, 0.0)).x * 255.0);
    return (c0 == cls ? weight.x : 0.0) + (c1 == cls ? weight.y : 0.0);
}

float3 GroundFromPlace(float3 rgb, float2 mapUv, float4 index, float4 weight)
{
    if (gp0.x < 0.5)
    {
        return rgb;
    }
    float2 xz = mapUv * g_tvo[10].xz + g_tvo[11].xz;
    float4 f = GpField(xz);
    if (f.a > 0.02)
    {
        return rgb;   // under water: Fox's water covers it
    }
    float dry = GpDryness(GpMoisture(xz, f)) * LayerShare(index, weight, 42.0);
    float lum = dot(rgb, float3(0.299, 0.587, 0.114));
    rgb = lerp(rgb, saturate(lum * float3(1.30, 1.12, 0.80)), dry * gp5.x);
    return rgb * (1.0 - gp5.y * saturate((f.r - 0.5) * 2.0));
}
#endif

#ifdef RELIEF_POM
// Same layout as GroundReliefParams in mgsvcs_ground.h (and cRelief in ground_terrain_vs.hlsl): keep in step.
cbuffer cRelief : register(b11)
{
    float4 rl0;          // xyz camera eye (world), w live (geometry)
    float4 rl1;          // x full depth up to (m), y gone at (m), z finest edge (m), w edge per metre
    float4 rl2;          // x strength, y relief texels per period, z deepest carve (m), w debug
    float4 rl_afgh[4];   // gain per atlas layer, Afghanistan
    float4 rl_mafr[4];   // Africa
    float4 rl3;          // parallax: xy Fox's projectionParam.xy (clip xy -> view xy / z), zw 1 / viewport size
    float4 rl4;          // parallax: x live, y steps, z largest sideways travel (x the depth), w up/down balance (geometry)
    float4 rl5;          // road mask (geometry): xy window origin (m), z window size (m), w live
    float4 rl_lift[4];   // geometry: lift per layer (unused here)
    float4 rl6;          // geometry + parallax detail: x live
};
Texture2DArray<float> t_relief : register(t12);

float RGain(float layer, bool africa)
{
    uint l = (uint)layer;
    return africa ? rl_mafr[l >> 2][l & 3] : rl_afgh[l >> 2][l & 3];
}

// Depth of the carved surface below Fox's surface at a material uv (m, >= 0): the pixel's two layers blended as Fox
// blends their albedo.
float CarveDepth(float2 matUv, float2 layer, float2 w, float2 gain, float lod, float scale)
{
    float h0 = t_relief.SampleLevel(s_linearWrap, float3(matUv, layer.x), lod);
    float h1 = t_relief.SampleLevel(s_linearWrap, float3(matUv, layer.y), lod);
    return min(-(w.x * h0 * gain.x + w.y * h1 * gain.y) * scale, rl2.z);
}

// Parallax occlusion: march the view ray down through the carved surface (linear steps, then the crossing interpolated);
// returns the shift of the material uv in repeats. Fades out with distance like the geometry mode and at grazing angles,
// where a march has too little to work with.
float2 ParallaxShift(PsIn i, float4 index, float4 weight)
{
    if (rl4.x < 0.5)
    {
        return 0.0;
    }
    float2 ndc = float2(i.pos.x * rl3.z * 2.0 - 1.0, 1.0 - i.pos.y * rl3.w * 2.0);
    float3 ray = normalize(float3(ndc * rl3.xy, 1.0));       // view space, eye -> pixel (Fox's view looks down +z)
    float dist = i.pos.w / max(ray.z, 1e-3);                  // SV_Position.w = view z
    float fade = saturate((rl1.y - dist) / max(rl1.y - rl1.x, 0.01));
    float3 n = normalize(i.normal);
    float down = -dot(ray, n);                                // how steeply the ray enters the ground
    if (fade <= 0.0 || down <= 0.02)
    {
        return 0.0;
    }
    float3 tu = normalize(i.tangentX);
    float3 tv = -normalize(i.tangentZ);                       // TEXCOORD6 is the negated v tangent
    float repeat = g_tvo[10].x / max(m_materials[2].x, 1.0); // metres per texture repeat
    float texel = repeat / max(rl2.y, 1.0);                   // metres per relief texel
    // sideways travel per metre of depth, in repeats, capped so grazing rays do not smear the texture
    float2 side = float2(dot(ray, tu), dot(ray, tv)) / down;
    float sl = length(side);
    side *= min(sl, rl4.z) / max(sl, 1e-4) / repeat;
    float scale = texel * rl2.x * fade * saturate(down * 4.0);
    bool africa = round(t_indices.Load(int3(0, 0, 0)).r * 255.0) == 21.0;
    float2 layer = min(round(index.xy), 15.0);
    float2 gain = float2(RGain(layer.x, africa), RGain(layer.y, africa));
    float2 uv0 = i.uv.xy * m_materials[2].xy;
    float2 du = ddx(uv0) * rl2.y, dv = ddy(uv0) * rl2.y;
    float lod = max(0.0, 0.5 * log2(max(dot(du, du), dot(dv, dv))));
    float maxDepth = rl2.z * fade;
    int steps = (int)clamp(rl4.y * (1.0 - 0.5 * down), 4.0, 64.0);
    float stepDepth = maxDepth / steps;
    float prevRay = 0.0, prevGround = CarveDepth(uv0, layer, weight.xy, gain, lod, scale);
    float hit = maxDepth;
    [loop]
    for (int k = 1; k <= steps; ++k)
    {
        float rayDepth = k * stepDepth;
        float ground = CarveDepth(uv0 + side * rayDepth, layer, weight.xy, gain, lod, scale);
        if (rayDepth >= ground)
        {
            // the crossing between the previous step and this one
            float a = prevGround - prevRay, b = rayDepth - ground;
            hit = prevRay + stepDepth * saturate(a / max(a + b, 1e-6));
            break;
        }
        prevRay = rayDepth;
        prevGround = ground;
    }
    return side * hit;
}
#endif

#ifdef RELIEF_POM_DETAIL
// Geometry + parallax detail (amendment 4; human 2026-10-21: the tessellated pebbles looked random next to parallax).
// The domain shader samples the relief at lod = log2(spacing / texel), clamped 0..4, with spacing = max(finest edge,
// distance x edge per metre): the triangles stand at the heights blurred to their own size. Here the march follows
// only what that blur dropped, the depth at the pixel's own lod minus the depth at the geometry's lod. Stored heights
// are <= 0 (CarveDepth >= 0), so the detail rises above the triangles by at most the blurred depth: the ray starts that
// far above them; the crossing is then refined by halving.
#define DETAIL_REFINE 4          // halvings of the crossing step
#define DETAIL_MARGIN 1.25       // the start above the triangles, x the blurred depth (it varies along the ray)
#define DETAIL_LOD_GAP 0.25      // no march when the triangles are within this many mips of the pixel's own detail

float ResidualDepth(float2 uv, float2 layer, float2 w, float2 gain, float lodPix, float lodGeo, float scale)
{
    return CarveDepth(uv, layer, w, gain, lodPix, scale) - CarveDepth(uv, layer, w, gain, lodGeo, scale);
}

float2 DetailShift(PsIn i, float4 index, float4 weight)
{
    if (rl6.x < 0.5)
    {
        return 0.0;
    }
    float2 ndc = float2(i.pos.x * rl3.z * 2.0 - 1.0, 1.0 - i.pos.y * rl3.w * 2.0);
    float3 ray = normalize(float3(ndc * rl3.xy, 1.0));
    float dist = i.pos.w / max(ray.z, 1e-3);
    float fade = saturate((rl1.y - dist) / max(rl1.y - rl1.x, 0.01));
    float3 n = normalize(i.normal);
    float down = -dot(ray, n);
    if (fade <= 0.0 || down <= 0.02)
    {
        return 0.0;
    }
    float3 tu = normalize(i.tangentX);
    float3 tv = -normalize(i.tangentZ);
    float repeat = g_tvo[10].x / max(m_materials[2].x, 1.0);
    float texel = repeat / max(rl2.y, 1.0);
    float2 uv0 = i.uv.xy * m_materials[2].xy;
    float2 du = ddx(uv0) * rl2.y, dv = ddy(uv0) * rl2.y;
    float lodPix = max(0.0, 0.5 * log2(max(dot(du, du), dot(dv, dv))));
    float lodGeo = clamp(log2(max(rl1.z, dist * rl1.w) / texel), 0.0, 4.0);
    if (lodGeo - lodPix < DETAIL_LOD_GAP)
    {
        return 0.0;
    }
    float2 side = float2(dot(ray, tu), dot(ray, tv)) / down;
    float sl = length(side);
    side *= min(sl, rl4.z) / max(sl, 1e-4) / repeat;
    float scale = texel * rl2.x * fade * saturate(down * 4.0);
    bool africa = round(t_indices.Load(int3(0, 0, 0)).r * 255.0) == 21.0;
    float2 layer = min(round(index.xy), 15.0);
    float2 gain = float2(RGain(layer.x, africa), RGain(layer.y, africa));
    float blurred = CarveDepth(uv0, layer, weight.xy, gain, lodGeo, scale);
    float top = min(blurred * DETAIL_MARGIN, rl2.z);                         // above the triangles (m)
    float bottom = min(rl2.z * fade, 2.0 * blurred + 2.0 * scale);          // below them (m)
    if (top + bottom < 1e-4)
    {
        return 0.0;
    }
    int steps = (int)clamp(rl4.y * (1.0 - 0.5 * down), 4.0, 64.0);
    float t0 = -top, dt = (top + bottom) / steps;
    float prevT = t0;
    float hitT = bottom;
    [loop]
    for (int k = 1; k <= steps; ++k)
    {
        float t = t0 + k * dt;
        if (t >= ResidualDepth(uv0 + side * t, layer, weight.xy, gain, lodPix, lodGeo, scale))
        {
            float lo = prevT, hi = t;
            [unroll]
            for (int j = 0; j < DETAIL_REFINE; ++j)
            {
                float mid = 0.5 * (lo + hi);
                if (mid >= ResidualDepth(uv0 + side * mid, layer, weight.xy, gain, lodPix, lodGeo, scale)) hi = mid;
                else lo = mid;
            }
            hitT = 0.5 * (lo + hi);
            break;
        }
        prevT = t;
    }
    return side * hitT;
}
#endif

PsOut ps_main(PsIn i)
{
    float4 index, weight;
    float topClass;
    SelectMaterials(i.uv.xy, i.uv.zw, index, weight, topClass);
    float2 shift = 0.0;
#if defined(RELIEF_POM_DETAIL)
    shift = DetailShift(i, index, weight);
#elif defined(RELIEF_POM)
    shift = ParallaxShift(i, index, weight);
#endif
    float4 albedo;
    float3 nrm;
    float2 srm;
    FetchMaterial(i.uv.xy, shift, index, weight, albedo, nrm, srm);
#ifdef TERRAIN_FAR
    // Fox's NWorldTextureBlend (USE_NEWWORLDTERRAIN): the map's unique world texture takes over with distance
    float4 world = t_world.Sample(s_anisoClamp, fmod(i.uv.xy, m_localParam[1].ww) * m_localParam[2].ww);
    albedo = lerp(albedo, world, i.lod);
    nrm = lerp(nrm, float3(0.0, 0.0, 1.0), i.lod);
#endif
#ifdef GRASS_PLACE
    albedo.xyz = GroundFromPlace(albedo.xyz, i.uv.xy, index, weight);
#endif
    float3 n = normalize(normalize(i.tangentX) * nrm.x + normalize(i.tangentZ) * nrm.y + normalize(i.normal) * nrm.z);
    PsOut o;
    o.c0 = float4(albedo.xyz, 1.0);
    o.c1 = float4(n * 0.5 + 0.5, 0.0);
    o.c1.z = sqrt(n.z * 0.5 + 0.5);
    o.c2 = float4(srm.yx, topClass, 0.0);
    return o;
}
