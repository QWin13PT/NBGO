// Test probe (tests/river_gpu_test.cpp): calls the river v3 domain shader's own lookup functions (river_tess3.hlsli) from a
// compute shader at given world positions, so the addressing can be checked against the solver dump without a draw.
//   t0 river map (unused), t1 flow, t2 bed, t3 geom, t8 positions (world xz), u0 out: x in-window, y depth (nearest),
//   z depth (bilinear), w Froude (bilinear)
#include "river_tess3.hlsli"

StructuredBuffer<float2> g_pos : register(t8);
RWStructuredBuffer<float4> g_out : register(u0);

[numthreads(64, 1, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
    float2 xz = g_pos[id.x];
    int2 lo = WinLo();
    int2 c = int2(floor(xz / r0.x));
    g_out[id.x] = float4(InWindow(c, lo) ? 1.0 : 0.0, R3Load(g_r3Geom, c, lo).x, R3Bilinear(g_r3Geom, xz, lo).x,
        R3Bilinear(g_r3Flow, xz, lo).w);
}
