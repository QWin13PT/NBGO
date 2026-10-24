// Water frame emulator (ADR-0031 river v2). Rebuilds an exported range of a RenderDoc capture
// (tools/rdc_export_draws.py -> captures/emu/<capture>/) on the real GPU: Fox's own shaders, meshes,
// textures, constant buffers and states, drawn over the frame as it was before the first exported draw.
// Milestone 1: output identical to RenderDoc's (ref_after.bin). Then our river work is inserted here
// and judged against Fox before any in-game build.
//
// Build + run: tests\emu\run_water_emu.bat [capture name]
// Writes captures/results/emu_<capture>_{before,fox,ours,diff}.png (raw .bgra + tests/emu/emu_png.py).

#include <d3d11.h>
#include <d3dcompiler.h>
#include <dxgi.h>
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

// ---------------------------------------------------------------- our shaders (3D river)
// Includes resolve from src/shaders/common (as the plugin's flat mgsvcs_shaders folder does).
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

static ID3DBlob* CompileOurs(const wchar_t* file, const char* target, const D3D_SHADER_MACRO* macros = nullptr, const char* entry = "main")
{
    CommonInclude inc;
    ID3DBlob* b = nullptr;
    ID3DBlob* e = nullptr;
    if (FAILED(D3DCompileFromFile(file, macros, &inc, entry, target, D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &b, &e)))
    {
        printf("compile failed %ls\n%s\n", file, e ? (const char*)e->GetBufferPointer() : "");
        return nullptr;
    }
    return b;
}
static ID3D11DeviceContext* g_ctx = nullptr;
static ID3D11ShaderResourceView* g_emuWakeSrv = nullptr;   // EMU_R3_WAKE: the wake field, also fed to the caustics surface map
static std::string g_dir;
static double g_emuGpuMs = 0.0;     // EMU_GPU_TIME
static UINT64 g_emuGpuPx = 0;
static int g_emuGpuDraws = 0;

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

// ---------------------------------------------------------------- formats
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
    if (f >= 85 && f <= 93) return 4;
    return 4;
}
static UINT RowPitch(int f, UINT w) { return IsBlock(f) ? ((w + 3) / 4) * BlockBytes(f) : w * Bpp(f); }
static UINT Rows(int f, UINT h) { return IsBlock(f) ? (h + 3) / 4 : h; }
static bool IsDepthTypeless(int f) { return f == 19 || f == 44 || f == 39; }

struct Tex
{
    int fmt = 0, w = 0, h = 0, depth = 1, arr = 1, mips = 1, cube = 0;
    ID3D11Texture2D* tex = nullptr;
};
static std::map<int, Tex> g_tex;

static void CreateTex(int id, Tex& t, bool rtv)
{
    D3D11_TEXTURE2D_DESC d = {};
    d.Width = t.w;
    d.Height = t.h;
    d.MipLevels = t.mips;
    d.ArraySize = t.arr;
    d.Format = (DXGI_FORMAT)t.fmt;
    d.SampleDesc.Count = 1;
    d.Usage = D3D11_USAGE_DEFAULT;
    d.BindFlags = D3D11_BIND_SHADER_RESOURCE | (IsDepthTypeless(t.fmt) ? D3D11_BIND_DEPTH_STENCIL : 0) |
        (rtv ? D3D11_BIND_RENDER_TARGET : 0);
    d.MiscFlags = t.cube ? D3D11_RESOURCE_MISC_TEXTURECUBE : 0;
    std::vector<std::vector<char>> blobs;
    std::vector<D3D11_SUBRESOURCE_DATA> sd;
    for (int s = 0; s < t.arr; ++s)
    {
        for (int m = 0; m < t.mips; ++m)
        {
            UINT mw = t.w >> m ? t.w >> m : 1;
            char name[96];
            sprintf_s(name, "tex_%d_m%d_s%d.bin", id, m, s);
            blobs.push_back(ReadFile(name));
            D3D11_SUBRESOURCE_DATA x = {};
            x.pSysMem = blobs.back().data();
            x.SysMemPitch = RowPitch(t.fmt, mw);
            sd.push_back(x);
        }
    }
    bool have = true;
    for (auto& b : blobs) have = have && !b.empty();
    // depth-stencil formats cannot take initial data: upload through a staging copy instead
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

// ---------------------------------------------------------------- scene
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
    int blend[8] = {};
    int depth[11] = {};
    std::string fill, cull;
    int ccw = 0, clip = 1;
    float vp[6] = {};
    int rtv = 0, rtvFmt = 0, dsv = 0, dsvFmt = 0;
};
static std::vector<Draw> g_draws;
static int g_target = 0, g_targetFmt = 0, g_tw = 0, g_th = 0;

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
        if (k == "TEX")
        {
            int id;
            Tex t;
            s >> id >> t.fmt >> t.w >> t.h >> t.depth >> t.arr >> t.mips >> t.cube;
            g_tex[id] = t;
        }
        else if (k == "DRAW") { cur = Draw(); s >> cur.eid >> cur.count >> cur.start >> cur.base >> cur.inst >> cur.startInst >> cur.indexed; }
        else if (k == "TOPO") s >> cur.topo;
        else if (k == "SHADER") { std::string st, h; s >> st >> h; (st == "VS" ? cur.vs : cur.ps) = h; }
        else if (k == "CB") { Draw::Cb c; s >> c.stage >> c.slot >> c.file; cur.cbs.push_back(c); }
        else if (k == "LAYOUT") { Draw::Layout l; s >> l.name >> l.idx >> l.fmt >> l.slot >> l.off >> l.perInst >> l.rate; cur.layout.push_back(l); }
        else if (k == "VB") { Draw::Vb v; s >> v.slot >> v.id >> v.stride >> v.off; cur.vbs.push_back(v); }
        else if (k == "IB") s >> cur.ib >> cur.ibFmt >> cur.ibOff;
        else if (k == "SRV") { Draw::Srv v; s >> v.stage >> v.slot >> v.id >> v.fmt >> v.dim >> v.firstMip >> v.numMips >> v.firstSlice >> v.numSlices; cur.srvs.push_back(v); }
        else if (k == "SMP") { Draw::Smp v; s >> v.stage >> v.slot >> v.minL >> v.magL >> v.mipL >> v.aniso >> v.cmp >> v.au >> v.av >> v.aw >> v.func >> v.maxAniso >> v.minLod >> v.maxLod; cur.smps.push_back(v); }
        else if (k == "BLEND") for (int i = 0; i < 8; ++i) s >> cur.blend[i];
        else if (k == "DEPTH") for (int i = 0; i < 11; ++i) s >> cur.depth[i];
        else if (k == "RAST") s >> cur.fill >> cur.cull >> cur.ccw >> cur.clip;
        else if (k == "VIEWPORT") for (int i = 0; i < 6; ++i) s >> cur.vp[i];
        else if (k == "RTV") s >> cur.rtv >> cur.rtvFmt;
        else if (k == "DSV") s >> cur.dsv >> cur.dsvFmt;
        else if (k == "END") g_draws.push_back(cur);
        else if (k == "TARGET") s >> g_target >> g_targetFmt >> g_tw >> g_th;
    }
}

static D3D11_PRIMITIVE_TOPOLOGY Topo(const std::string& t)
{
    if (t == "TriangleStrip") return D3D11_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP;
    if (t == "LineList") return D3D11_PRIMITIVE_TOPOLOGY_LINELIST;
    if (t == "PointList") return D3D11_PRIMITIVE_TOPOLOGY_POINTLIST;
    return D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST;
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
    if (it == g_tex.end() || it->second.tex == nullptr) return nullptr;
    D3D11_SHADER_RESOURCE_VIEW_DESC d = {};
    // RenderDoc reports depth views by their depth format; an SRV needs the readable variant.
    int f = v.fmt == 45 ? 46 : (v.fmt == 20 ? 21 : (v.fmt == 40 ? 41 : v.fmt));
    d.Format = (DXGI_FORMAT)f;
    if (v.dim == "TextureCube")
    {
        d.ViewDimension = D3D11_SRV_DIMENSION_TEXTURECUBE;
        d.TextureCube.MostDetailedMip = v.firstMip;
        d.TextureCube.MipLevels = v.numMips;
    }
    else if (v.dim == "Texture2DArray")
    {
        d.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2DARRAY;
        d.Texture2DArray.MostDetailedMip = v.firstMip;
        d.Texture2DArray.MipLevels = v.numMips;
        d.Texture2DArray.FirstArraySlice = v.firstSlice;
        d.Texture2DArray.ArraySize = v.numSlices;
    }
    else
    {
        d.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
        d.Texture2D.MostDetailedMip = v.firstMip;
        d.Texture2D.MipLevels = v.numMips;
    }
    ID3D11ShaderResourceView* s = nullptr;
    if (FAILED(g_dev->CreateShaderResourceView(it->second.tex, &d, &s)))
        printf("SRV failed tex %d fmt %d dim %s\n", v.id, v.fmt, v.dim.c_str());
    return s;
}

static ID3D11SamplerState* MakeSampler(const Draw::Smp& v)
{
    D3D11_SAMPLER_DESC d = {};
    if (v.aniso)
        d.Filter = v.cmp ? D3D11_FILTER_COMPARISON_ANISOTROPIC : D3D11_FILTER_ANISOTROPIC;
    else
        d.Filter = (D3D11_FILTER)((v.cmp ? 0x80 : 0) | (v.minL << 4) | (v.magL << 2) | v.mipL);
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

static void SaveBgra(ID3D11Texture2D* t, const std::string& path)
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
    FILE* f = nullptr;
    fopen_s(&f, path.c_str(), "wb");
    for (UINT y = 0; y < d.Height; ++y) fwrite((char*)m.pData + y * m.RowPitch, 4, d.Width, f);
    fclose(f);
    g_ctx->Unmap(st, 0);
    st->Release();
}

