// ADR-0063 H1 (2026-10-25): HUMAN eye adaptation. Off by default: Light > Eye Adaptation: HUMAN ([ui] eye_adaptation = 3);
// GAME / NATURAL / OFF run exactly as before.
// Our own light meter instead of Fox's, and an eye that only partly makes up a change of light:
//   meter       eye_meter_cs.hlsl right after the lighting combine draw (gi_draw, tone_params_draw): the scene light the eye sees
//               (the combine target's alpha, Fox's own meter input, divided by Fox's exposure of this frame), centre-weighted
//               (0.2 + Gaussian, sigma 0.3 of the width), sky left out, into a log2 histogram; read back on the immediate
//               context (eye_readback: staging ring, never waits); the darkest 5 % and the brightest 10 % (by weight) left out,
//               the rest log-averaged (H0's meter, tools/eye_h0.py)
//   adaptation  the eye's level A (log2) follows the meter: to brighter with human_up_seconds (0.5 s), to darker in two steps
//               (human_dark_fast_seconds 4 s while more than human_dark_split_ev 1 stop away, then human_dark_slow_seconds
//               40 s); held in photo mode while the light stays within human_photo_snap_ev (2026-10-30: a time or weather
//               change there re-adapts at once); starts adapted (first meter, or after a pause / load of more than 3 s)
//   exposure    E = 8e-5 x 2^(Exposure slider - c (A - A_ref)), c = human_c (0.7: a room 5 stops darker than day stays
//               1.5 stops darker once adapted), A_ref = human_reference (cd/m^2 metered on a clear day, shown as the game shows
//               a clear day); the combine factor g_expK = E / Fox's exposure (photo mode Exposure on top, in exposure_update)
// Log: one line a second while HUMAN runs ([exposure] human_log = 1): the meter and the adapted level in cd/m^2 (1.29 cd/m^2
// per Fox unit, H0), the step it is in, the exposure in stops against a clear day, ours and the game's.
// Included by mgsvcs_core.cpp after mgsvcs_photo.h; g_expHuman and the forward declarations sit with the [exposure] globals.
#pragma once

static float g_eyeC = 0.7f;              // [exposure] human_c: share of a change of light the eye makes up (1 = all, like the game)
static float g_eyeUpS = 0.5f;            // human_up_seconds: time constant toward brighter light
static float g_eyeDarkFastS = 4.0f;      // human_dark_fast_seconds: toward darker light while more than the split away
static float g_eyeDarkSlowS = 40.0f;     // human_dark_slow_seconds: the last stretch toward darker light
static float g_eyeDarkSplitEv = 1.0f;    // human_dark_split_ev (stops)
static float g_eyePhotoSnapEv = 2.5f;    // human_photo_snap_ev: photo mode re-adapts at once past this many stops for 0.5 s
static float g_eyeRefCd = 3000.0f;       // human_reference (cd/m^2): this meter reading is shown like a clear day (EV 0)
static int g_eyeLog = 1;                 // human_log

static const float kEyeCdPerFox = 1.29f; // cd/m^2 per Fox light unit (ADR-0063 H0, three high-sun snapshots)
static const UINT kEyeBins = 128;
static const float kEyeBinMin = -14.0f;  // log2 of the first bin's lower edge (Fox units)
static const float kEyeBinsPerEv = 4.0f;
static const UINT kEyeGridW = 128;
static const UINT kEyeGridH = 72;
static const int kEyeStages = 3;

struct EyeCb
{
    float e0[4];   // 1 / Fox's exposure, grid width, grid height, first bin edge
    float e1[4];   // bins per stop, Gaussian sigma (share of the width), weight floor, unused
};

static int g_eyeTried = 0;
static int g_eyeFailed = 0;
static const char* g_eyeWhyNot = "";
static ID3D11ComputeShader* g_eyeCs = NULL;
static ID3D11Buffer* g_eyeCb = NULL;
static ID3D11Buffer* g_eyeHist = NULL;               // kEyeBins + 4 uints (raw)
static ID3D11UnorderedAccessView* g_eyeHistUav = NULL;
static ID3D11Buffer* g_eyeStage[kEyeStages] = {};
static int g_eyeStageBusy[kEyeStages] = {};
static LONG g_eyeStageSeq[kEyeStages] = {};
static volatile LONG g_eyeReady = 0;                 // the buffers exist (the read-back may use them)
static volatile LONG g_eyeDispatchSeq = 0;           // meter passes recorded
static LONG g_eyeCopiedSeq = 0;
static ID3D11Resource* g_eyeOutRes = NULL;           // the combine target last seen, and our view of it
static ID3D11ShaderResourceView* g_eyeOutSrv = NULL;

static volatile LONG g_eyeMeterSeq = 0;              // meter readings so far
static volatile float g_eyeMeterL2 = 0.0f;           // log2 of the metered light (Fox units)
static volatile UINT g_eyeKept = 0;                  // grid cells with a surface in the last reading
static volatile UINT g_eyeSky = 0;                   // sky cells
static volatile DWORD g_eyeMeterTick = 0;

static double g_eyeAdaptL2 = 0.0;                    // the eye's level (log2, Fox units)
static int g_eyeAdaptOk = 0;
static LARGE_INTEGER g_eyeLast = {};
static const char* g_eyePhase = "waiting for the meter";
static DWORD g_eyePhotoFarTick = 0;     // photo mode: since when the meter is more than human_photo_snap_ev from the eye (0 = not)
static DWORD g_eyeLogTick = 0;
static float g_eyeLastEv = 0.0f;                     // menu / log: exposure in stops against a clear day

static int eye_parse_key(const char* section, const char* line, const char* eq)
{
    if (_stricmp(section, "exposure") != 0 || strstr(line, "human_") == NULL)
    {
        return 0;
    }
    const float v = (float)atof(eq + 1);
    if (strstr(line, "human_c"))
    {
        g_eyeC = v < 0.0f ? 0.0f : (v > 1.0f ? 1.0f : v);
    }
    else if (strstr(line, "human_up_seconds"))
    {
        g_eyeUpS = v < 0.05f ? 0.05f : v;
    }
    else if (strstr(line, "human_dark_fast_seconds"))
    {
        g_eyeDarkFastS = v < 0.05f ? 0.05f : v;
    }
    else if (strstr(line, "human_dark_slow_seconds"))
    {
        g_eyeDarkSlowS = v < 0.05f ? 0.05f : v;
    }
    else if (strstr(line, "human_dark_split_ev"))
    {
        g_eyeDarkSplitEv = v < 0.0f ? 0.0f : v;
    }
    else if (strstr(line, "human_photo_snap_ev"))
    {
        g_eyePhotoSnapEv = v < 0.5f ? 0.5f : v;
    }
    else if (strstr(line, "human_reference"))
    {
        g_eyeRefCd = v > 0.001f ? v : 3000.0f;
    }
    else if (strstr(line, "human_log"))
    {
        g_eyeLog = atoi(eq + 1) != 0 ? 1 : 0;
    }
    return 1;
}

