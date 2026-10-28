// Screen-space far sun shadows (ADR-0061 X1, 2026-10-23; [sun_shadow] screen_far, NOW TESTING, OFF by default).
// The contact shadows' core (Bend Studio's screen-space shadows, bend_setup_cs.hlsl + bend_sss_cs.hlsl, Apache-2.0) runs once
// more at Fox's near sun draw, with a longer reach (120 samples at full resolution, [sun_shadow] screen_far_samples), into its
// own mask. Our sun pass (the near and the distant copies, sun_light_ps.hlsl SsFarVis, b9 / t19) takes the darker of its own
// shadow and that mask, faded in from 80 to 120 m of view distance.
// Offline it misses ADR-0061's gate (analysis/screen_shadows_design.md section 7): the canyon went from 72 to 82 % of the far
// shade right at 100-200 m (gate 90), with ~4 % new false shadows, at 0.73 ms on the RTX 4060 Laptop. It was built at the
// human's request, to be judged in game. Only what is on screen casts: the depth buffer holds front surfaces only.
// Settings: g_ssfOn / g_ssfSamples / g_ssfStart / g_ssfRamp / g_ssfStrength (mgsvcs_lightmodel.h; INI parse in mgsvcs_core.cpp).
// Included from mgsvcs_core.cpp after the contact-shadow code (cs_compile, cs_release, g_csAxis) and the sun pass's
// g_sunOurPs, before sun_bind (which calls ssf_bind; cs_draw calls ssf_unbind after each sun draw).
#pragma once

static const UINT kSsfPsSlot = 19;    // sun_light_ps.hlsl t19: unused by Fox's sun PS and by our other sun inputs (t13..t18)
static const UINT kSsfCbSlot = 9;     // sun_light_ps.hlsl b9
static ID3D11ComputeShader* g_ssfSetupCs = NULL;
static ID3D11ComputeShader* g_ssfBendCs = NULL;
static ID3D11Buffer* g_ssfArgs = NULL;
static ID3D11UnorderedAccessView* g_ssfArgsUav = NULL;
static ID3D11Buffer* g_ssfData = NULL;
static ID3D11UnorderedAccessView* g_ssfDataUav = NULL;
static ID3D11ShaderResourceView* g_ssfDataSrv = NULL;
static ID3D11Buffer* g_ssfIndexCb[8] = { NULL, NULL, NULL, NULL, NULL, NULL, NULL, NULL };
static ID3D11SamplerState* g_ssfBorder = NULL;
static ID3D11Buffer* g_ssfSetupCb = NULL;
static ID3D11Texture2D* g_ssfMaskTex = NULL;
static ID3D11UnorderedAccessView* g_ssfMaskUav = NULL;
static ID3D11ShaderResourceView* g_ssfMaskSrv = NULL;
static ID3D11Buffer* g_ssfPsCb = NULL;
static float g_ssfPsVals[4] = { -1.0f, 0.0f, 0.0f, 0.0f };
static UINT g_ssfW = 0;
static UINT g_ssfH = 0;
static int g_ssfTried = 0;
static volatile int g_ssfFailed = 0;
static volatile LONG g_ssfRuns = 0;        // far masks made (menu)
static volatile DWORD g_ssfTick = 0;       // the last one
static SRWLOCK g_ssfLock = SRWLOCK_INIT;
static __declspec(thread) ID3D11ShaderResourceView* t_ssfOldSrv = NULL;
static __declspec(thread) ID3D11Buffer* t_ssfOldCb = NULL;
static __declspec(thread) int t_ssfBound = 0;

