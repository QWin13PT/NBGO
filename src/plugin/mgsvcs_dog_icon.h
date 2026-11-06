// Ridgeback side project: the Ridgeback's own HUD icon at the "pet the dog" prompt (included at the end of mgsvcs_dog.h).
//
// The prompt draws a 6-index quad sampling the top-right cell of hud_acticon_icon_13_alp (D-Dog's wolf + a heart;
// analysis/ridgeback_recon.md "HUD icon"). While Buddy dog = RIDGEBACK:
//   find:  every 6-index draw whose PS t0 is a square 64 / 128 / 256 BC3 texture queues it for a read-back; the read-back
//          never waits for the GPU (one job at a time, mapped when ready), and compares the texture's 64 px level with
//          the game file's coarse alpha (mgsvcs_dog_icon_match.h)
//   build: our 256 x 256 copy is made from the sharpest level of the sheet that is really there, with our dog cell
//          (tools/ridgeback_icon.py) over the wolf, mips included; made again when a sharper level shows up
//   draw:  a 6-index draw with a recognised sheet at t0 gets our copy; with D-DOG the game's sheet is drawn as it is
//
// 2026-11-06, why it looks this way (the wolf kept coming back in some runs): the game streams this sheet in stages -
// 64 px and below (.1.ftexs), 128 (.2), 256 (.3) - so at the prompt's first draw the texture can be a 64 px one, or have
// empty upper levels. The old search looked at 128 / 256 only, read the top level only and never looked at a texture
// twice. So now: the 64 px level recognises the sheet (wolf sheet 9, the 13 others 250+), every texture drawn is read
// again (the first 5 times 1 s apart, then every 15 s: a texture's content can change), and a kept sheet that stopped
// matching is dropped. [ridgeback] icon = 0 turns it off. Nothing in the game's files changes.
// Offline test: tests\emu\run_dog_icon_search_emu.bat

#include "mgsvcs_dog_icon_match.h"
#include "mgsvcs_icon_seen.h"   // kIconSeenDog: our mark on a texture (here a DogIconMark)

#ifndef DOG_ICON_NOW
#define DOG_ICON_NOW() GetTickCount()
#endif

struct DogIconMark
{
    DWORD last;     // last time it was queued
    DWORD checks;   // times it was queued
};

struct DogIconJob
{
    ID3D11Texture2D* t;    // the game's texture (our reference)
    ID3D11Texture2D* st;   // the staging copy being waited for
    int level, w;          // which level, its width
    bool build;            // false: recognising; true: looking for the sharpest level to build from
    int waits;
};

static const int kDiKeptMax = 8;
static const int kDiRecognise = 24;       // worst cell, recognising (the wolf sheet's 64 px level: 9; other sheets: 250+)
static const int kDiNearLog = 100;        // worst cell a miss is logged at
static const DWORD kDiRetryMs = 1000, kDiRecheckMs = 15000, kDiRetries = 5;
static const int kDiMaxWaits = 600;       // presents a read-back may take before it is given up

static ID3D11Texture2D* volatile g_diKept[kDiKeptMax];   // the sheets recognised, kept alive (NULL = free): address = key
static int g_diKeptNext = 0;
static ID3D11ShaderResourceView* volatile g_diOurs = NULL;   // our copy; an older one is never released (a draw can be using it)
static int g_diBuiltPx = 0;                                  // the sheet level our copy was made from
static volatile LONG g_diSwaps = 0, g_diChecked = 0, g_diFailed = 0;
static volatile LONG g_diSeen[3] = {};                       // different textures queued: 64, 128, 256 px
static int g_diBest = 999;                                   // lowest difference read since the last log line
static SRWLOCK g_diLock = SRWLOCK_INIT;                      // the queue
static SRWLOCK g_diJobLock = SRWLOCK_INIT;                   // the job and everything below
static DogIconJob g_diJob = {};
static unsigned char g_diRgba[256 * 256 * 4];                // decoded level
static unsigned char g_diUp[256 * 256 * 4];                  // our sheet, top level
static unsigned char g_diMips[256 * 256 * 4];                // mips 1.. (a w x w chain needs < w * w * 4 / 3)
static ID3D11Texture2D* g_diQueue[8];
static volatile int g_diQueueN = 0;