static int eye_ensure(ID3D11Device* dev)
{
    if (g_eyeFailed || dev == NULL)
    {
        return 0;
    }
    if (g_eyeTried)
    {
        return g_eyeReady != 0;
    }
    g_eyeTried = 1;
    g_eyeCs = gi_compile_cs(dev, "eye_meter_cs.hlsl", NULL);
    D3D11_BUFFER_DESC cd = {};
    cd.ByteWidth = sizeof(EyeCb);
    cd.Usage = D3D11_USAGE_DEFAULT;
    cd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    D3D11_BUFFER_DESC hd = {};
    hd.ByteWidth = (kEyeBins + 4) * 4;
    hd.Usage = D3D11_USAGE_DEFAULT;
    hd.BindFlags = D3D11_BIND_UNORDERED_ACCESS;
    hd.MiscFlags = D3D11_RESOURCE_MISC_BUFFER_ALLOW_RAW_VIEWS;
    D3D11_UNORDERED_ACCESS_VIEW_DESC ud = {};
    ud.Format = DXGI_FORMAT_R32_TYPELESS;
    ud.ViewDimension = D3D11_UAV_DIMENSION_BUFFER;
    ud.Buffer.NumElements = kEyeBins + 4;
    ud.Buffer.Flags = D3D11_BUFFER_UAV_FLAG_RAW;
    D3D11_BUFFER_DESC sd = hd;
    sd.Usage = D3D11_USAGE_STAGING;
    sd.BindFlags = 0;
    sd.MiscFlags = 0;
    sd.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    int ok = g_eyeCs != NULL && SUCCEEDED(dev->CreateBuffer(&cd, NULL, &g_eyeCb)) &&
        SUCCEEDED(dev->CreateBuffer(&hd, NULL, &g_eyeHist)) && SUCCEEDED(dev->CreateUnorderedAccessView(g_eyeHist, &ud, &g_eyeHistUav));
    for (int i = 0; ok && i < kEyeStages; ++i)
    {
        ok = SUCCEEDED(dev->CreateBuffer(&sd, NULL, &g_eyeStage[i]));
    }
    if (!ok)
    {
        g_eyeFailed = 1;
        g_eyeWhyNot = "failed to build (see the log)";
        log_core("mgsvcs_core: eye HUMAN off (the meter shader or its buffers did not build; see above): the game's adaptation is used");
        return 0;
    }
    InterlockedExchange(&g_eyeReady, 1);
    log_core("mgsvcs_core: eye HUMAN: meter compiled (eye_meter_cs.hlsl, 128 x 72 cells after the lighting combine)");
    return 1;
}

// Our view of the combine target (cached per texture; only its alpha is read, which no sRGB view changes).
static ID3D11ShaderResourceView* eye_out_srv(ID3D11Device* dev, ID3D11RenderTargetView* rtv)
{
    ID3D11Resource* res = NULL;
    rtv->GetResource(&res);
    if (res == NULL)
    {
        return NULL;
    }
    if (res == g_eyeOutRes && g_eyeOutSrv != NULL)
    {
        res->Release();
        return g_eyeOutSrv;
    }
    gi_release((IUnknown**)&g_eyeOutSrv);
    gi_release((IUnknown**)&g_eyeOutRes);
    g_eyeOutRes = res;   // keeps the reference
    ID3D11Texture2D* tex = NULL;
    D3D11_TEXTURE2D_DESC td = {};
    if (SUCCEEDED(res->QueryInterface(__uuidof(ID3D11Texture2D), (void**)&tex)) && tex != NULL)
    {
        tex->GetDesc(&td);
        tex->Release();
    }
    if (td.Width == 0 || !(td.BindFlags & D3D11_BIND_SHADER_RESOURCE) || td.SampleDesc.Count != 1)
    {
        g_eyeWhyNot = "the lighting picture cannot be read here";
        return NULL;
    }
    D3D11_RENDER_TARGET_VIEW_DESC rd = {};
    rtv->GetDesc(&rd);
    D3D11_SHADER_RESOURCE_VIEW_DESC vd = {};
    // a typeless texture takes the target's own typed format; a typed one only its own
    vd.Format = (td.Format == DXGI_FORMAT_B8G8R8A8_TYPELESS || td.Format == DXGI_FORMAT_R8G8B8A8_TYPELESS ||
        td.Format == DXGI_FORMAT_R10G10B10A2_TYPELESS || td.Format == DXGI_FORMAT_R16G16B16A16_TYPELESS) ? rd.Format : td.Format;
    vd.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
    vd.Texture2D.MipLevels = 1;
    vd.Texture2D.MostDetailedMip = rd.ViewDimension == D3D11_RTV_DIMENSION_TEXTURE2D ? rd.Texture2D.MipSlice : 0;
    if (FAILED(dev->CreateShaderResourceView(res, &vd, &g_eyeOutSrv)))
    {
        g_eyeOutSrv = NULL;
        g_eyeWhyNot = "the lighting picture cannot be read here";
        char line[200];
        _snprintf_s(line, sizeof(line), _TRUNCATE, "mgsvcs_core: eye HUMAN: no view of the combine target (format %d, view %d)",
            (int)td.Format, (int)rd.Format);
        log_core(line);
        return NULL;
    }
    return g_eyeOutSrv;
}

