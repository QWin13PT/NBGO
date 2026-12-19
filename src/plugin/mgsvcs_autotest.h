// Automatic in-game test run (ADR-0069 amendment 4): the human plays; the plugin tests. Human 2026-10-26: "I dont want to
// test every single step - I want to run this in the most auto way possible".
//
// [autotest] enable = 1: the hotkey (Page Down) starts a run. With auto = 1 (off since 2026-10-30) runs also start by
// themselves once the 3D view has run for a while, and again each time the camera has moved far (a new place) or after
// `interval` minutes. A run:
//   1. photo mode on and its "Pause the game" (our Lua pause: the world stands still; the camera is held; the HUD hidden);
//   2. for each variant in `variants` (sun0 / sun1 / sun2: [rt_world] rt4_sun_apply 0 / 1 / 2; debug: the shadow debug view;
//      off: the ray tracing idle (as if rt4 = 0); norelief: sun0 with our 3D Terrain off; not1: sun0 without T1): set it live, wait `settle_ms` (the
//      denoiser's history), then grab `frames` frames 200 ms apart (a still world must give equal frames: any difference is
//      flicker) and note the ray tracing's status (scene counts, GPU ms);
//   3. the settings as they were, photo mode off.
// Frames are copied after Fox's final blit (before the HUD and our menus), read back on the immediate context without waiting,
// and written as PNG by a background thread into <game>/mgsvcs_autotest/<time>/ with report.txt. tools/autotest_report.py
// measures them (flicker per variant, what each variant changed against sun0). At most `max_runs` runs a session (disk).
// Input during a run: the photo camera moves with the keys as usual, so the run's frames may then differ (the report says).
#pragma once
#include <wincodec.h>
#include <string>
#include <vector>

// g_atEnable ([autotest] enable) is declared next to the rt4 switches in mgsvcs_core.cpp: the rt4 adapter reads it
static char g_atVariants[160] = "sun0,sun1,sun2,debug";   // [autotest] variants
static int g_atFrames = 6;               // [autotest] frames per variant
static int g_atSettleMs = 2500;          // [autotest] settle_ms
static int g_atIntervalMin = 10;         // [autotest] interval (minutes; 0 = only on a new place)
static float g_atMoveM = 250.0f;         // [autotest] new_place_m
static int g_atMaxRuns = 6;              // [autotest] max_runs
static int g_atHotkey = 0;               // [autotest] hotkey: start a run now
// [autotest] auto: 1 = also start runs by themselves (after 45 s of 3D, at a new place, every `interval` minutes); 0
// (default since 2026-10-30, human: "remove that function that takes a capture automatically") = only the hotkey. Kept,
// off. max_runs limits the automatic runs only: a run the human asks for always starts.
static int g_atAuto = 0;

enum { kAtIdle, kAtEnter, kAtSettle, kAtGrab, kAtLeave };
static int g_atState = kAtIdle;

static int at_busy(void)
{
    return g_atState != kAtIdle;
}
static DWORD g_atT0 = 0;                 // when the current state began
static DWORD g_at3dSince = 0;            // the 3D view has run since (0 = not now)
static DWORD g_atLastRunTick = 0;
static float g_atLastPos[3] = { 0, 0, 0 };
static int g_atRuns = 0;
static int g_atVar = 0;                  // the variant being measured
static int g_atShot = 0;                 // its frame (0..2)
static std::vector<std::string> g_atNames;
static std::string g_atDir;
static std::string g_atReport;
static std::string g_atSkipped;          // ray variants left out because [rt_world] rt4 = 0
static float g_atPrevPos[3] = { 0, 0, 0 };   // the last place a run took frames (a failed start puts it back)
static int g_atSavedApply = 0;
static int g_atSavedDebug = 0;
static int g_atSavedShadows = 1;
static int g_atSavedRelief = 0;
static int g_atSavedT1 = 0;
static int g_atSavedGi = 0;
static int g_atSavedGiRays = 2;
static int g_atSavedPcss = 0;
static int g_atSavedLights = 0;          // ADR-0069 am. 19: their ray-traced lamps (lamp0 / lamp1)
static int g_atSavedFog = 0;             // ADR-0069 am. 18: their volumetric fog (fog0 / fog1 / fogphys), and its look
static int g_atSavedFogLook = 0;
static int g_atSavedLensBlur = 0;        // photo lens variants (lens0 / lens24 / lens85 / lens200 / dof / blur)
static int g_atLensUsed = 0;
static int g_atSavedE3Int = 1;           // filters (flt0 / flt80 / flte3 / flte3h): E3 2013's intensity as the human left it
static int g_atSavedUltra = 0;           // ADR-0070 am. 21 (ultra0, ultra1): their path tracing with Ray Reconstruction
static int g_atSavedRefl[3] = {};        // ADR-0071 am. 3 (refl0-refl3): the add-on's reflections, sky in the rays, steady rays
static int g_atPaused = 0;              // the game's pause took (Lua) before the first variant
// ADR-0070 am. 18 (W3): the weather's light. wxc0 / wxc100 = the game's weather clear with our clouds at 0 / 100 %, wxcl = cloudy
// with the clouds as its weather makes them, wxcl0 = cloudy with none; a suffix _w1 / _w2 / _w12 turns W1 (the sky light through
// our clouds) / W2 (the clear sky's level) on for it. The weather, the cover override and both switches go back after the run.
static int g_atWxUsed = 0;
static int g_atSavedWeather = -1;
static float g_atSavedCover = -1.0f;
static float g_atSavedSkyLight = 0.0f;
static int g_atSavedExpV2 = 0;
static volatile LONG g_atHotkeyHit = 0;
// Bisection of our effects (2026-10-26: black terrain in some frames, gone with End = every effect off). A variant "x_<group>"
// turns that group off for its frames; "alloff" = End's whole list. The switches are snapshot at the run's start and put
// back for every variant (and at the end), so groups never stack.
static volatile int* const kAtSw[] = { &g_groundOn, &g_gRelief, &g_wrVisual,                                   // 0-2 ground
    &g_waterLive,                                                                                              // 3 water
    &g_sunLive, &g_shaftLive, &g_llsLive, &g_csLive, &g_rcLive, &g_svLive,                                     // 4-9 sun, shadows
    &g_aoLive, &g_giLive, &g_vxLive, &g_vxAoLive, &g_vxGiLive, &g_vxLightLive, &g_vxReflLive, &g_rtLive,       // 10-17 AO / GI
    &g_atmoOn, &g_atmoFogOn, &g_cloudsOn, &g_expEnable, &g_expFixed, &g_expHuman,                              // 18-23 air, eye
    &g_toneLive, &g_gradeLive, &g_smaaLive, &g_dlaaLive, &g_bloomLive, &g_filmOn, &g_e3On };                   // 24-30 post
