// Ocean lab: ocean v2, the GodotOceanWaves port (2Retr0 / Ethan Truong, MIT, https://github.com/2Retr0/GodotOceanWaves).
// Runs src/shaders/custom/ocean2_waves_cs.hlsl the way assets/water/wave_generator.gd + water.gd drive it, draws with
// tests/ocean2_lab.hlsl, and gives every parameter of the demo a slider. Defaults = the demo scene (main.tscn): three
// cascades (88 m / 57 m / 16 m), depth 20 m, map 512 (the demo: 1024), sun 10.5 deg up ahead of the camera, fog 200-350 m,
// Filmic + BCS. Included by tests/ocean_lab.cpp after its helpers (g_dev, g_ctx, Compile, Cb).
#pragma once
#include <wincodec.h>
#pragma comment(lib, "windowscodecs.lib")
#pragma comment(lib, "ole32.lib")

struct Ocean2Cascade
{
    float tile = 50.0f, dispScale = 1.0f, normalScale = 1.0f;
    float wind = 20.0f, windDir = 0.0f, fetch = 550.0f, swell = 0.8f, spread = 0.2f, detail = 1.0f;
    float whitecap = 0.5f, foamAmount = 5.0f;
    int seed[2] = { 0, 0 };
    float time = 0.0f;
    bool dirty = true;
};

struct Ocean2Lab
{
    // ---- settings (wave_cascade_parameters.gd / water.gd / main.tscn)
    int numCascades = 3;
    Ocean2Cascade c[4];
    float depth = 20.0f;                                   // wave_generator.gd DEPTH
    float waterSrgb[3] = { 0.1f, 0.15f, 0.18f };            // water.gd water_color (sRGB)
    float foamSrgb[3] = { 0.73f, 0.67f, 0.62f };            // water.gd foam_color (sRGB)
    float roughness = 0.65f, normalStrength = 1.0f;          // mat_water.tres
    float sunEnergy = 1.0f, ambientEnergy = 1.0f;            // DirectionalLight3D energy 1 (x pi in Godot), sky contribution 1
    float waveHeight = 1.0f;                               // x every cascade's displacement scale (the game's "Wave height")
    float waveSize = 1.0f;                                 // x every tile length and height together (bigger waves move slower)
    float antiTile = 0.0f;                                 // tiling breakup (0 = the port's exact tiles)
    bool skyLight = true;                                  // game shaders: the sun's strength from the sky brightness
    float glint = 1.0f, transl = 0.0f, rainTest = 0.0f;    // game shaders: sun glint, the old translucency (archived), rain
    bool physLight = true;                                 // game shaders: physical water light (single scattering + deep body)
    int scatterSteps = 8;
    float scatterDist = 3.0f, scatterG = 0.9f, scatter = 1.0f, body = 2.0f, scatterFar = 150.0f;
    float translSrgb[3] = { 0.25f, 0.7f, 0.6f };
    float gameSun = 1.0f, gameSky = 1.0f, gameRefl = 1.0f;  // the game shaders' sun / sky ambient / reflection strengths
    float farEnd = 0.0f;                                   // far field: waves to this distance (m); 0 = Godot's 150 m falloff
    float farRoughness = 0.6f;                             // roughness added where the normals are filtered (far mode)
    bool platform = true;                                  // the Mother-Base-like deck and legs (ocean2_lab.hlsl platform_ps)
    float contactWidth = 1.5f, contactStrength = 1.0f;     // contact foam where the water meets the legs
    bool fog = true;
    float fogBegin = 200.0f, fogEnd = 350.0f, fogCurve = 0.25f, fogDensity = 1.0f;
    float fogSrgb[3] = { 0.272954f, 0.419272f, 0.484632f };
    float fogAerial = 0.626f, fogSunScatter = 0.05f;
    float exposure = 1.0f, brightness = 0.85f, contrast = 1.07f, saturation = 1.5f;
    float skyRotation = 0.0f;
    float timeScale = 1.0f;
    int debugView = 0;
    int mapSize = 512, wantMapSize = 512;
    // ---- GPU
    ID3D11ComputeShader *csSpectrum = nullptr, *csModulate = nullptr, *csButterfly = nullptr, *csFft = nullptr, *csTranspose = nullptr, *csUnpack = nullptr;
    ID3D11VertexShader *vsGrid = nullptr, *vsSky = nullptr;
    ID3D11PixelShader *psWater = nullptr, *psSky = nullptr, *psPlatform = nullptr;
    ID3D11Texture2D* zTex = nullptr;                       // the platform's view depth (R32), read by the water
    ID3D11RenderTargetView* zRtv = nullptr;
    ID3D11ShaderResourceView* zSrv = nullptr;
    UINT zW = 0, zH = 0;
    ID3D11DepthStencilState* dsWrite = nullptr;
    ID3D11Texture2D *spectrumTex = nullptr, *dispTex = nullptr, *normTex = nullptr;
    ID3D11ShaderResourceView *spectrumSrv = nullptr, *dispSrv = nullptr, *normSrv = nullptr, *butterflySrv = nullptr, *fftSrv = nullptr, *skySrv = nullptr;
    ID3D11UnorderedAccessView *spectrumUav = nullptr, *dispUav = nullptr, *normUav = nullptr, *butterflyUav = nullptr, *fftUav = nullptr;
    ID3D11Buffer *butterflyBuf = nullptr, *fftBuf = nullptr, *csCb = nullptr, *drawCb = nullptr;
    ID3D11SamplerState *sLinearWrap = nullptr, *sSky = nullptr;
    ID3D11DepthStencilState *dsWater = nullptr, *dsOff = nullptr;
    ID3D11RasterizerState *rsSolid = nullptr, *rsWire = nullptr;
    std::string status;
    bool ok = false, typedLoad = false;
    float hs = 0.0f;
    int frame = 0;
    ID3D11Texture2D* hsStage = nullptr;

    static void Rel(IUnknown*& p) { if (p) { p->Release(); p = nullptr; } }
    template <class T> static void R(T*& p) { if (p) { p->Release(); p = nullptr; } }

