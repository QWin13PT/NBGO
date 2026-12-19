// Photo mode pause through the game's own Lua (ADR-0045). Replaces IGCS's timestop byte, which bugged the game on
// 1.0.15.4 (human 2026-10-11).
//
// The game pauses itself with TppPause.RegisterPause(label) / UnregisterPause(label), and blocks the player's
// controls with TppGameStatus.Set / Reset(label, "S_DISABLE_PLAYER_PAD"): exactly what its error dialogs do
// (TppException.lua EnablePause / DisablePause). We do the same from a small module:
//   1. The hitmarker's Lua bridge (mgsvcs_hitlua.h, ADR-0046) calls photo_lua_after_load() after every lua_load on
//      the game's own Lua thread. Once per Lua state that registers MgsvCsPhotoWant / MgsvCsPhotoState and runs
//      kPhLuaChunk.
//   2. The chunk wraps TppMain.SetUpdateFunction (mission start, checkpoint reload) so the mission's update list
//      gains MgsvCsPhoto.OnUpdate, which the game calls every frame like its own libraries' OnUpdate.
//   3. OnUpdate asks the plugin (MgsvCsPhotoWant) and registers / unregisters the pause; everything is
//      pcall-protected so an error can never break the game's update loop. Never in FOB missions.
//      With [hitmarker] sync_probe = 1 it also calls the read-only MgsvCsSyncProbe (mgsvcs_hitlua.h).
// Until the next mission start / checkpoint after the plugin loads, the module is not in the update list; the
// panel then says so (the same as the hitmarker's messages).
//
// Included once by mgsvcs_core.cpp right after mgsvcs_hitlua.h; uses its Lua API pointers and log_core.

static volatile DWORD g_phLuaTick = 0;      // last MgsvCsPhotoWant call (the module's OnUpdate is running)
static volatile int g_phLuaPaused = 0;      // the module reports the pause registered
static volatile LONG g_phLuaErrors = 0;
static volatile LONG g_phLuaStates = 0;