static bool dog_icon_is_candidate(const D3D11_TEXTURE2D_DESC& d)
{
    return (d.Width == 64 || d.Width == 128 || d.Width == 256) && d.Height == d.Width && d.ArraySize == 1 &&
           (d.Format == DXGI_FORMAT_BC3_UNORM || d.Format == DXGI_FORMAT_BC3_TYPELESS || d.Format == DXGI_FORMAT_BC3_UNORM_SRGB);
}

static bool dog_icon_active(void)
{
    return g_dogIcon && g_dogEnable && g_dogWritten == 1;   // the table says RIDGEBACK (pack installed, choice on)
}

// g_diRgba holds level w x w of the sheet (job lock held): 256 x 256, our cell over the wolf, mips, our copy
static void dog_icon_build(ID3D11Device* dev, int w, int worst)
{
    dog_icon_upscale(g_diRgba, w, g_diUp);
    dog_icon_paste(g_diUp, 256);
    D3D11_SUBRESOURCE_DATA sub[9] = {};
    unsigned char* level = g_diUp;
    unsigned char* next = g_diMips;
    int n = 0, lw = 256;
    while (n < 9)
    {
        sub[n].pSysMem = level;
        sub[n].SysMemPitch = (UINT)lw * 4;
        ++n;
        if (lw == 1)
        {
            break;
        }
        const int h = lw / 2;
        for (int y = 0; y < h; ++y)
        {
            for (int x = 0; x < h; ++x)
            {
                for (int ch = 0; ch < 4; ++ch)
                {
                    int s = level[((2 * y) * lw + 2 * x) * 4 + ch] + level[((2 * y) * lw + 2 * x + 1) * 4 + ch] +
                            level[((2 * y + 1) * lw + 2 * x) * 4 + ch] + level[((2 * y + 1) * lw + 2 * x + 1) * 4 + ch];
                    next[(y * h + x) * 4 + ch] = (unsigned char)((s + 2) / 4);
                }
            }
        }
        level = next;
        next += h * h * 4;
        lw = h;
    }
    D3D11_TEXTURE2D_DESC od = {};
    od.Width = 256;
    od.Height = 256;
    od.MipLevels = (UINT)n;
    od.ArraySize = 1;
    od.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    od.SampleDesc.Count = 1;
    od.Usage = D3D11_USAGE_IMMUTABLE;
    od.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    ID3D11Texture2D* ours = NULL;
    ID3D11ShaderResourceView* srv = NULL;
    HRESULT hr = g_origCreateTex2D != NULL ? g_origCreateTex2D(dev, &od, sub, &ours) : dev->CreateTexture2D(&od, sub, &ours);
    if (FAILED(hr) || ours == NULL || FAILED(dev->CreateShaderResourceView(ours, NULL, &srv)) || srv == NULL)
    {
        if (ours != NULL)
        {
            ours->Release();
        }
        log_core("mgsvcs_core: ridgeback icon: dog icon sheet found, but our copy could not be created");
        return;
    }
    ours->Release();   // the view keeps it
    g_diOurs = srv;
    g_diBuiltPx = w;
    char line[200];
    _snprintf_s(line, sizeof(line), _TRUNCATE,
        "mgsvcs_core: ridgeback icon: our copy made from the sheet's %d px level (worst cell difference %d) - the Ridgeback "
        "replaces the wolf at the prompt", w, worst);
    log_core(line);
}

