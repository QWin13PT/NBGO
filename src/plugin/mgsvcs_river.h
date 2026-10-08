// MGSV-CS river v3 (ADR-0037): terrain-aware river. Included once, at the end of mgsvcs_water.h (same translation
// unit: uses its statics, g_waterLock, water_cs_entry, water_compile, g_waterRiverFlowSrv, log_core, gi_release).
//
// Per frame, at the first main-pass Fox river draw (river3_frame, called from water_river3d_draw with g_waterLock held):
//   obstacles from the depth buffer above Fox's terrain heightmap -> geometry (bed, depth, kinds, authored flow) ->
//   divergence -> warm-started red-black SOR on the pressure -> velocity / Froude / Bernoulli surface (river_sim_cs.hlsl).
// Fox's river meshes are then tessellated and displaced from that solution by river3_tess_ds.
// The terrain heightmap is Fox's own: at a terrain draw (VS d5c4... / 71a3... / 63e7...) we keep Fox's two vertex-stage
// textures (tile table + height atlas) and copy its cVSObject / cVSMaterial on the GPU (river_terrain.hlsli).
// Everything is optional: any failure leaves the v2 river as it was.

#define R3_N 256

// ---- settings ([water] river3_* keys)
static int g_river3 = 1;
static int g_river3Iter = 12;               // red-black SOR iterations per frame (2 sweeps each), warm-started
static float g_river3Omega = 1.6f;
static float g_river3Kappa = 0.004f;
static float g_river3MinDepth = 0.08f;      // m, depth floor for speeds
static float g_river3ObsMin = 0.30f;        // m above the terrain to count as a prop
static float g_river3ObsTop = 3.0f;         // props only up to this far above the water surface
static float g_river3Bern = 4.0f;           // Bernoulli surface exaggeration
static float g_river3Bank = 1.0f;           // bank friction taper
static float g_river3Wake = 0.8f;           // dead water behind obstacles
static float g_river3Cap = 4.0f;            // m/s
static float g_river3Persist = 3600.0f;     // frames an unseen prop is remembered
static float g_river3Chop = 0.12f;          // m, rapids chop amplitude
static float g_river3Disp = 0.0f;           // vertex displacement scale (opt-in: Fox's polygons are far too coarse for it, see ADR-0037)
static float g_river3Speed = 1.0f;          // multiplier on Fox's measured flow speed
static int g_river3Layer = 0;               // flow from Fox's normal layer 0 / 1 / mean of both (2)
static int g_river3Scroll = 1;              // 1 = Fox's measured scroll rate, 0 = v2 assumed axis
static float g_river3Smooth = 1.0f;         // s, time constant of the filter on Fox's scroll rate (ticks make single frames useless)
static int g_river3Debug = 0;               // 0 = the look (foam, streaks), 1 depth, 2 speed, 3 Froude, 4 kind, 5 Bernoulli, 6 authored flow, 12 foam
static float g_river3Foam = 1.0f;           // foam drawn (0 = none, 1 = as designed)
static float g_river3FoamDecay = 2.0f;      // s, how long foam lasts in fast water (1.8x as long in dead water)
static float g_river3FoamSource = 1.0f;     // multiplier on how fast rocks, rapids and shore make foam
static float g_river3FoamShore = 0.25f;     // shore foam weight (0..1): banks stay clean, foam is for things that break the water
static float g_river3Streaks = 0.0f;        // streaks along fast water (experimental: thin lines, 0 = none)
static int g_river3Surface = 1;             // 1 = Fox's river pixel shader replaced by our exact port with the v3 changes (river3_surface_ps.hlsl)
static float g_river3FlowFollow = 1.0f;     // ripples carried by the solved flow (0 = Fox's one uniform scroll)
static float g_river3Slope = 3.0f;          // gain on the macro slope (Bernoulli dip, bow waves, wakes tilt the surface); 0 = flat as Fox
static float g_river3WaveSource = 0.03f;    // m of water pushed per obstacle cell that appears / disappears next to a water cell
static float g_river3WaveDamp = 0.6f;       // 1/s, damping of the wave velocity

// ---- terrain capture
static const uint64_t kRiver3TerrainVsHash[3] = { 0xd5c49820e663fd0eULL, 0x71a334cc21c89253ULL, 0x63e7f14d2ee6a980ULL };
static ID3D11VertexShader* g_river3TerrainVs[3] = { NULL, NULL, NULL };
static ID3D11ShaderResourceView* g_river3TileSrv = NULL;    // samplerTileMapTexture (128x128 BGRA8)
static ID3D11ShaderResourceView* g_river3AtlasSrv = NULL;   // samplerHeightMapTexture (1024x2048 R16_UNORM)
static ID3D11Buffer* g_river3ObjCb = NULL;                  // copy of Fox's cVSObject at a terrain draw (b6)
static ID3D11Buffer* g_river3MatCb = NULL;                  // copy of Fox's cVSMaterial (b7)
static volatile LONG g_river3TerrainSeen = 0;
static double g_river3TerrainT = -10.0;
static LONG g_river3TerrainDraws = 0;

// ---- simulation resources
struct River3Tex
{
    ID3D11Texture2D* t;
    ID3D11ShaderResourceView* s;
    ID3D11UnorderedAccessView* u;
};
static River3Tex g_r3Bed = {}, g_r3Obs = {}, g_r3Geom = {}, g_r3P = {}, g_r3Rhs = {}, g_r3Flow = {};
static River3Tex g_r3Foam[2] = {};                          // persistent foam amount, ping-pong
static int g_r3FoamCur = 0;                                 // index of the texture holding the latest foam
static ID3D11ComputeShader* g_r3FoamCs = NULL;              // river_foam_cs.hlsl (optional)
static River3Tex g_r3Wave[2] = {};                          // wave field (height, velocity, observed obstacle state), ping-pong
static int g_r3WaveCur = 0;
static ID3D11ComputeShader* g_r3WaveCs = NULL;              // river_wave_cs.hlsl (optional)
static ID3D11PixelShader* g_river3SurfacePs = NULL;         // river3_surface_ps.hlsl: Fox's TlHnmRpl river shader ported + v3 changes (optional)
static ID3D11Buffer* g_r3ObsState = NULL;
static ID3D11UnorderedAccessView* g_r3ObsStateU = NULL;
static ID3D11Buffer* g_r3Centre = NULL;                     // [0..1] camera cell, [8..16] counters for the log
static ID3D11UnorderedAccessView* g_r3CentreU = NULL;
static ID3D11Buffer* g_r3CentreStage = NULL;
static ID3D11Buffer* g_r3Scroll = NULL;                     // scroll history per river material (water_river_flow_ps)
static ID3D11UnorderedAccessView* g_river3ScrollU = NULL;
static ID3D11Buffer* g_r3ScrollStage = NULL;
static ID3D11Buffer* g_river3Cb = NULL;                     // cRiverSim (b8), shared with the flow pass and the domain shader
static ID3D11SamplerState* g_r3Smp = NULL;
enum { R3_OBS, R3_PREP, R3_CENTRE, R3_DIV, R3_GS, R3_VEL, R3_CHECK, R3_CS_COUNT };
static const char* kRiver3CsEntry[R3_CS_COUNT] = { "obs_main", "prep_main", "centre_main", "div_main", "gs_main", "vel_main", "check_main" };
static ID3D11ComputeShader* g_r3Cs[R3_CS_COUNT] = {};
static ID3D11ComputeShader* g_r3ScrollCs = NULL;            // river_scroll_cs.hlsl: filtered scroll rate per river material
static ID3D11Texture2D* g_r3FlowMapStage = NULL;            // river map copy for the world-flow statistics in the log
#define R3_SCROLL_SLOT 28
#define R3_CB_FLOATS 36
static ID3D11DomainShader* g_river3Ds = NULL;
static ID3D11PixelShader* g_river3OverlayPs = NULL;         // per-pixel pass over Fox's surface (debug views today)
static int g_river3Ready = 0;
static int g_river3Failed = 0;