// The shaders and the size-independent buffers, once (the first sun draw with the switch on: ~0.3 s of fxc). Caller holds
// g_ssfLock.
static int ssf_ensure_static_locked(ID3D11Device* dev)
{
    if (g_ssfTried)
    {
        return !g_ssfFailed && g_ssfBendCs != NULL;
    }
    g_ssfTried = 1;
    int ok = 1;
    ID3DBlob* blob = NULL;
    // the setup as the contact shadows build it; the march with the far job's reach, the contact job's other settings
    if (!cs_compile(dev, "bend_setup_cs.hlsl", "cs_5_0", NULL, &blob) ||
        FAILED(dev->CreateComputeShader(blob->GetBufferPointer(), blob->GetBufferSize(), NULL, &g_ssfSetupCs)))
    {
        ok = 0;
    }
    cs_release((IUnknown**)&blob);
    if (ok)
    {
        char defs[4][24];
        D3D_SHADER_MACRO macros[5];
        _snprintf_s(defs[0], sizeof(defs[0]), _TRUNCATE, "%d", g_ssfSamples);
        _snprintf_s(defs[1], sizeof(defs[1]), _TRUNCATE, "%.5f", (double)g_csThickness);
        _snprintf_s(defs[2], sizeof(defs[2]), _TRUNCATE, "%.5f", (double)g_csBilinear);
        _snprintf_s(defs[3], sizeof(defs[3]), _TRUNCATE, "%.3f", (double)g_csContrast);
        macros[0].Name = "SAMPLE_COUNT";
        macros[0].Definition = defs[0];
        macros[1].Name = "MGSVCS_BEND_THICKNESS";
        macros[1].Definition = defs[1];
        macros[2].Name = "MGSVCS_BEND_BILINEAR";
        macros[2].Definition = defs[2];
        macros[3].Name = "MGSVCS_BEND_CONTRAST";
        macros[3].Definition = defs[3];
        macros[4].Name = NULL;
        macros[4].Definition = NULL;
        if (!cs_compile(dev, "bend_sss_cs.hlsl", "cs_5_0", macros, &blob) ||
            FAILED(dev->CreateComputeShader(blob->GetBufferPointer(), blob->GetBufferSize(), NULL, &g_ssfBendCs)))
        {
            ok = 0;
        }
        cs_release((IUnknown**)&blob);
    }
    D3D11_BUFFER_DESC bd = {};
    D3D11_UNORDERED_ACCESS_VIEW_DESC ud = {};
    D3D11_SHADER_RESOURCE_VIEW_DESC sd = {};
    if (ok)
    {
        // indirect args: 8 x uint3 (raw UAV); wave offsets [0..7] + the light coordinate [8]
        bd.ByteWidth = 8 * 12;
        bd.Usage = D3D11_USAGE_DEFAULT;
        bd.BindFlags = D3D11_BIND_UNORDERED_ACCESS;
        bd.MiscFlags = D3D11_RESOURCE_MISC_DRAWINDIRECT_ARGS | D3D11_RESOURCE_MISC_BUFFER_ALLOW_RAW_VIEWS;
        ok = SUCCEEDED(dev->CreateBuffer(&bd, NULL, &g_ssfArgs));
        ud.Format = DXGI_FORMAT_R32_TYPELESS;
        ud.ViewDimension = D3D11_UAV_DIMENSION_BUFFER;
        ud.Buffer.NumElements = 8 * 3;
        ud.Buffer.Flags = D3D11_BUFFER_UAV_FLAG_RAW;
        ok = ok && SUCCEEDED(dev->CreateUnorderedAccessView(g_ssfArgs, &ud, &g_ssfArgsUav));
        bd.ByteWidth = 9 * 16;
        bd.BindFlags = D3D11_BIND_UNORDERED_ACCESS | D3D11_BIND_SHADER_RESOURCE;
        bd.MiscFlags = D3D11_RESOURCE_MISC_BUFFER_STRUCTURED;
        bd.StructureByteStride = 16;
        ok = ok && SUCCEEDED(dev->CreateBuffer(&bd, NULL, &g_ssfData));
        ok = ok && SUCCEEDED(dev->CreateUnorderedAccessView(g_ssfData, NULL, &g_ssfDataUav));
        sd.Format = DXGI_FORMAT_UNKNOWN;
        sd.ViewDimension = D3D11_SRV_DIMENSION_BUFFER;
        sd.Buffer.NumElements = 9;
        ok = ok && SUCCEEDED(dev->CreateShaderResourceView(g_ssfData, &sd, &g_ssfDataSrv));
    }
    for (int i = 0; i < 8 && ok; ++i)
    {
        D3D11_BUFFER_DESC cb = {};
        D3D11_SUBRESOURCE_DATA init = {};
        int v[4] = { i, 0, 0, 0 };
        cb.ByteWidth = 16;
        cb.Usage = D3D11_USAGE_IMMUTABLE;
        cb.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
        init.pSysMem = v;
        ok = SUCCEEDED(dev->CreateBuffer(&cb, &init, &g_ssfIndexCb[i]));
    }
    if (ok)
    {
        // point, clamp-to-border with border = far depth (0), as Bend requires
        D3D11_SAMPLER_DESC smp = {};
        smp.Filter = D3D11_FILTER_MIN_MAG_MIP_POINT;
        smp.AddressU = D3D11_TEXTURE_ADDRESS_BORDER;
        smp.AddressV = D3D11_TEXTURE_ADDRESS_BORDER;
        smp.AddressW = D3D11_TEXTURE_ADDRESS_BORDER;
        smp.MaxLOD = D3D11_FLOAT32_MAX;
        ok = SUCCEEDED(dev->CreateSamplerState(&smp, &g_ssfBorder));
    }
    if (!ok)
    {
        g_ssfFailed = 1;
        log_core("mgsvcs_core: screen-space far sun shadows not available (shaders or buffers failed, see above): off");
        return 0;
    }
    char line[160];
    _snprintf_s(line, sizeof(line), _TRUNCATE, "mgsvcs_core: screen-space far sun shadows ready (Bend, %d samples, full res)",
        g_ssfSamples);
    log_core(line);
    return 1;
}

