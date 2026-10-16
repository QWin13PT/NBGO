// Offline preview of the crosshair hitmarker (side project, analysis/hitmarker_recon.md): runs the shader the game will
// run (src/shaders/common/hitmarker.hlsli, via tests/hitmarker_preview_cs.hlsl) on a hardware D3D11 device, over
// screenshots, for scripted event timelines at 60 fps.
//   input : <dir>/bg_<name>.rgba   (u32 width, u32 height, then RGBA8; written by tests/hitmarker_preview.py prep)
//   output: <dir>/hm_<bg>_<scenario>_<frame>.rgba   centre crop (u32 w, u32 h, RGBA8), one per frame
// Build + run: tests\run_hitmarker_preview.bat <screenshot.jpg> [more.jpg ...]
#include <d3d11.h>
#include <d3dcompiler.h>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>
#include <windows.h>

#pragma comment(lib, "d3d11.lib")
#pragma comment(lib, "d3dcompiler.lib")

static ID3D11Device* g_dev = nullptr;
static ID3D11DeviceContext* g_ctx = nullptr;

enum { HIT = 0, HEADSHOT = 1, KILL = 2, NONLETHAL = 3, MAX_EVENTS = 4 };

// mirrors cbuffer HitmarkerCB in hitmarker.hlsli
struct HitmarkerCB
{
    float center[2], scale, opacity;
    float thickness, gap, length, outline;
    float outlineAlpha, pop, popTime, hold;
    float fade, killScale, killHold, killFade;
    float echoSpeed, echoTime, pad0[2];
    float color[4][4];
    float event[MAX_EVENTS][4];
};
static_assert(sizeof(HitmarkerCB) % 16 == 0, "cbuffer size");

// defaults the plugin will start from ([hitmarker] in mgsvcs.ini later)
static void Defaults(HitmarkerCB& c)
{
    memset(&c, 0, sizeof(c));
    c.opacity = 1.0f;
    c.thickness = 2.2f;
    c.gap = 9.0f;
    c.length = 9.0f;
    c.outline = 1.0f;
    c.outlineAlpha = 0.55f;
    c.pop = 4.0f;
    c.popTime = 0.08f;
    c.hold = 0.08f;
    c.fade = 0.17f;
    c.killScale = 1.25f;
    c.killHold = 0.18f;
    c.killFade = 0.32f;
    c.echoSpeed = 60.0f;
    c.echoTime = 0.18f;
    const float cols[4][3] = { { 1.0f, 1.0f, 1.0f },      // hit: white
                               { 1.0f, 0.82f, 0.30f },    // headshot: gold
                               { 1.0f, 0.18f, 0.12f },    // kill: red
                               { 0.45f, 0.80f, 1.0f } };  // non-lethal: blue
    for (int k = 0; k < 4; ++k)
    {
        c.color[k][0] = cols[k][0];
        c.color[k][1] = cols[k][1];
        c.color[k][2] = cols[k][2];
        c.color[k][3] = 1.0f;
    }
}

struct Ev { float time; int kind; };
struct Scenario { const char* name; float duration; std::vector<Ev> events; };

static std::vector<Scenario> Scenarios()
{
    return {
        { "hit", 0.40f, { { 0.0f, HIT } } },
        { "headshot", 0.45f, { { 0.0f, HEADSHOT } } },
        { "kill", 0.60f, { { 0.0f, KILL } } },
        { "nonlethal", 0.40f, { { 0.0f, NONLETHAL } } },
        // rifle burst: three body hits 100 ms apart, then the kill shot
        { "burst", 0.90f, { { 0.0f, HIT }, { 0.1f, HIT }, { 0.2f, HIT }, { 0.3f, KILL } } },
    };
}

