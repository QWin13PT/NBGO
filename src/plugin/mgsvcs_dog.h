// Ridgeback side project (analysis/ridgeback_recon.md): the Ground Zeroes guard dog as a second D-Dog.
//
// Route B (human 2026-10-14: "another D-Dog with this dog model, two dog companions to choose from", picked from our
// menu): the exe keeps the eight D-Dog pack hashes in a data table (.data2, RVA 0x2a73e20, one slot per suit:
// buddy_dog2_00/01/02/03/04/00/00/00.fpk as GzsTool HashFileNameWithExtension; the loader swaps the extension bits
// for the .fpkd). With GAMEPLAY > BUDDY DOG = RIDGEBACK we write the hash of our pack buddy_rdg2_00.fpk
// (tools/ridgeback_build.py, SnakeBite) into all eight slots; D-DOG writes the stock values back. Nothing in a game
// file changes; the next dog load (sortie / mission start) takes the choice. The eight stock values are checked
// before any write (another exe build = nothing written), and RIDGEBACK is only offered when SnakeBite's
// snakebite.xml lists the pack (a missing pack would stall the buddy load).
//
// Archived (route A test T0, never run in game): [ridgeback] puppy_test = 1 loads the Mother Base puppy into free
// roam through the game's Lua and logs its distance to Snake:
//   1. The hitmarker's Lua bridge (mgsvcs_hitlua.h, ADR-0046) calls dog_lua_after_load() (its g_hlAfterLoadExtra hook)
//      after every lua_load on the game's Lua thread. Once per Lua state that registers MgsvCsDogLog / MgsvCsDogPack
//      and runs kDogLuaChunk.
//   2. The chunk wraps TppMissionList.GetMissionPackagePath and hands the wrapper to Mission.SetMissionPackagePathFunc
//      (what TppMissionList does at boot), so free roam (30010 Afghanistan, 30020 Africa) also loads [ridgeback] pack.
//   3. It wraps TppMain.SetUpdateFunction (like photo mode) so MgsvCsDog.OnUpdate runs every frame: ~6 s after the
//      mission starts it places the puppy 2 m from Snake (Warp, else SetPosition; both logged), then logs the
//      puppy's distance to Snake every ~5 s for ~10 minutes. Everything is pcall-protected; never in FOB.
//
// Included once by mgsvcs_core.cpp right after mgsvcs_photolua.h; uses the bridge's Lua API pointers, log_core and
// ll_readable.

#include <intrin.h>   // _ReturnAddress (the probe below)

// ---- route B: the D-Dog pack table ----
static const unsigned kDogTableRva = 0x2a73e20;
static const unsigned long long kDogStock[8] = {
    0x522bd58745c5e3faull, 0x522a500801f3d87dull, 0x522b78215a038c30ull, 0x522b249179c82837ull,
    0x522bafb380669334ull, 0x522bd58745c5e3faull, 0x522bd58745c5e3faull, 0x522bd58745c5e3faull };
static const unsigned long long kDogRidgeback = 0x522ab1d69b7945d6ull;   // /Assets/tpp/pack/buddy/dog/buddy_rdg2_00.fpk
static const char kDogPackFile[] = "/Assets/tpp/pack/buddy/dog/buddy_rdg2_00.fpk";

static int g_dogEnable = 1;        // [ridgeback] enable: 0 = never touch the table
static int g_dogChoice = 0;        // [ui] buddy_dog: 0 D-Dog, 1 Ridgeback
static int g_dogTable = 0;         // 0 not looked yet, 1 found (stock or ours), -1 not this exe's table
static int g_dogInstalled = -1;    // the pack is in snakebite.xml: -1 not checked yet
static int g_dogWritten = 0;       // what the table holds now: 0 stock, 1 Ridgeback

