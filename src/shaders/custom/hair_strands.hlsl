// GAME_BUILD: 1.0.15.4
// Strand hair, phase 2 (analysis/hair_strands_plan.md H2-H4): Snake's groom as lit strands. The look is a port of the
// strand lab (tests/hair_strands.py shade / deep_opacity / relight_skin); tests/emu/hair_strands_emu.cpp runs these entries
// on a capture. Inputs per frame: Fox's hair cards streamed out by hair_groom.hlsl gs_so (view space, 23 floats per vertex,
// m_projection rows 0-2 in every vertex), the baked groom (mgsvcs_hairgroom_bake.h), the frame without the hair cards
// (depth, the light-diffuse buffer before and after the sun), the hair textures, the sun.
// Entries:
//   cs_points           every strand point: view position + strand parameter, clip position
//   cs_bounds           the groom's extent across the sun (one group): the deep opacity map's window
//   vs_dom + ps_dom_first / ps_dom_acc   deep opacity map (Yuksel & Keyser 2008): nearest hair depth from the sun, then the
//                       hair's opacity in 8 slabs behind it (two RGBA targets)
//   vs_strand + ps_strand   the strands as camera-facing ribbons, lit (Kajiya diffuse, R / TRT / TT lobes, multiple
//                       scattering, deep-opacity self-shadow, the frame's ambient), premultiplied HDR colour + coverage
//   cs_skin             the hair's opacity between every pixel of the frame and the sun (the skin under the hair darkens)
// Colour units: the light buffers' (albedo x diffuse light + specular light), before fog / exposure / tone.

// ---------------------------------------------------------------- settings
cbuffer cHairStrands : register(b13)
{
    uint4 g_n;        // x strand points, y card triangles, z segments drawn, w -
    float4 g_scr;     // x target width, y target height, z 1 / width, w 1 / height
    float4 g_sun;     // xyz toward the sun (view space, unit), w -
    float4 g_sunRgb;  // rgb sun light (light-buffer units), w its luminance
    float4 g_k0;      // x strand opacity, y self-shadow density, z ambient occlusion, w R (shine) strength
    float4 g_k1;      // x shine exponent, y TRT (second, coloured shine) strength, z multiple scattering, w root brightness
    float4 g_k2;      // x tip brightness, y glint spread, z hair width (m), w depth tolerance behind the frame (m)
    float4 g_k3;      // x hair counts as "on the skin" within this distance (m), y deep opacity map size (texels),
                      // z tip width (share of the root's), w lock-to-lock colour variation
    float4 g_k4;      // x the hair texture's own mean shine mask (srm.x over painted hair; measured per character),
                      // y debug: 0 everything, 1 ambient, 2 sun diffuse, 3 shine (R + TRT), 4 light through (TT),
                      // 5 multiple scattering; z -, w -
};

