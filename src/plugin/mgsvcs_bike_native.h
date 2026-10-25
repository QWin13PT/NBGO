// Motorcycle side project: NATIVE lean (analysis/bike_lights_native.md). Instead of leaning the bike's bone palettes on
// their way to the GPU (lights, glows, smoke and Fox's attachments stayed upright), the lean is put into Fox's own pose:
// the vehicle update FUN_140bc5db0 builds each vehicle model's WORLD matrix with FUN_141ab6cf0(model, animator) from the
// root transform at the start of the animator's pose buffer (P = *(animator + 0x10): position P[0..2] / P[4..6], rotation
// quaternion (x, y, z, w) P[8..11] / P[12..15], which pair by the flag bit 5 of P+0x40). For our bike only, that root
// rotation is turned by the lean about the bike's own forward axis (root (x) roll: Fox's modifiers compose parent (x)
// child, FUN_141d62d30), the world matrix is built, and the root rotation is put back (nothing accumulates, the physics
// body is never touched). Every bone, connection point, light, glow and effect Fox places from that world then leans.
// Hook: the one call at exe+bc5f6f (vehicles only; 15 other callers of the pose update untouched) is redirected to a
// stub next to the exe; the original bytes are checked first (other exe builds: no hook), all game threads are paused
// for the 4-byte write. [bike] native_lean (menu) switches it on / off live; native_rider: the rider and passengers are
// leaned by the game too (plugin draw lean off for them).
// TEST 1 (2026-10-22): installed and applied (874 frames, up to +-51 deg) but NOTHING leaned on screen - that matrix is
// only stored in the model's own fields (FUN_1401ce7f0); the drawn world comes from elsewhere (the vehicle body). Kept as
// native_mode = 1 (archived).
// native_mode = 2 (default): the BONE POSE is leaned - the arrays the GPU palette is built from (L1b: written every frame
// ~5 ms before the render sees the bones; Fox's own wheel modifier writes into them, the connection points hang on the
// bones). After the last modifier group (the call FUN_141a6c9d0(animator, ..) at exe+bc5f7a), every bone's rotation and
// position is turned by Rz(-lean) about the bike's forward axis (what the plugin's palette lean did, now in the game's
// data). If the game did not rebuild the pose since (the bone-19 position still holds what we wrote), the last lean is
// taken back first: nothing accumulates. native_pose_all = 0 turns only the root bone (if the arrays are parent-relative).
#include <tlhelp32.h>

static const unsigned long long kBikeNlSiteRva = 0xbc5f6f;     // mode 1: CALL FUN_141ab6cf0 in FUN_140bc5db0 (1.0.15.4)
static const unsigned long long kBikeNlTargetRva = 0x1ab6cf0;  // FUN_141ab6cf0(model, animator): model world from pose root
static const unsigned long long kBikeNlSite2Rva = 0xbc5f7a;    // mode 2: CALL FUN_141a6c9d0 in FUN_140bc5db0
static const unsigned long long kBikeNlTarget2Rva = 0x1a6c9d0; // FUN_141a6c9d0(animator, ..): pose modifier groups 1-3
typedef void (*BikeNlFn)(long long model, long long animator);
static BikeNlFn g_nlOrig = NULL;
static BikeNlFn g_nlOrig2 = NULL;
static int g_nlModeInstalled = 0;
static unsigned char* g_nlLastP = NULL;   // mode 2: the bike's pose buffer, what bone 19 held after our lean, that lean
static float g_nlLastT19[4];
static float g_nlLastApplied = 0.0f;
static volatile LONG g_nlCalls = 0;
static int bike_nl_is_bike(const unsigned char* P);

static int bike_nl_active(void)
{
    return g_bikeNativeLean && g_nlState == 2 && water_now() - g_nlT < 0.3;
}

