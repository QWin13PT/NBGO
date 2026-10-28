// Diagnostics build (2026-10-22, analysis/lighting_stability_review.md, tests/human/stability_bisection_card.md). Changes nothing
// on screen. Human: "Build the diagnostics build: log every change of the game's shadow set-up, the photo-mode flicker meter".
//
// 1. The game's sun shadow set-up logger ([lighting] diag_shadow_log): at Fox's sun draw the scene upload gives the nearest
//    cascade's size (cPSScene row 12), the other cascades' scales (row 19) and the field of view (row 4); the sun's cPSLight copy
//    (g_sunLightCopy, made at the same draw) is read back on the immediate context and gives the fade sphere ([8] centre ahead,
//    radius; [6].x = 1 / fade length). Snapshots showed the set-up varying from a 37 m to a 192 m fade at the same field of view:
//    every change is logged with the time ("shadow set-up changed ..."), at most 10 lines a second (then a count).
// 2. The flicker meter ([lighting] diag_flicker): in photo mode, with the camera still for 17+ frames, after the combine draw:
//    diag_flicker_cs.hlsl on a copy of the combine's output (see there). One log line a second while it measures, and the menu
//    shows the last reading.
#pragma once

// ---- 1. the shadow set-up logger
struct DiagSunSetup
{
    float fadeStart;   // m: the nearest point where the game's sun shadows start to fade
    float fadeGone;    // m: ... where they are gone
    float casc0;       // m: the nearest cascade's width
    float scale[3];    // cascades 1-3 relative to cascade 0 (row 19)
    float fov;         // deg, horizontal
};
static SRWLOCK g_diagLock = SRWLOCK_INIT;
static float g_diagScene[5] = { 0, 0, 0, 0, 0 };   // casc0, scale x3, fov (from the latest sun draw's scene upload)
static volatile LONG g_diagSceneValid = 0;
static DiagSunSetup g_diagLast = {};                // the set-up last logged (menu)
static volatile LONG g_diagChanges = 0;             // changes logged since start (menu)
static ID3D11Buffer* g_diagLightStage[3] = { NULL, NULL, NULL };
static UINT g_diagLightN = 0;

// gi_note_sun_draw (Fox's sun draw, any context): the cascades and the field of view from this frame's scene upload
static void diag_note_sun(ID3D11DeviceContext* ctx)
{
    if (!g_diagShadowLog)
    {
        return;
    }
    ID3D11Buffer* scene = NULL;
    ctx->PSGetConstantBuffers(2, 1, &scene);
    if (scene == NULL)
    {
        return;
    }
    float r[kSceneCbBytes / 4];
    if (load_scene_upload(ctx, scene, r) || load_scene_upload_any(scene, r))
    {
        const float row12 = sqrtf(r[48] * r[48] + r[49] * r[49] + r[50] * r[50]);
        const float xs = fabsf(r[16]);
        float v[5];
        v[0] = row12 > 1e-6f ? 2.0f / row12 : 0.0f;
        v[1] = r[76];
        v[2] = r[77];
        v[3] = r[78];
        v[4] = xs > 1e-6f ? 2.0f * atanf(1.0f / xs) * 57.29578f : 0.0f;
        AcquireSRWLockExclusive(&g_diagLock);
        memcpy(g_diagScene, v, sizeof(v));
        ReleaseSRWLockExclusive(&g_diagLock);
        InterlockedExchange(&g_diagSceneValid, 1);
    }
    scene->Release();
}

// ---- 2. the flicker meter
static ID3D11ComputeShader* g_diagFlickCs = NULL;
static int g_diagFlickFailed = 0;
static ID3D11Texture2D* g_diagImg = NULL;            // copy of the combine's output
static ID3D11ShaderResourceView* g_diagImgSrv = NULL;
static ID3D11Texture2D* g_diagRing = NULL;           // half-res luminance x 16 phases (R32F)
static ID3D11UnorderedAccessView* g_diagRingUav = NULL;
static ID3D11Buffer* g_diagCount = NULL;             // 4 x uint, accumulating
static ID3D11UnorderedAccessView* g_diagCountUav = NULL;
static ID3D11Buffer* g_diagCountStage[3] = { NULL, NULL, NULL };
static UINT g_diagCountN = 0;
static ID3D11Buffer* g_diagCb = NULL;
static UINT g_diagW = 0, g_diagH = 0;
static float g_diagCam[15] = {};                     // last combine's camera (eye + rotation rows) for "still"
static int g_diagStill = 0;                          // frames the camera has been still
static int g_diagSliceWritten[16] = {};              // the slice holds a still frame (cleared when the camera moves)
static volatile LONG g_diagMeasured = 0;             // frames compared (menu / log)
static float g_diagPct3 = -1.0f, g_diagPct10 = -1.0f, g_diagMeanDy = 0.0f;   // last second's reading (menu)
static DWORD g_diagReadingTick = 0;
static int g_diagJitterMode = 0;                     // the last reading compared same jitter phases (1) or last frame (0)

