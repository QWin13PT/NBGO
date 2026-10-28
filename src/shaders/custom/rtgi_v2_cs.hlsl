// RTGI v2 in game (ADR-0042 RT stage, 2026-10-20; offline design and scores: analysis/rtgi_v2.md). D3D12, inline ray queries,
// one entry point per pass (dxc cs_6_5, tools/build_plugin.bat -> mgsvcs_shaders/rtgi2_<Entry>.cso), run by mgsvcs_rtgi2.h in the
// ray pass's submission right after rt_vis_cs.hlsl (which keeps the sun / lamp shadows, R1 and the water rays; its sky rays are
// off while v2 runs). Same world and rules as rt_vis_cs.hlsl (this frame's triangles + the persistent world, leaf cards
// stochastic, characters as there); its helpers are repeated here so that file stays as it is.
//   G1 light memory v2 (rtgi_cache.hlsli): cells keep the albedo and direct light of the visible pixels in them (the radiance
//      pass's second output, t4) and OUR indirect light, relit here every few frames by short gathers of their own (the sky
//      where a ray escapes, from the extra row's sky SH = the D3D11 resolve's own sky light; other cells where it lands). A ray
//      that lands brings albedo x (direct + indirect) of what it hit: on screen the pixel's own albedo and direct light.
//   G2 screen probes (rtgi_probe.hlsli): one per 8 x 8 half-res tile, 256 rays, shared by neighbours on the same surface,
//      adaptive probes for what they miss.
//   G3 contact rays: 4 short rays per pixel out to 10 probe tiles; far light from the probes x the pixel's open share / theirs,
//      plus the pixel's own near light.
// Output: the GI half of rt_vis_cs.hlsl's output, its format (x bent normal, y.x sky visibility, z / w bounce, unseen 0), sun
// visibility (y.y) kept: the D3D11 resolve (rt_resolve_cs.hlsl) turns it into the shade exactly as for v1 (its sky model, S3,
// S6, the takeover), so v1 and v2 differ only in how the rays were gathered and what light they brought.
//
// t0 TLAS, t1 positions (world - E, w distance; extra row: 0 sun, 1..3 camera rows, 4 projection, 5 centre offset + full size,
// 6 camera - E, 7 sun colour, 8..16 sky light SH order 2, 17 x 1 = sky SH valid), t2 normals (oct shading xy, oct geometric zw),
// t3 this frame's vertices, t4 albedo / direct per pixel (halves: x alb rg, y alb b + dir r, z dir gb), t5 probes in, t6
// persistent world vertices, t7 pass input; u0 pass output (float4 per pixel), u1 probes, u2 scratch (adaptive count, sub-tile
// map, fallback count), u3 the light memory v2, u4 the ray pass output (uint4 per pixel), u5 statistics (uint: [0..15] counts
// cleared per pass, [19] pixels, [20..22] the albedo guess, [23] guess valid, [64..255] the albedo histogram); b0 constants.

#define RTGI_CACHE g_cache2
static const uint kRtgiCacheCap = 1u << 19;   // mgsvcs_rtgi2.h kRtgi2CacheCap

RaytracingAccelerationStructure g_scene : register(t0);
StructuredBuffer<float4> g_pos : register(t1);
StructuredBuffer<float4> g_nrm : register(t2);
StructuredBuffer<float4> g_vb : register(t3);
StructuredBuffer<uint4> g_ad : register(t4);
StructuredBuffer<float4> g_probeIn : register(t5);
StructuredBuffer<float4> g_tab : register(t6);
StructuredBuffer<float4> g_in : register(t7);
StructuredBuffer<float4> g_lamps : register(t8);   // the lamp memory (rt_vis_cs t5 layout, 128 x 6 float4, world); g_insert bit 3
RWStructuredBuffer<float4> g_work : register(u0);
RWStructuredBuffer<float4> g_probe : register(u1);
RWStructuredBuffer<uint> g_scratch : register(u2);
RWStructuredBuffer<uint> g_cache2 : register(u3);
RWStructuredBuffer<uint4> g_out : register(u4);
RWStructuredBuffer<uint> g_stats : register(u5);

cbuffer Params : register(b0)
{
    uint g_pitch;
    uint g_w;
    uint g_h;
    uint g_seed;        // the pass number: sample rotation, cell ages
    uint g_tile;        // probe tile (half-res pixels)
    uint g_probeRays;   // x 64 rays per base probe
    uint g_adaptRays;   // x 64 rays per adaptive probe
    uint g_shareRad;    // probe sharing radius (tiles)
    float3 g_E;         // origin of the positions (world = position + E)
    float g_leaf;       // leaf / grass cards block this share of the rays that cross them (rt_vis_cs.hlsl)
    uint g_charCast;    // bit 0: characters block sun / lamp rays; bit 1: leaf cards decide by where they are (CasterQ)
    float g_bounce;     // bounce strength (rt_vis_cs.hlsl g_bounce)
    uint g_mode;        // pass-specific (Interp: bit 1 = contact rays)
    uint g_step;        // NearFilter: a-trous step
    uint g_nearRays;    // G3 contact rays per pixel
    float g_nearScale;  // contact radius, probe tiles
    uint g_cellRays;    // G1 relight rays per cell
    uint g_cellEvery;   // a cell is relit every this many passes
    float g_facePow;    // probe facing exponent
    uint g_maxAge;      // passes a cell unused may keep its slot
    uint g_insert;      // bit 0: gathers make the cells their rays land on; bit 1: steady rays (rtgi2_steady, PatSeed below)
    uint g_nBase;       // base probes (tiles)
};

#include "rtgi_cache.hlsli"
#include "rtgi_probe.hlsli"

static const float kPi = 3.14159265;
static const uint kRec = 6u;   // probe record (float4): [0] position, pixel index (-1 none); [1] shading normal, distance;
                               // [2] bounce (all rays), sky visibility; [3] geometric normal, open share beyond the contact
                               // radius; [4] bent sky direction (sum / rays); [5] bounce from beyond the contact radius

uint HashU(uint x)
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
    s = HashU(s);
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

uint Pack2(float a, float b)
{
    return f32tof16(a) | (f32tof16(b) << 16);
}
float2 Unpack2(uint v)
{
    return float2(f16tof32(v & 0xffffu), f16tof32(v >> 16));
}

