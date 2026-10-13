// Sun-light emulator (ADR-0032). Replays Fox's sun pass from an exported RenderDoc draw
// (captures/emu/<capture>/, first draw whose PS is 94ebfb.. or 88bb76..) twice on the real GPU:
//   1. with Fox's own DXBC pixel shader,
//   2. with our copy (src/shaders/custom/sun_light_ps.hlsl), compiled here with the same macros the plugin uses,
// into cleared RGBA16F targets (no blend, no depth/stencil), and compares both outputs. Mode 0 (Fox's maths) must
// match; mode 1 (soft shadows) is judged by eye on the written images.
//
// Usage: sun_emu.exe <capture> <out dir>   env: EMU_SUN_MODE (0/1), EMU_SUN_SOFT, EMU_SUN_MAXPEN, EMU_SUN_CONTRAST,
//        EMU_SUN_NB, EMU_SUN_NF, EMU_SUN_BIAS, EMU_SUN_ES (0/1; default: as the exported draw)
// Writes <out>/sun_<capture>_{fox,ours}_{diff,spec}.f32 (RGBA32F) and prints error statistics.

#include <d3d11.h>
#include <d3dcompiler.h>
#include <dxgi.h>
#include <DirectXPackedVector.h>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <string>
#include <vector>
#include <fstream>
#include <sstream>

#pragma comment(lib, "d3d11.lib")
#pragma comment(lib, "dxgi.lib")
#pragma comment(lib, "d3dcompiler.lib")

static ID3D11Device* g_dev = nullptr;
static ID3D11DeviceContext* g_ctx = nullptr;
static std::string g_dir;