// ---- per-frame state
static int g_river3SurfaceValid = 0;     // the flow textures hold a solution the domain shader may use
static double g_river3LastSim = -1.0;
static double g_river3Time = 0.0;
static float g_river3Dt = 0.016f;
static LONG g_river3FrameNo = 0;
static double g_river3DiagT = -10.0;
static volatile LONG g_river3DiagPending = 0;
static double g_river3WaitLogT = -100.0;
static LONG g_river3Frames5s = 0;

// Rivers can use v3 now (domain shader + solution)?
static int river3_surface_ready(void)
{
    return g_river3 && g_river3Ready && g_river3SurfaceValid && g_river3Ds != NULL;
}

// The v3 domain shader (vertex displacement) is used only when asked for: Fox's river polygons can be 400 m wide while
// tessellation stops at 32-64 segments per edge, so near the camera the vertices are 7-12 m apart and the displacement
// cannot follow a 30 m channel (FINDINGS "River v3 recon"). The solution is shown per pixel by the overlay pass instead.
static int river3_use_ds(void)
{
    return river3_surface_ready() && g_river3Disp > 0.0f;
}

static int river3_enabled(void)
{
    return g_river3 && !g_river3Failed;
}

static ID3D11DomainShader* river3_ds(void)
{
    return g_river3Ds;
}

// Called from water_on_create_vs for every Fox vertex shader.
static void river3_on_create_vs(uint64_t h, ID3D11VertexShader* vs)
{
    for (int k = 0; k < 3; ++k)
    {
        if (h == kRiver3TerrainVsHash[k])
        {
            AcquireSRWLockExclusive(&g_waterLock);
            if (g_river3TerrainVs[k] != vs)
            {
                if (g_river3TerrainVs[k] != NULL)
                {
                    g_river3TerrainVs[k]->Release();
                }
                g_river3TerrainVs[k] = vs;
                vs->AddRef();
            }
            ReleaseSRWLockExclusive(&g_waterLock);
            char line[96];
            sprintf_s(line, sizeof(line), "mgsvcs_core: river v3 captured terrain VS %016llx", (unsigned long long)h);
            log_core(line);
        }
    }
}

static int river3_is_terrain_vs(ID3D11VertexShader* vs)
{
    return vs != NULL && (vs == g_river3TerrainVs[0] || vs == g_river3TerrainVs[1] || vs == g_river3TerrainVs[2]);
}

static const char* river3_fmt_name(DXGI_FORMAT f)
{
    switch (f)
    {
    case DXGI_FORMAT_R16_UNORM: return "R16_UNORM";
    case DXGI_FORMAT_R16_TYPELESS: return "R16_TYPELESS";
    case DXGI_FORMAT_B8G8R8A8_UNORM: return "B8G8R8A8_UNORM";
    case DXGI_FORMAT_B8G8R8A8_TYPELESS: return "B8G8R8A8_TYPELESS";
    case DXGI_FORMAT_R8G8B8A8_UNORM: return "R8G8B8A8_UNORM";
    default: return "other";
    }
}

// At a terrain draw (deferred or immediate context): keep Fox's tile table + height atlas and copy its constants on
// the GPU (cVSObject = map size / height scale / offset, cVSMaterial = atlas tile geometry), at most twice a second.
static void river3_terrain_capture(ID3D11DeviceContext* ctx)
{
    double now = water_now();
    if ((now - g_river3TerrainT) < 0.5 || !g_river3)
    {
        return;
    }
    g_river3TerrainT = now;
    InterlockedIncrement(&g_river3TerrainDraws);
    ID3D11ShaderResourceView* srv[2] = { NULL, NULL };
    ID3D11Buffer* obj = NULL;
    ID3D11Buffer* mat = NULL;
    UINT objFirst = 0, matFirst = 0, objNum = 0, matNum = 0;
    ID3D11DeviceContext1* c1 = NULL;
    ctx->VSGetShaderResources(0, 2, srv);
    if (SUCCEEDED(ctx->QueryInterface(__uuidof(ID3D11DeviceContext1), (void**)&c1)) && c1 != NULL)
    {
        c1->VSGetConstantBuffers1(5, 1, &obj, &objFirst, &objNum);
        c1->VSGetConstantBuffers1(4, 1, &mat, &matFirst, &matNum);
        c1->Release();
    }
    else
    {
        ctx->VSGetConstantBuffers(5, 1, &obj);
        ctx->VSGetConstantBuffers(4, 1, &mat);
    }
    ID3D11Device* dev = NULL;
    ctx->GetDevice(&dev);
    if (srv[0] != NULL && srv[1] != NULL && obj != NULL && mat != NULL && dev != NULL)
    {
        D3D11_BUFFER_DESC od = {}, md = {};
        obj->GetDesc(&od);
        mat->GetDesc(&md);
        if ((od.BindFlags & D3D11_BIND_CONSTANT_BUFFER) && (md.BindFlags & D3D11_BIND_CONSTANT_BUFFER) &&
            od.ByteWidth >= objFirst * 16 + 208 && md.ByteWidth >= matFirst * 16 + 128)
        {
            AcquireSRWLockExclusive(&g_waterLock);
            if (g_river3ObjCb == NULL)
            {
                D3D11_BUFFER_DESC cd = {};
                cd.ByteWidth = 208;
                cd.Usage = D3D11_USAGE_DEFAULT;
                cd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
                dev->CreateBuffer(&cd, NULL, &g_river3ObjCb);
                cd.ByteWidth = 128;
                dev->CreateBuffer(&cd, NULL, &g_river3MatCb);
            }
            if (g_river3ObjCb != NULL && g_river3MatCb != NULL)
            {
                if (srv[0] != g_river3TileSrv)
                {
                    if (g_river3TileSrv != NULL)
                    {
                        g_river3TileSrv->Release();
                    }
                    g_river3TileSrv = srv[0];
                    srv[0] = NULL;   // reference moves to the global
                }
                if (srv[1] != g_river3AtlasSrv)
                {
                    if (g_river3AtlasSrv != NULL)
                    {
                        g_river3AtlasSrv->Release();
                    }
                    g_river3AtlasSrv = srv[1];
                    srv[1] = NULL;
                }
                D3D11_BOX bo = { objFirst * 16, 0, 0, objFirst * 16 + 208, 1, 1 };
                D3D11_BOX bm = { matFirst * 16, 0, 0, matFirst * 16 + 128, 1, 1 };
                ctx->CopySubresourceRegion(g_river3ObjCb, 0, 0, 0, 0, obj, 0, &bo);
                ctx->CopySubresourceRegion(g_river3MatCb, 0, 0, 0, 0, mat, 0, &bm);
                if (!g_river3TerrainSeen)
                {
                    D3D11_SHADER_RESOURCE_VIEW_DESC sd0 = {}, sd1 = {};
                    g_river3TileSrv->GetDesc(&sd0);
                    g_river3AtlasSrv->GetDesc(&sd1);
                    char line[300];
                    sprintf_s(line, sizeof(line), "mgsvcs_core: river v3 terrain captured: tile view %s, atlas view %s, cVSObject %u B (first %u), "
                        "cVSMaterial %u B (first %u), %s", river3_fmt_name(sd0.Format), river3_fmt_name(sd1.Format), od.ByteWidth, objFirst,
                        md.ByteWidth, matFirst, c1 != NULL || objFirst != 0 ? "offsets via ctx1" : "legacy binding");
                    log_core(line);
                }
                InterlockedExchange(&g_river3TerrainSeen, 1);
            }
            ReleaseSRWLockExclusive(&g_waterLock);
        }
    }
    for (int i = 0; i < 2; ++i)
    {
        if (srv[i] != NULL)
        {
            srv[i]->Release();
        }
    }
    if (obj != NULL)
    {
        obj->Release();
    }
    if (mat != NULL)
    {
        mat->Release();
    }
    if (dev != NULL)
    {
        dev->Release();
    }
}

