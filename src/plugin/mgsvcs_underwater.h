#pragma once
// Underwater view in photo mode (ADR-0037 amendment 31; human 2026-10-18: "on this game we can't go underwater, but the camera on
// photo mode can. can we add a simple underwater stuff, just for those edge cases?").
// At Fox's colour grade draw (water_draw calls underwater_at_grade first), only while photo mode is on, [water] underwater_photo = 1
// and water was drawn in the last second: the grade's input image is copied and drawn back over itself through
// water_underwater_ps.hlsl, which decides on the GPU whether the camera is under the river surface (river map at the eye) or the sea
// level, and if so fades the scene into the water and draws the surface from below; above the water it copies the image unchanged.
// Included after mgsvcs_photo.h (g_photoActive) and mgsvcs_water.h (the water globals).

static ID3D11VertexShader* g_uwVs = NULL;
static ID3D11PixelShader* g_uwPs = NULL;
static ID3D11Buffer* g_uwCb = NULL;
static ID3D11SamplerState* g_uwSmp = NULL;
static ID3D11RasterizerState* g_uwRs = NULL;
static int g_uwFailed = 0;
static int g_uwLogged = 0;
static ID3D11Texture2D* g_uwCopy = NULL;
static ID3D11ShaderResourceView* g_uwCopySrv = NULL;
static D3D11_TEXTURE2D_DESC g_uwCopyDesc = {};
static DXGI_FORMAT g_uwCopyView = DXGI_FORMAT_UNKNOWN;
static ID3D11RenderTargetView* g_uwRtv = NULL;
static ID3D11Resource* g_uwRtvRes = NULL;   // pointer identity only: the image the RTV was made for

static int underwater_prepare(ID3D11Device* dev)
{
    if (g_uwPs != NULL)
    {
        return 1;
    }
    if (g_uwFailed)
    {
        return 0;
    }
    g_inCreateMagenta = 1;
    ID3DBlob* vb = water_compile_entry("water_underwater_ps.hlsl", "vs_5_0", NULL, "vs_main");
    ID3DBlob* pb = water_compile_entry("water_underwater_ps.hlsl", "ps_5_0", NULL, "ps_main");
    int ok = vb != NULL && pb != NULL &&
        SUCCEEDED(dev->CreateVertexShader(vb->GetBufferPointer(), vb->GetBufferSize(), NULL, &g_uwVs)) &&
        SUCCEEDED(dev->CreatePixelShader(pb->GetBufferPointer(), pb->GetBufferSize(), NULL, &g_uwPs));
    g_inCreateMagenta = 0;
    gi_release((IUnknown**)&vb);
    gi_release((IUnknown**)&pb);
    D3D11_BUFFER_DESC bd = {};
    bd.ByteWidth = 48;
    bd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    D3D11_SAMPLER_DESC sd = {};
    sd.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
    sd.AddressU = sd.AddressV = sd.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
    sd.MaxLOD = D3D11_FLOAT32_MAX;
    D3D11_RASTERIZER_DESC rd = {};
    rd.FillMode = D3D11_FILL_SOLID;
    rd.CullMode = D3D11_CULL_NONE;
    rd.DepthClipEnable = TRUE;
    ok = ok && SUCCEEDED(dev->CreateBuffer(&bd, NULL, &g_uwCb)) && SUCCEEDED(dev->CreateSamplerState(&sd, &g_uwSmp)) &&
        SUCCEEDED(dev->CreateRasterizerState(&rd, &g_uwRs));
    water_log_compiles("underwater view");
    if (!ok)
    {
        g_uwFailed = 1;
        gi_release((IUnknown**)&g_uwVs);
        gi_release((IUnknown**)&g_uwPs);
        log_core("mgsvcs_core: underwater view failed (off)");
        return 0;
    }
    log_core("mgsvcs_core: underwater view ready (photo mode)");
    return 1;
}

