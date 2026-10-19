#ifndef MGSVCS_RIVER_FOAMRAFT_HLSLI
#define MGSVCS_RIVER_FOAMRAFT_HLSLI

// Travelling foam (ADR-0037 amendment 33; human 2026-10-19: "do 1 first. but don't make just a white blob for foam, need something
// realistic"). The river's foam is born where it always was (water hitting a rock, a log, a leg in a current: river_foam_cs.hlsl)
// and the short churn there stays. What breaks off it is a cloud of foam RAFTS: small patches of bubbles (4-14 cm) that float on
// the surface and are carried, one by one, by the solved current with its eddies (river_foamraft_cs.hlsl). A grid would smear
// them into a white blur; carried one by one they keep sharp lines: they stretch into streaks in the shear behind a rock, gather
// along the eddy line and the banks, spin in the eddies, and age: their bubbles pop one by one, so an old raft is a lace with holes
// and finally a few bubbles, not a fading grey patch.
// Drawn per pixel by the river's own surface shader (river3_surface_ps.hlsl, RaftFoamAt below): every raft draws its bubbles in its
// own frame, so the bubbles travel and turn with it; lit by the river's sun, sky light and shadow, with a pinpoint highlight on each
// bubble in the sun. Near the camera (51 m window, 10 cm bins) every raft is drawn; further out a 0.25 m coverage map of the same
// rafts, drawn with the caller's lace that moves with the current.

#define RAFT_N 131072u          // rafts in the ring (the oldest is overwritten first)
#define RAFT_BIN_N 512          // near window: 512 x 512 bins of 10 cm round the camera (51.2 m)
#define RAFT_BIN_K 16           // rafts drawn per bin at most
#define RAFT_FAR_N 512          // far coverage map: 512 x 512 texels of 0.25 m, toroidal (128 m, the river window)
static const float kRaftBinCell = 0.1;
static const float kRaftFarCell = 0.25;
static const float kRaftFarScale = 1024.0;     // fixed point of the far coverage (InterlockedAdd)
static const float kRaftEdge = 1.75;           // the ragged outline reaches this far (in units of the raft's ellipse)

// Raft record: two float4 per raft. [2i] = x, z (world, m), theta (pattern rotation), age (s);
// [2i + 1] = strength (0 = dead), radius (m), stretch (along / across = stretch, area kept), axis (direction of the stretch).
// Bins buffer (uint): [0], [1] = the near window's first bin (world bin index, int); then RAFT_BIN_N^2 counts; then RAFT_BIN_K raft
// indices per bin.
uint RaftBinCountAt(uint bin)
{
    return 2u + bin;
}

uint RaftBinSlotAt(uint bin, uint k)
{
    return 2u + (uint)(RAFT_BIN_N * RAFT_BIN_N) + bin * (uint)RAFT_BIN_K + k;
}

uint RaftHash(uint x)
{
    // PCG
    uint s = x * 747796405u + 2891336453u;
    uint w = ((s >> ((s >> 28u) + 4u)) ^ s) * 277803737u;
    return (w >> 22u) ^ w;
}

float RaftRand(uint x)
{
    return float(RaftHash(x) & 0xffffffu) / 16777216.0;
}

uint RaftHash2(int2 c, uint seed)
{
    return RaftHash(uint(c.x) * 73856093u ^ uint(c.y) * 19349663u ^ seed * 83492791u);
}

// smooth value noise, 0..1
float RaftNoise(float2 p, uint seed)
{
    int2 i = int2(floor(p));
    float2 f = p - float2(i);
    float2 s = f * f * (3.0 - 2.0 * f);
    float a = RaftRand(RaftHash2(i, seed));
    float b = RaftRand(RaftHash2(i + int2(1, 0), seed));
    float c = RaftRand(RaftHash2(i + int2(0, 1), seed));
    float d = RaftRand(RaftHash2(i + int2(1, 1), seed));
    return lerp(lerp(a, b, s.x), lerp(c, d, s.x), s.y);
}

// the seed of a raft: its slot and its birth (radius and axis are random at birth)
uint RaftSeed(uint ri, float4 p1)
{
    return RaftHash(ri ^ asuint(p1.y) ^ (asuint(p1.w) * 7u));
}