static const uint kSoFloats = 23;           // hair_groom.hlsl SoVertex
static const uint kStrandBits = 17;         // point w: strand index (17 bits) | strand parameter (15 bits)
static const float kTScale = 32767.0;
static const float kShortStart = 0.6;       // beard / sideburn strands start at this parameter (the lab's profile)
static const float kTipFadeFrom = 0.6;      // opacity fades from here to the tip...
static const float kTipFadeTo = 0.2;        // ...down to this
static const float kShortOpacity = 0.6;     // short hair is sparser
static const float kShiftScale = 0.15;      // the game's shift texture moves the shine along the strand
static const float kROffset = -0.07;        // R lobe tilt (toward the root)
static const float kTrtOffset = 0.12;       // TRT lobe tilt (toward the tip)
static const float kTrtWiden = 4.0;         // TRT exponent = R exponent / this
static const float kTrtVary = 1.2;          // per-strand TRT strength 0.4 .. 1.6
// light through the hair (TT), Marschner et al. 2003: it leaves each strand on the cone mirrored about the strand's normal
// plane (longitudinal lobe, shifted +alpha_R / 2) and straight ahead around it (azimuthal lobe about phi = pi), so it
// glows at the outline with the sun behind, not over the whole head (the lab's back^6 lit every strand: on a real
// backlit sun that term alone was as bright as the game's whole hair, 2026-10-16)
static const float kTtShift = 0.04;         // radians (+2.3 degrees: half the R lobe's tilt, opposite sign)
static const float kTtWidth = 0.12;         // longitudinal width, radians (~7 degrees)
static const float kTtSpread = 0.45;        // azimuthal width around straight ahead, radians
static const float kTtGain = 1.2;
static const float kPi = 3.14159265;
static const float kAlbedoVary = 0.15;      // per-strand albedo 0.925 .. 1.075 (on top of the lock's, g_k3.w)
static const float kLockGlint = 0.7;        // share of the shine tilt shared by a whole lock (bands of shine per lock)
static const float kSkinGateGain = 2.5;     // skin sun term -> 0..1 gate
static const float kSkinGateBias = 0.1;
static const float kAoShadow = 0.25;        // ambient occlusion uses a quarter of the sun's self-shadow density
static const float kMsShadow = 0.15;        // multiple scattering is shadowed much less than single scattering
static const float kTtShadowPow = 0.3;
static const float3 kLum = float3(0.2126, 0.7152, 0.0722);
// deep opacity slabs behind the nearest hair (m): fine near the surface, coarse deep inside
static const float kSlab[8] = { 0.0015, 0.003, 0.0045, 0.00675, 0.010, 0.015, 0.022, 0.036 };

// ---------------------------------------------------------------- shared inputs
Buffer<float> g_so : register(t4);                   // this frame's hair cards (hair_groom.hlsl gs_so)
StructuredBuffer<uint4> g_strand : register(t3);     // x root triangle, y b1, z b2 (asuint), w hair type (bits 0-1: 0 scalp,
                                                     // 1 beard, 2 sideburn) | lock (bits 2-31)

float3 SoPos(uint t, uint k) { uint b = (t * 3 + k) * kSoFloats; return float3(g_so[b], g_so[b + 1], g_so[b + 2]); }
float2 SoUv(uint t, uint k) { uint b = (t * 3 + k) * kSoFloats + 3; return float2(g_so[b], g_so[b + 1]); }
float3 SoNrm(uint t, uint k) { uint b = (t * 3 + k) * kSoFloats + 5; return float3(g_so[b], g_so[b + 1], g_so[b + 2]); }
float4 SoRow(uint r) { uint b = 11 + r * 4; return float4(g_so[b], g_so[b + 1], g_so[b + 2], g_so[b + 3]); }

// the bake's frame of a root triangle (mgsvcs_hairgroom_bake.h hg_frame): t along edge 0 -> 1, n = face normal turned to
// the cards' normals, b = n x t
void RootFrame(uint t, out float3 p0, out float3 e1, out float3 e2, out float3 T, out float3 B, out float3 N)
{
    p0 = SoPos(t, 0);
    e1 = SoPos(t, 1) - p0;
    e2 = SoPos(t, 2) - p0;
    N = normalize(cross(e1, e2));
    if (dot(N, SoNrm(t, 0) + SoNrm(t, 1) + SoNrm(t, 2)) < 0.0)
    {
        N = -N;
    }
    T = normalize(e1);
    B = cross(N, T);
}

uint Hash(uint x)
{
    x ^= x >> 16; x *= 0x7feb352d; x ^= x >> 15; x *= 0x846ca68b; x ^= x >> 16;
    return x;
}

float Rand01(uint strand, uint salt) { return (Hash(strand * 2u + salt) & 0xffffff) / 16777216.0; }

// the strand's opacity at parameter t (the lab's profile: full to 0.6, fading to the tip; short hair sparser)
float StrandOpacity(float t, uint type)
{
    float a = clamp(1.0 - max(t - kTipFadeFrom, 0.0) / (1.0 - kTipFadeFrom) * (1.0 - kTipFadeTo), kTipFadeTo, 1.0);
    return saturate(a * (type != 0 ? kShortOpacity : 1.0) * g_k0.x);
}

