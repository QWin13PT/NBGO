// Leg waves (ADR-0077) C0 gates, headless: runs src/shaders/custom/leg_waves_cs.hlsl through tests/leg_waves_sim.h with
// synthetic waves (a Gerstner wave instead of ocean v2's maps) and four Mother-Base-like legs, and checks:
//   1 stable          10 min of waves past the legs at 30 / 60 / 144 fps: no NaN, ripples < 2 m, energy not growing
//   2 frame rate      a ring from one drop: radius after 2 s within 5 % at 30 / 60 / 144 fps
//   3 no wrap         a ring leaving one side of the window: < 1 % of its energy appears on the opposite side
//   4 physics         the ring's speed within 10 % of the grid's wave speed (deep water, shortest wave the grid holds)
// plus, reported: ripple height at the legs, foam at / away from the legs, energy match across frame rates.
// Build + run: tests\run_leg_waves_test.bat (from anywhere). Exit code 0 = all gates passed.

#include <d3d11.h>
#include <d3dcompiler.h>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <string>
#include <vector>

#pragma comment(lib, "d3d11.lib")
#pragma comment(lib, "d3dcompiler.lib")

#include "leg_waves_sim.h"

// includes resolve next to the file, then in src\shaders\common (as the ocean lab)
struct Inc : ID3DInclude
{
    std::vector<std::vector<char>> keep;
    HRESULT __stdcall Open(D3D_INCLUDE_TYPE, LPCSTR name, LPCVOID, LPCVOID* data, UINT* bytes) override
    {
        const char* tries[2] = { "src\\shaders\\custom\\", "src\\shaders\\common\\" };
        for (int k = 0; k < 2; ++k)
        {
            std::ifstream f(std::string(tries[k]) + name, std::ios::binary);
            if (f)
            {
                keep.emplace_back((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
                *data = keep.back().data();
                *bytes = (UINT)keep.back().size();
                return S_OK;
            }
        }
        return E_FAIL;
    }
    HRESULT __stdcall Close(LPCVOID) override { return S_OK; }
};

static ID3DBlob* Compile(const char* path, const char* target, const char* entry)
{
    std::ifstream f(path, std::ios::binary);
    if (!f)
    {
        printf("missing %s (run from the repository root)\n", path);
        return nullptr;
    }
    std::string src((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    Inc inc;
    ID3DBlob* b = nullptr;
    ID3DBlob* e = nullptr;
    if (FAILED(D3DCompile(src.data(), src.size(), path, nullptr, &inc, entry, target, D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &b, &e)))
    {
        printf("compile failed %s %s\n%s\n", path, entry, e ? (const char*)e->GetBufferPointer() : "");
        return nullptr;
    }
    if (e && e->GetBufferSize() > 1) printf("%s %s warnings:\n%s\n", path, entry, (const char*)e->GetBufferPointer());
    return b;
}

static ID3D11Device* g_dev = nullptr;
static ID3D11DeviceContext* g_ctx = nullptr;
static const int N = LegWavesSim::N;

// the lab's legs: four 8 x 8 m struts
static const float kLegs[16] = { -24, 36, -16, 44, 16, 36, 24, 44, -24, 76, -16, 84, 16, 76, 24, 84 };

static bool NewSim(LegWavesSim& s)
{
    s.ctx = nullptr;
    return s.Init(g_dev, g_ctx, Compile);
}

static double SumH2(const std::vector<float>& hv, int x0, int x1)
{
    double e = 0.0;
    for (int y = 0; y < N; ++y)
        for (int x = x0; x < x1; ++x) e += (double)hv[(y * N + x) * 2] * hv[(y * N + x) * 2];
    return e;
}

// radius (m) of the peak of the ring's radially averaged h^2 around (cx, cz) world
static float RingRadius(const LegWavesSim& s, const std::vector<float>& hv, float cx, float cz)
{
    const int B = 120;
    std::vector<double> sum(B, 0.0), cnt(B, 0.0);
    for (int y = 0; y < N; ++y)
        for (int x = 0; x < N; ++x)
        {
            float wx = s.originX + (x + 0.5f) * s.cell - cx, wz = s.originZ + (y + 0.5f) * s.cell - cz;
            int b = (int)(sqrtf(wx * wx + wz * wz) / s.cell);
            if (b >= B) continue;
            double h = hv[(y * N + x) * 2];
            sum[b] += h * h;
            cnt[b] += 1.0;
        }
    int best = 2;
    for (int b = 2; b < B; ++b) if (cnt[b] > 0 && sum[b] / cnt[b] > sum[best] / fmax(cnt[best], 1.0)) best = b;
    // parabolic refinement around the peak bin
    auto v = [&](int b) { return cnt[b] > 0 ? sum[b] / cnt[b] : 0.0; };
    double a = v(best - 1), m = v(best), c = best + 1 < B ? v(best + 1) : 0.0;
    double den = a - 2.0 * m + c;
    double off = fabs(den) > 1e-30 ? 0.5 * (a - c) / den : 0.0;
    return (float)((best + 0.5 + off) * s.cell);
}

// a drop: a Gaussian bump (sigma m, amp m) at world (wx, wz), at rest
static void Drop(LegWavesSim& s, float wx, float wz, float sigma, float amp)
{
    std::vector<float> hv((size_t)N * N * 2, 0.0f);
    for (int y = 0; y < N; ++y)
        for (int x = 0; x < N; ++x)
        {
            float dx = s.originX + (x + 0.5f) * s.cell - wx, dz = s.originZ + (y + 0.5f) * s.cell - wz;
            hv[(y * N + x) * 2] = amp * expf(-(dx * dx + dz * dz) / (2.0f * sigma * sigma));
        }
    s.WriteState(hv);
}

int main()
{
    D3D_FEATURE_LEVEL fl = D3D_FEATURE_LEVEL_11_0;
    if (FAILED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, &fl, 1, D3D11_SDK_VERSION, &g_dev, nullptr, &g_ctx)))
    {
        printf("no D3D11 device\n");
        return 2;
    }
    int failed = 0;
    const float rates[3] = { 30.0f, 60.0f, 144.0f };

    // ---------------- gate 1: stable (+ reported: ripples at the legs, foam, energy across frame rates)
    double eLate[3] = {};
    printf("gate 1: 10 min of a 30 m, 0.7 m wave past four 8 x 8 m legs\n");
    for (int r = 0; r < 3; ++r)
    {
        LegWavesSim s;
        if (!NewSim(s)) { printf("init failed\n"); return 2; }
        s.synthetic = true;
        s.synDir[0] = 0.6f; s.synDir[1] = 0.8f;
        s.synWavelength = 30.0f; s.synAmp = 0.7f;
        s.boxes.assign(kLegs, kLegs + 16);
        if (getenv("LEG_WAVES_SET")) sscanf_s(getenv("LEG_WAVES_SET"), "%f %f %f", &s.push, &s.impactFoam, &s.pinchFoam);   // tuning
        float dt = 1.0f / rates[r];
        int frames = (int)(600.0f * rates[r]);
        int every = (int)rates[r];   // a sample per second
        double eEarly = 0.0, eLateSum = 0.0, maxH = 0.0, legH = 0.0, foamLeg = 0.0, foamFar = 0.0, foamMax = 0.0;
        int nEarly = 0, nLate = 0, nan = 0, nLeg = 0;
        for (int f = 0; f < frames; ++f)
        {
            s.Frame(dt, 0.0f, 60.0f, nullptr, nullptr, nullptr);
            if ((f + 1) % every != 0) continue;
            float t = (f + 1) * dt;
            std::vector<float> hv = s.ReadState();
            double e = 0.0;
            for (int i = 0; i < N * N; ++i)
            {
                float h = hv[i * 2], v = hv[i * 2 + 1];
                if (!std::isfinite(h) || !std::isfinite(v)) { ++nan; continue; }
                e += (double)h * h;
                maxH = fmax(maxH, fabs(h));
            }
            if (t >= 60.0f && t < 120.0f) { eEarly += e; ++nEarly; }
            if (t >= 540.0f) { eLateSum += e; ++nLate; }
            if (t >= 540.0f && r == 1)
            {
                // ripple height 0.5-1.5 m from a leg face; foam in the impact band vs > 8 m from every leg
                std::vector<float> fo = s.ReadFoam();
                for (int y = 0; y < N; ++y)
                    for (int x = 0; x < N; ++x)
                    {
                        float wx = s.originX + (x + 0.5f) * s.cell, wz = s.originZ + (y + 0.5f) * s.cell;
                        float d = 1e9f;
                        for (int k = 0; k < 4; ++k)
                        {
                            float qx = fmaxf(fmaxf(kLegs[k * 4] - wx, 0.0f), wx - kLegs[k * 4 + 2]);
                            float qz = fmaxf(fmaxf(kLegs[k * 4 + 1] - wz, 0.0f), wz - kLegs[k * 4 + 3]);
                            d = fminf(d, sqrtf(qx * qx + qz * qz));
                        }
                        float h = hv[(y * N + x) * 2], fm = fo[y * N + x];
                        if (d > 0.5f && d < 1.5f) { legH = fmax(legH, fabs(h)); foamLeg += fm; ++nLeg; }
                        if (d > 8.0f) foamFar = fmax(foamFar, fm);
                        foamMax = fmax(foamMax, fm);
                    }
            }
        }
        // LEG_WAVES_DUMP=file.ppm (60 fps run): a top-down picture of the last frame, ripple height left (red up, blue down,
        // +-0.1 m full), foam right; the legs black
        if (r == 1 && getenv("LEG_WAVES_DUMP"))
        {
            std::vector<float> hv = s.ReadState(), fo = s.ReadFoam();
            FILE* fp = nullptr;
            if (fopen_s(&fp, getenv("LEG_WAVES_DUMP"), "wb") == 0 && fp)
            {
                fprintf(fp, "P6 %d %d 255\n", 2 * N, N);
                for (int y = N - 1; y >= 0; --y)
                    for (int x = 0; x < 2 * N; ++x)
                    {
                        int i = y * N + (x % N);
                        float wx = s.originX + ((x % N) + 0.5f) * s.cell, wz = s.originZ + (y + 0.5f) * s.cell;
                        bool leg = false;
                        for (int k = 0; k < 4; ++k) leg = leg || (wx >= kLegs[k * 4] && wx <= kLegs[k * 4 + 2] && wz >= kLegs[k * 4 + 1] && wz <= kLegs[k * 4 + 3]);
                        unsigned char c[3] = { 0, 0, 0 };
                        if (!leg && x < N)
                        {
                            float h = fmaxf(-1.0f, fminf(1.0f, hv[i * 2] / 0.1f));
                            c[0] = (unsigned char)(255 * (h > 0 ? 1.0f : 1.0f + h));
                            c[1] = (unsigned char)(255 * (1.0f - fabsf(h)));
                            c[2] = (unsigned char)(255 * (h < 0 ? 1.0f : 1.0f - h));
                        }
                        else if (!leg)
                        {
                            c[0] = c[1] = c[2] = (unsigned char)(255 * fminf(fo[i], 1.0f));
                        }
                        fwrite(c, 1, 3, fp);
                    }
                fclose(fp);
            }
        }
        eEarly /= fmax(nEarly, 1);
        eLate[r] = eLateSum / fmax(nLate, 1);
        double ratio = eLate[r] / fmax(eEarly, 1e-12);
        bool ok = nan == 0 && maxH < 2.0 && ratio < 1.5;
        printf("  %3.0f fps: NaN %d, max ripple %.3f m, energy last minute / minute 2 = %.3f  %s\n", rates[r], nan, maxH, ratio, ok ? "PASS" : "FAIL");
        if (r == 1)
        {
            printf("  (reported, 60 fps, last minute) ripple peak 0.5-1.5 m from a leg %.3f m; foam there mean %.3f, max anywhere %.3f, max > 8 m from the legs %.3f\n",
                legH, foamLeg / fmax(nLeg, 1), foamMax, foamFar);
        }
        failed += ok ? 0 : 1;
    }
    printf("  (reported) energy at 30 / 144 fps vs 60 fps: %.3f / %.3f\n", eLate[0] / fmax(eLate[1], 1e-12), eLate[2] / fmax(eLate[1], 1e-12));

    // ---------------- gates 2 + 4: one drop in still water, no legs
    printf("gates 2 + 4: a ring from one drop (sigma 0.5 m, 0.2 m) in still water\n");
    float r2[3] = {}, r1 = 0.0f, r3 = 0.0f, c = 0.0f;
    for (int r = 0; r < 3; ++r)
    {
        LegWavesSim s;
        if (!NewSim(s)) return 2;
        s.synthetic = true;
        s.synAmp = 0.0f;
        c = s.WaveSpeed();
        float dt = 1.0f / rates[r];
        s.Frame(0.0f, 0.0f, 0.0f, nullptr, nullptr, nullptr);   // place the window
        Drop(s, 0.0f, 0.0f, 0.5f, 0.2f);
        int f1 = (int)lroundf(1.0f * rates[r]), f2 = (int)lroundf(2.0f * rates[r]), f3 = (int)lroundf(3.0f * rates[r]);
        for (int f = 1; f <= f3; ++f)
        {
            s.Frame(dt, 0.0f, 0.0f, nullptr, nullptr, nullptr);
            if (f == f2) r2[r] = RingRadius(s, s.ReadState(), 0.0f, 0.0f);
            if (r == 1 && f == f1) r1 = RingRadius(s, s.ReadState(), 0.0f, 0.0f);
            if (r == 1 && f == f3) r3 = RingRadius(s, s.ReadState(), 0.0f, 0.0f);
        }
    }
    float spread = (fmaxf(fmaxf(r2[0], r2[1]), r2[2]) - fminf(fminf(r2[0], r2[1]), r2[2])) / r2[1];
    bool ok2 = spread < 0.05f;
    printf("  gate 2: radius after 2 s at 30 / 60 / 144 fps = %.3f / %.3f / %.3f m (spread %.1f %%)  %s\n", r2[0], r2[1], r2[2], spread * 100.0f, ok2 ? "PASS" : "FAIL");
    float speed = (r3 - r1) / 2.0f;
    bool ok4 = fabsf(speed - c) / c < 0.10f;
    printf("  gate 4: ring speed %.3f m/s (radius %.3f m at 1 s, %.3f m at 3 s) vs grid wave speed %.3f m/s (%.1f %%)  %s\n", speed, r1, r3, c,
        100.0f * (speed - c) / c, ok4 ? "PASS" : "FAIL");
    failed += (ok2 ? 0 : 1) + (ok4 ? 0 : 1);

    // ---------------- gate 3: a ring leaving one side of the window must not come back on the other
    {
        LegWavesSim s;
        if (!NewSim(s)) return 2;
        s.synthetic = true;
        s.synAmp = 0.0f;
        s.Frame(0.0f, 0.0f, 0.0f, nullptr, nullptr, nullptr);
        float edgeX = s.originX + N * s.cell;
        Drop(s, edgeX - 4.0f, 0.0f, 0.5f, 0.2f);
        double e0 = SumH2(s.ReadState(), 0, N);
        int strip = (int)(8.0f / s.cell);
        double worstFar = 0.0, backIn = 0.0;
        for (int f = 1; f <= 60 * 30; ++f)
        {
            s.Frame(1.0f / 60.0f, 0.0f, 0.0f, nullptr, nullptr, nullptr);
            if (f % 15 != 0) continue;
            std::vector<float> hv = s.ReadState();
            worstFar = fmax(worstFar, SumH2(hv, 0, strip));
            if (f == 60 * 30) backIn = SumH2(hv, strip, N - strip);
        }
        bool ok3 = worstFar / e0 < 0.01;
        printf("gate 3: drop 4 m from the +x edge, 30 s: worst energy in the opposite 8 m strip = %.4f %% of the drop's  %s\n", 100.0 * worstFar / e0,
            ok3 ? "PASS" : "FAIL");
        printf("  (reported) energy left inside the window after 30 s: %.3f %% of the drop's\n", 100.0 * backIn / e0);
        failed += ok3 ? 0 : 1;
    }

    // ---------------- gate 5 (added in C0): the window follows the camera; a ring must stay where it is in the world
    {
        LegWavesSim s;
        if (!NewSim(s)) return 2;
        s.synthetic = true;
        s.synAmp = 0.0f;
        s.Frame(0.0f, 0.0f, 0.0f, nullptr, nullptr, nullptr);
        Drop(s, 0.0f, 0.0f, 0.5f, 0.2f);
        float camX = 0.0f, camZ = 0.0f;
        for (int f = 1; f <= 120; ++f)
        {
            camX += 5.0f / 60.0f;   // 5 m/s along x, 2.5 m/s along z: 10 m and 5 m in 2 s
            camZ += 2.5f / 60.0f;
            s.Frame(1.0f / 60.0f, camX, camZ, nullptr, nullptr, nullptr);
        }
        std::vector<float> hv = s.ReadState();
        float rMoving = RingRadius(s, hv, 0.0f, 0.0f);
        float rWrong = RingRadius(s, hv, camX, camZ);   // a ring glued to the camera would be centred here instead
        bool ok5 = fabsf(rMoving - r2[1]) / r2[1] < 0.05f;
        printf("gate 5: camera moving 5.6 m/s for 2 s: ring radius about its world centre %.3f m vs %.3f m with the camera still  %s\n", rMoving,
            r2[1], ok5 ? "PASS" : "FAIL");
        printf("  (reported) ring radius about the camera's position %.3f m (a ring that followed the camera would show ~%.2f m here)\n", rWrong, r2[1]);
        failed += ok5 ? 0 : 1;
    }

    printf(failed == 0 ? "ALL GATES PASSED\n" : "%d GATE(S) FAILED\n", failed);
    return failed == 0 ? 0 : 1;
}
