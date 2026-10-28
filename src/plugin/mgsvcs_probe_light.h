// Probe GI (ADR-0064), first visible version in game: the probes' update at the lighting combine and their light on screen at
// Fox's ambient pass. Off by default ([probe_gi] light = 0, Developer tools > NOW TESTING, needs [probe_gi] enable = the 6 cm
// bricks, mgsvcs_probes.h): off, nothing here runs and every pixel is as before.
// On:
//  - at the combine, after the voxel lighting (vg_run: its lit grid is what the rays' hits read) and the voxel world's upkeep:
//    probe_blocks_cs.hlsl (empty 4 x 4 x 4 blocks) then probe_update_cs.hlsl for the next 1024 / 2048 / 4096 probes of the
//    three cascades (round-robin, 128 rays each), blended with tau 1.7 s whatever the frame rate;
//  - at Fox's ambient pass (amb_after_draw), probe_apply_cs.hlsl writes the probes' light per pixel (full res: rgb, a coverage)
//    and probe_apply_ps.hlsl puts it into the diffuse light buffer: ambient = Fox x (1 - coverage) + probes x coverage (lamps
//    and the sun are added after it by Fox, as before);
//  - the combine (b94d5406d4afc98b-ps_replace.hlsl, t29 + g_pgP0) leaves the screen-space AO off the probes' light and drops
//    the screen-space / voxel bounce where the probes hold the light (ADR-0064 amendment 5), or shows the probes' light alone.
// First-version stand-ins for the plan's P4-1b / P4-2 (said in ADR-0064 amendment 11): hits are lit by the voxel lighting's lit
// grid (0.5 m cells, voxel sun shadows), not per-side sun memories; walls behind the camera are known only once seen.
// Included by mgsvcs_core.cpp after vg_run (it reads the voxel lighting's buffers).
#pragma once

static const UINT kPgProbes = 3u * 32u * 16u * 32u;   // probe_gi.hlsli PG_TOTAL
struct PgCb
{
    int org[3][4];     // window origin per cascade (world probe index)
    float sp[4];       // spacing per cascade, lookup bias
    UINT run[4];       // first probe, count, frame
    float k[4];        // blend per round, sky scale, grey of unseen surfaces, strength
    float litEye[4];   // eye of the lit grid
};
static ID3D11Buffer* g_pgMetaBuf = NULL;
static ID3D11UnorderedAccessView* g_pgMetaUav = NULL;
static ID3D11ShaderResourceView* g_pgMetaSrv = NULL;
static ID3D11Buffer* g_pgIrrBuf = NULL;
static ID3D11UnorderedAccessView* g_pgIrrUav = NULL;
static ID3D11ShaderResourceView* g_pgIrrSrv = NULL;
static ID3D11Buffer* g_pgDepBuf = NULL;
static ID3D11UnorderedAccessView* g_pgDepUav = NULL;
static ID3D11ShaderResourceView* g_pgDepSrv = NULL;
static ID3D11Buffer* g_pgBlkBuf = NULL;
static ID3D11UnorderedAccessView* g_pgBlkUav = NULL;
static ID3D11ShaderResourceView* g_pgBlkSrv = NULL;
static ID3D11Buffer* g_pgCbUpdate = NULL;
static ID3D11Buffer* g_pgCbApply = NULL;
static ID3D11Texture2D* g_pgTex = NULL;            // the probes' light per pixel (full res, rgba16f: rgb light, a coverage)
static ID3D11UnorderedAccessView* g_pgTexUav = NULL;
static ID3D11ShaderResourceView* g_pgTexSrv = NULL;
static UINT g_pgTexW = 0;
static UINT g_pgTexH = 0;
static ID3D11ComputeShader* g_pgBlocksCs = NULL;
static ID3D11ComputeShader* g_pgUpdateCs = NULL;
static ID3D11ComputeShader* g_pgApplyCs = NULL;
static ID3D11PixelShader* g_pgApplyPs = NULL;
static ID3D11BlendState* g_pgBlend = NULL;
static int g_pgLightTried = 0;
static int g_pgLightFailed = 0;
static UINT g_pgNext = 0;                 // next probe to trace (round-robin over all three cascades)
static UINT g_pgFrame = 0;
static LARGE_INTEGER g_pgLastQpc = {};
static float g_pgDt = 0.025f;             // frame time, smoothed (the blend per round follows it)
static DWORD g_pgUpdateTick = 0;          // last update (the apply needs a live field)
static volatile LONG g_pgApplyFresh = 0;  // the apply drew this frame: the combine reads its coverage (t29)
static volatile LONG g_pgUpdates = 0;     // menu status
static volatile LONG g_pgApplies = 0;
static const char* g_pgWhyNot = "";       // menu status: what the update is waiting for
static const int kPgTexSlot = 29;         // the combine's t29

