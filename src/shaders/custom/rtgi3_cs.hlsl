// RTGI v3 (ADR-0058, 2026-10-22; design analysis/rtgi_v3_design.md): the light volume, the surface memory and the near field,
// D3D12, inline ray queries, one entry point per pass (dxc cs_6_5 -I src/shaders/common; tests/rt/build_rtgi3.bat ->
// rtgi3_<Entry>.cso). Offline first (tests/rt/rtgi3_offline.cpp on the scored snapshots); in game it would run in the ray pass's
// submission after rt_vis_cs.hlsl, as RTGI v2 does, with the resolve moved to D3D11.
//
// Per pass, in this order:
//   Rtgi3Clear        counters to zero; this pass's fixed-point scale (the last pass's brightest direct light); the slow global
//                     albedo guess from last pass's histogram
//   Rtgi3SurfWrite    visible pixels: albedo + direct light (exposure-free) summed into their surface memory cells
//   Rtgi3SurfResolve  the cells touched this pass: their running means
//   Rtgi3ProbeTrace   the listed probes (CPU schedule: probes new to a box first, then by age), g_rays rays each, spherical
//                     Fibonacci turned by a random rotation per update (keyed by the probe's world index and update count);
//                     hit: surface memory light + the volume's own light at the hit (more bounces every update); miss: the sky
//   Rtgi3ProbeBlend   per listed probe: irradiance texels (E_far, V_far, E_full, sky), distance texels, blended over updates
//                     (n / (n + 1) up to g_hyst, faster on a confirmed change), relocation out of geometry, inside test
//   Rtgi3Near         each pixel: g_nearRays short rays out to the near radius of its box (and of the next box, for the border
//                     band): the light of what they hit within it and the open share beyond it
//   Rtgi3NearFilter   the two near results smoothed over their own surface (a-trous, as RTGI v2's)
//   Rtgi3Resolve      each pixel: E = E_far x clamp(V_pixel / V_far, 0, 2) + L_near per box, blended across box borders
//                     (near field off: E_full); light-buffer units; w = the share the volume holds (the rest: Fox's ambient)
//   Rtgi3FrontTest    once: which winding DXR calls the front of the game's surfaces (camera rays to visible pixels)
//
// t0 TLAS, t1 positions (world - E, w distance; extra row as rt_prep_cs.hlsl: 0 sun, 1..3 camera rows, 4 projection,
// 5 centre offset + full size, 6 camera - E, 7 sun colour, 8..16 sky irradiance SH, 17 SH valid, 18 exposure), t2 normals (oct
// shading xy, oct geometric zw), t3 this frame's vertices (w flag), t4 albedo / direct per pixel (halves), t5 the lamp memory,
// t6 persistent world vertices, t7 probe list, t8 / t9 pass inputs, t10 screen probes in (round 2); u0 irradiance texels, u1
// distance texels, u2 probe state (2 x uint4 per probe), u3 ray results, u4 surface memory, u5 / u6 pass outputs, u7 the result,
// u8 statistics, u9 screen probes out, u10 their scratch (round 2); b0 parameters, b1 the pass's own constants.
// Round 2 adds Rtgi3SpClear / SpPlace / SpCover / SpTrace / SpFilter and Rtgi3Resolve2 (end of the file); Rtgi3Near then traces
// the contact radius only. Round 3 adds the surface probes (rtgi3_sprobe.hlsli; Rtgi3PTouch / PTrace / PBlend, ray side) and the
// current-frame passes Rtgi3Contact + Rtgi3Resolve3 (apply side); u11 / u12 hold the probes.
// In game (V3-2, mgsvcs_rtgi3.h, 2026-10-22): every pass runs in the ray pass's submission after rt_vis_cs.hlsl, on the ray
// frame (the contact pass and the resolve too, for now); Rtgi3Resolve3 with g_flags bit 26 packs its result into the ray output
// (u13) in RTGI v2's layout, so the D3D11 resolve, apply and takeover stay as they are. t4's w = 1 marks Fox's moving objects
// (its object velocity: characters, also wind-swayed trees), which with bit 27 take the volume + the contact pass.

RaytracingAccelerationStructure g_scene : register(t0);
StructuredBuffer<float4> g_pos : register(t1);
StructuredBuffer<float4> g_nrm : register(t2);
StructuredBuffer<float4> g_vb : register(t3);
StructuredBuffer<uint4> g_ad : register(t4);
StructuredBuffer<float4> g_lamps : register(t5);
StructuredBuffer<float4> g_tab : register(t6);
StructuredBuffer<uint> g_list : register(t7);
StructuredBuffer<float4> g_in0 : register(t8);
StructuredBuffer<float4> g_in1 : register(t9);
StructuredBuffer<float4> g_spIn : register(t10);   // round 2: screen probes (filtered)
StructuredBuffer<float4> g_in2 : register(t11);    // round 3: the contact pass's local means, lower level
StructuredBuffer<float4> g_in3 : register(t12);    // ... upper level
StructuredBuffer<float4> g_triAlb : register(t13); // debug (g_flags bit 20): the reference's albedo per triangle
static uint g_hitPrim = 0xffffffffu;               // the triangle HitLight is lighting (set by the caller; debug only)
RWStructuredBuffer<uint4> g_irr : register(u0);
RWStructuredBuffer<uint> g_dist : register(u1);
RWStructuredBuffer<uint4> g_state : register(u2);
RWStructuredBuffer<uint4> g_rayOut : register(u3);
RWStructuredBuffer<uint> g_surf : register(u4);
RWStructuredBuffer<float4> g_out0 : register(u5);
RWStructuredBuffer<float4> g_out1 : register(u6);
RWStructuredBuffer<float4> g_final : register(u7);
RWStructuredBuffer<uint> g_stats : register(u8);
RWStructuredBuffer<float4> g_sp : register(u9);       // round 2: screen probes being written
RWStructuredBuffer<uint> g_spScratch : register(u10); // round 2: adaptive probes, sub-tile map, pixels with no probe
RWStructuredBuffer<uint> g_pk : register(u11);        // round 3: surface probe keys and state, then this pass's touched list
RWStructuredBuffer<float4> g_pd : register(u12);      // round 3: surface probe records, then the trace's scratch
RWStructuredBuffer<uint4> g_rtOut : register(u13);    // in game (bit 26): the ray pass's output (rt_vis_cs.hlsl's u0), GI half

cbuffer Rtgi3Params : register(b0)
{
    uint g_pitch;
    uint g_w;
    uint g_h;
    uint g_pass;          // pass number: ages, the per-pixel subset
    float3 g_E;           // world origin of the positions
    float g_expoCb;       // exposure-free scale: (reference exposure 8e-5) / this frame's exposure (1 offline); 0 = from the
                          // positions' extra row (in game: Rtgi3Expo)
    uint3 g_n;            // probes per box
    uint g_boxes;
    float g_s0;           // spacing of box 0 (m)
    float g_mult;         // spacing ratio between boxes
    float g_band;         // box border band (probe spacings) over which a box hands over to the next
    float g_nearScale;    // near radius / box spacing
    int4 g_org[6];        // each box's first global probe index
    uint g_rays;          // rays per probe update
    uint g_listCount;     // probes listed this pass
    uint g_nearRays;
    uint g_flags;         // bit 0 leaves by where they are, 1 lamps for unseen surfaces, 2 strict screen hits, 3 DXR's front =
                          // the game's back, 4 near field, 5 relocation, 6 surface writes from a quarter of the pixels a pass,
                          // 7 unseen surfaces take the coarse layer's albedo (else the slow global median), 8 debug: no sky
                          // light in the rays (the bounce alone), 9 pixels drop the probes a wall hides (visibility rays),
                          // 10 unused, 11 near-field rays keyed by the surface's world cell, 12 round 2: screen probes trace to
                          // the sky (their own sky light per ray, any distance; the volume only lights their hits), 13 round
                          // 2: hits on surfaces pixels have shown take those pixels' own GI (Rtgi3SurfGI), not the volume's,
                          // 14 round 3: the probes' direction term turns their light to each pixel's shading normal, 15
                          // round 3: no sharing between neighbour probes, 16 round 3: the contact pass against its own local
                          // mean (t11 / t12), not against the probes' rays, 17 round 3: the contact pass's directions fixed in
                          // the world (Rtgi3ContactW; the harness picks the pass); 18-25: tests/rt/rtgi3_offline.cpp's
                          // flagsNow; 26 in game: Rtgi3Resolve3 writes u13 in RTGI v2's layout, 27 in game: the pixels t4
                          // marks as moving objects take the volume + the contact pass (no surface probes on them)
    float g_hyst;         // irradiance: most of the old value a probe keeps per update
    float g_distHyst;
    float g_change;       // relative change of a probe's mean light that counts as "the light changed" (twice in a row)
    float g_changeH;      // the hysteresis then
    float g_normalBias;   // x spacing
    float g_viewBias;     // x spacing
    float g_leaf;         // share of the rays a leaf card stops
    float g_bounce;       // bounce strength (1 = physical)
    float g_bleed;        // 1 = the surfaces' colour in the bounce, 0 = grey (luminance kept)
    float g_albMax;
    float g_rayClamp;     // largest ray radiance, x the frame's sun light (fireflies); 0 = off
    float g_maxDistMul;   // a box's distance texels hold up to this x its spacing
    uint g_maxAge;        // passes an unused surface cell keeps its slot
    uint g_relocN;        // probes move out of geometry during their first updates only
    float g_minFront;     // a probe closer than this x spacing to a surface moves away from it
    float g_insideShare;  // back faces in more than this share of a probe's rays: the probe is inside a wall
    uint g_round;         // 1: volume + per-pixel near field (round 1); 2: volume + screen probes + contact rays (round 2);
                          // 3: surface probes + the current-frame contact pass, the volume as fallback (round 3)
    uint g_spTile;        // round 2: screen probe tile (half-res pixels)
    uint g_spRays;        // x 64 rays per base screen probe
    uint g_spAdaptRays;   // x 64 rays per adaptive screen probe
    uint g_spShare;       // probe sharing radius (tiles)
    uint g_spBase;        // base screen probes (tiles)
    float g_facePow;      // probe facing exponent (pixel weights)
    float g_contactK;     // contact radius / distance
    float g_pS0;          // round 3: the finest surface-probe spacing (m)
    float g_pK;           // round 3: probe spacing per metre of camera distance (a world constant, not pixels)
    uint g_pLevels;       // round 3: probe levels (spacing g_pS0 x 2^l)
    float g_pHyst;        // round 3: most of the old value a probe keeps per update
    float g_pRcK;         // round 3: contact radius / the level's spacing
    uint g_pBudget;       // round 3: probes updated per pass, at most
    float g_pThick;       // round 3: the contact pass's thickness / its radius
    uint g_pSlices;       // round 3: the contact pass's slice directions
    uint g_pLoops;        // round 3: rays per probe update = kPRays x this
    float g_pDirK;        // round 3: strength of the probes' direction term
};

cbuffer Rtgi3Pass : register(b1)
{
    uint g_mode;
    uint g_step;
    uint g_p2;
    uint g_epoch;         // in game: mixed into the surface memory's and the surface probes' keys; a new one (the switch on
                          // again after a long time off) leaves the old, stale entries unfound until their slots are reused
};

// The exposure-free scale. The harness passes it (1: its light buffer is the reference); in game it is 0 here and comes from
// Fox's exposure in the positions' extra row (row 18, rt_prep_cs.hlsl), so the memory never holds the eye adaptation.
static const float kRtgi3RefExpo = 8e-5;
float Rtgi3Expo()
{
    if (g_expoCb > 0.0)
    {
        return g_expoCb;
    }
    float4 ex = g_pos[g_h * g_pitch + 18u];
    return (ex.w > 0.5 && ex.x > 1e-12) ? kRtgi3RefExpo / ex.x : 1.0;
}
#define g_expo Rtgi3Expo()

#define RTGI3_IRR(i) g_irr[i]
#define RTGI3_DIST(i) g_dist[i]
#define RTGI3_STATE(p) g_state[(p) * 2u]
#define RTGI3_STATE1(p) g_state[(p) * 2u + 1u]
#define RTGI3_SURF g_surf
bool ProbeVisible(float3 a, float3 b);
#define RTGI3_VISIBLE(a, b) ProbeVisible(a, b)

#include "rtgi3_volume.hlsli"
#include "rtgi3_surface.hlsli"
#include "rtgi_probe.hlsli"
#include "rtgi3_sprobe.hlsli"

static const float kPi = 3.14159265;
static const float kMissT = 60000.0;

// statistics slots (u8): [0..15] per-pass counters, cleared by Rtgi3Clear
static const uint kStProbes = 0u, kStRays = 1u, kStBack = 2u, kStInside = 3u, kStReloc = 4u, kStFast = 5u, kStTouched = 6u,
                  kStMade = 7u, kStNoSlot = 8u, kStFront = 9u, kStFrontBack = 10u, kStNear = 11u, kStFresh = 12u,
                  kStNoProbe = 13u;
static const uint kStMaxDir = 16u, kStScale = 17u, kStGuess = 18u, kStGuessOk = 21u, kStPix = 22u, kStMaxGI = 24u, kStGIScale = 25u,
                  kStObj = 26u,   // in game: this pass's pixels on moving objects (cleared by Rtgi3Clear)
                  kStHist = 64u;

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

