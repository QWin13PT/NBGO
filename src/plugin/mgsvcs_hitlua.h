// Hitmarker Lua bridge (ADR-0046, analysis/hitmarker_recon.md route N).
//
// Gets the game's hit messages (GameObject Damage / HeadShot / Dead / Unconscious / Neutralize / Dying) out of its Lua,
// into hit events for the overlay (mgsvcs_hitmarker.h) and optionally mgsvcs_core.log, without touching any game file:
//   1. The five `call/jmp lua_load` instructions in the exe (Fox's script loader tail-jump + four inside the Lua
//      library) are re-pointed at a near stub -> hl_load(). hl_load calls the real lua_load (whatever is at its
//      prologue: IHHook hooks it there, we never touch it) and then, on the same thread and Lua state:
//   2. in a protected call: register the C function MgsvCsHitLog, run kHlChunk once per Lua state, and call
//      MgsvCsHitEnsure(), which appends "MgsvCsHit" to Tpp._requireList when it is missing. TppMain.SetMessageFunction
//      (mission start, checkpoint reload) then hands every message to MgsvCsHit.OnMessage like to the game's own libs.
//   3. MgsvCsHit.OnMessage filters GameObject hit messages (pcall-protected, so it can never break the game's message
//      loop) and calls MgsvCsHitLog with the raw arguments, which writes one log line.
// Never in FOB: the module skips itself when TppMission.IsFOBMission(vars.missionCode).
// [hitmarker] sync_probe (off by default): a read-only status line once a second while a deploy waits in
// Seq_Mission_Prepare (FINDINGS "ACC deploy stall"); runs from photo mode's update entry (mgsvcs_photolua.h).
//
// Lua 5.1 C API addresses: IHHook (MIT, TinManTex/IHHook, kapuragu fork) table for 1.0.15.4 EN, checked against the
// exe with tools/verify_lua_addresses.py (analysis/frames/lua_api_addresses_1_0_15_4.md). Each function's first
// bytes are compared before use; any mismatch = nothing patched.
//
// Included once by mgsvcs_core.cpp after mgsvcs_photo.h; uses log_core and ll_readable.

typedef struct lua_State lua_State;
typedef int (*HlCFunction)(lua_State* L);
typedef const char* (*HlReader)(lua_State* L, void* data, size_t* size);

typedef int (*HlLoadFn)(lua_State* L, HlReader reader, void* data, const char* chunkname);
typedef void (*HlSettopFn)(lua_State* L, int idx);
typedef void (*HlPushvalueFn)(lua_State* L, int idx);
typedef void (*HlPushstringFn)(lua_State* L, const char* s);
typedef void (*HlPushnumberFn)(lua_State* L, double n);
typedef void (*HlPushcclosureFn)(lua_State* L, HlCFunction fn, int n);
typedef void (*HlRawgetFn)(lua_State* L, int idx);
typedef void (*HlRawsetFn)(lua_State* L, int idx);
typedef int (*HlTypeFn)(lua_State* L, int idx);
typedef const char* (*HlTolstringFn)(lua_State* L, int idx, size_t* len);
typedef double (*HlTonumberFn)(lua_State* L, int idx);
typedef int (*HlTobooleanFn)(lua_State* L, int idx);
typedef void (*HlCallFn)(lua_State* L, int nargs, int nresults);
typedef int (*HlPcallFn)(lua_State* L, int nargs, int nresults, int errfunc);
typedef int (*HlLoadbufferFn)(lua_State* L, const char* buf, size_t len, const char* name);

static const int kHlGlobalsIndex = -10002;   // LUA_GLOBALSINDEX (index2adr compares against it, exe+1a136a0)
enum { kHlTNil = 0, kHlTBoolean = 1, kHlTNumber = 3, kHlTString = 4, kHlTTable = 5, kHlTFunction = 6 };

struct HlFunc
{
    const char* name;
    unsigned rva;
    const char* prologue;   // first 8 bytes in 1.0.15.4 ("" = not checked: IHHook patches this prologue)
    void** slot;
};

static HlLoadFn g_hlLoad;
static HlSettopFn g_hlSettop;
static HlPushvalueFn g_hlPushvalue;
static HlPushstringFn g_hlPushstring;
static HlPushnumberFn g_hlPushnumber;
static HlPushcclosureFn g_hlPushcclosure;
static HlRawgetFn g_hlRawget;
static HlRawsetFn g_hlRawset;
static HlTypeFn g_hlType;
static HlTolstringFn g_hlTolstring;
static HlTonumberFn g_hlTonumber;
static HlTobooleanFn g_hlToboolean;
static HlCallFn g_hlCall;
static HlPcallFn g_hlPcall;
static HlLoadbufferFn g_hlLoadbuffer;

