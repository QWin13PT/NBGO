// Offline replay of the near-field traced ambient (voxel_nf_cs.hlsl, ADR-0040 U2c) on a plugin snapshot.
//
// The snapshot (src/plugin/mgsvcs_snapshot.h) holds exactly what the pass read in game: depth (COMBINE t11), G-buffer normal
// (SUN t0), Fox's sky map + its cPSObject (SKY_ENCODE t3 / b5), the voxel density volume (vx_dens.bin), last frame's lit grid
// (vx_lit.bin), the pass's scene constants (vx_scene.bin) and parameters (vx_nf_params.bin), and the pass's own outputs (VXOUT).
// This runs the shader on a D3D11 device with the same bindings and writes its two outputs, so (1) the replay can be checked
// against the game's own output and (2) the shader can be changed and re-scored against the offline reference in minutes
// (tools/nf_compare.py).
//
// Usage: nf_emu.exe <snapshot dir> [shader file] [out dir]      (tests\emu\run_nf_emu.bat builds and runs it)

#define _CRT_SECURE_NO_WARNINGS
#include <d3d11.h>
#include <d3dcompiler.h>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <string>
#include <vector>

#pragma comment(lib, "d3d11.lib")
#pragma comment(lib, "d3dcompiler.lib")

struct Tex
{
    std::string fmt;
    UINT w = 0, h = 0;
};
struct Srv
{
    UINT id = 0;
    std::string view;
};

static std::map<UINT, Tex> g_tex;
static std::map<std::string, std::map<UINT, Srv>> g_srv;     // event tag -> slot -> srv
static std::map<std::string, std::map<UINT, std::string>> g_cb;   // event tag -> slot -> file
static std::map<UINT, std::string> g_eventTag;
static std::map<UINT, UINT> g_vxOut;
static std::string g_dir;

static DXGI_FORMAT fmt_of(const std::string& n)
{
    static const std::map<std::string, DXGI_FORMAT> m = {
        { "R16G16B16A16_TYPELESS", DXGI_FORMAT_R16G16B16A16_TYPELESS }, { "R16G16B16A16_FLOAT", DXGI_FORMAT_R16G16B16A16_FLOAT },
        { "R32G8X24_TYPELESS", DXGI_FORMAT_R32G8X24_TYPELESS }, { "R32_FLOAT_X8X24_TYPELESS", DXGI_FORMAT_R32_FLOAT_X8X24_TYPELESS },
        { "B8G8R8A8_TYPELESS", DXGI_FORMAT_B8G8R8A8_TYPELESS }, { "B8G8R8A8_UNORM", DXGI_FORMAT_B8G8R8A8_UNORM },
        { "B8G8R8A8_SRGB", DXGI_FORMAT_B8G8R8A8_UNORM_SRGB }, { "R8G8B8A8_TYPELESS", DXGI_FORMAT_R8G8B8A8_TYPELESS },
        { "R8G8B8A8_UNORM", DXGI_FORMAT_R8G8B8A8_UNORM }, { "R10G10B10A2_UNORM", DXGI_FORMAT_R10G10B10A2_UNORM },
        { "R10G10B10A2_TYPELESS", DXGI_FORMAT_R10G10B10A2_TYPELESS }, { "R32_FLOAT", DXGI_FORMAT_R32_FLOAT },
    };
    std::map<std::string, DXGI_FORMAT>::const_iterator it = m.find(n);
    return it == m.end() ? DXGI_FORMAT_UNKNOWN : it->second;
}

static UINT fmt_bytes(DXGI_FORMAT f)
{
    switch (f)
    {
    case DXGI_FORMAT_R16G16B16A16_TYPELESS:
    case DXGI_FORMAT_R16G16B16A16_FLOAT:
    case DXGI_FORMAT_R32G8X24_TYPELESS: return 8;
    default: return 4;
    }
}

static std::vector<char> read_file(const std::string& name)
{
    std::vector<char> d;
    FILE* f = fopen((g_dir + "\\" + name).c_str(), "rb");
    if (!f)
    {
        printf("missing %s\n", name.c_str());
        return d;
    }
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    d.resize(n);
    fread(d.data(), 1, n, f);
    fclose(f);
    return d;
}

