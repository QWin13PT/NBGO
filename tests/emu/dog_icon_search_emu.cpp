// Offline test of the Ridgeback icon search (the real src/plugin/mgsvcs_dog_icon.h, unchanged) on a WARP D3D11 device, with
// the real ActionIcon sheets from the game files. The cases are the game's ways of showing the sheet: fully loaded, as a
// 64 / 128 px texture (streaming stages), with empty upper levels filled later, a texture whose content changes.
// Run: tests\emu\run_dog_icon_search_emu.bat   (exports the sheets' raw BC3 levels with tools/ftex_tool.py first)
#include <windows.h>
#include <d3d11.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <string>
#include <vector>

static DWORD g_now = 100000;
#define DOG_ICON_NOW() g_now

typedef HRESULT(STDMETHODCALLTYPE* CreateTexture2DFn)(ID3D11Device*, const D3D11_TEXTURE2D_DESC*, const D3D11_SUBRESOURCE_DATA*,
    ID3D11Texture2D**);
static CreateTexture2DFn g_origCreateTex2D = NULL;
static int g_dogIcon = 1, g_dogEnable = 1, g_dogWritten = 1;
static std::string g_lastLog;
static void log_core(const char* s)
{
    g_lastLog = s;
    if (getenv("ICON_EMU_LOG") != NULL)
    {
        printf("     log: %s\n", s);
    }
}

#include "../../src/plugin/mgsvcs_bike_icon_match.h"   // bike_bc3_block
#include "../../src/plugin/mgsvcs_dog_icon.h"

static int g_fail = 0, g_pass = 0;
static void check(bool ok, const char* what)
{
    printf("%s %s\n", ok ? "PASS" : "FAIL", what);
    (ok ? g_pass : g_fail)++;
}

static ID3D11Device* g_dev = NULL;
static ID3D11DeviceContext* g_ctx = NULL;
static std::vector<unsigned char> g_lv[15][9];   // [sheet][level of the file: 0 = 256 px ... 6 = 4 px]

static std::vector<unsigned char> load(const char* path)
{
    std::vector<unsigned char> v;
    FILE* f = NULL;
    if (fopen_s(&f, path, "rb") != 0 || f == NULL)
    {
        return v;
    }
    fseek(f, 0, SEEK_END);
    v.resize((size_t)ftell(f));
    fseek(f, 0, SEEK_SET);
    fread(v.data(), 1, v.size(), f);
    fclose(f);
    return v;
}

static int file_level(int w)
{
    int l = 0;
    while ((256 >> l) > w)
    {
        ++l;
    }
    return l;
}

struct Tex
{
    ID3D11Texture2D* t = NULL;
    ID3D11ShaderResourceView* srv = NULL;
    int top = 0;
    void release()
    {
        if (srv != NULL)
        {
            srv->Release();
        }
        if (t != NULL)
        {
            t->Release();
        }
        srv = NULL;
        t = NULL;
    }
};

// a texture of `top` px holding `sheet`, its `empty` upper levels all zero (what an unloaded streaming stage reads)
static Tex make_sheet(int sheet, int top, int empty = 0)
{
    Tex r;
    r.top = top;
    std::vector<unsigned char> zero(65536, 0);
    D3D11_SUBRESOURCE_DATA sub[8] = {};
    int n = 0;
    for (int w = top; w >= 4; w /= 2, ++n)
    {
        sub[n].pSysMem = n < empty ? zero.data() : g_lv[sheet][file_level(w)].data();
        sub[n].SysMemPitch = (UINT)(w / 4 * 16);
    }
    D3D11_TEXTURE2D_DESC d = {};
    d.Width = top;
    d.Height = top;
    d.MipLevels = (UINT)n;
    d.ArraySize = 1;
    d.Format = DXGI_FORMAT_BC3_UNORM;
    d.SampleDesc.Count = 1;
    d.Usage = D3D11_USAGE_DEFAULT;
    d.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    g_dev->CreateTexture2D(&d, sub, &r.t);
    g_dev->CreateShaderResourceView(r.t, NULL, &r.srv);
    return r;
}

// the game's upload into an existing texture
static void fill_level(Tex& x, int sheet, int w)
{
    int level = 0;
    while ((x.top >> level) > w)
    {
        ++level;
    }
    g_ctx->UpdateSubresource(x.t, (UINT)level, NULL, g_lv[sheet][file_level(w)].data(), (UINT)(w / 4 * 16), 0);
}

