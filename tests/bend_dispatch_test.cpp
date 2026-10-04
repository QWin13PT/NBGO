// Checks src/shaders/custom/bend_setup_cs.hlsl (GPU port of Bend::BuildDispatchList) against the
// original bend_sss_cpu.h. The port below mirrors the HLSL line by line (same integer maths, same
// swap-with-last removal). Build: cl /nologo /EHsc /O2 tests\bend_dispatch_test.cpp
#include <cstdio>
#include <cstdlib>
#include <algorithm>
#include "../reference/bend_sss/bend_sss_cpu.h"

static const int WAVE_SIZE = 64;

struct Int4 { int x, y, z, w; };

// Mirror of bend_setup_cs.hlsl main(), given the projected light and viewport.
static int port(const float lp_in[4], int vpx, int vpy, unsigned args[8][3], float data[9][4])
{
    float lp[4] = { lp_in[0], lp_in[1], lp_in[2], lp_in[3] };
    float xy_light_w = lp[3];
    float fp_limit = 0.000002f * (float)WAVE_SIZE;
    if (xy_light_w >= 0.0f && xy_light_w < fp_limit) xy_light_w = fp_limit;
    else if (xy_light_w < 0.0f && xy_light_w > -fp_limit) xy_light_w = -fp_limit;
    float lc[4];
    lc[0] = ((lp[0] / xy_light_w) * 0.5f + 0.5f) * (float)vpx;
    lc[1] = ((lp[1] / xy_light_w) * -0.5f + 0.5f) * (float)vpy;
    lc[2] = lp[3] == 0.0f ? 0.0f : (lp[2] / lp[3]);
    lc[3] = lp[3] > 0.0f ? 1.0f : -1.0f;
    int light_xy[2] = { (int)(lc[0] + 0.5f), (int)(lc[1] + 0.5f) };
    int bb[4] = { 0 - light_xy[0], -(vpy - light_xy[1]), vpx - light_xy[0], -(0 - light_xy[1]) };
    Int4 disp[8] = {};
    int count = 0;
    for (int q = 0; q < 4; q++)
    {
        bool vertical = q == 0 || q == 3;
        int b[4];
        b[0] = (int)((unsigned)std::max(0, ((q & 1) ? bb[0] : -bb[2])) / (unsigned)WAVE_SIZE);
        b[1] = (int)((unsigned)std::max(0, ((q & 2) ? bb[1] : -bb[3])) / (unsigned)WAVE_SIZE);
        b[2] = (int)((unsigned)std::max(0, (((q & 1) ? bb[2] : -bb[0]) + WAVE_SIZE * (vertical ? 1 : 2) - 1)) / (unsigned)WAVE_SIZE);
        b[3] = (int)((unsigned)std::max(0, (((q & 2) ? bb[3] : -bb[1]) + WAVE_SIZE * (vertical ? 2 : 1) - 1)) / (unsigned)WAVE_SIZE);
        if ((b[2] - b[0]) > 0 && (b[3] - b[1]) > 0)
        {
            int bias_x = (q == 2 || q == 3) ? 1 : 0;
            int bias_y = (q == 1 || q == 3) ? 1 : 0;
            int di = count++;
            Int4 d = { b[2] - b[0], b[3] - b[1], ((q & 1) ? b[0] : -b[2]) + bias_x, ((q & 2) ? -b[3] : b[1]) + bias_y };
            int axis_delta = +bb[0] - bb[1];
            if (q == 1) axis_delta = +bb[2] + bb[1];
            if (q == 2) axis_delta = -bb[0] - bb[3];
            if (q == 3) axis_delta = -bb[2] + bb[3];
            int ad_num = axis_delta + WAVE_SIZE - 1;
            axis_delta = ad_num > 0 ? (int)((unsigned)ad_num / (unsigned)WAVE_SIZE) : 0;
            if (axis_delta > 0)
            {
                int di2 = count++;
                Int4 d2 = d;
                if (q == 0) { d2.y = std::min(d.y, axis_delta); d.y -= d2.y; d2.w = d.w + d.y; d2.z--; d2.x++; }
                if (q == 1) { d2.x = std::min(d.x, axis_delta); d.x -= d2.x; d2.z = d.z + d.x; d2.y++; }
                if (q == 2) { d2.x = std::min(d.x, axis_delta); d.x -= d2.x; d.z += d2.x; d2.y++; d2.w--; }
                if (q == 3) { d2.y = std::min(d.y, axis_delta); d.y -= d2.y; d.w += d2.y; d2.x++; }
                disp[di] = d;
                disp[di2] = d2;
                if (disp[di2].x <= 0 || disp[di2].y <= 0) { count--; disp[di2] = disp[count]; }
                if (disp[di].x <= 0 || disp[di].y <= 0) { count--; disp[di] = disp[count]; }
            }
            else
            {
                disp[di] = d;
            }
        }
    }
    for (int i = 0; i < 8; ++i)
    {
        bool used = i < count;
        args[i][0] = used ? WAVE_SIZE : 0;
        args[i][1] = used ? (unsigned)disp[i].x : 0;
        args[i][2] = used ? (unsigned)disp[i].y : 0;
        data[i][0] = used ? (float)(disp[i].z * WAVE_SIZE) : 0;
        data[i][1] = used ? (float)(disp[i].w * WAVE_SIZE) : 0;
    }
    for (int k = 0; k < 4; ++k) data[8][k] = lc[k];
    return count;
}

int main()
{
    int vp[2] = { 2560, 1440 };
    int minB[2] = { 0, 0 };
    int maxB[2] = { 2560, 1440 };
    int cases = 0;
    int fails = 0;
    srand(12345);
    for (int t = 0; t < 200000; ++t)
    {
        float lp[4];
        // Mix of on-screen, far off-screen and behind-camera lights, and tiny w.
        float scale = (t % 4 == 0) ? 50.0f : ((t % 4 == 1) ? 3.0f : 1.2f);
        lp[0] = ((rand() / (float)RAND_MAX) * 2 - 1) * scale;
        lp[1] = ((rand() / (float)RAND_MAX) * 2 - 1) * scale;
        lp[2] = (rand() / (float)RAND_MAX);
        lp[3] = ((rand() / (float)RAND_MAX) * 2 - 1);
        if (t % 50 == 0) lp[3] = 0.0f;
        if (t % 51 == 0) lp[3] = 1e-7f;

        Bend::DispatchList ref = Bend::BuildDispatchList(lp, vp, minB, maxB, false, 64);
        unsigned args[8][3];
        float data[9][4];
        int count = port(lp, vp[0], vp[1], args, data);
        ++cases;
        bool ok = count == ref.DispatchCount;
        for (int k = 0; k < 4 && ok; ++k) ok = data[8][k] == ref.LightCoordinate_Shader[k];
        for (int i = 0; i < ref.DispatchCount && ok; ++i)
        {
            const Bend::DispatchData& r = ref.Dispatch[i];
            ok = (int)args[i][0] == r.WaveCount[0] && (int)args[i][1] == r.WaveCount[1] &&
                (int)args[i][2] == r.WaveCount[2] && (int)data[i][0] == r.WaveOffset_Shader[0] &&
                (int)data[i][1] == r.WaveOffset_Shader[1];
        }
        if (!ok)
        {
            if (fails < 5)
            {
                printf("MISMATCH lp=(%g %g %g %g) count port=%d ref=%d\n", lp[0], lp[1], lp[2], lp[3], count,
                    ref.DispatchCount);
            }
            ++fails;
        }
    }
    printf("%d cases, %d mismatches\n", cases, fails);
    return fails == 0 ? 0 : 1;
}