// Right after the lighting combine draw (its target still bound): one meter pass into the histogram.
static void eye_meter_run(ID3D11DeviceContext* ctx, ID3D11ShaderResourceView* depth)
{
    if (!g_expHuman || g_eyeFailed || ctx == NULL || depth == NULL || !(g_expFox > 0.0f))
    {
        return;
    }
    ID3D11Device* dev = NULL;
    ctx->GetDevice(&dev);
    ID3D11RenderTargetView* rtv[D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT] = {};
    ID3D11DepthStencilView* dsv = NULL;
    ID3D11ShaderResourceView* outSrv = NULL;
    if (eye_ensure(dev))
    {
        ctx->OMGetRenderTargets(D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT, rtv, &dsv);
        outSrv = rtv[0] != NULL ? eye_out_srv(dev, rtv[0]) : NULL;
    }
    if (outSrv != NULL)
    {
        g_eyeWhyNot = "";
        EyeCb cb = {};
        cb.e0[0] = 1.0f / g_expFox;
        cb.e0[1] = (float)kEyeGridW;
        cb.e0[2] = (float)kEyeGridH;
        cb.e0[3] = kEyeBinMin;
        cb.e1[0] = kEyeBinsPerEv;
        cb.e1[1] = 0.3f;
        cb.e1[2] = 0.2f;
        ctx->UpdateSubresource(g_eyeCb, 0, NULL, &cb, 0, 0);
        const UINT z4[4] = { 0, 0, 0, 0 };
        ctx->ClearUnorderedAccessViewUint(g_eyeHistUav, z4);
        ID3D11ComputeShader* oldCs = NULL;
        ID3D11ClassInstance* oldInst[16];
        UINT oldInstCount = 16;
        ID3D11Buffer* oldCb = NULL;
        ID3D11ShaderResourceView* oldSrv[2] = { NULL, NULL };
        ID3D11UnorderedAccessView* oldUav = NULL;
        ID3D11ShaderResourceView* nullSrv[2] = { NULL, NULL };
        ID3D11UnorderedAccessView* nullUav = NULL;
        ctx->CSGetShader(&oldCs, oldInst, &oldInstCount);
        ctx->CSGetConstantBuffers(12, 1, &oldCb);
        ctx->CSGetShaderResources(0, 2, oldSrv);
        ctx->CSGetUnorderedAccessViews(0, 1, &oldUav);
        // the target is read, so it leaves the output stage for the pass (put back below)
        ctx->OMSetRenderTargets(0, NULL, NULL);
        ID3D11ShaderResourceView* s[2] = { outSrv, depth };
        ctx->CSSetShaderResources(0, 2, s);
        ctx->CSSetUnorderedAccessViews(0, 1, &g_eyeHistUav, NULL);
        ctx->CSSetConstantBuffers(12, 1, &g_eyeCb);
        ctx->CSSetShader(g_eyeCs, NULL, 0);
        ctx->Dispatch((kEyeGridW + 15) / 16, (kEyeGridH + 7) / 8, 1);
        ctx->CSSetUnorderedAccessViews(0, 1, &nullUav, NULL);
        ctx->CSSetShaderResources(0, 2, nullSrv);
        ctx->CSSetShader(oldCs, oldInst, oldInstCount);
        ctx->CSSetConstantBuffers(12, 1, &oldCb);
        ctx->CSSetShaderResources(0, 2, oldSrv);
        ctx->CSSetUnorderedAccessViews(0, 1, &oldUav, NULL);
        ctx->OMSetRenderTargets(D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT, rtv, dsv);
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
        gi_release((IUnknown**)&oldCb);
        gi_release((IUnknown**)&oldSrv[0]);
        gi_release((IUnknown**)&oldSrv[1]);
        gi_release((IUnknown**)&oldUav);
        InterlockedIncrement(&g_eyeDispatchSeq);
    }
    for (int i = 0; i < D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT; ++i)
    {
        gi_release((IUnknown**)&rtv[i]);
    }
    gi_release((IUnknown**)&dsv);
    gi_release((IUnknown**)&dev);
}

// One histogram -> the meter: the darkest 5 % and brightest 10 % of the weight left out, the rest log-averaged.
static void eye_read_hist(const UINT* u)
{
    double total = 0.0;
    for (UINT b = 0; b < kEyeBins; ++b)
    {
        total += (double)u[b];
    }
    g_eyeKept = u[kEyeBins];
    g_eyeSky = u[kEyeBins + 1];
    if (u[kEyeBins] < 64 || total <= 0.0)
    {
        return;   // almost all sky (or nothing drawn yet): the last reading stands
    }
    const double lo = 0.05 * total;
    const double hi = 0.90 * total;
    double cum = 0.0;
    double sumL = 0.0;
    double sumW = 0.0;
    for (UINT b = 0; b < kEyeBins; ++b)
    {
        const double a = cum;
        cum += (double)u[b];
        const double ov = (cum < hi ? cum : hi) - (a > lo ? a : lo);
        if (ov > 0.0)
        {
            sumL += ov * ((double)kEyeBinMin + ((double)b + 0.5) / (double)kEyeBinsPerEv);
            sumW += ov;
        }
    }
    if (sumW > 0.0)
    {
        g_eyeMeterL2 = (float)(sumL / sumW);
        g_eyeMeterTick = GetTickCount();
        InterlockedIncrement(&g_eyeMeterSeq);
    }
}

// Immediate context, after each command list: collect finished read-backs (oldest first, never waiting), then copy the newest
// histogram into a free staging buffer.
static void eye_readback(ID3D11DeviceContext* ctx)
{
    if (!g_expHuman || g_eyeReady == 0 || ctx == NULL || ctx->GetType() != D3D11_DEVICE_CONTEXT_IMMEDIATE)
    {
        return;
    }
    for (int tries = 0; tries < kEyeStages; ++tries)
    {
        int oldest = -1;
        for (int i = 0; i < kEyeStages; ++i)
        {
            if (g_eyeStageBusy[i] && (oldest < 0 || g_eyeStageSeq[i] < g_eyeStageSeq[oldest]))
            {
                oldest = i;
            }
        }
        if (oldest < 0)
        {
            break;
        }
        D3D11_MAPPED_SUBRESOURCE m = {};
        if (FAILED(ctx->Map(g_eyeStage[oldest], 0, D3D11_MAP_READ, D3D11_MAP_FLAG_DO_NOT_WAIT, &m)) || m.pData == NULL)
        {
            break;
        }
        eye_read_hist((const UINT*)m.pData);
        ctx->Unmap(g_eyeStage[oldest], 0);
        g_eyeStageBusy[oldest] = 0;
    }
    const LONG seq = g_eyeDispatchSeq;
    if (seq == g_eyeCopiedSeq)
    {
        return;
    }
    for (int i = 0; i < kEyeStages; ++i)
    {
        if (!g_eyeStageBusy[i])
        {
            ctx->CopyResource(g_eyeStage[i], g_eyeHist);
            g_eyeStageBusy[i] = 1;
            g_eyeStageSeq[i] = seq;
            g_eyeCopiedSeq = seq;
            break;
        }
    }
}

