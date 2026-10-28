// RTGI v3 (ADR-0058): proves the shared light-volume lookup (src/shaders/common/rtgi3_volume.hlsli) builds for the game's D3D11
// side (fxc cs_5_0 /WX), with the buffers the D3D11 resolve will bind. Built by tests/rt/build_rtgi3.bat; never run.
StructuredBuffer<uint4> g_irrB : register(t0);
StructuredBuffer<uint> g_distB : register(t1);
StructuredBuffer<uint4> g_stateB : register(t2);
RWStructuredBuffer<float4> g_o : register(u0);
cbuffer Rtgi3Volume : register(b0)
{
    float3 g_E;
    float g_band;
    uint3 g_n;
    uint g_boxes;
    float g_s0;
    float g_mult;
    float g_normalBias;
    float g_viewBias;
    int4 g_org[6];
    float g_maxDistMul;
    float g_nearScale;
    float2 g_pad;
};
#define RTGI3_IRR(i) g_irrB[i]
#define RTGI3_DIST(i) g_distB[i]
#define RTGI3_STATE(p) g_stateB[(p) * 2u]
#define RTGI3_STATE1(p) g_stateB[(p) * 2u + 1u]
#include "rtgi3_volume.hlsli"

[numthreads(64, 1, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
    float inRange;
    float found;
    float3 P = float3(id.x * 0.1, 1.0, 2.0);
    float3 E = Rtgi3LookupFull(P, float3(0.0, 1.0, 0.0), float3(0.0, 1.0, 0.0), float3(0.0, 0.0, -1.0), inRange, found);
    g_o[id.x] = float4(E, inRange + found);
}
