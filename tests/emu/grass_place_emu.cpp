// Grass placement emulator (grass placement from the real ground; analysis/grass_placement_recon.md). Replays a whole
// exported G-buffer pass (tools/rdc_export_draws.py over the pass's EID range) into three B8G8R8A8 targets + D32S8, every
// draw with its own layout, buffers, constants, textures, samplers and states, three times:
//   F  Fox's shaders everywhere
//   P  our ports at Fox's grass draws (ground_grass_vs.hlsl + ground_grass_ps.hlsl) and terrain colour draws
//      (ground_terrain_ps.hlsl, Near / TERRAIN_FAR), no defines: must match F
//   Q  the same ports with GRASS_PLACE, reading the ground field built here first (ground_field_cs.hlsl):
//        water levels   Fox's water surfaces from above (water_tris.bin, tools/water_tris_export.py; ground_field_draw.hlsl)
//        track mask     Fox's terrain decals from above (relief_roadtop_matrices, as the ground relief's road mask)
//        field          cs_base, near + far box blurs, cs_final
//   B  ADR-0065: our plants (grass_blades.hlsl: one species per Fox copy, one compaction + one indirect draw) within the
//      cutoff, Fox's cards (with the rules) beyond it; the terrain as Q. The grass is also timed alone, Fox's cards vs
//      plants + far cards, and the species the clumps became are counted.
// F is also compared with RenderDoc's RT0 after the pass (ref_after.bin), which says how faithful the replay is.
// Writes (game data: temp only): RT0 of F and Q and a change mask as PPM, and raw F / Q targets + depth, the field and
// the water levels for tests/emu/grass_place_preview.py (the lit preview).
// Usage: grass_place_emu.exe <capture under captures\emu> <out folder> [k=v ...]   (repo root). RESULT PASS / FAIL (P vs F).
// k=v overrides a cGrassPlace value by name (see kNames).

#define _CRT_SECURE_NO_WARNINGS
#define main terrain_vs_emu_main   // reuse ReadFile / MakeBuffer / Tex of the VS emulator
#include "terrain_vs_emu.cpp"
#undef main

#include "../../src/plugin/mgsvcs_ground_relief.h"   // relief_roadtop_matrices
#include "../../src/plugin/mgsvcs_grass_species.h"   // the species table (shared with the plugin)
#include <algorithm>
#include <array>
#include <dxgi1_6.h>
#pragma comment(lib, "dxgi.lib")

static const char* kGrassVs = "1bd79dceb3e4db32";      // fox3ddf_fast_wave2_clone_vs
static const char* kTerrainNearPs = "b712a123bdfffa62";
static const char* kTerrainFarPs = "4ee9adc038d68116";
static const char* kTerrainDepthVs = "d5c49820e663fd0e";
static const char* kTerrainDecalPs = "c0083949156c6f00";

struct RDraw
{
    int eid = 0, count = 0, start = 0, base = 0, inst = 1, startInst = 0, indexed = 1;
    std::string topo, vs, ps;
    std::vector<Draw::Cb> cbs;
    struct L { std::string name; int idx, fmt, slot, off, perInst, rate; };
    std::vector<L> layout;
    struct V { int slot, id, stride, off; };
    std::vector<V> vbs;
    int ib = 0, ibFmt = 57, ibOff = 0;
    std::vector<Draw::Srv> srvs;
    std::vector<Draw::Smp> smps;
    int blend[8] = { 0, 2, 1, 1, 2, 1, 1, 15 };
    int depth[11] = { 1, 1, 7, 0, 255, 255, 8, 1, 1, 1, 0 };
    std::string fill = "Solid", cull = "Back";
    int ccw = 0, clip = 1;
    float vp[6] = { 0, 0, 1920, 1080, 0, 1 };
};

static std::vector<RDraw> ParseAll()
{
    std::vector<RDraw> out;
    std::ifstream f(g_dir + "\\scene.txt");
    std::string line;
    RDraw cur;
    while (std::getline(f, line))
    {
        std::istringstream s(line);
        std::string k;
        s >> k;
        if (k == "TEX") { int id; Tex t; s >> id >> t.fmt >> t.w >> t.h >> t.depth >> t.arr >> t.mips >> t.cube; g_tex[id] = t; }
        else if (k == "DRAW") { cur = RDraw(); s >> cur.eid >> cur.count >> cur.start >> cur.base >> cur.inst >> cur.startInst >> cur.indexed; }
        else if (k == "TOPO") s >> cur.topo;
        else if (k == "SHADER") { std::string st, h; s >> st >> h; (st == "VS" ? cur.vs : cur.ps) = h; }
        else if (k == "CB") { Draw::Cb c; s >> c.stage >> c.slot >> c.file; cur.cbs.push_back(c); }
        else if (k == "LAYOUT") { RDraw::L l; s >> l.name >> l.idx >> l.fmt >> l.slot >> l.off >> l.perInst >> l.rate; cur.layout.push_back(l); }
        else if (k == "VB") { RDraw::V v; s >> v.slot >> v.id >> v.stride >> v.off; cur.vbs.push_back(v); }
        else if (k == "IB") s >> cur.ib >> cur.ibFmt >> cur.ibOff;
        else if (k == "SRV") { Draw::Srv v; s >> v.stage >> v.slot >> v.id >> v.fmt >> v.dim >> v.firstMip >> v.numMips >> v.a >> v.b; cur.srvs.push_back(v); }
        else if (k == "SMP") { Draw::Smp v; s >> v.stage >> v.slot >> v.minL >> v.magL >> v.mipL >> v.aniso >> v.cmp >> v.au >> v.av >> v.aw >> v.func >> v.maxAniso >> v.minLod >> v.maxLod; cur.smps.push_back(v); }
        else if (k == "BLEND") for (int& x : cur.blend) s >> x;
        else if (k == "DEPTH") for (int& x : cur.depth) s >> x;
        else if (k == "RAST") s >> cur.fill >> cur.cull >> cur.ccw >> cur.clip;
        else if (k == "VIEWPORT") for (float& x : cur.vp) s >> x;
        else if (k == "END") out.push_back(cur);
    }
    return out;
}

