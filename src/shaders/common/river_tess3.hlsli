#ifndef MGSVCS_RIVER_TESS3_HLSLI
#define MGSVCS_RIVER_TESS3_HLSLI

// GAME_BUILD: 1.0.15.4
// River v3 (ADR-0037) domain shader: displaces Fox's tessellated river surface from the steady-flow solution and
// tilts its tangent frame; the output is Fox's river VS signature, so Fox's own pixel shader runs unchanged.
// The hull shader (water_river_tess_hs.hlsl) is the v2 one: same control point, same tessellation factors.
//
// Surface height = Bernoulli offset (the surface dips where the flow speeds up past rocks and bulges where it stalls,
// from river_sim_cs.hlsl) + flow-aligned chop whose strength follows the Froude number (rapids rough, pools glassy)
// and whose wavelength follows the stationary-wave relation 2 pi u^2 / g.

#include "river_common.hlsli"

struct RiverCP
{
    float4 color : COLOR0;
    float4 pos : SV_Position;     // clip space
    float2 uv0 : TEXCOORD0;
    float2 uv1 : TEXCOORD5;
    float3 t1 : TEXCOORD1;        // z = view distance (clip w)
    float4 t2 : TEXCOORD2;        // cascade-0 shadow position
    float4 t3 : TEXCOORD3;
    float3 world : TEXCOORD4;     // world position
    float3 tbn0 : TEXCOORD6;
    float3 tbn1 : TEXCOORD7;
    float3 tbn2 : TEXCOORD8;
};

struct RiverPC
{
    float edge[3] : SV_TessFactor;
    float inside : SV_InsideTessFactor;
};

Texture2D<float4> g_r3Flow : register(t1);   // xy velocity (m/s), z Bernoulli surface offset (m), w Froude
Texture2D<float> g_r3Bed : register(t2);     // terrain height (m)
Texture2D<float4> g_r3Geom : register(t3);   // x depth (0 = not fluid), y kind, zw authored flow

#define R3_TESS_MAX_DIST 50.0
#define R3_FADE_START 25.0

float4 ViewOf(float3 p)
{
    float4 q = float4(p, 1.0);
    return float4(dot(g_view[0], q), dot(g_view[1], q), dot(g_view[2], q), dot(g_view[3], q));
}

float4 ClipOf(float3 p)
{
    float4 v = ViewOf(p);
    return float4(dot(g_proj[0], v), dot(g_proj[1], v), dot(g_proj[2], v), dot(g_proj[3], v));
}

float3 Hash33(float3 p)
{
    p = frac(p * float3(0.1031, 0.1030, 0.0973));
    p += dot(p, p.yxz + 33.33);
    return frac((p.xxy + p.yxx) * p.zyx) * 2.0 - 1.0;
}

float GradNoise(float3 p)
{
    float3 i = floor(p);
    float3 f = frac(p);
    float3 u = f * f * f * (f * (f * 6.0 - 15.0) + 10.0);
    float n000 = dot(Hash33(i + float3(0, 0, 0)), f - float3(0, 0, 0));
    float n100 = dot(Hash33(i + float3(1, 0, 0)), f - float3(1, 0, 0));
    float n010 = dot(Hash33(i + float3(0, 1, 0)), f - float3(0, 1, 0));
    float n110 = dot(Hash33(i + float3(1, 1, 0)), f - float3(1, 1, 0));
    float n001 = dot(Hash33(i + float3(0, 0, 1)), f - float3(0, 0, 1));
    float n101 = dot(Hash33(i + float3(1, 0, 1)), f - float3(1, 0, 1));
    float n011 = dot(Hash33(i + float3(0, 1, 1)), f - float3(0, 1, 1));
    float n111 = dot(Hash33(i + float3(1, 1, 1)), f - float3(1, 1, 1));
    return lerp(lerp(lerp(n000, n100, u.x), lerp(n010, n110, u.x), u.y),
                lerp(lerp(n001, n101, u.x), lerp(n011, n111, u.x), u.y), u.z);
}

// Chop pattern (three octaves, slowly evolving), cells of about 2.4 / 1.0 / 0.45 units.
float R3Pattern(float2 xz, float t)
{
    return GradNoise(float3(xz / 2.4, t * 0.30)) * 0.60 +
           GradNoise(float3(xz / 1.0, t * 0.55 + 7.1)) * 0.28 +
           GradNoise(float3(xz / 0.45, t * 0.90 + 3.3)) * 0.12;
}

#define R3_PERIOD 1.6

// The pattern carried downstream by the local flow with two staggered phases (Vlachos flow maps), variance-preserving.
// lambda = wanted crest spacing (m): the pattern is scaled so its main octave has that wavelength.
float R3Chop(float2 xz, float t, float2 flow, float lambda)
{
    float k = lambda / 4.8;
    float ph0 = frac(t / R3_PERIOD);
    float ph1 = frac(t / R3_PERIOD + 0.5);
    float wA = 1.0 - abs(1.0 - 2.0 * ph0);
    float wB = 1.0 - wA;
    float hA = R3Pattern((xz - flow * (ph0 * R3_PERIOD)) / k, t);
    float hB = R3Pattern((xz - flow * (ph1 * R3_PERIOD)) / k + 17.3, t);
    return (hA * wA + hB * wB) * rsqrt(max(wA * wA + wB * wB, 1e-4));
}

