// ADR-0076 F1 (2026-10-31): the first playable first-person camera. [fps] camera = 1 (off by default) injects the
// module; Ctrl+Shift+U turns the view on / off in game. Never in FOB missions, never while photo mode is open.
//
// The game's camera stays the owner (ADR-0076): its own around camera in MANUAL mode (the Lua API every existing TPP
// first-person mod uses, recon §8), at distance 0, ignoring collision with Snake, turned by the game's own mouse / pad
// path. What is new: its target is Snake's real head bone every frame (recon §15: SKL_004_HEAD of the body model at
// *(record + 0x700) - 0xA0; the game's own first-person eye sits on that bone, §14), not a hand-tuned offset per stance.
//   1. Like photo mode (mgsvcs_photolua.h): after every lua_load on the game's Lua thread the bridge calls
//      fps_cam_lua_after_load(); once per Lua state that registers MgsvCsFpsWant / Step / State and runs kFpsLuaChunk,
//      which wraps TppMain.SetUpdateFunction so MgsvCsFps.OnUpdate runs every frame (from the next mission start /
//      checkpoint load).
//   2. OnUpdate: want -> Player.SetAroundCameraManualMode(true) + Params{distance 0, target = the head, ...} + Update
//      once; every frame MgsvCsFpsStep(1) writes the target the way UpdateAroundCameraManualModeParams does
//      (FUN_1409e1800: target exe+2c1c0c0 copied to +0d0, flags exe+2c1c1e4 bit 1). Off -> SetAroundCameraManualMode(false).
//   3. The eye = the body record's position now + the head's offset from it, smoothed ([fps] smooth_ms), so the body's
//      motion stays crisp and only the animation's head bob is softened.
// Head hiding in F1 = the game's own near-camera fade ([fps] alpha_distance, the Lua default 0.6). Arms and weapon = F2.
// Logged every 15 s while on: frames written / without a head, and how far the game's camera really is from the target.
//
// Included by mgsvcs_fps.h (uses its record getter, model reads and log_core) and needs mgsvcs_hitlua.h's Lua pointers.

static int g_fpsCamEnable = 0;            // [fps] camera
static float g_fpsCamSmoothMs = 60.0f;    // [fps] smooth_ms: head bob smoothing time constant (0 = none)
static float g_fpsCamAlpha = 0.6f;        // [fps] alpha_distance: the game's near-camera fade distance (its default 0.6)
static float g_fpsCamFwd = 0.0f;          // [fps] eye_forward: metres along Snake's facing (the game's own eye: 0)
static float g_fpsCamUp = 0.0f;           // [fps] eye_up: metres up
// F1.1 (2026-10-31, human: "The fov is way to low"): the manual camera's focal length (Params "focalLength", exe+2c1c148;
// the game's third-person camera uses 21 mm, IHHook FOV notes). Lower = wider. Ctrl+Shift+O wider / P narrower, 1 mm a
// press, saved to [fps] focal_mm. 0 = leave the game's own.
static float g_fpsCamFocal = 16.0f;       // [fps] focal_mm
static volatile LONG g_fpsCamParamsVer = 0;   // bumped when a Params value changes: the module applies them again
static int ini_set_value(const char* section, const char* key, const char* value);   // mgsvcs_menu.h (included later)
static volatile LONG g_fpsCamOn = 0;      // Ctrl+Shift+U
static volatile LONG g_fpsCamLuaOn = 0;   // the module reports manual mode on
static volatile DWORD g_fpsCamTick = 0;   // last MgsvCsFpsWant call (the module runs)
static volatile LONG g_fpsCamErrors = 0;
static float g_fpsCamTarget[3];
static volatile LONG g_fpsCamTargetOk = 0;
static volatile LONG g_fpsCamWrites = 0, g_fpsCamNoHead = 0, g_fpsCamNotManual = 0;

static int fps_cam_wants_lua(void)
{
    return g_fpsCamEnable;
}

static const unsigned long long kFpsAcTarget = 0x2c1c0c0;     // SetAroundCameraManualModeParams "target" (vec4)
static const unsigned long long kFpsAcTargetLive = 0x2c1c0d0; // the copy UpdateAroundCameraManualModeParams makes
static const unsigned long long kFpsAcFlags = 0x2c1c1e4;      // bit 0 manual on, bit 1 update, bit 2 targetIsPlayer
static const int kFpsRecModelSk = 0x700;                      // record -> body model + 0xA0 (recon §15)

