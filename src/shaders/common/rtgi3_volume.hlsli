// RTGI v3 light volume (ADR-0058, 2026-10-22; design: analysis/rtgi_v3_design.md section 4): probe addressing and the lookup,
// shared by the D3D12 passes (src/shaders/custom/rtgi3_cs.hlsl, dxc cs_6_5) and, later, the game's D3D11 resolve (fxc cs_5_0).
// No SM 6 features; every buffer read goes through a macro the includer defines.
//
// Boxes: g_boxes nested boxes of g_n probes (x, y, z) round the camera. Box b's spacing is s_b = g_s0 x g_mult^b and it holds the
// global probe indices g_org[b] .. g_org[b] + g_n - 1 (the CPU snaps g_org to the camera each pass). The probe with global index g
// sits at world g x s_b + its relocation offset and lives in slot g mod g_n: when a box scrolls, only the slots of the new planes
// change probe (toroidal), every other probe stays where it is in the world.
// Per probe: state (its global index, update count, class, offset); 6 x 6 irradiance texels (octahedral) of four values: E_far
// (light from beyond the near radius r_b = g_nearScale x s_b), V_far (the open share beyond r_b), E_full (all light) and the sky
// share; 14 x 14 distance texels (mean and mean^2 of the hit distance / the box's max distance).
// Units: irradiance in the light buffer's units x g_expo (exposure-free); positions world - g_E.
//
// The includer defines before including:
//   RTGI3_IRR(i)     uint4: irradiance texel i (halves: E_far rg | E_far b, V_far | E_full rg | E_full b, sky)
//   RTGI3_DIST(i)    uint: distance texel i (halves: mean, mean^2, both / the max distance)
//   RTGI3_STATE(p)   uint4: probe p (x, y, z: global index as int bits; w: bits 0-7 updates, 8 valid, 9 inside)
//   RTGI3_STATE1(p)  uint4: probe p (x: offset x | y halves, y: offset z | mean luminance halves, z: change strike, w spare)
// and the constants g_E, g_n, g_boxes, g_s0, g_mult, g_band, g_org[6], g_normalBias, g_viewBias, g_maxDistMul, g_nearScale.
// Optionally RTGI3_VISIBLE(a, b): true when nothing solid lies between points a and b (a ray; D3D12 only). With it, a lookup asked
// to (vis) drops the probes a wall hides from the point: the distance moments (Chebyshev) cannot push the weight of a probe
// outside a thin plank wall low enough when it sees open sky 30-60 x brighter than the room (shed snapshot: 1.9 x the sky).

#ifndef RTGI3_VOLUME_HLSLI
#define RTGI3_VOLUME_HLSLI

static const uint kR3IrrN = 6u;     // irradiance texels per side
static const uint kR3DistN = 14u;   // distance texels per side
static const uint kR3IrrT = 36u;    // per probe
static const uint kR3DistT = 196u;
static const uint kR3Valid = 0x100u;
static const uint kR3Inside = 0x200u;

float Rtgi3Spacing(uint b)
{
    return g_s0 * exp2(log2(max(g_mult, 1e-6)) * (float)b);
}

float Rtgi3MaxDist(uint b)
{
    return g_maxDistMul * Rtgi3Spacing(b);
}

uint Rtgi3PerBox()
{
    return g_n.x * g_n.y * g_n.z;
}

// a mod n, always 0 .. n - 1 (exact through float for |a| < 2^24, which global probe indices are)
int Rtgi3Mod(int a, int n)
{
    int m = a - n * (int)floor((float)a / (float)n);
    return m < 0 ? m + n : (m >= n ? m - n : m);
}

// the slot (linear probe index) of global probe index g in box b
uint Rtgi3Slot(uint b, int3 g)
{
    int3 n = int3(g_n);
    uint3 s = uint3(Rtgi3Mod(g.x, n.x), Rtgi3Mod(g.y, n.y), Rtgi3Mod(g.z, n.z));
    return b * Rtgi3PerBox() + s.x + g_n.x * (s.z + g_n.z * s.y);
}

