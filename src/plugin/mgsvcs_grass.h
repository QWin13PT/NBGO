// ADR-0065 G1 (amendment 5): our grass in the game, behind [grass] mode (0 OFF by default, 1 PLACED, 2 PLANTS).
//
// PLACED: at every Fox grass draw our card shaders (ground_grass_vs / ground_grass_ps with GRASS_PLACE) replace Fox's:
// the same cards, dropped / resized / dried by the ground field (wet / harsh / track / under water round the camera).
// PLANTS: the same cards stay as the ground cover (fading out near the camera) and our researched species stand in them
// (grass_blades.hlsl, species table mgsvcs_grass_species.h): each grass draw also records, in its own command list, a GPU
// copy of its slice of Fox's instance buffer and its wind; once the grass command lists have run on the immediate context
// (VERIFIED: Fox's grass and terrain are separate lists, run in that order), one compaction pass and one indirect draw put
// the plants into the G-buffer, before the terrain list runs. Plants only on the Africa map (the table is Africa's).
//
// The ground field (ground_field_cs.hlsl) is built on the immediate context every 0.5 s or after 16 m of camera travel,
// from copies this module takes at Fox's terrain draws (height: tile map, atlas, cVSObject, cVSMaterial; layers: weight,
// select, class textures, cPSMaterial) and river v3's river map for the water levels (none when that is off).
// Not in G1: the ground's grass-layer recolour, tracks, motion vectors, shadows, stepping, water flow.

#include "mgsvcs_grass_species.h"

static int g_grMode = 0;            // [grass] mode: 0 off, 1 PLACED (Fox's cards with the rules), 2 PLANTS
static float g_grRange = 35.0f;     // [grass] plant_range: our plants up to this distance (m), Fox's cards beyond
static int g_grDebug = 0;           // [grass] debug_species: every plant in its species' flat colour

static SRWLOCK g_grLock = SRWLOCK_INIT;
static int g_grReady = 0;           // shaders and resources made
static int g_grFailed = 0;
static volatile LONG g_grDraws = 0, g_grCopies = 0, g_grPasses = 0, g_grFieldBuilds = 0, g_grNoRecord = 0;
static UINT g_grLastNear = 0;
static double g_grLogT = 0.0;

// shaders
static ID3D11VertexShader* g_grCardVs = NULL;
static ID3D11PixelShader* g_grCardPs = NULL;
static ID3D11ComputeShader* g_grFieldCs[4] = {};   // level, base, blur, final
static ID3D11VertexShader* g_grPlantVs = NULL;
static ID3D11PixelShader* g_grPlantPs = NULL;
static ID3D11ComputeShader* g_grCompactCs = NULL;

// constants
static ID3D11Buffer* g_grPlaceCb = NULL;      // cGrassPlace for the cards in PLACED (no near fade) and for the plants
static ID3D11Buffer* g_grCardCb = NULL;       // cGrassPlace for the cards under our plants (near fade)
static ID3D11Buffer* g_grBladeCb = NULL;      // cBlades
static ID3D11Buffer* g_grFieldCb = NULL;      // cField
static ID3D11Buffer* g_grListCb = NULL;       // cList
static ID3D11Buffer* g_grPsMatCb = NULL;      // Fox's grass cPSMaterial values (class 43, roughness 0.8, specular 0.05)
static float g_grPlace[28];
static float g_grBlade[16];
static ID3D11SamplerState* g_grSmpLinearClamp = NULL, * g_grSmpPoint = NULL, * g_grSmpLinearWrap = NULL;
static ID3D11DeviceContext* g_grDef = NULL;   // our passes are recorded here and run with RestoreContextState = TRUE
static float g_grEye[3] = { 0.0f, 0.0f, 0.0f };   // the camera Fox's grass was last drawn for (m_eyepos, CPU copy)
static float g_grEyeView[3] = { 0.0f, 0.0f, 0.0f };   // the same from the view matrix (logged: the river code saw them differ)
static volatile LONG g_grEyeOk = 0;
static double g_grEyeT = 0.0;
static ID3D11Buffer* g_grEyeCb = NULL;      // a copy of cVSScene taken at a grass draw (GPU)
static ID3D11Buffer* g_grEyeStage = NULL;   // ... read back here
static int g_grEyeStaged = 0;
static ID3D11DepthStencilState* g_grDss = NULL;
static ID3D11RasterizerState* g_grRs = NULL;
static ID3D11BlendState* g_grBs = NULL;

// the field
#define GR_FIELD_N 512
#define GR_FIELD_CELL 1.0f
struct GrTex
{
    ID3D11Texture2D* t;
    ID3D11ShaderResourceView* s;
    ID3D11UnorderedAccessView* u;
};
static GrTex g_grLevel = {}, g_grTrack = {}, g_grBase = {}, g_grTmp = {}, g_grNear = {}, g_grFar = {}, g_grField = {};
static int g_grFieldLive = 0;
static float g_grFieldX0 = 0.0f, g_grFieldZ0 = 0.0f;
static float g_grFieldEye[3] = { 1e9f, 0.0f, 1e9f };
static double g_grFieldT = 0.0;

// terrain copies (taken at Fox's terrain draws)
static ID3D11ShaderResourceView* g_grTileSrv = NULL, * g_grAtlasSrv = NULL;           // VS t0 / t1 of the depth pre-pass
static ID3D11ShaderResourceView* g_grLayerSrv[3] = {};                                // PS t6 weight, t7 select, t8 class
static ID3D11Buffer* g_grTerrObjCb = NULL, * g_grTerrMatCb = NULL, * g_grTerrPsCb = NULL; // 208 / 128 / 64 B copies
static volatile LONG g_grTerrSeen = 0, g_grLayersSeen = 0;
static double g_grTerrT = 0.0, g_grLayersT = 0.0;
static int g_grMap = -1;                       // -1 unknown, 0 Afghanistan, 1 Africa (layer 0's class: 20 / 21)
static ID3D11Texture2D* g_grClassStage = NULL;
static int g_grClassPending = 0;

// plants: rings for the per-draw copies, the range table, the near list and its indirect arguments
#define GR_RING_COPIES 65536u     // 4 MiB of Fox copies (64 B each)
#define GR_RING_WIND 4096u        // wind rows of the ranges (48 B each)
#define GR_MAX_RANGES 1024u       // ranges in one plant pass
#define GR_SCENE_SLOTS 8
#define GR_LIST_MAX 16384u        // clumps in one plant pass
static ID3D11Buffer* g_grCopyRing = NULL;
static ID3D11ShaderResourceView* g_grCopyRingSrv = NULL;
static ID3D11Buffer* g_grWindRing = NULL;
static ID3D11Buffer* g_grRangeBuf = NULL;
static ID3D11ShaderResourceView* g_grRangeSrv = NULL;
static ID3D11Buffer* g_grListBuf = NULL;
static ID3D11ShaderResourceView* g_grListSrv = NULL;
static ID3D11UnorderedAccessView* g_grListUav = NULL;
static ID3D11Buffer* g_grArgsBuf = NULL;
static ID3D11UnorderedAccessView* g_grArgsUav = NULL;
static ID3D11Buffer* g_grSpeciesBuf = NULL;
static ID3D11ShaderResourceView* g_grSpeciesSrv = NULL;
static ID3D11Buffer* g_grSceneCb[GR_SCENE_SLOTS] = {};
static LONG g_grCopyHead = 0, g_grWindHead = 0, g_grSceneHead = 0;