// The mask and the setup constants at the depth's size. Caller holds g_ssfLock.
static int ssf_ensure_locked(ID3D11Device* dev, UINT w, UINT h)
{
    if (!ssf_ensure_static_locked(dev))
    {
        return 0;
    }
    if (g_ssfW == w && g_ssfH == h && g_ssfMaskSrv != NULL)
    {
        return 1;
    }
    cs_release((IUnknown**)&g_ssfMaskSrv);
    cs_release((IUnknown**)&g_ssfMaskUav);
    cs_release((IUnknown**)&g_ssfMaskTex);
    cs_release((IUnknown**)&g_ssfSetupCb);
    D3D11_TEXTURE2D_DESC td = {};
    td.Width = w;
    td.Height = h;
    td.MipLevels = 1;
    td.ArraySize = 1;
    td.Format = DXGI_FORMAT_R8_UNORM;
    td.SampleDesc.Count = 1;
    td.Usage = D3D11_USAGE_DEFAULT;
    td.BindFlags = D3D11_BIND_UNORDERED_ACCESS | D3D11_BIND_SHADER_RESOURCE;
    int ok = SUCCEEDED(dev->CreateTexture2D(&td, NULL, &g_ssfMaskTex)) &&
        SUCCEEDED(dev->CreateUnorderedAccessView(g_ssfMaskTex, NULL, &g_ssfMaskUav)) &&
        SUCCEEDED(dev->CreateShaderResourceView(g_ssfMaskTex, NULL, &g_ssfMaskSrv));
    if (ok)
    {
        D3D11_BUFFER_DESC cb = {};
        D3D11_SUBRESOURCE_DATA init = {};
        float v[8] = { (float)w, (float)h, 0.0f, 0.0f, g_csAxis[0], g_csAxis[1], g_csAxis[2], 0.0f };
        cb.ByteWidth = sizeof(v);
        cb.Usage = D3D11_USAGE_IMMUTABLE;
        cb.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
        init.pSysMem = v;
        ok = SUCCEEDED(dev->CreateBuffer(&cb, &init, &g_ssfSetupCb));
    }
    if (!ok)
    {
        g_ssfFailed = 1;
        log_core("mgsvcs_core: screen-space far sun shadows: mask creation failed: off");
        return 0;
    }
    g_ssfW = w;
    g_ssfH = h;
    return 1;
}

