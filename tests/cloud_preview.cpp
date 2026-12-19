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
#include <cmath>
#include <cstdio>
#include <cstring>
#include <algorithm>
#include <string>
#include <vector>

#pragma comment(lib, "d3d11.lib")
#pragma comment(lib, "d3dcompiler.lib")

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
    Tex t = {};
    D3D11_TEXTURE3D_DESC d = {};
    d.Width = n; d.Height = n; d.Depth = n; d.MipLevels = 1; d.Format = fmt;
    d.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS;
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
    // toward the sun with broken cloud around it (the droplet phase, ADR-0070 am. 15: the glow near the sun, silver linings)
    { "clear_towards_sun",    0,   0.0f, 14.0f,   0.0f, 10.0f,  40.0f,  4.0f },
    { "storm_towards_sun",    5,   0.0f, 16.0f,   0.0f, 12.0f,  40.0f,  4.0f },
    // dawn, clear, looking up across the sun (screenshot 20261030134537, 06:37: the mid-level sheet, ADR-0070 am. 16)
    { "clear_dawn_up",        0, 270.0f,  8.0f,   0.0f, 35.0f,  40.0f,  8.0f },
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
    // shape light (ADR-0070 am. 14, g_cShapeL): argv[10] strength (0 = off), [11] the diffuse light's weight at the outline,
    // [12] deep inside, [13] 1 = debug view (the depth inside the clouds as grey)
    const float shapeS = argc > 10 ? (float)atof(argv[10]) : 0.0f;
    const float shapeEdge = argc > 11 ? (float)atof(argv[11]) : 0.35f;
    const float shapeCore = argc > 12 ? (float)atof(argv[12]) : 1.0f;
    const float shapeDebug = argc > 13 ? (float)atof(argv[13]) : 0.0f;
    // droplet phase (ADR-0070 am. 15, g_cMie): argv[14] strength (0 = off), [15] droplet diameter (um), [16] the peak's largest g
    const float mieS = argc > 14 ? (float)atof(argv[14]) : 0.0f;
    const float mieD = argc > 15 ? (float)atof(argv[15]) : 20.0f;
    const float mieCap = argc > 16 ? (float)atof(argv[16]) : 0.98f;
    // sheet v2 (ADR-0070 am. 16): argv[17] = 1: no mid-level sheet in the clear-sky weathers (the plugin's clouds_weather) and
    // its diffuse light by the sun's height (g_cMie.w)
    const int sheetV2 = argc > 17 ? atoi(argv[17]) : 0;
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
    rd.Format = DXGI_FORMAT_R32G32B32A32_FLOAT;
    ID3D11Texture2D* accRead = nullptr;   // the averaged cloud image (HDR) for the statistics
    g_dev->CreateTexture2D(&rd, nullptr, &accRead);
    D3D11_QUERY_DESC qd = { D3D11_QUERY_TIMESTAMP, 0 };
    D3D11_QUERY_DESC qdj = { D3D11_QUERY_TIMESTAMP_DISJOINT, 0 };
    ID3D11Query *q0 = nullptr, *q1 = nullptr, *qj = nullptr;
    g_dev->CreateQuery(&qd, &q0);
    g_dev->CreateQuery(&qd, &q1);
    g_dev->CreateQuery(&qdj, &qj);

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
            { r.x * tx, r.y * tx, r.z * tx,
              formation > 0.5f && !(sheetV2 && (s.wx == 0 || s.wx == 3)) ? wx.sheet : 0.0f },   // w mid-level sheet amount
            { u.x * ty, u.y * ty, u.z * ty, wx.sheetAlt },        // w its altitude (m)
            { f.x, f.y, f.z, formation },                         // w formation v2
            { (float)W, (float)H, 300.0f, 60000.0f },             // size, longest step (m), longest march
            { 0.0f, 0.0f, 0.0f, 0.0f },                           // game only (sample pattern, history)
            { hazeOn ? 3e-5f * wx.haze : 0.0f, hazeOn ? 1.0f : 0.0f, 0.0f, 50.0f },   // g_cHaze
            { scaleShader ? 1.0f : 0.0f, spacing, scaleForce, 0.0f },                  // g_cScale (cloud scale v3)
            { shapeS, shapeEdge, shapeCore, shapeDebug },                               // g_cShapeL (shape light)
            { mieS, mieD, mieCap, sheetV2 ? 1.0f : 0.0f },                              // g_cMie (droplet phase; w sheet v2)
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

        {
            // statistics of the clouds' own light (rgb / opacity, luminance) where they are mostly opaque: its level and its
            // spread (p90 / p10), and the local contrast (mean |difference| to the right and lower neighbour / mean), so a
            // lighting change can be judged as "same level, more shape" in numbers
            g_ctx->CopyResource(accRead, acc.res);
            D3D11_MAPPED_SUBRESOURCE ma = {};
            if (SUCCEEDED(g_ctx->Map(accRead, 0, D3D11_MAP_READ, 0, &ma)))
            {
                std::vector<float> lum(W * H, -1.0f);
                std::vector<float> vals;
                double sum = 0.0;
                for (UINT y = 0; y < H; ++y)
                {
                    const float* row = (const float*)((const char*)ma.pData + y * ma.RowPitch);
                    for (UINT x = 0; x < W; ++x)
                    {
                        const float* c = row + x * 4;
                        float op = 1.0f - c[3];
                        if (op > 0.5f)
                        {
                            float l = (0.2126f * c[0] + 0.7152f * c[1] + 0.0722f * c[2]) / op;
                            lum[y * W + x] = l;
                            vals.push_back(l);
                            sum += l;
                        }
                    }
                }
                // the clouds' light (premultiplied: thin cloud counts) in rings around the sun
                double ring[3] = {};
                size_t ringN[3] = {};
                {
                    const float* base0 = (const float*)ma.pData;
                    for (UINT y = 0; y < H; ++y)
                    {
                        const float* row = (const float*)((const char*)base0 + y * ma.RowPitch);
                        for (UINT x = 0; x < W; ++x)
                        {
                            const float* c = row + x * 4;
                            if (1.0f - c[3] < 0.02f)
                            {
                                continue;
                            }
                            float nx = (x + 0.5f) / W * 2.0f - 1.0f, ny = (y + 0.5f) / H * 2.0f - 1.0f;
                            V3 dv = Norm(Mk(f.x + nx * r.x * tx - ny * u.x * ty, f.y + nx * r.y * tx - ny * u.y * ty,
                                f.z + nx * r.z * tx - ny * u.z * ty));
                            float cs = dv.x * sun.x + dv.y * sun.y + dv.z * sun.z;
                            float ang = acosf(cs > 1.0f ? 1.0f : (cs < -1.0f ? -1.0f : cs)) * 180.0f / kPi;
                            int k = ang < 3.0f ? 0 : (ang < 10.0f ? 1 : (ang < 30.0f ? 2 : -1));
                            if (k >= 0)
                            {
                                ring[k] += 0.2126f * c[0] + 0.7152f * c[1] + 0.0722f * c[2];
                                ringN[k]++;
                            }
                        }
                    }
                }
                g_ctx->Unmap(accRead, 0);
                if (ringN[0] + ringN[1] + ringN[2] > 0)
                {
                    printf("%-22s near the sun: 0-3 deg %.4f (%zu px), 3-10 deg %.4f (%zu px), 10-30 deg %.4f (%zu px)\n", s.name,
                        ringN[0] ? ring[0] / ringN[0] : 0.0, ringN[0], ringN[1] ? ring[1] / ringN[1] : 0.0, ringN[1],
                        ringN[2] ? ring[2] / ringN[2] : 0.0, ringN[2]);
                }
                double dsum = 0.0;
                size_t dn = 0;
                for (UINT y = 0; y + 1 < H; ++y)
                    for (UINT x = 0; x + 1 < W; ++x)
                    {
                        float a = lum[y * W + x], b = lum[y * W + x + 1], c2 = lum[(y + 1) * W + x];
                        if (a >= 0.0f && b >= 0.0f && c2 >= 0.0f)
                        {
                            dsum += fabs(a - b) + fabs(a - c2);
                            dn += 2;
                        }
                    }
                if (!vals.empty())
                {
                    std::sort(vals.begin(), vals.end());
                    const size_t n = vals.size();
                    const double mean = sum / n;
                    printf("%-22s stats: cloud px %.1f %%, light mean %.4f p10 %.4f p50 %.4f p90 %.4f, p90/p10 %.2f, local contrast %.4f\n",
                        s.name, 100.0 * n / (W * H), mean, vals[n / 10], vals[n / 2], vals[n * 9 / 10],
                        vals[n / 10] > 0.0f ? vals[n * 9 / 10] / vals[n / 10] : 0.0, dn ? dsum / dn / mean : 0.0);
                }
                else
                {
                    printf("%-22s stats: no opaque cloud\n", s.name);
                }
            }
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
            Tex stB = Structured(28, stG);
            ID3D11Buffer* sceneCb = Cb(30 * 16);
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
                g_ctx->UpdateSubresource(cloudCb, 0, nullptr, gc, 0, 0);
                g_ctx->CSSetConstantBuffers(2, 1, &sceneCb);
                g_ctx->CSSetConstantBuffers(4, 1, &cloudCb);
                g_ctx->CSSetSamplers(4, 2, smp);
                g_ctx->CSSetShaderResources(20, 5, in6);
                g_ctx->CSSetShaderResources(26, 1, &stB.srv);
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
