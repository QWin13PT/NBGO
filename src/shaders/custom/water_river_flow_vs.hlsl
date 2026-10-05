// River flow map, vertex shader (ADR-0031 amendment 3): draws Fox's river mesh top-down into the flow map.
// Reads Fox's river vertex layout (POSITION world, TEXCOORD0 uv, TEXCOORD1 normal, TEXCOORD2 tangent).
#include "water_river_tess.hlsli"

struct FlowVSIn
{
    float3 pos : POSITION;
    float2 uv : TEXCOORD0;
    float4 normal : TEXCOORD1;
    float4 tangent : TEXCOORD2;
};

struct FlowVSOut
{
    float4 pos : SV_Position;
    float3 world : TEXCOORD0;
    float2 uv : TEXCOORD1;
    float3 normal : TEXCOORD2;
    float3 tangent : TEXCOORD3;
};

FlowVSOut main(FlowVSIn i)
{
    FlowVSOut o;
    // HYPOTHESIS: river vertices are already in world space (Fox's VS passes POSITION through as TEXCOORD4)
    float2 m = (i.pos.xz - RiverFlowOrigin()) / g_w10.z;
    o.pos = float4(m.x * 2.0 - 1.0, 1.0 - m.y * 2.0, 0.5, 1.0);
    o.world = i.pos;
    o.uv = i.uv;
    o.normal = i.normal.xyz;
    o.tangent = i.tangent.xyz;
    return o;
}