// ---- resources
static int river3_make_tex(ID3D11Device* dev, River3Tex* t, DXGI_FORMAT f, int srv, int uav, const void* init = NULL, UINT rowBytes = 0)
{
    D3D11_TEXTURE2D_DESC td = {};
    td.Width = R3_N;
    td.Height = R3_N;
    td.MipLevels = 1;
    td.ArraySize = 1;
    td.Format = f;
    td.SampleDesc.Count = 1;
    td.BindFlags = (srv ? D3D11_BIND_SHADER_RESOURCE : 0) | (uav ? D3D11_BIND_UNORDERED_ACCESS : 0);
    D3D11_SUBRESOURCE_DATA sd = { init, rowBytes, 0 };
    if (FAILED(dev->CreateTexture2D(&td, init != NULL ? &sd : NULL, &t->t)))
    {
        return 0;
    }
    if (srv && FAILED(dev->CreateShaderResourceView(t->t, NULL, &t->s)))
    {
        return 0;
    }
    if (uav && FAILED(dev->CreateUnorderedAccessView(t->t, NULL, &t->u)))
    {
        return 0;
    }
    return 1;
}

static int river3_prepare_locked(ID3D11Device* dev)
{
    if (g_river3Ready || g_river3Failed)
    {
        return g_river3Ready;
    }
    int ok = 1;
    g_inCreateMagenta = 1;
    for (int i = 0; i < R3_CS_COUNT; ++i)
    {
        g_r3Cs[i] = water_cs_entry(dev, "river_sim_cs.hlsl", NULL, kRiver3CsEntry[i]);
        ok = ok && g_r3Cs[i] != NULL;
    }
    ID3DBlob* b = water_compile("river3_tess_ds.hlsl", "ds_5_0", NULL);
    ok = ok && b != NULL && SUCCEEDED(dev->CreateDomainShader(b->GetBufferPointer(), b->GetBufferSize(), NULL, &g_river3Ds));
    if (b != NULL)
    {
        b->Release();
    }
    g_r3ScrollCs = water_cs_entry(dev, "river_scroll_cs.hlsl", NULL, "main");
    ok = ok && g_r3ScrollCs != NULL;
    g_river3OverlayPs = water_ps(dev, "river3_overlay_ps.hlsl");   // optional: without it the foam and the debug views are lost
    if (g_river3OverlayPs == NULL)
    {
        log_core("mgsvcs_core: river v3 overlay shader missing (no foam, no debug views)");
    }
    g_r3FoamCs = water_cs_entry(dev, "river_foam_cs.hlsl", NULL, "main");   // optional too
    if (g_r3FoamCs == NULL)
    {
        log_core("mgsvcs_core: river v3 foam shader missing (no foam)");
    }
    g_r3WaveCs = water_cs_entry(dev, "river_wave_cs.hlsl", NULL, "main");
    if (g_r3WaveCs == NULL)
    {
        log_core("mgsvcs_core: river v3 wave shader missing (no waves)");
    }
    {
        const D3D_SHADER_MACRO surfMacros[] = { { "MGSVCS_RIVER_RIPPLE", "1" }, { "MGSVCS_RIVER_V3", "1" }, { NULL, NULL } };
        ID3DBlob* sb = water_compile("river3_surface_ps.hlsl", "ps_5_0", surfMacros);
        if (sb != NULL)
        {
            if (FAILED(dev->CreatePixelShader(sb->GetBufferPointer(), sb->GetBufferSize(), NULL, &g_river3SurfacePs)))
            {
                g_river3SurfacePs = NULL;
            }
            sb->Release();
        }
        if (g_river3SurfacePs == NULL)
        {
            log_core("mgsvcs_core: river v3 surface shader missing (Fox's river shader stays)");
        }
    }
    g_inCreateMagenta = 0;
    ok = ok && river3_make_tex(dev, &g_r3Bed, DXGI_FORMAT_R32_FLOAT, 1, 1);
    ok = ok && river3_make_tex(dev, &g_r3Obs, DXGI_FORMAT_R32_UINT, 0, 1);
    ok = ok && river3_make_tex(dev, &g_r3Geom, DXGI_FORMAT_R16G16B16A16_FLOAT, 1, 1);
    ok = ok && river3_make_tex(dev, &g_r3P, DXGI_FORMAT_R32_FLOAT, 1, 1);
    ok = ok && river3_make_tex(dev, &g_r3Rhs, DXGI_FORMAT_R32G32B32A32_FLOAT, 1, 1);
    ok = ok && river3_make_tex(dev, &g_r3Flow, DXGI_FORMAT_R16G16B16A16_FLOAT, 1, 1);
    if (!river3_make_tex(dev, &g_r3Foam[0], DXGI_FORMAT_R32_FLOAT, 1, 1) || !river3_make_tex(dev, &g_r3Foam[1], DXGI_FORMAT_R32_FLOAT, 1, 1))
    {
        g_r3FoamCs = NULL;   // no foam textures: the rest of v3 still works
    }
    {
        // wave field starts as "nothing observed" (z = -1 as half float): the first frame makes no sources
        static unsigned short waveInit[R3_N * R3_N * 4];
        for (int i = 0; i < R3_N * R3_N; ++i)
        {
            waveInit[i * 4 + 2] = 0xBC00;
        }
        if (!river3_make_tex(dev, &g_r3Wave[0], DXGI_FORMAT_R16G16B16A16_FLOAT, 1, 1, waveInit, R3_N * 8) ||
            !river3_make_tex(dev, &g_r3Wave[1], DXGI_FORMAT_R16G16B16A16_FLOAT, 1, 1, waveInit, R3_N * 8))
        {
            g_r3WaveCs = NULL;
        }
    }
    if (ok)
    {
        D3D11_BUFFER_DESC bd = {};
        D3D11_UNORDERED_ACCESS_VIEW_DESC ud = {};
        bd.ByteWidth = R3_N * R3_N * 8;
        bd.StructureByteStride = 8;
        bd.BindFlags = D3D11_BIND_UNORDERED_ACCESS;
        bd.MiscFlags = D3D11_RESOURCE_MISC_BUFFER_STRUCTURED;
        ud.Format = DXGI_FORMAT_UNKNOWN;
        ud.ViewDimension = D3D11_UAV_DIMENSION_BUFFER;
        ud.Buffer.NumElements = R3_N * R3_N;
        ok = SUCCEEDED(dev->CreateBuffer(&bd, NULL, &g_r3ObsState)) &&
            SUCCEEDED(dev->CreateUnorderedAccessView(g_r3ObsState, &ud, &g_r3ObsStateU));
    }
    if (ok)
    {
        int init[32] = { 0x7fffffff, 0x7fffffff };   // no previous camera cell yet: every cell counts as wrapped
        D3D11_BUFFER_DESC bd = {};
        D3D11_SUBRESOURCE_DATA sd = { init, 0, 0 };
        D3D11_UNORDERED_ACCESS_VIEW_DESC ud = {};
        bd.ByteWidth = sizeof(init);
        bd.BindFlags = D3D11_BIND_UNORDERED_ACCESS;
        ud.Format = DXGI_FORMAT_R32_SINT;
        ud.ViewDimension = D3D11_UAV_DIMENSION_BUFFER;
        ud.Buffer.NumElements = 32;
        ok = SUCCEEDED(dev->CreateBuffer(&bd, &sd, &g_r3Centre)) &&
            SUCCEEDED(dev->CreateUnorderedAccessView(g_r3Centre, &ud, &g_r3CentreU));
        D3D11_BUFFER_DESC st = {};
        st.ByteWidth = sizeof(init);
        st.Usage = D3D11_USAGE_STAGING;
        st.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        ok = ok && SUCCEEDED(dev->CreateBuffer(&st, NULL, &g_r3CentreStage));
    }
    if (ok)
    {
        D3D11_BUFFER_DESC bd = {};
        D3D11_UNORDERED_ACCESS_VIEW_DESC ud = {};
        bd.ByteWidth = 64 * R3_SCROLL_SLOT * 4;
        bd.BindFlags = D3D11_BIND_UNORDERED_ACCESS;
        ud.Format = DXGI_FORMAT_R32_UINT;
        ud.ViewDimension = D3D11_UAV_DIMENSION_BUFFER;
        ud.Buffer.NumElements = 64 * R3_SCROLL_SLOT;
        ok = SUCCEEDED(dev->CreateBuffer(&bd, NULL, &g_r3Scroll)) &&
            SUCCEEDED(dev->CreateUnorderedAccessView(g_r3Scroll, &ud, &g_river3ScrollU));
        D3D11_BUFFER_DESC st = {};
        st.ByteWidth = 64 * R3_SCROLL_SLOT * 4;
        st.Usage = D3D11_USAGE_STAGING;
        st.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        ok = ok && SUCCEEDED(dev->CreateBuffer(&st, NULL, &g_r3ScrollStage));
        if (ok && g_waterRiverFlowTex != NULL)
        {
            D3D11_TEXTURE2D_DESC fd = {};
            g_waterRiverFlowTex->GetDesc(&fd);
            fd.Usage = D3D11_USAGE_STAGING;
            fd.BindFlags = 0;
            fd.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
            dev->CreateTexture2D(&fd, NULL, &g_r3FlowMapStage);   // optional: only the statistics line needs it
        }
    }
    if (ok)
    {
        D3D11_BUFFER_DESC cd = {};
        cd.ByteWidth = R3_CB_FLOATS * 4;
        cd.Usage = D3D11_USAGE_DEFAULT;
        cd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
        D3D11_SAMPLER_DESC sm = {};
        sm.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
        sm.AddressU = sm.AddressV = sm.AddressW = D3D11_TEXTURE_ADDRESS_WRAP;
        sm.MaxLOD = D3D11_FLOAT32_MAX;
        ok = SUCCEEDED(dev->CreateBuffer(&cd, NULL, &g_river3Cb)) && SUCCEEDED(dev->CreateSamplerState(&sm, &g_r3Smp));
    }
    if (ok)
    {
        // typed UAV loads of R32_FLOAT (the pressure) are required by D3D11 hardware; check anyway
        D3D11_FEATURE_DATA_FORMAT_SUPPORT2 fs = { DXGI_FORMAT_R32_FLOAT, 0 };
        if (FAILED(dev->CheckFeatureSupport(D3D11_FEATURE_FORMAT_SUPPORT2, &fs, sizeof(fs))) ||
            !(fs.OutFormatSupport2 & D3D11_FORMAT_SUPPORT2_UAV_TYPED_LOAD))
        {
            log_core("mgsvcs_core: river v3 needs typed UAV loads of R32_FLOAT (not supported)");
            ok = 0;
        }
    }
    if (!ok)
    {
        g_river3Failed = 1;
        log_core("mgsvcs_core: river v3 setup failed (rivers stay as v2)");
        return 0;
    }
    g_river3Ready = 1;
    log_core("mgsvcs_core: river v3 ready (terrain bed, flow solver, domain shader)");
    return 1;
}