    void Defaults()
    {
        // main.tscn: the demo's three cascades (Resource_adqv5, Resource_luhq0, Resource_83u3u)
        Ocean2Cascade a; a.tile = 88; a.dispScale = 1.0f; a.normalScale = 1.0f; a.wind = 10; a.windDir = 20; a.fetch = 150; a.swell = 0.8f; a.spread = 0.2f; a.detail = 1; a.whitecap = 0.5f; a.foamAmount = 8;
        Ocean2Cascade b; b.tile = 57; b.dispScale = 0.75f; b.normalScale = 1.0f; b.wind = 5; b.windDir = 15; b.fetch = 150; b.swell = 0.8f; b.spread = 0.4f; b.detail = 1; b.whitecap = 0.5f; b.foamAmount = 0;
        Ocean2Cascade d; d.tile = 16; d.dispScale = 0.0f; d.normalScale = 0.25f; d.wind = 20; d.windDir = 20; d.fetch = 550; d.swell = 0.8f; d.spread = 0.4f; d.detail = 1; d.whitecap = 0.25f; d.foamAmount = 3;
        c[0] = a; c[1] = b; c[2] = d; c[3] = Ocean2Cascade();
        numCascades = 3;
        // water.gd: seeds from an RNG seeded 1234 in [-10000, 10000] (values not reproducible here: fixed ones), start
        // times 120 + pi i so the cascades do not line up
        const int seeds[4][2] = { { 4721, -2210 }, { -8113, 615 }, { 3392, 9050 }, { -517, -6644 } };
        for (int i = 0; i < 4; ++i) { c[i].seed[0] = seeds[i][0]; c[i].seed[1] = seeds[i][1]; c[i].time = 120.0f + 3.14159265f * i; c[i].dirty = true; }
        depth = 20.0f;
        waterSrgb[0] = 0.1f; waterSrgb[1] = 0.15f; waterSrgb[2] = 0.18f;
        foamSrgb[0] = 0.73f; foamSrgb[1] = 0.67f; foamSrgb[2] = 0.62f;
        roughness = 0.65f; normalStrength = 1.0f; sunEnergy = 1.0f; ambientEnergy = 1.0f;
        fog = true; fogBegin = 200; fogEnd = 350; fogCurve = 0.25f; fogDensity = 1.0f; fogAerial = 0.626f; fogSunScatter = 0.05f;
        fogSrgb[0] = 0.272954f; fogSrgb[1] = 0.419272f; fogSrgb[2] = 0.484632f;
        exposure = 1.0f; brightness = 0.85f; contrast = 1.07f; saturation = 1.5f;
        farEnd = 0.0f; farRoughness = 0.6f; antiTile = 0.0f; waveSize = 1.0f; waveHeight = 1.0f;
    }

    // a 4th cascade of long swell (1 km tile, a 15 m/s 1000 km sea, scaled down): shapes the far sea, not the near one
    void FarSwell()
    {
        Ocean2Cascade f;
        f.tile = 1000; f.dispScale = 0.25f; f.normalScale = 0.4f; f.wind = 15; f.windDir = 25; f.fetch = 1000; f.swell = 1.0f;
        f.spread = 0.1f; f.detail = 1; f.whitecap = 2.0f; f.foamAmount = 0;
        f.seed[0] = c[3].seed[0]; f.seed[1] = c[3].seed[1]; f.time = c[3].time;
        c[3] = f;
        numCascades = 4;
    }

    // Mother Base as seen from the deck: no near fog (the game's own fog takes over), waves to the horizon, far swell
    void MotherBase()
    {
        Defaults();
        FarSwell();
        farEnd = 4000.0f;
        antiTile = 1.0f;
        fog = false;
        waveSize = 0.4f;     // the game's Mother Base defaults (ocean2_wave_size / ocean2_wave_height)
        waveHeight = 0.5f;
    }

    static float SrgbToLinear(float c) { return c <= 0.04045f ? c / 12.92f : powf((c + 0.055f) / 1.055f, 2.4f); }

    // wave_generator.gd
    static float JonswapAlpha(float wind, float fetchM) { return 0.076f * powf(wind * wind / (fetchM * 9.81f), 0.22f); }
    static float JonswapPeak(float wind, float fetchM) { return 22.0f * powf(9.81f * 9.81f / (wind * fetchM), 1.0f / 3.0f); }

    void ReleaseSim()
    {
        R(spectrumTex); R(dispTex); R(normTex); R(spectrumSrv); R(dispSrv); R(normSrv); R(butterflySrv); R(fftSrv);
        R(spectrumUav); R(dispUav); R(normUav); R(butterflyUav); R(fftUav); R(butterflyBuf); R(fftBuf);
        R(csSpectrum); R(csModulate); R(csButterfly); R(csFft); R(csTranspose); R(csUnpack); R(hsStage);
    }

    bool MakeCs(const char* define, const char* entry, ID3D11ComputeShader** out)
    {
        char ms[16];
        _snprintf_s(ms, sizeof(ms), _TRUNCATE, "%d", mapSize);
        D3D_SHADER_MACRO m[3] = { { define, "1" }, { "MAP_SIZE", ms }, { nullptr, nullptr } };
        ID3DBlob* b = Compile("src\\shaders\\custom\\ocean2_waves_cs.hlsl", "cs_5_0", m, entry);
        if (!b) return false;
        g_dev->CreateComputeShader(b->GetBufferPointer(), b->GetBufferSize(), nullptr, out);
        b->Release();
        return *out != nullptr;
    }

    ID3D11Texture2D* MakeArray(DXGI_FORMAT fmt, ID3D11ShaderResourceView** srv, ID3D11UnorderedAccessView** uav, bool mips = false)
    {
        D3D11_TEXTURE2D_DESC td = {};
        td.Width = td.Height = (UINT)mapSize; td.MipLevels = mips ? 0 : 1; td.ArraySize = 4; td.Format = fmt; td.SampleDesc.Count = 1;
        td.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS | (mips ? D3D11_BIND_RENDER_TARGET : 0);
        td.MiscFlags = mips ? D3D11_RESOURCE_MISC_GENERATE_MIPS : 0;   // the far field samples them filtered (the UAV writes mip 0)
        ID3D11Texture2D* t = nullptr;
        g_dev->CreateTexture2D(&td, nullptr, &t);
        g_dev->CreateShaderResourceView(t, nullptr, srv);
        D3D11_UNORDERED_ACCESS_VIEW_DESC ud = {};
        ud.Format = fmt; ud.ViewDimension = D3D11_UAV_DIMENSION_TEXTURE2DARRAY; ud.Texture2DArray.ArraySize = 4;
        g_dev->CreateUnorderedAccessView(t, &ud, uav);
        return t;
    }

    ID3D11Buffer* MakeStructured(UINT stride, UINT count, ID3D11ShaderResourceView** srv, ID3D11UnorderedAccessView** uav)
    {
        D3D11_BUFFER_DESC bd = {};
        bd.ByteWidth = stride * count; bd.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS;
        bd.MiscFlags = D3D11_RESOURCE_MISC_BUFFER_STRUCTURED; bd.StructureByteStride = stride;
        ID3D11Buffer* b = nullptr;
        g_dev->CreateBuffer(&bd, nullptr, &b);
        g_dev->CreateShaderResourceView(b, nullptr, srv);
        g_dev->CreateUnorderedAccessView(b, nullptr, uav);
        return b;
    }

    struct CsCb
    {
        int seed[2]; float tile[2];
        float alpha, peak, wind, angle;
        float depth, swell, detail, spread;
        UINT cascade, mapSize, numStages;
        float heightScale;
        float time, whitecap, grow, decay;
    };

