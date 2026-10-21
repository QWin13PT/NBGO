// RTGI v2 offline (G0 / G2): bindings and the shared ray model of every estimator run by tests/rt/rtgi_v2.cpp on a reference
// bundle (tests/rt/rtgi_prep.py). All estimators see the same world through the same rules, so a score difference is the gather:
//   a ray that escapes brings the sky (Fox's sky as order-2 SH radiance, x pi: tests/ref/ref_trace.cpp skyE);
//   a ray that lands on a surface the frame sees brings the light leaving it (g_rad: albedo x the light there), found as the game's
//     ray pass finds it (rt_vis_cs.hlsl HitRadiance: projected into the frame, accepted when the stored point is the same point);
//   a ray that lands off screen brings a stand-in for the game's light memory (g_hitModel 0): the triangle's albedo x (sun with a
//     shadow ray + one cosine sky ray from the hit). The game's memory holds what the frame showed there earlier; this stand-in
//     has no further bounce (it underestimates enclosed places: the shed's off-screen walls bring 15 % of the light from 78 % of
//     the rays). g_hitModel 1 = the ideal light memory (the G1 target): one path of up to 3 bounces from the hit (sun with shadow
//     rays at each, sky where it escapes, ending on any surface the frame sees with that surface's light), so the estimators
//     are fed light as close to the reference's as one sample allows and a score difference is the gather alone.
//   g_hitModel 3 = G1, the light memory v2 (src/shaders/custom/rtgi_cache.hlsli): every hit brings OUR light: on screen the
//     pixel's albedo x (its direct light + the cell's indirect), off screen the cell's albedo x (direct + indirect); a cell not
//     there yet is made at the hit (g_cacheMode 2) from the triangle's albedo guess and its sun through one shadow ray.
// Units: Fox's light buffer (irradiance-like; albedo x it = the pixel's diffuse colour), as the reference.
//
// t0 TLAS (eye-relative triangles), t1 positions (xyz eye-relative, w distance, 0 = sky), t2 shading normals, t3 geometric normals,
// t4 triangle vertices (3 x float3 per triangle), t5 triangle albedo, t6 the light leaving each traced pixel, t7 pass input,
// t8 probes in, t9 albedo of each traced pixel, t10 its direct light (sun, lamps); u0 pass output, u1 probes out, u2 uint scratch,
// u3 the light memory v2, u4 uint statistics; b0 scene rows (gi_scene.bin), b1 pass constants.

RaytracingAccelerationStructure g_tlas : register(t0);
StructuredBuffer<float4> g_pos : register(t1);
StructuredBuffer<float4> g_nrm : register(t2);
StructuredBuffer<float4> g_gnrm : register(t3);
StructuredBuffer<float3> g_tri : register(t4);
StructuredBuffer<float4> g_triAlb : register(t5);
StructuredBuffer<float4> g_rad : register(t6);
StructuredBuffer<float4> g_in : register(t7);
StructuredBuffer<float4> g_probeIn : register(t8);
RWStructuredBuffer<float4> g_out : register(u0);
RWStructuredBuffer<float4> g_probe : register(u1);
RWStructuredBuffer<uint> g_scratch : register(u2);
StructuredBuffer<float4> g_alb : register(t9);
StructuredBuffer<float4> g_direct : register(t10);
RWStructuredBuffer<uint> g_cacheBuf : register(u3);
RWStructuredBuffer<uint> g_stats : register(u4);

cbuffer Scene : register(b0)
{
    float4 g_size;      // W, H (traced grid), screen W, H
    float4 g_sunDir;    // toward the sun, w 1
    float4 g_sunCol;
    float4 g_pv[4];     // eye-relative world -> clip (full-res screen)
    float4 g_sh[9];     // sky radiance, order-2 SH (rgb)
    float4 g_bias;      // ray origin offset: abs, rel x distance
    float4 g_g3;        // G3 (row 17, set by the harness): x contact radius in probe tiles, y contact rays per pixel
};

