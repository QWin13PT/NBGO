// GAME_BUILD: 1.0.15.4
// Footprints and tracks (ADR-0043): a world-anchored contact map round the camera, pressed by everything that moves,
// drawn into Fox's G-buffer as depressions with a raised rim (normals, parallax, compacted albedo) before any lighting.
//
// Runs at Fox's camera-velocity draw (MotionBlurCameraVelocity_ps 6c3754e98c3381c0, FINDINGS "Ground recon"): there the
// G-buffer is complete (terrain + Fox's decals drawn), the object-velocity pass has marked every moving pixel
// (GBufferVelocity, r = 1), and no light has been computed yet. Nothing here reads or writes light buffers.
//
// Entries (one file, the plugin compiles each):
//   reset_main    cs  per cell: a texel whose world cell left the window is cleared (toroidal grid, tag check)
//   contact_main  cs  per pixel: static ground pixels record the ground height of their cell; moving pixels just above
//                     a known ground press the cell (print depth, atomic max)
//   cell_main     cs  per cell: "seen free" bookkeeping, slow recovery of the ground, filterable copy, tile activity
//   vs_main / ps_main  fullscreen decal into G-buffer RT0 (albedo) and RT1 (view normal), from copies of both
//
// The grid: GN x GN cells of g0.x metres (default 2048 x 2.5 cm = 51 m), texel = world cell & (GN - 1); the window is
// [lo, lo + GN) with lo = camera cell - GN / 2. A texel's tag (world cell >> log2 GN, 12 bits per axis) says which
// world cell it holds; reset_main clears texels whose tag is not the current window's.
//
// "Seen free" (why trees and rocks leave no prints): a cell may only be pressed once its ground has been seen with
// nothing moving on it for two frames in a row. Tree trunks (wind-animated, they write object velocity) always stand
// on their cells, so those cells never become free; Snake's next step lands on ground the camera saw a moment ago.

#ifndef GN
#define GN 2048
#endif
#define GMASK (GN - 1)
#ifndef GN_LOG2
#define GN_LOG2 11
#endif
#define TILE 16
#define TN (GN / TILE)

// meta bits
#define M_TAG       0x003FFFFFu   // world cell >> 11, 11 bits per axis (a 100 km world before tags repeat)
#define M_MUD       (1u << 23)   // the cell's ground is mud (terrain layer table): deeper, darker prints
#define M_UFREE     (1u << 22)   // seen from below with nothing low over it (contact from below may print here)
#define M_FREE      (1u << 24)   // ground seen free (sticky until the texel is reset)
#define M_DYN_NOW   (1u << 25)   // something moving stands on / just above this cell this frame
#define M_DYN_PREV  (1u << 26)
#define M_GND_NOW   (1u << 27)   // static ground seen this frame (height written)
#define M_GND_KNOWN (1u << 28)
#define M_SOFT_SHIFT 29          // bits 29..31: softness of the cell's ground, 0..7 (0 = takes no print)
#define M_SOFT      (7u << M_SOFT_SHIFT)

// ---------------------------------------------------------------- Fox's cPSScene (copied at the camera-velocity draw)
cbuffer cPSScene : register(b2)
{
    float4 g_pv[4];
    float4 g_proj[4];
    float4 g_view[4];          // inverse view in the lighting passes, previous projection-view at the camera-velocity draw
    float4 g_shadowProj[4];
    float4 g_shadowProj2[4];   // inverse view at the camera-velocity draw (InvViewRows)
    float4 g_eyepos;
    float4 g_projParam;        // xy: view xy per ndc, zw: viewZ = z / (depth - w)
    float4 g_viewportSize;
    float4 g_exposure;
    float4 g_fogParam[3];
    float4 g_fogColor;
    float4 g_cameraCenterOffset;
    float4 g_shadowMapRes;
};