static int pg_raw_buffer(ID3D11Device* dev, UINT bytes, const void* init, ID3D11Buffer** buf, ID3D11UnorderedAccessView** uav,
    ID3D11ShaderResourceView** srv)
{
    D3D11_BUFFER_DESC bd = {};
    bd.ByteWidth = bytes;
    bd.Usage = D3D11_USAGE_DEFAULT;
    bd.BindFlags = D3D11_BIND_UNORDERED_ACCESS | D3D11_BIND_SHADER_RESOURCE;
    bd.MiscFlags = D3D11_RESOURCE_MISC_BUFFER_ALLOW_RAW_VIEWS;
    D3D11_UNORDERED_ACCESS_VIEW_DESC ud = {};
    ud.Format = DXGI_FORMAT_R32_TYPELESS;
    ud.ViewDimension = D3D11_UAV_DIMENSION_BUFFER;
    ud.Buffer.NumElements = bytes / 4;
    ud.Buffer.Flags = D3D11_BUFFER_UAV_FLAG_RAW;
    D3D11_SHADER_RESOURCE_VIEW_DESC sd = {};
    sd.Format = DXGI_FORMAT_R32_TYPELESS;
    sd.ViewDimension = D3D11_SRV_DIMENSION_BUFFEREX;
    sd.BufferEx.NumElements = bytes / 4;
    sd.BufferEx.Flags = D3D11_BUFFEREX_SRV_FLAG_RAW;
    D3D11_SUBRESOURCE_DATA data = { init, 0, 0 };
    HRESULT hr = dev->CreateBuffer(&bd, init != NULL ? &data : NULL, buf);
    hr = SUCCEEDED(hr) ? dev->CreateUnorderedAccessView(*buf, &ud, uav) : hr;
    hr = SUCCEEDED(hr) ? dev->CreateShaderResourceView(*buf, &sd, srv) : hr;
    return SUCCEEDED(hr);
}

static void pg_light_release(void)
{
    ID3D11DeviceChild** all[] = { (ID3D11DeviceChild**)&g_pgMetaSrv, (ID3D11DeviceChild**)&g_pgMetaUav,
        (ID3D11DeviceChild**)&g_pgMetaBuf, (ID3D11DeviceChild**)&g_pgIrrSrv, (ID3D11DeviceChild**)&g_pgIrrUav,
        (ID3D11DeviceChild**)&g_pgIrrBuf, (ID3D11DeviceChild**)&g_pgDepSrv, (ID3D11DeviceChild**)&g_pgDepUav,
        (ID3D11DeviceChild**)&g_pgDepBuf, (ID3D11DeviceChild**)&g_pgBlkSrv, (ID3D11DeviceChild**)&g_pgBlkUav,
        (ID3D11DeviceChild**)&g_pgBlkBuf };
    for (size_t i = 0; i < sizeof(all) / sizeof(all[0]); ++i)
    {
        gi_release((IUnknown**)all[i]);
    }
}

