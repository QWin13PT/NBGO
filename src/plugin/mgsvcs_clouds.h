// Volumetric clouds in the game (atmosphere stage 5, C2; ADR-0030 amendment 2026-10-13). Included by mgsvcs_core.cpp after
// mgsvcs_atmo.h. Human 2026-10-13: RDR2 look; option (b): quarter-resolution march + reprojection.
//
// Where it runs: at Fox's sky draw (Sky_Draw_TppBaked, swapped for our copy sky_dome_ps.hlsl by skydome_bind). Before that draw:
//   ambient (1 group) -> march (one pixel of every 2x2 block of a half-resolution image, rotating over 4 frames) -> rebuild (the
//   half-resolution image from last frame's, reprojected through the cloud's distance) -> camera store; then the sky draw
//   samples the image (t5) and composites it under Fox's fog, tone curve and sRGB (b13 z = 1), and writes the cloud opacity to
//   alpha (Fox's own cloud layers leave the same quantity there).
// Fox's two cloud layers (tpp3dfw_constant_sky, tpp3dfw_generativeClouds) are skipped while ours draws (kept as the old option:
// "Fox's clouds too"); Fox's stars are scaled by the cloud transmittance through the alpha (blend INV_DEST_ALPHA).
// The camera comes from Fox's cPSScene (b2 of the sky draw), the sun / moon from the atmosphere state, the weather from g_atmo.
// [clouds] enable = 0: nothing created or hooked.

static int g_cloudsEnable = 1;            // INI: create anything at all
static int g_cloudsOn = 0;                // live switch (menu), off by default: a new visual layer, A/B it on its own
static int g_cloudsFoxToo = 0;            // keep drawing Fox's cloud layers over ours (comparison)
static int g_cloudsStars = 1;             // stars fade behind our clouds
static float g_cloudsCover = 1.0f;        // x the weather's coverage
static float g_cloudsBase = 0.0f;         // added to the weather's cloud base altitude (m)
static float g_cloudsWind = 8.0f;         // wind speed (m/s)
static float g_cloudsWindDir = 60.0f;     // wind direction (degrees from +x toward +z)
static float g_cloudsDensity = 1.0f;      // x extinction
static float g_cloudsErosion = 0.55f;     // detail erosion
static float g_cloudsAmbient = 0.8f;      // sky light on the clouds
static float g_cloudsPowder = 1.0f;       // dark rims away from the sun
static float g_cloudsBright = 1.0f;       // overall brightness in Fox's units
static float g_cloudsStep = 300.0f;       // longest march step (m): smaller = finer, slower
static float g_cloudsFresh = 0.35f;       // share of a new sample taken by its pixel (lower = smoother, slower to react)
// per Fox weather id (clear, cloudy, rain, sandstorm, fog): coverage, type (0 stratus .. 1 cumulonimbus), wetness, cirrus, base (m)
static float g_cloudsWx[5][5] = {
    { 0.32f, 0.55f, 0.00f, 0.70f, 1500.0f },
    { 0.62f, 0.65f, 0.25f, 0.40f, 1400.0f },
    { 0.97f, 0.40f, 0.90f, 0.00f, 900.0f },
    { 0.35f, 0.45f, 0.00f, 0.30f, 1800.0f },
    { 0.75f, 0.15f, 0.30f, 0.00f, 500.0f },
};

static ID3D11PixelShader* g_cloudFoxPs[16] = {};   // Fox's cloud layer shaders (skipped while ours draws)
static int g_cloudFoxPsN = 0;
static ID3D11PixelShader* g_cloudStarPs[4] = {};    // Fox's star shader(s)
static int g_cloudStarPsN = 0;
static SRWLOCK g_cloudPsLock = SRWLOCK_INIT;