// the global index the slot of probe p holds in this pass (box b's window)
int3 Rtgi3Expected(uint p, out uint b)
{
    uint nb = Rtgi3PerBox();
    b = p / nb;
    uint s = p - b * nb;
    uint sx = s % g_n.x;
    uint t = s / g_n.x;
    uint sz = t % g_n.z;
    uint sy = t / g_n.z;
    int3 o = g_org[b].xyz;
    int3 n = int3(g_n);
    return o + int3(Rtgi3Mod((int)sx - o.x, n.x), Rtgi3Mod((int)sy - o.y, n.y), Rtgi3Mod((int)sz - o.z, n.z));
}

float2 Rtgi3Half2(uint v)
{
    return float2(f16tof32(v & 0xffffu), f16tof32(v >> 16));
}

uint Rtgi3Pack2(float a, float b)
{
    return f32tof16(a) | (f32tof16(b) << 16);
}

float3 Rtgi3OctDecode(float2 e)
{
    float3 n = float3(e, 1.0 - abs(e.x) - abs(e.y));
    if (n.z < 0.0)
    {
        n.xy = (1.0 - abs(n.yx)) * float2(n.x >= 0.0 ? 1.0 : -1.0, n.y >= 0.0 ? 1.0 : -1.0);
    }
    return normalize(n);
}

float2 Rtgi3OctEncode(float3 n)
{
    n /= max(abs(n.x) + abs(n.y) + abs(n.z), 1e-12);
    float2 e = n.xy;
    if (n.z < 0.0)
    {
        e = (1.0 - abs(n.yx)) * float2(n.x >= 0.0 ? 1.0 : -1.0, n.y >= 0.0 ? 1.0 : -1.0);
    }
    return e;
}

// the direction of texel (tx, ty) of an n x n octahedral tile
float3 Rtgi3TexelDir(uint j, uint n)
{
    float2 uv = (float2(j % n, j / n) + 0.5) / (float)n * 2.0 - 1.0;
    return Rtgi3OctDecode(uv);
}

// a texel coordinate outside the tile folded back in, as the octahedral map's edges fold onto themselves (the border copies of
// DDGI, done at the lookup: left / right edges mirror vertically, top / bottom horizontally, corners take the opposite corner)
int2 Rtgi3OctWrap(int2 c, int n)
{
    if (c.x < 0)
    {
        c = int2(0, n - 1 - c.y);
    }
    else if (c.x >= n)
    {
        c = int2(n - 1, n - 1 - c.y);
    }
    if (c.y < 0)
    {
        c = int2(n - 1 - c.x, 0);
    }
    else if (c.y >= n)
    {
        c = int2(n - 1 - c.x, n - 1);
    }
    return clamp(c, int2(0, 0), int2(n - 1, n - 1));
}

// bilinear taps of direction d in an n x n tile: 4 texel indices and weights
void Rtgi3OctTaps(float3 d, uint n, out uint4 idx, out float4 w)
{
    float2 t = (Rtgi3OctEncode(d) * 0.5 + 0.5) * (float)n - 0.5;
    float2 t0 = floor(t);
    float2 f = t - t0;
    int2 c = int2(t0);
    int nn = (int)n;
    int2 c00 = Rtgi3OctWrap(c, nn);
    int2 c10 = Rtgi3OctWrap(c + int2(1, 0), nn);
    int2 c01 = Rtgi3OctWrap(c + int2(0, 1), nn);
    int2 c11 = Rtgi3OctWrap(c + int2(1, 1), nn);
    idx = uint4(c00.x + c00.y * nn, c10.x + c10.y * nn, c01.x + c01.y * nn, c11.x + c11.y * nn);
    w = float4((1.0 - f.x) * (1.0 - f.y), f.x * (1.0 - f.y), (1.0 - f.x) * f.y, f.x * f.y);
}