// view depth of a reversed-Z device depth (m_projection row 2: depth = r2.z + r2.w / z)
float ViewZ(float depth)
{
    float4 r2 = SoRow(2);
    return depth - r2.z > 1e-9 ? r2.w / (depth - r2.z) : 1e9;
}

// ---------------------------------------------------------------- deep opacity map (light space)
StructuredBuffer<float4> g_bounds : register(t2);    // [0] = u0, v0, extent (m), - (cs_bounds)
Texture2D<float> g_domFirst : register(t11);
Texture2D<float4> g_domA : register(t12);            // slabs 0-3
Texture2D<float4> g_domB : register(t13);            // slabs 4-7

void LightBasis(out float3 ax, out float3 ay, out float3 lz)
{
    lz = normalize(g_sun.xyz);
    ax = normalize(abs(lz.y) < 0.9 ? cross(lz, float3(0, 1, 0)) : cross(lz, float3(1, 0, 0)));
    ay = cross(lz, ax);
}

// u, v across the light (0..1 in the map), d = distance along it (grows away from the sun)
float3 LightUvd(float3 P, float4 bnd)
{
    float3 ax, ay, lz;
    LightBasis(ax, ay, lz);
    return float3((dot(P, ax) - bnd.x) / bnd.z, (dot(P, ay) - bnd.y) / bnd.z, -dot(P, lz));
}

// hair opacity between P and the sun (the lab's query: slabs in front + half the slab P is in)
float OpacityToSun(float3 P)
{
    float4 bnd = g_bounds[0];
    float3 l = LightUvd(P, bnd);
    float res = g_k3.y;
    if (any(l.xy < 0.0) || any(l.xy >= 1.0))
    {
        return 0.0;
    }
    int2 c = int2(l.xy * res);
    float first = g_domFirst.Load(int3(c, 0));
    float gap = l.z - first;
    if (first > 1e8 || gap <= 0.0)
    {
        return 0.0;
    }
    float4 a = g_domA.Load(int3(c, 0));
    float4 b = g_domB.Load(int3(c, 0));
    float s[8] = { a.x, a.y, a.z, a.w, b.x, b.y, b.z, b.w };
    float sum = 0.0;
    [unroll]
    for (int k = 0; k < 8; ++k)
    {
        if (gap < kSlab[k])
        {
            return sum + 0.5 * s[k];
        }
        sum += s[k];
    }
    return sum;
}

// ---------------------------------------------------------------- cs_points
StructuredBuffer<float4> g_point : register(t5);     // xyz offset in the root triangle's frame, w point word (see kStrandBits)
RWStructuredBuffer<float4> g_viewOut : register(u0); // view position, w strand parameter t
RWStructuredBuffer<float4> g_clipOut : register(u1); // clip position

[numthreads(64, 1, 1)]
void cs_points(uint3 id : SV_DispatchThreadID)
{
    if (id.x >= g_n.x)
    {
        return;
    }
    float4 pt = g_point[id.x];
    uint word = asuint(pt.w);
    uint4 st = g_strand[word & ((1u << kStrandBits) - 1u)];
    uint t = min(st.x, g_n.y - 1);
    float3 p0, e1, e2, T, B, N;
    RootFrame(t, p0, e1, e2, T, B, N);
    float3 v = p0 + e1 * asfloat(st.y) + e2 * asfloat(st.z) + T * pt.x + B * pt.y + N * pt.z;
    float4 v4 = float4(v, 1.0);
    g_viewOut[id.x] = float4(v, (word >> kStrandBits) / kTScale);
    g_clipOut[id.x] = float4(dot(SoRow(0), v4), dot(SoRow(1), v4), dot(SoRow(2), v4), v.z);
}

