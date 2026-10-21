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
//           target length (max 63, fractional_odd); inside = max(edges, interior activity)
//   ds_main Fox's flat triangle at the domain point, moved along world up by the print height field (the same
//           smoothed print + rim the decal pass uses), then Fox's outputs. With factor 1 the corners are Fox's
//           vertices exactly, so untouched ground is drawn as Fox draws it.
// The depth and colour variants compute positions with the same code: Fox's colour pass tests depth
// EQUAL against the depth pre-pass, so any difference would punch holes (tests/emu/terrain_tess_emu.cpp checks).
//
// Ground relief (ADR-0054) on the same path: ds_main also carves the ground by the height rebuilt from Fox's normal atlas
// (ground_relief_cs.hlsl), only down (Fox's road decals sit on the flat heightmap and must stay in front), faded out with
// distance; hs_main splits edges by distance from the camera inside the relief range and culls patches outside the
// pass's view. Partitioning is fractional_odd so the split points slide instead of jumping as the camera moves.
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

// ---------------------------------------------------------------- ground relief (ADR-0054)
// Same layout as GroundReliefParams in mgsvcs_ground.h: keep in step.
cbuffer cRelief : register(b11)
{
    float4 rl0;          // xyz camera eye (world, latched with the switch), w live
    float4 rl1;          // x full depth up to (m), y gone at (m), z finest edge (m), w edge length per metre of distance
    float4 rl2;          // x strength, y relief texels per period, z deepest carve / highest bump (m), w debug: 1 = no view culling
    float4 rl_afgh[4];   // gain per atlas layer, Afghanistan atlas (layer 0's class 20)
    float4 rl_mafr[4];   // Africa (layer 0's class 21)
    float4 rl3;          // parallax mode (ground_terrain_ps.hlsl)
    float4 rl4;          // parallax mode; w up / down balance: 0 = only down, 1 = centred (half up, half down)
    float4 rl5;          // road mask: xy window origin (m), z window size (m), w live (last frame's mask is complete)
    float4 rl_lift[4];   // per layer: balance x top x sigma (texels), the lift that centres the carve
    float4 rl6;          // geometry + parallax detail (pixel shader only): x live
};
cbuffer cTerrainPs : register(b3)   // copy of Fox's terrain cPSMaterial rows 0..3 (mgsvcs_ground.h g_gTerrPsCb)
{
    float4 g_tm[4];      // [0] tiles per map / weight-map tile size, [1].xy offset, [2].xy texture repeats per map, [3].xy tile map size
};
Texture2D<float4> t_rTileMap : register(t7);    // Fox's terrain PS t4..t8 (copies of the references, amendment 5)
Texture2D<float4> t_rWeight : register(t8);
Texture2D<float4> t_rSelect : register(t9);
Texture2D<float4> t_rLayerIdx : register(t10);  // 16 x 1: layer -> G-buffer class (R)
Texture2DArray<float> t_relief : register(t11);  // carve per layer, texels of the period (<= 0), with mips
Texture2D<float4> t_rRoad : register(t12);      // Fox's road decals seen from above (a = opacity), rl5's window
#define RELIEF_ROAD_MARGIN 0.15   // m round a road where bumps stay flat
SamplerState s_rPointWrap : register(s1);

float RDist(float3 local)
{
    return length(local - rl0.xyz);
}

float RSpacing(float d)
{
    return max(rl1.z, d * rl1.w);
}

float RGain(float layer, bool africa)
{
    uint l = (uint)layer;
    return africa ? rl_mafr[l >> 2][l & 3] : rl_afgh[l >> 2][l & 3];
}

float RLift(float layer)
{
    uint l = (uint)layer;
    return rl_lift[l >> 2][l & 3];
}

