// Offline preview of the volumetric clouds (atmosphere stage 5, C1): runs the same shaders the game will run, on a hardware
// D3D11 device outside the game:
//   atmo_sky_cs.hlsl passes 1-3 (transmittance, multiple scattering, sky view) for the shot's sun,
//   cloud_noise_cs.hlsl (base 128^3, detail 32^3, weather map 512^2, once),
//   cloud_march_cs.hlsl pass 0 (sky light for the clouds) + pass 1 (the march),
//   tests/cloud_preview_cs.hlsl (sky + sun + ground with cloud shadows, tone-mapped) -> raw BGRA -> tests/cloud_preview.py -> PNG.
// Shots: weather (Fox's ids clear / cloudy / rain ...) x sun x camera, chosen to judge the RDR2 look (human 2026-10-13).
// Build + run: tests\run_cloud_preview.bat [shot name filter]
#include <d3d11.h>
#include <d3dcompiler.h>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#pragma comment(lib, "d3d11.lib")
#pragma comment(lib, "d3dcompiler.lib")

#include "../src/plugin/mgsvcs_bluenoise.h"

static ID3D11Device* g_dev = nullptr;
static ID3D11DeviceContext* g_ctx = nullptr;
static const UINT W = 1280, H = 720;
static const float kPi = 3.14159265f;

struct V3 { float x, y, z; };
static V3 Mk(float x, float y, float z) { return { x, y, z }; }
static V3 Cross(V3 a, V3 b) { return { a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x }; }
static V3 Norm(V3 a) { float l = sqrtf(a.x * a.x + a.y * a.y + a.z * a.z); return { a.x / l, a.y / l, a.z / l }; }
static V3 Dir(float azDeg, float elDeg)   // azimuth from +z toward +x, elevation above the horizon
{
    float a = azDeg * kPi / 180.0f, e = elDeg * kPi / 180.0f;
    return { cosf(e) * sinf(a), sinf(e), cosf(e) * cosf(a) };
}

// includes: next to the including file first, then src\shaders\common (as the plugin resolves them)
struct Inc : ID3DInclude
{
    std::vector<std::string> dirs;
    HRESULT __stdcall Open(D3D_INCLUDE_TYPE, LPCSTR name, LPCVOID parent, LPCVOID* data, UINT* bytes) override
    {
        const char* roots[] = { "src/shaders/custom/", "src/shaders/common/", "tests/" };
        for (const char* r : roots)
        {
            std::string path = std::string(r) + name;
            FILE* f = nullptr;
            if (fopen_s(&f, path.c_str(), "rb") == 0 && f)
            {
                fseek(f, 0, SEEK_END);
                long n = ftell(f);
                fseek(f, 0, SEEK_SET);
                char* buf = new char[n];
                fread(buf, 1, n, f);
                fclose(f);
                *data = buf;
                *bytes = (UINT)n;
                return S_OK;
            }
        }
        return E_FAIL;
    }
    HRESULT __stdcall Close(LPCVOID data) override
    {
        delete[] (const char*)data;
        return S_OK;
    }
};
static Inc g_inc;

static ID3D11ComputeShader* Cs(const wchar_t* path, const char* def, const char* val, const char* def2 = nullptr, const char* val2 = nullptr)
{
    D3D_SHADER_MACRO m[3] = { { def, val }, { def2, val2 }, { nullptr, nullptr } };
    ID3DBlob* b = nullptr;
    ID3DBlob* e = nullptr;
    if (FAILED(D3DCompileFromFile(path, def ? m : nullptr, &g_inc, "main", "cs_5_0",
            D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &b, &e)))
    {
        printf("compile failed %ls %s=%s\n%s\n", path, def ? def : "", val ? val : "", e ? (const char*)e->GetBufferPointer() : "");
        exit(1);
    }
    ID3D11ComputeShader* cs = nullptr;
    g_dev->CreateComputeShader(b->GetBufferPointer(), b->GetBufferSize(), nullptr, &cs);
    b->Release();
    return cs;
}

struct Tex { ID3D11Resource* res; ID3D11ShaderResourceView* srv; ID3D11UnorderedAccessView* uav; };

static Tex Tex2(UINT w, UINT h, DXGI_FORMAT fmt)
{
    Tex t = {};
    D3D11_TEXTURE2D_DESC d = {};
    d.Width = w; d.Height = h; d.MipLevels = 1; d.ArraySize = 1; d.Format = fmt; d.SampleDesc.Count = 1;
    d.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS;
    ID3D11Texture2D* p = nullptr;
    g_dev->CreateTexture2D(&d, nullptr, &p);
    t.res = p;
    g_dev->CreateShaderResourceView(p, nullptr, &t.srv);
    g_dev->CreateUnorderedAccessView(p, nullptr, &t.uav);
    return t;
}

static Tex Tex3(UINT n, DXGI_FORMAT fmt)
{
    // with its mip chain (GenerateMips after the noise pass): the clouds' g_cStab.w reads coarser levels far away
    Tex t = {};
    D3D11_TEXTURE3D_DESC d = {};
    d.Width = n; d.Height = n; d.Depth = n; d.MipLevels = 0; d.Format = fmt;
    d.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS | D3D11_BIND_RENDER_TARGET;
    d.MiscFlags = D3D11_RESOURCE_MISC_GENERATE_MIPS;
    ID3D11Texture3D* p = nullptr;
    g_dev->CreateTexture3D(&d, nullptr, &p);
    t.res = p;
    g_dev->CreateShaderResourceView(p, nullptr, &t.srv);
    g_dev->CreateUnorderedAccessView(p, nullptr, &t.uav);
    return t;
}

static Tex Structured(UINT count, const float* init)
{
    Tex t = {};
    D3D11_BUFFER_DESC d = {};
    d.ByteWidth = count * 16; d.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS;
    d.MiscFlags = D3D11_RESOURCE_MISC_BUFFER_STRUCTURED; d.StructureByteStride = 16;
    D3D11_SUBRESOURCE_DATA sd = { init, 0, 0 };
    ID3D11Buffer* p = nullptr;
    g_dev->CreateBuffer(&d, init ? &sd : nullptr, &p);
    t.res = p;
    g_dev->CreateShaderResourceView(p, nullptr, &t.srv);
    g_dev->CreateUnorderedAccessView(p, nullptr, &t.uav);
    return t;
}

static ID3D11Buffer* Cb(UINT bytes)
{
    D3D11_BUFFER_DESC d = {};
    d.ByteWidth = bytes; d.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    ID3D11Buffer* b = nullptr;
    g_dev->CreateBuffer(&d, nullptr, &b);
    return b;
}

static void Unbind()
{
    ID3D11UnorderedAccessView* nu[2] = {};
    ID3D11ShaderResourceView* ns[32] = {};
    g_ctx->CSSetUnorderedAccessViews(0, 2, nu, nullptr);
    g_ctx->CSSetShaderResources(0, 32, ns);
}

// Fox weather ids 0 clear, 1 cloudy, 2 rain, 3 sandstorm, 4 fog -> cloud weather (coverage, type, wetness, cirrus) + haze
// (the game's values per weather now live in one table, g_atmoWx in mgsvcs_lightmodel.h)
struct Wx { float cov, type, wet, cirrus, haze, base, sheet, sheetAlt; };
static const Wx kWx[6] = {
    { 0.12f, 0.45f, 0.00f, 0.15f, 1.0f, 1600.0f, 0.05f, 6000.0f },   // clear: a few small fair-weather cumulus
    { 0.90f, 0.45f, 0.35f, 0.10f, 2.0f, 1100.0f, 0.70f, 4800.0f },   // cloudy: Fox's overcast, a deck with breaks
    { 0.97f, 0.40f, 0.90f, 0.00f, 3.0f,  900.0f, 0.45f, 4200.0f },   // rain: thick dark deck, low
    { 0.10f, 0.40f, 0.00f, 0.20f, 8.0f, 1800.0f, 0.05f, 6000.0f },   // sandstorm (the dust itself is the fog pass's job)
    { 0.75f, 0.15f, 0.30f, 0.00f, 12.0f, 500.0f, 0.00f, 5000.0f },   // fog: low stratus
    { 0.16f, 0.93f, 0.55f, 0.30f, 2.0f, 1200.0f, 0.30f, 5000.0f },   // preview only: isolated storm cells (cumulonimbus, anvils)
};

struct Shot { const char* name; int wx; float sunAz, sunEl, camYaw, camPitch, camH, exposure; };
static const Shot kShots[] = {
    { "clear_noon_away",      0, 180.0f, 62.0f,   0.0f,  6.0f,  40.0f,  5.0f },
    { "clear_afternoon_sun",  0,  20.0f, 28.0f,   0.0f,  8.0f,  40.0f,  4.0f },
    { "clear_look_up",        0, 120.0f, 45.0f,  20.0f, 55.0f,  40.0f,  5.0f },
    { "cloudy_afternoon",     1, 200.0f, 35.0f,   0.0f,  8.0f,  40.0f,  5.0f },
    { "cloudy_towards_sun",   1,  10.0f, 22.0f,   0.0f,  7.0f,  40.0f,  4.0f },
    { "sunset_towards_sun",   0,  15.0f,  4.0f,   0.0f,  5.0f,  40.0f, 10.0f },
    { "sunset_away",          1, 180.0f,  5.0f,   0.0f,  6.0f,  40.0f, 10.0f },
    { "rain_deck",            2, 120.0f, 40.0f,   0.0f,  6.0f,  40.0f,  8.0f },
    { "fog_stratus",          4, 120.0f, 40.0f,   0.0f,  6.0f,  40.0f,  6.0f },
    { "high_above_valley",    1, 230.0f, 30.0f,  40.0f, -8.0f, 900.0f,  5.0f },
    { "storm_anvils",         5, 210.0f, 30.0f,   0.0f, 14.0f,  40.0f,  5.0f },
    { "storm_from_above",     5, 230.0f, 25.0f,  30.0f,  1.0f, 900.0f,  5.0f },
    { "clear_from_above",     0, 230.0f, 35.0f,  40.0f, -14.0f, 900.0f,  5.0f },   // small clouds and their shadows
    { "cloudy_sheet_sunset",  1, 200.0f,  6.0f,  10.0f, 12.0f,  40.0f,  9.0f },
};

