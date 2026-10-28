// RTGI v3 round 3 (ADR-0058 amendment 4, 2026-10-22; analysis/rtgi_v3_design.md section 9): surface probes. Points fixed on
// the surfaces in the world, each gathering the light over its own hemisphere a few rays at a time and blending the result
// over its updates. Round 2's screen probes measured at the surface too, but sat on a grid fixed to the screen and started from
// zero every frame (v2's swimming); these are found by their world cell, so a camera move or a sub-pixel jitter reads the
// same probes, and a pixel can read them in the current frame while the rays that fill them run 2-3 frames behind.
//
// Density follows the screen: level l has cells of PSpacing(l) = g_pS0 x 2^l; a point at camera distance d reads the two levels
// round log2(g_pK x d / g_pS0), blended by the fraction, so a probe covers about the same number of pixels near and far and
// nothing jumps when the distance crosses a level. g_pK is a world constant (metres of spacing per metre of distance), not a
// pixel count, so zooming in (aiming) changes nothing. A probe is keyed by (level, cell, the face of its geometric normal):
// the two sides of a wall never share one.
//
// Meta (g_pk, uint, kPMeta per slot): [0] key (0 empty), [1] the pass it was last used, [2] updates (low 16 bits) | level << 16,
// [3] the pass + 1 a ray-frame pixel last touched it, [14] its entry in this pass's touched list, [4..6] this pass's sums of its pixels' positions in the cell (x 1023 of
// the spacing), [7] their count, [8..10] their shading normals, [11..13] their geometric normals (x 511.5 + 511.5). A probe's
// position and normals are the mean of its pixels' over its first kPSettle updates, then fixed: integer sums, so the same
// pixels give the same probe whatever order the GPU adds them in (the first version took the first pixel's: two runs on the
// same snapshot differed by > 3 % in 30 % of the pixels). After kPCap x kPMeta: the list of probes touched this pass.
// Record (g_pd, float4, kPRec per slot): [0] world position, w = geometric normal (oct, halves); [1] shading normal, w = contact
// radius r_c; [2] E_beyond rgb (the light from hits beyond r_c and the sky, gather units, exposure-free), w = V_c (share of
// the rays that get beyond r_c); [3] direction term r (D = mean(L d / cos)), w = back-face share; [4] direction term g, w = sky
// share; [5] direction term b, w unused; [6] L_c rgb (the light of the hits within r_c), w unused. After kPCap x kPRec: two
// scratch records of 5 per list entry: the trace's new estimate, then the same shared with the probe's neighbours on its own
// surface (Rtgi3PFilter); the blend folds the shared one in after every ray of the pass has read the old records (no read /
// write race, the fault the audit found in v2's relight).

#ifndef RTGI3_SPROBE_HLSLI
#define RTGI3_SPROBE_HLSLI

static const uint kPCap = 1u << 18;
static const uint kPMeta = 16u;
static const uint kPSettle = 8u;
static const uint kPRec = 7u;
static const uint kPProbeSeq = 16u;
static const uint kPRays = 16u;
// a level's probes speak fully for a pixel when their weights reach this (a planar surface: 0.5-1)
static const float kPCoverFull = 0.3;

uint PListBase()
{
    return kPCap * kPMeta;
}

uint PScratchBase()
{
    return kPCap * kPRec;
}

uint PScratch2Base()
{
    return PScratchBase() + kPCap * 5u;
}

float PSpacing(uint l)
{
    return g_pS0 * exp2((float)l);
}

// the level a point at camera distance dist reads, with its fraction
float PLevelF(float dist)
{
    return clamp(log2(max(g_pK * dist, 1e-6) / g_pS0), 0.0, (float)g_pLevels - 1.0);
}

uint PFace(float3 n)
{
    float3 an = abs(n);
    uint axis = an.x >= an.y && an.x >= an.z ? 0u : (an.y >= an.z ? 1u : 2u);
    float comp = axis == 0u ? n.x : (axis == 1u ? n.y : n.z);
    return axis * 2u + (comp < 0.0 ? 1u : 0u);
}

