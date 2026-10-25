// Motorcycle side project: bike lights recon L1 (analysis/bike_lights_native.md). READ-ONLY towards the game.
// Fox places a vehicle's lights, glows and smoke from its own skeleton pose (parts EffectDescription -> connection point
// -> bone), which the plugin's draw-time lean never touches. To put the lean into that pose natively we must know where
// the pose lives and which game code writes it, in what order. Started by [bike] light_probe = 1, once per session:
//   A. bike stopped, Snake seated (1.5 s): every float triple (contiguous, or 16 bytes apart = a 3x4 / 4x4 column) in the
//      game's private read/write memory within 3 cm of six points of the bike: origin, steering head, front hub,
//      headlamp, tail lamp, Snake's root.
//   B. after 5 m of riding: six checks 0.5 s apart; only copies that stay on their point in the bike's frame survive
//      (live transforms, not stale copies). Survivors are logged with the 64 bytes round them.
//   C. hardware write watches (debug registers, all threads, 1 s) on the best headlamp, steering-head, origin and Snake
//      copies: each write logs the writing instruction and 5 callers (exe RVAs for Ghidra), with the plugin's own
//      upload of the bike's bones marked in the same sequence (order: pose -> effects -> render).
// Nothing in the game is changed; the watches are removed after the second.
// L1 result (2026-10-21, analysis/bike_lights_native.md): no world copy of any bone / lamp point exists (Fox keeps bones
// in model space; the world is one matrix per object); one live 3x4 world matrix of the bike, not written while the bike
// stood. L1b: + model-space targets (the mirror / rear-wheel bones' own positions, rare values) to find the pose array;
// the watch waits for the bike to move (> 3 m/s) and runs 2 s.
#include <tlhelp32.h>

struct BikeLpCand
{
    const float* p;
    int stride;   // floats between x, y, z
    int kind;     // index in kBikeLpPts
    int alive;
    float maxErr;
};
static const int kBikeLpKinds = 9;
static const float kBikeLpPts[kBikeLpKinds][3] = {
    { 0.0f, 0.0f, 0.0f },        // 0 origin (root bone)
    { 0.0f, 0.943f, 0.39f },     // 1 steering head (SKL_122_SPRRF, bike_build_test STEER_HEAD)
    { 0.0f, 0.33f, 0.785f },     // 2 front hub (SKL_110_WHEELLF)
    { 0.0f, 0.93f, 0.67f },      // 3 headlamp (CNP_light_l0 / r0)
    { 0.0f, 0.754f, -1.063f },   // 4 tail lamp (CNP_light_l1 / r1)
    { 0.01f, 0.11f, -0.84f },    // 5 Snake's root on the seat (capture)
    { 0.203f, 1.104f, 0.341f },  // 6 MODEL SPACE: right mirror bone SKL_006_MIRROR (T10 model bone 19)
    { -0.206f, 1.104f, 0.373f }, // 7 MODEL SPACE: left mirror bone (#8b04afe59274, bone 20)
    { 0.6f, 0.32f, -0.716f },    // 8 MODEL SPACE: rear wheel SKL_130_WHEELLB (physics-driven; the suspension moves y)
};
static const int kBikeLpModel[kBikeLpKinds] = { 0, 0, 0, 0, 0, 0, 1, 1, 1 };
static const float kBikeLpTol[kBikeLpKinds] = { 0.03f, 0.03f, 0.03f, 0.03f, 0.03f, 0.03f, 0.004f, 0.004f, 0.004f };
static const char* const kBikeLpNames[kBikeLpKinds] = { "origin", "steering head", "front hub", "headlamp", "tail lamp",
                                                        "Snake root", "mirror R (model)", "mirror L (model)",
                                                        "rear wheel (model)" };
static const int kBikeLpMax = 8192;
static BikeLpCand* g_lpCand = NULL;
static int g_lpN = 0, g_lpOverflow = 0;
static volatile LONG g_lpStarted = 0;
static double g_lpStillT = -1.0;
static float g_lpT[kBikeLpKinds][3];   // the points in world space for the scan
static float g_lpW0[12];               // the bike's world at the scan

