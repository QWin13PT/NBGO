// Photo mode (ADR-0045): its own window and hotkey, a free camera, pause, time of day, weather, Fox's DOF and FOV.
//
// Method and data from Otis_Inf's IGCS MGS5 camera (Injectable Generic Camera System, Cameras/MGS5,
// Copyright (c) 2017-2019 Frans Bouma, BSD 2-Clause; see PRIOR_ART.md): byte patterns find six spots in the game's
// code; each spot gets a 14-byte absolute jump to a small stub that records the game struct's address (and, while
// our override is on, skips the game's own write), runs the original instructions and jumps back. Our menu then
// reads / writes the structs. Patterns re-checked on 1.0.15.4 (tools/aob_scan.py, tools/disasm_sites.py): ToD and
// timestop differ from 1.0.12 only in instruction encoding. Memory only, never on disk; a site whose pattern is
// not found exactly once is left alone (that control stays greyed out).
//
// Included once by mgsvcs_core.cpp after the feature globals; uses log_core and ll_readable.

// struct field offsets (IGCS GameConstants.h)
static const int kPhTodSeconds = 0x4C;       // int, seconds since midnight (a copy Fox refreshes every frame)
static const int kPhClockSeconds = 0xED0;    // float on the clock object (rbp at the ToD site): THE time of day,
                                             // seconds; Fox adds dt * [+ED4] to it each frame (exe+537f70..53801f)
static const int kPhCamQuat = 0xF0;          // float4 rotation (x y z w), camera to world
static const int kPhCamPos = 0x100;          // float3 position, metres
static const int kPhWeather = 0x10;          // int[3]: current, next (the one being faded to), requested (0 clear .. 4 fog)
static const int kPhWeatherBlend = 0x1C;     // float 0..1: the fade current -> next (~20 s real time), 1 when none runs.
                                             // Not IGCS's 0x20: on 1.0.15.4 +0x20 is always -1 (probe run 2026-10-18,
                                             // analysis/ghidra_recon.md section 9)
static const int kPhTimestop = 0x38;         // byte, 1 = frozen
static const int kPhDofFocus = 0x108;        // float, metres
static const int kPhDofFocal = 0x110;        // float, mm
static const int kPhDofAperture = 0x124;     // float, f-number
static const int kPhFov = 0x0C;              // float, focal-length-like (higher = zoomed in)

enum { kPhTod, kPhWeatherSite, kPhTimestopSite, kPhDofStruct, kPhDofWrite, kPhFovWrite, kPhCamera, kPhSiteCount };

struct PhSite
{
    const char* name;
    const char* pattern;
    int length;  // bytes replaced (>= 14), all position independent
};

static const PhSite kPhSites[kPhSiteCount] = {
    // mov rax,[rbx] / mov rcx,rbx / movss xmm1,[rbp+ED4]   (rax = ToD struct, returned by the call before)
    { "time of day", "48 8B 03 48 8B CB F3 0F 10 8D D4 0E 00 00 FF 50 10", 14 },
    // mov r13d,[rax+14] / mov r12d,[rax+10] / movss xmm8,[rax+ED8]   (rax = weather struct)
    { "weather", "44 8B 68 14 44 8B 60 10 F3 44 0F 10 80 D8 0E 00 00", 17 },
    // mov rdx,A6E55C1D152B / mov rbx,[r14] / mov r9,[rax]   (rdi = timestop struct, read later at [rdi+38])
    { "pause", "48 BA 2B 15 1D 5C E5 A6 00 00 49 8B 1E 4C 8B 08 45 33 C0 48 8B C8", 16 },
    // movss xmm1,[r14+38] / movss [rdi+108],xmm1   (rdi = DOF struct; the focus-distance write)
    { "DOF focus", "F3 41 0F 10 4E 38 F3 0F 11 8F 08 01 00 00 F3 41 0F 10 56 4C", 14 },
    // focal length +110, +114, aperture +124: three load / store pairs
    { "DOF lens", "F3 0F 10 4D 17 F3 0F 11 8F 10 01 00 00 F3 0F 10 45 07 F3 0F 11 87 14 01 00 00", 40 },
    // mulss xmm1,[rsi+5B8] / addss xmm1,xmm0 / movss [rcx+0C],xmm1   (rcx = camera struct, +0C = FOV)
    { "FOV", "F3 0F 59 8E B8 05 00 00 F3 0F 58 C8 F3 0F 11 49 0C 8B 86 24 02 00 00", 17 },
    // movaps xmm0,[rdx] / movaps [rcx+F0],xmm0 / movaps xmm1,[rdx+10] / movaps [rcx+100],xmm1 / ret
    // (rcx = gameplay camera struct; the stub skips both stores while the free camera is on)
    { "camera", "0F 28 02 0F 29 81 F0 00 00 00 0F 28 4A 10 0F 29 89 00 01 00 00 C3", 21 },
};

static volatile unsigned long long g_phStruct[kPhSiteCount];  // written by the stubs
static volatile unsigned char g_phDofOverride = 0;           // stubs skip Fox's DOF writes while set
static volatile unsigned char g_phFovOverride = 0;           // stub skips Fox's FOV write while set
static volatile unsigned char g_phFreecam = 0;               // stub skips Fox's camera writes while set
static volatile unsigned long long g_phClock = 0;           // clock object (rbp at the ToD site)
static int g_phInstalled = 0;                                // bit per site
static volatile LONG g_phHits[kPhSiteCount];                 // stub runs of the lens and camera sites (ph_lens_status)
static int g_photoEnable = 1;                                // [photo] enable

// ---- pattern scan over the exe's executable sections, in memory ----

static int ph_parse(const char* pat, unsigned char* bytes, unsigned char* mask, int cap)
{
    int n = 0;
    while (*pat && n < cap)
    {
        while (*pat == ' ')
        {
            pat++;
        }
        if (!*pat)
        {
            break;
        }
        if (pat[0] == '?')
        {
            bytes[n] = 0;
            mask[n] = 0;
        }
        else
        {
            bytes[n] = (unsigned char)strtoul(pat, NULL, 16);
            mask[n] = 1;
        }
        n++;
        pat += 2;
    }
    return n;
}

// Returns the address if the pattern occurs exactly once in executable memory, else NULL (*count = hits).
static unsigned char* ph_find_unique(const char* pat, int* count)
{
    unsigned char bytes[64], mask[64];
    const int n = ph_parse(pat, bytes, mask, 64);
    unsigned char* base = (unsigned char*)GetModuleHandleW(NULL);
    IMAGE_NT_HEADERS64* nt = (IMAGE_NT_HEADERS64*)(base + ((IMAGE_DOS_HEADER*)base)->e_lfanew);
    IMAGE_SECTION_HEADER* sec = IMAGE_FIRST_SECTION(nt);
    unsigned char* found = NULL;
    *count = 0;
    for (int s = 0; s < nt->FileHeader.NumberOfSections; s++)
    {
        if (!(sec[s].Characteristics & IMAGE_SCN_MEM_EXECUTE) || sec[s].Misc.VirtualSize < (DWORD)n)
        {
            continue;
        }
        unsigned char* p = base + sec[s].VirtualAddress;
        unsigned char* end = p + sec[s].Misc.VirtualSize - n;
        if (!ll_readable(p, sec[s].Misc.VirtualSize))
        {
            continue;
        }
        while (p <= end)
        {
            p = (unsigned char*)memchr(p, bytes[0], (size_t)(end - p) + 1);
            if (p == NULL)
            {
                break;
            }
            int k = 1;
            while (k < n && (!mask[k] || p[k] == bytes[k]))
            {
                k++;
            }
            if (k == n)
            {
                if (++*count == 1)
                {
                    found = p;
                }
            }
            p++;
        }
    }
    return *count == 1 ? found : NULL;
}

// ---- stub emitter (x64 machine code) ----

struct PhEmit
{
    unsigned char* p;
};

static void ph_b(PhEmit* e, const unsigned char* src, int n)
{
    memcpy(e->p, src, (size_t)n);
    e->p += n;
}

static void ph_u8(PhEmit* e, unsigned char v) { *e->p++ = v; }

static void ph_u64(PhEmit* e, unsigned long long v)
{
    memcpy(e->p, &v, 8);
    e->p += 8;
}

// mov [dst], reg  (reg 0..7: rax rcx rdx rbx rsp rbp rsi rdi), using a pushed scratch register
static void ph_capture(PhEmit* e, int reg, volatile void* dst)
{
    const int scratch = reg == 0 ? 1 : 0;
    ph_u8(e, (unsigned char)(0x50 + scratch));                       // push scratch
    ph_u8(e, 0x48);
    ph_u8(e, (unsigned char)(0xB8 + scratch));                       // mov scratch, imm64
    ph_u64(e, (unsigned long long)(const void*)dst);
    ph_u8(e, 0x48);
    ph_u8(e, 0x89);
    ph_u8(e, (unsigned char)((reg << 3) | scratch));                 // mov [scratch], reg
    ph_u8(e, (unsigned char)(0x58 + scratch));                       // pop scratch
}

// lock inc dword [counter]; pushfq / popfq keep the flags
static void ph_count(PhEmit* e, volatile LONG* counter)
{
    ph_u8(e, 0x9C);                                                  // pushfq
    ph_u8(e, 0x50);                                                  // push rax
    ph_u8(e, 0x48);
    ph_u8(e, 0xB8);                                                  // mov rax, imm64
    ph_u64(e, (unsigned long long)(const void*)counter);
    ph_u8(e, 0xF0);
    ph_u8(e, 0xFF);
    ph_u8(e, 0x00);                                                  // lock inc dword [rax]
    ph_u8(e, 0x58);                                                  // pop rax
    ph_u8(e, 0x9D);                                                  // popfq
}

// sets ZF = (*flag == 0); pop keeps the flags. Follow with ph_jnz_over.
static void ph_test_flag(PhEmit* e, volatile unsigned char* flag)
{
    ph_u8(e, 0x50);                                                  // push rax
    ph_u8(e, 0x48);
    ph_u8(e, 0xB8);                                                  // mov rax, imm64
    ph_u64(e, (unsigned long long)(const void*)flag);
    ph_u8(e, 0x80);
    ph_u8(e, 0x38);
    ph_u8(e, 0x00);                                                  // cmp byte [rax], 0
    ph_u8(e, 0x58);                                                  // pop rax
}

// jnz +n: skip the next n bytes while the flag is set
static void ph_jnz_over(PhEmit* e, int n)
{
    ph_u8(e, 0x75);
    ph_u8(e, (unsigned char)n);
}

static void ph_jmp_abs(PhEmit* e, const unsigned char* to)
{
    static const unsigned char op[6] = { 0xFF, 0x25, 0, 0, 0, 0 };   // jmp [rip+0]
    ph_b(e, op, 6);
    ph_u64(e, (unsigned long long)(const void*)to);
}

static unsigned char* g_phPool = NULL;
static int g_phPoolUsed = 0;

// Builds the stub for site i (original code at t) into the pool; returns its start.
static unsigned char* ph_build(int i, const unsigned char* t)
{
    PhEmit e = { g_phPool + g_phPoolUsed };
    unsigned char* start = e.p;
    const unsigned char* back = t + kPhSites[i].length;
    if (i >= kPhDofStruct)
    {
        ph_count(&e, &g_phHits[i]);   // how often the game runs the lens and camera code (one camera = once a frame)
    }
    switch (i)
    {
    case kPhTod:
        ph_capture(&e, 0, &g_phStruct[i]);  // rax
        ph_capture(&e, 5, &g_phClock);      // rbp: the clock object ([rbp+ED0] is read by the copied movss)
        ph_b(&e, t, 14);
        break;
    case kPhWeatherSite:
        ph_capture(&e, 0, &g_phStruct[i]);  // rax
        ph_b(&e, t, 17);
        break;
    case kPhTimestopSite:
        ph_capture(&e, 7, &g_phStruct[i]);  // rdi
        ph_b(&e, t, 16);
        break;
    case kPhDofStruct:
        ph_capture(&e, 7, &g_phStruct[i]);  // rdi
        ph_b(&e, t, 6);                     // movss xmm1,[r14+38]
        ph_test_flag(&e, &g_phDofOverride);
        ph_jnz_over(&e, 8);
        ph_b(&e, t + 6, 8);                 // movss [rdi+108],xmm1
        break;
    case kPhDofWrite:
        // override on: keep the three loads (registers stay as the game expects), skip the three stores
        ph_test_flag(&e, &g_phDofOverride);
        ph_jnz_over(&e, 40 + 14);
        ph_b(&e, t, 40);
        ph_jmp_abs(&e, back);
        ph_b(&e, t + 0, 5);                 // movss xmm1,[rbp+17]
        ph_b(&e, t + 13, 5);                // movss xmm0,[rbp+07]
        ph_b(&e, t + 26, 6);                // movss xmm1,[r14+44]
        break;
    case kPhFovWrite:
        ph_capture(&e, 1, &g_phStruct[i]);  // rcx
        ph_b(&e, t, 12);                    // mulss / addss
        ph_test_flag(&e, &g_phFovOverride);
        ph_jnz_over(&e, 5);
        ph_b(&e, t + 12, 5);                // movss [rcx+0C],xmm1
        break;
    case kPhCamera:
        ph_capture(&e, 1, &g_phStruct[i]);  // rcx
        ph_b(&e, t, 3);                     // movaps xmm0,[rdx]
        ph_test_flag(&e, &g_phFreecam);
        ph_jnz_over(&e, 7);
        ph_b(&e, t + 3, 7);                 // movaps [rcx+F0],xmm0
        ph_b(&e, t + 10, 4);                // movaps xmm1,[rdx+10]
        ph_test_flag(&e, &g_phFreecam);
        ph_jnz_over(&e, 7);
        ph_b(&e, t + 14, 7);                // movaps [rcx+100],xmm1
        break;
    }
    ph_jmp_abs(&e, back);
    g_phPoolUsed = (int)(e.p - g_phPool + 15) & ~15;
    return start;
}

