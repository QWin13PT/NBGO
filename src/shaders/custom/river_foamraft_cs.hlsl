// Travelling foam (ADR-0037 amendment 33): the foam rafts of river_foamraft.hlsli, born at the foam sources, carried by the solved
// current, sorted into bins for the river's surface shader. Per river v3 frame, after the foam pass (its source map) and the swirl:
//   emit_main  (256 x 256 cells)  new rafts where river_foam_cs.hlsl makes foam (rocks, logs, legs in a current, plants), in
//              proportion to how much it makes (r18.y amount); the ring overwrites the oldest raft first
//   move_main  (RAFT_N rafts)     carried by the current (2nd order), spread a little by the turbulence, stopped by banks and rocks
//              (foam gathers along them), spun by the eddies and stretched by the shear; their bubbles pop over r18.z seconds
//   bin_main   (RAFT_N rafts)     every raft into the 10 cm bins it covers round the camera (bins cleared before), and its foam into
//              the 0.25 m far coverage map (cleared before)
// b2 Fox's scene (the camera), b8 cRiverSim (r0.x cell, r5.x frame, r5.y dt, r18: y amount, z fade time (s), w size).
// t2 geom (x depth, y kind), t6 flow (xy current incl. the swirl), t10 foam source (river_foam_cs u1), t11 rafts (bin_main only),
// t12 last frame's far coverage (emit_main: crowding).
// u0 rafts (emit, move), u1 ring head, u2 stats (born, alive, bin slots dropped, fullest bin), u3 bins, u4 far coverage.
#define RIVER_NO_TERRAIN
#define RIVER_NO_MAP
#include "river_common.hlsli"
#include "river_foamraft.hlsli"

Texture2D<float4> g_geomIn : register(t2);
Texture2D<float4> g_flowIn : register(t6);
Texture2D<float> g_foamSrc : register(t10);
StructuredBuffer<float4> g_raftsIn : register(t11);
Texture2D<uint> g_raftFarPrev : register(t12);
RWStructuredBuffer<float4> g_raftsRW : register(u0);
RWStructuredBuffer<uint> g_raftHead : register(u1);
RWStructuredBuffer<uint> g_raftStats : register(u2);
RWStructuredBuffer<uint> g_raftBinsRW : register(u3);
RWTexture2D<uint> g_raftFarRW : register(u4);

static const float kRaftRate = 10.0;  // rafts per second per unit of foam source in a cell (x r18.y)

float2 RaftCentre()
{
#ifdef MGSVCS_RAFT_CENTRE
    return MGSVCS_RAFT_CENTRE;        // the offline test's view
#else
    return FoxEye().xz;
#endif
}

float2 FlowCell(int2 c, int2 lo)
{
    return InWindow(c, lo) ? g_flowIn.Load(int3(TexelOf(c), 0)).xy : float2(0.0, 0.0);
}

// the current at world point p (bilinear between cell centres)
float2 FlowAt(float2 p, int2 lo)
{
    float2 g = p / r0.x - 0.5;
    int2 i0 = int2(floor(g));
    float2 f = g - float2(i0);
    float2 a = lerp(FlowCell(i0, lo), FlowCell(i0 + int2(1, 0), lo), f.x);
    float2 b = lerp(FlowCell(i0 + int2(0, 1), lo), FlowCell(i0 + int2(1, 1), lo), f.x);
    return lerp(a, b, f.y);
}

bool WaterAt(float2 p, int2 lo)
{
    int2 c = int2(floor(p / r0.x));
    return InWindow(c, lo) && g_geomIn.Load(int3(TexelOf(c), 0)).y == KIND_WATER;
}