// Shaders, buffers and states, once (the first frame the light is on). ~73 MB: probe meta 0.8 MB (zeroed: every probe starts
// "never traced"), irradiance 24 MB, distance 48 MB, block bits 12 KB; the per-pixel texture follows the screen size.
static int pg_light_ensure(ID3D11Device* dev)
{
    if (g_pgLightFailed || dev == NULL)
    {
        return 0;
    }
    if (g_pgLightTried)
    {
        return g_pgMetaBuf != NULL;
    }
    g_pgLightTried = 1;
    D3D_SHADER_MACRO none[1] = { { NULL, NULL } };
    g_pgBlocksCs = gi_compile_cs(dev, "probe_blocks_cs.hlsl", none);
    g_pgUpdateCs = gi_compile_cs(dev, "probe_update_cs.hlsl", none);
    g_pgApplyCs = gi_compile_cs(dev, "probe_apply_cs.hlsl", none);
    ID3DBlob* blob = NULL;
    g_inCreateMagenta = 1;
    if (cs_compile(dev, "probe_apply_ps.hlsl", "ps_5_0", none, &blob) && blob != NULL && g_origCreatePs != NULL)
    {
        g_origCreatePs(dev, blob->GetBufferPointer(), blob->GetBufferSize(), NULL, &g_pgApplyPs);
    }
    g_inCreateMagenta = 0;
    if (blob != NULL)
    {
        blob->Release();
    }
    D3D11_BLEND_DESC bd = {};
    bd.IndependentBlendEnable = TRUE;
    bd.RenderTarget[0].BlendEnable = TRUE;
    bd.RenderTarget[0].SrcBlend = D3D11_BLEND_ONE;              // Fox x (1 - a) + probes x a (the shader premultiplies)
    bd.RenderTarget[0].DestBlend = D3D11_BLEND_INV_SRC_ALPHA;
    bd.RenderTarget[0].BlendOp = D3D11_BLEND_OP_ADD;
    bd.RenderTarget[0].SrcBlendAlpha = D3D11_BLEND_ZERO;        // alpha untouched
    bd.RenderTarget[0].DestBlendAlpha = D3D11_BLEND_ONE;
    bd.RenderTarget[0].BlendOpAlpha = D3D11_BLEND_OP_ADD;
    bd.RenderTarget[0].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
    bd.RenderTarget[1].BlendEnable = FALSE;
    bd.RenderTarget[1].RenderTargetWriteMask = 0;               // ambient specular: Fox's
    D3D11_BUFFER_DESC cd = {};
    cd.ByteWidth = sizeof(PgCb);
    cd.Usage = D3D11_USAGE_DEFAULT;
    cd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    std::vector<unsigned char> zero(kPgProbes * 16u, 0);
    int ok = g_pgBlocksCs != NULL && g_pgUpdateCs != NULL && g_pgApplyCs != NULL && g_pgApplyPs != NULL &&
        SUCCEEDED(dev->CreateBlendState(&bd, &g_pgBlend)) && SUCCEEDED(dev->CreateBuffer(&cd, NULL, &g_pgCbUpdate)) &&
        SUCCEEDED(dev->CreateBuffer(&cd, NULL, &g_pgCbApply)) &&
        pg_raw_buffer(dev, kPgProbes * 16u, zero.data(), &g_pgMetaBuf, &g_pgMetaUav, &g_pgMetaSrv) &&
        pg_raw_buffer(dev, kPgProbes * 64u * 8u, NULL, &g_pgIrrBuf, &g_pgIrrUav, &g_pgIrrSrv) &&
        pg_raw_buffer(dev, kPgProbes * 256u * 4u, NULL, &g_pgDepBuf, &g_pgDepUav, &g_pgDepSrv) &&
        pg_raw_buffer(dev, 6u * 512u * 4u, NULL, &g_pgBlkBuf, &g_pgBlkUav, &g_pgBlkSrv);
    if (!ok)
    {
        pg_light_release();
        g_pgLightFailed = 1;
        log_core("mgsvcs_core: probe GI light off (a shader or buffer did not build; see above)");
        return 0;
    }
    log_core("mgsvcs_core: probe GI light ready (3 cascades x 16384 probes, 1 / 2 / 4 m; ~73 MB)");
    return 1;
}

