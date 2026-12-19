// GAME_BUILD: 1.0.15.4
// Terrain blending (ADR-0072): where a still object meets the ground, its foot takes the ground's own material.
// One full-screen pass over Fox's finished, unlit G-buffer (at the camera-velocity draw, where the footprints edit it),
// drawing into Fox's three G-buffer targets from copies of them. Per pixel (FINDINGS "Terrain blending B0", "B1"):
//   - kept as it is (discard: bit for bit Fox's): nothing drawn, terrain (marked in our terrain mask: each of Fox's
//     terrain colour draws is drawn once more with ps_terrain_mask, depth EQUAL, so only the terrain that is visible
//     is marked; roads and decals on it stay), moving (stencil bit 0, Fox's velocity mark: characters, vehicles, grass
//     in the wind), grass and bushes (G-buffer class tb_s1.z), weight ~0
//   - h = height above Fox's heightmap at the pixel's world xz (river_terrain.hlsli's lookup), the band tb_s0.x scaled on
//     up-facing surfaces (sand lies on ledges), a ragged edge from world-space noise, a distance fade
//   - only on things that stand up out of the ground: the screen points tb_s2.x and 2 x tb_s2.x metres straight above the
//     pixel must still show a model at about that depth (a cliff, a boulder); where they show the ground the pixel is a
//     flat stone lying in it, which a full blend would dissolve (B1 images), and it keeps tb_s2.y of the weight
//   - only rocks and cliffs (G-buffer class tb_s3.x / tb_s3.y; human 2026-10-28: "the goal is mostly to blend
//     rocks/cliffs with terrain")
//   - the ground's material: which layers from the map at that xz (terrain_material.hlsli), the textures projected on
//     the rock's face: from above where it faces up, from the side on steep faces (read from above, one row of the ground
//     smeared up a cliff face: the "stretched textures" of the first test), both in between; mips from the pixel's size
//   - the normal: the ground's (heightmap slope) at the very foot, turning back to the rock's own up the band (the sand
//     fillet that hides the crease), with the ground's normal-map detail on top in the projection's frame; albedo and
//     roughness / specular blended; the class switches to the ground's past half (footprints and lighting treat it as ground)
// Two styles (tb_s4.x; amendment 6, human 2026-10-28 after the second test: "It should only affect the bottom of each
// model"):
//   0 FOOT DUST (default): only where the visible ground lies straight below within the band (FootDistance: screen probes
//     straight down; a ledge, the middle of a face, a block on a block, rock inside the heightmap are left alone). The
//     rock keeps its own texture and lighting and is tinted toward the ground's average colour (dust), its own light and
//     dark pattern kept; the ground's own texture and normal only in the last tb_s4.y metres at the contact.
//   1 TEXTURE (amendments 2-4, kept for A/B): the ground's textures projected on the rock over the whole band (h above
//     the heightmap), the normal turned toward the ground's.
// The camera is Fox's own cPSScene at that draw (b2, left bound). tb_s1.w debug: 1 = weight as grey in the albedo, 2 = the
// ground's material on every drawn pixel, terrain included (tests/emu/terrain_blend_emu.cpp compares that with Fox's),
// 3 = the terrain mask in red over everything else (in game: does the mask cover all the ground), 4 = terrain over's
// heights (the emulator's HEIGHTS / FOOT checks).

#include "terrain_material.hlsli"

