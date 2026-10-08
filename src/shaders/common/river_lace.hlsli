#ifndef MGSVCS_RIVER_LACE_HLSLI
#define MGSVCS_RIVER_LACE_HLSLI

// GAME_BUILD: 1.0.15.4
// River v3 foam lace and flow streaks (ADR-0037): pattern functions shared by the surface shader (river3_surface_ps.hlsl)
// and the overlay shader (river3_overlay_ps.hlsl). Needs WValueNoise from water_common.hlsli.

// Lace pattern: four octaves of value noise; the fine ones fade out where a pixel covers more than their period (distance),
// so the lace does not shimmer into moire.
float OvLace(float2 q, float fw)
{
    float n1 = WValueNoise(q * 1.7);
    float n2 = WValueNoise(q * 4.1 + 3.1);
    float n3 = WValueNoise(q * 9.3 + 9.7);
    float n4 = WValueNoise(q * 19.0 + 1.3);
    float w2 = saturate(1.0 - fw * 4.1 * 1.5);
    float w3 = saturate(1.0 - fw * 9.3 * 1.5);
    float w4 = saturate(1.0 - fw * 19.0 * 1.5);
    return 0.5 + (n1 - 0.5) * 0.40 + (n2 - 0.5) * 0.32 * w2 + (n3 - 0.5) * 0.22 * w3 + (n4 - 0.5) * 0.12 * w4;
}

// Two-phase flow map: the pattern is carried by the velocity for half a period and blended with a copy shifted by half a
// period, so it follows the flow without stretching forever.
float OvFlowLace(float2 xz, float2 v, float t, float fw)
{
    const float period = 1.6;
    float ph0 = frac(t / period);
    float ph1 = frac(t / period + 0.5);
    float w0 = 1.0 - abs(2.0 * ph0 - 1.0);
    float a = OvLace(xz - v * ph0 * period, fw);
    float b = OvLace(xz - v * ph1 * period + 7.3, fw);
    return lerp(b, a, w0);
}

// Streaks along the flow in fast water: stretched along the direction, thin across.
float OvStreaks(float2 xz, float2 v, float t, float fw)
{
    float speed = length(v);
    if (speed < 0.3)
    {
        return 0.0;
    }
    float2 dir = v / speed;
    float2 side = float2(-dir.y, dir.x);
    const float period = 1.6;
    float ph0 = frac(t / period);
    float ph1 = frac(t / period + 0.5);
    float w0 = 1.0 - abs(2.0 * ph0 - 1.0);
    float2 qa = xz - v * ph0 * period;
    float2 qb = xz - v * ph1 * period + 5.7;
    float na = WValueNoise(float2(dot(qa, dir) * 0.35, dot(qa, side) * 2.6));
    float nb = WValueNoise(float2(dot(qb, dir) * 0.35, dot(qb, side) * 2.6));
    float n = lerp(nb, na, w0);
    float aa = saturate(1.0 - fw * 2.6 * 1.5);
    return smoothstep(0.6, 0.85, n) * aa * smoothstep(0.3, 1.2, speed);
}

// Foam coverage from the lace pattern and the foam amount: lace above a threshold that falls as the amount rises, so a little foam
// is a few patches and a lot is an almost closed sheet with holes; thin foam also fades out instead of leaving bright pills.
float OvFoamMask(float F, float laceValue)
{
    float thr = 0.80 - 0.40 * F;
    return smoothstep(thr - 0.07, thr + 0.07, laceValue) * smoothstep(0.03, 0.45, F);
}

#endif
