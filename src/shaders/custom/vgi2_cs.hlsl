// ADR-0068 V2 (2026-10-26): voxel GI v2, the voxel world owns the shade (plugin: mgsvcs_vgi2.h). Chosen offline in V0
// (tests/ref/ref_trace.cpp REF_VOXGI, tools/vgi_v0.py): a SURFACE CACHE per side of every 25 cm voxel cell (the game's finest
// voxel level; 50 cm sides placed half as much of a room right), lit like the offline lit grid and read at the pixel, the game's
// ambient replaced by it. No screen-space history: the cache averages in world space.
//
// Store (u/t, raw): an index per voxel slot (6 levels x 128 x 64 x 128 uints: 0 none, 0xFFFFFFFF being made, 0xFFFFFFFE pool
// full, else pool cell + 1) and a pool of cells (VG2_CELL bytes each, allocated the first time a pixel lands in a slot, kept for
// that toroidal slot and re-used when the window brings it a new world cell): header uint4 (slot, world tag, level, -), then 6
// sides of 8 uints (outward +x, -x, +y, -y, +z, -z):
//   s0 albedo rgb8 | pixel samples (count, 8 bits)          s4 light leaving, r | g (f16)
//   s1 point in the cell xyz8 | flags8 (1 sun from the map,  s5 light leaving, b | cache r (f16)
//      2 sun traced)                                          s6 cache g | b (f16)
//   s2 normal (oct 12 + 12) | sun visibility (8)            s7 -
//   s3 cache updates (8) | frame of the last update (24)
// Units: the cache = the side's ambient in Fox's diffuse-light units (the cosine mean of the light arriving: sky + bounce);
// light leaving = albedo x (sun + lamps + cache), what a ray that hits the side brings back (radiance).
//
// VGI2_INJECT  at the lighting combine: a quarter of the pixels a frame (2 x 2 jitter) write their side in every level holding
//              them: albedo, the point and the normal, averaged (a character, dynamic-only voxel, is not a surface here)
// VGI2_UPDATE  at the lighting combine: g_v0.y pool cells a frame, round-robin, one thread per side: sun visibility from the
//              game's shadow cascades at the side's point (kept when out of them; traced through the voxels when never seen in
//              them), the lamp memory's lamps (shadow rays through the voxels), g_v0.z cosine rays through the voxel world
//              (6 cm bricks on levels 0-1, as V0; a full cell's start on coarser levels): a hit brings the light leaving the side
//              it hit, an escape the sky's radiance (Fox's map turned back into radiance); blended in world space (tau g_v0.w s)
// VGI2_APPLY   at Fox's ambient pass: every pixel reads the cache of the sides around it (ambient cube by its normal, trilinear
//              over the 8 nearest cells of the finest level that has any): rgb = the ambient, a = coverage (0 = the game's)
//
// b2 cPSScene, b12 cVgi2 (below), b13 sizes (x, y half, z, w full); inject: t0 depth, t1 normal, t3 albedo, t4 / t5 occupancy
// static / dynamic, u0 index, u1 pool, u2 counter; update: t0 occupancy, t1 bricks, t2 empty blocks, t3 shadow atlas, t4 / t5 the
// per-frame layer's occupancy / empty blocks, t6 counter, t7 lamp memory, t9 sky map, s0 linear clamp, s1 the shadow's comparison
// sampler, b10 sky cPSObject, b11 sun cPSLight, u0 index, u1 pool; apply: t0 depth, t1 normal, t2 index, t3 pool, t4 / t5
// occupancy static / per-frame, u0 the light (rgba16f, full res).
// Guards (amendment 2, the offline check on snapshot 20261025_151836: the game's voxel world held only 44 % of the visible
// surfaces, and rays leaving a room through walls it lacks lit the room like outdoors): the rays stop at the per-frame layer too
// (what is drawn this frame, whatever its shader), and a pixel takes our light only where its own surface is in the voxel world
// (one of the 8 cells it reads is occupied); elsewhere the game's ambient stays.
#include "voxel_gi.hlsli"

#define VG2_CELL 208u
#define VG2_SIDE 32u
#define VG2_NONE 0u
#define VG2_BUSY 0xFFFFFFFFu
#define VG2_FULL 0xFFFFFFFEu

cbuffer cPSScene : register(b2)
{
    float4 g_scene[30];
};
cbuffer cVgi2 : register(b12)
{
    float4 g_v0;   // x frame, y pool cells a frame, z rays a side, w cache time constant (s)
    float4 g_v1;   // x frame time (s, smoothed), y first cell this frame, z sky scale, w strength
    float4 g_v2;   // x 1 = the shadow cascades are bound, y grey of surfaces never seen, z pool capacity (cells), w unused
    float4 g_v3;   // x lamp scale, y sun scale, z pixel jitter (0..3), w unused
};
cbuffer cMgsvcsGi : register(b13)
{
    float4 g_size;   // x, y half-res size, z, w full-res size
};

uint Vg2Tag(int3 w)
{
    const int3 lap = int3(w.x >> 7, w.y >> 6, w.z >> 7);   // log2 of 128, 64, 128
    return (uint)((lap.x + 512) & 1023) | ((uint)((lap.y + 512) & 1023) << 10) | ((uint)((lap.z + 512) & 1023) << 20) | (1u << 30);
}

uint Vg2PackRgb8(float3 c)
{
    const uint3 q = (uint3)(saturate(c) * 255.0 + 0.5);
    return q.x | (q.y << 8) | (q.z << 16);
}

