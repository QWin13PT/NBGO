// Wall relief (ADR-0062): parallax on Fox's brick, stone and plaster walls. The textures were picked by the human from
// a scan of the game's own normal maps (analysis/surface_relief_scan.md) and are recognised in game by a fingerprint:
// FNV-1a 64 of the raw blocks of the texture's mip 16 texels wide, which the game uploads unchanged from the file
// (VERIFIED, tools/rdc_tex_fingerprints.py on 4wd_night: 51 of 319 frame textures matched the unpacked files, also
// where the game holds a texture at half or a quarter of its file size).
// W1: the list (mgsvcs_wall_relief.txt, tools/tex_fingerprints.py --allowlist) and the recognition at texture creation
// when Fox passes the data (it rarely does: 320 of 321 compressed textures in 4wd_night were created empty).
// W1b (amendment 1): at the draws of the three Blinn families (fox3ddf_blin, _subnorm, _decal and their variants: the
// normal map in t1, the detail normal in t3), a normal map not yet known has its 16-wide mip copied into a small
// staging texture on the draw's context; wall_relief_after_execute maps it on the immediate context (150 ms later,
// so the recorded copy has run), fingerprints it and files the texture as listed or not. An unlisted one is checked
// once more 10 s later (its small mips may not have been uploaded yet at the first draw).
// W4 (amendment 3): the parallax itself. Fox's parallax node in those shaders is a stub every texture read goes through;
// mgsvcs_fox_source.h fox_patch_parallax puts the march of mgsvcs_shaders\wall_relief_march.hlsli into the shader's own
// source (taken from its bytecode), compiled once per shader kind (sc_D3DCompile: about 35 ms, then cached on disk).
// At a draw whose normal map (t1) is listed, the heights of that texture are built on the draw's context (W2's texture
// mode, one slice of a pool per list entry) and the patched shader replaces Fox's for that draw, with the heights
// (t13, s13), the texture's constants (b11) and the frame's (b12); Fox's bindings are put back after the draw
// (WallReliefScope in mgsvcs_core.cpp). Off by default ([wall_relief] visual = 0).
#pragma once
#include "mgsvcs_fox_source.h"

static int g_wrEnable = 1;   // [wall_relief] enable: recognition of the listed textures (W1 / W1b)
static int g_wrLog = 1;      // [wall_relief] log
// W4: [wall_relief] visual and its tuning (cWallReliefFrame, wall_relief_march.hlsli)
static volatile int g_wrVisual = 0;   // visual: the parallax on listed walls (off by default)
static float g_wrStrength = 1.0f;     // strength: x the depth the normal maps describe
static float g_wrDeepest = 5.0f;      // deepest: the deepest carve (height grid texels, x strength)
static int g_wrSteps = 32;            // steps: most march steps
static float g_wrSideMax = 3.0f;      // side_max: largest sideways travel per unit of depth (grazing views)
static float g_wrNear = 20.0f;        // fade_start (m): full depth up to
static float g_wrFar = 50.0f;         // fade_end (m): gone at
static float g_wrLodGone = 4.0f;      // lod_gone: gone at this height mip, full two mips finer
static int g_wrGrid = 256;            // grid: heights per texture, n x n (64 .. 512, read at start)
// amendment 5: the Afghan rocks and cliffs ([wall_relief] rock_*), off by default
static volatile int g_wrRockVisual = 0;   // rock_visual: the parallax on Fox's layered rock / cliff shaders
static float g_wrRockStrength = 1.0f;     // rock_strength: x the depth their normal maps describe
static float g_wrRockMain = 1.0f;         // rock_main: weight of the main normal map's heights (0 = detail maps only)
static float g_wrRockCap = 0.05f;         // rock_cap (m): the deepest carve (the main map's texels span tens of cm)
// amendment 7: crevice shading on the same rocks (their albedo darker where the heights lie below their neighbourhood)
static volatile int g_wrRockCavity = 0;   // rock_crevices: on / off (ARCHIVED 2026-10-28: developer tools only, off)
static float g_wrCavStrength = 0.5f;      // rock_crevice_strength: how dark at most
static float g_wrCavDepth = 0.03f;        // rock_crevice_depth (m): half dark this far below the neighbourhood
static float g_wrCavBlur = 1.5f;          // rock_crevice_blur: the neighbourhood, in height mips
// ADR-0074: Fox's road decals ([wall_relief] road_*); the carve cap is rock_cap's. Amendment 1 (human 2026-10-29: "maybe it
// should be part of the 3d terrain, no need to have a separate option"): roads take the parallax while 3D Terrain is on
// (g_gRelief, either technique), at its Intensity (g_gReliefStrength) x road_strength; no menu row of their own.
static volatile int g_wrRoadVisual = 1;   // road_visual: roads follow 3D Terrain (developer tools override: 0 = never)
static float g_wrRoadStrength = 1.0f;     // road_strength: x 3D Terrain's Intensity x the depth the normal maps describe
#define WR_ROCK_SLOTS 128                 // pool slices for rock / cliff / road textures, after the wall list's

struct WallReliefEntry
{
    unsigned long long fp;
    float gain;
    char name[48];
};
#define WR_LIST_MAX 256
static WallReliefEntry g_wrList[WR_LIST_MAX];
static int g_wrCount = 0;
static volatile LONG g_wrLoaded = 0;   // 0 not read, 1 read, -1 missing / failed

// The Blinn families (PS hashes from analysis/frames/rdc_family_*.txt): normal map t1, detail normal t3 (subnorm).
// Amendment 5: Fox's layered Afghan rock and cliff shaders (fam 3 / 4, march mode 1 / 2 of wall_relief_march.hlsli):
// no list, their own switch; heights from their detail normal maps (t5, cliffs also t6) and main normal map (t1).
// ADR-0074: Fox's road decal shaders (fam 5, march mode 3, mgsvcs_fox_source.h fox_patch_road): no list, their own
// switch; heights from their normal map (t1).
static const struct { uint64_t hash; int fam; int mode; const char* name; } kWallReliefPs[] = {
    { 0x216ecb4da0982682ull, 0, 0, "fox3ddf_blin" },
    { 0x221ccccf39f95d84ull, 0, 0, "fox3ddf_blin_clone" },
    { 0xdcf053eddda7772bull, 0, 0, "fox3ddf_blin_nc" },
    { 0x3e68e4739c410e76ull, 1, 0, "fox3ddf_blin_subnorm" },
    { 0x47a3710029508468ull, 1, 0, "fox3ddf_blin_subnorm_nu" },
    { 0x25d6456f87b7799full, 1, 0, "fox3ddf_blin_subnorm_nmu" },
    { 0xf35dbee02ba20683ull, 2, 0, "fox3ddf_blin_decal" },
    { 0x9eb0160f77826c1aull, 3, 1, "fox3ddf_blin_lym_subnm_nu" },     // field rocks
    { 0x709aad56cac3109aull, 4, 2, "fox3ddf_blin_ly_sbl_2snm_nu" },   // hill cliffs
    { 0xc0083949156c6f00ull, 5, 3, "NewTerrain_Decal" },              // roads and tracks
    { 0x375663097f33f17bull, 5, 3, "NewTerrain_DecalOrthogonal" },
};
#define WR_PS_KINDS (sizeof(kWallReliefPs) / sizeof(kWallReliefPs[0]))
#define WR_PS_MAX 32
#define WR_FAMS 6
static ID3D11PixelShader* g_wrPs[WR_PS_MAX];   // every instance Fox creates of those shaders
static int g_wrPsKind[WR_PS_MAX];               // index into kWallReliefPs
static volatile LONG g_wrPsCount = 0;
static volatile LONG g_wrFamDraws[WR_FAMS] = {};

// W4: the compile line of each kind (tests/emu/blinn_ps_emu.cpp: the defines that rebuilt Fox's bytecode bit for bit
// from its source); NULL = not verified (fox3ddf_blin_nc: its Mother Base draws render nothing in the emulator), never
// patched. NewTerrain_Decal: none (4wd_night, 97 draws); _DecalOrthogonal: in no capture kept, not verified.
static const char* const kWrDefines[WR_PS_KINDS] = { "", "", NULL, "", "", "USE_NRMMASKUV", "USE_DECAL", "", "USE_SRGB_BLEND", "",
    NULL };
