// Atmosphere state (ADR-0030 extended: atmosphere stage 2, "one atmosphere, many consumers"): one description of the air per frame, built from the
// game's own weather and time of day (the photo-mode hooks read Fox's weather struct: current, next and requested ids,
// 0 clear .. 4 fog, and the fade from current to next; mgsvcs_photo.h), so every light effect follows the weather the same way.
// A natural change (probe run 2026-10-18): Fox sets the requested id first, about 30 s later the next id, then fades for about
// 20 s real time and ends with current = next. We fade current -> next by Fox's blend, so every consumer fades with Fox.
// Stage 2 derives one quantity, the DIFFUSENESS d (0 = clear sky, the sun is a sharp disc; 1 = the sun's light is spread over the
// whole sky by cloud, rain, sand or fog), and three consumers read it:
//   - the ray-traced sun cone (mgsvcs_rt.h): the sun as the rays see it grows from the clear-sky size to g_atmoConeMax;
//   - the soft shadow-map filter (sun_light_ps.hlsl via sun_settings_cb): softness and max penumbra x lerp(1, g_atmoSoftMax, d);
//   - the shadow strength (sun_light_ps.hlsl g_sunP3.x): shadows fade toward lit by g_atmoFadeMax x d, because under a diffuse
//     sky that light no longer comes from one direction.
// Later stages (sky model, volumetric fog, clouds) add their quantities here. Weather changes are logged for calibration.
// Included once by mgsvcs_core.cpp after mgsvcs_photo.h (uses ph_struct) and before mgsvcs_menu.h.
#pragma once

// AtmoState, g_atmo and the settings live in mgsvcs_lightmodel.h (the sun settings buffer reads them earlier in the core).

// World state S0 (ADR-0044 amendment 2026-10-17): one log line with the whole state and what Fox's frame says (ids: from =
// current -> to = next, and the requested one; blend,
// time, our derived values, Fox's light direction / raw strength / exposure, Fox's fog rows). Written on every weather change,
// every 2 s while a change blends, and once a minute otherwise: the data recon R1 (is id 5 used?), R7 (blend over time) and R9
// (Fox's fog per weather) need, and the starting point of the brightness anchor (S1).
static void atmo_log_state(const AtmoState& s, const char* why)
{
    char line[600];
    const int foxOk = g_atmoFox.tick != 0 && GetTickCount() - g_atmoFox.tick < 2000 && g_atmoFox.lightDir[3] > 0.5f;
    const float* L = g_atmoFox.lightDir;
    const float* R = g_atmoFox.lightRaw;
    const float* f = g_atmoFox.fog;
    const float lum = 0.2126f * R[0] + 0.7152f * R[1] + 0.0722f * R[2];
    if (foxOk)
    {
        _snprintf_s(line, sizeof(line), _TRUNCATE,
            "mgsvcs_core: world (%s): wx %s(%d) -> %s(%d) blend %.3f (requested %s(%d)), time %.2f h, day %.2f | ours d %.2f haze "
            "%.2f | Fox light dir y %.3f (elev %.1f deg), raw lum %.4g (%.4g %.4g %.4g), exposure %.4g | Fox fog [24] %.4g %.4g "
            "%.4g %.4g [25] %.4g %.4g %.4g %.4g [26] %.4g %.4g %.4g %.4g [27] %.4g %.4g %.4g %.4g",
            why, atmo_weather_name(s.weather[0]), s.weather[0], atmo_weather_name(s.weather[2]), s.weather[2], (double)s.blend,
            atmo_weather_name(s.weather[1]), s.weather[1], (double)s.todHours, (double)s.day, (double)s.diffuse, (double)s.haze,
            (double)L[1], (double)(asinf(L[1] < -1.0f ? -1.0f : (L[1] > 1.0f ? 1.0f : L[1])) * 57.29578f), (double)lum, (double)R[0],
            (double)R[1], (double)R[2], (double)R[3], (double)f[0], (double)f[1], (double)f[2], (double)f[3], (double)f[4],
            (double)f[5], (double)f[6], (double)f[7], (double)f[8], (double)f[9], (double)f[10], (double)f[11], (double)f[12],
            (double)f[13], (double)f[14], (double)f[15]);
    }
    else
    {
        _snprintf_s(line, sizeof(line), _TRUNCATE,
            "mgsvcs_core: world (%s): wx %s(%d) -> %s(%d) blend %.3f (requested %s(%d)), time %.2f h, day %.2f | ours d %.2f haze "
            "%.2f | Fox light and fog not read yet (the sky model pass has not run)",
            why, atmo_weather_name(s.weather[0]), s.weather[0], atmo_weather_name(s.weather[2]), s.weather[2], (double)s.blend,
            atmo_weather_name(s.weather[1]), s.weather[1], (double)s.todHours, (double)s.day, (double)s.diffuse, (double)s.haze);
    }
    log_core(line);
}

// Once per frame (immediate context, after a command list ran): read the game's weather, derive the state.
static void atmo_update(void)
{
    static DWORD lastTick = 0;
    DWORD now = GetTickCount();
    if (now - lastTick < 50)
    {
        return;   // 20 updates a second are plenty: the weather changes over seconds
    }
    lastTick = now;
    AtmoState s = g_atmo;
    unsigned char* w = ph_struct(kPhWeatherSite, kPhWeatherBlend + 4);
    unsigned char* clk = (unsigned char*)(size_t)g_phClock;   // the clock photo mode reads and writes
    if (!((g_phInstalled >> kPhTod) & 1) || clk == NULL || !ll_readable(clk, kPhClockSeconds + 4))
    {
        clk = NULL;
    }
    s.known = 0;
    if (w != NULL)
    {
        const int* ids = (const int*)(w + kPhWeather);   // Fox: [0] current, [1] next, [2] requested
        float b = *(const float*)(w + kPhWeatherBlend);
        if (atmo_wx_ok(ids[0]) && atmo_wx_ok(ids[1]) && b == b)   // 0..5 (S0: 5 = POURING accepted)
        {
            s.known = 1;
            s.weather[0] = ids[0];   // from: current
            s.weather[1] = ids[2];   // requested (log only)
            s.weather[2] = ids[1];   // to: next
            s.blend = b < 0.0f ? 0.0f : (b > 1.0f ? 1.0f : b);
        }
    }
    if (clk != NULL)
    {
        float sec = *(const float*)(clk + kPhClockSeconds);
        s.todHours = (sec >= 0.0f && sec < 86400.0f) ? sec / 3600.0f : -1.0f;
    }
    float d = 0.0f;
    if (s.known)
    {
        d = atmo_wx_mix(s, &AtmoWx::diffuse);
    }
    d = g_atmoOn ? (d < 0.0f ? 0.0f : (d > 1.0f ? 1.0f : d)) : 0.0f;
    s.diffuse = d;
    s.cone = g_rtSunCone + (g_atmoConeMax - g_rtSunCone) * d;
    s.softMul = 1.0f + (g_atmoSoftMax - 1.0f) * d;
    s.fade = g_atmoFadeMax * d;
    // haze of the air now (as atmo_sky_run) and whether the light pass draws the sun (day) or the moon
    s.haze = 1.0f;
    if (s.known)
    {
        s.haze = atmo_wx_mix(s, &AtmoWx::haze);
    }
    s.day = 1.0f;
    if (s.todHours >= 0.0f)
    {
        // 0 at Fox's night bounds (from there the light pass draws the moon), 1 a quarter hour inside its day. Was 30-minute
        // ramps centred on 06:00 / 18:30: at 18:21 the moon's light got the sun's colour through our air from a sun 4 deg
        // below the horizon, deep red (screenshot 20261019130113)
        float up = (s.todHours - g_atmoSunrise) / 0.25f;
        float down = (g_atmoSunset - s.todHours) / 0.25f;
        up = up < 0.0f ? 0.0f : (up > 1.0f ? 1.0f : up);
        down = down < 0.0f ? 0.0f : (down > 1.0f ? 1.0f : down);
        s.day = up < down ? up : down;
    }
    static DWORD lastStateLog = 0;
    if (s.known && (!g_atmo.known || s.weather[0] != g_atmo.weather[0] || s.weather[1] != g_atmo.weather[1] ||
        s.weather[2] != g_atmo.weather[2]))
    {
        char line[200];
        _snprintf_s(line, sizeof(line), _TRUNCATE,
            "mgsvcs_core: atmosphere: weather %s -> %s (blend %.2f, requested %s), time %.2f h, diffuse %.2f",
            atmo_weather_name(s.weather[0]), atmo_weather_name(s.weather[2]), (double)s.blend, atmo_weather_name(s.weather[1]),
            (double)s.todHours, (double)d);
        log_core(line);
        atmo_log_state(s, "change");
        lastStateLog = now;
    }
    else if (s.known && s.weather[0] != s.weather[2] && s.blend > 0.0f && s.blend < 1.0f && now - lastStateLog >= 2000)
    {
        atmo_log_state(s, "blending");
        lastStateLog = now;
    }
    else if (s.known && now - lastStateLog >= 60000)
    {
        atmo_log_state(s, "minute");
        lastStateLog = now;
    }
    g_atmo = s;
}

// ---------------------------------------------------------------------------------------------------------------------------
// Stage 3: the Hillaire sky model (atmo_sky_cs.hlsl), computed every frame at Fox's ambient upsample, matched to Fox's sky map.
// The voxel band (voxel_nf_cs.hlsl) and the ray resolve (rt_resolve_cs.hlsl) read the matched model sky (t11 = the state)
// instead of Fox's sky map when "Use it for sky light" is on.
static ID3D11ComputeShader* g_atmoCs[5] = {};
static ID3D11Buffer* g_atmoCb = NULL;
static ID3D11Buffer* g_atmoStateBuf = NULL;
static const int kAtmoStateRows = 40;   // [28] the physical sky level (for the haze under our clouds), [29..34] S6: the visible
                                        // sky's clear-weather level through bad weather (atmo_sky_cs pass 4), [35] the
                                        // calibration measured at night (log), [36..39] the clouds' scale ([clouds] light_path:
                                        // cloud_scale_cs.hlsl at the sky draw)
                                        // float4 rows of the state ([24] sky calibration; [25] the sun the model is lit by,
                                        // [26] the visible sky's sun, [27] anchor against both: [lighting] true_sun)