uint PKey(uint l, int3 c, uint face)
{
    return S3Hash((uint)c.x * 73856093u ^ S3Hash((uint)c.y * 19349663u ^ S3Hash((uint)c.z * 83492791u ^ (face + 8u * l) * 2654435761u ^
        g_epoch * 0x9e3779b9u))) | 1u;
}

// The slot of key, or -1 (S3Find's rules: insert claims an empty slot or one unused for more than maxAge passes)
int PFind(uint key, bool insert, uint pass, uint maxAge, out bool created, out bool taken)
{
    created = false;
    taken = false;
    uint oldest = 0xffffffffu;
    uint oldAge = 0u;
    [loop]
    for (uint i = 0u; i < kPProbeSeq; ++i)
    {
        uint slot = (key + i * 2654435761u) & (kPCap - 1u);
        uint base = slot * kPMeta;
        uint cur = g_pk[base];
        if (cur == key)
        {
            return (int)slot;
        }
        if (cur == 0u)
        {
            if (!insert)
            {
                return -1;
            }
            uint prev;
            InterlockedCompareExchange(g_pk[base], 0u, key, prev);
            if (prev == 0u)
            {
                created = true;
                return (int)slot;
            }
            if (prev == key)
            {
                return (int)slot;
            }
            continue;
        }
        uint age = pass - g_pk[base + 1u];
        if (age > oldAge)
        {
            oldAge = age;
            oldest = slot;
        }
    }
    if (insert && oldest != 0xffffffffu && oldAge > maxAge)
    {
        uint base = oldest * kPMeta;
        uint was = g_pk[base];
        uint prev;
        InterlockedCompareExchange(g_pk[base], was, key, prev);
        if (prev == was)
        {
            created = true;
            taken = true;
            return (int)oldest;
        }
    }
    return -1;
}

uint PUpdates(uint slot)
{
    return g_pk[slot * kPMeta + 2u] & 0xffffu;
}

struct PSample
{
    float3 E;    // E_beyond at the asked normal
    float V;     // V_c
    float3 Lc;   // L_c
    float w;     // the weights found
    float sky;   // the sky share of their rays (in game: RTGI v2's sky visibility, for the resolve's sky light and specular)
    float cnt;   // debug: probes found (updated at least once) + 16 x those given no weight by their plane, 256 x by facing,
                 // 4096 x inside
};