float IGN(float2 p)
{
    return frac(52.9829189 * frac(dot(p, float2(0.06711056, 0.00583715))));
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

// the near field's samples: one fixed pattern per pixel (RTGI v2's steady rays)
float2 NearSample(uint2 px, uint k)
{
    float2 off = float2(IGN(float2(px)), IGN(float2(px) + float2(23.0, 71.0)));
    return frac(float2(k * 0.7548776662, k * 0.5698402910) + off);
}

// ... or fixed to the surface (g_flags bit 11): the pattern keyed by the world cell the point lies in (cell = the box spacing /
// 16), so a point keeps its rays however the camera moves (the camera walk: per-pixel patterns made the near field the largest
// share of the change on surfaces that did not change)
float2 NearSampleW(float3 pw, float cell, uint k)
{
    int3 c = int3(floor(pw / cell));
    uint h = HashU((uint)c.x * 73856093u ^ HashU((uint)c.y * 19349663u ^ HashU((uint)c.z * 83492791u)));
    float2 off = float2((h & 0xffffu) * (1.0 / 65536.0), (h >> 16) * (1.0 / 65536.0));
    return frac(float2(k * 0.7548776662, k * 0.5698402910) + off);
}

float Lum(float3 c)
{
    return dot(c, float3(0.2126, 0.7152, 0.0722));
}

// ---- the ray pass's world rules (as rt_vis_cs.hlsl / rtgi_v2_cs.hlsl) ----
float Flag(uint inst, uint prim)
{
    return inst == 0 ? g_vb[prim * 3].w : g_tab[prim * 3].w;
}

bool LeafFixed()
{
    return (g_flags & 1u) != 0u;
}

bool LeafPasses(uint prim, uint rayKey)
{
    return (HashU(prim * 0x9e3779b9u ^ rayKey) >> 8) * (1.0 / 16777216.0) >= g_leaf;
}

// a leaf card stops a ray or lets it through by where it is (25 cm cells), the same answer for every ray kind (rt_vis_cs.hlsl)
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

bool IsCard(uint inst, uint prim)
{
    return abs(Flag(inst, prim) - 2.0) < 0.5;
}

// casters for shadow rays (sun, lamps): leaf cards by their share, characters (flag 3) not at all
bool CasterQ(uint inst, uint prim, float3x4 otw, uint rayKey)
{
    float w = Flag(inst, prim);
    if (w < 1.5)
    {
        return w > 0.5;
    }
    if (w < 2.5)
    {
        return LeafFixed() ? CardBlocksFixed(inst, prim, otw, g_leaf) : !LeafPasses(prim, rayKey);
    }
    return false;
}

// nearest hit, leaf cards letting a share through; front = DXR's front face of the hit
bool RayHit3(RayDesc ray, uint rayKey, out float tHit, out uint hitInst, out uint hitPrim, out bool front)
{
    tHit = 0.0;
    hitInst = 0;
    hitPrim = 0;
    front = true;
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
        front = qc.CommittedTriangleFrontFace();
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
            bool passes = LeafFixed() ? !CardBlocksFixed(inst, prim, q.CandidateObjectToWorld3x4(), g_leaf) : LeafPasses(prim, rayKey);
            if (!(IsCard(inst, prim) && passes))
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
    front = q.CommittedTriangleFrontFace();
    return true;
}

// nothing solid between a and b (leaf cards do not hide a probe: they let light through)
bool ProbeVisible(float3 a, float3 b)
{
    float3 d = b - a;
    float l = length(d);
    if (l < 1e-4)
    {
        return true;
    }
    RayDesc ray;
    ray.Origin = a;
    ray.Direction = d / l;
    ray.TMin = 0.0;
    ray.TMax = l;
    RayQuery<RAY_FLAG_FORCE_NON_OPAQUE | RAY_FLAG_ACCEPT_FIRST_HIT_AND_END_SEARCH> q;
    q.TraceRayInline(g_scene, RAY_FLAG_NONE, 0xFF, ray);
    while (q.Proceed())
    {
        if (q.CandidateType() == CANDIDATE_NON_OPAQUE_TRIANGLE && !IsCard(q.CandidateInstanceIndex(), q.CandidatePrimitiveIndex()))
        {
            q.CommitNonOpaqueTriangleHit();
        }
    }
    return q.CommittedStatus() == COMMITTED_NOTHING;
}

// a back face of a one-sided surface (cards and bone-weighted draws count as two-sided)
bool IsBack(uint inst, uint prim, bool front)
{
    if (Flag(inst, prim) > 1.5)
    {
        return false;
    }
    return front == ((g_flags & 8u) != 0u);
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

// ---- this pass's frame (the positions' extra row) ----
uint ER()
{
    return g_h * g_pitch;
}

float4 CamE()
{
    return g_pos[ER() + 6];
}

// the half-res pixel that shows point h (world - E) facing nh, or -1 (rtgi_v2_cs.hlsl HitScreen, strict with g_flags bit 2)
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
    const bool strict = (g_flags & 4u) != 0u;
    if (P.w <= 0.0 || length(P.xyz - h) > (strict ? 0.02 + 0.01 * P.w : 0.05 + 0.02 * P.w))
    {
        return -1;
    }
    if (strict && dot(Rtgi3OctDecode(g_nrm[j].zw), nh) < 0.5)
    {
        return -1;
    }
    return (int)j;
}

void PixelLight(uint j, out float3 alb, out float3 dir)
{
    uint4 a = g_ad[j];
    float2 x = Rtgi3Half2(a.x);
    float2 y = Rtgi3Half2(a.y);
    float2 z = Rtgi3Half2(a.z);
    alb = float3(x, y.x);
    dir = float3(y.y, z);
    alb = all(alb == alb) ? saturate(alb) : 0.0;
    dir = all(dir == dir) && all(dir < 6e4) ? max(dir, 0.0) : 0.0;
}

// the sun / moon at p (world - E) facing n through one shadow ray; light-buffer units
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

// the lamps' direct light at a point no pixel shows: the 4 lighting it most, a shadow ray each (rtgi_v2_cs.hlsl LampsAt)
float3 LampsAt(float3 p, float3 n, float dist, uint key)
{
    if ((g_flags & 2u) == 0u)
    {
        return 0.0;
    }
    const float3 pw = p + g_E;
    const float4 ex = g_pos[ER() + 18];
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
            float qq = l2 * l2;
            qq = qq * qq;
            qq = qq * qq;
            att = (1.0 - qq * p6.z) / l2;
        }
        att = clamp(att, 0.0, 100.0);
        if (type == 1 || type == 2)
        {
            const float3 sd = normalize(g_lamps[li * 6 + 2].xyz + 1e-6);
            att *= pow(saturate((dot(sd, -Ld) - p7.x) * p7.y), max(p7.z, 1e-3));
        }
        const float3 c = cr.xyz * (max(cr.w, 0.0) * expo) * att * ndl;
        const float w = Lum(c);
        if (w <= bw[3])
        {
            continue;
        }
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

// the sky as order-2 SH in the extra row (irradiance: bands x pi, 2pi/3, pi/4)
void SkyBasis(float3 n, out float b[9])
{
    b[0] = 0.282095;
    b[1] = 0.488603 * n.y;
    b[2] = 0.488603 * n.z;
    b[3] = 0.488603 * n.x;
    b[4] = 1.092548 * n.x * n.y;
    b[5] = 1.092548 * n.y * n.z;
    b[6] = 0.315392 * (3.0 * n.z * n.z - 1.0);
    b[7] = 1.092548 * n.x * n.z;
    b[8] = 0.546274 * (n.x * n.x - n.y * n.y);
}

// the sky irradiance on a surface facing n (light-buffer units)
float3 SkyE(float3 n)
{
    uint er = ER();
    if (g_pos[er + 17].x < 0.5)
    {
        return 0.0;
    }
    float b[9];
    SkyBasis(n, b);
    float3 e = 0.0;
    [unroll]
    for (int k = 0; k < 9; ++k)
    {
        e += g_pos[er + 8 + k].rgb * b[k];
    }
    return max(e, 0.0);
}

// the sky seen along d, in the gather's units (pi x radiance): the irradiance SH back to radiance (bands / (1, 2/3, 1/4))
float3 SkyRad(float3 d)
{
    uint er = ER();
    if (g_pos[er + 17].x < 0.5 || (g_flags & 256u) != 0u)
    {
        return 0.0;
    }
    float b[9];
    SkyBasis(d, b);
    const float f[9] = { 1.0, 1.5, 1.5, 1.5, 4.0, 4.0, 4.0, 4.0, 4.0 };
    float3 e = 0.0;
    [unroll]
    for (int k = 0; k < 9; ++k)
    {
        e += g_pos[er + 8 + k].rgb * (b[k] * f[k]);
    }
    return max(e, 0.0);
}

float3 Bleed(float3 a)
{
    return lerp(Lum(a).xxx, a, g_bleed);
}

float3 GuessAlbedo(float3 pw)
{
    float3 a;
    if ((g_flags & 128u) != 0u && S3CoarseAlbedo(pw, a))
    {
        return a;
    }
    return g_stats[kStGuessOk] != 0u ? float3(asfloat(g_stats[kStGuess]), asfloat(g_stats[kStGuess + 1]), asfloat(g_stats[kStGuess + 2]))
                                     : 0.3;
}

// the volume's light at a hit (exposure-free): the boxes' E_full; where no box holds the point, the open sky's
float3 IndirectAt(float3 hp, float3 nh, float3 v)
{
    float inRange;
    float found;
    float3 E = Rtgi3LookupFull(hp, nh, nh, v, inRange, found);
    E = found > 1e-4 ? E * (inRange / found) : 0.0;
    return E + (1.0 - inRange) * SkyE(nh) * g_expo;
}

// the indirect light at a ray hit in round 3: the surface probes there, at the level the hit's camera distance reads (E_beyond +
// L_c: all their rays); the volume's where none is ready
float3 PIndirect(float3 hp, float3 nh, float3 v)
{
    float dist = length(hp - CamE().xyz);
    uint l = (uint)round(PLevelF(dist));
    PSample r;
    if ((g_flags & 4194304u) != 0u)
    {
        r = PGatherOne(l, hp + g_E, nh);
    }
    else
    {
        r = PGather(l, hp + g_E, nh, nh);
    }
    float conf = saturate(r.w / kPCoverFull);
    float3 Ep = r.w > 1e-6 ? (r.E + r.Lc) / r.w : 0.0;
    if (conf >= 0.999)
    {
        return Ep;
    }
    return conf * Ep + (1.0 - conf) * IndirectAt(hp, nh, v);
}

// What a ray brings back from hit point hp (world - E) on a surface facing nh, the ray arriving along -v: albedo x (direct + the
// volume's indirect light), exposure-free, the gather's units.
// j >= 0: the hit is a visible pixel (the near field's strict screen test): that pixel's own albedo and direct light, exact.
// A surface pixels have shown: its cell's albedo and direct light (the screen's: Fox's own shadows, every light; an average over
// the 0.5 m cell, right in the mean). A surface no pixel has shown: the sun through a shadow ray at the hit point itself, plus the
// lamps, which are kept in a cell made here (lamp light varies slowly; the sun's does not: in the shed snapshot every bit of warm
// bounce comes from sun patches behind the camera).
// The volume's light at the hit: the cell's cached copy (S3GetIndirect), asked again every kS3IndAge passes.
float3 HitLight(float3 hp, float3 nh, float3 v, uint key, int j)
{
    float3 pw = hp + g_E;
    bool created;
    bool taken;
    int slot = S3Find(S3Key(pw, nh), true, g_pass, g_maxAge, created, taken);
    float3 alb;
    float3 dir;
    float dist = length(hp - CamE().xyz);
    bool seen = j >= 0;
    if (j >= 0)
    {
        PixelLight((uint)j, alb, dir);
        dir *= g_expo;
        if (slot >= 0 && !created)
        {
            S3Use((uint)slot, g_pass);
        }
    }
    else if (slot >= 0 && !created && S3Ready((uint)slot))
    {
        S3GetLight((uint)slot, alb, dir);
        S3Use((uint)slot, g_pass);
        seen = (g_surf[(uint)slot * kS3Stride + 1u] & 1u) != 0u;
        if (!seen && (g_flags & 16777216u) == 0u)
        {
            // a cell a ray made keeps the lamps' light it found (slow to change), not the albedo guess of that moment: made in
            // the first pass, before the guess was ready, it kept a flat 0.3 grey for good (the shed: r/g 1.05 against the
            // truth's 1.30; 1.19 with the reference's own albedo on these hits)
            alb = GuessAlbedo(pw);
        }
    }
    else
    {
        alb = GuessAlbedo(pw);
        dir = LampsAt(hp, nh, dist, key) * g_expo;
    }
    // debug: hits take the reference's own albedo (bit 20: every hit; bit 21: only those on a surface no pixel has shown)
    if ((g_flags & 1048576u) != 0u && g_hitPrim != 0xffffffffu && (!seen || (g_flags & 2097152u) == 0u))
    {
        alb = saturate(g_triAlb[g_hitPrim].rgb);
    }
    if (slot >= 0 && created)
    {
        if (taken)
        {
            S3Reset((uint)slot);
        }
        if (j < 0)
        {
            S3SetLight((uint)slot, alb, dir);
            InterlockedOr(g_surf[(uint)slot * kS3Stride + 1u], 2u | 4u);
            InterlockedAdd(g_stats[kStMade], 1u);
        }
        S3Use((uint)slot, g_pass);
    }
    if (!seen)
    {
        dir += SunAt(hp, nh, dist, key) * g_expo;
    }
    // the indirect light at the hit: on a surface pixels have shown, the GI those pixels got (round 2, bit 13: measured at the
    // surface by the screen probes, so a lit room's warm bounce compounds as in the truth); elsewhere the light volume's
    float3 Ei;
    if (g_round == 3u)
    {
        Ei = PIndirect(hp, nh, v);
    }
    else if (!((g_flags & 8192u) != 0u && seen && slot >= 0 && S3GetGI((uint)slot, Ei)))
    {
        Ei = IndirectAt(hp, nh, v);
    }
    float3 L = Bleed(min(alb, g_albMax)) * (dir + Ei) * g_bounce;
    return all(L == L) && all(L < 6e4) ? max(L, 0.0) : 0.0;
}

// ---------------------------------------------------------------- passes ---------------------------------------------------------

[numthreads(64, 1, 1)]
void Rtgi3Clear(uint3 id : SV_DispatchThreadID)
{
    if (id.x < 16u)
    {
        g_stats[id.x] = 0u;
    }
    if (id.x != 0u)
    {
        return;
    }
    g_stats[kStObj] = 0u;
    // this pass's fixed-point scale: 4095 = the last pass's brightest direct light (exposure-free); first pass: the sun's
    float mx = asfloat(g_stats[kStMaxDir]);
    if (!(mx > 0.0))
    {
        mx = max(Lum(max(g_pos[ER() + 7].rgb, 0.0)) * g_expo * 2.0, 1e-3);
    }
    g_stats[kStScale] = asuint(4095.0 / mx);
    g_stats[kStMaxDir] = 0u;
    // the same for the GI the pixels write back (round 2), from the last pass's brightest
    float mg = asfloat(g_stats[kStMaxGI]);
    g_stats[kStGIScale] = asuint(4095.0 / (mg > 0.0 ? mg : mx));
    g_stats[kStMaxGI] = 0u;
    // the global albedo guess: last pass's median, blended slowly (the frame's own median jumped with the view in RTGI v2)
    uint n = g_stats[kStPix];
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
                acc += g_stats[kStHist + c * 64 + k];
                if (2u * acc >= n)
                {
                    m[c] = (k + 0.5) / 64.0;
                    break;
                }
            }
        }
        bool had = g_stats[kStGuessOk] != 0u;
        [unroll]
        for (uint c2 = 0; c2 < 3; ++c2)
        {
            float old = asfloat(g_stats[kStGuess + c2]);
            // 1/64 per pass (was 1/8): surfaces no pixel has shown take this guess every pass (round 4), so a guess that
            // follows the view turned the camera walk's bounce with it (canyon 1.9 -> 6.3 % of the pixels > 3 % per frame)
            g_stats[kStGuess + c2] = asuint(had ? lerp(old, m[c2], g_round == 3u ? 1.0 / 64.0 : 0.125) : m[c2]);
        }
        g_stats[kStGuessOk] = 1u;
    }
    for (uint k2 = 0; k2 < 192; ++k2)
    {
        g_stats[kStHist + k2] = 0u;
    }
    g_stats[kStPix] = 0u;
}

[numthreads(8, 8, 1)]
void Rtgi3SurfWrite(uint3 id : SV_DispatchThreadID)
{
    if (id.x >= g_w || id.y >= g_h)
    {
        return;
    }
    if ((g_flags & 64u) != 0u && ((id.x & 1u) + 2u * (id.y & 1u)) != (g_pass & 3u))
    {
        return;
    }
    uint i = id.y * g_pitch + id.x;
    float4 P = g_pos[i];
    if (P.w <= 0.0)
    {
        return;
    }
    float3 gn = Rtgi3OctDecode(g_nrm[i].zw);
    float3 pw = P.xyz + g_E;
    bool created;
    bool taken;
    int slot = S3Find(S3Key(pw, gn), true, g_pass, g_maxAge, created, taken);
    if (slot < 0)
    {
        InterlockedAdd(g_stats[kStNoSlot], 1u);
        return;
    }
    uint b = (uint)slot * kS3Stride;
    if (created && taken)
    {
        S3Reset((uint)slot);
    }
    float3 a;
    float3 d;
    PixelLight(i, a, d);
    d *= g_expo;
    const float scale = asfloat(g_stats[kStScale]);
    uint seed = HashU(i * 9781u + g_pass * 6271u);
    InterlockedAdd(g_surf[b + 8u], 1u);
    InterlockedAdd(g_surf[b + 9u], (uint)(a.r * 255.0 + 0.5));
    InterlockedAdd(g_surf[b + 10u], (uint)(a.g * 255.0 + 0.5));
    InterlockedAdd(g_surf[b + 11u], (uint)(a.b * 255.0 + 0.5));
    // stochastic rounding: the sum's expected value is exact however dim the light
    InterlockedAdd(g_surf[b + 12u], (uint)min(floor(d.r * scale + Rand(seed)), 65535.0));
    InterlockedAdd(g_surf[b + 13u], (uint)min(floor(d.g * scale + Rand(seed)), 65535.0));
    InterlockedAdd(g_surf[b + 14u], (uint)min(floor(d.b * scale + Rand(seed)), 65535.0));
    InterlockedMax(g_stats[kStMaxDir], asuint(max(max(d.r, d.g), d.b)));
    uint prev;
    InterlockedExchange(g_surf[b + 3u], g_pass + 1u, prev);
    if (prev != g_pass + 1u)
    {
        uint k;
        InterlockedAdd(g_stats[kStTouched], 1u, k);
        if (k < kS3TouchCap)
        {
            g_surf[S3TouchBase() + k] = (uint)slot;
        }
    }
    if (((id.x | id.y) & 3u) == 0u)
    {
        S3CoarseAdd(pw, a);
        uint3 bin = min((uint3)(a * 64.0), 63u);
        InterlockedAdd(g_stats[kStHist + bin.r], 1u);
        InterlockedAdd(g_stats[kStHist + 64 + bin.g], 1u);
        InterlockedAdd(g_stats[kStHist + 128 + bin.b], 1u);
        InterlockedAdd(g_stats[kStPix], 1u);
    }
}

