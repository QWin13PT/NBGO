// River flow map, pixel shader (ADR-0031 amendment 3, ADR-0037): world-space flow (m/s) of Fox's river mesh.
//
// Direction and speed (r1.w = 1, river v3): Fox scrolls its two river normal maps with uv = offset + scale * meshUv,
// the offsets (cPSMaterial[0], xy = first layer, zw = second) being advanced by the CPU. The pattern therefore moves by
// -d(offset)/dt / scale in mesh-uv space (filtered over time by river_scroll_cs.hlsl), and the mesh's own dP/du, dP/dv
// (screen derivatives of the top-down raster) turn that into a world velocity. FINDINGS: the mesh uv axes are NOT aligned
// with the channel, so the old "along u at 1 m/s" guess was wrong.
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
// window, [2] dropped steep, [3] dropped no uv gradient, [4] written. Counted on one pixel in 64 only: a global atomic per pixel
// on the same address serialises the whole pass (in-game 2026-10-08: the river was too heavy).
RWBuffer<uint> g_flowDiag : register(u1);

// Fox's cPSMaterial for this river draw: still bound at b4, we only swap the shaders.
cbuffer cFoxMaterial : register(b4)
{
    float4 g_fm[8];
};

// Scroll bookkeeping per material (64 slots, layout and filter in river_scroll_cs.hlsl). What Fox sets this frame (offsets, a
// timestamp, the uv scales) is recorded once per draw by river_scroll_rec_cs.hlsl (one thread; it used to be written by every
// pixel of this pass); river_scroll_cs turns the observations into a filtered velocity, which is only READ here. The velocity must not be computed per pixel from two frames: Fox advances the offsets in game ticks, so a frame
// pair holds 0, 1 or 2 ticks and the quotient jumps (that jitter moved the caustic ripples).
RWBuffer<uint> g_scroll : register(u2);
#define SCROLL_SLOT 28

// MGSVCS_RIVER_MODEL 1: Fox's river-model material has five rows; its normal uv scales are row 3 (the tiled river's row 6)
#ifndef MGSVCS_RIVER_MODEL
#define MGSVCS_RIVER_MODEL 0
#endif
#if MGSVCS_RIVER_MODEL
#define SCROLL_SCALE_ROW 3
#else
#define SCROLL_SCALE_ROW 6
#endif

uint ScrollSlot()
{
    uint h = asuint(g_fm[SCROLL_SCALE_ROW].x) * 73856093u ^ asuint(g_fm[SCROLL_SCALE_ROW].y) * 19349663u ^
        asuint(g_fm[SCROLL_SCALE_ROW].z) * 83492791u ^ asuint(g_fm[SCROLL_SCALE_ROW].w) * 2654435761u ^
        asuint(g_fm[1].x) * 40503u ^ asuint(g_fm[1].z) * 97531u;
    return (h ^ (h >> 13)) & 63u;
}

// Filtered pattern velocity in mesh-uv units per second for both normal layers; false until enough observations.
bool ScrollVelocity(out float2 v0, out float2 v1)
{
    uint b = ScrollSlot() * SCROLL_SLOT;
    v0 = float2(asfloat(g_scroll[b + 12u]), asfloat(g_scroll[b + 13u]));
    v1 = float2(asfloat(g_scroll[b + 14u]), asfloat(g_scroll[b + 15u]));
    return g_scroll[b + 18u] >= 4u;
}

float4 main(FlowVSOut i) : SV_Target
{
    uint2 pp = (uint2)i.pos.xy;
    bool counted = ((pp.x | pp.y) & 7u) == 0u;   // one pixel in 64 feeds the log counters
    if (counted)
    {
        InterlockedAdd(g_flowDiag[0], 1u);
    }
    if (any(abs(i.world.xz - i.tile.zw) > FLOW_TILE * 0.5))
    {
        if (counted)
        {
            InterlockedAdd(g_flowDiag[1], 1u);
        }
        discard;   // only the 128 m around the camera: farther river would alias onto these texels
    }
    if (normalize(i.normal).y < 0.6)
    {
        if (counted)
        {
            InterlockedAdd(g_flowDiag[2], 1u);
        }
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
        if (counted)
        {
            InterlockedAdd(g_flowDiag[3], 1u);
        }
        discard;
    }
    if (counted)
    {
        InterlockedAdd(g_flowDiag[4], 1u);
    }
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
