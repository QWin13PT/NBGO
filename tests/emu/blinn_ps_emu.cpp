// Blinn-family pixel shader emulator (ADR-0062 W3). For each exported model draw (tools/rdc_export_draws.py, e.g.
// captures/emu/4wd_night_blinn: fox3ddf_blin / _clone / _nc, _subnorm / _nu / _nmu, _decal) it draws the draw with
// Fox's VS and
//   F  Fox's own pixel shader bytecode
//   R  Fox's source taken from that bytecode (src/plugin/mgsvcs_fox_source.h, as the plugin does at runtime) and
//      compiled again, unchanged (skip optimisation), with every subset of the USE_* macros the source tests but
//      never defines (Fox passed some on its compile line: USE_DECAL, USE_FACE, USE_CLONE, USE_NRMMASKUV)
// into three B8G8R8A8 targets (Fox's G-buffer) and compares R with F per target. The plugin patches that source for
// the wall relief (W4); this shows the recompiled shader is Fox's before anything is added. Decal draws keep their
// blend states and are drawn over a grey clear. RESULT PASS when every pixel shader has a define set that matches Fox
// bit for bit on all its draws (the plugin's define table, mgsvcs_wall_relief.h).
// Usage: blinn_ps_emu.exe <capture folder under captures\emu>   (repo root)

#define _CRT_SECURE_NO_WARNINGS
#define main terrain_vs_emu_main   // the loaders (ReadFile, Parse, CreateTex, MakeBuffer) of the terrain VS emulator
#include "terrain_vs_emu.cpp"
#undef main
#include "../../src/plugin/mgsvcs_fox_source.h"
#include <array>
#include <set>
#include <cctype>

static const DXGI_FORMAT kRtFmt = DXGI_FORMAT_B8G8R8A8_UNORM;   // Fox's three G-buffer targets

static ID3DBlob* LoadBlob(const std::string& name)
{
    std::vector<char> v = ReadFile(name);
    if (v.empty()) return nullptr;
    ID3DBlob* b = nullptr;
    D3DCreateBlob(v.size(), &b);
    memcpy(b->GetBufferPointer(), v.data(), v.size());
    return b;
}

// Fox's constants, textures and samplers of one stage at the exported draw (as terrain_ps_emu.cpp).
static void BindStage(const Draw& d, const char* stage)
{
    bool vs = strcmp(stage, "VS") == 0;
    for (auto& c : d.cbs)
    {
        if (c.stage != stage) continue;
        std::vector<char> b = ReadFile(c.file);
        ID3D11Buffer* cb = MakeBuffer(b.data(), b.size(), D3D11_BIND_CONSTANT_BUFFER);
        if (vs) g_ctx->VSSetConstantBuffers(c.slot, 1, &cb);
        else g_ctx->PSSetConstantBuffers(c.slot, 1, &cb);
        cb->Release();
    }
    for (auto& v : d.srvs)
    {
        if (v.stage != stage) continue;
        auto it = g_tex.find(v.id);
        if (it == g_tex.end() || it->second.tex == nullptr) continue;
        D3D11_SHADER_RESOURCE_VIEW_DESC sd = {};
        sd.Format = (DXGI_FORMAT)v.fmt;
        sd.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
        sd.Texture2D.MostDetailedMip = v.firstMip;
        sd.Texture2D.MipLevels = v.numMips;
        ID3D11ShaderResourceView* s = nullptr;
        g_dev->CreateShaderResourceView(it->second.tex, &sd, &s);
        if (vs) g_ctx->VSSetShaderResources(v.slot, 1, &s);
        else g_ctx->PSSetShaderResources(v.slot, 1, &s);
        if (s) s->Release();
    }
    for (auto& v : d.smps)
    {
        if (v.stage != stage) continue;
        D3D11_SAMPLER_DESC sd = {};
        sd.Filter = v.aniso ? D3D11_FILTER_ANISOTROPIC : (D3D11_FILTER)((v.minL << 4) | (v.magL << 2) | v.mipL);
        sd.AddressU = (D3D11_TEXTURE_ADDRESS_MODE)v.au;
        sd.AddressV = (D3D11_TEXTURE_ADDRESS_MODE)v.av;
        sd.AddressW = (D3D11_TEXTURE_ADDRESS_MODE)v.aw;
        sd.MaxAnisotropy = v.aniso ? (UINT)v.maxAniso : 1;
        sd.MinLOD = v.minLod;
        sd.MaxLOD = v.maxLod;
        ID3D11SamplerState* s = nullptr;
        g_dev->CreateSamplerState(&sd, &s);
        if (vs) g_ctx->VSSetSamplers(v.slot, 1, &s);
        else g_ctx->PSSetSamplers(v.slot, 1, &s);
        if (s) s->Release();
    }
}

