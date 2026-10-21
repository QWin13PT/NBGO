// Crosshair hitmarker overlay (ADR-0046): draws the approved look (src/shaders/common/hitmarker.hlsli, via
// hitmarker_ps.hlsl) at the screen centre right after Fox's final blit, where the HUD is already in the image, and
// under our menu. Events come from the Lua bridge (mgsvcs_hitlua.h: hm_push / hm_snapshot). Nothing is drawn, and no
// state touched, while no marker is live.
//
// Fox's final blit shader is only recognised while [menu] enable = 1 (or the status HUD is armed), which is the
// default; with the menu off there is no hook point and no marker.
//
// Included once by mgsvcs_core.cpp after mgsvcs_menu.h; uses cs_compile, find_vtable_orig, g_drawOrig, g_origPSSet,
// menu_target_size.

static ID3D11VertexShader* g_hmVs = NULL;
static ID3D11PixelShader* g_hmPs = NULL;
static ID3D11Buffer* g_hmCb = NULL;
static ID3D11BlendState* g_hmBlend = NULL;
static ID3D11RasterizerState* g_hmRaster = NULL;
static int g_hmFailed = 0;
static volatile LONG g_hmDraws = 0;

// mirrors cbuffer HitmarkerCB in hitmarker.hlsli (and tests/hitmarker_preview.cpp)
struct HmCb
{
    float center[2], scale, opacity;
    float thickness, gap, length, outline;
    float outlineAlpha, pop, popTime, hold;
    float fade, killScale, killHold, killFade;
    float echoSpeed, echoTime, pad0[2];
    float color[4][4];
    float event[kHmMaxEvents][4];
};

// the look approved by the human on 2026-10-13 (same numbers as tests/hitmarker_preview.cpp Defaults)
static void hm_defaults(HmCb& c)
{
    memset(&c, 0, sizeof(c));
    c.thickness = 2.2f;
    c.gap = 9.0f;
    c.length = 9.0f;
    c.outline = 1.0f;
    c.outlineAlpha = 0.55f;
    c.pop = 4.0f;
    c.popTime = 0.08f;
    c.hold = 0.08f;
    c.fade = 0.17f;
    c.killScale = 1.25f;
    c.killHold = 0.18f;
    c.killFade = 0.32f;
    c.echoSpeed = 60.0f;
    c.echoTime = 0.18f;
    const float cols[4][3] = { { 1.0f, 1.0f, 1.0f }, { 1.0f, 0.82f, 0.30f }, { 1.0f, 0.18f, 0.12f }, { 0.45f, 0.80f, 1.0f } };
    for (int k = 0; k < 4; ++k)
    {
        c.color[k][0] = cols[k][0];
        c.color[k][1] = cols[k][1];
        c.color[k][2] = cols[k][2];
        c.color[k][3] = 1.0f;
    }
}

