// Film print, the "80s movie filter" (ADR-0047 step F1): Kojima's cut 「80年代映画フィルター」 / "Apocalypse Now filter".
// A 5247-style colour negative (the stock Storaro shot Apocalypse Now on) printed onto Kodak 2383 print film (measured,
// Kodak H-1-2383) and projected, applied in our copy of Fox's grade pass (47d41359f6b415ce, Tonemap_ps).
//
// How it runs:
//   - mgsvcs_film_model.h bakes a 65^3 LUT (scene light -> projected print) and two 1D tables (undo the game's tone curve;
//     print timing per frame brightness) on a worker thread whenever a setting or the game's tone curve changes;
//     the render thread uploads the result the next time the grade is bound.
//   - film_bind (HookPSSetShader): Fox binds its grade shader -> we bind the film variant of our grade copy plus t20..t22
//     and b12, and restore Fox's bindings at the next PSSetShader on that context.
//   - At the grade bind (Fox binds the grade's input BEFORE its shader; capture order 8552 < 8556), film_meter_cs.hlsl
//     reads that input and eases the print timing toward the frame's brightness, used by this same draw. NOT at the
//     restore: right after the grade draw Fox copies the graded image over the grade's input texture (CopyResource
//     2221 -> 2224, EID 8562), so anything read there is the film's own output (fixed 2026-10-14: that feedback made
//     the in-game print stronger than the reference).
//   - Halation (step F2, its own switch): at the grade bind, film_hal_cs.hlsl turns the grade's input into scene light
//     at quarter resolution and blurs it; the film path adds it, red-weighted, before the print.
//   - Grain (step F3, its own switch): after anti-aliasing and before the HUD, i.e. at the first HUD / final-blit shader
//     bound after a film grade on that context, film_grain_ps.hlsl redraws the graded target from a copy, with the
//     negative's density noise carried by the film's slope (table row 2).
// Off by default (menu Image > Film print, Halation, Film grain); [film] in mgsvcs.ini holds the defaults.
#pragma once

#include "mgsvcs_film_model.h"

static int g_filmEnable = 1;              // [film] enable: 0 = never build anything
static volatile int g_filmOn = 0;         // live: menu Image > Film print
static int g_filmTiming = 1;              // live: Print timing AUTO (1) / FIXED (0)
static float g_filmStrength = 1.0f;
static float g_filmExposure = 0.0f;       // stops
static float g_filmFoxContrast = 0.0f;    // how much of Fox's LUT contrast is kept on top of the film's
static float g_filmTimingStrength = 0.6f;    // SUBTLE look (film_look_set)
static float g_filmEase = 0.04f;          // per frame
static float g_filmFlash = 0.15f;
static float g_filmInterlayer = 0.12f;
static float g_filmPrintContrast = 0.85f;
static float g_filmPointR = 0.0f;
static float g_filmPointG = 0.0f;
static float g_filmPointB = 0.0f;
static int g_filmHalOn = 1;               // live: Image > Halation (only with Film print)
static float g_filmHalStrength = 0.015f;  // fraction of the scene light that comes back as halation
static float g_filmHalRadius = 18.0f;     // pixels at 1080p
static int g_filmGrainOn = 1;             // live: Image > Film grain (only with Film print)
static float g_filmGrainAmount = 1.0f;    // 1 = RMS 0.0045 at Kodak's 48 um aperture (a fine 100-speed 35 mm stock)
static float g_filmGrainFps = 24.0f;      // new grain pattern this many times a second (0 = every frame)
static float g_filmGrainColour = 0.4f;    // share of grain that differs between the three layers
// Grain style (2026-10-15, human: the film grain was far too strong, wanted it like The Last of Us Part II):
// 0 FINE (default): brightness only, pixel-fine, a new pattern every frame, 0.35 of the film's strength (~1.8 levels in
//   the mid-tones at 1440p); still carried by the film's slope, so weaker in highlights and deep blacks.
// 1 FILM: the physical 5247 grain (colour, clumped, 24 patterns a second, ~5 levels).
static int g_filmGrainStyle = 0;
static const float kFilmGrainFine = 0.35f;
static int g_filmFailed = 0;
static int g_e3Legacy = 0;                // [film] e3_legacy: the archived E3 2013 grade (e3_grade) instead (ADR-0073)

static const int kFilmLutN = 65;
static const int kFilmTabN = 1024;

static void film_ini_line(const char* line, const char* val)
{
    float f = (float)atof(val);
    int i = atoi(val);
    if (strstr(line, "e3_legacy")) g_e3Legacy = i != 0;
    else if (strstr(line, "enable")) g_filmEnable = i != 0;
    else if (strstr(line, "film_on")) g_filmOn = i != 0;
    else if (strstr(line, "timing_strength")) g_filmTimingStrength = f < 0.0f ? 0.0f : (f > 1.0f ? 1.0f : f);
    else if (strstr(line, "timing_ease")) g_filmEase = f < 0.005f ? 0.005f : (f > 1.0f ? 1.0f : f);
    else if (strstr(line, "timing")) g_filmTiming = i != 0;
    else if (strstr(line, "strength") && !strstr(line, "halation")) g_filmStrength = f < 0.0f ? 0.0f : (f > 1.0f ? 1.0f : f);
    else if (strstr(line, "exposure")) g_filmExposure = f < -3.0f ? -3.0f : (f > 3.0f ? 3.0f : f);
    else if (strstr(line, "fox_contrast")) g_filmFoxContrast = f < 0.0f ? 0.0f : (f > 1.0f ? 1.0f : f);
    else if (strstr(line, "flash")) g_filmFlash = f < 0.0f ? 0.0f : (f > 0.5f ? 0.5f : f);
    else if (strstr(line, "interlayer")) g_filmInterlayer = f < 0.0f ? 0.0f : (f > 0.8f ? 0.8f : f);
    else if (strstr(line, "print_contrast")) g_filmPrintContrast = f < 0.5f ? 0.5f : (f > 1.5f ? 1.5f : f);
    else if (strstr(line, "point_red")) g_filmPointR = f < -20.0f ? -20.0f : (f > 20.0f ? 20.0f : f);
    else if (strstr(line, "point_green")) g_filmPointG = f < -20.0f ? -20.0f : (f > 20.0f ? 20.0f : f);
    else if (strstr(line, "point_blue")) g_filmPointB = f < -20.0f ? -20.0f : (f > 20.0f ? 20.0f : f);
    else if (strstr(line, "halation_strength")) g_filmHalStrength = f < 0.0f ? 0.0f : (f > 0.1f ? 0.1f : f);
    else if (strstr(line, "halation_radius")) g_filmHalRadius = f < 2.0f ? 2.0f : (f > 60.0f ? 60.0f : f);
    else if (strstr(line, "halation")) g_filmHalOn = i != 0;
    else if (strstr(line, "grain_amount")) g_filmGrainAmount = f < 0.0f ? 0.0f : (f > 4.0f ? 4.0f : f);
    else if (strstr(line, "grain_fps")) g_filmGrainFps = f < 0.0f ? 0.0f : (f > 120.0f ? 120.0f : f);
    else if (strstr(line, "grain_colour")) g_filmGrainColour = f < 0.0f ? 0.0f : (f > 1.0f ? 1.0f : f);
    else if (strstr(line, "grain_style")) g_filmGrainStyle = i != 0 ? 1 : 0;
    else if (strstr(line, "grain")) g_filmGrainOn = i != 0;
}