static const int kAtSwN = (int)(sizeof(kAtSw) / sizeof(kAtSw[0]));
struct AtGroup
{
    const char* name;
    int first;
    int count;
};
static const AtGroup kAtGroups[] = { { "alloff", 0, kAtSwN }, { "x_ground", 0, 3 }, { "x_water", 3, 1 }, { "x_sun", 4, 6 },
    { "x_gi", 10, 8 }, { "x_air", 18, 6 }, { "x_post", 24, 7 } };
static int g_atSwSaved[sizeof(kAtSw) / sizeof(kAtSw[0])];
static volatile LONG g_atWantGrab = 0;   // 1: the next final blit copies the frame
// frames copied at the blit, waiting for their read-back (immediate context)
struct AtPending
{
    ID3D11Texture2D* staging;
    DXGI_FORMAT format;
    UINT w;
    UINT h;
    int frames;   // frame ends since the copy
    int space;    // the picture's colour space when copied: 1 SDR, 2 scRGB, 3 HDR10 PQ
    std::string path;
};
static SRWLOCK g_atLock = SRWLOCK_INIT;
static std::vector<AtPending> g_atPending;
static std::string g_atGrabPath;          // the path the next copy is for

struct AtPng
{
    std::vector<unsigned char> bgra;
    UINT w;
    UINT h;
    std::string path;
};

static DWORD WINAPI at_png_thread(LPVOID p)
{
    AtPng* job = (AtPng*)p;
    const HRESULT co = CoInitializeEx(NULL, COINIT_MULTITHREADED);
    IWICImagingFactory* f = NULL;
    IWICStream* s = NULL;
    IWICBitmapEncoder* e = NULL;
    IWICBitmapFrameEncode* fr = NULL;
    int ok = 0;
    std::wstring wpath(job->path.begin(), job->path.end());
    if (SUCCEEDED(CoCreateInstance(CLSID_WICImagingFactory, NULL, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&f))) &&
        SUCCEEDED(f->CreateStream(&s)) && SUCCEEDED(s->InitializeFromFilename(wpath.c_str(), GENERIC_WRITE)) &&
        SUCCEEDED(f->CreateEncoder(GUID_ContainerFormatPng, NULL, &e)) && SUCCEEDED(e->Initialize(s, WICBitmapEncoderNoCache)) &&
        SUCCEEDED(e->CreateNewFrame(&fr, NULL)) && SUCCEEDED(fr->Initialize(NULL)) && SUCCEEDED(fr->SetSize(job->w, job->h)))
    {
        WICPixelFormatGUID pf = GUID_WICPixelFormat32bppBGRA;
        ok = SUCCEEDED(fr->SetPixelFormat(&pf)) && IsEqualGUID(pf, GUID_WICPixelFormat32bppBGRA) &&
            SUCCEEDED(fr->WritePixels(job->h, job->w * 4, (UINT)job->bgra.size(), job->bgra.data())) && SUCCEEDED(fr->Commit()) &&
            SUCCEEDED(e->Commit());
    }
    if (fr != NULL)
    {
        fr->Release();
    }
    if (e != NULL)
    {
        e->Release();
    }
    if (s != NULL)
    {
        s->Release();
    }
    if (f != NULL)
    {
        f->Release();
    }
    if (SUCCEEDED(co))
    {
        CoUninitialize();
    }
    if (!ok)
    {
        char line[400];
        _snprintf_s(line, sizeof(line), _TRUNCATE, "mgsvcs_core: autotest: could not write %s", job->path.c_str());
        log_core(line);
    }
    delete job;
    return 0;
}

// INI [autotest] (the core's parser hands each key line here)
static void autotest_ini_line(const char* line, const char* value)
{
    if (strstr(line, "variants"))
    {
        size_t n = 0;
        while (*value == ' ' || *value == '\t')
        {
            ++value;
        }
        while (value[n] != 0 && value[n] != ';' && value[n] != '\r' && value[n] != '\n' && n + 1 < sizeof(g_atVariants))
        {
            g_atVariants[n] = value[n];
            ++n;
        }
        g_atVariants[n] = 0;
    }
    else if (strstr(line, "frames"))
    {
        const int v = atoi(value);
        g_atFrames = v < 2 ? 2 : (v > 12 ? 12 : v);
    }
    else if (strstr(line, "settle_ms"))
    {
        const int v = atoi(value);
        g_atSettleMs = v < 500 ? 500 : (v > 20000 ? 20000 : v);
    }
    else if (strstr(line, "interval"))
    {
        const int v = atoi(value);
        g_atIntervalMin = v < 0 ? 0 : (v > 120 ? 120 : v);
    }
    else if (strstr(line, "new_place_m"))
    {
        const float v = (float)atof(value);
        g_atMoveM = v < 20.0f ? 20.0f : (v > 5000.0f ? 5000.0f : v);
    }
    else if (strstr(line, "max_runs"))
    {
        const int v = atoi(value);
        g_atMaxRuns = v < 1 ? 1 : (v > 50 ? 50 : v);
    }
    else if (strstr(line, "hotkey"))
    {
        g_atHotkey = parse_hotkey(value);
    }
    else if (strstr(line, "auto"))
    {
        g_atAuto = atoi(value) != 0;
    }
    else if (strstr(line, "enable"))
    {
        g_atEnable = atoi(value) != 0;
    }
}

// GPU time per frame (2026-10-26, human: compare "what's more realistic / better performance"): timestamps at each frame
// end on the immediate context, the interval between two frame ends, read back a few frames later without waiting. With the
// world paused and the GPU the limit, that interval is the frame's GPU cost; averaged over each variant's grabbed frames.
struct AtGpuQ
{
    ID3D11Query* dj;
    ID3D11Query* t0;
    ID3D11Query* t1;
    int state;   // 0 free, 1 open (t0 issued), 2 closed (waiting for the data)
    int tag;     // the variant it belongs to (-1: none)
};
static AtGpuQ g_atGpu[6] = {};
static int g_atGpuOpen = -1;
static double g_atGpuSum = 0.0;
static int g_atGpuN = 0;
static int g_atGpuTag = -1;   // the variant whose frames are being timed now