// What one deferred context recorded for the plants between two FinishCommandList calls.
#define GR_REC_RANGES 256
#define GR_RECORDS 16
struct GrRange
{
    UINT at;        // first copy in the copy ring
    UINT count;
    UINT wind;      // slot in the wind ring
};
struct GrRecord
{
    int state;                      // 0 free, 1 open (recording), 2 sealed (list made), 3 pending (its list ran)
    ID3D11DeviceContext* ctx;
    ID3D11CommandList* list;        // a lookup key only, never dereferenced
    double t;
    int pendingOrder;
    GrRange r[GR_REC_RANGES];
    int n;
    ID3D11RenderTargetView* rtv[3];
    ID3D11DepthStencilView* dsv;
    D3D11_VIEWPORT vp;
    int scene;                      // slot in g_grSceneCb
};
static GrRecord g_grRec[GR_RECORDS];
static int g_grPendingNext = 0;

template <class T>
static void gr_rel(T*& p)
{
    if (p != NULL)
    {
        p->Release();
        p = NULL;
    }
}

// Developer tools: ARCHIVED 2026-10-25 (human: "Archive this for now, maybe in the future we can continue but not now").
// Off by default, out of the end-user menu, kept here per the keep-old-work rule; nothing runs unless switched on.
static void grass_menu_section(void)
{
    if (ImGui::TreeNode("Archived: grass (ADR-0065 G1, paused)##grass"))
    {
        static const char* kModes[] = { "OFF", "PLACED (Fox's cards with the ground rules)", "PLANTS (+ researched species)" };
        ImGui::Combo("Mode##grass", &g_grMode, kModes, 3);
        bool dbg = g_grDebug != 0;
        if (ImGui::Checkbox("Species debug colours##grass", &dbg)) g_grDebug = dbg ? 1 : 0;
        ImGui::SliderFloat("Plants up to (m)##grass", &g_grRange, 10.0f, 60.0f, "%.0f");
        ImGui::TextDisabled("Archived: works in game (2026-10-25); to tune: near-camera colour, leaves at the lens, shadows.");
        if (g_grFailed) ImGui::TextDisabled("The grass shaders failed to load (see mgsvcs_core.log).");
        ImGui::TreePop();
    }
}

static void grass_ini_line(const char* line, const char* val)
{
    int i = atoi(val);
    float f = (float)atof(val);
    if (strstr(line, "plant_range")) g_grRange = f;
    else if (strstr(line, "debug_species")) g_grDebug = i;
    else if (strstr(line, "mode")) g_grMode = i < 0 ? 0 : (i > 2 ? 2 : i);
}

static void gr_log(const char* line)
{
    log_core(line);
}

static int gr_tex(ID3D11Device* dev, GrTex& g, DXGI_FORMAT fmt, int uav)
{
    D3D11_TEXTURE2D_DESC d = {};
    d.Width = d.Height = GR_FIELD_N;
    d.MipLevels = d.ArraySize = 1;
    d.Format = fmt;
    d.SampleDesc.Count = 1;
    d.BindFlags = D3D11_BIND_SHADER_RESOURCE | (uav ? D3D11_BIND_UNORDERED_ACCESS : 0);
    if (FAILED(dev->CreateTexture2D(&d, NULL, &g.t)) || FAILED(dev->CreateShaderResourceView(g.t, NULL, &g.s)))
    {
        return 0;
    }
    return !uav || SUCCEEDED(dev->CreateUnorderedAccessView(g.t, NULL, &g.u));
}

static ID3D11Buffer* gr_cb(ID3D11Device* dev, UINT bytes, const void* init)
{
    D3D11_BUFFER_DESC d = {};
    d.ByteWidth = (bytes + 15u) & ~15u;
    d.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    void* pad = calloc(1, d.ByteWidth);
    if (pad == NULL) return NULL;
    if (init != NULL) memcpy(pad, init, bytes);
    D3D11_SUBRESOURCE_DATA sd = { pad, 0, 0 };
    ID3D11Buffer* b = NULL;
    dev->CreateBuffer(&d, &sd, &b);
    free(pad);
    return b;
}

