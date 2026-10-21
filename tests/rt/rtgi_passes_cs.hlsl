// RTGI v2 offline passes (tests/rt/rtgi_v2.cpp; one entry point per pass, dxc cs_6_5). Output of every estimator: ambient
// irradiance per traced pixel (sky + bounce, Fox's light-buffer units), g_out = (E, 1), sky pixels (0, 0).
//
// Baseline = the RTGI v1 gather as the game runs it (rt_vis_cs.hlsl + rt_denoise_cs.hlsl): g_rays cosine rays per traced pixel
// around the shading normal (mirrored above the geometric normal), the game's sample pattern, then an edge-aware a-trous pass
// per call (5 x 5 B3 spline spread by g_step; plane + facing weights as rt_denoise_cs.hlsl).
// G2 = screen probes (src/shaders/custom/rtgi_probe.hlsli): ProbePlace (one probe per g_tile x g_tile tile), ProbeCover
// (adaptive probes for sub-tiles the base probes do not cover), ProbeTrace (64 rays per probe), ProbeFilter (neighbour probes
// on the same surface share), ProbeInterp (each pixel from the probes on its surface around it; a few direct rays where none).
// G3 = contact rays (ContactTrace + ContactFilter: short rays per pixel, the light within the contact radius and the share that
// gets past it) and the probes' direction term, combined in ProbeInterp (g_mode bits). Probe record: see the G2 section.
// Probe passes: g_step = the facing exponent of the probe weights (rtgi_probe.hlsli); ProbeTrace g_count = rays per stratum of
// the adaptive probes (0 = as the base probes, g_rays).
// Scratch (uint): [0] adaptive probe count, [1 + s] sub-tile s -> its adaptive probe + 1 (0 none), [1 + nSub] fallback pixels.

#include "rtgi_common.hlsli"
#include "../../src/shaders/custom/rtgi_probe.hlsli"

uint TilesX()
{
    return (W() + g_tile - 1) / g_tile;
}
uint TilesY()
{
    return (H() + g_tile - 1) / g_tile;
}
uint SubSize()
{
    return max(g_tile / 2, 1u);
}
uint SubX()
{
    return (W() + SubSize() - 1) / SubSize();
}
uint SubY()
{
    return (H() + SubSize() - 1) / SubSize();
}
uint NBase()
{
    return TilesX() * TilesY();
}

// ---------------------------------------------------------------- baseline: per-pixel rays ------------------------------------
[numthreads(8, 8, 1)]
void PpTrace(uint3 id : SV_DispatchThreadID)
{
    if (id.x >= W() || id.y >= H())
    {
        return;
    }
    uint i = id.y * W() + id.x;
    float4 P = g_pos[i];
    if (P.w <= 0.0)
    {
        g_out[i] = 0.0;
        return;
    }
    float3 n = normalize(g_nrm[i].xyz);
    float3 gn = normalize(g_gnrm[i].xyz);
    float3 o = Origin(P.xyz, gn, P.w);
    uint seed = HashU(i * 9781u + g_seed * 6271u);
    float3 sum = 0.0;
    for (uint k = 0; k < g_rays; ++k)
    {
        float3 d = CosDir(n, Sample2(id.xy, k));
        if (dot(d, gn) < 0.0)
        {
            d = reflect(d, gn);
        }
        sum += RayLight(o, d, seed);
    }
    g_out[i] = float4(sum / max(g_rays, 1u), 1.0);
}

