// Ray world v4, layer L1a (ADR-0069): a census of Fox's own scene, LOG ONLY. The ray scene of ADR-0069 is read from the
// game's memory (every loaded model, on screen or not) instead of from this view's draws. The reader is ported from Phantom FX
// (Nexus 2672, MIT, github.com/teemupynnonen/mgsv-phantom-fx, src/engine_scene.cpp; their docs/DEVELOPMENT.md "Scene
// objects"); every address below was checked on our exe by tools/verify_pfx_addresses.py (analysis/pfx_address_check.md).
//
// How: Fox runs a model visibility test per view (main camera, shadow cascades) from its job threads with a visibility
// manager in rcx (0x22C6F0, 0x22C8B0); nothing in the manager changes while it runs. Both tests get our detour (prologue
// bytes checked first, nothing patched on a mismatch, in memory only). The detour notes each manager and, at most every 5 s,
// one thread walks them: the chunk table's records in use, their owners (instance groups with their placement matrices,
// single models), the object registry's model list (rigid and skinned), and the model files in memory (FMDL magic).
// It writes one log line and changes nothing. Offline play only (rule 3b): never use a modded game online / FOB.
#pragma once
#include <tlhelp32.h>
#include <algorithm>
#include <vector>

// g_rtwSceneLog ([rt_world] scene_log) is declared next to g_spLog in mgsvcs_core.cpp (the INI parser runs before this file)
static const unsigned kRtwVisRva[2] = { 0x22C6F0u, 0x22C8B0u };
// mov [rsp+18h], rbx; push rbp, rsi, rdi, r12, r13, r14, r15 (16 bytes, no rip-relative operand); then sub rsp, 0C40h
static const unsigned char kRtwVisPrologue[23] = { 0x48, 0x89, 0x5C, 0x24, 0x18, 0x55, 0x56, 0x57, 0x41, 0x54, 0x41, 0x55, 0x41, 0x56,
    0x41, 0x57, 0x48, 0x81, 0xEC, 0x40, 0x0C, 0x00, 0x00 };
static const int kRtwVisCut = 16;   // the detour's jump overwrites whole instructions up to here
static const unsigned kRtwManagerVt = 0x21065C8u;
static const unsigned kRtwGroupVt = 0x2106720u;
static const unsigned kRtwModelVt = 0x20F4D90u;
static const unsigned kRtwRegistryVt = 0x20F08C8u;
static const unsigned kRtwRegistryGlobal = 0x2BA04A8u;
static const unsigned kRtwModelTypeGlobal = 0x29E51B4u;
// manager: chunk table +0x88, 24-byte entries (records, tag: 3 in the top nibble and the chunk's number in bits 16..23, record
// size at +0x10); 256 records of 0x30 bytes a chunk; a record in use holds manager + 0x100 at +0x20 and its owner at +0x28
static const size_t kRtwChunkTable = 0x88;
static const int kRtwMaxChunks = 64;
static const int kRtwRecordsPerChunk = 256;
static const size_t kRtwRecordSize = 0x30;
// group: model +0x40, matrix holder +0x60 (begin +0x20, end +0x28, 64-byte matrices); model: world matrix +0x40, bones +0xF8,
// resource +0x118 (file path hash +0x30, file in memory +0x60, size +0x68), passes it is hidden from +0x1A4
static const size_t kRtwModelResource = 0x118;
static const size_t kRtwModelBones = 0xF8;
static const size_t kRtwModelHidden = 0x1A4;

typedef void (*RtwVisFn)(UINT_PTR, UINT_PTR, UINT_PTR, UINT_PTR, UINT_PTR, UINT_PTR, UINT_PTR, UINT_PTR, UINT_PTR, UINT_PTR);
static RtwVisFn g_rtwVisOrig[2] = { NULL, NULL };
static UINT_PTR g_rtwBase = 0;
static volatile UINT_PTR g_rtwManagers[8];
static volatile LONG g_rtwBusy = 0;
static volatile DWORD g_rtwLastTick = 0;
static volatile LONG g_rtwTests = 0;

// A guarded copy of game memory (another thread may free what is read); 0 when it cannot be read.
static int rtw_read(void* to, UINT_PTR from, size_t size)
{
    if (from < 0x10000ull || from > 0x7FFFFFFF0000ull || size > 0x7FFFFFFF0000ull - from)
    {
        return 0;
    }
    __try
    {
        memcpy(to, (const void*)from, size);
        return 1;
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        return 0;
    }
}

static UINT_PTR rtw_ptr(UINT_PTR from)
{
    UINT_PTR v = 0;
    return rtw_read(&v, from, sizeof(v)) ? v : 0;
}

static int rtw_is(UINT_PTR object, unsigned vtableRva)
{
    return object != 0 && rtw_ptr(object) == g_rtwBase + vtableRva;
}

