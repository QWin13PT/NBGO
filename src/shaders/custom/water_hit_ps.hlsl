// River hits (ADR-0037 amendment 21; human 2026-10-16: "bullets and rain hitting the water"). Drawn by the plugin right after
// each of Fox's liquid splash draws (Primitive_Liquid2Final: the splash a bullet, a grenade or a fall throws up, captured in
// africa_water_shooting.rdc), with Fox's own vertex shader, mesh, depth test and blend state; this pixel shader writes no colour.
// Every splash pixel within ~1.2 m of the river surface (river map: coverage + surface height) marks the hit maps:
//   u4  512^2 cells of 0.25 m (the wave field's grid, cell & 511), within 60 m of the camera
//   u5  the fine ripples' FAR grid (8 cm, round the camera) and u6 their NEAR grid (2 cm, 4 m ahead of the camera)
//       (river_ripple_common.hlsli, amendment 29)
// river_hits_cs.hlsl folds the wave field's marks into the next frame's waterline contact map (a splash that appears and goes is a
// contact that arrives and leaves: waves and a little foam); the fine ripples read their marks themselves as craters (BulletDip).
// Linkage: the splash PS takes SV_Position in input register 0 (both Liquid2Final builds), so this PS reads only that.
#define RIVER_NO_TERRAIN
#include "water_common.hlsli"
#include "river_common.hlsli"
#include "river_ripple_common.hlsli"

RWTexture2D<uint> g_hitWave : register(u4);
RWTexture2D<uint> g_hitRip : register(u5);       // far grid
RWTexture2D<uint> g_hitRipNear : register(u6);   // near grid
RWStructuredBuffer<uint4> g_hitBuckets : register(u7);   // impact centres (river_ripple_common.hlsli, amendment 30)

float3 HitEye()
{
    // cPSScene rows 8..10: the view in forward passes (these particles), the inverse in deferred ones
    return WViewIsInverse() ? float3(g_view[0].w, g_view[1].w, g_view[2].w) : FoxEye();
}

void main(float4 pos : SV_Position)
{
    float viewZ = WViewZFromDepth(pos.z);
    if (!(viewZ > 0.1 && viewZ < 80.0))
    {
        return;
    }
    float2 ndc = float2(pos.x / g_renderInfo.x * 2.0 - 1.0, 1.0 - pos.y / g_renderInfo.y * 2.0);
    float3 v = float3(ndc.x * viewZ / g_proj[0].x, ndc.y * viewZ / g_proj[1].y, viewZ);
    float3 eye = HitEye();
    float3 wp = eye + WViewDirToWorld(v);
    int2 c = int2(floor(wp.xz / 0.5));
    float4 rm = RiverCell(c);
    if (rm.z < 0.5 || abs(wp.y - rm.w) > 1.2)
    {
        return;   // not over a river, or high above it (a splash on a bank, spray in the air)
    }
    float2 d = abs(wp.xz - eye.xz);
    if (max(d.x, d.y) < 60.0)
    {
        g_hitWave[uint2(int2(floor(wp.xz / 0.25)) & 511)] = 1u;
    }
    // the impact's centre: every splash pixel's position summed in its 1 m bucket (the ripples take the mean)
    int2 bc = int2(floor(wp.xz / kRipBucket));
    uint bi = RipBucketIndex(bc);
    uint2 fx = uint2(saturate(wp.xz / kRipBucket - float2(bc)) * 4095.0);
    InterlockedAdd(g_hitBuckets[bi].x, fx.x);
    InterlockedAdd(g_hitBuckets[bi].y, fx.y);
    InterlockedAdd(g_hitBuckets[bi].z, 1u);
    InterlockedMax(g_hitBuckets[bi].w, RipBucketStamp(bc));
    int2 cf = int2(floor(wp.xz / kRipCellFar));
    int2 df = cf - RipLoAt(eye.xz, kRipCellFar);
    if (all(df >= 0) && all(df < RIP_PN))
    {
        g_hitRip[uint2(cf & RIP_PMASK)] = 1u;
    }
    int2 cn = int2(floor(wp.xz / kRipCellNear));
    int2 dn = cn - RipLoAt(RipCentreNear(eye, WViewDirToWorld(float3(0.0, 0.0, 1.0))), kRipCellNear);
    if (all(dn >= 0) && all(dn < RIP_PN))
    {
        g_hitRipNear[uint2(cn & RIP_PMASK)] = 1u;
    }
}