float4 R3Load(Texture2D<float4> tex, int2 c, int2 lo)
{
    return InWindow(c, lo) ? tex.Load(int3(TexelOf(c), 0)) : float4(0.0, 0.0, 0.0, 0.0);
}

float4 R3Bilinear(Texture2D<float4> tex, float2 xz, int2 lo)
{
    float2 p = xz / r0.x - 0.5;
    int2 i = int2(floor(p));
    float2 f = p - float2(i);
    float4 a = R3Load(tex, i, lo);
    float4 b = R3Load(tex, i + int2(1, 0), lo);
    float4 c = R3Load(tex, i + int2(0, 1), lo);
    float4 d = R3Load(tex, i + int2(1, 1), lo);
    return lerp(lerp(a, b, f.x), lerp(c, d, f.x), f.y);
}

RiverCP RiverDomain3(RiverPC pc, float3 b, const OutputPatch<RiverCP, 3> p)
{
    RiverCP o;
#define BARY(f) (p[0].f * b.x + p[1].f * b.y + p[2].f * b.z)
    o.color = BARY(color);
    o.uv0 = BARY(uv0);
    o.uv1 = BARY(uv1);
    o.t1 = BARY(t1);
    o.t2 = BARY(t2);
    o.t3 = BARY(t3);
    o.tbn0 = BARY(tbn0);
    o.tbn1 = BARY(tbn1);
    o.tbn2 = BARY(tbn2);
    float3 wp = BARY(world);
    float4 clip0 = BARY(pos);
#undef BARY
    float3 n = normalize(o.tbn2);
    float dist = clip0.w;   // view depth (Fox's own)
    float flat = saturate((n.y - 0.6) * 5.0);
    float fade = saturate(1.0 - (dist - R3_FADE_START) / (R3_TESS_MAX_DIST - R3_FADE_START)) * flat;
    int2 lo = WinLo();
    int2 c = int2(floor(wp.xz / r0.x));
    bool have = r4.x > 0.5 && InWindow(c, lo);
    float h = 0.0;
    float2 grad = float2(0.0, 0.0);
    if (have && fade > 0.0)
    {
        float4 f = R3Bilinear(g_r3Flow, wp.xz, lo);
        float sp = length(f.xy);
        float lambda = clamp(6.2832 * sp * sp / r0.y, 0.45, 3.0);
        float amp = r4.y * smoothstep(0.3, 1.0, f.w);
        float t = r4.w;
        float e = 0.25;   // half a cell
        float hx = R3Bilinear(g_r3Flow, wp.xz + float2(e, 0.0), lo).z;
        float hz = R3Bilinear(g_r3Flow, wp.xz + float2(0.0, e), lo).z;
        float hc = 0.0, hcx = 0.0, hcz = 0.0;
        if (amp > 0.0)
        {
            hc = R3Chop(wp.xz, t, f.xy, lambda) * amp;
            hcx = R3Chop(wp.xz + float2(e, 0.0), t, f.xy, lambda) * amp;
            hcz = R3Chop(wp.xz + float2(0.0, e), t, f.xy, lambda) * amp;
        }
        float h0 = f.z + hc;
        float k = r5.z * fade;
        h = h0 * k;
        grad = float2((hx + hcx) - h0, (hz + hcz) - h0) / e * k;
    }
    if (h != 0.0 || any(grad != 0.0))
    {
        float3 disp = n * h;
        // shading: tilt Fox's tangent frame to the displaced surface (its PS lights through it)
        float3 n2 = normalize(n - float3(grad.x, 0.0, grad.y));
        float3 axis = cross(n, n2);
        float s = length(axis);
        if (s > 1e-5)
        {
            float cs = dot(n, n2);
            axis /= s;
            // Rodrigues rotation of each frame vector (keeps their lengths)
            o.tbn0 = o.tbn0 * cs + cross(axis, o.tbn0) * s + axis * dot(axis, o.tbn0) * (1.0 - cs);
            o.tbn1 = o.tbn1 * cs + cross(axis, o.tbn1) * s + axis * dot(axis, o.tbn1) * (1.0 - cs);
            o.tbn2 = o.tbn2 * cs + cross(axis, o.tbn2) * s + axis * dot(axis, o.tbn2) * (1.0 - cs);
        }
        wp += disp;
        float4 clip = ClipOf(wp);
        float4 clipRest = ClipOf(wp - disp);
        // keep Fox's own interpolated values where nothing moved; shift the position-dependent ones
        o.pos = clip0 + (clip - clipRest);
        o.t1.z += clip.w - clipRest.w;
    }
    else
    {
        o.pos = clip0;
    }
    o.world = wp;
    return o;
}

#endif