static void pg_fill_cb(PgCb* cb, const float* eye)
{
    static const float sp[3] = { 1.0f, 2.0f, 4.0f };
    static const int half[3] = { 16, 8, 16 };
    memset(cb, 0, sizeof(*cb));
    for (int c = 0; c < 3; ++c)
    {
        for (int k = 0; k < 3; ++k)
        {
            cb->org[c][k] = (int)floorf(eye[k] / sp[c]) - half[k];
        }
        cb->sp[c] = sp[c];
    }
    cb->sp[3] = 0.25f;   // lookup bias (x spacing), the P1 profile
    cb->k[1] = g_vxSkyScale;
    cb->k[2] = 0.3f;     // grey of surfaces the camera never saw
    cb->k[3] = g_pgStrength;
    cb->litEye[0] = g_vlEye[0];
    cb->litEye[1] = g_vlEye[1];
    cb->litEye[2] = g_vlEye[2];
}

// At the lighting combine, after vg_run (the lit grid of this frame) and the voxel world's upkeep: trace the next probes.
static void pg_update(ID3D11DeviceContext* ctx, ID3D11Buffer* sceneCb)
{
    if (!g_pgLight || !g_pgEnable)
    {
        return;
    }
    const DWORD now = GetTickCount();
    float sr[120];
    g_pgWhyNot = !pg_bricks_on() || g_pgBrickSrv == NULL ? "the 6 cm bricks are not ready" :
        (g_vxSrv == NULL || g_vsSrv == NULL) ? "the voxel world is off" :
        (g_vxLitFinalSrv == NULL || !g_vlEyeValid || now - g_vxLitTick > 500) ? "the voxel lighting is not running (voxel GI off?)" :
        (g_skyMapSrv == NULL || g_skyObjCopy == NULL || now - g_skyCapTick > 500 || g_aoSmp == NULL) ? "no sky map this frame" :
        (sceneCb == NULL || !(load_scene_upload(ctx, sceneCb, sr) || load_scene_upload_any(sceneCb, sr))) ? "no scene constants" : "";
    if (g_pgWhyNot[0] != 0)
    {
        return;
    }
    ID3D11Device* dev = NULL;
    ctx->GetDevice(&dev);
    if (dev == NULL)
    {
        return;
    }
    const int ready = pg_light_ensure(dev);
    dev->Release();
    if (!ready)
    {
        g_pgWhyNot = "failed to build (see the log)";
        return;
    }
    // the blend per round: a probe comes round every ceil(probes / per frame) frames; tau 1.7 s of game time per change
    LARGE_INTEGER qf;
    LARGE_INTEGER qn;
    QueryPerformanceFrequency(&qf);
    QueryPerformanceCounter(&qn);
    if (g_pgLastQpc.QuadPart != 0 && qf.QuadPart != 0)
    {
        float dt = (float)((double)(qn.QuadPart - g_pgLastQpc.QuadPart) / (double)qf.QuadPart);
        dt = dt < 0.004f ? 0.004f : (dt > 0.1f ? 0.1f : dt);
        g_pgDt = g_pgDt * 0.9f + dt * 0.1f;
    }
    g_pgLastQpc = qn;
    const UINT perFrame = 1024u << (g_pgQuality < 0 ? 0 : (g_pgQuality > 2 ? 2 : g_pgQuality));
    const float roundSec = (float)((kPgProbes + perFrame - 1) / perFrame) * g_pgDt;
    float alpha = 1.0f - expf(-roundSec / 1.7f);
    alpha = alpha < 0.02f ? 0.02f : (alpha > 1.0f ? 1.0f : alpha);
    PgCb cb;
    pg_fill_cb(&cb, sr + 80);
    cb.run[0] = g_pgNext;
    cb.run[1] = perFrame;
    cb.run[2] = g_pgFrame++;
    cb.k[0] = alpha;
    ctx->UpdateSubresource(g_pgCbUpdate, 0, NULL, &cb, 0, 0);
    g_pgNext = (g_pgNext + perFrame) % kPgProbes;

    ProfQuery pq;
    int pr = prof_begin(ctx, PROF_PROBES, &pq);
    ID3D11ComputeShader* oldCs = NULL;
    ID3D11ClassInstance* oldInst[16];
    UINT oldInstCount = 16;
    ID3D11Buffer* oldCb[3] = { NULL, NULL, NULL };   // b2, b10, b12
    ID3D11ShaderResourceView* oldSrv[10] = {};
    ID3D11SamplerState* oldSmp = NULL;
    ID3D11UnorderedAccessView* oldUav[3] = { NULL, NULL, NULL };
    ID3D11ShaderResourceView* nullSrv[10] = {};
    ID3D11UnorderedAccessView* nullUav[3] = { NULL, NULL, NULL };
    ctx->CSGetShader(&oldCs, oldInst, &oldInstCount);
    ctx->CSGetConstantBuffers(2, 1, &oldCb[0]);
    ctx->CSGetConstantBuffers(10, 1, &oldCb[1]);
    ctx->CSGetConstantBuffers(12, 1, &oldCb[2]);
    ctx->CSGetShaderResources(0, 10, oldSrv);
    ctx->CSGetSamplers(0, 1, &oldSmp);
    ctx->CSGetUnorderedAccessViews(0, 3, oldUav);
    // 1) empty blocks of the static layer
    ctx->CSSetShaderResources(0, 1, &g_vxSrv);
    ctx->CSSetUnorderedAccessViews(0, 1, &g_pgBlkUav, NULL);
    ctx->CSSetShader(g_pgBlocksCs, NULL, 0);
    ctx->Dispatch((6u * 512u + 63u) / 64u, 1, 1);
    ctx->CSSetUnorderedAccessViews(0, 1, nullUav, NULL);
    // 2) trace + blend the next probes
    ID3D11ShaderResourceView* srv[10] = { g_vxSrv, g_pgBrickSrv, NULL, NULL, NULL, g_pgBlkSrv, g_vxLitFinalSrv, g_vsSrv, NULL,
        g_skyMapSrv };
    ID3D11UnorderedAccessView* uav[3] = { g_pgMetaUav, g_pgIrrUav, g_pgDepUav };
    ctx->CSSetShaderResources(0, 10, srv);
    ctx->CSSetUnorderedAccessViews(0, 3, uav, NULL);
    ctx->CSSetConstantBuffers(2, 1, &sceneCb);
    ctx->CSSetConstantBuffers(10, 1, &g_skyObjCopy);
    ctx->CSSetConstantBuffers(12, 1, &g_pgCbUpdate);
    ctx->CSSetSamplers(0, 1, &g_aoSmp);
    ctx->CSSetShader(g_pgUpdateCs, NULL, 0);
    ctx->Dispatch(perFrame, 1, 1);
    ctx->CSSetUnorderedAccessViews(0, 3, nullUav, NULL);
    ctx->CSSetShaderResources(0, 10, nullSrv);
    // restore
    ctx->CSSetShader(oldCs, oldInst, oldInstCount);
    ctx->CSSetConstantBuffers(2, 1, &oldCb[0]);
    ctx->CSSetConstantBuffers(10, 1, &oldCb[1]);
    ctx->CSSetConstantBuffers(12, 1, &oldCb[2]);
    ctx->CSSetShaderResources(0, 10, oldSrv);
    ctx->CSSetSamplers(0, 1, &oldSmp);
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
    for (int i = 0; i < 3; ++i)
    {
        gi_release((IUnknown**)&oldCb[i]);
        gi_release((IUnknown**)&oldUav[i]);
    }
    for (int i = 0; i < 10; ++i)
    {
        gi_release((IUnknown**)&oldSrv[i]);
    }
    gi_release((IUnknown**)&oldSmp);
    if (pr)
    {
        prof_end(ctx, &pq);
    }
    g_pgUpdateTick = now;
    InterlockedIncrement(&g_pgUpdates);
    static int logged = 0;
    if (!logged)
    {
        logged = 1;
        char line[200];
        _snprintf_s(line, sizeof(line), _TRUNCATE, "mgsvcs_core: probe GI update ran (first; %u probes per frame, blend %.3f per round)",
            perFrame, (double)alpha);
        log_core(line);
    }
}