// ---------------------------------------------------------------- cs_bounds + cs_bounds_final
// cs_bounds: every thread takes kBoundsRun points, then atomic min / max (order-preserving float -> uint) into 4 words;
// cs_bounds_final (one thread): the map's window, and the words reset for the next frame (created as kBoundsReset).
StructuredBuffer<float4> g_viewIn : register(t0);
RWByteAddressBuffer g_boundsRaw : register(u0);      // u min, v min, u max, v max (encoded)
RWStructuredBuffer<float4> g_boundsOut : register(u1);
static const uint kBoundsRun = 16;
static const float kBoundsMargin = 0.01;             // of the extent, each side

uint OrderedUint(float f) { uint u = asuint(f); return (u & 0x80000000u) ? ~u : (u | 0x80000000u); }
float OrderedFloat(uint u) { return asfloat((u & 0x80000000u) ? (u & 0x7fffffffu) : ~u); }

[numthreads(64, 1, 1)]
void cs_bounds(uint3 id : SV_DispatchThreadID)
{
    float3 ax, ay, lz;
    LightBasis(ax, ay, lz);
    float4 mm = float4(1e9, 1e9, -1e9, -1e9);   // u min, v min, u max, v max
    uint first = id.x * kBoundsRun;
    if (first >= g_n.x)
    {
        return;
    }
    for (uint i = first; i < min(first + kBoundsRun, g_n.x); ++i)
    {
        float3 P = g_viewIn[i].xyz;
        float2 uv = float2(dot(P, ax), dot(P, ay));
        mm = float4(min(mm.xy, uv), max(mm.zw, uv));
    }
    uint old;
    g_boundsRaw.InterlockedMin(0, OrderedUint(mm.x), old);
    g_boundsRaw.InterlockedMin(4, OrderedUint(mm.y), old);
    g_boundsRaw.InterlockedMax(8, OrderedUint(mm.z), old);
    g_boundsRaw.InterlockedMax(12, OrderedUint(mm.w), old);
}

[numthreads(1, 1, 1)]
void cs_bounds_final(uint3 id : SV_DispatchThreadID)
{
    uint4 w = g_boundsRaw.Load4(0);
    float4 m = float4(OrderedFloat(w.x), OrderedFloat(w.y), OrderedFloat(w.z), OrderedFloat(w.w));
    float ext = max(max(m.z - m.x, m.w - m.y), 1e-3) * (1.0 + 2.0 * kBoundsMargin);
    g_boundsOut[0] = float4(m.x - ext * kBoundsMargin, m.y - ext * kBoundsMargin, ext, 0.0);
    g_boundsRaw.Store4(0, uint4(0xffffffffu, 0xffffffffu, 0u, 0u));   // kBoundsReset
}

// ---------------------------------------------------------------- deep opacity map passes (line list, 2 vertices a segment)
StructuredBuffer<uint> g_seg : register(t1);         // first point of each segment

struct DomV
{
    float4 pos : SV_Position;
    float d : TEXCOORD0;          // distance along the light (m)
    float contrib : TEXCOORD1;    // opacity this fragment adds (strand crossings per texel)
};

DomV vs_dom(uint vid : SV_VertexID)
{
    uint p = g_seg[vid >> 1];
    uint q = p + (vid & 1);
    float4 bnd = g_bounds[0];
    float3 P = g_viewIn[q].xyz;
    float3 A = g_viewIn[p].xyz, Bq = g_viewIn[p + 1].xyz;
    float3 la = LightUvd(A, bnd), lb = LightUvd(Bq, bnd);
    float cell = bnd.z / g_k3.y;
    float2 duv = abs(lb.xy - la.xy) * bnd.z;                  // the segment across the light (m)
    float frags = max(max(duv.x, duv.y), cell);               // one fragment per texel along its longer axis
    uint4 st = g_strand[asuint(g_point[q].w) & ((1u << kStrandBits) - 1u)];
    float t = g_viewIn[q].w;
    float3 l = LightUvd(P, bnd);
    DomV o;
    o.pos = float4(l.x * 2.0 - 1.0, 1.0 - l.y * 2.0, 0.5, 1.0);
    o.d = l.z;
    o.contrib = StrandOpacity(t, st.w & 3u) * length(Bq - A) / frags;
    return o;
}