float IGN(float2 p)
{
    return frac(52.9829189 * frac(dot(p, float2(0.06711056, 0.00583715))));
}
// Steady rays (2026-10-20, [lighting] rtgi2_steady; human: "sometimes the light flickers", "when little to no light ... looks
// bad"): the gathers' ray directions and leaf decisions take the same pattern every frame, so a still view gives the same
// light every frame (no history: the noise of one frame stays put instead of changing). Every frame differently = g_seed.
// The relight keeps varying (the light memory has to converge) and blends slower instead (RtgiRelight).
uint PatSeed()
{
    return (g_insert & 2u) != 0u ? 0u : g_seed;
}

float2 Sample2(uint2 px, uint k)
{
    float f = (float)(PatSeed() & 63u) * 5.588238;
    float2 off = float2(IGN(float2(px) + f), IGN(float2(px) + float2(23.0, 71.0) + f));
    return frac(float2(k * 0.7548776662, k * 0.5698402910) + off);
}

void Frame(float3 n, out float3 t, out float3 b)
{
    float3 up = abs(n.y) < 0.95 ? float3(0, 1, 0) : float3(1, 0, 0);
    t = normalize(cross(up, n));
    b = cross(n, t);
}

float3 CosDir(float3 n, float2 u)
{
    float3 t, b;
    Frame(n, t, b);
    float r = sqrt(u.x);
    float ph = 2.0 * kPi * u.y;
    return normalize(t * (r * cos(ph)) + b * (r * sin(ph)) + n * sqrt(max(0.0, 1.0 - u.x)));
}