// The probes of level l round world point pw on the face of gn: trilinear over the cell centres; each weighted by its plane
// (both points on each other's plane, within a quarter of the spacing), its facing (shading normals, cos^g_facePow, RTGI v2's
// rule) and its confidence (fades in over its first 4 updates; none once a quarter of its rays hit back faces: inside a wall).
// E is turned to the shading normal sn by the probe's direction term (added, within 1/2 .. 2 x), if g_flags bit 14 is set.
PSample PGather(uint l, float3 pw, float3 gn, float3 sn)
{
    PSample r;
    r.E = 0.0;
    r.V = 0.0;
    r.Lc = 0.0;
    r.w = 0.0;
    r.sky = 0.0;
    r.cnt = 0.0;
    float s = PSpacing(l);
    float3 g = pw / s - 0.5;
    int3 c0 = int3(floor(g));
    float3 f = g - float3(c0);
    uint face = PFace(gn);
    const bool dirTerm = (g_flags & 16384u) != 0u;
    [loop]
    for (uint k = 0u; k < 8u; ++k)
    {
        int3 o = int3(k & 1u, (k >> 1) & 1u, (k >> 2) & 1u);
        float wt = (o.x != 0 ? f.x : 1.0 - f.x) * (o.y != 0 ? f.y : 1.0 - f.y) * (o.z != 0 ? f.z : 1.0 - f.z);
        if (wt <= 1e-4)
        {
            continue;
        }
        bool cr;
        bool tk;
        int slot = PFind(PKey(l, c0 + o, face), false, g_pass, 0u, cr, tk);
        if (slot < 0)
        {
            continue;
        }
        uint n = PUpdates((uint)slot);
        if (n == 0u)
        {
            continue;
        }
        uint b = (uint)slot * kPRec;
        float4 r0 = g_pd[b];
        float4 r1 = g_pd[b + 1u];
        float4 r3 = g_pd[b + 3u];
        float3 gnp = Rtgi3OctDecode(Rtgi3Half2(asuint(r0.w)));
        float plane = abs(dot(pw - r0.xyz, gnp)) + abs(dot(r0.xyz - pw, gn));
        float wPl = exp(-plane / (0.25 * s + 0.005));
        float wFa = pow(saturate(dot(sn, r1.xyz)), g_facePow);
        // probes that see back faces in 3 rays of 8 were dropped as "inside a wall" (g_flags bit 19); a surface probe sits on a
        // visible pixel, so that only says the rays' scene differs from the drawn one there (the dusk snapshot's trees: 75 % of
        // the probes of the pixels left to the volume, which read them 6x bright), and the truth lights those faces two-sided
        float wIn = (g_flags & 524288u) != 0u ? saturate(1.0 - (r3.w - 0.25) * 8.0) : 1.0;
        r.cnt += 1.0 + (wPl < 0.05 ? 16.0 : 0.0) + (wFa < 0.05 ? 256.0 : 0.0) + (wIn < 0.05 ? 4096.0 : 0.0);
        float w = wt * wPl * wFa * saturate(n * 0.25) * wIn;
        if (w <= 1e-6)
        {
            continue;
        }
        float4 r2 = g_pd[b + 2u];
        float4 r4 = g_pd[b + 4u];
        float3 E = r2.rgb;
        if (dirTerm)
        {
            // E(n) ~ n . D (D = mean(L d / cos) over the probe's rays): the change from the probe's normal to the pixel's, added
            // (linear in D, so its noise averages out; RTGI v2's ratio form, RtgiFarAtNormal, read the fire scene 5 % dark
            // and 7 points less placed: the mean of a ratio of noisy estimates is low), within 1/2 .. 2 x
            float3 dn = sn - r1.xyz;
            float3 dE = float3(dot(dn, r3.xyz), dot(dn, r4.xyz), dot(dn, g_pd[b + 5u].xyz));
            E = clamp(E + g_pDirK * dE, 0.5 * E, 2.0 * E);
        }
        r.E += w * E;
        r.V += w * r2.w;
        r.Lc += w * g_pd[b + 6u].rgb;
        r.sky += w * r4.w;
        r.w += w;
    }
    return r;
}

// the one probe of level l whose cell holds pw on the face of gn (a ray hit's indirect light: the second bounce is smooth, and 8
// lookups per hit were a third of the probes' rays' cost)
PSample PGatherOne(uint l, float3 pw, float3 gn)
{
    PSample r;
    r.E = 0.0;
    r.V = 0.0;
    r.Lc = 0.0;
    r.w = 0.0;
    r.sky = 0.0;
    r.cnt = 0.0;
    float s = PSpacing(l);
    bool cr;
    bool tk;
    int slot = PFind(PKey(l, int3(floor(pw / s)), PFace(gn)), false, g_pass, 0u, cr, tk);
    if (slot < 0 || PUpdates((uint)slot) == 0u)
    {
        return r;
    }
    uint b = (uint)slot * kPRec;
    float w = saturate(PUpdates((uint)slot) * 0.25);
    r.E = w * g_pd[b + 2u].rgb;
    r.V = w * g_pd[b + 2u].w;
    r.Lc = w * g_pd[b + 6u].rgb;
    r.w = w;
    return r;
}

#endif
