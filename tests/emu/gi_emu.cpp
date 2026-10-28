// Screen-space GI emulator (2026-10-23, ADR-0029 resolution check): runs the plugin's own SSILVB passes
// (src/shaders/custom/ssilvb_cs.hlsl gather + ssilvb_blur_cs.hlsl, cs_5_0, O3, as the plugin compiles them) on inputs
// prepared from a plugin snapshot by tools/gi_res_check.py, at any resolution, as mgsvcs_core.cpp gi_run_cs dispatches
// them: gather at half resolution into an RGBA16F target (t4 = the last blurred result, multi-bounce), then the
// edge-aware blur into the second target. The two passes are repeated `iterations` times (frames standing still).
//
// Usage: gi_emu.exe <dir> <W> <H> <iterations> <out .f32>
//   <dir>/gi_<W>x<H>_{depth,nrm,dif,alb}.f32  full-res inputs (depth: 1 float, the rest RGBA float32)
//   <dir>/gi_scene.f32  cPSScene (30 float4, b2)    <dir>/gi_params.f32  the GI settings (4 float4, b12)
//   out: the blurred half-res result, float32 RGBA, (H / 2) x (W / 2) rounded up; stdout: size and GPU ms (last frame)
// Built by tests\emu\run_gi_emu.bat.

#define _CRT_SECURE_NO_WARNINGS
#define NOMINMAX
#include <d3d11.h>
#include <d3dcompiler.h>
#include <DirectXPackedVector.h>
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

#pragma comment(lib, "d3d11.lib")
#pragma comment(lib, "d3dcompiler.lib")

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

