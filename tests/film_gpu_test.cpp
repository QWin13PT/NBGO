// Offline GPU test of the film print (ADR-0047): runs the game's own shaders on a hardware D3D11 device over the grade
// inputs dumped from a capture (tools/rdc_find_post.py), with the LUT and tables baked by the plugin's C++ model.
//   1. film_meter_cs.hlsl on the grade input -> the print timing the game would use (no easing: reset).
//   2. 47d41359f6b415ce-ps_replace.hlsl with MGSVCS_FILM = 1 (Fox's slots, sRGB bloom view as in the game) -> output.
// Output: <out>/film_gpu_<capture>.rgba (u32 w, u32 h, RGBA8) and <out>/film_gpu_<capture>.timing (stops).
// Build + run + compare with the Python reference: tests\run_film_gpu_test.bat
#define _CRT_SECURE_NO_WARNINGS
#include <d3d11.h>
#include <d3dcompiler.h>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>
#include <windows.h>

#include "../src/plugin/mgsvcs_film_model.h"

#pragma comment(lib, "d3d11.lib")
#pragma comment(lib, "d3dcompiler.lib")

static ID3D11Device* g_dev = nullptr;
static ID3D11DeviceContext* g_ctx = nullptr;

static std::vector<unsigned char> read_file(const std::string& path)
{
    std::vector<unsigned char> d;
    FILE* f = fopen(path.c_str(), "rb");
    if (!f)
    {
        return d;
    }
    fseek(f, 0, SEEK_END);
    d.resize((size_t)ftell(f));
    fseek(f, 0, SEEK_SET);
    size_t got = fread(d.data(), 1, d.size(), f);
    d.resize(got);
    fclose(f);
    return d;
}

static ID3DBlob* compile(const char* file, const char* target, const D3D_SHADER_MACRO* macros)
{
    std::vector<unsigned char> src = read_file(file);
    if (src.empty())
    {
        printf("missing %s\n", file);
        return nullptr;
    }
    ID3DBlob* blob = nullptr;
    ID3DBlob* err = nullptr;
    if (FAILED(D3DCompile(src.data(), src.size(), file, macros, D3D_COMPILE_STANDARD_FILE_INCLUDE, "main", target,
            D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &blob, &err)))
    {
        printf("compile failed %s\n%s\n", file, err ? (const char*)err->GetBufferPointer() : "");
        return nullptr;
    }
    return blob;
}

static ID3D11ShaderResourceView* tex2d(UINT w, UINT h, DXGI_FORMAT res, DXGI_FORMAT view, const void* data, UINT pitch)
{
    D3D11_TEXTURE2D_DESC d = {};
    d.Width = w;
    d.Height = h;
    d.MipLevels = d.ArraySize = 1;
    d.Format = res;
    d.SampleDesc.Count = 1;
    d.Usage = D3D11_USAGE_DEFAULT;
    d.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    D3D11_SUBRESOURCE_DATA s = { data, pitch, 0 };
    ID3D11Texture2D* t = nullptr;
    ID3D11ShaderResourceView* v = nullptr;
    if (FAILED(g_dev->CreateTexture2D(&d, &s, &t)))
    {
        return nullptr;
    }
    D3D11_SHADER_RESOURCE_VIEW_DESC sd = {};
    sd.Format = view;
    sd.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
    sd.Texture2D.MipLevels = 1;
    g_dev->CreateShaderResourceView(t, &sd, &v);
    t->Release();
    return v;
}