static unsigned long long* dog_table(void)
{
    unsigned long long* t = (unsigned long long*)((char*)GetModuleHandleA(NULL) + kDogTableRva);
    if (g_dogTable == -1)
    {
        return NULL;
    }
    if (g_dogTable == 0)
    {
        int stock = 1;
        if (!ll_readable(t, sizeof(kDogStock)))
        {
            stock = 0;
        }
        for (int i = 0; stock && i < 8; ++i)
        {
            stock = t[i] == kDogStock[i];
        }
        g_dogTable = stock ? 1 : -1;
        log_core(stock ? "mgsvcs_core: ridgeback: D-Dog pack table found (8 stock slots)"
                       : "mgsvcs_core: ridgeback: D-Dog pack table not found (other game version?) - buddy dog choice off");
    }
    return g_dogTable == 1 ? t : NULL;
}

// SnakeBite lists every installed file in snakebite.xml next to the exe (the game's working folder).
static int dog_pack_installed(void)
{
    if (g_dogInstalled == -1)
    {
        FILE* f = NULL;
        char line[1024];
        g_dogInstalled = 0;
        if (fopen_s(&f, "snakebite.xml", "r") == 0 && f != NULL)
        {
            while (fgets(line, sizeof(line), f))
            {
                if (strstr(line, kDogPackFile) != NULL)
                {
                    g_dogInstalled = 1;
                    break;
                }
            }
            fclose(f);
        }
        log_core(g_dogInstalled ? "mgsvcs_core: ridgeback: pack installed (snakebite.xml lists buddy_rdg2_00.fpk)"
                                : "mgsvcs_core: ridgeback: pack not installed (not in snakebite.xml) - D-Dog only");
    }
    return g_dogInstalled;
}

// Write the table for the current choice (safe to call any time; the game reads it when it loads the dog).
// ---- names: the game's loaded text tables (.lng2) ----
// Text files are kept in memory as loaded: "LANG", u32 version 3, "BE", then big-endian u32 count, values offset, keys
// offset; keys = count x {u32 StrCode32 of the text id, u32 offset into values}; a value = u16 colour + UTF-8 + 0
// (read from lang_default_data_eng.fpk, 2026-10-16). With RIDGEBACK, every entry whose text says "D-Dog" / "D-DOG"
// (menus "D-DOG", "D-Dog Equipment", the iDroid messages "D-Dog: Found enemy" ...) is pointed at a copy that says
// Ridgeback, in a block of ours placed after the table (offsets are unsigned 32-bit from the values start); D-DOG puts
// the stock offsets back. English text only. A background scan finds the tables once ([ridgeback] names = 0: off).
struct DogLangEntry
{
    unsigned char* key;        // the 8-byte key record in the game's table
    unsigned stockOff;         // big-endian value as found
    unsigned ourOff;           // big-endian offset of our copy
};
static DogLangEntry g_dogLang[96];
static int g_dogLangN = 0;
static int g_dogLangTables = 0;
static int g_dogNames = 0;          // [ridgeback] names (archived 2026-10-18: no tables found, names not wanted)
static int g_dogIcon = 1;           // [ridgeback] icon (mgsvcs_dog_icon.h)
static int g_dogLangWritten = 0;
static volatile LONG g_dogLangState = 0;   // 0 not scanned, 1 scanning, 2 found, -1 none found
static SRWLOCK g_dogLangLock = SRWLOCK_INIT;

static unsigned dog_be32(const unsigned char* p)
{
    return (unsigned)p[0] << 24 | (unsigned)p[1] << 16 | (unsigned)p[2] << 8 | p[3];
}

static void dog_put_be32(unsigned char* p, unsigned v)
{
    p[0] = (unsigned char)(v >> 24);
    p[1] = (unsigned char)(v >> 16);
    p[2] = (unsigned char)(v >> 8);
    p[3] = (unsigned char)v;
}

