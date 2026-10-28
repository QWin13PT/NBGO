// Voxel GI v2 (ADR-0068 V2, 2026-10-26): the voxel world owns the shade. Off by default: Light > Global Illumination: VOXEL 2
// ([ui] bounce_light = 3, [vgi2] enable); OFF / VOXEL / SCREEN run exactly as before.
// Chosen offline in V0 (tests/ref/ref_trace.cpp REF_VOXGI, tools/vgi_v0.py; analysis/voxel_gi_v2_plan.md): a surface cache per
// side of every 25 cm voxel cell, in world space (no screen-space history), read at each pixel in place of the game's ambient.
// On (needs the voxel world on; the 6 cm bricks come on with it, mgsvcs_probes.h pg_bricks_on):
//  - at the lighting combine, after the voxel world's upkeep (gi_draw): vgi2_cs.hlsl VGI2_INJECT (a quarter of the pixels a frame
//    write their side: albedo, point, normal), probe_blocks_cs.hlsl (empty 4 x 4 x 4 blocks for the rays) and VGI2_UPDATE
//    ([vgi2] cells_per_frame pool cells a frame, round-robin: sun from the game's shadow cascades, lamps from the lamp memory,
//    [vgi2] rays cosine rays through the voxel world, blended with tau [vgi2] tau s);
//  - at Fox's ambient pass (amb_after_draw): VGI2_APPLY (every pixel: the cache of the sides around it by its normal) and
//    probe_apply_ps.hlsl into the diffuse light buffer: ambient = Fox x (1 - coverage) + ours x coverage (lamps and the sun are
//    added after it by Fox, as before);
//  - the combine (t29 + its probe-GI row, b94d5406d4afc98b-ps_replace.hlsl): no screen-space AO on our light and no screen-space /
//    voxel bounce where it holds the ambient (V0: the game's AO on top of the cache lost half its accuracy).
// Memory: an index per voxel slot (6 x 1 M uints, 25 MB) and a pool of [vgi2] capacity cells of 208 bytes (524288: 109 MB).
// First-version limits (ADR-0068 amendment 2): Mother Base's buildings are filed as characters (V1), so there the game's ambient
// stays; surfaces never seen are grey; no cloud shadow on the cache's sun.
// Included by mgsvcs_core.cpp after mgsvcs_probe_light.h; g_vg2Enable sits before mgsvcs_probes.h (the bricks read it).
#pragma once

struct Vg2Cb
{
    float v0[4];   // frame, cells a frame, rays a side, tau
    float v1[4];   // frame time, first cell, sky scale, strength
    float v2[4];   // shadow map bound, grey of unseen surfaces, capacity, -
    float v3[4];   // lamp scale, sun scale, pixel jitter, -
};

static const UINT kVg2CellBytes = 208u;
static const UINT kVg2Slots = 6u * 128u * 64u * 128u;
static UINT g_vg2Capacity = 524288u;     // [vgi2] capacity: pool cells
static int g_vg2CellsPerFrame = 32768;   // [vgi2] cells_per_frame
static int g_vg2Rays = 4;                // [vgi2] rays: per side and update
static float g_vg2Tau = 1.5f;            // [vgi2] tau (s): the cache's time constant
static float g_vg2Strength = 1.0f;       // [vgi2] strength
static int g_vg2Log = 1;                 // [vgi2] log: a line every 30 s while it runs
static int g_vg2View = 0;                // developer view (not saved): 1 = its light alone on the surfaces, 2 = on grey

