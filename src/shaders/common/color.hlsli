#ifndef MGSVCS_COLOR_HLSLI
#define MGSVCS_COLOR_HLSLI

// GAME_BUILD: 1.0.15.4
// LDR BGRA8 paths (combine 13288, grade 15553) are 8-bit. HDR light buffers are float16.

static const float kMgsvcsEps = 1e-6;

float3 MgsvcsSaturate3(float3 c)
{
    return saturate(c);
}

float MgsvcsLumaRec709(float3 c)
{
    return dot(saturate(c), float3(0.2126, 0.7152, 0.0722));
}

float3 MgsvcsLinearToSrgb(float3 c)
{
    c = max(c, 0.0);
    float3 lo = c * 12.92;
    float3 hi = 1.055 * pow(c, 1.0 / 2.4) - 0.055;
    return lerp(lo, hi, step(0.0031308, c));
}

float3 MgsvcsSrgbToLinear(float3 c)
{
    c = saturate(c);
    float3 lo = c / 12.92;
    float3 hi = pow((c + 0.055) / 1.055, 2.4);
    return lerp(lo, hi, step(0.04045, c));
}

#endif