// diagnostic: where the baseline's rays land, per pixel: x = share on a surface the frame sees, y = off screen, z = sky,
// w = luminance share of the light brought by off-screen hits
[numthreads(8, 8, 1)]
void PpWhere(uint3 id : SV_DispatchThreadID)
{
    if (id.x >= W() || id.y >= H())
    {
        return;
    }
    uint i = id.y * W() + id.x;
    float4 P = g_pos[i];
    if (P.w <= 0.0)
    {
        g_out[i] = 0.0;
        return;
    }
    float3 n = normalize(g_nrm[i].xyz);
    float3 gn = normalize(g_gnrm[i].xyz);
    float3 o = Origin(P.xyz, gn, P.w);
    uint seed = HashU(i * 9781u + g_seed * 6271u);
    float3 c = 0.0;
    float Loff = 0.0;
    float Lall = 0.0;
    for (uint k = 0; k < g_rays; ++k)
    {
        float3 d = CosDir(n, Sample2(id.xy, k));
        if (dot(d, gn) < 0.0)
        {
            d = reflect(d, gn);
        }
        float t;
        uint prim;
        bool hit = Closest(o, d, 1e5, t, prim);
        bool seen = hit && SeenAt(o + d * t) >= 0;
        c += hit ? (seen ? float3(1, 0, 0) : float3(0, 1, 0)) : float3(0, 0, 1);
        float l = dot(RayLight(o, d, seed), float3(0.2126, 0.7152, 0.0722));
        Lall += l;
        Loff += (hit && !seen) ? l : 0.0;
    }
    g_out[i] = float4(c / max(g_rays, 1u), Loff / max(Lall, 1e-6));
}

[numthreads(8, 8, 1)]
void Atrous(uint3 id : SV_DispatchThreadID)
{
    if (id.x >= W() || id.y >= H())
    {
        return;
    }
    uint i = id.y * W() + id.x;
    float4 P = g_pos[i];
    if (P.w <= 0.0)
    {
        g_out[i] = g_in[i];
        return;
    }
    float3 gn = normalize(g_gnrm[i].xyz);
    float planeTol = 0.02 + 0.004 * P.w * g_step;
    const float k[5] = { 1.0 / 16.0, 1.0 / 4.0, 3.0 / 8.0, 1.0 / 4.0, 1.0 / 16.0 };
    float3 sum = 0.0;
    float wsum = 0.0;
    [unroll]
    for (int dy = -2; dy <= 2; ++dy)
    {
        [unroll]
        for (int dx = -2; dx <= 2; ++dx)
        {
            int2 q = int2(id.xy) + int2(dx, dy) * (int)g_step;
            if (any(q < 0) || q.x >= (int)W() || q.y >= (int)H())
            {
                continue;
            }
            uint j = q.y * W() + q.x;
            float4 Pq = g_pos[j];
            if (Pq.w <= 0.0)
            {
                continue;
            }
            float3 gnq = normalize(g_gnrm[j].xyz);
            float w = k[dx + 2] * k[dy + 2] * exp(-abs(dot(Pq.xyz - P.xyz, gn)) / planeTol) * pow(saturate(dot(gnq, gn)), 8.0);
            sum += w * g_in[j].rgb;
            wsum += w;
        }
    }
    g_out[i] = float4(wsum > 1e-6 ? sum / wsum : g_in[i].rgb, 1.0);
}

// ---------------------------------------------------------------- G2: screen probes (+ G3) ------------------------------------
// Probe record (kRec = 8 float4): [0] position, index of its pixel (-1 none); [1] shading normal, distance; [2] irradiance (all
// rays), rays; [3] geometric normal, w = near visibility V_p (share of its rays that reach beyond the contact radius, G3);
// [4..6] G3 direction term of the far light, per channel (E_far(n) ~ n . D, rtgi_probe.hlsli); [7] far irradiance (rays that
// reach beyond the contact radius), w unused.
static const uint kRec = 8u;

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
    g_probe[p * kRec] = float4(P.xyz, (float)j);
    g_probe[p * kRec + 1] = float4(normalize(g_nrm[j].xyz), P.w);
    g_probe[p * kRec + 3] = float4(normalize(g_gnrm[j].xyz), 1.0);
}