static ID3D11ComputeShader* g_cloudNoiseCs[3] = {};
static ID3D11ComputeShader* g_cloudCs[4] = {};     // ambient, march, rebuild, camera
static ID3D11Buffer* g_cloudCb = NULL;
static ID3D11Buffer* g_cloudNoiseCb = NULL;
static ID3D11Texture3D* g_cloudBaseTex = NULL;
static ID3D11Texture3D* g_cloudDetailTex = NULL;
static ID3D11Texture2D* g_cloudWeatherTex = NULL;
static ID3D11ShaderResourceView* g_cloudNoiseSrv[3] = {};
static ID3D11UnorderedAccessView* g_cloudNoiseUav[3] = {};
static ID3D11Buffer* g_cloudAmbBuf = NULL;
static ID3D11ShaderResourceView* g_cloudAmbSrv = NULL;
static ID3D11UnorderedAccessView* g_cloudAmbUav = NULL;
static ID3D11Buffer* g_cloudCamBuf = NULL;
static ID3D11ShaderResourceView* g_cloudCamSrv = NULL;
static ID3D11UnorderedAccessView* g_cloudCamUav = NULL;
static ID3D11Texture2D* g_cloudFreshTex = NULL;     // this frame's samples (quarter resolution)
static ID3D11ShaderResourceView* g_cloudFreshSrv = NULL;
static ID3D11UnorderedAccessView* g_cloudFreshUav = NULL;
static ID3D11Texture2D* g_cloudImgTex[2] = {};      // the half-resolution cloud image, ping-pong
static ID3D11ShaderResourceView* g_cloudImgSrv[2] = {};
static ID3D11UnorderedAccessView* g_cloudImgUav[2] = {};
static ID3D11SamplerState* g_cloudSmp[2] = {};      // linear wrap, linear clamp
static ID3D11BlendState* g_cloudStarBlend = NULL;
static UINT g_cloudW = 0;                           // half-resolution image size
static UINT g_cloudH = 0;
static int g_cloudCur = 0;
static int g_cloudHistValid = 0;
static int g_cloudNoiseDone = 0;
static int g_cloudReady = 0;
static int g_cloudFailed = 0;
static UINT g_cloudFrame = 0;
static double g_cloudWindX = 0.0;
static double g_cloudWindZ = 0.0;
static LARGE_INTEGER g_cloudLastQpc = {};
static DWORD g_cloudTick = 0;                       // last time our clouds were composited (Fox's layers skipped while recent)
static DWORD g_cloudLogTick = 0;

static void clouds_ini_line(const char* line, const char* val)
{
    float f = (float)atof(val);
    int i = atoi(val);
    if (strstr(line, "enable")) g_cloudsEnable = i != 0;
    else if (strstr(line, "clouds_on")) g_cloudsOn = i != 0;
    else if (strstr(line, "fox_too")) g_cloudsFoxToo = i != 0;
    else if (strstr(line, "stars")) g_cloudsStars = i != 0;
    else if (strstr(line, "cover")) g_cloudsCover = f;
    else if (strstr(line, "base_offset")) g_cloudsBase = f;
    else if (strstr(line, "wind_dir")) g_cloudsWindDir = f;
    else if (strstr(line, "wind")) g_cloudsWind = f;
    else if (strstr(line, "density")) g_cloudsDensity = f;
    else if (strstr(line, "erosion")) g_cloudsErosion = f;
    else if (strstr(line, "ambient")) g_cloudsAmbient = f;
    else if (strstr(line, "powder")) g_cloudsPowder = f;
    else if (strstr(line, "brightness")) g_cloudsBright = f;
    else if (strstr(line, "step")) g_cloudsStep = f;
    else if (strstr(line, "fresh")) g_cloudsFresh = f;
}

// mgsvcs_atmo.h skydome_bind: bind our sky copy even with the visible-sky blend at 0, so the clouds can be composited
static int clouds_wanted(void)
{
    return g_cloudsEnable && g_cloudsOn && !g_cloudFailed;
}

// CreatePixelShader hook: Fox's cloud layers (they read inPotentialTexture / inCloudTexture) and its stars (hash, FINDINGS Sky)
static void clouds_on_create_ps(const void* bytes, SIZE_T size, ID3D11PixelShader* ps, uint64_t hash)
{
    if (!g_cloudsEnable || bytes == NULL || size == 0 || ps == NULL)
    {
        return;
    }
    int isStar = hash == 0xe1fc2619bbe0f39bull;
    int isCloud = 0;
    if (!isStar)
    {
        ID3D11ShaderReflection* refl = NULL;
        if (FAILED(D3DReflect(bytes, size, __uuidof(ID3D11ShaderReflection), (void**)&refl)) || refl == NULL)
        {
            return;
        }
        D3D11_SHADER_INPUT_BIND_DESC bd = {};
        isCloud = SUCCEEDED(refl->GetResourceBindingDescByName("inPotentialTexture", &bd)) ||
            SUCCEEDED(refl->GetResourceBindingDescByName("inCylCloudTexture", &bd));
        refl->Release();
    }
    if (!isStar && !isCloud)
    {
        return;
    }
    AcquireSRWLockExclusive(&g_cloudPsLock);
    if (isStar && g_cloudStarPsN < 4)
    {
        ps->AddRef();
        g_cloudStarPs[g_cloudStarPsN++] = ps;
    }
    else if (isCloud && g_cloudFoxPsN < 16)
    {
        ps->AddRef();
        g_cloudFoxPs[g_cloudFoxPsN++] = ps;
    }
    ReleaseSRWLockExclusive(&g_cloudPsLock);
    char line[160];
    sprintf_s(line, sizeof(line), "mgsvcs_core: clouds: Fox's %s shader captured (%016llx)", isStar ? "star" : "cloud layer",
        (unsigned long long)hash);
    log_core(line);
}