// C: the write watches
struct BikeLpHit
{
    unsigned long long rip[6];
    int slot;   // 0-3 watch, 8 = the plugin saw the bike's bone upload (render side)
    DWORD tid;
    LONGLONG qpc;
};
static const int kBikeLpHitMax = 4096;
static BikeLpHit* g_lpHits = NULL;
static volatile LONG g_lpHitN = 0;
static volatile LONG g_lpArmed = 0;
static PVOID g_lpVeh = NULL;

static void bike_lp_mark(void)
{
    if (!g_lpArmed || g_lpHits == NULL)
    {
        return;
    }
    LONG k = InterlockedIncrement(&g_lpHitN) - 1;
    if (k < kBikeLpHitMax)
    {
        BikeLpHit& h = g_lpHits[k];
        memset(h.rip, 0, sizeof(h.rip));
        h.slot = 8;
        h.tid = GetCurrentThreadId();
        LARGE_INTEGER q;
        QueryPerformanceCounter(&q);
        h.qpc = q.QuadPart;
    }
}

static void bike_lp_unwind(CONTEXT* cc, unsigned long long* rip)
{
    __try
    {
        for (int j = 1; j < 6; ++j)
        {
            DWORD64 imageBase = 0;
            PRUNTIME_FUNCTION fe = RtlLookupFunctionEntry(cc->Rip, &imageBase, NULL);
            if (fe == NULL)
            {
                cc->Rip = *(DWORD64*)cc->Rsp;   // leaf function: the return address is on top of the stack
                cc->Rsp += 8;
            }
            else
            {
                PVOID handlerData = NULL;
                DWORD64 establisher = 0;
                RtlVirtualUnwind(UNW_FLAG_NHANDLER, imageBase, cc->Rip, fe, cc, &handlerData, &establisher, NULL);
            }
            rip[j] = cc->Rip;
            if (cc->Rip == 0)
            {
                break;
            }
        }
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
    }
}

static LONG CALLBACK bike_lp_veh(EXCEPTION_POINTERS* ep)
{
    if (ep->ExceptionRecord->ExceptionCode != EXCEPTION_SINGLE_STEP)
    {
        return EXCEPTION_CONTINUE_SEARCH;
    }
    CONTEXT* c = ep->ContextRecord;
    DWORD64 st = c->Dr6 & 0xF;
    if (st == 0 || g_lpHits == NULL)
    {
        return EXCEPTION_CONTINUE_SEARCH;
    }
    LONG k = InterlockedIncrement(&g_lpHitN) - 1;
    if (k < kBikeLpHitMax)
    {
        BikeLpHit& h = g_lpHits[k];
        memset(h.rip, 0, sizeof(h.rip));
        h.rip[0] = c->Rip;   // a data watch traps AFTER the write: the next instruction
        h.slot = (st & 1) ? 0 : ((st & 2) ? 1 : ((st & 4) ? 2 : 3));
        h.tid = GetCurrentThreadId();
        LARGE_INTEGER q;
        QueryPerformanceCounter(&q);
        h.qpc = q.QuadPart;
        CONTEXT cc = *c;
        bike_lp_unwind(&cc, h.rip);
    }
    c->Dr6 = 0;
    return EXCEPTION_CONTINUE_EXECUTION;
}

// every other thread of the game: Dr0-3 = addr (n of them, 4-byte write watches), n = 0 clears; returns threads set
static int bike_lp_set_drs(const void* const* addr, int n)
{
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
    if (snap == INVALID_HANDLE_VALUE)
    {
        return 0;
    }
    DWORD64 dr7 = 0;
    for (int i = 0; i < n; ++i)
    {
        dr7 |= 1ull << (2 * i);          // local enable
        dr7 |= 1ull << (16 + 4 * i);     // RW = 01: data writes
        dr7 |= 3ull << (18 + 4 * i);     // LEN = 11: 4 bytes
    }
    DWORD pid = GetCurrentProcessId(), self = GetCurrentThreadId();
    int count = 0;
    THREADENTRY32 te;
    te.dwSize = sizeof(te);
    for (BOOL ok = Thread32First(snap, &te); ok; ok = Thread32Next(snap, &te))
    {
        if (te.th32OwnerProcessID != pid || te.th32ThreadID == self)
        {
            continue;
        }
        HANDLE h = OpenThread(THREAD_SUSPEND_RESUME | THREAD_GET_CONTEXT | THREAD_SET_CONTEXT, FALSE, te.th32ThreadID);
        if (h == NULL)
        {
            continue;
        }
        if (SuspendThread(h) != (DWORD)-1)
        {
            alignas(16) CONTEXT c;
            memset(&c, 0, sizeof(c));
            c.ContextFlags = CONTEXT_DEBUG_REGISTERS;
            if (GetThreadContext(h, &c))
            {
                c.Dr0 = n > 0 ? (DWORD64)addr[0] : 0;
                c.Dr1 = n > 1 ? (DWORD64)addr[1] : 0;
                c.Dr2 = n > 2 ? (DWORD64)addr[2] : 0;
                c.Dr3 = n > 3 ? (DWORD64)addr[3] : 0;
                c.Dr6 = 0;
                c.Dr7 = dr7;
                if (SetThreadContext(h, &c))
                {
                    ++count;
                }
            }
            ResumeThread(h);
        }
        CloseHandle(h);
    }
    CloseHandle(snap);
    return count;
}