static int g_vg2Tried = 0;
static int g_vg2Failed = 0;
static const char* g_vg2WhyNot = "";
static ID3D11Buffer* g_vg2IndexBuf = NULL;
static ID3D11UnorderedAccessView* g_vg2IndexUav = NULL;
static ID3D11ShaderResourceView* g_vg2IndexSrv = NULL;
static ID3D11Buffer* g_vg2PoolBuf = NULL;
static ID3D11UnorderedAccessView* g_vg2PoolUav = NULL;
static ID3D11ShaderResourceView* g_vg2PoolSrv = NULL;
static ID3D11Buffer* g_vg2CountBuf = NULL;
static ID3D11UnorderedAccessView* g_vg2CountUav = NULL;
static ID3D11ShaderResourceView* g_vg2CountSrv = NULL;
static ID3D11Buffer* g_vg2BlkBuf = NULL;
static ID3D11UnorderedAccessView* g_vg2BlkUav = NULL;
static ID3D11ShaderResourceView* g_vg2BlkSrv = NULL;
static ID3D11Buffer* g_vg2BlkDynBuf = NULL;           // the per-frame layer's empty blocks (the rays stop at it too)
static ID3D11UnorderedAccessView* g_vg2BlkDynUav = NULL;
static ID3D11ShaderResourceView* g_vg2BlkDynSrv = NULL;
static ID3D11Buffer* g_vg2CountStage[2] = { NULL, NULL };
static int g_vg2CountCopied[2] = { 0, 0 };
static ID3D11Buffer* g_vg2Cb = NULL;
static ID3D11Texture2D* g_vg2Tex = NULL;            // our ambient per pixel (full res, rgba16f: rgb light, a coverage)
static ID3D11UnorderedAccessView* g_vg2TexUav = NULL;
static ID3D11ShaderResourceView* g_vg2TexSrv = NULL;
static UINT g_vg2TexW = 0;
static UINT g_vg2TexH = 0;
static ID3D11ComputeShader* g_vg2InjectCs = NULL;
static ID3D11ComputeShader* g_vg2UpdateCs = NULL;
static ID3D11ComputeShader* g_vg2ApplyCs = NULL;
static ID3D11ComputeShader* g_vg2BlocksCs = NULL;
static ID3D11PixelShader* g_vg2ApplyPs = NULL;
static ID3D11BlendState* g_vg2Blend = NULL;
static int g_vg2NeedClear = 1;
static UINT g_vg2Frame = 0;
static UINT g_vg2Next = 0;
static LARGE_INTEGER g_vg2LastQpc = {};
static float g_vg2Dt = 0.025f;
static DWORD g_vg2UpdateTick = 0;
static volatile LONG g_vg2ApplyFresh = 0;    // the apply drew this frame: the combine reads its coverage (t29)
static volatile LONG g_vg2Updates = 0;       // menu status
static volatile LONG g_vg2Applies = 0;
static volatile LONG g_vg2Used = 0;          // pool cells in use (read back)
static DWORD g_vg2LogTick = 0;

static int vg2_parse_key(const char* section, const char* line, const char* eq)
{
    if (_stricmp(section, "vgi2") != 0)
    {
        return 0;
    }
    if (strstr(line, "enable"))
    {
        g_vg2Enable = atoi(eq + 1) != 0 ? 1 : 0;
    }
    else if (strstr(line, "capacity"))
    {
        const long v = atol(eq + 1);
        g_vg2Capacity = (UINT)(v < 16384 ? 16384 : (v > 2097152 ? 2097152 : v));
    }
    else if (strstr(line, "cells_per_frame"))
    {
        const int v = atoi(eq + 1);
        g_vg2CellsPerFrame = v < 1024 ? 1024 : (v > 262144 ? 262144 : v);
    }
    else if (strstr(line, "rays"))
    {
        const int v = atoi(eq + 1);
        g_vg2Rays = v < 1 ? 1 : (v > 64 ? 64 : v);
    }
    else if (strstr(line, "tau"))
    {
        const float v = (float)atof(eq + 1);
        g_vg2Tau = v < 0.1f ? 0.1f : (v > 30.0f ? 30.0f : v);
    }
    else if (strstr(line, "strength"))
    {
        const float v = (float)atof(eq + 1);
        g_vg2Strength = v < 0.0f ? 0.0f : (v > 4.0f ? 4.0f : v);
    }
    else if (strstr(line, "log"))
    {
        g_vg2Log = atoi(eq + 1) != 0 ? 1 : 0;
    }
    else
    {
        return 0;
    }
    return 1;
}

static int vg2_wanted(void)
{
    return g_vg2Enable && g_giLive && !g_vg2Failed;
}

