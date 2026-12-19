// Offline test of the hitmarker Lua bridge (src/plugin/mgsvcs_hitlua.h) on stock Lua 5.1.5 (same lua_State layout and
// API as the game's): the bridge's real C code (hl_load -> protected inject -> MgsvCsHit.OnMessage -> MgsvCsHitLog)
// runs against a small imitation of the game's script side (Tpp._requireList, TppMain.SetMessageFunction /
// OnMessage exactly as in TppMain.lua, a game library that must keep getting its messages).
// Build + run: tests\emu\run_hitlua_emu.bat <lua-5.1.5\src dir>   (Lua source is not in the repo; lua.org, MIT)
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

// photo mode's pause module rides on the same bridge (ADR-0045); off here, tested in photolua_emu.cpp
static int g_photoEnable = 0;
static int g_photoActive = 0;
static volatile int g_phPauseWant = 0;
static volatile int g_phHideHud = 0;         // photo mode: hide the game HUD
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

static size_t count_log(const char* needle, size_t from = 0)
{
    size_t n = 0;
    for (size_t i = from; i < g_log.size(); ++i)
        n += g_log[i].find(needle) != std::string::npos;
    return n;
}

struct Src { const char* text; bool done; };
static const char* reader(lua_State*, void* data, size_t* size)
{
    Src* s = (Src*)data;
    if (s->done) { *size = 0; return NULL; }
    s->done = true;
    *size = strlen(s->text);
    return s->text;
}

// a script load the way the game's loaders do it, but through the bridge
static int game_load(lua_State* L, const char* text, const char* name)
{
    Src s = { text, false };
    return hl_load(L, reader, &s, name);
}

static void run(lua_State* L, const char* code)
{
    if (luaL_dostring(L, code) != 0)
    {
        printf("FAIL lua: %s\n", lua_tostring(L, -1));
        lua_pop(L, 1);
        ++g_fail;
    }
}

// the game's side, reduced: libraries, Tpp._requireList and TppMain's message plumbing (data1_dat TppMain.lua:373-401)
static const char* kGame =
    "Fox = { StrCode32 = function(s) local h = 0 for i = 1, #s do h = (h * 31 + s:byte(i)) % 4294967296 end return h end }\n"
    "vars = { missionCode = 30010 }\n"
    "TppMission = { IsFOBMission = function(c) return c == 50050 end }\n"
    "GameObject = { GetTypeIndex = function(id) return id == 77 and 2 or 7 end }\n"
    "TppEnemy = { got = 0 }\n"
    "function TppEnemy.OnMessage(sender, id, a0) TppEnemy.got = TppEnemy.got + 1 end\n"
    "TppRevenge = {}\n"
    "Tpp = { _requireList = { 'TppEnemy', 'TppRevenge' } }\n"
    "function Tpp.IsPlayer(id) return id == 0 end\n"
    "TppMain = {}\n"
    "local S, s = {}, 0\n"
    "function TppMain.SetMessageFunction() S = {} s = 0\n"
    "  for _, e in ipairs(Tpp._requireList) do if _G[e].OnMessage then s = s + 1 S[s] = _G[e].OnMessage end end end\n"
    "function TppMain.OnMessage(n, t, i, l, a, p) for e = 1, s do S[e](n, t, i, l, a, p, '') end end\n"
    "local sc = Fox.StrCode32\n"
    "function send(cls, msg, ...) TppMain.OnMessage(sc(cls), sc(msg), ...) end\n";