struct Frame
{
    ID3D11Texture2D* rt[3] = {};
    ID3D11RenderTargetView* rtv[3] = {};
};

static Frame MakeFrame(int w, int h)
{
    Frame f;
    D3D11_TEXTURE2D_DESC d = {};
    d.Width = w;
    d.Height = h;
    d.MipLevels = 1;
    d.ArraySize = 1;
    d.Format = kRtFmt;
    d.SampleDesc.Count = 1;
    d.BindFlags = D3D11_BIND_RENDER_TARGET;
    for (int i = 0; i < 3; ++i)
    {
        g_dev->CreateTexture2D(&d, nullptr, &f.rt[i]);
        g_dev->CreateRenderTargetView(f.rt[i], nullptr, &f.rtv[i]);
    }
    return f;
}

static std::vector<unsigned char> ReadRt(ID3D11Texture2D* tex, int w, int h)
{
    D3D11_TEXTURE2D_DESC d = {};
    tex->GetDesc(&d);
    d.BindFlags = 0;
    d.Usage = D3D11_USAGE_STAGING;
    d.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    ID3D11Texture2D* st = nullptr;
    g_dev->CreateTexture2D(&d, nullptr, &st);
    g_ctx->CopyResource(st, tex);
    D3D11_MAPPED_SUBRESOURCE m = {};
    g_ctx->Map(st, 0, D3D11_MAP_READ, 0, &m);
    std::vector<unsigned char> out((size_t)w * h * 4);
    for (int y = 0; y < h; ++y) memcpy(&out[(size_t)y * w * 4], (const char*)m.pData + (size_t)y * m.RowPitch, (size_t)w * 4);
    g_ctx->Unmap(st, 0);
    st->Release();
    return out;
}

struct MDraw
{
    int eid = 0, count = 0, start = 0, base = 0, inst = 1, startInst = 0;
    std::string vs, ps, topo;
    struct L { std::string name; int idx, fmt, slot, off, perInst, rate; };
    std::vector<L> layout;
    struct V { int slot, id, stride, off; };
    std::vector<V> vbs;
    int ib = 0, ibFmt = 57, ibOff = 0;
    std::vector<std::vector<int>> blend;   // per target: enable, src, dst, op, srcA, dstA, opA, mask
    std::string fill = "Solid", cull = "Back";
    int frontCCW = 0;
};

static std::vector<MDraw> ParseModel()
{
    std::vector<MDraw> out;
    std::ifstream f(g_dir + "\\scene.txt");
    std::string line;
    MDraw cur;
    while (std::getline(f, line))
    {
        std::istringstream s(line);
        std::string k;
        s >> k;
        if (k == "DRAW") { cur = MDraw(); int idx; s >> cur.eid >> cur.count >> cur.start >> cur.base >> cur.inst >> cur.startInst >> idx; }
        else if (k == "TOPO") s >> cur.topo;
        else if (k == "SHADER") { std::string st, h; s >> st >> h; if (st == "VS") cur.vs = h; else if (st == "PS") cur.ps = h; }
        else if (k == "LAYOUT") { MDraw::L l; s >> l.name >> l.idx >> l.fmt >> l.slot >> l.off >> l.perInst >> l.rate; cur.layout.push_back(l); }
        else if (k == "VB") { MDraw::V v; s >> v.slot >> v.id >> v.stride >> v.off; cur.vbs.push_back(v); }
        else if (k == "IB") s >> cur.ib >> cur.ibFmt >> cur.ibOff;
        else if (k == "BLEND") { std::vector<int> b(8); for (int& x : b) s >> x; cur.blend.push_back(b); }
        else if (k == "RAST") s >> cur.fill >> cur.cull >> cur.frontCCW;
        else if (k == "END") out.push_back(cur);
    }
    return out;
}

static int FmtBytes(int f)   // DXGI_FORMAT ranges: 128, 96, 64, 32, 16, 8 bits
{
    if (f >= 1 && f <= 4) return 16;
    if (f >= 5 && f <= 8) return 12;
    if (f >= 9 && f <= 22) return 8;
    if (f >= 23 && f <= 47) return 4;
    if (f >= 48 && f <= 59) return 2;
    if (f >= 60 && f <= 65) return 1;
    return 4;   // B8G8R8A8 / X8 (87, 88, 91) and the rest
}