static void* volatile g_wrFoxCode[WR_PS_KINDS];   // Fox's bytecode of each kind (its first instance), for the source
static SIZE_T g_wrFoxLen[WR_PS_KINDS];
static ID3D11PixelShader* g_wrPatched[WR_PS_KINDS];
static volatile LONG g_wrPatchState[WR_PS_KINDS];   // 0 not yet, 1 compiling, 2 ready, -1 failed
// heights: one pool, a slice per list entry, built at the entry's first draw
#ifndef WR_NO_MARCH   // tests/emu/wall_relief_emu.cpp: recognition only, without the rest of the plugin
static ReliefGpu g_wrGpu;
#endif
static volatile LONG g_wrGpuState = 0;            // 0 not made, 1 making, 2 ready, -1 failed
static volatile LONG g_wrHState[WR_LIST_MAX];     // per entry: 0 not built, 1 building, 2 built, -1 failed
static ID3D11Buffer* g_wrTexCb[WR_LIST_MAX];      // cWallReliefTex (b11) per entry, made with its heights
static volatile LONG g_wrBuilding = 0;            // one build at a time
static ULONGLONG g_wrBuildAt = 0;                 // the last build (one per 50 ms)
static volatile LONG g_wrBuilt = 0;
// the frame's constants (cWallReliefFrame, b12): a new immutable buffer when anything changes, the last few kept
#define WR_FRAME_RING 8
static float g_wrProj[4];                         // Fox's projectionParam.xy and viewport size (VS cScene rows 21, 22)
static ULONGLONG g_wrProjAt = 0;
static ID3D11Buffer* g_wrFrameRing[WR_FRAME_RING];
static ID3D11Buffer* g_wrFrameCb = NULL;
static float g_wrFrameVals[16];
static int g_wrFrameNext = 0;
static SRWLOCK g_wrFrameLock = SRWLOCK_INIT;
static volatile LONG g_wrSwaps = 0;               // draws given the patched shader
static volatile LONG g_wrNoProj = 0;              // listed draws skipped: Fox's projection not known there
// amendment 5: rock / cliff textures -> pool slices (keyed by the texture object, under g_wrLock; a creation at the
// address forgets it), and cWallReliefTex buffers per distinct set of constants
#define WR_ROCK_TEX 512
struct WallReliefRockTex
{
    void* key;             // NULL empty, WR_TOMB deleted
    int slice;             // pool slice, -1 none yet
    int state;             // 0 not built, 1 building, 2 built, -1 failed
};
static WallReliefRockTex g_wrRockTab[WR_ROCK_TEX];
static volatile LONG g_wrRockNext = 0;            // slices handed out (the wall list's come first)
static int g_wrRockFree[WR_ROCK_SLOTS];           // slices of textures since gone (under g_wrLock)
static int g_wrRockFreeN = 0;
static volatile LONG g_wrRockBuilt = 0;
static volatile LONG g_wrRockSwaps = 0;
static volatile LONG g_wrRoadSwaps = 0;           // ADR-0074: road draws given the patched shader
#define WR_ROCK_CBS 64
static float g_wrRockCbKey[WR_ROCK_CBS][8];
static ID3D11Buffer* g_wrRockCb[WR_ROCK_CBS];
static int g_wrRockCbCount = 0;
static SRWLOCK g_wrRockCbLock = SRWLOCK_INIT;

// Textures seen, keyed by the texture object: open addressing, linear probing, tombstones. State: >= 0 listed (list
// index), WR_NOT unlisted, WR_PENDING a read-back in flight. No entry = unknown. A creation at an address resets it.
#define WR_SLOTS 4096
#define WR_NOT (-1)
#define WR_PENDING (-2)
#define WR_TOMB ((void*)1)
struct WallReliefSlot
{
    void* key;             // NULL empty, WR_TOMB deleted
    int state;
    int tries;             // fingerprints taken
    ULONGLONG retryAt;     // unlisted: GetTickCount64 of the second look
};
static WallReliefSlot g_wrTab[WR_SLOTS];
static SRWLOCK g_wrLock = SRWLOCK_INIT;
// Set while this thread creates a read-back texture under g_wrLock: that creation comes back through our
// HookCreateTexture2D -> wall_relief_on_create, which must not take the lock again (SRW locks are not re-entrant: the
// first launch with W1b deadlocked there at the first wall draw, 2026-10-24).
static __declspec(thread) int t_wrCreating = 0;
static volatile LONG g_wrWithData = 0;      // BC1 / BC3 shader textures created with their data
static volatile LONG g_wrWithoutData = 0;   // ... without
static volatile LONG g_wrChecked = 0;       // fingerprints taken (creation + read-back)
static volatile LONG g_wrHits = 0;          // listed textures found
static unsigned char g_wrNamed[WR_LIST_MAX];   // logged once per list entry

// Read-backs in flight: the 16-wide mip of one texture each.
#define WR_RB 16
struct WallReliefReadback
{
    ID3D11Texture2D* st;   // staging, the mip's size and format (kept for reuse)
    UINT w, h;
    DXGI_FORMAT fmt;
    void* key;
    int fam;
    UINT texW, texH;
    ULONGLONG due;         // GetTickCount64 when the map may be tried
    volatile LONG state;   // 0 free, 1 copy recorded, 2 being read
};
static WallReliefReadback g_wrRb[WR_RB];
static ULONGLONG g_wrLogT = 0;

static void wall_relief_ini_line(const char* line, const char* val)
{
    const float f = (float)atof(val);
    if (strstr(line, "rock_"))   // first: the wall keys below are parts of these
    {
        if (strstr(line, "rock_crevice_strength")) g_wrCavStrength = f;
        else if (strstr(line, "rock_crevice_depth")) g_wrCavDepth = f;
        else if (strstr(line, "rock_crevice_blur")) g_wrCavBlur = f;
        else if (strstr(line, "rock_crevices")) g_wrRockCavity = atoi(val) != 0;
        else if (strstr(line, "rock_visual")) g_wrRockVisual = atoi(val) != 0;
        else if (strstr(line, "rock_strength")) g_wrRockStrength = f;
        else if (strstr(line, "rock_main")) g_wrRockMain = f;
        else if (strstr(line, "rock_cap")) g_wrRockCap = f;
        return;
    }
    if (strstr(line, "road_"))   // ADR-0074; first too (its keys hold "visual", "strength")
    {
        if (strstr(line, "road_visual")) g_wrRoadVisual = atoi(val) != 0;
        else if (strstr(line, "road_strength")) g_wrRoadStrength = f;
        return;
    }
    if (strstr(line, "enable")) g_wrEnable = atoi(val) != 0;
    else if (strstr(line, "visual")) g_wrVisual = atoi(val) != 0;
    else if (strstr(line, "strength")) g_wrStrength = f;
    else if (strstr(line, "deepest")) g_wrDeepest = f;
    else if (strstr(line, "steps")) g_wrSteps = atoi(val);
    else if (strstr(line, "side_max")) g_wrSideMax = f;
    else if (strstr(line, "fade_start")) g_wrNear = f;
    else if (strstr(line, "fade_end")) g_wrFar = f;
    else if (strstr(line, "lod_gone")) g_wrLodGone = f;
    else if (strstr(line, "grid")) g_wrGrid = atoi(val);
    else if (strstr(line, "log")) g_wrLog = atoi(val) != 0;
}

static void wall_relief_load(void)
{
    FILE* f = NULL;
    if (fopen_s(&f, "mgsvcs_wall_relief.txt", "r") != 0 || f == NULL)
    {
        log_core("mgsvcs_core: wall relief: mgsvcs_wall_relief.txt missing (no wall is recognised)");
        InterlockedExchange(&g_wrLoaded, -1);
        return;
    }
    char line[256];
    while (fgets(line, sizeof(line), f) != NULL && g_wrCount < WR_LIST_MAX)
    {
        WallReliefEntry e = {};
        char name[64] = "";
        if (line[0] == '#' || sscanf_s(line, "%llx %f %63s", &e.fp, &e.gain, name, (unsigned)sizeof(name)) != 3)
        {
            continue;
        }
        strncpy_s(e.name, sizeof(e.name), name, _TRUNCATE);
        g_wrList[g_wrCount++] = e;
    }
    fclose(f);
    char msg[160];
    _snprintf_s(msg, sizeof(msg), _TRUNCATE, "mgsvcs_core: wall relief: %d textures listed (mgsvcs_wall_relief.txt)", g_wrCount);
    log_core(msg);
    InterlockedExchange(&g_wrLoaded, 1);
}

static int wall_relief_ready(void)
{
    if (g_wrLoaded == 0)
    {
        AcquireSRWLockExclusive(&g_wrLock);
        if (g_wrLoaded == 0) wall_relief_load();
        ReleaseSRWLockExclusive(&g_wrLock);
    }
    return g_wrLoaded == 1;
}

static int wall_relief_find(unsigned long long fp)
{
    for (int i = 0; i < g_wrCount; ++i)
    {
        if (g_wrList[i].fp == fp) return i;
    }
    return -1;
}

static unsigned wall_relief_bucket(const void* key)
{
    unsigned long long k = (unsigned long long)(uintptr_t)key;
    k ^= k >> 17;
    k *= 0x9E3779B97F4A7C15ull;
    return (unsigned)(k >> 40) & (WR_SLOTS - 1);
}

// Under g_wrLock: the slot holding key, or NULL.
static WallReliefSlot* wall_relief_slot(const void* key)
{
    unsigned b = wall_relief_bucket(key);
    for (unsigned n = 0; n < WR_SLOTS; ++n)
    {
        WallReliefSlot& s = g_wrTab[(b + n) & (WR_SLOTS - 1)];
        if (s.key == key) return &s;
        if (s.key == NULL) return NULL;
    }
    return NULL;
}

