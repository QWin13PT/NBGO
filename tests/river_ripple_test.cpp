// River v3 fine ripples (river_ripple_cs.hlsl + river_ripple_fft_cs.hlsl: Airy waves on a 4 cm grid, solved per wave number after
// Jeschke & Wojtan 2023) on synthetic water: everything is river, the flow is uniform.
//   C "dispersion": standing waves of 0.16 / 0.32 / 0.64 / 1.28 m in still water, no sources: the measured period must match
//        real water's, omega^2 = (g k + sigma/rho k^3) tanh(k d) at d = 0.3 m, within 2 % (the reason for this solver: every
//        wavelength at its true speed).
//   A "walk": still water; two legs (7 cm round) stride along a line at 1.0 m/s for 3 s, then stand for 4 s.
//   B "current": a 1 m/s current along +x; one leg stands still for 4 s.
// Checks:
//   - finite and bounded (|h| < 2 cm),
//   - A: ripples while walking (peak 2-20 mm); they spread as rings (human 2026-10-09: "rings do not spread"): beside the path
//        (0.6 m behind the leg) |h| > 0.6 mm at 0.5 m, and 1 s after stopping > 0.4 mm 0.6 m from the leg; they settle (3 s after
//        stopping below 35 % of the peak),
//   - B: a steady pattern (the last second changes the peak by < 30 %), carried downstream (|h| > 0.3 mm within 0.4 m of a point
//        1 m downstream).
// Options (environment): RIP_EYE=x,y,z the camera (window centre), RIP_LEGS=x0,z0,dirx,dirz where the walk starts and its
// direction - to place the field under Snake in a capture for the frame emulator (EMU_R3_RIP).
// Writes h (float32, 512 x 512) at a few frames for tests\river_ripple_png.py.
// Build / run: tests\run_ripple_test.bat [depth damping source viscosity] (needs MSVC).
#include <d3d11.h>
#include <d3dcompiler.h>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>
#pragma comment(lib, "d3d11.lib")
#pragma comment(lib, "d3dcompiler.lib")

static ID3D11Device* g_dev;
static ID3D11DeviceContext* g_ctx;