static void bike_lp_where(unsigned long long a, char* out, size_t cap)
{
    if (a == 0)
    {
        _snprintf_s(out, cap, _TRUNCATE, "-");
        return;
    }
    HMODULE m = NULL;
    if (GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                           (LPCSTR)a, &m) && m != NULL)
    {
        char name[MAX_PATH];
        DWORD len = GetModuleFileNameA(m, name, sizeof(name));
        const char* base = name;
        for (DWORD i = 0; i < len; ++i)
        {
            if (name[i] == '\\' || name[i] == '/')
            {
                base = name + i + 1;
            }
        }
        if (m == GetModuleHandleA(NULL))
        {
            _snprintf_s(out, cap, _TRUNCATE, "exe+%llx", a - (unsigned long long)m);
        }
        else
        {
            _snprintf_s(out, cap, _TRUNCATE, "%s+%llx", base, a - (unsigned long long)m);
        }
        return;
    }
    _snprintf_s(out, cap, _TRUNCATE, "%llx", a);
}

// the bike's world now (row-major 3x4, translation at 3 / 7 / 11), its speed; 0 if not on screen
static int bike_lp_world(float* w, float* speed)
{
    AcquireSRWLockShared(&g_bikeLock);
    int ok = bike_on_screen();
    memcpy(w, g_bike.world, 12 * sizeof(float));
    *speed = sqrtf(g_bike.vel[0] * g_bike.vel[0] + g_bike.vel[2] * g_bike.vel[2]);
    ReleaseSRWLockShared(&g_bikeLock);
    return ok;
}

static void bike_lp_point(const float* w, const float* off, float* out)
{
    for (int r = 0; r < 3; ++r)
    {
        out[r] = w[r * 4 + 0] * off[0] + w[r * 4 + 1] * off[1] + w[r * 4 + 2] * off[2] + w[r * 4 + 3];
    }
}

static float g_lpLo2 = 0.0f, g_lpHi2 = 0.0f;   // the model-space targets' x range
static void bike_lp_scan_region(const float* f, size_t n, float lo, float hi)
{
    __try
    {
        for (size_t i = 0; i + 8 < n; ++i)
        {
            float x = f[i];
            if (!((x > lo && x < hi) || (x > g_lpLo2 && x < g_lpHi2)))
            {
                continue;
            }
            for (int k = 0; k < kBikeLpKinds; ++k)
            {
                const float tol = kBikeLpTol[k];
                if (fabsf(x - g_lpT[k][0]) >= tol)
                {
                    continue;
                }
                const float tolYZ = k == 8 ? 0.15f : tol;   // the rear wheel rides its suspension
                for (int s = 1; s <= 4; s += 3)
                {
                    if (fabsf(f[i + s] - g_lpT[k][1]) < tolYZ && fabsf(f[i + 2 * s] - g_lpT[k][2]) < tolYZ)
                    {
                        if (g_lpN >= kBikeLpMax)
                        {
                            g_lpOverflow = 1;
                            return;
                        }
                        BikeLpCand& c = g_lpCand[g_lpN++];
                        c.p = f + i;
                        c.stride = s;
                        c.kind = k;
                        c.alive = 1;
                        c.maxErr = 0.0f;
                    }
                }
            }
        }
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
    }
}

