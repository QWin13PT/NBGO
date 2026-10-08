// River v3 waves (ADR-0037 R2): a height field on the solver's world grid that responds to things moving through the water.
//   h_tt = c^2 laplacian(h) - damping h_t - relaxation h, c = sqrt(g * depth) (scaled), carried downstream by the solved flow,
//   reflecting at banks and obstacles (zero flux),
//   driven by displaced water: when a body (Snake, an NPC, a log drifting in) enters or leaves a cell, the water around it is pushed
//   up or sucked down, which makes the bow wave in front of a wading body and the ripples behind it.
// Only cells that were OBSERVED both last frame and this frame count (obstacle state age 0): a rock that the camera sees for the
// first time must not look like something that fell in. Static rocks therefore make no waves; their effect is the steady
// Bernoulli dip / bulge of the solved flow.
// Ping-pong: t7 = last frame (x height, y vertical velocity, z observed obstacle state: -1 unseen, 0 clear, 1 obstacle), u0 = this frame.
#define RIVER_NO_TERRAIN
#define RIVER_NO_MAP
#include "river_common.hlsli"

Texture2D<float4> g_geomIn : register(t2);   // x depth, y kind, zw authored flow
Texture2D<float4> g_flowIn : register(t6);   // xy velocity, z Bernoulli, w Froude
Texture2D<float4> g_wavePrev : register(t7);
RWTexture2D<float4> g_waveOut : register(u0);
RWStructuredBuffer<float2> g_obsState : register(u1);   // x top height of the remembered prop, y frames since observed (0 = seen now)

float4 PrevAt(int2 c, int2 lo)
{
    return InWindow(c, lo) ? g_wavePrev.Load(int3(TexelOf(c), 0)) : float4(0.0, 0.0, -1.0, 0.0);
}

// obstacle state of a cell this frame: -1 not observed now, 0 observed clear, 1 observed obstacle
float OccNow(int2 c, int2 lo)
{
    if (!InWindow(c, lo))
    {
        return -1.0;
    }
    uint2 t = TexelOf(c);
    float2 os = g_obsState[t.y * RN + t.x];
    if (os.y > 0.5)
    {
        return -1.0;
    }
    return g_geomIn.Load(int3(t, 0)).y == KIND_OBSTACLE ? 1.0 : 0.0;
}

bool IsWater(int2 c, int2 lo)
{
    return InWindow(c, lo) && g_geomIn.Load(int3(TexelOf(c), 0)).y == KIND_WATER;
}

[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
    int2 t = int2(id.xy);
    int2 lo = WinLo();
    int2 c = WorldCell(t, lo);
    float4 G = g_geomIn.Load(int3(t, 0));
    float occ = OccNow(c, lo);
    int2 d = c - lo;
    bool fresh = any(d < 3) || any(d > RN - 4);   // not in last frame's window: the texel holds data from 256 cells away
    if (G.y != KIND_WATER || fresh)
    {
        g_waveOut[id.xy] = float4(0.0, 0.0, occ, 0.0);
        return;
    }
    float dt = r5.y;
    float2 vel = g_flowIn.Load(int3(t, 0)).xy;
    // carried by the flow (semi-Lagrangian, bilinear)
    float2 p = float2(c) - vel * dt / r0.x;
    int2 i0 = int2(floor(p));
    float2 fr = p - float2(i0);
    float2 a = lerp(PrevAt(i0, lo).xy, PrevAt(i0 + int2(1, 0), lo).xy, fr.x);
    float2 b = lerp(PrevAt(i0 + int2(0, 1), lo).xy, PrevAt(i0 + int2(1, 1), lo).xy, fr.x);
    float2 hv = lerp(a, b, fr.y);

    // wave equation with reflecting boundaries
    float h0 = PrevAt(c, lo).x;
    float lap = 0.0;
    float src = 0.0;
    [unroll]
    for (int k = 0; k < 4; ++k)
    {
        int2 o = int2(k == 0 ? -1 : (k == 1 ? 1 : 0), k == 2 ? -1 : (k == 3 ? 1 : 0));
        int2 n = c + o;
        if (IsWater(n, lo))
        {
            lap += PrevAt(n, lo).x - h0;
        }
        float oPrev = PrevAt(n, lo).z;
        float oNow = OccNow(n, lo);
        if (oPrev > -0.5 && oNow > -0.5)
        {
            src += oNow - oPrev;   // +1: something moved in next to us (water pushed out), -1: it left (water pulled in)
        }
    }
    float depth = max(G.x, 0.05);
    float c2 = min(r0.y * depth, 2.0) * r8.z * r8.z;
    float vNew = hv.y + c2 * lap / (r0.x * r0.x) * dt;
    vNew *= exp(-r8.y * dt);
    float hNew = hv.x * exp(-r8.w * dt) + vNew * dt + r8.x * src;   // slow relaxation: the river carries net volume away
    float lim = min(0.5 * depth, 0.25);
    hNew = clamp(hNew, -lim, lim);
    g_waveOut[id.xy] = float4(hNew, vNew, occ, 0.0);
}
