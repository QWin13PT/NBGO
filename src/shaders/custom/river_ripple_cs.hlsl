// River v3 fine ripples (ADR-0037 round 6): the centimetre waves round a leg in the water, the rings when you wade and the V of
// small waves behind a leg standing in a current (human 2026-10-09: "how about water ripples?"; the 0.25 m wave field of
// river_wave_cs only makes waves of half a metre and longer).
// Grid: 512 x 512 cells of 4 cm (20.5 m) round the camera, world-anchored and toroidal like the rest of river v3:
// texel = world cell & 511; every texel carries the stamp of the 20.48 m world tile its data belongs to, so a texel the window
// has just wrapped onto starts from rest instead of showing waves from 20 m away.
// Two layers, because real ripples are dispersive (human 2026-10-09 after the one-layer build: "rings do not spread"): a wader
// sends out short, slow ripples (layer A, ~0.35 m/s: the wake close to the legs, the V behind a leg in a current) and longer,
// faster waves (layer B, ~0.7 m/s) that outrun a walking body and spread as rings. With one speed of 0.4 m/s a body walking
// at 1.2 m/s outran all of it and the waves stayed in a narrow wedge behind it.
// State t10 / u0 (hA, vA, hB, vB): heights (m) and vertical velocities (m/s); meta t11 / u1 (last frame's contact mask, stamp).
// Per frame, after the coarse flow is solved:
//   mask_main    waterline contact of this frame (obs_main u4: depth pixels 2-30 cm above the river surface, 4 cm cells) ->
//                a smoothed mask m (3 x 3 binomial: the legs' outline in the water, not single depth pixels)
//   advect_main  the ripples are carried by the solved current (full speed: waves travel on the water). Semi-Lagrangian with a
//                Catmull-Rom (cubic) read, clamped to the four nearest values: a bilinear read loses ripples of a few cells within
//                frames, the clamp keeps the cubic from ringing
//   wave_main    wave equation per layer (9-point Laplacian: round rings), damping; sources move the water LEVEL at once:
//                  - this frame's change of the mask (a leg arriving raises the level, leaving lowers it by as much: rings and no
//                    raised trail; a push on the water's speed left one, and a change smoothed over 0.15 s made only flat swells),
//                  - the current running into the mask (u . grad m: the water piles up on the upstream side of a leg or rock and
//                    drops behind it): in a current a still leg sheds the V of small waves real streams show;
//                dry cells (banks, outside the river) hold still water, so ripples stop at the shore.
// Read by river3_surface_ps.hlsl (t21: hA + hB) as extra normal detail, faded with distance and pixel footprint.
// Constants (river_constants.hlsli): r0.x coarse cell, r5.y dt, r11 = (normal gain, speed A, damping, source),
// r10.z speed B, r10.w share of the source that goes to layer B.
#define RIVER_NO_TERRAIN
#define RIVER_NO_MAP
#include "river_common.hlsli"

#define PN 512
#define PMASK 511

Texture2D<float4> g_geomIn : register(t2);       // 256^2: y kind
Texture2D<float4> g_flowIn : register(t6);       // 256^2: xy solved velocity (m/s)
Texture2D<uint> g_contactIn : register(t8);      // 512^2: this frame's waterline contact (mask_main)
Texture2D<float> g_maskIn : register(t9);        // 512^2: smoothed contact (wave_main)
Texture2D<float4> g_stateIn : register(t10);     // 512^2: state (advect_main) / advected state (wave_main)
Texture2D<float2> g_metaIn : register(t11);      // 512^2: last mask, stamp (advect_main)
RWTexture2D<float> g_maskOut : register(u0);     // mask_main
RWTexture2D<float4> g_stateOut : register(u0);   // advect_main -> temp, wave_main -> state
RWTexture2D<float2> g_metaRW : register(u1);     // wave_main: read own texel, write own texel

static const float kRipCell = 0.04;

int2 RipLo()
{
    return int2(floor(FoxEye().xz / kRipCell)) - PN / 2;
}

int2 RipCell(int2 t, int2 lo)
{
    return lo + ((t - lo) & PMASK);
}

bool InRip(int2 c, int2 lo)
{
    int2 d = c - lo;
    return all(d >= 0) && all(d < PN);
}

