// ADR-0068 V2 check (offline): the plugin's own voxel GI v2 passes (src/shaders/custom/vgi2_cs.hlsl INJECT / UPDATE / APPLY and
// probe_blocks_cs.hlsl, as mgsvcs_vgi2.h dispatches them) on a plugin snapshot's inputs, <frames> frames with the camera still,
// then the apply. The voxel world = the snapshot's own (pg_occ.bin, pg_brick.bin: the game's static layer and 6 cm bricks); no
// dynamic layer, no lamp memory, no shadow map (snapshots do not keep it: the sun is traced through the voxels, V2's own
// fallback). Writes the apply's output (float32 RGBA, full res: rgb our ambient, a coverage) and prints the pool's fill and the
// last frame's GPU times. Inputs (tools/vgi2_check.py): vg2_<W>x<H>_{depth, nrm, alb}.f32 (RGBA), vg2_scene.f32 (cPSScene),
// vg2_light.f32 (the sun's cPSLight), vg2_skyobj.f32 (cPSObject at the sky pass), vg2_sky_<w>x<h>.f32, vg2_occ.bin, vg2_brick.bin.
//
// Usage: vgi2_emu.exe <dir> <W> <H> <frames> <out .f32> [cells a frame 32768] [rays 4]   (from the repo root)
// Built by tests\emu\run_vgi2_emu.bat.

#define _CRT_SECURE_NO_WARNINGS
#define NOMINMAX
#include <d3d11.h>
#include <d3dcompiler.h>
#include <dxgi.h>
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

static std::vector<unsigned char> readBytes(const std::string& p)
{
    FILE* f = fopen(p.c_str(), "rb");
    if (!f)
    {
        printf("missing %s\n", p.c_str());
        exit(1);
    }
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    std::vector<unsigned char> d((size_t)n);
    size_t got = fread(d.data(), 1, (size_t)n, f);
    fclose(f);
    if (got != (size_t)n)
    {
        printf("short read %s\n", p.c_str());
        exit(1);
    }
    return d;
}

static ID3D11ShaderResourceView* texture(ID3D11Device* dev, int w, int h, const std::vector<unsigned char>& rgba32f)
{
    if (rgba32f.size() != (size_t)w * h * 16)
    {
        printf("texture size mismatch (%zu bytes for %d x %d)\n", rgba32f.size(), w, h);
        exit(1);
    }
    D3D11_TEXTURE2D_DESC td = {};
    td.Width = w;
    td.Height = h;
    td.MipLevels = 1;
    td.ArraySize = 1;
    td.Format = DXGI_FORMAT_R32G32B32A32_FLOAT;
    td.SampleDesc.Count = 1;
    td.Usage = D3D11_USAGE_IMMUTABLE;
    td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    D3D11_SUBRESOURCE_DATA sd = { rgba32f.data(), (UINT)w * 16, 0 };
    ID3D11Texture2D* t = nullptr;
    dev->CreateTexture2D(&td, &sd, &t);
    ID3D11ShaderResourceView* v = nullptr;
    dev->CreateShaderResourceView(t, nullptr, &v);
    t->Release();
    return v;
}

static ID3D11Buffer* constants(ID3D11Device* dev, const void* data, size_t bytes)
{
    D3D11_BUFFER_DESC bd = {};
    bd.ByteWidth = (UINT)((bytes + 15) & ~size_t(15));
    bd.Usage = D3D11_USAGE_DEFAULT;
    bd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    std::vector<unsigned char> padded(bd.ByteWidth, 0);
    memcpy(padded.data(), data, bytes);
    D3D11_SUBRESOURCE_DATA sd = { padded.data(), 0, 0 };
    ID3D11Buffer* b = nullptr;
    dev->CreateBuffer(&bd, &sd, &b);
    return b;
}

struct Raw
{
    ID3D11Buffer* b = nullptr;
    ID3D11UnorderedAccessView* u = nullptr;
    ID3D11ShaderResourceView* s = nullptr;
};