// Under g_wrLock: the rock / cliff texture entry of key, or NULL.
static WallReliefRockTex* wall_relief_rock(const void* key)
{
    unsigned b = wall_relief_bucket(key) & (WR_ROCK_TEX - 1);
    for (unsigned n = 0; n < WR_ROCK_TEX; ++n)
    {
        WallReliefRockTex& t = g_wrRockTab[(b + n) & (WR_ROCK_TEX - 1)];
        if (t.key == key) return &t;
        if (t.key == NULL) return NULL;
    }
    return NULL;
}

// Under g_wrLock (exclusive): the rock / cliff entry for key, made if missing (NULL when the table is full).
static WallReliefRockTex* wall_relief_rock_make(void* key)
{
    WallReliefRockTex* t = wall_relief_rock(key);
    if (t != NULL) return t;
    unsigned b = wall_relief_bucket(key) & (WR_ROCK_TEX - 1);
    for (unsigned n = 0; n < WR_ROCK_TEX; ++n)
    {
        WallReliefRockTex& e = g_wrRockTab[(b + n) & (WR_ROCK_TEX - 1)];
        if (e.key == NULL || e.key == WR_TOMB)
        {
            e.key = key;
            e.slice = -1;
            e.state = 0;
            return &e;
        }
    }
    return NULL;
}

// Under g_wrLock (exclusive): the slot for key, made if missing (NULL when the table is full).
static WallReliefSlot* wall_relief_slot_make(void* key)
{
    WallReliefSlot* s = wall_relief_slot(key);
    if (s != NULL) return s;
    unsigned b = wall_relief_bucket(key);
    for (unsigned n = 0; n < WR_SLOTS; ++n)
    {
        WallReliefSlot& t = g_wrTab[(b + n) & (WR_SLOTS - 1)];
        if (t.key == NULL || t.key == WR_TOMB)
        {
            t.key = key;
            t.state = WR_NOT;
            t.tries = 0;
            t.retryAt = 0;
            return &t;
        }
    }
    return NULL;
}

// The list index of a texture object, or -1 (W4: the draw-time swap).
static int wall_relief_lookup(const void* key)
{
    if (key == NULL) return -1;
    AcquireSRWLockShared(&g_wrLock);
    const WallReliefSlot* s = wall_relief_slot(key);
    int idx = s != NULL && s->state >= 0 ? s->state : -1;
    ReleaseSRWLockShared(&g_wrLock);
    return idx;
}

static unsigned long long wall_relief_fnv(const unsigned char* p, UINT rows, UINT rowBytes, UINT pitch)
{
    unsigned long long fp = 14695981039346656037ull;
    for (UINT y = 0; y < rows; ++y)
    {
        const unsigned char* r = p + (size_t)y * pitch;
        for (UINT x = 0; x < rowBytes; ++x)
        {
            fp ^= r[x];
            fp *= 1099511628211ull;
        }
    }
    return fp;
}

static int wall_relief_bc(DXGI_FORMAT f)
{
    if (f == DXGI_FORMAT_BC1_UNORM || f == DXGI_FORMAT_BC1_UNORM_SRGB || f == DXGI_FORMAT_BC1_TYPELESS) return 1;
    if (f == DXGI_FORMAT_BC3_UNORM || f == DXGI_FORMAT_BC3_UNORM_SRGB || f == DXGI_FORMAT_BC3_TYPELESS) return 3;
    return 0;
}

// The mip 16 texels wide (or the first narrower one) of a texture desc.
static UINT wall_relief_fp_mip(const D3D11_TEXTURE2D_DESC& d)
{
    UINT mips = d.MipLevels ? d.MipLevels : 1;
    UINT mip = 0;
    while (mip + 1 < mips && (d.Width >> mip) > 16) ++mip;
    return mip;
}

// Under g_wrLock (exclusive): file a fingerprint's result for key.
static void wall_relief_file(void* key, unsigned long long fp, UINT texW, UINT texH, const char* where)
{
    WallReliefSlot* s = wall_relief_slot_make(key);
    InterlockedIncrement(&g_wrChecked);
    int idx = wall_relief_find(fp);
    if (s != NULL)
    {
        s->tries++;
        s->state = idx >= 0 ? idx : WR_NOT;
        s->retryAt = idx < 0 && s->tries < 2 ? GetTickCount64() + 10000 : 0;
    }
    if (idx >= 0)
    {
        LONG hits = InterlockedIncrement(&g_wrHits);
        if (g_wrLog && !g_wrNamed[idx])
        {
            g_wrNamed[idx] = 1;
            char msg[240];
            _snprintf_s(msg, sizeof(msg), _TRUNCATE, "mgsvcs_core: wall relief: recognised %s (%ux%u) %s | checked %ld, listed "
                "found %ld", g_wrList[idx].name, texW, texH, where, (long)g_wrChecked, (long)hits);
            log_core(msg);
        }
    }
}

// From HookCreatePixelShader: the Blinn families' shader objects.
static void wall_relief_on_create_ps(const void* bytecode, SIZE_T length, ID3D11PixelShader* ps)
{
    if (!g_wrEnable || bytecode == NULL || length == 0 || ps == NULL)
    {
        return;
    }
    const uint64_t h = fnv1a64(bytecode, (size_t)length);
    for (int k = 0; k < (int)WR_PS_KINDS; ++k)
    {
        if (kWallReliefPs[k].hash != h)
        {
            continue;
        }
        LONG n = InterlockedIncrement(&g_wrPsCount) - 1;
        if (n < WR_PS_MAX)
        {
            ps->AddRef();
            g_wrPsKind[n] = k;
            g_wrPs[n] = ps;   // published last: readers check the pointer
        }
        if (g_wrFoxCode[k] == NULL && kWrDefines[k] != NULL)   // W4: its source, for the patched copy
        {
            void* copy = malloc((size_t)length);
            if (copy != NULL)
            {
                memcpy(copy, bytecode, (size_t)length);
                g_wrFoxLen[k] = length;
                if (InterlockedCompareExchangePointer((PVOID volatile*)&g_wrFoxCode[k], copy, NULL) != NULL)
                {
                    free(copy);
                }
            }
        }
        return;
    }
}

// From HookCreateTexture2D after a successful creation: an address that now holds a new texture is known again only
// through this creation (its data, when Fox passes it) or a later draw.
static void wall_relief_on_create(const D3D11_TEXTURE2D_DESC* d, const D3D11_SUBRESOURCE_DATA* init, ID3D11Texture2D* tex)
{
    // only textures a shader can read are ever looked up (staging copies, targets without SRV binding are not)
    if (!g_wrEnable || d == NULL || tex == NULL || t_wrCreating || !(d->BindFlags & D3D11_BIND_SHADER_RESOURCE) ||
        !wall_relief_ready())
    {
        return;
    }
    const int bc = wall_relief_bc(d->Format);
    const int fit = bc && (d->BindFlags & D3D11_BIND_SHADER_RESOURCE) && d->ArraySize == 1 && d->Width >= 64;
    const UINT mip = fit ? wall_relief_fp_mip(*d) : 0;
    const int data = fit && init != NULL && init[mip].pSysMem != NULL;
    if (fit) InterlockedIncrement(data ? &g_wrWithData : &g_wrWithoutData);
    AcquireSRWLockExclusive(&g_wrLock);
    WallReliefSlot* s = wall_relief_slot(tex);
    if (s != NULL)
    {
        s->key = WR_TOMB;   // the old texture at this address is gone
    }
    WallReliefRockTex* rt = wall_relief_rock(tex);
    if (rt != NULL)
    {
        if (rt->state != 1 && rt->slice >= 0 && g_wrRockFreeN < WR_ROCK_SLOTS)
        {
            g_wrRockFree[g_wrRockFreeN++] = rt->slice;   // its slice is free for another texture (one mid-build is
        }                                                 // given back by the build)
        rt->key = WR_TOMB;
    }
    if (data)
    {
        const UINT w = (d->Width >> mip) ? (d->Width >> mip) : 1, h = (d->Height >> mip) ? (d->Height >> mip) : 1;
        const UINT row = ((w + 3) / 4) * (bc == 1 ? 8 : 16);
        wall_relief_file(tex, wall_relief_fnv((const unsigned char*)init[mip].pSysMem, (h + 3) / 4, row,
            init[mip].SysMemPitch ? init[mip].SysMemPitch : row), d->Width, d->Height, "at creation");
    }
    ReleaseSRWLockExclusive(&g_wrLock);
}

