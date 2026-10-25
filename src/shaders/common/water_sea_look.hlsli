#ifndef MGSVCS_WATER_SEA_LOOK_HLSLI
#define MGSVCS_WATER_SEA_LOOK_HLSLI

// Sea look controls (ocean lab 2026-10-25, step 3 toward the Crest / Sea of Thieves look), shared by the sea's grid VS
// (water_ocean_grid_vs.hlsl) and its PS (water_ocean.hlsli). Compiled in only with MGSVCS_SEA_LOOK (the lab); every
// control is off at 0.
//   crest glow     light scattered out through the raised, thin part of a wave (Sea of Thieves' teal crests): strongest
//                  looking toward the sun, never zero (skylight gets in too)
//   body tint      a chosen water colour at the lighting level the water body already has (physical or Fox's palette)
//   shading        troughs darker, crests lighter (thicker / thinner water above the deep)
//   sparkles       glint cell size, lobe width and strength (bigger, sparser sun sparkles)
//   crest sharpness second-order (Stokes) wave shape: the FFT is linear (crests and troughs mirror images); real waves
//                  have peaked crests and flat troughs. h -> h + k A ((h / A)^2 - 1/4), A = crest amplitude (Hs / 2),
//                  the 1/4 keeps the mean level (E[(h / A)^2] = 1/4 for a Gaussian sea); slopes scale by dh'/dh.

cbuffer cMgsvcsSeaLook : register(b11)
{
    float4 g_lookCrest;     // x glow strength (0 = off), y crest start, z crest full (height / crest amplitude), w toward-sun power
    float4 g_lookCrestCol;  // rgb glow colour, w steep-face weight (0 = the whole crest glows, 1 = only its steep faces)
    float4 g_lookBody;      // rgb body tint, w tint mix (0 = off)
    float4 g_lookShade;     // x body brightness with the tint, y trough darkening, z crest lightening, w sea Hs (m)
    float4 g_lookMisc;      // x sparkle cells per m (0 = 9), y sparkle lobe width x (0 = 1), z sparkle strength x (0 = 1), w crest sharpness
    float4 g_lookRefl;      // x reflection strength (0 = 1: physical Fresnel; lower = the water's own colour shows at grazing angles)
                            // y crest size: mip of cascade 0 whose box spans the crest-size cutoff (0 = the whole wave height),
                            // z crest amplitude of the waves shorter than the cutoff (m, Hs / 2 of those octaves)
};

float SeaCrestAmp()
{
    return max(0.5 * g_lookShade.w, 0.05);
}

float SeaSkewHeight(float h)
{
    float A = SeaCrestAmp();
    float hn = clamp(h / A, -3.0, 3.0);
    return h + g_lookMisc.w * A * (hn * hn - 0.25);
}

float SeaSkewSlopeScale(float h)
{
    float hn = clamp(h / SeaCrestAmp(), -3.0, 3.0);
    return max(1.0 + 2.0 * g_lookMisc.w * hn, 0.2);
}

// Height of the waves the eye reads as individual crests: the full height minus the long waves (cascade 0 box-filtered
// over the crest-size cutoff, which keeps only waves longer than it). Glow and crest / trough shading follow these, so a
// 300 m swell does not paint whole humps; its riding waves light up, peak and fade as they pass through each other.
float SeaCrestHeight(float h, Texture2DArray disp, SamplerState smp, float2 xz0, float tile0, out float amp)
{
    amp = SeaCrestAmp();
    if (g_lookRefl.y <= 0.0)
    {
        return h;
    }
    amp = max(g_lookRefl.z, 0.02);
    return h - disp.SampleLevel(smp, float3(xz0 / tile0, 0.0), g_lookRefl.y).y;
}

#endif