// #include "x.hlsli": the shader's own folder first, then src\shaders\common (the game keeps all of them in one folder)
struct RepoInclude : public ID3DInclude
{
    std::string dir;
    HRESULT __stdcall Open(D3D_INCLUDE_TYPE, LPCSTR name, LPCVOID, LPCVOID* data, UINT* bytes) override
    {
        const std::string tries[2] = { dir + "/" + name, std::string("src/shaders/common/") + name };
        for (const std::string& p : tries)
        {
            FILE* f = fopen(p.c_str(), "rb");
            if (!f)
                continue;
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
        return E_FAIL;
    }
    HRESULT __stdcall Close(LPCVOID data) override
    {
        delete[] static_cast<const char*>(data);
        return S_OK;
    }
};

static ID3D11Device* g_dev;
static ID3D11DeviceContext* g_ctx;

static ID3D11ShaderResourceView* make_srv2d(const std::string& tag, UINT slot, UINT* outW = nullptr, UINT* outH = nullptr)
{
    if (!g_srv[tag].count(slot))
    {
        printf("snapshot has no %s t%u\n", tag.c_str(), slot);
        return nullptr;
    }
    Srv s = g_srv[tag][slot];
    Tex t = g_tex[s.id];
    DXGI_FORMAT res = fmt_of(t.fmt), view = fmt_of(s.view);
    char name[32];
    sprintf(name, "tex_%u.bin", s.id);
    std::vector<char> data = read_file(name);
    if (data.empty() || res == DXGI_FORMAT_UNKNOWN || view == DXGI_FORMAT_UNKNOWN)
    {
        printf("cannot load %s t%u (%s / %s)\n", tag.c_str(), slot, t.fmt.c_str(), s.view.c_str());
        return nullptr;
    }
    D3D11_TEXTURE2D_DESC d = {};
    d.Width = t.w;
    d.Height = t.h;
    d.MipLevels = 1;
    d.ArraySize = 1;
    d.Format = res;
    d.SampleDesc.Count = 1;
    d.Usage = D3D11_USAGE_DEFAULT;
    d.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    D3D11_SUBRESOURCE_DATA init = { data.data(), t.w * fmt_bytes(res), 0 };
    ID3D11Texture2D* tex = nullptr;
    ID3D11ShaderResourceView* srv = nullptr;
    if (FAILED(g_dev->CreateTexture2D(&d, &init, &tex)))
    {
        printf("CreateTexture2D failed for %s t%u\n", tag.c_str(), slot);
        return nullptr;
    }
    D3D11_SHADER_RESOURCE_VIEW_DESC sd = {};
    sd.Format = view;
    sd.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
    sd.Texture2D.MipLevels = 1;
    g_dev->CreateShaderResourceView(tex, &sd, &srv);
    tex->Release();
    if (outW)
        *outW = t.w;
    if (outH)
        *outH = t.h;
    return srv;
}

static ID3D11Buffer* make_cb(const std::vector<char>& data, UINT minBytes)
{
    UINT n = (UINT)data.size();
    if (n < minBytes)
        n = minBytes;
    n = (n + 15) & ~15u;
    std::vector<char> pad(n, 0);
    memcpy(pad.data(), data.data(), data.size());
    D3D11_BUFFER_DESC d = {};
    d.ByteWidth = n;
    d.Usage = D3D11_USAGE_DEFAULT;
    d.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    D3D11_SUBRESOURCE_DATA init = { pad.data(), 0, 0 };
    ID3D11Buffer* b = nullptr;
    g_dev->CreateBuffer(&d, &init, &b);
    return b;
}

int main(int argc, char** argv)
{
    if (argc < 2)
    {
        printf("usage: nf_emu <snapshot dir> [shader file] [out dir]\n");
        return 1;
    }
    g_dir = argv[1];
    std::string shader = argc > 2 ? argv[2] : "src\\shaders\\custom\\voxel_nf_cs.hlsl";
    std::string out = argc > 3 ? argv[3] : g_dir;

    // ---- scene.txt ----
    FILE* f = fopen((g_dir + "\\scene.txt").c_str(), "r");
    if (!f)
    {
        printf("no scene.txt in %s\n", g_dir.c_str());
        return 1;
    }
    char line[1024];
    while (fgets(line, sizeof(line), f))
    {
        char k[32] = {}, a[256] = {}, b[256] = {}, c[256] = {};
        UINT u1 = 0, u2 = 0, u3 = 0, u4 = 0;
        sscanf(line, "%31s", k);
        std::string key = k;
        if (key == "TEX")
        {
            sscanf(line, "TEX %u %255s %u %u", &u1, a, &u2, &u3);
            g_tex[u1].fmt = a;
            g_tex[u1].w = u2;
            g_tex[u1].h = u3;
        }
        else if (key == "EVENT")
        {
            sscanf(line, "EVENT %255s %u", a, &u1);
            g_eventTag[u1] = a;
        }
        else if (key == "SRV")
        {
            sscanf(line, "SRV %u %u %255s %u %255s", &u1, &u2, a, &u3, b);
            Srv s;
            s.id = u3;
            s.view = b;
            g_srv[g_eventTag[u1]][u2] = s;
        }
        else if (key == "CB")
        {
            sscanf(line, "CB %u %255s %u %u %255s", &u1, a, &u2, &u3, c);
            g_cb[g_eventTag[u1]][u2] = c;
        }
        else if (key == "VXOUT")
        {
            sscanf(line, "VXOUT %u %u", &u1, &u2);
            g_vxOut[u1] = u2;
        }
        (void)u4;
    }
    fclose(f);

    // ---- device ----
    D3D_FEATURE_LEVEL fl = D3D_FEATURE_LEVEL_11_0;
    if (FAILED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, &fl, 1, D3D11_SDK_VERSION, &g_dev, nullptr, &g_ctx)))
    {
        printf("no D3D11 device\n");
        return 1;
    }

    UINT fw = 0, fh = 0;
    ID3D11ShaderResourceView* depth = make_srv2d("COMBINE", 11, &fw, &fh);
    ID3D11ShaderResourceView* normal = make_srv2d("SUN", 0);
    ID3D11ShaderResourceView* sky = make_srv2d("SKY_ENCODE", 3);
    if (!depth || !normal || !sky)
        return 1;
    UINT hw = (fw + 1) / 2, hh = (fh + 1) / 2;

    // density volume
    std::vector<char> dens = read_file("vx_dens.bin");
    ID3D11ShaderResourceView* densSrv = nullptr;
    {
        D3D11_TEXTURE3D_DESC d = {};
        d.Width = 128;
        d.Height = 64;
        d.Depth = (UINT)(dens.size() / (128 * 64));
        d.MipLevels = 1;
        d.Format = DXGI_FORMAT_R8_UNORM;
        d.Usage = D3D11_USAGE_DEFAULT;
        d.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        D3D11_SUBRESOURCE_DATA init = { dens.data(), 128, 128 * 64 };
        ID3D11Texture3D* t = nullptr;
        if (dens.empty() || FAILED(g_dev->CreateTexture3D(&d, &init, &t)))
        {
            printf("no density volume (snapshot without voxel data?)\n");
            return 1;
        }
        g_dev->CreateShaderResourceView(t, nullptr, &densSrv);
        t->Release();
    }
    // lit grid (ByteAddressBuffer)
    std::vector<char> lit = read_file("vx_lit.bin");
    ID3D11ShaderResourceView* litSrv = nullptr;
    if (!lit.empty())
    {
        D3D11_BUFFER_DESC d = {};
        d.ByteWidth = (UINT)lit.size();
        d.Usage = D3D11_USAGE_DEFAULT;
        d.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        d.MiscFlags = D3D11_RESOURCE_MISC_BUFFER_ALLOW_RAW_VIEWS;
        D3D11_SUBRESOURCE_DATA init = { lit.data(), 0, 0 };
        ID3D11Buffer* b = nullptr;
        g_dev->CreateBuffer(&d, &init, &b);
        D3D11_SHADER_RESOURCE_VIEW_DESC sd = {};
        sd.Format = DXGI_FORMAT_R32_TYPELESS;
        sd.ViewDimension = D3D11_SRV_DIMENSION_BUFFEREX;
        sd.BufferEx.NumElements = (UINT)lit.size() / 4;
        sd.BufferEx.Flags = D3D11_BUFFEREX_SRV_FLAG_RAW;
        g_dev->CreateShaderResourceView(b, &sd, &litSrv);
        b->Release();
    }

    // constants
    ID3D11Buffer* sceneCb = make_cb(read_file("vx_scene.bin"), 480);
    ID3D11Buffer* skyObjCb = make_cb(read_file(g_cb["SKY_ENCODE"][5]), 208);
    std::vector<char> np = read_file("vx_nf_params.bin");
    ID3D11Buffer* nfCb = make_cb(np, 32);
    float size[4] = { (float)hw, (float)hh, (float)fw, (float)fh };
    std::vector<char> sz(reinterpret_cast<char*>(size), reinterpret_cast<char*>(size) + 16);
    ID3D11Buffer* sizeCb = make_cb(sz, 16);

    // shader (same as the plugin: no defines, O3, includes next to the file)
    ID3DBlob* blob = nullptr;
    ID3DBlob* err = nullptr;
    std::wstring wpath(shader.begin(), shader.end());
    RepoInclude inc;
    inc.dir = shader.substr(0, shader.find_last_of("/\\"));
    if (FAILED(D3DCompileFromFile(wpath.c_str(), nullptr, &inc, "main", "cs_5_0",
            D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &blob, &err)))
    {
        printf("compile failed: %s\n", err ? (const char*)err->GetBufferPointer() : "?");
        return 1;
    }
    ID3D11ComputeShader* cs = nullptr;
    g_dev->CreateComputeShader(blob->GetBufferPointer(), blob->GetBufferSize(), nullptr, &cs);

    // outputs u0 (H, T), u1 (R, fade)
    ID3D11Texture2D* outTex[2] = {};
    ID3D11UnorderedAccessView* outUav[2] = {};
    for (int i = 0; i < 2; ++i)
    {
        D3D11_TEXTURE2D_DESC d = {};
        d.Width = hw;
        d.Height = hh;
        d.MipLevels = 1;
        d.ArraySize = 1;
        d.Format = DXGI_FORMAT_R16G16B16A16_FLOAT;
        d.SampleDesc.Count = 1;
        d.Usage = D3D11_USAGE_DEFAULT;
        d.BindFlags = D3D11_BIND_UNORDERED_ACCESS;
        g_dev->CreateTexture2D(&d, nullptr, &outTex[i]);
        g_dev->CreateUnorderedAccessView(outTex[i], nullptr, &outUav[i]);
    }
    D3D11_SAMPLER_DESC smpd = {};
    smpd.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
    smpd.AddressU = smpd.AddressV = smpd.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
    smpd.MaxLOD = D3D11_FLOAT32_MAX;
    ID3D11SamplerState* smp = nullptr;
    g_dev->CreateSamplerState(&smpd, &smp);

    ID3D11ShaderResourceView* srvs[10] = { depth, normal, nullptr, nullptr, nullptr, densSrv, litSrv, nullptr, nullptr, sky };
    g_ctx->CSSetShaderResources(0, 10, srvs);
    g_ctx->CSSetConstantBuffers(2, 1, &sceneCb);
    g_ctx->CSSetConstantBuffers(10, 1, &skyObjCb);
    g_ctx->CSSetConstantBuffers(12, 1, &nfCb);
    g_ctx->CSSetConstantBuffers(13, 1, &sizeCb);
    g_ctx->CSSetSamplers(0, 1, &smp);
    g_ctx->CSSetShader(cs, nullptr, 0);
    g_ctx->CSSetUnorderedAccessViews(0, 2, outUav, nullptr);
    g_ctx->Dispatch((hw + 7) / 8, (hh + 7) / 8, 1);

    // read back
    for (int i = 0; i < 2; ++i)
    {
        D3D11_TEXTURE2D_DESC d = {};
        outTex[i]->GetDesc(&d);
        d.Usage = D3D11_USAGE_STAGING;
        d.BindFlags = 0;
        d.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        ID3D11Texture2D* st = nullptr;
        g_dev->CreateTexture2D(&d, nullptr, &st);
        g_ctx->CopyResource(st, outTex[i]);
        D3D11_MAPPED_SUBRESOURCE m = {};
        g_ctx->Map(st, 0, D3D11_MAP_READ, 0, &m);
        std::string path = out + (i == 0 ? "\\nf_emu_B.bin" : "\\nf_emu_R.bin");
        FILE* o = fopen(path.c_str(), "wb");
        for (UINT y = 0; y < hh; ++y)
            fwrite(static_cast<const char*>(m.pData) + (size_t)y * m.RowPitch, 1, (size_t)hw * 8, o);
        fclose(o);
        g_ctx->Unmap(st, 0);
        st->Release();
    }
    printf("nf_emu: %ux%u half-res, outputs written to %s (game outputs: VXOUT %s)\n", hw, hh, out.c_str(),
        g_vxOut.count(1) ? "present" : "missing");
    return 0;
}
