// Motorcycle side project: the bike's engine sound in game (included at the end of mgsvcs_bike.h).
//
// The game has no motorcycle sound and the extra bike's pack (tools/bike_build_extra.py, X2) loads no 4WD engine bank,
// so the plugin plays its own: src/plugin/mgsvcs_bike_engine.h (the same synth as the WAV preview the human approved,
// 2026-10-16) on an XAudio2 voice of its own (XAudio2_9.dll loaded at run time, no link change).
//   game thread (bike_audio_frame, once per frame from bike_note_draw): forward speed (the physics body's own, else
//     the drawn motion) + throttle / brake input -> BikeDrivetrain -> revs, the engine's throttle; volume = [bike]
//     engine_volume while Snake is seated, off 2 s after he gets off or when the bike is gone
//   1st in-game test (Africa, human: "buggy, doesn't sound continuous"): the volume used the camera distance of the
//     frame's first bike draw, which can be a shadow pass (its "camera" is the sun's, far away): the volume dropped
//     to ~0 on some frames. No distance fall-off now; the log line "bike engine sound:" every 2 s gives revs, gear,
//     speed source, underruns (the queue ran dry) and updates per second
//   audio thread: keeps three 10 ms buffers queued, renders the synth with the latest values; fades out when the game
//     thread stops calling (pause, loading, no bike) so nothing drones on
// Mono, centred (no panning yet). [bike] engine_sound = 0 turns it off.

#include <xaudio2.h>


static volatile LONG g_baState = 0;      // 0 not started, 1 running, -1 failed (logged once)
static volatile float g_baRpm = 1050.0f, g_baThrottle = 0.0f, g_baGain = 0.0f;
static volatile LONG g_baFrameTick = 0;  // GetTickCount of the last game-thread update
static BikeDrivetrain g_baDrive;
static double g_baLastT = -1.0, g_baSeatedT = -100.0, g_baLogT = -100.0;
static double g_baSeatSince = -100.0;    // when Snake got onto the seat (the get-in animation starts about then)
static BikeEngineStarter g_baStarter;
static volatile float g_baStarterLevel = 0.0f;
static const double kBikeKeyDelay = 1.1;   // s from seated to "the key": the 4WD's get-in animation
static volatile LONG g_baUnderruns = 0;  // the audio thread found its queue empty while playing
static LONG g_baFrames = 0, g_baBodyFrames = 0;

typedef HRESULT(WINAPI* BikeXa2CreateFn)(IXAudio2** out, UINT32 flags, XAUDIO2_PROCESSOR proc);

static DWORD WINAPI bike_audio_thread(LPVOID)
{
    // the mastering voice opens the audio device through COM: this thread needs CoInitializeEx (offline check without
    // it: CreateMasteringVoice -> CO_E_NOTINITIALIZED); ole32.lib is not linked, so the function comes at run time
    typedef HRESULT(WINAPI* CoInitExFn)(LPVOID, DWORD);
    HMODULE ole = LoadLibraryW(L"ole32.dll");
    CoInitExFn coInit = ole != NULL ? (CoInitExFn)(void*)GetProcAddress(ole, "CoInitializeEx") : NULL;
    if (coInit != NULL)
    {
        coInit(NULL, COINIT_MULTITHREADED);
    }
    HMODULE m = LoadLibraryW(L"XAudio2_9.dll");
    BikeXa2CreateFn create = m != NULL ? (BikeXa2CreateFn)(void*)GetProcAddress(m, "XAudio2Create") : NULL;
    IXAudio2* xa = NULL;
    IXAudio2MasteringVoice* master = NULL;
    IXAudio2SourceVoice* src = NULL;
    const UINT32 rate = 48000;
    WAVEFORMATEX wf = {};
    wf.wFormatTag = WAVE_FORMAT_IEEE_FLOAT;
    wf.nChannels = 2;
    wf.nSamplesPerSec = rate;
    wf.wBitsPerSample = 32;
    wf.nBlockAlign = 8;
    wf.nAvgBytesPerSec = rate * 8;
    if (create == NULL || FAILED(create(&xa, 0, XAUDIO2_DEFAULT_PROCESSOR)) || xa == NULL ||
        FAILED(xa->CreateMasteringVoice(&master)) || FAILED(xa->CreateSourceVoice(&src, &wf, 0, 2.0f, NULL)) ||
        FAILED(src->Start()))
    {
        log_core("mgsvcs_core: bike engine sound: XAudio2 not available - no engine sound");
        InterlockedExchange(&g_baState, -1);
        return 0;
    }
    log_core("mgsvcs_core: bike engine sound: XAudio2 voice started (48 kHz, 10 ms buffers)");
    BikeEngineSynth synth;
    synth.init((float)rate);
    const int frames = (int)rate / 100;
    static float mono[480];
    static float buf[3][960];
    int k = 0;
    float gain = 0.0f;
    for (;;)
    {
        XAUDIO2_VOICE_STATE st = {};
        src->GetState(&st, XAUDIO2_VOICE_NOSAMPLESPLAYED);
        if (st.BuffersQueued == 0 && gain > 1e-3f)
        {
            InterlockedIncrement(&g_baUnderruns);
        }
        if (st.BuffersQueued >= 3)
        {
            Sleep(2);
            continue;
        }
        // no game-thread update for 0.25 s (pause, loading, the bike gone): fade to silence
        LONG age = (LONG)(GetTickCount() - (DWORD)g_baFrameTick);
        float target = age < 250 ? g_baGain : 0.0f;
        float g0 = gain, g1 = gain + (target - gain) * 0.25f;   // ~40 ms glide
        gain = g1;
        float* out = buf[k];
        if (g0 < 1e-4f && g1 < 1e-4f)
        {
            memset(out, 0, sizeof(buf[k]));
        }
        else
        {
            synth.set(g_baRpm, g_baThrottle);
            synth.setStarter(g_baStarterLevel);
            synth.render(mono, frames);
            for (int i = 0; i < frames; ++i)
            {
                float g = g0 + (g1 - g0) * (float)i / frames;
                out[i * 2] = out[i * 2 + 1] = mono[i] * g;
            }
        }
        XAUDIO2_BUFFER b = {};
        b.AudioBytes = frames * 8;
        b.pAudioData = (const BYTE*)out;
        src->SubmitSourceBuffer(&b);
        k = (k + 1) % 3;
    }
}