static int vg2_ensure(ID3D11Device* dev)
{
    if (g_vg2Failed || dev == NULL)
    {
        return 0;
    }
    if (g_vg2Tried)
    {
        return g_vg2PoolBuf != NULL;
    }
    g_vg2Tried = 1;
    D3D_SHADER_MACRO none[1] = { { NULL, NULL } };
    D3D_SHADER_MACRO mi[2] = { { "VGI2_INJECT", "1" }, { NULL, NULL } };
    D3D_SHADER_MACRO mu[2] = { { "VGI2_UPDATE", "1" }, { NULL, NULL } };
    D3D_SHADER_MACRO ma[2] = { { "VGI2_APPLY", "1" }, { NULL, NULL } };
    g_vg2InjectCs = gi_compile_cs(dev, "vgi2_cs.hlsl", mi);
    g_vg2UpdateCs = gi_compile_cs(dev, "vgi2_cs.hlsl", mu);
    g_vg2ApplyCs = gi_compile_cs(dev, "vgi2_cs.hlsl", ma);
    g_vg2BlocksCs = gi_compile_cs(dev, "probe_blocks_cs.hlsl", none);
    ID3DBlob* blob = NULL;
    g_inCreateMagenta = 1;
    if (cs_compile(dev, "probe_apply_ps.hlsl", "ps_5_0", none, &blob) && blob != NULL && g_origCreatePs != NULL)
    {
        g_origCreatePs(dev, blob->GetBufferPointer(), blob->GetBufferSize(), NULL, &g_vg2ApplyPs);
    }
    g_inCreateMagenta = 0;
    if (blob != NULL)
    {
        blob->Release();
    }
    D3D11_BLEND_DESC bd = {};
    bd.IndependentBlendEnable = TRUE;
    bd.RenderTarget[0].BlendEnable = TRUE;
    bd.RenderTarget[0].SrcBlend = D3D11_BLEND_ONE;              // Fox x (1 - a) + ours x a (the shader premultiplies)
    bd.RenderTarget[0].DestBlend = D3D11_BLEND_INV_SRC_ALPHA;
    bd.RenderTarget[0].BlendOp = D3D11_BLEND_OP_ADD;
    bd.RenderTarget[0].SrcBlendAlpha = D3D11_BLEND_ZERO;        // alpha untouched
    bd.RenderTarget[0].DestBlendAlpha = D3D11_BLEND_ONE;
    bd.RenderTarget[0].BlendOpAlpha = D3D11_BLEND_OP_ADD;
    bd.RenderTarget[0].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
    bd.RenderTarget[1].BlendEnable = FALSE;
    bd.RenderTarget[1].RenderTargetWriteMask = 0;               // ambient specular: Fox's
    D3D11_BUFFER_DESC cd = {};
    cd.ByteWidth = sizeof(Vg2Cb);
    cd.Usage = D3D11_USAGE_DEFAULT;
    cd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    D3D11_BUFFER_DESC sd = {};
    sd.ByteWidth = 16u;
    sd.Usage = D3D11_USAGE_STAGING;
    sd.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    int ok = g_vg2InjectCs != NULL && g_vg2UpdateCs != NULL && g_vg2ApplyCs != NULL && g_vg2BlocksCs != NULL && g_vg2ApplyPs != NULL &&
        SUCCEEDED(dev->CreateBlendState(&bd, &g_vg2Blend)) && SUCCEEDED(dev->CreateBuffer(&cd, NULL, &g_vg2Cb)) &&
        SUCCEEDED(dev->CreateBuffer(&sd, NULL, &g_vg2CountStage[0])) && SUCCEEDED(dev->CreateBuffer(&sd, NULL, &g_vg2CountStage[1])) &&
        pg_raw_buffer(dev, kVg2Slots * 4u, NULL, &g_vg2IndexBuf, &g_vg2IndexUav, &g_vg2IndexSrv) &&
        pg_raw_buffer(dev, 16u, NULL, &g_vg2CountBuf, &g_vg2CountUav, &g_vg2CountSrv) &&
        pg_raw_buffer(dev, 6u * 512u * 4u, NULL, &g_vg2BlkBuf, &g_vg2BlkUav, &g_vg2BlkSrv) &&
        pg_raw_buffer(dev, 6u * 512u * 4u, NULL, &g_vg2BlkDynBuf, &g_vg2BlkDynUav, &g_vg2BlkDynSrv) &&
        pg_raw_buffer(dev, g_vg2Capacity * kVg2CellBytes, NULL, &g_vg2PoolBuf, &g_vg2PoolUav, &g_vg2PoolSrv);
    if (!ok)
    {
        g_vg2Failed = 1;
        g_vg2WhyNot = "failed to build (see the log)";
        log_core("mgsvcs_core: voxel GI v2 off (a shader or buffer did not build; see above): the game's ambient stays");
        return 0;
    }
    g_vg2NeedClear = 1;
    char line[200];
    _snprintf_s(line, sizeof(line), _TRUNCATE, "mgsvcs_core: voxel GI v2 ready (%u pool cells, %.0f MB pool + 25 MB index)",
        g_vg2Capacity, (double)g_vg2Capacity * kVg2CellBytes / 1048576.0);
    log_core(line);
    return 1;
}