// a candidate's offset error in the bike's frame now (m; along the bike's forward axis the lead of a frame is allowed)
static int bike_lp_check(BikeLpCand& c, const float* w, float speed)
{
    float p[3];
    __try
    {
        p[0] = c.p[0];
        p[1] = c.p[c.stride];
        p[2] = c.p[2 * c.stride];
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        return 0;
    }
    if (kBikeLpModel[c.kind])
    {
        // model space: stays on its value (a pose rewritten each frame, or a static copy: the watch tells)
        const float* want = kBikeLpPts[c.kind];
        float e = fabsf(p[0] - want[0]);
        float ey = fabsf(p[1] - want[1]), ez = fabsf(p[2] - want[2]);
        e = ey > e ? ey : e;
        e = ez > e ? ez : e;
        c.maxErr = e > c.maxErr ? e : c.maxErr;
        return e < (c.kind == 8 ? 0.2f : 0.05f);
    }
    float d[3] = { p[0] - w[3], p[1] - w[7], p[2] - w[11] }, off[3];
    for (int i = 0; i < 3; ++i)
    {
        off[i] = w[0 * 4 + i] * d[0] + w[1 * 4 + i] * d[1] + w[2 * 4 + i] * d[2];
    }
    const float* want = kBikeLpPts[c.kind];
    float ex = fabsf(off[0] - want[0]), ey = fabsf(off[1] - want[1]), ez = fabsf(off[2] - want[2]);
    float side = ex > ey ? ex : ey;
    float lead = 0.06f + 0.07f * speed;   // up to ~4 frames ahead / behind the latch at 60 fps
    float e = side > ez ? side : ez;
    c.maxErr = e > c.maxErr ? e : c.maxErr;
    return side < 0.08f && ez < lead;
}

static void bike_lp_log_cand(const BikeLpCand& c, int idx)
{
    MEMORY_BASIC_INFORMATION mbi;
    unsigned long long base = 0;
    if (VirtualQuery(c.p, &mbi, sizeof(mbi)))
    {
        base = (unsigned long long)mbi.AllocationBase;
    }
    float v[16];
    memset(v, 0, sizeof(v));
    __try
    {
        for (int i = 0; i < 16; ++i)
        {
            v[i] = c.p[i - 12];   // the 48 bytes before (a 3x4 / 4x4 matrix's rotation) and 16 from the point
        }
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
    }
    char line[640];
    _snprintf_s(line, sizeof(line), _TRUNCATE,
                "mgsvcs_core: bike light probe: %s #%d at %p (allocation %llx +0x%llx) stride %d err %.3f | -12..+3: "
                "%.3f %.3f %.3f %.3f | %.3f %.3f %.3f %.3f | %.3f %.3f %.3f %.3f | %.3f %.3f %.3f %.3f",
                kBikeLpNames[c.kind], idx, (const void*)c.p, base, (unsigned long long)c.p - base, c.stride, c.maxErr,
                v[0], v[1], v[2], v[3], v[4], v[5], v[6], v[7], v[8], v[9], v[10], v[11], v[12], v[13], v[14], v[15]);
    log_core(line);
}

// pick: the first survivor of a kind, preferring one in the same allocation as `nearC` (a skeleton's bones sit together)
static const BikeLpCand* bike_lp_pick(int kind, const BikeLpCand* nearC)
{
    const BikeLpCand* best = NULL;
    unsigned long long bestD = ~0ull;
    MEMORY_BASIC_INFORMATION mn;
    void* nearBase = NULL;
    if (nearC != NULL && VirtualQuery(nearC->p, &mn, sizeof(mn)))
    {
        nearBase = mn.AllocationBase;
    }
    for (int i = 0; i < g_lpN; ++i)
    {
        const BikeLpCand& c = g_lpCand[i];
        if (!c.alive || c.kind != kind)
        {
            continue;
        }
        if (best == NULL)
        {
            best = &c;
        }
        if (nearBase != NULL)
        {
            MEMORY_BASIC_INFORMATION m;
            if (VirtualQuery(c.p, &m, sizeof(m)) && m.AllocationBase == nearBase)
            {
                unsigned long long d = c.p > nearC->p ? (unsigned long long)(c.p - nearC->p) : (unsigned long long)(nearC->p - c.p);
                if (d < bestD)
                {
                    bestD = d;
                    best = &c;
                }
            }
        }
    }
    return best;
}