float3 Vg2UnpackRgb8(uint v)
{
    return float3(v & 255u, (v >> 8) & 255u, (v >> 16) & 255u) / 255.0;
}

uint Vg2PackOct(float3 n)
{
    n /= abs(n.x) + abs(n.y) + abs(n.z) + 1e-9;
    float2 e = n.xy;
    if (n.z < 0.0)
    {
        e = (1.0 - abs(n.yx)) * float2(n.x >= 0.0 ? 1.0 : -1.0, n.y >= 0.0 ? 1.0 : -1.0);
    }
    const uint2 q = (uint2)(saturate(e * 0.5 + 0.5) * 4095.0 + 0.5);
    return q.x | (q.y << 12);
}

float3 Vg2UnpackOct(uint v)
{
    float2 e = float2(v & 4095u, (v >> 12) & 4095u) / 4095.0 * 2.0 - 1.0;
    float3 n = float3(e, 1.0 - abs(e.x) - abs(e.y));
    if (n.z < 0.0)
    {
        n.xy = (1.0 - abs(n.yx)) * float2(n.x >= 0.0 ? 1.0 : -1.0, n.y >= 0.0 ? 1.0 : -1.0);
    }
    return normalize(n + 1e-9);
}

// the side whose outward normal is n's main axis
uint Vg2Face(float3 n)
{
    const float3 a = abs(n);
    if (a.x >= a.y && a.x >= a.z)
    {
        return n.x >= 0.0 ? 0u : 1u;
    }
    return a.y >= a.z ? (n.y >= 0.0 ? 2u : 3u) : (n.z >= 0.0 ? 4u : 5u);
}

// pixel -> world position and Fox's G-buffer normal (as probe_apply_cs.hlsl)
void Vg2Pixel(int2 px, float d, Texture2D nrm, out float3 world, out float3 N)
{
    const float4 proj = g_scene[21];
    const float vz = proj.z / (d - proj.w);
    const float2 clip = float2((px.x + 0.5) / g_size.z * 2.0 - 1.0, 1.0 - (px.y + 0.5) / g_size.w * 2.0);
    const float3 v = float3((clip - g_scene[28].xy) * proj.xy * vz, vz);
    world = float3(dot(g_scene[8].xyz, v) + g_scene[8].w, dot(g_scene[9].xyz, v) + g_scene[9].w, dot(g_scene[10].xyz, v) + g_scene[10].w);
    const float3 enc = nrm.Load(int3(px, 0)).xyz;
    const float2 nxy = enc.xy * 2.0 - 1.0;
    const float nz = 2.0 * enc.z * enc.z - 1.0;
    const float k = 1.0 - nz * nz;
    const float2 n2 = (k * nxy) * rsqrt(max(dot(nxy, nxy) * k, 1e-12));
    const float3 nv = float3(n2, nz);
    N = normalize(float3(dot(g_scene[8].xyz, nv), dot(g_scene[9].xyz, nv), dot(g_scene[10].xyz, nv)) + 1e-6);
}

// ------------------------------------------------------------------------------------------------------------------ inject
#if VGI2_INJECT
Texture2D<float> g_depth : register(t0);
Texture2D g_normal : register(t1);
Texture2D g_albedo : register(t3);
ByteAddressBuffer g_occStatic : register(t4);
ByteAddressBuffer g_occDyn : register(t5);
RWByteAddressBuffer g_index : register(u0);
RWByteAddressBuffer g_pool : register(u1);
RWByteAddressBuffer g_counter : register(u2);

[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
    const uint j = (uint)g_v3.z;
    const int2 px = int2(id.xy) * 2 + int2(j & 1u, (j >> 1) & 1u);
    if (any(px >= int2(g_size.zw)))
    {
        return;
    }
    const float d = g_depth.Load(int3(px, 0));
    if (d <= 0.0)
    {
        return;
    }
    float3 world;
    float3 N;
    Vg2Pixel(px, d, g_normal, world, N);
    const float3 albedo = saturate(g_albedo.Load(int3(px, 0)).rgb);
    const float3 eye = g_scene[20].xyz;
    uint wDyn;
    g_occDyn.GetDimensions(wDyn);
    const uint f = Vg2Face(N);
    [loop]
    for (int L = 0; L < VG_LEVELS; ++L)
    {
        const float cell = kVgCell[L];
        const float3 gv = (world - VgOrigin(eye, L)) / cell;
        const int3 v = int3(floor(gv));
        if (!VgInside(v))
        {
            continue;
        }
        const int3 oc = VgOriginCell(eye, L);
        const uint slot = VgSlotIndex(v, L, oc);
        if (wDyn > 0u && VgBit(g_occDyn, slot) && !VgBit(g_occStatic, slot))
        {
            return;   // a character (or anything drawn only to the per-frame layer): not a surface of the world
        }
        uint idx = g_index.Load(slot * 4u);
        if (idx == VG2_NONE)
        {
            uint orig;
            g_index.InterlockedCompareExchange(slot * 4u, VG2_NONE, VG2_BUSY, orig);
            if (orig != VG2_NONE)
            {
                continue;   // another pixel is making it this frame
            }
            uint c;
            g_counter.InterlockedAdd(0u, 1u, c);
            idx = c < (uint)g_v2.z ? c + 1u : VG2_FULL;
            g_index.Store(slot * 4u, idx);
        }
        if (idx == VG2_BUSY || idx == VG2_FULL)
        {
            continue;
        }
        const uint base = (idx - 1u) * VG2_CELL;
        const uint tag = Vg2Tag(oc + v);
        const uint4 h = g_pool.Load4(base);
        if (h.x != slot || h.y != tag)
        {
            // a new world cell in this slot (or a fresh pool cell): its sides start empty
            g_pool.Store4(base, uint4(slot, tag, (uint)L, 0u));
            [unroll]
            for (uint k = 0; k < 6u; ++k)
            {
                g_pool.Store4(base + 16u + k * VG2_SIDE, uint4(0u, 0u, 0u, 0u));
                g_pool.Store4(base + 32u + k * VG2_SIDE, uint4(0u, 0u, 0u, 0u));
            }
        }
        const uint sa = base + 16u + f * VG2_SIDE;
        const uint3 s = g_pool.Load3(sa);
        const uint count = s.x >> 24;
        const float a = count == 0u ? 1.0 : max(1.0 / (float)(count + 1u), 0.05);
        const float3 off = saturate(gv - float3(v));
        const float3 nOld = count == 0u ? N : Vg2UnpackOct(s.z & 0xFFFFFFu);
        const float3 alb = lerp(Vg2UnpackRgb8(s.x), albedo, a);
        const float3 po = lerp(Vg2UnpackRgb8(s.y), off, a);
        const float3 nn = normalize(lerp(nOld, N, a) + 1e-6);
        g_pool.Store3(sa, uint3(Vg2PackRgb8(alb) | (min(count + 1u, 255u) << 24), Vg2PackRgb8(po) | (s.y & 0xFF000000u),
            Vg2PackOct(nn) | (s.z & 0xFF000000u)));
    }
}
#endif

