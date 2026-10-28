// Screen-space shadow emulator (ADR-0061 X0, 2026-10-23): runs the plugin's own Bend shaders (bend_setup_cs.hlsl +
// bend_sss_cs.hlsl from dist\mgsvcs_shaders, compiled as the plugin compiles them: cs_5_0, O3, the same macros) on a plugin
// snapshot's own depth and sun constants, as mgsvcs_core.cpp cs_run_bend dispatches them at Fox's sun draw: the setup builds
// Bend's dispatch list from cPSScene / cPSLight, then 8 DispatchIndirect calls write the shadow mask (cleared to 1 = lit).
// A job may read a smaller depth (the mid / far jobs of analysis/screen_shadows_design.md): the full-res depth reduced by
// `scale` (point at the block's centre as the game's half-res grid does, its nearest surface, or its farthest).
//
// Usage: sss_emu.exe <snapshot _fox folder> <out mask .bin> [scale 1] [samples 60] [thickness 0.005] [reduce 0]
//                    [shift_x 0] [shift_y 0] [repeat 1] [hard 4] [fade 8] [bilinear 0.02] [contrast 4] [lamp cPSLight file]
//   lamp (ADR-0061 X2): a lamp draw's cPSLight in the folder (cb_<eid>_PS_3.bin); the setup is compiled with BEND_POINT_LIGHT
//   and the shadows converge on that lamp instead of following the sun
//   reduce: 0 = point (block centre), 1 = nearest surface (max: reversed-Z), 2 = farthest (min)
//   shift: the full-res depth moved by whole pixels first (stability test; the mask stays in the moved frame)
//   out: float32 (H / scale) x (W / scale) mask; one line on stdout: size, light coordinate, dispatches, GPU ms (median)
// Built by tests\emu\run_sss_emu.bat; tools\sss_score.py runs it on the scored snapshots.

#define _CRT_SECURE_NO_WARNINGS
#define NOMINMAX
#include <d3d11.h>
#include <d3dcompiler.h>
#include <dxgi1_6.h>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

#pragma comment(lib, "d3d11.lib")
#pragma comment(lib, "d3dcompiler.lib")
#pragma comment(lib, "dxgi.lib")

static std::vector<char> readFile(const std::string& p)
{
    std::vector<char> d;
    FILE* f = fopen(p.c_str(), "rb");
    if (!f)
    {
        printf("missing %s\n", p.c_str());
        exit(1);
    }
    fseek(f, 0, SEEK_END);
    d.resize((size_t)ftell(f));
    fseek(f, 0, SEEK_SET);
    fread(d.data(), 1, d.size(), f);
    fclose(f);
    return d;
}

static ID3D11ComputeShader* compile(ID3D11Device* dev, const wchar_t* path, const D3D_SHADER_MACRO* ms)
{
    ID3DBlob* blob = nullptr;
    ID3DBlob* err = nullptr;
    if (FAILED(D3DCompileFromFile(path, ms, D3D_COMPILE_STANDARD_FILE_INCLUDE, "main", "cs_5_0", D3DCOMPILE_OPTIMIZATION_LEVEL3, 0,
            &blob, &err)))
    {
        printf("compile failed: %s\n", err ? (const char*)err->GetBufferPointer() : "?");
        exit(1);
    }
    ID3D11ComputeShader* cs = nullptr;
    dev->CreateComputeShader(blob->GetBufferPointer(), blob->GetBufferSize(), nullptr, &cs);
    blob->Release();
    return cs;
}

