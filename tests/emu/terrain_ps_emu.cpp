// Terrain pixel shader emulator (ADR-0054 amendment 1, parallax mode). On an export of terrain colour draws it draws
// the frame's terrain three times into the three G-buffer targets (B8G8R8A8, as Fox's), with Fox's vertex shader and
//   F  Fox's own pixel shader (Near b712... / far 4ee9...)
//   P  our port (src/shaders/custom/ground_terrain_ps.hlsl, TERRAIN_FAR for the far one): must match F
//   M  our port with RELIEF_POM and the relief array built by the plugin's chain (mgsvcs_ground_relief.h)
//   G  the geometry mode as ground truth: our tessellation stages carving the same heights, Fox's pixel shader
//   T  the geometry at the finest triangles the tessellator allows (5 mm asked, heights at full detail), Fox's PS
//   H  amendment 4: G's triangles + our pixel shader with RELIEF_POM_DETAIL (the march over the finer detail only)
// Parallax is right when M is closer to G than F is, where G differs from F (the sign and scale of the march).
// The detail march is right when H is closer to T than G is, where G differs from T.
// Writes F / M / G albedo (RT0) as PPM images into the output folder for a look (game data: temp only, never commit).
// Usage: terrain_ps_emu.exe <capture under captures\emu> <out folder> [steps]   (repo root). RESULT PASS / FAIL (P vs F).

#define _CRT_SECURE_NO_WARNINGS
#define main terrain_vs_emu_main
#include "terrain_vs_emu.cpp"
#undef main

#include "../../src/plugin/mgsvcs_ground_relief.h"
#include <dxgi1_6.h>
#pragma comment(lib, "dxgi.lib")
#pragma comment(lib, "d3d11.lib")
#pragma comment(lib, "d3dcompiler.lib")

static const DXGI_FORMAT kRtFmt = DXGI_FORMAT_B8G8R8A8_UNORM;

static ID3DBlob* Compile(const wchar_t* file, const char* entry, const char* target, const D3D_SHADER_MACRO* m)
{
    ID3DBlob* b = nullptr;
    ID3DBlob* e = nullptr;
    if (FAILED(D3DCompileFromFile(file, m, D3D_COMPILE_STANDARD_FILE_INCLUDE, entry, target, D3DCOMPILE_OPTIMIZATION_LEVEL3, 0,
            &b, &e)))
    {
        printf("compile %s failed: %s\n", entry, e ? (const char*)e->GetBufferPointer() : "?");
        return nullptr;
    }
    return b;
}

static ID3DBlob* LoadBlob(const std::string& name)
{
    std::vector<char> v = ReadFile(name);
    if (v.empty()) return nullptr;
    ID3DBlob* b = nullptr;
    D3DCreateBlob(v.size(), &b);
    memcpy(b->GetBufferPointer(), v.data(), v.size());
    return b;
}

// PS shader hash per draw (terrain_vs_emu's Parse keeps only the VS)
static std::map<int, std::string> PsHashes()
{
    std::map<int, std::string> m;
    std::ifstream f(g_dir + "\\scene.txt");
    std::string line;
    int cur = -1;
    while (std::getline(f, line))
    {
        std::istringstream s(line);
        std::string k;
        s >> k;
        if (k == "DRAW") s >> cur;
        else if (k == "SHADER") { std::string st, h; s >> st >> h; if (st == "PS") m[cur] = h; }
    }
    return m;
}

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
    ID3D11Texture2D* depth = nullptr;
    ID3D11DepthStencilView* dsv = nullptr;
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
    const float zero[4] = { 0, 0, 0, 0 };
    for (int i = 0; i < 3; ++i)
    {
        g_dev->CreateTexture2D(&d, nullptr, &f.rt[i]);
        g_dev->CreateRenderTargetView(f.rt[i], nullptr, &f.rtv[i]);
        g_ctx->ClearRenderTargetView(f.rtv[i], zero);
    }
    d.Format = DXGI_FORMAT_D32_FLOAT;
    d.BindFlags = D3D11_BIND_DEPTH_STENCIL;
    g_dev->CreateTexture2D(&d, nullptr, &f.depth);
    g_dev->CreateDepthStencilView(f.depth, nullptr, &f.dsv);
    g_ctx->ClearDepthStencilView(f.dsv, D3D11_CLEAR_DEPTH, 0.0f, 0);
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

