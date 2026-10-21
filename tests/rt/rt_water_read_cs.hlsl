// Offline test of the water rays' read and write sides (ADR-0037 amendment 35), tests/rt/rt_water_read_test.cpp: water_reflect.hlsli's
// WRtWaterRead (find a water point again in the traced frame's half-res grid by the traced camera, 3 x 3 cells that carry a water ray)
// and WRtWaterWrite (the cell's sample pixel packs the water point and its normal), on a synthetic traced frame.
// main_read: per test point (t0: world xyz, w = 1), out u0 = (L.rgb, hit), u1 = (sky, ok, 0, 0).
// main_write: per half-res cell q, the sample pixel 2q + 1 writes a known water point and mirror ray into u6.
#include "water_reflect.hlsli"

StructuredBuffer<float4> g_points : register(t0);
RWStructuredBuffer<float4> g_outA : register(u0);
RWStructuredBuffer<float4> g_outB : register(u1);

[numthreads(64, 1, 1)]
void main_read(uint3 id : SV_DispatchThreadID)
{
    uint n, stride;
    g_points.GetDimensions(n, stride);
    if (id.x >= n)
    {
        return;
    }
    float3 L;
    float hit, sky;
    bool ok = WRtWaterRead(g_points[id.x].xyz, L, hit, sky);
    g_outA[id.x] = float4(L, hit);
    g_outB[id.x] = float4(sky, ok ? 1.0 : 0.0, 0.0, 0.0);
}

[numthreads(8, 8, 1)]
void main_write(uint3 id : SV_DispatchThreadID)
{
    // every full-res pixel of a 2w x 2h image tries to write; only the cells' sample pixels (odd, odd) may
    float2 pixel = float2(id.xy);
    float3 wp = float3(1000.0 + id.x * 0.01, 2.0, 2000.0 + id.y * 0.01);
    float3 E = normalize(float3(0.0, -0.5, 1.0));
    float3 n = normalize(float3(0.1 * sin(id.x * 0.3), 1.0, 0.1 * cos(id.y * 0.2)));
    float3 R = reflect(E, n);
    WRtWaterWrite(pixel, wp, R, E);
}
