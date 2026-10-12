// River v3 surface map (ADR-0037): everything the river pixel shader needs about the surface, prepared once per frame on the fine
// grid (512 x 512 cells of 0.25 m) so the pixel shader does ONE hardware-filtered fetch instead of dozens of manual loads:
//   x, y = tilt of the surface, already scaled (dimensionless): the macro shape (Bernoulli dip / bulge at rocks, the bow at the legs)
//          x r7.w "surface deformation", plus the waves (ripples from bodies, wakes) x r10.y "ripples", their own strength;
//   z = water fraction (0 on banks / obstacles), w = foam amount.
// Standing waves at rocks (ADR-0037 amendment 15): the V and the hump that river_stand_cs.hlsl laid on the fine grid (t10, weighted
// average of the emitters there) are differentiated with the waves and added x r10.w (0 = off: not read at all).
// Smooth contours (human 2026-10-09: "when they contour a rock it could be smoother and more natural"): the Bernoulli field lives on
// 0.5 m cells, and its slope from bilinear values steps from cell to cell, which drew the faceted outline of the grid around rocks.
// Its gradient now comes from a cubic B-spline over 4 x 4 cells (continuous slope and curvature), and the fine wave / bow fields are
// differentiated with a 3 x 3 Sobel kernel (smoothed across the 0.25 m cells) instead of a bare central difference.
// Toroidal like everything else: texel = fine cell & 511, uv = world xz / 128 with a wrap sampler.
#define RIVER_NO_TERRAIN
#define RIVER_NO_MAP
#include "river_common.hlsli"

#define FN 512
#define FMASK 511

Texture2D<float4> g_geomIn : register(t2);   // 256^2: x depth, y kind
Texture2D<float4> g_flowIn : register(t6);   // 256^2: xy velocity, z Bernoulli, w Froude
Texture2D<float4> g_waveIn : register(t7);   // 512^2: x height
Texture2D<float> g_foamIn : register(t8);    // 256^2
Texture2D<float> g_bowIn : register(t9);     // 512^2: steady bow height around waterline contact (river_wave_cs)
Texture2D<float2> g_wakeIn : register(t11);   // 512^2: wakes (river_wake_cs.hlsl), x height (m)
Texture2D<int> g_standIn : register(t10);   // 512 x 1024: rows 0-511 weight x height, rows 512-1023 weight (fixed point)
RWTexture2D<float4> g_surfOut : register(u0);

static const float kFineCell = 0.25;

float4 CoarseAt(Texture2D<float4> tex, int2 c, int2 lo)
{
    return InWindow(c, lo) ? tex.Load(int3(TexelOf(c), 0)) : float4(0.0, 0.0, 0.0, 0.0);
}

// bilinear fetch of a coarse (0.5 m) texture at a world position, window aware
float4 CoarseBilinear(Texture2D<float4> tex, float2 xz, int2 lo)
{
    float2 p = xz / r0.x - 0.5;
    int2 i = int2(floor(p));
    float2 f = p - float2(i);
    return lerp(lerp(CoarseAt(tex, i, lo), CoarseAt(tex, i + int2(1, 0), lo), f.x),
                lerp(CoarseAt(tex, i + int2(0, 1), lo), CoarseAt(tex, i + int2(1, 1), lo), f.x), f.y);
}

float WaterAt(int2 c, int2 lo)
{
    return (InWindow(c, lo) && g_geomIn.Load(int3(TexelOf(c), 0)).y == KIND_WATER) ? 1.0 : 0.0;
}

float FoamAt(int2 c, int2 lo)
{
    return InWindow(c, lo) ? g_foamIn.Load(int3(TexelOf(c), 0)) : 0.0;
}

// 1D cubic B-spline weights (w) and their derivatives (d) at fraction f
void BSpline(float f, out float4 w, out float4 d)
{
    float g = 1.0 - f;
    float f2 = f * f;
    w = float4(g * g * g, 3.0 * f2 * f - 6.0 * f2 + 4.0, -3.0 * f2 * f + 3.0 * f2 + 3.0 * f + 1.0, f2 * f) / 6.0;
    d = float4(-0.5 * g * g, 1.5 * f2 - 2.0 * f, -1.5 * f2 + f + 0.5, 0.5 * f2);
}

// gradient (per metre) of the solved flow's Bernoulli height at a world position: cubic B-spline over 4 x 4 coarse cells
float2 BernoulliGrad(float2 xz, int2 lo)
{
    float2 p = xz / r0.x - 0.5;
    int2 i = int2(floor(p));
    float2 f = p - float2(i);
    float4 wx, dx, wz, dz;
    BSpline(f.x, wx, dx);
    BSpline(f.y, wz, dz);
    float2 g = 0.0;
    [unroll]
    for (int b = 0; b < 4; ++b)
    {
        float4 row = float4(CoarseAt(g_flowIn, i + int2(-1, b - 1), lo).z, CoarseAt(g_flowIn, i + int2(0, b - 1), lo).z,
                            CoarseAt(g_flowIn, i + int2(1, b - 1), lo).z, CoarseAt(g_flowIn, i + int2(2, b - 1), lo).z);
        g += float2(dot(dx, row) * wz[b], dot(wx, row) * dz[b]);
    }
    return g / r0.x;
}

