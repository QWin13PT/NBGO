// ADR-0063 H1: the HUMAN eye adaptation's light meter (plugin: mgsvcs_eye.h). Right after the lighting combine draw, on a
// grid of cells over its target (default 128 x 72, 4 points a cell): the scene light the eye sees, before any exposure, into a
// weighted log2 histogram the CPU reads back (percentiles, log-average, adaptation and the exposure happen there).
//   light   the combine target's alpha is Fox's own meter input, a = sqrt(L / 32) (L / 32 x sqrt(512) below 1 / 512), L =
//           the luminance of the exposed HDR picture after fog, before our eye factor and the tone curve; L / Fox's exposure
//           (cPSScene[23].z of this frame, from the CPU copy) = the light in Fox units (1.29 cd/m^2 each, ADR-0063 H0)
//   cell    the log-average of its 4 points (a plain average would read ~0.08 stop high, offline check); a point at alpha 0
//           counts as 0.2 of the target's first step (below it nothing is known; it must not land 14 stops down)
//   weight  centre-weighted like H0's meter: 0.2 + Gaussian, sigma 0.3 of the width, in pixels from the centre
//   sky     cells whose 4 points are all sky (depth 0) are left out (the game's sky level is art, H0); counted apart
// Bins: 4 a stop from 2^-14 (128 bins, 32 stops; darker and brighter land in the end bins), weight x 256 as integers.
// u0 (raw, 132 uints): [0..127] bins, [128] cells with surface, [129] sky cells. Cleared by the plugin before the dispatch.

Texture2D<float4> g_combineOut : register(t0);   // the combine's target (any 4-channel view; only alpha is read)
Texture2D<float> g_depth : register(t1);         // the combine's depth (t11), 0 = sky
RWByteAddressBuffer g_hist : register(u0);

cbuffer cEyeMeter : register(b12)
{
    float4 g_e0;   // x 1 / Fox's exposure, y grid width, z grid height, w log2 of the first bin's lower edge
    float4 g_e1;   // x bins per stop, y Gaussian sigma (share of the width), z weight floor, w unused
};

static const uint kBins = 128;

groupshared uint gs_hist[kBins];
groupshared uint gs_kept;
groupshared uint gs_sky;

float combine_light(float a)
{
    // inverse of the combine's alpha = lum x rsqrt(max(lum, 1 / 512)), lum = L / 32
    float lum = a >= 0.0441942 ? a * a : a * (1.0 / 22.627417);
    return 32.0 * lum;
}

[numthreads(16, 8, 1)]
void main(uint3 id : SV_DispatchThreadID, uint gi : SV_GroupIndex)
{
    gs_hist[gi] = 0;   // 128 threads: one bin each
    if (gi == 0)
    {
        gs_kept = 0;
        gs_sky = 0;
    }
    GroupMemoryBarrierWithGroupSync();

    uint ow, oh, dw, dh;
    g_combineOut.GetDimensions(ow, oh);
    g_depth.GetDimensions(dw, dh);
    const float2 grid = g_e0.yz;
    if (id.x < (uint)grid.x && id.y < (uint)grid.y)
    {
        float sum = 0.0;
        float n = 0.0;
        [unroll]
        for (int k = 0; k < 4; ++k)
        {
            float2 uv = (float2(id.xy) + float2((k & 1) ? 0.75 : 0.25, (k & 2) ? 0.75 : 0.25)) / grid;
            int2 pd = min(int2(uv * float2(dw, dh)), int2(dw, dh) - 1);
            if (g_depth.Load(int3(pd, 0)) > 0.0)
            {
                int2 po = min(int2(uv * float2(ow, oh)), int2(ow, oh) - 1);
                sum += log2(combine_light(max(g_combineOut.Load(int3(po, 0)).a, 0.2 / 255.0)) * g_e0.x);
                n += 1.0;
            }
        }
        if (n > 0.0)
        {
            float2 c = (float2(id.xy) + 0.5) / grid;
            float2 d = (c - 0.5) * float2(ow, oh);
            float s = g_e1.y * (float)ow;
            float w = g_e1.z + exp(-dot(d, d) / (2.0 * s * s));
            float l2 = sum / n;
            int bin = clamp((int)floor((l2 - g_e0.w) * g_e1.x), 0, (int)kBins - 1);
            InterlockedAdd(gs_hist[bin], (uint)(w * 256.0 + 0.5));
            InterlockedAdd(gs_kept, 1);
        }
        else
        {
            InterlockedAdd(gs_sky, 1);
        }
    }
    GroupMemoryBarrierWithGroupSync();
    if (gs_hist[gi] != 0)
    {
        g_hist.InterlockedAdd(gi * 4, gs_hist[gi]);
    }
    if (gi == 0)
    {
        g_hist.InterlockedAdd(kBins * 4, gs_kept);
        g_hist.InterlockedAdd((kBins + 1) * 4, gs_sky);
    }
}