    void SetCs(const CsCb& cb)
    {
        g_ctx->UpdateSubresource(csCb, 0, nullptr, &cb, 0, 0);
        g_ctx->CSSetConstantBuffers(0, 1, &csCb);
    }

    static void Unbind()
    {
        ID3D11UnorderedAccessView* nu[2] = {};
        ID3D11ShaderResourceView* ns[1] = {};
        g_ctx->CSSetUnorderedAccessViews(0, 2, nu, nullptr);
        g_ctx->CSSetShaderResources(0, 1, ns);
    }

    bool InitSim()
    {
        ReleaseSim();
        mapSize = wantMapSize;
        UINT N = (UINT)mapSize, stages = 0;
        while ((1u << stages) < N) ++stages;
        if (!MakeCs("OCEAN2_SPECTRUM", "spectrum_main", &csSpectrum) || !MakeCs("OCEAN2_MODULATE", "modulate_main", &csModulate) ||
            !MakeCs("OCEAN2_BUTTERFLY", "butterfly_main", &csButterfly) || !MakeCs("OCEAN2_FFT", "fft_main", &csFft) ||
            !MakeCs("OCEAN2_TRANSPOSE", "transpose_main", &csTranspose) || !MakeCs("OCEAN2_UNPACK", "unpack_main", &csUnpack))
        {
            status = "ocean2_waves_cs.hlsl did not compile (see the console)";
            return false;
        }
        spectrumTex = MakeArray(DXGI_FORMAT_R32G32B32A32_FLOAT, &spectrumSrv, &spectrumUav);
        dispTex = MakeArray(DXGI_FORMAT_R16G16B16A16_FLOAT, &dispSrv, &dispUav, true);
        normTex = MakeArray(DXGI_FORMAT_R16G16B16A16_FLOAT, &normSrv, &normUav, true);
        { const FLOAT z[4] = {}; g_ctx->ClearUnorderedAccessViewFloat(normUav, z); g_ctx->ClearUnorderedAccessViewFloat(dispUav, z); }
        butterflyBuf = MakeStructured(16, stages * N, &butterflySrv, &butterflyUav);
        fftBuf = MakeStructured(8, 4 * N * N * 4 * 2, &fftSrv, &fftUav);
        // butterfly factors, once per map size
        CsCb cb = {};
        cb.mapSize = N; cb.numStages = stages;
        SetCs(cb);
        g_ctx->CSSetShader(csButterfly, nullptr, 0);
        g_ctx->CSSetUnorderedAccessViews(0, 1, &butterflyUav, nullptr);
        g_ctx->Dispatch(N / 2 / 64, stages, 1);
        Unbind();
        for (int i = 0; i < 4; ++i) c[i].dirty = true;
        D3D11_TEXTURE2D_DESC td = {};
        td.Width = td.Height = N; td.MipLevels = 1; td.ArraySize = 4; td.Format = DXGI_FORMAT_R16G16B16A16_FLOAT; td.SampleDesc.Count = 1;
        td.Usage = D3D11_USAGE_STAGING; td.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        g_dev->CreateTexture2D(&td, nullptr, &hsStage);
        return true;
    }

