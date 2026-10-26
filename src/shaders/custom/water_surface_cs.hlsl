// Water surface map for caustics (ADR-0031, caustics on everything near water). One thread per cell of a
// 64 m x 64 m world-space map around the camera (512^2 cells of 0.125 m, toroidal: cell = world cell mod
// 512, so a wrap sampler at world xz / 64 reads it). Per cell:
//   x = wave height above the water's rest surface (m), y = rest surface height (m), or -1e9 = no water,
//   zw = river flow (m/s, world xz) for the fine ripples the combine adds; z = 1e6 marks ocean.
// Sources:
//   rivers / ponds: the river water map (water_river_flow_*: coverage + surface height, flow) + the same
//                   flow-aligned waves as the 3D river (water_river_tess.hlsli) + a finer ripple octave
//                   (Fox's normal maps carry ripples the geometry does not) + the interaction field
//                   (wakes and ripples from Snake, rocks)
//   ocean:          sea level (Fox's ocean tile world matrix, copied at the ocean draw) + our FFT cascades
// The lighting combine (b94d copy, water_caustics.hlsli) turns curvature of this surface into caustic
// light: refracted sun on what is under the water, reflected sun on what is above and beside it.
// Inputs: b2 Fox scene constants (any Fox scene buffer: view at [8..10]), b12 our water constants,
//         b5 copy of Fox's ocean cVSObject (m_world row 1 w = sea level), t0 river water map, t1 interaction
//         field, t2 FFT displacement (3 cascades). Output u0 RG32F.
#include "water_river_tess.hlsli"

cbuffer cOceanObject : register(b5)
{
    float4 g_oceanViewWorld[4];
    float4 g_oceanWorld[4];   // row 1 w = sea level
};

Texture2DArray<float4> g_fftDisp : register(t2);
// river v3 (ADR-0031 amendment 7), bound only while v3 ran recently: solved flow (bends round obstacles), waves, wakes. Toroidal
// 128 m windows (256^2 x 0.5 m, 512^2 x 0.25 m): a wrap sampler at world xz / 128 reads them; the 64 m map lies inside the window.
Texture2D<float4> g_r3FlowC : register(t3);   // xy velocity (m/s)
Texture2D<float4> g_r3WaveC : register(t4);   // x height (m)
Texture2D<float2> g_r3WakeC : register(t5);   // x height (m)
SamplerState g_wrapSampler : register(s2);
RWTexture2D<float4> g_surf : register(u0);

// ocean v2 (mgsvcs_ocean2.h): its settings (b11) and displacement maps (t6). With v2 the sea's waves in this map are v2's, so
// the waterline weathering (wet legs, the splash zone, growth, barnacles) and the caustics follow the waves you see; before,
// they followed the previous sea's FFT, still running underneath (human 2026-10-26: "is it making the legs wet as the waves
// wet it?").
#include "ocean2_game.hlsli"
Texture2DArray<float4> g_o2DispSurf : register(t6);

#define SURF_N 512
#define SURF_CELL 0.125
#define SURF_SIZE (SURF_N * SURF_CELL)

int2 SurfWorldCell(int2 t)
{
    // b2 may be Fox's PS scene buffer (rows 8..10 = inverse view there): row 20 m_eyepos is valid in both
    int2 lo = int2(floor(g_eyepos.xz / SURF_CELL)) - SURF_N / 2;
    int2 m = lo & (SURF_N - 1);
    int2 d = (t - m) & (SURF_N - 1);
    return lo + d;
}

[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
    int2 t = int2(id.xy);
    float2 xz = (float2(SurfWorldCell(t)) + 0.5) * SURF_CELL;
    float time = g_w0.y;
    float wave = 0.0;
    float base = -1e9;
    float2 flowOut = 0.0;

    float4 rv = g_w10.w > 0.5 ? RiverFlowBilinear(xz) : 0.0;
    if (rv.z > 0.5)
    {
        base = rv.w / rv.z;
        float2 flow = RiverFlowAt(xz);
        float amp = max(g_w9.z, 0.05);   // caustics follow real ripples even with the 3D surface off
        wave = RiverFlowHeight(xz, time, flow) * amp;
        flowOut = flow;
        uint fl = (uint)(g_w13.x + 0.5);
        uint w3, h3;
        g_r3FlowC.GetDimensions(w3, h3);
        if (w3 > 0u)
        {
            float2 uv3 = xz / 128.0;
            if (fl & 2u)
            {
                flowOut = g_r3FlowC.SampleLevel(g_wrapSampler, uv3, 0).xy;   // the current the visible ripples follow
            }
            if (fl & 4u)
            {
                // the river's own surface instead of the old procedural waves: waves from bodies, the V behind rocks and legs
                uint w4, h4, w5, h5;
                g_r3WaveC.GetDimensions(w4, h4);
                g_r3WakeC.GetDimensions(w5, h5);
                wave = (w4 > 0u ? g_r3WaveC.SampleLevel(g_wrapSampler, uv3, 0).x : 0.0) +
                       (w5 > 0u ? g_r3WakeC.SampleLevel(g_wrapSampler, uv3, 0).x : 0.0);
            }
        }
    }
    else if (g_w13.y > 0.5)
    {
        // ocean: sea level + our FFT cascades (tiles in g_w4.xyz, as the ocean shaders)
        base = g_w7.w != 0.0 ? g_w7.w : g_oceanWorld[1].w;   // INI sea level override, else Fox's tile
        flowOut = float2(1e6, 0.0);
        if (g_o2C.w > 0.5)
        {
            wave = Ocean2Height(g_o2DispSurf, g_wrapSampler, Ocean2GameParams(), xz, SURF_CELL);
        }
        else if (g_w7.z > 0.5)
        {
            float3 tiles = float3(g_w4.x, g_w4.y, g_w4.z);
            wave = g_fftDisp.SampleLevel(g_wrapSampler, float3(xz / tiles.x, 0), 0).y +
                   g_fftDisp.SampleLevel(g_wrapSampler, float3(xz / tiles.y, 1), 0).y +
                   g_fftDisp.SampleLevel(g_wrapSampler, float3(xz / tiles.z, 2), 0).y;
            wave *= g_w1.x;   // wave height scale
        }
    }
    if (base > -1e8 && g_w12.y > 0.5)
    {
        float valid = saturate((FIELD_SIZE * 0.5 - 2.0 - max(abs(xz.x - g_eyepos.x), abs(xz.y - g_eyepos.z))) / 4.0);
        wave += g_field.SampleLevel(g_fieldSampler, xz / FIELD_SIZE, 0).x * g_w12.x * valid;
    }
    g_surf[t] = float4(wave, base, flowOut);
}