// ------------------------------------------------------------------------------------------------------------------ update
#if VGI2_UPDATE
cbuffer cSkyObject : register(b10)
{
    float4 g_skyObj[13];   // Fox's cPSObject at its sky pass: [9].zw sky map rect scale
};
cbuffer cSunLight : register(b11)
{
    float4 g_light[9];     // Fox's cPSLight of the sun: [0] direction to the sun (view space), [1] colour, [6] / [8] shadow range
};
ByteAddressBuffer g_occ : register(t0);
ByteAddressBuffer g_brick : register(t1);
ByteAddressBuffer g_blk : register(t2);
Texture2D g_shadow : register(t3);
ByteAddressBuffer g_occDynR : register(t4);   // the per-frame layer (characters, and everything drawn with bone shaders)
ByteAddressBuffer g_blkDyn : register(t5);
ByteAddressBuffer g_counterR : register(t6);
ByteAddressBuffer g_lamps : register(t7);
Texture2D g_skyMap : register(t9);
SamplerState g_lin : register(s0);
SamplerComparisonState g_cmp : register(s1);
RWByteAddressBuffer g_index : register(u0);
RWByteAddressBuffer g_pool : register(u1);

#define LAMP_TABLE 128
#define LAMP_ENTRY 96
#define VG2_MAX_STEPS 512

float3 ToWorldDir(float3 v)
{
    return float3(dot(g_scene[8].xyz, v), dot(g_scene[9].xyz, v), dot(g_scene[10].xyz, v));
}

// world point -> view space (rows 8..10 hold view -> world)
float3 ToView(float3 w)
{
    const float3 t = w - float3(g_scene[8].w, g_scene[9].w, g_scene[10].w);
    return float3(g_scene[8].x * t.x + g_scene[9].x * t.y + g_scene[10].x * t.z, g_scene[8].y * t.x + g_scene[9].y * t.y +
        g_scene[10].y * t.z, g_scene[8].z * t.x + g_scene[9].z * t.y + g_scene[10].z * t.z);
}

// Fox's sky light for a surface facing world direction d (its sky map lookup takes a view-space normal)
float3 FoxSky(float3 d)
{
    const float3 v = float3(g_scene[8].x * d.x + g_scene[9].x * d.y + g_scene[10].x * d.z,
        g_scene[8].y * d.x + g_scene[9].y * d.y + g_scene[10].y * d.z,
        g_scene[8].z * d.x + g_scene[9].z * d.y + g_scene[10].z * d.z);
    const float r = sqrt(saturate(0.5 * v.z + 0.5));
    const float l = length(v.xy);
    const float2 dir = l > 1e-6 ? v.xy / l : float2(1.0, 0.0);
    const float2 uv = (-dir * r * 0.40625 + 0.5) * g_skyObj[9].zw;
    return g_skyMap.SampleLevel(g_lin, uv, 0).xyz;
}

// the sky's radiance toward d from Fox's irradiance map (probe_update_cs.hlsl SkyRadiance, FINDINGS 2026-10-25)
float3 SkyRadiance(float3 d, float3 e0)
{
    const float3 a = FoxSky(d);
    const float3 b = FoxSky(-d);
    return max(2.0 * (a + b) + 0.75 * (a - b) - 3.0 * e0, 0.0);
}

uint Hash(uint x)
{
    x ^= x >> 16;
    x *= 0x7feb352du;
    x ^= x >> 15;
    x *= 0x846ca68bu;
    x ^= x >> 16;
    return x;
}

// --- the voxel world, as probe_update_cs.hlsl PgTrace: occupancy (static layer), 6 cm bricks on levels 0-1 (an occupied cell
// without brick bits is solid), empty 4 x 4 x 4 blocks jumped ---
float NextT(float t, float gc, int c, int s, float dc, float cell)
{
    if (abs(dc) < 1e-9)
    {
        return 1e30;
    }
    return t + ((float)(c + (s > 0 ? 1 : 0)) - gc) * cell / dc;
}