// a draw: read this texture back soon, if it is a candidate and its turn has come
static void dog_icon_queue(ID3D11Resource* r)
{
    ID3D11Texture2D* t = NULL;
    if (r == NULL || FAILED(r->QueryInterface(__uuidof(ID3D11Texture2D), (void**)&t)) || t == NULL)
    {
        return;
    }
    D3D11_TEXTURE2D_DESC d = {};
    t->GetDesc(&d);
    if (dog_icon_is_candidate(d))
    {
        DogIconMark mk = {};
        UINT n = sizeof(mk);
        const bool marked = SUCCEEDED(t->GetPrivateData(kIconSeenDog, &n, &mk)) && n == sizeof(mk);
        const DWORD now = DOG_ICON_NOW();
        if (!marked || now - mk.last >= (mk.checks < kDiRetries ? kDiRetryMs : kDiRecheckMs))
        {
            AcquireSRWLockExclusive(&g_diLock);
            bool known = false;
            for (int i = 0; i < g_diQueueN && !known; ++i)
            {
                known = g_diQueue[i] == t;
            }
            if (!known && g_diQueueN < 8)
            {
                t->AddRef();
                g_diQueue[g_diQueueN] = t;
                g_diQueueN = g_diQueueN + 1;
                mk.last = now;
                ++mk.checks;
                t->SetPrivateData(kIconSeenDog, sizeof(mk), &mk);
                if (!marked)
                {
                    InterlockedIncrement(&g_diSeen[d.Width == 64 ? 0 : (d.Width == 128 ? 1 : 2)]);
                }
            }
            ReleaseSRWLockExclusive(&g_diLock);
        }
    }
    t->Release();
}

// job lock held: the level with width 64 (or the smallest the texture has above that)
static int dog_icon_recognise_level(const D3D11_TEXTURE2D_DESC& d)
{
    int level = 0;
    while ((d.Width >> level) > 64 && level + 1 < (int)d.MipLevels)
    {
        ++level;
    }
    return level;
}

static void dog_icon_job_end(void)
{
    if (g_diJob.st != NULL)
    {
        g_diJob.st->Release();
    }
    if (g_diJob.t != NULL)
    {
        g_diJob.t->Release();
    }
    g_diJob = DogIconJob{};
}

// job lock held: start copying a level of g_diJob.t to staging (it is read at a later step); false = job over
static bool dog_icon_job_read(ID3D11DeviceContext* ctx, ID3D11Device* dev, int level, bool build)
{
    D3D11_TEXTURE2D_DESC d = {};
    g_diJob.t->GetDesc(&d);
    D3D11_TEXTURE2D_DESC sd = d;
    sd.Width = d.Width >> level;
    sd.Height = sd.Width;
    sd.MipLevels = 1;
    sd.Usage = D3D11_USAGE_STAGING;
    sd.BindFlags = 0;
    sd.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    sd.MiscFlags = 0;
    ID3D11Texture2D* st = NULL;
    HRESULT hr = g_origCreateTex2D != NULL ? g_origCreateTex2D(dev, &sd, NULL, &st) : dev->CreateTexture2D(&sd, NULL, &st);
    if (FAILED(hr) || st == NULL)
    {
        InterlockedIncrement(&g_diFailed);
        return false;
    }
    ctx->CopySubresourceRegion(st, 0, 0, 0, 0, g_diJob.t, (UINT)level, NULL);
    g_diJob.st = st;
    g_diJob.level = level;
    g_diJob.w = (int)sd.Width;
    g_diJob.build = build;
    g_diJob.waits = 0;
    return true;
}

