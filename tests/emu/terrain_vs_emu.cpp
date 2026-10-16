// Terrain vertex-shader emulator (ADR-0043 amendment 4, step T0). For each exported terrain draw
// (captures/emu/<capture>/, tools/rdc_export_draws.py) it runs Fox's own VS bytecode and our port
// (src/shaders/custom/ground_terrain_vs.hlsl, vs_base or vs_depth by the shader's outputs) on the same vertices,
// captures every output with stream-out, and compares them component by component.
//
// Usage: terrain_vs_emu.exe <capture>     (from the repo root)
// Prints per draw: vertices, max abs / max relative error per output, and PASS / FAIL (all within 1e-4 relative or
// 1e-5 absolute; clip-space position within 1e-4 of w).

#include <d3d11.h>
#include <d3dcompiler.h>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <map>
#include <sstream>
#include <string>
#include <vector>

#pragma comment(lib, "d3d11.lib")
#pragma comment(lib, "d3dcompiler.lib")
#pragma comment(lib, "dxguid.lib")

static ID3D11Device* g_dev = nullptr;
static ID3D11DeviceContext* g_ctx = nullptr;
static std::string g_dir;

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

struct Tex
{
    int fmt = 0, w = 0, h = 0, depth = 1, arr = 1, mips = 1, cube = 0;
    ID3D11Texture2D* tex = nullptr;
};
static std::map<int, Tex> g_tex;

static void CreateTex(int id, Tex& t)
{
    std::vector<std::vector<char>> blobs;
    std::vector<D3D11_SUBRESOURCE_DATA> sd;
    for (int m = 0; m < t.mips; ++m)
    {
        UINT mw = (t.w >> m) ? (t.w >> m) : 1;
        UINT mh = (t.h >> m) ? (t.h >> m) : 1;
        char name[96];
        sprintf_s(name, "tex_%d_m%d_s0.bin", id, m);
        blobs.push_back(ReadFile(name));
        D3D11_SUBRESOURCE_DATA x = {};
        x.pSysMem = blobs.back().data();
        x.SysMemPitch = RowPitch(t.fmt, mw);
        x.SysMemSlicePitch = x.SysMemPitch * (IsBlock(t.fmt) ? (mh + 3) / 4 : mh);
        sd.push_back(x);
    }
    for (auto& b : blobs)
    {
        if (b.empty()) return;
    }
    D3D11_TEXTURE2D_DESC d = {};
    d.Width = t.w;
    d.Height = t.h;
    d.MipLevels = t.mips;
    d.ArraySize = 1;
    d.Format = (DXGI_FORMAT)t.fmt;
    d.SampleDesc.Count = 1;
    d.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    if (FAILED(g_dev->CreateTexture2D(&d, sd.data(), &t.tex)))
    {
        printf("CreateTexture2D failed id %d fmt %d\n", id, t.fmt);
    }
}

struct Draw
{
    int eid = 0, count = 0, start = 0, base = 0;
    std::string vs;
    struct Cb { std::string stage; int slot; std::string file; };
    std::vector<Cb> cbs;
    int vbId = 0, vbStride = 0, vbOff = 0, ib = 0, ibFmt = 57, ibOff = 0;
    struct Srv { std::string stage; int slot, id, fmt; std::string dim; int firstMip, numMips, a, b; };
    std::vector<Srv> srvs;
    struct Smp { std::string stage; int slot, minL, magL, mipL, aniso, cmp, au, av, aw, func; float maxAniso, minLod, maxLod; };
    std::vector<Smp> smps;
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
        else if (k == "DRAW") { cur = Draw(); int inst, si, idx; s >> cur.eid >> cur.count >> cur.start >> cur.base >> inst >> si >> idx; }
        else if (k == "SHADER") { std::string st, h; s >> st >> h; if (st == "VS") cur.vs = h; }
        else if (k == "CB") { Draw::Cb c; s >> c.stage >> c.slot >> c.file; cur.cbs.push_back(c); }
        else if (k == "VB") { int slot; s >> slot >> cur.vbId >> cur.vbStride >> cur.vbOff; }
        else if (k == "IB") s >> cur.ib >> cur.ibFmt >> cur.ibOff;
        else if (k == "SRV") { Draw::Srv v; s >> v.stage >> v.slot >> v.id >> v.fmt >> v.dim >> v.firstMip >> v.numMips >> v.a >> v.b; cur.srvs.push_back(v); }
        else if (k == "SMP") { Draw::Smp v; s >> v.stage >> v.slot >> v.minL >> v.magL >> v.mipL >> v.aniso >> v.cmp >> v.au >> v.av >> v.aw >> v.func >> v.maxAniso >> v.minLod >> v.maxLod; cur.smps.push_back(v); }
        else if (k == "END") g_draws.push_back(cur);
    }
}

