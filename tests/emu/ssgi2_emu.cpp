// ADR-0066 S1 check (offline): the plugin's own screen-space GI v2 passes (src/shaders/custom/ssgi2_cs.hlsl: gather, history,
// filter, as mgsvcs_ssgi2.h dispatches them, ping-pong included) on a plugin snapshot's inputs, <frames> frames with the camera
// still (last frame's rows = this frame's), the ambient copy = the snapshot's AMB_OURS buffer. Writes the last two frames'
// outputs (float32 RGBA, half res: rgb bounce, a = 1 - AO) for the scores and the frame-to-frame change.
// Inputs as tests/emu/ssgi_v2_emu.cpp (tools/ssgi_v2_s0.py prepare()): s0_<W>x<H>_{depth, nrm, dif, alb, fox, ours}.f32, s0_scene.f32.
//
// Usage: ssgi2_emu.exe <dir> <W> <H> <frames> <out last .f32> <out the frame before .f32>   (from the repo root)
// Built by tests\emu\run_ssgi_v2_emu.bat (with ssgi_v2_emu.exe).

#define _CRT_SECURE_NO_WARNINGS
#define NOMINMAX
#include <d3d11.h>
#include <d3dcompiler.h>
#include <dxgi.h>
#include <DirectXPackedVector.h>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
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

static ID3D11ComputeShader* compileCs(ID3D11Device* dev, const char* define)
{
    D3D_SHADER_MACRO macros[2] = { { define, "1" }, { nullptr, nullptr } };
    ID3DBlob* blob = nullptr;
    ID3DBlob* err = nullptr;
    if (FAILED(D3DCompileFromFile(L"src\\shaders\\custom\\ssgi2_cs.hlsl", macros, D3D_COMPILE_STANDARD_FILE_INCLUDE, "main",
                                  "cs_5_0", D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &blob, &err)))
    {
        printf("compile failed %s\n%s\n", define, err ? (const char*)err->GetBufferPointer() : "");
        exit(1);
    }
    ID3D11ComputeShader* cs = nullptr;
    dev->CreateComputeShader(blob->GetBufferPointer(), blob->GetBufferSize(), nullptr, &cs);
    blob->Release();
    return cs;
}

struct Tex
{
    ID3D11Texture2D* t;
    ID3D11ShaderResourceView* s;
    ID3D11UnorderedAccessView* u;
};

static Tex makeTex(ID3D11Device* dev, ID3D11DeviceContext* ctx, int w, int h, DXGI_FORMAT fmt)
{
    Tex x = {};
    D3D11_TEXTURE2D_DESC td = {};
    td.Width = w;
    td.Height = h;
    td.MipLevels = 1;
    td.ArraySize = 1;
    td.Format = fmt;
    td.SampleDesc.Count = 1;
    td.Usage = D3D11_USAGE_DEFAULT;
    td.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS;
    dev->CreateTexture2D(&td, nullptr, &x.t);
    dev->CreateShaderResourceView(x.t, nullptr, &x.s);
    dev->CreateUnorderedAccessView(x.t, nullptr, &x.u);
    const float z[4] = { 0, 0, 0, 0 };
    ctx->ClearUnorderedAccessViewFloat(x.u, z);
    return x;
}

// an RGBA16F target -> float32 file
static void readBack(ID3D11Device* dev, ID3D11DeviceContext* ctx, ID3D11Texture2D* tex, int w, int h, const char* path)
{
    D3D11_TEXTURE2D_DESC sd = {};
    tex->GetDesc(&sd);
    sd.Usage = D3D11_USAGE_STAGING;
    sd.BindFlags = 0;
    sd.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    ID3D11Texture2D* st = nullptr;
    dev->CreateTexture2D(&sd, nullptr, &st);
    ctx->CopyResource(st, tex);
    D3D11_MAPPED_SUBRESOURCE m = {};
    ctx->Map(st, 0, D3D11_MAP_READ, 0, &m);
    std::vector<float> out((size_t)w * h * 4);
    for (int y = 0; y < h; ++y)
    {
        const DirectX::PackedVector::HALF* row = (const DirectX::PackedVector::HALF*)((const char*)m.pData + (size_t)y * m.RowPitch);
        for (int x = 0; x < w * 4; ++x)
        {
            out[(size_t)y * w * 4 + x] = DirectX::PackedVector::XMConvertHalfToFloat(row[x]);
        }
    }
    ctx->Unmap(st, 0);
    st->Release();
    FILE* fo = fopen(path, "wb");
    fwrite(out.data(), sizeof(float), out.size(), fo);
    fclose(fo);
}

