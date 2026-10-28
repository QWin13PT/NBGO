// ADR-0066 S0 (offline): screen-space GI v2 candidates on a plugin snapshot's inputs. Runs tests/emu/ssgi_v2_cs.hlsl at half
// resolution for <passes> passes (each reads the last: more bounces), writes the last pass, float32 RGBA (rgb B, a T).
// Inputs prepared by tools/ssgi_v2_s0.py in <dir>: s0_<W>x<H>_{depth (1 float), nrm, dif, alb, fox, ours (RGBA float32)}.f32,
// s0_scene.f32 (cPSScene, 30 float4), s0_params.f32 (3 float4, the shader's b12).
//
// Usage: ssgi_v2_emu.exe <dir> <W> <H> <passes> <mode 0 bitmask | 1 rays> <out .f32>
// Built by tests\emu\run_ssgi_v2_emu.bat.

#define _CRT_SECURE_NO_WARNINGS
#define NOMINMAX
#include <d3d11.h>
#include <d3dcompiler.h>
#include <dxgi.h>
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

#pragma comment(lib, "d3d11.lib")
#pragma comment(lib, "d3dcompiler.lib")
#pragma comment(lib, "dxgi.lib")

static std::vector<float> readFloats(const std::string& p, size_t n)
{
    std::vector<float> d(n, 0.0f);
    FILE* f = fopen(p.c_str(), "rb");
    if (!f)
    {
        printf("missing %s\n", p.c_str());
        exit(1);
    }
    size_t got = fread(d.data(), sizeof(float), n, f);
    fclose(f);
    if (got != n)
    {
        printf("short read %s (%zu of %zu)\n", p.c_str(), got, n);
        exit(1);
    }
    return d;
}

static ID3D11ShaderResourceView* texture(ID3D11Device* dev, int w, int h, DXGI_FORMAT fmt, const void* data, UINT pitch)
{
    D3D11_TEXTURE2D_DESC td = {};
    td.Width = w;
    td.Height = h;
    td.MipLevels = 1;
    td.ArraySize = 1;
    td.Format = fmt;
    td.SampleDesc.Count = 1;
    td.Usage = D3D11_USAGE_IMMUTABLE;
    td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    D3D11_SUBRESOURCE_DATA sd = { data, pitch, 0 };
    ID3D11Texture2D* t = nullptr;
    dev->CreateTexture2D(&td, &sd, &t);
    ID3D11ShaderResourceView* v = nullptr;
    dev->CreateShaderResourceView(t, nullptr, &v);
    t->Release();
    return v;
}

static ID3D11Buffer* constants(ID3D11Device* dev, const std::vector<float>& v)
{
    D3D11_BUFFER_DESC bd = {};
    bd.ByteWidth = (UINT)(((v.size() * 4) + 15) & ~size_t(15));
    bd.Usage = D3D11_USAGE_DEFAULT;
    bd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    std::vector<float> padded(bd.ByteWidth / 4, 0.0f);
    std::copy(v.begin(), v.end(), padded.begin());
    D3D11_SUBRESOURCE_DATA sd = { padded.data(), 0, 0 };
    ID3D11Buffer* b = nullptr;
    dev->CreateBuffer(&bd, &sd, &b);
    return b;
}