static ID3D11Buffer* MakeBuffer(const void* data, size_t n, UINT bind)
{
    D3D11_BUFFER_DESC bd = {};
    bd.ByteWidth = (UINT)((n + 15) & ~size_t(15));
    bd.BindFlags = bind;
    std::vector<char> padded(bd.ByteWidth, 0);
    memcpy(padded.data(), data, n);
    D3D11_SUBRESOURCE_DATA sd = { padded.data(), 0, 0 };
    ID3D11Buffer* b = nullptr;
    g_dev->CreateBuffer(&bd, &sd, &b);
    return b;
}

// One stream-out element per output register component range, in output-signature order.
struct SoLayout
{
    std::vector<D3D11_SO_DECLARATION_ENTRY> decl;
    std::vector<std::string> names;
    std::vector<int> widths;
    std::vector<std::string> nameStore;
    UINT stride = 0;
};

static SoLayout LayoutFromSignature(ID3DBlob* code)
{
    SoLayout l;
    ID3D11ShaderReflection* r = nullptr;
    D3DReflect(code->GetBufferPointer(), code->GetBufferSize(), IID_ID3D11ShaderReflection, (void**)&r);
    D3D11_SHADER_DESC sd = {};
    r->GetDesc(&sd);
    l.nameStore.reserve(sd.OutputParameters);
    for (UINT i = 0; i < sd.OutputParameters; ++i)
    {
        D3D11_SIGNATURE_PARAMETER_DESC p = {};
        r->GetOutputParameterDesc(i, &p);
        int first = 0, n = 0;
        for (int c = 0; c < 4; ++c)
        {
            if (p.Mask & (1 << c))
            {
                if (n == 0) first = c;
                ++n;
            }
        }
        l.nameStore.push_back(p.SemanticName);
        D3D11_SO_DECLARATION_ENTRY e = {};
        e.Stream = 0;
        e.SemanticIndex = p.SemanticIndex;
        e.StartComponent = 0;   // components of the element, not of its register (TEXCOORD2 sits in yzw)
        (void)first;
        e.ComponentCount = (BYTE)n;
        e.OutputSlot = 0;
        l.decl.push_back(e);
        char nm[64];
        sprintf_s(nm, "%s%u", p.SemanticName, p.SemanticIndex);
        l.names.push_back(nm);
        l.widths.push_back(n);
        l.stride += 4 * n;
    }
    for (size_t i = 0; i < l.decl.size(); ++i)
    {
        l.decl[i].SemanticName = l.nameStore[i].c_str();
    }
    r->Release();
    return l;
}