// ---------------------------------------------------------------- our settings (mgsvcs_ground.h, GroundParams)
cbuffer cGround : register(b12)
{
    float4 g0;   // x cell size (m), y range (m), z dt (s), w frame number
    float4 g1;   // x contact height (m), y below-ground tolerance (m), z print depth (m), w recovery time constant (s)
    float4 g2;   // x rim, y bump gain, z compacted albedo, w parallax steps
    float4 g3;   // x debug view, y ground test (0 softness per material index, 1 any static surface), z block height (m), w decal on
    float4 g4;   // xy screen size, zw 1 / size
    float4 g5;   // x softness under Fox's terrain decals (roads), y road mask valid, z tessellation live, w edge (m)
    float4 g6;   // grass bend (ground_grass_vs.hlsl): x max angle (rad), y sample radius (m), z on, w recovery (s)
    float4 g7;   // x low-body height (m), y low-body press, z rain level (0..1), w terrain layer tables on
    float4 g8;   // contact from below (amendment 6): x live, yz window origin cell (x, z), w lowest height (m)
    float4 g_layerAfgh[4];   // softness per terrain layer, Afghanistan atlas (FINDINGS "Terrain layers"); +2 = mud
    float4 g_layerMafr[4];   // the same for Africa
    float4 g_soft[64];     // ground test 0: softness per G-buffer material index (256 values, 0 = not ground)
};

// ---------------------------------------------------------------- inputs
Texture2D<float>  t_depth   : register(t0);
Texture2D<float4> t_road    : register(t1);   // road mask: a = Fox's terrain decal opacity (roads, paths, pads)
Texture2D<float4> t_objVel  : register(t2);   // Fox object velocity: r = 1 on moving geometry
Texture2D<float4> t_albedo  : register(t3);   // copy of G-buffer RT0 (decal only)
Texture2D<float4> t_normal  : register(t4);   // copy of G-buffer RT1 (decal only)
Texture2D<float>  t_printF  : register(t5);   // print depth, filterable (decal only)
Texture2D<uint>   t_tiles   : register(t6);   // tile activity (decal only)
Texture2D<uint>   t_metaR   : register(t7);   // meta (decal debug views only)
Texture2D<float4> t_mat     : register(t8);   // G-buffer RT2 (material index in b): softness per index

SamplerState s_linearWrap : register(s0);
SamplerState s_pointClamp : register(s1);

// ---------------------------------------------------------------- camera
// The camera -> world (inverse view) rows sit in different places per Fox pass: rows 8..10 in the lighting passes
// (the combine, the sun), rows 16..18 at the camera-velocity draw, where rows 8..11 hold the previous frame's
// projection-view (VERIFIED, materials-frame3483 EID 11543 vs 16989). Pick the rows whose translation is m_eyepos;
// a forward pass with the plain view in rows 8..10 is inverted as a rigid transform.
void InvViewRows(out float4 r0, out float4 r1, out float4 r2)
{
    if (all(abs(float3(g_shadowProj2[0].w, g_shadowProj2[1].w, g_shadowProj2[2].w) - g_eyepos.xyz) < 0.05))
    {
        r0 = g_shadowProj2[0];
        r1 = g_shadowProj2[1];
        r2 = g_shadowProj2[2];
        return;
    }
    if (all(abs(float3(g_view[0].w, g_view[1].w, g_view[2].w) - g_eyepos.xyz) < 0.05))
    {
        r0 = g_view[0];
        r1 = g_view[1];
        r2 = g_view[2];
        return;
    }
    float3 t = float3(g_view[0].w, g_view[1].w, g_view[2].w);
    float3 eye = -(g_view[0].xyz * t.x + g_view[1].xyz * t.y + g_view[2].xyz * t.z);
    r0 = float4(g_view[0].x, g_view[1].x, g_view[2].x, eye.x);
    r1 = float4(g_view[0].y, g_view[1].y, g_view[2].y, eye.y);
    r2 = float4(g_view[0].z, g_view[1].z, g_view[2].z, eye.z);
}

float3 Eye()
{
    float4 r0, r1, r2;
    InvViewRows(r0, r1, r2);
    return float3(r0.w, r1.w, r2.w);
}

float3 ViewDirToWorld(float3 v)
{
    float4 r0, r1, r2;
    InvViewRows(r0, r1, r2);
    return float3(dot(r0.xyz, v), dot(r1.xyz, v), dot(r2.xyz, v));
}

float3 WorldDirToView(float3 w)
{
    float4 r0, r1, r2;
    InvViewRows(r0, r1, r2);
    return r0.xyz * w.x + r1.xyz * w.y + r2.xyz * w.z;
}

// Fox's deferred view position (as in its sun pass): xy = (ndc - centre offset) * projParam.xy * z.
float3 ViewPosFromDepth(float2 pix, float d)
{
    float2 ndc = float2(pix.x * g4.z * 2.0 - 1.0, 1.0 - pix.y * g4.w * 2.0);
    float vz = g_projParam.z / (d - g_projParam.w);
    return float3((ndc - g_cameraCenterOffset.xy) * g_projParam.xy * vz, vz);
}