static int hm_init(ID3D11DeviceContext* ctx)
{
    ID3D11Device* dev = NULL;
    ID3DBlob* vb = NULL;
    ID3DBlob* pb = NULL;
    D3D_SHADER_MACRO mv[2] = { { "HITMARKER_VS", "1" }, { NULL, NULL } };
    ctx->GetDevice(&dev);
    if (dev == NULL)
    {
        return 0;
    }
    if (cs_compile(dev, "hitmarker_ps.hlsl", "vs_5_0", mv, &vb) && cs_compile(dev, "hitmarker_ps.hlsl", "ps_5_0", NULL, &pb))
    {
        dev->CreateVertexShader(vb->GetBufferPointer(), vb->GetBufferSize(), NULL, &g_hmVs);
        g_origCreatePs(dev, pb->GetBufferPointer(), pb->GetBufferSize(), NULL, &g_hmPs);
    }
    gi_release((IUnknown**)&vb);
    gi_release((IUnknown**)&pb);

    D3D11_BUFFER_DESC cd = {};
    cd.ByteWidth = sizeof(HmCb);
    cd.Usage = D3D11_USAGE_DEFAULT;
    cd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    dev->CreateBuffer(&cd, NULL, &g_hmCb);

    D3D11_BLEND_DESC bd = {};
    bd.RenderTarget[0].BlendEnable = TRUE;
    bd.RenderTarget[0].SrcBlend = D3D11_BLEND_ONE;                 // premultiplied
    bd.RenderTarget[0].DestBlend = D3D11_BLEND_INV_SRC_ALPHA;
    bd.RenderTarget[0].BlendOp = D3D11_BLEND_OP_ADD;
    bd.RenderTarget[0].SrcBlendAlpha = D3D11_BLEND_ZERO;
    bd.RenderTarget[0].DestBlendAlpha = D3D11_BLEND_ONE;
    bd.RenderTarget[0].BlendOpAlpha = D3D11_BLEND_OP_ADD;
    bd.RenderTarget[0].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
    dev->CreateBlendState(&bd, &g_hmBlend);

    D3D11_RASTERIZER_DESC rd = {};
    rd.FillMode = D3D11_FILL_SOLID;
    rd.CullMode = D3D11_CULL_NONE;
    rd.DepthClipEnable = TRUE;
    rd.ScissorEnable = TRUE;   // only the box around the crosshair is shaded
    dev->CreateRasterizerState(&rd, &g_hmRaster);
    dev->Release();

    if (g_hmVs == NULL || g_hmPs == NULL || g_hmCb == NULL || g_hmBlend == NULL || g_hmRaster == NULL)
    {
        log_core("mgsvcs_core: hitmarker: shader / state creation failed (hitmarker_ps.hlsl), overlay off");
        return 0;
    }
    log_core("mgsvcs_core: hitmarker: overlay ready");
    return 1;
}

