// Leg waves (ADR-0077): ripples and foam around the Mother Base legs on ocean v2, ported from Crest Ocean System 4
// (Wave Harmonic and contributors, MIT, github.com/wave-harmonic/crest):
//   step_main   <- Crest Shaders/Resources/UpdateDynWaves.compute (2D wave equation, Courant-clamped deep-water speed,
//                  damping, edge feather, NaN reset) + Shaders/OceanInputs/Resources/DynWavesSphereWaterInteraction.shader
//                  (the push of a body moving through the water, InteractionFalloff)
//   foam_main   <- Crest Shaders/Resources/UpdateFoam.compute (fade, Jacobian whitecaps) + ShapeCombine.compute (the
//                  ripples' horizontal displacement from their slope)
// What is ours: a leg stands still and the WATER moves past it (ocean v2's orbital motion, water_main), so the push uses
// minus the water's velocity; the legs are walls (no water inside); foam is born where the water runs into a leg and
// where the legs' ripples pinch the surface (only the part the ripples add to v2's own whitecaps), and rides the waves.
//
// One window of N x N cells (cell = g_l0.z m) around the camera, NOT toroidal: when the window moves, the passes read the
// previous state at texel + shift (whole cells) and what falls outside is zero, so a ripple leaving one side cannot come
// back on the other (our older field, water_field_cs, wraps its neighbours across the window edge).
// Per frame: [boxes_main (lab / tests)] -> water_main -> step_main x substeps (fixed 60 Hz) -> foam_main.
//
// Textures (all N x N):
//   state  R32G32_FLOAT        x height (m), y vertical speed (m/s)
//   water  R32G32B32A32_FLOAT  xy the water's horizontal velocity (m/s, world xz), zw ocean v2's horizontal displacement
//   shape  R16G16B16A16_FLOAT  x signed distance to the nearest leg (m, < 0 inside), yz outward normal (world xz), w wall
//   foam   R32_FLOAT           foam amount (0..1)
//   out    R16G16B16A16_FLOAT  for the surface: x height (m), yz horizontal displacement (m), w foam

#include "ocean2_game.hlsli"   // b11: ocean v2's settings (cascade scales) for water_main

#define LW_N 256
#define LW_OBS_R 4             // cells searched for the nearest leg (the push only reaches ~2-3 cells)

cbuffer cLegWaves : register(b0)
{
    float4 g_l0;   // xy window origin (world xz of texel 0's corner), z cell size (m), w dt of this pass (s)
    float4 g_l1;   // x wave speed (m/s, Courant-clamped on the CPU), y damping (1/s), z push (leg weight), w unused
    float4 g_l2;   // xy shift (whole cells: texel t reads the previous texel t + shift), z time (s), w 1 = synthetic waves
    float4 g_l3;   // x foam fade (1/s), y pinch foam strength, z pinch coverage, w impact foam strength (per m/s of inflow)
    float4 g_l4;   // x horizontal displacement factor, y its clamp (cells), z impact band (m), w 1 = previous water valid
    float4 g_l5;   // synthetic waves (tests): xy direction, z wavelength (m), w amplitude (m)
    float4 g_l6;   // x boxes (boxes_main), yzw unused
    float4 g_box[8];   // leg boxes (world xz): xy min, zw max
};

SamplerState g_linearWrap : register(s0);

bool LwInside(int2 t)
{
    return all(t >= 0) && all(t < LW_N);
}

// world xz of a texel's centre
float2 LwWorld(int2 t)
{
    return g_l0.xy + (float2(t) + 0.5) * g_l0.z;
}

// Crest: feather towards the window's edge (10 % of it) so ripples fade out there instead of reflecting or streaking
float LwEdgeWeight(int2 t)
{
    float2 uv = (float2(t) + 0.5) / LW_N;
    float2 toEdge = min(uv, 1.0 - uv);
    return lerp(0.95, 1.0, saturate(min(toEdge.x, toEdge.y) / 0.1));
}

// ------------------------------------------------------------------ boxes_main: the legs as boxes (lab and tests)
RWTexture2D<float> g_maskOut : register(u0);

[numthreads(8, 8, 1)]
void boxes_main(uint3 id : SV_DispatchThreadID)
{
    float2 p = LwWorld(int2(id.xy));
    float m = 0.0;
    for (int i = 0; i < int(g_l6.x); ++i)
    {
        m = all(p >= g_box[i].xy) && all(p <= g_box[i].zw) ? 1.0 : m;
    }
    g_maskOut[id.xy] = m;
}

// ------------------------------------------------------------------ water_main: the water's motion + the legs' shape
Texture2D<float4> g_waterPrev : register(t0);
Texture2D<float> g_mask : register(t1);
Texture2DArray g_o2Disp : register(t2);
RWTexture2D<float4> g_waterOut : register(u0);
RWTexture2D<float4> g_shapeOut : register(u1);