// exposure_update, HUMAN: the eye's level follows the meter; returns the combine factor (0 = no meter yet: the game's own).
static float eye_human_factor(float fox)
{
    LARGE_INTEGER now;
    LARGE_INTEGER freq;
    QueryPerformanceCounter(&now);
    QueryPerformanceFrequency(&freq);
    const double dt = g_eyeLast.QuadPart != 0 ? (double)(now.QuadPart - g_eyeLast.QuadPart) / (double)freq.QuadPart : 1e9;
    g_eyeLast = now;
    const DWORD tick = GetTickCount();
    const int fresh = g_eyeMeterSeq != 0 && tick - g_eyeMeterTick < 2000;
    const double target = (double)g_eyeMeterL2;
    if (fresh && (!g_eyeAdaptOk || dt > 3.0))
    {
        g_eyeAdaptL2 = target;   // first reading, or back from a pause / load: start adapted
        g_eyeAdaptOk = 1;
        g_eyePhase = "start (adapted)";
    }
    else if (fresh && g_photoActive)
    {
        // 2026-10-30 (human: "Eye adaption is not working properly"): the hold kept a night eye over a day scene set from photo
        // mode's time of day (eye 1.1 cd/m2, meter 750: factor 222, the picture white). Held while the light stays near the eye
        // (framing the shot), re-adapted at once when it stays far from it for 0.5 s (the time or the weather changed).
        const double gap = target - g_eyeAdaptL2;
        if (gap > (double)g_eyePhotoSnapEv || -gap > (double)g_eyePhotoSnapEv)
        {
            if (g_eyePhotoFarTick == 0) g_eyePhotoFarTick = tick != 0 ? tick : 1;
        }
        else
        {
            g_eyePhotoFarTick = 0;
        }
        if (g_eyePhotoFarTick != 0 && tick - g_eyePhotoFarTick >= 500)
        {
            g_eyeAdaptL2 = target;
            g_eyePhotoFarTick = 0;
            g_eyePhase = "re-adapted (photo mode: the light changed)";
        }
        else
        {
            g_eyePhase = "held (photo mode)";
        }
    }
    else if (fresh)
    {
        const double gap = target - g_eyeAdaptL2;
        double tau = g_eyeUpS;
        g_eyePhase = "to brighter";
        if (gap < 0.0)
        {
            const int distant = -gap > (double)g_eyeDarkSplitEv;
            tau = distant ? g_eyeDarkFastS : g_eyeDarkSlowS;
            g_eyePhase = distant ? "to darker, fast step" : "to darker, slow step";
        }
        else if (gap < 0.01)
        {
            g_eyePhase = "adapted";
        }
        g_eyeAdaptL2 += gap * (1.0 - exp(-dt / tau));
    }
    else if (g_eyeAdaptOk)
    {
        g_eyePhase = "held (no new meter reading)";
    }
    else
    {
        g_eyePhase = "waiting for the meter";
        return 0.0f;
    }
    const double refL2 = log2((double)g_eyeRefCd / (double)kEyeCdPerFox);
    double ev = (double)g_expFixedEv - (double)g_eyeC * (g_eyeAdaptL2 - refL2);
    {
        // ADR-0063 am. 3: at night at least night_darkness stops below a clear day; the eye already leaves (1 - c) of the drop
        // below the day's reference, so only the rest is added
        const double own = (1.0 - (double)g_eyeC) * (refL2 - g_eyeAdaptL2 > 0.0 ? refL2 - g_eyeAdaptL2 : 0.0);
        const double more = exposure_night_stops(fox) - own;
        ev -= more > 0.0 ? more : 0.0;
    }
    double k = (double)kExpFixedRef * exp2(ev) / (double)fox;
    k = k < 1.0 / 1024.0 ? 1.0 / 1024.0 : (k > 1024.0 ? 1024.0 : k);
    g_eyeLastEv = (float)ev;
    if (g_eyeLog && tick - g_eyeLogTick >= 1000)
    {
        g_eyeLogTick = tick;
        const UINT cells = g_eyeKept + g_eyeSky;
        char line[360];
        _snprintf_s(line, sizeof(line), _TRUNCATE,
            "mgsvcs_core: eye HUMAN: meter %.4g cd/m2 (%u cells, sky %.0f %%%s), eye at %.4g cd/m2, %s | exposure %+.2f EV vs a "
            "clear day (%.3g; game %.3g, %+.2f EV) -> factor %.3f | c %.2f, ref %.0f cd/m2",
            exp2(target) * kEyeCdPerFox, g_eyeKept, cells != 0 ? 100.0 * (double)g_eyeSky / (double)cells : 0.0,
            fresh ? "" : ", old", exp2(g_eyeAdaptL2) * kEyeCdPerFox, g_eyePhase, ev, (double)kExpFixedRef * exp2(ev), (double)fox,
            log2((double)fox / (double)kExpFixedRef), k, (double)g_eyeC, (double)g_eyeRefCd);
        log_core(line);
    }
    return (float)k;
}

// ---- ADR-0070 amendment 5 (2026-10-28, human: "All our efects (eye adaption, filters, ...)"): with the lighting add-on
// The add-on draws the game's own lighting combine (with its light and fog in the inputs), so our combine copy, where the eye
// factor went (b94d5406 g_toneP1.z), does not run. The exposure and HUMAN's meter stay at the combine draw
// (eye_companion_combine); the factor goes into our grade copy instead: eye_curve_cs.hlsl keeps the combine's tone curve and
// the factor in a one-element buffer, and the grade copy (MGSVCS_EYE) undoes the curve on the image, scales, applies it again.
// The add-on's HDR draws its own grade: no eye factor with HDR on (the game's adaptation then).
static ID3D11ComputeShader* g_eyeCurveCs = NULL;
static ID3D11Buffer* g_eyeCurveCb = NULL;               // b12: x = the factor
static ID3D11Buffer* g_eyeCurveBuf = NULL;              // [0] = a, T, b, factor
static ID3D11UnorderedAccessView* g_eyeCurveUav = NULL;
static ID3D11ShaderResourceView* g_eyeCurveSrv = NULL;  // t24 of the grade copy
static int g_eyeCurveTried = 0;
static volatile LONG g_eyeCurveReady = 0;
static volatile DWORD g_eyeCurveTick = 0;               // the last combine that wrote a factor other than 1
static ID3D11PixelShader* g_eyeGradePs = NULL;          // the grade copy with the eye step only (vanilla contrast / saturation)
static int g_eyeGradeTried = 0;
static int g_eyeGradeLogged = 0;

