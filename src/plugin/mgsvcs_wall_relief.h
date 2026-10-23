// Wall relief (ADR-0062): parallax on Fox's brick, stone and plaster walls. The textures were picked by the human from
// a scan of the game's own normal maps (analysis/surface_relief_scan.md) and are recognised in game by a fingerprint:
// FNV-1a 64 of the raw blocks of the texture's mip 16 texels wide, which the game uploads unchanged from the file
// (VERIFIED, tools/rdc_tex_fingerprints.py on 4wd_night: 51 of 319 frame textures matched the unpacked files, also
// where the game holds a texture at half or a quarter of its file size).
// W1 (this file so far): the list (mgsvcs_wall_relief.txt, tools/tex_fingerprints.py --allowlist) and the recognition
// at texture creation (HookCreateTexture2D), with a log line per recognised name and the counts of compressed textures
// created with and without their data (without = the GPU read-back path will be needed).
#pragma once

static int g_wrEnable = 1;   // [wall_relief] enable: W1 recognises and logs only (no visual change)
static int g_wrLog = 1;      // [wall_relief] log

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

// Listed textures alive, keyed by the texture object: open addressing, linear probing. A creation at an address the
// table holds overwrites the entry (Fox released the old texture), so stale entries cannot outlive a new texture.
#define WR_SLOTS 1024
struct WallReliefSlot
{
    void* key;   // NULL = empty
    int idx;     // list index, -1 = tombstone (the address now holds another texture)
};
static WallReliefSlot g_wrTab[WR_SLOTS];
static SRWLOCK g_wrLock = SRWLOCK_INIT;
static volatile LONG g_wrWithData = 0;      // BC1 / BC3 shader textures created with their data
static volatile LONG g_wrWithoutData = 0;   // ... without (filled later: needs the GPU path)
static volatile LONG g_wrHits = 0;
static unsigned char g_wrNamed[WR_LIST_MAX];   // logged once per list entry

static void wall_relief_ini_line(const char* line, const char* val)
{
    if (strstr(line, "enable")) g_wrEnable = atoi(val) != 0;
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

// Under g_wrLock (exclusive): the entry for key set to idx (-1: forget it). A full table drops the newest.
static void wall_relief_set(void* key, int idx)
{
    unsigned b = wall_relief_bucket(key);
    int free = -1;
    for (unsigned n = 0; n < WR_SLOTS; ++n)
    {
        WallReliefSlot& s = g_wrTab[(b + n) & (WR_SLOTS - 1)];
        if (s.key == key)
        {
            s.idx = idx;
            return;
        }
        if (s.key == NULL)
        {
            if (idx < 0) return;   // nothing to forget
            WallReliefSlot& t = free >= 0 ? g_wrTab[free] : s;
            t.key = key;
            t.idx = idx;
            return;
        }
        if (s.idx < 0 && free < 0) free = (int)((b + n) & (WR_SLOTS - 1));
    }
    if (free >= 0 && idx >= 0)
    {
        g_wrTab[free].key = key;
        g_wrTab[free].idx = idx;
    }
}

// The list index of a texture object, or -1 (for the draw-time swap, W4).
static int wall_relief_lookup(const void* key)
{
    if (key == NULL) return -1;
    AcquireSRWLockShared(&g_wrLock);
    int idx = -1;
    unsigned b = wall_relief_bucket(key);
    for (unsigned n = 0; n < WR_SLOTS; ++n)
    {
        const WallReliefSlot& s = g_wrTab[(b + n) & (WR_SLOTS - 1)];
        if (s.key == key)
        {
            idx = s.idx;
            break;
        }
        if (s.key == NULL) break;
    }
    ReleaseSRWLockShared(&g_wrLock);
    return idx;
}

// From HookCreateTexture2D after a successful creation (any texture: one at a listed texture's old address replaces it).
static void wall_relief_on_create(const D3D11_TEXTURE2D_DESC* d, const D3D11_SUBRESOURCE_DATA* init, ID3D11Texture2D* tex)
{
    if (!g_wrEnable || d == NULL || tex == NULL)
    {
        return;
    }
    if (g_wrLoaded == 0)
    {
        AcquireSRWLockExclusive(&g_wrLock);
        if (g_wrLoaded == 0) wall_relief_load();
        ReleaseSRWLockExclusive(&g_wrLock);
    }
    const DXGI_FORMAT f = d->Format;
    const int bc1 = f == DXGI_FORMAT_BC1_UNORM || f == DXGI_FORMAT_BC1_UNORM_SRGB || f == DXGI_FORMAT_BC1_TYPELESS;
    const int bc3 = f == DXGI_FORMAT_BC3_UNORM || f == DXGI_FORMAT_BC3_UNORM_SRGB || f == DXGI_FORMAT_BC3_TYPELESS;
    int idx = -1;
    if ((bc1 || bc3) && (d->BindFlags & D3D11_BIND_SHADER_RESOURCE) && d->ArraySize == 1 && d->Width >= 64)
    {
        UINT mips = d->MipLevels ? d->MipLevels : 1;
        UINT mip = 0;
        while (mip + 1 < mips && (d->Width >> mip) > 16) ++mip;
        if (init == NULL || init[mip].pSysMem == NULL)
        {
            LONG n = InterlockedIncrement(&g_wrWithoutData);
            if (g_wrLog && (n == 1 || n % 500 == 0))
            {
                char msg[200];
                _snprintf_s(msg, sizeof(msg), _TRUNCATE, "mgsvcs_core: wall relief: %ld compressed textures created without their "
                    "data so far (e.g. %ux%u, %u mips): those need the GPU read-back path", (long)n, d->Width, d->Height, mips);
                log_core(msg);
            }
        }
        else if (g_wrLoaded == 1)
        {
            InterlockedIncrement(&g_wrWithData);
            const UINT w = (d->Width >> mip) ? (d->Width >> mip) : 1, h = (d->Height >> mip) ? (d->Height >> mip) : 1;
            const UINT bw = (w + 3) / 4, bh = (h + 3) / 4, row = bw * (bc1 ? 8 : 16);
            const UINT pitch = init[mip].SysMemPitch ? init[mip].SysMemPitch : row;
            unsigned long long fp = 14695981039346656037ull;
            for (UINT y = 0; y < bh; ++y)
            {
                const unsigned char* p = (const unsigned char*)init[mip].pSysMem + (size_t)y * pitch;
                for (UINT x = 0; x < row; ++x)
                {
                    fp ^= p[x];
                    fp *= 1099511628211ull;
                }
            }
            idx = wall_relief_find(fp);
            if (idx >= 0)
            {
                LONG hits = InterlockedIncrement(&g_wrHits);
                if (g_wrLog && !g_wrNamed[idx])
                {
                    g_wrNamed[idx] = 1;
                    char msg[240];
                    _snprintf_s(msg, sizeof(msg), _TRUNCATE, "mgsvcs_core: wall relief: recognised %s (%ux%u, %u mips) | compressed "
                        "textures created with data %ld, without %ld; listed textures created %ld", g_wrList[idx].name, d->Width,
                        d->Height, mips, (long)g_wrWithData, (long)g_wrWithoutData, (long)hits);
                    log_core(msg);
                }
            }
        }
    }
    AcquireSRWLockExclusive(&g_wrLock);
    wall_relief_set(tex, idx);
    ReleaseSRWLockExclusive(&g_wrLock);
}
