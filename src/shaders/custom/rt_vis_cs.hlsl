// Hardware ray tracing (ADR-0042): per half-res pixel, inline ray queries (DXR 1.1) on the plugin's own D3D12 device against
// this frame's triangles (stream-out of the G-buffer draws, world - E; w = 1 for sun-shadow casters).
//   sky rays: cosine-weighted around the shading normal, mirrored above the geometric normal, closest hit; every triangle
//             blocks. A ray that escapes brings sky (bent normal + visibility); a ray that lands on a surface visible in this
//             frame brings the light leaving it (bounce: albedo x Fox's diffuse light, rt_rad_cs.hlsl); a ray that lands
//             somewhere not visible reads the light memory (below); only what was never seen is counted, and the resolve
//             estimates that share.
//   light memory (ADR-0044 B1 fix, after the human saw the tarp go dark when the sunlit ground left the screen): a world-space
//             hash grid (u2) of the light leaving surfaces, written every pass by every visible pixel (cells 0.25 m near the
//             camera, doubling with distance; one entry per cell and facing axis; blended 30 % per write) and read by rays
//             that land off screen. Same idea as NVIDIA's spatially hashed radiance cache (SHaRC). Entries older than ~30 s
//             are ignored.
//   sun rays: toward the sun (or moon) inside a small cone (soft edges); only casters block (w = 1: static one-sided geometry).
//             Leaves / grass cards and characters keep Fox's shadow-map shadows.
//   lamp rays: the (up to) 4 lamps of the lamp memory (voxel_lamps_cs.hlsl) that light the point most, one shadow ray set each
//             toward where the light leaves its housing; only casters block. The lamp pass (local_light_ps.hlsl) finds its own
//             lamp among the 4 and keeps the darker of this and its screen-space / voxel shadow.
// Compiled with dxc (cs_6_5) by tools/build_plugin.bat into mgsvcs_shaders/rt_vis_cs.cso; the root signature is built in code
// (mgsvcs_rt.h): t0 TLAS, t1 positions, t2 normals, t3 vertices (flags), t4 radiance, t5 lamp memory, t6 persistent world
// vertices, u0 output, u1 lamp output, u2 light memory, b0 constants. TLAS instance 0 = this frame's triangles, instance 1 = the persistent world
// (rt_world_cs.hlsl: static triangles kept while off screen). Vertex flag w: 1 one-sided static (blocks every ray), 2 two-sided
// static (leaf / grass cards: each ray that crosses one is blocked with probability g_leaf, a stand-in for the texture cut-out
// until the ray tracer reads Fox's leaf textures), 3 skinned characters (block sky rays; sun / lamp rays only with g_charCast).
//
// Output (uint4, two halves each): x = bent normal (octahedral), y = (sky visibility, -1 = sky pixel; sun visibility, -1 = not
// traced), z = (bounce r, g), w = (bounce b, share of rays that landed out of view).
// Lamp output (uint2): x = 4 lamp-memory slots (8 bits each, 255 = none), y = their visibility (8 bits each, 255 = fully lit).
// RT stage R1 (g_reflOn): the lamp output's spare zw carry the reflection ray: z = (r, g), w = (b, a) half, rgb = the light of
// the surface the mirror ray (spread by the roughness) landed on, a = 1 when that surface is known (seen this frame or in the
// light memory), 0 = a miss or an unknown surface (the game's own sky reflection stays). Roughness comes in g_rad.w (rt_rad_cs).

RaytracingAccelerationStructure g_scene : register(t0);
StructuredBuffer<float4> g_pos : register(t1);   // world - E, w = distance (0 = sky); extra row g_h: camera + sun (rt_prep_cs)
StructuredBuffer<float4> g_nrm : register(t2);   // octahedral shading normal xy, geometric normal zw
StructuredBuffer<float4> g_vb : register(t3);    // triangle vertices (xyz world - E, w = casts sun shadows)
StructuredBuffer<float4> g_rad : register(t4);   // light leaving each visible surface (same grid as g_pos)
StructuredBuffer<float4> g_lamps : register(t5); // lamp memory: 128 entries x 6 float4 (world space, voxel_lamps_cs.hlsl)
StructuredBuffer<float4> g_tab : register(t6);   // persistent ray world vertices (rt_world_cs.hlsl): TLAS instance 1
RWStructuredBuffer<uint4> g_out : register(u0);
RWStructuredBuffer<uint4> g_outLamp : register(u1);   // xy used (zw 0: shareable format)
RWStructuredBuffer<uint4> g_cache : register(u2);     // light memory: x key (0 = empty), y (r, g) half, z (b, 0) half, w pass
StructuredBuffer<float4> g_terr : register(t8);       // terrain heightfield around the camera (rt_terrain_cs.hlsl): 128 float4 a row

cbuffer Params : register(b0)
{
    uint g_pitch;   // texels per row of the buffers
    uint g_w;
    uint g_h;
    uint g_rays;
    uint g_seed;
    uint g_sunRays;    // bits 0..7: sun rays per pixel (0 = none); bits 8..19: traced only from this distance (m; R2a far
                       // shadows); bit 28: the sun rays' own leaf share (bits 20..27, x 255) and steady samples (RaySunSteady);
                       // bit 29: bone-weighted draws cast them (CasterL skinned); bit 30: fixed leaves (SunCasterFixed);
                       // bit 31: terrain casters skipped (ADR-0056 T1 owns the terrain's shadow)
    float g_sunCone;   // half angle of the sun cone (radians)
    float g_bounce;    // bounce strength (0 = sky only)
    float3 g_E;        // origin of the positions (world = position + E)
    uint g_lampRays;   // shadow rays per lamp (0 = lamp shadows off)
    float g_leaf;      // leaf / grass cards (flag 2) block this share of the rays that cross them (no texture cut-outs yet)
    uint g_charCast;   // bit 0: characters (flag 3) also block sun / lamp rays (same-frame tracing: no trail behind them);
                       // bit 1: leaf cards decide by where they are for the sky / lamp / unseen-light rays too (CasterQ)
    uint g_reflOn;          // RT stage R1: bit 0 = one reflection ray per reflective pixel (lamp output zw); bit 1 = water rays (water session, amendment 35)
    float g_reflMaxRough;   // ... up to this roughness
};