// The visible sky's sun: Fox's sky draw cPSMaterial (b4, 128 bytes; [3] = world direction toward its sun) copied at that draw
// (atmo_sky_sun_capture), read by atmo_sky_cs pass 0 a frame later
static ID3D11Buffer* g_skySunCopy = NULL;
static DWORD g_skySunTick = 0;
static __declspec(thread) ID3D11PixelShader* t_skyFoxPs = NULL;   // Fox's sky shader last seen bound on this thread
static ID3D11UnorderedAccessView* g_atmoStateUav = NULL;
static ID3D11ShaderResourceView* g_atmoStateSrv = NULL;
static ID3D11Texture2D* g_atmoLut[3] = {};                 // transmittance, multiple scattering, sky view
static ID3D11UnorderedAccessView* g_atmoLutUav[3] = {};
static ID3D11ShaderResourceView* g_atmoLutSrv[3] = {};
static ID3D11Buffer* g_atmoStage = NULL;                   // readback of the gain for the menu
static int g_atmoReady = 0;
static int g_atmoFailed = 0;
static ID3D11VertexShader* g_atmoViewVs = NULL;
static ID3D11PixelShader* g_atmoViewPs = NULL;
static ID3D11Buffer* g_atmoViewCb = NULL;
// [clouds] light_path (ADR-0044 amendment 2026-10-23): the clouds' own sky view LUT, pass 3 with ATMO_SV_CLOUD_SUN (lit by the
// visible sky's sun [26] without the land's floor), made after the land's passes while our clouds draw with the switch on. Its
// own resources: a failure here leaves the land's sky and the old cloud path running.
static ID3D11ComputeShader* g_atmoCloudCs = NULL;
static ID3D11Texture2D* g_atmoCloudLut = NULL;
static ID3D11UnorderedAccessView* g_atmoCloudLutUav = NULL;
static ID3D11ShaderResourceView* g_atmoCloudLutSrv = NULL;   // set last: readers on other threads see all or nothing
static DWORD g_atmoCloudLutTick = 0;   // the last frame the clouds' LUT was settled (made, or the land's taken: _Same)
static int g_atmoCloudLutSame = 0;     // 1 = their sun is the land's this frame, so the land's LUT is theirs (not made)
static int g_atmoCloudFailed = 0;

// The clouds' sky view LUT for this frame, or NULL ([clouds] light_path waits)
static ID3D11ShaderResourceView* atmo_cloud_lut(void)
{
    if (g_atmoCloudLutTick == 0 || GetTickCount() - g_atmoCloudLutTick >= 500)
    {
        return NULL;
    }
    return g_atmoCloudLutSame ? g_atmoLutSrv[2] : g_atmoCloudLutSrv;
}

static int atmo_cloud_lut_ensure(ID3D11Device* dev)
{
    if (g_atmoCloudLutSrv != NULL)
    {
        return 1;
    }
    if (g_atmoCloudFailed || dev == NULL)
    {
        return 0;
    }
    D3D_SHADER_MACRO m[3] = { { "ATMO_PASS", "3" }, { "ATMO_SV_CLOUD_SUN", "1" }, { NULL, NULL } };
    g_atmoCloudCs = gi_compile_cs(dev, "atmo_sky_cs.hlsl", m);
    D3D11_TEXTURE2D_DESC td = {};
    td.Width = 192;
    td.Height = 108;
    td.MipLevels = 1;
    td.ArraySize = 1;
    td.Format = DXGI_FORMAT_R16G16B16A16_FLOAT;
    td.SampleDesc.Count = 1;
    td.BindFlags = D3D11_BIND_UNORDERED_ACCESS | D3D11_BIND_SHADER_RESOURCE;
    ID3D11ShaderResourceView* srv = NULL;
    const int ok = g_atmoCloudCs != NULL && SUCCEEDED(dev->CreateTexture2D(&td, NULL, &g_atmoCloudLut)) &&
        SUCCEEDED(dev->CreateUnorderedAccessView(g_atmoCloudLut, NULL, &g_atmoCloudLutUav)) &&
        SUCCEEDED(dev->CreateShaderResourceView(g_atmoCloudLut, NULL, &srv));
    if (!ok)
    {
        gi_release((IUnknown**)&srv);
        gi_release((IUnknown**)&g_atmoCloudLutUav);
        gi_release((IUnknown**)&g_atmoCloudLut);
        gi_release((IUnknown**)&g_atmoCloudCs);
        g_atmoCloudFailed = 1;
        log_core("mgsvcs_core: clouds: their own sky view LUT failed (atmo_sky_cs ATMO_SV_CLOUD_SUN): the old light path stays");
        return 0;
    }
    g_atmoCloudLutSrv = srv;
    log_core("mgsvcs_core: clouds: their own sky view LUT ready (lit by the visible sky's sun, no floor: [clouds] light_path)");
    return 1;
}

static int atmo_ensure(ID3D11Device* dev)
{
    if (g_atmoReady || g_atmoFailed)
    {
        return g_atmoReady;
    }
    int ok = 1;
    for (int p = 0; p < 5 && ok; ++p)
    {
        char def[4];
        sprintf_s(def, sizeof(def), "%d", p);
        D3D_SHADER_MACRO m[2] = { { "ATMO_PASS", def }, { NULL, NULL } };
        g_atmoCs[p] = gi_compile_cs(dev, "atmo_sky_cs.hlsl", m);
        ok = g_atmoCs[p] != NULL;
    }
    const UINT w[3] = { 256, 32, 192 };
    const UINT h[3] = { 64, 32, 108 };
    for (int i = 0; i < 3 && ok; ++i)
    {
        D3D11_TEXTURE2D_DESC td = {};
        td.Width = w[i];
        td.Height = h[i];
        td.MipLevels = 1;
        td.ArraySize = 1;
        td.Format = DXGI_FORMAT_R16G16B16A16_FLOAT;
        td.SampleDesc.Count = 1;
        td.BindFlags = D3D11_BIND_UNORDERED_ACCESS | D3D11_BIND_SHADER_RESOURCE;
        ok = SUCCEEDED(dev->CreateTexture2D(&td, NULL, &g_atmoLut[i])) &&
            SUCCEEDED(dev->CreateUnorderedAccessView(g_atmoLut[i], NULL, &g_atmoLutUav[i])) &&
            SUCCEEDED(dev->CreateShaderResourceView(g_atmoLut[i], NULL, &g_atmoLutSrv[i]));
    }
    if (ok)
    {
        D3D11_BUFFER_DESC bd = {};
        bd.ByteWidth = kAtmoStateRows * 16;
        bd.Usage = D3D11_USAGE_DEFAULT;
        bd.BindFlags = D3D11_BIND_UNORDERED_ACCESS | D3D11_BIND_SHADER_RESOURCE;
        bd.MiscFlags = D3D11_RESOURCE_MISC_BUFFER_STRUCTURED;
        bd.StructureByteStride = 16;
        const float zero[kAtmoStateRows * 4] = {};
        D3D11_SUBRESOURCE_DATA init = { zero, 0, 0 };
        D3D11_BUFFER_DESC sd = {};
        sd.ByteWidth = kAtmoStateRows * 16;   // the whole state (S0: rows 17..21 carry Fox's light and fog; S1: 22..24)
        sd.Usage = D3D11_USAGE_STAGING;
        sd.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        D3D11_BUFFER_DESC cd = {};
        cd.ByteWidth = 96;
        cd.Usage = D3D11_USAGE_DEFAULT;
        cd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
        ok = SUCCEEDED(dev->CreateBuffer(&bd, &init, &g_atmoStateBuf)) &&
            SUCCEEDED(dev->CreateUnorderedAccessView(g_atmoStateBuf, NULL, &g_atmoStateUav)) &&
            SUCCEEDED(dev->CreateShaderResourceView(g_atmoStateBuf, NULL, &g_atmoStateSrv)) &&
            SUCCEEDED(dev->CreateBuffer(&cd, NULL, &g_atmoCb)) && SUCCEEDED(dev->CreateBuffer(&sd, NULL, &g_atmoStage));
    }
    if (!ok)
    {
        g_atmoFailed = 1;
        log_core("mgsvcs_core: atmosphere sky model failed (atmo_sky_cs.hlsl / resources): Fox's sky map stays the sky light");
        return 0;
    }
    g_atmoReady = 1;
    log_core("mgsvcs_core: atmosphere sky model ready (Hillaire 2020 LUTs, matched to Fox's sky map)");
    return 1;
}