static bool Run(const Draw& d, ID3DBlob* vsCode, const std::vector<char>& verts, UINT nVerts, std::vector<float>& out,
    SoLayout& lay)
{
    lay = LayoutFromSignature(vsCode);
    ID3D11VertexShader* vs = nullptr;
    ID3D11GeometryShader* so = nullptr;
    if (FAILED(g_dev->CreateVertexShader(vsCode->GetBufferPointer(), vsCode->GetBufferSize(), nullptr, &vs)))
    {
        printf("  CreateVertexShader failed\n");
        return false;
    }
    UINT strides[1] = { lay.stride };
    HRESULT hr = g_dev->CreateGeometryShaderWithStreamOutput(vsCode->GetBufferPointer(), vsCode->GetBufferSize(), lay.decl.data(),
        (UINT)lay.decl.size(), strides, 1, D3D11_SO_NO_RASTERIZED_STREAM, nullptr, &so);
    if (FAILED(hr))
    {
        printf("  stream-out GS failed %08lx\n", hr);
        return false;
    }
    D3D11_INPUT_ELEMENT_DESC ie = { "POSITION", 0, DXGI_FORMAT_R16G16_FLOAT, 0, 0, D3D11_INPUT_PER_VERTEX_DATA, 0 };
    ID3D11InputLayout* il = nullptr;
    g_dev->CreateInputLayout(&ie, 1, vsCode->GetBufferPointer(), vsCode->GetBufferSize(), &il);
    ID3D11Buffer* vb = MakeBuffer(verts.data(), verts.size(), D3D11_BIND_VERTEX_BUFFER);
    D3D11_BUFFER_DESC ob = {};
    ob.ByteWidth = lay.stride * nVerts;
    ob.BindFlags = D3D11_BIND_STREAM_OUTPUT;
    ID3D11Buffer* sob = nullptr;
    g_dev->CreateBuffer(&ob, nullptr, &sob);
    ob.BindFlags = 0;
    ob.Usage = D3D11_USAGE_STAGING;
    ob.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    ID3D11Buffer* st = nullptr;
    g_dev->CreateBuffer(&ob, nullptr, &st);

    g_ctx->ClearState();
    for (auto& c : d.cbs)
    {
        if (c.stage != "VS") continue;
        std::vector<char> b = ReadFile(c.file);
        ID3D11Buffer* cb = MakeBuffer(b.data(), b.size(), D3D11_BIND_CONSTANT_BUFFER);
        g_ctx->VSSetConstantBuffers(c.slot, 1, &cb);
        cb->Release();
    }
    for (auto& v : d.srvs)
    {
        if (v.stage != "VS") continue;
        auto it = g_tex.find(v.id);
        if (it == g_tex.end() || it->second.tex == nullptr) { printf("  texture %d missing\n", v.id); continue; }
        D3D11_SHADER_RESOURCE_VIEW_DESC sd = {};
        sd.Format = (DXGI_FORMAT)v.fmt;
        sd.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
        sd.Texture2D.MostDetailedMip = v.firstMip;
        sd.Texture2D.MipLevels = v.numMips;
        ID3D11ShaderResourceView* s = nullptr;
        g_dev->CreateShaderResourceView(it->second.tex, &sd, &s);
        g_ctx->VSSetShaderResources(v.slot, 1, &s);
        if (s) s->Release();
    }
    for (auto& v : d.smps)
    {
        if (v.stage != "VS") continue;
        D3D11_SAMPLER_DESC sd = {};
        sd.Filter = (D3D11_FILTER)((v.minL << 4) | (v.magL << 2) | v.mipL);
        sd.AddressU = (D3D11_TEXTURE_ADDRESS_MODE)v.au;
        sd.AddressV = (D3D11_TEXTURE_ADDRESS_MODE)v.av;
        sd.AddressW = (D3D11_TEXTURE_ADDRESS_MODE)v.aw;
        sd.ComparisonFunc = D3D11_COMPARISON_NEVER;
        sd.MaxAnisotropy = 1;
        sd.MinLOD = v.minLod;
        sd.MaxLOD = v.maxLod;
        ID3D11SamplerState* s = nullptr;
        g_dev->CreateSamplerState(&sd, &s);
        g_ctx->VSSetSamplers(v.slot, 1, &s);
        if (s) s->Release();
    }
    UINT stride = 4, off = 0;
    g_ctx->IASetVertexBuffers(0, 1, &vb, &stride, &off);
    g_ctx->IASetInputLayout(il);
    g_ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_POINTLIST);
    g_ctx->VSSetShader(vs, nullptr, 0);
    g_ctx->GSSetShader(so, nullptr, 0);
    UINT soOff = 0;
    g_ctx->SOSetTargets(1, &sob, &soOff);
    g_ctx->Draw(nVerts, 0);
    ID3D11Buffer* none = nullptr;
    g_ctx->SOSetTargets(1, &none, &soOff);
    g_ctx->CopyResource(st, sob);
    D3D11_MAPPED_SUBRESOURCE m = {};
    g_ctx->Map(st, 0, D3D11_MAP_READ, 0, &m);
    out.assign((const float*)m.pData, (const float*)m.pData + lay.stride / 4 * nVerts);
    g_ctx->Unmap(st, 0);
    st->Release();
    sob->Release();
    vb->Release();
    il->Release();
    so->Release();
    vs->Release();
    return true;
}