static void river3_fill_constants(float c[R3_CB_FLOATS], int gsColour, int diag)
{
    memset(c, 0, R3_CB_FLOATS * sizeof(float));
    c[0] = 0.5f;
    c[1] = 9.81f;
    c[2] = g_river3MinDepth;
    c[3] = (float)gsColour;
    c[4] = g_river3Omega;
    c[5] = g_river3Kappa;
    c[6] = (float)g_river3Layer;
    c[7] = (float)g_river3Scroll;
    c[8] = g_river3ObsMin;
    c[9] = g_river3ObsTop;
    c[10] = g_river3Bern;
    c[11] = g_river3Bank;
    c[12] = g_river3Wake;
    c[13] = g_river3Cap;
    c[14] = g_river3Persist;
    c[15] = (float)diag;
    c[16] = (float)g_river3SurfaceValid;
    c[17] = g_river3Chop;
    c[18] = (float)g_river3Debug;
    c[19] = (float)fmod(g_river3Time, 4096.0);   // the scroll filter timestamps with it (wraps at 4096)
    c[20] = (float)(g_river3FrameNo & 0xffffff);
    c[21] = g_river3Dt;
    c[22] = g_river3Disp;
    c[23] = g_river3Speed;
    c[24] = g_river3Smooth;
    c[25] = g_river3FoamDecay;
    c[26] = g_river3FoamSource;
    c[27] = g_r3FoamCs != NULL ? g_river3Foam : 0.0f;   // 0 = the overlay draws no foam
    c[28] = g_river3FoamShore;
    c[29] = g_river3Streaks;
    c[30] = g_river3FlowFollow;
    c[31] = g_river3Slope;
    c[32] = g_river3WaveSource;
    c[33] = g_river3WaveDamp;
    c[34] = 1.0f;       // wave speed scale
    c[35] = 0.25f;      // height relaxation (1/s)
}

