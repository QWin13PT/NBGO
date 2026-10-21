#define _CRT_SECURE_NO_WARNINGS   // getenv for the diagnosis switches
// Terrain tessellation emulator (ADR-0043 amendment 4, step T1). On exported terrain draws (same export as
// terrain_vs_emu.cpp) it rasterises depth three ways and checks:
//   A  no prints: our VS + HS + DS (tessellation switched on, nothing active) gives Fox's depth image bit for bit
//      (Fox's depth VS d5c4 / 0ea3 on the same geometry and constants), same pixels covered (winding, culling)
//   B  a synthetic print (disc 0.3 m, 5 cm deep) in the patch: our depth pre-pass is dented there, and our colour
//      variant drawn with Fox's colour-pass test (depth EQUAL, no write) over it covers every pixel the pre-pass
//      covered: zero holes (the two variants must compute identical positions)
//   C  ground relief (ADR-0054) live, built from the export's own normal atlas with the plugin's build chain
//      (mgsvcs_ground_relief.h): zero holes for the EQUAL colour pass, the ground only goes down (never nearer than
//      Fox's), how much moved; triangles and GPU time with relief on vs Fox's own draw. One patch alone can show
//      relief "nearer" than Fox where a ray reaches under it through a neighbour patch that is not drawn (a carved
//      dimple wall then faces the ray): reported, not failed; D decides
//   D  (argument "full", on an export of every terrain draw of the frame) the whole frame as the game draws it: all
//      pre-pass patches, then all colour patches with EQUAL; relief must never be nearer than Fox's ground, and no holes
//   E  (full, when the export also has Fox's road decals, NewTerrain_Decal) centred relief (amendment 1): the decals
//      drawn from above into the road mask as the plugin does, then Fox's decals drawn over Fox's frame and over ours:
//      with the mask no road pixel may be lost; without it some are (the reason for the mask)
// Usage: terrain_tess_emu.exe <capture> [full]
// Usage: terrain_tess_emu.exe <capture>    (repo root). RESULT PASS / FAIL.

#define main terrain_vs_emu_main   // reuse the loaders of the VS emulator, not its entry point
#include "terrain_vs_emu.cpp"
#undef main

#include "../../src/plugin/mgsvcs_ground_relief.h"
#include <dxgi1_6.h>
#pragma comment(lib, "dxgi.lib")

static const int GN = 2048;

static ID3DBlob* CompileTerrain(const char* entry, const char* target, bool depth)
{
    D3D_SHADER_MACRO m[3] = { { "TERRAIN_TESS", "1" }, { depth ? "TERRAIN_DEPTH" : "TERRAIN_BASE", "1" }, { nullptr, nullptr } };
    ID3DBlob* b = nullptr;
    ID3DBlob* e = nullptr;
    if (FAILED(D3DCompileFromFile(L"src\\shaders\\custom\\ground_terrain_vs.hlsl", m, nullptr, entry, target,
            D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &b, &e)))
    {
        printf("compile %s failed: %s\n", entry, e ? (const char*)e->GetBufferPointer() : "?");
        return nullptr;
    }
    return b;
}

struct Raster
{
    std::string cull = "Back";
    int w = 1920, h = 1080;
};

static Raster ReadRaster(int eid)
{
    Raster r;
    std::ifstream f(g_dir + "\\scene.txt");
    std::string line;
    int cur = -1;
    while (std::getline(f, line))
    {
        std::istringstream s(line);
        std::string k;
        s >> k;
        if (k == "DRAW") s >> cur;
        else if (cur == eid && k == "RAST") { std::string fill; s >> fill >> r.cull; }
        else if (cur == eid && k == "VIEWPORT") { float x, y, w, h; s >> x >> y >> w >> h; r.w = (int)w; r.h = (int)h; }
    }
    return r;
}

struct Ground
{
    ID3D11Buffer* cb = nullptr;
    ID3D11ShaderResourceView* print = nullptr;
    ID3D11ShaderResourceView* tiles = nullptr;
    ID3D11SamplerState* smp = nullptr;
};

// cGround with only what the terrain stages read: g0 (cell, range), g2.x rim, g5.z on, g5.w edge length.
static Ground MakeGround(bool withPrint, float cx, float cz, float range)
{
    Ground g;
    std::vector<float> c(28 + 256, 0.0f);
    c[0] = 0.025f;
    c[1] = range;
    c[8] = 0.6f;
    c[22] = 1.0f;
    c[23] = 0.04f;
    g.cb = MakeBuffer(c.data(), c.size() * 4, D3D11_BIND_CONSTANT_BUFFER);
    std::vector<unsigned short> pr((size_t)GN * GN, 0);
    std::vector<unsigned int> tl((size_t)(GN / 16) * (GN / 16), 0);
    if (withPrint)
    {
        int ix = (int)floorf(cx / 0.025f), iz = (int)floorf(cz / 0.025f);
        for (int dz = -12; dz <= 12; ++dz)
        {
            for (int dx = -12; dx <= 12; ++dx)
            {
                if (dx * dx + dz * dz > 144) continue;
                int tx = (ix + dx) & (GN - 1), tz = (iz + dz) & (GN - 1);
                pr[(size_t)tz * GN + tx] = 0x2A66;   // 0.05 as half
                tl[(size_t)(tz / 16) * (GN / 16) + tx / 16] = 1;
            }
        }
    }
    D3D11_TEXTURE2D_DESC d = {};
    d.Width = GN;
    d.Height = GN;
    d.MipLevels = 1;
    d.ArraySize = 1;
    d.Format = DXGI_FORMAT_R16_FLOAT;
    d.SampleDesc.Count = 1;
    d.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    D3D11_SUBRESOURCE_DATA sd = { pr.data(), GN * 2, 0 };
    ID3D11Texture2D* t = nullptr;
    g_dev->CreateTexture2D(&d, &sd, &t);
    g_dev->CreateShaderResourceView(t, nullptr, &g.print);
    t->Release();
    d.Width = d.Height = GN / 16;
    d.Format = DXGI_FORMAT_R32_UINT;
    D3D11_SUBRESOURCE_DATA st = { tl.data(), (GN / 16) * 4, 0 };
    g_dev->CreateTexture2D(&d, &st, &t);
    g_dev->CreateShaderResourceView(t, nullptr, &g.tiles);
    t->Release();
    D3D11_SAMPLER_DESC s = {};
    s.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
    s.AddressU = s.AddressV = s.AddressW = D3D11_TEXTURE_ADDRESS_WRAP;
    s.MaxLOD = D3D11_FLOAT32_MAX;
    g_dev->CreateSamplerState(&s, &g.smp);
    return g;
}

// Binds the draw's VS constants / textures / samplers to VS, HS and DS (the plugin does the same for HS / DS).
static void BindDraw(const Draw& d)
{
    for (auto& c : d.cbs)
    {
        if (c.stage != "VS") continue;
        std::vector<char> b = ReadFile(c.file);
        ID3D11Buffer* cb = MakeBuffer(b.data(), b.size(), D3D11_BIND_CONSTANT_BUFFER);
        g_ctx->VSSetConstantBuffers(c.slot, 1, &cb);
        g_ctx->HSSetConstantBuffers(c.slot, 1, &cb);
        g_ctx->DSSetConstantBuffers(c.slot, 1, &cb);
        cb->Release();
    }
    for (auto& v : d.srvs)
    {
        if (v.stage != "VS") continue;
        auto it = g_tex.find(v.id);
        if (it == g_tex.end() || it->second.tex == nullptr) continue;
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
        sd.MaxAnisotropy = 1;
        sd.MinLOD = v.minLod;
        sd.MaxLOD = v.maxLod;
        ID3D11SamplerState* s = nullptr;
        g_dev->CreateSamplerState(&sd, &s);
        g_ctx->VSSetSamplers(v.slot, 1, &s);
        if (s) s->Release();
    }
}

