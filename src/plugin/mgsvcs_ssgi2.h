// Screen-space GI v2 (ADR-0066 S1): the bounce and the shading of corners and gaps from the screen alone, the game's own ambient
// for everything the screen cannot know. Off by default ([ssgi2] enable = 0, Developer tools > NOW TESTING; needs Global
// Illumination on): off, today's GI runs exactly as before.
// On, at the lighting combine in place of today's SSILVB pass (gi_draw): three compute passes of ssgi2_cs.hlsl at half resolution
// (gather: the visibility-bitmask march, 4 slices a frame turning every frame; temporal: last frames' result reprojected with
// the camera; filter: edge-aware 5 x 5), written where the combine reads its GI (t14): rgb = the bounce, a = 1 - AO with the
// AO = T^(1 + 3 (1 - T)) (S0's adaptive curve, amendment 1); the combine is told to use that AO alone (AO source 1, strength 1,
// no screen-AO share) and the voxel GI's bounce step is skipped (vg_run, g_ss2Ran) so nothing is counted twice; its voxel
// reflections stay. At Fox's ambient pass (amb_after_draw) the diffuse light buffer is copied once (the game's ambient there):
// the gather swaps it for last frame's result at what the rays hit (more bounces, as S0 scored).
// Included by mgsvcs_core.cpp after vg_run (next to mgsvcs_probe_light.h).
#pragma once

static int g_ss2Enable = 0;              // [ssgi2] enable (menu-saved)
static int g_ss2Tried = 0;
static int g_ss2Failed = 0;
static ID3D11ComputeShader* g_ss2GatherCs = NULL;
static ID3D11ComputeShader* g_ss2TempCs = NULL;
static ID3D11ComputeShader* g_ss2FilterCs = NULL;
static ID3D11Buffer* g_ss2Cb = NULL;
struct Ss2Tex
{
    ID3D11Texture2D* t;
    ID3D11ShaderResourceView* s;
    ID3D11UnorderedAccessView* u;
};
static Ss2Tex g_ss2Cur = {};
static Ss2Tex g_ss2Hist[2] = {};
static Ss2Tex g_ss2HistZ[2] = {};
static Ss2Tex g_ss2Out[2] = {};
static UINT g_ss2W = 0;                  // half-res size of the targets
static UINT g_ss2H = 0;
static int g_ss2New = 0;                 // index of the newest history / output
static int g_ss2NeedClear = 1;
static ID3D11Texture2D* g_ss2Amb = NULL; // the game's ambient (diffuse light buffer at its ambient pass), full res
static ID3D11ShaderResourceView* g_ss2AmbSrv = NULL;
static D3D11_TEXTURE2D_DESC g_ss2AmbDesc = {};
static volatile LONG g_ss2AmbFresh = 0;  // copied since the last combine
static float g_ss2Prev[120];             // last combine's cPSScene rows (view, projection, jitter, eye)
static int g_ss2PrevOk = 0;
static LARGE_INTEGER g_ss2Qpc = {};
static float g_ss2Dt = 0.025f;
static UINT g_ss2Frame = 0;
static volatile LONG g_ss2Runs = 0;      // menu status
static int g_ss2Ran = 0;                 // this combine: our result is in t14 (vg_run skips its bounce)
static const char* g_ss2WhyNot = "";

struct Ss2Cb
{
    float s0[4];        // reach, steps, slices, thickness
    float s1[4];        // frame, blend floor, history cap, ambient copy ok
    float s2[4];        // AO curve c, bounce scale, backface mode, history usable
    float prev[3][4];   // last frame's rows 8..10
    float prevProj[4];  // row 21
    float prevJit[4];   // row 28
};

static int ss2_parse_key(const char* section, const char* line, const char* eq)
{
    if (_stricmp(section, "ssgi2") != 0)
    {
        return 0;
    }
    if (strstr(line, "enable"))
    {
        g_ss2Enable = atoi(eq + 1) != 0 ? 1 : 0;
        return 1;
    }
    return 0;
}

static void ss2_tex_release(Ss2Tex* t)
{
    gi_release((IUnknown**)&t->s);
    gi_release((IUnknown**)&t->u);
    gi_release((IUnknown**)&t->t);
}

