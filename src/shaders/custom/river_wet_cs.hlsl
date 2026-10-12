// River wet banks (water review 2026-10-11, visual item C; ADR-0037 amendment 11). Real river banks and rocks are dark and glossy
// for a band above the waterline: a few centimetres along calm water, higher where the current is fast, much higher where it
// hits a rock and throws foam, and wherever a wader splashed, drying slowly afterwards.
//
// One thread per cell of the combine's wet-line map: 256 x 256 cells of g_wet0.w / 256 m (64 m / 0.25 m) round the camera,
// toroidal (texel = world cell & 255, the addressing of the sea's wet line that water_caustics.hlsli already reads at t21).
// For each cell it looks for river water (river v3's solver grid, 0.5 m cells) within kReach metres and writes:
//   x = wet top (world height, m): the highest the water reaches here, lower farther from the water; -1e9 = dry
//   y = river surface height under it (m) or -1e9: below it the bed is seen through Fox's water, so the combine leaves it alone
//   z = window stamp of the 64 m tile this texel holds (the toroidal map also holds old data from 64 m away)
// The previous frame's map (t9) dries by g_wet0.y m/s (a splash recedes; calm water keeps re-wetting its band).
//
// Inputs: b2 Fox's scene constants of the combine (g_eyepos), b8 cRiverSim (r0.x = 0.5 m cells), b10 cRiverWet,
//         t1 bed (R32F), t2 geom (x depth, y kind), t6 flow (xy velocity), t7 foam (R32F), t8 waves (512^2 x 0.25 m, w = activity),
//         t9 previous wet map. Output u0 (RGBA32F).
#define RIVER_NO_TERRAIN
#define RIVER_NO_MAP
#include "river_common.hlsli"

cbuffer cRiverWet : register(b10)
{
    float4 g_wet0;   // x dt (s), y drying speed (m/s), z strength (0 = off: write dry), w wet map size (m)
    float4 g_wet1;   // x waves bound (1 / 0)
};

Texture2D<float> g_bed : register(t1);
Texture2D<float4> g_geom : register(t2);
Texture2D<float4> g_flow : register(t6);
Texture2D<float> g_foam : register(t7);
Texture2D<float4> g_wave : register(t8);
Texture2D<float4> g_wetPrev : register(t9);
RWTexture2D<float4> g_wetOut : register(u0);

#define WN 256
static const float kReach = 1.25;   // m: how far from the water a bank can still be wet (run-up, splash)

float WetStamp(int2 tile)
{
    return 1.0 + float((tile.x + 2048) * 4096 + (tile.y + 2048));   // exact in float32 (< 2^24)
}

[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
    int2 t = int2(id.xy);
    float cell = g_wet0.w / WN;
    int2 lo = int2(floor(g_eyepos.xz / cell)) - WN / 2;
    int2 wc = lo + ((t - lo) & (WN - 1));            // world cell this texel holds now
    float2 xz = (float2(wc) + 0.5) * cell;
    float stamp = WetStamp(int2(floor(float2(wc) / WN)));

    float wetTop = -1e9;
    float surfY = -1e9;
    if (g_wet0.z > 0.0)
    {
        int2 rlo = int2(floor(g_eyepos.xz / r0.x)) - RN / 2;   // the solver's window (last frame's; edges may be stale)
        int2 rc = int2(floor(xz / r0.x));
        float bestD = 1e9;
        [loop]
        for (int dy = -3; dy <= 3; ++dy)
        {
            [loop]
            for (int dx = -3; dx <= 3; ++dx)
            {
                int2 c = rc + int2(dx, dy);
                if (!InWindow(c, rlo + 2))
                {
                    continue;
                }
                float4 g = g_geom.Load(int3(TexelOf(c), 0));
                if (g.y != KIND_WATER || g.x < 0.02)
                {
                    continue;
                }
                float2 cc = CellCentre(c);
                float2 dv = abs(xz - cc) - 0.5 * r0.x;   // distance to the water cell's square, not its centre
                float d = length(max(dv, 0.0));
                if (d > kReach)
                {
                    continue;
                }
                float surface = g_bed.Load(int3(TexelOf(c), 0)) + g.x;
                float2 v = g_flow.Load(int3(TexelOf(c), 0)).xy;
                float foam = g_foam.Load(int3(TexelOf(c), 0));
                float act = 0.0;
                if (g_wet1.x > 0.5)
                {
                    int2 fc = int2(floor(cc / 0.25));
                    act = g_wave.Load(int3(fc & 511, 0)).w;
                }
                // how high the water reaches at its edge: a damp band along calm water, run-up where it flows fast,
                // splashes where it throws foam (it hits a rock), a wader's splashes
                float reach = 0.07 + 0.12 * saturate(length(v) / 2.5) + 0.45 * saturate(foam) + 0.3 * saturate(act);
                reach *= g_wet0.z;
                float fall = 1.0 - d / kReach;
                wetTop = max(wetTop, surface + reach * fall * fall);
                if (d < bestD)
                {
                    bestD = d;
                    surfY = surface;
                }
            }
        }
    }
    float4 prev = g_wetPrev.Load(int3(t, 0));
    if (abs(prev.z - stamp) < 0.5 && prev.x > -1e8)
    {
        // a splash recedes slowly; the water's own band is re-wetted every frame
        wetTop = max(wetTop, prev.x - g_wet0.y * g_wet0.x);
        surfY = surfY > -1e8 ? surfY : prev.y;
    }
    g_wetOut[t] = float4(wetTop, surfY, stamp, 0.0);
}