    // assets/skybox.png (Poly Haven "Evening Road 01 (Pure Sky)", CC0), fetched by tests\run_ocean_lab.bat into build\ocean_lab\godot
    void LoadSky()
    {
        R(skySrv);
        CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        IWICImagingFactory* f = nullptr;
        if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&f)))) return;
        IWICBitmapDecoder* dec = nullptr;
        IWICBitmapFrameDecode* fr = nullptr;
        IWICFormatConverter* conv = nullptr;
        UINT w = 0, h = 0;
        std::vector<unsigned char> px;
        if (SUCCEEDED(f->CreateDecoderFromFilename(L"build\\ocean_lab\\godot\\skybox.png", nullptr, GENERIC_READ, WICDecodeMetadataCacheOnDemand, &dec)) &&
            SUCCEEDED(dec->GetFrame(0, &fr)) && SUCCEEDED(f->CreateFormatConverter(&conv)) &&
            SUCCEEDED(conv->Initialize(fr, GUID_WICPixelFormat32bppRGBA, WICBitmapDitherTypeNone, nullptr, 0.0, WICBitmapPaletteTypeCustom)))
        {
            conv->GetSize(&w, &h);
            px.resize((size_t)w * h * 4);
            conv->CopyPixels(nullptr, w * 4, (UINT)px.size(), px.data());
        }
        if (conv) conv->Release();
        if (fr) fr->Release();
        if (dec) dec->Release();
        f->Release();
        if (px.empty())
        {
            // no panorama: a plain evening gradient so the lab still runs
            w = 64; h = 32;
            px.resize(w * h * 4);
            for (UINT y = 0; y < h; ++y)
                for (UINT x = 0; x < w; ++x)
                {
                    float t = (float)y / (h - 1);
                    unsigned char* p = &px[(y * w + x) * 4];
                    p[0] = (unsigned char)(120 + 100 * t); p[1] = (unsigned char)(150 + 60 * t); p[2] = (unsigned char)(200 - 40 * t); p[3] = 255;
                }
            status = "build\\ocean_lab\\godot\\skybox.png not found: a plain gradient sky (run tests\\run_ocean_lab.bat to fetch it)";
        }
        D3D11_TEXTURE2D_DESC td = {};
        td.Width = w; td.Height = h; td.MipLevels = 0; td.ArraySize = 1; td.Format = DXGI_FORMAT_R8G8B8A8_UNORM_SRGB; td.SampleDesc.Count = 1;
        td.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET; td.MiscFlags = D3D11_RESOURCE_MISC_GENERATE_MIPS;
        ID3D11Texture2D* t = nullptr;
        g_dev->CreateTexture2D(&td, nullptr, &t);
        g_ctx->UpdateSubresource(t, 0, nullptr, px.data(), w * 4, 0);
        g_dev->CreateShaderResourceView(t, nullptr, &skySrv);
        g_ctx->GenerateMips(skySrv);
        t->Release();
    }

    bool Init()
    {
        Defaults();
        UINT support = 0;
        D3D11_FEATURE_DATA_FORMAT_SUPPORT2 fs2 = { DXGI_FORMAT_R16G16B16A16_FLOAT, 0 };
        if (SUCCEEDED(g_dev->CheckFeatureSupport(D3D11_FEATURE_FORMAT_SUPPORT2, &fs2, sizeof(fs2)))) support = fs2.OutFormatSupport2;
        typedLoad = (support & D3D11_FORMAT_SUPPORT2_UAV_TYPED_LOAD) != 0;
        csCb = Cb(sizeof(CsCb));
        drawCb = Cb(26 * 16);
        ID3DBlob* b;
        if (!(b = Compile("tests\\ocean2_lab.hlsl", "vs_5_0", nullptr, "grid_vs"))) return false;
        g_dev->CreateVertexShader(b->GetBufferPointer(), b->GetBufferSize(), nullptr, &vsGrid); b->Release();
        if (!(b = Compile("tests\\ocean2_lab.hlsl", "ps_5_0", nullptr, "water_ps"))) return false;
        g_dev->CreatePixelShader(b->GetBufferPointer(), b->GetBufferSize(), nullptr, &psWater); b->Release();
        if (!(b = Compile("tests\\ocean2_lab.hlsl", "vs_5_0", nullptr, "sky_vs"))) return false;
        g_dev->CreateVertexShader(b->GetBufferPointer(), b->GetBufferSize(), nullptr, &vsSky); b->Release();
        if (!(b = Compile("tests\\ocean2_lab.hlsl", "ps_5_0", nullptr, "sky_ps"))) return false;
        g_dev->CreatePixelShader(b->GetBufferPointer(), b->GetBufferSize(), nullptr, &psSky); b->Release();
        if (!(b = Compile("tests\\ocean2_lab.hlsl", "ps_5_0", nullptr, "platform_ps"))) return false;
        g_dev->CreatePixelShader(b->GetBufferPointer(), b->GetBufferSize(), nullptr, &psPlatform); b->Release();
        D3D11_SAMPLER_DESC sd = {};
        sd.Filter = D3D11_FILTER_ANISOTROPIC; sd.MaxAnisotropy = 8;   // the far field's normals (SampleLevel ignores it)
        sd.AddressU = sd.AddressV = sd.AddressW = D3D11_TEXTURE_ADDRESS_WRAP; sd.MaxLOD = D3D11_FLOAT32_MAX;
        g_dev->CreateSamplerState(&sd, &sLinearWrap);
        sd.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR; sd.MaxAnisotropy = 1;
        sd.AddressV = D3D11_TEXTURE_ADDRESS_CLAMP;
        g_dev->CreateSamplerState(&sd, &sSky);
        D3D11_DEPTH_STENCIL_DESC dsd = {};
        dsd.DepthEnable = TRUE; dsd.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ALL; dsd.DepthFunc = D3D11_COMPARISON_GREATER_EQUAL;   // reversed Z, as the lab
        g_dev->CreateDepthStencilState(&dsd, &dsWater);
        dsd.DepthFunc = D3D11_COMPARISON_ALWAYS;
        g_dev->CreateDepthStencilState(&dsd, &dsWrite);
        dsd.DepthEnable = FALSE;
        g_dev->CreateDepthStencilState(&dsd, &dsOff);
        D3D11_RASTERIZER_DESC rd = {};
        rd.FillMode = D3D11_FILL_SOLID; rd.CullMode = D3D11_CULL_NONE; rd.DepthClipEnable = TRUE;
        g_dev->CreateRasterizerState(&rd, &rsSolid);
        rd.FillMode = D3D11_FILL_WIREFRAME;
        g_dev->CreateRasterizerState(&rd, &rsWire);
        LoadSky();
        ok = InitSim();
        if (getenv("OCEAN_LAB_O2PRESET") && strcmp(getenv("OCEAN_LAB_O2PRESET"), "mb") == 0) MotherBase();   // self-test
        if (getenv("OCEAN_LAB_O2SCALE")) sscanf_s(getenv("OCEAN_LAB_O2SCALE"), "%f %f", &waveSize, &waveHeight);   // self-test: "size height"
        if (getenv("OCEAN_LAB_O2RAIN")) rainTest = (float)atof(getenv("OCEAN_LAB_O2RAIN"));   // self-test
        if (getenv("OCEAN_LAB_O2DBG")) debugView = atoi(getenv("OCEAN_LAB_O2DBG"));   // self-test
        if (getenv("OCEAN_LAB_O2DIR")) { float a = (float)atof(getenv("OCEAN_LAB_O2DIR")); for (auto& k : c) { k.windDir = a; k.dirty = true; } }   // self-test
        if (getenv("OCEAN_LAB_O2SCATTER")) scatter = (float)atof(getenv("OCEAN_LAB_O2SCATTER"));   // self-test
        if (getenv("OCEAN_LAB_O2LIGHT")) { physLight = atoi(getenv("OCEAN_LAB_O2LIGHT")) == 1; if (atoi(getenv("OCEAN_LAB_O2LIGHT")) == 2) transl = 0.35f; }   // self-test: 1 physical, 0 port, 2 port + old translucency
        if (!typedLoad) status = "this GPU cannot read R16G16B16A16 UAVs (foam memory): foam may not accumulate";
        return ok;
    }

    // wave_generator.gd update() + _update(), every cascade every frame
    void Update(float dt)
    {
        if (!ok) return;
        if (wantMapSize != mapSize) ok = InitSim();
        if (!ok) return;
        UINT N = (UINT)mapSize, stages = 0;
        while ((1u << stages) < N) ++stages;
        dt *= timeScale / sqrtf(fmaxf(waveSize, 0.05f));   // bigger waves move slower (period ~ sqrt(length))
        for (int i = 0; i < numCascades; ++i)
        {
            Ocean2Cascade& k = c[i];
            k.time += dt;
            CsCb cb = {};
            cb.seed[0] = k.seed[0]; cb.seed[1] = k.seed[1]; cb.tile[0] = cb.tile[1] = k.tile;
            cb.alpha = JonswapAlpha(k.wind, k.fetch * 1e3f);
            cb.peak = JonswapPeak(k.wind, k.fetch * 1e3f);
            cb.wind = k.wind; cb.angle = k.windDir * 3.14159265f / 180.0f;
            cb.depth = depth; cb.swell = k.swell; cb.detail = k.detail; cb.spread = k.spread;
            cb.cascade = (UINT)i; cb.mapSize = N; cb.numStages = stages; cb.heightScale = waveHeight;
            cb.time = k.time; cb.whitecap = k.whitecap;
            // the constants normalise the foam parameters between 0 and 10 (wave_generator.gd)
            cb.grow = dt * k.foamAmount * 7.5f;
            cb.decay = dt * fmaxf(0.5f, 10.0f - k.foamAmount) * 1.15f;
            SetCs(cb);
            if (k.dirty)
            {
                g_ctx->CSSetShader(csSpectrum, nullptr, 0);
                g_ctx->CSSetUnorderedAccessViews(0, 1, &spectrumUav, nullptr);
                g_ctx->Dispatch(N / 16, N / 16, 1);
                Unbind();
                k.dirty = false;
            }
            g_ctx->CSSetShader(csModulate, nullptr, 0);
            g_ctx->CSSetShaderResources(0, 1, &spectrumSrv);
            g_ctx->CSSetUnorderedAccessViews(0, 1, &fftUav, nullptr);
            g_ctx->Dispatch(N / 16, N / 16, 1);
            Unbind();
            static int stopAfter = getenv("OCEAN_LAB_O2STAGE") ? atoi(getenv("OCEAN_LAB_O2STAGE")) : 99;   // self-test: 1 = after modulate
            if (stopAfter <= 1) continue;
            // rows, transpose, rows again (the second transpose is skipped: a quarter-turned wave field looks the same)
            g_ctx->CSSetShader(csFft, nullptr, 0);
            g_ctx->CSSetShaderResources(0, 1, &butterflySrv);
            g_ctx->CSSetUnorderedAccessViews(0, 1, &fftUav, nullptr);
            g_ctx->Dispatch(1, N, 4);
            Unbind();
            g_ctx->CSSetShader(csTranspose, nullptr, 0);
            g_ctx->CSSetUnorderedAccessViews(0, 1, &fftUav, nullptr);
            g_ctx->Dispatch(N / 32, N / 32, 4);
            Unbind();
            g_ctx->CSSetShader(csFft, nullptr, 0);
            g_ctx->CSSetShaderResources(0, 1, &butterflySrv);
            g_ctx->CSSetUnorderedAccessViews(0, 1, &fftUav, nullptr);
            g_ctx->Dispatch(1, N, 4);
            Unbind();
            g_ctx->CSSetShader(csUnpack, nullptr, 0);
            g_ctx->CSSetShaderResources(0, 1, &fftSrv);
            ID3D11UnorderedAccessView* u[2] = { dispUav, normUav };
            g_ctx->CSSetUnorderedAccessViews(0, 2, u, nullptr);
            g_ctx->Dispatch(N / 16, N / 16, 1);
            Unbind();
        }
        g_ctx->GenerateMips(dispSrv);
        g_ctx->GenerateMips(normSrv);
        ++frame;
    }

    // pv, view: the lab's matrices (rows); right / up / fwd + 1/fx, 1/fy for the sky rays
    void Render(ID3D11RenderTargetView* rtv, ID3D11DepthStencilView* dsv, const float pv[4][4], const float view[4][4],
                V3 eye, V3 right, V3 up, V3 fwd, float ifx, float ify, V3 sun, bool wire, float W, float H, float zn = 0.1f)
    {
        if (!ok) return;
        float cb[26][4] = {};
        memcpy(cb[0], pv, 64);
        memcpy(cb[4], view, 64);
        cb[8][0] = eye.x; cb[8][1] = eye.y; cb[8][2] = eye.z;
        cb[9][0] = sun.x; cb[9][1] = sun.y; cb[9][2] = sun.z; cb[9][3] = sunEnergy * 3.14159265f;
        cb[10][0] = cb[10][1] = cb[10][2] = 1.0f; cb[10][3] = ambientEnergy;
        for (int k = 0; k < 3; ++k) { cb[11][k] = SrgbToLinear(waterSrgb[k]); cb[12][k] = SrgbToLinear(foamSrgb[k]); cb[14][k] = SrgbToLinear(fogSrgb[k]); }
        cb[11][3] = roughness; cb[12][3] = normalStrength;
        cb[13][0] = fogBegin; cb[13][1] = fogEnd; cb[13][2] = fogCurve; cb[13][3] = fog ? fogDensity : 0.0f;
        cb[14][3] = fogAerial;
        cb[15][0] = exposure; cb[15][1] = brightness; cb[15][2] = contrast; cb[15][3] = saturation;
        cb[16][0] = (float)numCascades; cb[16][1] = (float)mapSize; cb[16][2] = skyRotation * 3.14159265f / 180.0f; cb[16][3] = fogSunScatter;
        for (int i = 0; i < 4; ++i) { cb[17 + i][0] = cb[17 + i][1] = 1.0f / fmaxf(c[i].tile * waveSize, 0.1f); cb[17 + i][2] = c[i].dispScale * waveHeight * waveSize; cb[17 + i][3] = c[i].normalScale; }
        cb[21][0] = right.x; cb[21][1] = right.y; cb[21][2] = right.z; cb[21][3] = ifx;
        cb[22][0] = up.x; cb[22][1] = up.y; cb[22][2] = up.z; cb[22][3] = ify;
        cb[23][0] = fwd.x; cb[23][1] = fwd.y; cb[23][2] = fwd.z; cb[23][3] = (float)debugView;
        cb[24][0] = platform ? 1.0f : 0.0f; cb[24][1] = contactWidth; cb[24][2] = platform ? contactStrength : 0.0f; cb[24][3] = zn;
        cb[25][0] = farEnd; cb[25][1] = farRoughness; cb[25][2] = antiTile;
        g_ctx->UpdateSubresource(drawCb, 0, nullptr, cb, 0, 0);
        D3D11_VIEWPORT vp = { 0, 0, W, H, 0, 1 };
        g_ctx->RSSetViewports(1, &vp);
        g_ctx->ClearDepthStencilView(dsv, D3D11_CLEAR_DEPTH, 0.0f, 0);
        g_ctx->OMSetRenderTargets(1, &rtv, dsv);
        g_ctx->OMSetBlendState(nullptr, nullptr, 0xffffffff);
        g_ctx->IASetInputLayout(nullptr);
        g_ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        g_ctx->VSSetConstantBuffers(0, 1, &drawCb);
        g_ctx->PSSetConstantBuffers(0, 1, &drawCb);
        ID3D11SamplerState* ss[2] = { sLinearWrap, sSky };
        g_ctx->VSSetSamplers(0, 2, ss);
        g_ctx->PSSetSamplers(0, 2, ss);
        ID3D11ShaderResourceView* sr[3] = { dispSrv, normSrv, skySrv };
        g_ctx->VSSetShaderResources(0, 3, sr);
        g_ctx->PSSetShaderResources(0, 3, sr);
        // sky (the demo's fog does not touch the sky: fog_sky_affect 0)
        g_ctx->RSSetState(rsSolid);
        g_ctx->OMSetDepthStencilState(dsOff, 0);
        g_ctx->VSSetShader(vsSky, nullptr, 0);
        g_ctx->PSSetShader(psSky, nullptr, 0);
        g_ctx->Draw(3, 0);
        // the platform: colour, its view depth (for the water's contact foam) and the depth buffer
        if (platform)
        {
            if (zW != (UINT)W || zH != (UINT)H)
            {
                R(zTex); R(zRtv); R(zSrv);
                D3D11_TEXTURE2D_DESC td = {};
                td.Width = zW = (UINT)W; td.Height = zH = (UINT)H; td.MipLevels = td.ArraySize = 1; td.Format = DXGI_FORMAT_R32_FLOAT;
                td.SampleDesc.Count = 1; td.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
                g_dev->CreateTexture2D(&td, nullptr, &zTex);
                g_dev->CreateRenderTargetView(zTex, nullptr, &zRtv);
                g_dev->CreateShaderResourceView(zTex, nullptr, &zSrv);
            }
            const FLOAT zero[4] = {};
            g_ctx->ClearRenderTargetView(zRtv, zero);
            ID3D11RenderTargetView* rts[2] = { rtv, zRtv };
            g_ctx->OMSetRenderTargets(2, rts, dsv);
            g_ctx->OMSetDepthStencilState(dsWrite, 0);
            g_ctx->PSSetShader(psPlatform, nullptr, 0);
            g_ctx->Draw(3, 0);
            g_ctx->OMSetRenderTargets(1, &rtv, dsv);
            g_ctx->PSSetShaderResources(3, 1, &zSrv);
        }
        // water
        g_ctx->RSSetState(wire ? rsWire : rsSolid);
        g_ctx->OMSetDepthStencilState(dsWater, 0);
        g_ctx->VSSetShader(vsGrid, nullptr, 0);
        g_ctx->PSSetShader(psWater, nullptr, 0);
        g_ctx->Draw((220u - 1u) * 256u * 6u, 0);
        ID3D11ShaderResourceView* ns[4] = {};
        g_ctx->VSSetShaderResources(0, 4, ns);
        g_ctx->PSSetShaderResources(0, 4, ns);
        g_ctx->RSSetState(rsSolid);
        // significant wave height of the displaced surface (4 sigma of the summed height x displacement scales), ~1 / s
        if (frame % 60 == 30 && hsStage)
        {
            D3D11_TEXTURE2D_DESC dd;
            dispTex->GetDesc(&dd);
            for (int i = 0; i < 4; ++i)
                g_ctx->CopySubresourceRegion(hsStage, D3D11CalcSubresource(0, i, 1), 0, 0, 0, dispTex, D3D11CalcSubresource(0, i, dd.MipLevels), nullptr);
            double s1 = 0.0, s2 = 0.0;
            std::vector<D3D11_MAPPED_SUBRESOURCE> m(numCascades);
            bool okm = true;
            for (int i = 0; i < numCascades; ++i) okm = okm && SUCCEEDED(g_ctx->Map(hsStage, D3D11CalcSubresource(0, i, 1), D3D11_MAP_READ, 0, &m[i]));
            if (okm)
            {
                auto h2f = [](unsigned short h) { unsigned e = (h >> 10) & 31, f = h & 1023; float v = e == 0 ? f / 1024.0f * powf(2.0f, -14.0f) : (1 + f / 1024.0f) * powf(2.0f, (float)e - 15.0f); return (h & 0x8000) ? -v : v; };
                for (int y = 0; y < mapSize; y += 2)
                    for (int x = 0; x < mapSize; x += 2)
                    {
                        double hh = 0.0;
                        for (int i = 0; i < numCascades; ++i) hh += h2f(((const unsigned short*)((const char*)m[i].pData + y * m[i].RowPitch))[x * 4 + 1]) * c[i].dispScale;
                        s1 += hh; s2 += hh * hh;
                    }
                double n = (double)(mapSize / 2) * (mapSize / 2);
                hs = 4.0f * (float)sqrt(fmax(s2 / n - (s1 / n) * (s1 / n), 0.0));
            }
            for (int i = 0; i < numCascades; ++i) if (okm) g_ctx->Unmap(hsStage, D3D11CalcSubresource(0, i, 1));
        }
    }

    // self-test (OCEAN_LAB_O2DEBUG): largest magnitude in each stage's output, cascade 0
    void DebugStats()
    {
        auto texMax = [&](ID3D11Texture2D* src, bool half) {
            D3D11_TEXTURE2D_DESC td;
            src->GetDesc(&td);
            td.ArraySize = 1; td.BindFlags = 0; td.MiscFlags = 0; td.Usage = D3D11_USAGE_STAGING; td.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
            ID3D11Texture2D* st = nullptr;
            g_dev->CreateTexture2D(&td, nullptr, &st);
            g_ctx->CopySubresourceRegion(st, 0, 0, 0, 0, src, 0, nullptr);
            D3D11_MAPPED_SUBRESOURCE m;
            float mx[4] = {};
            int nan = 0;
            if (SUCCEEDED(g_ctx->Map(st, 0, D3D11_MAP_READ, 0, &m)))
            {
                auto h2f = [](unsigned short h) { unsigned e = (h >> 10) & 31, f = h & 1023; float v = e == 0 ? f / 1024.0f * powf(2.0f, -14.0f) : (1 + f / 1024.0f) * powf(2.0f, (float)e - 15.0f); return (h & 0x8000) ? -v : v; };
                for (UINT y = 0; y < td.Height; ++y)
                    for (UINT x = 0; x < td.Width; ++x)
                        for (int k = 0; k < 4; ++k)
                        {
                            const char* row = (const char*)m.pData + y * m.RowPitch;
                            float v = half ? h2f(((const unsigned short*)row)[x * 4 + k]) : ((const float*)row)[x * 4 + k];
                            if (v != v) { if (nan++ == 0) printf("  first NaN at x %u y %u ch %d\n", x, y, k); continue; }
                            mx[k] = fmaxf(mx[k], fabsf(v));
                        }
                g_ctx->Unmap(st, 0);
            }
            st->Release();
            printf("  max |.| = %g %g %g %g, %d NaN\n", mx[0], mx[1], mx[2], mx[3], nan);
        };
        printf("ocean v2 spectrum:"); texMax(spectrumTex, false);
        printf("ocean v2 displacement:"); texMax(dispTex, true);
        printf("ocean v2 normal/foam:"); texMax(normTex, true);
        D3D11_BUFFER_DESC bd;
        fftBuf->GetDesc(&bd);
        bd.BindFlags = 0; bd.MiscFlags = 0; bd.Usage = D3D11_USAGE_STAGING; bd.CPUAccessFlags = D3D11_CPU_ACCESS_READ; bd.StructureByteStride = 0;
        ID3D11Buffer* st = nullptr;
        g_dev->CreateBuffer(&bd, nullptr, &st);
        g_ctx->CopyResource(st, fftBuf);
        D3D11_MAPPED_SUBRESOURCE m;
        if (SUCCEEDED(g_ctx->Map(st, 0, D3D11_MAP_READ, 0, &m)))
        {
            const float* f = (const float*)m.pData;
            size_t n = (size_t)mapSize * mapSize * 4;
            float a = 0, b = 0;
            size_t nanA = 0, nanB = 0;
            for (size_t i = 0; i < n * 2; ++i) { if (f[i] != f[i]) ++nanA; else a = fmaxf(a, fabsf(f[i])); }
            for (size_t i = n * 2; i < n * 4; ++i) { if (f[i] != f[i]) ++nanB; else b = fmaxf(b, fabsf(f[i])); }
            printf("ocean v2 fft buffer cascade 0: region 0 max %g (%zu NaN), region 1 max %g (%zu NaN)\n", a, nanA, b, nanB);
            g_ctx->Unmap(st, 0);
        }
        st->Release();
        butterflyBuf->GetDesc(&bd);
        bd.BindFlags = 0; bd.MiscFlags = 0; bd.Usage = D3D11_USAGE_STAGING; bd.CPUAccessFlags = D3D11_CPU_ACCESS_READ; bd.StructureByteStride = 0;
        g_dev->CreateBuffer(&bd, nullptr, &st);
        g_ctx->CopyResource(st, butterflyBuf);
        if (SUCCEEDED(g_ctx->Map(st, 0, D3D11_MAP_READ, 0, &m)))
        {
            const unsigned* u = (const unsigned*)m.pData;
            const float* f = (const float*)m.pData;
            for (int i = 0; i < 4; ++i) printf("  butterfly[%d] = %u %u %g %g\n", i, u[i * 4], u[i * 4 + 1], f[i * 4 + 2], f[i * 4 + 3]);
            int last = (int)(bd.ByteWidth / 16) - 1;
            printf("  butterfly[last=%d] = %u %u %g %g\n", last, u[last * 4], u[last * 4 + 1], f[last * 4 + 2], f[last * 4 + 3]);
            g_ctx->Unmap(st, 0);
        }
        st->Release();
    }

    // the game's b11 (src/shaders/common/ocean2_game.hlsli; the plugin fills the same in mgsvcs_ocean2.h)
    void GameCb(float o[15][4])
    {
        memset(o, 0, sizeof(float) * 60);
        for (int i = 0; i < 4; ++i) { o[i][0] = o[i][1] = 1.0f / fmaxf(c[i].tile * waveSize, 0.1f); o[i][2] = c[i].dispScale * waveHeight * waveSize; o[i][3] = c[i].normalScale; }
        o[4][0] = (float)numCascades; o[4][1] = (float)mapSize; o[4][2] = farEnd; o[4][3] = farRoughness;
        o[5][0] = roughness; o[5][1] = normalStrength; o[5][2] = gameSun; o[5][3] = gameSky;
        for (int k = 0; k < 3; ++k) { o[6][k] = SrgbToLinear(waterSrgb[k]); o[7][k] = SrgbToLinear(foamSrgb[k]); }
        o[6][3] = contactWidth; o[7][3] = contactStrength;
        o[8][0] = gameRefl; o[8][2] = (float)debugView; o[8][3] = 1.0f;
        o[9][0] = antiTile; o[9][1] = skyLight ? 1.0f : 0.0f;
        o[10][0] = glint; o[10][1] = transl; o[10][2] = 3.5f * waveSize * waveHeight; o[10][3] = rainTest;
        for (int k = 0; k < 3; ++k) o[11][k] = SrgbToLinear(translSrgb[k]);
        o[11][3] = 60.0f * rainTest;
        o[12][0] = physLight ? 1.0f : 0.0f; o[12][1] = (float)scatterSteps; o[12][2] = scatterDist; o[12][3] = scatterG;
        o[13][0] = scatter; o[13][1] = body; o[13][2] = scatterFar;
    }

    void Ui()
    {
        ImGui::Text("Wave height (displaced, Hs): %.2f m", hs);
        if (!status.empty()) ImGui::TextWrapped("%s", status.c_str());
        if (ImGui::Button("Godot demo values")) Defaults();
        ImGui::SameLine();
        if (ImGui::Button("Mother Base setup")) MotherBase();
        ImGui::SameLine();
        const char* sizes[] = { "256", "512", "1024" };
        int si = mapSize == 256 ? 0 : (mapSize == 512 ? 1 : 2);
        ImGui::SetNextItemWidth(80);
        if (ImGui::Combo("Map size", &si, sizes, 3)) wantMapSize = si == 0 ? 256 : (si == 1 ? 512 : 1024);
        ImGui::SliderFloat("Time speed##o2", &timeScale, 0.0f, 3.0f, "%.2f");
        ImGui::SliderFloat("Wave height (all cascades)", &waveHeight, 0.0f, 2.0f, "%.2f");
        ImGui::SliderFloat("Wave size (lengths and heights)", &waveSize, 0.25f, 4.0f, "%.2f", ImGuiSliderFlags_Logarithmic);
        ImGui::SliderFloat("Tiling breakup", &antiTile, 0.0f, 1.0f, "%.2f");
        ImGui::SliderFloat("Depth (m)", &depth, 1.0f, 200.0f, "%.0f", ImGuiSliderFlags_Logarithmic);
        if (ImGui::IsItemEdited()) for (auto& k : c) k.dirty = true;
        ImGui::SliderInt("Cascades", &numCascades, 1, 4);
        for (int i = 0; i < numCascades; ++i)
        {
            ImGui::PushID(i);
            char hdr[64];
            _snprintf_s(hdr, sizeof(hdr), _TRUNCATE, "Cascade %d (%.0f m tile)", i + 1, c[i].tile);
            if (ImGui::CollapsingHeader(hdr, i == 0 ? ImGuiTreeNodeFlags_DefaultOpen : 0))
            {
                Ocean2Cascade& k = c[i];
                bool d = false;
                d |= ImGui::SliderFloat("Tile length (m)", &k.tile, 2.0f, 1000.0f, "%.0f", ImGuiSliderFlags_Logarithmic);
                ImGui::SliderFloat("Displacement scale", &k.dispScale, 0.0f, 2.0f, "%.2f");
                ImGui::SliderFloat("Normal scale", &k.normalScale, 0.0f, 2.0f, "%.2f");
                d |= ImGui::SliderFloat("Wind speed (m/s)", &k.wind, 0.1f, 40.0f, "%.1f");
                d |= ImGui::SliderFloat("Wind direction", &k.windDir, -360.0f, 360.0f, "%.0f deg");
                d |= ImGui::SliderFloat("Fetch (km)", &k.fetch, 1.0f, 2000.0f, "%.0f", ImGuiSliderFlags_Logarithmic);
                d |= ImGui::SliderFloat("Swell", &k.swell, 0.0f, 2.0f, "%.2f");
                d |= ImGui::SliderFloat("Spread", &k.spread, 0.0f, 1.0f, "%.2f");
                d |= ImGui::SliderFloat("Detail", &k.detail, 0.0f, 1.0f, "%.2f");
                ImGui::SliderFloat("Whitecap", &k.whitecap, 0.0f, 2.0f, "%.2f");
                ImGui::SliderFloat("Foam amount", &k.foamAmount, 0.0f, 10.0f, "%.1f");
                float wpk = JonswapPeak(k.wind, k.fetch * 1e3f);
                ImGui::TextDisabled("JONSWAP peak: %.0f m waves", 2.0f * 3.14159265f * 9.81f / (wpk * wpk));
                if (d) k.dirty = true;
            }
            ImGui::PopID();
        }
        if (ImGui::CollapsingHeader("Water shading (Atlas / Godot)", ImGuiTreeNodeFlags_DefaultOpen))
        {
            ImGui::ColorEdit3("Water colour", waterSrgb, ImGuiColorEditFlags_NoInputs);
            ImGui::SameLine();
            ImGui::ColorEdit3("Foam colour", foamSrgb, ImGuiColorEditFlags_NoInputs);
            ImGui::SliderFloat("Roughness", &roughness, 0.05f, 1.0f, "%.2f");
            ImGui::SliderFloat("Normal strength", &normalStrength, 0.0f, 1.0f, "%.2f");
            ImGui::SliderFloat("Sun energy", &sunEnergy, 0.0f, 4.0f, "%.2f");
            ImGui::SliderFloat("Sky (ambient + reflection)", &ambientEnergy, 0.0f, 3.0f, "%.2f");
            ImGui::SliderFloat("Sky rotation", &skyRotation, -180.0f, 180.0f, "%.0f deg");
            ImGui::Combo("View##o2", &debugView, "Final\0Normals\0Foam\0Height\0");
        }
        if (ImGui::CollapsingHeader("Far field (waves to the horizon)", ImGuiTreeNodeFlags_DefaultOpen))
        {
            bool on = farEnd > 0.0f;
            if (ImGui::Checkbox("Waves to the horizon", &on)) farEnd = on ? 4000.0f : 0.0f;
            if (on)
            {
                ImGui::SliderFloat("Waves to (m)", &farEnd, 300.0f, 20000.0f, "%.0f", ImGuiSliderFlags_Logarithmic);
                ImGui::SliderFloat("Far roughness", &farRoughness, 0.0f, 1.0f, "%.2f");
            }
            ImGui::TextDisabled(on ? "Mipmapped waves and normals, full height to half the distance." : "Off: Godot's own (flat past ~150 m, hidden by its fog).");
            if (numCascades < 4 && ImGui::Button("Add a far swell cascade")) { FarSwell(); }
        }
        if (ImGui::CollapsingHeader("Platform (Mother Base legs)", ImGuiTreeNodeFlags_DefaultOpen))
        {
            ImGui::Checkbox("Deck and legs", &platform);
            ImGui::SliderFloat("Contact foam width (m)", &contactWidth, 0.1f, 6.0f, "%.2f");
            ImGui::SliderFloat("Contact foam strength", &contactStrength, 0.0f, 2.0f, "%.2f");
            ImGui::TextDisabled("The waves pass through the legs (no interaction yet):\nthe foam band rises and falls with each wave.");
        }
        if (ImGui::CollapsingHeader("In the game (the game shaders model)"))
        {
            ImGui::Checkbox("Sun strength from the game's sky (Godot's sun : sky ratio)", &skyLight);
            ImGui::SliderFloat("Sun on the water", &gameSun, 0.0f, 3.0f, "%.2f");
            ImGui::SliderFloat("Sky light on the water", &gameSky, 0.0f, 3.0f, "%.2f");
            ImGui::SliderFloat("Reflections (SSR, voxels, sky)", &gameRefl, 0.0f, 3.0f, "%.2f");
            ImGui::SliderFloat("Sun glint", &glint, 0.0f, 4.0f, "%.2f");
            ImGui::Checkbox("Physical water light (single scattering)", &physLight);
            if (physLight)
            {
                ImGui::SliderFloat("Scattering", &scatter, 0.0f, 4.0f, "%.2f");
                ImGui::SliderFloat("Deep body brightness", &body, 0.0f, 6.0f, "%.2f");
                ImGui::SliderInt("March steps", &scatterSteps, 1, 24);
                ImGui::SliderFloat("March length (m)", &scatterDist, 0.5f, 10.0f, "%.1f");
                ImGui::SliderFloat("Forward scattering (g)", &scatterG, 0.0f, 0.97f, "%.2f");
                ImGui::SliderFloat("March fades by (m)", &scatterFar, 20.0f, 600.0f, "%.0f");
            }
            ImGui::SliderFloat("Old translucency (archived)", &transl, 0.0f, 4.0f, "%.2f");
            ImGui::ColorEdit3("Translucency colour", translSrgb, ImGuiColorEditFlags_NoInputs);
            ImGui::SliderFloat("Rain (the game: its weather)", &rainTest, 0.0f, 1.0f, "%.2f");
            ImGui::TextDisabled("Used by the game's sea shader (Fox's sun, sky, fog and tone curve).");
        }
        if (ImGui::CollapsingHeader("Fog and tone (Godot environment)"))
        {
            ImGui::Checkbox("Depth fog", &fog);
            ImGui::SliderFloat("Fog begin (m)", &fogBegin, 0.0f, 2000.0f, "%.0f");
            ImGui::SliderFloat("Fog end (m)", &fogEnd, 10.0f, 5000.0f, "%.0f");
            ImGui::SliderFloat("Fog curve", &fogCurve, 0.05f, 4.0f, "%.2f");
            ImGui::ColorEdit3("Fog colour", fogSrgb, ImGuiColorEditFlags_NoInputs);
            ImGui::SliderFloat("Aerial perspective", &fogAerial, 0.0f, 1.0f, "%.2f");
            ImGui::SliderFloat("Exposure", &exposure, 0.1f, 4.0f, "%.2f");
            ImGui::SliderFloat("Brightness", &brightness, 0.2f, 2.0f, "%.2f");
            ImGui::SliderFloat("Contrast", &contrast, 0.5f, 2.0f, "%.2f");
            ImGui::SliderFloat("Saturation", &saturation, 0.0f, 3.0f, "%.2f");
        }
    }

    std::string SettingsText()
    {
        std::string t = "; ocean v2 (GodotOceanWaves port) - ocean lab settings\n";
        char b[256];
        _snprintf_s(b, sizeof(b), _TRUNCATE, "depth = %.1f\nmap_size = %d\nwater_colour = %.3f, %.3f, %.3f\nfoam_colour = %.3f, %.3f, %.3f\nroughness = %.2f\nnormal_strength = %.2f\n",
            depth, mapSize, waterSrgb[0], waterSrgb[1], waterSrgb[2], foamSrgb[0], foamSrgb[1], foamSrgb[2], roughness, normalStrength);
        t += b;
        for (int i = 0; i < numCascades; ++i)
        {
            const Ocean2Cascade& k = c[i];
            _snprintf_s(b, sizeof(b), _TRUNCATE, "cascade%d = tile %.1f, disp %.2f, normal %.2f, wind %.1f, dir %.0f, fetch %.0f, swell %.2f, spread %.2f, detail %.2f, whitecap %.2f, foam %.1f\n",
                i + 1, k.tile, k.dispScale, k.normalScale, k.wind, k.windDir, k.fetch, k.swell, k.spread, k.detail, k.whitecap, k.foamAmount);
            t += b;
        }
        return t;
    }
};