static int ph_patch(unsigned char* t, int length, const unsigned char* stub)
{
    unsigned char code[64];
    DWORD old = 0;
    code[0] = 0xFF;
    code[1] = 0x25;
    memset(code + 2, 0, 4);
    memcpy(code + 6, &stub, 8);
    memset(code + 14, 0x90, (size_t)(length - 14));  // nops; never reached (the stub jumps past them)
    if (!VirtualProtect(t, (SIZE_T)length, PAGE_EXECUTE_READWRITE, &old))
    {
        return 0;
    }
    memcpy(t, code, (size_t)length);
    VirtualProtect(t, (SIZE_T)length, old, &old);
    FlushInstructionCache(GetCurrentProcess(), t, (SIZE_T)length);
    return 1;
}

static DWORD WINAPI ph_install_thread(LPVOID)
{
    unsigned char* where[kPhSiteCount] = {};
    int counts[kPhSiteCount] = {};
    char line[200];
    // the code may be unpacked after we load: retry for up to a minute until every site is found
    for (int tries = 0; tries < 120; tries++)
    {
        int all = 1;
        for (int i = 0; i < kPhSiteCount; i++)
        {
            if (where[i] == NULL)
            {
                where[i] = ph_find_unique(kPhSites[i].pattern, &counts[i]);
                all &= where[i] != NULL;
            }
        }
        if (all)
        {
            break;
        }
        Sleep(500);
    }
    g_phPool = (unsigned char*)VirtualAlloc(NULL, 4096, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
    if (g_phPool == NULL)
    {
        log_core("mgsvcs_core: photo: no memory for stubs, photo mode off");
        return 0;
    }
    for (int i = 0; i < kPhSiteCount; i++)
    {
        if (i == kPhTimestopSite)
        {
            // Pause removed (human 2026-10-11): IGCS's timestop byte (0 -> 1 -> 0, logged) leaves the game misbehaving
            // after photo mode on 1.0.15.4. Not patched at all until a better pause is found.
            continue;
        }
        if (where[i] == NULL)
        {
            sprintf_s(line, sizeof(line), "mgsvcs_core: photo: %s not hooked (pattern found %d times, need 1)",
                kPhSites[i].name, counts[i]);
            log_core(line);
            continue;
        }
        unsigned char* stub = ph_build(i, where[i]);
        if (ph_patch(where[i], kPhSites[i].length, stub))
        {
            g_phInstalled |= 1 << i;
            sprintf_s(line, sizeof(line), "mgsvcs_core: photo: %s hooked at exe+%llx", kPhSites[i].name,
                (unsigned long long)(where[i] - (unsigned char*)GetModuleHandleW(NULL)));
        }
        else
        {
            sprintf_s(line, sizeof(line), "mgsvcs_core: photo: %s: VirtualProtect failed, not hooked", kPhSites[i].name);
        }
        log_core(line);
    }
    return 0;
}

static void photo_start(void)
{
    if (g_photoEnable)
    {
        CreateThread(NULL, 0, ph_install_thread, NULL, 0, NULL);
    }
}

// ---- struct access (only while the stub has seen the struct and the memory is readable) ----

static unsigned char* ph_struct(int site, int need)
{
    unsigned char* p = (unsigned char*)(size_t)g_phStruct[site];
    return (g_phInstalled & (1 << site)) && p != NULL && ll_readable(p, (size_t)need) ? p : NULL;
}


// ---- free camera (IGCS Camera.cpp conventions: camera space x = left, y = up, z = forward;
//      rotation = roll, then pitch, then yaw; DirectXMath quaternion order) ----

struct PhQuat
{
    float x, y, z, w;
};

// DirectXMath XMQuaternionMultiply(a, b): rotation a first, then b (= Hamilton b * a)
static PhQuat ph_qmul(PhQuat a, PhQuat b)
{
    PhQuat r;
    r.w = b.w * a.w - b.x * a.x - b.y * a.y - b.z * a.z;
    r.x = b.w * a.x + a.w * b.x + b.y * a.z - b.z * a.y;
    r.y = b.w * a.y + a.w * b.y + b.z * a.x - b.x * a.z;
    r.z = b.w * a.z + a.w * b.z + b.x * a.y - b.y * a.x;
    return r;
}

static PhQuat ph_qaxis(float x, float y, float z, float angle)
{
    const float s = sinf(angle * 0.5f);
    PhQuat q = { x * s, y * s, z * s, cosf(angle * 0.5f) };
    return q;
}

// v rotated by q (q v q*)
static void ph_rotate(PhQuat q, const float v[3], float out[3])
{
    const float tx = 2.0f * (q.y * v[2] - q.z * v[1]);
    const float ty = 2.0f * (q.z * v[0] - q.x * v[2]);
    const float tz = 2.0f * (q.x * v[1] - q.y * v[0]);
    out[0] = v[0] + q.w * tx + (q.y * tz - q.z * ty);
    out[1] = v[1] + q.w * ty + (q.z * tx - q.x * tz);
    out[2] = v[2] + q.w * tz + (q.x * ty - q.y * tx);
}

struct PhCam
{
    float pos[3];
    float yaw, pitch, roll;  // radians
    float speed;             // metres per second
    float lookSpeed;         // radians per pixel
};

static PhCam g_phCam = { { 0, 0, 0 }, 0, 0, 0, 4.0f, 0.0025f };

static PhQuat ph_cam_quat(const PhCam* c)
{
    // IGCS calculateLookQuaternion: XMQuaternionMultiply(zQ(roll), XMQuaternionMultiply(xQ(-pitch), yQ(-yaw)))
    const PhQuat xq = ph_qaxis(1, 0, 0, -c->pitch);
    const PhQuat yq = ph_qaxis(0, 1, 0, -c->yaw);
    const PhQuat zq = ph_qaxis(0, 0, 1, c->roll);
    return ph_qmul(zq, ph_qmul(xq, yq));
}

// Starts the free camera where Fox's camera is: forward = rotate(0,0,1) = (-sin yaw cos p, sin p, cos yaw cos p)
static void ph_cam_from_game(PhCam* c, const unsigned char* cam)
{
    const float* q = (const float*)(cam + kPhCamQuat);
    const float* p = (const float*)(cam + kPhCamPos);
    const float fwdLocal[3] = { 0, 0, 1 };
    float f[3];
    PhQuat gq = { q[0], q[1], q[2], q[3] };
    ph_rotate(gq, fwdLocal, f);
    c->pitch = asinf(f[1] < -1.0f ? -1.0f : f[1] > 1.0f ? 1.0f : f[1]);
    c->yaw = atan2f(-f[0], f[2]);
    c->roll = 0.0f;
    c->pos[0] = p[0];
    c->pos[1] = p[1];
    c->pos[2] = p[2];
}

// Keyboard / mouse through ImGui (our window procedure feeds it and keeps the input from the game while photo mode
// is open). WASD move, Q / E down / up (world vertical), Shift fast, Ctrl slow, right mouse held = look, wheel = zoom.
static void ph_cam_update(PhCam* c, unsigned char* cam, float* fov)
{
    ImGuiIO& io = ImGui::GetIO();
    const float dt = io.DeltaTime > 0.1f ? 0.1f : io.DeltaTime;
    float mv[3] = { 0, 0, 0 };
    float up = 0.0f;
    if (!io.WantTextInput)
    {
        if (ImGui::IsKeyDown(ImGuiKey_W)) mv[2] += 1.0f;
        if (ImGui::IsKeyDown(ImGuiKey_S)) mv[2] -= 1.0f;
        if (ImGui::IsKeyDown(ImGuiKey_D)) mv[0] -= 1.0f;  // camera x is left
        if (ImGui::IsKeyDown(ImGuiKey_A)) mv[0] += 1.0f;
        if (ImGui::IsKeyDown(ImGuiKey_E)) up += 1.0f;
        if (ImGui::IsKeyDown(ImGuiKey_Q)) up -= 1.0f;
    }
    float speed = c->speed * dt;
    if (io.KeyShift) speed *= 5.0f;
    if (io.KeyCtrl) speed *= 0.2f;
    if (ImGui::IsMouseDown(ImGuiMouseButton_Right) && !io.WantCaptureMouse)
    {
        c->yaw += io.MouseDelta.x * c->lookSpeed;
        c->pitch -= io.MouseDelta.y * c->lookSpeed;
        if (c->pitch > 1.55f) c->pitch = 1.55f;
        if (c->pitch < -1.55f) c->pitch = -1.55f;
    }
    if (!io.WantTextInput)
    {
        // roll: Z / C, 45 degrees per second (Shift / Ctrl scale it like movement), held within +-90
        const float rollRate = 0.785f * dt * (io.KeyShift ? 3.0f : 1.0f) * (io.KeyCtrl ? 0.25f : 1.0f);
        if (ImGui::IsKeyDown(ImGuiKey_Z)) c->roll -= rollRate;
        if (ImGui::IsKeyDown(ImGuiKey_C)) c->roll += rollRate;
        if (c->roll > 1.5708f) c->roll = 1.5708f;
        if (c->roll < -1.5708f) c->roll = -1.5708f;
    }
    // wheel = move speed (human 2026-10-21; zoom is the Focal length row under CAMERA SETTINGS)
    (void)fov;
    if (io.MouseWheel != 0.0f && !io.WantCaptureMouse)
    {
        c->speed *= powf(1.15f, io.MouseWheel);
        c->speed = c->speed < 0.2f ? 0.2f : c->speed > 50.0f ? 50.0f : c->speed;
    }
    const PhQuat q = ph_cam_quat(c);
    float d[3];
    ph_rotate(q, mv, d);
    c->pos[0] += d[0] * speed;
    c->pos[1] += d[1] * speed + up * speed;
    c->pos[2] += d[2] * speed;
    float* gq = (float*)(cam + kPhCamQuat);
    float* gp = (float*)(cam + kPhCamPos);
    gq[0] = q.x;
    gq[1] = q.y;
    gq[2] = q.z;
    gq[3] = q.w;
    gp[0] = c->pos[0];
    gp[1] = c->pos[1];
    gp[2] = c->pos[2];
}

// ---- photo mode state ----

static volatile int g_photoWanted = 0;   // hotkey / menu button (any thread)
static int g_photoActive = 0;            // render thread: entered, restore on leave
static int g_photoHotkey = VK_DELETE;    // [photo] hotkey
static int g_phPanelHidden = 0;          // H: hide the panel (and the cursor) for a clean frame
// TIME AND WEATHER > Clouds (ADR-0070 am. 17, 2026-10-30; human: "a slider ... so I can select the amount of clouds I want in
// the screen and its impact on weather"): our clouds' cover for the shot, through [clouds] cover_override (that cover
// everywhere, at once). The value before photo mode comes back when it closes.
static float g_phCloudsSaved = -1.0f;
static int g_phCloudsSet = 0;

struct PhPhoto
{
    int pausedByUs;
    int savedPause;
    unsigned char* pauseAt;
    int holdTime;
    float heldSeconds;
    float dofFocus, dofFocal, dofAperture;
    float fov, fovOriginal;
    int fovValid;
    int recapture;  // "back to the game's camera": pick Fox's camera up again next frame
};

static PhPhoto g_ph = {};
static int g_phLensLogged = 0;          // one calibration log line per photo session
static char g_phPickNote[96] = "";       // last click-to-focus result, shown under CAMERA SETTINGS
// Focal length (CAMERA SETTINGS): the wanted 35 mm-equivalent lens; photo_draw sets Fox's zoom value = wanted / g_phFovK.
static float g_phFocalTarget = 0.0f;    // 0 = take the view the game has
static float g_phFovK = 0.0f;           // view 35 mm-equivalent / Fox zoom value (measured per session; ~1.777)
static int g_phFovChanged = 0;          // we changed Fox's zoom this session (the factor is measured before that)
// Exposure (CAMERA SETTINGS): EV on top of the game's, applied by the combine's exposure factor (mgsvcs_core.cpp
// exposure_update, after Fox's own exposure meter, so the game does not adapt back)
static float g_phExposureEv = 0.0f;
// Lens blur (ADR-0055, mgsvcs_photodof.h): 0 = the game's DOF with our lens values, 1 = PHOTO: our own lens blur in
// place of Fox's ImageBlend. Off by default (one new layer at a time).
static int g_phLensBlur = 0;
static float g_phBokeh = 0.9f;          // bokeh brightness: CinematicDOF HighlightBoost 0..0.95 (its default 0.9)
static int g_phBladesIdx = 0;           // index into kPhBladeCounts
static int g_phBlades = 0;              // 0 = round, else aperture blades
static float g_phBladeRot = 0.0f;       // degrees
static int g_phDofQuality = 0;          // 0 STANDARD, 1 HIGH (more samples, slower)
static float g_phMaxBlur = 32.0f;       // largest blur radius, half-res pixels at 1080p (scaled with the resolution)
static int g_phLensType = 0;            // 0 SPHERICAL (round bokeh), 1 ANAMORPHIC (tall ovals)
static float g_phSqueeze = 1.5f;        // anamorphic oval height / width
static float g_phCatsEye = 0.0f;        // 0 = all ovals upright, 1 = turned around the centre of the frame
static float g_phFoxHdr = 1.0f;         // real highlights: Fox's HDR luminance (scene alpha) into the bokeh (v2)
static const char* const kPhBladeNames[] = { "ROUND", "5 BLADES", "6 BLADES", "7 BLADES", "8 BLADES", "9 BLADES" };
static const int kPhBladeCounts[] = { 0, 5, 6, 7, 8, 9 };

static float photo_exposure_scale(void)
{
    return g_photoActive && g_phExposureEv != 0.0f ? exp2f(g_phExposureEv) : 1.0f;
}

// Pause through the game's own Lua (mgsvcs_photolua.h); IGCS's timestop byte is no longer used.
static volatile int g_phPauseWant = 0;
// Hide the game's HUD while photo mode is open (human 2026-10-21), through the same Lua module: every UI element of
// TppDefine.UI_STATUS_TYPE_ALL except the pause menu set INVALID, and put back with UnsetStatus. Our own overlays
// (hitmarker) check this too.
static volatile int g_phHideHud = 1;
// SNAKE (2026-10-29, human: "my snake has its body full of blood"), through the same Lua module: CLEAN = the shower
// (Player.ResetDirtyEffect: blood and mud off, for good); FLIES = the game's / ON / OFF while photo mode is open (the
// time-away-from-base clock held, put back on leaving)
static volatile LONG g_phCleanReq = 0;
static volatile int g_phFlies = 0;
static int photo_lua_hud_hidden(void);   // mgsvcs_photolua.h
static int photo_lua_alive(void);    // mgsvcs_photolua.h
static int photo_lua_paused(void);   // mgsvcs_photolua.h
// Filters: VANILLA (Fox's image), BLACK & WHITE and MGS1 CODEC (photo_filter.hlsl), 80s MOVIE and E3 2013 (the Image
// page's filters, ADR-0047, each with its Intensity). Opening photo mode starts on the filter the game is using; leaving
// puts the game's filter and intensity back exactly as they were.
enum { kPhFilterVanilla, kPhFilterBw, kPhFilter80s, kPhFilterE3, kPhFilterCodec, kPhFilterDelta, kPhFilterCount };
static int g_phFilter = kPhFilterVanilla;
static int g_phFilmSaved = 0;        // 1 = the game's filter state is saved (photo_film_save), put back on leaving
static int photo_filter_get(void);   // mgsvcs_core.cpp, after mgsvcs_film.h: 0 off, 1 80s MOVIE, 2 E3 2013, 3 MGS DELTA
static void photo_filter_set(int v);
static int photo_intensity_get(void);   // 0 LOW, 1 MEDIUM, 2 HIGH, -1 custom (sliders moved on the Image page)
static void photo_intensity_set(int v);
static void photo_film_save(void);
static void photo_film_restore(void);
// Frame: letterbox / crop and composition grid
static int g_phAspect = 0;
static int g_phGrid = 0;
static const char* const kPhAspectNames[] = { "SCREEN", "2.39 : 1", "2 : 1", "1.85 : 1", "16 : 9", "3 : 2", "4 : 3",
    "1 : 1", "4 : 5", "9 : 16" };
static const float kPhAspects[] = { 0.0f, 2.39f, 2.0f, 1.85f, 16.0f / 9.0f, 1.5f, 4.0f / 3.0f, 1.0f, 0.8f, 9.0f / 16.0f };
static const char* const kPhGridNames[] = { "OFF", "THIRDS", "GOLDEN RATIO", "CENTRE" };
static const char* const kPhFilterNames[] = { "VANILLA", "BLACK & WHITE", "KOJIMA 80s", "E3 2013 REVEAL", "MGS1 CODEC",
    "MGS DELTA" };
static const char* const kPhIntensityNames[] = { "LOW", "MEDIUM", "HIGH", "CUSTOM" };

static void ph_set_pause(int on)
{
    char line[160];
    unsigned char* ts = ph_struct(kPhTimestopSite, kPhTimestop + 4);
    if (on && !g_ph.pausedByUs && ts != NULL)
    {
        // +38 is a 4-byte state with special cases (1, 16, 32, 64); IGCS writes byte 1 to freeze. Unpausing restores
        // the exact value found (writing 0 left the game stuck, human 2026-10-11).
        g_ph.pauseAt = ts;
        g_ph.savedPause = *(int*)(ts + kPhTimestop);
        ts[kPhTimestop] = 1;
        g_ph.pausedByUs = 1;
        sprintf_s(line, sizeof(line), "mgsvcs_core: photo: pause: state was %d (0x%x), now %d", g_ph.savedPause,
            g_ph.savedPause, *(int*)(ts + kPhTimestop));
        log_core(line);
    }
    else if (!on && g_ph.pausedByUs)
    {
        if (g_ph.pauseAt != NULL && ll_readable(g_ph.pauseAt, kPhTimestop + 4))
        {
            const int now = *(int*)(g_ph.pauseAt + kPhTimestop);
            *(int*)(g_ph.pauseAt + kPhTimestop) = g_ph.savedPause;
            sprintf_s(line, sizeof(line), "mgsvcs_core: photo: unpause: state was %d (0x%x), restored %d", now, now,
                g_ph.savedPause);
            log_core(line);
        }
        g_ph.pausedByUs = 0;
    }
}

static void ph_enter(void)
{
    unsigned char* cam = ph_struct(kPhCamera, kPhCamPos + 12);
    unsigned char* fovs = ph_struct(kPhFovWrite, kPhFov + 4);
    g_photoActive = 1;
    g_phPanelHidden = 0;
    g_ph.recapture = 0;
    g_phLensLogged = 0;
    g_phFocalTarget = 0.0f;   // Focal length starts at the view the game had
    g_phFlies = 0;            // flies start as the game has them
    g_phFovK = 0.0f;
    g_phFovChanged = 0;
    g_phPickNote[0] = 0;
    g_phCloudsSaved = g_cloudsCoverTest;
    g_phCloudsSet = 0;
    if (cam != NULL)
    {
        ph_cam_from_game(&g_phCam, cam);
        g_phFreecam = 1;
    }
    g_ph.fovValid = 0;
    if (fovs != NULL)
    {
        g_ph.fov = g_ph.fovOriginal = *(float*)(fovs + kPhFov);
        g_ph.fovValid = 1;
        g_phFovOverride = 1;
    }
    photo_film_save();
    g_phFilmSaved = 1;
    {
        const int f = photo_filter_get();   // start on the filter the game is using
        g_phFilter = f == 1 ? kPhFilter80s : (f == 2 ? kPhFilterE3 : (f == 3 ? kPhFilterDelta : kPhFilterVanilla));
    }
    log_core(cam != NULL ? "mgsvcs_core: photo mode on (free camera)" : "mgsvcs_core: photo mode on (camera not seen yet)");
}

static void ph_leave(void)
{
    unsigned char* fovs = ph_struct(kPhFovWrite, kPhFov + 4);
    g_phFreecam = 0;
    if (g_phFovOverride && fovs != NULL && g_ph.fovValid)
    {
        *(float*)(fovs + kPhFov) = g_ph.fovOriginal;
    }
    g_phFovOverride = 0;
    g_phDofOverride = 0;
    g_ph.holdTime = 0;
    ph_set_pause(0);
    g_phPauseWant = 0;   // the Lua module unregisters the pause on its next update
    if (g_phFilmSaved)
    {
        photo_film_restore();
        g_phFilmSaved = 0;
    }
    if (g_phCloudsSet)
    {
        char line[160];
        _snprintf_s(line, sizeof(line), _TRUNCATE, "mgsvcs_core: photo: clouds were %s %.0f %%, back to %s", g_cloudsCoverTest < 0.0f ?
            "following the weather," : "set to", (double)(g_cloudsCoverTest < 0.0f ? g_cloudCoverShown : g_cloudsCoverTest) * 100.0,
            g_phCloudsSaved < 0.0f ? "the weather's" : "the developer override");
        log_core(line);
        g_cloudsCoverTest = g_phCloudsSaved;
        g_phCloudsSet = 0;
    }
    g_photoActive = 0;
    log_core("mgsvcs_core: photo mode off");
}

static void photo_toggle(void)
{
    g_photoWanted = g_photoWanted ? 0 : 1;
}

// hotkey thread (50 ms poll)
static void photo_hotkey_poll(void)
{
    static int prev = 0;
    if (!g_photoEnable || g_photoHotkey == 0)
    {
        return;
    }
    const int down = (GetAsyncKeyState(g_photoHotkey) & 0x8000) != 0;
    if (down && !prev)
    {
        photo_toggle();
    }
    prev = down;
}

// render thread: does a UI frame need to run?
static int photo_needs_frame(void)
{
    return g_photoEnable && (g_photoWanted || g_photoActive);
}

static int photo_wants_cursor(void)
{
    return g_photoActive && !g_phPanelHidden;
}

#include "backends/imgui_impl_dx11.h"   // ImGui_ImplDX11_RenderState (draw-callback access to the context)

// ---- focus overlay: tints the sharp zone and draws the focus plane while the focus is dragged ----
// Fox's depth (combine t11) and a GPU copy of cPSScene (combine b2) are taken at the combine draw; the overlay is
// drawn at the end of the frame through an ImGui draw callback (ImGui saves / restores the pipeline state).

static CRITICAL_SECTION g_phFocusLock;
static volatile LONG g_phFocusLockReady = 0;
static ID3D11ShaderResourceView* g_phDepthSrv = NULL;   // AddRef'd, latest combine's depth
static ID3D11Buffer* g_phSceneCopy = NULL;              // our copy of cPSScene
static ID3D11Buffer* g_phFocusCb = NULL;
static ID3D11VertexShader* g_phFocusVs = NULL;
static ID3D11PixelShader* g_phFocusPs = NULL;
static int g_phFocusFailed = 0;
static int g_phFocusHeld = 0;           // a lens slider is held this frame (the overlay shows only then)
// CPU copy of the main camera's cPSScene at the combine (rows 4..7 m_projection, 21 m_projectionParam): the lens
// focal length from the zoom, and the distance of a clicked pixel
static float g_phScene[120];
static int g_phSceneValid = 0;
static int g_phLinkLens = 1;            // DOF focal length = the view's (one lens, like a real camera; always on)

// 35 mm-equivalent focal length of the current view: full-frame sensor height 24 mm, so
// f = 12 mm / tan(fovY / 2) = 12 mm * m_projection[1][1] (row 5, column 1). 0 if not known yet.
static float ph_view_focal_mm(void)
{
    if (!g_phSceneValid)
    {
        return 0.0f;
    }
    const float sy = fabsf(g_phScene[4 * 5 + 1]);
    return sy > 0.05f && sy < 1000.0f ? 12.0f * sy : 0.0f;
}

// ---- lens status (2026-10-29: Focal length and DOF stopped working under the lighting add-on) ----
// Whether the game still runs our lens sites once a frame for one camera, and whether what we write is what the view
// shows. Logged every 5 s in photo mode and written into autotest reports (lens variants).
static unsigned long long g_phLastPtr[kPhSiteCount];
static LONG g_phPtrChanges[kPhSiteCount];   // the captured struct changed between two frames (two cameras through a site?)
static LONG g_phStatusFrames = 0;
static LONG g_phStatusHits[kPhSiteCount];   // g_phHits at the last status line
static DWORD g_phStatusTick = 0;
static int g_phStatusQuiet = 0;            // set by the autotest during a run: its report takes the lines

// once a frame in photo mode (photo_draw)
static void ph_lens_sample(void)
{
    for (int i = kPhDofStruct; i < kPhSiteCount; i++)
    {
        const unsigned long long p = g_phStruct[i];
        if (p != g_phLastPtr[i] && g_phLastPtr[i] != 0)
        {
            g_phPtrChanges[i]++;
        }
        g_phLastPtr[i] = p;
    }
    g_phStatusFrames++;
}

// Hits per frame and pointer changes since the last call, then the lens as we want it against what the structs and
// the view hold. Resets the counts.
static void ph_lens_status(char* out, size_t cap)
{
    const DWORD now = GetTickCount();
    LONG hits[kPhSiteCount] = {};
    for (int i = kPhDofStruct; i < kPhSiteCount; i++)
    {
        const LONG h = g_phHits[i];
        hits[i] = h - g_phStatusHits[i];
        g_phStatusHits[i] = h;
    }
    const float frames = g_phStatusFrames > 0 ? (float)g_phStatusFrames : 1.0f;
    unsigned char* fovs = ph_struct(kPhFovWrite, kPhFov + 4);
    unsigned char* dof = ph_struct(kPhDofStruct, kPhDofAperture + 4);
    _snprintf_s(out, cap, _TRUNCATE,
        "lens: %ld frames in %.1f s; site runs per frame: DOF focus %.2f, DOF lens %.2f, FOV %.2f, camera %.2f; struct "
        "changes: DOF %ld, FOV %ld, camera %ld; view %.1f mm (wanted %.1f, factor %.3f); Fox zoom ours %.3f, in the "
        "struct %.3f (override %d); DOF override %d: struct focus %.2f m focal %.2f f/%.2f, ours %.2f m %.2f f/%.2f; "
        "lens blur %d",
        (long)g_phStatusFrames, (double)(g_phStatusTick != 0 ? (now - g_phStatusTick) / 1000.0f : 0.0f),
        (double)(hits[kPhDofStruct] / frames), (double)(hits[kPhDofWrite] / frames), (double)(hits[kPhFovWrite] / frames),
        (double)(hits[kPhCamera] / frames), (long)g_phPtrChanges[kPhDofStruct], (long)g_phPtrChanges[kPhFovWrite],
        (long)g_phPtrChanges[kPhCamera], (double)ph_view_focal_mm(), (double)g_phFocalTarget, (double)g_phFovK,
        (double)g_ph.fov, fovs != NULL ? (double)*(float*)(fovs + kPhFov) : -1.0, (int)g_phFovOverride,
        (int)g_phDofOverride, dof != NULL ? (double)*(float*)(dof + kPhDofFocus) : -1.0,
        dof != NULL ? (double)*(float*)(dof + kPhDofFocal) : -1.0,
        dof != NULL ? (double)*(float*)(dof + kPhDofAperture) : -1.0, (double)g_ph.dofFocus, (double)g_ph.dofFocal,
        (double)g_ph.dofAperture, g_phLensBlur);
    for (int i = 0; i < kPhSiteCount; i++)
    {
        g_phPtrChanges[i] = 0;
    }
    g_phStatusFrames = 0;
    g_phStatusTick = now;
}

// Autotest lens variants (mgsvcs_autotest.h): focalMm 0 = the view photo mode opened with; dof = our lens values on
// (focus m, f-number), blur = our lens blur (ADR-0055) on top. Photo mode must be open.
static float g_phTestBaseMm = 0.0f;
static void photo_test_lens(float focalMm, int dof, float focusM, float fnum, int blur, int savedBlur)
{
    if (g_phTestBaseMm <= 0.0f)
    {
        g_phTestBaseMm = g_phFocalTarget > 0.0f ? g_phFocalTarget : ph_view_focal_mm();
    }
    g_phFocalTarget = focalMm > 0.0f ? focalMm : g_phTestBaseMm;
    unsigned char* d = ph_struct(kPhDofStruct, kPhDofAperture + 4);
    if (dof && d != NULL)
    {
        if (!g_phDofOverride)
        {
            g_ph.dofFocal = *(float*)(d + kPhDofFocal);
        }
        g_ph.dofFocus = focusM;
        g_ph.dofAperture = fnum;
        g_phDofOverride = 1;
    }
    else
    {
        g_phDofOverride = 0;
    }
    g_phLensBlur = blur ? 1 : savedBlur;
}

static void ph_focus_lock(void)
{
    if (InterlockedCompareExchange(&g_phFocusLockReady, 1, 0) == 0)
    {
        InitializeCriticalSection(&g_phFocusLock);
        InterlockedExchange(&g_phFocusLockReady, 2);
    }
    while (g_phFocusLockReady != 2)
    {
        Sleep(0);
    }
    EnterCriticalSection(&g_phFocusLock);
}

static int ph_focus_wanted(void)
{
    return g_photoActive && g_phDofOverride && !g_phPanelHidden &&
        g_phFocusHeld;
}

// Called at every combine draw (next to snap_combine), on the combine's context.
static void photo_note_combine(ID3D11DeviceContext* ctx)
{
    if (!g_photoActive || g_phFocusFailed)
    {
        return;   // photo mode open: the lens link and click-to-focus need these even with DOF off
    }
    ID3D11ShaderResourceView* srv = NULL;
    ID3D11Buffer* cb = NULL;
    float cpu[120];
    ctx->PSGetShaderResources(11, 1, &srv);
    ctx->PSGetConstantBuffers(2, 1, &cb);
    const int haveCpu = cb != NULL && load_scene_upload_any(cb, cpu);   // the plugin's CPU copy of this upload
    ph_focus_lock();
    if (haveCpu)
    {
        memcpy(g_phScene, cpu, sizeof(g_phScene));
        g_phSceneValid = 1;
    }
    if (cb != NULL)
    {
        D3D11_BUFFER_DESC bd = {};
        cb->GetDesc(&bd);
        if (g_phSceneCopy == NULL && bd.ByteWidth >= 22 * 16)
        {
            ID3D11Device* dev = NULL;
            ctx->GetDevice(&dev);
            D3D11_BUFFER_DESC nd = {};
            nd.ByteWidth = bd.ByteWidth;
            nd.Usage = D3D11_USAGE_DEFAULT;
            nd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
            if (dev != NULL)
            {
                dev->CreateBuffer(&nd, NULL, &g_phSceneCopy);
                dev->Release();
            }
        }
        if (g_phSceneCopy != NULL)
        {
            D3D11_BUFFER_DESC od = {};
            g_phSceneCopy->GetDesc(&od);
            if (od.ByteWidth == bd.ByteWidth)
            {
                ctx->CopyResource(g_phSceneCopy, cb);
            }
        }
        cb->Release();
    }
    if (srv != NULL)
    {
        if (g_phDepthSrv != NULL)
        {
            g_phDepthSrv->Release();
        }
        g_phDepthSrv = srv;  // keeps the Get's reference
    }
    LeaveCriticalSection(&g_phFocusLock);
}

static int ph_focus_compile(ID3D11Device* dev)
{
    char* src = read_whole_file("mgsvcs_shaders\\photo_focus.hlsl");
    ID3DBlob* vs = NULL;
    ID3DBlob* ps = NULL;
    ID3DBlob* err = NULL;
    if (src == NULL)
    {
        log_core("mgsvcs_core: photo: focus overlay shader missing (mgsvcs_shaders\\photo_focus.hlsl)");
        return 0;
    }
    HRESULT h1 = D3DCompile(src, strlen(src), "photo_focus.hlsl", NULL, NULL, "vs_main", "vs_5_0",
        D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &vs, &err);
    if (err != NULL)
    {
        err->Release();
        err = NULL;
    }
    HRESULT h2 = D3DCompile(src, strlen(src), "photo_focus.hlsl", NULL, NULL, "ps_main", "ps_5_0",
        D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &ps, &err);
    free(src);
    if (FAILED(h1) || FAILED(h2))
    {
        log_core("mgsvcs_core: photo: focus overlay compile failed");
        if (err != NULL)
        {
            log_core((const char*)err->GetBufferPointer());
        }
    }
    else
    {
        dev->CreateVertexShader(vs->GetBufferPointer(), vs->GetBufferSize(), NULL, &g_phFocusVs);
        dev->CreatePixelShader(ps->GetBufferPointer(), ps->GetBufferSize(), NULL, &g_phFocusPs);
        D3D11_BUFFER_DESC bd = {};
        bd.ByteWidth = 64;
        bd.Usage = D3D11_USAGE_DYNAMIC;
        bd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
        bd.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
        dev->CreateBuffer(&bd, NULL, &g_phFocusCb);
    }
    if (vs) vs->Release();
    if (ps) ps->Release();
    if (err) err->Release();
    const int ok = g_phFocusVs != NULL && g_phFocusPs != NULL && g_phFocusCb != NULL;
    log_core(ok ? "mgsvcs_core: photo: focus overlay compiled" : "mgsvcs_core: photo: focus overlay not available");
    return ok;
}

// Sharp zone of a thin lens (35 mm frame, circle of confusion 0.03 mm). HYPOTHESIS: Fox's DOF follows the same
// focus / focal length / f-number model (IGCS labels); the zone is a guide, the image is the truth.
static void ph_focus_limits(float focus, float focalMm, float fnum, float* nearM, float* farM)
{
    const float f = (focalMm > 1.0f ? focalMm : 1.0f) * 0.001f;
    const float n = fnum > 0.1f ? fnum : 0.1f;
    const float h = f * f / (n * 0.00003f) + f;  // hyperfocal distance
    const float s = focus > f * 1.01f ? focus : f * 1.01f;
    *nearM = s * (h - f) / (h + s - 2.0f * f);
    *farM = s < h ? s * (h - f) / (h - s) : 1e6f;
}

static void ph_focus_draw_cb(const ImDrawList*, const ImDrawCmd*)
{
    ImGui_ImplDX11_RenderState* rs = (ImGui_ImplDX11_RenderState*)ImGui::GetPlatformIO().Renderer_RenderState;
    if (rs == NULL || rs->DeviceContext == NULL)
    {
        return;
    }
    ID3D11DeviceContext* ctx = rs->DeviceContext;
    if (g_phFocusVs == NULL && !g_phFocusFailed && !ph_focus_compile(rs->Device))
    {
        g_phFocusFailed = 1;
    }
    if (g_phFocusFailed)
    {
        return;
    }
    ph_focus_lock();
    ID3D11ShaderResourceView* srv = g_phDepthSrv;
    ID3D11Buffer* scene = g_phSceneCopy;
    if (srv == NULL || scene == NULL)
    {
        LeaveCriticalSection(&g_phFocusLock);
        return;
    }
    srv->AddRef();
    scene->AddRef();
    LeaveCriticalSection(&g_phFocusLock);

    ImGuiIO& io = ImGui::GetIO();
    float nearM, farM;
    ph_focus_limits(g_ph.dofFocus, g_ph.dofFocal, g_ph.dofAperture, &nearM, &farM);
    const float fade = 1.0f;
    D3D11_MAPPED_SUBRESOURCE m;
    if (SUCCEEDED(ctx->Map(g_phFocusCb, 0, D3D11_MAP_WRITE_DISCARD, 0, &m)))
    {
        const float p[16] = { g_ph.dofFocus, nearM, farM, fade,
            0.25f, 0.85f, 1.0f, 0.28f,      // zone: cyan, 28 %
            1.0f, 1.0f, 1.0f, 0.95f,        // focus line: white
            io.DisplaySize.x, io.DisplaySize.y, 0.0f, 0.0f };
        memcpy(m.pData, p, sizeof(p));
        ctx->Unmap(g_phFocusCb, 0);
    }
    ID3D11Buffer* oldCb[2] = {};
    ctx->PSGetConstantBuffers(0, 2, oldCb);  // ImGui does not save PS constant buffers: restore them ourselves
    ID3D11Buffer* cbs[2] = { g_phFocusCb, scene };
    const D3D11_RECT full = { 0, 0, (LONG)io.DisplaySize.x, (LONG)io.DisplaySize.y };
    ctx->RSSetScissorRects(1, &full);
    ctx->IASetInputLayout(NULL);
    ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    ctx->VSSetShader(g_phFocusVs, NULL, 0);
    ctx->PSSetShader(g_phFocusPs, NULL, 0);
    ctx->PSSetConstantBuffers(0, 2, cbs);
    ctx->PSSetShaderResources(0, 1, &srv);
    ctx->Draw(3, 0);
    ID3D11ShaderResourceView* nullSrv = NULL;
    ctx->PSSetShaderResources(0, 1, &nullSrv);
    ctx->PSSetConstantBuffers(0, 2, oldCb);
    for (int i = 0; i < 2; i++)
    {
        if (oldCb[i] != NULL)
        {
            oldCb[i]->Release();
        }
    }
    srv->Release();
    scene->Release();
}

static void ph_focus_queue(void)
{
    if (!ph_focus_wanted())
    {
        return;
    }
    ImDrawList* dl = ImGui::GetBackgroundDrawList();
    dl->AddCallback(ph_focus_draw_cb, NULL);
    dl->AddCallback(ImDrawCallback_ResetRenderState, NULL);
}

// ---- click to focus: left click on the picture = focus at that point's distance ----
// The whole depth texture is copied to a staging texture (depth-stencil resources cannot be copied by region) on the
// immediate context, then read a frame or two later without stalling (D3D11_MAP_FLAG_DO_NOT_WAIT).

enum { kPhPickIdle, kPhPickWanted, kPhPickCopied };
static int g_phPick = kPhPickIdle;
static float g_phPickU = 0.0f, g_phPickV = 0.0f;   // clicked point, 0..1 of the screen
static float g_phPickZ = 0.0f, g_phPickW = 0.0f;   // m_projectionParam z, w at the copy
static ID3D11Texture2D* g_phPickStage = NULL;
static D3D11_TEXTURE2D_DESC g_phPickDesc = {};
static int g_phPickTries = 0;
static float g_phMarkU = 0.0f, g_phMarkV = 0.0f;
static DWORD g_phMarkUntil = 0;                    // focus marker shown until this tick

static void ph_pick_done(float metres, const char* note)
{
    g_phPick = kPhPickIdle;
    g_phPickTries = 0;
    _snprintf_s(g_phPickNote, sizeof(g_phPickNote), _TRUNCATE, "%s", note);
    if (metres > 0.0f)
    {
        unsigned char* dof = ph_struct(kPhDofStruct, kPhDofAperture + 4);
        if (!g_phDofOverride && dof != NULL)
        {
            // clicking turns the depth of field on, starting from Fox's own lens
            g_ph.dofFocal = *(float*)(dof + kPhDofFocal);
            g_ph.dofAperture = *(float*)(dof + kPhDofAperture);
            g_phDofOverride = 1;
        }
        g_ph.dofFocus = metres;
        g_phMarkU = g_phPickU;
        g_phMarkV = g_phPickV;
        g_phMarkUntil = GetTickCount() + 1200;
    }
}

static void ph_pick_cb(const ImDrawList*, const ImDrawCmd*)
{
    ImGui_ImplDX11_RenderState* rs = (ImGui_ImplDX11_RenderState*)ImGui::GetPlatformIO().Renderer_RenderState;
    if (rs == NULL || rs->DeviceContext == NULL || g_phPick == kPhPickIdle)
    {
        return;
    }
    ID3D11DeviceContext* ctx = rs->DeviceContext;
    if (ctx->GetType() != D3D11_DEVICE_CONTEXT_IMMEDIATE)
    {
        ph_pick_done(0.0f, "click focus: not available here (deferred context)");
        log_core("mgsvcs_core: photo: click focus skipped - the menu draws on a deferred context");
        return;
    }
    if (g_phPick == kPhPickWanted)
    {
        ID3D11Resource* res = NULL;
        ID3D11Texture2D* tex = NULL;
        ph_focus_lock();
        if (g_phDepthSrv != NULL && g_phSceneValid)
        {
            g_phDepthSrv->GetResource(&res);
            g_phPickZ = g_phScene[4 * 21 + 2];
            g_phPickW = g_phScene[4 * 21 + 3];
        }
        LeaveCriticalSection(&g_phFocusLock);
        if (res == NULL)
        {
            ph_pick_done(0.0f, "click focus: no depth yet");
            return;
        }
        res->QueryInterface(__uuidof(ID3D11Texture2D), (void**)&tex);
        res->Release();
        if (tex == NULL)
        {
            ph_pick_done(0.0f, "click focus: depth is not a 2D texture");
            return;
        }
        D3D11_TEXTURE2D_DESC d;
        tex->GetDesc(&d);
        if (g_phPickStage == NULL || g_phPickDesc.Width != d.Width || g_phPickDesc.Height != d.Height ||
            g_phPickDesc.Format != d.Format || g_phPickDesc.MipLevels != d.MipLevels || g_phPickDesc.ArraySize != d.ArraySize)
        {
            if (g_phPickStage != NULL)
            {
                g_phPickStage->Release();
                g_phPickStage = NULL;
            }
            D3D11_TEXTURE2D_DESC s = d;
            s.Usage = D3D11_USAGE_STAGING;
            s.BindFlags = 0;
            s.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
            s.MiscFlags = 0;
            if (d.SampleDesc.Count == 1)
            {
                rs->Device->CreateTexture2D(&s, NULL, &g_phPickStage);
            }
            g_phPickDesc = d;
        }
        if (g_phPickStage == NULL)
        {
            tex->Release();
            ph_pick_done(0.0f, "click focus: cannot read this depth format");
            return;
        }
        ctx->CopyResource(g_phPickStage, tex);
        tex->Release();
        g_phPick = kPhPickCopied;
        g_phPickTries = 0;
        return;
    }
    // copied: read it once the GPU is done (never wait)
    D3D11_MAPPED_SUBRESOURCE m;
    const HRESULT hr = ctx->Map(g_phPickStage, 0, D3D11_MAP_READ, D3D11_MAP_FLAG_DO_NOT_WAIT, &m);
    if (hr == DXGI_ERROR_WAS_STILL_DRAWING)
    {
        if (++g_phPickTries > 30)
        {
            ph_pick_done(0.0f, "click focus: depth read timed out");
        }
        return;
    }
    if (FAILED(hr))
    {
        ph_pick_done(0.0f, "click focus: depth read failed");
        return;
    }
    const UINT w = g_phPickDesc.Width, h = g_phPickDesc.Height;
    UINT x = (UINT)(g_phPickU * (float)w), y = (UINT)(g_phPickV * (float)h);
    x = x >= w ? w - 1 : x;
    y = y >= h ? h - 1 : y;
    const unsigned char* row = (const unsigned char*)m.pData + (size_t)y * m.RowPitch;
    float d = -1.0f;
    switch (g_phPickDesc.Format)
    {
    case DXGI_FORMAT_R32_TYPELESS:
    case DXGI_FORMAT_R32_FLOAT:
    case DXGI_FORMAT_D32_FLOAT:
        memcpy(&d, row + (size_t)x * 4, 4);
        break;
    case DXGI_FORMAT_R32G8X24_TYPELESS:
    case DXGI_FORMAT_D32_FLOAT_S8X24_UINT:
        memcpy(&d, row + (size_t)x * 8, 4);
        break;
    case DXGI_FORMAT_R24G8_TYPELESS:
    case DXGI_FORMAT_D24_UNORM_S8_UINT:
    {
        unsigned v;
        memcpy(&v, row + (size_t)x * 4, 4);
        d = (float)(v & 0xFFFFFF) / 16777215.0f;
        break;
    }
    default:
        break;
    }
    ctx->Unmap(g_phPickStage, 0);
    char line[160];
    if (d < 0.0f)
    {
        _snprintf_s(line, sizeof(line), _TRUNCATE, "mgsvcs_core: photo: click focus: depth format %d not handled",
            (int)g_phPickDesc.Format);
        log_core(line);
        ph_pick_done(0.0f, "click focus: depth format not handled");
        return;
    }
    if (d <= 1e-7f)
    {
        ph_pick_done(0.0f, "sky: nothing to focus on there");   // reversed Z: 0 = sky
        return;
    }
    // reversed Z, as in the combine: view distance = m_projectionParam.z / (depth - m_projectionParam.w)
    const float denom = d - g_phPickW;
    const float metres = denom > 1e-9f ? g_phPickZ / denom : 0.0f;
    if (!(metres > 0.05f && metres < 100000.0f))
    {
        _snprintf_s(line, sizeof(line), _TRUNCATE, "mgsvcs_core: photo: click focus: depth %g gave %g m (z %g, w %g)",
            (double)d, (double)metres, (double)g_phPickZ, (double)g_phPickW);
        log_core(line);
        ph_pick_done(0.0f, "click focus: distance out of range");
        return;
    }
    char note[96];
    _snprintf_s(note, sizeof(note), _TRUNCATE, "focused at %.2f m", (double)metres);
    ph_pick_done(metres, note);
}

static void ph_pick_queue(void)
{
    ImGuiIO& io = ImGui::GetIO();
    // a left click on the picture (not on the panel) asks for the distance there
    if (ImGui::IsMouseClicked(ImGuiMouseButton_Left) && !io.WantCaptureMouse && g_phPick == kPhPickIdle &&
        io.DisplaySize.x > 0.0f && io.DisplaySize.y > 0.0f)
    {
        g_phPickU = io.MousePos.x / io.DisplaySize.x;
        g_phPickV = io.MousePos.y / io.DisplaySize.y;
        g_phPick = kPhPickWanted;
    }
    if (g_phPick != kPhPickIdle)
    {
        ImDrawList* dl = ImGui::GetBackgroundDrawList();
        dl->AddCallback(ph_pick_cb, NULL);
        dl->AddCallback(ImDrawCallback_ResetRenderState, NULL);
    }
    // the marker: a small focus bracket at the clicked point
    if ((LONG)(g_phMarkUntil - GetTickCount()) > 0)
    {
        ImDrawList* dl = ImGui::GetBackgroundDrawList();
        const ImVec2 c(g_phMarkU * io.DisplaySize.x, g_phMarkV * io.DisplaySize.y);
        const float r = 18.0f * (ImGui::GetFontSize() / 17.0f), k = r * 0.45f;
        const ImU32 col = IM_COL32(255, 255, 255, 230);
        for (int sx = -1; sx <= 1; sx += 2)
        {
            for (int sy = -1; sy <= 1; sy += 2)
            {
                const ImVec2 p(c.x + sx * r, c.y + sy * r);
                dl->AddLine(p, ImVec2(p.x - sx * k, p.y), col, 2.0f);
                dl->AddLine(p, ImVec2(p.x, p.y - sy * k), col, 2.0f);
            }
        }
        dl->AddCircleFilled(c, 2.0f, col);
    }
}

// ---- filters (photo_filter.hlsl): the swapchain image is copied, then drawn back through the filter ----

static ID3D11VertexShader* g_phFiltVs = NULL;
static ID3D11PixelShader* g_phFiltPs = NULL;
static ID3D11Buffer* g_phFiltCb = NULL;
static ID3D11Texture2D* g_phCopyTex = NULL;
static ID3D11ShaderResourceView* g_phCopySrv = NULL;
static D3D11_TEXTURE2D_DESC g_phCopyDesc = {};
static int g_phFiltFailed = 0;

static int ph_filter_compile(ID3D11Device* dev)
{
    char* src = read_whole_file("mgsvcs_shaders\\photo_filter.hlsl");
    ID3DBlob* vs = NULL;
    ID3DBlob* ps = NULL;
    ID3DBlob* err = NULL;
    if (src == NULL)
    {
        log_core("mgsvcs_core: photo: filter shader missing (mgsvcs_shaders\\photo_filter.hlsl)");
        return 0;
    }
    HRESULT h1 = D3DCompile(src, strlen(src), "photo_filter.hlsl", NULL, NULL, "vs_main", "vs_5_0",
        D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &vs, &err);
    if (err != NULL)
    {
        err->Release();
        err = NULL;
    }
    HRESULT h2 = D3DCompile(src, strlen(src), "photo_filter.hlsl", NULL, NULL, "ps_main", "ps_5_0",
        D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &ps, &err);
    free(src);
    if (FAILED(h1) || FAILED(h2))
    {
        log_core("mgsvcs_core: photo: filter compile failed");
        if (err != NULL)
        {
            log_core((const char*)err->GetBufferPointer());
        }
    }
    else
    {
        dev->CreateVertexShader(vs->GetBufferPointer(), vs->GetBufferSize(), NULL, &g_phFiltVs);
        dev->CreatePixelShader(ps->GetBufferPointer(), ps->GetBufferSize(), NULL, &g_phFiltPs);
        D3D11_BUFFER_DESC bd = {};
        bd.ByteWidth = 16;
        bd.Usage = D3D11_USAGE_DYNAMIC;
        bd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
        bd.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
        dev->CreateBuffer(&bd, NULL, &g_phFiltCb);
    }
    if (vs) vs->Release();
    if (ps) ps->Release();
    if (err) err->Release();
    const int ok = g_phFiltVs != NULL && g_phFiltPs != NULL && g_phFiltCb != NULL;
    log_core(ok ? "mgsvcs_core: photo: filters compiled" : "mgsvcs_core: photo: filters not available");
    return ok;
}

static DXGI_FORMAT ph_typed(DXGI_FORMAT f)
{
    switch (f)
    {
    case DXGI_FORMAT_B8G8R8A8_TYPELESS: return DXGI_FORMAT_B8G8R8A8_UNORM;
    case DXGI_FORMAT_R8G8B8A8_TYPELESS: return DXGI_FORMAT_R8G8B8A8_UNORM;
    case DXGI_FORMAT_R10G10B10A2_TYPELESS: return DXGI_FORMAT_R10G10B10A2_UNORM;
    case DXGI_FORMAT_R16G16B16A16_TYPELESS: return DXGI_FORMAT_R16G16B16A16_FLOAT;
    default: return f;
    }
}

// a same-size, same-format copy of the bound render target (recreated when the swapchain changes)
static int ph_copy_target(ID3D11Device* dev, ID3D11DeviceContext* ctx)
{
    ID3D11RenderTargetView* rtv = NULL;
    ID3D11Resource* res = NULL;
    ID3D11Texture2D* tex = NULL;
    int ok = 0;
    ctx->OMGetRenderTargets(1, &rtv, NULL);
    if (rtv == NULL)
    {
        return 0;
    }
    rtv->GetResource(&res);
    rtv->Release();
    if (res == NULL || FAILED(res->QueryInterface(__uuidof(ID3D11Texture2D), (void**)&tex)))
    {
        if (res) res->Release();
        return 0;
    }
    res->Release();
    D3D11_TEXTURE2D_DESC d;
    tex->GetDesc(&d);
    if (d.SampleDesc.Count == 1 && d.ArraySize == 1)
    {
        if (g_phCopyTex == NULL || g_phCopyDesc.Width != d.Width || g_phCopyDesc.Height != d.Height ||
            g_phCopyDesc.Format != d.Format)
        {
            if (g_phCopySrv) { g_phCopySrv->Release(); g_phCopySrv = NULL; }
            if (g_phCopyTex) { g_phCopyTex->Release(); g_phCopyTex = NULL; }
            D3D11_TEXTURE2D_DESC c = d;
            c.MipLevels = 1;
            c.Usage = D3D11_USAGE_DEFAULT;
            c.BindFlags = D3D11_BIND_SHADER_RESOURCE;
            c.CPUAccessFlags = 0;
            c.MiscFlags = 0;
            if (SUCCEEDED(dev->CreateTexture2D(&c, NULL, &g_phCopyTex)))
            {
                D3D11_SHADER_RESOURCE_VIEW_DESC sd = {};
                sd.Format = ph_typed(d.Format);
                sd.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
                sd.Texture2D.MipLevels = 1;
                if (FAILED(dev->CreateShaderResourceView(g_phCopyTex, &sd, &g_phCopySrv)))
                {
                    g_phCopyTex->Release();
                    g_phCopyTex = NULL;
                }
            }
            g_phCopyDesc = d;
        }
        if (g_phCopyTex != NULL && g_phCopySrv != NULL && d.MipLevels == 1)
        {
            ctx->CopyResource(g_phCopyTex, tex);
            ok = 1;
        }
    }
    tex->Release();
    return ok;
}

static void ph_filter_draw_cb(const ImDrawList*, const ImDrawCmd*)
{
    ImGui_ImplDX11_RenderState* rs = (ImGui_ImplDX11_RenderState*)ImGui::GetPlatformIO().Renderer_RenderState;
    if (rs == NULL || rs->DeviceContext == NULL)
    {
        return;
    }
    ID3D11DeviceContext* ctx = rs->DeviceContext;
    if (g_phFiltVs == NULL && !g_phFiltFailed && !ph_filter_compile(rs->Device))
    {
        g_phFiltFailed = 1;
    }
    if (g_phFiltFailed || !ph_copy_target(rs->Device, ctx))
    {
        return;
    }
    ImGuiIO& io = ImGui::GetIO();
    D3D11_MAPPED_SUBRESOURCE m;
    if (SUCCEEDED(ctx->Map(g_phFiltCb, 0, D3D11_MAP_WRITE_DISCARD, 0, &m)))
    {
        struct { unsigned mode; float strength; float w, h; } p = {
            g_phFilter == kPhFilterBw ? 1u : 2u, 1.0f, io.DisplaySize.x, io.DisplaySize.y };
        memcpy(m.pData, &p, sizeof(p));
        ctx->Unmap(g_phFiltCb, 0);
    }
    ID3D11Buffer* oldCb = NULL;
    ctx->PSGetConstantBuffers(0, 1, &oldCb);  // ImGui does not save PS constant buffers
    const D3D11_RECT full = { 0, 0, (LONG)io.DisplaySize.x, (LONG)io.DisplaySize.y };
    ctx->RSSetScissorRects(1, &full);
    ctx->IASetInputLayout(NULL);
    ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    ctx->VSSetShader(g_phFiltVs, NULL, 0);
    ctx->PSSetShader(g_phFiltPs, NULL, 0);
    ctx->PSSetConstantBuffers(0, 1, &g_phFiltCb);
    ctx->PSSetShaderResources(0, 1, &g_phCopySrv);
    ctx->Draw(3, 0);
    ID3D11ShaderResourceView* nullSrv = NULL;
    ctx->PSSetShaderResources(0, 1, &nullSrv);
    ctx->PSSetConstantBuffers(0, 1, &oldCb);
    if (oldCb != NULL)
    {
        oldCb->Release();
    }
}

static void ph_filter_queue(void)
{
    if (g_phFilter != kPhFilterBw && g_phFilter != kPhFilterCodec)
    {
        return;   // VANILLA = Fox's image; 80s MOVIE / E3 2013 run at Fox's grade (photo_filter_set)
    }
    ImDrawList* dl = ImGui::GetBackgroundDrawList();
    dl->AddCallback(ph_filter_draw_cb, NULL);
    dl->AddCallback(ImDrawCallback_ResetRenderState, NULL);
}

// ---- frame: the crop for the chosen aspect (black bars outside it) and the composition grid inside it ----

static void ph_crop_rect(ImVec2 size, ImVec2* lo, ImVec2* hi)
{
    const float a = g_phAspect > 0 && g_phAspect < (int)(sizeof(kPhAspects) / sizeof(kPhAspects[0])) ?
        kPhAspects[g_phAspect] : 0.0f;
    *lo = ImVec2(0, 0);
    *hi = size;
    if (a <= 0.0f || size.x <= 0.0f || size.y <= 0.0f)
    {
        return;
    }
    if (a > size.x / size.y)
    {
        const float h = size.x / a;   // wider than the screen: bars above and below
        lo->y = floorf((size.y - h) * 0.5f);
        hi->y = lo->y + h;
    }
    else
    {
        const float w = size.y * a;   // narrower: bars left and right
        lo->x = floorf((size.x - w) * 0.5f);
        hi->x = lo->x + w;
    }
}

static void ph_letterbox_queue(void)
{
    ImVec2 lo, hi;
    const ImVec2 size = ImGui::GetIO().DisplaySize;
    ph_crop_rect(size, &lo, &hi);
    ImDrawList* dl = ImGui::GetBackgroundDrawList();
    const ImU32 black = IM_COL32(0, 0, 0, 255);
    if (lo.y > 0.0f) dl->AddRectFilled(ImVec2(0, 0), ImVec2(size.x, lo.y), black);
    if (hi.y < size.y) dl->AddRectFilled(ImVec2(0, hi.y), size, black);
    if (lo.x > 0.0f) dl->AddRectFilled(ImVec2(0, lo.y), ImVec2(lo.x, hi.y), black);
    if (hi.x < size.x) dl->AddRectFilled(ImVec2(hi.x, lo.y), ImVec2(size.x, hi.y), black);
}

static void ph_grid_line(ImDrawList* dl, ImVec2 a, ImVec2 b)
{
    dl->AddLine(ImVec2(a.x + 1, a.y + 1), ImVec2(b.x + 1, b.y + 1), IM_COL32(0, 0, 0, 90), 1.0f);   // shadow
    dl->AddLine(a, b, IM_COL32(255, 255, 255, 120), 1.0f);
}

static void ph_grid_queue(void)
{
    if (g_phGrid == 0)
    {
        return;
    }
    ImVec2 lo, hi;
    ph_crop_rect(ImGui::GetIO().DisplaySize, &lo, &hi);
    ImDrawList* dl = ImGui::GetBackgroundDrawList();
    const float w = hi.x - lo.x, h = hi.y - lo.y;
    if (g_phGrid == 1 || g_phGrid == 2)
    {
        const float f = g_phGrid == 1 ? 1.0f / 3.0f : 0.381966f;   // thirds, or the golden ratio's 1 - 1/phi
        const float xs[2] = { lo.x + w * f, hi.x - w * f };
        const float ys[2] = { lo.y + h * f, hi.y - h * f };
        for (int i = 0; i < 2; i++)
        {
            ph_grid_line(dl, ImVec2(xs[i], lo.y), ImVec2(xs[i], hi.y));
            ph_grid_line(dl, ImVec2(lo.x, ys[i]), ImVec2(hi.x, ys[i]));
        }
    }
    else
    {
        const ImVec2 c((lo.x + hi.x) * 0.5f, (lo.y + hi.y) * 0.5f);
        const float arm = (h < w ? h : w) * 0.04f;
        ph_grid_line(dl, ImVec2(c.x - arm, c.y), ImVec2(c.x + arm, c.y));
        ph_grid_line(dl, ImVec2(c.x, c.y - arm), ImVec2(c.x, c.y + arm));
    }
}

// a combo in the panel's style: the label above, the choice below (reads like the game's option rows)
static int ph_choice(const char* label, const char* id, int* v, const char* const* names, int count)
{
    int changed = 0;
    ImGui::TextUnformatted(label);
    ImGui::SetNextItemWidth(-1.0f);
    if (ImGui::BeginCombo(id, names[*v]))
    {
        for (int i = 0; i < count; i++)
        {
            if (ImGui::Selectable(names[i], *v == i))
            {
                *v = i;
                changed = 1;
            }
        }
        ImGui::EndCombo();
    }
    return changed;
}

// ---- aperture icon (human 2026-10-21): an iris that opens and closes with the f-number ----
// Outer ring = the lens barrel; N straight blades whose inner edges form the opening polygon (radius from the f-number on a
// log scale, f/0.5 wide open .. f/32 nearly shut), each blade edge drawn on to the barrel; the blades turn a little as
// they close, as a real diaphragm does. The opening eases toward the slider value, so moving it animates the iris.
static float g_phIrisT = -1.0f;   // shown closure 0 (open) .. 1 (shut); -1 = not drawn yet

static void ph_aperture_icon(float fnum, int blades, float size)
{
    float target = (logf(fnum > 0.5f ? fnum : 0.5f) - logf(0.5f)) / (logf(32.0f) - logf(0.5f));
    target = target < 0.0f ? 0.0f : target > 1.0f ? 1.0f : target;
    const float dt = ImGui::GetIO().DeltaTime;
    g_phIrisT = g_phIrisT < 0.0f ? target : g_phIrisT + (target - g_phIrisT) * (1.0f - expf(-dt * 10.0f));
    const int n = blades > 0 ? blades : 7;
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImVec2 p = ImGui::GetCursorScreenPos();
    const float R = size * 0.5f;
    const ImVec2 c(p.x + R, p.y + R);
    const float r = R * (0.86f - 0.74f * g_phIrisT);   // opening radius
    const float turn = 0.9f * g_phIrisT;               // blades turn as they close
    dl->AddCircleFilled(c, R, IM_COL32(40, 40, 40, 235), 48);
    ImVec2 v[16];
    for (int i = 0; i < n; i++)
    {
        const float a = turn + 6.2831853f * (float)i / (float)n;
        v[i] = ImVec2(c.x + r * cosf(a), c.y + r * sinf(a));
    }
    dl->AddConvexPolyFilled(v, n, IM_COL32(235, 235, 235, 70));   // light through the opening
    for (int i = 0; i < n; i++)
    {
        // the blade edge: from this corner along the opening side, out to the barrel (ray / circle intersection)
        const ImVec2 a = v[i], b = v[(i + 1) % n];
        float dx = a.x - b.x, dy = a.y - b.y;
        const float len = sqrtf(dx * dx + dy * dy) + 1e-6f;
        dx /= len;
        dy /= len;
        const float px = a.x - c.x, py = a.y - c.y;
        const float pd = px * dx + py * dy;
        const float disc = pd * pd - (px * px + py * py - R * R);
        const float t = -pd + sqrtf(disc > 0.0f ? disc : 0.0f);
        dl->AddLine(a, ImVec2(a.x + dx * t, a.y + dy * t), IM_COL32(255, 255, 255, 170), 1.2f);
    }
    dl->AddCircle(c, R, IM_COL32(255, 255, 255, 200), 48, 1.5f);
    ImGui::Dummy(ImVec2(size, size));
}

// ---- accordion (human 2026-10-21: "so photo mode does not become this tall card"): one section open at a time ----
// A game-style header row: title, +/- on the right, the pause menu's thin rule under it; hover / open = a light wash of
// the cursor colour. Clicking an open header closes it. Fixed width, so the bottom-right panel only changes height.
enum { kPhSecCamera, kPhSecSettings, kPhSecImage, kPhSecSnake, kPhSecTime };
static int g_phOpenSection = kPhSecCamera;

static bool ph_section(const char* title, int id)
{
    const float s = ImGui::GetFontSize() / 17.0f;
    const float w = 420.0f * s;
    const float h = ImGui::GetFontSize() + 10.0f * s;
    ImGui::PushID(id);
    ImGui::Dummy(ImVec2(w, 2.0f * s));
    const ImVec2 p = ImGui::GetCursorScreenPos();
    const bool clicked = ImGui::InvisibleButton("##phsec", ImVec2(w, h));
    const bool hovered = ImGui::IsItemHovered();
    if (clicked)
    {
        g_phOpenSection = g_phOpenSection == id ? -1 : id;
    }
    const bool open = g_phOpenSection == id;
    ImDrawList* dl = ImGui::GetWindowDrawList();
    if (open || hovered)
    {
        dl->AddRectFilled(p, ImVec2(p.x + w, p.y + h), open ? IM_COL32(255, 255, 255, 38) : IM_COL32(255, 255, 255, 20));
    }
    const float ty = p.y + (h - ImGui::GetFontSize()) * 0.5f;
    dl->AddText(ImVec2(p.x + 8.0f * s, ty), IM_COL32(255, 255, 255, open ? 240 : 205), title);
    const char* mark = open ? "-" : "+";
    dl->AddText(ImVec2(p.x + w - 10.0f * s - ImGui::CalcTextSize(mark).x, ty), IM_COL32(255, 255, 255, 205), mark);
    dl->AddLine(ImVec2(p.x, p.y + h), ImVec2(p.x + w, p.y + h), IM_COL32(255, 255, 255, open ? 200 : 90), 1.0f);
    ImGui::PopID();
    if (open)
    {
        ImGui::Dummy(ImVec2(w, 3.0f * s));
    }
    return open;
}

// CAMERA SETTINGS (human 2026-10-21: one place for the lens): focal length (= the zoom), exposure, depth of field.
// The DOF uses the same focal length as the view: one lens, like a real camera.
static void ph_camera_settings(void)
{
    bool held = false;   // a lens control held this frame: the sharp zone shows over the picture (DOF on)
    if (!ph_section("CAMERA SETTINGS", kPhSecSettings))
    {
        return;   // closed (ph_controls cleared g_phFocusHeld)
    }
    {
        // focal length, 35 mm equivalent, measured from Fox's projection; photo_draw steers Fox's zoom value to it
        unsigned char* fovs = ph_struct(kPhFovWrite, kPhFov + 4);
        const float viewMm = ph_view_focal_mm();
        if (g_phFocalTarget <= 0.0f && viewMm > 0.0f)
        {
            g_phFocalTarget = viewMm;   // start at the view the game had
        }
        ImGui::BeginDisabled(fovs == NULL || !g_ph.fovValid || g_phFocalTarget <= 0.0f);
        float target = g_phFocalTarget > 0.0f ? g_phFocalTarget : 35.0f;
        if (ImGui::SliderFloat("Focal length##ph", &target, 10.0f, 300.0f, "%.0f mm", ImGuiSliderFlags_Logarithmic))
        {
            g_phFocalTarget = target;
            g_phFovOverride = 1;
        }
        held |= ImGui::IsItemActive();
        ImGui::EndDisabled();
    }
    ImGui::SliderFloat("Exposure##ph", &g_phExposureEv, -3.0f, 3.0f, "%+.1f EV");
    if (ImGui::IsItemHovered() && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left))
    {
        g_phExposureEv = 0.0f;   // double-click: back to the game's exposure
    }
    {
        unsigned char* dof = ph_struct(kPhDofStruct, kPhDofAperture + 4);
        ImGui::BeginDisabled(dof == NULL || !(g_phInstalled & (1 << kPhDofWrite)));
        bool on = g_phDofOverride != 0;
        if (ImGui::Checkbox("Depth of field##ph", &on))
        {
            if (on && dof != NULL)
            {
                g_ph.dofFocus = *(float*)(dof + kPhDofFocus);
                g_ph.dofFocal = *(float*)(dof + kPhDofFocal);
                g_ph.dofAperture = *(float*)(dof + kPhDofAperture);
            }
            g_phDofOverride = on ? 1 : 0;
        }
        if (g_phDofOverride && dof != NULL)
        {
            ImGui::DragFloat("Focus distance##ph", &g_ph.dofFocus, 0.02f, 0.1f, 1000.0f, "%.2f m",
                ImGuiSliderFlags_Logarithmic);
            held |= ImGui::IsItemActive();
            // the iris icon beside the aperture slider and the sharp range, animating with the f-number
            const float iconSize = ImGui::GetFrameHeight() * 2.0f;
            ph_aperture_icon(g_ph.dofAperture, g_phLensBlur ? g_phBlades : 0, iconSize);
            ImGui::SameLine();
            ImGui::BeginGroup();
            ImGui::SetNextItemWidth(ImGui::CalcItemWidth() - iconSize - ImGui::GetStyle().ItemSpacing.x);
            ImGui::SliderFloat("Aperture##ph", &g_ph.dofAperture, 0.5f, 32.0f, "f/%.1f", ImGuiSliderFlags_Logarithmic);
            held |= ImGui::IsItemActive();
            float nearM, farM;
            ph_focus_limits(g_ph.dofFocus, g_ph.dofFocal, g_ph.dofAperture, &nearM, &farM);
            if (farM >= 1e5f)
            {
                ImGui::TextDisabled("Sharp from %.2f m to infinity", nearM);
            }
            else
            {
                ImGui::TextDisabled("Sharp from %.2f m to %.2f m", nearM, farM);
            }
            ImGui::EndGroup();
            ImGui::TextDisabled("Left-click the picture to focus there");
            if (g_phPickNote[0] != 0)
            {
                ImGui::TextDisabled("%s", g_phPickNote);
            }
            // (written to Fox's DOF struct every frame by photo_draw)
            static const char* const kBlur[] = { "GAME'S", "PHOTO" };
            ph_choice("Lens blur", "##phlensblur", &g_phLensBlur, kBlur, 2);
            if (g_phLensBlur)
            {
                static const char* const kLens[] = { "SPHERICAL", "ANAMORPHIC" };
                ph_choice("Lens type", "##phlenstype", &g_phLensType, kLens, 2);
                if (g_phLensType == 1)
                {
                    ImGui::SliderFloat("Squeeze##ph", &g_phSqueeze, 1.2f, 2.0f, "%.2fx");
                    ImGui::SliderFloat("Cat's eye##ph", &g_phCatsEye, 0.0f, 1.0f, "%.2f");
                }
                ImGui::SliderFloat("Bokeh brightness##ph", &g_phBokeh, 0.0f, 0.95f, "%.2f");
                ImGui::SliderFloat("Real highlights##ph", &g_phFoxHdr, 0.0f, 1.0f, "%.2f");
                if (ph_choice("Aperture shape", "##phblades", &g_phBladesIdx, kPhBladeNames,
                        (int)(sizeof(kPhBladeNames) / sizeof(kPhBladeNames[0]))))
                {
                    g_phBlades = kPhBladeCounts[g_phBladesIdx];
                }
                if (g_phBlades > 0)
                {
                    ImGui::SliderFloat("Blade rotation##ph", &g_phBladeRot, 0.0f, 72.0f, "%.0f deg");
                }
                ImGui::SliderFloat("Max blur##ph", &g_phMaxBlur, 8.0f, 100.0f, "%.0f");
                static const char* const kQual[] = { "STANDARD", "HIGH (slower)" };
                ph_choice("Quality", "##phdofq", &g_phDofQuality, kQual, 2);
            }
        }
        ImGui::EndDisabled();
    }
    g_phFocusHeld = held && g_phDofOverride ? 1 : 0;   // the sharp zone only while a lens control is held
}

