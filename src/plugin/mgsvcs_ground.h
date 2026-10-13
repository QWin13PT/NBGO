// MGSV-CS footprints and tracks (ADR-0043). Included once in mgsvcs_core.cpp right after mgsvcs_water.h (same
// translation unit: uses log_core, water_now, water_compile_entry (bytecode cache), g_inCreateMagenta, t_lastPs*).
//
// Per frame, at Fox's camera-velocity draw (MotionBlurCameraVelocity_ps, the G-buffer is complete and every moving
// pixel is marked, nothing is lit yet; FINDINGS "Ground recon"):
//   reset (texels that left the window) -> contact (ground heights + presses) -> cell bookkeeping -> decal into
//   G-buffer RT0 / RT1 (copies taken first). Fox's draw then runs with its own state restored.
// The G-buffer render targets are picked up at Fox's terrain draws (NewTerrain_PackedMaterial[_Near]_ps).
// Everything is optional: any failure leaves Fox's frame untouched and is logged once.

#define GROUND_GN 2048

// menu helpers (mgsvcs_menu.h, included after this file)
static void menu_reset_button(const char* section);
static void menu_about(const char* what, const char* gain);
static void menu_off_note(const char* ini_line);
static void menu_help(const char* text);
#define GROUND_TN (GROUND_GN / 16)

// ---- settings ([ground])
static int g_groundEnable = 1;        // arms the hooks (restart); the menu switch below turns the effect on / off live
static int g_groundOn = 1;            // footprints drawn and recorded
static float g_gCell = 0.025f;        // m per contact cell (2048 cells: 51 m window round the camera)
static float g_gRange = 20.0f;        // m from the camera where contacts are recorded and prints drawn
static float g_gContactH = 0.10f;     // m: moving surfaces this close above the ground press it
static float g_gBelow = 0.10f;        // m: and down to this far below it (feet slightly in the ground)
static float g_gDepth = 0.03f;        // m: depth of a full print
static float g_gFade = 240.0f;        // s: prints recover with this time constant
static float g_gRim = 0.6f;           // raised rim of pushed-out material (0 = none)
static float g_gBump = 1.0f;          // gain on the print slopes in the normal
static float g_gCompact = 0.85f;      // albedo multiplier at the bottom of a print (compacted, darker)
static int g_gSteps = 6;              // parallax steps (0 = normals only)
static int g_gDebug = 0;              // 0 look, 1 prints red, 2 contact map (blue free, green moving), 3 ground test
static int g_gTest = 0;               // deformable ground: 0 softness per G-buffer material index, 1 any static surface
static float g_gBlockH = 0.6f;        // m: moving things below this height keep a cell from counting as "seen free"
// [ground] softness = index:value,... (g_gTest 0). Terrain writes the index of its dominant layer (FINDINGS "Terrain
// layers", Afghanistan + Africa atlases): 20 sand / dusty dirt, 21 soil / earth (Africa: nearly every soil, mud too),
// 19 bare rock / stones / gravel, 42 grass; 25 seen on ground, role unknown. Every other index: no prints.
static float g_gSoftSand = 1.0f;      // 20
static float g_gSoftSoil = 0.8f;      // 21
static float g_gSoftRock = 0.1f;      // 19
static float g_gSoftGrass = 0.4f;     // 42
static float g_gSoftOther = 0.5f;     // 25
static float g_gSoftExtra[256] = {};  // further indices from the INI list (0 = none)
static float g_gSoftRoad = 0.0f;      // softness where Fox painted a terrain decal (roads, paths, pads: amendment 2)

// ---- Fox shaders we key on
static const uint64_t kGroundCamVelPs = 0x6c3754e98c3381c0ull;               // MotionBlurCameraVelocity_ps
static const uint64_t kGroundTerrainPs[2] = { 0x4ee9adc038d68116ull, 0xb712a123bdfffa62ull };   // NewTerrain_PackedMaterial[_Near]_ps
static ID3D11PixelShader* g_gCamVelPs = NULL;
// Fox's terrain decal families (roads, paths, rock strata; FINDINGS "Road decals"): replayed into the road mask
static const uint64_t kGroundDecalPs[3] = { 0xc0083949156c6f00ull, 0x375663097f33f17bull, 0xf35dbee02ba20683ull };
#define GROUND_DECAL_SLOTS 12
static ID3D11PixelShader* g_gDecalPs[GROUND_DECAL_SLOTS] = {};
#define GROUND_TERRAIN_SLOTS 8
static ID3D11PixelShader* g_gTerrainPs[GROUND_TERRAIN_SLOTS] = {};   // every instance Fox creates of the two terrain PS
static volatile LONG g_gGbufDraws = 0;                               // terrain draws seen (log)

// ---- state
static SRWLOCK g_groundLock = SRWLOCK_INIT;
static ID3D11RenderTargetView* g_gRtv[3] = { NULL, NULL, NULL };   // Fox's G-buffer RT0..2, refreshed at terrain draws
struct GroundTex
{
    ID3D11Texture2D* t;
    ID3D11ShaderResourceView* s;
    ID3D11UnorderedAccessView* u;
};
static GroundTex g_gGround = {}, g_gPrint = {}, g_gMeta = {}, g_gPrintF = {}, g_gTiles = {};
static ID3D11Texture2D* g_gAlbCopy = NULL;
static ID3D11ShaderResourceView* g_gAlbCopyS = NULL;
static ID3D11Texture2D* g_gNrmCopy = NULL;
static ID3D11ShaderResourceView* g_gNrmCopyS = NULL;
static ID3D11ShaderResourceView* g_gMatS = NULL;        // SRV on Fox's RT2 (material index), ground test 1
static ID3D11Resource* g_gMatRes = NULL;
static ID3D11Resource* g_gDepthRes = NULL;             // the depth the two views below were made on
static ID3D11ShaderResourceView* g_gDepthS = NULL;
static ID3D11ShaderResourceView* g_gStencilS = NULL;
static ID3D11Buffer* g_gScene = NULL;                  // copy of Fox's cPSScene (480 B)
static ID3D11Buffer* g_gCb = NULL;                     // cGround (b12)
static ID3D11ComputeShader* g_gCs[3] = { NULL, NULL, NULL };   // reset, contact, cell
static ID3D11VertexShader* g_gVs = NULL;
static ID3D11PixelShader* g_gPs = NULL;
static ID3D11SamplerState* g_gSmp[2] = { NULL, NULL };
static ID3D11RasterizerState* g_gRs = NULL;
// road mask: alpha = max over Fox's terrain decals of their opacity this frame (RGBA8, screen size)
static ID3D11Texture2D* g_gRoadTex = NULL;
static ID3D11RenderTargetView* g_gRoadRtv = NULL;
static ID3D11ShaderResourceView* g_gRoadSrv = NULL;
static ID3D11BlendState* g_gRoadBlend = NULL;
static volatile LONG g_gRoadDraws = 0;       // decal replays since the last footprint frame
static volatile LONG g_gRoadNeedClear = 1;   // the mask holds stale content
struct GroundDssClone
{
    ID3D11DepthStencilState* fox;
    ID3D11DepthStencilState* ours;
};
static GroundDssClone g_gDss[16] = {};
static int g_gReady = 0;
static int g_gFailed = 0;
static double g_gLastT = -1.0;
static LONG g_gFrames = 0;
static double g_gLogT = -100.0;
static int g_gLoggedFirst = 0;
static int g_gWarnedNoRtv = 0;