// job lock held: g_diRgba holds the level just read; what next. false = job over
static bool dog_icon_job_result(ID3D11DeviceContext* ctx, ID3D11Device* dev, int worst)
{
    D3D11_TEXTURE2D_DESC d = {};
    g_diJob.t->GetDesc(&d);
    if (g_diJob.build)
    {
        if (worst <= dog_icon_level_limit(g_diJob.w))
        {
            if (g_diJob.w > g_diBuiltPx)
            {
                dog_icon_build(dev, g_diJob.w, worst);
            }
            return false;
        }
        // this level is not there yet: the next one down, if it can still beat what our copy has
        return (g_diJob.w / 2) >= 64 && (g_diJob.w / 2) > g_diBuiltPx && dog_icon_job_read(ctx, dev, g_diJob.level + 1, true);
    }
    int kept = -1;
    for (int i = 0; i < kDiKeptMax && kept < 0; ++i)
    {
        kept = g_diKept[i] == g_diJob.t ? i : -1;
    }
    g_diBest = worst < g_diBest ? worst : g_diBest;
    char line[200];
    if (worst > kDiRecognise)
    {
        if (kept >= 0)
        {
            ID3D11Texture2D* gone = g_diKept[kept];
            g_diKept[kept] = NULL;
            gone->Release();
            _snprintf_s(line, sizeof(line), _TRUNCATE, "mgsvcs_core: ridgeback icon: a kept sheet changed (worst cell difference "
                "%d): dropped", worst);
            log_core(line);
        }
        else if (worst <= kDiNearLog)
        {
            static LONG nearLogged = 0;
            if (InterlockedIncrement(&nearLogged) <= 20)
            {
                _snprintf_s(line, sizeof(line), _TRUNCATE, "mgsvcs_core: ridgeback icon: a %u px texture came close (worst cell "
                    "difference %d at its %d px level): not taken", d.Width, worst, g_diJob.w);
                log_core(line);
            }
        }
        return false;
    }
    if (kept < 0)
    {
        ID3D11Texture2D* old = g_diKept[g_diKeptNext];
        g_diJob.t->AddRef();
        g_diKept[g_diKeptNext] = g_diJob.t;
        g_diKeptNext = (g_diKeptNext + 1) % kDiKeptMax;
        if (old != NULL)
        {
            old->Release();   // the oldest: if the game still draws it, the next read-back takes it back
        }
        _snprintf_s(line, sizeof(line), _TRUNCATE, "mgsvcs_core: ridgeback icon: dog icon sheet found (%u px texture, %u levels, "
            "worst cell difference %d at its %d px level)", d.Width, d.MipLevels, worst, g_diJob.w);
        log_core(line);
    }
    // a sharper copy possible? Look from this texture's top level down
    return (int)d.Width > g_diBuiltPx && dog_icon_job_read(ctx, dev, 0, true);
}

// job lock held: one step per call, never waiting for the GPU
static void dog_icon_job_step(ID3D11DeviceContext* ctx)
{
    if (g_diJob.t == NULL && g_diQueueN == 0)
    {
        return;
    }
    ID3D11Device* dev = NULL;
    ctx->GetDevice(&dev);
    if (dev == NULL)
    {
        return;
    }
    bool going = true;
    if (g_diJob.t == NULL)
    {
        AcquireSRWLockExclusive(&g_diLock);
        if (g_diQueueN > 0)
        {
            g_diQueueN = g_diQueueN - 1;
            g_diJob.t = g_diQueue[g_diQueueN];   // the newest first: the prompt on screen now
        }
        ReleaseSRWLockExclusive(&g_diLock);
        if (g_diJob.t != NULL)
        {
            D3D11_TEXTURE2D_DESC d = {};
            g_diJob.t->GetDesc(&d);
            InterlockedIncrement(&g_diChecked);
            going = dog_icon_job_read(ctx, dev, dog_icon_recognise_level(d), false);
        }
    }
    else
    {
        D3D11_MAPPED_SUBRESOURCE m = {};
        const HRESULT hr = ctx->Map(g_diJob.st, 0, D3D11_MAP_READ, D3D11_MAP_FLAG_DO_NOT_WAIT, &m);
        if (hr == DXGI_ERROR_WAS_STILL_DRAWING)
        {
            going = ++g_diJob.waits < kDiMaxWaits;
            if (!going)
            {
                InterlockedIncrement(&g_diFailed);
            }
        }
        else if (FAILED(hr) || m.pData == NULL)
        {
            InterlockedIncrement(&g_diFailed);
            going = false;
        }
        else
        {
            dog_icon_decode((const unsigned char*)m.pData, m.RowPitch, g_diJob.w, g_diRgba);
            ctx->Unmap(g_diJob.st, 0);
            g_diJob.st->Release();
            g_diJob.st = NULL;
            going = dog_icon_job_result(ctx, dev, dog_icon_sheet_diff(g_diRgba, g_diJob.w));
        }
    }
    if (!going && g_diJob.t != NULL)
    {
        dog_icon_job_end();
    }
    dev->Release();
}