static void ph_controls(void)
{
    g_phFocusHeld = 0;   // set again below while a lens slider is held
    static const char* kWeatherNames = "Clear\0Cloudy\0Rain\0Sandstorm\0Fog\0\0";  // IGCS labels, ids 0..4

    if (ph_section("CAMERA", kPhSecCamera))
    {
        unsigned char* cam = ph_struct(kPhCamera, kPhCamPos + 12);
        ImGui::BeginDisabled(cam == NULL);
        bool fc = g_phFreecam != 0;
        if (ImGui::Checkbox("Free camera##ph", &fc) && cam != NULL)
        {
            if (fc)
            {
                ph_cam_from_game(&g_phCam, cam);
            }
            g_phFreecam = fc ? 1 : 0;
        }
        ImGui::SliderFloat("Move speed (m/s)##ph", &g_phCam.speed, 0.2f, 50.0f, "%.1f", ImGuiSliderFlags_Logarithmic);
        float rollDeg = g_phCam.roll * 57.29578f;
        if (ImGui::SliderFloat("Roll##ph", &rollDeg, -90.0f, 90.0f, "%.0f deg"))
        {
            g_phCam.roll = rollDeg / 57.29578f;
        }
        if (ImGui::Button("Back to the game's camera##ph") && cam != NULL)
        {
            g_phFreecam = 0;  // let Fox write its camera for a frame, then pick it up
            g_ph.recapture = 2;
        }
        ImGui::EndDisabled();
    }
    ph_camera_settings();

    if (ph_section("IMAGE", kPhSecImage))
    {
        bool hideHud = g_phHideHud != 0;
        if (ImGui::Checkbox("Hide game HUD##ph", &hideHud))
        {
            g_phHideHud = hideHud ? 1 : 0;
        }
        if (g_phHideHud && !photo_lua_alive())
        {
            ImGui::SameLine();
            ImGui::TextDisabled("(after a checkpoint load)");
        }
        if (ph_choice("Filter", "##phfilter", &g_phFilter, kPhFilterNames, kPhFilterCount))
        {
            // the other filters work on Fox's own image
            photo_filter_set(g_phFilter == kPhFilter80s ? 1 : (g_phFilter == kPhFilterE3 ? 2 : (g_phFilter == kPhFilterDelta ? 3 : 0)));
        }
        if (g_phFilter == kPhFilter80s || g_phFilter == kPhFilterE3 || g_phFilter == kPhFilterDelta)
        {
            int iv = photo_intensity_get();
            iv = iv < 0 ? 3 : iv;   // CUSTOM: shown, not selectable
            ImGui::Indent(12.0f);
            if (ph_choice("Intensity", "##phintensity", &iv, kPhIntensityNames, 3))
            {
                photo_intensity_set(iv);
            }
            ImGui::Unindent(12.0f);
        }
        ph_choice("Aspect", "##phaspect", &g_phAspect, kPhAspectNames, (int)(sizeof(kPhAspectNames) / sizeof(kPhAspectNames[0])));
        ph_choice("Grid", "##phgrid", &g_phGrid, kPhGridNames, (int)(sizeof(kPhGridNames) / sizeof(kPhGridNames[0])));
    }

    if (ph_section("SNAKE", kPhSecSnake))
    {
        const int alive = photo_lua_alive();
        ImGui::BeginDisabled(!alive);
        if (ImGui::Button("CLEAN (A SHOWER)##ph"))
        {
            InterlockedExchange(&g_phCleanReq, 1);
        }
        ImGui::SameLine();
        ImGui::TextDisabled("blood and mud off, for good");
        static const char* const kFlies[] = { "GAME'S", "ON", "OFF" };
        int fl = g_phFlies;
        if (ph_choice("Flies", "##phflies", &fl, kFlies, 3))
        {
            g_phFlies = fl;
        }
        ImGui::EndDisabled();
        if (!alive)
        {
            ImGui::TextDisabled("(after a checkpoint load)");
        }
        else
        {
            ImGui::TextDisabled("Flies go back to the game's when photo mode closes");
        }
    }

    if (!ph_section("TIME AND WEATHER", kPhSecTime))
    {
        return;
    }
    {
        // the game's own pause (TppPause, through our Lua module): world and enemies stop, the free camera keeps moving
        const int alive = photo_lua_alive();
        ImGui::BeginDisabled(!alive && !g_phPauseWant);
        bool p = g_phPauseWant != 0;
        if (ImGui::Checkbox("Pause the game##phl", &p))
        {
            g_phPauseWant = p ? 1 : 0;
        }
        ImGui::EndDisabled();
        ImGui::SameLine();
        if (!alive && !g_phPauseWant)
        {
            ImGui::TextDisabled("(load a checkpoint once to enable)");
        }
        else if (g_phPauseWant && photo_lua_paused())
        {
            ImGui::TextDisabled("PAUSED");
        }
        else if (g_phPauseWant)
        {
            ImGui::TextDisabled("pausing...");
        }
    }
    {
        unsigned char* clk = (unsigned char*)(size_t)g_phClock;
        if (!((g_phInstalled >> kPhTod) & 1) || clk == NULL || !ll_readable(clk, kPhClockSeconds + 4))
        {
            clk = NULL;
        }
        float sec = clk != NULL ? *(float*)(clk + kPhClockSeconds) : 0.0f;
        if (!(sec >= 0.0f && sec < 86400.0f))
        {
            clk = NULL;  // not the clock we expect: never write
            sec = 0.0f;
        }
        ImGui::BeginDisabled(clk == NULL);
        int minutes = (int)(sec / 60.0f);
        char label[32];
        sprintf_s(label, sizeof(label), "%02d:%02d", minutes / 60, minutes % 60);
        if (ImGui::SliderInt("Time of day##ph", &minutes, 0, 24 * 60 - 1, label) && clk != NULL)
        {
            *(float*)(clk + kPhClockSeconds) = (float)(minutes * 60);
            g_ph.heldSeconds = (float)(minutes * 60);
        }
        bool hold = g_ph.holdTime != 0;
        if (ImGui::Checkbox("Hold this time##ph", &hold))
        {
            g_ph.holdTime = hold ? 1 : 0;
            g_ph.heldSeconds = (float)(minutes * 60);
        }
        if (g_ph.holdTime && clk != NULL)
        {
            *(float*)(clk + kPhClockSeconds) = g_ph.heldSeconds;
        }
        ImGui::EndDisabled();
    }
    {
        unsigned char* w = ph_struct(kPhWeatherSite, kPhWeatherBlend + 4);
        ImGui::BeginDisabled(w == NULL);
        int* ids = w != NULL ? (int*)(w + kPhWeather) : NULL;
        int cur = ids != NULL && ids[0] >= 0 && ids[0] < 5 ? ids[0] : 0;
        if (ImGui::Combo("Weather##ph", &cur, kWeatherNames) && ids != NULL)
        {
            // an instant switch: current, requested, then next last, all the same id, so no fade starts and the
            // blend (whatever its value) mixes the new weather with itself; the blend is left alone
            ids[0] = cur;
            ids[2] = cur;
            ids[1] = cur;
        }
        ImGui::EndDisabled();
    }
    {
        // our clouds' amount (ADR-0070 am. 17): the weather decides the kind of cloud (fair-weather cumulus, storm, rain deck)
        // and the game's rain, wet ground and fog; this decides how much of the sky they cover, at once. The light follows by
        // itself: NBGO Lighting takes the weather's light from our clouds (their shadow map shades the sun on the ground and in
        // the fog, no flat overcast), and by day the picture keeps the clear weather's exposure, so the land darkens under them
        const int follow = g_cloudsCoverTest < 0.0f;
        float pct = (follow ? g_cloudCoverShown : g_cloudsCoverTest) * 100.0f;
        if (ImGui::SliderFloat("Clouds##ph", &pct, 0.0f, 100.0f, follow ? "WEATHER (%.0f %%)" : "%.0f %%"))
        {
            g_cloudsCoverTest = (pct < 0.0f ? 0.0f : (pct > 100.0f ? 100.0f : pct)) * 0.01f;
            g_phCloudsSet = 1;
        }
        bool f = follow != 0;
        if (ImGui::Checkbox("Clouds follow the weather##ph", &f))
        {
            // unticked: starts from the cover shown now (no jump)
            g_cloudsCoverTest = f ? -1.0f : g_cloudCoverShown;
            g_phCloudsSet = 1;
        }
    }

}