// Relief (m) at a terrain point: Fox's two strongest layers at that point (NSelectMaterials: select map ids, weight
// map through the tile map, the same sorting network, the same weights), their heights blended as Fox blends albedo.
// Carved down (<= 0), or lifted toward centred by the balance; flat where Fox paints a road (its decals sit on the flat
// heightmap and must stay in front of the ground: amendment 1).
float ReliefAt(float3 local)
{
    float d = RDist(local);
    float fade = saturate((rl1.y - d) / max(rl1.y - rl1.x, 0.01));
    if (rl0.w < 0.5 || fade <= 0.0)
    {
        return 0.0;
    }
    float2 p = (local.xz - m_localParam[2].xz) / m_localParam[1].xz;   // map uv (Fox's VS: local = (p.x, h, p.y) * [1] + [2])
    float2 snap = floor(p * g_tm[3].xy) / g_tm[3].xy;
    float3 tile = floor(t_rTileMap.SampleLevel(s_rPointWrap, snap, 0).xyz * 255.4);
    float2 a = (tile.xy + frac(p * g_tm[0].xy * exp2(-tile.z))) * g_tm[0].zw + g_tm[1].xy;
    float4 ids = floor(t_rSelect.SampleLevel(s_rPointWrap, p, 0) * 255.4);
    float4 key = ids / 256.0 + floor(t_rWeight.SampleLevel(s_gLinearWrap, a, 0) * 256.0);
    key.xy = key.x > key.y ? key.xy : key.yx;
    key.zw = key.z > key.w ? key.zw : key.wz;
    key.xz = key.x > key.z ? key.xz : key.zx;
    key.yw = key.y > key.w ? key.yw : key.wy;
    key.yz = key.y > key.z ? key.yz : key.zy;
    float2 layer = min(round(frac(key.xy) * 256.0), 15.0);
    float2 w = floor(key.xy) / 256.0;
    w.x += 0.001;
    w /= w.x + w.y;
    bool africa = round(t_rLayerIdx.Load(int3(0, 0, 0)).r * 255.0) == 21.0;
    float texel = m_localParam[1].x / max(g_tm[2].x, 1.0) / max(rl2.y, 1.0);   // metres per relief texel
    float lod = clamp(log2(RSpacing(d) / texel), 0.0, 4.0);
    float2 uv = p * g_tm[2].xy;                                                   // Fox's material uv: one period per unit
    float h0 = t_relief.SampleLevel(s_gLinearWrap, float3(uv, layer.x), lod) + RLift(layer.x);
    float h1 = t_relief.SampleLevel(s_gLinearWrap, float3(uv, layer.y), lod) + RLift(layer.y);
    float h = (w.x * h0 * RGain(layer.x, africa) + w.y * h1 * RGain(layer.y, africa)) * texel * rl2.x;
    if (rl5.w > 0.5)
    {
        // flat on the road and a margin round it (its soft edge and the bumps right beside it would hide the decal):
        // the most opaque of five taps 15 cm apart, full flattening from 5 % opacity
        float2 r = (local.xz - rl5.xy) / rl5.z;
        float road = 0.0;
        if (all(r > 0.01) && all(r < 0.99))
        {
            float m = RELIEF_ROAD_MARGIN / rl5.z;
            road = t_rRoad.SampleLevel(s_gLinearWrap, r, 0).a;
            road = max(road, t_rRoad.SampleLevel(s_gLinearWrap, r + float2(m, 0.0), 0).a);
            road = max(road, t_rRoad.SampleLevel(s_gLinearWrap, r - float2(m, 0.0), 0).a);
            road = max(road, t_rRoad.SampleLevel(s_gLinearWrap, r + float2(0.0, m), 0).a);
            road = max(road, t_rRoad.SampleLevel(s_gLinearWrap, r - float2(0.0, m), 0).a);
        }
        h *= 1.0 - saturate(road * 20.0);
    }
    float top = rl4.w > 0.0 ? rl2.z : 0.0;   // carve only: never above Fox's ground
    return clamp(h, -rl2.z, top) * fade;
}

// Split by distance inside the relief range (the edge's nearest point to the eye), 1 beyond it: depends on the edge
// alone, so the two patches sharing it agree (no cracks).
float REdgeFactor(float3 a, float3 b)
{
    if (rl0.w < 0.5)
    {
        return 1.0;
    }
    float len = length(b - a);
    float d = max(RDist(0.5 * (a + b)) - 0.5 * len, 0.0);
    return d >= rl1.y ? 1.0 : clamp(len / RSpacing(d), 1.0, 63.0);
}

// True when the patch, carved by up to rl2.z and lifted by up to 5 cm (print rims) + rl2.z when the balance lifts,
// lies outside one side of this pass's view volume (homogeneous plane tests, exact for any w): no triangles at all.
bool ROutside(float3 p0, float3 p1, float3 p2)
{
    float4 c[6];
    float3 up = float3(0.0, 0.05 + (rl4.w > 0.0 ? rl2.z : 0.0), 0.0);
    float3 dn = float3(0.0, -(rl2.z + 0.05), 0.0);
    c[0] = GClipOf(p0 + up); c[1] = GClipOf(p1 + up); c[2] = GClipOf(p2 + up);
    c[3] = GClipOf(p0 + dn); c[4] = GClipOf(p1 + dn); c[5] = GClipOf(p2 + dn);
    bool l = true, r = true, b = true, t = true;
    [unroll]
    for (int k = 0; k < 6; ++k)
    {
        l = l && c[k].x < -c[k].w;
        r = r && c[k].x > c[k].w;
        b = b && c[k].y < -c[k].w;
        t = t && c[k].y > c[k].w;
    }
    return l || r || b || t;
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
    if (rl0.w > 0.5 && rl2.w < 0.5 && ROutside(p[0].local, p[1].local, p[2].local))
    {
        f.edge[0] = f.edge[1] = f.edge[2] = 0.0;   // culled (Fox draws the whole 64 m near patch)
        f.inside = 0.0;
        return f;
    }
    f.edge[0] = max(GEdgeFactor(p[1].local, p[2].local), REdgeFactor(p[1].local, p[2].local));
    f.edge[1] = max(GEdgeFactor(p[2].local, p[0].local), REdgeFactor(p[2].local, p[0].local));
    f.edge[2] = max(GEdgeFactor(p[0].local, p[1].local), REdgeFactor(p[0].local, p[1].local));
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
[partitioning("fractional_odd")]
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
    local.y += ReliefAt(local);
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