[numthreads(8, 8, 1)]
void emit_main(uint3 id : SV_DispatchThreadID)
{
    int2 t = int2(id.xy);
    int2 lo = WinLo();
    int2 c = WorldCell(t, lo);
    if (g_geomIn.Load(int3(t, 0)).y != KIND_WATER)
    {
        return;
    }
    // crowding: where foam already covers the water (last frame's coverage), less new foam breaks away; it does not pile up for ever
    float2 cc = CellCentre(c);
    float cover = (float)g_raftFarPrev.Load(int3(uint2(int2(floor(cc / kRaftFarCell))) & (uint)(RAFT_FAR_N - 1), 0)) / kRaftFarScale;
    float nExp = g_foamSrc.Load(int3(t, 0)) * kRaftRate * r18.y * r5.y * saturate(1.3 - cover);
    if (!(nExp > 0.0))
    {
        return;
    }
    uint h = RaftHash2(c, uint(r5.x) * 2654435761u + 17u);
    uint n = min(uint(floor(nExp)) + (RaftRand(h) < frac(nExp) ? 1u : 0u), 4u);
    if (n == 0u)
    {
        return;
    }
    uint base;
    InterlockedAdd(g_raftHead[0], n, base);
    InterlockedAdd(g_raftStats[0], n);
    float2 v = g_flowIn.Load(int3(t, 0)).xy;
    float axis = dot(v, v) > 1e-4 ? atan2(v.y, v.x) : RaftRand(h ^ 0x51ed270bu) * 3.14159265;
    for (uint j = 0u; j < n; ++j)
    {
        uint s = RaftHash(h + j * 0x68e31da4u);
        uint ri = (base + j) & (RAFT_N - 1u);
        float2 pos = cc + (float2(RaftRand(s), RaftRand(s ^ 0x1b873593u)) - 0.5) * r0.x;
        float rs = RaftRand(s + 7u);
        float radius = max(r18.w, 0.1) * 0.035 * exp(rs * rs * 1.7918);   // 3.5-21 cm, most of them small
        float strength = lerp(0.55, 1.0, RaftRand(s + 13u));
        float theta = RaftRand(s + 17u) * 6.2831853;
        g_raftsRW[ri * 2u] = float4(pos, theta, 0.0);
        g_raftsRW[ri * 2u + 1u] = float4(strength, radius, 1.0, axis + (RaftRand(s + 19u) - 0.5) * 0.8);
    }
}

[numthreads(64, 1, 1)]
void move_main(uint3 id : SV_DispatchThreadID)
{
    uint ri = id.x;
    if (ri >= RAFT_N)
    {
        return;
    }
    float4 p0 = g_raftsRW[ri * 2u];
    float4 p1 = g_raftsRW[ri * 2u + 1u];
    if (!(p1.x > 0.0))
    {
        return;
    }
    float dt = r5.y;
    int2 lo = WinLo();
    float2 p = p0.xy;
    if (!InWindow(int2(floor(p / r0.x)), lo))
    {
        g_raftsRW[ri * 2u + 1u] = float4(0.0, p1.yzw);   // out of the river window: no current known there
        return;
    }
    if (dt > 0.0)
    {
        // carried by the current (midpoint rule: eddies keep their rafts instead of flinging them out)
        float2 v1 = FlowAt(p, lo);
        float2 v2 = FlowAt(p + v1 * (0.5 * dt), lo);
        float speed = length(v2);
        // spread a little by the turbulence (random walk; faster water mixes more): a plume widens behind a rock
        uint h = RaftHash(ri * 0x9e3779b9u ^ uint(r5.x) * 0x85ebca6bu);
        float r1 = max(RaftRand(h), 1e-6);
        float r2 = RaftRand(h ^ 0x632be5abu);
        float2 gauss = sqrt(-2.0 * log(r1)) * float2(cos(6.2831853 * r2), sin(6.2831853 * r2));
        float D = 0.0012 + 0.004 * speed;   // m^2 / s
        float2 np = p + v2 * dt + gauss * sqrt(2.0 * D * dt);
        // banks and rocks stop it: it slides along them or stays (foam gathers along the banks and against the rocks)
        if (!WaterAt(np, lo))
        {
            float2 nx = float2(np.x, p.y);
            float2 nz = float2(p.x, np.y);
            np = WaterAt(nx, lo) ? nx : (WaterAt(nz, lo) ? nz : p);
        }
        // spin and stretch from the current's gradient around the raft
        float e = r0.x;
        float2 vxp = FlowAt(np + float2(e, 0.0), lo), vxm = FlowAt(np - float2(e, 0.0), lo);
        float2 vzp = FlowAt(np + float2(0.0, e), lo), vzm = FlowAt(np - float2(0.0, e), lo);
        float dudx = (vxp.x - vxm.x) / (2.0 * e), dwdx = (vxp.y - vxm.y) / (2.0 * e);
        float dudz = (vzp.x - vzm.x) / (2.0 * e), dwdz = (vzp.y - vzm.y) / (2.0 * e);
        float curl = dwdx - dudz;                  // spin of the water (rad / s, from +x toward +z)
        float sxz = 0.5 * (dudz + dwdx);
        float strain = sqrt(0.25 * (dudx - dwdz) * (dudx - dwdz) + sxz * sxz);
        float sAxis = 0.5 * atan2(2.0 * sxz, dudx - dwdz);   // the direction the water pulls apart
        p0.z += 0.5 * curl * dt;                   // the bubbles turn with the water
        p1.w += 0.5 * curl * dt;
        float dA = sAxis - p1.w;
        dA -= 3.14159265 * round(dA / 3.14159265);
        p1.w += dA * saturate(strain * dt * 2.0);  // the patch lines up with the stretching ...
        p1.z = min(p1.z * exp(strain * dt * 0.3), 1.8);   // ... and is drawn out a little (area kept)
        p0.xy = np;
        p0.w += dt;
        // the bubbles pop: what is left of the foam fades over r18.z seconds
        p1.x *= exp(-dt / max(r18.z, 1.0));
        if (p1.x < 0.03)
        {
            p1.x = 0.0;
        }
        g_raftsRW[ri * 2u] = p0;
        g_raftsRW[ri * 2u + 1u] = p1;
    }
    if (p1.x > 0.0)
    {
        InterlockedAdd(g_raftStats[1], 1u);
    }
}