#include "rt_refl.hlsli"

static const float kPi = 3.14159265;

uint HashU(uint x)
{
    x ^= x >> 16;
    x *= 0x7feb352d;
    x ^= x >> 15;
    x *= 0x846ca68b;
    x ^= x >> 16;
    return x;
}

uint Hash(uint x)
{
    x ^= x >> 16;
    x *= 0x7feb352d;
    x ^= x >> 15;
    x *= 0x846ca68b;
    x ^= x >> 16;
    return x;
}

float Rand(inout uint s)
{
    s = Hash(s);
    return (s >> 8) * (1.0 / 16777216.0);
}

float3 OctDecode(float2 e)
{
    float3 n = float3(e, 1.0 - abs(e.x) - abs(e.y));
    if (n.z < 0.0)
    {
        n.xy = (1.0 - abs(n.yx)) * float2(n.x >= 0.0 ? 1.0 : -1.0, n.y >= 0.0 ? 1.0 : -1.0);
    }
    return normalize(n);
}

float2 OctEncode(float3 n)
{
    n /= abs(n.x) + abs(n.y) + abs(n.z);
    float2 e = n.xy;
    if (n.z < 0.0)
    {
        e = (1.0 - abs(n.yx)) * float2(n.x >= 0.0 ? 1.0 : -1.0, n.y >= 0.0 ? 1.0 : -1.0);
    }
    return e;
}

// Ray sample k of pixel px: an R2 low-discrepancy sequence (evenly spread rays within the pixel) rotated per pixel by
// interleaved gradient noise (neighbouring pixels get well-spread offsets: blue-noise-like error the denoiser removes easily),
// the rotation changing every frame.
float IGN(float2 p)
{
    return frac(52.9829189 * frac(dot(p, float2(0.06711056, 0.00583715))));
}

float2 Sample2(uint2 px, uint k)
{
    float f = (float)(g_seed & 63u) * 5.588238;
    float2 off = float2(IGN(float2(px) + f), IGN(float2(px) + float2(23.0, 71.0) + f));
    return frac(float2(k * 0.7548776662, k * 0.5698402910) + off);
}

float Flag(uint inst, uint prim)
{
    return inst == 0 ? g_vb[prim * 3].w : g_tab[prim * 3].w;
}

// A leaf card lets this ray through? Decided per (triangle, ray), stable for that pair: leaf of the rays are stopped.
bool LeafPassesL(uint prim, uint rayKey, float leaf)
{
    return (HashU(prim * 0x9e3779b9u ^ rayKey) >> 8) * (1.0 / 16777216.0) >= leaf;
}

bool LeafPasses(uint prim, uint rayKey)
{
    return LeafPassesL(prim, rayKey, g_leaf);
}

// Does the candidate triangle block a sun / lamp ray? One-sided static geometry always, leaf cards stochastically (this leaf
// share), characters only in same-frame tracing.
// skinned: bone-weighted draws (flag 3 one-sided, 3.5 two-sided) cast as static ones do. R2a far sun rays only (g_sunRays bit
// 29, [lighting] rt_sun_far_skinned, 2026-10-21): Fox draws its trees and many props with bone weights (69 % of the ray triangles
// in a base scene), so skipping them as characters left the far land without a single tree shadow; at 50 m+ a character's
// two-frame-old shadow is too small to trail visibly
bool CasterL(uint inst, uint prim, uint rayKey, float leaf, bool skinned)
{
    float w = Flag(inst, prim);
    if (w < 1.5)
    {
        return w > 0.5;
    }
    if (w < 2.5)
    {
        return !LeafPassesL(prim, rayKey, leaf);
    }
    if (skinned)
    {
        return w < 3.25 ? true : !LeafPassesL(prim, rayKey, leaf);
    }
    return (g_charCast & 1u) != 0u;
}

bool Caster(uint inst, uint prim, uint rayKey)
{
    return CasterL(inst, prim, rayKey, g_leaf, false);
}

// A leaf card blocks rays or lets them through by where it is in the world (25 cm cells): the same answer for every ray, every
// pass and whatever order the game drew in. otw: the candidate's object to ray space (instance 1, the persistent world, is moved
// by -(E - E0)). The same hash in rt_vis_cs.hlsl and rtgi_v2_cs.hlsl, so one card is the same card for the sun, the sky and
// the GI rays (ADR-0056 G1, [lighting] rt_leaf_fixed = g_charCast bit 1 for the sky / lamp / GI rays).
bool CardBlocksFixed(uint inst, uint prim, float3x4 otw, float leaf)
{
    float3 a = inst == 0u ? g_vb[prim * 3u].xyz : g_tab[prim * 3u].xyz;
    float3 b = inst == 0u ? g_vb[prim * 3u + 1u].xyz : g_tab[prim * 3u + 1u].xyz;
    float3 c = inst == 0u ? g_vb[prim * 3u + 2u].xyz : g_tab[prim * 3u + 2u].xyz;
    float3 wp = mul(otw, float4((a + b + c) * (1.0 / 3.0), 1.0)) + g_E;
    int3 cc = (int3)floor(wp * 4.0);
    uint k = HashU((uint)cc.x * 73856093u ^ HashU((uint)cc.y * 19349663u ^ HashU((uint)cc.z * 83492791u)));
    return (k >> 8) * (1.0 / 16777216.0) < leaf;
}

bool LeafFixed()
{
    return (g_charCast & 2u) != 0u;
}

// Caster for the sky, lamp, unseen-light and GI rays: leaf cards by where they are when LeafFixed() (2026-10-22, human: the GI
// flickers too; the dice keyed by the triangle's index re-rolled every leaf in view whenever the game drew a different set)
bool CasterQ(uint inst, uint prim, float3x4 otw, uint rayKey)
{
    if (LeafFixed() && abs(Flag(inst, prim) - 2.0) < 0.5)
    {
        return CardBlocksFixed(inst, prim, otw, g_leaf);
    }
    return Caster(inst, prim, rayKey);
}

