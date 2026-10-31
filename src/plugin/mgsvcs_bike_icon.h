// Motorcycle side project: the bike's own HUD icon (included at the end of mgsvcs_bike.h).
//
// The game shows the 4WD icon at the bike's "get in" prompt: the bike is a 4WD to the game. car_icon.rdc: the prompt
// draws a 6-index quad sampling the 4WD cell (UV 0.5-1.0 x 0.5-1.0) of a 128 x 128 BC3 atlas of four vehicle icons
// (horse, truck / APC, 4WD), bound at PS t0 (EIDs 17810 / 17821, texture 7175).
//   recognition, two ways (both decode the BC3 mip 0 and compare its coarse alpha with the capture's atlas,
//   mgsvcs_bike_icon_match.h, offline test tests\emu\run_bike_icon_emu.bat):
//     - at creation (HookCreateTexture2D -> bike_icon_on_create), when the texture comes with initial data
//     - at draw time: 1st in-game test (2026-10-16) found nothing at creation (the HUD's textures are probably made
//       before the device hook, or filled later), so a 6-index draw near the bike with a not-yet-checked 128 x 128 BC3
//       at t0 queues it; after the next ExecuteCommandList on the immediate context (2nd test: the final blit is on a
//       deferred context, where a read-back cannot run, so nothing was ever checked) one queued texture is copied to a
//       staging texture, read and checked. Every check is logged.
//   on a match the plugin keeps the game's texture (AddRef: its address is the key) and builds its own RGBA8 copy with
//   our motorcycle (tools/bike_icon.py) over the 4WD cell, mips included
//   draw (BikeIconScope in HookDrawIndexed / HookDraw): a 6-index / 6-vertex draw whose PS t0 is that atlas, while the
//     bike was drawn within 9 m of the camera in the last 0.25 s (shadow passes draw it from the sun, far away), gets our
//     copy for that one draw; the game's view comes back right after
// [bike] icon = 0 turns it off. Nothing of the game's files changes; a real 4WD parked next to the bike would show the
// motorcycle too (accepted for now).

#include "mgsvcs_bike_icon_match.h"   // BC3 decode + atlas check (+ our icon pixels)
#include "mgsvcs_icon_seen.h"         // 2026-10-31: checked textures marked on the texture, not by address; atlas reloads

static const LONG kBiAtlasMax = 8;
static ID3D11Texture2D* volatile g_biAtlases[kBiAtlasMax];   // the game's atlases found so far (kept alive; the search
static volatile LONG g_biAtlasN = 0;                 // keeps running: a load can make a new one) - published after its entry
static ID3D11ShaderResourceView* g_biSrv = NULL;     // our copy (one for all: 128 x 128)
static volatile LONG g_biSwaps = 0;
static volatile LONG g_biChecked = 0;                // 128 x 128 BC3 textures checked (creation + draw time)
static SRWLOCK g_biLock = SRWLOCK_INIT;
static unsigned char g_biRgba[128 * 128 * 4];        // decode buffer (under g_biLock)
static unsigned char g_biMips[128 * 128 * 4 * 2];
static ID3D11Texture2D* g_biQueue[8];                // draw-time candidates waiting for the end-of-frame check (AddRef'd)
static int g_biQueueN = 0;
static volatile LONG g_biNearQuads = 0, g_biQueued = 0;   // diagnostics: 6-index draws near the bike, candidates queued
static DWORD g_biDiagTick = 0;

static bool bike_icon_is_candidate(const D3D11_TEXTURE2D_DESC& d)
{
    return (d.Width == 128 || d.Width == 256) && d.Height == d.Width && d.ArraySize == 1 &&
           (d.Format == DXGI_FORMAT_BC3_UNORM || d.Format == DXGI_FORMAT_BC3_TYPELESS || d.Format == DXGI_FORMAT_BC3_UNORM_SRGB);
}