static Raw raw(ID3D11Device* dev, UINT bytes, const void* init)
{
    Raw r;
    D3D11_BUFFER_DESC bd = {};
    bd.ByteWidth = bytes;
    bd.Usage = D3D11_USAGE_DEFAULT;
    bd.BindFlags = D3D11_BIND_UNORDERED_ACCESS | D3D11_BIND_SHADER_RESOURCE;
    bd.MiscFlags = D3D11_RESOURCE_MISC_BUFFER_ALLOW_RAW_VIEWS;
    D3D11_SUBRESOURCE_DATA sd = { init, 0, 0 };
    if (FAILED(dev->CreateBuffer(&bd, init ? &sd : nullptr, &r.b)))
    {
        printf("buffer of %u bytes failed\n", bytes);
        exit(1);
    }
    D3D11_UNORDERED_ACCESS_VIEW_DESC ud = {};
    ud.Format = DXGI_FORMAT_R32_TYPELESS;
    ud.ViewDimension = D3D11_UAV_DIMENSION_BUFFER;
    ud.Buffer.NumElements = bytes / 4;
    ud.Buffer.Flags = D3D11_BUFFER_UAV_FLAG_RAW;
    D3D11_SHADER_RESOURCE_VIEW_DESC vd = {};
    vd.Format = DXGI_FORMAT_R32_TYPELESS;
    vd.ViewDimension = D3D11_SRV_DIMENSION_BUFFEREX;
    vd.BufferEx.NumElements = bytes / 4;
    vd.BufferEx.Flags = D3D11_BUFFEREX_SRV_FLAG_RAW;
    dev->CreateUnorderedAccessView(r.b, &ud, &r.u);
    dev->CreateShaderResourceView(r.b, &vd, &r.s);
    return r;
}

static ID3D11ComputeShader* compileCs(ID3D11Device* dev, const wchar_t* file, const char* define)
{
    D3D_SHADER_MACRO macros[2] = { { define, "1" }, { nullptr, nullptr } };
    ID3DBlob* blob = nullptr;
    ID3DBlob* err = nullptr;
    if (FAILED(D3DCompileFromFile(file, define ? macros : nullptr, D3D_COMPILE_STANDARD_FILE_INCLUDE, "main", "cs_5_0",
                                  D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &blob, &err)))
    {
        printf("compile failed %s\n%s\n", define ? define : "", err ? (const char*)err->GetBufferPointer() : "");
        exit(1);
    }
    ID3D11ComputeShader* cs = nullptr;
    dev->CreateComputeShader(blob->GetBufferPointer(), blob->GetBufferSize(), nullptr, &cs);
    blob->Release();
    return cs;
}

struct Cb
{
    float v0[4], v1[4], v2[4], v3[4];
};