// R2a far sun rays, fixed leaves (g_sunRays bit 30, [lighting] rt_sun_far_leaf_fixed, 2026-10-21; human: "I aim down the sights,
// and the shadows flicker right away"): a leaf card blocks the sun or lets it through by where it is in the world (25 cm cells),
// the same for every ray and every pass. CasterL's choice is keyed by the triangle's index in this frame's list and by the ray,
// so whenever the game draws a different set (aiming, turning: culling) or the sampled points move, every leaf threw new dice
// (offline, draw order alone changed 4-5 % of the pixels past 200 m by more than a quarter). otw: the candidate's object to ray
// space (instance 1, the persistent world, is moved by -(E - E0)).
bool SunCasterFixed(uint inst, uint prim, float3x4 otw, uint rayKey, float leaf, bool skinned)
{
    float w = Flag(inst, prim);
    bool card = abs(w - 2.0) < 0.5 || (skinned && w >= 3.25);
    if (!card)
    {
        return CasterL(inst, prim, rayKey, leaf, skinned);
    }
    return CardBlocksFixed(inst, prim, otw, leaf);
}

// R2a steady sun rays (2026-10-21): the samples and leaf decisions keyed to the surface point (world position, 5 cm cells), not
// the pixel and frame. With leaves letting rays through, per-frame keys would make every far canopy shimmer; keyed this way a
// still view gets the same rays every frame and a point keeps its rays while the camera moves.
uint RaySunKey(float3 world)
{
    int3 c = (int3)floor(world * 20.0);
    return HashU((uint)c.x * 73856093u ^ HashU((uint)c.y * 19349663u ^ HashU((uint)c.z * 83492791u)));
}

float2 RaySunSteady(uint key, uint k)
{
    float2 off = float2((HashU(key ^ 0x51ed27u) >> 8) * (1.0 / 16777216.0), (HashU(key ^ 0x2f6b9du) >> 8) * (1.0 / 16777216.0));
    return frac(float2(k * 0.7548776662, k * 0.5698402910) + off);
}

// One sky ray. Three query kinds, cheapest that does the job:
//   leaves solid (g_leaf = 1), no bounce : stop at the first hit, everything opaque (the fast original query)
//   leaves solid, bounce on             : nearest hit, everything opaque (bounce needs where the ray landed)
//   leaves letting rays through         : every crossed triangle checked one by one (the slow one)
bool SkyRayHit(RayDesc ray, uint rayKey, bool needT, out float tHit, out uint hitInst, out uint hitPrim)
{
    tHit = 0.0;
    hitInst = 0;
    hitPrim = 0;
    if (g_leaf >= 0.999)
    {
        if (!needT)
        {
            RayQuery<RAY_FLAG_ACCEPT_FIRST_HIT_AND_END_SEARCH | RAY_FLAG_FORCE_OPAQUE> qf;
            qf.TraceRayInline(g_scene, RAY_FLAG_NONE, 0xFF, ray);
            qf.Proceed();
            return qf.CommittedStatus() != COMMITTED_NOTHING;
        }
        RayQuery<RAY_FLAG_FORCE_OPAQUE> qc;
        qc.TraceRayInline(g_scene, RAY_FLAG_NONE, 0xFF, ray);
        qc.Proceed();
        if (qc.CommittedStatus() == COMMITTED_NOTHING)
        {
            return false;
        }
        tHit = qc.CommittedRayT();
        hitInst = qc.CommittedInstanceIndex();
        hitPrim = qc.CommittedPrimitiveIndex();
        return true;
    }
    RayQuery<RAY_FLAG_FORCE_NON_OPAQUE> q;
    q.TraceRayInline(g_scene, RAY_FLAG_NONE, 0xFF, ray);
    while (q.Proceed())
    {
        if (q.CandidateType() == CANDIDATE_NON_OPAQUE_TRIANGLE)
        {
            uint prim = q.CandidatePrimitiveIndex();
            uint inst = q.CandidateInstanceIndex();
            float w = Flag(inst, prim);
            bool passes = LeafFixed() ? !CardBlocksFixed(inst, prim, q.CandidateObjectToWorld3x4(), g_leaf) : LeafPasses(prim, rayKey);
            if (!(abs(w - 2.0) < 0.5 && passes))
            {
                q.CommitNonOpaqueTriangleHit();
            }
        }
    }
    if (q.CommittedStatus() == COMMITTED_NOTHING)
    {
        return false;
    }
    tHit = q.CommittedRayT();
    hitInst = q.CommittedInstanceIndex();
    hitPrim = q.CommittedPrimitiveIndex();
    return true;
}

uint Pack2(float a, float b)
{
    return f32tof16(a) | (f32tof16(b) << 16);
}

// ---- light memory (u2) ----
static const uint kCacheCap = 1u << 20;   // entries (16 MB); mgsvcs_rt.h kRtCacheCap
static const uint kCacheProbe = 8u;
static const uint kCacheMaxAge = 1800u;   // passes (~30 s)

// Key of the cell holding world point pw (absolute) seen at distance dist, on a surface facing n.
uint CacheKey(float3 pw, float3 n, float dist)
{
    uint level = (uint)clamp(ceil(log2(max(dist / 8.0, 1.0))), 0.0, 9.0);
    float size = 0.25 * exp2((float)level);
    int3 c = int3(floor(pw / size));
    float3 an = abs(n);
    uint axis = an.x >= an.y && an.x >= an.z ? 0u : (an.y >= an.z ? 1u : 2u);
    float comp = axis == 0u ? n.x : (axis == 1u ? n.y : n.z);
    uint face = axis * 2u + (comp < 0.0 ? 1u : 0u);
    uint k = HashU((uint)c.x * 73856093u ^ HashU((uint)c.y * 19349663u ^ HashU((uint)c.z * 83492791u ^ (level * 8u + face))));
    return k | 1u;   // never 0 (= empty)
}

