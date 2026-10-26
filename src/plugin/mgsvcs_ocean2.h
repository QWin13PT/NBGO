// Ocean v2 in the game: the GodotOceanWaves port (2Retr0 / Ethan Truong, MIT, https://github.com/2Retr0/GodotOceanWaves).
// Human 2026-10-25, after the ocean lab: "discard our ocean water and try this implementation" -> "much better than what
// we had and what I wanted" -> "do 1 (into the game) and 2 (waves to the horizon)".
//
//   simulation  src/shaders/custom/ocean2_waves_cs.hlsl, driven like the port's wave_generator.gd: per cascade (up to 4)
//               spectrum (when its inputs change), modulation, FFT rows / transpose / rows, unpack (+ foam), then mips
//   geometry    src/shaders/custom/ocean2_grid_vs.hlsl: our polar grid (same draw as our previous sea), v2 displacement,
//               waves to the horizon (far field: mipmapped maps)
//   surface     src/shaders/custom/ocean2_ps.hlsl: the port's surface + Atlas light, lit by Fox's sun / sky / fog / tone
//               curve and our reflection chain (water_reflect.hlsli), contact foam from Fox's depth
//
// Our previous sea (FFT + water_ocean.hlsli) is kept and selectable: [water] ocean_model = 0 (developer tools: the
// archived rows). Its FFT still runs (caustics on the legs and the spray read it); its interaction field does not.
// Settings: [water] ocean_model, ocean2_* (src/ini/mgsvcs.ini); defaults = the port's demo cascades + a far swell
// cascade, waves to 4 km. Tuned offline in tests\run_ocean_lab.bat (ocean model "v2 with the game's shaders").
// Included by mgsvcs_water.h before water_draw_grid (uses its compile helpers and lock).

static float water_clampf(const char* s, float lo, float hi);   // mgsvcs_water.h, after this file

struct Ocean2Cascade
{
    float tile, disp, normal, wind, dir, fetch, swell, spread, detail, whitecap, foam;
};

static int g_ocean2On = 1;                 // [water] ocean_model: 1 = v2 (this), 0 = our previous sea (archived)
static int g_o2Cascades = 4;
static int g_o2MapSize = 512;
// the port's demo cascades (main.tscn) + a far swell (ours: 1 km tile, the far sea's shapes)
static Ocean2Cascade g_o2Cas[4] = {
    { 88.0f, 1.0f, 1.0f, 10.0f, 20.0f, 150.0f, 0.8f, 0.2f, 1.0f, 0.5f, 8.0f },
    { 57.0f, 0.75f, 1.0f, 5.0f, 15.0f, 150.0f, 0.8f, 0.4f, 1.0f, 0.5f, 0.0f },
    { 16.0f, 0.0f, 0.25f, 20.0f, 20.0f, 550.0f, 0.8f, 0.4f, 1.0f, 0.25f, 3.0f },
    { 1000.0f, 0.25f, 0.4f, 15.0f, 25.0f, 1000.0f, 1.0f, 0.1f, 1.0f, 2.0f, 0.0f },
};
static float g_o2Depth = 20.0f;            // the port's DEPTH (shallow-water spectrum)
static float g_o2WaveHeight = 0.5f;        // x every cascade's displacement scale
static float g_o2Size = 0.4f;              // x every tile length and height together (bigger waves move slower)
static float g_o2AntiTile = 1.0f;          // tiling breakup: rotated second lookups + wave groups (0 = the port's exact tiles)
static int g_o2SkyLight = 1;               // the sun's strength from the game's sky brightness at the demo's sun : sky ratio
static float g_o2Far = 4000.0f;            // waves to (m); 0 = the port's own 150 m falloff
static float g_o2FarRough = 0.6f;
static float g_o2Rough = 0.65f;
static float g_o2NormalStr = 1.0f;
static float g_o2Sun = 1.0f;               // Fox's sun on the water (Godot's energy x pi -> Fox's sun colour x pi)
static float g_o2Sky = 1.0f;               // sky light (ambient) on the water
static float g_o2Refl = 1.0f;              // reflections (SSR -> voxel world -> sky)
static float g_o2ContactW = 2.5f;          // contact foam width (m) at the legs
static float g_o2Contact = 1.0f;
static float g_o2Water[3] = { 0.1f, 0.15f, 0.18f };   // sRGB (the port's water_color)
static float g_o2Foam[3] = { 0.73f, 0.67f, 0.62f };   // sRGB (foam_color)
static int g_o2Debug = 0;                  // 1 normals, 2 foam, 3 height, 4 sun shadow
static float g_o2Glint = 1.0f;             // sun glint: the sun's mirror path + sparkling facets
static float g_o2Transl = 0.0f;             // the old translucency (archived: a tint on the wave tops; only with g_o2PhysLight = 0)
static int g_o2PhysLight = 1;              // water light: 1 = physical (single scattering + deep body), 0 = the port's (Atlas)
static int g_o2ScatterSteps = 8;           // single-scattering march: steps, length (m), Henyey-Greenstein g
static float g_o2ScatterDist = 3.0f;
static float g_o2ScatterG = 0.9f;
static float g_o2Scatter = 1.0f;           // scattering strength (1 = the ocean preset's water as measured)
static float g_o2Body = 2.0f;              // deep body brightness (as the previous sea's body_brightness)
static float g_o2ScatterFar = 150.0f;      // the march fades into the flat-surface closed form by this distance (m)
static float g_o2TranslCol[3] = { 0.25f, 0.7f, 0.6f };   // sRGB: sunlit sea water seen through a crest
static int g_o2FollowWind = 1;             // the waves travel the way the game's wind blows (Fox's sea material), as the previous sea
static int g_o2Weather = 1;                // the game's weather drives the sea: storm wind + gusts, rain rings, foam, a rougher sea
// this frame's weather (ocean2_run) for the draw
static float g_o2Rain = 0.0f;
static float g_o2HeightEff = 0.5f;
static float g_o2Clock = 0.0f;