static int vg2_tex_ensure(ID3D11Device* dev, UINT w, UINT h)
{
    if (g_vg2Tex != NULL && g_vg2TexW == w && g_vg2TexH == h)
    {
        return 1;
    }
    gi_release((IUnknown**)&g_vg2TexSrv);
    gi_release((IUnknown**)&g_vg2TexUav);
    gi_release((IUnknown**)&g_vg2Tex);
    D3D11_TEXTURE2D_DESC td = {};
    td.Width = w;
    td.Height = h;
    td.MipLevels = 1;
    td.ArraySize = 1;
    td.Format = DXGI_FORMAT_R16G16B16A16_FLOAT;
    td.SampleDesc.Count = 1;
    td.Usage = D3D11_USAGE_DEFAULT;
    td.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS;
    if (FAILED(dev->CreateTexture2D(&td, NULL, &g_vg2Tex)) || FAILED(dev->CreateUnorderedAccessView(g_vg2Tex, NULL, &g_vg2TexUav)) ||
        FAILED(dev->CreateShaderResourceView(g_vg2Tex, NULL, &g_vg2TexSrv)))
    {
        gi_release((IUnknown**)&g_vg2TexSrv);
        gi_release((IUnknown**)&g_vg2TexUav);
        gi_release((IUnknown**)&g_vg2Tex);
        return 0;
    }
    g_vg2TexW = w;
    g_vg2TexH = h;
    return 1;
}

