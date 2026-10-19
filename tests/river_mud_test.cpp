// GPU test for the river mud (ADR-0037 amendment 34): the synthetic channel of tests/river_swirl_ref.py (two boulders, a groyne, the
// steady current) with swirling flow, and two walkers stirring the bed (their legs written into the wave field's activity, as
// river_wave_cs.hlsl marks moving contact): A paces slowly in the calm water behind the groyne, B wades back and forth across the
// main current at x = 40 m. river_mud_cs.hlsl (adv_main, fin_main) runs every frame for 40 s. At 20 s and 40 s it draws the river from
// above (tests/river_mud_view_cs.hlsl: the bed through clear water, clouded with the surface shader's own formula) and dumps the mud
// field; tests/river_mud_png.py makes PNGs and checks that a cloud hangs round the calm walker, the crossing leaves a plume
// downstream, and the mud stays local. GPU time of the mud passes is reported.
// Build + run: tests\run_mud_test.bat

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
static const UINT MN = 512;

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

static ID3D11ComputeShader* Cs(const wchar_t* file, const char* entry)
{
    static CommonInclude inc;
    ID3DBlob* b = nullptr;
    ID3DBlob* e = nullptr;
    if (FAILED(D3DCompileFromFile(file, nullptr, &inc, entry, "cs_5_0", D3DCOMPILE_OPTIMIZATION_LEVEL3 | D3DCOMPILE_WARNINGS_ARE_ERRORS, 0,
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

// raw rows of a texture (staging copy)
static std::vector<char> RawTex(ID3D11Texture2D* t, UINT w, UINT h, UINT bpp)
{
    D3D11_TEXTURE2D_DESC td = {};
    t->GetDesc(&td);
    td.Usage = D3D11_USAGE_STAGING; td.BindFlags = 0; td.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    ID3D11Texture2D* st = nullptr;
    g_dev->CreateTexture2D(&td, nullptr, &st);
    g_ctx->CopyResource(st, t);
    D3D11_MAPPED_SUBRESOURCE m = {};
    g_ctx->Map(st, 0, D3D11_MAP_READ, 0, &m);
    std::vector<char> out((size_t)w * h * bpp);
    for (UINT y = 0; y < h; ++y) memcpy(out.data() + (size_t)y * w * bpp, (const char*)m.pData + (size_t)y * m.RowPitch, (size_t)w * bpp);
    g_ctx->Unmap(st, 0);
    st->Release();
    return out;
}

static void Dump(const std::string& path, const std::vector<char>& v)
{
    FILE* f = fopen(path.c_str(), "wb");
    fwrite(v.data(), 1, v.size(), f);
    fclose(f);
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
    ID3D11ComputeShader* advCs = Cs(L"src\\shaders\\custom\\river_mud_cs.hlsl", "adv_main");
    ID3D11ComputeShader* finCs = Cs(L"src\\shaders\\custom\\river_mud_cs.hlsl", "fin_main");
    ID3D11ComputeShader* viewCs = Cs(L"tests\\river_mud_view_cs.hlsl", "main");
    if (!advCs || !finCs || !viewCs) return 1;
    D3D11_SAMPLER_DESC smd = {};
    smd.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
    smd.AddressU = smd.AddressV = smd.AddressW = D3D11_TEXTURE_ADDRESS_WRAP;
    smd.MaxLOD = D3D11_FLOAT32_MAX;
    ID3D11SamplerState* wrap = nullptr;
    g_dev->CreateSamplerState(&smd, &wrap);
    g_ctx->CSSetSamplers(10, 1, &wrap);   // g_samplerLinearWrap (river_mud.hlsli)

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
    Tex mud[2] = { Make(DXGI_FORMAT_R32_FLOAT, MN, MN), Make(DXGI_FORMAT_R32_FLOAT, MN, MN) };
    Tex hat = Make(DXGI_FORMAT_R32_FLOAT, MN, MN);
    Tex wave = Make(DXGI_FORMAT_R32G32B32A32_FLOAT, MN, MN);
    const float zero4[4] = { 0, 0, 0, 0 };
    g_ctx->ClearUnorderedAccessViewFloat(state[0].u, zero4);
    g_ctx->ClearUnorderedAccessViewFloat(state[1].u, zero4);
    g_ctx->ClearUnorderedAccessViewFloat(p.u, zero4);
    g_ctx->ClearUnorderedAccessViewFloat(mud[0].u, zero4);
    g_ctx->ClearUnorderedAccessViewFloat(mud[1].u, zero4);

    // b2: Fox's scene constants, only the view matrix matters (eye at window cell 128 -> lo = (0, 0))
    float scene[30 * 4] = {};
    const float eye[3] = { 64.25f, 10.0f, 64.25f };
    float* view = scene + 8 * 4;
    view[0] = 1; view[3] = -eye[0];
    view[5] = 1; view[7] = -eye[1];
    view[10] = 1; view[11] = -eye[2];
    ID3D11Buffer* sceneCb = Cb(scene, sizeof(scene));
    // b8: cRiverSim (r0..r20), two copies for the sweep colours; refreshed every frame
    float rc[2][84] = {};
    auto envf = [](const char* k, float d) { const char* v = getenv(k); return v ? (float)atof(v) : d; };
    auto fillRc = [&](int frameNo)
    {
        for (int col = 0; col < 2; ++col)
        {
            float* r = rc[col];
            r[0] = P["cell"]; r[1] = P["gravity"]; r[2] = P["min_depth"]; r[3] = (float)col;
            r[4] = P["omega"]; r[5] = P["kappa"];
            r[10] = P["bern_scale"];
            r[13] = P["speed_cap"];
            r[19] = frameNo * dt;               // r4.w time
            r[20] = (float)frameNo;             // r5.x frame
            r[21] = dt;                         // r5.y
            r[76] = 0.30f; r[77] = 0.24f; r[78] = 0.16f;   // r19: Africa's silt colour, how strongly it clouds
            r[79] = envf("MUD_STRENGTH", 6.0f);
            r[80] = envf("MUD_AMOUNT", 1.0f);   // r20: stirred up, settling time (s), mixing, a muddy bed
            r[81] = envf("MUD_SETTLE", 30.0f);
            r[82] = 1.0f;
            r[83] = 1.0f;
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

    // the walkers: legs 0.3 m apart, a step every 0.6 s; the swinging leg marks the most activity, the standing one a little
    std::vector<float> act((size_t)MN * MN * 4, 0.0f);
    std::vector<int> marked;
    float legA[4] = {}, legB[4] = {};
    auto mark = [&](float x, float z, float a)
    {
        int cx0 = (int)floorf((x - 0.15f) / 0.25f), cx1 = (int)floorf((x + 0.15f) / 0.25f);
        int cz0 = (int)floorf((z - 0.15f) / 0.25f), cz1 = (int)floorf((z + 0.15f) / 0.25f);
        for (int cz = cz0; cz <= cz1; ++cz)
            for (int cx = cx0; cx <= cx1; ++cx)
            {
                if (cx < 0 || cz < 0 || cx >= (int)MN || cz >= (int)MN) continue;
                int k = cz * (int)MN + cx;
                act[(size_t)k * 4 + 3] = fmaxf(act[(size_t)k * 4 + 3], a);
                marked.push_back(k);
            }
    };
    auto legs = [&](float t, float bx, float bz, float dx, float dz, float* out)
    {
        float ph = fmodf(t / 0.6f, 2.0f);
        float swing = 0.3f * sinf(3.14159265f * ph);
        float px = -dz * 0.15f, pz = dx * 0.15f;
        out[0] = bx + px + dx * swing; out[1] = bz + pz + dz * swing;
        out[2] = bx - px - dx * swing; out[3] = bz - pz - dz * swing;
        mark(out[0], out[1], ph < 1.0f ? 0.9f : 0.3f);
        mark(out[2], out[3], ph < 1.0f ? 0.3f : 0.9f);
    };
    auto walkers = [&](float t)
    {
        for (int k : marked) act[(size_t)k * 4 + 3] = 0.0f;
        marked.clear();
        // A: slow pacing in the calm water behind the groyne (x 76.8 .. 79.8 at 0.5 m/s, z 60.4)
        float sA = fmodf(t * 0.5f, 6.0f);
        float xA = sA < 3.0f ? 76.8f + sA : 79.8f - (sA - 3.0f);
        legs(t, xA, 60.4f, sA < 3.0f ? 1.0f : -1.0f, 0.0f, legA);
        // B: across the main current at x = 40 m (z 59.8 .. 69.0 at 0.8 m/s)
        float sB = fmodf(t * 0.8f, 18.4f);
        float zB = sB < 9.2f ? 59.8f + sB : 69.0f - (sB - 9.2f);
        legs(t, 40.0f, zB, 0.0f, sB < 9.2f ? 1.0f : -1.0f, legB);
        g_ctx->UpdateSubresource(wave.t, 0, nullptr, act.data(), MN * 16, 0);
    };

    int cur = 0, mcur = 0;
    const UINT g256 = RN / 8, gM = MN / 8;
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
        // the mud
        if (timeIt) { g_ctx->Begin(dj); g_ctx->End(t0); }
        int mp = mcur, mn = 1 - mcur;
        run(advCs, { { 2, geom.s }, { 6, flow.s }, { 7, mud[mp].s } }, { { 0, hat.u } }, gM, gM);
        run(finCs, { { 2, geom.s }, { 6, flow.s }, { 7, mud[mp].s }, { 8, wave.s }, { 10, hat.s } }, { { 0, mud[mn].u } }, gM, gM);
        mcur = mn;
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

    struct Shot { float x0, z0, px; UINT w, h; const char* tag; };
    const Shot shots[] = {
        { 26.0f, 56.0f, 0.02f, 3200, 800, "overview" },       // the whole channel: the crossing at x = 40, the calm walker at x ~78
        { 74.0f, 57.0f, 0.01f, 1000, 800, "zoom_calm" },      // 10 x 8 m behind the groyne
        { 36.0f, 58.0f, 0.0175f, 800, 743, "zoom_cross" },    // 14 x 13 m round the crossing
    };
    Tex img = Make(DXGI_FORMAT_R8G8B8A8_UNORM, 3200, 800);
    auto shoot = [&](int sec) -> UINT
    {
        for (const Shot& s : shots)
        {
            float vv[16] = { s.x0, s.z0, s.px, 0.0f, (float)s.w, (float)s.h, 0.0f, 0.0f,
                legA[0], legA[1], legA[2], legA[3], legB[0], legB[1], legB[2], legB[3] };
            ID3D11Buffer* vcb = Cb(vv, sizeof(vv));
            g_ctx->CSSetConstantBuffers(8, 1, &riverCb[0]);
            g_ctx->CSSetConstantBuffers(11, 1, &vcb);
            g_ctx->CSSetShaderResources(26, 1, &mud[mcur].s);
            run(viewCs, { { 2, geom.s } }, { { 0, img.u } }, (s.w + 7) / 8, (s.h + 7) / 8);
            ID3D11ShaderResourceView* n1 = nullptr;
            g_ctx->CSSetShaderResources(26, 1, &n1);
            vcb->Release();
            std::vector<char> raw = RawTex(img.t, s.w, s.h, 4);
            char name[256];
            snprintf(name, sizeof(name), "%s\\mud_%s_%ds_%ux%u.rgba", dir.c_str(), s.tag, sec, s.w, s.h);
            Dump(name, raw);
        }
        std::vector<char> field = RawTex(mud[mcur].t, MN, MN, 4);
        const float* f = (const float*)field.data();
        UINT bad = 0;
        for (size_t i = 0; i < (size_t)MN * MN; ++i) if (!std::isfinite(f[i])) ++bad;
        char name[256];
        snprintf(name, sizeof(name), "%s\\mud_field_%ds.f32", dir.c_str(), sec);
        Dump(name, field);
        printf("t = %2d s: mud field written (%u non-finite)\n", sec, bad);
        return bad;
    };

    const int total = (int)(40.0f / dt);
    UINT bad = 0;
    for (int f = 1; f <= total; ++f)
    {
        walkers(f * dt);
        frame(f, (f % 60) == 30);
        if (f == (int)(20.0f / dt) || f == total) bad += shoot((int)lroundf(f * dt));
    }
    printf("GPU time per frame (mud passes: advect + correct, mix, settle, stir): %.3f ms (mean of %d samples)\n", timed ? gpuMs / timed : -1.0, timed);
    return bad ? 1 : 0;
}