int main(int argc, char** argv)
{
    if (argc < 7)
    {
        printf("usage: ssgi_v2_emu.exe <dir> <W> <H> <passes> <mode> <out .f32>\n");
        return 1;
    }
    const std::string dir = argv[1];
    const int W = atoi(argv[2]), H = atoi(argv[3]), passes = atoi(argv[4]), mode = atoi(argv[5]);
    const int w = (W + 1) / 2, h = (H + 1) / 2;
    const std::string tag = dir + "\\s0_" + std::to_string(W) + "x" + std::to_string(H) + "_";

    // the adapter with the most dedicated video memory (the laptop's discrete GPU)
    ID3D11Device* dev = nullptr;
    ID3D11DeviceContext* ctx = nullptr;
    IDXGIAdapter1* best = nullptr;
    {
        IDXGIFactory1* fac = nullptr;
        SIZE_T bestMem = 0;
        if (SUCCEEDED(CreateDXGIFactory1(__uuidof(IDXGIFactory1), (void**)&fac)))
        {
            IDXGIAdapter1* ad = nullptr;
            for (UINT i = 0; fac->EnumAdapters1(i, &ad) != DXGI_ERROR_NOT_FOUND; ++i)
            {
                DXGI_ADAPTER_DESC1 d1 = {};
                ad->GetDesc1(&d1);
                if (!(d1.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) && d1.DedicatedVideoMemory > bestMem)
                {
                    if (best)
                        best->Release();
                    best = ad;
                    bestMem = d1.DedicatedVideoMemory;
                }
                else
                    ad->Release();
            }
            fac->Release();
        }
    }
    D3D_FEATURE_LEVEL fl = D3D_FEATURE_LEVEL_11_0;
    if (FAILED(D3D11CreateDevice(best, best ? D3D_DRIVER_TYPE_UNKNOWN : D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, &fl, 1,
                                 D3D11_SDK_VERSION, &dev, nullptr, &ctx)))
    {
        printf("no D3D11 device\n");
        return 1;
    }

    const char* modeStr = mode == 0 ? "0" : "1";
    D3D_SHADER_MACRO macros[2] = { { "SSGI_MODE", modeStr }, { nullptr, nullptr } };
    ID3DBlob* blob = nullptr;
    ID3DBlob* err = nullptr;
    if (FAILED(D3DCompileFromFile(L"tests\\emu\\ssgi_v2_cs.hlsl", macros, D3D_COMPILE_STANDARD_FILE_INCLUDE, "main", "cs_5_0",
                                  D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &blob, &err)))
    {
        printf("compile failed\n%s\n", err ? (const char*)err->GetBufferPointer() : "");
        return 1;
    }
    ID3D11ComputeShader* cs = nullptr;
    dev->CreateComputeShader(blob->GetBufferPointer(), blob->GetBufferSize(), nullptr, &cs);
    blob->Release();

    std::vector<float> depth = readFloats(tag + "depth.f32", (size_t)W * H);
    const char* names[5] = { "nrm", "dif", "alb", "fox", "ours" };
    std::vector<float> rgba[5];
    for (int i = 0; i < 5; ++i)
    {
        rgba[i] = readFloats(tag + names[i] + ".f32", (size_t)W * H * 4);
    }
    ID3D11ShaderResourceView* in[6] = { texture(dev, W, H, DXGI_FORMAT_R32_FLOAT, depth.data(), W * 4) };
    for (int i = 0; i < 5; ++i)
    {
        in[1 + i] = texture(dev, W, H, DXGI_FORMAT_R32G32B32A32_FLOAT, rgba[i].data(), W * 16);
    }
    ID3D11Buffer* sceneCb = constants(dev, readFloats(dir + "\\s0_scene.f32", 30 * 4));
    std::vector<float> params = readFloats(dir + "\\s0_params.f32", 3 * 4);
    ID3D11Buffer* paramsCb = constants(dev, params);
    ID3D11Buffer* sizeCb = constants(dev, { (float)w, (float)h, (float)W, (float)H });

    ID3D11Texture2D* tex[2];
    ID3D11ShaderResourceView* srv[2];
    ID3D11UnorderedAccessView* uav[2];
    for (int i = 0; i < 2; ++i)
    {
        D3D11_TEXTURE2D_DESC td = {};
        td.Width = w;
        td.Height = h;
        td.MipLevels = 1;
        td.ArraySize = 1;
        td.Format = DXGI_FORMAT_R32G32B32A32_FLOAT;
        td.SampleDesc.Count = 1;
        td.Usage = D3D11_USAGE_DEFAULT;
        td.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS;
        dev->CreateTexture2D(&td, nullptr, &tex[i]);
        dev->CreateShaderResourceView(tex[i], nullptr, &srv[i]);
        dev->CreateUnorderedAccessView(tex[i], nullptr, &uav[i]);
        const float clear[4] = { 0, 0, 0, 1 };
        ctx->ClearUnorderedAccessViewFloat(uav[i], clear);
    }
    D3D11_QUERY_DESC qd = { D3D11_QUERY_TIMESTAMP_DISJOINT, 0 };
    ID3D11Query* disjoint = nullptr;
    ID3D11Query* t0 = nullptr;
    ID3D11Query* t1 = nullptr;
    dev->CreateQuery(&qd, &disjoint);
    qd.Query = D3D11_QUERY_TIMESTAMP;
    dev->CreateQuery(&qd, &t0);
    dev->CreateQuery(&qd, &t1);

    ID3D11ShaderResourceView* nullSrv[7] = {};
    ID3D11UnorderedAccessView* nullUav = nullptr;
    const UINT gx = (w + 7) / 8, gy = (h + 7) / 8;
    int cur = 0;
    for (int p = 0; p < passes; ++p)
    {
        params[10] = (float)p;   // g_p2.z: pass index (> 0: t5 holds the last pass)
        ctx->UpdateSubresource(paramsCb, 0, nullptr, params.data(), 0, 0);
        const bool last = p == passes - 1;
        if (last)
        {
            ctx->Begin(disjoint);
            ctx->End(t0);
        }
        ID3D11Buffer* cb2 = sceneCb;
        ID3D11Buffer* cb12 = paramsCb;
        ID3D11Buffer* cb13 = sizeCb;
        ctx->CSSetConstantBuffers(2, 1, &cb2);
        ctx->CSSetConstantBuffers(12, 1, &cb12);
        ctx->CSSetConstantBuffers(13, 1, &cb13);
        ID3D11ShaderResourceView* s[7] = { in[0], in[1], in[2], in[3], in[4], srv[1 - cur], in[5] };
        ctx->CSSetShader(cs, nullptr, 0);
        ctx->CSSetShaderResources(0, 7, s);
        ctx->CSSetUnorderedAccessViews(0, 1, &uav[cur], nullptr);
        ctx->Dispatch(gx, gy, 1);
        ctx->CSSetUnorderedAccessViews(0, 1, &nullUav, nullptr);
        ctx->CSSetShaderResources(0, 7, nullSrv);
        if (last)
        {
            ctx->End(t1);
            ctx->End(disjoint);
        }
        cur = 1 - cur;
    }
    const int done = 1 - cur;
    D3D11_TEXTURE2D_DESC sd = {};
    tex[done]->GetDesc(&sd);
    sd.Usage = D3D11_USAGE_STAGING;
    sd.BindFlags = 0;
    sd.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    ID3D11Texture2D* st = nullptr;
    dev->CreateTexture2D(&sd, nullptr, &st);
    ctx->CopyResource(st, tex[done]);
    D3D11_MAPPED_SUBRESOURCE m = {};
    ctx->Map(st, 0, D3D11_MAP_READ, 0, &m);
    std::vector<float> out((size_t)w * h * 4);
    for (int y = 0; y < h; ++y)
    {
        memcpy(&out[(size_t)y * w * 4], (const char*)m.pData + (size_t)y * m.RowPitch, (size_t)w * 16);
    }
    ctx->Unmap(st, 0);
    FILE* f = fopen(argv[6], "wb");
    fwrite(out.data(), sizeof(float), out.size(), f);
    fclose(f);
    D3D11_QUERY_DATA_TIMESTAMP_DISJOINT dj = {};
    UINT64 a = 0, c = 0;
    while (ctx->GetData(disjoint, &dj, sizeof(dj), 0) != S_OK) {}
    ctx->GetData(t0, &a, sizeof(a), 0);
    ctx->GetData(t1, &c, sizeof(c), 0);
    const double ms = dj.Disjoint ? -1.0 : (double)(c - a) * 1000.0 / (double)dj.Frequency;
    printf("ssgi_v2_emu %dx%d -> %dx%d, mode %d, %d passes, last pass %.3f ms\n", W, H, w, h, mode, passes, ms);
    return 0;
}