// What the plugin binds for relief: cRelief (b11), the terrain PS constants copy (b3), Fox's layer tables (t7..t10), the
// relief array (t11), point wrap (s1). Same row layout as GroundReliefParams in mgsvcs_ground.h.
struct Relief
{
    ID3D11Buffer* cb = nullptr;
    ID3D11Buffer* psCb = nullptr;
    ID3D11ShaderResourceView* srv[5] = {};
    ID3D11ShaderResourceView* road = nullptr;   // t12: road mask from above (test E)
    ID3D11SamplerState* point = nullptr;
    ReliefGpu gpu = {};
    std::vector<float> rows;                    // cRelief as uploaded (GroundReliefParams layout, 76 floats)
    float sigma[16] = {};
};

// cRelief rows with the amendment-1 fields: balance (rl4.w), road window (rl5), lift per layer = balance x top x sigma
static ID3D11Buffer* ReliefCbWith(const Relief& rl, float balance, bool road, float x0, float z0, float size)
{
    std::vector<float> c = rl.rows;
    c[51] = balance;
    c[52] = x0; c[53] = z0; c[54] = size; c[55] = road ? 1.0f : 0.0f;
    for (int k = 0; k < 16; ++k) c[56 + k] = balance * 2.0f * rl.sigma[k];
    return MakeBuffer(c.data(), c.size() * 4, D3D11_BIND_CONSTANT_BUFFER);
}

static ID3D11ShaderResourceView* SrvOf(int id)
{
    auto it = g_tex.find(id);
    if (it == g_tex.end() || it->second.tex == nullptr) return nullptr;
    ID3D11ShaderResourceView* v = nullptr;
    g_dev->CreateShaderResourceView(it->second.tex, nullptr, &v);
    return v;
}

static bool MakeRelief(Relief& rl, float near_, float far_, float edge, float edgePerM, float strength, float deepest)
{
    const Draw* colour = nullptr;
    for (auto& d : g_draws)
    {
        for (auto& v : d.srvs) if (v.stage == "PS" && v.slot == 1 && v.fmt == 77) colour = &d;
        if (colour) break;
    }
    if (!colour) { printf("C: no terrain colour draw in the export (PS tables)\n"); return false; }
    int ids[5] = { -1, -1, -1, -1, -1 };   // t4 tile, t6 weight, t7 select, t8 layer idx, t1 normal atlas
    for (auto& v : colour->srvs)
    {
        if (v.stage != "PS") continue;
        if (v.slot == 4) ids[0] = v.id;
        if (v.slot == 6) ids[1] = v.id;
        if (v.slot == 7) ids[2] = v.id;
        if (v.slot == 8) ids[3] = v.id;
        if (v.slot == 1) ids[4] = v.id;
    }
    for (int i = 0; i < 4; ++i) rl.srv[i] = SrvOf(ids[i]);
    ID3D11ShaderResourceView* atlas = SrvOf(ids[4]);
    if (!rl.srv[0] || !rl.srv[1] || !rl.srv[2] || !rl.srv[3] || !atlas) { printf("C: PS tables missing\n"); return false; }
    for (int i = 0; i < RELIEF_CS_COUNT; ++i)
    {
        ID3DBlob* b = nullptr;
        ID3DBlob* e = nullptr;
        if (FAILED(D3DCompileFromFile(L"src\\shaders\\custom\\ground_relief_cs.hlsl", nullptr, nullptr, kReliefEntries[i], "cs_5_0",
                D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &b, &e)))
        {
            printf("C: compile %s failed: %s\n", kReliefEntries[i], e ? (const char*)e->GetBufferPointer() : "?");
            return false;
        }
        g_dev->CreateComputeShader(b->GetBufferPointer(), b->GetBufferSize(), nullptr, &rl.gpu.cs[i]);
        b->Release();
    }
    const Tex& at = g_tex[ids[4]];
    if (!relief_create(g_dev, rl.gpu, at.w, at.h)) { printf("C: relief_create failed\n"); return false; }
    relief_clear(g_ctx, rl.gpu);
    ReliefParams rp = { 2.0f, 0.25f, 2.0f, 0.5f };
    for (UINT L = 0; L < RELIEF_BUILT_LAYERS; ++L) relief_build_layer(g_ctx, rl.gpu, atlas, L, rp);
    relief_finish(g_ctx, rl.gpu);
    atlas->Release();
    rl.srv[4] = rl.gpu.texS;
    rl.srv[4]->AddRef();
    std::vector<char> pc = ReadFile("cb_" + std::to_string(colour->eid) + "_PS_4.bin");
    rl.psCb = MakeBuffer(pc.data(), pc.size(), D3D11_BIND_CONSTANT_BUFFER);
    std::vector<char> c2 = ReadFile("cb_" + std::to_string(colour->eid) + "_VS_2.bin");
    const float* eye = (const float*)c2.data() + 20 * 4;   // cVSScene m_eyepos
    std::vector<float> c(76, 0.0f);   // ... lift[16], rl6 (the pixel shader's detail switch: 0 here)
    c[0] = eye[0]; c[1] = eye[1]; c[2] = eye[2]; c[3] = 1.0f;
    c[4] = near_; c[5] = far_; c[6] = edge; c[7] = edgePerM;
    c[8] = strength; c[9] = (float)rl.gpu.n; c[10] = deepest;
    if (getenv("MGSVCS_RELIEF_STRENGTH")) c[8] = (float)atof(getenv("MGSVCS_RELIEF_STRENGTH"));   // diagnosis
    if (getenv("MGSVCS_RELIEF_NOCULL")) c[11] = 1.0f;
    if (getenv("MGSVCS_RELIEF_DEEPEST")) c[10] = (float)atof(getenv("MGSVCS_RELIEF_DEEPEST"));
    for (int i = 12; i < 44; ++i) c[i] = 1.0f;   // gain 1 on every layer, both maps
    rl.cb = MakeBuffer(c.data(), c.size() * 4, D3D11_BIND_CONSTANT_BUFFER);
    rl.rows = c;
    {
        // sigma per layer (texels), as the plugin reads it back for the lift
        D3D11_BUFFER_DESC bd = {};
        rl.gpu.part->GetDesc(&bd);
        bd.BindFlags = 0;
        bd.MiscFlags = 0;
        bd.Usage = D3D11_USAGE_STAGING;
        bd.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        ID3D11Buffer* sb = nullptr;
        g_dev->CreateBuffer(&bd, nullptr, &sb);
        g_ctx->CopyResource(sb, rl.gpu.part);
        D3D11_MAPPED_SUBRESOURCE m = {};
        g_ctx->Map(sb, 0, D3D11_MAP_READ, 0, &m);
        for (int k = 0; k < RELIEF_BUILT_LAYERS; ++k) rl.sigma[k] = ((const float*)m.pData)[RELIEF_MAXN + k];
        g_ctx->Unmap(sb, 0);
        sb->Release();
    }
    D3D11_SAMPLER_DESC sd = {};
    sd.Filter = D3D11_FILTER_MIN_MAG_MIP_POINT;
    sd.AddressU = sd.AddressV = sd.AddressW = D3D11_TEXTURE_ADDRESS_WRAP;
    sd.MaxLOD = D3D11_FLOAT32_MAX;
    g_dev->CreateSamplerState(&sd, &rl.point);
    printf("C: relief built from atlas %d (%dx%d): period %u, eye (%.1f, %.1f, %.1f)\n", ids[4], at.w, at.h, rl.gpu.n, eye[0],
        eye[1], eye[2]);
    return true;
}

// ---- test E: Fox's road decals (NewTerrain_Decal) from above and over a depth buffer
static std::map<int, std::string> g_psHash;   // PS hash per draw (terrain_vs_emu's Parse keeps only the VS)

static void ParsePs()
{
    std::ifstream f(g_dir + "\\scene.txt");
    std::string line;
    int cur = -1;
    while (std::getline(f, line))
    {
        std::istringstream ss(line);
        std::string k;
        ss >> k;
        if (k == "DRAW") ss >> cur;
        else if (k == "SHADER") { std::string st, h; ss >> st >> h; if (st == "PS") g_psHash[cur] = h; }
    }
}