// Called right after Fox's final blit draw on ctx (the swapchain image is bound), before the menu.
static void hitmarker_after_blit(ID3D11DeviceContext* ctx)
{
    HmEvt ev[kHmMaxEvents];
    HmCb c;
    int n;
    int live = 0;
    double now;
    if (!g_hmMarkerEnable || g_hmFailed || (g_photoActive && g_phHideHud))   // photo mode hides every HUD (ADR-0045)
    {
        return;
    }
    n = hm_snapshot(ev);
    now = hl_now_ms();
    hm_defaults(c);
    for (int i = 0; i < n; ++i)
    {
        float age = (float)((now - ev[i].t_ms) * 0.001);
        float life = ev[i].kind == kHmKill ? c.killHold + c.killFade : c.hold + c.fade;
        c.event[i][0] = age;
        c.event[i][1] = (float)ev[i].kind;
        c.event[i][2] = 1.0f;
        c.event[i][3] = ev[i].echo ? 1.0f : 0.0f;
        live |= age >= 0.0f && age < life;
    }
    // only the newest live event is drawn (hitmarker.hlsli); nothing live = nothing to do
    if (!live || (n > 0 && (float)((now - ev[n - 1].t_ms) * 0.001) > c.killHold + c.killFade))
    {
        return;
    }

    UINT w = 0;
    UINT h = 0;
    if (!menu_target_size(ctx, &w, &h))
    {
        return;
    }
    if (g_hmPs == NULL)
    {
        if (!hm_init(ctx))
        {
            g_hmFailed = 1;
            return;
        }
    }
    c.center[0] = w * 0.5f;
    c.center[1] = h * 0.5f;
    c.scale = (float)h / 1080.0f * g_hmSize;
    c.opacity = g_hmOpacity;
    ctx->UpdateSubresource(g_hmCb, 0, NULL, &c, 0, 0);

    // box that holds every stroke (kill + pop + echo, as the shader's reject radius)
    float reach = (c.gap * c.killScale * 1.5f + c.pop * 1.5f + c.length * 2.0f + c.echoSpeed * c.echoTime + 16.0f) * c.scale;
    D3D11_RECT box;
    box.left = (LONG)(c.center[0] - reach);
    box.top = (LONG)(c.center[1] - reach);
    box.right = (LONG)(c.center[0] + reach) + 1;
    box.bottom = (LONG)(c.center[1] + reach) + 1;

    ID3D11VertexShader* oldVs = NULL;
    ID3D11PixelShader* oldPs = NULL;
    ID3D11InputLayout* oldIl = NULL;
    D3D11_PRIMITIVE_TOPOLOGY oldTopo = D3D11_PRIMITIVE_TOPOLOGY_UNDEFINED;
    ID3D11Buffer* oldCb = NULL;
    ID3D11BlendState* oldBs = NULL;
    FLOAT oldBf[4];
    UINT oldMask = 0;
    ID3D11DepthStencilState* oldDss = NULL;
    UINT oldRef = 0;
    ID3D11RasterizerState* oldRs = NULL;
    D3D11_VIEWPORT oldVp[D3D11_VIEWPORT_AND_SCISSORRECT_OBJECT_COUNT_PER_PIPELINE];
    UINT nvp = D3D11_VIEWPORT_AND_SCISSORRECT_OBJECT_COUNT_PER_PIPELINE;
    D3D11_RECT oldSc[D3D11_VIEWPORT_AND_SCISSORRECT_OBJECT_COUNT_PER_PIPELINE];
    UINT nsc = D3D11_VIEWPORT_AND_SCISSORRECT_OBJECT_COUNT_PER_PIPELINE;
    ctx->VSGetShader(&oldVs, NULL, NULL);
    ctx->PSGetShader(&oldPs, NULL, NULL);
    ctx->IAGetInputLayout(&oldIl);
    ctx->IAGetPrimitiveTopology(&oldTopo);
    ctx->PSGetConstantBuffers(0, 1, &oldCb);
    ctx->OMGetBlendState(&oldBs, oldBf, &oldMask);
    ctx->OMGetDepthStencilState(&oldDss, &oldRef);
    ctx->RSGetState(&oldRs);
    ctx->RSGetViewports(&nvp, oldVp);
    ctx->RSGetScissorRects(&nsc, oldSc);

    D3D11_VIEWPORT vp = {};
    vp.Width = (float)w;
    vp.Height = (float)h;
    vp.MaxDepth = 1.0f;
    ctx->VSSetShader(g_hmVs, NULL, 0);
    g_origPSSet(ctx, g_hmPs, NULL, 0);
    ctx->IASetInputLayout(NULL);
    ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    ctx->PSSetConstantBuffers(0, 1, &g_hmCb);
    ctx->OMSetBlendState(g_hmBlend, NULL, 0xffffffff);
    ctx->OMSetDepthStencilState(NULL, 0);
    ctx->RSSetState(g_hmRaster);
    ctx->RSSetViewports(1, &vp);
    ctx->RSSetScissorRects(1, &box);
    DrawFn rawDraw = reinterpret_cast<DrawFn>(find_vtable_orig(g_drawOrig, ctx));
    if (rawDraw != NULL)
    {
        rawDraw(ctx, 3, 0);
    }
    else
    {
        ctx->Draw(3, 0);
    }
    InterlockedIncrement(&g_hmDraws);

    ctx->VSSetShader(oldVs, NULL, 0);
    g_origPSSet(ctx, oldPs, NULL, 0);
    ctx->IASetInputLayout(oldIl);
    ctx->IASetPrimitiveTopology(oldTopo);
    ctx->PSSetConstantBuffers(0, 1, &oldCb);
    ctx->OMSetBlendState(oldBs, oldBf, oldMask);
    ctx->OMSetDepthStencilState(oldDss, oldRef);
    ctx->RSSetState(oldRs);
    ctx->RSSetViewports(nvp, oldVp);
    ctx->RSSetScissorRects(nsc, oldSc);
    gi_release((IUnknown**)&oldVs);
    gi_release((IUnknown**)&oldPs);
    gi_release((IUnknown**)&oldIl);
    gi_release((IUnknown**)&oldCb);
    gi_release((IUnknown**)&oldBs);
    gi_release((IUnknown**)&oldDss);
    gi_release((IUnknown**)&oldRs);
}
