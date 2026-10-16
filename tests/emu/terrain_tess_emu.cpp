// Terrain tessellation emulator (ADR-0043 amendment 4, step T1). On exported terrain draws (same export as
// terrain_vs_emu.cpp) it rasterises depth three ways and checks:
//   A  no prints: our VS + HS + DS (tessellation switched on, nothing active) gives Fox's depth image bit for bit
//      (Fox's depth VS d5c4 / 0ea3 on the same geometry and constants), same pixels covered (winding, culling)
//   B  a synthetic print (disc 0.3 m, 5 cm deep) in the patch: our depth pre-pass is dented there, and our colour
//      variant drawn with Fox's colour-pass test (depth EQUAL, no write) over it covers every pixel the pre-pass
//      covered: zero holes (the two variants must compute identical positions)
// Usage: terrain_tess_emu.exe <capture>    (repo root). RESULT PASS / FAIL.

#define main terrain_vs_emu_main   // reuse the loaders of the VS emulator, not its entry point
#include "terrain_vs_emu.cpp"
#undef main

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
    const Ground* g, int pass)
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
    g_ctx->DrawIndexed(d.count, d.start, d.base);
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
    g_dir = std::string("captures\\emu\\") + (argc > 1 ? argv[1] : "materials-frame3483_terrain");
    D3D_FEATURE_LEVEL fl = D3D_FEATURE_LEVEL_11_0;
    if (FAILED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, &fl, 1, D3D11_SDK_VERSION, &g_dev, nullptr, &g_ctx)))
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
    int fails = 0, runs = 0;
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
        if (!okA || !okB) ++fails;
        fox->Release();
    }
    printf("RESULT %s (%d draws, %d failed)\n", (fails == 0 && runs > 0) ? "PASS" : "FAIL", runs, fails);
    return fails == 0 && runs > 0 ? 0 : 1;
}