// g_biRgba holds the decoded atlas (lock held): put our motorcycle over the 4WD cell, build the mips, make our copy
static void bike_icon_build(ID3D11Device* dev, ID3D11Texture2D* gameTex, int worst, const char* how)
{
    const LONG slot = g_biAtlasN;
    if (slot >= kBiAtlasMax)
    {
        return;
    }
    if (g_biSrv != NULL)
    {
        // another atlas (a load made a new one): our copy is already there
        gameTex->AddRef();
        g_biAtlases[slot] = gameTex;
        MemoryBarrier();
        g_biAtlasN = slot + 1;
        char line[160];
        _snprintf_s(line, sizeof(line), _TRUNCATE, "mgsvcs_core: bike icon: vehicle icon atlas found again %s (worst cell "
            "difference %d, %ld kept)", how, worst, (long)(slot + 1));
        log_core(line);
        return;
    }
    for (int y = 0; y < 64; ++y)
    {
        memcpy(g_biRgba + ((64 + y) * 128 + 64) * 4, kBikeIconRGBA + y * 64 * 4, 64 * 4);
    }
    D3D11_SUBRESOURCE_DATA sub[8] = {};
    unsigned char* level = g_biRgba;
    unsigned char* next = g_biMips;
    int w = 128, n = 0;
    while (w >= 1 && n < 8)
    {
        sub[n].pSysMem = level;
        sub[n].SysMemPitch = (UINT)w * 4;
        ++n;
        if (w == 1)
        {
            break;
        }
        int h = w / 2;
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
    od.Width = 128;
    od.Height = 128;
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
        log_core("mgsvcs_core: bike icon: vehicle icon atlas found, but our copy could not be created");
        return;
    }
    ours->Release();     // the view keeps it
    gameTex->AddRef();   // the game's atlas stays alive: its address is our key
    g_biSrv = srv;
    g_biAtlases[slot] = gameTex;
    MemoryBarrier();
    g_biAtlasN = slot + 1;
    char line[200];
    _snprintf_s(line, sizeof(line), _TRUNCATE,
        "mgsvcs_core: bike icon: vehicle icon atlas found %s (worst cell difference %d, %d mips) - the motorcycle "
        "replaces the 4WD at the bike", how, worst, n);
    log_core(line);
}

static void bike_icon_on_create(ID3D11Device* dev, const D3D11_TEXTURE2D_DESC* d, const D3D11_SUBRESOURCE_DATA* init,
    ID3D11Texture2D* tex)
{
    if (!g_bikeIcon || g_biAtlasN >= kBiAtlasMax || dev == NULL || d == NULL || init == NULL || init->pSysMem == NULL ||
        tex == NULL || !bike_icon_is_candidate(*d) || d->Width != 128)
    {
        return;
    }
    InterlockedIncrement(&g_biChecked);
    AcquireSRWLockExclusive(&g_biLock);
    UINT pitch = init->SysMemPitch ? init->SysMemPitch : 32 * 16;
    int worst = bike_icon_atlas_match((const unsigned char*)init->pSysMem, pitch, g_biRgba);
    if (worst <= 6)
    {
        bike_icon_build(dev, tex, worst, "at creation");
    }
    ReleaseSRWLockExclusive(&g_biLock);
}

// diagnostics (3rd test): every distinct texture a 6-index draw near the bike uses at t0, logged once (size, format, mips)
static void* g_biLogged[48];
static volatile LONG g_biLoggedN = 0;

static void bike_icon_note_texture(ID3D11Texture2D* t, const D3D11_TEXTURE2D_DESC& d)
{
    LONG n = g_biLoggedN;
    for (LONG i = 0; i < n && i < 48; ++i)
    {
        if (g_biLogged[i] == (void*)t)
        {
            return;
        }
    }
    LONG k = InterlockedIncrement(&g_biLoggedN) - 1;
    if (k >= 48)
    {
        return;
    }
    g_biLogged[k] = (void*)t;
    char line[160];
    _snprintf_s(line, sizeof(line), _TRUNCATE, "mgsvcs_core: bike icon: HUD quad near the bike uses a %ux%u texture, format %d, %u mips (%p)",
        d.Width, d.Height, (int)d.Format, d.MipLevels, (void*)t);
    log_core(line);
}