static void dog_lang_apply(int want)
{
    if (g_dogLangState != 2)
    {
        return;
    }
    AcquireSRWLockExclusive(&g_dogLangLock);
    if (want != g_dogLangWritten)
    {
        for (int i = 0; i < g_dogLangN; ++i)
        {
            unsigned char be[4];
            LONG v;
            dog_put_be32(be, want ? g_dogLang[i].ourOff : g_dogLang[i].stockOff);
            memcpy(&v, be, 4);
            unsigned char* at = g_dogLang[i].key + 4;
            if (((uintptr_t)at & 3) == 0)
            {
                InterlockedExchange((volatile LONG*)at, v);   // one store: the game may read it right now
            }
            else
            {
                memcpy(at, &v, 4);
            }
        }
        g_dogLangWritten = want;
        char line[160];
        _snprintf_s(line, sizeof(line), _TRUNCATE, "mgsvcs_core: ridgeback: %d D-Dog texts now say %s", g_dogLangN,
            want ? "Ridgeback" : "D-Dog (stock)");
        log_core(line);
    }
    ReleaseSRWLockExclusive(&g_dogLangLock);
}

// "D-Dog" -> "Ridgeback", "D-DOG" -> "RIDGEBACK"; returns 0 when the text has neither
static int dog_rename(const char* in, char* out, size_t cap)
{
    size_t o = 0;
    int hits = 0;
    while (*in && o + 12 < cap)
    {
        if (strncmp(in, "D-Dog", 5) == 0 || strncmp(in, "D-DOG", 5) == 0)
        {
            const char* w = in[2] == 'D' ? "RIDGEBACK" : "Ridgeback";
            memcpy(out + o, w, 9);
            o += 9;
            in += 5;
            ++hits;
        }
        else
        {
            out[o++] = *in++;
        }
    }
    out[o] = 0;
    return hits && *in == 0;
}

// One table: collect its D-Dog entries and write the renamed copies after it. Returns entries added.
static int dog_lang_table(unsigned char* t, size_t avail)
{
    unsigned cnt, voff, koff;
    int added = 0;
    unsigned char* block = NULL;
    size_t used = 0;
    __try
    {
        cnt = dog_be32(t + 12);
        voff = dog_be32(t + 16);
        koff = dog_be32(t + 20);
        if (cnt == 0 || cnt > 200000 || voff != 0x18 || koff <= voff || koff + (size_t)cnt * 8 > avail)
        {
            return 0;
        }
        for (unsigned i = 0; i < cnt && g_dogLangN < (int)(sizeof(g_dogLang) / sizeof(g_dogLang[0])); ++i)
        {
            unsigned char* key = t + koff + (size_t)i * 8;
            const unsigned off = dog_be32(key + 4);
            const char* text = (const char*)t + voff + off + 2;
            char renamed[512];
            if ((size_t)voff + off + 2 >= koff || strnlen(text, 400) >= 400 || !dog_rename(text, renamed, sizeof(renamed)))
            {
                continue;
            }
            if (block == NULL)
            {
                // our copies must sit above the values start and within 4 GB of it (unsigned 32-bit offsets)
                unsigned char* hint = (unsigned char*)(((uintptr_t)t + koff + (size_t)cnt * 8 + 0xFFFF) & ~(uintptr_t)0xFFFF);
                for (int k = 0; k < 4096 && block == NULL; ++k)
                {
                    block = (unsigned char*)VirtualAlloc(hint + (size_t)k * 0x10000, 0x10000, MEM_COMMIT | MEM_RESERVE,
                        PAGE_READWRITE);
                }
                if (block == NULL || (uintptr_t)block - ((uintptr_t)t + voff) > 0xFFFF0000u)
                {
                    return 0;
                }
            }
            const size_t n = strlen(renamed) + 1;
            if (used + 2 + n > 0x10000)
            {
                break;
            }
            block[used] = t[voff + off];          // keep the colour bytes
            block[used + 1] = t[voff + off + 1];
            memcpy(block + used + 2, renamed, n);
            DogLangEntry e = { key, off, (unsigned)((uintptr_t)block + used - ((uintptr_t)t + voff)) };
            g_dogLang[g_dogLangN++] = e;
            used += 2 + n;
            ++added;
        }
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        return added;
    }
    return added;
}

