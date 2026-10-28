// Sun shadow presets (ADR-0041 step 1, LOG ONLY): what the game reads from gr_init_dx11.lua for the directional light's
// shadows. The function that reads DirectionalLightShadowResolution / CascadeShadowRangeScale / EnableCascadeShadowBlend
// (exe 1.0.15.4, RVA 0x1f07e0, found by its rip-relative references to those names) has the same 14-byte prologue as the
// lamp-budget preset reader (RVA 0x20bc00, ADR-0035 B1), so the same detour is used: bytes checked first, nothing patched on a
// mismatch, in memory only (never on disk). This step only logs the object it filled, to find the shipped values and where
// they live, before anything is changed (raising lamp counts after the fact broke the game: pools are sized from them).
// Offline play only (rule 3b): never use a modded game online / FOB.
#pragma once

// g_spLog ([sun_shadow] preset_log) is declared next to g_llLog in mgsvcs_core.cpp (the INI parser runs before this file)
static const unsigned kSpRva = 0x1f07e0;
typedef unsigned long long (*SpFn)(void* self, void* lua, void* a, void* b);
static SpFn g_spOrig = NULL;
static int g_spCalls = 0;

static void sp_dump(const char* tag, const void* p, int count)
{
    char line[1400];
    int n = sprintf_s(line, sizeof(line), "mgsvcs_core: sun presets %s %p:", tag, p);
    for (int i = 0; i < count && n < (int)sizeof(line) - 48; ++i)
    {
        unsigned u = ((const unsigned*)p)[i];
        float f;
        memcpy(&f, &u, 4);
        n += sprintf_s(line + n, sizeof(line) - n, " %x/%g", u, (double)f);
    }
    log_core(line);
}

static unsigned long long sp_detour(void* self, void* lua, void* a, void* b)
{
    unsigned long long r = g_spOrig(self, lua, a, b);
    // ADR-0041 step 2 = ADR-0056 N1 (2026-10-22): the sun shadow range set where the game reads it, as the lamp budget is (ADR-0035
    // B1: changed at read time, before the renderer sizes anything). Preset list at this+0x38 (sentinel), one node per quality,
    // dwords [4..8] = sun / spot / point resolution, CascadeShadowRangeScale (float), EnableCascadeShadowBlend (float); logged in
    // six sessions (analysis/fox_quality_settings.md). Range only: the resolution and the 2 x 2 cascade atlas our sun pass and
    // shafts read stay as they are.
    if (g_spRangeMul > 0.0f && ll_readable(self, 0x40))
    {
        const unsigned long long* head = (const unsigned long long*)((const char*)self + 0x38);
        unsigned long long node = ll_readable(head, 8) ? head[0] : 0;
        int changed = 0;
        float before = 0.0f;
        float after = 0.0f;
        for (int k = 0; k < 32 && node > 0x10000ull && node != (unsigned long long)(const void*)head && ll_readable((const void*)node, 0x30);
             ++k)
        {
            const unsigned* v = (const unsigned*)(node + 0x10);
            float* f = (float*)(node + 0x10);
            // a sun shadow preset: power-of-two resolutions 256..16384 and a range scale 0.25..8 (not a stray node)
            const int preset = v[0] >= 256u && v[0] <= 16384u && (v[0] & (v[0] - 1u)) == 0u && f[3] >= 0.25f && f[3] <= 8.0f;
            if (preset)
            {
                // idempotent: each node's own value remembered the first time, so a second parse never multiplies twice
                static unsigned long long s_node[32];
                static float s_orig[32];
                static int s_n = 0;
                int slot = -1;
                for (int i = 0; i < s_n; ++i)
                {
                    if (s_node[i] == node)
                    {
                        slot = i;
                        break;
                    }
                }
                if (slot < 0 && s_n < 32)
                {
                    slot = s_n++;
                    s_node[slot] = node;
                    s_orig[slot] = f[3];
                }
                const float orig = slot >= 0 ? s_orig[slot] : f[3];
                if (v[0] == 8192u || before == 0.0f)
                {
                    before = orig;
                }
                f[3] = orig * g_spRangeMul;
                if (v[0] == 8192u || after == 0.0f)
                {
                    after = f[3];
                }
                ++changed;
            }
            node = ((const unsigned long long*)node)[0];
        }
        char line[200];
        _snprintf_s(line, sizeof(line), _TRUNCATE,
            "mgsvcs_core: sun shadow range x %.2f on %d preset(s) (Extra High's range scale %.2f -> %.2f; ADR-0056 N1)",
            (double)g_spRangeMul, changed, (double)before, (double)after);
        log_core(line);
    }
    if (g_spCalls < 6)
    {
        ++g_spCalls;
        char line[200];
        sprintf_s(line, sizeof(line), "mgsvcs_core: sun presets parser call %d: this=%p (exe+%llx) result=%llx", g_spCalls, self,
            (unsigned long long)((const char*)self - (const char*)GetModuleHandleW(NULL)), r);
        log_core(line);
        if (ll_readable(self, 0x200))
        {
            sp_dump("this+0", self, 96);
            // a preset list like the lamp presets (sentinel at this+0x38, nodes start with the next pointer)?
            const unsigned long long* head = (const unsigned long long*)((const char*)self + 0x38);
            unsigned long long node = head[0];
            for (int k = 0; k < 12 && node > 0x10000ull && ll_readable((const void*)node, 0x80); ++k)
            {
                char tag[32];
                sprintf_s(tag, sizeof(tag), "node %d", k);
                sp_dump(tag, (const void*)node, 32);
                node = ((const unsigned long long*)node)[0];
                if (node == (unsigned long long)(const void*)head)
                {
                    break;
                }
            }
            // every pointer member that leads to readable memory: its first 24 dwords
            for (int i = 0; i < 48; ++i)
            {
                unsigned long long q = ((const unsigned long long*)self)[i];
                if (q > 0x10000ull && q < 0x7fffffffffffull && (q & 3) == 0 && ll_readable((const void*)q, 0x60))
                {
                    char tag[32];
                    sprintf_s(tag, sizeof(tag), "this[%d]->", i);
                    sp_dump(tag, (const void*)q, 24);
                }
            }
        }
    }
    return r;
}