static int diag_flicker_ensure(ID3D11Device* dev, const D3D11_TEXTURE2D_DESC& src)
{
    if (g_diagFlickFailed)
    {
        return 0;
    }
    if (g_diagImg != NULL && (g_diagW != src.Width || g_diagH != src.Height))
    {
        gi_release((IUnknown**)&g_diagImgSrv);
        gi_release((IUnknown**)&g_diagImg);
        gi_release((IUnknown**)&g_diagRingUav);
        gi_release((IUnknown**)&g_diagRing);
        memset(g_diagSliceWritten, 0, sizeof(g_diagSliceWritten));
    }
    if (g_diagFlickCs == NULL)
    {
        g_diagFlickCs = gi_compile_cs(dev, "diag_flicker_cs.hlsl", NULL);
        D3D11_BUFFER_DESC bd = {};
        bd.ByteWidth = 16;
        bd.Usage = D3D11_USAGE_DEFAULT;
        bd.BindFlags = D3D11_BIND_UNORDERED_ACCESS;
        bd.MiscFlags = D3D11_RESOURCE_MISC_BUFFER_ALLOW_RAW_VIEWS;
        const UINT zero[4] = { 0u, 0u, 0u, 0u };
        D3D11_SUBRESOURCE_DATA zi = { zero, 0, 0 };
        dev->CreateBuffer(&bd, &zi, &g_diagCount);
        D3D11_UNORDERED_ACCESS_VIEW_DESC ud = {};
        ud.Format = DXGI_FORMAT_R32_TYPELESS;
        ud.ViewDimension = D3D11_UAV_DIMENSION_BUFFER;
        ud.Buffer.NumElements = 4;
        ud.Buffer.Flags = D3D11_BUFFER_UAV_FLAG_RAW;
        if (g_diagCount != NULL)
        {
            dev->CreateUnorderedAccessView(g_diagCount, &ud, &g_diagCountUav);
        }
        D3D11_BUFFER_DESC sd = {};
        sd.ByteWidth = 16;
        sd.Usage = D3D11_USAGE_STAGING;
        sd.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        for (int i = 0; i < 3; ++i)
        {
            dev->CreateBuffer(&sd, NULL, &g_diagCountStage[i]);
        }
        D3D11_BUFFER_DESC cd = {};
        cd.ByteWidth = 16;
        cd.Usage = D3D11_USAGE_DEFAULT;
        cd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
        dev->CreateBuffer(&cd, NULL, &g_diagCb);
        if (g_diagFlickCs == NULL || g_diagCountUav == NULL || g_diagCb == NULL || g_diagCountStage[2] == NULL)
        {
            g_diagFlickFailed = 1;
            log_core("mgsvcs_core: flicker meter not available (shader or buffers; see above)");
            return 0;
        }
        log_core("mgsvcs_core: flicker meter ready (photo mode, camera still: frame-to-frame change of the lit image)");
    }
    if (g_diagImg == NULL)
    {
        D3D11_TEXTURE2D_DESC td = src;
        td.MipLevels = 1;
        td.ArraySize = 1;
        td.SampleDesc.Count = 1;
        td.SampleDesc.Quality = 0;
        td.Usage = D3D11_USAGE_DEFAULT;
        td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        td.CPUAccessFlags = 0;
        td.MiscFlags = 0;
        D3D11_SHADER_RESOURCE_VIEW_DESC vd = {};
        vd.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
        vd.Texture2D.MipLevels = 1;
        vd.Format = src.Format == DXGI_FORMAT_B8G8R8A8_TYPELESS ? DXGI_FORMAT_B8G8R8A8_UNORM :
            (src.Format == DXGI_FORMAT_R8G8B8A8_TYPELESS ? DXGI_FORMAT_R8G8B8A8_UNORM :
            (src.Format == DXGI_FORMAT_R16G16B16A16_TYPELESS ? DXGI_FORMAT_R16G16B16A16_FLOAT :
            (src.Format == DXGI_FORMAT_R10G10B10A2_TYPELESS ? DXGI_FORMAT_R10G10B10A2_UNORM : src.Format)));
        D3D11_TEXTURE2D_DESC rd = {};
        rd.Width = (src.Width + 1u) / 2u;
        rd.Height = (src.Height + 1u) / 2u;
        rd.MipLevels = 1;
        rd.ArraySize = 16;
        rd.Format = DXGI_FORMAT_R32_FLOAT;
        rd.SampleDesc.Count = 1;
        rd.Usage = D3D11_USAGE_DEFAULT;
        rd.BindFlags = D3D11_BIND_UNORDERED_ACCESS;
        if (FAILED(dev->CreateTexture2D(&td, NULL, &g_diagImg)) ||
            FAILED(dev->CreateShaderResourceView(g_diagImg, &vd, &g_diagImgSrv)) ||
            FAILED(dev->CreateTexture2D(&rd, NULL, &g_diagRing)) ||
            FAILED(dev->CreateUnorderedAccessView(g_diagRing, NULL, &g_diagRingUav)))
        {
            g_diagFlickFailed = 1;
            char line[200];
            _snprintf_s(line, sizeof(line), _TRUNCATE, "mgsvcs_core: flicker meter not available (combine target %ux%u format %d)",
                src.Width, src.Height, (int)src.Format);
            log_core(line);
            gi_release((IUnknown**)&g_diagImgSrv);
            gi_release((IUnknown**)&g_diagImg);
            gi_release((IUnknown**)&g_diagRingUav);
            gi_release((IUnknown**)&g_diagRing);
            return 0;
        }
        g_diagW = src.Width;
        g_diagH = src.Height;
    }
    return 1;
}