// At the lighting combine (gi_draw, g_giLock held), after the voxel world's upkeep: the pixels into the cache, then its update.
static void vg2_update(ID3D11DeviceContext* ctx, ID3D11ShaderResourceView* const in4[4], ID3D11Buffer* sceneCb)
{
    if (!vg2_wanted())
    {
        return;
    }
    const DWORD now = GetTickCount();
    float sr[120];
    g_vg2WhyNot = !pg_bricks_on() || g_pgBrickSrv == NULL ? "the 6 cm bricks are not ready (the voxel world off?)" :
        (g_vxSrv == NULL || g_vxDynSrv == NULL) ? "the voxel world is off" :
        (g_skyMapSrv == NULL || g_skyObjCopy == NULL || now - g_skyCapTick > 500 || g_aoSmp == NULL) ? "no sky map this frame" :
        (g_sunLightCopy == NULL || !g_sunLightCopied) ? "no sun constants yet" :
        (in4[0] == NULL || in4[1] == NULL || in4[3] == NULL || g_giCb == NULL) ? "the combine's inputs are missing" :
        (sceneCb == NULL || !(load_scene_upload(ctx, sceneCb, sr) || load_scene_upload_any(sceneCb, sr))) ? "no scene constants" : "";
    if (g_vg2WhyNot[0] != 0)
    {
        return;
    }
    ID3D11Device* dev = NULL;
    ctx->GetDevice(&dev);
    if (dev == NULL)
    {
        return;
    }
    const int ready = vg2_ensure(dev);
    dev->Release();
    if (!ready)
    {
        return;
    }
    LARGE_INTEGER qf;
    LARGE_INTEGER qn;
    QueryPerformanceFrequency(&qf);
    QueryPerformanceCounter(&qn);
    if (g_vg2LastQpc.QuadPart != 0 && qf.QuadPart != 0)
    {
        float dt = (float)((double)(qn.QuadPart - g_vg2LastQpc.QuadPart) / (double)qf.QuadPart);
        dt = dt < 0.004f ? 0.004f : (dt > 0.1f ? 0.1f : dt);
        g_vg2Dt = g_vg2Dt * 0.9f + dt * 0.1f;
    }
    g_vg2LastQpc = qn;
    if (g_vg2NeedClear)
    {
        const UINT z4[4] = { 0, 0, 0, 0 };
        ctx->ClearUnorderedAccessViewUint(g_vg2IndexUav, z4);
        ctx->ClearUnorderedAccessViewUint(g_vg2PoolUav, z4);
        ctx->ClearUnorderedAccessViewUint(g_vg2CountUav, z4);
        g_vg2NeedClear = 0;
    }
    const int shadowOk = g_sunShadowSrv != NULL && g_sunShadowSmp != NULL;
    Vg2Cb cb = {};
    cb.v0[0] = (float)(g_vg2Frame & 0xFFFFFFu);
    cb.v0[1] = (float)g_vg2CellsPerFrame;
    cb.v0[2] = (float)g_vg2Rays;
    cb.v0[3] = g_vg2Tau;
    cb.v1[0] = g_vg2Dt;
    cb.v1[1] = (float)g_vg2Next;
    cb.v1[2] = g_vxSkyScale;
    cb.v1[3] = g_vg2Strength;
    cb.v2[0] = shadowOk ? 1.0f : 0.0f;
    cb.v2[1] = 0.3f;   // grey of surfaces the camera never saw
    cb.v2[2] = (float)g_vg2Capacity;
    cb.v3[0] = g_vxLampScale;
    cb.v3[1] = g_vxSunScale;
    cb.v3[2] = (float)(g_vg2Frame & 3u);
    ctx->UpdateSubresource(g_vg2Cb, 0, NULL, &cb, 0, 0);
    ++g_vg2Frame;
    g_vg2Next = (g_vg2Next + (UINT)g_vg2CellsPerFrame) & 0xFFFFFFu;   // the shader takes it modulo the cells in use

    ProfQuery pq;
    int pr = prof_begin(ctx, PROF_PROBES, &pq);
    ID3D11ComputeShader* oldCs = NULL;
    ID3D11ClassInstance* oldInst[16];
    UINT oldInstCount = 16;
    ID3D11Buffer* oldCb[5] = { NULL, NULL, NULL, NULL, NULL };   // b2, b10, b11, b12, b13
    ID3D11ShaderResourceView* oldSrv[10] = {};
    ID3D11SamplerState* oldSmp[2] = { NULL, NULL };
    ID3D11UnorderedAccessView* oldUav[3] = { NULL, NULL, NULL };
    ID3D11ShaderResourceView* nullSrv[10] = {};
    ID3D11UnorderedAccessView* nullUav[3] = { NULL, NULL, NULL };
    ctx->CSGetShader(&oldCs, oldInst, &oldInstCount);
    ctx->CSGetConstantBuffers(2, 1, &oldCb[0]);
    ctx->CSGetConstantBuffers(10, 1, &oldCb[1]);
    ctx->CSGetConstantBuffers(11, 1, &oldCb[2]);
    ctx->CSGetConstantBuffers(12, 1, &oldCb[3]);
    ctx->CSGetConstantBuffers(13, 1, &oldCb[4]);
    ctx->CSGetShaderResources(0, 10, oldSrv);
    ctx->CSGetSamplers(0, 2, oldSmp);
    ctx->CSGetUnorderedAccessViews(0, 3, oldUav);
    ctx->CSSetConstantBuffers(2, 1, &sceneCb);
    ctx->CSSetConstantBuffers(10, 1, &g_skyObjCopy);
    ctx->CSSetConstantBuffers(11, 1, &g_sunLightCopy);
    ctx->CSSetConstantBuffers(12, 1, &g_vg2Cb);
    ctx->CSSetConstantBuffers(13, 1, &g_giCb);
    {
        // 1) this frame's pixels into their sides
        ID3D11ShaderResourceView* s[6] = { in4[0], in4[1], NULL, in4[3], g_vxSrv, g_vxDynSrv };
        ID3D11UnorderedAccessView* u[3] = { g_vg2IndexUav, g_vg2PoolUav, g_vg2CountUav };
        ctx->CSSetShaderResources(0, 6, s);
        ctx->CSSetUnorderedAccessViews(0, 3, u, NULL);
        ctx->CSSetShader(g_vg2InjectCs, NULL, 0);
        ctx->Dispatch((g_giW + 7) / 8, (g_giH + 7) / 8, 1);   // half-res grid: a quarter of the pixels a frame
        ctx->CSSetUnorderedAccessViews(0, 3, nullUav, NULL);
        ctx->CSSetShaderResources(0, 10, nullSrv);
    }
    {
        // 2) the empty 4 x 4 x 4 blocks of the static and the per-frame layer (the rays jump blocks empty in both)
        ctx->CSSetShader(g_vg2BlocksCs, NULL, 0);
        ctx->CSSetShaderResources(0, 1, &g_vxSrv);
        ctx->CSSetUnorderedAccessViews(0, 1, &g_vg2BlkUav, NULL);
        ctx->Dispatch((6u * 512u + 63u) / 64u, 1, 1);
        ctx->CSSetUnorderedAccessViews(0, 1, nullUav, NULL);
        ctx->CSSetShaderResources(0, 1, &g_vxDynSrv);
        ctx->CSSetUnorderedAccessViews(0, 1, &g_vg2BlkDynUav, NULL);
        ctx->Dispatch((6u * 512u + 63u) / 64u, 1, 1);
        ctx->CSSetUnorderedAccessViews(0, 1, nullUav, NULL);
        ctx->CSSetShaderResources(0, 10, nullSrv);
    }
    {
        // 3) light the next cells' sides
        ID3D11ShaderResourceView* s[10] = { g_vxSrv, g_pgBrickSrv, g_vg2BlkSrv, shadowOk ? g_sunShadowSrv : NULL, g_vxDynSrv,
            g_vg2BlkDynSrv, g_vg2CountSrv, g_ltSrv, NULL, g_skyMapSrv };
        ID3D11UnorderedAccessView* u[2] = { g_vg2IndexUav, g_vg2PoolUav };
        ID3D11SamplerState* smp[2] = { g_aoSmp, shadowOk ? g_sunShadowSmp : NULL };
        ctx->CSSetShaderResources(0, 10, s);
        ctx->CSSetSamplers(0, 2, smp);
        ctx->CSSetUnorderedAccessViews(0, 2, u, NULL);
        ctx->CSSetShader(g_vg2UpdateCs, NULL, 0);
        ctx->Dispatch(((UINT)g_vg2CellsPerFrame * 6u + 63u) / 64u, 1, 1);
        ctx->CSSetUnorderedAccessViews(0, 3, nullUav, NULL);
        ctx->CSSetShaderResources(0, 10, nullSrv);
    }
    ctx->CSSetShader(oldCs, oldInst, oldInstCount);
    ctx->CSSetConstantBuffers(2, 1, &oldCb[0]);
    ctx->CSSetConstantBuffers(10, 1, &oldCb[1]);
    ctx->CSSetConstantBuffers(11, 1, &oldCb[2]);
    ctx->CSSetConstantBuffers(12, 1, &oldCb[3]);
    ctx->CSSetConstantBuffers(13, 1, &oldCb[4]);
    ctx->CSSetShaderResources(0, 10, oldSrv);
    ctx->CSSetSamplers(0, 2, oldSmp);
    ctx->CSSetUnorderedAccessViews(0, 3, oldUav, NULL);
    if (oldCs != NULL)
    {
        oldCs->Release();
    }
    for (UINT i = 0; i < oldInstCount && i < 16; ++i)
    {
        if (oldInst[i] != NULL)
        {
            oldInst[i]->Release();
        }
    }
    for (int i = 0; i < 5; ++i)
    {
        gi_release((IUnknown**)&oldCb[i]);
    }
    for (int i = 0; i < 10; ++i)
    {
        gi_release((IUnknown**)&oldSrv[i]);
    }
    gi_release((IUnknown**)&oldSmp[0]);
    gi_release((IUnknown**)&oldSmp[1]);
    for (int i = 0; i < 3; ++i)
    {
        gi_release((IUnknown**)&oldUav[i]);
    }
    if (pr)
    {
        prof_end(ctx, &pq);
    }
    g_vg2UpdateTick = now;
    if (InterlockedIncrement(&g_vg2Updates) == 1)
    {
        log_core("mgsvcs_core: voxel GI v2 ran at the lighting combine (first frame)");
    }
}