static void at_gpu_tick(ID3D11DeviceContext* ic)
{
    for (int i = 0; i < 6; ++i)
    {
        AtGpuQ& q = g_atGpu[i];
        if (q.state != 2)
        {
            continue;
        }
        D3D11_QUERY_DATA_TIMESTAMP_DISJOINT dd = {};
        UINT64 a = 0, b = 0;
        if (ic->GetData(q.dj, &dd, sizeof(dd), D3D11_ASYNC_GETDATA_DONOTFLUSH) == S_OK &&
            ic->GetData(q.t0, &a, sizeof(a), D3D11_ASYNC_GETDATA_DONOTFLUSH) == S_OK &&
            ic->GetData(q.t1, &b, sizeof(b), D3D11_ASYNC_GETDATA_DONOTFLUSH) == S_OK)
        {
            if (!dd.Disjoint && dd.Frequency != 0 && b >= a && q.tag >= 0 && q.tag == g_atGpuTag)
            {
                g_atGpuSum += (double)(b - a) / (double)dd.Frequency * 1000.0;
                ++g_atGpuN;
            }
            q.state = 0;
        }
    }
    if (g_atGpuOpen >= 0)
    {
        ic->End(g_atGpu[g_atGpuOpen].t1);
        ic->End(g_atGpu[g_atGpuOpen].dj);
        g_atGpu[g_atGpuOpen].state = 2;
        g_atGpuOpen = -1;
    }
    for (int i = 0; i < 6; ++i)
    {
        AtGpuQ& q = g_atGpu[i];
        if (q.state != 0)
        {
            continue;
        }
        if (q.dj == NULL)
        {
            ID3D11Device* dev = NULL;
            ic->GetDevice(&dev);
            if (dev == NULL)
            {
                return;
            }
            D3D11_QUERY_DESC qd = { D3D11_QUERY_TIMESTAMP_DISJOINT, 0 };
            dev->CreateQuery(&qd, &q.dj);
            qd.Query = D3D11_QUERY_TIMESTAMP;
            dev->CreateQuery(&qd, &q.t0);
            dev->CreateQuery(&qd, &q.t1);
            dev->Release();
            if (q.dj == NULL || q.t0 == NULL || q.t1 == NULL)
            {
                return;
            }
        }
        ic->Begin(q.dj);
        ic->End(q.t0);
        q.state = 1;
        q.tag = g_atGpuTag;
        g_atGpuOpen = i;
        break;
    }
}

static void at_append(const char* text)
{
    g_atReport += text;
    g_atReport += "\n";
}

static void at_write_report(void)
{
    FILE* f = NULL;
    const std::string path = g_atDir + "\\report.txt";
    if (fopen_s(&f, path.c_str(), "wb") == 0 && f != NULL)
    {
        fwrite(g_atReport.data(), 1, g_atReport.size(), f);
        fclose(f);
    }
}

static void at_parse_variants(void)
{
    g_atNames.clear();
    std::string cur;
    for (const char* c = g_atVariants;; ++c)
    {
        if (*c == ',' || *c == ' ' || *c == ';' || *c == 0)
        {
            // variants that only differ through the rays: with rt4 = 0 they would match sun0 (run 20261026_210637 did)
            const int rays = cur == "sun1" || cur == "sun2" || cur == "debug" || cur == "nohooks" || cur == "nofeed" || cur.rfind("gi", 0) == 0 || cur == "nogi";
            // am. 18: their fog's variants need it armed at start-up ([phantom_fx] volumetric_fog = 1)
            const int fog = cur == "fog0" || cur == "fog1" || cur == "fogphys";
            // am. 19: their lamps off / on (flicker in a still frame = the lamps flashing); they need the rays
            const int lamp = cur == "lamp0" || cur == "lamp1";
            if ((rays && !g_rt4On) || (fog && !g_pfxFogArmed) || (lamp && !g_rt4On))
            {
                g_atSkipped += (g_atSkipped.empty() ? "" : ",") + cur;
            }
            else if (fog || lamp || cur == "flt0" || cur == "flt80" || cur == "flte3" || cur == "flte3h" || cur == "fltd" ||
                cur == "fltdh" ||
                // 2026-10-31: these were applied below but never let through here, so a list of only them was "empty"
                cur == "ultra0" || cur == "ultra1" ||
                cur == "refl0" || cur == "refl1" || cur == "refl2" || cur == "refl3" || cur == "lens0" || cur == "lens24" ||
                cur == "lens85" || cur == "lens200" || cur == "dof" || cur == "blur" || cur.rfind("wxc", 0) == 0)
            {
                g_atNames.push_back(cur);
            }
            else if (cur == "sun0" || cur == "sun1" || cur == "sun2" || cur == "debug" || cur == "off" || cur == "norelief" || cur == "not1" || cur == "alloff" || cur.rfind("x_", 0) == 0 || cur.rfind("only_", 0) == 0 || cur == "nohooks" || cur == "nofeed" || cur == "bare" || cur == "gi" || cur == "nogi" || cur == "gi_sun1" || cur == "gi_r1" || cur == "gi_r4" || cur == "pcss_ours" || cur == "pcss_pfx")
            {
                g_atNames.push_back(cur);
            }
            else if (cur == "refl0" || cur == "refl1" || cur == "refl2" || cur == "refl3" || cur == "lens0" || cur == "lens24" ||
                cur == "lens85" || cur == "lens200" || cur == "dof" || cur == "blur" || cur.rfind("wxc", 0) == 0)
            {
                // 2026-10-31: the reflections' (ADR-0071 am. 3), the photo lens' and the weather light's (ADR-0070 am. 18) variants
                // were missing here, so a list of only them parsed empty ("hotkey ignored: [autotest] variants is empty")
                g_atNames.push_back(cur);
            }
            cur.clear();
            if (*c == 0 || *c == ';')
            {
                break;
            }
        }
        else if (*c != '\r' && *c != '\n' && *c != '\t')
        {
            cur += *c;
        }
    }
}

static int at_set_weather(int id)
{
    unsigned char* w = ph_struct(kPhWeatherSite, kPhWeatherBlend + 4);
    if (w == NULL)
    {
        return 0;
    }
    int* ids = (int*)(w + kPhWeather);
    ids[0] = id;   // as photo mode's Weather list: current, requested, next, all the same: no fade
    ids[2] = id;
    ids[1] = id;
    return 1;
}

static int at_weather_variant(const std::string& v)
{
    return v.rfind("wxc", 0) == 0;
}

