// ORIGINAL_HASH: a0f7776719426909 (Primitive_TppFourierOceanHQ_ps)
// GAME_BUILD: 1.0.15.4
// MGSV-CS ocean (ADR-0031). Bound at draw time by mgsvcs_water.h; see water_ocean.hlsli.

#define MGSVCS_OCEAN_SHADOW 1
#include "water_ocean.hlsli"

[earlydepthstencil]
OceanOut main(OceanIn i)
{
    return OceanMain(i);
}
