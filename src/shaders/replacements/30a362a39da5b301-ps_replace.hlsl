// ORIGINAL_HASH: 30a362a39da5b301 (Primitive_TppFourierOceanHQ_ps, far/unshadowed variant)
// GAME_BUILD: 1.0.15.4
// MGSV-CS ocean (ADR-0031). Bound at draw time by mgsvcs_water.h; see water_ocean.hlsli.

#define MGSVCS_OCEAN_SHADOW 0
#include "water_ocean.hlsli"

[earlydepthstencil]
OceanOut main(OceanIn i)
{
    return OceanMain(i);
}