// Constants for the flow-map pass and the domain shader (outside river3_frame): same layout, refreshed per river frame.
static ID3D11Buffer* river3_cb(void)
{
    return g_river3Ready ? g_river3Cb : NULL;
}

static ID3D11UnorderedAccessView* river3_scroll_uav(void)
{
    return (g_river3Ready && g_river3 && g_river3Scroll) ? g_river3ScrollU : NULL;
}

// SRVs the domain shader reads (t0 river map is bound by the caller): flow, bed, geometry.
static void river3_ds_srvs(ID3D11ShaderResourceView* out[3])
{
    out[0] = g_r3Flow.s;
    out[1] = g_r3Bed.s;
    out[2] = g_r3Geom.s;
}

// One frame of the steady flow. Called with g_waterLock held, at the first main-pass river draw, before Fox's river
// meshes. vsScene = Fox's cVSScene (b2) of that draw, depth = its PS t13. Returns 1 when the solution is usable.
static int river3_frame(ID3D11DeviceContext* ctx, ID3D11Device* dev, ID3D11Buffer* vsScene, ID3D11ShaderResourceView* depth)
{
    double now = water_now();
    if (!g_river3 || g_river3Failed || vsScene == NULL || depth == NULL || g_waterRiverFlowSrv == NULL)
    {
        g_river3SurfaceValid = 0;
        return 0;
    }
    if (!g_river3TerrainSeen)
    {
        if ((now - g_river3WaitLogT) > 10.0)
        {
            g_river3WaitLogT = now;
            log_core("mgsvcs_core: river v3 waiting for a terrain draw (VS d5c4/71a3/63e7 not seen yet)");
        }
        g_river3SurfaceValid = 0;
        return 0;
    }
    if (!river3_prepare_locked(dev))
    {
        g_river3SurfaceValid = 0;
        return 0;
    }
    double sim = water_sim_now();
    if (g_waterPaused)
    {
        return g_river3SurfaceValid;   // frozen game: keep the last solution
    }
    float dt = g_river3LastSim < 0.0 ? 0.016f : (float)(sim - g_river3LastSim);
    dt = dt < 0.0f ? 0.0f : (dt > 0.1f ? 0.1f : dt);
    g_river3LastSim = sim;
    g_river3Dt = dt;
    g_river3Time = sim;
    g_river3FrameNo++;
    InterlockedIncrement(&g_river3Frames5s);
    int diag = g_river3DiagPending == 0 && (now - g_river3DiagT) > 5.0;

    D3D11_TEXTURE2D_DESC dd = {};
    {
        ID3D11Resource* r = NULL;
        depth->GetResource(&r);
        if (r != NULL)
        {
            static_cast<ID3D11Texture2D*>(r)->GetDesc(&dd);
            r->Release();
        }
    }
    if (dd.Width == 0 || dd.Height == 0)
    {
        return g_river3SurfaceValid;
    }

    // save what we touch
    ID3D11ComputeShader* oCs = NULL;
    ID3D11Buffer* oCb[4] = { NULL, NULL, NULL, NULL };   // b2, b6, b7, b8
    ID3D11ShaderResourceView* oSrv[6] = {};
    ID3D11SamplerState* oSmp = NULL;
    ID3D11UnorderedAccessView* oUav[8] = {};
    ctx->CSGetShader(&oCs, NULL, NULL);
    ctx->CSGetConstantBuffers(2, 1, &oCb[0]);
    ctx->CSGetConstantBuffers(6, 1, &oCb[1]);
    ctx->CSGetConstantBuffers(7, 1, &oCb[2]);
    ctx->CSGetConstantBuffers(8, 1, &oCb[3]);
    ctx->CSGetShaderResources(0, 6, oSrv);
    ctx->CSGetSamplers(4, 1, &oSmp);
    ctx->CSGetUnorderedAccessViews(0, 8, oUav);

    float c[R3_CB_FLOATS];
    river3_fill_constants(c, 0, diag);
    ctx->UpdateSubresource(g_river3Cb, 0, NULL, c, 0, 0);
    ctx->CSSetConstantBuffers(2, 1, &vsScene);
    ctx->CSSetConstantBuffers(6, 1, &g_river3ObjCb);
    ctx->CSSetConstantBuffers(7, 1, &g_river3MatCb);
    ctx->CSSetConstantBuffers(8, 1, &g_river3Cb);
    ctx->CSSetSamplers(4, 1, &g_r3Smp);
    if (diag)
    {
        // zero the log counters (elements 8..31) before this frame accumulates them
        int zero[24] = {};
        D3D11_BOX box = { 8 * 4, 0, 0, 32 * 4, 1, 1 };
        ctx->UpdateSubresource(g_r3Centre, 0, &box, zero, 0, 0);
    }
    ID3D11ShaderResourceView* nullSrv[6] = {};
    ID3D11UnorderedAccessView* nullUav[8] = {};
    auto setSrv = [&](ID3D11ShaderResourceView* t0, ID3D11ShaderResourceView* t1, ID3D11ShaderResourceView* t2,
        ID3D11ShaderResourceView* t3, int terrain)
    {
        ID3D11ShaderResourceView* s[6] = { t0, t1, t2, t3, terrain ? g_river3TileSrv : NULL, terrain ? g_river3AtlasSrv : NULL };
        ctx->CSSetShaderResources(0, 6, s);
    };
    auto setUav = [&](ID3D11UnorderedAccessView* u0, ID3D11UnorderedAccessView* u1, ID3D11UnorderedAccessView* u2,
        ID3D11UnorderedAccessView* u3, ID3D11UnorderedAccessView* u4, ID3D11UnorderedAccessView* u5,
        ID3D11UnorderedAccessView* u6, ID3D11UnorderedAccessView* u7)
    {
        ID3D11UnorderedAccessView* u[8] = { u0, u1, u2, u3, u4, u5, u6, u7 };
        ctx->CSSetUnorderedAccessViews(0, 8, u, NULL);
    };
    auto clear = [&]()
    {
        ctx->CSSetUnorderedAccessViews(0, 8, nullUav, NULL);
        ctx->CSSetShaderResources(0, 6, nullSrv);
    };
    const UINT g256 = R3_N / 8;
    // 0) Fox's scroll rate per material: fold last frame's observations of the flow pass into the filtered velocity
    if (g_river3Scroll)
    {
        setUav(g_river3ScrollU, NULL, NULL, NULL, NULL, NULL, NULL, NULL);
        ctx->CSSetShader(g_r3ScrollCs, NULL, 0);
        ctx->Dispatch(1, 1, 1);
        clear();
    }
    // 1) obstacles: Fox's depth above the terrain heightmap, near the river surface
    setSrv(g_waterRiverFlowSrv, depth, NULL, NULL, 1);
    setUav(NULL, g_r3Obs.u, NULL, NULL, NULL, NULL, g_r3CentreU, NULL);
    ctx->CSSetShader(g_r3Cs[R3_OBS], NULL, 0);
    ctx->Dispatch((dd.Width / 2 + 7) / 8, (dd.Height / 2 + 7) / 8, 1);
    if (diag)
    {
        ctx->CSSetShader(g_r3Cs[R3_CHECK], NULL, 0);
        ctx->Dispatch((dd.Width / 4 + 7) / 8, (dd.Height / 4 + 7) / 8, 1);
    }
    clear();
    // 2) geometry: bed, persistent obstacles, depth, kinds, authored flow
    setSrv(g_waterRiverFlowSrv, NULL, NULL, NULL, 1);
    setUav(g_r3Bed.u, g_r3Obs.u, g_r3Geom.u, g_r3P.u, NULL, g_r3ObsStateU, g_r3CentreU, NULL);
    ctx->CSSetShader(g_r3Cs[R3_PREP], NULL, 0);
    ctx->Dispatch(g256, g256, 1);
    clear();
    setUav(NULL, NULL, NULL, NULL, NULL, NULL, g_r3CentreU, NULL);
    ctx->CSSetShader(g_r3Cs[R3_CENTRE], NULL, 0);
    ctx->Dispatch(1, 1, 1);
    clear();
    // 3) divergence of the authored discharge
    setSrv(NULL, NULL, g_r3Geom.s, NULL, 0);
    setUav(NULL, NULL, NULL, NULL, g_r3Rhs.u, NULL, NULL, NULL);
    ctx->CSSetShader(g_r3Cs[R3_DIV], NULL, 0);
    ctx->Dispatch(g256, g256, 1);
    clear();
    // 4) red-black SOR sweeps on the pressure (warm start: p persists)
    setSrv(NULL, NULL, NULL, g_r3Rhs.s, 0);
    setUav(NULL, NULL, NULL, g_r3P.u, NULL, NULL, NULL, NULL);
    ctx->CSSetShader(g_r3Cs[R3_GS], NULL, 0);
    for (int it = 0; it < g_river3Iter; ++it)
    {
        for (int col = 0; col < 2; ++col)
        {
            river3_fill_constants(c, col, 0);
            ctx->UpdateSubresource(g_river3Cb, 0, NULL, c, 0, 0);
            ctx->Dispatch(g256, g256, 1);
        }
    }
    clear();
    // 5) velocity, Froude, Bernoulli
    g_river3SurfaceValid = 1;
    river3_fill_constants(c, 0, 0);
    ctx->UpdateSubresource(g_river3Cb, 0, NULL, c, 0, 0);
    setSrv(NULL, NULL, g_r3Geom.s, NULL, 0);
    setUav(NULL, NULL, NULL, g_r3P.u, NULL, NULL, NULL, g_r3Flow.u);
    ctx->CSSetShader(g_r3Cs[R3_VEL], NULL, 0);
    ctx->Dispatch(g256, g256, 1);
    clear();
    // 6) foam: last frame's foam carried by the new flow, decayed, plus this frame's sources (rocks, rapids, shore)
    if (g_r3FoamCs != NULL && g_river3Foam > 0.0f)
    {
        int prev = g_r3FoamCur, next = 1 - g_r3FoamCur;
        ID3D11ShaderResourceView* nullS2 = NULL;
        ID3D11ShaderResourceView* in[2] = { g_r3Flow.s, g_r3Foam[prev].s };   // t6 flow, t7 previous foam
        ID3D11ShaderResourceView* nullS67[2] = { NULL, NULL };
        ctx->CSSetShaderResources(2, 1, &g_r3Geom.s);
        ctx->CSSetShaderResources(6, 2, in);
        ctx->CSSetUnorderedAccessViews(0, 1, &g_r3Foam[next].u, NULL);
        ctx->CSSetShader(g_r3FoamCs, NULL, 0);
        ctx->Dispatch(g256, g256, 1);
        ctx->CSSetUnorderedAccessViews(0, 1, nullUav, NULL);
        ctx->CSSetShaderResources(2, 1, &nullS2);
        ctx->CSSetShaderResources(6, 2, nullS67);
        g_r3FoamCur = next;
    }
    // 7) waves: last frame's height field carried by the flow, damped, driven by bodies entering / leaving cells (only the surface
    //    shader draws it, so skip it when that is off)
    if (g_r3WaveCs != NULL && g_river3Surface && g_river3Slope > 0.0f && dt > 0.0f)
    {
        int prev = g_r3WaveCur, next = 1 - g_r3WaveCur;
        ID3D11ShaderResourceView* nullS2 = NULL;
        ID3D11ShaderResourceView* in[2] = { g_r3Flow.s, g_r3Wave[prev].s };   // t6 flow, t7 previous waves
        ID3D11ShaderResourceView* nullS67[2] = { NULL, NULL };
        ID3D11UnorderedAccessView* wu[2] = { g_r3Wave[next].u, g_r3ObsStateU };   // u0 waves, u1 obstacle state
        ctx->CSSetShaderResources(2, 1, &g_r3Geom.s);
        ctx->CSSetShaderResources(6, 2, in);
        ctx->CSSetUnorderedAccessViews(0, 2, wu, NULL);
        ctx->CSSetShader(g_r3WaveCs, NULL, 0);
        ctx->Dispatch(g256, g256, 1);
        ctx->CSSetUnorderedAccessViews(0, 8, nullUav, NULL);
        ctx->CSSetShaderResources(2, 1, &nullS2);
        ctx->CSSetShaderResources(6, 2, nullS67);
        g_r3WaveCur = next;
    }
    if (diag)
    {
        ctx->CopyResource(g_r3CentreStage, g_r3Centre);
        ctx->CopyResource(g_r3ScrollStage, g_r3Scroll);
        if (g_r3FlowMapStage != NULL && g_waterRiverFlowTex != NULL)
        {
            ctx->CopyResource(g_r3FlowMapStage, g_waterRiverFlowTex);
        }
        g_river3DiagT = now;
        InterlockedExchange(&g_river3DiagPending, 1);
    }

    // restore
    ctx->CSSetShader(oCs, NULL, 0);
    ctx->CSSetConstantBuffers(2, 1, &oCb[0]);
    ctx->CSSetConstantBuffers(6, 1, &oCb[1]);
    ctx->CSSetConstantBuffers(7, 1, &oCb[2]);
    ctx->CSSetConstantBuffers(8, 1, &oCb[3]);
    ctx->CSSetShaderResources(0, 6, oSrv);
    ctx->CSSetSamplers(4, 1, &oSmp);
    ctx->CSSetUnorderedAccessViews(0, 8, oUav, NULL);
    gi_release((IUnknown**)&oCs);
    gi_release((IUnknown**)&oSmp);
    for (int i = 0; i < 4; ++i)
    {
        gi_release((IUnknown**)&oCb[i]);
    }
    for (int i = 0; i < 6; ++i)
    {
        gi_release((IUnknown**)&oSrv[i]);
    }
    for (int i = 0; i < 8; ++i)
    {
        gi_release((IUnknown**)&oUav[i]);
    }
    return 1;
}

