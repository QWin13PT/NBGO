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
// Lighting v1 S4 (formation v2, [clouds] formation, off by default): cells that form and dissolve, cumulus that boils, banks
// tens of km wide, towers in the densest parts, anvils, a mid-level sheet (altocumulus / altostratus, per weather), cumulus
// that builds through the afternoon (Fox's clock), clouds that lead a turn for the worse and lag a clearing
static int g_cloudsFormation = 1;
// [clouds] sync_fade (2026-10-19, on): the cover follows the game's own weather fade (no lead / lag, a 3 s anti-jump filter
// instead of the 15 s rise / 1 min clearing): the fog is the game's again, and it follows only the game's fade, so a deck that
// cleared a minute later hung over the game's clear-blue haze (screenshot 20261019164927, photo mode cloudy -> clear; the log
// shows photo mode switches the weather at once, blend 1.00, so the filter is short; natural changes fade over ~20 s)
static int g_cloudsSyncFade = 1;
// [clouds] weather_exposure (ADR-0070 am. 7, 2026-10-28, on; human: "when cloudy, the sky is brighter than when clear sky,
// instead of being the same (and the clouds overcasting the light)"): with the lighting add-on, by day the picture keeps the
// clear weather's exposure while our clouds cover the sky, so the land darkens under them and the sky does not brighten
// (mgsvcs_eye.h eye_weather_hold)
static int g_cloudsWeatherExposure = 1;
// [clouds] scale (cloud scale v3, 2026-10-19): fair-weather cumulus at real dimensions (cloud_common.hlsli CloudV3): one per
// convective cell spaced 2.5 x the base above the ground, wider than deep, a hard flat base; the clear-weather base per region
// at the condensation level, 125 m per degree of dew-point depression above the ground (Afghanistan dry ~18 deg: ~2.25 km;
// Africa humid ~7 deg: ~0.9 km; the sea ~5 deg: ~0.65 km; ground heights from the log: Afghanistan ~350 m, Africa ~50 m, sea 0)
static int g_cloudsScale = 1;
static float g_cloudSpacing = 4000.0f;   // this frame's convective cell spacing (m)
// [clouds] shape_light (ADR-0070 am. 14, 2026-10-30; ON since the human's A/B the same day: "Keep it on"): the clouds' diffuse
// light weighted by how
// deep each point lies inside its cloud (Nubis Evolved 2022): darker outlines and bases, lit insides, less sky light deep in;
// decks unchanged. NBGO Lighting's clouds only (cloud_common.hlsli CLOUD_SHAPE_LIGHT); the plugin's own clouds ignore it.
// Preview 2026-10-30 (edge 0.5, core 1.5): fair-weather and storm clouds 3-10 % darker on average, local contrast +12..+44 %.
static float g_cloudsShape = 1.0f;        // strength 0..1 (0 = the light exactly as before)
static float g_cloudsShapeEdge = 0.5f;    // the diffuse light's weight at a cloud's outline
static float g_cloudsShapeCore = 1.5f;    // ... deep inside it
static int g_cloudsShapeDebug = 0;        // 1 = the depth inside the clouds as grey (no light)
// [clouds] mie_phase (ADR-0070 am. 15, 2026-10-30, off by default, NOW TESTING): single scattering with the cloud droplets'
// own phase (approximate Mie, Jendersie and d'Eon 2023: HG peak + Draine bulk) in place of the dual HG: thin cloud near the sun
// 2.4-3.9x brighter (0-3 deg), silver linings +16-47 % at 3-10 deg, the rest of the sky and decks unchanged (preview 2026-10-30).
// NBGO Lighting's clouds only (cloud_common.hlsli CLOUD_MIE_PHASE).
static float g_cloudsMie = 0.0f;          // strength 0..1 (0 = the dual HG exactly as before)
static float g_cloudsMieDrop = 20.0f;     // droplet diameter (um, 5..50)
static float g_cloudsMieCap = 0.95f;      // the forward peak's largest g (0.95: ~3 deg wide; the fit's 0.995 is ~0.3 deg)
// [clouds] sheet_v2 (ADR-0070 am. 16, 2026-10-30, off by default, NOW TESTING; human on screenshot 20261030134537, 06:37 clear:
// "does it make sense to have that formation as well as the big blob clouds?"): (1) no mid-level sheet in the clear-sky
// weathers (clear, sandstorm): at their 5 % only the patch field's peaks showed, cut by its cells into flat white blobs with
// round holes over the cumulus; (2) the sheet's diffuse light falls with the sun's height (it stayed white at dawn). The other
// weathers keep the sheet behind their decks. Its light: NBGO Lighting's clouds only (cloud_common.hlsli CLOUD_SHEET_V2).
static int g_cloudsSheetV2 = 0;
// ADR-0070 am. 18 (2026-10-30, human: "the weather doesnt change to cloudy as I increase the clouds in the sky"; "the sky
// brightness should be the same across the weathers, what should impact the lighting on the ground is the amount of clouds"):
// W1 [clouds] sky_light_v2 (strength 0..1, off): the game's ambient (its baked probes and sky light, the light in every shade)
// scaled by our clouds' sky light against the cover the game's weather makes (NBGO Lighting: nbgo_clouds drawAmbient).
// W2 [clouds] exposure_v2 (off): by day, while the weather is not clear or our clouds cover more than a clear sky's, the sky's
// gain (the game's sky sun x its exposure x our eye factor) is held at what clear weather showed at this time of day
// (mgsvcs_eye.h eye_weather_lock) in place of the am. 7 hold.
static float g_cloudsSkyLight = 0.0f;
static int g_cloudsExposureV2 = 0;
// ADR-0070 am. 20 (debug, not saved): NBGO Lighting's sun pass paints only the sun x our clouds' shadow (no other shadow): black
// where the clouds block the sun. Developer tools > CLOUD WEATHER LIGHT; autotest suffix _dbg
static int g_cloudsShadowDebug = 0;
static float g_cloudsEvolve = 2.0f;       // formation time per real second (cells, boil)
static double g_cloudEvolveT = 0.0;       // formation time (s), wraps at 10 000 (the shader's drift speeds tile there)
// The clear sky behind our clouds in every weather ([clouds] clear_sky, on with the clouds; human 2026-10-19): a copy of Fox's
// clear-weather sky table (its sky draw's t3, which Fox re-bakes grey in overcast), refreshed every 2 s while the weather is
// clear and steady, bound in its place for the sky draw in other weathers (sky_dome_ps.hlsl g_skyP2.x: clear constants).
static int g_cloudsClearSky = 1;
static ID3D11Texture2D* g_skyClearTex = NULL;
static ID3D11ShaderResourceView* g_skyClearSrv = NULL;
static DWORD g_skyClearTick = 0;
static SRWLOCK g_skyClearLock = SRWLOCK_INIT;
// The cover follows the weather fast when it rises and slowly when it falls (a clearing sky takes minutes, human 2026-10-19:
// "slowly as it approaches overcast/rain it increases the number of clouds like a real weather system")
static float g_cloudCoverNow = -1.0f;
// per Fox weather id: coverage, type (0 stratus .. 1 cumulonimbus), wetness, cirrus, base (m) = g_atmoWx[id].cloud
// (mgsvcs_lightmodel.h: the one weather table of world state S0, same values as this file's table before)