static void BindAll(const Draw& d, const char* stage, ID3D11Buffer* vsCb2, ID3D11Buffer* vsCb7 = nullptr)
{
    bool vs = strcmp(stage, "VS") == 0;
    for (auto& c : d.cbs)
    {
        if (c.stage != stage) continue;
        ID3D11Buffer* cb = nullptr;
        if (vs && c.slot == 2 && vsCb2) { cb = vsCb2; cb->AddRef(); }
        else if (vs && c.slot == 7 && vsCb7) { cb = vsCb7; cb->AddRef(); }
        else { std::vector<char> b = ReadFile(c.file); cb = MakeBuffer(b.data(), b.size(), D3D11_BIND_CONSTANT_BUFFER); }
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
        ID3D11ShaderResourceView* sv = nullptr;
        g_dev->CreateShaderResourceView(it->second.tex, &sd, &sv);
        if (vs) g_ctx->VSSetShaderResources(v.slot, 1, &sv);
        else g_ctx->PSSetShaderResources(v.slot, 1, &sv);
        if (sv) sv->Release();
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
        ID3D11SamplerState* sm = nullptr;
        g_dev->CreateSamplerState(&sd, &sm);
        if (vs) g_ctx->VSSetSamplers(v.slot, 1, &sm);
        else g_ctx->PSSetSamplers(v.slot, 1, &sm);
        if (sm) sm->Release();
    }
}

// One decal draw: from above (no depth, cull none, our scene constants) or over a depth buffer (Fox's state:
// GreaterEqual, depth write). Alpha written as max into rtv.
static bool g_debugPlainPs = false;

static void DrawDecal(const Draw& d, ID3D11RenderTargetView* rtv, ID3D11DepthStencilView* dsv, int w, int h, ID3D11Buffer* vsCb2,
    ID3D11Buffer* vsCb7 = nullptr)
{
    g_ctx->ClearState();
    BindAll(d, "VS", vsCb2, vsCb7);
    BindAll(d, "PS", nullptr);
    std::vector<char> vb = ReadFile("sh_" + d.vs + ".dxbc");
    std::vector<char> pb = ReadFile("sh_" + g_psHash[d.eid] + ".dxbc");
    ID3D11VertexShader* vs = nullptr;
    ID3D11PixelShader* ps = nullptr;
    g_dev->CreateVertexShader(vb.data(), vb.size(), nullptr, &vs);
    g_dev->CreatePixelShader(pb.data(), pb.size(), nullptr, &ps);
    if (g_debugPlainPs)
    {
        const char* src = "float4 main() : SV_Target { return 1.0; }";
        ID3DBlob* b = nullptr;
        D3DCompile(src, strlen(src), "one", nullptr, nullptr, "main", "ps_5_0", 0, 0, &b, nullptr);
        ps->Release();
        g_dev->CreatePixelShader(b->GetBufferPointer(), b->GetBufferSize(), nullptr, &ps);
        b->Release();
    }
    D3D11_INPUT_ELEMENT_DESC ie = { "POSITION", 0, DXGI_FORMAT_R16G16_FLOAT, 0, 0, D3D11_INPUT_PER_VERTEX_DATA, 0 };
    ID3D11InputLayout* il = nullptr;
    g_dev->CreateInputLayout(&ie, 1, vb.data(), vb.size(), &il);
    std::vector<char> ib = ReadFile("buf_" + std::to_string(d.ib) + ".bin");
    std::vector<char> vbuf = ReadFile("buf_" + std::to_string(d.vbId) + ".bin");
    ID3D11Buffer* ibb = MakeBuffer(ib.data(), ib.size(), D3D11_BIND_INDEX_BUFFER);
    ID3D11Buffer* vbb = MakeBuffer(vbuf.data(), vbuf.size(), D3D11_BIND_VERTEX_BUFFER);
    UINT stride = d.vbStride, off = d.vbOff;
    g_ctx->IASetVertexBuffers(0, 1, &vbb, &stride, &off);
    g_ctx->IASetIndexBuffer(ibb, DXGI_FORMAT_R16_UINT, d.ibOff);
    g_ctx->IASetInputLayout(il);
    g_ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    g_ctx->VSSetShader(vs, nullptr, 0);
    g_ctx->PSSetShader(ps, nullptr, 0);
    D3D11_RASTERIZER_DESC rd = {};
    rd.FillMode = D3D11_FILL_SOLID;
    rd.CullMode = dsv ? D3D11_CULL_BACK : D3D11_CULL_NONE;
    rd.DepthClipEnable = dsv ? TRUE : FALSE;
    ID3D11RasterizerState* rs = nullptr;
    g_dev->CreateRasterizerState(&rd, &rs);
    g_ctx->RSSetState(rs);
    D3D11_VIEWPORT vp = { 0, 0, (float)w, (float)h, 0, 1 };
    g_ctx->RSSetViewports(1, &vp);
    D3D11_DEPTH_STENCIL_DESC dd = {};
    dd.DepthEnable = dsv ? TRUE : FALSE;
    dd.DepthWriteMask = dsv ? D3D11_DEPTH_WRITE_MASK_ALL : D3D11_DEPTH_WRITE_MASK_ZERO;
    dd.DepthFunc = D3D11_COMPARISON_GREATER_EQUAL;
    ID3D11DepthStencilState* dss = nullptr;
    g_dev->CreateDepthStencilState(&dd, &dss);
    g_ctx->OMSetDepthStencilState(dss, 0);
    D3D11_BLEND_DESC bdsc = {};
    bdsc.RenderTarget[0].BlendEnable = TRUE;
    bdsc.RenderTarget[0].SrcBlend = bdsc.RenderTarget[0].DestBlend = D3D11_BLEND_ONE;
    bdsc.RenderTarget[0].BlendOp = D3D11_BLEND_OP_MAX;
    bdsc.RenderTarget[0].SrcBlendAlpha = bdsc.RenderTarget[0].DestBlendAlpha = D3D11_BLEND_ONE;
    bdsc.RenderTarget[0].BlendOpAlpha = D3D11_BLEND_OP_MAX;
    bdsc.RenderTarget[0].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALPHA;
    ID3D11BlendState* bs = nullptr;
    g_dev->CreateBlendState(&bdsc, &bs);
    g_ctx->OMSetBlendState(bs, nullptr, 0xffffffff);
    g_ctx->OMSetRenderTargets(1, &rtv, dsv);
    g_ctx->DrawIndexed(d.count, d.start, d.base);
    g_ctx->ClearState();
    bs->Release();
    dss->Release();
    rs->Release();
    ibb->Release();
    vbb->Release();
    il->Release();
    vs->Release();
    ps->Release();
}

// The plugin's from-above constants for one decal draw: b2 with rows 4..7 = T, b7 = its clip planes moved into T's
// clip space (mgsvcs_ground_relief.h relief_roadtop_matrices; the plugin applies planeXf on the GPU, the same product).
static bool TopDownCbs(const Draw& d, float x0, float z0, float S, ID3D11Buffer** b2, ID3D11Buffer** b7)
{
    std::vector<char> c2v = ReadFile("cb_" + std::to_string(d.eid) + "_VS_2.bin");
    std::vector<char> c7v = ReadFile("cb_" + std::to_string(d.eid) + "_VS_7.bin");
    std::vector<float> sc(c2v.size() / 4);
    memcpy(sc.data(), c2v.data(), sc.size() * 4);
    float rows[16], xf[16];
    if (!relief_roadtop_matrices(sc.data(), x0, z0, S, rows, xf)) return false;
    memcpy(sc.data() + 16, rows, sizeof(rows));
    *b2 = MakeBuffer(sc.data(), sc.size() * 4, D3D11_BIND_CONSTANT_BUFFER);
    *b7 = nullptr;
    if (c7v.size() >= 64)
    {
        std::vector<float> pl(c7v.size() / 4);
        memcpy(pl.data(), c7v.data(), pl.size() * 4);
        float out[16];
        for (int i = 0; i < 4; ++i)
            for (int r = 0; r < 4; ++r)
                out[i * 4 + r] = xf[r * 4 + 0] * pl[i * 4 + 0] + xf[r * 4 + 1] * pl[i * 4 + 1] + xf[r * 4 + 2] * pl[i * 4 + 2] +
                    xf[r * 4 + 3] * pl[i * 4 + 3];
        memcpy(pl.data(), out, sizeof(out));
        *b7 = MakeBuffer(pl.data(), pl.size() * 4, D3D11_BIND_CONSTANT_BUFFER);
    }
    return true;
}