static const HlFunc kHlFuncs[] = {
    { "lua_load", 0x1a11500, "", (void**)&g_hlLoad },
    { "lua_settop", 0x1a11f70, "85 d2 78 42 4c 63 c2 48", (void**)&g_hlSettop },
    { "lua_pushvalue", 0x1a119d0, "48 83 ec 28 4c 8b d1 e8", (void**)&g_hlPushvalue },
    { "lua_pushstring", 0x1a11970, "48 85 d2 75 0d 48 8b 41", (void**)&g_hlPushstring },
    { "lua_pushnumber", 0x1a11950, "48 8b 41 10 f2 0f 11 08", (void**)&g_hlPushnumber },
    { "lua_pushcclosure", 0x1a11770, "48 89 5c 24 08 48 89 74", (void**)&g_hlPushcclosure },
    { "lua_rawget", 0x1a11aa0, "40 53 48 83 ec 20 48 8b", (void**)&g_hlRawget },
    { "lua_rawset", 0x1a11b20, "48 89 5c 24 08 48 89 74", (void**)&g_hlRawset },
    { "lua_type", 0x1a12300, "48 83 ec 28 e8 97 13 00", (void**)&g_hlType },
    { "lua_tolstring", 0x1a12150, "48 89 5c 24 08 48 89 74", (void**)&g_hlTolstring },
    { "lua_tonumber", 0x1a121f0, "48 83 ec 38 e8 a7 14 00", (void**)&g_hlTonumber },
    { "lua_toboolean", 0x1a120c0, "48 83 ec 28 e8 d7 15 00", (void**)&g_hlToboolean },
    { "lua_call", 0x1a10cc0, "48 89 5c 24 08 57 48 83", (void**)&g_hlCall },
    { "lua_pcall", 0x1a116c0, "", (void**)&g_hlPcall },
    { "luaL_loadbuffer", 0x1a178e0, "48 83 ec 38 48 89 54 24", (void**)&g_hlLoadbuffer },
};

// the five places the exe enters lua_load (opcode E8 call / E9 tail jump, rel32 to exe+1a11500)
struct HlSite
{
    unsigned rva;
    unsigned char opcode;
    const char* what;
};
static const HlSite kHlSites[] = {
    { 0x0bf30e4, 0xE9, "Fox script loader" },
    { 0x1a178fa, 0xE8, "luaL_loadbuffer" },
    { 0x1a17aa3, 0xE8, "luaL_loadfile" },
    { 0x1a17b5d, 0xE8, "luaL_loadstring?" },
    { 0x1a2e411, 0xE8, "base lib load" },
};

static int g_hlEnable = 0;                 // [hitmarker] lua_log
static int g_dogLuaTest = 0;               // [ridgeback] puppy_test (mgsvcs_dog.h, archived route A test)
static volatile LONG g_hlSitesPatched = 0;
static volatile LONG g_hlStatesInjected = 0;
static volatile LONG g_hlListAdds = 0;
static volatile LONG g_hlErrors = 0;
static volatile LONG g_hlMessages = 0;
static __declspec(thread) int t_hlBusy = 0;
static int g_hlSyncProbe = 0;              // [hitmarker] sync_probe (ACC deploy stall diagnostic, read-only)
static DWORD g_hlSyncLast = 0;             // GetTickCount of the last read the probe was let through
static int g_hlSyncActive = 0;             // the last read was in Seq_Mission_Prepare / with the MB sync reserved
static int g_hlSyncRunning = 0;            // MgsvCsSyncProbe has been called (it is in a mission's update list)
static LONG g_hlSyncLines = 0;
static const LONG kHlSyncMaxLines = 3600;  // one hour of stall at one line a second