int main(int argc, char** argv)
{
    if (argc < 4)
    {
        printf("usage: film_gpu_test <raw dir> <capture> <out dir>\n");
        return 1;
    }
    std::string raw = argv[1], cap = argv[2], out = argv[3];
    std::vector<unsigned char> img = read_file(raw + "/post_" + cap + "_image.bin");
    std::vector<unsigned char> bloom = read_file(raw + "/post_" + cap + "_bloom.bin");
    std::vector<unsigned char> strip = read_file(raw + "/post_" + cap + "_lutstrip.bin");
    const UINT W = 1920, H = 1080;
    if (img.size() != W * H * 4 || bloom.size() != 480 * 270 * 4 || strip.size() != 256 * 16 * 4)
    {
        printf("missing or wrong-size dumps for %s\n", cap.c_str());
        return 1;
    }
    D3D_FEATURE_LEVEL fl = D3D_FEATURE_LEVEL_11_0;
    if (FAILED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, &fl, 1, D3D11_SDK_VERSION, &g_dev, nullptr,
            &g_ctx)))
    {
        printf("no D3D11 device\n");
        return 1;
    }

    // The plugin's bake: defaults, Fox's curve (the captures are vanilla).
    FilmParams p;
    film_defaults(&p);
    static FilmModel m;
    film_init(&m, &p);
    const int n = 65, tn = 1024;
    std::vector<unsigned short> lut((size_t)n * n * n * 4);
    film_build_lut(&m, n, lut.data(), 0, n);
    std::vector<float> tab(3 * tn);
    FilmGameCurve gc = { 0, 1.0, 1.0, 0.22, 0.4, 1.33, 0.0 };
    film_build_tables(&m, &gc, tn, tab.data(), tab.data() + tn, tab.data() + 2 * tn);

    D3D11_TEXTURE3D_DESC t3 = {};
    t3.Width = t3.Height = t3.Depth = n;
    t3.MipLevels = 1;
    t3.Format = DXGI_FORMAT_R16G16B16A16_UNORM;
    t3.Usage = D3D11_USAGE_DEFAULT;
    t3.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    D3D11_SUBRESOURCE_DATA s3 = { lut.data(), (UINT)n * 8, (UINT)(n * n * 8) };
    ID3D11Texture3D* lutTex = nullptr;
    ID3D11ShaderResourceView* lutSrv = nullptr;
    g_dev->CreateTexture3D(&t3, &s3, &lutTex);
    g_dev->CreateShaderResourceView(lutTex, nullptr, &lutSrv);
    ID3D11ShaderResourceView* tabSrv = tex2d(tn, 3, DXGI_FORMAT_R32_FLOAT, DXGI_FORMAT_R32_FLOAT, tab.data(), tn * 4);
    ID3D11ShaderResourceView* imgSrv = tex2d(W, H, DXGI_FORMAT_B8G8R8A8_TYPELESS, DXGI_FORMAT_B8G8R8A8_UNORM, img.data(), W * 4);
    ID3D11ShaderResourceView* bloomSrv = tex2d(480, 270, DXGI_FORMAT_B8G8R8A8_TYPELESS, DXGI_FORMAT_B8G8R8A8_UNORM_SRGB,
        bloom.data(), 480 * 4);
    ID3D11ShaderResourceView* stripSrv = tex2d(256, 16, DXGI_FORMAT_B8G8R8A8_TYPELESS, DXGI_FORMAT_B8G8R8A8_UNORM,
        strip.data(), 256 * 4);

    // 1. the meter
    D3D11_TEXTURE2D_DESC sd = {};
    sd.Width = sd.Height = 1;
    sd.MipLevels = sd.ArraySize = 1;
    sd.Format = DXGI_FORMAT_R32G32B32A32_FLOAT;
    sd.SampleDesc.Count = 1;
    sd.Usage = D3D11_USAGE_DEFAULT;
    sd.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS;
    ID3D11Texture2D* stateTex = nullptr;
    ID3D11ShaderResourceView* stateSrv = nullptr;
    ID3D11UnorderedAccessView* stateUav = nullptr;
    g_dev->CreateTexture2D(&sd, nullptr, &stateTex);
    g_dev->CreateShaderResourceView(stateTex, nullptr, &stateSrv);
    g_dev->CreateUnorderedAccessView(stateTex, nullptr, &stateUav);
    D3D11_BUFFER_DESC bd = {};
    bd.ByteWidth = 32;
    bd.Usage = D3D11_USAGE_DEFAULT;
    bd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    float mp[8] = { 1.0f, 0.04f, (float)tn, (float)kFilmCubeMin, (float)(kFilmCubeMax - kFilmCubeMin), (float)W, (float)H, 1.0f };
    D3D11_SUBRESOURCE_DATA mpd = { mp, 0, 0 };
    ID3D11Buffer* meterCb = nullptr;
    g_dev->CreateBuffer(&bd, &mpd, &meterCb);
    ID3DBlob* csb = compile("src/shaders/custom/film_meter_cs.hlsl", "cs_5_0", nullptr);
    if (!csb)
    {
        return 1;
    }
    ID3D11ComputeShader* cs = nullptr;
    g_dev->CreateComputeShader(csb->GetBufferPointer(), csb->GetBufferSize(), nullptr, &cs);
    ID3D11ShaderResourceView* csSrv[2] = { imgSrv, tabSrv };
    g_ctx->CSSetShader(cs, nullptr, 0);
    g_ctx->CSSetShaderResources(0, 2, csSrv);
    g_ctx->CSSetUnorderedAccessViews(0, 1, &stateUav, nullptr);
    g_ctx->CSSetConstantBuffers(0, 1, &meterCb);
    g_ctx->Dispatch(1, 1, 1);
    ID3D11UnorderedAccessView* nullUav = nullptr;
    g_ctx->CSSetUnorderedAccessViews(0, 1, &nullUav, nullptr);
    {
        D3D11_TEXTURE2D_DESC rd = sd;
        rd.Usage = D3D11_USAGE_STAGING;
        rd.BindFlags = 0;
        rd.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        ID3D11Texture2D* st = nullptr;
        g_dev->CreateTexture2D(&rd, nullptr, &st);
        g_ctx->CopyResource(st, stateTex);
        D3D11_MAPPED_SUBRESOURCE ms;
        g_ctx->Map(st, 0, D3D11_MAP_READ, 0, &ms);
        const float* v = (const float*)ms.pData;
        printf("timing %.4f log2avg %.4f target %.4f\n", v[0], v[2], v[3]);
        FILE* tf = fopen((out + "/film_gpu_" + cap + ".timing").c_str(), "w");
        if (tf)
        {
            fprintf(tf, "%.6f %.6f\n", v[0], v[2]);
            fclose(tf);
        }
        g_ctx->Unmap(st, 0);
        st->Release();
    }

    // 2. the grade copy, film variant, at Fox's slots
    D3D_SHADER_MACRO macros[] = { { "MGSVCS_IMAGE_SLOT", "0" }, { "MGSVCS_BLOOM_SLOT", "7" }, { "MGSVCS_LUT_SLOT", "6" },
        { "MGSVCS_SAMPLER_SLOT", "11" }, { "MGSVCS_GRADE_DITHER", "0" }, { "MGSVCS_FILM", "1" }, { nullptr, nullptr } };
    ID3DBlob* psb = compile("src/shaders/replacements/47d41359f6b415ce-ps_replace.hlsl", "ps_5_0", macros);
    static const char kVs[] = "float4 main(uint vid : SV_VertexID) : SV_Position { float2 uv = float2((vid << 1) & 2, vid & 2);"
        " return float4(uv * float2(2.0, -2.0) + float2(-1.0, 1.0), 0.0, 1.0); }";
    ID3DBlob* vsb = nullptr;
    ID3DBlob* err = nullptr;
    D3DCompile(kVs, sizeof(kVs) - 1, "vs", nullptr, nullptr, "main", "vs_5_0", 0, 0, &vsb, &err);
    if (!psb || !vsb)
    {
        return 1;
    }
    ID3D11PixelShader* ps = nullptr;
    ID3D11VertexShader* vs = nullptr;
    g_dev->CreatePixelShader(psb->GetBufferPointer(), psb->GetBufferSize(), nullptr, &ps);
    g_dev->CreateVertexShader(vsb->GetBufferPointer(), vsb->GetBufferSize(), nullptr, &vs);
    float fp[12] = { 1.0f, 0.0f, 0.0f, (float)n, (float)kFilmCubeMin, (float)(kFilmCubeMax - kFilmCubeMin), (float)tn, 1.0f,
        0.0f, 0.0f, 0.0f, 0.0f };   // halation 0: the colour path only (the reference compares without it)
    D3D11_SUBRESOURCE_DATA fpd = { fp, 0, 0 };
    D3D11_BUFFER_DESC bd48 = bd;
    bd48.ByteWidth = 48;
    ID3D11Buffer* filmCb = nullptr;
    g_dev->CreateBuffer(&bd48, &fpd, &filmCb);
    D3D11_SAMPLER_DESC smp = {};
    smp.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
    smp.AddressU = smp.AddressV = smp.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
    smp.MaxLOD = D3D11_FLOAT32_MAX;
    ID3D11SamplerState* lin = nullptr;
    g_dev->CreateSamplerState(&smp, &lin);
    D3D11_TEXTURE2D_DESC od = {};
    od.Width = W;
    od.Height = H;
    od.MipLevels = od.ArraySize = 1;
    od.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    od.SampleDesc.Count = 1;
    od.Usage = D3D11_USAGE_DEFAULT;
    od.BindFlags = D3D11_BIND_RENDER_TARGET;
    ID3D11Texture2D* ot = nullptr;
    ID3D11RenderTargetView* rtv = nullptr;
    g_dev->CreateTexture2D(&od, nullptr, &ot);
    g_dev->CreateRenderTargetView(ot, nullptr, &rtv);
    ID3D11ShaderResourceView* t0[1] = { imgSrv };
    g_ctx->PSSetShaderResources(0, 1, t0);
    g_ctx->PSSetShaderResources(6, 1, &stripSrv);
    g_ctx->PSSetShaderResources(7, 1, &bloomSrv);
    ID3D11ShaderResourceView* hi[3] = { lutSrv, tabSrv, stateSrv };
    g_ctx->PSSetShaderResources(20, 3, hi);
    g_ctx->PSSetConstantBuffers(12, 1, &filmCb);
    g_ctx->PSSetSamplers(11, 1, &lin);
    g_ctx->VSSetShader(vs, nullptr, 0);
    g_ctx->PSSetShader(ps, nullptr, 0);
    g_ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    g_ctx->OMSetRenderTargets(1, &rtv, nullptr);
    D3D11_VIEWPORT vp = { 0, 0, (float)W, (float)H, 0, 1 };
    g_ctx->RSSetViewports(1, &vp);
    g_ctx->Draw(3, 0);
    auto save = [&](ID3D11Texture2D* tex, const std::string& name) {
        D3D11_TEXTURE2D_DESC rd = od;
        rd.Usage = D3D11_USAGE_STAGING;
        rd.BindFlags = 0;
        rd.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        ID3D11Texture2D* st = nullptr;
        g_dev->CreateTexture2D(&rd, nullptr, &st);
        g_ctx->CopyResource(st, tex);
        D3D11_MAPPED_SUBRESOURCE ms;
        g_ctx->Map(st, 0, D3D11_MAP_READ, 0, &ms);
        std::string path = out + "/" + name + "_" + cap + ".rgba";
        FILE* f = fopen(path.c_str(), "wb");
        fwrite(&W, 4, 1, f);
        fwrite(&H, 4, 1, f);
        for (UINT y = 0; y < H; ++y)
        {
            fwrite((const unsigned char*)ms.pData + (size_t)y * ms.RowPitch, 1, W * 4, f);
        }
        fclose(f);
        g_ctx->Unmap(st, 0);
        st->Release();
        printf("wrote %s\n", path.c_str());
    };
    save(ot, "film_gpu");

    // 2b. the E3 2013 filter (g_film2.y = 1) at full intensity, then back to the film print for the next steps
    fp[9] = 1.0f;
    g_ctx->UpdateSubresource(filmCb, 0, nullptr, fp, 0, 0);
    g_ctx->Draw(3, 0);
    save(ot, "film_gpu_e3");
    fp[9] = 0.0f;
    g_ctx->UpdateSubresource(filmCb, 0, nullptr, fp, 0, 0);

    // 3. halation (F2): film_hal_cs.hlsl down + two blurs at the plugin's defaults, then the grade again with it
    const UINT qw = (W + 3) / 4, qh = (H + 3) / 4;
    D3D11_TEXTURE2D_DESC hd = {};
    hd.Width = qw;
    hd.Height = qh;
    hd.MipLevels = hd.ArraySize = 1;
    hd.Format = DXGI_FORMAT_R16_FLOAT;
    hd.SampleDesc.Count = 1;
    hd.Usage = D3D11_USAGE_DEFAULT;
    hd.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS;
    ID3D11Texture2D* ht[2] = {};
    ID3D11ShaderResourceView* hs[2] = {};
    ID3D11UnorderedAccessView* hu[2] = {};
    for (int i = 0; i < 2; ++i)
    {
        g_dev->CreateTexture2D(&hd, nullptr, &ht[i]);
        g_dev->CreateShaderResourceView(ht[i], nullptr, &hs[i]);
        g_dev->CreateUnorderedAccessView(ht[i], nullptr, &hu[i]);
    }
    D3D_SHADER_MACRO down[] = { { "FILM_HAL_DOWN", "1" }, { nullptr, nullptr } };
    ID3DBlob* hdb = compile("src/shaders/custom/film_hal_cs.hlsl", "cs_5_0", down);
    ID3DBlob* hbb = compile("src/shaders/custom/film_hal_cs.hlsl", "cs_5_0", nullptr);
    if (!hdb || !hbb)
    {
        return 1;
    }
    ID3D11ComputeShader* hdc = nullptr;
    ID3D11ComputeShader* hbc = nullptr;
    g_dev->CreateComputeShader(hdb->GetBufferPointer(), hdb->GetBufferSize(), nullptr, &hdc);
    g_dev->CreateComputeShader(hbb->GetBufferPointer(), hbb->GetBufferSize(), nullptr, &hbc);
    ID3D11Buffer* hcb = nullptr;
    g_dev->CreateBuffer(&bd, nullptr, &hcb);
    const float sigma = 18.0f * 0.5f * (float)H / 1080.0f / 4.0f;
    const float radius = ceilf(3.0f * sigma);
    auto run = [&](ID3D11ComputeShader* c, ID3D11ShaderResourceView* s0, ID3D11ShaderResourceView* s1,
                   ID3D11UnorderedAccessView* u, const float* prm) {
        g_ctx->UpdateSubresource(hcb, 0, nullptr, prm, 0, 0);
        ID3D11ShaderResourceView* sv[2] = { s0, s1 };
        ID3D11ShaderResourceView* nv[2] = {};
        g_ctx->CSSetShader(c, nullptr, 0);
        g_ctx->CSSetShaderResources(0, 2, sv);
        g_ctx->CSSetUnorderedAccessViews(0, 1, &u, nullptr);
        g_ctx->CSSetConstantBuffers(0, 1, &hcb);
        g_ctx->Dispatch((qw + 7) / 8, (qh + 7) / 8, 1);
        g_ctx->CSSetUnorderedAccessViews(0, 1, &nullUav, nullptr);
        g_ctx->CSSetShaderResources(0, 2, nv);
    };
    float p0[8] = { (float)W, (float)H, (float)tn, 0, (float)qw, (float)qh, 0, 0 };
    float p1[8] = { 1, 0, radius, sigma, (float)qw, (float)qh, 0, 0 };
    float p2[8] = { 0, 1, radius, sigma, (float)qw, (float)qh, 0, 0 };
    run(hdc, imgSrv, tabSrv, hu[0], p0);
    run(hbc, hs[0], nullptr, hu[1], p1);
    run(hbc, hs[1], nullptr, hu[0], p2);
    fp[8] = 0.015f;
    g_ctx->UpdateSubresource(filmCb, 0, nullptr, fp, 0, 0);
    g_ctx->PSSetShaderResources(23, 1, &hs[0]);
    g_ctx->PSSetShader(ps, nullptr, 0);
    g_ctx->OMSetRenderTargets(1, &rtv, nullptr);
    g_ctx->Draw(3, 0);
    save(ot, "film_gpu_hal");

    // 4. grain (F3): film_grain_ps.hlsl over a copy of the halation result, plugin defaults at this width
    D3D11_TEXTURE2D_DESC cd = od;
    cd.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    ID3D11Texture2D* copy = nullptr;
    ID3D11ShaderResourceView* copySrv = nullptr;
    g_dev->CreateTexture2D(&cd, nullptr, &copy);
    g_dev->CreateShaderResourceView(copy, nullptr, &copySrv);
    g_ctx->OMSetRenderTargets(0, nullptr, nullptr);
    g_ctx->CopyResource(copy, ot);
    D3D_SHADER_MACRO gvs[] = { { "FILM_GRAIN_VS", "1" }, { nullptr, nullptr } };
    ID3DBlob* gpb = compile("src/shaders/custom/film_grain_ps.hlsl", "ps_5_0", nullptr);
    ID3DBlob* gvb = compile("src/shaders/custom/film_grain_ps.hlsl", "vs_5_0", gvs);
    if (!gpb || !gvb)
    {
        return 1;
    }
    ID3D11PixelShader* gps = nullptr;
    ID3D11VertexShader* gvsh = nullptr;
    g_dev->CreatePixelShader(gpb->GetBufferPointer(), gpb->GetBufferSize(), nullptr, &gps);
    g_dev->CreateVertexShader(gvb->GetBufferPointer(), gvb->GetBufferSize(), nullptr, &gvsh);
    float gp[8] = { 0.0045f * 48.0f * (float)W / 22000.0f, 0.4f, 0.0f, 0.0f, (float)tn, 0.25f, 0.0f, 0.0f };
    UINT seed = 12345u;
    memcpy(&gp[2], &seed, 4);
    ID3D11Buffer* gcb = nullptr;
    D3D11_SUBRESOURCE_DATA gpd = { gp, 0, 0 };
    g_dev->CreateBuffer(&bd, &gpd, &gcb);
    ID3D11ShaderResourceView* gsv[2] = { copySrv, tabSrv };
    g_ctx->VSSetShader(gvsh, nullptr, 0);
    g_ctx->PSSetShader(gps, nullptr, 0);
    g_ctx->PSSetShaderResources(0, 2, gsv);
    g_ctx->PSSetConstantBuffers(0, 1, &gcb);
    g_ctx->OMSetRenderTargets(1, &rtv, nullptr);
    g_ctx->Draw(3, 0);
    save(ot, "film_gpu_grain");
    return 0;
}