// ---- the ray pass's world rules (rt_vis_cs.hlsl) ----
float Flag(uint inst, uint prim)
{
    return inst == 0 ? g_vb[prim * 3].w : g_tab[prim * 3].w;
}
bool LeafPasses(uint prim, uint rayKey)
{
    return (HashU(prim * 0x9e3779b9u ^ rayKey) >> 8) * (1.0 / 16777216.0) >= g_leaf;
}
bool Caster(uint inst, uint prim, uint rayKey)
{
    float w = Flag(inst, prim);
    if (w < 1.5)
    {
        return w > 0.5;
    }
    if (w < 2.5)
    {
        return !LeafPasses(prim, rayKey);
    }
    return (g_charCast & 1u) != 0u;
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

// nearest hit; leaf cards let a share of the rays through (as rt_vis_cs.hlsl SkyRayHit with needT)
bool RayHit(RayDesc ray, uint rayKey, out float tHit, out uint hitInst, out uint hitPrim)
{
    tHit = 0.0;
    hitInst = 0;
    hitPrim = 0;
    if (g_leaf >= 0.999)
    {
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

// ---- this pass's frame (the extra row of the positions) ----
uint ER()
{
    return g_h * g_pitch;
}
float4 CamE()
{
    return g_pos[ER() + 6];
}
// one full-res pixel's angle at the centre of the view (the contact radius follows the probes' footprint)
float PxAngle()
{
    return 2.0 * abs(g_pos[ER() + 4].y) / max(g_pos[ER() + 5].w, 1.0);
}

// the half-res pixel that shows point h (world - E), if it is that point (rt_vis_cs.hlsl HitRadiance); -1 if not seen
// The visible pixel a hit lands on, or -1. Strict (g_insert bit 2, [lighting] rtgi2_strict, 2026-10-20): within 2 cm + 1 % of the
// distance (was 5 cm + 2 %) and facing the same way as the hit (geometric normals within ~60 deg): a hidden face right beside a
// lit visible one (the outside of a fire barrel next to its rim, the back of a crate) took that face's light. Fire + lamp
// snapshot 20261020_210912: an orange glow on the ground round the barrel and orange smudges on the crates, none in the truth.
int HitScreen(float3 h, float3 nh)
{
    uint er = ER();
    float4 camE = g_pos[er + 6];
    if (camE.w < 0.5)
    {
        return -1;
    }
    float3 d = h - camE.xyz;
    float3 v = d.x * g_pos[er + 1].xyz + d.y * g_pos[er + 2].xyz + d.z * g_pos[er + 3].xyz;
    if (v.z <= 0.01)
    {
        return -1;
    }
    float4 proj = g_pos[er + 4];
    float4 c28fs = g_pos[er + 5];
    float2 clip = v.xy / (proj.xy * v.z) + c28fs.xy;
    if (any(abs(clip) >= 1.0))
    {
        return -1;
    }
    float2 pxf = float2((clip.x * 0.5 + 0.5) * c28fs.z, (0.5 - clip.y * 0.5) * c28fs.w);
    int2 q = clamp(int2((pxf - 1.0) * 0.5), int2(0, 0), int2(g_w, g_h) - 1);
    uint j = q.y * g_pitch + q.x;
    float4 P = g_pos[j];
    const bool strict = (g_insert & 4u) != 0u;
    if (P.w <= 0.0 || length(P.xyz - h) > (strict ? 0.02 + 0.01 * P.w : 0.05 + 0.02 * P.w))
    {
        return -1;
    }
    if (strict && dot(OctDecode(g_nrm[j].zw), nh) < 0.5)
    {
        return -1;
    }
    return (int)j;
}

void PixelLight(uint j, out float3 alb, out float3 dir)
{
    uint4 a = g_ad[j];
    float2 x = Unpack2(a.x);
    float2 y = Unpack2(a.y);
    float2 z = Unpack2(a.z);
    alb = float3(x, y.x);
    dir = float3(y.y, z);
    alb = all(alb == alb) ? saturate(alb) : 0.0;
    dir = all(dir == dir) && all(dir < 6e4) ? max(dir, 0.0) : 0.0;
}

// the sun / moon at point p (world - E) facing n, through one shadow ray (casters as the ray pass's sun rays)
float3 SunAt(float3 p, float3 n, float dist, uint key)
{
    float4 sd = g_pos[ER()];
    float4 sc = g_pos[ER() + 7];
    if (sd.w < 0.5 || sc.w < 0.5)
    {
        return 0.0;
    }
    float3 L = normalize(sd.xyz);
    float ndl = dot(n, L);
    if (ndl <= 0.0)
    {
        return 0.0;
    }
    RayDesc ray;
    ray.Origin = p + n * (0.01 + 0.001 * dist);
    ray.Direction = L;
    ray.TMin = 0.02;
    ray.TMax = 1e5;
    RayQuery<RAY_FLAG_FORCE_NON_OPAQUE> q;
    q.TraceRayInline(g_scene, RAY_FLAG_NONE, 0xFF, ray);
    bool blocked = false;
    while (q.Proceed())
    {
        if (q.CandidateType() == CANDIDATE_NON_OPAQUE_TRIANGLE &&
            CasterQ(q.CandidateInstanceIndex(), q.CandidatePrimitiveIndex(), q.CandidateObjectToWorld3x4(), key))
        {
            blocked = true;
            q.Abort();
        }
    }
    return blocked ? 0.0 : max(sc.rgb, 0.0) * ndl;
}

// The lamps' direct light at a point no pixel shows (2026-10-20, [lighting] rtgi2_lamps; g_insert bit 3 = the lamp memory is
// filled): the light memory's unseen cells had the sun only, so at night the backs of crates, the inside of a fire barrel or
// the underside of a tent lit by a lamp brought no bounce (fire + lamp snapshot 20261020_210912: the truth's warm bounce
// r/g 2.09, ours 1.31 once the false screen matches went). Fox's falloffs as rt_vis_cs (types: 0 SSLighting2 point, 1 SS
// spot, 2 NA spot, 3 NA point); the 4 lamps lighting it most, a shadow ray each, stopping 0.25 m short of the lamp body.
float3 LampsAt(float3 p, float3 n, float dist, uint key)
{
    if ((g_insert & 8u) == 0u)
    {
        return 0.0;
    }
    const float3 pw = p + g_E;
    const float4 ex = g_pos[ER() + 18];   // Fox's exposure (rt_prep_cs); the lamp memory holds raw colour x diffuse rate (w)
    const float expo = ex.w > 0.5 ? ex.x : 0.0;
    float bw[4] = { 0.0, 0.0, 0.0, 0.0 };
    float3 bc[4] = { float3(0.0, 0.0, 0.0), float3(0.0, 0.0, 0.0), float3(0.0, 0.0, 0.0), float3(0.0, 0.0, 0.0) };
    float3 bp[4] = { float3(0.0, 0.0, 0.0), float3(0.0, 0.0, 0.0), float3(0.0, 0.0, 0.0), float3(0.0, 0.0, 0.0) };
    [loop]
    for (uint li = 0; li < 128; ++li)
    {
        const float4 cr = g_lamps[li * 6 + 1];
        if (dot(cr.xyz, 1.0) <= 0.0 || cr.w <= 0.0)
        {
            continue;
        }
        const float4 pt = g_lamps[li * 6];
        const float4 p6 = g_lamps[li * 6 + 3];
        const float4 p7 = g_lamps[li * 6 + 4];
        const int type = (int)pt.w;
        const float3 toL = pt.xyz - pw;
        const float len = length(toL);
        const float3 Ld = toL / max(len, 1e-4);
        const float ndl = dot(n, Ld);
        if (ndl <= 0.0)
        {
            continue;
        }
        const float l2 = max(len * len, 1e-4);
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
            const float3 sd = normalize(g_lamps[li * 6 + 2].xyz + 1e-6);
            att *= pow(saturate((dot(sd, -Ld) - p7.x) * p7.y), max(p7.z, 1e-3));
        }
        const float3 c = cr.xyz * (max(cr.w, 0.0) * expo) * att * ndl;
        const float w = dot(c, float3(0.2126, 0.7152, 0.0722));
        if (w <= bw[3])
        {
            continue;
        }
        // sorted insert into the top 4 (bw is kept in falling order; w beats the last one)
        int at = 3;
        [unroll]
        for (int k = 2; k >= 0; --k)
        {
            if (w > bw[k])
            {
                at = k;
            }
        }
        [unroll]
        for (int k2 = 3; k2 > 0; --k2)
        {
            if (k2 > at)
            {
                bw[k2] = bw[k2 - 1];
                bc[k2] = bc[k2 - 1];
                bp[k2] = bp[k2 - 1];
            }
        }
        bw[at] = w;
        bc[at] = c;
        bp[at] = pt.xyz - g_E;
    }
    float3 sum = 0.0;
    const float3 o = p + n * (0.01 + 0.001 * dist);
    [unroll]
    for (int k3 = 0; k3 < 4; ++k3)
    {
        if (bw[k3] <= 0.0)
        {
            continue;
        }
        const float3 toL = bp[k3] - o;
        const float len = length(toL);
        RayDesc ray;
        ray.Origin = o;
        ray.Direction = toL / max(len, 1e-4);
        ray.TMin = 0.02;
        ray.TMax = max(len - 0.25, 0.03);
        RayQuery<RAY_FLAG_FORCE_NON_OPAQUE> q;
        q.TraceRayInline(g_scene, RAY_FLAG_NONE, 0xFF, ray);
        bool blocked = false;
        while (q.Proceed())
        {
            if (q.CandidateType() == CANDIDATE_NON_OPAQUE_TRIANGLE &&
                CasterQ(q.CandidateInstanceIndex(), q.CandidatePrimitiveIndex(), q.CandidateObjectToWorld3x4(), key + (uint)k3 * 7919u))
            {
                blocked = true;
                q.Abort();
            }
        }
        sum += blocked ? 0.0 : bc[k3];
    }
    return sum;
}

// the sky light for a surface facing n (the resolve's own sky, as order-2 SH in the extra row); 0 when not there yet
float3 SkyE(float3 n)
{
    uint er = ER();
    if (g_pos[er + 17].x < 0.5)
    {
        return 0.0;
    }
    float b[9] = { 0.282095, 0.488603 * n.y, 0.488603 * n.z, 0.488603 * n.x, 1.092548 * n.x * n.y, 1.092548 * n.y * n.z,
        0.315392 * (3.0 * n.z * n.z - 1.0), 1.092548 * n.x * n.z, 0.546274 * (n.x * n.x - n.y * n.y) };
    float3 e = 0.0;
    [unroll]
    for (int k = 0; k < 9; ++k)
    {
        e += g_pos[er + 8 + k].rgb * b[k];
    }
    return max(e, 0.0);
}

// albedo for a surface no pixel has shown: the median albedo of this frame's pixels (RtgiCacheResolve)
float3 GuessAlbedo()
{
    return g_stats[23] != 0u ? float3(asfloat(g_stats[20]), asfloat(g_stats[21]), asfloat(g_stats[22])) : 0.3;
}

// G1: the light a ray brings from hit point hp (world - E) on a surface facing nh (back along the ray), at ray length t, seen at
// half-res pixel j (-1 = not on screen). insert: make the cell if it is not there. touch: this counts as the cell being used
// (keeps it relit and in its slot). The relight passes false for both: in game its rays made ~500 cells a pass and kept each
// other's cells "used" forever, so the memory filled (524 k cells within a minute, new surfaces found no cell: their bounce
// then depended on where the camera had been, like a screen-space trail). Only the pixels and the frame's gather keep cells.
float3 CacheLight(float3 hp, float3 nh, int j, bool insert, uint key, bool touch)
{
    float4 camE = CamE();
    float3 pw = hp + g_E;
    float dCam = length(hp - camE.xyz);
    bool created;
    bool taken;
    int slot = RtgiCacheFindAged(RtgiCacheKey(pw, nh, dCam), insert, g_seed, g_maxAge, created, taken);
    float3 albJ = 0.0;
    float3 dirJ = 0.0;
    if (j >= 0)
    {
        PixelLight((uint)j, albJ, dirJ);
    }
    if (slot >= 0 && created)
    {
        if (taken)
        {
            RtgiCacheReset((uint)slot);
        }
        float3 alb = j >= 0 ? albJ : GuessAlbedo();
        float3 dir = j >= 0 ? dirJ : SunAt(hp, nh, dCam, key) + LampsAt(hp, nh, dCam, key);
        RtgiCacheSetGeometry((uint)slot, pw, OctEncode(nh), 2u);
        RtgiCacheSetLight((uint)slot, alb, dir);
        RtgiCacheSetIndirect((uint)slot, 0u, 0.0);
        RtgiCacheTouch((uint)slot, g_seed);
        InterlockedOr(g_cache2[(uint)slot * kRtgiCacheStride + 1], 4u);
        InterlockedAdd(g_stats[6], 1u);
    }
    bool ready = slot >= 0 && RtgiCacheReady((uint)slot);
    if (ready && !created && touch)
    {
        RtgiCacheTouch((uint)slot, g_seed);
    }
    if (j >= 0)
    {
        return albJ * (dirJ + (ready ? RtgiCacheGetIndirect((uint)slot, 0u) : 0.0));
    }
    if (ready)
    {
        return RtgiCacheOutgoing((uint)slot, 0u);
    }
    return GuessAlbedo() * (SunAt(hp, nh, dCam, key) + LampsAt(hp, nh, dCam, key));
}

uint TilesX()
{
    return (g_w + g_tile - 1) / g_tile;
}
uint TilesY()
{
    return (g_h + g_tile - 1) / g_tile;
}
uint SubSize()
{
    return max(g_tile / 2, 1u);
}
uint SubX()
{
    return (g_w + SubSize() - 1) / SubSize();
}
uint SubY()
{
    return (g_h + SubSize() - 1) / SubSize();
}
uint2 PixOf(uint i)
{
    return uint2(i % g_pitch, i / g_pitch);
}

// ---------------------------------------------------------------- per pass ---------------------------------------------------

// statistics [0..15] and the adaptive probes' scratch to zero
[numthreads(64, 1, 1)]
void RtgiClear(uint3 id : SV_DispatchThreadID)
{
    uint nSub = SubX() * SubY();
    if (id.x < nSub + 4u)
    {
        g_scratch[id.x] = 0u;
    }
    if (id.x < 16u)
    {
        g_stats[id.x] = 0u;
    }
}

// G1: the visible pixels' albedo and direct light into their cells (sums, averaged by RtgiCacheResolve)
[numthreads(8, 8, 1)]
void RtgiCacheWrite(uint3 id : SV_DispatchThreadID)
{
    if (id.x >= g_w || id.y >= g_h)
    {
        return;
    }
    uint i = id.y * g_pitch + id.x;
    float4 P = g_pos[i];
    if (P.w <= 0.0 || CamE().w < 0.5)
    {
        return;
    }
    float3 gn = OctDecode(g_nrm[i].zw);
    float3 pw = P.xyz + g_E;
    bool created;
    bool taken;
    int slot = RtgiCacheFindAged(RtgiCacheKey(pw, gn, length(P.xyz - CamE().xyz)), true, g_seed, g_maxAge, created, taken);
    if (slot < 0)
    {
        InterlockedAdd(g_stats[7], 1u);
        return;
    }
    uint b = (uint)slot * kRtgiCacheStride;
    if (created)
    {
        if (taken)
        {
            RtgiCacheReset((uint)slot);
        }
        RtgiCacheSetGeometry((uint)slot, pw, OctEncode(gn), 1u);
    }
    InterlockedOr(g_cache2[b + 1], 1u);
    RtgiCacheTouch((uint)slot, g_seed);
    float3 a;
    float3 d;
    PixelLight(i, a, d);
    InterlockedAdd(g_cache2[b + 7], 1u);
    InterlockedAdd(g_cache2[b + 8], (uint)(a.r * 1024.0 + 0.5));
    InterlockedAdd(g_cache2[b + 9], (uint)(a.g * 1024.0 + 0.5));
    InterlockedAdd(g_cache2[b + 10], (uint)(a.b * 1024.0 + 0.5));
    InterlockedAdd(g_cache2[b + 11], (uint)min(d.r * 64.0 + 0.5, 65535.0));
    InterlockedAdd(g_cache2[b + 12], (uint)min(d.g * 64.0 + 0.5, 65535.0));
    InterlockedAdd(g_cache2[b + 13], (uint)min(d.b * 64.0 + 0.5, 65535.0));
    // the frame's median albedo (64-bin histogram per channel): the guess for surfaces no pixel has shown. Not the mean: a
    // white map on the shed's wall pulled the mean up and toward grey (in-game check: 13 % too bright, the wood's warmth lost)
    uint3 bin = min((uint3)(a * 64.0), 63u);
    InterlockedAdd(g_stats[64 + bin.r], 1u);
    InterlockedAdd(g_stats[128 + bin.g], 1u);
    InterlockedAdd(g_stats[192 + bin.b], 1u);
    InterlockedAdd(g_stats[19], 1u);
}

// G1: per slot: this pass's pixel sums into the cell's light (blended with what it had), statistics; thread 0: the guess
[numthreads(64, 1, 1)]
void RtgiCacheResolve(uint3 id : SV_DispatchThreadID)
{
    if (id.x == 0u)
    {
        uint n = g_stats[19];
        if (n > 0u)
        {
            float m[3];
            [unroll]
            for (uint c = 0; c < 3; ++c)
            {
                uint acc = 0u;
                m[c] = 0.5;
                for (uint k = 0; k < 64; ++k)
                {
                    acc += g_stats[64 + c * 64 + k];
                    if (2u * acc >= n)
                    {
                        m[c] = (k + 0.5) / 64.0;
                        break;
                    }
                }
            }
            g_stats[20] = asuint(m[0]);
            g_stats[21] = asuint(m[1]);
            g_stats[22] = asuint(m[2]);
            g_stats[23] = 1u;
        }
        for (uint k2 = 64; k2 < 256; ++k2)
        {
            g_stats[k2] = 0u;
        }
        g_stats[19] = 0u;
    }
    if (id.x >= kRtgiCacheCap)
    {
        return;
    }
    uint b = id.x * kRtgiCacheStride;
    if (g_cache2[b] == 0u)
    {
        return;
    }
    // live cells only (used within g_maxAge): stale ones keep their slot until a new key takes it over, and counting them
    // filled the count to the capacity in game (2026-10-20 log: 524288 cells, 0 made by rays), which shut the relight's
    // cell making off for good (RtgiRelight's quarter-full limit reads this)
    if (g_seed - g_cache2[b + 21] < g_maxAge)
    {
        InterlockedAdd(g_stats[0], 1u);
    }
    if (g_cache2[b + 21] == g_seed)
    {
        InterlockedAdd(g_stats[1], 1u);   // used this pass
    }
    uint n = g_cache2[b + 7];
    if (n == 0u)
    {
        return;
    }
    float3 a = float3(g_cache2[b + 8], g_cache2[b + 9], g_cache2[b + 10]) / (1024.0 * n);
    float3 d = float3(g_cache2[b + 11], g_cache2[b + 12], g_cache2[b + 13]) / (64.0 * n);
    if ((g_cache2[b + 1] & 4u) != 0u)
    {
        float3 a0;
        float3 d0;
        RtgiCacheGetLight(id.x, a0, d0);
        a = lerp(a0, a, 0.5);   // a cell's pixels change a little as the camera moves: no flicker from that
        d = lerp(d0, d, 0.5);
    }
    RtgiCacheSetLight(id.x, a, d);
    [unroll]
    for (uint k = 7; k <= 13; ++k)
    {
        g_cache2[b + k] = 0u;
    }
    g_cache2[b + 1] |= 4u;
}

// ---- G2 probes ----
void WriteProbe(uint p, int j)
{
    [unroll]
    for (uint k = 0; k < kRec; ++k)
    {
        g_probe[p * kRec + k] = 0.0;
    }
    if (j < 0)
    {
        g_probe[p * kRec] = float4(0.0, 0.0, 0.0, -1.0);
        return;
    }
    float4 P = g_pos[j];
    float4 nn = g_nrm[j];
    g_probe[p * kRec] = float4(P.xyz, (float)j);
    g_probe[p * kRec + 1] = float4(OctDecode(nn.xy), P.w);
    g_probe[p * kRec + 3] = float4(OctDecode(nn.zw), 1.0);
}

[numthreads(8, 8, 1)]
void RtgiProbePlace(uint3 id : SV_DispatchThreadID)
{
    if (id.x >= TilesX() || id.y >= TilesY())
    {
        return;
    }
    uint p = id.y * TilesX() + id.x;
    float2 c = float2(id.xy) * g_tile + g_tile * 0.5 - 0.5;   // no jitter: without history it only adds flicker
    int best = -1;
    float bd = 1e9;
    for (uint y = 0; y < g_tile; ++y)
    {
        for (uint x = 0; x < g_tile; ++x)
        {
            uint2 q = id.xy * g_tile + uint2(x, y);
            if (q.x >= g_w || q.y >= g_h)
            {
                continue;
            }
            uint j = q.y * g_pitch + q.x;
            if (g_pos[j].w <= 0.0)
            {
                continue;
            }
            float d2 = dot(float2(q) - c, float2(q) - c);
            if (d2 < bd)
            {
                bd = d2;
                best = (int)j;
            }
        }
    }
    WriteProbe(p, best);
}

float4 ProbeRec(uint p, uint k, bool fromIn)
{
    return fromIn ? g_probeIn[p * kRec + k] : g_probe[p * kRec + k];
}

float ProbeW(uint p, uint2 q, float3 P, float3 gn, float3 sn, float dist, float sigma, bool fromIn)
{
    float4 r0 = ProbeRec(p, 0, fromIn);
    if (r0.w < 0.0)
    {
        return 0.0;
    }
    float4 r1 = ProbeRec(p, 1, fromIn);
    float4 r3 = ProbeRec(p, 3, fromIn);
    float2 dd = float2(PixOf((uint)r0.w)) - float2(q);
    return RtgiProbeWeight(P, gn, sn, dist, r0.xyz, r3.xyz, r1.xyz, dot(dd, dd), sigma, g_facePow);
}

struct ProbeSum
{
    float3 H;
    float vis;
    float3 bent;
    float3 Hfar;
    float V;
    float w;
};

ProbeSum ZeroSum()
{
    ProbeSum s;
    s.H = 0.0;
    s.vis = 0.0;
    s.bent = 0.0;
    s.Hfar = 0.0;
    s.V = 0.0;
    s.w = 0.0;
    return s;
}

void AddProbe(inout ProbeSum s, uint p, float w)
{
    float4 r2 = g_probeIn[p * kRec + 2];
    s.H += w * r2.rgb;
    s.vis += w * r2.w;
    s.V += w * g_probeIn[p * kRec + 3].w;
    s.bent += w * g_probeIn[p * kRec + 4].xyz;
    s.Hfar += w * g_probeIn[p * kRec + 5].rgb;
    s.w += w;
}

float BaseCover(uint2 q, float3 P, float3 gn, float3 sn, float dist, bool fromIn, inout ProbeSum s)
{
    float wsum = 0.0;
    int2 t = int2(q) / (int)g_tile;
    float sigma = g_tile * 0.75;
    for (int dy = -1; dy <= 1; ++dy)
    {
        for (int dx = -1; dx <= 1; ++dx)
        {
            int2 tt = t + int2(dx, dy);
            if (any(tt < 0) || tt.x >= (int)TilesX() || tt.y >= (int)TilesY())
            {
                continue;
            }
            uint p = tt.y * TilesX() + tt.x;
            float w = ProbeW(p, q, P, gn, sn, dist, sigma, fromIn);
            if (w <= 0.0)
            {
                continue;
            }
            if (fromIn)
            {
                AddProbe(s, p, w);
            }
            wsum += w;
        }
    }
    return wsum;
}

[numthreads(8, 8, 1)]
void RtgiProbeCover(uint3 id : SV_DispatchThreadID)
{
    if (id.x >= SubX() || id.y >= SubY())
    {
        return;
    }
    uint s = id.y * SubX() + id.x;
    uint S = SubSize();
    float2 c = float2(id.xy) * S + S * 0.5 - 0.5;
    int best = -1;
    float bd = 1e9;
    for (uint y = 0; y < S; ++y)
    {
        for (uint x = 0; x < S; ++x)
        {
            uint2 q = id.xy * S + uint2(x, y);
            if (q.x >= g_w || q.y >= g_h)
            {
                continue;
            }
            uint j = q.y * g_pitch + q.x;
            float4 P = g_pos[j];
            if (P.w <= 0.0)
            {
                continue;
            }
            float4 nn = g_nrm[j];
            ProbeSum dummy = ZeroSum();
            if (BaseCover(q, P.xyz, OctDecode(nn.zw), OctDecode(nn.xy), P.w, false, dummy) >= kRtgiCoverMin)
            {
                continue;
            }
            float d2 = dot(float2(q) - c, float2(q) - c);
            if (d2 < bd)
            {
                bd = d2;
                best = (int)j;
            }
        }
    }
    if (best < 0)
    {
        g_scratch[1 + s] = 0u;
        return;
    }
    uint k;
    InterlockedAdd(g_scratch[0], 1u, k);
    uint p = g_nBase + k;
    WriteProbe(p, best);
    g_scratch[1 + s] = p + 1u;
}

groupshared float4 gs_A[64];   // bounce (all rays), sky visibility
groupshared float4 gs_B[64];   // bounce beyond the contact radius, open share
groupshared float3 gs_C[64];   // bent sky direction

[numthreads(64, 1, 1)]
void RtgiProbeTrace(uint3 gid : SV_GroupID, uint gi : SV_GroupIndex)
{
    uint p = gid.y * 256u + gid.x;
    if (p >= g_nBase + g_scratch[0])
    {
        return;
    }
    float4 r0 = g_probe[p * kRec];
    if (r0.w < 0.0)
    {
        return;   // whole group: same probe
    }
    float4 r1 = g_probe[p * kRec + 1];
    float3 sn = r1.xyz;
    float3 gn = g_probe[p * kRec + 3].xyz;
    float dist = r1.w;
    float rc = RtgiContactRadius(dist, PxAngle(), g_tile * 2.0, g_nearScale);
    float3 o = r0.xyz + gn * (0.005 + 0.001 * dist);
    float tmin = 0.02 + 0.002 * dist;
    uint seedP = HashU(p * 2654435761u + PatSeed() * 97u);
    float2 jit = float2(Rand(seedP), Rand(seedP));
    uint seed = HashU(seedP + gi * 7919u + 1u);
    const uint rays = max(p >= g_nBase ? g_adaptRays : g_probeRays, 1u);
    float4 A = 0.0;
    float4 B = 0.0;
    float3 C = 0.0;
    for (uint k = 0; k < rays; ++k)
    {
        float2 u = k == 0 ? RtgiProbeU(gi, jit) : RtgiProbeU(gi, float2(Rand(seed), Rand(seed)));
        float3 d = RtgiProbeDir(sn, gn, CosDir(sn, u));
        RayDesc ray;
        ray.Origin = o;
        ray.Direction = d;
        ray.TMin = tmin;
        ray.TMax = 1e5;
        uint key = HashU(p * 7919u + (gi * 8u + k) * 104729u + PatSeed() * 15485863u);
        float t;
        uint inst;
        uint prim;
        if (!RayHit(ray, key, t, inst, prim))
        {
            A.w += 1.0;
            B.w += 1.0;
            C += d;
            continue;
        }
        float3 hp = o + d * t;
        float3 L = CacheLight(hp, HitNormal(inst, prim, d), HitScreen(hp, HitNormal(inst, prim, d)), (g_insert & 1u) != 0u, key, true);
        L = all(L == L) && all(L < 6e4) ? max(L, 0.0) : 0.0;
        A.rgb += L;
        if (t > rc)
        {
            B.rgb += L;
            B.w += 1.0;
        }
    }
    float inv = 1.0 / rays;
    gs_A[gi] = A * inv;
    gs_B[gi] = B * inv;
    gs_C[gi] = C * inv;
    GroupMemoryBarrierWithGroupSync();
    [unroll]
    for (uint s = 32; s > 0; s >>= 1)
    {
        if (gi < s)
        {
            gs_A[gi] += gs_A[gi + s];
            gs_B[gi] += gs_B[gi + s];
            gs_C[gi] += gs_C[gi + s];
        }
        GroupMemoryBarrierWithGroupSync();
    }
    if (gi == 0)
    {
        g_probe[p * kRec + 2] = gs_A[0] / 64.0;
        g_probe[p * kRec + 3] = float4(gn, gs_B[0].w / 64.0);
        g_probe[p * kRec + 4] = float4(gs_C[0] / 64.0, 0.0);
        g_probe[p * kRec + 5] = float4(gs_B[0].rgb / 64.0, 0.0);
    }
}

// neighbour base probes on the same surface share (radius g_shareRad tiles); in t5, out u1
[numthreads(64, 1, 1)]
void RtgiProbeFilter(uint3 id : SV_DispatchThreadID)
{
    uint p = id.x;
    if (p >= g_nBase + g_scratch[0])
    {
        return;
    }
    [unroll]
    for (uint k = 0; k < kRec; ++k)
    {
        g_probe[p * kRec + k] = g_probeIn[p * kRec + k];
    }
    float4 r0 = g_probeIn[p * kRec];
    if (r0.w < 0.0 || p >= g_nBase || g_shareRad == 0u)
    {
        return;
    }
    float4 r1 = g_probeIn[p * kRec + 1];
    float4 r3 = g_probeIn[p * kRec + 3];
    int2 t = int2(p % TilesX(), p / TilesX());
    int rad = (int)g_shareRad;
    float4 a2 = 0.0;
    float a3 = 0.0;
    float4 a4 = 0.0;
    float4 a5 = 0.0;
    float wsum = 0.0;
    for (int dy = -rad; dy <= rad; ++dy)
    {
        for (int dx = -rad; dx <= rad; ++dx)
        {
            int2 tt = t + int2(dx, dy);
            if (any(tt < 0) || tt.x >= (int)TilesX() || tt.y >= (int)TilesY())
            {
                continue;
            }
            uint q = tt.y * TilesX() + tt.x;
            float4 q0 = g_probeIn[q * kRec];
            if (q0.w < 0.0)
            {
                continue;
            }
            float4 q1 = g_probeIn[q * kRec + 1];
            float4 q3 = g_probeIn[q * kRec + 3];
            float w = (dx == 0 && dy == 0) ? 1.0 : RtgiProbeShare(r0.xyz, r3.xyz, r1.xyz, r1.w, q0.xyz, q3.xyz, q1.xyz, g_facePow);
            a2 += w * g_probeIn[q * kRec + 2];
            a3 += w * q3.w;
            a4 += w * g_probeIn[q * kRec + 4];
            a5 += w * g_probeIn[q * kRec + 5];
            wsum += w;
        }
    }
    float iw = 1.0 / max(wsum, 1e-6);
    g_probe[p * kRec + 2] = a2 * iw;
    g_probe[p * kRec + 3] = float4(r3.xyz, a3 * iw);
    g_probe[p * kRec + 4] = a4 * iw;
    g_probe[p * kRec + 5] = a5 * iw;
}

// ---- G3 contact rays ----
[numthreads(8, 8, 1)]
void RtgiNear(uint3 id : SV_DispatchThreadID)
{
    if (id.x >= g_w || id.y >= g_h)
    {
        return;
    }
    uint i = id.y * g_pitch + id.x;
    float4 P = g_pos[i];
    if (P.w <= 0.0)
    {
        g_work[i] = float4(0.0, 0.0, 0.0, 1.0);
        return;
    }
    float4 nn = g_nrm[i];
    float3 sn = OctDecode(nn.xy);
    float3 gn = OctDecode(nn.zw);
    float rc = RtgiContactRadius(P.w, PxAngle(), g_tile * 2.0, g_nearScale);
    float3 o = P.xyz + gn * (0.005 + 0.001 * P.w);
    float tmin = 0.02 + 0.002 * P.w;
    uint n = max(g_nearRays, 1u);
    float3 Hn = 0.0;
    float V = 0.0;
    for (uint k = 0; k < n; ++k)
    {
        float3 d = RtgiProbeDir(sn, gn, CosDir(sn, Sample2(id.xy, k + 40u)));
        RayDesc ray;
        ray.Origin = o;
        ray.Direction = d;
        ray.TMin = tmin;
        ray.TMax = max(rc, tmin + 1e-3);
        uint key = HashU(i * 7919u + (300u + k) * 104729u + PatSeed() * 15485863u);
        float t;
        uint inst;
        uint prim;
        if (!RayHit(ray, key, t, inst, prim))
        {
            V += 1.0;
            continue;
        }
        float3 hp = o + d * t;
        float3 L = CacheLight(hp, HitNormal(inst, prim, d), HitScreen(hp, HitNormal(inst, prim, d)), (g_insert & 1u) != 0u, key, true);
        Hn += all(L == L) && all(L < 6e4) ? max(L, 0.0) : 0.0;
    }
    g_work[i] = float4(Hn / n, V / n);
}

// the contact result smoothed over its own surface (a-trous weights as rt_denoise_cs.hlsl, step g_step); in t7, out u0
[numthreads(8, 8, 1)]
void RtgiNearFilter(uint3 id : SV_DispatchThreadID)
{
    if (id.x >= g_w || id.y >= g_h)
    {
        return;
    }
    uint i = id.y * g_pitch + id.x;
    float4 P = g_pos[i];
    if (P.w <= 0.0)
    {
        g_work[i] = g_in[i];
        return;
    }
    float3 gn = OctDecode(g_nrm[i].zw);
    float planeTol = 0.02 + 0.004 * P.w * g_step;
    const float kk[5] = { 1.0 / 16.0, 1.0 / 4.0, 3.0 / 8.0, 1.0 / 4.0, 1.0 / 16.0 };
    float4 sum = 0.0;
    float wsum = 0.0;
    [unroll]
    for (int dy = -2; dy <= 2; ++dy)
    {
        [unroll]
        for (int dx = -2; dx <= 2; ++dx)
        {
            int2 q = int2(id.xy) + int2(dx, dy) * (int)g_step;
            if (any(q < 0) || q.x >= (int)g_w || q.y >= (int)g_h)
            {
                continue;
            }
            uint j = q.y * g_pitch + q.x;
            float4 Pq = g_pos[j];
            if (Pq.w <= 0.0)
            {
                continue;
            }
            float3 gnq = OctDecode(g_nrm[j].zw);
            float w = kk[dx + 2] * kk[dy + 2] * exp(-abs(dot(Pq.xyz - P.xyz, gn)) / planeTol) * pow(saturate(dot(gnq, gn)), 8.0);
            sum += w * g_in[j];
            wsum += w;
        }
    }
    g_work[i] = wsum > 1e-6 ? sum / wsum : g_in[i];
}

// ---- each pixel from its probes (+ its contact rays): the GI half of the ray pass's output ----
[numthreads(8, 8, 1)]
void RtgiInterp(uint3 id : SV_DispatchThreadID)
{
    if (id.x >= g_w || id.y >= g_h)
    {
        return;
    }
    uint i = id.y * g_pitch + id.x;
    float4 P = g_pos[i];
    if (P.w <= 0.0)
    {
        return;   // a sky pixel: rt_vis_cs.hlsl's output stays
    }
    float4 nn = g_nrm[i];
    float3 sn = OctDecode(nn.xy);
    float3 gn = OctDecode(nn.zw);
    ProbeSum s = ZeroSum();
    BaseCover(id.xy, P.xyz, gn, sn, P.w, true, s);
    int2 st = int2(id.xy) / (int)SubSize();
    float sigma = SubSize() * 0.75;
    for (int dy = -1; dy <= 1; ++dy)
    {
        for (int dx = -1; dx <= 1; ++dx)
        {
            int2 ss = st + int2(dx, dy);
            if (any(ss < 0) || ss.x >= (int)SubX() || ss.y >= (int)SubY())
            {
                continue;
            }
            uint pa = g_scratch[1 + ss.y * SubX() + ss.x];
            if (pa == 0u)
            {
                continue;
            }
            pa -= 1u;
            float w = ProbeW(pa, id.xy, P.xyz, gn, sn, P.w, sigma, true);
            if (w > 0.0)
            {
                AddProbe(s, pa, w);
            }
        }
    }
    float vis = 0.0;
    float3 bent = 0.0;
    float3 H = 0.0;
    if (s.w > 1e-4)
    {
        float iw = 1.0 / s.w;
        vis = s.vis * iw;
        bent = s.bent * iw;
        H = s.H * iw;
        if ((g_mode & 2u) != 0u)
        {
            float4 c = g_in[i];   // contact: near bounce, open share
            float r = RtgiContactRatio(c.w, s.V * iw);
            vis = saturate(vis * r);
            H = s.Hfar * iw * r + c.rgb;
        }
    }
    else
    {
        // no probe on this surface around: 8 rays of its own (as rt_vis_cs.hlsl)
        InterlockedAdd(g_scratch[1 + SubX() * SubY()], 1u);
        float3 o = P.xyz + gn * (0.005 + 0.001 * P.w);
        float tmin = 0.02 + 0.002 * P.w;
        for (uint k = 0; k < 8u; ++k)
        {
            float3 d = RtgiProbeDir(sn, gn, CosDir(sn, Sample2(id.xy, k)));
            RayDesc ray;
            ray.Origin = o;
            ray.Direction = d;
            ray.TMin = tmin;
            ray.TMax = 1e5;
            uint key = HashU(i * 7919u + (400u + k) * 104729u + PatSeed() * 15485863u);
            float t;
            uint inst;
            uint prim;
            if (!RayHit(ray, key, t, inst, prim))
            {
                vis += 1.0;
                bent += d;
                continue;
            }
            float3 hp = o + d * t;
            float3 L = CacheLight(hp, HitNormal(inst, prim, d), HitScreen(hp, HitNormal(inst, prim, d)), (g_insert & 1u) != 0u, key, true);
            H += all(L == L) && all(L < 6e4) ? max(L, 0.0) : 0.0;
        }
        vis /= 8.0;
        bent /= 8.0;
        H /= 8.0;
    }
    float bl = length(bent);
    float2 oct = OctEncode(bl > 1e-4 ? bent / bl : sn);
    H = all(H == H) && all(H < 6e4) ? H * g_bounce : 0.0;
    vis = vis == vis ? saturate(vis) : 0.0;
    uint4 o0 = g_out[i];
    float2 vs = Unpack2(o0.y);
    g_out[i] = uint4(Pack2(oct.x, oct.y), Pack2(vis, vs.y), Pack2(H.r, H.g), Pack2(H.b, 0.0));
}

// ---- G1 relight: each used cell's own gather (one more bounce), on a budget ----
[numthreads(64, 1, 1)]
void RtgiRelight(uint3 id : SV_DispatchThreadID)
{
    if (id.x >= kRtgiCacheCap)
    {
        return;
    }
    uint b = id.x * kRtgiCacheStride;
    if (g_cache2[b] == 0u || (g_cache2[b + 1] & 4u) == 0u)
    {
        return;
    }
    uint every = max(g_cellEvery, 1u);
    if ((id.x % every) != (g_seed % every) || g_seed - g_cache2[b + 21] > 120u)
    {
        return;   // not this pass's share, or not used for 2 s (kept as it is)
    }
    InterlockedAdd(g_stats[2], 1u);
    float3 pw = float3(asfloat(g_cache2[b + 4]), asfloat(g_cache2[b + 5]), asfloat(g_cache2[b + 6]));
    float3 n = OctDecode(RtgiUnpack2(g_cache2[b + 2]));
    float3 p = pw - g_E;
    float dist = length(p - CamE().xyz);
    float3 o = p + n * (0.01 + 0.001 * dist);
    uint seed = HashU(id.x * 2654435761u + g_seed * 97u);
    uint R = max(g_cellRays, 1u);
    float3 Hs = 0.0;
    float V = 0.0;
    float3 bent = 0.0;
    // Relight rays make cells only while the memory is under a quarter full (g_stats[0]: this pass's count, RtgiCacheResolve),
    // and never count as "use": cells made this way give their slot back after g_maxAge unless a gather ray needs them. Making
    // them without a limit filled the memory in game (2026-10-20: new surfaces then found no cell and the trail grew); not
    // making them at all cut the bounce of the bounce off screen (shed 7 % dark).
    const bool make = (g_insert & 1u) != 0u && g_stats[0] < (kRtgiCacheCap >> 2);
    for (uint k = 0; k < R; ++k)
    {
        float3 d = CosDir(n, float2(Rand(seed), Rand(seed)));
        RayDesc ray;
        ray.Origin = o;
        ray.Direction = d;
        ray.TMin = 0.02 + 0.002 * dist;
        ray.TMax = 1e5;
        uint key = HashU(id.x * 7919u + (500u + k) * 104729u + g_seed * 15485863u);
        float t;
        uint inst;
        uint prim;
        if (!RayHit(ray, key, t, inst, prim))
        {
            V += 1.0;
            bent += d;
            continue;
        }
        float3 hp = o + d * t;
        float3 L = CacheLight(hp, HitNormal(inst, prim, d), HitScreen(hp, HitNormal(inst, prim, d)), make, key, false);
        Hs += all(L == L) && all(L < 6e4) ? max(L, 0.0) : 0.0;
    }
    float bl = length(bent);
    float3 E = Hs / R + (V / R) * SkyE(bl > 1e-4 ? bent / bl : n);
    // a cell no pixel has shown: its sun again (it moves; one shadow ray)
    if ((g_cache2[b + 1] & 1u) == 0u)
    {
        float3 a;
        float3 dOld;
        RtgiCacheGetLight(id.x, a, dOld);
        RtgiCacheSetLight(id.x, a, SunAt(p, n, dist, seed) + LampsAt(p, n, dist, seed));
    }
    uint cnt = g_cache2[b + 3];
    // steady: the last ~12 relights (4 rays each, every 2nd pass: ~0.4 s at 60 passes / s) instead of ~4, so the light the
    // gathers read off the memory does not flicker in low light (few rays find the lit spots); a lamp switched on or off takes
    // that long to settle
    float al = max(1.0 / (cnt + 1.0), (g_insert & 2u) != 0u ? 1.0 / 12.0 : 0.25);
    float3 prev = RtgiCacheGetIndirect(id.x, 0u);
    float3 next = lerp(prev, E, al);
    RtgiCacheSetIndirect(id.x, 0u, all(next == next) && all(next < 6e4) ? next : prev);
    g_cache2[b + 3] = min(cnt + 1u, 1000u);
}
