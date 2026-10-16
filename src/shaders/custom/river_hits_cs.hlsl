// River hits (ADR-0037 amendment 21): last frame's splash marks (water_hit_ps.hlsl, drawn after Fox's splash particles, i.e. after
// the river's own passes of that frame) folded into this frame's waterline contact maps, right after the obstacle pass wrote them
// and before the wave field and the fine ripples read them; then the marks are cleared for this frame's splashes.
// One thread per texel of the two 512^2 grids (same layout on both sides: cell & 511).
#define RIVER_NO_TERRAIN
#define RIVER_NO_MAP
#include "river_common.hlsli"

RWTexture2D<uint> g_hitWave : register(u0);
RWTexture2D<uint> g_hitRip : register(u1);
RWTexture2D<uint> g_contact : register(u2);      // the wave field's contact map (NULL view when the waves are off)
RWTexture2D<uint> g_ripContact : register(u3);   // the fine ripples' contact map (NULL view when they are off)
RWBuffer<int> g_centre : register(u6);           // log counters: [62] wave cells hit, [63] ripple cells hit (when r3.w = 1)

[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
    uint w = g_hitWave[id.xy];
    uint r = g_hitRip[id.xy];
    if (w != 0u)
    {
        g_contact[id.xy] = 1u;
        g_hitWave[id.xy] = 0u;
        if (r3.w > 0.5)
        {
            InterlockedAdd(g_centre[62], 1);
        }
    }
    if (r != 0u)
    {
        g_ripContact[id.xy] = 1u;
        g_hitRip[id.xy] = 0u;
        if (r3.w > 0.5)
        {
            InterlockedAdd(g_centre[63], 1);
        }
    }
}