// Every (instance, index) as one vertex with all of the draw's inputs, packed in one buffer (a non-indexed draw).
static UINT Expand(const MDraw& d, std::vector<char>& packed, std::vector<D3D11_INPUT_ELEMENT_DESC>& ie, UINT& stride)
{
    std::map<int, std::vector<char>> bufs;
    std::map<int, MDraw::V> slots;
    for (auto& v : d.vbs)
    {
        slots[v.slot] = v;
        if (!bufs.count(v.id)) bufs[v.id] = ReadFile("buf_" + std::to_string(v.id) + ".bin");
    }
    std::vector<char> ib = ReadFile("buf_" + std::to_string(d.ib) + ".bin");
    stride = 0;
    std::vector<UINT> offs;
    for (auto& l : d.layout)
    {
        offs.push_back(stride);
        stride += FmtBytes(l.fmt);
    }
    ie.clear();
    for (size_t e = 0; e < d.layout.size(); ++e)
    {
        D3D11_INPUT_ELEMENT_DESC x = {};
        x.SemanticName = d.layout[e].name.c_str();
        x.SemanticIndex = d.layout[e].idx;
        x.Format = (DXGI_FORMAT)d.layout[e].fmt;
        x.AlignedByteOffset = offs[e];
        x.InputSlotClass = D3D11_INPUT_PER_VERTEX_DATA;
        ie.push_back(x);
    }
    const bool i32 = d.ibFmt == 42;
    UINT n = 0;
    packed.clear();
    for (int j = 0; j < d.inst; ++j)
    {
        for (int i = 0; i < d.count; ++i)
        {
            size_t at = (size_t)d.ibOff + (size_t)(d.start + i) * (i32 ? 4 : 2);
            if (at + (i32 ? 4 : 2) > ib.size()) break;
            size_t v = (i32 ? *(const unsigned*)(ib.data() + at) : *(const unsigned short*)(ib.data() + at)) + (size_t)d.base;
            size_t dst = packed.size();
            packed.resize(dst + stride, 0);
            for (size_t e = 0; e < d.layout.size(); ++e)
            {
                const MDraw::L& l = d.layout[e];
                auto sit = slots.find(l.slot);
                if (sit == slots.end()) continue;
                const std::vector<char>& b = bufs[sit->second.id];
                size_t elem = l.perInst ? (size_t)(d.startInst + j) : v;
                size_t src = sit->second.off + elem * sit->second.stride + l.off;
                int nb = FmtBytes(l.fmt);
                if (src + nb <= b.size()) memcpy(&packed[dst + offs[e]], &b[src], nb);
            }
            ++n;
        }
    }
    return n;
}

static D3D11_CULL_MODE CullOf(const std::string& c)
{
    return c == "None" || c == "NoCull" ? D3D11_CULL_NONE : (c == "Front" ? D3D11_CULL_FRONT : D3D11_CULL_BACK);
}