// At Fox's ambient upsample (amb_after_draw, deferred context), before the near-field pass; b2 = cPSScene is bound by the
// caller. Returns 1 when the model sky was computed this frame (the consumers may read g_atmoStateSrv).
static int atmo_sky_run(ID3D11DeviceContext* ctx, ID3D11ShaderResourceView* skyMap, ID3D11SamplerState* smp)
{
    if (!g_atmoSkyOn || g_atmoFailed || g_skyObjCopy == NULL || smp == NULL)
    {
        return 0;
    }
    ID3D11Device* dev = NULL;
    ctx->GetDevice(&dev);
    int ok = dev != NULL && atmo_ensure(dev);
    if (dev != NULL)
    {
        dev->Release();
    }
    if (!ok)
    {
        return 0;
    }
    // media from the atmosphere state: haze grows with the weather (blended like the diffuseness); sand absorbs blue
    float haze = 1.0f;
    float sand = 0.0f;
    if (g_atmo.known)
    {
        int a = g_atmo.weather[0];
        int b = g_atmo.weather[2];
        haze = atmo_wx_mix(g_atmo, &AtmoWx::haze);
        sand = (a == 3 ? 1.0f - g_atmo.blend : 0.0f) + (b == 3 ? g_atmo.blend : 0.0f);
    }
    const int sunOk = g_sunLightCopied && g_sunLightCopy != NULL;
    // S1 brightness anchor (pass 4): bit 0 = this frame may update the held value (clear and steady weather inside Fox's day:
    // its IsNight bounds 06:04:33 / 18:14:13, analysis/ghidra_recon.md, with 15 minutes kept off each end, where the light pass
    // may already draw the moon; the shader also wants the sun above 15 deg); bit 1 = the physical sky level uses the held value
    // (hold on, Fox's day); bit 2 = it uses the held calibration to Fox's sky (hold on, day and night). Smoothed over ~10 s
    // of clear frames.
    static DWORD anchorTick = 0;
    const DWORD anchorNow = GetTickCount();
    float anchorDt = anchorTick == 0 ? 0.0f : (float)(anchorNow - anchorTick) * 0.001f;
    anchorDt = anchorDt > 1.0f ? 1.0f : anchorDt;
    anchorTick = anchorNow;
    const int foxDay = g_atmo.todHours >= 6.33f && g_atmo.todHours <= 17.99f;
    const int clearSteady = g_atmo.known && g_atmo.weather[0] == 0 && g_atmo.weather[2] == 0;
    const float anchorMode = (float)((foxDay && clearSteady ? 1 : 0) + (g_atmoAnchorHold && g_atmo.day > 0.0f ? 2 : 0) +
        (g_atmoAnchorHold ? 4 : 0));
    const float anchorRate = 1.0f - expf(-anchorDt / 10.0f);
    const int skySunOk = g_skySunCopy != NULL && g_skySunTick != 0 && GetTickCount() - g_skySunTick < 1000;
    float cb[24] = { haze, 1.1f, 1.0f, 1.0f, 1.0f, 1.0f + 0.5f * sand, 1.0f + 2.0f * sand, 0.8f,
        sunOk ? 1.0f : 0.0f, g_atmoMatchRate, skyMap != NULL ? 1.0f : 0.0f, g_atmoColour,
        g_atmoBalance, g_atmoPhysMul, anchorMode, anchorRate,     // [12] sun-to-sky balance, [13] its correction, [14..15] S1
        g_atmoTrueSun ? 1.0f : 0.0f, skySunOk ? 1.0f : 0.0f,                // [16] true_sun, [17] Fox's sky constants fresh
        (g_atmo.known && g_atmo.weather[0] == g_atmo.weather[2]) ? 1.0f : 0.0f,   // [18] the weather steady (current = next)
        (g_atmo.known && g_atmo.weather[0] == g_atmo.weather[2] && g_atmo.weather[0] == 0) ? 1.0f : 0.0f,     // [19] and clear
        g_atmo.day, sinf(g_atmoSunFloor * 0.01745329f), 0.0f, 0.0f };   // [20] Fox's light is the sun (0..1), [21] the floor
    ctx->UpdateSubresource(g_atmoCb, 0, NULL, cb, 0, 0);
    ID3D11Buffer* oldB4 = NULL;
    ctx->CSGetConstantBuffers(4, 1, &oldB4);
    ID3D11Buffer* oldCb[3] = { NULL, NULL, NULL };   // b0, b3, b10
    ID3D11ShaderResourceView* oldSrv[3] = { NULL, NULL, NULL };
    ID3D11ShaderResourceView* oldT9 = NULL;
    ID3D11UnorderedAccessView* oldUav[2] = { NULL, NULL };
    ID3D11SamplerState* oldSmp = NULL;
    ctx->CSGetConstantBuffers(0, 1, &oldCb[0]);
    ctx->CSGetConstantBuffers(3, 1, &oldCb[1]);
    ctx->CSGetConstantBuffers(10, 1, &oldCb[2]);
    ctx->CSGetShaderResources(0, 3, oldSrv);
    ctx->CSGetShaderResources(9, 1, &oldT9);
    ctx->CSGetUnorderedAccessViews(0, 2, oldUav);
    ctx->CSGetSamplers(0, 1, &oldSmp);
    ID3D11ShaderResourceView* null3[3] = { NULL, NULL, NULL };
    ID3D11UnorderedAccessView* null2[2] = { NULL, NULL };
    ctx->CSSetConstantBuffers(0, 1, &g_atmoCb);
    if (sunOk)
    {
        ctx->CSSetConstantBuffers(3, 1, &g_sunLightCopy);
    }
    ctx->CSSetConstantBuffers(10, 1, &g_skyObjCopy);
    if (skySunOk)
    {
        ctx->CSSetConstantBuffers(4, 1, &g_skySunCopy);
    }
    ctx->CSSetSamplers(0, 1, &smp);
    ctx->CSSetShaderResources(9, 1, &skyMap);
    const UINT groups[5][2] = { { 1, 1 }, { 256 / 8, 64 / 8 }, { 32 / 8, 32 / 8 }, { 192 / 8, (108 + 7) / 8 }, { 1, 1 } };
    for (int p = 0; p < 5; ++p)
    {
        // pass p writes LUT p - 1 (passes 1..3) and reads the ones before it; pass 4 reads the sky view
        ID3D11ShaderResourceView* in3[3] = { p >= 2 ? g_atmoLutSrv[0] : NULL, p >= 3 ? g_atmoLutSrv[1] : NULL,
            p >= 4 ? g_atmoLutSrv[2] : NULL };
        ID3D11UnorderedAccessView* u2[2] = { g_atmoStateUav, (p >= 1 && p <= 3) ? g_atmoLutUav[p - 1] : NULL };
        ctx->CSSetShaderResources(0, 3, in3);
        ctx->CSSetUnorderedAccessViews(0, 2, u2, NULL);
        ctx->CSSetShader(g_atmoCs[p], NULL, 0);
        ctx->Dispatch(groups[p][0], groups[p][1], 1);
        ctx->CSSetUnorderedAccessViews(0, 2, null2, NULL);
        ctx->CSSetShaderResources(0, 3, null3);
    }
    // [clouds] light_path: the clouds' own sky view, lit by their sun ([26], no floor; pass 0 wrote it above), from the land's
    // transmittance and multiple-scattering LUTs. Made only while their sun differs from the land's ([26] under the 4 deg floor
    // at twilight, or true_sun off), as the readback (at most ~1 s old) shows; else the land's LUT is theirs. Offline 0.109 ms
    // per dispatch on the laptop, as the land's own pass (tests/cloud_preview.cpp lightpath, G3)
    if (g_cloudsLightPath && clouds_drawing())
    {
        const float* us = g_atmoFox.useSun;
        const float* ss = g_atmoFox.skySun;
        const int fresh = g_atmoFox.tick != 0 && GetTickCount() - g_atmoFox.tick < 2000;
        const int differ = !fresh || (ss[3] > 0.5f && fabsf(ss[0] - us[0]) + fabsf(ss[1] - us[1]) + fabsf(ss[2] - us[2]) > 1e-4f);
        ID3D11Device* dv = NULL;
        ctx->GetDevice(&dv);
        const int lutOk = differ && atmo_cloud_lut_ensure(dv);
        gi_release((IUnknown**)&dv);
        if (!differ)
        {
            g_atmoCloudLutSame = 1;
            g_atmoCloudLutTick = GetTickCount();
        }
        else if (lutOk)
        {
            ID3D11ShaderResourceView* in3[3] = { g_atmoLutSrv[0], g_atmoLutSrv[1], NULL };
            ID3D11UnorderedAccessView* u2[2] = { g_atmoStateUav, g_atmoCloudLutUav };
            ctx->CSSetShaderResources(0, 3, in3);
            ctx->CSSetUnorderedAccessViews(0, 2, u2, NULL);
            ctx->CSSetShader(g_atmoCloudCs, NULL, 0);
            ctx->Dispatch(groups[3][0], groups[3][1], 1);
            ctx->CSSetUnorderedAccessViews(0, 2, null2, NULL);
            ctx->CSSetShaderResources(0, 3, null3);
            g_atmoCloudLutSame = 0;
            g_atmoCloudLutTick = GetTickCount();
        }
    }
    ctx->CSSetConstantBuffers(0, 1, &oldCb[0]);
    ctx->CSSetConstantBuffers(3, 1, &oldCb[1]);
    ctx->CSSetConstantBuffers(10, 1, &oldCb[2]);
    ctx->CSSetConstantBuffers(4, 1, &oldB4);
    gi_release((IUnknown**)&oldB4);
    ctx->CSSetShaderResources(0, 3, oldSrv);
    ctx->CSSetShaderResources(9, 1, &oldT9);
    ctx->CSSetUnorderedAccessViews(0, 2, oldUav, NULL);
    ctx->CSSetSamplers(0, 1, &oldSmp);
    for (int i = 0; i < 3; ++i)
    {
        gi_release((IUnknown**)&oldCb[i]);
        gi_release((IUnknown**)&oldSrv[i]);
    }
    gi_release((IUnknown**)&oldT9);
    gi_release((IUnknown**)&oldUav[0]);
    gi_release((IUnknown**)&oldUav[1]);
    gi_release((IUnknown**)&oldSmp);
    g_atmoSkyTick = GetTickCount();
    return 1;
}

// The consumers read the model sky only when it ran recently and is wanted.
static int atmo_sky_for_light(void)
{
    return g_atmoSkyOn && g_atmoSkyLight && g_atmoReady && GetTickCount() - g_atmoSkyTick < 500;
}