static int film_available(void)
{
    return g_filmEnable && !g_filmFailed && grade_armed();
}

// The two looks of the menu's Film print row (2026-10-14, human: the full print was too strong in game).
// SUBTLE (default): softer print contrast, more negative flashing, half the inter-image saturation, timing that lifts
// dark scenes less. STRONG: the print as first shipped (5247-like inter-image, Kodak 2383 contrast as measured).
struct FilmLook
{
    float interlayer;
    float printContrast;
    float flash;
    float timingStrength;
};
static const FilmLook kFilmLooks[2] = { { 0.12f, 0.85f, 0.15f, 0.6f }, { 0.22f, 1.0f, 0.08f, 1.0f } };

// 0 = off, 1 = SUBTLE, 2 = STRONG, -1 = on with other slider values (the menu shows CUSTOM)
static int film_look_get(void)
{
    if (!g_filmOn)
    {
        return 0;
    }
    for (int i = 0; i < 2; ++i)
    {
        const FilmLook& l = kFilmLooks[i];
        if (fabsf(g_filmInterlayer - l.interlayer) < 0.005f && fabsf(g_filmPrintContrast - l.printContrast) < 0.005f &&
            fabsf(g_filmFlash - l.flash) < 0.005f && fabsf(g_filmTimingStrength - l.timingStrength) < 0.005f)
        {
            return i + 1;
        }
    }
    return -1;
}

static void film_look_set(int v)
{
    if (v <= 0 || !film_available())
    {
        g_filmOn = 0;
        return;
    }
    const FilmLook& l = kFilmLooks[v > 2 ? 1 : v - 1];
    g_filmInterlayer = l.interlayer;
    g_filmPrintContrast = l.printContrast;
    g_filmFlash = l.flash;
    g_filmTimingStrength = l.timingStrength;
    g_filmOn = 1;
}

// ---- Image > FILTERS: Filter (OFF / 80s MOVIE / E3 2013 / MGS DELTA) and its Intensity (LOW / MEDIUM / HIGH) ----
// 80s MOVIE intensity: LOW = the SUBTLE print at half strength, MEDIUM = the SUBTLE print, HIGH = the STRONG print.
// E3 2013 / MGS DELTA intensity: how far the picture goes from the game's (an Oklab mix in the grade copy).
// ADR-0073: E3 2013 and MGS DELTA are looks of the filter system (scene light -> a baked look table -> a shared display
// step; tools/filter_system.py bakes mgsvcs_shaders\filters\<name>.lut). They share this switch: g_e3On 0 = off,
// 1 = E3 2013, 2 = MGS DELTA. The E3 2013 grade from before ADR-0073 stays, archived: [film] e3_legacy = 1.
static volatile int g_e3On = 0;              // live: 0 off, 1 E3 2013, 2 MGS DELTA
static int g_e3Intensity = 1;
static const float kE3Strength[3] = { 0.4f, 0.7f, 1.0f };
static float g_filmHdrPeak = 1000.0f / 203.0f;   // the HDR display's peak in paper whites (the add-on's settings)

static int film_filter_get(void)
{
    return g_filmOn ? 1 : (g_e3On == 1 ? 2 : (g_e3On == 2 ? 3 : 0));
}

static void film_filter_set(int v)
{
    const int ok = film_available();
    g_filmOn = (v == 1 && ok) ? 1 : 0;
    g_e3On = !ok ? 0 : (v == 2 ? 1 : (v == 3 ? 2 : 0));
}

static int film_intensity_get(void)
{
    if (g_e3On)
    {
        return g_e3Intensity;
    }
    const int look = film_look_get();
    if (look == 1)
    {
        return fabsf(g_filmStrength - 0.5f) < 0.01f ? 0 : (fabsf(g_filmStrength - 1.0f) < 0.01f ? 1 : -1);
    }
    return look == 2 && fabsf(g_filmStrength - 1.0f) < 0.01f ? 2 : -1;
}

static void film_intensity_set(int v)
{
    v = v < 0 ? 0 : (v > 2 ? 2 : v);
    if (g_e3On)
    {
        g_e3Intensity = v;
        return;
    }
    if (g_filmOn)
    {
        film_look_set(v == 2 ? 2 : 1);
        g_filmStrength = v == 0 ? 0.5f : 1.0f;
    }
}

// ---- worker: bakes the LUT and tables off the render thread ----

struct FilmJob
{
    FilmParams p;
    FilmGameCurve gc;
};

static SRWLOCK g_filmLock = SRWLOCK_INIT;
static HANDLE g_filmEvent = NULL;
static HANDLE g_filmThread = NULL;
static FilmJob g_filmReq;
static LONG g_filmReqGen = 0;             // last request
static LONG g_filmDoneGen = 0;            // last finished bake (in g_filmLutCpu / g_filmTabCpu)
static LONG g_filmUpGen = 0;              // last bake uploaded to the GPU
static unsigned short* g_filmLutCpu = NULL;
static float* g_filmTabCpu = NULL;
static double g_filmKey[16];
static int g_filmKeySet = 0;

static DWORD WINAPI film_worker(LPVOID)
{
    const size_t lutN = (size_t)kFilmLutN * kFilmLutN * kFilmLutN * 4;
    unsigned short* lut = (unsigned short*)malloc(lutN * sizeof(unsigned short));
    float* tab = (float*)malloc(3 * kFilmTabN * sizeof(float));
    FilmModel* m = (FilmModel*)malloc(sizeof(FilmModel));
    if (lut == NULL || tab == NULL || m == NULL)
    {
        log_core("mgsvcs_core: film: out of memory for the bake");
        g_filmFailed = 1;
        return 0;
    }
    for (;;)
    {
        WaitForSingleObject(g_filmEvent, INFINITE);
        AcquireSRWLockShared(&g_filmLock);
        FilmJob job = g_filmReq;
        LONG gen = g_filmReqGen;
        ReleaseSRWLockShared(&g_filmLock);
        DWORD t0 = GetTickCount();
        film_init(m, &job.p);
        film_build_lut(m, kFilmLutN, lut, 0, kFilmLutN);
        film_build_tables(m, &job.gc, kFilmTabN, tab, tab + kFilmTabN, tab + 2 * kFilmTabN);
        AcquireSRWLockExclusive(&g_filmLock);
        memcpy(g_filmLutCpu, lut, lutN * sizeof(unsigned short));
        memcpy(g_filmTabCpu, tab, 3 * kFilmTabN * sizeof(float));
        g_filmDoneGen = gen;
        ReleaseSRWLockExclusive(&g_filmLock);
        char line[160];
        sprintf_s(line, sizeof(line), "mgsvcs_core: film: print baked in %lu ms (flash %.2f, interlayer %.2f, contrast %.2f, "
            "points %+.1f %+.1f %+.1f, %s curve)", GetTickCount() - t0, job.p.flash, job.p.interlayer, job.p.printContrast,
            job.p.points[0], job.p.points[1], job.p.points[2], job.gc.curve ? "GT" : "Fox");
        log_core(line);
    }
}

