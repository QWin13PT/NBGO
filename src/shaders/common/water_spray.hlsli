#ifndef MGSVCS_WATER_SPRAY_HLSLI
#define MGSVCS_WATER_SPRAY_HLSLI

// GAME_BUILD: 1.0.15.4
// Spray particles (ADR-0031): droplets thrown up where waves slam into obstacles (Mother Base legs, hulls).
// Emitted by the interaction field (water_field_cs, ocean impacts: crest at a leg), moved by water_spray_cs
// (gravity + air drag, die when they fall back into the sea), drawn as soft billboards by water_spray_vs/ps
// right after our ocean, with Fox's fog / tonemap / gamma and the sun.
//   posLife.xyz world position, posLife.w remaining life (s, <= 0 = dead)
//   velMax.xyz velocity (m/s), velMax.w total life (s)

struct SprayParticle
{
    float4 posLife;
    float4 velMax;
};

#define SPRAY_N 16384

#endif