struct GroundParams
{
    float g0[4], g1[4], g2[4], g3[4], g4[4], g5[4];
    float soft[256];
};

static void ground_ini_line(const char* line, const char* val)
{
    float f = (float)atof(val);
    int i = atoi(val);
    if (strstr(line, "enable")) g_groundEnable = i != 0;
    else if (strstr(line, "footprints")) g_groundOn = i != 0;
    else if (strstr(line, "cell_size")) g_gCell = f;
    else if (strstr(line, "range")) g_gRange = f;
    else if (strstr(line, "contact_height")) g_gContactH = f;
    else if (strstr(line, "below_ground")) g_gBelow = f;
    else if (strstr(line, "print_depth")) g_gDepth = f;
    else if (strstr(line, "recover_seconds")) g_gFade = f;
    else if (strstr(line, "rim")) g_gRim = f;
    else if (strstr(line, "bump")) g_gBump = f;
    else if (strstr(line, "compact")) g_gCompact = f;
    else if (strstr(line, "parallax_steps")) g_gSteps = i;
    else if (strstr(line, "debug")) g_gDebug = i;
    else if (strstr(line, "ground_test")) g_gTest = i;
    else if (strstr(line, "block_height")) g_gBlockH = f;
    else if (strstr(line, "softness"))
    {
        // index:value pairs; the five known indices go to their sliders, the rest to the extra table
        const char* p = val;
        while (*p)
        {
            while (*p == ' ' || *p == ',' || *p == '	') ++p;
            if (*p < '0' || *p > '9') break;
            int m = atoi(p);
            while (*p >= '0' && *p <= '9') ++p;
            if (*p != ':') break;
            float v = (float)atof(++p);
            while (*p && *p != ',') ++p;
            if (m == 20) g_gSoftSand = v;
            else if (m == 21) g_gSoftSoil = v;
            else if (m == 19) g_gSoftRock = v;
            else if (m == 42) g_gSoftGrass = v;
            else if (m == 25) g_gSoftOther = v;
            else if (m >= 0 && m < 256) g_gSoftExtra[m] = v;
        }
    }
    else if (strstr(line, "soft_sand")) g_gSoftSand = f;
    else if (strstr(line, "soft_soil")) g_gSoftSoil = f;
    else if (strstr(line, "soft_rock")) g_gSoftRock = f;
    else if (strstr(line, "soft_grass")) g_gSoftGrass = f;
    else if (strstr(line, "soft_other")) g_gSoftOther = f;
    else if (strstr(line, "soft_road")) g_gSoftRoad = f;
}

static int ground_armed(void)
{
    return g_groundEnable;
}

// From HookCreatePixelShader (every Fox pixel shader).
static void ground_on_create_ps(ID3D11PixelShader* ps, uint64_t h)
{
    if (!ground_armed() || ps == NULL || g_inCreateMagenta)
    {
        return;
    }
    ID3D11PixelShader** slot = NULL;
    if (h == kGroundCamVelPs)
    {
        slot = g_gCamVelPs == NULL ? &g_gCamVelPs : NULL;
    }
    else if (h == kGroundDecalPs[0] || h == kGroundDecalPs[1] || h == kGroundDecalPs[2])
    {
        for (int i = 0; i < GROUND_DECAL_SLOTS && slot == NULL; ++i)
        {
            if (g_gDecalPs[i] == ps) return;
            if (g_gDecalPs[i] == NULL) slot = &g_gDecalPs[i];
        }
    }
    else if (h == kGroundTerrainPs[0] || h == kGroundTerrainPs[1])
    {
        // Fox may create the same shader more than once (one object per material / device state): keep them all
        for (int i = 0; i < GROUND_TERRAIN_SLOTS && slot == NULL; ++i)
        {
            if (g_gTerrainPs[i] == ps) return;
            if (g_gTerrainPs[i] == NULL) slot = &g_gTerrainPs[i];
        }
    }
    if (slot == NULL)
    {
        return;
    }
    ps->AddRef();
    *slot = ps;
    char line[96];
    sprintf_s(line, sizeof(line), "mgsvcs_core: ground captured PS %016llx", (unsigned long long)h);
    log_core(line);
}

// From the DrawIndexed hook: at Fox's terrain draws the three G-buffer targets are bound; keep them.
static void ground_note_gbuffer(ID3D11DeviceContext* ctx)
{
    if (!ground_armed() || t_lastPsCtx != ctx || t_lastPs == NULL)
    {
        return;
    }
    int terrain = 0;
    for (int i = 0; i < GROUND_TERRAIN_SLOTS && g_gTerrainPs[i] != NULL; ++i)
    {
        terrain |= t_lastPs == g_gTerrainPs[i];
    }
    if (!terrain)
    {
        return;
    }
    InterlockedIncrement(&g_gGbufDraws);
    ID3D11RenderTargetView* rtv[3] = { NULL, NULL, NULL };
    ctx->OMGetRenderTargets(3, rtv, NULL);
    if (rtv[0] != NULL && rtv[1] != NULL && rtv[2] != NULL &&
        (rtv[0] != g_gRtv[0] || rtv[1] != g_gRtv[1] || rtv[2] != g_gRtv[2]))
    {
        AcquireSRWLockExclusive(&g_groundLock);
        for (int i = 0; i < 3; ++i)
        {
            if (g_gRtv[i] != NULL) g_gRtv[i]->Release();
            g_gRtv[i] = rtv[i];
            rtv[i] = NULL;   // reference moves to the global
        }
        ReleaseSRWLockExclusive(&g_groundLock);
    }
    for (int i = 0; i < 3; ++i)
    {
        if (rtv[i] != NULL) rtv[i]->Release();
    }
}