float3 WorldFromDepth(float2 pix, float d, float3 eye)
{
    return eye + ViewDirToWorld(ViewPosFromDepth(pix, d));
}

// World point -> pixel (inverse of ViewPosFromDepth). z <= 0: behind the camera.
float3 PixelOfWorld(float3 p, float3 eye)
{
    float3 v = WorldDirToView(p - eye);
    float2 ndc = v.xy / (max(v.z, 1e-4) * g_projParam.xy) + g_cameraCenterOffset.xy;
    return float3((ndc.x + 1.0) * 0.5 * g4.x, (1.0 - ndc.y) * 0.5 * g4.y, v.z);
}

// Fox's G-buffer view normal: xy = rg * 2 - 1 (direction), z = 2 b^2 - 1 (FINDINGS / sun_light_ps.hlsl).
float3 DecodeNormal(float3 e)
{
    float2 nxy = e.xy * 2.0 - 1.0;
    float nz = 2.0 * e.z * e.z - 1.0;
    float s = sqrt(saturate(1.0 - nz * nz));
    float l = length(nxy);
    return float3(l > 1e-5 ? nxy / l * s : float2(0.0, 0.0), nz);
}

float3 EncodeNormal(float3 n)
{
    float l = length(n.xy);
    float2 d = l > 1e-5 ? n.xy / l : float2(0.0, 0.0);
    return float3(d * 0.5 + 0.5, sqrt(saturate(n.z * 0.5 + 0.5)));
}

// ---------------------------------------------------------------- grid
int2 WinLo(float3 eye)
{
    return int2(floor(eye.xz / g0.x)) - GN / 2;
}

uint TagOf(int2 worldCell)
{
    uint2 hi = uint2(worldCell >> GN_LOG2) & 0x7FFu;
    return hi.x | (hi.y << 11);
}

int2 WorldCellOfTexel(int2 t, int2 lo)
{
    return lo + ((t - lo) & GMASK);
}

// ---------------------------------------------------------------- terrain layers (ADR-0043 amendment 5)
// Fox's terrain pixel shader picks, per pixel, the strongest of four layers from its select map (4 layer ids per
// texel) and weight map (FINDINGS "Terrain layers"); the same rule here, from copies of its tables taken at a terrain
// draw. The layer then indexes a per-map table (sand, mud, rock ...) instead of the coarse G-buffer class.
#if defined(GROUND_CS)
cbuffer cTerrainPs : register(b3)    // copy of Fox's terrain cPSMaterial: [0] tiles / atlas tile, [1].xy offset, [3].xy tile map size
{
    float4 g_tm[4];
};
cbuffer cTerrainVs : register(b5)    // copy of Fox's terrain cVSObject: localParam[1] scale, [2] offset (rows 10, 11)
{
    float4 g_tvo[13];
};
Texture2D<float4> t_tileMap   : register(t4);
Texture2D<float4> t_weightMap : register(t5);
Texture2D<float4> t_selectMap : register(t6);
Texture2D<float4> t_layerIdx  : register(t7);   // 16 x 1: layer -> G-buffer material index (R)
SamplerState s_pointWrap : register(s2);

// Dominant layer at a world point, -1 when the map is unknown. Map: layer 0's class is 20 in Afghanistan, 21 in Africa.
int TerrainLayer(float2 xz, out int map)
{
    map = -1;
    float cls0 = round(t_layerIdx.Load(int3(0, 0, 0)).r * 255.0);
    map = cls0 == 20.0 ? 0 : (cls0 == 21.0 ? 1 : -1);
    if (map < 0 || g_tvo[10].x == 0.0 || g_tvo[10].z == 0.0)
    {
        return -1;
    }
    float2 p = (xz - g_tvo[11].xz) / g_tvo[10].xz;      // map uv, as Fox's VS outputs it
    float2 snap = floor(p * g_tm[3].xy) / g_tm[3].xy;
    float3 tile = floor(t_tileMap.SampleLevel(s_pointWrap, snap, 0).xyz * 255.4);
    float2 a = frac(p * g_tm[0].xy * exp2(-tile.z)) + tile.xy;
    a = a * g_tm[0].zw + g_tm[1].xy;
    float4 ids = floor(t_selectMap.SampleLevel(s_pointWrap, p, 0) * 255.4);
    float4 w = floor(t_weightMap.SampleLevel(s_linearWrap, a, 0) * 256.0);
    float4 key = w + ids / 256.0;                       // weight, then layer id breaks ties
    float best = max(max(key.x, key.y), max(key.z, key.w));
    return (int)round(frac(best) * 256.0);
}

