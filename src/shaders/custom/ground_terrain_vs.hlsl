// GAME_BUILD: 1.0.15.4
// ORIGINAL_HASH: 63e7f14d2ee6a980 (NewTerrain_PackedMaterial_vs), 71a334cc21c89253 (NewTerrain_PackedMaterial_Near_vs,
//                same code), d5c49820e663fd0e (NewTerrain_Depth_vs), 0ea35b0afe76650b (NewTerrain_Shadow_vs, same code)
// Footprints with real depth (ADR-0043 amendment 4, step T0): Fox's terrain vertex shaders rewritten from their
// disassembly (scratch only; nothing pasted), so the tessellation stages of T1 can sit behind them. Must reproduce
// Fox's outputs exactly (tests/emu/terrain_vs_emu.cpp streams both and compares every vertex).
//
// Entries:
//   vs_base   colour pass: TEXCOORD0 = terrain uv (twice), TEXCOORD1.x = distance fade, TEXCOORD2 = atlas uv + lod,
//             TEXCOORD5..7 = view-space tangent x, tangent z (negated), normal; SV_Position
//   vs_depth  depth pre-pass and sun-shadow pass: COLOR0 = (1, 0, 0, 1), TEXCOORD0.x = clip z / w; SV_Position
//
// Terrain (FINDINGS "River v3 recon"): one R16G16_FLOAT grid position per vertex; p = grid * localParam[0].xy +
// localParam[0].zw (clamped below 1); the tile table (t0, point) gives the atlas tile and lod of p; the height atlas
// (t1, linear) is read at that tile; local = (p.x, h, p.y) * localParam[1] + localParam[2].

cbuffer cVSScene : register(b2)
{
    float4 m_projectionView[4];
    float4 m_projection[4];
    float4 m_view[4];
    float4 m_shadowProjection[4];
    float4 m_shadowProjection2[4];
    float4 m_eyepos;
    float4 m_projectionParam;
    float4 m_viewportSize;
    float4 m_exposure;
    float4 m_fogParam[3];
    float4 m_fogColor;
    float4 m_cameraCenterOffset;
    float4 m_shadowMapResolutions;
};

cbuffer cVSMaterial : register(b4)
{
    float4 m_materials[8];      // [0] = (tiles per map x, y, atlas tile size x, y), [1].xy = atlas offset
};

cbuffer cVSObject : register(b5)
{
    float4 m_viewWorld[4];
    float4 m_world[4];
    float4 m_useWeightCount;
    float4 m_localParam[4];     // [0] grid -> map uv, [1] scale, [2] offset, [3] distance fade (start, 1/range, y weight, power)
};

SamplerState g_samplerPoint_Wrap : register(s8);
SamplerState g_samplerLinear_Wrap : register(s10);
Texture2D samplerTileMapTexture : register(t0);
Texture2D samplerHeightMapTexture : register(t1);

struct TerrainPoint
{
    float2 uv;      // map uv of the vertex (clamped)
    float2 atlas;   // height atlas uv
    float lod;      // tile lod (atlas texels per cell = 2^lod)
    float3 local;   // object-space position
};

TerrainPoint TerrainAt(float2 grid)
{
    TerrainPoint t;
    float2 p = grid * m_localParam[0].xy + m_localParam[0].zw;
    p = min(p, 0.999756);
    float3 tile = floor(samplerTileMapTexture.SampleLevel(g_samplerPoint_Wrap, p, 0).xyz * 255.4);
    float2 a = frac(p * m_materials[0].xy * exp2(-tile.z)) + tile.xy;
    a = m_materials[0].zw * a + m_materials[1].xy;
    float h = samplerHeightMapTexture.SampleLevel(g_samplerLinear_Wrap, a, 0).x;
    t.uv = p;
    t.atlas = a;
    t.lod = tile.z;
    t.local = float3(p.x, h, p.y) * m_localParam[1].xyz + m_localParam[2].xyz;
    return t;
}

float4 ClipOf(float3 local)
{
    float4 l = float4(local, 1.0);
    float4 v = float4(dot(l, m_viewWorld[0]), dot(l, m_viewWorld[1]), dot(l, m_viewWorld[2]), dot(l, m_viewWorld[3]));
    return float4(dot(v, m_projection[0]), dot(v, m_projection[1]), dot(v, m_projection[2]), dot(v, m_projection[3]));
}

