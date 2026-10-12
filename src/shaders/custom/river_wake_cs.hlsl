// River v3 wakes (ADR-0037 amendment 18; human 2026-10-12: "build the V from the wave simulation"). A second wave field on the
// fine grid (512 x 512 cells of 0.25 m, toroidal like the waves) whose V behind every rock and leg comes out of the simulation:
//   - the field is carried by the FULL solved current (semi-Lagrangian), so it bends round the obstacles exactly as the flow does
//     (the look the human liked: "the water flow seemed to adapt to the obstacles");
//   - waves run through the water at a slow speed c_w (r12.w, ~0.35 m/s: the speed of the short gravity / capillary waves that draw
//     the V on a real river), h_tt = c_w^2 laplacian(h), reflecting at banks and obstacles;
//   - every water cell touching a rock (geom kind OBSTACLE) or a leg (this frame's waterline contact, t8) holds the water at a
//     raised level A (the stagnation height v^2 / 2g, at least 1 cm at a leg so a walking body in still water leaves one too).
// Where the current is faster than c_w the raised water cannot spread upstream: it is swept into two ridges at the Mach angle
// sin(theta) = c_w / v, a V that opens downstream from the obstacle (narrow in rapids, ~20 degrees at 1 m/s); slower than c_w the
// obstacle only wears a small mound. Damped over a few seconds, so a V is a few metres long. river_surf_cs adds its slope x r12.z.
// Ping-pong: t7 = last frame (x height, y vertical velocity), u0 = this frame.
#define RIVER_NO_TERRAIN
#define RIVER_NO_MAP
#include "river_common.hlsli"

#define FN 512
#define FMASK 511

Texture2D<float4> g_geomIn : register(t2);   // 256^2: x depth, y kind
Texture2D<float4> g_flowIn : register(t6);   // 256^2: xy velocity
Texture2D<float2> g_wakePrev : register(t7); // 512^2: x height, y vertical velocity
Texture2D<uint> g_contactIn : register(t8);  // 512^2: waterline contact this frame (legs; unbound = none)
RWTexture2D<float2> g_wakeOut : register(u0);

static const float kFineCell = 0.25;
static const float kDamp = 0.2;      // 1/s on the vertical velocity: a V lives ~8 m at 1 m/s
static const float kRelax = 0.2;     // 1/s on the height: no slow drift of the mean level

bool InWinF(int2 c, int2 loF)
{
    int2 d = c - loF;
    return all(d >= 0) && all(d < FN);
}

float KindF(int2 c, int2 loF)
{
    return InWinF(c, loF) ? g_geomIn.Load(int3(TexelOf(c >> 1), 0)).y : KIND_NONE;
}

float2 PrevAt(int2 c, int2 loF)
{
    return (InWinF(c, loF) && KindF(c, loF) == KIND_WATER) ? g_wakePrev.Load(int3(uint2(c & FMASK), 0)) : float2(0.0, 0.0);
}

// Catmull-Rom weights at fraction f
float4 CatRom(float f)
{
    float f2 = f * f, f3 = f2 * f;
    return float4(-0.5 * f3 + f2 - 0.5 * f, 1.5 * f3 - 2.5 * f2 + 1.0, -1.5 * f3 + 2.0 * f2 + 0.5 * f, 0.5 * f3 - 0.5 * f2);
}

// the field at a fractional fine position: cubic (Catmull-Rom over 4 x 4 cells), clamped to the 2 x 2 cells round it so it never
// overshoots. Bilinear blurred the V by ~1.4 m over its length (each frame moves the field only ~1/15 of a cell).
float2 PrevCubic(float2 p, int2 loF)
{
    int2 i0 = int2(floor(p));
    float2 f = p - float2(i0);
    float4 wx = CatRom(f.x), wy = CatRom(f.y);
    float2 acc = 0.0;
    float2 lo2 = 1e9, hi2 = -1e9;
    [unroll]
    for (int j = 0; j < 4; ++j)
    {
        float2 row = 0.0;
        [unroll]
        for (int i = 0; i < 4; ++i)
        {
            float2 v = PrevAt(i0 + int2(i - 1, j - 1), loF);
            row += v * wx[i];
            if ((i == 1 || i == 2) && (j == 1 || j == 2))
            {
                lo2 = min(lo2, v);
                hi2 = max(hi2, v);
            }
        }
        acc += row * wy[j];
    }
    return clamp(acc, lo2, hi2);
}