cbuffer cPSScene : register(b2)
{
    float4 g_scene[30];   // Fox's: rows 4..7 projection, 16..18 camera -> world (eye in .w), 21 depth parameters
};
cbuffer cTerrainBlend : register(b12)
{
    float4 tb_vp;   // viewport w, h, 1 / w, 1 / h
    float4 tb_s0;   // x band height (m), y strength, z edge noise (m), w band scale on up-facing surfaces
    float4 tb_s1;   // x fade start (m), y fade end (m), z grass class (0..255), w debug
    float4 tb_s2;   // x height of the first "stands up" probe (m), y weight kept on flat things, z depth tolerance (m)
    float4 tb_s3;   // xy the G-buffer classes blended (rocks and cliffs: 19; -1 = none), z fillet power, w 1 = textures
                    // from above only (the first test's projection, for comparison)
    float4 tb_s4;   // x style (0 foot dust, 1 texture, 2 terrain over), y contact height (m: the ground's own texture and
                    // normal), z dust colour blur (x the pixel's footprint), w unused
    float4 tb_s5;   // terrain over: x the farthest the ground may lie behind the object's surface (m), yzw unused
};
cbuffer cTerrainVsScene : register(b3)
{
    float4 tv[30];   // terrain over: Fox's terrain VS cVSScene (b2 there): rows 4..7 projection, 8..10 world -> view,
                     // 20 eye, 21 depth parameters (view z = z / (depth - w)), 22 viewport size
};
cbuffer cTerrainObj : register(b6)
{
    float4 tb_obj[13];   // copy of Fox's terrain VS cVSObject: row 10 = map size / height scale, 11 = offset
};
cbuffer cTerrainMat : register(b7)
{
    float4 tb_mat[8];    // copy of Fox's terrain VS cVSMaterial: rows 0, 1 = the height atlas's tile geometry
};
Texture2D<float> t_heightAtlas : register(t5);   // Fox's samplerHeightMapTexture (R16_UNORM)
Texture2D<float4> t_gb0 : register(t10);         // copies of Fox's G-buffer targets
Texture2D<float4> t_gb1 : register(t11);
Texture2D<float4> t_gb2 : register(t12);
Texture2D<float> t_depth : register(t14);        // Fox's depth (R32_FLOAT_X8X24_TYPELESS view)
Texture2D<uint2> t_stencil : register(t15);      // its stencil (X32_TYPELESS_G8X24_UINT view)
Texture2D<float4> t_terrainMask : register(t16); // ours (A8_UNORM): alpha 1 where Fox's terrain colour pass drew

struct TbOut
{
    float4 c0 : SV_Target0;
    float4 c1 : SV_Target1;
    float4 c2 : SV_Target2;
};

float4 vs_fullscreen(uint i : SV_VertexID) : SV_Position
{
    float2 p = float2((i << 1) & 2, i & 2);
    return float4(p * float2(2.0, -2.0) + float2(-1.0, 1.0), 0.0, 1.0);
}

// The terrain mask: drawn after each of Fox's terrain colour draws with everything of that draw (its vertex stages,
// depth EQUAL) but this pixel shader and our mask as the only target. The inputs are Fox's terrain pixel shader's, in
// its order (ground_terrain_ps.hlsl PsIn), so it links with Fox's vertex shader and with the ground relief's stages.
struct MaskIn
{
    float4 uv : TEXCOORD0;
    float lod : TEXCOORD1;
    float3 physical : TEXCOORD2;
    float3 tangentX : TEXCOORD5;
    float3 tangentZ : TEXCOORD6;
    float3 normal : TEXCOORD7;
};

float4 ps_terrain_mask(MaskIn i) : SV_Target0
{
    return float4(1.0, 1.0, 1.0, 1.0);
}