// ---- GPU
static ID3D11ComputeShader* g_o2Cs[6] = { NULL, NULL, NULL, NULL, NULL, NULL };   // spectrum, modulate, butterfly, fft, transpose, unpack
static ID3D11VertexShader* g_o2Vs = NULL;
static ID3D11PixelShader* g_o2Ps = NULL;
static ID3D11Texture2D* g_o2SpecTex = NULL;
static ID3D11Texture2D* g_o2DispTex = NULL;
static ID3D11Texture2D* g_o2NormTex = NULL;
static ID3D11ShaderResourceView* g_o2SpecSrv = NULL;
static ID3D11ShaderResourceView* g_o2DispSrv = NULL;
static ID3D11ShaderResourceView* g_o2NormSrv = NULL;
static ID3D11UnorderedAccessView* g_o2SpecUav = NULL;
static ID3D11UnorderedAccessView* g_o2DispUav = NULL;
static ID3D11UnorderedAccessView* g_o2NormUav = NULL;
static ID3D11Buffer* g_o2BflyBuf = NULL;
static ID3D11ShaderResourceView* g_o2BflySrv = NULL;
static ID3D11UnorderedAccessView* g_o2BflyUav = NULL;
static ID3D11Buffer* g_o2FftBuf = NULL;
static ID3D11ShaderResourceView* g_o2FftSrv = NULL;
static ID3D11UnorderedAccessView* g_o2FftUav = NULL;
static ID3D11Buffer* g_o2CsCb = NULL;      // b0 of the compute shaders
static ID3D11Buffer* g_o2Cb = NULL;        // b11 of the draw (ocean2_game.hlsli)
static int g_o2Ready = 0;
static int g_o2Failed = 0;
static int g_o2Map = 0;                    // map size the GPU objects were built for
static int g_o2Stages = 0;
static int g_o2NeedButterfly = 1;
static int g_o2Valid = 0;
static float g_o2Time[4] = { 120.0f, 123.14159f, 126.28319f, 129.42478f };   // the port's start times (120 + pi i)
static float g_o2Key[4][9];                // each cascade's spectrum inputs at its last build
static const int kO2Seeds[4][2] = { { 4721, -2210 }, { -8113, 615 }, { 3392, 9050 }, { -517, -6644 } };

static int ocean2_ready(void)
{
    return g_ocean2On && g_o2Ready;
}

static float ocean2_srgb(float c)
{
    return c <= 0.04045f ? c / 12.92f : powf((c + 0.055f) / 1.055f, 2.4f);
}

static void ocean2_release(void)
{
    IUnknown** objs[] = {
        (IUnknown**)&g_o2Cs[0], (IUnknown**)&g_o2Cs[1], (IUnknown**)&g_o2Cs[2], (IUnknown**)&g_o2Cs[3], (IUnknown**)&g_o2Cs[4],
        (IUnknown**)&g_o2Cs[5], (IUnknown**)&g_o2SpecTex, (IUnknown**)&g_o2DispTex, (IUnknown**)&g_o2NormTex,
        (IUnknown**)&g_o2SpecSrv, (IUnknown**)&g_o2DispSrv, (IUnknown**)&g_o2NormSrv, (IUnknown**)&g_o2SpecUav,
        (IUnknown**)&g_o2DispUav, (IUnknown**)&g_o2NormUav, (IUnknown**)&g_o2BflyBuf, (IUnknown**)&g_o2BflySrv,
        (IUnknown**)&g_o2BflyUav, (IUnknown**)&g_o2FftBuf, (IUnknown**)&g_o2FftSrv, (IUnknown**)&g_o2FftUav };
    for (size_t i = 0; i < sizeof(objs) / sizeof(objs[0]); ++i)
    {
        gi_release(objs[i]);
    }
}