[numthreads(64, 1, 1)]
void Rtgi3SurfResolve(uint3 id : SV_DispatchThreadID)
{
    uint n = min(g_stats[kStTouched], kS3TouchCap);
    if (id.x >= n)
    {
        return;
    }
    uint slot = g_surf[S3TouchBase() + id.x];
    uint b = slot * kS3Stride;
    uint cnt = g_surf[b + 8u];
    if (cnt == 0u)
    {
        return;
    }
    const float scale = asfloat(g_stats[kStScale]);
    float3 alb = float3(g_surf[b + 9u], g_surf[b + 10u], g_surf[b + 11u]) / (255.0 * cnt);
    float3 dir = float3(g_surf[b + 12u], g_surf[b + 13u], g_surf[b + 14u]) / (max(scale, 1e-9) * cnt);
    uint flags = g_surf[b + 1u];
    uint ups = g_surf[b + 2u];
    if ((flags & 1u) != 0u && (flags & 4u) != 0u)
    {
        float3 a0;
        float3 d0;
        S3GetLight(slot, a0, d0);
        alb = lerp(a0, alb, max(1.0 / (ups + 1.0), 1.0 / 32.0));   // albedo: slow (it does not change)
        dir = lerp(d0, dir, max(1.0 / (ups + 1.0), 0.25));         // direct light: follows moving shadows
    }
    alb = all(alb == alb) ? saturate(alb) : 0.3;
    dir = all(dir == dir) && all(dir < 6e4) ? max(dir, 0.0) : 0.0;
    S3SetLight(slot, alb, dir);
    g_surf[b + 1u] = flags | 1u | 4u;
    g_surf[b + 2u] = min(ups + 1u, 65535u);
    S3Use(slot, g_pass);
    [unroll]
    for (uint k = 8u; k <= 14u; ++k)
    {
        g_surf[b + k] = 0u;
    }
}

// ---- probes ----
float3 SphFib(uint i, uint n)
{
    float phi = 2.0 * kPi * frac(i * 0.6180339887);
    float ct = 1.0 - (2.0 * i + 1.0) / n;
    float st = sqrt(saturate(1.0 - ct * ct));
    return float3(cos(phi) * st, sin(phi) * st, ct);
}

// a random rotation (Shoemake's uniform quaternion) from a seed
float3x3 RandRot(uint seed)
{
    float u1 = Rand(seed);
    float u2 = Rand(seed);
    float u3 = Rand(seed);
    float a = sqrt(1.0 - u1);
    float b = sqrt(u1);
    float4 q = float4(a * sin(2.0 * kPi * u2), a * cos(2.0 * kPi * u2), b * sin(2.0 * kPi * u3), b * cos(2.0 * kPi * u3));
    float x = q.x, y = q.y, z = q.z, w = q.w;
    return float3x3(1.0 - 2.0 * (y * y + z * z), 2.0 * (x * y - z * w), 2.0 * (x * z + y * w),
                    2.0 * (x * y + z * w), 1.0 - 2.0 * (x * x + z * z), 2.0 * (y * z - x * w),
                    2.0 * (x * z - y * w), 2.0 * (y * z + x * w), 1.0 - 2.0 * (x * x + y * y));
}

// one listed probe as it is before this update: its box, global index, whether it is new to its slot, updates, offset, rotation
struct ProbeNow
{
    uint p;
    uint b;
    int3 g;
    bool fresh;
    uint n;
    float3 off;
    float3 pos;   // world - E
    float3x3 rot;
};

ProbeNow LoadProbe(uint k)
{
    ProbeNow r;
    r.p = g_list[k];
    r.g = Rtgi3Expected(r.p, r.b);
    uint4 st = RTGI3_STATE(r.p);
    r.fresh = any(int3(asint(st.x), asint(st.y), asint(st.z)) != r.g) || (st.w & kR3Valid) == 0u;
    r.n = r.fresh ? 0u : (st.w & 0xffu);
    r.off = r.fresh ? 0.0 : Rtgi3Offset(r.p);
    r.pos = float3(r.g) * Rtgi3Spacing(r.b) - g_E + r.off;
    uint seed = HashU((uint)r.g.x * 73856093u ^ HashU((uint)r.g.y * 19349663u ^ HashU((uint)r.g.z * 83492791u ^ (r.b * 977u + r.n * 2654435761u))));
    r.rot = RandRot(seed);
    return r;
}

[numthreads(64, 1, 1)]
void Rtgi3ProbeTrace(uint3 gid : SV_GroupID, uint gi : SV_GroupIndex)
{
    uint k = gid.x;
    if (k >= g_listCount)
    {
        return;
    }
    ProbeNow pr = LoadProbe(k);
    const float s = Rtgi3Spacing(pr.b);
    const float sunLum = max(Lum(max(g_pos[ER() + 7].rgb, 0.0)) * g_expo, 1e-4);
    for (uint r = gi; r < g_rays; r += 64u)
    {
        float3 d = mul(pr.rot, SphFib(r, g_rays));
        RayDesc ray;
        ray.Origin = pr.pos;
        ray.Direction = d;
        ray.TMin = 0.001 * s;
        ray.TMax = 1e5;
        uint key = HashU(pr.p * 7919u + r * 104729u + pr.n * 15485863u);
        float t;
        uint inst;
        uint prim;
        bool front;
        float3 L = 0.0;
        float tt = kMissT;
        if (!RayHit3(ray, key, t, inst, prim, front))
        {
            L = SkyRad(d) * g_expo;
        }
        else if (IsBack(inst, prim, front))
        {
            tt = -0.2 * t;   // DDGI: a back face reads near (the probe is likely inside), brings no light
            InterlockedAdd(g_stats[kStBack], 1u);
        }
        else
        {
            float3 hp = pr.pos + d * t;
            L = HitLight(hp, HitNormal(inst, prim, d), -d, key, -1);
            tt = t;
        }
        if (g_rayClamp > 0.0)
        {
            float l = Lum(L);
            float cap = g_rayClamp * sunLum;
            L = l > cap ? L * (cap / l) : L;
        }
        L = all(L == L) && all(L < 6e4) ? max(L, 0.0) : 0.0;
        g_rayOut[k * g_rays + r] = uint4(Rtgi3Pack2(L.r, L.g), Rtgi3Pack2(L.b, 0.0), asuint(tt), 0u);
    }
    if (gi == 0u)
    {
        InterlockedAdd(g_stats[kStProbes], 1u);
        InterlockedAdd(g_stats[kStRays], g_rays);
        if (pr.fresh)
        {
            InterlockedAdd(g_stats[kStFresh], 1u);
        }
    }
}

groupshared float4 gs_dir[256];   // ray direction, hit distance (signed: < 0 back face; kMissT = sky)
groupshared float3 gs_L[256];
groupshared float gs_mean;
groupshared float gs_meanOld;
groupshared uint gs_strike;       // a big change seen in this update, not acted on yet
groupshared uint gs_flags;        // bit 0 fast blend
groupshared float3 gs_newOff;
groupshared uint gs_moved;
groupshared uint gs_inside;

[numthreads(64, 1, 1)]
void Rtgi3ProbeBlend(uint3 gid : SV_GroupID, uint gi : SV_GroupIndex)
{
    uint k = gid.x;
    if (k >= g_listCount)
    {
        return;
    }
    ProbeNow pr = LoadProbe(k);
    const uint R = min(g_rays, 256u);
    for (uint r = gi; r < R; r += 64u)
    {
        uint4 o = g_rayOut[k * g_rays + r];
        float2 rg = Rtgi3Half2(o.x);
        float2 ba = Rtgi3Half2(o.y);
        gs_dir[r] = float4(mul(pr.rot, SphFib(r, g_rays)), asfloat(o.z));
        gs_L[r] = float3(rg, ba.x);
    }
    GroupMemoryBarrierWithGroupSync();
    const float s = Rtgi3Spacing(pr.b);
    const float maxD = Rtgi3MaxDist(pr.b);
    const float rNear = g_nearScale * s;
    if (gi == 0u)
    {
        // the probe's mean light (change detection), back faces and the nearest surfaces (relocation)
        float sum = 0.0;
        float sum2 = 0.0;
        uint nf = 0u;
        uint back = 0u;
        float tf = 1e9;
        float3 df = 0.0;
        float tb = 1e9;
        float3 db = 0.0;
        for (uint r2 = 0; r2 < R; ++r2)
        {
            float t = gs_dir[r2].w;
            if (t < 0.0)
            {
                ++back;
                if (-t * 5.0 < tb)
                {
                    tb = -t * 5.0;
                    db = gs_dir[r2].xyz;
                }
                continue;
            }
            float lr = Lum(gs_L[r2]);
            sum += lr;
            sum2 += lr * lr;
            ++nf;
            if (t < tf)
            {
                tf = t;
                df = gs_dir[r2].xyz;
            }
        }
        float meanNew = nf > 0u ? sum / nf : 0.0;
        // the noise of this update's mean (the rays' own spread / sqrt(n)): a change has to stand 4 x above it as well as above
        // g_change (camera walk with the plain relative test: false alarms every 8-14 frames, the worst frame 17.6 % of pixels
        // > 3 % in a world that did not change; the shed's rays differ 2-3 x between the window and the walls)
        float sigma = nf > 1u ? sqrt(max(sum2 / nf - meanNew * meanNew, 0.0) / nf) : 1e9;
        uint4 s1 = RTGI3_STATE1(pr.p);
        float meanOld = Rtgi3Half2(s1.y).y;
        bool big = !pr.fresh && pr.n > 8u && abs(meanNew - meanOld) > max(g_change * max(max(meanOld, meanNew), 1e-5), 4.0 * sigma);
        bool strike = !pr.fresh && s1.z != 0u;
        gs_flags = (big && strike) ? 1u : 0u;
        gs_strike = (big && !strike) ? 1u : 0u;
        gs_mean = meanNew;
        gs_meanOld = pr.fresh ? meanNew : meanOld;
        // move out of geometry during the first updates only (later moves would make the light swim)
        float3 off = pr.off;
        uint moved = 0u;
        bool inside = back > (uint)(g_insideShare * R);
        if ((g_flags & 32u) != 0u && pr.n < g_relocN)
        {
            float3 off2 = off;
            if (inside && tb < 1e8)
            {
                off2 += db * (tb + g_minFront * s * 0.5);
            }
            else if (tf < g_minFront * s)
            {
                off2 -= df * (g_minFront * s - tf);
            }
            off2 = clamp(off2, -0.45 * s, 0.45 * s);
            if (length(off2 - off) > 0.02 * s)
            {
                moved = 1u;
                off = off2;
            }
        }
        gs_newOff = off;
        gs_moved = moved;
        gs_inside = inside ? 1u : 0u;
    }
    GroupMemoryBarrierWithGroupSync();
    float h = pr.fresh ? 0.0 : min(g_hyst, pr.n / (pr.n + 1.0));
    if (gs_flags != 0u)
    {
        h = min(h, g_changeH);
    }
    // irradiance texels
    if (gi < kR3IrrT)
    {
        float3 dj = Rtgi3TexelDir(gi, kR3IrrN);
        float3 eFar = 0.0;
        float vFar = 0.0;
        float3 eFull = 0.0;
        float sky = 0.0;
        float ws = 0.0;
        for (uint r3 = 0; r3 < R; ++r3)
        {
            float t = gs_dir[r3].w;
            float w = max(0.0, dot(dj, gs_dir[r3].xyz));
            if (t < 0.0 || w <= 0.0)
            {
                continue;
            }
            float3 L = gs_L[r3];
            float far = t > rNear ? 1.0 : 0.0;
            eFar += w * far * L;
            vFar += w * far;
            eFull += w * L;
            sky += t >= kMissT * 0.5 ? w : 0.0;
            ws += w;
        }
        uint idx = pr.p * kR3IrrT + gi;
        uint4 old = g_irr[idx];
        float4 oa = float4(Rtgi3Half2(old.x), Rtgi3Half2(old.y));
        float4 oc = float4(Rtgi3Half2(old.z), Rtgi3Half2(old.w));
        float4 na = oa;
        float4 nc = oc;
        if (ws > 1e-6)
        {
            na = float4(eFar, vFar) / ws;
            nc = float4(eFull, sky) / ws;
        }
        float4 a = lerp(na, oa, h);
        float4 c = lerp(nc, oc, h);
        a = all(a == a) && all(abs(a) < 6e4) ? a : na;
        c = all(c == c) && all(abs(c) < 6e4) ? c : nc;
        g_irr[idx] = uint4(Rtgi3Pack2(a.x, a.y), Rtgi3Pack2(a.z, a.w), Rtgi3Pack2(c.x, c.y), Rtgi3Pack2(c.z, c.w));
    }
    // distance texels (back faces read at a fifth of their distance: a probe inside a wall sees it close)
    float hd = pr.fresh ? 0.0 : min(g_distHyst, pr.n / (pr.n + 1.0));
    for (uint j = gi; j < kR3DistT; j += 64u)
    {
        float3 dj = Rtgi3TexelDir(j, kR3DistN);
        float m1 = 0.0;
        float m2 = 0.0;
        float ws = 0.0;
        for (uint r4 = 0; r4 < R; ++r4)
        {
            float w = pow(max(0.0, dot(dj, gs_dir[r4].xyz)), 50.0);
            if (w <= 1e-6)
            {
                continue;
            }
            float d = min(abs(gs_dir[r4].w), maxD) / maxD;
            m1 += w * d;
            m2 += w * d * d;
            ws += w;
        }
        uint idx = pr.p * kR3DistT + j;
        float2 o = Rtgi3Half2(g_dist[idx]);
        float2 nw = ws > 1e-9 ? float2(m1, m2) / ws : float2(1.0, 1.0);
        float2 m = lerp(nw, o, hd);
        m = all(m == m) ? saturate(m) : nw;
        g_dist[idx] = Rtgi3Pack2(m.x, m.y);
    }
    if (gi == 0u)
    {
        uint n2 = gs_moved != 0u ? 1u : min(pr.n + 1u, 255u);
        uint flags = n2 | kR3Valid | (gs_inside != 0u ? kR3Inside : 0u);
        RTGI3_STATE(pr.p) = uint4(asuint(pr.g.x), asuint(pr.g.y), asuint(pr.g.z), flags);
        RTGI3_STATE1(pr.p) = uint4(Rtgi3Pack2(gs_newOff.x, gs_newOff.y), Rtgi3Pack2(gs_newOff.z, lerp(gs_mean, gs_meanOld, h)),
            gs_strike, 0u);
        if (gs_inside != 0u)
        {
            InterlockedAdd(g_stats[kStInside], 1u);
        }
        if (gs_moved != 0u)
        {
            InterlockedAdd(g_stats[kStReloc], 1u);
        }
        if (gs_flags != 0u)
        {
            InterlockedAdd(g_stats[kStFast], 1u);
        }
    }
}