// Second pass over Fox's river surface with our pixel shader (river3_overlay_ps.hlsl): foam lace and streaks (the look) or
// a debug view of the solution. The same mesh, drawn untessellated after Fox's own draw (blend and depth state are Fox's: premultiplied, depth tested, no depth write). The caller has
// already restored the hull / domain stage. Reads the solution per pixel, so it does not depend on how coarse Fox's
// polygons are.
// River v3 changes the water itself (flow-following ripples, deformation, foam) through our port of Fox's river pixel shader
static int river3_surface_active(void)
{
    return g_river3Surface && g_river3SurfacePs != NULL && river3_surface_ready();
}

// Fox's river surface draw (the main view, PS ac5c) with our port of its pixel shader: same mesh, same state, v3 textures + b8 added.
static void river3_surface_draw(ID3D11DeviceContext* ctx, CsDrawFn issue, void* fn, UINT a, UINT b, INT c)
{
    ID3D11PixelShader* oPs = NULL;
    ID3D11ShaderResourceView* oSrv[5] = { NULL, NULL, NULL, NULL, NULL };
    ID3D11Buffer* oCb8 = NULL;
    ctx->PSGetShader(&oPs, NULL, NULL);
    ctx->PSGetShaderResources(16, 5, oSrv);
    ctx->PSGetConstantBuffers(8, 1, &oCb8);
    ID3D11ShaderResourceView* srv[5] = { g_r3Flow.s, g_r3Bed.s, g_r3Geom.s, g_r3Foam[g_r3FoamCur].s, g_r3Wave[g_r3WaveCur].s };
    g_origPSSet(ctx, g_river3SurfacePs, NULL, 0);
    ctx->PSSetShaderResources(16, 5, srv);
    ctx->PSSetConstantBuffers(8, 1, &g_river3Cb);
    issue(ctx, fn, a, b, c);
    g_origPSSet(ctx, oPs, NULL, 0);
    ctx->PSSetShaderResources(16, 5, oSrv);
    ctx->PSSetConstantBuffers(8, 1, &oCb8);
    gi_release((IUnknown**)&oPs);
    gi_release((IUnknown**)&oCb8);
    for (int i = 0; i < 5; ++i)
    {
        gi_release((IUnknown**)&oSrv[i]);
    }
}

