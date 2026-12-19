// Blinn-family pixel shader emulator (ADR-0062 W3). For each exported model draw (tools/rdc_export_draws.py, e.g.
// captures/emu/4wd_night_blinn: fox3ddf_blin / _clone / _nc, _subnorm / _nu / _nmu, _decal) it draws the draw with
// Fox's VS and
//   F  Fox's own pixel shader bytecode
//   R  Fox's source taken from that bytecode (src/plugin/mgsvcs_fox_source.h, as the plugin does at runtime) and
//      compiled again, unchanged (skip optimisation), with every subset of the USE_* macros the source tests but
//      never defines (Fox passed some on its compile line: USE_DECAL, USE_FACE, USE_CLONE, USE_NRMMASKUV)
// into three B8G8R8A8 targets (Fox's G-buffer) and compares R with F per target. The plugin patches that source for
// the wall relief (W4); this shows the recompiled shader is Fox's before anything is added. Decal draws keep their
// blend states and are drawn over a grey clear. REBUILD PASS when every pixel shader has a define set that matches Fox
// bit for bit on all its draws (the plugin's define table, mgsvcs_wall_relief.h).
// W4 (PatchTests): the same source with the wall relief march pasted in (fox_patch_parallax,
// src/shaders/custom/wall_relief_march.hlsli): relief off = Fox bit for bit, Fox's tangent frame checked, relief on
// with heights from each draw's own normal map (images: <image folder>\w4_*.ppm), and a brick wall texture swapped in.
// RESULT PASS when the rebuild and the relief-off checks are exact; the relief-on images are for the eye.
// Usage: blinn_ps_emu.exe <capture folder under captures\emu> [image folder] [tex_mips folder]   (repo root)

#define _CRT_SECURE_NO_WARNINGS
#define main terrain_vs_emu_main   // the loaders (ReadFile, Parse, CreateTex, MakeBuffer) of the terrain VS emulator
#include "terrain_vs_emu.cpp"
#undef main
#include "../../src/plugin/mgsvcs_fox_source.h"
#include "../../src/plugin/mgsvcs_ground_relief.h"
#include <array>
#include <set>
#include <cctype>
#include <functional>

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

// `extra`: more bindings (the wall relief's) just before the draw.
static void DrawModel(const Draw& d, const MDraw& m, ID3D11PixelShader* ps, Frame& f, int w, int h,
    const std::function<void()>& extra = std::function<void()>())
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
    if (extra) extra();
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

// ------------------------------------------------------------------------------------------------------- W4: the patch
// cWallReliefFrame (b12) and cWallReliefTex (b11) of src/shaders/custom/wall_relief_march.hlsli
struct WrFrameCb { float f0[4], f1[4], f2[4], f3[4]; };

// layered: the deepest carve in metres (MGSVCS_WR_CAP, default 0.05)
// an emulator setting from the environment
static float WrEnv(const char* name, float def)
{
    const char* e = getenv(name);
    return e != nullptr ? (float)atof(e) : def;
}

// layered: wrf3 = deepest carve (m); crevice shading (amendment 7): strength MGSVCS_WR_CAV (0 off), fully dark at
// MGSVCS_WR_CAVD metres below the neighbourhood, the neighbourhood MGSVCS_WR_CAVB height mips coarser
#define WR_F3 { WrCapMetres(), WrEnv("MGSVCS_WR_CAV", 0.0f), WrEnv("MGSVCS_WR_CAVD", 0.02f), WrEnv("MGSVCS_WR_CAVB", 2.5f) }

static float WrCapMetres()
{
    const char* e = getenv("MGSVCS_WR_CAP");
    return e != nullptr ? (float)atof(e) : 0.05f;
}
struct WrTexCb { float t0[4], t1[4]; };