// ---- Style 2, TERRAIN OVER (amendment 7, the method of ENB / Community Shaders' terrain blending in Skyrim; human
// 2026-10-28: "Do it Skyrim's way"). Drawn in Fox's G-buffer pass right after each of its terrain colour draws, with
// everything of that draw (its vertex stages, textures, constants) and Fox's depth read-only, test LESS: the terrain only
// where it lies BEHIND something already drawn. Where that something is a rock or cliff (class from a copy of target 2
// taken at the start of the terrain list) and stands just above the ground, the real ground (Fox's own material on its
// own geometry and mapping) is blended over it, fading with the height of the rock's surface above the ground STRAIGHT
// UNDER it (Fox's heightmap, as the texture style: 0 exactly on the line where rock and ground meet; amendment 8, human
// 2026-10-28 after the first test: "it should happen on the exact line where objects and ground connect, and be blurred
// in a smooth gradient" - measured against the ground behind on the ray, a hill rising behind a rock or the ground beyond
// a cliff's top edge counted as its foot: patches far up slanted faces and on cliff tops), and fading out as the ground
// behind lies farther than half of tb_s5.x (no hard edge where it runs out). Into the three targets as Fox's ground
// decals blend (source alpha; colour, normal, roughness / specular; the class stays). Needs PS t5 / b6 / b7 = the draw's
// own VS t1 / b5 / b4 (the heightmap; the plugin binds them). Debug 4: every pixel the pass reaches gets the ground's
// height error at the fragment (red, 0.5 + 5 x m) and the rock's height (green, 0.5 + 0.25 x m), target 1 = (1, 0, 1).
struct OverIn
{
    float4 uv : TEXCOORD0;
    float lod : TEXCOORD1;
    float3 physical : TEXCOORD2;
    float3 tangentX : TEXCOORD5;
    float3 tangentZ : TEXCOORD6;
    float3 normal : TEXCOORD7;
    float4 pos : SV_Position;
};

float3 OverView(float2 px, float depth)
{
    const float vz = tv[21].z / (depth - tv[21].w);
    const float2 ndc = float2(px.x / tv[22].x * 2.0 - 1.0, 1.0 - px.y / tv[22].y * 2.0);
    return float3((ndc.x - tv[4].z - tv[4].w / vz) * vz / tv[4].x, (ndc.y - tv[5].z - tv[5].w / vz) * vz / tv[5].y, vz);
}

// Does the rock stand up (the flat-stone test of the other styles, here on Fox's depth and the class copy): the screen
// points tb_s2.x and 2 x tb_s2.x metres above still show a rock no farther than tb_s2.z behind.
float OverStandsUp(float3 v)
{
    const float3 up = float3(tv[8].y, tv[9].y, tv[10].y);
    float t = 0.0;
    [unroll]
    for (int k = 1; k <= 2; ++k)
    {
        const float3 q = v + up * (tb_s2.x * k);
        const float2 ndc = float2((tv[4].x * q.x + tv[4].z * q.z + tv[4].w) / q.z, (tv[5].y * q.y + tv[5].z * q.z + tv[5].w) / q.z);
        const float2 spx = float2((ndc.x * 0.5 + 0.5) * tv[22].x, (0.5 - ndc.y * 0.5) * tv[22].y);
        if (q.z <= 0.0 || any(spx < 0.0) || any(spx >= tv[22].xy))
        {
            t += 0.5;
            continue;
        }
        const int3 sp = int3(spx, 0);
        const float ds = t_depth.Load(sp);
        const float c = round(t_gb2.Load(sp).z * 255.0);
        if (ds > 0.0 && (c == tb_s3.x || c == tb_s3.y) && tv[21].z / (ds - tv[21].w) < q.z + tb_s2.z)
        {
            t += 0.5;
        }
    }
    return t;
}

float OverNoise(float2 xz);
float TerrainHeight(float2 xz);

// view -> world on the draw's own camera (rows 8..10 world -> view, eye in row 20)
float3 OverWorld(float3 v)
{
    return float3(dot(float3(tv[8].x, tv[9].x, tv[10].x), v), dot(float3(tv[8].y, tv[9].y, tv[10].y), v),
        dot(float3(tv[8].z, tv[9].z, tv[10].z), v)) + tv[20].xyz;
}

