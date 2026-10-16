// River v3: records Fox's river material state for the scroll filter (ADR-0037). ONE thread per river draw, dispatched by the plugin
// before the flow-map draw of that river mesh, with Fox's cPSMaterial (b4) of that draw bound: the offsets of the two normal
// layers, a frame stamp and a timestamp go into the slot of this material (slot layout: river_scroll_cs.hlsl).
// It used to be done by every pixel of the flow-map pass (eight global stores and an atomic per pixel on the same addresses),
// which was a good part of the "too heavy" in-game 2026-10-08.
#include "river_constants.hlsli"

RWBuffer<uint> g_scroll : register(u0);
cbuffer cFoxMaterial : register(b4)
{
    float4 g_fm[8];
};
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

[numthreads(1, 1, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
    uint slot = ScrollSlot();
    uint frame = (uint)r5.x;
    uint b = slot * SCROLL_SLOT;
    uint cur = b + (frame & 1u) * 6u;
    float4 offNow = g_fm[0];
    g_scroll[cur] = asuint(offNow.x);
    g_scroll[cur + 1u] = asuint(offNow.y);
    g_scroll[cur + 2u] = asuint(offNow.z);
    g_scroll[cur + 3u] = asuint(offNow.w);
    g_scroll[cur + 4u] = frame + 1u;   // frame + 1: 0 means never written
    g_scroll[cur + 5u] = asuint(r4.w);
    g_scroll[b + 16u] = asuint(g_fm[SCROLL_SCALE_ROW].x);
    g_scroll[b + 17u] = asuint(g_fm[SCROLL_SCALE_ROW].y);
    InterlockedAdd(g_scroll[b + 19u], 1u);   // draws that recorded this material (log only)
}