static const char kPhLuaChunk[] =
    "local want, state = MgsvCsPhotoWant, MgsvCsPhotoState\n"
    "local hud, hudstate = MgsvCsPhotoHud, MgsvCsPhotoHudState\n"
    "local snake, snakestate = MgsvCsPhotoSnake, MgsvCsPhotoSnakeState\n"
    "local M = {}\n"
    "local paused = false\n"
    "local hudHidden = false\n"
    // the map for the clouds (mgsvcs_clouds.h): asked once a second, the game's own TppLocation tests, all pcall-protected
    "local rgn, rgnN = 0, 0\n"
    "local function regionNow()\n"
    "  local L = rawget(_G, 'TppLocation')\n"
    "  if type(L) == 'table' then\n"
    "    local function is(n) local f = L[n] if type(f) ~= 'function' then return false end local ok, r = pcall(f) return ok and r == true end\n"
    "    if is('IsAfghan') then return 1 elseif is('IsMiddleAfrica') then return 2 elseif is('IsMotherBase') or is('IsMBQF') then return 3 end\n"
    "  end\n"
    // second path: the location code against TppDefine.LOCATION_ID (names, not numbers)
    "  local V, D = rawget(_G, 'vars'), rawget(_G, 'TppDefine')\n"
    "  local lc = nil\n"
    "  pcall(function() lc = V.locationCode end)\n"
    "  local ids = nil\n"
    "  pcall(function() ids = D.LOCATION_ID end)\n"
    "  if lc ~= nil and type(ids) == 'table' then\n"
    "    if lc == ids.AFGH then return 1 elseif lc == ids.MAFR then return 2 elseif lc == ids.MTBS or lc == ids.MBQF then return 3 end\n"
    "  end\n"
    "  if type(L) ~= 'table' then return 4 end\n"
    "  return 0\n"
    "end\n"
    "local function region()\n"
    "  rgnN = rgnN - 1\n"
    "  if rgnN > 0 then return rgn end\n"
    "  rgnN = 60\n"
    "  local ok, r = pcall(regionNow)\n"
    "  rgn = ok and r or 0\n"
    "  return rgn\n"
    "end\n"
    // also after every script load (mgsvcs_photolua.h photo_lua_after_load): the update above only runs from the next mission
    // start / checkpoint load, the loads of a new map come before that
    "rawset(_G, 'MgsvCsRegionPoll', function() local ok, r = pcall(regionNow) local lc = -1 pcall(function() lc = vars.locationCode end) if ok then MgsvCsRegionSet(r, lc) else MgsvCsRegionSet(5, lc) end end)\n"
    "local function step()\n"
    "  local w = want(region())\n"
    "  if w == 1 and not paused then\n"
    "    TppPause.RegisterPause('MgsvCsPhoto')\n"
    "    TppGameStatus.Set('MgsvCsPhoto', 'S_DISABLE_PLAYER_PAD')\n"
    "    paused = true\n"
    "    state(1)\n"
    "  elseif w ~= 1 and paused then\n"
    "    TppPause.UnregisterPause('MgsvCsPhoto')\n"
    "    TppGameStatus.Reset('MgsvCsPhoto', 'S_DISABLE_PLAYER_PAD')\n"
    "    paused = false\n"
    "    state(0)\n"
    "  end\n"
    "end\n"
    // the game's HUD: every element of TppDefine.UI_STATUS_TYPE_ALL except the pause menu set to its "off" status
    // (INVALID / SUSPEND_LOG), put back with UnsetStatus (removes only ours, never the mission's own statuses)
    "local function hudStep()\n"
    "  local h = hud() == 1\n"
    "  if h == hudHidden then return end\n"
    "  local U = TppDefine.UI_STATUS_TYPE_ALL\n"
    "  for k, v in pairs(U) do\n"
    "    if k ~= 'PauseMenu' then\n"
    "      if h then TppUiStatusManager.SetStatus(k, v) else TppUiStatusManager.UnsetStatus(k, v) end\n"
    "    end\n"
    "  end\n"
    "  hudHidden = h\n"
    "  hudstate(h and 1 or 0)\n"
    "end\n"
    // SNAKE (2026-10-29): CLEAN = the shower's Player.ResetDirtyEffect() (TppPlayer.Refresh: blood and mud off, for good);
    // FLIES 1 on / 2 off = the time-away-from-base clock (vars.passageSecondsSinceOutMB, which brings the flies) held high
    // or at 0 while photo mode is open; 0 = the game's: the clock put back as it was
    "local fliesMode, savedClock = 0, nil\n"
    "local FLY_CLOCK = 864000\n"
    "local function snakeStep()\n"
    "  local clean, fl = snake()\n"
    "  if clean == 1 then Player.ResetDirtyEffect() snakestate(1, 0, -1) end\n"
    "  if fl ~= 0 and savedClock == nil then savedClock = vars.passageSecondsSinceOutMB end\n"
    "  if fl == 1 then vars.passageSecondsSinceOutMB = FLY_CLOCK elseif fl == 2 then vars.passageSecondsSinceOutMB = 0 end\n"
    "  if fl == 0 and savedClock ~= nil then vars.passageSecondsSinceOutMB = savedClock savedClock = nil end\n"
    "  if fl ~= fliesMode then fliesMode = fl snakestate(2, fl, savedClock or vars.passageSecondsSinceOutMB) end\n"
    "end\n"
    "function M.OnUpdate()\n"
    "  local ok, err = pcall(step)\n"
    "  if not ok then pcall(state, -1, tostring(err)) end\n"
    "  if hud then\n"
    "    local okh, errh = pcall(hudStep)\n"
    "    if not okh then pcall(state, -1, tostring(errh)) end\n"
    "  end\n"
    "  if snake then\n"
    "    local oks, errs = pcall(snakeStep)\n"
    "    if not oks then pcall(state, -1, tostring(errs)) end\n"
    "  end\n"
    "  local sp = rawget(_G, 'MgsvCsSyncProbe')\n"   // [hitmarker] sync_probe (mgsvcs_hitlua.h); nil when off
    "  if sp then pcall(sp) end\n"
    "end\n"
    "rawset(_G, 'MgsvCsPhoto', M)\n"
    "rawset(_G, 'MgsvCsPhotoEnsure', function()\n"
    "  local TM = rawget(_G, 'TppMain')\n"
    "  if type(TM) ~= 'table' or type(TM.SetUpdateFunction) ~= 'function' then return 0 end\n"
    "  if rawget(TM, '_mgsvcsPhoto') then return 1 end\n"
    "  local orig = TM.SetUpdateFunction\n"
    "  TM.SetUpdateFunction = function(n, ...)\n"
    "    if type(n) == 'table' then\n"
    "      local fob = false\n"
    "      pcall(function() fob = TppMission.IsFOBMission(vars.missionCode) end)\n"
    "      if fob then n.MgsvCsPhoto = nil else n.MgsvCsPhoto = M end\n"
    "    end\n"
    "    return orig(n, ...)\n"
    "  end\n"
    "  rawset(TM, '_mgsvcsPhoto', true)\n"
    "  return 2\n"
    "end)\n";