static int eye_curve_ensure(ID3D11Device* dev)
{
    if (g_eyeCurveTried || dev == NULL)
    {
        return g_eyeCurveReady != 0;
    }
    g_eyeCurveTried = 1;
    g_eyeCurveCs = gi_compile_cs(dev, "eye_curve_cs.hlsl", NULL);
    D3D11_BUFFER_DESC cd = {};
    cd.ByteWidth = 16;
    cd.Usage = D3D11_USAGE_DEFAULT;
    cd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    D3D11_BUFFER_DESC bd = {};
    bd.ByteWidth = 16;
    bd.Usage = D3D11_USAGE_DEFAULT;
    bd.BindFlags = D3D11_BIND_UNORDERED_ACCESS | D3D11_BIND_SHADER_RESOURCE;
    bd.MiscFlags = D3D11_RESOURCE_MISC_BUFFER_STRUCTURED;
    bd.StructureByteStride = 16;
    const float zero[4] = { 0.0f, 0.0f, 0.0f, 0.0f };
    D3D11_SUBRESOURCE_DATA init = { zero, 0, 0 };
    const int ok = g_eyeCurveCs != NULL && SUCCEEDED(dev->CreateBuffer(&cd, NULL, &g_eyeCurveCb)) &&
        SUCCEEDED(dev->CreateBuffer(&bd, &init, &g_eyeCurveBuf)) &&
        SUCCEEDED(dev->CreateUnorderedAccessView(g_eyeCurveBuf, NULL, &g_eyeCurveUav)) &&
        SUCCEEDED(dev->CreateShaderResourceView(g_eyeCurveBuf, NULL, &g_eyeCurveSrv));
    if (!ok)
    {
        log_core("mgsvcs_core: eye adaptation with the lighting add-on: the curve pass did not build (see above); the game's adaptation is used");
        return 0;
    }
    InterlockedExchange(&g_eyeCurveReady, 1);
    log_core("mgsvcs_core: eye adaptation with the lighting add-on: applied in the grade (ADR-0070 am. 5)");
    return 1;
}

// At the combine draw, before it: the combine's cPSMaterial c0 (its TppTonemap) and this frame's factor into the buffer.
static void eye_curve_capture(ID3D11DeviceContext* ctx, float k)
{
    ID3D11Device* dev = NULL;
    ctx->GetDevice(&dev);
    const int ready = eye_curve_ensure(dev);
    gi_release((IUnknown**)&dev);
    ID3D11Buffer* mat = NULL;
    if (ready)
    {
        ctx->PSGetConstantBuffers(4, 1, &mat);
    }
    if (mat == NULL)
    {
        return;
    }
    const float p[4] = { k > 0.0f ? k : 0.0f, 0.0f, 0.0f, 0.0f };
    ctx->UpdateSubresource(g_eyeCurveCb, 0, NULL, p, 0, 0);
    ID3D11ComputeShader* oldCs = NULL;
    ID3D11ClassInstance* oldInst[16];
    UINT oldInstCount = 16;
    ID3D11Buffer* oldCb[2] = { NULL, NULL };
    ID3D11UnorderedAccessView* oldUav = NULL;
    ctx->CSGetShader(&oldCs, oldInst, &oldInstCount);
    ctx->CSGetConstantBuffers(4, 1, &oldCb[0]);
    ctx->CSGetConstantBuffers(12, 1, &oldCb[1]);
    ctx->CSGetUnorderedAccessViews(0, 1, &oldUav);
    ctx->CSSetConstantBuffers(4, 1, &mat);
    ctx->CSSetConstantBuffers(12, 1, &g_eyeCurveCb);
    ctx->CSSetUnorderedAccessViews(0, 1, &g_eyeCurveUav, NULL);
    ctx->CSSetShader(g_eyeCurveCs, NULL, 0);
    ctx->Dispatch(1, 1, 1);
    ctx->CSSetShader(oldCs, oldInst, oldInstCount);
    ctx->CSSetConstantBuffers(4, 1, &oldCb[0]);
    ctx->CSSetConstantBuffers(12, 1, &oldCb[1]);
    ctx->CSSetUnorderedAccessViews(0, 1, &oldUav, NULL);
    gi_release((IUnknown**)&oldCs);
    for (UINT i = 0; i < oldInstCount && i < 16; ++i)
    {
        gi_release((IUnknown**)&oldInst[i]);
    }
    gi_release((IUnknown**)&oldCb[0]);
    gi_release((IUnknown**)&oldCb[1]);
    gi_release((IUnknown**)&oldUav);
    gi_release((IUnknown**)&mat);
    if (k > 0.0f && fabsf(k - 1.0f) > 1e-4f)
    {
        g_eyeCurveTick = GetTickCount();
    }
}

// The factor is in use: a combine wrote one other than 1 within the last half second.
static int eye_grade_on(void)
{
    return g_companion && g_eyeCurveReady != 0 && GetTickCount() - g_eyeCurveTick < 500;
}

// HookPSSetShader, at Fox's grade while the factor is in use and no other copy of ours takes it: the eye step only.
static ID3D11PixelShader* eye_grade_ps(ID3D11DeviceContext* ctx)
{
    if (!eye_grade_on())
    {
        return NULL;
    }
    if (g_eyeGradeTried)
    {
        return g_eyeGradePs;
    }
    g_eyeGradeTried = 1;
    ID3D11Device* dev = NULL;
    ctx->GetDevice(&dev);
    char* src = read_whole_file("mgsvcs_shaders\\47d41359f6b415ce-ps_replace.hlsl");
    if (dev != NULL && src != NULL && g_origCreatePs != NULL)
    {
        char slot[4][16];
        sprintf_s(slot[0], sizeof(slot[0]), "%u", (unsigned)g_bloomImageSlot);
        sprintf_s(slot[1], sizeof(slot[1]), "%u", (unsigned)g_bloomTexSlot);
        sprintf_s(slot[2], sizeof(slot[2]), "%u", (unsigned)g_gradeLutSlot);
        sprintf_s(slot[3], sizeof(slot[3]), "%u", (unsigned)g_gradeSamplerSlot);
        D3D_SHADER_MACRO macros[] = {
            { "MGSVCS_IMAGE_SLOT", slot[0] }, { "MGSVCS_BLOOM_SLOT", slot[1] }, { "MGSVCS_LUT_SLOT", slot[2] },
            { "MGSVCS_SAMPLER_SLOT", slot[3] }, { "MGSVCS_GRADE_CONTRAST", "1.0" }, { "MGSVCS_GRADE_SATURATION", "1.0" },
            { "MGSVCS_GRADE_DITHER", "1" }, { "MGSVCS_EYE", "1" }, { NULL, NULL } };
        ID3DBlob* blob = NULL;
        ID3DBlob* err = NULL;
        if (SUCCEEDED(sc_D3DCompile(src, strlen(src), "47d41359f6b415ce-ps_replace.hlsl (eye)", macros, NULL, "main", "ps_5_0",
                D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &blob, &err)))
        {
            g_inCreateMagenta = 1;
            if (FAILED(g_origCreatePs(dev, blob->GetBufferPointer(), blob->GetBufferSize(), NULL, &g_eyeGradePs)))
            {
                g_eyeGradePs = NULL;
            }
            g_inCreateMagenta = 0;
        }
        else if (err != NULL)
        {
            log_core((const char*)err->GetBufferPointer());
        }
        gi_release((IUnknown**)&blob);
        gi_release((IUnknown**)&err);
    }
    free(src);
    gi_release((IUnknown**)&dev);
    log_core(g_eyeGradePs != NULL ? "mgsvcs_core: eye adaptation: grade copy with the eye step compiled" :
        "mgsvcs_core: eye adaptation: the grade copy with the eye step did not build; the game's grade (no eye factor)");
    return g_eyeGradePs;
}