int main(int argc, char** argv)
{
    if (argc < 3)
    {
        printf("usage: sss_emu.exe <snapshot _fox folder> <out mask .bin> [scale] [samples] [thickness] [reduce] [shift_x] "
               "[shift_y] [repeat] [hard] [fade] [bilinear] [contrast]\n");
        return 1;
    }
    const std::string folder = argv[1];
    const std::string outPath = argv[2];
    auto argi = [&](int i, int d) { return argc > i ? atoi(argv[i]) : d; };
    auto argf = [&](int i, float d) { return argc > i ? (float)atof(argv[i]) : d; };
    const int scale = std::max(1, argi(3, 1));
    const int samples = argi(4, 60);
    const float thick = argf(5, 0.005f);
    const int reduce = argi(6, 0);
    const int shiftX = argi(7, 0), shiftY = argi(8, 0);
    const int repeat = std::max(1, argi(9, 1));
    const int hard = argi(10, 4), fade = argi(11, 8);
    const float bilinear = argf(12, 0.02f), contrast = argf(13, 4.0f);
    const std::string lampCb = argc > 14 ? argv[14] : "";

    // the snapshot: the depth Fox's combine reads (inDepth), the sun draw's cPSScene / cPSLight
    std::ifstream sf(folder + "\\scene.txt");
    std::string line, depthTex, sunEid, cbScene, cbLight;
    unsigned W = 0, H = 0;
    std::vector<std::string> lines;
    while (std::getline(sf, line))
    {
        lines.push_back(line);
    }
    for (const std::string& l : lines)
    {
        std::istringstream is(l);
        std::string a, b, c, d, e;
        is >> a >> b >> c >> d >> e;
        if (a == "SRV" && d == "inDepth")
        {
            depthTex = e;
        }
        if (a == "EVENT" && b == "SUN" && sunEid.empty())
        {
            sunEid = c;
        }
    }
    for (const std::string& l : lines)
    {
        std::istringstream is(l);
        std::string a, b, c, d, e, g;
        is >> a >> b >> c >> d >> e >> g;
        if (a == "CB" && b == sunEid && c == "cPSScene")
        {
            cbScene = g;
        }
        if (a == "CB" && b == sunEid && c == "cPSLight")
        {
            cbLight = g;
        }
        if (a == "TEX" && b == depthTex)
        {
            W = (unsigned)atoi(d.c_str());
            H = (unsigned)atoi(e.c_str());
        }
    }
    if (depthTex.empty() || cbScene.empty() || cbLight.empty() || W == 0)
    {
        printf("scene.txt: depth / sun constants not found\n");
        return 1;
    }
    std::vector<char> raw = readFile(folder + "\\tex_" + depthTex + ".bin");   // R32G8X24: the depth is the first float of 8 bytes
    if (raw.size() < (size_t)W * H * 8)
    {
        printf("depth file too small\n");
        return 1;
    }
    std::vector<float> full((size_t)W * H);
    for (unsigned y = 0; y < H; ++y)
    {
        for (unsigned x = 0; x < W; ++x)
        {
            const int sx = std::min(std::max((int)x - shiftX, 0), (int)W - 1);
            const int sy = std::min(std::max((int)y - shiftY, 0), (int)H - 1);
            memcpy(&full[(size_t)y * W + x], &raw[((size_t)sy * W + sx) * 8], 4);
        }
    }
    const unsigned w = W / scale, h = H / scale;
    std::vector<float> dep((size_t)w * h);
    for (unsigned y = 0; y < h; ++y)
    {
        for (unsigned x = 0; x < w; ++x)
        {
            float v;
            if (scale == 1)
            {
                v = full[(size_t)y * W + x];
            }
            else if (reduce == 0)
            {
                v = full[(size_t)(y * scale + scale / 2) * W + x * scale + scale / 2];
            }
            else
            {
                v = reduce == 1 ? 0.0f : 1.0f;
                for (int j = 0; j < scale; ++j)
                {
                    for (int i = 0; i < scale; ++i)
                    {
                        const float s = full[(size_t)(y * scale + j) * W + x * scale + i];
                        v = reduce == 1 ? std::max(v, s) : std::min(v, s);
                    }
                }
            }
            dep[(size_t)y * w + x] = v;
        }
    }
    std::vector<char> sceneCb = readFile(folder + "\\" + cbScene);
    std::vector<char> lightCb = readFile(folder + "\\" + (lampCb.empty() ? cbLight : lampCb));
    sceneCb.resize(480, 0);
    lightCb.resize(176, 0);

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
    // the plugin's shaders and macros (mgsvcs_core.cpp cs_ensure)
    const D3D_SHADER_MACRO pointMs[2] = { { "BEND_POINT_LIGHT", "1" }, { nullptr, nullptr } };
    ID3D11ComputeShader* setupCs = compile(dev, L"dist\\mgsvcs_shaders\\bend_setup_cs.hlsl", lampCb.empty() ? nullptr : pointMs);
    char d0[32], d1[32], d2[32], d3[32], d4[32], d5[32];
    _snprintf_s(d0, sizeof(d0), _TRUNCATE, "%d", samples);
    _snprintf_s(d1, sizeof(d1), _TRUNCATE, "%.5f", (double)thick);
    _snprintf_s(d2, sizeof(d2), _TRUNCATE, "%.5f", (double)bilinear);
    _snprintf_s(d3, sizeof(d3), _TRUNCATE, "%.3f", (double)contrast);
    _snprintf_s(d4, sizeof(d4), _TRUNCATE, "%d", hard);
    _snprintf_s(d5, sizeof(d5), _TRUNCATE, "%d", fade);
    D3D_SHADER_MACRO ms[7] = { { "SAMPLE_COUNT", d0 }, { "MGSVCS_BEND_THICKNESS", d1 }, { "MGSVCS_BEND_BILINEAR", d2 },
        { "MGSVCS_BEND_CONTRAST", d3 }, { "HARD_SHADOW_SAMPLES", d4 }, { "FADE_OUT_SAMPLES", d5 }, { nullptr, nullptr } };
    ID3D11ComputeShader* bendCs = compile(dev, L"dist\\mgsvcs_shaders\\bend_sss_cs.hlsl", ms);

    D3D11_TEXTURE2D_DESC td = {};
    td.Width = w;
    td.Height = h;
    td.MipLevels = 1;
    td.ArraySize = 1;
    td.Format = DXGI_FORMAT_R32_FLOAT;
    td.SampleDesc.Count = 1;
    td.Usage = D3D11_USAGE_DEFAULT;
    td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    D3D11_SUBRESOURCE_DATA init = { dep.data(), w * 4, 0 };
    ID3D11Texture2D* depthTexR = nullptr;
    dev->CreateTexture2D(&td, &init, &depthTexR);
    ID3D11ShaderResourceView* depthSrv = nullptr;
    dev->CreateShaderResourceView(depthTexR, nullptr, &depthSrv);
    td.BindFlags = D3D11_BIND_UNORDERED_ACCESS;
    ID3D11Texture2D* maskTex = nullptr;
    dev->CreateTexture2D(&td, nullptr, &maskTex);
    ID3D11UnorderedAccessView* maskUav = nullptr;
    dev->CreateUnorderedAccessView(maskTex, nullptr, &maskUav);

    D3D11_BUFFER_DESC bd = {};
    bd.ByteWidth = 8 * 12;
    bd.Usage = D3D11_USAGE_DEFAULT;
    bd.BindFlags = D3D11_BIND_UNORDERED_ACCESS;
    bd.MiscFlags = D3D11_RESOURCE_MISC_DRAWINDIRECT_ARGS | D3D11_RESOURCE_MISC_BUFFER_ALLOW_RAW_VIEWS;
    ID3D11Buffer* args = nullptr;
    dev->CreateBuffer(&bd, nullptr, &args);
    D3D11_UNORDERED_ACCESS_VIEW_DESC ud = {};
    ud.Format = DXGI_FORMAT_R32_TYPELESS;
    ud.ViewDimension = D3D11_UAV_DIMENSION_BUFFER;
    ud.Buffer.NumElements = 8 * 3;
    ud.Buffer.Flags = D3D11_BUFFER_UAV_FLAG_RAW;
    ID3D11UnorderedAccessView* argsUav = nullptr;
    dev->CreateUnorderedAccessView(args, &ud, &argsUav);
    bd.ByteWidth = 9 * 16;
    bd.BindFlags = D3D11_BIND_UNORDERED_ACCESS | D3D11_BIND_SHADER_RESOURCE;
    bd.MiscFlags = D3D11_RESOURCE_MISC_BUFFER_STRUCTURED;
    bd.StructureByteStride = 16;
    ID3D11Buffer* data = nullptr;
    dev->CreateBuffer(&bd, nullptr, &data);
    ID3D11UnorderedAccessView* dataUav = nullptr;
    dev->CreateUnorderedAccessView(data, nullptr, &dataUav);
    D3D11_SHADER_RESOURCE_VIEW_DESC sd = {};
    sd.Format = DXGI_FORMAT_UNKNOWN;
    sd.ViewDimension = D3D11_SRV_DIMENSION_BUFFER;
    sd.Buffer.NumElements = 9;
    ID3D11ShaderResourceView* dataSrv = nullptr;
    dev->CreateShaderResourceView(data, &sd, &dataSrv);
    auto cbuf = [&](const void* p, UINT bytes) {
        D3D11_BUFFER_DESC c = {};
        c.ByteWidth = (bytes + 15) & ~15u;
        c.Usage = D3D11_USAGE_DEFAULT;
        c.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
        std::vector<char> tmp(c.ByteWidth, 0);
        memcpy(tmp.data(), p, bytes);
        D3D11_SUBRESOURCE_DATA s = { tmp.data(), 0, 0 };
        ID3D11Buffer* b = nullptr;
        dev->CreateBuffer(&c, &s, &b);
        return b;
    };
    ID3D11Buffer* foxCb[2] = { cbuf(sceneCb.data(), 480), cbuf(lightCb.data(), 176) };
    const float setup[8] = { (float)w, (float)h, 0.0f, 0.0f, 1.0f, 1.0f, 1.0f, 0.0f };   // [contact_shadows] light_axis 1 1 1
    ID3D11Buffer* setupCb = cbuf(setup, 32);
    ID3D11Buffer* indexCb[8];
    for (int i = 0; i < 8; ++i)
    {
        const int v[4] = { i, 0, 0, 0 };
        indexCb[i] = cbuf(v, 16);
    }
    D3D11_SAMPLER_DESC smp = {};
    smp.Filter = D3D11_FILTER_MIN_MAG_MIP_POINT;
    smp.AddressU = smp.AddressV = smp.AddressW = D3D11_TEXTURE_ADDRESS_BORDER;
    smp.MaxLOD = D3D11_FLOAT32_MAX;
    ID3D11SamplerState* border = nullptr;
    dev->CreateSamplerState(&smp, &border);

    D3D11_QUERY_DESC qd = { D3D11_QUERY_TIMESTAMP, 0 };
    D3D11_QUERY_DESC qdd = { D3D11_QUERY_TIMESTAMP_DISJOINT, 0 };
    ID3D11Query* q0 = nullptr;
    ID3D11Query* q1 = nullptr;
    ID3D11Query* qj = nullptr;
    dev->CreateQuery(&qd, &q0);
    dev->CreateQuery(&qd, &q1);
    dev->CreateQuery(&qdd, &qj);
    std::vector<double> times;
    const FLOAT one[4] = { 1.0f, 1.0f, 1.0f, 1.0f };
    for (int r = 0; r < repeat + 2; ++r)   // two warm-up runs
    {
        ctx->Begin(qj);
        ctx->End(q0);
        ctx->CSSetShader(setupCs, nullptr, 0);
        ctx->CSSetConstantBuffers(2, 2, foxCb);
        ctx->CSSetConstantBuffers(13, 1, &setupCb);
        ID3D11UnorderedAccessView* u[2] = { argsUav, dataUav };
        ctx->CSSetUnorderedAccessViews(0, 2, u, nullptr);
        ctx->Dispatch(1, 1, 1);
        ctx->ClearUnorderedAccessViewFloat(maskUav, one);
        ID3D11UnorderedAccessView* u2[2] = { maskUav, nullptr };
        ctx->CSSetUnorderedAccessViews(0, 2, u2, nullptr);
        ID3D11ShaderResourceView* s[2] = { depthSrv, dataSrv };
        ctx->CSSetShaderResources(0, 2, s);
        ctx->CSSetSamplers(0, 1, &border);
        ctx->CSSetShader(bendCs, nullptr, 0);
        for (UINT i = 0; i < 8; ++i)
        {
            ctx->CSSetConstantBuffers(12, 1, &indexCb[i]);
            ctx->DispatchIndirect(args, i * 12);
        }
        ID3D11UnorderedAccessView* nu[2] = { nullptr, nullptr };
        ID3D11ShaderResourceView* ns[2] = { nullptr, nullptr };
        ctx->CSSetUnorderedAccessViews(0, 2, nu, nullptr);
        ctx->CSSetShaderResources(0, 2, ns);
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
        if (r >= 2 && !dj.Disjoint)
        {
            times.push_back((double)(t1 - t0) * 1000.0 / (double)dj.Frequency);
        }
    }
    std::sort(times.begin(), times.end());
    const double med = times.empty() ? 0.0 : times[times.size() / 2];

    // read back: the mask, the light coordinate, the dispatch sizes
    td.BindFlags = 0;
    td.Usage = D3D11_USAGE_STAGING;
    td.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    ID3D11Texture2D* st = nullptr;
    dev->CreateTexture2D(&td, nullptr, &st);
    ctx->CopyResource(st, maskTex);
    std::vector<float> mask((size_t)w * h);
    D3D11_MAPPED_SUBRESOURCE m = {};
    ctx->Map(st, 0, D3D11_MAP_READ, 0, &m);
    for (unsigned y = 0; y < h; ++y)
    {
        memcpy(&mask[(size_t)y * w], (const char*)m.pData + (size_t)y * m.RowPitch, (size_t)w * 4);
    }
    ctx->Unmap(st, 0);
    auto readBuf = [&](ID3D11Buffer* b, UINT bytes, void* out) {
        D3D11_BUFFER_DESC c = {};
        c.ByteWidth = bytes;
        c.Usage = D3D11_USAGE_STAGING;
        c.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        ID3D11Buffer* s = nullptr;
        dev->CreateBuffer(&c, nullptr, &s);
        ctx->CopyResource(s, b);
        D3D11_MAPPED_SUBRESOURCE mm = {};
        ctx->Map(s, 0, D3D11_MAP_READ, 0, &mm);
        memcpy(out, mm.pData, bytes);
        ctx->Unmap(s, 0);
        s->Release();
    };
    float dd[36];
    unsigned aa[24];
    readBuf(data, 9 * 16, dd);
    readBuf(args, 8 * 12, aa);
    unsigned groups = 0;
    for (int i = 0; i < 8; ++i)
    {
        groups += aa[i * 3 + 1] * aa[i * 3 + 2];
    }
    FILE* fo = fopen(outPath.c_str(), "wb");
    if (!fo)
    {
        printf("cannot write %s\n", outPath.c_str());
        return 1;
    }
    fwrite(mask.data(), 4, mask.size(), fo);
    fclose(fo);
    double lit = 0.0;
    for (float v : mask)
    {
        lit += v;
    }
    printf("SSS %ux%u scale %d samples %d thick %.4f reduce %d shift %d,%d | light (%.1f, %.1f, %.3f, %.0f) | %u groups | "
           "GPU %.3f ms (median of %zu) | mean mask %.4f\n", w, h, scale, samples, (double)thick, reduce, shiftX, shiftY,
        (double)dd[32], (double)dd[33], (double)dd[34], (double)dd[35], groups, med, times.size(), lit / (double)mask.size());
    return 0;
}