// ---- the panel in the game's pause-menu style (FINDINGS "UI files": values read from the game's own data) ----
// common_art.fox2 common_col_palette: cmn-sys-txt-base 1,1,1; cmn-sys-frame-base 0,0,0; cmn-sys-cursor-frame-base
// 1,1,1; cmn-sys-txt-dropshadow 0,0,0. sys_pause models: UI_sys_pus_mnu_bg = black 0.64 + grey 0.15 at 0.64 over the
// screen; UI_sys_pus_slct_body = cursor bar white 0.65, text white 0.90; UI_sys_pus_ttle = the title drawn three
// times in red / green / blue a hair apart under the white text (the game's chromatic title).
static const ImVec4 kSysTxt = ImVec4(1.0f, 1.0f, 1.0f, 0.90f);
static const ImVec4 kSysTxtDim = ImVec4(1.0f, 1.0f, 1.0f, 0.45f);
static const ImVec4 kSysFrame = ImVec4(0.0f, 0.0f, 0.0f, 0.64f);
static const ImVec4 kSysFrameGrey = ImVec4(0.15f, 0.15f, 0.15f, 0.64f);
static const ImVec4 kSysCursor = ImVec4(1.0f, 1.0f, 1.0f, 0.65f);
static const int kSysStyleColors = 22;
static const int kSysStyleVars = 8;