// S1 brightness anchor log (every 10 s while the model sky runs): the held and live anchor, and the sky's share of the light on
// open ground (M3) with the sky matched to Fox's and with the physical level (real clear days: 15-35 %).
static void atmo_log_anchor(DWORD now)
{
    static DWORD last = 0;
    if (now - last < 10000)
    {
        return;
    }
    last = now;
    const float* a = g_atmoFox.anchor;
    const float* m = g_atmoFox.m3;
    const float* c = g_atmoFox.cal;
    const float* kp = g_atmoFox.kPair;
    char line[720];
    _snprintf_s(line, sizeof(line), _TRUNCATE,
        "mgsvcs_core: anchor (S1): k held %.5g (now %.5g, %s), hold %s | calibration x%.4g (now x%.4g, %s), correction in use "
        "x%.4g | sky share on open ground (M3, real 15-35 %%): Fox-matched sky %.1f %%, physical sky %.1f %% (%.3gx the matched "
        "level)%s | time %.2f h, wx %s(%d) -> %s(%d), sky level %.2f, slider %.2f | sun: light %.1f deg, visible %.1f deg, "
        "model lit by the %s (%.1f deg), day %.2f | k vs light %.5g, k vs visible sun %.5g",
        (double)a[0], (double)a[1], a[3] < 0.5f ? "never measured yet" : (a[2] > 0.5f ? "updating" : "held"),
        g_atmoAnchorHold ? "on" : "off", (double)c[0], (double)c[1], c[3] < 0.5f ? "not measured yet" : "held",
        (double)c[2], 100.0 * m[0], 100.0 * m[1], (double)m[2], m[3] > 0.5f ? "" : " (not valid)", (double)g_atmo.todHours,
        atmo_weather_name(g_atmo.weather[0]), g_atmo.weather[0], atmo_weather_name(g_atmo.weather[2]), g_atmo.weather[2],
        (double)g_atmoBalance, (double)g_atmoPhysMul, asin(kp[2] < -1.0f ? -1.0 : (kp[2] > 1.0f ? 1.0 : (double)kp[2])) * 57.29578,
        kp[3] < -1.5f ? -99.0 : asin(kp[3] > 1.0f ? 1.0 : (double)kp[3]) * 57.29578,
        g_atmoFox.useSun[3] > 1.5f ? "visible sun" : "light",
        asin(g_atmoFox.useSun[1] < -1.0f ? -1.0 : (g_atmoFox.useSun[1] > 1.0f ? 1.0 : (double)g_atmoFox.useSun[1])) * 57.29578,
        (double)g_atmo.day, (double)kp[0], (double)kp[1]);
    log_core(line);
}

// [clouds] light_path: the sun anchor and the sky calibration last measured on each map, in mgsvcs_measured.ini (the game
// folder; the plugin's own file, not deployed or merged, never mgsvcs.ini), so the clouds' scale exists from the first frame
// of a session that starts at night or in bad weather (the GPU's held values replace them once this session measures).
static const char* const kCloudMeasuredFile = "mgsvcs_measured.ini";

static void cloud_measured_load(void)
{
    if (g_cloudSavedLoaded)
    {
        return;
    }
    g_cloudSavedLoaded = 1;
    FILE* f = NULL;
    if (fopen_s(&f, kCloudMeasuredFile, "r") != 0 || f == NULL)
    {
        return;
    }
    char line[160];
    while (fgets(line, sizeof(line), f))
    {
        int r = 0;
        float v = 0.0f;
        if (sscanf_s(line, " anchor_%d = %f", &r, &v) == 2 && r >= 1 && r <= 3 && v > 0.0f && v < 1e9f)
        {
            g_cloudSavedAnchor[r] = v;
        }
        else if (sscanf_s(line, " calib_%d = %f", &r, &v) == 2 && r >= 1 && r <= 3 && v > 0.0f && v < 1e6f)
        {
            g_cloudSavedCal[r] = v;
        }
        else if (sscanf_s(line, " last = %d", &r) == 1 && r >= 1 && r <= 3)
        {
            g_cloudSavedLast = r;
        }
        else
        {
            // the match's ratios (cloud_scale_cs.hlsl): rday_<map> / rnight_<map> = r g b
            float c3[3] = { 0.0f, 0.0f, 0.0f };
            const int isDay = sscanf_s(line, " rday_%d = %f %f %f", &r, &c3[0], &c3[1], &c3[2]) == 4;
            const int isNight = !isDay && sscanf_s(line, " rnight_%d = %f %f %f", &r, &c3[0], &c3[1], &c3[2]) == 4;
            if ((isDay || isNight) && r >= 1 && r <= 3 && c3[0] > 0.0f && c3[1] > 0.0f && c3[2] > 0.0f && c3[0] < 1e9f &&
                c3[1] < 1e9f && c3[2] < 1e9f)
            {
                memcpy(isDay ? g_cloudSavedRDay[r] : g_cloudSavedRNight[r], c3, sizeof(c3));
            }
        }
    }
    fclose(f);
    char msg[240];
    _snprintf_s(msg, sizeof(msg), _TRUNCATE, "mgsvcs_core: clouds: measured values read (%s): anchor %.5g / %.5g / %.5g, "
        "calibration x%.4g / x%.4g / x%.4g (Afghanistan / Africa / Mother Base), last map %d", kCloudMeasuredFile,
        (double)g_cloudSavedAnchor[1], (double)g_cloudSavedAnchor[2], (double)g_cloudSavedAnchor[3], (double)g_cloudSavedCal[1],
        (double)g_cloudSavedCal[2], (double)g_cloudSavedCal[3], g_cloudSavedLast);
    log_core(msg);
}

static void cloud_measured_save(void)
{
    FILE* f = NULL;
    if (fopen_s(&f, kCloudMeasuredFile, "w") != 0 || f == NULL)
    {
        static int warned = 0;
        if (!warned)
        {
            warned = 1;
            log_core("mgsvcs_core: clouds: could not write mgsvcs_measured.ini (the clouds' scale waits for each session's clear day)");
        }
        return;
    }
    fputs("; mgsvcs_measured.ini - written by mgsvcs_core while you play (ADR-0044 amendment 2026-10-23, [clouds] light_path).\n"
        "; The sun's strength (anchor) and the sky calibration it last measured on each map (1 Afghanistan, 2 Africa,\n"
        "; 3 Mother Base), so the clouds have their light level from the first frame of a session. Safe to delete.\n", f);
    for (int r = 1; r <= 3; ++r)
    {
        if (g_cloudSavedAnchor[r] > 0.0f && g_cloudSavedCal[r] > 0.0f)
        {
            fprintf(f, "anchor_%d = %.6g\ncalib_%d = %.6g\n", r, (double)g_cloudSavedAnchor[r], r, (double)g_cloudSavedCal[r]);
        }
        if (g_cloudSavedRDay[r][0] > 0.0f)
        {
            fprintf(f, "rday_%d = %.6g %.6g %.6g\n", r, (double)g_cloudSavedRDay[r][0], (double)g_cloudSavedRDay[r][1],
                (double)g_cloudSavedRDay[r][2]);
        }
        if (g_cloudSavedRNight[r][0] > 0.0f)
        {
            fprintf(f, "rnight_%d = %.6g %.6g %.6g\n", r, (double)g_cloudSavedRNight[r][0], (double)g_cloudSavedRNight[r][1],
                (double)g_cloudSavedRNight[r][2]);
        }
    }
    fprintf(f, "last = %d\n", g_cloudSavedLast);
    fclose(f);
}

// a measured ratio (rgb) into a saved one when it moved by > 0.5 % (luminance); 1 = changed
static int cloud_ratio_keep(float* saved, const float* now)
{
    if (!(now[0] > 0.0f && now[1] > 0.0f && now[2] > 0.0f && now[0] < 1e9f && now[1] < 1e9f && now[2] < 1e9f))
    {
        return 0;
    }
    const float ln = 0.2126f * now[0] + 0.7152f * now[1] + 0.0722f * now[2];
    const float ls = 0.2126f * saved[0] + 0.7152f * saved[1] + 0.0722f * saved[2];
    if (ls > 0.0f && fabsf(ln / ls - 1.0f) < 0.005f)
    {
        return 0;
    }
    memcpy(saved, now, 3 * sizeof(float));
    return 1;
}

// After a readback, while our clouds draw: keep this map's anchor and calibration when this session measured them (the anchor
// updated in that frame, so a clear day; the calibration held), and the match's ratios (cloud_scale_cs.hlsl) when it measured
// them that frame (mode 2 by day, 1 at night); at most once a minute and only what moved by > 0.5 %
static void cloud_measured_update(DWORD now)
{
    static DWORD lastWrite = 0;
    const LONG rg = g_skyRegion;
    if (!clouds_drawing() || rg < 1 || rg > 3 || (lastWrite != 0 && now - lastWrite < 60000))
    {
        return;
    }
    cloud_measured_load();
    const float* a = g_atmoFox.anchor;
    const float* c = g_atmoFox.cal;
    int changed = 0;
    if (a[3] > 0.5f && a[2] > 0.5f && c[3] > 0.5f && a[0] > 0.0f && a[0] < 1e9f && c[0] > 0.0f && c[0] < 1e6f)
    {
        const float da = g_cloudSavedAnchor[rg] > 0.0f ? fabsf(a[0] / g_cloudSavedAnchor[rg] - 1.0f) : 1.0f;
        const float dc = g_cloudSavedCal[rg] > 0.0f ? fabsf(c[0] / g_cloudSavedCal[rg] - 1.0f) : 1.0f;
        if (da >= 0.005f || dc >= 0.005f || g_cloudSavedLast != (int)rg)
        {
            g_cloudSavedAnchor[rg] = a[0];
            g_cloudSavedCal[rg] = c[0];
            changed = 1;
        }
    }
    const float mode = g_atmoFox.scaleNow[3];
    if (mode > 1.5f && g_atmoFox.rDay[3] > 0.5f)
    {
        changed |= cloud_ratio_keep(g_cloudSavedRDay[rg], g_atmoFox.rDay);
    }
    else if (mode > 0.5f && mode < 1.5f && g_atmoFox.rNight[3] > 0.5f)
    {
        changed |= cloud_ratio_keep(g_cloudSavedRNight[rg], g_atmoFox.rNight);
    }
    if (!changed)
    {
        return;
    }
    g_cloudSavedLast = (int)rg;
    lastWrite = now;
    cloud_measured_save();
}