float ps_dom_first(DomV i) : SV_Target
{
    return i.d;   // MIN blend: the hair nearest the sun
}

struct DomOut
{
    float4 a : SV_Target0;
    float4 b : SV_Target1;
};

DomOut ps_dom_acc(DomV i)
{
    float gap = i.d - g_domFirst.Load(int3(int2(i.pos.xy), 0));
    float s[8] = { 0, 0, 0, 0, 0, 0, 0, 0 };
    int k = 7;
    [unroll]
    for (int j = 6; j >= 0; --j)
    {
        k = gap < kSlab[j] ? j : k;
    }
    [unroll]
    for (int m = 0; m < 8; ++m)
    {
        s[m] = m == k ? i.contrib : 0.0;
    }
    DomOut o;   // ADD blend
    o.a = float4(s[0], s[1], s[2], s[3]);
    o.b = float4(s[4], s[5], s[6], s[7]);
    return o;
}

// ---------------------------------------------------------------- the strands (triangle list, 6 vertices a segment)
StructuredBuffer<float4> g_clipIn : register(t6);
Texture2D<float4> g_hairTex : register(t7);          // Fox's hair diffuse (rgb) + alpha
Texture2D<float4> g_srmTex : register(t8);           // x: the game's shine mask
Texture2D<float4> g_shiftTex : register(t9);         // x: shine shift along the strand
Texture2D<float> g_depth : register(t10);            // the frame's depth without the hair cards
Texture2D<float4> g_ambient : register(t14);         // light-diffuse buffer before the sun (sky, probes, lamps)
Texture2D<float4> g_lightD : register(t15);          // light-diffuse buffer after the sun (the skin's sun term, with Fox's shadows)
SamplerState g_linear : register(s0);

struct StrandV
{
    float4 pos : SV_Position;
    float3 view : TEXCOORD0;
    float t : TEXCOORD1;
    float across : TEXCOORD2;                         // -1 .. 1 across the ribbon
    nointerpolation float3 tangent : TEXCOORD3;
    nointerpolation float3 normal : TEXCOORD4;
    nointerpolation float2 uv : TEXCOORD5;
    nointerpolation uint strand : TEXCOORD6;
    nointerpolation uint type : TEXCOORD7;
    nointerpolation uint lock : TEXCOORD9;
    float peak : TEXCOORD8;                           // coverage at the ribbon's centre line
};

StrandV vs_strand(uint vid : SV_VertexID)
{
    static const uint2 kCorner[6] = { uint2(0, 0), uint2(1, 0), uint2(0, 1), uint2(0, 1), uint2(1, 0), uint2(1, 1) };
    uint seg = vid / 6;
    uint2 c = kCorner[vid % 6];
    uint p = g_seg[seg];
    uint q = p + c.x;
    float4 c0 = g_clipIn[p], c1 = g_clipIn[p + 1];
    float4 cq = g_clipIn[q];
    float2 half_ = 0.5 * g_scr.xy;
    float2 s0 = c0.xy / max(c0.w, 1e-4) * half_, s1 = c1.xy / max(c1.w, 1e-4) * half_;
    float2 dir = s1 - s0;
    dir = dot(dir, dir) > 1e-8 ? normalize(dir) : float2(1, 0);
    float2 perp = float2(-dir.y, dir.x);
    float z = max(cq.w, 1e-3);
    float focal = abs(SoRow(1).y) * half_.y;
    float taper = lerp(1.0, g_k3.z, saturate(g_viewIn[q].w) * saturate(g_viewIn[q].w));   // thinner toward the tip
    float wpx = g_k2.z * taper * focal / z;                // the hair's width in pixels
    float halfE = max(0.5 * wpx, 0.75);                    // the ribbon: at least 1.5 px wide (smooth edge)
    float side = c.y ? 1.0 : -1.0;
    float4 pos = cq;
    pos.xy += perp * side * halfE / half_ * cq.w;
    uint word = asuint(g_point[q].w);
    uint sid = word & ((1u << kStrandBits) - 1u);
    uint4 st = g_strand[sid];
    float3 p0, e1, e2, T, B, N;
    RootFrame(min(st.x, g_n.y - 1), p0, e1, e2, T, B, N);
    float2 bary = float2(asfloat(st.y), asfloat(st.z));
    uint tri = min(st.x, g_n.y - 1);
    StrandV o;
    o.pos = pos;
    o.view = g_viewIn[q].xyz;
    o.t = g_viewIn[q].w;
    o.across = side;
    float3 tan = g_viewIn[p + 1].xyz - g_viewIn[p].xyz;
    o.tangent = dot(tan, tan) > 1e-14 ? normalize(tan) : N;
    o.normal = N;
    o.uv = SoUv(tri, 0) + (SoUv(tri, 1) - SoUv(tri, 0)) * bary.x + (SoUv(tri, 2) - SoUv(tri, 0)) * bary.y;
    o.strand = sid;
    o.type = st.w & 3u;
    o.lock = st.w >> 2;
    o.peak = min(wpx / halfE, 1.0);                        // tent profile: integral across = the hair's width
    return o;
}