// Ask for a bake when anything the LUT depends on changed (render thread, cheap).
static void film_request_if_changed(void)
{
    FilmJob job;
    film_defaults(&job.p);
    job.p.flash = g_filmFlash;
    job.p.interlayer = g_filmInterlayer;
    job.p.printContrast = g_filmPrintContrast;
    job.p.points[0] = g_filmPointR;
    job.p.points[1] = g_filmPointG;
    job.p.points[2] = g_filmPointB;
    job.gc.curve = (g_toneLive == 1 && g_toneCurve == 1) ? 1 : 0;   // which curve the combine ran (ours: GT; else Fox)
    job.gc.gtP = g_gtMax;
    job.gc.gtA = g_gtContrast;
    job.gc.gtM = g_gtLinStart;
    job.gc.gtL = g_gtLinLength;
    job.gc.gtC = g_gtBlack;
    job.gc.gtB = g_gtPedestal;
    double key[16] = { job.p.flash, job.p.interlayer, job.p.printContrast, job.p.points[0], job.p.points[1], job.p.points[2],
        (double)job.gc.curve, job.gc.gtP, job.gc.gtA, job.gc.gtM, job.gc.gtL, job.gc.gtC, job.gc.gtB, 0, 0, 0 };
    if (g_filmKeySet && memcmp(key, g_filmKey, sizeof(key)) == 0)
    {
        return;
    }
    memcpy(g_filmKey, key, sizeof(key));
    g_filmKeySet = 1;
    AcquireSRWLockExclusive(&g_filmLock);
    g_filmReq = job;
    ++g_filmReqGen;
    ReleaseSRWLockExclusive(&g_filmLock);
    SetEvent(g_filmEvent);
}

// ---- GPU resources ----

static ID3D11Device* g_filmDevice = NULL;
static ID3D11PixelShader* g_filmPs = NULL;
static ID3D11ComputeShader* g_filmMeterCs = NULL;
static ID3D11Texture3D* g_filmLutTex = NULL;
static ID3D11ShaderResourceView* g_filmLutSrv = NULL;
static ID3D11Texture2D* g_filmTabTex = NULL;
static ID3D11ShaderResourceView* g_filmTabSrv = NULL;
static ID3D11Texture2D* g_filmStateTex = NULL;
static ID3D11ShaderResourceView* g_filmStateSrv = NULL;
static ID3D11UnorderedAccessView* g_filmStateUav = NULL;
static ID3D11Buffer* g_filmCb = NULL;
static ID3D11Buffer* g_filmMeterCb = NULL;
static DWORD g_filmMeterTick = 0;
static int g_filmLogged = 0;
// halation (F2)
static ID3D11ComputeShader* g_filmHalDownCs = NULL;
static ID3D11ComputeShader* g_filmHalBlurCs = NULL;
static ID3D11Buffer* g_filmHalCb = NULL;
static ID3D11Texture2D* g_filmHalTex[2] = {};
static ID3D11ShaderResourceView* g_filmHalSrv[2] = {};
static ID3D11UnorderedAccessView* g_filmHalUav[2] = {};
static UINT g_filmHalW = 0;
static UINT g_filmHalH = 0;
static ID3D11ShaderResourceView* g_filmImageSrv = NULL;   // the grade's input image, remembered at the last restore
static UINT g_filmImageW = 0;
static UINT g_filmImageH = 0;
static int g_filmHalLogged = 0;
// grain (F3)
static ID3D11PixelShader* g_filmGrainPs = NULL;
static ID3D11VertexShader* g_filmGrainVs = NULL;
static ID3D11Buffer* g_filmGrainCb = NULL;
static ID3D11RasterizerState* g_filmGrainRs = NULL;
static ID3D11Texture2D* g_filmGrainCopy = NULL;
static ID3D11ShaderResourceView* g_filmGrainCopySrv = NULL;
static D3D11_TEXTURE2D_DESC g_filmGrainCopyDesc = {};
static DXGI_FORMAT g_filmGrainCopyView = DXGI_FORMAT_UNKNOWN;
static UINT g_filmGrainFrame = 0;
static int g_filmGrainLogged = 0;
// HUD / final blit shaders: the first one bound after a film grade = after anti-aliasing, before the HUD
static ID3D11PixelShader* g_filmPostPs[8] = {};
static LONG g_filmPostN = 0;

static void film_on_create_ps(ID3D11PixelShader* ps, uint64_t hash)
{
    // Draw2D_ps, Draw2D_Ui2_BL_ps, Draw2D_Border_ps, GammaControl_ps (FINDINGS "Post chain and the film look")
    if (ps == NULL || (hash != 0x194a8c02df0ee052ull && hash != 0xd7f0ff9cec9920e1ull && hash != 0xd3703b2da5510576ull &&
            hash != 0x4ec0a8a72d2b4f2cull))
    {
        return;
    }
    LONG i = InterlockedIncrement(&g_filmPostN) - 1;
    if (i < 8)
    {
        ps->AddRef();
        g_filmPostPs[i] = ps;
    }
}

static int film_is_post_ps(ID3D11PixelShader* ps)
{
    LONG n = g_filmPostN < 8 ? g_filmPostN : 8;
    for (LONG i = 0; i < n; ++i)
    {
        if (g_filmPostPs[i] == ps)
        {
            return 1;
        }
    }
    return 0;
}

static ID3D11PixelShader* film_compile_ps(ID3D11Device* device)
{
    char* src = read_whole_file("mgsvcs_shaders\\47d41359f6b415ce-ps_replace.hlsl");
    if (src == NULL)
    {
        log_core("mgsvcs_core: film: grade hlsl missing (mgsvcs_shaders\\47d41359f6b415ce-ps_replace.hlsl)");
        return NULL;
    }
    char slot[4][16];
    sprintf_s(slot[0], sizeof(slot[0]), "%u", (unsigned)g_bloomImageSlot);
    sprintf_s(slot[1], sizeof(slot[1]), "%u", (unsigned)g_bloomTexSlot);
    sprintf_s(slot[2], sizeof(slot[2]), "%u", (unsigned)g_gradeLutSlot);
    sprintf_s(slot[3], sizeof(slot[3]), "%u", (unsigned)g_gradeSamplerSlot);
    D3D_SHADER_MACRO macros[] = {
        { "MGSVCS_IMAGE_SLOT", slot[0] }, { "MGSVCS_BLOOM_SLOT", slot[1] }, { "MGSVCS_LUT_SLOT", slot[2] },
        { "MGSVCS_SAMPLER_SLOT", slot[3] }, { "MGSVCS_GRADE_DITHER", g_gradeDither ? "1" : "0" }, { "MGSVCS_FILM", "1" },
        { "MGSVCS_EYE", g_companion ? "1" : "0" }, { NULL, NULL } };   // ADR-0070 am. 5: the eye step with the lighting add-on
    ID3DBlob* blob = NULL;
    ID3DBlob* err = NULL;
    ID3D11PixelShader* ps = NULL;
    if (FAILED(sc_D3DCompile(src, strlen(src), "47d41359f6b415ce-ps_replace.hlsl (film)", macros, NULL, "main", "ps_5_0",
            D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &blob, &err)))
    {
        log_core("mgsvcs_core: film: grade film variant compile failed");
        if (err != NULL)
        {
            log_core((const char*)err->GetBufferPointer());
        }
    }
    else
    {
        g_inCreateMagenta = 1;
        if (FAILED(g_origCreatePs(device, blob->GetBufferPointer(), blob->GetBufferSize(), NULL, &ps)))
        {
            ps = NULL;
        }
        g_inCreateMagenta = 0;
    }
    free(src);
    gi_release((IUnknown**)&blob);
    gi_release((IUnknown**)&err);
    return ps;
}