// Compile everything and make the resources (once; on the immediate context's thread).
static int grass_prepare(ID3D11Device* dev)
{
    if (g_grReady || g_grFailed)
    {
        return g_grReady;
    }
    static const D3D_SHADER_MACRO place[] = { { "GRASS_PLACE", "1" }, { NULL, NULL } };
    ID3DBlob* b[10] = {};
    b[0] = water_compile_entry("ground_grass_vs.hlsl", "vs_5_0", place, "vs_main");
    b[1] = water_compile_entry("ground_grass_ps.hlsl", "ps_5_0", place, "ps_main");
    b[2] = water_compile_entry("ground_field_cs.hlsl", "cs_5_0", NULL, "cs_level");
    b[3] = water_compile_entry("ground_field_cs.hlsl", "cs_5_0", NULL, "cs_base");
    b[4] = water_compile_entry("ground_field_cs.hlsl", "cs_5_0", NULL, "cs_blur");
    b[5] = water_compile_entry("ground_field_cs.hlsl", "cs_5_0", NULL, "cs_final");
    b[6] = water_compile_entry("grass_blades.hlsl", "vs_5_0", NULL, "vs_blade_list");
    b[7] = water_compile_entry("grass_blades.hlsl", "ps_5_0", NULL, "ps_blade");
    b[8] = water_compile_entry("grass_blades.hlsl", "cs_5_0", NULL, "cs_compact");
    int ok = 1;
    for (int i = 0; i < 9; ++i) ok = ok && b[i] != NULL;
    if (ok)
    {
        ok = SUCCEEDED(dev->CreateVertexShader(b[0]->GetBufferPointer(), b[0]->GetBufferSize(), NULL, &g_grCardVs)) &&
            SUCCEEDED(dev->CreatePixelShader(b[1]->GetBufferPointer(), b[1]->GetBufferSize(), NULL, &g_grCardPs)) &&
            SUCCEEDED(dev->CreateVertexShader(b[6]->GetBufferPointer(), b[6]->GetBufferSize(), NULL, &g_grPlantVs)) &&
            SUCCEEDED(dev->CreatePixelShader(b[7]->GetBufferPointer(), b[7]->GetBufferSize(), NULL, &g_grPlantPs)) &&
            SUCCEEDED(dev->CreateComputeShader(b[8]->GetBufferPointer(), b[8]->GetBufferSize(), NULL, &g_grCompactCs));
        for (int i = 0; i < 4 && ok; ++i)
        {
            ok = SUCCEEDED(dev->CreateComputeShader(b[2 + i]->GetBufferPointer(), b[2 + i]->GetBufferSize(), NULL, &g_grFieldCs[i]));
        }
    }
    for (int i = 0; i < 10; ++i) gr_rel(b[i]);

    // constants
    memcpy(g_grPlace, kGrassPlaceDefaults, sizeof(g_grPlace));
    memcpy(g_grBlade, kGrassBladeDefaults, sizeof(g_grBlade));
    g_grPlace[19] = 0.0f;   // the field is not live until built
    float noFade[28];
    memcpy(noFade, g_grPlace, sizeof(noFade));
    noFade[24] = noFade[25] = 0.0f;
    static const float psMat[8] = { 43, 43, 43, 43, 0.05f, 0.8f, 2.0f, 0.1f };   // Fox's grass cPSMaterial rows 0-1 (capture)
    if (ok)
    {
        g_grPlaceCb = gr_cb(dev, sizeof(noFade), noFade);
        g_grCardCb = gr_cb(dev, sizeof(g_grPlace), g_grPlace);
        g_grBladeCb = gr_cb(dev, sizeof(g_grBlade), g_grBlade);
        g_grFieldCb = gr_cb(dev, 64, NULL);
        g_grListCb = gr_cb(dev, 16, NULL);
        g_grPsMatCb = gr_cb(dev, 128, psMat);
        g_grTerrObjCb = gr_cb(dev, 208, NULL);
        g_grTerrMatCb = gr_cb(dev, 128, NULL);
        g_grTerrPsCb = gr_cb(dev, 64, NULL);
        for (int i = 0; i < GR_SCENE_SLOTS; ++i) g_grSceneCb[i] = gr_cb(dev, kSceneCbBytes, NULL);
        g_grEyeCb = gr_cb(dev, kSceneCbBytes, NULL);
        D3D11_BUFFER_DESC sd = {};
        sd.ByteWidth = kSceneCbBytes;
        sd.Usage = D3D11_USAGE_STAGING;
        sd.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        dev->CreateBuffer(&sd, NULL, &g_grEyeStage);
        ok = g_grPlaceCb && g_grCardCb && g_grBladeCb && g_grFieldCb && g_grListCb && g_grPsMatCb && g_grTerrObjCb &&
            g_grTerrMatCb && g_grTerrPsCb && g_grSceneCb[GR_SCENE_SLOTS - 1] && g_grEyeCb && g_grEyeStage;
    }
    // field textures
    if (ok)
    {
        ok = gr_tex(dev, g_grLevel, DXGI_FORMAT_R32_FLOAT, 1) && gr_tex(dev, g_grTrack, DXGI_FORMAT_R8G8B8A8_UNORM, 0) &&
            gr_tex(dev, g_grBase, DXGI_FORMAT_R32G32B32A32_FLOAT, 1) && gr_tex(dev, g_grTmp, DXGI_FORMAT_R32G32B32A32_FLOAT, 1) &&
            gr_tex(dev, g_grNear, DXGI_FORMAT_R32G32B32A32_FLOAT, 1) && gr_tex(dev, g_grFar, DXGI_FORMAT_R32G32B32A32_FLOAT, 1) &&
            gr_tex(dev, g_grField, DXGI_FORMAT_R8G8B8A8_UNORM, 1);
    }
    // plant buffers
    if (ok)
    {
        D3D11_BUFFER_DESC d = {};
        d.ByteWidth = GR_RING_COPIES * 64u;
        d.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        d.MiscFlags = D3D11_RESOURCE_MISC_BUFFER_ALLOW_RAW_VIEWS;
        ok = SUCCEEDED(dev->CreateBuffer(&d, NULL, &g_grCopyRing));
        D3D11_SHADER_RESOURCE_VIEW_DESC rv = {};
        rv.Format = DXGI_FORMAT_R32_TYPELESS;
        rv.ViewDimension = D3D11_SRV_DIMENSION_BUFFEREX;
        rv.BufferEx.NumElements = d.ByteWidth / 4;
        rv.BufferEx.Flags = D3D11_BUFFEREX_SRV_FLAG_RAW;
        ok = ok && SUCCEEDED(dev->CreateShaderResourceView(g_grCopyRing, &rv, &g_grCopyRingSrv));
        d = {};
        d.ByteWidth = GR_RING_WIND * 48u;
        d.BindFlags = D3D11_BIND_SHADER_RESOURCE;   // a copy source only (into the range table)
        d.MiscFlags = D3D11_RESOURCE_MISC_BUFFER_ALLOW_RAW_VIEWS;
        ok = ok && SUCCEEDED(dev->CreateBuffer(&d, NULL, &g_grWindRing));
        d = {};
        d.ByteWidth = GR_MAX_RANGES * 80u;
        d.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        d.MiscFlags = D3D11_RESOURCE_MISC_BUFFER_STRUCTURED;
        d.StructureByteStride = 80;
        ok = ok && SUCCEEDED(dev->CreateBuffer(&d, NULL, &g_grRangeBuf)) &&
            SUCCEEDED(dev->CreateShaderResourceView(g_grRangeBuf, NULL, &g_grRangeSrv));
        d.ByteWidth = GR_LIST_MAX * 80u;
        d.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS;
        ok = ok && SUCCEEDED(dev->CreateBuffer(&d, NULL, &g_grListBuf)) &&
            SUCCEEDED(dev->CreateShaderResourceView(g_grListBuf, NULL, &g_grListSrv)) &&
            SUCCEEDED(dev->CreateUnorderedAccessView(g_grListBuf, NULL, &g_grListUav));
        d = {};
        d.ByteWidth = 16;
        d.BindFlags = D3D11_BIND_UNORDERED_ACCESS;
        d.MiscFlags = D3D11_RESOURCE_MISC_DRAWINDIRECT_ARGS | D3D11_RESOURCE_MISC_BUFFER_ALLOW_RAW_VIEWS;
        static const UINT zeroArgs[4] = { 0, 0, 0, 0 };
        D3D11_SUBRESOURCE_DATA za = { zeroArgs, 0, 0 };
        ok = ok && SUCCEEDED(dev->CreateBuffer(&d, &za, &g_grArgsBuf));
        D3D11_UNORDERED_ACCESS_VIEW_DESC uv = {};
        uv.Format = DXGI_FORMAT_R32_TYPELESS;
        uv.ViewDimension = D3D11_UAV_DIMENSION_BUFFER;
        uv.Buffer.NumElements = 4;
        uv.Buffer.Flags = D3D11_BUFFER_UAV_FLAG_RAW;
        ok = ok && SUCCEEDED(dev->CreateUnorderedAccessView(g_grArgsBuf, &uv, &g_grArgsUav));
        d = {};
        d.ByteWidth = sizeof(kGrassSpecies);
        d.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        d.MiscFlags = D3D11_RESOURCE_MISC_BUFFER_STRUCTURED;
        d.StructureByteStride = 52 * 4;
        D3D11_SUBRESOURCE_DATA sd = { kGrassSpecies, 0, 0 };
        ok = ok && SUCCEEDED(dev->CreateBuffer(&d, &sd, &g_grSpeciesBuf)) &&
            SUCCEEDED(dev->CreateShaderResourceView(g_grSpeciesBuf, NULL, &g_grSpeciesSrv));
    }
    // states
    if (ok)
    {
        D3D11_SAMPLER_DESC s = {};
        s.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
        s.AddressU = s.AddressV = s.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
        s.MaxLOD = D3D11_FLOAT32_MAX;
        ok = SUCCEEDED(dev->CreateSamplerState(&s, &g_grSmpLinearClamp));
        s.AddressU = s.AddressV = s.AddressW = D3D11_TEXTURE_ADDRESS_WRAP;
        ok = ok && SUCCEEDED(dev->CreateSamplerState(&s, &g_grSmpLinearWrap));
        s.Filter = D3D11_FILTER_MIN_MAG_MIP_POINT;
        ok = ok && SUCCEEDED(dev->CreateSamplerState(&s, &g_grSmpPoint));
        D3D11_DEPTH_STENCIL_DESC ds = {};
        ds.DepthEnable = TRUE;
        ds.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ALL;
        ds.DepthFunc = D3D11_COMPARISON_GREATER_EQUAL;   // reversed Z, as Fox's grass
        ok = ok && SUCCEEDED(dev->CreateDepthStencilState(&ds, &g_grDss));
        D3D11_RASTERIZER_DESC rd = {};
        rd.FillMode = D3D11_FILL_SOLID;
        rd.CullMode = D3D11_CULL_NONE;
        rd.DepthClipEnable = TRUE;
        ok = ok && SUCCEEDED(dev->CreateRasterizerState(&rd, &g_grRs));
        D3D11_BLEND_DESC bd = {};
        for (int i = 0; i < 8; ++i) bd.RenderTarget[i].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
        ok = ok && SUCCEEDED(dev->CreateBlendState(&bd, &g_grBs));
    }
    ok = ok && SUCCEEDED(dev->CreateDeferredContext(0, &g_grDef));
    if (ok)
    {
        // the track mask stays empty in G1 (zero texture)
        g_grReady = 1;
        gr_log("mgsvcs_core: grass ready (ADR-0065 G1: cards with the rules, plants, ground field)");
    }
    else
    {
        g_grFailed = 1;
        gr_log("mgsvcs_core: grass FAILED to prepare (shaders or resources; see the water shader lines above)");
    }
    return g_grReady;
}

