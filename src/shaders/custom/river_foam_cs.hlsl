// River v3 foam (ADR-0037 R3): a persistent foam amount per cell, carried by the solved flow, fading over r6.y seconds, fed by
//   - water touching an obstacle (rock, log, Snake, a clump of grass): strong, this is where Fox's river shows nothing today,
//   - rapids: fast shallow water (Froude number above ~0.75),
//   - the shore: shallow moving water and cells next to dry bank, weighted by r7.x (kept low: human 2026-10-05 "banks all
//     white; foam should only appear where water hits a hard surface").
// World-anchored toroidal grid as river_sim_cs.hlsl (256 x 256 cells of 0.5 m). Ping-pong: t7 = last frame's foam, u0 = this frame's.
// Because the foam is advected by the flow, rocks leave foam trails downstream, and slow water behind them keeps it longer.
// The overlay pixel shader (river3_overlay_ps.hlsl) turns the amount into lace.
#include "river_common.hlsli"

Texture2D<float4> g_geomIn : register(t2);   // x depth, y kind, zw authored flow
Texture2D<float4> g_flowIn : register(t6);   // xy velocity, z Bernoulli, w Froude
Texture2D<float> g_foamPrev : register(t7);
RWTexture2D<float> g_foamOut : register(u0);

float FoamAt(int2 c, int2 lo)
{
    return InWindow(c, lo) ? g_foamPrev.Load(int3(TexelOf(c), 0)) : 0.0;
}

float KindAt(int2 c, int2 lo)
{
    return InWindow(c, lo) ? g_geomIn.Load(int3(TexelOf(c), 0)).y : KIND_NONE;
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
    // Cells within 3 of the window border were not in last frame's window (the camera moved): their texel holds foam from
    // 256 cells away. They start empty.
    int2 d = c - lo;
    bool fresh = any(d < 3) || any(d > RN - 4);
    // semi-Lagrangian advection (bilinear, window-aware), then decay (slow water holds its foam longer)
    float2 p = float2(c) - f.xy * dt / r0.x;
    int2 i0 = int2(floor(p));
    float2 fr = p - float2(i0);
    float a = lerp(FoamAt(i0, lo), FoamAt(i0 + int2(1, 0), lo), fr.x);
    float b = lerp(FoamAt(i0 + int2(0, 1), lo), FoamAt(i0 + int2(1, 1), lo), fr.x);
    float tau = max(r6.y, 0.1) * (1.0 + 0.8 * (1.0 - saturate(speed / 0.6)));
    float F = fresh ? 0.0 : lerp(a, b, fr.y) * exp(-dt / tau);

    float move = 0.3 + 0.7 * saturate(speed);
    float shore = (1.0 - smoothstep(0.02, 0.12, G.x)) * move * r7.x;
    float obstacle = 0.0;
    float bank = 0.0;
    [unroll]
    for (int k = 0; k < 4; ++k)
    {
        int2 o = int2(k == 0 ? -1 : (k == 1 ? 1 : 0), k == 2 ? -1 : (k == 3 ? 1 : 0));
        float kn = KindAt(c + o, lo);
        obstacle = max(obstacle, kn == KIND_OBSTACLE ? 1.0 : 0.0);
        bank = max(bank, kn == KIND_BANK ? 1.0 : 0.0);
    }
    float rapids = smoothstep(0.75, 1.25, f.w) * saturate(speed);
    float src = 0.6 * shore + 0.55 * obstacle * move + 0.35 * bank * move * r7.x + 0.6 * rapids;
    g_foamOut[id.xy] = saturate(F + src * r6.z * dt);
}