// rotate a pose's bones (rotation quaternions x, y, z, w and positions, 16 bytes each) by Rz(a) in model space
static void bike_nl_roll_bones(float* rot, float* trans, int n, float a)
{
    float c = cosf(a), s = sinf(a), cz = cosf(a * 0.5f), sz = sinf(a * 0.5f);
    for (int i = 0; i < n; ++i)
    {
        float* t = trans + i * 4;
        float x = t[0], y = t[1];
        t[0] = c * x - s * y;
        t[1] = s * x + c * y;
        float* q = rot + i * 4;
        float qx = q[0], qy = q[1], qz = q[2], qw = q[3];   // (0, 0, sz, cz) (x) q
        q[0] = cz * qx - sz * qy;
        q[1] = cz * qy + sz * qx;
        q[2] = cz * qz + sz * qw;
        q[3] = cz * qw - sz * qz;
    }
}

static void bike_nl_pose(long long animator)
{
    __try
    {
        InterlockedIncrement(&g_nlCalls);
        unsigned char* P = *(unsigned char**)(animator + 0x10);
        if (P == NULL)
        {
            return;
        }
        unsigned short count = *(const unsigned short*)(P + 0x48);
        unsigned int roff = *(const unsigned int*)(P + 0x58), toff = *(const unsigned int*)(P + 0x5c);
        if (count < 21 || count > 64 || roff == 0 || toff == 0)
        {
            return;
        }
        float* rot = (float*)(P + roff);
        float* trans = (float*)(P + toff);
        int same = P == g_nlLastP && memcmp(trans + 19 * 4, g_nlLastT19, sizeof(g_nlLastT19)) == 0;
        if (!same && !bike_nl_is_bike(P))
        {
            return;
        }
        InterlockedIncrement(&g_nlBikes);
        int n = g_bikeNativeAllBones ? (int)count : 1;
        if (same && g_nlLastApplied != 0.0f)
        {
            bike_nl_roll_bones(rot, trans, n, g_nlLastApplied);   // not rebuilt since: take our last lean back out
        }
        float lean = g_bikeLean ? g_bike.lean : 0.0f;   // + = top towards the bike's +X; the palette lean was Rz(-lean)
        g_nlLastApplied = 0.0f;
        if (fabsf(lean) > 1e-5f)
        {
            bike_nl_roll_bones(rot, trans, n, -lean);
            g_nlLastApplied = lean;
            InterlockedIncrement(&g_nlHits);
        }
        g_nlLastP = P;
        memcpy(g_nlLastT19, trans + 19 * 4, sizeof(g_nlLastT19));
        g_nlLean = lean;
        g_nlT = water_now();
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
    }
}

static void bike_nl_hook2(long long animator, long long p2)
{
    g_nlOrig2(animator, p2);
    if (g_bikeNativeLean)
    {
        bike_nl_pose(animator);
    }
}

// the bike's pose? (its mirror bones at their model-space spots: bike_build_test T10 bones 19 / 20)
static int bike_nl_is_bike(const unsigned char* P)
{
    unsigned short count = *(const unsigned short*)(P + 0x48);
    unsigned int toff = *(const unsigned int*)(P + 0x5c);
    if (count < 21 || count > 64 || toff == 0)
    {
        return 0;
    }
    const float* t = (const float*)(P + toff);
    return fabsf(t[19 * 4 + 0] - 0.203f) < 0.02f && fabsf(t[19 * 4 + 1] - 1.104f) < 0.02f &&
           fabsf(t[20 * 4 + 0] + 0.206f) < 0.02f && fabsf(t[20 * 4 + 1] - 1.104f) < 0.02f;
}

static void bike_nl_qmul_roll(float* q, float s, float c)   // q = q (x) (0, 0, s, c)
{
    float x = q[0], y = q[1], z = q[2], w = q[3];
    q[0] = x * c + y * s;
    q[1] = -x * s + y * c;
    q[2] = w * s + z * c;
    q[3] = w * c - z * s;
}