// ocean v2's horizontal displacement of the water at this world point (what the grid VS adds), or a synthetic wave
float2 LwOceanDisp(float2 xz)
{
    if (g_l2.w > 0.5)
    {
        // Gerstner wave (tests): the water at rest x moves by -dir A sin(k.x - w t) horizontally
        float k = 6.2831853 / max(g_l5.z, 0.1);
        float w = sqrt(9.81 * k);
        return -g_l5.xy * g_l5.w * sin(k * dot(g_l5.xy, xz) - w * g_l2.z);
    }
    float h;
    return Ocean2Displacement(g_o2Disp, g_linearWrap, Ocean2GameParams(), xz, g_l0.xy + 0.5 * LW_N * g_l0.z, g_l0.z, h).xz;
}

[numthreads(8, 8, 1)]
void water_main(uint3 id : SV_DispatchThreadID)
{
    int2 t = int2(id.xy);
    float2 d = LwOceanDisp(LwWorld(t));
    // velocity = change of the displacement at this point since the last frame (the window moved by shift cells)
    int2 s = t + int2(g_l2.xy);
    float2 vel = 0.0;
    if (g_l4.w > 0.5 && LwInside(s) && g_l0.w > 0.0)
    {
        vel = (d - g_waterPrev[s].zw) / g_l0.w;
    }
    g_waterOut[id.xy] = float4(vel, d);

    // signed distance to the nearest leg (cell centres; walls are whole cells) and the outward normal
    bool wall = g_mask[id.xy] > 0.5;
    float best = 1e9;
    float2 dir = 0.0;
    [loop]
    for (int y = -LW_OBS_R; y <= LW_OBS_R; ++y)
    {
        [loop]
        for (int x = -LW_OBS_R; x <= LW_OBS_R; ++x)
        {
            int2 q = t + int2(x, y);
            if (!LwInside(q) || (g_mask[q] > 0.5) == wall)
            {
                continue;
            }
            float r = length(float2(x, y));
            if (r < best)
            {
                best = r;
                dir = float2(x, y);
            }
        }
    }
    float sd;
    float2 n = 0.0;
    if (best > 1e8)
    {
        sd = wall ? -LW_OBS_R * g_l0.z : 1e4;
    }
    else
    {
        // the boundary lies half a cell from the nearest cell of the other kind
        float dist = (best - 0.5) * g_l0.z;
        sd = wall ? -dist : dist;
        n = (wall ? dir : -dir) / best;   // outward: from the leg towards the water
    }
    g_shapeOut[id.xy] = float4(sd, n, wall ? 1.0 : 0.0);
}

// ------------------------------------------------------------------ step_main: one wave-equation step (Crest)
Texture2D<float2> g_statePrev : register(t0);
Texture2D<float4> g_shape : register(t1);
Texture2D<float4> g_water : register(t2);
RWTexture2D<float2> g_stateOut : register(u0);

float2 LwState(int2 s)
{
    return LwInside(s) ? g_statePrev[s] : 0.0;
}

// Crest: resolution-aware falloff ("band-filtered step", Ottosson; shadertoy WltBWM): ax / (1 + (ax)^6)
float LwFalloff(float a, float x)
{
    float ax = a * x;
    float ax2 = ax * ax;
    return ax / (1.0 + ax2 * ax2 * ax2);
}

[numthreads(8, 8, 1)]
void step_main(uint3 id : SV_DispatchThreadID)
{
    int2 t = int2(id.xy);
    float4 sh = g_shape[t];
    if (sh.w > 0.5)
    {
        g_stateOut[id.xy] = 0.0;   // inside a leg: no water (Crest: waterDepth <= 0), so ripples reflect off it
        return;
    }
    int2 s = t + int2(g_l2.xy);
    float2 ft_v = LwState(s);
    float ft = ft_v.x;
    float vt = ft_v.y;
    float lap = LwState(s + int2(1, 0)).x + LwState(s - int2(1, 0)).x + LwState(s + int2(0, 1)).x + LwState(s - int2(0, 1)).x - 4.0 * ft;
    float dt = g_l0.w;
    float cell = g_l0.z;
    float c = g_l1.x;
    float vtp = vt + dt * c * c / (cell * cell) * lap;

    // the push (Crest's horizontal force: water piles up ahead of a body moving through it and drops behind). The leg is
    // still and the water moves, so the body's velocity relative to the water is minus the water's velocity.
    float minWl = 2.0 * cell;
    if (sh.x < 4.0 * minWl)
    {
        float2 rel = -g_water[t].xy;
        float force = dot(sh.yz, rel) * LwFalloff(1.43 / minWl, max(sh.x, 0.0));
        vtp += g_l1.z * 0.2 * force / minWl * dt;
    }

    vtp *= 1.0 - min(1.0, g_l1.y * dt);
    float edge = LwEdgeWeight(t);
    vtp *= edge;
    float ftp = (ft + dt * vtp) * edge;
    if (!isfinite(ftp) || !isfinite(vtp))
    {
        ftp = 0.0;
        vtp = 0.0;
    }
    g_stateOut[id.xy] = float2(ftp, vtp);
}