static void at_apply_variant(const std::string& v)
{
    for (int i = 0; i < kAtSwN; ++i)
    {
        *kAtSw[i] = g_atSwSaved[i];
    }
    // only_<group>: every switch of End's list off but that group's (as the human left them)
    if (v.rfind("only_", 0) == 0)
    {
        const std::string g = "x_" + v.substr(5);
        for (int i = 0; i < kAtSwN; ++i)
        {
            *kAtSw[i] = 0;
        }
        for (size_t gi = 0; gi < sizeof(kAtGroups) / sizeof(kAtGroups[0]); ++gi)
        {
            if (g == kAtGroups[gi].name)
            {
                for (int i = kAtGroups[gi].first; i < kAtGroups[gi].first + kAtGroups[gi].count; ++i)
                {
                    *kAtSw[i] = g_atSwSaved[i];
                }
            }
        }
    }
    for (size_t gi = 0; gi < sizeof(kAtGroups) / sizeof(kAtGroups[0]); ++gi)
    {
        if (v == kAtGroups[gi].name)
        {
            for (int i = kAtGroups[gi].first; i < kAtGroups[gi].first + kAtGroups[gi].count; ++i)
            {
                *kAtSw[i] = 0;
            }
        }
    }
    g_rt4SunApply = v == "sun1" || v == "gi_sun1" ? 1 : (v == "sun2" ? 2 : 0);   // debug: the tint over the game's own shadows
    // L4: gi = the ray-traced GI on (our GI / AO step aside, rt4_gi_exclusive), nogi = off; gi_sun1 = GI + ray-traced sun
    g_rt4Gi = (v == "gi" || v == "gi_sun1" || v == "gi_r1" || v == "gi_r4") ? 1 : (v == "nogi" ? 0 : g_atSavedGi);
    g_rt4GiRays = v == "gi_r1" ? 1 : (v == "gi_r4" ? 4 : g_atSavedGiRays);   // the light's rays per light pixel
    // am. 12: the soft sun shadows side by side in our sun pass (rt4 sun off): ours, Phantom FX's; sun1 (the rays at the real
    // sun size) is the reference for realism
    g_sunPcss = v == "pcss_pfx" ? 1 : (v == "pcss_ours" ? 0 : g_atSavedPcss);
    if ((v == "pcss_ours" || v == "pcss_pfx") && sun_armed())
    {
        g_sunLive = 1;
    }
    if (v == "alloff")
    {
        g_rt4Gi = 0;   // as End: the ray-traced GI and sun off too
    }
    if (g_rt4SunApply > 0 && sun_armed())
    {
        g_sunLive = 1;   // the rays shade through our sun pass (restored with the snapshot after the run)
    }
    g_rt4Debug = v == "debug" ? 1 : 0;
    g_rt4Shadows = v == "off" ? 0 : g_atSavedShadows;           // off: no rays, no scene snapshot (their present() idles)
    if (v == "norelief")
    {
        g_gRelief = 0;                                          // ADR-0054 3D Terrain, live
    }
    g_svtTerrain = v == "not1" ? 0 : g_atSavedT1;               // ADR-0056 T1 terrain sun visibility, live
    g_rt4Lights = v == "lamp0" ? 0 : (v == "lamp1" ? 1 : g_atSavedLights);   // am. 19, after End's list (it holds the lamps)
    // ADR-0071 am. 3 (2026-10-30): the reflections' noise. refl0 = the game's sky reflection, refl1 = ray traced as before,
    // refl2 = + the sky in the rays, refl3 = + steadier rays; other variants keep what the human left (sent to the add-on
    // within 250 ms, inside settle_ms)
    nl_refl_set(3, v == "ultra1" ? 1 : (v == "ultra0" ? 0 : g_atSavedUltra));   // ADR-0070 am. 21, sent the same way
    if (v == "refl0" || v == "refl1" || v == "refl2" || v == "refl3")
    {
        g_nl.rtReflections = v == "refl0" ? 0 : 1;
        g_nl.reflSky = (v == "refl2" || v == "refl3") ? 1 : 0;
        g_nl.reflSteady = v == "refl3" ? 1 : 0;
    }
    else
    {
        g_nl.rtReflections = g_atSavedRefl[0];
        g_nl.reflSky = g_atSavedRefl[1];
        g_nl.reflSteady = g_atSavedRefl[2];
    }
    // filters under the new lighting (2026-10-28): the game's grade, 80s MOVIE, E3 2013 / MGS DELTA (ADR-0073) at the
    // human's intensity / at HIGH; other variants keep the filter the human left on (restored above with End's list)
    const bool delta = v == "fltd" || v == "fltdh";
    if (v == "flt0" || v == "flt80" || v == "flte3" || v == "flte3h" || delta)
    {
        g_filmOn = v == "flt80" ? 1 : 0;
        g_e3On = (v == "flte3" || v == "flte3h") ? 1 : (delta ? 2 : 0);
    }
    g_e3Intensity = (v == "flte3h" || v == "fltdh") ? 2 : g_atSavedE3Int;
    // photo lens (2026-10-29, Focal length and DOF dead under the lighting add-on): lens0 = the view photo mode opened with,
    // lens24 / lens85 / lens200 = Focal length, dof = 85 mm with our DOF values (focus 3 m, f/1.4), blur = that through our
    // lens blur. Their report lines carry the lens status (ph_lens_status): did the view follow, does the game run our sites.
    if (v == "lens0" || v == "lens24" || v == "lens85" || v == "lens200" || v == "dof" || v == "blur")
    {
        const float mm = v == "lens24" ? 24.0f : (v == "lens85" || v == "dof" || v == "blur" ? 85.0f : (v == "lens200" ? 200.0f : 0.0f));
        photo_test_lens(mm, v == "dof" || v == "blur", 3.0f, 1.4f, v == "blur", g_atSavedLensBlur);
        g_atLensUsed = 1;
    }
    else if (g_atLensUsed)
    {
        photo_test_lens(0.0f, 0, 0.0f, 0.0f, 0, g_atSavedLensBlur);
    }
    if (g_atLensUsed)
    {
        char reset[700];
        ph_lens_status(reset, sizeof(reset));   // the variant's line counts from here
    }
    if (g_pfxFogArmed)
    {
        // am. 18: their volumetric fog off / on in the game's colours / on in the physical look; other variants as the human left it
        g_pfxFog = v == "fog0" ? 0 : ((v == "fog1" || v == "fogphys") ? 1 : g_atSavedFog);
        g_pfxFogLook = v == "fogphys" ? 1 : (v == "fog1" ? 0 : g_atSavedFogLook);
        pfx_atmo_options();
    }
    // ADR-0070 am. 18 (W3): the weather's light (wxc0, wxc100, wxcl, wxcl0, + _w1 / _w2 / _w12); other variants as the human left it
    if (at_weather_variant(v))
    {
        const size_t us = v.find('_');
        const std::string base = v.substr(0, us);
        const std::string sw = us == std::string::npos ? "" : v.substr(us + 1);
        at_set_weather(base.rfind("wxcl", 0) == 0 ? 1 : 0);
        g_cloudsCoverTest = base == "wxc0" || base == "wxcl0" ? 0.0f : (base == "wxc100" ? 1.0f : -1.0f);
        g_cloudsSkyLight = sw.find('1') != std::string::npos ? 1.0f : 0.0f;
        g_cloudsExposureV2 = sw.find('2') != std::string::npos ? 1 : 0;
        g_cloudsShadowDebug = sw.find("dbg") != std::string::npos ? 1 : 0;   // am. 20: the sun x our clouds' shadow only
        g_atWxUsed = 1;
    }
    else if (g_atWxUsed)
    {
        if (g_atSavedWeather >= 0)
        {
            at_set_weather(g_atSavedWeather);
        }
        g_cloudsCoverTest = g_atSavedCover;
        g_cloudsSkyLight = g_atSavedSkyLight;
        g_cloudsExposureV2 = g_atSavedExpV2;
        g_cloudsShadowDebug = 0;
    }
    // am. 9: the Phantom FX integration's always-on parts (only with rt4 = 1): its MinHook patches, our per-draw feed
    if (g_rt4On)
    {
        const int hooks = !(v == "nohooks" || v == "bare");
        static int s_hooks = 1;
        if (hooks != s_hooks)
        {
            pfxb::set_hooks_enabled(hooks);
            s_hooks = hooks;
        }
        g_rt4Feed = (v == "nofeed" || v == "bare") ? 0 : 1;
    }
    rt4_configure();
}

