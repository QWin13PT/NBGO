// River v3 waves (ADR-0037 R2): a height field on a FINE world grid (512 x 512 cells of 0.25 m, the same 128 m window as the solver)
// that responds to things standing in the water: legs, a log, a rock someone kicks.
//   h_tt = c^2 laplacian(h) - damping h_t - relaxation h, c = sqrt(g * depth), reflecting at banks and obstacles (zero flux),
//   carried a little by the current (waves drift at drift x flow speed, capped: a wake spreads out round the body, it does not
//   stream away like a dye), driven by CHANGE of waterline contact.
// Contact: obs_main marks every depth pixel 3-50 cm above the river surface in a 0.25 m map (independent of the heightmap). Per fine
// cell, cur = a soft footprint of those marks and bg = its average over the last ~0.3 s; bump = cur - bg is +1 where a leg just
// arrived (water is pushed up in front) and -1 where it just left (the hollow behind). Standing still or a static rock: cur == bg,
// no source, so a rock makes no waves (its effect is the steady Bernoulli dip / bulge of the solved flow), and a wake dies about
// a second after the body stops: the deformation follows the legs instead of leaving a trail.
// Ping-pong: t7 = last frame (x height, y vertical velocity, z bg footprint, w activity 0..1 for the foam), u0 = this frame.
// The same frame's contact also acts like a rock in the current, with no delay (human 2026-10-09: "the player should impact the
// water the same way rocks do, right away"): u1 = a steady bow height (water piles up on the upstream side of a leg and dips on the
// downstream side, from the flow component towards the contact), and the activity also carries how hard the current hits the
// contact (impact), so the foam appears on the upstream side at once.
#define RIVER_NO_TERRAIN
#define RIVER_NO_MAP
#include "river_common.hlsli"

#define FN 512
#define FMASK 511

Texture2D<float> g_bedIn : register(t1);     // 256^2: riverbed height (for the waterfall plunge)
Texture2D<float4> g_geomIn : register(t2);   // 256^2: x depth, y kind
Texture2D<float4> g_flowIn : register(t6);   // 256^2: xy velocity
Texture2D<float4> g_wavePrev : register(t7); // 512^2
Texture2D<uint> g_contactIn : register(t8);  // 512^2: 1 where the waterline contact map was marked this frame
RWTexture2D<float4> g_waveOut : register(u0);
RWTexture2D<float> g_bowOut : register(u1);       // 512^2: steady bow height around contact (m)

static const float kFineCell = 0.25;

int2 WorldCellF(int2 t, int2 loF)
{
    return loF + ((t - loF) & FMASK);
}

bool InWinF(int2 c, int2 loF)
{
    int2 d = c - loF;
    return all(d >= 0) && all(d < FN);
}

uint2 TexF(int2 c)
{
    return uint2(c & FMASK);
}

float4 PrevAt(int2 c, int2 loF)
{
    return InWinF(c, loF) ? g_wavePrev.Load(int3(TexF(c), 0)) : float4(0.0, 0.0, 0.0, 0.0);
}

bool IsWaterF(int2 c, int2 loF)
{
    return InWinF(c, loF) && g_geomIn.Load(int3(TexelOf(c >> 1), 0)).y == KIND_WATER;
}

float ContactAt(int2 c, int2 loF)
{
    return InWinF(c, loF) ? (float)g_contactIn.Load(int3(TexF(c), 0)) : 0.0;
}

// soft footprint of the contact marks: 3 x 3 binomial, boosted so that a single marked cell (a boot) already counts for most
float Footprint(int2 c, int2 loF)
{
    float s = 0.0;
    [unroll]
    for (int j = -1; j <= 1; ++j)
    {
        [unroll]
        for (int i = -1; i <= 1; ++i)
        {
            float w = (2.0 - abs(float(i))) * (2.0 - abs(float(j)));   // 1 2 1 / 2 4 2 / 1 2 1
            s += w * ContactAt(c + int2(i, j), loF);
        }
    }
    return saturate(s * (3.0 / 16.0));
}