// The module. Runs inside the game's Lua. Everything that calls game functions is pcall-protected.
static const char kHlChunk[] =
    "local log = MgsvCsHitLog\n"
    "local M = {}\n"
    "local GO, names\n"
    "local function setup()\n"
    "  local sc = Fox.StrCode32\n"
    "  GO = sc('GameObject')\n"
    "  names = {}\n"
    "  for _, n in ipairs({'Damage', 'HeadShot', 'Dead', 'Unconscious', 'Neutralize', 'Dying'}) do names[sc(n)] = n end\n"
    "end\n"
    "local function isFob()\n"
    "  if rawget(_G, 'TppMission') == nil then return false end\n"   // early loads: no error for IHHook to log
    "  local ok, r = pcall(function() return TppMission.IsFOBMission(vars.missionCode) end)\n"
    "  return ok and r\n"
    "end\n"
    "local function isPlayer(id)\n"
    "  if type(id) ~= 'number' then return 0 end\n"
    "  local ok, r = pcall(function() return Tpp.IsPlayer(id) end)\n"
    "  return (ok and r) and 1 or 0\n"
    "end\n"
    "local function typeIndex(id)\n"
    "  if type(id) ~= 'number' then return -1 end\n"
    "  local ok, r = pcall(function() return GameObject.GetTypeIndex(id) end)\n"
    "  return (ok and type(r) == 'number') and r or -1\n"
    "end\n"
    "local function handle(sender, msgId, a0, a1, a2, a3)\n"
    "  if not GO then setup() end\n"
    "  if sender ~= GO then return end\n"
    "  local n = names[msgId]\n"
    "  if not n or isFob() then return end\n"
    "  local mask = isPlayer(a0) + 2 * isPlayer(a1) + 4 * isPlayer(a2) + 8 * isPlayer(a3)\n"
    "  log(n, a0, a1, a2, a3, mask, typeIndex(a0))\n"
    "end\n"
    "function M.OnMessage(sender, msgId, a0, a1, a2, a3)\n"
    "  pcall(handle, sender, msgId, a0, a1, a2, a3)\n"
    "end\n"
    "rawset(_G, 'MgsvCsHit', M)\n"
    "rawset(_G, 'MgsvCsHitEnsure', function()\n"
    "  local T = rawget(_G, 'Tpp')\n"
    "  if type(T) ~= 'table' or type(T._requireList) ~= 'table' then return 0 end\n"
    "  if isFob() then return 3 end\n"
    "  for _, n in ipairs(T._requireList) do if n == 'MgsvCsHit' then return 1 end end\n"
    "  T._requireList[#T._requireList + 1] = 'MgsvCsHit'\n"
    "  return 2\n"
    "end)\n"
    // [hitmarker] sync_probe (FINDINGS, ACC deploy stall): only reads, never sets, starts or skips anything.
    // MgsvCsSyncDue / MgsvCsSyncLog exist only while the probe is on; MgsvCsPhoto.OnUpdate (mgsvcs_photolua.h) calls
    // MgsvCsSyncProbe every frame and the plugin lets one read through per second.
    "local sdue, slog = rawget(_G, 'MgsvCsSyncDue'), rawget(_G, 'MgsvCsSyncLog')\n"
    "if sdue and slog then\n"
    "  local function get(t, k)\n"
    "    if t == nil then return nil end\n"
    "    local ok, r = pcall(function() return t[k] end)\n"
    "    if ok then return r end\n"
    "    return 'error'\n"
    "  end\n"
    "  local function ask(t, k)\n"
    "    local f = get(t, k)\n"
    "    if f == nil or f == 'error' then return f end\n"
    "    local ok, r = pcall(f)\n"
    "    if ok then return r end\n"
    "    return 'error'\n"
    "  end\n"
    "  local function probe()\n"
    "    if sdue() ~= 1 or isFob() then return end\n"
    "    local mv, gv = rawget(_G, 'mvars'), rawget(_G, 'gvars')\n"
    "    local seq, st = get(mv, 'seq_currentSequence'), get(mv, 'seq_missionPrepareState')\n"
    "    local reserved = get(gv, 'reservedMissionStartMbSync')\n"
    "    local stName = get(get(rawget(_G, 'TppSequence'), 'MISSION_PREPARE_STATE'), st)\n"
    "    if seq ~= 'Seq_Mission_Prepare' and reserved ~= true and reserved ~= 1 then\n"
    "      slog(0, seq, st, stName, reserved)\n"
    "      return\n"
    "    end\n"
    "    local MB = rawget(_G, 'TppMotherBaseManagement')\n"
    "    slog(1, seq, st, stName, reserved, ask(MB, 'IsEndedSyncControl'), ask(MB, 'IsResultSuccessedSyncControl'),\n"
    "      ask(rawget(_G, 'TppNetworkUtil'), 'IsSessionConnect'), ask(rawget(_G, 'TppMission'), 'CanStart'),\n"
    "      ask(rawget(_G, 'Mission'), 'GetTextureLoadedRate'))\n"
    "  end\n"
    "  rawset(_G, 'MgsvCsSyncProbe', function() pcall(probe) end)\n"
    "end\n";