static int film_create(ID3D11Device* dev)
{
    if (g_filmDevice == dev && g_filmPs != NULL)
    {
        return 1;
    }
    if (g_filmDevice != NULL || g_filmFailed || g_origCreatePs == NULL)
    {
        return 0;   // one device only (the game's); a failure stays failed (logged)
    }
    g_filmDevice = dev;
    const size_t lutN = (size_t)kFilmLutN * kFilmLutN * kFilmLutN * 4;
    g_filmLutCpu = (unsigned short*)malloc(lutN * sizeof(unsigned short));
    g_filmTabCpu = (float*)malloc(3 * kFilmTabN * sizeof(float));
    g_filmPs = film_compile_ps(dev);
    g_filmMeterCs = gi_compile_cs(dev, "film_meter_cs.hlsl", NULL);
    D3D_SHADER_MACRO down[] = { { "FILM_HAL_DOWN", "1" }, { NULL, NULL } };
    g_filmHalDownCs = gi_compile_cs(dev, "film_hal_cs.hlsl", down);
    g_filmHalBlurCs = gi_compile_cs(dev, "film_hal_cs.hlsl", NULL);
    {
        ID3DBlob* vb = NULL;
        ID3DBlob* pb = NULL;
        D3D_SHADER_MACRO mv[] = { { "FILM_GRAIN_VS", "1" }, { NULL, NULL } };
        if (cs_compile(dev, "film_grain_ps.hlsl", "vs_5_0", mv, &vb) && cs_compile(dev, "film_grain_ps.hlsl", "ps_5_0", NULL, &pb))
        {
            dev->CreateVertexShader(vb->GetBufferPointer(), vb->GetBufferSize(), NULL, &g_filmGrainVs);
            g_inCreateMagenta = 1;
            g_origCreatePs(dev, pb->GetBufferPointer(), pb->GetBufferSize(), NULL, &g_filmGrainPs);
            g_inCreateMagenta = 0;
        }
        gi_release((IUnknown**)&vb);
        gi_release((IUnknown**)&pb);
        D3D11_RASTERIZER_DESC rd = {};
        rd.FillMode = D3D11_FILL_SOLID;
        rd.CullMode = D3D11_CULL_NONE;
        rd.DepthClipEnable = TRUE;
        dev->CreateRasterizerState(&rd, &g_filmGrainRs);
    }
    D3D11_TEXTURE3D_DESC t3 = {};
    t3.Width = t3.Height = t3.Depth = kFilmLutN;
    t3.MipLevels = 1;
    t3.Format = DXGI_FORMAT_R16G16B16A16_UNORM;
    t3.Usage = D3D11_USAGE_DEFAULT;
    t3.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    D3D11_TEXTURE2D_DESC tab = {};
    tab.Width = kFilmTabN;
    tab.Height = 3;
    tab.MipLevels = tab.ArraySize = 1;
    tab.Format = DXGI_FORMAT_R32_FLOAT;
    tab.SampleDesc.Count = 1;
    tab.Usage = D3D11_USAGE_DEFAULT;
    tab.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    D3D11_TEXTURE2D_DESC st = tab;
    st.Width = st.Height = 1;
    st.Format = DXGI_FORMAT_R32G32B32A32_FLOAT;
    st.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS;
    static const float stZero[4] = { 0.0f, 0.0f, 0.0f, 0.0f };   // y = 0: "no measurement yet" for the shaders
    D3D11_SUBRESOURCE_DATA stInit = { stZero, 16, 0 };
    D3D11_BUFFER_DESC cb = {};
    cb.ByteWidth = 64;   // FilmParams g_film0..3 (g_film3: the filter system, ADR-0073)
    cb.Usage = D3D11_USAGE_DEFAULT;
    cb.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    D3D11_BUFFER_DESC cb32 = cb;
    cb32.ByteWidth = 32;
    D3D11_BUFFER_DESC cb48 = cb;
    cb48.ByteWidth = 48;   // MeterParams g_m0..2
    int ok = g_filmLutCpu != NULL && g_filmTabCpu != NULL && g_filmPs != NULL && g_filmMeterCs != NULL &&
        SUCCEEDED(dev->CreateTexture3D(&t3, NULL, &g_filmLutTex)) &&
        SUCCEEDED(dev->CreateShaderResourceView(g_filmLutTex, NULL, &g_filmLutSrv)) &&
        SUCCEEDED(dev->CreateTexture2D(&tab, NULL, &g_filmTabTex)) &&
        SUCCEEDED(dev->CreateShaderResourceView(g_filmTabTex, NULL, &g_filmTabSrv)) &&
        SUCCEEDED(dev->CreateTexture2D(&st, &stInit, &g_filmStateTex)) &&
        SUCCEEDED(dev->CreateShaderResourceView(g_filmStateTex, NULL, &g_filmStateSrv)) &&
        SUCCEEDED(dev->CreateUnorderedAccessView(g_filmStateTex, NULL, &g_filmStateUav)) &&
        SUCCEEDED(dev->CreateBuffer(&cb, NULL, &g_filmCb)) && SUCCEEDED(dev->CreateBuffer(&cb48, NULL, &g_filmMeterCb)) &&
        SUCCEEDED(dev->CreateBuffer(&cb32, NULL, &g_filmHalCb)) && SUCCEEDED(dev->CreateBuffer(&cb32, NULL, &g_filmGrainCb));
    if (ok)
    {
        g_filmEvent = CreateEventA(NULL, FALSE, FALSE, NULL);
        g_filmThread = g_filmEvent != NULL ? CreateThread(NULL, 0, film_worker, NULL, 0, NULL) : NULL;
        ok = g_filmThread != NULL;
    }
    if (!ok)
    {
        g_filmFailed = 1;
        log_core("mgsvcs_core: film: start failed (shader, texture or worker); Film print disabled");
        return 0;
    }
    char line[192];
    sprintf_s(line, sizeof(line), "mgsvcs_core: film: ready (65^3 print LUT, timing meter, worker thread; halation %s, grain %s)",
        g_filmHalDownCs != NULL && g_filmHalBlurCs != NULL ? "ready" : "FAILED (film_hal_cs.hlsl)",
        g_filmGrainPs != NULL && g_filmGrainVs != NULL && g_filmGrainRs != NULL ? "ready" : "FAILED (film_grain_ps.hlsl)");
    log_core(line);
    return 1;
}

