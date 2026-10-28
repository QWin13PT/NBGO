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

#include "mgsvcs_bluenoise.h"   // kCloudBlueNoise64 ([clouds] blue_noise)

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
// (steadier image: g_cloudsCutReset, g_cloudsOwnDistance, g_cloudsBlueNoise, g_cloudsNoiseMips in mgsvcs_lightmodel.h, so the
// menu's safe defaults reach them)
// Lighting v1 S4 (formation v2, [clouds] formation, off by default): cells that form and dissolve, cumulus that boils, banks
// tens of km wide, towers in the densest parts, anvils, a mid-level sheet (altocumulus / altostratus, per weather), cumulus
// that builds through the afternoon (Fox's clock), clouds that lead a turn for the worse and lag a clearing
static int g_cloudsFormation = 1;
// [clouds] sync_fade (2026-10-19, on): the cover follows the game's own weather fade (no lead / lag, a 3 s anti-jump filter
// instead of the 15 s rise / 1 min clearing): the fog is the game's again, and it follows only the game's fade, so a deck that
// cleared a minute later hung over the game's clear-blue haze (screenshot 20261019164927, photo mode cloudy -> clear; the log
// shows photo mode switches the weather at once, blend 1.00, so the filter is short; natural changes fade over ~20 s)
static int g_cloudsSyncFade = 1;
// [clouds] scale (cloud scale v3, 2026-10-19): fair-weather cumulus at real dimensions (cloud_common.hlsli CloudV3): one per
// convective cell spaced 2.5 x the base above the ground, wider than deep, a hard flat base; the clear-weather base per region
// at the condensation level, 125 m per degree of dew-point depression above the ground (Afghanistan dry ~18 deg: ~2.25 km;
// Africa humid ~7 deg: ~0.9 km; the sea ~5 deg: ~0.65 km; ground heights from the log: Afghanistan ~350 m, Africa ~50 m, sea 0)
static int g_cloudsScale = 1;
static float g_cloudSpacing = 4000.0f;   // this frame's convective cell spacing (m)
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
static ID3D11Texture2D* g_cloudFreshDepthTex = NULL;   // own_distance: (opacity x distance, opacity) of this frame's samples
static ID3D11ShaderResourceView* g_cloudFreshDepthSrv = NULL;
static ID3D11UnorderedAccessView* g_cloudFreshDepthUav = NULL;
static ID3D11ShaderResourceView* g_cloudBlueSrv = NULL;   // blue_noise: our 64 x 64 table (mgsvcs_bluenoise.h)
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
// [clouds] light_path as clouds_run set it this frame (the sky draw that follows reads them)
static int g_cloudPathLive = 0;
static int g_cloudFoxDaySide = 1;
static float g_cloudSkyW = 1.0f;
static float g_cloudKeyW = 1.0f;