// the eye in the world, from the game's Lua thread; 0 while there is no head (a load in progress)
static int fps_cam_eye(float* eye)
{
    static unsigned char* lastModel = NULL;
    static int bone = -1;
    static float smooth[3];
    static int haveSmooth = 0;
    static LARGE_INTEGER freq = {}, last = {};
    unsigned char* player = fps_player();
    if (player == NULL || !ll_readable(player, kFpsPlayerIndex + 4))
    {
        return 0;
    }
    unsigned long long vtRva = 0, fnRva = 0;
    unsigned char* rec = fps_rec_call(player, &vtRva, &fnRva);
    if (rec == NULL || !ll_readable(rec, kFpsRecModelSk + 8))
    {
        return 0;
    }
    const unsigned long long sk = *(const unsigned long long*)(rec + kFpsRecModelSk);
    if (sk < 0x10000 + kFpsMdlWorld)
    {
        return 0;
    }
    unsigned char* m = (unsigned char*)(size_t)(sk - kFpsMdlWorld);
    if (m != lastModel)
    {
        if (g_fpsHeadH32[0] == 0)
        {
            fps_head_hashes(fps_exe());
        }
        int count = 0;
        bone = fps_model_find_bone(m, &count);
        lastModel = m;
        haveSmooth = 0;
    }
    float head[3], fwd[3] = { 0, 0, 0 };
    if (bone < 0 || !fps_model_bone_world(m, bone, head))
    {
        lastModel = NULL;   // look again next frame
        return 0;
    }
    float o[3];
    const float* rp = (const float*)(rec + kFpsRecPos);
    for (int k = 0; k < 3; ++k)
    {
        o[k] = head[k] - rp[k];
    }
    __try
    {
        const float* w = (const float*)(m + kFpsMdlWorld);   // row 2 = the model's forward axis in the world
        fwd[0] = w[8];
        fwd[1] = w[9];
        fwd[2] = w[10];
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
    }
    LARGE_INTEGER now;
    QueryPerformanceCounter(&now);
    if (freq.QuadPart == 0)
    {
        QueryPerformanceFrequency(&freq);
    }
    float dt = last.QuadPart != 0 ? (float)((double)(now.QuadPart - last.QuadPart) / (double)freq.QuadPart) : 0.0f;
    last = now;
    const float jump = haveSmooth ? fabsf(o[0] - smooth[0]) + fabsf(o[1] - smooth[1]) + fabsf(o[2] - smooth[2]) : 1e9f;
    if (!haveSmooth || jump > 1.0f || dt <= 0.0f || dt > 0.25f || g_fpsCamSmoothMs <= 0.0f)
    {
        memcpy(smooth, o, sizeof(smooth));
        haveSmooth = 1;
    }
    else
    {
        const float a = 1.0f - expf(-dt * 1000.0f / g_fpsCamSmoothMs);
        for (int k = 0; k < 3; ++k)
        {
            smooth[k] += (o[k] - smooth[k]) * a;
        }
    }
    for (int k = 0; k < 3; ++k)
    {
        eye[k] = rp[k] + smooth[k] + fwd[k] * g_fpsCamFwd;
    }
    eye[1] += g_fpsCamUp;
    return _finite(eye[0]) && _finite(eye[1]) && _finite(eye[2]);
}

// MgsvCsFpsWant() -> want (1 / 0), alpha distance, focal length (mm, 0 = the game's), params version
static int fps_cam_lua_want_cf(lua_State* L)
{
    g_fpsCamTick = GetTickCount();
    const int want = g_fpsCamOn && !g_photoActive && !fps_in_fob();
    g_hlPushnumber(L, want ? 1.0 : 0.0);
    g_hlPushnumber(L, (double)g_fpsCamAlpha);
    g_hlPushnumber(L, (double)g_fpsCamFocal);
    g_hlPushnumber(L, (double)g_fpsCamParamsVer);
    return 4;
}

// MgsvCsFpsStep(write) -> ok, x, y, z. write = 1: also hand the eye to the game's manual around camera, the way its own
// UpdateAroundCameraManualModeParams does (only while the game's manual-mode flag is on)
static int fps_cam_lua_step_cf(lua_State* L)
{
    const int write = (int)g_hlTonumber(L, 1) == 1;
    float eye[3];
    if (!fps_cam_eye(eye))
    {
        InterlockedIncrement(&g_fpsCamNoHead);
        g_hlPushnumber(L, 0.0);
        return 1;
    }
    if (write)
    {
        unsigned char* exe = fps_exe();
        volatile unsigned char* flags = exe + kFpsAcFlags;
        if ((*flags & 1) == 0)
        {
            InterlockedIncrement(&g_fpsCamNotManual);
        }
        else
        {
            float* t = (float*)(exe + kFpsAcTarget);
            float* tl = (float*)(exe + kFpsAcTargetLive);
            const float v[4] = { eye[0], eye[1], eye[2], 0.0f };
            memcpy(t, v, sizeof(v));
            memcpy(tl, v, sizeof(v));
            *flags = (unsigned char)(*flags | 2);
            memcpy(g_fpsCamTarget, eye, sizeof(g_fpsCamTarget));
            g_fpsCamTargetOk = 1;
            InterlockedIncrement(&g_fpsCamWrites);
        }
    }
    g_hlPushnumber(L, 1.0);
    g_hlPushnumber(L, eye[0]);
    g_hlPushnumber(L, eye[1]);
    g_hlPushnumber(L, eye[2]);
    return 4;
}

// MgsvCsFpsState(state [, error]): 1 manual mode on, 0 off, -1 a Lua error (logged, at most 10)
static int fps_cam_lua_state_cf(lua_State* L)
{
    char line[400];
    const int s = (int)g_hlTonumber(L, 1);
    if (s == -1)
    {
        if (InterlockedIncrement(&g_fpsCamErrors) <= 10)
        {
            const char* msg = g_hlType(L, 2) == kHlTString ? g_hlTolstring(L, 2, NULL) : "(no message)";
            _snprintf_s(line, sizeof(line), _TRUNCATE, "mgsvcs_core: fps camera lua: error: %.300s", msg ? msg : "");
            log_core(line);
        }
        return 0;
    }
    if (s == 2)
    {
        _snprintf_s(line, sizeof(line), _TRUNCATE, "mgsvcs_core: fps camera lua: params applied again (focal %.0f mm)", g_fpsCamFocal);
        log_core(line);
        return 0;
    }
    g_fpsCamLuaOn = s == 1;
    if (s != 1)
    {
        g_fpsCamTargetOk = 0;
    }
    log_core(s == 1 ? "mgsvcs_core: fps camera lua: first person ON (around camera manual mode, target = Snake's head)"
                    : "mgsvcs_core: fps camera lua: first person OFF (the game's own camera)");
    return 0;
}