static void ph_push_style(float s)
{
    const ImVec4 clear(0, 0, 0, 0);
    const ImVec4 white(1, 1, 1, 1);
    const ImVec4 cursorSoft(1.0f, 1.0f, 1.0f, 0.18f);   // hovered row: a light wash of the cursor colour
    ImGui::PushStyleColor(ImGuiCol_Text, kSysTxt);
    ImGui::PushStyleColor(ImGuiCol_TextDisabled, kSysTxtDim);
    ImGui::PushStyleColor(ImGuiCol_WindowBg, kSysFrame);
    ImGui::PushStyleColor(ImGuiCol_Border, ImVec4(1.0f, 1.0f, 1.0f, 0.25f));
    ImGui::PushStyleColor(ImGuiCol_FrameBg, kSysFrameGrey);
    ImGui::PushStyleColor(ImGuiCol_FrameBgHovered, cursorSoft);
    ImGui::PushStyleColor(ImGuiCol_FrameBgActive, ImVec4(1.0f, 1.0f, 1.0f, 0.28f));
    ImGui::PushStyleColor(ImGuiCol_SliderGrab, kSysCursor);
    ImGui::PushStyleColor(ImGuiCol_SliderGrabActive, white);
    ImGui::PushStyleColor(ImGuiCol_CheckMark, white);
    ImGui::PushStyleColor(ImGuiCol_Button, kSysFrameGrey);
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, cursorSoft);
    ImGui::PushStyleColor(ImGuiCol_ButtonActive, kSysCursor);
    ImGui::PushStyleColor(ImGuiCol_Header, cursorSoft);
    ImGui::PushStyleColor(ImGuiCol_HeaderHovered, cursorSoft);
    ImGui::PushStyleColor(ImGuiCol_HeaderActive, kSysCursor);
    ImGui::PushStyleColor(ImGuiCol_Separator, ImVec4(1.0f, 1.0f, 1.0f, 0.55f));
    ImGui::PushStyleColor(ImGuiCol_PopupBg, ImVec4(0.0f, 0.0f, 0.0f, 0.92f));
    ImGui::PushStyleColor(ImGuiCol_TitleBg, clear);
    ImGui::PushStyleColor(ImGuiCol_TitleBgActive, clear);
    ImGui::PushStyleColor(ImGuiCol_NavCursor, white);
    ImGui::PushStyleColor(ImGuiCol_ScrollbarBg, clear);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 0.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 0.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_GrabRounding, 0.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, 0.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(22.0f * s, 18.0f * s));
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(10.0f * s, 7.0f * s));
    ImGui::PushStyleVar(ImGuiStyleVar_SeparatorTextBorderSize, 1.0f);
}