static int at_camera_pos(float* out)
{
    const unsigned char* cam = ph_struct(kPhCamera, kPhCamPos + 12);
    if (cam == NULL)
    {
        return 0;
    }
    memcpy(out, cam + kPhCamPos, 12);
    return out[0] == out[0] && out[1] == out[1] && out[2] == out[2];
}

static int g_atFromPresent = 0;          // companion mode: at_tick runs from companion_present only
static int g_atFormatLogged = 0;

// 1 = the monitor showing the game has Windows HDR on (HDR10), as the lighting add-on decides its output (hdr.cpp): the
// output of the device's adapter that holds the game's window, its colour space PQ / BT.2020.
static int at_display_hdr(ID3D11Device* dev)
{
    HMONITOR mon = MonitorFromWindow(GetForegroundWindow(), MONITOR_DEFAULTTOPRIMARY);
    IDXGIDevice* dxgi = NULL;
    IDXGIAdapter* adapter = NULL;
    int hdr = 0;
    if (dev != NULL && SUCCEEDED(dev->QueryInterface(__uuidof(IDXGIDevice), (void**)&dxgi)) && dxgi != NULL &&
        SUCCEEDED(dxgi->GetAdapter(&adapter)) && adapter != NULL)
    {
        IDXGIOutput* out = NULL;
        for (UINT i = 0; adapter->EnumOutputs(i, &out) != DXGI_ERROR_NOT_FOUND; ++i)
        {
            IDXGIOutput6* out6 = NULL;
            DXGI_OUTPUT_DESC1 d = {};
            if (out != NULL && SUCCEEDED(out->QueryInterface(__uuidof(IDXGIOutput6), (void**)&out6)) && out6 != NULL &&
                SUCCEEDED(out6->GetDesc1(&d)) && d.Monitor == mon)
            {
                hdr = d.ColorSpace == DXGI_COLOR_SPACE_RGB_FULL_G2084_NONE_P2020;
            }
            gi_release((IUnknown**)&out6);
            gi_release((IUnknown**)&out);
        }
    }
    gi_release((IUnknown**)&adapter);
    gi_release((IUnknown**)&dxgi);
    return hdr;
}

// Copy `tex` (the frame) to a staging copy, read back a few frames later.
static void at_grab(ID3D11DeviceContext* ctx, ID3D11Texture2D* tex)
{
    D3D11_TEXTURE2D_DESC d = {};
    tex->GetDesc(&d);
    if (d.SampleDesc.Count != 1 || d.ArraySize != 1)
    {
        tex->Release();
        return;
    }
    // 2026-10-28 (human: "I took that with hdr off. You need to detect the hdr when the photo is taken"): the format alone does
    // not say it (the lighting add-on keeps a 10-bit swap chain with the display's HDR off); the display's colour space does.
    // 3 = HDR10 (PQ), 2 = scRGB (FP16), 1 = SDR.
    int space = 1;
    if (d.Format == DXGI_FORMAT_R16G16B16A16_FLOAT)
    {
        space = 2;
    }
    else if (d.Format == DXGI_FORMAT_R10G10B10A2_UNORM)
    {
        ID3D11Device* hd = NULL;
        ctx->GetDevice(&hd);
        space = at_display_hdr(hd) ? 3 : 1;
        gi_release((IUnknown**)&hd);
    }
    if (!g_atFormatLogged)
    {
        g_atFormatLogged = 1;
        char line[200];
        _snprintf_s(line, sizeof(line), _TRUNCATE, "frames copied from %s, %ux%u, format %d, %s",
            g_companion ? "the shown picture (companion mode)" : "the game's final blit", d.Width, d.Height, (int)d.Format,
            space == 3 ? "HDR10 (saved as an SDR preview, 203 nits = white)" : (space == 2 ? "scRGB HDR (saved as an SDR preview, 203 nits = white)" : "SDR"));
        at_append(line);
    }
    D3D11_TEXTURE2D_DESC sd = d;
    sd.MipLevels = 1;
    sd.Usage = D3D11_USAGE_STAGING;
    sd.BindFlags = 0;
    sd.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    sd.MiscFlags = 0;
    ID3D11Device* dev = NULL;
    ctx->GetDevice(&dev);
    ID3D11Texture2D* staging = NULL;
    if (dev != NULL && SUCCEEDED(dev->CreateTexture2D(&sd, NULL, &staging)) && staging != NULL)
    {
        ctx->CopySubresourceRegion(staging, 0, 0, 0, 0, tex, 0, NULL);
        AtPending p;
        p.staging = staging;
        p.format = d.Format;
        p.w = d.Width;
        p.h = d.Height;
        p.frames = 0;
        p.space = space;
        AcquireSRWLockExclusive(&g_atLock);
        p.path = g_atGrabPath;
        g_atPending.push_back(p);
        ReleaseSRWLockExclusive(&g_atLock);
    }
    gi_release((IUnknown**)&dev);
}

// Right after Fox's final blit, on its context: copy the frame when one is wanted. In companion mode the lighting add-on
// builds the shown picture after this pass (upscaler, HDR), so the copy is taken at companion_present instead.
static void at_after_blit(ID3D11DeviceContext* ctx)
{
    if (!g_atEnable || g_companion || InterlockedCompareExchange(&g_atWantGrab, 0, 1) != 1)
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
    ID3D11Texture2D* tex = NULL;
    if (res == NULL || FAILED(res->QueryInterface(__uuidof(ID3D11Texture2D), (void**)&tex)) || tex == NULL)
    {
        gi_release((IUnknown**)&res);
        return;
    }
    res->Release();
    at_grab(ctx, tex);
    tex->Release();
}

static void at_tick(ID3D11DeviceContext* ctx, int in3d);

// ADR-0070 companion mode (2026-10-28: the filter run never started): under the lighting add-on the frame end of the rt4
// adapter never comes (ExecuteCommandList's immediate part does not run), so the test ticks at ReShade's present on the
// native immediate context, and copies the back buffer there, before our menu and photo panel are drawn on it.
static void at_present(ID3D11DeviceContext* ctx, ID3D11Resource* backBuffer)
{
    if (!g_atEnable)
    {
        return;
    }
    g_atFromPresent = 1;
    at_tick(ctx, 1);
    g_atFromPresent = 0;
    if (backBuffer == NULL || InterlockedCompareExchange(&g_atWantGrab, 0, 1) != 1)
    {
        return;
    }
    ID3D11Texture2D* tex = NULL;
    if (SUCCEEDED(backBuffer->QueryInterface(__uuidof(ID3D11Texture2D), (void**)&tex)) && tex != NULL)
    {
        at_grab(ctx, tex);
        tex->Release();
    }
}

static float at_srgb_encode(float v)
{
    v = v < 0.0f ? 0.0f : (v > 1.0f ? 1.0f : v);
    return v <= 0.0031308f ? v * 12.92f : 1.055f * powf(v, 1.0f / 2.4f) - 0.055f;
}