// which 20.48 m world tile a cell's data belongs to (exact in float32: < 2^20)
float RipStamp(int2 c)
{
    int2 tile = int2(floor(float2(c) / float(PN)));
    return 1.0 + float((tile.x + 512) * 1024 + (tile.y + 512));
}

// last frame's state of a world cell (zero outside the window or where the texel holds another tile's data)
float4 OldStateAt(int2 c, int2 lo)
{
    if (!InRip(c, lo))
    {
        return 0.0;
    }
    float stamp = g_metaIn.Load(int3(c & PMASK, 0)).y;
    return abs(stamp - RipStamp(c)) < 0.5 ? g_stateIn.Load(int3(c & PMASK, 0)) : float4(0.0, 0.0, 0.0, 0.0);
}

// this frame's advected state (advect_main wrote every texel of the window)
float4 NewStateAt(int2 c, int2 lo)
{
    return InRip(c, lo) ? g_stateIn.Load(int3(c & PMASK, 0)) : float4(0.0, 0.0, 0.0, 0.0);
}

float MaskAt(int2 c, int2 lo)
{
    return InRip(c, lo) ? g_maskIn.Load(int3(c & PMASK, 0)) : 0.0;
}

float ContactAt(int2 c, int2 lo)
{
    return InRip(c, lo) ? (float)g_contactIn.Load(int3(c & PMASK, 0)) : 0.0;
}

// coarse fields (0.5 m cells, window aware), bilinear at a world position
float4 CoarseAt(Texture2D<float4> tex, int2 c, int2 lo)
{
    return InWindow(c, lo) ? tex.Load(int3(TexelOf(c), 0)) : float4(0.0, 0.0, 0.0, 0.0);
}

float WaterAt(int2 c, int2 lo)
{
    return (InWindow(c, lo) && g_geomIn.Load(int3(TexelOf(c), 0)).y == KIND_WATER) ? 1.0 : 0.0;
}

void CoarseFlowWater(float2 xz, out float2 u, out float water)
{
    int2 lo = WinLo();
    float2 p = xz / r0.x - 0.5;
    int2 i = int2(floor(p));
    float2 f = p - float2(i);
    float4 a = lerp(CoarseAt(g_flowIn, i, lo), CoarseAt(g_flowIn, i + int2(1, 0), lo), f.x);
    float4 b = lerp(CoarseAt(g_flowIn, i + int2(0, 1), lo), CoarseAt(g_flowIn, i + int2(1, 1), lo), f.x);
    u = lerp(a, b, f.y).xy;
    water = lerp(lerp(WaterAt(i, lo), WaterAt(i + int2(1, 0), lo), f.x), lerp(WaterAt(i + int2(0, 1), lo), WaterAt(i + int2(1, 1), lo), f.x), f.y);
}

float RipDt()
{
    return min(r5.y, 0.033);   // stability of the explicit wave step (c dt / dx below ~0.6 for layer B); a slower frame runs slow motion
}

// ------------------------------------------------------------------ mask
[numthreads(8, 8, 1)]
void mask_main(uint3 id : SV_DispatchThreadID)
{
    int2 lo = RipLo();
    int2 c = RipCell(int2(id.xy), lo);
    float m = 0.0;
    [unroll]
    for (int y = -1; y <= 1; ++y)
    {
        [unroll]
        for (int x = -1; x <= 1; ++x)
        {
            m += ContactAt(c + int2(x, y), lo) * ((x == 0 ? 2.0 : 1.0) * (y == 0 ? 2.0 : 1.0));
        }
    }
    g_maskOut[id.xy] = saturate(m / 16.0 * 2.0);   // a cell fully inside a leg (or half its neighbours) reads 1
}

// ------------------------------------------------------------------ advection by the current
float4 CatmullRom(float t)
{
    float t2 = t * t;
    float t3 = t2 * t;
    return float4(-0.5 * t3 + t2 - 0.5 * t, 1.5 * t3 - 2.5 * t2 + 1.0, -1.5 * t3 + 2.0 * t2 + 0.5 * t, 0.5 * t3 - 0.5 * t2);
}