static ID3D11Texture2D* ocean2_array(ID3D11Device* dev, DXGI_FORMAT fmt, int mips, ID3D11ShaderResourceView** srv, ID3D11UnorderedAccessView** uav)
{
    D3D11_TEXTURE2D_DESC td = {};
    td.Width = td.Height = (UINT)g_o2Map;
    td.MipLevels = mips ? 0 : 1;
    td.ArraySize = 4;
    td.Format = fmt;
    td.SampleDesc.Count = 1;
    td.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS | (mips ? D3D11_BIND_RENDER_TARGET : 0);
    td.MiscFlags = mips ? D3D11_RESOURCE_MISC_GENERATE_MIPS : 0;
    ID3D11Texture2D* t = NULL;
    if (FAILED(dev->CreateTexture2D(&td, NULL, &t)))
    {
        return NULL;
    }
    dev->CreateShaderResourceView(t, NULL, srv);
    D3D11_UNORDERED_ACCESS_VIEW_DESC ud = {};
    ud.Format = fmt;
    ud.ViewDimension = D3D11_UAV_DIMENSION_TEXTURE2DARRAY;
    ud.Texture2DArray.ArraySize = 4;
    dev->CreateUnorderedAccessView(t, &ud, uav);
    return t;
}

static ID3D11Buffer* ocean2_structured(ID3D11Device* dev, UINT stride, UINT count, ID3D11ShaderResourceView** srv, ID3D11UnorderedAccessView** uav)
{
    D3D11_BUFFER_DESC bd = {};
    bd.ByteWidth = stride * count;
    bd.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS;
    bd.MiscFlags = D3D11_RESOURCE_MISC_BUFFER_STRUCTURED;
    bd.StructureByteStride = stride;
    ID3D11Buffer* b = NULL;
    if (FAILED(dev->CreateBuffer(&bd, NULL, &b)))
    {
        return NULL;
    }
    dev->CreateShaderResourceView(b, NULL, srv);
    dev->CreateUnorderedAccessView(b, NULL, uav);
    return b;
}

