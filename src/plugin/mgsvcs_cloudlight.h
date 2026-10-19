// The volumetric clouds in the lighting (ADR-0044 step B2). Included by mgsvcs_core.cpp after mgsvcs_clouds.h (it reads the
// clouds' resources; the clouds' own files are not changed).
//
// Cloud shadow map: every frame, at Fox's ambient upsample (before the lamps and the sun are drawn), atmo_cloudshadow_cs.hlsl
// marches the clouds' density toward the sun for a 256 x 256 grid on the cloud-base plane, 20 km across, centred on the camera
// (origin snapped to 2.5 km so the sun pass's settings rarely change). The sun pass (sun_light_ps t16, bound with the other sun
// inputs in rt_sun_bind) multiplies the sunlight by it in place of Fox's flat-cloud shadow texture: the clouds you see dim the
// sun and their shadows move over the ground with the wind. While it is valid the weather's guessed shadow fade / softening
// (g_atmo.fade / softMul) is not applied: the clouds do it.

static ID3D11ComputeShader* g_clShadowCs = NULL;
static ID3D11Buffer* g_clShadowCb = NULL;
static ID3D11Texture2D* g_clShadowTex = NULL;
static ID3D11UnorderedAccessView* g_clShadowUav = NULL;
static int g_clShadowFailed = 0;
static int g_clShadowLogged = 0;
static const UINT kClShadowRes = 256;
static const float kClShadowSize = 20000.0f;   // metres across
static const float kClShadowSnap = 2500.0f;    // origin step (m)

static int cloudlight_ensure(ID3D11Device* dev)
{
    if (g_clShadowCs != NULL || g_clShadowFailed)
    {
        return g_clShadowCs != NULL;
    }
    D3D11_TEXTURE2D_DESC td = {};
    td.Width = kClShadowRes;
    td.Height = kClShadowRes;
    // a full mip chain: its 1 x 1 mip (the mean transmittance) stands for the land and haze past the map (sun pass, fog)
    td.MipLevels = 0;
    td.ArraySize = 1;
    td.Format = DXGI_FORMAT_R16_FLOAT;
    td.SampleDesc.Count = 1;
    td.BindFlags = D3D11_BIND_UNORDERED_ACCESS | D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET;
    td.MiscFlags = D3D11_RESOURCE_MISC_GENERATE_MIPS;
    D3D11_UNORDERED_ACCESS_VIEW_DESC ud = {};
    ud.Format = DXGI_FORMAT_R16_FLOAT;
    ud.ViewDimension = D3D11_UAV_DIMENSION_TEXTURE2D;
    ud.Texture2D.MipSlice = 0;
    D3D11_BUFFER_DESC bd = {};
    bd.ByteWidth = 16;
    bd.Usage = D3D11_USAGE_DEFAULT;
    bd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    const D3D_SHADER_MACRO none[1] = { { NULL, NULL } };
    ID3D11ShaderResourceView* srv = NULL;
    if (FAILED(dev->CreateTexture2D(&td, NULL, &g_clShadowTex)) ||
        FAILED(dev->CreateUnorderedAccessView(g_clShadowTex, &ud, &g_clShadowUav)) ||
        FAILED(dev->CreateShaderResourceView(g_clShadowTex, NULL, &srv)) ||
        FAILED(dev->CreateBuffer(&bd, NULL, &g_clShadowCb)) ||
        (g_clShadowCs = gi_compile_cs(dev, "atmo_cloudshadow_cs.hlsl", none)) == NULL)
    {
        g_clShadowFailed = 1;
        gi_release((IUnknown**)&srv);
        log_core("mgsvcs_core: cloud shadow map disabled (texture or shader build failed): Fox's cloud shadows stay");
        return 0;
    }
    g_cloudShadowSrv = srv;
    log_core("mgsvcs_core: cloud shadow map ready (256 x 256 + mips, 20 km, from the volumetric clouds; its mean past it)");
    return 1;
}