// MgsvCsPhotoWant() -> 1 while the photo panel asks for the pause
static int ph_lua_want_cf(lua_State* L)
{
    g_phLuaTick = GetTickCount();
    if (g_hlType(L, 1) == kHlTNumber)
    {
        // MgsvCsPhotoWant(region): the map for the clouds (0 unknown, 1 Afghanistan, 2 Africa, 3 Mother Base)
        const LONG r = (LONG)g_hlTonumber(L, 1);
        if (InterlockedExchange(&g_skyRegion, r) != r)
        {
            static const char* const kName[4] = { "unknown", "Afghanistan", "Africa", "Mother Base" };
            char line[96];
            _snprintf_s(line, sizeof(line), _TRUNCATE, "mgsvcs_core: region for the clouds: %s", kName[r >= 0 && r < 4 ? r : 0]);
            log_core(line);
        }
    }
    g_hlPushnumber(L, g_photoActive && g_phPauseWant ? 1.0 : 0.0);
    return 1;
}

// MgsvCsPhotoHud() -> 1 while the game's HUD should be hidden (photo mode open, "Hide game HUD" on)
static volatile int g_phLuaHudHidden = 0;
static int ph_lua_hud_cf(lua_State* L)
{
    g_hlPushnumber(L, g_photoActive && g_phHideHud ? 1.0 : 0.0);
    return 1;
}

// MgsvCsPhotoHudState(1 hidden / 0 shown)
static int ph_lua_hud_state_cf(lua_State* L)
{
    g_phLuaHudHidden = (int)g_hlTonumber(L, 1) == 1;
    log_core(g_phLuaHudHidden ? "mgsvcs_core: photo lua: game HUD hidden (TppUiStatusManager)"
                              : "mgsvcs_core: photo lua: game HUD back");
    return 0;
}

static int photo_lua_hud_hidden(void)
{
    return g_phLuaHudHidden;
}

// ---- native clean (analysis/ghidra_recon.md section 10, exe 1.0.15.4) ----
// Player.ResetDirtyEffect only empties the saved blood spots; the paint on the model stays, and the game's own model
// clean (FUN_1409c96a0) keeps the demon blood channel when the player's method +0x288 says yes. This calls the dirt
// texture's full clear (FUN_1406cf1b0) for Snake's model directly: blood, mud and the demon blood. Every address is
// checked first (bytes of the functions, the globals their code loads); anything unexpected = nothing called.
static const unsigned int kPhRvaFullClear = 0x6cf1b0;     // FUN_1406cf1b0(controller, model id)
static const unsigned int kPhRvaPlayerGet = 0xaec8d0;     // FUN_140aec8d0: lea rax,[player holder] / ret
static const unsigned int kPhRvaPlayerHolder = 0x2a82c28; // the player at +8
static const unsigned int kPhRvaCleanLoad = 0x9c96bc;     // FUN_1409c96a0: mov rsi,[controller]
static const unsigned int kPhRvaController = 0x2be1d30;   // TppDirtyModelController instance pointer