int main(int argc, char** argv)
{
    const char* outDir = argc > 1 ? argv[1] : ".";
    const char* filter = argc > 2 ? argv[2] : "";
    const bool temporal = strcmp(filter, "temporal") == 0;   // test the game path (reprojection) on one shot
    // formation v2 (Lighting v1 S4) and its time (s): cloud_preview <out> <filter> <formation 0/1> <time>
    const float formation = argc > 3 ? (float)atof(argv[3]) : 0.0f;
    const float evolveT = argc > 4 ? (float)atof(argv[4]) : 0.0f;
    if (temporal)
    {
        filter = "cloudy_afternoon";
    }
    D3D_FEATURE_LEVEL fl = D3D_FEATURE_LEVEL_11_0;
    if (FAILED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, &fl, 1, D3D11_SDK_VERSION, &g_dev, nullptr, &g_ctx)))
    {
        printf("no device\n");
        return 1;
    }
    const wchar_t* atmo = L"src\\shaders\\custom\\atmo_sky_cs.hlsl";
    ID3D11ComputeShader* atmoCs[4] = { nullptr, Cs(atmo, "ATMO_PASS", "1"), Cs(atmo, "ATMO_PASS", "2"), Cs(atmo, "ATMO_PASS", "3") };
    const wchar_t* noise = L"src\\shaders\\custom\\cloud_noise_cs.hlsl";
    ID3D11ComputeShader* noiseCs[3] = { Cs(noise, "CLOUD_NOISE_PASS", "0"), Cs(noise, "CLOUD_NOISE_PASS", "1"),
        Cs(noise, "CLOUD_NOISE_PASS", "2") };
    const wchar_t* march = L"src\\shaders\\custom\\cloud_march_cs.hlsl";
    ID3D11ComputeShader* ambCs = Cs(march, "CLOUD_PASS", "0");
    ID3D11ComputeShader* marchCs = Cs(march, "CLOUD_PASS", "1");
    const wchar_t* prev = L"tests\\cloud_preview_cs.hlsl";
    ID3D11ComputeShader* prevCs[3] = { Cs(prev, "CLOUD_VIEW", "0"), Cs(prev, "CLOUD_VIEW", "1"), Cs(prev, "CLOUD_VIEW", "2") };
    ID3D11ComputeShader* accCs = Cs(prev, "CLOUD_VIEW", "9");
    const int kFrames = 8;   // jittered frames averaged per shot

    D3D11_SAMPLER_DESC sd = {};
    sd.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
    sd.AddressU = sd.AddressV = sd.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
    sd.MaxLOD = D3D11_FLOAT32_MAX;
    ID3D11SamplerState* clampS = nullptr;
    g_dev->CreateSamplerState(&sd, &clampS);
    sd.AddressU = sd.AddressV = sd.AddressW = D3D11_TEXTURE_ADDRESS_WRAP;
    ID3D11SamplerState* wrapS = nullptr;
    g_dev->CreateSamplerState(&sd, &wrapS);

    // noise volumes + weather map, once
    Tex base = Tex3(128, DXGI_FORMAT_R8G8B8A8_UNORM);
    Tex detail = Tex3(32, DXGI_FORMAT_R8G8B8A8_UNORM);
    Tex weather = Tex2(512, 512, DXGI_FORMAT_R16G16B16A16_FLOAT);
    ID3D11Buffer* noiseCb = Cb(16);
    float seed[4] = { 7.0f, 0, 0, 0 };
    g_ctx->UpdateSubresource(noiseCb, 0, nullptr, seed, 0, 0);
    g_ctx->CSSetConstantBuffers(0, 1, &noiseCb);
    g_ctx->CSSetShader(noiseCs[0], nullptr, 0);
    g_ctx->CSSetUnorderedAccessViews(0, 1, &base.uav, nullptr);
    g_ctx->Dispatch(32, 32, 32);
    g_ctx->CSSetShader(noiseCs[1], nullptr, 0);
    g_ctx->CSSetUnorderedAccessViews(0, 1, &detail.uav, nullptr);
    g_ctx->Dispatch(8, 8, 8);
    g_ctx->CSSetShader(noiseCs[2], nullptr, 0);
    g_ctx->CSSetUnorderedAccessViews(0, 1, &weather.uav, nullptr);
    g_ctx->Dispatch(64, 64, 1);
    Unbind();
    g_ctx->GenerateMips(base.srv);
    g_ctx->GenerateMips(detail.srv);
    // our blue noise (tools/make_bluenoise.py), t28 for g_cStab.z
    ID3D11ShaderResourceView* blueV = nullptr;
    {
        D3D11_TEXTURE2D_DESC bd = {};
        bd.Width = 64; bd.Height = 64; bd.MipLevels = 1; bd.ArraySize = 1; bd.Format = DXGI_FORMAT_R8_UNORM; bd.SampleDesc.Count = 1;
        bd.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        D3D11_SUBRESOURCE_DATA bs = { kCloudBlueNoise64, 64, 0 };
        ID3D11Texture2D* bt = nullptr;
        g_dev->CreateTexture2D(&bd, &bs, &bt);
        g_dev->CreateShaderResourceView(bt, nullptr, &blueV);
        bt->Release();
    }
    {
        // noise statistics per channel (percentiles), to keep the shape noise's contrast in check
        Tex* vols[2] = { &base, &detail };
        UINT sizes[2] = { 128, 32 };
        for (int v = 0; v < 2; ++v)
        {
            D3D11_TEXTURE3D_DESC d = {};
            d.Width = d.Height = d.Depth = sizes[v]; d.MipLevels = 1; d.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
            d.Usage = D3D11_USAGE_STAGING; d.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
            ID3D11Texture3D* rb = nullptr;
            g_dev->CreateTexture3D(&d, nullptr, &rb);
            g_ctx->CopyResource(rb, vols[v]->res);
            D3D11_MAPPED_SUBRESOURCE m = {};
            g_ctx->Map(rb, 0, D3D11_MAP_READ, 0, &m);
            UINT hist[4][256] = {};
            UINT n = sizes[v];
            for (UINT z = 0; z < n; ++z)
                for (UINT y = 0; y < n; ++y)
                {
                    const unsigned char* row = (const unsigned char*)m.pData + z * m.DepthPitch + y * m.RowPitch;
                    for (UINT x = 0; x < n; ++x)
                        for (int c = 0; c < 4; ++c)
                            hist[c][row[x * 4 + c]]++;
                }
            g_ctx->Unmap(rb, 0);
            rb->Release();
            for (int c = 0; c < 4; ++c)
            {
                UINT total = n * n * n, acc = 0;
                int pc[5] = { -1, -1, -1, -1, -1 };
                const float q[5] = { 0.05f, 0.25f, 0.5f, 0.75f, 0.95f };
                for (int b = 0; b < 256; ++b)
                {
                    acc += hist[c][b];
                    for (int k = 0; k < 5; ++k)
                        if (pc[k] < 0 && acc >= q[k] * total) pc[k] = b;
                }
                printf("noise %s ch%d p5 %.2f p25 %.2f p50 %.2f p75 %.2f p95 %.2f\n", v ? "detail" : "base", c,
                    pc[0] / 255.0, pc[1] / 255.0, pc[2] / 255.0, pc[3] / 255.0, pc[4] / 255.0);
            }
        }
    }

    Tex lut[3] = { Tex2(256, 64, DXGI_FORMAT_R16G16B16A16_FLOAT), Tex2(32, 32, DXGI_FORMAT_R16G16B16A16_FLOAT),
        Tex2(192, 108, DXGI_FORMAT_R16G16B16A16_FLOAT) };
    Tex clouds = Tex2(W, H, DXGI_FORMAT_R16G16B16A16_FLOAT);
    Tex acc = Tex2(W, H, DXGI_FORMAT_R32G32B32A32_FLOAT);
    Tex ldr = Tex2(W, H, DXGI_FORMAT_R8G8B8A8_UNORM);
    Tex amb = Structured(5, nullptr);
    ID3D11Buffer* atmoCb = Cb(96);
    ID3D11Buffer* cloudCb = Cb(17 * 16);
    // argv[6] = 1: cloud scale v3 (cloud_common.hlsli CloudV3); argv[7] = region as the plugin (0 none, 1 Afghanistan, 2 Africa,
    // 3 the sea): cover x, base +, type + (mgsvcs_clouds.h kRegion), with v3 the clear-weather base at the region's condensation
    // level and the camera on the region's ground (from the game's log)
    const int scale3 = argc > 6 ? atoi(argv[6]) : 0;
    const int region = argc > 7 ? atoi(argv[7]) : 0;
    const int scaleShader = argc > 8 ? atoi(argv[8]) : scale3;   // argv[8]: the shader's v3 switch alone (A/B of its parts)
    const float scaleForce = argc > 9 ? (float)atof(argv[9]) : 0.0f;   // argv[9]: v3 weight override (1 everywhere, -1 nowhere)
    static const float kRegion[4][3] = { { 1.0f, 0.0f, 0.0f }, { 0.6f, 600.0f, -0.05f }, { 1.35f, -200.0f, 0.05f },
        { 1.1f, -400.0f, -0.05f } };
    static const float kRegionLcl[4] = { 1600.0f, 2600.0f, 950.0f, 650.0f };
    static const float kRegionGround[4] = { 0.0f, 350.0f, 50.0f, 0.0f };
    const int rgi = region >= 0 && region < 4 ? region : 0;
    // our fog's haze on the clouds (g_cHaze): the game's defaults, clear haze 3e-5 / m x the weather's haze; argv[5] = 0 turns it off
    ID3D11Buffer* prevCb = Cb(16);
    D3D11_TEXTURE2D_DESC rd = {};
    rd.Width = W; rd.Height = H; rd.MipLevels = 1; rd.ArraySize = 1; rd.Format = DXGI_FORMAT_R8G8B8A8_UNORM; rd.SampleDesc.Count = 1;
    rd.Usage = D3D11_USAGE_STAGING; rd.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    ID3D11Texture2D* readback = nullptr;
    g_dev->CreateTexture2D(&rd, nullptr, &readback);
    D3D11_QUERY_DESC qd = { D3D11_QUERY_TIMESTAMP, 0 };
    D3D11_QUERY_DESC qdj = { D3D11_QUERY_TIMESTAMP_DISJOINT, 0 };
    ID3D11Query *q0 = nullptr, *q1 = nullptr, *qj = nullptr;
    g_dev->CreateQuery(&qd, &q0);
    g_dev->CreateQuery(&qd, &q1);
    g_dev->CreateQuery(&qdj, &qj);

    if (strcmp(filter, "stability") == 0)
    {
        // Stability gates for the clouds' image (2026-10-24, review items 5-9; human: "I want something stable with no
        // artifacts"). The game path (CLOUD_GAME: a quarter of the half-resolution pixels marched per frame, the rest rebuilt
        // from last frame's image) runs four scenes; each variant of g_cStab is measured against a reference (the full-
        // resolution march averaged over many jittered frames at that camera, as before the change: the truth to keep):
        //   still   48 frames of a still camera: flicker (% of pixels whose visible value changes > 3 % per frame, as the
        //           in-game flicker meter counts) and the error against the reference
        //   heli    a helicopter at 72 m/s turning 0.4 deg / frame: the error against per-frame references (smear)
        //   cut     24 frames on one view, then a cut to another 3.6 km away and 120 deg round: the error just after it
        //   far     the horizon (clouds 20-60+ km away), still: flicker and error
        // "Visible value" = the clouds' light (luminance) + a sky of 0.1 x their transmittance (the sky's level in these
        // units), so both light and opacity changes count.
        Wx wx = { 0.28f, 0.45f, 0.0f, 0.3f, 1.0f, 2600.0f, 0.15f, 5000.0f };
        const Wx wxFair = wx;
        const Wx wxStorm = kWx[5];   // isolated storm cells: towers and anvils far taller than the base (+ cirrus, sheet)
        const float ground = 350.0f;
        const float spacing = 5625.0f;
        const V3 sun = Dir(200.0f, 35.0f);
        float state[28 * 4] = {};
        state[0] = sun.x; state[1] = sun.y; state[2] = sun.z; state[3] = 1.0f;
        state[100] = sun.x; state[101] = sun.y; state[102] = sun.z; state[103] = 1.0f;
        state[104] = sun.x; state[105] = sun.y; state[106] = sun.z; state[107] = 1.0f;
        Tex st = Structured(28, state);
        {
            float acb[24] = { wx.haze, 1.1f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f, 0.8f, 0, 0, 0, 0, 0, 0, 0, 0,
                0, 0, 0, 0, 1.0f, 0.0698f, 0, 0 };
            g_ctx->UpdateSubresource(atmoCb, 0, nullptr, acb, 0, 0);
            g_ctx->CSSetConstantBuffers(0, 1, &atmoCb);
            g_ctx->CSSetSamplers(0, 1, &clampS);
            const UINT groups[4][2] = { { 0, 0 }, { 256 / 8, 64 / 8 }, { 32 / 8, 32 / 8 }, { 192 / 8, (108 + 7) / 8 } };
            for (int p = 1; p <= 3; ++p)
            {
                ID3D11ShaderResourceView* in[3] = { p >= 2 ? lut[0].srv : nullptr, p >= 3 ? lut[1].srv : nullptr, nullptr };
                ID3D11UnorderedAccessView* uu[2] = { st.uav, lut[p - 1].uav };
                g_ctx->CSSetShaderResources(0, 3, in);
                g_ctx->CSSetUnorderedAccessViews(0, 2, uu, nullptr);
                g_ctx->CSSetShader(atmoCs[p], nullptr, 0);
                g_ctx->Dispatch(groups[p][0], groups[p][1], 1);
                Unbind();
            }
        }
        const UINT cw = W / 2, ch = H / 2, qw = (cw + 1) / 2, qh = (ch + 1) / 2;
        ID3D11ComputeShader* gcs[4] = {};
        for (int p = 0; p < 4; ++p)
        {
            char d[4];
            sprintf_s(d, sizeof(d), "%d", p);
            gcs[p] = Cs(march, "CLOUD_PASS", d, "CLOUD_GAME", "1");
        }
        Tex fresh = Tex2(qw, qh, DXGI_FORMAT_R16G16B16A16_FLOAT);
        Tex freshD = Tex2(qw, qh, DXGI_FORMAT_R32G32_FLOAT);
        Tex img[2] = { Tex2(cw, ch, DXGI_FORMAT_R16G16B16A16_FLOAT), Tex2(cw, ch, DXGI_FORMAT_R16G16B16A16_FLOAT) };
        Tex camB = Structured(8, nullptr);
        Tex ambG = Structured(5, nullptr);
        ID3D11Buffer* sceneCb = Cb(30 * 16);
        D3D11_TEXTURE2D_DESC sd16 = {};
        sd16.Width = cw; sd16.Height = ch; sd16.MipLevels = 1; sd16.ArraySize = 1; sd16.Format = DXGI_FORMAT_R16G16B16A16_FLOAT;
        sd16.SampleDesc.Count = 1; sd16.Usage = D3D11_USAGE_STAGING; sd16.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        ID3D11Texture2D* rb16 = nullptr;
        g_dev->CreateTexture2D(&sd16, nullptr, &rb16);
        D3D11_TEXTURE2D_DESC sd32 = sd16;
        sd32.Width = W; sd32.Height = H; sd32.Format = DXGI_FORMAT_R32G32B32A32_FLOAT;
        ID3D11Texture2D* rb32 = nullptr;
        g_dev->CreateTexture2D(&sd32, nullptr, &rb32);
        const float tx = tanf(30.0f * kPi / 180.0f), ty = tx * H / W;
        ID3D11SamplerState* smp2[2] = { wrapS, clampS };
        auto half2f = [](unsigned short h) -> float
        {
            const unsigned s = (h >> 15) & 1, e = (h >> 10) & 31, m = h & 1023;
            float v = e == 0 ? m / 1024.0f / 16384.0f : (e == 31 ? 65504.0f : (1.0f + m / 1024.0f) * powf(2.0f, (float)e - 15.0f));
            return s ? -v : v;
        };
        struct Cam { V3 eye; float yaw, pitch; };
        // the cloud constants for a camera; w, h: the image the rays are for; frame: jitter seed and sample pattern
        auto cloudConsts = [&](const Cam& c, float w, float h, int frame, bool histValid, const float* stab)
        {
            V3 f = Dir(c.yaw, c.pitch);
            V3 r = Norm(Cross(Mk(0, 1, 0), f));
            V3 u = Cross(f, r);
            float cc[17][4] = {
                { wx.base, 9000.0f, 32000.0f, 9000.0f },
                { 0.0f, 0.0f, 0.0f, 0.0f },
                { 7000.0f, 500.0f, 0.55f, 0.08f },
                { wx.cov, wx.type, wx.wet, wx.cirrus },
                { 0.8f, -0.3f, 0.25f, 0.5f },
                { 0.8f, 1.0f, 1.0f, wx.haze },
                { sun.x, sun.y, sun.z, 0.0f },
                { c.eye.x, c.eye.y, c.eye.z, (float)frame },
                { r.x * tx, r.y * tx, r.z * tx, wx.sheet },
                { u.x * ty, u.y * ty, u.z * ty, wx.sheetAlt },
                { f.x, f.y, f.z, 1.0f },
                { w, h, 300.0f, 60000.0f },
                { (float)(frame & 3), histValid ? 1.0f : 0.0f, 0.35f, 0.06f },
                { 0.0f, 0.0f, 0.0f, 50.0f },
                { 1.0f, spacing, 0.0f, 0.0f },
                { 0.0f, 1.0f, 1.0f, 0.0f },
                { stab[0], stab[1], stab[2], stab[3] },
            };
            g_ctx->UpdateSubresource(cloudCb, 0, nullptr, cc, 0, 0);
            // Fox-style camera rows for the game path (as the temporal test): view +x points left
            auto dot3 = [](V3 a, V3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; };
            float sc[30][4] = {};
            const float r8[4] = { -r.x, -r.y, -r.z, dot3(r, c.eye) };
            const float r9[4] = { u.x, u.y, u.z, -dot3(u, c.eye) };
            const float r10[4] = { f.x, f.y, f.z, -dot3(f, c.eye) };
            const float r20[4] = { c.eye.x, c.eye.y, c.eye.z, 1.0f };
            const float r21[4] = { -tx, ty, 0.0f, 0.0f };
            memcpy(sc[8], r8, 16); memcpy(sc[9], r9, 16); memcpy(sc[10], r10, 16); memcpy(sc[20], r20, 16); memcpy(sc[21], r21, 16);
            g_ctx->UpdateSubresource(sceneCb, 0, nullptr, sc, 0, 0);
        };
        auto bindCommon = [&]()
        {
            g_ctx->CSSetConstantBuffers(2, 1, &sceneCb);
            g_ctx->CSSetConstantBuffers(4, 1, &cloudCb);
            g_ctx->CSSetSamplers(4, 2, smp2);
            ID3D11ShaderResourceView* in5[5] = { base.srv, detail.srv, weather.srv, lut[0].srv, lut[2].srv };
            g_ctx->CSSetShaderResources(20, 5, in5);
            g_ctx->CSSetShaderResources(28, 1, &blueV);
        };
        const float stabOff[4] = { 0, 0, 0, 0 };
        // the reference at a camera: the full-resolution march (as before the change), n jittered frames averaged, as half-res
        auto reference = [&](const Cam& c, int n) -> std::vector<float>
        {
            ID3D11UnorderedAccessView* nu = nullptr;
            for (int fr = 0; fr < n; ++fr)
            {
                cloudConsts(c, (float)W, (float)H, 1000 + fr, false, stabOff);
                bindCommon();
                if (fr == 0)
                {
                    g_ctx->CSSetShader(ambCs, nullptr, 0);
                    g_ctx->CSSetUnorderedAccessViews(0, 1, &amb.uav, nullptr);
                    g_ctx->Dispatch(1, 1, 1);
                    g_ctx->CSSetUnorderedAccessViews(0, 1, &nu, nullptr);
                }
                g_ctx->CSSetShaderResources(25, 1, &amb.srv);
                g_ctx->CSSetShader(marchCs, nullptr, 0);
                g_ctx->CSSetUnorderedAccessViews(0, 1, &clouds.uav, nullptr);
                g_ctx->Dispatch((W + 7) / 8, (H + 7) / 8, 1);
                g_ctx->CSSetUnorderedAccessViews(0, 1, &nu, nullptr);
                float pa[4] = { 0.0f, (float)n, fr > 0 ? 1.0f : 0.0f, 0.0f };
                g_ctx->UpdateSubresource(prevCb, 0, nullptr, pa, 0, 0);
                g_ctx->CSSetConstantBuffers(0, 1, &prevCb);
                g_ctx->CSSetShaderResources(0, 1, &clouds.srv);
                g_ctx->CSSetUnorderedAccessViews(0, 1, &acc.uav, nullptr);
                g_ctx->CSSetShader(accCs, nullptr, 0);
                g_ctx->Dispatch((W + 7) / 8, (H + 7) / 8, 1);
                Unbind();
            }
            std::vector<float> out(cw * ch * 4, 0.0f);
            g_ctx->CopyResource(rb32, acc.res);
            D3D11_MAPPED_SUBRESOURCE m = {};
            g_ctx->Map(rb32, 0, D3D11_MAP_READ, 0, &m);
            for (UINT y = 0; y < ch; ++y)
                for (UINT x = 0; x < cw; ++x)
                    for (int k = 0; k < 4; ++k)
                    {
                        float s = 0.0f;
                        for (int dy = 0; dy < 2; ++dy)
                            for (int dx = 0; dx < 2; ++dx)
                                s += ((const float*)((const char*)m.pData + (y * 2 + dy) * m.RowPitch))[(x * 2 + dx) * 4 + k];
                        out[(y * cw + x) * 4 + k] = s * 0.25f;
                    }
            g_ctx->Unmap(rb32, 0);
            return out;
        };
        int cur = 0;
        // one game frame: sky light, march (a quarter), rebuild, camera store; returns the half-resolution image
        auto gameFrame = [&](const Cam& c, int frame, bool histValid, const float* stab) -> std::vector<float>
        {
            ID3D11UnorderedAccessView* nu = nullptr;
            cloudConsts(c, (float)cw, (float)ch, frame, histValid, stab);
            bindCommon();
            g_ctx->CSSetShaderResources(26, 1, &st.srv);
            ID3D11ShaderResourceView* n25 = nullptr;
            g_ctx->CSSetShaderResources(25, 1, &n25);
            g_ctx->CSSetShader(gcs[0], nullptr, 0);
            g_ctx->CSSetUnorderedAccessViews(0, 1, &ambG.uav, nullptr);
            g_ctx->Dispatch(1, 1, 1);
            g_ctx->CSSetUnorderedAccessViews(0, 1, &nu, nullptr);
            g_ctx->CSSetShaderResources(25, 1, &ambG.srv);
            ID3D11UnorderedAccessView* u2[2] = { fresh.uav, freshD.uav };
            g_ctx->CSSetShader(gcs[1], nullptr, 0);
            g_ctx->CSSetUnorderedAccessViews(0, 2, u2, nullptr);
            g_ctx->Dispatch((qw + 7) / 8, (qh + 7) / 8, 1);
            ID3D11UnorderedAccessView* nu2[2] = { nullptr, nullptr };
            g_ctx->CSSetUnorderedAccessViews(0, 2, nu2, nullptr);
            ID3D11ShaderResourceView* lo[4] = { fresh.srv, img[1 - cur].srv, camB.srv, freshD.srv };
            g_ctx->CSSetShaderResources(0, 4, lo);
            g_ctx->CSSetShader(gcs[2], nullptr, 0);
            g_ctx->CSSetUnorderedAccessViews(0, 1, &img[cur].uav, nullptr);
            g_ctx->Dispatch((cw + 7) / 8, (ch + 7) / 8, 1);
            g_ctx->CSSetUnorderedAccessViews(0, 1, &nu, nullptr);
            ID3D11ShaderResourceView* n4[4] = {};
            g_ctx->CSSetShaderResources(0, 4, n4);
            g_ctx->CSSetShader(gcs[3], nullptr, 0);
            g_ctx->CSSetUnorderedAccessViews(0, 1, &camB.uav, nullptr);
            g_ctx->Dispatch(1, 1, 1);
            g_ctx->CSSetUnorderedAccessViews(0, 1, &nu, nullptr);
            Unbind();
            std::vector<float> out(cw * ch * 4);
            g_ctx->CopyResource(rb16, img[cur].res);
            D3D11_MAPPED_SUBRESOURCE m = {};
            g_ctx->Map(rb16, 0, D3D11_MAP_READ, 0, &m);
            for (UINT y = 0; y < ch; ++y)
            {
                const unsigned short* row = (const unsigned short*)((const char*)m.pData + y * m.RowPitch);
                for (UINT x = 0; x < cw * 4; ++x)
                {
                    out[y * cw * 4 + x] = half2f(row[x]);
                }
            }
            g_ctx->Unmap(rb16, 0);
            cur = 1 - cur;
            return out;
        };
        auto visible = [](const std::vector<float>& a, size_t i) -> float
        {
            return 0.2126f * a[i * 4] + 0.7152f * a[i * 4 + 1] + 0.0722f * a[i * 4 + 2] + 0.1f * a[i * 4 + 3];
        };
        // mean |difference| of the visible value, relative to the reference's mean visible value (%)
        auto errPct = [&](const std::vector<float>& a, const std::vector<float>& ref) -> double
        {
            double e = 0.0, s = 0.0;
            const size_t n = a.size() / 4;
            for (size_t i = 0; i < n; ++i)
            {
                e += fabs((double)visible(a, i) - (double)visible(ref, i));
                s += visible(ref, i);
            }
            return 100.0 * e / (s > 0.0 ? s : 1.0);
        };
        // % of pixels whose visible value changed by more than 3 % (of its own, floored at 10 % of the image mean)
        auto flickerPct = [&](const std::vector<float>& a, const std::vector<float>& b) -> double
        {
            const size_t n = a.size() / 4;
            double mean = 0.0;
            for (size_t i = 0; i < n; ++i) mean += visible(b, i);
            mean /= (double)n;
            size_t cnt = 0;
            for (size_t i = 0; i < n; ++i)
            {
                const double vb = visible(b, i);
                if (fabs(visible(a, i) - vb) > 0.03 * fmax(vb, 0.1 * mean)) ++cnt;
            }
            return 100.0 * (double)cnt / (double)n;
        };
        struct Variant { const char* name; float s[4]; };
        const Variant vars[8] = { { "as before", { 0, 0, 0, 0 } }, { "cut reset", { 1, 0, 0, 0 } },
            { "own distance", { 0, 1, 0, 0 } }, { "blue golden", { 0, 0, 1, 0 } }, { "blue random", { 0, 0, 2, 0 } },
            { "noise mips", { 0, 0, 0, 1 } }, { "all, golden", { 1, 1, 1, 1 } }, { "all, random", { 1, 1, 2, 1 } } };
        const Cam still = { Mk(0.0f, ground + 40.0f, 0.0f), 200.0f, 12.0f };
        const Cam farC = { Mk(0.0f, ground + 40.0f, 0.0f), 30.0f, 2.0f };
        const Cam cutB = { Mk(3000.0f, ground + 40.0f, -2000.0f), 320.0f, 18.0f };
        // a cut between overlapping views (a cutscene's next shot: 800 m along, 300 m up, 15 deg round): most of the new view
        // reprojects onto the old one
        const Cam cutO = { Mk(800.0f, ground + 340.0f, 300.0f), 215.0f, 17.0f };
        printf("references...\n");
        const std::vector<float> refStill = reference(still, 64);
        const std::vector<float> refFar = reference(farC, 64);
        const std::vector<float> refCut = reference(cutB, 64);
        const std::vector<float> refCutO = reference(cutO, 64);
        // a fast low drive past storm towers (30 m/s, 40 m up, turning 1 deg / frame): their tops, the anvils, the sheet and
        // the cirrus are far from the base's distance
        auto driveCam = [&](int f) -> Cam { return { Mk(0.5f * f, ground + 40.0f, 0.0f), 200.0f + 1.0f * f, 14.0f }; };
        wx = wxStorm;
        std::vector<std::vector<float>> refDrive;
        for (int f = 40; f < 48; ++f) refDrive.push_back(reference(driveCam(f), 16));
        wx = wxFair;
        auto heliCam = [&](int f) -> Cam { return { Mk(1.2f * f, ground + 300.0f, 0.4f * f), 150.0f + 0.4f * f, 8.0f }; };
        std::vector<std::vector<float>> refHeli;
        for (int f = 40; f < 48; ++f) refHeli.push_back(reference(heliCam(f), 16));
        printf("%-12s | %-21s | %-11s | %-11s | %-19s | %-19s | %-21s\n", "variant", "still: flicker / error", "heli: error",
            "storm drive", "cut 120: f+1 / f+4", "cut overlap: f+1/f+4", "far: flicker / error");
        for (const Variant& v : vars)
        {
            // still
            double flS = 0.0, erS = 0.0;
            std::vector<float> prev;
            for (int f = 0; f < 48; ++f)
            {
                std::vector<float> im = gameFrame(still, f, f > 0, v.s);
                if (f >= 24) flS += flickerPct(im, prev) / 24.0;
                if (f >= 40) erS += errPct(im, refStill) / 8.0;
                prev.swap(im);
            }
            // heli
            double erH = 0.0;
            for (int f = 0; f < 48; ++f)
            {
                std::vector<float> im = gameFrame(heliCam(f), f, f > 0, v.s);
                if (f >= 40) erH += errPct(im, refHeli[f - 40]) / 8.0;
            }
            // cut
            double erC[3] = { 0, 0, 0 };
            for (int f = 0; f < 32; ++f)
            {
                std::vector<float> im = gameFrame(f < 24 ? still : cutB, f, f > 0, v.s);
                if (f == 24) erC[0] = errPct(im, refCut);
                if (f == 27) erC[1] = errPct(im, refCut);
                if (f == 31) erC[2] = errPct(im, refCut);
            }
            // cut between overlapping views
            double erO[2] = { 0, 0 };
            for (int f = 0; f < 28; ++f)
            {
                std::vector<float> im = gameFrame(f < 24 ? still : cutO, f, f > 0, v.s);
                if (f == 24) erO[0] = errPct(im, refCutO);
                if (f == 27) erO[1] = errPct(im, refCutO);
            }
            // the storm drive
            double erD = 0.0;
            wx = wxStorm;
            for (int f = 0; f < 48; ++f)
            {
                std::vector<float> im = gameFrame(driveCam(f), f, f > 0, v.s);
                if (f >= 40) erD += errPct(im, refDrive[f - 40]) / 8.0;
            }
            wx = wxFair;
            // far
            double flF = 0.0, erF = 0.0;
            prev.clear();
            for (int f = 0; f < 48; ++f)
            {
                std::vector<float> im = gameFrame(farC, f, f > 0, v.s);
                if (f >= 24) flF += flickerPct(im, prev) / 24.0;
                if (f >= 40) erF += errPct(im, refFar) / 8.0;
                prev.swap(im);
            }
            printf("%-12s | %8.2f %% / %6.2f %% | %8.2f %% | %8.2f %% | %7.2f / %7.2f %% | %7.2f / %7.2f %% | %8.2f %% / %6.2f %%\n",
                v.name, flS, erS, erH, erD, erC[0], erC[1], erO[0], erO[1], flF, erF);
        }
        printf("DONE\n");
        return 0;
    }

    if (strcmp(filter, "lightpath") == 0)
    {
        // ADR-0044 amendment 2026-10-23 ([clouds] light_path), gates G1-G3. Here the march is lit as in the game with the switch
        // on: by the shot's own sun with its own sky view LUT (no floor). G1, a dusk sweep (sun +10 .. -4 deg) toward and away
        // from the sun, cumulus at 1.6 and 2.6 km bases and cirrus at 9 km, each with the sky light (g_cPath.y = 1) and
        // without it (0: the direct sun alone, which must end where the earth's shadow reaches the layer: dip sqrt(2h / R)).
        // G2, a moonlit night (the key light at 30 deg): the spread of the clouds' light. G3, the extra sky view pass timed.
        ID3D11ComputeShader* svCloud = Cs(atmo, "ATMO_PASS", "3", "ATMO_SV_CLOUD_SUN", "1");
        Tex lutC = Tex2(192, 108, DXGI_FORMAT_R16G16B16A16_FLOAT);
        D3D11_TEXTURE2D_DESC rdf = {};
        rdf.Width = W; rdf.Height = H; rdf.MipLevels = 1; rdf.ArraySize = 1; rdf.Format = DXGI_FORMAT_R32G32B32A32_FLOAT;
        rdf.SampleDesc.Count = 1; rdf.Usage = D3D11_USAGE_STAGING; rdf.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        ID3D11Texture2D* rbF = nullptr;
        g_dev->CreateTexture2D(&rdf, nullptr, &rbF);
        struct St { int n; double lum, r, b, p10, p50, p90; };
        const UINT groups[4][2] = { { 0, 0 }, { 256 / 8, 64 / 8 }, { 32 / 8, 32 / 8 }, { 192 / 8, (108 + 7) / 8 } };
        auto luts = [&](V3 sun, float haze) -> Tex
        {
            float state[28 * 4] = {};
            state[0] = sun.x; state[1] = sun.y; state[2] = sun.z; state[3] = 1.0f;
            state[100] = sun.x; state[101] = sun.y; state[102] = sun.z; state[103] = 1.0f;
            Tex st = Structured(28, state);
            float acb[24] = { haze, 1.1f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f, 0.8f, 0, 0, 0, 0, 0, 0, 0, 0,
                0, 0, 0, 0, 1.0f, 0.0698f, 0, 0 };
            g_ctx->UpdateSubresource(atmoCb, 0, nullptr, acb, 0, 0);
            g_ctx->CSSetConstantBuffers(0, 1, &atmoCb);
            g_ctx->CSSetSamplers(0, 1, &clampS);
            for (int p = 1; p <= 3; ++p)
            {
                ID3D11ShaderResourceView* in[3] = { p >= 2 ? lut[0].srv : nullptr, p >= 3 ? lut[1].srv : nullptr, nullptr };
                ID3D11UnorderedAccessView* uu[2] = { st.uav, lut[p - 1].uav };
                g_ctx->CSSetShaderResources(0, 3, in);
                g_ctx->CSSetUnorderedAccessViews(0, 2, uu, nullptr);
                g_ctx->CSSetShader(atmoCs[p], nullptr, 0);
                g_ctx->Dispatch(groups[p][0], groups[p][1], 1);
                Unbind();
            }
            return st;
        };
        // one shot: the clouds' sky light, 8 jittered march frames averaged; the cloud pixels' radiance (premultiplied light /
        // opacity, opacity >= minA) as luminance mean, red and blue means and percentiles; an image when img is set
        auto shot = [&](Wx wx, float spacing, float ground, float sunAz, float sunEl, float camYaw, float camPitch, float skyW,
            float minA, float exposure, const char* img) -> St
        {
            V3 sun = Dir(sunAz, sunEl);
            Tex st = luts(sun, wx.haze);
            V3 f = Dir(camYaw, camPitch);
            V3 r = Norm(Cross(Mk(0, 1, 0), f));
            V3 u = Cross(f, r);
            float tx = tanf(30.0f * kPi / 180.0f), ty = tx * H / W;
            float cc[17][4] = {
                { wx.base, 9000.0f, 32000.0f, 9000.0f },
                { 0.0f, 0.0f, 0.0f, 0.0f },
                { 7000.0f, 500.0f, 0.55f, 0.08f },
                { wx.cov, wx.type, wx.wet, wx.cirrus },
                { 0.8f, -0.3f, 0.25f, 0.5f },
                { 0.8f, 1.0f, 1.0f, wx.haze },
                { sun.x, sun.y, sun.z, 0.0f },
                { 0.0f, ground + 40.0f, 0.0f, 0.0f },
                { r.x * tx, r.y * tx, r.z * tx, 0.0f },
                { u.x * ty, u.y * ty, u.z * ty, wx.sheetAlt },
                { f.x, f.y, f.z, 1.0f },                               // formation v2, as in the game
                { (float)W, (float)H, 300.0f, 60000.0f },
                { 0.0f, 0.0f, 0.0f, 0.0f },
                { 0.0f, 0.0f, 0.0f, 50.0f },                           // the model's air only (the game's composite adds its haze)
                { 1.0f, spacing, 0.0f, 0.0f },                         // cloud scale v3
                { 1.0f, skyW, 1.0f, 0.0f },                            // g_cPath: the sky light's weight, the key light's
                { 0.0f, 0.0f, 0.0f, 0.0f },                            // g_cStab: as before
            };
            g_ctx->UpdateSubresource(cloudCb, 0, nullptr, cc, 0, 0);
            g_ctx->CSSetConstantBuffers(4, 1, &cloudCb);
            ID3D11SamplerState* smp2[2] = { wrapS, clampS };
            g_ctx->CSSetSamplers(4, 2, smp2);
            ID3D11ShaderResourceView* in5[5] = { base.srv, detail.srv, weather.srv, lut[0].srv, lut[2].srv };
            g_ctx->CSSetShaderResources(20, 5, in5);
            ID3D11UnorderedAccessView* nu = nullptr;
            g_ctx->CSSetShader(ambCs, nullptr, 0);
            g_ctx->CSSetUnorderedAccessViews(0, 1, &amb.uav, nullptr);
            g_ctx->Dispatch(1, 1, 1);
            g_ctx->CSSetUnorderedAccessViews(0, 1, &nu, nullptr);
            g_ctx->CSSetShaderResources(25, 1, &amb.srv);
            for (int fr = 0; fr < kFrames; ++fr)
            {
                cc[7][3] = (float)fr;
                g_ctx->UpdateSubresource(cloudCb, 0, nullptr, cc, 0, 0);
                g_ctx->CSSetShader(marchCs, nullptr, 0);
                g_ctx->CSSetUnorderedAccessViews(0, 1, &clouds.uav, nullptr);
                g_ctx->Dispatch((W + 7) / 8, (H + 7) / 8, 1);
                g_ctx->CSSetUnorderedAccessViews(0, 1, &nu, nullptr);
                float pa[4] = { 0.0f, (float)kFrames, fr > 0 ? 1.0f : 0.0f, 0.0f };
                g_ctx->UpdateSubresource(prevCb, 0, nullptr, pa, 0, 0);
                g_ctx->CSSetConstantBuffers(0, 1, &prevCb);
                g_ctx->CSSetShaderResources(0, 1, &clouds.srv);
                g_ctx->CSSetUnorderedAccessViews(0, 1, &acc.uav, nullptr);
                g_ctx->CSSetShader(accCs, nullptr, 0);
                g_ctx->Dispatch((W + 7) / 8, (H + 7) / 8, 1);
                g_ctx->CSSetUnorderedAccessViews(0, 1, &nu, nullptr);
                ID3D11ShaderResourceView* ns0 = nullptr;
                g_ctx->CSSetShaderResources(0, 1, &ns0);
            }
            St o = {};
            g_ctx->CopyResource(rbF, acc.res);
            D3D11_MAPPED_SUBRESOURCE m = {};
            std::vector<float> lums;
            if (SUCCEEDED(g_ctx->Map(rbF, 0, D3D11_MAP_READ, 0, &m)))
            {
                for (UINT y = 0; y < H; ++y)
                {
                    const float* row = (const float*)((const char*)m.pData + y * m.RowPitch);
                    for (UINT x = 0; x < W; ++x)
                    {
                        const float* px = row + x * 4;
                        const float a = 1.0f - px[3];
                        if (a < minA)
                        {
                            continue;
                        }
                        const double rr = px[0] / a, gg = px[1] / a, bb = px[2] / a;
                        const double l = 0.2126 * rr + 0.7152 * gg + 0.0722 * bb;
                        o.lum += l;
                        o.r += rr;
                        o.b += bb;
                        lums.push_back((float)l);
                    }
                }
                g_ctx->Unmap(rbF, 0);
            }
            o.n = (int)lums.size();
            if (o.n > 0)
            {
                o.lum /= o.n;
                o.r /= o.n;
                o.b /= o.n;
                std::sort(lums.begin(), lums.end());
                o.p10 = lums[(size_t)(0.1 * (o.n - 1))];
                o.p50 = lums[(size_t)(0.5 * (o.n - 1))];
                o.p90 = lums[(size_t)(0.9 * (o.n - 1))];
            }
            if (img)
            {
                float pv[4] = { exposure, 0, 0, 0 };
                g_ctx->UpdateSubresource(prevCb, 0, nullptr, pv, 0, 0);
                g_ctx->CSSetConstantBuffers(0, 1, &prevCb);
                g_ctx->CSSetShaderResources(0, 1, &acc.srv);
                g_ctx->CSSetUnorderedAccessViews(0, 1, &ldr.uav, nullptr);
                g_ctx->CSSetShader(prevCs[0], nullptr, 0);
                g_ctx->Dispatch((W + 7) / 8, (H + 7) / 8, 1);
                g_ctx->CSSetUnorderedAccessViews(0, 1, &nu, nullptr);
                ID3D11ShaderResourceView* ns = nullptr;
                g_ctx->CSSetShaderResources(0, 1, &ns);
                g_ctx->CopyResource(readback, ldr.res);
                D3D11_MAPPED_SUBRESOURCE mi = {};
                g_ctx->Map(readback, 0, D3D11_MAP_READ, 0, &mi);
                std::string path = std::string(outDir) + "\\cloud_lp_" + img + ".bgra";
                FILE* fo = nullptr;
                fopen_s(&fo, path.c_str(), "wb");
                for (UINT y = 0; y < H; ++y)
                {
                    fwrite((const char*)mi.pData + y * mi.RowPitch, 4, W, fo);
                }
                fclose(fo);
                g_ctx->Unmap(readback, 0);
            }
            Unbind();
            st.res->Release();
            return o;
        };
        // G1: the dusk sweep
        struct Scene { const char* name; float base, ground, cov, cirrus, yawOff, pitch, minA; };
        const Scene scenes[4] = {
            { "cumulus_base1.6km_toward_sun", 1600.0f, 0.0f, 0.28f, 0.0f, 0.0f, 10.0f, 0.5f },
            { "cumulus_base1.6km_away", 1600.0f, 0.0f, 0.28f, 0.0f, 180.0f, 10.0f, 0.5f },
            { "cumulus_base2.6km_toward_sun", 2600.0f, 350.0f, 0.28f, 0.0f, 0.0f, 10.0f, 0.5f },
            { "cirrus_9km_toward_sun", 1600.0f, 0.0f, 0.0f, 1.0f, 0.0f, 15.0f, 0.1f },
        };
        // 0.25 deg near the horizon (~1.2 game minutes: the step a human could see as a jump)
        std::vector<float> els = { 10.0f, 6.0f, 4.0f, 3.0f };
        for (int k = 0; k <= 24; ++k)
        {
            els.push_back(2.0f - 0.25f * k);
        }
        const float sunAz = 270.0f;
        printf("G1 dusk sweep (model units: radiance per unit sun above the air; 'direct' = the sky light weighted 0)\n");
        for (const Scene& sc : scenes)
        {
            Wx wx = { sc.cov, 0.45f, 0.0f, sc.cirrus, 1.0f, sc.base, 0.0f, 6000.0f };
            const float agl = sc.base - sc.ground;
            const float spacing = agl * 2.5f < 2500.0f ? 2500.0f : (agl * 2.5f > 7000.0f ? 7000.0f : agl * 2.5f);
            printf("  %s\n    %6s %10s %10s %8s %7s %7s %6s\n", sc.name, "sun", "full", "direct", "dir/full", "R/B", "step", "n");
            double prev = -1.0;
            for (float el : els)
            {
                char nm[96];
                const bool pic = (el == 4.0f || el == 1.0f || el == 0.0f || el == -1.0f || el == -2.0f || el == -3.0f) &&
                    sc.cov > 0.0f && sc.base < 2000.0f;
                sprintf_s(nm, sizeof(nm), "%s_%+.1f", sc.name, el);
                St full = shot(wx, spacing, sc.ground, sunAz, el, sunAz + sc.yawOff, sc.pitch, 1.0f, sc.minA, 14.0f,
                    pic ? nm : nullptr);
                St dir = shot(wx, spacing, sc.ground, sunAz, el, sunAz + sc.yawOff, sc.pitch, 0.0f, sc.minA, 14.0f, nullptr);
                const double step = prev > 0.0 ? full.lum / prev : 0.0;
                printf("    %+6.2f %10.4g %10.4g %8.3f %7.2f %7.3f %6d\n", el, full.lum, dir.lum,
                    full.lum > 0.0 ? dir.lum / full.lum : 0.0, full.b > 0.0 ? full.r / full.b : 0.0, step, full.n);
                prev = full.lum;
            }
        }
        // G2: a moonlit night (the key light at 30 deg; the march is per unit light, so this is the moon's shape of light)
        printf("G2 moonlit cumulus (key light at 30 deg): cloud radiance percentiles, model units\n");
        {
            Wx wx = { 0.28f, 0.45f, 0.0f, 0.0f, 1.0f, 1600.0f, 0.0f, 6000.0f };
            for (int k = 0; k < 2; ++k)
            {
                St s = shot(wx, 4000.0f, 0.0f, 120.0f, 30.0f, 120.0f + (k ? 0.0f : 180.0f), 12.0f, 1.0f, 0.5f, 6.0f,
                    k ? "night_toward_moon" : "night_away_from_moon");
                printf("  %-22s p10 %.4g p50 %.4g p90 %.4g (p90 / p10 %.2f), n %d\n", k ? "toward the moon" : "away from the moon",
                    s.p10, s.p50, s.p90, s.p10 > 0.0 ? s.p90 / s.p10 : 0.0, s.n);
            }
        }
        // G3: the clouds' sky view pass (and the land's, for reference), 64 dispatches each
        {
            Tex st = luts(Dir(270.0f, 2.0f), 1.0f);
            for (int which = 0; which < 2; ++which)
            {
                ID3D11ShaderResourceView* in[3] = { lut[0].srv, lut[1].srv, nullptr };
                ID3D11UnorderedAccessView* uu[2] = { st.uav, which ? lutC.uav : lut[2].uav };
                g_ctx->CSSetConstantBuffers(0, 1, &atmoCb);
                g_ctx->CSSetSamplers(0, 1, &clampS);
                g_ctx->CSSetShaderResources(0, 3, in);
                g_ctx->CSSetUnorderedAccessViews(0, 2, uu, nullptr);
                g_ctx->CSSetShader(which ? svCloud : atmoCs[3], nullptr, 0);
                g_ctx->Dispatch(groups[3][0], groups[3][1], 1);   // warm up
                g_ctx->Begin(qj);
                g_ctx->End(q0);
                for (int i = 0; i < 64; ++i)
                {
                    g_ctx->Dispatch(groups[3][0], groups[3][1], 1);
                }
                g_ctx->End(q1);
                g_ctx->End(qj);
                Unbind();
                D3D11_QUERY_DATA_TIMESTAMP_DISJOINT dj = {};
                UINT64 t0 = 0, t1 = 0;
                while (g_ctx->GetData(qj, &dj, sizeof(dj), 0) != S_OK) {}
                while (g_ctx->GetData(q0, &t0, sizeof(t0), 0) != S_OK) {}
                while (g_ctx->GetData(q1, &t1, sizeof(t1), 0) != S_OK) {}
                printf("G3 %s sky view pass (192 x 108): %.4f ms per dispatch (64 timed)\n", which ? "the clouds' own" : "the land's",
                    dj.Disjoint ? -1.0 : (double)(t1 - t0) * 1000.0 / (double)dj.Frequency / 64.0);
            }
            st.res->Release();
        }
        printf("DONE\n");
        return 0;
    }

    for (const Shot& s : kShots)
    {
        if (filter[0] && !strstr(s.name, filter))
        {
            continue;
        }
        Wx wx = kWx[s.wx];
        {
            const float* rf = kRegion[rgi];
            float x = (wx.cov - 0.7f) / 0.2f;
            x = x < 0.0f ? 0.0f : (x > 1.0f ? 1.0f : x);
            const float deck = x * x * (3.0f - 2.0f * x);
            wx.cov = wx.cov * rf[0] + (wx.cov - wx.cov * rf[0]) * deck;
            wx.base += rf[1];
            if (scale3 && s.wx == 0)   // the clear weather's fair-weather cumulus only (as the plugin)
            {
                wx.base = kRegionLcl[rgi];
            }
            wx.type += rf[2] * (1.0f - deck);
        }
        const float ground = kRegionGround[rgi];
        float agl = wx.base - ground;
        const float spacing = agl * 2.5f < 2500.0f ? 2500.0f : (agl * 2.5f > 7000.0f ? 7000.0f : agl * 2.5f);
        V3 sun = Dir(s.sunAz, s.sunEl);
        // atmosphere LUTs for this sun (state [0] = sun direction; passes 1..3 as the game runs them)
        float state[28 * 4] = {};
        state[0] = sun.x; state[1] = sun.y; state[2] = sun.z; state[3] = 1.0f;
        state[100] = sun.x; state[101] = sun.y; state[102] = sun.z; state[103] = 1.0f;   // [25] the sun the model is lit by
        Tex st = Structured(28, state);
        float sand = s.wx == 3 ? 1.0f : 0.0f;
        float acb[24] = { wx.haze, 1.1f, 1.0f, 1.0f, 1.0f, 1.0f + 0.5f * sand, 1.0f + 2.0f * sand, 0.8f, 0, 0, 0, 0, 0, 0, 0, 0,
            0, 0, 0, 0, 1.0f, 0.0698f, 0, 0 };   // [20] day, [21] sin 4 deg (atmo_sky_cs g_sun3)
        g_ctx->UpdateSubresource(atmoCb, 0, nullptr, acb, 0, 0);
        g_ctx->CSSetConstantBuffers(0, 1, &atmoCb);
        g_ctx->CSSetSamplers(0, 1, &clampS);
        const UINT groups[4][2] = { { 0, 0 }, { 256 / 8, 64 / 8 }, { 32 / 8, 32 / 8 }, { 192 / 8, (108 + 7) / 8 } };
        for (int p = 1; p <= 3; ++p)
        {
            ID3D11ShaderResourceView* in[3] = { p >= 2 ? lut[0].srv : nullptr, p >= 3 ? lut[1].srv : nullptr, nullptr };
            ID3D11UnorderedAccessView* u[2] = { st.uav, lut[p - 1].uav };
            g_ctx->CSSetShaderResources(0, 3, in);
            g_ctx->CSSetUnorderedAccessViews(0, 2, u, nullptr);
            g_ctx->CSSetShader(atmoCs[p], nullptr, 0);
            g_ctx->Dispatch(groups[p][0], groups[p][1], 1);
            Unbind();
        }

        // cloud constants
        V3 f = Dir(s.camYaw, s.camPitch);
        V3 r = Norm(Cross(Mk(0, 1, 0), f));
        V3 u = Cross(f, r);
        float tx = tanf(30.0f * kPi / 180.0f), ty = tx * H / W;
        const bool hazeOn = argc > 5 ? atoi(argv[5]) != 0 : true;
        float cc[17][4] = {
            { wx.base, 9000.0f, 32000.0f, 9000.0f },              // base, top, weather tile, cirrus altitude
            { 0.0f, 0.0f, 0.0f, 0.0f },                           // wind offsets
            { 7000.0f, 500.0f, 0.55f, 0.08f },                    // base tile, detail tile, erosion, extinction
            { wx.cov, wx.type, wx.wet, wx.cirrus },
            { 0.8f, -0.3f, 0.25f, 0.5f },                          // phase forward g, backward g, backward weight, octave factor
            { 0.8f, 1.0f, 1.0f, wx.haze },                        // ambient, powder, sun scale, haze
            { sun.x, sun.y, sun.z, evolveT },                     // w formation time (s)
            { 0.0f, ground + s.camH, 0.0f, 0.0f },
            { r.x * tx, r.y * tx, r.z * tx, formation > 0.5f ? wx.sheet : 0.0f },   // w mid-level sheet amount
            { u.x * ty, u.y * ty, u.z * ty, wx.sheetAlt },        // w its altitude (m)
            { f.x, f.y, f.z, formation },                         // w formation v2
            { (float)W, (float)H, 300.0f, 60000.0f },             // size, longest step (m), longest march
            { 0.0f, 0.0f, 0.0f, 0.0f },                           // game only (sample pattern, history)
            { hazeOn ? 3e-5f * wx.haze : 0.0f, hazeOn ? 1.0f : 0.0f, 0.0f, 50.0f },   // g_cHaze
            { scaleShader ? 1.0f : 0.0f, spacing, scaleForce, 0.0f },                  // g_cScale (cloud scale v3)
            { 0.0f, 1.0f, 0.0f, 0.0f },                           // g_cPath (one light path: game only; off here)
            { 0.0f, 0.0f, 0.0f, 0.0f },                           // g_cStab (steadier image: off here)
        };
        g_ctx->UpdateSubresource(cloudCb, 0, nullptr, cc, 0, 0);
        g_ctx->CSSetConstantBuffers(4, 1, &cloudCb);
        ID3D11SamplerState* smp[2] = { wrapS, clampS };
        g_ctx->CSSetSamplers(4, 2, smp);
        ID3D11ShaderResourceView* in6[5] = { base.srv, detail.srv, weather.srv, lut[0].srv, lut[2].srv };
        g_ctx->CSSetShaderResources(20, 5, in6);
        g_ctx->CSSetShader(ambCs, nullptr, 0);
        g_ctx->CSSetUnorderedAccessViews(0, 1, &amb.uav, nullptr);
        g_ctx->Dispatch(1, 1, 1);
        ID3D11UnorderedAccessView* nu = nullptr;
        g_ctx->CSSetUnorderedAccessViews(0, 1, &nu, nullptr);
        g_ctx->CSSetShaderResources(25, 1, &amb.srv);
        {
            // [3], [4] the sky light under the clouds (cloud_march_cs pass 0), for the haze and the shade
            D3D11_BUFFER_DESC sd = {};
            sd.ByteWidth = 80; sd.Usage = D3D11_USAGE_STAGING; sd.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
            ID3D11Buffer* st4 = nullptr;
            g_dev->CreateBuffer(&sd, nullptr, &st4);
            g_ctx->CopyResource(st4, amb.res);
            D3D11_MAPPED_SUBRESOURCE m4 = {};
            if (SUCCEEDED(g_ctx->Map(st4, 0, D3D11_MAP_READ, 0, &m4)))
            {
                const float* a4 = (const float*)m4.pData;
                printf("%s: under the clouds: clear sky passing %.3f, the clouds' own light / clear %.3f %.3f %.3f (valid %.0f %.0f)\n",
                    s.name, a4[16], a4[12], a4[13], a4[14], a4[15], a4[19]);
                g_ctx->Unmap(st4, 0);
            }
            st4->Release();
        }

        for (int fr = 0; fr < kFrames; ++fr)
        {
            cc[7][3] = (float)fr;
            g_ctx->UpdateSubresource(cloudCb, 0, nullptr, cc, 0, 0);
            if (fr == 0)
            {
                g_ctx->Begin(qj);
                g_ctx->End(q0);
            }
            g_ctx->CSSetShader(marchCs, nullptr, 0);
            g_ctx->CSSetUnorderedAccessViews(0, 1, &clouds.uav, nullptr);
            g_ctx->Dispatch((W + 7) / 8, (H + 7) / 8, 1);
            if (fr == 0)
            {
                g_ctx->End(q1);
                g_ctx->End(qj);
            }
            g_ctx->CSSetUnorderedAccessViews(0, 1, &nu, nullptr);
            float pa[4] = { 0.0f, (float)kFrames, fr > 0 ? 1.0f : 0.0f, 0.0f };
            g_ctx->UpdateSubresource(prevCb, 0, nullptr, pa, 0, 0);
            g_ctx->CSSetConstantBuffers(0, 1, &prevCb);
            g_ctx->CSSetShaderResources(0, 1, &clouds.srv);
            g_ctx->CSSetUnorderedAccessViews(0, 1, &acc.uav, nullptr);
            g_ctx->CSSetShader(accCs, nullptr, 0);
            g_ctx->Dispatch((W + 7) / 8, (H + 7) / 8, 1);
            g_ctx->CSSetUnorderedAccessViews(0, 1, &nu, nullptr);
            ID3D11ShaderResourceView* ns0 = nullptr;
            g_ctx->CSSetShaderResources(0, 1, &ns0);
        }

        for (int v = 0; v < 3; ++v)
        {
            if (v == 2 && strcmp(s.name, kShots[0].name) != 0)
            {
                continue;   // the weather map view once
            }
            float pv[4] = { s.exposure, 0, 0, 0 };
            g_ctx->UpdateSubresource(prevCb, 0, nullptr, pv, 0, 0);
            g_ctx->CSSetConstantBuffers(0, 1, &prevCb);
            g_ctx->CSSetShaderResources(0, 1, &acc.srv);
            g_ctx->CSSetUnorderedAccessViews(0, 1, &ldr.uav, nullptr);
            g_ctx->CSSetShader(prevCs[v], nullptr, 0);
            g_ctx->Dispatch((W + 7) / 8, (H + 7) / 8, 1);
            g_ctx->CSSetUnorderedAccessViews(0, 1, &nu, nullptr);
            ID3D11ShaderResourceView* ns = nullptr;
            g_ctx->CSSetShaderResources(0, 1, &ns);
            g_ctx->CopyResource(readback, ldr.res);
            D3D11_MAPPED_SUBRESOURCE m = {};
            g_ctx->Map(readback, 0, D3D11_MAP_READ, 0, &m);
            static const char* suffix[3] = { "", "_alpha", "_weathermap" };
            std::string path = std::string(outDir) + "\\cloud_" + s.name + suffix[v] + ".bgra";
            FILE* fo = nullptr;
            fopen_s(&fo, path.c_str(), "wb");
            for (UINT y = 0; y < H; ++y)
            {
                fwrite((const char*)m.pData + y * m.RowPitch, 4, W, fo);
            }
            fclose(fo);
            g_ctx->Unmap(readback, 0);
        }
        if (temporal)
        {
            // The game path (CLOUD_GAME): Fox-style camera rows in a cPSScene buffer (rows 8..10 = view axes with -dot(axis, eye)
            // in w, view +x pointing LEFT as Fox's negative x projection scale makes it; 20 eye; 21 = 1 / projection scale),
            // the atmosphere state with the sun, a quarter of the half-resolution pixels marched per frame, rebuilt with
            // reprojection while the camera turns 1.5 degrees per frame for 24 frames; it should end close to the reference above.
            static ID3D11ComputeShader* gcs[4] = {};
            if (gcs[0] == nullptr)
            {
                for (int p = 0; p < 4; ++p)
                {
                    char d[4];
                    sprintf_s(d, sizeof(d), "%d", p);
                    gcs[p] = Cs(march, "CLOUD_PASS", d, "CLOUD_GAME", "1");
                }
            }
            ID3D11ComputeShader* upCs = Cs(prev, "CLOUD_VIEW", "8");
            UINT cw = (W + 1) / 2, ch = (H + 1) / 2, qw = (cw + 1) / 2, qh = (ch + 1) / 2;
            Tex fresh = Tex2(qw, qh, DXGI_FORMAT_R16G16B16A16_FLOAT);
            Tex img[2] = { Tex2(cw, ch, DXGI_FORMAT_R16G16B16A16_FLOAT), Tex2(cw, ch, DXGI_FORMAT_R16G16B16A16_FLOAT) };
            Tex camB = Structured(8, nullptr);
            Tex ambG = Structured(5, nullptr);
            float stG[28 * 4] = {};
            stG[0] = sun.x; stG[1] = sun.y; stG[2] = sun.z; stG[3] = 1.0f;
            stG[100] = sun.x; stG[101] = sun.y; stG[102] = sun.z; stG[103] = 1.0f;   // [25] (CloudInit reads it in the game)
            // argv[10] = 1: [clouds] light_path on (its own sun [26] = the visible sun, the land's LUT at t27 as the game binds
            // it while the sun is above the floor): by day the image must equal the run without it
            const bool pathOn = argc > 10 && atoi(argv[10]) != 0;
            stG[104] = sun.x; stG[105] = sun.y; stG[106] = sun.z; stG[107] = 1.0f;   // [26] the visible sky's sun
            Tex stB = Structured(28, stG);
            ID3D11Buffer* sceneCb = Cb(30 * 16);
            ID3D11ShaderResourceView* n25dummy = nullptr;
            int cur = 0;
            const int kTurnFrames = 24;
            for (int fr = 0; fr < kTurnFrames; ++fr)
            {
                float yaw = s.camYaw - (kTurnFrames - 1 - fr) * 1.5f;
                V3 f2 = Dir(yaw, s.camPitch);
                V3 r2 = Norm(Cross(Mk(0, 1, 0), f2));
                V3 u2 = Cross(f2, r2);
                V3 eye = Mk(0.0f, ground + s.camH, 0.0f);
                auto dot3 = [](V3 a, V3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; };
                float sc[30][4] = {};
                float r8[4] = { -r2.x, -r2.y, -r2.z, dot3(r2, eye) };
                float r9[4] = { u2.x, u2.y, u2.z, -dot3(u2, eye) };
                float r10[4] = { f2.x, f2.y, f2.z, -dot3(f2, eye) };
                float r20[4] = { eye.x, eye.y, eye.z, 1.0f };
                float r21[4] = { -tx, ty, 0.0f, 0.0f };
                memcpy(sc[8], r8, 16); memcpy(sc[9], r9, 16); memcpy(sc[10], r10, 16); memcpy(sc[20], r20, 16); memcpy(sc[21], r21, 16);
                g_ctx->UpdateSubresource(sceneCb, 0, nullptr, sc, 0, 0);
                float gc[17][4];
                memcpy(gc, cc, sizeof(gc));
                gc[7][3] = (float)fr;
                float v11[4] = { (float)cw, (float)ch, 300.0f, 60000.0f };
                float v12[4] = { (float)(fr & 3), fr > 0 ? 1.0f : 0.0f, 0.35f, 0.06f };
                memcpy(gc[11], v11, 16);
                memcpy(gc[12], v12, 16);
                const float v15[4] = { pathOn ? 1.0f : 0.0f, 1.0f, 1.0f, 0.0f };
                memcpy(gc[15], v15, 16);
                g_ctx->UpdateSubresource(cloudCb, 0, nullptr, gc, 0, 0);
                g_ctx->CSSetConstantBuffers(2, 1, &sceneCb);
                g_ctx->CSSetConstantBuffers(4, 1, &cloudCb);
                g_ctx->CSSetSamplers(4, 2, smp);
                g_ctx->CSSetShaderResources(20, 5, in6);
                g_ctx->CSSetShaderResources(26, 1, &stB.srv);
                g_ctx->CSSetShaderResources(27, 1, pathOn ? &lut[2].srv : &n25dummy);
                ID3D11ShaderResourceView* n25 = nullptr;
                g_ctx->CSSetShaderResources(25, 1, &n25);
                g_ctx->CSSetShader(gcs[0], nullptr, 0);
                g_ctx->CSSetUnorderedAccessViews(0, 1, &ambG.uav, nullptr);
                g_ctx->Dispatch(1, 1, 1);
                g_ctx->CSSetUnorderedAccessViews(0, 1, &nu, nullptr);
                g_ctx->CSSetShaderResources(25, 1, &ambG.srv);
                g_ctx->CSSetShader(gcs[1], nullptr, 0);
                g_ctx->CSSetUnorderedAccessViews(0, 1, &fresh.uav, nullptr);
                g_ctx->Dispatch((qw + 7) / 8, (qh + 7) / 8, 1);
                g_ctx->CSSetUnorderedAccessViews(0, 1, &nu, nullptr);
                ID3D11ShaderResourceView* lo[3] = { fresh.srv, img[1 - cur].srv, camB.srv };
                g_ctx->CSSetShaderResources(0, 3, lo);
                g_ctx->CSSetShader(gcs[2], nullptr, 0);
                g_ctx->CSSetUnorderedAccessViews(0, 1, &img[cur].uav, nullptr);
                g_ctx->Dispatch((cw + 7) / 8, (ch + 7) / 8, 1);
                g_ctx->CSSetUnorderedAccessViews(0, 1, &nu, nullptr);
                ID3D11ShaderResourceView* n3[3] = {};
                g_ctx->CSSetShaderResources(0, 3, n3);
                g_ctx->CSSetShader(gcs[3], nullptr, 0);
                g_ctx->CSSetUnorderedAccessViews(0, 1, &camB.uav, nullptr);
                g_ctx->Dispatch(1, 1, 1);
                g_ctx->CSSetUnorderedAccessViews(0, 1, &nu, nullptr);
                cur = 1 - cur;
            }
            // upsample the last image into acc (full-resolution constants again), then the usual composite
            g_ctx->UpdateSubresource(cloudCb, 0, nullptr, cc, 0, 0);
            g_ctx->CSSetShaderResources(1, 1, &img[1 - cur].srv);
            g_ctx->CSSetUnorderedAccessViews(0, 1, &acc.uav, nullptr);
            g_ctx->CSSetShader(upCs, nullptr, 0);
            g_ctx->Dispatch((W + 7) / 8, (H + 7) / 8, 1);
            g_ctx->CSSetUnorderedAccessViews(0, 1, &nu, nullptr);
            ID3D11ShaderResourceView* n1 = nullptr;
            g_ctx->CSSetShaderResources(1, 1, &n1);
            float pv[4] = { s.exposure, 0, 0, 0 };
            g_ctx->UpdateSubresource(prevCb, 0, nullptr, pv, 0, 0);
            g_ctx->CSSetConstantBuffers(0, 1, &prevCb);
            g_ctx->CSSetShaderResources(0, 1, &acc.srv);
            g_ctx->CSSetUnorderedAccessViews(0, 1, &ldr.uav, nullptr);
            g_ctx->CSSetShader(prevCs[0], nullptr, 0);
            g_ctx->Dispatch((W + 7) / 8, (H + 7) / 8, 1);
            g_ctx->CSSetUnorderedAccessViews(0, 1, &nu, nullptr);
            g_ctx->CSSetShaderResources(0, 1, &n1);
            g_ctx->CopyResource(readback, ldr.res);
            D3D11_MAPPED_SUBRESOURCE m = {};
            g_ctx->Map(readback, 0, D3D11_MAP_READ, 0, &m);
            std::string path = std::string(outDir) + "\\cloud_" + s.name + "_gamepath.bgra";
            FILE* fo = nullptr;
            fopen_s(&fo, path.c_str(), "wb");
            for (UINT y = 0; y < H; ++y)
            {
                fwrite((const char*)m.pData + y * m.RowPitch, 4, W, fo);
            }
            fclose(fo);
            g_ctx->Unmap(readback, 0);
            printf("%-22s game path: %d frames, turning 1.5 deg/frame, image %ux%u\n", s.name, kTurnFrames, cw, ch);
        }
        D3D11_QUERY_DATA_TIMESTAMP_DISJOINT dj = {};
        UINT64 t0 = 0, t1 = 0;
        while (g_ctx->GetData(qj, &dj, sizeof(dj), 0) != S_OK) {}
        g_ctx->GetData(q0, &t0, sizeof(t0), 0);
        g_ctx->GetData(q1, &t1, sizeof(t1), 0);
        printf("%-22s march %.2f ms at %ux%u (one frame, full resolution; image = %d frames averaged)\n", s.name,
            dj.Disjoint ? -1.0 : (double)(t1 - t0) * 1000.0 / (double)dj.Frequency, W, H, kFrames);
        Unbind();
        st.res->Release();
    }
    printf("DONE\n");
    return 0;
}