// skipFirst: the cell the ray starts in never stops it (V0's rule for rays leaving a surface: its own cell and its 6 cm pieces
// next to the surface would, on bumpy ground and at relief the voxel copy does not have)
bool Vg2Trace(float3 o, float3 d, float tMax, bool skipFirst, out float tHit, out int lHit)
{
    const float3 eye = g_scene[20].xyz;
    const int3 dims = int3(VG_DIMX, VG_DIMY, VG_DIMZ);
    const int3 s = int3(d.x >= 0.0 ? 1 : -1, d.y >= 0.0 ? 1 : -1, d.z >= 0.0 ? 1 : -1);
    const float3 ad = abs(d);
    tHit = 1e5;
    lHit = -1;
    float t = 0.0;
    int L = 0;
    [loop]
    while (L < VG_LEVELS)
    {
        const float3 g0 = (o - VgOrigin(eye, L)) / kVgCell[L];
        if (all(g0 >= 0.0) && all(g0 < VgDims()))
        {
            break;
        }
        ++L;
    }
    int steps = 0;
    bool first = skipFirst;
    [loop]
    while (L < VG_LEVELS && steps < VG2_MAX_STEPS && t < tMax)
    {
        const float cell = kVgCell[L];
        const float3 org = VgOrigin(eye, L);
        const int3 oc = VgOriginCell(eye, L);
        const float3 dt = float3(ad.x > 1e-9 ? cell / ad.x : 1e30, ad.y > 1e-9 ? cell / ad.y : 1e30, ad.z > 1e-9 ? cell / ad.z : 1e30);
        float3 g = (o + d * t - org) / cell;
        int3 c = clamp(int3(floor(g)), int3(0, 0, 0), dims - 1);
        float tx = NextT(t, g.x, c.x, s.x, d.x, cell);
        float ty = NextT(t, g.y, c.y, s.y, d.y, cell);
        float tz = NextT(t, g.z, c.z, s.z, d.z, cell);
        bool leave = false;
        [loop]
        for (; steps < VG2_MAX_STEPS && !leave && t < tMax; ++steps)
        {
            const int3 bw = (oc + c) >> 2;
            const int3 sb = bw & int3(VG_DIMX / 4 - 1, VG_DIMY / 4 - 1, VG_DIMZ / 4 - 1);
            const uint bidx = (uint)L * 16384u + (uint)((sb.z * (VG_DIMY / 4) + sb.y) * (VG_DIMX / 4) + sb.x);
            if ((((g_blk.Load((bidx >> 5) * 4u) | g_blkDyn.Load((bidx >> 5) * 4u)) >> (bidx & 31u)) & 1u) == 0u)
            {
                const int3 bmin = bw * 4 - oc;
                const float3 face = org + float3(bmin + int3(s.x > 0 ? 4 : 0, s.y > 0 ? 4 : 0, s.z > 0 ? 4 : 0)) * cell;
                const float ex = ad.x > 1e-9 ? (face.x - o.x) / d.x : 1e30;
                const float ey = ad.y > 1e-9 ? (face.y - o.y) / d.y : 1e30;
                const float ez = ad.z > 1e-9 ? (face.z - o.z) / d.z : 1e30;
                const float te = min(ex, min(ey, ez));
                const int axis = (ex <= ey && ex <= ez) ? 0 : (ey <= ez ? 1 : 2);
                t = max(te, t);
                const float3 g2 = (o + d * t - org) / cell;
                int3 c2 = clamp(int3(floor(g2)), int3(0, 0, 0), dims - 1);
                if (axis == 0)
                {
                    c2.x = s.x > 0 ? bmin.x + 4 : bmin.x - 1;
                }
                else if (axis == 1)
                {
                    c2.y = s.y > 0 ? bmin.y + 4 : bmin.y - 1;
                }
                else
                {
                    c2.z = s.z > 0 ? bmin.z + 4 : bmin.z - 1;
                }
                c = c2;
                first = false;
                tx = NextT(t, g2.x, c.x, s.x, d.x, cell);
                ty = NextT(t, g2.y, c.y, s.y, d.y, cell);
                tz = NextT(t, g2.z, c.z, s.z, d.z, cell);
                leave = any(c < 0) || any(c >= dims);
                continue;
            }
            const uint idx = VgSlotIndex(c, L, oc);
            const bool occS = ((g_occ.Load((idx >> 5) * 4u) >> (idx & 31u)) & 1u) != 0u;
            if (!first && (occS || ((g_occDynR.Load((idx >> 5) * 4u) >> (idx & 31u)) & 1u) != 0u))
            {
                bool solid = true;
                float hitT = t;
                if (L < 2 && occS)   // bricks belong to the static layer; a per-frame cell is solid
                {
                    const uint2 sbits = g_brick.Load2(idx * 8u);
                    if ((sbits.x | sbits.y) != 0u)
                    {
                        const float sc = 0.25 * cell;
                        const float texit = min(tx, min(ty, tz));
                        const float3 sv = (o + d * t - (org + float3(c) * cell)) / sc;
                        int3 b = clamp(int3(floor(sv)), int3(0, 0, 0), int3(3, 3, 3));
                        float ux = NextT(t, sv.x, b.x, s.x, d.x, sc);
                        float uy = NextT(t, sv.y, b.y, s.y, d.y, sc);
                        float uz = NextT(t, sv.z, b.z, s.z, d.z, sc);
                        const float3 du = dt * 0.25;
                        float tc = t;
                        solid = false;
                        [loop]
                        for (int k = 0; k < 10; ++k)
                        {
                            const uint bit = (uint)((b.z * 4 + b.y) * 4 + b.x);
                            if ((((bit < 32u ? sbits.x : sbits.y) >> (bit & 31u)) & 1u) != 0u)
                            {
                                solid = true;
                                hitT = tc;
                                break;
                            }
                            if (ux < uy && ux < uz)
                            {
                                tc = ux;
                                ux += du.x;
                                b.x += s.x;
                            }
                            else if (uy < uz)
                            {
                                tc = uy;
                                uy += du.y;
                                b.y += s.y;
                            }
                            else
                            {
                                tc = uz;
                                uz += du.z;
                                b.z += s.z;
                            }
                            if (any(b < 0) || any(b > 3) || tc > texit + 1e-6)
                            {
                                break;
                            }
                        }
                    }
                }
                if (solid)
                {
                    tHit = hitT;
                    lHit = L;
                    return hitT < tMax;
                }
            }
            first = false;
            if (tx < ty && tx < tz)
            {
                t = tx;
                tx += dt.x;
                c.x += s.x;
                leave = c.x < 0 || c.x >= VG_DIMX;
            }
            else if (ty < tz)
            {
                t = ty;
                ty += dt.y;
                c.y += s.y;
                leave = c.y < 0 || c.y >= VG_DIMY;
            }
            else
            {
                t = tz;
                tz += dt.z;
                c.z += s.z;
                leave = c.z < 0 || c.z >= VG_DIMZ;
            }
        }
        ++L;
    }
    return false;
}