int main(int argc, char** argv)
{
    if (argc < 2)
    {
        printf("usage: terrain_vs_emu <capture>\n");
        return 2;
    }
    g_dir = std::string("captures\\emu\\") + argv[1];
    D3D_FEATURE_LEVEL fl = D3D_FEATURE_LEVEL_11_0;
    if (FAILED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, &fl, 1, D3D11_SDK_VERSION, &g_dev, nullptr, &g_ctx)))
    {
        printf("no D3D11 device\n");
        return 1;
    }
    Parse();
    for (auto& kv : g_tex) CreateTex(kv.first, kv.second);
    int fails = 0, runs = 0;
    for (auto& d : g_draws)
    {
        std::vector<char> foxBytes = ReadFile("sh_" + d.vs + ".dxbc");
        if (foxBytes.empty()) continue;
        ID3DBlob* fox = nullptr;
        D3DCreateBlob(foxBytes.size(), &fox);
        memcpy(fox->GetBufferPointer(), foxBytes.data(), foxBytes.size());
        // ours: vs_depth when Fox's VS outputs COLOR0 (depth / shadow), else vs_base
        SoLayout probe = LayoutFromSignature(fox);
        bool depth = !probe.names.empty() && probe.names[0] == "COLOR0";
        ID3DBlob* ours = nullptr;
        ID3DBlob* err = nullptr;
        if (FAILED(D3DCompileFromFile(L"src\\shaders\\custom\\ground_terrain_vs.hlsl", nullptr, nullptr, depth ? "vs_depth" : "vs_base",
                "vs_5_0", D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &ours, &err)))
        {
            printf("compile failed: %s\n", err ? (const char*)err->GetBufferPointer() : "?");
            return 1;
        }
        // expand the indexed draw into a point list of its vertices
        std::vector<char> ib = ReadFile("buf_" + std::to_string(d.ib) + ".bin");
        std::vector<char> vbAll = ReadFile("buf_" + std::to_string(d.vbId) + ".bin");
        std::vector<char> verts;
        const unsigned short* idx = (const unsigned short*)(ib.data() + d.ibOff);
        size_t maxIdx = (ib.size() - d.ibOff) / 2;
        for (int i = 0; i < d.count && (size_t)(d.start + i) < maxIdx; ++i)
        {
            size_t v = (size_t)idx[d.start + i] + d.base;
            size_t o = d.vbOff + v * d.vbStride;
            if (o + 4 <= vbAll.size()) verts.insert(verts.end(), vbAll.begin() + o, vbAll.begin() + o + 4);
        }
        UINT n = (UINT)(verts.size() / 4);
        std::vector<float> a, b;
        SoLayout la, lb;
        if (!Run(d, fox, verts, n, a, la) || !Run(d, ours, verts, n, b, lb))
        {
            ++fails;
            continue;
        }
        if (la.stride != lb.stride)
        {
            printf("EID %d: output layouts differ (%u vs %u bytes)\n", d.eid, la.stride, lb.stride);
            ++fails;
            continue;
        }
        ++runs;
        bool ok = true;
        printf("EID %d  VS %s (%s)  %u vertices\n", d.eid, d.vs.c_str(), depth ? "vs_depth" : "vs_base", n);
        UINT perVert = la.stride / 4;
        int col = 0;
        for (size_t e = 0; e < la.names.size(); ++e)
        {
            double maxAbs = 0.0, maxRel = 0.0;
            bool pos = la.names[e] == "SV_Position0";
            for (UINT v = 0; v < n; ++v)
            {
                double w = pos ? fabs(a[v * perVert + col + 3]) : 0.0;
                for (int c = 0; c < la.widths[e]; ++c)
                {
                    double x = a[v * perVert + col + c], y = b[v * perVert + col + c];
                    double ad = fabs(x - y);
                    double rel = pos ? ad / (w > 1e-6 ? w : 1.0) : ad / (fabs(x) > 1e-3 ? fabs(x) : 1.0);
                    if (ad > maxAbs) maxAbs = ad;
                    if (rel > maxRel) maxRel = rel;
                }
            }
            bool good = maxAbs < 1e-5 || maxRel < 1e-4;
            ok = ok && good;
            printf("  %-14s max abs %.3g  max rel %.3g  %s\n", la.names[e].c_str(), maxAbs, maxRel, good ? "ok" : "DIFFERS");
            col += la.widths[e];
        }
        // a sample vertex for the eye
        if (n > 0)
        {
            printf("  vertex 0 fox:");
            for (UINT c = 0; c < perVert; ++c) printf(" %.6g", a[c]);
            printf("\n  vertex 0 our:");
            for (UINT c = 0; c < perVert; ++c) printf(" %.6g", b[c]);
            printf("\n");
        }
        printf("  %s\n", ok ? "PASS" : "FAIL");
        fails += ok ? 0 : 1;
    }
    printf("RESULT %s (%d draws, %d failed)\n", (fails == 0 && runs > 0) ? "PASS" : "FAIL", runs, fails);
    return fails == 0 && runs > 0 ? 0 : 1;
}