struct BaseOut
{
    float4 uv : TEXCOORD0;
    float fade : TEXCOORD1;
    float3 atlas : TEXCOORD2;
    float3 tangentX : TEXCOORD5;
    float3 tangentZ : TEXCOORD6;
    float3 normal : TEXCOORD7;
    float4 pos : SV_Position;
};

// View-space frame from the height differences one atlas texel either side (Fox's own finite differences).
void TerrainFrame(TerrainPoint t, out float3 tx, out float3 tz, out float3 n)
{
    float2 d = m_materials[0].zw * 0.03125;   // one atlas texel
    float hx = samplerHeightMapTexture.SampleLevel(g_samplerLinear_Wrap, t.atlas + float2(d.x, 0.0), 0).x -
               samplerHeightMapTexture.SampleLevel(g_samplerLinear_Wrap, t.atlas - float2(d.x, 0.0), 0).x;
    float hz = samplerHeightMapTexture.SampleLevel(g_samplerLinear_Wrap, t.atlas + float2(0.0, d.y), 0).x -
               samplerHeightMapTexture.SampleLevel(g_samplerLinear_Wrap, t.atlas - float2(0.0, d.y), 0).x;
    float2 step = exp2(t.lod) * (0.03125 / m_materials[0].xy);   // map uv covered by one texel at this lod
    float3 ax = float3(step.x, hx, 0.0) * m_localParam[1].xyz;
    float3 az = -(float3(0.0, hz, step.y) * m_localParam[1].xyz);
    tx = normalize(float3(dot(ax, m_viewWorld[0].xyz), dot(ax, m_viewWorld[1].xyz), dot(ax, m_viewWorld[2].xyz)));
    tz = normalize(float3(dot(az, m_viewWorld[0].xyz), dot(az, m_viewWorld[1].xyz), dot(az, m_viewWorld[2].xyz)));
    n = normalize(cross(tx, tz));
}

float DistanceFade(float3 local)
{
    float4 l = float4(local, 1.0);
    float3 w = float3(dot(l, m_world[0]), dot(l, m_world[1]), dot(l, m_world[2]));
    float3 d = m_eyepos.xyz - w;
    float4 f = m_localParam[3];
    float r = sqrt(d.x * d.x + d.y * d.y * f.z * f.z + d.z * d.z);
    return exp2(log2(saturate((r - f.x) * f.y)) * f.w);
}

BaseOut BaseFrom(TerrainPoint t)
{
    BaseOut o;
    o.pos = ClipOf(t.local);
    TerrainFrame(t, o.tangentX, o.tangentZ, o.normal);
    o.uv = float4(t.uv, t.uv);
    o.fade = DistanceFade(t.local);
    o.atlas = float3(t.atlas, t.lod);
    return o;
}

BaseOut vs_base(float2 grid : POSITION)
{
    return BaseFrom(TerrainAt(grid));
}

struct DepthOut
{
    float4 color : COLOR0;
    float z : TEXCOORD0;
    float4 pos : SV_Position;
};

DepthOut vs_depth(float2 grid : POSITION)
{
    DepthOut o;
    o.pos = ClipOf(TerrainAt(grid).local);
    o.z = o.pos.z / o.pos.w;
    o.color = float4(1.0, 0.0, 0.0, 1.0);
    return o;
}

// ==================================================================================================================
// T1: tessellation behind the port (ADR-0043 amendment 4). Compiled with TERRAIN_TESS (and TERRAIN_DEPTH for the
// depth / shadow variant). The plugin draws Fox's terrain patches as 3-point patches through:
//   vs_cp   our port, outputs the control point (object position + Fox's VS outputs, no clip position)
//   hs_main pass-through control points; edge factors only from the edge itself (shared edges agree: no cracks):
//           1 unless the edge lies within range of the camera and touches a tile with a print, else edge length /
//           target length (max 64, integer steps); inside = max(edges, interior activity)
//   ds_main Fox's flat triangle at the domain point, moved along world up by the print height field (the same
//           smoothed print + rim the decal pass uses), then Fox's outputs. With factor 1 the corners are Fox's
//           vertices exactly, so untouched ground is drawn as Fox draws it.
// The depth and colour variants compute positions with the same code: Fox's colour pass tests depth
// EQUAL against the depth pre-pass, so any difference would punch holes (tests/emu/terrain_tess_emu.cpp checks).
#ifdef TERRAIN_TESS

