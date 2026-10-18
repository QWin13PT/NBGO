// GPU test for river v3 swirling flow (ADR-0037 amendment 27): runs src/shaders/custom/river_swirl_cs.hlsl on the synthetic
// channel of tests/river_swirl_ref.py (two boulders, a groyne, the steady current from the reference) with the plugin's pass
// order, dumps the state and the flow texture after N frames, then keeps going and reports what a long run does (eddies behind
// the first boulder, speeds) and the GPU time per frame. tests/river_swirl_ref.py check <dir> compares the dump.
// Build + run: tests\run_swirl_test.bat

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
    if (FAILED(D3DCompileFromFile(L"src\\shaders\\custom\\river_swirl_cs.hlsl", nullptr, &inc, entry, "cs_5_0",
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

static Tex Make(DXGI_FORMAT f, const void* init = nullptr, UINT pitch = 0)
{
    Tex r;
    D3D11_TEXTURE2D_DESC td = {};
    td.Width = RN; td.Height = RN; td.MipLevels = 1; td.ArraySize = 1; td.Format = f; td.SampleDesc.Count = 1;
    td.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS;
    D3D11_SUBRESOURCE_DATA sd = { init, pitch, 0 };
    if (FAILED(g_dev->CreateTexture2D(&td, init ? &sd : nullptr, &r.t))) { printf("CreateTexture2D failed (fmt %d)\n", (int)f); exit(1); }
    g_dev->CreateShaderResourceView(r.t, nullptr, &r.s);
    g_dev->CreateUnorderedAccessView(r.t, nullptr, &r.u);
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

// raw texture bytes (staging copy)
static std::vector<char> Raw(Tex& t, UINT bpp)
{
    D3D11_TEXTURE2D_DESC td = {};
    t.t->GetDesc(&td);
    td.Usage = D3D11_USAGE_STAGING; td.BindFlags = 0; td.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    ID3D11Texture2D* st = nullptr;
    g_dev->CreateTexture2D(&td, nullptr, &st);
    g_ctx->CopyResource(st, t.t);
    D3D11_MAPPED_SUBRESOURCE m = {};
    g_ctx->Map(st, 0, D3D11_MAP_READ, 0, &m);
    std::vector<char> out((size_t)RN * RN * bpp);
    for (UINT y = 0; y < RN; ++y)
        memcpy(out.data() + (size_t)y * RN * bpp, (const char*)m.pData + (size_t)y * m.RowPitch, (size_t)RN * bpp);
    g_ctx->Unmap(st, 0);
    st->Release();
    return out;
}

static void Dump(const std::string& dir, const std::string& name, const std::vector<char>& v)
{
    FILE* f = fopen((dir + "\\" + name).c_str(), "wb");
    fwrite(v.data(), 1, v.size(), f);
    fclose(f);
}

int main(int argc, char** argv)
{
    std::string dir = argc > 1 ? argv[1] : ".";
    int dumpFrame = argc > 2 ? atoi(argv[2]) : 60;
    int longFrames = argc > 3 ? atoi(argv[3]) : 1500;
    const float dt = 1.0f / 60.0f;

    IDXGIFactory1* fac = nullptr; CreateDXGIFactory1(__uuidof(IDXGIFactory1), (void**)&fac);
    IDXGIAdapter1* best = nullptr; SIZE_T mem = 0;
    for (UINT i = 0;; ++i) { IDXGIAdapter1* a; if (fac->EnumAdapters1(i, &a) != S_OK) break; DXGI_ADAPTER_DESC1 d; a->GetDesc1(&d); if (d.DedicatedVideoMemory > mem) { mem = d.DedicatedVideoMemory; best = a; } }
    DXGI_ADAPTER_DESC1 ad; best->GetDesc1(&ad);
    wprintf(L"adapter: %s\n", ad.Description);
    D3D_FEATURE_LEVEL fl = D3D_FEATURE_LEVEL_11_0;
    if (FAILED(D3D11CreateDevice(best, D3D_DRIVER_TYPE_UNKNOWN, nullptr, 0, &fl, 1, D3D11_SDK_VERSION, &g_dev, nullptr, &g_ctx))) return 1;

    const char* names[] = { "base_main", "face_main", "adv_main", "curl_main", "conf_main", "div_main", "gs_main", "fin_main", "out_main" };
    ID3D11ComputeShader* cs[9];
    for (int i = 0; i < 9; ++i) { cs[i] = Cs(names[i]); if (!cs[i]) return 1; }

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
    Tex geom = Make(DXGI_FORMAT_R32G32B32A32_FLOAT, geomB.data(), RN * 16);
    Tex steady = Make(DXGI_FORMAT_R16G16B16A16_FLOAT, flowB.data(), RN * 8);
    Tex base = Make(DXGI_FORMAT_R32G32B32A32_FLOAT), face = Make(DXGI_FORMAT_R32G32B32A32_FLOAT);
    Tex mid[2] = { Make(DXGI_FORMAT_R32G32_FLOAT), Make(DXGI_FORMAT_R32G32_FLOAT) };
    Tex vort = Make(DXGI_FORMAT_R32_FLOAT), rhs = Make(DXGI_FORMAT_R32_FLOAT), p = Make(DXGI_FORMAT_R32_FLOAT);
    Tex vel = Make(DXGI_FORMAT_R32G32B32A32_FLOAT), flow = Make(DXGI_FORMAT_R16G16B16A16_FLOAT);
    Tex state[2] = { Make(DXGI_FORMAT_R32G32B32A32_FLOAT), Make(DXGI_FORMAT_R32G32B32A32_FLOAT) };
    const float zero4[4] = { 0, 0, 0, 0 };
    g_ctx->ClearUnorderedAccessViewFloat(state[0].u, zero4);
    g_ctx->ClearUnorderedAccessViewFloat(state[1].u, zero4);
    g_ctx->ClearUnorderedAccessViewFloat(p.u, zero4);

    // b2: Fox's scene constants, only the view matrix matters (eye at window cell 128 -> lo = (0, 0))
    float scene[30 * 4] = {};
    const float eye[3] = { 64.25f, 10.0f, 64.25f };
    float* view = scene + 8 * 4;
    view[0] = 1; view[3] = -eye[0];
    view[5] = 1; view[7] = -eye[1];
    view[10] = 1; view[11] = -eye[2];
    ID3D11Buffer* sceneCb = Cb(scene, sizeof(scene));
    // b8: cRiverSim (r0..r16), two copies for the sweep colours
    float rc[2][68] = {};
    for (int col = 0; col < 2; ++col)
    {
        float* r = rc[col];
        r[0] = P["cell"]; r[1] = P["gravity"]; r[2] = P["min_depth"]; r[3] = (float)col;
        r[4] = P["omega"]; r[5] = P["kappa"];
        r[10] = P["bern_scale"];
        r[13] = P["speed_cap"];
        r[21] = dt;   // r5.y
    }
    ID3D11Buffer* riverCb[2] = { Cb(rc[0], sizeof(rc[0])), Cb(rc[1], sizeof(rc[1])) };
    float sw[8] = { P["shed"], P["tau"], P["eps"], P["visc"], P["frac"], P["dip"], P["strouhal"], P["blob"] };
    ID3D11Buffer* swirlCb = Cb(sw, sizeof(sw));
    const int iters = (int)P["iters"];

    ID3D11ShaderResourceView* nullS[14] = {};
    ID3D11UnorderedAccessView* nullU[3] = {};
    auto run = [&](int which, std::vector<std::pair<int, ID3D11ShaderResourceView*>> srvs, ID3D11UnorderedAccessView* u0,
                   ID3D11UnorderedAccessView* u1, ID3D11UnorderedAccessView* u2)
    {
        for (auto& sv : srvs) g_ctx->CSSetShaderResources(sv.first, 1, &sv.second);
        ID3D11UnorderedAccessView* u[3] = { u0, u1, u2 };
        g_ctx->CSSetUnorderedAccessViews(0, 3, u, nullptr);
        g_ctx->CSSetShader(cs[which], nullptr, 0);
        g_ctx->Dispatch(RN / 8, RN / 8, 1);
        g_ctx->CSSetShaderResources(0, 14, nullS);
        g_ctx->CSSetUnorderedAccessViews(0, 3, nullU, nullptr);
    };
    g_ctx->CSSetConstantBuffers(2, 1, &sceneCb);
    g_ctx->CSSetConstantBuffers(10, 1, &swirlCb);
    int cur = 0;
    auto frame = [&]()
    {
        int prev = cur, next = 1 - cur;
        g_ctx->CSSetConstantBuffers(8, 1, &riverCb[0]);
        run(0, { { 2, geom.s }, { 6, steady.s }, { 7, state[prev].s } }, base.u, nullptr, nullptr);
        run(1, { { 2, geom.s }, { 7, state[prev].s }, { 8, base.s } }, face.u, nullptr, nullptr);
        run(2, { { 2, geom.s }, { 8, base.s }, { 9, face.s } }, mid[0].u, nullptr, nullptr);
        run(3, { { 2, geom.s }, { 10, mid[0].s } }, vort.u, nullptr, nullptr);
        run(4, { { 2, geom.s }, { 8, base.s }, { 10, mid[0].s }, { 11, vort.s } }, mid[1].u, nullptr, nullptr);
        run(5, { { 2, geom.s }, { 7, state[prev].s }, { 10, mid[1].s } }, rhs.u, p.u, nullptr);
        for (int it = 0; it < iters; ++it)
            for (int col = 0; col < 2; ++col)
            {
                g_ctx->CSSetConstantBuffers(8, 1, &riverCb[col]);
                run(6, { { 2, geom.s }, { 12, rhs.s } }, nullptr, p.u, nullptr);
            }
        g_ctx->CSSetConstantBuffers(8, 1, &riverCb[0]);
        run(7, { { 2, geom.s }, { 6, steady.s }, { 8, base.s }, { 10, mid[1].s } }, vel.u, p.u, state[next].u);
        run(8, { { 2, geom.s }, { 6, steady.s }, { 13, vel.s } }, flow.u, nullptr, nullptr);
        cur = next;
    };

    // probe 6 m behind the first boulder (as the reference)
    const int px = (int)(36.0f / 0.5f), pz = (int)((64.0f + 0.8f + 1.5f * sinf(36.0f / 30.0f)) / 0.5f);
    std::vector<float> probe;
    float maxSp = 0.0f;
    D3D11_QUERY_DESC qd = { D3D11_QUERY_TIMESTAMP_DISJOINT, 0 };
    ID3D11Query* dj = nullptr; g_dev->CreateQuery(&qd, &dj);
    qd.Query = D3D11_QUERY_TIMESTAMP;
    ID3D11Query* t0 = nullptr; ID3D11Query* t1 = nullptr;
    g_dev->CreateQuery(&qd, &t0); g_dev->CreateQuery(&qd, &t1);
    double gpuMs = 0.0;
    int timed = 0;
    for (int f = 1; f <= longFrames; ++f)
    {
        bool timeIt = (f % 100) == 50;
        if (timeIt) { g_ctx->Begin(dj); g_ctx->End(t0); }
        frame();
        if (timeIt)
        {
            g_ctx->End(t1); g_ctx->End(dj);
            D3D11_QUERY_DATA_TIMESTAMP_DISJOINT d; UINT64 a, b;
            while (g_ctx->GetData(dj, &d, sizeof(d), 0) != S_OK) {}
            while (g_ctx->GetData(t0, &a, sizeof(a), 0) != S_OK) {}
            while (g_ctx->GetData(t1, &b, sizeof(b), 0) != S_OK) {}
            if (!d.Disjoint) { gpuMs += (double)(b - a) / (double)d.Frequency * 1000.0; ++timed; }
        }
        if (f == dumpFrame)
        {
            Dump(dir, "swirl_state_" + std::to_string(f) + ".f32", Raw(state[cur], 16));
            Dump(dir, "swirl_flow_" + std::to_string(f) + ".f16", Raw(flow, 8));
        }
        if (f % 4 == 0 || f == longFrames)
        {
            std::vector<char> fb = Raw(flow, 8);
            const unsigned short* h = (const unsigned short*)fb.data();
            float m = 0.0f;
            bool finite = true;
            for (size_t i = 0; i < (size_t)RN * RN; ++i)
            {
                float x = H2F(h[i * 4]), z = H2F(h[i * 4 + 1]);
                if (!std::isfinite(x) || !std::isfinite(z)) finite = false;
                m = fmaxf(m, sqrtf(x * x + z * z));
            }
            if (!finite) { printf("FAIL: non-finite flow at frame %d\n", f); return 1; }
            maxSp = fmaxf(maxSp, m);
            if (f * dt >= 5.0f) probe.push_back(H2F(h[((size_t)pz * RN + px) * 4 + 1]));
        }
    }
    double mean = 0.0, var = 0.0;
    for (float v : probe) mean += v;
    mean /= probe.empty() ? 1 : probe.size();
    for (float v : probe) var += (v - mean) * (v - mean);
    var /= probe.empty() ? 1 : probe.size();
    printf("long run: %d frames (%.1f s): max speed %.3f m/s, lateral speed behind the first boulder rms %.3f m/s\n", longFrames,
        longFrames * dt, maxSp, sqrt(var));
    printf("GPU time per frame (swirl passes, %d sweeps): %.3f ms (mean of %d samples)\n", iters, timed ? gpuMs / timed : -1.0, timed);
    Dump(dir, "swirl_flow_long.f16", Raw(flow, 8));
    return 0;
}