static std::string ReadText(const char* path)
{
    std::ifstream f(path, std::ios::binary);
    return std::string((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
}

// Amendment 5: Fox's layered rock and cliff shaders march over their detail normal maps (WR_MODE; the plugin's table)
static int WrModeOf(const std::string& ps)
{
    if (ps == "9eb0160f77826c1a") return 1;   // fox3ddf_blin_lym_subnm_nu (rocks): t5 g_tex_subNormal
    if (ps == "709aad56cac3109a") return 2;   // fox3ddf_blin_ly_sbl_2snm_nu (cliffs): t5 + t6 g_tex_subNormal_Small
    if (ps == "c0083949156c6f00" || ps == "375663097f33f17b") return 3;   // ADR-0074 roads: NewTerrain_Decal(Orthogonal), t1
    return 0;
}

static ID3D11PixelShader* CompilePs(const std::string& src, const std::vector<std::string>& defs, bool debug, UINT flags,
    int wrMode = 0)
{
    static const char* const kModes[4] = { "0", "1", "2", "3" };
    std::vector<D3D_SHADER_MACRO> mac;
    for (auto& d : defs) mac.push_back({ d.c_str(), "1" });
    if (debug) mac.push_back({ "WR_DEBUG", "1" });
    if (wrMode > 0) mac.push_back({ "WR_MODE", kModes[wrMode] });
    mac.push_back({ nullptr, nullptr });
    ID3DBlob* b = nullptr;
    ID3DBlob* e = nullptr;
    if (FAILED(D3DCompile(src.data(), src.size(), "fox_patched", mac.data(), nullptr, "ps_main", "ps_5_0", flags, 0, &b, &e)))
    {
        printf("   compile failed: %s\n", e ? (const char*)e->GetBufferPointer() : "?");
        if (e) e->Release();
        return nullptr;
    }
    if (e) e->Release();
    ID3D11PixelShader* ps = nullptr;
    g_dev->CreatePixelShader(b->GetBufferPointer(), b->GetBufferSize(), nullptr, &ps);
    b->Release();
    return ps;
}

// Fox's projectionParam.xy and viewport size from the draw's VS scene constants (cScene b2, rows 21 and 22).
static bool SceneProj(const Draw& d, float out[4])
{
    for (auto& c : d.cbs)
    {
        if (c.stage != "VS" || c.slot != 2) continue;
        std::vector<char> b = ReadFile(c.file);
        if (b.size() < 92 * 4) return false;
        const float* r = (const float*)b.data();
        out[0] = r[84];
        out[1] = r[85];
        out[2] = r[88];
        out[3] = r[89];
        return true;
    }
    return false;
}

static int PsTex(const Draw& d, int slot)
{
    for (auto& v : d.srvs)
    {
        if (v.stage == "PS" && v.slot == slot) return v.id;
    }
    return -1;
}

static ID3D11Buffer* MakeCb(UINT bytes)
{
    D3D11_BUFFER_DESC bd = {};
    bd.ByteWidth = (bytes + 15) & ~15u;
    bd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    ID3D11Buffer* b = nullptr;
    g_dev->CreateBuffer(&bd, nullptr, &b);
    return b;
}

// A texture from tools/tex_mips.py's <name>.desc + <name>.mip<k> (game data, temp folder); w, h, bc out.
static ID3D11ShaderResourceView* LoadMips(const std::string& dir, const std::string& name, UINT& w, UINT& h, UINT& bc)
{
    std::string desc = ReadText((dir + "\\" + name + ".desc").c_str());
    UINT mips = 0;
    if (desc.empty() || sscanf_s(desc.c_str(), "%u %u %u %u", &w, &h, &mips, &bc) != 4) return nullptr;
    std::vector<std::string> raw(mips);
    std::vector<D3D11_SUBRESOURCE_DATA> init(mips);
    for (UINT k = 0; k < mips; ++k)
    {
        raw[k] = ReadText((dir + "\\" + name + ".mip" + std::to_string(k)).c_str());
        UINT mw = (w >> k) ? (w >> k) : 1;
        init[k].pSysMem = raw[k].data();
        init[k].SysMemPitch = ((mw + 3) / 4) * (bc == 1 ? 8 : 16);
        if (raw[k].empty()) return nullptr;
    }
    D3D11_TEXTURE2D_DESC td = {};
    td.Width = w;
    td.Height = h;
    td.MipLevels = mips;
    td.ArraySize = 1;
    td.Format = bc == 1 ? DXGI_FORMAT_BC1_UNORM : DXGI_FORMAT_BC3_UNORM;
    td.SampleDesc.Count = 1;
    td.Usage = D3D11_USAGE_IMMUTABLE;
    td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    ID3D11Texture2D* t = nullptr;
    ID3D11ShaderResourceView* s = nullptr;
    if (FAILED(g_dev->CreateTexture2D(&td, init.data(), &t))) return nullptr;
    g_dev->CreateShaderResourceView(t, nullptr, &s);
    t->Release();
    return s;
}

// A lit view of Fox's G-buffer: albedo (target 0) x a light from above and in front on its view-space normal (target 1:
// xy x 0.5 + 0.5, z = sqrt(z x 0.5 + 0.5)).
static std::vector<unsigned char> Lit(const std::vector<unsigned char>& alb, const std::vector<unsigned char>& nrm, size_t px)
{
    const float L[3] = { 0.30f, 0.80f, -0.52f };
    std::vector<unsigned char> lit(alb.size());
    for (size_t p = 0; p < px; ++p)
    {
        const float nx = nrm[p * 4 + 2] / 255.0f * 2.0f - 1.0f, ny = nrm[p * 4 + 1] / 255.0f * 2.0f - 1.0f;
        const float ez = nrm[p * 4 + 0] / 255.0f, nz = ez * ez * 2.0f - 1.0f;
        const float d = nx * L[0] + ny * L[1] + nz * L[2];
        const float sh = 0.15f + 0.85f * (d > 0.0f ? d : 0.0f);
        for (int c = 0; c < 3; ++c) lit[p * 4 + c] = (unsigned char)(alb[p * 4 + c] * sh > 255.0f ? 255 : alb[p * 4 + c] * sh);
        lit[p * 4 + 3] = 255;
    }
    return lit;
}

// The albedo target (Fox's G-buffer target 0) in a box, as a binary PPM.
static void WritePpm(const std::string& path, const std::vector<unsigned char>& bgra, int w, const int box[4])
{
    FILE* f = fopen(path.c_str(), "wb");
    if (!f) return;
    fprintf(f, "P6\n%d %d\n255\n", box[2] - box[0], box[3] - box[1]);
    for (int y = box[1]; y < box[3]; ++y)
    {
        for (int x = box[0]; x < box[2]; ++x)
        {
            const unsigned char* p = &bgra[((size_t)y * w + x) * 4];
            const unsigned char rgb[3] = { p[2], p[1], p[0] };
            fwrite(rgb, 1, 3, f);
        }
    }
    fclose(f);
}

// W4 on every pixel shader with a known define set:
//   OFF    the patched source with the relief off: bit-exact with Fox (skip optimisation and O3, as the plugin)
//   FRAME  Fox's tangent frame (inTangentToView) against dP/du, dP/dv and the face normal from the screen derivatives
//          of the view position and the uv: the space it is in and the binormal's sign (WR_B_SIGN)
//   ON     heights from the draw's own normal map (the plugin's relief build, texture mode): pixels moved, images
// and, with a folder of tools/tex_mips.py output, the brick swap: cm_afgh_wall071's albedo + normal on the largest
// draw, off and on. Returns 1 when every OFF check is exact.
static int PatchTests(const std::vector<MDraw>& mds, const std::vector<std::array<std::vector<unsigned char>, 3>>& ref,
    const std::map<std::string, std::vector<size_t>>& byPs, const std::map<std::string, std::vector<std::string>>& defsOf,
    Frame& fR, int w, int h, const std::string& out, const std::string& brickDir)
{
    std::string march = ReadText("src\\shaders\\custom\\wall_relief_march.hlsli");
    if (march.empty())
    {
        printf("W4: src\\shaders\\custom\\wall_relief_march.hlsli missing\n");
        return 0;
    }
    // heights: the plugin's chain, one pool slot per draw and one for the brick swap
    static ReliefGpu r = {};
    for (int i = 0; i < RELIEF_CS_COUNT; ++i)
    {
        ID3DBlob* b = nullptr;
        ID3DBlob* e = nullptr;
        if (FAILED(D3DCompileFromFile(L"src\\shaders\\custom\\ground_relief_cs.hlsl", nullptr, D3D_COMPILE_STANDARD_FILE_INCLUDE,
                kReliefEntries[i], "cs_5_0", D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &b, &e)))
        {
            printf("W4: relief %s failed: %s\n", kReliefEntries[i], e ? (const char*)e->GetBufferPointer() : "?");
            return 0;
        }
        g_dev->CreateComputeShader(b->GetBufferPointer(), b->GetBufferSize(), nullptr, &r.cs[i]);
        b->Release();
    }
    const UINT n = 256;
    // three slots per draw: walls their normal map (t1) in 3i; rocks / cliffs their detail maps (t5 in 3i, cliffs' t6 in
    // 3i + 1) and their main normal map (t1, in 3i + 2; weight MGSVCS_WR_MAIN, default 0 = off); the brick swap last
    const UINT brickSlot = 3 * (UINT)mds.size();
    const float mainWeight = getenv("MGSVCS_WR_MAIN") ? (float)atof(getenv("MGSVCS_WR_MAIN")) : 0.0f;
    if (!relief_create_pool(g_dev, r, n, brickSlot + 1))
    {
        printf("W4: pool failed\n");
        return 0;
    }
    relief_clear(g_ctx, r);
    const ReliefParams rp = { 2.0f, 0.25f, 2.0f, 0.5f };
    std::vector<float> aspect(brickSlot + 1, 1.0f);
    for (size_t i = 0; i < mds.size(); ++i)
    {
        const int mode = WrModeOf(mds[i].ps);
        const bool own = mode == 0 || mode == 3;   // walls, roads: the draw's own normal map (t1)
        for (int j = 0; j < (own ? 1 : 3); ++j)
        {
            if (mode == 1 && j == 1) continue;
            auto it = g_tex.find(PsTex(g_draws[i], own || j == 2 ? 1 : 5 + j));
            if (it == g_tex.end() || it->second.tex == nullptr) continue;
            ID3D11ShaderResourceView* s = nullptr;
            g_dev->CreateShaderResourceView(it->second.tex, nullptr, &s);
            const int fmt = it->second.fmt;
            const UINT slot = 3 * (UINT)i + j;
            relief_build_texture(g_ctx, r, s, it->second.w, it->second.h, fmt >= 70 && fmt <= 72, slot, rp);
            aspect[slot] = (float)it->second.h / (float)it->second.w;
            s->Release();
        }
    }
    ID3D11ShaderResourceView* brickAlb = nullptr;
    ID3D11ShaderResourceView* brickNrm = nullptr;
    if (!brickDir.empty())
    {
        UINT bw, bh, bbc, nw, nh, nbc;
        brickAlb = LoadMips(brickDir, "cm_afgh_wall071_bsm", bw, bh, bbc);
        brickNrm = LoadMips(brickDir, "cm_afgh_wall071_nrm", nw, nh, nbc);
        if (brickAlb && brickNrm)
        {
            relief_build_texture(g_ctx, r, brickNrm, nw, nh, nbc == 1, brickSlot, rp);
            aspect[brickSlot] = (float)nh / (float)nw;
        }
        else
        {
            printf("W4: brick textures not found in %s\n", brickDir.c_str());
        }
    }
    relief_finish(g_ctx, r);
    std::vector<float> sigma(brickSlot + 1, 0.0f);
    {
        D3D11_BUFFER_DESC bd = {};
        bd.ByteWidth = (RELIEF_MAXN + r.slots) * 4;
        bd.Usage = D3D11_USAGE_STAGING;
        bd.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        ID3D11Buffer* sp = nullptr;
        g_dev->CreateBuffer(&bd, nullptr, &sp);
        g_ctx->CopyResource(sp, r.part);
        D3D11_MAPPED_SUBRESOURCE mm = {};
        g_ctx->Map(sp, 0, D3D11_MAP_READ, 0, &mm);
        for (UINT k = 0; k <= brickSlot; ++k) sigma[k] = ((const float*)mm.pData)[RELIEF_MAXN + k];
        g_ctx->Unmap(sp, 0);
        sp->Release();
    }
    // frame check counters (u3)
    ID3D11Buffer* cnt = nullptr;
    ID3D11Buffer* cntSt = nullptr;
    ID3D11UnorderedAccessView* cntU = nullptr;
    {
        D3D11_BUFFER_DESC bd = {};
        bd.ByteWidth = 64;
        bd.BindFlags = D3D11_BIND_UNORDERED_ACCESS;
        bd.MiscFlags = D3D11_RESOURCE_MISC_BUFFER_ALLOW_RAW_VIEWS;
        g_dev->CreateBuffer(&bd, nullptr, &cnt);
        D3D11_UNORDERED_ACCESS_VIEW_DESC ud = {};
        ud.Format = DXGI_FORMAT_R32_TYPELESS;
        ud.ViewDimension = D3D11_UAV_DIMENSION_BUFFER;
        ud.Buffer.NumElements = 16;
        ud.Buffer.Flags = D3D11_BUFFER_UAV_FLAG_RAW;
        g_dev->CreateUnorderedAccessView(cnt, &ud, &cntU);
        bd.BindFlags = 0;
        bd.MiscFlags = 0;
        bd.Usage = D3D11_USAGE_STAGING;
        bd.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        g_dev->CreateBuffer(&bd, nullptr, &cntSt);
    }
    ID3D11Buffer* cbF = MakeCb(sizeof(WrFrameCb));
    ID3D11Buffer* cbT = MakeCb(sizeof(WrTexCb));
    // bindings for one draw: live 0/1, the slot's heights, Fox's projection; brick = the swapped albedo + normal
    auto bind = [&](size_t i, bool on, bool debug, bool brick) {
        float pr[4] = { 1.0f, 1.0f, 0.0f, 0.0f };
        SceneProj(g_draws[i], pr);
        const UINT slot = brick ? brickSlot : 3 * (UINT)i;
        const int mode = brick ? 0 : WrModeOf(mds[i].ps);
        WrFrameCb fc = { { on ? 1.0f : 0.0f, 1.0f, 32.0f, 3.0f }, { pr[0], pr[1], 1.0f / w, 1.0f / h }, { 1000.0f, 2000.0f, 5.0f, 4.0f },
            WR_F3 };
        // roads (mode 3): the walls' layout, aspect 1 (the march measures v's stretch), gain MGSVCS_WR_STRENGTH
        WrTexCb tc = { { on ? 1.0f : 0.0f, (float)slot, mode == 0 ? 1.0f : WrEnv("MGSVCS_WR_STRENGTH", 1.0f), (float)n },
            { mode == 0 ? aspect[slot] : (mode == 3 ? 1.0f : (float)(slot + 1)), mode == 2 ? 1.0f : 0.0f, (float)(slot + 2),
              mode == 0 || mode == 3 ? 0.0f : mainWeight } };
        g_ctx->UpdateSubresource(cbF, 0, nullptr, &fc, 0, 0);
        g_ctx->UpdateSubresource(cbT, 0, nullptr, &tc, 0, 0);
        return [=]() {
            g_ctx->PSSetConstantBuffers(12, 1, &cbF);
            g_ctx->PSSetConstantBuffers(11, 1, &cbT);
            g_ctx->PSSetShaderResources(13, 1, &r.texS);
            g_ctx->PSSetSamplers(13, 1, &r.smp);
            if (brick)
            {
                g_ctx->PSSetShaderResources(0, 1, &brickAlb);
                g_ctx->PSSetShaderResources(1, 1, &brickNrm);
            }
            if (debug)
            {
                g_ctx->OMSetRenderTargetsAndUnorderedAccessViews(D3D11_KEEP_RENDER_TARGETS_AND_DEPTH_STENCIL, nullptr, nullptr, 3, 1, &cntU, nullptr);
            }
        };
    };
    auto isDecal = [&](size_t i) { return !mds[i].blend.empty() && mds[i].blend[0][0] != 0; };
    auto box = [&](size_t i, int b[4]) {
        b[0] = w; b[1] = h; b[2] = 0; b[3] = 0;
        const char* clear = isDecal(i) ? "\x80\x80\x80\x80" : "\0\0\0\0";
        for (int y = 0; y < h; ++y)
        {
            for (int x = 0; x < w; ++x)
            {
                if (memcmp(&ref[i][0][((size_t)y * w + x) * 4], clear, 4) == 0) continue;
                b[0] = x < b[0] ? x : b[0]; b[1] = y < b[1] ? y : b[1];
                b[2] = x + 1 > b[2] ? x + 1 : b[2]; b[3] = y + 1 > b[3] ? y + 1 : b[3];
            }
        }
        return b[2] > b[0] && b[3] > b[1];
    };
    int offOk = 1;
    for (auto& kv : byPs)
    {
        auto d = defsOf.find(kv.first);
        if (d == defsOf.end()) continue;
        ID3DBlob* fox = LoadBlob("sh_" + kv.first + ".dxbc");
        std::string src;
        fox_source_from_dxbc(fox->GetBufferPointer(), fox->GetBufferSize(), src);
        fox->Release();
        std::string patched = src;
        if (!(WrModeOf(kv.first) == 3 ? fox_patch_road(patched, march) : fox_patch_parallax(patched, march)))
        {
            printf("W4 PS %s: patch anchors not found\n", kv.first.c_str());
            offOk = 0;
            continue;
        }
        const int wrMode = WrModeOf(kv.first);
        printf("W4 PS %s (%zu draws, mode %d), source %zu -> %zu bytes\n", kv.first.c_str(), kv.second.size(), wrMode, src.size(),
            patched.size());
        if (getenv("MGSVCS_WR_DUMP") != nullptr)   // the patched source, for a look (game data: the temp image folder)
        {
            FILE* f = fopen((out + "\\w4_" + kv.first + ".hlsl").c_str(), "wb");
            if (f) { fwrite(patched.data(), 1, patched.size(), f); fclose(f); }
        }
        // OFF
        const UINT modes[2] = { D3DCOMPILE_SKIP_OPTIMIZATION, D3DCOMPILE_OPTIMIZATION_LEVEL3 };
        for (UINT mode : modes)
        {
            ID3D11PixelShader* ps = CompilePs(patched, d->second, false, mode, wrMode);
            if (!ps) { offOk = 0; continue; }
            size_t diff = 0, values = 0;
            int maxd = 0;
            std::string where;
            for (size_t i : kv.second)
            {
                const char* clear = isDecal(i) ? "\x80\x80\x80\x80" : "\0\0\0\0";
                for (size_t p = 0; p < (size_t)w * h; ++p) values += memcmp(&ref[i][0][p * 4], clear, 4) != 0 ? 12 : 0;
                Clear(fR, isDecal(i));
                DrawModel(g_draws[i], mds[i], ps, fR, w, h, bind(i, false, false, false));
                for (int t = 0; t < 3; ++t)
                {
                    std::vector<unsigned char> o = ReadRt(fR.rt[t], w, h);
                    for (size_t q = 0; q < o.size(); ++q)
                    {
                        if (o[q] == ref[i][t][q]) continue;
                        const int dd = abs((int)o[q] - (int)ref[i][t][q]);
                        maxd = dd > maxd ? dd : maxd;
                        if (++diff <= 4)
                        {
                            char b[96];
                            _snprintf_s(b, sizeof(b), _TRUNCATE, " eid %d target %d (%zu,%zu) ch %zu %d->%d;", mds[i].eid, t,
                                (q / 4) % w, (q / 4) / w, q % 4, (int)ref[i][t][q], (int)o[q]);
                            where += b;
                        }
                    }
                }
            }
            ps->Release();
            printf("   OFF %-6s %zu of %zu values differ from Fox (max %d)%s\n", mode == D3DCOMPILE_SKIP_OPTIMIZATION ? "skipop" : "O3",
                diff, values, maxd, where.c_str());
            // 1/255 on a few isolated values: the driver compiles a different program around the same arithmetic (same
            // values in both compile modes; the eye-blend node ignores the parallax inputs). The plugin binds the patched
            // shader only on listed walls with the relief on.
            offOk &= maxd <= 1 && diff <= (values / 1000 > 4 ? values / 1000 : 4);
        }
        // FRAME
        ID3D11PixelShader* dbg = CompilePs(patched, d->second, true, D3DCOMPILE_OPTIMIZATION_LEVEL3, wrMode);
        for (size_t i : kv.second)
        {
            if (!dbg) break;
            const UINT zero[4] = { 0, 0, 0, 0 };
            g_ctx->ClearUnorderedAccessViewUint(cntU, zero);
            Clear(fR, isDecal(i));
            DrawModel(g_draws[i], mds[i], dbg, fR, w, h, bind(i, true, true, false));
            g_ctx->CopyResource(cntSt, cnt);
            D3D11_MAPPED_SUBRESOURCE mm = {};
            g_ctx->Map(cntSt, 0, D3D11_MAP_READ, 0, &mm);
            const UINT* c = (const UINT*)mm.pData;
            const double px = c[0] ? (double)c[0] : 1.0, mk = c[11] ? (double)c[11] : 1.0;
            float pr[4] = {};
            SceneProj(g_draws[i], pr);
            printf("   FRAME eid %d: %u px | T.dPdu > 0 %.1f %% (|cos| %.3f) | B.dPdv > 0 %.1f %% (|cos| %.3f) | N.face > 0 %.1f %% (|cos| %.3f) "
                   "| N to eye %.1f %% | |dPdv|/|dPdu| %.3f (texture h/w %.3f) | proj %.3f %.3f viewport %.0f x %.0f\n",
                mds[i].eid, c[0], 100.0 * c[1] / px, c[3] / 1000.0 / px, 100.0 * c[2] / px, c[4] / 1000.0 / px,
                100.0 * c[5] / px, c[6] / 1000.0 / px, 100.0 * c[7] / px, c[8] / 1000.0 / px, aspect[3 * i], pr[0], pr[1], pr[2], pr[3]);
            printf("   MARCH eid %d: faded %u, grazing %u, marched %u | mean depth hit %.2f, shift %.2f grid texels, lod %.2f, "
                   "surface at the last step %.2f\n", mds[i].eid, c[9], c[10], c[11], c[12] / 1000.0 / mk, c[13] / 1000.0 / mk,
                c[14] / 1000.0 / mk, c[15] / 1000.0 / mk);
            g_ctx->Unmap(cntSt, 0);
        }
        if (dbg) dbg->Release();
        // ON (the compile timed: the plugin compiles this at runtime)
        LARGE_INTEGER t0, t1, fq;
        QueryPerformanceFrequency(&fq);
        QueryPerformanceCounter(&t0);
        ID3D11PixelShader* on = CompilePs(patched, d->second, false, D3DCOMPILE_OPTIMIZATION_LEVEL3, wrMode);
        QueryPerformanceCounter(&t1);
        printf("   compile (O3) %.0f ms\n", 1000.0 * (t1.QuadPart - t0.QuadPart) / fq.QuadPart);
        for (size_t i : kv.second)
        {
            if (!on) break;
            int b[4];
            if (!box(i, b)) continue;
            Clear(fR, isDecal(i));
            DrawModel(g_draws[i], mds[i], on, fR, w, h, bind(i, true, false, false));
            std::vector<unsigned char> o = ReadRt(fR.rt[0], w, h), on1 = ReadRt(fR.rt[1], w, h);
            size_t covered = 0, moved = 0;
            double sum = 0.0;
            const char* clear = isDecal(i) ? "\x80\x80\x80\x80" : "\0\0\0\0";
            for (size_t p = 0; p < (size_t)w * h; ++p)
            {
                if (memcmp(&ref[i][0][p * 4], clear, 4) == 0) continue;
                ++covered;
                int dd = 0;
                for (int k = 0; k < 3; ++k) dd += abs((int)o[p * 4 + k] - (int)ref[i][0][p * 4 + k]);
                moved += dd > 0;
                sum += dd / 3.0;
            }
            printf("   ON eid %d: heights sigma %.2f / %.2f grid texels (n %u, h/w %.2f); albedo changed on %.1f %% of %zu px, "
                "mean %.2f / 255\n", mds[i].eid, sigma[3 * i], wrMode == 2 ? sigma[3 * i + 1] : 0.0f, n, aspect[3 * i],
                covered ? 100.0 * moved / covered : 0.0, covered, covered ? sum / covered : 0.0);
            const std::string tag = out + "\\w4_" + std::to_string(mds[i].eid);
            WritePpm(tag + "_a_fox.ppm", ref[i][0], w, b);
            WritePpm(tag + "_b_pom.ppm", o, w, b);
            WritePpm(tag + "_lit_a_fox.ppm", Lit(ref[i][0], ref[i][1], (size_t)w * h), w, b);
            WritePpm(tag + "_lit_b_pom.ppm", Lit(o, on1, (size_t)w * h), w, b);
        }
        if (on) on->Release();
    }
    // brick wall close up: a flat wall (our own vertex shader, Fox's interface) drawn with Fox's patched fox3ddf_blin
    // and the bindings of its first draw, the brick textures in t0 / t1; off and on, at two angles, albedo and a lit
    // view (Fox's G-buffer normal, target 1: xy x 0.5 + 0.5, z = sqrt(z x 0.5 + 0.5)).
    size_t blin = (size_t)-1;
    for (size_t i = 0; i < mds.size() && blin == (size_t)-1; ++i)
    {
        if (mds[i].ps == "216ecb4da0982682" && defsOf.count(mds[i].ps)) blin = i;
    }
    if (brickAlb && brickNrm && blin != (size_t)-1)
    {
        static const char kWallVs[] =
            "cbuffer c : register(b0) { float4 g0; float4 g1; };"   // g0: cos, sin of the turn, distance, metres per repeat; g1: tan half fov x, y, size
            "struct O { float4 pos : SV_Position; float4 col : COLOR0; float2 uv : TEXCOORD0; float3 t : TEXCOORD5; float3 b : TEXCOORD6; float3 n : TEXCOORD7; };"
            "O main(uint id : SV_VertexID) {"
            "  const float2 k[6] = { float2(0,0), float2(1,0), float2(0,1), float2(0,1), float2(1,0), float2(1,1) };"
            "  float2 q = k[id];"
            "  float3 r = float3(g0.x, 0, g0.y), u = float3(0, 1, 0);"
            "  float s = (q.x - 0.5) * g1.z, t = (q.y - 0.5) * g1.w;"
            "  float3 p = float3(0, 0, g0.z) + r * s + u * t;"
            "  O o; o.pos = float4(p.x / g1.x, p.y / g1.y, 0.5 * p.z, p.z); o.col = 1;"
            "  o.uv = float2(s, -t) / g0.w; o.t = r; o.b = u; o.n = float3(g0.y, 0, -g0.x); return o; }";
        ID3DBlob* vb = nullptr;
        ID3DBlob* ve = nullptr;
        ID3D11VertexShader* vs = nullptr;
        if (SUCCEEDED(D3DCompile(kWallVs, sizeof(kWallVs) - 1, "wall_vs", nullptr, nullptr, "main", "vs_5_0", 0, 0, &vb, &ve)))
        {
            g_dev->CreateVertexShader(vb->GetBufferPointer(), vb->GetBufferSize(), nullptr, &vs);
            vb->Release();
        }
        else
        {
            printf("W4 wall VS: %s\n", ve ? (const char*)ve->GetBufferPointer() : "?");
        }
        if (ve) ve->Release();
        ID3DBlob* fox = LoadBlob("sh_" + mds[blin].ps + ".dxbc");
        std::string patched;
        fox_source_from_dxbc(fox->GetBufferPointer(), fox->GetBufferSize(), patched);
        fox->Release();
        fox_patch_parallax(patched, march);
        ID3D11PixelShader* ps = CompilePs(patched, defsOf.at(mds[blin].ps), false, D3DCOMPILE_OPTIMIZATION_LEVEL3);
        ID3D11Buffer* cbv = MakeCb(32);
        D3D11_RASTERIZER_DESC rd = {};
        rd.FillMode = D3D11_FILL_SOLID;
        rd.CullMode = D3D11_CULL_NONE;
        rd.DepthClipEnable = TRUE;
        ID3D11RasterizerState* rs = nullptr;
        g_dev->CreateRasterizerState(&rd, &rs);
        const float tx = tanf(0.5f * 0.7854f) * w / h, ty = tanf(0.5f * 0.7854f);   // 45 degrees high
        const float turns[2] = { 55.0f, 75.0f };
        for (int a = 0; a < 2 && vs && ps; ++a)
        {
            const float ang = turns[a] * 3.14159265f / 180.0f;
            const float g[8] = { cosf(ang), sinf(ang), 2.0f, 3.0f, tx, ty, 4.0f, 3.0f };
            g_ctx->UpdateSubresource(cbv, 0, nullptr, g, 0, 0);
            std::vector<unsigned char> img[2][2];   // [off / on][albedo / lit]
            for (int on = 0; on < 2; ++on)
            {
                WrFrameCb fc = { { (float)on, 1.0f, 32.0f, 3.0f }, { tx, ty, 1.0f / w, 1.0f / h }, { 1000.0f, 2000.0f, 5.0f, 4.0f },
                    WR_F3 };
                WrTexCb tc = { { (float)on, (float)brickSlot, 1.0f, (float)n }, { aspect[brickSlot], 0.0f, 0.0f, 0.0f } };
                g_ctx->UpdateSubresource(cbF, 0, nullptr, &fc, 0, 0);
                g_ctx->UpdateSubresource(cbT, 0, nullptr, &tc, 0, 0);
                Clear(fR, false);
                g_ctx->ClearState();
                BindStage(g_draws[blin], "PS");
                g_ctx->PSSetShaderResources(0, 1, &brickAlb);
                g_ctx->PSSetShaderResources(1, 1, &brickNrm);
                g_ctx->PSSetConstantBuffers(12, 1, &cbF);
                g_ctx->PSSetConstantBuffers(11, 1, &cbT);
                g_ctx->PSSetShaderResources(13, 1, &r.texS);
                g_ctx->PSSetSamplers(13, 1, &r.smp);
                g_ctx->VSSetConstantBuffers(0, 1, &cbv);
                g_ctx->VSSetShader(vs, nullptr, 0);
                g_ctx->PSSetShader(ps, nullptr, 0);
                g_ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
                g_ctx->RSSetState(rs);
                D3D11_VIEWPORT vp = { 0, 0, (float)w, (float)h, 0, 1 };
                g_ctx->RSSetViewports(1, &vp);
                g_ctx->OMSetRenderTargets(3, fR.rtv, nullptr);
                g_ctx->Draw(6, 0);
                g_ctx->ClearState();
                std::vector<unsigned char> alb = ReadRt(fR.rt[0], w, h), nrm = ReadRt(fR.rt[1], w, h);
                std::vector<unsigned char> lit(alb.size());
                const float L[3] = { 0.42f, 0.82f, -0.39f };   // towards the light: above, from the wall's side
                for (size_t p = 0; p < (size_t)w * h; ++p)
                {
                    // BGRA: target 1 holds the encoded normal in RGB
                    const float nx = nrm[p * 4 + 2] / 255.0f * 2.0f - 1.0f, ny = nrm[p * 4 + 1] / 255.0f * 2.0f - 1.0f;
                    const float ez = nrm[p * 4 + 0] / 255.0f, nz = ez * ez * 2.0f - 1.0f;
                    const float d = nx * L[0] + ny * L[1] + nz * L[2];
                    const float sh = 0.15f + 0.85f * (d > 0.0f ? d : 0.0f);
                    for (int c = 0; c < 3; ++c) lit[p * 4 + c] = (unsigned char)(alb[p * 4 + c] * sh > 255.0f ? 255 : alb[p * 4 + c] * sh);
                    lit[p * 4 + 3] = 255;
                }
                img[on][0] = alb;
                img[on][1] = lit;
            }
            const int bx[4] = { 0, h / 4, w / 2, h * 3 / 4 };   // the near half of the wall
            const std::string tag = out + "\\w4_wall" + std::to_string((int)turns[a]);
            WritePpm(tag + "_lit_a_fox.ppm", img[0][1], w, bx);
            WritePpm(tag + "_lit_b_pom.ppm", img[1][1], w, bx);
            WritePpm(tag + "_alb_a_fox.ppm", img[0][0], w, bx);
            WritePpm(tag + "_alb_b_pom.ppm", img[1][0], w, bx);
        }
        printf("W4 brick wall: cm_afgh_wall071 (heights sigma %.2f grid texels, n %u, h/w %.2f) on a 4 x 3 m wall 2 m away, 3 m per repeat, "
               "turned 55 and 75 degrees, Fox's patched fox3ddf_blin\n", sigma[brickSlot], n, aspect[brickSlot]);
        if (rs) rs->Release();
        if (cbv) cbv->Release();
        if (ps) ps->Release();
        if (vs) vs->Release();
    }
    // rock / cliff close up (amendment 5): the same flat 4 x 3 m patch 2 m away, drawn with each layered shader's first
    // draw's own textures and material; zw (the main map's set) 6 m per unit, the albedo set 25 repeats per zw unit,
    // the layer set = zw; off and on at 55 and 75 degrees.
    {
        static const char kLayVs[] =
            "cbuffer c : register(b0) { float4 g0; float4 g1; float4 g2; };"   // g0, g1 as the wall's; g2: xy per zw unit, sub per zw unit, zw offset
            "struct O { float4 pos : SV_Position; float4 col : COLOR0; float4 uv : TEXCOORD0; float2 sub : TEXCOORD1; float3 t : TEXCOORD5; float3 b : TEXCOORD6; float3 n : TEXCOORD7; };"
            "O main(uint id : SV_VertexID) {"
            "  const float2 k[6] = { float2(0,0), float2(1,0), float2(0,1), float2(0,1), float2(1,0), float2(1,1) };"
            "  float2 q = k[id];"
            "  float3 r = float3(g0.x, 0, g0.y), u = float3(0, 1, 0);"
            "  float s = (q.x - 0.5) * g1.z, t = (q.y - 0.5) * g1.w;"
            "  float3 p = float3(0, 0, g0.z) + r * s + u * t;"
            "  O o; o.pos = float4(p.x / g1.x, p.y / g1.y, 0.5 * p.z, p.z); o.col = 1;"
            "  float2 zw = float2(s, -t) / g0.w + g2.zw;"
            "  o.uv = float4(zw * g2.x, zw); o.sub = zw * g2.y; o.t = r; o.b = u; o.n = float3(g0.y, 0, -g0.x); return o; }";
        ID3DBlob* vb = nullptr;
        ID3DBlob* ve = nullptr;
        ID3D11VertexShader* vs = nullptr;
        if (SUCCEEDED(D3DCompile(kLayVs, sizeof(kLayVs) - 1, "layered_vs", nullptr, nullptr, "main", "vs_5_0", 0, 0, &vb, &ve)))
        {
            g_dev->CreateVertexShader(vb->GetBufferPointer(), vb->GetBufferSize(), nullptr, &vs);
            vb->Release();
        }
        else
        {
            printf("W4 layered VS: %s\n", ve ? (const char*)ve->GetBufferPointer() : "?");
        }
        if (ve) ve->Release();
        D3D11_RASTERIZER_DESC rd = {};
        rd.FillMode = D3D11_FILL_SOLID;
        rd.CullMode = D3D11_CULL_NONE;
        rd.DepthClipEnable = TRUE;
        ID3D11RasterizerState* rs = nullptr;
        g_dev->CreateRasterizerState(&rd, &rs);
        ID3D11Buffer* cbv = MakeCb(48);
        const float tx = tanf(0.5f * 0.7854f) * w / h, ty = tanf(0.5f * 0.7854f);
        for (auto& kv : byPs)
        {
            const int mode = WrModeOf(kv.first);
            if (mode == 0 || mode == 3 || !defsOf.count(kv.first) || !vs) continue;
            const size_t i = kv.second[0];
            ID3DBlob* fox = LoadBlob("sh_" + kv.first + ".dxbc");
            std::string patched;
            fox_source_from_dxbc(fox->GetBufferPointer(), fox->GetBufferSize(), patched);
            fox->Release();
            fox_patch_parallax(patched, march);
            ID3D11PixelShader* ps = CompilePs(patched, defsOf.at(kv.first), false, D3DCOMPILE_OPTIMIZATION_LEVEL3, mode);
            for (int a = 0; a < 2 && ps; ++a)
            {
                const float turn = a == 0 ? 55.0f : 75.0f, ang = turn * 3.14159265f / 180.0f;
                const float g[12] = { cosf(ang), sinf(ang), 2.0f, 6.0f, tx, ty, 4.0f, 3.0f, 25.0f, 1.0f, 0.15f, 0.3f };
                g_ctx->UpdateSubresource(cbv, 0, nullptr, g, 0, 0);
                std::vector<unsigned char> img[2][2];
                for (int on = 0; on < 2; ++on)
                {
                    auto extra = bind(i, on != 0, false, false);   // the draw's relief constants (slots 3i ..)
                    Clear(fR, false);
                    g_ctx->ClearState();
                    BindStage(g_draws[i], "PS");
                    extra();
                    g_ctx->VSSetConstantBuffers(0, 1, &cbv);
                    g_ctx->VSSetShader(vs, nullptr, 0);
                    g_ctx->PSSetShader(ps, nullptr, 0);
                    // our patch's projection: the close-up's own
                    WrFrameCb fc = { { (float)on, 1.0f, 32.0f, 3.0f }, { tx, ty, 1.0f / w, 1.0f / h }, { 1000.0f, 2000.0f, 5.0f, 4.0f },
                        WR_F3 };
                    g_ctx->UpdateSubresource(cbF, 0, nullptr, &fc, 0, 0);
                    g_ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
                    g_ctx->RSSetState(rs);
                    D3D11_VIEWPORT vp = { 0, 0, (float)w, (float)h, 0, 1 };
                    g_ctx->RSSetViewports(1, &vp);
                    g_ctx->OMSetRenderTargets(3, fR.rtv, nullptr);
                    g_ctx->Draw(6, 0);
                    g_ctx->ClearState();
                    img[on][0] = ReadRt(fR.rt[0], w, h);
                    img[on][1] = Lit(img[on][0], ReadRt(fR.rt[1], w, h), (size_t)w * h);
                }
                const int bx[4] = { 0, h / 4, w / 2, h * 3 / 4 };
                const std::string tag = out + "\\w4_" + (mode == 1 ? "rock" : "cliff") + std::to_string(mds[i].eid) + "_" +
                    std::to_string((int)turn);
                WritePpm(tag + "_lit_a_fox.ppm", img[0][1], w, bx);
                WritePpm(tag + "_lit_b_pom.ppm", img[1][1], w, bx);
                WritePpm(tag + "_alb_a_fox.ppm", img[0][0], w, bx);
                WritePpm(tag + "_alb_b_pom.ppm", img[1][0], w, bx);
            }
            printf("W4 %s close up: eid %d's textures and material, 4 x 3 m 2 m away, zw 6 m per unit, main map weight %.2f, "
                   "deepest %.3f m\n", mode == 1 ? "rock" : "cliff", mds[i].eid, mainWeight, WrCapMetres());
            if (ps) ps->Release();
        }
        if (cbv) cbv->Release();
        if (rs) rs->Release();
        if (vs) vs->Release();
    }
    // road close up (ADR-0074): the captures hold roads only far away (their heights at mip 4, where the march fades
    // out). A flat 4 x 8 m patch of ground, the eye 1.7 m above its near edge looking along it and down 35 / 15 degrees,
    // drawn with Fox's road decal source compiled as its orthogonal variant (uv = the texcoord through Fox's
    // m_materials[4]; the march is the same after the uv) and each road texture's first draw's own textures and
    // constants; u across the 4 m (0..1), v along 2 m per unit. No blending (the albedo's alpha is not shown).
    {
        static const char kRoadVs[] =
            "cbuffer c : register(b0) { float4 g0; float4 g1; float4 g2; };"   // g0: sin, cos of the pitch, eye height; g1: tan half fov x, y; g2: Fox's m_materials[4]
            "struct O { float4 pos : SV_Position; float4 col : COLOR0; float2 vuv : TEXCOORD0; float2 tc : TEXCOORD1; float3 p : TEXCOORD2;"
            "  float3 t : TEXCOORD5; float3 b : TEXCOORD6; float3 n : TEXCOORD7; float4 clip : TEXCOORD3; };"   // Fox's ps_main order
            "O main(uint id : SV_VertexID) {"
            "  const float2 k[6] = { float2(0,0), float2(1,0), float2(0,1), float2(0,1), float2(1,0), float2(1,1) };"
            "  float2 q = k[id];"
            "  float3 w = float3((q.x - 0.5) * 4.0, -g0.z, 0.5 + q.y * 8.0);"   // world, eye at the origin
            "  float3 up = float3(0, g0.y, g0.x), f = float3(0, -g0.x, g0.y);"   // the camera pitched down
            "  float3 p = float3(w.x, dot(w, up), dot(w, f));"
            "  O o; o.pos = float4(p.x / g1.x, p.y / g1.y, 0.5 * p.z, p.z); o.col = 1; o.vuv = 0; o.p = 0; o.clip = 1;"
            "  float2 uv = float2(q.x, q.y * 4.0);"                          // across 0..1, along 2 m per unit
            "  o.tc = ((uv - g2.zw) / g2.xy).yx;"                             // Fox's orthogonal uv = tc.yx x m4.xy + m4.zw
            "  o.t = float3(1, 0, 0); o.b = -float3(0, dot(float3(0,0,1), up), dot(float3(0,0,1), f));"   // binormal along -v
            "  o.n = float3(0, dot(float3(0,1,0), up), dot(float3(0,1,0), f)); return o; }";
        ID3DBlob* vb = nullptr;
        ID3DBlob* ve = nullptr;
        ID3D11VertexShader* vs = nullptr;
        if (SUCCEEDED(D3DCompile(kRoadVs, sizeof(kRoadVs) - 1, "road_vs", nullptr, nullptr, "main", "vs_5_0", 0, 0, &vb, &ve)))
        {
            g_dev->CreateVertexShader(vb->GetBufferPointer(), vb->GetBufferSize(), nullptr, &vs);
            vb->Release();
        }
        else
        {
            printf("W4 road VS: %s\n", ve ? (const char*)ve->GetBufferPointer() : "?");
        }
        if (ve) ve->Release();
        D3D11_RASTERIZER_DESC rd = {};
        rd.FillMode = D3D11_FILL_SOLID;
        rd.CullMode = D3D11_CULL_NONE;
        rd.DepthClipEnable = TRUE;
        ID3D11RasterizerState* rs = nullptr;
        g_dev->CreateRasterizerState(&rd, &rs);
        ID3D11Buffer* cbv = MakeCb(48);
        const float tx = tanf(0.5f * 0.7854f) * w / h, ty = tanf(0.5f * 0.7854f);
        std::set<int> done;   // one close-up per road normal map
        for (auto& kv : byPs)
        {
            if (WrModeOf(kv.first) != 3 || !defsOf.count(kv.first) || !vs) continue;
            ID3DBlob* fox = LoadBlob("sh_" + kv.first + ".dxbc");
            std::string patched;
            fox_source_from_dxbc(fox->GetBufferPointer(), fox->GetBufferSize(), patched);
            fox->Release();
            fox_patch_road(patched, march);
            std::vector<std::string> defs = defsOf.at(kv.first);
            defs.push_back("ORTHOGONAL");
            ID3D11PixelShader* ps = CompilePs(patched, defs, false, D3DCOMPILE_OPTIMIZATION_LEVEL3, 3);
            for (size_t i : kv.second)
            {
                const int nrmId = PsTex(g_draws[i], 1);
                if (!ps || done.count(nrmId)) continue;
                done.insert(nrmId);
                std::vector<char> mat = ReadFile("cb_" + std::to_string(mds[i].eid) + "_PS_4.bin");   // cPSMaterial
                float m4[4] = { 1.0f, 1.0f, 0.0f, 0.0f };
                if (mat.size() >= 80) memcpy(m4, mat.data() + 64, 16);
                if (fabsf(m4[0]) < 1e-6f || fabsf(m4[1]) < 1e-6f) m4[0] = m4[1] = 1.0f;   // the close-up inverts it
                const float pitches[2] = { 35.0f, 15.0f };
                for (int a = 0; a < 2; ++a)
                {
                    const float pa = pitches[a] * 3.14159265f / 180.0f;
                    const float g[12] = { sinf(pa), cosf(pa), 1.7f, 0.0f, tx, ty, 0.0f, 0.0f, m4[0], m4[1], m4[2], m4[3] };
                    g_ctx->UpdateSubresource(cbv, 0, nullptr, g, 0, 0);
                    std::vector<unsigned char> img[2][2];   // [off / on][albedo / lit]
                    for (int on = 0; on < 2; ++on)
                    {
                        WrFrameCb fc = { { (float)on, 1.0f, 32.0f, 3.0f }, { tx, ty, 1.0f / w, 1.0f / h }, { 1000.0f, 2000.0f, 5.0f, 4.0f },
                            WR_F3 };
                        WrTexCb tc = { { (float)on, (float)(3 * i), WrEnv("MGSVCS_WR_STRENGTH", 1.0f), (float)n }, { 1.0f, 0.0f, 0.0f, 0.0f } };
                        g_ctx->UpdateSubresource(cbF, 0, nullptr, &fc, 0, 0);
                        g_ctx->UpdateSubresource(cbT, 0, nullptr, &tc, 0, 0);
                        Clear(fR, false);
                        g_ctx->ClearState();
                        BindStage(g_draws[i], "PS");
                        g_ctx->PSSetConstantBuffers(12, 1, &cbF);
                        g_ctx->PSSetConstantBuffers(11, 1, &cbT);
                        g_ctx->PSSetShaderResources(13, 1, &r.texS);
                        g_ctx->PSSetSamplers(13, 1, &r.smp);
                        g_ctx->VSSetConstantBuffers(0, 1, &cbv);
                        g_ctx->VSSetShader(vs, nullptr, 0);
                        g_ctx->PSSetShader(ps, nullptr, 0);
                        g_ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
                        g_ctx->RSSetState(rs);
                        D3D11_VIEWPORT vp = { 0, 0, (float)w, (float)h, 0, 1 };
                        g_ctx->RSSetViewports(1, &vp);
                        g_ctx->OMSetRenderTargets(3, fR.rtv, nullptr);
                        g_ctx->Draw(6, 0);
                        g_ctx->ClearState();
                        std::vector<unsigned char> alb = ReadRt(fR.rt[0], w, h), nrm = ReadRt(fR.rt[1], w, h);
                        img[on][0] = alb;
                        img[on][1] = Lit(alb, nrm, (size_t)w * h);
                    }
                    const int bx[4] = { 0, h / 3, w, h };   // the near ground
                    const std::string tag = out + "\\w4_road" + std::to_string(mds[i].eid) + "_" + std::to_string((int)pitches[a]);
                    WritePpm(tag + "_lit_a_fox.ppm", img[0][1], w, bx);
                    WritePpm(tag + "_lit_b_pom.ppm", img[1][1], w, bx);
                    WritePpm(tag + "_alb_a_fox.ppm", img[0][0], w, bx);
                    WritePpm(tag + "_alb_b_pom.ppm", img[1][0], w, bx);
                }
                printf("W4 road close up: eid %d's textures and material (heights sigma %.2f grid texels), 4 x 8 m ground, eye 1.7 m, "
                       "down 35 / 15 degrees, deepest %.3f m, m4 %.3f %.3f %.3f %.3f\n", mds[i].eid, sigma[3 * i], WrCapMetres(),
                    m4[0], m4[1], m4[2], m4[3]);
            }
            if (ps) ps->Release();
        }
        if (cbv) cbv->Release();
        if (rs) rs->Release();
        if (vs) vs->Release();
    }
    printf("W4 OFF %s\n", offOk ? "PASS (the patched shaders with the relief off are Fox's, to 1/255 on at most 0.1 % of values)" : "FAIL");
    return offOk;
}

#ifndef BLINN_NO_MAIN   // tests/emu/rock_tess_emu.cpp includes this file for its loaders and draw helpers
int main(int argc, char** argv)
{
    if (argc < 2)
    {
        printf("usage: blinn_ps_emu.exe <capture folder under captures\\emu> [image folder] [tex_mips folder with cm_afgh_wall071]\n");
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
    std::map<std::string, std::vector<std::string>> defsOf;   // the define set that rebuilt each pixel shader exactly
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
                std::vector<std::string>& ds = defsOf[h16];
                for (size_t k = 0; k < free.size(); ++k)
                {
                    if (mask >> k & 1u) ds.push_back(free[k]);
                }
            }
        }
        printf("   -> %s\n", found.empty() ? "NO define set matches Fox" : ("bit-exact with " + found).c_str());
        allOk &= foundExact;
        fox->Release();
    }
    printf("REBUILD %s\n", allOk ? "PASS (every pixel shader rebuilt bit-exact from its own source)" : "FAIL");
    const std::string out = argc > 2 ? argv[2] : ".";
    const std::string brick = argc > 3 ? argv[3] : "";
    allOk &= PatchTests(mds, ref, byPs, defsOf, fR, w, h, out, brick);
    printf("RESULT %s\n", allOk ? "PASS" : "FAIL");
    return allOk ? 0 : 1;
}
#endif   // BLINN_NO_MAIN