static const char kFpsLuaChunk[] =
    "local want, step, state = MgsvCsFpsWant, MgsvCsFpsStep, MgsvCsFpsState\n"
    "local M = {}\n"
    "local on = false\n"
    "local ver = -1\n"
    "local function enable(alpha, focal)\n"
    "  local ok, x, y, z = step(0)\n"
    "  if ok ~= 1 then return false end\n"
    "  Player.SetAroundCameraManualMode(true)\n"
    "  Player.SetAroundCameraManualModeParams{ distance = 0.0, target = Vector3(x, y, z), targetIsPlayer = false,\n"
    "    targetInterpTime = 0.0, ignoreCollisionGameObjectName = 'Player', alphaDistance = alpha,\n"
    "    rotationBasedOnPlayer = false, interpImmediately = true, focalLength = (focal > 0) and focal or nil }\n"
    "  Player.UpdateAroundCameraManualModeParams()\n"
    "  return true\n"
    "end\n"
    "local function disable()\n"
    "  Player.SetAroundCameraManualMode(false)\n"
    "end\n"
    "local function tick()\n"
    "  local w, alpha, focal, v = want()\n"
    "  if w == 1 and not on then\n"
    "    if enable(alpha, focal) then on = true ver = v state(1) end\n"
    "  elseif w == 1 and on and v ~= ver then\n"
    "    if enable(alpha, focal) then ver = v state(2) end\n"
    "  elseif w ~= 1 and on then\n"
    "    on = false\n"
    "    disable()\n"
    "    state(0)\n"
    "  end\n"
    "  if on then step(1) end\n"
    "end\n"
    "function M.OnUpdate()\n"
    "  local ok, err = pcall(tick)\n"
    "  if not ok then\n"
    "    pcall(state, -1, tostring(err))\n"
    "    if on then on = false pcall(disable) pcall(state, 0) end\n"
    "  end\n"
    "end\n"
    "rawset(_G, 'MgsvCsFps', M)\n"
    "rawset(_G, 'MgsvCsFpsEnsure', function()\n"
    "  local TM = rawget(_G, 'TppMain')\n"
    "  if type(TM) ~= 'table' or type(TM.SetUpdateFunction) ~= 'function' then return 0 end\n"
    "  if rawget(TM, '_mgsvcsFps') then return 1 end\n"
    "  local orig = TM.SetUpdateFunction\n"
    "  TM.SetUpdateFunction = function(n, ...)\n"
    "    if type(n) == 'table' then\n"
    "      local fob = false\n"
    "      pcall(function() fob = TppMission.IsFOBMission(vars.missionCode) end)\n"
    "      if fob then n.MgsvCsFps = nil else n.MgsvCsFps = M end\n"
    "    end\n"
    "    return orig(n, ...)\n"
    "  end\n"
    "  rawset(TM, '_mgsvcsFps', true)\n"
    "  return 2\n"
    "end)\n";

// Runs under lua_pcall. Returns MgsvCsFpsEnsure()'s code (number) or a load error (string).
static int fps_cam_lua_inject_cf(lua_State* L)
{
    g_hlPushvalue(L, kHlGlobalsIndex);
    const int g = hl_gettop(L);
    hl_rawget_global(L, g, "MgsvCsFpsEnsure");
    if (g_hlType(L, -1) != kHlTFunction)
    {
        g_hlSettop(L, g);
        hl_rawget_global(L, g, "Tpp");
        if (g_hlType(L, -1) != kHlTTable)
        {
            g_hlPushnumber(L, 0);   // the game's libraries are not up yet
            return 1;
        }
        g_hlSettop(L, g);
        g_hlPushstring(L, "MgsvCsFpsWant");
        g_hlPushcclosure(L, fps_cam_lua_want_cf, 0);
        g_hlRawset(L, g);
        g_hlPushstring(L, "MgsvCsFpsStep");
        g_hlPushcclosure(L, fps_cam_lua_step_cf, 0);
        g_hlRawset(L, g);
        g_hlPushstring(L, "MgsvCsFpsState");
        g_hlPushcclosure(L, fps_cam_lua_state_cf, 0);
        g_hlRawset(L, g);
        if (g_hlLoadbuffer(L, kFpsLuaChunk, sizeof(kFpsLuaChunk) - 1, "=mgsvcs_fpslua") != 0)
        {
            return 1;   // error message string
        }
        g_hlCall(L, 0, 0);
        hl_rawget_global(L, g, "MgsvCsFpsEnsure");
    }
    g_hlCall(L, 0, 1);
    return 1;
}

// Called by hl_after_load (same thread, same Lua state, t_hlBusy held).
static void fps_cam_lua_after_load(lua_State* L)
{
    if (!g_fpsCamEnable || !pr_check_exe())   // it writes the game's globals: 1.0.15.4 only
    {
        return;
    }
    const int top = hl_gettop(L);
    g_hlPushcclosure(L, fps_cam_lua_inject_cf, 0);
    const int err = g_hlPcall(L, 0, 1, 0);
    if (err != 0 || g_hlType(L, -1) == kHlTString)
    {
        if (InterlockedIncrement(&g_fpsCamErrors) <= 10)
        {
            char line[400];
            const char* msg = g_hlType(L, -1) == kHlTString ? g_hlTolstring(L, -1, NULL) : "(no message)";
            _snprintf_s(line, sizeof(line), _TRUNCATE, "mgsvcs_core: fps camera lua: inject error %d: %.300s", err, msg ? msg : "");
            log_core(line);
        }
    }
    else if (g_hlType(L, -1) == kHlTNumber && (int)g_hlTonumber(L, -1) == 2)
    {
        log_core("mgsvcs_core: fps camera lua: TppMain.SetUpdateFunction wrapped - Ctrl+Shift+U works from the next mission "
                 "start / checkpoint load");
    }
    g_hlSettop(L, top);
}

// ---- F2 aim probe (2026-10-31, [fps] aim_probe = 1, log only): which bytes say "the game's first-person aim"? ----
// Aiming in our first person goes to the game's over-the-shoulder aim camera; the game's own first-person aim (R1 on
// the pad while aiming) is what F2 wants instead. With our camera OFF the camera's distance from Snake's head sorts the
// frames: < 0.15 m = the game's first-person aim, 0.3-1.5 m = the shoulder aim (normal third person is ~3 m). After 15
// steady frames in a class, one snapshot of the player object (8 KB), the camera controller (8 KB) and the camera
// globals round the manual-mode block (exe+2c1c000, 4 KB); up to 6 per class. After each snapshot with >= 3 of each: the
// 4-byte values that hold one value in every first-person snapshot and another in every shoulder snapshot.
static int g_fpsAimProbe = 0;   // [fps] aim_probe
static const int kFpsSnapPlayer = 0x2000, kFpsSnapCtrl = 0x2000, kFpsSnapGlob = 0x1000;   // run 3: ctrl + globals doubled
static const unsigned long long kFpsSnapGlobBase = 0x2c1c000;
struct FpsAimSnap
{
    unsigned char b[0x2000 + 0x2000 + 0x1000];
};
static FpsAimSnap g_fpsAimSnap[2][6];   // [0] first-person aim, [1] shoulder aim
static int g_fpsAimSnapN[2];
static int g_fpsAimNew = 0;
static float g_fpsAimHeadD = -1.0f;   // camera to Snake's head this frame (-1 = unknown)

