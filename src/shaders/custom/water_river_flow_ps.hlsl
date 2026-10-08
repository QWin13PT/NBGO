// River flow map, pixel shader (ADR-0031 amendment 3, ADR-0037): world-space flow (m/s) of Fox's river mesh.
//
// Direction and speed (r1.w = 1, river v3): Fox scrolls its two river normal maps with uv = offset + scale * meshUv,
// the offsets (cPSMaterial[0], xy = first layer, zw = second) being advanced by the CPU every frame. The pattern
// therefore moves by -d(offset)/dt / scale in mesh-uv space, and the mesh's own dP/du, dP/dv (screen derivatives of
// the top-down raster) turn that into a world velocity. The history per material (64 slots, keyed by its constant
// scales) lives in a UAV; the result of the last frame is also written there for the plugin's log. FINDINGS: the mesh
// uv axes are NOT aligned with the channel, so the old "along u at 1 m/s" guess was wrong.
// Old behaviour (r1.w = 0, river v2): a per-draw uv velocity (g_w11.zw) or the assumed axis (HYPOTHESIS).
#include "water_river_tess.hlsli"
#include "river_constants.hlsli"

struct FlowVSOut
{
    float4 pos : SV_Position;
    float3 world : TEXCOORD0;
    float2 uv : TEXCOORD1;
    float3 normal : TEXCOORD2;
    float3 tangent : TEXCOORD3;
    nointerpolation float4 tile : TEXCOORD4;
};

// diagnostics (plugin log every 5 s; bound only while measuring): [0] pixels, [1] dropped outside the 128 m
// window, [2] dropped steep, [3] dropped no uv gradient, [4] written
RWBuffer<uint> g_flowDiag : register(u1);

// Fox's cPSMaterial for this river draw: still bound at b4, we only swap the shaders.
cbuffer cFoxMaterial : register(b4)
{
    float4 g_fm[8];
};

// scroll history per material: SCROLL_SLOT uints per slot = 2 parities x (off0.xy, off1.xy, stamp) + result
// (v0.xy, v1.xy, scale0, scale1, ok, hits)
RWBuffer<uint> g_scroll : register(u2);
#define SCROLL_SLOT 18

uint ScrollSlot()
{
    uint h = asuint(g_fm[6].x) * 73856093u ^ asuint(g_fm[6].y) * 19349663u ^ asuint(g_fm[6].z) * 83492791u ^
        asuint(g_fm[6].w) * 2654435761u ^ asuint(g_fm[1].x) * 40503u ^ asuint(g_fm[1].z) * 97531u;
    return (h ^ (h >> 13)) & 63u;
}

// Pattern velocity in mesh-uv units per second for both normal layers; false until the previous frame's offsets of
// this material are known (two consecutive frames) or when an offset jumped (reset).
bool ScrollVelocity(out float2 v0, out float2 v1)
{
    uint slot = ScrollSlot();
    uint frame = (uint)r5.x;
    uint b = slot * SCROLL_SLOT;
    uint cur = b + (frame & 1u) * 5u;
    uint prv = b + ((frame + 1u) & 1u) * 5u;
    float4 offNow = g_fm[0];
    float4 offPrev = float4(asfloat(g_scroll[prv]), asfloat(g_scroll[prv + 1u]), asfloat(g_scroll[prv + 2u]),
        asfloat(g_scroll[prv + 3u]));
    uint stamp = g_scroll[prv + 4u];
    g_scroll[cur] = asuint(offNow.x);
    g_scroll[cur + 1u] = asuint(offNow.y);
    g_scroll[cur + 2u] = asuint(offNow.z);
    g_scroll[cur + 3u] = asuint(offNow.w);
    g_scroll[cur + 4u] = frame + 1u;   // frame + 1: 0 means never written
    float dt = r5.y;
    float4 d = offNow - offPrev;
    d -= round(d);   // offsets wrap at 1
    bool ok = stamp == frame && dt > 1e-4 && all(abs(d) < 0.08);
    float4 vel = d / max(dt, 1e-4);
    v0 = -vel.xy / max(g_fm[6].x, 1e-3);
    v1 = -vel.zw / max(g_fm[6].y, 1e-3);
    uint res = b + 10u;
    g_scroll[res] = asuint(v0.x);
    g_scroll[res + 1u] = asuint(v0.y);
    g_scroll[res + 2u] = asuint(v1.x);
    g_scroll[res + 3u] = asuint(v1.y);
    g_scroll[res + 4u] = asuint(g_fm[6].x);
    g_scroll[res + 5u] = asuint(g_fm[6].y);
    g_scroll[res + 6u] = ok ? 1u : 0u;
    InterlockedAdd(g_scroll[res + 7u], 1u);
    return ok;
}

float4 main(FlowVSOut i) : SV_Target
{
    InterlockedAdd(g_flowDiag[0], 1u);
    if (any(abs(i.world.xz - i.tile.zw) > FLOW_TILE * 0.5))
    {
        InterlockedAdd(g_flowDiag[1], 1u);
        discard;   // only the 128 m around the camera: farther river would alias onto these texels
    }
    if (normalize(i.normal).y < 0.6)
    {
        InterlockedAdd(g_flowDiag[2], 1u);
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
        InterlockedAdd(g_flowDiag[3], 1u);
        discard;
    }
    InterlockedAdd(g_flowDiag[4], 1u);
    float2 dPdu = (dUdy.y * dPdx - dUdx.y * dPdy) / det;
    float2 dPdv = (-dUdy.x * dPdx + dUdx.x * dPdy) / det;
    float2 flow;
    if (r1.w > 0.5)
    {
        float2 v0, v1;
        bool ok = ScrollVelocity(v0, v1);
        float2 uvVel = r1.z < 0.5 ? v0 : (r1.z < 1.5 ? v1 : 0.5 * (v0 + v1));
        flow = ok ? (dPdu * uvVel.x + dPdv * uvVel.y) * r5.w : float2(0.0, 0.0);
    }
    else if (any(g_w11.zw != 0.0))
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
