#ifndef MGSVCS_DEBUG_HLSLI
#define MGSVCS_DEBUG_HLSLI

// False-colour for debug views. Modes are uints in the cbuffer, not magic numbers in math.

float3 MgsvcsHeatmap(float t)
{
    t = saturate(t);
    float3 c = float3(
        saturate(1.5 - abs(4.0 * t - 3.0)),
        saturate(1.5 - abs(4.0 * t - 2.0)),
        saturate(1.5 - abs(4.0 * t - 1.0)));
    return c;
}

#endif