// probe p's irradiance in direction d: a = (E_far rgb, V_far), c = (E_full rgb, sky share)
void Rtgi3IrrAt(uint p, float3 d, out float4 a, out float4 c)
{
    uint4 idx;
    float4 w;
    Rtgi3OctTaps(d, kR3IrrN, idx, w);
    a = 0.0;
    c = 0.0;
    [unroll]
    for (uint k = 0; k < 4; ++k)
    {
        uint4 t = RTGI3_IRR(p * kR3IrrT + idx[k]);
        float2 x = Rtgi3Half2(t.x);
        float2 y = Rtgi3Half2(t.y);
        float2 z = Rtgi3Half2(t.z);
        float2 q = Rtgi3Half2(t.w);
        a += w[k] * float4(x, y);
        c += w[k] * float4(z, q);
    }
}

// probe p's distance moments in direction d, in metres (mean, mean^2)
float2 Rtgi3DistAt(uint p, float3 d, float maxD)
{
    uint4 idx;
    float4 w;
    Rtgi3OctTaps(d, kR3DistN, idx, w);
    float2 m = 0.0;
    [unroll]
    for (uint k = 0; k < 4; ++k)
    {
        m += w[k] * Rtgi3Half2(RTGI3_DIST(p * kR3DistT + idx[k]));
    }
    return float2(m.x * maxD, m.y * maxD * maxD);
}

float3 Rtgi3Offset(uint p)
{
    uint4 s1 = RTGI3_STATE1(p);
    float2 xy = Rtgi3Half2(s1.x);
    return float3(xy, Rtgi3Half2(s1.y).x);
}

// probe g of box b: its slot if it holds g, has been traced and is not inside a wall; -1 otherwise
int Rtgi3Usable(uint b, int3 g)
{
    uint p = Rtgi3Slot(b, g);
    uint4 st = RTGI3_STATE(p);
    if (any(int3(asint(st.x), asint(st.y), asint(st.z)) != g) || (st.w & kR3Valid) == 0u || (st.w & kR3Inside) != 0u ||
        (st.w & 0xffu) == 0u)
    {
        return -1;
    }
    return (int)p;
}

// probe position, world - g_E
float3 Rtgi3ProbePos(uint b, int3 g, uint p)
{
    float s = Rtgi3Spacing(b);
    return float3(g) * s - g_E + Rtgi3Offset(p);
}

// how much box b holds point P (biased lookup point, world - g_E): 1 well inside, 0 at its last full cell, < 0 outside
float Rtgi3BoxWeight(uint b, float3 biasP)
{
    float s = Rtgi3Spacing(b);
    float3 u = (biasP + g_E) / s - float3(g_org[b].xyz);
    float3 hi = float3(g_n) - 1.0 - u;
    float edge = min(min(min(u.x, u.y), u.z), min(min(hi.x, hi.y), hi.z));
    if (edge < 0.0)
    {
        return -1.0;
    }
    return saturate(edge / max(g_band, 1e-3));
}

float3 Rtgi3BiasPoint(uint b, float3 P, float3 Ng, float3 V)
{
    return P + (Ng * g_normalBias + V * g_viewBias) * Rtgi3Spacing(b);
}

struct Rtgi3Box
{
    float4 far;    // E_far rgb, V_far
    float4 full;   // E_full rgb, sky share
    float wsum;    // probe weight found (0 = no usable probe)
};

