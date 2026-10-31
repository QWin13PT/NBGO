// Offline test of mgsvcs_icon_seen.h (the HUD icon searches' "already checked" mark and "the game let go" check) on a
// real D3D11 device (WARP, no GPU needed). Usage: tests\emu\run_icon_seen_emu.bat
//   - a checked mark is per search and per texture object
//   - a new texture never carries an old texture's mark, also when it lands at a freed texture's address (the 2026-10-31
//     bug: the address list took the dog sheet for an already-checked texture)
//   - recorded fact (why a kept sheet is never dropped): a view of a texture, also one bound to a context, does not count
//     in the texture's reference count, so "only our reference left" cannot tell that the game let go of it
#include <windows.h>
#include <d3d11.h>
#include <stdio.h>
#include "../../src/plugin/mgsvcs_icon_seen.h"

static int g_pass = 0, g_fail = 0;

static void check(bool ok, const char* what)
{
    printf("%s  %s\n", ok ? "PASS" : "FAIL", what);
    (ok ? g_pass : g_fail)++;
}

static ID3D11Texture2D* make_tex(ID3D11Device* dev)
{
    D3D11_TEXTURE2D_DESC d = {};
    d.Width = 256;
    d.Height = 256;
    d.MipLevels = 1;
    d.ArraySize = 1;
    d.Format = DXGI_FORMAT_BC3_UNORM;
    d.SampleDesc.Count = 1;
    d.Usage = D3D11_USAGE_DEFAULT;
    d.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    ID3D11Texture2D* t = NULL;
    return SUCCEEDED(dev->CreateTexture2D(&d, NULL, &t)) ? t : NULL;
}

static ULONG refs(IUnknown* u)
{
    u->AddRef();
    return u->Release();
}

int main()
{
    ID3D11Device* dev = NULL;
    ID3D11DeviceContext* ctx = NULL;
    if (FAILED(D3D11CreateDevice(NULL, D3D_DRIVER_TYPE_WARP, NULL, 0, NULL, 0, D3D11_SDK_VERSION, &dev, NULL, &ctx)))
    {
        printf("FAIL  no WARP device\n");
        return 1;
    }

    // the mark: per search, per texture
    ID3D11Texture2D* a = make_tex(dev);
    check(a != NULL, "texture made");
    check(!icon_seen(a, kIconSeenDog) && !icon_seen(a, kIconSeenBike), "a new texture is not marked");
    icon_mark_seen(a, kIconSeenDog);
    check(icon_seen(a, kIconSeenDog), "marked for the dog search: seen by the dog search");
    check(!icon_seen(a, kIconSeenBike), "marked for the dog search: not seen by the bike search");
    icon_mark_seen(a, kIconSeenBike);
    check(icon_seen(a, kIconSeenBike) && icon_seen(a, kIconSeenDog), "both marks kept");

    // a freed texture's mark does not pass to new textures (try for one at the same address)
    void* oldAddr = (void*)a;
    a->Release();
    int sameAddr = 0, marked = 0;
    ID3D11Texture2D* keep[64] = {};
    for (int i = 0; i < 64; ++i)
    {
        keep[i] = make_tex(dev);
        if (keep[i] == NULL)
        {
            continue;
        }
        sameAddr += (void*)keep[i] == oldAddr;
        marked += icon_seen(keep[i], kIconSeenDog) || icon_seen(keep[i], kIconSeenBike);
    }
    char line[160];
    _snprintf_s(line, sizeof(line), _TRUNCATE, "64 new textures after the marked one was freed: none marked (%d at its address)",
        sameAddr);
    check(marked == 0, line);
    for (int i = 0; i < 64; ++i)
    {
        if (keep[i] != NULL)
        {
            keep[i]->Release();
        }
    }

    // recorded fact: views do not count in the texture's reference count (so a kept sheet is never dropped)
    ID3D11Texture2D* sheet = make_tex(dev);   // the game's reference
    sheet->AddRef();                          // ours (the search keeps the matched sheet)
    ID3D11ShaderResourceView* srv = NULL;
    dev->CreateShaderResourceView(sheet, NULL, &srv);
    sheet->Release();                         // the game keeps only its view
    check(srv != NULL && refs(sheet) == 1, "fact: the game's view of a texture does not count in its reference count");
    ctx->PSSetShaderResources(0, 1, &srv);
    srv->Release();                           // the view lives on in the context only
    check(refs(sheet) == 1, "fact: a view bound to a context does not count either");
    ctx->ClearState();
    sheet->Release();

    ctx->Release();
    dev->Release();
    printf("\n%d passed, %d failed\n", g_pass, g_fail);
    return g_fail == 0 ? 0 : 1;
}