[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
    int2 t = int2(id.xy);
    int2 loF = WinLo() * 2;
    int2 c = WorldCellF(t, loF);
    int2 cc = c >> 1;
    int2 lo = WinLo();
    float dt = r5.y;
    int2 d = c - loF;
    bool fresh = any(d < 6) || any(d > FN - 7);   // not in last frame's window: the texel holds data from 512 cells away
    float4 P = fresh ? float4(0.0, 0.0, 0.0, 0.0) : g_wavePrev.Load(int3(t, 0));
    float cur = Footprint(c, loF);
    float bump = cur - P.z;
    bump = sign(bump) * max(abs(bump) - 0.05, 0.0);
    float bg = lerp(P.z, cur, 1.0 - exp(-dt / 0.3));
    float4 G = g_geomIn.Load(int3(TexelOf(cc), 0));
    // contact as an obstacle in the current, this frame: bow height and impact
    float2 u = g_flowIn.Load(int3(TexelOf(cc), 0)).xy;
    float bow = 0.0;
    float impact = 0.0;
    if (r8.x > 0.0 && G.y == KIND_WATER && !fresh)
    {
        [unroll]
        for (int j = -2; j <= 2; ++j)
        {
            [unroll]
            for (int i = -2; i <= 2; ++i)
            {
                if (i == 0 && j == 0)
                {
                    continue;
                }
                float2 o = float2(i, j);
                float k = ContactAt(c + int2(i, j), loF);
                if (k > 0.0)
                {
                    float r2 = dot(o, o);
                    float2 dir = o * rsqrt(r2);
                    float push = dot(u, dir);                     // > 0: the current runs from here into the contact
                    bow += k * push * exp(-r2 / 2.5);
                    if (r2 < 1.5)
                    {
                        impact = max(impact, saturate(push / 1.0));
                    }
                }
            }
        }
        bow = clamp(bow * 0.012, -0.05, 0.05);
    }
    g_bowOut[id.xy] = bow;
    float act = max(lerp(P.w, saturate(abs(bump) * 3.0), 0.35), impact);
    if (fresh || !InWindow(cc, lo) || G.y != KIND_WATER)
    {
        g_waveOut[id.xy] = float4(0.0, 0.0, bg, fresh ? 0.0 : act);
        return;
    }
    // carried a little by the current (semi-Lagrangian, bilinear)
    float2 vel = u * r8.z;
    float sp = length(vel);
    vel = sp > 0.8 ? vel * (0.8 / sp) : vel;
    float2 p = float2(c) - vel * dt / kFineCell;
    int2 i0 = int2(floor(p));
    float2 fr = p - float2(i0);
    float2 a = lerp(PrevAt(i0, loF).xy, PrevAt(i0 + int2(1, 0), loF).xy, fr.x);
    float2 b = lerp(PrevAt(i0 + int2(0, 1), loF).xy, PrevAt(i0 + int2(1, 1), loF).xy, fr.x);
    float2 hv = lerp(a, b, fr.y);

    // wave equation with reflecting boundaries
    float h0 = P.x;
    float lap = 0.0;
    [unroll]
    for (int k = 0; k < 4; ++k)
    {
        int2 o = int2(k == 0 ? -1 : (k == 1 ? 1 : 0), k == 2 ? -1 : (k == 3 ? 1 : 0));
        int2 n = c + o;
        if (IsWaterF(n, loF))
        {
            lap += PrevAt(n, loF).x - h0;
        }
    }
    float depth = max(G.x, 0.05);
    float c2 = min(min(r0.y * depth, 2.0), 0.4 * kFineCell * kFineCell / max(dt * dt, 1e-6));
    float vNew = hv.y + c2 * lap / (kFineCell * kFineCell) * dt;
    // the foot of a waterfall: the falling water kicks the pool up and down in evolving blobs (~0.7 m, a few times a second),
    // so the water churns there and rings run out from it (river_common.hlsli R3Plunge)
    float plunge = r12.x > 0.0 ? saturate(R3Plunge(g_bedIn, g_geomIn, cc, lo) * r12.x) : 0.0;
    if (plunge > 0.0)
    {
        float n = R3Noise3(float3(float2(c) * (kFineCell * 1.4), r4.w * 3.0)) - 0.5;
        vNew += n * 6.0 * plunge * dt;
        act = max(act, plunge);
    }
    vNew *= exp(-r8.y * dt);
    float hNew = hv.x * exp(-r8.w * dt) + vNew * dt + r8.x * bump * dt;
    float lim = min(0.5 * depth, 0.2);
    hNew = clamp(hNew, -lim, lim);
    g_waveOut[id.xy] = float4(hNew, vNew, bg, act);
}