// Under g_waterLock. Compiles (or loads from the water shader cache) and allocates once; again when the map size changes.
static int ocean2_prepare_locked(ID3D11Device* dev)
{
    if (!g_ocean2On || g_o2Failed)
    {
        return 0;
    }
    int want = g_o2MapSize <= 256 ? 256 : (g_o2MapSize <= 512 ? 512 : 1024);
    if (g_o2Ready && g_o2Map == want)
    {
        return 1;
    }
    ocean2_release();
    g_o2Ready = 0;
    g_o2Map = want;
    g_o2Stages = 0;
    while ((1 << g_o2Stages) < g_o2Map)
    {
        ++g_o2Stages;
    }
    char ms[16];
    _snprintf_s(ms, sizeof(ms), _TRUNCATE, "%d", g_o2Map);
    const char* defs[6] = { "OCEAN2_SPECTRUM", "OCEAN2_MODULATE", "OCEAN2_BUTTERFLY", "OCEAN2_FFT", "OCEAN2_TRANSPOSE", "OCEAN2_UNPACK" };
    const char* entries[6] = { "spectrum_main", "modulate_main", "butterfly_main", "fft_main", "transpose_main", "unpack_main" };
    int ok = 1;
    for (int i = 0; i < 6 && ok; ++i)
    {
        D3D_SHADER_MACRO m[3] = { { defs[i], "1" }, { "MAP_SIZE", ms }, { NULL, NULL } };
        g_o2Cs[i] = water_cs_entry(dev, "ocean2_waves_cs.hlsl", m, entries[i]);
        ok = g_o2Cs[i] != NULL;
    }
    if (ok && g_o2Vs == NULL)
    {
        ID3DBlob* b = water_compile("ocean2_grid_vs.hlsl", "vs_5_0", NULL);
        if (b != NULL)
        {
            g_inCreateMagenta = 1;
            if (FAILED(dev->CreateVertexShader(b->GetBufferPointer(), b->GetBufferSize(), NULL, &g_o2Vs)))
            {
                g_o2Vs = NULL;
            }
            g_inCreateMagenta = 0;
            b->Release();
        }
    }
    if (ok && g_o2Ps == NULL)
    {
        g_o2Ps = water_ps(dev, "ocean2_ps.hlsl");
    }
    ok = ok && g_o2Vs != NULL && g_o2Ps != NULL;
    water_log_compiles("ocean v2");
    if (ok)
    {
        g_o2SpecTex = ocean2_array(dev, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, &g_o2SpecSrv, &g_o2SpecUav);
        g_o2DispTex = ocean2_array(dev, DXGI_FORMAT_R16G16B16A16_FLOAT, 1, &g_o2DispSrv, &g_o2DispUav);
        g_o2NormTex = ocean2_array(dev, DXGI_FORMAT_R16G16B16A16_FLOAT, 1, &g_o2NormSrv, &g_o2NormUav);
        g_o2BflyBuf = ocean2_structured(dev, 16, (UINT)(g_o2Stages * g_o2Map), &g_o2BflySrv, &g_o2BflyUav);
        g_o2FftBuf = ocean2_structured(dev, 8, (UINT)(4 * g_o2Map * g_o2Map * 4 * 2), &g_o2FftSrv, &g_o2FftUav);
        if (g_o2CsCb == NULL)
        {
            D3D11_BUFFER_DESC cd = {};
            cd.ByteWidth = 80;
            cd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
            dev->CreateBuffer(&cd, NULL, &g_o2CsCb);
            cd.ByteWidth = 240;
            dev->CreateBuffer(&cd, NULL, &g_o2Cb);
        }
        ok = g_o2SpecTex && g_o2DispTex && g_o2NormTex && g_o2BflyBuf && g_o2FftBuf && g_o2CsCb && g_o2Cb &&
             g_o2DispUav && g_o2NormUav && g_o2FftUav && g_o2BflyUav;
    }
    // the foam memory reads its own UAV (R16G16B16A16 typed load)
    D3D11_FEATURE_DATA_FORMAT_SUPPORT2 fs2 = { DXGI_FORMAT_R16G16B16A16_FLOAT, 0 };
    int typedLoad = SUCCEEDED(dev->CheckFeatureSupport(D3D11_FEATURE_FORMAT_SUPPORT2, &fs2, sizeof(fs2))) &&
                    (fs2.OutFormatSupport2 & D3D11_FORMAT_SUPPORT2_UAV_TYPED_LOAD) != 0;
    char line[200];
    _snprintf_s(line, sizeof(line), _TRUNCATE, "mgsvcs_core: ocean v2 (GodotOceanWaves port) %s: map %d, %d cascades, typed UAV load %s",
        ok ? "ready" : "FAILED (our previous sea stays)", g_o2Map, g_o2Cascades, typedLoad ? "yes" : "NO (foam will not build up)");
    log_core(line);
    if (!ok)
    {
        ocean2_release();
        g_o2Failed = 1;
        return 0;
    }
    for (int i = 0; i < 4; ++i)
    {
        g_o2Key[i][0] = -1.0f;   // every spectrum is built on the first run
    }
    g_o2NeedButterfly = 1;
    g_o2Valid = 0;
    g_o2Ready = 1;
    return 1;
}

struct Ocean2CsCb
{
    int seed[2];
    float tile[2];
    float alpha, peak, wind, angle;
    float depth, swell, detail, spread;
    UINT cascade, mapSize, numStages;
    float heightScale;
    float time, whitecap, grow, decay;
};

static void ocean2_unbind(ID3D11DeviceContext* ctx)
{
    ID3D11UnorderedAccessView* nu[2] = { NULL, NULL };
    ID3D11ShaderResourceView* ns[1] = { NULL };
    ctx->CSSetUnorderedAccessViews(0, 2, nu, NULL);
    ctx->CSSetShaderResources(0, 1, ns);
}