[numthreads(8, 8, 1)]
void ProbePlace(uint3 id : SV_DispatchThreadID)
{
    if (id.x >= TilesX() || id.y >= TilesY())
    {
        return;
    }
    uint p = id.y * TilesX() + id.x;
    // g_mode 1: the probe's place within its tile jitters per frame (only useful with history, which we do not keep: it adds
    // flicker), 0: the valid pixel nearest the tile centre
    uint seed = HashU(p * 7919u + g_seed * 104729u);
    float2 jit = g_mode != 0u ? (float2(Rand(seed), Rand(seed)) - 0.5) * (g_tile * 0.5) : 0.0;
    float2 c = float2(id.xy) * g_tile + g_tile * 0.5 - 0.5 + jit;
    int best = -1;
    float bd = 1e9;
    for (uint y = 0; y < g_tile; ++y)
    {
        for (uint x = 0; x < g_tile; ++x)
        {
            uint2 q = id.xy * g_tile + uint2(x, y);
            if (q.x >= W() || q.y >= H())
            {
                continue;
            }
            uint j = q.y * W() + q.x;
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

// the G3-aware sums a pixel takes from its probes (weights rtgi_probe.hlsli)
struct ProbeSum
{
    float3 E;
    float3 Efar;
    float3 EfarN;   // the far light turned to the pixel's shading normal by each probe's direction term (G3)
    float V;
    float w;
};

void AddProbe(inout ProbeSum s, uint p, float w, float3 sn)
{
    float3 Efar = g_probeIn[p * kRec + 7].rgb;
    s.E += w * g_probeIn[p * kRec + 2].rgb;
    s.Efar += w * Efar;
    s.EfarN += w * RtgiFarAtNormal(Efar, g_probeIn[p * kRec + 4].xyz, g_probeIn[p * kRec + 5].xyz,
        g_probeIn[p * kRec + 6].xyz, g_probeIn[p * kRec + 1].xyz, sn);
    s.V += w * g_probeIn[p * kRec + 3].w;
    s.w += w;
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
    uint jp = (uint)r0.w;
    float2 dd = float2(jp % W(), jp / W()) - float2(q);
    return RtgiProbeWeight(P, gn, sn, dist, r0.xyz, r3.xyz, r1.xyz, dot(dd, dd), sigma, (float)g_step);
}

// base-probe weight sum (and, from t8, the weighted probe terms) for the pixel at q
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
                AddProbe(s, p, w, sn);
            }
            wsum += w;
        }
    }
    return wsum;
}

ProbeSum ZeroSum()
{
    ProbeSum s;
    s.E = 0.0;
    s.Efar = 0.0;
    s.EfarN = 0.0;
    s.V = 0.0;
    s.w = 0.0;
    return s;
}

[numthreads(8, 8, 1)]
void ProbeCover(uint3 id : SV_DispatchThreadID)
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
            if (q.x >= W() || q.y >= H())
            {
                continue;
            }
            uint j = q.y * W() + q.x;
            float4 P = g_pos[j];
            if (P.w <= 0.0)
            {
                continue;
            }
            ProbeSum dummy = ZeroSum();
            float wsum = BaseCover(q, P.xyz, normalize(g_gnrm[j].xyz), normalize(g_nrm[j].xyz), P.w, false, dummy);
            if (wsum >= kRtgiCoverMin)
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
    if (best < 0 || g_mode == 0u)   // g_mode 0: no adaptive probes
    {
        g_scratch[1 + s] = 0u;
        return;
    }
    uint k;
    InterlockedAdd(g_scratch[0], 1u, k);
    uint p = NBase() + k;
    WriteProbe(p, best);
    g_scratch[1 + s] = p + 1u;
}

// per thread: [0] all rays rgb + far count, [1] far rgb, [2..4] direction term r, g, b
groupshared float4 gs_A[64];
groupshared float4 gs_B[64];
groupshared float3 gs_Dr[64];
groupshared float3 gs_Dg[64];
groupshared float3 gs_Db[64];

