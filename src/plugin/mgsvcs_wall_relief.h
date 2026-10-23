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
#pragma once

static int g_wrEnable = 1;   // [wall_relief] enable: recognises and logs only so far (no visual change)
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

// The Blinn families (PS hashes from analysis/frames/rdc_family_*.txt): normal map t1, detail normal t3 (subnorm).
static const struct { uint64_t hash; int fam; const char* name; } kWallReliefPs[] = {
    { 0x216ecb4da0982682ull, 0, "fox3ddf_blin" },
    { 0x221ccccf39f95d84ull, 0, "fox3ddf_blin_clone" },
    { 0xdcf053eddda7772bull, 0, "fox3ddf_blin_nc" },
    { 0x3e68e4739c410e76ull, 1, "fox3ddf_blin_subnorm" },
    { 0x47a3710029508468ull, 1, "fox3ddf_blin_subnorm_nu" },
    { 0x25d6456f87b7799full, 1, "fox3ddf_blin_subnorm_nmu" },
    { 0xf35dbee02ba20683ull, 2, "fox3ddf_blin_decal" },
};
#define WR_PS_KINDS (sizeof(kWallReliefPs) / sizeof(kWallReliefPs[0]))
#define WR_PS_MAX 32
static ID3D11PixelShader* g_wrPs[WR_PS_MAX];   // every instance Fox creates of those shaders
static int g_wrPsKind[WR_PS_MAX];               // index into kWallReliefPs
static volatile LONG g_wrPsCount = 0;
static volatile LONG g_wrFamDraws[3] = {};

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
        return;
    }
}

// From HookCreateTexture2D after a successful creation: an address that now holds a new texture is known again only
// through this creation (its data, when Fox passes it) or a later draw.
static void wall_relief_on_create(const D3D11_TEXTURE2D_DESC* d, const D3D11_SUBRESOURCE_DATA* init, ID3D11Texture2D* tex)
{
    if (!g_wrEnable || d == NULL || tex == NULL || !wall_relief_ready())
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
            dev->CreateTexture2D(&sd, NULL, &r.st);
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

// From the draw hooks, before Fox's draw: at a Blinn-family draw, its normal maps (t1, and t3 for subnorm) are
// looked up and, when unknown or due a second look, read back.
static void wall_relief_note_draw(ID3D11DeviceContext* ctx)
{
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
    if (kind < 0 || !wall_relief_ready())
    {
        return;
    }
    const int fam = kWallReliefPs[kind].fam;
    InterlockedIncrement(&g_wrFamDraws[fam]);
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
        srv->Release();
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
    if (g_wrLog && now - g_wrLogT > 30000 && (g_wrFamDraws[0] | g_wrFamDraws[1] | g_wrFamDraws[2]))
    {
        g_wrLogT = now;
        char msg[240];
        _snprintf_s(msg, sizeof(msg), _TRUNCATE, "mgsvcs_core: wall relief: draws blin %ld, subnorm %ld, decal %ld | normal maps "
            "checked %ld, listed found %ld | compressed textures created with data %ld, without %ld", (long)g_wrFamDraws[0],
            (long)g_wrFamDraws[1], (long)g_wrFamDraws[2], (long)g_wrChecked, (long)g_wrHits, (long)g_wrWithData,
            (long)g_wrWithoutData);
        log_core(msg);
    }
}