// The saved match ratios for the map the player is on (else the last map saved): rgb, w 1 = valid
static void cloud_measured_ratios(float* rDay4, float* rNight4)
{
    cloud_measured_load();
    const LONG rg = g_skyRegion;
    const int r = (rg >= 1 && rg <= 3 && (g_cloudSavedRDay[rg][0] > 0.0f || g_cloudSavedRNight[rg][0] > 0.0f)) ? (int)rg :
        g_cloudSavedLast;
    const int ok = r >= 1 && r <= 3;
    for (int k = 0; k < 3; ++k)
    {
        rDay4[k] = ok ? g_cloudSavedRDay[r][k] : 0.0f;
        rNight4[k] = ok ? g_cloudSavedRNight[r][k] : 0.0f;
    }
    rDay4[3] = rDay4[0] > 0.0f ? 1.0f : 0.0f;
    rNight4[3] = rNight4[0] > 0.0f ? 1.0f : 0.0f;
}

// The saved anchor and calibration for the map the player is on (else the last map saved); 0 = none
static void cloud_measured_for_map(float* anchor, float* cal)
{
    cloud_measured_load();
    const LONG rg = g_skyRegion;
    const int r = (rg >= 1 && rg <= 3 && g_cloudSavedAnchor[rg] > 0.0f && g_cloudSavedCal[rg] > 0.0f) ? (int)rg : g_cloudSavedLast;
    *anchor = (r >= 1 && r <= 3) ? g_cloudSavedAnchor[r] : 0.0f;
    *cal = (r >= 1 && r <= 3) ? g_cloudSavedCal[r] : 0.0f;
}

// Immediate context (with atmo_update): read back the gain for the menu every half second (copy now, map next time).
static void atmo_readback(ID3D11DeviceContext* ctx)
{
    static DWORD last = 0;
    static int copied = 0;
    if (!g_atmoReady || ctx == NULL || ctx->GetType() != D3D11_DEVICE_CONTEXT_IMMEDIATE)
    {
        return;
    }
    DWORD now = GetTickCount();
    if (now - last < 500)
    {
        return;
    }
    last = now;
    if (copied)
    {
        D3D11_MAPPED_SUBRESOURCE m = {};
        if (SUCCEEDED(ctx->Map(g_atmoStage, 0, D3D11_MAP_READ, D3D11_MAP_FLAG_DO_NOT_WAIT, &m)) && m.pData != NULL)
        {
            const float* f = (const float*)m.pData;
            memcpy(g_atmoGain, f + 4 * 4, sizeof(g_atmoGain));
            // world state S0 (log only): Fox's light direction [0], raw light colour + exposure [17], fog rows [18..21]
            memcpy(g_atmoFox.lightDir, f + 0 * 4, sizeof(g_atmoFox.lightDir));
            memcpy(g_atmoFox.lightRaw, f + 17 * 4, sizeof(g_atmoFox.lightRaw));
            memcpy(g_atmoFox.fog, f + 18 * 4, sizeof(g_atmoFox.fog));
            memcpy(g_atmoFox.anchor, f + 22 * 4, sizeof(g_atmoFox.anchor));   // S1
            memcpy(g_atmoFox.m3, f + 23 * 4, sizeof(g_atmoFox.m3));
            memcpy(g_atmoFox.cal, f + 24 * 4, sizeof(g_atmoFox.cal));
            memcpy(g_atmoFox.useSun, f + 25 * 4, sizeof(g_atmoFox.useSun));   // [lighting] true_sun
            memcpy(g_atmoFox.skySun, f + 26 * 4, sizeof(g_atmoFox.skySun));
            memcpy(g_atmoFox.kPair, f + 27 * 4, sizeof(g_atmoFox.kPair));
            memcpy(g_atmoFox.nightCal, f + 35 * 4, sizeof(g_atmoFox.nightCal));   // [clouds] light_path (log)
            memcpy(g_atmoFox.rDay, f + 36 * 4, sizeof(g_atmoFox.rDay));
            memcpy(g_atmoFox.rNight, f + 37 * 4, sizeof(g_atmoFox.rNight));
            memcpy(g_atmoFox.scaleNow, f + 38 * 4, sizeof(g_atmoFox.scaleNow));
            memcpy(g_atmoFox.scaleLog, f + 39 * 4, sizeof(g_atmoFox.scaleLog));
            g_atmoFox.tick = now;
            ctx->Unmap(g_atmoStage, 0);
            atmo_log_anchor(now);
            cloud_measured_update(now);
        }
    }
    D3D11_BOX box = { 0, 0, 0, kAtmoStateRows * 16, 1, 1 };
    ctx->CopySubresourceRegion(g_atmoStage, 0, 0, 0, 0, g_atmoStateBuf, 0, &box);
    copied = 1;
}

// Right after Fox's final blit: the comparison discs (model sky | Fox's sky map).
static void atmo_after_blit(ID3D11DeviceContext* ctx)
{
    if (!g_atmoSkyView || !g_atmoReady || g_skyMapSrv == NULL || g_skyObjCopy == NULL || g_aoSmp == NULL)
    {
        return;
    }
    ID3D11RenderTargetView* rtv = NULL;
    ctx->OMGetRenderTargets(1, &rtv, NULL);
    if (rtv == NULL)
    {
        return;
    }
    ID3D11Resource* res = NULL;
    rtv->GetResource(&res);
    rtv->Release();
    D3D11_TEXTURE2D_DESC td = {};
    ID3D11Texture2D* tex = NULL;
    if (res != NULL && SUCCEEDED(res->QueryInterface(__uuidof(ID3D11Texture2D), (void**)&tex)) && tex != NULL)
    {
        tex->GetDesc(&td);
        tex->Release();
    }
    gi_release((IUnknown**)&res);
    if (td.Width == 0)
    {
        return;
    }
    if (g_atmoViewPs == NULL)
    {
        ID3D11Device* dev = NULL;
        ctx->GetDevice(&dev);
        if (dev != NULL)
        {
            ID3DBlob* vb = NULL;
            ID3DBlob* pb = NULL;
            D3D_SHADER_MACRO mv[2] = { { "ATMO_VS", "1" }, { NULL, NULL } };
            if (cs_compile(dev, "atmo_view.hlsl", "vs_5_0", mv, &vb) && cs_compile(dev, "atmo_view.hlsl", "ps_5_0", NULL, &pb))
            {
                dev->CreateVertexShader(vb->GetBufferPointer(), vb->GetBufferSize(), NULL, &g_atmoViewVs);
                g_origCreatePs(dev, pb->GetBufferPointer(), pb->GetBufferSize(), NULL, &g_atmoViewPs);
                D3D11_BUFFER_DESC cd = {};
                cd.ByteWidth = 16;
                cd.Usage = D3D11_USAGE_DEFAULT;
                cd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
                dev->CreateBuffer(&cd, NULL, &g_atmoViewCb);
            }
            gi_release((IUnknown**)&vb);
            gi_release((IUnknown**)&pb);
            dev->Release();
        }
        if (g_atmoViewPs == NULL || g_atmoViewVs == NULL || g_atmoViewCb == NULL)
        {
            g_atmoSkyView = 0;
            log_core("mgsvcs_core: atmosphere comparison view failed (atmo_view.hlsl)");
            return;
        }
    }
    float v[4] = { (float)td.Width, (float)td.Height, (float)td.Height * 0.16f, 0.0f };
    ctx->UpdateSubresource(g_atmoViewCb, 0, NULL, v, 0, 0);
    ID3D11VertexShader* oldVs = NULL;
    ID3D11PixelShader* oldPs = NULL;
    ID3D11InputLayout* oldIl = NULL;
    D3D11_PRIMITIVE_TOPOLOGY oldTopo = D3D11_PRIMITIVE_TOPOLOGY_UNDEFINED;
    ID3D11Buffer* oldCb[2] = { NULL, NULL };   // b0, b10
    ID3D11ShaderResourceView* oldSrv[2] = { NULL, NULL };
    ID3D11ShaderResourceView* oldT9 = NULL;
    ID3D11SamplerState* oldSmp = NULL;
    ID3D11BlendState* oldBs = NULL;
    FLOAT oldBf[4];
    UINT oldMask = 0;
    ID3D11DepthStencilState* oldDss = NULL;
    UINT oldRef = 0;
    ID3D11RasterizerState* oldRs = NULL;
    D3D11_VIEWPORT oldVp[D3D11_VIEWPORT_AND_SCISSORRECT_OBJECT_COUNT_PER_PIPELINE];
    UINT nvp = D3D11_VIEWPORT_AND_SCISSORRECT_OBJECT_COUNT_PER_PIPELINE;
    ctx->VSGetShader(&oldVs, NULL, NULL);
    ctx->PSGetShader(&oldPs, NULL, NULL);
    ctx->IAGetInputLayout(&oldIl);
    ctx->IAGetPrimitiveTopology(&oldTopo);
    ctx->PSGetConstantBuffers(0, 1, &oldCb[0]);
    ctx->PSGetConstantBuffers(10, 1, &oldCb[1]);
    ctx->PSGetShaderResources(0, 2, oldSrv);
    ctx->PSGetShaderResources(9, 1, &oldT9);
    ctx->PSGetSamplers(0, 1, &oldSmp);
    ctx->OMGetBlendState(&oldBs, oldBf, &oldMask);
    ctx->OMGetDepthStencilState(&oldDss, &oldRef);
    ctx->RSGetState(&oldRs);
    ctx->RSGetViewports(&nvp, oldVp);
    D3D11_VIEWPORT vp = {};
    vp.Width = (float)td.Width;
    vp.Height = (float)td.Height;
    vp.MaxDepth = 1.0f;
    ID3D11ShaderResourceView* in2[2] = { g_atmoLutSrv[2], g_atmoStateSrv };
    ctx->VSSetShader(g_atmoViewVs, NULL, 0);
    g_origPSSet(ctx, g_atmoViewPs, NULL, 0);
    ctx->IASetInputLayout(NULL);
    ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    ctx->PSSetConstantBuffers(0, 1, &g_atmoViewCb);
    ctx->PSSetConstantBuffers(10, 1, &g_skyObjCopy);
    ctx->PSSetShaderResources(0, 2, in2);
    ctx->PSSetShaderResources(9, 1, &g_skyMapSrv);
    ctx->PSSetSamplers(0, 1, &g_aoSmp);
    ctx->OMSetBlendState(NULL, NULL, 0xffffffff);
    ctx->OMSetDepthStencilState(NULL, 0);
    ctx->RSSetState(NULL);
    ctx->RSSetViewports(1, &vp);
    DrawFn rawDraw = reinterpret_cast<DrawFn>(find_vtable_orig(g_drawOrig, ctx));
    if (rawDraw != NULL)
    {
        rawDraw(ctx, 3, 0);
    }
    else
    {
        ctx->Draw(3, 0);
    }
    ctx->VSSetShader(oldVs, NULL, 0);
    g_origPSSet(ctx, oldPs, NULL, 0);
    ctx->IASetInputLayout(oldIl);
    ctx->IASetPrimitiveTopology(oldTopo);
    ctx->PSSetConstantBuffers(0, 1, &oldCb[0]);
    ctx->PSSetConstantBuffers(10, 1, &oldCb[1]);
    ctx->PSSetShaderResources(0, 2, oldSrv);
    ctx->PSSetShaderResources(9, 1, &oldT9);
    ctx->PSSetSamplers(0, 1, &oldSmp);
    ctx->OMSetBlendState(oldBs, oldBf, oldMask);
    ctx->OMSetDepthStencilState(oldDss, oldRef);
    ctx->RSSetState(oldRs);
    ctx->RSSetViewports(nvp, oldVp);
    gi_release((IUnknown**)&oldVs);
    gi_release((IUnknown**)&oldPs);
    gi_release((IUnknown**)&oldIl);
    gi_release((IUnknown**)&oldCb[0]);
    gi_release((IUnknown**)&oldCb[1]);
    gi_release((IUnknown**)&oldSrv[0]);
    gi_release((IUnknown**)&oldSrv[1]);
    gi_release((IUnknown**)&oldT9);
    gi_release((IUnknown**)&oldSmp);
    gi_release((IUnknown**)&oldBs);
    gi_release((IUnknown**)&oldDss);
    gi_release((IUnknown**)&oldRs);
}