// right after the combine draw (gi_draw / tone_params_draw returned 1; any context): measure when in photo mode and still
static void diag_after_combine(ID3D11DeviceContext* ctx)
{
    if (!g_diagFlicker || !g_photoActive || g_diagFlickFailed)
    {
        g_diagStill = 0;
        return;
    }
    // the camera: still when the eye and the view rotation did not change since the last combine
    ID3D11Buffer* scene = NULL;
    ctx->PSGetConstantBuffers(2, 1, &scene);
    float r[kSceneCbBytes / 4];
    int haveCam = scene != NULL && load_scene_upload_any(scene, r);
    gi_release((IUnknown**)&scene);
    if (!haveCam)
    {
        g_diagStill = 0;
        return;
    }
    float cam[15];
    memcpy(cam, &r[32], 12 * sizeof(float));   // rows 8-10: view to world
    memcpy(&cam[12], &r[80], 3 * sizeof(float));   // row 20: the eye
    int same = 1;
    for (int i = 0; i < 15 && same; ++i)
    {
        same = fabsf(cam[i] - g_diagCam[i]) < 1e-4f * (1.0f + fabsf(cam[i]));
    }
    memcpy(g_diagCam, cam, sizeof(cam));
    if (!same)
    {
        g_diagStill = 0;
        memset(g_diagSliceWritten, 0, sizeof(g_diagSliceWritten));
    }
    else
    {
        ++g_diagStill;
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
    D3D11_RESOURCE_DIMENSION kind = D3D11_RESOURCE_DIMENSION_UNKNOWN;
    if (res != NULL)
    {
        res->GetType(&kind);
    }
    if (res == NULL || kind != D3D11_RESOURCE_DIMENSION_TEXTURE2D)
    {
        gi_release((IUnknown**)&res);
        return;
    }
    D3D11_TEXTURE2D_DESC td = {};
    static_cast<ID3D11Texture2D*>(res)->GetDesc(&td);
    ID3D11Device* dev = NULL;
    ctx->GetDevice(&dev);
    const int ok = dev != NULL && td.SampleDesc.Count == 1 && diag_flicker_ensure(dev, td);
    gi_release((IUnknown**)&dev);
    if (!ok)
    {
        gi_release((IUnknown**)&res);
        return;
    }
    ctx->CopyResource(g_diagImg, res);
    res->Release();
    const int jit = jitter_active();
    const UINT slice = jit ? (UINT)(g_jitterFrame & 15) : 0u;
    const UINT valid = (g_diagStill >= 17 && g_diagSliceWritten[slice]) ? 1u : 0u;
    g_diagSliceWritten[slice] = g_diagStill > 0 ? 1 : 0;
    g_diagJitterMode = jit;
    const UINT cb[4] = { (g_diagW + 1u) / 2u, (g_diagH + 1u) / 2u, slice, valid };
    ctx->UpdateSubresource(g_diagCb, 0, NULL, cb, 0, 0);
    ID3D11ComputeShader* oldCs = NULL;
    ID3D11ClassInstance* oldInst[16] = {};
    UINT oldInstN = 16;
    ctx->CSGetShader(&oldCs, oldInst, &oldInstN);
    ID3D11Buffer* oldCb = NULL;
    ctx->CSGetConstantBuffers(0, 1, &oldCb);
    ID3D11ShaderResourceView* oldSrv = NULL;
    ctx->CSGetShaderResources(0, 1, &oldSrv);
    ID3D11UnorderedAccessView* oldUav[2] = { NULL, NULL };
    ctx->CSGetUnorderedAccessViews(0, 2, oldUav);
    ctx->CSSetShader(g_diagFlickCs, NULL, 0);
    ctx->CSSetConstantBuffers(0, 1, &g_diagCb);
    ctx->CSSetShaderResources(0, 1, &g_diagImgSrv);
    ID3D11UnorderedAccessView* uavs[2] = { g_diagRingUav, g_diagCountUav };
    ctx->CSSetUnorderedAccessViews(0, 2, uavs, NULL);
    ctx->Dispatch((cb[0] + 7u) / 8u, (cb[1] + 7u) / 8u, 1);
    ID3D11ShaderResourceView* noSrv = NULL;
    ID3D11UnorderedAccessView* noUav[2] = { NULL, NULL };
    ctx->CSSetShaderResources(0, 1, &noSrv);
    ctx->CSSetUnorderedAccessViews(0, 2, noUav, NULL);
    ctx->CSSetShader(oldCs, oldInstN > 0 ? oldInst : NULL, oldInstN);
    ctx->CSSetConstantBuffers(0, 1, &oldCb);
    ctx->CSSetShaderResources(0, 1, &oldSrv);
    ctx->CSSetUnorderedAccessViews(0, 2, oldUav, NULL);
    gi_release((IUnknown**)&oldCs);
    for (UINT i = 0; i < oldInstN && i < 16; ++i)
    {
        gi_release((IUnknown**)&oldInst[i]);
    }
    gi_release((IUnknown**)&oldCb);
    gi_release((IUnknown**)&oldSrv);
    gi_release((IUnknown**)&oldUav[0]);
    gi_release((IUnknown**)&oldUav[1]);
}

// HookExecuteCommandList, immediate context, every call: read back the sun's constants and the meter's counts (two calls late,
// never waiting), log
static void diag_tick(ID3D11DeviceContext* ctx)
{
    if (ctx == NULL || ctx->GetType() != D3D11_DEVICE_CONTEXT_IMMEDIATE)
    {
        return;
    }
    static DWORD lastT = 0;
    const DWORD now = GetTickCount();
    if (now - lastT < 100u)
    {
        return;   // ten times a second is plenty
    }
    lastT = now;
    // 1. the sun's cPSLight copy
    if (g_diagShadowLog && g_sunLightCopy != NULL && g_diagSceneValid)
    {
        ID3D11Device* dev = NULL;
        ctx->GetDevice(&dev);
        if (g_diagLightStage[0] == NULL && dev != NULL)
        {
            D3D11_BUFFER_DESC ld = {};
            g_sunLightCopy->GetDesc(&ld);
            D3D11_BUFFER_DESC sd = {};
            sd.ByteWidth = ld.ByteWidth;
            sd.Usage = D3D11_USAGE_STAGING;
            sd.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
            for (int i = 0; i < 3; ++i)
            {
                dev->CreateBuffer(&sd, NULL, &g_diagLightStage[i]);
            }
        }
        gi_release((IUnknown**)&dev);
        if (g_diagLightStage[2] != NULL)
        {
            ctx->CopyResource(g_diagLightStage[g_diagLightN % 3], g_sunLightCopy);
            ++g_diagLightN;
            if (g_diagLightN >= 3)
            {
                ID3D11Buffer* st = g_diagLightStage[g_diagLightN % 3];   // written two ticks ago
                D3D11_MAPPED_SUBRESOURCE m = {};
                if (SUCCEEDED(ctx->Map(st, 0, D3D11_MAP_READ, D3D11_MAP_FLAG_DO_NOT_WAIT, &m)) && m.pData != NULL)
                {
                    const float* f = static_cast<const float*>(m.pData);
                    const float cx = f[32], rr = f[33], inv = f[24];
                    ctx->Unmap(st, 0);
                    DiagSunSetup s = {};
                    s.fadeStart = sqrtf(cx * cx + rr * rr);
                    s.fadeGone = s.fadeStart + (inv > 1e-6f ? 1.0f / inv : 0.0f);
                    AcquireSRWLockShared(&g_diagLock);
                    s.casc0 = g_diagScene[0];
                    s.scale[0] = g_diagScene[1];
                    s.scale[1] = g_diagScene[2];
                    s.scale[2] = g_diagScene[3];
                    s.fov = g_diagScene[4];
                    ReleaseSRWLockShared(&g_diagLock);
                    const int changed = fabsf(s.fadeStart - g_diagLast.fadeStart) > 0.5f ||
                        fabsf(s.fadeGone - g_diagLast.fadeGone) > 0.5f || fabsf(s.casc0 - g_diagLast.casc0) > 0.1f ||
                        fabsf(s.fov - g_diagLast.fov) > 0.2f;
                    // main camera only: the 10-22 session also caught other views' sun draws (FOV 100 / 172.9, cascade
                    // scales 0), which logged a "change" each time they alternated with the player's view
                    const int mainView = s.fov > 10.0f && s.fov < 120.0f && s.scale[0] > 0.0f && s.casc0 > 0.0f;
                    if (changed && mainView && s.fadeStart > 0.0f && s.fadeStart < 1e5f)
                    {
                        static DWORD secT = 0;
                        static int secN = 0;
                        static int quiet = 0;
                        if (now - secT > 1000u)
                        {
                            if (quiet > 0)
                            {
                                char ql[120];
                                _snprintf_s(ql, sizeof(ql), _TRUNCATE, "mgsvcs_core: shadow set-up changed %d more times in that second "
                                    "(not logged one by one)", quiet);
                                log_core(ql);
                            }
                            secT = now;
                            secN = 0;
                            quiet = 0;
                        }
                        InterlockedIncrement(&g_diagChanges);
                        if (++secN <= 10)
                        {
                            char line[300];
                            _snprintf_s(line, sizeof(line), _TRUNCATE, "mgsvcs_core: shadow set-up changed (t=%lu): sun shadows fade %.1f -> "
                                "%.1f m, nearest cascade %.1f m (cascades x %.3f %.3f %.3f), FOV %.1f deg%s; was fade %.1f -> %.1f m, "
                                "cascade %.1f m, FOV %.1f", (unsigned long)now, (double)s.fadeStart, (double)s.fadeGone,
                                (double)s.casc0, (double)s.scale[0], (double)s.scale[1], (double)s.scale[2], (double)s.fov,
                                g_photoActive ? ", photo mode" : "", (double)g_diagLast.fadeStart, (double)g_diagLast.fadeGone,
                                (double)g_diagLast.casc0, (double)g_diagLast.fov);
                            log_core(line);
                        }
                        else
                        {
                            ++quiet;
                        }
                        g_diagLast = s;
                    }
                }
            }
        }
    }
    // 2. the meter's counts (accumulating: the difference since the last read)
    if (g_diagCount != NULL && g_diagCountStage[2] != NULL)
    {
        ctx->CopyResource(g_diagCountStage[g_diagCountN % 3], g_diagCount);
        ++g_diagCountN;
        if (g_diagCountN >= 3)
        {
            ID3D11Buffer* st = g_diagCountStage[g_diagCountN % 3];
            D3D11_MAPPED_SUBRESOURCE m = {};
            if (SUCCEEDED(ctx->Map(st, 0, D3D11_MAP_READ, D3D11_MAP_FLAG_DO_NOT_WAIT, &m)) && m.pData != NULL)
            {
                UINT c[4];
                memcpy(c, m.pData, sizeof(c));
                ctx->Unmap(st, 0);
                static UINT last[4] = { 0u, 0u, 0u, 0u };
                static UINT acc[4] = { 0u, 0u, 0u, 0u };
                static DWORD accT = 0;
                for (int i = 0; i < 4; ++i)
                {
                    acc[i] += c[i] - last[i];
                    last[i] = c[i];
                }
                if (accT == 0)
                {
                    accT = now;
                }
                if (now - accT >= 1000u)
                {
                    if (acc[0] > 0u)
                    {
                        const double n = (double)acc[0];
                        g_diagPct3 = (float)(100.0 * acc[1] / n);
                        g_diagPct10 = (float)(100.0 * acc[2] / n);
                        g_diagMeanDy = (float)(acc[3] / 1024.0 / n);
                        g_diagReadingTick = now;
                        const double frames = n / ((double)((g_diagW + 1u) / 2u) * (double)((g_diagH + 1u) / 2u));
                        InterlockedExchangeAdd(&g_diagMeasured, (LONG)(frames + 0.5));
                        char line[260];
                        _snprintf_s(line, sizeof(line), _TRUNCATE, "mgsvcs_core: flicker meter (photo mode, camera still, %s): %.1f "
                            "frames compared; pixels changing > 3 %%: %.2f %%, > 10 %%: %.2f %%, mean change %.4f", g_diagJitterMode ?
                            "same jitter phase" : "no jitter, last frame", frames, (double)g_diagPct3, (double)g_diagPct10,
                            (double)g_diagMeanDy);
                        log_core(line);
                    }
                    memset(acc, 0, sizeof(acc));
                    accT = now;
                }
            }
        }
    }
}

// ---- 3. what the ray pass sees from pass to pass (2026-10-22: the bisection found the flicker in the ray-traced GI). In photo
// mode (camera still or not: the line says how many passes), once a second: the triangles each pass traced, the GI's adaptive
// probes and live light-memory cells, min .. max. With a still camera any spread is the GI's input changing by itself.
static UINT g_diagRtN = 0, g_diagRtTriMin = 0, g_diagRtTriMax = 0, g_diagRtPrMin = 0, g_diagRtPrMax = 0, g_diagRtCeMin = 0,
    g_diagRtCeMax = 0;
static DWORD g_diagRtT = 0;

// rt_kick (immediate context), once per pass, with the figures of a pass that has finished
static void diag_rt_pass(UINT tris, UINT probes, UINT cells, UINT skipped)
{
    if (!g_diagFlicker || !g_photoActive)
    {
        g_diagRtN = 0;
        return;
    }
    if (g_diagRtN == 0)
    {
        g_diagRtTriMin = g_diagRtTriMax = tris;
        g_diagRtPrMin = g_diagRtPrMax = probes;
        g_diagRtCeMin = g_diagRtCeMax = cells;
        g_diagRtT = GetTickCount();
    }
    ++g_diagRtN;
    g_diagRtTriMin = tris < g_diagRtTriMin ? tris : g_diagRtTriMin;
    g_diagRtTriMax = tris > g_diagRtTriMax ? tris : g_diagRtTriMax;
    g_diagRtPrMin = probes < g_diagRtPrMin ? probes : g_diagRtPrMin;
    g_diagRtPrMax = probes > g_diagRtPrMax ? probes : g_diagRtPrMax;
    g_diagRtCeMin = cells < g_diagRtCeMin ? cells : g_diagRtCeMin;
    g_diagRtCeMax = cells > g_diagRtCeMax ? cells : g_diagRtCeMax;
    if (GetTickCount() - g_diagRtT >= 1000u)
    {
        char line[300];
        _snprintf_s(line, sizeof(line), _TRUNCATE, "mgsvcs_core: ray pass input (photo mode, camera %s): %u passes, triangles %u .. %u, "
            "GI adaptive probes %u .. %u, light memory cells %u .. %u, skipped passes so far %u", g_diagStill >= 17 ? "still" :
            "moving", g_diagRtN, g_diagRtTriMin, g_diagRtTriMax, g_diagRtPrMin, g_diagRtPrMax, g_diagRtCeMin, g_diagRtCeMax, skipped);
        log_core(line);
        g_diagRtN = 0;
    }
}