// Softness from the layer table (+2 encodes mud), or -1 to keep the class softness. Only for terrain pixels: Fox
// writes table[dominant layer] as the G-buffer class of a terrain pixel, so a pixel whose class differs (a rock or a
// cliff model sharing class 19 on top of sand) is not terrain and keeps its class softness (tests/terrain_layer_check.py:
// 99.98 % agreement where Fox's class is not 19; the 19 misses are rock models).
float LayerSoftness(float2 xz, uint gidx, out bool mud)
{
    mud = false;
    if (g7.w < 0.5)
    {
        return -1.0;
    }
    int map;
    int layer = TerrainLayer(xz, map);
    if (layer < 0 || layer > 15)
    {
        return -1.0;
    }
    if ((uint)round(t_layerIdx.Load(int3(layer, 0, 0)).r * 255.0) != gidx)
    {
        return -1.0;   // not terrain (or another layer won at a blend edge): the class decides
    }
    float v = map == 0 ? g_layerAfgh[layer >> 2][layer & 3] : g_layerMafr[layer >> 2][layer & 3];
    mud = v >= 2.0;
    return mud ? v - 2.0 : v;
}
#endif

// Softness of a static ground pixel (0 = not deformable ground). Terrain writes the material index of its dominant
// layer (inMaterialIndicesTexture, FINDINGS "Terrain layers"): 20 sand / dirt, 21 soil, 19 rock / stones, 42 grass.
float GroundSoftness(uint2 px, float d, bool dyn)
{
    if (d <= 0.0 || dyn)
    {
        return 0.0;   // sky or moving
    }
    if ((int)g3.y == 0)
    {
        uint idx = (uint)round(t_mat.Load(int3(px, 0)).b * 255.0);
        float soft = saturate(g_soft[idx >> 2][idx & 3u]);
        if (soft > 0.0 && g5.y > 0.5)
        {
            soft = lerp(soft, min(soft, g5.x), saturate(t_road.Load(int3(px, 0)).a * 1.5));   // roads painted over the ground
        }
        return soft;
    }
    return 1.0;
}

bool StaticGround(uint2 px, float d, bool dyn)
{
    return GroundSoftness(px, d, dyn) > 0.0;
}

#if defined(GROUND_CS)
Texture2D<float4> t_normalCs : register(t3);   // copy of G-buffer RT1 (view normal), for the low-body test
Texture2D<float>  t_under    : register(t9);   // contact from below: lowest moving surface per cell, (y - g8.w) / kUnderRange
static const float kUnderRange = 60.0;          // m of height the from-below map covers (mgsvcs_ground.h GROUND_UNDER_RANGE)
static const float kMudDepth = 1.5;            // mud prints this much deeper than the same softness elsewhere
static const float kRainSoften = 0.4;          // softness x (1 + this x rain level)
static const uint kFoliageClass = 43u;           // G-buffer material class of grass / leaves (FINDINGS "Ground recon")
static const float kFoliageTranslucent = 0.25;   // RT2 alpha above this = leaves, grass cards
RWTexture2D<float> u_ground : register(u0);   // ground height (world y) of the cell
RWTexture2D<uint>  u_print  : register(u1);   // print depth (m) as asuint: atomic max on positive floats
RWTexture2D<uint>  u_meta   : register(u2);
RWTexture2D<float> u_printF : register(u3);   // cell_main: filterable copy
RWTexture2D<uint>  u_tiles  : register(u4);   // cell_main: tile activity (cleared by the plugin first)
RWTexture2D<uint>  u_trample  : register(u5);   // grass bend (ADR-0051): how pressed the cell is, 0..1 as asuint (atomic max)
RWTexture2D<float> u_trampleF : register(u6);   // cell_main: filterable copy for the grass vertex shader

[numthreads(8, 8, 1)]
void reset_main(uint3 id : SV_DispatchThreadID)
{
    int2 t = int2(id.xy);
    uint tag = TagOf(WorldCellOfTexel(t, WinLo(Eye())));
    if ((u_meta[t] & M_TAG) != tag)
    {
        u_meta[t] = tag;
        u_print[t] = 0u;
        u_ground[t] = 0.0;
        u_trample[t] = 0u;
    }
}