[numthreads(64, 1, 1)]
void ProbeTrace(uint3 gid : SV_GroupID, uint gi : SV_GroupIndex)
{
    uint p = gid.y * 256u + gid.x;   // dispatched as 256 x n groups (a dimension holds at most 65535)
    if (p >= NBase() + g_scratch[0])
    {
        return;
    }
    float4 r0 = g_probe[p * kRec];
    if (r0.w < 0.0)
    {
        return;   // whole group: same probe
    }
    float4 r1 = g_probe[p * kRec + 1];
    float3 pgn = g_probe[p * kRec + 3].xyz;
    float rc = RtgiContactRadius(r1.w, PxAngle(), g_tile * 2.0, g_g3.x);
    uint seedP = HashU(p * 2654435761u + g_seed * 97u);
    float2 jit = float2(Rand(seedP), Rand(seedP));
    uint seed = HashU(seedP + gi * 7919u + 1u);
    const uint rays = p >= NBase() && g_count > 0u ? g_count : g_rays;   // rays per stratum (1 = 64 per probe); adaptive: g_count
    float4 A = 0.0;
    float3 B = 0.0;
    float3 Dr = 0.0;
    float3 Dg = 0.0;
    float3 Db = 0.0;
    for (uint k = 0; k < rays; ++k)
    {
        float2 u = k == 0 ? RtgiProbeU(gi, jit) : RtgiProbeU(gi, float2(Rand(seed), Rand(seed)));
        float3 dk = RtgiProbeDir(r1.xyz, pgn, CosDir(r1.xyz, u));
        float t;
        float3 L = RayLightT(Origin(r0.xyz, pgn, r1.w), dk, 1e5, seed, t);
        A.rgb += L;
        if (t > rc)
        {
            A.w += 1.0;
            B += L;
            float c = dot(dk, r1.xyz);
            if (c > 0.0)   // rays mirrored below the shading normal stay out of the direction term
            {
                float3 wd = dk / max(c, 0.1);   // E_far(n) ~ mean(L (n . d) / cos): rtgi_probe.hlsli
                Dr += L.r * wd;
                Dg += L.g * wd;
                Db += L.b * wd;
            }
        }
    }
    float inv = 1.0 / max(rays, 1u);
    gs_A[gi] = A * inv;
    gs_B[gi] = float4(B * inv, 0.0);
    gs_Dr[gi] = Dr * inv;
    gs_Dg[gi] = Dg * inv;
    gs_Db[gi] = Db * inv;
    GroupMemoryBarrierWithGroupSync();
    [unroll]
    for (uint s = 32; s > 0; s >>= 1)
    {
        if (gi < s)
        {
            gs_A[gi] += gs_A[gi + s];
            gs_B[gi] += gs_B[gi + s];
            gs_Dr[gi] += gs_Dr[gi + s];
            gs_Dg[gi] += gs_Dg[gi + s];
            gs_Db[gi] += gs_Db[gi + s];
        }
        GroupMemoryBarrierWithGroupSync();
    }
    if (gi == 0)
    {
        g_probe[p * kRec + 2] = float4(gs_A[0].rgb / 64.0, 64.0 * max(rays, 1u));
        g_probe[p * kRec + 3] = float4(pgn, gs_A[0].w / 64.0);
        g_probe[p * kRec + 4] = float4(gs_Dr[0] / 64.0, 0.0);
        g_probe[p * kRec + 5] = float4(gs_Dg[0] / 64.0, 0.0);
        g_probe[p * kRec + 6] = float4(gs_Db[0] / 64.0, 0.0);
        g_probe[p * kRec + 7] = float4(gs_B[0].rgb / 64.0, 0.0);
    }
}

// neighbour base probes on the same surface share every term (g_flags = radius in tiles, 0 = off); in t8, out u1
[numthreads(64, 1, 1)]
void ProbeFilter(uint3 id : SV_DispatchThreadID)
{
    uint p = id.x;
    uint n = NBase() + g_scratch[0];
    if (p >= n)
    {
        return;
    }
    float4 r0 = g_probeIn[p * kRec];
    float4 r1 = g_probeIn[p * kRec + 1];
    float4 r3 = g_probeIn[p * kRec + 3];
    [unroll]
    for (uint k = 0; k < kRec; ++k)
    {
        g_probe[p * kRec + k] = g_probeIn[p * kRec + k];
    }
    if (r0.w < 0.0 || p >= NBase() || g_flags == 0u)
    {
        return;
    }
    int2 t = int2(p % TilesX(), p / TilesX());
    int rad = (int)g_flags;
    float4 acc[6] = { (float4)0.0, (float4)0.0, (float4)0.0, (float4)0.0, (float4)0.0, (float4)0.0 };   // records 2..7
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
            float w = (dx == 0 && dy == 0) ? 1.0 :
                RtgiProbeShare(r0.xyz, r3.xyz, r1.xyz, r1.w, q0.xyz, q3.xyz, q1.xyz, (float)g_step);
            [unroll]
            for (uint k = 0; k < 6; ++k)
            {
                acc[k] += w * g_probeIn[q * kRec + 2 + k];
            }
            wsum += w;
        }
    }
    float iw = 1.0 / max(wsum, 1e-6);
    g_probe[p * kRec + 2] = float4(acc[0].rgb * iw, g_probeIn[p * kRec + 2].w);
    g_probe[p * kRec + 3] = float4(r3.xyz, acc[1].w * iw);
    [unroll]
    for (uint k2 = 2; k2 < 6; ++k2)
    {
        g_probe[p * kRec + 2 + k2] = acc[k2] * iw;
    }
}

