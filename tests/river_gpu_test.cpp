// GPU test for the river v3 steady flow (ADR-0037): runs src/shaders/custom/river_sim_cs.hlsl on the REAL inputs
// of the Africa walking capture (Fox terrain heightmap + tile table + constants, river meshes rasterised into the
// river map, the half-res depth buffer, the scene constants) exactly as the plugin will, dumps the textures as
// float32 files and prints the GPU time of every stage. tests/river_flow_ref.py check <dump> compares the dump
// with the numpy reference.
// Needs: python tests/river_flow_ref.py prepare   (writes captures/emu/river_real) and the terrain export
//        captures/emu/river_africa_walking_terrain (tools/rdc_export_draws.py, EID 216).
// Build + run: tests\run_river_test.bat

#include <d3d11.h>
#include <d3dcompiler.h>
#include <dxgi.h>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#pragma comment(lib, "d3d11.lib")
#pragma comment(lib, "d3dcompiler.lib")
#pragma comment(lib, "dxgi.lib")

static ID3D11Device* g_dev = nullptr;
static ID3D11DeviceContext* g_ctx = nullptr;
static const UINT RN = 256;

class CommonInclude : public ID3DInclude
{
public:
    HRESULT STDMETHODCALLTYPE Open(D3D_INCLUDE_TYPE, LPCSTR name, LPCVOID, LPCVOID* data, UINT* bytes) override
    {
        std::string path = std::string("src\\shaders\\common\\") + name;
        FILE* f = fopen(path.c_str(), "rb");
        if (!f) return E_FAIL;
        fseek(f, 0, SEEK_END);
        long n = ftell(f);
        fseek(f, 0, SEEK_SET);
        char* b = (char*)malloc(n);
        fread(b, 1, n, f);
        fclose(f);
        *data = b;
        *bytes = (UINT)n;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE Close(LPCVOID d) override { free((void*)d); return S_OK; }
};

static std::vector<char> ReadFile(const std::string& path)
{
    std::vector<char> v;
    FILE* f = fopen(path.c_str(), "rb");
    if (!f) { printf("cannot read %s\n", path.c_str()); return v; }
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    v.resize(n);
    fread(v.data(), 1, n, f);
    fclose(f);
    return v;
}

static ID3D11ComputeShader* Cs(const char* entry)
{
    static CommonInclude inc;
    ID3DBlob* b = nullptr;
    ID3DBlob* e = nullptr;
    if (FAILED(D3DCompileFromFile(L"src\\shaders\\custom\\river_sim_cs.hlsl", nullptr, &inc, entry, "cs_5_0",
            D3DCOMPILE_OPTIMIZATION_LEVEL3 | D3DCOMPILE_WARNINGS_ARE_ERRORS, 0, &b, &e)))
    {
        printf("compile failed %s\n%s\n", entry, e ? (const char*)e->GetBufferPointer() : "");
        return nullptr;
    }
    ID3D11ComputeShader* cs = nullptr;
    g_dev->CreateComputeShader(b->GetBufferPointer(), b->GetBufferSize(), nullptr, &cs);
    return cs;
}

struct Tex
{
    ID3D11Texture2D* t = nullptr;
    ID3D11ShaderResourceView* s = nullptr;
    ID3D11UnorderedAccessView* u = nullptr;
};

static Tex Make(UINT w, UINT h, DXGI_FORMAT f, bool srv, bool uav, const void* init, UINT pitch)
{
    Tex r;
    D3D11_TEXTURE2D_DESC td = {};
    td.Width = w; td.Height = h; td.MipLevels = 1; td.ArraySize = 1; td.Format = f; td.SampleDesc.Count = 1;
    td.BindFlags = (srv ? D3D11_BIND_SHADER_RESOURCE : 0) | (uav ? D3D11_BIND_UNORDERED_ACCESS : 0);
    D3D11_SUBRESOURCE_DATA sd = { init, pitch, 0 };
    if (FAILED(g_dev->CreateTexture2D(&td, init ? &sd : nullptr, &r.t))) { printf("CreateTexture2D failed (%u x %u fmt %d)\n", w, h, (int)f); exit(1); }
    if (srv) g_dev->CreateShaderResourceView(r.t, nullptr, &r.s);
    if (uav) g_dev->CreateUnorderedAccessView(r.t, nullptr, &r.u);
    return r;
}

static ID3D11Buffer* Cb(const void* data, UINT bytes)
{
    D3D11_BUFFER_DESC bd = {};
    bd.ByteWidth = (bytes + 15) & ~15u;
    bd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    bd.Usage = D3D11_USAGE_DEFAULT;
    std::vector<char> pad(bd.ByteWidth, 0);
    memcpy(pad.data(), data, bytes);
    D3D11_SUBRESOURCE_DATA sd = { pad.data(), 0, 0 };
    ID3D11Buffer* b = nullptr;
    g_dev->CreateBuffer(&bd, &sd, &b);
    return b;
}

static float H2F(unsigned short h)
{
    unsigned sign = (h >> 15) & 1, exp = (h >> 10) & 31, man = h & 1023;
    float f = exp == 0 ? ldexpf((float)man, -24) : (exp == 31 ? NAN : ldexpf((float)(man | 1024), (int)exp - 25));
    return sign ? -f : f;
}

// read a texture back as float32 (channels: 1 = R32F, 4 = RGBA16F or RGBA32F)
static std::vector<float> Readback(Tex& t, DXGI_FORMAT f, int ch)
{
    D3D11_TEXTURE2D_DESC td = {};
    t.t->GetDesc(&td);
    td.Usage = D3D11_USAGE_STAGING; td.BindFlags = 0; td.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    ID3D11Texture2D* st = nullptr;
    g_dev->CreateTexture2D(&td, nullptr, &st);
    g_ctx->CopyResource(st, t.t);
    D3D11_MAPPED_SUBRESOURCE m = {};
    g_ctx->Map(st, 0, D3D11_MAP_READ, 0, &m);
    std::vector<float> out((size_t)td.Width * td.Height * ch);
    for (UINT y = 0; y < td.Height; ++y)
    {
        const char* row = (const char*)m.pData + (size_t)y * m.RowPitch;
        for (UINT x = 0; x < td.Width; ++x)
            for (int c = 0; c < ch; ++c)
            {
                float v;
                if (f == DXGI_FORMAT_R16G16B16A16_FLOAT) v = H2F(((const unsigned short*)row)[x * 4 + c]);
                else v = ((const float*)row)[x * ch + c];
                out[((size_t)y * td.Width + x) * ch + c] = v;
            }
    }
    g_ctx->Unmap(st, 0);
    st->Release();
    return out;
}

static void Dump(const std::string& dir, const char* name, const std::vector<float>& v)
{
    std::string p = dir + "\\" + name;
    FILE* f = fopen(p.c_str(), "wb");
    fwrite(v.data(), 4, v.size(), f);
    fclose(f);
}

struct Stage
{
    ID3D11Query* a = nullptr; ID3D11Query* b = nullptr; ID3D11Query* dj = nullptr; const char* name = "";
};

int main(int argc, char** argv)
{
    std::string outDir = argc > 1 ? argv[1] : ".";
    int iters = argc > 2 ? atoi(argv[2]) : 400;
    const std::string real = "captures\\emu\\river_real\\";
    const std::string terr = "captures\\emu\\river_africa_walking_terrain\\";

    IDXGIFactory1* fac = nullptr; CreateDXGIFactory1(__uuidof(IDXGIFactory1), (void**)&fac);
    IDXGIAdapter1* best = nullptr; SIZE_T mem = 0;
    for (UINT i = 0;; ++i) { IDXGIAdapter1* a; if (fac->EnumAdapters1(i, &a) != S_OK) break; DXGI_ADAPTER_DESC1 d; a->GetDesc1(&d); if (d.DedicatedVideoMemory > mem) { mem = d.DedicatedVideoMemory; best = a; } }
    DXGI_ADAPTER_DESC1 ad; best->GetDesc1(&ad);
    wprintf(L"adapter: %s\n", ad.Description);
    D3D_FEATURE_LEVEL fl = D3D_FEATURE_LEVEL_11_0;
    if (FAILED(D3D11CreateDevice(best, D3D_DRIVER_TYPE_UNKNOWN, nullptr, 0, &fl, 1, D3D11_SDK_VERSION, &g_dev, nullptr, &g_ctx))) return 1;
    UINT sup = 0;
    g_dev->CheckFormatSupport(DXGI_FORMAT_R32_FLOAT, &sup);
    D3D11_FEATURE_DATA_D3D11_OPTIONS2 o2 = {};
    UINT sup2 = 0;
    D3D11_FEATURE_DATA_FORMAT_SUPPORT2 fs2 = { DXGI_FORMAT_R32_FLOAT, 0 };
    g_dev->CheckFeatureSupport(D3D11_FEATURE_FORMAT_SUPPORT2, &fs2, sizeof(fs2));
    sup2 = fs2.OutFormatSupport2;
    printf("R32_FLOAT typed UAV load: %s\n", (sup2 & D3D11_FORMAT_SUPPORT2_UAV_TYPED_LOAD) ? "yes" : "NO");
    (void)sup; (void)o2;

    const char* names[] = { "obs_main", "prep_main", "centre_main", "div_main", "gs_main", "vel_main" };
    ID3D11ComputeShader* cs[6];
    for (int i = 0; i < 6; ++i) { cs[i] = Cs(names[i]); if (!cs[i]) return 1; }

    // ---- inputs
    std::vector<char> rmapB = ReadFile(real + "river_map.f32");
    std::vector<char> depthB = ReadFile(real + "depth.f32");
    std::vector<char> sceneB = ReadFile(real + "scene_cb.bin");
    std::vector<char> objB = ReadFile(terr + "cb_216_VS_5.bin");
    std::vector<char> matB = ReadFile(terr + "cb_216_VS_4.bin");
    std::vector<char> tileB = ReadFile(terr + "tex_80992_m0_s0.bin");
    std::vector<char> atlasB = ReadFile(terr + "tex_80989_m0_s0.bin");
    if (rmapB.empty() || depthB.empty() || sceneB.empty() || objB.empty() || matB.empty() || tileB.empty() || atlasB.empty()) return 1;
    const UINT DW = 960, DH = 540;

    Tex tile = Make(128, 128, DXGI_FORMAT_B8G8R8A8_UNORM, true, false, tileB.data(), 128 * 4);
    Tex atlas = Make(1024, 2048, DXGI_FORMAT_R16_UNORM, true, false, atlasB.data(), 1024 * 2);
    Tex rmap = Make(RN, RN, DXGI_FORMAT_R32G32B32A32_FLOAT, true, false, rmapB.data(), RN * 16);
    Tex depth = Make(DW, DH, DXGI_FORMAT_R32_FLOAT, true, false, depthB.data(), DW * 4);

    Tex bed = Make(RN, RN, DXGI_FORMAT_R32_FLOAT, true, true, nullptr, 0);
    Tex obsMax = Make(RN, RN, DXGI_FORMAT_R32_UINT, false, true, nullptr, 0);
    Tex geom = Make(RN, RN, DXGI_FORMAT_R16G16B16A16_FLOAT, true, true, nullptr, 0);
    Tex p = Make(RN, RN, DXGI_FORMAT_R32_FLOAT, true, true, nullptr, 0);
    Tex rhs = Make(RN, RN, DXGI_FORMAT_R32G32B32A32_FLOAT, true, true, nullptr, 0);
    Tex flow = Make(RN, RN, DXGI_FORMAT_R16G16B16A16_FLOAT, true, true, nullptr, 0);

    D3D11_BUFFER_DESC sb = {};
    sb.ByteWidth = RN * RN * 8; sb.StructureByteStride = 8; sb.BindFlags = D3D11_BIND_UNORDERED_ACCESS; sb.MiscFlags = D3D11_RESOURCE_MISC_BUFFER_STRUCTURED;
    ID3D11Buffer* obsStateB = nullptr; g_dev->CreateBuffer(&sb, nullptr, &obsStateB);
    D3D11_UNORDERED_ACCESS_VIEW_DESC ud = {};
    ud.Format = DXGI_FORMAT_UNKNOWN; ud.ViewDimension = D3D11_UAV_DIMENSION_BUFFER; ud.Buffer.NumElements = RN * RN;
    ID3D11UnorderedAccessView* obsStateU = nullptr; g_dev->CreateUnorderedAccessView(obsStateB, &ud, &obsStateU);
    int init[2] = { 0x7fffffff, 0x7fffffff };
    D3D11_BUFFER_DESC bd = {}; bd.ByteWidth = 8; bd.BindFlags = D3D11_BIND_UNORDERED_ACCESS;
    D3D11_SUBRESOURCE_DATA isd = { init, 0, 0 };
    ID3D11Buffer* centreB = nullptr; g_dev->CreateBuffer(&bd, &isd, &centreB);
    D3D11_UNORDERED_ACCESS_VIEW_DESC cud = {}; cud.Format = DXGI_FORMAT_R32_SINT; cud.ViewDimension = D3D11_UAV_DIMENSION_BUFFER; cud.Buffer.NumElements = 2;
    ID3D11UnorderedAccessView* centreU = nullptr; g_dev->CreateUnorderedAccessView(centreB, &cud, &centreU);

    ID3D11Buffer* cbScene = Cb(sceneB.data(), (UINT)sceneB.size());
    ID3D11Buffer* cbObj = Cb(objB.data(), (UINT)objB.size());
    ID3D11Buffer* cbMat = Cb(matB.data(), (UINT)matB.size());
    float rp[16] = { 0.5f, 9.81f, 0.08f, 0.0f,  1.6f, 0.004f, 0, 0,  0.30f, 3.0f, 4.0f, 1.0f,  0.8f, 4.0f, 3600.0f, 0 };
    ID3D11Buffer* cbRiver = Cb(rp, sizeof(rp));
    D3D11_SAMPLER_DESC smd = {};
    smd.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR; smd.AddressU = smd.AddressV = smd.AddressW = D3D11_TEXTURE_ADDRESS_WRAP; smd.MaxLOD = D3D11_FLOAT32_MAX;
    ID3D11SamplerState* smp = nullptr; g_dev->CreateSamplerState(&smd, &smp);

    g_ctx->CSSetConstantBuffers(2, 1, &cbScene);
    g_ctx->CSSetConstantBuffers(6, 1, &cbObj);
    g_ctx->CSSetConstantBuffers(7, 1, &cbMat);
    g_ctx->CSSetConstantBuffers(8, 1, &cbRiver);
    g_ctx->CSSetSamplers(4, 1, &smp);

    // ---- GPU timing
    D3D11_QUERY_DESC qd = { D3D11_QUERY_TIMESTAMP_DISJOINT, 0 };
    ID3D11Query* dj = nullptr; g_dev->CreateQuery(&qd, &dj);
    qd.Query = D3D11_QUERY_TIMESTAMP;
    ID3D11Query* tq[8] = {};
    for (int i = 0; i < 8; ++i) g_dev->CreateQuery(&qd, &tq[i]);

    auto Run = [&](int stage, UINT gx, UINT gy)
    {
        g_ctx->Dispatch(gx, gy, 1);
        (void)stage;
    };
    auto Unbind = [&]()
    {
        ID3D11UnorderedAccessView* nu[8] = {};
        ID3D11ShaderResourceView* ns[6] = {};
        g_ctx->CSSetUnorderedAccessViews(0, 8, nu, nullptr);
        g_ctx->CSSetShaderResources(0, 6, ns);
    };
    auto SetColour = [&](float c) { rp[3] = c; g_ctx->UpdateSubresource(cbRiver, 0, nullptr, rp, 0, 0); };
    bool timedNow = false;
    auto Stamp = [&](int i) { if (timedNow) g_ctx->End(tq[i]); };

    auto RunAll = [&]()
    {
    if (timedNow) g_ctx->Begin(dj);
    Stamp(0);
    // obs_main: one thread per 2x2 depth pixels
    {
        ID3D11ShaderResourceView* srv[6] = { rmap.s, depth.s, nullptr, nullptr, tile.s, atlas.s };
        ID3D11UnorderedAccessView* uav[8] = { nullptr, obsMax.u, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr };
        g_ctx->CSSetShaderResources(0, 6, srv);
        g_ctx->CSSetUnorderedAccessViews(0, 8, uav, nullptr);
        g_ctx->CSSetShader(cs[0], nullptr, 0);
        Run(0, (DW / 2 + 7) / 8, (DH / 2 + 7) / 8);
        Unbind();
    }
    Stamp(1);
    // prep_main
    {
        ID3D11ShaderResourceView* srv[6] = { rmap.s, nullptr, nullptr, nullptr, tile.s, atlas.s };
        ID3D11UnorderedAccessView* uav[8] = { bed.u, obsMax.u, geom.u, p.u, nullptr, obsStateU, centreU, nullptr };
        g_ctx->CSSetShaderResources(0, 6, srv);
        g_ctx->CSSetUnorderedAccessViews(0, 8, uav, nullptr);
        g_ctx->CSSetShader(cs[1], nullptr, 0);
        Run(1, RN / 8, RN / 8);
        Unbind();
        g_ctx->CSSetUnorderedAccessViews(6, 1, &centreU, nullptr);
        g_ctx->CSSetShader(cs[2], nullptr, 0);
        Run(2, 1, 1);
        Unbind();
    }
    Stamp(2);
    // div_main
    {
        ID3D11ShaderResourceView* srv[6] = { nullptr, nullptr, geom.s, nullptr, nullptr, nullptr };
        ID3D11UnorderedAccessView* uav[8] = { nullptr, nullptr, nullptr, p.u, rhs.u, nullptr, nullptr, nullptr };
        g_ctx->CSSetShaderResources(0, 6, srv);
        g_ctx->CSSetUnorderedAccessViews(0, 8, uav, nullptr);
        g_ctx->CSSetShader(cs[3], nullptr, 0);
        Run(3, RN / 8, RN / 8);
        Unbind();
    }
    Stamp(3);
    // gs_main x iters (2 colours each)
    {
        // p (u3) is written, rhs is read through its SRV: rhs.u must be unbound while rhs.s is bound
        ID3D11ShaderResourceView* srv[6] = { nullptr, nullptr, nullptr, rhs.s, nullptr, nullptr };
        ID3D11UnorderedAccessView* uav[8] = { nullptr, nullptr, nullptr, p.u, nullptr, nullptr, nullptr, nullptr };
        g_ctx->CSSetShaderResources(0, 6, srv);
        g_ctx->CSSetUnorderedAccessViews(0, 8, uav, nullptr);
        g_ctx->CSSetShader(cs[4], nullptr, 0);
        for (int it = 0; it < iters; ++it)
            for (int c = 0; c < 2; ++c)
            {
                SetColour((float)c);
                Run(4, RN / 8, RN / 8);
            }
        Unbind();
    }
    Stamp(4);
    // vel_main
    {
        ID3D11ShaderResourceView* srv[6] = { nullptr, nullptr, geom.s, nullptr, nullptr, nullptr };
        ID3D11UnorderedAccessView* uav[8] = { nullptr, nullptr, nullptr, p.u, nullptr, nullptr, nullptr, flow.u };
        g_ctx->CSSetShaderResources(0, 6, srv);
        g_ctx->CSSetUnorderedAccessViews(0, 8, uav, nullptr);
        g_ctx->CSSetShader(cs[5], nullptr, 0);
        Run(5, RN / 8, RN / 8);
        Unbind();
    }
    Stamp(5);
    if (timedNow) g_ctx->End(dj);
    g_ctx->Flush();
    };
    RunAll();   // warm-up (shader JIT, clocks) and the run that is dumped

    // ---- dumps (texel order)
    Dump(outDir, "bed.f32", Readback(bed, DXGI_FORMAT_R32_FLOAT, 1));
    Dump(outDir, "geom.f32", Readback(geom, DXGI_FORMAT_R16G16B16A16_FLOAT, 4));
    Dump(outDir, "p.f32", Readback(p, DXGI_FORMAT_R32_FLOAT, 1));
    Dump(outDir, "rhs.f32", Readback(rhs, DXGI_FORMAT_R32G32B32A32_FLOAT, 4));
    Dump(outDir, "flow.f32", Readback(flow, DXGI_FORMAT_R16G16B16A16_FLOAT, 4));
    std::vector<float> fv = Readback(flow, DXGI_FORMAT_R16G16B16A16_FLOAT, 4);
    int bad = 0;
    for (float v : fv) if (!(v == v) || fabsf(v) > 1e4f) ++bad;
    printf("NaN / huge values in flow: %d\n", bad);

    // timing run: same passes again on the warm GPU (the state persists, as it does frame to frame in the plugin)
    timedNow = true;
    RunAll();
    D3D11_QUERY_DATA_TIMESTAMP_DISJOINT dd = {};
    while (g_ctx->GetData(dj, &dd, sizeof(dd), 0) != S_OK) {}
    UINT64 t[6];
    for (int i = 0; i < 6; ++i) while (g_ctx->GetData(tq[i], &t[i], 8, 0) != S_OK) {}
    auto ms = [&](int a, int b) { return dd.Disjoint ? -1.0 : double(t[b] - t[a]) / double(dd.Frequency) * 1000.0; };
    printf("GPU ms (warm): obstacles %.3f, prep %.3f, div %.3f, solve %d iterations %.3f (%.4f ms/iteration), velocity %.3f, total %.3f\n",
        ms(0, 1), ms(1, 2), ms(2, 3), iters, ms(3, 4), ms(3, 4) / iters, ms(4, 5), ms(0, 5));
    printf("a frame with 12 iterations: %.3f ms\n", ms(0, 1) + ms(1, 2) + ms(2, 3) + 12 * ms(3, 4) / iters + ms(4, 5));
    printf("dump written to %s\n", outDir.c_str());
    return bad ? 2 : 0;
}