static int clouds_ps_in(ID3D11PixelShader* ps, ID3D11PixelShader* const* list, int n)
{
    int hit = 0;
    if (ps == NULL)
    {
        return 0;
    }
    AcquireSRWLockShared(&g_cloudPsLock);
    for (int i = 0; i < n && !hit; ++i)
    {
        hit = list[i] == ps;
    }
    ReleaseSRWLockShared(&g_cloudPsLock);
    return hit;
}

static int clouds_make_tex2d(ID3D11Device* dev, UINT w, UINT h, DXGI_FORMAT fmt, ID3D11Texture2D** tex,
    ID3D11ShaderResourceView** srv, ID3D11UnorderedAccessView** uav)
{
    D3D11_TEXTURE2D_DESC td = {};
    td.Width = w;
    td.Height = h;
    td.MipLevels = 1;
    td.ArraySize = 1;
    td.Format = fmt;
    td.SampleDesc.Count = 1;
    td.BindFlags = D3D11_BIND_UNORDERED_ACCESS | D3D11_BIND_SHADER_RESOURCE;
    return SUCCEEDED(dev->CreateTexture2D(&td, NULL, tex)) && SUCCEEDED(dev->CreateShaderResourceView(*tex, NULL, srv)) &&
        SUCCEEDED(dev->CreateUnorderedAccessView(*tex, NULL, uav));
}

static int clouds_make_tex3d(ID3D11Device* dev, UINT n, ID3D11Texture3D** tex, ID3D11ShaderResourceView** srv,
    ID3D11UnorderedAccessView** uav)
{
    D3D11_TEXTURE3D_DESC td = {};
    td.Width = n;
    td.Height = n;
    td.Depth = n;
    td.MipLevels = 1;
    td.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    td.BindFlags = D3D11_BIND_UNORDERED_ACCESS | D3D11_BIND_SHADER_RESOURCE;
    return SUCCEEDED(dev->CreateTexture3D(&td, NULL, tex)) && SUCCEEDED(dev->CreateShaderResourceView(*tex, NULL, srv)) &&
        SUCCEEDED(dev->CreateUnorderedAccessView(*tex, NULL, uav));
}

static int clouds_make_buf(ID3D11Device* dev, UINT count, ID3D11Buffer** buf, ID3D11ShaderResourceView** srv,
    ID3D11UnorderedAccessView** uav)
{
    D3D11_BUFFER_DESC bd = {};
    bd.ByteWidth = count * 16;
    bd.BindFlags = D3D11_BIND_UNORDERED_ACCESS | D3D11_BIND_SHADER_RESOURCE;
    bd.MiscFlags = D3D11_RESOURCE_MISC_BUFFER_STRUCTURED;
    bd.StructureByteStride = 16;
    float zero[16 * 4] = {};
    D3D11_SUBRESOURCE_DATA init = { zero, 0, 0 };
    return count <= 16 && SUCCEEDED(dev->CreateBuffer(&bd, &init, buf)) &&
        SUCCEEDED(dev->CreateShaderResourceView(*buf, NULL, srv)) && SUCCEEDED(dev->CreateUnorderedAccessView(*buf, NULL, uav));
}

