// ORIGINAL_HASH: ac5ca67fc05aac36 (Fox river surface)
// GAME_BUILD: 1.0.15.4
// MGSV-CS river (ADR-0031 W7). Bound at draw time by mgsvcs_water.h; see water_river.hlsli.

#include "water_river.hlsli"

[earlydepthstencil]
RiverOut main(RiverIn i)
{
    return RiverMain(i);
}