static ID3D11ComputeShader* compile(ID3D11Device* dev, const wchar_t* path)
{
    ID3DBlob* b = nullptr;
    ID3DBlob* e = nullptr;
    if (FAILED(D3DCompileFromFile(path, nullptr, D3D_COMPILE_STANDARD_FILE_INCLUDE, "main", "cs_5_0",
                                  D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &b, &e)))
    {
        printf("compile failed %ls\n%s\n", path, e ? (const char*)e->GetBufferPointer() : "");
        exit(1);
    }
    ID3D11ComputeShader* cs = nullptr;
    dev->CreateComputeShader(b->GetBufferPointer(), b->GetBufferSize(), nullptr, &cs);
    b->Release();
    return cs;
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
    bd.Usage = D3D11_USAGE_IMMUTABLE;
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
    if (argc < 6)
    {
        printf("usage: gi_emu.exe <dir> <W> <H> <iterations> <out .f32>\n");
        return 1;
    }
    const std::string dir = argv[1];
    const int W = atoi(argv[2]), H = atoi(argv[3]), iters = atoi(argv[4]);
    const int w = (W + 1) / 2, h = (H + 1) / 2;
    const std::string tag = dir + "\\gi_" + std::to_string(W) + "x" + std::to_string(H) + "_";

    ID3D11Device* dev = nullptr;
    ID3D11DeviceContext* ctx = nullptr;
    if (FAILED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION, &dev, nullptr,
                                 &ctx)))
    {
        printf("no D3D11 device\n");
        return 1;
    }
    ID3D11ComputeShader* gather = compile(dev, L"src\\shaders\\custom\\ssilvb_cs.hlsl");
    ID3D11ComputeShader* blur = compile(dev, L"src\\shaders\\custom\\ssilvb_blur_cs.hlsl");

    std::vector<float> depth = readFloats(tag + "depth.f32", (size_t)W * H);
    std::vector<float> nrm = readFloats(tag + "nrm.f32", (size_t)W * H * 4);
    std::vector<float> dif = readFloats(tag + "dif.f32", (size_t)W * H * 4);
    std::vector<float> alb = readFloats(tag + "alb.f32", (size_t)W * H * 4);
    ID3D11ShaderResourceView* in[4] = {
        texture(dev, W, H, DXGI_FORMAT_R32_FLOAT, depth.data(), W * 4),
        texture(dev, W, H, DXGI_FORMAT_R32G32B32A32_FLOAT, nrm.data(), W * 16),
        texture(dev, W, H, DXGI_FORMAT_R32G32B32A32_FLOAT, dif.data(), W * 16),
        texture(dev, W, H, DXGI_FORMAT_R32G32B32A32_FLOAT, alb.data(), W * 16) };
    ID3D11Buffer* sceneCb = constants(dev, readFloats(dir + "\\gi_scene.f32", 30 * 4));
    ID3D11Buffer* paramsCb = constants(dev, readFloats(dir + "\\gi_params.f32", 4 * 4));
    ID3D11Buffer* sizeCb = constants(dev, { (float)w, (float)h, (float)W, (float)H });

    // the two RGBA16F targets: [0] = gather, [1] = blurred (cleared: the first frame has no multi-bounce)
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
        td.Format = DXGI_FORMAT_R16G16B16A16_FLOAT;
        td.SampleDesc.Count = 1;
        td.Usage = D3D11_USAGE_DEFAULT;
        td.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS;
        dev->CreateTexture2D(&td, nullptr, &tex[i]);
        dev->CreateShaderResourceView(tex[i], nullptr, &srv[i]);
        dev->CreateUnorderedAccessView(tex[i], nullptr, &uav[i]);
        const float zero[4] = { 0, 0, 0, 0 };
        ctx->ClearUnorderedAccessViewFloat(uav[i], zero);
    }

    D3D11_QUERY_DESC qd = { D3D11_QUERY_TIMESTAMP_DISJOINT, 0 };
    ID3D11Query* disjoint = nullptr;
    ID3D11Query* t0 = nullptr;
    ID3D11Query* t1 = nullptr;
    dev->CreateQuery(&qd, &disjoint);
    qd.Query = D3D11_QUERY_TIMESTAMP;
    dev->CreateQuery(&qd, &t0);
    dev->CreateQuery(&qd, &t1);

    ID3D11Buffer* cbs[1];
    ID3D11ShaderResourceView* nullSrv[5] = {};
    ID3D11UnorderedAccessView* nullUav = nullptr;
    const UINT gx = (w + 7) / 8, gy = (h + 7) / 8;
    for (int it = 0; it < iters; ++it)
    {
        const bool last = it == iters - 1;
        if (last)
        {
            ctx->Begin(disjoint);
            ctx->End(t0);
        }
        cbs[0] = sceneCb;
        ctx->CSSetConstantBuffers(2, 1, cbs);
        cbs[0] = paramsCb;
        ctx->CSSetConstantBuffers(12, 1, cbs);
        cbs[0] = sizeCb;
        ctx->CSSetConstantBuffers(13, 1, cbs);
        ID3D11ShaderResourceView* g[5] = { in[0], in[1], in[2], in[3], srv[1] };
        ctx->CSSetShader(gather, nullptr, 0);
        ctx->CSSetShaderResources(0, 5, g);
        ctx->CSSetUnorderedAccessViews(0, 1, &uav[0], nullptr);
        ctx->Dispatch(gx, gy, 1);
        ctx->CSSetUnorderedAccessViews(0, 1, &nullUav, nullptr);
        ctx->CSSetShaderResources(0, 5, nullSrv);
        ID3D11ShaderResourceView* b[2] = { srv[0], in[0] };
        ctx->CSSetShader(blur, nullptr, 0);
        ctx->CSSetShaderResources(0, 2, b);
        ctx->CSSetUnorderedAccessViews(0, 1, &uav[1], nullptr);
        ctx->Dispatch(gx, gy, 1);
        ctx->CSSetUnorderedAccessViews(0, 1, &nullUav, nullptr);
        ctx->CSSetShaderResources(0, 5, nullSrv);
        if (last)
        {
            ctx->End(t1);
            ctx->End(disjoint);
        }
    }

    D3D11_TEXTURE2D_DESC sd = {};
    tex[1]->GetDesc(&sd);
    sd.Usage = D3D11_USAGE_STAGING;
    sd.BindFlags = 0;
    sd.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    ID3D11Texture2D* st = nullptr;
    dev->CreateTexture2D(&sd, nullptr, &st);
    ctx->CopyResource(st, tex[1]);
    D3D11_MAPPED_SUBRESOURCE m = {};
    ctx->Map(st, 0, D3D11_MAP_READ, 0, &m);
    std::vector<float> out((size_t)w * h * 4);
    for (int y = 0; y < h; ++y)
    {
        const DirectX::PackedVector::HALF* row =
            (const DirectX::PackedVector::HALF*)((const char*)m.pData + (size_t)y * m.RowPitch);
        for (int x = 0; x < w * 4; ++x)
        {
            out[(size_t)y * w * 4 + x] = DirectX::PackedVector::XMConvertHalfToFloat(row[x]);
        }
    }
    ctx->Unmap(st, 0);
    FILE* f = fopen(argv[5], "wb");
    fwrite(out.data(), sizeof(float), out.size(), f);
    fclose(f);

    D3D11_QUERY_DATA_TIMESTAMP_DISJOINT dj = {};
    UINT64 a = 0, c = 0;
    while (ctx->GetData(disjoint, &dj, sizeof(dj), 0) != S_OK) {}
    ctx->GetData(t0, &a, sizeof(a), 0);
    ctx->GetData(t1, &c, sizeof(c), 0);
    const double ms = dj.Disjoint ? -1.0 : (double)(c - a) * 1000.0 / (double)dj.Frequency;
    printf("gi_emu %dx%d -> %dx%d, %d frames, last frame %.3f ms\n", W, H, w, h, iters, ms);
    return 0;
}