static int dog_lang_scan(void)
{
    static const unsigned char kSig[10] = { 'L', 'A', 'N', 'G', 0, 0, 0, 3, 'B', 'E' };
    MEMORY_BASIC_INFORMATION mbi;
    unsigned char* p = NULL;
    int tables = 0;
    while (VirtualQuery(p, &mbi, sizeof(mbi)) == sizeof(mbi))
    {
        unsigned char* base = (unsigned char*)mbi.BaseAddress;
        const size_t size = mbi.RegionSize;
        if (mbi.State == MEM_COMMIT && (mbi.Protect & (PAGE_READWRITE | PAGE_READONLY)) && !(mbi.Protect & PAGE_GUARD) &&
            mbi.Type != MEM_IMAGE && size >= 64)
        {
            __try
            {
                for (size_t i = 0; i + 64 <= size; i += 4)
                {
                    if (base[i] == 'L' && memcmp(base + i, kSig, sizeof(kSig)) == 0)
                    {
                        const int n = dog_lang_table(base + i, size - i);
                        tables += n > 0;
                    }
                }
            }
            __except (EXCEPTION_EXECUTE_HANDLER)
            {
            }
        }
        p = base + size;
        if ((uintptr_t)p >= 0x7FFFFFFF0000ull)
        {
            break;
        }
    }
    return tables;
}

static DWORD WINAPI dog_lang_thread(LPVOID param)
{
    (void)param;
    for (int tries = 0; tries < 20; ++tries)
    {
        Sleep(tries == 0 ? 20000 : 15000);   // the text packs load with the title screen
        InterlockedExchange(&g_dogLangState, 1);
        const int tables = dog_lang_scan();
        if (g_dogLangN > 0)
        {
            g_dogLangTables = tables;
            InterlockedExchange(&g_dogLangState, 2);
            char line[200];
            _snprintf_s(line, sizeof(line), _TRUNCATE,
                "mgsvcs_core: ridgeback: found %d D-Dog texts in %d loaded text tables (scan %d)", g_dogLangN, tables,
                tries + 1);
            log_core(line);
            dog_lang_apply(g_dogWritten);
            return 0;
        }
        InterlockedExchange(&g_dogLangState, 0);
    }
    InterlockedExchange(&g_dogLangState, -1);
    log_core("mgsvcs_core: ridgeback: no loaded text tables with D-Dog found - names stay D-Dog");
    return 0;
}

static void dog_apply(void)
{
    unsigned long long* t;
    int want;
    DWORD old;
    if (!g_dogEnable || (t = dog_table()) == NULL)
    {
        return;
    }
    want = g_dogChoice == 1 && dog_pack_installed() ? 1 : 0;
    if (want == g_dogWritten)
    {
        return;
    }
    if (!VirtualProtect(t, sizeof(kDogStock), PAGE_READWRITE, &old))
    {
        log_core("mgsvcs_core: ridgeback: VirtualProtect failed, table unchanged");
        return;
    }
    for (int i = 0; i < 8; ++i)
    {
        t[i] = want ? kDogRidgeback : kDogStock[i];
    }
    VirtualProtect(t, sizeof(kDogStock), old, &old);
    g_dogWritten = want;
    log_core(want ? "mgsvcs_core: ridgeback: buddy dog = RIDGEBACK (all 8 D-Dog slots -> buddy_rdg2_00.fpk; next dog load)"
                  : "mgsvcs_core: ridgeback: buddy dog = D-DOG (stock table restored)");
    dog_lang_apply(want);
}

static void dog_set_choice(int v)
{
    g_dogChoice = v ? 1 : 0;
    dog_apply();
}