#define GN 2048
#define GMASK (GN - 1)
#define TILE 16

// Same layout as cGround in ground_prints.hlsl (one buffer, mgsvcs_ground.h GroundParams): keep in step.
cbuffer cGround : register(b12)
{
    float4 g0;   // x cell size (m), y range (m)
    float4 g1;
    float4 g2;   // x rim
    float4 g3;
    float4 g4;
    float4 g5;   // z tessellation on, w target edge length (m)
    float4 g6;
    float4 g7;   // x low-body height (m), y low-body press, z rain level (0..1), w terrain layer tables on
    float4 g8;   // contact from below (amendment 6): x live, yz window origin cell (x, z), w lowest height (m)
    float4 g_layerAfgh[4];   // softness per terrain layer, Afghanistan atlas (FINDINGS "Terrain layers"); +2 = mud
    float4 g_layerMafr[4];   // the same for Africa
    float4 g_soft[64];
};

Texture2D<float> t_gPrintF : register(t5);   // print depth per cell (filterable, wraps with the world)
Texture2D<uint> t_gTiles : register(t6);     // 16 x 16-cell tiles holding a print
SamplerState s_gLinearWrap : register(s0);

float GPrintAt(float2 xz)
{
    return t_gPrintF.SampleLevel(s_gLinearWrap, xz / (g0.x * GN), 0);
}

// Height of the pressed surface relative to Fox's ground (as HeightAt in ground_prints.hlsl): down in the print, up
// on the rim of pushed-out material.
float GHeightAt(float2 xz)
{
    float c = g0.x;
    float ds = 0.25 * (GPrintAt(xz + float2(-0.6, -0.6) * c) + GPrintAt(xz + float2(0.6, -0.6) * c) +
                       GPrintAt(xz + float2(-0.6, 0.6) * c) + GPrintAt(xz + float2(0.6, 0.6) * c));
    float dw = 0.0;
    [unroll]
    for (int k = 0; k < 8; ++k)
    {
        float a = k * 0.785398;
        dw += GPrintAt(xz + float2(cos(a), sin(a)) * (3.0 * c));
    }
    dw *= 0.125;
    return -ds + g2.x * max(0.0, dw - ds);
}

bool GTileActive(float2 xz)
{
    // the tile of the point and its neighbours 0.1 m away (the rim reaches a few cells past the print)
    bool a = false;
    [unroll]
    for (int k = 0; k < 5; ++k)
    {
        float2 o = k == 0 ? float2(0.0, 0.0) : (k == 1 ? float2(0.1, 0.0) : (k == 2 ? float2(-0.1, 0.0) :
                   (k == 3 ? float2(0.0, 0.1) : float2(0.0, -0.1))));
        uint2 t = uint2(int2(floor((xz + o) / g0.x)) & GMASK) / TILE;
        a = a || t_gTiles.Load(int3(t, 0)) != 0u;
    }
    return a;
}

bool GInRange(float2 xz)
{
    return all(abs(xz - m_eyepos.xz) < g0.y);
}

// Terrain m_world is the identity (FINDINGS: cVSObject rows 4..7), so object space = world space here.
float GEdgeFactor(float3 a, float3 b)
{
    if (g5.z < 0.5 || !GInRange(0.5 * (a.xz + b.xz)))
    {
        return 1.0;
    }
    bool act = false;
    [unroll]
    for (int k = 0; k <= 6; ++k)
    {
        act = act || GTileActive(lerp(a.xz, b.xz, k / 6.0));
    }
    return act ? clamp(ceil(length(b - a) / max(g5.w, 0.01)), 1.0, 64.0) : 1.0;
}