static void fill_all(Tex& x, int sheet)
{
    for (int w = x.top; w >= 4; w /= 2)
    {
        fill_level(x, sheet, w);
    }
}

// frames until the search has nothing left to do
static void pump(void)
{
    for (int i = 0; i < 4000; ++i)
    {
        g_now += 16;
        g_ctx->Flush();
        dog_icon_after_blit(g_ctx);
        if (g_diJob.t == NULL && g_diQueueN == 0)
        {
            return;
        }
        Sleep(1);   // a "frame": kDiMaxWaits frames must be longer than a read-back takes (10 s in the game)
    }
    printf("FAIL the job never ended\n");
    ++g_fail;
}

// one prompt draw: true = the shader got our copy, and the game's view is back afterwards
static bool draw(Tex& x, UINT count = 6)
{
    g_ctx->PSSetShaderResources(0, 1, &x.srv);
    bool swapped = false;
    {
        DogIconScope scope(g_ctx, count);
        ID3D11ShaderResourceView* now = NULL;
        g_ctx->PSGetShaderResources(0, 1, &now);
        swapped = now != x.srv;
        if (now != NULL)
        {
            now->Release();
        }
    }
    ID3D11ShaderResourceView* after = NULL;
    g_ctx->PSGetShaderResources(0, 1, &after);
    if (after != x.srv)
    {
        printf("FAIL the game's view did not come back\n");
        ++g_fail;
    }
    if (after != NULL)
    {
        after->Release();
    }
    return swapped;
}

static bool draw_and_search(Tex& x)
{
    draw(x);
    pump();
    return draw(x);
}

static int kept_count(void)
{
    int n = 0;
    for (int i = 0; i < kDiKeptMax; ++i)
    {
        n += g_diKept[i] != NULL;
    }
    return n;
}

static void reset(void)
{
    pump();
    for (int i = 0; i < kDiKeptMax; ++i)
    {
        if (g_diKept[i] != NULL)
        {
            g_diKept[i]->Release();
            g_diKept[i] = NULL;
        }
    }
    g_diKeptNext = 0;
    g_diOurs = NULL;
    g_diBuiltPx = 0;
}

// our copy's level 0, as RGBA
static std::vector<unsigned char> read_ours(void)
{
    std::vector<unsigned char> out(256 * 256 * 4);
    ID3D11Resource* r = NULL;
    ID3D11ShaderResourceView* ours = g_diOurs;
    ours->GetResource(&r);
    D3D11_TEXTURE2D_DESC sd = {};
    sd.Width = 256;
    sd.Height = 256;
    sd.MipLevels = 1;
    sd.ArraySize = 1;
    sd.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    sd.SampleDesc.Count = 1;
    sd.Usage = D3D11_USAGE_STAGING;
    sd.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    ID3D11Texture2D* st = NULL;
    g_dev->CreateTexture2D(&sd, NULL, &st);
    g_ctx->CopySubresourceRegion(st, 0, 0, 0, 0, r, 0, NULL);
    D3D11_MAPPED_SUBRESOURCE m = {};
    g_ctx->Map(st, 0, D3D11_MAP_READ, 0, &m);
    for (int y = 0; y < 256; ++y)
    {
        memcpy(out.data() + y * 256 * 4, (const unsigned char*)m.pData + y * m.RowPitch, 256 * 4);
    }
    g_ctx->Unmap(st, 0);
    st->Release();
    r->Release();
    return out;
}

// mean absolute difference of a 128 x 128 cell to the reference, RGBA
static double cell_diff(const std::vector<unsigned char>& a, const unsigned char* ref, int cx, int cy)
{
    double s = 0;
    for (int y = 0; y < 128; ++y)
    {
        for (int x = 0; x < 128 * 4; ++x)
        {
            s += abs((int)a[((cy * 128 + y) * 256 + cx * 128) * 4 + x] - (int)ref[((cy * 128 + y) * 256 + cx * 128) * 4 + x]);
        }
    }
    return s / (128 * 128 * 4);
}