TbOut ps_terrain_over(OverIn i)
{
    const float2 dUx = ddx(i.uv.xy), dUy = ddy(i.uv.xy);   // before any discard (the material's mips)
    const int3 px = int3(i.pos.xy, 0);
    const float dObj = t_depth.Load(px);
    const float cls = round(t_gb2.Load(px).z * 255.0);
    if (dObj <= 0.0 || (cls != tb_s3.x && cls != tb_s3.y))
    {
        discard;   // only over rocks and cliffs
    }
    const float3 vT = OverView(i.pos.xy, i.pos.z);   // this ground fragment
    const float3 vO = OverView(i.pos.xy, dObj);      // the rock's surface in front of it
    const float gap = length(vO - vT);
    if (gap > tb_s5.x)
    {
        discard;   // the ground lies too far behind (a hill behind a rock): nothing of it to show
    }
    const float3 wO = OverWorld(vO);
    const float h = wO.y - TerrainHeight(wO.xz);     // the rock's surface above the ground straight under it
    if (tb_s1.w > 3.5)
    {
        const float3 wT = OverWorld(vT);
        TbOut d;
        d.c0 = float4(saturate(0.5 + (wT.y - TerrainHeight(wT.xz)) * 5.0), saturate(0.5 + h * 0.25), 0.0, 1.0);
        d.c1 = float4(1.0, 0.0, 1.0, 1.0);
        d.c2 = float4(0.0, 0.0, 0.0, 1.0);
        return d;
    }
    if (h < -0.3)
    {
        discard;   // well under the ground and still seen (a hole in it): no foot
    }
    const float fade = (1.0 - saturate((vO.z - tb_s1.x) / max(tb_s1.y - tb_s1.x, 0.001))) *
        (1.0 - smoothstep(0.5 * tb_s5.x, tb_s5.x, gap));
    float a = tb_s0.y * (1.0 - smoothstep(0.0, tb_s0.x, h + OverNoise(wO.xz) * tb_s0.z)) * fade;
    if (a > 0.002)
    {
        a *= lerp(tb_s2.y, 1.0, OverStandsUp(vO));
    }
    if (a <= 0.002)
    {
        discard;
    }
    float4 index, weight;
    float topClass;
    SelectMaterials(i.uv.xy, i.uv.zw, index, weight, topClass);
    float4 albedo;
    float3 nrm;
    float2 srm;
    FetchMaterialGrad(i.uv.xy, dUx, dUy, index, weight, albedo, nrm, srm);
    const float3 n = normalize(normalize(i.tangentX) * nrm.x + normalize(i.tangentZ) * nrm.y + normalize(i.normal) * nrm.z);
    TbOut o;
    o.c0 = tb_s1.w > 0.5 && tb_s1.w < 1.5 ? float4(a, a, a, 1.0) : float4(albedo.rgb, a);
    o.c1 = float4(n.xy * 0.5 + 0.5, sqrt(n.z * 0.5 + 0.5), a);
    o.c2 = float4(srm.yx, topClass, a);
    return o;
}

// Fox's terrain height at world xz (river_terrain.hlsli, Fox's NewTerrain_Depth_vs lookup), on this pass's registers.
float TerrainHeight(float2 xz)
{
    float2 p = (xz - float2(tb_obj[11].x, tb_obj[11].z)) / float2(tb_obj[10].x, tb_obj[10].z);
    p = min(p, 0.999756);
    uint2 size;
    t_tileMap.GetDimensions(size.x, size.y);
    int2 tc = clamp(int2(floor(p * float2(size))), int2(0, 0), int2(size) - 1);
    float3 tile = floor(t_tileMap.Load(int3(tc, 0)).rgb * 255.4);
    float2 a = frac(p * tb_mat[0].xy * exp2(-tile.z)) + tile.xy;
    a = a * tb_mat[0].zw + tb_mat[1].xy;
    return t_heightAtlas.SampleLevel(s_linearWrap, a, 0) * tb_obj[10].y + tb_obj[11].y;
}

float ViewZ(float depth)
{
    return g_scene[21].z / (depth - g_scene[21].w);
}

