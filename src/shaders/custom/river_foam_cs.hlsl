// River v3 foam (ADR-0037 R3): a persistent foam amount per cell, carried by the solved flow and fading fast. Foam appears only where
// water IMPACTS something and carries a little further (human 2026-10-08, after seeing rapids foam everywhere in Afghanistan):
//   - impact: a water cell next to an obstacle (rock, log, a body standing still) makes foam in proportion to how hard the free
//     stream runs into that face (dot of the authored flow with the direction to the obstacle); flow along a wall makes none,
//   - bodies in the water: the wave field's activity (legs arriving and leaving, river_wave_cs.hlsl) makes foam where it happens,
//   - optionally the shore (r7.x, default 0): shallow moving water.
// There is no rapids / Froude source and no bank source: fast water alone is not foam.
// World-anchored toroidal grid as river_sim_cs.hlsl (256 x 256 cells of 0.5 m). Ping-pong: t7 = last frame's foam, u0 = this frame's.
// The trail is advected by the flow but its length is capped at about 3 m however fast the water runs.
// The overlay / surface pixel shaders turn the amount into lace.
#define RIVER_NO_TERRAIN
#define RIVER_NO_MAP
#include "river_common.hlsli"

Texture2D<float> g_bedIn : register(t1);     // riverbed height (for the waterfall plunge)
Texture2D<float4> g_geomIn : register(t2);   // x depth, y kind, zw authored flow
Texture2D<float4> g_flowIn : register(t6);   // xy velocity, z Bernoulli, w Froude
Texture2D<float> g_foamPrev : register(t7);
Texture2D<float4> g_waveIn : register(t8);   // 512^2 fine wave field: w = activity
RWTexture2D<float> g_foamOut : register(u0);

float FoamAt(int2 c, int2 lo)
{
    return InWindow(c, lo) ? g_foamPrev.Load(int3(TexelOf(c), 0)) : 0.0;
}

float4 GeomAt(int2 c, int2 lo)
{
    return InWindow(c, lo) ? g_geomIn.Load(int3(TexelOf(c), 0)) : float4(0.0, KIND_NONE, 0.0, 0.0);
}

[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
    int2 t = int2(id.xy);
    int2 lo = WinLo();
    int2 c = WorldCell(t, lo);
    float4 G = g_geomIn.Load(int3(t, 0));
    if (G.y != KIND_WATER)
    {
        g_foamOut[id.xy] = 0.0;
        return;
    }
    float4 f = g_flowIn.Load(int3(t, 0));
    float dt = r5.y;
    float speed = length(f.xy);
    // eddies behind obstacles (river_common.hlsli): the foam swirls in the dead water and lingers there, as it does behind real rocks
    float wake = R3Wake(f.xy, G.zw) * r10.w;
    f.xy += R3EddyVel(CellCentre(c), f.xy, G.zw, r4.w);
    // Cells within 3 of the window border were not in last frame's window (the camera moved): their texel holds foam from
    // 256 cells away. They start empty.
    int2 d = c - lo;
    bool fresh = any(d < 3) || any(d > RN - 4);
    // semi-Lagrangian advection (bilinear, window-aware), then decay; the trail is at most ~3 m long
    float2 p = float2(c) - f.xy * dt / r0.x;
    int2 i0 = int2(floor(p));
    float2 fr = p - float2(i0);
    float a = lerp(FoamAt(i0, lo), FoamAt(i0 + int2(1, 0), lo), fr.x);
    float b = lerp(FoamAt(i0 + int2(0, 1), lo), FoamAt(i0 + int2(1, 1), lo), fr.x);
    float tau = min(max(r6.y, 0.1), 3.0 / max(speed, 0.25)) * (1.0 + 1.5 * saturate(wake));
    float F = fresh ? 0.0 : lerp(a, b, fr.y) * exp(-dt / tau);

    // impact on a static obstacle
    float impact = 0.0;
    [unroll]
    for (int k = 0; k < 4; ++k)
    {
        int2 o = int2(k == 0 ? -1 : (k == 1 ? 1 : 0), k == 2 ? -1 : (k == 3 ? 1 : 0));
        if (GeomAt(c + o, lo).y == KIND_OBSTACLE)
        {
            impact = max(impact, saturate(dot(G.zw, float2(o)) / 1.5));
        }
    }
    // bodies in the water: the wave field's activity over this cell (2 x 2 fine cells)
    int2 f0 = int2(TexelOf(c)) * 2;
    float act = 0.25 * (g_waveIn.Load(int3(f0, 0)).w + g_waveIn.Load(int3(f0 + int2(1, 0), 0)).w +
                        g_waveIn.Load(int3(f0 + int2(0, 1), 0)).w + g_waveIn.Load(int3(f0 + int2(1, 1), 0)).w);
    float shore = (1.0 - smoothstep(0.02, 0.12, G.x)) * saturate(speed) * r7.x * 0.4;
    // the foot of a waterfall: the falling water churns the pool white (river_common.hlsli R3Plunge)
    float plunge = r12.x > 0.0 ? R3Plunge(g_bedIn, g_geomIn, c, lo) * r12.x : 0.0;
    float src = 0.9 * impact + 1.2 * act + shore + 3.0 * plunge;
    g_foamOut[id.xy] = saturate(F + src * r6.z * dt);
}