// fine fields (0.25 m): the waves and the steady bow at the contact, x = waves, y = bow
float2 FineAt(int2 cf, int2 loF)
{
    int2 d = cf - loF;
    if (any(d < 0) || any(d >= FN))
    {
        return 0.0;
    }
    uint2 tx = uint2(cf & FMASK);
    return float2(g_waveIn.Load(int3(tx, 0)).x, g_bowIn.Load(int3(tx, 0)));
}

// wake height (m) on the fine grid (the V behind rocks and legs)
float WakeAt(int2 cf, int2 loF)
{
    int2 d = cf - loF;
    if (any(d < 0) || any(d >= FN))
    {
        return 0.0;
    }
    return g_wakeIn.Load(int3(uint2(cf & FMASK), 0)).x;
}

// standing waves at rocks (m) on the fine grid: weighted average of the emitters covering the cell
float StandAt(int2 cf, int2 loF)
{
    int2 d = cf - loF;
    if (any(d < 0) || any(d >= FN))
    {
        return 0.0;
    }
    uint2 tx = uint2(cf & FMASK);
    float v = float(g_standIn.Load(int3(tx, 0))) / 100000.0;
    float w = float(g_standIn.Load(int3(tx + uint2(0, FN), 0))) / 10000.0;
    return v / max(w, 1.0);
}

[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
    int2 t = int2(id.xy);
    int2 lo = WinLo();
    int2 loF = lo * 2;
    int2 c = loF + ((t - loF) & FMASK);
    float2 xz = (float2(c) + 0.5) * kFineCell;
    float2 pw = xz / r0.x - 0.5;
    int2 iw = int2(floor(pw));
    float2 fw = pw - float2(iw);
    float wf = lerp(lerp(WaterAt(iw, lo), WaterAt(iw + int2(1, 0), lo), fw.x), lerp(WaterAt(iw + int2(0, 1), lo), WaterAt(iw + int2(1, 1), lo), fw.x), fw.y);
    float2 slope = float2(0.0, 0.0);
    if (wf > 0.0)
    {
        // Sobel over the 3 x 3 fine cells: x = waves, y = bow (each sample carries both)
        float2 s00 = FineAt(c + int2(-1, -1), loF), s10 = FineAt(c + int2(0, -1), loF), s20 = FineAt(c + int2(1, -1), loF);
        float2 s01 = FineAt(c + int2(-1, 0), loF), s21 = FineAt(c + int2(1, 0), loF);
        float2 s02 = FineAt(c + int2(-1, 1), loF), s12 = FineAt(c + int2(0, 1), loF), s22 = FineAt(c + int2(1, 1), loF);
        float2 gx = ((s20 + 2.0 * s21 + s22) - (s00 + 2.0 * s01 + s02)) / (8.0 * kFineCell);
        float2 gz = ((s02 + 2.0 * s12 + s22) - (s00 + 2.0 * s10 + s20)) / (8.0 * kFineCell);
        float2 macro = BernoulliGrad(xz, lo) + float2(gx.y, gz.y);
        slope = macro * r7.w + float2(gx.x, gz.x) * r10.y;
        if (r10.w > 0.0)
        {
            float t00 = StandAt(c + int2(-1, -1), loF), t10 = StandAt(c + int2(0, -1), loF), t20 = StandAt(c + int2(1, -1), loF);
            float t01 = StandAt(c + int2(-1, 0), loF), t21 = StandAt(c + int2(1, 0), loF);
            float t02 = StandAt(c + int2(-1, 1), loF), t12 = StandAt(c + int2(0, 1), loF), t22 = StandAt(c + int2(1, 1), loF);
            float2 sg = float2((t20 + 2.0 * t21 + t22) - (t00 + 2.0 * t01 + t02), (t02 + 2.0 * t12 + t22) - (t00 + 2.0 * t10 + t20)) / (8.0 * kFineCell);
            slope += sg * r10.w;
        }
        if (r12.z > 0.0)
        {
            // wakes (ADR-0037 amendment 18): the V the wake simulation draws behind rocks and legs
            float k00 = WakeAt(c + int2(-1, -1), loF), k10 = WakeAt(c + int2(0, -1), loF), k20 = WakeAt(c + int2(1, -1), loF);
            float k01 = WakeAt(c + int2(-1, 0), loF), k21 = WakeAt(c + int2(1, 0), loF);
            float k02 = WakeAt(c + int2(-1, 1), loF), k12 = WakeAt(c + int2(0, 1), loF), k22 = WakeAt(c + int2(1, 1), loF);
            float2 kg = float2((k20 + 2.0 * k21 + k22) - (k00 + 2.0 * k01 + k02), (k02 + 2.0 * k12 + k22) - (k00 + 2.0 * k10 + k20)) / (8.0 * kFineCell);
            slope += kg * r12.z;
        }
    }
    float foam = lerp(lerp(FoamAt(iw, lo), FoamAt(iw + int2(1, 0), lo), fw.x), lerp(FoamAt(iw + int2(0, 1), lo), FoamAt(iw + int2(1, 1), lo), fw.x), fw.y);
    g_surfOut[id.xy] = float4(slope, wf, foam);
}