int main(int argc, char** argv)
{
    if (argc < 7)
    {
        printf("usage: ssgi2_emu.exe <dir> <W> <H> <frames> <out last .f32> <out previous .f32>\n");
        return 1;
    }
    const std::string dir = argv[1];
    const int W = atoi(argv[2]), H = atoi(argv[3]), frames = atoi(argv[4]);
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
    ID3D11ComputeShader* gather = compileCs(dev, "SSGI2_GATHER");
    ID3D11ComputeShader* temporal = compileCs(dev, "SSGI2_TEMPORAL");
    ID3D11ComputeShader* filter = compileCs(dev, "SSGI2_FILTER");
    std::vector<float> depth = readFloats(tag + "depth.f32", (size_t)W * H);
    const char* names[4] = { "nrm", "dif", "alb", "ours" };
    std::vector<float> rgbaIn[4];
    for (int i = 0; i < 4; ++i)
    {
        rgbaIn[i] = readFloats(tag + names[i] + ".f32", (size_t)W * H * 4);
    }
    ID3D11ShaderResourceView* dSrv = texture(dev, W, H, DXGI_FORMAT_R32_FLOAT, depth.data(), W * 4);
    ID3D11ShaderResourceView* in[4];
    for (int i = 0; i < 4; ++i)
    {
        in[i] = texture(dev, W, H, DXGI_FORMAT_R32G32B32A32_FLOAT, rgbaIn[i].data(), W * 16);
    }
    std::vector<float> scene = readFloats(dir + "\\s0_scene.f32", 30 * 4);
    ID3D11Buffer* sceneCb = constants(dev, scene);
    ID3D11Buffer* sizeCb = constants(dev, { (float)w, (float)h, (float)W, (float)H });
    // cSsgi2 as mgsvcs_ssgi2.h fills it, the camera still: last frame's rows = this frame's
    std::vector<float> p(48, 0.0f);
    p[0] = 5.0f;
    p[1] = 20.0f;
    p[2] = 4.0f;
    p[3] = 1.0f;
    p[6] = 64.0f;
    p[7] = 1.0f;
    p[8] = 3.0f;
    p[9] = 1.0f;
    p[10] = 0.0f;
    for (int r = 0; r < 3; ++r)
    {
        for (int c = 0; c < 4; ++c)
        {
            p[12 + r * 4 + c] = scene[(8 + r) * 4 + c];
        }
    }
    for (int c = 0; c < 4; ++c)
    {
        p[24 + c] = scene[21 * 4 + c];
        p[28 + c] = scene[28 * 4 + c];
    }
    // timing options: SSGI2_EMU_NOMB=1 (no ambient swap at hits), SSGI2_EMU_SLICES=<n>
    if (getenv("SSGI2_EMU_NOMB"))
    {
        p[7] = 0.0f;
    }
    if (getenv("SSGI2_EMU_SLICES"))
    {
        p[2] = (float)atof(getenv("SSGI2_EMU_SLICES"));
    }
    // SSGI2_EMU_ONLY=gather|temporal|filter: time that pass alone on the last frame
    const char* only = getenv("SSGI2_EMU_ONLY");
    ID3D11Buffer* paramsCb = constants(dev, p);
    Tex cur = makeTex(dev, ctx, w, h, DXGI_FORMAT_R16G16B16A16_FLOAT);
    Tex hist[2] = { makeTex(dev, ctx, w, h, DXGI_FORMAT_R16G16B16A16_FLOAT), makeTex(dev, ctx, w, h, DXGI_FORMAT_R16G16B16A16_FLOAT) };
    Tex histZ[2] = { makeTex(dev, ctx, w, h, DXGI_FORMAT_R32G32_FLOAT), makeTex(dev, ctx, w, h, DXGI_FORMAT_R32G32_FLOAT) };
    Tex outT[2] = { makeTex(dev, ctx, w, h, DXGI_FORMAT_R16G16B16A16_FLOAT), makeTex(dev, ctx, w, h, DXGI_FORMAT_R16G16B16A16_FLOAT) };
    ID3D11ShaderResourceView* nullSrv[9] = {};
    ID3D11UnorderedAccessView* nullUav[2] = { nullptr, nullptr };
    const UINT gx = (w + 7) / 8, gy = (h + 7) / 8;
    D3D11_QUERY_DESC qd = { D3D11_QUERY_TIMESTAMP_DISJOINT, 0 };
    ID3D11Query* disjoint = nullptr;
    ID3D11Query* t0 = nullptr;
    ID3D11Query* t1 = nullptr;
    dev->CreateQuery(&qd, &disjoint);
    qd.Query = D3D11_QUERY_TIMESTAMP;
    dev->CreateQuery(&qd, &t0);
    dev->CreateQuery(&qd, &t1);
    int newest = 0;
    const float dt = 1.0f / 40.0f;
    for (int f = 0; f < frames; ++f)
    {
        p[4] = (float)(f & 1023);
        p[5] = 1.0f - expf(-dt / 1.5f);   // the camera still: tau 1.5 s, cap 64 (mgsvcs_ssgi2.h)
        p[11] = f > 0 ? 1.0f : 0.0f;
        ctx->UpdateSubresource(paramsCb, 0, nullptr, p.data(), 0, 0);
        const int older = newest;
        const int newer = 1 - newest;
        const bool last = f == frames - 1;
        if (last && (only == nullptr || strcmp(only, "gather") == 0))
        {
            ctx->Begin(disjoint);
            ctx->End(t0);
        }
        ID3D11Buffer* b2 = sceneCb;
        ID3D11Buffer* b12 = paramsCb;
        ID3D11Buffer* b13 = sizeCb;
        ctx->CSSetConstantBuffers(2, 1, &b2);
        ctx->CSSetConstantBuffers(12, 1, &b12);
        ctx->CSSetConstantBuffers(13, 1, &b13);
        ID3D11ShaderResourceView* sg[6] = { dSrv, in[0], in[1], in[2], outT[older].s, in[3] };
        ctx->CSSetShaderResources(0, 6, sg);
        ctx->CSSetUnorderedAccessViews(0, 1, &cur.u, nullptr);
        ctx->CSSetShader(gather, nullptr, 0);
        ctx->Dispatch(gx, gy, 1);
        ctx->CSSetUnorderedAccessViews(0, 2, nullUav, nullptr);
        ctx->CSSetShaderResources(0, 9, nullSrv);
        if (last && only != nullptr && strcmp(only, "gather") == 0)
        {
            ctx->End(t1);
            ctx->End(disjoint);
        }
        if (last && only != nullptr && strcmp(only, "temporal") == 0)
        {
            ctx->Begin(disjoint);
            ctx->End(t0);
        }
        ID3D11ShaderResourceView* st[9] = { dSrv, nullptr, nullptr, nullptr, nullptr, nullptr, cur.s, hist[older].s, histZ[older].s };
        ID3D11UnorderedAccessView* ut[2] = { hist[newer].u, histZ[newer].u };
        ctx->CSSetShaderResources(0, 9, st);
        ctx->CSSetUnorderedAccessViews(0, 2, ut, nullptr);
        ctx->CSSetShader(temporal, nullptr, 0);
        ctx->Dispatch(gx, gy, 1);
        ctx->CSSetUnorderedAccessViews(0, 2, nullUav, nullptr);
        ctx->CSSetShaderResources(0, 9, nullSrv);
        if (last && only != nullptr && strcmp(only, "temporal") == 0)
        {
            ctx->End(t1);
            ctx->End(disjoint);
        }
        if (last && only != nullptr && strcmp(only, "filter") == 0)
        {
            ctx->Begin(disjoint);
            ctx->End(t0);
        }
        ID3D11ShaderResourceView* sf[7] = { dSrv, in[0], nullptr, nullptr, nullptr, nullptr, hist[newer].s };
        ctx->CSSetShaderResources(0, 7, sf);
        ctx->CSSetUnorderedAccessViews(0, 1, &outT[newer].u, nullptr);
        ctx->CSSetShader(filter, nullptr, 0);
        ctx->Dispatch(gx, gy, 1);
        ctx->CSSetUnorderedAccessViews(0, 2, nullUav, nullptr);
        ctx->CSSetShaderResources(0, 9, nullSrv);
        if (last && (only == nullptr || strcmp(only, "filter") == 0))
        {
            ctx->End(t1);
            ctx->End(disjoint);
        }
        if (f == frames - 2)
        {
            readBack(dev, ctx, outT[newer].t, w, h, argv[6]);
        }
        newest = newer;
    }
    readBack(dev, ctx, outT[newest].t, w, h, argv[5]);
    D3D11_QUERY_DATA_TIMESTAMP_DISJOINT dj = {};
    UINT64 a = 0, c = 0;
    while (ctx->GetData(disjoint, &dj, sizeof(dj), 0) != S_OK) {}
    ctx->GetData(t0, &a, sizeof(a), 0);
    ctx->GetData(t1, &c, sizeof(c), 0);
    printf("ssgi2_emu %dx%d -> %dx%d, %d frames, last frame %.3f ms\n", W, H, w, h, frames,
           dj.Disjoint ? -1.0 : (double)(c - a) * 1000.0 / (double)dj.Frequency);
    return 0;
}