struct RtwCensus
{
    int managers;
    UINT records;
    UINT owners;
    UINT groups;
    UINT placements;
    UINT singles;
    UINT hidden;
    UINT others;
    UINT listed;
    UINT listedSkinned;
    UINT listedShown;
    UINT files;
    UINT filesFmdl;
    unsigned long long fileBytes;
};

// One model's file: its path hash into `hashes` (the distinct count is taken after), FMDL magic and size into the census.
static void rtw_note_file(UINT_PTR model, std::vector<unsigned long long>* hashes, RtwCensus* c)
{
    const UINT_PTR res = rtw_ptr(model + kRtwModelResource);
    unsigned long long hash = 0;
    if (res == 0 || !rtw_read(&hash, res + 0x30, 8) || hash == 0)
    {
        return;
    }
    if (std::find(hashes->begin(), hashes->end(), hash) != hashes->end())
    {
        return;
    }
    hashes->push_back(hash);
    const UINT_PTR file = rtw_ptr(res + 0x60);
    const UINT_PTR size = rtw_ptr(res + 0x68);
    unsigned magic = 0;
    if (file != 0 && rtw_read(&magic, file, 4) && magic == 0x4C444D46u)   // "FMDL"
    {
        ++c->filesFmdl;
        c->fileBytes += size;
    }
}

static void rtw_census(void)
{
    RtwCensus c = {};
    std::vector<UINT_PTR> owners;
    std::vector<unsigned long long> hashes;
    static unsigned char s_chunk[kRtwRecordsPerChunk * kRtwRecordSize];
    for (int m = 0; m < 8; ++m)
    {
        const UINT_PTR manager = g_rtwManagers[m];
        if (manager == 0)
        {
            continue;
        }
        if (!rtw_is(manager, kRtwManagerVt))
        {
            InterlockedCompareExchangePointer((PVOID volatile*)&g_rtwManagers[m], NULL, (PVOID)manager);   // gone: free the slot
            continue;
        }
        ++c.managers;
        const UINT_PTR table = rtw_ptr(manager + kRtwChunkTable);
        for (int chunk = 0; table != 0 && chunk < kRtwMaxChunks; ++chunk)
        {
            unsigned char entry[24];
            if (!rtw_read(entry, table + 24ull * chunk, sizeof(entry)))
            {
                break;
            }
            UINT_PTR records = 0;
            unsigned tag = 0;
            unsigned short size = 0;
            memcpy(&records, entry, 8);
            memcpy(&tag, entry + 8, 4);   // the low 32 bits only: some chunks keep other data above (Phantom FX, Africa)
            memcpy(&size, entry + 16, 2);
            if (records == 0 || (tag >> 28) != 3u || ((tag >> 16) & 0xFFu) != (unsigned)chunk || size != kRtwRecordSize)
            {
                break;
            }
            if (!rtw_read(s_chunk, records, sizeof(s_chunk)))
            {
                continue;
            }
            for (int i = 0; i < kRtwRecordsPerChunk; ++i)
            {
                UINT_PTR use = 0;
                UINT_PTR owner = 0;
                memcpy(&use, s_chunk + i * kRtwRecordSize + 0x20, 8);
                memcpy(&owner, s_chunk + i * kRtwRecordSize + 0x28, 8);
                if (use == manager + 0x100 && owner != 0)
                {
                    ++c.records;
                    owners.push_back(owner);
                }
            }
        }
    }
    std::sort(owners.begin(), owners.end());
    owners.erase(std::unique(owners.begin(), owners.end()), owners.end());
    c.owners = (UINT)owners.size();
    for (size_t i = 0; i < owners.size(); ++i)
    {
        const UINT_PTR owner = owners[i];
        if (rtw_is(owner, kRtwGroupVt))
        {
            const UINT_PTR model = rtw_ptr(owner + 0x40);
            const UINT_PTR holder = rtw_ptr(owner + 0x60);
            const UINT_PTR begin = holder ? rtw_ptr(holder + 0x20) : 0;
            const UINT_PTR end = holder ? rtw_ptr(holder + 0x28) : 0;
            ++c.groups;
            if (begin != 0 && end >= begin && (end - begin) % 64 == 0 && (end - begin) / 64 <= 4096)
            {
                c.placements += (UINT)((end - begin) / 64);
            }
            if (model != 0)
            {
                rtw_note_file(model, &hashes, &c);
            }
        }
        else if (rtw_is(owner, kRtwModelVt))
        {
            unsigned hiddenMask = 0;
            if (rtw_read(&hiddenMask, owner + kRtwModelHidden, 4) && hiddenMask == 0xFFFFFFFFu)
            {
                ++c.hidden;   // Fox keeps hidden copies (rocks a few metres from the drawn ones): left out of the scene
                continue;
            }
            ++c.singles;
            rtw_note_file(owner, &hashes, &c);
        }
        else
        {
            ++c.others;
        }
    }
    // the object registry's model list (characters are on it, in no visibility manager)
    const UINT_PTR registry = rtw_ptr(g_rtwBase + kRtwRegistryGlobal);
    unsigned type = 0;
    if (registry != 0 && rtw_is(registry, kRtwRegistryVt) && rtw_read(&type, g_rtwBase + kRtwModelTypeGlobal, 4) && type < 256u)
    {
        const UINT_PTR header = rtw_ptr(registry + 0x1E8 + 8ull * type);
        UINT_PTR node = header ? rtw_ptr(header + 8) : 0;
        while (node != 0 && c.listed < 65536u && rtw_is(node, kRtwModelVt))
        {
            unsigned short bones = 0;
            unsigned hiddenMask = 0;
            ++c.listed;
            if (rtw_read(&bones, node + kRtwModelBones, 2) && bones != 0 && bones <= 1024)
            {
                ++c.listedSkinned;
            }
            if (rtw_read(&hiddenMask, node + kRtwModelHidden, 4) && hiddenMask != 0xFFFFFFFFu)
            {
                ++c.listedShown;
            }
            node = rtw_ptr(node + 0x10);
        }
    }
    c.files = (UINT)hashes.size();
    char line[420];
    _snprintf_s(line, sizeof(line), _TRUNCATE,
        "mgsvcs_core: ray world census (ADR-0069 L1a, log only): %d manager(s), %u records in use, %u owners = %u groups (%u placements)"
        " + %u single models + %u hidden + %u other; model list %u (%u skinned, %u shown); %u model files, %u FMDL (%.1f MB); %ld tests",
        c.managers, c.records, c.owners, c.groups, c.placements, c.singles, c.hidden, c.others, c.listed, c.listedSkinned, c.listedShown,
        c.files, c.filesFmdl, (double)c.fileBytes / (1024.0 * 1024.0), (long)InterlockedExchange(&g_rtwTests, 0));
    log_core(line);
}