static float at_half(unsigned short h)
{
    const unsigned int s = (h & 0x8000u) << 16, e = (h >> 10) & 0x1Fu, m = h & 0x3FFu;
    unsigned int f;
    if (e == 0)
    {
        return (s ? -1.0f : 1.0f) * (float)m * (1.0f / 16777216.0f);   // subnormal: m * 2^-24
    }
    f = e == 31 ? (s | 0x7F800000u | (m << 13)) : (s | ((e + 112u) << 23) | (m << 13));
    float out;
    memcpy(&out, &f, 4);
    return out;
}

// One HDR pixel -> linear BT.709, 203 nits = 1.0. FP16 = scRGB (1.0 = 80 nits); 10-bit = HDR10 (PQ, BT.2020 primaries).
static void at_hdr_pixel(const unsigned char* row, UINT x, int fp16, float* c)
{
    if (fp16)
    {
        const unsigned short* h = (const unsigned short*)row + 4 * x;
        for (int k = 0; k < 3; ++k)
        {
            c[k] = at_half(h[k]) * (80.0f / 203.0f);
        }
        return;
    }
    unsigned int v;
    memcpy(&v, row + 4 * x, 4);
    float r[3];
    for (int k = 0; k < 3; ++k)
    {
        const float e = powf((float)((v >> (10 * k)) & 0x3FFu) / 1023.0f, 1.0f / 78.84375f);
        const float n = (e - 0.8359375f) > 0.0f ? (e - 0.8359375f) / (18.8515625f - 18.6875f * e) : 0.0f;
        r[k] = powf(n, 1.0f / 0.1593017578125f) * (10000.0f / 203.0f);
    }
    c[0] = 1.6605f * r[0] - 0.5876f * r[1] - 0.0728f * r[2];   // BT.2020 -> BT.709
    c[1] = -0.1246f * r[0] + 1.1329f * r[1] - 0.0083f * r[2];
    c[2] = -0.0182f * r[0] - 0.1006f * r[1] + 1.1187f * r[2];
}

// Immediate context, at the frame's end: read back copies that are a few frames old (never waiting), hand them to the writer.
static void at_readback(ID3D11DeviceContext* ctx)
{
    fd_readback(ctx);   // ADR-0073 S0: the grade's inputs
    AcquireSRWLockExclusive(&g_atLock);
    for (size_t i = 0; i < g_atPending.size();)
    {
        AtPending& p = g_atPending[i];
        if (++p.frames < 3)
        {
            ++i;
            continue;
        }
        D3D11_MAPPED_SUBRESOURCE m = {};
        const HRESULT hr = ctx->Map(p.staging, 0, D3D11_MAP_READ, D3D11_MAP_FLAG_DO_NOT_WAIT, &m);
        if (hr == DXGI_ERROR_WAS_STILL_DRAWING && p.frames < 120)
        {
            ++i;
            continue;
        }
        const int rgba = p.format == DXGI_FORMAT_R8G8B8A8_UNORM || p.format == DXGI_FORMAT_R8G8B8A8_UNORM_SRGB ||
            p.format == DXGI_FORMAT_R8G8B8A8_TYPELESS;
        const int bgra = p.format == DXGI_FORMAT_B8G8R8A8_UNORM || p.format == DXGI_FORMAT_B8G8R8A8_UNORM_SRGB ||
            p.format == DXGI_FORMAT_B8G8R8A8_TYPELESS;
        // HDR pictures (companion mode with the display's HDR on): an SDR preview, 203 nits (BT.2408 reference white) = 1.0,
        // sRGB-encoded. A 10-bit SDR picture: its 10-bit sRGB values to 8 bits.
        const int fp16 = p.format == DXGI_FORMAT_R16G16B16A16_FLOAT;
        const int ten = p.format == DXGI_FORMAT_R10G10B10A2_UNORM;
        const int pq = ten && p.space == 3;
        const int sdr10 = ten && !pq;
        if (SUCCEEDED(hr) && (rgba || bgra || fp16 || ten))
        {
            AtPng* job = new AtPng();
            job->w = p.w;
            job->h = p.h;
            job->path = p.path;
            job->bgra.resize((size_t)p.w * p.h * 4);
            for (UINT y = 0; y < p.h; ++y)
            {
                const unsigned char* src = (const unsigned char*)m.pData + (size_t)y * m.RowPitch;
                unsigned char* dst = job->bgra.data() + (size_t)y * p.w * 4;
                for (UINT x = 0; x < p.w; ++x)
                {
                    if (sdr10)
                    {
                        unsigned int v;
                        memcpy(&v, src + 4 * x, 4);
                        for (int k = 0; k < 3; ++k)
                        {
                            dst[4 * x + 2 - k] = (unsigned char)((((v >> (10 * k)) & 0x3FFu) * 255u + 511u) / 1023u);
                        }
                        dst[4 * x + 3] = 255;
                        continue;
                    }
                    if (fp16 || pq)
                    {
                        float c[3];
                        at_hdr_pixel(src, x, fp16, c);
                        for (int k = 0; k < 3; ++k)
                        {
                            dst[4 * x + 2 - k] = (unsigned char)(at_srgb_encode(c[k]) * 255.0f + 0.5f);
                        }
                        dst[4 * x + 3] = 255;
                        continue;
                    }
                    dst[4 * x + 0] = rgba ? src[4 * x + 2] : src[4 * x + 0];
                    dst[4 * x + 1] = src[4 * x + 1];
                    dst[4 * x + 2] = rgba ? src[4 * x + 0] : src[4 * x + 2];
                    dst[4 * x + 3] = 255;
                }
            }
            HANDLE th = CreateThread(NULL, 0, at_png_thread, job, 0, NULL);
            if (th != NULL)
            {
                CloseHandle(th);
            }
            else
            {
                delete job;
            }
        }
        else if (SUCCEEDED(hr) || hr != DXGI_ERROR_WAS_STILL_DRAWING)
        {
            char line[200];
            _snprintf_s(line, sizeof(line), _TRUNCATE, "mgsvcs_core: autotest: frame not saved (format %d, hr 0x%08lx)",
                (int)p.format, (unsigned long)hr);
            log_core(line);
        }
        if (SUCCEEDED(hr))
        {
            ctx->Unmap(p.staging, 0);
        }
        p.staging->Release();
        g_atPending.erase(g_atPending.begin() + (ptrdiff_t)i);
    }
    ReleaseSRWLockExclusive(&g_atLock);
}