// G3 contact rays: g_g3.y short rays per pixel around its shading normal, out to the contact radius; the light of what they hit
// there (our light, RayLightT) and the share that gets past it. Out: (near irradiance, near visibility).
[numthreads(8, 8, 1)]
void ContactTrace(uint3 id : SV_DispatchThreadID)
{
    if (id.x >= W() || id.y >= H())
    {
        return;
    }
    uint i = id.y * W() + id.x;
    float4 P = g_pos[i];
    if (P.w <= 0.0)
    {
        g_out[i] = float4(0.0, 0.0, 0.0, 1.0);
        return;
    }
    float3 sn = normalize(g_nrm[i].xyz);
    float3 gn = normalize(g_gnrm[i].xyz);
    float rc = RtgiContactRadius(P.w, PxAngle(), g_tile * 2.0, g_g3.x);
    float3 o = Origin(P.xyz, gn, P.w);
    uint seed = HashU(i * 7919u + g_seed * 31337u + 5u);
    uint n = max((uint)g_g3.y, 1u);
    float3 Enear = 0.0;
    float V = 0.0;
    for (uint k = 0; k < n; ++k)
    {
        float3 d = RtgiProbeDir(sn, gn, CosDir(sn, Sample2(id.xy, k + 40u)));
        float t;
        float3 L = RayLightT(o, d, rc, seed, t);
        if (t > rc)
        {
            V += 1.0;
        }
        else
        {
            Enear += L;
        }
    }
    g_out[i] = float4(Enear / n, V / n);
}

// the contact result smoothed over its own surface (a-trous weights, step g_step; rgb and w)
[numthreads(8, 8, 1)]
void ContactFilter(uint3 id : SV_DispatchThreadID)
{
    if (id.x >= W() || id.y >= H())
    {
        return;
    }
    uint i = id.y * W() + id.x;
    float4 P = g_pos[i];
    if (P.w <= 0.0)
    {
        g_out[i] = g_in[i];
        return;
    }
    float3 gn = normalize(g_gnrm[i].xyz);
    float planeTol = 0.02 + 0.004 * P.w * g_step;
    const float k[5] = { 1.0 / 16.0, 1.0 / 4.0, 3.0 / 8.0, 1.0 / 4.0, 1.0 / 16.0 };
    float4 sum = 0.0;
    float wsum = 0.0;
    [unroll]
    for (int dy = -2; dy <= 2; ++dy)
    {
        [unroll]
        for (int dx = -2; dx <= 2; ++dx)
        {
            int2 q = int2(id.xy) + int2(dx, dy) * (int)g_step;
            if (any(q < 0) || q.x >= (int)W() || q.y >= (int)H())
            {
                continue;
            }
            uint j = q.y * W() + q.x;
            float4 Pq = g_pos[j];
            if (Pq.w <= 0.0)
            {
                continue;
            }
            float3 gnq = normalize(g_gnrm[j].xyz);
            float w = k[dx + 2] * k[dy + 2] * exp(-abs(dot(Pq.xyz - P.xyz, gn)) / planeTol) * pow(saturate(dot(gnq, gn)), 8.0);
            sum += w * g_in[j];
            wsum += w;
        }
    }
    g_out[i] = wsum > 1e-6 ? sum / wsum : g_in[i];
}