static void clouds_ini_line(const char* line, const char* val)
{
    float f = (float)atof(val);
    int i = atoi(val);
    if (strstr(line, "light_path")) g_cloudsLightPath = i != 0;   // mgsvcs_lightmodel.h (ADR-0044 amendment 2026-10-23)
    else if (strstr(line, "cut_reset")) g_cloudsCutReset = i != 0;
    else if (strstr(line, "own_distance")) g_cloudsOwnDistance = i != 0;
    else if (strstr(line, "blue_noise")) g_cloudsBlueNoise = i < 0 ? 0 : (i > 2 ? 2 : i);
    else if (strstr(line, "noise_mips")) g_cloudsNoiseMips = i != 0;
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
    // with its mip chain (made once after the noise pass): noise_mips reads coarser levels far away; level 0 is as before
    D3D11_TEXTURE3D_DESC td = {};
    td.Width = n;
    td.Height = n;
    td.Depth = n;
    td.MipLevels = 0;
    td.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    td.BindFlags = D3D11_BIND_UNORDERED_ACCESS | D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET;
    td.MiscFlags = D3D11_RESOURCE_MISC_GENERATE_MIPS;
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
        cd.ByteWidth = 17 * 16;   // + g_cHaze, g_cScale, g_cPath, g_cStab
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
    if (ok)
    {
        // blue_noise: our 64 x 64 table (tools/make_bluenoise.py); without it the switch keeps white noise
        D3D11_TEXTURE2D_DESC bd = {};
        bd.Width = 64;
        bd.Height = 64;
        bd.MipLevels = 1;
        bd.ArraySize = 1;
        bd.Format = DXGI_FORMAT_R8_UNORM;
        bd.SampleDesc.Count = 1;
        bd.Usage = D3D11_USAGE_IMMUTABLE;
        bd.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        D3D11_SUBRESOURCE_DATA bs = { kCloudBlueNoise64, 64, 0 };
        ID3D11Texture2D* bt = NULL;
        if (SUCCEEDED(dev->CreateTexture2D(&bd, &bs, &bt)) && bt != NULL)
        {
            dev->CreateShaderResourceView(bt, NULL, &g_cloudBlueSrv);
            bt->Release();
        }
    }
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
    gi_release((IUnknown**)&g_cloudFreshDepthSrv);
    gi_release((IUnknown**)&g_cloudFreshDepthUav);
    gi_release((IUnknown**)&g_cloudFreshDepthTex);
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
    ok = ok && clouds_make_tex2d(dev, (w + 1) / 2, (h + 1) / 2, DXGI_FORMAT_R32G32_FLOAT, &g_cloudFreshDepthTex,
        &g_cloudFreshDepthSrv, &g_cloudFreshDepthUav);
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
        out[k] = g_atmoWx[a].cloud[k] + (g_atmoWx[b].cloud[k] - g_atmoWx[a].cloud[k]) * tk;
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
    // [clouds] light_path (ADR-0044 amendment 2026-10-23): on while the clouds' own sky view LUT is fresh (atmo_sky_run made it
    // this frame), so the sun, the LUT and the scale switch together. Their sky light fades with Fox's day factor on its day
    // side only: at Fox's sun-to-moon switch (~-4 deg) the earth's shadow already covers every layer we draw, and from then on
    // the sky behind the clouds is Fox's night sky; at night the moon's sky light is full
    // (the light path needs [lighting] true_sun: without it the land is lit by Fox's clamped light and the clouds by day would
    // not be today's)
    ID3D11ShaderResourceView* cloudLut = (g_cloudsLightPath && g_atmoTrueSun) ? atmo_cloud_lut() : NULL;
    const int pathLive = cloudLut != NULL;
    const int foxDaySide = g_atmo.todHours < 0.0f || (g_atmo.todHours >= g_atmoSunrise && g_atmo.todHours < g_atmoSunset);
    float skyW = foxDaySide ? (g_atmo.day < 0.0f ? 0.0f : (g_atmo.day > 1.0f ? 1.0f : g_atmo.day)) : 1.0f;
    // the key light (sun, then moon) crosses through 0 over 4 game minutes either side of each switch: the far cirrus toward
    // the sun keeps a little sunlight at -4 deg (offline sweep 2026-10-23), which the ~3e-4 moon would otherwise cut at once
    float keyW = 1.0f;
    if (g_atmo.todHours >= 0.0f)
    {
        const float kFade = 4.0f / 60.0f;
        const float hr = g_atmo.todHours;
        const float sinceRise = hr >= g_atmoSunrise ? hr - g_atmoSunrise : hr + 24.0f - g_atmoSunrise;
        const float sinceSet = hr >= g_atmoSunset ? hr - g_atmoSunset : hr + 24.0f - g_atmoSunset;
        const float toNext = foxDaySide ? g_atmoSunset - hr : (hr >= g_atmoSunset ? g_atmoSunrise + 24.0f - hr : g_atmoSunrise - hr);
        const float since = foxDaySide ? sinceRise : sinceSet;
        const float nearest = since < toNext ? since : toNext;   // hours to the nearer switch
        keyW = nearest / kFade;
        keyW = keyW < 0.0f ? 0.0f : (keyW > 1.0f ? 1.0f : keyW);
    }
    // the moonlit sky's light on the clouds comes in with the moon (at Fox's switch it would otherwise start at full)
    skyW = foxDaySide ? skyW : keyW;
    g_cloudPathLive = pathLive;
    g_cloudKeyW = keyW;
    g_cloudFoxDaySide = foxDaySide;
    g_cloudSkyW = skyW;
    float cb[17][4] = {
        { g_cloudBaseNow, 9000.0f, 32000.0f, 9000.0f },
        { (float)g_cloudWindX, (float)g_cloudWindZ, (float)g_cloudWindX * 0.3f, (float)g_cloudWindZ * 0.3f },
        { 7000.0f, 500.0f, g_cloudsErosion, 0.08f * g_cloudsDensity },
        { cover, wx[1], wx[2], wx[3] },
        { 0.8f, -0.3f, 0.25f, 0.5f },
        { g_cloudsAmbient, g_cloudsPowder, 1.0f, g_atmo.haze > 0.0f ? g_atmo.haze : 1.0f },
        { 0.0f, 1.0f, 0.0f, (float)g_cloudEvolveT },                                // w formation time
        { 0.0f, 0.0f, 0.0f, (float)(g_cloudFrame & 0xffff) },
        { 0.0f, 0.0f, 0.0f, g_cloudsFormation ? wx[5] : 0.0f },                        // w mid-level sheet amount
        { 0.0f, 0.0f, 0.0f, wx[6] },                                                    // w its altitude (m)
        { 0.0f, 0.0f, 0.0f, g_cloudsFormation ? 1.0f : 0.0f },                         // w formation v2
        { (float)g_cloudW, (float)g_cloudH, g_cloudsStep < 50.0f ? 50.0f : g_cloudsStep, 60000.0f },
        { (float)(g_cloudFrame & 3), g_cloudHistValid ? 1.0f : 0.0f, g_cloudsFresh, 0.06f },
        { hazeExt, g_cloudsOwnHaze ? 1.0f : 0.0f, fogExt, fogH },                      // g_cHaze
        { g_cloudsScale ? 1.0f : 0.0f, g_cloudSpacing, 0.0f, 0.0f },                    // g_cScale (cloud scale v3)
        { pathLive ? 1.0f : 0.0f, skyW, keyW, 0.0f },                                   // g_cPath (one light path)
        // g_cStab (steadier image): the shader's blue-noise modes are 1 golden ratio, 2 random shift (the INI's 2 and 1)
        { g_cloudsCutReset ? 1.0f : 0.0f, (g_cloudsOwnDistance && g_cloudFreshDepthUav != NULL) ? 1.0f : 0.0f,
            (g_cloudsBlueNoise > 0 && g_cloudBlueSrv != NULL) ? (g_cloudsBlueNoise == 1 ? 2.0f : 1.0f) : 0.0f,
            g_cloudsNoiseMips ? 1.0f : 0.0f },
    };
    ctx->UpdateSubresource(g_cloudCb, 0, NULL, cb, 0, 0);

    // save what we touch on the compute stage
    ID3D11ComputeShader* oldCs = NULL;
    ID3D11ClassInstance* oldInst[16];
    UINT oldInstN = 16;
    ID3D11Buffer* oldCb[3] = { NULL, NULL, NULL };   // b0, b2, b4
    ID3D11ShaderResourceView* oldLo[4] = {};          // t0..t3
    ID3D11ShaderResourceView* oldHi[9] = {};          // t20..t28
    ID3D11SamplerState* oldSmp[2] = { NULL, NULL };   // s4, s5
    ID3D11UnorderedAccessView* oldUav[2] = { NULL, NULL };
    ctx->CSGetShader(&oldCs, oldInst, &oldInstN);
    ctx->CSGetConstantBuffers(0, 1, &oldCb[0]);
    ctx->CSGetConstantBuffers(2, 1, &oldCb[1]);
    ctx->CSGetConstantBuffers(4, 1, &oldCb[2]);
    ctx->CSGetShaderResources(0, 4, oldLo);
    ctx->CSGetShaderResources(20, 9, oldHi);
    ctx->CSGetSamplers(4, 2, oldSmp);
    ctx->CSGetUnorderedAccessViews(0, 2, oldUav);

    ID3D11UnorderedAccessView* nullUav = NULL;
    ID3D11UnorderedAccessView* null2u[2] = { NULL, NULL };
    ID3D11ShaderResourceView* null3[4] = { NULL, NULL, NULL, NULL };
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
        ctx->GenerateMips(g_cloudNoiseSrv[0]);   // the noise volumes' mip chains (noise_mips)
        ctx->GenerateMips(g_cloudNoiseSrv[1]);
        g_cloudNoiseDone = 1;
        log_core("mgsvcs_core: clouds: noise volumes (with mip levels) and weather map generated");
    }
    ctx->CSSetConstantBuffers(2, 1, &sceneCb);
    ctx->CSSetConstantBuffers(4, 1, &g_cloudCb);
    ID3D11ShaderResourceView* hi[9] = { g_cloudNoiseSrv[0], g_cloudNoiseSrv[1], g_cloudNoiseSrv[2], g_atmoLutSrv[0],
        g_atmoLutSrv[2], NULL, g_atmoStateSrv, cloudLut,   // t27: the clouds' own sky view (or the land's when equal)
        g_cloudBlueSrv };                                  // t28: blue_noise
    ctx->CSSetShaderResources(20, 9, hi);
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
    ID3D11UnorderedAccessView* u2[2] = { g_cloudFreshUav, g_cloudsOwnDistance ? g_cloudFreshDepthUav : NULL };   // u1: own_distance
    ctx->CSSetUnorderedAccessViews(0, 2, u2, NULL);
    ctx->Dispatch((qw + 7) / 8, (qh + 7) / 8, 1);
    ctx->CSSetUnorderedAccessViews(0, 2, null2u, NULL);
    // 2 rebuild the image from last frame's (reprojected) + this frame's samples
    int cur = g_cloudCur;
    int prev = 1 - cur;
    ID3D11ShaderResourceView* lo[4] = { g_cloudFreshSrv, g_cloudImgSrv[prev], g_cloudCamSrv,
        g_cloudsOwnDistance ? g_cloudFreshDepthSrv : NULL };
    ctx->CSSetShaderResources(0, 4, lo);
    ctx->CSSetShader(g_cloudCs[2], NULL, 0);
    ctx->CSSetUnorderedAccessViews(0, 1, &g_cloudImgUav[cur], NULL);
    ctx->Dispatch((g_cloudW + 7) / 8, (g_cloudH + 7) / 8, 1);
    ctx->CSSetUnorderedAccessViews(0, 1, &nullUav, NULL);
    ctx->CSSetShaderResources(0, 4, null3);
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
    ctx->CSSetShaderResources(0, 4, oldLo);
    ctx->CSSetShaderResources(20, 9, oldHi);
    ctx->CSSetSamplers(4, 2, oldSmp);
    ctx->CSSetUnorderedAccessViews(0, 2, oldUav, NULL);
    gi_release((IUnknown**)&oldCs);
    for (UINT i = 0; i < oldInstN && i < 16; ++i)
    {
        gi_release((IUnknown**)&oldInst[i]);
    }
    for (int i = 0; i < 3; ++i)
    {
        gi_release((IUnknown**)&oldCb[i]);
    }
    for (int i = 0; i < 4; ++i)
    {
        gi_release((IUnknown**)&oldLo[i]);
    }
    for (int i = 0; i < 9; ++i)
    {
        gi_release((IUnknown**)&oldHi[i]);
    }
    gi_release((IUnknown**)&oldSmp[0]);
    gi_release((IUnknown**)&oldSmp[1]);
    gi_release((IUnknown**)&oldUav[0]);
    gi_release((IUnknown**)&oldUav[1]);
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

