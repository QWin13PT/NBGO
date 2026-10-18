// Read-only probe (2026-10-17): log lines that check the static Ghidra recon in game, so its HYPOTHESIS rows can become
// VERIFIED. Covers analysis/ghidra_recon.md §7 (weather / clock state, sea wind, the Mother Base sync control object) and
// analysis/ghidra_lighting_recon.md §3 items 2-5 (dominant light, atmosphere entries, clouds, colour correction); item 1
// (tonemap source) is its own log line elsewhere and also turns on with [probe] enable.
//
// [probe] enable = 0 by default. Only reads memory: every pointer is null-, range- and ll_readable-checked; nothing is
// written, called or hooked. The addresses are for mgsvtpp.exe 1.0.15.4 only, so the probe switches itself off on any
// other build (PE timestamp check). Each line is written when its values change (at most once a second, "wx" every
// second) and at least every 10 s; grep the log for "probe ".
//
// Included once by mgsvcs_core.cpp after mgsvcs_atmo.h; uses log_core and ll_readable.
#pragma once

// g_probeEnable ([probe] enable) is defined in mgsvcs_core.cpp next to g_toneSourceLog, which it also turns on.

// exe 1.0.15.4 (sha256 085c2f82...), RVAs from the Ghidra reports
static const unsigned long kPrExeTimestamp = 0x6a4cb898;
static const unsigned long long kPrWeatherMgr = 0x2bd3600;    // TppWeatherManager* (ghidra_recon §1)
static const unsigned long long kPrOcean = 0x2be4dc0;         // ocean object* (§4)
static const unsigned long long kPrAppSingleton = 0x2c3a8a0;  // getter exe+bfefa0; +8 = game context (§6)
static const unsigned long long kPrViewport = 0x2be1280;      // main viewport* (lighting §2.1)
static const unsigned long long kPrDomLightLua = 0x2beef80;    // float4 SetDominantLightDirection
static const unsigned long long kPrDomSearch = 0x2a39048;     // byte  SetEnebleDominantLightSearch
static const unsigned long long kPrDomSpeed = 0x2a39050;      // float progress per second (default 4)
static const unsigned long long kPrDomFade = 0x2a39054;       // float fade threshold, rad (default 45 deg)
static const unsigned long long kPrDomRot = 0x2a39058;        // float rotate threshold, rad (default 22.5 deg)
static const unsigned long long kPrAtmoMgr = 0x2be14a0;       // atmosphere entry manager* (lighting §2.2)
static const unsigned long long kPrClouds = 0x2be8628;        // clouds manager* (lighting §2.3)
static const unsigned long long kPrColorCorr = 0x2be1540;     // colour-correction controller* (lighting §2.4)

enum { kPrWx, kPrSea, kPrAcc, kPrDom, kPrAtmo, kPrClouds_, kPrCc, kPrLineCount };

struct ProbeState
{
    int checked;                 // 0 = not yet, 1 = exe matches, -1 = other build (probe off)
    const unsigned char* base;
    unsigned long long size;     // SizeOfImage
    char last[kPrLineCount][512];
    DWORD lastTick[kPrLineCount];
};
static ProbeState g_pr = {};

static int pr_check_exe(void)
{
    if (g_pr.checked != 0)
    {
        return g_pr.checked > 0;
    }
    const unsigned char* b = (const unsigned char*)GetModuleHandleW(NULL);
    g_pr.checked = -1;
    if (b != NULL && ll_readable(b, 0x400))
    {
        const unsigned long pe = *(const unsigned long*)(b + 0x3C);
        if (pe < 0x1000 && ll_readable(b + pe, 0x58))
        {
            const unsigned long ts = *(const unsigned long*)(b + pe + 8);
            const unsigned long img = *(const unsigned long*)(b + pe + 24 + 56);   // OptionalHeader64.SizeOfImage
            if (ts == kPrExeTimestamp)
            {
                g_pr.checked = 1;
                g_pr.base = b;
                g_pr.size = img;
            }
            char line[200];
            _snprintf_s(line, sizeof(line), _TRUNCATE, "mgsvcs_core: probe: exe timestamp %08lx %s", ts,
                g_pr.checked > 0 ? "= 1.0.15.4, read-only probe on" : "is not 1.0.15.4: probe stays off (addresses would be wrong)");
            log_core(line);
        }
    }
    return g_pr.checked > 0;
}

