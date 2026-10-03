// Compile-only debug views (Phase 3). Not deployed yet.
// GAME_BUILD: 1.0.15.4
// Later: bind over a copy of LDR/depth when we have a safe insertion (not Present).

#include "color.hlsli"
#include "depth.hlsli"
#include "debug.hlsli"

cbuffer DebugParams : register(b0)
{
    uint g_Mode;
    float g_ZNear;
    float2 g_Pad;
};

Texture2D ColorTex : register(t0);
Texture2D DepthTex : register(t1);
SamplerState PointSampler : register(s0);

struct PSInput
{
    float4 position : SV_Position;
    float2 uv : TEXCOORD0;
};

float4 main(PSInput input) : SV_Target
{
    float3 color = ColorTex.Sample(PointSampler, input.uv).rgb;
    float depth = DepthTex.Sample(PointSampler, input.uv).r;
    float zNear = max(g_ZNear, kMgsvcsDepthEps);

    [branch]
    if (g_Mode == 1)
    {
        return float4(MgsvcsHeatmap(MgsvcsRevZ01(depth)), 1.0);
    }
    if (g_Mode == 2)
    {
        float viewZ = MgsvcsViewZFromRevZ(depth, zNear);
        return float4(MgsvcsHeatmap(saturate(viewZ / 200.0)), 1.0);
    }
    if (g_Mode == 3)
    {
        float y = MgsvcsLumaRec709(color);
        return float4(y, y, y, 1.0);
    }
    return float4(MgsvcsSaturate3(color), 1.0);
}
