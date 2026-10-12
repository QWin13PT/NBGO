// River v3 wave field (river_wave_cs.hlsl, fine 0.25 m grid) on the real solver dump of tests\run_river_test.bat: a synthetic wader
// (two legs, 25 x 50 cm of waterline contact each, striding) walks across the Africa river at 1.5 m/s for 5 s, then stands still;
// the field is run for 10 s at 60 Hz.
// Checks (human 2026-10-08: "the deformation is leaving a trail instead of following the player", "it is like a square"):
//   - finite and bounded (no blow-up), waves exist while the wader moves (visible: >= 1 cm),
//   - no trail: at the end of the walk the disturbance behind the wader (|h| > 4 mm) reaches at most 3 m back,
//   - it settles: 1.5 s after the wader stops it is below 25 % of the peak, 3 s after it is below 4 %,
//   - the footprint follows the legs: the disturbance spans a width (across the walk) of at most 2 m.
// Writes h at a few frames for the PNG of tests\river_wave_png.py.
// Build / run: tests\run_wave_test.bat (needs MSVC; run tests\run_river_test.bat first for the dump).
#include <d3d11.h>
#include <d3dcompiler.h>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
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

static std::vector<char> ReadBin(const std::string& path)
{
    std::ifstream f(path, std::ios::binary);
    return std::vector<char>((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
}

static ID3D11Buffer* Cb(const void* p, UINT bytes)
{
    D3D11_BUFFER_DESC d = {};
    d.ByteWidth = (bytes + 15) & ~15u;
    d.Usage = D3D11_USAGE_DEFAULT;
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

static float Half2Float(uint16_t h)
{
    uint32_t s = (h >> 15) & 1, e = (h >> 10) & 31, m = h & 1023;
    float v = e == 0 ? ldexpf((float)m, -24) : (e == 31 ? INFINITY : ldexpf((float)(m | 1024), (int)e - 25));
    return s ? -v : v;
}

int main(int argc, char** argv)
{
    const char* dump = argc > 1 ? argv[1] : nullptr;
    const char* sceneCb = argc > 2 ? argv[2] : nullptr;
    const char* outDir = argc > 3 ? argv[3] : ".";
    if (!dump || !sceneCb)
    {
        printf("usage: river_wave_test <dump dir> <river VS cb2 .bin> <out dir>\n");
        return 2;
    }
    D3D_FEATURE_LEVEL fl;
    if (FAILED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION, &g_dev, &fl, &g_ctx)))
    {
        printf("no device\n");
        return 1;
    }
    std::vector<float> geom(256 * 256 * 4), flow(256 * 256 * 4);
    {
        std::vector<char> a = ReadBin(std::string(dump) + "\\geom.f32"), b = ReadBin(std::string(dump) + "\\flow.f32");
        if (a.size() < geom.size() * 4 || b.size() < flow.size() * 4)
        {
            printf("dump missing\n");
            return 1;
        }
        memcpy(geom.data(), a.data(), geom.size() * 4);
        memcpy(flow.data(), b.data(), flow.size() * 4);
    }
    std::vector<char> sc = ReadBin(sceneCb);
    float eye[3] = {};
    memcpy(eye, sc.data() + 80 * 4, sizeof(eye));   // cVSScene m_eyepos (float4 index 20)
    ID3D11Buffer* cbScene = Cb(sc.data(), (UINT)sc.size());
    // r8: wave source 0.25 m/s, damping 1.2 /s, drift 0.3 x flow, relaxation 0.8 /s (the plugin defaults)
    float rp[52] = { 0.5f, 9.81f, 0.08f, 0.0f,  1.6f, 0.004f, 0, 1,  0.30f, 3.0f, 4.0f, 1.0f,  0.8f, 4.0f, 3600.0f, 0,
        1.0f, 0.12f, 0, 0,  0, 1.0f / 60.0f, 1.0f, 1.0f,  1.0f, 1.2f, 1.0f, 1.0f,  0.0f, 0.0f, 1.0f, 3.0f,  0.25f, 1.2f, 0.3f, 0.8f,  1.0f, 0.35f, 0.8f, 0.8f,  1.0f, 1.0f, 0.0f, 0.0f,  0.0f, 0.4f, 0.5f, 0.006f,  1.0f, 0.0f, 0.0f, 0.0f };   // r12.x: waterfall plunge
    ID3D11Buffer* cbRiver = Cb(rp, sizeof(rp));

    Inc inc;
    ID3DBlob* blob = nullptr;
    ID3DBlob* err = nullptr;
    if (FAILED(D3DCompileFromFile(L"src\\shaders\\custom\\river_wave_cs.hlsl", nullptr, &inc, "main", "cs_5_0", D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &blob, &err)))
    {
        printf("compile failed: %s\n", err ? (const char*)err->GetBufferPointer() : "?");
        return 1;
    }
    ID3D11ComputeShader* cs = nullptr;
    g_dev->CreateComputeShader(blob->GetBufferPointer(), blob->GetBufferSize(), nullptr, &cs);

    Tex tGeom = MakeTex(256, DXGI_FORMAT_R32G32B32A32_FLOAT, geom.data(), 256 * 16);
    // WAVE_STEP=<rows>,<height m> (waterfall plunge test, ADR-0037 amendment 13): the riverbed of the dump with every texel row more
    // than <rows> rows (0.5 m) on the -z side of the camera texel raised by <height>, bound at t1; no wader; the river time advances
    // so the plunge kicks evolve. Checks: finite, bounded, the water churns at the weir's foot and stays calm far from it.
    int stepRows = 0;
    float stepH = 0.0f;
    const bool stepMode = getenv("WAVE_STEP") != nullptr;
    std::vector<float> bed(256 * 256, 0.0f);
    if (stepMode)
    {
        sscanf_s(getenv("WAVE_STEP"), "%d,%f", &stepRows, &stepH);
        std::vector<char> bb = ReadBin(std::string(dump) + "\\bed.f32");
        if (bb.size() >= bed.size() * 4) memcpy(bed.data(), bb.data(), bed.size() * 4);
        for (int y = 0; y < 256; ++y)
        {
            int dz = ((y - 153 + 128) & 255) - 128;
            if (dz < stepRows)
                for (int x = 0; x < 256; ++x) bed[(size_t)y * 256 + x] += stepH;
        }
        printf("WAVE_STEP: bed raised by %.1f m for rows < %d from the camera texel row\n", stepH, stepRows);
    }
    Tex tBed = MakeTex(256, DXGI_FORMAT_R32_FLOAT, bed.data(), 256 * 4);
    Tex tFlow = MakeTex(256, DXGI_FORMAT_R32G32B32A32_FLOAT, flow.data(), 256 * 16);
    Tex wave[2] = { MakeTex(512, DXGI_FORMAT_R16G16B16A16_FLOAT, nullptr, 0), MakeTex(512, DXGI_FORMAT_R16G16B16A16_FLOAT, nullptr, 0) };
    Tex tContact = MakeTex(512, DXGI_FORMAT_R32_UINT, nullptr, 0);

    // world fine cell (0.25 m) <-> texel: texel = cell & 511. The wader walks in +x along a row of the river.
    const int camCellX = (int)floorf(eye[0] / 0.5f), camCellZ = (int)floorf(eye[2] / 0.5f);
    const int loX = camCellX - 128, loZ = camCellZ - 128;
    auto cellOfTexel = [&](int t, int lo, int n) { return lo + (((t - lo) % n) + n) % n; };
    const int startCell = cellOfTexel(236, loX, 256), rowCell = cellOfTexel(150, loZ, 256);   // coarse cells (0.5 m)
    float x0 = (startCell + 0.5f) * 0.5f, z0 = (rowCell + 0.5f) * 0.5f;                       // metres
    float dirX = 1.0f, dirZ = 0.0f;                                                            // walking direction
    if (argc > 7)
    {
        x0 = (float)atof(argv[4]);
        z0 = (float)atof(argv[5]);
        dirX = (float)atof(argv[6]);
        dirZ = (float)atof(argv[7]);
    }
    printf("wader starts at world (%.2f, %.2f), walks along (%.2f, %.2f)\n", x0, z0, dirX, dirZ);

    const int frames = 600;
    int cur = 0;
    bool finite = true;
    float peak = 0.0f, peakMoving = 0.0f;
    float trail = 0.0f, width = 0.0f, after15 = 0.0f, after30 = 0.0f;
    ID3D11Texture2D* stage = nullptr;
    {
        D3D11_TEXTURE2D_DESC sd = {};
        sd.Width = sd.Height = 512;
        sd.MipLevels = sd.ArraySize = 1;
        sd.Format = DXGI_FORMAT_R16G16B16A16_FLOAT;
        sd.SampleDesc.Count = 1;
        sd.Usage = D3D11_USAGE_STAGING;
        sd.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        g_dev->CreateTexture2D(&sd, nullptr, &stage);
    }
    const float walkT = 5.0f;
    const int dumpAt[3] = { 120, 299, 599 };
    std::vector<float> hf(512 * 512);
    std::vector<double> footSum(frames, 0.0), farSum(frames, 0.0);
    float stepPeak = 0.0f;
    for (int f = 0; f < frames; ++f)
    {
        float t = f / 60.0f;
        if (stepMode)
        {
            rp[19] = t;   // r4.w: river time (the plunge kicks evolve with it)
            g_ctx->UpdateSubresource(cbRiver, 0, nullptr, rp, 0, 0);
        }
        float walkT2 = t < walkT ? t : walkT;
        float walked = 1.5f * walkT2;    // metres along the walking direction
        std::vector<uint32_t> contact(512 * 512, 0);
        for (int leg = 0; leg < 2; ++leg)
        {
            float stride = t < walkT ? 0.3f * sinf(t * 2.0f * 3.14159f * 0.9f + leg * 3.14159f) : 0.0f;
            float along = walked + stride, side = leg ? 0.45f : 0.0f;
            float lx = x0 + dirX * along - dirZ * side, lz = z0 + dirZ * along + dirX * side;
            for (int k = 0; k < 2; ++k)   // 25 x 50 cm of contact along the walking direction
            {
                int fx = (int)floorf((lx + dirX * 0.25f * k) / 0.25f), fz = (int)floorf((lz + dirZ * 0.25f * k) / 0.25f);
                contact[(size_t)(fz & 511) * 512 + (fx & 511)] = 1u;
            }
        }
        if (stepMode)
        {
            std::fill(contact.begin(), contact.end(), 0u);   // no wader: only the weir
        }
        g_ctx->UpdateSubresource(tContact.t, 0, nullptr, contact.data(), 512 * 4, 0);
        ID3D11ShaderResourceView* srvs[8] = { nullptr, stepMode ? tBed.s : nullptr, tGeom.s, nullptr, nullptr, nullptr, tFlow.s, wave[cur].s };
        g_ctx->CSSetShader(cs, nullptr, 0);
        g_ctx->CSSetConstantBuffers(2, 1, &cbScene);
        g_ctx->CSSetConstantBuffers(8, 1, &cbRiver);
        g_ctx->CSSetShaderResources(0, 8, srvs);
        g_ctx->CSSetShaderResources(8, 1, &tContact.s);
        g_ctx->CSSetUnorderedAccessViews(0, 1, &wave[1 - cur].u, nullptr);
        g_ctx->Dispatch(64, 64, 1);
        ID3D11ShaderResourceView* nulls[9] = {};
        ID3D11UnorderedAccessView* nu[1] = {};
        g_ctx->CSSetShaderResources(0, 9, nulls);
        g_ctx->CSSetUnorderedAccessViews(0, 1, nu, nullptr);
        cur = 1 - cur;
        bool wanted = (f % 15) == 14 || f == dumpAt[0] || f == dumpAt[1] || f == dumpAt[2];
        if (!wanted)
        {
            continue;
        }
        g_ctx->CopyResource(stage, wave[cur].t);
        D3D11_MAPPED_SUBRESOURCE m;
        g_ctx->Map(stage, 0, D3D11_MAP_READ, 0, &m);
        float mx = 0.0f;
        for (int y = 0; y < 512; ++y)
        {
            const uint16_t* row = (const uint16_t*)((const char*)m.pData + (size_t)y * m.RowPitch);
            for (int x = 0; x < 512; ++x)
            {
                float h = Half2Float(row[x * 4]);
                hf[y * 512 + x] = h;
                if (!std::isfinite(h)) finite = false;
                mx = fmaxf(mx, fabsf(h));
            }
        }
        g_ctx->Unmap(stage, 0);
        if (stepMode)
        {
            // mean |h| at the weir's foot (coarse rows stepRows .. stepRows + 2 from the camera) vs far from it (>= 8 m either side)
            const int camFineRow = (camCellZ * 2) & 511;
            double fs = 0.0, fa = 0.0;
            int fn = 0, an = 0;
            for (int y = 0; y < 512; ++y)
            {
                int dzF = ((y - camFineRow + 256) & 511) - 256;
                int dz = (int)floorf(dzF * 0.5f);
                bool foot = dz >= stepRows && dz < stepRows + 3;
                bool away = dz >= stepRows + 16 || dz < stepRows - 16;
                if (!foot && !away) continue;
                for (int x = 0; x < 512; ++x)
                {
                    float a = fabsf(hf[y * 512 + x]);
                    if (foot) { fs += a; ++fn; }
                    else { fa += a; ++an; }
                }
            }
            footSum[f] = fn ? fs / fn : 0.0;
            farSum[f] = an ? fa / an : 0.0;
            stepPeak = fmaxf(stepPeak, mx);
        }
        peak = fmaxf(peak, mx);
        if (t < walkT) peakMoving = fmaxf(peakMoving, mx);
        // extents at the end of the walk (frame 299 = 5.0 s): how far behind the wader and how wide across the walk |h| > 4 mm
        if (f == 299)
        {
            int cx = (int)floorf((x0 + dirX * 1.5f * walkT) / 0.25f), cz = (int)floorf((z0 + dirZ * 1.5f * walkT) / 0.25f);
            for (int y = 0; y < 512; ++y)
                for (int x = 0; x < 512; ++x)
                {
                    if (fabsf(hf[y * 512 + x]) < 0.004f) continue;
                    int dxc = (((x - cx) % 512) + 512 + 256) % 512 - 256, dzc = (((y - cz) % 512) + 512 + 256) % 512 - 256;
                    float along = dxc * 0.25f * dirX + dzc * 0.25f * dirZ, across = -dxc * 0.25f * dirZ + dzc * 0.25f * dirX;
                    if (along < 0.0f) trail = fmaxf(trail, -along);
                    width = fmaxf(width, fabsf(across));
                }
        }
        if (t >= walkT + 1.45f && t < walkT + 1.7f) after15 = fmaxf(after15, mx);
        if (t >= walkT + 2.95f && t < walkT + 3.2f) after30 = fmaxf(after30, mx);
        if (f == dumpAt[0] || f == dumpAt[1] || f == dumpAt[2])
        {
            char name[512];
            sprintf_s(name, "%s\\wave_%d.f32", outDir, f);
            FILE* fp = nullptr;
            fopen_s(&fp, name, "wb");
            fwrite(hf.data(), 4, hf.size(), fp);
            fclose(fp);
        }
        if ((f % 60) == 59) printf("t = %.1f s: max |h| = %.4f m\n", (f + 1) / 60.0f, mx);
    }
    if (stepMode)
    {
        double foot = 0.0, farv = 0.0;
        int n = 0;
        for (int f = frames - 120; f < frames; ++f)
            if (footSum[f] > 0.0 || farSum[f] > 0.0) { foot += footSum[f]; farv += farSum[f]; ++n; }
        foot /= n > 0 ? n : 1;
        farv /= n > 0 ? n : 1;
        printf("weir: finite %s, peak %.4f m; last 2 s: mean |h| at the foot %.4f m, far from it %.5f m\n", finite ? "yes" : "NO", stepPeak, foot, farv);
        bool okStep = finite && stepPeak < 0.2f && foot > 0.003 && foot > 5.0 * farv;
        printf("RESULT: %s\n", okStep ? "PASS" : "FAIL");
        return okStep ? 0 : 1;
    }
    printf("finite: %s; peak %.4f m (walking %.4f); at the end of the walk: trail behind %.2f m, width %.2f m; after stopping: 1.5 s %.4f, 3 s %.4f\n",
        finite ? "yes" : "NO", peak, peakMoving, trail, width, after15, after30);
    bool ok = finite && peak < 0.2f && peakMoving >= 0.01f && trail <= 3.0f && width <= 2.0f && after15 < 0.25f * peakMoving && after30 < 0.04f * peakMoving;
    printf("RESULT: %s\n", ok ? "PASS" : "FAIL");
    return ok ? 0 : 1;
}