class CommonInclude : public ID3DInclude
{
public:
    HRESULT __stdcall Open(D3D_INCLUDE_TYPE, LPCSTR name, LPCVOID, LPCVOID* data, UINT* bytes) override
    {
        std::ifstream f(std::string("src\\shaders\\common\\") + name, std::ios::binary);
        if (!f) return E_FAIL;
        std::string* s = new std::string((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
        *data = s->data();
        *bytes = (UINT)s->size();
        return S_OK;
    }
    HRESULT __stdcall Close(LPCVOID) override { return S_OK; }
};

static std::vector<char> ReadFile(const std::string& name)
{
    std::ifstream f(g_dir + "\\" + name, std::ios::binary);
    if (!f)
    {
        printf("missing %s\n", name.c_str());
        return {};
    }
    return std::vector<char>((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
}

static bool IsBlock(int f) { return (f >= 70 && f <= 84) || (f >= 94 && f <= 99); }
static int BlockBytes(int f) { return (f >= 70 && f <= 72) || (f >= 79 && f <= 81) ? 8 : 16; }
static int Bpp(int f)
{
    if (f >= 1 && f <= 4) return 16;
    if (f >= 5 && f <= 8) return 12;
    if (f >= 9 && f <= 22) return 8;
    if (f >= 23 && f <= 47) return 4;
    if (f >= 48 && f <= 59) return 2;
    if (f >= 60 && f <= 65) return 1;
    return 4;
}
static UINT RowPitch(int f, UINT w) { return IsBlock(f) ? ((w + 3) / 4) * BlockBytes(f) : w * Bpp(f); }
static bool IsDepthTypeless(int f) { return f == 19 || f == 44 || f == 39; }

struct Tex
{
    int fmt = 0, w = 0, h = 0, depth = 1, arr = 1, mips = 1, cube = 0;
    ID3D11Texture2D* tex = nullptr;       // 2D / cube
    ID3D11Texture3D* tex3 = nullptr;      // volume
};
static std::map<int, Tex> g_tex;

static void CreateTex(int id, Tex& t)
{
    std::vector<std::vector<char>> blobs;
    std::vector<D3D11_SUBRESOURCE_DATA> sd;
    for (int s = 0; s < t.arr; ++s)
    {
        for (int m = 0; m < t.mips; ++m)
        {
            UINT mw = (t.w >> m) ? (t.w >> m) : 1;
            UINT mh = (t.h >> m) ? (t.h >> m) : 1;
            char name[96];
            sprintf_s(name, "tex_%d_m%d_s%d.bin", id, m, s);
            blobs.push_back(ReadFile(name));
            D3D11_SUBRESOURCE_DATA x = {};
            x.pSysMem = blobs.back().data();
            x.SysMemPitch = RowPitch(t.fmt, mw);
            x.SysMemSlicePitch = x.SysMemPitch * (IsBlock(t.fmt) ? (mh + 3) / 4 : mh);
            sd.push_back(x);
        }
    }
    bool have = true;
    for (auto& b : blobs) have = have && !b.empty();
    if (t.depth > 1)
    {
        D3D11_TEXTURE3D_DESC d = {};
        d.Width = t.w;
        d.Height = t.h;
        d.Depth = t.depth;
        d.MipLevels = t.mips;
        d.Format = (DXGI_FORMAT)t.fmt;
        d.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        HRESULT hr = g_dev->CreateTexture3D(&d, have ? sd.data() : nullptr, &t.tex3);
        if (FAILED(hr)) printf("CreateTexture3D failed id %d hr %08lx\n", id, hr);
        return;
    }
    D3D11_TEXTURE2D_DESC d = {};
    d.Width = t.w;
    d.Height = t.h;
    d.MipLevels = t.mips;
    d.ArraySize = t.arr;
    d.Format = (DXGI_FORMAT)t.fmt;
    d.SampleDesc.Count = 1;
    d.BindFlags = D3D11_BIND_SHADER_RESOURCE | (IsDepthTypeless(t.fmt) ? D3D11_BIND_DEPTH_STENCIL : 0);
    d.MiscFlags = t.cube ? D3D11_RESOURCE_MISC_TEXTURECUBE : 0;
    HRESULT hr = g_dev->CreateTexture2D(&d, (have && !IsDepthTypeless(t.fmt)) ? sd.data() : nullptr, &t.tex);
    if (FAILED(hr))
    {
        printf("CreateTexture2D failed id %d fmt %d %dx%d hr %08lx\n", id, t.fmt, t.w, t.h, hr);
        return;
    }
    if (have && IsDepthTypeless(t.fmt))
    {
        D3D11_TEXTURE2D_DESC s2 = d;
        s2.BindFlags = 0;
        s2.Usage = D3D11_USAGE_STAGING;
        s2.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
        s2.MiscFlags = 0;
        ID3D11Texture2D* st = nullptr;
        if (SUCCEEDED(g_dev->CreateTexture2D(&s2, sd.data(), &st)))
        {
            g_ctx->CopyResource(t.tex, st);
            st->Release();
        }
    }
}

struct Draw
{
    int eid = 0, count = 0, start = 0, base = 0, inst = 1, startInst = 0, indexed = 1;
    std::string topo, vs, ps;
    struct Cb { std::string stage; int slot; std::string file; };
    std::vector<Cb> cbs;
    struct Layout { std::string name; int idx, fmt, slot, off, perInst, rate; };
    std::vector<Layout> layout;
    struct Vb { int slot, id, stride, off; };
    std::vector<Vb> vbs;
    int ib = 0, ibFmt = 57, ibOff = 0;
    struct Srv { std::string stage; int slot, id, fmt; std::string dim; int firstMip, numMips, firstSlice, numSlices; };
    std::vector<Srv> srvs;
    struct Smp { std::string stage; int slot, minL, magL, mipL, aniso, cmp, au, av, aw, func; float maxAniso, minLod, maxLod; };
    std::vector<Smp> smps;
    float vp[6] = {};
};
static std::vector<Draw> g_draws;

static void Parse()
{
    std::ifstream f(g_dir + "\\scene.txt");
    std::string line;
    Draw cur;
    while (std::getline(f, line))
    {
        std::istringstream s(line);
        std::string k;
        s >> k;
        if (k == "TEX") { int id; Tex t; s >> id >> t.fmt >> t.w >> t.h >> t.depth >> t.arr >> t.mips >> t.cube; g_tex[id] = t; }
        else if (k == "DRAW") { cur = Draw(); s >> cur.eid >> cur.count >> cur.start >> cur.base >> cur.inst >> cur.startInst >> cur.indexed; }
        else if (k == "TOPO") s >> cur.topo;
        else if (k == "SHADER") { std::string st, h; s >> st >> h; (st == "VS" ? cur.vs : cur.ps) = h; }
        else if (k == "CB") { Draw::Cb c; s >> c.stage >> c.slot >> c.file; cur.cbs.push_back(c); }
        else if (k == "LAYOUT") { Draw::Layout l; s >> l.name >> l.idx >> l.fmt >> l.slot >> l.off >> l.perInst >> l.rate; cur.layout.push_back(l); }
        else if (k == "VB") { Draw::Vb v; s >> v.slot >> v.id >> v.stride >> v.off; cur.vbs.push_back(v); }
        else if (k == "IB") s >> cur.ib >> cur.ibFmt >> cur.ibOff;
        else if (k == "SRV") { Draw::Srv v; s >> v.stage >> v.slot >> v.id >> v.fmt >> v.dim >> v.firstMip >> v.numMips >> v.firstSlice >> v.numSlices; cur.srvs.push_back(v); }
        else if (k == "SMP") { Draw::Smp v; s >> v.stage >> v.slot >> v.minL >> v.magL >> v.mipL >> v.aniso >> v.cmp >> v.au >> v.av >> v.aw >> v.func >> v.maxAniso >> v.minLod >> v.maxLod; cur.smps.push_back(v); }
        else if (k == "VIEWPORT") for (int i = 0; i < 6; ++i) s >> cur.vp[i];
        else if (k == "END") g_draws.push_back(cur);
    }
}

static ID3D11Buffer* MakeBuffer(const std::vector<char>& data, UINT bind)
{
    D3D11_BUFFER_DESC bd = {};
    bd.ByteWidth = (UINT)((data.size() + 15) & ~size_t(15));
    bd.BindFlags = bind;
    std::vector<char> padded(bd.ByteWidth, 0);
    memcpy(padded.data(), data.data(), data.size());
    D3D11_SUBRESOURCE_DATA sd = { padded.data(), 0, 0 };
    ID3D11Buffer* b = nullptr;
    g_dev->CreateBuffer(&bd, &sd, &b);
    return b;
}

static ID3D11ShaderResourceView* MakeSrv(const Draw::Srv& v)
{
    auto it = g_tex.find(v.id);
    if (it == g_tex.end() || (!it->second.tex && !it->second.tex3)) return nullptr;
    D3D11_SHADER_RESOURCE_VIEW_DESC d = {};
    int f = v.fmt == 45 ? 46 : (v.fmt == 20 ? 21 : (v.fmt == 40 ? 41 : v.fmt));
    d.Format = (DXGI_FORMAT)f;
    ID3D11Resource* res = it->second.tex3 ? (ID3D11Resource*)it->second.tex3 : (ID3D11Resource*)it->second.tex;
    if (v.dim == "TextureCube") { d.ViewDimension = D3D11_SRV_DIMENSION_TEXTURECUBE; d.TextureCube.MostDetailedMip = v.firstMip; d.TextureCube.MipLevels = v.numMips; }
    else if (v.dim == "Texture3D") { d.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE3D; d.Texture3D.MostDetailedMip = v.firstMip; d.Texture3D.MipLevels = v.numMips; }
    else { d.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D; d.Texture2D.MostDetailedMip = v.firstMip; d.Texture2D.MipLevels = v.numMips; }
    ID3D11ShaderResourceView* s = nullptr;
    if (FAILED(g_dev->CreateShaderResourceView(res, &d, &s)))
        printf("SRV failed tex %d fmt %d dim %s\n", v.id, v.fmt, v.dim.c_str());
    return s;
}

static ID3D11SamplerState* MakeSampler(const Draw::Smp& v)
{
    D3D11_SAMPLER_DESC d = {};
    if (v.aniso) d.Filter = v.cmp ? D3D11_FILTER_COMPARISON_ANISOTROPIC : D3D11_FILTER_ANISOTROPIC;
    else d.Filter = (D3D11_FILTER)((v.cmp ? 0x80 : 0) | (v.minL << 4) | (v.magL << 2) | v.mipL);
    d.AddressU = (D3D11_TEXTURE_ADDRESS_MODE)v.au;
    d.AddressV = (D3D11_TEXTURE_ADDRESS_MODE)v.av;
    d.AddressW = (D3D11_TEXTURE_ADDRESS_MODE)v.aw;
    d.ComparisonFunc = (D3D11_COMPARISON_FUNC)v.func;
    d.MaxAnisotropy = (UINT)(v.maxAniso < 1 ? 1 : (v.maxAniso > 16 ? 16 : v.maxAniso));
    d.MinLOD = v.minLod;
    d.MaxLOD = v.maxLod;
    ID3D11SamplerState* s = nullptr;
    g_dev->CreateSamplerState(&d, &s);
    return s;
}

static ID3DBlob* CompileOurs(const wchar_t* file, const char* target, const D3D_SHADER_MACRO* macros)
{
    CommonInclude inc;
    ID3DBlob* b = nullptr;
    ID3DBlob* e = nullptr;
    if (FAILED(D3DCompileFromFile(file, macros, &inc, "main", target, D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &b, &e)))
    {
        printf("compile failed %ls\n%s\n", file, e ? (const char*)e->GetBufferPointer() : "");
        return nullptr;
    }
    return b;
}

struct Image
{
    int w = 0, h = 0;
    std::vector<float> px;   // RGBA32F
};

static Image ReadBack(ID3D11Texture2D* t)
{
    D3D11_TEXTURE2D_DESC d;
    t->GetDesc(&d);
    d.BindFlags = 0;
    d.Usage = D3D11_USAGE_STAGING;
    d.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    d.MiscFlags = 0;
    ID3D11Texture2D* st = nullptr;
    g_dev->CreateTexture2D(&d, nullptr, &st);
    g_ctx->CopyResource(st, t);
    D3D11_MAPPED_SUBRESOURCE m;
    g_ctx->Map(st, 0, D3D11_MAP_READ, 0, &m);
    Image im;
    im.w = d.Width;
    im.h = d.Height;
    im.px.resize((size_t)im.w * im.h * 4);
    for (int y = 0; y < im.h; ++y)
    {
        const DirectX::PackedVector::HALF* row = (const DirectX::PackedVector::HALF*)((char*)m.pData + (size_t)y * m.RowPitch);
        for (int x = 0; x < im.w * 4; ++x)
            im.px[(size_t)y * im.w * 4 + x] = DirectX::PackedVector::XMConvertHalfToFloat(row[x]);
    }
    g_ctx->Unmap(st, 0);
    st->Release();
    return im;
}

static void SaveF32(const Image& im, const std::string& path)
{
    FILE* f = nullptr;
    fopen_s(&f, path.c_str(), "wb");
    int hdr[2] = { im.w, im.h };
    fwrite(hdr, 4, 2, f);
    fwrite(im.px.data(), 4, im.px.size(), f);
    fclose(f);
}

static void Compare(const char* what, const Image& a, const Image& b)
{
    double sum = 0, maxd = 0, maxRel = 0;
    size_t n = 0, over = 0, bad = 0;
    for (size_t i = 0; i < a.px.size(); i += 4)
    {
        for (int c = 0; c < 3; ++c)
        {
            float x = a.px[i + c], y = b.px[i + c];
            if (!std::isfinite(x) || !std::isfinite(y)) { ++bad; continue; }
            double d = fabs((double)x - y);
            double rel = d / (fabs((double)x) + 1e-3);
            sum += d;
            if (d > maxd) maxd = d;
            if (rel > maxRel) maxRel = rel;
            if (rel > 0.01) ++over;
            ++n;
        }
    }
    printf("%-10s mean abs %.6f  max abs %.5f  max rel %.4f  channels >1%% off: %zu of %zu  non-finite: %zu\n", what,
        n ? sum / n : 0.0, maxd, maxRel, over, n, bad);
}

int main(int argc, char** argv)
{
    std::string cap = argc > 1 ? argv[1] : "light_lantern_table_night_light";
    g_dir = "captures\\emu\\" + cap;
    std::string outDir = argc > 2 ? argv[2] : ".";
    IDXGIFactory1* fac = nullptr;
    CreateDXGIFactory1(__uuidof(IDXGIFactory1), (void**)&fac);
    IDXGIAdapter1* best = nullptr;
    SIZE_T mem = 0;
    for (UINT i = 0;; ++i)
    {
        IDXGIAdapter1* a;
        if (fac->EnumAdapters1(i, &a) != S_OK) break;
        DXGI_ADAPTER_DESC1 d;
        a->GetDesc1(&d);
        if (d.DedicatedVideoMemory > mem) { mem = d.DedicatedVideoMemory; best = a; }
    }
    D3D_FEATURE_LEVEL fl = D3D_FEATURE_LEVEL_11_0;
    if (FAILED(D3D11CreateDevice(best, D3D_DRIVER_TYPE_UNKNOWN, nullptr, getenv("EMU_DEBUG_LAYER") ? D3D11_CREATE_DEVICE_DEBUG : 0, &fl, 1, D3D11_SDK_VERSION, &g_dev, nullptr, &g_ctx)))
    {
        printf("no device\n");
        return 1;
    }
    Parse();
    const Draw* sun = nullptr;
    for (auto& d : g_draws)
        if (d.ps == "ba4c81e1f2d4e250") { if (getenv("EMU_LL_DRAW") == nullptr || atoi(getenv("EMU_LL_DRAW")) == d.eid) { sun = &d; break; } }
    if (!sun) { printf("no sun draw in %s\n", cap.c_str()); return 1; }
    bool es = false;
    if (getenv("EMU_SUN_ES")) es = atoi(getenv("EMU_SUN_ES")) != 0;
    printf("sun draw EID %d PS %s (ES %d), viewport %.0fx%.0f\n", sun->eid, sun->ps.c_str(), es ? 1 : 0, sun->vp[2], sun->vp[3]);
    for (auto& v : sun->srvs) if (g_tex.count(v.id)) CreateTex(v.id, g_tex[v.id]);

    int W = (int)sun->vp[2], H = (int)sun->vp[3];
    ID3D11Texture2D* rt[4];
    ID3D11RenderTargetView* rtv[4];
    for (int i = 0; i < 4; ++i)
    {
        D3D11_TEXTURE2D_DESC d = {};
        d.Width = W;
        d.Height = H;
        d.MipLevels = d.ArraySize = 1;
        d.Format = DXGI_FORMAT_R16G16B16A16_FLOAT;
        d.SampleDesc.Count = 1;
        d.BindFlags = D3D11_BIND_RENDER_TARGET;
        g_dev->CreateTexture2D(&d, nullptr, &rt[i]);
        g_dev->CreateRenderTargetView(rt[i], nullptr, &rtv[i]);
    }

    std::vector<char> vsb = ReadFile("sh_" + sun->vs + ".dxbc"), psb = ReadFile("sh_" + sun->ps + ".dxbc");
    ID3D11VertexShader* vs = nullptr;
    ID3D11PixelShader* foxPs = nullptr;
    g_dev->CreateVertexShader(vsb.data(), vsb.size(), nullptr, &vs);
    g_dev->CreatePixelShader(psb.data(), psb.size(), nullptr, &foxPs);

    char defES[8];
    sprintf_s(defES, "%d", es ? 1 : 0);
    D3D_SHADER_MACRO macros[] = { { "MGSVCS_SUN_ES", defES }, { nullptr, nullptr } };
    ID3DBlob* ob = CompileOurs(L"src\\shaders\\custom\\local_light_ps.hlsl", "ps_5_0", nullptr);
    if (!ob) return 1;
    ID3D11PixelShader* ourPs = nullptr;
    { HRESULT hrp = g_dev->CreatePixelShader(ob->GetBufferPointer(), ob->GetBufferSize(), nullptr, &ourPs); printf("CreatePixelShader ours hr=%08lx ps=%p blob=%zu\n", hrp, (void*)ourPs, (size_t)ob->GetBufferSize()); }

    float sp[12] = {
        getenv("EMU_LL_STRENGTH") ? (float)atof(getenv("EMU_LL_STRENGTH")) : 0.0f,
        getenv("EMU_LL_RAY") ? (float)atof(getenv("EMU_LL_RAY")) : 6.0f,
        getenv("EMU_LL_THICK") ? (float)atof(getenv("EMU_LL_THICK")) : 0.3f,
        getenv("EMU_LL_STEPS") ? (float)atof(getenv("EMU_LL_STEPS")) : 16.0f,
        getenv("EMU_LL_BODY") ? (float)atof(getenv("EMU_LL_BODY")) : 0.3f,
        getenv("EMU_LL_BIAS") ? (float)atof(getenv("EMU_LL_BIAS")) : 0.03f,
        getenv("EMU_LL_DEBUG") ? (float)atof(getenv("EMU_LL_DEBUG")) : 0.0f, 0.0f,
        getenv("EMU_BRDF") ? (float)atof(getenv("EMU_BRDF")) : 0.0f,
        getenv("EMU_SKIN") ? (float)atof(getenv("EMU_SKIN")) : 0.0f,
        getenv("EMU_BURLEY") ? (float)atof(getenv("EMU_BURLEY")) : 0.0f,
        getenv("EMU_GRAZE") ? (float)atof(getenv("EMU_GRAZE")) : 0.0f };
    ID3D11Buffer* sunCb = MakeBuffer(std::vector<char>((char*)sp, (char*)sp + sizeof(sp)), D3D11_BIND_CONSTANT_BUFFER);
    printf("our settings: strength %.2f ray %.2f thick %.2f steps %.0f body %.2f bias %.3f\n", (double)sp[0], (double)sp[1], (double)sp[2], (double)sp[3], (double)sp[4], (double)sp[5]);

    // shared pipeline state: Fox's draw, no blend, no depth/stencil
    std::vector<D3D11_INPUT_ELEMENT_DESC> el;
    for (auto& l : sun->layout)
    {
        D3D11_INPUT_ELEMENT_DESC e = {};
        e.SemanticName = l.name.c_str();
        e.SemanticIndex = l.idx;
        e.Format = (DXGI_FORMAT)l.fmt;
        e.InputSlot = l.slot;
        e.AlignedByteOffset = l.off;
        el.push_back(e);
    }
    ID3D11InputLayout* il = nullptr;
    g_dev->CreateInputLayout(el.data(), (UINT)el.size(), vsb.data(), vsb.size(), &il);
    auto bindCommon = [&]() {
        g_ctx->ClearState();
        g_ctx->IASetInputLayout(il);
        g_ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        for (auto& v : sun->vbs)
        {
            ID3D11Buffer* b = MakeBuffer(ReadFile("buf_" + std::to_string(v.id) + ".bin"), D3D11_BIND_VERTEX_BUFFER);
            UINT stride = v.stride, off = v.off;
            g_ctx->IASetVertexBuffers(v.slot, 1, &b, &stride, &off);
        }
        if (sun->ib)
        {
            ID3D11Buffer* b = MakeBuffer(ReadFile("buf_" + std::to_string(sun->ib) + ".bin"), D3D11_BIND_INDEX_BUFFER);
            g_ctx->IASetIndexBuffer(b, (DXGI_FORMAT)sun->ibFmt, sun->ibOff);
        }
        for (auto& c : sun->cbs)
        {
            ID3D11Buffer* b = MakeBuffer(ReadFile(c.file), D3D11_BIND_CONSTANT_BUFFER);
            if (c.stage == "VS") g_ctx->VSSetConstantBuffers(c.slot, 1, &b); else g_ctx->PSSetConstantBuffers(c.slot, 1, &b);
        }
        for (auto& v : sun->srvs)
        {
            ID3D11ShaderResourceView* s = MakeSrv(v);
            if (v.stage == "VS") g_ctx->VSSetShaderResources(v.slot, 1, &s); else g_ctx->PSSetShaderResources(v.slot, 1, &s);
        }
        for (auto& v : sun->smps)
        {
            ID3D11SamplerState* s = MakeSampler(v);
            if (v.stage == "VS") g_ctx->VSSetSamplers(v.slot, 1, &s); else g_ctx->PSSetSamplers(v.slot, 1, &s);
        }
        g_ctx->VSSetShader(vs, nullptr, 0);
        D3D11_BLEND_DESC bd = {};
        bd.RenderTarget[0].RenderTargetWriteMask = 15;
        bd.RenderTarget[1].RenderTargetWriteMask = 15;
        bd.IndependentBlendEnable = TRUE;
        ID3D11BlendState* bs = nullptr;
        g_dev->CreateBlendState(&bd, &bs);
        float bf[4] = {};
        g_ctx->OMSetBlendState(bs, bf, 0xffffffff);
        D3D11_DEPTH_STENCIL_DESC dd = {};
        ID3D11DepthStencilState* dss = nullptr;
        g_dev->CreateDepthStencilState(&dd, &dss);
        g_ctx->OMSetDepthStencilState(dss, 0);
        D3D11_RASTERIZER_DESC rd = {};
        rd.FillMode = D3D11_FILL_SOLID;
        rd.CullMode = D3D11_CULL_NONE;
        rd.DepthClipEnable = TRUE;
        ID3D11RasterizerState* rs = nullptr;
        g_dev->CreateRasterizerState(&rd, &rs);
        g_ctx->RSSetState(rs);
        D3D11_VIEWPORT vp = { sun->vp[0], sun->vp[1], sun->vp[2], sun->vp[3], sun->vp[4], sun->vp[5] };
        g_ctx->RSSetViewports(1, &vp);
    };
    auto run = [&](ID3D11PixelShader* ps, ID3D11RenderTargetView* r0, ID3D11RenderTargetView* r1, bool ours) {
        bindCommon();
        g_ctx->PSSetShader(ps, nullptr, 0);
        if (ours) g_ctx->PSSetConstantBuffers(12, 1, &sunCb);
        float zero[4] = {};
        g_ctx->ClearRenderTargetView(r0, zero);
        g_ctx->ClearRenderTargetView(r1, zero);
        ID3D11RenderTargetView* rs2[2] = { r0, r1 };
        g_ctx->OMSetRenderTargets(2, rs2, nullptr);
        if (sun->indexed) g_ctx->DrawIndexedInstanced(sun->count, sun->inst, sun->start, sun->base, sun->startInst);
        else g_ctx->DrawInstanced(sun->count, sun->inst, sun->start, sun->startInst);
    };
    if (getenv("EMU_OURS_FIRST")) run(ourPs, rtv[2], rtv[3], true);
    run(foxPs, rtv[0], rtv[1], false);
    // Fox's reference with the same blend-free state, then ours (twice: first run warms nothing, kept simple)
    run(getenv("EMU_FOX_AS_OURS") ? foxPs : ourPs, rtv[2], rtv[3], true);
    if (getenv("EMU_DEBUG_LAYER"))
    {
        ID3D11InfoQueue* iq = nullptr;
        if (SUCCEEDED(g_dev->QueryInterface(__uuidof(ID3D11InfoQueue), (void**)&iq)))
        {
            UINT64 n = iq->GetNumStoredMessages();
            printf("debug layer messages: %llu\n", (unsigned long long)n);
            for (UINT64 i = 0; i < n && i < 12; ++i)
            {
                SIZE_T len = 0;
                iq->GetMessage(i, nullptr, &len);
                D3D11_MESSAGE* m = (D3D11_MESSAGE*)malloc(len);
                iq->GetMessage(i, m, &len);
                printf("  %s\n", m->pDescription);
                free(m);
            }
        }
        else printf("no info queue (graphics tools not installed?)\n");
    }
    Image foxD = ReadBack(rt[0]), foxS = ReadBack(rt[1]), ourD = ReadBack(rt[2]), ourS = ReadBack(rt[3]);
    std::string base = outDir + "\\sun_" + cap;
    SaveF32(foxD, base + "_fox_diff.f32");
    SaveF32(foxS, base + "_fox_spec.f32");
    SaveF32(ourD, base + "_ours_diff.f32");
    SaveF32(ourS, base + "_ours_spec.f32");
    Compare("diffuse", foxD, ourD);
    Compare("specular", foxS, ourS);

    // EMU_SHAFTS=1: the half-res light-shaft pass (src/shaders/custom/sun_shafts_cs.hlsl) on the same frame
    if (getenv("EMU_SHAFTS"))
    {
        ID3DBlob* cb = CompileOurs(L"src\\shaders\\custom\\sun_shafts_cs.hlsl", "cs_5_0", nullptr);
        if (!cb) return 1;
        ID3D11ComputeShader* cs = nullptr;
        g_dev->CreateComputeShader(cb->GetBufferPointer(), cb->GetBufferSize(), nullptr, &cs);
        int hw = (W + 1) / 2, hh = (H + 1) / 2;
        D3D11_TEXTURE2D_DESC od = {};
        od.Width = hw;
        od.Height = hh;
        od.MipLevels = od.ArraySize = 1;
        od.Format = DXGI_FORMAT_R16G16B16A16_FLOAT;
        od.SampleDesc.Count = 1;
        od.BindFlags = D3D11_BIND_UNORDERED_ACCESS;
        ID3D11Texture2D* ot = nullptr;
        g_dev->CreateTexture2D(&od, nullptr, &ot);
        ID3D11UnorderedAccessView* uav = nullptr;
        g_dev->CreateUnorderedAccessView(ot, nullptr, &uav);
        float shp[32] = {};
        shp[24] = getenv("EMU_SHAFT_INT") ? (float)atof(getenv("EMU_SHAFT_INT")) : 1.0f;
        shp[25] = getenv("EMU_SHAFT_SIGMA") ? (float)atof(getenv("EMU_SHAFT_SIGMA")) : 0.0015f;
        shp[26] = getenv("EMU_SHAFT_G") ? (float)atof(getenv("EMU_SHAFT_G")) : 0.6f;
        shp[27] = getenv("EMU_SHAFT_DIST") ? (float)atof(getenv("EMU_SHAFT_DIST")) : 100.0f;
        shp[28] = getenv("EMU_SHAFT_STEPS") ? (float)atof(getenv("EMU_SHAFT_STEPS")) : 24.0f;
        ID3D11Buffer* pcb = MakeBuffer(std::vector<char>((char*)shp, (char*)shp + sizeof(shp)), D3D11_BIND_CONSTANT_BUFFER);
        float sz[4] = { (float)hw, (float)hh, (float)W, (float)H };
        ID3D11Buffer* scb = MakeBuffer(std::vector<char>((char*)sz, (char*)sz + sizeof(sz)), D3D11_BIND_CONSTANT_BUFFER);
        ID3D11Buffer* sceneCb = nullptr;
        ID3D11Buffer* lightCb = nullptr;
        for (auto& c : sun->cbs)
        {
            if (c.stage == "PS" && c.slot == 2) sceneCb = MakeBuffer(ReadFile(c.file), D3D11_BIND_CONSTANT_BUFFER);
            if (c.stage == "PS" && c.slot == 3) lightCb = MakeBuffer(ReadFile(c.file), D3D11_BIND_CONSTANT_BUFFER);
        }
        ID3D11ShaderResourceView* depthSrv = nullptr;
        ID3D11ShaderResourceView* shadowSrv = nullptr;
        ID3D11SamplerState* cmpSmp = nullptr;
        for (auto& v : sun->srvs)
        {
            if (v.stage == "PS" && v.slot == 2) depthSrv = MakeSrv(v);
            if (v.stage == "PS" && v.slot == 3) shadowSrv = MakeSrv(v);
        }
        for (auto& v : sun->smps)
            if (v.stage == "PS" && v.slot == 15) cmpSmp = MakeSampler(v);
        ID3D11ShaderResourceView* srvs[2] = { depthSrv, shadowSrv };
        D3D11_QUERY_DESC qd = { D3D11_QUERY_TIMESTAMP_DISJOINT, 0 };
        ID3D11Query *dj = nullptr, *t0 = nullptr, *t1 = nullptr;
        g_dev->CreateQuery(&qd, &dj);
        qd.Query = D3D11_QUERY_TIMESTAMP;
        g_dev->CreateQuery(&qd, &t0);
        g_dev->CreateQuery(&qd, &t1);
        g_ctx->ClearState();
        g_ctx->CSSetShader(cs, nullptr, 0);
        g_ctx->CSSetConstantBuffers(2, 1, &sceneCb);
        g_ctx->CSSetConstantBuffers(12, 1, &pcb);   // shp[24..] = row 6, shp[28..] = row 7
        g_ctx->CSSetConstantBuffers(13, 1, &scb);
        g_ctx->CSSetConstantBuffers(11, 1, &lightCb);
        g_ctx->CSSetShaderResources(0, 2, srvs);
        g_ctx->CSSetSamplers(0, 1, &cmpSmp);
        g_ctx->CSSetUnorderedAccessViews(0, 1, &uav, nullptr);
        g_ctx->Begin(dj);
        g_ctx->End(t0);
        for (int i = 0; i < 10; ++i) g_ctx->Dispatch((hw + 7) / 8, (hh + 7) / 8, 1);
        g_ctx->End(t1);
        g_ctx->End(dj);
        D3D11_QUERY_DATA_TIMESTAMP_DISJOINT dd;
        UINT64 a = 0, b = 0;
        while (g_ctx->GetData(dj, &dd, sizeof(dd), 0) != S_OK) {}
        while (g_ctx->GetData(t0, &a, sizeof(a), 0) != S_OK) {}
        while (g_ctx->GetData(t1, &b, sizeof(b), 0) != S_OK) {}
        printf("shafts pass: %.3f ms per dispatch (%dx%d half res, %.0f steps)\n", (double)(b - a) / dd.Frequency * 1000.0 / 10.0, hw, hh, shp[28]);
        Image sh = ReadBack(ot);
        SaveF32(sh, base + "_shafts.f32");
    }

    // timing of our pass alone (GPU, 20 draws)
    {
        D3D11_QUERY_DESC qd = { D3D11_QUERY_TIMESTAMP_DISJOINT, 0 };
        ID3D11Query *dj = nullptr, *t0 = nullptr, *t1 = nullptr;
        g_dev->CreateQuery(&qd, &dj);
        qd.Query = D3D11_QUERY_TIMESTAMP;
        g_dev->CreateQuery(&qd, &t0);
        g_dev->CreateQuery(&qd, &t1);
        for (int which = 0; which < 2; ++which)
        {
            bindCommon();
            g_ctx->PSSetShader(which ? ourPs : foxPs, nullptr, 0);
            if (which) g_ctx->PSSetConstantBuffers(12, 1, &sunCb);
            ID3D11RenderTargetView* rs2[2] = { rtv[which ? 2 : 0], rtv[which ? 3 : 1] };
            g_ctx->OMSetRenderTargets(2, rs2, nullptr);
            g_ctx->Begin(dj);
            g_ctx->End(t0);
            for (int i = 0; i < 20; ++i)
            {
                if (sun->indexed) g_ctx->DrawIndexedInstanced(sun->count, sun->inst, sun->start, sun->base, sun->startInst);
                else g_ctx->DrawInstanced(sun->count, sun->inst, sun->start, sun->startInst);
            }
            g_ctx->End(t1);
            g_ctx->End(dj);
            D3D11_QUERY_DATA_TIMESTAMP_DISJOINT dd;
            UINT64 a = 0, b = 0;
            while (g_ctx->GetData(dj, &dd, sizeof(dd), 0) != S_OK) {}
            while (g_ctx->GetData(t0, &a, sizeof(a), 0) != S_OK) {}
            while (g_ctx->GetData(t1, &b, sizeof(b), 0) != S_OK) {}
            printf("%s sun pass: %.3f ms per draw (%dx%d)\n", which ? "ours" : "Fox ", dd.Disjoint ? -1.0 : (double)(b - a) / dd.Frequency * 1000.0 / 20.0, W, H);
        }
    }
    printf("DONE_SUN_EMU\n");
    return 0;
}