[numthreads(8, 8, 1)]
void advect_main(uint3 id : SV_DispatchThreadID)
{
    int2 lo = RipLo();
    int2 c = RipCell(int2(id.xy), lo);
    float2 xz = (float2(c) + 0.5) * kRipCell;
    float4 s = OldStateAt(c, lo);
    float2 u;
    float water;
    CoarseFlowWater(xz, u, water);
    float dt = RipDt();
    if (dot(u, u) * dt * dt > 1e-6)
    {
        float2 p = (xz - u * dt) / kRipCell - 0.5;   // departure point, cell coordinates
        int2 i = int2(floor(p));
        float2 f = p - float2(i);
        float4 wx = CatmullRom(f.x);
        float4 wz = CatmullRom(f.y);
        float4 acc = 0.0;
        float4 lo4 = 1e9, hi4 = -1e9;
        [unroll]
        for (int b = 0; b < 4; ++b)
        {
            float4 row = 0.0;
            [unroll]
            for (int a = 0; a < 4; ++a)
            {
                float4 q = OldStateAt(i + int2(a - 1, b - 1), lo);
                row += q * wx[a];
                if ((a == 1 || a == 2) && (b == 1 || b == 2))
                {
                    lo4 = min(lo4, q);
                    hi4 = max(hi4, q);
                }
            }
            acc += row * wz[b];
        }
        s = clamp(acc, lo4, hi4);
    }
    g_stateOut[id.xy] = s;
}

// ------------------------------------------------------------------ waves
// 9-point (isotropic) Laplacian of the heights of both layers (x: A, y: B): rings stay round instead of turning square
float2 Laplacian(int2 c, int2 lo, float2 h0)
{
    float2 e = NewStateAt(c + int2(-1, 0), lo).xz + NewStateAt(c + int2(1, 0), lo).xz +
               NewStateAt(c + int2(0, -1), lo).xz + NewStateAt(c + int2(0, 1), lo).xz;
    float2 k = NewStateAt(c + int2(-1, -1), lo).xz + NewStateAt(c + int2(1, -1), lo).xz +
               NewStateAt(c + int2(-1, 1), lo).xz + NewStateAt(c + int2(1, 1), lo).xz;
    return (4.0 * e + k - 20.0 * h0) / (6.0 * kRipCell * kRipCell);
}

[numthreads(8, 8, 1)]
void wave_main(uint3 id : SV_DispatchThreadID)
{
    int2 lo = RipLo();
    int2 c = RipCell(int2(id.xy), lo);
    float2 xz = (float2(c) + 0.5) * kRipCell;
    float4 s = NewStateAt(c, lo);
    float stamp = RipStamp(c);
    float2 meta = g_metaRW[id.xy];
    float m = MaskAt(c, lo);
    float mPrev = abs(meta.y - stamp) < 0.5 ? meta.x : m;   // a texel just wrapped onto: no change of contact yet
    float2 u;
    float water;
    CoarseFlowWater(xz, u, water);
    float dt = RipDt();
    if (water <= 0.0 || r11.x <= 0.0)
    {
        g_stateOut[id.xy] = 0.0;
        g_metaRW[id.xy] = float2(m, stamp);
        return;
    }
    float2 lap = Laplacian(c, lo, s.xz);
    // sources: this frame's change of the legs' outline, and the current running into it
    float dm = m - mPrev;
    dm = sign(dm) * max(abs(dm) - 0.1, 0.0);                         // flicker of single depth pixels makes no ripples
    float2 gm = float2(MaskAt(c + int2(1, 0), lo) - MaskAt(c + int2(-1, 0), lo),
                       MaskAt(c + int2(0, 1), lo) - MaskAt(c + int2(0, -1), lo)) / (2.0 * kRipCell);
    float push = clamp(dot(u, gm), -40.0, 40.0);                     // 1/s: the current into (+) / out of (-) the contact
    float src = r11.w * (dm + 0.5 * push * dt);                      // metres of water level moved this frame
    float shareB = saturate(r10.w);
    float2 c2 = float2(r11.y * r11.y, r10.z * r10.z);
    float2 v = s.yw + c2 * lap * dt;
    v *= exp(-float2(r11.z, 0.7 * r11.z) * dt);
    float2 h = s.xz + v * dt + src * float2(1.0 - shareB, shareB);
    h *= exp(-0.1 * dt);                                             // a slow return to rest (no lasting offsets)
    h *= water;                                                      // dry cells hold still water; the edge of the river damps
    v *= water;
    g_stateOut[id.xy] = float4(clamp(h.x, -0.03, 0.03), clamp(v.x, -1.0, 1.0), clamp(h.y, -0.03, 0.03), clamp(v.y, -1.0, 1.0));
    g_metaRW[id.xy] = float2(m, stamp);
}