static int clouds_ensure(ID3D11Device* dev)
{
    if (g_cloudReady || g_cloudFailed)
    {
        return g_cloudReady;
    }
    int ok = 1;
    for (int p = 0; p < 3 && ok; ++p)
    {
        char def[4];
        sprintf_s(def, sizeof(def), "%d", p);
        D3D_SHADER_MACRO m[2] = { { "CLOUD_NOISE_PASS", def }, { NULL, NULL } };
        g_cloudNoiseCs[p] = gi_compile_cs(dev, "cloud_noise_cs.hlsl", m);
        ok = g_cloudNoiseCs[p] != NULL;
    }
    for (int p = 0; p < 4 && ok; ++p)
    {
        char def[4];
        sprintf_s(def, sizeof(def), "%d", p);
        D3D_SHADER_MACRO m[3] = { { "CLOUD_PASS", def }, { "CLOUD_GAME", "1" }, { NULL, NULL } };
        g_cloudCs[p] = gi_compile_cs(dev, "cloud_march_cs.hlsl", m);
        ok = g_cloudCs[p] != NULL;
    }
    if (ok)
    {
        D3D11_BUFFER_DESC cd = {};
        cd.ByteWidth = 13 * 16;
        cd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
        D3D11_BUFFER_DESC nd = {};
        nd.ByteWidth = 16;
        nd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
        float seed[4] = { 7.0f, 0.0f, 0.0f, 0.0f };   // the preview's seed: the game shows the clouds the preview judged
        D3D11_SUBRESOURCE_DATA sinit = { seed, 0, 0 };
        ok = SUCCEEDED(dev->CreateBuffer(&cd, NULL, &g_cloudCb)) && SUCCEEDED(dev->CreateBuffer(&nd, &sinit, &g_cloudNoiseCb));
    }
    ok = ok && clouds_make_tex3d(dev, 128, &g_cloudBaseTex, &g_cloudNoiseSrv[0], &g_cloudNoiseUav[0]);
    ok = ok && clouds_make_tex3d(dev, 32, &g_cloudDetailTex, &g_cloudNoiseSrv[1], &g_cloudNoiseUav[1]);
    ok = ok && clouds_make_tex2d(dev, 512, 512, DXGI_FORMAT_R16G16B16A16_FLOAT, &g_cloudWeatherTex, &g_cloudNoiseSrv[2],
        &g_cloudNoiseUav[2]);
    ok = ok && clouds_make_buf(dev, 4, &g_cloudAmbBuf, &g_cloudAmbSrv, &g_cloudAmbUav);
    ok = ok && clouds_make_buf(dev, 8, &g_cloudCamBuf, &g_cloudCamSrv, &g_cloudCamUav);
    if (ok)
    {
        D3D11_SAMPLER_DESC sd = {};
        sd.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
        sd.AddressU = sd.AddressV = sd.AddressW = D3D11_TEXTURE_ADDRESS_WRAP;
        sd.MaxLOD = D3D11_FLOAT32_MAX;
        ok = SUCCEEDED(dev->CreateSamplerState(&sd, &g_cloudSmp[0]));
        sd.AddressU = sd.AddressV = sd.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
        ok = ok && SUCCEEDED(dev->CreateSamplerState(&sd, &g_cloudSmp[1]));
        // stars: colour x (1 - dest alpha) = x the cloud transmittance our sky wrote; alpha left as it is
        D3D11_BLEND_DESC bs = {};
        bs.RenderTarget[0].BlendEnable = TRUE;
        bs.RenderTarget[0].SrcBlend = D3D11_BLEND_INV_DEST_ALPHA;
        bs.RenderTarget[0].DestBlend = D3D11_BLEND_INV_SRC_ALPHA;
        bs.RenderTarget[0].BlendOp = D3D11_BLEND_OP_ADD;
        bs.RenderTarget[0].SrcBlendAlpha = D3D11_BLEND_ZERO;
        bs.RenderTarget[0].DestBlendAlpha = D3D11_BLEND_ONE;
        bs.RenderTarget[0].BlendOpAlpha = D3D11_BLEND_OP_ADD;
        bs.RenderTarget[0].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
        ok = ok && SUCCEEDED(dev->CreateBlendState(&bs, &g_cloudStarBlend));
    }
    if (!ok)
    {
        g_cloudFailed = 1;
        log_core("mgsvcs_core: clouds failed (cloud_noise_cs / cloud_march_cs / resources): Fox's clouds stay");
        return 0;
    }
    g_cloudReady = 1;
    log_core("mgsvcs_core: clouds ready (volumetric layer, quarter-resolution march + reprojection)");
    return 1;
}

