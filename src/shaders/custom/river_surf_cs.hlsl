// River v3 surface map (ADR-0037): everything the river pixel shader needs about the surface, prepared once per frame on the fine
// grid (512 x 512 cells of 0.25 m) so the pixel shader does ONE hardware-filtered fetch instead of dozens of manual loads:
//   x, y = tilt of the surface (slope of Bernoulli dip + wave height + bow at legs, dimensionless), z = water fraction (0 on banks / obstacles),
//   w = foam amount.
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

// macro height at a world position: the Bernoulli dip / bulge of the solved flow (where there is water) + the wave field
float HeightAt(float2 xz, int2 lo, int2 loF)
{
    float2 p = xz / r0.x - 0.5;
    int2 i = int2(floor(p));
    float2 f = p - float2(i);
    float bern = lerp(lerp(CoarseAt(g_flowIn, i, lo).z, CoarseAt(g_flowIn, i + int2(1, 0), lo).z, f.x),
                      lerp(CoarseAt(g_flowIn, i + int2(0, 1), lo).z, CoarseAt(g_flowIn, i + int2(1, 1), lo).z, f.x), f.y);
    int2 cf = int2(floor(xz / kFineCell));
    float w = 0.0;
    int2 d = cf - loF;
    if (all(d >= 0) && all(d < FN))
    {
        w = g_waveIn.Load(int3(uint2(cf & FMASK), 0)).x + g_bowIn.Load(int3(uint2(cf & FMASK), 0));
    }
    return bern + w;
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
        const float e = kFineCell;
        slope = float2(HeightAt(xz + float2(e, 0.0), lo, loF) - HeightAt(xz - float2(e, 0.0), lo, loF),
                       HeightAt(xz + float2(0.0, e), lo, loF) - HeightAt(xz - float2(0.0, e), lo, loF)) / (2.0 * e);
    }
    float foam = lerp(lerp(FoamAt(iw, lo), FoamAt(iw + int2(1, 0), lo), fw.x), lerp(FoamAt(iw + int2(0, 1), lo), FoamAt(iw + int2(1, 1), lo), fw.x), fw.y);
    g_surfOut[id.xy] = float4(slope, wf, foam);
}