static ID3D11PixelShader* g_cloudFoxPs[16] = {};   // Fox's cloud layer shaders (skipped while ours draws)
static int g_cloudFoxPsN = 0;
static ID3D11PixelShader* g_cloudStarPs[4] = {};    // Fox's star shader(s)
static int g_cloudStarPsN = 0;
static SRWLOCK g_cloudPsLock = SRWLOCK_INIT;

static ID3D11ComputeShader* g_cloudNoiseCs[3] = {};
static ID3D11ComputeShader* g_cloudCs[4] = {};     // ambient, march, rebuild, camera
// ADR-0070 am. 3 (C0): the same passes lit by NBGO Lighting's physical sky (CLOUD_NBGO: its tables, its sun); made in
// companion mode only. The image goes to its sky draw (NbgoSetClouds), which composites it under its height fog.
static ID3D11ComputeShader* g_cloudCsNb[4] = {};
static float g_cloudsNbBright = 1.0f;              // x the physical light (Atmosphere > Advanced > Cloud brightness)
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
// The sky's alpha around Fox's star draw (fix 2026-10-19, cloud_alpha.hlsl): the image's alpha holds the HDR luminance the
// bloom and the DOF bake read, and our sky leaves 0 there as Fox's does; the clouds' opacity goes in only for the star draw.
static ID3D11VertexShader* g_cloudAlphaVs = NULL;
static ID3D11PixelShader* g_cloudAlphaPs[2] = { NULL, NULL };   // 0 back to 0, 1 the clouds' opacity
static ID3D11BlendState* g_cloudAlphaBlend = NULL;
static ID3D11DepthStencilState* g_cloudAlphaDss = NULL;
static ID3D11RasterizerState* g_cloudAlphaRs = NULL;
static ID3D11Buffer* g_cloudAlphaCb = NULL;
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
    if (strstr(line, "sky_light_v2")) g_cloudsSkyLight = f;
    else if (strstr(line, "exposure_v2")) g_cloudsExposureV2 = i != 0;
    else if (strstr(line, "sheet_v2")) g_cloudsSheetV2 = i != 0;
    else if (strstr(line, "mie_phase")) g_cloudsMie = f;
    else if (strstr(line, "mie_droplet")) g_cloudsMieDrop = f;
    else if (strstr(line, "mie_peak")) g_cloudsMieCap = f;
    else if (strstr(line, "shape_light_edge")) g_cloudsShapeEdge = f;
    else if (strstr(line, "shape_light_core")) g_cloudsShapeCore = f;
    else if (strstr(line, "shape_light_debug")) g_cloudsShapeDebug = i != 0;
    else if (strstr(line, "shape_light")) g_cloudsShape = f;
    else if (strstr(line, "weather_exposure")) g_cloudsWeatherExposure = i != 0;
    else if (strstr(line, "enable")) g_cloudsEnable = i != 0;
    else if (strstr(line, "clouds_on")) g_cloudsOn = i != 0;
    else if (strstr(line, "fox_too")) g_cloudsFoxToo = i != 0;
    else if (strstr(line, "stars")) g_cloudsStars = i != 0;
    else if (strstr(line, "formation")) g_cloudsFormation = i != 0;
    else if (strstr(line, "clear_sky")) g_cloudsClearSky = i != 0;
    else if (strstr(line, "cover_override")) g_cloudsCoverTest = f;
    else if (strstr(line, "own_haze")) g_cloudsOwnHaze = i != 0;
    else if (strstr(line, "sync_fade")) g_cloudsSyncFade = i != 0;
    else if (strstr(line, "scale")) g_cloudsScale = i != 0;
    else if (strstr(line, "evolve")) g_cloudsEvolve = f;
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
    for (int p = 0; p < 4 && ok && g_companion; ++p)
    {
        char def[4];
        sprintf_s(def, sizeof(def), "%d", p);
        D3D_SHADER_MACRO m[4] = { { "CLOUD_PASS", def }, { "CLOUD_GAME", "1" }, { "CLOUD_NBGO", "1" }, { NULL, NULL } };
        g_cloudCsNb[p] = gi_compile_cs(dev, "cloud_march_cs.hlsl", m);
        ok = g_cloudCsNb[p] != NULL;
    }
    if (ok)
    {
        D3D11_BUFFER_DESC cd = {};
        cd.ByteWidth = 18 * 16;   // + g_cHaze, g_cScale, g_cShapeL, g_cMie, the add-on's weather light row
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
    ok = ok && clouds_make_buf(dev, 5, &g_cloudAmbBuf, &g_cloudAmbSrv, &g_cloudAmbUav);
    g_cloudAmbShared = ok ? g_cloudAmbSrv : NULL;   // [3], [4]: the sky light under the clouds, for the fog and the shade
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
    if (ok)
    {
        // the sky's alpha around the star draw (cloud_alpha.hlsl); no hard failure: without it the stars show through clouds
        ID3DBlob* vb = NULL;
        ID3DBlob* pb[2] = { NULL, NULL };
        D3D_SHADER_MACRO mv[2] = { { "CLOUD_ALPHA_VS", "1" }, { NULL, NULL } };
        D3D_SHADER_MACRO ms[2] = { { "CLOUD_ALPHA_SET", "1" }, { NULL, NULL } };
        int aok = cs_compile(dev, "cloud_alpha.hlsl", "vs_5_0", mv, &vb) && cs_compile(dev, "cloud_alpha.hlsl", "ps_5_0", NULL, &pb[0]) &&
            cs_compile(dev, "cloud_alpha.hlsl", "ps_5_0", ms, &pb[1]);
        aok = aok && SUCCEEDED(dev->CreateVertexShader(vb->GetBufferPointer(), vb->GetBufferSize(), NULL, &g_cloudAlphaVs));
        for (int i = 0; i < 2 && aok; ++i)
        {
            aok = SUCCEEDED(g_origCreatePs(dev, pb[i]->GetBufferPointer(), pb[i]->GetBufferSize(), NULL, &g_cloudAlphaPs[i]));
        }
        gi_release((IUnknown**)&vb);
        gi_release((IUnknown**)&pb[0]);
        gi_release((IUnknown**)&pb[1]);
        D3D11_BLEND_DESC ab = {};
        ab.RenderTarget[0].BlendEnable = FALSE;
        ab.RenderTarget[0].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALPHA;
        D3D11_DEPTH_STENCIL_DESC dd = {};
        dd.DepthEnable = TRUE;
        dd.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ZERO;
        dd.DepthFunc = D3D11_COMPARISON_GREATER_EQUAL;   // reversed Z: the triangle sits at 0 = the far plane, sky pixels only
        D3D11_RASTERIZER_DESC rd = {};
        rd.FillMode = D3D11_FILL_SOLID;
        rd.CullMode = D3D11_CULL_NONE;
        rd.DepthClipEnable = TRUE;
        D3D11_BUFFER_DESC ad = {};
        ad.ByteWidth = 16;
        ad.Usage = D3D11_USAGE_DEFAULT;
        ad.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
        aok = aok && SUCCEEDED(dev->CreateBlendState(&ab, &g_cloudAlphaBlend)) &&
            SUCCEEDED(dev->CreateDepthStencilState(&dd, &g_cloudAlphaDss)) && SUCCEEDED(dev->CreateRasterizerState(&rd, &g_cloudAlphaRs)) &&
            SUCCEEDED(dev->CreateBuffer(&ad, NULL, &g_cloudAlphaCb));
        if (!aok)
        {
            g_cloudAlphaPs[0] = NULL;
            g_cloudAlphaPs[1] = NULL;
            log_core("mgsvcs_core: clouds: sky alpha passes failed (cloud_alpha.hlsl): stars show through the clouds");
        }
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
static float clouds_smooth01(float x)
{
    x = x < 0.0f ? 0.0f : (x > 1.0f ? 1.0f : x);
    return x * x * (3.0f - 2.0f * x);
}

// out: coverage, type, wetness, cirrus, base (m), sheet amount, sheet altitude (m); n = how many (5 or 7)
static void clouds_weather(float* out, int n = 5)
{
    int a = 0;
    int b = 0;
    float t = 0.0f;
    if (g_atmo.known)
    {
        a = atmo_wx_ok(g_atmo.weather[0]) ? g_atmo.weather[0] : 0;
        b = atmo_wx_ok(g_atmo.weather[2]) ? g_atmo.weather[2] : a;
        t = g_atmo.blend < 0.0f ? 0.0f : (g_atmo.blend > 1.0f ? 1.0f : g_atmo.blend);
    }
    // formation v2: the clouds lead a turn for the worse and lag a clearing; the rain's darkness follows the clouds
    float tc = t;
    float tw = t;
    if (g_cloudsFormation && a != b)
    {
        const int worse = g_atmoWx[b].cloud[0] > g_atmoWx[a].cloud[0];
        if (!g_cloudsSyncFade)   // with sync_fade the cover keeps the game's own fade (its fog follows only that)
        {
            tc = worse ? clouds_smooth01(t / 0.6f) : clouds_smooth01((t - 0.4f) / 0.6f);
        }
        tw = worse ? clouds_smooth01((t - 0.35f) / 0.65f) : clouds_smooth01(t / 0.6f);
    }
    for (int k = 0; k < n && k < 7; ++k)
    {
        const float tk = k == 2 ? tw : tc;
        float va = g_atmoWx[a].cloud[k];
        float vb = g_atmoWx[b].cloud[k];
        if (k == 5 && g_cloudsSheetV2)
        {
            // sheet v2: no mid-level sheet in the clear-sky weathers (clear, sandstorm), faded with the weather
            va = (a == 0 || a == 3) ? 0.0f : va;
            vb = (b == 0 || b == 3) ? 0.0f : vb;
        }
        out[k] = va + (vb - va) * tk;
    }
}

// ADR-0070 am. 22 (Local Air, human 2026-11-06: "should it change like real life based on location?" -> "Do it"): the physical
// sky's air and ground per map, in NBGO Lighting's NbgoLocalAir order (atmosphere_shaders.hpp). The gas (Rayleigh's blue,
// ozone) is the same over the whole Earth; what changes is the haze (aerosols: amount, depth, how it absorbs and how it scatters)
// and the ground under the air. Starting points from the literature, set by eye in the game (no measured sky to fit):
// - Afghanistan: dry highland. The real ground is ~1.8 km up (Kabul), the game's ~350 m: the air above is ~20 % thinner
//   (e^(-1.8 / 8) = 0.80), a deeper blue overhead; a little less haze, dusty (absorbs a little more blue), mixed ~1.5 km deep;
//   sand and rock (~0.3, warm).
// - Central Africa (Angola-Zaire border): humid savanna, the dry season's smoke (the world's largest biomass burning): more haze,
//   deeper (~2 km), browner (smoke absorbs, most in the blue), a wider glow (finer particles, g 0.72); grass and scrub (~0.2).
// - Mother Base (Seychelles, open sea): sea salt in a shallow marine layer (~0.8 km): more haze that hardly absorbs, a white
//   horizon; the sea reflects ~6 %.
// Row 0 (unknown) = Hillaire's, as the add-on has it. {haze x, air x, g, haze km}, {absorption rgb x, 0}, {albedo rgb, 0}.
static const float kLocalAir[4][3][4] = {
    { { 1.0f, 1.0f, 0.8f, 1.2f }, { 1.0f, 1.0f, 1.0f, 0.0f }, { 0.30f, 0.30f, 0.30f, 0.0f } },
    { { 0.8f, 0.8f, 0.78f, 1.5f }, { 1.0f, 1.15f, 1.4f, 0.0f }, { 0.32f, 0.28f, 0.22f, 0.0f } },
    { { 2.2f, 1.0f, 0.72f, 2.0f }, { 1.6f, 2.0f, 2.8f, 0.0f }, { 0.20f, 0.19f, 0.13f, 0.0f } },
    { { 1.6f, 1.0f, 0.78f, 0.8f }, { 0.25f, 0.25f, 0.25f, 0.0f }, { 0.05f, 0.06f, 0.07f, 0.0f } },
};

// The map whose air the sky takes: as the clouds' (no weather yet = the title's helicopter and the ACC over open water: the sea)
static int local_air_region(void)
{
    const LONG rg = !g_atmo.known ? 3 : g_skyRegion;
    return rg >= 0 && rg < 4 ? (int)rg : 0;
}

// The haze amount the physical sky takes now (1 = the add-on's own), for the air in front of our clouds (g_cLight.w)
static float local_air_haze(void)
{
    return g_localAir ? kLocalAir[local_air_region()][0][0] : 1.0f;
}

// Once a frame at ReShade's present, beside clouds_send_params: this map's air, or null (the add-on's own) while off
static void local_air_send(void)
{
    static HMODULE s_addon = NULL;
    static void (*s_set)(const float*, int) = NULL;
    HMODULE addon = GetModuleHandleW(L"NBGO-Lighting.addon64");
    if (addon != s_addon)
    {
        s_addon = addon;
        s_set = addon != NULL ? reinterpret_cast<void (*)(const float*, int)>(GetProcAddress(addon, "NbgoSetLocalAir")) : NULL;
    }
    if (s_set == NULL)
    {
        return;   // an add-on from before am. 22
    }
    static int s_logged = -1;
    const int rg = local_air_region();
    const int state = g_localAir ? rg : -2;
    if (state != s_logged)
    {
        s_logged = state;
        static const char* const kName[4] = { "unknown (the add-on's own)", "Afghanistan", "Central Africa", "Mother Base" };
        char line[128];
        _snprintf_s(line, sizeof(line), _TRUNCATE, "mgsvcs_core: local air: %s", g_localAir ? kName[rg] : "off");
        log_core(line);
    }
    s_set(g_localAir ? &kLocalAir[rg][0][0] : NULL, g_localAir ? 12 : 0);
}

// The passes, on the sky draw's context, before the draw. sceneCb = that draw's cPSScene (PS b2). Returns 1 = the image is ready.
// The cClouds rows (cloud_common.hlsli) for this frame: the weather, the region, the wind, the formation; called once a
// frame (it moves the wind and the cover). nbgo = 1: for NBGO Lighting's physical sky (its brightness setting).
static void clouds_params(float cb[18][4], int nbgo)
{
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
    float wx[7];
    clouds_weather(wx, 7);
    g_cloudEvolveT = fmod(g_cloudEvolveT + dt * (g_cloudsEvolve > 0.0f ? g_cloudsEvolve : 0.0f), 10000.0);
    if (g_cloudsFormation)
    {
        // time of day (Fox's clock): cumulus builds through the morning, peaks mid-afternoon, flattens in the evening; decks
        // (stratus, rain) do not follow it
        const float hr = g_atmo.todHours;
        float conv = 0.25f;
        if (hr > 6.0f && hr < 20.0f)
        {
            conv = hr < 15.0f ? 0.25f + 0.75f * clouds_smooth01((hr - 8.0f) / 7.0f) : 1.0f - 0.7f * clouds_smooth01((hr - 15.0f) / 4.5f);
        }
        const float cu = clouds_smooth01((wx[1] - 0.35f) / 0.15f) * (1.0f - clouds_smooth01((wx[1] - 0.85f) / 0.1f)) * (1.0f - wx[2]);
        wx[0] *= 1.0f + cu * (conv - 0.6f) * 0.5f;
        wx[1] += cu * (conv - 0.5f) * 0.3f;
    }
    {
        // the map (human 2026-10-19: "the amount of clouds should be based on weather and location"): Afghanistan is dry
        // (fewer clouds, higher and flatter), Africa humid (more, lower, more convective), Mother Base the open sea (low marine
        // cumulus); a deck (overcast, rain: cover near 1) stays as the weather says
        static const float kRegion[4][3] = {   // cover x, base + (m), type +
            { 1.0f, 0.0f, 0.0f }, { 0.6f, 600.0f, -0.05f }, { 1.35f, -200.0f, 0.05f }, { 1.1f, -400.0f, -0.05f } };
        // no weather (the title's helicopter and the ACC, both at eye y ~1198 m over open water; the map then is only the save's,
        // so the title showed Afghanistan's dry, high clouds over the sea, human 2026-10-19): the sea's row, with the base kept
        // at least 400 m above that camera (the row's -400 m would put the helicopter in the cloud bases)
        const int noWx = !g_atmo.known;
        const LONG rg = noWx ? 3 : g_skyRegion;
        const float* rf = kRegion[rg >= 0 && rg < 4 ? rg : 0];
        const float deck = clouds_smooth01((wx[0] - 0.7f) / 0.2f);
        wx[0] = wx[0] * rf[0] + (wx[0] - wx[0] * rf[0]) * deck;
        wx[4] += rf[1];
        // cloud scale v3: the clear weather's base (its fair-weather cumulus) at the region's condensation level (world m:
        // ground + 125 m x the dew-point depression), for the clear weather's share of the blend only (the other weathers keep
        // their bases: the fog weather's stratus at 500 m, decks, storms)
        static const float kRegionLcl[4] = { 1600.0f, 2600.0f, 950.0f, 650.0f };
        static const float kRegionGround[4] = { 0.0f, 350.0f, 50.0f, 0.0f };
        const int ri = rg >= 0 && rg < 4 ? (int)rg : 0;
        if (g_cloudsScale)
        {
            float wClear = 1.0f;   // no weather (title / ACC): the clear row
            if (g_atmo.known)
            {
                const float bt = g_atmo.blend < 0.0f ? 0.0f : (g_atmo.blend > 1.0f ? 1.0f : g_atmo.blend);
                wClear = (g_atmo.weather[0] == 0 ? 1.0f - bt : 0.0f) + (g_atmo.weather[2] == 0 ? bt : 0.0f);
            }
            wx[4] += (kRegionLcl[ri] - g_atmoWx[0].cloud[4] - rf[1]) * wClear;
        }
        wx[4] = (noWx && wx[4] < 1600.0f) ? 1600.0f : wx[4];
        // convective cells ~2.5 x the base above the ground apart (2.5-7 km)
        const float agl = wx[4] + g_cloudsBase - kRegionGround[ri];
        g_cloudSpacing = agl * 2.5f < 2500.0f ? 2500.0f : (agl * 2.5f > 7000.0f ? 7000.0f : agl * 2.5f);
        wx[1] += rf[2] * (1.0f - deck);
    }
    {
        // the cover rises with the weather in ~15 s and falls over ~1 min (a clearing); a gap in drawing (a load) jumps to it
        const float target = wx[0];
        const int jump = g_cloudCoverNow < 0.0f || GetTickCount() - g_cloudTick > 2000;
        const float tau = g_cloudsSyncFade ? 3.0f : (target > g_cloudCoverNow ? 15.0f : 60.0f);
        g_cloudCoverNow = jump ? target : g_cloudCoverNow + (target - g_cloudCoverNow) * (1.0f - expf(-(float)dt / tau));
        wx[0] = g_cloudCoverNow;
    }
    // the amount: x the menu's amount (0 = no clouds of any kind: cirrus and the mid-level sheet too; human 2026-10-19: "when
    // clouds are 0 it still shows some weird clouds"), or the testing override (that cover everywhere, at once)
    const int test = g_cloudsCoverTest >= 0.0f;
    float cover = test ? g_cloudsCoverTest : wx[0] * g_cloudsCover;
    cover = cover < 0.0f ? 0.0f : (cover > 1.0f ? 1.0f : cover);
    float amt = test ? (g_cloudsCoverTest > 0.0f ? 1.0f : 0.0f) : g_cloudsCover;
    amt = amt < 0.0f ? 0.0f : (amt > 1.0f ? 1.0f : amt);
    wx[3] *= amt;
    wx[5] *= amt;
    g_cloudBaseNow = wx[4] + g_cloudsBase;
    g_cloudCoverShown = cover;
    g_cloudsHazeTick = g_cloudsOwnHaze ? GetTickCount() : 0;
    g_cloudsDrawTick = GetTickCount();
    g_cloudWetShown = wx[2];
    // our fog's air on the clouds (cloud_common.hlsli CloudAirHazeT): the haze and ground fog the land gets, x the fog's strength,
    // while our fog runs (as atmo_fog_run sets them)
    float hazeExt = 0.0f;
    float fogExt = 0.0f;
    float fogH = 50.0f;
    // S7: while the sky gets the land's haze, it covers the clouds too (sky_dome_ps applies it over them): the clouds keep only
    // the model's air here, else the haze would count twice
    if (atmo_fog_wanted() && !atmo_s7_haze_live())
    {
        const float k = g_atmoFogStrength * (1.0f - atmo_fog_overcast());
        hazeExt = g_atmoFogHaze * 1e-5f * g_atmo.haze * k;
        if (g_atmo.known)
        {
            fogExt = atmo_wx_mix(g_atmo, &AtmoWx::fogGround) * 1e-3f * k;
            fogH = atmo_wx_mix(g_atmo, &AtmoWx::fogHeight);
        }
    }
    const float rows[18][4] = {
        { g_cloudBaseNow, 9000.0f, 32000.0f, 9000.0f },
        { (float)g_cloudWindX, (float)g_cloudWindZ, (float)g_cloudWindX * 0.3f, (float)g_cloudWindZ * 0.3f },
        { 7000.0f, 500.0f, g_cloudsErosion, 0.08f * g_cloudsDensity },
        { cover, wx[1], wx[2], wx[3] },
        { 0.8f, -0.3f, 0.25f, 0.5f },
        { g_cloudsAmbient, g_cloudsPowder, nbgo ? g_cloudsNbBright : 1.0f,
          (g_atmo.haze > 0.0f ? g_atmo.haze : 1.0f) * (nbgo ? local_air_haze() : 1.0f) },   // w: x the sky's Local Air haze (am. 22)
        { 0.0f, 1.0f, 0.0f, (float)g_cloudEvolveT },                                // w formation time
        { 0.0f, 0.0f, 0.0f, (float)(g_cloudFrame & 0xffff) },
        { 0.0f, 0.0f, 0.0f, g_cloudsFormation ? wx[5] : 0.0f },                        // w mid-level sheet amount
        { 0.0f, 0.0f, 0.0f, wx[6] },                                                    // w its altitude (m)
        { 0.0f, 0.0f, 0.0f, g_cloudsFormation ? 1.0f : 0.0f },                         // w formation v2
        { (float)g_cloudW, (float)g_cloudH, g_cloudsStep < 50.0f ? 50.0f : g_cloudsStep, 60000.0f },
        { (float)(g_cloudFrame & 3), g_cloudHistValid ? 1.0f : 0.0f, g_cloudsFresh, 0.06f },
        { hazeExt, g_cloudsOwnHaze ? 1.0f : 0.0f, fogExt, fogH },                      // g_cHaze
        { g_cloudsScale ? 1.0f : 0.0f, g_cloudSpacing, 0.0f, 0.0f },                    // g_cScale (cloud scale v3)
        { g_cloudsShape < 0.0f ? 0.0f : (g_cloudsShape > 1.0f ? 1.0f : g_cloudsShape), g_cloudsShapeEdge, g_cloudsShapeCore,
          g_cloudsShapeDebug ? 1.0f : 0.0f },                                           // g_cShapeL (shape light)
        { g_cloudsMie < 0.0f ? 0.0f : (g_cloudsMie > 1.0f ? 1.0f : g_cloudsMie), g_cloudsMieDrop,
          g_cloudsMieCap < 0.5f ? 0.5f : (g_cloudsMieCap > 0.99f ? 0.99f : g_cloudsMieCap),
          g_cloudsSheetV2 ? 1.0f : 0.0f },                                              // g_cMie (droplet phase; w sheet v2)
        // am. 18: the add-on's alone (no shader reads it): W1's strength, and the cover the game's weather makes (the weather x
        // map, before the menu's amount and the testing / photo-mode override)
        { g_cloudsSkyLight < 0.0f ? 0.0f : (g_cloudsSkyLight > 1.0f ? 1.0f : g_cloudsSkyLight),
          g_cloudCoverNow < 0.0f ? 0.0f : (g_cloudCoverNow > 1.0f ? 1.0f : g_cloudCoverNow), g_cloudsShadowDebug ? 1.0f : 0.0f, 0.0f },
    };
    memcpy(cb, rows, sizeof(rows));
}

// nb = NBGO Lighting's tables (transmittance, sky view, sky parameters) for the CLOUD_NBGO passes, or NULL for ours
static int clouds_run(ID3D11DeviceContext* ctx, ID3D11Buffer* sceneCb, UINT fullW, UINT fullH,
    ID3D11ShaderResourceView* const* nb = NULL)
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
    float cb[18][4];
    clouds_params(cb, nb != NULL);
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
    ID3D11ComputeShader* const* cs = g_cloudCs;
    if (nb != NULL)
    {
        hi[3] = nb[0];   // its transmittance table (t23)
        hi[4] = nb[1];   // its sky-view table (t24)
        hi[6] = nb[2];   // its sky parameters (t26)
        cs = g_cloudCsNb;
    }
    ctx->CSSetShaderResources(20, 7, hi);
    // 0 ambient
    ctx->CSSetShader(cs[0], NULL, 0);
    ctx->CSSetUnorderedAccessViews(0, 1, &g_cloudAmbUav, NULL);
    ctx->Dispatch(1, 1, 1);
    ctx->CSSetUnorderedAccessViews(0, 1, &nullUav, NULL);
    ctx->CSSetShaderResources(25, 1, &g_cloudAmbSrv);
    // 1 march: one pixel per 2x2 block of the image
    UINT qw = (g_cloudW + 1) / 2;
    UINT qh = (g_cloudH + 1) / 2;
    ctx->CSSetShader(cs[1], NULL, 0);
    ctx->CSSetUnorderedAccessViews(0, 1, &g_cloudFreshUav, NULL);
    ctx->Dispatch((qw + 7) / 8, (qh + 7) / 8, 1);
    ctx->CSSetUnorderedAccessViews(0, 1, &nullUav, NULL);
    // 2 rebuild the image from last frame's (reprojected) + this frame's samples
    int cur = g_cloudCur;
    int prev = 1 - cur;
    ID3D11ShaderResourceView* lo[3] = { g_cloudFreshSrv, g_cloudImgSrv[prev], g_cloudCamSrv };
    ctx->CSSetShaderResources(0, 3, lo);
    ctx->CSSetShader(cs[2], NULL, 0);
    ctx->CSSetUnorderedAccessViews(0, 1, &g_cloudImgUav[cur], NULL);
    ctx->Dispatch((g_cloudW + 7) / 8, (g_cloudH + 7) / 8, 1);
    ctx->CSSetUnorderedAccessViews(0, 1, &nullUav, NULL);
    ctx->CSSetShaderResources(0, 3, null3);
    // 3 this frame's camera, for the next rebuild
    ctx->CSSetShader(cs[3], NULL, 0);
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

// At the sky draw: copy Fox's clear-weather sky table (t3) while the weather is clear and steady (every 2 s; the copy keeps
// the view's format). Any thread: the device creates, the drawing context copies.
static void clouds_keep_clear_table(ID3D11DeviceContext* ctx, ID3D11ShaderResourceView* fox, DWORD now)
{
    if (fox == NULL || now - g_skyClearTick < 2000)
    {
        return;
    }
    ID3D11Resource* res = NULL;
    fox->GetResource(&res);
    ID3D11Texture2D* src = NULL;
    if (res == NULL || FAILED(res->QueryInterface(__uuidof(ID3D11Texture2D), (void**)&src)) || src == NULL)
    {
        gi_release((IUnknown**)&res);
        return;
    }
    gi_release((IUnknown**)&res);
    D3D11_TEXTURE2D_DESC sd = {};
    src->GetDesc(&sd);
    AcquireSRWLockExclusive(&g_skyClearLock);
    D3D11_TEXTURE2D_DESC cd = {};
    if (g_skyClearTex != NULL)
    {
        g_skyClearTex->GetDesc(&cd);
    }
    if (g_skyClearTex == NULL || cd.Width != sd.Width || cd.Height != sd.Height || cd.Format != sd.Format ||
        cd.MipLevels != sd.MipLevels || cd.ArraySize != sd.ArraySize)
    {
        gi_release((IUnknown**)&g_skyClearSrv);
        gi_release((IUnknown**)&g_skyClearTex);
        ID3D11Device* dev = NULL;
        ctx->GetDevice(&dev);
        if (dev != NULL)
        {
            D3D11_TEXTURE2D_DESC nd = sd;
            nd.Usage = D3D11_USAGE_DEFAULT;
            nd.BindFlags = D3D11_BIND_SHADER_RESOURCE;
            nd.CPUAccessFlags = 0;
            nd.MiscFlags = 0;
            D3D11_SHADER_RESOURCE_VIEW_DESC vd = {};
            fox->GetDesc(&vd);
            if (FAILED(dev->CreateTexture2D(&nd, NULL, &g_skyClearTex)) ||
                FAILED(dev->CreateShaderResourceView(g_skyClearTex, &vd, &g_skyClearSrv)))
            {
                gi_release((IUnknown**)&g_skyClearSrv);
                gi_release((IUnknown**)&g_skyClearTex);
            }
            dev->Release();
        }
    }
    if (g_skyClearTex != NULL)
    {
        ctx->CopyResource(g_skyClearTex, src);
        g_skyClearTick = now;
    }
    ReleaseSRWLockExclusive(&g_skyClearLock);
    src->Release();
}

// One full-screen pass on the sky pixels (depth test against the bound depth) that writes only alpha: set = the clouds'
// opacity from this frame's cloud image, else 0 (cloud_alpha.hlsl). Everything it touches is put back.
static void clouds_alpha_pass(ID3D11DeviceContext* ctx, int set, UINT w, UINT h)
{
    float v[4] = { (float)w, (float)h, 0.0f, 0.0f };
    ctx->UpdateSubresource(g_cloudAlphaCb, 0, NULL, v, 0, 0);
    ID3D11VertexShader* oldVs = NULL;
    ID3D11GeometryShader* oldGs = NULL;
    ID3D11PixelShader* oldPs = NULL;
    ID3D11InputLayout* oldIl = NULL;
    D3D11_PRIMITIVE_TOPOLOGY oldTopo = D3D11_PRIMITIVE_TOPOLOGY_UNDEFINED;
    ID3D11Buffer* oldCb = NULL;
    ID3D11ShaderResourceView* oldSrv = NULL;
    ID3D11SamplerState* oldSmp = NULL;
    ID3D11BlendState* oldBs = NULL;
    FLOAT oldBf[4];
    UINT oldMask = 0;
    ID3D11DepthStencilState* oldDss = NULL;
    UINT oldRef = 0;
    ID3D11RasterizerState* oldRs = NULL;
    ctx->VSGetShader(&oldVs, NULL, NULL);
    ctx->GSGetShader(&oldGs, NULL, NULL);
    ctx->PSGetShader(&oldPs, NULL, NULL);
    ctx->IAGetInputLayout(&oldIl);
    ctx->IAGetPrimitiveTopology(&oldTopo);
    ctx->PSGetConstantBuffers(0, 1, &oldCb);
    ctx->PSGetShaderResources(0, 1, &oldSrv);
    ctx->PSGetSamplers(0, 1, &oldSmp);
    ctx->OMGetBlendState(&oldBs, oldBf, &oldMask);
    ctx->OMGetDepthStencilState(&oldDss, &oldRef);
    ctx->RSGetState(&oldRs);
    ID3D11ShaderResourceView* img = set ? g_cloudImgSrv[1 - g_cloudCur] : NULL;   // this frame's (the sky draw flipped it)
    ctx->VSSetShader(g_cloudAlphaVs, NULL, 0);
    ctx->GSSetShader(NULL, NULL, 0);
    ctx->PSSetShader(g_cloudAlphaPs[set ? 1 : 0], NULL, 0);
    ctx->IASetInputLayout(NULL);
    ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    ctx->PSSetConstantBuffers(0, 1, &g_cloudAlphaCb);
    ctx->PSSetShaderResources(0, 1, &img);
    ctx->PSSetSamplers(0, 1, &g_cloudSmp[1]);
    const FLOAT bf[4] = { 0.0f, 0.0f, 0.0f, 0.0f };
    ctx->OMSetBlendState(g_cloudAlphaBlend, bf, 0xffffffffu);
    ctx->OMSetDepthStencilState(g_cloudAlphaDss, 0);
    ctx->RSSetState(g_cloudAlphaRs);
    ctx->Draw(3, 0);
    ctx->VSSetShader(oldVs, NULL, 0);
    ctx->GSSetShader(oldGs, NULL, 0);
    ctx->PSSetShader(oldPs, NULL, 0);
    ctx->IASetInputLayout(oldIl);
    ctx->IASetPrimitiveTopology(oldTopo);
    ctx->PSSetConstantBuffers(0, 1, &oldCb);
    ctx->PSSetShaderResources(0, 1, &oldSrv);
    ctx->PSSetSamplers(0, 1, &oldSmp);
    ctx->OMSetBlendState(oldBs, oldBf, oldMask);
    ctx->OMSetDepthStencilState(oldDss, oldRef);
    ctx->RSSetState(oldRs);
    gi_release((IUnknown**)&oldVs);
    gi_release((IUnknown**)&oldGs);
    gi_release((IUnknown**)&oldPs);
    gi_release((IUnknown**)&oldIl);
    gi_release((IUnknown**)&oldCb);
    gi_release((IUnknown**)&oldSrv);
    gi_release((IUnknown**)&oldSmp);
    gi_release((IUnknown**)&oldBs);
    gi_release((IUnknown**)&oldDss);
    gi_release((IUnknown**)&oldRs);
}

// ADR-0070 am. 18: the add-on's weather light (NbgoWeatherLight): [0..3] its scale of the game's ambient under our clouds (rgb,
// current), [4..7] the physical sky's levels (sunlight above the air, the game's sky sun x exposure, its ground sun x exposure,
// current). 0 = no add-on (or an older one).
static int clouds_weather_light(float out[8])
{
    typedef int (*Fn)(float*, int);
    HMODULE addon = GetModuleHandleW(L"NBGO-Lighting.addon64");
    Fn fn = addon != NULL ? reinterpret_cast<Fn>(GetProcAddress(addon, "NbgoWeatherLight")) : NULL;
    return fn != NULL ? fn(out, 8) : 0;
}

// Draw hooks (Draw / DrawIndexed), before Fox's draw. 1 = handled (the draw was issued or skipped here).
// ADR-0070 am. 3 (C0): with NBGO Lighting the clouds are marched in the add-on, at its own physical sky's draw
// (nbgo_clouds.cpp, our shaders lit by its tables); the plugin sends it the cClouds rows once a frame (the weather,
// region, wind and formation only it knows). Null rows: no clouds. Called at ReShade's present (companion_present).
static void clouds_send_params(void)
{
    HMODULE addon = GetModuleHandleW(L"NBGO-Lighting.addon64");
    typedef void (*SetParamsFn)(const float*, int);
    SetParamsFn set = addon != NULL ? reinterpret_cast<SetParamsFn>(GetProcAddress(addon, "NbgoSetCloudParams")) : NULL;
    if (set == NULL)
    {
        return;
    }
    if (!g_cloudsEnable || !g_cloudsOn)
    {
        set(NULL, 0);
        return;
    }
    float cb[18][4];
    clouds_params(cb, 1);
    // ADR-0063 am. 3: row 14's w (unused by the shaders) = 1 + the day weight: the add-on lifts the sun to its clear weather's
    // level only by day (at night the game's light is the moon, which the lift raised up to 8 times)
    cb[14][3] = 1.0f + (g_atmo.day < 0.0f ? 0.0f : (g_atmo.day > 1.0f ? 1.0f : g_atmo.day));
    g_cloudTick = GetTickCount();   // drawn: the cover does not jump to the weather's at the next send
    set(&cb[0][0], 72);   // 18 rows (an add-on from before am. 14 / 15 / 18 takes the first 15 / 16 / 17)
    const DWORD now = g_cloudTick;
    if (now - g_cloudLogTick > 60000)
    {
        g_cloudLogTick = now;
        char line[200];
        _snprintf_s(line, sizeof(line), _TRUNCATE, "mgsvcs_core: clouds: sent to the physical sky (cover %.2f, base %.0f m, "
            "brightness %.2f)", (double)g_cloudCoverShown, (double)g_cloudBaseNow, (double)g_cloudsNbBright);
        log_core(line);
    }
}

static int clouds_draw(ID3D11DeviceContext* ctx, CsDrawFn issue, void* fn, UINT a, UINT b, INT c)
{
    atmo_sky_sun_capture(ctx);   // Fox's sky constants (its visible sun), clouds or not
    if (g_companion)
    {
        return 0;   // ADR-0070 am. 3: NBGO Lighting marches and draws the clouds, and leaves out Fox's layers
    }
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
    // Fox's stars: x the cloud transmittance. Our sky leaves alpha at 0 (the HDR luminance the bloom reads, as Fox's sky does),
    // so the clouds' opacity goes into alpha for this draw only and back to 0 after it (fix 2026-10-19)
    if (g_cloudStarPsN > 0 && clouds_ps_in(t_lastPs, g_cloudStarPs, g_cloudStarPsN))
    {
        if (!g_cloudsStars || g_cloudStarBlend == NULL || now - g_cloudTick > 250 || g_cloudAlphaPs[1] == NULL)
        {
            return 0;
        }
        ID3D11RenderTargetView* rtv = NULL;
        ID3D11DepthStencilView* dsv = NULL;
        ctx->OMGetRenderTargets(1, &rtv, &dsv);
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
        const int depthOk = dsv != NULL;
        gi_release((IUnknown**)&dsv);
        if (!depthOk || w < 64 || h < 64)
        {
            return 0;   // without the depth the alpha passes would cover the ground too: the stars draw as Fox's
        }
        clouds_alpha_pass(ctx, 1, w, h);
        ID3D11BlendState* oldBs = NULL;
        float oldF[4];
        UINT oldMask = 0;
        ctx->OMGetBlendState(&oldBs, oldF, &oldMask);
        ctx->OMSetBlendState(g_cloudStarBlend, oldF, oldMask);
        issue(ctx, fn, a, b, c);
        ctx->OMSetBlendState(oldBs, oldF, oldMask);
        gi_release((IUnknown**)&oldBs);
        clouds_alpha_pass(ctx, 0, w, h);
        return 1;
    }
    // ADR-0070 am. 3 (C0): with NBGO Lighting, Fox's sky draw (its own shader bound: companion mode does not swap it) is
    // drawn by the add-on's physical sky. The clouds are marched here, lit by that sky's tables, and handed to it; the draw
    // goes on to it unchanged. Without the physical sky (the game's look) there are no clouds.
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
    // [lighting] cloud_sun_level (Lighting v1 S4): the clouds lit by the ground's sun, pi x the S1 anchor (held; it measures on
    // clear days and is right at every hour with [lighting] true_sun), z = 2 (sky_dome_ps.hlsl); without a measured anchor
    // (a session that started in bad weather) the match to Fox's sky as before
    const float dayF = g_atmo.day > 0.0f ? g_atmo.day : 0.0f;
    const int sunLevel = g_cloudsSunLevel && g_atmoFox.anchor[3] > 0.5f && g_atmoFox.anchor[0] > 0.0f &&
        GetTickCount() - g_atmoFox.tick < 2000;
    // the clear sky behind the clouds: keep Fox's clear table while clear, put the copy in its place in other weathers
    const int clearSteady = g_atmo.known && g_atmo.weather[0] == 0 && g_atmo.weather[2] == 0;
    ID3D11ShaderResourceView* foxT3 = NULL;
    ctx->PSGetShaderResources(3, 1, &foxT3);
    if (clearSteady)
    {
        clouds_keep_clear_table(ctx, foxT3, now);
    }
    const int useClear = g_cloudsClearSky && !clearSteady && g_skyClearSrv != NULL && g_skyClearTick != 0;
    // S6: the clear weather's sky level held through bad weather (t7 = the atmosphere state, its [29], [30])
    const int hold = g_cloudsClearSky && g_atmoStateSrv != NULL;
    // [lighting] cloud_game_level (2026-10-21): the deck at the game's own sky level in its overcast (t9 Fox's own table of this
    // weather, t10 the clouds' ambient; sky_dome_ps.hlsl CloudGameLift)
    const int gameLvl = g_cloudGameLevel && foxT3 != NULL && g_cloudAmbSrv != NULL;
    // ... and [lighting] cloud_horizon_haze (2026-10-21): the haze in front of our clouds takes the game's own sky (t9 too)
    const int foxTab = foxT3 != NULL && g_cloudAmbSrv != NULL && (gameLvl || g_cloudHorizonHaze > 0.0f);
    float v[28] = { g_atmoDome, g_atmoColour, sunLevel ? 2.0f : 1.0f,
        g_cloudsBright * dayF * (sunLevel ? 3.14159265f * g_atmoFox.anchor[0] : 1.0f), useClear ? 1.0f : 0.0f,
        hold ? 1.0f : 0.0f, 0.0f, 0.0f };
    skydome_s7(v);   // S7: as skydome_bind set it (t6 bound there)
    skydome_p6(v, gameLvl, foxTab);
    ctx->UpdateSubresource(g_skyDomeCb, 0, NULL, v, 0, 0);
    ID3D11ShaderResourceView* oldT9[2] = { NULL, NULL };
    if (foxTab)
    {
        ctx->PSGetShaderResources(9, 2, oldT9);
        ID3D11ShaderResourceView* t9[2] = { foxT3, g_cloudAmbSrv };
        ctx->PSSetShaderResources(9, 2, t9);
    }
    ID3D11ShaderResourceView* oldT5 = NULL;
    ctx->PSGetShaderResources(5, 1, &oldT5);
    ctx->PSSetShaderResources(5, 1, &g_cloudImgSrv[g_cloudCur]);
    ID3D11ShaderResourceView* oldT7 = NULL;
    ctx->PSGetShaderResources(7, 1, &oldT7);
    ID3D11ShaderResourceView* st7 = hold ? g_atmoStateSrv : NULL;
    ctx->PSSetShaderResources(7, 1, &st7);
    if (useClear)
    {
        ctx->PSSetShaderResources(3, 1, &g_skyClearSrv);
    }
    issue(ctx, fn, a, b, c);
    if (useClear)
    {
        ctx->PSSetShaderResources(3, 1, &foxT3);
    }
    if (foxTab)
    {
        ctx->PSSetShaderResources(9, 2, oldT9);
        gi_release((IUnknown**)&oldT9[0]);
        gi_release((IUnknown**)&oldT9[1]);
    }
    gi_release((IUnknown**)&foxT3);
    ctx->PSSetShaderResources(5, 1, &oldT5);
    gi_release((IUnknown**)&oldT5);
    ctx->PSSetShaderResources(7, 1, &oldT7);
    gi_release((IUnknown**)&oldT7);
    // back to "no clouds" for any other draw with the copy bound before Fox binds its next shader
    float v0[28] = { g_atmoDome, g_atmoColour, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f };
    skydome_s7(v0);
    skydome_p6(v0, 0, 0);
    ctx->UpdateSubresource(g_skyDomeCb, 0, NULL, v0, 0, 0);
    g_cloudCur = 1 - g_cloudCur;
    g_cloudTick = now;
    if (now - g_cloudLogTick > 60000)
    {
        g_cloudLogTick = now;
        float wxv[5];
        clouds_weather(wxv);
        char line[200];
        _snprintf_s(line, sizeof(line), _TRUNCATE, "mgsvcs_core: clouds: drawing (image %ux%u, frame %u, cover %.2f type %.2f base "
            "%.0f m)", g_cloudW, g_cloudH, g_cloudFrame, (double)(wxv[0] * g_cloudsCover), (double)wxv[1],
            (double)(wxv[4] + g_cloudsBase));
        log_core(line);
    }
    return 1;
}
