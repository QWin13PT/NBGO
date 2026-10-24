// Terrain sun visibility check (ADR-0056 T1, 2026-10-22): runs the plugin's own shadow-top pass (sunvis_terrain_cs.hlsl
// SV_PASS_S, as mgsvcs_sunvis.h dispatches it: three levels, an eighth of a level per dispatch) on given heights and writes the
// tops for tools/sunvis_check.py, which compares the lookup (sun_light_ps.hlsl TerrainSunVis, ported) with a brute-force march.
// Usage: sunvis_emu.exe <heights.bin> <out folder> <lx> <ly> <lz> [repeat] [parts per level, default 8]
//   heights.bin: float32 [3][512][512] heights per level (-1e6 = none) followed by float32 [3][3] (origin x, origin z, cell)
//   out: tops.bin float32 [3][512][512][2] (top, width), timing on stdout

#define _CRT_SECURE_NO_WARNINGS
#define NOMINMAX
#include <d3d11.h>
#include <d3dcompiler.h>
#include <dxgi1_6.h>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#pragma comment(lib, "d3d11.lib")
#pragma comment(lib, "d3dcompiler.lib")
#pragma comment(lib, "dxgi.lib")

static const unsigned N = 512;

int main(int argc, char** argv)
{
    if (argc < 6)
    {
        printf("usage: sunvis_emu.exe <heights.bin> <out folder> <lx> <ly> <lz> [repeat]\n");
        return 1;
    }
    std::vector<float> in((size_t)3 * N * N + 9);
    FILE* f = fopen(argv[1], "rb");
    if (!f || fread(in.data(), 4, in.size(), f) != in.size())
    {
        printf("bad heights file\n");
        return 1;
    }
    fclose(f);
    std::string out = argv[2];
    float L[3] = { (float)atof(argv[3]), (float)atof(argv[4]), (float)atof(argv[5]) };
    const float ll = sqrtf(L[0] * L[0] + L[1] * L[1] + L[2] * L[2]);
    for (float& v : L)
    {
        v /= ll;
    }
    const int repeat = argc > 6 ? atoi(argv[6]) : 1;
    const int parts = argc > 7 ? std::max(1, atoi(argv[7])) : 8;
    const unsigned rows = N / (unsigned)parts;
    const float* lv = &in[(size_t)3 * N * N];

    IDXGIFactory6* fac = nullptr;
    IDXGIAdapter1* ad = nullptr;
    CreateDXGIFactory1(IID_PPV_ARGS(&fac));
    fac->EnumAdapterByGpuPreference(0, DXGI_GPU_PREFERENCE_HIGH_PERFORMANCE, IID_PPV_ARGS(&ad));
    ID3D11Device* dev = nullptr;
    ID3D11DeviceContext* ctx = nullptr;
    D3D_FEATURE_LEVEL fl = D3D_FEATURE_LEVEL_11_0;
    if (FAILED(D3D11CreateDevice(ad, D3D_DRIVER_TYPE_UNKNOWN, nullptr, 0, &fl, 1, D3D11_SDK_VERSION, &dev, nullptr, &ctx)))
    {
        printf("no device\n");
        return 1;
    }
    // the plugin's shader, compiled as the plugin does (cs_5_0, O3, SV_PASS_S)
    ID3DBlob* blob = nullptr;
    ID3DBlob* err = nullptr;
    D3D_SHADER_MACRO ms[2] = { { "SV_PASS_S", "1" }, { nullptr, nullptr } };
    if (FAILED(D3DCompileFromFile(L"src\\shaders\\custom\\sunvis_terrain_cs.hlsl", ms, D3D_COMPILE_STANDARD_FILE_INCLUDE, "main",
            "cs_5_0", D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &blob, &err)))
    {
        printf("compile failed: %s\n", err ? (const char*)err->GetBufferPointer() : "?");
        return 1;
    }
    ID3D11ComputeShader* cs = nullptr;
    dev->CreateComputeShader(blob->GetBufferPointer(), blob->GetBufferSize(), nullptr, &cs);
    // heights array (3 slices), tops array (6 slices), per-level max (raw)
    D3D11_TEXTURE2D_DESC td = {};
    td.Width = N;
    td.Height = N;
    td.MipLevels = 1;
    td.ArraySize = 3;
    td.Format = DXGI_FORMAT_R32_FLOAT;
    td.SampleDesc.Count = 1;
    td.Usage = D3D11_USAGE_DEFAULT;
    td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    D3D11_SUBRESOURCE_DATA hs[3];
    for (int k = 0; k < 3; ++k)
    {
        hs[k].pSysMem = &in[(size_t)k * N * N];
        hs[k].SysMemPitch = N * 4;
        hs[k].SysMemSlicePitch = N * N * 4;
    }
    ID3D11Texture2D* hTex = nullptr;
    dev->CreateTexture2D(&td, hs, &hTex);
    ID3D11ShaderResourceView* hSrv = nullptr;
    dev->CreateShaderResourceView(hTex, nullptr, &hSrv);
    td.ArraySize = 6;
    td.Format = DXGI_FORMAT_R32G32_FLOAT;
    td.BindFlags = D3D11_BIND_UNORDERED_ACCESS;
    ID3D11Texture2D* sTex = nullptr;
    dev->CreateTexture2D(&td, nullptr, &sTex);
    ID3D11UnorderedAccessView* sUav = nullptr;
    dev->CreateUnorderedAccessView(sTex, nullptr, &sUav);
    unsigned maxv[4] = { 0, 0, 0, 0 };
    for (int k = 0; k < 3; ++k)
    {
        float m = -1e6f;
        for (size_t i = 0; i < (size_t)N * N; ++i)
        {
            m = std::max(m, in[(size_t)k * N * N + i]);
        }
        float v = m + 20000.0f;
        memcpy(&maxv[k], &v, 4);
    }
    D3D11_BUFFER_DESC bd = {};
    bd.ByteWidth = 16;
    bd.Usage = D3D11_USAGE_DEFAULT;
    bd.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    bd.MiscFlags = D3D11_RESOURCE_MISC_BUFFER_ALLOW_RAW_VIEWS;
    D3D11_SUBRESOURCE_DATA md = { maxv, 0, 0 };
    ID3D11Buffer* mBuf = nullptr;
    dev->CreateBuffer(&bd, &md, &mBuf);
    D3D11_SHADER_RESOURCE_VIEW_DESC sd = {};
    sd.Format = DXGI_FORMAT_R32_TYPELESS;
    sd.ViewDimension = D3D11_SRV_DIMENSION_BUFFEREX;
    sd.BufferEx.NumElements = 4;
    sd.BufferEx.Flags = D3D11_BUFFEREX_SRV_FLAG_RAW;
    ID3D11ShaderResourceView* mSrv = nullptr;
    dev->CreateShaderResourceView(mBuf, &sd, &mSrv);
    D3D11_BUFFER_DESC cd = {};
    cd.ByteWidth = 96;
    cd.Usage = D3D11_USAGE_DEFAULT;
    cd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    ID3D11Buffer* cb = nullptr;
    dev->CreateBuffer(&cd, nullptr, &cb);
    D3D11_QUERY_DESC qd = { D3D11_QUERY_TIMESTAMP, 0 };
    D3D11_QUERY_DESC qdd = { D3D11_QUERY_TIMESTAMP_DISJOINT, 0 };
    ID3D11Query* q0 = nullptr;
    ID3D11Query* q1 = nullptr;
    ID3D11Query* qj = nullptr;
    dev->CreateQuery(&qd, &q0);
    dev->CreateQuery(&qd, &q1);
    dev->CreateQuery(&qdd, &qj);
    ctx->CSSetShader(cs, nullptr, 0);
    ctx->CSSetConstantBuffers(0, 1, &cb);
    ID3D11ShaderResourceView* srvs[2] = { hSrv, mSrv };
    ctx->CSSetShaderResources(0, 2, srvs);
    ctx->CSSetUnorderedAccessViews(0, 1, &sUav, nullptr);
    double worst = 0.0, total = 0.0;
    int jobs = 0;
    for (int r = 0; r < repeat; ++r)
    {
        for (int k = 0; k < 3; ++k)
        {
            for (int qtr = 0; qtr < parts; ++qtr)
            {
                // as mgsvcs_sunvis.h: g_lvl[3], g_job (level, row, rows, slice), g_light, g_misc
                float c[24] = {};
                for (int j = 0; j < 3; ++j)
                {
                    c[j * 4 + 0] = lv[j * 3 + 0];
                    c[j * 4 + 1] = lv[j * 3 + 1];
                    c[j * 4 + 2] = lv[j * 3 + 2];
                    c[j * 4 + 3] = 1.0f;
                }
                c[12] = (float)k;
                c[13] = (float)(qtr * (int)rows);
                c[14] = (float)rows;
                c[15] = (float)(k * 2);
                c[16] = L[0];
                c[17] = L[1];
                c[18] = L[2];
                c[19] = 1.0f;
                c[20] = 0.0093f;
                c[21] = 0.5f;
                c[22] = 2.0f;
                c[23] = (float)N;
                ctx->UpdateSubresource(cb, 0, nullptr, c, 0, 0);
                ctx->Begin(qj);
                ctx->End(q0);
                ctx->Dispatch(N / 8, (rows + 7) / 8, 1);
                ctx->End(q1);
                ctx->End(qj);
                UINT64 t0 = 0, t1 = 0;
                D3D11_QUERY_DATA_TIMESTAMP_DISJOINT dj = {};
                while (ctx->GetData(qj, &dj, sizeof(dj), 0) != S_OK)
                {
                }
                while (ctx->GetData(q0, &t0, sizeof(t0), 0) != S_OK)
                {
                }
                while (ctx->GetData(q1, &t1, sizeof(t1), 0) != S_OK)
                {
                }
                const double ms = dj.Disjoint ? 0.0 : (double)(t1 - t0) * 1000.0 / (double)dj.Frequency;
                worst = std::max(worst, ms);
                total += ms;
                ++jobs;
            }
        }
    }
    printf("shadow-top job (512 x %u nodes): mean %.3f ms, worst %.3f ms over %d jobs\n", rows, total / jobs, worst, jobs);
    // read back the build slices 0, 2, 4
    td.BindFlags = 0;
    td.Usage = D3D11_USAGE_STAGING;
    td.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    ID3D11Texture2D* st = nullptr;
    dev->CreateTexture2D(&td, nullptr, &st);
    ctx->CopyResource(st, sTex);
    std::vector<float> res((size_t)3 * N * N * 2);
    for (int k = 0; k < 3; ++k)
    {
        D3D11_MAPPED_SUBRESOURCE m = {};
        const UINT sub = D3D11CalcSubresource(0, k * 2, 1);
        ctx->Map(st, sub, D3D11_MAP_READ, 0, &m);
        for (unsigned y = 0; y < N; ++y)
        {
            memcpy(&res[((size_t)k * N + y) * N * 2], (const char*)m.pData + (size_t)y * m.RowPitch, N * 8);
        }
        ctx->Unmap(st, sub);
    }
    FILE* fo = fopen((out + "\\tops.bin").c_str(), "wb");
    fwrite(res.data(), 4, res.size(), fo);
    fclose(fo);
    printf("wrote %s\\tops.bin\n", out.c_str());
    return 0;
}