static void WritePpm(const std::string& path, const std::vector<unsigned char>& bgra, int w, int h)
{
    FILE* f = nullptr;
    fopen_s(&f, path.c_str(), "wb");
    if (!f) return;
    fprintf(f, "P6\n%d %d\n255\n", w, h);
    for (size_t i = 0; i < (size_t)w * h; ++i)
    {
        unsigned char p[3] = { bgra[i * 4 + 2], bgra[i * 4 + 1], bgra[i * 4 + 0] };
        fwrite(p, 1, 3, f);
    }
    fclose(f);
}

struct Pom
{
    ID3D11Buffer* cb = nullptr;
    ID3D11ShaderResourceView* relief = nullptr;
};

struct Geo
{
    ID3D11VertexShader* vs = nullptr;
    ID3D11HullShader* hs = nullptr;
    ID3D11DomainShader* ds = nullptr;
    ID3DBlob* vsCode = nullptr;
    ID3D11Buffer* ground = nullptr;   // cGround: prints off
    ID3D11SamplerState* smp[2] = {};  // linear wrap, point wrap
};

static void DrawColour(const Draw& d, Frame& f, ID3DBlob* vsCode, ID3D11PixelShader* ps, const Pom* pom, int w, int h,
    const Geo* geo = nullptr)
{
    g_ctx->ClearState();
    BindStage(d, "VS");
    BindStage(d, "PS");
    if (pom)
    {
        g_ctx->PSSetConstantBuffers(11, 1, &pom->cb);
        std::vector<char> c5 = ReadFile("cb_" + std::to_string(d.eid) + "_VS_5.bin");
        ID3D11Buffer* vo = MakeBuffer(c5.data(), c5.size(), D3D11_BIND_CONSTANT_BUFFER);
        g_ctx->PSSetConstantBuffers(13, 1, &vo);
        vo->Release();
        g_ctx->PSSetShaderResources(12, 1, &pom->relief);
    }
    if (geo)
    {
        // the plugin's binding for the tessellation path: Fox's VS constants to HS / DS, cGround b12, relief b11, the
        // terrain PS constants b3, Fox's layer tables t7..t10, the relief t11, s0 linear wrap, s1 point wrap
        for (auto& c : d.cbs)
        {
            if (c.stage != "VS") continue;
            std::vector<char> b = ReadFile(c.file);
            ID3D11Buffer* cb = MakeBuffer(b.data(), b.size(), D3D11_BIND_CONSTANT_BUFFER);
            g_ctx->HSSetConstantBuffers(c.slot, 1, &cb);
            g_ctx->DSSetConstantBuffers(c.slot, 1, &cb);
            cb->Release();
        }
        g_ctx->HSSetConstantBuffers(12, 1, &geo->ground);
        g_ctx->DSSetConstantBuffers(12, 1, &geo->ground);
        g_ctx->HSSetConstantBuffers(11, 1, &pom->cb);
        g_ctx->DSSetConstantBuffers(11, 1, &pom->cb);
        std::vector<char> pc = ReadFile("cb_" + std::to_string(d.eid) + "_PS_4.bin");
        ID3D11Buffer* pcb = MakeBuffer(pc.data(), pc.size(), D3D11_BIND_CONSTANT_BUFFER);
        g_ctx->DSSetConstantBuffers(3, 1, &pcb);
        pcb->Release();
        ID3D11ShaderResourceView* t[5] = {};
        for (auto& v : d.srvs)
        {
            if (v.stage != "PS") continue;
            int k = v.slot == 4 ? 0 : v.slot == 6 ? 1 : v.slot == 7 ? 2 : v.slot == 8 ? 3 : -1;
            if (k >= 0) g_dev->CreateShaderResourceView(g_tex[v.id].tex, nullptr, &t[k]);
        }
        t[4] = pom->relief;
        g_ctx->DSSetShaderResources(7, 5, t);
        for (int k = 0; k < 4; ++k) if (t[k]) t[k]->Release();
        g_ctx->DSSetSamplers(0, 2, geo->smp);
        vsCode = geo->vsCode;
        pom = nullptr;   // Fox's pixel shader
    }
    D3D11_INPUT_ELEMENT_DESC ie = { "POSITION", 0, DXGI_FORMAT_R16G16_FLOAT, 0, 0, D3D11_INPUT_PER_VERTEX_DATA, 0 };
    ID3D11InputLayout* il = nullptr;
    g_dev->CreateInputLayout(&ie, 1, vsCode->GetBufferPointer(), vsCode->GetBufferSize(), &il);
    ID3D11VertexShader* vs = nullptr;
    if (geo) { vs = geo->vs; vs->AddRef(); }
    else g_dev->CreateVertexShader(vsCode->GetBufferPointer(), vsCode->GetBufferSize(), nullptr, &vs);
    std::vector<char> ib = ReadFile("buf_" + std::to_string(d.ib) + ".bin");
    std::vector<char> vb = ReadFile("buf_" + std::to_string(d.vbId) + ".bin");
    ID3D11Buffer* ibb = MakeBuffer(ib.data(), ib.size(), D3D11_BIND_INDEX_BUFFER);
    ID3D11Buffer* vbb = MakeBuffer(vb.data(), vb.size(), D3D11_BIND_VERTEX_BUFFER);
    UINT stride = d.vbStride, off = d.vbOff;
    g_ctx->IASetVertexBuffers(0, 1, &vbb, &stride, &off);
    g_ctx->IASetIndexBuffer(ibb, DXGI_FORMAT_R16_UINT, d.ibOff);
    g_ctx->IASetInputLayout(il);
    g_ctx->IASetPrimitiveTopology(geo ? D3D11_PRIMITIVE_TOPOLOGY_3_CONTROL_POINT_PATCHLIST : D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    g_ctx->VSSetShader(vs, nullptr, 0);
    if (geo)
    {
        g_ctx->HSSetShader(geo->hs, nullptr, 0);
        g_ctx->DSSetShader(geo->ds, nullptr, 0);
    }
    g_ctx->PSSetShader(ps, nullptr, 0);
    D3D11_RASTERIZER_DESC rd = {};
    rd.FillMode = D3D11_FILL_SOLID;
    rd.CullMode = D3D11_CULL_BACK;
    rd.DepthClipEnable = TRUE;
    ID3D11RasterizerState* rs = nullptr;
    g_dev->CreateRasterizerState(&rd, &rs);
    g_ctx->RSSetState(rs);
    D3D11_VIEWPORT vp = { 0, 0, (float)w, (float)h, 0, 1 };
    g_ctx->RSSetViewports(1, &vp);
    D3D11_DEPTH_STENCIL_DESC dsd = {};
    dsd.DepthEnable = TRUE;
    dsd.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ALL;
    dsd.DepthFunc = D3D11_COMPARISON_GREATER_EQUAL;
    ID3D11DepthStencilState* dss = nullptr;
    g_dev->CreateDepthStencilState(&dsd, &dss);
    g_ctx->OMSetDepthStencilState(dss, 0);
    g_ctx->OMSetRenderTargets(3, f.rtv, f.dsv);
    g_ctx->DrawIndexed(d.count, d.start, d.base);
    g_ctx->ClearState();
    dss->Release();
    rs->Release();
    ibb->Release();
    vbb->Release();
    il->Release();
    vs->Release();
}

int main(int argc, char** argv)
{
    if (argc < 3)
    {
        printf("usage: terrain_ps_emu.exe <capture> <out folder> [steps]\n");
        return 1;
    }
    g_dir = std::string("captures\\emu\\") + argv[1];
    std::string out = argv[2];
    float steps = argc > 3 ? (float)atof(argv[3]) : 16.0f;
    IDXGIFactory6* fac = nullptr;
    IDXGIAdapter1* ad = nullptr;
    if (SUCCEEDED(CreateDXGIFactory1(IID_PPV_ARGS(&fac))))
    {
        fac->EnumAdapterByGpuPreference(0, DXGI_GPU_PREFERENCE_HIGH_PERFORMANCE, IID_PPV_ARGS(&ad));
    }
    D3D_FEATURE_LEVEL fl = D3D_FEATURE_LEVEL_11_0;
    if (FAILED(D3D11CreateDevice(ad, ad ? D3D_DRIVER_TYPE_UNKNOWN : D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, &fl, 1,
            D3D11_SDK_VERSION, &g_dev, nullptr, &g_ctx)))
    {
        printf("no D3D11 device\n");
        return 1;
    }
    Parse();
    for (auto& kv : g_tex) CreateTex(kv.first, kv.second);
    std::map<int, std::string> psOf = PsHashes();
    static const D3D_SHADER_MACRO kNear[] = { { nullptr, nullptr } };
    static const D3D_SHADER_MACRO kFar[] = { { "TERRAIN_FAR", "1" }, { nullptr, nullptr } };
    static const D3D_SHADER_MACRO kNearPom[] = { { "RELIEF_POM", "1" }, { nullptr, nullptr } };
    static const D3D_SHADER_MACRO kFarPom[] = { { "TERRAIN_FAR", "1" }, { "RELIEF_POM", "1" }, { nullptr, nullptr } };
    static const D3D_SHADER_MACRO kNearDet[] = { { "RELIEF_POM", "1" }, { "RELIEF_POM_DETAIL", "1" }, { nullptr, nullptr } };
    static const D3D_SHADER_MACRO kFarDet[] = { { "TERRAIN_FAR", "1" }, { "RELIEF_POM", "1" }, { "RELIEF_POM_DETAIL", "1" },
        { nullptr, nullptr } };
    const wchar_t* src = L"src\\shaders\\custom\\ground_terrain_ps.hlsl";
    ID3DBlob* ours[6] = { Compile(src, "ps_main", "ps_5_0", kNear), Compile(src, "ps_main", "ps_5_0", kFar),
        Compile(src, "ps_main", "ps_5_0", kNearPom), Compile(src, "ps_main", "ps_5_0", kFarPom),
        Compile(src, "ps_main", "ps_5_0", kNearDet), Compile(src, "ps_main", "ps_5_0", kFarDet) };
    for (auto* b : ours) if (!b) return 1;
    ID3D11PixelShader* ourPs[6] = {};
    for (int i = 0; i < 6; ++i) g_dev->CreatePixelShader(ours[i]->GetBufferPointer(), ours[i]->GetBufferSize(), nullptr, &ourPs[i]);

    // colour draws: those with a terrain colour PS
    std::vector<const Draw*> colour;
    for (auto& d : g_draws)
    {
        const std::string& h = psOf[d.eid];
        if (h == "b712a123bdfffa62" || h == "4ee9adc038d68116") colour.push_back(&d);
    }
    if (colour.empty())
    {
        printf("no terrain colour draws in %s\n", g_dir.c_str());
        return 1;
    }
    const int w = 1920, h = 1080;
    std::map<std::string, ID3D11PixelShader*> foxPs;
    std::map<std::string, ID3DBlob*> vsBlobs;
    for (auto* d : colour)
    {
        if (!vsBlobs.count(d->vs)) vsBlobs[d->vs] = LoadBlob("sh_" + d->vs + ".dxbc");
        const std::string& ph = psOf[d->eid];
        if (!foxPs.count(ph))
        {
            ID3DBlob* b = LoadBlob("sh_" + ph + ".dxbc");
            ID3D11PixelShader* p = nullptr;
            g_dev->CreatePixelShader(b->GetBufferPointer(), b->GetBufferSize(), nullptr, &p);
            foxPs[ph] = p;
        }
    }
    printf("%zu terrain colour draws\n", colour.size());

    // relief for M (plugin build chain, default parameters); pomT = the same with the finest triangles (T)
    Pom pom, pomT;
    {
        int atlasId = -1;
        for (auto& v : colour.front()->srvs) if (v.stage == "PS" && v.slot == 1) atlasId = v.id;
        ID3D11ShaderResourceView* atlas = nullptr;
        g_dev->CreateShaderResourceView(g_tex[atlasId].tex, nullptr, &atlas);
        static ReliefGpu r = {};
        for (int i = 0; i < RELIEF_CS_COUNT; ++i)
        {
            ID3DBlob* b = Compile(L"src\\shaders\\custom\\ground_relief_cs.hlsl", kReliefEntries[i], "cs_5_0", nullptr);
            if (!b) return 1;
            g_dev->CreateComputeShader(b->GetBufferPointer(), b->GetBufferSize(), nullptr, &r.cs[i]);
        }
        relief_create(g_dev, r, g_tex[atlasId].w, g_tex[atlasId].h);
        relief_clear(g_ctx, r);
        ReliefParams rp = { 2.0f, 0.25f, 2.0f, 0.5f };
        for (UINT L = 0; L < RELIEF_BUILT_LAYERS; ++L) relief_build_layer(g_ctx, r, atlas, L, rp);
        relief_finish(g_ctx, r);
        pom.relief = r.texS;
        std::vector<char> c2 = ReadFile("cb_" + std::to_string(colour.front()->eid) + "_VS_2.bin");
        const float* sc = (const float*)c2.data();
        std::vector<float> c(4 * 19, 0.0f);   // rl0 rl1 rl2 afgh[4] mafr[4] rl3 rl4 rl5 lift[4] rl6
        c[0] = sc[80]; c[1] = sc[81]; c[2] = sc[82]; c[3] = 0.0f;
        c[4] = 10.0f; c[5] = 25.0f; c[6] = 0.03f; c[7] = 0.006f;
        c[8] = 1.0f; c[9] = (float)r.n; c[10] = 0.10f;
        for (int i = 12; i < 44; ++i) c[i] = 1.0f;
        c[44] = sc[84]; c[45] = sc[85]; c[46] = 1.0f / w; c[47] = 1.0f / h;   // projectionParam.xy, 1 / viewport
        c[48] = 1.0f; c[49] = steps; c[50] = 4.0f; c[51] = 0.0f;
        c[3] = 1.0f;   // geometry live too (G, H); the parallax shader reads only its own rows
        c[72] = 1.0f;  // rl6.x: the detail march on (H); M's shader and the stages ignore it
        pom.cb = MakeBuffer(c.data(), c.size() * 4, D3D11_BIND_CONSTANT_BUFFER);
        c[6] = 0.005f; c[7] = 0.0005f;   // T: 5 mm asked everywhere, so the heights are read at full detail (lod 0)
        pomT.cb = MakeBuffer(c.data(), c.size() * 4, D3D11_BIND_CONSTANT_BUFFER);
        pomT.relief = r.texS;
        printf("relief built: period %u; parallax %g steps, eye (%.1f, %.1f, %.1f)\n", r.n, steps, sc[80], sc[81], sc[82]);
    }

    Geo geo;
    {
        static const D3D_SHADER_MACRO tm[] = { { "TERRAIN_TESS", "1" }, { "TERRAIN_BASE", "1" }, { nullptr, nullptr } };
        const wchar_t* tsrc = L"src\\shaders\\custom\\ground_terrain_vs.hlsl";
        geo.vsCode = Compile(tsrc, "vs_cp", "vs_5_0", tm);
        ID3DBlob* hb = Compile(tsrc, "hs_main", "hs_5_0", tm);
        ID3DBlob* db = Compile(tsrc, "ds_main", "ds_5_0", tm);
        if (!geo.vsCode || !hb || !db) return 1;
        g_dev->CreateVertexShader(geo.vsCode->GetBufferPointer(), geo.vsCode->GetBufferSize(), nullptr, &geo.vs);
        g_dev->CreateHullShader(hb->GetBufferPointer(), hb->GetBufferSize(), nullptr, &geo.hs);
        g_dev->CreateDomainShader(db->GetBufferPointer(), db->GetBufferSize(), nullptr, &geo.ds);
        std::vector<float> gc(28 + 256, 0.0f);
        gc[0] = 0.025f;
        gc[1] = 20.0f;
        geo.ground = MakeBuffer(gc.data(), gc.size() * 4, D3D11_BIND_CONSTANT_BUFFER);
        D3D11_SAMPLER_DESC sd = {};
        sd.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
        sd.AddressU = sd.AddressV = sd.AddressW = D3D11_TEXTURE_ADDRESS_WRAP;
        sd.MaxLOD = D3D11_FLOAT32_MAX;
        g_dev->CreateSamplerState(&sd, &geo.smp[0]);
        sd.Filter = D3D11_FILTER_MIN_MAG_MIP_POINT;
        g_dev->CreateSamplerState(&sd, &geo.smp[1]);
    }
    Frame fF = MakeFrame(w, h), fP = MakeFrame(w, h), fM = MakeFrame(w, h), fG = MakeFrame(w, h);
    Frame fT = MakeFrame(w, h), fH = MakeFrame(w, h);
    for (auto* d : colour)
    {
        bool isFar = psOf[d->eid] == "4ee9adc038d68116";
        DrawColour(*d, fF, vsBlobs[d->vs], foxPs[psOf[d->eid]], nullptr, w, h);
        DrawColour(*d, fP, vsBlobs[d->vs], ourPs[isFar ? 1 : 0], nullptr, w, h);
        DrawColour(*d, fM, vsBlobs[d->vs], ourPs[isFar ? 3 : 2], &pom, w, h);
        DrawColour(*d, fG, vsBlobs[d->vs], foxPs[psOf[d->eid]], &pom, w, h, &geo);
        DrawColour(*d, fT, vsBlobs[d->vs], foxPs[psOf[d->eid]], &pomT, w, h, &geo);
        DrawColour(*d, fH, vsBlobs[d->vs], ourPs[isFar ? 5 : 4], &pom, w, h, &geo);
    }
    bool ok = true;
    bool hybridOk = true;
    for (int t = 0; t < 3; ++t)
    {
        std::vector<unsigned char> a = ReadRt(fF.rt[t], w, h), b = ReadRt(fP.rt[t], w, h), m = ReadRt(fM.rt[t], w, h);
        size_t cov = 0, diff = 0, diff2 = 0, changed = 0;
        int maxd = 0;
        for (size_t i = 0; i < (size_t)w * h; ++i)
        {
            bool c = a[i * 4 + 3] || a[i * 4 + 0] || a[i * 4 + 1] || a[i * 4 + 2];
            cov += c;
            int dm = 0, dmm = 0;
            for (int k = 0; k < 4; ++k)
            {
                dm = (std::max)(dm, abs((int)a[i * 4 + k] - (int)b[i * 4 + k]));
                dmm = (std::max)(dmm, abs((int)a[i * 4 + k] - (int)m[i * 4 + k]));
            }
            diff += dm > 0;
            diff2 += dm > 2;
            changed += dmm > 2;
            maxd = (std::max)(maxd, dm);
        }
        // the port may round differently from Fox's compiled shader (instruction order): allow 2 / 255 on 0.1 % of pixels
        bool tok = maxd <= 2 || diff2 * 1000 <= cov;
        ok = ok && tok;
        printf("RT%d: %zu px drawn; port vs Fox: %zu px differ (%zu by more than 2 / 255), largest %d / 255  %s; "
            "parallax changed %zu px (%.1f %%)\n", t, cov, diff, diff2, maxd, tok ? "ok" : "FAIL", changed,
            cov ? 100.0 * changed / cov : 0.0);
        if (t == 0)
        {
            WritePpm(out + "\\albedo_fox.ppm", a, w, h);
            WritePpm(out + "\\albedo_pom.ppm", m, w, h);
            // parallax vs geometry: where the carved geometry changed the image, is parallax closer to it than Fox?
            std::vector<unsigned char> g = ReadRt(fG.rt[0], w, h);
            WritePpm(out + "\\albedo_geo.ppm", g, w, h);
            double sumFG = 0.0, sumMG = 0.0;
            size_t n = 0, closer = 0;
            for (size_t i = 0; i < (size_t)w * h; ++i)
            {
                int fg = 0, mg = 0;
                for (int k = 0; k < 3; ++k)
                {
                    fg += abs((int)a[i * 4 + k] - (int)g[i * 4 + k]);
                    mg += abs((int)m[i * 4 + k] - (int)g[i * 4 + k]);
                }
                if (fg > 12 && g[i * 4 + 3])
                {
                    ++n;
                    sumFG += fg;
                    sumMG += mg;
                    closer += mg < fg;
                }
            }
            printf("parallax vs geometry: %zu px where the geometry changed the albedo; mean difference to the geometry: Fox %.1f, "
                "parallax %.1f; parallax closer on %.1f %% of them\n", n, n ? sumFG / n : 0.0, n ? sumMG / n : 0.0,
                n ? 100.0 * closer / n : 0.0);
            // amendment 4: where today's triangles (G) miss the finest geometry (T), does the detail march (H) get closer?
            std::vector<unsigned char> tt = ReadRt(fT.rt[0], w, h), hh = ReadRt(fH.rt[0], w, h);
            WritePpm(out + "\\albedo_fine.ppm", tt, w, h);
            WritePpm(out + "\\albedo_hybrid.ppm", hh, w, h);
            double sumGT = 0.0, sumHT = 0.0, sumMT = 0.0;
            size_t nt = 0, closerH = 0, worseH = 0;
            for (size_t i = 0; i < (size_t)w * h; ++i)
            {
                int gt = 0, ht = 0, mt = 0;
                for (int k = 0; k < 3; ++k)
                {
                    gt += abs((int)g[i * 4 + k] - (int)tt[i * 4 + k]);
                    ht += abs((int)hh[i * 4 + k] - (int)tt[i * 4 + k]);
                    mt += abs((int)m[i * 4 + k] - (int)tt[i * 4 + k]);
                }
                if (gt > 12 && tt[i * 4 + 3] && g[i * 4 + 3])
                {
                    ++nt;
                    sumGT += gt;
                    sumHT += ht;
                    sumMT += mt;
                    closerH += ht < gt;
                    worseH += ht > gt + 12;
                }
            }
            hybridOk = nt == 0 || sumHT < sumGT;
            printf("detail march vs finest geometry: %zu px where today's triangles miss it; mean difference to the finest: "
                "triangles %.1f, triangles + detail %.1f, parallax alone %.1f; detail closer on %.1f %%, clearly worse on "
                "%.1f %%  %s\n", nt, nt ? sumGT / nt : 0.0, nt ? sumHT / nt : 0.0, nt ? sumMT / nt : 0.0,
                nt ? 100.0 * closerH / nt : 0.0, nt ? 100.0 * worseH / nt : 0.0, hybridOk ? "ok" : "FAIL");
        }
    }
    printf("RESULT %s (port vs Fox; detail march vs finest geometry %s)\n", ok && hybridOk ? "PASS" : "FAIL",
        hybridOk ? "closer" : "NOT closer");
    return ok && hybridOk ? 0 : 1;
}