// each pixel from the probes on its surface around it (base 3 x 3 tiles + adaptive 3 x 3 sub-tiles); probes in t8.
// g_mode (G3) bit 0: the far light through the probes' direction term at the pixel's own shading normal; bit 1: the contact
// result (t7: near irradiance, near visibility): far light x (pixel's near visibility / probes') + the pixel's own near light.
// Neither: the probes' irradiance as in G2.
[numthreads(8, 8, 1)]
void ProbeInterp(uint3 id : SV_DispatchThreadID)
{
    if (id.x >= W() || id.y >= H())
    {
        return;
    }
    uint i = id.y * W() + id.x;
    float4 P = g_pos[i];
    if (P.w <= 0.0)
    {
        g_out[i] = 0.0;
        return;
    }
    float3 gn = normalize(g_gnrm[i].xyz);
    float3 sn = normalize(g_nrm[i].xyz);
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
                AddProbe(s, pa, w, sn);
            }
        }
    }
    if (s.w > 1e-4)
    {
        float iw = 1.0 / s.w;
        float3 E = s.E * iw;
        if (g_mode != 0u)
        {
            float3 Efar = ((g_mode & 1u) != 0u ? s.EfarN : s.Efar) * iw;
            float3 Enear = (s.E - s.Efar) * iw;   // the probes' own near light (no contact rays)
            float vr = 1.0;
            if ((g_mode & 2u) != 0u)
            {
                float4 c = g_in[i];
                Enear = c.rgb;
                vr = RtgiContactRatio(c.w, s.V * iw);
            }
            E = Efar * vr + Enear;
        }
        g_out[i] = float4(E, 1.0);
        return;
    }
    // no probe on this surface around: a few rays of its own
    uint dummy;
    InterlockedAdd(g_scratch[1 + SubX() * SubY()], 1u, dummy);
    float3 o = Origin(P.xyz, gn, P.w);
    uint seed = HashU(i * 9781u + g_seed * 6271u);
    float3 sum = 0.0;
    for (uint k = 0; k < 8u; ++k)
    {
        float3 d = CosDir(sn, Sample2(id.xy, k));
        if (dot(d, gn) < 0.0)
        {
            d = reflect(d, gn);
        }
        sum += RayLight(o, d, seed);
    }
    g_out[i] = float4(sum / 8.0, 1.0);
}

// ---------------------------------------------------------------- G1: the light memory v2 --------------------------------------
// One frame of the game's loop, as the harness runs it: CacheWritePixels + CacheResolve (the visible pixels' albedo and direct
// light into their cells), the gather (the cells its rays land on are made), CacheRelight (each cell re-traced: one more bounce).
// Standing still for K frames = K relights.

[numthreads(64, 1, 1)]
void CacheClear(uint3 id : SV_DispatchThreadID)
{
    if (id.x >= kRtgiCacheCap)
    {
        return;
    }
    for (uint k = 0; k < kRtgiCacheStride; ++k)
    {
        g_cacheBuf[id.x * kRtgiCacheStride + k] = 0u;
    }
}

[numthreads(8, 8, 1)]
void CacheWritePixels(uint3 id : SV_DispatchThreadID)
{
    if (id.x >= W() || id.y >= H())
    {
        return;
    }
    uint i = id.y * W() + id.x;
    float4 P = g_pos[i];
    if (P.w <= 0.0)
    {
        return;
    }
    float3 gn = normalize(g_gnrm[i].xyz);
    bool created;
    int slot = RtgiCacheFind(RtgiCacheKey(P.xyz, gn, P.w), true, created);
    if (slot < 0)
    {
        InterlockedAdd(g_stats[5], 1u);   // table full along the probe sequence
        return;
    }
    uint b = (uint)slot * kRtgiCacheStride;
    if (created)
    {
        RtgiCacheSetGeometry((uint)slot, P.xyz, OctEncodeN(gn), 1u);
    }
    InterlockedOr(g_cacheBuf[b + 1], 1u);
    float3 a = saturate(g_alb[i].rgb);
    float3 d = max(g_direct[i].rgb, 0.0);
    InterlockedAdd(g_cacheBuf[b + 7], 1u);
    InterlockedAdd(g_cacheBuf[b + 8], (uint)(a.r * 1024.0 + 0.5));
    InterlockedAdd(g_cacheBuf[b + 9], (uint)(a.g * 1024.0 + 0.5));
    InterlockedAdd(g_cacheBuf[b + 10], (uint)(a.b * 1024.0 + 0.5));
    InterlockedAdd(g_cacheBuf[b + 11], (uint)min(d.r * 64.0 + 0.5, 65535.0));
    InterlockedAdd(g_cacheBuf[b + 12], (uint)min(d.g * 64.0 + 0.5, 65535.0));
    InterlockedAdd(g_cacheBuf[b + 13], (uint)min(d.b * 64.0 + 0.5, 65535.0));
}