// ---- log-only probe (off by default; never installed in game: the bytes in memory differ from the file) ----
// The function that turns a buddy type into its pack path (exe 1.0.15.4 RVA 0xa46870; rcx = this, rdx = path object out,
// r8d = buddy type: 1 horse, 2 dog, 3 Quiet, 4 one fixed pack) reads the dog slot from our table with the suit byte at
// buddy state +0x2e49 (buddy state = *(exe + 0x2c16920), the function at 0x9aa930 returns it). This detour only logs
// each call (type, caller, the hash it wrote, the suit byte, table slot 0) to see whether the game loads the dog
// through it. 19-byte prologue checked first; in memory only; [ridgeback] path_log = 0 = not installed.
static const unsigned kDogPathRva = 0xa46870;
static const unsigned kDogStateRva = 0x2c16920;
static const unsigned char kDogPathPrologue[19] = {
    0x48, 0x89, 0x54, 0x24, 0x10, 0x57, 0x48, 0x83, 0xec, 0x40, 0x48, 0xc7, 0x44, 0x24, 0x30, 0xfe, 0xff, 0xff, 0xff };
typedef void* (*DogPathFn)(void* self, void* out, int type);
static DogPathFn g_dogPathOrig = NULL;
static volatile LONG g_dogPathCalls = 0;
static int g_dogPathLog = 0;       // [ridgeback] path_log (off: the switch works, 2026-10-16)

static void* dog_path_detour(void* self, void* out, int type)
{
    void* r = g_dogPathOrig(self, out, type);
    const LONG n = InterlockedIncrement(&g_dogPathCalls);
    if (n <= 80)
    {
        char* exe = (char*)GetModuleHandleA(NULL);
        unsigned long long hash = 0;
        int suit = -1;
        const char* caller = (const char*)_ReturnAddress();
        if (out != NULL && ll_readable(out, 8))
        {
            hash = *(const unsigned long long*)out;
        }
        const char* state = *(const char* const*)(exe + kDogStateRva);
        if (state != NULL && ll_readable(state + 0x2e49, 1))
        {
            suit = *(const unsigned char*)(state + 0x2e49);
        }
        const unsigned long long slot0 = *(const unsigned long long*)(exe + kDogTableRva);
        char line[300];
        _snprintf_s(line, sizeof(line), _TRUNCATE,
            "mgsvcs_core: ridgeback probe: pack path #%ld type %d -> %016llx%s (caller exe+%llx, dog suit byte %d, table[0] %016llx%s)",
            n, type, hash, hash == kDogRidgeback ? " = RIDGEBACK" : (hash == kDogStock[0] ? " = buddy_dog2_00" : ""),
            (unsigned long long)(caller - exe), suit, slot0, slot0 == kDogRidgeback ? " ours" : "");
        log_core(line);
    }
    return r;
}

