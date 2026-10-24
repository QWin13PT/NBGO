// River v3 fine ripples (river_ripple_cs.hlsl + river_ripple_fft_cs.hlsl: Airy waves in the flow-rate form of Jeschke & Wojtan
// 2023, ADR-0037 amendment 29) on synthetic water, for each grid: NEAR (2 cm cells, window 4 m ahead of the camera) and FAR (8 cm,
// round the camera). Everything is river unless a case adds a rock; the flow is uniform.
//   C "dispersion": standing waves of 3 cells to 32 cells per wavelength in still water, no sources: the measured period must match
//        real water's, omega^2 = (g k + sigma/rho k^3) tanh(k d) at d = 0.3 m, within 2 % (every wavelength at its true speed; the
//        grid's own wave number and the time step's frequency correction make it exact even 3 cells long).
//   E "walls": a ring from a drop next to a rock (dry cells), no damping: the rock must REFLECT it - the water's wave energy
//        (sum of h^2) 3 s after the drop, relative to the same drop in open water, stays above 85 % (amendment 29; until then a
//        ring that reached a rock disappeared), and nothing leaks into the rock.
//   A "walk": still water; two legs (7 cm round) stride along a line at 1.0 m/s for 3 s, then stand for 4 s.
//   B "current": a 1 m/s current along +x; one leg stands still for 4 s.
//   D "rain": 25 drops / m^2 / s for 1 s on still water.
// Checks: finite and bounded (|h| < 2 cm); A: ripples while walking (peak 1-20 mm), rings spread beside the path and after
// stopping, and settle; B: a steady pattern carried downstream; D: a field of small rings.
// Options (environment): RIP_CASCADES=0,1 which grids; RIP_EYE=x,y,z the camera; RIP_LEGS=x0,z0,dirx,dirz the walk; RIP_SPLASH;
// RIP_RAIN=<rate>,<dip>,<frames>.
// Writes h (float32, 512 x 512) at a few frames per grid for tests\river_ripple_png.py.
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

// the grid under test (river_ripple_common.hlsli): cell size and window centre (near: 4 m ahead of the camera along +z, which is
// the view direction of the identity view matrix below)
static float kCell = 0.04f;
static float g_eye[3] = { 1003.0f, 50.0f, -497.0f };
static float g_centre[2] = { 1003.0f, -497.0f };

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
    int lo = (int)floorf(g_centre[axis] / kCell) - 256;
    return lo + (((t - lo) % 512) + 512) % 512;
}

static float Stamp(int cx, int cz)
{
    int tx = (int)floorf(cx / 512.0f), tz = (int)floorf(cz / 512.0f);
    return 1.0f + (float)((tx + 2048) * 4096 + (tz + 2048));
}

struct Ripples
{
    ID3D11ComputeShader* cs[4] = {};
    ID3D11ComputeShader* fft[4] = {};
    ID3D11Buffer* cbScene = nullptr;
    ID3D11Buffer* cbRiver = nullptr;
    Tex geom, flow, contact, mask, state, meta, qa, z[2];
    ID3D11Buffer* bucket[2] = {};                 // splash impact buckets: [0] this frame, [1] the frame before (t15, t16)
    ID3D11ShaderResourceView* bucketS[2] = {};
    ID3D11Texture2D* stage = nullptr;

    void Clear()
    {
        ID3D11ShaderResourceView* n[17] = {};
        ID3D11UnorderedAccessView* nu[4] = {};
        g_ctx->CSSetShaderResources(0, 17, n);
        g_ctx->CSSetUnorderedAccessViews(0, 4, nu, nullptr);
    }

    void Fft(int which, int from)
    {
        g_ctx->CSSetShaderResources(0, 1, &z[from].s);
        g_ctx->CSSetUnorderedAccessViews(0, 1, &z[1 - from].u, nullptr);
        g_ctx->CSSetShader(fft[which], nullptr, 0);
        g_ctx->Dispatch(1, 512, 1);
        Clear();
    }