// draw time: remember a 128 x 128 BC3 texture at t0 for the end-of-frame check (once per texture)
static void bike_icon_queue(ID3D11Resource* r)
{
    ID3D11Texture2D* t = NULL;
    if (r == NULL || FAILED(r->QueryInterface(__uuidof(ID3D11Texture2D), (void**)&t)) || t == NULL)
    {
        return;
    }
    D3D11_TEXTURE2D_DESC d = {};
    t->GetDesc(&d);
    if (water_now() - g_biNearT <= 0.25)
    {
        bike_icon_note_texture(t, d);
    }
    if (bike_icon_is_candidate(d) && !icon_seen(t, kIconSeenBike))
    {
        AcquireSRWLockExclusive(&g_biLock);
        bool known = false;
        for (int i = 0; i < g_biQueueN && !known; ++i)
        {
            known = g_biQueue[i] == t;
        }
        if (!known && g_biQueueN < 8)
        {
            t->AddRef();
            g_biQueue[g_biQueueN++] = t;
            icon_mark_seen(t, kIconSeenBike);   // checked once (the queue holds it until then)
            InterlockedIncrement(&g_biQueued);
        }
        ReleaseSRWLockExclusive(&g_biLock);
    }
    t->Release();
}

// end of frame, immediate context (the final blit): check one queued texture by reading it back
static void bike_icon_after_blit(ID3D11DeviceContext* ctx)
{
    if (ctx == NULL || ctx->GetType() != D3D11_DEVICE_CONTEXT_IMMEDIATE)
    {
        return;
    }
    // diagnostics every 5 s while Snake is at the bike and the atlas is not found yet: which step stops
    if (g_bikeIcon && g_biAtlasN == 0 && water_now() - g_biNearT < 0.5 && GetTickCount() - g_biDiagTick > 5000)
    {
        g_biDiagTick = GetTickCount();
        char line[200];
        _snprintf_s(line, sizeof(line), _TRUNCATE,
            "mgsvcs_core: bike icon: at the bike, %ld 6-index draws looked at, %ld candidates queued, %ld checked",
            (long)g_biNearQuads, (long)g_biQueued, (long)g_biChecked);
        log_core(line);
    }
    if (g_biQueueN == 0)
    {
        return;
    }
    AcquireSRWLockExclusive(&g_biLock);
    ID3D11Texture2D* t = g_biQueueN > 0 ? g_biQueue[--g_biQueueN] : NULL;
    ReleaseSRWLockExclusive(&g_biLock);
    if (t == NULL)
    {
        return;
    }
    InterlockedIncrement(&g_biChecked);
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
    if (dev != NULL && SUCCEEDED(dev->CreateTexture2D(&sd, NULL, &st)) && st != NULL)
    {
        ctx->CopySubresourceRegion(st, 0, 0, 0, 0, t, 0, NULL);
        D3D11_MAPPED_SUBRESOURCE m = {};
        if (SUCCEEDED(ctx->Map(st, 0, D3D11_MAP_READ, 0, &m)) && m.pData != NULL)
        {
            AcquireSRWLockExclusive(&g_biLock);
            worst = d.Width == 256 ? bike_icon_atlas_match256((const unsigned char*)m.pData, m.RowPitch, g_biRgba)
                                   : bike_icon_atlas_match((const unsigned char*)m.pData, m.RowPitch, g_biRgba);
            {
                // 3rd test: two candidates checked, both "not it" (worst 252 / 255): keep the read-back bytes (mip 0, 32 rows
                // of blocks, tightly packed) for an offline look - mgsvcs_bike_icon_<n>.bc3 next to the exe
                static LONG dumps = 0;
                LONG k = InterlockedIncrement(&dumps);
                if (k <= 24)
                {
                    char name[64];
                    _snprintf_s(name, sizeof(name), _TRUNCATE, "mgsvcs_bike_icon_%ld.bc3", (long)k);
                    FILE* f = NULL;
                    if (fopen_s(&f, name, "wb") == 0 && f != NULL)
                    {
                        for (int row = 0; row < (int)d.Width / 4; ++row)
                        {
                            fwrite((const unsigned char*)m.pData + row * m.RowPitch, 1, d.Width / 4 * 16, f);
                        }
                        fclose(f);
                    }
                    char line[160];
                    _snprintf_s(line, sizeof(line), _TRUNCATE, "mgsvcs_core: bike icon: read-back saved to %s (row pitch %u)",
                        name, m.RowPitch);
                    log_core(line);
                }
            }
            ctx->Unmap(st, 0);
            if (worst <= 6)
            {
                bike_icon_build(dev, t, worst, "at draw time");
            }
            ReleaseSRWLockExclusive(&g_biLock);
        }
        st->Release();
    }
    static LONG notLogged = 0;
    if (worst <= 6 || InterlockedIncrement(&notLogged) <= 40)   // the scan runs everywhere now: at most 40 misses logged
    {
        char line[200];
        _snprintf_s(line, sizeof(line), _TRUNCATE,
            "mgsvcs_core: bike icon: checked a %u x %u BC3 texture from a HUD quad (format %d, %u mips): %s (worst %d)",
            d.Width, d.Width, (int)d.Format, d.MipLevels, worst < 0 ? "could not read it" : (worst <= 6 ? "the vehicle icon atlas" : "not it"), worst);
        log_core(line);
    }
    if (dev != NULL)
    {
        dev->Release();
    }
    t->Release();
}