// Under g_wrLock (exclusive): a read-back of one texture's 16-wide mip recorded on ctx. 0 when no slot is free.
static int wall_relief_request(ID3D11DeviceContext* ctx, ID3D11Texture2D* tex, int fam)
{
    D3D11_TEXTURE2D_DESC d = {};
    tex->GetDesc(&d);
    if (!wall_relief_bc(d.Format) || d.ArraySize != 1 || d.Width < 64)
    {
        WallReliefSlot* s = wall_relief_slot_make(tex);
        if (s != NULL) s->state = WR_NOT;
        return 1;
    }
    const UINT mip = wall_relief_fp_mip(d);
    const UINT w = (d.Width >> mip) ? (d.Width >> mip) : 1, h = (d.Height >> mip) ? (d.Height >> mip) : 1;
    DXGI_FORMAT fmt = wall_relief_bc(d.Format) == 1 ? DXGI_FORMAT_BC1_UNORM : DXGI_FORMAT_BC3_UNORM;
    int k = -1;
    for (int i = 0; i < WR_RB && k < 0; ++i)
    {
        if (g_wrRb[i].state == 0 && g_wrRb[i].st != NULL && g_wrRb[i].w == w && g_wrRb[i].h == h && g_wrRb[i].fmt == fmt) k = i;
    }
    for (int i = 0; i < WR_RB && k < 0; ++i)
    {
        if (g_wrRb[i].state == 0) k = i;
    }
    if (k < 0)
    {
        return 0;
    }
    WallReliefReadback& r = g_wrRb[k];
    if (r.st == NULL || r.w != w || r.h != h || r.fmt != fmt)
    {
        if (r.st != NULL) r.st->Release();
        r.st = NULL;
        ID3D11Device* dev = NULL;
        ctx->GetDevice(&dev);
        D3D11_TEXTURE2D_DESC sd = {};
        sd.Width = w;
        sd.Height = h;
        sd.MipLevels = sd.ArraySize = 1;
        sd.Format = fmt;
        sd.SampleDesc.Count = 1;
        sd.Usage = D3D11_USAGE_STAGING;
        sd.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        if (dev != NULL)
        {
            t_wrCreating = 1;   // through our hook, under g_wrLock: see t_wrCreating
            dev->CreateTexture2D(&sd, NULL, &r.st);
            t_wrCreating = 0;
            dev->Release();
        }
        if (r.st == NULL) return 0;
        r.w = w;
        r.h = h;
        r.fmt = fmt;
    }
    ctx->CopySubresourceRegion(r.st, 0, 0, 0, 0, tex, D3D11CalcSubresource(mip, 0, d.MipLevels ? d.MipLevels : 1), NULL);
    r.key = tex;
    r.fam = fam;
    r.texW = d.Width;
    r.texH = d.Height;
    r.due = GetTickCount64() + 150;
    WallReliefSlot* s = wall_relief_slot_make(tex);
    if (s != NULL) s->state = WR_PENDING;
    InterlockedExchange(&r.state, 1);
    return 1;
}

// ------------------------------------------------------------------------------------------------------- W4: the march
#ifndef WR_NO_MARCH
static int menu_all_off_now(void);   // mgsvcs_menu.h
// The patched copy of one kind of Fox's shader, compiled at its first use (any thread; the others skip the swap until
// it is ready). NULL when not ready or failed.
static ID3D11PixelShader* wall_relief_patched(ID3D11Device* dev, int kind)
{
    if (g_wrPatchState[kind] == 2)
    {
        return g_wrPatched[kind];
    }
    if (g_wrPatchState[kind] != 0 || kWrDefines[kind] == NULL || g_wrFoxCode[kind] == NULL ||
        InterlockedCompareExchange(&g_wrPatchState[kind], 1, 0) != 0)
    {
        return NULL;
    }
    const double t0 = water_now();
    char why[200] = "";
    ID3D11PixelShader* ps = NULL;
    std::string src;
    char* march = read_whole_file("mgsvcs_shaders\\wall_relief_march.hlsli");
    if (march == NULL)
    {
        strcpy_s(why, sizeof(why), "mgsvcs_shaders\\wall_relief_march.hlsli missing");
    }
    else if (!fox_source_from_dxbc(g_wrFoxCode[kind], (size_t)g_wrFoxLen[kind], src))
    {
        strcpy_s(why, sizeof(why), "no source in the shader's bytecode");
    }
    else if (!(kWallReliefPs[kind].mode == 3 ? fox_patch_road(src, march) : fox_patch_parallax(src, march)))
    {
        strcpy_s(why, sizeof(why), kWallReliefPs[kind].mode == 3 ? "the road's uv and reads were not found in the source" :
            "the parallax node was not found in the source");
    }
    else
    {
        static const char* const kModes[4] = { "0", "1", "2", "3" };
        D3D_SHADER_MACRO mac[3] = { { NULL, NULL }, { NULL, NULL }, { NULL, NULL } };
        int m = 0;
        if (kWrDefines[kind][0] != 0)
        {
            mac[m].Name = kWrDefines[kind];
            mac[m++].Definition = "1";
        }
        if (kWallReliefPs[kind].mode > 0)   // amendment 5: the layered march (rocks 1, cliffs 2); ADR-0074 roads 3
        {
            mac[m].Name = "WR_MODE";
            mac[m++].Definition = kModes[kWallReliefPs[kind].mode];
        }
        char name[64];
        _snprintf_s(name, sizeof(name), _TRUNCATE, "wall_relief_%016llx.hlsl", (unsigned long long)kWallReliefPs[kind].hash);
        ID3DBlob* code = NULL;
        ID3DBlob* err = NULL;
        if (FAILED(sc_D3DCompile(src.data(), src.size(), name, mac, NULL, "ps_main", "ps_5_0", D3DCOMPILE_OPTIMIZATION_LEVEL3, 0,
                &code, &err)) || code == NULL)
        {
            _snprintf_s(why, sizeof(why), _TRUNCATE, "compile failed: %s", err != NULL ? (const char*)err->GetBufferPointer() : "?");
        }
        else if (FAILED(dev->CreatePixelShader(code->GetBufferPointer(), code->GetBufferSize(), NULL, &ps)))
        {
            strcpy_s(why, sizeof(why), "CreatePixelShader failed");
            ps = NULL;
        }
        if (code != NULL) code->Release();
        if (err != NULL) err->Release();
    }
    free(march);
    char msg[320];
    if (ps != NULL)
    {
        _snprintf_s(msg, sizeof(msg), _TRUNCATE, "mgsvcs_core: wall relief: %s patched (%.0f ms)", kWallReliefPs[kind].name,
            (water_now() - t0) * 1000.0);
    }
    else
    {
        _snprintf_s(msg, sizeof(msg), _TRUNCATE, "mgsvcs_core: wall relief: %s not patched: %s", kWallReliefPs[kind].name, why);
    }
    log_core(msg);
    g_wrPatched[kind] = ps;
    InterlockedExchange(&g_wrPatchState[kind], ps != NULL ? 2 : -1);
    return ps;
}

// The heights pool (under the g_wrBuilding claim): the relief build's compute shaders and grid x grid slices, one per
// list entry and WR_ROCK_SLOTS after them for rock / cliff textures (amendment 5).
static int wall_relief_pool(ID3D11Device* dev)
{
    if (g_wrGpuState != 0)
    {
        return g_wrGpuState == 2;
    }
    g_wrGpuState = 1;
    UINT n = 64;
    while (n * 2 <= (UINT)g_wrGrid && n * 2 <= RELIEF_MAXN) n *= 2;
    int ok = 1;
    for (int i = 0; i < RELIEF_CS_COUNT && ok; ++i)
    {
        ID3DBlob* b = water_compile_entry("ground_relief_cs.hlsl", "cs_5_0", NULL, kReliefEntries[i]);
        ok = b != NULL && SUCCEEDED(dev->CreateComputeShader(b->GetBufferPointer(), b->GetBufferSize(), NULL, &g_wrGpu.cs[i]));
        if (b != NULL) b->Release();
    }
    ok = ok && relief_create_pool(dev, g_wrGpu, n, (UINT)(g_wrCount + WR_ROCK_SLOTS));
    char msg[160];
    _snprintf_s(msg, sizeof(msg), _TRUNCATE, "mgsvcs_core: wall relief: heights pool %s (%u x %u x %d walls + %d rocks)",
        ok ? "made" : "FAILED", n, n, g_wrCount, WR_ROCK_SLOTS);
    log_core(msg);
    g_wrGpuState = ok ? 2 : -1;
    return ok;
}

// Under the g_wrBuilding claim, on the draw's context (no wall relief lock held: the pool's creation comes back through
// our CreateTexture2D hook): the heights of the texture behind srv into pool slice `slice`, and that slice's mips. w, h:
// the texture as sampled. 0 when it cannot.
static int wall_relief_heights(ID3D11DeviceContext* ctx, ID3D11Device* dev, ID3D11ShaderResourceView* srv, UINT slice, UINT& w,
    UINT& h)
{
    ID3D11Resource* res = NULL;
    srv->GetResource(&res);
    D3D11_SHADER_RESOURCE_VIEW_DESC vd = {};
    srv->GetDesc(&vd);
    D3D11_RESOURCE_DIMENSION dim = D3D11_RESOURCE_DIMENSION_UNKNOWN;
    if (res != NULL) res->GetType(&dim);
    int ok = dim == D3D11_RESOURCE_DIMENSION_TEXTURE2D && vd.ViewDimension == D3D11_SRV_DIMENSION_TEXTURE2D && wall_relief_pool(dev) &&
        slice < g_wrGpu.slots;
    if (ok)
    {
        D3D11_TEXTURE2D_DESC d = {};
        static_cast<ID3D11Texture2D*>(res)->GetDesc(&d);
        const UINT m0 = vd.Texture2D.MostDetailedMip;   // the view's top mip is what the shader samples as mip 0
        w = (d.Width >> m0) ? (d.Width >> m0) : 1;
        h = (d.Height >> m0) ? (d.Height >> m0) : 1;
        GroundSaved sv;
        ground_save(ctx, sv);
        const ReliefParams rp = { 2.0f, 0.25f, 2.0f, 0.5f };   // slope max, cutoff, top, soft: as W2 and the emulators
        relief_build_texture(ctx, g_wrGpu, srv, w, h, wall_relief_bc(d.Format) == 1, slice, rp);
        D3D11_SHADER_RESOURCE_VIEW_DESC sd = {};
        sd.Format = DXGI_FORMAT_R16_FLOAT;
        sd.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2DARRAY;
        sd.Texture2DArray.MipLevels = (UINT)-1;
        sd.Texture2DArray.FirstArraySlice = slice;
        sd.Texture2DArray.ArraySize = 1;
        ID3D11ShaderResourceView* one = NULL;
        if (SUCCEEDED(dev->CreateShaderResourceView(g_wrGpu.tex, &sd, &one)) && one != NULL)
        {
            ctx->GenerateMips(one);   // this slice's mips only
            one->Release();
        }
        ground_restore(ctx, sv);
    }
    if (res != NULL) res->Release();
    return ok;
}