static void ph_pop_style(void)
{
    ImGui::PopStyleVar(kSysStyleVars);
    ImGui::PopStyleColor(kSysStyleColors);
}

// The game's chromatic title: red / green / blue copies a hair apart, white on top, then a thin header line.
static void ph_title(const char* text, float s)
{
    ImDrawList* dl = ImGui::GetWindowDrawList();
    ImFont* font = ImGui::GetFont();
    const float size = ImGui::GetFontSize() * 1.35f;
    const ImVec2 p = ImGui::GetCursorScreenPos();
    const float o = 1.2f * s;   // sys_pause ttle offsets (+-0.002 / 0.001 canvas units), widened to read at 1080p
    dl->AddText(font, size, ImVec2(p.x + o, p.y - o * 0.5f), IM_COL32(255, 0, 0, 150), text);
    dl->AddText(font, size, ImVec2(p.x - o * 0.5f, p.y + o), IM_COL32(0, 255, 0, 150), text);
    dl->AddText(font, size, ImVec2(p.x - o, p.y), IM_COL32(0, 0, 255, 150), text);
    dl->AddText(font, size, p, IM_COL32(255, 255, 255, 240), text);
    const ImVec2 ts = font->CalcTextSizeA(size, FLT_MAX, 0.0f, text);
    ImGui::Dummy(ImVec2(ts.x, ts.y + 4.0f * s));
    const ImVec2 a = ImGui::GetCursorScreenPos();
    const float w = ImGui::GetContentRegionAvail().x;
    dl->AddLine(a, ImVec2(a.x + w, a.y), IM_COL32(255, 255, 255, 200), 1.0f);
    ImGui::Dummy(ImVec2(w, 6.0f * s));
}

