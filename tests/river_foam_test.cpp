// GPU test for the travelling foam (ADR-0037 amendment 33): the synthetic channel of tests/river_swirl_ref.py (two boulders, a
// groyne, the steady current), with the plugin's pass order every frame: swirling flow (river_swirl_cs.hlsl), foam and its source
// (river_foam_cs.hlsl), then the rafts (river_foamraft_cs.hlsl: emit, move, bins + far map). After 20 s and 45 s it draws the river
// from above with the surface shader's foam (tests/river_foam_view_cs.hlsl -> RaftFoamAt) into images for the eye, and reports the
// rafts (born, alive, bins full) and the GPU time of the raft passes. tests/river_foam_png.py turns the images into PNGs and checks
// that the foam travels (it reaches far downstream of the boulders), stays thin (it covers little of the water) and is no blob.
// Build + run: tests\run_foam_test.bat

#include <d3d11.h>
#include <d3dcompiler.h>
#include <dxgi.h>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <string>
#include <vector>

#pragma comment(lib, "d3d11.lib")
#pragma comment(lib, "d3dcompiler.lib")
#pragma comment(lib, "dxgi.lib")

static ID3D11Device* g_dev = nullptr;
static ID3D11DeviceContext* g_ctx = nullptr;
static const UINT RN = 256;
static const UINT RAFT_N = 131072;
static const UINT BIN_N = 512, BIN_K = 16;
static const UINT FAR_N = 512;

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