// One build at a time, one per 50 ms: 1 when this caller may build now (then wall_relief_build_done after).
static int wall_relief_build_claim(void)
{
    if (InterlockedCompareExchange(&g_wrBuilding, 1, 0) != 0)
    {
        return 0;
    }
    const ULONGLONG now = GetTickCount64();
    if (now - g_wrBuildAt < 50)
    {
        InterlockedExchange(&g_wrBuilding, 0);
        return 0;
    }
    g_wrBuildAt = now;
    return 1;
}

static void wall_relief_build_done(void)
{
    InterlockedExchange(&g_wrBuilding, 0);
}

// At a listed wall's draw, on its context: the heights of list entry idx from the draw's normal map, the slice's mips
// and the entry's constants. One build at a time, one per 50 ms; Fox's compute bindings put back.
static void wall_relief_build(ID3D11DeviceContext* ctx, int idx, ID3D11ShaderResourceView* srv)
{
    if (g_wrHState[idx] != 0 || !wall_relief_build_claim())
    {
        return;
    }
    if (g_wrHState[idx] != 0)
    {
        wall_relief_build_done();
        return;
    }
    ID3D11Device* dev = NULL;
    ctx->GetDevice(&dev);
    UINT w = 0, h = 0;
    int ok = dev != NULL && wall_relief_heights(ctx, dev, srv, (UINT)idx, w, h);
    if (ok)
    {
        const float c[8] = { 1.0f, (float)idx, g_wrList[idx].gain, (float)g_wrGpu.n, (float)h / (float)w, 0.0f, 0.0f, 0.0f };
        D3D11_BUFFER_DESC bd = {};
        bd.ByteWidth = sizeof(c);
        bd.Usage = D3D11_USAGE_IMMUTABLE;
        bd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
        D3D11_SUBRESOURCE_DATA init = { c, 0, 0 };
        ok = SUCCEEDED(dev->CreateBuffer(&bd, &init, &g_wrTexCb[idx]));
    }
    if (g_wrLog)
    {
        char msg[200];
        _snprintf_s(msg, sizeof(msg), _TRUNCATE, "mgsvcs_core: wall relief: heights %s for %s (%ux%u as sampled, slice %d)",
            ok ? "built" : "FAILED", g_wrList[idx].name, w, h, idx);
        log_core(msg);
    }
    if (ok) InterlockedIncrement(&g_wrBuilt);
    InterlockedExchange(&g_wrHState[idx], ok ? 2 : -1);
    if (dev != NULL) dev->Release();
    wall_relief_build_done();
}

// Amendment 5, at a rock / cliff draw on its context: the pool slice of one of its textures (t5, t6, t1), built here if
// it is not yet (when the one-build-per-50-ms claim allows; g_wrLock is never held across the D3D calls). -1 until built.
static int wall_relief_rock_slice(ID3D11DeviceContext* ctx, ID3D11ShaderResourceView* srv)
{
    ID3D11Resource* res = NULL;
    srv->GetResource(&res);
    if (res == NULL)
    {
        return -1;
    }
    int slice = -1, build = 0;
    AcquireSRWLockShared(&g_wrLock);
    const WallReliefRockTex* t = wall_relief_rock(res);
    if (t != NULL && t->state == 2) slice = t->slice;
    build = t == NULL || t->state == 0;
    ReleaseSRWLockShared(&g_wrLock);
    if (build && wall_relief_build_claim())
    {
        int mine = 0;
        AcquireSRWLockExclusive(&g_wrLock);
        WallReliefRockTex* e = wall_relief_rock_make(res);
        if (e != NULL && e->state == 0)
        {
            if (e->slice < 0)
            {
                if (g_wrRockFreeN > 0) e->slice = g_wrRockFree[--g_wrRockFreeN];
                else if (g_wrRockNext < WR_ROCK_SLOTS) e->slice = g_wrCount + (int)g_wrRockNext++;
            }
            if (e->slice >= 0)
            {
                e->state = 1;
                mine = e->slice + 1;
            }
            else
            {
                e->state = -1;   // the rock slices are all taken
            }
        }
        ReleaseSRWLockExclusive(&g_wrLock);
        if (mine)
        {
            ID3D11Device* dev = NULL;
            ctx->GetDevice(&dev);
            UINT w = 0, h = 0;
            const int ok = dev != NULL && wall_relief_heights(ctx, dev, srv, (UINT)(mine - 1), w, h);
            if (dev != NULL) dev->Release();
            AcquireSRWLockExclusive(&g_wrLock);
            WallReliefRockTex* again = wall_relief_rock(res);
            if (again != NULL && again->state == 1)
            {
                again->state = ok ? 2 : -1;
            }
            else if (g_wrRockFreeN < WR_ROCK_SLOTS)
            {
                g_wrRockFree[g_wrRockFreeN++] = mine - 1;   // its texture went away meanwhile
            }
            ReleaseSRWLockExclusive(&g_wrLock);
            if (ok)
            {
                InterlockedIncrement(&g_wrRockBuilt);
            }
            if (g_wrLog)
            {
                char msg[160];
                _snprintf_s(msg, sizeof(msg), _TRUNCATE, "mgsvcs_core: wall relief: rock / road heights %s (%ux%u as sampled, slice %d)",
                    ok ? "built" : "FAILED", w, h, mine - 1);
                log_core(msg);
            }
        }
        wall_relief_build_done();
    }
    res->Release();
    return slice;
}

// The cWallReliefTex buffer (b11) holding these 8 values: made once per distinct set, kept for the session.
static ID3D11Buffer* wall_relief_rock_cb(ID3D11Device* dev, const float v[8])
{
    AcquireSRWLockShared(&g_wrRockCbLock);
    for (int i = 0; i < g_wrRockCbCount; ++i)
    {
        if (memcmp(g_wrRockCbKey[i], v, sizeof(float) * 8) == 0)
        {
            ID3D11Buffer* cb = g_wrRockCb[i];
            ReleaseSRWLockShared(&g_wrRockCbLock);
            return cb;
        }
    }
    const int full = g_wrRockCbCount >= WR_ROCK_CBS;
    ReleaseSRWLockShared(&g_wrRockCbLock);
    if (full)
    {
        return NULL;
    }
    D3D11_BUFFER_DESC bd = {};
    bd.ByteWidth = sizeof(float) * 8;
    bd.Usage = D3D11_USAGE_IMMUTABLE;
    bd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    D3D11_SUBRESOURCE_DATA init = { v, 0, 0 };
    ID3D11Buffer* nb = NULL;
    if (FAILED(dev->CreateBuffer(&bd, &init, &nb)) || nb == NULL)
    {
        return NULL;
    }
    AcquireSRWLockExclusive(&g_wrRockCbLock);
    for (int i = 0; i < g_wrRockCbCount; ++i)   // made by another thread meanwhile
    {
        if (memcmp(g_wrRockCbKey[i], v, sizeof(float) * 8) == 0)
        {
            ID3D11Buffer* cb = g_wrRockCb[i];
            ReleaseSRWLockExclusive(&g_wrRockCbLock);
            nb->Release();
            return cb;
        }
    }
    ID3D11Buffer* cb = NULL;
    if (g_wrRockCbCount < WR_ROCK_CBS)
    {
        memcpy(g_wrRockCbKey[g_wrRockCbCount], v, sizeof(float) * 8);
        g_wrRockCb[g_wrRockCbCount++] = nb;
        cb = nb;
    }
    ReleaseSRWLockExclusive(&g_wrRockCbLock);
    if (cb == NULL) nb->Release();
    return cb;
}