// Render thread, inside the ImGui frame (menu lock held). Handles enter / leave, the camera and the panel.
static void photo_draw(void)
{
    if (g_photoWanted && !g_photoActive)
    {
        ph_enter();
    }
    else if (!g_photoWanted && g_photoActive)
    {
        ph_leave();
        return;
    }
    if (!g_photoActive)
    {
        return;
    }
    unsigned char* cam = ph_struct(kPhCamera, kPhCamPos + 12);
    unsigned char* fovs = ph_struct(kPhFovWrite, kPhFov + 4);
    if (g_ph.recapture > 0 && cam != NULL && --g_ph.recapture == 0)
    {
        ph_cam_from_game(&g_phCam, cam);
        g_phFreecam = 1;
    }
    if (!g_ph.fovValid && fovs != NULL)
    {
        g_ph.fov = g_ph.fovOriginal = *(float*)(fovs + kPhFov);
        g_ph.fovValid = 1;
        g_phFovOverride = 1;
    }
    if (g_phFreecam && cam != NULL)
    {
        ph_cam_update(&g_phCam, cam, g_ph.fovValid ? &g_ph.fov : NULL);
    }
    if (g_phFovOverride && fovs != NULL && g_ph.fovValid)
    {
        *(float*)(fovs + kPhFov) = g_ph.fov;
    }
    ph_lens_sample();
    if (GetTickCount() - g_phStatusTick >= 5000u && !g_phStatusQuiet)
    {
        char line[720] = "mgsvcs_core: photo ";
        const size_t pre = strlen(line);
        ph_lens_status(line + pre, sizeof(line) - pre);
        log_core(line);
    }
    if (ImGui::IsKeyPressed(ImGuiKey_H, false) && !ImGui::GetIO().WantTextInput)
    {
        g_phPanelHidden = !g_phPanelHidden;
    }
    // background draw list, in this order: filter (part of the photo), focus zone (only while a lens slider is held),
    // letterbox bars (part of the photo), grid (a guide: hidden with the panel)
    // the lens, every frame (also with the panel hidden, so a click to focus still applies)
    {
        unsigned char* dof = ph_struct(kPhDofStruct, kPhDofAperture + 4);
        const float mm = ph_view_focal_mm();
        if (mm > 0.0f && !g_phLensLogged)
        {
            // calibration line: how Fox's zoom value relates to the real view (35 mm equivalent)
            char line[200];
            _snprintf_s(line, sizeof(line), _TRUNCATE,
                "mgsvcs_core: photo: view = %.1f mm lens (vertical fov %.1f deg), Fox zoom value %.4f, Fox DOF focal %.2f",
                (double)mm, (double)(2.0f * atanf(12.0f / mm) * 57.29578f), (double)g_ph.fov,
                dof != NULL ? (double)*(float*)(dof + kPhDofFocal) : -1.0);
            log_core(line);
            g_phLensLogged = 1;
        }
        // Focal length -> Fox's zoom value. Fox's value IS a focal length in mm on a smaller sensor: the view's 35 mm
        // equivalent is a fixed multiple of it (log 2026-10-21: 21.0 -> 37.3 mm, 23.1 -> 41.1 mm, x1.777; Fox's DOF
        // focal = the same value). The factor is measured once per session, before we change anything.
        if (g_phFovK <= 0.0f && mm > 0.0f && g_ph.fovValid && g_ph.fov > 0.01f && !g_phFovChanged)
        {
            g_phFovK = mm / g_ph.fov;
            char line[160];
            _snprintf_s(line, sizeof(line), _TRUNCATE,
                "mgsvcs_core: photo: lens factor %.3f (view %.1f mm / Fox zoom %.3f)", (double)g_phFovK, (double)mm,
                (double)g_ph.fov);
            log_core(line);
        }
        if (g_phFocalTarget > 0.0f && g_phFovK > 0.0f && g_ph.fovValid)
        {
            const float want = g_phFocalTarget / g_phFovK;
            if (fabsf(want - g_ph.fov) > 1e-4f * want)
            {
                g_ph.fov = want;
                g_phFovOverride = 1;
                g_phFovChanged = 1;
            }
        }
        if (g_phDofOverride && dof != NULL)
        {
            if (g_phLinkLens && g_ph.fovValid && g_ph.fov > 0.01f)
            {
                g_ph.dofFocal = g_ph.fov;   // one lens: Fox's DOF focal is in Fox's own units = its zoom value
            }
            *(float*)(dof + kPhDofFocus) = g_ph.dofFocus;
            *(float*)(dof + kPhDofFocal) = g_ph.dofFocal;
            *(float*)(dof + kPhDofAperture) = g_ph.dofAperture;
        }
    }
    ph_filter_queue();
    ph_focus_queue();
    ph_letterbox_queue();
    ph_pick_queue();   // left click on the picture = focus there (works with the panel hidden too)
    if (g_phPanelHidden)
    {
        return;
    }
    ph_grid_queue();
    const float s = ImGui::GetFontSize() / 17.0f;
    ImGuiIO& io = ImGui::GetIO();
    // fixed in the bottom-right corner (human 2026-10-12): not movable, grows upwards with its content
    ImGui::SetNextWindowPos(ImVec2(io.DisplaySize.x - 40.0f * s, io.DisplaySize.y - 40.0f * s), ImGuiCond_Always,
        ImVec2(1.0f, 1.0f));
    ph_push_style(s);
    if (ImGui::Begin("PHOTO MODE##ph", NULL,
            ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoTitleBar |
            ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings))
    {
        ph_title("PHOTO MODE", s);
        ph_controls();
        ImGui::Separator();
        ImGui::TextDisabled("WASD move   Q/E down/up   Shift fast   Ctrl slow");
        ImGui::TextDisabled("Right mouse: look   Wheel: speed   Z/C: roll");
        ImGui::TextDisabled("H: hide panel (and grid) for the shot");
        if (ImGui::Button("EXIT PHOTO MODE##ph"))
        {
            g_photoWanted = 0;
        }
    }
    ImGui::End();
    ph_pop_style();
}

// Settings-menu section: how to open photo mode, and the hooks' state.
static void photo_menu_section(void)
{
    if (!g_photoEnable)
    {
        ImGui::TextDisabled("Off. Set [photo] enable = 1 in mgsvcs.ini and restart.");
        return;
    }
    int hooked = 0;
    for (int i = 0; i < kPhSiteCount; i++)
    {
        hooked += (g_phInstalled >> i) & 1;
    }
    if (ImGui::Button(g_photoActive ? "Leave photo mode##phm" : "Open photo mode##phm"))
    {
        photo_toggle();
    }
    ImGui::SameLine();
    ImGui::TextDisabled("or press the photo hotkey (Delete). Hooks: %d / %d", hooked, kPhSiteCount);
}

// mgsvcs_core.cpp scene_capture_armed(): keep the CPU copies of cPSScene uploads while photo mode is open
static int photo_scene_wanted(void)
{
    return g_photoActive;
}