// the pool cell of the window cell c of level L, 0 when there is none (or it holds another world cell)
uint Vg2CellAt(int3 c, int L)
{
    if (!VgInside(c))
    {
        return 0u;
    }
    const int3 oc = VgOriginCell(g_scene[20].xyz, L);
    const uint slot = VgSlotIndex(c, L, oc);
    const uint idx = g_index.Load(slot * 4u);
    if (idx == VG2_NONE || idx >= VG2_FULL)
    {
        return 0u;
    }
    const uint base = (idx - 1u) * VG2_CELL;
    const uint2 h = g_pool.Load2(base);
    return (h.x == slot && h.y == Vg2Tag(oc + c)) ? idx : 0u;
}

// light leaving the surface a ray hit near p (just before the hit, in level L): the sides of the hit cell facing the ray, else
// those of the cell the ray came through (the surface's pixels may have landed there). found = 0 when none holds a surface.
float3 Vg2HitLight(float3 p, float3 d, int L, out bool found)
{
    found = false;
    const float3 eye = g_scene[20].xyz;
    const float cell = kVgCell[L];
    const uint3 fc = uint3(d.x > 0.0 ? 1u : 0u, d.y > 0.0 ? 3u : 2u, d.z > 0.0 ? 5u : 4u);   // the sides facing back along d
    const float3 ad = abs(d);
    // the axes by how much the ray runs along them (the side it most likely entered first)
    const uint3 order = ad.x >= ad.y ? (ad.x >= ad.z ? (ad.y >= ad.z ? uint3(0, 1, 2) : uint3(0, 2, 1)) : uint3(2, 0, 1)) :
        (ad.y >= ad.z ? (ad.x >= ad.z ? uint3(1, 0, 2) : uint3(1, 2, 0)) : uint3(2, 1, 0));
    float3 light = 0.0;
    [unroll]
    for (int tryCell = 0; tryCell < 2; ++tryCell)
    {
        const float3 q = p + d * (tryCell == 0 ? 0.02 * cell : -0.5 * cell);
        const int3 c = int3(floor((q - VgOrigin(eye, L)) / cell));
        const uint idx = found ? 0u : Vg2CellAt(c, L);
        if (idx != 0u)
        {
            const uint base = (idx - 1u) * VG2_CELL + 16u;
            [unroll]
            for (int k = 0; k < 3; ++k)
            {
                const uint ax = k == 0 ? order.x : (k == 1 ? order.y : order.z);
                const uint f = ax == 0u ? fc.x : (ax == 1u ? fc.y : fc.z);
                const uint sa = base + f * VG2_SIDE;
                if (!found && (g_pool.Load(sa) >> 24) != 0u)
                {
                    const uint2 l = g_pool.Load2(sa + 16u);
                    light = f16tof32(uint3(l.x & 65535u, l.x >> 16, l.y & 65535u));
                    found = true;
                }
            }
        }
    }
    return light;
}