// b9 for our sun PS: x on, y start (m), z ramp (m), w strength
static ID3D11Buffer* ssf_ps_cb(ID3D11Device* dev)
{
    const float v[4] = { 1.0f, g_ssfStart, g_ssfRamp, g_ssfStrength };
    AcquireSRWLockExclusive(&g_ssfLock);
    if (g_ssfPsCb == NULL || memcmp(v, g_ssfPsVals, sizeof(v)) != 0)
    {
        D3D11_BUFFER_DESC bd = {};
        D3D11_SUBRESOURCE_DATA init = {};
        ID3D11Buffer* nb = NULL;
        bd.ByteWidth = sizeof(v);
        bd.Usage = D3D11_USAGE_IMMUTABLE;
        bd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
        init.pSysMem = v;
        if (SUCCEEDED(dev->CreateBuffer(&bd, &init, &nb)))
        {
            cs_release((IUnknown**)&g_ssfPsCb);   // a replaced buffer an in-flight command list holds keeps its own reference
            g_ssfPsCb = nb;
            memcpy(g_ssfPsVals, v, sizeof(v));
        }
    }
    ID3D11Buffer* out = g_ssfPsCb;
    if (out != NULL)
    {
        out->AddRef();
    }
    ReleaseSRWLockExclusive(&g_ssfLock);
    return out;
}

// Bend's passes into the far mask (as cs_run_bend, with this job's shaders and buffers). Saves and restores every CS binding
// it touches. Caller holds g_ssfLock.
static void ssf_run_locked(ID3D11DeviceContext* ctx, ID3D11Buffer* const foxCb[2], ID3D11ShaderResourceView* depth)
{
    ID3D11ComputeShader* oldCs = NULL;
    ID3D11ClassInstance* oldInst[16];
    UINT oldInstCount = 16;
    ID3D11Buffer* oldCb[2] = { NULL, NULL };
    ID3D11Buffer* oldCb12 = NULL;
    ID3D11Buffer* oldCb13 = NULL;
    ID3D11ShaderResourceView* oldSrv[2] = { NULL, NULL };
    ID3D11UnorderedAccessView* oldUav[2] = { NULL, NULL };
    ID3D11SamplerState* oldSmp = NULL;
    ID3D11UnorderedAccessView* nullUav[2] = { NULL, NULL };
    ID3D11ShaderResourceView* nullSrv[2] = { NULL, NULL };
    const FLOAT one[4] = { 1.0f, 1.0f, 1.0f, 1.0f };
    ctx->CSGetShader(&oldCs, oldInst, &oldInstCount);
    ctx->CSGetConstantBuffers(2, 2, oldCb);
    ctx->CSGetConstantBuffers(12, 1, &oldCb12);
    ctx->CSGetConstantBuffers(13, 1, &oldCb13);
    ctx->CSGetShaderResources(0, 2, oldSrv);
    ctx->CSGetUnorderedAccessViews(0, 2, oldUav);
    ctx->CSGetSamplers(0, 1, &oldSmp);
    // 1) the dispatch list from Fox's live camera and sun
    ctx->CSSetShader(g_ssfSetupCs, NULL, 0);
    ctx->CSSetConstantBuffers(2, 2, foxCb);
    ctx->CSSetConstantBuffers(13, 1, &g_ssfSetupCb);
    ID3D11UnorderedAccessView* uav[2] = { g_ssfArgsUav, g_ssfDataUav };
    ctx->CSSetUnorderedAccessViews(0, 2, uav, NULL);
    ctx->Dispatch(1, 1, 1);
    // 2) the mask: cleared to lit, then Bend's wavefronts
    ctx->ClearUnorderedAccessViewFloat(g_ssfMaskUav, one);
    uav[0] = g_ssfMaskUav;
    uav[1] = NULL;
    ctx->CSSetUnorderedAccessViews(0, 2, uav, NULL);
    ID3D11ShaderResourceView* srv[2] = { depth, g_ssfDataSrv };
    ctx->CSSetShaderResources(0, 2, srv);
    ctx->CSSetSamplers(0, 1, &g_ssfBorder);
    ctx->CSSetShader(g_ssfBendCs, NULL, 0);
    for (UINT i = 0; i < 8; ++i)
    {
        ctx->CSSetConstantBuffers(12, 1, &g_ssfIndexCb[i]);
        ctx->DispatchIndirect(g_ssfArgs, i * 12);
    }
    ctx->CSSetUnorderedAccessViews(0, 2, nullUav, NULL);
    ctx->CSSetShaderResources(0, 2, nullSrv);
    ctx->CSSetShader(oldCs, oldInstCount > 0 ? oldInst : NULL, oldInstCount);
    ctx->CSSetConstantBuffers(2, 2, oldCb);
    ctx->CSSetConstantBuffers(12, 1, &oldCb12);
    ctx->CSSetConstantBuffers(13, 1, &oldCb13);
    ctx->CSSetShaderResources(0, 2, oldSrv);
    ctx->CSSetUnorderedAccessViews(0, 2, oldUav, NULL);
    ctx->CSSetSamplers(0, 1, &oldSmp);
    cs_release((IUnknown**)&oldCs);
    for (UINT i = 0; i < oldInstCount && i < 16; ++i)
    {
        cs_release((IUnknown**)&oldInst[i]);
    }
    for (int i = 0; i < 2; ++i)
    {
        cs_release((IUnknown**)&oldCb[i]);
        cs_release((IUnknown**)&oldSrv[i]);
        cs_release((IUnknown**)&oldUav[i]);
    }
    cs_release((IUnknown**)&oldCb12);
    cs_release((IUnknown**)&oldCb13);
    cs_release((IUnknown**)&oldSmp);
    InterlockedIncrement(&g_ssfRuns);
    g_ssfTick = GetTickCount();
}