// p + off holds a pointer; return it if it points at `need` readable bytes, else NULL
static const unsigned char* pr_ptr(const unsigned char* p, unsigned long long off, size_t need)
{
    if (p == NULL || !ll_readable(p + off, 8))
    {
        return NULL;
    }
    const unsigned long long v = *(const unsigned long long*)(p + off);
    if (v < 0x10000ull || v > 0x7fffffffffffull || (v & 7) != 0)
    {
        return NULL;
    }
    const unsigned char* q = (const unsigned char*)(size_t)v;
    return ll_readable(q, need) ? q : NULL;
}

static const unsigned char* pr_global(unsigned long long rva, size_t need)
{
    return pr_ptr(g_pr.base, rva, need);
}

static float pr_f(const unsigned char* p, unsigned long long off)
{
    return *(const float*)(p + off);
}

static int pr_i(const unsigned char* p, unsigned long long off)
{
    return *(const int*)(p + off);
}

// a code / vtable address as "exe+RVA" (what Ghidra needs), or raw when outside the image
static void pr_rva(char* out, size_t n, unsigned long long v)
{
    const unsigned long long b = (unsigned long long)(size_t)g_pr.base;
    if (v >= b && v < b + g_pr.size)
    {
        _snprintf_s(out, n, _TRUNCATE, "exe+%llx", v - b);
    }
    else
    {
        _snprintf_s(out, n, _TRUNCATE, "%llx", v);
    }
}

// vtable slot `slot` of the object at p, as text
static void pr_vslot(char* out, size_t n, const unsigned char* obj, int slot)
{
    const unsigned char* vt = pr_ptr(obj, 0, 8);
    if (vt == NULL || !ll_readable(vt + 8 * slot, 8))
    {
        _snprintf_s(out, n, _TRUNCATE, "-");
        return;
    }
    pr_rva(out, n, *(const unsigned long long*)(vt + 8 * slot));
}

// write `text` as line `id` when it changed (at most every minMs) or every 10 s regardless
static void pr_emit(int id, const char* text, DWORD now, DWORD minMs)
{
    const int changed = strcmp(text, g_pr.last[id]) != 0;
    if ((changed && now - g_pr.lastTick[id] >= minMs) || now - g_pr.lastTick[id] >= 10000)
    {
        char line[600];
        _snprintf_s(line, sizeof(line), _TRUNCATE, "mgsvcs_core: probe %s", text);
        log_core(line);
        strncpy_s(g_pr.last[id], sizeof(g_pr.last[id]), text, _TRUNCATE);
        g_pr.lastTick[id] = now;
    }
}

// ---- ghidra_recon §1: weather manager state block (+0x80), request controller (+0x58)
static void pr_weather(DWORD now)
{
    char t[512];
    const unsigned char* mgr = pr_global(kPrWeatherMgr, 0x88);
    const unsigned char* st = pr_ptr(mgr, 0x80, 0xF00);
    if (st == NULL)
    {
        pr_emit(kPrWx, "wx: weather manager not found", now, 1000);
        return;
    }
    char dur[160] = "-";
    const unsigned char* req = pr_ptr(mgr, 0x58, 0xA8);
    if (req != NULL)
    {
        _snprintf_s(dur, sizeof(dur), _TRUNCATE, "%d/%d %d/%d %d/%d %d/%d %d/%d", pr_i(req, 0x7C), pr_i(req, 0x80),
            pr_i(req, 0x84), pr_i(req, 0x88), pr_i(req, 0x8C), pr_i(req, 0x90), pr_i(req, 0x94), pr_i(req, 0x98),
            pr_i(req, 0x9C), pr_i(req, 0xA0));
    }
    const float clk = pr_f(st, 0xED0);
    _snprintf_s(t, sizeof(t), _TRUNCATE,
        "wx: ids +10 %d +14 %d +18 %d | +1C %.4g +20 %.4g | clock %.1f s (%02d:%02d) scale %.4g pause %d | +ED8 %.4g | "
        "durations id0-4 %s",
        pr_i(st, 0x10), pr_i(st, 0x14), pr_i(st, 0x18), (double)pr_f(st, 0x1C), (double)pr_f(st, 0x20), (double)clk,
        clk >= 0.0f && clk < 86400.0f ? (int)(clk / 3600.0f) : -1, clk >= 0.0f && clk < 86400.0f ? ((int)clk / 60) % 60 : -1,
        (double)pr_f(st, 0xED4), (int)st[0xEC8], (double)pr_f(st, 0xED8), dur);
    pr_emit(kPrWx, t, now, 1000);   // the clock changes all the time, so this line comes once a second
}

