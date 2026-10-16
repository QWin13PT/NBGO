// River flow map, vertex shader (ADR-0031 amendment 3): draws Fox's river mesh top-down into the flow map,
// at Fox's own river draw (instanced x4: the 2x2 world tiles of 128 m around the camera, so the map wraps
// as world cell mod 256; see water_river_tess.hlsli).
// Reads Fox's river vertex layout (POSITION world, TEXCOORD0 uv, TEXCOORD1 normal, TEXCOORD2 tangent).
#include "water_river_tess.hlsli"
// MGSVCS_RIVER_MODEL 1: Fox's river MODELS (VS 1873e63e / 98832145, ADR-0037 amendment 19): the same vertex format and world-space
// positions (their VS passes POSITION through as the world position), but normal and tangent are in object space and Fox rotates
// them by the object's world matrix (cVSObject rows 4..6), so the steep-section test of the flow pass needs the rotated normal.
#ifndef MGSVCS_RIVER_MODEL
#define MGSVCS_RIVER_MODEL 0
#endif
#if MGSVCS_RIVER_MODEL
cbuffer cVSObjectM : register(b5)
{
    float4 g_vsObjM[7];
};
float3 ModelToWorldDir(float3 d)
{
    return float3(dot(g_vsObjM[4].xyz, d), dot(g_vsObjM[5].xyz, d), dot(g_vsObjM[6].xyz, d));
}
#endif

struct FlowVSIn
{
    float3 pos : POSITION;
    float2 uv : TEXCOORD0;
    float4 normal : TEXCOORD1;
    float4 tangent : TEXCOORD2;
    uint inst : SV_InstanceID;
};

struct FlowVSOut
{
    float4 pos : SV_Position;
    float3 world : TEXCOORD0;
    float2 uv : TEXCOORD1;
    float3 normal : TEXCOORD2;
    float3 tangent : TEXCOORD3;
    nointerpolation float4 tile : TEXCOORD4;   // xy tile drawn by this instance, zw camera xz
};

FlowVSOut main(FlowVSIn i)
{
    FlowVSOut o;
    // river vertices are in world space (Fox's VS passes POSITION through as its world position)
    float2 eye = FoxEye().xz;
    int2 t0 = int2(floor((eye - FLOW_TILE * 0.5) / FLOW_TILE));
    int2 tile = t0 + int2(i.inst & 1u, (i.inst >> 1) & 1u);
    float2 m = (i.pos.xz - float2(tile) * FLOW_TILE) / FLOW_TILE;
    o.tile = float4(float2(tile), eye);
    o.pos = float4(m.x * 2.0 - 1.0, 1.0 - m.y * 2.0, 0.5, 1.0);
    o.world = i.pos;
    o.uv = i.uv;
#if MGSVCS_RIVER_MODEL
    o.normal = ModelToWorldDir(i.normal.xyz);
    o.tangent = ModelToWorldDir(i.tangent.xyz);
#else
    o.normal = i.normal.xyz;
    o.tangent = i.tangent.xyz;
#endif
    return o;
}