static void clouds_release_image(void)
{
    gi_release((IUnknown**)&g_cloudFreshSrv);
    gi_release((IUnknown**)&g_cloudFreshUav);
    gi_release((IUnknown**)&g_cloudFreshTex);
    for (int i = 0; i < 2; ++i)
    {
        gi_release((IUnknown**)&g_cloudImgSrv[i]);
        gi_release((IUnknown**)&g_cloudImgUav[i]);
        gi_release((IUnknown**)&g_cloudImgTex[i]);
    }
    g_cloudW = g_cloudH = 0;
    g_cloudHistValid = 0;
}

static int clouds_ensure_image(ID3D11Device* dev, UINT fullW, UINT fullH)
{
    UINT w = (fullW + 1) / 2;
    UINT h = (fullH + 1) / 2;
    if (g_cloudImgTex[0] != NULL && w == g_cloudW && h == g_cloudH)
    {
        return 1;
    }
    clouds_release_image();
    int ok = clouds_make_tex2d(dev, (w + 1) / 2, (h + 1) / 2, DXGI_FORMAT_R16G16B16A16_FLOAT, &g_cloudFreshTex,
        &g_cloudFreshSrv, &g_cloudFreshUav);
    for (int i = 0; i < 2 && ok; ++i)
    {
        ok = clouds_make_tex2d(dev, w, h, DXGI_FORMAT_R16G16B16A16_FLOAT, &g_cloudImgTex[i], &g_cloudImgSrv[i], &g_cloudImgUav[i]);
    }
    if (!ok)
    {
        clouds_release_image();
        return 0;
    }
    g_cloudW = w;
    g_cloudH = h;
    char line[128];
    sprintf_s(line, sizeof(line), "mgsvcs_core: clouds: image %ux%u (screen %ux%u)", w, h, fullW, fullH);
    log_core(line);
    return 1;
}

// the weather's clouds, blended like the rest of the atmosphere state
static void clouds_weather(float out[5])
{
    int a = 0;
    int b = 0;
    float t = 0.0f;
    if (g_atmo.known)
    {
        a = g_atmo.weather[0] >= 0 && g_atmo.weather[0] < 5 ? g_atmo.weather[0] : 0;
        b = g_atmo.weather[2] >= 0 && g_atmo.weather[2] < 5 ? g_atmo.weather[2] : a;
        t = g_atmo.blend < 0.0f ? 0.0f : (g_atmo.blend > 1.0f ? 1.0f : g_atmo.blend);
    }
    for (int k = 0; k < 5; ++k)
    {
        out[k] = g_cloudsWx[a][k] + (g_cloudsWx[b][k] - g_cloudsWx[a][k]) * t;
    }
}