static void river3_overlay_draw(ID3D11DeviceContext* ctx, CsDrawFn issue, void* fn, UINT a, UINT b, INT c)
{
    // the foam / streak look: drawn by the surface shader when that is active, otherwise by this second pass
    int look = g_river3Debug == 0 && g_river3Foam > 0.0f && g_r3FoamCs != NULL && !river3_surface_active();
    if ((g_river3Debug <= 0 && !look) || g_river3OverlayPs == NULL || !river3_surface_ready() || g_origPSSet == NULL)
    {
        return;
    }
    ID3D11PixelShader* oPs = NULL;
    ID3D11ShaderResourceView* oSrv[4] = { NULL, NULL, NULL, NULL };
    ID3D11Buffer* oCb8 = NULL;
    ctx->PSGetShader(&oPs, NULL, NULL);
    ctx->PSGetShaderResources(16, 4, oSrv);
    ctx->PSGetConstantBuffers(8, 1, &oCb8);
    ID3D11ShaderResourceView* srv[4] = { g_r3Flow.s, g_r3Bed.s, g_r3Geom.s, g_r3Foam[g_r3FoamCur].s };
    g_origPSSet(ctx, g_river3OverlayPs, NULL, 0);
    ctx->PSSetShaderResources(16, 4, srv);
    ctx->PSSetConstantBuffers(8, 1, &g_river3Cb);
    issue(ctx, fn, a, b, c);
    g_origPSSet(ctx, oPs, NULL, 0);
    ctx->PSSetShaderResources(16, 4, oSrv);
    ctx->PSSetConstantBuffers(8, 1, &oCb8);
    gi_release((IUnknown**)&oPs);
    gi_release((IUnknown**)&oCb8);
    for (int i = 0; i < 4; ++i)
    {
        gi_release((IUnknown**)&oSrv[i]);
    }
}

// Constants for the domain shader / flow pass between frames (same buffer, flags current).
static void river3_refresh_cb(ID3D11DeviceContext* ctx)
{
    if (!g_river3Ready)
    {
        return;
    }
    float c[R3_CB_FLOATS];
    river3_fill_constants(c, 0, 0);
    ctx->UpdateSubresource(g_river3Cb, 0, NULL, c, 0, 0);
}

