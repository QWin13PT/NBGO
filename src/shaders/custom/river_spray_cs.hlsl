// River v3 spray (ADR-0037, round 5): water thrown up where the current hits something, at EVERY rock, log and leg - Fox only
// throws its spray particles at the rocks an artist placed an emitter on (human 2026-10-09: "remove that and make it procedural,
// so it applies to every rock"). Feeds the spray particles of the ocean (water_spray.hlsli; moved by water_spray_cs, drawn by
// water_spray_vs / water_spray_ps with MGSVCS_SPRAY_RIVER), one thread per coarse cell (256 x 256 x 0.5 m, river_common.hlsli):
//   - a water cell beside an obstacle throws spray in proportion to how hard the free stream runs into that face (authored flow
//     towards the obstacle, above ~0.6 m/s: slow water only foams). The drops leave the face upwards and back against the stream,
//     a mist puff with them when the hit is hard;
//   - bodies: the wave field's activity (legs arriving and leaving, the current against standing legs) throws smaller splashes.
// Particles carry the water level they came from (info.w): water_spray_cs kills them when they fall back into the river.
// t0 river map (w = surface height), t2 geom (x depth, y kind, zw authored flow), t8 fine wave field (w = activity),
// u0 particles, u1 particle counter. r10.x = spray amount (0 = none), r5.x frame, r5.y dt.
#define RIVER_NO_TERRAIN
#include "river_common.hlsli"
#include "water_spray.hlsli"

Texture2D<float4> g_geomIn : register(t2);
Texture2D<float4> g_waveIn : register(t8);
RWStructuredBuffer<SprayParticle> g_spray : register(u0);
RWBuffer<uint> g_sprayCount : register(u1);

uint SprayHash(uint3 v)
{
    uint h = (v.x * 73856093u) ^ (v.y * 19349663u) ^ (v.z * 83492791u);
    h ^= h >> 13;
    h *= 0x5bd1e995u;
    h ^= h >> 15;
    return h;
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
    if (G.y != KIND_WATER || r10.x <= 0.0)
    {
        return;
    }
    float4 rc = RiverCell(c);
    if (rc.z < 0.5)
    {
        return;   // no surface height here this frame
    }
    // the hardest hit on a neighbouring obstacle face: speed of the free stream into it (m/s) and the direction of that face
    float hit = 0.0;
    float2 toFace = 0.0;
    [unroll]
    for (int k = 0; k < 4; ++k)
    {
        int2 o = int2(k == 0 ? -1 : (k == 1 ? 1 : 0), k == 2 ? -1 : (k == 3 ? 1 : 0));
        if (GeomAt(c + o, lo).y == KIND_OBSTACLE)
        {
            float into = dot(G.zw, float2(o));
            if (into > hit)
            {
                hit = into;
                toFace = float2(o);
            }
        }
    }
    // bodies: the fine wave field's activity over this cell (2 x 2 fine cells)
    int2 f0 = int2(TexelOf(c)) * 2;
    float act = 0.25 * (g_waveIn.Load(int3(f0, 0)).w + g_waveIn.Load(int3(f0 + int2(1, 0), 0)).w +
                        g_waveIn.Load(int3(f0 + int2(0, 1), 0)).w + g_waveIn.Load(int3(f0 + int2(1, 1), 0)).w);
    float rock = saturate((hit - 0.6) / 2.0);
    float body = saturate((act - 0.15) / 0.6);
    // pairs (drops + mist) per second from this cell: a 3 m/s stream square on a rock face ~8, a wading leg ~5
    float rate = (8.0 * rock * rock + 5.0 * body * body) * r10.x;
    uint h = SprayHash(uint3(asuint(c.x), asuint(c.y), uint(r5.x)));
    float rnd = (h >> 8) / 16777215.0;
    if (rate <= 0.0 || rnd > rate * r5.y)
    {
        return;
    }
    uint idx;
    InterlockedAdd(g_sprayCount[0], 2u, idx);
    idx &= (SPRAY_N - 2u);
    uint h2 = SprayHash(uint3(h, asuint(c.x) + 7u, uint(r5.x) + 31u));
    float r1 = (h2 & 0xffu) / 255.0;
    float r2 = ((h2 >> 8) & 0xffu) / 255.0;
    float r3 = ((h2 >> 16) & 0xffu) / 255.0;
    bool fromRock = rock * rock * 8.0 >= body * body * 5.0;
    float2 side = float2(-toFace.y, toFace.x);
    float3 vel;
    float3 at;
    float size;
    float level = rc.w;
    if (fromRock)
    {
        // off the face: up, back against the stream and out to the sides (the sheet that splits around the rock)
        float up = hit * (0.45 + 0.45 * r1);
        float2 back = -toFace * hit * (0.15 + 0.3 * r2) + side * hit * (r3 - 0.5) * 0.6;
        vel = float3(back.x, up, back.y);
        float2 p = CellCentre(c) + toFace * (0.2 * r0.x) + side * (r3 - 0.5) * r0.x;
        at = float3(p.x, level + 0.04, p.y);
        size = 0.8 + 0.6 * rock;
    }
    else
    {
        // a leg: a short splash up and around, carried a little by the current
        float up = 0.7 + 1.1 * body * r1;
        float a = r2 * 6.2831853;
        float2 out2 = float2(cos(a), sin(a)) * (0.3 + 0.6 * r3) + G.zw * 0.25;
        vel = float3(out2.x, up, out2.y);
        float2 p = CellCentre(c) + (float2(r1, r3) - 0.5) * r0.x;
        at = float3(p.x, level + 0.04, p.y);
        size = 0.6 + 0.3 * body;
    }
    float life = 0.6 + 0.6 * r2;
    SprayParticle sp;
    sp.posLife = float4(at, life);
    sp.velMax = float4(vel, life);
    sp.info = float4(0.0, size, r1, level);   // drops; w = the water level they fall back into
    g_spray[idx] = sp;
    // no mist puff from river hits (the slot is written dead): at every rock and leg the faint puffs piled up into white glows
    // over the water (human 2026-10-09 screenshots), and Fox's own river spray has none - its drops carry the look
    float mlife = 0.0;
    sp.posLife = float4(at + float3(0.0, 0.15, 0.0), mlife);
    sp.velMax = float4(vel * float3(0.4, 0.45, 0.4), mlife);
    sp.info = float4(1.0, size, r2, level);
    g_spray[idx + 1u] = sp;
}