static int ss2_tex(ID3D11Device* dev, UINT w, UINT h, DXGI_FORMAT fmt, Ss2Tex* t)
{
    D3D11_TEXTURE2D_DESC td = {};
    td.Width = w;
    td.Height = h;
    td.MipLevels = 1;
    td.ArraySize = 1;
    td.Format = fmt;
    td.SampleDesc.Count = 1;
    td.Usage = D3D11_USAGE_DEFAULT;
    td.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS;
    return SUCCEEDED(dev->CreateTexture2D(&td, NULL, &t->t)) && SUCCEEDED(dev->CreateShaderResourceView(t->t, NULL, &t->s)) &&
        SUCCEEDED(dev->CreateUnorderedAccessView(t->t, NULL, &t->u));
}

static int ss2_ensure(ID3D11Device* dev, UINT w, UINT h)
{
    if (g_ss2Failed || dev == NULL || w == 0 || h == 0)
    {
        return 0;
    }
    if (!g_ss2Tried)
    {
        g_ss2Tried = 1;
        D3D_SHADER_MACRO mg[2] = { { "SSGI2_GATHER", "1" }, { NULL, NULL } };
        D3D_SHADER_MACRO mt[2] = { { "SSGI2_TEMPORAL", "1" }, { NULL, NULL } };
        D3D_SHADER_MACRO mf[2] = { { "SSGI2_FILTER", "1" }, { NULL, NULL } };
        g_ss2GatherCs = gi_compile_cs(dev, "ssgi2_cs.hlsl", mg);
        g_ss2TempCs = gi_compile_cs(dev, "ssgi2_cs.hlsl", mt);
        g_ss2FilterCs = gi_compile_cs(dev, "ssgi2_cs.hlsl", mf);
        D3D11_BUFFER_DESC cd = {};
        cd.ByteWidth = sizeof(Ss2Cb);
        cd.Usage = D3D11_USAGE_DEFAULT;
        cd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
        if (g_ss2GatherCs == NULL || g_ss2TempCs == NULL || g_ss2FilterCs == NULL || FAILED(dev->CreateBuffer(&cd, NULL, &g_ss2Cb)))
        {
            g_ss2Failed = 1;
            log_core("mgsvcs_core: screen-space GI v2 off (a shader did not build; see above)");
            return 0;
        }
        log_core("mgsvcs_core: screen-space GI v2 compiled (gather, history, filter)");
    }
    if (g_ss2Cur.t != NULL && g_ss2W == w && g_ss2H == h)
    {
        return 1;
    }
    ss2_tex_release(&g_ss2Cur);
    for (int i = 0; i < 2; ++i)
    {
        ss2_tex_release(&g_ss2Hist[i]);
        ss2_tex_release(&g_ss2HistZ[i]);
        ss2_tex_release(&g_ss2Out[i]);
    }
    int ok = ss2_tex(dev, w, h, DXGI_FORMAT_R16G16B16A16_FLOAT, &g_ss2Cur);
    for (int i = 0; i < 2 && ok; ++i)
    {
        ok = ss2_tex(dev, w, h, DXGI_FORMAT_R16G16B16A16_FLOAT, &g_ss2Hist[i]) &&
            ss2_tex(dev, w, h, DXGI_FORMAT_R32G32_FLOAT, &g_ss2HistZ[i]) &&
            ss2_tex(dev, w, h, DXGI_FORMAT_R16G16B16A16_FLOAT, &g_ss2Out[i]);
    }
    if (!ok)
    {
        g_ss2Failed = 1;
        log_core("mgsvcs_core: screen-space GI v2 off (target creation failed)");
        return 0;
    }
    g_ss2W = w;
    g_ss2H = h;
    g_ss2NeedClear = 1;
    g_ss2PrevOk = 0;
    return 1;
}