// [clouds] light_path (ADR-0044 amendment 2026-10-24, "daytime stays exactly as now"): cloud_scale_cs.hlsl, one thread at the
// sky draw before it. It computes today's match of the clouds to the game's visible sky (kk x sunI, the same code as the sky
// copy: fox_sky.hlsli) and keeps its ratio to the physical level while the sun is 4 deg+ up (by day) or the moon 20 deg+ up
// (at night), so below those heights the clouds keep the match's level (state [36..39]; the sky copy reads [38]). table: the
// inscatter table the sky draw reads (Fox's t3, or our clear copy). 1 = ran (else the sky copy keeps today's z = 1).
static ID3D11ComputeShader* g_cloudScaleCs = NULL;
static ID3D11Buffer* g_cloudScaleCb = NULL;
static int g_cloudScaleFailed = 0;

static int clouds_scale_run(ID3D11DeviceContext* ctx, ID3D11ShaderResourceView* table, int clearT, int hold)
{
    if (g_cloudScaleFailed || g_atmoStateUav == NULL || g_atmoLutSrv[2] == NULL || table == NULL || g_cloudSmp[1] == NULL)
    {
        return 0;
    }
    if (g_cloudScaleCs == NULL)
    {
        ID3D11Device* dev = NULL;
        ctx->GetDevice(&dev);
        if (dev != NULL)
        {
            g_cloudScaleCs = gi_compile_cs(dev, "cloud_scale_cs.hlsl", NULL);
            D3D11_BUFFER_DESC bd = {};
            bd.ByteWidth = 5 * 16;
            bd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
            if (g_cloudScaleCs != NULL && FAILED(dev->CreateBuffer(&bd, NULL, &g_cloudScaleCb)))
            {
                g_cloudScaleCb = NULL;
            }
            dev->Release();
        }
        if (g_cloudScaleCs == NULL || g_cloudScaleCb == NULL)
        {
            gi_release((IUnknown**)&g_cloudScaleCs);
            g_cloudScaleFailed = 1;
            log_core("mgsvcs_core: clouds: their scale pass failed (cloud_scale_cs.hlsl): the light path keeps today's match");
            return 0;
        }
        log_core("mgsvcs_core: clouds: scale pass ready (today's match held below 4 deg sun / 20 deg moon: [clouds] light_path)");
    }
    {
        // once: the table's mip levels (the pass reads level 0, the sky copy Samples it; the same while it has one)
        static int mipLogged = 0;
        if (!mipLogged)
        {
            mipLogged = 1;
            ID3D11Resource* res = NULL;
            table->GetResource(&res);
            ID3D11Texture2D* tex = NULL;
            if (res != NULL && SUCCEEDED(res->QueryInterface(__uuidof(ID3D11Texture2D), (void**)&tex)) && tex != NULL)
            {
                D3D11_TEXTURE2D_DESC td = {};
                tex->GetDesc(&td);
                char line[160];
                _snprintf_s(line, sizeof(line), _TRUNCATE, "mgsvcs_core: clouds: the sky's inscatter table %ux%u, format %d, "
                    "%u mip level(s)%s", td.Width, td.Height, (int)td.Format, td.MipLevels, td.MipLevels > 1 ?
                    " (the scale pass reads level 0: its match may differ a little from the sky copy's)" : "");
                log_core(line);
                tex->Release();
            }
            gi_release((IUnknown**)&res);
        }
    }
    ID3D11Buffer* mat = NULL;
    ID3D11Buffer* scene = NULL;
    ctx->PSGetConstantBuffers(4, 1, &mat);
    ctx->PSGetConstantBuffers(2, 1, &scene);
    if (mat == NULL || scene == NULL)
    {
        gi_release((IUnknown**)&mat);
        gi_release((IUnknown**)&scene);
        return 0;
    }
    float sa = 0.0f;
    float sc = 0.0f;
    cloud_measured_for_map(&sa, &sc);
    float rd[4];
    float rn[4];
    cloud_measured_ratios(rd, rn);
    // a new map forgets this session's ratios (the game's sky constants are per map); an unknown map (loads) keeps them
    static LONG lastMap = 0;
    const LONG rg = g_skyRegion;
    const int reset = rg >= 1 && rg <= 3 && lastMap >= 1 && rg != lastMap;
    lastMap = (rg >= 1 && rg <= 3) ? rg : lastMap;
    const float cb[20] = { g_cloudFoxDaySide ? 1.0f : 0.0f, clearT ? 1.0f : 0.0f, g_atmoColour, hold ? 1.0f : 0.0f,
        rd[0], rd[1], rd[2], rd[3], rn[0], rn[1], rn[2], rn[3],
        sa, sc, sinf(g_atmoSunFloor * 0.01745329f), sinf(20.0f * 0.01745329f),
        reset ? 1.0f : 0.0f, 0.0f, 0.0f, 0.0f };
    ctx->UpdateSubresource(g_cloudScaleCb, 0, NULL, cb, 0, 0);
    ID3D11ComputeShader* oldCs = NULL;
    ID3D11ClassInstance* oldInst[16];
    UINT oldInstN = 16;
    ID3D11Buffer* oldCb[3] = { NULL, NULL, NULL };
    ID3D11ShaderResourceView* oldSrv[2] = { NULL, NULL };
    ID3D11SamplerState* oldSmp = NULL;
    ID3D11UnorderedAccessView* oldUav = NULL;
    ctx->CSGetShader(&oldCs, oldInst, &oldInstN);
    ctx->CSGetConstantBuffers(0, 3, oldCb);
    ctx->CSGetShaderResources(0, 2, oldSrv);
    ctx->CSGetSamplers(0, 1, &oldSmp);
    ctx->CSGetUnorderedAccessViews(0, 1, &oldUav);
    ID3D11Buffer* cbs[3] = { mat, g_cloudScaleCb, scene };
    ID3D11ShaderResourceView* srvs[2] = { table, g_atmoLutSrv[2] };
    ctx->CSSetConstantBuffers(0, 3, cbs);
    ctx->CSSetShaderResources(0, 2, srvs);
    ctx->CSSetSamplers(0, 1, &g_cloudSmp[1]);
    ctx->CSSetUnorderedAccessViews(0, 1, &g_atmoStateUav, NULL);
    ctx->CSSetShader(g_cloudScaleCs, NULL, 0);
    ctx->Dispatch(1, 1, 1);
    ID3D11UnorderedAccessView* nullUav = NULL;
    ctx->CSSetUnorderedAccessViews(0, 1, &nullUav, NULL);
    ctx->CSSetShader(oldCs, oldInstN > 0 ? oldInst : NULL, oldInstN);
    ctx->CSSetConstantBuffers(0, 3, oldCb);
    ctx->CSSetShaderResources(0, 2, oldSrv);
    ctx->CSSetSamplers(0, 1, &oldSmp);
    ctx->CSSetUnorderedAccessViews(0, 1, &oldUav, NULL);
    gi_release((IUnknown**)&oldCs);
    for (UINT i = 0; i < oldInstN && i < 16; ++i)
    {
        gi_release((IUnknown**)&oldInst[i]);
    }
    for (int i = 0; i < 3; ++i)
    {
        gi_release((IUnknown**)&oldCb[i]);
    }
    gi_release((IUnknown**)&oldSrv[0]);
    gi_release((IUnknown**)&oldSrv[1]);
    gi_release((IUnknown**)&oldSmp);
    gi_release((IUnknown**)&oldUav);
    gi_release((IUnknown**)&mat);
    gi_release((IUnknown**)&scene);
    return 1;
}

