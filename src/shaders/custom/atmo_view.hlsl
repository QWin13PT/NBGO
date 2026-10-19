// Atmosphere sky model (ADR-0030 extended, stage 3): comparison view drawn over the final image (menu: Weather and atmosphere >
// Show the model sky next to Fox's). Two discs, top right, each the upper hemisphere seen from below (centre = straight up):
// left = the model sky (sky view LUT x the gain that matches it to Fox), right = Fox's own sky map. Same brightness scale (Fox's
// hemisphere level), soft-clipped.
// ATMO_VS = 1: the vertex shader (fullscreen triangle), otherwise the pixel shader.
// b0 (x,y target size, z disc radius px, w unused), b10 copy of Fox's sky object (sky map rect); t0 sky view LUT, t1 the
// atmosphere state, t9 Fox's sky map; s0 linear clamp.
#include "atmo_sky.hlsli"

cbuffer cAtmoView : register(b0)
{
    float4 g_v;
};
cbuffer cSkyObject : register(b10)
{
    float4 g_skyObj[13];
};

Texture2D<float4> g_view : register(t0);
StructuredBuffer<float4> g_st : register(t1);
Texture2D<float4> g_skyMap : register(t9);
SamplerState g_lin : register(s0);

#ifdef ATMO_VS
float4 main(uint id : SV_VertexID) : SV_Position
{
    float2 uv = float2((id << 1) & 2, id & 2);
    return float4(uv * float2(2.0, -2.0) + float2(-1.0, 1.0), 0.0, 1.0);
}
#else
// Fox's sky map in world direction d, with the camera rows the sky pass stored ([1..3])
float3 FoxSkyW(float3 d)
{
    float3 r8 = g_st[1].xyz, r9 = g_st[2].xyz, r10 = g_st[3].xyz;
    float3 v = float3(r8.x * d.x + r9.x * d.y + r10.x * d.z, r8.y * d.x + r9.y * d.y + r10.y * d.z,
        r8.z * d.x + r9.z * d.y + r10.z * d.z);
    float r = sqrt(saturate(0.5 * v.z + 0.5));
    float l = length(v.xy);
    float2 dir = l > 1e-6 ? v.xy / l : float2(1.0, 0.0);
    float2 uv = (-dir * r * 0.40625 + 0.5) * g_skyObj[9].zw;
    return g_skyMap.SampleLevel(g_lin, uv, 0).xyz;
}

float4 main(float4 pos : SV_Position) : SV_Target
{
    float R = g_v.z;
    float2 cR = float2(g_v.x - R - 20.0, R + 20.0);
    float2 cL = cR - float2(2.0 * R + 20.0, 0.0);
    float2 pL = (pos.xy - cL) / R;
    float2 pR = (pos.xy - cR) / R;
    bool left = dot(pL, pL) <= 1.0;
    bool right = dot(pR, pR) <= 1.0;
    if (!left && !right)
    {
        discard;
    }
    float2 p = left ? pL : pR;
    float3 d = float3(p.x, sqrt(saturate(1.0 - dot(p, p))), -p.y);
    float3 c = left ? AtmoSkyLut(g_view, g_lin, d, g_st[25].xyz) * g_st[4].rgb : FoxSkyW(d);
    // Fox's average sky level (cosine weighted, state [5] = sum / 64 over the upper half) maps to about 0.35: room to see
    // the bright side and the sun's glow
    float level = max(dot(g_st[5].rgb, float3(0.2126, 0.7152, 0.0722)), 1e-6) * 2.0;
    c = c * (0.35 / level);
    // the sun's direction: a small ring on the left disc
    float3 sw = normalize(g_st[0].xyz);
    float2 sp = float2(sw.x, -sw.z) * (sw.y > 0.0 ? 1.0 : 0.0);
    if (left && sw.y > 0.0 && abs(length(p - sp) - 0.06) < 0.012)
    {
        return float4(1.0, 0.9, 0.2, 1.0);
    }
    return float4(pow(saturate(c), 1.0 / 2.2), 1.0);
}
#endif