// The passes, on the sky draw's context, before the draw. sceneCb = that draw's cPSScene (PS b2). Returns 1 = the image is ready.
static int clouds_run(ID3D11DeviceContext* ctx, ID3D11Buffer* sceneCb, UINT fullW, UINT fullH)
{
    ID3D11Device* dev = NULL;
    ctx->GetDevice(&dev);
    if (dev == NULL)
    {
        return 0;
    }
    int ok = clouds_ensure(dev) && clouds_ensure_image(dev, fullW, fullH);
    dev->Release();
    if (!ok)
    {
        return 0;
    }
    // wind: real time (a frame-rate independent drift)
    LARGE_INTEGER now, freq;
    QueryPerformanceCounter(&now);
    QueryPerformanceFrequency(&freq);
    double dt = g_cloudLastQpc.QuadPart != 0 ? (double)(now.QuadPart - g_cloudLastQpc.QuadPart) / (double)freq.QuadPart : 0.0;
    g_cloudLastQpc = now;
    dt = dt < 0.0 ? 0.0 : (dt > 0.25 ? 0.25 : dt);
    double ang = g_cloudsWindDir * 3.14159265 / 180.0;
    g_cloudWindX = fmod(g_cloudWindX + cos(ang) * g_cloudsWind * dt, 32000.0 * 7.0);
    g_cloudWindZ = fmod(g_cloudWindZ + sin(ang) * g_cloudsWind * dt, 32000.0 * 7.0);
    float wx[5];
    clouds_weather(wx);
    float cover = wx[0] * g_cloudsCover;
    cover = cover < 0.0f ? 0.0f : (cover > 1.0f ? 1.0f : cover);
    float cb[13][4] = {
        { wx[4] + g_cloudsBase, 9000.0f, 32000.0f, 9000.0f },
        { (float)g_cloudWindX, (float)g_cloudWindZ, (float)g_cloudWindX * 0.3f, (float)g_cloudWindZ * 0.3f },
        { 7000.0f, 500.0f, g_cloudsErosion, 0.08f * g_cloudsDensity },
        { cover, wx[1], wx[2], wx[3] },
        { 0.8f, -0.3f, 0.25f, 0.5f },
        { g_cloudsAmbient, g_cloudsPowder, 1.0f, g_atmo.haze > 0.0f ? g_atmo.haze : 1.0f },
        { 0.0f, 1.0f, 0.0f, 0.0f },
        { 0.0f, 0.0f, 0.0f, (float)(g_cloudFrame & 0xffff) },
        { 0.0f, 0.0f, 0.0f, 0.0f },
        { 0.0f, 0.0f, 0.0f, 0.0f },
        { 0.0f, 0.0f, 0.0f, 0.0f },
        { (float)g_cloudW, (float)g_cloudH, g_cloudsStep < 50.0f ? 50.0f : g_cloudsStep, 60000.0f },
        { (float)(g_cloudFrame & 3), g_cloudHistValid ? 1.0f : 0.0f, g_cloudsFresh, 0.06f },
    };
    ctx->UpdateSubresource(g_cloudCb, 0, NULL, cb, 0, 0);

    // save what we touch on the compute stage
    ID3D11ComputeShader* oldCs = NULL;
    ID3D11ClassInstance* oldInst[16];
    UINT oldInstN = 16;
    ID3D11Buffer* oldCb[3] = { NULL, NULL, NULL };   // b0, b2, b4
    ID3D11ShaderResourceView* oldLo[3] = {};          // t0..t2
    ID3D11ShaderResourceView* oldHi[7] = {};          // t20..t26
    ID3D11SamplerState* oldSmp[2] = { NULL, NULL };   // s4, s5
    ID3D11UnorderedAccessView* oldUav = NULL;
    ctx->CSGetShader(&oldCs, oldInst, &oldInstN);
    ctx->CSGetConstantBuffers(0, 1, &oldCb[0]);
    ctx->CSGetConstantBuffers(2, 1, &oldCb[1]);
    ctx->CSGetConstantBuffers(4, 1, &oldCb[2]);
    ctx->CSGetShaderResources(0, 3, oldLo);
    ctx->CSGetShaderResources(20, 7, oldHi);
    ctx->CSGetSamplers(4, 2, oldSmp);
    ctx->CSGetUnorderedAccessViews(0, 1, &oldUav);

    ID3D11UnorderedAccessView* nullUav = NULL;
    ID3D11ShaderResourceView* null3[3] = { NULL, NULL, NULL };
    ctx->CSSetSamplers(4, 2, g_cloudSmp);
    if (!g_cloudNoiseDone)
    {
        // the noise volumes and the weather map, once (no game asset: generated)
        const UINT groups[3][3] = { { 32, 32, 32 }, { 8, 8, 8 }, { 64, 64, 1 } };
        ctx->CSSetConstantBuffers(0, 1, &g_cloudNoiseCb);
        for (int p = 0; p < 3; ++p)
        {
            ctx->CSSetShader(g_cloudNoiseCs[p], NULL, 0);
            ctx->CSSetUnorderedAccessViews(0, 1, &g_cloudNoiseUav[p], NULL);
            ctx->Dispatch(groups[p][0], groups[p][1], groups[p][2]);
        }
        ctx->CSSetUnorderedAccessViews(0, 1, &nullUav, NULL);
        g_cloudNoiseDone = 1;
        log_core("mgsvcs_core: clouds: noise volumes and weather map generated");
    }
    ctx->CSSetConstantBuffers(2, 1, &sceneCb);
    ctx->CSSetConstantBuffers(4, 1, &g_cloudCb);
    ID3D11ShaderResourceView* hi[7] = { g_cloudNoiseSrv[0], g_cloudNoiseSrv[1], g_cloudNoiseSrv[2], g_atmoLutSrv[0],
        g_atmoLutSrv[2], NULL, g_atmoStateSrv };
    ctx->CSSetShaderResources(20, 7, hi);
    // 0 ambient
    ctx->CSSetShader(g_cloudCs[0], NULL, 0);
    ctx->CSSetUnorderedAccessViews(0, 1, &g_cloudAmbUav, NULL);
    ctx->Dispatch(1, 1, 1);
    ctx->CSSetUnorderedAccessViews(0, 1, &nullUav, NULL);
    ctx->CSSetShaderResources(25, 1, &g_cloudAmbSrv);
    // 1 march: one pixel per 2x2 block of the image
    UINT qw = (g_cloudW + 1) / 2;
    UINT qh = (g_cloudH + 1) / 2;
    ctx->CSSetShader(g_cloudCs[1], NULL, 0);
    ctx->CSSetUnorderedAccessViews(0, 1, &g_cloudFreshUav, NULL);
    ctx->Dispatch((qw + 7) / 8, (qh + 7) / 8, 1);
    ctx->CSSetUnorderedAccessViews(0, 1, &nullUav, NULL);
    // 2 rebuild the image from last frame's (reprojected) + this frame's samples
    int cur = g_cloudCur;
    int prev = 1 - cur;
    ID3D11ShaderResourceView* lo[3] = { g_cloudFreshSrv, g_cloudImgSrv[prev], g_cloudCamSrv };
    ctx->CSSetShaderResources(0, 3, lo);
    ctx->CSSetShader(g_cloudCs[2], NULL, 0);
    ctx->CSSetUnorderedAccessViews(0, 1, &g_cloudImgUav[cur], NULL);
    ctx->Dispatch((g_cloudW + 7) / 8, (g_cloudH + 7) / 8, 1);
    ctx->CSSetUnorderedAccessViews(0, 1, &nullUav, NULL);
    ctx->CSSetShaderResources(0, 3, null3);
    // 3 this frame's camera, for the next rebuild
    ctx->CSSetShader(g_cloudCs[3], NULL, 0);
    ctx->CSSetUnorderedAccessViews(0, 1, &g_cloudCamUav, NULL);
    ctx->Dispatch(1, 1, 1);
    ctx->CSSetUnorderedAccessViews(0, 1, &nullUav, NULL);

    // restore
    ctx->CSSetShader(oldCs, oldInstN > 0 ? oldInst : NULL, oldInstN);
    ctx->CSSetConstantBuffers(0, 1, &oldCb[0]);
    ctx->CSSetConstantBuffers(2, 1, &oldCb[1]);
    ctx->CSSetConstantBuffers(4, 1, &oldCb[2]);
    ctx->CSSetShaderResources(0, 3, oldLo);
    ctx->CSSetShaderResources(20, 7, oldHi);
    ctx->CSSetSamplers(4, 2, oldSmp);
    ctx->CSSetUnorderedAccessViews(0, 1, &oldUav, NULL);
    gi_release((IUnknown**)&oldCs);
    for (UINT i = 0; i < oldInstN && i < 16; ++i)
    {
        gi_release((IUnknown**)&oldInst[i]);
    }
    for (int i = 0; i < 3; ++i)
    {
        gi_release((IUnknown**)&oldCb[i]);
        gi_release((IUnknown**)&oldLo[i]);
    }
    for (int i = 0; i < 7; ++i)
    {
        gi_release((IUnknown**)&oldHi[i]);
    }
    gi_release((IUnknown**)&oldSmp[0]);
    gi_release((IUnknown**)&oldSmp[1]);
    gi_release((IUnknown**)&oldUav);
    g_cloudHistValid = 1;
    g_cloudFrame++;
    return 1;
}