static int gr_is_terrain_ps(ID3D11PixelShader* ps)
{
    for (int i = 0; ps != NULL && i < GROUND_TERRAIN_SLOTS && g_gTerrainPs[i] != NULL; ++i)
    {
        if (g_gTerrainPs[i] == ps) return 1;
    }
    return 0;
}

// Copy a constant-buffer range bound at `slot` of a stage into `dst` (bytes from row `firstRow` of the binding).
static int gr_copy_cb(ID3D11DeviceContext* ctx, int ps, UINT slot, UINT firstRow, UINT bytes, ID3D11Buffer* dst, UINT dstOffset)
{
    ID3D11Buffer* cb = NULL;
    UINT f = 0, n = 0;
    ID3D11DeviceContext1* c1 = NULL;
    if (SUCCEEDED(ctx->QueryInterface(__uuidof(ID3D11DeviceContext1), (void**)&c1)) && c1 != NULL)
    {
        if (ps) c1->PSGetConstantBuffers1(slot, 1, &cb, &f, &n);
        else c1->VSGetConstantBuffers1(slot, 1, &cb, &f, &n);
        c1->Release();
    }
    else if (ps) ctx->PSGetConstantBuffers(slot, 1, &cb);
    else ctx->VSGetConstantBuffers(slot, 1, &cb);
    int ok = 0;
    if (cb != NULL && dst != NULL)
    {
        D3D11_BUFFER_DESC d = {};
        cb->GetDesc(&d);
        UINT from = f * 16u + firstRow * 16u;
        if (d.ByteWidth >= from + bytes)
        {
            D3D11_BOX box = { from, 0, 0, from + bytes, 1, 1 };
            ctx->CopySubresourceRegion(dst, 0, dstOffset, 0, 0, cb, 0, &box);
            ok = 1;
        }
    }
    gr_rel(cb);
    return ok;
}

// From the draw hooks (any context): copies of Fox's terrain inputs for the field, at most twice a second each.
static void grass_note_terrain(ID3D11DeviceContext* ctx)
{
    if (g_grMode == 0 || !g_grReady || t_lastVsCtx != ctx)
    {
        return;
    }
    double now = water_now();
    int kind = ground_terrain_kind(t_lastVs);
    if (kind == 2 && now - g_grTerrT > 0.5)
    {
        g_grTerrT = now;
        ID3D11ShaderResourceView* srv[2] = { NULL, NULL };
        ctx->VSGetShaderResources(0, 2, srv);
        if (srv[0] != NULL && srv[1] != NULL && gr_copy_cb(ctx, 0, 5, 0, 208, g_grTerrObjCb, 0) &&
            gr_copy_cb(ctx, 0, 4, 0, 128, g_grTerrMatCb, 0))
        {
            AcquireSRWLockExclusive(&g_grLock);
            if (srv[0] != g_grTileSrv) { gr_rel(g_grTileSrv); g_grTileSrv = srv[0]; srv[0] = NULL; }
            if (srv[1] != g_grAtlasSrv) { gr_rel(g_grAtlasSrv); g_grAtlasSrv = srv[1]; srv[1] = NULL; }
            ReleaseSRWLockExclusive(&g_grLock);
            InterlockedExchange(&g_grTerrSeen, 1);
        }
        gr_rel(srv[0]);
        gr_rel(srv[1]);
    }
    else if (kind == 1 && now - g_grLayersT > 0.5 && t_lastPsCtx == ctx && gr_is_terrain_ps(t_lastPs))
    {
        g_grLayersT = now;
        ID3D11ShaderResourceView* srv[3] = { NULL, NULL, NULL };
        ctx->PSGetShaderResources(6, 3, srv);   // t6 weight, t7 select, t8 layer -> class
        if (srv[0] != NULL && srv[1] != NULL && srv[2] != NULL && gr_copy_cb(ctx, 1, 4, 0, 64, g_grTerrPsCb, 0))
        {
            AcquireSRWLockExclusive(&g_grLock);
            for (int i = 0; i < 3; ++i)
            {
                if (srv[i] != g_grLayerSrv[i])
                {
                    gr_rel(g_grLayerSrv[i]);
                    g_grLayerSrv[i] = srv[i];
                    srv[i] = NULL;
                    if (i == 2) g_grClassPending = 1;   // a new class table: which map this is, read back on the immediate context
                }
            }
            ReleaseSRWLockExclusive(&g_grLock);
            InterlockedExchange(&g_grLayersSeen, 1);
        }
        for (int i = 0; i < 3; ++i) gr_rel(srv[i]);
    }
}

// The open record of a deferred context (made at its first grass draw: targets, viewport, scene constants). Lock held.
static GrRecord* gr_record_for(ID3D11DeviceContext* ctx, int open)
{
    for (int i = 0; i < GR_RECORDS; ++i)
    {
        if (g_grRec[i].state == 1 && g_grRec[i].ctx == ctx) return &g_grRec[i];
    }
    if (!open)
    {
        return NULL;
    }
    double now = water_now();
    GrRecord* best = NULL;
    for (int i = 0; i < GR_RECORDS && best == NULL; ++i)
    {
        if (g_grRec[i].state == 0) best = &g_grRec[i];
    }
    for (int i = 0; i < GR_RECORDS && best == NULL; ++i)
    {
        if (now - g_grRec[i].t > 2.0) best = &g_grRec[i];   // stale (its list never ran): reuse
    }
    if (best == NULL)
    {
        return NULL;
    }
    for (int k = 0; k < 3; ++k) gr_rel(best->rtv[k]);
    gr_rel(best->dsv);
    memset(best, 0, sizeof(*best));
    best->state = 1;
    best->ctx = ctx;
    best->t = now;
    return best;
}