// Same expression as Fox's VS (ClipOf): compiled alike in both domain-shader variants and in Fox's own shader, so
// untouched ground keeps Fox's depth bit for bit and the EQUAL colour pass finds the pre-pass depth (emulator A / B).
float4 GClipOf(float3 local)
{
    return ClipOf(local);
}

struct ControlPoint
{
    float3 local : LOCALPOS;
#ifndef TERRAIN_DEPTH
    float4 uv : TEXCOORD0;
    float fade : TEXCOORD1;
    float3 atlas : TEXCOORD2;
    float3 tangentX : TEXCOORD5;
    float3 tangentZ : TEXCOORD6;
    float3 normal : TEXCOORD7;
#endif
};

ControlPoint vs_cp(float2 grid : POSITION)
{
    ControlPoint c;
    TerrainPoint t = TerrainAt(grid);
    c.local = t.local;
#ifndef TERRAIN_DEPTH
    BaseOut b = BaseFrom(t);
    c.uv = b.uv;
    c.fade = b.fade;
    c.atlas = b.atlas;
    c.tangentX = b.tangentX;
    c.tangentZ = b.tangentZ;
    c.normal = b.normal;
#endif
    return c;
}

struct PatchFactors
{
    float edge[3] : SV_TessFactor;
    float inside : SV_InsideTessFactor;
};

PatchFactors hs_const(InputPatch<ControlPoint, 3> p)
{
    PatchFactors f;
    f.edge[0] = GEdgeFactor(p[1].local, p[2].local);
    f.edge[1] = GEdgeFactor(p[2].local, p[0].local);
    f.edge[2] = GEdgeFactor(p[0].local, p[1].local);
    float inside = max(f.edge[0], max(f.edge[1], f.edge[2]));
    float3 centre = (p[0].local + p[1].local + p[2].local) / 3.0;
    if (g5.z > 0.5 && GInRange(centre.xz) && GTileActive(centre.xz))
    {
        float longest = max(length(p[1].local - p[0].local), max(length(p[2].local - p[1].local), length(p[0].local - p[2].local)));
        inside = max(inside, clamp(ceil(longest / max(g5.w, 0.01)), 1.0, 64.0));
    }
    f.inside = inside;
    return f;
}

[domain("tri")]
[partitioning("integer")]
[outputtopology("triangle_cw")]
[outputcontrolpoints(3)]
[patchconstantfunc("hs_const")]
ControlPoint hs_main(InputPatch<ControlPoint, 3> p, uint i : SV_OutputControlPointID)
{
    return p[i];
}

#ifdef TERRAIN_DEPTH
[domain("tri")]
DepthOut ds_main(PatchFactors f, float3 bc : SV_DomainLocation, const OutputPatch<ControlPoint, 3> p)
#else
[domain("tri")]
BaseOut ds_main(PatchFactors f, float3 bc : SV_DomainLocation, const OutputPatch<ControlPoint, 3> p)
#endif
{
    precise float3 local = p[0].local * bc.x + p[1].local * bc.y + p[2].local * bc.z;
    if (g5.z > 0.5 && GInRange(local.xz))
    {
        local.y += GHeightAt(local.xz);
    }
#ifdef TERRAIN_DEPTH
    DepthOut o;
    o.pos = GClipOf(local);
    o.z = o.pos.z / o.pos.w;
    o.color = float4(1.0, 0.0, 0.0, 1.0);
#else
    BaseOut o;
    o.pos = GClipOf(local);
    o.uv = p[0].uv * bc.x + p[1].uv * bc.y + p[2].uv * bc.z;
    o.fade = p[0].fade * bc.x + p[1].fade * bc.y + p[2].fade * bc.z;
    o.atlas = p[0].atlas * bc.x + p[1].atlas * bc.y + p[2].atlas * bc.z;
    o.tangentX = p[0].tangentX * bc.x + p[1].tangentX * bc.y + p[2].tangentX * bc.z;
    o.tangentZ = p[0].tangentZ * bc.x + p[1].tangentZ * bc.y + p[2].tangentZ * bc.z;
    o.normal = p[0].normal * bc.x + p[1].normal * bc.y + p[2].normal * bc.z;
#endif
    return o;
}

#endif   // TERRAIN_TESS