// Draw hooks (Draw / DrawIndexed), before Fox's draw. 1 = handled (the draw was issued or skipped here).
static int clouds_draw(ID3D11DeviceContext* ctx, CsDrawFn issue, void* fn, UINT a, UINT b, INT c)
{
    if (!g_cloudsEnable || !g_cloudsOn || g_cloudFailed || fn == NULL || t_lastPsCtx != ctx || t_lastPs == NULL)
    {
        return 0;
    }
    DWORD now = GetTickCount();
    // Fox's cloud layers: skipped while ours draws (they come after the sky in the same frame)
    if (g_cloudFoxPsN > 0 && clouds_ps_in(t_lastPs, g_cloudFoxPs, g_cloudFoxPsN))
    {
        return !g_cloudsFoxToo && now - g_cloudTick < 250;
    }
    // Fox's stars: x the cloud transmittance (our sky wrote the cloud opacity to alpha)
    if (g_cloudStarPsN > 0 && clouds_ps_in(t_lastPs, g_cloudStarPs, g_cloudStarPsN))
    {
        if (!g_cloudsStars || g_cloudStarBlend == NULL || now - g_cloudTick > 250)
        {
            return 0;
        }
        ID3D11BlendState* oldBs = NULL;
        float oldF[4];
        UINT oldMask = 0;
        ctx->OMGetBlendState(&oldBs, oldF, &oldMask);
        ctx->OMSetBlendState(g_cloudStarBlend, oldF, oldMask);
        issue(ctx, fn, a, b, c);
        ctx->OMSetBlendState(oldBs, oldF, oldMask);
        gi_release((IUnknown**)&oldBs);
        return 1;
    }
    // Fox's sky with our copy bound (skydome_bind set t_skyPending): march, then draw with the clouds
    if (!t_skyPending || t_skyCtx != ctx || g_skyDomeCb == NULL || !g_atmoReady || now - g_atmoSkyTick > 500 ||
        g_atmoStateSrv == NULL || g_atmoLutSrv[0] == NULL || g_atmoLutSrv[2] == NULL)
    {
        return 0;
    }
    ID3D11Buffer* sceneCb = NULL;
    ctx->PSGetConstantBuffers(2, 1, &sceneCb);
    ID3D11RenderTargetView* rtv = NULL;
    ctx->OMGetRenderTargets(1, &rtv, NULL);
    UINT w = 0;
    UINT h = 0;
    if (rtv != NULL)
    {
        ID3D11Resource* res = NULL;
        rtv->GetResource(&res);
        ID3D11Texture2D* tex = NULL;
        if (res != NULL && SUCCEEDED(res->QueryInterface(__uuidof(ID3D11Texture2D), (void**)&tex)) && tex != NULL)
        {
            D3D11_TEXTURE2D_DESC td = {};
            tex->GetDesc(&td);
            w = td.Width;
            h = td.Height;
            tex->Release();
        }
        gi_release((IUnknown**)&res);
        rtv->Release();
    }
    int ran = sceneCb != NULL && w >= 64 && h >= 64 && clouds_run(ctx, sceneCb, w, h);
    gi_release((IUnknown**)&sceneCb);
    if (!ran)
    {
        return 0;
    }
    // the sky copy's settings with the clouds flag (skydome_bind wrote x, y; z = 1: composite t5, w = brightness)
    // ADR-0044 B2 (lighting session, 2026-10-14): the clouds' sun / moon light fades with the day (0 = the light pass draws the
    // moon); at night the model sky is near black, so the brightness match exploded and the clouds glowed (human: "very bright
    // at dark, some sort of bloom"). At night the clouds take the night sky's glow only (sky_dome_ps.hlsl).
    float v[4] = { g_atmoDome, g_atmoColour, 1.0f, g_cloudsBright * (g_atmo.day > 0.0f ? g_atmo.day : 0.0f) };
    ctx->UpdateSubresource(g_skyDomeCb, 0, NULL, v, 0, 0);
    ID3D11ShaderResourceView* oldT5 = NULL;
    ctx->PSGetShaderResources(5, 1, &oldT5);
    ctx->PSSetShaderResources(5, 1, &g_cloudImgSrv[g_cloudCur]);
    issue(ctx, fn, a, b, c);
    ctx->PSSetShaderResources(5, 1, &oldT5);
    gi_release((IUnknown**)&oldT5);
    // back to "no clouds" for any other draw with the copy bound before Fox binds its next shader
    float v0[4] = { g_atmoDome, g_atmoColour, 0.0f, 0.0f };
    ctx->UpdateSubresource(g_skyDomeCb, 0, NULL, v0, 0, 0);
    g_cloudCur = 1 - g_cloudCur;
    g_cloudTick = now;
    if (now - g_cloudLogTick > 60000)
    {
        g_cloudLogTick = now;
        float wxv[5];
        clouds_weather(wxv);
        char line[200];
        sprintf_s(line, sizeof(line), "mgsvcs_core: clouds: drawing (image %ux%u, frame %u, cover %.2f type %.2f base %.0f m)",
            g_cloudW, g_cloudH, g_cloudFrame, (double)(wxv[0] * g_cloudsCover), (double)wxv[1], (double)(wxv[4] + g_cloudsBase));
        log_core(line);
    }
    return 1;
}