cbuffer Pass : register(b1)
{
    uint g_mode;    // pass-specific
    uint g_step;
    uint g_rays;
    uint g_seed;
    uint g_count;
    uint g_tile;
    uint g_flags;
    uint g_hitModel;   // 0: off-screen hits = the stand-in below; 1: the ideal light memory (a short path, see RayLight);
                       // 2: timing only (no ray at an off-screen hit, as the game's memory read); 3: G1, the light memory v2
    uint g_iter;       // G1 relight: update number (blend 1, 1/2, 1/3, then 1/4)
    uint g_cacheMode;  // G1 reads: 1 read only, 2 read and make the cells a ray lands on
    uint g_parity;     // G1: the indirect buffer read (0 A, 1 B); the relight writes the other
    uint g_relightRays;
};

#define RTGI_CACHE g_cacheBuf
static const uint kRtgiCacheCap = 1u << 20;
#include "../../src/shaders/custom/rtgi_cache.hlsli"

static const float kPi = 3.14159265;

uint W()
{
    return (uint)g_size.x;
}
uint H()
{
    return (uint)g_size.y;
}

// the game's ray sample pattern (rt_vis_cs.hlsl Sample2): R2 sequence rotated per pixel by interleaved gradient noise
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

void Basis(float3 n, out float3 t, out float3 b)
{
    float3 up = abs(n.y) < 0.95 ? float3(0.0, 1.0, 0.0) : float3(1.0, 0.0, 0.0);
    t = normalize(cross(up, n));
    b = cross(n, t);
}
// cosine-weighted direction around n for u in [0,1)^2
float3 CosDir(float3 n, float2 u)
{
    float3 t, b;
    Basis(n, t, b);
    float r = sqrt(u.x);
    float ph = 6.2831853 * u.y;
    return normalize(t * (r * cos(ph)) + b * (r * sin(ph)) + n * sqrt(max(0.0, 1.0 - u.x)));
}

// pi x sky radiance in direction d (tests/ref/ref_trace.cpp skyE)
float3 SkyE(float3 d)
{
    float b[9] = { 0.282095, 0.488603 * d.y, 0.488603 * d.z, 0.488603 * d.x, 1.092548 * d.x * d.y, 1.092548 * d.y * d.z,
        0.315392 * (3.0 * d.z * d.z - 1.0), 1.092548 * d.x * d.z, 0.546274 * (d.x * d.x - d.y * d.y) };
    float3 L = 0.0;
    [unroll]
    for (int j = 0; j < 9; ++j)
    {
        L += g_sh[j].rgb * b[j];
    }
    return max(L, 0.0) * kPi;
}

float2 OctEncodeN(float3 n)
{
    n /= abs(n.x) + abs(n.y) + abs(n.z);
    float2 e = n.xy;
    if (n.z < 0.0)
    {
        e = (1.0 - abs(n.yx)) * float2(n.x >= 0.0 ? 1.0 : -1.0, n.y >= 0.0 ? 1.0 : -1.0);
    }
    return e;
}
float3 OctDecodeN(float2 e)
{
    float3 n = float3(e, 1.0 - abs(e.x) - abs(e.y));
    if (n.z < 0.0)
    {
        n.xy = (1.0 - abs(n.yx)) * float2(n.x >= 0.0 ? 1.0 : -1.0, n.y >= 0.0 ? 1.0 : -1.0);
    }
    return normalize(n);
}

float3 Origin(float3 p, float3 gn, float dist)
{
    return p + gn * (g_bias.x + g_bias.y * dist);
}

bool Occluded(float3 o, float3 d, float tmax)
{
    RayDesc r;
    r.Origin = o;
    r.Direction = d;
    r.TMin = 1e-3;
    r.TMax = tmax;
    RayQuery<RAY_FLAG_FORCE_OPAQUE | RAY_FLAG_ACCEPT_FIRST_HIT_AND_END_SEARCH> q;
    q.TraceRayInline(g_tlas, RAY_FLAG_NONE, 0xFF, r);
    q.Proceed();
    return q.CommittedStatus() == COMMITTED_TRIANGLE_HIT;
}

