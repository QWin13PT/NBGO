#ifndef MGSVCS_RIVER_RIPPLE_COMMON_HLSLI
#define MGSVCS_RIVER_RIPPLE_COMMON_HLSLI

// GAME_BUILD: 1.0.15.4
// River v3 fine ripples (ADR-0037 amendment 29): the two ripple grids, shared by every pass that writes or reads them
// (river_sim_cs obs_main marks contact, water_hit_ps marks splashes, river_ripple_cs solves, river3_surface_ps draws,
// water_caustics.hlsli focuses the light). Both are 512 x 512, world-anchored and toroidal (texel = world cell & 511).
//   NEAR  2 cm cells (10.24 m), centred kRipLookNear metres ahead of the camera on the ground: where Snake is in the third-person
//         view. The crisp rings round the legs, splash drops, close raindrops and bullets. Legs, rocks and banks are walls.
//   FAR   8 cm cells (40.96 m), centred on the camera: bullets and rain out to ~18 m, and the coarse version of everything near
//         (drawn where the near grid does not reach). The caustics read it.
// Until amendment 29 there was one grid of 4 cm cells round the camera (20.48 m), drawn to 9 m.

#define RIP_PN 512
#define RIP_PMASK 511

static const float kRipCellNear = 0.02;
static const float kRipLookNear = 4.0;     // m ahead of the camera (horizontal)
static const float kRipCellFar = 0.08;
static const int kRipSponge = 32;          // cells at each window edge where waves are absorbed (no waves come round)

// the near grid's centre on the ground: ahead of the eye along the view direction's horizontal part
float2 RipCentreNear(float3 eye, float3 fwd)
{
    float2 f = fwd.xz;
    float l = length(f);
    return eye.xz + (l > 1e-3 ? f / l : float2(0.0, 0.0)) * kRipLookNear;
}

int2 RipLoAt(float2 centre, float cell)
{
    return int2(floor(centre / cell)) - RIP_PN / 2;
}

// how far inside a grid's usable area a world point is (m; <= 0 outside), for fades: the window minus its sponge
float RipInside(float2 xz, float2 centre, float cell)
{
    float half = (RIP_PN / 2 - kRipSponge) * cell;
    return half - max(abs(xz.x - centre.x), abs(xz.y - centre.y));
}

#endif
