#ifndef MGSVCS_RIVER_STAND_HLSLI
#define MGSVCS_RIVER_STAND_HLSLI

// GAME_BUILD: 1.0.15.4
// Standing waves at rocks (human 2026-10-12, river improvement 1; ADR-0037 amendment 15). Water running past a rock leaves a
// pattern that stands still in the world: a V of crests opening downstream from the rock and a hump of water just behind it
// (the rooster tail). A crest stands still because it moves upstream through the water exactly as fast as the water carries it
// down: for a crest at angle theta to the current, the wave speed c(k) = v sin(theta).
//   fast shallow water (Froude number Fr = v / sqrt(g H) > 1): the V is the Mach wedge, sin(theta) = 1 / Fr, c = sqrt(g H),
//     crest spacing about 2 pi H (shallow waves);
//   slower water: the Kelvin wedge (19.5 degrees) with deep-water crests, spacing 2 pi v^2 sin^2(theta) / g.
// One emitter per rock cell touching fast water (river_stand_cs.hlsl). The patterns of neighbouring emitters of one rock are
// nearly the same, so they are AVERAGED where they overlap (weighted by their envelopes, a sum of weights above 1 normalises),
// not summed: summing coherent copies 0.5 m apart would interfere into noise.

struct StandEmitter
{
    float4 a;   // xy rock cell centre (world xz), zw current direction (unit)
    float4 b;   // x amplitude (m), y wave number (rad / m), z tan(wedge half angle), w length of the train (m)
};

static const uint kStandMaxEmit = 1024;
static const float kStandValScale = 100000.0;   // fixed point of the accumulated height x weight (1e-5 m)
static const float kStandWgtScale = 10000.0;    // fixed point of the accumulated weight

// wave part and hump part of one emitter at world xz p: x = wave weight, y = wave value (m), z = hump weight, w = hump value (m)
float4 StandEval(float2 p, StandEmitter em)
{
    float2 r = p - em.a.xy;
    float s = dot(r, em.a.zw);
    float n = dot(r, float2(-em.a.w, em.a.z));
    float L = em.b.w;
    if (s < -0.5 || s > L)
    {
        return 0.0;
    }
    float k = em.b.y;
    float lam = 6.2831853 / k;
    float tanT = em.b.z;
    float cosT = rsqrt(1.0 + tanT * tanT);
    float sinT = tanT * cosT;
    float sp = max(s, 0.0);
    // inside the wedge |n| <= s tan(theta) + the rock half width, fading over 0.5 m outside it
    float wedge = saturate(1.0 - (abs(n) - (sp * tanT + 0.3)) / 0.5);
    // along the train: grows over the first third of a crest, dies over about 2.5 crests, cut smoothly before its end
    float env = saturate(sp / (0.3 * lam)) * exp(-sp / (2.5 * lam)) * saturate((L - sp) / (0.5 * lam));
    // crests parallel to the wedge edges (the edge itself is a crest), stacked inward
    float psi = k * (sp * sinT - abs(n) * cosT);
    // the water heaps up just behind the rock on its axis (the rooster tail)
    float ds = s - 0.6 * lam;
    float hump = exp(-n * n / 0.12) * exp(-(ds * ds) / (0.12 * lam * lam));
    return float4(env * wedge, em.b.x * cos(psi), hump, 1.2 * em.b.x);
}

#endif