static double hl_now_ms(void)
{
    static LARGE_INTEGER freq;
    LARGE_INTEGER now;
    if (freq.QuadPart == 0)
    {
        QueryPerformanceFrequency(&freq);
    }
    QueryPerformanceCounter(&now);
    return (double)now.QuadPart * 1000.0 / (double)freq.QuadPart;
}

// lua_gettop is inlined in this exe: (L->top - L->base) / sizeof(TValue), top at +0x10, base at +0x18
static int hl_gettop(lua_State* L)
{
    const char* top = *(const char* const*)((const char*)L + 0x10);
    const char* base = *(const char* const*)((const char*)L + 0x18);
    return (int)((top - base) >> 4);
}

static void hl_arg_text(lua_State* L, int idx, char* out, size_t cap)
{
    int t = g_hlType(L, idx);
    if (t == kHlTNumber)
    {
        double v = g_hlTonumber(L, idx);
        if (v == (double)(long long)v && v >= -2147483648.0 && v <= 4294967295.0)
        {
            sprintf_s(out, cap, "%lld(0x%llx)", (long long)v, (unsigned long long)(long long)v & 0xffffffffull);
        }
        else
        {
            sprintf_s(out, cap, "%g", v);
        }
    }
    else if (t == kHlTBoolean)
    {
        sprintf_s(out, cap, "%s", g_hlToboolean(L, idx) ? "true" : "false");
    }
    else if (t == kHlTString)
    {
        const char* s = g_hlTolstring(L, idx, NULL);
        sprintf_s(out, cap, "'%.40s'", s ? s : "");
    }
    else if (t == kHlTNil || t < 0)
    {
        sprintf_s(out, cap, "nil");
    }
    else
    {
        sprintf_s(out, cap, "<type %d>", t);
    }
}

// ---- hit events for the overlay (mgsvcs_hitmarker.h) ----
// Written on the game's script thread, read on the render thread, under g_hmLock. Kinds = HM_KIND_* in hitmarker.hlsli.
enum { kHmHit = 0, kHmHeadshot = 1, kHmKill = 2, kHmNonlethal = 3, kHmMaxEvents = 4 };
static const double kHmBurstMs = 8.0;   // messages this close are one shot (in game a kill is Damage, Dead, HeadShot < 1 ms)

struct HmEvt
{
    double t_ms;    // hl_now_ms() when the shot's first message arrived (the kill upgrade restarts it)
    int kind;
    int echo;       // a HeadShot message was part of the burst
};
static SRWLOCK g_hmLock = SRWLOCK_INIT;
static HmEvt g_hmEvents[kHmMaxEvents];   // oldest first
static int g_hmCount = 0;
static int g_hmMarkerEnable = 0;         // [hitmarker] enable (the overlay; needs the bridge)
static int g_hlLogLines = 0;             // [hitmarker] lua_log (one log line per message)
static float g_hmSize = 1.0f;            // [hitmarker] size (1 = the approved look at 1080p, scaled with screen height)
static float g_hmOpacity = 1.0f;         // [hitmarker] opacity

static int hm_rank(int kind)
{
    return kind == kHmKill ? 3 : kind == kHmNonlethal ? 2 : kind == kHmHeadshot ? 1 : 0;
}

// One classified message from the player. headshot = a HeadShot message (kind is then decided by the burst).
static void hm_push(int kind, int headshot)
{
    double now = hl_now_ms();
    AcquireSRWLockExclusive(&g_hmLock);
    HmEvt* last = g_hmCount > 0 ? &g_hmEvents[g_hmCount - 1] : NULL;
    if (last != NULL && now - last->t_ms < kHmBurstMs)
    {
        if (headshot)
        {
            last->echo = 1;
            if (hm_rank(last->kind) < hm_rank(kHmHeadshot))
            {
                last->kind = kHmHeadshot;
            }
        }
        else if (hm_rank(kind) > hm_rank(last->kind))
        {
            last->kind = kind;      // a hit becoming a kill / knock-down re-pops
            last->t_ms = now;
        }
    }
    else
    {
        if (g_hmCount == kHmMaxEvents)
        {
            memmove(&g_hmEvents[0], &g_hmEvents[1], sizeof(HmEvt) * (kHmMaxEvents - 1));
            --g_hmCount;
        }
        HmEvt e = { now, headshot ? kHmHeadshot : kind, headshot };
        g_hmEvents[g_hmCount++] = e;
    }
    ReleaseSRWLockExclusive(&g_hmLock);
}