// At Fox's ambient pass (amb_after_draw), after its ambient: our ambient per pixel, then into the diffuse light buffer.
static void vg2_apply(ID3D11DeviceContext* ctx, ID3D11Device* dev, ID3D11ShaderResourceView* depth, ID3D11ShaderResourceView* normal,
    ID3D11Buffer* scene, UINT fw, UINT fh, ID3D11Buffer* sizeCb, ID3D11VertexShader* vs, ID3D11DepthStencilState* dss,
    ID3D11RasterizerState* rs, DrawFn rawDraw, ID3D11PixelShader* foxPs)
{
    if (!vg2_wanted() || g_vg2PoolBuf == NULL || g_vg2NeedClear || GetTickCount() - g_vg2UpdateTick > 500 || depth == NULL ||
        normal == NULL || scene == NULL || sizeCb == NULL || vs == NULL || rawDraw == NULL || g_origPSSet == NULL ||
        !vg2_tex_ensure(dev, fw, fh))
    {
        return;
    }
    ProfQuery pq;
    int pr = prof_begin(ctx, PROF_PROBEAPPLY, &pq);
    {
        ID3D11ComputeShader* oldCs = NULL;
        ID3D11ClassInstance* oldInst[16];
        UINT oldInstCount = 16;
        ID3D11Buffer* oldCb[3] = { NULL, NULL, NULL };   // b2, b12, b13
        ID3D11ShaderResourceView* oldSrv[6] = {};
        ID3D11UnorderedAccessView* oldUav = NULL;
        ID3D11ShaderResourceView* nullSrv[6] = {};
        ID3D11UnorderedAccessView* nullUav = NULL;
        ctx->CSGetShader(&oldCs, oldInst, &oldInstCount);
        ctx->CSGetConstantBuffers(2, 1, &oldCb[0]);
        ctx->CSGetConstantBuffers(12, 1, &oldCb[1]);
        ctx->CSGetConstantBuffers(13, 1, &oldCb[2]);
        ctx->CSGetShaderResources(0, 6, oldSrv);
        ctx->CSGetUnorderedAccessViews(0, 1, &oldUav);
        ID3D11ShaderResourceView* srv[6] = { depth, normal, g_vg2IndexSrv, g_vg2PoolSrv, g_vxSrv, g_vxDynSrv };
        ctx->CSSetShaderResources(0, 6, srv);
        ctx->CSSetUnorderedAccessViews(0, 1, &g_vg2TexUav, NULL);
        ctx->CSSetConstantBuffers(2, 1, &scene);
        ctx->CSSetConstantBuffers(12, 1, &g_vg2Cb);
        ctx->CSSetConstantBuffers(13, 1, &sizeCb);
        ctx->CSSetShader(g_vg2ApplyCs, NULL, 0);
        ctx->Dispatch((fw + 7) / 8, (fh + 7) / 8, 1);
        ctx->CSSetUnorderedAccessViews(0, 1, &nullUav, NULL);
        ctx->CSSetShaderResources(0, 6, nullSrv);
        ctx->CSSetShader(oldCs, oldInst, oldInstCount);
        ctx->CSSetConstantBuffers(2, 1, &oldCb[0]);
        ctx->CSSetConstantBuffers(12, 1, &oldCb[1]);
        ctx->CSSetConstantBuffers(13, 1, &oldCb[2]);
        ctx->CSSetShaderResources(0, 6, oldSrv);
        ctx->CSSetUnorderedAccessViews(0, 1, &oldUav, NULL);
        if (oldCs != NULL)
        {
            oldCs->Release();
        }
        for (UINT i = 0; i < oldInstCount && i < 16; ++i)
        {
            if (oldInst[i] != NULL)
            {
                oldInst[i]->Release();
            }
        }
        for (int i = 0; i < 3; ++i)
        {
            gi_release((IUnknown**)&oldCb[i]);
        }
        for (int i = 0; i < 6; ++i)
        {
            gi_release((IUnknown**)&oldSrv[i]);
        }
        gi_release((IUnknown**)&oldUav);
    }
    {
        // into Fox's light buffers (still bound from its ambient draw): diffuse = Fox x (1 - a) + ours x a
        ID3D11InputLayout* oldLayout = NULL;
        D3D_PRIMITIVE_TOPOLOGY oldTopo = D3D_PRIMITIVE_TOPOLOGY_UNDEFINED;
        ID3D11VertexShader* oldVs = NULL;
        ID3D11BlendState* oldBlend = NULL;
        FLOAT oldFactor[4] = { 0, 0, 0, 0 };
        UINT oldMask = 0xffffffff;
        ID3D11DepthStencilState* oldDss = NULL;
        UINT oldRef = 0;
        ID3D11RasterizerState* oldRs = NULL;
        ID3D11ShaderResourceView* oldPsSrv = NULL;
        ctx->IAGetInputLayout(&oldLayout);
        ctx->IAGetPrimitiveTopology(&oldTopo);
        ctx->VSGetShader(&oldVs, NULL, NULL);
        ctx->OMGetBlendState(&oldBlend, oldFactor, &oldMask);
        ctx->OMGetDepthStencilState(&oldDss, &oldRef);
        ctx->RSGetState(&oldRs);
        ctx->PSGetShaderResources(0, 1, &oldPsSrv);
        ctx->IASetInputLayout(NULL);
        ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        ctx->VSSetShader(vs, NULL, 0);
        g_origPSSet(ctx, g_vg2ApplyPs, NULL, 0);
        ctx->OMSetBlendState(g_vg2Blend, NULL, 0xffffffff);
        ctx->OMSetDepthStencilState(dss, 0);
        ctx->RSSetState(rs);
        ctx->PSSetShaderResources(0, 1, &g_vg2TexSrv);
        rawDraw(ctx, 3, 0);
        ctx->PSSetShaderResources(0, 1, &oldPsSrv);
        ctx->RSSetState(oldRs);
        ctx->OMSetDepthStencilState(oldDss, oldRef);
        ctx->OMSetBlendState(oldBlend, oldFactor, oldMask);
        g_origPSSet(ctx, foxPs, NULL, 0);
        ctx->VSSetShader(oldVs, NULL, 0);
        ctx->IASetPrimitiveTopology(oldTopo);
        ctx->IASetInputLayout(oldLayout);
        gi_release((IUnknown**)&oldLayout);
        gi_release((IUnknown**)&oldVs);
        gi_release((IUnknown**)&oldBlend);
        gi_release((IUnknown**)&oldDss);
        gi_release((IUnknown**)&oldRs);
        gi_release((IUnknown**)&oldPsSrv);
    }
    if (pr)
    {
        prof_end(ctx, &pq);
    }
    InterlockedExchange(&g_vg2ApplyFresh, 1);
    if (InterlockedIncrement(&g_vg2Applies) == 1)
    {
        char line[200];
        _snprintf_s(line, sizeof(line), _TRUNCATE, "mgsvcs_core: voxel GI v2 light on screen at Fox's ambient pass (first frame, %ux%u)",
            fw, fh);
        log_core(line);
    }
}