// ------------------------------------------------------------------ foam_main: foam (Crest) + the surface's texture
Texture2D<float2> g_stateNow : register(t0);
Texture2D<float4> g_shapeF : register(t1);
Texture2D<float4> g_waterF : register(t2);
Texture2D<float> g_foamPrev : register(t3);
RWTexture2D<float> g_foamOut : register(u0);
RWTexture2D<float4> g_out : register(u1);

float LwH(int2 t)
{
    return LwInside(t) ? g_stateNow[t].x : 0.0;
}

// Crest ShapeCombine: horizontal displacement from the ripples' slope (sharper crests), clamped
float2 LwRippleDisp(int2 t)
{
    float cell = g_l0.z;
    float2 slope = float2(LwH(t + int2(1, 0)) - LwH(t - int2(1, 0)), LwH(t + int2(0, 1)) - LwH(t - int2(0, 1))) / (2.0 * cell);
    float k = 6.2831853 / (2.0 * cell * 1.5);
    float m = g_l4.y * cell;
    return clamp(g_l4.x * slope / k, -m, m);
}

float2 LwV2Disp(int2 t)
{
    return g_waterF[clamp(t, 0, LW_N - 1)].zw;
}

// determinant of the displacement's Jacobian over one cell (1 = untouched, < 1 squeezed, < 0 folded over)
float LwDet(float2 d, float2 dx, float2 dz)
{
    float cell = g_l0.z;
    float2x2 j = float2x2(1.0 + (dx.x - d.x) / cell, (dz.x - d.x) / cell, (dx.y - d.y) / cell, 1.0 + (dz.y - d.y) / cell);
    return determinant(j);
}

[numthreads(8, 8, 1)]
void foam_main(uint3 id : SV_DispatchThreadID)
{
    int2 t = int2(id.xy);
    float4 sh = g_shapeF[t];
    float4 w = g_waterF[t];
    float dt = g_l0.w;
    float h = g_stateNow[t].x;
    float2 rd = LwRippleDisp(t);
    if (sh.w > 0.5)
    {
        g_foamOut[id.xy] = 0.0;
        g_out[id.xy] = float4(0.0, 0.0, 0.0, 0.0);
        return;
    }

    // last frame's foam, carried by the water (it rides the waves back and forth) and by the window's move
    float2 src = float2(t + int2(g_l2.xy)) - w.xy * dt / g_l0.z;
    float foam = 0.0;
    {
        int2 i0 = int2(floor(src));
        float2 f = src - float2(i0);
        float a = LwInside(i0) ? g_foamPrev[i0] : 0.0;
        float b = LwInside(i0 + int2(1, 0)) ? g_foamPrev[i0 + int2(1, 0)] : 0.0;
        float c = LwInside(i0 + int2(0, 1)) ? g_foamPrev[i0 + int2(0, 1)] : 0.0;
        float d = LwInside(i0 + int2(1, 1)) ? g_foamPrev[i0 + int2(1, 1)] : 0.0;
        foam = lerp(lerp(a, b, f.x), lerp(c, d, f.x), f.y);
    }
    foam *= max(0.0, 1.0 - g_l3.x * dt);

    // pinch foam (Crest's whitecaps): only what the legs' ripples add to the squeeze of ocean v2's own waves
    float2 v0 = LwV2Disp(t), vx = LwV2Disp(t + int2(1, 0)), vz = LwV2Disp(t + int2(0, 1));
    float detV2 = LwDet(v0, vx, vz);
    float detAll = LwDet(v0 + rd, vx + LwRippleDisp(t + int2(1, 0)), vz + LwRippleDisp(t + int2(0, 1)));
    float cov = g_l3.z;
    foam += 5.0 * dt * g_l3.y * max(saturate(cov - detAll) - saturate(cov - detV2), 0.0);

    // impact foam: water running into a leg turns white (Crest's shoreline foam, by inflow instead of depth)
    if (sh.x < g_l4.z)
    {
        float inflow = max(-dot(sh.yz, w.xy), 0.0);
        foam += g_l3.w * dt * inflow * (1.0 - saturate(sh.x / max(g_l4.z, 1e-3)));
    }
    foam = saturate(foam);
    g_foamOut[id.xy] = foam;
    g_out[id.xy] = float4(h, rd, foam);
}