// ---- ghidra_recon §4: the sea's own wind
static void pr_sea(DWORD now)
{
    char t[256];
    const unsigned char* oc = pr_global(kPrOcean, 0xD2D8);
    if (oc == NULL)
    {
        pr_emit(kPrSea, "sea: no ocean object (no sea in this level?)", now, 1000);
        return;
    }
    const float x = pr_f(oc, 0xD2C8), z = pr_f(oc, 0xD2CC);
    _snprintf_s(t, sizeof(t), _TRUNCATE, "sea: wind dir (+D2C8 %.4g, +D2CC %.4g) atan2 %.1f deg, speed %.4g", (double)x, (double)z,
        (double)(atan2f(x, z) * 57.29578f), (double)pr_f(oc, 0xD2D4));
    pr_emit(kPrSea, t, now, 1000);
}

// ---- ghidra_recon §6: the Mother Base sync control object and its virtual functions (slot 2 = "is ended")
static void pr_acc(DWORD now)
{
    char t[400];
    const unsigned char* app = pr_global(kPrAppSingleton, 0x10);
    const unsigned char* ctx = pr_ptr(app, 8, 0xA0);
    const unsigned char* gm = pr_ptr(ctx, 0x98, 0x118);
    const unsigned char* mb = pr_ptr(gm, 0x110, 0xB00);
    const unsigned char* sync = pr_ptr(mb, 0xAF8, 0x10);
    const unsigned char* busy = pr_ptr(gm, 0x60, 8);
    if (sync == NULL)
    {
        _snprintf_s(t, sizeof(t), _TRUNCATE, "acc: sync control not reachable (ctx %d, +98 %d, +110 %d)", ctx != NULL,
            gm != NULL, mb != NULL);
        pr_emit(kPrAcc, t, now, 1000);
        return;
    }
    char vt[40], s0[40], s1[40], s2[40], s3[40], b[40];
    pr_rva(vt, sizeof(vt), *(const unsigned long long*)sync);
    pr_vslot(s0, sizeof(s0), sync, 0);
    pr_vslot(s1, sizeof(s1), sync, 1);
    pr_vslot(s2, sizeof(s2), sync, 2);
    pr_vslot(s3, sizeof(s3), sync, 3);
    pr_vslot(b, sizeof(b), busy, 0x350 / 8);
    _snprintf_s(t, sizeof(t), _TRUNCATE,
        "acc: sync control vtable %s: start %s, start read-only %s, is-ended %s, result %s | active %d | busy check %s", vt,
        s0, s1, s2, s3, (int)sync[8], b);
    pr_emit(kPrAcc, t, now, 1000);
}

// ---- ghidra_lighting_recon §2.1: dominant light (viewport +0x4B0) and its tuning globals
static void pr_domlight(DWORD now)
{
    char t[300];
    const unsigned char* g = g_pr.base;
    if (!ll_readable(g + kPrDomLightLua, 16) || !ll_readable(g + kPrDomSearch, 0x14))
    {
        return;
    }
    const unsigned char* vp = pr_global(kPrViewport, 0x4C0);
    char dir[96] = "none";
    if (vp != NULL)
    {
        _snprintf_s(dir, sizeof(dir), _TRUNCATE, "(%.3f %.3f %.3f) w %.3f", (double)pr_f(vp, 0x4B0), (double)pr_f(vp, 0x4B4),
            (double)pr_f(vp, 0x4B8), (double)pr_f(vp, 0x4BC));
    }
    _snprintf_s(t, sizeof(t), _TRUNCATE,
        "domlight: viewport %s | lua dir (%.3f %.3f %.3f) search %d | fade %.3f rad, rotate %.3f rad, speed %.3g /s", dir,
        (double)pr_f(g, kPrDomLightLua), (double)pr_f(g, kPrDomLightLua + 4), (double)pr_f(g, kPrDomLightLua + 8),
        (int)g[kPrDomSearch], (double)pr_f(g, kPrDomFade), (double)pr_f(g, kPrDomRot), (double)pr_f(g, kPrDomSpeed));
    pr_emit(kPrDom, t, now, 1000);
}