static int pg_tex_ensure(ID3D11Device* dev, UINT w, UINT h)
{
    if (g_pgTex != NULL && g_pgTexW == w && g_pgTexH == h)
    {
        return 1;
    }
    gi_release((IUnknown**)&g_pgTexSrv);
    gi_release((IUnknown**)&g_pgTexUav);
    gi_release((IUnknown**)&g_pgTex);
    D3D11_TEXTURE2D_DESC td = {};
    td.Width = w;
    td.Height = h;
    td.MipLevels = 1;
    td.ArraySize = 1;
    td.Format = DXGI_FORMAT_R16G16B16A16_FLOAT;
    td.SampleDesc.Count = 1;
    td.Usage = D3D11_USAGE_DEFAULT;
    td.BindFlags = D3D11_BIND_UNORDERED_ACCESS | D3D11_BIND_SHADER_RESOURCE;
    if (FAILED(dev->CreateTexture2D(&td, NULL, &g_pgTex)) || FAILED(dev->CreateUnorderedAccessView(g_pgTex, NULL, &g_pgTexUav)) ||
        FAILED(dev->CreateShaderResourceView(g_pgTex, NULL, &g_pgTexSrv)))
    {
        gi_release((IUnknown**)&g_pgTexSrv);
        gi_release((IUnknown**)&g_pgTexUav);
        gi_release((IUnknown**)&g_pgTex);
        return 0;
    }
    g_pgTexW = w;
    g_pgTexH = h;
    return 1;
}