// One compute dispatch with its own t0..t1 / u0 / b0; the caller's compute state is put back afterwards.
static void film_dispatch(ID3D11DeviceContext* ctx, ID3D11ComputeShader* cs, ID3D11ShaderResourceView* srv0,
    ID3D11ShaderResourceView* srv1, ID3D11UnorderedAccessView* uav, ID3D11Buffer* cb, UINT gx, UINT gy)
{
    ID3D11ComputeShader* oldCs = NULL;
    ID3D11ClassInstance* oldInst[16];
    UINT oldInstN = 16;
    ID3D11ShaderResourceView* oldSrv[2] = {};
    ID3D11UnorderedAccessView* oldUav = NULL;
    ID3D11Buffer* oldCb = NULL;
    ctx->CSGetShader(&oldCs, oldInst, &oldInstN);
    ctx->CSGetShaderResources(0, 2, oldSrv);
    ctx->CSGetUnorderedAccessViews(0, 1, &oldUav);
    ctx->CSGetConstantBuffers(0, 1, &oldCb);
    ID3D11ShaderResourceView* srv[2] = { srv0, srv1 };
    ID3D11ShaderResourceView* nullSrv[2] = {};
    ID3D11UnorderedAccessView* nullUav = NULL;
    ctx->CSSetShader(cs, NULL, 0);
    ctx->CSSetShaderResources(0, 2, srv);
    ctx->CSSetUnorderedAccessViews(0, 1, &uav, NULL);
    ctx->CSSetConstantBuffers(0, 1, &cb);
    ctx->Dispatch(gx, gy, 1);
    ctx->CSSetUnorderedAccessViews(0, 1, &nullUav, NULL);
    ctx->CSSetShaderResources(0, 2, nullSrv);
    ctx->CSSetShader(oldCs, oldInstN > 0 ? oldInst : NULL, oldInstN);
    ctx->CSSetShaderResources(0, 2, oldSrv);
    ctx->CSSetUnorderedAccessViews(0, 1, &oldUav, NULL);
    ctx->CSSetConstantBuffers(0, 1, &oldCb);
    gi_release((IUnknown**)&oldCs);
    for (UINT i = 0; i < oldInstN && i < 16; ++i)
    {
        gi_release((IUnknown**)&oldInst[i]);
    }
    gi_release((IUnknown**)&oldSrv[0]);
    gi_release((IUnknown**)&oldSrv[1]);
    gi_release((IUnknown**)&oldUav);
    gi_release((IUnknown**)&oldCb);
}

static void film_srv_size(ID3D11ShaderResourceView* srv, UINT* w, UINT* h)
{
    ID3D11Resource* r = NULL;
    srv->GetResource(&r);
    ID3D11Texture2D* t = NULL;
    if (r != NULL && SUCCEEDED(r->QueryInterface(__uuidof(ID3D11Texture2D), (void**)&t)) && t != NULL)
    {
        D3D11_TEXTURE2D_DESC d;
        t->GetDesc(&d);
        *w = d.Width;
        *h = d.Height;
        t->Release();
    }
    gi_release((IUnknown**)&r);
}

// Halation (F2): grade input -> scene light, quarter res, blurred. 0 = not available this frame (strength 0 then).
static int film_halation(ID3D11DeviceContext* ctx)
{
    if (!g_filmHalOn || g_filmHalStrength <= 0.0f || g_filmImageSrv == NULL || g_filmHalDownCs == NULL ||
        g_filmHalBlurCs == NULL || g_filmImageW < 8 || g_filmImageH < 8)
    {
        return 0;
    }
    UINT w = (g_filmImageW + 3) / 4;
    UINT h = (g_filmImageH + 3) / 4;
    if (w != g_filmHalW || h != g_filmHalH)
    {
        for (int i = 0; i < 2; ++i)
        {
            gi_release((IUnknown**)&g_filmHalUav[i]);
            gi_release((IUnknown**)&g_filmHalSrv[i]);
            gi_release((IUnknown**)&g_filmHalTex[i]);
        }
        D3D11_TEXTURE2D_DESC d = {};
        d.Width = w;
        d.Height = h;
        d.MipLevels = d.ArraySize = 1;
        d.Format = DXGI_FORMAT_R16_FLOAT;
        d.SampleDesc.Count = 1;
        d.Usage = D3D11_USAGE_DEFAULT;
        d.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS;
        for (int i = 0; i < 2; ++i)
        {
            HRESULT hr[3] = { E_FAIL, E_FAIL, E_FAIL };
            for (int attempt = 0; attempt < 2; ++attempt)
            {
                d.Format = attempt == 0 ? DXGI_FORMAT_R16_FLOAT : DXGI_FORMAT_R32_FLOAT;
                gi_release((IUnknown**)&g_filmHalUav[i]);
                gi_release((IUnknown**)&g_filmHalSrv[i]);
                gi_release((IUnknown**)&g_filmHalTex[i]);
                hr[0] = g_filmDevice->CreateTexture2D(&d, NULL, &g_filmHalTex[i]);
                hr[1] = SUCCEEDED(hr[0]) ? g_filmDevice->CreateShaderResourceView(g_filmHalTex[i], NULL, &g_filmHalSrv[i]) : E_FAIL;
                hr[2] = SUCCEEDED(hr[1]) ? g_filmDevice->CreateUnorderedAccessView(g_filmHalTex[i], NULL, &g_filmHalUav[i]) : E_FAIL;
                if (SUCCEEDED(hr[2]))
                {
                    break;
                }
            }
            if (FAILED(hr[2]))
            {
                char line[192];
                sprintf_s(line, sizeof(line), "mgsvcs_core: film: halation textures failed (%ux%u, texture 0x%08lx, view 0x%08lx, "
                    "uav 0x%08lx); halation off", w, h, (unsigned long)hr[0], (unsigned long)hr[1], (unsigned long)hr[2]);
                log_core(line);
                g_filmHalOn = 0;
                return 0;
            }
        }
        g_filmHalW = w;
        g_filmHalH = h;
    }
    // sigma at 1080p = radius / 2 full-res pixels (tests/film_preview.py halation), scaled to this height, quarter res
    float sigma = g_filmHalRadius * 0.5f * (float)g_filmImageH / 1080.0f / 4.0f;
    sigma = sigma < 0.5f ? 0.5f : sigma;
    float radius = ceilf(3.0f * sigma);
    float p[8] = { (float)g_filmImageW, (float)g_filmImageH, (float)kFilmTabN, 0.0f, (float)w, (float)h, 0.0f, 0.0f };
    ctx->UpdateSubresource(g_filmHalCb, 0, NULL, p, 0, 0);
    film_dispatch(ctx, g_filmHalDownCs, g_filmImageSrv, g_filmTabSrv, g_filmHalUav[0], g_filmHalCb, (w + 7) / 8, (h + 7) / 8);
    float ph[8] = { 1.0f, 0.0f, radius, sigma, (float)w, (float)h, 0.0f, 0.0f };
    ctx->UpdateSubresource(g_filmHalCb, 0, NULL, ph, 0, 0);
    film_dispatch(ctx, g_filmHalBlurCs, g_filmHalSrv[0], NULL, g_filmHalUav[1], g_filmHalCb, (w + 7) / 8, (h + 7) / 8);
    float pv[8] = { 0.0f, 1.0f, radius, sigma, (float)w, (float)h, 0.0f, 0.0f };
    ctx->UpdateSubresource(g_filmHalCb, 0, NULL, pv, 0, 0);
    film_dispatch(ctx, g_filmHalBlurCs, g_filmHalSrv[1], NULL, g_filmHalUav[0], g_filmHalCb, (w + 7) / 8, (h + 7) / 8);
    if (!g_filmHalLogged)
    {
        g_filmHalLogged = 1;
        char line[128];
        sprintf_s(line, sizeof(line), "mgsvcs_core: film: halation ran (first) at %ux%u, sigma %.2f texels", w, h, sigma);
        log_core(line);
    }
    return 1;
}