// Copy for the renderer. Returns the count.
static int hm_snapshot(HmEvt* out)
{
    AcquireSRWLockShared(&g_hmLock);
    int n = g_hmCount;
    memcpy(out, g_hmEvents, sizeof(HmEvt) * (size_t)n);
    ReleaseSRWLockShared(&g_hmLock);
    return n;
}

// Classify one message. Argument positions are from the in-game log of 2026-10-14 (FINDINGS "Hit messages ... in
// game"): the attacker is arg 2 of Damage / HeadShot and arg 1 of Dead / Unconscious; Tpp.IsPlayer is only meaningful
// on that argument (mask bit per arg). The target must not be the player (own grenade).
static void hm_classify(const char* name, int playerMask)
{
    int attackerIsPlayer;
    if (playerMask & 1)
    {
        return;
    }
    if (strcmp(name, "Damage") == 0 || strcmp(name, "HeadShot") == 0)
    {
        attackerIsPlayer = (playerMask & 4) != 0;
        if (attackerIsPlayer)
        {
            hm_push(kHmHit, name[0] == 'H');
        }
    }
    else if (strcmp(name, "Dead") == 0 || strcmp(name, "Unconscious") == 0)
    {
        attackerIsPlayer = (playerMask & 2) != 0;
        if (attackerIsPlayer)
        {
            hm_push(name[1] == 'e' ? kHmKill : kHmNonlethal, 0);
        }
    }
    // Neutralize / Dying: always arrive with Dead / Unconscious, nothing to add
}

// MgsvCsHitLog(name, a0, a1, a2, a3, playerMask, typeIndexOfA0)
static int hl_log_cf(lua_State* L)
{
    char a[4][48];
    char line[400];
    const char* name = g_hlType(L, 1) == kHlTString ? g_hlTolstring(L, 1, NULL) : "?";
    int mask = g_hlType(L, 6) == kHlTNumber ? (int)g_hlTonumber(L, 6) : 0;
    if (g_hmMarkerEnable && name != NULL)
    {
        hm_classify(name, mask);
    }
    if (!g_hlLogLines)
    {
        return 0;
    }
    for (int i = 0; i < 4; ++i)
    {
        hl_arg_text(L, 2 + i, a[i], sizeof(a[i]));
    }
    LONG n = InterlockedIncrement(&g_hlMessages);
    sprintf_s(line, sizeof(line),
        "mgsvcs_core: hit lua #%ld t=%.1f ms tid=%lu %-11s a0=%s a1=%s a2=%s a3=%s player_args=0x%x type(a0)=%d",
        n, hl_now_ms(), GetCurrentThreadId(), name, a[0], a[1], a[2], a[3],
        g_hlType(L, 6) == kHlTNumber ? (int)g_hlTonumber(L, 6) : -1,
        g_hlType(L, 7) == kHlTNumber ? (int)g_hlTonumber(L, 7) : -99);
    log_core(line);
    return 0;
}

// ---- [hitmarker] sync_probe: is the deploy waiting on the Mother Base server sync? (FINDINGS "ACC deploy stall") ----
// Runs on the game's Lua thread only (MgsvCsPhoto.OnUpdate), so the state below needs no lock.

// MgsvCsSyncDue() -> 1 at most once per second (the probe reads the game's state only then), else 0
static int hl_sync_due_cf(lua_State* L)
{
    const DWORD now = GetTickCount();
    int due = g_hlSyncLast == 0 || now - g_hlSyncLast >= 1000;
    if (!g_hlSyncRunning)
    {
        g_hlSyncRunning = 1;
        log_core("mgsvcs_core: sync probe: running (called every frame from the mission's update list)");
    }
    if (due)
    {
        g_hlSyncLast = now;
    }
    g_hlPushnumber(L, due ? 1.0 : 0.0);
    return 1;
}

// one probe value: booleans 1 / 0, numbers %g, strings as they are, nil
static void hl_sync_val(lua_State* L, int idx, char* out, size_t cap)
{
    const int t = g_hlType(L, idx);
    if (t == kHlTBoolean)
    {
        _snprintf_s(out, cap, _TRUNCATE, "%d", g_hlToboolean(L, idx) ? 1 : 0);
    }
    else if (t == kHlTNumber)
    {
        _snprintf_s(out, cap, _TRUNCATE, "%g", g_hlTonumber(L, idx));
    }
    else if (t == kHlTString)
    {
        const char* s = g_hlTolstring(L, idx, NULL);
        _snprintf_s(out, cap, _TRUNCATE, "%.40s", s ? s : "");
    }
    else if (t == kHlTNil || t < 0)
    {
        _snprintf_s(out, cap, _TRUNCATE, "nil");
    }
    else
    {
        _snprintf_s(out, cap, _TRUNCATE, "<type %d>", t);
    }
}

