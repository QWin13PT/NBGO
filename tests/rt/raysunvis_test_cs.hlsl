// GPU test of the sun pass's far-shadow lookup (sun_light_ps.hlsl RaySunVis), 2026-10-22: the plugin's own function on a
// synthetic ray frame (tests/rt/raysunvis_test.cpp builds it). One thread per query: xyz = view position (world = view here),
// then pxy (full-res pixel). Output (found, visibility).
#include "sun_light_ps.hlsl"

StructuredBuffer<float4> g_queries : register(t20);
RWStructuredBuffer<float2> g_results : register(u0);

[numthreads(1, 1, 1)]
void csmain(uint3 id : SV_DispatchThreadID)
{
    float4 a = g_queries[id.x * 2];
    float4 b = g_queries[id.x * 2 + 1];
    float v;
    bool ok = RaySunVis(a.xyz, b.xy, v);
    g_results[id.x] = float2(ok ? 1.0 : 0.0, v);
}