#ifdef RAFT_SHADING
StructuredBuffer<float4> g_rafts : register(t23);
StructuredBuffer<uint> g_raftBins : register(t24);
Texture2D<uint> g_raftFar : register(t25);

struct RaftFoam
{
    float a;          // foam cover 0..1 (over the water)
    float3 albedo;    // its colour (fresh white, older a little beige / silty)
    float3 n;         // world normal of the bubbles (y up)
    float spark;      // pinpoint sun highlight on the bubbles (x the sun)
};

// Nearest two cells of a Voronoi pattern at g (cell units): F1, F2 (distances), v1 (offset from the nearest centre), c1 (its cell)
void RaftVoronoi(float2 g, uint seed, out float F1, out float F2, out float2 v1, out int2 c1)
{
    int2 gi = int2(floor(g));
    float2 gf = g - float2(gi);
    F1 = 8.0;
    F2 = 8.0;
    v1 = 0.0;
    c1 = gi;
    [loop]
    for (uint k = 0u; k < 9u; ++k)
    {
        int2 o = int2(int(k % 3u) - 1, int(k / 3u) - 1);
        uint h = RaftHash2(gi + o, seed);
        float2 fp = float2(o) + float2(RaftRand(h), RaftRand(h ^ 0x9e3779b9u)) * 0.8 + 0.1;
        float2 dv = gf - fp;
        float dd = dot(dv, dv);
        if (dd < F1)
        {
            F2 = F1;
            F1 = dd;
            v1 = dv;
            c1 = gi + o;
        }
        else if (dd < F2)
        {
            F2 = dd;
        }
    }
    F1 = sqrt(F1);
    F2 = sqrt(F2);
}