// HookPSSetShader, after a copy of ours took Fox's grade: the curve and factor at t24 (MGSVCS_EYE). Left bound: no pass of
// Fox's after the grade reads t24, and binding the buffer for the next frame's capture unbinds it.
static void eye_grade_bind(ID3D11DeviceContext* ctx)
{
    if (!eye_grade_on() || g_eyeCurveSrv == NULL)
    {
        return;
    }
    ctx->PSSetShaderResources(24, 1, &g_eyeCurveSrv);
    if (!g_eyeGradeLogged)
    {
        g_eyeGradeLogged = 1;
        log_core("mgsvcs_core: eye adaptation: factor applied in the grade (first)");
    }
}

// Fox's lighting combine, in each of its forms (the add-on's sessions use the volumetric-fog family, mgsvcs_water.h)
static int companion_combine_ps(ID3D11PixelShader* ps)
{
    if (ps == NULL)
    {
        return 0;
    }
    if (water_is_volfog(ps, 0, 4))   // every object of each kind (am. 3: the game makes them twice under HDR)
    {
        return 1;
    }
    return fox_combine_ps(ps);
}

// ADR-0070 am. 7 ([clouds] weather_exposure): the game meters the land, so when our clouds shade it the game's exposure rises
// and lifts the sky and the clouds with it (the sky brighter in cloudy weather than in clear). By day, while our clouds cover the
// sky, this holds the picture at the clear weather's exposure: the rise since clear weather (the game's exposure, log2, a slow
// average taken while the weather is clear) is taken back, at most as far as the clouds can dim the land (the sun's share of
// the light blocked by the cover), weighted by the cover and the day. Indoors in bad weather that limit is all a room loses.
// Returns the factor (1 = none).
static double g_eyeClearL2 = 0.0;   // log2 of the game's exposure in clear weather (slow average)
static int g_eyeClearOk = 0;
static LARGE_INTEGER g_eyeClearLast = {};
static float g_eyeHoldShown = 1.0f;   // the last factor (log)

static float eye_weather_hold(float fox)
{
    LARGE_INTEGER now, freq;
    QueryPerformanceCounter(&now);
    QueryPerformanceFrequency(&freq);
    const double dt = g_eyeClearLast.QuadPart != 0 ? (double)(now.QuadPart - g_eyeClearLast.QuadPart) / (double)freq.QuadPart : 1e9;
    g_eyeClearLast = now;
    if (!g_cloudsWeatherExposure || !(fox > 0.0f) || !g_cloudsOn || GetTickCount() - g_cloudsDrawTick > 1000 || !g_atmo.known)
    {
        g_eyeHoldShown = 1.0f;
        return 1.0f;
    }
    const double le = log2((double)fox);
    const float day = g_atmo.day < 0.0f ? 0.0f : (g_atmo.day > 1.0f ? 1.0f : g_atmo.day);
    const int clear = g_atmo.weather[0] == 0 && g_atmo.weather[2] == 0;
    if (clear && day > 0.5f)
    {
        // start at the first clear reading, after a pause / load of more than 3 s too; then a 5 s average
        g_eyeClearL2 = g_eyeClearOk && dt < 3.0 ? g_eyeClearL2 + (le - g_eyeClearL2) * (1.0 - exp(-dt / 5.0)) : le;
        g_eyeClearOk = 1;
    }
    if (!g_eyeClearOk)
    {
        g_eyeHoldShown = 1.0f;
        return 1.0f;
    }
    const float cover = g_cloudCoverShown < 0.0f ? 0.0f : (g_cloudCoverShown > 1.0f ? 1.0f : g_cloudCoverShown);
    // the most the clouds can dim the land: the sun's share of the light (~80 % on a clear day) blocked by the cover
    const double limit = -log2(1.0 - 0.8 * (double)cover * 0.95);
    double rise = le - g_eyeClearL2;
    rise = rise < 0.0 ? 0.0 : (rise > limit ? limit : rise);
    const float k = (float)exp2(-rise * (double)day);
    g_eyeHoldShown = k;
    return k;
}

// ADR-0070 am. 18 (W2, [clouds] exposure_v2): the sky's level is the same in every weather; only our clouds change the light on
// the ground. The sky's gain G = the game's sky sun x its exposure (the add-on's sky parameters, NbgoWeatherLight [5]) x the eye's
// factor. In clear weather, by day, with no more than a clear sky's cloud, G is learned per half hour of the game's clock (a 2 s
// average; photo mode's time slider fills it fast). Elsewhere by day (another weather, or our clouds past a clear sky's: the
// photo-mode slider) the factor is moved so G is that half hour's clear G (between learned half hours: interpolated, at most
// 3 h away; none: no change), at most -3 / +2 EV. In place of eye_weather_hold, which took the rise of the game's exposure since
// the last clear moment (another time of day after a photo-mode jump: the hold swung 0.31 -> 1.00 in a minute, 2026-10-30).
static float g_eyeLockT[48];             // log2 of the clear sky's gain, per half hour
static unsigned char g_eyeLockOk[48];
static LARGE_INTEGER g_eyeLockLast = {};
static float g_eyeLockShown = 1.0f;     // the last factor
static float g_eyeLockSky = 0.0f;       // the game's sky sun x exposure, last read
static float g_eyeLockWeight = 0.0f;    // how far the lock applied (0 clear .. 1)
static int g_eyeLockBins = 0;           // half hours learned

static int eye_lock_lookup(float hours, double* out)
{
    const float x = hours * 2.0f;
    int lo = -1;
    int hi = -1;
    for (int d = 0; d <= 6; ++d)
    {
        const int a = ((int)floorf(x) - d + 48) % 48;
        const int b = ((int)floorf(x) + 1 + d) % 48;
        if (lo < 0 && g_eyeLockOk[a])
        {
            lo = d;
        }
        if (hi < 0 && g_eyeLockOk[b])
        {
            hi = d;
        }
    }
    const int ia = ((int)floorf(x) - (lo < 0 ? 0 : lo) + 48) % 48;
    const int ib = ((int)floorf(x) + 1 + (hi < 0 ? 0 : hi)) % 48;
    if (lo < 0 && hi < 0)
    {
        return 0;
    }
    if (lo < 0 || hi < 0)
    {
        *out = g_eyeLockT[lo < 0 ? ib : ia];
        return 1;
    }
    const float xa = floorf(x) - (float)lo;
    const float xb = floorf(x) + 1.0f + (float)hi;
    const float t = (x - xa) / (xb - xa > 1e-3f ? xb - xa : 1.0f);
    *out = g_eyeLockT[ia] + ((double)g_eyeLockT[ib] - (double)g_eyeLockT[ia]) * (double)t;
    return 1;
}