static int ph_rip_target(const unsigned char* insn, int len, const unsigned char* want)
{
    int rel;
    memcpy(&rel, insn + len - 4, 4);
    return insn + len + rel == want;
}

// Game Lua thread (inside MgsvCsPhotoSnake). 1 = the clear was queued; note says what happened either way.
static int ph_native_clean(char* note, size_t cap)
{
    unsigned char* base = (unsigned char*)GetModuleHandleA(NULL);
    const IMAGE_DOS_HEADER* dos = (const IMAGE_DOS_HEADER*)base;
    const IMAGE_NT_HEADERS64* nt = (const IMAGE_NT_HEADERS64*)(base + dos->e_lfanew);
    const size_t size = nt->OptionalHeader.SizeOfImage;
    if (size < (size_t)kPhRvaController + 0x1000)
    {
        _snprintf_s(note, cap, _TRUNCATE, "not the game's exe");
        return 0;
    }
    static const unsigned char kClear[5] = { 0x83, 0xFA, 0xFF, 0x0F, 0x84 };   // cmp edx,-1 / jz
    const unsigned char* g = base + kPhRvaPlayerGet;
    const unsigned char* c = base + kPhRvaCleanLoad;
    if (memcmp(base + kPhRvaFullClear, kClear, sizeof(kClear)) != 0 ||
        !(g[0] == 0x48 && g[1] == 0x8D && g[2] == 0x05 && g[7] == 0xC3 && ph_rip_target(g, 7, base + kPhRvaPlayerHolder)) ||
        !(c[0] == 0x48 && c[1] == 0x8B && c[2] == 0x35 && ph_rip_target(c, 7, base + kPhRvaController)))
    {
        _snprintf_s(note, cap, _TRUNCATE, "the game's code is not the expected build: not called");
        return 0;
    }
    unsigned char* player = *(unsigned char**)(base + kPhRvaPlayerHolder + 8);
    if (player == NULL || !ll_readable(player, 0x220))
    {
        _snprintf_s(note, cap, _TRUNCATE, "no player");
        return 0;
    }
    unsigned char* plugin = *(unsigned char**)(player + 0x58);
    void* ctrl = *(void**)(base + kPhRvaController);
    if (plugin == NULL || ctrl == NULL || !ll_readable(plugin, 0x5f8))
    {
        _snprintf_s(note, cap, _TRUNCATE, "no dirt plugin / controller");
        return 0;
    }
    const int index = *(int*)(player + 0x218);
    const unsigned int slot = (unsigned int)(index - *(int*)(plugin + 0xc));
    const int* ids = *(const int**)(plugin + 0x5f0);
    if (ids == NULL || slot > 64 || !ll_readable(ids + slot, 4) || ids[slot] == -1)
    {
        _snprintf_s(note, cap, _TRUNCATE, "no dirt model for the player (index %d)", index);
        return 0;
    }
    const int model = ids[slot];
    // the game's own demon question (player method +0x288), only for the log
    int demon = -1;
    void* const* vt = *(void* const* const*)player;
    if (ll_readable(vt, 0x290))
    {
        const unsigned char* f = (const unsigned char*)vt[0x288 / 8];
        if (f >= base && f < base + size)
        {
            demon = ((char (*)(void*, int))f)(player, index) != 0;
        }
    }
    ((void (*)(void*, int))(base + kPhRvaFullClear))(ctrl, model);
    _snprintf_s(note, cap, _TRUNCATE, "dirt texture cleared (model %d, the game's demon check says %d)", model, demon);
    return 1;
}