// ---- ghidra_lighting_recon §2.2: atmosphere entries (vtables for the next Ghidra round, path code, fog influence)
static void pr_atmo(DWORD now)
{
    char t[512];
    const unsigned char* m = pr_global(kPrAtmoMgr, 0xF0);
    if (m == NULL)
    {
        pr_emit(kPrAtmo, "atmo: entry manager not found", now, 1000);
        return;
    }
    const unsigned int count = *(const unsigned int*)(m + 0xD8);
    const unsigned char* arr = count > 0 && count <= 64 ? pr_ptr(m, 0xE0, 8 * (size_t)count) : NULL;
    int n = _snprintf_s(t, sizeof(t), _TRUNCATE, "atmo: %u entries", count);
    for (unsigned int i = 0; arr != NULL && i < count && i < 3 && n > 0 && n < (int)sizeof(t) - 120; ++i)
    {
        const unsigned char* e = pr_ptr(arr, 8ull * i, 0x3E8);
        if (e == NULL)
        {
            n += _snprintf_s(t + n, sizeof(t) - n, _TRUNCATE, " | [%u] unreadable", i);
            continue;
        }
        char vt[40], sub[40];
        pr_rva(vt, sizeof(vt), *(const unsigned long long*)e);
        pr_rva(sub, sizeof(sub), *(const unsigned long long*)(e + 0x10));   // embedded vtable or a pointer: Ghidra decides
        const unsigned char* fog = pr_ptr(e, 0x320, 0x4C);
        n += _snprintf_s(t + n, sizeof(t) - n, _TRUNCATE, " | [%u] vtable %s, +10 %s, path %012llx, fog %.4g, flags %x",
            i, vt, sub, *(const unsigned long long*)(e + 0x1B0) & 0xFFFFFFFFFFFFull, fog != NULL ? (double)pr_f(fog, 0x48) : -1.0,
            *(const unsigned int*)(e + 0x3E0));
    }
    pr_emit(kPrAtmo, t, now, 1000);
}

// ---- ghidra_lighting_recon §2.3: clouds manager
static void pr_clouds(DWORD now)
{
    char t[160];
    const unsigned char* c = pr_global(kPrClouds, 0xE0);
    if (c == NULL)
    {
        pr_emit(kPrClouds_, "clouds: manager not found", now, 1000);
        return;
    }
    _snprintf_s(t, sizeof(t), _TRUNCATE, "clouds: luminance scale %.4g, enable %d %d", (double)pr_f(c, 0xB8), (int)c[0xD8],
        (int)c[0xD9]);
    pr_emit(kPrClouds_, t, now, 1000);
}

// ---- ghidra_lighting_recon §2.4: colour-correction slots (LUT handle set or not, float3 per slot)
static void pr_colorcorr(DWORD now)
{
    char t[512];
    const unsigned char* cc = pr_global(kPrColorCorr, 0x100);
    if (cc == NULL)
    {
        pr_emit(kPrCc, "cc: controller not found", now, 1000);
        return;
    }
    int n = _snprintf_s(t, sizeof(t), _TRUNCATE, "cc:");
    for (int i = 0; i < 8 && n > 0 && n < (int)sizeof(t) - 60; ++i)
    {
        const unsigned char* s = cc + 0x20 * i;
        n += _snprintf_s(t + n, sizeof(t) - n, _TRUNCATE, " [%d] lut %d (%.3g %.3g %.3g)", i,
            *(const unsigned long long*)(s + 0x10) != 0, (double)pr_f(s, 0), (double)pr_f(s, 4), (double)pr_f(s, 8));
    }
    pr_emit(kPrCc, t, now, 1000);
}

// Once per frame from the immediate context (next to atmo_update); checks 4 times a second.
static void probe_update(void)
{
    if (!g_probeEnable)
    {
        return;
    }
    static DWORD last = 0;
    const DWORD now = GetTickCount();
    if (now - last < 250 || !pr_check_exe())
    {
        return;
    }
    last = now;
    pr_weather(now);
    pr_sea(now);
    pr_acc(now);
    pr_domlight(now);
    pr_atmo(now);
    pr_clouds(now);
    pr_colorcorr(now);
}