// ---- hotkeys (2026-11-01): Ctrl+Shift+<letter> presses latched by the window procedure (menu_wndproc) ----
// Polling GetAsyncKeyState once a frame misses a short tap at low frame rates (11-01, ~18 fps: "nothing happens when
// ctrl shift u is pressed"). Each key-down message is counted instead; polling stays only while no key message arrives.
static volatile LONG g_fpsKeyPresses[26];   // 'A'..'Z'
static volatile LONG g_fpsKeyMsgs = 0;      // the window procedure has delivered letter key messages

static void fps_key_message(UINT msg, WPARAM wp, LPARAM lp)   // from menu_wndproc, every message
{
    if ((msg == WM_KEYDOWN || msg == WM_SYSKEYDOWN) && wp >= 'A' && wp <= 'Z')
    {
        InterlockedExchange(&g_fpsKeyMsgs, 1);
        if (!(lp & 0x40000000) && (GetKeyState(VK_CONTROL) & 0x8000) && (GetKeyState(VK_SHIFT) & 0x8000))
        {
            InterlockedIncrement(&g_fpsKeyPresses[wp - 'A']);   // not an auto-repeat
        }
    }
}

static int fps_key_pressed(char k, int* wasDown)   // render thread: one Ctrl+Shift+k press since the last call
{
    static LONG seen[26];
    const int i = k - 'A';
    const int down = (GetAsyncKeyState(VK_CONTROL) & 0x8000) && (GetAsyncKeyState(VK_SHIFT) & 0x8000) && (GetAsyncKeyState(k) & 0x8000);
    const LONG n = g_fpsKeyPresses[i];
    int press;
    if (g_fpsKeyMsgs)
    {
        press = n != seen[i];
    }
    else
    {
        press = down && !*wasDown;
    }
    seen[i] = n;
    *wasDown = down;
    return press;
}

// ---- F2 write test (2026-11-01, only with [fps] aim_probe = 1): Ctrl+Shift+J forces the first-person byte ----
// Run 5 (10-31): in the game's own first-person aim ctrl+0x1719 = 1, over the shoulder 0 (3 + 4 snapshots, steady);
// ctrl+0x16A4 = 0.524 vs 1.0 (zoom?). No code was found writing [reg+0x1719] directly (Ghidra fps_f2_3), so: is it the
// switch (writing 1 gives first person) or only a report of it? Forced every frame; logs once a second whether the
// game had put it back to 0 and how far the camera is from the head.
static const int kFpsCtrlSubjByte = 0x1719;
static int g_fpsAimForce = 0;

static void fps_aim_force_frame(void)
{
    static int wasJ = 0, reset = 0, frames = 0;
    static double dSum = 0.0;
    static int dN = 0, dNear = 0;
    static DWORD lastT = 0;
    char line[240];
    if (fps_key_pressed('J', &wasJ) && g_fpsAimProbe)
    {
        g_fpsAimForce = !g_fpsAimForce && !fps_in_fob();
        _snprintf_s(line, sizeof(line), _TRUNCATE, "mgsvcs_core: fps aim test: Ctrl+Shift+J -> first-person byte ctrl+0x%X %s",
            kFpsCtrlSubjByte, g_fpsAimForce ? "FORCED to 1 every frame" : "left to the game");
        log_core(line);
        reset = frames = dN = dNear = 0;
        dSum = 0.0;
        lastT = GetTickCount();
    }
    if (!g_fpsAimForce)
    {
        return;
    }
    unsigned char* player = fps_player();
    if (player == NULL)
    {
        return;
    }
    __try
    {
        unsigned char* ctrl = *(unsigned char**)(player + kFpsCtrlOff);
        if (ctrl != NULL && ll_readable(ctrl + kFpsCtrlSubjByte, 1))
        {
            reset += ctrl[kFpsCtrlSubjByte] == 0;
            ctrl[kFpsCtrlSubjByte] = 1;
            ++frames;
        }
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        g_fpsAimForce = 0;
        log_core("mgsvcs_core: fps aim test: write faulted, test stopped");
        return;
    }
    if (g_fpsAimHeadD >= 0.0f)
    {
        dSum += g_fpsAimHeadD;
        ++dN;
        dNear += g_fpsAimHeadD < 0.15f;
    }
    const DWORD t = GetTickCount();
    if (t - lastT >= 1000)
    {
        _snprintf_s(line, sizeof(line), _TRUNCATE,
            "mgsvcs_core: fps aim test (1 s): forced %d frames, game had put it back to 0 in %d; camera to head %.2f m mean, %d of %d frames within 0.15 m",
            frames, reset, dN ? dSum / dN : -1.0, dNear, dN);
        log_core(line);
        reset = frames = dN = dNear = 0;
        dSum = 0.0;
        lastT = t;
    }
}