// Reads the log counters and the scroll history copied by river3_frame (immediate context only, > 0.5 s later so
// the GPU is done); called from water_try_dump_after_execute.
static void river3_poll(ID3D11DeviceContext* ctx)
{
    if (g_river3DiagPending == 0 || ctx == NULL || ctx->GetType() != D3D11_DEVICE_CONTEXT_IMMEDIATE ||
        (water_now() - g_river3DiagT) < 0.5)
    {
        return;
    }
    if (InterlockedCompareExchange(&g_river3DiagPending, 2, 1) != 1)
    {
        return;
    }
    D3D11_MAPPED_SUBRESOURCE m = {};
    char line[400];
    if (SUCCEEDED(ctx->Map(g_r3CentreStage, 0, D3D11_MAP_READ, 0, &m)))
    {
        const int* v = (const int*)m.pData;
        double tested = v[8] > 0 ? (double)v[8] : 1.0;
        sprintf_s(line, sizeof(line), "mgsvcs_core: river v3 (5 s): %ld frames; terrain check %d depth px: %.1f %% within 10 cm, %.1f %% within 50 cm "
            "(expect >= 80 / 90); cells: river %d, water %d, obstacle %d, bank %d; depth px: props %d, terrain %d",
            g_river3Frames5s, v[8], 100.0 * v[9] / tested, 100.0 * v[10] / tested, v[16], v[13], v[14], v[15], v[11], v[12]);
        log_core(line);
        g_river3Frames5s = 0;
        ctx->Unmap(g_r3CentreStage, 0);
    }
    if (SUCCEEDED(ctx->Map(g_r3ScrollStage, 0, D3D11_MAP_READ, 0, &m)))
    {
        const unsigned* u = (const unsigned*)m.pData;
        for (int s = 0; s < 64; ++s)
        {
            const unsigned* r = u + s * R3_SCROLL_SLOT;
            if (r[19] == 0)
            {
                continue;
            }
            float f[8];
            memcpy(f, r + 12, 6 * sizeof(float));
            memcpy(f + 6, r + 26, 2 * sizeof(float));
            sprintf_s(line, sizeof(line), "mgsvcs_core: river v3 scroll slot %d: filtered uv velocity layer0 (%.5f, %.5f) layer1 (%.5f, %.5f) per s, "
                "uv scales (%.3f, %.3f), %u observations, last raw layer0 (%.5f, %.5f) (tick noise), %u pixel hits", s, f[0], f[1], f[2], f[3],
                f[4], f[5], r[18], f[6], f[7], r[19]);
            log_core(line);
        }
        ctx->Unmap(g_r3ScrollStage, 0);
    }
    if (g_r3FlowMapStage != NULL && SUCCEEDED(ctx->Map(g_r3FlowMapStage, 0, D3D11_MAP_READ, 0, &m)))
    {
        // world flow in the river map (what the solver, the caustics and the v2 field read): speed statistics
        static float sp[256 * 256];
        int n = 0, still = 0;
        double sx = 0.0, sz = 0.0, sum = 0.0;
        float mx = 0.0f;
        for (int y = 0; y < 256; ++y)
        {
            const float* row = (const float*)((const char*)m.pData + (size_t)y * m.RowPitch);
            for (int x = 0; x < 256; ++x)
            {
                const float* t = row + x * 4;
                if (t[2] == 0.0f)
                {
                    continue;
                }
                float v = sqrtf(t[0] * t[0] + t[1] * t[1]);
                sp[n++] = v;
                sx += t[0];
                sz += t[1];
                sum += v;
                still += v < 0.02f;
                mx = v > mx ? v : mx;
            }
        }
        ctx->Unmap(g_r3FlowMapStage, 0);
        if (n > 0)
        {
            // p50 / p95 by partial selection: a histogram is enough for a log line
            int hist[64] = {};
            for (int i = 0; i < n; ++i)
            {
                int bin = (int)(sp[i] / 0.05f);
                hist[bin > 63 ? 63 : bin]++;
            }
            int acc = 0;
            float p50 = 0.0f, p95 = 0.0f;
            for (int bin = 0; bin < 64; ++bin)
            {
                acc += hist[bin];
                if (p50 == 0.0f && acc * 2 >= n) p50 = (bin + 1) * 0.05f;
                if (p95 == 0.0f && acc * 20 >= n * 19) p95 = (bin + 1) * 0.05f;
            }
            sprintf_s(line, sizeof(line), "mgsvcs_core: river v3 flow map: %d river texels, speed mean %.3f m/s (p50 <= %.2f, p95 <= %.2f, max %.2f), "
                "%d%% nearly still, mean direction (%.3f, %.3f) m/s", n, sum / n, p50, p95, mx, still * 100 / n, sx / n, sz / n);
            log_core(line);
        }
    }
    InterlockedExchange(&g_river3DiagPending, 0);
}

// [water] river3_* keys (called first from water_ini_line: "enable" etc. would otherwise be matched by the older keys).
static int river3_ini_line(const char* line, const char* val)
{
    if (strstr(line, "river3_") == NULL)
    {
        return 0;
    }
    if (strstr(line, "river3_enable")) g_river3 = atoi(val) != 0;
    else if (strstr(line, "river3_iterations")) { int n = atoi(val); g_river3Iter = n < 1 ? 1 : (n > 64 ? 64 : n); }
    else if (strstr(line, "river3_omega")) g_river3Omega = water_clampf(val, 1.0f, 1.95f);
    else if (strstr(line, "river3_leak")) g_river3Kappa = water_clampf(val, 0.0005f, 0.1f);
    else if (strstr(line, "river3_min_depth")) g_river3MinDepth = water_clampf(val, 0.03f, 0.5f);
    else if (strstr(line, "river3_obstacle_min")) g_river3ObsMin = water_clampf(val, 0.1f, 2.0f);
    else if (strstr(line, "river3_obstacle_top")) g_river3ObsTop = water_clampf(val, 0.5f, 6.0f);
    else if (strstr(line, "river3_bernoulli")) g_river3Bern = water_clampf(val, 0.0f, 20.0f);
    else if (strstr(line, "river3_bank_taper")) g_river3Bank = water_clampf(val, 0.0f, 1.0f);
    else if (strstr(line, "river3_wake")) g_river3Wake = water_clampf(val, 0.0f, 1.0f);
    else if (strstr(line, "river3_speed_cap")) g_river3Cap = water_clampf(val, 0.5f, 10.0f);
    else if (strstr(line, "river3_persistence")) g_river3Persist = water_clampf(val, 60.0f, 100000.0f);
    else if (strstr(line, "river3_chop")) g_river3Chop = water_clampf(val, 0.0f, 0.6f);
    else if (strstr(line, "river3_displacement")) g_river3Disp = water_clampf(val, 0.0f, 3.0f);
    else if (strstr(line, "river3_flow_speed")) g_river3Speed = water_clampf(val, 0.0f, 4.0f);
    else if (strstr(line, "river3_flow_layer")) { int n = atoi(val); g_river3Layer = n < 0 ? 0 : (n > 2 ? 2 : n); }
    else if (strstr(line, "river3_scroll")) g_river3Scroll = atoi(val) != 0;
    else if (strstr(line, "river3_flow_smooth")) g_river3Smooth = water_clampf(val, 0.1f, 10.0f);
    else if (strstr(line, "river3_foam_decay")) g_river3FoamDecay = water_clampf(val, 0.5f, 20.0f);
    else if (strstr(line, "river3_foam_source")) g_river3FoamSource = water_clampf(val, 0.0f, 4.0f);
    else if (strstr(line, "river3_foam_shore")) g_river3FoamShore = water_clampf(val, 0.0f, 1.0f);
    else if (strstr(line, "river3_foam")) g_river3Foam = water_clampf(val, 0.0f, 1.0f);
    else if (strstr(line, "river3_streaks")) g_river3Streaks = water_clampf(val, 0.0f, 1.0f);
    else if (strstr(line, "river3_surface")) g_river3Surface = atoi(val) != 0;
    else if (strstr(line, "river3_flow_follow")) g_river3FlowFollow = water_clampf(val, 0.0f, 1.0f);
    else if (strstr(line, "river3_slope")) g_river3Slope = water_clampf(val, 0.0f, 12.0f);
    else if (strstr(line, "river3_wave_source")) g_river3WaveSource = water_clampf(val, 0.0f, 0.12f);
    else if (strstr(line, "river3_wave_damp")) g_river3WaveDamp = water_clampf(val, 0.1f, 4.0f);
    else if (strstr(line, "river3_debug")) { int n = atoi(val); g_river3Debug = n < 0 ? 0 : (n > 12 ? 12 : n); }   // 1-6 and 12 views, 7-11 developer tests
    return 1;
}