// MgsvCsSyncLog(active, seq, state, stateName, reserved [, ended, success, session, canStart, texRate])
// active = 1: one line (the read the probe was let through this second). active = 0: one closing line after the
// last active one, then nothing until the next prepare / reserved sync. t = GetTickCount, the clock of the
// "watch binds t=" lines that tools/acc_deploy_times.py reads.
static int hl_sync_log_cf(lua_State* L)
{
    char v[9][48];
    char line[400];
    const int active = g_hlType(L, 1) == kHlTNumber && g_hlTonumber(L, 1) == 1.0;
    if (!active && !g_hlSyncActive)
    {
        return 0;
    }
    g_hlSyncActive = active;
    if (g_hlSyncLines >= kHlSyncMaxLines)
    {
        return 0;
    }
    for (int i = 0; i < 9; ++i)
    {
        hl_sync_val(L, 2 + i, v[i], sizeof(v[i]));
    }
    ++g_hlSyncLines;
    if (!active)
    {
        _snprintf_s(line, sizeof(line), _TRUNCATE,
            "mgsvcs_core: sync probe t=%lu left: seq=%s prepare=%s(%s) reserved=%s",
            (unsigned long)GetTickCount(), v[0], v[1], v[2], v[3]);
    }
    else
    {
        _snprintf_s(line, sizeof(line), _TRUNCATE,
            "mgsvcs_core: sync probe t=%lu seq=%s prepare=%s(%s) reserved=%s ended=%s success=%s session=%s "
            "can_start=%s tex=%s",
            (unsigned long)GetTickCount(), v[0], v[1], v[2], v[3], v[4], v[5], v[6], v[7], v[8]);
    }
    log_core(line);
    if (g_hlSyncLines == kHlSyncMaxLines)
    {
        log_core("mgsvcs_core: sync probe: 3600 lines written, quiet for the rest of this session");
    }
    return 0;
}

static void hl_rawget_global(lua_State* L, int g, const char* key)
{
    g_hlPushstring(L, key);
    g_hlRawget(L, g);
}

// Runs under lua_pcall. Returns one value: Ensure()'s code (number) or a load error (string).
static int hl_inject_cf(lua_State* L)
{
    int g;
    g_hlPushvalue(L, kHlGlobalsIndex);
    g = hl_gettop(L);
    hl_rawget_global(L, g, "MgsvCsHitEnsure");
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
        g_hlPushstring(L, "MgsvCsHitLog");
        g_hlPushcclosure(L, hl_log_cf, 0);
        g_hlRawset(L, g);
        if (g_hlSyncProbe)
        {
            g_hlPushstring(L, "MgsvCsSyncDue");
            g_hlPushcclosure(L, hl_sync_due_cf, 0);
            g_hlRawset(L, g);
            g_hlPushstring(L, "MgsvCsSyncLog");
            g_hlPushcclosure(L, hl_sync_log_cf, 0);
            g_hlRawset(L, g);
        }
        if (g_hlLoadbuffer(L, kHlChunk, sizeof(kHlChunk) - 1, "=mgsvcs_hitlua") != 0)
        {
            return 1;               // error message string
        }
        g_hlCall(L, 0, 0);
        InterlockedIncrement(&g_hlStatesInjected);
        if (g_hlSyncProbe)
        {
            char line[200];
            _snprintf_s(line, sizeof(line), _TRUNCATE,
                "mgsvcs_core: sync probe: armed (Lua state %p); reads once a second in Seq_Mission_Prepare or while"
                " the MB sync is reserved", (void*)L);
            log_core(line);
        }
        hl_rawget_global(L, g, "MgsvCsHitEnsure");
    }
    g_hlCall(L, 0, 1);
    return 1;
}

static void photo_lua_after_load(lua_State* L);   // mgsvcs_photolua.h (ADR-0045 photo pause)
static void bike_spawn_after_load(lua_State* L);   // mgsvcs_bikespawn.h (motorcycle spawn recon)
static void (*g_hlAfterLoadExtra)(lua_State* L) = NULL;   // set by mgsvcs_dog.h when [ridgeback] puppy_test = 1
static void fps_cam_lua_after_load(lua_State* L);           // mgsvcs_fps_cam.h (included later)
static int fps_cam_wants_lua(void);                         // mgsvcs_fps_cam.h: [fps] camera = 1