// Textures with array slices and cubes too (terrain_vs_emu's CreateTex makes single 2D textures only).
static void CreateTexAll(int id, Tex& t)
{
    int slices = t.arr * (t.cube && t.arr % 6 ? 6 : 1);
    std::vector<std::vector<char>> blobs;
    std::vector<D3D11_SUBRESOURCE_DATA> sd;
    for (int s = 0; s < slices; ++s)
    {
        for (int m = 0; m < t.mips; ++m)
        {
            UINT mw = (t.w >> m) ? (t.w >> m) : 1;
            UINT mh = (t.h >> m) ? (t.h >> m) : 1;
            char name[96];
            sprintf_s(name, "tex_%d_m%d_s%d.bin", id, m, s);
            std::ifstream f(g_dir + "\\" + name, std::ios::binary);
            if (!f) return;
            blobs.push_back(std::vector<char>((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>()));
            D3D11_SUBRESOURCE_DATA x = {};
            x.SysMemPitch = RowPitch(t.fmt, mw);
            x.SysMemSlicePitch = x.SysMemPitch * (IsBlock(t.fmt) ? (mh + 3) / 4 : mh);
            sd.push_back(x);
        }
    }
    for (size_t i = 0; i < sd.size(); ++i) sd[i].pSysMem = blobs[i].data();
    D3D11_TEXTURE2D_DESC d = {};
    d.Width = t.w;
    d.Height = t.h;
    d.MipLevels = t.mips;
    d.ArraySize = slices;
    d.Format = (DXGI_FORMAT)t.fmt;
    d.SampleDesc.Count = 1;
    d.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    d.MiscFlags = t.cube ? D3D11_RESOURCE_MISC_TEXTURECUBE : 0;
    if (FAILED(g_dev->CreateTexture2D(&d, sd.data(), &t.tex))) t.tex = nullptr;
}

static ID3D11ShaderResourceView* TexSrv(int id, int fmt = 0)
{
    auto it = g_tex.find(id);
    if (it == g_tex.end() || it->second.tex == nullptr) return nullptr;
    D3D11_SHADER_RESOURCE_VIEW_DESC sd = {};
    sd.Format = (DXGI_FORMAT)(fmt ? fmt : it->second.fmt);
    sd.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
    sd.Texture2D.MipLevels = (UINT)-1;
    ID3D11ShaderResourceView* s = nullptr;
    g_dev->CreateShaderResourceView(it->second.tex, &sd, &s);
    return s;
}

struct Cache
{
    std::map<std::string, ID3D11VertexShader*> vs;
    std::map<std::string, ID3D11PixelShader*> ps;
    std::map<std::string, std::vector<char>> vsCode;
    std::map<int, ID3D11Buffer*> bufs;
    std::map<std::string, ID3D11Buffer*> cbs;
};
static Cache g_c;

static ID3D11Buffer* Buf(int id)
{
    auto it = g_c.bufs.find(id);
    if (it != g_c.bufs.end()) return it->second;
    std::vector<char> b = ReadFile("buf_" + std::to_string(id) + ".bin");
    ID3D11Buffer* r = b.empty() ? nullptr : MakeBuffer(b.data(), b.size(), D3D11_BIND_VERTEX_BUFFER | D3D11_BIND_INDEX_BUFFER);
    g_c.bufs[id] = r;
    return r;
}

static ID3D11Buffer* Cb(const std::string& file)
{
    auto it = g_c.cbs.find(file);
    if (it != g_c.cbs.end()) return it->second;
    std::vector<char> b = ReadFile(file);
    ID3D11Buffer* r = b.empty() ? nullptr : MakeBuffer(b.data(), b.size(), D3D11_BIND_CONSTANT_BUFFER);
    g_c.cbs[file] = r;
    return r;
}

static void Bind(const RDraw& d, bool vs)
{
    const char* stage = vs ? "VS" : "PS";
    for (auto& c : d.cbs)
    {
        if (c.stage != stage) continue;
        ID3D11Buffer* b = Cb(c.file);
        if (vs) g_ctx->VSSetConstantBuffers(c.slot, 1, &b);
        else g_ctx->PSSetConstantBuffers(c.slot, 1, &b);
    }
    for (auto& v : d.srvs)
    {
        if (v.stage != stage) continue;
        auto it = g_tex.find(v.id);
        if (it == g_tex.end() || it->second.tex == nullptr) continue;
        D3D11_SHADER_RESOURCE_VIEW_DESC sd = {};
        sd.Format = (DXGI_FORMAT)v.fmt;
        if (v.dim == "TextureCube") { sd.ViewDimension = D3D11_SRV_DIMENSION_TEXTURECUBE; sd.TextureCube.MostDetailedMip = v.firstMip; sd.TextureCube.MipLevels = v.numMips; }
        else if (v.dim == "Texture2DArray") { sd.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2DARRAY; sd.Texture2DArray.MostDetailedMip = v.firstMip; sd.Texture2DArray.MipLevels = v.numMips; sd.Texture2DArray.FirstArraySlice = v.a; sd.Texture2DArray.ArraySize = v.b; }
        else { sd.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D; sd.Texture2D.MostDetailedMip = v.firstMip; sd.Texture2D.MipLevels = v.numMips; }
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
        sd.Filter = v.aniso ? D3D11_FILTER_ANISOTROPIC : (D3D11_FILTER)((v.cmp ? 0x80 : 0) | (v.minL << 4) | (v.magL << 2) | v.mipL);
        if (v.aniso && v.cmp) sd.Filter = D3D11_FILTER_COMPARISON_ANISOTROPIC;
        sd.AddressU = (D3D11_TEXTURE_ADDRESS_MODE)v.au;
        sd.AddressV = (D3D11_TEXTURE_ADDRESS_MODE)v.av;
        sd.AddressW = (D3D11_TEXTURE_ADDRESS_MODE)v.aw;
        sd.ComparisonFunc = (D3D11_COMPARISON_FUNC)v.func;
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

// What a frame changes at a draw: our shaders and the extra bindings they read; another target set (from above).
struct Over
{
    ID3D11VertexShader* vs = nullptr;
    const std::vector<char>* vsCode = nullptr;
    ID3D11PixelShader* ps = nullptr;
    std::vector<std::pair<int, ID3D11Buffer*>> vsCb, psCb;
    std::vector<std::pair<int, ID3D11ShaderResourceView*>> vsSrv, psSrv;
    std::vector<std::pair<int, ID3D11SamplerState*>> vsSmp, psSmp;
    UINT vertsPerInst = 0;              // > 0: DrawInstanced(this, Fox's copies), no vertex data of ours (ADR-0065 blades)
    ID3D11Buffer* indirect = nullptr;   // set: DrawInstancedIndirect from these arguments (the near list's draw)
    int nRtv = 0;                       // 0: the frame's three targets + depth
    ID3D11RenderTargetView* rtv = nullptr;
    ID3D11BlendState* blend = nullptr;
    int w = 0, h = 0;
};

struct Frame
{
    ID3D11Texture2D* rt[3] = {};
    ID3D11RenderTargetView* rtv[3] = {};
    ID3D11Texture2D* depth = nullptr;
    ID3D11DepthStencilView* dsv = nullptr;
};

static Frame MakeFrame(int w, int h)
{
    Frame f;
    D3D11_TEXTURE2D_DESC d = {};
    d.Width = w;
    d.Height = h;
    d.MipLevels = d.ArraySize = 1;
    d.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    d.SampleDesc.Count = 1;
    d.BindFlags = D3D11_BIND_RENDER_TARGET;
    const float zero[4] = { 0, 0, 0, 0 };
    for (int i = 0; i < 3; ++i)
    {
        g_dev->CreateTexture2D(&d, nullptr, &f.rt[i]);
        g_dev->CreateRenderTargetView(f.rt[i], nullptr, &f.rtv[i]);
        g_ctx->ClearRenderTargetView(f.rtv[i], zero);
    }
    d.Format = DXGI_FORMAT_D32_FLOAT_S8X24_UINT;
    d.BindFlags = D3D11_BIND_DEPTH_STENCIL;
    g_dev->CreateTexture2D(&d, nullptr, &f.depth);
    g_dev->CreateDepthStencilView(f.depth, nullptr, &f.dsv);
    g_ctx->ClearDepthStencilView(f.dsv, D3D11_CLEAR_DEPTH | D3D11_CLEAR_STENCIL, 0.0f, 0);   // reversed Z
    return f;
}

static D3D11_PRIMITIVE_TOPOLOGY Topo(const std::string& t)
{
    if (t == "TriangleStrip") return D3D11_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP;
    if (t == "LineList") return D3D11_PRIMITIVE_TOPOLOGY_LINELIST;
    if (t == "PointList") return D3D11_PRIMITIVE_TOPOLOGY_POINTLIST;
    return D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST;
}

static bool DrawOne(const RDraw& d, Frame* f, const Over& o)
{
    g_ctx->ClearState();
    if (!g_c.vs.count(d.vs))
    {
        std::vector<char> code = ReadFile("sh_" + d.vs + ".dxbc");
        ID3D11VertexShader* v = nullptr;
        if (!code.empty()) g_dev->CreateVertexShader(code.data(), code.size(), nullptr, &v);
        g_c.vs[d.vs] = v;
        g_c.vsCode[d.vs] = code;
    }
    if (!g_c.ps.count(d.ps))
    {
        std::vector<char> code = ReadFile("sh_" + d.ps + ".dxbc");
        ID3D11PixelShader* p = nullptr;
        if (!code.empty()) g_dev->CreatePixelShader(code.data(), code.size(), nullptr, &p);
        g_c.ps[d.ps] = p;
    }
    ID3D11VertexShader* vs = o.vs ? o.vs : g_c.vs[d.vs];
    const std::vector<char>& code = o.vs ? *o.vsCode : g_c.vsCode[d.vs];
    ID3D11PixelShader* ps = o.ps ? o.ps : g_c.ps[d.ps];
    if (!vs || !ps) return false;
    Bind(d, true);
    Bind(d, false);
    for (auto& b : o.vsCb) g_ctx->VSSetConstantBuffers(b.first, 1, &b.second);
    for (auto& b : o.psCb) g_ctx->PSSetConstantBuffers(b.first, 1, &b.second);
    for (auto& b : o.vsSrv) g_ctx->VSSetShaderResources(b.first, 1, &b.second);
    for (auto& b : o.psSrv) g_ctx->PSSetShaderResources(b.first, 1, &b.second);
    for (auto& b : o.vsSmp) g_ctx->VSSetSamplers(b.first, 1, &b.second);
    for (auto& b : o.psSmp) g_ctx->PSSetSamplers(b.first, 1, &b.second);
    std::vector<D3D11_INPUT_ELEMENT_DESC> ie;
    for (auto& l : d.layout)
    {
        D3D11_INPUT_ELEMENT_DESC x = {};
        x.SemanticName = l.name.c_str();
        x.SemanticIndex = l.idx;
        x.Format = (DXGI_FORMAT)l.fmt;
        x.InputSlot = l.slot;
        x.AlignedByteOffset = l.off;
        x.InputSlotClass = l.perInst ? D3D11_INPUT_PER_INSTANCE_DATA : D3D11_INPUT_PER_VERTEX_DATA;
        x.InstanceDataStepRate = l.perInst ? l.rate : 0;
        ie.push_back(x);
    }
    ID3D11InputLayout* il = nullptr;
    if (!ie.empty() && FAILED(g_dev->CreateInputLayout(ie.data(), (UINT)ie.size(), code.data(), code.size(), &il))) return false;
    for (auto& v : d.vbs)
    {
        ID3D11Buffer* b = Buf(v.id);
        UINT st = v.stride, off = v.off;
        g_ctx->IASetVertexBuffers(v.slot, 1, &b, &st, &off);
    }
    if (d.indexed && d.ib) g_ctx->IASetIndexBuffer(Buf(d.ib), (DXGI_FORMAT)d.ibFmt, d.ibOff);
    g_ctx->IASetInputLayout(il);
    g_ctx->IASetPrimitiveTopology(Topo(d.topo));
    g_ctx->VSSetShader(vs, nullptr, 0);
    g_ctx->PSSetShader(ps, nullptr, 0);

    D3D11_RASTERIZER_DESC rd = {};
    rd.FillMode = d.fill == "Wireframe" ? D3D11_FILL_WIREFRAME : D3D11_FILL_SOLID;
    rd.CullMode = o.nRtv ? D3D11_CULL_NONE : d.cull == "NoCull" ? D3D11_CULL_NONE : d.cull == "Front" ? D3D11_CULL_FRONT : D3D11_CULL_BACK;
    rd.FrontCounterClockwise = d.ccw;
    rd.DepthClipEnable = o.nRtv ? FALSE : d.clip;
    ID3D11RasterizerState* rs = nullptr;
    g_dev->CreateRasterizerState(&rd, &rs);
    g_ctx->RSSetState(rs);
    D3D11_VIEWPORT vp = { d.vp[0], d.vp[1], d.vp[2], d.vp[3], d.vp[4], d.vp[5] };
    if (o.nRtv) vp = { 0, 0, (float)o.w, (float)o.h, 0, 1 };
    g_ctx->RSSetViewports(1, &vp);

    ID3D11DepthStencilState* dss = nullptr;
    ID3D11BlendState* bs = nullptr;
    if (o.nRtv)
    {
        g_ctx->OMSetBlendState(o.blend, nullptr, 0xffffffff);
        g_ctx->OMSetRenderTargets(1, &o.rtv, nullptr);
    }
    else
    {
        D3D11_DEPTH_STENCIL_DESC dsd = {};
        dsd.DepthEnable = d.depth[0];
        dsd.DepthWriteMask = d.depth[1] ? D3D11_DEPTH_WRITE_MASK_ALL : D3D11_DEPTH_WRITE_MASK_ZERO;
        dsd.DepthFunc = (D3D11_COMPARISON_FUNC)d.depth[2];
        dsd.StencilEnable = d.depth[3];
        dsd.StencilReadMask = (UINT8)d.depth[4];
        dsd.StencilWriteMask = (UINT8)d.depth[5];
        dsd.FrontFace.StencilFunc = (D3D11_COMPARISON_FUNC)d.depth[6];
        dsd.FrontFace.StencilPassOp = (D3D11_STENCIL_OP)d.depth[7];
        dsd.FrontFace.StencilFailOp = (D3D11_STENCIL_OP)d.depth[8];
        dsd.FrontFace.StencilDepthFailOp = (D3D11_STENCIL_OP)d.depth[9];
        dsd.BackFace = dsd.FrontFace;
        g_dev->CreateDepthStencilState(&dsd, &dss);
        g_ctx->OMSetDepthStencilState(dss, d.depth[10]);
        D3D11_BLEND_DESC bd = {};
        for (int i = 0; i < 8; ++i)
        {
            D3D11_RENDER_TARGET_BLEND_DESC& b = bd.RenderTarget[i];
            b.BlendEnable = d.blend[0];
            b.SrcBlend = (D3D11_BLEND)d.blend[1];
            b.DestBlend = (D3D11_BLEND)d.blend[2];
            b.BlendOp = (D3D11_BLEND_OP)d.blend[3];
            b.SrcBlendAlpha = (D3D11_BLEND)d.blend[4];
            b.DestBlendAlpha = (D3D11_BLEND)d.blend[5];
            b.BlendOpAlpha = (D3D11_BLEND_OP)d.blend[6];
            b.RenderTargetWriteMask = (UINT8)d.blend[7];
        }
        g_dev->CreateBlendState(&bd, &bs);
        g_ctx->OMSetBlendState(bs, nullptr, 0xffffffff);
        g_ctx->OMSetRenderTargets(3, f->rtv, f->dsv);
    }
    if (o.indirect) g_ctx->DrawInstancedIndirect(o.indirect, 0);
    else if (o.vertsPerInst) g_ctx->DrawInstanced(o.vertsPerInst, d.inst, 0, d.startInst);
    else if (d.indexed) g_ctx->DrawIndexedInstanced(d.count, d.inst, d.start, d.base, d.startInst);
    else g_ctx->DrawInstanced(d.count, d.inst, d.start, d.startInst);
    g_ctx->ClearState();
    if (bs) bs->Release();
    if (dss) dss->Release();
    rs->Release();
    if (il) il->Release();
    return true;
}

static std::vector<unsigned char> ReadTex(ID3D11Texture2D* tex, int w, int h, int bpp)
{
    D3D11_TEXTURE2D_DESC d = {};
    tex->GetDesc(&d);
    d.BindFlags = 0;
    d.MiscFlags = 0;
    d.Usage = D3D11_USAGE_STAGING;
    d.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    ID3D11Texture2D* st = nullptr;
    g_dev->CreateTexture2D(&d, nullptr, &st);
    g_ctx->CopyResource(st, tex);
    D3D11_MAPPED_SUBRESOURCE m = {};
    g_ctx->Map(st, 0, D3D11_MAP_READ, 0, &m);
    std::vector<unsigned char> out((size_t)w * h * bpp);
    for (int y = 0; y < h; ++y) memcpy(&out[(size_t)y * w * bpp], (const char*)m.pData + (size_t)y * m.RowPitch, (size_t)w * bpp);
    g_ctx->Unmap(st, 0);
    st->Release();
    return out;
}

static void WritePpm(const std::string& path, const std::vector<unsigned char>& bgra, int w, int h)
{
    FILE* f = fopen(path.c_str(), "wb");
    if (!f) return;
    fprintf(f, "P6\n%d %d\n255\n", w, h);
    for (size_t i = 0; i < (size_t)w * h; ++i)
    {
        unsigned char p[3] = { bgra[i * 4 + 2], bgra[i * 4 + 1], bgra[i * 4 + 0] };
        fwrite(p, 1, 3, f);
    }
    fclose(f);
}

static void WriteRaw(const std::string& path, const std::vector<unsigned char>& v)
{
    FILE* f = fopen(path.c_str(), "wb");
    if (!f) return;
    fwrite(v.data(), 1, v.size(), f);
    fclose(f);
}

// Includes resolve as in the plugin's flat mgsvcs_shaders folder: src/shaders/common, then src/shaders/custom.
class FlatInclude : public ID3DInclude
{
public:
    HRESULT __stdcall Open(D3D_INCLUDE_TYPE, LPCSTR name, LPCVOID, LPCVOID* data, UINT* bytes) override
    {
        for (const char* dir : { "src/shaders/common/", "src/shaders/custom/" })
        {
            std::ifstream f(std::string(dir) + name, std::ios::binary);
            if (!f) continue;
            std::string* t = new std::string((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
            *data = t->data();
            *bytes = (UINT)t->size();
            return S_OK;
        }
        return E_FAIL;
    }
    HRESULT __stdcall Close(LPCVOID) override { return S_OK; }
};

static std::vector<char> Compile(const wchar_t* file, const char* entry, const char* target, const D3D_SHADER_MACRO* m)
{
    ID3DBlob* b = nullptr;
    ID3DBlob* e = nullptr;
    FlatInclude inc;
    if (FAILED(D3DCompileFromFile(file, m, &inc, entry, target, D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &b, &e)))
    {
        printf("compile %s failed: %s\n", entry, e ? (const char*)e->GetBufferPointer() : "?");
        return {};
    }
    std::vector<char> v((const char*)b->GetBufferPointer(), (const char*)b->GetBufferPointer() + b->GetBufferSize());
    b->Release();
    return v;
}

// A field-sized texture with the views it needs.
struct FTex
{
    ID3D11Texture2D* t = nullptr;
    ID3D11ShaderResourceView* srv = nullptr;
    ID3D11UnorderedAccessView* uav = nullptr;
    ID3D11RenderTargetView* rtv = nullptr;
};

static FTex MakeFTex(int n, DXGI_FORMAT fmt, UINT bind)
{
    FTex r;
    D3D11_TEXTURE2D_DESC d = {};
    d.Width = d.Height = n;
    d.MipLevels = d.ArraySize = 1;
    d.Format = fmt;
    d.SampleDesc.Count = 1;
    d.BindFlags = D3D11_BIND_SHADER_RESOURCE | bind;
    g_dev->CreateTexture2D(&d, nullptr, &r.t);
    g_dev->CreateShaderResourceView(r.t, nullptr, &r.srv);
    if (bind & D3D11_BIND_UNORDERED_ACCESS) g_dev->CreateUnorderedAccessView(r.t, nullptr, &r.uav);
    if (bind & D3D11_BIND_RENDER_TARGET) g_dev->CreateRenderTargetView(r.t, nullptr, &r.rtv);
    return r;
}

static ID3D11SamplerState* Sampler(D3D11_FILTER f, D3D11_TEXTURE_ADDRESS_MODE a)
{
    D3D11_SAMPLER_DESC sd = {};
    sd.Filter = f;
    sd.AddressU = sd.AddressV = sd.AddressW = a;
    sd.MaxLOD = D3D11_FLOAT32_MAX;
    ID3D11SamplerState* s = nullptr;
    g_dev->CreateSamplerState(&sd, &s);
    return s;
}

static ID3D11BlendState* MaxBlend()
{
    D3D11_BLEND_DESC bd = {};
    D3D11_RENDER_TARGET_BLEND_DESC& b = bd.RenderTarget[0];
    b.BlendEnable = TRUE;
    b.SrcBlend = b.DestBlend = b.SrcBlendAlpha = b.DestBlendAlpha = D3D11_BLEND_ONE;
    b.BlendOp = b.BlendOpAlpha = D3D11_BLEND_OP_MAX;
    b.RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
    ID3D11BlendState* s = nullptr;
    g_dev->CreateBlendState(&bd, &s);
    return s;
}

// cBlades values by name (grass_blades.hlsl).
static const char* kBladeNames[16] = { "elements", "segs", "understory", "", "", "lodstart", "cutoff", "minpx", "", "debug", "drytest", "",
    "trans", "", "", "nup" };

// cGrassPlace values by name (grass_place.hlsli): 24 floats, the field window (gp4) is set from the camera.
static const char* kNames[28] = { "on", "patch", "detail", "noise", "keepdry", "sdry", "swet", "jitter", "tall", "dry", "tip",
    "base", "harsh", "trackthin", "reeds", "reeddepth", "fx", "fz", "fsize", "flive", "ground", "damp", "green", "",
    "fadefrom", "fadeto", "", "" };

int main(int argc, char** argv)
{
    if (argc < 3)
    {
        printf("usage: grass_place_emu.exe <capture> <out folder> [k=v ...]\n");
        return 1;
    }
    g_dir = std::string("captures\\emu\\") + argv[1];
    std::string out = argv[2];
    float gp[28], bl[16];
    memcpy(gp, kGrassPlaceDefaults, sizeof(gp));
    memcpy(bl, kGrassBladeDefaults, sizeof(bl));
    bl[6] = 20.0f;   // the offline frame: no plants beyond 20 m unless cutoff= says otherwise
    bool cardsUnder = true;    // Fox's cards (with the rules) stay under our plants as the ground cover (amendment 3; under=0: plants only)
    int N = 512;
    float cell = 1.0f;
    float nearR = 6.0f, farR = 24.0f;
    for (int a = 3; a < argc; ++a)
    {
        std::string kv = argv[a];
        size_t eq = kv.find('=');
        if (eq == std::string::npos) continue;
        std::string k = kv.substr(0, eq);
        float v = (float)atof(kv.c_str() + eq + 1);
        for (int n = 0; n < 28; ++n)
            if (kNames[n][0] && k == kNames[n]) gp[n] = v;
        for (int n = 0; n < 16; ++n)
            if (kBladeNames[n][0] && k == kBladeNames[n]) bl[n] = v;
        if (k == "under") cardsUnder = v > 0.5f;
        if (k == "near") nearR = v;
        if (k == "far") farR = v;
    }
    IDXGIFactory6* fac = nullptr;
    IDXGIAdapter1* ad = nullptr;
    if (SUCCEEDED(CreateDXGIFactory1(IID_PPV_ARGS(&fac)))) fac->EnumAdapterByGpuPreference(0, DXGI_GPU_PREFERENCE_HIGH_PERFORMANCE, IID_PPV_ARGS(&ad));
    D3D_FEATURE_LEVEL fl = D3D_FEATURE_LEVEL_11_0;
    if (FAILED(D3D11CreateDevice(ad, ad ? D3D_DRIVER_TYPE_UNKNOWN : D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, &fl, 1,
            D3D11_SDK_VERSION, &g_dev, nullptr, &g_ctx)))
    {
        printf("no D3D11 device\n");
        return 1;
    }
    std::vector<RDraw> draws = ParseAll();
    int texOk = 0;
    for (auto& kv : g_tex) { CreateTexAll(kv.first, kv.second); texOk += kv.second.tex != nullptr; }
    printf("%zu draws, %d / %zu textures\n", draws.size(), texOk, g_tex.size());

    // shaders
    static const D3D_SHADER_MACRO kPlain[] = { { "GRASS_PLAIN", "1" }, { nullptr, nullptr } };
    static const D3D_SHADER_MACRO kPlace[] = { { "GRASS_PLACE", "1" }, { nullptr, nullptr } };
    static const D3D_SHADER_MACRO kFar[] = { { "TERRAIN_FAR", "1" }, { nullptr, nullptr } };
    static const D3D_SHADER_MACRO kFarPlace[] = { { "TERRAIN_FAR", "1" }, { "GRASS_PLACE", "1" }, { nullptr, nullptr } };
    const wchar_t* gvs = L"src\\shaders\\custom\\ground_grass_vs.hlsl";
    const wchar_t* gps = L"src\\shaders\\custom\\ground_grass_ps.hlsl";
    const wchar_t* tps = L"src\\shaders\\custom\\ground_terrain_ps.hlsl";
    const wchar_t* fcs = L"src\\shaders\\custom\\ground_field_cs.hlsl";
    const wchar_t* fdr = L"src\\shaders\\custom\\ground_field_draw.hlsl";
    std::vector<char> cVsPlain = Compile(gvs, "vs_main", "vs_5_0", kPlain), cVsPlace = Compile(gvs, "vs_main", "vs_5_0", kPlace);
    std::vector<char> cPs[6] = { Compile(gps, "ps_main", "ps_5_0", kPlain), Compile(gps, "ps_main", "ps_5_0", kPlace),
        Compile(tps, "ps_main", "ps_5_0", kPlain), Compile(tps, "ps_main", "ps_5_0", kFar),
        Compile(tps, "ps_main", "ps_5_0", kPlace), Compile(tps, "ps_main", "ps_5_0", kFarPlace) };
    std::vector<char> cCs[3] = { Compile(fcs, "cs_base", "cs_5_0", nullptr), Compile(fcs, "cs_blur", "cs_5_0", nullptr),
        Compile(fcs, "cs_final", "cs_5_0", nullptr) };
    std::vector<char> cWv = Compile(fdr, "vs_water", "vs_5_0", nullptr), cWp = Compile(fdr, "ps_water", "ps_5_0", nullptr);
    if (cVsPlain.empty() || cVsPlace.empty() || cWv.empty() || cWp.empty()) return 1;
    for (auto& c : cPs) if (c.empty()) return 1;
    for (auto& c : cCs) if (c.empty()) return 1;
    ID3D11VertexShader* vPlain = nullptr;
    ID3D11VertexShader* vPlace = nullptr;
    ID3D11VertexShader* vWater = nullptr;
    ID3D11PixelShader* pWater = nullptr;
    ID3D11PixelShader* ps[6] = {};
    ID3D11ComputeShader* cs[3] = {};
    g_dev->CreateVertexShader(cVsPlain.data(), cVsPlain.size(), nullptr, &vPlain);
    g_dev->CreateVertexShader(cVsPlace.data(), cVsPlace.size(), nullptr, &vPlace);
    g_dev->CreateVertexShader(cWv.data(), cWv.size(), nullptr, &vWater);
    g_dev->CreatePixelShader(cWp.data(), cWp.size(), nullptr, &pWater);
    for (int i = 0; i < 6; ++i) g_dev->CreatePixelShader(cPs[i].data(), cPs[i].size(), nullptr, &ps[i]);
    for (int i = 0; i < 3; ++i) g_dev->CreateComputeShader(cCs[i].data(), cCs[i].size(), nullptr, &cs[i]);

    // ---- the ground field round the camera
    const RDraw* tDepth = nullptr;
    const RDraw* tColour = nullptr;
    for (auto& d : draws)
    {
        if (!tDepth && d.vs == kTerrainDepthVs) tDepth = &d;
        if (!tColour && d.ps == kTerrainNearPs) tColour = &d;
    }
    if (!tDepth || !tColour)
    {
        printf("no terrain draws in the export\n");
        return 1;
    }
    std::vector<char> sceneCb = ReadFile("cb_" + std::to_string(tDepth->eid) + "_VS_2.bin");
    const float* sc = (const float*)sceneCb.data();
    float eyeX = sc[80], eyeZ = sc[82];
    float x0 = (floorf(eyeX / cell) - N / 2) * cell, z0 = (floorf(eyeZ / cell) - N / 2) * cell;
    gp[16] = x0;
    gp[17] = z0;
    gp[18] = N * cell;
    float fc[16] = { x0, z0, cell, (float)N, 0, 0, 0, 0 };   // cField: window, blur (set per pass), then the shared tuning
    memcpy(fc + 8, kGrassFieldTuning, sizeof(kGrassFieldTuning));
    printf("field: %d x %d cells of %.2f m at (%.1f, %.1f), eye (%.1f, %.1f)\n", N, N, cell, x0, z0, eyeX, eyeZ);

    FTex level = MakeFTex(N, DXGI_FORMAT_R32_FLOAT, D3D11_BIND_RENDER_TARGET);
    FTex track = MakeFTex(N, DXGI_FORMAT_R8G8B8A8_UNORM, D3D11_BIND_RENDER_TARGET);
    FTex base = MakeFTex(N, DXGI_FORMAT_R32G32B32A32_FLOAT, D3D11_BIND_UNORDERED_ACCESS);
    FTex tmp = MakeFTex(N, DXGI_FORMAT_R32G32B32A32_FLOAT, D3D11_BIND_UNORDERED_ACCESS);
    FTex nearT = MakeFTex(N, DXGI_FORMAT_R32G32B32A32_FLOAT, D3D11_BIND_UNORDERED_ACCESS);
    FTex farT = MakeFTex(N, DXGI_FORMAT_R32G32B32A32_FLOAT, D3D11_BIND_UNORDERED_ACCESS);
    FTex field = MakeFTex(N, DXGI_FORMAT_R8G8B8A8_UNORM, D3D11_BIND_UNORDERED_ACCESS);
    ID3D11BlendState* maxBlend = MaxBlend();
    ID3D11SamplerState* sPoint = Sampler(D3D11_FILTER_MIN_MAG_MIP_POINT, D3D11_TEXTURE_ADDRESS_WRAP);
    ID3D11SamplerState* sLinearWrap = Sampler(D3D11_FILTER_MIN_MAG_MIP_LINEAR, D3D11_TEXTURE_ADDRESS_WRAP);
    ID3D11SamplerState* sLinearClamp = Sampler(D3D11_FILTER_MIN_MAG_MIP_LINEAR, D3D11_TEXTURE_ADDRESS_CLAMP);
    ID3D11Buffer* fieldCb = MakeBuffer(fc, sizeof(fc), D3D11_BIND_CONSTANT_BUFFER);
    {
        // water levels: Fox's water surfaces from above
        const float none[4] = { -1e4f, -1e4f, -1e4f, -1e4f };
        g_ctx->ClearRenderTargetView(level.rtv, none);
        std::vector<char> tris = ReadFile("water_tris.bin");
        if (!tris.empty())
        {
            ID3D11Buffer* vb = MakeBuffer(tris.data(), tris.size(), D3D11_BIND_VERTEX_BUFFER);
            D3D11_INPUT_ELEMENT_DESC ie = { "POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 0, D3D11_INPUT_PER_VERTEX_DATA, 0 };
            ID3D11InputLayout* il = nullptr;
            g_dev->CreateInputLayout(&ie, 1, cWv.data(), cWv.size(), &il);
            D3D11_RASTERIZER_DESC rd = {};
            rd.FillMode = D3D11_FILL_SOLID;
            rd.CullMode = D3D11_CULL_NONE;
            ID3D11RasterizerState* rs = nullptr;
            g_dev->CreateRasterizerState(&rd, &rs);
            g_ctx->ClearState();
            UINT st = 12, off = 0;
            g_ctx->IASetVertexBuffers(0, 1, &vb, &st, &off);
            g_ctx->IASetInputLayout(il);
            g_ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
            g_ctx->VSSetShader(vWater, nullptr, 0);
            g_ctx->VSSetConstantBuffers(0, 1, &fieldCb);
            g_ctx->PSSetShader(pWater, nullptr, 0);
            g_ctx->RSSetState(rs);
            D3D11_VIEWPORT vp = { 0, 0, (float)N, (float)N, 0, 1 };
            g_ctx->RSSetViewports(1, &vp);
            g_ctx->OMSetBlendState(maxBlend, nullptr, 0xffffffff);
            g_ctx->OMSetRenderTargets(1, &level.rtv, nullptr);
            g_ctx->Draw((UINT)(tris.size() / 12), 0);
            g_ctx->ClearState();
            rs->Release();
            il->Release();
            vb->Release();
            printf("water: %zu triangles\n", tris.size() / 36);
        }
        // tracks: Fox's terrain decals from above (b2 rows 4..7 = the from-above camera, b7 its clip planes moved there)
        const float zero[4] = { 0, 0, 0, 0 };
        g_ctx->ClearRenderTargetView(track.rtv, zero);
        int nDecal = 0;
        for (auto& d : draws)
        {
            if (d.ps != kTerrainDecalPs) continue;
            std::vector<char> c2v = ReadFile("cb_" + std::to_string(d.eid) + "_VS_2.bin");
            std::vector<char> c7v = ReadFile("cb_" + std::to_string(d.eid) + "_VS_7.bin");
            std::vector<float> s2(c2v.size() / 4);
            memcpy(s2.data(), c2v.data(), s2.size() * 4);
            float rows[16], xf[16];
            if (!relief_roadtop_matrices(s2.data(), x0, z0, N * cell, rows, xf)) continue;
            memcpy(s2.data() + 16, rows, sizeof(rows));
            ID3D11Buffer* b2 = MakeBuffer(s2.data(), s2.size() * 4, D3D11_BIND_CONSTANT_BUFFER);
            ID3D11Buffer* b7 = nullptr;
            if (c7v.size() >= 64)
            {
                std::vector<float> pl(c7v.size() / 4);
                memcpy(pl.data(), c7v.data(), pl.size() * 4);
                float o4[16];
                for (int i = 0; i < 4; ++i)
                    for (int r = 0; r < 4; ++r)
                        o4[i * 4 + r] = xf[r * 4 + 0] * pl[i * 4 + 0] + xf[r * 4 + 1] * pl[i * 4 + 1] + xf[r * 4 + 2] * pl[i * 4 + 2] +
                            xf[r * 4 + 3] * pl[i * 4 + 3];
                memcpy(pl.data(), o4, sizeof(o4));
                b7 = MakeBuffer(pl.data(), pl.size() * 4, D3D11_BIND_CONSTANT_BUFFER);
            }
            Over o;
            o.vsCb.push_back({ 2, b2 });
            if (b7) o.vsCb.push_back({ 7, b7 });
            o.nRtv = 1;
            o.rtv = track.rtv;
            o.blend = maxBlend;
            o.w = o.h = N;
            nDecal += DrawOne(d, nullptr, o);
            b2->Release();
            if (b7) b7->Release();
        }
        printf("tracks: %d terrain decals drawn from above\n", nDecal);

        // the field
        auto run = [&](ID3D11ComputeShader* c, ID3D11UnorderedAccessView* u) {
            g_ctx->CSSetShader(c, nullptr, 0);
            g_ctx->CSSetConstantBuffers(0, 1, &fieldCb);
            g_ctx->CSSetUnorderedAccessViews(0, 1, &u, nullptr);
            g_ctx->Dispatch((N + 7) / 8, (N + 7) / 8, 1);
            ID3D11UnorderedAccessView* nu = nullptr;
            g_ctx->CSSetUnorderedAccessViews(0, 1, &nu, nullptr);
        };
        auto setCb = [&](float r, float axis) {
            fc[4] = r;
            fc[5] = axis;
            g_ctx->UpdateSubresource(fieldCb, 0, nullptr, fc, 0, 0);
        };
        auto unbind = [&]() {
            ID3D11ShaderResourceView* z[16] = {};
            g_ctx->CSSetShaderResources(0, 16, z);
        };
        g_ctx->ClearState();
        ID3D11Buffer* obj = Cb("cb_" + std::to_string(tDepth->eid) + "_VS_5.bin");
        ID3D11Buffer* mat = Cb("cb_" + std::to_string(tDepth->eid) + "_VS_4.bin");
        ID3D11Buffer* pmat = Cb("cb_" + std::to_string(tColour->eid) + "_PS_4.bin");
        g_ctx->CSSetConstantBuffers(6, 1, &obj);
        g_ctx->CSSetConstantBuffers(7, 1, &mat);
        g_ctx->CSSetConstantBuffers(4, 1, &pmat);
        ID3D11ShaderResourceView* srv[16] = {};
        for (auto& v : tDepth->srvs) if (v.stage == "VS") srv[v.slot == 0 ? 4 : 5] = TexSrv(v.id, v.fmt);
        for (auto& v : tColour->srvs)
            if (v.stage == "PS" && v.slot >= 6 && v.slot <= 8) srv[v.slot] = TexSrv(v.id, v.fmt);
        srv[9] = level.srv;
        srv[10] = track.srv;
        ID3D11SamplerState* smp[5] = { nullptr, nullptr, sPoint, sLinearWrap, sLinearWrap };
        g_ctx->CSSetSamplers(0, 5, smp);
        g_ctx->CSSetShaderResources(0, 16, srv);
        setCb(0, 0);
        run(cs[0], base.uav);
        unbind();
        for (int pass = 0; pass < 2; ++pass)
        {
            FTex& dst = pass == 0 ? nearT : farT;
            setCb(pass == 0 ? nearR : farR, 0);
            g_ctx->CSSetShaderResources(11, 1, &base.srv);
            run(cs[1], tmp.uav);
            unbind();
            setCb(pass == 0 ? nearR : farR, 1);
            g_ctx->CSSetShaderResources(11, 1, &tmp.srv);
            run(cs[1], dst.uav);
            unbind();
        }
        g_ctx->CSSetShaderResources(0, 16, srv);
        g_ctx->CSSetShaderResources(11, 1, &nearT.srv);
        g_ctx->CSSetShaderResources(12, 1, &farT.srv);
        g_ctx->CSSetShaderResources(13, 1, &base.srv);
        run(cs[2], field.uav);
        unbind();
        g_ctx->ClearState();
        // field statistics
        std::vector<unsigned char> fv = ReadTex(field.t, N, N, 4);
        double sum[4] = {};
        size_t cnt[4] = {};
        for (size_t i = 0; i < (size_t)N * N; ++i)
            for (int k = 0; k < 4; ++k)
            {
                sum[k] += fv[i * 4 + k] / 255.0;
                cnt[k] += fv[i * 4 + k] > 127;
            }
        printf("field: mean wet %.2f harsh %.2f track %.2f water %.2f; cells over half: wet %.1f %%, harsh %.1f %%, track %.1f %%, "
            "water %.1f %%\n", sum[0] / (N * N), sum[1] / (N * N), sum[2] / (N * N), sum[3] / (N * N), 100.0 * cnt[0] / (N * N),
            100.0 * cnt[1] / (N * N), 100.0 * cnt[2] / (N * N), 100.0 * cnt[3] / (N * N));
        WriteRaw(out + "\\field.bin", fv);
        WriteRaw(out + "\\level.bin", ReadTex(level.t, N, N, 4));
        WriteRaw(out + "\\track.bin", ReadTex(track.t, N, N, 4));
        FILE* fi = fopen((out + "\\field.txt").c_str(), "w");
        if (fi)
        {
            fprintf(fi, "%f %f %f %d\n", x0, z0, cell, N);
            fclose(fi);
        }
    }

    // ---- plants (ADR-0065 amendment 2): shaders and the species table (analysis/africa_grass_species.md)
    std::vector<char> cBp = Compile(L"src\\shaders\\custom\\grass_blades.hlsl", "ps_blade", "ps_5_0", nullptr);
    std::vector<char> cBl = Compile(L"src\\shaders\\custom\\grass_blades.hlsl", "vs_blade_list", "vs_5_0", nullptr);
    std::vector<char> cBc = Compile(L"src\\shaders\\custom\\grass_blades.hlsl", "cs_compact", "cs_5_0", nullptr);
    if (cBp.empty() || cBl.empty() || cBc.empty()) return 1;
    ID3D11VertexShader* vBladeList = nullptr;
    ID3D11PixelShader* pBlade = nullptr;
    ID3D11ComputeShader* csCompact = nullptr;
    g_dev->CreateVertexShader(cBl.data(), cBl.size(), nullptr, &vBladeList);
    g_dev->CreatePixelShader(cBp.data(), cBp.size(), nullptr, &pBlade);
    g_dev->CreateComputeShader(cBc.data(), cBc.size(), nullptr, &csCompact);
    UINT segs = (UINT)bl[1];
    UINT perBlade = 6 * (segs - 1) + 3, perClump = (UINT)bl[0] * perBlade;
    const UINT nSpecies = kGrassSpeciesCount;
    const float (*kSpecies)[52] = kGrassSpecies;
    const char* const* kSpeciesName = kGrassSpeciesName;
    ID3D11ShaderResourceView* speciesSrv = nullptr;
    {
        D3D11_BUFFER_DESC bd = {};
        bd.ByteWidth = sizeof(kGrassSpecies);
        bd.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        bd.MiscFlags = D3D11_RESOURCE_MISC_BUFFER_STRUCTURED;
        bd.StructureByteStride = 52 * 4;
        D3D11_SUBRESOURCE_DATA sd = { kGrassSpecies, 0, 0 };
        ID3D11Buffer* sb = nullptr;
        g_dev->CreateBuffer(&bd, &sd, &sb);
        g_dev->CreateShaderResourceView(sb, nullptr, &speciesSrv);
    }
    bl[8] = (float)nSpecies;
    std::map<int, ID3D11Buffer*> bladeCb;         // grass draw -> cBlades (one set for all)
    std::map<int, std::vector<float>> bladeVals;  // grass draw -> the same values
    {
        ID3D11Buffer* cb = MakeBuffer(bl, sizeof(bl), D3D11_BIND_CONSTANT_BUFFER);
        for (auto& d : draws)
        {
            if (d.vs != kGrassVs) continue;
            bladeCb[d.eid] = cb;
            bladeVals[d.eid] = std::vector<float>(bl, bl + 16);
        }
    }
    float gpCard[28];
    memcpy(gpCard, gp, sizeof(gp));
    gpCard[23] = cardsUnder ? 0.0f : bl[6];   // Fox's cards only beyond the plant cutoff, or everywhere as an under-layer
    gp[24] = gp[25] = 0.0f;                     // the near fade is for the cards under our plants only (frame Q has none)
    ID3D11Buffer* gpCardCb = MakeBuffer(gpCard, sizeof(gpCard), D3D11_BIND_CONSTANT_BUFFER);

    // ---- the four frames
    ID3D11Buffer* gpCb = MakeBuffer(gp, sizeof(gp), D3D11_BIND_CONSTANT_BUFFER);
    const int w = 1920, h = 1080;
    Frame fF = MakeFrame(w, h), fP = MakeFrame(w, h), fQ = MakeFrame(w, h), fB = MakeFrame(w, h);
    int nGrass = 0, nTerrain = 0, failed = 0;
    // the near list (ADR-0065: a compute pass picks the copies within blade range, the draw runs only for them): Fox's
    // instance buffer as raw bytes, the list (80 B per copy) and the indirect draw arguments
    ID3D11ShaderResourceView* foxCopies = nullptr;
    ID3D11Buffer* listBuf = nullptr;
    ID3D11ShaderResourceView* listSrv = nullptr;
    ID3D11UnorderedAccessView* listUav = nullptr;
    ID3D11Buffer* argsBuf = nullptr;
    ID3D11UnorderedAccessView* argsUav = nullptr;
    {
        int instId = 0;
        for (auto& d : draws)
            if (d.vs == kGrassVs)
                for (auto& v : d.vbs) if (v.slot == 3) instId = v.id;
        std::vector<char> raw = ReadFile("buf_" + std::to_string(instId) + ".bin");
        D3D11_BUFFER_DESC bd = {};
        bd.ByteWidth = (UINT)(raw.size() & ~size_t(3));
        bd.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        bd.MiscFlags = D3D11_RESOURCE_MISC_BUFFER_ALLOW_RAW_VIEWS;
        D3D11_SUBRESOURCE_DATA sd = { raw.data(), 0, 0 };
        ID3D11Buffer* fb = nullptr;
        g_dev->CreateBuffer(&bd, &sd, &fb);
        D3D11_SHADER_RESOURCE_VIEW_DESC rv = {};
        rv.Format = DXGI_FORMAT_R32_TYPELESS;
        rv.ViewDimension = D3D11_SRV_DIMENSION_BUFFEREX;
        rv.BufferEx.NumElements = bd.ByteWidth / 4;
        rv.BufferEx.Flags = D3D11_BUFFEREX_SRV_FLAG_RAW;
        g_dev->CreateShaderResourceView(fb, &rv, &foxCopies);
        bd = {};
        bd.ByteWidth = 80 * 16384;
        bd.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS;
        bd.MiscFlags = D3D11_RESOURCE_MISC_BUFFER_STRUCTURED;
        bd.StructureByteStride = 80;
        g_dev->CreateBuffer(&bd, nullptr, &listBuf);
        g_dev->CreateShaderResourceView(listBuf, nullptr, &listSrv);
        g_dev->CreateUnorderedAccessView(listBuf, nullptr, &listUav);
        bd = {};
        bd.ByteWidth = 16;
        bd.BindFlags = D3D11_BIND_UNORDERED_ACCESS;
        bd.MiscFlags = D3D11_RESOURCE_MISC_DRAWINDIRECT_ARGS | D3D11_RESOURCE_MISC_BUFFER_ALLOW_RAW_VIEWS;
        g_dev->CreateBuffer(&bd, nullptr, &argsBuf);
        D3D11_UNORDERED_ACCESS_VIEW_DESC uv = {};
        uv.Format = DXGI_FORMAT_R32_TYPELESS;
        uv.ViewDimension = D3D11_UAV_DIMENSION_BUFFER;
        uv.Buffer.NumElements = 4;
        uv.Buffer.Flags = D3D11_BUFFER_UAV_FLAG_RAW;
        g_dev->CreateUnorderedAccessView(argsBuf, &uv, &argsUav);
    }
    // the range table: per Fox grass draw, where its copies are in Fox's instance buffer, its mesh (colour, card height)
    // and its wind (cVSMaterial rows 2..4); one compaction pass then covers every grass draw of the frame
    const RDraw* firstGrass = nullptr;
    const RDraw* lastGrass = nullptr;
    UINT nRanges = 0, nCopies = 0;
    ID3D11ShaderResourceView* rangeSrv = nullptr;
    {
        std::vector<float> table;   // 5 x float4 per range (the uint4 stored as raw bits)
        for (auto& d : draws)
        {
            if (d.vs != kGrassVs) continue;
            if (!firstGrass) firstGrass = &d;
            lastGrass = &d;
            UINT first = 0;
            for (auto& v : d.vbs) if (v.slot == 3) first = (UINT)v.off + (UINT)d.startInst * 64u;
            UINT at[4] = { first, (UINT)d.inst, nCopies, 0 };
            float atf[4];
            memcpy(atf, at, sizeof(at));
            table.insert(table.end(), atf, atf + 4);
            const std::vector<float>& b = bladeVals[d.eid];
            float mesh[4] = { b[8], b[9], b[10], b[3] };
            table.insert(table.end(), mesh, mesh + 4);
            std::vector<char> m4 = ReadFile("cb_" + std::to_string(d.eid) + "_VS_4.bin");
            const float* mf = (const float*)m4.data();
            table.insert(table.end(), mf + 8, mf + 20);   // m_materials[2], [3], [4]
            nCopies += (UINT)d.inst;
            ++nRanges;
        }
        D3D11_BUFFER_DESC bd = {};
        bd.ByteWidth = (UINT)(table.size() * 4);
        bd.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        bd.MiscFlags = D3D11_RESOURCE_MISC_BUFFER_STRUCTURED;
        bd.StructureByteStride = 80;
        D3D11_SUBRESOURCE_DATA sd = { table.data(), 0, 0 };
        ID3D11Buffer* rb = nullptr;
        g_dev->CreateBuffer(&bd, &sd, &rb);
        g_dev->CreateShaderResourceView(rb, nullptr, &rangeSrv);
    }
    if (nCopies > 16384) printf("warning: %u grass copies, the near list holds 16384\n", nCopies);
    ID3D11Buffer* listCb = nullptr;
    {
        UINT c[4] = { nRanges, nCopies, 0, 0 };
        listCb = MakeBuffer(c, sizeof(c), D3D11_BIND_CONSTANT_BUFFER);
    }
    // one compaction pass over every grass copy of the frame (the plugin: once its grass draws are known)
    auto compactAll = [&]() {
        UINT args[4] = { perClump, 0, 0, 0 };
        g_ctx->ClearState();
        g_ctx->UpdateSubresource(argsBuf, 0, nullptr, args, 0, 0);
        ID3D11Buffer* cbs[14] = {};
        cbs[0] = listCb;
        cbs[2] = Cb("cb_" + std::to_string(firstGrass->eid) + "_VS_2.bin");
        cbs[11] = bladeCb[firstGrass->eid];
        cbs[13] = gpCb;
        g_ctx->CSSetConstantBuffers(0, 14, cbs);
        g_ctx->CSSetShaderResources(0, 1, &foxCopies);
        g_ctx->CSSetShaderResources(6, 1, &field.srv);
        g_ctx->CSSetShaderResources(8, 1, &rangeSrv);
        g_ctx->CSSetShaderResources(9, 1, &speciesSrv);
        g_ctx->CSSetSamplers(1, 1, &sLinearClamp);
        ID3D11UnorderedAccessView* u[2] = { listUav, argsUav };
        g_ctx->CSSetUnorderedAccessViews(0, 2, u, nullptr);
        g_ctx->CSSetShader(csCompact, nullptr, 0);
        g_ctx->Dispatch((nCopies + 63) / 64, 1, 1);
        g_ctx->ClearState();
    };
    // the one blade draw of the frame (Fox's states and constants of its last grass draw)
    auto listOver = [&]() {
        Over ob;
        ob.vs = vBladeList; ob.vsCode = &cBl; ob.ps = pBlade;
        ob.vsCb.push_back({ 11, bladeCb[firstGrass->eid] });
        ob.psCb.push_back({ 11, bladeCb[firstGrass->eid] });
        ob.vsCb.push_back({ 13, gpCb });
        ob.psCb.push_back({ 13, gpCb });
        ob.vsSrv.push_back({ 6, field.srv });
        ob.vsSrv.push_back({ 7, listSrv });
        ob.vsSrv.push_back({ 8, rangeSrv });
        ob.vsSrv.push_back({ 9, speciesSrv });
        ob.vsSmp.push_back({ 1, sLinearClamp });
        ob.indirect = argsBuf;
        return ob;
    };
    // at a grass draw: Fox's cards (with the rules) beyond the plant cutoff; frame B draws the cards here and the plants of
    // every grass draw once, through the near list
    auto cardOver = [&](Over& oc) {
        oc.vs = vPlace; oc.vsCode = &cVsPlace; oc.ps = ps[1];
        oc.vsCb.push_back({ 13, gpCardCb });
        oc.psCb.push_back({ 13, gpCardCb });
        oc.vsSrv.push_back({ 6, field.srv });
        oc.vsSmp.push_back({ 1, sLinearClamp });
    };
    for (auto& d : draws)
    {
        bool g = d.vs == kGrassVs;
        bool tn = d.ps == kTerrainNearPs, tf = d.ps == kTerrainFarPs;
        nGrass += g;
        nTerrain += tn || tf;
        Over oF, oP, oQ, oB, oC;
        if (g)
        {
            oP.vs = vPlain; oP.vsCode = &cVsPlain; oP.ps = ps[0];
            oQ.vs = vPlace; oQ.vsCode = &cVsPlace; oQ.ps = ps[1];
            oQ.vsCb.push_back({ 13, gpCb });
            oQ.psCb.push_back({ 13, gpCb });
            oQ.vsSrv.push_back({ 6, field.srv });
            oQ.vsSmp.push_back({ 1, sLinearClamp });
        }
        else if (tn || tf)
        {
            oP.ps = ps[tf ? 3 : 2];
            oQ.ps = ps[tf ? 5 : 4];
            oQ.psCb.push_back({ 12, gpCb });
            oQ.psCb.push_back({ 13, Cb("cb_" + std::to_string(d.eid) + "_VS_5.bin") });
            oQ.psSrv.push_back({ 13, field.srv });
            oQ.psSmp.push_back({ 12, sLinearClamp });
        }
        if (g) cardOver(oB);
        else oB = oQ;
        bool ok = DrawOne(d, &fF, oF);
        ok = DrawOne(d, &fP, oP) && ok;
        ok = DrawOne(d, &fQ, oQ) && ok;
        ok = DrawOne(d, &fB, oB) && ok;
        if (&d == lastGrass)
        {
            compactAll();
            ok = DrawOne(d, &fB, listOver()) && ok;
        }
        if (!ok && failed++ < 10) printf("  draw %d failed (VS %s PS %s)\n", d.eid, d.vs.c_str(), d.ps.c_str());
    }
    printf("replayed: %zu draws (%d grass, %d terrain colour), %d failed\n", draws.size(), nGrass, nTerrain, failed);

    // GPU time of the grass draws alone, drawn again over the finished frames. Each variant is recorded once into a
    // command list (a deferred context, as Fox records its frame) and only its execution is timed, so the emulator's CPU
    // work between draws does not count; early depth rejection differs from the real frame.
    {
        D3D11_QUERY_DESC qd = { D3D11_QUERY_TIMESTAMP_DISJOINT, 0 };
        ID3D11Query* dj = nullptr;
        ID3D11Query* q0 = nullptr;
        ID3D11Query* q1 = nullptr;
        g_dev->CreateQuery(&qd, &dj);
        qd.Query = D3D11_QUERY_TIMESTAMP;
        g_dev->CreateQuery(&qd, &q0);
        g_dev->CreateQuery(&qd, &q1);
        ID3D11DeviceContext* def = nullptr;
        g_dev->CreateDeferredContext(0, &def);
        // mode 0: Fox's cards; 1: Fox's cards beyond the plant cutoff (with the rules); 2: the plants (one compaction + one
        // indirect draw)
        auto record = [&](Frame* f, int mode) {
            ID3D11DeviceContext* imm = g_ctx;
            g_ctx = def;
            if (mode == 2)
            {
                compactAll();
                DrawOne(*lastGrass, f, listOver());
            }
            else
            {
                for (auto& d : draws)
                {
                    if (d.vs != kGrassVs) continue;
                    Over oc, of;
                    if (mode) cardOver(oc);
                    DrawOne(d, f, mode == 0 ? of : oc);
                }
            }
            ID3D11CommandList* cl = nullptr;
            def->FinishCommandList(FALSE, &cl);
            g_ctx = imm;
            return cl;
        };
        auto timeList = [&](ID3D11CommandList* cl) {
            std::vector<double> runs;
            for (int rep = 0; rep < 7; ++rep)
            {
                g_ctx->Begin(dj);
                g_ctx->End(q0);
                g_ctx->ExecuteCommandList(cl, FALSE);
                g_ctx->End(q1);
                g_ctx->End(dj);
                D3D11_QUERY_DATA_TIMESTAMP_DISJOINT dd = {};
                UINT64 t0 = 0, t1 = 0;
                while (g_ctx->GetData(dj, &dd, sizeof(dd), 0) != S_OK) {}
                while (g_ctx->GetData(q0, &t0, sizeof(t0), 0) != S_OK) {}
                while (g_ctx->GetData(q1, &t1, sizeof(t1), 0) != S_OK) {}
                if (!dd.Disjoint) runs.push_back((double)(t1 - t0) / (double)dd.Frequency * 1000.0);
            }
            cl->Release();
            std::sort(runs.begin(), runs.end());
            return runs.empty() ? -1.0 : runs[runs.size() / 2];
        };
        double tFoxCards = timeList(record(&fF, 0));
        double farCards = timeList(record(&fB, 1));
        double lBlades = timeList(record(&fB, 2));
        def->Release();
        q0->Release();
        q1->Release();
        double tFox = tFoxCards, tList = lBlades + farCards;
        printf("  split: plants (one compaction + one draw) %.3f ms, Fox's cards beyond the cutoff with the rules %.3f ms\n",
            lBlades, farCards);
        // copies in the near list (read back the draw arguments after the compaction)
        size_t nearCopies = 0, vFox = 0;
        {
            D3D11_BUFFER_DESC bd = {};
            bd.ByteWidth = 16;
            bd.Usage = D3D11_USAGE_STAGING;
            bd.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
            ID3D11Buffer* st = nullptr;
            g_dev->CreateBuffer(&bd, nullptr, &st);
            for (auto& d : draws)
                if (d.vs == kGrassVs) vFox += (size_t)d.count * d.inst;
            compactAll();
            g_ctx->CopyResource(st, argsBuf);
            D3D11_MAPPED_SUBRESOURCE m = {};
            if (SUCCEEDED(g_ctx->Map(st, 0, D3D11_MAP_READ, 0, &m)))
            {
                nearCopies = ((const UINT*)m.pData)[1];
                g_ctx->Unmap(st, 0);
            }
            st->Release();
            // which species the clumps became
            D3D11_BUFFER_DESC ld = {};
            ld.ByteWidth = 80 * 16384;
            ld.Usage = D3D11_USAGE_STAGING;
            ld.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
            ld.MiscFlags = D3D11_RESOURCE_MISC_BUFFER_STRUCTURED;
            ld.StructureByteStride = 80;
            ID3D11Buffer* ls = nullptr;
            g_dev->CreateBuffer(&ld, nullptr, &ls);
            g_ctx->CopyResource(ls, listBuf);
            std::vector<int> count(nSpecies, 0), under(nSpecies, 0);
            if (SUCCEEDED(g_ctx->Map(ls, 0, D3D11_MAP_READ, 0, &m)))
            {
                const float* lf = (const float*)m.pData;
                for (size_t i = 0; i < nearCopies && i < 16384; ++i)
                {
                    UINT p = (UINT)lf[i * 20 + 19];
                    UINT sp = (p >> 10) & 15u, us = (p >> 14) & 15u;
                    if (sp < nSpecies) ++count[sp];
                    if (((p >> 18) & 1u) && us < nSpecies) ++under[us];
                }
                g_ctx->Unmap(ls, 0);
            }
            ls->Release();
            printf("  species:");
            for (UINT i = 0; i < nSpecies; ++i) if (count[i]) printf(" %s %d", kSpeciesName[i], count[i]);
            printf("; understory companions:");
            for (UINT i = 0; i < nSpecies; ++i) if (under[i]) printf(" %s %d", kSpeciesName[i], under[i]);
            printf("\n");
        }
        printf("grass GPU time (median of 7): Fox's cards %.3f ms; plants + far cards %.3f ms\n", tFox, tList);
        printf("  near list: %zu clumps x %u vertices = %zu plant vertices run (Fox's cards: %zu vertices)\n", nearCopies,
            perClump, nearCopies * perClump, vFox);
        dj->Release();
    }

    std::vector<unsigned char> a = ReadTex(fF.rt[0], w, h, 4), p = ReadTex(fP.rt[0], w, h, 4), q = ReadTex(fQ.rt[0], w, h, 4);
    std::vector<char> ref = ReadFile("ref_after.bin");
    if (ref.size() >= (size_t)w * h * 4)
    {
        size_t diff = 0;
        double sum = 0.0;
        for (size_t i = 0; i < (size_t)w * h; ++i)
        {
            int m = 0;
            for (int k = 0; k < 3; ++k) m = (std::max)(m, abs((int)a[i * 4 + k] - (int)(unsigned char)ref[i * 4 + k]));
            diff += m > 2;
            sum += m;
        }
        printf("replay F vs RenderDoc RT0: %.2f %% of pixels differ by more than 2 / 255, mean %.2f\n", 100.0 * diff / ((size_t)w * h), sum / ((size_t)w * h));
    }
    size_t pd = 0, pd2 = 0, qd = 0;
    int pmax = 0;
    std::vector<unsigned char> mask((size_t)w * h * 4, 0);
    for (size_t i = 0; i < (size_t)w * h; ++i)
    {
        int mp = 0, mq = 0;
        for (int k = 0; k < 4; ++k)
        {
            mp = (std::max)(mp, abs((int)a[i * 4 + k] - (int)p[i * 4 + k]));
            mq = (std::max)(mq, abs((int)a[i * 4 + k] - (int)q[i * 4 + k]));
        }
        pd += mp > 0;
        pd2 += mp > 2;
        pmax = (std::max)(pmax, mp);
        qd += mq > 2;
        unsigned char v = (unsigned char)(std::min)(255, mq * 4);
        mask[i * 4 + 0] = mask[i * 4 + 1] = mask[i * 4 + 2] = v;
    }
    // the terrain port may round differently from Fox's compiled shader (terrain_ps_emu: a few px by 1 / 255)
    bool ok = (pmax <= 2 || pd2 * 1000 <= (size_t)w * h) && failed == 0;
    printf("P (ports, rules off) vs F: %zu px differ (%zu by more than 2 / 255), largest %d / 255  %s\n", pd, pd2, pmax, ok ? "ok" : "FAIL");
    printf("Q (placement on) vs F: %zu px changed (%.2f %% of the frame)\n", qd, 100.0 * qd / ((size_t)w * h));
    WritePpm(out + "\\grass_fox.ppm", a, w, h);
    WritePpm(out + "\\grass_place.ppm", q, w, h);
    WritePpm(out + "\\grass_mask.ppm", mask, w, h);
    WriteRaw(out + "\\fox_rt0.bin", a);
    WriteRaw(out + "\\place_rt0.bin", q);
    WriteRaw(out + "\\fox_rt1.bin", ReadTex(fF.rt[1], w, h, 4));
    WriteRaw(out + "\\place_rt1.bin", ReadTex(fQ.rt[1], w, h, 4));
    WriteRaw(out + "\\fox_rt2.bin", ReadTex(fF.rt[2], w, h, 4));
    WriteRaw(out + "\\place_rt2.bin", ReadTex(fQ.rt[2], w, h, 4));
    WriteRaw(out + "\\fox_depth.bin", ReadTex(fF.depth, w, h, 8));
    WriteRaw(out + "\\place_depth.bin", ReadTex(fQ.depth, w, h, 8));
    std::vector<unsigned char> bb = ReadTex(fB.rt[0], w, h, 4);
    WritePpm(out + "\\grass_blades.ppm", bb, w, h);
    WriteRaw(out + "\\blades_rt0.bin", bb);
    WriteRaw(out + "\\blades_rt1.bin", ReadTex(fB.rt[1], w, h, 4));
    WriteRaw(out + "\\blades_rt2.bin", ReadTex(fB.rt[2], w, h, 4));
    WriteRaw(out + "\\blades_depth.bin", ReadTex(fB.depth, w, h, 8));
    printf("RESULT %s\n", ok ? "PASS" : "FAIL");
    return ok ? 0 : 1;
}