// One raft at offset d (m) from its centre. fw: pixel footprint (m); H: half vector of the sun and the eye.
// How river foam looks from above: a lace. The foam gathers in the walls between holes a few cm wide (a web); fresh, dense foam
// leaves only small holes, old foam a thin web, then loose threads. The web is a mat of tiny bubbles (white, nearly opaque); a few
// big bubbles (1.5-3 cm) sit on it and at its edges: clear domes with a bright rim and a pinpoint of sun. Each scale fades to its
// mean once it is smaller than ~2 pixels.
void RaftEval(float2 d, float4 p0, float4 p1, uint seed, float fw, float3 H, float life, inout float T, inout float3 albAcc,
              inout float3 nAcc, inout float spark)
{
    float strength = p1.x;
    float radius = p1.y;
    float sq = sqrt(max(p1.z, 1.0));
    float2 ax = float2(cos(p1.w), sin(p1.w));
    float2 q = float2(dot(d, ax), dot(d, float2(-ax.y, ax.x))) / (radius * float2(sq, 1.0 / sq));
    float e2 = dot(q, q);
    if (e2 > kRaftEdge * kRaftEdge)
    {
        return;
    }
    // the pattern's own frame: it turns with the eddies (theta) and travels with the raft
    float2 tr = float2(cos(p0.z), sin(p0.z));
    float2 u = float2(dot(d, tr), dot(d, float2(-tr.y, tr.x)));
    // a ragged, lobed outline that frays into islands and flecks at its edge
    float n1 = RaftNoise(u / (radius * 0.9), seed);
    float n2 = RaftNoise(u / (radius * 0.35), seed * 3u + 1u);
    float n3 = RaftNoise(u / (radius * 0.13), seed * 5u + 2u);
    float edge = sqrt(e2) + 0.9 * (n1 - 0.5) + 0.4 * (n2 - 0.5) + 0.2 * (n3 - 0.5);
    float shape = saturate((1.0 - edge) / 0.3);
    if (shape <= 0.0)
    {
        return;
    }
    // how much foam is left here (0..1): dense and thin parts within one raft
    float dens = saturate(strength * shape * lerp(0.55, 1.3, RaftNoise(u / (radius * 0.5), seed * 7u + 3u)));
    float fwm = max(fw, 1e-5);

    // the web: holes of a few cm; the foam fills the cell up to W from its walls (W grows with the foam left, varies per hole)
    float cellW = 0.035 * lerp(0.8, 1.35, RaftRand(seed + 5u));
    float F1m, F2m;
    float2 vm;
    int2 cm;
    RaftVoronoi(u / cellW, seed ^ 0x27d4eb2fu, F1m, F2m, vm, cm);
    float W = lerp(0.05, 0.75, pow(max(dens, 0.0), 0.8)) * lerp(0.65, 1.35, RaftRand(RaftHash2(cm, seed ^ 0x165667b1u)));
    float soft = 0.05;
    float webD = 1.0 - smoothstep(W - soft, W + soft, F2m - F1m);
    float wWeb = saturate(cellW / (3.0 * fwm) - 0.3);
    float web = lerp(saturate(W * 1.6), webD, wWeb);
    // and larger holes (8-12 cm) where the foam has thinned: dense foam has none
    float cellB = 0.1 * lerp(0.8, 1.25, RaftRand(seed + 31u));
    float F1h, F2h;
    float2 vh;
    int2 ch;
    RaftVoronoi(u / cellB, seed ^ 0x7feb352du, F1h, F2h, vh, ch);
    float W2 = lerp(0.12, 1.1, dens) * lerp(0.7, 1.3, RaftRand(RaftHash2(ch, seed ^ 0x846ca68bu)));
    float holeD = 1.0 - smoothstep(W2 - 0.06, W2 + 0.06, F2h - F1h);
    web *= lerp(saturate(W2 * 1.4), holeD, saturate(cellB / (3.0 * fwm) - 0.3));

    // the mat of tiny bubbles (6 mm): brighter walls, slightly less in the bubbles
    float F1f, F2f;
    float2 vf;
    int2 cf;
    RaftVoronoi(u / 0.006, seed ^ 0x85ebca77u, F1f, F2f, vf, cf);
    float wFine = saturate(0.006 / (2.5 * fwm) - 0.4);
    float wallF = 1.0 - smoothstep(0.03, 0.2, F2f - F1f);
    float mat = lerp(0.88, 0.8 + 0.2 * wallF, wFine);
    float a = web * mat * lerp(0.72, 0.97, dens);
    float2 lean = vf * (0.5 * (1.0 - wallF) * wFine * web);

    // big bubbles (1.5-3 cm) sitting on the foam and at its edges: a clear dome with a bright rim
    float bubB = 0.022 * lerp(0.7, 1.35, RaftRand(seed + 23u));
    float F1b, F2b;
    float2 vb;
    int2 cb;
    RaftVoronoi(u / bubB, seed ^ 0xc2b2ae35u, F1b, F2b, vb, cb);
    float hb = RaftRand(RaftHash2(cb, seed ^ 0x9e3779b9u));
    float wBig = saturate(bubB / (2.5 * fwm) - 0.4);
    float spk = 0.0;
    if (hb < 0.06 + 0.22 * dens && wBig > 0.0)
    {
        float rb = lerp(0.22, 0.4, RaftRand(RaftHash2(cb, seed + 41u)));   // bubble radius (cell units)
        float inside = 1.0 - smoothstep(rb - 0.03, rb + 0.01, F1b);
        float rr = (F1b - rb) / 0.035;
        float rim = exp(-rr * rr);
        float aB = max(0.1, rim * 0.95) * inside + rim * (1.0 - inside) * 0.9;
        a = lerp(a, max(a * (1.0 - inside), aB), wBig * saturate(inside + rim));
        float2 lb = vb / rb * inside;   // the dome leans out from its centre
        lean = lerp(lean, lb * 1.4, wBig * inside);
        spk = inside * wBig;
    }
    a = saturate(a);
    float2 leanW = float2(lean.x * tr.x - lean.y * tr.y, lean.x * tr.y + lean.y * tr.x);
    float3 nb = normalize(float3(leanW.x, 1.0, leanW.y));
    float ageF = saturate(p0.w / max(life * 1.5, 1.0));
    float3 alb = lerp(float3(0.93, 0.93, 0.92), float3(0.83, 0.80, 0.72), ageF);
    float sp = spk * pow(saturate(dot(nb, H)), 300.0) * 4.0 + wFine * web * (1.0 - wallF) * pow(saturate(dot(nb, H)), 1200.0) * 0.6;
    T *= 1.0 - a;
    albAcc += alb * a;
    nAcc += nb * a;
    spark = max(spark, sp);
}

