// Offline test of photo mode's pause module (src/plugin/mgsvcs_photolua.h, ADR-0045) on stock Lua 5.1.5 (same API as
// the game's): the real C code and Lua chunk run against an imitation of the game's script side: TppMain's
// SetUpdateFunction / OnUpdate exactly as in TppMain.lua (the mission table's entries' OnUpdate collected into a list,
// called every frame), and TppPause / TppGameStatus recording their calls.
// Build + run: tests\emu\run_photolua_emu.bat <lua-5.1.5\src dir>   (Lua source is not in the repo; lua.org, MIT)
#include <windows.h>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

extern "C" {
#include "lua.h"
#include "lauxlib.h"
#include "lualib.h"
}

static std::vector<std::string> g_log;
static void log_core(const char* line)
{
    g_log.push_back(line);
    printf("  log| %s\n", line);
}
static int ll_readable(const void*, size_t) { return 1; }

static int g_photoEnable = 1;
static int g_photoActive = 0;
static volatile int g_phPauseWant = 0;
static volatile int g_phHideHud = 0;         // photo mode: hide the game HUD (on only for its own checks)
static volatile LONG g_phCleanReq = 0;       // photo mode SNAKE: CLEAN pressed
static volatile int g_phFlies = 0;           // photo mode SNAKE: flies 0 game's / 1 on / 2 off
static volatile LONG g_skyRegion = 0;        // clouds: map region (mgsvcs_photolua.h MgsvCsPhotoWant)
static int g_bikeSpawnProbe = 0;   // motorcycle spawn recon (mgsvcs_bike.h), off in this test
#include "../../src/plugin/mgsvcs_hitlua.h"
static void bike_spawn_after_load(lua_State*) {}   // motorcycle spawn recon (mgsvcs_bikespawn.h): not tested here
#include "../../src/plugin/mgsvcs_photolua.h"

static int g_fail = 0;
static void check(bool ok, const char* what)
{
    printf("%s %s\n", ok ? "PASS" : "FAIL", what);
    g_fail += ok ? 0 : 1;
}

static size_t count_log(const char* needle)
{
    size_t n = 0;
    for (const std::string& s : g_log)
        n += s.find(needle) != std::string::npos;
    return n;
}

// the game side, as in TppMain.lua (SetUpdateFunction / OnUpdate) plus recording stubs
static const char kGame[] =
    "Tpp = { _requireList = {} }\n"
    "calls = {}\n"
    "local function rec(s) calls[#calls + 1] = s end\n"
    "TppPause = { RegisterPause = function(l) rec('reg:' .. l) end, UnregisterPause = function(l) rec('unreg:' .. l) end }\n"
    "TppGameStatus = { Set = function(a, b) rec('set:' .. a .. ':' .. b) end,\n"
    "                  Reset = function(a, b) rec('reset:' .. a .. ':' .. b) end }\n"
    "fob = false\n"
    "TppMission = { IsFOBMission = function() return fob end }\n"
    "vars = { missionCode = 10010, passageSecondsSinceOutMB = 5000 }\n"
    "cleans = 0\n"
    "Player = { ResetDirtyEffect = function() cleans = cleans + 1 end }\n"
    "TppDefine = { UI_STATUS_TYPE_ALL = { EquipHud = 'INVALID', PauseMenu = 'INVALID', AnnounceLog = 'SUSPEND_LOG' } }\n"
    "ui = {}\n"
    "TppUiStatusManager = { SetStatus = function(k, v) ui[k] = v end,\n"
    "                       UnsetStatus = function(k, v) if ui[k] == v then ui[k] = nil end end }\n"
    "local T, a = {}, 0\n"
    "TppMain = {}\n"
    "function TppMain.SetUpdateFunction(e)\n"
    "  T = {} a = 0\n"
    "  for n, e in pairs(e) do\n"
    "    if type(e.OnUpdate) == 'function' then a = a + 1 T[a] = e.OnUpdate end\n"
    "  end\n"
    "end\n"
    "function TppMain.OnUpdate() for i = 1, a do T[i]() end end\n"
    "gameLibUpdates = 0\n"
    "mission = { sequence = { OnUpdate = function() gameLibUpdates = gameLibUpdates + 1 end }, enemy = {} }\n";

static void run(lua_State* L, const char* code)
{
    if (luaL_dostring(L, code) != 0)
    {
        printf("  lua error: %s\n", lua_tostring(L, -1));
        lua_pop(L, 1);
        g_fail++;
    }
}

static int calls(lua_State* L)
{
    lua_getglobal(L, "calls");
    const int n = (int)lua_objlen(L, -1);
    lua_pop(L, 1);
    return n;
}