// The combine (gi_draw): t29 + the probe-GI row hold our light this frame (no screen-space AO on it, no second bounce).
static int vg2_combine_params(float* params)
{
    const int fresh = InterlockedExchange(&g_vg2ApplyFresh, 0) != 0 && g_vg2TexSrv != NULL && vg2_wanted();
    if (fresh)
    {
        params[36] = 1.0f;
        params[37] = (float)g_vg2View;
        params[38] = 0.0f;
        params[39] = 0.0f;
    }
    return fresh;
}

// Immediate context (after each command list): the pool's fill, read back every 2 s for the menu and the log.
static void vg2_readback(ID3D11DeviceContext* ctx)
{
    static DWORD last = 0;
    static int slot = 0;
    if (!vg2_wanted() || g_vg2CountBuf == NULL || g_vg2CountStage[0] == NULL || ctx == NULL ||
        ctx->GetType() != D3D11_DEVICE_CONTEXT_IMMEDIATE)
    {
        return;
    }
    const DWORD now = GetTickCount();
    if (now - last < 2000)
    {
        return;
    }
    last = now;
    const int other = 1 - slot;
    if (g_vg2CountCopied[other])
    {
        D3D11_MAPPED_SUBRESOURCE m = {};
        if (SUCCEEDED(ctx->Map(g_vg2CountStage[other], 0, D3D11_MAP_READ, D3D11_MAP_FLAG_DO_NOT_WAIT, &m)) && m.pData != NULL)
        {
            const UINT used = *(const UINT*)m.pData;
            ctx->Unmap(g_vg2CountStage[other], 0);
            InterlockedExchange(&g_vg2Used, (LONG)(used < g_vg2Capacity ? used : g_vg2Capacity));
            g_vg2CountCopied[other] = 0;
        }
    }
    ctx->CopyResource(g_vg2CountStage[slot], g_vg2CountBuf);
    g_vg2CountCopied[slot] = 1;
    slot = other;
    if (g_vg2Log && now - g_vg2LogTick >= 30000)
    {
        g_vg2LogTick = now;
        // the voxel world's census since the last line (amendment 2: which draws reach it, which do not)
        static LONG s_prev[6] = { 0, 0, 0, 0, 0, 0 };
        const LONG cur[6] = { g_vxDraws, g_vxDynDraws, g_vxInstanced, g_vxTess, g_vxNoGs, g_vxMissNoUpload + g_vxMiss };
        LONG dl[6];
        for (int i = 0; i < 6; ++i)
        {
            dl[i] = cur[i] - s_prev[i];
            s_prev[i] = cur[i];
        }
        char line[400];
        _snprintf_s(line, sizeof(line), _TRUNCATE, "mgsvcs_core: voxel GI v2 (30 s): %ld of %u pool cells in use (%.0f %%), %ld updates, "
            "%ld applies so far, %d cells x %d rays a frame, tau %.1f s | voxel world: %ld draws in (%ld to the per-frame layer, %ld "
            "instanced, %ld tessellated), %ld skipped with no voxel GS, %ld with no scene copy%s%s", (long)g_vg2Used, g_vg2Capacity,
            100.0 * (double)g_vg2Used / (double)g_vg2Capacity, (long)g_vg2Updates, (long)g_vg2Applies, g_vg2CellsPerFrame, g_vg2Rays,
            (double)g_vg2Tau, (long)dl[0], (long)dl[1], (long)dl[2], (long)dl[3], (long)dl[4], (long)dl[5],
            g_vg2WhyNot[0] != 0 ? " | waiting: " : "", g_vg2WhyNot);
        log_core(line);
    }
}
