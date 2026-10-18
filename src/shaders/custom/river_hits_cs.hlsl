// River hits (ADR-0037 amendment 21): last frame's splash marks (water_hit_ps.hlsl, drawn after Fox's splash particles, i.e. after
// the river's own passes of that frame) folded into this frame's waterline contact map of the wave field, right after the obstacle
// pass wrote it and before the wave field reads it; then those marks are cleared for this frame's splashes. The fine ripples' marks
// (u1, far grid) are only counted here: since amendment 29 the ripples read them as craters and the plugin clears them after.
// One thread per texel of the two 512^2 grids (same layout on both sides: cell & 511).
#define RIVER_NO_TERRAIN
#define RIVER_NO_MAP
#include "river_common.hlsli"

RWTexture2D<uint> g_hitWave : register(u0);
RWTexture2D<uint> g_hitRip : register(u1);
RWTexture2D<uint> g_contact : register(u2);      // the wave field's contact map (NULL view when the waves are off)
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
    if (r != 0u && r3.w > 0.5)
    {
        // the fine ripples read their marks themselves (river_ripple_cs BulletDip, amendment 29); the plugin clears them after
        InterlockedAdd(g_centre[63], 1);
    }
}