[numthreads(8, 8, 1)]
void contact_main(uint3 id : SV_DispatchThreadID)
{
    uint2 px = id.xy;
    if (any(px >= (uint2)g4.xy))
    {
        return;
    }
    float d = t_depth.Load(int3(px, 0));
    if (d <= 0.0)
    {
        return;
    }
    float3 eye = Eye();
    float3 p = WorldFromDepth(float2(px) + 0.5, d, eye);
    if (any(abs(p.xz - eye.xz) > g0.y))
    {
        return;
    }
    bool dyn = t_objVel.Load(int3(px, 0)).r > 0.5;
    int2 t = int2(floor(p.xz / g0.x)) & GMASK;
    float soft = GroundSoftness(px, d, dyn);
    bool mud = false;
    if (soft > 0.0)
    {
        // terrain layer table (amendment 5): replaces the coarse class where the map is known (roads stay as the mask
        // set them: never softer than the class result under a road)
        float ls = LayerSoftness(p.xz, (uint)round(t_mat.Load(int3(px, 0)).b * 255.0), mud);
        if (ls >= 0.0)
        {
            soft = (g5.y > 0.5 && t_road.Load(int3(px, 0)).a > 0.01) ? min(soft, ls) : ls;
        }
        // rain softens soil, sand and mud
        soft = saturate(soft * (1.0 + kRainSoften * g7.z));
    }
    if (soft > 0.0)
    {
        uint level = clamp((uint)round(soft * 7.0), 1u, 7u);
        u_ground[t] = p.y + (g5.z > 0.5 ? asfloat(u_print[t]) : 0.0);   // undo our own dent (tessellation live)
        InterlockedAnd(u_meta[t], ~(M_SOFT | M_MUD));
        InterlockedOr(u_meta[t], M_GND_NOW | (level << M_SOFT_SHIFT) | (mud ? M_MUD : 0u));
        return;
    }
    if (!dyn)
    {
        return;   // static non-ground (rocks, walls, grass): neither ground nor a presser
    }
    uint m = u_meta[t];
    bool known = (m & M_GND_KNOWN) != 0u;
    float h = known ? p.y - u_ground[t] : 1e9;
    if (!known || h < g3.z)
    {
        InterlockedOr(u_meta[t], M_DYN_NOW);   // blocks "seen free" for this cell this frame and the next
    }
    // Wind-swayed vegetation is "moving" to Fox too (bushes, shrubs, grass cards write object velocity): it keeps its
    // cells from counting as free, but never presses grass or ground (human 2026-10-17: every bush flattened the
    // grass round it). Foliage = class 43 or a see-through surface (RT2 alpha = translucency).
    float4 mt = t_mat.Load(int3(px, 0));
    if ((uint)round(mt.b * 255.0) == kFoliageClass || mt.a > kFoliageTranslucent)
    {
        return;
    }
    // Grass bend (ADR-0051): a body part below the block height that moves (object motion > 0.75 px, Fox's 8-bit or
    // float velocity: ba = 0.5 + motion / 128), or stands on ground seen free, presses the grass round it: a 30 cm
    // disc, strongest at the leg. Wind-swayed trunks barely move at their base and never stand on free ground.
    if (g6.z > 0.5 && known && h > -g1.y && h < g3.z)
    {
        float2 mv = (t_objVel.Load(int3(px, 0)).ba - 0.5) * 128.0;
        bool moving = dot(mv, mv) > 0.5625;
        if (moving || ((m & M_FREE) != 0u && h < g1.x))
        {
            float strength = 1.0 - 0.5 * saturate(h / max(g3.z, 0.01));
            [unroll]
            for (int dz = -2; dz <= 2; ++dz)
            {
                [unroll]
                for (int dx = -2; dx <= 2; ++dx)
                {
                    float r = length(float2(dx, dz)) / 2.83;
                    uint dummy;
                    InterlockedMax(u_trample[(t + int2(dx, dz) * 3) & GMASK], asuint(strength * (1.0 - 0.6 * r)), dummy);
                }
            }
        }
    }
    float cellSoft = (float)((m & M_SOFT) >> M_SOFT_SHIFT) / 7.0;
    float deep = (m & M_MUD) != 0u ? kMudDepth : 1.0;
    if (g8.x > 0.5)
    {
        return;   // contact from below draws the prints (under_main)
    }
    if (known && (m & M_FREE) != 0u && cellSoft > 0.0 && h > -g1.y && h < g1.x)
    {
        float press = saturate((g1.x - h) / (0.5 * g1.x)) * cellSoft;
        uint dummy;
        InterlockedMax(u_print[t], asuint(press * g1.z * deep), dummy);
    }
    // Low bodies (amendment 5): a crawling or lying body shows its back 20-40 cm up, so only its outline would reach
    // the contact band. Surfaces that face up (world normal y > 0.5) below g7.x press the ground under them, softer
    // than a foot (weight spread). A standing leg faces sideways and adds nothing.
    else if (known && (m & M_FREE) != 0u && cellSoft > 0.0 && h >= g1.x && h < g7.x)
    {
        float3 nW = ViewDirToWorld(DecodeNormal(t_normalCs.Load(int3(px, 0)).xyz));
        if (nW.y > 0.5)
        {
            float press = saturate((g7.x - h) / (0.5 * g7.x)) * cellSoft * g7.y;
            uint dummy;
            InterlockedMax(u_print[t], asuint(press * g1.z * deep), dummy);
        }
    }
}