// ---- near field ----
float ContactR(float dist, uint b0);
[numthreads(8, 8, 1)]
void Rtgi3Near(uint3 id : SV_DispatchThreadID)
{
    if (id.x >= g_w || id.y >= g_h)
    {
        return;
    }
    uint i = id.y * g_pitch + id.x;
    float4 P = g_pos[i];
    g_out0[i] = float4(0.0, 0.0, 0.0, 1.0);
    g_out1[i] = float4(0.0, 0.0, 0.0, 1.0);
    if (P.w <= 0.0)
    {
        return;
    }
    float4 nn = g_nrm[i];
    float3 sn = Rtgi3OctDecode(nn.xy);
    float3 gn = Rtgi3OctDecode(nn.zw);
    float3 V = normalize(CamE().xyz - P.xyz);
    uint b0;
    float w0;
    Rtgi3BoxAt(P.xyz, gn, V, b0, w0);
    if (b0 >= g_boxes)
    {
        return;
    }
    // round 1: the near radius of the pixel's box and of the next (border band); round 2: the contact radius only
    float r0 = g_round == 2u ? ContactR(P.w, b0) : g_nearScale * Rtgi3Spacing(b0);
    float r1 = g_round == 2u ? r0 : ((w0 < 0.9999 && b0 + 1u < g_boxes) ? g_nearScale * Rtgi3Spacing(b0 + 1u) : r0);
    float3 o = P.xyz + gn * (0.005 + 0.001 * P.w);
    float tmin = 0.02 + 0.002 * P.w;
    uint n = max(g_nearRays, 1u);
    float3 L0 = 0.0;
    float3 L1 = 0.0;
    float V0 = 0.0;
    float V1 = 0.0;
    for (uint k = 0; k < n; ++k)
    {
        float2 u = (g_flags & 2048u) != 0u ? NearSampleW(P.xyz + g_E, Rtgi3Spacing(b0) * (1.0 / 16.0), k) : NearSample(id.xy, k);
        float3 d = RtgiProbeDir(sn, gn, CosDir(sn, u));
        RayDesc ray;
        ray.Origin = o;
        ray.Direction = d;
        ray.TMin = tmin;
        ray.TMax = max(r1, tmin + 1e-3);
        uint key = HashU(i * 7919u + (300u + k) * 104729u);
        float t;
        uint inst;
        uint prim;
        bool front;
        if (!RayHit3(ray, key, t, inst, prim, front))
        {
            V0 += 1.0;
            V1 += 1.0;
            continue;
        }
        float3 hp = o + d * t;
        float3 nh = HitNormal(inst, prim, d);
        float3 L = HitLight(hp, nh, -d, key, HitScreen(hp, nh));
        if (t <= r0)
        {
            L0 += L;
        }
        else
        {
            V0 += 1.0;
        }
        L1 += L;
    }
    g_out0[i] = float4(L0 / n, V0 / n);
    g_out1[i] = float4(L1 / n, V1 / n);
    InterlockedAdd(g_stats[kStNear], 1u);
}

// both near results smoothed over their own surface (a-trous at step g_step, plane + normal weights as RTGI v2's); t8 / t9 ->
// u5 / u6
[numthreads(8, 8, 1)]
void Rtgi3NearFilter(uint3 id : SV_DispatchThreadID)
{
    if (id.x >= g_w || id.y >= g_h)
    {
        return;
    }
    uint i = id.y * g_pitch + id.x;
    float4 P = g_pos[i];
    if (P.w <= 0.0)
    {
        g_out0[i] = g_in0[i];
        g_out1[i] = g_in1[i];
        return;
    }
    float3 gn = Rtgi3OctDecode(g_nrm[i].zw);
    float planeTol = 0.02 + 0.004 * P.w * g_step;
    // 5 taps per axis, or 3 (g_mode 1: round 3's contact pass, 9 taps instead of 25: its smoothing cost 4 ms of 5)
    const float kk[5] = { 1.0 / 16.0, 1.0 / 4.0, 3.0 / 8.0, 1.0 / 4.0, 1.0 / 16.0 };
    const float k3[5] = { 0.0, 0.25, 0.5, 0.25, 0.0 };
    const int rad = g_mode == 1u ? 1 : 2;
    float4 s0 = 0.0;
    float4 s1 = 0.0;
    float wsum = 0.0;
    [loop]
    for (int dy = -rad; dy <= rad; ++dy)
    {
        [loop]
        for (int dx = -rad; dx <= rad; ++dx)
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
            float3 gnq = Rtgi3OctDecode(g_nrm[j].zw);
            float w = (g_mode == 1u ? k3[dx + 2] * k3[dy + 2] : kk[dx + 2] * kk[dy + 2]) * exp(-abs(dot(Pq.xyz - P.xyz, gn)) / planeTol) *
                pow(saturate(dot(gnq, gn)), 8.0);
            s0 += w * g_in0[j];
            s1 += w * g_in1[j];
            wsum += w;
        }
    }
    g_out0[i] = wsum > 1e-6 ? s0 / wsum : g_in0[i];
    g_out1[i] = wsum > 1e-6 ? s1 / wsum : g_in1[i];
}

// ---- each pixel's light ----
// u7 = (ambient irradiance, light-buffer units; w = the share the volume holds, the rest is the caller's: Fox's ambient), u5 =
// (the volume's E_full alone, w), u6 = (box index + its weight, near open share, far open share, the probes' sky share)
[numthreads(8, 8, 1)]
void Rtgi3Resolve(uint3 id : SV_DispatchThreadID)
{
    if (id.x >= g_w || id.y >= g_h)
    {
        return;
    }
    uint i = id.y * g_pitch + id.x;
    float4 P = g_pos[i];
    g_final[i] = 0.0;
    g_out0[i] = 0.0;
    g_out1[i] = 0.0;
    if (P.w <= 0.0)
    {
        return;
    }
    float4 nn = g_nrm[i];
    float3 sn = Rtgi3OctDecode(nn.xy);
    float3 gn = Rtgi3OctDecode(nn.zw);
    float3 V = normalize(CamE().xyz - P.xyz);
    uint b0;
    float w0;
    Rtgi3BoxAt(P.xyz, gn, V, b0, w0);
    if (b0 >= g_boxes)
    {
        return;
    }
    const bool nearOn = (g_flags & 16u) != 0u;
    float4 n0 = nearOn ? g_in0[i] : float4(0.0, 0.0, 0.0, 1.0);
    float4 n1 = nearOn ? g_in1[i] : float4(0.0, 0.0, 0.0, 1.0);
    float3 E = 0.0;
    float3 Ef = 0.0;
    float wsum = 0.0;
    float vfar = 0.0;
    float skyShare = 0.0;
    [unroll]
    for (uint k = 0; k < 2; ++k)
    {
        uint b = b0 + k;
        float wb = k == 0u ? w0 : 1.0 - w0;
        if (wb <= 1e-4 || b >= g_boxes)
        {
            continue;
        }
        Rtgi3Box r = Rtgi3SampleBox(b, P.xyz, sn, gn, V, (g_flags & 512u) != 0u);
        if (r.wsum <= 1e-9)
        {
            continue;
        }
        float4 nk = k == 0u ? n0 : n1;
        // the far light per unit of the probes' open share, times the pixel's own open share (G3's split; the floor is low: a
        // probe that sees open sky through a door only in 1 % of its rays still carries that light, RTGI v2's 0.05 cut it 5 x)
        float3 Eb = nearOn ? r.far.rgb * clamp(nk.w / max(r.far.w, 1e-3), 0.0, 2.0) + nk.rgb : r.full.rgb;
        E += wb * Eb;
        Ef += wb * r.full.rgb;
        vfar += wb * r.far.w;
        skyShare += wb * r.full.w;
        wsum += wb;
    }
    if (wsum <= 1e-6)
    {
        InterlockedAdd(g_stats[kStNoProbe], 1u);
        return;
    }
    float inv = 1.0 / (wsum * max(g_expo, 1e-12));
    E *= inv;
    Ef *= inv;
    E = all(E == E) && all(E < 6e4) ? max(E, 0.0) : 0.0;
    Ef = all(Ef == Ef) && all(Ef < 6e4) ? max(Ef, 0.0) : 0.0;
    g_final[i] = float4(E, wsum);
    g_out0[i] = float4(Ef, wsum);
    g_out1[i] = float4(b0 + w0, n0.w, vfar / wsum, skyShare / wsum);
}

// once: which way DXR's front face points for the game's surfaces (a camera ray to each visible pixel hits its front)
[numthreads(8, 8, 1)]
void Rtgi3FrontTest(uint3 id : SV_DispatchThreadID)
{
    uint2 px = id.xy * 4u;
    if (px.x >= g_w || px.y >= g_h)
    {
        return;
    }
    uint i = px.y * g_pitch + px.x;
    float4 P = g_pos[i];
    if (P.w <= 0.0)
    {
        return;
    }
    float3 c = CamE().xyz;
    float3 d = P.xyz - c;
    float len = length(d);
    if (len < 0.2)
    {
        return;
    }
    RayDesc ray;
    ray.Origin = c;
    ray.Direction = d / len;
    ray.TMin = 0.05;
    ray.TMax = len + 0.1 + 0.01 * len;
    RayQuery<RAY_FLAG_FORCE_OPAQUE> q;
    q.TraceRayInline(g_scene, RAY_FLAG_NONE, 0xFF, ray);
    q.Proceed();
    if (q.CommittedStatus() == COMMITTED_NOTHING || abs(q.CommittedRayT() - len) > 0.05 + 0.01 * len ||
        Flag(q.CommittedInstanceIndex(), q.CommittedPrimitiveIndex()) > 1.5)
    {
        return;
    }
    InterlockedAdd(g_stats[q.CommittedTriangleFrontFace() ? kStFront : kStFrontBack], 1u);
}

// debug (MGSVCS_G3_DBGDEPTH): how far in front of each pixel the camera ray meets the ray scene (u5 = (distance to the first
// hit - the pixel's distance, the hit triangle, the pixel's distance, the hit's draw flag: 1.25 terrain)); > 0 means the pixel lies
// under a surface the rays see
[numthreads(8, 8, 1)]
void Rtgi3DbgDepth(uint3 id : SV_DispatchThreadID)
{
    if (id.x >= g_w || id.y >= g_h)
    {
        return;
    }
    uint i = id.y * g_pitch + id.x;
    float4 P = g_pos[i];
    g_out0[i] = 0.0;
    if (P.w <= 0.0)
    {
        return;
    }
    // the last metre of the camera ray before the pixel (leaf cards let through: alpha-cut, the pixel may see past them)
    float3 c = CamE().xyz;
    float3 dn = normalize(P.xyz - c);
    float back = min(1.0, 0.9 * P.w);
    RayDesc ray;
    ray.Origin = P.xyz - dn * back;
    ray.Direction = dn;
    ray.TMin = 0.0;
    ray.TMax = back + 0.5;
    RayQuery<RAY_FLAG_FORCE_NON_OPAQUE> q;
    q.TraceRayInline(g_scene, RAY_FLAG_NONE, 0xFF, ray);
    while (q.Proceed())
    {
        if (q.CandidateType() == CANDIDATE_NON_OPAQUE_TRIANGLE && !IsCard(q.CandidateInstanceIndex(), q.CandidatePrimitiveIndex()) &&
            Flag(q.CandidateInstanceIndex(), q.CandidatePrimitiveIndex()) < 2.5)
        {
            q.CommitNonOpaqueTriangleHit();
        }
    }
    if (q.CommittedStatus() == COMMITTED_NOTHING)
    {
        g_out0[i] = float4(-1.0, 0.0, P.w, 0.0);
        return;
    }
    g_out0[i] = float4(back - q.CommittedRayT(), (float)q.CommittedPrimitiveIndex(), P.w,
        max(Flag(q.CommittedInstanceIndex(), q.CommittedPrimitiveIndex()), 0.01));
}

// ================================ round 2 (ADR-0058 amendment 2): screen probes between the contact rays and the volume ==========
// Round 1 left the near and mid field to 4 rays per pixel and lost the shading RTGI v2 gathers at the surface itself (detail
// 0.77 against 0.96 in the shed, 0.51 against 0.68 by the fire). Round 2 brings v2's screen probes back (one per 8 x 8 half-res tile, 256 rays, shared by
// neighbours on the same surface, adaptive probes for what they miss), with two changes:
//   - their rays stop at the volume's split radius R (g_nearScale x the box spacing): beyond it the light comes from the volume
//     (world-anchored, blended over updates); within it hits are lit by the surface memory (no relight noise);
//   - the contact radius is a share of the distance (g_contactK), not of the pixel angle: zooming no longer changes it.
//   (Default since the round-2 runs: g_flags bit 12, the probes trace on to the sky and the volume only lights their hits;
//   bit 13, hits on surfaces pixels have shown take those pixels' GI. Results: analysis/rtgi_v3_design.md section 8.)
// Per pixel, for each box b it blends (its own b0 and b0 + 1):
//   E_b = (E_far_b x clamp(V_R / V_far_b, 0, 2) + L_mid) x clamp(V_c,px / V_c,probe, 0, 2) + L_c,px
// E_far_b, V_far_b: the volume at the pixel (light from beyond R and the open share beyond it); V_R, L_mid: the probes' share of
// rays that got past R and the light of what they hit between r_c and R; V_c,probe: the probes' open share beyond r_c; V_c,px,
// L_c,px: the pixel's own contact rays (RTGI v2's G3 split, its "far light" now the volume's plus the probe's own mid hits).
// Screen-probe record (g_sp / g_spIn, kSpRec float4): [0] position (world - E), pixel index (-1 none); [1] shading normal, box
// b0 + its weight; [2] geometric normal, contact radius; [3] L_mid rgb + V_R for box b0; [4] the same for box b0 + 1; [5] L_c
// rgb (hits within r_c) + V_c. Scratch (g_spScratch): [0] adaptive probes, [1 + s] sub-tile s -> probe + 1, [1 + nSub] pixels
// with no probe.

static const uint kSpRec = 6u;

uint SpTilesX()
{
    return (g_w + g_spTile - 1u) / g_spTile;
}
uint SpTilesY()
{
    return (g_h + g_spTile - 1u) / g_spTile;
}
uint SpSub()
{
    return max(g_spTile / 2u, 1u);
}
uint SpSubX()
{
    return (g_w + SpSub() - 1u) / SpSub();
}
uint SpSubY()
{
    return (g_h + SpSub() - 1u) / SpSub();
}
uint2 SpPixOf(uint j)
{
    return uint2(j % g_pitch, j / g_pitch);
}

// the contact radius at a point dist from the camera in box b0: a share of the distance (RTGI v2's at its default field of view,
// 10 tiles of 16 screen pixels), at least 5 cm, at most half the split radius
float ContactR(float dist, uint b0)
{
    float R = g_nearScale * Rtgi3Spacing(min(b0, g_boxes - 1u));
    return clamp(g_contactK * dist, 0.05, 0.5 * R);
}

void SpWrite(uint p, int j)
{
    [unroll]
    for (uint k = 0; k < kSpRec; ++k)
    {
        g_sp[p * kSpRec + k] = 0.0;
    }
    if (j < 0)
    {
        g_sp[p * kSpRec] = float4(0.0, 0.0, 0.0, -1.0);
        return;
    }
    float4 P = g_pos[j];
    float4 nn = g_nrm[j];
    float3 gn = Rtgi3OctDecode(nn.zw);
    float3 V = normalize(CamE().xyz - P.xyz);
    uint b0;
    float w0;
    Rtgi3BoxAt(P.xyz, gn, V, b0, w0);
    g_sp[p * kSpRec] = float4(P.xyz, (float)j);
    g_sp[p * kSpRec + 1] = float4(Rtgi3OctDecode(nn.xy), (float)b0 + min(w0, 0.999));
    g_sp[p * kSpRec + 2] = float4(gn, ContactR(P.w, b0));
}

float4 SpRec(uint p, uint k, bool fromIn)
{
    return fromIn ? g_spIn[p * kSpRec + k] : g_sp[p * kSpRec + k];
}

// how much probe p speaks for the pixel q at P (RTGI v2's weights: same plane, facing, near on screen)
float SpW(uint p, uint2 q, float3 P, float3 gn, float3 sn, float dist, float sigma, bool fromIn)
{
    float4 r0 = SpRec(p, 0, fromIn);
    if (r0.w < 0.0)
    {
        return 0.0;
    }
    float4 r1 = SpRec(p, 1, fromIn);
    float4 r2 = SpRec(p, 2, fromIn);
    float2 dd = float2(SpPixOf((uint)r0.w)) - float2(q);
    return RtgiProbeWeight(P, gn, sn, dist, r0.xyz, r2.xyz, r1.xyz, dot(dd, dd), sigma, g_facePow);
}

struct SpSum
{
    float4 m0;   // L_mid + V_R for the pixel's box b0
    float4 m1;   // ... for b0 + 1
    float4 c;    // L_c + V_c
    float w;
};

// a probe's mid-field values for box b (its own box: [3], the next: [4]; a box it did not trace takes the nearer of the two)
float4 SpMid(uint p, uint b)
{
    uint pb = (uint)SpRec(p, 1, true).w;
    return b > pb ? g_spIn[p * kSpRec + 4] : g_spIn[p * kSpRec + 3];
}