// One simulation step (main view, once a frame): every cascade, as the port's wave_generator.gd _update()
static void ocean2_run(ID3D11DeviceContext* ctx, float dt)
{
    if (!ocean2_ready())
    {
        return;
    }
    ID3D11ComputeShader* oldCs = NULL;
    ID3D11ClassInstance* oldInst[16];
    UINT oldInstCount = 16;
    ID3D11Buffer* oldCb0 = NULL;
    ID3D11ShaderResourceView* oldSrv = NULL;
    ID3D11UnorderedAccessView* oldUav[2] = { NULL, NULL };
    ctx->CSGetShader(&oldCs, oldInst, &oldInstCount);
    ctx->CSGetConstantBuffers(0, 1, &oldCb0);
    ctx->CSGetShaderResources(0, 1, &oldSrv);
    ctx->CSGetUnorderedAccessViews(0, 2, oldUav);

    UINT N = (UINT)g_o2Map;
    // weather (human 2026-10-26: "weather changes water behaviour"): the previous sea's weather (mgsvcs_water.h: rain seen from
    // Fox's rain combine, or the menu's test weather): storms blow up to x1.6 harder plus slow gusts (+-20 %), the spectrum follows
    // (rebuilt in 2 % steps; the phases run on, so the sea grows and calms smoothly), rain raises the waves a little more and the
    // foam; the draw adds the rain rings and a rougher surface
    g_o2Clock += dt;
    float windF = 1.0f;
    g_o2Rain = 0.0f;
    if (g_o2Weather)
    {
        windF = water_weather_wind_factor(g_o2Clock);
        windF = floorf(windF * 50.0f + 0.5f) / 50.0f;
        g_o2Rain = water_eff_rain();
    }
    g_o2HeightEff = g_o2WaveHeight * (1.0f + 0.3f * g_o2Rain);
    Ocean2CsCb cb = {};
    cb.mapSize = N;
    cb.numStages = (UINT)g_o2Stages;
    cb.heightScale = g_o2HeightEff;   // the slopes and whitecaps follow the wave height
    ctx->CSSetConstantBuffers(0, 1, &g_o2CsCb);
    if (g_o2NeedButterfly)
    {
        // butterfly factors, once per map size
        ctx->UpdateSubresource(g_o2CsCb, 0, NULL, &cb, 0, 0);
        ctx->CSSetShader(g_o2Cs[2], NULL, 0);
        ctx->CSSetUnorderedAccessViews(0, 1, &g_o2BflyUav, NULL);
        ctx->Dispatch(N / 2 / 64, (UINT)g_o2Stages, 1);
        ocean2_unbind(ctx);
        const FLOAT zero[4] = { 0.0f, 0.0f, 0.0f, 0.0f };
        ctx->ClearUnorderedAccessViewFloat(g_o2NormUav, zero);
        g_o2NeedButterfly = 0;
    }
    int n = g_o2Cascades < 1 ? 1 : (g_o2Cascades > 4 ? 4 : g_o2Cascades);
    for (int i = 0; i < n; ++i)
    {
        const Ocean2Cascade& k = g_o2Cas[i];
        g_o2Time[i] += dt / sqrtf(g_o2Size > 0.05f ? g_o2Size : 0.05f);   // bigger waves move slower (period ~ sqrt(length))
        float wind = (k.wind > 0.1f ? k.wind : 0.1f) * windF;
        float fetchM = (k.fetch > 1.0f ? k.fetch : 1.0f) * 1000.0f;
        cb.seed[0] = kO2Seeds[i][0];
        cb.seed[1] = kO2Seeds[i][1];
        cb.tile[0] = cb.tile[1] = k.tile > 1.0f ? k.tile : 1.0f;
        cb.alpha = 0.076f * powf(wind * wind / (fetchM * 9.81f), 0.22f);   // JONSWAP (wave_generator.gd)
        cb.peak = 22.0f * powf(9.81f * 9.81f / (wind * fetchM), 1.0f / 3.0f);
        cb.wind = wind;
        // direction. Measured in the lab (tools/wave_direction.py, 2026-10-26): v2's waves travel toward its angle + 180 deg; the
        // previous sea travelled along Fox's material vector (row 1 xy; verified against Fox's own sea by the human 2026-10-06).
        // Following the game: angle = Fox's direction - 180, each cascade keeping its offset from the demo's 20 deg.
        float dirDeg = k.dir;
        if (g_o2FollowWind && (g_waterFoxWind[0] != 0.0f || g_waterFoxWind[1] != 0.0f))
        {
            float fox = atan2f(g_waterFoxWind[1], g_waterFoxWind[0]) * 180.0f / 3.14159265f;
            dirDeg = fox - 180.0f + (k.dir - 20.0f);
        }
        cb.angle = dirDeg * 3.14159265f / 180.0f;
        cb.depth = g_o2Depth;
        cb.swell = k.swell;
        cb.detail = k.detail;
        cb.spread = k.spread;
        cb.cascade = (UINT)i;
        cb.time = g_o2Time[i];
        cb.whitecap = k.whitecap;
        cb.grow = dt * k.foam * (1.0f + g_o2Rain) * 7.5f;   // the port normalises the foam parameters between 0 and 10
        cb.decay = dt * (10.0f - k.foam > 0.5f ? 10.0f - k.foam : 0.5f) * 1.15f;
        ctx->UpdateSubresource(g_o2CsCb, 0, NULL, &cb, 0, 0);
        float key[9] = { cb.tile[0], wind, dirDeg, k.fetch, k.swell, k.spread, k.detail, g_o2Depth, (float)g_o2Map };
        if (memcmp(key, g_o2Key[i], sizeof(key)) != 0)
        {
            ctx->CSSetShader(g_o2Cs[0], NULL, 0);
            ctx->CSSetUnorderedAccessViews(0, 1, &g_o2SpecUav, NULL);
            ctx->Dispatch(N / 16, N / 16, 1);
            ocean2_unbind(ctx);
            memcpy(g_o2Key[i], key, sizeof(key));
        }
        ctx->CSSetShader(g_o2Cs[1], NULL, 0);
        ctx->CSSetShaderResources(0, 1, &g_o2SpecSrv);
        ctx->CSSetUnorderedAccessViews(0, 1, &g_o2FftUav, NULL);
        ctx->Dispatch(N / 16, N / 16, 1);
        ocean2_unbind(ctx);
        // rows, transpose, rows again (a quarter-turned wave field looks the same: no second transpose)
        ctx->CSSetShader(g_o2Cs[3], NULL, 0);
        ctx->CSSetShaderResources(0, 1, &g_o2BflySrv);
        ctx->CSSetUnorderedAccessViews(0, 1, &g_o2FftUav, NULL);
        ctx->Dispatch(1, N, 4);
        ocean2_unbind(ctx);
        ctx->CSSetShader(g_o2Cs[4], NULL, 0);
        ctx->CSSetUnorderedAccessViews(0, 1, &g_o2FftUav, NULL);
        ctx->Dispatch(N / 32, N / 32, 4);
        ocean2_unbind(ctx);
        ctx->CSSetShader(g_o2Cs[3], NULL, 0);
        ctx->CSSetShaderResources(0, 1, &g_o2BflySrv);
        ctx->CSSetUnorderedAccessViews(0, 1, &g_o2FftUav, NULL);
        ctx->Dispatch(1, N, 4);
        ocean2_unbind(ctx);
        ctx->CSSetShader(g_o2Cs[5], NULL, 0);
        ctx->CSSetShaderResources(0, 1, &g_o2FftSrv);
        ID3D11UnorderedAccessView* u[2] = { g_o2DispUav, g_o2NormUav };
        ctx->CSSetUnorderedAccessViews(0, 2, u, NULL);
        ctx->Dispatch(N / 16, N / 16, 1);
        ocean2_unbind(ctx);
    }
    ctx->GenerateMips(g_o2DispSrv);
    ctx->GenerateMips(g_o2NormSrv);
    g_o2Valid = 1;

    ctx->CSSetShader(oldCs, oldInst, oldInstCount);
    ctx->CSSetConstantBuffers(0, 1, &oldCb0);
    ctx->CSSetShaderResources(0, 1, &oldSrv);
    ctx->CSSetUnorderedAccessViews(0, 2, oldUav, NULL);
    gi_release((IUnknown**)&oldCs);
    for (UINT i = 0; i < oldInstCount && i < 16; ++i)
    {
        gi_release((IUnknown**)&oldInst[i]);
    }
    gi_release((IUnknown**)&oldCb0);
    gi_release((IUnknown**)&oldSrv);
    gi_release((IUnknown**)&oldUav[0]);
    gi_release((IUnknown**)&oldUav[1]);
}