static void at_start_run(void)
{
    SYSTEMTIME t;
    GetLocalTime(&t);
    char stamp[64];
    _snprintf_s(stamp, sizeof(stamp), _TRUNCATE, "%04d%02d%02d_%02d%02d%02d", t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute, t.wSecond);
    CreateDirectoryA("mgsvcs_autotest", NULL);
    g_atDir = std::string("mgsvcs_autotest\\") + stamp;
    CreateDirectoryA(g_atDir.c_str(), NULL);
    g_atReport.clear();
    float pos[3] = { 0, 0, 0 };
    at_camera_pos(pos);
    char line[300];
    _snprintf_s(line, sizeof(line), _TRUNCATE, "run %s | camera at (%.1f %.1f %.1f) | variants %s | settle %d ms", stamp, (double)pos[0],
        (double)pos[1], (double)pos[2], g_atVariants, g_atSettleMs);
    at_append(line);
    if (!g_atSkipped.empty())
    {
        at_append(("ray tracing off ([rt_world] rt4 = 0): left out " + g_atSkipped + " (they need the rays)").c_str());
    }
    g_atSavedApply = g_rt4SunApply;
    g_atSavedDebug = g_rt4Debug;
    g_atSavedShadows = g_rt4Shadows;
    g_atSavedRelief = g_gRelief;
    g_atSavedT1 = g_svtTerrain;
    g_atSavedGi = g_rt4Gi;
    g_atSavedGiRays = g_rt4GiRays;
    g_atSavedPcss = g_sunPcss;
    g_atSavedLights = g_rt4Lights;
    g_atSavedFog = g_pfxFog;
    g_atSavedFogLook = g_pfxFogLook;
    g_atSavedE3Int = g_e3Intensity;
    g_atSavedUltra = nl_refl(3);
    g_atSavedRefl[0] = g_nl.rtReflections;
    g_atSavedRefl[1] = g_nl.reflSky;
    g_atSavedRefl[2] = g_nl.reflSteady;
    {
        const unsigned char* w = ph_struct(kPhWeatherSite, kPhWeatherBlend + 4);
        const int* ids = w != NULL ? (const int*)(w + kPhWeather) : NULL;
        g_atSavedWeather = ids != NULL && ids[0] >= 0 && ids[0] < 6 ? ids[0] : -1;
    }
    g_atSavedCover = g_cloudsCoverTest;
    g_atSavedSkyLight = g_cloudsSkyLight;
    g_atSavedExpV2 = g_cloudsExposureV2;
    g_atWxUsed = 0;
    for (int i = 0; i < kAtSwN; ++i)
    {
        g_atSwSaved[i] = *kAtSw[i];
    }
    fd_request(g_atDir);   // ADR-0073 S0: the grade's inputs of this place, for the filter bake and gates
    g_atSavedLensBlur = g_phLensBlur;
    g_atLensUsed = 0;
    g_phTestBaseMm = 0.0f;
    g_phStatusQuiet = 1;
    g_atFormatLogged = 0;  // each run's report says how its frames were decoded (HDR can be switched between runs)
    g_atPaused = 0;
    g_atVar = 0;
    g_atShot = 0;
    ++g_atRuns;
    g_atLastRunTick = GetTickCount();
    memcpy(g_atPrevPos, g_atLastPos, sizeof(pos));
    memcpy(g_atLastPos, pos, sizeof(pos));
    g_photoWanted = 1;   // photo mode: the Lua pause, the camera held
    g_atState = kAtEnter;
    g_atT0 = GetTickCount();
    log_core((std::string("mgsvcs_core: autotest: run started (") + g_atDir + ")").c_str());
}

static void at_finish_run(const char* why)
{
    at_apply_variant("sun0");   // hooks back on, feed back on (am. 9), then the saved settings below
    g_rt4SunApply = g_atSavedApply;
    g_rt4Debug = g_atSavedDebug;
    g_rt4Shadows = g_atSavedShadows;
    g_gRelief = g_atSavedRelief;
    g_svtTerrain = g_atSavedT1;
    g_rt4Gi = g_atSavedGi;
    g_rt4GiRays = g_atSavedGiRays;
    g_sunPcss = g_atSavedPcss;
    g_pfxFog = g_atSavedFog;
    g_pfxFogLook = g_atSavedFogLook;
    pfx_atmo_options();
    for (int i = 0; i < kAtSwN; ++i)
    {
        *kAtSw[i] = g_atSwSaved[i];
    }
    g_rt4Lights = g_atSavedLights;
    rt4_configure();
    nl_refl_set(3, g_atSavedUltra);
    g_nl.rtReflections = g_atSavedRefl[0];
    g_nl.reflSky = g_atSavedRefl[1];
    g_nl.reflSteady = g_atSavedRefl[2];
    g_phLensBlur = g_atSavedLensBlur;
    if (g_atWxUsed)
    {
        if (g_atSavedWeather >= 0)
        {
            at_set_weather(g_atSavedWeather);
        }
        g_cloudsCoverTest = g_atSavedCover;
        g_cloudsSkyLight = g_atSavedSkyLight;
        g_cloudsExposureV2 = g_atSavedExpV2;
        g_cloudsShadowDebug = 0;
        g_atWxUsed = 0;
    }
    g_phStatusQuiet = 0;
    if (g_photoActive || g_photoWanted)
    {
        g_photoWanted = 0;
    }
    at_append(why);
    at_write_report();
    g_atState = kAtIdle;
    g_atLastRunTick = GetTickCount();
    log_core((std::string("mgsvcs_core: autotest: run ended: ") + why + " (" + g_atDir + ")").c_str());
}

// hotkey thread (50 ms poll)
static void at_hotkey_poll(void)
{
    static int prev = 0;
    if (!g_atEnable || g_atHotkey == 0)
    {
        return;
    }
    const int down = (GetAsyncKeyState(g_atHotkey) & 0x8000) != 0;
    if (down && !prev)
    {
        InterlockedExchange(&g_atHotkeyHit, 1);
    }
    prev = down;
}