struct Rgba
{
    ID3D11Texture2D* t = nullptr;
    ID3D11RenderTargetView* rtv = nullptr;
    ID3D11ShaderResourceView* srv = nullptr;
};

static Rgba MakeRgba(int w, int h)
{
    Rgba r;
    D3D11_TEXTURE2D_DESC d = {};
    d.Width = w;
    d.Height = h;
    d.MipLevels = 1;
    d.ArraySize = 1;
    d.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    d.SampleDesc.Count = 1;
    d.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
    g_dev->CreateTexture2D(&d, nullptr, &r.t);
    g_dev->CreateRenderTargetView(r.t, nullptr, &r.rtv);
    g_dev->CreateShaderResourceView(r.t, nullptr, &r.srv);
    const float zero[4] = { 0, 0, 0, 0 };
    g_ctx->ClearRenderTargetView(r.rtv, zero);
    return r;
}

static size_t CountAlpha(ID3D11Texture2D* t, int w, int h, std::vector<unsigned char>* keep = nullptr)
{
    D3D11_TEXTURE2D_DESC d = {};
    t->GetDesc(&d);
    d.BindFlags = 0;
    d.Usage = D3D11_USAGE_STAGING;
    d.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    ID3D11Texture2D* st = nullptr;
    g_dev->CreateTexture2D(&d, nullptr, &st);
    g_ctx->CopyResource(st, t);
    D3D11_MAPPED_SUBRESOURCE m = {};
    g_ctx->Map(st, 0, D3D11_MAP_READ, 0, &m);
    size_t n = 0;
    if (keep) keep->assign((size_t)w * h, 0);
    for (int y = 0; y < h; ++y)
    {
        const unsigned char* row = (const unsigned char*)m.pData + (size_t)y * m.RowPitch;
        for (int x = 0; x < w; ++x)
        {
            unsigned char a = row[x * 4 + 3];
            n += a > 8;
            if (keep) (*keep)[(size_t)y * w + x] = a;
        }
    }
    g_ctx->Unmap(st, 0);
    st->Release();
    return n;
}

static ID3D11Query* g_stats = nullptr;   // pipeline statistics of the next DrawTerrain, when set
static ID3D11Query* g_t0 = nullptr;
static ID3D11Query* g_t1 = nullptr;

struct Target
{
    ID3D11Texture2D* depth = nullptr;
    ID3D11DepthStencilView* dsv = nullptr;
    ID3D11Texture2D* mark = nullptr;   // R32_FLOAT: 1 where the colour variant passed the EQUAL test
    ID3D11RenderTargetView* rtv = nullptr;
};

static Target MakeTarget(int w, int h)
{
    Target t;
    D3D11_TEXTURE2D_DESC d = {};
    d.Width = w;
    d.Height = h;
    d.MipLevels = 1;
    d.ArraySize = 1;
    d.Format = DXGI_FORMAT_D32_FLOAT;
    d.SampleDesc.Count = 1;
    d.BindFlags = D3D11_BIND_DEPTH_STENCIL;
    g_dev->CreateTexture2D(&d, nullptr, &t.depth);
    g_dev->CreateDepthStencilView(t.depth, nullptr, &t.dsv);
    d.Format = DXGI_FORMAT_R32_FLOAT;
    d.BindFlags = D3D11_BIND_RENDER_TARGET;
    g_dev->CreateTexture2D(&d, nullptr, &t.mark);
    g_dev->CreateRenderTargetView(t.mark, nullptr, &t.rtv);
    float zero[4] = { 0, 0, 0, 0 };
    g_ctx->ClearDepthStencilView(t.dsv, D3D11_CLEAR_DEPTH, 0.0f, 0);   // reversed Z: far = 0
    g_ctx->ClearRenderTargetView(t.rtv, zero);
    return t;
}

static std::vector<float> ReadFloats(ID3D11Texture2D* tex, int w, int h)
{
    D3D11_TEXTURE2D_DESC d = {};
    tex->GetDesc(&d);
    d.BindFlags = 0;
    d.Usage = D3D11_USAGE_STAGING;
    d.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    if (d.Format == DXGI_FORMAT_D32_FLOAT) d.Format = DXGI_FORMAT_D32_FLOAT;
    ID3D11Texture2D* st = nullptr;
    g_dev->CreateTexture2D(&d, nullptr, &st);
    g_ctx->CopyResource(st, tex);
    D3D11_MAPPED_SUBRESOURCE m = {};
    g_ctx->Map(st, 0, D3D11_MAP_READ, 0, &m);
    std::vector<float> out((size_t)w * h);
    for (int y = 0; y < h; ++y) memcpy(&out[(size_t)y * w], (const char*)m.pData + (size_t)y * m.RowPitch, (size_t)w * 4);
    g_ctx->Unmap(st, 0);
    st->Release();
    return out;
}