int main(int argc, char** argv)
{
    std::string cap = argc > 1 ? argv[1] : "water_river_afegan";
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
    if (FAILED(D3D11CreateDevice(best, D3D_DRIVER_TYPE_UNKNOWN, nullptr, 0, &fl, 1, D3D11_SDK_VERSION, &g_dev, nullptr, &g_ctx)))
    {
        printf("no device\n");
        return 1;
    }
    Parse();
    printf("scene: %zu draws, %zu textures, target %d (%dx%d fmt %d)\n", g_draws.size(), g_tex.size(), g_target, g_tw, g_th, g_targetFmt);
    for (auto& kv : g_tex) CreateTex(kv.first, kv.second, false);

    // colour target: the frame before the first exported draw
    Tex rt;
    rt.fmt = g_targetFmt;
    rt.w = g_tw;
    rt.h = g_th;
    {
        D3D11_TEXTURE2D_DESC d = {};
        d.Width = g_tw;
        d.Height = g_th;
        d.MipLevels = 1;
        d.ArraySize = 1;
        d.Format = (DXGI_FORMAT)g_targetFmt;
        d.SampleDesc.Count = 1;
        d.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
        std::vector<char> before = ReadFile("ref_before.bin");
        D3D11_SUBRESOURCE_DATA sd = { before.data(), (UINT)g_tw * 4, 0 };
        g_dev->CreateTexture2D(&d, before.empty() ? nullptr : &sd, &rt.tex);
    }
    SaveBgra(rt.tex, outDir + "\\emu_" + cap + "_before.bgra");
    // EMU_RT1=1: a second colour target (same size and format, starting black) bound at slot 1 for every draw, saved as
    // emu_<cap>_ours<tag>_rt1.bgra: checks the soft-blend second output (SV_Target1) of Fox's water shaders against a port
    ID3D11Texture2D* rt1Tex = nullptr;
    if (getenv("EMU_RT1"))
    {
        D3D11_TEXTURE2D_DESC d = {};
        d.Width = g_tw;
        d.Height = g_th;
        d.MipLevels = 1;
        d.ArraySize = 1;
        d.Format = (DXGI_FORMAT)g_targetFmt;
        d.SampleDesc.Count = 1;
        d.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
        std::vector<char> zeros((size_t)g_tw * g_th * 4, 0);
        D3D11_SUBRESOURCE_DATA sd = { zeros.data(), (UINT)g_tw * 4, 0 };
        g_dev->CreateTexture2D(&d, &sd, &rt1Tex);
    }

    // 3D river: EMU_TESS=<wave amplitude m> (0 = tessellate without displacement, must equal Fox)
    const char* tessEnv = getenv("EMU_TESS");
    float tessAmp = tessEnv ? (float)atof(tessEnv) : -1.0f;
    float tessTime = getenv("EMU_TIME") ? (float)atof(getenv("EMU_TIME")) : 10.0f;
    float tessPx = getenv("EMU_TESS_PX") ? (float)atof(getenv("EMU_TESS_PX")) : 10.0f;
    ID3D11HullShader* hs = nullptr;
    ID3D11DomainShader* ds = nullptr;
    ID3D11Buffer* waterCb = nullptr;
    ID3D11ShaderResourceView* flowSrv = nullptr;
    ID3D11SamplerState* flowSmp = nullptr;
    const char* r3dir = nullptr;
    ID3D11ShaderResourceView* r3Srv[3] = {};   // flow, bed, geom (river v3)
    ID3D11Buffer* r3Cb = nullptr;
    ID3D11ShaderResourceView* r3SurfSrv = nullptr;   // river surface map (river_surf_cs.hlsl run on the dump, no waves)
    ID3D11ShaderResourceView* r3FoamSrv = nullptr;   // EMU_R3_FOAM: foam field of river_foam_cs.hlsl run to steady state on the dump
    ID3D11ShaderResourceView* r3RipSrv = nullptr;    // EMU_R3_RIP=<512 x 512 float32 heights from tests/run_ripple_test.bat>: fine ripples (t21)
    ID3D11ShaderResourceView* raftSrv[3] = {};       // EMU_R3_RAFTS: travelling foam (t23 rafts, t24 bins, t25 far coverage)
    ID3D11ShaderResourceView* mudSrv = nullptr;      // EMU_R3_MUD: river mud (t26)
    ID3D11PixelShader* r3Overlay = nullptr;   // EMU_R3_OVERLAY=1: river3_overlay_ps.hlsl drawn over Fox's surface (debug views)
    if (tessAmp >= 0.0f)
    {
        // EMU_RIVER3=<dir with bed.f32 geom.f32 flow.f32 from tests\run_river_test.bat>: river v3 domain shader
        // (ADR-0037) on the real solver output instead of the v2 one. EMU_R3_CHOP (m), EMU_R3_DEBUG (river3_debug view).
        r3dir = getenv("EMU_RIVER3");
        ID3DBlob* hb = CompileOurs(L"src\\shaders\\custom\\water_river_tess_hs.hlsl", "hs_5_0");
        ID3DBlob* db = CompileOurs(r3dir ? L"src\\shaders\\custom\\river3_tess_ds.hlsl" : L"src\\shaders\\custom\\water_river_tess_ds.hlsl", "ds_5_0");
        if (!hb || !db) return 1;
        g_dev->CreateHullShader(hb->GetBufferPointer(), hb->GetBufferSize(), nullptr, &hs);
        g_dev->CreateDomainShader(db->GetBufferPointer(), db->GetBufferSize(), nullptr, &ds);
        // flow map window: 128 m around the camera (Fox VS cb2 eyepos, float4 index 20)
        float eye[3] = {};
        for (auto& dr : g_draws)
            for (auto& c : dr.cbs)
                if (c.stage == "VS" && c.slot == 2 && eye[0] == 0.0f)
                {
                    std::vector<char> b = ReadFile(c.file);
                    if (b.size() >= 84 * 4) memcpy(eye, b.data() + 80 * 4, sizeof(eye));
                }
        const float flowSize = 128.0f;
        const char* flowEnv = getenv("EMU_FLOW");   // assumed flow speed m/s; 0 = no flow map (still water)
        float flowSpeed = flowEnv ? (float)atof(flowEnv) : 1.0f;
        float wp[56] = {};
        wp[0] = 31.0f;
        wp[1] = tessTime;
        wp[38] = tessAmp;
        wp[39] = tessPx;
        wp[40] = getenv("EMU_DEBUG") ? (float)atof(getenv("EMU_DEBUG")) : 0.0f;   // g_w10.x debug view
        wp[42] = flowSize;
        wp[43] = flowSpeed > 0.0f ? 1.0f : 0.0f;
        wp[44] = flowSpeed;
        wp[45] = getenv("EMU_WAVE_SCALE") ? (float)atof(getenv("EMU_WAVE_SCALE")) : 1.0f;
        // caustics (EMU_COMBINE): g_w13 = surface map valid, ocean, underwater strength, reflected strength
        bool combineMode = getenv("EMU_COMBINE") != nullptr;
        // EMU_CA_FLAGS=<bits>: caustics in step with river v3 / our lighting (2 river sync, 4 river waves, 8 our lighting, 16 boost)
        wp[52] = combineMode ? 1.0f + (float)(getenv("EMU_CA_FLAGS") ? atoi(getenv("EMU_CA_FLAGS")) : 0) : 0.0f;
        wp[54] = getenv("EMU_CAUSTIC_UNDER") ? (float)atof(getenv("EMU_CAUSTIC_UNDER")) : 1.0f;
        wp[55] = getenv("EMU_CAUSTIC_REFLECT") ? (float)atof(getenv("EMU_CAUSTIC_REFLECT")) : 1.0f;
        // ocean: EMU_SEA=<sea level m> (g_w7.w override + g_w13.y ocean present), EMU_WEATHER=<waterline weathering>
        if (getenv("EMU_SEA"))
        {
            wp[31] = (float)atof(getenv("EMU_SEA"));
            wp[53] = 1.0f;
        }
        wp[50] = getenv("EMU_WEATHER") ? (float)atof(getenv("EMU_WEATHER")) : 0.0f;
        // river wet banks (EMU_R3_WET=<strength>, needs EMU_COMBINE + EMU_RIVER3): river_wet_cs on the dump, read by the combine at t21
        wp[23] = 64.0f;   // the wet-line window (kWaterFieldSize)
        wp[47] = getenv("EMU_R3_WET") ? (float)atof(getenv("EMU_R3_WET")) : 0.0f;
        std::vector<char> v((char*)wp, (char*)wp + sizeof(wp));
        waterCb = MakeBuffer(v, D3D11_BIND_CONSTANT_BUFFER);
        printf("3D river: amplitude %.3f m, time %.2f s, target edge %.1f px, flow %.2f m/s, eye %.1f %.1f %.1f\n",
            tessAmp, tessTime, tessPx, flowSpeed, eye[0], eye[1], eye[2]);

        if (r3dir)
        {
            auto loadF = [&](const char* name, size_t floats) {
                std::vector<float> v(floats, 0.0f);
                FILE* f = nullptr;
                fopen_s(&f, (std::string(r3dir) + "\\" + name).c_str(), "rb");
                if (!f) { printf("EMU_RIVER3: cannot read %s\n", name); return v; }
                fread(v.data(), 4, floats, f);
                fclose(f);
                return v;
            };
            const DXGI_FORMAT fm[3] = { DXGI_FORMAT_R32G32B32A32_FLOAT, DXGI_FORMAT_R32_FLOAT, DXGI_FORMAT_R32G32B32A32_FLOAT };
            const char* names[3] = { "flow.f32", "bed.f32", "geom.f32" };
            const int ch[3] = { 4, 1, 4 };
            for (int i = 0; i < 3; ++i)
            {
                std::vector<float> v = loadF(names[i], 256 * 256 * ch[i]);
                if (i == 1 && getenv("EMU_R3_STEP"))
                {
                    // EMU_R3_STEP=<rows>,<height m>: a synthetic weir: the bed (so the surface) of every cell more than <rows> texel rows
                    // (0.5 m each) on the -z side of the camera texel (row 153) is raised: water falls over that line (waterfall plunge test)
                    int rows = 0;
                    float hgt = 3.0f;
                    sscanf_s(getenv("EMU_R3_STEP"), "%d,%f", &rows, &hgt);
                    for (int y = 0; y < 256; ++y)
                    {
                        int dz = ((y - 153 + 128) & 255) - 128;
                        if (dz < rows)
                            for (int x = 0; x < 256; ++x) v[(size_t)y * 256 + x] += hgt;
                    }
                    printf("EMU_R3_STEP: bed raised by %.1f m for rows < %d from the camera\n", hgt, rows);
                }
                {
                    // texel under the capture camera (cell 5374, -3687 -> texel 254, 153): flow must read (-0.10, 0.99, 0.002, 0.667)
                    const float* q = &v[((size_t)153 * 256 + 254) * ch[i]];
                    printf("EMU_RIVER3 %s at camera texel: %.4f %.4f %.4f %.4f\n", names[i], q[0], ch[i] > 1 ? q[1] : 0.0f,
                        ch[i] > 2 ? q[2] : 0.0f, ch[i] > 3 ? q[3] : 0.0f);
                }
                D3D11_TEXTURE2D_DESC td = {};
                td.Width = td.Height = 256; td.MipLevels = td.ArraySize = 1; td.Format = fm[i]; td.SampleDesc.Count = 1;
                td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
                D3D11_SUBRESOURCE_DATA sd0 = { v.data(), (UINT)(256 * ch[i] * 4), 0 };
                ID3D11Texture2D* t = nullptr;
                g_dev->CreateTexture2D(&td, &sd0, &t);
                g_dev->CreateShaderResourceView(t, nullptr, &r3Srv[i]);
            }
            float foamAmt = getenv("EMU_R3_FOAM_AMT") ? (float)atof(getenv("EMU_R3_FOAM_AMT")) : 0.8f;
            float rc[88] = { 0.5f, 9.81f, 0.08f, 0.0f,  1.6f, 0.004f, 0, 1,  0.30f, 3.0f, 4.0f, 1.0f,  0.8f, 4.0f, 3600.0f, 0,
                1.0f, getenv("EMU_R3_CHOP") ? (float)atof(getenv("EMU_R3_CHOP")) : 0.12f,
                getenv("EMU_R3_DEBUG") ? (float)atof(getenv("EMU_R3_DEBUG")) : 0.0f, tessTime,
                0, 1.0f / 60.0f, getenv("EMU_R3_DISP") ? (float)atof(getenv("EMU_R3_DISP")) : 1.0f, 1.0f,   // r5.z displacement scale: 0 must equal Fox
                1.0f, 1.2f, 1.0f, foamAmt,    // r6: scroll smoothing, foam decay (s), foam source scale, foam drawn
                getenv("EMU_R3_SHORE") ? (float)atof(getenv("EMU_R3_SHORE")) : 0.0f, getenv("EMU_R3_STREAK") ? (float)atof(getenv("EMU_R3_STREAK")) : 0.0f,
                getenv("EMU_R3_FOLLOW") ? (float)atof(getenv("EMU_R3_FOLLOW")) : 1.0f, getenv("EMU_R3_SLOPE") ? (float)atof(getenv("EMU_R3_SLOPE")) : 0.2f,   // r7: shore weight, streaks, flow follow, slope gain
                0.2f, 1.2f, 0.3f, 0.8f,   // r8: wave source, damping, drift, relaxation
                getenv("EMU_R3_WW") ? (float)atof(getenv("EMU_R3_WW")) : 1.0f,
                getenv("EMU_R3_SKY") ? (float)atof(getenv("EMU_R3_SKY")) : 0.35f, foamAmt,
                getenv("EMU_R3_SSR") ? (float)atof(getenv("EMU_R3_SSR")) : 0.8f,   // r9: Fox whitewater, sky share of the reflection, amount, reflections
                1.0f, getenv("EMU_R3_RIPPLES") ? (float)atof(getenv("EMU_R3_RIPPLES")) : 1.0f, 0.0f,
                getenv("EMU_R3_STAND") ? (float)atof(getenv("EMU_R3_STAND")) : 0.0f,   // r10: spray, ripples, -, standing waves at rocks
                getenv("EMU_R3_RIP") ? (getenv("EMU_R3_RIPGAIN") ? (float)atof(getenv("EMU_R3_RIPGAIN")) : 6.0f) : 0.0f,
                0.35f, 0.35f, 0.012f,     // r11: fine ripples (normal gain only matters here: the field is loaded, not simulated)
                getenv("EMU_R3_STRETCH") ? (float)atof(getenv("EMU_R3_STRETCH")) : 0.0f,
                getenv("EMU_R3_PHASE") ? (float)atof(getenv("EMU_R3_PHASE")) : 0.0f,
                getenv("EMU_R3_WAKE") ? (float)atof(getenv("EMU_R3_WAKE")) : 0.0f,
                getenv("EMU_R3_WAKE_SPEED") ? (float)atof(getenv("EMU_R3_WAKE_SPEED")) : 0.35f,   // r12: flow look (stretch, phase by place), wakes (gain, wave speed)
                0.0f, 0.0f, 0.0f, 0.0f,   // r13: plants (no G-buffer material offline), rain
                0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f,     // r14, r15: region look (EMU_R3_REGION below)
                0.0f, 1.0f, 1.0f, 0.0f,     // r16: reflection chain: debug view, real sky share, occlusion (EMU_R3_R16 below)
                0.06f, 1.0f, 1.0f, 0.0f,    // r17: our river look: sun roughness, ripples in the reflection, Fox's maps, debug (EMU_R3_R17)
                getenv("EMU_R3_JUMP") ? (float)atof(getenv("EMU_R3_JUMP")) : 1.0f, 0.0f, 0.0f, 0.0f };   // r18: x new ripple pattern every cycle
            if (getenv("EMU_R3_REGION"))
            {
                // EMU_R3_REGION=ar,ag,ab,strength,sr,sg,sb,turbidity: the region look's absorption, strength, scatter colour, turbidity
                sscanf_s(getenv("EMU_R3_REGION"), "%f,%f,%f,%f,%f,%f,%f,%f", &rc[56], &rc[57], &rc[58], &rc[59], &rc[60], &rc[61], &rc[62], &rc[63]);
                printf("EMU_R3_REGION: absorption (%.2f %.2f %.2f) x %.2f, scatter (%.2f %.2f %.2f), turbidity %.2f\n",
                    rc[56], rc[57], rc[58], rc[59], rc[60], rc[61], rc[62], rc[63]);
            }
            if (getenv("EMU_R3_R16"))
            {
                // EMU_R3_R16=debug,realsky,occlusion: the reflection chain's settings (river3_surface_ps.hlsl with MGSVCS_R3_CHAIN=1)
                sscanf_s(getenv("EMU_R3_R16"), "%f,%f,%f", &rc[64], &rc[65], &rc[66]);
                printf("EMU_R3_R16: chain debug %.0f, real sky %.2f, occlusion %.0f\n", rc[64], rc[65], rc[66]);
            }
            if (getenv("EMU_R3_R21"))
            {
                // EMU_R3_R21=rate,slope: rain rings drawn per pixel (amendment 37): drops per m^2 per second, ring slope
                sscanf_s(getenv("EMU_R3_R21"), "%f,%f", &rc[84], &rc[85]);
                printf("EMU_R3_R21: rain rings %.1f / m^2 / s, slope %.2f\n", rc[84], rc[85]);
            }
            if (getenv("EMU_R3_R17"))
            {
                // EMU_R3_R17=roughness,ripples in the reflection,Fox's normal maps,debug: our river look (MGSVCS_R3_LOOK=1)
                sscanf_s(getenv("EMU_R3_R17"), "%f,%f,%f,%f", &rc[68], &rc[69], &rc[70], &rc[71]);
                printf("EMU_R3_R17: look roughness %.3f, ripple reflection %.2f, Fox maps %.2f, debug %.0f\n", rc[68], rc[69], rc[70], rc[71]);
            }
            if (getenv("EMU_R3_RIP"))
            {
                std::ifstream rf(getenv("EMU_R3_RIP"), std::ios::binary);
                std::vector<float> hr(512 * 512, 0.0f), q(512 * 512 * 4, 0.0f);
                rf.read((char*)hr.data(), hr.size() * 4);
                for (size_t k = 0; k < hr.size(); ++k) q[k * 4] = hr[k];
                D3D11_TEXTURE2D_DESC rd = {};
                rd.Width = rd.Height = 512;
                rd.MipLevels = rd.ArraySize = 1;
                rd.Format = DXGI_FORMAT_R32G32B32A32_FLOAT;
                rd.SampleDesc.Count = 1;
                rd.BindFlags = D3D11_BIND_SHADER_RESOURCE;
                D3D11_SUBRESOURCE_DATA rs = { q.data(), 512 * 16, 0 };
                ID3D11Texture2D* rt3 = nullptr;
                g_dev->CreateTexture2D(&rd, &rs, &rt3);
                g_dev->CreateShaderResourceView(rt3, nullptr, &r3RipSrv);
                printf("EMU_R3_RIP: fine ripples from %s (%s)\n", getenv("EMU_R3_RIP"), rf ? "ok" : "short read");
            }
            if (getenv("EMU_R3_RAFTS"))
            {
                // EMU_R3_RAFTS=<count>: travelling foam rafts (ADR-0037 amendment 33) scattered +-25 m round the camera, ages 0-30 s,
                // binned like river_foamraft_cs.hlsl bin_main (t23 rafts, t24 bins, t25 far coverage left empty)
                const int nR = atoi(getenv("EMU_R3_RAFTS")) > 0 ? atoi(getenv("EMU_R3_RAFTS")) : 6000;
                const unsigned RAFT_N = 131072u, BN = 512u, BK = 16u;
                std::vector<float> rv((size_t)RAFT_N * 8, 0.0f);
                std::vector<unsigned> bins(2 + (size_t)BN * BN * (1 + BK), 0u);
                int ocx = (int)floorf(eye[0] / 0.1f) - (int)BN / 2, ocz = (int)floorf(eye[2] / 0.1f) - (int)BN / 2;
                memcpy(&bins[0], &ocx, 4);
                memcpy(&bins[1], &ocz, 4);
                unsigned seed = 12345u;
                auto rnd = [&]() { seed = seed * 1664525u + 1013904223u; return (float)(seed >> 8) / 16777216.0f; };
                for (int i = 0; i < nR && i < (int)RAFT_N; ++i)
                {
                    float x = eye[0] + (rnd() - 0.5f) * 50.0f, z = eye[2] + (rnd() - 0.5f) * 50.0f;
                    float rs = rnd();
                    float radius = 0.035f * expf(rs * rs * 1.7918f);
                    float st = 1.0f + 0.8f * rnd();
                    float axis = rnd() * 3.14159265f;
                    float* r = &rv[(size_t)i * 8];
                    r[0] = x; r[1] = z; r[2] = rnd() * 6.2831853f; r[3] = rnd() * 30.0f;
                    r[4] = 0.25f + 0.75f * rnd(); r[5] = radius; r[6] = st; r[7] = axis;
                    float sq = sqrtf(st), A = radius * sq * 1.75f, B = radius / sq * 1.75f;
                    float ax = cosf(axis), az = sinf(axis);
                    float ex = sqrtf(A * A * ax * ax + B * B * az * az), ez = sqrtf(A * A * az * az + B * B * ax * ax);
                    int bx0 = (int)floorf((x - ex) / 0.1f) - ocx, bx1 = (int)floorf((x + ex) / 0.1f) - ocx;
                    int bz0 = (int)floorf((z - ez) / 0.1f) - ocz, bz1 = (int)floorf((z + ez) / 0.1f) - ocz;
                    bx0 = bx0 < 0 ? 0 : bx0; bz0 = bz0 < 0 ? 0 : bz0;
                    bx1 = bx1 > (int)BN - 1 ? (int)BN - 1 : bx1; bz1 = bz1 > (int)BN - 1 ? (int)BN - 1 : bz1;
                    for (int bz = bz0; bz <= bz1; ++bz)
                        for (int bx = bx0; bx <= bx1; ++bx)
                        {
                            size_t bin = (size_t)bz * BN + (size_t)bx;
                            unsigned& cnt = bins[2 + bin];
                            if (cnt < BK) bins[2 + (size_t)BN * BN + bin * BK + cnt] = (unsigned)i;
                            ++cnt;
                        }
                }
                auto sbuf = [&](const void* data, UINT count, UINT stride) -> ID3D11ShaderResourceView*
                {
                    D3D11_BUFFER_DESC bd = {};
                    bd.ByteWidth = count * stride;
                    bd.BindFlags = D3D11_BIND_SHADER_RESOURCE;
                    bd.MiscFlags = D3D11_RESOURCE_MISC_BUFFER_STRUCTURED;
                    bd.StructureByteStride = stride;
                    D3D11_SUBRESOURCE_DATA sd = { data, 0, 0 };
                    ID3D11Buffer* b = nullptr;
                    ID3D11ShaderResourceView* v = nullptr;
                    g_dev->CreateBuffer(&bd, &sd, &b);
                    if (b) g_dev->CreateShaderResourceView(b, nullptr, &v);
                    return v;
                };
                raftSrv[0] = sbuf(rv.data(), RAFT_N * 2u, 16);
                raftSrv[1] = sbuf(bins.data(), (UINT)bins.size(), 4);
                std::vector<unsigned> farZ(512 * 512, 0u);
                D3D11_TEXTURE2D_DESC fd = {};
                fd.Width = fd.Height = 512;
                fd.MipLevels = fd.ArraySize = 1;
                fd.Format = DXGI_FORMAT_R32_UINT;
                fd.SampleDesc.Count = 1;
                fd.BindFlags = D3D11_BIND_SHADER_RESOURCE;
                D3D11_SUBRESOURCE_DATA fs = { farZ.data(), 512 * 4, 0 };
                ID3D11Texture2D* ft = nullptr;
                g_dev->CreateTexture2D(&fd, &fs, &ft);
                if (ft) g_dev->CreateShaderResourceView(ft, nullptr, &raftSrv[2]);
                rc[73] = 1.0f; rc[74] = 25.0f; rc[75] = 1.0f;
                printf("EMU_R3_RAFTS: %d foam rafts round the camera (%.1f, %.1f)\n", nR, eye[0], eye[2]);
            }
            if (getenv("EMU_R3_MUD"))
            {
                // EMU_R3_MUD=1: river mud (ADR-0037 amendment 34): 30 clouds (0.8-2.5 m, concentration 0.5-2) +-15 m round the camera on
                // the 512 x 512 x 0.25 m toroidal grid (texel = world cell & 511), Africa's silt
                std::vector<float> mf(512 * 512, 0.0f);
                unsigned ms = 777u;
                auto mr = [&]() { ms = ms * 1664525u + 1013904223u; return (float)(ms >> 8) / 16777216.0f; };
                for (int b = 0; b < 30; ++b)
                {
                    float cx = eye[0] + (mr() - 0.5f) * 30.0f, cz = eye[2] + (mr() - 0.5f) * 30.0f;
                    float rad = 0.8f + 1.7f * mr(), amp = 0.5f + 1.5f * mr();
                    int x0 = (int)floorf((cx - 3.0f * rad) / 0.25f), x1 = (int)floorf((cx + 3.0f * rad) / 0.25f);
                    int z0 = (int)floorf((cz - 3.0f * rad) / 0.25f), z1 = (int)floorf((cz + 3.0f * rad) / 0.25f);
                    for (int z = z0; z <= z1; ++z)
                        for (int x = x0; x <= x1; ++x)
                        {
                            float dx = (x + 0.5f) * 0.25f - cx, dz = (z + 0.5f) * 0.25f - cz;
                            mf[(size_t)(z & 511) * 512 + (size_t)(x & 511)] += amp * expf(-(dx * dx + dz * dz) / (rad * rad));
                        }
                }
                D3D11_TEXTURE2D_DESC md = {};
                md.Width = md.Height = 512;
                md.MipLevels = md.ArraySize = 1;
                md.Format = DXGI_FORMAT_R32_FLOAT;
                md.SampleDesc.Count = 1;
                md.BindFlags = D3D11_BIND_SHADER_RESOURCE;
                D3D11_SUBRESOURCE_DATA msd = { mf.data(), 512 * 4, 0 };
                ID3D11Texture2D* mt = nullptr;
                g_dev->CreateTexture2D(&md, &msd, &mt);
                if (mt) g_dev->CreateShaderResourceView(mt, nullptr, &mudSrv);
                rc[76] = 0.30f; rc[77] = 0.24f; rc[78] = 0.16f; rc[79] = 6.0f;   // r19: Africa's silt, strength
                printf("EMU_R3_MUD: 30 mud clouds round the camera\n");
            }
            std::vector<char> rcv((char*)rc, (char*)rc + sizeof(rc));
            r3Cb = MakeBuffer(rcv, D3D11_BIND_CONSTANT_BUFFER);
            printf("river v3: domain shader on the solver dump %s\n", r3dir);
            if (getenv("EMU_R3_OVERLAY"))
            {
                ID3DBlob* ob = CompileOurs(L"src\\shaders\\custom\\river3_overlay_ps.hlsl", "ps_5_0");
                if (!ob) return 1;
                g_dev->CreatePixelShader(ob->GetBufferPointer(), ob->GetBufferSize(), nullptr, &r3Overlay);
            }
            if (getenv("EMU_R3_OVERLAY") && !getenv("EMU_R3_NOFOAM"))
            {
                // foam: ping-pong R32_FLOAT, run the pass long enough to reach steady state (decay 3 s at 60 Hz)
                ID3DBlob* fb = CompileOurs(L"src\\shaders\\custom\\river_foam_cs.hlsl", "cs_5_0");
                if (!fb) return 1;
                ID3D11ComputeShader* fcs = nullptr;
                g_dev->CreateComputeShader(fb->GetBufferPointer(), fb->GetBufferSize(), nullptr, &fcs);
                ID3D11ShaderResourceView* fsrv[2] = {};
                ID3D11UnorderedAccessView* fuav[2] = {};
                for (int i = 0; i < 2; ++i)
                {
                    D3D11_TEXTURE2D_DESC td = {};
                    td.Width = td.Height = 256; td.MipLevels = td.ArraySize = 1; td.Format = DXGI_FORMAT_R32_FLOAT; td.SampleDesc.Count = 1;
                    td.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS;
                    ID3D11Texture2D* t = nullptr;
                    g_dev->CreateTexture2D(&td, nullptr, &t);
                    g_dev->CreateShaderResourceView(t, nullptr, &fsrv[i]);
                    g_dev->CreateUnorderedAccessView(t, nullptr, &fuav[i]);
                }
                ID3D11Buffer* fscene = nullptr;   // the river VS cb2: camera for the window
                for (auto& dr : g_draws)
                    for (auto& c : dr.cbs)
                        if (!fscene && c.stage == "VS" && c.slot == 2 && dr.vs == "92210d1703fadd70")
                            fscene = MakeBuffer(ReadFile(c.file), D3D11_BIND_CONSTANT_BUFFER);
                ID3D11ShaderResourceView* zeroWave = nullptr;   // no wave field in a static frame
                {
                    D3D11_TEXTURE2D_DESC td = {};
                    td.Width = td.Height = 512; td.MipLevels = td.ArraySize = 1; td.Format = DXGI_FORMAT_R16G16B16A16_FLOAT; td.SampleDesc.Count = 1;
                    td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
                    ID3D11Texture2D* t = nullptr;
                    g_dev->CreateTexture2D(&td, nullptr, &t);
                    g_dev->CreateShaderResourceView(t, nullptr, &zeroWave);
                }
                int iters = getenv("EMU_R3_FOAM_ITERS") ? atoi(getenv("EMU_R3_FOAM_ITERS")) : 600;
                int cur = 0;
                g_ctx->ClearState();
                g_ctx->CSSetShader(fcs, nullptr, 0);
                g_ctx->CSSetConstantBuffers(2, 1, &fscene);
                g_ctx->CSSetConstantBuffers(8, 1, &r3Cb);
                for (int it = 0; it < iters; ++it)
                {
                    ID3D11ShaderResourceView* nulls[8] = {};
                    ID3D11UnorderedAccessView* nu[1] = {};
                    g_ctx->CSSetShaderResources(0, 8, nulls);
                    g_ctx->CSSetUnorderedAccessViews(0, 1, nu, nullptr);
                    ID3D11ShaderResourceView* in[6] = { r3Srv[2], r3Srv[0], fsrv[cur] };   // t2 geom, t6 flow, t7 previous foam
                    g_ctx->CSSetShaderResources(1, 1, &r3Srv[1]);   // t1 bed (waterfall plunge)
                    g_ctx->CSSetShaderResources(2, 1, &in[0]);
                    g_ctx->CSSetShaderResources(6, 1, &in[1]);
                    g_ctx->CSSetShaderResources(7, 1, &in[2]);
                    g_ctx->CSSetShaderResources(8, 1, &zeroWave);
                    g_ctx->CSSetUnorderedAccessViews(0, 1, &fuav[1 - cur], nullptr);
                    g_ctx->Dispatch(32, 32, 1);
                    cur = 1 - cur;
                }
                {
                    ID3D11ShaderResourceView* nulls[8] = {};
                    ID3D11UnorderedAccessView* nu[1] = {};
                    g_ctx->CSSetShaderResources(0, 8, nulls);
                    g_ctx->CSSetUnorderedAccessViews(0, 1, nu, nullptr);
                }
                g_ctx->ClearState();
                r3FoamSrv = fsrv[cur];
                if (getenv("EMU_FOAM_DUMP"))
                {
                    ID3D11Resource* fr = nullptr;
                    fsrv[cur]->GetResource(&fr);
                    D3D11_TEXTURE2D_DESC fd2 = {};
                    fd2.Width = fd2.Height = 256; fd2.MipLevels = fd2.ArraySize = 1; fd2.Format = DXGI_FORMAT_R32_FLOAT; fd2.SampleDesc.Count = 1;
                    fd2.Usage = D3D11_USAGE_STAGING; fd2.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
                    ID3D11Texture2D* fst = nullptr;
                    g_dev->CreateTexture2D(&fd2, nullptr, &fst);
                    g_ctx->CopyResource(fst, fr);
                    D3D11_MAPPED_SUBRESOURCE fm;
                    g_ctx->Map(fst, 0, D3D11_MAP_READ, 0, &fm);
                    FILE* ff = nullptr;
                    fopen_s(&ff, (outDir + "\\emu_" + cap + "_foam.f32").c_str(), "wb");
                    for (int y = 0; y < 256; ++y) fwrite((char*)fm.pData + y * fm.RowPitch, 1, 256 * 4, ff);
                    fclose(ff);
                    g_ctx->Unmap(fst, 0);
                }
                ID3D11ShaderResourceView* standSrv = nullptr;   // EMU_R3_STAND=<gain>: standing waves at rocks (river_stand_cs.hlsl), t10 of the surface map
                if (getenv("EMU_R3_STAND"))
                {
                    ID3DBlob* eb = CompileOurs(L"src\\shaders\\custom\\river_stand_cs.hlsl", "cs_5_0", nullptr, "emit_main");
                    ID3DBlob* pb = CompileOurs(L"src\\shaders\\custom\\river_stand_cs.hlsl", "cs_5_0", nullptr, "splat_main");
                    if (!eb || !pb) return 1;
                    ID3D11ComputeShader* ecs = nullptr;
                    ID3D11ComputeShader* pcs = nullptr;
                    g_dev->CreateComputeShader(eb->GetBufferPointer(), eb->GetBufferSize(), nullptr, &ecs);
                    g_dev->CreateComputeShader(pb->GetBufferPointer(), pb->GetBufferSize(), nullptr, &pcs);
                    D3D11_BUFFER_DESC bd = {};
                    bd.ByteWidth = 1024 * 32; bd.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS;
                    bd.MiscFlags = D3D11_RESOURCE_MISC_BUFFER_STRUCTURED; bd.StructureByteStride = 32;
                    ID3D11Buffer* emit = nullptr;
                    g_dev->CreateBuffer(&bd, nullptr, &emit);
                    ID3D11UnorderedAccessView* emitUav = nullptr;
                    ID3D11ShaderResourceView* emitSrv = nullptr;
                    g_dev->CreateUnorderedAccessView(emit, nullptr, &emitUav);
                    g_dev->CreateShaderResourceView(emit, nullptr, &emitSrv);
                    D3D11_BUFFER_DESC cd = {};
                    cd.ByteWidth = 16; cd.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS;
                    cd.MiscFlags = D3D11_RESOURCE_MISC_BUFFER_ALLOW_RAW_VIEWS;
                    ID3D11Buffer* cnt = nullptr;
                    g_dev->CreateBuffer(&cd, nullptr, &cnt);
                    D3D11_UNORDERED_ACCESS_VIEW_DESC cu = {};
                    cu.Format = DXGI_FORMAT_R32_TYPELESS; cu.ViewDimension = D3D11_UAV_DIMENSION_BUFFER;
                    cu.Buffer.NumElements = 4; cu.Buffer.Flags = D3D11_BUFFER_UAV_FLAG_RAW;
                    ID3D11UnorderedAccessView* cntUav = nullptr;
                    g_dev->CreateUnorderedAccessView(cnt, &cu, &cntUav);
                    D3D11_SHADER_RESOURCE_VIEW_DESC cs = {};
                    cs.Format = DXGI_FORMAT_R32_TYPELESS; cs.ViewDimension = D3D11_SRV_DIMENSION_BUFFEREX;
                    cs.BufferEx.NumElements = 4; cs.BufferEx.Flags = D3D11_BUFFEREX_SRV_FLAG_RAW;
                    ID3D11ShaderResourceView* cntSrv = nullptr;
                    g_dev->CreateShaderResourceView(cnt, &cs, &cntSrv);
                    D3D11_TEXTURE2D_DESC ad = {};
                    ad.Width = 512; ad.Height = 1024; ad.MipLevels = ad.ArraySize = 1; ad.Format = DXGI_FORMAT_R32_SINT; ad.SampleDesc.Count = 1;
                    ad.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS;
                    ID3D11Texture2D* acc = nullptr;
                    g_dev->CreateTexture2D(&ad, nullptr, &acc);
                    ID3D11UnorderedAccessView* accUav = nullptr;
                    g_dev->CreateUnorderedAccessView(acc, nullptr, &accUav);
                    g_dev->CreateShaderResourceView(acc, nullptr, &standSrv);
                    UINT z4[4] = {};
                    g_ctx->ClearUnorderedAccessViewUint(cntUav, z4);
                    g_ctx->ClearUnorderedAccessViewUint(accUav, z4);
                    g_ctx->CSSetConstantBuffers(2, 1, &fscene);
                    g_ctx->CSSetConstantBuffers(8, 1, &r3Cb);
                    g_ctx->CSSetShaderResources(2, 1, &r3Srv[2]);   // t2 geom
                    ID3D11UnorderedAccessView* eu[3] = { emitUav, cntUav, accUav };
                    g_ctx->CSSetUnorderedAccessViews(0, 3, eu, nullptr);
                    g_ctx->CSSetShader(ecs, nullptr, 0);
                    g_ctx->Dispatch(32, 32, 1);
                    ID3D11UnorderedAccessView* nu3[3] = {};
                    g_ctx->CSSetUnorderedAccessViews(0, 3, nu3, nullptr);
                    ID3D11UnorderedAccessView* au[3] = { nullptr, nullptr, accUav };
                    g_ctx->CSSetUnorderedAccessViews(0, 3, au, nullptr);
                    ID3D11ShaderResourceView* es[2] = { emitSrv, cntSrv };
                    g_ctx->CSSetShaderResources(9, 2, es);
                    g_ctx->CSSetShader(pcs, nullptr, 0);
                    g_ctx->Dispatch(1024, 1, 1);
                    g_ctx->ClearState();
                    // emitter count for the log
                    D3D11_BUFFER_DESC sd2 = {};
                    sd2.ByteWidth = 16; sd2.Usage = D3D11_USAGE_STAGING; sd2.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
                    ID3D11Buffer* st2 = nullptr;
                    g_dev->CreateBuffer(&sd2, nullptr, &st2);
                    g_ctx->CopyResource(st2, cnt);
                    D3D11_MAPPED_SUBRESOURCE m2;
                    g_ctx->Map(st2, 0, D3D11_MAP_READ, 0, &m2);
                    printf("river v3 standing waves: %u rock cells in fast water emit\n", *(UINT*)m2.pData);
                    g_ctx->Unmap(st2, 0);
                    // the accumulated field (512 x 1024 int32: weight x height, weight) for a top view: emu_<cap>_stand.i32
                    D3D11_TEXTURE2D_DESC ad2 = ad;
                    ad2.BindFlags = 0; ad2.Usage = D3D11_USAGE_STAGING; ad2.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
                    ID3D11Texture2D* ast = nullptr;
                    g_dev->CreateTexture2D(&ad2, nullptr, &ast);
                    g_ctx->CopyResource(ast, acc);
                    D3D11_MAPPED_SUBRESOURCE am;
                    g_ctx->Map(ast, 0, D3D11_MAP_READ, 0, &am);
                    FILE* af = nullptr;
                    fopen_s(&af, (outDir + "\\emu_" + cap + "_stand.i32").c_str(), "wb");
                    for (int y = 0; y < 1024; ++y) fwrite((char*)am.pData + y * am.RowPitch, 1, 512 * 4, af);
                    fclose(af);
                    g_ctx->Unmap(ast, 0);
                }
                ID3D11ShaderResourceView* wakeSrv = nullptr;   // EMU_R3_WAKE=<gain>: wakes (river_wake_cs.hlsl) run to steady state, t11 of the surface map
                if (getenv("EMU_R3_WAKE"))
                {
                    ID3DBlob* kb = CompileOurs(L"src\\shaders\\custom\\river_wake_cs.hlsl", "cs_5_0");
                    if (!kb) return 1;
                    ID3D11ComputeShader* kcs = nullptr;
                    g_dev->CreateComputeShader(kb->GetBufferPointer(), kb->GetBufferSize(), nullptr, &kcs);
                    ID3D11ShaderResourceView* ksrv[2] = {};
                    ID3D11UnorderedAccessView* kuav[2] = {};
                    ID3D11Texture2D* ktex[2] = {};
                    for (int i = 0; i < 2; ++i)
                    {
                        D3D11_TEXTURE2D_DESC td = {};
                        td.Width = td.Height = 512; td.MipLevels = td.ArraySize = 1; td.Format = DXGI_FORMAT_R16G16_FLOAT; td.SampleDesc.Count = 1;
                        td.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS;
                        g_dev->CreateTexture2D(&td, nullptr, &ktex[i]);
                        g_dev->CreateShaderResourceView(ktex[i], nullptr, &ksrv[i]);
                        g_dev->CreateUnorderedAccessView(ktex[i], nullptr, &kuav[i]);
                    }
                    int kIters = getenv("EMU_R3_WAKE_ITERS") ? atoi(getenv("EMU_R3_WAKE_ITERS")) : 600;
                    int kc = 0;
                    g_ctx->CSSetShader(kcs, nullptr, 0);
                    g_ctx->CSSetConstantBuffers(2, 1, &fscene);
                    g_ctx->CSSetConstantBuffers(8, 1, &r3Cb);
                    for (int it = 0; it < kIters; ++it)
                    {
                        ID3D11ShaderResourceView* n8[8] = {};
                        ID3D11UnorderedAccessView* nu1[1] = {};
                        g_ctx->CSSetShaderResources(0, 8, n8);
                        g_ctx->CSSetUnorderedAccessViews(0, 1, nu1, nullptr);
                        g_ctx->CSSetShaderResources(2, 1, &r3Srv[2]);   // t2 geom
                        g_ctx->CSSetShaderResources(6, 1, &r3Srv[0]);   // t6 flow
                        g_ctx->CSSetShaderResources(7, 1, &ksrv[kc]);   // t7 previous wake (t8 contact: none in a static frame)
                        g_ctx->CSSetUnorderedAccessViews(0, 1, &kuav[1 - kc], nullptr);
                        g_ctx->Dispatch(64, 64, 1);
                        kc = 1 - kc;
                    }
                    g_ctx->ClearState();
                    wakeSrv = ksrv[kc];
                    g_emuWakeSrv = wakeSrv;
                    // the field for a top view: emu_<cap>_wake.f16x2 (512 x 512 x 2 half floats)
                    D3D11_TEXTURE2D_DESC kd = {};
                    ktex[kc]->GetDesc(&kd);
                    kd.BindFlags = 0; kd.Usage = D3D11_USAGE_STAGING; kd.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
                    ID3D11Texture2D* kst = nullptr;
                    g_dev->CreateTexture2D(&kd, nullptr, &kst);
                    g_ctx->CopyResource(kst, ktex[kc]);
                    D3D11_MAPPED_SUBRESOURCE km;
                    g_ctx->Map(kst, 0, D3D11_MAP_READ, 0, &km);
                    FILE* kf = nullptr;
                    fopen_s(&kf, (outDir + "\\emu_" + cap + "_wake.f16x2").c_str(), "wb");
                    for (int y = 0; y < 512; ++y) fwrite((char*)km.pData + y * km.RowPitch, 1, 512 * 4, kf);
                    fclose(kf);
                    g_ctx->Unmap(kst, 0);
                    printf("river v3 wakes: %d steps on the solver dump\n", kIters);
                }
                {
                    // surface map (tilt, water fraction, foam) on the fine grid, as the plugin builds it for the pixel shader
                    ID3DBlob* sb = CompileOurs(L"src\\shaders\\custom\\river_surf_cs.hlsl", "cs_5_0");
                    if (!sb) return 1;
                    ID3D11ComputeShader* scs = nullptr;
                    g_dev->CreateComputeShader(sb->GetBufferPointer(), sb->GetBufferSize(), nullptr, &scs);
                    D3D11_TEXTURE2D_DESC td = {};
                    td.Width = td.Height = 512; td.MipLevels = td.ArraySize = 1; td.Format = DXGI_FORMAT_R16G16B16A16_FLOAT; td.SampleDesc.Count = 1;
                    td.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS;
                    ID3D11Texture2D* st = nullptr;
                    g_dev->CreateTexture2D(&td, nullptr, &st);
                    ID3D11UnorderedAccessView* suav = nullptr;
                    g_dev->CreateShaderResourceView(st, nullptr, &r3SurfSrv);
                    g_dev->CreateUnorderedAccessView(st, nullptr, &suav);
                    g_ctx->CSSetShader(scs, nullptr, 0);
                    g_ctx->CSSetConstantBuffers(2, 1, &fscene);
                    g_ctx->CSSetConstantBuffers(8, 1, &r3Cb);
                    // EMU_R3_WAVE=<512 x 512 float32 heights, e.g. a frame of tests\run_wave_test.bat>: a wake on the surface map
                    ID3D11ShaderResourceView* waveSrv = zeroWave;
                    if (getenv("EMU_R3_WAVE"))
                    {
                        std::vector<float> h(512 * 512, 0.0f), rgba(512 * 512 * 4, 0.0f);
                        FILE* wf = nullptr;
                        fopen_s(&wf, getenv("EMU_R3_WAVE"), "rb");
                        if (wf)
                        {
                            fread(h.data(), 4, h.size(), wf);
                            fclose(wf);
                            for (size_t k = 0; k < h.size(); ++k) rgba[k * 4] = h[k];
                            D3D11_TEXTURE2D_DESC wd = {};
                            wd.Width = wd.Height = 512; wd.MipLevels = wd.ArraySize = 1; wd.Format = DXGI_FORMAT_R32G32B32A32_FLOAT; wd.SampleDesc.Count = 1;
                            wd.BindFlags = D3D11_BIND_SHADER_RESOURCE;
                            D3D11_SUBRESOURCE_DATA wsd = { rgba.data(), 512 * 16, 0 };
                            ID3D11Texture2D* wt = nullptr;
                            g_dev->CreateTexture2D(&wd, &wsd, &wt);
                            g_dev->CreateShaderResourceView(wt, nullptr, &waveSrv);
                            printf("river v3: wave field from %s\n", getenv("EMU_R3_WAVE"));
                        }
                    }
                    ID3D11ShaderResourceView* sin[12] = { nullptr, nullptr, r3Srv[2], nullptr, nullptr, nullptr, r3Srv[0], waveSrv, r3FoamSrv, nullptr, standSrv, wakeSrv };   // t2 geom, t6 flow, t7 waves, t8 foam, t10 standing waves, t11 wakes
                    g_ctx->CSSetShaderResources(0, 12, sin);
                    g_ctx->CSSetUnorderedAccessViews(0, 1, &suav, nullptr);
                    g_ctx->Dispatch(64, 64, 1);
                    g_ctx->ClearState();
                }
                printf("river v3 foam: %d iterations on the solver dump\n", iters);
            }
        }

        // flow map pre-pass (the plugin uses last frame's map; here all river meshes are known up front)
        D3D11_TEXTURE2D_DESC fd = {};
        fd.Width = fd.Height = 256;
        fd.MipLevels = fd.ArraySize = 1;
        fd.Format = DXGI_FORMAT_R32G32B32A32_FLOAT;   // a = surface height: needs float precision
        fd.SampleDesc.Count = 1;
        fd.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
        ID3D11Texture2D* flowTex = nullptr;
        g_dev->CreateTexture2D(&fd, nullptr, &flowTex);
        ID3D11RenderTargetView* flowRtv = nullptr;
        g_dev->CreateRenderTargetView(flowTex, nullptr, &flowRtv);
        g_dev->CreateShaderResourceView(flowTex, nullptr, &flowSrv);
        D3D11_SAMPLER_DESC sd = {};
        sd.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
        sd.AddressU = sd.AddressV = sd.AddressW = D3D11_TEXTURE_ADDRESS_BORDER;
        sd.MaxLOD = D3D11_FLOAT32_MAX;
        g_dev->CreateSamplerState(&sd, &flowSmp);
        ID3DBlob* fvb = CompileOurs(L"src\\shaders\\custom\\water_river_flow_vs.hlsl", "vs_5_0");
        ID3DBlob* fpb = CompileOurs(L"src\\shaders\\custom\\water_river_flow_ps.hlsl", "ps_5_0");
        if (!fvb || !fpb) return 1;
        ID3D11VertexShader* fvs = nullptr;
        ID3D11PixelShader* fps = nullptr;
        g_dev->CreateVertexShader(fvb->GetBufferPointer(), fvb->GetBufferSize(), nullptr, &fvs);
        g_dev->CreatePixelShader(fpb->GetBufferPointer(), fpb->GetBufferSize(), nullptr, &fps);
        float zero[4] = {};
        g_ctx->ClearRenderTargetView(flowRtv, zero);
        int flowDraws = 0;
        for (auto& dr : g_draws)
        {
            if (flowSpeed <= 0.0f || dr.vs != "92210d1703fadd70" || !dr.ib) continue;   // river surfaces, not overlays
            std::vector<D3D11_INPUT_ELEMENT_DESC> el;
            for (auto& l : dr.layout)
            {
                D3D11_INPUT_ELEMENT_DESC e = {};
                e.SemanticName = l.name.c_str();
                e.SemanticIndex = l.idx;
                e.Format = (DXGI_FORMAT)l.fmt;
                e.InputSlot = l.slot;
                e.AlignedByteOffset = l.off;
                e.InputSlotClass = l.perInst ? D3D11_INPUT_PER_INSTANCE_DATA : D3D11_INPUT_PER_VERTEX_DATA;
                e.InstanceDataStepRate = l.rate;
                el.push_back(e);
            }
            ID3D11InputLayout* il = nullptr;
            // EMU_FOX_LAYOUT=1 reproduces the 2026-10-05 in-game bug: Fox's layout (built for Fox's VS) with our VS
            std::vector<char> foxVs = ReadFile("sh_" + dr.vs + ".dxbc");
            bool foxLayout = getenv("EMU_FOX_LAYOUT") != nullptr;
            if (FAILED(foxLayout ? g_dev->CreateInputLayout(el.data(), (UINT)el.size(), foxVs.data(), foxVs.size(), &il)
                                 : g_dev->CreateInputLayout(el.data(), (UINT)el.size(), fvb->GetBufferPointer(), fvb->GetBufferSize(), &il)))
            {
                printf("flow layout failed EID %d\n", dr.eid);
                continue;
            }
            g_ctx->ClearState();
            g_ctx->IASetInputLayout(il);
            g_ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
            for (auto& vb : dr.vbs)
            {
                ID3D11Buffer* b = MakeBuffer(ReadFile("buf_" + std::to_string(vb.id) + ".bin"), D3D11_BIND_VERTEX_BUFFER);
                UINT stride = vb.stride, off = vb.off;
                g_ctx->IASetVertexBuffers(vb.slot, 1, &b, &stride, &off);
            }
            ID3D11Buffer* ib = MakeBuffer(ReadFile("buf_" + std::to_string(dr.ib) + ".bin"), D3D11_BIND_INDEX_BUFFER);
            g_ctx->IASetIndexBuffer(ib, (DXGI_FORMAT)dr.ibFmt, dr.ibOff);
            g_ctx->VSSetShader(fvs, nullptr, 0);
            g_ctx->PSSetShader(fps, nullptr, 0);
            g_ctx->VSSetConstantBuffers(12, 1, &waterCb);
            for (auto& c : dr.cbs)
                if (c.stage == "VS" && c.slot == 2)
                {
                    ID3D11Buffer* b = MakeBuffer(ReadFile(c.file), D3D11_BIND_CONSTANT_BUFFER);
                    g_ctx->VSSetConstantBuffers(2, 1, &b);   // Fox scene constants: eye position for the map origin
                }
            g_ctx->PSSetConstantBuffers(12, 1, &waterCb);
            D3D11_RASTERIZER_DESC rd = {};
            rd.FillMode = D3D11_FILL_SOLID;
            rd.CullMode = D3D11_CULL_NONE;
            ID3D11RasterizerState* rs = nullptr;
            g_dev->CreateRasterizerState(&rd, &rs);
            g_ctx->RSSetState(rs);
            D3D11_VIEWPORT fvp = { 0.0f, 0.0f, 256.0f, 256.0f, 0.0f, 1.0f };
            g_ctx->RSSetViewports(1, &fvp);
            g_ctx->OMSetRenderTargets(1, &flowRtv, nullptr);
            g_ctx->DrawIndexedInstanced(dr.count, 4, dr.start, dr.base, 0);   // 2x2 world tiles (toroidal map)
            ++flowDraws;
        }
        g_ctx->ClearState();
        printf("flow map: %d river draws\n", flowDraws);
        if (getenv("EMU_FLOW_DUMP"))
        {
            D3D11_TEXTURE2D_DESC s = fd;
            s.BindFlags = 0;
            s.Usage = D3D11_USAGE_STAGING;
            s.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
            ID3D11Texture2D* st = nullptr;
            g_dev->CreateTexture2D(&s, nullptr, &st);
            g_ctx->CopyResource(st, flowTex);
            D3D11_MAPPED_SUBRESOURCE m;
            g_ctx->Map(st, 0, D3D11_MAP_READ, 0, &m);
            FILE* f = nullptr;
            fopen_s(&f, (outDir + "\\emu_" + cap + "_flow.rgba32f").c_str(), "wb");
            for (int y = 0; y < 256; ++y) fwrite((char*)m.pData + y * m.RowPitch, 1, 256 * 16, f);
            fclose(f);
            g_ctx->Unmap(st, 0);
        }

        // obstacles (water_river_obstacle_cs) from the first river draw's depth (PS t13) -> marks dump
        if (getenv("EMU_OBSTACLES"))
        {
            ID3DBlob* ob = CompileOurs(L"src\\shaders\\custom\\water_river_obstacle_cs.hlsl", "cs_5_0");
            if (!ob) return 1;
            ID3D11ComputeShader* ocs = nullptr;
            g_dev->CreateComputeShader(ob->GetBufferPointer(), ob->GetBufferSize(), nullptr, &ocs);
            D3D11_TEXTURE2D_DESC md = {};
            md.Width = md.Height = 256;
            md.MipLevels = md.ArraySize = 1;
            md.Format = DXGI_FORMAT_R32_UINT;
            md.SampleDesc.Count = 1;
            md.BindFlags = D3D11_BIND_UNORDERED_ACCESS;
            ID3D11Texture2D* marks = nullptr;
            g_dev->CreateTexture2D(&md, nullptr, &marks);
            ID3D11UnorderedAccessView* mu = nullptr;
            g_dev->CreateUnorderedAccessView(marks, nullptr, &mu);
            UINT zeros[4] = {};
            g_ctx->ClearUnorderedAccessViewUint(mu, zeros);
            ID3D11ShaderResourceView* depth = nullptr;
            ID3D11Buffer* scene = nullptr;
            for (auto& dr : g_draws)
            {
                if (dr.vs != "92210d1703fadd70" || depth) continue;
                for (auto& sv : dr.srvs)
                    if (sv.stage == "PS" && sv.slot == 13) depth = MakeSrv(sv);
                for (auto& c : dr.cbs)
                    if (c.stage == "VS" && c.slot == 2) scene = MakeBuffer(ReadFile(c.file), D3D11_BIND_CONSTANT_BUFFER);
            }
            g_ctx->CSSetShader(ocs, nullptr, 0);
            g_ctx->CSSetConstantBuffers(2, 1, &scene);
            g_ctx->CSSetConstantBuffers(12, 1, &waterCb);
            ID3D11ShaderResourceView* srvs[2] = { flowSrv, depth };
            g_ctx->CSSetShaderResources(0, 2, srvs);
            g_ctx->CSSetUnorderedAccessViews(0, 1, &mu, nullptr);
            g_ctx->Dispatch((g_tw / 2 + 7) / 8, (g_th / 2 + 7) / 8, 1);
            g_ctx->ClearState();
            md.BindFlags = 0;
            md.Usage = D3D11_USAGE_STAGING;
            md.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
            ID3D11Texture2D* mst = nullptr;
            g_dev->CreateTexture2D(&md, nullptr, &mst);
            g_ctx->CopyResource(mst, marks);
            D3D11_MAPPED_SUBRESOURCE mm;
            g_ctx->Map(mst, 0, D3D11_MAP_READ, 0, &mm);
            FILE* mf = nullptr;
            fopen_s(&mf, (outDir + "\\emu_" + cap + "_marks.u32").c_str(), "wb");
            for (int y = 0; y < 256; ++y) fwrite((char*)mm.pData + y * mm.RowPitch, 1, 256 * 4, mf);
            fclose(mf);
            g_ctx->Unmap(mst, 0);
            printf("obstacles: marks written (depth %s)\n", depth ? "ok" : "MISSING");
        }
    }
    // EMU_COMBINE: replay Fox's lighting combine with our copy (GI variant) + caustics (water_caustics.hlsli),
    // using the exported sun pass's resources (G-buffer normal t0, shadow map t3, cPSLight b3, sampler s15).
    // EMU_CAUSTIC_UNDER=0 EMU_CAUSTIC_REFLECT=0 must reproduce Fox's combine.
    ID3D11PixelShader* combinePs = nullptr;
    ID3D11ShaderResourceView* surfSrv = nullptr;
    ID3D11ShaderResourceView* caNormal = nullptr;
    ID3D11ShaderResourceView* caShadow = nullptr;
    ID3D11ShaderResourceView* caSunOnly = nullptr;
    ID3D11ShaderResourceView* caDark = nullptr;
    ID3D11SamplerState* caCmp = nullptr;
    ID3D11Buffer* caLight = nullptr;
    ID3D11Buffer* caParams = nullptr;
    ID3D11ShaderResourceView* wetSrv = nullptr;   // EMU_R3_WET: river wet map (t21)
    if (getenv("EMU_COMBINE") && waterCb)
    {
        D3D_SHADER_MACRO gi[] = { { "MGSVCS_TONE_GI", "1" }, { nullptr, nullptr } };
        ID3DBlob* cb = CompileOurs(L"src\\shaders\\replacements\\b94d5406d4afc98b-ps_replace.hlsl", "ps_5_0", gi);
        ID3DBlob* sb = CompileOurs(L"src\\shaders\\custom\\water_surface_cs.hlsl", "cs_5_0");
        if (!cb || !sb) return 1;
        g_dev->CreatePixelShader(cb->GetBufferPointer(), cb->GetBufferSize(), nullptr, &combinePs);
        ID3D11ComputeShader* scs = nullptr;
        g_dev->CreateComputeShader(sb->GetBufferPointer(), sb->GetBufferSize(), nullptr, &scs);
        ID3D11Buffer* psScene = nullptr;
        for (auto& dr : g_draws)
        {
            if (dr.ps == "94ebfbaef8847e35" || dr.ps == "88bb7688e2536007")
            {
                for (auto& sv : dr.srvs)
                {
                    if (sv.stage == "PS" && sv.slot == 0) caNormal = MakeSrv(sv);
                    if (sv.stage == "PS" && sv.slot == 3) caShadow = MakeSrv(sv);
                }
                for (auto& sm : dr.smps)
                    if (sm.stage == "PS" && sm.slot == 15) caCmp = MakeSampler(sm);
                for (auto& c : dr.cbs)
                    if (c.stage == "PS" && c.slot == 3) caLight = MakeBuffer(ReadFile(c.file), D3D11_BIND_CONSTANT_BUFFER);
            }
            if (dr.ps == "b94d5406d4afc98b")
            {
                for (auto& c : dr.cbs)
                    if (c.stage == "PS" && c.slot == 2) psScene = MakeBuffer(ReadFile(c.file), D3D11_BIND_CONSTANT_BUFFER);
                for (auto& sv : dr.srvs)
                    if (sv.stage == "PS" && sv.slot == 9) caSunOnly = MakeSrv(sv);   // stand-in: all diffuse light
            }
        }
        // "sun pass drew everywhere, no extra darkness" mask for the stand-in sun-only light
        {
            std::vector<unsigned char> m((size_t)g_tw * g_th * 2);
            for (size_t i = 0; i < m.size(); i += 2) { m[i] = 0; m[i + 1] = 255; }
            D3D11_TEXTURE2D_DESC td = {};
            td.Width = g_tw;
            td.Height = g_th;
            td.MipLevels = td.ArraySize = 1;
            td.Format = DXGI_FORMAT_R8G8_UNORM;
            td.SampleDesc.Count = 1;
            td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
            D3D11_SUBRESOURCE_DATA sd = { m.data(), (UINT)g_tw * 2, 0 };
            ID3D11Texture2D* t = nullptr;
            g_dev->CreateTexture2D(&td, &sd, &t);
            g_dev->CreateShaderResourceView(t, nullptr, &caDark);
        }
        // water surface map (water_surface_cs) from the flow map
        D3D11_TEXTURE2D_DESC sdsc = {};
        sdsc.Width = sdsc.Height = 512;
        sdsc.MipLevels = sdsc.ArraySize = 1;
        sdsc.Format = DXGI_FORMAT_R32G32B32A32_FLOAT;
        sdsc.SampleDesc.Count = 1;
        sdsc.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS;
        ID3D11Texture2D* surfTex = nullptr;
        g_dev->CreateTexture2D(&sdsc, nullptr, &surfTex);
        ID3D11UnorderedAccessView* surfUav = nullptr;
        g_dev->CreateUnorderedAccessView(surfTex, nullptr, &surfUav);
        g_dev->CreateShaderResourceView(surfTex, nullptr, &surfSrv);
        D3D11_SAMPLER_DESC wsd = {};
        wsd.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
        wsd.AddressU = wsd.AddressV = wsd.AddressW = D3D11_TEXTURE_ADDRESS_WRAP;
        wsd.MaxLOD = D3D11_FLOAT32_MAX;
        ID3D11SamplerState* wrap = nullptr;
        g_dev->CreateSamplerState(&wsd, &wrap);
        g_ctx->ClearState();
        g_ctx->CSSetShader(scs, nullptr, 0);
        g_ctx->CSSetConstantBuffers(2, 1, &psScene);
        g_ctx->CSSetConstantBuffers(12, 1, &waterCb);
        g_ctx->CSSetShaderResources(0, 1, &flowSrv);
        // river v3 for the caustics (t3 flow, t5 wakes; no wave field in a static frame), as the plugin binds them
        ID3D11ShaderResourceView* v3c[3] = { r3Srv[0], nullptr, g_emuWakeSrv };
        g_ctx->CSSetShaderResources(3, 3, v3c);
        ID3D11SamplerState* smps[3] = { flowSmp, wrap, wrap };
        g_ctx->CSSetSamplers(0, 3, smps);
        g_ctx->CSSetUnorderedAccessViews(0, 1, &surfUav, nullptr);
        g_ctx->Dispatch(512 / 8, 512 / 8, 1);
        g_ctx->ClearState();
        if (getenv("EMU_SURF_DUMP"))
        {
            D3D11_TEXTURE2D_DESC s = sdsc;
            s.BindFlags = 0;
            s.Usage = D3D11_USAGE_STAGING;
            s.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
            ID3D11Texture2D* st = nullptr;
            g_dev->CreateTexture2D(&s, nullptr, &st);
            g_ctx->CopyResource(st, surfTex);
            D3D11_MAPPED_SUBRESOURCE m;
            g_ctx->Map(st, 0, D3D11_MAP_READ, 0, &m);
            FILE* f = nullptr;
            fopen_s(&f, (outDir + "\\emu_" + cap + "_surf.rgba32f").c_str(), "wb");
            for (int y = 0; y < 512; ++y) fwrite((char*)m.pData + y * m.RowPitch, 1, 512 * 16, f);
            fclose(f);
            g_ctx->Unmap(st, 0);
        }
        if (getenv("EMU_R3_WET") && r3Cb)
        {
            // river wet banks, as the plugin runs them at the combine: one pass (dt 0: no drying, no previous map)
            ID3DBlob* wb = CompileOurs(L"src\\shaders\\custom\\river_wet_cs.hlsl", "cs_5_0");
            if (!wb) return 1;
            ID3D11ComputeShader* wcs = nullptr;
            g_dev->CreateComputeShader(wb->GetBufferPointer(), wb->GetBufferSize(), nullptr, &wcs);
            D3D11_TEXTURE2D_DESC td = {};
            td.Width = td.Height = 256; td.MipLevels = td.ArraySize = 1; td.Format = DXGI_FORMAT_R32G32B32A32_FLOAT; td.SampleDesc.Count = 1;
            td.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS;
            ID3D11Texture2D* wt[2] = {};
            ID3D11ShaderResourceView* ws[2] = {};
            ID3D11UnorderedAccessView* wu = nullptr;
            for (int i = 0; i < 2; ++i)
            {
                g_dev->CreateTexture2D(&td, nullptr, &wt[i]);
                g_dev->CreateShaderResourceView(wt[i], nullptr, &ws[i]);
            }
            g_dev->CreateUnorderedAccessView(wt[1], nullptr, &wu);
            float wc[8] = { 0.0f, 0.02f, (float)atof(getenv("EMU_R3_WET")), 64.0f, 0.0f, 0, 0, 0 };
            std::vector<char> wcv((char*)wc, (char*)wc + sizeof(wc));
            ID3D11Buffer* wcb = MakeBuffer(wcv, D3D11_BIND_CONSTANT_BUFFER);
            g_ctx->ClearState();
            g_ctx->CSSetShader(wcs, nullptr, 0);
            g_ctx->CSSetConstantBuffers(2, 1, &psScene);
            g_ctx->CSSetConstantBuffers(8, 1, &r3Cb);
            g_ctx->CSSetConstantBuffers(10, 1, &wcb);
            ID3D11ShaderResourceView* in[10] = { nullptr, r3Srv[1], r3Srv[2], nullptr, nullptr, nullptr, r3Srv[0], r3FoamSrv, nullptr, ws[0] };
            g_ctx->CSSetShaderResources(0, 10, in);
            g_ctx->CSSetUnorderedAccessViews(0, 1, &wu, nullptr);
            g_ctx->Dispatch(32, 32, 1);
            g_ctx->ClearState();
            wetSrv = ws[1];
            if (getenv("EMU_WET_DUMP"))
            {
                D3D11_TEXTURE2D_DESC sd2 = td;
                sd2.BindFlags = 0; sd2.Usage = D3D11_USAGE_STAGING; sd2.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
                ID3D11Texture2D* st = nullptr;
                g_dev->CreateTexture2D(&sd2, nullptr, &st);
                g_ctx->CopyResource(st, wt[1]);
                D3D11_MAPPED_SUBRESOURCE m;
                g_ctx->Map(st, 0, D3D11_MAP_READ, 0, &m);
                FILE* f = nullptr;
                fopen_s(&f, (outDir + "\\emu_" + cap + "_wet.rgba32f").c_str(), "wb");
                for (int y = 0; y < 256; ++y) fwrite((char*)m.pData + y * m.RowPitch, 1, 256 * 16, f);
                fclose(f);
                g_ctx->Unmap(st, 0);
            }
            printf("river wet banks: map computed (strength %.2f)\n", wc[2]);
        }
        // GI params (b12): all zero = Fox's maths (no bounce, Fox AO, Fox curve)
        float gp[24] = {};
        std::vector<char> gv((char*)gp, (char*)gp + sizeof(gp));
        caParams = MakeBuffer(gv, D3D11_BIND_CONSTANT_BUFFER);
        printf("combine: our copy + caustics (normal %s, shadow %s, light %s, cmp %s)\n", caNormal ? "ok" : "MISSING",
            caShadow ? "ok" : "MISSING", caLight ? "ok" : "MISSING", caCmp ? "ok" : "MISSING");
    }
    // EMU_PS_FILE=<our pixel shader, from the repo root>, EMU_PS_DEFS=NAME=VALUE;NAME=VALUE: draw Fox's river surface (PS ac5c, or the
    // PS named by EMU_PS_HASH, e.g. e6fc5fe20701a7cc for the whitewater layer)
    // with ours, for an A/B against Fox's own result (the capture's reference image)
    ID3D11PixelShader* swapPs = nullptr;
    std::string swapHash = getenv("EMU_PS_HASH") ? getenv("EMU_PS_HASH") : "ac5ca67fc05aac36";   // which Fox PS to replace
    if (getenv("EMU_PS_FILE"))
    {
        std::vector<std::string> names, values;
        if (getenv("EMU_PS_DEFS"))
        {
            std::string defs = getenv("EMU_PS_DEFS");
            size_t pos = 0;
            while (pos < defs.size())
            {
                size_t semi = defs.find(';', pos);
                std::string kv = defs.substr(pos, semi == std::string::npos ? std::string::npos : semi - pos);
                size_t eq = kv.find('=');
                names.push_back(kv.substr(0, eq));
                values.push_back(eq == std::string::npos ? "1" : kv.substr(eq + 1));
                if (semi == std::string::npos) break;
                pos = semi + 1;
            }
        }
        std::vector<D3D_SHADER_MACRO> mac;
        for (size_t k = 0; k < names.size(); ++k) mac.push_back({ names[k].c_str(), values[k].c_str() });
        mac.push_back({ nullptr, nullptr });
        std::string f8 = getenv("EMU_PS_FILE");
        std::wstring wf(f8.begin(), f8.end());
        ID3DBlob* sb = CompileOurs(wf.c_str(), "ps_5_0", mac.data());
        if (!sb) return 1;
        g_dev->CreatePixelShader(sb->GetBufferPointer(), sb->GetBufferSize(), nullptr, &swapPs);
        printf("EMU_PS_FILE: river surface drawn with %s\n", f8.c_str());
    }
    // EMU_SUN=mode,softness,maxpen,contrast,blocker,filter,bias: the sun pass's shadow settings (sun_settings_cb layout) at
    // PS b9 of the swapped river surface, as the plugin binds them (water_shadow.hlsli: the water filtered like the ground).
    // Unset = b9 unbound = Fox's one tap (the port check).
    ID3D11Buffer* sunCb = nullptr;
    // EMU_R3_PANO: the sky map (water_skypano_cs.hlsl) built from the first swapped river draw's own scene copy (t3) and depth, as the
    // plugin feeds it with the reflection chain on; bound at t27 / t28 of the swapped draws
    ID3D11ComputeShader* panoCs = nullptr;
    ID3D11ComputeShader* rowsCs = nullptr;
    ID3D11ShaderResourceView* panoSrv = nullptr;
    ID3D11ShaderResourceView* rowsSrv = nullptr;
    if (getenv("EMU_R3_PANO"))
    {
        ID3DBlob* pb = CompileOurs(L"src\\shaders\\custom\\water_skypano_cs.hlsl", "cs_5_0");
        ID3DBlob* rb = CompileOurs(L"src\\shaders\\custom\\water_skypano_cs.hlsl", "cs_5_0", nullptr, "rows_main");
        if (!pb || !rb) return 1;
        g_dev->CreateComputeShader(pb->GetBufferPointer(), pb->GetBufferSize(), nullptr, &panoCs);
        g_dev->CreateComputeShader(rb->GetBufferPointer(), rb->GetBufferSize(), nullptr, &rowsCs);
    }
    if (getenv("EMU_SUN"))
    {
        float sv[12] = {};
        const char* p = getenv("EMU_SUN");
        for (int k = 0; k < 7 && *p; ++k)
        {
            char* end = nullptr;
            sv[k] = strtof(p, &end);
            if (end == p) break;
            p = end;
            if (*p == ',') ++p;
        }
        std::vector<char> sb((char*)sv, (char*)sv + sizeof(sv));
        sunCb = MakeBuffer(sb, D3D11_BIND_CONSTANT_BUFFER);
        printf("EMU_SUN: shadow mode %.0f, softness %.2f, max penumbra %.2f, contrast %.1f, taps %.0f / %.0f, bias %.3f at PS b9\n",
            sv[0], sv[1], sv[2], sv[3], sv[4], sv[5], sv[6]);
    }
    for (auto& dr : g_draws)
    {
        if (combinePs && (dr.ps == "94ebfbaef8847e35" || dr.ps == "88bb7688e2536007"))
            continue;   // sun pass: only its resources are used
        // EMU_SKIP_WATER: do not draw the water surfaces (they refract the CAPTURED scene copy, which predates our
        // combine changes), to see what the combine put on the riverbed
        if (getenv("EMU_SKIP_WATER") && (dr.vs == "92210d1703fadd70" || dr.vs == "7764cb7bf24c6b10"))
            continue;
        // EMU_SKIP_PS=<pixel shader hash>: leave those draws out (e.g. to see which river variant covers which pixels)
        if (getenv("EMU_SKIP_PS") && dr.ps == getenv("EMU_SKIP_PS"))
            continue;
        std::vector<char> vsb = ReadFile("sh_" + dr.vs + ".dxbc"), psb = ReadFile("sh_" + dr.ps + ".dxbc");
        ID3D11VertexShader* vs = nullptr;
        ID3D11PixelShader* ps = nullptr;
        g_dev->CreateVertexShader(vsb.data(), vsb.size(), nullptr, &vs);
        g_dev->CreatePixelShader(psb.data(), psb.size(), nullptr, &ps);
        std::vector<D3D11_INPUT_ELEMENT_DESC> el;
        for (auto& l : dr.layout)
        {
            D3D11_INPUT_ELEMENT_DESC e = {};
            e.SemanticName = l.name.c_str();
            e.SemanticIndex = l.idx;
            e.Format = (DXGI_FORMAT)l.fmt;
            e.InputSlot = l.slot;
            e.AlignedByteOffset = l.off;
            e.InputSlotClass = l.perInst ? D3D11_INPUT_PER_INSTANCE_DATA : D3D11_INPUT_PER_VERTEX_DATA;
            e.InstanceDataStepRate = l.rate;
            el.push_back(e);
        }
        ID3D11InputLayout* il = nullptr;
        if (FAILED(g_dev->CreateInputLayout(el.data(), (UINT)el.size(), vsb.data(), vsb.size(), &il)))
            printf("input layout failed EID %d\n", dr.eid);
        g_ctx->ClearState();
        g_ctx->IASetInputLayout(il);
        g_ctx->IASetPrimitiveTopology((hs && (dr.vs == "92210d1703fadd70" || dr.vs == "7764cb7bf24c6b10"))
            ? D3D11_PRIMITIVE_TOPOLOGY_3_CONTROL_POINT_PATCHLIST : Topo(dr.topo));
        for (auto& v : dr.vbs)
        {
            ID3D11Buffer* b = MakeBuffer(ReadFile("buf_" + std::to_string(v.id) + ".bin"), D3D11_BIND_VERTEX_BUFFER);
            UINT stride = v.stride, off = v.off;
            g_ctx->IASetVertexBuffers(v.slot, 1, &b, &stride, &off);
        }
        if (dr.ib)
        {
            ID3D11Buffer* b = MakeBuffer(ReadFile("buf_" + std::to_string(dr.ib) + ".bin"), D3D11_BIND_INDEX_BUFFER);
            g_ctx->IASetIndexBuffer(b, (DXGI_FORMAT)dr.ibFmt, dr.ibOff);
        }
        bool tessThis = hs && (dr.vs == "92210d1703fadd70" || dr.vs == "7764cb7bf24c6b10");
        for (auto& c : dr.cbs)
        {
            ID3D11Buffer* b = MakeBuffer(ReadFile(c.file), D3D11_BIND_CONSTANT_BUFFER);
            if (c.stage == "VS") g_ctx->VSSetConstantBuffers(c.slot, 1, &b); else g_ctx->PSSetConstantBuffers(c.slot, 1, &b);
            if (tessThis && c.stage == "VS" && c.slot == 2)
            {
                g_ctx->HSSetConstantBuffers(2, 1, &b);
                g_ctx->DSSetConstantBuffers(2, 1, &b);
            }
        }
        if (tessThis)
        {
            g_ctx->HSSetShader(hs, nullptr, 0);
            g_ctx->DSSetShader(ds, nullptr, 0);
            g_ctx->HSSetConstantBuffers(12, 1, &waterCb);
            g_ctx->DSSetConstantBuffers(12, 1, &waterCb);
            g_ctx->DSSetShaderResources(0, 1, &flowSrv);
            g_ctx->DSSetSamplers(0, 1, &flowSmp);
            if (r3dir)
            {
                ID3D11ShaderResourceView* s4[4] = { flowSrv, r3Srv[0], r3Srv[1], r3Srv[2] };
                g_ctx->DSSetShaderResources(0, 4, s4);
                g_ctx->DSSetConstantBuffers(8, 1, &r3Cb);
            }
        }
        for (auto& v : dr.srvs)
        {
            ID3D11ShaderResourceView* s = MakeSrv(v);
            if (v.stage == "VS") g_ctx->VSSetShaderResources(v.slot, 1, &s); else g_ctx->PSSetShaderResources(v.slot, 1, &s);
        }
        for (auto& v : dr.smps)
        {
            ID3D11SamplerState* s = MakeSampler(v);
            if (v.stage == "VS") g_ctx->VSSetSamplers(v.slot, 1, &s); else g_ctx->PSSetSamplers(v.slot, 1, &s);
        }
        g_ctx->VSSetShader(vs, nullptr, 0);
        g_ctx->PSSetShader(ps, nullptr, 0);
        if (swapPs && dr.ps == swapHash)
        {
            g_ctx->PSSetShader(swapPs, nullptr, 0);
            if (r3Cb)
            {
                ID3D11ShaderResourceView* ovs[6] = { r3Srv[0], r3Srv[1], r3Srv[2], r3FoamSrv, r3SurfSrv, r3RipSrv };   // t21 fine ripples (EMU_R3_RIP)
                g_ctx->PSSetShaderResources(16, 6, ovs);
                g_ctx->PSSetConstantBuffers(8, 1, &r3Cb);
                if (raftSrv[0]) g_ctx->PSSetShaderResources(23, 3, raftSrv);   // EMU_R3_RAFTS
                if (mudSrv) g_ctx->PSSetShaderResources(26, 1, &mudSrv);       // EMU_R3_MUD
            }
            if (sunCb)
            {
                g_ctx->PSSetConstantBuffers(9, 1, &sunCb);   // EMU_SUN: the sun pass's shadow settings (water_shadow.hlsli)
            }
            if (panoCs && !panoSrv)
            {
                ID3D11ShaderResourceView* t3 = nullptr;
                ID3D11ShaderResourceView* t13 = nullptr;
                ID3D11Buffer* b0 = nullptr;
                ID3D11Buffer* b2 = nullptr;
                g_ctx->PSGetShaderResources(3, 1, &t3);
                g_ctx->PSGetShaderResources(13, 1, &t13);
                g_ctx->PSGetConstantBuffers(0, 1, &b0);
                g_ctx->PSGetConstantBuffers(2, 1, &b2);
                D3D11_TEXTURE2D_DESC td = {};
                td.Width = 512; td.Height = 128; td.MipLevels = td.ArraySize = 1; td.Format = DXGI_FORMAT_R16G16B16A16_FLOAT; td.SampleDesc.Count = 1;
                td.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS;
                ID3D11Texture2D* pt[2] = {};
                ID3D11ShaderResourceView* ps2[2] = {};
                for (int k = 0; k < 2; ++k) { g_dev->CreateTexture2D(&td, nullptr, &pt[k]); g_dev->CreateShaderResourceView(pt[k], nullptr, &ps2[k]); }
                ID3D11UnorderedAccessView* pu = nullptr;
                g_dev->CreateUnorderedAccessView(pt[1], nullptr, &pu);
                float pc[4] = { 0.25f, 1.0f / 3600.0f, 1.0f, 0.0f };   // first run: reset
                std::vector<char> pcv((char*)pc, (char*)pc + sizeof(pc));
                ID3D11Buffer* pcb = MakeBuffer(pcv, D3D11_BIND_CONSTANT_BUFFER);
                D3D11_SAMPLER_DESC lsd = {};
                lsd.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
                lsd.AddressU = lsd.AddressV = lsd.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
                lsd.MaxLOD = D3D11_FLOAT32_MAX;
                ID3D11SamplerState* lin = nullptr;
                g_dev->CreateSamplerState(&lsd, &lin);
                ID3D11Buffer* ccb[11] = {};
                ccb[0] = b0; ccb[2] = b2; ccb[10] = pcb;
                g_ctx->CSSetConstantBuffers(0, 11, ccb);
                ID3D11ShaderResourceView* cin[3] = { t3, t13, ps2[0] };
                g_ctx->CSSetShaderResources(0, 3, cin);
                g_ctx->CSSetSamplers(0, 1, &lin);
                g_ctx->CSSetShader(panoCs, nullptr, 0);
                g_ctx->CSSetUnorderedAccessViews(0, 1, &pu, nullptr);
                g_ctx->Dispatch(512 / 8, 128 / 8, 1);
                ID3D11ShaderResourceView* nsr[3] = {};
                ID3D11UnorderedAccessView* nu = nullptr;
                g_ctx->CSSetShaderResources(0, 3, nsr);
                g_ctx->CSSetUnorderedAccessViews(0, 1, &nu, nullptr);
                panoSrv = ps2[1];
                D3D11_TEXTURE2D_DESC rd2 = td;
                rd2.Width = 1;
                ID3D11Texture2D* rt2 = nullptr;
                ID3D11UnorderedAccessView* ru = nullptr;
                g_dev->CreateTexture2D(&rd2, nullptr, &rt2);
                g_dev->CreateShaderResourceView(rt2, nullptr, &rowsSrv);
                g_dev->CreateUnorderedAccessView(rt2, nullptr, &ru);
                g_ctx->CSSetShader(rowsCs, nullptr, 0);
                g_ctx->CSSetShaderResources(0, 1, &panoSrv);
                g_ctx->CSSetUnorderedAccessViews(0, 1, &ru, nullptr);
                g_ctx->Dispatch(1, 1, 1);
                g_ctx->CSSetShaderResources(0, 3, nsr);
                g_ctx->CSSetUnorderedAccessViews(0, 1, &nu, nullptr);
                // how much of the hemisphere this view saw, and its mean colour (the sky pixels of the capture's scene copy)
                D3D11_TEXTURE2D_DESC sd2 = td;
                sd2.BindFlags = 0; sd2.Usage = D3D11_USAGE_STAGING; sd2.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
                ID3D11Texture2D* st = nullptr;
                g_dev->CreateTexture2D(&sd2, nullptr, &st);
                g_ctx->CopyResource(st, pt[1]);
                D3D11_MAPPED_SUBRESOURCE m;
                int seen = 0;
                double mean[3] = { 0, 0, 0 };
                if (SUCCEEDED(g_ctx->Map(st, 0, D3D11_MAP_READ, 0, &m)))
                {
                    auto h2f = [](unsigned short h) { unsigned e = (h >> 10) & 31, f = h & 1023; float v = e == 0 ? f / 1024.0f * powf(2.0f, -14.0f) : (1 + f / 1024.0f) * powf(2.0f, (float)e - 15.0f); return (h & 0x8000) ? -v : v; };
                    for (int y = 0; y < 128; ++y)
                        for (int x = 0; x < 512; ++x)
                        {
                            const unsigned short* q = (const unsigned short*)((const char*)m.pData + y * m.RowPitch) + x * 4;
                            if (h2f(q[3]) < 0.5f) continue;
                            ++seen;
                            for (int c = 0; c < 3; ++c) mean[c] += h2f(q[c]);
                        }
                    g_ctx->Unmap(st, 0);
                }
                printf("EMU_R3_PANO: sky map from the river draw's scene copy: %d of %d texels seen, mean colour (%.3f %.3f %.3f)\n", seen, 512 * 128,
                    seen ? mean[0] / seen : 0.0, seen ? mean[1] / seen : 0.0, seen ? mean[2] / seen : 0.0);
                if (t3) t3->Release();
                if (t13) t13->Release();
                if (b0) b0->Release();
                if (b2) b2->Release();
            }
            if (panoSrv)
            {
                ID3D11ShaderResourceView* sk[2] = { panoSrv, rowsSrv };
                g_ctx->PSSetShaderResources(27, 2, sk);   // t27, t28: the real sky for the reflection chain
            }
        }
        if (combinePs && dr.ps == "b94d5406d4afc98b")
        {
            g_ctx->PSSetShader(combinePs, nullptr, 0);
            ID3D11ShaderResourceView* gi3[3] = { nullptr, caSunOnly, caDark };   // t14 GI (none), t15, t16
            g_ctx->PSSetShaderResources(14, 3, gi3);
            ID3D11ShaderResourceView* ca[3] = { surfSrv, caNormal, caShadow };   // t17..t19
            g_ctx->PSSetShaderResources(17, 3, ca);
            if (wetSrv)
            {
                g_ctx->PSSetShaderResources(21, 1, &wetSrv);   // EMU_R3_WET: river wet map
            }
            g_ctx->PSSetSamplers(12, 1, &caCmp);
            g_ctx->PSSetConstantBuffers(11, 1, &waterCb);
            g_ctx->PSSetConstantBuffers(12, 1, &caParams);
            g_ctx->PSSetConstantBuffers(13, 1, &caLight);
            if (sunCb)
            {
                g_ctx->PSSetConstantBuffers(9, 1, &sunCb);   // EMU_SUN: the sun pass's settings for the reflected caustics
            }
            g_ctx->PSSetShaderResources(25, 1, &r3RipSrv);   // EMU_R3_RIP: fine ripples for the caustics (t24 atmosphere: none offline)
        }
        D3D11_BLEND_DESC bd = {};
        bd.RenderTarget[0].BlendEnable = dr.blend[0];
        bd.RenderTarget[0].SrcBlend = (D3D11_BLEND)dr.blend[1];
        bd.RenderTarget[0].DestBlend = (D3D11_BLEND)dr.blend[2];
        bd.RenderTarget[0].BlendOp = (D3D11_BLEND_OP)dr.blend[3];
        bd.RenderTarget[0].SrcBlendAlpha = (D3D11_BLEND)dr.blend[4];
        bd.RenderTarget[0].DestBlendAlpha = (D3D11_BLEND)dr.blend[5];
        bd.RenderTarget[0].BlendOpAlpha = (D3D11_BLEND_OP)dr.blend[6];
        bd.RenderTarget[0].RenderTargetWriteMask = (UINT8)dr.blend[7];
        ID3D11BlendState* bs = nullptr;
        g_dev->CreateBlendState(&bd, &bs);
        float bf[4] = {};
        g_ctx->OMSetBlendState(bs, bf, 0xffffffff);
        D3D11_DEPTH_STENCIL_DESC dd = {};
        dd.DepthEnable = dr.depth[0];
        dd.DepthWriteMask = dr.depth[1] ? D3D11_DEPTH_WRITE_MASK_ALL : D3D11_DEPTH_WRITE_MASK_ZERO;
        dd.DepthFunc = (D3D11_COMPARISON_FUNC)dr.depth[2];
        dd.StencilEnable = dr.depth[3];
        dd.StencilReadMask = (UINT8)dr.depth[4];
        dd.StencilWriteMask = (UINT8)dr.depth[5];
        dd.FrontFace.StencilFunc = (D3D11_COMPARISON_FUNC)dr.depth[6];
        dd.FrontFace.StencilPassOp = (D3D11_STENCIL_OP)dr.depth[7];
        dd.FrontFace.StencilFailOp = (D3D11_STENCIL_OP)dr.depth[8];
        dd.FrontFace.StencilDepthFailOp = (D3D11_STENCIL_OP)dr.depth[9];
        dd.BackFace = dd.FrontFace;
        ID3D11DepthStencilState* dss = nullptr;
        g_dev->CreateDepthStencilState(&dd, &dss);
        g_ctx->OMSetDepthStencilState(dss, dr.depth[10]);
        D3D11_RASTERIZER_DESC rd = {};
        rd.FillMode = dr.fill == "Wireframe" ? D3D11_FILL_WIREFRAME : D3D11_FILL_SOLID;
        rd.CullMode = dr.cull == "Front" ? D3D11_CULL_FRONT : (dr.cull == "Back" ? D3D11_CULL_BACK : D3D11_CULL_NONE);
        rd.FrontCounterClockwise = dr.ccw;
        rd.DepthClipEnable = dr.clip;
        ID3D11RasterizerState* rs = nullptr;
        g_dev->CreateRasterizerState(&rd, &rs);
        g_ctx->RSSetState(rs);
        D3D11_VIEWPORT vp = { dr.vp[0], dr.vp[1], dr.vp[2], dr.vp[3], dr.vp[4], dr.vp[5] };
        g_ctx->RSSetViewports(1, &vp);
        D3D11_RENDER_TARGET_VIEW_DESC rvd = {};
        rvd.Format = (DXGI_FORMAT)dr.rtvFmt;
        rvd.ViewDimension = D3D11_RTV_DIMENSION_TEXTURE2D;
        ID3D11RenderTargetView* rtv = nullptr;
        g_dev->CreateRenderTargetView(rt.tex, &rvd, &rtv);
        ID3D11DepthStencilView* dsv = nullptr;
        if (dr.dsv && g_tex.count(dr.dsv) && g_tex[dr.dsv].tex)
        {
            D3D11_DEPTH_STENCIL_VIEW_DESC dvd = {};
            dvd.Format = (DXGI_FORMAT)dr.dsvFmt;
            dvd.ViewDimension = D3D11_DSV_DIMENSION_TEXTURE2D;
            dvd.Flags = D3D11_DSV_READ_ONLY_DEPTH | D3D11_DSV_READ_ONLY_STENCIL;   // river reads depth only
            if (FAILED(g_dev->CreateDepthStencilView(g_tex[dr.dsv].tex, &dvd, &dsv)))
                printf("DSV failed EID %d fmt %d\n", dr.eid, dr.dsvFmt);
        }
        ID3D11RenderTargetView* rtv1 = nullptr;
        if (rt1Tex)
        {
            g_dev->CreateRenderTargetView(rt1Tex, &rvd, &rtv1);
        }
        ID3D11RenderTargetView* rtvs[2] = { rtv, rtv1 };
        g_ctx->OMSetRenderTargets(rt1Tex ? 2 : 1, rtvs, dsv);
        auto issueDraw = [&]() {
            if (dr.indexed)
                g_ctx->DrawIndexedInstanced(dr.count, dr.inst, dr.start, dr.base, dr.startInst);
            else
                g_ctx->DrawInstanced(dr.count, dr.inst, dr.start, dr.startInst);
        };
        // EMU_GPU_TIME=<repeats>: the swapped (our) river draws are timed on the GPU (mean of <repeats> extra draws, so the image of
        // such a run is not the frame) and their shaded pixels counted (occlusion query): the cost study of 2026-10-24
        static int s_timeRep = getenv("EMU_GPU_TIME") ? atoi(getenv("EMU_GPU_TIME")) : 0;
        if (s_timeRep > 0 && swapPs && dr.ps == swapHash)
        {
            D3D11_QUERY_DESC od = { D3D11_QUERY_OCCLUSION, 0 };
            D3D11_QUERY_DESC dj = { D3D11_QUERY_TIMESTAMP_DISJOINT, 0 };
            D3D11_QUERY_DESC ts = { D3D11_QUERY_TIMESTAMP, 0 };
            ID3D11Query* oq = nullptr;
            ID3D11Query* dq = nullptr;
            ID3D11Query* t0 = nullptr;
            ID3D11Query* t1 = nullptr;
            g_dev->CreateQuery(&od, &oq);
            g_dev->CreateQuery(&dj, &dq);
            g_dev->CreateQuery(&ts, &t0);
            g_dev->CreateQuery(&ts, &t1);
            static bool s_warm = false;
            if (!s_warm)
            {
                // a laptop GPU idles at a few hundred MHz: keep it busy ~1 s first so every timed draw runs at full clock
                s_warm = true;
                D3D11_QUERY_DESC ev = { D3D11_QUERY_EVENT, 0 };
                ID3D11Query* eq = nullptr;
                g_dev->CreateQuery(&ev, &eq);
                ULONGLONG t = GetTickCount64();
                while (GetTickCount64() - t < 1500)
                {
                    for (int r = 0; r < 50; ++r)
                        issueDraw();
                    g_ctx->End(eq);
                    BOOL done = FALSE;
                    while (g_ctx->GetData(eq, &done, sizeof(done), 0) == S_FALSE) {}
                }
                eq->Release();
            }
            g_ctx->Begin(oq);
            issueDraw();
            g_ctx->End(oq);
            UINT64 px = 0;
            while (g_ctx->GetData(oq, &px, sizeof(px), 0) == S_FALSE) {}
            g_ctx->Begin(dq);
            g_ctx->End(t0);
            for (int r = 0; r < s_timeRep; ++r)
                issueDraw();
            g_ctx->End(t1);
            g_ctx->End(dq);
            D3D11_QUERY_DATA_TIMESTAMP_DISJOINT dd = {};
            while (g_ctx->GetData(dq, &dd, sizeof(dd), 0) == S_FALSE) {}
            UINT64 a = 0, b = 0;
            while (g_ctx->GetData(t0, &a, sizeof(a), 0) == S_FALSE) {}
            while (g_ctx->GetData(t1, &b, sizeof(b), 0) == S_FALSE) {}
            if (!dd.Disjoint && dd.Frequency > 0)
            {
                g_emuGpuMs += (double)(b - a) / (double)dd.Frequency * 1000.0 / (double)s_timeRep;
            }
            g_emuGpuPx += px;
            g_emuGpuDraws += 1;
            oq->Release();
            dq->Release();
            t0->Release();
            t1->Release();
        }
        else
        {
            issueDraw();
        }
        if (r3Overlay && !swapPs && tessThis && dr.vs == "92210d1703fadd70" && dr.indexed)
        {
            // the plugin's second pass: same mesh untessellated, our pixel shader, Fox's blend / depth state
            ID3D11ShaderResourceView* ov[3] = { r3Srv[0], r3Srv[1], r3Srv[2] };
            g_ctx->HSSetShader(nullptr, nullptr, 0);
            g_ctx->DSSetShader(nullptr, nullptr, 0);
            g_ctx->IASetPrimitiveTopology(Topo(dr.topo));
            g_ctx->PSSetShader(r3Overlay, nullptr, 0);
            g_ctx->PSSetShaderResources(16, 3, ov);
            g_ctx->PSSetConstantBuffers(8, 1, &r3Cb);
            g_ctx->PSSetShaderResources(19, 1, &r3FoamSrv);
            g_ctx->DrawIndexedInstanced(dr.count, dr.inst, dr.start, dr.base, dr.startInst);
        }
    }
    if (g_emuGpuDraws > 0)
    {
        D3D11_TEXTURE2D_DESC rdsc = {};
        rt.tex->GetDesc(&rdsc);
        printf("EMU_GPU: %d river draws, %.3f ms (sum of their GPU times), %llu pixels shaded = %.2f x the frame\n", g_emuGpuDraws,
            g_emuGpuMs, (unsigned long long)g_emuGpuPx, (double)g_emuGpuPx / (double)(rdsc.Width * rdsc.Height));
    }
    std::string tag = getenv("EMU_TAG") ? getenv("EMU_TAG") : "";
    SaveBgra(rt.tex, outDir + "\\emu_" + cap + "_ours" + tag + ".bgra");
    if (rt1Tex)
    {
        SaveBgra(rt1Tex, outDir + "\\emu_" + cap + "_ours" + tag + "_rt1.bgra");
    }
    // reference after the same draws, from RenderDoc
    std::vector<char> after = ReadFile("ref_after.bin");
    if (!after.empty())
    {
        FILE* f = nullptr;
        fopen_s(&f, (outDir + "\\emu_" + cap + "_fox.bgra").c_str(), "wb");
        fwrite(after.data(), 1, after.size(), f);
        fclose(f);
    }
    printf("DONE_EMU\n");
    return 0;
}