// ---------------------------------------------------------------------------------------------------------------------------
// Stage 3 "C": the visible sky. Fox draws it with Sky_Draw_TppBaked_ps; every shader Fox creates that reads a texture named
// inInscattering is captured (Fox may create the sky shader more than once), and our copy (sky_dome_ps.hlsl, Fox's line for line
// with its scattered light blended toward the model sky) is bound in its place AT BIND TIME (HookPSSetShader -> skydome_bind), so
// whatever draw call Fox uses goes through ours. The model's sky-view LUT goes to t4, the settings to b13; Fox's own t4 / b13 are
// put back when Fox binds its next pixel shader on that context.
static std::unordered_map<void*, ID3D11PixelShader*>* g_skyDomeMap = NULL;   // Fox's sky PS -> our copy
static SRWLOCK g_skyDomeLock = SRWLOCK_INIT;
static ID3D11PixelShader* g_skyDomeOurPs = NULL;   // the last compiled copy (menu status)
static ID3D11Buffer* g_skyDomeCb = NULL;
static volatile LONG g_skyDomeSeen = 0;
static __declspec(thread) int t_skyPending = 0;
static __declspec(thread) ID3D11DeviceContext* t_skyCtx = NULL;
static __declspec(thread) ID3D11ShaderResourceView* t_skyOldT4 = NULL;
static __declspec(thread) ID3D11Buffer* t_skyOldB13 = NULL;
static __declspec(thread) ID3D11ShaderResourceView* t_skyOldT6 = NULL;   // S7: the sky's haze
// S7 (one air): the haze along every ray to the end of the air (u1 of the fog pass, atmo_fog_run), read by the sky dome (t6)
static ID3D11Texture2D* g_skyHazeTex = NULL;
static ID3D11UnorderedAccessView* g_skyHazeUav = NULL;
static ID3D11ShaderResourceView* g_skyHazeSrv = NULL;

static int atmo_s7_haze_live(void)
{
    return g_s7Haze && g_skyHazeSrv != NULL && g_s7HazeTick != 0 && GetTickCount() - g_s7HazeTick < 500;
}

// CreatePixelShader hook: is this one of Fox's sky shaders? (they alone read a texture named inInscattering)
static void skydome_classify(ID3D11Device* device, const void* bytes, SIZE_T size, void* ps)
{
    if (device == NULL || bytes == NULL || size == 0 || ps == NULL)
    {
        return;
    }
    ID3D11ShaderReflection* refl = NULL;
    if (FAILED(D3DReflect(bytes, size, __uuidof(ID3D11ShaderReflection), (void**)&refl)) || refl == NULL)
    {
        return;
    }
    D3D11_SHADER_INPUT_BIND_DESC bd = {};
    if (FAILED(refl->GetResourceBindingDescByName("inInscattering", &bd)))
    {
        refl->Release();
        return;
    }
    // the input semantics of registers 1..3 (our copy must link to Fox's vertex shader)
    char sem[3][64] = { "TEXCOORD0", "TEXCOORD1", "TEXCOORD2" };
    D3D11_SHADER_DESC sdsc = {};
    refl->GetDesc(&sdsc);
    for (UINT i = 0; i < sdsc.InputParameters; ++i)
    {
        D3D11_SIGNATURE_PARAMETER_DESC pd = {};
        if (SUCCEEDED(refl->GetInputParameterDesc(i, &pd)) && pd.Register >= 1 && pd.Register <= 3 && pd.SemanticName != NULL)
        {
            sprintf_s(sem[pd.Register - 1], sizeof(sem[0]), "%s%u", pd.SemanticName, pd.SemanticIndex);
        }
    }
    refl->Release();
    D3D_SHADER_MACRO m[4] = { { "SKY_S1", sem[0] }, { "SKY_S2", sem[1] }, { "SKY_S3", sem[2] }, { NULL, NULL } };
    ID3DBlob* blob = NULL;
    ID3D11PixelShader* ours = NULL;
    g_inCreateMagenta = 1;
    if (!cs_compile(device, "sky_dome_ps.hlsl", "ps_5_0", m, &blob) ||
        FAILED(g_origCreatePs(device, blob->GetBufferPointer(), blob->GetBufferSize(), NULL, &ours)))
    {
        ours = NULL;
    }
    g_inCreateMagenta = 0;
    gi_release((IUnknown**)&blob);
    if (g_skyDomeCb == NULL)
    {
        D3D11_BUFFER_DESC cd = {};
        cd.ByteWidth = 112;   // g_skyP .. g_skyP7 (sky_dome_ps.hlsl)
        cd.Usage = D3D11_USAGE_DEFAULT;
        cd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
        ID3D11Buffer* nb = NULL;
        if (SUCCEEDED(device->CreateBuffer(&cd, NULL, &nb)) &&
            InterlockedCompareExchangePointer((PVOID*)&g_skyDomeCb, nb, NULL) != NULL)
        {
            nb->Release();
        }
    }
    size_t count = 0;
    AcquireSRWLockExclusive(&g_skyDomeLock);
    if (g_skyDomeMap == NULL)
    {
        g_skyDomeMap = new std::unordered_map<void*, ID3D11PixelShader*>();
    }
    if (ours != NULL)
    {
        ((ID3D11PixelShader*)ps)->AddRef();
        (*g_skyDomeMap)[ps] = ours;
        g_skyDomeOurPs = ours;
    }
    count = g_skyDomeMap->size();
    ReleaseSRWLockExclusive(&g_skyDomeLock);
    char line[240];
    sprintf_s(line, sizeof(line), "mgsvcs_core: sky dome: Fox's sky shader #%u captured (inputs %s %s %s), our copy %s",
        (unsigned)count, sem[0], sem[1], sem[2], ours != NULL ? "compiled" : "FAILED (Fox's sky stays)");
    log_core(line);
}

// S7 (Lighting v1, one air, one curve): the sky dome's g_skyP3..5 (v[8..19]): the land's haze (t6) in place of the game's fog
// column, and the land's eye adaptation and tone curve (the combine's settings, as combine_tone_params sends them)
static void skydome_s7(float* v)
{
    const int gt = g_toneLive == 1 && g_toneCurve == 1;
    v[8] = atmo_s7_haze_live() ? 1.0f : 0.0f;
    v[9] = g_s7Curve ? 1.0f : 0.0f;
    v[10] = g_expK;
    v[11] = g_toneHue;
    v[12] = g_gtMax;
    v[13] = g_gtContrast;
    v[14] = g_gtLinStart;
    v[15] = g_gtLinLength;
    v[16] = g_gtBlack;
    v[17] = g_gtPedestal;
    v[18] = gt ? 1.0f : 0.0f;
    v[19] = (v[8] > 0.5f && g_atmoFogFox && g_atmoFogFoxTick != 0 && GetTickCount() - g_atmoFogFoxTick < 500) ? 1.0f : 0.0f;
}

