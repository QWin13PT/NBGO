// Bend Studio screen-space shadows: dispatch-list builder, run on the GPU (1 thread).
// Port of Bend::BuildDispatchList() from bend_sss_cpu.h (Apache-2.0, (c) 2023 Sony Interactive
// Entertainment; see reference/bend_sss/PROVENANCE.md). Modified for MGSV-CS: runs as a compute
// shader on Fox's live constant buffers, so no CPU readback of the camera/light is needed, and writes
// DispatchIndirect arguments + per-dispatch wave offsets instead of returning a struct.
//
// Inputs (bound by the plugin from Fox's sun draw):
//   b2 cPSScene: rows 4..7 = m_projection (row-major, VERIFIED decode in FINDINGS)
//   b3 cPSLight: [0].xyz = direction toward the sun in Fox's view space (VERIFIED: H = normalize(V + L));
//                with BEND_POINT_LIGHT (ADR-0061 X2, a lamp's draw): [3].xyz = the lamp's position in view space
//                (local_light_ps.hlsl), projected as a point (w = 1), so the shadows converge on the lamp
//   b13 ours:    x,y = viewport size; g_axis.xyz = per-axis sign fix for the light direction (1,1,1 = none)
// Outputs:
//   u0 raw args buffer: 8 x (groupsX, groupsY, groupsZ); unused entries are (0,0,0)
//   u1 data[0..7].xy = wave offset per dispatch, data[8] = LightCoordinate for the main shader

#define WAVE_SIZE 64

cbuffer cPSScene : register(b2)
{
    float4 g_scene[30];
};
cbuffer cPSLight : register(b3)
{
    float4 g_light[11];
};
cbuffer cMgsvcsBendSetup : register(b13)
{
    float4 g_setup;   // xy = viewport size
    float4 g_axis;    // xyz = light direction sign fix
};

RWByteAddressBuffer g_args : register(u0);
RWStructuredBuffer<float4> g_data : register(u1);