// job lock held: what the search did, every 30 s while there is something new to say
static void dog_icon_stats(void)
{
    static DWORD last = 0;
    static LONG lastChecked = 0, lastSwaps = 0;
    const DWORD now = DOG_ICON_NOW();
    if (now - last < 30000 || !dog_icon_active() || (g_diChecked == lastChecked && g_diSwaps == lastSwaps))
    {
        return;
    }
    last = now;
    lastChecked = g_diChecked;
    lastSwaps = g_diSwaps;
    int kept = 0;
    for (int i = 0; i < kDiKeptMax; ++i)
    {
        kept += g_diKept[i] != NULL;
    }
    char line[220];
    _snprintf_s(line, sizeof(line), _TRUNCATE,
        "mgsvcs_core: ridgeback icon: textures seen 64/128/256 px = %ld/%ld/%ld, %ld read-backs (%ld failed), closest %d, %d "
        "sheets kept, our copy from %d px, %ld swaps", (long)g_diSeen[0], (long)g_diSeen[1], (long)g_diSeen[2], (long)g_diChecked,
        (long)g_diFailed, g_diBest, kept, g_diBuiltPx, (long)g_diSwaps);
    log_core(line);
    g_diBest = 999;
}

// called at the immediate context's frame points (companion_present under the lighting add-on)
static void dog_icon_after_blit(ID3D11DeviceContext* ctx)
{
    if (ctx == NULL || ctx->GetType() != D3D11_DEVICE_CONTEXT_IMMEDIATE || !TryAcquireSRWLockExclusive(&g_diJobLock))
    {
        return;
    }
    dog_icon_job_step(ctx);
    dog_icon_stats();
    ReleaseSRWLockExclusive(&g_diJobLock);
}

// one draw: our sheet instead of the game's while the Ridgeback is the buddy dog
struct DogIconScope
{
    ID3D11DeviceContext* ctx = NULL;
    ID3D11ShaderResourceView* old = NULL;

    DogIconScope(ID3D11DeviceContext* c, UINT count)
    {
        if (count != 6 || !dog_icon_active())
        {
            return;
        }
        ID3D11ShaderResourceView* srv = NULL;
        c->PSGetShaderResources(0, 1, &srv);
        if (srv == NULL)
        {
            return;
        }
        ID3D11Resource* r = NULL;
        srv->GetResource(&r);
        bool match = false;
        for (int i = 0; i < kDiKeptMax && r != NULL && !match; ++i)
        {
            match = r == (ID3D11Resource*)g_diKept[i];
        }
        if (r != NULL)
        {
            dog_icon_queue(r);
            r->Release();
        }
        ID3D11ShaderResourceView* ours = g_diOurs;
        if (!match || ours == NULL)
        {
            srv->Release();
            return;
        }
        ctx = c;
        old = srv;   // our reference, given back in the destructor
        c->PSSetShaderResources(0, 1, &ours);
        InterlockedIncrement(&g_diSwaps);
    }

    ~DogIconScope()
    {
        if (ctx != NULL)
        {
            ctx->PSSetShaderResources(0, 1, &old);
            old->Release();
        }
    }
};