template <typename T>
static void ground_rel(T*& p)
{
    if (p != NULL)
    {
        p->Release();
        p = NULL;
    }
}

// Road mask (amendment 2): Fox paints roads, paths and pads as terrain decals that keep the terrain's material index
// (their RT2 write mask is rg), so the ground test alone calls a road "sand". After each Fox decal draw we draw it once
// more, same state, into our mask with only alpha written as max(mask, decal opacity o0.a). Depth writes are off for
// the replay (a clone of Fox's depth state); everything else is Fox's.
static int ground_is_decal(ID3D11PixelShader* ps)
{
    for (int i = 0; i < GROUND_DECAL_SLOTS && g_gDecalPs[i] != NULL; ++i)
    {
        if (g_gDecalPs[i] == ps) return 1;
    }
    return 0;
}

static ID3D11DepthStencilState* ground_dss_nowrite(ID3D11Device* dev, ID3D11DepthStencilState* fox)
{
    if (fox == NULL)
    {
        return NULL;
    }
    AcquireSRWLockExclusive(&g_groundLock);
    ID3D11DepthStencilState* out = NULL;
    int freeSlot = -1;
    for (int i = 0; i < 16; ++i)
    {
        if (g_gDss[i].fox == fox) { out = g_gDss[i].ours; break; }
        if (g_gDss[i].fox == NULL && freeSlot < 0) freeSlot = i;
    }
    if (out == NULL && freeSlot >= 0)
    {
        D3D11_DEPTH_STENCIL_DESC d = {};
        fox->GetDesc(&d);
        d.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ZERO;
        d.StencilWriteMask = 0;
        if (SUCCEEDED(dev->CreateDepthStencilState(&d, &out)))
        {
            fox->AddRef();
            g_gDss[freeSlot].fox = fox;
            g_gDss[freeSlot].ours = out;
        }
    }
    ReleaseSRWLockExclusive(&g_groundLock);
    return out;
}

// Mask sized like Fox's RT0 (made at the first decal draw, while the decal's targets are bound).
static int ground_road_mask(ID3D11Device* dev, ID3D11RenderTargetView* rt0)
{
    ID3D11Resource* r = NULL;
    rt0->GetResource(&r);
    if (r == NULL)
    {
        return 0;
    }
    D3D11_TEXTURE2D_DESC fd = {};
    static_cast<ID3D11Texture2D*>(r)->GetDesc(&fd);
    r->Release();
    AcquireSRWLockExclusive(&g_groundLock);
    if (g_gRoadTex != NULL)
    {
        D3D11_TEXTURE2D_DESC md = {};
        g_gRoadTex->GetDesc(&md);
        if (md.Width != fd.Width || md.Height != fd.Height)
        {
            ground_rel(g_gRoadSrv);
            ground_rel(g_gRoadRtv);
            ground_rel(g_gRoadTex);
        }
    }
    if (g_gRoadTex == NULL)
    {
        D3D11_TEXTURE2D_DESC d = {};
        d.Width = fd.Width;
        d.Height = fd.Height;
        d.MipLevels = 1;
        d.ArraySize = 1;
        d.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
        d.SampleDesc.Count = 1;
        d.Usage = D3D11_USAGE_DEFAULT;
        d.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
        if (FAILED(dev->CreateTexture2D(&d, NULL, &g_gRoadTex)) || FAILED(dev->CreateRenderTargetView(g_gRoadTex, NULL, &g_gRoadRtv)) ||
            FAILED(dev->CreateShaderResourceView(g_gRoadTex, NULL, &g_gRoadSrv)))
        {
            ground_rel(g_gRoadSrv);
            ground_rel(g_gRoadRtv);
            ground_rel(g_gRoadTex);
        }
        InterlockedExchange(&g_gRoadNeedClear, 1);
    }
    if (g_gRoadBlend == NULL)
    {
        D3D11_BLEND_DESC b = {};
        b.RenderTarget[0].BlendEnable = TRUE;
        b.RenderTarget[0].SrcBlend = D3D11_BLEND_ONE;
        b.RenderTarget[0].DestBlend = D3D11_BLEND_ONE;
        b.RenderTarget[0].BlendOp = D3D11_BLEND_OP_MAX;
        b.RenderTarget[0].SrcBlendAlpha = D3D11_BLEND_ONE;
        b.RenderTarget[0].DestBlendAlpha = D3D11_BLEND_ONE;
        b.RenderTarget[0].BlendOpAlpha = D3D11_BLEND_OP_MAX;
        b.RenderTarget[0].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALPHA;
        dev->CreateBlendState(&b, &g_gRoadBlend);
    }
    int ok = g_gRoadRtv != NULL && g_gRoadBlend != NULL;
    ReleaseSRWLockExclusive(&g_groundLock);
    return ok;
}

// After Fox's own decal draw (DrawIndexed or DrawIndexedInstanced): the same draw into the road mask.
static void ground_decal_replay(ID3D11DeviceContext* ctx, void* fn, int instanced, UINT count, UINT instances, UINT start,
    INT base, UINT startInstance)
{
    if (!ground_armed() || !g_groundOn || fn == NULL || t_lastPsCtx != ctx || t_lastPs == NULL || !ground_is_decal(t_lastPs))
    {
        return;
    }
    ID3D11RenderTargetView* rtv[8] = {};
    ID3D11DepthStencilView* dsv = NULL;
    ctx->OMGetRenderTargets(8, rtv, &dsv);
    ID3D11Device* dev = NULL;
    ctx->GetDevice(&dev);
    ID3D11BlendState* bs = NULL;
    float bf[4] = { 0.0f, 0.0f, 0.0f, 0.0f };
    UINT sm = 0;
    ID3D11DepthStencilState* dss = NULL;
    UINT sref = 0;
    ctx->OMGetBlendState(&bs, bf, &sm);
    ctx->OMGetDepthStencilState(&dss, &sref);
    if (dev != NULL && rtv[0] != NULL && ground_road_mask(dev, rtv[0]))
    {
        if (InterlockedExchange(&g_gRoadNeedClear, 0) != 0)
        {
            const float zero[4] = { 0.0f, 0.0f, 0.0f, 0.0f };
            ctx->ClearRenderTargetView(g_gRoadRtv, zero);
        }
        ID3D11DepthStencilState* ours = ground_dss_nowrite(dev, dss);
        ctx->OMSetRenderTargets(1, &g_gRoadRtv, dsv);
        ctx->OMSetBlendState(g_gRoadBlend, NULL, 0xffffffff);
        if (ours != NULL) ctx->OMSetDepthStencilState(ours, sref);
        {
            JitterScope jitter(ctx);
            if (instanced)
            {
                reinterpret_cast<DrawIndexedInstancedFn>(fn)(ctx, count, instances, start, base, startInstance);
            }
            else
            {
                reinterpret_cast<DrawIndexedFn>(fn)(ctx, count, start, base);
            }
        }
        InterlockedIncrement(&g_gRoadDraws);
        ctx->OMSetRenderTargets(8, rtv, dsv);
        ctx->OMSetBlendState(bs, bf, sm);
        ctx->OMSetDepthStencilState(dss, sref);
    }
    for (int i = 0; i < 8; ++i) ground_rel(rtv[i]);
    ground_rel(dsv);
    ground_rel(bs);
    ground_rel(dss);
    ground_rel(dev);
}