static DWORD WINAPI dog_hook_thread(LPVOID param)
{
    unsigned char* target = (unsigned char*)GetModuleHandleA(NULL) + kDogPathRva;
    (void)param;
    for (int tries = 0; tries < 120; ++tries)
    {
        if (ll_readable(target, sizeof(kDogPathPrologue)) && memcmp(target, kDogPathPrologue, sizeof(kDogPathPrologue)) == 0)
        {
            unsigned char* tramp = (unsigned char*)VirtualAlloc(NULL, 64, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
            unsigned char jmp[19] = { 0xff, 0x25, 0, 0, 0, 0 };
            unsigned long long dst = (unsigned long long)(void*)&dog_path_detour;
            unsigned long long back = (unsigned long long)(target + sizeof(kDogPathPrologue));
            DWORD old = 0;
            if (tramp == NULL)
            {
                log_core("mgsvcs_core: ridgeback probe: no memory for the trampoline");
                return 0;
            }
            memcpy(tramp, kDogPathPrologue, sizeof(kDogPathPrologue));   // no rip-relative operands in these 5 instructions
            tramp[19] = 0xff;
            tramp[20] = 0x25;
            memset(tramp + 21, 0, 4);
            memcpy(tramp + 25, &back, 8);
            g_dogPathOrig = (DogPathFn)(void*)tramp;
            memcpy(jmp + 6, &dst, 8);
            memset(jmp + 14, 0x90, 5);
            if (!VirtualProtect(target, sizeof(jmp), PAGE_EXECUTE_READWRITE, &old))
            {
                log_core("mgsvcs_core: ridgeback probe: VirtualProtect failed, not patched");
                return 0;
            }
            memcpy(target, jmp, sizeof(jmp));
            VirtualProtect(target, sizeof(jmp), old, &old);
            FlushInstructionCache(GetCurrentProcess(), target, sizeof(jmp));
            log_core("mgsvcs_core: ridgeback probe installed on the buddy pack-path function (log only)");
            return 0;
        }
        Sleep(500);
    }
    log_core("mgsvcs_core: ridgeback probe: expected bytes not found (other game version?), not patched");
    return 0;
}

static void dog_start(void)
{
    if (g_dogEnable && g_dogPathLog)
    {
        CreateThread(NULL, 0, dog_hook_thread, NULL, 0, NULL);
    }
    if (g_dogEnable && g_dogNames)
    {
        CreateThread(NULL, 0, dog_lang_thread, NULL, 0, NULL);
    }
}

// ---- archived route A test (puppy_test) ----
static char g_dogPack[260] = "/Assets/tpp/pack/mgsvcs/ridgeback/rdg_t0.fpk";   // [ridgeback] pack
static void dog_lua_after_load(lua_State* L);
static volatile LONG g_dogLuaErrors = 0;
static volatile LONG g_dogLogLines = 0;

static void dog_ini_line(const char* line, const char* val)
{
    if (strstr(line, "puppy_test"))
    {
        g_dogLuaTest = atoi(val) != 0;
        g_hlAfterLoadExtra = g_dogLuaTest ? dog_lua_after_load : NULL;   // the bridge calls it after every lua_load
    }
    else if (strstr(line, "enable"))
    {
        g_dogEnable = atoi(val) != 0;
    }
    else if (strstr(line, "path_log"))
    {
        g_dogPathLog = atoi(val) != 0;
    }
    else if (strstr(line, "names"))
    {
        g_dogNames = atoi(val) != 0;
    }
    else if (strstr(line, "icon"))
    {
        g_dogIcon = atoi(val) != 0;
    }
    else if (strstr(line, "pack"))
    {
        while (*val == ' ' || *val == '\t')
        {
            ++val;
        }
        size_t n = strcspn(val, " \t\r\n;");
        if (n > 0 && n < sizeof(g_dogPack))
        {
            memcpy(g_dogPack, val, n);
            g_dogPack[n] = 0;
        }
    }
}

static const char kDogLuaChunk[] =
    "local log, packPath = MgsvCsDogLog, MgsvCsDogPack\n"
    "local M = {}\n"
    "local frame, placed, nextLog, logs = 0, false, 0, 0\n"
    "local DOG = {type = 'TppBuddyPuppy', index = 0}\n"
    "local function isFob()\n"
    "  local ok, r = pcall(function() return TppMission.IsFOBMission(vars.missionCode) end)\n"
    "  return ok and r\n"
    "end\n"
    "local function freeRoam(code) return code == 30010 or code == 30020 end\n"
    "local function dogPos()\n"
    "  local ok, p = pcall(GameObject.SendCommand, DOG, {id = 'GetPosition'})\n"
    "  if ok and p ~= nil and type(p) ~= 'number' and type(p) ~= 'boolean' then\n"
    "    local ok2, x, y, z = pcall(function() return p:GetX(), p:GetY(), p:GetZ() end)\n"
    "    if ok2 then return x, y, z end\n"
    "  end\n"
    "  return nil, tostring(p)\n"
    "end\n"
    "local function dist(x, y, z)\n"
    "  local dx, dy, dz = x - vars.playerPosX, y - vars.playerPosY, z - vars.playerPosZ\n"
    "  return math.sqrt(dx * dx + dy * dy + dz * dz)\n"
    "end\n"
    "local function place()\n"
    "  local px, py, pz = vars.playerPosX, vars.playerPosY, vars.playerPosZ\n"
    "  local okId, id = pcall(GameObject.GetGameObjectId, 'TppBuddyPuppy', 'BuddyPuppyLocator')\n"
    "  log(string.format('mission %s: player (%.1f, %.1f, %.1f), puppy id %s', tostring(vars.missionCode), px, py, pz,\n"
    "    tostring(okId and id)))\n"
    "  local x0, y0, z0 = dogPos()\n"
    "  log('puppy before: ' .. (x0 and string.format('(%.1f, %.1f, %.1f) %.1f m from Snake', x0, y0, z0,\n"
    "    dist(x0, y0, z0)) or ('no position: ' .. tostring(y0))))\n"
    "  local okF, rF = pcall(GameObject.SendCommand, DOG, {id = 'SetFultonEnabled', enabled = false})\n"
    "  log('SetFultonEnabled false -> ' .. tostring(okF) .. ' ' .. tostring(rF))\n"
    "  local target = Vector3(px + 2.0, py, pz + 0.5)\n"
    "  local okW, rW = pcall(GameObject.SendCommand, DOG, {id = 'Warp', position = target, rotationY = 0})\n"
    "  local x, y, z = dogPos()\n"
    "  log('Warp -> ' .. tostring(okW) .. ' ' .. tostring(rW) .. (x and string.format(', now %.1f m from Snake', dist(x, y, z)) or ''))\n"
    "  if not x or dist(x, y, z) > 6 then\n"
    "    local okS, rS = pcall(GameObject.SendCommand, DOG, {id = 'SetPosition', position = target, rotY = 0})\n"
    "    x, y, z = dogPos()\n"
    "    log('SetPosition -> ' .. tostring(okS) .. ' ' .. tostring(rS) .. (x and string.format(', now %.1f m from Snake', dist(x, y, z)) or ''))\n"
    "  end\n"
    "end\n"
    "local function step()\n"
    "  if not freeRoam(vars.missionCode) then return end\n"
    "  frame = frame + 1\n"
    "  if not placed and frame >= 360 then\n"
    "    placed = true\n"
    "    place()\n"
    "    nextLog = frame + 300\n"
    "  elseif placed and frame >= nextLog and logs < 120 then\n"
    "    nextLog = frame + 300\n"
    "    logs = logs + 1\n"
    "    local x, y, z = dogPos()\n"
    "    if x then\n"
    "      log(string.format('t+%ds puppy %.1f m from Snake  puppy (%.1f, %.1f, %.1f) Snake (%.1f, %.1f, %.1f)',\n"
    "        logs * 5, dist(x, y, z), x, y, z, vars.playerPosX, vars.playerPosY, vars.playerPosZ))\n"
    "    else\n"
    "      log(string.format('t+%ds puppy has no position (%s)', logs * 5, tostring(y)))\n"
    "    end\n"
    "  end\n"
    "end\n"
    "function M.OnUpdate()\n"
    "  local ok, err = pcall(step)\n"
    "  if not ok then pcall(log, 'error: ' .. tostring(err)) end\n"
    "end\n"
    "rawset(_G, 'MgsvCsDog', M)\n"
    "rawset(_G, 'MgsvCsDogEnsure', function()\n"
    "  local done = 1\n"
    "  local ML, MI = rawget(_G, 'TppMissionList'), rawget(_G, 'Mission')\n"
    "  if type(ML) == 'table' and type(ML.GetMissionPackagePath) == 'function' and type(MI) == 'table'\n"
    "     and type(MI.SetMissionPackagePathFunc) == 'function' and not rawget(ML, '_mgsvcsDog') then\n"
    "    local orig, pack = ML.GetMissionPackagePath, packPath()\n"
    "    local function wrapped(code, ...)\n"
    "      local list = orig(code, ...)\n"
    "      pcall(function()\n"
    "        if freeRoam(code) and type(list) == 'table' then\n"
    "          for _, p in ipairs(list) do if p == pack then return end end\n"
    "          list[#list + 1] = pack\n"
    "          log('pack added to mission ' .. tostring(code) .. ': ' .. pack)\n"
    "        end\n"
    "      end)\n"
    "      return list\n"
    "    end\n"
    "    ML.GetMissionPackagePath = wrapped\n"
    "    MI.SetMissionPackagePathFunc(wrapped)\n"
    "    rawset(ML, '_mgsvcsDog', true)\n"
    "    log('TppMissionList.GetMissionPackagePath wrapped (free roam loads ' .. pack .. ')')\n"
    "    done = 2\n"
    "  end\n"
    "  local TM = rawget(_G, 'TppMain')\n"
    "  if type(TM) == 'table' and type(TM.SetUpdateFunction) == 'function' and not rawget(TM, '_mgsvcsDog') then\n"
    "    local origU = TM.SetUpdateFunction\n"
    "    TM.SetUpdateFunction = function(n, ...)\n"
    "      if type(n) == 'table' then\n"
    "        frame, placed, logs = 0, false, 0\n"
    "        if isFob() then n.MgsvCsDog = nil else n.MgsvCsDog = M end\n"
    "      end\n"
    "      return origU(n, ...)\n"
    "    end\n"
    "    rawset(TM, '_mgsvcsDog', true)\n"
    "    log('TppMain.SetUpdateFunction wrapped')\n"
    "    done = 2\n"
    "  end\n"
    "  return done\n"
    "end)\n";

// MgsvCsDogLog(text): one log line (at most 400 per session)
static int dog_lua_log_cf(lua_State* L)
{
    char line[400];
    const char* msg = g_hlType(L, 1) == kHlTString ? g_hlTolstring(L, 1, NULL) : "?";
    if (InterlockedIncrement(&g_dogLogLines) > 400)
    {
        return 0;
    }
    _snprintf_s(line, sizeof(line), _TRUNCATE, "mgsvcs_core: ridgeback lua: %.340s", msg ? msg : "");
    log_core(line);
    return 0;
}

// MgsvCsDogPack() -> the pack path from [ridgeback] pack
static int dog_lua_pack_cf(lua_State* L)
{
    g_hlPushstring(L, g_dogPack);
    return 1;
}

// Runs under lua_pcall. Returns MgsvCsDogEnsure()'s code (number) or a load error (string).
static int dog_lua_inject_cf(lua_State* L)
{
    int g;
    g_hlPushvalue(L, kHlGlobalsIndex);
    g = hl_gettop(L);
    hl_rawget_global(L, g, "MgsvCsDogEnsure");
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
        g_hlPushstring(L, "MgsvCsDogLog");
        g_hlPushcclosure(L, dog_lua_log_cf, 0);
        g_hlRawset(L, g);
        g_hlPushstring(L, "MgsvCsDogPack");
        g_hlPushcclosure(L, dog_lua_pack_cf, 0);
        g_hlRawset(L, g);
        if (g_hlLoadbuffer(L, kDogLuaChunk, sizeof(kDogLuaChunk) - 1, "=mgsvcs_doglua") != 0)
        {
            return 1;               // error message string
        }
        g_hlCall(L, 0, 0);
        hl_rawget_global(L, g, "MgsvCsDogEnsure");
    }
    g_hlCall(L, 0, 1);
    return 1;
}

// Called by hl_after_load (same thread, same Lua state, t_hlBusy held).
static void dog_lua_after_load(lua_State* L)
{
    if (!g_dogLuaTest)
    {
        return;
    }
    const int top = hl_gettop(L);
    g_hlPushcclosure(L, dog_lua_inject_cf, 0);
    const int err = g_hlPcall(L, 0, 1, 0);
    if (err != 0 || g_hlType(L, -1) == kHlTString)
    {
        if (InterlockedIncrement(&g_dogLuaErrors) <= 10)
        {
            char line[400];
            const char* msg = g_hlType(L, -1) == kHlTString ? g_hlTolstring(L, -1, NULL) : "(no message)";
            _snprintf_s(line, sizeof(line), _TRUNCATE, "mgsvcs_core: ridgeback lua: inject error %d: %.300s", err, msg ? msg : "");
            log_core(line);
        }
    }
    g_hlSettop(L, top);
}

#include "mgsvcs_dog_icon.h"   // the Ridgeback's own icon at the "pet the dog" prompt