static float eye_weather_lock(float k)
{
    LARGE_INTEGER now, freq;
    QueryPerformanceCounter(&now);
    QueryPerformanceFrequency(&freq);
    const double dt = g_eyeLockLast.QuadPart != 0 ? (double)(now.QuadPart - g_eyeLockLast.QuadPart) / (double)freq.QuadPart : 1e9;
    g_eyeLockLast = now;
    float wl[8] = {};
    g_eyeLockWeight = 0.0f;
    if (!g_cloudsOn || GetTickCount() - g_cloudsDrawTick > 1000 || !g_atmo.known || clouds_weather_light(wl) < 8 || wl[7] < 0.5f ||
        !(wl[5] > 0.0f) || wl[5] >= 999.0f || !(k > 0.0f))
    {
        g_eyeLockShown = 1.0f;
        return 1.0f;
    }
    g_eyeLockSky = wl[5];
    const double g = log2((double)wl[5] * (double)k);
    const float hours = g_atmo.todHours < 0.0f ? 0.0f : (g_atmo.todHours >= 24.0f ? 0.0f : g_atmo.todHours);
    const int bin = ((int)(hours * 2.0f)) % 48;
    const float day = g_atmo.day < 0.0f ? 0.0f : (g_atmo.day > 1.0f ? 1.0f : g_atmo.day);
    const float bt = g_atmo.blend < 0.0f ? 0.0f : (g_atmo.blend > 1.0f ? 1.0f : g_atmo.blend);
    const float notClear = (g_atmo.weather[0] != 0 ? 1.0f - bt : 0.0f) + (g_atmo.weather[2] != 0 ? bt : 0.0f);
    const float cover = g_cloudCoverShown < 0.0f ? 0.0f : (g_cloudCoverShown > 1.0f ? 1.0f : g_cloudCoverShown);
    if (notClear < 0.01f && cover < 0.3f && day > 0.5f)
    {
        g_eyeLockT[bin] = g_eyeLockOk[bin] && dt < 3.0 ? (float)(g_eyeLockT[bin] + (g - g_eyeLockT[bin]) * (1.0 - exp(-dt / 2.0))) : (float)g;
        if (!g_eyeLockOk[bin])
        {
            g_eyeLockOk[bin] = 1;
            ++g_eyeLockBins;
        }
    }
    const float overcast = (cover - 0.3f) / 0.4f;
    float w = notClear > overcast ? notClear : overcast;
    w = (w < 0.0f ? 0.0f : (w > 1.0f ? 1.0f : w)) * day;
    double target = 0.0;
    if (w <= 0.0f || !eye_lock_lookup(hours, &target))
    {
        g_eyeLockShown = 1.0f;
        return 1.0f;
    }
    double corr = target - g;
    corr = corr < -3.0 ? -3.0 : (corr > 2.0 ? 2.0 : corr);
    g_eyeLockWeight = w;
    g_eyeLockShown = (float)exp2(corr * (double)w);
    return g_eyeLockShown;
}

// am. 3: HookDrawInstanced's issue: the 4-argument DrawInstanced through CsDrawFn (a = count, b = start; one instance)
static thread_local UINT t_eyeStartInstance = 0;
static void eye_issue_draw_instanced(ID3D11DeviceContext* ctx, void* fn, UINT a, UINT b, INT c)
{
    typedef void(STDMETHODCALLTYPE * Fn)(ID3D11DeviceContext*, UINT, UINT, UINT, UINT);
    reinterpret_cast<Fn>(fn)(ctx, a, 1, b, t_eyeStartInstance);
    (void)c;
}

static int eye_companion_combine(ID3D11DeviceContext* ctx, CsDrawFn issue, void* fn, UINT a, UINT b, INT c);

// am. 3: the add-on's GI skips the game's combine Draw and redraws it with DrawInstanced (indirect_light.cpp
// drawResolveForGlobal), which HookDraw never saw: no eye adaptation, no water main depth, whenever its GI ran
static volatile LONG g_eyeInstancedCombines = 0;
static int eye_companion_combine_instanced(ID3D11DeviceContext* ctx, void* orig, UINT count, UINT instances, UINT start,
    UINT startInstance)
{
    if (orig == NULL || instances != 1 || t_lastPsCtx != ctx || !companion_combine_ps(t_lastPs))
    {
        return 0;
    }
    InterlockedIncrement(&g_eyeInstancedCombines);
    water_draw(ctx, eye_issue_draw_instanced, orig, count, start, 0, 0);   // at the combine it only notes the main depth (0)
    t_eyeStartInstance = startInstance;
    return eye_companion_combine(ctx, eye_issue_draw_instanced, orig, count, start, 0);
}

// HookDraw, the lighting combine while the add-on runs (it may draw the combine itself, inside `issue`): this frame's exposure
// (exposure_update: NATURAL, OFF's fixed exposure, HUMAN's eye, photo mode Exposure), the curve and factor for the grade, photo
// mode's focus inputs; after the draw, HUMAN's meter on what it drew (the alpha is the game's meter input either way).
// ADR-0063 am. 4 (2026-10-29, the first 1.9.0 session): about two combines a frame reach here (~110 a second), and the
// factor in the log flipped between 0 and ~0.95 every 10 s, night darkness at 0 EV in the night: a second, smaller view's
// combine (its scene constants not captured) set the factor to 0 ("off") after the main view's, and the grade took the last.
// Only the main view's combine (the largest target, within 10 % of its width) drives the eye; a main-view combine whose scene
// constants can't be read keeps the last good factor for half a second.
static UINT g_eyeMainW = 0, g_eyeMainH = 0;
static DWORD g_eyeMainTick = 0;
static volatile LONG g_eyeOtherViews = 0, g_eyeReadMissed = 0;
static float g_eyeGoodK = 0.0f;
static DWORD g_eyeGoodTick = 0;