// The sky dome's g_skyP6 (v[20..23]): x our clouds at the game's sky level (the clouds' draw binds t9 / t10 for it), y the
// game's own sky at night ([lighting] sky_night_game), z the largest lift, w Fox's day factor; g_skyP7 (v[24..27]): x the
// haze's optical depth up to our clouds ([lighting] cloud_horizon_haze x the weather's haze), y 1 = t9 bound (Fox's table)
static void skydome_p6(float* v, int cloudLevel, int foxTable)
{
    v[20] = cloudLevel ? 1.0f : 0.0f;
    v[21] = g_skyNightGame ? 1.0f : 0.0f;
    v[22] = g_cloudGameLiftMax;
    v[23] = g_atmo.day < 0.0f ? 0.0f : (g_atmo.day > 1.0f ? 1.0f : g_atmo.day);
    const float wxHaze = g_atmo.known && g_atmo.haze > 0.0f ? g_atmo.haze : 1.0f;
    v[24] = foxTable && g_cloudHorizonHaze > 0.0f ? g_cloudHorizonHaze * wxHaze : 0.0f;
    v[25] = foxTable ? 1.0f : 0.0f;
    v[26] = 0.0f;
    v[27] = 0.0f;
}

// HookPSSetShader, before the bind: put back Fox's t4 / b13 after our sky draw; if Fox binds one of its sky shaders (and the
// model sky runs), return our copy to bind instead and set its inputs. NULL = bind Fox's shader as asked.
static ID3D11PixelShader* skydome_bind(ID3D11DeviceContext* ctx, ID3D11PixelShader* shader)
{
    if (t_skyPending && t_skyCtx == ctx)
    {
        ctx->PSSetShaderResources(4, 1, &t_skyOldT4);
        ctx->PSSetConstantBuffers(13, 1, &t_skyOldB13);
        ctx->PSSetShaderResources(6, 1, &t_skyOldT6);
        gi_release((IUnknown**)&t_skyOldT4);
        gi_release((IUnknown**)&t_skyOldB13);
        gi_release((IUnknown**)&t_skyOldT6);
        t_skyPending = 0;
        t_skyCtx = NULL;
    }
    if (g_skyDomeMap == NULL || shader == NULL)
    {
        return NULL;
    }
    ID3D11PixelShader* ours = NULL;
    AcquireSRWLockShared(&g_skyDomeLock);
    std::unordered_map<void*, ID3D11PixelShader*>::const_iterator it = g_skyDomeMap->find(shader);
    if (it != g_skyDomeMap->end())
    {
        ours = it->second;
    }
    ReleaseSRWLockShared(&g_skyDomeLock);
    if (ours == NULL)
    {
        return NULL;
    }
    t_skyFoxPs = shader;   // its draw copies Fox's sky constants (atmo_sky_sun_capture), whatever the sky copy does
    if (InterlockedExchange(&g_skyDomeSeen, 1) == 0)
    {
        log_core("mgsvcs_core: sky dome: Fox binds its sky shader (bind-time swap ready)");
    }
    if (g_skyDomeCb == NULL || (g_atmoDome <= 0.0f && !clouds_wanted()) || !g_atmoSkyOn || !g_atmoReady ||
        GetTickCount() - g_atmoSkyTick > 500)
    {
        return NULL;
    }
    // w: how overcast the weather is (ADR-0044 A3); it carries the cloud brightness instead while our clouds draw (z = 1, set at
    // the draw by mgsvcs_clouds.h), and the overcast hand-back is off then
    float ov = 0.0f;
    if (g_atmoSkyOvercast && g_atmo.known)
    {
        ov = atmo_wx_mix(g_atmo, &AtmoWx::overcast);
    }
    float v[28] = { g_atmoDome, g_atmoColour, 0.0f, ov, 0.0f, 0.0f, 0.0f, 0.0f };
    skydome_s7(v);
    skydome_p6(v, 0, 0);
    ctx->UpdateSubresource(g_skyDomeCb, 0, NULL, v, 0, 0);
    ctx->PSGetShaderResources(4, 1, &t_skyOldT4);
    ctx->PSGetConstantBuffers(13, 1, &t_skyOldB13);
    ctx->PSGetShaderResources(6, 1, &t_skyOldT6);
    ctx->PSSetShaderResources(4, 1, &g_atmoLutSrv[2]);
    ctx->PSSetConstantBuffers(13, 1, &g_skyDomeCb);
    ID3D11ShaderResourceView* haze = v[8] > 0.5f ? g_skyHazeSrv : NULL;
    ctx->PSSetShaderResources(6, 1, &haze);
    t_skyPending = 1;
    t_skyCtx = ctx;
    g_atmoDomeTick = GetTickCount();
    g_backdropDomeSeq = g_backdropCombineSeq;   // the far backdrop: our sky copy drew after this frame's combine
    return ours;
}

// At every draw (mgsvcs_clouds.h clouds_draw, first thing): when the shader Fox drew with is its sky shader, copy its
// cPSMaterial (b4: [3] = world direction toward the visible sun) for atmo_sky_cs pass 0 ([lighting] true_sun; the log compares
// both suns either way). As g_skyObjCopy: a default-usage constant buffer, filled on the context that draws.
static void atmo_sky_sun_capture(ID3D11DeviceContext* ctx)
{
    if (t_skyFoxPs == NULL || t_lastPs != t_skyFoxPs || t_lastPsCtx != ctx || ctx == NULL)
    {
        return;
    }
    ID3D11Buffer* mat = NULL;
    ctx->PSGetConstantBuffers(4, 1, &mat);
    if (mat == NULL)
    {
        return;
    }
    D3D11_BUFFER_DESC md = {};
    mat->GetDesc(&md);
    if (md.ByteWidth >= 128)
    {
        if (g_skySunCopy == NULL)
        {
            ID3D11Device* dev = NULL;
            ctx->GetDevice(&dev);
            if (dev != NULL)
            {
                D3D11_BUFFER_DESC bd = {};
                bd.ByteWidth = 128;
                bd.Usage = D3D11_USAGE_DEFAULT;
                bd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
                dev->CreateBuffer(&bd, NULL, &g_skySunCopy);
                dev->Release();
            }
        }
        if (g_skySunCopy != NULL)
        {
            D3D11_BOX box = { 0, 0, 0, 128, 1, 1 };
            ctx->CopySubresourceRegion(g_skySunCopy, 0, 0, 0, 0, mat, 0, &box);
            g_skySunTick = GetTickCount();
        }
    }
    mat->Release();
}

// ---------------------------------------------------------------------------------------------------------------------------
// Stage 4: volumetric fog and distance haze (atmo_fog_cs.hlsl) at the lighting combine, in place of the light shafts: the
// combine applies hdr x a + rgb from t22 (cMgsvcsParams g_vxP0.z = 1) and keeps g_vxP0.w of Fox's own fog.
static ID3D11ComputeShader* g_atmoFogCs = NULL;
static ID3D11Buffer* g_atmoFogCb = NULL;
static ID3D11Texture2D* g_atmoFogTex = NULL;
static ID3D11UnorderedAccessView* g_atmoFogUav = NULL;
static ID3D11ShaderResourceView* g_atmoFogSrv = NULL;
static UINT g_atmoFogW = 0;
static UINT g_atmoFogH = 0;
static int g_atmoFogFailed = 0;

static int atmo_fog_wanted(void)
{
    return g_atmoFogOn && !g_atmoFogFailed && g_atmoReady && GetTickCount() - g_atmoSkyTick < 500 && g_sunLightCopied &&
        g_sunLightCopy != NULL && g_sunShadowSrv != NULL && g_sunShadowSmp != NULL && g_giCb != NULL && g_giW > 0 && g_giH > 0;
}

// The game's fog volume (its combine's t12) as our fog's thickness ([lighting] fog_game_thickness): its 512 x 256 atlas
static int atmo_fog_fox_ok(ID3D11ShaderResourceView* foxFog)
{
    static ID3D11ShaderResourceView* last = NULL;
    static int lastOk = 0;
    if (!g_atmoFogFox || foxFog == NULL)
    {
        return 0;
    }
    if (foxFog != last)
    {
        lastOk = 0;
        ID3D11Resource* r = NULL;
        foxFog->GetResource(&r);
        ID3D11Texture2D* t = NULL;
        if (r != NULL && SUCCEEDED(r->QueryInterface(__uuidof(ID3D11Texture2D), (void**)&t)) && t != NULL)
        {
            D3D11_TEXTURE2D_DESC d = {};
            t->GetDesc(&d);
            lastOk = d.Width == 512 && d.Height == 256;
            t->Release();
        }
        gi_release((IUnknown**)&r);
        last = foxFog;
        static int logged = 0;
        if (!logged)
        {
            logged = 1;
            log_core(lastOk ? "mgsvcs_core: atmosphere fog: thickness from the game's own fog volume (512 x 256), our lighting"
                            : "mgsvcs_core: atmosphere fog: the game's fog volume not as expected; our own haze thickness stays");
        }
    }
    return lastOk;
}