// Contact from below (amendment 6): Fox's object-velocity draws (every moving animated model with its current bones)
// replayed with an orthographic camera looking up from under the ground (mgsvcs_ground.h ground_under_replay); each
// texel of t_under is one contact cell, holding the lowest moving surface above it. A surface within the contact height
// of the recorded ground presses the cell: true sole, hoof, tyre and body shapes, whatever the camera sees. A cell takes
// prints only after it was seen from below with nothing low over it (a tree trunk never is), as on screen.
[numthreads(8, 8, 1)]
void under_main(uint3 id : SV_DispatchThreadID)
{
    if (g8.x < 0.5)
    {
        return;
    }
    int2 cell = int2(g8.y, g8.z) + int2(id.xy);
    int2 t = cell & GMASK;
    uint m = u_meta[t];
    if ((m & M_TAG) != TagOf(cell))
    {
        return;
    }
    float d = t_under.Load(int3(id.xy, 0));
    if (d >= 1.0)
    {
        InterlockedOr(u_meta[t], M_UFREE);
        return;
    }
    if ((m & M_GND_KNOWN) == 0u)
    {
        return;   // ground never seen: no reference height
    }
    float h = g8.w + d * kUnderRange - u_ground[t];
    if (h > g3.z)
    {
        InterlockedOr(u_meta[t], M_UFREE);   // only high things over it (a canopy, a torso): free underneath
        return;
    }
    if ((m & M_UFREE) == 0u)
    {
        return;
    }
    // grass: anything low over the cell presses it (a 30 cm disc as on screen)
    if (g6.z > 0.5 && h > -g1.y)
    {
        float strength = 1.0 - 0.5 * saturate(h / max(g3.z, 0.01));
        [unroll]
        for (int dz = -2; dz <= 2; ++dz)
        {
            [unroll]
            for (int dx = -2; dx <= 2; ++dx)
            {
                float r = length(float2(dx, dz)) / 2.83;
                uint dummy;
                InterlockedMax(u_trample[(t + int2(dx, dz) * 3) & GMASK], asuint(strength * (1.0 - 0.6 * r)), dummy);
            }
        }
    }
    float cellSoft = (float)((m & M_SOFT) >> M_SOFT_SHIFT) / 7.0;
    if (cellSoft > 0.0 && h > -g1.y && h < g1.x)
    {
        float deep = (m & M_MUD) != 0u ? kMudDepth : 1.0;
        float press = saturate((g1.x - h) / (0.5 * g1.x)) * cellSoft;
        uint dummy;
        InterlockedMax(u_print[t], asuint(press * g1.z * deep), dummy);
    }
}

[numthreads(8, 8, 1)]
void cell_main(uint3 id : SV_DispatchThreadID)
{
    int2 t = int2(id.xy);
    uint m = u_meta[t];
    bool dyn = (m & (M_DYN_NOW | M_DYN_PREV)) != 0u;
    if ((m & M_GND_NOW) != 0u && (m & M_GND_KNOWN) != 0u && !dyn)
    {
        m |= M_FREE;
    }
    if ((m & M_GND_NOW) != 0u)
    {
        m |= M_GND_KNOWN;
    }
    m = (m & ~(M_DYN_PREV | M_DYN_NOW | M_GND_NOW)) | ((m & M_DYN_NOW) != 0u ? M_DYN_PREV : 0u);
    u_meta[t] = m;
    float pd = asfloat(u_print[t]);
    if (pd > 0.0)
    {
        pd *= exp(-g0.z / max(g1.w, 1.0));
        pd = pd < 1e-4 ? 0.0 : pd;
        u_print[t] = asuint(pd);
    }
    u_printF[t] = pd;
    // grass bend: the pressed grass rises again over g6.w seconds
    float tr = asfloat(u_trample[t]);
    if (tr > 0.0)
    {
        tr *= exp(-g0.z / max(g6.w, 1.0));
        tr = tr < 1e-3 ? 0.0 : tr;
        u_trample[t] = asuint(tr);
    }
    u_trampleF[t] = tr;
    if (pd > 0.0)
    {
        uint dummy;
        InterlockedMax(u_tiles[uint2(t) / TILE], 1u, dummy);
    }
}
#endif   // GROUND_CS