// --- Fox's sun shadow (as atmo_fog_cs.hlsl), with a test for points outside every cascade ---
float4 PickCascade(float3 shadowPos, float res, out bool inside)
{
    const float uvArea = 1.0 - 8.0 / res;
    const float area = uvArea * uvArea;
    const float shadowDepth = g_scene[16].w;
    const float4 lv1 = float4(g_scene[16].x, g_scene[17].x, g_scene[18].x, g_scene[19].x);
    const float4 lv2 = float4(g_scene[16].y, g_scene[17].y, g_scene[18].y, g_scene[19].y);
    const float4 lv3 = float4(g_scene[16].z, g_scene[17].z, g_scene[18].z, g_scene[19].z);
    float4 p0 = float4(shadowPos, 0.0);
    float4 p1 = float4(lv1.xyz + shadowPos * lv1.w, 1.0);
    float4 p2 = float4(lv2.xyz + shadowPos * lv2.w, 2.0);
    float4 p3 = float4(lv3.xyz + shadowPos * lv3.w, 3.0);
    p0.z = shadowDepth * (p0.z + 1.0);
    p1.z = shadowDepth * (p1.z + 1.0);
    p2.z = shadowDepth * (p2.z + 1.0);
    p3.z = shadowDepth * (p3.z + 1.0);
    const float in0 = (area >= p0.x * p0.x && area >= p0.y * p0.y && p0.z >= 0.0) ? 1.0 : 0.0;
    const float in1 = (area >= p1.x * p1.x && area >= p1.y * p1.y && p1.z >= 0.0) ? 1.0 : 0.0;
    const float in2 = (area >= p2.x * p2.x && area >= p2.y * p2.y && p2.z >= 0.0) ? 1.0 : 0.0;
    const float in3 = (area >= p3.x * p3.x && area >= p3.y * p3.y && p3.z >= 0.0 && p3.z <= 1.0) ? 1.0 : 0.0;
    const float mask0 = in0;
    const float hit0 = 1.0 - mask0;
    const float mask1 = in1 * hit0;
    const float hit1 = (1.0 - mask1) * hit0;
    const float mask2 = hit1 * in2;
    const float hit2 = hit1 * (1.0 - mask2);
    inside = (in0 + in1 + in2 + in3) > 0.5;
    const float4 r = p0 * mask0 + p1 * mask1 + p2 * mask2 + p3 * hit2;
    return float4(r.w, r.x, r.y, max(r.z, 0.000001));
}

float2 CascadeAtlasUv(float level, float2 clipXY, float halfPix)
{
    float2 uv = clipXY * 0.5 + 0.5;
    uv.y = 1.0 - uv.y;
    uv *= 0.5;
    uv = min(uv, 1.0 - halfPix * 2.0);
    const float oy = saturate(level - 1.0);
    return uv + float2(level * 0.5 - oy, oy * 0.5) + halfPix;
}

// the sun's visibility at world point w from the game's shadow map; false where the map does not cover it (outside every
// cascade, or past the shadow range where the game itself fades to unshadowed)
bool SunFromMap(float3 w, out float vis)
{
    vis = 1.0;
    if (g_v2.x < 0.5)
    {
        return false;
    }
    const float3 p = ToView(w);
    const float3 baseV = p - float3(0.0, 0.0, g_light[8].x);
    const float lenStart = max(length(baseV) - g_light[8].y, 0.0);
    float range = saturate(lenStart * g_light[6].x) * (baseV.z >= 0.0 ? 1.0 : 0.0);
    range *= range;
    if (range >= 0.999)
    {
        return false;
    }
    const float res = max(g_scene[29].x, 64.0);
    const float4 vp4 = float4(p, 1.0);
    const float3 sp = float3(dot(vp4, g_scene[12]), dot(vp4, g_scene[13]), dot(vp4, g_scene[14]));
    bool inside;
    const float4 cas = PickCascade(sp, res, inside);
    if (!inside)
    {
        return false;
    }
    const float2 uv = CascadeAtlasUv(cas.x, cas.yz, 0.5 / res);
    const float lit = 1.0 - g_shadow.SampleCmpLevelZero(g_cmp, uv, cas.w);
    vis = lit + (1.0 - lit) * range;
    return true;
}

groupshared float3 gs_axis[6];