// Grain (F3): redraw the graded, anti-aliased target from a copy of itself, with grain. Called at the first HUD /
// final-blit shader bind after a film grade (inside HookPSSetShader: the hook binds Fox's shader afterwards).
static void film_grain_pass(ID3D11DeviceContext* ctx, ID3D11RenderTargetView* rtv)
{
    if (g_filmGrainPs == NULL || g_filmGrainVs == NULL || g_filmGrainRs == NULL || rtv == NULL || g_filmGrainAmount <= 0.0f)
    {
        return;
    }
    ID3D11Resource* res = NULL;
    rtv->GetResource(&res);
    ID3D11Texture2D* tex = NULL;
    if (res == NULL || FAILED(res->QueryInterface(__uuidof(ID3D11Texture2D), (void**)&tex)) || tex == NULL)
    {
        gi_release((IUnknown**)&res);
        return;
    }
    gi_release((IUnknown**)&res);
    D3D11_TEXTURE2D_DESC td;
    tex->GetDesc(&td);
    D3D11_RENDER_TARGET_VIEW_DESC rd;
    rtv->GetDesc(&rd);
    DXGI_FORMAT view = rd.Format;
    if (td.SampleDesc.Count != 1 || td.ArraySize != 1 || rd.ViewDimension != D3D11_RTV_DIMENSION_TEXTURE2D ||
        rd.Texture2D.MipSlice != 0)
    {
        gi_release((IUnknown**)&tex);
        return;
    }
    if (g_filmGrainCopy == NULL || g_filmGrainCopyDesc.Width != td.Width || g_filmGrainCopyDesc.Height != td.Height ||
        g_filmGrainCopyDesc.Format != td.Format || g_filmGrainCopyView != view)
    {
        gi_release((IUnknown**)&g_filmGrainCopySrv);
        gi_release((IUnknown**)&g_filmGrainCopy);
        D3D11_TEXTURE2D_DESC cd = td;
        cd.MipLevels = 1;
        cd.Usage = D3D11_USAGE_DEFAULT;
        cd.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        cd.CPUAccessFlags = 0;
        cd.MiscFlags = 0;
        D3D11_SHADER_RESOURCE_VIEW_DESC sd = {};
        sd.Format = view;
        sd.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
        sd.Texture2D.MipLevels = 1;
        if (FAILED(g_filmDevice->CreateTexture2D(&cd, NULL, &g_filmGrainCopy)) ||
            FAILED(g_filmDevice->CreateShaderResourceView(g_filmGrainCopy, &sd, &g_filmGrainCopySrv)))
        {
            gi_release((IUnknown**)&g_filmGrainCopy);
            gi_release((IUnknown**)&tex);
            log_core("mgsvcs_core: film: grain copy texture failed; grain off");
            g_filmGrainOn = 0;
            return;
        }
        g_filmGrainCopyDesc = td;
        g_filmGrainCopyView = view;
    }
    ctx->CopySubresourceRegion(g_filmGrainCopy, 0, 0, 0, 0, tex, 0, NULL);
    gi_release((IUnknown**)&tex);

    // Density noise per pixel: RMS at 48 um x 48 / pixel size; a 35 mm 2.39 frame is ~22 mm wide over the image width.
    const int fine = g_filmGrainStyle == 0;
    const float sigmaPx = 0.0045f * g_filmGrainAmount * (fine ? kFilmGrainFine : 1.0f) * 48.0f * (float)td.Width / 22000.0f;
    UINT seed = (!fine && g_filmGrainFps > 0.0f) ? (UINT)((double)GetTickCount() * g_filmGrainFps / 1000.0) : ++g_filmGrainFrame;
    const int srgb = view == DXGI_FORMAT_B8G8R8A8_UNORM_SRGB || view == DXGI_FORMAT_R8G8B8A8_UNORM_SRGB;
    float p[8];
    p[0] = sigmaPx;
    p[1] = fine ? 0.0f : g_filmGrainColour;
    memcpy(&p[2], &seed, 4);
    p[3] = srgb ? 1.0f : 0.0f;
    p[4] = (float)kFilmTabN;
    p[5] = fine ? 0.0f : 0.25f;   // neighbour weight: FILM clumps over about half a pixel, FINE stays pixel-fine
    p[6] = 0.0f;
    p[7] = 0.0f;
    ctx->UpdateSubresource(g_filmGrainCb, 0, NULL, p, 0, 0);

    ID3D11RenderTargetView* oldRtv[8] = {};
    ID3D11DepthStencilView* oldDsv = NULL;
    ID3D11VertexShader* oldVs = NULL;
    ID3D11InputLayout* oldIl = NULL;
    D3D11_PRIMITIVE_TOPOLOGY oldTopo = D3D11_PRIMITIVE_TOPOLOGY_UNDEFINED;
    ID3D11ShaderResourceView* oldSrv[2] = {};
    ID3D11Buffer* oldCb = NULL;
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
    ctx->IAGetInputLayout(&oldIl);
    ctx->IAGetPrimitiveTopology(&oldTopo);
    ctx->PSGetShaderResources(0, 2, oldSrv);
    ctx->PSGetConstantBuffers(0, 1, &oldCb);
    ctx->OMGetBlendState(&oldBs, oldBf, &oldMask);
    ctx->OMGetDepthStencilState(&oldDss, &oldRef);
    ctx->RSGetState(&oldRs);
    ctx->RSGetViewports(&nvp, oldVp);

    D3D11_VIEWPORT vp = {};
    vp.Width = (float)td.Width;
    vp.Height = (float)td.Height;
    vp.MaxDepth = 1.0f;
    ID3D11ShaderResourceView* srv[2] = { g_filmGrainCopySrv, g_filmTabSrv };
    ctx->OMSetRenderTargets(1, &rtv, NULL);
    ctx->VSSetShader(g_filmGrainVs, NULL, 0);
    g_origPSSet(ctx, g_filmGrainPs, NULL, 0);
    ctx->IASetInputLayout(NULL);
    ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    ctx->PSSetShaderResources(0, 2, srv);
    ctx->PSSetConstantBuffers(0, 1, &g_filmGrainCb);
    ctx->OMSetBlendState(NULL, NULL, 0xffffffff);
    ctx->OMSetDepthStencilState(NULL, 0);
    ctx->RSSetState(g_filmGrainRs);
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

    ID3D11ShaderResourceView* nullSrv[2] = {};
    ctx->PSSetShaderResources(0, 2, nullSrv);
    ctx->OMSetRenderTargets(8, oldRtv, oldDsv);
    ctx->VSSetShader(oldVs, NULL, 0);
    ctx->IASetInputLayout(oldIl);
    ctx->IASetPrimitiveTopology(oldTopo);
    ctx->PSSetShaderResources(0, 2, oldSrv);
    ctx->PSSetConstantBuffers(0, 1, &oldCb);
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
    gi_release((IUnknown**)&oldIl);
    gi_release((IUnknown**)&oldSrv[0]);
    gi_release((IUnknown**)&oldSrv[1]);
    gi_release((IUnknown**)&oldCb);
    gi_release((IUnknown**)&oldBs);
    gi_release((IUnknown**)&oldDss);
    gi_release((IUnknown**)&oldRs);
    if (!g_filmGrainLogged)
    {
        g_filmGrainLogged = 1;
        char line[192];
        sprintf_s(line, sizeof(line), "mgsvcs_core: film: grain drawn (first) on a %ux%u target, view format %d, %.4f D per pixel",
            td.Width, td.Height, (int)view, sigmaPx);
        log_core(line);
    }
}