#if defined(GROUND_PS)
static const float kMudDarken = 0.8;    // mud prints: extra albedo multiplier at the bottom
static const float kRainDarken = 0.15;  // rain: up to this much darker in prints
// ---------------------------------------------------------------- decal
struct VsOut
{
    float4 pos : SV_Position;
};

VsOut vs_main(uint vid : SV_VertexID)
{
    VsOut o;
    float2 uv = float2((vid << 1) & 2, vid & 2);
    o.pos = float4(uv * float2(2.0, -2.0) + float2(-1.0, 1.0), 0.0, 1.0);
    return o;
}

struct PsOut
{
    float4 albedo : SV_Target0;
    float4 normal : SV_Target1;
};

float PrintAt(float2 xz)
{
    return t_printF.SampleLevel(s_linearWrap, xz / (g0.x * GN), 0);
}

// Smoothed print depth (4 taps, ~1 cell) and the surface height relative to the undisturbed ground:
// the print goes down, the rim (pushed-out material) comes up round it.
float HeightAt(float2 xz)
{
    float c = g0.x;
    float ds = 0.25 * (PrintAt(xz + float2(-0.6, -0.6) * c) + PrintAt(xz + float2(0.6, -0.6) * c) +
                       PrintAt(xz + float2(-0.6, 0.6) * c) + PrintAt(xz + float2(0.6, 0.6) * c));
    float dw = 0.0;
    [unroll]
    for (int k = 0; k < 8; ++k)
    {
        float a = k * 0.785398;
        dw += PrintAt(xz + float2(cos(a), sin(a)) * (3.0 * c));
    }
    dw *= 0.125;
    return -ds + g2.x * max(0.0, dw - ds);
}

bool TileActive(float2 xz)
{
    uint2 t = uint2(int2(floor(xz / g0.x)) & GMASK) / TILE;
    return t_tiles.Load(int3(t, 0)) != 0u;
}