float3 ViewPos(float2 px, float depth)
{
    const float vz = ViewZ(depth);
    const float2 ndc = float2(px.x * tb_vp.z * 2.0 - 1.0, 1.0 - px.y * tb_vp.w * 2.0);
    return float3((ndc.x - g_scene[4].z - g_scene[4].w / vz) * vz / g_scene[4].x,
        (ndc.y - g_scene[5].z - g_scene[5].w / vz) * vz / g_scene[5].y, vz);
}

float3 ToWorld(float3 v)
{
    return float3(dot(g_scene[16].xyz, v), dot(g_scene[17].xyz, v), dot(g_scene[18].xyz, v));
}

float3 ToView(float3 w)
{
    return g_scene[16].xyz * w.x + g_scene[17].xyz * w.y + g_scene[18].xyz * w.z;
}

bool IsTerrain(int3 px)
{
    return t_terrainMask.Load(px).a > 0.5;
}

// 0..1: how much of the thing at view position v stands tb_s2.x and 2 x tb_s2.x metres above it. Each probe projects the
// point straight above into the screen and counts when a still, non-grass model is there no farther than tb_s2.z behind
// the point (the same face going up, or the rock's own bulk); ground or sky there = the thing is lower than the probe.
// Off screen counts as standing (the frame cut it).
float StandsUp(float3 v)
{
    float t = 0.0;
    [unroll]
    for (int k = 1; k <= 2; ++k)
    {
        const float3 q = v + ToView(float3(0.0, tb_s2.x * k, 0.0));
        const float2 ndc = float2((g_scene[4].x * q.x + g_scene[4].z * q.z + g_scene[4].w) / q.z,
            (g_scene[5].y * q.y + g_scene[5].z * q.z + g_scene[5].w) / q.z);
        const float2 spx = float2((ndc.x * 0.5 + 0.5) * tb_vp.x, (0.5 - ndc.y * 0.5) * tb_vp.y);
        if (q.z <= 0.0 || any(spx < 0.0) || any(spx >= tb_vp.xy))
        {
            t += 0.5;
            continue;
        }
        const int3 sp = int3(spx, 0);
        const float ds = t_depth.Load(sp);
        if (ds <= 0.0 || IsTerrain(sp) || (t_stencil.Load(sp).y & 1u) != 0u || round(t_gb2.Load(sp).z * 255.0) == tb_s1.z)
        {
            continue;
        }
        if (ViewZ(ds) < q.z + tb_s2.z)
        {
            t += 0.5;
        }
    }
    return t;
}

// Metres straight down from the point at view position v to the visible ground below it: the first of 8 steps whose
// projected point shows the terrain (our mask) no farther than tb_s2.z behind it (the ground there, or nearer and hiding
// the point under it); where grass stands in front of the point (the ground hidden), the heightmap decides (the step has
// reached h, the pixel's height above it). -1 when no ground is found within maxD: not the foot of anything (a ledge,
// the middle of a face, a block standing on a block, rock where the heightmap runs inside it: the probe sees rock there).
float FootDistance(float3 v, float maxD, float h)
{
    [loop]
    for (int k = 1; k <= 8; ++k)
    {
        const float d = maxD * k / 8.0;
        const float3 q = v + ToView(float3(0.0, -d, 0.0));
        if (q.z <= 0.0)
        {
            return -1.0;
        }
        const float2 ndc = float2((g_scene[4].x * q.x + g_scene[4].z * q.z + g_scene[4].w) / q.z,
            (g_scene[5].y * q.y + g_scene[5].z * q.z + g_scene[5].w) / q.z);
        const float2 spx = float2((ndc.x * 0.5 + 0.5) * tb_vp.x, (0.5 - ndc.y * 0.5) * tb_vp.y);
        if (any(spx < 0.0) || any(spx >= tb_vp.xy))
        {
            return -1.0;
        }
        const int3 sp = int3(spx, 0);
        const float zs = ViewZ(t_depth.Load(sp));
        if (IsTerrain(sp))
        {
            if (zs <= q.z + tb_s2.z)
            {
                return d - maxD / 16.0;   // the middle of the step
            }
        }
        else if (zs < q.z && round(t_gb2.Load(sp).z * 255.0) == tb_s1.z && d >= h - 0.05)
        {
            return max(h, 0.0);   // grass in front: the heightmap's ground is within this step
        }
    }
    return -1.0;
}