// The lighting combine's leg caustics (water_caustics.hlsli CaFineHessian: layers 1 and 2 of the slope array at tiles p[17],
// p[18], x p[4]): with v2 they read v2's normal maps (gradient .xy, the wave height already in) at v2's cascade 2 / 3 tiles.
static void ocean2_caustic_params(float p[64])
{
    if (!ocean2_ready() || !g_o2Valid)
    {
        return;
    }
    float size = g_o2Size > 0.05f ? g_o2Size : 0.05f;
    p[17] = (g_o2Cas[1].tile > 1.0f ? g_o2Cas[1].tile : 1.0f) * size;
    p[18] = (g_o2Cas[2].tile > 1.0f ? g_o2Cas[2].tile : 1.0f) * size;
    p[4] = 1.0f;
}

// b11 of the draw (ocean2_game.hlsli cMgsvcsOcean2)
static void ocean2_fill_cb(ID3D11DeviceContext* ctx)
{
    float o[15][4];
    memset(o, 0, sizeof(o));
    float size = g_o2Size > 0.05f ? g_o2Size : 0.05f;
    for (int i = 0; i < 4; ++i)
    {
        float tile = (g_o2Cas[i].tile > 1.0f ? g_o2Cas[i].tile : 1.0f) * size;
        o[i][0] = o[i][1] = 1.0f / tile;
        o[i][2] = g_o2Cas[i].disp * g_o2HeightEff * size;
        o[i][3] = g_o2Cas[i].normal;
    }
    o[4][0] = (float)(g_o2Cascades < 1 ? 1 : (g_o2Cascades > 4 ? 4 : g_o2Cascades));
    o[4][1] = (float)g_o2Map;
    o[4][2] = g_o2Far;
    o[4][3] = g_o2FarRough;
    o[5][0] = g_o2Rough;
    o[5][1] = g_o2NormalStr;
    o[5][2] = g_o2Sun;
    o[5][3] = g_o2Sky;
    for (int k = 0; k < 3; ++k)
    {
        o[6][k] = ocean2_srgb(g_o2Water[k]);
        o[7][k] = ocean2_srgb(g_o2Foam[k]);
    }
    o[6][3] = g_o2ContactW;
    o[7][3] = g_o2Contact;
    o[8][0] = g_o2Refl;
    o[8][1] = 0.0f;          // sea level: Fox's tile
    o[8][2] = (float)g_o2Debug;
    o[8][3] = g_o2Valid ? 1.0f : 0.0f;
    o[9][0] = g_o2AntiTile;
    o[9][1] = g_o2SkyLight ? 1.0f : 0.0f;
    o[10][0] = g_o2Glint;
    o[10][1] = g_o2Transl;
    o[10][2] = 3.5f * size * g_o2HeightEff;   // crest amplitude: the demo sea's Hs (~7 m) / 2 at this size and height
    o[10][3] = g_o2Rain;
    for (int k = 0; k < 3; ++k)
    {
        o[11][k] = ocean2_srgb(g_o2TranslCol[k]);
    }
    o[11][3] = 60.0f * g_o2Rain;   // rain drops per m^2 per second
    o[12][0] = g_o2PhysLight ? 1.0f : 0.0f;
    o[12][1] = (float)(g_o2ScatterSteps < 1 ? 1 : (g_o2ScatterSteps > 32 ? 32 : g_o2ScatterSteps));
    o[12][2] = g_o2ScatterDist;
    o[12][3] = g_o2ScatterG;
    o[13][0] = g_o2Scatter;
    o[13][1] = g_o2Body;
    o[13][2] = g_o2ScatterFar;
    ctx->UpdateSubresource(g_o2Cb, 0, NULL, o, 0, 0);
}