[numthreads(64, 1, 1)]
void main(uint3 id : SV_DispatchThreadID, uint3 tid : SV_GroupThreadID)
{
    if (tid.x < 6u)
    {
        const uint k = tid.x;   // the sky map along the 6 axes: its band 0 for SkyRadiance
        gs_axis[k] = FoxSky(float3(k == 0u ? 1.0 : (k == 1u ? -1.0 : 0.0), k == 2u ? 1.0 : (k == 3u ? -1.0 : 0.0),
            k == 4u ? 1.0 : (k == 5u ? -1.0 : 0.0)));
    }
    GroupMemoryBarrierWithGroupSync();
    const float3 e0 = (gs_axis[0] + gs_axis[1] + gs_axis[2] + gs_axis[3] + gs_axis[4] + gs_axis[5]) * (1.0 / 6.0);
    const uint used = min(g_counterR.Load(0u), (uint)g_v2.z);
    const uint local = id.x / 6u;
    const uint f = id.x % 6u;
    if (used == 0u || local >= (uint)g_v0.y || local >= used)
    {
        return;
    }
    const uint cellIdx = ((uint)g_v1.y + local) % used;
    const uint base = cellIdx * VG2_CELL;
    const uint4 h = g_pool.Load4(base);
    if (h.y == 0u)
    {
        return;
    }
    const int L = (int)h.z;
    const float3 eye = g_scene[20].xyz;
    const int3 oc = VgOriginCell(eye, L);
    const uint sl = h.x - (uint)L * VG_COUNT;
    const int3 s3 = int3(sl % VG_DIMX, (sl / VG_DIMX) % VG_DIMY, sl / (VG_DIMX * VG_DIMY));
    const int3 v = (s3 - oc) & int3(VG_DIMX - 1, VG_DIMY - 1, VG_DIMZ - 1);
    if (Vg2Tag(oc + v) != h.y)
    {
        return;   // the window moved on: this slot holds another world cell now (re-made when a pixel lands there)
    }
    const uint sa = base + 16u + f * VG2_SIDE;
    const uint4 s = g_pool.Load4(sa);
    const uint4 s2 = g_pool.Load4(sa + 16u);
    if ((s.x >> 24) == 0u)
    {
        return;
    }
    const float cell = kVgCell[L];
    const float3 albedo = Vg2UnpackRgb8(s.x);
    const float3 P = VgOrigin(eye, L) + (float3(v) + Vg2UnpackRgb8(s.y)) * cell;
    const float3 N = Vg2UnpackOct(s.z & 0xFFFFFFu);
    uint flags = s.y >> 24;
    float sunVis = (float)(s.z >> 24) / 255.0;
    const float exposure = g_scene[23].z;
    const uint seed = Hash(cellIdx * 6u + f + 0x9E3779B9u * ((uint)g_v0.x + 1u));

    // sun (or moon)
    float3 D = 0.0;
    const float3 Ls = normalize(ToWorldDir(g_light[0].xyz) + 1e-6);
    const float ndl = dot(N, Ls);
    if (ndl > 0.0 && g_v3.y > 0.0)
    {
        float vm;
        if (SunFromMap(P + N * 0.1, vm))
        {
            sunVis = (flags & 1u) != 0u ? lerp(sunVis, vm, 0.3) : vm;   // random points over frames: an area average
            flags |= 1u;
        }
        else if ((flags & 3u) == 0u)
        {
            float tH;
            int lH;
            const float start = (L < 2 ? 0.33 : 1.0) * cell;
            sunVis = Vg2Trace(P + N * start, Ls, 2000.0, L >= 2, tH, lH) ? 0.0 : 1.0;   // V0: no skip where bricks are marched
            flags |= 2u;
        }
        D += exposure * g_light[1].xyz * ndl * sunVis * g_v3.y;
    }
    // lamps from the lamp memory (voxel_light_cs.hlsl's rules), shadow rays through the voxel world
    if (g_v3.x > 0.0)
    {
        [loop]
        for (int i = 0; i < LAMP_TABLE; ++i)
        {
            const uint b = (uint)i * LAMP_ENTRY;
            const float4 cr = asfloat(g_lamps.Load4(b + 16));
            if (dot(cr.xyz, 1.0) <= 0.0)
            {
                continue;
            }
            const float4 pt = asfloat(g_lamps.Load4(b));
            const int type = (int)pt.w;
            const float4 p6 = asfloat(g_lamps.Load4(b + 48));
            const float4 p7 = asfloat(g_lamps.Load4(b + 64));
            const float3 toL = pt.xyz - P;
            const float len = length(toL);
            const float3 Ld = toL / max(len, 1e-4);
            const float l2 = max(len * len, 1e-4);
            float att;
            if (type == 0)
            {
                const float dd = len + p6.x;
                const float d2 = dd * dd;
                att = 1.0 / d2 - d2 * p6.w;
            }
            else if (type == 1)
            {
                att = 1.0 / l2 - l2 * p6.w;
            }
            else
            {
                float q = l2 * l2;
                q = q * q;
                q = q * q;
                att = (1.0 - q * p6.z) / l2;
            }
            att = clamp(att, 0.0, 100.0);
            if (type == 1 || type == 2)
            {
                const float3 sd = normalize(asfloat(g_lamps.Load3(b + 32)) + 1e-6);
                att *= pow(saturate((dot(sd, -Ld) - p7.x) * p7.y), max(p7.z, 1e-3));
            }
            const float nl = saturate(dot(N, Ld));
            if (att * nl * dot(cr.xyz, 1.0) < 1e-5)
            {
                continue;
            }
            const float4 spl = asfloat(g_lamps.Load4(b + 80));   // the shadow target lifted out of the lamp's housing
            const float3 tgt = spl.w > 0.0 ? spl.xyz : pt.xyz;
            const float3 o = P + N * (L < 2 ? 0.33 : 1.0) * cell;
            const float3 toS = tgt - o;
            const float lenS = length(toS);
            float tH;
            int lH;
            const float vis = Vg2Trace(o, toS / max(lenS, 1e-4), max(lenS - 0.5, 0.0), true, tH, lH) ? 0.0 : 1.0;
            D += exposure * cr.xyz * att * nl * vis * cr.w * g_v3.x;
        }
    }
    // sky + bounce: cosine rays through the voxel world
    const float3 up = abs(N.y) < 0.95 ? float3(0.0, 1.0, 0.0) : float3(1.0, 0.0, 0.0);
    const float3 T1 = normalize(cross(up, N));
    const float3 T2 = cross(N, T1);
    const float3 o = P + N * ((L < 2 ? 0.33 : 1.0) * cell);
    const uint nr = max((uint)g_v0.z, 1u);
    const float3 eiOld = f16tof32(uint3(s2.y >> 16, s2.z & 65535u, s2.z >> 16));
    float3 acc = 0.0;
    [loop]
    for (uint r = 0; r < nr; ++r)
    {
        const uint h1 = Hash(seed + r * 0x68E31DA4u);
        const uint h2 = Hash(h1 ^ 0xB5297A4Du);
        const float u1 = (float)(h1 >> 8) * (1.0 / 16777216.0);
        const float u2 = (float)(h2 >> 8) * (1.0 / 16777216.0);
        const float rr = sqrt(u1);
        const float ph = 6.2831853 * u2;
        const float3 d = normalize(T1 * (rr * cos(ph)) + T2 * (rr * sin(ph)) + N * sqrt(max(1.0 - u1, 0.0)));
        float tH;
        int lH;
        if (!Vg2Trace(o, d, 1e5, true, tH, lH))
        {
            acc += SkyRadiance(d, e0) * g_v1.z;
            continue;
        }
        bool found;
        const float3 hl = Vg2HitLight(o + d * max(tH - 0.01 * kVgCell[lH], 0.0), d, lH, found);
        acc += found ? hl : g_v2.y * eiOld;   // a surface never seen: grey in about the light around here
    }
    float3 smp = acc / (float)nr;
    smp = all(smp == smp) && all(smp < 6e4) ? max(smp, 0.0) : eiOld;
    // world-space blend: a new side averages its first updates evenly, then tau whatever the frame rate and the update rate
    const uint nUp = s.w & 255u;
    const uint last = s.w >> 8;
    const uint frame = (uint)g_v0.x & 0xFFFFFFu;
    const float since = (float)((frame - last) & 0xFFFFFFu) * g_v1.x;
    const float a = nUp == 0u ? 1.0 : max(1.0 / (float)(nUp + 1u), 1.0 - exp(-since / max(g_v0.w, 0.05)));
    const float3 ei = max(lerp(eiOld, smp, a), 0.0);
    const float3 Lo = albedo * (D + ei);
    const uint3 lq = f32tof16(min(Lo, 60000.0));
    const uint3 eq = f32tof16(min(ei, 60000.0));
    g_pool.Store4(sa + 4u, uint4((s.y & 0xFFFFFFu) | (flags << 24), (s.z & 0xFFFFFFu) | ((uint)(saturate(sunVis) * 255.0 + 0.5) << 24),
        min(nUp + 1u, 255u) | (frame << 8), lq.x | (lq.y << 16)));
    g_pool.Store2(sa + 20u, uint2(lq.z | (eq.x << 16), eq.y | (eq.z << 16)));
}
#endif