static int bike_nl_pre(long long animator, float** outP, float* saved)
{
    __try
    {
        unsigned char* P = *(unsigned char**)(animator + 0x10);
        if (P == NULL || !bike_nl_is_bike(P))
        {
            return 0;
        }
        InterlockedIncrement(&g_nlBikes);
        float lean = g_bike.lean;   // + = top towards the bike's +X; the palette lean was Rz(-lean) in model space
        if (!g_bikeLean || fabsf(lean) < 1e-5f)
        {
            g_nlLean = 0.0f;
            g_nlT = water_now();
            return 0;
        }
        float* f = (float*)P;
        memcpy(saved, f + 8, 8 * sizeof(float));   // both root rotations (P[8..11], P[12..15])
        float s = sinf(-lean * 0.5f), c = cosf(-lean * 0.5f);
        bike_nl_qmul_roll(f + 8, s, c);
        bike_nl_qmul_roll(f + 12, s, c);
        *outP = f;
        g_nlLean = lean;
        g_nlT = water_now();
        InterlockedIncrement(&g_nlHits);
        return 1;
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        return 0;
    }
}

static void bike_nl_hook(long long model, long long animator)
{
    float saved[8];
    float* P = NULL;
    int applied = g_bikeNativeLean ? bike_nl_pre(animator, &P, saved) : 0;
    g_nlOrig(model, animator);
    if (applied)
    {
        memcpy(P + 8, saved, sizeof(saved));
    }
}