static void hl_after_load(lua_State* L)
{
    int top;
    int err;
    if (t_hlBusy || L == NULL)
    {
        return;
    }
    t_hlBusy = 1;
    top = hl_gettop(L);
    g_hlPushcclosure(L, hl_inject_cf, 0);
    err = g_hlPcall(L, 0, 1, 0);
    if (err != 0 || g_hlType(L, -1) == kHlTString)
    {
        if (InterlockedIncrement(&g_hlErrors) <= 10)
        {
            char line[400];
            const char* msg = g_hlType(L, -1) == kHlTString ? g_hlTolstring(L, -1, NULL) : "(no message)";
            sprintf_s(line, sizeof(line), "mgsvcs_core: hit lua: inject error %d: %.300s", err, msg ? msg : "");
            log_core(line);
        }
    }
    else if (g_hlType(L, -1) == kHlTNumber)
    {
        int code = (int)g_hlTonumber(L, -1);
        if (code == 2)
        {
            char line[200];
            LONG n = InterlockedIncrement(&g_hlListAdds);
            sprintf_s(line, sizeof(line),
                "mgsvcs_core: hit lua: MgsvCsHit added to Tpp._requireList (#%ld, Lua state %p, tid %lu, states injected %ld)"
                " - messages start at the next mission start / checkpoint load",
                n, (void*)L, GetCurrentThreadId(), g_hlStatesInjected);
            log_core(line);
        }
    }
    g_hlSettop(L, top);
    photo_lua_after_load(L);   // ADR-0045: photo mode pause module, same thread and state
    fps_cam_lua_after_load(L); // ADR-0076 F1: first-person camera module ([fps] camera, off)
    bike_spawn_after_load(L);  // motorcycle side project: spawn recon (developer tests button)
    if (g_hlAfterLoadExtra != NULL)
    {
        g_hlAfterLoadExtra(L);   // Ridgeback side project (archived puppy test)
    }
    t_hlBusy = 0;
}

// what the five call sites now reach (through the near stub)
static int hl_load(lua_State* L, HlReader reader, void* data, const char* chunkname)
{
    int r = g_hlLoad(L, reader, data, chunkname);
    hl_after_load(L);
    return r;
}

static int hl_bytes_match(const unsigned char* p, const char* hex)
{
    while (*hex)
    {
        unsigned v = 0;
        int n = 0;
        if (sscanf_s(hex, "%2x%n", &v, &n) != 1)
        {
            return 0;
        }
        if (*p++ != (unsigned char)v)
        {
            return 0;
        }
        hex += n;
        while (*hex == ' ')
        {
            ++hex;
        }
    }
    return 1;
}

// a hook's first instruction: jmp rel32 (MinHook) or jmp [rip+x] (absolute)
static int hl_is_jump(const unsigned char* p)
{
    return p[0] == 0xE9 || (p[0] == 0xFF && p[1] == 0x25);
}

