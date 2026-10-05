// River flow map, pixel shader (ADR-0031 amendment 3): world-space flow (m/s) of Fox's river mesh.
// Direction: the mesh's u axis (Fox's river strips run u along the river), downstream = decreasing u
// (HYPOTHESIS from the Afghanistan capture: both strips drop ~9 m towards lower u). The per-vertex tangent
// gives a smooth axis; its sign is fixed per triangle from the uv derivatives (tangent sign varies by mesh).
// A per-draw uv velocity (g_w11.zw, from Fox's scroll offsets) replaces the guess when the plugin has it.
#include "water_river_tess.hlsli"

struct FlowVSOut
{
    float4 pos : SV_Position;
    float3 world : TEXCOORD0;
    float2 uv : TEXCOORD1;
    float3 normal : TEXCOORD2;
    float3 tangent : TEXCOORD3;
    nointerpolation float4 tile : TEXCOORD4;
};

float4 main(FlowVSOut i) : SV_Target
{
    if (any(abs(i.world.xz - i.tile.zw) > FLOW_TILE * 0.5))
    {
        discard;   // only the 128 m around the camera: farther river would alias onto these texels
    }
    if (normalize(i.normal).y < 0.6)
    {
        discard;   // waterfalls and steep sections keep their own look
    }
    // top-down raster: screen derivatives of world xz against uv give dP/du, dP/dv on the water plane
    float2 dPdx = ddx(i.world.xz);
    float2 dPdy = ddy(i.world.xz);
    float2 dUdx = ddx(i.uv);
    float2 dUdy = ddy(i.uv);
    float det = dUdx.x * dUdy.y - dUdx.y * dUdy.x;
    if (abs(det) < 1e-12)
    {
        discard;
    }
    float2 dPdu = (dUdy.y * dPdx - dUdx.y * dPdy) / det;
    float2 dPdv = (-dUdy.x * dPdx + dUdx.x * dPdy) / det;
    float2 flow;
    if (any(g_w11.zw != 0.0))
    {
        flow = dPdu * g_w11.z + dPdv * g_w11.w;
    }
    else
    {
        float2 t = i.tangent.xz;
        float tl = length(t);
        float2 axis = tl > 1e-3 ? t / tl : normalize(dPdu);
        axis *= dot(axis, dPdu) >= 0.0 ? 1.0 : -1.0;
        flow = -axis * g_w11.x;
    }
    // b: stamp of this world tile (validates the texel), a: river surface height (obstacles test against it)
    return float4(flow, RiverFlowStamp(int2(i.tile.xy)), i.world.y);
}