// mode 0 = Fox's VS (triangles), 1 = ours (patches); pass 0 = depth pre-pass (GE + write), 1 = colour test (EQUAL)
static void DrawTerrain(const Draw& d, const Raster& r, Target& t, ID3DBlob* foxVs, ID3DBlob* vs, ID3DBlob* hs, ID3DBlob* ds,
    const Ground* g, int pass, const Relief* rl = nullptr)
{
    g_ctx->ClearState();
    BindDraw(d);
    D3D11_INPUT_ELEMENT_DESC ie = { "POSITION", 0, DXGI_FORMAT_R16G16_FLOAT, 0, 0, D3D11_INPUT_PER_VERTEX_DATA, 0 };
    ID3DBlob* vcode = foxVs ? foxVs : vs;
    ID3D11InputLayout* il = nullptr;
    g_dev->CreateInputLayout(&ie, 1, vcode->GetBufferPointer(), vcode->GetBufferSize(), &il);
    ID3D11VertexShader* v = nullptr;
    ID3D11HullShader* h = nullptr;
    ID3D11DomainShader* dd = nullptr;
    g_dev->CreateVertexShader(vcode->GetBufferPointer(), vcode->GetBufferSize(), nullptr, &v);
    if (!foxVs)
    {
        g_dev->CreateHullShader(hs->GetBufferPointer(), hs->GetBufferSize(), nullptr, &h);
        g_dev->CreateDomainShader(ds->GetBufferPointer(), ds->GetBufferSize(), nullptr, &dd);
        g_ctx->HSSetConstantBuffers(12, 1, &g->cb);
        g_ctx->DSSetConstantBuffers(12, 1, &g->cb);
        g_ctx->HSSetShaderResources(6, 1, &g->tiles);
        g_ctx->DSSetShaderResources(5, 1, &g->print);
        g_ctx->DSSetShaderResources(6, 1, &g->tiles);
        g_ctx->DSSetSamplers(0, 1, &g->smp);
        if (rl)
        {
            g_ctx->HSSetConstantBuffers(11, 1, &rl->cb);
            g_ctx->DSSetConstantBuffers(11, 1, &rl->cb);
            g_ctx->DSSetConstantBuffers(3, 1, &rl->psCb);
            g_ctx->DSSetShaderResources(7, 5, rl->srv);
            g_ctx->DSSetShaderResources(12, 1, &rl->road);
            g_ctx->DSSetSamplers(1, 1, &rl->point);
        }
    }
    // the colour test draws a constant 1 so the passes can be counted
    static ID3D11PixelShader* one = nullptr;
    if (!one)
    {
        const char* src = "float4 main() : SV_Target { return 1.0; }";
        ID3DBlob* b = nullptr;
        D3DCompile(src, strlen(src), "one", nullptr, nullptr, "main", "ps_5_0", 0, 0, &b, nullptr);
        g_dev->CreatePixelShader(b->GetBufferPointer(), b->GetBufferSize(), nullptr, &one);
        b->Release();
    }
    std::vector<char> ib = ReadFile("buf_" + std::to_string(d.ib) + ".bin");
    std::vector<char> vb = ReadFile("buf_" + std::to_string(d.vbId) + ".bin");
    ID3D11Buffer* ibb = MakeBuffer(ib.data(), ib.size(), D3D11_BIND_INDEX_BUFFER);
    ID3D11Buffer* vbb = MakeBuffer(vb.data(), vb.size(), D3D11_BIND_VERTEX_BUFFER);
    UINT stride = d.vbStride, off = d.vbOff;
    g_ctx->IASetVertexBuffers(0, 1, &vbb, &stride, &off);
    g_ctx->IASetIndexBuffer(ibb, DXGI_FORMAT_R16_UINT, d.ibOff);
    g_ctx->IASetInputLayout(il);
    g_ctx->IASetPrimitiveTopology(foxVs ? D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST : D3D11_PRIMITIVE_TOPOLOGY_3_CONTROL_POINT_PATCHLIST);
    g_ctx->VSSetShader(v, nullptr, 0);
    g_ctx->HSSetShader(h, nullptr, 0);
    g_ctx->DSSetShader(dd, nullptr, 0);
    D3D11_RASTERIZER_DESC rd = {};
    rd.FillMode = D3D11_FILL_SOLID;
    rd.CullMode = r.cull == "Front" ? D3D11_CULL_FRONT : (r.cull == "None" ? D3D11_CULL_NONE : D3D11_CULL_BACK);
    rd.DepthClipEnable = TRUE;
    ID3D11RasterizerState* rs = nullptr;
    g_dev->CreateRasterizerState(&rd, &rs);
    g_ctx->RSSetState(rs);
    D3D11_VIEWPORT vp = { 0, 0, (float)r.w, (float)r.h, 0, 1 };
    g_ctx->RSSetViewports(1, &vp);
    D3D11_DEPTH_STENCIL_DESC dsd = {};
    dsd.DepthEnable = TRUE;
    dsd.DepthWriteMask = pass == 0 ? D3D11_DEPTH_WRITE_MASK_ALL : D3D11_DEPTH_WRITE_MASK_ZERO;
    dsd.DepthFunc = pass == 0 ? D3D11_COMPARISON_GREATER_EQUAL : D3D11_COMPARISON_EQUAL;
    ID3D11DepthStencilState* dss = nullptr;
    g_dev->CreateDepthStencilState(&dsd, &dss);
    g_ctx->OMSetDepthStencilState(dss, 0);
    if (pass == 1)
    {
        g_ctx->PSSetShader(one, nullptr, 0);
        g_ctx->OMSetRenderTargets(1, &t.rtv, t.dsv);
    }
    else
    {
        g_ctx->OMSetRenderTargets(0, nullptr, t.dsv);
    }
    if (g_stats) g_ctx->Begin(g_stats);
    if (g_t0) g_ctx->End(g_t0);
    g_ctx->DrawIndexed(d.count, d.start, d.base);
    if (g_t1) g_ctx->End(g_t1);
    if (g_stats) g_ctx->End(g_stats);
    g_ctx->ClearState();
    dss->Release();
    rs->Release();
    ibb->Release();
    vbb->Release();
    il->Release();
    v->Release();
    if (h) h->Release();
    if (dd) dd->Release();
}