static int fps_aim_snapshot(FpsAimSnap* s)
{
    unsigned char* player = fps_player();
    if (player == NULL)
    {
        return 0;
    }
    int ok = 1;
    __try
    {
        const unsigned char* ctrl = *(unsigned char* const*)(player + kFpsCtrlOff);
        memcpy(s->b, player, kFpsSnapPlayer);
        // the controller may end before 8 KB: the readable part, the rest zero (same in every snapshot)
        const int ctrlN = ll_readable(ctrl, kFpsSnapCtrl) ? kFpsSnapCtrl : (ll_readable(ctrl, 0x1000) ? 0x1000 : 0);
        memset(s->b + kFpsSnapPlayer, 0, kFpsSnapCtrl);
        memcpy(s->b + kFpsSnapPlayer, ctrl, ctrlN);
        memcpy(s->b + kFpsSnapPlayer + kFpsSnapCtrl, fps_exe() + kFpsSnapGlobBase, kFpsSnapGlob);
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        ok = 0;
    }
    return ok;
}

// Run 3 (10-31): the byte list was cut at 40 and held only camera numbers (distances, lens, blend weights). The game
// numbers its cameras (PlayerCamera: Subjective 1, Around 5, Vehicle 3, unnamed 2), so the switch is likely a small
// whole number: every steady difference is now listed as a 4-byte value, small whole numbers (both < 256) first.
static void fps_aim_probe_report(void)
{
    static int printed = 0;
    if (printed >= 3)
    {
        return;   // three full listings are enough (each later snapshot only re-confirms)
    }
    ++printed;
    const int nA = g_fpsAimSnapN[0] < 6 ? g_fpsAimSnapN[0] : 6, nB = g_fpsAimSnapN[1] < 6 ? g_fpsAimSnapN[1] : 6;
    char line[900];
    for (int pass = 0; pass < 2; ++pass)   // pass 0: small whole numbers, pass 1: everything else
    {
        int n = 0, found = 0, total = 0;
        for (int o = 0; o + 4 <= (int)sizeof(FpsAimSnap::b); o += 4)
        {
            unsigned int a, b;
            memcpy(&a, g_fpsAimSnap[0][0].b + o, 4);
            memcpy(&b, g_fpsAimSnap[1][0].b + o, 4);
            if (a == b)
            {
                continue;
            }
            int steady = 1;
            for (int i = 1; i < nA && steady; ++i)
            {
                steady = memcmp(g_fpsAimSnap[0][i].b + o, &a, 4) == 0;
            }
            for (int i = 1; i < nB && steady; ++i)
            {
                steady = memcmp(g_fpsAimSnap[1][i].b + o, &b, 4) == 0;
            }
            if (!steady || ((a < 256 && b < 256) != (pass == 0)))
            {
                continue;
            }
            ++total;
            if (n == 0)
            {
                n = _snprintf_s(line, sizeof(line), _TRUNCATE, "mgsvcs_core: fps aim probe (%d first-person / %d shoulder) %s:",
                    g_fpsAimSnapN[0], g_fpsAimSnapN[1], pass == 0 ? "WHOLE NUMBERS (first person -> shoulder)" : "other values");
            }
            const char* region = o < kFpsSnapPlayer ? "player" : (o < kFpsSnapPlayer + kFpsSnapCtrl ? "ctrl" : "exe+2c1c000");
            const int off = o < kFpsSnapPlayer ? o : (o < kFpsSnapPlayer + kFpsSnapCtrl ? o - kFpsSnapPlayer : o - kFpsSnapPlayer - kFpsSnapCtrl);
            float fa, fb;
            memcpy(&fa, &a, 4);
            memcpy(&fb, &b, 4);
            int w;
            if (pass == 0)
            {
                w = _snprintf_s(line + n, sizeof(line) - n, _TRUNCATE, " %s+%X %u->%u", region, off, a, b);
            }
            else
            {
                w = _snprintf_s(line + n, sizeof(line) - n, _TRUNCATE, " %s+%X %08x->%08x (%.3g->%.3g)", region, off, a, b, fa, fb);
            }
            if (w > 0)
            {
                n += w;
            }
            if (++found >= 8 || n > (int)sizeof(line) - 120)   // a new line every 8 values
            {
                log_core(line);
                n = 0;
                found = 0;
            }
        }
        if (n > 0)
        {
            log_core(line);
        }
        _snprintf_s(line, sizeof(line), _TRUNCATE, "mgsvcs_core: fps aim probe: %d %s differ", total,
            pass == 0 ? "whole numbers" : "other values");
        log_core(line);
    }
}

static void fps_aim_probe_frame(const float* camPos)
{
    static int lastCls = -2, run = 0, lastSnapCls = -1;
    static unsigned char* model = NULL;
    static int bone = -1;
    g_fpsAimHeadD = -1.0f;
    if (!g_fpsAimProbe)
    {
        return;
    }
    fps_rec_frame();
    if (!g_fpsRecOk || g_fpsRec == NULL || !ll_readable(g_fpsRec, kFpsRecModelSk + 8))
    {
        return;
    }
    const unsigned long long sk = *(const unsigned long long*)(g_fpsRec + kFpsRecModelSk);
    unsigned char* m = sk > 0x10000 + kFpsMdlWorld ? (unsigned char*)(size_t)(sk - kFpsMdlWorld) : NULL;
    if (m != model)
    {
        if (g_fpsHeadH32[0] == 0)
        {
            fps_head_hashes(fps_exe());
        }
        int count = 0;
        bone = m != NULL ? fps_model_find_bone(m, &count) : -1;
        model = m;
    }
    float head[3];
    if (m == NULL || bone < 0 || !fps_model_bone_world(m, bone, head))
    {
        model = NULL;
        return;
    }
    const float dx = camPos[0] - head[0], dy = camPos[1] - head[1], dz = camPos[2] - head[2];
    const float d = sqrtf(dx * dx + dy * dy + dz * dz);
    g_fpsAimHeadD = d;
    if (g_fpsCamLuaOn)
    {
        return;   // the sorting below: only the game's own cameras (our first person is near the head too)
    }
    const int cls = d < 0.15f ? 0 : (d > 0.3f && d < 1.5f ? 1 : -1);
    if (cls != lastCls && run >= 10)
    {
        // run 4 (10-31) caught 1 + 1 snapshots for 3-4 R1 rounds: every view the camera held for >= 10 frames
        static int viewLines = 0;
        static float lastD = 0.0f;
        if (viewLines < 150)
        {
            ++viewLines;
            char line[160];
            _snprintf_s(line, sizeof(line), _TRUNCATE, "mgsvcs_core: fps aim probe: view %s held %d frames (camera %.2f m from the head)",
                lastCls == 0 ? "FIRST-PERSON" : (lastCls == 1 ? "shoulder" : "other"), run + 1, lastD);
            log_core(line);
        }
        lastD = d;
    }
    run = cls == lastCls ? run + 1 : 0;
    lastCls = cls;
    if (cls >= 0 && run == 15 && cls != lastSnapCls)
    {
        FpsAimSnap* s = &g_fpsAimSnap[cls][g_fpsAimSnapN[cls] % 6];
        if (fps_aim_snapshot(s))
        {
            ++g_fpsAimSnapN[cls];
            lastSnapCls = cls;
            g_fpsAimNew = 1;
            char line[160];
            _snprintf_s(line, sizeof(line), _TRUNCATE, "mgsvcs_core: fps aim probe: snapshot %s (camera %.2f m from the head)",
                cls == 0 ? "FIRST-PERSON aim" : "shoulder aim", d);
            log_core(line);
            // compare at once (run 2, 10-31: the game closed before a 15 s report and the snapshots were lost)
            if (g_fpsAimSnapN[0] >= 3 && g_fpsAimSnapN[1] >= 3)
            {
                g_fpsAimNew = 0;
                fps_aim_probe_report();
            }
        }
    }
}