bool Closest(float3 o, float3 d, float tmax, out float t, out uint prim)
{
    RayDesc r;
    r.Origin = o;
    r.Direction = d;
    r.TMin = 1e-3;
    r.TMax = tmax;
    RayQuery<RAY_FLAG_FORCE_OPAQUE> q;
    q.TraceRayInline(g_tlas, RAY_FLAG_NONE, 0xFF, r);
    q.Proceed();
    t = 0.0;
    prim = 0;
    if (q.CommittedStatus() == COMMITTED_TRIANGLE_HIT)
    {
        t = q.CommittedRayT();
        prim = q.CommittedPrimitiveIndex();
        return true;
    }
    return false;
}

float3 TriNormal(uint prim, float3 rayDir)
{
    float3 a = g_tri[prim * 3];
    float3 n = normalize(cross(g_tri[prim * 3 + 1] - a, g_tri[prim * 3 + 2] - a));
    return dot(n, rayDir) > 0.0 ? -n : n;
}

// The traced-grid pixel that shows point h, if it is that same point (rt_vis_cs.hlsl HitRadiance's test); -1 if not seen.
int SeenAt(float3 h)
{
    float4 c = float4(dot(g_pv[0], float4(h, 1.0)), dot(g_pv[1], float4(h, 1.0)), dot(g_pv[2], float4(h, 1.0)),
        dot(g_pv[3], float4(h, 1.0)));
    if (c.w <= 1e-3)
    {
        return -1;
    }
    float2 ndc = c.xy / c.w;
    if (any(abs(ndc) >= 1.0))
    {
        return -1;
    }
    float2 pxf = float2((ndc.x * 0.5 + 0.5) * g_size.z, (0.5 - ndc.y * 0.5) * g_size.w);
    float s = g_size.z / g_size.x;
    int2 q = clamp(int2(floor(pxf / s)), int2(0, 0), int2(W(), H()) - 1);
    uint j = q.y * W() + q.x;
    float4 P = g_pos[j];
    if (P.w <= 0.0 || length(P.xyz - h) > 0.05 + 0.02 * P.w)
    {
        return -1;
    }
    return (int)j;
}

// G1: the sun at a surface point through one shadow ray (a cell's direct light when no pixel showed it)
float3 SunAt(float3 p, float3 n, float t)
{
    float ndl = dot(n, g_sunDir.xyz);
    if (ndl <= 0.0 || Occluded(p + n * (0.01 + 0.001 * t), g_sunDir.xyz, 1e5))
    {
        return 0.0;
    }
    return g_sunCol.rgb * ndl;
}

// G1: the light a ray brings from surface point h (normal nh facing the ray, triangle prim, at ray length t from the ray's
// origin), seen at traced pixel j (-1 = not on screen); insert = make the cell if it is not there
float3 CacheLight(float3 h, float3 nh, uint prim, float t, int j, bool insert)
{
    uint key = RtgiCacheKey(h, nh, length(h));
    bool created;
    int slot = RtgiCacheFind(key, insert, created);
    if (j >= 0)
    {
        float3 ind = (slot >= 0 && RtgiCacheReady((uint)slot)) ? RtgiCacheGetIndirect((uint)slot, g_parity) : 0.0;
        InterlockedAdd(g_stats[2], 1u);
        return g_alb[j].rgb * (g_direct[j].rgb + ind);
    }
    if (slot >= 0 && !created && RtgiCacheReady((uint)slot))
    {
        InterlockedAdd(g_stats[3], 1u);
        return RtgiCacheOutgoing((uint)slot, g_parity);
    }
    float3 alb = g_triAlb[prim].rgb;
    float3 dir = SunAt(h, nh, t);
    if (created)
    {
        RtgiCacheSetGeometry((uint)slot, h, OctEncodeN(nh), 2u);
        RtgiCacheSetLight((uint)slot, alb, dir);
        RtgiCacheSetIndirect((uint)slot, 0u, 0.0);
        RtgiCacheSetIndirect((uint)slot, 1u, 0.0);
        InterlockedOr(g_cacheBuf[(uint)slot * kRtgiCacheStride + 1], 4u);
    }
    InterlockedAdd(g_stats[4], 1u);
    return alb * dir;
}