struct Inc : ID3DInclude
{
    HRESULT __stdcall Open(D3D_INCLUDE_TYPE, LPCSTR name, LPCVOID, LPCVOID* data, UINT* bytes) override
    {
        const char* dirs[] = { "src\\shaders\\common\\", "src\\shaders\\custom\\" };
        for (const char* d : dirs)
        {
            std::ifstream f(std::string(d) + name, std::ios::binary);
            if (f)
            {
                std::string* s = new std::string((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
                *data = s->data();
                *bytes = (UINT)s->size();
                return S_OK;
            }
        }
        return E_FAIL;
    }
    HRESULT __stdcall Close(LPCVOID) override { return S_OK; }
};

static ID3D11Buffer* Cb(const void* p, UINT bytes)
{
    D3D11_BUFFER_DESC d = {};
    d.ByteWidth = (bytes + 15) & ~15u;
    d.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    std::vector<char> pad(d.ByteWidth, 0);
    memcpy(pad.data(), p, bytes);
    D3D11_SUBRESOURCE_DATA sd = { pad.data(), 0, 0 };
    ID3D11Buffer* b = nullptr;
    g_dev->CreateBuffer(&d, &sd, &b);
    return b;
}

struct Tex
{
    ID3D11Texture2D* t = nullptr;
    ID3D11ShaderResourceView* s = nullptr;
    ID3D11UnorderedAccessView* u = nullptr;
};

static Tex MakeTex(int n, DXGI_FORMAT f, const void* data, UINT rowBytes)
{
    Tex r;
    D3D11_TEXTURE2D_DESC d = {};
    d.Width = d.Height = n;
    d.MipLevels = d.ArraySize = 1;
    d.Format = f;
    d.SampleDesc.Count = 1;
    d.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS;
    D3D11_SUBRESOURCE_DATA sd = { data, rowBytes, 0 };
    g_dev->CreateTexture2D(&d, data ? &sd : nullptr, &r.t);
    g_dev->CreateShaderResourceView(r.t, nullptr, &r.s);
    g_dev->CreateUnorderedAccessView(r.t, nullptr, &r.u);
    return r;
}

static ID3D11ComputeShader* Compile(const wchar_t* file, const char* entry, const D3D_SHADER_MACRO* macros = nullptr)
{
    Inc inc;
    ID3DBlob* blob = nullptr;
    ID3DBlob* err = nullptr;
    if (FAILED(D3DCompileFromFile(file, macros, &inc, entry, "cs_5_0", D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &blob, &err)))
    {
        printf("compile %s failed: %s\n", entry, err ? (const char*)err->GetBufferPointer() : "?");
        return nullptr;
    }
    ID3D11ComputeShader* cs = nullptr;
    g_dev->CreateComputeShader(blob->GetBufferPointer(), blob->GetBufferSize(), nullptr, &cs);
    return cs;
}

static const float kCell = 0.04f;
static float g_eye[3] = { 1003.0f, 50.0f, -497.0f };

static float HAt(const std::vector<float>& h, float x, float z)
{
    int cx = (int)floorf(x / kCell), cz = (int)floorf(z / kCell);
    return h[(size_t)(cz & 511) * 512 + (cx & 511)];
}

static float MaxAbsNear(const std::vector<float>& h, float x, float z, float r)
{
    float m = 0.0f;
    int n = (int)(r / kCell);
    for (int dz = -n; dz <= n; ++dz)
        for (int dx = -n; dx <= n; ++dx)
            m = fmaxf(m, fabsf(HAt(h, x + dx * kCell, z + dz * kCell)));
    return m;
}

// the shader's world cell of a texel, and its tile stamp
static int CellOf(int t, int axis)
{
    int lo = (int)floorf(g_eye[axis] / kCell) - 256;
    return lo + (((t - lo) % 512) + 512) % 512;
}

static float Stamp(int cx, int cz)
{
    int tx = (int)floorf(cx / 512.0f), tz = (int)floorf(cz / 512.0f);
    return 1.0f + (float)((tx + 512) * 1024 + (tz + 512));
}

struct Ripples
{
    ID3D11ComputeShader* cs[4] = {};
    ID3D11ComputeShader* fft[4] = {};
    ID3D11Buffer* cbScene = nullptr;
    ID3D11Buffer* cbRiver = nullptr;
    Tex geom, flow, contact, mask, state, meta, z[2];
    ID3D11Texture2D* stage = nullptr;

    void Clear()
    {
        ID3D11ShaderResourceView* n[13] = {};
        ID3D11UnorderedAccessView* nu[3] = {};
        g_ctx->CSSetShaderResources(0, 13, n);
        g_ctx->CSSetUnorderedAccessViews(0, 3, nu, nullptr);
    }

    void Fft(int which, int from)
    {
        g_ctx->CSSetShaderResources(0, 1, &z[from].s);
        g_ctx->CSSetUnorderedAccessViews(0, 1, &z[1 - from].u, nullptr);
        g_ctx->CSSetShader(fft[which], nullptr, 0);
        g_ctx->Dispatch(1, 512, 1);
        Clear();
    }

    void Step()
    {
        g_ctx->CSSetConstantBuffers(2, 1, &cbScene);
        g_ctx->CSSetConstantBuffers(8, 1, &cbRiver);
        g_ctx->CSSetShaderResources(8, 1, &contact.s);
        g_ctx->CSSetUnorderedAccessViews(0, 1, &mask.u, nullptr);
        g_ctx->CSSetShader(cs[0], nullptr, 0);
        g_ctx->Dispatch(64, 64, 1);
        Clear();
        ID3D11ShaderResourceView* in[13] = { nullptr, nullptr, geom.s, nullptr, nullptr, nullptr, flow.s, nullptr, nullptr, mask.s, state.s, meta.s, nullptr };
        g_ctx->CSSetShaderResources(0, 13, in);
        ID3D11UnorderedAccessView* zu[3] = { nullptr, nullptr, z[0].u };
        g_ctx->CSSetUnorderedAccessViews(0, 3, zu, nullptr);
        g_ctx->CSSetShader(cs[1], nullptr, 0);
        g_ctx->Dispatch(64, 64, 1);
        Clear();
        Fft(0, 0);
        Fft(1, 1);
        g_ctx->CSSetShaderResources(12, 1, &z[0].s);
        ID3D11UnorderedAccessView* su[3] = { nullptr, nullptr, z[1].u };
        g_ctx->CSSetUnorderedAccessViews(0, 3, su, nullptr);
        g_ctx->CSSetShader(cs[2], nullptr, 0);
        g_ctx->Dispatch(64, 64, 1);
        Clear();
        Fft(2, 1);
        Fft(3, 0);
        ID3D11ShaderResourceView* fin[13] = { nullptr, nullptr, geom.s, nullptr, nullptr, nullptr, flow.s, nullptr, nullptr, mask.s, nullptr, nullptr, z[1].s };
        g_ctx->CSSetShaderResources(0, 13, fin);
        ID3D11UnorderedAccessView* ru[2] = { state.u, meta.u };
        g_ctx->CSSetUnorderedAccessViews(0, 2, ru, nullptr);
        g_ctx->CSSetShader(cs[3], nullptr, 0);
        g_ctx->Dispatch(64, 64, 1);
        Clear();
    }

    bool Read(std::vector<float>& h)
    {
        g_ctx->CopyResource(stage, state.t);
        D3D11_MAPPED_SUBRESOURCE m;
        g_ctx->Map(stage, 0, D3D11_MAP_READ, 0, &m);
        bool finite = true;
        for (int y = 0; y < 512; ++y)
        {
            const float* row = (const float*)((const char*)m.pData + (size_t)y * m.RowPitch);
            for (int x = 0; x < 512; ++x)
            {
                float v = row[x * 4];
                h[(size_t)y * 512 + x] = v;
                if (!std::isfinite(v)) finite = false;
            }
        }
        g_ctx->Unmap(stage, 0);
        return finite;
    }

    // start from a given height field (phi 0) with valid stamps
    void Reset(const std::vector<float>* h0)
    {
        std::vector<float> s(512 * 512 * 4, 0.0f), mt(512 * 512 * 2, 0.0f);
        for (int y = 0; y < 512; ++y)
            for (int x = 0; x < 512; ++x)
            {
                size_t i = (size_t)y * 512 + x;
                if (h0) s[i * 4] = (*h0)[i];
                mt[i * 2 + 1] = Stamp(CellOf(x, 0), CellOf(y, 2));
            }
        g_ctx->UpdateSubresource(state.t, 0, nullptr, s.data(), 512 * 16, 0);
        g_ctx->UpdateSubresource(meta.t, 0, nullptr, mt.data(), 512 * 8, 0);
    }

    void SetFlow(float fx)
    {
        std::vector<float> f(256 * 256 * 4, 0.0f);
        for (size_t i = 0; i < 256 * 256; ++i) f[i * 4] = fx;
        g_ctx->UpdateSubresource(flow.t, 0, nullptr, f.data(), 256 * 16, 0);
    }
};

int main(int argc, char** argv)
{
    const char* outDir = argc > 1 ? argv[1] : ".";
    if (getenv("RIP_EYE"))
    {
        sscanf_s(getenv("RIP_EYE"), "%f,%f,%f", &g_eye[0], &g_eye[1], &g_eye[2]);
    }
    float x0 = g_eye[0] - 2.5f, z0 = g_eye[2] + 1.5f, dirX = 1.0f, dirZ = 0.0f;
    if (getenv("RIP_LEGS"))
    {
        sscanf_s(getenv("RIP_LEGS"), "%f,%f,%f,%f", &x0, &z0, &dirX, &dirZ);
    }
    D3D_FEATURE_LEVEL fl;
    if (FAILED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION, &g_dev, &fl, &g_ctx)))
    {
        printf("no device\n");
        return 1;
    }
    Ripples R;
    const char* entries[4] = { "mask_main", "advect_main", "spectrum_main", "finalize_main" };
    for (int i = 0; i < 4; ++i)
    {
        R.cs[i] = Compile(L"src\\shaders\\custom\\river_ripple_cs.hlsl", entries[i]);
        D3D_SHADER_MACRO fm[] = { { "MGSVCS_FFT_VERTICAL", (i & 1) ? "1" : "0" }, { "MGSVCS_FFT_INVERSE", (i & 2) ? "1" : "0" }, { nullptr, nullptr } };
        R.fft[i] = Compile(L"src\\shaders\\custom\\river_ripple_fft_cs.hlsl", "main", fm);
        if (!R.cs[i] || !R.fft[i]) return 1;
    }
    float scene[24 * 4] = {};
    for (int r = 0; r < 3; ++r)
    {
        scene[(8 + r) * 4 + r] = 1.0f;
        scene[(8 + r) * 4 + 3] = -g_eye[r];
    }
    scene[11 * 4 + 3] = 1.0f;
    R.cbScene = Cb(scene, sizeof(scene));
    // the plugin defaults: r0.x 0.5 m cells, r5.y dt, r10.z short-wave damping 1.5e-4 m^2/s, r11 = (gain 1, depth 0.3 m, damping
    // 0.2 /s, source 12 mm)
    float rp[68] = {};   // cRiverSim r0..r16 (r13.zw: raindrops, set only by the rain case; r16.w splash droplets: RIP_SPLASH)
    rp[0] = 0.5f;
    rp[1] = 9.81f;
    rp[21] = 1.0f / 60.0f;
    rp[42] = argc > 5 ? (float)atof(argv[5]) : 2.0e-5f;   // was 1.5e-4 until 2026-10-18
    rp[44] = 1.0f;
    rp[45] = argc > 2 ? (float)atof(argv[2]) : 0.3f;
    rp[46] = argc > 3 ? (float)atof(argv[3]) : 0.2f;
    rp[47] = argc > 4 ? (float)atof(argv[4]) : 0.012f;
    rp[67] = getenv("RIP_SPLASH") ? (float)atof(getenv("RIP_SPLASH")) : 0.0f;   // splash droplets round moving legs
    R.cbRiver = Cb(rp, sizeof(rp));
    printf("ripples (Airy): depth %.2f m, damping %.2f /s + %.1e k^2, source %.4f m\n", rp[45], rp[46], rp[42], rp[47]);
    std::vector<float> geom(256 * 256 * 4, 0.0f);
    for (size_t i = 0; i < 256 * 256; ++i)
    {
        geom[i * 4 + 0] = 0.6f;
        geom[i * 4 + 1] = 1.0f;   // KIND_WATER
    }
    R.geom = MakeTex(256, DXGI_FORMAT_R32G32B32A32_FLOAT, geom.data(), 256 * 16);
    R.flow = MakeTex(256, DXGI_FORMAT_R32G32B32A32_FLOAT, nullptr, 0);
    R.contact = MakeTex(512, DXGI_FORMAT_R32_UINT, nullptr, 0);
    R.mask = MakeTex(512, DXGI_FORMAT_R16_FLOAT, nullptr, 0);
    R.state = MakeTex(512, DXGI_FORMAT_R32G32B32A32_FLOAT, nullptr, 0);
    R.meta = MakeTex(512, DXGI_FORMAT_R32G32_FLOAT, nullptr, 0);
    R.z[0] = MakeTex(512, DXGI_FORMAT_R32G32_FLOAT, nullptr, 0);
    R.z[1] = MakeTex(512, DXGI_FORMAT_R32G32_FLOAT, nullptr, 0);
    {
        D3D11_TEXTURE2D_DESC sd = {};
        sd.Width = sd.Height = 512;
        sd.MipLevels = sd.ArraySize = 1;
        sd.Format = DXGI_FORMAT_R32G32B32A32_FLOAT;
        sd.SampleDesc.Count = 1;
        sd.Usage = D3D11_USAGE_STAGING;
        sd.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        g_dev->CreateTexture2D(&sd, nullptr, &R.stage);
    }
    int fails = 0;
    std::vector<float> h(512 * 512);
    std::vector<uint32_t> noContact(512 * 512, 0);