static DWORD WINAPI sp_install_thread(LPVOID param)
{
    unsigned char* target = (unsigned char*)GetModuleHandleW(NULL) + kSpRva;
    (void)param;
    for (int tries = 0; tries < 120; ++tries)
    {
        if (ll_readable(target, 14) && memcmp(target, kLlPrologue, 14) == 0)
        {
            unsigned char* tramp = (unsigned char*)VirtualAlloc(NULL, 64, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
            DWORD old = 0;
            unsigned char jmp[14] = { 0xff, 0x25, 0, 0, 0, 0 };
            unsigned long long dst = (unsigned long long)(void*)&sp_detour;
            unsigned long long back = (unsigned long long)(target + 14);
            if (tramp == NULL)
            {
                log_core("mgsvcs_core: sun presets hook: no memory for the trampoline");
                return 0;
            }
            memcpy(tramp, kLlPrologue, 14);
            tramp[14] = 0xff;
            tramp[15] = 0x25;
            memset(tramp + 16, 0, 4);
            memcpy(tramp + 20, &back, 8);
            g_spOrig = (SpFn)(void*)tramp;
            memcpy(jmp + 6, &dst, 8);
            if (!VirtualProtect(target, 14, PAGE_EXECUTE_READWRITE, &old))
            {
                log_core("mgsvcs_core: sun presets hook: VirtualProtect failed, not patched");
                return 0;
            }
            memcpy(target, jmp, 14);
            VirtualProtect(target, 14, old, &old);
            FlushInstructionCache(GetCurrentProcess(), target, 14);
            log_core("mgsvcs_core: sun presets hook installed on the directional-light shadow preset reader (log only)");
            return 0;
        }
        Sleep(500);
    }
    log_core("mgsvcs_core: sun presets hook: expected bytes not found (other game version?), not patched");
    return 0;
}