// Box b's light at P (world - g_E) for a surface facing Nd (the irradiance direction: the shading normal), geometric normal Ng
// (the bias and the wrap weight) seen from V (unit, toward the viewer): the 8 probes round the biased point, weighted by
// trilinear position, facing (wrap), visibility (Chebyshev against each probe's distance moments) and the DDGI crush of low
// weights against leaks.
Rtgi3Box Rtgi3SampleBox(uint b, float3 P, float3 Nd, float3 Ng, float3 V, bool vis)
{
    Rtgi3Box r;
    r.far = 0.0;
    r.full = 0.0;
    r.wsum = 0.0;
    // the probes a wall hides are dropped; if that drops all of them (a nook), the moments' weights stand alone
    float4 farH = 0.0;
    float4 fullH = 0.0;
    float wH = 0.0;
    float s = Rtgi3Spacing(b);
    float maxD = Rtgi3MaxDist(b);
    float3 biasP = Rtgi3BiasPoint(b, P, Ng, V);
    float3 q = (biasP + g_E) / s;
    float3 q0 = floor(q);
    int3 base = int3(q0);
    float3 alpha = q - q0;
    [unroll]
    for (uint k = 0; k < 8; ++k)
    {
        int3 o = int3(k & 1u, (k >> 1) & 1u, (k >> 2) & 1u);
        int3 g = base + o;
        int p = Rtgi3Usable(b, g);
        if (p < 0)
        {
            continue;
        }
        float3 pp = Rtgi3ProbePos(b, g, (uint)p);
        float3 toProbe = pp - P;
        float lp = length(toProbe);
        float3 dirToProbe = lp > 1e-6 ? toProbe / lp : Ng;
        float wrap = (dot(dirToProbe, Ng) + 1.0) * 0.5;
        float w = wrap * wrap + 0.2;
        float3 bp = biasP - pp;   // from the probe to the biased point
        float r2 = length(bp);
        float2 m = Rtgi3DistAt((uint)p, r2 > 1e-6 ? bp / r2 : -dirToProbe, maxD);
        if (r2 > m.x)
        {
            float var = abs(m.y - m.x * m.x);
            float dd = r2 - m.x;
            float cheb = var / (var + dd * dd);
            w *= max(cheb * cheb * cheb, 0.0);
        }
        w = max(w, 1e-6);
        const float crush = 0.2;
        if (w < crush)
        {
            w *= w * w / (crush * crush);
        }
        float3 tri = lerp(1.0 - alpha, alpha, float3(o));
        w *= tri.x * tri.y * tri.z + 0.001;
        // a probe new to its slot (the box scrolled) fades in over its first updates: its first estimates are its noisiest, and
        // at full weight they popped (camera walk: the worst frame 16.6 % of pixels > 10 %)
        w *= saturate((float)(RTGI3_STATE((uint)p).w & 0xffu) * 0.25);
        float4 a;
        float4 c;
        Rtgi3IrrAt((uint)p, Nd, a, c);
        r.far += w * a;
        r.full += w * c;
        r.wsum += w;
#ifdef RTGI3_VISIBLE
        if (vis && RTGI3_VISIBLE(biasP, pp))
        {
            farH += w * a;
            fullH += w * c;
            wH += w;
        }
#endif
    }
#ifdef RTGI3_VISIBLE
    if (vis && wH > 1e-6 * max(r.wsum, 1e-9))
    {
        r.far = farH;
        r.full = fullH;
        r.wsum = wH;
    }
#endif
    if (r.wsum > 1e-9)
    {
        r.far /= r.wsum;
        r.full /= r.wsum;
    }
    return r;
}

// The finest box that holds P and its weight; the rest of the weight goes to box b0 + 1. b0 = g_boxes when no box holds P.
void Rtgi3BoxAt(float3 P, float3 Ng, float3 V, out uint b0, out float w0)
{
    b0 = g_boxes;
    w0 = 0.0;
    [loop]
    for (uint b = 0; b < g_boxes; ++b)
    {
        float wb = Rtgi3BoxWeight(b, Rtgi3BiasPoint(b, P, Ng, V));
        if (wb >= 0.0)
        {
            b0 = b;
            w0 = wb;
            return;
        }
    }
}

// All light (E_full) at P from the boxes, blended across box borders; inRange = the share of P the boxes hold (with or without
// usable probes): the caller adds its own guess for the rest
float3 Rtgi3LookupFull(float3 P, float3 Nd, float3 Ng, float3 V, out float inRange, out float found)
{
    uint b0;
    float w0;
    Rtgi3BoxAt(P, Ng, V, b0, w0);
    inRange = 0.0;
    found = 0.0;
    float3 E = 0.0;
    if (b0 >= g_boxes)
    {
        return E;
    }
    float wb[2] = { w0, 1.0 - w0 };
    [unroll]
    for (uint k = 0; k < 2; ++k)
    {
        uint b = b0 + k;
        if (wb[k] <= 1e-4 || b >= g_boxes)
        {
            continue;
        }
        inRange += wb[k];
        Rtgi3Box r = Rtgi3SampleBox(b, P, Nd, Ng, V, false);
        if (r.wsum > 1e-9)
        {
            E += wb[k] * r.full.rgb;
            found += wb[k];
        }
    }
    return E;
}

#endif