// one full-res pixel's angle (radians) at the centre of the view: the contact radius follows the probes' footprint
float PxAngle()
{
    return 2.0 / max(g_size.w * length(g_pv[1].xyz), 1e-6);
}

// What one ray from o along d brings back (pi x the radiance arriving), by the rules in the header, looking no further than
// tmax (G3 contact rays): tHit = where it landed (1e9 = nothing within tmax; a ray that escapes brings the sky only when tmax
// is the full length). seed: the stand-in's sky ray.
float3 RayLightT(float3 o, float3 d, float tmax, inout uint seed, out float tHit)
{
    float t;
    uint prim;
    tHit = 1e9;
    if (!Closest(o, d, tmax, t, prim))
    {
        return tmax >= 1e4 ? SkyE(d) : 0.0;
    }
    tHit = t;
    float3 h = o + d * t;
    int j = SeenAt(h);
    if (g_hitModel == 3u)
    {
        return CacheLight(h, TriNormal(prim, d), prim, t, j, g_cacheMode == 2u);
    }
    if (j >= 0)
    {
        return g_rad[j].rgb;
    }
    if (g_hitModel == 2u)
    {
        return g_triAlb[prim].rgb * 0.5;   // timing only: the game reads its light memory there, no ray
    }
    // off screen: the light-memory stand-in (0) or the ideal memory (1), averaged over kHitSamples paths so the hit brings a
    // settled value as the game's memory does (its cells are averages), and the estimators' noise is their own
    const uint kHitSamples = 16u;
    float3 nh0 = TriNormal(prim, d);
    float3 oh0 = h + nh0 * (0.01 + 0.001 * t);
    float3 alb0 = g_triAlb[prim].rgb;
    float3 L = 0.0;
    float ndl0 = dot(nh0, g_sunDir.xyz);
    if (ndl0 > 0.0 && !Occluded(oh0, g_sunDir.xyz, 1e5))
    {
        L += alb0 * g_sunCol.rgb * ndl0;
    }
    float3 Lind = 0.0;
    for (uint sIdx = 0; sIdx < kHitSamples; ++sIdx)
    {
        float3 nh = nh0;
        float3 oh = oh0;
        float3 thr = alb0;
        const uint bounces = g_hitModel == 1u ? 3u : 1u;
        for (uint b = 0; b < bounces; ++b)
        {
            if (b > 0)
            {
                float ndl = dot(nh, g_sunDir.xyz);
                if (ndl > 0.0 && !Occluded(oh, g_sunDir.xyz, 1e5))
                {
                    Lind += thr * g_sunCol.rgb * ndl;
                }
            }
            float3 d2 = CosDir(nh, float2(Rand(seed), Rand(seed)));
            if (g_hitModel == 0u)
            {
                if (!Occluded(oh, d2, 1e5))
                {
                    Lind += thr * SkyE(d2);
                }
                break;
            }
            float t2;
            uint prim2;
            if (!Closest(oh, d2, 1e5, t2, prim2))
            {
                Lind += thr * SkyE(d2);
                break;
            }
            float3 h2 = oh + d2 * t2;
            int j2 = SeenAt(h2);
            if (j2 >= 0)
            {
                Lind += thr * g_rad[j2].rgb;
                break;
            }
            nh = TriNormal(prim2, d2);
            oh = h2 + nh * (0.01 + 0.001 * t2);
            thr *= g_triAlb[prim2].rgb;
        }
    }
    return L + Lind / kHitSamples;
}

float3 RayLight(float3 o, float3 d, inout uint seed)
{
    float t;
    return RayLightT(o, d, 1e5, seed, t);
}