void SpAdd(inout SpSum s, uint p, float w, uint b0)
{
    s.m0 += w * SpMid(p, b0);
    s.m1 += w * SpMid(p, b0 + 1u);
    s.c += w * g_spIn[p * kSpRec + 5];
    s.w += w;
}

float SpBaseCover(uint2 q, float3 P, float3 gn, float3 sn, float dist, bool fromIn, uint b0, inout SpSum s)
{
    float wsum = 0.0;
    int2 t = int2(q) / (int)g_spTile;
    float sigma = g_spTile * 0.75;
    for (int dy = -1; dy <= 1; ++dy)
    {
        for (int dx = -1; dx <= 1; ++dx)
        {
            int2 tt = t + int2(dx, dy);
            if (any(tt < 0) || tt.x >= (int)SpTilesX() || tt.y >= (int)SpTilesY())
            {
                continue;
            }
            uint p = tt.y * SpTilesX() + tt.x;
            float w = SpW(p, q, P, gn, sn, dist, sigma, fromIn);
            if (w <= 0.0)
            {
                continue;
            }
            if (fromIn)
            {
                SpAdd(s, p, w, b0);
            }
            wsum += w;
        }
    }
    return wsum;
}

[numthreads(64, 1, 1)]
void Rtgi3SpClear(uint3 id : SV_DispatchThreadID)
{
    if (id.x < SpSubX() * SpSubY() + 4u)
    {
        g_spScratch[id.x] = 0u;
    }
}

