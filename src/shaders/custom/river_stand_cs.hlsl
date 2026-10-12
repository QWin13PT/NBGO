// Standing waves at rocks (river improvement 1, ADR-0037 amendment 15; the pattern in river_stand.hlsli). Gain r10.w (0 = off).
//   emit_main   one thread per solver cell (256^2 x 0.5 m): a rock / log / body cell (of a rock at least 3 cells big) with water
//               beside it in a current faster than 0.4 m/s becomes an emitter (u0 list, u1 counter at byte 0, at most kStandMaxEmit). The free stream is the AUTHORED
//               flow of its fastest water neighbour (the current that would run there without the rock), the depth from it too.
//   splat_main  one group per emitter: over the train footprint every fine cell (512^2 x 0.25 m, toroidal like the waves) adds
//               weight x height and weight (u2: 512 x 1024 R32_SINT, rows 0-511 value, rows 512-1023 weight; cleared each frame).
// river_surf_cs.hlsl reads value / max(weight, 1) and differentiates it with the waves.
#define RIVER_NO_TERRAIN
#define RIVER_NO_MAP
#include "river_common.hlsli"
#include "river_stand.hlsli"

#define FN 512
#define FMASK 511

Texture2D<float4> g_geomIn : register(t2);   // x depth, y kind, zw authored flow
RWStructuredBuffer<StandEmitter> g_emitOut : register(u0);
RWByteAddressBuffer g_emitCount : register(u1);
RWTexture2D<int> g_standAcc : register(u2);

[numthreads(8, 8, 1)]
void emit_main(uint3 id : SV_DispatchThreadID)
{
    int2 t = int2(id.xy);
    int2 lo = WinLo();
    int2 c = WorldCell(t, lo);
    float4 G = g_geomIn.Load(int3(t, 0));
    if (r10.w <= 0.0 || G.y != KIND_OBSTACLE)
    {
        return;
    }
    float2 a = 0.0;
    float H = 0.0;
    [unroll]
    for (int k = 0; k < 4; ++k)
    {
        int2 o = k == 0 ? int2(-1, 0) : (k == 1 ? int2(1, 0) : (k == 2 ? int2(0, -1) : int2(0, 1)));
        int2 n = c + o;
        if (!InWindow(n, lo))
        {
            continue;
        }
        float4 g = g_geomIn.Load(int3(TexelOf(n), 0));
        if (g.y == KIND_WATER && dot(g.zw, g.zw) > dot(a, a))
        {
            a = g.zw;
            H = g.x;
        }
    }
    float v = length(a);
    if (v < 0.4)
    {
        return;
    }
    // rock size: obstacle cells within 1 m. Lone cells are mostly the heightmap's offsets against the rock meshes (or pebbles):
    // they would lay a full V each and cross-hatch the whole river. A real rock (3+ cells) emits, at full strength from 8 cells
    float n5 = 0.0;
    for (int dy = -2; dy <= 2; ++dy)
    {
        for (int dx = -2; dx <= 2; ++dx)
        {
            int2 n = c + int2(dx, dy);
            n5 += (InWindow(n, lo) && g_geomIn.Load(int3(TexelOf(n), 0)).y == KIND_OBSTACLE) ? 1.0 : 0.0;
        }
    }
    if (n5 < 3.0)
    {
        return;
    }
    float grav = max(r0.y, 1.0);
    H = max(H, 0.05);
    float Fr = v / sqrt(grav * H);
    float tanT = Fr > 1.05 ? rsqrt(Fr * Fr - 1.0) : 0.354;   // Mach wedge, or the Kelvin 19.47 degrees
    tanT = min(tanT, 1.0);
    float sin2 = tanT * tanT / (1.0 + tanT * tanT);
    // at least 1 m: four fine cells per crest (shorter crests are the fine ripples' job)
    float lam = clamp(Fr > 1.05 ? 6.2831853 * H : 6.2831853 * v * v * sin2 / grav, 1.0, 4.0);
    // a share of the stagnation height v^2 / 2g
    float A = clamp(0.35 * v * v / (2.0 * grav), 0.0, 0.08) * saturate(n5 / 8.0);
    float L = clamp(6.0 * lam, 2.0, 8.0);
    uint slot;
    g_emitCount.InterlockedAdd(0, 1u, slot);
    if (slot < kStandMaxEmit)
    {
        StandEmitter e;
        e.a = float4(CellCentre(c), a / v);
        e.b = float4(A, 6.2831853 / lam, tanT, L);
        g_emitOut[slot] = e;
    }
}

StructuredBuffer<StandEmitter> g_emitIn : register(t9);
ByteAddressBuffer g_emitCountIn : register(t10);

[numthreads(64, 1, 1)]
void splat_main(uint3 gid : SV_GroupID, uint3 gt : SV_GroupThreadID)
{
    uint e = gid.x;
    if (r10.w <= 0.0 || e >= min(g_emitCountIn.Load(0), kStandMaxEmit))
    {
        return;
    }
    StandEmitter em = g_emitIn[e];
    float2 o = em.a.xy;
    float2 d = em.a.zw;
    float2 nd = float2(-d.y, d.x);
    float L = em.b.w;
    float W = L * em.b.z + 0.8;
    // the train footprint (s from -0.5 to L, n from -W to W) as a box of fine cells
    float2 c0 = o - d * 0.5 - nd * W, c1 = o - d * 0.5 + nd * W, c2 = o + d * L - nd * W, c3 = o + d * L + nd * W;
    float2 bmin = min(min(c0, c1), min(c2, c3)), bmax = max(max(c0, c1), max(c2, c3));
    int2 f0 = int2(floor(bmin / 0.25)), f1 = int2(floor(bmax / 0.25));
    int2 size = f1 - f0 + 1;
    int total = size.x * size.y;
    int2 loF = WinLo() * 2;
    for (int i = (int)gt.x; i < total; i += 64)
    {
        int2 f = f0 + int2(uint(i) % uint(size.x), uint(i) / uint(size.x));
        int2 dl = f - loF;
        if (any(dl < 0) || any(dl >= FN))
        {
            continue;
        }
        float4 ev = StandEval((float2(f) + 0.5) * 0.25, em);
        float w = ev.x + ev.z;
        if (w > 0.002)
        {
            uint2 tx = uint2(f & FMASK);
            InterlockedAdd(g_standAcc[tx], int(round((ev.x * ev.y + ev.z * ev.w) * kStandValScale)));
            InterlockedAdd(g_standAcc[tx + uint2(0, FN)], int(round(w * kStandWgtScale)));
        }
    }
}
