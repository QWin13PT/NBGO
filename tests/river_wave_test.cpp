// River v3 wave field (river_wave_cs.hlsl) on the real solver dump of tests\run_river_test.bat: a synthetic 2 x 2 cell body walks
// across the Africa river at 1.5 m/s for 4 s, then stands still; the height field is run for 10 s at 60 Hz.
// Checks: finite and bounded (no blow-up), waves exist while the body moves, they settle after it stops, and the wake is not
// wild next to the body. Writes h at a few frames for tests\river_wave_png.py.
// Build / run: tests\run_wave_test.bat (needs MSVC; run tests\run_river_test.bat first for the dump).
#include <d3d11.h>
#include <d3dcompiler.h>
#include <cmath>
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

static Tex MakeTex(DXGI_FORMAT f, const void* data, UINT rowBytes)
{
    Tex r;
    D3D11_TEXTURE2D_DESC d = {};
    d.Width = d.Height = 256;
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
    ID3D11Buffer* cbScene = Cb(sc.data(), (UINT)sc.size());
    float rp[36] = { 0.5f, 9.81f, 0.08f, 0.0f,  1.6f, 0.004f, 0, 1,  0.30f, 3.0f, 4.0f, 1.0f,  0.8f, 4.0f, 3600.0f, 0,
        1.0f, 0.12f, 0, 0,  0, 1.0f / 60.0f, 1.0f, 1.0f,  1.0f, 2.0f, 1.0f, 1.0f,  0.25f, 0.0f, 1.0f, 3.0f,  0.03f, 0.5f, 1.0f, 0.25f };
    ID3D11Buffer* cbRiver = Cb(rp, sizeof(rp));

    // compile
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

    Tex tGeom = MakeTex(DXGI_FORMAT_R32G32B32A32_FLOAT, geom.data(), 256 * 16);
    Tex tFlow = MakeTex(DXGI_FORMAT_R32G32B32A32_FLOAT, flow.data(), 256 * 16);
    std::vector<uint16_t> waveInit(256 * 256 * 4, 0);
    for (size_t i = 0; i < 256 * 256; ++i) waveInit[i * 4 + 2] = 0xBC00;   // z = -1: nothing observed yet
    Tex wave[2] = { MakeTex(DXGI_FORMAT_R16G16B16A16_FLOAT, waveInit.data(), 256 * 8), MakeTex(DXGI_FORMAT_R16G16B16A16_FLOAT, waveInit.data(), 256 * 8) };
    // wave state starts as "nothing observed" (z = -1): the first frame makes no sources
    std::vector<float> obsInit(256 * 256 * 2);
    for (size_t i = 0; i < 256 * 256; ++i)
    {
        obsInit[i * 2] = -1e9f;
        obsInit[i * 2 + 1] = 0.0f;   // observed this frame, everywhere
    }
    ID3D11Buffer* obsBuf = nullptr;
    ID3D11UnorderedAccessView* obsU = nullptr;
    {
        D3D11_BUFFER_DESC bd = {};
        bd.ByteWidth = 256 * 256 * 8;
        bd.StructureByteStride = 8;
        bd.BindFlags = D3D11_BIND_UNORDERED_ACCESS;
        bd.MiscFlags = D3D11_RESOURCE_MISC_BUFFER_STRUCTURED;
        D3D11_SUBRESOURCE_DATA sd = { obsInit.data(), 0, 0 };
        g_dev->CreateBuffer(&bd, &sd, &obsBuf);
        D3D11_UNORDERED_ACCESS_VIEW_DESC ud = {};
        ud.Format = DXGI_FORMAT_UNKNOWN;
        ud.ViewDimension = D3D11_UAV_DIMENSION_BUFFER;
        ud.Buffer.NumElements = 256 * 256;
        g_dev->CreateUnorderedAccessView(obsBuf, &ud, &obsU);
    }

    // synthetic body: 2 x 2 cells, walks along +x at row 150 from texel 236 (in the water) at 3 cells/s (1.5 m/s) for 4 s
    const int cy = 150;
    const int frames = 600;
    int cur = 0;
    float maxAbs = 0.0f, maxAbsMoving = 0.0f, maxAbsEnd = 0.0f;
    bool finite = true;
    std::vector<uint16_t> half(256 * 256 * 4);
    ID3D11Texture2D* stage = nullptr;
    {
        D3D11_TEXTURE2D_DESC sd = {};
        sd.Width = sd.Height = 256;
        sd.MipLevels = sd.ArraySize = 1;
        sd.Format = DXGI_FORMAT_R16G16B16A16_FLOAT;
        sd.SampleDesc.Count = 1;
        sd.Usage = D3D11_USAGE_STAGING;
        sd.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        g_dev->CreateTexture2D(&sd, nullptr, &stage);
    }
    auto half2float = [](uint16_t h) {
        uint32_t s = (h >> 15) & 1, e = (h >> 10) & 31, m = h & 1023;
        float v = e == 0 ? ldexpf((float)m, -24) : (e == 31 ? INFINITY : ldexpf((float)(m | 1024), (int)e - 25));
        return s ? -v : v;
    };
    const int dumpAt[3] = { 120, 240, 599 };
    for (int f = 0; f < frames; ++f)
    {
        std::vector<float> g2 = geom;
        float t = f / 60.0f;
        if (t < 4.0f)
        {
            int bx = 236 + (int)floorf(t * 3.0f);
            for (int dy = 0; dy < 2; ++dy)
                for (int dx = 0; dx < 2; ++dx)
                {
                    float* p = &g2[((size_t)(cy + dy) * 256 + (bx + dx)) * 4];
                    p[0] = 0.0f;
                    p[1] = 3.0f;   // KIND_OBSTACLE
                }
        }
        else
        {
            int bx = 236 + (int)floorf(4.0f * 3.0f);   // stands still where it stopped
            for (int dy = 0; dy < 2; ++dy)
                for (int dx = 0; dx < 2; ++dx)
                {
                    float* p = &g2[((size_t)(cy + dy) * 256 + (bx + dx)) * 4];
                    p[0] = 0.0f;
                    p[1] = 3.0f;
                }
        }
        g_ctx->UpdateSubresource(tGeom.t, 0, nullptr, g2.data(), 256 * 16, 0);
        ID3D11ShaderResourceView* srvs[2] = { tFlow.s, wave[cur].s };
        g_ctx->CSSetShader(cs, nullptr, 0);
        g_ctx->CSSetConstantBuffers(2, 1, &cbScene);
        g_ctx->CSSetConstantBuffers(8, 1, &cbRiver);
        g_ctx->CSSetShaderResources(2, 1, &tGeom.s);
        g_ctx->CSSetShaderResources(6, 2, srvs);
        ID3D11UnorderedAccessView* uavs[2] = { wave[1 - cur].u, obsU };
        g_ctx->CSSetUnorderedAccessViews(0, 2, uavs, nullptr);
        g_ctx->Dispatch(32, 32, 1);
        ID3D11ShaderResourceView* nulls[8] = {};
        ID3D11UnorderedAccessView* nu[2] = {};
        g_ctx->CSSetShaderResources(0, 8, nulls);
        g_ctx->CSSetUnorderedAccessViews(0, 2, nu, nullptr);
        cur = 1 - cur;
        bool wanted = (f % 30) == 29 || f == dumpAt[0] || f == dumpAt[1] || f == dumpAt[2];
        if (wanted)
        {
            g_ctx->CopyResource(stage, wave[cur].t);
            D3D11_MAPPED_SUBRESOURCE m;
            g_ctx->Map(stage, 0, D3D11_MAP_READ, 0, &m);
            float mx = 0.0f;
            std::vector<float> hf(256 * 256);
            for (int y = 0; y < 256; ++y)
            {
                const uint16_t* row = (const uint16_t*)((const char*)m.pData + (size_t)y * m.RowPitch);
                for (int x = 0; x < 256; ++x)
                {
                    float h = half2float(row[x * 4]);
                    hf[y * 256 + x] = h;
                    if (!std::isfinite(h)) finite = false;
                    mx = fmaxf(mx, fabsf(h));
                }
            }
            g_ctx->Unmap(stage, 0);
            maxAbs = fmaxf(maxAbs, mx);
            if (t < 4.0f) maxAbsMoving = fmaxf(maxAbsMoving, mx);
            if (f >= 540) maxAbsEnd = fmaxf(maxAbsEnd, mx);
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
    }
    printf("finite: %s; max |h| overall %.4f m (body moving: %.4f, after 9 s: %.4f)\n", finite ? "yes" : "NO", maxAbs, maxAbsMoving, maxAbsEnd);
    bool ok = finite && maxAbs < 0.25f && maxAbsMoving > 0.003f && maxAbsEnd < 0.6f * maxAbsMoving;   // see the header for what is checked
    printf("RESULT: %s\n", ok ? "PASS" : "FAIL");
    return ok ? 0 : 1;
}
