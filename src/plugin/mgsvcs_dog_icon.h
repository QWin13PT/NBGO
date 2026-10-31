// Ridgeback side project: the Ridgeback's own HUD icon at the "pet the dog" prompt (included at the end of mgsvcs_dog.h).
//
// The prompt draws a 6-index quad sampling the top-right cell of hud_acticon_icon_13_alp (D-Dog's wolf + a heart;
// analysis/ridgeback_recon.md "HUD icon"). Same method as the motorcycle's icon (mgsvcs_bike_icon.h), on its own data:
//   find:  while Buddy dog = RIDGEBACK, every 6-index draw whose PS t0 is a 128 / 256 BC3 texture not checked yet
//          queues it; after the next ExecuteCommandList on the immediate context one queued
//          texture is copied to staging, decoded and compared with the game file's coarse alpha
//          (mgsvcs_dog_icon_match.h; each texture checked once - marked on the texture, mgsvcs_icon_seen.h)
//   build: on a match the game's texture is kept (AddRef: its address is the key) and our RGBA8 copy is made at the same
//          size with our dog cell (tools/ridgeback_icon.py) over the wolf, mips included (once per size)
//   draw:  a 6-index / 6-vertex draw with a found sheet at t0 gets our copy while Buddy dog = RIDGEBACK; with D-DOG the
//          game's sheet is drawn as it is
//   again: the search keeps running after a find (2026-10-31): a load can make a new sheet, which is then found and added
//          (up to kDiSheetMax). Whether the game still uses a kept sheet cannot be told: its views do not count in the
//          texture's reference count (tests\emu\run_icon_seen_emu.bat)
// [ridgeback] icon = 0 turns it off. Nothing in the game's files changes.

#include "mgsvcs_dog_icon_match.h"
#include "mgsvcs_icon_seen.h"

static const LONG kDiSheetMax = 8;
static ID3D11Texture2D* volatile g_diSheets[kDiSheetMax];   // the game's sheets found so far (kept alive)
static ID3D11ShaderResourceView* g_diSheetSrv[kDiSheetMax]; // our copy for each (by its size)
static volatile LONG g_diSheetN = 0;                   // published after its entry (one writer: under g_diLock)
static ID3D11ShaderResourceView* g_diSrvBy[2] = {};    // our copies by size (128, 256): made once
static volatile LONG g_diSwaps = 0, g_diChecked = 0;
static SRWLOCK g_diLock = SRWLOCK_INIT;
static unsigned char g_diRgba[256 * 256 * 4];          // decode buffer (under g_diLock)
static unsigned char g_diMips[256 * 256 * 4];          // mips 1.. (a w x w chain needs < w * w * 4 / 3)
static ID3D11Texture2D* g_diQueue[8];
static int g_diQueueN = 0;

static bool dog_icon_is_candidate(const D3D11_TEXTURE2D_DESC& d)
{
    return (d.Width == 128 || d.Width == 256) && d.Height == d.Width && d.ArraySize == 1 &&
           (d.Format == DXGI_FORMAT_BC3_UNORM || d.Format == DXGI_FORMAT_BC3_TYPELESS || d.Format == DXGI_FORMAT_BC3_UNORM_SRGB);
}

static bool dog_icon_active(void)
{
    return g_dogIcon && g_dogEnable && g_dogWritten == 1;   // the table says RIDGEBACK (pack installed, choice on)
}

// g_diRgba holds the decoded sheet (lock held): our cell over the wolf, mips, our copy
static void dog_icon_build(ID3D11Device* dev, ID3D11Texture2D* gameTex, int w, int worst)
{
    const LONG slot = g_diSheetN;
    if (slot >= kDiSheetMax)
    {
        return;
    }
    ID3D11ShaderResourceView*& made = g_diSrvBy[w == 256 ? 1 : 0];
    if (made != NULL)
    {
        // another sheet (a load made a new one): our copy of that size is already there
        gameTex->AddRef();
        g_diSheetSrv[slot] = made;
        g_diSheets[slot] = gameTex;
        MemoryBarrier();
        g_diSheetN = slot + 1;
        char line[160];
        _snprintf_s(line, sizeof(line), _TRUNCATE,
            "mgsvcs_core: ridgeback icon: dog icon sheet found again (%d x %d, worst cell difference %d, %ld kept)", w, w,
            worst, (long)(slot + 1));
        log_core(line);
        return;
    }
    dog_icon_paste(g_diRgba, w);
    D3D11_SUBRESOURCE_DATA sub[10] = {};
    unsigned char* level = g_diRgba;
    unsigned char* next = g_diMips;
    int n = 0;
    while (n < 10)
    {
        sub[n].pSysMem = level;
        sub[n].SysMemPitch = (UINT)w * 4;
        ++n;
        if (w == 1)
        {
            break;
        }
        const int h = w / 2;
        for (int y = 0; y < h; ++y)
        {
            for (int x = 0; x < h; ++x)
            {
                for (int ch = 0; ch < 4; ++ch)
                {
                    int s = level[((2 * y) * w + 2 * x) * 4 + ch] + level[((2 * y) * w + 2 * x + 1) * 4 + ch] +
                            level[((2 * y + 1) * w + 2 * x) * 4 + ch] + level[((2 * y + 1) * w + 2 * x + 1) * 4 + ch];
                    next[(y * h + x) * 4 + ch] = (unsigned char)((s + 2) / 4);
                }
            }
        }
        level = next;
        next += h * h * 4;
        w = h;
    }
    D3D11_TEXTURE2D_DESC od = {};
    od.Width = (UINT)(sub[0].SysMemPitch / 4);
    od.Height = od.Width;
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
    ours->Release();     // the view keeps it
    gameTex->AddRef();   // the game's sheet stays alive: its address is our key
    made = srv;
    g_diSheetSrv[slot] = srv;
    g_diSheets[slot] = gameTex;
    MemoryBarrier();
    g_diSheetN = slot + 1;
    char line[200];
    _snprintf_s(line, sizeof(line), _TRUNCATE,
        "mgsvcs_core: ridgeback icon: dog icon sheet found (%u x %u, worst cell difference %d, %d mips) - the Ridgeback "
        "replaces the wolf at the prompt", od.Width, od.Width, worst, n);
    log_core(line);
}