// the last MAX_EVENTS events that have started by time t, oldest first (what the plugin's ring buffer will hold)
static void FillEvents(HitmarkerCB& c, const Scenario& s, float t)
{
    std::vector<Ev> live;
    for (const Ev& e : s.events)
        if (e.time <= t + 1e-5f)
            live.push_back(e);
    if (live.size() > MAX_EVENTS)
        live.erase(live.begin(), live.end() - MAX_EVENTS);
    memset(c.event, 0, sizeof(c.event));
    for (size_t i = 0; i < live.size(); ++i)
    {
        c.event[i][0] = t - live[i].time;
        c.event[i][1] = (float)live[i].kind;
        c.event[i][2] = 1.0f;
    }
}

struct Inc : ID3DInclude
{
    HRESULT __stdcall Open(D3D_INCLUDE_TYPE, LPCSTR name, LPCVOID, LPCVOID* data, UINT* bytes) override
    {
        const char* roots[] = { "tests/", "src/shaders/custom/", "src/shaders/common/" };
        for (const char* r : roots)
        {
            std::string path = std::string(r) + name;
            FILE* f = nullptr;
            if (fopen_s(&f, path.c_str(), "rb") == 0 && f)
            {
                fseek(f, 0, SEEK_END);
                long n = ftell(f);
                fseek(f, 0, SEEK_SET);
                char* buf = new char[n];
                fread(buf, 1, n, f);
                fclose(f);
                *data = buf;
                *bytes = (UINT)n;
                return S_OK;
            }
        }
        return E_FAIL;
    }
    HRESULT __stdcall Close(LPCVOID data) override
    {
        delete[] (const char*)data;
        return S_OK;
    }
};
static Inc g_inc;

static bool ReadRgba(const std::string& path, UINT& w, UINT& h, std::vector<unsigned char>& px)
{
    FILE* f = nullptr;
    if (fopen_s(&f, path.c_str(), "rb") != 0 || !f)
        return false;
    fread(&w, 4, 1, f);
    fread(&h, 4, 1, f);
    px.resize((size_t)w * h * 4);
    size_t got = fread(px.data(), 1, px.size(), f);
    fclose(f);
    return got == px.size();
}