static DWORD WINAPI bike_lp_thread(LPVOID)
{
    char line[512];
    float w[12], speed = 0.0f;
    // A. scan (bike stopped)
    if (!bike_lp_world(w, &speed))
    {
        log_core("mgsvcs_core: bike light probe: bike not on screen, stopped");
        return 0;
    }
    memcpy(g_lpW0, w, sizeof(g_lpW0));
    float lo = 1e30f, hi = -1e30f;
    g_lpLo2 = 1e30f;
    g_lpHi2 = -1e30f;
    for (int k = 0; k < kBikeLpKinds; ++k)
    {
        if (kBikeLpModel[k])
        {
            memcpy(g_lpT[k], kBikeLpPts[k], sizeof(g_lpT[k]));
            g_lpLo2 = g_lpT[k][0] - 0.01f < g_lpLo2 ? g_lpT[k][0] - 0.01f : g_lpLo2;
            g_lpHi2 = g_lpT[k][0] + 0.01f > g_lpHi2 ? g_lpT[k][0] + 0.01f : g_lpHi2;
            continue;
        }
        bike_lp_point(w, kBikeLpPts[k], g_lpT[k]);
        lo = g_lpT[k][0] - 0.05f < lo ? g_lpT[k][0] - 0.05f : lo;
        hi = g_lpT[k][0] + 0.05f > hi ? g_lpT[k][0] + 0.05f : hi;
    }
    log_core("mgsvcs_core: bike light probe: A. scanning the game's memory (bike stopped) ...");
    LARGE_INTEGER f0, f1, fq;
    QueryPerformanceFrequency(&fq);
    QueryPerformanceCounter(&f0);
    unsigned long long scanned = 0;
    unsigned char* a = (unsigned char*)0x10000;
    MEMORY_BASIC_INFORMATION mbi;
    while ((unsigned long long)a < 0x7FFFFFFF0000ull && VirtualQuery(a, &mbi, sizeof(mbi)))
    {
        unsigned char* next = (unsigned char*)mbi.BaseAddress + mbi.RegionSize;
        DWORD prot = mbi.Protect & 0xFF;
        if (mbi.State == MEM_COMMIT && mbi.Type == MEM_PRIVATE && !(mbi.Protect & PAGE_GUARD) &&
            (prot == PAGE_READWRITE || prot == PAGE_EXECUTE_READWRITE || prot == PAGE_WRITECOPY) &&
            mbi.BaseAddress != (void*)g_lpCand && mbi.BaseAddress != (void*)g_lpHits)
        {
            bike_lp_scan_region((const float*)mbi.BaseAddress, mbi.RegionSize / 4, lo, hi);
            scanned += mbi.RegionSize;
            if (g_lpOverflow)
            {
                break;
            }
        }
        a = next;
    }
    QueryPerformanceCounter(&f1);
    int perKind[kBikeLpKinds] = {};
    for (int i = 0; i < g_lpN; ++i)
    {
        ++perKind[g_lpCand[i].kind];
    }
    _snprintf_s(line, sizeof(line), _TRUNCATE,
                "mgsvcs_core: bike light probe: A. %llu MB in %.1f s: %d copies%s (origin %d, steering head %d, front hub %d, "
                "headlamp %d, tail lamp %d, Snake root %d, mirror R %d, mirror L %d, rear wheel %d). Now ride: 5 m+",
                scanned >> 20, (double)(f1.QuadPart - f0.QuadPart) / fq.QuadPart, g_lpN, g_lpOverflow ? " (LIST FULL)" : "",
                perKind[0], perKind[1], perKind[2], perKind[3], perKind[4], perKind[5], perKind[6], perKind[7], perKind[8]);
    log_core(line);
    // B. ride: survivors stay on their point in the bike's frame
    for (int waited = 0;; waited += 100)
    {
        Sleep(100);
        if (waited > 300000)
        {
            log_core("mgsvcs_core: bike light probe: B. no ride within 5 min, stopped");
            return 0;
        }
        if (!bike_lp_world(w, &speed))
        {
            continue;
        }
        float dx = w[3] - g_lpW0[3], dz = w[11] - g_lpW0[11];
        if (dx * dx + dz * dz > 25.0f && speed > 1.0f)
        {
            break;
        }
    }
    for (int check = 0; check < 6; ++check)
    {
        Sleep(500);
        if (!bike_lp_world(w, &speed))
        {
            continue;
        }
        for (int i = 0; i < g_lpN; ++i)
        {
            if (g_lpCand[i].alive && !bike_lp_check(g_lpCand[i], w, speed))
            {
                g_lpCand[i].alive = 0;
            }
        }
    }
    int alive[kBikeLpKinds] = {};
    for (int i = 0; i < g_lpN; ++i)
    {
        if (g_lpCand[i].alive)
        {
            ++alive[g_lpCand[i].kind];
        }
    }
    _snprintf_s(line, sizeof(line), _TRUNCATE,
                "mgsvcs_core: bike light probe: B. live copies after the ride: origin %d, steering head %d, front hub %d, "
                "headlamp %d, tail lamp %d, Snake root %d, mirror R %d, mirror L %d, rear wheel %d (first 12 of each below)",
                alive[0], alive[1], alive[2], alive[3], alive[4], alive[5], alive[6], alive[7], alive[8]);
    log_core(line);
    for (int k = 0; k < kBikeLpKinds; ++k)
    {
        int shown = 0;
        for (int i = 0; i < g_lpN && shown < 12; ++i)
        {
            if (g_lpCand[i].alive && g_lpCand[i].kind == k)
            {
                bike_lp_log_cand(g_lpCand[i], i);
                ++shown;
            }
        }
    }
    // C. write watches
    // L1b: the live world matrix, the first two mirror (model-space) copies, the rear wheel's
    const BikeLpCand* mir1 = bike_lp_pick(6, NULL);
    const BikeLpCand* mir2 = NULL;
    for (int i = 0; i < g_lpN; ++i)
    {
        const BikeLpCand& c = g_lpCand[i];
        if (c.alive && (c.kind == 6 || c.kind == 7) && &c != mir1)
        {
            mir2 = &c;
            break;
        }
    }
    const BikeLpCand* pick[4] = { bike_lp_pick(0, NULL), mir1, mir2, bike_lp_pick(8, mir1) };
    const char* pickName[4] = { "origin (world)", "mirror (model) A", "mirror (model) B", "rear wheel (model)" };
    for (int waited = 0; waited < 120000; waited += 100)
    {
        if (bike_lp_world(w, &speed) && speed > 3.0f)
        {
            break;
        }
        if (waited == 0)
        {
            log_core("mgsvcs_core: bike light probe: C. waiting for the bike to move (> 3 m/s) ...");
        }
        Sleep(100);
    }
    const void* addr[4];
    int slotOf[4], n = 0;
    for (int i = 0; i < 4; ++i)
    {
        if (pick[i] != NULL)
        {
            slotOf[n] = i;
            addr[n++] = pick[i]->p;
            _snprintf_s(line, sizeof(line), _TRUNCATE, "mgsvcs_core: bike light probe: C. watch %d = %s copy at %p",
                        n - 1, pickName[i], (const void*)pick[i]->p);
            log_core(line);
        }
    }
    if (n == 0)
    {
        log_core("mgsvcs_core: bike light probe: C. nothing to watch, done");
        return 0;
    }
    g_lpVeh = AddVectoredExceptionHandler(1, bike_lp_veh);
    InterlockedExchange(&g_lpHitN, 0);
    InterlockedExchange(&g_lpArmed, 1);
    int threads = bike_lp_set_drs(addr, n);
    Sleep(2000);
    bike_lp_set_drs(addr, 0);
    InterlockedExchange(&g_lpArmed, 0);
    Sleep(200);   // a trap already raised still finds the handler
    if (g_lpVeh != NULL)
    {
        RemoveVectoredExceptionHandler(g_lpVeh);
        g_lpVeh = NULL;
    }
    LONG hits = g_lpHitN < kBikeLpHitMax ? g_lpHitN : kBikeLpHitMax;
    _snprintf_s(line, sizeof(line), _TRUNCATE, "mgsvcs_core: bike light probe: C. %d threads watched 2 s at %.1f m/s, %ld events%s",
                threads, speed, (long)g_lpHitN, g_lpHitN > kBikeLpHitMax ? " (list full)" : "");
    log_core(line);
    // unique writers: (watch, instruction, first caller)
    struct Uniq
    {
        int slot;
        unsigned long long rip[6];
        int count;
        DWORD tid;
    };
    static Uniq uq[64];
    int nu = 0;
    for (LONG i = 0; i < hits; ++i)
    {
        const BikeLpHit& h = g_lpHits[i];
        if (h.slot == 8)
        {
            continue;
        }
        int j = 0;
        for (; j < nu; ++j)
        {
            if (uq[j].slot == h.slot && uq[j].rip[0] == h.rip[0] && uq[j].rip[1] == h.rip[1] && uq[j].rip[2] == h.rip[2])
            {
                ++uq[j].count;
                break;
            }
        }
        if (j == nu && nu < 64)
        {
            uq[nu].slot = h.slot;
            memcpy(uq[nu].rip, h.rip, sizeof(h.rip));
            uq[nu].count = 1;
            uq[nu].tid = h.tid;
            ++nu;
        }
    }
    for (int j = 0; j < nu; ++j)
    {
        char r[6][96];
        for (int k = 0; k < 6; ++k)
        {
            bike_lp_where(uq[j].rip[k], r[k], sizeof(r[k]));
        }
        _snprintf_s(line, sizeof(line), _TRUNCATE,
                    "mgsvcs_core: bike light probe: C. writer of %s: %d writes, thread %lu, at %s <- %s <- %s <- %s <- %s <- %s",
                    pickName[slotOf[uq[j].slot]], uq[j].count, (unsigned long)uq[j].tid, r[0], r[1], r[2], r[3], r[4], r[5]);
        log_core(line);
    }
    // the order within frames: the first 80 events
    LONGLONG t0 = hits > 0 ? g_lpHits[0].qpc : 0;
    int printed = 0;
    for (LONG i = 0; i < hits && printed < 120; ++i)
    {
        const BikeLpHit& h = g_lpHits[i];
        if (h.slot == 8)
        {
            LONG j = i;
            while (j + 1 < hits && g_lpHits[j + 1].slot == 8)
            {
                ++j;
            }
            _snprintf_s(line, sizeof(line), _TRUNCATE,
                        "mgsvcs_core: bike light probe: C. +%.2f ms render: the plugin sees the bike's bones x%ld",
                        (double)(h.qpc - t0) * 1000.0 / fq.QuadPart, (long)(j - i + 1));
            log_core(line);
            ++printed;
            i = j;
            continue;
        }
        char r[96];
        bike_lp_where(h.rip[0], r, sizeof(r));
        _snprintf_s(line, sizeof(line), _TRUNCATE, "mgsvcs_core: bike light probe: C. +%.2f ms thread %lu wrote %s at %s",
                    (double)(h.qpc - t0) * 1000.0 / fq.QuadPart, (unsigned long)h.tid, pickName[slotOf[h.slot]], r);
        log_core(line);
        ++printed;
    }
    log_core("mgsvcs_core: bike light probe: done (set [bike] light_probe = 0)");
    return 0;
}

// from bike_note_draw at each new bike frame
static void bike_lp_frame(double now)
{
    if (!g_bikeLightProbe || g_lpStarted)
    {
        return;
    }
    float w[12], speed;
    if (!bike_lp_world(w, &speed) || !bike_rider_seated() || speed > 0.2f)
    {
        g_lpStillT = -1.0;
        return;
    }
    if (g_lpStillT < 0.0)
    {
        g_lpStillT = now;
        return;
    }
    if (now - g_lpStillT < 1.5)
    {
        return;
    }
    if (InterlockedCompareExchange(&g_lpStarted, 1, 0) != 0)
    {
        return;
    }
    g_lpCand = (BikeLpCand*)VirtualAlloc(NULL, sizeof(BikeLpCand) * kBikeLpMax, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    g_lpHits = (BikeLpHit*)VirtualAlloc(NULL, sizeof(BikeLpHit) * kBikeLpHitMax, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    if (g_lpCand == NULL || g_lpHits == NULL)
    {
        log_core("mgsvcs_core: bike light probe: out of memory, stopped");
        return;
    }
    HANDLE t = CreateThread(NULL, 0, bike_lp_thread, NULL, 0, NULL);
    if (t != NULL)
    {
        CloseHandle(t);
    }
}