// Immediate context, once a frame (rt4_frame_end). `in3d` = the ray tracing traced this frame (Fox drew a 3D view).
static void at_tick(ID3D11DeviceContext* ctx, int in3d)
{
    if (!g_atEnable || (g_companion && !g_atFromPresent))
    {
        return;
    }
    at_readback(ctx);
    if (g_atState != kAtIdle)
    {
        at_gpu_tick(ctx);   // only while a run is on (no queries in normal play)
    }
    const DWORD now = GetTickCount();
    if (g_atNames.empty())
    {
        at_parse_variants();
    }
    switch (g_atState)
    {
    case kAtIdle:
    {
        // 3D play = the rays traced a view AND the game's mission script ticks (our Lua module: not on loading screens or the
        // title, where the rays may still trace a scene behind the tips page; 2026-10-26 run 150138 fired on one), which is
        // also what photo mode's pause needs
        in3d = in3d && photo_lua_alive();
        g_at3dSince = in3d ? (g_at3dSince == 0 ? now : g_at3dSince) : 0;
        const int keyHit = InterlockedExchange(&g_atHotkeyHit, 0) != 0;
        const int menuHit = InterlockedExchange(&g_atMenuRun, 0) != 0;   // developer tools' "Run the test now"
        const int hot = keyHit || menuHit;
        if (hot)
        {
            log_core(menuHit ? "mgsvcs_core: autotest: start asked from the menu" : "mgsvcs_core: autotest: start asked by the hotkey");
        }
        if (g_atNames.empty() || !g_photoEnable)
        {
            if (hot)
            {
                log_core(g_atNames.empty() ? "mgsvcs_core: autotest: hotkey ignored: [autotest] variants is empty" :
                    "mgsvcs_core: autotest: hotkey ignored: photo mode is off ([photo] enable = 0)");
            }
            return;
        }
        // 2026-10-31 (the reflection run never started: Page Down was pressed inside photo mode, and ignored without a word):
        // the hotkey also starts a run from inside photo mode; the automatic runs still never start in the player's photo mode
        if ((g_photoActive || g_photoWanted) && !hot)
        {
            return;
        }
        const int autoOk = g_atAuto && g_atRuns < g_atMaxRuns;
        const int settled3d = g_at3dSince != 0 && now - g_at3dSince > 45000u;   // 45 s of 3D: past loading and streaming
        float pos[3];
        const int havePos = at_camera_pos(pos);
        const float dx = pos[0] - g_atLastPos[0];
        const float dz = pos[2] - g_atLastPos[2];
        const int newPlace = g_atRuns == 0 || (havePos && dx * dx + dz * dz > g_atMoveM * g_atMoveM);
        const int interval = g_atIntervalMin > 0 && now - g_atLastRunTick > (DWORD)g_atIntervalMin * 60000u;
        if (havePos && (hot || (autoOk && settled3d && (newPlace || interval))))   // havePos: photo mode can take the camera
        {
            at_start_run();
        }
        else if (hot)
        {
            log_core("mgsvcs_core: autotest: hotkey ignored: the camera's position is not readable yet (not in free roam?)");
        }
        return;
    }
    case kAtEnter:
        if (g_photoActive)
        {
            g_phPauseWant = 1;   // the photo panel's "Pause the game" (TppPause through our Lua module)
        }
        if (g_photoActive && now - g_atT0 > 1500u && (photo_lua_paused() || now - g_atT0 > 6000u))
        {
            g_atPaused = photo_lua_paused();
            at_append(g_atPaused ? "the game paused (Lua): a still world" : "the game did NOT pause (Lua module not alive?): wind / time keep moving");
            at_apply_variant(g_atNames[g_atVar]);
            g_atState = kAtSettle;
            g_atT0 = now;
        }
        else if (now - g_atT0 > 10000u)
        {
            at_finish_run("photo mode did not start (not in free roam?): no frames; tried again after 45 s more of play");
            // not a run: it took no frames (run 20261026_193654 used up its place that way and the session got none)
            --g_atRuns;
            memcpy(g_atLastPos, g_atPrevPos, sizeof(g_atLastPos));
            g_at3dSince = 0;
        }
        return;
    case kAtSettle:
        // a weather variant: 4 s more (the game's exposure follows the land; W1's scale and W2's lock follow within ~1 s)
        if (now - g_atT0 >= (DWORD)g_atSettleMs + (at_weather_variant(g_atNames[g_atVar]) ? 4000u : 0u))
        {
            g_atGpuTag = g_atVar;   // time this variant's frames from here
            g_atGpuSum = 0.0;
            g_atGpuN = 0;
            g_atState = kAtGrab;
            g_atShot = 0;
            g_atT0 = now - 1000u;
        }
        return;
    case kAtGrab:
        if (!g_photoActive)
        {
            at_finish_run("photo mode was left during the run (the player): stopped");
            return;
        }
        if (g_atShot < g_atFrames && now - g_atT0 >= 200u && g_atWantGrab == 0)
        {
            char name[64];
            _snprintf_s(name, sizeof(name), _TRUNCATE, "%s_%d.png", g_atNames[g_atVar].c_str(), g_atShot);
            AcquireSRWLockExclusive(&g_atLock);
            g_atGrabPath = g_atDir + "\\" + name;
            ReleaseSRWLockExclusive(&g_atLock);
            InterlockedExchange(&g_atWantGrab, 1);
            g_atT0 = now;
            ++g_atShot;
        }
        else if (g_atShot >= g_atFrames && g_atWantGrab == 0)   // the last frame is copied: only now the next variant
        {
            {
                char status[1200];
                char line[1500];
                if (g_rt4On)
                {
                    pfxb::status(status, sizeof(status));
                }
                else
                {
                    strcpy_s(status, sizeof(status), "ray tracing off (rt4 = 0)");
                }
                for (char* c = status; *c != 0; ++c)
                {
                    if (*c == '\n')
                    {
                        *c = ' ';
                    }
                }
                _snprintf_s(line, sizeof(line), _TRUNCATE, "variant %s (rt4_sun_apply %d, debug %d, rays %d, 3D terrain %d, T1 %d, GI %d x%d): GPU frame %.2f ms (%d frames); %s",
                    g_atNames[g_atVar].c_str(), g_rt4SunApply, g_rt4Debug, g_rt4Shadows, g_gRelief, g_svtTerrain, g_rt4Gi, g_rt4GiRays,
                    g_atGpuN > 0 ? g_atGpuSum / g_atGpuN : 0.0, g_atGpuN, status);
                g_atGpuTag = -1;
                at_append(line);
                if (g_atLensUsed)
                {
                    char lens[700];
                    ph_lens_status(lens, sizeof(lens));
                    at_append((std::string("  ") + g_atNames[g_atVar] + " " + lens).c_str());
                }
                if (at_weather_variant(g_atNames[g_atVar]))
                {
                    // am. 18 (W3): what made the frame's light: the add-on's scale of the game's ambient, the sky's sun x the
                    // game's exposure, the game's exposure, the eye's factor, W2's lock, the cover drawn
                    float wl[8] = {};
                    const int got = clouds_weather_light(wl);
                    char wline[600];
                    _snprintf_s(wline, sizeof(wline), _TRUNCATE, "  %s weather: ambient scale %.3f %.3f %.3f (%s) | sky sun x exposure %.5g "
                        "(%s) | game exposure %.5g, eye factor %.4f, lock %.3f (weight %.2f, %d half hours), hold %.3f | cover %.2f, weather %d, "
                        "time %.2f h", g_atNames[g_atVar].c_str(), (double)wl[0], (double)wl[1], (double)wl[2],
                        got >= 8 && wl[3] > 0.5f ? "current" : "none", (double)wl[5], got >= 8 && wl[7] > 0.5f ? "read" : "not read",
                        (double)g_expFox, (double)g_expK, (double)g_eyeLockShown, (double)g_eyeLockWeight, g_eyeLockBins,
                        (double)g_eyeHoldShown, (double)g_cloudCoverShown, g_atmo.weather[0], (double)g_atmo.todHours);
                    at_append(wline);
                }
                if (++g_atVar >= (int)g_atNames.size())
                {
                    g_atState = kAtLeave;
                    g_atT0 = now;
                }
                else
                {
                    at_apply_variant(g_atNames[g_atVar]);
                    g_atState = kAtSettle;
                }
            }
        }
        return;
    case kAtLeave:
        if (now - g_atT0 > 600u && g_atWantGrab == 0)   // the last copy taken
        {
            at_finish_run("done");
        }
        return;
    }
}