// MgsvCsPhotoSnake() -> clean (1 once per CLEAN press), flies (0 the game's, 1 on, 2 off; 0 whenever photo mode is closed)
static int ph_lua_snake_cf(lua_State* L)
{
    const LONG clean = g_photoActive ? InterlockedExchange(&g_phCleanReq, 0) : 0;
    if (clean != 0)
    {
        char note[160];
        char line[220];
        ph_native_clean(note, sizeof(note));
        _snprintf_s(line, sizeof(line), _TRUNCATE, "mgsvcs_core: photo lua: native clean: %s", note);
        log_core(line);
    }
    g_hlPushnumber(L, clean != 0 ? 1.0 : 0.0);
    g_hlPushnumber(L, g_photoActive ? (double)g_phFlies : 0.0);
    return 2;
}

// MgsvCsPhotoSnakeState(1, ...) = cleaned; (2, flies, clock) = the flies mode applied, with the game's own clock
static int ph_lua_snake_state_cf(lua_State* L)
{
    char line[160];
    if ((int)g_hlTonumber(L, 1) == 1)
    {
        log_core("mgsvcs_core: photo lua: Snake cleaned (Player.ResetDirtyEffect, the shower)");
        return 0;
    }
    static const char* const kFly[3] = { "the game's (clock put back)", "on", "off" };
    const int fl = (int)g_hlTonumber(L, 2);
    _snprintf_s(line, sizeof(line), _TRUNCATE, "mgsvcs_core: photo lua: flies %s; the game's time-away clock %.0f s",
        kFly[fl >= 0 && fl < 3 ? fl : 0], g_hlTonumber(L, 3));
    log_core(line);
    return 0;
}

// MgsvCsPhotoState(state [, error]): 1 paused, 0 running, -1 a Lua error (logged, at most 10)
static int ph_lua_state_cf(lua_State* L)
{
    char line[400];
    const int s = (int)g_hlTonumber(L, 1);
    if (s == -1)
    {
        if (InterlockedIncrement(&g_phLuaErrors) <= 10)
        {
            const char* msg = g_hlType(L, 2) == kHlTString ? g_hlTolstring(L, 2, NULL) : "(no message)";
            sprintf_s(line, sizeof(line), "mgsvcs_core: photo lua: error: %.300s", msg ? msg : "");
            log_core(line);
        }
        return 0;
    }
    g_phLuaPaused = s == 1;
    log_core(s == 1 ? "mgsvcs_core: photo lua: game paused (TppPause.RegisterPause)"
                    : "mgsvcs_core: photo lua: game resumed (TppPause.UnregisterPause)");
    return 0;
}

// MgsvCsRegionSet(region): the map for the clouds (0 unknown, 1 Afghanistan, 2 Africa, 3 Mother Base), logged when it changes
static int ph_lua_region_cf(lua_State* L)
{
    if (g_hlType(L, 1) == kHlTNumber)
    {
        // 4 = no TppLocation table yet, 5 = the query failed: logged, used as unknown
        const LONG raw = (LONG)g_hlTonumber(L, 1);
        const LONG r = raw >= 1 && raw <= 3 ? raw : 0;
        static volatile LONG s_lastRaw = -100;
        const double lc = g_hlType(L, 2) == kHlTNumber ? g_hlTonumber(L, 2) : -1.0;
        InterlockedExchange(&g_skyRegion, r);
        if (InterlockedExchange(&s_lastRaw, raw) != raw)
        {
            static const char* const kName[6] = { "unknown", "Afghanistan", "Africa", "Mother Base", "unknown (no TppLocation yet)",
                "unknown (query failed)" };
            char line[128];
            _snprintf_s(line, sizeof(line), _TRUNCATE, "mgsvcs_core: region for the clouds: %s (vars.locationCode %.0f)",
                kName[raw >= 0 && raw < 6 ? raw : 0], lc);
            log_core(line);
        }
    }
    return 0;
}