// executable memory within +-2 GB of the exe, below its image, for the rel32 call sites
static unsigned char* hl_alloc_near(unsigned char* base)
{
    for (unsigned long long d = 0x10000; d < 0x70000000ull; d += 0x10000)
    {
        void* want = base - d;
        void* p = VirtualAlloc(want, 0x1000, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
        if (p != NULL)
        {
            return (unsigned char*)p;
        }
    }
    return NULL;
}

static DWORD WINAPI hl_install_thread(LPVOID param)
{
    unsigned char* base = (unsigned char*)GetModuleHandleW(NULL);
    unsigned char* stub;
    char line[300];
    int ok = 0;
    (void)param;
    // the code may be unpacked after we load: wait up to a minute for the expected prologues. A prologue that is a
    // jump instead is another mod's hook (IHHook hooks luaL_loadbuffer, lua_load, lua_pcall, lua_error ... on 1.0.15.4);
    // we only call these functions, so going through that hook is what the game itself does.
    size_t bad = 0;
    for (int tries = 0; tries < 120 && !ok; ++tries)
    {
        ok = 1;
        for (size_t i = 0; i < sizeof(kHlFuncs) / sizeof(kHlFuncs[0]); ++i)
        {
            const unsigned char* f = base + kHlFuncs[i].rva;
            if (!ll_readable(f, 8) ||
                (kHlFuncs[i].prologue[0] && !hl_bytes_match(f, kHlFuncs[i].prologue) && !hl_is_jump(f)))
            {
                ok = 0;
                bad = i;
                break;
            }
        }
        if (!ok)
        {
            Sleep(500);
        }
    }
    if (!ok)
    {
        const unsigned char* f = base + kHlFuncs[bad].rva;
        int readable = ll_readable(f, 8);
        sprintf_s(line, sizeof(line),
            "mgsvcs_core: hit lua: %s at exe+%x is not what 1.0.15.4 has (%s: %02x %02x %02x %02x %02x %02x %02x %02x), nothing patched",
            kHlFuncs[bad].name, kHlFuncs[bad].rva, readable ? "bytes" : "unreadable", readable ? f[0] : 0, readable ? f[1] : 0,
            readable ? f[2] : 0, readable ? f[3] : 0, readable ? f[4] : 0, readable ? f[5] : 0, readable ? f[6] : 0,
            readable ? f[7] : 0);
        log_core(line);
        return 0;
    }
    for (size_t i = 0; i < sizeof(kHlFuncs) / sizeof(kHlFuncs[0]); ++i)
    {
        const unsigned char* f = base + kHlFuncs[i].rva;
        if (hl_is_jump(f))
        {
            sprintf_s(line, sizeof(line), "mgsvcs_core: hit lua: %s is hooked by another mod (calls go through its hook)",
                kHlFuncs[i].name);
            log_core(line);
        }
    }
    for (size_t i = 0; i < sizeof(kHlFuncs) / sizeof(kHlFuncs[0]); ++i)
    {
        *kHlFuncs[i].slot = (void*)(base + kHlFuncs[i].rva);
    }
    stub = hl_alloc_near(base);
    if (stub == NULL)
    {
        log_core("mgsvcs_core: hit lua: no memory near the exe for the stub, nothing patched");
        return 0;
    }
    {
        unsigned long long dst = (unsigned long long)(void*)&hl_load;
        stub[0] = 0xFF;   // jmp [rip+0]
        stub[1] = 0x25;
        memset(stub + 2, 0, 4);
        memcpy(stub + 6, &dst, 8);
        FlushInstructionCache(GetCurrentProcess(), stub, 14);
    }
    for (size_t i = 0; i < sizeof(kHlSites) / sizeof(kHlSites[0]); ++i)
    {
        unsigned char* s = base + kHlSites[i].rva;
        int rel;
        long long reach;
        DWORD old = 0;
        if (!ll_readable(s, 5) || s[0] != kHlSites[i].opcode)
        {
            sprintf_s(line, sizeof(line), "mgsvcs_core: hit lua: %s site exe+%x: unexpected opcode, skipped",
                kHlSites[i].what, kHlSites[i].rva);
            log_core(line);
            continue;
        }
        memcpy(&rel, s + 1, 4);
        if (s + 5 + rel != (unsigned char*)(void*)g_hlLoad)
        {
            sprintf_s(line, sizeof(line), "mgsvcs_core: hit lua: %s site exe+%x does not reach lua_load (patched by someone else?), skipped",
                kHlSites[i].what, kHlSites[i].rva);
            log_core(line);
            continue;
        }
        reach = (long long)(stub - (s + 5));
        if (reach < -0x80000000ll || reach > 0x7fffffffll)
        {
            log_core("mgsvcs_core: hit lua: stub out of rel32 reach, skipped");
            continue;
        }
        rel = (int)reach;
        if (!VirtualProtect(s, 5, PAGE_EXECUTE_READWRITE, &old))
        {
            sprintf_s(line, sizeof(line), "mgsvcs_core: hit lua: %s site: VirtualProtect failed, skipped", kHlSites[i].what);
            log_core(line);
            continue;
        }
        memcpy(s + 1, &rel, 4);
        VirtualProtect(s, 5, old, &old);
        FlushInstructionCache(GetCurrentProcess(), s, 5);
        InterlockedIncrement(&g_hlSitesPatched);
        sprintf_s(line, sizeof(line), "mgsvcs_core: hit lua: %s site exe+%x now enters through the bridge", kHlSites[i].what,
            kHlSites[i].rva);
        log_core(line);
    }
    sprintf_s(line, sizeof(line), "mgsvcs_core: hit lua: %ld of 5 lua_load sites patched", g_hlSitesPatched);
    log_core(line);
    return 0;
}

static void hitlua_start(void)
{
    g_hlEnable = g_hmMarkerEnable || g_hlLogLines || g_photoEnable || g_dogLuaTest || g_bikeSpawnProbe   // photo pause / Ridgeback puppy test use it too
        || g_hlSyncProbe                                                                                 // ACC deploy stall probe
        || fps_cam_wants_lua();                                                                          // ADR-0076 F1 camera
    if (g_hlEnable)
    {
        CreateThread(NULL, 0, hl_install_thread, NULL, 0, NULL);
    }
}