static void rtw_before_test(UINT_PTR manager)
{
    InterlockedIncrement(&g_rtwTests);
    if (!rtw_is(manager, kRtwManagerVt))
    {
        return;
    }
    for (int m = 0; m < 8; ++m)
    {
        const UINT_PTR seen = g_rtwManagers[m];
        if (seen == manager)
        {
            break;
        }
        if (seen == 0 && InterlockedCompareExchangePointer((PVOID volatile*)&g_rtwManagers[m], (PVOID)manager, NULL) == NULL)
        {
            break;
        }
    }
    const DWORD now = GetTickCount();
    if (now - g_rtwLastTick < 5000u || InterlockedCompareExchange(&g_rtwBusy, 1, 0) != 0)
    {
        return;
    }
    if (now - g_rtwLastTick >= 5000u)
    {
        g_rtwLastTick = now;
        rtw_census();   // on the job thread, inside the test: the manager does not change while it runs
    }
    InterlockedExchange(&g_rtwBusy, 0);
}

static void rtw_vis_a(UINT_PTR a1, UINT_PTR a2, UINT_PTR a3, UINT_PTR a4, UINT_PTR a5, UINT_PTR a6, UINT_PTR a7, UINT_PTR a8,
    UINT_PTR a9, UINT_PTR a10)
{
    rtw_before_test(a1);
    g_rtwVisOrig[0](a1, a2, a3, a4, a5, a6, a7, a8, a9, a10);
}

static void rtw_vis_b(UINT_PTR a1, UINT_PTR a2, UINT_PTR a3, UINT_PTR a4, UINT_PTR a5, UINT_PTR a6, UINT_PTR a7, UINT_PTR a8,
    UINT_PTR a9, UINT_PTR a10)
{
    rtw_before_test(a1);
    g_rtwVisOrig[1](a1, a2, a3, a4, a5, a6, a7, a8, a9, a10);
}