// Runs under lua_pcall. Returns MgsvCsPhotoEnsure()'s code (number) or a load error (string).
static int ph_lua_inject_cf(lua_State* L)
{
    int g;
    g_hlPushvalue(L, kHlGlobalsIndex);
    g = hl_gettop(L);
    hl_rawget_global(L, g, "MgsvCsPhotoEnsure");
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
        g_hlPushstring(L, "MgsvCsPhotoWant");
        g_hlPushcclosure(L, ph_lua_want_cf, 0);
        g_hlRawset(L, g);
        g_hlPushstring(L, "MgsvCsPhotoHud");
        g_hlPushcclosure(L, ph_lua_hud_cf, 0);
        g_hlRawset(L, g);
        g_hlPushstring(L, "MgsvCsPhotoHudState");
        g_hlPushcclosure(L, ph_lua_hud_state_cf, 0);
        g_hlRawset(L, g);
        g_hlPushstring(L, "MgsvCsPhotoSnake");
        g_hlPushcclosure(L, ph_lua_snake_cf, 0);
        g_hlRawset(L, g);
        g_hlPushstring(L, "MgsvCsPhotoSnakeState");
        g_hlPushcclosure(L, ph_lua_snake_state_cf, 0);
        g_hlRawset(L, g);
        g_hlPushstring(L, "MgsvCsPhotoState");
        g_hlPushcclosure(L, ph_lua_state_cf, 0);
        g_hlRawset(L, g);
        g_hlPushstring(L, "MgsvCsRegionSet");
        g_hlPushcclosure(L, ph_lua_region_cf, 0);
        g_hlRawset(L, g);
        if (g_hlLoadbuffer(L, kPhLuaChunk, sizeof(kPhLuaChunk) - 1, "=mgsvcs_photolua") != 0)
        {
            return 1;               // error message string
        }
        g_hlCall(L, 0, 0);
        InterlockedIncrement(&g_phLuaStates);
        hl_rawget_global(L, g, "MgsvCsPhotoEnsure");
    }
    g_hlCall(L, 0, 1);
    return 1;
}

// Called by hl_after_load (same thread, same Lua state, t_hlBusy held).
static void photo_lua_after_load(lua_State* L)
{
    if (!g_photoEnable && !g_hlSyncProbe)   // the sync probe rides on this module's update entry
    {
        return;
    }
    const int top = hl_gettop(L);
    g_hlPushcclosure(L, ph_lua_inject_cf, 0);
    const int err = g_hlPcall(L, 0, 1, 0);
    if (err != 0 || g_hlType(L, -1) == kHlTString)
    {
        if (InterlockedIncrement(&g_phLuaErrors) <= 10)
        {
            char line[400];
            const char* msg = g_hlType(L, -1) == kHlTString ? g_hlTolstring(L, -1, NULL) : "(no message)";
            sprintf_s(line, sizeof(line), "mgsvcs_core: photo lua: inject error %d: %.300s", err, msg ? msg : "");
            log_core(line);
        }
    }
    else if (g_hlType(L, -1) == kHlTNumber && (int)g_hlTonumber(L, -1) == 2)
    {
        log_core("mgsvcs_core: photo lua: TppMain.SetUpdateFunction wrapped - the pause works from the next mission "
                 "start / checkpoint load");
    }
    g_hlSettop(L, top);
    {
        // the map for the clouds, after every script load (a new map loads many): MgsvCsRegionPoll from the chunk
        g_hlPushvalue(L, kHlGlobalsIndex);
        const int g = hl_gettop(L);
        hl_rawget_global(L, g, "MgsvCsRegionPoll");
        if (g_hlType(L, -1) == kHlTFunction)
        {
            g_hlPcall(L, 0, 0, 0);
        }
        g_hlSettop(L, top);
    }
}

// The panel: is the module's OnUpdate running (called within the last 1.5 s)?
static int photo_lua_alive(void)
{
    return g_phLuaTick != 0 && GetTickCount() - g_phLuaTick < 1500;
}

static int photo_lua_paused(void)
{
    return g_phLuaPaused;
}