// Draw hooks (Draw / DrawIndexed), before Fox's draw. 1 = handled (the draw was issued or skipped here).
static int clouds_draw(ID3D11DeviceContext* ctx, CsDrawFn issue, void* fn, UINT a, UINT b, INT c)
{
    atmo_sky_sun_capture(ctx);   // Fox's sky constants (its visible sun), clouds or not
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
    int ran = 0;
    if (sceneCb != NULL && w >= 64 && h >= 64)
    {
        // the menu's Performance list (PROF_CLOUDS): the clouds' light, march, rebuild and camera passes
        ProfQuery pq;
        const int pr = prof_begin(ctx, PROF_CLOUDS, &pq);
        ran = clouds_run(ctx, sceneCb, w, h);
        if (pr)
        {
            prof_end(ctx, &pq);
        }
    }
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
    // [clouds] light_path (z = 3): the scale pass picks the mode (state [38]); w = brightness, g_skyP2.z = the day factor (z = 1
    // carries their product in w: the sky copy multiplies them back for today's match). Without the pass: z = 1.
    const int path = g_cloudPathLive && clouds_scale_run(ctx, useClear ? g_skyClearSrv : foxT3, useClear, hold);
    float v[28] = { g_atmoDome, g_atmoColour, path ? 3.0f : (sunLevel ? 2.0f : 1.0f),
        path ? g_cloudsBright : g_cloudsBright * dayF * (sunLevel ? 3.14159265f * g_atmoFox.anchor[0] : 1.0f),
        useClear ? 1.0f : 0.0f, hold ? 1.0f : 0.0f, path ? dayF : 0.0f, 0.0f };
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
    ID3D11ShaderResourceView* st7 = (hold || path) ? g_atmoStateSrv : NULL;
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
    static int lastPath = -1;
    const int pathChanged = path != lastPath;
    lastPath = path;
    // ... and when the scale pass's mode changes (the sun passing 4 deg, the moon 20 deg, Fox's switch)
    static int lastMode = -9;
    const int modeNow = path ? (int)floorf(g_atmoFox.scaleNow[3] + 0.5f) : -9;
    const int modeChanged = path && modeNow != lastMode;
    lastMode = modeNow;
    if (now - g_cloudLogTick > 60000 || pathChanged || modeChanged)
    {
        g_cloudLogTick = now;
        float wxv[5];
        clouds_weather(wxv);
        // [clouds] light_path: the scale pass's mode and numbers (state [36..39], read back up to ~1 s late)
        const float* sn = g_atmoFox.scaleNow;
        const float* sl = g_atmoFox.scaleLog;
        const float* rdd = g_atmoFox.rDay;
        const float* rnn = g_atmoFox.rNight;
        const float* nc = g_atmoFox.nightCal;
        const char* modeName = sn[3] > 1.5f ? "today's match (sun 4 deg+ up)" : (sn[3] > 0.5f ? "the match to the moonlit sky "
            "(moon 20 deg+ up)" : (sn[3] > -0.5f ? "the match's level held" : "no ratio yet: today's match with its fades"));
        const double skyH = asin(sl[2] < -1.0f ? -1.0 : (sl[2] > 1.0f ? 1.0 : (double)sl[2])) * 57.29578;
        const float lumHeld = 0.2126f * sn[0] + 0.7152f * sn[1] + 0.0722f * sn[2];
        char line[720];
        _snprintf_s(line, sizeof(line), _TRUNCATE, "mgsvcs_core: clouds: drawing (image %ux%u, frame %u; table cover %.2f type "
            "%.2f base %.0f m; drawn cover %.2f base %.0f m) | light path %s%s: %s; key light %s (sky sun %.1f deg) x%.2f, sky "
            "light x%.2f, day %.2f; match %.4g, physical level %.4g, held scale %.4g; ratio day %.4g %.4g %.4g (%s), night %.4g "
            "%.4g %.4g (%s) | night calibration x%.4g (%s, moon %.1f deg) against the day's x%.4g", g_cloudW, g_cloudH,
            g_cloudFrame, (double)(wxv[0] * g_cloudsCover), (double)wxv[1], (double)(wxv[4] + g_cloudsBase),
            (double)g_cloudCoverShown, (double)g_cloudBaseNow, path ? "ON" : (g_cloudsLightPath ? (g_atmoTrueSun ?
            "waiting (sky LUT or scale pass)" : "waiting: needs [lighting] true_sun") : "off"), pathChanged ? " (changed)" : "",
            path ? modeName : "-", g_cloudFoxDaySide ? "sun" : "moon", skyH, (double)g_cloudKeyW, (double)g_cloudSkyW,
            (double)dayF, (double)sl[0], (double)sl[1], (double)lumHeld, (double)rdd[0], (double)rdd[1], (double)rdd[2],
            rdd[3] > 0.5f ? "this session" : "not yet", (double)rnn[0], (double)rnn[1], (double)rnn[2],
            rnn[3] > 0.5f ? "this session" : "not yet", (double)nc[0],
            nc[3] > 0.5f ? (nc[1] > 0.5f ? "measured now" : "last night") : "not measured yet",
            nc[3] > 0.5f ? asin(nc[2] < -1.0f ? -1.0 : (nc[2] > 1.0f ? 1.0 : (double)nc[2])) * 57.29578 : -99.0,
            (double)g_atmoFox.cal[0]);
        log_core(line);
    }
    return 1;
}