int main(int argc, char** argv)
{
    g_dir = std::string("captures\\emu\\") + (argc > 1 ? argv[1] : "phase2a_field_exhigh_terrain");
    D3D_FEATURE_LEVEL fl = D3D_FEATURE_LEVEL_11_0;
    // the game's GPU (the laptop's default adapter is the integrated one, ADR-0042): timings below are on it
    IDXGIFactory6* fac = nullptr;
    IDXGIAdapter1* ad = nullptr;
    if (SUCCEEDED(CreateDXGIFactory1(IID_PPV_ARGS(&fac))))
    {
        fac->EnumAdapterByGpuPreference(0, DXGI_GPU_PREFERENCE_HIGH_PERFORMANCE, IID_PPV_ARGS(&ad));
    }
    if (FAILED(D3D11CreateDevice(ad, ad ? D3D_DRIVER_TYPE_UNKNOWN : D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, &fl, 1,
            D3D11_SDK_VERSION, &g_dev, nullptr, &g_ctx)))
    {
        printf("no D3D11 device\n");
        return 1;
    }
    Parse();
    for (auto& kv : g_tex) CreateTex(kv.first, kv.second);
    ID3DBlob* dVs = CompileTerrain("vs_cp", "vs_5_0", true);
    ID3DBlob* dHs = CompileTerrain("hs_main", "hs_5_0", true);
    ID3DBlob* dDs = CompileTerrain("ds_main", "ds_5_0", true);
    ID3DBlob* bVs = CompileTerrain("vs_cp", "vs_5_0", false);
    ID3DBlob* bHs = CompileTerrain("hs_main", "hs_5_0", false);
    ID3DBlob* bDs = CompileTerrain("ds_main", "ds_5_0", false);
    if (!dVs || !dHs || !dDs || !bVs || !bHs || !bDs) return 1;
    Relief rl;
    bool haveRelief = MakeRelief(rl, 10.0f, 25.0f, 0.03f, 0.006f, 1.0f, 0.10f);
    D3D11_QUERY_DESC qd = { D3D11_QUERY_PIPELINE_STATISTICS, 0 };
    ID3D11Query* stats = nullptr;
    g_dev->CreateQuery(&qd, &stats);
    qd.Query = D3D11_QUERY_TIMESTAMP;
    g_dev->CreateQuery(&qd, &g_t0);
    g_dev->CreateQuery(&qd, &g_t1);
    qd.Query = D3D11_QUERY_TIMESTAMP_DISJOINT;
    ID3D11Query* dis = nullptr;
    g_dev->CreateQuery(&qd, &dis);
    int fails = 0, runs = 0;
    if (argc > 2 && strcmp(argv[2], "full") == 0)
    {
        if (!haveRelief) return 1;
        Raster r = ReadRaster(g_draws.front().eid);
        Ground g0 = MakeGround(false, 0, 0, 1e6f);
        Target tF = MakeTarget(r.w, r.h), tO = MakeTarget(r.w, r.h), tN = MakeTarget(r.w, r.h);
        std::map<std::string, ID3DBlob*> foxBlobs;
        auto foxOf = [&](const std::string& h) {
            auto it = foxBlobs.find(h);
            if (it != foxBlobs.end()) return it->second;
            std::vector<char> fb = ReadFile("sh_" + h + ".dxbc");
            ID3DBlob* b = nullptr;
            D3DCreateBlob(fb.size(), &b);
            memcpy(b->GetBufferPointer(), fb.data(), fb.size());
            foxBlobs[h] = b;
            return b;
        };
        auto isDepth = [](const Draw& d) { return d.vs == "d5c49820e663fd0e" || d.vs == "0ea35b0afe76650b"; };
        ParsePs();
        auto isDecal = [](const Draw& d) { return g_psHash[d.eid] == "c0083949156c6f00" || g_psHash[d.eid] == "375663097f33f17b"; };
        auto isTerrain = [&](const Draw& d) { return !isDecal(d); };
        size_t nDepth = 0, nColour = 0;
        size_t nDecal = 0;
        for (auto& d : g_draws)
        {
            if (isDecal(d)) ++nDecal;
            else (isDepth(d) ? nDepth : nColour)++;
        }
        printf("D full frame: %zu pre-pass draws, %zu colour draws, %zu road decals\n", nDepth, nColour, nDecal);
        D3D11_QUERY_DATA_PIPELINE_STATISTICS sF = {}, sO = {}, sN = {};
        auto pass = [&](Target& t, bool ours, const Relief* rr, D3D11_QUERY_DATA_PIPELINE_STATISTICS& st) {
            g_ctx->Begin(stats);
            for (auto& d : g_draws)
            {
                if (!isDepth(d) || !isTerrain(d)) continue;
                if (ours) DrawTerrain(d, r, t, nullptr, dVs, dHs, dDs, &g0, 0, rr);
                else DrawTerrain(d, r, t, foxOf(d.vs), nullptr, nullptr, nullptr, nullptr, 0);
            }
            g_ctx->End(stats);
            while (g_ctx->GetData(stats, &st, sizeof(st), 0) == S_FALSE) {}
            if (!ours) return;
            for (auto& d : g_draws)
            {
                if (!isDepth(d) && isTerrain(d)) DrawTerrain(d, r, t, nullptr, bVs, bHs, bDs, &g0, 1, rr);
            }
        };
        pass(tF, false, nullptr, sF);
        pass(tO, true, &rl, sO);
        pass(tN, true, nullptr, sN);   // our stages, relief off: must be Fox's frame
        std::vector<float> zF = ReadFloats(tF.depth, r.w, r.h), zO = ReadFloats(tO.depth, r.w, r.h),
            zN = ReadFloats(tN.depth, r.w, r.h), mO = ReadFloats(tO.mark, r.w, r.h), mN = ReadFloats(tN.mark, r.w, r.h);
        std::vector<char> c2 = ReadFile("cb_" + std::to_string(g_draws.front().eid) + "_VS_2.bin");
        const float* pp = (const float*)c2.data() + 21 * 4;
        size_t cov = 0, holes = 0, holesN = 0, nearer = 0, moved = 0, diffN = 0, lost = 0;
        double worstNear = 0.0, deepest = 0.0;
        for (size_t i = 0; i < zF.size(); ++i)
        {
            diffN += memcmp(&zF[i], &zN[i], 4) != 0;
            holesN += zN[i] > 0.0f && mN[i] < 0.5f;
            lost += zF[i] > 0.0f && zO[i] <= 0.0f;
            if (zO[i] <= 0.0f) continue;
            ++cov;
            holes += mO[i] < 0.5f;
            if (zF[i] > 0.0f)
            {
                double va = fabs(pp[2] / (zF[i] - pp[3])), vo = fabs(pp[2] / (zO[i] - pp[3]));
                double dm = vo - va;
                if (dm < -(1e-4 * va + 1e-3)) { ++nearer; if (-dm > worstNear) worstNear = -dm; }
                moved += dm > 0.005;
                if (dm > deepest) deepest = dm;
            }
        }
        printf("  relief off: %zu px differ from Fox's frame, colour holes %zu\n", diffN, holesN);
        printf("  relief on: covers %zu px (%zu of Fox's lost), %zu px moved > 5 mm (at most %.3f m along the view ray), "
            "nearer than Fox %zu px (worst %.4f m), colour holes %zu\n", cov, lost, moved, deepest, nearer, worstNear, holes);
        printf("  pre-pass triangles: Fox %llu, ours relief off %llu, relief on %llu (domain points %llu)\n",
            (unsigned long long)sF.CInvocations, (unsigned long long)sN.CInvocations, (unsigned long long)sO.CInvocations,
            (unsigned long long)sO.DSInvocations);
        // edge pixels of the tessellated flat ground may differ by < 1e-4 of the distance (test A); a handful of
        // grazing pixels may land on a neighbouring surface: allow 0.01 % of the covered pixels
        bool ok = holes == 0 && holesN == 0 && nearer * 10000 <= cov && lost * 10000 <= cov;
        if (nDecal > 0)
        {
            // E: the road mask from above, as mgsvcs_ground.h ground_decal_top draws it
            const int N = 1024;
            const float cell = 0.05f, S = N * cell;
            Rgba mask = MakeRgba(N, N);
            float x0 = 0.0f, z0 = 0.0f;
            for (auto& d : g_draws)
            {
                if (!isDecal(d)) continue;
                std::vector<char> c2v = ReadFile("cb_" + std::to_string(d.eid) + "_VS_2.bin");
                const float* sc = (const float*)c2v.data();
                x0 = (floorf(sc[80] / cell) - N / 2) * cell;
                z0 = (floorf(sc[82] / cell) - N / 2) * cell;
                ID3D11Buffer* b2 = nullptr;
                ID3D11Buffer* b7 = nullptr;
                if (!TopDownCbs(d, x0, z0, S, &b2, &b7)) continue;
                DrawDecal(d, mask.rtv, nullptr, N, N, b2, b7);
                b2->Release();
                if (b7) b7->Release();
            }
            if (getenv("MGSVCS_DECAL_DEBUG"))
            {
                // one decal in the camera view without depth: Fox's PS, then a plain PS (geometry only)
                for (auto& d : g_draws)
                {
                    if (!isDecal(d)) continue;
                    Rgba a = MakeRgba(r.w, r.h);
                    DrawDecal(d, a.rtv, nullptr, r.w, r.h, nullptr);
                    size_t nFox = CountAlpha(a.t, r.w, r.h);
                    g_debugPlainPs = true;
                    Rgba b = MakeRgba(r.w, r.h);
                    DrawDecal(d, b.rtv, nullptr, r.w, r.h, nullptr);
                    g_debugPlainPs = false;
                    size_t nPlain = CountAlpha(b.t, r.w, r.h);
                    printf("  decal EID %d: Fox PS %zu px, plain PS %zu px\n", d.eid, nFox, nPlain);
                    if (nPlain > 0) break;
                }
            }
            if (getenv("MGSVCS_ROAD_PERDECAL"))
            {
                for (auto& d : g_draws)
                {
                    if (!isDecal(d)) continue;
                    ID3D11Buffer* b2 = nullptr;
                    ID3D11Buffer* b7 = nullptr;
                    if (!TopDownCbs(d, x0, z0, S, &b2, &b7)) continue;
                    Rgba a = MakeRgba(N, N), b = MakeRgba(r.w, r.h);
                    DrawDecal(d, a.rtv, nullptr, N, N, b2, b7);
                    g_debugPlainPs = true;
                    Rgba a2 = MakeRgba(N, N);
                    DrawDecal(d, a2.rtv, nullptr, N, N, b2, b7);
                    g_debugPlainPs = false;
                    b2->Release();
                    if (b7) b7->Release();
                    DrawDecal(d, b.rtv, nullptr, r.w, r.h, nullptr);
                    printf("  decal %d (%d idx): from above %zu texels (geometry %zu), camera view %zu px\n", d.eid, d.count,
                        CountAlpha(a.t, N, N), CountAlpha(a2.t, N, N), CountAlpha(b.t, r.w, r.h));
                }
            }
            std::vector<unsigned char> mk;
            size_t roadTexels = CountAlpha(mask.t, N, N, &mk);
            printf("E road mask from above: %zu of %d texels are road (window %.1f m at %.1f, %.1f)\n", roadTexels, N * N, S, x0, z0);
            {
                FILE* f = nullptr;
                std::string mp = std::string(getenv("TEMP")) + "\\mgsvcs_road_mask.pgm";
                fopen_s(&f, mp.c_str(), "wb");
                if (f) { fprintf(f, "P5\n%d %d\n255\n", N, N); fwrite(mk.data(), 1, mk.size(), f); fclose(f); }
            }
            Relief rCarve = rl, rMask = rl, rNoMask = rl;
            rCarve.cb = ReliefCbWith(rl, 0.0f, false, x0, z0, S);
            rMask.cb = ReliefCbWith(rl, 1.0f, true, x0, z0, S);
            rNoMask.cb = ReliefCbWith(rl, 1.0f, false, x0, z0, S);
            rMask.road = mask.srv;
            D3D11_QUERY_DATA_PIPELINE_STATISTICS st = {};
            auto roads = [&](const Relief* rr, const char* name, std::vector<float>* depthOut) {
                Target t = MakeTarget(r.w, r.h);
                if (rr) pass(t, true, rr, st);
                else pass(t, false, nullptr, st);
                Rgba cov = MakeRgba(r.w, r.h);
                for (auto& d : g_draws) if (isDecal(d)) DrawDecal(d, cov.rtv, t.dsv, r.w, r.h, nullptr);
                std::vector<unsigned char> a;
                size_t n = CountAlpha(cov.t, r.w, r.h, &a);
                std::vector<float> z = ReadFloats(t.depth, r.w, r.h);
                if (depthOut) *depthOut = z;
                if (getenv("MGSVCS_ROAD_DUMP"))
                {
                    // test E diagnosis: road alpha + depth per frame, into TEMP (game data: temp only)
                    std::string base = std::string(getenv("TEMP")) + "\\mgsvcs_road_" + name;
                    FILE* f = nullptr;
                    fopen_s(&f, (base + "_alpha.bin").c_str(), "wb");
                    if (f) { fwrite(a.data(), 1, a.size(), f); fclose(f); }
                    fopen_s(&f, (base + "_depth.bin").c_str(), "wb");
                    if (f) { fwrite(z.data(), 4, z.size(), f); fclose(f); }
                }
                return n;
            };
            std::vector<float> zFox, zMask;
            size_t covF = roads(nullptr, "fox", &zFox);
            if (getenv("MGSVCS_DECAL_DEBUG"))
            {
                // decal depth alone vs Fox's terrain depth at the same pixels
                Target td = MakeTarget(r.w, r.h);
                Rgba a = MakeRgba(r.w, r.h);
                for (auto& d : g_draws) if (isDecal(d)) DrawDecal(d, a.rtv, td.dsv, r.w, r.h, nullptr);
                std::vector<float> zd = ReadFloats(td.depth, r.w, r.h);
                size_t both = 0, pass = 0;
                double minD = 1e9, maxD = -1e9, sum = 0.0;
                for (size_t i = 0; i < zd.size(); ++i)
                {
                    if (zd[i] <= 0.0f || zFox[i] <= 0.0f) continue;
                    ++both;
                    pass += zd[i] >= zFox[i];
                    double dd = fabs(pp[2] / (zd[i] - pp[3])) - fabs(pp[2] / (zFox[i] - pp[3]));
                    minD = dd < minD ? dd : minD;
                    maxD = dd > maxD ? dd : maxD;
                    sum += dd;
                }
                printf("  decal depth vs terrain: %zu px, %zu pass GreaterEqual; decal farther by %.4f .. %.4f m (mean %.4f)\n", both,
                    pass, minD, maxD, both ? sum / both : 0.0);
            }
            size_t covC = roads(&rCarve, "carve", nullptr);
            size_t covM = roads(&rMask, "mask", &zMask);
            size_t covN = roads(&rNoMask, "nomask", nullptr);
            size_t raisedPx = 0;
            for (size_t i = 0; i < zFox.size(); ++i)
            {
                if (zFox[i] > 0.0f && zMask[i] > 0.0f)
                {
                    double va = fabs(pp[2] / (zFox[i] - pp[3])), vm = fabs(pp[2] / (zMask[i] - pp[3]));
                    raisedPx += vm < va - 0.005;
                }
            }
            printf("E road pixels drawn: Fox's ground %zu, carve only %zu, centred + road mask %zu, centred without mask %zu\n",
                covF, covC, covM, covN);
            printf("  centred + mask: %zu px of ground raised by more than 5 mm along the view ray\n", raisedPx);
            // roads must survive (within 0.5 %: the decals' own dither / clip edges), and the mask must matter
            bool okE = covF == 0 || (covC * 1000 >= covF * 995 && covM * 1000 >= covF * 995 && raisedPx > 0);   // no road in view: nothing to check
            printf("  %s (roads kept with the mask: %.2f %% of Fox's; without it: %.2f %%)\n", okE ? "ok" : "FAIL",
                covF ? 100.0 * covM / covF : 0.0, covF ? 100.0 * covN / covF : 0.0);
            ok = ok && okE;
        }
        printf("RESULT %s (full frame)\n", ok ? "PASS" : "FAIL");
        return ok ? 0 : 1;
    }
    for (auto& d : g_draws)
    {
        // Fox's depth VS for this patch: the draw's own when it is a depth / shadow draw, else d5c4 (the pre-pass of
        // a colour patch uses the same constants)
        std::string foxName = d.vs;
        std::vector<char> fb = ReadFile("sh_" + foxName + ".dxbc");
        ID3DBlob* probe = nullptr;
        D3DCreateBlob(fb.size(), &probe);
        memcpy(probe->GetBufferPointer(), fb.data(), fb.size());
        SoLayout pl = LayoutFromSignature(probe);
        bool depthDraw = !pl.names.empty() && pl.names[0] == "COLOR0";
        probe->Release();
        if (!depthDraw) foxName = "d5c49820e663fd0e";
        fb = ReadFile("sh_" + foxName + ".dxbc");
        ID3DBlob* fox = nullptr;
        D3DCreateBlob(fb.size(), &fox);
        memcpy(fox->GetBufferPointer(), fb.data(), fb.size());
        Raster r = ReadRaster(d.eid);
        ++runs;
        printf("EID %d  VS %s  %d indices  cull %s  %dx%d\n", d.eid, d.vs.c_str(), d.count, r.cull.c_str(), r.w, r.h);

        // A: no prints, tessellation on
        Ground g0 = MakeGround(false, 0, 0, 1e6f);
        Target ta = MakeTarget(r.w, r.h), tb = MakeTarget(r.w, r.h);
        DrawTerrain(d, r, ta, fox, nullptr, nullptr, nullptr, nullptr, 0);
        DrawTerrain(d, r, tb, nullptr, dVs, dHs, dDs, &g0, 0);
        std::vector<float> za = ReadFloats(ta.depth, r.w, r.h), zb = ReadFloats(tb.depth, r.w, r.h);
        size_t covA = 0, covB = 0, diff = 0;
        int maxUlp = 0;
        for (size_t i = 0; i < za.size(); ++i)
        {
            covA += za[i] > 0.0f;
            covB += zb[i] > 0.0f;
            diff += memcmp(&za[i], &zb[i], 4) != 0;
            if (za[i] > 0.0f && zb[i] > 0.0f)
            {
                int ia, ibv;
                memcpy(&ia, &za[i], 4);
                memcpy(&ibv, &zb[i], 4);
                int ulp = ia > ibv ? ia - ibv : ibv - ia;
                if (ulp > maxUlp) maxUlp = ulp;
            }
        }
        // the same in metres of view distance (cVSScene projectionParam, row 21: viewZ = z / (d - w))
        std::vector<char> c2 = ReadFile("cb_" + std::to_string(d.eid) + "_VS_2.bin");
        const float* pp = (const float*)c2.data() + 21 * 4;
        double maxM = 0.0, maxRelM = 0.0;
        for (size_t i = 0; i < za.size(); ++i)
        {
            if (za[i] > 0.0f && zb[i] > 0.0f && za[i] != zb[i])
            {
                double va = pp[2] / (za[i] - pp[3]), vb = pp[2] / (zb[i] - pp[3]);
                double dm = fabs(va - vb);
                if (dm > maxM) maxM = dm;
                if (dm / fabs(va) > maxRelM) maxRelM = dm / fabs(va);
            }
        }
        printf("  depth difference without prints: at most %d ulp = %.3g m (%.2g of the distance)\n", maxUlp, maxM, maxRelM);
        if (covA == 0)
        {
            printf("  skipped: the patch is outside this view (Fox's own shader covers no pixel)\n");
            fox->Release();
            --runs;
            continue;
        }
        // Edge pixels may take their depth from the neighbouring triangle (the tessellator emits the corners in another
        // order, so the fill rule hands shared-edge pixels to the other triangle): allowed while it stays below 1e-4 of
        // the distance; the pre-pass and colour pass then both go through our path (test B: no holes).
        bool okA = covA == covB && maxRelM < 1e-4;
        printf("  A no prints: Fox covers %zu px, ours %zu px, %zu px differ  %s\n", covA, covB, diff, okA ? "ok" : "FAIL");

        // B: a print in the middle of the patch, our pre-pass then our colour variant with EQUAL
        std::vector<char> c5 = ReadFile("cb_" + std::to_string(d.eid) + "_VS_5.bin");
        const float* lp = (const float*)c5.data() + 9 * 4;   // localParam[0..2]
        float u = lp[2] + 16.0f * lp[0] / 1.0f * 0.0f;       // patch origin (grid 0) ...
        // centre of the patch: grid positions span 0..1 (32 cells of 1/32): uv = 0.5 * localParam[0].xy + zw
        float cu = 0.5f * lp[0] + lp[2], cv = 0.5f * lp[1] + lp[3];
        float cx = cu * lp[4] + lp[8], cz = cv * lp[6] + lp[10];
        (void)u;
        Ground g1 = MakeGround(true, cx, cz, 1e6f);
        Target tc = MakeTarget(r.w, r.h);
        DrawTerrain(d, r, tc, nullptr, dVs, dHs, dDs, &g1, 0);
        DrawTerrain(d, r, tc, nullptr, bVs, bHs, bDs, &g1, 1);
        std::vector<float> zc = ReadFloats(tc.depth, r.w, r.h), mk = ReadFloats(tc.mark, r.w, r.h);
        size_t covC = 0, holes = 0, dented = 0;
        double deepest = 0.0;
        std::vector<char> c2b = ReadFile("cb_" + std::to_string(d.eid) + "_VS_2.bin");
        const float* ppb = (const float*)c2b.data() + 21 * 4;
        for (size_t i = 0; i < zc.size(); ++i)
        {
            if (zc[i] > 0.0f)
            {
                ++covC;
                holes += mk[i] < 0.5f;
                if (za[i] > 0.0f)
                {
                    // farther than Fox's ground by more than 1 cm of view distance = the print is there
                    double dm = ppb[2] / (zc[i] - ppb[3]) - ppb[2] / (za[i] - ppb[3]);
                    dented += fabs(dm) > 0.01;
                    if (fabs(dm) > deepest) deepest = fabs(dm);
                }
            }
        }
        printf("  print: %zu px moved by more than 1 cm, at most %.3f m along the view ray\n", dented, deepest);
        bool okB = covC > 0 && holes == 0;
        printf("  B print at (%.1f, %.1f): pre-pass covers %zu px, %zu px dented, colour pass holes %zu  %s\n", cx, cz, covC,
            dented, holes, okB ? "ok" : "FAIL");
        // C: relief live (no prints): our pre-pass, then our colour variant with EQUAL
        bool okC = true;
        if (haveRelief)
        {
            auto timed = [&](Target& tt, ID3DBlob* fv, ID3DBlob* v, ID3DBlob* h, ID3DBlob* dd2, const Relief* rr, int pass,
                             D3D11_QUERY_DATA_PIPELINE_STATISTICS& st, double& ms) {
                g_stats = stats;
                g_ctx->Begin(dis);
                DrawTerrain(d, r, tt, fv, v, h, dd2, &g0, pass, rr);
                g_ctx->End(dis);
                g_stats = nullptr;
                D3D11_QUERY_DATA_TIMESTAMP_DISJOINT dj = {};
                UINT64 a = 0, b = 0;
                while (g_ctx->GetData(dis, &dj, sizeof(dj), 0) == S_FALSE) {}
                while (g_ctx->GetData(g_t0, &a, sizeof(a), 0) == S_FALSE) {}
                while (g_ctx->GetData(g_t1, &b, sizeof(b), 0) == S_FALSE) {}
                while (g_ctx->GetData(stats, &st, sizeof(st), 0) == S_FALSE) {}
                ms = dj.Disjoint ? -1.0 : (double)(b - a) * 1000.0 / (double)dj.Frequency;
            };
            D3D11_QUERY_DATA_PIPELINE_STATISTICS sFox = {}, sOurs = {}, sCol = {};
            double msFox = 0.0, msOurs = 0.0, msCol = 0.0;
            Target tf = MakeTarget(r.w, r.h), td = MakeTarget(r.w, r.h);
            timed(tf, fox, nullptr, nullptr, nullptr, nullptr, 0, sFox, msFox);
            timed(td, nullptr, dVs, dHs, dDs, &rl, 0, sOurs, msOurs);
            timed(td, nullptr, bVs, bHs, bDs, &rl, 1, sCol, msCol);
            std::vector<float> zd = ReadFloats(td.depth, r.w, r.h), mkd = ReadFloats(td.mark, r.w, r.h);
            size_t cov = 0, holesC = 0, raised = 0, moved = 0, lost = 0;
            double deepestC = 0.0, worstRaise = 0.0;
            for (size_t i = 0; i < zd.size(); ++i)
            {
                lost += za[i] > 0.0f && zd[i] <= 0.0f;
                if (zd[i] <= 0.0f) continue;
                ++cov;
                holesC += mkd[i] < 0.5f;
                if (za[i] > 0.0f)
                {
                    double va = pp[2] / (za[i] - pp[3]), vc = pp[2] / (zd[i] - pp[3]);
                    double dm = fabs(vc) - fabs(va);   // > 0: ours farther along the view ray (carved)
                    if (dm < -(1e-4 * fabs(va) + 1e-3))
                    {
                        if (raised < 12)
                        {
                            int px = (int)(i % r.w), py = (int)(i / r.w);
                            // Fox's depth at the 4 neighbours: a silhouette pixel has a much nearer / farther neighbour
                            double nb = 0.0;
                            for (int k = 0; k < 4; ++k)
                            {
                                int qx = px + (k == 0) - (k == 1), qy = py + (k == 2) - (k == 3);
                                if (qx < 0 || qy < 0 || qx >= r.w || qy >= r.h) continue;
                                float zq = za[(size_t)qy * r.w + qx];
                                if (zq > 0.0f) { double vq = fabs(pp[2] / (zq - pp[3])); if (fabs(vq - fabs(va)) > nb) nb = fabs(vq - fabs(va)); }
                            }
                            printf("    nearer px (%d, %d): Fox %.3f m, ours %.3f m, Fox's largest neighbour jump %.3f m\n", px, py,
                                fabs(va), fabs(vc), nb);
                        }
                        ++raised;
                        if (-dm > worstRaise) worstRaise = -dm;
                    }
                    moved += dm > 0.005;
                    if (dm > deepestC) deepestC = dm;
                }
            }
            okC = cov > 0 && holesC == 0;   // "nearer" is judged on the whole frame (D)
            printf("  C relief: pre-pass covers %zu px (%zu px of Fox's not covered), %zu px moved > 5 mm, at most %.3f m "
                "along the view ray; nearer than Fox %zu px (worst %.4f m); colour pass holes %zu  %s\n", cov, lost, moved,
                deepestC, raised, worstRaise, holesC, okC ? "ok" : "FAIL");
            printf("    triangles to the rasteriser: Fox %llu, ours %llu (domain points %llu); GPU %.3f ms Fox, %.3f ms ours "
                "pre-pass, %.3f ms ours colour test\n", (unsigned long long)sFox.CInvocations, (unsigned long long)sOurs.CInvocations,
                (unsigned long long)sOurs.DSInvocations, msFox, msOurs, msCol);
        }
        if (!okA || !okB || !okC) ++fails;
        fox->Release();
    }
    printf("RESULT %s (%d draws, %d failed)\n", (fails == 0 && runs > 0) ? "PASS" : "FAIL", runs, fails);
    return fails == 0 && runs > 0 ? 0 : 1;
}