void CacheWrite(uint key, float3 L)
{
    uint oldest = 0xffffffffu;
    uint oldAge = 0u;
    for (uint p = 0u; p < kCacheProbe; ++p)
    {
        uint slot = (key + p * 2654435761u) & (kCacheCap - 1u);
        uint prev;
        InterlockedCompareExchange(g_cache[slot].x, 0u, key, prev);
        if (prev == 0u || prev == key)
        {
            uint4 e = g_cache[slot];
            if (prev == key && g_seed - e.w < kCacheMaxAge)
            {
                L = lerp(float3(f16tof32(e.y & 0xffffu), f16tof32(e.y >> 16), f16tof32(e.z & 0xffffu)), L, 0.3);
            }
            g_cache[slot].yzw = uint3(Pack2(L.r, L.g), Pack2(L.b, 0.0), g_seed);
            return;
        }
        uint age = g_seed - g_cache[slot].w;
        if (age > oldAge)
        {
            oldAge = age;
            oldest = slot;
        }
    }
    if (oldest != 0xffffffffu && oldAge >= kCacheMaxAge)
    {
        g_cache[oldest] = uint4(key, Pack2(L.r, L.g), Pack2(L.b, 0.0), g_seed);   // reuse a stale entry
    }
}

bool CacheRead(uint key, out float3 L)
{
    L = 0.0;
    for (uint p = 0u; p < kCacheProbe; ++p)
    {
        uint4 e = g_cache[(key + p * 2654435761u) & (kCacheCap - 1u)];
        if (e.x == key)
        {
            if (g_seed - e.w >= kCacheMaxAge)
            {
                return false;
            }
            L = float3(f16tof32(e.y & 0xffffu), f16tof32(e.y >> 16), f16tof32(e.z & 0xffffu));
            return all(L == L);
        }
        if (e.x == 0u)
        {
            return false;
        }
    }
    return false;
}

// Normal of the hit triangle (instance 0 = this frame's triangles, 1 = the persistent world), facing back along the ray.
float3 HitNormal(uint inst, uint prim, float3 d)
{
    float3 a = inst == 0u ? g_vb[prim * 3u].xyz : g_tab[prim * 3u].xyz;
    float3 b = inst == 0u ? g_vb[prim * 3u + 1u].xyz : g_tab[prim * 3u + 1u].xyz;
    float3 c = inst == 0u ? g_vb[prim * 3u + 2u].xyz : g_tab[prim * 3u + 2u].xyz;
    float3 n = cross(b - a, c - a);
    float l = length(n);
    n = l > 1e-12 ? n / l : -d;
    return dot(n, d) > 0.0 ? -n : n;
}

// ---- Terrain heightfield (2026-10-21, mgsvcs_rt_terrain.h; human: "Do far sun shadows, part 2 and reflections that see
// off-screen"). The ray scene holds only this frame's draws, so a ridge behind the camera never shaded the valley ahead and
// reflections never found the hill behind the camera. Fox's terrain baked around the camera (rt_terrain_cs.hlsl): 512 x 512
// nodes 16 m apart, bilinear between them, rows 512..519 the maxima of 64 x 64 blocks of 8 x 8 cells, row 520 the header.
static const uint kTerrRow = 128u;
static const uint kTerrN = 512u;

float4 TerrHeader()
{
    return g_terr[520u * kTerrRow];   // (origin x, origin z, cell, 1 valid)
}

uint TerrFlags()   // bit 0: off-screen casters for the sun rays, bit 1: reflections; 0 when the grid is not valid
{
    const float4 h = TerrHeader();
    return h.w > 0.5 && h.z > 0.0 ? (uint)(g_terr[520u * kTerrRow + 1u].w + 0.5) : 0u;
}

float TerrNode(int2 c)
{
    const uint2 u = (uint2)clamp(c, int2(0, 0), int2(kTerrN - 1u, kTerrN - 1u));
    const float4 r = g_terr[u.y * kTerrRow + u.x / 4u];
    const uint k = u.x & 3u;
    return k == 0u ? r.x : (k == 1u ? r.y : (k == 2u ? r.z : r.w));
}

float TerrBlock(int2 b)
{
    const uint2 u = (uint2)clamp(b, int2(0, 0), int2(63, 63));
    const uint j = u.y * 64u + u.x;
    const float4 r = g_terr[512u * kTerrRow + j / 4u];
    const uint k = j & 3u;
    return k == 0u ? r.x : (k == 1u ? r.y : (k == 2u ? r.z : r.w));
}

// the height at grid position g (in nodes), bilinear
float TerrHeightAt(float2 g)
{
    const int2 c = (int2)floor(g);
    const float2 f = g - (float2)c;
    return lerp(lerp(TerrNode(c), TerrNode(c + int2(1, 0)), f.x), lerp(TerrNode(c + int2(0, 1)), TerrNode(c + int2(1, 1)), f.x), f.y);
}

float3 TerrNormal(float3 pw)
{
    const float4 h = TerrHeader();
    const float2 g = (pw.xz - h.xy) / h.z;
    const float hx = TerrHeightAt(g + float2(0.5, 0.0)) - TerrHeightAt(g - float2(0.5, 0.0));
    const float hz = TerrHeightAt(g + float2(0.0, 0.5)) - TerrHeightAt(g - float2(0.0, 0.5));
    return normalize(float3(-hx / h.z, 1.0, -hz / h.z));
}