int main(int argc, char** argv)
{
    if (argc < 2)
    {
        printf("usage: hitmarker_preview <dir>\n");
        return 1;
    }
    std::string dir = argv[1];

    D3D_FEATURE_LEVEL fl = D3D_FEATURE_LEVEL_11_0;
    if (FAILED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, &fl, 1, D3D11_SDK_VERSION, &g_dev, nullptr, &g_ctx)))
    {
        printf("no D3D11 device\n");
        return 1;
    }

    ID3DBlob* blob = nullptr;
    ID3DBlob* err = nullptr;
    if (FAILED(D3DCompileFromFile(L"tests/hitmarker_preview_cs.hlsl", nullptr, &g_inc, "main", "cs_5_0",
            D3DCOMPILE_OPTIMIZATION_LEVEL3 | D3DCOMPILE_WARNINGS_ARE_ERRORS, 0, &blob, &err)))
    {
        printf("compile failed\n%s\n", err ? (const char*)err->GetBufferPointer() : "");
        return 1;
    }
    ID3D11ComputeShader* cs = nullptr;
    g_dev->CreateComputeShader(blob->GetBufferPointer(), blob->GetBufferSize(), nullptr, &cs);

    D3D11_BUFFER_DESC bd = {};
    bd.ByteWidth = sizeof(HitmarkerCB);
    bd.Usage = D3D11_USAGE_DEFAULT;
    bd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    ID3D11Buffer* cb = nullptr;
    g_dev->CreateBuffer(&bd, nullptr, &cb);

    WIN32_FIND_DATAA fd;
    HANDLE fh = FindFirstFileA((dir + "\\bg_*.rgba").c_str(), &fd);
    if (fh == INVALID_HANDLE_VALUE)
    {
        printf("no bg_*.rgba in %s\n", dir.c_str());
        return 1;
    }
    int written = 0;
    do
    {
        std::string file = fd.cFileName;
        std::string bgName = file.substr(3, file.size() - 3 - 5);
        UINT w = 0, h = 0;
        std::vector<unsigned char> px;
        if (!ReadRgba(dir + "\\" + file, w, h, px))
        {
            printf("bad %s\n", file.c_str());
            return 1;
        }

        D3D11_TEXTURE2D_DESC td = {};
        td.Width = w;
        td.Height = h;
        td.MipLevels = 1;
        td.ArraySize = 1;
        td.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
        td.SampleDesc.Count = 1;
        td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        D3D11_SUBRESOURCE_DATA init = { px.data(), w * 4, 0 };
        ID3D11Texture2D* bgTex = nullptr;
        g_dev->CreateTexture2D(&td, &init, &bgTex);
        ID3D11ShaderResourceView* bgSrv = nullptr;
        g_dev->CreateShaderResourceView(bgTex, nullptr, &bgSrv);

        td.BindFlags = D3D11_BIND_UNORDERED_ACCESS;
        ID3D11Texture2D* outTex = nullptr;
        g_dev->CreateTexture2D(&td, nullptr, &outTex);
        ID3D11UnorderedAccessView* outUav = nullptr;
        g_dev->CreateUnorderedAccessView(outTex, nullptr, &outUav);

        // centre crop, read back per frame
        const UINT crop = (UINT)(240.0f * h / 1080.0f) & ~1u;
        const UINT cx0 = w / 2 - crop / 2, cy0 = h / 2 - crop / 2;
        td.Width = crop;
        td.Height = crop;
        td.BindFlags = 0;
        td.Usage = D3D11_USAGE_STAGING;
        td.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        ID3D11Texture2D* stage = nullptr;
        g_dev->CreateTexture2D(&td, nullptr, &stage);

        HitmarkerCB c;
        Defaults(c);
        c.center[0] = w * 0.5f;
        c.center[1] = h * 0.5f;
        c.scale = h / 1080.0f;

        for (const Scenario& s : Scenarios())
        {
            int frames = (int)(s.duration * 60.0f + 0.5f);
            for (int f = 0; f < frames; ++f)
            {
                FillEvents(c, s, f / 60.0f);
                g_ctx->UpdateSubresource(cb, 0, nullptr, &c, 0, 0);
                g_ctx->CSSetShader(cs, nullptr, 0);
                g_ctx->CSSetConstantBuffers(0, 1, &cb);
                g_ctx->CSSetShaderResources(0, 1, &bgSrv);
                g_ctx->CSSetUnorderedAccessViews(0, 1, &outUav, nullptr);
                g_ctx->Dispatch((w + 7) / 8, (h + 7) / 8, 1);
                ID3D11UnorderedAccessView* nullUav = nullptr;
                g_ctx->CSSetUnorderedAccessViews(0, 1, &nullUav, nullptr);

                D3D11_BOX box = { cx0, cy0, 0, cx0 + crop, cy0 + crop, 1 };
                g_ctx->CopySubresourceRegion(stage, 0, 0, 0, 0, outTex, 0, &box);
                D3D11_MAPPED_SUBRESOURCE m;
                g_ctx->Map(stage, 0, D3D11_MAP_READ, 0, &m);
                char name[512];
                sprintf_s(name, "%s\\hm_%s_%s_%03d.rgba", dir.c_str(), bgName.c_str(), s.name, f);
                FILE* o = nullptr;
                if (fopen_s(&o, name, "wb") == 0 && o)
                {
                    fwrite(&crop, 4, 1, o);
                    fwrite(&crop, 4, 1, o);
                    for (UINT y = 0; y < crop; ++y)
                        fwrite((const unsigned char*)m.pData + (size_t)y * m.RowPitch, 1, crop * 4, o);
                    fclose(o);
                    ++written;
                }
                g_ctx->Unmap(stage, 0);
            }
        }
        printf("%s: %ux%u, crop %u\n", bgName.c_str(), w, h, crop);
        stage->Release();
        outUav->Release();
        outTex->Release();
        bgSrv->Release();
        bgTex->Release();
    } while (FindNextFileA(fh, &fd));
    FindClose(fh);
    printf("wrote %d frames\n", written);
    return written ? 0 : 1;
}
