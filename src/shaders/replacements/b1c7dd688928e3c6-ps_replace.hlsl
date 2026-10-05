// ORIGINAL_HASH: b1c7dd688928e3c6 (Fox PrimRiverTlRpl; same inputs as ac5ca67fc05aac36)
// GAME_BUILD: 1.0.15.4
// MGSV-CS river (ADR-0031 W7), with Fox's ripple texture. See water_river.hlsli.

#define MGSVCS_RIVER_RIPPLE 1
#include "water_river.hlsli"

[earlydepthstencil]
RiverOut main(RiverIn i)
{
    return RiverMain(i);
}