    // ---- C: dispersion (standing waves, periods vs theory)
    {
        R.SetFlow(0.0f);
        g_ctx->UpdateSubresource(R.contact.t, 0, nullptr, noContact.data(), 512 * 4, 0);
        const int ns[4] = { 128, 64, 32, 16 };   // wavelength = 20.48 m / n
        float worst = 0.0f;
        for (int w = 0; w < 4; ++w)
        {
            float lambda = 512 * kCell / ns[w];
            float k = 6.2831853f / lambda;
            std::vector<float> h0(512 * 512);
            for (int y = 0; y < 512; ++y)
                for (int x = 0; x < 512; ++x)
                    h0[(size_t)y * 512 + x] = 0.002f * cosf(k * (CellOf(x, 0) + 0.5f) * kCell);
            R.Reset(&h0);
            float omega = sqrtf((9.81f * k + 7.28e-5f * k * k * k) * tanhf(k * rp[45]));
            float T = 6.2831853f / omega;
            int frames = (int)ceilf(3.2f * T * 60.0f);
            float prev = 0.0f;
            std::vector<float> crossings;
            float px = g_eye[0] + 0.3f * lambda, pz = g_eye[2];   // near a crest, away from the window's edge
            for (int f = 0; f < frames; ++f)
            {
                R.Step();
                if (!R.Read(h)) { printf("dispersion: NaN\n"); fails++; break; }
                float v = HAt(h, px, pz) - 0.0f;
                float t = (f + 1) / 60.0f;
                if (f > 0 && ((prev < 0.0f) != (v < 0.0f)))
                {
                    crossings.push_back(t - (1.0f / 60.0f) * v / (v - prev));   // linear interpolation of the zero crossing
                }
                prev = v;
            }
            float Tm = crossings.size() >= 3 ? 2.0f * (crossings.back() - crossings.front()) / (crossings.size() - 1) : 0.0f;
            float err = Tm > 0.0f ? fabsf(Tm / T - 1.0f) : 1.0f;
            worst = fmaxf(worst, err);
            printf("  dispersion: wavelength %.2f m: period %.3f s measured, %.3f s real water (speed %.2f m/s): %.1f %%\n",
                lambda, Tm, T, omega / k, err * 100.0f);
        }
        bool ok = worst < 0.02f;
        printf("dispersion: worst %.1f %% -> %s\n", worst * 100.0f, ok ? "PASS" : "FAIL");
        fails += ok ? 0 : 1;
    }