static std::string call_at(lua_State* L, int i)
{
    lua_getglobal(L, "calls");
    lua_rawgeti(L, -1, i);
    std::string s = lua_isstring(L, -1) ? lua_tostring(L, -1) : "";
    lua_pop(L, 2);
    return s;
}

static std::string lua_str(lua_State* L, const char* expr)
{
    std::string code = std::string("__v = tostring(") + expr + ")";
    luaL_dostring(L, code.c_str());
    lua_getglobal(L, "__v");
    std::string v = lua_isstring(L, -1) ? lua_tostring(L, -1) : "";
    lua_pop(L, 1);
    return v;
}

static int lua_int(lua_State* L, const char* name)
{
    lua_getglobal(L, name);
    const int v = (int)lua_tonumber(L, -1);
    lua_pop(L, 1);
    return v;
}

int main()
{
    g_hlSettop = (HlSettopFn)lua_settop;
    g_hlPushvalue = (HlPushvalueFn)lua_pushvalue;
    g_hlPushstring = (HlPushstringFn)lua_pushstring;
    g_hlPushnumber = (HlPushnumberFn)lua_pushnumber;
    g_hlPushcclosure = (HlPushcclosureFn)lua_pushcclosure;
    g_hlRawget = (HlRawgetFn)lua_rawget;
    g_hlRawset = (HlRawsetFn)lua_rawset;
    g_hlType = (HlTypeFn)lua_type;
    g_hlTolstring = (HlTolstringFn)lua_tolstring;
    g_hlTonumber = (HlTonumberFn)lua_tonumber;
    g_hlCall = (HlCallFn)lua_call;
    g_hlPcall = (HlPcallFn)lua_pcall;
    g_hlLoadbuffer = (HlLoadbufferFn)luaL_loadbuffer;

    lua_State* L = luaL_newstate();
    luaL_openlibs(L);

    // before the game's libraries exist: nothing happens
    photo_lua_after_load(L);
    check(g_phLuaStates == 0 && count_log("wrapped") == 0, "no injection before Tpp exists");

    run(L, kGame);
    photo_lua_after_load(L);
    check(g_phLuaStates == 1 && count_log("wrapped") == 1, "module loaded once, SetUpdateFunction wrapped");
    photo_lua_after_load(L);
    check(g_phLuaStates == 1 && count_log("wrapped") == 1, "second lua_load: no second wrap");
    check(lua_gettop(L) == 0, "Lua stack left balanced");

    // mission start: the update list gains our OnUpdate, the game's own stays
    run(L, "TppMain.SetUpdateFunction(mission)");
    run(L, "TppMain.OnUpdate()");
    check(lua_int(L, "gameLibUpdates") == 1, "game library still updated");
    check(photo_lua_alive() == 1, "our OnUpdate runs (heartbeat)");
    check(calls(L) == 0, "no pause while photo mode is closed");

    // photo mode asks for the pause
    g_photoActive = 1;
    g_phPauseWant = 1;
    run(L, "TppMain.OnUpdate()");
    check(calls(L) == 2 && call_at(L, 1) == "reg:MgsvCsPhoto" && call_at(L, 2) == "set:MgsvCsPhoto:S_DISABLE_PLAYER_PAD",
        "pause: RegisterPause + player pad disabled");
    check(photo_lua_paused() == 1, "plugin told: paused");
    run(L, "TppMain.OnUpdate() TppMain.OnUpdate()");
    check(calls(L) == 2, "pause registered once, not every frame");

    // released from the panel
    g_phPauseWant = 0;
    run(L, "TppMain.OnUpdate()");
    check(calls(L) == 4 && call_at(L, 3) == "unreg:MgsvCsPhoto" && call_at(L, 4) == "reset:MgsvCsPhoto:S_DISABLE_PLAYER_PAD",
        "unpause: UnregisterPause + player pad back");
    check(photo_lua_paused() == 0, "plugin told: running");

    // leaving photo mode while paused releases it too (want is 0 when photo mode is not active)
    g_phPauseWant = 1;
    run(L, "TppMain.OnUpdate()");
    g_photoActive = 0;
    run(L, "TppMain.OnUpdate()");
    check(calls(L) == 8 && call_at(L, 7) == "unreg:MgsvCsPhoto", "leaving photo mode unpauses");
    g_phPauseWant = 0;

    // a game function failing never escapes into the game's update loop
    run(L, "savedPause = TppPause TppPause = nil");
    g_photoActive = 1;
    g_phPauseWant = 1;
    run(L, "TppMain.OnUpdate()");
    check(count_log("photo lua: error") == 1 && lua_int(L, "gameLibUpdates") > 0, "error caught and logged, loop survives");
    run(L, "TppPause = savedPause");
    g_phPauseWant = 0;
    g_photoActive = 0;
    run(L, "TppMain.OnUpdate()");

    // the game's HUD: hidden while photo mode is open (pause menu never touched), back on leaving, nothing when off
    g_phHideHud = 1;
    g_photoActive = 1;
    run(L, "TppMain.OnUpdate()");
    check(lua_str(L, "ui.EquipHud") == "INVALID" && lua_str(L, "ui.AnnounceLog") == "SUSPEND_LOG" &&
          lua_str(L, "ui.PauseMenu") == "nil" && photo_lua_hud_hidden() == 1, "HUD hidden, pause menu left alone");
    run(L, "ui.EquipHud = 'MISSION' TppMain.OnUpdate()");
    check(lua_str(L, "ui.EquipHud") == "MISSION", "hidden once, not re-applied every frame");
    run(L, "ui.EquipHud = 'INVALID'");
    g_photoActive = 0;
    run(L, "TppMain.OnUpdate()");
    check(lua_str(L, "ui.EquipHud") == "nil" && lua_str(L, "ui.AnnounceLog") == "nil" && photo_lua_hud_hidden() == 0,
          "HUD back on leaving photo mode");
    run(L, "ui.Notice = 'INVALID'");   // a status the mission set itself
    g_photoActive = 1;
    run(L, "TppMain.OnUpdate()");
    g_photoActive = 0;
    run(L, "TppMain.OnUpdate()");
    check(lua_str(L, "ui.Notice") == "INVALID", "the mission's own HUD statuses are kept");
    g_phHideHud = 0;
    g_photoActive = 1;
    run(L, "TppMain.OnUpdate()");
    check(lua_str(L, "ui.EquipHud") == "nil", "Hide game HUD off: nothing hidden");
    g_photoActive = 0;
    run(L, "TppMain.OnUpdate()");

    // SNAKE: CLEAN = one ResetDirtyEffect per press, only in photo mode; flies hold the clock, put back on leaving
    g_photoActive = 1;
    InterlockedExchange(&g_phCleanReq, 1);
    run(L, "TppMain.OnUpdate() TppMain.OnUpdate()");
    check(lua_int(L, "cleans") == 1 && count_log("Snake cleaned") == 1 && g_phCleanReq == 0, "CLEAN: one shower per press");
    check(lua_str(L, "vars.passageSecondsSinceOutMB") == "5000", "flies GAME'S: clock untouched");
    g_phFlies = 1;
    run(L, "TppMain.OnUpdate()");
    check(lua_str(L, "vars.passageSecondsSinceOutMB") == "864000" && count_log("flies on; the game's time-away clock 5000") == 1,
        "flies ON: clock held high, the game's value logged");
    run(L, "vars.passageSecondsSinceOutMB = 3 TppMain.OnUpdate()");
    check(lua_str(L, "vars.passageSecondsSinceOutMB") == "864000", "flies ON: held every frame");
    g_phFlies = 2;
    run(L, "TppMain.OnUpdate()");
    check(lua_str(L, "vars.passageSecondsSinceOutMB") == "0", "flies OFF: clock at 0");
    g_photoActive = 0;   // leaving photo mode: the game's clock back (the panel still says OFF)
    run(L, "TppMain.OnUpdate()");
    check(lua_str(L, "vars.passageSecondsSinceOutMB") == "5000", "leaving photo mode: the game's clock put back");
    InterlockedExchange(&g_phCleanReq, 1);
    run(L, "TppMain.OnUpdate()");
    check(lua_int(L, "cleans") == 1, "CLEAN outside photo mode: nothing");
    g_phFlies = 0;
    g_phCleanReq = 0;
    run(L, "Player = nil");
    g_photoActive = 1;
    InterlockedExchange(&g_phCleanReq, 1);
    const size_t errs = count_log("photo lua: error");
    run(L, "TppMain.OnUpdate()");
    check(count_log("photo lua: error") == errs + 1 && lua_int(L, "gameLibUpdates") > 0,
        "no Player table: error logged, loop survives");
    g_photoActive = 0;
    run(L, "TppMain.OnUpdate()");

    // FOB: never joins the update list
    run(L, "fob = true TppMain.SetUpdateFunction(mission) fob = false");
    const int before = calls(L);
    g_photoActive = 1;
    g_phPauseWant = 1;
    run(L, "TppMain.OnUpdate()");
    check(calls(L) == before, "FOB mission: no pause module");

    lua_close(L);
    printf(g_fail ? "FAIL (%d)\n" : "ALL PASS\n", g_fail);
    return g_fail ? 1 : 0;
}