// one draw: our atlas copy instead of the game's, when this is the vehicle icon and the bike is right there
struct BikeIconScope
{
    ID3D11DeviceContext* ctx = NULL;
    ID3D11ShaderResourceView* old = NULL;

    BikeIconScope(ID3D11DeviceContext* c, UINT count)
    {
        // 4th test: the vehicle atlas never showed up in a 6-index draw while the bike counted as near, so finding it
        // now runs on every 6-index draw (any 4WD's prompt will do) until it is found or the check budget is spent;
        // the swap itself still needs the bike right there
        if (!g_bikeIcon || count != 6)
        {
            return;
        }
        bool atBike = water_now() - g_biNearT <= 0.25;   // ('near' is a Windows macro)
        const LONG nAtlases = g_biAtlasN;
        bool searching = nAtlases < kBiAtlasMax && g_biChecked < kIconCheckBudget;
        if (!atBike && !searching)
        {
            return;
        }
        if (atBike)
        {
            InterlockedIncrement(&g_biNearQuads);
        }
        ID3D11ShaderResourceView* srv = NULL;
        c->PSGetShaderResources(0, 1, &srv);
        if (srv == NULL)
        {
            return;
        }
        ID3D11Resource* r = NULL;
        srv->GetResource(&r);
        bool found = false;
        for (LONG i = 0; i < nAtlases && r != NULL && !found; ++i)
        {
            found = r == (ID3D11Resource*)g_biAtlases[i];
        }
        bool match = atBike && found;
        if (r != NULL && searching && !found)
        {
            bike_icon_queue(r);   // not found yet: check this texture after the next command list
        }
        if (r != NULL)
        {
            r->Release();
        }
        if (!match || g_biSrv == NULL)
        {
            srv->Release();
            return;
        }
        ctx = c;
        old = srv;   // our reference, given back in the destructor
        ID3D11ShaderResourceView* ours = g_biSrv;
        c->PSSetShaderResources(0, 1, &ours);
        InterlockedIncrement(&g_biSwaps);
    }

    ~BikeIconScope()
    {
        if (ctx != NULL)
        {
            ctx->PSSetShaderResources(0, 1, &old);
            old->Release();
        }
    }
};

static void bike_icon_menu(void)
{
    bike_check("Motorcycle icon at the bike (instead of the 4WD)##bike", "icon", &g_bikeIcon);
    if (g_bikeIcon)
    {
        if (g_biAtlasN > 0)
        {
            ImGui::TextDisabled("icon: vehicle icon atlas found, %ld swaps", (long)g_biSwaps);
        }
        else
        {
            ImGui::TextDisabled("icon: vehicle icon atlas not found yet (%ld textures checked; walk up to the bike)",
                (long)g_biChecked);
        }
    }
}