int main(int argc, char** argv)
{
    if (argc < 6)
    {
        printf("usage: vgi2_emu <dir> <W> <H> <frames> <out .f32> [cells a frame] [rays]\n");
        return 1;
    }
    const std::string dir = std::string(argv[1]) + "\\";
    const int W = atoi(argv[2]), H = atoi(argv[3]), frames = atoi(argv[4]);
    const std::string outPath = argv[5];
    const UINT cellsPerFrame = argc > 6 ? (UINT)atoi(argv[6]) : 32768u;
    const int rays = argc > 7 ? atoi(argv[7]) : 4;
    const UINT capacity = 524288u;

    // the adapter with the most video memory (the laptop's NVIDIA, not the integrated GPU)
    IDXGIFactory1* fac = nullptr;
    CreateDXGIFactory1(__uuidof(IDXGIFactory1), (void**)&fac);
    IDXGIAdapter1* best = nullptr;
    SIZE_T bestMem = 0;
    for (UINT i = 0;; ++i)
    {
        IDXGIAdapter1* a = nullptr;
        if (fac->EnumAdapters1(i, &a) == DXGI_ERROR_NOT_FOUND)
            break;
        DXGI_ADAPTER_DESC1 ad;
        a->GetDesc1(&ad);
        if (ad.DedicatedVideoMemory > bestMem)
        {
            if (best)
                best->Release();
            best = a, bestMem = ad.DedicatedVideoMemory;
        }
        else
            a->Release();
    }
    ID3D11Device* dev = nullptr;
    ID3D11DeviceContext* ctx = nullptr;
    D3D_FEATURE_LEVEL fl = D3D_FEATURE_LEVEL_11_0;
    if (FAILED(D3D11CreateDevice(best, D3D_DRIVER_TYPE_UNKNOWN, nullptr, 0, &fl, 1, D3D11_SDK_VERSION, &dev, nullptr, &ctx)))
    {
        printf("no D3D11 device\n");
        return 1;
    }

    char tag[64];
    sprintf(tag, "vg2_%dx%d_", W, H);
    ID3D11ShaderResourceView* depth = texture(dev, W, H, readBytes(dir + tag + "depth.f32"));
    ID3D11ShaderResourceView* nrm = texture(dev, W, H, readBytes(dir + tag + "nrm.f32"));
    ID3D11ShaderResourceView* alb = texture(dev, W, H, readBytes(dir + tag + "alb.f32"));
    int kw = 0, kh = 0;
    {
        FILE* f = fopen((dir + "vg2_sky_size.txt").c_str(), "r");
        if (!f || fscanf(f, "%d %d", &kw, &kh) != 2)
        {
            printf("missing vg2_sky_size.txt\n");
            return 1;
        }
        fclose(f);
    }
    ID3D11ShaderResourceView* sky = texture(dev, kw, kh, readBytes(dir + "vg2_sky.f32"));
    std::vector<unsigned char> scene = readBytes(dir + "vg2_scene.f32"), light = readBytes(dir + "vg2_light.f32"),
                               skyObj = readBytes(dir + "vg2_skyobj.f32"), occ = readBytes(dir + "vg2_occ.bin"),
                               brick = readBytes(dir + "vg2_brick.bin");
    ID3D11Buffer* sceneCb = constants(dev, scene.data(), scene.size());
    ID3D11Buffer* lightCb = constants(dev, light.data(), light.size());
    ID3D11Buffer* skyObjCb = constants(dev, skyObj.data(), skyObj.size());
    const float sizes[4] = { (float)((W + 1) / 2), (float)((H + 1) / 2), (float)W, (float)H };
    ID3D11Buffer* sizeCb = constants(dev, sizes, sizeof(sizes));
    std::vector<unsigned char> zeroOcc(occ.size(), 0);
    Raw occS = raw(dev, (UINT)occ.size(), occ.data()), occD = raw(dev, (UINT)occ.size(), zeroOcc.data());
    Raw brk = raw(dev, (UINT)brick.size(), brick.data());
    Raw index = raw(dev, 6u * 128u * 64u * 128u * 4u, nullptr), pool = raw(dev, capacity * 208u, nullptr), counter = raw(dev, 16u, nullptr),
        blk = raw(dev, 6u * 512u * 4u, nullptr), blkD = raw(dev, 6u * 512u * 4u, nullptr), lamps = raw(dev, 128u * 96u, nullptr);
    const UINT z4[4] = { 0, 0, 0, 0 };
    ctx->ClearUnorderedAccessViewUint(index.u, z4);
    ctx->ClearUnorderedAccessViewUint(pool.u, z4);
    ctx->ClearUnorderedAccessViewUint(counter.u, z4);
    ctx->ClearUnorderedAccessViewUint(lamps.u, z4);
    // the shaders from <dir>\shaders\ (tools/vgi2_check.py copies them there flat, as the game's mgsvcs_shaders folder holds them)
    const std::wstring sdir = std::wstring(dir.begin(), dir.end()) + L"shaders\\";
    ID3D11ComputeShader* injectCs = compileCs(dev, (sdir + L"vgi2_cs.hlsl").c_str(), "VGI2_INJECT");
    ID3D11ComputeShader* updateCs = compileCs(dev, (sdir + L"vgi2_cs.hlsl").c_str(), "VGI2_UPDATE");
    ID3D11ComputeShader* applyCs = compileCs(dev, (sdir + L"vgi2_cs.hlsl").c_str(), "VGI2_APPLY");
    ID3D11ComputeShader* blocksCs = compileCs(dev, (sdir + L"probe_blocks_cs.hlsl").c_str(), nullptr);
    D3D11_SAMPLER_DESC smd = {};
    smd.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
    smd.AddressU = smd.AddressV = smd.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
    smd.MaxLOD = D3D11_FLOAT32_MAX;
    ID3D11SamplerState* lin = nullptr;
    dev->CreateSamplerState(&smd, &lin);
    Cb cb = {};
    ID3D11Buffer* vcb = constants(dev, &cb, sizeof(cb));
    // output
    D3D11_TEXTURE2D_DESC td = {};
    td.Width = W;
    td.Height = H;
    td.MipLevels = 1;
    td.ArraySize = 1;
    td.Format = DXGI_FORMAT_R32G32B32A32_FLOAT;
    td.SampleDesc.Count = 1;
    td.Usage = D3D11_USAGE_DEFAULT;
    td.BindFlags = D3D11_BIND_UNORDERED_ACCESS;
    ID3D11Texture2D* outT = nullptr;
    dev->CreateTexture2D(&td, nullptr, &outT);
    ID3D11UnorderedAccessView* outU = nullptr;
    dev->CreateUnorderedAccessView(outT, nullptr, &outU);
    // GPU timers for the last frame
    D3D11_QUERY_DESC qd = { D3D11_QUERY_TIMESTAMP_DISJOINT, 0 };
    ID3D11Query* dj = nullptr;
    dev->CreateQuery(&qd, &dj);
    qd.Query = D3D11_QUERY_TIMESTAMP;
    ID3D11Query* ts[5] = {};
    for (auto& q : ts)
        dev->CreateQuery(&qd, &q);

    ID3D11ShaderResourceView* nullS[10] = {};
    ID3D11UnorderedAccessView* nullU[3] = {};
    UINT next = 0;
    ID3D11Buffer* cbs[4] = { sceneCb, skyObjCb, lightCb, vcb };
    for (int f = 0; f < frames; ++f)
    {
        const bool last = f == frames - 1;
        cb.v0[0] = (float)f, cb.v0[1] = (float)cellsPerFrame, cb.v0[2] = (float)rays, cb.v0[3] = 1.5f;
        cb.v1[0] = 1.0f / 60.0f, cb.v1[1] = (float)next, cb.v1[2] = 1.0f, cb.v1[3] = 1.0f;
        cb.v2[0] = 0.0f, cb.v2[1] = 0.3f, cb.v2[2] = (float)capacity;
        cb.v3[0] = 1.0f, cb.v3[1] = 1.0f, cb.v3[2] = (float)(f & 3);
        ctx->UpdateSubresource(vcb, 0, nullptr, &cb, 0, 0);
        next = (next + cellsPerFrame) & 0xFFFFFFu;
        if (last)
            ctx->Begin(dj), ctx->End(ts[0]);
        ctx->CSSetConstantBuffers(2, 1, &cbs[0]);
        ctx->CSSetConstantBuffers(10, 1, &cbs[1]);
        ctx->CSSetConstantBuffers(11, 1, &cbs[2]);
        ctx->CSSetConstantBuffers(12, 1, &cbs[3]);
        ctx->CSSetConstantBuffers(13, 1, &sizeCb);
        {
            ID3D11ShaderResourceView* s[6] = { depth, nrm, nullptr, alb, occS.s, occD.s };
            ID3D11UnorderedAccessView* u[3] = { index.u, pool.u, counter.u };
            ctx->CSSetShaderResources(0, 6, s);
            ctx->CSSetUnorderedAccessViews(0, 3, u, nullptr);
            ctx->CSSetShader(injectCs, nullptr, 0);
            ctx->Dispatch(((W + 1) / 2 + 7) / 8, ((H + 1) / 2 + 7) / 8, 1);
            ctx->CSSetUnorderedAccessViews(0, 3, nullU, nullptr);
            ctx->CSSetShaderResources(0, 10, nullS);
        }
        if (last)
            ctx->End(ts[1]);
        {
            ctx->CSSetShaderResources(0, 1, &occS.s);
            ctx->CSSetUnorderedAccessViews(0, 1, &blk.u, nullptr);
            ctx->CSSetShader(blocksCs, nullptr, 0);
            ctx->Dispatch((6u * 512u + 63u) / 64u, 1, 1);
            ctx->CSSetUnorderedAccessViews(0, 1, nullU, nullptr);
            ctx->CSSetShaderResources(0, 1, &occD.s);
            ctx->CSSetUnorderedAccessViews(0, 1, &blkD.u, nullptr);
            ctx->Dispatch((6u * 512u + 63u) / 64u, 1, 1);
            ctx->CSSetUnorderedAccessViews(0, 1, nullU, nullptr);
            ctx->CSSetShaderResources(0, 10, nullS);
        }
        {
            ID3D11ShaderResourceView* s[10] = { occS.s, brk.s, blk.s, nullptr, occD.s, blkD.s, counter.s, lamps.s, nullptr, sky };
            ID3D11UnorderedAccessView* u[2] = { index.u, pool.u };
            ctx->CSSetShaderResources(0, 10, s);
            ctx->CSSetSamplers(0, 1, &lin);
            ctx->CSSetUnorderedAccessViews(0, 2, u, nullptr);
            ctx->CSSetShader(updateCs, nullptr, 0);
            ctx->Dispatch((cellsPerFrame * 6u + 63u) / 64u, 1, 1);
            ctx->CSSetUnorderedAccessViews(0, 3, nullU, nullptr);
            ctx->CSSetShaderResources(0, 10, nullS);
        }
        if (last)
            ctx->End(ts[2]);
        if (f % 10 == 9)
            ctx->Flush();
    }
    if (getenv("VGI2_DEBUG"))
    {
        cb.v2[3] = 1.0f;   // the apply writes a = 10 + the level it read + that level's weight (diagnosis)
        ctx->UpdateSubresource(vcb, 0, nullptr, &cb, 0, 0);
    }
    {
        ID3D11ShaderResourceView* s[6] = { depth, nrm, index.s, pool.s, occS.s, occD.s };
        ctx->CSSetShaderResources(0, 6, s);
        ctx->CSSetUnorderedAccessViews(0, 1, &outU, nullptr);
        ctx->CSSetShader(applyCs, nullptr, 0);
        ctx->Dispatch((W + 7) / 8, (H + 7) / 8, 1);
        ctx->CSSetUnorderedAccessViews(0, 1, nullU, nullptr);
        ctx->CSSetShaderResources(0, 10, nullS);
    }
    ctx->End(ts[3]);
    ctx->End(dj);
    // read back: the output, the counter
    td.BindFlags = 0;
    td.Usage = D3D11_USAGE_STAGING;
    td.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    ID3D11Texture2D* st = nullptr;
    dev->CreateTexture2D(&td, nullptr, &st);
    ctx->CopyResource(st, outT);
    D3D11_BUFFER_DESC sbd = {};
    sbd.ByteWidth = 16;
    sbd.Usage = D3D11_USAGE_STAGING;
    sbd.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    ID3D11Buffer* cst = nullptr;
    dev->CreateBuffer(&sbd, nullptr, &cst);
    ctx->CopyResource(cst, counter.b);
    D3D11_MAPPED_SUBRESOURCE m = {};
    ctx->Map(st, 0, D3D11_MAP_READ, 0, &m);
    std::vector<float> out((size_t)W * H * 4);
    for (int y = 0; y < H; ++y)
        memcpy(&out[(size_t)y * W * 4], (const char*)m.pData + (size_t)y * m.RowPitch, (size_t)W * 16);
    ctx->Unmap(st, 0);
    ctx->Map(cst, 0, D3D11_MAP_READ, 0, &m);
    const UINT used = *(const UINT*)m.pData;
    ctx->Unmap(cst, 0);
    D3D11_QUERY_DATA_TIMESTAMP_DISJOINT dd = {};
    while (ctx->GetData(dj, &dd, sizeof(dd), 0) != S_OK)
        ;
    UINT64 t[4] = {};
    for (int i = 0; i < 4; ++i)
        while (ctx->GetData(ts[i], &t[i], sizeof(UINT64), 0) != S_OK)
            ;
    const double k = dd.Disjoint || dd.Frequency == 0 ? 0.0 : 1000.0 / (double)dd.Frequency;
    FILE* fo = fopen(outPath.c_str(), "wb");
    fwrite(out.data(), sizeof(float), out.size(), fo);
    fclose(fo);
    printf("pool cells used %u of %u; last frame: inject %.2f ms, blocks + update %.2f ms; apply %.2f ms\n", used, capacity,
           (t[1] - t[0]) * k, (t[2] - t[1]) * k, (t[3] - t[2]) * k);
    printf("DONE_VGI2_EMU\n");
    return 0;
}
