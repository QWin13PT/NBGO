// River mud (ADR-0037 amendment 34; human 2026-10-19: "Also add the mud effect you suggested on calmer water"): silt stirred up from
// the bed where something moves through shallow water (legs, hooves, wheels: the wave field's activity, river_wave_cs.hlsl), carried
// by the current with its eddies, spread by the water's mixing and settling back to the bed. In calm water the cloud hangs round
// Snake and slowly spreads; in a current it is drawn out downstream into a plume and thins. The surface shader (river3_surface_ps.hlsl)
// clouds the water with it: the bed fades into the mud's colour along the view path, under the reflection.
// Concentration (1 = a cloud that hides the bed in ~0.5 m of water at strength 1) on the wave field's grid: 512 x 512 cells of
// 0.25 m round the camera, toroidal. MacCormack advection keeps the cloud's billows instead of blurring them away. Per river frame:
//   adv_main  last frame's mud carried one step by the current (semi-Lagrangian) -> the temp
//   fin_main  MacCormack correction (clamped to the cells it came from), mixing, settling, new mud where bodies move
// b2 Fox's scene (the camera), b8 cRiverSim (r0.x 0.5 m cell, r5.x frame, r5.y dt; r20: x how much is stirred up (0 = off),
// y settling time (s, in 0.4 m of water), z mixing, w this map's bed: 1 mud (Africa), 0.5 gravel (Afghanistan)).
// t2 geom (x depth, y kind), t6 flow, t7 mud last frame, t8 wave field (w activity), t10 the temp (fin_main). u0 out.
#define RIVER_NO_TERRAIN
#define RIVER_NO_MAP
#include "river_common.hlsli"
#include "river_foamraft.hlsli"   // RaftHash2 / RaftRand

#define MN 512
static const float kMudCell = 0.25;

Texture2D<float4> g_geomIn : register(t2);
Texture2D<float4> g_flowIn : register(t6);
Texture2D<float> g_mudPrev : register(t7);
Texture2D<float4> g_waveIn : register(t8);
Texture2D<float> g_mudHat : register(t10);
RWTexture2D<float> g_mudOut : register(u0);

int2 MudLo()
{
    return WinLo() * 2;
}

int2 MudCell(int2 t, int2 lo)
{
    return lo + ((t - lo) & (MN - 1));
}

bool MudIn(int2 c, int2 lo)
{
    int2 d = c - lo;
    return all(d >= 0) && all(d < MN);
}

uint2 MudTex(int2 c)
{
    return uint2(c & (MN - 1));
}

float2 FlowCell(int2 c, int2 lo)
{
    return InWindow(c, lo) ? g_flowIn.Load(int3(TexelOf(c), 0)).xy : float2(0.0, 0.0);
}

// the current at world point p (bilinear between the 0.5 m cell centres)
float2 FlowAt(float2 p, int2 lo)
{
    float2 g = p / r0.x - 0.5;
    int2 i0 = int2(floor(g));
    float2 f = g - float2(i0);
    float2 a = lerp(FlowCell(i0, lo), FlowCell(i0 + int2(1, 0), lo), f.x);
    float2 b = lerp(FlowCell(i0 + int2(0, 1), lo), FlowCell(i0 + int2(1, 1), lo), f.x);
    return lerp(a, b, f.y);
}

float MudAt(Texture2D<float> tex, int2 c, int2 lo)
{
    return MudIn(c, lo) ? tex.Load(int3(MudTex(c), 0)) : 0.0;
}

// bilinear at world point p, with the four cells' range (the MacCormack limiter)
float MudSample(Texture2D<float> tex, float2 p, int2 lo, out float mn, out float mx)
{
    float2 g = p / kMudCell - 0.5;
    int2 i0 = int2(floor(g));
    float2 f = g - float2(i0);
    float a = MudAt(tex, i0, lo);
    float b = MudAt(tex, i0 + int2(1, 0), lo);
    float c = MudAt(tex, i0 + int2(0, 1), lo);
    float d = MudAt(tex, i0 + int2(1, 1), lo);
    mn = min(min(a, b), min(c, d));
    mx = max(max(a, b), max(c, d));
    return lerp(lerp(a, b, f.x), lerp(c, d, f.x), f.y);
}

bool MudFresh(int2 c, int2 lo)
{
    // within 3 cells of the window border: not in last frame's window (the texel holds mud from 512 cells away)
    int2 d = c - lo;
    return any(d < 3) || any(d > MN - 4);
}

[numthreads(8, 8, 1)]
void adv_main(uint3 id : SV_DispatchThreadID)
{
    int2 t = int2(id.xy);
    int2 lo = MudLo();
    int2 c = MudCell(t, lo);
    float2 p = (float2(c) + 0.5) * kMudCell;
    float2 v = FlowAt(p, WinLo());
    float mn, mx;
    g_mudOut[id.xy] = MudFresh(c, lo) ? 0.0 : MudSample(g_mudPrev, p - v * r5.y, lo, mn, mx);
}

[numthreads(8, 8, 1)]
void fin_main(uint3 id : SV_DispatchThreadID)
{
    int2 t = int2(id.xy);
    int2 lo = MudLo();
    int2 c = MudCell(t, lo);
    float4 G = g_geomIn.Load(int3(TexelOf(c >> 1), 0));
    if (MudFresh(c, lo) || G.y != KIND_WATER || !InWindow(c >> 1, WinLo()))
    {
        g_mudOut[id.xy] = 0.0;   // banks and rocks: the silt is on the ground there, not in the water
        return;
    }
    float dt = r5.y;
    float2 p = (float2(c) + 0.5) * kMudCell;
    float2 v = FlowAt(p, WinLo());
    // MacCormack: the forward step, corrected by how far stepping it back misses last frame's mud; kept within the cells it came from
    float hat = g_mudHat.Load(int3(t, 0));
    float mn, mx, mn0, mx0;
    float back = MudSample(g_mudHat, p + v * dt, lo, mn, mx);
    MudSample(g_mudPrev, p - v * dt, lo, mn0, mx0);
    float m = clamp(hat + 0.5 * (g_mudPrev.Load(int3(t, 0)) - back), mn0, mx0);
    // the water's mixing spreads the cloud (faster water mixes more)
    float lap = MudAt(g_mudHat, c + int2(1, 0), lo) + MudAt(g_mudHat, c - int2(1, 0), lo) + MudAt(g_mudHat, c + int2(0, 1), lo) +
                MudAt(g_mudHat, c - int2(0, 1), lo) - 4.0 * hat;
    float speed = length(v);
    float kappa = r20.z * (0.004 + 0.02 * speed);   // m^2 / s
    m += min(kappa * dt / (kMudCell * kMudCell), 0.2) * lap;
    // the silt settles back to the bed: in deeper water it has further to fall
    float depth = G.x;
    float tau = max(r20.y * clamp(depth / 0.4, 0.5, 2.5), 0.5);
    m *= exp(-dt / tau);
    // new mud where something moves through shallow water (the wave field's activity: legs arriving and leaving, the current pushing
    // on what stands in it), in puffs: the bed gives way unevenly
    float act = g_waveIn.Load(int3(MudTex(c), 0)).w;
    float shallow = 1.0 - smoothstep(0.7, 1.6, depth);
    float puff = 0.3 + 1.4 * RaftRand(RaftHash2(c, uint(r5.x) * 2654435761u + 5u));
    m += act * shallow * puff * r20.x * r20.w * 3.0 * dt;
    g_mudOut[id.xy] = clamp(m, 0.0, 4.0);
}