static void DrawModel(const Draw& d, const MDraw& m, ID3D11PixelShader* ps, Frame& f, int w, int h)
{
    g_ctx->ClearState();
    BindStage(d, "VS");
    BindStage(d, "PS");
    ID3DBlob* vsCode = LoadBlob("sh_" + m.vs + ".dxbc");
    ID3D11VertexShader* vs = nullptr;
    g_dev->CreateVertexShader(vsCode->GetBufferPointer(), vsCode->GetBufferSize(), nullptr, &vs);
    std::vector<char> packed;
    std::vector<D3D11_INPUT_ELEMENT_DESC> ie;
    UINT stride = 0;
    UINT n = Expand(m, packed, ie, stride);
    ID3D11InputLayout* il = nullptr;
    g_dev->CreateInputLayout(ie.data(), (UINT)ie.size(), vsCode->GetBufferPointer(), vsCode->GetBufferSize(), &il);
    ID3D11Buffer* vb = MakeBuffer(packed.data(), packed.size(), D3D11_BIND_VERTEX_BUFFER);
    UINT off = 0;
    g_ctx->IASetVertexBuffers(0, 1, &vb, &stride, &off);
    g_ctx->IASetInputLayout(il);
    g_ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    g_ctx->VSSetShader(vs, nullptr, 0);
    g_ctx->PSSetShader(ps, nullptr, 0);
    D3D11_RASTERIZER_DESC rd = {};
    rd.FillMode = D3D11_FILL_SOLID;
    rd.CullMode = CullOf(m.cull);
    rd.FrontCounterClockwise = m.frontCCW ? TRUE : FALSE;
    rd.DepthClipEnable = TRUE;
    ID3D11RasterizerState* rs = nullptr;
    g_dev->CreateRasterizerState(&rd, &rs);
    g_ctx->RSSetState(rs);
    D3D11_BLEND_DESC bd = {};
    bd.IndependentBlendEnable = TRUE;
    for (int t = 0; t < 3; ++t)
    {
        D3D11_RENDER_TARGET_BLEND_DESC& r = bd.RenderTarget[t];
        r.RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
        r.SrcBlend = r.SrcBlendAlpha = D3D11_BLEND_ONE;
        r.DestBlend = r.DestBlendAlpha = D3D11_BLEND_ZERO;
        r.BlendOp = r.BlendOpAlpha = D3D11_BLEND_OP_ADD;
        if (t < (int)m.blend.size())
        {
            const std::vector<int>& b = m.blend[t];
            r.BlendEnable = b[0] != 0;
            r.SrcBlend = (D3D11_BLEND)b[1];
            r.DestBlend = (D3D11_BLEND)b[2];
            r.BlendOp = (D3D11_BLEND_OP)b[3];
            r.SrcBlendAlpha = (D3D11_BLEND)b[4];
            r.DestBlendAlpha = (D3D11_BLEND)b[5];
            r.BlendOpAlpha = (D3D11_BLEND_OP)b[6];
            r.RenderTargetWriteMask = (UINT8)b[7];
        }
    }
    ID3D11BlendState* bs = nullptr;
    g_dev->CreateBlendState(&bd, &bs);
    g_ctx->OMSetBlendState(bs, nullptr, 0xffffffff);
    D3D11_VIEWPORT vp = { 0, 0, (float)w, (float)h, 0, 1 };
    g_ctx->RSSetViewports(1, &vp);
    g_ctx->OMSetRenderTargets(3, f.rtv, nullptr);
    g_ctx->Draw(n, 0);
    g_ctx->ClearState();
    bs->Release();
    rs->Release();
    vb->Release();
    il->Release();
    vs->Release();
    vsCode->Release();
}

static void Clear(Frame& f, bool grey)
{
    const float c[4] = { grey ? 0.5f : 0.0f, grey ? 0.5f : 0.0f, grey ? 0.5f : 0.0f, grey ? 0.5f : 0.0f };
    for (int i = 0; i < 3; ++i) g_ctx->ClearRenderTargetView(f.rtv[i], c);
}

// The USE_* macros Fox's source tests but never defines: Fox passed some of them on its compile line.
static std::vector<std::string> FreeMacros(const std::string& s)
{
    std::set<std::string> tested, defined;
    auto ident = [&](size_t at) {
        while (at < s.size() && (s[at] == ' ' || s[at] == '\t' || s[at] == '(')) ++at;
        size_t e = at;
        while (e < s.size() && (isalnum((unsigned char)s[e]) || s[e] == '_')) ++e;
        return s.substr(at, e - at);
    };
    for (const char* key : { "#ifdef", "#ifndef", "defined", "#define" })
    {
        for (size_t at = s.find(key); at != std::string::npos; at = s.find(key, at + 1))
        {
            std::string id = ident(at + strlen(key));
            if (id.empty()) continue;
            (strcmp(key, "#define") == 0 ? defined : tested).insert(id);
        }
    }
    std::vector<std::string> out;
    for (auto& t : tested)
    {
        if (!defined.count(t) && t.compare(0, 4, "USE_") == 0) out.push_back(t);
    }
    return out;
}