// At Fox's ambient pass, after our ambient passes (amb_after_draw): the diffuse light buffer then holds the ambient alone
static void ss2_amb_copy(ID3D11DeviceContext* ctx, ID3D11Device* dev)
{
    if (!g_ss2Enable || g_ss2Failed || ctx == NULL || dev == NULL)
    {
        return;
    }
    ID3D11RenderTargetView* rtv = NULL;
    ctx->OMGetRenderTargets(1, &rtv, NULL);
    if (rtv == NULL)
    {
        return;
    }
    ID3D11Resource* res = NULL;
    rtv->GetResource(&res);
    rtv->Release();
    ID3D11Texture2D* src = NULL;
    if (res == NULL || FAILED(res->QueryInterface(__uuidof(ID3D11Texture2D), (void**)&src)) || src == NULL)
    {
        gi_release((IUnknown**)&res);
        return;
    }
    res->Release();
    D3D11_TEXTURE2D_DESC sd = {};
    src->GetDesc(&sd);
    if (sd.SampleDesc.Count != 1 || sd.ArraySize != 1)
    {
        src->Release();
        return;
    }
    if (g_ss2Amb == NULL || g_ss2AmbDesc.Width != sd.Width || g_ss2AmbDesc.Height != sd.Height || g_ss2AmbDesc.Format != sd.Format)
    {
        gi_release((IUnknown**)&g_ss2AmbSrv);
        gi_release((IUnknown**)&g_ss2Amb);
        D3D11_TEXTURE2D_DESC td = sd;
        td.MipLevels = 1;
        td.Usage = D3D11_USAGE_DEFAULT;
        td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        td.CPUAccessFlags = 0;
        td.MiscFlags = 0;
        D3D11_SHADER_RESOURCE_VIEW_DESC vd = {};
        vd.Format = sd.Format == DXGI_FORMAT_R16G16B16A16_TYPELESS ? DXGI_FORMAT_R16G16B16A16_FLOAT : sd.Format;
        vd.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
        vd.Texture2D.MipLevels = 1;
        if (FAILED(dev->CreateTexture2D(&td, NULL, &g_ss2Amb)) || FAILED(dev->CreateShaderResourceView(g_ss2Amb, &vd, &g_ss2AmbSrv)))
        {
            gi_release((IUnknown**)&g_ss2AmbSrv);
            gi_release((IUnknown**)&g_ss2Amb);
            src->Release();
            return;
        }
        g_ss2AmbDesc = sd;
    }
    if (sd.MipLevels == 1)
    {
        ctx->CopyResource(g_ss2Amb, src);
    }
    else
    {
        ctx->CopySubresourceRegion(g_ss2Amb, 0, 0, 0, 0, src, 0, NULL);
    }
    src->Release();
    InterlockedExchange(&g_ss2AmbFresh, 1);
}

// In gi_draw: will this frame's GI come from us? (the combine's settings are written before the passes run)
static int ss2_wanted(void)
{
    return g_ss2Enable && !g_ss2Failed;
}