static void ground_tex_release(GroundTex* g)
{
    if (g->u) g->u->Release();
    if (g->s) g->s->Release();
    if (g->t) g->t->Release();
    *g = GroundTex();
}

static int ground_tex(ID3D11Device* dev, GroundTex* g, UINT w, UINT h, DXGI_FORMAT fmt, int srv)
{
    D3D11_TEXTURE2D_DESC d = {};
    d.Width = w;
    d.Height = h;
    d.MipLevels = 1;
    d.ArraySize = 1;
    d.Format = fmt;
    d.SampleDesc.Count = 1;
    d.Usage = D3D11_USAGE_DEFAULT;
    d.BindFlags = D3D11_BIND_UNORDERED_ACCESS | (srv ? D3D11_BIND_SHADER_RESOURCE : 0);
    if (FAILED(dev->CreateTexture2D(&d, NULL, &g->t)) || FAILED(dev->CreateUnorderedAccessView(g->t, NULL, &g->u)) ||
        (srv && FAILED(dev->CreateShaderResourceView(g->t, NULL, &g->s))))
    {
        ground_tex_release(g);
        return 0;
    }
    return 1;
}

static ID3D11ComputeShader* ground_cs(ID3D11Device* dev, const char* entry)
{
    static const D3D_SHADER_MACRO m[] = { { "GROUND_CS", "1" }, { NULL, NULL } };
    return water_cs_entry(dev, "ground_prints.hlsl", m, entry);
}

// Shaders, grid, constants, samplers (once). The per-size copies are made in ground_frame.
static int ground_prepare(ID3D11Device* dev)
{
    if (g_gReady || g_gFailed)
    {
        return g_gReady;
    }
    double t0 = water_now();
    static const D3D_SHADER_MACRO mps[] = { { "GROUND_PS", "1" }, { NULL, NULL } };
    g_gCs[0] = ground_cs(dev, "reset_main");
    g_gCs[1] = ground_cs(dev, "contact_main");
    g_gCs[2] = ground_cs(dev, "cell_main");
    ID3DBlob* vb = water_compile_entry("ground_prints.hlsl", "vs_5_0", mps, "vs_main");
    ID3DBlob* pb = water_compile_entry("ground_prints.hlsl", "ps_5_0", mps, "ps_main");
    g_inCreateMagenta = 1;
    if (vb != NULL) dev->CreateVertexShader(vb->GetBufferPointer(), vb->GetBufferSize(), NULL, &g_gVs);
    if (pb != NULL) dev->CreatePixelShader(pb->GetBufferPointer(), pb->GetBufferSize(), NULL, &g_gPs);
    g_inCreateMagenta = 0;
    if (vb != NULL) vb->Release();
    if (pb != NULL) pb->Release();
    int ok = g_gCs[0] && g_gCs[1] && g_gCs[2] && g_gVs && g_gPs;
    ok = ok && ground_tex(dev, &g_gGround, GROUND_GN, GROUND_GN, DXGI_FORMAT_R32_FLOAT, 0);
    ok = ok && ground_tex(dev, &g_gPrint, GROUND_GN, GROUND_GN, DXGI_FORMAT_R32_UINT, 0);
    ok = ok && ground_tex(dev, &g_gMeta, GROUND_GN, GROUND_GN, DXGI_FORMAT_R32_UINT, 1);
    ok = ok && ground_tex(dev, &g_gPrintF, GROUND_GN, GROUND_GN, DXGI_FORMAT_R16_FLOAT, 1);
    ok = ok && ground_tex(dev, &g_gTiles, GROUND_TN, GROUND_TN, DXGI_FORMAT_R32_UINT, 1);
    if (ok)
    {
        D3D11_BUFFER_DESC bd = {};
        bd.Usage = D3D11_USAGE_DEFAULT;
        bd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
        bd.ByteWidth = 480;
        ok = SUCCEEDED(dev->CreateBuffer(&bd, NULL, &g_gScene));
        bd.ByteWidth = (sizeof(GroundParams) + 15) & ~15u;
        ok = ok && SUCCEEDED(dev->CreateBuffer(&bd, NULL, &g_gCb));
        D3D11_SAMPLER_DESC sd = {};
        sd.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
        sd.AddressU = sd.AddressV = sd.AddressW = D3D11_TEXTURE_ADDRESS_WRAP;
        sd.MaxLOD = D3D11_FLOAT32_MAX;
        ok = ok && SUCCEEDED(dev->CreateSamplerState(&sd, &g_gSmp[0]));
        sd.Filter = D3D11_FILTER_MIN_MAG_MIP_POINT;
        sd.AddressU = sd.AddressV = sd.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
        ok = ok && SUCCEEDED(dev->CreateSamplerState(&sd, &g_gSmp[1]));
        D3D11_RASTERIZER_DESC rd = {};
        rd.FillMode = D3D11_FILL_SOLID;
        rd.CullMode = D3D11_CULL_NONE;
        rd.DepthClipEnable = TRUE;
        ok = ok && SUCCEEDED(dev->CreateRasterizerState(&rd, &g_gRs));
    }
    char line[200];
    sprintf_s(line, sizeof(line), "mgsvcs_core: ground (footprints) %s in %.0f ms (grid %d^2 x %.3f m)",
        ok ? "ready" : "FAILED, Fox's ground stays as it is", (water_now() - t0) * 1000.0, GROUND_GN, g_gCell);
    log_core(line);
    water_log_compiles("ground");
    if (ok)
    {
        g_gReady = 1;
    }
    else
    {
        g_gFailed = 1;
    }
    return g_gReady;
}