// solved velocity at a fine cell centre, bilinear over the 0.5 m cells (window aware)
float2 FlowAt(int2 c, int2 lo)
{
    float2 p = (float2(c) + 0.5) * 0.5 - 0.5;   // fine cell centre in coarse cell units
    int2 i = int2(floor(p));
    float2 f = p - float2(i);
    float2 v00 = InWindow(i, lo) ? g_flowIn.Load(int3(TexelOf(i), 0)).xy : 0.0;
    float2 v10 = InWindow(i + int2(1, 0), lo) ? g_flowIn.Load(int3(TexelOf(i + int2(1, 0)), 0)).xy : 0.0;
    float2 v01 = InWindow(i + int2(0, 1), lo) ? g_flowIn.Load(int3(TexelOf(i + int2(0, 1)), 0)).xy : 0.0;
    float2 v11 = InWindow(i + int2(1, 1), lo) ? g_flowIn.Load(int3(TexelOf(i + int2(1, 1)), 0)).xy : 0.0;
    return lerp(lerp(v00, v10, f.x), lerp(v01, v11, f.x), f.y);
}

[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
    int2 t = int2(id.xy);
    int2 lo = WinLo();
    int2 loF = lo * 2;
    int2 c = loF + ((t - loF) & FMASK);
    int2 d = c - loF;
    float dt = r5.y;
    bool fresh = any(d < 6) || any(d > FN - 7);   // not in last frame's window (the texel holds data from 512 cells away)
    if (r12.z <= 0.0 || fresh || dt <= 0.0 || KindF(c, loF) != KIND_WATER)
    {
        g_wakeOut[id.xy] = float2(0.0, 0.0);
        return;
    }
    float2 u = FlowAt(c, lo);
    float sp = length(u);
    u = sp > 4.0 ? u * (4.0 / sp) : u;

    // carried by the full current
    float2 hv = PrevCubic(float2(c) - u * dt / kFineCell, loF);

    // slow waves through the water, reflecting at banks and obstacles; and is a rock or a leg right here?
    float h0 = g_wakePrev.Load(int3(t, 0)).x;
    float lap = 0.0;
    float2 toRock = 0.0;   // sum of the directions to rock neighbours
    float edge = 0.0;
    [unroll]
    for (int k = 0; k < 4; ++k)
    {
        int2 o = k == 0 ? int2(-1, 0) : (k == 1 ? int2(1, 0) : (k == 2 ? int2(0, -1) : int2(0, 1)));
        float kn = KindF(c + o, loF);
        if (kn == KIND_WATER)
        {
            lap += PrevAt(c + o, loF).x - h0;
        }
        edge = max(edge, kn == KIND_OBSTACLE ? 1.0 : 0.0);
        toRock += kn == KIND_OBSTACLE ? float2(o) : 0.0;
    }
    float cw = max(r12.w, 0.05);
    float vNew = (hv.y + cw * cw * lap / (kFineCell * kFineCell) * dt) * exp(-kDamp * dt);
    float hNew = hv.x * exp(-kRelax * dt) + vNew * dt;

    // the source: water held up against a rock or a leg
    float leg = (float)g_contactIn.Load(int3(t, 0));
    float src = max(edge, leg);
    if (src > 0.0)
    {
        float A = min(sp * sp / (2.0 * max(r0.y, 1.0)), 0.08);
        // at a rock: raised where the current runs into it, lowered in its lee (beside it, where the water speeds past, about
        // level): the pressure round a body, so the field keeps its mean level and the V has a crest and a trough
        float facing = (sp > 1e-3 && dot(toRock, toRock) > 0.0) ? dot(normalize(toRock), u / sp) : 0.0;
        A = leg > 0.0 ? max(A, 0.01) : A * facing;
        float pin = src * (1.0 - exp(-dt / 0.05));
        hNew = lerp(hNew, A, pin);
        vNew *= 1.0 - pin;
    }
    float depth = max(g_geomIn.Load(int3(TexelOf(c >> 1), 0)).x, 0.05);
    float lim = min(0.5 * depth, 0.15);
    g_wakeOut[id.xy] = float2(clamp(hNew, -lim, lim), vNew);
}