static void gr_record_free(GrRecord* r)
{
    for (int k = 0; k < 3; ++k) gr_rel(r->rtv[k]);
    gr_rel(r->dsv);
    memset(r, 0, sizeof(*r));
}

// At a Fox grass draw with PLANTS on: copy its slice of Fox's instance buffer and its wind into the rings, in this
// context's command list (so the copies run, on the GPU, right where this draw runs).
static void gr_record_draw(ID3D11DeviceContext* ctx, UINT instances, UINT startInstance)
{
    ID3D11Buffer* vb = NULL;
    UINT stride = 0, off = 0;
    ctx->IAGetVertexBuffers(3, 1, &vb, &stride, &off);
    if (vb == NULL || stride != 64 || instances == 0 || instances > GR_RING_COPIES / 4)
    {
        gr_rel(vb);
        return;
    }
    D3D11_BUFFER_DESC vd = {};
    vb->GetDesc(&vd);
    UINT from = off + startInstance * 64u, to = from + instances * 64u;
    if (to > vd.ByteWidth)
    {
        gr_rel(vb);
        return;
    }
    AcquireSRWLockExclusive(&g_grLock);
    GrRecord* r = gr_record_for(ctx, 1);
    int first = r != NULL && r->n == 0;
    int slotOk = r != NULL && r->n < GR_REC_RANGES;
    UINT at = 0, wind = 0;
    if (slotOk)
    {
        // contiguous in the ring: wrap to the start when the range would cross the end
        UINT head = (UINT)g_grCopyHead % GR_RING_COPIES;
        if (head + instances > GR_RING_COPIES) head = 0;
        at = head;
        g_grCopyHead = (LONG)((head + instances) % GR_RING_COPIES);
        wind = (UINT)g_grWindHead % GR_RING_WIND;
        g_grWindHead = (LONG)((wind + 1u) % GR_RING_WIND);
        r->r[r->n].at = at;
        r->r[r->n].count = instances;
        r->r[r->n].wind = wind;
        r->n++;
    }
    int scene = -1;
    if (first)
    {
        scene = (int)((UINT)g_grSceneHead % GR_SCENE_SLOTS);
        g_grSceneHead = (LONG)((scene + 1) % GR_SCENE_SLOTS);
        r->scene = scene;
        ctx->OMGetRenderTargets(3, r->rtv, &r->dsv);
        UINT nvp = 1;
        ctx->RSGetViewports(&nvp, &r->vp);
    }
    ReleaseSRWLockExclusive(&g_grLock);
    if (slotOk)
    {
        D3D11_BOX box = { from, 0, 0, to, 1, 1 };
        ctx->CopySubresourceRegion(g_grCopyRing, 0, at * 64u, 0, 0, vb, 0, &box);
        gr_copy_cb(ctx, 0, 4, 2, 48, g_grWindRing, wind * 48u);   // cVSMaterial rows 2..4: this draw's wind
        InterlockedAdd(&g_grCopies, (LONG)instances);
    }
    if (scene >= 0)
    {
        gr_copy_cb(ctx, 0, 2, 0, kSceneCbBytes, g_grSceneCb[scene], 0);   // cVSScene (the jittered copy when DLAA jitters)
    }
    gr_rel(vb);
}

// Inside the draw hook's JitterScope, before the ground's own swaps: a Fox grass draw with our card shaders (and, with
// PLANTS on, its copies recorded). Returns 1 when it drew.
static int grass_draw(ID3D11DeviceContext* ctx, void* fn, UINT count, UINT instances, UINT start, INT base, UINT startInstance)
{
    if (g_grMode == 0 || !g_grReady || fn == NULL || t_lastVsCtx != ctx || !ground_is_grass(t_lastVs))
    {
        return 0;
    }
    double now = water_now();
    if (now - g_grEyeT > 0.25)
    {
        g_grEyeT = now;
        gr_copy_cb(ctx, 0, 2, 0, kSceneCbBytes, g_grEyeCb, 0);   // read back on the immediate context (gr_eye_readback)
    }
    int plants = g_grMode == 2 && g_grMap == 1 && g_grFieldLive;
    if (plants && ctx->GetType() == D3D11_DEVICE_CONTEXT_DEFERRED)
    {
        gr_record_draw(ctx, instances, startInstance);
    }
    ID3D11VertexShader* foxVs = t_lastVs;
    foxVs->AddRef();
    ID3D11PixelShader* foxPs = NULL;
    ctx->PSGetShader(&foxPs, NULL, NULL);
    ID3D11Buffer* oVsCb = NULL;
    ID3D11Buffer* oPsCb = NULL;
    UINT vF = 0, vN = 0, pF = 0, pN = 0;
    ID3D11DeviceContext1* c1 = NULL;
    if (SUCCEEDED(ctx->QueryInterface(__uuidof(ID3D11DeviceContext1), (void**)&c1)) && c1 != NULL)
    {
        c1->VSGetConstantBuffers1(13, 1, &oVsCb, &vF, &vN);
        c1->PSGetConstantBuffers1(13, 1, &oPsCb, &pF, &pN);
    }
    else
    {
        ctx->VSGetConstantBuffers(13, 1, &oVsCb);
        ctx->PSGetConstantBuffers(13, 1, &oPsCb);
    }
    ID3D11ShaderResourceView* oSrv = NULL;
    ID3D11SamplerState* oSmp = NULL;
    ctx->VSGetShaderResources(6, 1, &oSrv);
    ctx->VSGetSamplers(1, 1, &oSmp);
    ID3D11Buffer* cb = plants ? g_grCardCb : g_grPlaceCb;
    ctx->VSSetConstantBuffers(13, 1, &cb);
    ctx->PSSetConstantBuffers(13, 1, &cb);
    ctx->VSSetShaderResources(6, 1, &g_grField.s);
    ctx->VSSetSamplers(1, 1, &g_grSmpLinearClamp);
    ctx->VSSetShader(g_grCardVs, NULL, 0);
    ctx->PSSetShader(g_grCardPs, NULL, 0);
    reinterpret_cast<DrawIndexedInstancedFn>(fn)(ctx, count, instances, start, base, startInstance);
    InterlockedIncrement(&g_grDraws);
    ctx->VSSetShader(foxVs, NULL, 0);
    ctx->PSSetShader(foxPs, NULL, 0);
    if (oVsCb != NULL && c1 != NULL) c1->VSSetConstantBuffers1(13, 1, &oVsCb, &vF, &vN);
    else ctx->VSSetConstantBuffers(13, 1, &oVsCb);
    if (oPsCb != NULL && c1 != NULL) c1->PSSetConstantBuffers1(13, 1, &oPsCb, &pF, &pN);
    else ctx->PSSetConstantBuffers(13, 1, &oPsCb);
    ctx->VSSetShaderResources(6, 1, &oSrv);
    ctx->VSSetSamplers(1, 1, &oSmp);
    gr_rel(oVsCb);
    gr_rel(oPsCb);
    gr_rel(oSrv);
    gr_rel(oSmp);
    gr_rel(foxPs);
    gr_rel(foxVs);
    if (c1 != NULL) c1->Release();
    return 1;
}