int main(int argc, char** argv)
{
    setvbuf(stdout, NULL, _IONBF, 0);
    if (argc != 2)
    {
        printf("usage: dog_icon_search_emu <folder with icon_NN_W.bc3>\n");
        return 2;
    }
    if (FAILED(D3D11CreateDevice(NULL, D3D_DRIVER_TYPE_WARP, NULL, 0, NULL, 0, D3D11_SDK_VERSION, &g_dev, NULL, &g_ctx)))
    {
        printf("FAIL no WARP device\n");
        return 1;
    }
    char path[512];
    for (int k = 1; k <= 14; ++k)
    {
        for (int l = 0; l < 7; ++l)
        {
            int w = 256 >> l;
            sprintf_s(path, sizeof(path), "%s\\icon_%02d_%d.bc3", argv[1], k, w);
            g_lv[k][l] = load(path);
            if (g_lv[k][l].size() != (size_t)(w / 4) * (w / 4) * 16)
            {
                printf("FAIL missing %s\n", path);
                return 1;
            }
        }
    }
    const int DOG = 13, OTHER = 5;
    static unsigned char game[256 * 256 * 4];
    dog_icon_decode(g_lv[DOG][0].data(), 64 * 16, 256, game);
    char what[200];

    printf("-- the sheet fully loaded\n");
    {
        Tex a = make_sheet(DOG, 256);
        check(!draw(a), "first draw: the game's sheet (nothing known yet)");
        pump();
        printf("     seen %ld, read-backs %ld, failed %ld, closest %d, kept %d, built %d\n", (long)g_diSeen[2], (long)g_diChecked,
            (long)g_diFailed, g_diBest, kept_count(), g_diBuiltPx);
        check(kept_count() == 1 && g_diBuiltPx == 256, "recognised, our copy made from its 256 px level");
        if (g_diOurs == NULL)
        {
            printf("FAIL no copy: the rest cannot run\n");
            return 1;
        }
        check(draw(a), "next draw: our copy");
        std::vector<unsigned char> ours = read_ours();
        static unsigned char want[256 * 256 * 4];
        memcpy(want, game, sizeof(want));
        dog_icon_paste(want, 256);
        check(cell_diff(ours, want, 1, 0) == 0.0, "top-right cell = our dog, exactly");
        check(cell_diff(ours, game, 0, 0) == 0.0 && cell_diff(ours, game, 0, 1) == 0.0 && cell_diff(ours, game, 1, 1) == 0.0,
            "the other three cells = the game's, exactly");
        check(cell_diff(ours, game, 1, 0) > 1.0, "top-right cell differs from the wolf");
        check(!draw(a, 4), "a draw of another size: left alone");
        g_dogWritten = 0;
        check(!draw(a), "D-DOG chosen: the game's sheet");
        g_dogWritten = 1;
        check(draw(a), "RIDGEBACK again: our copy");
        reset();
        a.release();
    }

    printf("-- streaming stages: a smaller texture\n");
    for (int w = 128; w >= 64; w /= 2)
    {
        Tex a = make_sheet(DOG, w);
        const bool swapped = draw_and_search(a);
        sprintf_s(what, sizeof(what), "a %d px texture: recognised and swapped, our copy from %d px", w, g_diBuiltPx);
        check(swapped && g_diBuiltPx == w, what);
        std::vector<unsigned char> ours = read_ours();
        static unsigned char want[256 * 256 * 4];
        memcpy(want, game, sizeof(want));
        dog_icon_paste(want, 256);
        check(cell_diff(ours, want, 1, 0) == 0.0, "  our dog stays sharp (the 128 px cell, not upscaled)");
        sprintf_s(what, sizeof(what), "  the game's cells are its %d px level upscaled (mean difference %.1f of 255)", w,
            cell_diff(ours, game, 0, 0));
        check(cell_diff(ours, game, 0, 0) < 12.0, what);
        reset();
        a.release();
    }

    printf("-- streaming stages: empty upper levels, filled later (same texture)\n");
    {
        Tex a = make_sheet(DOG, 256, 2);   // only stage 1 there: 64 px and below
        check(draw_and_search(a) && g_diBuiltPx == 64, "256 px texture, levels 256 + 128 empty: recognised, our copy from 64 px");
        fill_level(a, DOG, 128);
        g_now += kDiRetryMs + 1;
        draw(a);
        pump();
        check(g_diBuiltPx == 128, "128 px level arrives: our copy from 128 px");
        fill_level(a, DOG, 256);
        g_now += kDiRetryMs + 1;
        draw(a);
        pump();
        check(g_diBuiltPx == 256, "256 px level arrives: our copy from 256 px");
        check(draw(a), "still swapped");
        reset();
        a.release();
    }
    {
        Tex a = make_sheet(DOG, 128);
        check(draw_and_search(a) && g_diBuiltPx == 128, "a 128 px texture first");
        Tex b = make_sheet(DOG, 256);
        check(!draw(b), "then the game makes a 256 px one: not known yet");
        pump();
        check(draw(b) && g_diBuiltPx == 256, "found too, our copy from 256 px");
        check(draw(a), "the old one still swaps");
        reset();
        a.release();
        b.release();
    }

    printf("-- a texture whose content changes\n");
    {
        Tex a = make_sheet(OTHER, 256);
        check(!draw_and_search(a) && kept_count() == 0, "another sheet in it: not taken");
        fill_all(a, DOG);
        g_now += kDiRetryMs + 1;
        check(draw_and_search(a), "the dog sheet uploaded into it: found at the next try");
        fill_all(a, 1);
        g_now += kDiRecheckMs + kDiRetryMs;
        draw(a);
        pump();
        check(kept_count() == 0 && !draw(a), "another sheet uploaded over it: dropped, no swap");
        reset();
        a.release();
    }
    {
        Tex a = make_sheet(OTHER, 256);
        for (int i = 0; i < 8; ++i)
        {
            draw(a);
            pump();
            g_now += kDiRetryMs + 1;
        }
        const LONG before = g_diChecked;
        fill_all(a, DOG);
        for (int i = 0; i < 5; ++i)
        {
            draw(a);
            pump();
        }
        check(g_diChecked == before, "after 5 tries: not read at every draw");
        g_now += kDiRecheckMs + 1;
        check(draw_and_search(a), "and still found at the slow re-check");
        reset();
        a.release();
    }

    printf("-- what must not be taken\n");
    {
        int taken = 0, n = 0;
        for (int k = 1; k <= 14; ++k)
        {
            for (int w = 256; w >= 64 && k != DOG; w /= 2)
            {
                Tex a = make_sheet(k, w);
                draw(a);
                pump();
                taken += kept_count();
                ++n;
                reset();
                a.release();
            }
        }
        sprintf_s(what, sizeof(what), "the 13 other sheets at 256 / 128 / 64 px: %d of %d taken", taken, n);
        check(taken == 0, what);
        Tex z = make_sheet(DOG, 256, 7);
        draw(z);
        pump();
        check(kept_count() == 0, "an all-empty texture: not taken");
        reset();
        z.release();
        const LONG before = g_diSeen[0] + g_diSeen[1] + g_diSeen[2];
        D3D11_TEXTURE2D_DESC d = {};
        d.Width = 256;
        d.Height = 256;
        d.MipLevels = 1;
        d.ArraySize = 1;
        d.Format = DXGI_FORMAT_BC1_UNORM;
        d.SampleDesc.Count = 1;
        d.Usage = D3D11_USAGE_DEFAULT;
        d.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        Tex bc1;
        bc1.top = 256;
        g_dev->CreateTexture2D(&d, NULL, &bc1.t);
        g_dev->CreateShaderResourceView(bc1.t, NULL, &bc1.srv);
        draw(bc1);
        pump();
        check(g_diSeen[0] + g_diSeen[1] + g_diSeen[2] == before, "a BC1 texture: not even queued");
        bc1.release();
    }

    printf("-- limits\n");
    {
        Tex many[12];
        for (int i = 0; i < 12; ++i)
        {
            many[i] = make_sheet(DOG, 256);
            draw(many[i]);
            pump();
        }
        check(kept_count() == kDiKeptMax, "12 sheets over time: 8 kept");
        check(draw(many[11]), "the newest swaps");
        g_now += kDiRetryMs + 1;
        check(draw_and_search(many[0]), "an old one still in use comes back at its next read-back");
        reset();
        for (int i = 0; i < 12; ++i)
        {
            many[i].release();
        }
    }
    {
        g_now += 40000;
        Tex a = make_sheet(DOG, 256);
        draw_and_search(a);
        g_now += 40000;
        draw(a);
        pump();
        check(g_lastLog.find("textures seen") != std::string::npos, "the 30 s log line is written");
        if (g_lastLog.find("textures seen") != std::string::npos)
        {
            printf("     %s\n", g_lastLog.c_str());
        }
        reset();
        a.release();
    }

    g_ctx->Release();
    g_dev->Release();
    printf("\n%d passed, %d failed\n", g_pass, g_fail);
    return g_fail == 0 ? 0 : 1;
}
