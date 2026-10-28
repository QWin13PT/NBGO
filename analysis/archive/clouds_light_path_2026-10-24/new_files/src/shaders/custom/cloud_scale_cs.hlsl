// The clouds' light scale through dusk and night ([clouds] light_path, ADR-0044 amendment 2026-10-24: "daytime stays exactly as
// now; only add the sunset glow and the moonlit clouds"). One thread at Fox's sky draw, just before it.
// While the sun is at least 4 deg up in Fox's day, the sky copy keeps today's match of our clouds to Fox's VISIBLE sky
// (kk x sunI, as sky_dome_ps.hlsl computes it; mode 2), and while the moon is at least 20 deg up in Fox's night the same match
// to its moonlit sky (mode 1). This pass keeps the ratio of that match to the physical level of S1 (the sun above the air x
// the calibration x exposure; at night the live moon), so below those heights the clouds keep the match's level as it last
// was (mode 0) and dim only by their own light: the earth's shadow and the air in the march. Without a ratio yet (this
// session's or the saved one for this map) the sky copy keeps today's match with its fades (mode -1).
// b0 Fox's sky draw cPSMaterial, b1 ours, b2 the sky draw's cPSScene; t0 the inscatter table the sky draw reads (Fox's, or our
// copy of the clear one), t1 the model sky view LUT (the land's: the sky copy's t4); s0 linear clamp; u0 the atmosphere state
// (atmo_sky_cs.hlsl): reads [22] anchor, [24] calibration, [29] the clear-weather hold; writes [36] the day ratio, [37] the
// night ratio (rgb, w 1 = measured this session), [38] this frame (rgb the held scale for mode 0, w the mode), [39] log (the
// match's luminance, the physical level, the sky's sun height (sin), w 1 = the ratio valid this frame).
#define FOX_SKY_SAMPLE(t, s, uv) t.SampleLevel(s, uv, 0)
#include "fox_sky.hlsli"

cbuffer cFoxMat : register(b0)
{
    float4 g_mat[8];   // Fox's sky draw cPSMaterial: [0] Rayleigh beta, [2].x Mie g, [3] sun (or moon) direction + intensity
};
cbuffer cMgsvcsCloudScale : register(b1)
{
    float4 g_s0;   // x 1 = Fox's day (the sun lights; 0 = the moon), y 1 = t0 is our copy of the clear table, z physical colour
                   // (as the sky copy's g_skyP.y), w 1 = the clear-weather hold (state [29], as the sky copy's g_skyP2.y)
    float4 g_s1;   // the saved day ratio for this map (rgb, w 1 = valid; mgsvcs_measured.ini)
    float4 g_s2;   // the saved night ratio (rgb, w 1 = valid)
    float4 g_s3;   // x the saved anchor, y the saved calibration (0 = none), z sin of the sun's height where the day match
                   // stops (4 deg), w the moon's (20 deg)
    float4 g_s4;   // x 1 = forget this session's ratios (the map changed), yzw unused
};
cbuffer cPSScene : register(b2)
{
    float4 g_scene[30];
};

Texture2D g_tab : register(t0);
Texture2D<float4> g_model : register(t1);
SamplerState g_lin : register(s0);
RWStructuredBuffer<float4> g_state : register(u0);

[numthreads(1, 1, 1)]
void main()
{
    const bool day = g_s0.x > 0.5;
    // today's match (sky_dome_ps.hlsl): kk x sunI, sunI = Fox's sky intensity x the clear-weather hold x exposure
    float4 holdA = g_s0.w > 0.5 ? g_state[29] : float4(1.0, 1.0, 1.0, 1.0);
    holdA = all(holdA == holdA) && holdA.x > 0.0 ? holdA : float4(1.0, 1.0, 1.0, 1.0);
    const float e = g_scene[23].z;
    const float sunI = min(g_mat[3].w * holdA.x * e, 1000.0);
    const float3 kk = FoxModelGain(g_tab, g_model, g_lin, g_mat[0], g_mat[2], g_mat[3], g_s0.y > 0.5, g_s0.z);
    // the physical level: by Fox's day the held sun above the air (this session's, else the saved one), by its night the live
    // moon; the held calibration (else the saved one)
    const float4 an = g_state[22];
    const float4 ca = g_state[24];
    const float aK = day ? (an.w > 0.5 ? an.x : g_s3.x) : an.y;
    const float cK = ca.w > 0.5 ? ca.x : g_s3.y;
    const float K = aK * cK * e;
    const bool kOk = K == K && K > 0.0 && K < 1e30;
    const float3 rNow = kk * sunI / (kOk ? K : 1.0);
    const bool rOk = kOk && all(rNow == rNow) && all(rNow > 0.0) && all(rNow < 1e30);
    const float sy = g_mat[3].y;   // the sky's sun height (sin), the moon's at night (as the sky copy's sunUp reads it)
    const bool dayLive = day && sy >= g_s3.z && rOk;
    const bool nightLive = !day && sy >= g_s3.w && rOk;
    float4 rd = g_s4.x > 0.5 ? float4(0.0, 0.0, 0.0, 0.0) : g_state[36];
    float4 rn = g_s4.x > 0.5 ? float4(0.0, 0.0, 0.0, 0.0) : g_state[37];
    rd = dayLive ? float4(rNow, 1.0) : rd;
    rn = nightLive ? float4(rNow, 1.0) : rn;
    const float4 rh = day ? (rd.w > 0.5 ? rd : g_s1) : (rn.w > 0.5 ? rn : g_s2);
    const bool held = rh.w > 0.5 && kOk && all(rh.rgb == rh.rgb) && all(rh.rgb > 0.0);
    const float mode = dayLive ? 2.0 : (nightLive ? 1.0 : (held ? 0.0 : -1.0));
    g_state[36] = rd;
    g_state[37] = rn;
    g_state[38] = float4(mode > -0.5 && mode < 0.5 ? rh.rgb * K : float3(0.0, 0.0, 0.0), mode);
    g_state[39] = float4(dot(kk * sunI, float3(0.2126, 0.7152, 0.0722)), kOk ? K : 0.0, sy, rOk ? 1.0 : 0.0);
}