// Copy texture with the same size / format as Fox's target, readable through the target's own view format.
static int ground_copy_for(ID3D11Device* dev, ID3D11RenderTargetView* rtv, ID3D11Texture2D** tex, ID3D11ShaderResourceView** srv)
{
    ID3D11Resource* r = NULL;
    rtv->GetResource(&r);
    if (r == NULL)
    {
        return 0;
    }
    D3D11_TEXTURE2D_DESC fd = {};
    static_cast<ID3D11Texture2D*>(r)->GetDesc(&fd);
    r->Release();
    if (*tex != NULL)
    {
        D3D11_TEXTURE2D_DESC cd = {};
        (*tex)->GetDesc(&cd);
        if (cd.Width == fd.Width && cd.Height == fd.Height && cd.Format == fd.Format)
        {
            return 1;
        }
        (*srv)->Release();
        (*tex)->Release();
        *srv = NULL;
        *tex = NULL;
    }
    D3D11_RENDER_TARGET_VIEW_DESC vd = {};
    rtv->GetDesc(&vd);
    D3D11_TEXTURE2D_DESC cd = fd;
    cd.MipLevels = 1;
    cd.ArraySize = 1;
    cd.SampleDesc.Count = 1;
    cd.SampleDesc.Quality = 0;
    cd.Usage = D3D11_USAGE_DEFAULT;
    cd.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    cd.CPUAccessFlags = 0;
    cd.MiscFlags = 0;
    D3D11_SHADER_RESOURCE_VIEW_DESC sd = {};
    sd.Format = vd.Format;
    sd.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
    sd.Texture2D.MipLevels = 1;
    if (fd.MipLevels != 1 || fd.ArraySize != 1 || fd.SampleDesc.Count != 1 ||
        FAILED(dev->CreateTexture2D(&cd, NULL, tex)) || FAILED(dev->CreateShaderResourceView(*tex, &sd, srv)))
    {
        if (*tex != NULL) (*tex)->Release();
        *tex = NULL;
        *srv = NULL;
        return 0;
    }
    return 1;
}

// Depth + stencil views on Fox's main depth (D32S8 or D24S8, typeless).
static int ground_depth_views(ID3D11Device* dev, ID3D11Resource* depth)
{
    if (depth == g_gDepthRes && g_gDepthS != NULL && g_gStencilS != NULL)
    {
        return 1;
    }
    if (g_gDepthS) g_gDepthS->Release();
    if (g_gStencilS) g_gStencilS->Release();
    if (g_gDepthRes) g_gDepthRes->Release();
    g_gDepthS = NULL;
    g_gStencilS = NULL;
    g_gDepthRes = NULL;
    D3D11_TEXTURE2D_DESC dd = {};
    static_cast<ID3D11Texture2D*>(depth)->GetDesc(&dd);
    DXGI_FORMAT df, sf;
    if (dd.Format == DXGI_FORMAT_R32G8X24_TYPELESS || dd.Format == DXGI_FORMAT_D32_FLOAT_S8X24_UINT)
    {
        df = DXGI_FORMAT_R32_FLOAT_X8X24_TYPELESS;
        sf = DXGI_FORMAT_X32_TYPELESS_G8X24_UINT;
    }
    else if (dd.Format == DXGI_FORMAT_R24G8_TYPELESS || dd.Format == DXGI_FORMAT_D24_UNORM_S8_UINT)
    {
        df = DXGI_FORMAT_R24_UNORM_X8_TYPELESS;
        sf = DXGI_FORMAT_X24_TYPELESS_G8_UINT;
    }
    else
    {
        return 0;
    }
    D3D11_SHADER_RESOURCE_VIEW_DESC sd = {};
    sd.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
    sd.Texture2D.MipLevels = 1;
    sd.Format = df;
    HRESULT h1 = dev->CreateShaderResourceView(depth, &sd, &g_gDepthS);
    sd.Format = sf;
    HRESULT h2 = dev->CreateShaderResourceView(depth, &sd, &g_gStencilS);
    if (FAILED(h1) || FAILED(h2))
    {
        if (g_gDepthS) g_gDepthS->Release();
        if (g_gStencilS) g_gStencilS->Release();
        g_gDepthS = NULL;
        g_gStencilS = NULL;
        return 0;
    }
    depth->AddRef();
    g_gDepthRes = depth;
    return 1;
}

// Saved pipeline state around our passes (everything ground_frame touches).
struct GroundSaved
{
    ID3D11ComputeShader* cs;
    ID3D11Buffer* csCb[2];
    ID3D11ShaderResourceView* csSrv[9];
    ID3D11UnorderedAccessView* csUav[5];
    ID3D11SamplerState* csSmp[2];
    ID3D11RenderTargetView* rtv[8];
    ID3D11DepthStencilView* dsv;
    ID3D11VertexShader* vs;
    ID3D11PixelShader* ps;
    ID3D11GeometryShader* gs;
    ID3D11HullShader* hs;
    ID3D11DomainShader* ds;
    ID3D11Buffer* psCb[2];
    ID3D11ShaderResourceView* psSrv[9];
    ID3D11SamplerState* psSmp[2];
    ID3D11InputLayout* il;
    D3D11_PRIMITIVE_TOPOLOGY topo;
    ID3D11RasterizerState* rs;
    D3D11_VIEWPORT vp[D3D11_VIEWPORT_AND_SCISSORRECT_OBJECT_COUNT_PER_PIPELINE];
    UINT nvp;
    ID3D11BlendState* bs;
    float bf[4];
    UINT sm;
    ID3D11DepthStencilState* dss;
    UINT sref;
};

static void ground_save(ID3D11DeviceContext* c, GroundSaved& s)
{
    memset(&s, 0, sizeof(s));
    c->CSGetShader(&s.cs, NULL, NULL);
    c->CSGetConstantBuffers(2, 1, &s.csCb[0]);
    c->CSGetConstantBuffers(12, 1, &s.csCb[1]);
    c->CSGetShaderResources(0, 9, s.csSrv);
    c->CSGetUnorderedAccessViews(0, 5, s.csUav);
    c->CSGetSamplers(0, 2, s.csSmp);
    c->OMGetRenderTargets(8, s.rtv, &s.dsv);
    c->VSGetShader(&s.vs, NULL, NULL);
    c->PSGetShader(&s.ps, NULL, NULL);
    c->GSGetShader(&s.gs, NULL, NULL);
    c->HSGetShader(&s.hs, NULL, NULL);
    c->DSGetShader(&s.ds, NULL, NULL);
    c->PSGetConstantBuffers(2, 1, &s.psCb[0]);
    c->PSGetConstantBuffers(12, 1, &s.psCb[1]);
    c->PSGetShaderResources(0, 9, s.psSrv);
    c->PSGetSamplers(0, 2, s.psSmp);
    c->IAGetInputLayout(&s.il);
    c->IAGetPrimitiveTopology(&s.topo);
    c->RSGetState(&s.rs);
    s.nvp = D3D11_VIEWPORT_AND_SCISSORRECT_OBJECT_COUNT_PER_PIPELINE;
    c->RSGetViewports(&s.nvp, s.vp);
    c->OMGetBlendState(&s.bs, s.bf, &s.sm);
    c->OMGetDepthStencilState(&s.dss, &s.sref);
}