// At the lighting combine, in place of gi_run_cs. in4: depth, normal, diffuse light, albedo. Returns our output for t14 (NULL:
// did not run, today's GI path stays).
static ID3D11ShaderResourceView* ss2_run(ID3D11DeviceContext* ctx, ID3D11ShaderResourceView* const in4[4], ID3D11Buffer* sceneCb)
{
    g_ss2Ran = 0;
    if (!ss2_wanted() || ctx == NULL || sceneCb == NULL || g_giCb == NULL || in4[0] == NULL || in4[1] == NULL || in4[2] == NULL ||
        in4[3] == NULL)
    {
        g_ss2WhyNot = g_ss2Failed ? "failed to build (see the log)" : "the combine's inputs are missing";
        return NULL;
    }
    float sr[120];
    if (!(load_scene_upload(ctx, sceneCb, sr) || load_scene_upload_any(sceneCb, sr)))
    {
        g_ss2WhyNot = "no scene constants";
        return NULL;
    }
    ID3D11Device* dev = NULL;
    ctx->GetDevice(&dev);
    const int ready = ss2_ensure(dev, g_giW, g_giH);
    if (dev != NULL)
    {
        dev->Release();
    }
    if (!ready)
    {
        g_ss2WhyNot = g_ss2Failed ? "failed to build (see the log)" : "no GI targets yet";
        return NULL;
    }
    g_ss2WhyNot = "";
    if (g_ss2NeedClear)
    {
        const FLOAT z4[4] = { 0.0f, 0.0f, 0.0f, 0.0f };
        for (int i = 0; i < 2; ++i)
        {
            ctx->ClearUnorderedAccessViewFloat(g_ss2HistZ[i].u, z4);   // frames 0 = no history
            ctx->ClearUnorderedAccessViewFloat(g_ss2Out[i].u, z4);     // no bounce, no occlusion yet
        }
        g_ss2NeedClear = 0;
        g_ss2PrevOk = 0;
    }
    // frame time (the blend floor follows it) and the camera: a cut (> 3 m in one frame) drops the history; standing still keeps
    // it longer
    LARGE_INTEGER qf;
    LARGE_INTEGER qn;
    QueryPerformanceFrequency(&qf);
    QueryPerformanceCounter(&qn);
    if (g_ss2Qpc.QuadPart != 0 && qf.QuadPart != 0)
    {
        float dt = (float)((double)(qn.QuadPart - g_ss2Qpc.QuadPart) / (double)qf.QuadPart);
        dt = dt < 0.004f ? 0.004f : (dt > 0.1f ? 0.1f : dt);
        g_ss2Dt = g_ss2Dt * 0.9f + dt * 0.1f;
    }
    g_ss2Qpc = qn;
    int histOk = g_ss2PrevOk;
    int still = 0;
    if (histOk)
    {
        const float dx = sr[80] - g_ss2Prev[80];
        const float dy = sr[81] - g_ss2Prev[81];
        const float dz = sr[82] - g_ss2Prev[82];
        histOk = dx * dx + dy * dy + dz * dz < 9.0f;
        float rot = 0.0f;
        for (int k = 32; k < 44; ++k)
        {
            rot += fabsf(sr[k] - g_ss2Prev[k]);
        }
        still = histOk && dx * dx + dy * dy + dz * dz < 1e-6f && rot < 1e-4f;
    }
    const float tau = still ? 1.5f : 0.25f;
    Ss2Cb cb = {};
    cb.s0[0] = 5.0f;    // reach (m): S0's A0 (5 m did as well as 15 m)
    cb.s0[1] = 20.0f;   // steps per side
    cb.s0[2] = 4.0f;    // slices per frame
    cb.s0[3] = 1.0f;    // thickness (m)
    cb.s1[0] = (float)(g_ss2Frame++ & 1023u);
    cb.s1[1] = 1.0f - expf(-g_ss2Dt / tau);
    cb.s1[2] = still ? 64.0f : 16.0f;
    cb.s1[3] = (InterlockedExchange(&g_ss2AmbFresh, 0) != 0 && g_ss2AmbSrv != NULL) ? 1.0f : 0.0f;
    cb.s2[0] = 3.0f;    // adaptive AO: T^(1 + 3 (1 - T))
    cb.s2[1] = 1.0f;    // bounce scale
    cb.s2[2] = 0.0f;    // backfaces: black
    cb.s2[3] = histOk ? 1.0f : 0.0f;
    for (int r = 0; r < 3; ++r)
    {
        for (int c = 0; c < 4; ++c)
        {
            cb.prev[r][c] = g_ss2Prev[(8 + r) * 4 + c];
        }
    }
    for (int c = 0; c < 4; ++c)
    {
        cb.prevProj[c] = g_ss2Prev[21 * 4 + c];
        cb.prevJit[c] = g_ss2Prev[28 * 4 + c];
    }
    ctx->UpdateSubresource(g_ss2Cb, 0, NULL, &cb, 0, 0);
    memcpy(g_ss2Prev, sr, sizeof(g_ss2Prev));
    g_ss2PrevOk = 1;
    const int older = g_ss2New;
    const int newer = 1 - g_ss2New;

    ID3D11ComputeShader* oldCs = NULL;
    ID3D11ClassInstance* oldInst[16];
    UINT oldInstCount = 16;
    ID3D11Buffer* oldCb[3] = { NULL, NULL, NULL };   // b2, b12, b13
    ID3D11ShaderResourceView* oldSrv[9] = {};
    ID3D11UnorderedAccessView* oldUav[2] = { NULL, NULL };
    ID3D11ShaderResourceView* nullSrv[9] = {};
    ID3D11UnorderedAccessView* nullUav[2] = { NULL, NULL };
    ctx->CSGetShader(&oldCs, oldInst, &oldInstCount);
    ctx->CSGetConstantBuffers(2, 1, &oldCb[0]);
    ctx->CSGetConstantBuffers(12, 1, &oldCb[1]);
    ctx->CSGetConstantBuffers(13, 1, &oldCb[2]);
    ctx->CSGetShaderResources(0, 9, oldSrv);
    ctx->CSGetUnorderedAccessViews(0, 2, oldUav);
    ctx->CSSetConstantBuffers(2, 1, &sceneCb);
    ctx->CSSetConstantBuffers(12, 1, &g_ss2Cb);
    ctx->CSSetConstantBuffers(13, 1, &g_giCb);
    const UINT gx = (g_ss2W + 7) / 8;
    const UINT gy = (g_ss2H + 7) / 8;
    {
        // 1) gather
        ID3D11ShaderResourceView* s[6] = { in4[0], in4[1], in4[2], in4[3], g_ss2Out[older].s, cb.s1[3] > 0.5f ? g_ss2AmbSrv : NULL };
        ctx->CSSetShaderResources(0, 6, s);
        ctx->CSSetUnorderedAccessViews(0, 1, &g_ss2Cur.u, NULL);
        ctx->CSSetShader(g_ss2GatherCs, NULL, 0);
        ctx->Dispatch(gx, gy, 1);
        ctx->CSSetUnorderedAccessViews(0, 2, nullUav, NULL);
        ctx->CSSetShaderResources(0, 9, nullSrv);
    }
    {
        // 2) history
        ID3D11ShaderResourceView* s[9] = { in4[0], NULL, NULL, NULL, NULL, NULL, g_ss2Cur.s, g_ss2Hist[older].s, g_ss2HistZ[older].s };
        ID3D11UnorderedAccessView* u[2] = { g_ss2Hist[newer].u, g_ss2HistZ[newer].u };
        ctx->CSSetShaderResources(0, 9, s);
        ctx->CSSetUnorderedAccessViews(0, 2, u, NULL);
        ctx->CSSetShader(g_ss2TempCs, NULL, 0);
        ctx->Dispatch(gx, gy, 1);
        ctx->CSSetUnorderedAccessViews(0, 2, nullUav, NULL);
        ctx->CSSetShaderResources(0, 9, nullSrv);
    }
    {
        // 3) filter -> the output the combine reads
        ID3D11ShaderResourceView* s[7] = { in4[0], in4[1], NULL, NULL, NULL, NULL, g_ss2Hist[newer].s };
        ctx->CSSetShaderResources(0, 7, s);
        ctx->CSSetUnorderedAccessViews(0, 1, &g_ss2Out[newer].u, NULL);
        ctx->CSSetShader(g_ss2FilterCs, NULL, 0);
        ctx->Dispatch(gx, gy, 1);
        ctx->CSSetUnorderedAccessViews(0, 2, nullUav, NULL);
        ctx->CSSetShaderResources(0, 9, nullSrv);
    }
    ctx->CSSetShader(oldCs, oldInst, oldInstCount);
    ctx->CSSetConstantBuffers(2, 1, &oldCb[0]);
    ctx->CSSetConstantBuffers(12, 1, &oldCb[1]);
    ctx->CSSetConstantBuffers(13, 1, &oldCb[2]);
    ctx->CSSetShaderResources(0, 9, oldSrv);
    ctx->CSSetUnorderedAccessViews(0, 2, oldUav, NULL);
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
    for (int i = 0; i < 9; ++i)
    {
        gi_release((IUnknown**)&oldSrv[i]);
    }
    gi_release((IUnknown**)&oldUav[0]);
    gi_release((IUnknown**)&oldUav[1]);
    g_ss2New = newer;
    g_ss2Ran = 1;
    InterlockedIncrement(&g_ss2Runs);
    static int logged = 0;
    if (!logged)
    {
        logged = 1;
        char line[200];
        _snprintf_s(line, sizeof(line), _TRUNCATE, "mgsvcs_core: screen-space GI v2 ran (first; %ux%u, bounce from the game's ambient %s)",
            g_ss2W, g_ss2H, cb.s1[3] > 0.5f ? "replaced (copy ok)" : "kept (no copy yet)");
        log_core(line);
    }
    return g_ss2Out[newer].s;
}