static void grass_on_finish(ID3D11DeviceContext* ctx, ID3D11CommandList* list)
{
    if (g_grMode != 2 || list == NULL)
    {
        return;
    }
    AcquireSRWLockExclusive(&g_grLock);
    GrRecord* r = gr_record_for(ctx, 0);
    if (r != NULL)
    {
        r->state = 2;
        r->list = list;
        r->t = water_now();
    }
    ReleaseSRWLockExclusive(&g_grLock);
}

// The camera of the last grass draw: its cVSScene copy, staged and read back a frame or two later (immediate context).
static void gr_eye_readback(ID3D11DeviceContext* imm)
{
    if (g_grEyeStaged)
    {
        D3D11_MAPPED_SUBRESOURCE m = {};
        if (SUCCEEDED(imm->Map(g_grEyeStage, 0, D3D11_MAP_READ, D3D11_MAP_FLAG_DO_NOT_WAIT, &m)))
        {
            const float* sc = (const float*)m.pData;
            float e[3] = { sc[80], sc[81], sc[82] };
            float v[3];
            for (int k = 0; k < 3; ++k)   // eye = -R^T t from the view rows 8..10
            {
                v[k] = -(sc[32 + k] * sc[35] + sc[36 + k] * sc[39] + sc[40 + k] * sc[43]);
            }
            imm->Unmap(g_grEyeStage, 0);
            g_grEyeStaged = 0;
            if (e[0] == e[0] && e[2] == e[2] && fabsf(e[0]) < 1e5f && fabsf(e[2]) < 1e5f && (e[0] != 0.0f || e[2] != 0.0f))
            {
                memcpy(g_grEye, e, sizeof(e));
                memcpy(g_grEyeView, v, sizeof(v));
                InterlockedExchange(&g_grEyeOk, 1);
            }
        }
        return;
    }
    if (g_grEyeT > 0.0)
    {
        imm->CopyResource(g_grEyeStage, g_grEyeCb);
        g_grEyeStaged = 1;
    }
}

// Which map: layer 0's class in Fox's class table (21 Africa, 20 Afghanistan), read back on the immediate context.
static void gr_map_readback(ID3D11DeviceContext* imm, ID3D11Device* dev)
{
    if (g_grClassStage != NULL && g_grClassPending == 2)
    {
        D3D11_MAPPED_SUBRESOURCE m = {};
        if (SUCCEEDED(imm->Map(g_grClassStage, 0, D3D11_MAP_READ, D3D11_MAP_FLAG_DO_NOT_WAIT, &m)))
        {
            unsigned char c = ((const unsigned char*)m.pData)[2];   // BGRA: the class is stored in R (byte 2)
            imm->Unmap(g_grClassStage, 0);
            int map = c == 21 ? 1 : (c == 20 ? 0 : -1);
            if (map != g_grMap)
            {
                char line[120];
                _snprintf_s(line, sizeof(line), _TRUNCATE, "mgsvcs_core: grass map %s (layer 0 class %u)%s",
                    map == 1 ? "Africa" : (map == 0 ? "Afghanistan" : "unknown"), (unsigned)c,
                    map == 1 ? "" : ": plants off (the species table is Africa's)");
                gr_log(line);
            }
            g_grMap = map;
            g_grClassPending = 0;
        }
        return;
    }
    if (g_grClassPending == 1)
    {
        ID3D11ShaderResourceView* s = NULL;
        AcquireSRWLockShared(&g_grLock);
        s = g_grLayerSrv[2];
        if (s != NULL) s->AddRef();
        ReleaseSRWLockShared(&g_grLock);
        if (s == NULL) return;
        ID3D11Resource* res = NULL;
        s->GetResource(&res);
        ID3D11Texture2D* tex = NULL;
        if (res != NULL) res->QueryInterface(__uuidof(ID3D11Texture2D), (void**)&tex);
        if (tex != NULL)
        {
            D3D11_TEXTURE2D_DESC d = {};
            tex->GetDesc(&d);
            gr_rel(g_grClassStage);
            d.MipLevels = 1;
            d.ArraySize = 1;
            d.BindFlags = 0;
            d.MiscFlags = 0;
            d.Usage = D3D11_USAGE_STAGING;
            d.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
            if (SUCCEEDED(dev->CreateTexture2D(&d, NULL, &g_grClassStage)))
            {
                imm->CopySubresourceRegion(g_grClassStage, 0, 0, 0, 0, tex, 0, NULL);
                g_grClassPending = 2;
            }
        }
        gr_rel(tex);
        gr_rel(res);
        gr_rel(s);
    }
}