static void ground_restore(ID3D11DeviceContext* c, GroundSaved& s)
{
    ID3D11UnorderedAccessView* nu[5] = {};
    c->CSSetUnorderedAccessViews(0, 5, nu, NULL);
    c->CSSetShader(s.cs, NULL, 0);
    c->CSSetConstantBuffers(2, 1, &s.csCb[0]);
    c->CSSetConstantBuffers(12, 1, &s.csCb[1]);
    c->CSSetShaderResources(0, 9, s.csSrv);
    UINT keep[5] = { (UINT)-1, (UINT)-1, (UINT)-1, (UINT)-1, (UINT)-1 };
    c->CSSetUnorderedAccessViews(0, 5, s.csUav, keep);
    c->CSSetSamplers(0, 2, s.csSmp);
    c->OMSetRenderTargets(8, s.rtv, s.dsv);
    c->VSSetShader(s.vs, NULL, 0);
    c->PSSetShader(s.ps, NULL, 0);
    c->GSSetShader(s.gs, NULL, 0);
    c->HSSetShader(s.hs, NULL, 0);
    c->DSSetShader(s.ds, NULL, 0);
    c->PSSetConstantBuffers(2, 1, &s.psCb[0]);
    c->PSSetConstantBuffers(12, 1, &s.psCb[1]);
    c->PSSetShaderResources(0, 9, s.psSrv);
    c->PSSetSamplers(0, 2, s.psSmp);
    c->IASetInputLayout(s.il);
    c->IASetPrimitiveTopology(s.topo);
    c->RSSetState(s.rs);
    c->RSSetViewports(s.nvp, s.vp);
    c->OMSetBlendState(s.bs, s.bf, s.sm);
    c->OMSetDepthStencilState(s.dss, s.sref);
    ground_rel(s.cs);
    for (int i = 0; i < 2; ++i) { ground_rel(s.csCb[i]); ground_rel(s.psCb[i]); ground_rel(s.csSmp[i]); ground_rel(s.psSmp[i]); }
    for (int i = 0; i < 9; ++i) { ground_rel(s.csSrv[i]); ground_rel(s.psSrv[i]); }
    for (int i = 0; i < 5; ++i) ground_rel(s.csUav[i]);
    for (int i = 0; i < 8; ++i) ground_rel(s.rtv[i]);
    ground_rel(s.dsv);
    ground_rel(s.vs);
    ground_rel(s.ps);
    ground_rel(s.gs);
    ground_rel(s.hs);
    ground_rel(s.ds);
    ground_rel(s.il);
    ground_rel(s.rs);
    ground_rel(s.bs);
    ground_rel(s.dss);
}