[numthreads(64, 1, 1)]
void bin_main(uint3 id : SV_DispatchThreadID)
{
    uint ri = id.x;
    int2 oc = int2(floor(RaftCentre() / kRaftBinCell)) - RAFT_BIN_N / 2;
    if (ri == 0u)
    {
        g_raftBinsRW[0] = asuint(oc.x);
        g_raftBinsRW[1] = asuint(oc.y);
    }
    if (ri >= RAFT_N)
    {
        return;
    }
    float4 p0 = g_raftsIn[ri * 2u];
    float4 p1 = g_raftsIn[ri * 2u + 1u];
    if (!(p1.x > 0.0))
    {
        return;
    }
    // far: the raft's foam (strength x area, about 60 % of its ellipse is foam) into the coverage map, bilinear
    {
        float cov = p1.x * 3.14159265 * p1.y * p1.y * 0.6 / (kRaftFarCell * kRaftFarCell);
        float2 gp = p0.xy / kRaftFarCell - 0.5;
        int2 i0 = int2(floor(gp));
        float2 f = gp - float2(i0);
        uint m = (uint)RAFT_FAR_N - 1u;
        [unroll]
        for (int k = 0; k < 4; ++k)
        {
            int2 o = int2(k & 1, k >> 1);
            float w = (o.x ? f.x : 1.0 - f.x) * (o.y ? f.y : 1.0 - f.y);
            uint add = uint(cov * w * kRaftFarScale + 0.5);
            if (add > 0u)
            {
                InterlockedAdd(g_raftFarRW[uint2(i0 + o) & m], add);
            }
        }
    }
    // near: every 10 cm bin the raft's outline can reach (its ellipse x the ragged edge)
    float sq = sqrt(max(p1.z, 1.0));
    float A = p1.y * sq * kRaftEdge;
    float B = p1.y / sq * kRaftEdge;
    float2 ax = float2(cos(p1.w), sin(p1.w));
    float2 ext = float2(sqrt(A * A * ax.x * ax.x + B * B * ax.y * ax.y), sqrt(A * A * ax.y * ax.y + B * B * ax.x * ax.x));
    int2 bmin = max(int2(floor((p0.xy - ext) / kRaftBinCell)) - oc, int2(0, 0));
    int2 bmax = min(int2(floor((p0.xy + ext) / kRaftBinCell)) - oc, int2(RAFT_BIN_N - 1, RAFT_BIN_N - 1));
    if (any(bmax < bmin))
    {
        return;
    }
    bmax = min(bmax, bmin + 15);
    const float halfDiag = 0.0708;   // half a bin's diagonal: a bin counts when any part of it may touch the outline
    for (int z = bmin.y; z <= bmax.y; ++z)
    {
        for (int x = bmin.x; x <= bmax.x; ++x)
        {
            float2 cc = (float2(x + oc.x, z + oc.y) + 0.5) * kRaftBinCell - p0.xy;
            float2 q = max(abs(float2(dot(cc, ax), dot(cc, float2(-ax.y, ax.x)))) - halfDiag, 0.0) / float2(A, B);
            if (dot(q, q) > 1.0)
            {
                continue;
            }
            uint bin = uint(z) * (uint)RAFT_BIN_N + uint(x);
            uint k;
            InterlockedAdd(g_raftBinsRW[RaftBinCountAt(bin)], 1u, k);
            if (k < (uint)RAFT_BIN_K)
            {
                g_raftBinsRW[RaftBinSlotAt(bin, k)] = ri;
            }
            else
            {
                InterlockedAdd(g_raftStats[2], 1u);
            }
            InterlockedMax(g_raftStats[3], k + 1u);
        }
    }
}