// The ground field round the camera, recorded into our own context c: river map -> water levels, then base, blurs, final.
// Returns 1 when it recorded a build.
static int gr_field_build(ID3D11DeviceContext* dc, const float* eye)
{
    if (!g_grTerrSeen || !g_grLayersSeen)
    {
        return 0;
    }
    double now = water_now();
    float dx = eye[0] - g_grFieldEye[0], dz = eye[2] - g_grFieldEye[2];
    if (g_grFieldLive && now - g_grFieldT < 0.5 && dx * dx + dz * dz < 16.0f * 16.0f)
    {
        return 0;
    }
    g_grFieldT = now;
    g_grFieldEye[0] = eye[0];
    g_grFieldEye[2] = eye[2];
    const int N = GR_FIELD_N;
    const float cell = GR_FIELD_CELL;
    g_grFieldX0 = (floorf(eye[0] / cell) - N / 2) * cell;
    g_grFieldZ0 = (floorf(eye[2] / cell) - N / 2) * cell;
    float fc[16] = { g_grFieldX0, g_grFieldZ0, cell, (float)N, 0, 0, 0, 0 };
    memcpy(fc + 8, kGrassFieldTuning, sizeof(kGrassFieldTuning));
    AcquireSRWLockShared(&g_grLock);
    ID3D11ShaderResourceView* tile = g_grTileSrv, * atlas = g_grAtlasSrv;
    ID3D11ShaderResourceView* lay[3] = { g_grLayerSrv[0], g_grLayerSrv[1], g_grLayerSrv[2] };
    if (tile) tile->AddRef();
    if (atlas) atlas->AddRef();
    for (int i = 0; i < 3; ++i) if (lay[i]) lay[i]->AddRef();
    ReleaseSRWLockShared(&g_grLock);
    if (tile == NULL || atlas == NULL || lay[0] == NULL || lay[1] == NULL || lay[2] == NULL)
    {
        gr_rel(tile);
        gr_rel(atlas);
        for (int i = 0; i < 3; ++i) gr_rel(lay[i]);
        return 0;
    }
    auto run = [&](ID3D11ComputeShader* cs, ID3D11UnorderedAccessView* u) {
        dc->CSSetShader(cs, NULL, 0);
        dc->CSSetUnorderedAccessViews(0, 1, &u, NULL);
        dc->Dispatch((N + 7) / 8, (N + 7) / 8, 1);
        ID3D11UnorderedAccessView* nu = NULL;
        dc->CSSetUnorderedAccessViews(0, 1, &nu, NULL);
    };
    auto setFc = [&](float r, float axis) {
        fc[4] = r;
        fc[5] = axis;
        dc->UpdateSubresource(g_grFieldCb, 0, NULL, fc, 0, 0);
    };
    ID3D11ShaderResourceView* none[16] = {};
    dc->ClearState();
    ID3D11Buffer* cbs[9] = { g_grFieldCb, NULL, NULL, NULL, g_grTerrPsCb, NULL, g_grTerrObjCb, g_grTerrMatCb,
        g_river3Cb };
    dc->CSSetConstantBuffers(0, 9, cbs);
    ID3D11SamplerState* smp[5] = { NULL, NULL, g_grSmpPoint, g_grSmpLinearWrap, g_grSmpLinearWrap };
    dc->CSSetSamplers(0, 5, smp);
    // water levels from the river map (none without it)
    setFc(0, 0);
    if (g_waterRiverFlowSrv != NULL && g_river3Cb != NULL)
    {
        dc->CSSetShaderResources(0, 1, &g_waterRiverFlowSrv);
        run(g_grFieldCs[0], g_grLevel.u);
        dc->CSSetShaderResources(0, 16, none);
    }
    else
    {
        const float noWater[4] = { -1e4f, -1e4f, -1e4f, -1e4f };
        dc->ClearUnorderedAccessViewFloat(g_grLevel.u, noWater);
    }
    ID3D11ShaderResourceView* srv[11] = { NULL, NULL, NULL, NULL, tile, atlas, lay[0], lay[1], lay[2], g_grLevel.s, g_grTrack.s };
    dc->CSSetShaderResources(0, 11, srv);
    run(g_grFieldCs[1], g_grBase.u);
    dc->CSSetShaderResources(0, 16, none);
    for (int pass = 0; pass < 2; ++pass)
    {
        float r = pass == 0 ? 6.0f : 24.0f;
        setFc(r, 0);
        dc->CSSetShaderResources(11, 1, &g_grBase.s);
        run(g_grFieldCs[2], g_grTmp.u);
        dc->CSSetShaderResources(0, 16, none);
        setFc(r, 1);
        dc->CSSetShaderResources(11, 1, &g_grTmp.s);
        run(g_grFieldCs[2], pass == 0 ? g_grNear.u : g_grFar.u);
        dc->CSSetShaderResources(0, 16, none);
    }
    dc->CSSetShaderResources(0, 11, srv);
    dc->CSSetShaderResources(11, 1, &g_grNear.s);
    dc->CSSetShaderResources(12, 1, &g_grFar.s);
    dc->CSSetShaderResources(13, 1, &g_grBase.s);
    run(g_grFieldCs[3], g_grField.u);
    dc->ClearState();
    gr_rel(tile);
    gr_rel(atlas);
    for (int i = 0; i < 3; ++i) gr_rel(lay[i]);
    // the window into cGrassPlace (both copies)
    g_grPlace[16] = g_grFieldX0;
    g_grPlace[17] = g_grFieldZ0;
    g_grPlace[18] = N * cell;
    g_grPlace[19] = 1.0f;
    float noFade[28];
    memcpy(noFade, g_grPlace, sizeof(noFade));
    noFade[24] = noFade[25] = 0.0f;
    dc->UpdateSubresource(g_grCardCb, 0, NULL, g_grPlace, 0, 0);
    dc->UpdateSubresource(g_grPlaceCb, 0, NULL, noFade, 0, 0);
    g_grFieldLive = 1;
    InterlockedIncrement(&g_grFieldBuilds);
    return 1;
}

// Run what was recorded into our context on the immediate one, Fox's state restored afterwards (original functions:
// our own list does not go through the plugin's hooks).
static void gr_submit(ID3D11DeviceContext* imm)
{
    FinishCommandListFn finish = reinterpret_cast<FinishCommandListFn>(find_vtable_orig(g_finishOrig, g_grDef));
    ExecuteCommandListFn exec = reinterpret_cast<ExecuteCommandListFn>(find_vtable_orig(g_executeOrig, imm));
    ID3D11CommandList* cl = NULL;
    HRESULT hr = finish != NULL ? finish(g_grDef, FALSE, &cl) : g_grDef->FinishCommandList(FALSE, &cl);
    if (SUCCEEDED(hr) && cl != NULL)
    {
        if (exec != NULL) exec(imm, cl, TRUE);
        else imm->ExecuteCommandList(cl, TRUE);
    }
    gr_rel(cl);
}