PsOut ps_main(VsOut i)
{
    PsOut o;
    uint2 px = uint2(i.pos.xy);
    float d = t_depth.Load(int3(px, 0));
    bool dyn = d > 0.0 && t_objVel.Load(int3(px, 0)).r > 0.5;
    float4 alb = t_albedo.Load(int3(px, 0));
    float4 nrm = t_normal.Load(int3(px, 0));
    o.albedo = alb;
    o.normal = nrm;
    if (d <= 0.0)
    {
        discard;
    }
    float3 eye = Eye();
    float3 p = WorldFromDepth(i.pos.xy, d, eye);
    bool ground = StaticGround(px, d, dyn);
    int dbg = (int)g3.x;
    if (dbg == 3)
    {
        // ground test view: blue (hard, shallow prints) .. yellow (soft, full prints) = deformable ground, red = moving
        if (ground || dyn)
        {
            float sv = GroundSoftness(px, d, dyn);
            o.albedo.rgb = ground ? lerp(float3(0.15, 0.35, 1.0), float3(1.0, 0.85, 0.1), sv) : float3(1.0, 0.1, 0.1);
            return o;
        }
        discard;
    }
    if (!ground || any(abs(p.xz - eye.xz) > g0.y))
    {
        discard;
    }
    if (dbg == 2)
    {
        // contact-map view: blue = ground seen free (can take prints), green = something moving on it now
        int2 t = int2(floor(p.xz / g0.x)) & GMASK;
        uint m = t_metaR.Load(int3(t, 0));
        float3 c = (m & (M_DYN_NOW | M_DYN_PREV)) != 0u ? float3(0.1, 1.0, 0.1) :
                   (m & M_FREE) != 0u ? float3(0.15, 0.35, 1.0) : alb.rgb * 0.4;
        o.albedo.rgb = lerp(c, float3(1.0, 0.1, 0.1), saturate(PrintAt(p.xz) / max(g1.z, 1e-4)));
        return o;
    }
    if (!TileActive(p.xz) || g3.w < 0.5)
    {
        discard;
    }
    float h0 = HeightAt(p.xz);
    if (abs(h0) < 2e-4 && PrintAt(p.xz) < 1e-4)
    {
        discard;
    }

    // Fox's ground normal (world) at this pixel: the tangent plane the print is pressed into
    float3 nW = normalize(ViewDirToWorld(DecodeNormal(nrm.xyz)));
    nW = nW.y < 0.2 ? float3(0.0, 1.0, 0.0) : nW;

    // Parallax: walk the view ray below the ground plane until it meets the pressed surface, then read Fox's
    // albedo / normal where that ground point is on screen (the ground's own texture, seen through the print).
    float3 V = normalize(p - eye);
    float vDown = max(-dot(V, nW), 0.08);
    float2 hit = p.xz;
    int steps = (int)g2.w;
    if (steps > 0)
    {
        float maxDepth = g1.z * 1.5;
        float sMax = maxDepth / vDown;
        float sPrev = 0.0;
        [loop]
        for (int k = 1; k <= steps; ++k)
        {
            float s = sMax * k / steps;
            float3 q = p + V * s;
            float below = -vDown * s;            // ray height relative to the ground plane
            float hq = HeightAt(q.xz);
            if (below <= hq)
            {
                // refine once between the previous and this step
                float sm = 0.5 * (sPrev + s);
                float3 qm = p + V * sm;
                hit = (-vDown * sm <= HeightAt(qm.xz)) ? qm.xz : q.xz;
                break;
            }
            sPrev = s;
            hit = q.xz;
        }
    }
    float2 dxz = hit - p.xz;
    float3 g = p + float3(dxz.x, -(nW.x * dxz.x + nW.z * dxz.y) / nW.y, dxz.y);   // same point on Fox's ground plane
    float3 gp = PixelOfWorld(g, eye);
    float4 albH = alb;
    float4 nrmH = nrm;
    if (all(gp.xy >= 0.0) && all(gp.xy < g4.xy) && gp.z > 0.0)
    {
        uint2 q = uint2(gp.xy);
        float dq = t_depth.Load(int3(q, 0));
        float zq = dq > 0.0 ? g_projParam.z / (dq - g_projParam.w) : 0.0;
        if (dq > 0.0 && abs(zq - gp.z) < 0.02 * gp.z + 0.02 && StaticGround(q, dq, t_objVel.Load(int3(q, 0)).r > 0.5))
        {
            albH = t_albedo.Load(int3(q, 0));
            nrmH = t_normal.Load(int3(q, 0));
        }
    }

    // pressed surface: slope of the height field at the hit point, on top of Fox's (detail) normal there
    float e = g0.x;
    float hx = (HeightAt(hit + float2(e, 0.0)) - HeightAt(hit - float2(e, 0.0))) / (2.0 * e);
    float hz = (HeightAt(hit + float2(0.0, e)) - HeightAt(hit - float2(0.0, e))) / (2.0 * e);
    float3 nF = normalize(ViewDirToWorld(DecodeNormal(nrmH.xyz)));
    // tilt in the ground's tangent frame (x / z world axes projected on the plane)
    float3 tilt = -(float3(1.0, 0.0, 0.0) - nW * nW.x) * hx - (float3(0.0, 0.0, 1.0) - nW * nW.z) * hz;
    float3 nOut = normalize(nF + tilt * g2.y);
    float depthHere = saturate(PrintAt(hit) / max(g1.z, 1e-4));

    // mud (cell flag) and rain darken the pressed soil further (wet, compacted)
    int2 tc = int2(floor(hit / g0.x)) & GMASK;
    bool mudCell = (t_metaR.Load(int3(tc, 0)) & M_MUD) != 0u;
    float compact = g2.z * (mudCell ? kMudDarken : 1.0) * (1.0 - kRainDarken * g7.z);
    o.albedo = float4(albH.rgb * lerp(1.0, compact, depthHere), albH.a);
    o.normal = float4(EncodeNormal(WorldDirToView(nOut)), nrmH.a);
    if (dbg == 1)
    {
        o.albedo.rgb = lerp(o.albedo.rgb, float3(1.0, 0.1, 0.1), depthHere);
    }
    return o;
}
#endif   // GROUND_PS