// The travelling foam at world point xz on the water. eyeXZ: the camera; life: the rafts' fade time (r18.z, s); farLace: a lace
// pattern 0..1 for the far map (river_lace.hlsli OvFlowLace in the surface shader: it moves with the current).
RaftFoam RaftFoamAt(float2 xz, float fw, float2 eyeXZ, float3 H, float life, float farLace)
{
    RaftFoam o;
    float T = 1.0;
    float3 albAcc = 0.0;
    float3 nAcc = 0.0;
    float spark = 0.0;
    int2 oc = int2(asint(g_raftBins[0]), asint(g_raftBins[1]));
    int2 bc = int2(floor(xz / kRaftBinCell)) - oc;
    float halfW = 0.5 * RAFT_BIN_N * kRaftBinCell;
    float2 centre = (float2(oc) + 0.5 * RAFT_BIN_N) * kRaftBinCell;
    float dNear = max(abs(xz.x - centre.x), abs(xz.y - centre.y));
    float wNear = 1.0 - smoothstep(0.72 * halfW, 0.95 * halfW, dNear);
    if (wNear > 0.0 && all(bc >= 0) && all(bc < RAFT_BIN_N))
    {
        uint bin = uint(bc.y) * (uint)RAFT_BIN_N + uint(bc.x);
        uint cnt = min(g_raftBins[RaftBinCountAt(bin)], (uint)RAFT_BIN_K);
        for (uint k = 0; k < cnt; ++k)
        {
            uint ri = g_raftBins[RaftBinSlotAt(bin, k)];
            float4 p0 = g_rafts[ri * 2u];
            float4 p1 = g_rafts[ri * 2u + 1u];
            RaftEval(xz - p0.xy, p0, p1, RaftSeed(ri, p1), fw, H, life, T, albAcc, nAcc, spark);
        }
    }
    float aNear = 1.0 - T;
    // further out: the same rafts as a coverage map (strength x area per texel), drawn as a soft lace
    float aFar = 0.0;
    float2 dEye = abs(xz - eyeXZ);
    if (wNear < 1.0 && max(dEye.x, dEye.y) < 62.0)
    {
        float2 gp = xz / kRaftFarCell - 0.5;
        int2 i0 = int2(floor(gp));
        float2 f = gp - float2(i0);
        uint m = (uint)RAFT_FAR_N - 1u;
        float c00 = (float)g_raftFar.Load(int3(uint2(i0) & m, 0));
        float c10 = (float)g_raftFar.Load(int3(uint2(i0 + int2(1, 0)) & m, 0));
        float c01 = (float)g_raftFar.Load(int3(uint2(i0 + int2(0, 1)) & m, 0));
        float c11 = (float)g_raftFar.Load(int3(uint2(i0 + int2(1, 1)) & m, 0));
        float C = lerp(lerp(c00, c10, f.x), lerp(c01, c11, f.x), f.y) / kRaftFarScale;
        // the caller's lace (moves with the current): the coverage decides how much of the lace is foam, so thin lines stay thin
        float cov = 1.0 - exp(-C * 1.6);
        aFar = saturate((farLace - (1.0 - cov)) * 2.5) * 0.85 * saturate(cov * 4.0);
    }
    o.a = lerp(aFar, aNear, wNear);
    o.albedo = aNear > 1e-4 ? albAcc / max(aNear, 1e-4) : float3(0.88, 0.87, 0.84);
    o.albedo = lerp(float3(0.88, 0.87, 0.84), o.albedo, wNear);
    o.n = aNear > 1e-4 ? normalize(lerp(float3(0.0, 1.0, 0.0), nAcc / max(aNear, 1e-4), wNear)) : float3(0.0, 1.0, 0.0);
    o.spark = spark * wNear;
    return o;
}
#endif

#endif