// At Fox's ambient upsample (amb_after_draw), compute stage: sceneCb = cPSScene, eye = its row 20.
static void cloudlight_shadow_run(ID3D11DeviceContext* ctx, ID3D11Buffer* sceneCb, const float* eye)
{
    // the clouds must have run at least once (their settings buffer and noise exist) and be drawing
    if (!g_cloudShadowOn || !g_cloudsOn || g_cloudFailed || g_cloudCb == NULL || !g_cloudNoiseDone || g_cloudFrame == 0 ||
        g_atmoLutSrv[0] == NULL || g_atmoLutSrv[2] == NULL || g_atmoStateSrv == NULL || sceneCb == NULL ||
        GetTickCount() - g_cloudTick > 1000)
    {
        return;
    }
    ID3D11Device* dev = NULL;
    ctx->GetDevice(&dev);
    const int ok = dev != NULL && cloudlight_ensure(dev);
    gi_release((IUnknown**)&dev);
    if (!ok)
    {
        return;
    }
    float wx[5];
    clouds_weather(wx);
    float map[4];
    map[0] = floorf((eye[0] - kClShadowSize * 0.5f) / kClShadowSnap) * kClShadowSnap;
    map[1] = floorf((eye[2] - kClShadowSize * 0.5f) / kClShadowSnap) * kClShadowSnap;
    map[2] = kClShadowSize;
    map[3] = floorf(g_cloudBaseNow / 10.0f + 0.5f) * 10.0f;   // the clouds' base as clouds_run set it (weather + region + offset)
    (void)wx;
    ctx->UpdateSubresource(g_clShadowCb, 0, NULL, map, 0, 0);

    ID3D11ComputeShader* oldCs = NULL;
    ID3D11ClassInstance* oldInst[16];
    UINT oldInstN = 16;
    ID3D11Buffer* oldCb[3] = { NULL, NULL, NULL };   // b2, b4, b12
    ID3D11ShaderResourceView* oldHi[7] = {};          // t20..t26
    ID3D11SamplerState* oldSmp[2] = { NULL, NULL };   // s4, s5
    ID3D11UnorderedAccessView* oldUav = NULL;
    ctx->CSGetShader(&oldCs, oldInst, &oldInstN);
    ctx->CSGetConstantBuffers(2, 1, &oldCb[0]);
    ctx->CSGetConstantBuffers(4, 1, &oldCb[1]);
    ctx->CSGetConstantBuffers(12, 1, &oldCb[2]);
    ctx->CSGetShaderResources(20, 7, oldHi);
    ctx->CSGetSamplers(4, 2, oldSmp);
    ctx->CSGetUnorderedAccessViews(0, 1, &oldUav);

    ID3D11ShaderResourceView* hi[7] = { g_cloudNoiseSrv[0], g_cloudNoiseSrv[1], g_cloudNoiseSrv[2], g_atmoLutSrv[0],
        g_atmoLutSrv[2], NULL, g_atmoStateSrv };
    ID3D11ShaderResourceView* null7[7] = {};
    ID3D11UnorderedAccessView* nullUav = NULL;
    ctx->CSSetShader(g_clShadowCs, NULL, 0);
    ctx->CSSetConstantBuffers(2, 1, &sceneCb);
    ctx->CSSetConstantBuffers(4, 1, &g_cloudCb);
    ctx->CSSetConstantBuffers(12, 1, &g_clShadowCb);
    ctx->CSSetShaderResources(20, 7, hi);
    ctx->CSSetSamplers(4, 2, g_cloudSmp);
    ctx->CSSetUnorderedAccessViews(0, 1, &g_clShadowUav, NULL);
    ctx->Dispatch(kClShadowRes / 8, kClShadowRes / 8, 1);
    ctx->CSSetUnorderedAccessViews(0, 1, &nullUav, NULL);
    ctx->GenerateMips(g_cloudShadowSrv);   // the mean (mip 8) for past the map
    ctx->CSSetShaderResources(20, 7, null7);

    ctx->CSSetShader(oldCs, oldInstN > 0 ? oldInst : NULL, oldInstN);
    ctx->CSSetConstantBuffers(2, 1, &oldCb[0]);
    ctx->CSSetConstantBuffers(4, 1, &oldCb[1]);
    ctx->CSSetConstantBuffers(12, 1, &oldCb[2]);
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
    }
    for (int i = 0; i < 7; ++i)
    {
        gi_release((IUnknown**)&oldHi[i]);
    }
    gi_release((IUnknown**)&oldSmp[0]);
    gi_release((IUnknown**)&oldSmp[1]);
    gi_release((IUnknown**)&oldUav);
    memcpy(g_cloudShadowMap, map, sizeof(map));
    g_cloudShadowTick = GetTickCount();
    if (!g_clShadowLogged)
    {
        g_clShadowLogged = 1;
        log_core("mgsvcs_core: cloud shadow map ran (first): the sun pass uses the volumetric clouds' shadows");
    }
}