float Sq(float x) { return x * x; }

// the lab's lobe shape: smooth cut-off where the half vector passes the strand, sin^n around it
float Lobe(float3 t, float3 H, float n)
{
    float th = dot(t, H);
    float a = saturate(th + 1.0);
    return a * a * (3.0 - 2.0 * a) * pow(saturate(1.0 - th * th), 0.5 * n);
}

float4 ps_strand(StrandV i) : SV_Target
{
    int2 px = int2(i.pos.xy);
    float zbg = ViewZ(g_depth.Load(int3(px, 0)));
    if (i.view.z > zbg + g_k2.w)
    {
        discard;   // behind the frame (the head, the collar)
    }
    float a = StrandOpacity(i.t, i.type) * i.peak * saturate(1.0 - abs(i.across));
    if (a <= 1e-4)
    {
        discard;
    }
    float3 L = normalize(g_sun.xyz);
    float3 P = i.view, T = i.tangent, N = i.normal;
    float3 V = -normalize(P);
    float3 H = normalize(L + V);
    float rnd = Rand01(i.strand, 0u), rnd2 = Rand01(i.strand, 1u);
    float3 albedo = g_hairTex.SampleLevel(g_linear, i.uv, 0).rgb;
    float shift = g_shiftTex.SampleLevel(g_linear, i.uv, 0).x * 2.0 - 1.0;
    float specMask = clamp(g_srmTex.SampleLevel(g_linear, i.uv, 0).x / max(g_k4.x, 1e-3), 0.0, 2.0);   // relative to its mean
    float rndLock = Rand01(i.lock, 2u), rndLock2 = Rand01(i.lock, 3u);
    albedo *= (1.0 - 0.5 * g_k3.w) + g_k3.w * rndLock;               // each lock its own shade
    albedo *= (1.0 - 0.5 * kAlbedoVary) + kAlbedoVary * rnd;
    albedo *= g_k1.w + (g_k2.x - g_k1.w) * i.t;                     // roots a little darker, tips lighter
    float glint = (kLockGlint * (rndLock2 - 0.5) + (1.0 - kLockGlint) * (rnd2 - 0.5)) * g_k2.y;
    float3 tR = normalize(T + (shift * kShiftScale + glint + kROffset) * N);
    float3 tTrt = normalize(T + (shift * kShiftScale + glint + kTrtOffset) * N);
    float tl = dot(T, L);
    float sinTl = sqrt(saturate(1.0 - tl * tl));
    float nl = dot(N, L);
    float diffuse = sinTl * saturate(nl * 0.5 + 0.5);
    float R = g_k0.w * Lobe(tR, H, g_k1.x);
    float3 TRT = g_k1.y * Lobe(tTrt, H, g_k1.x / kTrtWiden) * albedo * (0.4 + kTrtVary * rnd);
    float back = saturate(-dot(V, L));
    float sinI = clamp(dot(T, L), -1.0, 1.0), sinO = clamp(dot(T, V), -1.0, 1.0);
    float thetaH = 0.5 * (asin(sinI) + asin(sinO));
    float mTt = exp(-0.5 * Sq((thetaH - kTtShift) / kTtWidth));
    float3 Lp = L - T * sinI, Vp = V - T * sinO;   // across the strand
    float cosPhi = dot(Lp, Vp) * rsqrt(max(dot(Lp, Lp) * dot(Vp, Vp), 1e-8));
    float nTt = exp(-0.5 * Sq((kPi - acos(clamp(cosPhi, -1.0, 1.0))) / kTtSpread));
    float3 TT = mTt * nTt * sqrt(saturate(albedo)) * kTtGain;
    float opFront = OpacityToSun(P);
    float shadow = exp(-g_k0.y * opFront);
    float3 amb = g_ambient.Load(int3(px, 0)).rgb;
    float ao = (1.0 - g_k0.z) + g_k0.z * exp(-kAoShadow * g_k0.y * opFront);
    // macro shadowing (the head, the world): the skin right under the strand lit by the sun or not; hair hanging free
    // takes its own card normal instead
    float sunSkin = dot(max(g_lightD.Load(int3(px, 0)).rgb - amb, 0.0), kLum) / max(g_sunRgb.w, 1e-6);
    float gateSkin = saturate(sunSkin * kSkinGateGain + kSkinGateBias);
    float nearSkin = saturate(1.0 - (zbg - P.z) / g_k3.x);
    float gate = nearSkin * gateSkin + (1.0 - nearSkin) * saturate(nl * 0.5 + 0.5);
    float ttGate = (1.0 - nearSkin) * saturate(1.0 + nl * 1.5) + nearSkin * saturate(1.0 + nl * 3.0);
    float3 sun = g_sunRgb.rgb;
    float3 ms = g_k1.z * albedo * sun * max(gate, 0.5 * ttGate * back) * exp(-kMsShadow * g_k0.y * opFront);
    float3 cAmb = albedo * amb * ao;
    float3 cSun = albedo * sun * diffuse * shadow * gate;
    float3 cShine = sun * shadow * gate * specMask * (R + TRT);
    float3 cTt = sun * TT * ttGate * pow(shadow, kTtShadowPow);
    float3 C = cAmb + cSun + ms + cShine + cTt;
    int term = (int)g_k4.y;
    C = term == 1 ? cAmb : term == 2 ? cSun : term == 3 ? cShine : term == 4 ? cTt : term == 5 ? ms : C;
    C = max(C, 0.0);
    return float4(C * a, a);   // premultiplied, "over" blending
}

// ---------------------------------------------------------------- cs_skin
RWTexture2D<float> g_skinOut : register(u0);         // hair opacity toward the sun at the frame's own surface

[numthreads(8, 8, 1)]
void cs_skin(uint3 id : SV_DispatchThreadID)
{
    if (id.x >= (uint)g_scr.x || id.y >= (uint)g_scr.y)
    {
        return;
    }
    float depth = g_depth.Load(int3(id.xy, 0));
    float z = ViewZ(depth);
    if (z > 1e8)
    {
        g_skinOut[id.xy] = 0.0;
        return;
    }
    float2 ndc = float2((id.x + 0.5) * g_scr.z * 2.0 - 1.0, 1.0 - (id.y + 0.5) * g_scr.w * 2.0);
    float4 r0 = SoRow(0), r1 = SoRow(1);
    float3 P = float3((ndc.x * z - r0.z * z - r0.w) / r0.x, (ndc.y * z - r1.z * z - r1.w) / r1.y, z);
    g_skinOut[id.xy] = OpacityToSun(P);
}