    // ---- A walk, B current
    for (int scen = 0; scen < 2; ++scen)
    {
        const bool walk = scen == 0;
        R.SetFlow(walk ? 0.0f : 1.0f);
        R.Reset(nullptr);
        const float walkSpeed = 1.0f, walkT = 3.0f;
        const int frames = walk ? 420 : 240;
        const int dumps[3] = { walk ? 90 : 60, walk ? 179 : 150, 239 };
        bool finite = true;
        float peak = 0.0f, walkPeak = 0.0f, after3 = 0.0f, side = 0.0f, afterStop = 0.0f;
        float lastSecLo = 1e9f, lastSecHi = 0.0f, down = 0.0f, up = 0.0f;
        float lx[2] = {}, lz[2] = {};
        for (int f = 0; f < frames; ++f)
        {
            float t = f / 60.0f;
            std::vector<uint32_t> contact(512 * 512, 0);
            for (int leg = 0; leg < (walk ? 2 : 1); ++leg)
            {
                float tw = t < walkT ? t : walkT;
                float stride = (walk && t < walkT) ? 0.25f * sinf(t * 2.0f * 3.14159f * 1.0f + leg * 3.14159f) : 0.0f;
                float along = walk ? walkSpeed * tw + stride : 0.0f, sideOff = leg * 0.3f;
                lx[leg] = (walk ? x0 : g_eye[0] - 2.5f) + dirX * along - dirZ * sideOff;
                lz[leg] = (walk ? z0 : g_eye[2] + 1.5f) + dirZ * along + dirX * sideOff;
                for (int dz = -3; dz <= 3; ++dz)
                    for (int dx = -3; dx <= 3; ++dx)
                    {
                        float px = (floorf(lx[leg] / kCell) + dx + 0.5f) * kCell, pz = (floorf(lz[leg] / kCell) + dz + 0.5f) * kCell;
                        if ((px - lx[leg]) * (px - lx[leg]) + (pz - lz[leg]) * (pz - lz[leg]) > 0.07f * 0.07f) continue;
                        contact[(size_t)((int)floorf(pz / kCell) & 511) * 512 + ((int)floorf(px / kCell) & 511)] = 1u;
                    }
            }
            g_ctx->UpdateSubresource(R.contact.t, 0, nullptr, contact.data(), 512 * 4, 0);
            R.Step();
            bool wanted = (f % 10) == 9 || f == dumps[0] || f == dumps[1] || f == dumps[2];
            if (!wanted)
            {
                continue;
            }
            if (!R.Read(h)) finite = false;
            float mx = 0.0f;
            for (float v : h) mx = fmaxf(mx, fabsf(v));
            peak = fmaxf(peak, mx);
            float bx = -dirZ, bz = dirX;
            if (walk)
            {
                if (t < walkT) walkPeak = fmaxf(walkPeak, mx);
                if (f == 179)
                {
                    float px = lx[0] - dirX * 0.6f, pz = lz[0] - dirZ * 0.6f;
                    side = MaxAbsNear(h, px - bx * 0.5f, pz - bz * 0.5f, 0.06f);
                    printf("  end of the walk, max |h| beside the path, 0.6 m behind the leg:");
                    for (int k = 0; k <= 8; ++k)
                    {
                        printf(" %.1f m %.5f", 0.1f * k, MaxAbsNear(h, px - bx * 0.1f * k, pz - bz * 0.1f * k, 0.04f));
                    }
                    printf("\n");
                }
                if (f == 239) afterStop = MaxAbsNear(h, lx[0] - bx * 0.6f, lz[0] - bz * 0.6f, 0.06f);
                if (t > walkT + 3.0f) after3 = fmaxf(after3, mx);
            }
            else
            {
                if (t >= 3.0f) { lastSecLo = fminf(lastSecLo, mx); lastSecHi = fmaxf(lastSecHi, mx); }
                if (f == frames - 1)
                {
                    down = MaxAbsNear(h, lx[0] + 1.0f, lz[0], 0.4f);
                    up = MaxAbsNear(h, lx[0] - 0.4f, lz[0], 0.08f);
                }
            }
            if (f == dumps[0] || f == dumps[1] || f == dumps[2])
            {
                char name[512];
                sprintf_s(name, "%s\\ripple_%s_%d.f32", outDir, walk ? "walk" : "current", f);
                FILE* fp = nullptr;
                fopen_s(&fp, name, "wb");
                if (fp)
                {
                    fwrite(h.data(), 4, h.size(), fp);
                    fclose(fp);
                }
            }
        }
        if (walk)
        {
            bool ok = finite && peak < 0.02f && walkPeak > 0.002f && walkPeak < 0.02f && side > 0.0006f && afterStop > 0.0004f &&
                after3 < 0.35f * walkPeak;
            printf("walk: finite %s, peak %.4f m (walking %.4f), 0.5 m beside the path %.5f m, 1 s after stopping 0.6 m away %.5f m, "
                "3 s after stopping %.5f m -> %s\n", finite ? "yes" : "NO", peak, walkPeak, side, afterStop, after3, ok ? "PASS" : "FAIL");
            fails += ok ? 0 : 1;
        }
        else
        {
            bool steady = lastSecHi < 1.3f * lastSecLo;
            bool ok = finite && peak < 0.02f && steady && down > 0.0003f;
            printf("current: finite %s, peak %.4f m, last second %.4f..%.4f m (%s), 1 m downstream %.5f m, 0.4 m upstream %.5f m -> %s\n",
                finite ? "yes" : "NO", peak, lastSecLo, lastSecHi, steady ? "steady" : "NOT steady", down, up, ok ? "PASS" : "FAIL");
            fails += ok ? 0 : 1;
        }
        printf("legs end at world (%.2f, %.2f)\n", lx[0], lz[0]);
    }
    // ---- D: raindrops (ADR-0037 amendment 21): 25 drops / m^2 / s (the plugin's rate at strength 1), 4 mm dips, 1 s of rain on still water: finite, a field of small
    // rings (RMS between 0.02 and 3 mm), no single cell running away, and different drops every frame (the frame index in r5.x)
    {
        R.SetFlow(0.0f);
        g_ctx->UpdateSubresource(R.contact.t, 0, nullptr, noContact.data(), 512 * 4, 0);
        R.Reset(nullptr);
        float rr[68];
        memcpy(rr, rp, sizeof(rr));
        rr[54] = 25.0f;
        rr[55] = 0.004f;
        int rainFrames = 60;
        if (getenv("RIP_RAIN"))   // RIP_RAIN=<drops per m^2 per s>,<dip m>,<frames>: look at other rain (no pass / fail change)
        {
            sscanf_s(getenv("RIP_RAIN"), "%f,%f,%d", &rr[54], &rr[55], &rainFrames);
        }
        for (int f = 0; f < rainFrames; ++f)
        {
            rr[20] = (float)f;
            g_ctx->UpdateSubresource(R.cbRiver, 0, nullptr, rr, 0, 0);
            R.Step();
        }
        bool finite = R.Read(h);
        double sum2 = 0.0;
        float peak = 0.0f;
        int moving = 0;
        for (size_t i = 0; i < h.size(); ++i)
        {
            sum2 += (double)h[i] * h[i];
            peak = std::fabs(h[i]) > peak ? std::fabs(h[i]) : peak;
            moving += std::fabs(h[i]) > 1e-4f ? 1 : 0;
        }
        float rms = (float)std::sqrt(sum2 / (double)h.size());
        bool ok = finite && rms > 2e-5f && rms < 3e-3f && peak < 0.02f && moving > (int)(h.size() / 10);
        printf("rain: finite %s, RMS %.5f m, peak %.4f m, cells moving %.1f %% -> %s\n", finite ? "yes" : "NO", rms, peak,
            100.0f * moving / (float)h.size(), ok ? "PASS" : "FAIL");
        fails += ok ? 0 : 1;
        if (FILE* fp = fopen((std::string(outDir) + "\\ripple_rain.f32").c_str(), "wb"))
        {
            fwrite(h.data(), 4, h.size(), fp);
            fclose(fp);
        }
        g_ctx->UpdateSubresource(R.cbRiver, 0, nullptr, rp, 0, 0);
    }
    printf("RESULT: %s\n", fails == 0 ? "PASS" : "FAIL");
    return fails == 0 ? 0 : 1;
}