static void dog_icon_queue(ID3D11Resource* r)
{
    ID3D11Texture2D* t = NULL;
    if (r == NULL || FAILED(r->QueryInterface(__uuidof(ID3D11Texture2D), (void**)&t)) || t == NULL)
    {
        return;
    }
    D3D11_TEXTURE2D_DESC d = {};
    t->GetDesc(&d);
    if (dog_icon_is_candidate(d) && !icon_seen(t, kIconSeenDog))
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
            g_diQueue[g_diQueueN++] = t;
            icon_mark_seen(t, kIconSeenDog);   // checked once (the queue holds it until then)
        }
        ReleaseSRWLockExclusive(&g_diLock);
    }
    t->Release();
}

// after an ExecuteCommandList on the immediate context: check one queued texture by reading it back
static void dog_icon_after_blit(ID3D11DeviceContext* ctx)
{
    if (ctx == NULL || ctx->GetType() != D3D11_DEVICE_CONTEXT_IMMEDIATE)
    {
        return;
    }
    if (g_diQueueN == 0)
    {
        return;
    }
    AcquireSRWLockExclusive(&g_diLock);
    ID3D11Texture2D* t = g_diQueueN > 0 ? g_diQueue[--g_diQueueN] : NULL;
    ReleaseSRWLockExclusive(&g_diLock);
    if (t == NULL)
    {
        return;
    }
    InterlockedIncrement(&g_diChecked);
    D3D11_TEXTURE2D_DESC d = {};
    t->GetDesc(&d);
    D3D11_TEXTURE2D_DESC sd = d;
    sd.MipLevels = 1;
    sd.Usage = D3D11_USAGE_STAGING;
    sd.BindFlags = 0;
    sd.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    sd.MiscFlags = 0;
    ID3D11Device* dev = NULL;
    ctx->GetDevice(&dev);
    ID3D11Texture2D* st = NULL;
    int worst = -1;
    if (dev != NULL && g_diSheetN < kDiSheetMax && SUCCEEDED(dev->CreateTexture2D(&sd, NULL, &st)) && st != NULL)
    {
        ctx->CopySubresourceRegion(st, 0, 0, 0, 0, t, 0, NULL);
        D3D11_MAPPED_SUBRESOURCE m = {};
        if (SUCCEEDED(ctx->Map(st, 0, D3D11_MAP_READ, 0, &m)) && m.pData != NULL)
        {
            AcquireSRWLockExclusive(&g_diLock);
            dog_icon_decode((const unsigned char*)m.pData, m.RowPitch, (int)d.Width, g_diRgba);
            ctx->Unmap(st, 0);
            worst = dog_icon_sheet_diff(g_diRgba, (int)d.Width);
            if (worst <= 6)
            {
                dog_icon_build(dev, t, (int)d.Width, worst);
            }
            ReleaseSRWLockExclusive(&g_diLock);
        }
        st->Release();
    }
    static LONG logged = 0;
    if (worst > 6 && InterlockedIncrement(&logged) <= 20)
    {
        char line[160];
        _snprintf_s(line, sizeof(line), _TRUNCATE,
            "mgsvcs_core: ridgeback icon: checked a %u x %u BC3 HUD texture: not the dog sheet (worst %d)", d.Width, d.Width,
            worst);
        log_core(line);
    }
    if (dev != NULL)
    {
        dev->Release();
    }
    t->Release();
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
        const LONG nSheets = g_diSheetN;
        const bool searching = nSheets < kDiSheetMax && g_diChecked < kIconCheckBudget;
        if (!searching && nSheets == 0)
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
        ID3D11ShaderResourceView* ours = NULL;
        for (LONG i = 0; i < nSheets && r != NULL && ours == NULL; ++i)
        {
            ours = r == (ID3D11Resource*)g_diSheets[i] ? g_diSheetSrv[i] : NULL;
        }
        if (r != NULL && searching && ours == NULL)
        {
            dog_icon_queue(r);
        }
        if (r != NULL)
        {
            r->Release();
        }
        if (ours == NULL)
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