// The plant pass: every pending record's ranges -> range table -> one compaction -> one indirect draw into the
// G-buffer targets the grass drew into. Immediate context, between Fox's command lists (its state is reset after).
static void gr_plant_pass(ID3D11DeviceContext* imm)
{
    GrRecord* recs[GR_RECORDS];
    int nr = 0;
    AcquireSRWLockExclusive(&g_grLock);
    for (int i = 0; i < GR_RECORDS; ++i)
    {
        if (g_grRec[i].state == 3) recs[nr++] = &g_grRec[i];
    }
    for (int a = 1; a < nr; ++a)   // in the order their lists ran
    {
        for (int b = a; b > 0 && recs[b]->pendingOrder < recs[b - 1]->pendingOrder; --b)
        {
            GrRecord* t = recs[b];
            recs[b] = recs[b - 1];
            recs[b - 1] = t;
        }
    }
    ReleaseSRWLockExclusive(&g_grLock);
    if (nr == 0)
    {
        return;
    }
    GrRecord* last = recs[nr - 1];
    ID3D11DeviceContext* dc = g_grDef;
    int recorded = 0;
    if (g_grEyeOk)
    {
        float eye[3] = { g_grEye[0], g_grEye[1], g_grEye[2] };
        recorded |= gr_field_build(dc, eye);
    }
    if (g_grMode == 2 && g_grMap == 1 && g_grFieldLive && last->rtv[0] != NULL && last->dsv != NULL)
    {
        // the range table (80 B per range: at, unused mesh row, wind rows copied in from the wind ring)
        static float table[GR_MAX_RANGES * 20];
        UINT nRanges = 0, total = 0;
        for (int k = 0; k < nr; ++k)
        {
            for (int j = 0; j < recs[k]->n && nRanges < GR_MAX_RANGES; ++j)
            {
                const GrRange& g = recs[k]->r[j];
                UINT at[4] = { g.at * 64u, g.count, total, 0 };
                memcpy(&table[nRanges * 20], at, 16);
                memset(&table[nRanges * 20 + 4], 0, 64);
                total += g.count;
                ++nRanges;
            }
        }
        if (nRanges > 0)
        {
            dc->ClearState();
            dc->UpdateSubresource(g_grRangeBuf, 0, NULL, table, 0, 0);   // the whole table: no box on a deferred context
            UINT idx = 0;
            for (int k = 0; k < nr; ++k)
            {
                for (int j = 0; j < recs[k]->n && idx < nRanges; ++j, ++idx)
                {
                    D3D11_BOX wb = { recs[k]->r[j].wind * 48u, 0, 0, recs[k]->r[j].wind * 48u + 48u, 1, 1 };
                    dc->CopySubresourceRegion(g_grRangeBuf, 0, idx * 80u + 32u, 0, 0, g_grWindRing, 0, &wb);
                }
            }
            g_grBlade[6] = g_grRange;
            g_grBlade[8] = (float)kGrassSpeciesCount;
            g_grBlade[9] = (float)g_grDebug;
            dc->UpdateSubresource(g_grBladeCb, 0, NULL, g_grBlade, 0, 0);
            UINT lc[4] = { nRanges, total, GR_LIST_MAX, 0 };
            dc->UpdateSubresource(g_grListCb, 0, NULL, lc, 0, 0);
            UINT perEl = 6u * ((UINT)g_grBlade[1] - 1u) + 3u;
            UINT args[4] = { (UINT)g_grBlade[0] * perEl, 0, 0, 0 };
            dc->UpdateSubresource(g_grArgsBuf, 0, NULL, args, 0, 0);
            ID3D11Buffer* scene = g_grSceneCb[last->scene];
            // compaction
            ID3D11Buffer* cbs[14] = {};
            cbs[0] = g_grListCb;
            cbs[2] = scene;
            cbs[11] = g_grBladeCb;
            cbs[13] = g_grPlaceCb;
            dc->CSSetConstantBuffers(0, 14, cbs);
            ID3D11ShaderResourceView* cs[10] = { g_grCopyRingSrv, NULL, NULL, NULL, NULL, NULL, g_grField.s, NULL, g_grRangeSrv,
                g_grSpeciesSrv };
            dc->CSSetShaderResources(0, 10, cs);
            dc->CSSetSamplers(1, 1, &g_grSmpLinearClamp);
            ID3D11UnorderedAccessView* u[2] = { g_grListUav, g_grArgsUav };
            dc->CSSetUnorderedAccessViews(0, 2, u, NULL);
            dc->CSSetShader(g_grCompactCs, NULL, 0);
            dc->Dispatch((total + 63u) / 64u, 1, 1);
            ID3D11UnorderedAccessView* nu[2] = {};
            dc->CSSetUnorderedAccessViews(0, 2, nu, NULL);
            ID3D11ShaderResourceView* none[10] = {};
            dc->CSSetShaderResources(0, 10, none);
            // the one draw
            dc->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
            dc->IASetInputLayout(NULL);
            dc->VSSetShader(g_grPlantVs, NULL, 0);
            dc->PSSetShader(g_grPlantPs, NULL, 0);
            ID3D11Buffer* vcb[14] = {};
            vcb[2] = scene;
            vcb[11] = g_grBladeCb;
            vcb[13] = g_grPlaceCb;
            dc->VSSetConstantBuffers(0, 14, vcb);
            ID3D11Buffer* pcb[14] = {};
            pcb[4] = g_grPsMatCb;
            pcb[11] = g_grBladeCb;
            pcb[13] = g_grPlaceCb;
            dc->PSSetConstantBuffers(0, 14, pcb);
            ID3D11ShaderResourceView* vs[10] = { NULL, NULL, NULL, NULL, NULL, NULL, g_grField.s, g_grListSrv, g_grRangeSrv,
                g_grSpeciesSrv };
            dc->VSSetShaderResources(0, 10, vs);
            dc->VSSetSamplers(1, 1, &g_grSmpLinearClamp);
            dc->RSSetState(g_grRs);
            dc->RSSetViewports(1, &last->vp);
            dc->OMSetDepthStencilState(g_grDss, 0);
            dc->OMSetBlendState(g_grBs, NULL, 0xffffffff);
            dc->OMSetRenderTargets(3, last->rtv, last->dsv);
            // into OUR list, after the compaction it reads (the first build drew on the immediate context: uninitialised
            // arguments with Fox's state, device hung 2026-10-25)
            DrawIndirectFn draw = reinterpret_cast<DrawIndirectFn>(find_vtable_orig(g_diIndOrig, dc));
            if (draw != NULL) draw(dc, g_grArgsBuf, 0);
            else dc->DrawInstancedIndirect(g_grArgsBuf, 0);
            dc->ClearState();
            InterlockedIncrement(&g_grPasses);
            recorded = 1;
        }
    }
    if (recorded)
    {
        gr_submit(imm);
    }
    AcquireSRWLockExclusive(&g_grLock);
    for (int k = 0; k < nr; ++k) gr_record_free(recs[k]);
    ReleaseSRWLockExclusive(&g_grLock);
}

static void gr_log_tick(void)
{
    double now = water_now();
    if (now - g_grLogT < 5.0)
    {
        return;
    }
    g_grLogT = now;
    char line[320];
    _snprintf_s(line, sizeof(line), _TRUNCATE,
        "mgsvcs_core: grass (5 s): mode %d, map %s, field %s (builds %ld), card draws %ld, plant passes %ld, copies %ld, "
        "lists without a record %ld, terrain copies %ld/%ld, eye (%.1f, %.1f, %.1f) view eye (%.1f, %.1f, %.1f)", g_grMode, g_grMap == 1 ? "Africa" : (g_grMap == 0 ? "Afghanistan" : "unknown"),
        g_grFieldLive ? "live" : "not yet", InterlockedExchange(&g_grFieldBuilds, 0), InterlockedExchange(&g_grDraws, 0),
        InterlockedExchange(&g_grPasses, 0), InterlockedExchange(&g_grCopies, 0), InterlockedExchange(&g_grNoRecord, 0),
        (long)g_grTerrSeen, (long)g_grLayersSeen, g_grEye[0], g_grEye[1], g_grEye[2], g_grEyeView[0], g_grEyeView[1],
        g_grEyeView[2]);
    gr_log(line);
}

// ExecuteCommandList on the immediate context, before Fox's call: prepare at the first one, and run the plant pass
// before the first list that drew no grass after lists that did (Fox's terrain list follows its grass lists).
static void grass_before_execute(ID3D11DeviceContext* ctx, ID3D11CommandList* list)
{
    if (g_grMode == 0 || ctx->GetType() != D3D11_DEVICE_CONTEXT_IMMEDIATE)
    {
        return;
    }
    if (!g_grReady && !g_grFailed)
    {
        ID3D11Device* dev = NULL;
        ctx->GetDevice(&dev);
        if (dev != NULL) grass_prepare(dev);
        gr_rel(dev);
        return;
    }
    gr_log_tick();
    ID3D11Device* dev = NULL;
    ctx->GetDevice(&dev);
    if (dev != NULL) gr_map_readback(ctx, dev);
    gr_rel(dev);
    gr_eye_readback(ctx);
    int hasRecord = 0, pending = 0;
    AcquireSRWLockShared(&g_grLock);
    for (int i = 0; i < GR_RECORDS; ++i)
    {
        hasRecord |= g_grRec[i].state == 2 && g_grRec[i].list == list;
        pending |= g_grRec[i].state == 3;
    }
    ReleaseSRWLockShared(&g_grLock);
    if (!hasRecord && pending)
    {
        gr_plant_pass(ctx);
    }
    else if (!pending && g_grEyeOk)
    {
        // the field on its own schedule (PLACED, or before any plants): from the camera of the last grass draw
        float eye[3] = { g_grEye[0], g_grEye[1], g_grEye[2] };
        if (gr_field_build(g_grDef, eye))
        {
            gr_submit(ctx);
        }
    }
}

static void grass_after_execute(ID3D11DeviceContext* ctx, ID3D11CommandList* list)
{
    if (g_grMode == 0 || ctx->GetType() != D3D11_DEVICE_CONTEXT_IMMEDIATE)
    {
        return;
    }
    AcquireSRWLockExclusive(&g_grLock);
    for (int i = 0; i < GR_RECORDS; ++i)
    {
        if (g_grRec[i].state == 2 && g_grRec[i].list == list)
        {
            g_grRec[i].state = 3;
            g_grRec[i].pendingOrder = g_grPendingNext++;
        }
    }
    ReleaseSRWLockExclusive(&g_grLock);
}