int main()
{
    lua_State* L = luaL_newstate();
    luaL_openlibs(L);
    g_hlLogLines = 1;       // [hitmarker] lua_log
    g_hmMarkerEnable = 1;   // [hitmarker] enable

    // what install does after the prologue checks, with the stock functions
    g_hlLoad = (HlLoadFn)lua_load;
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
    g_hlToboolean = (HlTobooleanFn)lua_toboolean;
    g_hlCall = (HlCallFn)lua_call;
    g_hlPcall = (HlPcallFn)lua_pcall;
    g_hlLoadbuffer = (HlLoadbufferFn)luaL_loadbuffer;

    printf("-- 1. loads before the game's libraries exist\n");
    int top = lua_gettop(L);
    check(game_load(L, "return 1", "=boot") == 0, "boot load succeeds");
    check(lua_gettop(L) == top + 1, "stack: exactly the loaded chunk added");
    check(hl_gettop(L) == lua_gettop(L), "inlined gettop matches lua_gettop");
    lua_settop(L, top);
    lua_getglobal(L, "MgsvCsHit");
    check(lua_isnil(L, -1), "nothing injected before Tpp exists");
    lua_pop(L, 1);

    printf("-- 2. libraries up, next script load injects\n");
    run(L, kGame);
    size_t mark = g_log.size();
    check(game_load(L, "local x = 1", "=mission") == 0, "mission load succeeds");
    lua_settop(L, top);
    check(count_log("added to Tpp._requireList (#1", mark) == 1, "logged: added #1");
    check(g_hlStatesInjected == 1, "chunk ran once for this state");
    game_load(L, "local y = 2", "=another");
    lua_settop(L, top);
    check(count_log("added to Tpp._requireList", mark) == 1, "second load: no duplicate add");
    run(L, "local n = 0 for _, e in ipairs(Tpp._requireList) do if e == 'MgsvCsHit' then n = n + 1 end end assert(n == 1, n)");

    printf("-- 3. messages after SetMessageFunction\n");
    run(L, "TppMain.SetMessageFunction()");
    mark = g_log.size();
    run(L, "send('GameObject', 'Damage', 77, 1234, 0)");                // soldier hit by player (attacker = arg2)
    run(L, "send('GameObject', 'HeadShot', 77, 1234, 0, 5)");
    run(L, "send('GameObject', 'Dead', 77, 0, nil, 1)");
    run(L, "send('GameObject', 'ChangePhase', 77, 1)");                 // not ours
    run(L, "send('Player', 'Damage', 0, 1, 2)");                        // other class
    check(count_log("hit lua #", mark) == 3, "three hit lines, nothing else");
    check(count_log("Damage      a0=77(0x4d) a1=1234(0x4d2) a2=0(0x0) a3=nil player_args=0x4 type(a0)=2", mark) == 1,
        "Damage line: args, player in arg2 (mask 0x4), type index");
    check(count_log("HeadShot    a0=77(0x4d) a1=1234(0x4d2) a2=0(0x0) a3=5(0x5) player_args=0x4", mark) == 1, "HeadShot line");
    check(count_log("Dead        a0=77(0x4d) a1=0(0x0) a2=nil a3=1(0x1) player_args=0x2", mark) == 1, "Dead line: player in arg1");
    run(L, "assert(TppEnemy.got == 5, TppEnemy.got)");                   // the game's library still gets everything

    printf("-- 4. game functions that throw must not escape\n");
    mark = g_log.size();
    run(L, "Tpp.IsPlayer = function() error('boom') end");
    run(L, "send('GameObject', 'Unconscious', 77, 0)");
    check(count_log("Unconscious a0=77(0x4d) a1=0(0x0) a2=nil a3=nil player_args=0x0", mark) == 1, "logged with mask 0");
    run(L, "GameObject = nil");
    run(L, "send('GameObject', 'Dying', 77)");
    check(count_log("Dying       a0=77(0x4d) a1=nil a2=nil a3=nil player_args=0x0 type(a0)=-1", mark) == 1, "logged with type -1");
    run(L, "MgsvCsHitLog = nil Fox.StrCode32 = nil");                     // even setup breaking stays inside
    run(L, "send('GameObject', 'Damage', 1, 2, 3)");
    run(L, "assert(TppEnemy.got == 8, TppEnemy.got)");
    run(L, "Tpp.IsPlayer = function(id) return id == 0 end GameObject = { GetTypeIndex = function() return 7 end }");

    printf("-- 5. Tpp rebuilt (reload): re-added on the next load\n");
    mark = g_log.size();
    run(L, "Tpp._requireList = { 'TppEnemy' }");
    game_load(L, "local z = 3", "=reload");
    lua_settop(L, top);
    check(count_log("added to Tpp._requireList (#2", mark) == 1, "re-added (#2)");
    check(g_hlStatesInjected == 1, "chunk not re-run");

    printf("-- 6. FOB\n");
    run(L, "vars.missionCode = 50050 Tpp._requireList = { 'TppEnemy' }");
    mark = g_log.size();
    game_load(L, "local f = 4", "=fob");
    lua_settop(L, top);
    check(count_log("added to Tpp._requireList", mark) == 0, "not added in FOB");
    run(L, "Tpp._requireList = { 'TppEnemy', 'MgsvCsHit' } TppMain.SetMessageFunction() send('GameObject', 'Damage', 77, 1, 0)");
    check(count_log("hit lua #", mark) == 0, "module in the list, still no hit lines in FOB");
    run(L, "vars.missionCode = 30010");

    printf("-- 7. a failing load keeps the game's error and stack\n");
    top = lua_gettop(L);
    int r = game_load(L, "this is not lua", "=bad");
    check(r == LUA_ERRSYNTAX, "syntax error code passed through");
    check(lua_gettop(L) == top + 1 && lua_isstring(L, -1), "error message on top, stack otherwise unchanged");
    lua_settop(L, top);

    printf("-- 7b. marker events from the bursts seen in game (FINDINGS 2026-10-14)\n");
    {
        HmEvt ev[kHmMaxEvents];
        // the player's gameId is 0; Tpp.IsPlayer must be true for it (in game it is also true for 4 and 366)
        run(L, "Tpp.IsPlayer = function(id) return id == 0 or id == 4 or id == 366 end");
        run(L, "Tpp._requireList = { 'TppEnemy', 'MgsvCsHit' } TppMain.SetMessageFunction()");
        g_hmCount = 0;
        run(L, "send('GameObject', 'Damage', 1093, 366, 0, 4)");
        int n = hm_snapshot(ev);
        check(n == 1 && ev[0].kind == kHmHit && !ev[0].echo, "body hit -> white");
        Sleep(20);
        run(L, "send('GameObject', 'Damage', 1223, 366, 0, 4) send('GameObject', 'Dead', 1223, 0, 1, 0)"
               " send('GameObject', 'Neutralize', 1223, 0, 0, 2) send('GameObject', 'HeadShot', 1223, 366, 0, 4)");
        n = hm_snapshot(ev);
        check(n == 2 && ev[1].kind == kHmKill && ev[1].echo, "Damage+Dead+HeadShot in one frame -> one red kill with the headshot ring");
        Sleep(20);
        run(L, "send('GameObject', 'Damage', 1087, 366, 0, 4) send('GameObject', 'Unconscious', 1087, 0, 3)"
               " send('GameObject', 'Neutralize', 1087, 0, 3, 2)");
        n = hm_snapshot(ev);
        check(n == 3 && ev[2].kind == kHmNonlethal && !ev[2].echo, "Damage+Unconscious -> blue");
        Sleep(20);
        run(L, "send('GameObject', 'Damage', 0, 500, 1093, 4)");                // a soldier shoots the player
        run(L, "send('GameObject', 'Damage', 0, 366, 0, 4)");                   // own grenade
        run(L, "send('GameObject', 'Dead', 1087, 1093, 0, 0)");                 // killed by someone else
        n = hm_snapshot(ev);
        check(n == 3, "no marker for hits on the player, own damage, or kills by others");
        for (int i = 0; i < 6; ++i)
        {
            Sleep(20);
            run(L, "send('GameObject', 'Damage', 1093, 366, 0, 4)");
        }
        n = hm_snapshot(ev);
        check(n == kHmMaxEvents && ev[n - 1].kind == kHmHit, "ring keeps the newest four");
        g_hmCount = 0;
    }

    printf("-- 8. a second Lua state is injected on its own\n");
    lua_State* L2 = luaL_newstate();
    luaL_openlibs(L2);
    luaL_dostring(L2, kGame);
    mark = g_log.size();
    game_load(L2, "local q = 5", "=state2");
    check(g_hlStatesInjected == 2, "second state injected");
    lua_close(L2);

    lua_close(L);
    printf("\n%s (%d failed)\n", g_fail ? "FAILED" : "ALL PASSED", g_fail);
    return g_fail ? 1 : 0;
}