// The tests run ~300 times a second on Fox's job threads, so the patch is made with every other thread of the process
// suspended (as MinHook does) and only when none of them stands inside the bytes being replaced. 1 = patched.
static int rtw_patch_quiet(unsigned char* targets[2], unsigned char jmps[2][kRtwVisCut])
{
    std::vector<HANDLE> held;
    const DWORD self = GetCurrentThreadId();
    const DWORD pid = GetCurrentProcessId();
    int clear = 1;
    int patched = 0;
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
    if (snap == INVALID_HANDLE_VALUE)
    {
        return 0;
    }
    THREADENTRY32 te;
    te.dwSize = sizeof(te);
    for (BOOL more = Thread32First(snap, &te); more; more = Thread32Next(snap, &te))
    {
        if (te.th32OwnerProcessID != pid || te.th32ThreadID == self)
        {
            continue;
        }
        HANDLE h = OpenThread(THREAD_SUSPEND_RESUME | THREAD_GET_CONTEXT, FALSE, te.th32ThreadID);
        if (h == NULL)
        {
            continue;
        }
        if (SuspendThread(h) == (DWORD)-1)
        {
            CloseHandle(h);
            continue;
        }
        held.push_back(h);
        CONTEXT ctx;
        ctx.ContextFlags = CONTEXT_CONTROL;
        if (GetThreadContext(h, &ctx))
        {
            for (int k = 0; k < 2; ++k)
            {
                if (ctx.Rip >= (DWORD64)targets[k] && ctx.Rip < (DWORD64)(targets[k] + kRtwVisCut))
                {
                    clear = 0;
                }
            }
        }
    }
    CloseHandle(snap);
    if (clear)
    {
        DWORD old[2] = { 0, 0 };
        if (VirtualProtect(targets[0], kRtwVisCut, PAGE_EXECUTE_READWRITE, &old[0]) &&
            VirtualProtect(targets[1], kRtwVisCut, PAGE_EXECUTE_READWRITE, &old[1]))
        {
            for (int k = 0; k < 2; ++k)
            {
                memcpy(targets[k], jmps[k], kRtwVisCut);
                VirtualProtect(targets[k], kRtwVisCut, old[k], &old[k]);
                FlushInstructionCache(GetCurrentProcess(), targets[k], kRtwVisCut);
            }
            patched = 1;
        }
    }
    for (size_t i = 0; i < held.size(); ++i)
    {
        ResumeThread(held[i]);
        CloseHandle(held[i]);
    }
    return patched;
}

static DWORD WINAPI rtw_install_thread(LPVOID param)
{
    unsigned char* exe = (unsigned char*)GetModuleHandleW(NULL);
    void* const detours[2] = { (void*)&rtw_vis_a, (void*)&rtw_vis_b };
    int done = 0;
    (void)param;
    g_rtwBase = (UINT_PTR)exe;
    for (int tries = 0; tries < 120 && done == 0; ++tries)
    {
        if (!ll_readable(exe + kRtwVisRva[0], sizeof(kRtwVisPrologue)) || !ll_readable(exe + kRtwVisRva[1], sizeof(kRtwVisPrologue)))
        {
            Sleep(500);
            continue;
        }
        // both or neither: one test hooked would see only some views
        if (memcmp(exe + kRtwVisRva[0], kRtwVisPrologue, sizeof(kRtwVisPrologue)) != 0 ||
            memcmp(exe + kRtwVisRva[1], kRtwVisPrologue, sizeof(kRtwVisPrologue)) != 0)
        {
            Sleep(500);
            continue;
        }
        static unsigned char* s_tramp = NULL;
        if (s_tramp == NULL)
        {
            s_tramp = (unsigned char*)VirtualAlloc(NULL, 128, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
        }
        if (s_tramp == NULL)
        {
            log_core("mgsvcs_core: ray world census: no memory for the trampolines, not patched");
            return 0;
        }
        unsigned char* targets[2];
        unsigned char jmps[2][kRtwVisCut];
        for (int k = 0; k < 2; ++k)
        {
            unsigned char* target = exe + kRtwVisRva[k];
            unsigned char* t = s_tramp + 64 * k;
            const unsigned long long dst = (unsigned long long)detours[k];
            const unsigned long long back = (unsigned long long)(target + kRtwVisCut);
            // trampoline: the 16 replaced bytes, then jmp [rip+0] back to target + 16
            memcpy(t, kRtwVisPrologue, kRtwVisCut);
            t[kRtwVisCut] = 0xff;
            t[kRtwVisCut + 1] = 0x25;
            memset(t + kRtwVisCut + 2, 0, 4);
            memcpy(t + kRtwVisCut + 6, &back, 8);
            g_rtwVisOrig[k] = (RtwVisFn)(void*)t;
            // detour jump: jmp [rip+0] to ours, then nop nop (the cut ends after push r15)
            memset(jmps[k], 0x90, kRtwVisCut);
            jmps[k][0] = 0xff;
            jmps[k][1] = 0x25;
            memset(jmps[k] + 2, 0, 4);
            memcpy(jmps[k] + 6, &dst, 8);
            targets[k] = target;
        }
        if (rtw_patch_quiet(targets, jmps))
        {
            done = 1;
        }
        else
        {
            Sleep(50);   // a thread stood inside the bytes (or a call failed): try again
        }
    }
    log_core(done ? "mgsvcs_core: ray world census hooks installed on Fox's two model visibility tests (ADR-0069 L1a, log only)"
                  : "mgsvcs_core: ray world census: expected bytes not found (other game version?), not patched");
    return 0;
}