// From HookDraw, before Fox's draw: at the camera-velocity draw, run the whole footprint frame.
static void ground_draw(ID3D11DeviceContext* ctx, DrawFn orig)
{
    if (!ground_armed() || !g_groundOn || g_gFailed || orig == NULL || g_gCamVelPs == NULL || t_lastPsCtx != ctx ||
        t_lastPs != g_gCamVelPs)
    {
        return;
    }
    ID3D11Device* dev = NULL;
    ctx->GetDevice(&dev);
    if (dev == NULL)
    {
        return;
    }
    if (!ground_prepare(dev))
    {
        dev->Release();
        return;
    }
    // Fox's inputs at this draw: DSV = main depth, PS t3 = object velocity, PS b2 = cPSScene
    ID3D11RenderTargetView* curRtv = NULL;
    ID3D11DepthStencilView* dsv = NULL;
    ID3D11ShaderResourceView* objVel = NULL;
    ID3D11Buffer* scene = NULL;
    UINT sFirst = 0, sNum = 0;
    ctx->OMGetRenderTargets(1, &curRtv, &dsv);
    ctx->PSGetShaderResources(3, 1, &objVel);
    ID3D11DeviceContext1* c1 = NULL;
    if (SUCCEEDED(ctx->QueryInterface(__uuidof(ID3D11DeviceContext1), (void**)&c1)) && c1 != NULL)
    {
        c1->PSGetConstantBuffers1(2, 1, &scene, &sFirst, &sNum);
        c1->Release();
    }
    else
    {
        ctx->PSGetConstantBuffers(2, 1, &scene);
    }
    ID3D11RenderTargetView* gb[3] = { NULL, NULL, NULL };
    AcquireSRWLockShared(&g_groundLock);
    for (int i = 0; i < 3; ++i)
    {
        gb[i] = g_gRtv[i];
        if (gb[i] != NULL) gb[i]->AddRef();
    }
    ReleaseSRWLockShared(&g_groundLock);

    ID3D11Resource* depthRes = NULL;
    if (dsv != NULL) dsv->GetResource(&depthRes);
    D3D11_TEXTURE2D_DESC dd = {};
    if (depthRes != NULL) static_cast<ID3D11Texture2D*>(depthRes)->GetDesc(&dd);
    int ok = depthRes != NULL && objVel != NULL && scene != NULL && gb[0] != NULL && gb[1] != NULL && gb[2] != NULL;
    if (ok)
    {
        D3D11_BUFFER_DESC sb = {};
        scene->GetDesc(&sb);
        ok = sb.ByteWidth >= sFirst * 16 + 480;
    }
    ok = ok && ground_depth_views(dev, depthRes);
    ok = ok && ground_copy_for(dev, gb[0], &g_gAlbCopy, &g_gAlbCopyS) && ground_copy_for(dev, gb[1], &g_gNrmCopy, &g_gNrmCopyS);
    if (ok)
    {
        D3D11_TEXTURE2D_DESC ad = {};
        g_gAlbCopy->GetDesc(&ad);
        ok = ad.Width == dd.Width && ad.Height == dd.Height;   // the G-buffer we hold belongs to this view
    }
    if (ok && g_gTest == 0)
    {
        ID3D11Resource* mr = NULL;
        gb[2]->GetResource(&mr);
        if (mr != g_gMatRes)
        {
            ground_rel(g_gMatS);
            ground_rel(g_gMatRes);
            D3D11_RENDER_TARGET_VIEW_DESC vd = {};
            gb[2]->GetDesc(&vd);
            D3D11_SHADER_RESOURCE_VIEW_DESC sd = {};
            sd.Format = vd.Format;
            sd.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
            sd.Texture2D.MipLevels = 1;
            if (mr != NULL && SUCCEEDED(dev->CreateShaderResourceView(mr, &sd, &g_gMatS)))
            {
                g_gMatRes = mr;
                mr = NULL;
            }
        }
        ground_rel(mr);
    }
    if (!ok)
    {
        double now = water_now();
        if (!g_gWarnedNoRtv || (now - g_gLogT) > 30.0)
        {
            g_gWarnedNoRtv = 1;
            g_gLogT = now;
            char line[240];
            sprintf_s(line, sizeof(line), "mgsvcs_core: ground skipped a frame: depth %d, object velocity %d, scene %d, "
                "G-buffer %d (%ld terrain draws seen), copies %d", depthRes != NULL, objVel != NULL, scene != NULL,
                gb[0] != NULL && gb[1] != NULL && gb[2] != NULL, (long)g_gGbufDraws, g_gAlbCopy != NULL && g_gNrmCopy != NULL);
            log_core(line);
        }
    }
    else
    {
        double now = water_now();
        float dt = g_gLastT < 0.0 ? 0.016f : (float)(now - g_gLastT);
        dt = dt < 0.0f ? 0.0f : (dt > 0.1f ? 0.1f : dt);
        g_gLastT = now;
        LONG frame = InterlockedIncrement(&g_gFrames);

        GroundSaved saved;
        ground_save(ctx, saved);
        ctx->OMSetRenderTargets(0, NULL, NULL);   // the depth is read below

        GroundParams p = {};
        p.g0[0] = g_gCell; p.g0[1] = g_gRange; p.g0[2] = dt; p.g0[3] = (float)frame;
        p.g1[0] = g_gContactH; p.g1[1] = g_gBelow; p.g1[2] = g_gDepth; p.g1[3] = g_gFade;
        p.g2[0] = g_gRim; p.g2[1] = g_gBump; p.g2[2] = g_gCompact; p.g2[3] = (float)g_gSteps;
        p.g3[0] = (float)g_gDebug; p.g3[1] = (float)g_gTest; p.g3[2] = g_gBlockH; p.g3[3] = 1.0f;
        LONG roads = InterlockedExchange(&g_gRoadDraws, 0);
        p.g5[0] = g_gSoftRoad;
        p.g5[1] = (roads > 0 && g_gRoadSrv != NULL) ? 1.0f : 0.0f;   // the road mask was drawn this frame
        p.g4[0] = (float)dd.Width; p.g4[1] = (float)dd.Height; p.g4[2] = 1.0f / dd.Width; p.g4[3] = 1.0f / dd.Height;
        memcpy(p.soft, g_gSoftExtra, sizeof(p.soft));
        p.soft[20] = g_gSoftSand;
        p.soft[21] = g_gSoftSoil;
        p.soft[19] = g_gSoftRock;
        p.soft[42] = g_gSoftGrass;
        p.soft[25] = g_gSoftOther;
        ctx->UpdateSubresource(g_gCb, 0, NULL, &p, 0, 0);
        D3D11_BOX box = { sFirst * 16, 0, 0, sFirst * 16 + 480, 1, 1 };
        ctx->CopySubresourceRegion(g_gScene, 0, 0, 0, 0, scene, 0, &box);

        // compute: reset -> contact -> cell
        ID3D11Buffer* cbs[1] = { g_gScene };
        ctx->CSSetConstantBuffers(2, 1, cbs);
        ctx->CSSetConstantBuffers(12, 1, &g_gCb);
        ID3D11ShaderResourceView* in[9] = { g_gDepthS, p.g5[1] > 0.0f ? g_gRoadSrv : NULL, objVel, NULL, NULL, NULL, NULL, NULL, g_gMatS };
        ID3D11ShaderResourceView* none[9] = {};
        ID3D11UnorderedAccessView* uav[5] = { g_gGround.u, g_gPrint.u, g_gMeta.u, g_gPrintF.u, g_gTiles.u };
        ID3D11UnorderedAccessView* nu[5] = {};
        ctx->CSSetShaderResources(0, 9, in);
        ctx->CSSetUnorderedAccessViews(0, 5, uav, NULL);
        ctx->CSSetShader(g_gCs[0], NULL, 0);
        ctx->Dispatch(GROUND_GN / 8, GROUND_GN / 8, 1);
        ctx->CSSetShader(g_gCs[1], NULL, 0);
        ctx->Dispatch((dd.Width + 7) / 8, (dd.Height + 7) / 8, 1);
        const UINT zero4[4] = { 0, 0, 0, 0 };
        ctx->ClearUnorderedAccessViewUint(g_gTiles.u, zero4);
        ctx->CSSetShader(g_gCs[2], NULL, 0);
        ctx->Dispatch(GROUND_GN / 8, GROUND_GN / 8, 1);
        ctx->CSSetUnorderedAccessViews(0, 5, nu, NULL);
        ctx->CSSetShaderResources(0, 9, none);

        // decal into Fox's G-buffer RT0 / RT1, from copies of both
        ID3D11Resource* r0 = NULL;
        ID3D11Resource* r1 = NULL;
        gb[0]->GetResource(&r0);
        gb[1]->GetResource(&r1);
        ctx->CopyResource(g_gAlbCopy, r0);
        ctx->CopyResource(g_gNrmCopy, r1);
        ground_rel(r0);
        ground_rel(r1);
        ID3D11RenderTargetView* outs[2] = { gb[0], gb[1] };
        ctx->OMSetRenderTargets(2, outs, NULL);
        ctx->OMSetBlendState(NULL, NULL, 0xffffffff);
        ctx->OMSetDepthStencilState(NULL, 0);
        ctx->RSSetState(g_gRs);
        D3D11_VIEWPORT vp = { 0.0f, 0.0f, (float)dd.Width, (float)dd.Height, 0.0f, 1.0f };
        ctx->RSSetViewports(1, &vp);
        ctx->IASetInputLayout(NULL);
        ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        ctx->VSSetShader(g_gVs, NULL, 0);
        ctx->GSSetShader(NULL, NULL, 0);
        ctx->HSSetShader(NULL, NULL, 0);
        ctx->DSSetShader(NULL, NULL, 0);
        ctx->PSSetShader(g_gPs, NULL, 0);
        ctx->PSSetConstantBuffers(2, 1, cbs);
        ctx->PSSetConstantBuffers(12, 1, &g_gCb);
        ID3D11ShaderResourceView* ps[9] = { g_gDepthS, p.g5[1] > 0.0f ? g_gRoadSrv : NULL, objVel, g_gAlbCopyS, g_gNrmCopyS, g_gPrintF.s, g_gTiles.s,
            g_gMeta.s, g_gMatS };
        ctx->PSSetShaderResources(0, 9, ps);
        ctx->PSSetSamplers(0, 2, g_gSmp);
        orig(ctx, 3, 0);
        ctx->PSSetShaderResources(0, 9, none);

        if (g_gRoadRtv != NULL)
        {
            const float zero[4] = { 0.0f, 0.0f, 0.0f, 0.0f };
            ctx->ClearRenderTargetView(g_gRoadRtv, zero);   // next frame's decals start from an empty mask
            InterlockedExchange(&g_gRoadNeedClear, 0);
        }
        ground_restore(ctx, saved);

        if (!g_gLoggedFirst)
        {
            g_gLoggedFirst = 1;
            D3D11_SHADER_RESOURCE_VIEW_DESC od = {};
            objVel->GetDesc(&od);
            D3D11_RENDER_TARGET_VIEW_DESC v0 = {}, v1 = {};
            gb[0]->GetDesc(&v0);
            gb[1]->GetDesc(&v1);
            char line[260];
            sprintf_s(line, sizeof(line), "mgsvcs_core: ground first frame: %ux%u, depth format %d, object velocity view %d, "
                "G-buffer views %d / %d, scene cb at constant %u", dd.Width, dd.Height, (int)dd.Format, (int)od.Format,
                (int)v0.Format, (int)v1.Format, sFirst);
            log_core(line);
        }
        if ((now - g_gLogT) > 30.0)
        {
            g_gLogT = now;
            char line[160];
            sprintf_s(line, sizeof(line), "mgsvcs_core: ground running, %ld frames", (long)frame);
            log_core(line);
        }
    }
    ground_rel(curRtv);
    ground_rel(dsv);
    ground_rel(objVel);
    ground_rel(scene);
    ground_rel(depthRes);
    for (int i = 0; i < 3; ++i) ground_rel(gb[i]);
    dev->Release();
}