// The frame's constants (b12) for a draw on ctx: Fox's projection refreshed from the draw's VS scene constants (at most
// every 50 ms), a new immutable buffer when anything changed (field of view, viewport, settings). NULL while Fox's
// projection is not known.
static ID3D11Buffer* wall_relief_frame_cb(ID3D11DeviceContext* ctx)
{
    const ULONGLONG now = GetTickCount64();
    if (now - g_wrProjAt >= 50)
    {
        ID3D11Buffer* scene = NULL;
        UINT first = 0, num = 0;
        ID3D11DeviceContext1* c1 = NULL;
        if (SUCCEEDED(ctx->QueryInterface(__uuidof(ID3D11DeviceContext1), (void**)&c1)) && c1 != NULL)
        {
            c1->VSGetConstantBuffers1(2, 1, &scene, &first, &num);
            c1->Release();
        }
        else
        {
            ctx->VSGetConstantBuffers(2, 1, &scene);
        }
        float r[kSceneCbBytes / 4];
        if (scene != NULL && first == 0 && (load_scene_upload(ctx, scene, r) || load_scene_upload_any(scene, r)) && r[88] > 0.0f &&
            r[89] > 0.0f)
        {
            AcquireSRWLockExclusive(&g_wrFrameLock);
            g_wrProj[0] = r[84];
            g_wrProj[1] = r[85];
            g_wrProj[2] = r[88];
            g_wrProj[3] = r[89];
            g_wrProjAt = now;
            ReleaseSRWLockExclusive(&g_wrFrameLock);
        }
        if (scene != NULL) scene->Release();
    }
    AcquireSRWLockExclusive(&g_wrFrameLock);
    if (g_wrProj[2] > 0.0f)
    {
        // wrf3 (amendments 5, 7), rocks / cliffs only: x the deepest carve (m); the crevice shading's strength (0 = off),
        // half-dark depth (m) and neighbourhood (height mips)
        const float v[16] = { 1.0f, g_wrStrength, (float)g_wrSteps, g_wrSideMax, g_wrProj[0], g_wrProj[1], 1.0f / g_wrProj[2],
            1.0f / g_wrProj[3], g_wrNear, g_wrFar, g_wrDeepest, g_wrLodGone, g_wrRockCap, g_wrRockCavity ? g_wrCavStrength : 0.0f,
            g_wrCavDepth, g_wrCavBlur };
        if (g_wrFrameCb == NULL || memcmp(v, g_wrFrameVals, sizeof(v)) != 0)
        {
            ID3D11Device* dev = NULL;
            ctx->GetDevice(&dev);
            D3D11_BUFFER_DESC bd = {};
            bd.ByteWidth = sizeof(v);
            bd.Usage = D3D11_USAGE_IMMUTABLE;
            bd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
            D3D11_SUBRESOURCE_DATA init = { v, 0, 0 };
            ID3D11Buffer* nb = NULL;
            if (dev != NULL && SUCCEEDED(dev->CreateBuffer(&bd, &init, &nb)) && nb != NULL)
            {
                // the buffer from WR_FRAME_RING changes ago is let go (command lists that still use it hold it)
                if (g_wrFrameRing[g_wrFrameNext] != NULL) g_wrFrameRing[g_wrFrameNext]->Release();
                g_wrFrameRing[g_wrFrameNext] = nb;
                g_wrFrameNext = (g_wrFrameNext + 1) % WR_FRAME_RING;
                g_wrFrameCb = nb;
                memcpy(g_wrFrameVals, v, sizeof(v));
            }
            if (dev != NULL) dev->Release();
        }
    }
    ID3D11Buffer* cb = g_wrProj[2] > 0.0f ? g_wrFrameCb : NULL;
    if (cb != NULL) cb->AddRef();
    ReleaseSRWLockExclusive(&g_wrFrameLock);
    return cb;
}

static int wall_relief_bind(ID3D11DeviceContext* ctx, int kind, ID3D11Buffer* tcb, WallReliefSaved& s);

// Before Fox's draw of a wall whose normal map (srv, texture tex) is listed: its heights built if they are not yet, then
// the patched shader and the relief's bindings in place of Fox's (saved in s, put back by wall_relief_after_draw).
static void wall_relief_swap(ID3D11DeviceContext* ctx, int kind, ID3D11ShaderResourceView* srv, void* tex, WallReliefSaved& s)
{
    const int idx = wall_relief_lookup(tex);
    if (idx < 0 || idx >= g_wrCount || g_origPSSet == NULL)
    {
        return;
    }
    if (g_wrHState[idx] == 0)
    {
        wall_relief_build(ctx, idx, srv);
    }
    if (g_wrHState[idx] != 2 || g_wrTexCb[idx] == NULL)
    {
        return;
    }
    if (wall_relief_bind(ctx, kind, g_wrTexCb[idx], s))
    {
        InterlockedIncrement(&g_wrSwaps);
    }
}

// Amendment 5, before Fox's draw of an Afghan rock / cliff: the heights of its detail maps (t5, cliffs t6) and main
// normal map (t1) built if they are not yet, then the patched shader with their slices in b11.
static void wall_relief_swap_rock(ID3D11DeviceContext* ctx, int kind, WallReliefSaved& s)
{
    if (g_origPSSet == NULL)
    {
        return;
    }
    const int mode = kWallReliefPs[kind].mode;
    ID3D11ShaderResourceView* v[3] = { NULL, NULL, NULL };   // t5, t6, t1
    ctx->PSGetShaderResources(5, 1, &v[0]);
    if (mode == 2) ctx->PSGetShaderResources(6, 1, &v[1]);
    if (g_wrRockMain > 0.0f) ctx->PSGetShaderResources(1, 1, &v[2]);
    int sl[3] = { -1, -1, -1 };
    for (int k = 0; k < 3; ++k)
    {
        if (v[k] != NULL) sl[k] = wall_relief_rock_slice(ctx, v[k]);
    }
    // every texture it has, built (a missing t6 or main map only leaves its part out)
    const int ready = sl[0] >= 0 && (v[1] == NULL || sl[1] >= 0) && (v[2] == NULL || sl[2] >= 0);
    for (int k = 0; k < 3; ++k)
    {
        if (v[k] != NULL) v[k]->Release();
    }
    if (!ready || g_wrGpuState != 2)
    {
        return;
    }
    // strength 0 = no march (crevice shading alone)
    const float c[8] = { 1.0f, (float)sl[0], g_wrRockVisual ? g_wrRockStrength : 0.0f, (float)g_wrGpu.n, sl[1] >= 0 ? (float)sl[1] : 0.0f,
        sl[1] >= 0 ? 1.0f : 0.0f, sl[2] >= 0 ? (float)sl[2] : 0.0f, sl[2] >= 0 ? g_wrRockMain : 0.0f };
    ID3D11Device* dev = NULL;
    ctx->GetDevice(&dev);
    ID3D11Buffer* tcb = dev != NULL ? wall_relief_rock_cb(dev, c) : NULL;
    if (dev != NULL) dev->Release();
    if (tcb != NULL && wall_relief_bind(ctx, kind, tcb, s))
    {
        InterlockedIncrement(&g_wrRockSwaps);
    }
}

// ADR-0074, before Fox's draw of a road decal: its normal map's (t1) heights built if they are not yet (the rocks'
// per-texture slices), then the patched shader; b11 as the walls' with aspect 1 (march mode 3 measures v's stretch).
static void wall_relief_swap_road(ID3D11DeviceContext* ctx, int kind, WallReliefSaved& s)
{
    if (g_origPSSet == NULL)
    {
        return;
    }
    ID3D11ShaderResourceView* v = NULL;
    ctx->PSGetShaderResources(1, 1, &v);
    const int sl = v != NULL ? wall_relief_rock_slice(ctx, v) : -1;
    if (v != NULL) v->Release();
    if (sl < 0 || g_wrGpuState != 2)
    {
        return;
    }
    const float c[8] = { 1.0f, (float)sl, g_wrRoadStrength * g_gReliefStrength, (float)g_wrGpu.n, 1.0f, 0.0f, 0.0f, 0.0f };
    ID3D11Device* dev = NULL;
    ctx->GetDevice(&dev);
    ID3D11Buffer* tcb = dev != NULL ? wall_relief_rock_cb(dev, c) : NULL;
    if (dev != NULL) dev->Release();
    if (tcb != NULL && wall_relief_bind(ctx, kind, tcb, s))
    {
        InterlockedIncrement(&g_wrRoadSwaps);
    }
}