int main(int argc, char** argv)
{
    if (argc < 2)
    {
        printf("usage: blinn_ps_emu.exe <capture folder under captures\\emu>\n");
        return 1;
    }
    g_dir = std::string("captures\\emu\\") + argv[1];
    D3D_FEATURE_LEVEL fl = D3D_FEATURE_LEVEL_11_0;
    if (FAILED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, &fl, 1, D3D11_SDK_VERSION, &g_dev, nullptr, &g_ctx)))
    {
        printf("no D3D11 device\n");
        return 1;
    }
    Parse();
    std::vector<MDraw> mds = ParseModel();
    for (auto& kv : g_tex) CreateTex(kv.first, kv.second);
    if (mds.size() != g_draws.size() || mds.empty())
    {
        printf("parse mismatch: %zu / %zu draws\n", mds.size(), g_draws.size());
        return 1;
    }
    const int w = 1920, h = 1080;
    Frame fF = MakeFrame(w, h), fR = MakeFrame(w, h);
    // Fox's targets per draw (cached), the draws grouped by pixel shader
    std::map<std::string, std::vector<size_t>> byPs;
    std::vector<std::array<std::vector<unsigned char>, 3>> ref(mds.size());
    std::vector<size_t> cov(mds.size(), 0);
    for (size_t i = 0; i < mds.size(); ++i)
    {
        const MDraw& m = mds[i];
        byPs[m.ps].push_back(i);
        ID3DBlob* fox = LoadBlob("sh_" + m.ps + ".dxbc");
        ID3D11PixelShader* ps = nullptr;
        g_dev->CreatePixelShader(fox->GetBufferPointer(), fox->GetBufferSize(), nullptr, &ps);
        const bool decal = !m.blend.empty() && m.blend[0][0] != 0;
        Clear(fF, decal);
        DrawModel(g_draws[i], m, ps, fF, w, h);
        for (int t = 0; t < 3; ++t) ref[i][t] = ReadRt(fF.rt[t], w, h);
        for (size_t p = 0; p < (size_t)w * h; ++p)
        {
            for (int t = 0; t < 3; ++t)
            {
                if (memcmp(&ref[i][t][p * 4], decal ? "\x80\x80\x80\x80" : "\0\0\0\0", 4) != 0) { ++cov[i]; break; }
            }
        }
        ps->Release();
        fox->Release();
    }
    int allOk = 1;
    for (auto& kv : byPs)
    {
        const std::string& h16 = kv.first;
        ID3DBlob* fox = LoadBlob("sh_" + h16 + ".dxbc");
        std::string src;
        if (!fox_source_from_dxbc(fox->GetBufferPointer(), fox->GetBufferSize(), src))
        {
            printf("PS %s: no SDBG source\n", h16.c_str());
            allOk = 0;
            continue;
        }
        std::vector<std::string> free = FreeMacros(src);
        size_t px = 0;
        for (size_t i : kv.second) px += cov[i];
        printf("PS %s: %zu draws, %zu px; source %zu bytes; free macros:", h16.c_str(), kv.second.size(), px, src.size());
        for (auto& f : free) printf(" %s", f.c_str());
        printf("\n");
        std::string found;
        int foundExact = 0;
        for (unsigned mask = 0; mask < (1u << free.size()); ++mask)
        {
            std::vector<D3D_SHADER_MACRO> mac;
            std::string name;
            for (size_t k = 0; k < free.size(); ++k)
            {
                if (mask >> k & 1u)
                {
                    mac.push_back({ free[k].c_str(), "1" });
                    name += (name.empty() ? "" : "+") + free[k];
                }
            }
            mac.push_back({ nullptr, nullptr });
            ID3DBlob* b = nullptr;
            ID3DBlob* e = nullptr;
            if (FAILED(D3DCompile(src.data(), src.size(), "fox", mac.data(), nullptr, "ps_main", "ps_5_0", D3DCOMPILE_SKIP_OPTIMIZATION, 0, &b, &e)))
            {
                if (e) e->Release();
                continue;
            }
            ID3D11PixelShader* ps = nullptr;
            g_dev->CreatePixelShader(b->GetBufferPointer(), b->GetBufferSize(), nullptr, &ps);
            b->Release();
            size_t diff = 0;
            int maxd = 0;
            for (size_t i : kv.second)
            {
                const MDraw& m = mds[i];
                const bool decal = !m.blend.empty() && m.blend[0][0] != 0;
                Clear(fR, decal);
                DrawModel(g_draws[i], m, ps, fR, w, h);
                for (int t = 0; t < 3; ++t)
                {
                    std::vector<unsigned char> r = ReadRt(fR.rt[t], w, h);
                    for (size_t q = 0; q < r.size(); ++q)
                    {
                        int dd = abs((int)r[q] - (int)ref[i][t][q]);
                        diff += dd > 0;
                        maxd = dd > maxd ? dd : maxd;
                    }
                }
            }
            ps->Release();
            printf("   %-40s %zu values differ (max %d)\n", name.empty() ? "(none)" : name.c_str(), diff, maxd);
            if (diff == 0 && found.empty())
            {
                found = name.empty() ? "(none)" : name;
                foundExact = 1;
            }
        }
        printf("   -> %s\n", found.empty() ? "NO define set matches Fox" : ("bit-exact with " + found).c_str());
        allOk &= foundExact;
        fox->Release();
    }
    printf("RESULT %s\n", allOk ? "PASS (every pixel shader rebuilt bit-exact from its own source)" : "FAIL");
    return allOk ? 0 : 1;
}