    // the plugin's order (mgsvcs_river.h 6b)
    void Step()
    {
        g_ctx->CSSetConstantBuffers(2, 1, &cbScene);
        g_ctx->CSSetConstantBuffers(8, 1, &cbRiver);
        g_ctx->CSSetShaderResources(8, 1, &contact.s);
        g_ctx->CSSetUnorderedAccessViews(0, 1, &mask.u, nullptr);
        g_ctx->CSSetShader(cs[0], nullptr, 0);
        g_ctx->Dispatch(64, 64, 1);
        Clear();
        ID3D11ShaderResourceView* in[17] = { nullptr, nullptr, geom.s, nullptr, nullptr, nullptr, flow.s, nullptr, contact.s, mask.s, state.s, meta.s,
            nullptr, nullptr, nullptr, bucketS[0], bucketS[1] };
        g_ctx->CSSetShaderResources(0, 17, in);
        ID3D11UnorderedAccessView* zu[4] = { nullptr, nullptr, z[0].u, qa.u };
        g_ctx->CSSetUnorderedAccessViews(0, 4, zu, nullptr);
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
        ID3D11ShaderResourceView* fin[15] = { nullptr, nullptr, geom.s, nullptr, nullptr, nullptr, flow.s, nullptr, contact.s, mask.s, nullptr, nullptr,
            z[1].s, qa.s, nullptr };
        g_ctx->CSSetShaderResources(0, 15, fin);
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
                if (!std::isfinite(v) || !std::isfinite(row[x * 4 + 1]) || !std::isfinite(row[x * 4 + 2])) finite = false;
            }
        }
        g_ctx->Unmap(stage, 0);
        return finite;
    }

    // start from a given height field (flow rates 0) with valid stamps
    void Reset(const std::vector<float>* h0)
    {
        std::vector<float> s(512 * 512 * 4, 0.0f), mt(512 * 512 * 2, 0.0f);
        for (int y = 0; y < 512; ++y)
            for (int x = 0; x < 512; ++x)
            {
                size_t i = (size_t)y * 512 + x;
                if (h0) s[i * 4] = (*h0)[i];
                mt[i * 2 + 1] = Stamp(CellOf(x, 0), CellOf(y, 1));
            }
        g_ctx->UpdateSubresource(state.t, 0, nullptr, s.data(), 512 * 16, 0);
        g_ctx->UpdateSubresource(meta.t, 0, nullptr, mt.data(), 512 * 8, 0);
    }

    // the splash buckets: one impact at world (x, z) in "now" (or none), "prev" empty
    void SetImpact(bool on, float x, float z)
    {
        std::vector<uint32_t> b(64 * 64 * 4, 0);
        if (on)
        {
            int bx = (int)floorf(x), bz = (int)floorf(z);
            int i = ((bz & 63) * 64 + (bx & 63)) * 4;
            const uint32_t n = 400;   // splash pixels
            b[i + 0] = (uint32_t)((x - bx) * 4095.0f) * n;
            b[i + 1] = (uint32_t)((z - bz) * 4095.0f) * n;
            b[i + 2] = n;
            b[i + 3] = (((uint32_t)bx & 0x7FFFu) << 16 | ((uint32_t)bz & 0xFFFFu)) + 1u;
        }
        std::vector<uint32_t> e(64 * 64 * 4, 0);
        g_ctx->UpdateSubresource(bucket[0], 0, nullptr, b.data(), 0, 0);
        g_ctx->UpdateSubresource(bucket[1], 0, nullptr, e.data(), 0, 0);
    }

    // one splash spread over several buckets (pixels: world x, z, count), in "now"; "prev" holds the given list (or nothing)
    struct Splash { float x, z; uint32_t n; };
    void SetSplash(const std::vector<Splash>& now, const std::vector<Splash>& prev)
    {
        std::vector<uint32_t> b[2] = { std::vector<uint32_t>(64 * 64 * 4, 0), std::vector<uint32_t>(64 * 64 * 4, 0) };
        for (int k = 0; k < 2; ++k)
            for (const Splash& p : (k == 0 ? now : prev))
            {
                int bx = (int)floorf(p.x), bz = (int)floorf(p.z);
                int i = ((bz & 63) * 64 + (bx & 63)) * 4;
                b[k][i + 0] += (uint32_t)((p.x - bx) * 4095.0f) * p.n;
                b[k][i + 1] += (uint32_t)((p.z - bz) * 4095.0f) * p.n;
                b[k][i + 2] += p.n;
                b[k][i + 3] = (((uint32_t)bx & 0x7FFFu) << 16 | ((uint32_t)bz & 0xFFFFu)) + 1u;
            }
        g_ctx->UpdateSubresource(bucket[0], 0, nullptr, b[0].data(), 0, 0);
        g_ctx->UpdateSubresource(bucket[1], 0, nullptr, b[1].data(), 0, 0);
    }

    void SetFlow(float fx)
    {
        std::vector<float> f(256 * 256 * 4, 0.0f);
        for (size_t i = 0; i < 256 * 256; ++i) f[i * 4] = fx;
        g_ctx->UpdateSubresource(flow.t, 0, nullptr, f.data(), 256 * 16, 0);
    }

    // coarse geometry: all water, or water with a dry block (a rock) covering world [x0, x1] x [z0, z1]
    void SetGeom(bool rock, float x0 = 0, float x1 = 0, float z0 = 0, float z1 = 0)
    {
        std::vector<float> g(256 * 256 * 4, 0.0f);
        int lox = (int)floorf(g_eye[0] / 0.5f) - 128, loz = (int)floorf(g_eye[2] / 0.5f) - 128;
        for (int y = 0; y < 256; ++y)
            for (int x = 0; x < 256; ++x)
            {
                int cx = lox + (((x - lox) % 256) + 256) % 256, cz = loz + (((y - loz) % 256) + 256) % 256;
                float wx = (cx + 0.5f) * 0.5f, wz = (cz + 0.5f) * 0.5f;
                bool dry = rock && wx > x0 && wx < x1 && wz > z0 && wz < z1;
                size_t i = (size_t)y * 256 + x;
                g[i * 4 + 0] = dry ? 0.0f : 0.6f;
                g[i * 4 + 1] = dry ? 3.0f : 1.0f;   // KIND_OBSTACLE / KIND_WATER
            }
        g_ctx->UpdateSubresource(geom.t, 0, nullptr, g.data(), 256 * 16, 0);
    }
};

