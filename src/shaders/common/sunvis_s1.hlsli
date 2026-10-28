#ifndef MGSVCS_SUNVIS_S1_HLSLI
#define MGSVCS_SUNVIS_S1_HLSLI

// ADR-0056 S1: the cached far sun map, the lookup (analysis/adr0056_s1.md; traced by rt_s1_cs.hlsl, bound by mgsvcs_rt_s1.h round
// our sun draws at b11 / t18). Two sun-space levels (0.5 m and 2 m texels, 2048 x 2048, stored toroidally): each texel holds the
// height along the light of the first caster above it (code 0 = none). A point is shaded by a caster when one lies above it in
// its texel; a 4 x 4 texel tent filter gives soft, stable edges. Answers nothing outside both windows (the caller keeps the far
// rays there). No screen sampling and no history: the same answer from any view.
#ifndef SUNVIS_S1_CB
#define SUNVIS_S1_CB b11
#endif
#ifndef SUNVIS_S1_TEX
#define SUNVIS_S1_TEX t18
#endif

cbuffer cMgsvcsSunCache : register(SUNVIS_S1_CB)
{
    float4 g_s1X[2];   // per level: xyz = sun-space X axis (world), w = texel size (m)
    float4 g_s1Y[2];   // xyz = Y axis, w = the height along the light of code 0x20000000 (m, world)
    float4 g_s1L[2];   // xyz = toward the light, w = its slot (0..3: rows slot x n of the texture)
    float4 g_s1W[2];   // x, y = the window's first texel (world texel index), z = texels per side, w = margin (texels)
    float4 g_s1P;      // x = 1 live, y = depth bias (m), z = normal offset (texels)
};
Texture2D<uint4> g_s1Tex : register(SUNVIS_S1_TEX);   // 4 texels per texel along X

// a mod n for any sign (n a power of two: 2048)
int S1PosMod(int a, int n)
{
    return a & (n - 1);
}

// a texel's caster height above the reference, 1/64 m (exact in float), or -1e9 when it has none
float S1Rel(uint k, int iu, int iv)
{
    const int n = (int)g_s1W[k].z;
    const int cu = S1PosMod(iu, n);
    const int row = S1PosMod(iv, n) + (int)g_s1L[k].w * n;
    const uint4 t = g_s1Tex.Load(int3(cu >> 2, row, 0));
    const uint q = cu & 3;
    const uint c = (q == 0u ? t.x : (q == 1u ? t.y : (q == 2u ? t.z : t.w))) & 0x3fffffffu;
    return c == 0u ? -1e9 : (float)((int)c - 0x20000000);
}

// one level: the sun seen past the casters at world point pW (normal nW); inside = the point lies on the level's usable window,
// edge = 0 at its border .. 1 from 6 % of its width inwards
float S1LevelVis(uint k, float3 pW, float3 nW, out bool inside, out float edge)
{
    inside = false;
    edge = 0.0;
    const float cell = g_s1X[k].w;
    const float3 p = pW + nW * (g_s1P.z * cell);
    const float u = dot(p, g_s1X[k].xyz) / cell - 0.5;
    const float v = dot(p, g_s1Y[k].xyz) / cell - 0.5;
    const float n = g_s1W[k].z;
    const float lo = g_s1W[k].w + 2.0;
    const float hi = n - g_s1W[k].w - 3.0;
    const float fu = u - g_s1W[k].x;
    const float fv = v - g_s1W[k].y;
    if (fu < lo || fv < lo || fu > hi || fv > hi)
    {
        return 1.0;
    }
    inside = true;
    edge = saturate(min(min(fu - lo, fv - lo), min(hi - fu, hi - fv)) / (n * 0.06));
    // the receiver's height above the reference (1/64 m) plus the bias: casters above that shade it
    const float recv = (dot(p, g_s1L[k].xyz) - g_s1Y[k].w + g_s1P.y + 0.5 * cell) * 64.0;
    const int iu = (int)floor(u);
    const int iv = (int)floor(v);
    const float tu = u - iu;
    const float tv = v - iv;
    float lit = 0.0;
    float ws = 0.0;
    [unroll]
    for (int oy = -1; oy <= 2; ++oy)
    {
        const float wy = max(0.0, 1.5 - abs(oy - tv));
        [unroll]
        for (int ox = -1; ox <= 2; ++ox)
        {
            const float w = max(0.0, 1.5 - abs(ox - tu)) * wy;
            if (w > 0.0)
            {
                lit += S1Rel(k, iu + ox, iv + oy) <= recv ? w : 0.0;
                ws += w;
            }
        }
    }
    return ws > 0.0 ? lit / ws : 1.0;
}

// the finer level where it holds the point, blended into the coarser near its edge; ok = false outside both (no answer)
float SunCacheVis(float3 pW, float3 nW, out bool ok)
{
    ok = false;
    if (g_s1P.x < 0.5)
    {
        return 1.0;
    }
    bool in0, in1;
    float e0, e1;
    const float v0 = S1LevelVis(0, pW, nW, in0, e0);
    if (in0 && e0 >= 1.0)
    {
        ok = true;
        return v0;
    }
    const float v1 = S1LevelVis(1, pW, nW, in1, e1);
    if (in0)
    {
        ok = true;
        return in1 ? lerp(v1, v0, e0) : v0;
    }
    ok = in1;
    return in1 ? v1 : 1.0;
}

#endif