// At Fox's ambient pass (amb_after_draw, after our other ambient passes): the probes' light per pixel, then drawn over Fox's
// ambient in the light buffers Fox has bound. r = this pass's scene rows (eye 80..82); sizeCb: b13 (z, w = fw, fh).
// vs / dss / rs: the voxel AO apply's fullscreen triangle and states; foxPs: Fox's pixel shader to put back.
static void pg_apply(ID3D11DeviceContext* ctx, ID3D11Device* dev, ID3D11ShaderResourceView* depth, ID3D11ShaderResourceView* normal,
    ID3D11Buffer* scene, const float* r, UINT fw, UINT fh, ID3D11Buffer* sizeCb, ID3D11VertexShader* vs,
    ID3D11DepthStencilState* dss, ID3D11RasterizerState* rs, DrawFn rawDraw, ID3D11PixelShader* foxPs)
{
    if (!g_pgLight || !g_pgEnable || g_pgMetaBuf == NULL || GetTickCount() - g_pgUpdateTick > 500 || depth == NULL ||
        normal == NULL || scene == NULL || sizeCb == NULL || vs == NULL || rawDraw == NULL || g_origPSSet == NULL ||
        !pg_tex_ensure(dev, fw, fh))
    {
        return;
    }
    ProfQuery pq;
    int pr = prof_begin(ctx, PROF_PROBEAPPLY, &pq);
    PgCb cb;
    pg_fill_cb(&cb, r + 80);
    ctx->UpdateSubresource(g_pgCbApply, 0, NULL, &cb, 0, 0);
    {
        ID3D11ComputeShader* oldCs = NULL;
        ID3D11ClassInstance* oldInst[16];
        UINT oldInstCount = 16;
        ID3D11Buffer* oldCb[3] = { NULL, NULL, NULL };   // b2, b12, b13
        ID3D11ShaderResourceView* oldSrv[5] = {};
        ID3D11UnorderedAccessView* oldUav = NULL;
        ID3D11ShaderResourceView* nullSrv[5] = {};
        ID3D11UnorderedAccessView* nullUav = NULL;
        ctx->CSGetShader(&oldCs, oldInst, &oldInstCount);
        ctx->CSGetConstantBuffers(2, 1, &oldCb[0]);
        ctx->CSGetConstantBuffers(12, 1, &oldCb[1]);
        ctx->CSGetConstantBuffers(13, 1, &oldCb[2]);
        ctx->CSGetShaderResources(0, 5, oldSrv);
        ctx->CSGetUnorderedAccessViews(0, 1, &oldUav);
        ID3D11ShaderResourceView* srv[5] = { depth, normal, g_pgMetaSrv, g_pgIrrSrv, g_pgDepSrv };
        ctx->CSSetShaderResources(0, 5, srv);
        ctx->CSSetUnorderedAccessViews(0, 1, &g_pgTexUav, NULL);
        ctx->CSSetConstantBuffers(2, 1, &scene);
        ctx->CSSetConstantBuffers(12, 1, &g_pgCbApply);
        ctx->CSSetConstantBuffers(13, 1, &sizeCb);
        ctx->CSSetShader(g_pgApplyCs, NULL, 0);
        ctx->Dispatch((fw + 7) / 8, (fh + 7) / 8, 1);
        ctx->CSSetUnorderedAccessViews(0, 1, &nullUav, NULL);
        ctx->CSSetShaderResources(0, 5, nullSrv);
        ctx->CSSetShader(oldCs, oldInst, oldInstCount);
        ctx->CSSetConstantBuffers(2, 1, &oldCb[0]);
        ctx->CSSetConstantBuffers(12, 1, &oldCb[1]);
        ctx->CSSetConstantBuffers(13, 1, &oldCb[2]);
        ctx->CSSetShaderResources(0, 5, oldSrv);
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
        for (int i = 0; i < 5; ++i)
        {
            gi_release((IUnknown**)&oldSrv[i]);
        }
        gi_release((IUnknown**)&oldUav);
    }
    {
        // into Fox's light buffers (still bound from its ambient draw): diffuse = Fox x (1 - a) + probes x a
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
        g_origPSSet(ctx, g_pgApplyPs, NULL, 0);
        ctx->OMSetBlendState(g_pgBlend, NULL, 0xffffffff);
        ctx->OMSetDepthStencilState(dss, 0);
        ctx->RSSetState(rs);
        ctx->PSSetShaderResources(0, 1, &g_pgTexSrv);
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
    InterlockedExchange(&g_pgApplyFresh, 1);
    InterlockedIncrement(&g_pgApplies);
    static int logged = 0;
    if (!logged)
    {
        logged = 1;
        char line[200];
        _snprintf_s(line, sizeof(line), _TRUNCATE, "mgsvcs_core: probe GI light drawn over the game's ambient (first; %ux%u)", fw, fh);
        log_core(line);
    }
}

// The combine's b12 row 9 (g_pgP0): x 1 = t29 holds the probes' light of this frame, y the developer view. Returns 1 when the
// caller binds g_pgTexSrv at t29 for the combine.
static int pg_combine_params(float* params)
{
    const int fresh = InterlockedExchange(&g_pgApplyFresh, 0) != 0 && g_pgTexSrv != NULL;
    params[36] = fresh ? 1.0f : 0.0f;
    params[37] = fresh ? (float)g_pgView : 0.0f;
    params[38] = 0.0f;
    params[39] = 0.0f;
    return fresh;
}