// once per frame from bike_note_draw: v = the bike's forward speed (m/s), eyeDist = camera to bike (m)
static void bike_audio_frame(double now, float v, float eyeDist)
{
    if (!g_bikeEngineSound || g_baState < 0)
    {
        g_baGain = 0.0f;
        return;
    }
    float dt = g_baLastT > 0.0 ? (float)(now - g_baLastT) : 0.0f;
    if (dt < 0.004f && g_baLastT > 0.0)
    {
        return;   // the same frame (another pass)
    }
    g_baLastT = now;
    dt = dt > 0.1f ? 0.1f : dt;
    int seated = bike_rider_seated();
    if (seated)
    {
        if (now - g_baSeatedT > 0.3)
        {
            g_baSeatSince = now;   // a new time on the seat
        }
        g_baSeatedT = now;
    }
    // the engine: off while Snake gets on; on ~1.1 s after he is seated ("the key", human 2026-10-17) or at once when he
    // opens the throttle; it keeps idling a moment after he gets off
    float thrNow = seated ? bike_throttle_input() : 0.0f;
    bool wantOn = g_baStarter.state != 0 ? now - g_baSeatedT < 2.0
                                         : (seated && (now - g_baSeatSince >= kBikeKeyDelay || thrNow > 0.1f));
    int running = wantOn ? 1 : 0;
    if (running && g_baState == 0 && InterlockedCompareExchange(&g_baState, 1, 0) == 0)
    {
        HANDLE th = CreateThread(NULL, 0, bike_audio_thread, NULL, 0, NULL);
        if (th == NULL)
        {
            InterlockedExchange(&g_baState, -1);
        }
        else
        {
            CloseHandle(th);
        }
    }
    (void)eyeDist;   // not used: a shadow pass's draw can carry a far "camera" (1st test: volume dropping out)
    int body = now - g_bikeBodyMotionT < 0.1;
    if (body)
    {
        v = g_bikeBodyFwd;   // the physics body's own forward speed: steadier than the drawn motion
        ++g_baBodyFrames;
    }
    ++g_baFrames;
    float thr = seated ? bike_throttle_input() : 0.0f;
    float brk = seated ? bike_brake_input() : 0.0f;
    float startRpm = 0.0f, starter = 0.0f;
    if (!g_bikeEngineCrank)
    {
        g_baStarter.state = wantOn ? 2 : 0;   // no crank: the engine just comes in at idle when the key delay is over
    }
    if (g_bikeEngineCrank && g_baStarter.update(dt, wantOn, &startRpm, &starter))
    {
        g_baDrive.rpm = startRpm;   // the starter sets the revs; the drivetrain carries on from them
        g_baDrive.engineThrottle = 0.0f;
    }
    else
    {
        g_baDrive.update(dt, v, thr, brk);
    }
    g_baStarterLevel = starter;
    g_baRpm = g_baDrive.rpm;
    g_baThrottle = g_baDrive.engineThrottle;
    g_baGain = running ? g_bikeEngineVol : 0.0f;
    InterlockedExchange(&g_baFrameTick, (LONG)GetTickCount());
    if (running && g_baState > 0 && now - g_baLogT > 2.0)
    {
        char line[240];
        double span = g_baLogT > 0.0 ? now - g_baLogT : 2.0;
        _snprintf_s(line, sizeof(line), _TRUNCATE,
            "mgsvcs_core: bike engine sound: %.0f rpm gear %d, %.1f m/s (%s), throttle %.2f -> engine %.2f, brake %.2f, "
            "underruns %ld, %.0f updates/s (%.0f%% body speed)",
            g_baDrive.rpm, g_baDrive.gear, v, body ? "body" : "drawn", thr, g_baDrive.engineThrottle, brk,
            (long)g_baUnderruns, g_baFrames / span, g_baFrames ? 100.0 * g_baBodyFrames / g_baFrames : 0.0);
        log_core(line);
        g_baLogT = now;
        g_baFrames = g_baBodyFrames = 0;
    }
}

static void bike_audio_menu(void)
{
    bike_check("Engine sound (synthesized twin)##bike", "engine_sound", &g_bikeEngineSound);
    if (g_bikeEngineSound)
    {
        bike_slider("Engine volume##bike", "engine_volume", &g_bikeEngineVol, 0.0f, 1.5f, "%.2f");
        if (g_baState < 0)
        {
            ImGui::TextDisabled("engine sound: XAudio2 not available (see mgsvcs_core.log)");
        }
        else if (g_baState > 0)
        {
            ImGui::TextDisabled("engine: %.0f rpm, gear %d", (float)g_baRpm, g_baDrive.gear);
        }
    }
}