// The first distance in [t0, t1] where the ray from world point ow along d is below the terrain by more than
// margin + 0.003 x t (the bilinear grid is coarse, more so far away), -1 when none: the 128 m blocks the ray stays above are
// skipped by their maxima, the others stepped at half a cell.
float TerrainMarch(float3 ow, float3 d, float t0, float t1, float margin)
{
    const float4 h = TerrHeader();
    if (h.w < 0.5 || h.z <= 0.0)
    {
        return -1.0;
    }
    const float cell = h.z;
    const float block = cell * 8.0;
    const float extent = cell * (float)(kTerrN - 1u);
    const float2 o = ow.xz - h.xy;
    // the part of the ray over the grid square
    float ta = t0;
    float tb = t1;
    [unroll]
    for (int a = 0; a < 2; ++a)
    {
        const float oa = a == 0 ? o.x : o.y;
        const float da = a == 0 ? d.x : d.z;
        if (abs(da) < 1e-6)
        {
            if (oa < 0.0 || oa > extent)
            {
                return -1.0;
            }
        }
        else
        {
            const float s0 = (0.0 - oa) / da;
            const float s1 = (extent - oa) / da;
            ta = max(ta, min(s0, s1));
            tb = min(tb, max(s0, s1));
        }
    }
    float t = ta;
    [loop]
    for (int it = 0; it < 160 && t < tb; ++it)
    {
        const float2 p = o + d.xz * t;
        const float2 bmin = floor(p / block) * block;
        const float2 bx = float2(d.x > 0.0 ? bmin.x + block : bmin.x, d.z > 0.0 ? bmin.y + block : bmin.y);
        const float ex = abs(d.x) > 1e-6 ? (bx.x - o.x) / d.x : 1e9;
        const float ez = abs(d.z) > 1e-6 ? (bx.y - o.y) / d.z : 1e9;
        const float te = min(min(max(ex, t), max(ez, t)), tb);
        const float yLow = ow.y + d.y * (d.y >= 0.0 ? t : te);
        if (TerrBlock((int2)floor(p / block)) > yLow + margin + 0.003 * t)
        {
            const float step = cell * 0.5;
            [loop]
            for (float s = t; s <= te + 1e-3; s += step)
            {
                const float3 q = ow + d * s;
                if (TerrHeightAt((q.xz - h.xy) / cell) > q.y + margin + 0.003 * s)
                {
                    return s;
                }
            }
        }
        t = te + 0.05;
    }
    return -1.0;
}

// the sky light for a surface facing n (the resolve's own sky, order-2 SH in the extra row, as RTGI v2's SkyE)
float3 SkyEAt(uint er, float3 n)
{
    if (g_pos[er + 17u].x < 0.5)
    {
        return 0.0;
    }
    float b[9] = { 0.282095, 0.488603 * n.y, 0.488603 * n.z, 0.488603 * n.x, 1.092548 * n.x * n.y, 1.092548 * n.y * n.z,
        0.315392 * (3.0 * n.z * n.z - 1.0), 1.092548 * n.x * n.z, 0.546274 * (n.x * n.x - n.y * n.y) };
    float3 e = 0.0;
    [unroll]
    for (int k = 0; k < 9; ++k)
    {
        e += g_pos[er + 8u + k].rgb * b[k];
    }
    return max(e, 0.0);
}

// The light leaving a surface no pixel shows and the light memory does not hold (hp world - E, facing nh, dist from the
// camera): a guessed albedo x (the sun or moon through one shadow ray against the ray scene and the terrain + the sky light),
// as RTGI v2 lights its unseen cells (rtgi_v2_cs.hlsl CacheLight).
float3 UnseenLight(uint er, float3 hp, float3 nh, float dist, uint rayKey)
{
    const float4 sd = g_pos[er];
    const float4 sc = g_pos[er + 7u];
    float3 sunL = 0.0;
    if (sd.w > 0.5 && sc.w > 0.5)
    {
        const float3 L = normalize(sd.xyz);
        const float ndl = dot(nh, L);
        if (ndl > 0.0)
        {
            RayDesc ray;
            ray.Origin = hp + nh * (0.01 + 0.001 * dist);
            ray.Direction = L;
            ray.TMin = 0.02;
            ray.TMax = 1e5;
            RayQuery<RAY_FLAG_FORCE_NON_OPAQUE> q;
            q.TraceRayInline(g_scene, RAY_FLAG_NONE, 0xFF, ray);
            bool blocked = false;
            while (q.Proceed())
            {
                if (q.CandidateType() == CANDIDATE_NON_OPAQUE_TRIANGLE &&
                    CasterQ(q.CandidateInstanceIndex(), q.CandidatePrimitiveIndex(), q.CandidateObjectToWorld3x4(), rayKey))
                {
                    blocked = true;
                    q.Abort();
                }
            }
            if (!blocked && (TerrFlags() & 1u) != 0u && TerrainMarch(ray.Origin + g_E, L, 16.0, 8000.0, 1.0) >= 0.0)
            {
                blocked = true;
            }
            sunL = blocked ? 0.0 : sc.rgb * ndl;
        }
    }
    return 0.3 * (sunL + SkyEAt(er, nh));
}

void Frame(float3 n, out float3 t, out float3 b)
{
    float3 up = abs(n.y) < 0.95 ? float3(0, 1, 0) : float3(1, 0, 0);
    t = normalize(cross(up, n));
    b = cross(n, t);
}

// The light leaving surface point h (world - E) if this frame sees it: projected with the frame's camera (extra row), accepted
// when the stored surface there is the same point. Returns -1 in .x when not visible.
float3 HitRadiance(float3 h, float3 rows0, float3 rows1, float3 rows2, float4 proj, float4 c28fs, float3 camE, out bool seen)
{
    seen = false;
    float3 d = h - camE;
    float3 v = d.x * rows0 + d.y * rows1 + d.z * rows2;   // world -> view (the rows are orthonormal)
    if (v.z <= 0.01)
    {
        return 0.0;
    }
    float2 clip = v.xy / (proj.xy * v.z) + c28fs.xy;
    if (any(abs(clip) >= 1.0))
    {
        return 0.0;
    }
    float2 pxf = float2((clip.x * 0.5 + 0.5) * c28fs.z, (0.5 - clip.y * 0.5) * c28fs.w);
    int2 q = clamp(int2((pxf - 1.0) * 0.5), int2(0, 0), int2(g_w, g_h) - 1);
    uint j = q.y * g_pitch + q.x;
    float4 P = g_pos[j];
    if (P.w <= 0.0 || length(P.xyz - h) > 0.05 + 0.02 * P.w)
    {
        return 0.0;
    }
    seen = true;
    return g_rad[j].rgb;
}