// The patched shader of `kind` and the relief's bindings (b11 = tcb, b12 the frame's, t13 / s13 the heights) in place of
// Fox's for this draw; Fox's saved in s for wall_relief_after_draw. 0 when the shader or Fox's projection is not ready.
static int wall_relief_bind(ID3D11DeviceContext* ctx, int kind, ID3D11Buffer* tcb, WallReliefSaved& s)
{
    ID3D11Device* dev = NULL;
    ctx->GetDevice(&dev);
    ID3D11PixelShader* ps = dev != NULL ? wall_relief_patched(dev, kind) : NULL;
    if (dev != NULL) dev->Release();
    if (ps == NULL)
    {
        return 0;
    }
    ID3D11Buffer* fcb = wall_relief_frame_cb(ctx);
    if (fcb == NULL)
    {
        InterlockedIncrement(&g_wrNoProj);
        return 0;
    }
    ctx->PSGetShader(&s.ps, NULL, NULL);   // Fox's model shaders use no class instances
    ID3D11DeviceContext1* c1 = NULL;
    if (SUCCEEDED(ctx->QueryInterface(__uuidof(ID3D11DeviceContext1), (void**)&c1)) && c1 != NULL)
    {
        c1->PSGetConstantBuffers1(11, 2, s.cb, s.first, s.num);
        c1->Release();
    }
    else
    {
        ctx->PSGetConstantBuffers(11, 2, s.cb);
    }
    ctx->PSGetShaderResources(13, 1, &s.srv);
    ctx->PSGetSamplers(13, 1, &s.smp);
    g_origPSSet(ctx, ps, NULL, 0);   // past the hook: t_lastPs stays Fox's for the rest of this draw's hooks
    ID3D11Buffer* cbs[2] = { tcb, fcb };
    ctx->PSSetConstantBuffers(11, 2, cbs);
    ctx->PSSetShaderResources(13, 1, &g_wrGpu.texS);
    ctx->PSSetSamplers(13, 1, &g_wrGpu.smp);
    fcb->Release();   // bound: the context holds it
    s.on = 1;
    return 1;
}

// After Fox's draw (WallReliefScope): Fox's shader and the bindings the relief took put back.
static void wall_relief_after_draw(ID3D11DeviceContext* ctx, WallReliefSaved& s)
{
    g_origPSSet(ctx, s.ps, NULL, 0);
    ID3D11DeviceContext1* c1 = NULL;
    if (SUCCEEDED(ctx->QueryInterface(__uuidof(ID3D11DeviceContext1), (void**)&c1)) && c1 != NULL)
    {
        for (int i = 0; i < 2; ++i)
        {
            // a NULL buffer comes back with count 0, which SetConstantBuffers1 rejects: plain NULL then
            if (s.cb[i] != NULL) c1->PSSetConstantBuffers1(11 + i, 1, &s.cb[i], &s.first[i], &s.num[i]);
            else ctx->PSSetConstantBuffers(11 + i, 1, &s.cb[i]);
        }
        c1->Release();
    }
    else
    {
        ctx->PSSetConstantBuffers(11, 2, s.cb);
    }
    ctx->PSSetShaderResources(13, 1, &s.srv);
    ctx->PSSetSamplers(13, 1, &s.smp);
    if (s.ps != NULL) s.ps->Release();
    for (int i = 0; i < 2; ++i)
    {
        if (s.cb[i] != NULL) s.cb[i]->Release();
    }
    if (s.srv != NULL) s.srv->Release();
    if (s.smp != NULL) s.smp->Release();
    memset(&s, 0, sizeof(s));
}
#else
static void wall_relief_after_draw(ID3D11DeviceContext*, WallReliefSaved& s)
{
    s.on = 0;
}
#endif   // WR_NO_MARCH

// From the draw hooks (WallReliefScope), before Fox's draw: at a Blinn-family draw, its normal maps (t1, and t3 for
// subnorm) are looked up and, when unknown or due a second look, read back (W1b); with the relief on and t1 listed,
// the patched shader takes the draw (W4).
static void wall_relief_after_execute(ID3D11DeviceContext* ctx);

// The log's summary every 30 s, from whichever thread gets there first (the draw hooks and the read-back step).
static volatile LONG g_wrLogging = 0;
static void wall_relief_summary(void)
{
    const ULONGLONG now = GetTickCount64();
    if (!g_wrLog || now - g_wrLogT <= 30000 ||
        !(g_wrFamDraws[0] | g_wrFamDraws[1] | g_wrFamDraws[2] | g_wrFamDraws[3] | g_wrFamDraws[4] | g_wrFamDraws[5]) ||
        InterlockedCompareExchange(&g_wrLogging, 1, 0) != 0)
    {
        return;
    }
    if (now - g_wrLogT > 30000)
    {
        g_wrLogT = now;
        int waiting = 0;   // read-backs copied but not yet read (stuck when the read-back step never runs)
        for (int i = 0; i < WR_RB; ++i) waiting += g_wrRb[i].state != 0;
        char msg[560];
        _snprintf_s(msg, sizeof(msg), _TRUNCATE, "mgsvcs_core: wall relief: draws blin %ld, subnorm %ld, decal %ld | normal maps "
            "checked %ld, listed found %ld, read-backs waiting %d | compressed textures created with data %ld, without %ld | "
            "relief %s: heights built %ld, draws with the march %ld, skipped for no projection %ld | rocks %s, crevices %s: draws "
            "rocks %ld, cliffs %ld, heights built %ld, draws patched %ld | roads %s: draws %ld, patched %ld", (long)g_wrFamDraws[0],
            (long)g_wrFamDraws[1],
            (long)g_wrFamDraws[2], (long)g_wrChecked, (long)g_wrHits, waiting, (long)g_wrWithData, (long)g_wrWithoutData,
            g_wrVisual ? "on" : "off", (long)g_wrBuilt, (long)g_wrSwaps, (long)g_wrNoProj, g_wrRockVisual ? "on" : "off",
            g_wrRockCavity ? "on" : "off", (long)g_wrFamDraws[3], (long)g_wrFamDraws[4], (long)g_wrRockBuilt, (long)g_wrRockSwaps,
            g_wrRoadVisual && g_gRelief != 0 ? "on" : "off", (long)g_wrFamDraws[5], (long)g_wrRoadSwaps);
        log_core(msg);
    }
    InterlockedExchange(&g_wrLogging, 0);
}

// The read-backs of the wall recognition and of the ground relief (fingerprints, sigmas) are mapped on the immediate
// context after Fox's command lists (HookExecuteCommandList). Under the lighting add-on (ADR-0070 companion mode) that
// point is never reached on the immediate context (2026-10-28: no wall recognised and the ground's lift statistics never
// arrived since the switch), so they are also tried at Fox's own draws on the immediate context, once per 16 ms.
static void wall_relief_immediate_tick(ID3D11DeviceContext* ctx)
{
    static ULONGLONG s_last = 0;   // the immediate context: one thread
    const ULONGLONG now = GetTickCount64();
    if (now - s_last < 16 || ctx->GetType() != D3D11_DEVICE_CONTEXT_IMMEDIATE)
    {
        return;
    }
    s_last = now;
    static int s_logged = 0;
    if (!s_logged)
    {
        s_logged = 1;
        log_core("mgsvcs_core: wall relief: read-backs also run at Fox's immediate-context draws (every 16 ms)");
    }
#ifndef WR_NO_MARCH
    ground_after_execute(ctx);
#endif
    wall_relief_after_execute(ctx);
}

static void wall_relief_note_draw(ID3D11DeviceContext* ctx, WallReliefSaved& sv)
{
    if (ctx == NULL)
    {
        return;
    }
    wall_relief_immediate_tick(ctx);
    wall_relief_summary();
    if (!g_wrEnable || t_lastPsCtx != ctx || t_lastPs == NULL || g_wrPsCount == 0)
    {
        return;
    }
    int kind = -1;
    const LONG n = g_wrPsCount < WR_PS_MAX ? g_wrPsCount : WR_PS_MAX;
    for (LONG i = 0; i < n && kind < 0; ++i)
    {
        if (g_wrPs[i] == t_lastPs) kind = g_wrPsKind[i];
    }
    if (kind < 0)
    {
        return;
    }
    const int fam = kWallReliefPs[kind].fam;
    if (kWallReliefPs[kind].mode == 3)   // ADR-0074: a road, no list and no recognition
    {
        InterlockedIncrement(&g_wrFamDraws[fam]);
#ifndef WR_NO_MARCH
        if (g_wrRoadVisual && g_gRelief != 0 && !menu_all_off_now())   // with 3D Terrain (amendment 1)
        {
            wall_relief_swap_road(ctx, kind, sv);
        }
#endif
        return;
    }
    if (kWallReliefPs[kind].mode > 0)   // amendment 5: an Afghan rock / cliff, no list and no recognition
    {
        InterlockedIncrement(&g_wrFamDraws[fam]);
#ifndef WR_NO_MARCH
        if ((g_wrRockVisual || g_wrRockCavity) && !menu_all_off_now())   // not live switches (companion mode keeps them)
        {
            wall_relief_swap_rock(ctx, kind, sv);
        }
#endif
        return;
    }
    if (!wall_relief_ready())
    {
        return;
    }
    InterlockedIncrement(&g_wrFamDraws[fam]);
    ID3D11ShaderResourceView* nrmSrv = NULL;   // t1, for W4
    void* nrmTex = NULL;
    for (int slotNo = 0; slotNo < (fam == 1 ? 2 : 1); ++slotNo)
    {
        ID3D11ShaderResourceView* srv = NULL;
        ctx->PSGetShaderResources(slotNo == 0 ? 1 : 3, 1, &srv);
        if (srv == NULL)
        {
            continue;
        }
        ID3D11Resource* res = NULL;
        srv->GetResource(&res);
        if (slotNo == 0 && res != NULL)
        {
            nrmSrv = srv;   // keeps this reference
            nrmTex = res;   // a key only
        }
        else
        {
            srv->Release();
        }
        if (res == NULL)
        {
            continue;
        }
        D3D11_RESOURCE_DIMENSION dim = D3D11_RESOURCE_DIMENSION_UNKNOWN;
        res->GetType(&dim);
        if (dim == D3D11_RESOURCE_DIMENSION_TEXTURE2D)
        {
            ID3D11Texture2D* tex = static_cast<ID3D11Texture2D*>(res);
            AcquireSRWLockShared(&g_wrLock);
            const WallReliefSlot* s = wall_relief_slot(tex);
            const int need = s == NULL || (s->state == WR_NOT && s->retryAt != 0 && GetTickCount64() >= s->retryAt);
            ReleaseSRWLockShared(&g_wrLock);
            if (need)
            {
                AcquireSRWLockExclusive(&g_wrLock);
                s = wall_relief_slot(tex);
                if (s == NULL || (s->state == WR_NOT && s->retryAt != 0 && GetTickCount64() >= s->retryAt))
                {
                    wall_relief_request(ctx, tex, fam);
                }
                ReleaseSRWLockExclusive(&g_wrLock);
            }
        }
        res->Release();
    }
    if (nrmSrv != NULL)
    {
#ifndef WR_NO_MARCH
        if (g_wrVisual)
        {
            wall_relief_swap(ctx, kind, nrmSrv, nrmTex, sv);
        }
#else
        (void)nrmTex;
        (void)sv;
#endif
        nrmSrv->Release();
    }
}