// ---- ADR-0073: the filter system's look tables (tools/filter_system.py write_lut, NBGOLUT1) ----
// magic "NBGOLUT1", int32 n, k, display (0 game, 1 print, 2 UE5 Filmic), fox colour, float32 bias, min stops, max stops,
// then n^3 RGBA half floats ([b][g][r] = a 3D texture's z, y, x). Loaded at the first use, kept for the session.
struct FsLook
{
    const char* name;
    ID3D11ShaderResourceView* srv;
    int n;
    int k;
    int display;
    float bias;
    float lo;
    float range;
    int failed;
};
static FsLook g_fsLooks[2] = { { "e3_2013" }, { "mgs_delta" } };
static ID3D11ShaderResourceView* g_filmBoundLutSrv = NULL;   // what t20 holds at the grade: the print LUT or a look table

static FsLook* fs_look(ID3D11Device* dev, int i)
{
    FsLook& l = g_fsLooks[i];
    if (l.srv != NULL || l.failed)
    {
        return l.srv != NULL ? &l : NULL;
    }
    l.failed = 1;
    char path[MAX_PATH];
    _snprintf_s(path, sizeof(path), _TRUNCATE, "mgsvcs_shaders\\filters\\%s.lut", l.name);
    FILE* f = NULL;
    char line[200];
    if (fopen_s(&f, path, "rb") != 0 || f == NULL)
    {
        _snprintf_s(line, sizeof(line), _TRUNCATE, "mgsvcs_core: filter system: %s missing; the filter stays off", path);
        log_core(line);
        return NULL;
    }
    char magic[8] = {};
    int hi[4] = {};
    float hf[3] = {};
    void* data = NULL;
    size_t bytes = 0;
    if (fread(magic, 1, 8, f) == 8 && memcmp(magic, "NBGOLUT1", 8) == 0 && fread(hi, 4, 4, f) == 4 && fread(hf, 4, 3, f) == 3 &&
        hi[0] >= 2 && hi[0] <= 129)
    {
        bytes = (size_t)hi[0] * hi[0] * hi[0] * 8;
        data = malloc(bytes);
        if (data != NULL && fread(data, 1, bytes, f) != bytes)
        {
            free(data);
            data = NULL;
        }
    }
    fclose(f);
    if (data != NULL)
    {
        D3D11_TEXTURE3D_DESC d = {};
        d.Width = d.Height = d.Depth = (UINT)hi[0];
        d.MipLevels = 1;
        d.Format = DXGI_FORMAT_R16G16B16A16_FLOAT;
        d.Usage = D3D11_USAGE_IMMUTABLE;
        d.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        D3D11_SUBRESOURCE_DATA init = { data, (UINT)hi[0] * 8, (UINT)(hi[0] * hi[0] * 8) };
        ID3D11Texture3D* tex = NULL;
        if (SUCCEEDED(dev->CreateTexture3D(&d, &init, &tex)) && SUCCEEDED(dev->CreateShaderResourceView(tex, NULL, &l.srv)))
        {
            l.n = hi[0];
            l.k = hi[1];
            l.display = hi[2];
            l.bias = hf[0];
            l.lo = hf[1];
            l.range = hf[2] - hf[1];
            l.failed = 0;
        }
        gi_release((IUnknown**)&tex);
        free(data);
    }
    _snprintf_s(line, sizeof(line), _TRUNCATE, l.failed ? "mgsvcs_core: filter system: %s unreadable; the filter stays off" :
        "mgsvcs_core: filter system: %s loaded (%d^3, display %d, k %d, bias %+.2f stops)", path, l.n, l.display, l.k, l.bias);
    log_core(line);
    return l.failed ? NULL : &l;
}

// ---- per frame ----

static __declspec(thread) int t_filmPending = 0;
static __declspec(thread) ID3D11DeviceContext* t_filmCtx = NULL;
static __declspec(thread) ID3D11ShaderResourceView* t_filmOldSrv[4] = {};
static __declspec(thread) ID3D11Buffer* t_filmOldCb = NULL;
static __declspec(thread) int t_filmGrainArmed = 0;                        // a film grade ran; grain still to draw
static __declspec(thread) ID3D11DeviceContext* t_filmGrainCtx = NULL;
static __declspec(thread) ID3D11RenderTargetView* t_filmGrainRtv = NULL;   // the grade's target

// After Fox's grade draw (the next PSSetShader on that context): give Fox its bindings back and remember the grade's
// target for the grain. Nothing is read here: Fox has already copied the graded image over the grade's input.
static void film_after_grade(ID3D11DeviceContext* ctx)
{
    if (t_filmGrainArmed)
    {
        gi_release((IUnknown**)&t_filmGrainRtv);
        ctx->OMGetRenderTargets(1, &t_filmGrainRtv, NULL);
    }
    ctx->PSSetShaderResources(20, 4, t_filmOldSrv);
    ctx->PSSetConstantBuffers(12, 1, &t_filmOldCb);
    for (int i = 0; i < 4; ++i)
    {
        gi_release((IUnknown**)&t_filmOldSrv[i]);
    }
    gi_release((IUnknown**)&t_filmOldCb);
    t_filmPending = 0;
    t_filmCtx = NULL;
}