static int eye_main_view(ID3D11DeviceContext* ctx)
{
    ID3D11RenderTargetView* rtv = NULL;
    ctx->OMGetRenderTargets(1, &rtv, NULL);
    UINT w = 0, h = 0;
    if (rtv != NULL)
    {
        ID3D11Resource* res = NULL;
        rtv->GetResource(&res);
        ID3D11Texture2D* tex = NULL;
        if (res != NULL && SUCCEEDED(res->QueryInterface(__uuidof(ID3D11Texture2D), (void**)&tex)) && tex != NULL)
        {
            D3D11_TEXTURE2D_DESC td = {};
            tex->GetDesc(&td);
            w = td.Width;
            h = td.Height;
        }
        gi_release((IUnknown**)&tex);
        gi_release((IUnknown**)&res);
        gi_release((IUnknown**)&rtv);
    }
    if (w == 0)
    {
        return 1;   // unknown: as before
    }
    const DWORD now = GetTickCount();
    if (w >= g_eyeMainW || now - g_eyeMainTick > 2000)   // the largest, or the main view not seen for 2 s (a resolution change)
    {
        g_eyeMainW = w;
        g_eyeMainH = h;
    }
    if ((double)w >= 0.9 * (double)g_eyeMainW)
    {
        g_eyeMainTick = now;
        return 1;
    }
    return 0;
}

static int eye_companion_combine(ID3D11DeviceContext* ctx, CsDrawFn issue, void* fn, UINT a, UINT b, INT c)
{
    if (!g_companion || fn == NULL || t_lastPsCtx != ctx || !companion_combine_ps(t_lastPs))
    {
        return 0;
    }
    if (!eye_main_view(ctx))
    {
        InterlockedIncrement(&g_eyeOtherViews);
        issue(ctx, fn, a, b, c);   // another view's combine: drawn as it is, the eye's factor, curve and meter untouched
        return 1;
    }
    ID3D11Buffer* sc = NULL;
    ctx->PSGetConstantBuffers(2, 1, &sc);
    exposure_update(ctx, sc);
    {
        // am. 7: the weather's exposure hold on top of the eye's factor (whatever the eye mode)
        float r[120];
        const int read = sc != NULL && (load_scene_upload(ctx, sc, r) || load_scene_upload_any(sc, r)) && r[94] > 0.0f;
        if (read)
        {
            // am. 18 (W2): the lock to the clear sky's level in place of the hold; it learns clear weather's level either way
            const float lock = eye_weather_lock(g_expK > 0.0f ? g_expK : 1.0f);
            const float hold = g_cloudsExposureV2 ? lock : eye_weather_hold(r[94]);
            if (fabsf(hold - 1.0f) > 1e-4f)
            {
                g_expK = (g_expK > 0.0f ? g_expK : 1.0f) * hold;
            }
        }
        const DWORD now = GetTickCount();
        if (read && g_expK > 0.0f)
        {
            g_eyeGoodK = g_expK;
            g_eyeGoodTick = now;
        }
        else if (!read)
        {
            InterlockedIncrement(&g_eyeReadMissed);
            if (g_eyeGoodK > 0.0f && now - g_eyeGoodTick < 500)
            {
                g_expK = g_eyeGoodK;   // am. 4: the last good factor, not "off"
            }
        }
    }
    gi_release((IUnknown**)&sc);
    if (g_expK > 0.0f || g_eyeCurveReady != 0)
    {
        eye_curve_capture(ctx, g_expK);   // a factor of 0 (off) is written too, so the grade copy stops scaling at once
    }
    photo_note_combine(ctx);   // ADR-0045: depth + scene for the focus overlay
    cl_apply(ctx);             // ADR-0075: the character light into the diffuse light it reads
    issue(ctx, fn, a, b, c);
    cl_after_combine(ctx);     // ADR-0075 am. 1: its mask emptied for the next frame, in the GPU's order
    {
        // am. 6: every 10 s while an eye mode is on, what the combine saw (the 2026-10-28 session logged nothing)
        static volatile LONG draws = 0;
        static DWORD lastLog = 0;
        InterlockedIncrement(&draws);
        const DWORD now = GetTickCount();
        if ((g_expEnable || g_expFixed || g_expHuman || g_eyeHoldShown < 0.9999f) && now - lastLog >= 10000)
        {
            lastLog = now;
            char line[440];
            _snprintf_s(line, sizeof(line), _TRUNCATE, "mgsvcs_core: eye adaptation (lighting add-on): %ld combine draws (%ld redrawn by its GI; "
                "%ld of another view, main %ux%u; scene constants unread at %ld), game exposure "
                "%.4g, factor %.3f (weather hold %.3f, clear %s; night -%.2f EV, day %.2f, day exposure %.3g), curve %s, in the grade %s, "
                "time %.2f h", (long)InterlockedExchange(&draws, 0), (long)InterlockedExchange(&g_eyeInstancedCombines, 0),
                (long)InterlockedExchange(&g_eyeOtherViews, 0), g_eyeMainW, g_eyeMainH, (long)InterlockedExchange(&g_eyeReadMissed, 0),
                (double)g_expFox, (double)g_expK, (double)g_eyeHoldShown, g_eyeClearOk ? "known" : "not yet", (double)g_expNightShown,
                (double)g_atmo.day, (double)(g_expDayLit > 0.0f ? g_expDayLit : kExpNightDayRef), g_eyeCurveReady ? "ready" : "not built",
                eye_grade_on() ? "yes" : "no", (double)g_atmo.todHours);
            log_core(line);
            if (g_cloudsExposureV2 || g_cloudsSkyLight > 0.0f)
            {
                // am. 18: the weather light (W1 scale from the add-on, W2 lock)
                float wl[8] = {};
                const int got = clouds_weather_light(wl);
                _snprintf_s(line, sizeof(line), _TRUNCATE, "mgsvcs_core: weather light: ambient scale %.3f %.3f %.3f (%s, W1 %.2f) | sky sun "
                    "x exposure %.4g (sky %s), lock %.3f (weight %.2f, %d half hours learned, W2 %s) | cover %.2f, weather %d -> %d blend %.2f",
                    (double)wl[0], (double)wl[1], (double)wl[2], got >= 8 && wl[3] > 0.5f ? "current" : "none", (double)g_cloudsSkyLight,
                    (double)wl[5], got >= 8 && wl[7] > 0.5f ? "read" : "not read", (double)g_eyeLockShown, (double)g_eyeLockWeight,
                    g_eyeLockBins, g_cloudsExposureV2 ? "on" : "off", (double)g_cloudCoverShown, g_atmo.weather[0], g_atmo.weather[2],
                    (double)g_atmo.blend);
                log_core(line);
            }
        }
    }
    if (g_expHuman)
    {
        ID3D11ShaderResourceView* depth = NULL;
        ctx->PSGetShaderResources(11, 1, &depth);
        eye_meter_run(ctx, depth);
        gi_release((IUnknown**)&depth);
    }
    return 1;
}