[numthreads(1, 1, 1)]
void main()
{
    int i;
    int2 vp = int2(g_setup.xy);

    // {light} = float4(direction, 0) projected like a vertex position (no W divide); a lamp: its position, w = 1
#ifdef BEND_POINT_LIGHT
    float4 l4 = float4(g_light[3].xyz, 1.0);
#else
    float4 l4 = float4(g_light[0].xyz * g_axis.xyz, 0.0);
#endif
    float4 lp = float4(dot(g_scene[4], l4), dot(g_scene[5], l4), dot(g_scene[6], l4), dot(g_scene[7], l4));

    float xy_light_w = lp.w;
    float fp_limit = 0.000002 * (float)WAVE_SIZE;
    if (xy_light_w >= 0.0 && xy_light_w < fp_limit)
    {
        xy_light_w = fp_limit;
    }
    else if (xy_light_w < 0.0 && xy_light_w > -fp_limit)
    {
        xy_light_w = -fp_limit;
    }

    float4 lc;
    lc.x = ((lp.x / xy_light_w) * 0.5 + 0.5) * (float)vp.x;
    lc.y = ((lp.y / xy_light_w) * -0.5 + 0.5) * (float)vp.y;
    lc.z = lp.w == 0.0 ? 0.0 : (lp.z / lp.w);
    lc.w = lp.w > 0.0 ? 1.0 : -1.0;

    int2 light_xy = int2((int)(lc.x + 0.5), (int)(lc.y + 0.5));

    // Full-screen bounds, inclusive, relative to the light.
    int biased_bounds[4];
    biased_bounds[0] = 0 - light_xy.x;
    biased_bounds[1] = -(vp.y - light_xy.y);
    biased_bounds[2] = vp.x - light_xy.x;
    biased_bounds[3] = -(0 - light_xy.y);

    // Each dispatch: x = WaveCount[1], y = WaveCount[2], z = WaveOffset[0], w = WaveOffset[1].
    int4 disp[8];
    for (i = 0; i < 8; ++i)
    {
        disp[i] = int4(0, 0, 0, 0);
    }
    int count = 0;

    [loop]
    for (int q = 0; q < 4; q++)
    {
        bool vertical = q == 0 || q == 3;

        // Numerators are clamped >= 0, so unsigned division matches the CPU's int division.
        int bounds[4];
        bounds[0] = (int)((uint)max(0, ((q & 1) ? biased_bounds[0] : -biased_bounds[2])) / (uint)WAVE_SIZE);
        bounds[1] = (int)((uint)max(0, ((q & 2) ? biased_bounds[1] : -biased_bounds[3])) / (uint)WAVE_SIZE);
        bounds[2] = (int)((uint)max(0, (((q & 1) ? biased_bounds[2] : -biased_bounds[0]) + WAVE_SIZE * (vertical ? 1 : 2) - 1)) / (uint)WAVE_SIZE);
        bounds[3] = (int)((uint)max(0, (((q & 2) ? biased_bounds[3] : -biased_bounds[1]) + WAVE_SIZE * (vertical ? 2 : 1) - 1)) / (uint)WAVE_SIZE);

        if ((bounds[2] - bounds[0]) > 0 && (bounds[3] - bounds[1]) > 0)
        {
            int bias_x = (q == 2 || q == 3) ? 1 : 0;
            int bias_y = (q == 1 || q == 3) ? 1 : 0;

            int di = count;
            count++;
            int4 d;
            d.x = bounds[2] - bounds[0];
            d.y = bounds[3] - bounds[1];
            d.z = ((q & 1) ? bounds[0] : -bounds[2]) + bias_x;
            d.w = ((q & 2) ? -bounds[3] : bounds[1]) + bias_y;

            int axis_delta = +biased_bounds[0] - biased_bounds[1];
            if (q == 1)
            {
                axis_delta = +biased_bounds[2] + biased_bounds[1];
            }
            if (q == 2)
            {
                axis_delta = -biased_bounds[0] - biased_bounds[3];
            }
            if (q == 3)
            {
                axis_delta = -biased_bounds[2] + biased_bounds[3];
            }
            // CPU truncates toward zero; only a positive result is used below, so a
            // non-positive numerator can map to 0.
            int ad_num = axis_delta + WAVE_SIZE - 1;
            axis_delta = ad_num > 0 ? (int)((uint)ad_num / (uint)WAVE_SIZE) : 0;

            if (axis_delta > 0)
            {
                int di2 = count;
                count++;
                int4 d2 = d;

                if (q == 0)
                {
                    d2.y = min(d.y, axis_delta);
                    d.y -= d2.y;
                    d2.w = d.w + d.y;
                    d2.z--;
                    d2.x++;
                }
                if (q == 1)
                {
                    d2.x = min(d.x, axis_delta);
                    d.x -= d2.x;
                    d2.z = d.z + d.x;
                    d2.y++;
                }
                if (q == 2)
                {
                    d2.x = min(d.x, axis_delta);
                    d.x -= d2.x;
                    d.z += d2.x;
                    d2.y++;
                    d2.w--;
                }
                if (q == 3)
                {
                    d2.y = min(d.y, axis_delta);
                    d.y -= d2.y;
                    d.w += d2.y;
                    d2.x++;
                }

                disp[di] = d;
                disp[di2] = d2;

                // Remove if too small (same swap-with-last logic as the CPU original).
                if (disp[di2].x <= 0 || disp[di2].y <= 0)
                {
                    count--;
                    disp[di2] = disp[count];
                }
                if (disp[di].x <= 0 || disp[di].y <= 0)
                {
                    count--;
                    disp[di] = disp[count];
                }
            }
            else
            {
                disp[di] = d;
            }
        }
    }

    for (i = 0; i < 8; ++i)
    {
        bool used = i < count;
        g_args.Store3((uint)(i * 12), used ? uint3(WAVE_SIZE, (uint)disp[i].x, (uint)disp[i].y) : uint3(0, 0, 0));
        g_data[i] = used ? float4((float)(disp[i].z * WAVE_SIZE), (float)(disp[i].w * WAVE_SIZE), 0.0, 0.0)
                         : float4(0.0, 0.0, 0.0, 0.0);
    }
    g_data[8] = lc;
}