// From HookExecuteCommandList (immediate context): due read-backs mapped and fingerprinted; a summary every 30 s.
static void wall_relief_after_execute(ID3D11DeviceContext* ctx)
{
    if (!g_wrEnable || ctx == NULL || ctx->GetType() != D3D11_DEVICE_CONTEXT_IMMEDIATE)
    {
        return;
    }
    const ULONGLONG now = GetTickCount64();
    static const char* const kFam[3] = { "blin", "subnorm", "decal" };
    for (int i = 0; i < WR_RB; ++i)
    {
        WallReliefReadback& r = g_wrRb[i];
        if (r.state != 1 || now < r.due || InterlockedCompareExchange(&r.state, 2, 1) != 1)
        {
            continue;
        }
        D3D11_MAPPED_SUBRESOURCE m = {};
        if (FAILED(ctx->Map(r.st, 0, D3D11_MAP_READ, D3D11_MAP_FLAG_DO_NOT_WAIT, &m)))
        {
            InterlockedExchange(&r.state, 1);   // still drawing: the next ExecuteCommandList tries again
            continue;
        }
        const UINT row = ((r.w + 3) / 4) * (r.fmt == DXGI_FORMAT_BC1_UNORM ? 8 : 16);
        const unsigned long long fp = wall_relief_fnv((const unsigned char*)m.pData, (r.h + 3) / 4, row, m.RowPitch);
        ctx->Unmap(r.st, 0);
        AcquireSRWLockExclusive(&g_wrLock);
        WallReliefSlot* s = wall_relief_slot(r.key);
        if (s != NULL && s->state == WR_PENDING)   // not replaced by a new texture at that address meanwhile
        {
            char where[48];
            _snprintf_s(where, sizeof(where), _TRUNCATE, "at a %s draw", kFam[r.fam]);
            wall_relief_file(r.key, fp, r.texW, r.texH, where);
        }
        ReleaseSRWLockExclusive(&g_wrLock);
        InterlockedExchange(&r.state, 0);
    }
    wall_relief_summary();
}

#ifndef WR_NO_MARCH
// Developer tools > Wall relief: the W4 switch and its tuning (not saved; the INI holds the starting values).
static void wall_relief_menu_section(void)
{
    bool on = g_wrVisual != 0;
    if (ImGui::Checkbox("Parallax on the listed walls##wr", &on))
    {
        g_wrVisual = on ? 1 : 0;
    }
    menu_help("ADR-0062 W4: the 74 brick, stone and plaster textures picked in the gallery get depth (a parallax march in "
        "Fox's own wall shader). Off = Fox's walls.");
    ImGui::SliderFloat("Strength##wr", &g_wrStrength, 0.0f, 3.0f, "%.2f");
    menu_help("1 = the depth the normal maps describe.");
    ImGui::SliderFloat("Deepest carve##wr", &g_wrDeepest, 1.0f, 12.0f, "%.1f");
    menu_help("In height-grid texels (a 1024 texture on a 256 grid: 1 = 4 texels).");
    ImGui::SliderFloat("Grazing limit##wr", &g_wrSideMax, 0.5f, 6.0f, "%.1f");
    menu_help("Lower = less smearing of the mortar when looking along a wall.");
    ImGui::SliderInt("Steps##wr", &g_wrSteps, 4, 64);
    ImGui::SliderFloat("Full up to (m)##wr", &g_wrNear, 1.0f, 100.0f, "%.0f");
    ImGui::SliderFloat("Gone at (m)##wr", &g_wrFar, 2.0f, 150.0f, "%.0f");
    if (g_wrFar < g_wrNear + 1.0f) g_wrFar = g_wrNear + 1.0f;
    ImGui::Text("Heights built %ld | draws with the march %ld | no projection %ld", (long)g_wrBuilt, (long)g_wrSwaps, (long)g_wrNoProj);
    ImGui::SeparatorText("Afghan rocks and cliffs (amendment 5, WIP)");
    bool rock = g_wrRockVisual != 0;
    if (ImGui::Checkbox("Parallax on rocks and cliffs##wrr", &rock))
    {
        g_wrRockVisual = rock ? 1 : 0;
    }
    menu_help("Fox's layered rock (field boulders) and cliff (hills) shaders in Afghanistan: the march over their tiling detail "
        "normal maps and, weighted below, the main normal map's big shapes. Africa's rocks are not covered yet. Shares the "
        "steps, grazing limit and distances above.");
    ImGui::SliderFloat("Strength##wrr", &g_wrRockStrength, 0.0f, 3.0f, "%.2f");
    ImGui::SliderFloat("Main map weight##wrr", &g_wrRockMain, 0.0f, 2.0f, "%.2f");
    menu_help("0 = only the fine detail maps (grain, little visible change). 1 = the rock's slabs and cracks too.");
    float capCm = g_wrRockCap * 100.0f;
    if (ImGui::SliderFloat("Deepest carve (cm)##wrr", &capCm, 1.0f, 20.0f, "%.1f"))
    {
        g_wrRockCap = capCm * 0.01f;
    }
    menu_help("Deeper smears: a parallax march cannot show more than a few cm (offline: 3-8 cm clean, uncapped ~1 m smeared).");
    bool cav = g_wrRockCavity != 0;
    if (ImGui::Checkbox("Crevice shading on rocks and cliffs (archived 2026-10-28)##wrc", &cav))
    {
        g_wrRockCavity = cav ? 1 : 0;
    }
    menu_help("ARCHIVED (human: \"Crevice shading is not the answer, you can remove it\"); kept off, here only. Amendment 7: "
        "the rocks' colour darker where the same heights lie below their neighbourhood (cracks, gullies, gaps between "
        "slabs). Reads at any distance (out to twice 'Gone at'); works with the parallax off.");
    ImGui::SliderFloat("Crevice strength##wrc", &g_wrCavStrength, 0.0f, 1.0f, "%.2f");
    float cavCm = g_wrCavDepth * 100.0f;
    if (ImGui::SliderFloat("Half dark at (cm below)##wrc", &cavCm, 0.5f, 10.0f, "%.1f"))
    {
        g_wrCavDepth = cavCm * 0.01f;
    }
    ImGui::SliderFloat("Neighbourhood (height mips)##wrc", &g_wrCavBlur, 0.5f, 3.0f, "%.1f");
    menu_help("Wider = broad dips darken too (offline: 2.5 gave blotches on cliffs; 1-1.5 follows the cracks).");
    ImGui::Text("Rock heights built %ld | rock / cliff draws patched %ld", (long)g_wrRockBuilt, (long)g_wrRockSwaps);
    ImGui::SeparatorText("Roads and tracks (ADR-0074, WIP)");
    bool road = g_wrRoadVisual != 0;
    if (ImGui::Checkbox("Parallax on roads (while 3D Terrain is on)##wrd", &road))
    {
        g_wrRoadVisual = road ? 1 : 0;
    }
    menu_help("Fox's road decals (dirt roads, tyre tracks, paths) laid over the ground: the march over their own normal map. "
        "The ground detail stays flat under them; this gives them their own stones and ruts. Part of WORLD > 3D Terrain (on "
        "with it, either technique, at its Intensity); this box only turns roads off. Shares the steps, grazing limit, "
        "distances above and the rocks' deepest carve. The orthogonal road variant is not patched yet (unverified).");
    ImGui::SliderFloat("Strength (x 3D Terrain's)##wrd", &g_wrRoadStrength, 0.0f, 3.0f, "%.2f");
    ImGui::Text("Road draws %ld | patched %ld", (long)g_wrFamDraws[5], (long)g_wrRoadSwaps);
}
#endif   // WR_NO_MARCH