// At the grade bind: the grade's input of THIS frame is already bound (Fox sets resources before the shader).
// Meter it (print timing for this draw) and remember it for the halation.
static void film_before_grade(ID3D11DeviceContext* ctx, int e3)
{
    ID3D11ShaderResourceView* image = NULL;
    ctx->PSGetShaderResources(g_bloomImageSlot, 1, &image);
    if (image == NULL)
    {
        return;
    }
    UINT w = 0;
    UINT h = 0;
    film_srv_size(image, &w, &h);
    if (g_filmImageSrv != image)
    {
        gi_release((IUnknown**)&g_filmImageSrv);
        image->AddRef();
        g_filmImageSrv = image;
    }
    g_filmImageW = w;
    g_filmImageH = h;
    // E3 2013 needs the frame's average too (its deep-shade band); the film print only with timing on
    if ((g_filmTiming || e3) && g_filmMeterCs != NULL && g_filmUpGen != 0 && w >= 8 && h >= 8)
    {
        const DWORD now = GetTickCount();
        // A float input already holds scene light (the lighting add-on's HDR form): metered as it is (ADR-0073; read
        // through the game's curve undone, every highlight counted as a clipped one and the average came out too bright)
        D3D11_SHADER_RESOURCE_VIEW_DESC vd = {};
        image->GetDesc(&vd);
        const int sceneLight = vd.Format == DXGI_FORMAT_R16G16B16A16_FLOAT || vd.Format == DXGI_FORMAT_R32G32B32A32_FLOAT ||
            vd.Format == DXGI_FORMAT_R11G11B10_FLOAT;
        float mp[12] = { g_filmTimingStrength, g_filmEase, (float)kFilmTabN, (float)kFilmCubeMin,
            (float)(kFilmCubeMax - kFilmCubeMin), (float)w, (float)h, (now - g_filmMeterTick > 1000) ? 1.0f : 0.0f,
            sceneLight ? 1.0f : 0.0f, 0.0f, 0.0f, 0.0f };
        g_filmMeterTick = now;
        ctx->UpdateSubresource(g_filmMeterCb, 0, NULL, mp, 0, 0);
        film_dispatch(ctx, g_filmMeterCs, image, g_filmTabSrv, g_filmStateUav, g_filmMeterCb, 1, 1);
        if (g_filmLogged == 1)
        {
            g_filmLogged = 2;
            char line[160];
            _snprintf_s(line, sizeof(line), _TRUNCATE, "mgsvcs_core: film: timing meter ran (first) at the grade bind, on its "
                "%ux%u input (%s)", w, h, sceneLight ? "scene light" : "the game's toned image");
            log_core(line);
        }
    }
    gi_release((IUnknown**)&image);
}

// HookPSSetShader, every bind: the restore after a film grade; the grain at the first HUD / blit shader after it;
// and at Fox's grade shader, the film variant of our grade copy with its LUT, tables, halation and settings.
static ID3D11PixelShader* film_bind(ID3D11DeviceContext* ctx, ID3D11PixelShader* shader)
{
    if (t_filmPending && t_filmCtx == ctx)
    {
        film_after_grade(ctx);
    }
    if (t_filmGrainArmed && t_filmGrainCtx == ctx && shader != NULL && film_is_post_ps(shader))
    {
        t_filmGrainArmed = 0;
        if (g_filmOn && g_filmGrainOn)
        {
            film_grain_pass(ctx, t_filmGrainRtv);
        }
        gi_release((IUnknown**)&t_filmGrainRtv);
    }
    const int e3 = g_e3On && !g_filmOn;
    const float strength = e3 ? kE3Strength[g_e3Intensity < 0 ? 0 : (g_e3Intensity > 2 ? 2 : g_e3Intensity)] : g_filmStrength;
    if ((!g_filmOn && !e3) || !g_filmEnable || g_filmFailed || shader == NULL || g_bloomGradeOrigPs == NULL ||
        (shader != g_bloomGradeOrigPs && shader != g_bloomGradeAltPs) || strength <= 0.0f)
    {
        return NULL;
    }
    ID3D11Device* dev = NULL;
    ctx->GetDevice(&dev);
    int ok = dev != NULL && film_create(dev);
    gi_release((IUnknown**)&dev);
    if (!ok)
    {
        return NULL;
    }
    film_request_if_changed();
    if (g_filmDoneGen != g_filmUpGen)
    {
        AcquireSRWLockShared(&g_filmLock);
        ctx->UpdateSubresource(g_filmLutTex, 0, NULL, g_filmLutCpu, kFilmLutN * 8, kFilmLutN * kFilmLutN * 8);
        ctx->UpdateSubresource(g_filmTabTex, 0, NULL, g_filmTabCpu, kFilmTabN * 4, 0);
        g_filmUpGen = g_filmDoneGen;
        ReleaseSRWLockShared(&g_filmLock);
    }
    if (g_filmUpGen == 0 && !e3)
    {
        return NULL;   // first bake still running (a fraction of a second after switching on)
    }
    // ADR-0073: E3 2013 (unless archived: e3_legacy) and MGS DELTA run as looks of the filter system
    FsLook* look = NULL;
    if (e3 && !(g_e3On == 1 && g_e3Legacy))
    {
        ID3D11Device* d2 = NULL;
        ctx->GetDevice(&d2);
        look = d2 != NULL ? fs_look(d2, g_e3On == 2 ? 1 : 0) : NULL;
        gi_release((IUnknown**)&d2);
        if (look == NULL)
        {
            return NULL;   // table missing (logged once): the game's own grade
        }
    }
    film_before_grade(ctx, e3);
    const int hal = e3 ? 0 : film_halation(ctx);
    float p[16] = { strength, g_filmExposure, g_filmFoxContrast, look != NULL ? (float)look->n : (float)kFilmLutN,
        (float)kFilmCubeMin, (float)(kFilmCubeMax - kFilmCubeMin), (float)kFilmTabN, g_filmTiming ? 1.0f : 0.0f,
        hal ? g_filmHalStrength : 0.0f, look != NULL ? 2.0f : (e3 ? 1.0f : 0.0f), look != NULL ? (float)look->display : 0.0f,
        g_filmHdrPeak, look != NULL ? (float)look->k : 0.0f, look != NULL ? look->bias : 0.0f, look != NULL ? look->lo : 0.0f,
        look != NULL ? look->range : 1.0f };
    ctx->UpdateSubresource(g_filmCb, 0, NULL, p, 0, 0);
    ctx->PSGetShaderResources(20, 4, t_filmOldSrv);
    ctx->PSGetConstantBuffers(12, 1, &t_filmOldCb);
    g_filmBoundLutSrv = look != NULL ? look->srv : g_filmLutSrv;
    ID3D11ShaderResourceView* srv[4] = { g_filmBoundLutSrv, g_filmTabSrv, g_filmStateSrv, hal ? g_filmHalSrv[0] : NULL };
    ctx->PSSetShaderResources(20, 4, srv);
    ctx->PSSetConstantBuffers(12, 1, &g_filmCb);
    t_filmPending = 1;
    t_filmCtx = ctx;
    t_filmGrainArmed = g_filmGrainOn && !e3;   // grain belongs to the film print
    t_filmGrainCtx = ctx;
    if (g_filmLogged == 0)
    {
        g_filmLogged = 1;
        log_core(look != NULL ? "mgsvcs_core: film: a filter system look bound at Fox's grade (first)" :
            "mgsvcs_core: film: print bound at Fox's grade (first)");
    }
    return g_filmPs;
}