static int atmo_fog_run(ID3D11DeviceContext* ctx, ID3D11ShaderResourceView* depth, ID3D11ShaderResourceView* foxFog,
    ID3D11Buffer* sceneCb, ID3D11SamplerState* linSmp)
{
    if (!atmo_fog_wanted() || depth == NULL || sceneCb == NULL || linSmp == NULL)
    {
        return 0;
    }
    ID3D11Device* dev = NULL;
    ctx->GetDevice(&dev);
    if (dev == NULL)
    {
        return 0;
    }
    if (g_atmoFogCs == NULL)
    {
        g_atmoFogCs = gi_compile_cs(dev, "atmo_fog_cs.hlsl", NULL);
        D3D11_BUFFER_DESC cd = {};
        cd.ByteWidth = 112;   // g_f0..g_f6
        cd.Usage = D3D11_USAGE_DEFAULT;
        cd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
        if (g_atmoFogCs == NULL || FAILED(dev->CreateBuffer(&cd, NULL, &g_atmoFogCb)))
        {
            g_atmoFogFailed = 1;
            log_core("mgsvcs_core: atmosphere fog failed (atmo_fog_cs.hlsl): the light shafts stay");
            dev->Release();
            return 0;
        }
        log_core("mgsvcs_core: atmosphere fog ready (volumetric fog + distance haze from the atmosphere state)");
    }
    if (g_atmoFogTex == NULL || g_atmoFogW != g_giW || g_atmoFogH != g_giH)
    {
        gi_release((IUnknown**)&g_atmoFogSrv);
        gi_release((IUnknown**)&g_atmoFogUav);
        gi_release((IUnknown**)&g_atmoFogTex);
        gi_release((IUnknown**)&g_skyHazeSrv);
        gi_release((IUnknown**)&g_skyHazeUav);
        gi_release((IUnknown**)&g_skyHazeTex);
        D3D11_TEXTURE2D_DESC td = {};
        td.Width = g_giW;
        td.Height = g_giH;
        td.MipLevels = 1;
        td.ArraySize = 1;
        td.Format = DXGI_FORMAT_R16G16B16A16_FLOAT;
        td.SampleDesc.Count = 1;
        td.BindFlags = D3D11_BIND_UNORDERED_ACCESS | D3D11_BIND_SHADER_RESOURCE;
        if (FAILED(dev->CreateTexture2D(&td, NULL, &g_atmoFogTex)) ||
            FAILED(dev->CreateUnorderedAccessView(g_atmoFogTex, NULL, &g_atmoFogUav)) ||
            FAILED(dev->CreateShaderResourceView(g_atmoFogTex, NULL, &g_atmoFogSrv)))
        {
            gi_release((IUnknown**)&g_atmoFogSrv);
            gi_release((IUnknown**)&g_atmoFogUav);
            gi_release((IUnknown**)&g_atmoFogTex);
            dev->Release();
            return 0;
        }
        g_atmoFogW = g_giW;
        g_atmoFogH = g_giH;
        // S7: same size and format (without it the sky keeps the game's fog column)
        if (FAILED(dev->CreateTexture2D(&td, NULL, &g_skyHazeTex)) ||
            FAILED(dev->CreateUnorderedAccessView(g_skyHazeTex, NULL, &g_skyHazeUav)) ||
            FAILED(dev->CreateShaderResourceView(g_skyHazeTex, NULL, &g_skyHazeSrv)))
        {
            gi_release((IUnknown**)&g_skyHazeSrv);
            gi_release((IUnknown**)&g_skyHazeUav);
            gi_release((IUnknown**)&g_skyHazeTex);
        }
    }
    dev->Release();
    // the weather's air (blended like the diffuseness)
    float ground = 0.0f;
    float height = 50.0f;
    float sand = 0.0f;
    if (g_atmo.known)
    {
        int a = g_atmo.weather[0];
        int b = g_atmo.weather[2];
        float t = g_atmo.blend;
        ground = atmo_wx_mix(g_atmo, &AtmoWx::fogGround) * 1e-3f;
        height = atmo_wx_mix(g_atmo, &AtmoWx::fogHeight);
        sand = (a == 3 ? 1.0f - t : 0.0f) + (b == 3 ? t : 0.0f);
    }
    const int cloudMap = cloud_shadow_valid();   // the clouds' shadows in the fog (t2, g_f4 / g_f5)
    const int s7 = g_s7Haze && g_skyHazeUav != NULL;   // S7: the haze to the end of the air into u1 for the sky dome
    const int foxThick = atmo_fog_fox_ok(foxFog);     // the thickness from the game's fog volume (t7)
    float cb[28] = { g_atmoFogHaze * 1e-5f, g_atmo.haze, ground, height,
        0.95f, 0.95f - 0.15f * sand, 0.95f - 0.4f * sand, g_atmoFogG,
        g_atmoFogDist, (float)g_atmoFogSteps, g_atmoFogLamps, g_atmoFogSky,
        g_atmoSun * g_atmo.day, g_atmo.haze, g_atmoFogStrength * (1.0f - atmo_fog_overcast()), g_atmoFogEye,   // hand-back
        g_cloudShadowMap[0], g_cloudShadowMap[1], g_cloudShadowMap[2] > 0.0f ? 1.0f / g_cloudShadowMap[2] : 0.0f,
        g_cloudShadowMap[3], cloudMap ? 1.0f : 0.0f, cloudMap ? g_cloudCoverShown : 0.0f, cloudMap ? g_cloudWetShown : 0.0f,
        clouds_own_haze() ? (g_cloudShadeLevel ? 2.0f : 1.0f) : 0.0f, s7 ? 1.0f : 0.0f, foxThick ? 1.0f : 0.0f, (foxThick && g_atmoFogFoxLight) ? 1.0f : 0.0f,   // own haze 2 = at the game's level
        0.0f };
    ctx->UpdateSubresource(g_atmoFogCb, 0, NULL, cb, 0, 0);
    ID3D11ComputeShader* oldCs = NULL;
    ID3D11ClassInstance* oldInst[16];
    UINT oldInstN = 16;
    ID3D11Buffer* oldCb[4] = { NULL, NULL, NULL, NULL };   // b2, b9, b11, b13
    ID3D11ShaderResourceView* oldSrv[6] = {};
    ID3D11SamplerState* oldSmp[2] = { NULL, NULL };
    ID3D11UnorderedAccessView* oldUav = NULL;
    ID3D11UnorderedAccessView* oldU1 = NULL;
    ctx->CSGetUnorderedAccessViews(1, 1, &oldU1);
    ID3D11ShaderResourceView* oldT7 = NULL;   // the game's fog volume
    ctx->CSGetShaderResources(7, 1, &oldT7);
    ID3D11ShaderResourceView* fox7 = foxThick ? foxFog : NULL;
    ctx->CSSetShaderResources(7, 1, &fox7);
    ctx->CSGetShader(&oldCs, oldInst, &oldInstN);
    ctx->CSGetConstantBuffers(2, 1, &oldCb[0]);
    ctx->CSGetConstantBuffers(9, 1, &oldCb[1]);
    ctx->CSGetConstantBuffers(11, 1, &oldCb[2]);
    ctx->CSGetConstantBuffers(13, 1, &oldCb[3]);
    ctx->CSGetShaderResources(0, 6, oldSrv);
    ctx->CSGetSamplers(0, 2, oldSmp);
    ctx->CSGetUnorderedAccessViews(0, 1, &oldUav);
    ID3D11ShaderResourceView* in6[6] = { depth, g_sunShadowSrv, cloudMap ? g_cloudShadowSrv : NULL, g_atmoStateSrv,
        g_atmoLutSrv[0], g_ltSrv };
    ID3D11ShaderResourceView* oldT6 = NULL;
    ctx->CSGetShaderResources(6, 1, &oldT6);
    ID3D11ShaderResourceView* amb = clouds_own_haze() ? g_cloudAmbShared : NULL;
    ctx->CSSetShaderResources(6, 1, &amb);
    ID3D11SamplerState* smp2[2] = { g_sunShadowSmp, linSmp };
    ID3D11ShaderResourceView* null6[6] = {};
    ID3D11UnorderedAccessView* nullUav = NULL;
    ctx->CSSetShader(g_atmoFogCs, NULL, 0);
    ctx->CSSetConstantBuffers(2, 1, &sceneCb);
    ctx->CSSetConstantBuffers(9, 1, &g_atmoFogCb);
    ctx->CSSetConstantBuffers(11, 1, &g_sunLightCopy);
    ctx->CSSetConstantBuffers(13, 1, &g_giCb);
    ctx->CSSetShaderResources(0, 6, in6);
    ctx->CSSetSamplers(0, 2, smp2);
    ctx->CSSetUnorderedAccessViews(0, 1, &g_atmoFogUav, NULL);
    ID3D11UnorderedAccessView* u1 = s7 ? g_skyHazeUav : NULL;
    ctx->CSSetUnorderedAccessViews(1, 1, &u1, NULL);
    ctx->Dispatch((g_giW + 7) / 8, (g_giH + 7) / 8, 1);
    ctx->CSSetUnorderedAccessViews(0, 1, &nullUav, NULL);
    ctx->CSSetUnorderedAccessViews(1, 1, &nullUav, NULL);
    ctx->CSSetShaderResources(0, 6, null6);
    ctx->CSSetShader(oldCs, oldInstN > 0 ? oldInst : NULL, oldInstN);
    ctx->CSSetConstantBuffers(2, 1, &oldCb[0]);
    ctx->CSSetConstantBuffers(9, 1, &oldCb[1]);
    ctx->CSSetConstantBuffers(11, 1, &oldCb[2]);
    ctx->CSSetConstantBuffers(13, 1, &oldCb[3]);
    ctx->CSSetShaderResources(0, 6, oldSrv);
    ctx->CSSetShaderResources(6, 1, &oldT6);   // the clouds' ambient (own haze)
    gi_release((IUnknown**)&oldT6);
    ctx->CSSetSamplers(0, 2, oldSmp);
    ctx->CSSetUnorderedAccessViews(0, 1, &oldUav, NULL);
    ctx->CSSetUnorderedAccessViews(1, 1, &oldU1, NULL);
    gi_release((IUnknown**)&oldU1);
    ctx->CSSetShaderResources(7, 1, &oldT7);
    gi_release((IUnknown**)&oldT7);
    gi_release((IUnknown**)&oldCs);
    for (UINT i = 0; i < oldInstN && i < 16; ++i)
    {
        gi_release((IUnknown**)&oldInst[i]);
    }
    for (int i = 0; i < 4; ++i)
    {
        gi_release((IUnknown**)&oldCb[i]);
    }
    for (int i = 0; i < 6; ++i)
    {
        gi_release((IUnknown**)&oldSrv[i]);
    }
    gi_release((IUnknown**)&oldSmp[0]);
    gi_release((IUnknown**)&oldSmp[1]);
    gi_release((IUnknown**)&oldUav);
    g_atmoFogTick = GetTickCount();
    g_s7HazeTick = s7 ? g_atmoFogTick : 0;
    g_atmoFogFoxTick = foxThick ? g_atmoFogTick : 0;
    g_atmoFogSrvPub = g_atmoFogSrv;
    return 1;
}