static ID3D11ComputeShader* Cs(const wchar_t* file, const char* entry, const D3D_SHADER_MACRO* defs = nullptr)
{
    static CommonInclude inc;
    ID3DBlob* b = nullptr;
    ID3DBlob* e = nullptr;
    if (FAILED(D3DCompileFromFile(file, defs, &inc, entry, "cs_5_0", D3DCOMPILE_OPTIMIZATION_LEVEL3 | D3DCOMPILE_WARNINGS_ARE_ERRORS, 0,
            &b, &e)))
    {
        printf("compile failed %ls %s\n%s\n", file, entry, e ? (const char*)e->GetBufferPointer() : "");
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

static Tex Make(DXGI_FORMAT f, UINT w = RN, UINT h = RN, const void* init = nullptr, UINT pitch = 0)
{
    Tex r;
    D3D11_TEXTURE2D_DESC td = {};
    td.Width = w; td.Height = h; td.MipLevels = 1; td.ArraySize = 1; td.Format = f; td.SampleDesc.Count = 1;
    td.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS;
    D3D11_SUBRESOURCE_DATA sd = { init, pitch, 0 };
    if (FAILED(g_dev->CreateTexture2D(&td, init ? &sd : nullptr, &r.t))) { printf("CreateTexture2D failed (fmt %d)\n", (int)f); exit(1); }
    g_dev->CreateShaderResourceView(r.t, nullptr, &r.s);
    g_dev->CreateUnorderedAccessView(r.t, nullptr, &r.u);
    return r;
}

struct Buf
{
    ID3D11Buffer* b = nullptr;
    ID3D11ShaderResourceView* s = nullptr;
    ID3D11UnorderedAccessView* u = nullptr;
};

static Buf MakeBuf(UINT count, UINT stride)
{
    Buf r;
    D3D11_BUFFER_DESC bd = {};
    bd.ByteWidth = count * stride;
    bd.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS;
    bd.MiscFlags = D3D11_RESOURCE_MISC_BUFFER_STRUCTURED;
    bd.StructureByteStride = stride;
    if (FAILED(g_dev->CreateBuffer(&bd, nullptr, &r.b))) { printf("CreateBuffer failed\n"); exit(1); }
    g_dev->CreateShaderResourceView(r.b, nullptr, &r.s);
    g_dev->CreateUnorderedAccessView(r.b, nullptr, &r.u);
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

static std::vector<char> RawBuf(ID3D11Buffer* b)
{
    D3D11_BUFFER_DESC bd = {};
    b->GetDesc(&bd);
    bd.Usage = D3D11_USAGE_STAGING; bd.BindFlags = 0; bd.CPUAccessFlags = D3D11_CPU_ACCESS_READ; bd.MiscFlags = 0; bd.StructureByteStride = 0;
    ID3D11Buffer* st = nullptr;
    g_dev->CreateBuffer(&bd, nullptr, &st);
    g_ctx->CopyResource(st, b);
    D3D11_MAPPED_SUBRESOURCE m = {};
    g_ctx->Map(st, 0, D3D11_MAP_READ, 0, &m);
    std::vector<char> out((const char*)m.pData, (const char*)m.pData + bd.ByteWidth);
    g_ctx->Unmap(st, 0);
    st->Release();
    return out;
}

static void SaveImage(Tex& t, UINT w, UINT h, const std::string& path)
{
    D3D11_TEXTURE2D_DESC td = {};
    t.t->GetDesc(&td);
    td.Usage = D3D11_USAGE_STAGING; td.BindFlags = 0; td.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    ID3D11Texture2D* st = nullptr;
    g_dev->CreateTexture2D(&td, nullptr, &st);
    g_ctx->CopyResource(st, t.t);
    D3D11_MAPPED_SUBRESOURCE m = {};
    g_ctx->Map(st, 0, D3D11_MAP_READ, 0, &m);
    FILE* f = fopen(path.c_str(), "wb");
    for (UINT y = 0; y < h; ++y) fwrite((const char*)m.pData + (size_t)y * m.RowPitch, 4, w, f);
    fclose(f);
    g_ctx->Unmap(st, 0);
    st->Release();
}

int main(int argc, char** argv)
{
    std::string dir = argc > 1 ? argv[1] : ".";
    const float dt = 1.0f / 30.0f;

    IDXGIFactory1* fac = nullptr; CreateDXGIFactory1(__uuidof(IDXGIFactory1), (void**)&fac);
    IDXGIAdapter1* best = nullptr; SIZE_T mem = 0;
    for (UINT i = 0;; ++i) { IDXGIAdapter1* a; if (fac->EnumAdapters1(i, &a) != S_OK) break; DXGI_ADAPTER_DESC1 d; a->GetDesc1(&d); if (d.DedicatedVideoMemory > mem) { mem = d.DedicatedVideoMemory; best = a; } }
    DXGI_ADAPTER_DESC1 ad; best->GetDesc1(&ad);
    wprintf(L"adapter: %s\n", ad.Description);
    D3D_FEATURE_LEVEL fl = D3D_FEATURE_LEVEL_11_0;
    if (FAILED(D3D11CreateDevice(best, D3D_DRIVER_TYPE_UNKNOWN, nullptr, 0, &fl, 1, D3D11_SDK_VERSION, &g_dev, nullptr, &g_ctx))) return 1;

    const wchar_t* swirlFile = L"src\\shaders\\custom\\river_swirl_cs.hlsl";
    const char* swNames[] = { "base_main", "face_main", "adv_main", "curl_main", "conf_main", "div_main", "gs_main", "fin_main", "out_main" };
    ID3D11ComputeShader* sw[9];
    for (int i = 0; i < 9; ++i) { sw[i] = Cs(swirlFile, swNames[i]); if (!sw[i]) return 1; }
    ID3D11ComputeShader* foamCs = Cs(L"src\\shaders\\custom\\river_foam_cs.hlsl", "main");
    const D3D_SHADER_MACRO centre[] = { { "MGSVCS_RAFT_CENTRE", "float2(52.0, 64.0)" }, { nullptr, nullptr } };
    ID3D11ComputeShader* emitCs = Cs(L"src\\shaders\\custom\\river_foamraft_cs.hlsl", "emit_main", centre);
    ID3D11ComputeShader* moveCs = Cs(L"src\\shaders\\custom\\river_foamraft_cs.hlsl", "move_main", centre);
    ID3D11ComputeShader* binCs = Cs(L"src\\shaders\\custom\\river_foamraft_cs.hlsl", "bin_main", centre);
    ID3D11ComputeShader* viewCs = Cs(L"tests\\river_foam_view_cs.hlsl", "main");
    if (!foamCs || !emitCs || !moveCs || !binCs || !viewCs) return 1;

    // ---- inputs (tests/river_swirl_ref.py prepare)
    std::vector<char> geomB = ReadFile(dir + "\\swirl_geom.f32");
    std::vector<char> flowB = ReadFile(dir + "\\swirl_steady.f16");
    std::vector<char> parB = ReadFile(dir + "\\swirl_params.txt");
    if (geomB.size() != RN * RN * 16 || flowB.size() != RN * RN * 8 || parB.empty()) { printf("run: python -I tests\\river_swirl_ref.py prepare <dir>\n"); return 1; }
    std::map<std::string, float> P;
    {
        std::string s(parB.begin(), parB.end());
        size_t pos = 0;
        while (pos < s.size())
        {
            size_t e = s.find('\n', pos);
            std::string line = s.substr(pos, e == std::string::npos ? std::string::npos : e - pos);
            size_t sp = line.find(' ');
            if (sp != std::string::npos) P[line.substr(0, sp)] = (float)atof(line.substr(sp + 1).c_str());
            if (e == std::string::npos) break;
            pos = e + 1;
        }
    }
    Tex geom = Make(DXGI_FORMAT_R32G32B32A32_FLOAT, RN, RN, geomB.data(), RN * 16);
    Tex steady = Make(DXGI_FORMAT_R16G16B16A16_FLOAT, RN, RN, flowB.data(), RN * 8);
    Tex base = Make(DXGI_FORMAT_R32G32B32A32_FLOAT), face = Make(DXGI_FORMAT_R32G32B32A32_FLOAT);
    Tex mid[2] = { Make(DXGI_FORMAT_R32G32_FLOAT), Make(DXGI_FORMAT_R32G32_FLOAT) };
    Tex vort = Make(DXGI_FORMAT_R32_FLOAT), rhs = Make(DXGI_FORMAT_R32_FLOAT), p = Make(DXGI_FORMAT_R32_FLOAT);
    Tex vel = Make(DXGI_FORMAT_R32G32B32A32_FLOAT), flow = Make(DXGI_FORMAT_R16G16B16A16_FLOAT);
    Tex state[2] = { Make(DXGI_FORMAT_R32G32B32A32_FLOAT), Make(DXGI_FORMAT_R32G32B32A32_FLOAT) };
    Tex foam[2] = { Make(DXGI_FORMAT_R32_FLOAT), Make(DXGI_FORMAT_R32_FLOAT) };
    Tex src = Make(DXGI_FORMAT_R32_FLOAT);
    Tex wave = Make(DXGI_FORMAT_R32G32B32A32_FLOAT, 512, 512);
    Tex farMap = Make(DXGI_FORMAT_R32_UINT, FAR_N, FAR_N);
    Buf rafts = MakeBuf(RAFT_N * 2, 16), head = MakeBuf(4, 4), stats = MakeBuf(4, 4), bins = MakeBuf(2 + BIN_N * BIN_N * (1 + BIN_K), 4);
    const float zero4[4] = { 0, 0, 0, 0 };
    const UINT zeroU[4] = { 0, 0, 0, 0 };
    g_ctx->ClearUnorderedAccessViewFloat(state[0].u, zero4);
    g_ctx->ClearUnorderedAccessViewFloat(state[1].u, zero4);
    g_ctx->ClearUnorderedAccessViewFloat(p.u, zero4);
    g_ctx->ClearUnorderedAccessViewFloat(foam[0].u, zero4);
    g_ctx->ClearUnorderedAccessViewFloat(foam[1].u, zero4);
    g_ctx->ClearUnorderedAccessViewFloat(wave.u, zero4);
    g_ctx->ClearUnorderedAccessViewUint(rafts.u, zeroU);
    g_ctx->ClearUnorderedAccessViewUint(head.u, zeroU);

    // b2: Fox's scene constants, only the view matrix matters (eye at window cell 128 -> lo = (0, 0))
    float scene[30 * 4] = {};
    const float eye[3] = { 64.25f, 10.0f, 64.25f };
    float* view = scene + 8 * 4;
    view[0] = 1; view[3] = -eye[0];
    view[5] = 1; view[7] = -eye[1];
    view[10] = 1; view[11] = -eye[2];
    ID3D11Buffer* sceneCb = Cb(scene, sizeof(scene));
    // b8: cRiverSim (r0..r18), two copies for the sweep colours; refreshed every frame (r4.w time, r5.x frame)
    float rc[2][76] = {};
    auto fillRc = [&](int frameNo)
    {
        for (int col = 0; col < 2; ++col)
        {
            float* r = rc[col];
            r[0] = P["cell"]; r[1] = P["gravity"]; r[2] = P["min_depth"]; r[3] = (float)col;
            r[4] = P["omega"]; r[5] = P["kappa"];
            r[10] = P["bern_scale"];
            r[13] = P["speed_cap"];
            r[19] = frameNo * dt;           // r4.w time
            r[20] = (float)frameNo;         // r5.x frame
            r[21] = dt;                     // r5.y
            r[25] = 1.2f;                   // r6.y foam decay (s)
            r[26] = 1.0f;                   // r6.z foam source
            r[72] = 1.0f;                   // r18: x pattern jump, y rafts amount, z fade time (s), w size
            r[73] = getenv("FOAM_AMOUNT") ? (float)atof(getenv("FOAM_AMOUNT")) : 1.0f;
            r[74] = getenv("FOAM_LIFE") ? (float)atof(getenv("FOAM_LIFE")) : 25.0f;
            r[75] = getenv("FOAM_SIZE") ? (float)atof(getenv("FOAM_SIZE")) : 1.0f;
        }
    };
    fillRc(0);
    ID3D11Buffer* riverCb[2] = { Cb(rc[0], sizeof(rc[0])), Cb(rc[1], sizeof(rc[1])) };
    float swc[8] = { P["shed"], P["tau"], P["eps"], P["visc"], P["frac"], P["dip"], P["strouhal"], P["blob"] };
    ID3D11Buffer* swirlCb = Cb(swc, sizeof(swc));
    const int iters = (int)P["iters"];

    ID3D11ShaderResourceView* nullS[16] = {};
    ID3D11UnorderedAccessView* nullU[5] = {};
    auto run = [&](ID3D11ComputeShader* cs, std::vector<std::pair<int, ID3D11ShaderResourceView*>> srvs,
                   std::vector<std::pair<int, ID3D11UnorderedAccessView*>> uavs, UINT gx, UINT gy)
    {
        for (auto& sv : srvs) g_ctx->CSSetShaderResources(sv.first, 1, &sv.second);
        for (auto& uv : uavs) g_ctx->CSSetUnorderedAccessViews(uv.first, 1, &uv.second, nullptr);
        g_ctx->CSSetShader(cs, nullptr, 0);
        g_ctx->Dispatch(gx, gy, 1);
        g_ctx->CSSetShaderResources(0, 16, nullS);
        g_ctx->CSSetUnorderedAccessViews(0, 5, nullU, nullptr);
    };
    g_ctx->CSSetConstantBuffers(2, 1, &sceneCb);
    g_ctx->CSSetConstantBuffers(10, 1, &swirlCb);
    int cur = 0, fcur = 0;
    const UINT g256 = RN / 8, gR = RAFT_N / 64;
    ID3D11Query* dj = nullptr; ID3D11Query* t0 = nullptr; ID3D11Query* t1 = nullptr;
    D3D11_QUERY_DESC qd = { D3D11_QUERY_TIMESTAMP_DISJOINT, 0 };
    g_dev->CreateQuery(&qd, &dj);
    qd.Query = D3D11_QUERY_TIMESTAMP;
    g_dev->CreateQuery(&qd, &t0); g_dev->CreateQuery(&qd, &t1);
    double gpuMs = 0.0;
    int timed = 0;
    auto frame = [&](int frameNo, bool timeIt)
    {
        fillRc(frameNo);
        g_ctx->UpdateSubresource(riverCb[0], 0, nullptr, rc[0], 0, 0);
        g_ctx->UpdateSubresource(riverCb[1], 0, nullptr, rc[1], 0, 0);
        // swirling flow (as tests/river_swirl_test.cpp)
        int prev = cur, next = 1 - cur;
        g_ctx->CSSetConstantBuffers(8, 1, &riverCb[0]);
        run(sw[0], { { 2, geom.s }, { 6, steady.s }, { 7, state[prev].s } }, { { 0, base.u } }, g256, g256);
        run(sw[1], { { 2, geom.s }, { 7, state[prev].s }, { 8, base.s } }, { { 0, face.u } }, g256, g256);
        run(sw[2], { { 2, geom.s }, { 8, base.s }, { 9, face.s } }, { { 0, mid[0].u } }, g256, g256);
        run(sw[3], { { 2, geom.s }, { 10, mid[0].s } }, { { 0, vort.u } }, g256, g256);
        run(sw[4], { { 2, geom.s }, { 8, base.s }, { 10, mid[0].s }, { 11, vort.s } }, { { 0, mid[1].u } }, g256, g256);
        run(sw[5], { { 2, geom.s }, { 7, state[prev].s }, { 10, mid[1].s } }, { { 0, rhs.u }, { 1, p.u } }, g256, g256);
        for (int it = 0; it < iters; ++it)
            for (int col = 0; col < 2; ++col)
            {
                g_ctx->CSSetConstantBuffers(8, 1, &riverCb[col]);
                run(sw[6], { { 2, geom.s }, { 12, rhs.s } }, { { 1, p.u } }, g256, g256);
            }
        g_ctx->CSSetConstantBuffers(8, 1, &riverCb[0]);
        run(sw[7], { { 2, geom.s }, { 6, steady.s }, { 8, base.s }, { 10, mid[1].s } }, { { 0, vel.u }, { 1, p.u }, { 2, state[next].u } }, g256, g256);
        run(sw[8], { { 2, geom.s }, { 6, steady.s }, { 13, vel.s } }, { { 0, flow.u } }, g256, g256);
        cur = next;
        // foam and its source (river_foam_cs.hlsl)
        int fp = fcur, fn = 1 - fcur;
        run(foamCs, { { 2, geom.s }, { 6, flow.s }, { 7, foam[fp].s }, { 8, wave.s } }, { { 0, foam[fn].u }, { 1, src.u } }, g256, g256);
        fcur = fn;
        // the rafts
        if (timeIt) { g_ctx->Begin(dj); g_ctx->End(t0); }
        g_ctx->ClearUnorderedAccessViewUint(stats.u, zeroU);
        run(emitCs, { { 2, geom.s }, { 6, flow.s }, { 10, src.s }, { 12, farMap.s } }, { { 0, rafts.u }, { 1, head.u }, { 2, stats.u } }, g256, g256);
        run(moveCs, { { 2, geom.s }, { 6, flow.s } }, { { 0, rafts.u }, { 2, stats.u } }, gR, 1);
        g_ctx->ClearUnorderedAccessViewUint(bins.u, zeroU);
        g_ctx->ClearUnorderedAccessViewUint(farMap.u, zeroU);
        run(binCs, { { 11, rafts.s } }, { { 2, stats.u }, { 3, bins.u }, { 4, farMap.u } }, gR, 1);
        if (timeIt)
        {
            g_ctx->End(t1); g_ctx->End(dj);
            D3D11_QUERY_DATA_TIMESTAMP_DISJOINT d; UINT64 a, b;
            while (g_ctx->GetData(dj, &d, sizeof(d), 0) != S_OK) {}
            while (g_ctx->GetData(t0, &a, sizeof(a), 0) != S_OK) {}
            while (g_ctx->GetData(t1, &b, sizeof(b), 0) != S_OK) {}
            if (!d.Disjoint) { gpuMs += (double)(b - a) / (double)d.Frequency * 1000.0; ++timed; }
        }
    };

    // images: x0, z0, pixel (m), w, h, tag
    struct Shot { float x0, z0, px; UINT w, h; const char* tag; float farOnly; };
    const Shot shots[] = {
        { 26.0f, 56.0f, 0.02f, 3200, 800, "overview", 0.0f },        // 64 x 16 m: both boulders, the groyne (near window to x 77)
        { 30.6f, 64.6f, 0.0025f, 1600, 1000, "zoom_rock1", 0.0f },    // 4 x 2.5 m just behind the first boulder
        { 38.0f, 63.5f, 0.004f, 1500, 1200, "zoom_down", 0.0f },      // 6 x 4.8 m, 8-14 m downstream of it
        { 26.0f, 56.0f, 0.04f, 1600, 400, "far_map", 1.0f },          // the far coverage map alone (beyond the near window)
    };
    Tex img = Make(DXGI_FORMAT_R8G8B8A8_UNORM, 3200, 1200);
    auto shoot = [&](int sec)
    {
        for (const Shot& s : shots)
        {
            float vv[12] = { s.x0, s.z0, s.px, rc[0][74], -0.55f, 0.55f, 0.35f, s.farOnly, (float)s.w, (float)s.h, 0.0f, 0.0f };
            ID3D11Buffer* vcb = Cb(vv, sizeof(vv));
            g_ctx->CSSetConstantBuffers(8, 1, &riverCb[0]);
            g_ctx->CSSetConstantBuffers(11, 1, &vcb);
            g_ctx->CSSetShaderResources(23, 1, &rafts.s);
            g_ctx->CSSetShaderResources(24, 1, &bins.s);
            g_ctx->CSSetShaderResources(25, 1, &farMap.s);
            run(viewCs, { { 2, geom.s } }, { { 0, img.u } }, (s.w + 7) / 8, (s.h + 7) / 8);
            ID3D11ShaderResourceView* n3[3] = {};
            g_ctx->CSSetShaderResources(23, 3, n3);
            vcb->Release();
            char name[256];
            snprintf(name, sizeof(name), "%s\\foam_%s_%ds_%ux%u.rgba", dir.c_str(), s.tag, sec, s.w, s.h);
            // the image texture is 3200 wide: copy row by row from its top-left
            D3D11_TEXTURE2D_DESC td = {};
            img.t->GetDesc(&td);
            td.Usage = D3D11_USAGE_STAGING; td.BindFlags = 0; td.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
            ID3D11Texture2D* st = nullptr;
            g_dev->CreateTexture2D(&td, nullptr, &st);
            g_ctx->CopyResource(st, img.t);
            D3D11_MAPPED_SUBRESOURCE m = {};
            g_ctx->Map(st, 0, D3D11_MAP_READ, 0, &m);
            FILE* f = fopen(name, "wb");
            for (UINT y = 0; y < s.h; ++y) fwrite((const char*)m.pData + (size_t)y * m.RowPitch, 4, s.w, f);
            fclose(f);
            g_ctx->Unmap(st, 0);
            st->Release();
        }
    };

    const int total = (int)(45.0f / dt);
    for (int f = 1; f <= total; ++f)
    {
        frame(f, (f % 60) == 30);
        int sec = (int)lroundf(f * dt);
        if (f == (int)(20.0f / dt) || f == total)
        {
            std::vector<char> sv = RawBuf(stats.b);
            std::vector<char> hv = RawBuf(head.b);
            const UINT* s = (const UINT*)sv.data();
            printf("t = %2d s: rafts born so far %u, alive %u; this frame born %u, bin slots dropped %u, fullest bin %u\n", sec,
                ((const UINT*)hv.data())[0], s[1], s[0], s[2], s[3]);
            shoot(sec);
        }
    }
    // finite positions
    {
        std::vector<char> rv = RawBuf(rafts.b);
        const float* r = (const float*)rv.data();
        UINT bad = 0, alive = 0;
        for (UINT i = 0; i < RAFT_N; ++i)
        {
            if (!(r[i * 8 + 4] > 0.0f)) continue;
            ++alive;
            for (int k = 0; k < 8; ++k) if (!std::isfinite(r[i * 8 + k])) { ++bad; break; }
        }
        printf("rafts alive %u, non-finite %u\n", alive, bad);
        if (bad) return 1;
    }
    printf("GPU time per frame (raft passes: emit, move, bins + far): %.3f ms (mean of %d samples)\n", timed ? gpuMs / timed : -1.0, timed);
    return 0;
}