// 4 KB of executable memory in a free region within +-1.9 GB of `site`, the nearest found (NULL if none)
static unsigned char* bike_nl_alloc_near(const unsigned char* site)
{
    const unsigned long long reach = 0x70000000ull, gran = 0x10000ull;
    unsigned long long lo = (unsigned long long)site > reach ? (unsigned long long)site - reach : 0x10000ull;
    unsigned long long hi = (unsigned long long)site + reach;
    unsigned long long best = 0, bestD = ~0ull;
    MEMORY_BASIC_INFORMATION mbi;
    for (unsigned long long a = lo; a < hi && VirtualQuery((void*)a, &mbi, sizeof(mbi));)
    {
        unsigned long long base = (unsigned long long)mbi.BaseAddress, end = base + mbi.RegionSize;
        if (mbi.State == MEM_FREE)
        {
            unsigned long long first = (base + gran - 1) & ~(gran - 1);   // allocation granularity
            unsigned long long last = (end - gran) & ~(gran - 1);
            if (first + gran <= end)
            {
                // the free address nearest the site inside this region
                unsigned long long c = (unsigned long long)site < first ? first : ((unsigned long long)site > last ? last : first);
                if ((unsigned long long)site > last)
                {
                    c = last;
                }
                unsigned long long d = c > (unsigned long long)site ? c - (unsigned long long)site : (unsigned long long)site - c;
                if (d < bestD && c >= lo && c + gran <= hi)
                {
                    bestD = d;
                    best = c;
                }
            }
        }
        if (end <= a)
        {
            break;
        }
        a = end;
    }
    if (best == 0)
    {
        return NULL;
    }
    return (unsigned char*)VirtualAlloc((void*)best, 4096, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
}

static DWORD WINAPI bike_nl_install_thread(LPVOID)
{
    char line[320];
    unsigned char* exe = (unsigned char*)GetModuleHandleA(NULL);
    int mode = g_bikeNativeMode == 1 ? 1 : 2;
    unsigned long long siteRva = mode == 1 ? kBikeNlSiteRva : kBikeNlSite2Rva;
    unsigned char* site = exe + siteRva;
    long long target = (long long)(exe + (mode == 1 ? kBikeNlTargetRva : kBikeNlTarget2Rva));
    if (site[0] != 0xE8 || (long long)(site + 5) + *(int*)(site + 1) != target)
    {
        _snprintf_s(line, sizeof(line), _TRUNCATE,
                    "mgsvcs_core: bike native lean: REFUSED - exe+%llx is not the expected call (bytes %02x %02x %02x %02x %02x): "
                    "another game build? (the draw-time lean stays)", siteRva, site[0], site[1], site[2], site[3], site[4]);
        log_core(line);
        InterlockedExchange(&g_nlState, 3);
        return 0;
    }
    if (mode == 1)
    {
        g_nlOrig = (BikeNlFn)target;
    }
    else
    {
        g_nlOrig2 = (BikeNlFn)target;
    }
    // a stub within +-2 GB of the call: mov rax, imm64; jmp rax. The first try (fixed 64 KB steps below the exe) found
    // nothing (2026-10-22 log: the game reserves that range); now the FREE regions on both sides are walked and the
    // nearest one used
    unsigned char* stub = bike_nl_alloc_near(site);
    if (stub == NULL)
    {
        log_core("mgsvcs_core: bike native lean: REFUSED - no memory near the game for the jump");
        InterlockedExchange(&g_nlState, 3);
        return 0;
    }
    stub[0] = 0x48;
    stub[1] = 0xB8;
    unsigned long long fn = mode == 1 ? (unsigned long long)&bike_nl_hook : (unsigned long long)&bike_nl_hook2;
    memcpy(stub + 2, &fn, 8);
    stub[10] = 0xFF;
    stub[11] = 0xE0;
    FlushInstructionCache(GetCurrentProcess(), stub, 16);
    int rel = (int)((long long)stub - (long long)(site + 5));
    // pause every other game thread for the 4-byte write (no thread can be half-way through the old call's bytes)
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
    HANDLE held[1024];
    int nheld = 0;
    DWORD pid = GetCurrentProcessId(), self = GetCurrentThreadId();
    THREADENTRY32 te;
    te.dwSize = sizeof(te);
    if (snap != INVALID_HANDLE_VALUE)
    {
        for (BOOL ok = Thread32First(snap, &te); ok && nheld < 1024; ok = Thread32Next(snap, &te))
        {
            if (te.th32OwnerProcessID != pid || te.th32ThreadID == self)
            {
                continue;
            }
            HANDLE h = OpenThread(THREAD_SUSPEND_RESUME, FALSE, te.th32ThreadID);
            if (h != NULL && SuspendThread(h) != (DWORD)-1)
            {
                held[nheld++] = h;
            }
            else if (h != NULL)
            {
                CloseHandle(h);
            }
        }
        CloseHandle(snap);
    }
    DWORD oldProt = 0;
    int wrote = 0;
    if (VirtualProtect(site, 5, PAGE_EXECUTE_READWRITE, &oldProt))
    {
        memcpy(site + 1, &rel, 4);
        VirtualProtect(site, 5, oldProt, &oldProt);
        FlushInstructionCache(GetCurrentProcess(), site, 5);
        wrote = 1;
    }
    for (int i = 0; i < nheld; ++i)
    {
        ResumeThread(held[i]);
        CloseHandle(held[i]);
    }
    _snprintf_s(line, sizeof(line), _TRUNCATE,
                "mgsvcs_core: bike native lean: %s mode %d (%s; call exe+%llx -> stub %p -> plugin; %d threads paused)",
                wrote ? "INSTALLED" : "write FAILED", mode, mode == 1 ? "model world, archived" : "bone pose", siteRva,
                (void*)stub, nheld);
    log_core(line);
    g_nlModeInstalled = mode;
    InterlockedExchange(&g_nlState, wrote ? 2 : 3);
    return 0;
}

// from bike_note_draw: install once, when switched on and a bike is on screen
static void bike_nl_frame(double now)
{
    if (g_bikeNativeLean && g_nlState == 0 && InterlockedCompareExchange(&g_nlState, 1, 0) == 0)
    {
        HANDLE t = CreateThread(NULL, 0, bike_nl_install_thread, NULL, 0, NULL);
        if (t != NULL)
        {
            CloseHandle(t);
        }
        else
        {
            InterlockedExchange(&g_nlState, 0);
        }
    }
    static double logT = 0.0;
    if (g_nlState == 2 && g_bikeNativeLean && now - logT > 5.0)
    {
        logT = now;
        char line[200];
        _snprintf_s(line, sizeof(line), _TRUNCATE,
                    "mgsvcs_core: bike native lean: mode %d, hook calls %ld, bike poses seen %ld, leaned %ld, lean now %.1f deg "
                    "(all bones %d, rider native %d)", g_nlModeInstalled, (long)g_nlCalls, (long)g_nlBikes, (long)g_nlHits,
                    g_nlLean * 57.2958f, g_bikeNativeAllBones, g_bikeNativeRider);
        log_core(line);
    }
}