[numthreads(64, 1, 1)]
void CacheResolve(uint3 id : SV_DispatchThreadID)
{
    if (id.x >= kRtgiCacheCap)
    {
        return;
    }
    uint b = id.x * kRtgiCacheStride;
    uint n = g_cacheBuf[b + 7];
    if (g_cacheBuf[b] == 0u || n == 0u)
    {
        return;
    }
    float3 a = float3(g_cacheBuf[b + 8], g_cacheBuf[b + 9], g_cacheBuf[b + 10]) / (1024.0 * n);
    float3 d = float3(g_cacheBuf[b + 11], g_cacheBuf[b + 12], g_cacheBuf[b + 13]) / (64.0 * n);
    RtgiCacheSetLight(id.x, a, d);
    for (uint k = 7; k <= 13; ++k)
    {
        g_cacheBuf[b + k] = 0u;
    }
    g_cacheBuf[b + 1] |= 4u;   // ready
}

// each ready cell: g_relightRays cosine rays around its normal; the indirect it reads is buffer g_parity, it writes the other
[numthreads(64, 1, 1)]
void CacheRelight(uint3 id : SV_DispatchThreadID)
{
    if (id.x >= kRtgiCacheCap)
    {
        return;
    }
    uint b = id.x * kRtgiCacheStride;
    if (g_cacheBuf[b] == 0u || (g_cacheBuf[b + 1] & 4u) == 0u)
    {
        return;
    }
    float3 p = float3(asfloat(g_cacheBuf[b + 4]), asfloat(g_cacheBuf[b + 5]), asfloat(g_cacheBuf[b + 6]));
    float3 n = OctDecodeN(RtgiUnpack2(g_cacheBuf[b + 2]));
    float dist = length(p);
    float3 o = Origin(p, n, dist);
    uint seed = RtgiHash(id.x * 2654435761u + g_iter * 97u + g_seed * 7919u);
    float3 sum = 0.0;
    for (uint k = 0; k < g_relightRays; ++k)
    {
        float3 d = CosDir(n, float2(Rand(seed), Rand(seed)));
        float t;
        uint prim;
        if (!Closest(o, d, 1e5, t, prim))
        {
            sum += SkyE(d);
            continue;
        }
        float3 h = o + d * t;
        sum += CacheLight(h, TriNormal(prim, d), prim, t, -1, true);
    }
    float3 E = sum / max(g_relightRays, 1u);
    float3 prev = RtgiCacheGetIndirect(id.x, g_parity);
    float a = g_iter == 0u ? 1.0 : max(1.0 / (g_iter + 1.0), 0.25);
    RtgiCacheSetIndirect(id.x, 1u - g_parity, lerp(prev, E, a));
}

// statistics into g_stats: [0] cells, [1] cells seen on screen ([2] / [3] / [4]: hits read on screen / from a cell / made or
// missing, counted by CacheLight; [5] pixels that found no slot)
[numthreads(64, 1, 1)]
void CacheStats(uint3 id : SV_DispatchThreadID)
{
    if (id.x >= kRtgiCacheCap)
    {
        return;
    }
    uint b = id.x * kRtgiCacheStride;
    if (g_cacheBuf[b] == 0u)
    {
        return;
    }
    InterlockedAdd(g_stats[0], 1u);
    if ((g_cacheBuf[b + 1] & 1u) != 0u)
    {
        InterlockedAdd(g_stats[1], 1u);
    }
}