float Lum(float3 c)
{
    return dot(c, float3(0.3, 0.59, 0.11));
}

// The rock's mean brightness round the pixel (itself and the rock pixels 6 px away on four sides): the dust keeps the
// rock's own light and dark pattern relative to it.
float RockLumMean(int3 px, float lum0)
{
    float s = lum0, n = 1.0;
    const int2 o[4] = { int2(6, 0), int2(-6, 0), int2(0, 6), int2(0, -6) };
    [unroll]
    for (int k = 0; k < 4; ++k)
    {
        const int3 q = int3(px.xy + o[k], 0);
        const float c = round(t_gb2.Load(q).z * 255.0);
        if (c == tb_s3.x || c == tb_s3.y)
        {
            s += Lum(t_gb0.Load(q).rgb);
            n += 1.0;
        }
    }
    return s / n;
}

float Hash(float2 p)
{
    float3 p3 = frac(p.xyx * 0.1031);
    p3 += dot(p3, p3.yzx + 33.33);
    return frac((p3.x + p3.y) * p3.z);
}

float ValueNoise(float2 p)
{
    float2 i = floor(p), f = frac(p);
    f = f * f * (3.0 - 2.0 * f);
    return lerp(lerp(Hash(i), Hash(i + float2(1.0, 0.0)), f.x), lerp(Hash(i + float2(0.0, 1.0)), Hash(i + 1.0), f.x), f.y);
}

// -1..1, features of ~0.8 m and ~0.25 m along the ground
float EdgeNoise(float2 xz)
{
    return (ValueNoise(xz * 1.3) * 0.65 + ValueNoise(xz * 4.1 + 17.0) * 0.35) * 2.0 - 1.0;
}

float OverNoise(float2 xz)
{
    return EdgeNoise(xz);
}

