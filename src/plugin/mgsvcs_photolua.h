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
    "local M = {}\n"
    "local paused = false\n"
    "local function step()\n"
    "  local w = want()\n"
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
    "function M.OnUpdate()\n"
    "  local ok, err = pcall(step)\n"
    "  if not ok then pcall(state, -1, tostring(err)) end\n"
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
    g_hlPushnumber(L, g_photoActive && g_phPauseWant ? 1.0 : 0.0);
    return 1;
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
        g_hlPushstring(L, "MgsvCsPhotoState");
        g_hlPushcclosure(L, ph_lua_state_cf, 0);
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