// water session hook (ADR-0037 amendment 35): rays from the sea / river surface (g_water t7, RtWaterRefl)
#include "rt_water_refl.hlsli"

[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
    if (id.x >= g_w || id.y >= g_h)
    {
        return;
    }
    uint i = id.y * g_pitch + id.x;
    float4 P = g_pos[i];
    // water session hook (amendment 35): where water was drawn, the reflection ray starts from its surface (also over sky pixels:
    // the far sea); the result goes into R1's lamp zw with a < 0, which the R1 resolve ignores
    float4 wRefl = 0.0;
    const bool wOn = RtWaterRefl(i, id.xy, wRefl);
    if (P.w <= 0.0)
    {
        g_out[i] = uint4(0, Pack2(-1.0, -1.0), 0, 0);
        g_outLamp[i] = uint4(0xffffffffu, 0xffffffffu, wOn ? Pack2(wRefl.r, wRefl.g) : 0u, wOn ? Pack2(wRefl.b, wRefl.a) : 0u);
        return;
    }
    // extra row: 0 sun, 1..3 camera rows (camera -> world), 4 projection params, 5 (centre offset, full-res size), 6 camera - E
    uint er = g_h * g_pitch;
    float4 sunDir = g_pos[er];
    float3 rows0 = g_pos[er + 1].xyz, rows1 = g_pos[er + 2].xyz, rows2 = g_pos[er + 3].xyz;
    float4 proj = g_pos[er + 4];
    float4 c28fs = g_pos[er + 5];
    float4 camE = g_pos[er + 6];
    bool camOk = camE.w > 0.5 && g_bounce > 0.0;

    float4 nn = g_nrm[i];
    float3 n = OctDecode(nn.xy);
    float3 gn = OctDecode(nn.zw);
    float dist = P.w;
    float3 o = P.xyz + gn * (0.005 + 0.001 * dist);
    float tmin = 0.02 + 0.002 * dist;
    float3 t, b;
    Frame(n, t, b);
    uint s = i * 9781u + g_seed * 6271u + 1u;
    float vis = 0.0;
    float3 bent = 0.0;
    float3 H = 0.0;
    float unseen = 0.0;
    // this pixel's light into the light memory (rays of later passes that land here while it is off screen read it)
    float3 camW = camE.xyz + g_E;
    if (camE.w > 0.5 && (g_bounce > 0.0 || g_reflOn != 0u))   // the reflections read the light memory too
    {
        float3 L0 = g_rad[i].rgb;
        if (all(L0 == L0) && all(L0 >= 0.0) && all(L0 < 6e4))
        {
            CacheWrite(CacheKey(P.xyz + g_E, gn, dist), L0);
        }
    }
    for (uint r = 0; r < g_rays; ++r)
    {
        float2 u = Sample2(id.xy, r);
        float u1 = u.x, u2 = u.y;
        float rr = sqrt(u1), ph = 2.0 * kPi * u2;
        float3 d = normalize(t * (rr * cos(ph)) + b * (rr * sin(ph)) + n * sqrt(max(0.0, 1.0 - u1)));
        if (dot(d, gn) <= 0.0)
        {
            d = normalize(d - gn * (2.0 * dot(d, gn)));
        }
        RayDesc ray;
        ray.Origin = o;
        ray.Direction = d;
        ray.TMin = tmin;
        ray.TMax = 1e5;
        uint rayKey = HashU(i * 7919u + r * 104729u + g_seed * 15485863u);
        float tHit;
        uint hitInst, hitPrim;
        bool hit = SkyRayHit(ray, rayKey, camOk, tHit, hitInst, hitPrim);
        if (!hit)
        {
            vis += 1.0;
            bent += d;
        }
        else if (camOk)
        {
            bool seen;
            float3 hp = o + d * tHit;
            float3 L = HitRadiance(hp, rows0, rows1, rows2, proj, c28fs, camE.xyz, seen);
            if (!seen)
            {
                // off screen: the light memory, if this surface was seen in the last ~30 s
                float3 Lc;
                if (CacheRead(CacheKey(hp + g_E, HitNormal(hitInst, hitPrim, d), length(hp + g_E - camW)), Lc))
                {
                    L = Lc;
                    seen = true;
                }
            }
            H += L;
            unseen += seen ? 0.0 : 1.0;
        }
        else
        {
            unseen += 1.0;
        }
    }
    float bl = length(bent);
    float sun = -1.0;
    const uint sunRays = g_sunRays & 0xffu;
    // R2a (2026-10-21, [lighting] rt_sun_far_leaf): with solid cards a far canopy shaded itself black; on the pixels leaves
    // decide past 50 m, the path-traced truth (cards at their measured opacity) is 23-41 % sunlit (30 % over four snapshots),
    // solid cards 2-4 %, a share of 0.5 29-34 % (30 %). Human (freeze card, cloudy 17:49): "the foliage doesn't seem properly lit".
    const bool sunOwn = (g_sunRays & 0x10000000u) != 0u;
    const bool sunSkinned = (g_sunRays & 0x20000000u) != 0u;   // bone-weighted draws cast these rays (CasterL)
    const bool sunFixed = (g_sunRays & 0x40000000u) != 0u;     // leaf cards decide by where they are (SunCasterFixed)
    const bool sunNoTerr = (g_sunRays & 0x80000000u) != 0u;    // terrain casters left to the terrain sun visibility (ADR-0056 T1)
    const float sunLeaf = sunOwn ? (float)((g_sunRays >> 20) & 0xffu) / 255.0 : g_leaf;
    const uint sunKey = sunOwn ? RaySunKey(P.xyz + g_E) : 0u;
    // the start: the set distance, or nearer where the game's shadow maps can already fade out (extra row 19, rt_prep_cs.hlsl;
    // 2026-10-21: 37 m in some views, so a fixed 50 m left a band with neither the maps nor the rays)
    float sunStart = (float)((g_sunRays >> 8) & 0xfffu);
    const float4 foxFade = g_pos[er + 19];
    sunStart = foxFade.w > 0.5 && foxFade.x > 0.0 ? min(sunStart, foxFade.x * 0.95) : sunStart;
    if (sunRays > 0 && sunDir.w > 0.5 && dist >= sunStart)   // nearer than the start: not traced (-1)
    {
        float3 L = normalize(sunDir.xyz);
        // Facing away by its triangles but toward the sun by its shading normal (a normal-mapped slope, lit in the game): the
        // rays start from the shading normal's side, as the reference renderer does, so they bring the shadows cast by other
        // things and Fox's N.L keeps the rest. Was sun = 0 ("Fox's N.L leaves it dark anyway"): R2 offline 2026-10-20, 93-95 %
        // of the rays' wrong far shadow. Facing away both ways: not traced (-1), dark by N.L anyway.
        const bool away = dot(gn, L) <= -0.05;
        if (!away || dot(n, L) > 0.0)
        {
            const float3 os = away ? P.xyz + n * (0.005 + 0.001 * dist) : o;
            sun = 0.0;
            float3 lt, lb;
            Frame(L, lt, lb);
            for (uint k = 0; k < sunRays; ++k)
            {
                float2 u = sunOwn ? RaySunSteady(sunKey, k) : Sample2(id.xy, 32u + k);
                float u1 = u.x, u2 = u.y;
                float rr = sqrt(u1) * g_sunCone, ph = 2.0 * kPi * u2;
                float3 d = normalize(L + lt * (rr * cos(ph)) + lb * (rr * sin(ph)));
                RayDesc ray;
                ray.Origin = os;
                ray.Direction = d;
                ray.TMin = tmin;
                ray.TMax = 1e5;
                RayQuery<RAY_FLAG_FORCE_NON_OPAQUE> q;
                q.TraceRayInline(g_scene, RAY_FLAG_NONE, 0xFF, ray);
                bool blocked = false;
                uint rayKey = sunOwn ? HashU(sunKey + (100u + k) * 104729u) :
                    HashU(i * 7919u + (100u + k) * 104729u + g_seed * 15485863u);
                while (q.Proceed())
                {
                    if (q.CandidateType() != CANDIDATE_NON_OPAQUE_TRIANGLE)
                    {
                        continue;
                    }
                    const uint ci = q.CandidateInstanceIndex();
                    const uint cp = q.CandidatePrimitiveIndex();
                    if (sunNoTerr && abs(Flag(ci, cp) - 1.25) < 0.1)
                    {
                        continue;   // Fox's terrain (flag 1.25): its shadow comes from the terrain sun visibility
                    }
                    if (sunFixed ? SunCasterFixed(ci, cp, q.CandidateObjectToWorld3x4(), rayKey, sunLeaf, sunSkinned) :
                        CasterL(ci, cp, rayKey, sunLeaf, sunSkinned))
                    {
                        blocked = true;
                        q.Abort();   // any caster in the way: the sun is hidden along this ray
                    }
                }
                sun += blocked ? 0.0 : 1.0;
            }
            sun /= sunRays;
            // off-screen casters (2026-10-21): the terrain heightfield toward the sun from 48 m on (the ray scene holds the
            // near terrain the camera sees), one ray at the sun's centre; [lighting] rt_terrain_shadows
            if (sun > 0.0 && !sunNoTerr && (TerrFlags() & 1u) != 0u && TerrainMarch(os + g_E, L, 48.0, 8000.0, 2.0) >= 0.0)
            {
                sun = 0.0;
            }
        }
    }
    // lamps: pick the 4 that light this point most (falloff as voxel_light_cs.hlsl), trace toward each
    uint ids = 0xffffffffu;
    uint lv = 0xffffffffu;
    if (g_lampRays > 0)
    {
        float3 pw = P.xyz + g_E;
        float bw[4] = { 0.0, 0.0, 0.0, 0.0 };
        uint bi[4] = { 255u, 255u, 255u, 255u };
        [loop]
        for (uint li = 0; li < 128; ++li)
        {
            float4 cr = g_lamps[li * 6 + 1];
            if (dot(cr.xyz, 1.0) <= 0.0)
            {
                continue;
            }
            float4 pt = g_lamps[li * 6];
            float4 p6 = g_lamps[li * 6 + 3];
            float4 p7 = g_lamps[li * 6 + 4];
            int type = (int)pt.w;
            float3 toL = pt.xyz - pw;
            float len = length(toL);
            float3 Ld = toL / max(len, 1e-4);
            float l2 = max(len * len, 1e-4);
            float att;
            if (type == 0)
            {
                float dd = len + p6.x;
                float d2 = dd * dd;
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
                float3 sd = normalize(g_lamps[li * 6 + 2].xyz + 1e-6);
                att *= pow(saturate((dot(sd, -Ld) - p7.x) * p7.y), max(p7.z, 1e-3));
            }
            float w = att * saturate(dot(n, Ld) + 0.1) * dot(cr.xyz, 1.0) * max(cr.w, 0.0);
            if (w <= bw[3])
            {
                continue;
            }
            // insert into the sorted top 4
            int k = 3;
            while (k > 0 && w > bw[k - 1])
            {
                bw[k] = bw[k - 1];
                bi[k] = bi[k - 1];
                --k;
            }
            bw[k] = w;
            bi[k] = li;
        }
        ids = 0;
        lv = 0;
        [unroll]
        for (int k = 0; k < 4; ++k)
        {
            uint v8 = 255u;
            if (bi[k] != 255u && bw[k] > 1e-5)
            {
                float4 sp = g_lamps[bi[k] * 6 + 5];   // where the light leaves its housing (w > 0 when known)
                float3 target = (sp.w > 0.0 ? sp.xyz : g_lamps[bi[k] * 6].xyz) - g_E;
                float3 toT = target - o;
                float lenT = length(toT);
                float lit = 0.0;
                float3 lt, lb;
                Frame(toT / max(lenT, 1e-4), lt, lb);
                for (uint rr2 = 0; rr2 < g_lampRays; ++rr2)
                {
                    float2 u = Sample2(id.xy, 64u + (uint)k * 8u + rr2);
                    float u1 = u.x, u2 = u.y;
                    float rad = sqrt(u1) * 0.08, ph = 2.0 * kPi * u2;   // 8 cm light body: soft edges
                    float3 tj = target + lt * (rad * cos(ph)) + lb * (rad * sin(ph));
                    float3 dj = tj - o;
                    float lj = length(dj);
                    RayDesc ray;
                    ray.Origin = o;
                    ray.Direction = dj / max(lj, 1e-4);
                    ray.TMin = tmin;
                    ray.TMax = max(lj - 0.25, tmin);   // stop short of the light body
                    RayQuery<RAY_FLAG_FORCE_NON_OPAQUE> q;
                    q.TraceRayInline(g_scene, RAY_FLAG_NONE, 0xFF, ray);
                    bool blocked = false;
                    uint rayKey = HashU(i * 7919u + (200u + (uint)k * 16u + rr2) * 104729u + g_seed * 15485863u);
                    while (q.Proceed())
                    {
                        if (q.CandidateType() == CANDIDATE_NON_OPAQUE_TRIANGLE &&
                            CasterQ(q.CandidateInstanceIndex(), q.CandidatePrimitiveIndex(), q.CandidateObjectToWorld3x4(), rayKey))
                        {
                            blocked = true;
                            q.Abort();
                        }
                    }
                    lit += blocked ? 0.0 : 1.0;
                }
                v8 = (uint)round(saturate(lit / g_lampRays) * 254.0);
            }
            ids |= (bi[k] & 255u) << (8 * k);
            lv |= v8 << (8 * k);
        }
    }
    // RT stage R1 (ray-traced reflections, [lighting] ray_reflections): one ray along the mirror direction, spread by the
    // roughness, for pixels the radiance pass marked reflective (g_rad.w = roughness, < 0 = not reflective or too rough). A hit on
    // a surface this frame sees (or the light memory holds) brings its light; a miss or an unknown surface leaves the game's own
    // sky reflection (a = 0). The resolve (rt_refl_cs.hlsl) turns it into the change to the game's reflection.
    float4 refl = 0.0;
    if ((g_reflOn & 1u) != 0u && camE.w > 0.5)   // bit 0: the G-buffer's rays (bit 1 = water rays only: water session, amendment 35)
    {
        float rough = g_rad[i].w;
        if (rough >= 0.0 && rough <= g_reflMaxRough)
        {
            float3 V = normalize(P.xyz - camE.xyz);
            float3 Rd = ReflRayDir(V, n, gn, rough, Sample2(id.xy, 120u));
            RayDesc ray;
            ray.Origin = o;
            ray.Direction = Rd;
            ray.TMin = tmin;
            ray.TMax = 1e5;
            float tHit;
            uint hitInst, hitPrim;
            const uint reflKey = HashU(i * 7919u + 911u * 104729u + g_seed * 15485863u);
            // [lighting] rt_terrain_refl (2026-10-21): what no pixel and no light memory knows is lit as RTGI v2 lights its unseen
            // cells, and a ray leaving the ray scene can still find the terrain (the hill behind the camera)
            const bool offScreen = (TerrFlags() & 2u) != 0u;
            if (SkyRayHit(ray, reflKey, true, tHit, hitInst, hitPrim))
            {
                float3 hp = o + Rd * tHit;
                bool seen;
                float3 L = HitRadiance(hp, rows0, rows1, rows2, proj, c28fs, camE.xyz, seen);
                if (!seen)
                {
                    float3 Lc;
                    const float3 nh = HitNormal(hitInst, hitPrim, Rd);
                    const float dh = length(hp + g_E - camW);
                    if (CacheRead(CacheKey(hp + g_E, nh, dh), Lc))
                    {
                        L = Lc;
                        seen = true;
                    }
                    else if (offScreen)
                    {
                        L = UnseenLight(er, hp, nh, dh, reflKey);
                        seen = true;
                    }
                }
                if (seen && all(L == L) && all(L < 6e4))
                {
                    refl = float4(max(L, 0.0), 1.0);
                }
            }
            else if (offScreen)
            {
                const float tT = TerrainMarch(o + g_E, Rd, 20.0, 8000.0, 1.0);
                if (tT >= 0.0)
                {
                    const float3 hp = o + Rd * tT;
                    const float3 nT = TerrNormal(hp + g_E);
                    const float dh = length(hp + g_E - camW);
                    float3 L;
                    if (!CacheRead(CacheKey(hp + g_E, nT, dh), L))
                    {
                        L = UnseenLight(er, hp, nT, dh, reflKey);
                    }
                    if (all(L == L) && all(L < 6e4))
                    {
                        refl = float4(max(L, 0.0), 1.0);
                    }
                }
            }
        }
    }
    if (wOn)
    {
        refl = wRefl;   // water session hook (amendment 35): the bed under the water gives up its own R1 ray
    }
    g_outLamp[i] = uint4(ids, lv, Pack2(refl.r, refl.g), Pack2(refl.b, refl.a));
    float2 oct = OctEncode(bl > 1e-4 ? bent / bl : n);
    // g_rays = 0 while RTGI v2 (rtgi_v2_cs.hlsl) gathers the GI: its pass overwrites this half after; keep it finite here
    const float invRays = g_rays > 0 ? 1.0 / g_rays : 0.0;
    H = H * (g_bounce * invRays);
    g_out[i] = uint4(Pack2(oct.x, oct.y), Pack2(vis * invRays, sun), Pack2(H.r, H.g), Pack2(H.b, unseen * invRays));
}