// ------------------------------------------------------------------------------------------------------------------- apply
#if VGI2_APPLY
Texture2D<float> g_depth : register(t0);
Texture2D g_normal : register(t1);
ByteAddressBuffer g_index : register(t2);
ByteAddressBuffer g_pool : register(t3);
ByteAddressBuffer g_occA : register(t4);
ByteAddressBuffer g_occDynA : register(t5);
RWTexture2D<float4> g_out : register(u0);

[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
    if (any(id.xy >= uint2(g_size.zw)))
    {
        return;
    }
    const int2 px = int2(id.xy);
    const float d = g_depth.Load(int3(px, 0));
    float4 o = float4(0.0, 0.0, 0.0, 0.0);
    if (d > 0.0)
    {
        float3 world;
        float3 N;
        Vg2Pixel(px, d, g_normal, world, N);
        const float3 eye = g_scene[20].xyz;
        const float3 n2 = N * N;
        const uint3 fc = uint3(N.x >= 0.0 ? 0u : 1u, N.y >= 0.0 ? 2u : 3u, N.z >= 0.0 ? 4u : 5u);
        [loop]
        for (int L = 0; L < VG_LEVELS; ++L)
        {
            const float cell = kVgCell[L];
            const float3 gq = (world - VgOrigin(eye, L)) / cell;
            if (any(gq < 1.0) || any(gq > VgDims() - 1.0))
            {
                continue;
            }
            const int3 oc = VgOriginCell(eye, L);
            const float3 q = gq - 0.5;
            const int3 c0 = int3(floor(q));
            const float3 fr = q - float3(c0);
            float3 sum = 0.0;
            float ws = 0.0;
            bool known = false;   // the pixel's surface is in the voxel world here
            [loop]
            for (int i = 0; i < 8; ++i)
            {
                const int3 oo = int3(i & 1, (i >> 1) & 1, i >> 2);
                const int3 c = c0 + oo;
                const uint slot = VgSlotIndex(c, L, oc);
                known = known || VgBit(g_occA, slot) || VgBit(g_occDynA, slot);
                const uint idx = g_index.Load(slot * 4u);
                if (idx == VG2_NONE || idx >= VG2_FULL)
                {
                    continue;
                }
                const uint base = (idx - 1u) * VG2_CELL;
                const uint2 h = g_pool.Load2(base);
                if (h.x != slot || h.y != Vg2Tag(oc + c))
                {
                    continue;
                }
                const float wt = (oo.x ? fr.x : 1.0 - fr.x) * (oo.y ? fr.y : 1.0 - fr.y) * (oo.z ? fr.z : 1.0 - fr.z);
                [unroll]
                for (int ax = 0; ax < 3; ++ax)
                {
                    const float w2 = ax == 0 ? n2.x : (ax == 1 ? n2.y : n2.z);
                    if (w2 < 1e-3)
                    {
                        continue;
                    }
                    const uint sa = base + 16u + (ax == 0 ? fc.x : (ax == 1 ? fc.y : fc.z)) * VG2_SIDE;
                    const uint s3 = g_pool.Load(sa + 12u);
                    if ((s3 & 255u) == 0u)
                    {
                        continue;   // a side not lit yet
                    }
                    const uint2 e = g_pool.Load2(sa + 20u);
                    sum += f16tof32(uint3(e.x >> 16, e.y & 65535u, e.y >> 16)) * (wt * w2);
                    ws += wt * w2;
                }
            }
            if (ws > 0.02)
            {
                const float3 E = sum / ws * g_v1.w;
                o = all(E == E) && known ? float4(max(E, 0.0), saturate(ws * 8.0)) : float4(0.0, 0.0, 0.0, 0.0);
                if (g_v2.w > 0.5)
                {
                    o.a = 10.0 + (float)L + saturate(ws);   // diagnosis (offline harness only): the level read + its weight
                }
                break;
            }
        }
    }
    g_out[px] = o;
}
#endif