// one base probe per tile, at the valid pixel nearest the tile centre (no jitter: there is no screen history)
[numthreads(8, 8, 1)]
void Rtgi3SpPlace(uint3 id : SV_DispatchThreadID)
{
    if (id.x >= SpTilesX() || id.y >= SpTilesY())
    {
        return;
    }
    uint p = id.y * SpTilesX() + id.x;
    float2 c = float2(id.xy) * g_spTile + g_spTile * 0.5 - 0.5;
    int best = -1;
    float bd = 1e9;
    for (uint y = 0; y < g_spTile; ++y)
    {
        for (uint x = 0; x < g_spTile; ++x)
        {
            uint2 q = id.xy * g_spTile + uint2(x, y);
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
    SpWrite(p, best);
}

// adaptive probes for the sub-tiles whose pixels no base probe on their surface covers (RTGI v2's)
[numthreads(8, 8, 1)]
void Rtgi3SpCover(uint3 id : SV_DispatchThreadID)
{
    if (id.x >= SpSubX() || id.y >= SpSubY())
    {
        return;
    }
    uint s = id.y * SpSubX() + id.x;
    uint S = SpSub();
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
            SpSum dummy;
            dummy.m0 = 0.0;
            dummy.m1 = 0.0;
            dummy.c = 0.0;
            dummy.w = 0.0;
            if (SpBaseCover(q, P.xyz, Rtgi3OctDecode(nn.zw), Rtgi3OctDecode(nn.xy), P.w, false, 0u, dummy) >= kRtgiCoverMin)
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
        g_spScratch[1 + s] = 0u;
        return;
    }
    uint k;
    InterlockedAdd(g_spScratch[0], 1u, k);
    uint p = g_spBase + k;
    SpWrite(p, best);
    g_spScratch[1 + s] = p + 1u;
}

groupshared float4 gs_sA[64];   // L_mid + V_R, box b0
groupshared float4 gs_sB[64];   // ... box b0 + 1
groupshared float4 gs_sC[64];   // L_c + V_c

// each probe's rays out to the next box's split radius; hits lit by the surface memory and the volume (HitLight), sorted into
// contact (<= r_c), mid (r_c .. R) and beyond R (open: the volume brings that light at the pixel)
[numthreads(64, 1, 1)]
void Rtgi3SpTrace(uint3 gid : SV_GroupID, uint gi : SV_GroupIndex)
{
    uint p = gid.y * 256u + gid.x;
    if (p >= g_spBase + g_spScratch[0])
    {
        return;
    }
    float4 r0 = g_sp[p * kSpRec];
    if (r0.w < 0.0)
    {
        return;   // the whole group: one probe
    }
    float4 r1 = g_sp[p * kSpRec + 1];
    float4 r2 = g_sp[p * kSpRec + 2];
    float3 sn = r1.xyz;
    float3 gn = r2.xyz;
    uint b0 = (uint)r1.w;
    float rc = r2.w;
    float RA = g_nearScale * Rtgi3Spacing(min(b0, g_boxes - 1u));
    float RB = b0 + 1u < g_boxes ? g_nearScale * Rtgi3Spacing(b0 + 1u) : RA;
    float dist = length(r0.xyz - CamE().xyz);
    float3 o = r0.xyz + gn * (0.005 + 0.001 * dist);
    float tmin = 0.02 + 0.002 * dist;
    // the pattern stays the same every frame for a probe slot (RTGI v2's steady rays)
    uint seedP = HashU(p * 2654435761u);
    float2 jit = float2(Rand(seedP), Rand(seedP));
    uint seed = HashU(seedP + gi * 7919u + 1u);
    const uint rays = max(p >= g_spBase ? g_spAdaptRays : g_spRays, 1u);
    // bit 12: the rays go to the sky (RTGI v2's gather): a ray that escapes brings the sky seen along it, hits are lit as below
    // at any distance; the volume then only lights the hits (its indirect light at them: no light memory, no relight noise)
    const bool toSky = (g_flags & 4096u) != 0u;
    float4 A = 0.0;
    float4 B = 0.0;
    float4 C = 0.0;
    for (uint k = 0; k < rays; ++k)
    {
        float2 u = k == 0 ? RtgiProbeU(gi, jit) : RtgiProbeU(gi, float2(Rand(seed), Rand(seed)));
        float3 d = RtgiProbeDir(sn, gn, CosDir(sn, u));
        RayDesc ray;
        ray.Origin = o;
        ray.Direction = d;
        ray.TMin = tmin;
        ray.TMax = toSky ? 1e5 : max(RB, tmin + 1e-3);
        uint key = HashU(p * 7919u + (gi * 8u + k) * 104729u);
        float t;
        uint inst;
        uint prim;
        bool front;
        if (!RayHit3(ray, key, t, inst, prim, front))
        {
            if (toSky)
            {
                float3 Ls = SkyRad(d) * g_expo;
                A.rgb += Ls;
                B.rgb += Ls;
            }
            else
            {
                A.w += 1.0;
                B.w += 1.0;
            }
            C.w += 1.0;
            continue;
        }
        float3 hp = o + d * t;
        float3 nh = HitNormal(inst, prim, d);
        float3 L = HitLight(hp, nh, -d, key, HitScreen(hp, nh));
        if (t <= rc)
        {
            C.rgb += L;
            continue;
        }
        C.w += 1.0;
        B.rgb += L;   // every hit beyond r_c lies within RB (the rays stop there), or anywhere (to the sky)
        if (toSky || t <= RA)
        {
            A.rgb += L;
        }
        else
        {
            A.w += 1.0;
        }
    }
    float inv = 1.0 / rays;
    gs_sA[gi] = A * inv;
    gs_sB[gi] = B * inv;
    gs_sC[gi] = C * inv;
    GroupMemoryBarrierWithGroupSync();
    [unroll]
    for (uint s2 = 32; s2 > 0; s2 >>= 1)
    {
        if (gi < s2)
        {
            gs_sA[gi] += gs_sA[gi + s2];
            gs_sB[gi] += gs_sB[gi + s2];
            gs_sC[gi] += gs_sC[gi + s2];
        }
        GroupMemoryBarrierWithGroupSync();
    }
    if (gi == 0)
    {
        g_sp[p * kSpRec + 3] = gs_sA[0] / 64.0;
        g_sp[p * kSpRec + 4] = gs_sB[0] / 64.0;
        g_sp[p * kSpRec + 5] = gs_sC[0] / 64.0;
    }
}

// neighbour base probes on the same surface share (radius g_spShare tiles); t10 -> u9
[numthreads(64, 1, 1)]
void Rtgi3SpFilter(uint3 id : SV_DispatchThreadID)
{
    uint p = id.x;
    if (p >= g_spBase + g_spScratch[0])
    {
        return;
    }
    [unroll]
    for (uint k = 0; k < kSpRec; ++k)
    {
        g_sp[p * kSpRec + k] = g_spIn[p * kSpRec + k];
    }
    float4 r0 = g_spIn[p * kSpRec];
    if (r0.w < 0.0 || p >= g_spBase || g_spShare == 0u)
    {
        return;
    }
    float4 r1 = g_spIn[p * kSpRec + 1];
    float4 r2 = g_spIn[p * kSpRec + 2];
    float dist = length(r0.xyz - CamE().xyz);
    int2 t = int2(p % SpTilesX(), p / SpTilesX());
    int rad = (int)g_spShare;
    float4 a3 = 0.0;
    float4 a4 = 0.0;
    float4 a5 = 0.0;
    float wsum = 0.0;
    for (int dy = -rad; dy <= rad; ++dy)
    {
        for (int dx = -rad; dx <= rad; ++dx)
        {
            int2 tt = t + int2(dx, dy);
            if (any(tt < 0) || tt.x >= (int)SpTilesX() || tt.y >= (int)SpTilesY())
            {
                continue;
            }
            uint q = tt.y * SpTilesX() + tt.x;
            float4 q0 = g_spIn[q * kSpRec];
            if (q0.w < 0.0 || (uint)g_spIn[q * kSpRec + 1].w != (uint)r1.w)
            {
                continue;   // another box: other radii
            }
            float4 q1 = g_spIn[q * kSpRec + 1];
            float4 q2 = g_spIn[q * kSpRec + 2];
            float w = (dx == 0 && dy == 0) ? 1.0 : RtgiProbeShare(r0.xyz, r2.xyz, r1.xyz, dist, q0.xyz, q2.xyz, q1.xyz, g_facePow);
            a3 += w * g_spIn[q * kSpRec + 3];
            a4 += w * g_spIn[q * kSpRec + 4];
            a5 += w * g_spIn[q * kSpRec + 5];
            wsum += w;
        }
    }
    float iw = 1.0 / max(wsum, 1e-6);
    g_sp[p * kSpRec + 3] = a3 * iw;
    g_sp[p * kSpRec + 4] = a4 * iw;
    g_sp[p * kSpRec + 5] = a5 * iw;
}

// each pixel: the volume beyond R, the screen probes between r_c and R, its own contact rays within r_c. t8 = the contact rays
// (filtered), t10 = the probes (filtered); u7 = (ambient, light-buffer units; w = the share the volume holds), u5 = the volume's
// E_full alone, u6 = (box + weight, contact open share, probes' contact open share, probe weight found)
[numthreads(8, 8, 1)]
void Rtgi3Resolve2(uint3 id : SV_DispatchThreadID)
{
    if (id.x >= g_w || id.y >= g_h)
    {
        return;
    }
    uint i = id.y * g_pitch + id.x;
    float4 P = g_pos[i];
    g_final[i] = 0.0;
    g_out0[i] = 0.0;
    g_out1[i] = 0.0;
    if (P.w <= 0.0)
    {
        return;
    }
    float4 nn = g_nrm[i];
    float3 sn = Rtgi3OctDecode(nn.xy);
    float3 gn = Rtgi3OctDecode(nn.zw);
    float3 V = normalize(CamE().xyz - P.xyz);
    uint b0;
    float w0;
    Rtgi3BoxAt(P.xyz, gn, V, b0, w0);
    const bool toSky = (g_flags & 4096u) != 0u;
    if (b0 >= g_boxes && !toSky)
    {
        return;
    }
    // the screen probes round the pixel (base 3 x 3 tiles + adaptive 3 x 3 sub-tiles)
    SpSum s;
    s.m0 = 0.0;
    s.m1 = 0.0;
    s.c = 0.0;
    s.w = 0.0;
    SpBaseCover(id.xy, P.xyz, gn, sn, P.w, true, b0, s);
    int2 st = int2(id.xy) / (int)SpSub();
    float sigma = SpSub() * 0.75;
    for (int dy = -1; dy <= 1; ++dy)
    {
        for (int dx = -1; dx <= 1; ++dx)
        {
            int2 ss = st + int2(dx, dy);
            if (any(ss < 0) || ss.x >= (int)SpSubX() || ss.y >= (int)SpSubY())
            {
                continue;
            }
            uint pa = g_spScratch[1 + ss.y * SpSubX() + ss.x];
            if (pa == 0u)
            {
                continue;
            }
            pa -= 1u;
            float w = SpW(pa, id.xy, P.xyz, gn, sn, P.w, sigma, true);
            if (w > 0.0)
            {
                SpAdd(s, pa, w, b0);
            }
        }
    }
    const bool haveSp = s.w > 1e-4;
    if (haveSp)
    {
        float iw = 1.0 / s.w;
        s.m0 *= iw;
        s.m1 *= iw;
        s.c *= iw;
    }
    else
    {
        InterlockedAdd(g_spScratch[1 + SpSubX() * SpSubY()], 1u);
    }
    float4 cpx = (g_flags & 16u) != 0u ? g_in0[i] : float4(s.c.rgb, haveSp ? s.c.w : 1.0);
    float ratioC = haveSp ? clamp(cpx.w / max(s.c.w, 1e-3), 0.0, 2.0) : 1.0;
    if (toSky && haveSp)
    {
        // the probes' own light beyond r_c (hits + sky), the pixel's contact openness against theirs, its own contact hits
        float3 Es = (s.m0.rgb * ratioC + cpx.rgb) / max(g_expo, 1e-12);
        Es = all(Es == Es) && all(Es < 6e4) ? max(Es, 0.0) : 0.0;
        g_final[i] = float4(Es, 1.0);
        g_out0[i] = float4(Es, 1.0);
        g_out1[i] = float4(b0 + w0, cpx.w, s.c.w, s.w);
        return;
    }
    if (b0 >= g_boxes)
    {
        return;
    }
    float3 E = 0.0;
    float3 Ef = 0.0;
    float wsum = 0.0;
    [unroll]
    for (uint k = 0; k < 2; ++k)
    {
        uint b = b0 + k;
        float wb = k == 0u ? w0 : 1.0 - w0;
        if (wb <= 1e-4 || b >= g_boxes)
        {
            continue;
        }
        Rtgi3Box r = Rtgi3SampleBox(b, P.xyz, sn, gn, V, false);
        if (r.wsum <= 1e-9)
        {
            continue;
        }
        float3 Eb;
        if (haveSp)
        {
            float4 m = k == 0u ? s.m0 : s.m1;
            float3 beyond = r.far.rgb * clamp(m.w / max(r.far.w, 1e-3), 0.0, 2.0) + m.rgb;   // the probes' light beyond r_c
            Eb = beyond * ratioC + cpx.rgb;
        }
        else
        {
            // no probe on this surface: the volume, scaled by the pixel's own contact openness (round 1's split)
            Eb = r.far.rgb * clamp(cpx.w / max(r.far.w, 1e-3), 0.0, 2.0) + cpx.rgb;
        }
        E += wb * Eb;
        Ef += wb * r.full.rgb;
        wsum += wb;
    }
    if (wsum <= 1e-6)
    {
        InterlockedAdd(g_stats[kStNoProbe], 1u);
        return;
    }
    float inv = 1.0 / (wsum * max(g_expo, 1e-12));
    E *= inv;
    Ef *= inv;
    E = all(E == E) && all(E < 6e4) ? max(E, 0.0) : 0.0;
    Ef = all(Ef == Ef) && all(Ef < 6e4) ? max(Ef, 0.0) : 0.0;
    g_final[i] = float4(E, wsum);
    g_out0[i] = float4(Ef, wsum);
    g_out1[i] = float4(b0 + w0, cpx.w, s.c.w, s.w);
}

// ---- round 2: the pixels' GI back into their surface cells (after the resolve), for the next pass's hits ----
// Sums in fixed point (the pass's GI scale, stochastic rounding) into the cells the pixels touched this pass; the resolve turns
// them into a running mean (blend >= 1/8: a change of light takes ~8 passes per bounce to settle).
[numthreads(8, 8, 1)]
void Rtgi3SurfGI(uint3 id : SV_DispatchThreadID)
{
    if (id.x >= g_w || id.y >= g_h)
    {
        return;
    }
    uint i = id.y * g_pitch + id.x;
    float4 P = g_pos[i];
    float4 E = g_final[i];
    if (P.w <= 0.0 || E.w <= 0.0)
    {
        return;
    }
    float3 gn = Rtgi3OctDecode(g_nrm[i].zw);
    bool created;
    bool taken;
    int slot = S3Find(S3Key(P.xyz + g_E, gn), false, g_pass, g_maxAge, created, taken);
    if (slot < 0)
    {
        return;
    }
    float3 e = max(E.rgb, 0.0) * g_expo;
    e = all(e == e) && all(e < 6e4) ? e : 0.0;
    const float scale = asfloat(g_stats[kStGIScale]);
    uint seed = HashU(i * 3517u + g_pass * 9133u);
    uint b = (uint)slot * kS3Stride;
    InterlockedAdd(g_surf[b + 8u], 1u);
    InterlockedAdd(g_surf[b + 15u], (uint)min(floor(e.r * scale + Rand(seed)), 65535.0));
    InterlockedAdd(g_surf[b + 18u], (uint)min(floor(e.g * scale + Rand(seed)), 65535.0));
    InterlockedAdd(g_surf[b + 19u], (uint)min(floor(e.b * scale + Rand(seed)), 65535.0));
    InterlockedMax(g_stats[kStMaxGI], asuint(max(max(e.r, e.g), e.b)));
}

[numthreads(64, 1, 1)]
void Rtgi3SurfGIResolve(uint3 id : SV_DispatchThreadID)
{
    uint n = min(g_stats[kStTouched], kS3TouchCap);
    if (id.x >= n)
    {
        return;
    }
    uint slot = g_surf[S3TouchBase() + id.x];
    uint b = slot * kS3Stride;
    uint cnt = g_surf[b + 8u];
    if (cnt == 0u)
    {
        return;
    }
    const float scale = asfloat(g_stats[kStGIScale]);
    float3 e = float3(g_surf[b + 15u], g_surf[b + 18u], g_surf[b + 19u]) / (max(scale, 1e-9) * cnt);
    float3 old;
    bool had = S3GetGI(slot, old);
    uint ups = g_surf[b + 17u] >> 16;
    e = had ? lerp(old, e, max(1.0 / (ups + 1.0), 0.125)) : e;
    e = all(e == e) && all(e < 6e4) ? max(e, 0.0) : old;
    g_surf[b + 16u] = f32tof16(e.r) | (f32tof16(e.g) << 16);
    g_surf[b + 17u] = f32tof16(e.b) | (min(ups + 1u, 65535u) << 16);
    g_surf[b + 8u] = 0u;
    g_surf[b + 15u] = 0u;
    g_surf[b + 18u] = 0u;
    g_surf[b + 19u] = 0u;
}

// ================================ round 3 (ADR-0058 amendment 4): surface probes + a current-frame contact pass ================
// Ray side (the frame the rays were made for; in game 2-3 frames old): Rtgi3PTouch finds or makes the probes the frame's pixels
// lie on (rtgi3_sprobe.hlsli), Rtgi3PTrace traces kPRays rays for each probe due this pass, Rtgi3PBlend folds them in.
// Apply side (the current frame; in game the D3D11 resolve): Rtgi3Contact measures each pixel's own contact openness and
// contact light in screen space (a visibility bitmask, cosine-weighted), Rtgi3NearFilter smooths it, Rtgi3Resolve3 reads the
// probes at the pixel's own world position:
//   E = sum over its two levels of (E_beyond x clamp(V_c,px / V_c,probe, 0, 2) + L_c,px), the volume's E_full where no probe is
//   ready (new surfaces, a probe's first updates).
// Nothing here depends on where the probes or pixels sit on the screen; the only screen-space part is the contact pass, of the
// current frame, so it has nothing to reproject.

static const uint kStPTouched = 14u, kStPMade = 15u;
static const float kPHalfPi = 1.57079633;

// in game (bit 27): rt_rad_cs.hlsl marked this ray-frame pixel as a moving object (t4 w = 1: Fox's object velocity, r > 0.5)
bool PObject(uint i)
{
    return (g_flags & 134217728u) != 0u && g_ad[i].w != 0u;
}

// due this pass: every touched probe while they fit the budget, else each one every stride passes (spread by its slot)
bool PDue(uint slot, uint count)
{
    uint stride = max((count + g_pBudget - 1u) / max(g_pBudget, 1u), 1u);
    return ((HashU(slot * 2654435761u) >> 8) + g_pass) % stride == 0u;
}

// every pixel of the ray frame: the cell its point lies in, at the two levels round its distance (made on first sight); with
// g_flags bit 23 half of them, a checkerboard that turns every pass (a probe is 8-32 pixels across: every one is still touched)
[numthreads(8, 8, 1)]
void Rtgi3PTouch(uint3 id : SV_DispatchThreadID)
{
    if (id.x >= g_w || id.y >= g_h)
    {
        return;
    }
    if ((g_flags & 8388608u) != 0u && ((id.x + id.y + g_pass) & 1u) != 0u)
    {
        return;
    }
    uint i = id.y * g_pitch + id.x;
    float4 P = g_pos[i];
    if (P.w <= 0.0)
    {
        return;
    }
    // in game (bit 27): a moving object (t4 w, Fox's object velocity) makes no probe; one made there would stay where the
    // character was. Its pixels take the volume and the contact pass (Rtgi3Resolve3)
    if (PObject(i))
    {
        return;
    }
    float4 nn = g_nrm[i];
    float3 sn = Rtgi3OctDecode(nn.xy);
    float3 gn = Rtgi3OctDecode(nn.zw);
    float3 pw = P.xyz + g_E;
    float lf = PLevelF(P.w);
    uint l0 = (uint)floor(lf);
    float t = lf - (float)l0;
    uint face = PFace(gn);
    [unroll]
    for (uint k = 0u; k < 2u; ++k)
    {
        uint l = l0 + k;
        if ((k == 0u && t > 0.98) || (k == 1u && (t < 0.02 || l >= g_pLevels)))
        {
            continue;
        }
        float s = PSpacing(l);
        bool created;
        bool taken;
        int slot = PFind(PKey(l, int3(floor(pw / s)), face), true, g_pass, g_maxAge, created, taken);
        if (slot < 0)
        {
            InterlockedAdd(g_stats[kStNoSlot], 1u);
            continue;
        }
        uint m = (uint)slot * kPMeta;
        if (created)
        {
            // the probe sits on the first pixel that finds its cell empty: on the surface, whatever the cell's shape
            uint b = (uint)slot * kPRec;
            float2 oe = Rtgi3OctEncode(gn);
            g_pd[b] = float4(pw, asfloat(Rtgi3Pack2(oe.x, oe.y)));
            g_pd[b + 1u] = float4(sn, g_pRcK * s);
            [unroll]
            for (uint r = 2u; r < kPRec; ++r)
            {
                g_pd[b + r] = 0.0;
            }
            g_pk[m + 2u] = l << 16;
            InterlockedAdd(g_stats[kStPMade], 1u);
        }
        g_pk[m + 1u] = g_pass;
        if ((g_pk[m + 2u] & 0xffffu) < kPSettle)
        {
            uint3 q = (uint3)clamp((pw / s - floor(pw / s)) * 1023.0 + 0.5, 0.0, 1023.0);
            uint3 qs = (uint3)clamp(sn * 511.5 + 512.0, 0.0, 1023.0);
            uint3 qg = (uint3)clamp(gn * 511.5 + 512.0, 0.0, 1023.0);
            InterlockedAdd(g_pk[m + 4u], q.x);
            InterlockedAdd(g_pk[m + 5u], q.y);
            InterlockedAdd(g_pk[m + 6u], q.z);
            InterlockedAdd(g_pk[m + 7u], 1u);
            InterlockedAdd(g_pk[m + 8u], qs.x);
            InterlockedAdd(g_pk[m + 9u], qs.y);
            InterlockedAdd(g_pk[m + 10u], qs.z);
            InterlockedAdd(g_pk[m + 11u], qg.x);
            InterlockedAdd(g_pk[m + 12u], qg.y);
            InterlockedAdd(g_pk[m + 13u], qg.z);
        }
        uint prev;
        InterlockedExchange(g_pk[m + 3u], g_pass + 1u, prev);
        if (prev != g_pass + 1u)
        {
            uint e;
            InterlockedAdd(g_stats[kStPTouched], 1u, e);
            if (e < kPCap)
            {
                g_pk[PListBase() + e] = (uint)slot;
                g_pk[m + 14u] = e;
            }
        }
    }
}

// the touched probes still settling: their position and normals the running mean of their pixels' (this pass's sums)
[numthreads(64, 1, 1)]
void Rtgi3PNorm(uint3 gid : SV_GroupID, uint gi : SV_GroupIndex)
{
    uint count = min(g_stats[kStPTouched], kPCap);
    uint e = (gid.y * 256u + gid.x) * 64u + gi;
    if (e >= count)
    {
        return;
    }
    uint slot = g_pk[PListBase() + e];
    uint m = slot * kPMeta;
    uint meta = g_pk[m + 2u];
    uint n = meta & 0xffffu;
    uint cnt = g_pk[m + 7u];
    if (n >= kPSettle || cnt == 0u)
    {
        return;
    }
    float s = PSpacing(meta >> 16);
    uint b = slot * kPRec;
    float4 r0 = g_pd[b];
    float4 r1 = g_pd[b + 1u];
    float inv = 1.0 / cnt;
    float3 off = float3(g_pk[m + 4u], g_pk[m + 5u], g_pk[m + 6u]) * (inv / 1023.0);
    float3 pw = (floor(r0.xyz / s) + off) * s;
    float3 sn = normalize(float3(g_pk[m + 8u], g_pk[m + 9u], g_pk[m + 10u]) * inv - 512.0 + 1e-3);
    float3 gn = normalize(float3(g_pk[m + 11u], g_pk[m + 12u], g_pk[m + 13u]) * inv - 512.0 + 1e-3);
    if (n > 0u)
    {
        // the running mean over the settling updates (each pass's pixels count once)
        float k = 1.0 / (n + 1.0);
        float3 gn0 = Rtgi3OctDecode(Rtgi3Half2(asuint(r0.w)));
        pw = lerp(r0.xyz, pw, k);
        sn = normalize(lerp(r1.xyz, sn, k));
        gn = normalize(lerp(gn0, gn, k));
    }
    float2 oe = Rtgi3OctEncode(gn);
    g_pd[b] = float4(pw, asfloat(Rtgi3Pack2(oe.x, oe.y)));
    g_pd[b + 1u] = float4(sn, r1.w);
    [unroll]
    for (uint k2 = 4u; k2 < 14u; ++k2)
    {
        g_pk[m + k2] = 0u;
    }
}

groupshared float4 gs_pA[64];   // E_beyond rgb + open rays
groupshared float4 gs_pR[64];   // direction term r + back faces
groupshared float4 gs_pG[64];   // direction term g + sky
groupshared float4 gs_pB[64];   // direction term b
groupshared float4 gs_pC[64];   // L_c

// 4 probes per group, kPRays rays each: cosine-weighted round the probe's shading normal, mirrored above its geometric surface
// (as the screen probes), stratified 4 x 4 and turned by a rotation per update keyed by the probe and its update count (fixed
// in the world: the camera does not choose them). Rays go to the sky; hits are lit by HitLight (whose indirect light is the
// surface probes' at the hit, the volume's where none is ready). The new estimate goes to the list entry's scratch record.
[numthreads(64, 1, 1)]
void Rtgi3PTrace(uint3 gid : SV_GroupID, uint gi : SV_GroupIndex)
{
    uint count = min(g_stats[kStPTouched], kPCap);
    uint e = (gid.y * 256u + gid.x) * 4u + gi / kPRays;
    uint ray = gi % kPRays;
    float4 A = 0.0;
    float4 R = 0.0;
    float4 G = 0.0;
    float4 B = 0.0;
    float4 C = 0.0;
    uint slot = 0u;
    bool active = false;
    if (e < count)
    {
        slot = g_pk[PListBase() + e];
        active = PDue(slot, count);
    }
    const uint loops = max(g_pLoops, 1u);
    for (uint lp = 0u; lp < loops && active; ++lp)
    {
        uint b = slot * kPRec;
        float4 r0 = g_pd[b];
        float4 r1 = g_pd[b + 1u];
        float3 gn = Rtgi3OctDecode(Rtgi3Half2(asuint(r0.w)));
        float3 sn = r1.xyz;
        float rc = r1.w;
        float3 P = r0.xyz - g_E;
        float dist = length(P - CamE().xyz);
        uint key = g_pk[slot * kPMeta];
        uint n = PUpdates(slot);
        uint seed = HashU(key ^ (n * 0x9e3779b9u));
        float rot = Rand(seed);
        uint seed2 = HashU(seed + (ray + lp * kPRays) * 7919u + 1u);
        float2 u = (float2(ray & 3u, ray >> 2) + float2(Rand(seed2), Rand(seed2))) * 0.25;
        u.y = frac(u.y + rot + (float)lp / (float)loops);
        float3 d = RtgiProbeDir(sn, gn, CosDir(sn, u));
        float3 dc = d / max(dot(d, sn), 0.25);
        // the ray starts past the first 2 cm + 0.2 % of the distance (the screen probes' rule): a probe sits where the pixels
        // are, and the pixels of relief-mapped ground lie a few cm under the triangles the rays see
        float bias = 0.003 + 0.0006 * dist;
        RayDesc rd;
        rd.Origin = P + gn * bias;
        rd.Direction = d;
        rd.TMin = 0.02 + 0.002 * dist;
        rd.TMax = 1e5;
        uint rkey = HashU(key + (ray + lp * kPRays) * 104729u + n * 7919u);
        float t;
        uint inst;
        uint prim;
        bool front;
        bool hit = RayHit3(rd, rkey, t, inst, prim, front);
        // a back face this close: the probe sits just behind a surface the rays see but the screen does not (the mod's relief
        // draws the ground a few cm under the triangles; far away the ground the rays see is a coarser version, up to ~1 m
        // off at 30 m; the shadow pass's own copies of things), so the ray goes on past it. The corrected truth does the same
        // (tests/ref/ref_trace.cpp REF_UNBURY, tools/ref_unbury.py)
        const float under = 0.25 + 0.02 * dist;
        [unroll]
        for (uint rt = 0u; rt < 2u; ++rt)
        {
            if (hit && t < under && IsBack(inst, prim, front))
            {
                rd.TMin = t + 0.002 + 0.0005 * dist;
                hit = RayHit3(rd, rkey, t, inst, prim, front);
            }
        }
        if (!hit)
        {
            float3 Ls = SkyRad(d) * g_expo;
            A += float4(Ls, 1.0);
            R.xyz += Ls.r * dc;
            G.xyz += Ls.g * dc;
            B.xyz += Ls.b * dc;
            G.w += 1.0;
            C.w += 1.0;   // rays in the means
        }
        else
        {
            // a back face is lit like any surface (the truth's tracer is two-sided, and so were the screen probes); it is also
            // counted: a probe that sees them in 3 rays of 8 sits inside a wall
            R.w += IsBack(inst, prim, front) ? 1.0 : 0.0;
            C.w += 1.0;
            float3 hp = rd.Origin + d * t;
            float3 nh = HitNormal(inst, prim, d);
            g_hitPrim = inst == 0u ? prim : 0xffffffffu;
            float3 L = HitLight(hp, nh, -d, rkey, HitScreen(hp, nh));
            g_hitPrim = 0xffffffffu;
            if (t <= rc)
            {
                C.rgb += L;
            }
            else
            {
                A += float4(L, 1.0);
                R.xyz += L.r * dc;
                G.xyz += L.g * dc;
                B.xyz += L.b * dc;
            }
        }
    }
    gs_pA[gi] = A;
    gs_pR[gi] = R;
    gs_pG[gi] = G;
    gs_pB[gi] = B;
    gs_pC[gi] = C;
    GroupMemoryBarrierWithGroupSync();
    [unroll]
    for (uint s2 = kPRays / 2u; s2 > 0u; s2 >>= 1)
    {
        if (ray < s2)
        {
            gs_pA[gi] += gs_pA[gi + s2];
            gs_pR[gi] += gs_pR[gi + s2];
            gs_pG[gi] += gs_pG[gi + s2];
            gs_pB[gi] += gs_pB[gi + s2];
            gs_pC[gi] += gs_pC[gi + s2];
        }
        GroupMemoryBarrierWithGroupSync();
    }
    if (active && ray == 0u)
    {
        const float all = 1.0 / (kPRays * loops);
        const float inv = 1.0 / max(gs_pC[gi].w, 1.0);
        uint sb = PScratchBase() + e * 5u;
        g_pd[sb] = gs_pA[gi] * inv;
        g_pd[sb + 1u] = float4(gs_pR[gi].xyz * inv, gs_pR[gi].w * all);
        g_pd[sb + 2u] = float4(gs_pG[gi].xyz * inv, gs_pG[gi].w * all);
        g_pd[sb + 3u] = float4(gs_pB[gi].xyz * inv, 1.0);
        g_pd[sb + 4u] = float4(gs_pC[gi].rgb * inv, 0.0);
    }
}

// Each traced probe's new estimate shared with the traced probes of the 26 cells round it on its own surface (same level and
// face; plane, facing, and exp(-d^2 / s^2) by distance): the noise of 16 rays falls about 2.4 x on a flat surface, the light
// is blurred over one probe spacing (round 2's screen probes shared over 2 tiles). g_flags bit 15: off.
[numthreads(64, 1, 1)]
void Rtgi3PFilter(uint3 gid : SV_GroupID, uint gi : SV_GroupIndex)
{
    uint count = min(g_stats[kStPTouched], kPCap);
    uint e = (gid.y * 256u + gid.x) * 64u + gi;
    if (e >= count)
    {
        return;
    }
    uint slot = g_pk[PListBase() + e];
    if (!PDue(slot, count))
    {
        return;
    }
    uint sb = PScratchBase() + e * 5u;
    uint so = PScratch2Base() + e * 5u;
    if ((g_flags & 32768u) != 0u)
    {
        [unroll]
        for (uint k0 = 0u; k0 < 5u; ++k0)
        {
            g_pd[so + k0] = g_pd[sb + k0];
        }
        return;
    }
    uint meta = g_pk[slot * kPMeta + 2u];
    uint l = meta >> 16;
    float s = PSpacing(l);
    uint b = slot * kPRec;
    float4 r0 = g_pd[b];
    float3 sn = g_pd[b + 1u].xyz;
    float3 gn = Rtgi3OctDecode(Rtgi3Half2(asuint(r0.w)));
    int3 c = int3(floor(r0.xyz / s));
    uint face = PFace(gn);
    float4 acc[5];
    [unroll]
    for (uint k1 = 0u; k1 < 5u; ++k1)
    {
        acc[k1] = 0.0;
    }
    float wsum = 0.0;
    [loop]
    for (uint k = 0u; k < 27u; ++k)
    {
        int3 o = int3(k % 3u, (k / 3u) % 3u, k / 9u) - 1;
        uint q = slot;
        if (any(o != 0))
        {
            bool cr;
            bool tk;
            int sq = PFind(PKey(l, c + o, face), false, g_pass, 0u, cr, tk);
            if (sq < 0)
            {
                continue;
            }
            q = (uint)sq;
            if (g_pk[q * kPMeta + 3u] != g_pass + 1u || !PDue(q, count))
            {
                continue;
            }
        }
        uint eq = q == slot ? e : g_pk[q * kPMeta + 14u];
        if (eq >= count)
        {
            continue;
        }
        float4 q0 = g_pd[q * kPRec];
        float3 qn = Rtgi3OctDecode(Rtgi3Half2(asuint(q0.w)));
        float3 d = q0.xyz - r0.xyz;
        float plane = abs(dot(d, gn)) + abs(dot(d, qn));
        float w = q == slot ? 1.0 : exp(-plane / (0.25 * s + 0.005)) * pow(saturate(dot(sn, g_pd[q * kPRec + 1u].xyz)), g_facePow) *
            exp(-dot(d, d) / (s * s));
        if (w <= 1e-4)
        {
            continue;
        }
        uint qb = PScratchBase() + eq * 5u;
        [unroll]
        for (uint k2 = 0u; k2 < 5u; ++k2)
        {
            acc[k2] += w * g_pd[qb + k2];
        }
        wsum += w;
    }
    float iw = 1.0 / max(wsum, 1e-6);
    [unroll]
    for (uint k3 = 0u; k3 < 4u; ++k3)
    {
        g_pd[so + k3] = acc[k3] * iw;
    }
    g_pd[so + 3u] = float4(acc[3].xyz * iw, 1.0);
    g_pd[so + 4u] = acc[4] * iw;
}

float4 PSafe(float4 v, float4 fallback)
{
    return all(v == v) && all(abs(v) < 6e4) ? v : fallback;
}

// the traced probes: their new estimate into the running mean (n / (n + 1) up to g_pHyst; the first update replaces)
[numthreads(64, 1, 1)]
void Rtgi3PBlend(uint3 gid : SV_GroupID, uint gi : SV_GroupIndex)
{
    uint count = min(g_stats[kStPTouched], kPCap);
    uint e = (gid.y * 256u + gid.x) * 64u + gi;
    if (e >= count)
    {
        return;
    }
    uint slot = g_pk[PListBase() + e];
    if (!PDue(slot, count))
    {
        return;
    }
    uint sb = PScratch2Base() + e * 5u;
    float4 nA = g_pd[sb];
    float4 nR = g_pd[sb + 1u];
    float4 nG = g_pd[sb + 2u];
    float4 nB = g_pd[sb + 3u];
    float4 nC = g_pd[sb + 4u];
    if (nB.w < 0.5)
    {
        return;
    }
    uint m = slot * kPMeta;
    uint meta = g_pk[m + 2u];
    uint n = meta & 0xffffu;
    float h = n == 0u ? 0.0 : min(1.0 - 1.0 / (n + 1.0), g_pHyst);
    uint b = slot * kPRec;
    float4 o2 = g_pd[b + 2u];
    float4 o3 = g_pd[b + 3u];
    float4 o4 = g_pd[b + 4u];
    float4 o5 = g_pd[b + 5u];
    float4 o6 = g_pd[b + 6u];
    g_pd[b + 2u] = PSafe(lerp(nA, o2, h), o2);
    g_pd[b + 3u] = PSafe(lerp(nR, o3, h), o3);
    g_pd[b + 4u] = PSafe(lerp(nG, o4, h), o4);
    g_pd[b + 5u] = PSafe(lerp(float4(nB.xyz, 0.0), o5, h), o5);
    g_pd[b + 6u] = PSafe(lerp(nC, o6, h), o6);
    g_pk[m + 2u] = (meta & 0xffff0000u) | min(n + 1u, 65535u);
}

// ---- the contact pass (current frame, screen space) ----
float3 ViewPos(float3 p)
{
    uint er = ER();
    float3 d = p - g_pos[er + 6].xyz;
    return d.x * g_pos[er + 1].xyz + d.y * g_pos[er + 2].xyz + d.z * g_pos[er + 3].xyz;
}

float3 ViewVec(float3 v)
{
    uint er = ER();
    return v.x * g_pos[er + 1].xyz + v.y * g_pos[er + 2].xyz + v.z * g_pos[er + 3].xyz;
}

float2 PFastAcos(float2 x)
{
    float2 o = -0.156583 * abs(x) + kPHalfPi;
    o *= sqrt(1.0 - abs(x));
    return float2(x.x >= 0.0 ? o.x : kPi - o.x, x.y >= 0.0 ? o.y : kPi - o.y);
}

// the 32 sectors of a slice's half-disc between two horizon fractions (SSILVB's ComputeOccludedBitfield)
uint POccBits(float lo, float hi)
{
    uint start = (uint)(saturate(lo) * 32.0);
    uint ang = (uint)ceil(saturate(hi - lo) * 32.0);
    uint bits = ang > 0u ? (0xffffffffu >> (32u - min(ang, 32u))) : 0u;
    return start < 32u ? bits << start : 0u;
}

// the cosine-weighted share of a slice's half-disc that a set of sectors holds (all 32: 1)
float PBitsCos(uint bits)
{
    float s = 0.0;
    [loop]
    while (bits != 0u)
    {
        uint k = firstbitlow(bits);
        bits &= bits - 1u;
        s += cos(((k + 0.5) / 32.0) * kPi - kPHalfPi);
    }
    return s * (kPi / 64.0);
}

// Each pixel of the current frame: what the depth buffer shows within r_c of its two probe levels (r_c = g_pRcK x the level's
// spacing): the open share V_c (cosine-weighted, as the probes' rays count it) and the light of what is within (SSIL with a
// visibility bitmask: Therrien et al. 2023, as ssilvb_cs.hlsl; samples beyond r_c are ignored, thickness g_pThick x r_c). The
// light a sample sends is its albedo x (direct + last frame's GI), as at a ray hit. u5 = (L_c, V_c) at r_c of the lower level,
// u6 = the same at the upper level's.
[numthreads(8, 8, 1)]
void Rtgi3Contact(uint3 id : SV_DispatchThreadID)
{
    if (id.x >= g_w || id.y >= g_h)
    {
        return;
    }
    uint i = id.y * g_pitch + id.x;
    float4 P = g_pos[i];
    g_out0[i] = float4(0.0, 0.0, 0.0, 1.0);
    g_out1[i] = float4(0.0, 0.0, 0.0, 1.0);
    if (P.w <= 0.0)
    {
        return;
    }
    float lf = PLevelF(P.w);
    uint l0 = (uint)floor(lf);
    float r0 = g_pRcK * PSpacing(l0);
    float r1 = g_pRcK * PSpacing(min(l0 + 1u, g_pLevels - 1u));
    float3 posVS = ViewPos(P.xyz);
    float3 nVS = normalize(ViewVec(Rtgi3OctDecode(g_nrm[i].xy)));
    float3 viewDir = normalize(-posVS);
    float4 proj = g_pos[ER() + 4];
    float4 c28 = g_pos[ER() + 5];
    // r_1 in half-res pixels (square pixels: |proj.x| / half width = proj.y / half height)
    float rpx = r1 * c28.z / (4.0 * abs(proj.x) * max(posVS.z, 1e-3));
    if (rpx < 1.0)
    {
        return;
    }
    const float2 sgn = float2(proj.x < 0.0 ? -1.0 : 1.0, proj.y < 0.0 ? 1.0 : -1.0);   // a step down the screen is -y in view
    float thick = g_pThick * r1;
    uint slices = max(g_pSlices, 1u);
    const uint steps = 8u;
    float noise = IGN(float2(id.xy));
    float stepOff = 0.25 * (float)((id.y - id.x) & 3u);
    float3 L0 = 0.0;
    float3 L1 = 0.0;
    float V0 = 0.0;
    float V1 = 0.0;
    float wS = 0.0;
    [loop]
    for (uint sl = 0u; sl < slices; ++sl)
    {
        float ang = ((float)sl + noise) * (kPi / (float)slices);
        float2 dir = float2(cos(ang), sin(ang));
        float3 sliceDir = normalize(float3(dir * sgn, 0.0));
        float3 planeN = normalize(cross(sliceDir, viewDir));
        float3 tangent = cross(viewDir, planeN);
        float3 projN = nVS - planeN * dot(nVS, planeN);
        float lenN = length(projN);
        if (lenN < 1e-4)
        {
            continue;
        }
        float nAng = -sign(dot(projN, tangent)) * acos(clamp(dot(projN / lenN, viewDir), -1.0, 1.0));
        uint occ0 = 0u;
        uint occ1 = 0u;
        float3 l0s = 0.0;
        float3 l1s = 0.0;
        [unroll]
        for (uint side = 0u; side < 2u; ++side)
        {
            const bool right = side == 0u;
            const float sd = right ? 1.0 : -1.0;
            [loop]
            for (uint j = 0u; j < steps; ++j)
            {
                float a = ((float)j + stepOff + 1.0) / (float)steps;
                float off = max(a * a * rpx, (float)j + 1.0);
                int2 q = int2(round(float2(id.xy) + dir * (off * sd)));
                if (any(q < 0) || q.x >= (int)g_w || q.y >= (int)g_h)
                {
                    break;
                }
                uint jq = (uint)q.y * g_pitch + (uint)q.x;
                float4 Pq = g_pos[jq];
                if (Pq.w <= 0.0)
                {
                    continue;
                }
                float3 sVS = ViewPos(Pq.xyz);
                float3 toS = sVS - posVS;
                float d2 = dot(toS, toS);
                if (d2 > r1 * r1 || d2 < 1e-10)
                {
                    continue;
                }
                float3 pToS = toS * rsqrt(d2);
                float3 pToSB = normalize(sVS - viewDir * thick - posVS);
                float2 fb = PFastAcos(clamp(float2(dot(pToS, viewDir), dot(pToSB, viewDir)), -1.0, 1.0));
                fb = saturate(((sd * -fb) - nAng + kPHalfPi) / kPi);
                fb = right ? fb.yx : fb.xy;
                uint bits = POccBits(fb.x, fb.y);
                uint new1 = bits & ~occ1;
                occ1 |= bits;
                uint new0 = 0u;
                if (d2 <= r0 * r0)
                {
                    new0 = bits & ~occ0;
                    occ0 |= bits;
                }
                if ((new0 | new1) != 0u)
                {
                    float3 alb;
                    float3 dl;
                    PixelLight(jq, alb, dl);
                    float3 Ls = Bleed(min(alb, g_albMax)) * (dl + max(g_final[jq].rgb, 0.0)) * g_expo * g_bounce;
                    float facing = saturate(dot(normalize(ViewVec(Rtgi3OctDecode(g_nrm[jq].xy))), -pToS));
                    l1s += PBitsCos(new1) * facing * Ls;
                    l0s += PBitsCos(new0) * facing * Ls;
                }
            }
        }
        V0 += lenN * (1.0 - PBitsCos(occ0));
        V1 += lenN * (1.0 - PBitsCos(occ1));
        L0 += lenN * l0s;
        L1 += lenN * l1s;
        wS += lenN;
    }
    if (wS > 1e-6)
    {
        float iw = 1.0 / wS;
        g_out0[i] = float4(L0 * iw, saturate(V0 * iw));
        g_out1[i] = float4(L1 * iw, saturate(V1 * iw));
    }
}

// The half-res pixel point p (world - E) projects to in this frame's camera, or -1 off screen (HitScreen without the match)
int PScreenPx(float3 p)
{
    uint er = ER();
    float3 d = p - g_pos[er + 6].xyz;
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
    return q.y * (int)g_pitch + q.x;
}

// The contact pass with its directions fixed in the world (the default): g_pSlices azimuths (8 High, 4 Balanced) in the pixel's tangent
// plane (its geometric normal's frame, built from the world's up axis), 6 steps out to r_c each; at each step the depth buffer
// shows what stands there and the highest elevation seen sets that azimuth's horizon. Open share per azimuth = cos^2 of the
// horizon elevation (the cosine-weighted share of a hemisphere slice above it, as rays count it); the light of what stands at
// the horizon fills the rest. The screen-space slices of Rtgi3Contact turn with the view, so a camera move changed the answer at
// the same world point (the canyon walk: 11 % of pixels > 3 % per frame from that pass alone, 0.02 % without it); here only
// what is visible changes it. No noise and no history: the same view gives the same answer.
[numthreads(8, 8, 1)]
void Rtgi3ContactW(uint3 id : SV_DispatchThreadID)
{
    if (id.x >= g_w || id.y >= g_h)
    {
        return;
    }
    uint i = id.y * g_pitch + id.x;
    float4 P = g_pos[i];
    g_out0[i] = float4(0.0, 0.0, 0.0, 1.0);
    g_out1[i] = float4(0.0, 0.0, 0.0, 1.0);
    if (P.w <= 0.0)
    {
        return;
    }
    float3 gn = Rtgi3OctDecode(g_nrm[i].zw);
    float lf = PLevelF(P.w);
    uint l0 = (uint)floor(lf);
    float r0 = g_pRcK * PSpacing(l0);
    float r1 = g_pRcK * PSpacing(min(l0 + 1u, g_pLevels - 1u));
    // samples nearer than a pixel's footprint say nothing
    float foot = 2.0 * abs(g_pos[ER() + 4].y) / (float)g_h * P.w;
    if (r1 < 2.0 * foot)
    {
        return;
    }
    float3 t;
    float3 b;
    Frame(gn, t, b);
    const uint dirs = clamp(g_pSlices, 2u, 16u);
    const uint steps = 6u;
    float3 L0 = 0.0;
    float3 L1 = 0.0;
    float V0 = 0.0;
    float V1 = 0.0;
    [loop]
    for (uint k = 0u; k < dirs; ++k)
    {
        float ph = ((float)k + 0.5) * (2.0 * kPi / (float)dirs);
        float3 dir = t * cos(ph) + b * sin(ph);
        float s0 = 0.0;
        float s1 = 0.0;
        float3 h0 = 0.0;
        float3 h1 = 0.0;
        [loop]
        for (uint j = 0u; j < steps; ++j)
        {
            float a = ((float)j + 1.0) / (float)steps;
            float rj = max(r1 * a * a, 1.5 * foot);
            int q = PScreenPx(P.xyz + dir * rj);
            if (q < 0)
            {
                break;
            }
            float4 Pq = g_pos[(uint)q];
            if (Pq.w <= 0.0 || (uint)q == i)
            {
                continue;
            }
            float3 v = Pq.xyz - P.xyz;
            float d = length(v);
            if (d > r1 || d < 1e-4)
            {
                continue;
            }
            float s = dot(v, gn) / d;   // sine of the elevation above the tangent plane
            if (s <= s1 && (d > r0 || s <= s0))
            {
                continue;
            }
            float3 alb;
            float3 dl;
            PixelLight((uint)q, alb, dl);
            float3 Ls = Bleed(min(alb, g_albMax)) * (dl + max(g_final[(uint)q].rgb, 0.0)) * g_expo * g_bounce *
                saturate(dot(Rtgi3OctDecode(g_nrm[(uint)q].xy), -v / d));
            if (s > s1)
            {
                s1 = s;
                h1 = Ls;
            }
            if (d <= r0 && s > s0)
            {
                s0 = s;
                h0 = Ls;
            }
        }
        s0 = saturate(s0);
        s1 = saturate(s1);
        V0 += 1.0 - s0 * s0;
        V1 += 1.0 - s1 * s1;
        L0 += s0 * s0 * h0;
        L1 += s1 * s1 * h1;
    }
    float iw = 1.0 / (float)dirs;
    g_out0[i] = float4(L0 * iw, saturate(V0 * iw));
    g_out1[i] = float4(L1 * iw, saturate(V1 * iw));
}

// The contact pass's local means on a grid of 4 x 4 pixels (round 3): each cell's centre pixel averages the smoothed contact
// results over +-16 pixels (9 x 9 taps, Gaussian sigma 8 px, its own plane and facing). Two a-trous steps (4, 8) at full
// resolution did the same for 2 ms more. t8 / t9 -> u5 / u6, one float4 per cell; a cell with no surface at its centre: w < 0.
uint CMeanW()
{
    return (g_w + 3u) / 4u;
}

uint CMeanCentre(uint2 c)
{
    uint2 q = min(c * 4u + 2u, uint2(g_w, g_h) - 1u);
    return q.y * g_pitch + q.x;
}

[numthreads(8, 8, 1)]
void Rtgi3CMean(uint3 id : SV_DispatchThreadID)
{
    uint qw = CMeanW();
    uint qh = (g_h + 3u) / 4u;
    if (id.x >= qw || id.y >= qh)
    {
        return;
    }
    uint o = id.y * qw + id.x;
    uint ic = CMeanCentre(id.xy);
    float4 P = g_pos[ic];
    if (P.w <= 0.0)
    {
        g_out0[o] = float4(0.0, 0.0, 0.0, -1.0);
        g_out1[o] = float4(0.0, 0.0, 0.0, -1.0);
        return;
    }
    float3 gn = Rtgi3OctDecode(g_nrm[ic].zw);
    float planeTol = 0.02 + 0.02 * P.w;
    int2 c = int2(min(id.xy * 4u + 2u, uint2(g_w, g_h) - 1u));
    float4 s0 = 0.0;
    float4 s1 = 0.0;
    float wsum = 0.0;
    [loop]
    for (int dy = -4; dy <= 4; ++dy)
    {
        [loop]
        for (int dx = -4; dx <= 4; ++dx)
        {
            int2 q = c + int2(dx, dy) * 4;
            if (any(q < 0) || q.x >= (int)g_w || q.y >= (int)g_h)
            {
                continue;
            }
            uint j = (uint)q.y * g_pitch + (uint)q.x;
            float4 Pq = g_pos[j];
            if (Pq.w <= 0.0)
            {
                continue;
            }
            float3 gnq = Rtgi3OctDecode(g_nrm[j].zw);
            float w = exp(-(float)(dx * dx + dy * dy) * (16.0 / 128.0)) * exp(-abs(dot(Pq.xyz - P.xyz, gn)) / planeTol) *
                pow(saturate(dot(gnq, gn)), 8.0);
            s0 += w * g_in0[j];
            s1 += w * g_in1[j];
            wsum += w;
        }
    }
    g_out0[o] = wsum > 1e-6 ? s0 / wsum : float4(0.0, 0.0, 0.0, -1.0);
    g_out1[o] = wsum > 1e-6 ? s1 / wsum : float4(0.0, 0.0, 0.0, -1.0);
}

// the local mean at pixel id (P, gn): the 4 nearest grid cells, bilinear, weighted by their centre's plane and facing
void CMeanAt(uint2 id, float3 P, float3 gn, float dist, out float4 m0, out float4 m1)
{
    uint qw = CMeanW();
    uint qh = (g_h + 3u) / 4u;
    float2 g = (float2(id) - 1.5) / 4.0;
    int2 c0 = int2(floor(g));
    float2 f = g - float2(c0);
    m0 = 0.0;
    m1 = 0.0;
    float wsum = 0.0;
    float planeTol = 0.02 + 0.01 * dist;
    [unroll]
    for (uint k = 0u; k < 4u; ++k)
    {
        int2 c = c0 + int2(k & 1u, k >> 1);
        if (any(c < 0) || c.x >= (int)qw || c.y >= (int)qh)
        {
            continue;
        }
        uint o = (uint)c.y * qw + (uint)c.x;
        float4 a = g_in2[o];
        if (a.w < 0.0)
        {
            continue;
        }
        uint ic = CMeanCentre(uint2(c));
        float3 Pc = g_pos[ic].xyz;
        float3 gnc = Rtgi3OctDecode(g_nrm[ic].zw);
        float w = ((k & 1u) ? f.x : 1.0 - f.x) * ((k >> 1) ? f.y : 1.0 - f.y) * exp(-abs(dot(Pc - P, gn)) / planeTol) *
            pow(saturate(dot(gnc, gn)), 8.0) + 1e-6;
        m0 += w * a;
        m1 += w * g_in3[o];
        wsum += w;
    }
    if (wsum <= 1e-5)
    {
        m0 = float4(0.0, 0.0, 0.0, -1.0);
        m1 = m0;
        return;
    }
    m0 /= wsum;
    m1 /= wsum;
}

// Each pixel of the current frame: its probes at its two levels (the contact pass's t8 / t9, filtered), the volume where none is
// ready. With g_flags bit 16 (default) the contact pass only says how this pixel differs from its own surroundings: its open
// share against the local mean of the same pass (t11 / t12: the contact results blurred over about a probe's footprint), its
// contact light as the probe's own L_c plus its difference from that mean. Screen space and rays then never meet in one
// ratio: the screen pass counts grass cards as solid and has its own thickness guess, the rays let a leaf share through, and
// V_c,px / V_c,probe read the canyon 8 % and the fire scene 12 % dark. u7 = (ambient, light-buffer units; w = the share held, the rest is the caller's: Fox's ambient), u5 = (the probes'
// light alone, their confidence), u6 = (level, confidence, contact open share, probe weight found)
// In game: bit 27, a moving object's pixel (PObject) reads no probe: the volume's light with the contact pass's detail on it
// (its open share against the local mean, its contact light's difference from that mean). Bit 26: the result also goes into
// the ray output (u13) as RTGI v2 writes it (Rtgi3GameOut).

// in game (bit 26): this pixel's GI into the ray output in RTGI v2's layout (rtgi_v2_cs.hlsl RtgiInterp): bent normal (here the
// shading normal), sky visibility (the rays' sky share, kept so vis x the sky light at that normal stays within E), the rest of E
// as the bounce H (the resolve then gives H + vis x its sky = E), and rt_vis_cs.hlsl's sun visibility kept. vis < 0: no result
// (the resolve's hole fill takes the pixel)
void Rtgi3GameOut(uint i, float3 sn, float3 E, float vis, bool valid)
{
    if ((g_flags & 67108864u) == 0u)
    {
        return;
    }
    uint4 o0 = g_rtOut[i];
    float sunVis = Rtgi3Half2(o0.y).y;
    if (!valid)
    {
        g_rtOut[i] = uint4(o0.x, Rtgi3Pack2(-1.0, sunVis), o0.z, o0.w);
        return;
    }
    float3 sky = SkyE(sn);
    float skyL = Lum(sky);
    float v = saturate(vis);
    float eL = Lum(E);
    v = v * skyL > 0.98 * eL ? (skyL > 1e-9 ? 0.98 * eL / skyL : 0.0) : v;
    float3 H = max(E - v * sky, 0.0);
    float2 oct = Rtgi3OctEncode(sn);
    g_rtOut[i] = uint4(Rtgi3Pack2(oct.x, oct.y), Rtgi3Pack2(v, sunVis), Rtgi3Pack2(H.r, H.g), Rtgi3Pack2(H.b, 0.0));
}

[numthreads(8, 8, 1)]
void Rtgi3Resolve3(uint3 id : SV_DispatchThreadID)
{
    if (id.x >= g_w || id.y >= g_h)
    {
        return;
    }
    uint i = id.y * g_pitch + id.x;
    float4 P = g_pos[i];
    g_final[i] = 0.0;
    g_out0[i] = 0.0;
    g_out1[i] = 0.0;
    if (P.w <= 0.0)
    {
        return;   // a sky pixel: in game rt_vis_cs.hlsl's output stays
    }
    float4 nn = g_nrm[i];
    float3 sn = Rtgi3OctDecode(nn.xy);
    float3 gn = Rtgi3OctDecode(nn.zw);
    float3 V = normalize(CamE().xyz - P.xyz);
    float3 pw = P.xyz + g_E;
    const bool contactOn = (g_flags & 16u) != 0u;
    const bool debias = contactOn && (g_flags & 65536u) != 0u;
    const bool obj = PObject(i);
    const uint nObj = WaveActiveCountBits(obj);
    if (WaveIsFirstLane() && nObj > 0u)
    {
        InterlockedAdd(g_stats[kStObj], nObj);
    }
    float4 c0 = contactOn ? g_in0[i] : float4(0.0, 0.0, 0.0, 1.0);
    float4 c1 = contactOn ? g_in1[i] : float4(0.0, 0.0, 0.0, 1.0);
    float lf = PLevelF(P.w);
    uint l0 = (uint)floor(lf);
    float t = lf - (float)l0;
    float3 Ep = 0.0;
    float wp = 0.0;
    float skyP = 0.0;
    float found = 0.0;
    float cnt0 = 0.0;
    float4 cm0 = c0;
    float4 cm1 = c1;
    if (debias)
    {
        if ((g_flags & 33554432u) != 0u)
        {
            // the local means on the 4 x 4 grid (Rtgi3CMean)
            CMeanAt(id.xy, P.xyz, gn, P.w, cm0, cm1);
            cm0 = cm0.w < 0.0 ? c0 : cm0;
            cm1 = cm1.w < 0.0 ? c1 : cm1;
        }
        else
        {
            cm0 = g_in2[i];
            cm1 = g_in3[i];
        }
    }
    [unroll]
    for (uint k = 0u; k < 2u; ++k)
    {
        uint l = l0 + k;
        float wl = k == 0u ? 1.0 - t : t;
        if (wl <= 1e-4 || l >= g_pLevels || obj)
        {
            continue;
        }
        PSample r = PGather(l, pw, gn, sn);
        found += wl * r.w;
        cnt0 = k == 0u ? r.cnt : cnt0;
        if (r.w <= 1e-6)
        {
            continue;
        }
        float iw = 1.0 / r.w;
        float4 c = k == 0u ? c0 : c1;
        float3 El;
        float ratio;
        if (debias)
        {
            float4 cm = k == 0u ? cm0 : cm1;
            ratio = clamp(c.w / max(cm.w, 1e-3), 0.0, 2.0);
            El = r.E * iw * ratio + max(r.Lc * iw + c.rgb - cm.rgb, 0.0);
        }
        else
        {
            ratio = clamp(c.w / max(r.V * iw, 1e-3), 0.0, 2.0);
            El = r.E * iw * ratio + c.rgb;
        }
        float cov = wl * saturate(r.w / kPCoverFull);
        Ep += cov * El;
        skyP += cov * r.sky * iw * ratio;
        wp += cov;
    }
    float conf = saturate(wp / 0.5);
    Ep = wp > 1e-6 ? Ep / wp : 0.0;
    skyP = wp > 1e-6 ? skyP / wp : 0.0;
    // the volume where the probes are not ready (surfaces just come into view, the first updates of a probe)
    float3 Ev = 0.0;
    float wv = 0.0;
    float skyV = 0.0;
    if (conf < 0.999)
    {
        uint b0;
        float w0;
        Rtgi3BoxAt(P.xyz, gn, V, b0, w0);
        [unroll]
        for (uint kb = 0u; kb < 2u; ++kb)
        {
            uint bx = b0 + kb;
            float wb = kb == 0u ? w0 : 1.0 - w0;
            if (b0 >= g_boxes || wb <= 1e-4 || bx >= g_boxes)
            {
                continue;
            }
            Rtgi3Box rb = Rtgi3SampleBox(bx, P.xyz, sn, gn, V, false);
            if (rb.wsum <= 1e-9)
            {
                continue;
            }
            Ev += wb * rb.full.rgb;
            skyV += wb * rb.full.w;
            wv += wb;
        }
        Ev = wv > 1e-6 ? Ev / wv : 0.0;
        skyV = wv > 1e-6 ? skyV / wv : 0.0;
        wv = saturate(wv);
        if (obj && debias && wv > 1e-6)
        {
            // a moving object: the volume's light with the contact pass's detail, as the probes take it (both levels)
            float3 Eo2 = 0.0;
            float so2 = 0.0;
            float ws2 = 0.0;
            [unroll]
            for (uint k2 = 0u; k2 < 2u; ++k2)
            {
                float wl = k2 == 0u ? 1.0 - t : t;
                if (wl <= 1e-4 || l0 + k2 >= g_pLevels)
                {
                    continue;
                }
                float4 c = k2 == 0u ? c0 : c1;
                float4 cm = k2 == 0u ? cm0 : cm1;
                float ratio = clamp(c.w / max(cm.w, 1e-3), 0.0, 2.0);
                Eo2 += wl * (Ev * ratio + max(c.rgb - cm.rgb, 0.0));
                so2 += wl * skyV * ratio;
                ws2 += wl;
            }
            Ev = ws2 > 1e-6 ? Eo2 / ws2 : Ev;
            skyV = ws2 > 1e-6 ? so2 / ws2 : skyV;
        }
    }
    float hold = conf + (1.0 - conf) * wv;
    if (hold <= 1e-4)
    {
        InterlockedAdd(g_stats[kStNoProbe], 1u);
        Rtgi3GameOut(i, sn, 0.0, 0.0, false);
        return;
    }
    float3 E = (conf * Ep + (1.0 - conf) * wv * Ev) / (hold * max(g_expo, 1e-12));
    E = all(E == E) && all(E < 6e4) ? max(E, 0.0) : 0.0;
    float3 Eo = Ep / max(g_expo, 1e-12);
    Eo = all(Eo == Eo) && all(Eo < 6e4) ? max(Eo, 0.0) : 0.0;
    g_final[i] = float4(E, hold);
    g_out0[i] = float4(Eo, conf);
    g_out1[i] = float4(lf, conf, (g_flags & 262144u) != 0u ? cnt0 : c0.w, found);
    float vis = (conf * skyP + (1.0 - conf) * wv * skyV) / hold;
    Rtgi3GameOut(i, sn, E, vis == vis ? vis : 0.0, hold > 0.05);
}