TbOut ps_blend(float4 pos : SV_Position)
{
    const int3 px = int3(pos.xy, 0);
    const bool everywhere = tb_s1.w > 1.5;
    const float depth = t_depth.Load(px);
    if (depth <= 0.0 || (!everywhere && IsTerrain(px)))
    {
        discard;   // sky, or the terrain itself
    }
    if (!everywhere && (t_stencil.Load(px).y & 1u) != 0u)
    {
        discard;   // moving
    }
    const float4 g0 = t_gb0.Load(px), g1 = t_gb1.Load(px), g2 = t_gb2.Load(px);
    const float cls = round(g2.z * 255.0);
    if (tb_s1.w > 2.5)
    {
        // debug 3: the terrain mask in red, everything blended-candidate (rocks and cliffs) in blue
        TbOut d;
        d.c0 = float4(IsTerrain(px) ? float3(1.0, 0.0, 0.0) : ((cls == tb_s3.x || cls == tb_s3.y) ? float3(0.0, 0.2, 1.0) : g0.rgb), g0.a);
        d.c1 = g1;
        d.c2 = g2;
        return d;
    }
    if (!everywhere && (cls == tb_s1.z || (cls != tb_s3.x && cls != tb_s3.y)))
    {
        discard;   // grass and bushes stand on the ground everywhere; only rocks and cliffs
    }
    const float3 v = ViewPos(pos.xy, depth);
    const float3 wp = ToWorld(v) + float3(g_scene[16].w, g_scene[17].w, g_scene[18].w);
    const float h = wp.y - TerrainHeight(wp.xz);
    float3 nm = normalize(float3(g1.xy * 2.0 - 1.0, g1.z * g1.z * 2.0 - 1.0));   // Fox's view-space normal
    const float band = tb_s0.x * lerp(1.0, tb_s0.w, saturate(ToWorld(nm).y));
    const float fade = 1.0 - saturate((v.z - tb_s1.x) / max(tb_s1.y - tb_s1.x, 0.001));
    const float2 sc = float2(tb_obj[10].x, tb_obj[10].z);
    const float2 p = (wp.xz - float2(tb_obj[11].x, tb_obj[11].z)) / sc;
    const float pixelM = v.z * 2.0 * tb_vp.w / abs(g_scene[5].y);
    if (!everywhere && tb_s4.x < 0.5)
    {
        // FOOT DUST: how far down the visible ground is, the dust band and the contact on it
        const float foot = FootDistance(v, tb_s0.x + tb_s0.z, h);
        if (foot < 0.0)
        {
            discard;
        }
        const float nz = EdgeNoise(wp.xz) * tb_s0.z;
        const float su = lerp(tb_s2.y, 1.0, StandsUp(v));
        const float wd = tb_s0.y * (1.0 - smoothstep(0.0, tb_s0.x, foot + nz)) * fade * su;
        const float wc = tb_s0.y * (1.0 - smoothstep(0.0, tb_s4.y, foot + nz * 0.5)) * fade * su;
        if (wd <= 0.002)
        {
            discard;
        }
        float4 index, weight;
        float topClass;
        SelectMaterials(p, p, index, weight, topClass);
        // the dust: the ground's colour blurred (its mips tb_s4.z times coarser), from above
        float4 dust, ground;
        float3 dDust, dGround;
        float2 sDust, sGround;
        FetchMaterialGrad(p, float2(pixelM * tb_s4.z / sc.x, 0.0), float2(0.0, pixelM * tb_s4.z / sc.y), index, weight, dust,
            dDust, sDust);
        // the contact: the ground's own texture and normal (Fox's frame on the heightmap's slope)
        FetchMaterialGrad(p, float2(pixelM / sc.x, 0.0), float2(0.0, pixelM / sc.y), index, weight, ground, dGround, sGround);
        const float e = 2.0;
        const float hx = TerrainHeight(wp.xz + float2(e, 0.0)) - TerrainHeight(wp.xz - float2(e, 0.0));
        const float hz = TerrainHeight(wp.xz + float2(0.0, e)) - TerrainHeight(wp.xz - float2(0.0, e));
        const float3 tx = normalize(float3(2.0 * e, hx, 0.0));
        const float3 tz = normalize(-float3(0.0, hz, 2.0 * e));
        const float3 tn = normalize(cross(tx, tz));
        const float3 ng = ToView(normalize(tx * dGround.x + tz * dGround.y + tn * dGround.z));
        const float lum0 = Lum(g0.rgb);
        const float ratio = clamp(lum0 / max(RockLumMean(px, lum0), 0.02), 0.4, 1.6);
        float3 alb = lerp(g0.rgb, dust.rgb * ratio, wd);
        alb = lerp(alb, ground.rgb, wc);
        TbOut o;
        o.c0 = float4(tb_s1.w > 0.5 ? float3(wd, wd, wd) : alb, g0.a);
        const float3 n = normalize(lerp(nm, ng, wc));
        o.c1 = float4(n.xy * 0.5 + 0.5, sqrt(saturate(n.z * 0.5 + 0.5)), g1.w);
        o.c2 = float4(lerp(g2.xy, sGround.yx, max(wd * 0.5, wc)), wc > 0.5 ? topClass : g2.z, g2.w);
        return o;
    }
    // TEXTURE (amendments 2-4)
    float w = tb_s0.y * (1.0 - smoothstep(0.0, band, h + EdgeNoise(wp.xz) * tb_s0.z)) * fade;
    if (w > 0.002 && !everywhere)
    {
        w *= lerp(tb_s2.y, 1.0, StandsUp(v));
    }
    if (everywhere)
    {
        w = 1.0;
    }
    if (w <= 0.002)
    {
        discard;
    }
    // which of the ground's layers: from the map at this xz
    float4 index, weight;
    float topClass;
    SelectMaterials(p, p, index, weight, topClass);
    // the ground's frame at this xz (Fox's TerrainFrame: +u along +x, the second axis along -z, the normal their cross)
    const float e = 2.0;   // one height texel either side, as Fox's frame
    const float hx = TerrainHeight(wp.xz + float2(e, 0.0)) - TerrainHeight(wp.xz - float2(e, 0.0));
    const float hz = TerrainHeight(wp.xz + float2(0.0, e)) - TerrainHeight(wp.xz - float2(0.0, e));
    const float3 groundN = normalize(cross(float3(2.0 * e, hx, 0.0), -float3(0.0, hz, 2.0 * e)));   // world, up
    // the textures projected on the rock: from above (map uv, as Fox's terrain) where it faces up, from the side on steep
    // faces (the face's own horizontal axis and -y, same metres per uv), both in between. Mips from a pixel's size.
    const float3 rockN = ToWorld(nm);
    const float3 an = abs(rockN);
    const float wTop = tb_s3.w > 0.5 ? 1.0 : saturate((an.y - 0.35) / 0.4);
    const bool sideX = an.x > an.z;
    float4 albedo = 0.0;
    float3 dTop = float3(0.0, 0.0, 1.0), dSide = float3(0.0, 0.0, 1.0);
    float2 srm = 0.0;
    if (wTop > 0.001)
    {
        float4 a;
        float3 d;
        float2 s;
        FetchMaterialGrad(p, float2(pixelM / sc.x, 0.0), float2(0.0, pixelM / sc.y), index, weight, a, d, s);
        albedo += a * wTop;
        srm += s * wTop;
        dTop = d;
    }
    if (wTop < 0.999)
    {
        const float m = sideX ? sc.y : sc.x;
        const float2 ps = float2((sideX ? wp.z - tb_obj[11].z : wp.x - tb_obj[11].x) / m, -wp.y / m);
        float4 a;
        float3 d;
        float2 s;
        FetchMaterialGrad(ps, float2(pixelM / m, 0.0), float2(0.0, pixelM / m), index, weight, a, d, s);
        albedo += a * (1.0 - wTop);
        srm += s * (1.0 - wTop);
        dSide = d;
    }
    // the normal: the ground's at the very foot turning back to the rock's own up the band (a sand fillet), with the
    // ground's normal-map detail on it in each projection's frame (Fox's: +u, -v; top: +x, -z; side: the face's axis, +y
    // since the side's v runs down the face)
    const float fil = pow(saturate(w), tb_s3.z);
    const float3 base = normalize(lerp(rockN, groundN, fil));
    const float3 tTop = normalize(float3(1.0, 0.0, 0.0) - base * base.x);
    const float3 bTop = normalize(float3(0.0, 0.0, -1.0) + base * base.z);
    const float3 ax = sideX ? float3(0.0, 0.0, 1.0) : float3(1.0, 0.0, 0.0);
    const float3 tSide = normalize(ax - base * dot(ax, base));
    const float3 bSide = normalize(float3(0.0, 1.0, 0.0) - base * base.y);
    const float3 nTop = tTop * dTop.x + bTop * dTop.y + base * dTop.z;
    const float3 nSide = tSide * dSide.x + bSide * dSide.y + base * dSide.z;
    const float3 ng = ToView(normalize(nTop * wTop + nSide * (1.0 - wTop)));
    TbOut o;
    o.c0 = float4(lerp(g0.rgb, albedo.rgb, w), g0.a);
    const float3 n = normalize(lerp(nm, ng, w));
    o.c1 = float4(n.xy * 0.5 + 0.5, sqrt(saturate(n.z * 0.5 + 0.5)), g1.w);
    o.c2 = float4(lerp(g2.xy, srm.yx, w), w > 0.5 ? topClass : g2.z, g2.w);
    if (tb_s1.w > 0.5 && tb_s1.w < 1.5)
    {
        o.c0 = float4(w, w, w, g0.a);
    }
    return o;
}
