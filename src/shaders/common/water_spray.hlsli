#ifndef MGSVCS_WATER_SPRAY_HLSLI
#define MGSVCS_WATER_SPRAY_HLSLI

// GAME_BUILD: 1.0.15.4
// Spray particles (ADR-0031): water thrown up where waves slam into obstacles (Mother Base legs, hulls).
// Emitted in pairs per impact: a fast clump of droplets (kind 0, drawn stretched along its motion) and a slow
// mist puff that grows and lingers (kind 1). Two emitters: the interaction field near the camera
// (water_field_cs, crest at a leg in the 64 m window) and a screen-space one for everything farther away
// (water_spray_emit_cs: where a crest meets a vertical surface in the depth buffer). Moved by water_spray_cs
// (gravity + air drag, die when they fall back into the sea), drawn by water_spray_vs/ps right after our ocean,
// lit by the sun through Fox's shadow map, with Fox's fog / tonemap / gamma.
//   posLife.xyz world position, posLife.w remaining life (s, <= 0 = dead)
//   velMax.xyz velocity (m/s), velMax.w total life (s)
//   info.x kind (0 droplets, 1 mist, 2 foam flake on the water), info.y size scale (far emitter: one particle
//          stands for a cluster), info.zw flakes: rest position of the water they ride (x0, z0);
//          drops / mist: info.z a random number, info.w 0 = sea spray, else the river level it falls back into
// Flakes (kind 2): white water left by a hit, moved by water_spray_cs with the FFT displacement of the water
// they sit on (so they bob and slide with the waves), drifting off the wall, opening into lace as they age.

struct SprayParticle
{
    float4 posLife;
    float4 velMax;
    float4 info;
};

#define SPRAY_N 16384
#define SPRAY_STRIDE 48

#endif