// [water] keys: ocean_model, ocean2_* (exact key match: "ocean2_wave_height" must not reach the previous sea's "wave_height")
static int ocean2_ini_line(const char* line, const char* val)
{
    char key[64];
    int n = 0;
    while (line[n] != 0 && line[n] != '=' && n < 63)
    {
        key[n] = line[n];
        ++n;
    }
    while (n > 0 && (key[n - 1] == ' ' || key[n - 1] == '\t'))
    {
        --n;
    }
    key[n] = 0;
    if (strcmp(key, "ocean_model") == 0) { g_ocean2On = atoi(val) != 0; return 1; }
    if (strncmp(key, "ocean2_", 7) != 0)
    {
        return 0;
    }
    const char* k = key + 7;
    if (strcmp(k, "cascades") == 0) g_o2Cascades = atoi(val) < 1 ? 1 : (atoi(val) > 4 ? 4 : atoi(val));
    else if (strcmp(k, "map_size") == 0) g_o2MapSize = atoi(val);
    else if (strcmp(k, "depth") == 0) g_o2Depth = water_clampf(val, 1.0f, 500.0f);
    else if (strcmp(k, "wave_height") == 0) g_o2WaveHeight = water_clampf(val, 0.0f, 3.0f);
    else if (strcmp(k, "wave_size") == 0) g_o2Size = water_clampf(val, 0.25f, 4.0f);
    else if (strcmp(k, "tiling_breakup") == 0) g_o2AntiTile = water_clampf(val, 0.0f, 1.0f);
    else if (strcmp(k, "sun_from_sky") == 0) g_o2SkyLight = atoi(val) != 0;
    else if (strcmp(k, "waves_to") == 0) g_o2Far = water_clampf(val, 0.0f, 30000.0f);
    else if (strcmp(k, "far_roughness") == 0) g_o2FarRough = water_clampf(val, 0.0f, 1.0f);
    else if (strcmp(k, "roughness") == 0) g_o2Rough = water_clampf(val, 0.05f, 1.0f);
    else if (strcmp(k, "normal_strength") == 0) g_o2NormalStr = water_clampf(val, 0.0f, 2.0f);
    else if (strcmp(k, "sun") == 0) g_o2Sun = water_clampf(val, 0.0f, 4.0f);
    else if (strcmp(k, "sky") == 0) g_o2Sky = water_clampf(val, 0.0f, 4.0f);
    else if (strcmp(k, "reflections") == 0) g_o2Refl = water_clampf(val, 0.0f, 4.0f);
    else if (strcmp(k, "contact_foam_width") == 0) g_o2ContactW = water_clampf(val, 0.05f, 10.0f);
    else if (strcmp(k, "contact_foam") == 0) g_o2Contact = water_clampf(val, 0.0f, 3.0f);
    else if (strcmp(k, "debug_view") == 0) g_o2Debug = atoi(val);
    else if (strcmp(k, "sun_glint") == 0) g_o2Glint = water_clampf(val, 0.0f, 4.0f);
    else if (strcmp(k, "translucency") == 0) g_o2Transl = water_clampf(val, 0.0f, 4.0f);
    else if (strcmp(k, "weather") == 0) g_o2Weather = atoi(val) != 0;
    else if (strcmp(k, "follow_game_wind") == 0) g_o2FollowWind = atoi(val) != 0;
    else if (strcmp(k, "physical_light") == 0) g_o2PhysLight = atoi(val) != 0;
    else if (strcmp(k, "scatter_steps") == 0) g_o2ScatterSteps = atoi(val);
    else if (strcmp(k, "scatter_length") == 0) g_o2ScatterDist = water_clampf(val, 0.25f, 20.0f);
    else if (strcmp(k, "scatter_phase_g") == 0) g_o2ScatterG = water_clampf(val, 0.0f, 0.98f);
    else if (strcmp(k, "scattering") == 0) g_o2Scatter = water_clampf(val, 0.0f, 10.0f);
    else if (strcmp(k, "body_brightness") == 0) g_o2Body = water_clampf(val, 0.0f, 10.0f);
    else if (strcmp(k, "scatter_far") == 0) g_o2ScatterFar = water_clampf(val, 10.0f, 2000.0f);
    else if (strncmp(k, "translucency_", 13) == 0 && k[14] == 0)
    {
        int c = k[13] == 'r' ? 0 : (k[13] == 'g' ? 1 : (k[13] == 'b' ? 2 : -1));
        if (c >= 0) g_o2TranslCol[c] = water_clampf(val, 0.0f, 1.0f);
    }
    else if (strncmp(k, "water_", 6) == 0 && k[7] == 0)
    {
        int c = k[6] == 'r' ? 0 : (k[6] == 'g' ? 1 : (k[6] == 'b' ? 2 : -1));
        if (c >= 0) g_o2Water[c] = water_clampf(val, 0.0f, 1.0f);
    }
    else if (strncmp(k, "foam_", 5) == 0 && k[6] == 0)
    {
        int c = k[5] == 'r' ? 0 : (k[5] == 'g' ? 1 : (k[5] == 'b' ? 2 : -1));
        if (c >= 0) g_o2Foam[c] = water_clampf(val, 0.0f, 1.0f);
    }
    else if (k[0] == 'c' && k[1] >= '1' && k[1] <= '4' && k[2] == '_')
    {
        // ocean2_c<n>_<field>: one cascade's parameter (the port's wave_cascade_parameters.gd)
        Ocean2Cascade& c = g_o2Cas[k[1] - '1'];
        const char* f = k + 3;
        if (strcmp(f, "tile") == 0) c.tile = water_clampf(val, 1.0f, 5000.0f);
        else if (strcmp(f, "displacement") == 0) c.disp = water_clampf(val, 0.0f, 3.0f);
        else if (strcmp(f, "normal") == 0) c.normal = water_clampf(val, 0.0f, 3.0f);
        else if (strcmp(f, "wind") == 0) c.wind = water_clampf(val, 0.1f, 60.0f);
        else if (strcmp(f, "wind_dir") == 0) c.dir = water_clampf(val, -360.0f, 360.0f);
        else if (strcmp(f, "fetch") == 0) c.fetch = water_clampf(val, 1.0f, 5000.0f);
        else if (strcmp(f, "swell") == 0) c.swell = water_clampf(val, 0.0f, 2.0f);
        else if (strcmp(f, "spread") == 0) c.spread = water_clampf(val, 0.0f, 1.0f);
        else if (strcmp(f, "detail") == 0) c.detail = water_clampf(val, 0.0f, 1.0f);
        else if (strcmp(f, "whitecap") == 0) c.whitecap = water_clampf(val, 0.0f, 3.0f);
        else if (strcmp(f, "foam") == 0) c.foam = water_clampf(val, 0.0f, 10.0f);
    }
    return 1;
}