// ---- F2 aim watch (2026-11-01, only with [fps] aim_probe = 1): who writes the first-person byte? ----
// The write test (recon §16) showed ctrl+0x1719 is only a REPORT: forced to 1, aiming still went over the shoulder; the
// game writes it once per mode change. Ctrl+Shift+H arms a debug-register write watch on ctrl+0x1718..0x171B for 20 s
// (or 64 writes) on every game thread; the human presses R1 into and out of the game's first-person aim. Each writer
// is logged with 5 callers (exe RVAs for Ghidra): the code that switches the mode. A rarely written address (the 10-30
// hang came from hot memory; fps_watch_veh keeps owning stray traps for the rest of the session).
static volatile LONG g_fpsAimWatchBusy = 0;
static unsigned char* volatile g_fpsAimWatchCtrl = NULL;

static DWORD WINAPI fps_aim_watch_thread(LPVOID)
{
    char line[900];
    LARGE_INTEGER fq;
    QueryPerformanceFrequency(&fq);
    const void* addr[1] = { g_fpsAimWatchCtrl + 0x1718 };
    if (g_fpsWHits == NULL)
    {
        g_fpsWHits = (FpsWatchHit*)VirtualAlloc(NULL, sizeof(FpsWatchHit) * kFpsWatchMax, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    }
    if (g_fpsWHits == NULL)
    {
        log_core("mgsvcs_core: fps aim watch: no memory for the hit list");
        InterlockedExchange(&g_fpsAimWatchBusy, 0);
        return 0;
    }
    if (g_fpsWVeh == NULL)
    {
        g_fpsWVeh = AddVectoredExceptionHandler(1, fps_watch_veh);   // never removed
    }
    InterlockedExchange(&g_fpsWHitN, 0);
    g_fpsWCur[0] = addr[0];
    LARGE_INTEGER t0;
    QueryPerformanceCounter(&t0);
    InterlockedExchange(&g_fpsWArmed, 1);
    const int threads = bike_lp_set_drs(addr, 1);
    _snprintf_s(line, sizeof(line), _TRUNCATE,
        "mgsvcs_core: fps aim watch: ARMED on %d threads for 20 s (ctrl+0x1718 at %p, now %08x): aim, R1 in, R1 out", threads,
        addr[0], *(const volatile unsigned int*)addr[0]);
    log_core(line);
    for (int i = 0; i < 200 && g_fpsWHitN < 64; ++i)
    {
        Sleep(100);
    }
    InterlockedExchange(&g_fpsWArmed, 0);
    bike_lp_set_drs(addr, 0);
    Sleep(200);
    g_fpsWCur[0] = NULL;
    const LONG hits = g_fpsWHitN < kFpsWatchMax ? g_fpsWHitN : kFpsWatchMax;
    _snprintf_s(line, sizeof(line), _TRUNCATE, "mgsvcs_core: fps aim watch: done, %ld writes (stray traps swallowed so far %ld)",
        (long)g_fpsWHitN, (long)g_fpsWStale);
    log_core(line);
    for (LONG i = 0; i < hits && i < 64; ++i)
    {
        const FpsWatchHit& h = g_fpsWHits[i];
        char r[6][96];
        for (int k = 0; k < 6; ++k)
        {
            bike_lp_where(h.rip[k], r[k], sizeof(r[k]));
        }
        _snprintf_s(line, sizeof(line), _TRUNCATE,
            "mgsvcs_core: fps aim watch: +%.2f s thread %lu -> %08x (byte +0x1719 = %u) at %s <- %s <- %s <- %s <- %s <- %s",
            (double)(h.qpc - t0.QuadPart) / fq.QuadPart, (unsigned long)h.tid, h.val, (h.val >> 8) & 0xFF, r[0], r[1], r[2], r[3], r[4], r[5]);
        log_core(line);
    }
    InterlockedExchange(&g_fpsAimWatchBusy, 0);
    return 0;
}

static void fps_aim_watch_frame(void)
{
    static int wasH = 0;
    if (!fps_key_pressed('H', &wasH) || !g_fpsAimProbe)
    {
        return;
    }
    if (g_fpsWatch || fps_in_fob() || InterlockedCompareExchange(&g_fpsAimWatchBusy, 1, 0) != 0)
    {
        log_core("mgsvcs_core: fps aim watch: Ctrl+Shift+H ignored (a watch is running, [fps] watch is on, or FOB)");
        return;
    }
    unsigned char* player = fps_player();
    unsigned char* ctrl = NULL;
    __try
    {
        ctrl = player != NULL ? *(unsigned char**)(player + kFpsCtrlOff) : NULL;
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        ctrl = NULL;
    }
    if (ctrl == NULL || !ll_readable(ctrl + 0x1718, 4))
    {
        log_core("mgsvcs_core: fps aim watch: no camera controller yet");
        InterlockedExchange(&g_fpsAimWatchBusy, 0);
        return;
    }
    if (g_fpsAimForce)
    {
        // run 11-06: Ctrl+Shift+J was on, so all 64 watched writes were our own force within 0.9 s
        g_fpsAimForce = 0;
        log_core("mgsvcs_core: fps aim watch: the Ctrl+Shift+J force switched off (its writes would fill the watch)");
    }
    g_fpsAimWatchCtrl = ctrl;
    HANDLE t = CreateThread(NULL, 0, fps_aim_watch_thread, NULL, 0, NULL);
    if (t != NULL)
    {
        CloseHandle(t);
    }
    else
    {
        InterlockedExchange(&g_fpsAimWatchBusy, 0);
    }
}

// ---- F2 R1 test (2026-11-06, only with [fps] aim_probe = 1): can a pretend R1 press switch the game's first-person aim? ----
// The watch (recon §16): ctrl+0x1719 = [ctrl+0x360 block]+0xB9 is recomputed every frame by the aim camera's zoom part
// (FUN_14129ea90 clears, FUN_141054480 sets), so it is a report, never a switch. Instead of hunting the mode, ask the game:
// Ctrl+Shift+G, then 1 s later (Ctrl and Shift off the keys again) R1 held 120 ms in the exe's XInputGetState slots
// (bike_swap_exe_slots), then 1.5 s of measuring: the byte and the camera's distance from the head. No pad connected =
// a pad state is reported only for those 120 ms, to see whether the game takes it.
static BikeXiFn g_fpsXiOrig[2] = { NULL, NULL };
static volatile DWORD g_fpsR1Until = 0;
static volatile LONG g_fpsXiCalls = 0, g_fpsXiConnected = 0, g_fpsXiInjected = 0;
static int g_fpsXiSlots = -1;

static DWORD fps_xi_call(int k, DWORD user, BikeXiState* st)
{
    DWORD r = g_fpsXiOrig[k](user, st);
    InterlockedIncrement(&g_fpsXiCalls);
    if (r == 0)
    {
        InterlockedIncrement(&g_fpsXiConnected);
    }
    if (user == 0 && st != NULL && (LONG)(g_fpsR1Until - GetTickCount()) > 0)
    {
        if (r != 0)
        {
            memset(st, 0, sizeof(*st));
            r = 0;
        }
        ++st->packet;
        st->buttons |= 0x0200;   // XINPUT_GAMEPAD_RIGHT_SHOULDER
        InterlockedIncrement(&g_fpsXiInjected);
    }
    return r;
}
static DWORD WINAPI fps_xi_get_state(DWORD user, BikeXiState* st) { return fps_xi_call(0, user, st); }
static DWORD WINAPI fps_xi_get_state_ex(DWORD user, BikeXiState* st) { return fps_xi_call(1, user, st); }

static void fps_xi_install(void)
{
    if (g_fpsXiSlots >= 0)
    {
        return;
    }
    g_fpsXiSlots = 0;
    HMODULE xi = GetModuleHandleW(L"xinput1_3.dll");
    if (xi == NULL)
    {
        log_core("mgsvcs_core: fps R1 test: xinput1_3.dll not loaded");
        return;
    }
    // the bike recon may have swapped the slots first: then chain behind its passthroughs
    const int bike = g_bikeInputSlots > 0;
    g_fpsXiOrig[0] = bike ? (BikeXiFn)&bike_xi_get_state : (BikeXiFn)(void*)GetProcAddress(xi, MAKEINTRESOURCEA(2));
    g_fpsXiOrig[1] = bike ? (BikeXiFn)&bike_xi_get_state_ex : (BikeXiFn)(void*)GetProcAddress(xi, MAKEINTRESOURCEA(100));
    const int n0 = bike_swap_exe_slots((void*)g_fpsXiOrig[0], (void*)&fps_xi_get_state);
    const int n1 = bike_swap_exe_slots((void*)g_fpsXiOrig[1], (void*)&fps_xi_get_state_ex);
    g_fpsXiSlots = n0 + n1;
    char line[160];
    _snprintf_s(line, sizeof(line), _TRUNCATE, "mgsvcs_core: fps R1 test: exe slots swapped: XInputGetState %d, ordinal 100 %d%s", n0, n1,
        bike ? " (behind the bike recon)" : "");
    log_core(line);
}

static void fps_r1_test_frame(void)
{
    static int wasG = 0, state = 0;   // 0 idle, 1 waiting to press, 2 measuring
    static DWORD t0 = 0;
    static int byte0 = 0, frames = 0, on = 0, near15 = 0;
    static float d0 = 0.0f;
    static LONG calls0 = 0, conn0 = 0;
    char line[300];
    unsigned char* player = fps_player();
    int b = -1;
    __try
    {
        const unsigned char* ctrl = player != NULL ? *(unsigned char* const*)(player + kFpsCtrlOff) : NULL;
        if (ctrl != NULL && ll_readable(ctrl + kFpsCtrlSubjByte, 1))
        {
            b = ctrl[kFpsCtrlSubjByte];
        }
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        b = -1;
    }
    if (fps_key_pressed('G', &wasG) && g_fpsAimProbe && state == 0 && !fps_in_fob())
    {
        fps_xi_install();
        if (g_fpsXiSlots > 0)
        {
            state = 1;
            t0 = GetTickCount();
            log_core("mgsvcs_core: fps R1 test: Ctrl+Shift+G -> R1 in 1 s");
        }
    }
    if (state == 1 && GetTickCount() - t0 >= 1000)
    {
        byte0 = b;
        d0 = g_fpsAimHeadD;
        frames = on = near15 = 0;
        calls0 = g_fpsXiCalls;
        conn0 = g_fpsXiConnected;
        InterlockedExchange(&g_fpsXiInjected, 0);
        g_fpsR1Until = GetTickCount() + 120;
        t0 = GetTickCount();
        state = 2;
    }
    else if (state == 2)
    {
        ++frames;
        on += b == 1;
        near15 += g_fpsAimHeadD >= 0.0f && g_fpsAimHeadD < 0.15f;
        if (GetTickCount() - t0 >= 1500)
        {
            _snprintf_s(line, sizeof(line), _TRUNCATE,
                "mgsvcs_core: fps R1 test: byte %d -> %d (1 in %d of %d frames), camera to head %.2f -> %.2f m (within 0.15 m in %d frames); XInput calls %ld, pad connected in %ld, R1 given %ld",
                byte0, b, on, frames, d0, g_fpsAimHeadD, near15, g_fpsXiCalls - calls0, g_fpsXiConnected - conn0, (long)g_fpsXiInjected);
            log_core(line);
            state = 0;
        }
    }
}

// render thread, every frame while [fps] camera = 1: the key, and every 15 s the check of where the camera really is
static void fps_cam_frame(const float* camPos)
{
    static int wasDown = 0;
    static double distSum = 0.0, distMax = 0.0;
    static long distN = 0, near5 = 0;
    static DWORD reportT = 0;
    char line[400];
    if (fps_key_pressed('U', &wasDown))
    {
        const LONG on = !g_fpsCamOn;
        const int alive = g_fpsCamTick != 0 && GetTickCount() - g_fpsCamTick < 1500;
        if (on && fps_in_fob())
        {
            log_core("mgsvcs_core: fps camera: refused (FOB mission)");
        }
        else
        {
            InterlockedExchange(&g_fpsCamOn, on);
            _snprintf_s(line, sizeof(line), _TRUNCATE, "mgsvcs_core: fps camera: Ctrl+Shift+U -> %s%s", on ? "on" : "off",
                alive ? "" : " (the Lua module is not running yet: it starts at the next mission start / checkpoint load)");
            log_core(line);
        }
    }
    // F1.1: Ctrl+Shift+O wider / P narrower (focal length, 1 mm a press), saved to the INI
    static int wasO = 0, wasP = 0;
    const int o = fps_key_pressed('O', &wasO), pk = fps_key_pressed('P', &wasP);
    if (o || pk)
    {
        float f = g_fpsCamFocal > 0.0f ? g_fpsCamFocal : 21.0f;
        f += o ? -1.0f : 1.0f;
        f = f < 8.0f ? 8.0f : (f > 40.0f ? 40.0f : f);
        g_fpsCamFocal = f;
        InterlockedIncrement(&g_fpsCamParamsVer);
        char v[16];
        _snprintf_s(v, sizeof(v), _TRUNCATE, "%.0f", f);
        ini_set_value("fps", "focal_mm", v);
        _snprintf_s(line, sizeof(line), _TRUNCATE, "mgsvcs_core: fps camera: focal length %.0f mm (%s; the game's third person uses 21)",
            f, o ? "wider" : "narrower");
        log_core(line);
    }
    // F2 (2026-10-31): Ctrl+Shift+K less / L more near-camera fade (0.1 m a press), saved: what shows of the body
    static int wasK = 0, wasL = 0;
    const int kk = fps_key_pressed('K', &wasK), lk = fps_key_pressed('L', &wasL);
    if (kk || lk)
    {
        float a = g_fpsCamAlpha + (kk ? -0.1f : 0.1f);
        a = a < 0.0f ? 0.0f : (a > 1.5f ? 1.5f : a);
        a = floorf(a * 10.0f + 0.5f) / 10.0f;
        g_fpsCamAlpha = a;
        InterlockedIncrement(&g_fpsCamParamsVer);
        char v[16];
        _snprintf_s(v, sizeof(v), _TRUNCATE, "%.1f", a);
        ini_set_value("fps", "alpha_distance", v);
        _snprintf_s(line, sizeof(line), _TRUNCATE, "mgsvcs_core: fps camera: near fade %.1f m (%s; the game's default 0.6)", a,
            kk ? "less" : "more");
        log_core(line);
    }
    fps_aim_probe_frame(camPos);
    fps_aim_force_frame();
    fps_aim_watch_frame();
    fps_r1_test_frame();
    if (g_fpsCamLuaOn && g_fpsCamTargetOk)
    {
        const float dx = camPos[0] - g_fpsCamTarget[0], dy = camPos[1] - g_fpsCamTarget[1], dz = camPos[2] - g_fpsCamTarget[2];
        const double d = sqrt((double)dx * dx + (double)dy * dy + (double)dz * dz);
        distSum += d;
        distMax = d > distMax ? d : distMax;
        near5 += d < 0.05;
        ++distN;
    }
    const DWORD t = GetTickCount();
    if (reportT == 0)
    {
        reportT = t;
    }
    if (t - reportT >= 15000 && (g_fpsCamLuaOn || distN > 0 || g_fpsCamNoHead > 0))
    {
        reportT = t;
        _snprintf_s(line, sizeof(line), _TRUNCATE,
            "mgsvcs_core: fps camera (15 s): on %d; target written %ld, no head %ld, manual flag off %ld; camera to target %.1f cm "
            "mean, %.1f cm max, within 5 cm %.0f %% (%ld frames)",
            (int)g_fpsCamLuaOn, (long)g_fpsCamWrites, (long)g_fpsCamNoHead, (long)g_fpsCamNotManual,
            distN > 0 ? distSum / distN * 100.0 : -1.0, distMax * 100.0, distN > 0 ? 100.0 * near5 / distN : 0.0, distN);
        log_core(line);
        InterlockedExchange(&g_fpsCamWrites, 0);
        InterlockedExchange(&g_fpsCamNoHead, 0);
        InterlockedExchange(&g_fpsCamNotManual, 0);
        distSum = distMax = 0.0;
        distN = near5 = 0;
    }
}