static void underwater_at_grade(ID3D11DeviceContext* ctx)
{
    double now = water_now();
    if (!g_waterUnderwater || !g_photoActive || g_uwSceneCb == NULL || g_uwDepthSrv == NULL || (now - g_uwNoteT) > 1.0)
    {
        return;
    }
    ID3D11ShaderResourceView* image = NULL;
    ctx->PSGetShaderResources(g_bloomImageSlot, 1, &image);
    if (image == NULL)
    {
        return;
    }
    ID3D11Device* dev = NULL;
    ctx->GetDevice(&dev);
    ID3D11Resource* res = NULL;
    image->GetResource(&res);
    ID3D11Texture2D* tex = NULL;
    D3D11_SHADER_RESOURCE_VIEW_DESC ivd = {};
    image->GetDesc(&ivd);
    int ok = dev != NULL && res != NULL && underwater_prepare(dev) &&
        SUCCEEDED(res->QueryInterface(__uuidof(ID3D11Texture2D), (void**)&tex)) && tex != NULL &&
        ivd.ViewDimension == D3D11_SRV_DIMENSION_TEXTURE2D;
    D3D11_TEXTURE2D_DESC td = {};
    if (ok)
    {
        tex->GetDesc(&td);
        ok = td.SampleDesc.Count == 1 && td.ArraySize == 1 && (td.BindFlags & D3D11_BIND_RENDER_TARGET) != 0;
    }
    if (ok && (g_uwCopy == NULL || g_uwCopyDesc.Width != td.Width || g_uwCopyDesc.Height != td.Height ||
        g_uwCopyDesc.Format != td.Format || g_uwCopyView != ivd.Format))
    {
        // a copy to read from while we draw over the image
        gi_release((IUnknown**)&g_uwCopySrv);
        gi_release((IUnknown**)&g_uwCopy);
        D3D11_TEXTURE2D_DESC cd = td;
        cd.MipLevels = 1;
        cd.Usage = D3D11_USAGE_DEFAULT;
        cd.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        cd.CPUAccessFlags = 0;
        cd.MiscFlags = 0;
        D3D11_SHADER_RESOURCE_VIEW_DESC sd = {};
        sd.Format = ivd.Format;
        sd.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
        sd.Texture2D.MipLevels = 1;
        ok = SUCCEEDED(dev->CreateTexture2D(&cd, NULL, &g_uwCopy)) && SUCCEEDED(dev->CreateShaderResourceView(g_uwCopy, &sd, &g_uwCopySrv));
        g_uwCopyDesc = td;
        g_uwCopyView = ivd.Format;
    }
    if (ok && (g_uwRtv == NULL || g_uwRtvRes != res))
    {
        // a render target view on the grade's input, in the view format Fox reads it with
        gi_release((IUnknown**)&g_uwRtv);
        D3D11_RENDER_TARGET_VIEW_DESC rd = {};
        rd.Format = ivd.Format;
        rd.ViewDimension = D3D11_RTV_DIMENSION_TEXTURE2D;
        ok = SUCCEEDED(dev->CreateRenderTargetView(res, &rd, &g_uwRtv));
        g_uwRtvRes = res;
    }
    if (ok)
    {
        ctx->CopySubresourceRegion(g_uwCopy, 0, 0, 0, 0, tex, 0, NULL);
        // the water of this map: river v3's region numbers (Afghanistan clear, Africa silty), the sea Jerlov-blue
        int rg = (g_river3Region >= 1 && g_river3Region <= 2) ? g_river3Region : 0;
        const int sea = g_waterLastOceanMain >= 0.0 && (now - g_waterLastOceanMain) < 1.0;
        float p[12];
        p[0] = 1.0f;
        p[1] = sea ? 1.0f : 0.0f;
        p[2] = (float)fmod(now, 1000.0);
        p[3] = 0.9f;                                                   // the water colour's light level (display space)
        if (sea || rg == 0)
        {
            p[4] = 0.45f; p[5] = 0.07f; p[6] = 0.03f; p[7] = 0.08f;    // open ocean: red gone in a few metres
            p[8] = 0.05f; p[9] = 0.22f; p[10] = 0.32f;
        }
        else
        {
            p[4] = kRiverRegionAbsorb[rg][0]; p[5] = kRiverRegionAbsorb[rg][1]; p[6] = kRiverRegionAbsorb[rg][2]; p[7] = kRiverRegionScatter[rg][3];
            p[8] = kRiverRegionScatter[rg][0]; p[9] = kRiverRegionScatter[rg][1]; p[10] = kRiverRegionScatter[rg][2];
        }
        p[11] = 2.0f;   // visibility scale: river water seen from inside is murkier than the bed seen from above
        ctx->UpdateSubresource(g_uwCb, 0, NULL, p, 0, 0);

        ID3D11RenderTargetView* oldRtv[8] = {};
        ID3D11DepthStencilView* oldDsv = NULL;
        ID3D11VertexShader* oldVs = NULL;
        ID3D11PixelShader* oldPs = NULL;
        ID3D11InputLayout* oldIl = NULL;
        D3D11_PRIMITIVE_TOPOLOGY oldTopo = D3D11_PRIMITIVE_TOPOLOGY_UNDEFINED;
        ID3D11ShaderResourceView* oldSrv[3] = {};
        ID3D11Buffer* oldCb[3] = {};   // b2, b5, b10
        ID3D11SamplerState* oldSmp = NULL;
        ID3D11BlendState* oldBs = NULL;
        FLOAT oldBf[4];
        UINT oldMask = 0;
        ID3D11DepthStencilState* oldDss = NULL;
        UINT oldRef = 0;
        ID3D11RasterizerState* oldRs = NULL;
        D3D11_VIEWPORT oldVp[D3D11_VIEWPORT_AND_SCISSORRECT_OBJECT_COUNT_PER_PIPELINE];
        UINT nvp = D3D11_VIEWPORT_AND_SCISSORRECT_OBJECT_COUNT_PER_PIPELINE;
        ctx->OMGetRenderTargets(8, oldRtv, &oldDsv);
        ctx->VSGetShader(&oldVs, NULL, NULL);
        ctx->PSGetShader(&oldPs, NULL, NULL);
        ctx->IAGetInputLayout(&oldIl);
        ctx->IAGetPrimitiveTopology(&oldTopo);
        ctx->PSGetShaderResources(0, 3, oldSrv);
        ctx->PSGetConstantBuffers(2, 1, &oldCb[0]);
        ctx->PSGetConstantBuffers(5, 1, &oldCb[1]);
        ctx->PSGetConstantBuffers(10, 1, &oldCb[2]);
        ctx->PSGetSamplers(0, 1, &oldSmp);
        ctx->OMGetBlendState(&oldBs, oldBf, &oldMask);
        ctx->OMGetDepthStencilState(&oldDss, &oldRef);
        ctx->RSGetState(&oldRs);
        ctx->RSGetViewports(&nvp, oldVp);

        D3D11_VIEWPORT vp = {};
        vp.Width = (float)td.Width;
        vp.Height = (float)td.Height;
        vp.MaxDepth = 1.0f;
        ID3D11ShaderResourceView* srv[3] = { g_waterRiverFlowSrv, g_uwCopySrv, g_uwDepthSrv };
        ID3D11Buffer* seaCb = g_waterSeaCb;
        ctx->OMSetRenderTargets(1, &g_uwRtv, NULL);
        ctx->VSSetShader(g_uwVs, NULL, 0);
        g_origPSSet(ctx, g_uwPs, NULL, 0);
        ctx->IASetInputLayout(NULL);
        ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        ctx->PSSetShaderResources(0, 3, srv);
        ctx->PSSetConstantBuffers(2, 1, &g_uwSceneCb);
        ctx->PSSetConstantBuffers(5, 1, &seaCb);
        ctx->PSSetConstantBuffers(10, 1, &g_uwCb);
        ctx->PSSetSamplers(0, 1, &g_uwSmp);
        ctx->OMSetBlendState(NULL, NULL, 0xffffffff);
        ctx->OMSetDepthStencilState(NULL, 0);
        ctx->RSSetState(g_uwRs);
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

        ID3D11ShaderResourceView* nullSrv[3] = {};
        ctx->PSSetShaderResources(0, 3, nullSrv);
        ctx->OMSetRenderTargets(8, oldRtv, oldDsv);
        ctx->VSSetShader(oldVs, NULL, 0);
        g_origPSSet(ctx, oldPs, NULL, 0);
        ctx->IASetInputLayout(oldIl);
        ctx->IASetPrimitiveTopology(oldTopo);
        ctx->PSSetShaderResources(0, 3, oldSrv);
        ctx->PSSetShaderResources(g_bloomImageSlot, 1, &image);   // the grade reads the image again (it was a target meanwhile)
        ctx->PSSetConstantBuffers(2, 1, &oldCb[0]);
        ctx->PSSetConstantBuffers(5, 1, &oldCb[1]);
        ctx->PSSetConstantBuffers(10, 1, &oldCb[2]);
        ctx->PSSetSamplers(0, 1, &oldSmp);
        ctx->OMSetBlendState(oldBs, oldBf, oldMask);
        ctx->OMSetDepthStencilState(oldDss, oldRef);
        ctx->RSSetState(oldRs);
        ctx->RSSetViewports(nvp, oldVp);
        for (int i = 0; i < 8; ++i)
        {
            gi_release((IUnknown**)&oldRtv[i]);
        }
        gi_release((IUnknown**)&oldDsv);
        gi_release((IUnknown**)&oldVs);
        gi_release((IUnknown**)&oldPs);
        gi_release((IUnknown**)&oldIl);
        for (int i = 0; i < 3; ++i)
        {
            gi_release((IUnknown**)&oldSrv[i]);
            gi_release((IUnknown**)&oldCb[i]);
        }
        gi_release((IUnknown**)&oldSmp);
        gi_release((IUnknown**)&oldBs);
        gi_release((IUnknown**)&oldDss);
        gi_release((IUnknown**)&oldRs);
        if (!g_uwLogged)
        {
            g_uwLogged = 1;
            char line[160];
            _snprintf_s(line, sizeof(line), _TRUNCATE, "mgsvcs_core: underwater view drawn at the grade (first; %ux%u, view format %d, %s)",
                td.Width, td.Height, (int)ivd.Format, sea ? "sea" : "river");
            log_core(line);
        }
    }
    gi_release((IUnknown**)&tex);
    gi_release((IUnknown**)&res);
    gi_release((IUnknown**)&dev);
    gi_release((IUnknown**)&image);
}