static void ground_menu_section(void)
{
    if (!ground_armed())
    {
        menu_off_note("[ground] enable = 1");
        return;
    }
    menu_reset_button("ground");
    menu_about("Everything that moves presses the soft ground it touches: boots, hooves, tyres, a body lying in the dirt. "
        "The print stays where it was made (a world map round you), has a raised rim, darker compacted soil and real depth "
        "when seen at an angle. Rocks, roads you set aside and anything that never moves are left alone. Needs Fox's "
        "Motion Blur on (its motion pass tells what moves).",
        "Tracks behind you in sand and dirt, and readable trails of soldiers and animals.");
    bool on = g_groundOn != 0;
    if (ImGui::Checkbox("On##ground_on", &on))
    {
        g_groundOn = on ? 1 : 0;
    }
    if (g_gFailed)
    {
        ImGui::TextDisabled("Shaders failed to load: see mgsvcs_core.log.");
    }
    ImGui::SliderFloat("Print depth (m)##ground", &g_gDepth, 0.0f, 0.08f, "%.3f");
    ImGui::SliderFloat("Rim##ground", &g_gRim, 0.0f, 1.5f, "%.2f");
    ImGui::SliderFloat("Compacted colour##ground", &g_gCompact, 0.5f, 1.0f, "%.2f");
    ImGui::SliderFloat("Prints last (s)##ground", &g_gFade, 10.0f, 1200.0f, "%.0f");
    ImGui::SeparatorText("How soft each ground is (0 = no prints)");
    ImGui::SliderFloat("Sand / dusty dirt##ground", &g_gSoftSand, 0.0f, 1.0f, "%.2f");
    ImGui::SliderFloat("Soil / earth / mud##ground", &g_gSoftSoil, 0.0f, 1.0f, "%.2f");
    ImGui::SliderFloat("Grass##ground", &g_gSoftGrass, 0.0f, 1.0f, "%.2f");
    ImGui::SliderFloat("Rock / stones / gravel##ground", &g_gSoftRock, 0.0f, 1.0f, "%.2f");
    ImGui::SliderFloat("Other ground (index 25)##ground", &g_gSoftOther, 0.0f, 1.0f, "%.2f");
    ImGui::SliderFloat("Roads, paths, pads (Fox decals)##ground", &g_gSoftRoad, 0.0f, 1.0f, "%.2f");
    menu_help("Fox's terrain tags each spot with the class of its top layer (sand / dirt, soil, rock, grass). "
        "Concrete, buildings, rock models and everything else are never pressed.");
    if (ImGui::TreeNode("Advanced##ground"))
    {
        ImGui::SliderFloat("Contact height (m)##ground", &g_gContactH, 0.02f, 0.3f, "%.2f");
        menu_help("How close above the ground a moving surface must be to press it.");
        ImGui::SliderFloat("Below-ground tolerance (m)##ground", &g_gBelow, 0.0f, 0.3f, "%.2f");
        ImGui::SliderFloat("Slope strength##ground", &g_gBump, 0.0f, 3.0f, "%.2f");
        ImGui::SliderInt("Parallax steps##ground", &g_gSteps, 0, 16);
        ImGui::SliderFloat("Range (m)##ground", &g_gRange, 5.0f, 25.0f, "%.0f");
        ImGui::SliderFloat("Block height (m)##ground", &g_gBlockH, 0.1f, 2.0f, "%.2f");
        menu_help("Ground with something moving below this height is not marked 'seen free' (keeps trees from printing).");
        const char* tests[] = { "Ground classes (softness above)", "Any static surface" };
        ImGui::Combo("Soft ground is##ground", &g_gTest, tests, 2);
        const char* views[] = { "Off (the look)", "Prints in red", "Contact map (blue free, green moving)", "Ground test (blue hard .. yellow soft, red moving)" };
        ImGui::Combo("Debug view##ground", &g_gDebug, views, 4);
        ImGui::TreePop();
    }
}