int main(int argc, char** argv)
{
    const char* outDir = argc > 1 ? argv[1] : ".";
    if (getenv("RIP_EYE"))
    {
        sscanf_s(getenv("RIP_EYE"), "%f,%f,%f", &g_eye[0], &g_eye[1], &g_eye[2]);
    }
    std::vector<int> cascades = { 0, 1 };
    if (getenv("RIP_CASCADES"))
    {
        cascades.clear();
        for (const char* p = getenv("RIP_CASCADES"); *p; ++p)
            if (*p == '0' || *p == '1') cascades.push_back(*p - '0');
    }
    D3D_FEATURE_LEVEL fl;
    if (FAILED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION, &g_dev, &fl, &g_ctx)))
    {
        printf("no device\n");
        return 1;
    }
    int fails = 0;
    for (int casc : cascades)
    {
        kCell = casc == 0 ? 0.02f : 0.08f;
        g_centre[0] = g_eye[0];
        g_centre[1] = g_eye[2] + (casc == 0 ? 4.0f : 0.0f);
        const char* cname = casc == 0 ? "NEAR (2 cm)" : "FAR (8 cm)";
        float x0 = g_centre[0] - 2.5f, z0 = g_centre[1] + 1.0f, dirX = 1.0f, dirZ = 0.0f;
        if (getenv("RIP_LEGS"))
        {
            sscanf_s(getenv("RIP_LEGS"), "%f,%f,%f,%f", &x0, &z0, &dirX, &dirZ);
        }
        Ripples R;
        const char* entries[4] = { "mask_main", "advect_main", "spectrum_main", "finalize_main" };
        // RIP_WALLS=0/1 overrides whether the waterline contact (legs) blocks the ripples (experiments)
        D3D_SHADER_MACRO cm[] = { { "MGSVCS_RIP_CASCADE", casc == 0 ? "0" : "1" }, { getenv("RIP_WALLS") ? "RIP_CONTACT_WALLS" : nullptr,
            getenv("RIP_WALLS") }, { nullptr, nullptr } };
        for (int i = 0; i < 4; ++i)
        {
            R.cs[i] = Compile(L"src\\shaders\\custom\\river_ripple_cs.hlsl", entries[i], cm);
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
        // the plugin defaults: r0.x 0.5 m cells, r5.y dt, r10.z short-wave damping, r11 = (gain 1, depth 0.3 m, damping 0.2 /s, source 12 mm)
        float rp[72] = {};   // cRiverSim r0..r17 (r13.zw: raindrops, set only by the rain case; r16.w splash droplets: RIP_SPLASH)
        rp[0] = 0.5f;
        rp[1] = 9.81f;
        rp[21] = 1.0f / 60.0f;
        rp[42] = argc > 5 ? (float)atof(argv[5]) : 2.0e-5f;
        rp[44] = 1.0f;
        rp[45] = argc > 2 ? (float)atof(argv[2]) : 0.3f;
        rp[46] = argc > 3 ? (float)atof(argv[3]) : 0.2f;
        rp[47] = argc > 4 ? (float)atof(argv[4]) : 0.012f;
        rp[67] = getenv("RIP_SPLASH") ? (float)atof(getenv("RIP_SPLASH")) : 0.0f;
        R.cbRiver = Cb(rp, sizeof(rp));
        printf("=== %s: depth %.2f m, damping %.2f /s + %.1e k^2, source %.4f m\n", cname, rp[45], rp[46], rp[42], rp[47]);
        R.geom = MakeTex(256, DXGI_FORMAT_R32G32B32A32_FLOAT, nullptr, 0);
        R.SetGeom(false);
        R.flow = MakeTex(256, DXGI_FORMAT_R32G32B32A32_FLOAT, nullptr, 0);
        R.contact = MakeTex(512, DXGI_FORMAT_R32_UINT, nullptr, 0);
        R.mask = MakeTex(512, DXGI_FORMAT_R16_FLOAT, nullptr, 0);
        R.state = MakeTex(512, DXGI_FORMAT_R32G32B32A32_FLOAT, nullptr, 0);
        R.meta = MakeTex(512, DXGI_FORMAT_R32G32_FLOAT, nullptr, 0);
        R.qa = MakeTex(512, DXGI_FORMAT_R32G32B32A32_FLOAT, nullptr, 0);
        R.z[0] = MakeTex(512, DXGI_FORMAT_R32G32_FLOAT, nullptr, 0);
        R.z[1] = MakeTex(512, DXGI_FORMAT_R32G32_FLOAT, nullptr, 0);
        for (int k = 0; k < 2; ++k)
        {
            D3D11_BUFFER_DESC bd = {};
            bd.ByteWidth = 64 * 64 * 16;
            bd.BindFlags = D3D11_BIND_SHADER_RESOURCE;
            bd.MiscFlags = D3D11_RESOURCE_MISC_BUFFER_STRUCTURED;
            bd.StructureByteStride = 16;
            g_dev->CreateBuffer(&bd, nullptr, &R.bucket[k]);
            g_dev->CreateShaderResourceView(R.bucket[k], nullptr, &R.bucketS[k]);
        }
        R.SetImpact(false, 0, 0);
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
        std::vector<float> h(512 * 512);
        std::vector<uint32_t> noContact(512 * 512, 0);
        auto dump = [&](const char* tag) {
            char name[512];
            sprintf_s(name, "%s\\ripple_%s_c%d.f32", outDir, tag, casc);
            FILE* fp = nullptr;
            fopen_s(&fp, name, "wb");
            if (fp) { fwrite(h.data(), 4, h.size(), fp); fclose(fp); }
        };

        // ---- C: dispersion (standing waves, periods vs theory), down to 3 cells per wavelength
        {
            R.SetFlow(0.0f);
            g_ctx->UpdateSubresource(R.contact.t, 0, nullptr, noContact.data(), 512 * 4, 0);
            const float cellsPerWave[5] = { 3.0f, 4.0f, 8.0f, 16.0f, 32.0f };
            float worst = 0.0f;
            for (int w = 0; w < 5; ++w)
            {
                int n = (int)roundf(512.0f / cellsPerWave[w]);   // whole waves in the periodic window
                float lambda = 512 * kCell / n;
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
                // a crest cell (cos = 1) near the centre
                int cx0 = (int)floorf(g_centre[0] / kCell);
                int best = cx0;
                float bestC = -2.0f;
                for (int c = cx0 - 40; c <= cx0 + 40; ++c)
                {
                    float v = cosf(k * (c + 0.5f) * kCell);
                    if (v > bestC) { bestC = v; best = c; }
                }
                float px = (best + 0.5f) * kCell, pz = g_centre[1];
                for (int f = 0; f < frames; ++f)
                {
                    R.Step();
                    if (!R.Read(h)) { printf("dispersion: NaN\n"); fails++; break; }
                    float v = HAt(h, px, pz);
                    float t = (f + 1) / 60.0f;
                    if (f > 0 && ((prev < 0.0f) != (v < 0.0f)))
                    {
                        crossings.push_back(t - (1.0f / 60.0f) * v / (v - prev));
                    }
                    prev = v;
                }
                float Tm = crossings.size() >= 3 ? 2.0f * (crossings.back() - crossings.front()) / (crossings.size() - 1) : 0.0f;
                float err = Tm > 0.0f ? fabsf(Tm / T - 1.0f) : 1.0f;
                worst = fmaxf(worst, err);
                printf("  dispersion: %.1f cells per wave (%.3f m): period %.4f s measured, %.4f s real water (speed %.3f m/s): %.2f %%\n",
                    512.0f / n, lambda, Tm, T, omega / k, err * 100.0f);
            }
            bool ok = worst < 0.02f;
            printf("dispersion: worst %.2f %% -> %s\n", worst * 100.0f, ok ? "PASS" : "FAIL");
            fails += ok ? 0 : 1;
        }

        // ---- E: walls (a rock reflects the ring of a drop); no damping, so the open-water run keeps its energy too
        {
            float rq[72];
            memcpy(rq, rp, sizeof(rq));
            rq[42] = 0.0f;
            rq[46] = 0.0f;
            g_ctx->UpdateSubresource(R.cbRiver, 0, nullptr, rq, 0, 0);
            R.SetFlow(0.0f);
            g_ctx->UpdateSubresource(R.contact.t, 0, nullptr, noContact.data(), 512 * 4, 0);
            // the rock: a 2 m wide block whose face lies 12 cells east of the drop (on 0.5 m coarse cell boundaries)
            float faceX = (floorf((g_centre[0] + 12 * kCell) / 0.5f) + 1.0f) * 0.5f;
            float dropX = faceX - 12 * kCell, dropZ = g_centre[1];
            float half = (256 - 40) * kCell;
            float sigma = 1.5f * kCell;
            std::vector<float> h0(512 * 512);
            for (int y = 0; y < 512; ++y)
                for (int x = 0; x < 512; ++x)
                {
                    float wx = (CellOf(x, 0) + 0.5f) * kCell - dropX, wz = (CellOf(y, 1) + 0.5f) * kCell - dropZ;
                    h0[(size_t)y * 512 + x] = -0.004f * expf(-(wx * wx + wz * wz) / (2.0f * sigma * sigma));
                }
            float tEnd = 40.0f * kCell / 0.25f;   // long enough for the ring to reach the rock and come back past the drop
            int frames = (int)(tEnd * 60.0f);
            float energy[2] = {}, leak = 0.0f;
            for (int run = 0; run < 2; ++run)
            {
                R.SetGeom(run == 1, faceX, faceX + 2.0f, dropZ - half, dropZ + half);
                R.Reset(&h0);
                // the wave energy of the whole window (inside the sponge): potential energy sum h^2, averaged over the last 30
                // frames (it trades with the motion of the water within a period). A reflecting rock keeps it; an absorbing one
                // loses the part of the ring that reaches it
                double e = 0.0;
                bool finite = true;
                for (int f = 0; f < frames; ++f)
                {
                    R.Step();
                    if (f < frames - 30) continue;
                    finite = R.Read(h) && finite;
                    for (int y = 0; y < 512; ++y)
                        for (int x = 0; x < 512; ++x)
                        {
                            float wx = (CellOf(x, 0) + 0.5f) * kCell, wz = (CellOf(y, 1) + 0.5f) * kCell;
                            float v = h[(size_t)y * 512 + x];
                            bool inRock = wx > faceX + 0.01f && wx < faceX + 1.99f && fabsf(wz - dropZ) < half - 0.5f;
                            if (run == 1 && inRock) leak = fmaxf(leak, fabsf(v));
                            else if (fabsf(wx - g_centre[0]) < half && fabsf(wz - g_centre[1]) < half) e += (double)v * v;
                        }
                }
                energy[run] = (float)(e / 30.0);
                if (!finite) { printf("walls: NaN\n"); fails++; }
                if (run == 1) dump("wall");
            }
            float ratio = energy[1] / fmaxf(energy[0], 1e-20f);
            bool ok = ratio > 0.85f && ratio < 1.15f && leak < 1e-6f;
            printf("walls: wave energy %.2f s after a drop %.0f cm from a rock vs open water: %.0f %%, |h| inside the rock %.2e -> %s\n",
                tEnd, 12 * kCell * 100.0f, ratio * 100.0f, leak, ok ? "PASS" : "FAIL");
            fails += ok ? 0 : 1;
            R.SetGeom(false);
            g_ctx->UpdateSubresource(R.cbRiver, 0, nullptr, rp, 0, 0);
        }

        // ---- F: a bullet impact at a point that is not on a cell centre: the rings must be round (the same strength in every
        //        direction) and thin (amendment 30; before, the cells under the splash were pushed down: square rings)
        {
            R.SetFlow(0.0f);
            g_ctx->UpdateSubresource(R.contact.t, 0, nullptr, noContact.data(), 512 * 4, 0);
            R.Reset(nullptr);
            float ix = g_centre[0] + 0.313f, iz = g_centre[1] - 0.471f;
            R.SetImpact(true, ix, iz);
            R.Step();
            R.SetImpact(false, 0, 0);
            const int frames = 36;   // 0.6 s
            for (int f = 1; f < frames; ++f) R.Step();
            bool finite = R.Read(h);
            float lo = 1e9f, hi = 0.0f;
            for (int a = 0; a < 16; ++a)
            {
                float ang = a * 6.2831853f / 16.0f;
                float m = 0.0f;
                for (float r = 0.05f; r < 0.6f; r += 0.5f * kCell)
                    m = fmaxf(m, fabsf(HAt(h, ix + r * cosf(ang), iz + r * sinf(ang))));
                lo = fminf(lo, m);
                hi = fmaxf(hi, m);
            }
            float round = hi > 0.0f ? lo / hi : 0.0f;
            bool ok = finite && hi > 0.0005f && hi < 0.02f && round > 0.7f;
            printf("impact: finite %s, ring peak %.4f m, weakest / strongest direction %.2f -> %s\n", finite ? "yes" : "NO", hi, round,
                ok ? "PASS" : "FAIL");
            fails += ok ? 0 : 1;
            dump("impact");
        }

        // ---- G: one shot whose splash spreads over three 1 m buckets and drifts into a fourth the next frame (amendment 37;
        //        human 2026-10-24: "a single shot shows several ripples"): one ring, round about the splash's centre
        {
            R.SetFlow(0.0f);
            g_ctx->UpdateSubresource(R.contact.t, 0, nullptr, noContact.data(), 512 * 4, 0);
            R.Reset(nullptr);
            float bx = floorf(g_centre[0]), bz = floorf(g_centre[1]);
            std::vector<Ripples::Splash> f1 = { { bx + 0.85f, bz + 0.5f, 300 }, { bx + 1.15f, bz + 0.45f, 200 }, { bx + 0.9f, bz + 1.1f, 120 } };
            std::vector<Ripples::Splash> f2 = { { bx + 1.2f, bz + 0.5f, 250 }, { bx + 2.05f, bz + 0.5f, 60 } };
            float cx = 0.0f, cz = 0.0f, cn = 0.0f;
            for (auto& p : f1) { cx += p.x * p.n; cz += p.z * p.n; cn += (float)p.n; }
            cx /= cn;
            cz /= cn;
            R.SetSplash(f1, {});
            R.Step();
            R.SetSplash(f2, f1);
            R.Step();
            R.SetSplash({}, f2);
            R.Step();
            R.SetImpact(false, 0, 0);
            for (int f = 3; f < 36; ++f) R.Step();
            bool finite = R.Read(h);
            float lo = 1e9f, hi = 0.0f;
            for (int a = 0; a < 16; ++a)
            {
                float ang = a * 6.2831853f / 16.0f;
                float m = 0.0f;
                for (float r = 0.05f; r < 0.6f; r += 0.5f * kCell)
                    m = fmaxf(m, fabsf(HAt(h, cx + r * cosf(ang), cz + r * sinf(ang))));
                lo = fminf(lo, m);
                hi = fmaxf(hi, m);
            }
            float round = hi > 0.0f ? lo / hi : 0.0f;
            bool ok = finite && hi > 0.0005f && hi < 0.02f && round > 0.6f;
            printf("splash over 3 buckets: finite %s, ring peak %.4f m, round about the splash centre %.2f -> %s\n", finite ? "yes" : "NO",
                hi, round, ok ? "PASS" : "FAIL");
            fails += ok ? 0 : 1;
            dump("splash");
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
            float sx0 = g_centre[0] - 2.5f, sz0 = g_centre[1] + 1.0f;
            const int nr = (int)ceilf(0.07f / kCell) + 1;
            for (int f = 0; f < frames; ++f)
            {
                float t = f / 60.0f;
                std::vector<uint32_t> contact(512 * 512, 0);
                for (int leg = 0; leg < (walk ? 2 : 1); ++leg)
                {
                    float tw = t < walkT ? t : walkT;
                    float stride = (walk && t < walkT) ? 0.25f * sinf(t * 2.0f * 3.14159f * 1.0f + leg * 3.14159f) : 0.0f;
                    float along = walk ? walkSpeed * tw + stride : 0.0f, sideOff = leg * 0.3f;
                    lx[leg] = (walk ? x0 : sx0) + dirX * along - dirZ * sideOff;
                    lz[leg] = (walk ? z0 : sz0) + dirZ * along + dirX * sideOff;
                    for (int dz = -nr; dz <= nr; ++dz)
                        for (int dx = -nr; dx <= nr; ++dx)
                        {
                            float px = (floorf(lx[leg] / kCell) + dx + 0.5f) * kCell, pz = (floorf(lz[leg] / kCell) + dz + 0.5f) * kCell;
                            float rr = fmaxf(0.07f, 0.5f * kCell);
                            if ((px - lx[leg]) * (px - lx[leg]) + (pz - lz[leg]) * (pz - lz[leg]) > rr * rr) continue;
                            contact[(size_t)((int)floorf(pz / kCell) & 511) * 512 + ((int)floorf(px / kCell) & 511)] = 1u;
                        }
                }
                g_ctx->UpdateSubresource(R.contact.t, 0, nullptr, contact.data(), 512 * 4, 0);
                R.Step();
                bool wanted = (f % 10) == 9 || f == dumps[0] || f == dumps[1] || f == dumps[2];
                if (!wanted) continue;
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
                            printf(" %.1f m %.5f", 0.1f * k, MaxAbsNear(h, px - bx * 0.1f * k, pz - bz * 0.1f * k, 0.04f));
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
                    char tag[64];
                    sprintf_s(tag, "%s_%d", walk ? "walk" : "current", f);
                    dump(tag);
                }
            }
            if (walk)
            {
                // the far grid's 8 cm cells are wider than a leg: its rings beside the path are weaker (the near grid draws them there)
                float sideMin = casc == 0 ? 0.0003f : 0.0001f;
                bool ok = finite && peak < 0.03f && walkPeak > 0.001f && walkPeak < 0.03f && side > sideMin && afterStop > 0.0002f &&
                    after3 < 0.35f * walkPeak;
                printf("walk: finite %s, peak %.4f m (walking %.4f), 0.5 m beside the path %.5f m, 1 s after stopping 0.6 m away %.5f m, "
                    "3 s after stopping %.5f m -> %s\n", finite ? "yes" : "NO", peak, walkPeak, side, afterStop, after3, ok ? "PASS" : "FAIL");
                fails += ok ? 0 : 1;
            }
            else
            {
                bool steady = lastSecHi < 1.3f * lastSecLo;
                bool ok = finite && peak < 0.02f && steady && down > 0.0002f;
                printf("current: finite %s, peak %.4f m, last second %.4f..%.4f m (%s), 1 m downstream %.5f m, 0.4 m upstream %.5f m -> %s\n",
                    finite ? "yes" : "NO", peak, lastSecLo, lastSecHi, steady ? "steady" : "NOT steady", down, up, ok ? "PASS" : "FAIL");
                fails += ok ? 0 : 1;
            }
            printf("legs end at world (%.2f, %.2f)\n", lx[0], lz[0]);
        }
        // ---- D: raindrops (amendment 21): 25 drops / m^2 / s, 4 mm dips, 1 s of rain on still water
        {
            R.SetFlow(0.0f);
            g_ctx->UpdateSubresource(R.contact.t, 0, nullptr, noContact.data(), 512 * 4, 0);
            R.Reset(nullptr);
            float rr[72];
            memcpy(rr, rp, sizeof(rr));
            rr[54] = 25.0f;
            rr[55] = 0.004f;
            int rainFrames = 60;
            if (getenv("RIP_RAIN"))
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
            bool ok = finite && rms > 2e-5f && rms < 3e-3f && peak < 0.02f && moving > (int)(h.size() / 20);
            printf("rain: finite %s, RMS %.5f m, peak %.4f m, cells moving %.1f %% -> %s\n", finite ? "yes" : "NO", rms, peak,
                100.0f * moving / (float)h.size(), ok ? "PASS" : "FAIL");
            fails += ok ? 0 : 1;
            dump("rain");
            g_ctx->UpdateSubresource(R.cbRiver, 0, nullptr, rp, 0, 0);
        }
        // ---- GPU time of one grid's frame (mask, advect, 4 FFT passes x 2, spectrum, finalize), mean of 60 frames
        {
            D3D11_QUERY_DESC qd = { D3D11_QUERY_TIMESTAMP_DISJOINT, 0 };
            ID3D11Query* dj = nullptr;
            g_dev->CreateQuery(&qd, &dj);
            qd.Query = D3D11_QUERY_TIMESTAMP;
            ID3D11Query* t0 = nullptr;
            ID3D11Query* t1 = nullptr;
            g_dev->CreateQuery(&qd, &t0);
            g_dev->CreateQuery(&qd, &t1);
            for (int f = 0; f < 10; ++f) R.Step();
            g_ctx->Begin(dj);
            g_ctx->End(t0);
            for (int f = 0; f < 60; ++f) R.Step();
            g_ctx->End(t1);
            g_ctx->End(dj);
            D3D11_QUERY_DATA_TIMESTAMP_DISJOINT d;
            UINT64 a = 0, b = 0;
            while (g_ctx->GetData(dj, &d, sizeof(d), 0) != S_OK) {}
            while (g_ctx->GetData(t0, &a, sizeof(a), 0) != S_OK) {}
            while (g_ctx->GetData(t1, &b, sizeof(b), 0) != S_OK) {}
            if (!d.Disjoint)
                printf("GPU time: %.3f ms per frame for this grid\n", (double)(b - a) / (double)d.Frequency * 1000.0 / 60.0);
        }
    }
    printf("RESULT: %s\n", fails == 0 ? "PASS" : "FAIL");
    return fails == 0 ? 0 : 1;
}