// sun_bind, before our sun PS draws (Fox's depth at PS t2 and its cPSScene / cPSLight at b2 / b3 are bound): at the near sun
// draw, the far mask; at every one of our sun draws (near and distant), the mask at t19 and its settings at b9. Nothing is bound
// while the switch is off (b9 then reads as zeros: off).
static void ssf_bind(ID3D11DeviceContext* ctx, int nearPass)
{
    t_ssfBound = 0;
    if (!g_ssfOn || g_ssfFailed)
    {
        return;
    }
    ID3D11Device* dev = NULL;
    ctx->GetDevice(&dev);
    if (dev == NULL)
    {
        return;
    }
    if (nearPass)
    {
        ID3D11ShaderResourceView* depth = NULL;
        ID3D11Buffer* foxCb[2] = { NULL, NULL };
        ctx->PSGetShaderResources(2, 1, &depth);
        ctx->PSGetConstantBuffers(2, 2, foxCb);
        if (depth != NULL && foxCb[0] != NULL && foxCb[1] != NULL)
        {
            ID3D11Resource* res = NULL;
            ID3D11Texture2D* tex = NULL;
            D3D11_TEXTURE2D_DESC td = {};
            depth->GetResource(&res);
            if (res != NULL && SUCCEEDED(res->QueryInterface(__uuidof(ID3D11Texture2D), (void**)&tex)) && tex != NULL)
            {
                tex->GetDesc(&td);
                tex->Release();
            }
            cs_release((IUnknown**)&res);
            AcquireSRWLockExclusive(&g_ssfLock);
            if (td.Width > 0 && ssf_ensure_locked(dev, td.Width, td.Height))
            {
                ssf_run_locked(ctx, foxCb, depth);
            }
            ReleaseSRWLockExclusive(&g_ssfLock);
        }
        cs_release((IUnknown**)&depth);
        cs_release((IUnknown**)&foxCb[0]);
        cs_release((IUnknown**)&foxCb[1]);
    }
    ID3D11Buffer* cb = g_ssfMaskSrv != NULL && g_ssfRuns > 0 ? ssf_ps_cb(dev) : NULL;
    dev->Release();
    if (cb == NULL)
    {
        return;
    }
    ctx->PSGetShaderResources(kSsfPsSlot, 1, &t_ssfOldSrv);
    ctx->PSGetConstantBuffers(kSsfCbSlot, 1, &t_ssfOldCb);
    ctx->PSSetShaderResources(kSsfPsSlot, 1, &g_ssfMaskSrv);
    ctx->PSSetConstantBuffers(kSsfCbSlot, 1, &cb);
    cb->Release();
    t_ssfBound = 1;
}

// cs_draw, after each of our sun draws: what ssf_bind replaced
static void ssf_unbind(ID3D11DeviceContext* ctx)
{
    if (!t_ssfBound)
    {
        return;
    }
    ctx->PSSetShaderResources(kSsfPsSlot, 1, &t_ssfOldSrv);
    ctx->PSSetConstantBuffers(kSsfCbSlot, 1, &t_ssfOldCb);
    cs_release((IUnknown**)&t_ssfOldSrv);
    cs_release((IUnknown**)&t_ssfOldCb);
    t_ssfBound = 0;
}
