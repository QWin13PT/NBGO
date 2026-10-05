// GPU test for the river shallow-water simulation (ADR-0031 W9): a 0.8 m deep channel flowing at
// 1.5 m/s (+x) with a rock (bed above the surface, radius 1.5 m). Runs merge + 2 solve steps per
// frame for 300 frames exactly as the plugin will, then checks: stable (no NaN, bounded), water
// piles up in front of the rock, flows faster beside it, slower in its wake, foam downstream.
// Build + run: tests\run_water_swe_test.bat

#include <d3d11.h>
#include <d3dcompiler.h>
#include <dxgi.h>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <vector>

#pragma comment(lib, "d3d11.lib")
#pragma comment(lib, "d3dcompiler.lib")
#pragma comment(lib, "dxgi.lib")

static ID3D11Device* g_dev = nullptr;
static ID3D11DeviceContext* g_ctx = nullptr;
static const UINT SN = 512;

static ID3D11ComputeShader* Cs(const char* entry)
{
    ID3DBlob* b = nullptr;
    ID3DBlob* e = nullptr;
    if (FAILED(D3DCompileFromFile(L"src\\shaders\\custom\\water_swe_cs.hlsl", nullptr, D3D_COMPILE_STANDARD_FILE_INCLUDE, entry,
            "cs_5_0", D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &b, &e)))
    {
        printf("compile failed %s\n%s\n", entry, e ? (const char*)e->GetBufferPointer() : "");
        return nullptr;
    }
    ID3D11ComputeShader* cs = nullptr;
    g_dev->CreateComputeShader(b->GetBufferPointer(), b->GetBufferSize(), nullptr, &cs);
    return cs;
}

struct T2 { ID3D11Texture2D* t = nullptr; ID3D11ShaderResourceView* s = nullptr; ID3D11UnorderedAccessView* u = nullptr; };
static T2 Make(DXGI_FORMAT f, bool srv)
{
    T2 r;
    D3D11_TEXTURE2D_DESC td = {};
    td.Width = SN; td.Height = SN; td.MipLevels = 1; td.ArraySize = 1; td.Format = f; td.SampleDesc.Count = 1;
    td.BindFlags = D3D11_BIND_UNORDERED_ACCESS | (srv ? D3D11_BIND_SHADER_RESOURCE : 0);
    g_dev->CreateTexture2D(&td, nullptr, &r.t);
    if (srv) g_dev->CreateShaderResourceView(r.t, nullptr, &r.s);
    g_dev->CreateUnorderedAccessView(r.t, nullptr, &r.u);
    return r;
}

static float H2F(unsigned short h)
{
    unsigned sign = (h >> 15) & 1, exp = (h >> 10) & 31, man = h & 1023;
    float f = exp == 0 ? ldexpf((float)man, -24) : (exp == 31 ? NAN : ldexpf((float)(man | 1024), (int)exp - 25));
    return sign ? -f : f;
}
static unsigned short F2H(float f)
{
    // round-to-zero float -> half with subnormals flushed to zero (no Inf/NaN for |f| < 65504)
    unsigned u; memcpy(&u, &f, 4);
    unsigned sign = (u >> 16) & 0x8000; int exp = (int)((u >> 23) & 255) - 127 + 15; unsigned man = (u >> 13) & 1023;
    if (exp <= 0) return (unsigned short)sign;
    if (exp >= 31) return (unsigned short)(sign | 0x7bff);
    return (unsigned short)(sign | (exp << 10) | man);
}
static unsigned Enc(float y) { return (unsigned)((y + 3000.0f) * 256.0f); }

int main()
{
    IDXGIFactory1* fac = nullptr; CreateDXGIFactory1(__uuidof(IDXGIFactory1), (void**)&fac);
    IDXGIAdapter1* best = nullptr; SIZE_T mem = 0;
    for (UINT i = 0;; ++i) { IDXGIAdapter1* a; if (fac->EnumAdapters1(i, &a) != S_OK) break; DXGI_ADAPTER_DESC1 d; a->GetDesc1(&d); if (d.DedicatedVideoMemory > mem) { mem = d.DedicatedVideoMemory; best = a; } }
    D3D_FEATURE_LEVEL fl = D3D_FEATURE_LEVEL_11_0;
    if (FAILED(D3D11CreateDevice(best, D3D_DRIVER_TYPE_UNKNOWN, nullptr, 0, &fl, 1, D3D11_SDK_VERSION, &g_dev, nullptr, &g_ctx))) return 1;
    ID3D11ComputeShader* csMerge = Cs("merge_main");
    ID3D11ComputeShader* csSolve = Cs("main");
    ID3D11ComputeShader* csCentre = Cs("centre_main");
    if (!csMerge || !csSolve || !csCentre) return 1;
    T2 ter[2] = { Make(DXGI_FORMAT_R32G32B32A32_FLOAT, true), Make(DXGI_FORMAT_R32G32B32A32_FLOAT, true) };
    T2 st[2] = { Make(DXGI_FORMAT_R16G16B16A16_FLOAT, true), Make(DXGI_FORMAT_R16G16B16A16_FLOAT, true) };
    T2 out = Make(DXGI_FORMAT_R16G16B16A16_FLOAT, true);
    T2 obs = Make(DXGI_FORMAT_R32_UINT, false), surf = Make(DXGI_FORMAT_R32_UINT, false), flow = Make(DXGI_FORMAT_R32_UINT, false);
    int init[2] = { 0x7fffffff, 0x7fffffff };
    D3D11_BUFFER_DESC bd = {}; bd.ByteWidth = 8; bd.BindFlags = D3D11_BIND_UNORDERED_ACCESS;
    D3D11_SUBRESOURCE_DATA sd = { init, 0, 0 };
    ID3D11Buffer* cbuf; g_dev->CreateBuffer(&bd, &sd, &cbuf);
    D3D11_UNORDERED_ACCESS_VIEW_DESC ud = {}; ud.Format = DXGI_FORMAT_R32_SINT; ud.ViewDimension = D3D11_UAV_DIMENSION_BUFFER; ud.Buffer.NumElements = 2;
    ID3D11UnorderedAccessView* centreU; g_dev->CreateUnorderedAccessView(cbuf, &ud, &centreU);
    float scene[30 * 4] = {};   // eye at the origin
    D3D11_BUFFER_DESC cd = {}; cd.ByteWidth = sizeof(scene); cd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    D3D11_SUBRESOURCE_DATA csd = { scene, 0, 0 };
    ID3D11Buffer* sceneCb; g_dev->CreateBuffer(&cd, &csd, &sceneCb);
    float sp[16] = { 0.25f, 1.0f / 120.0f, 9.81f, 2560, 1440, 1.5f, 0.8f, 0.05f, 1.0f, 0.6f, 4.0f, 1.5f, 2.5f, 1.8f, 0, 1.0f };
    cd.ByteWidth = sizeof(sp); csd.pSysMem = sp;
    ID3D11Buffer* sweCb; g_dev->CreateBuffer(&cd, &csd, &sweCb);

    // texel <-> world: centre cell 0 -> texel t is world cell t (mod 512); channel z in [156, 356)
    std::vector<unsigned> mObs(SN * SN), mSurf(SN * SN), mFlow(SN * SN);
    unsigned pf = F2H(1.5f) | (F2H(0.0f) << 16);
    for (UINT z = 0; z < SN; ++z)
        for (UINT x = 0; x < SN; ++x)
        {
            bool chan = z >= 156 && z < 356;
            float dxr = (float)x - 256.0f, dzr = (float)z - 256.0f;
            bool rock = dxr * dxr + dzr * dzr < 36.0f;
            mSurf[z * SN + x] = chan ? Enc(0.8f) : 0u;
            mObs[z * SN + x] = chan ? Enc(rock ? 1.2f : 0.0f) : 0u;
            mFlow[z * SN + x] = (chan && !rock) ? pf : 0u;
        }
    float noise = getenv("SWE_NOISE") ? (float)atof(getenv("SWE_NOISE")) : 0.0f;
    unsigned rng = 12345u;
    auto rnd = [&]() { rng = rng * 1664525u + 1013904223u; return (rng >> 8) / 16777216.0f; };
    int tl = 0, sl = 0;
    ID3D11UnorderedAccessView* nu[7] = {};
    ID3D11ShaderResourceView* ns[3] = {};
    g_ctx->CSSetConstantBuffers(2, 1, &sceneCb);
    g_ctx->CSSetConstantBuffers(13, 1, &sweCb);
    for (int f = 0; f < 300; ++f)
    {
        g_ctx->UpdateSubresource(obs.t, 0, nullptr, mObs.data(), SN * 4, 0);
        g_ctx->UpdateSubresource(surf.t, 0, nullptr, mSurf.data(), SN * 4, 0);
        if (noise > 0.0f)
        {
            for (UINT i = 0; i < SN * SN; ++i)
            {
                if (mFlow[i] == 0u) continue;
                float u = 1.5f * (1.0f + noise * (rnd() * 2 - 1)), v = 1.5f * noise * (rnd() * 2 - 1);
                mFlow[i] = F2H(u) | (F2H(v) << 16);
            }
        }
        g_ctx->UpdateSubresource(flow.t, 0, nullptr, mFlow.data(), SN * 4, 0);
        // merge: terrain[tl] -> terrain[tl^1]; wrapped cells reset state[sl]
        { ID3D11UnorderedAccessView* u[7] = { ter[tl ^ 1].u, st[sl].u, obs.u, surf.u, flow.u, nullptr, centreU };
          g_ctx->CSSetShaderResources(0, 1, &ter[tl].s); g_ctx->CSSetUnorderedAccessViews(0, 7, u, nullptr);
          g_ctx->CSSetShader(csMerge, nullptr, 0); g_ctx->Dispatch(SN / 8, SN / 8, 1);
          g_ctx->CSSetUnorderedAccessViews(0, 7, nu, nullptr); g_ctx->CSSetShaderResources(0, 3, ns); }
        tl ^= 1;
        for (int k = 0; k < 2; ++k)
        {
            ID3D11ShaderResourceView* s[2] = { ter[tl].s, st[sl].s };
            ID3D11UnorderedAccessView* u[7] = { nullptr, st[sl ^ 1].u, nullptr, nullptr, nullptr, out.u, nullptr };
            g_ctx->CSSetShaderResources(0, 2, s); g_ctx->CSSetUnorderedAccessViews(0, 7, u, nullptr);
            g_ctx->CSSetShader(csSolve, nullptr, 0); g_ctx->Dispatch(SN / 8, SN / 8, 1);
            g_ctx->CSSetUnorderedAccessViews(0, 7, nu, nullptr); g_ctx->CSSetShaderResources(0, 3, ns);
            sl ^= 1;
        }
        { ID3D11UnorderedAccessView* u[7] = { nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, centreU };
          g_ctx->CSSetUnorderedAccessViews(0, 7, u, nullptr); g_ctx->CSSetShader(csCentre, nullptr, 0); g_ctx->Dispatch(1, 1, 1);
          g_ctx->CSSetUnorderedAccessViews(0, 7, nu, nullptr); }
        if (f == 10 || f == 30 || f == 60 || f == 120 || f == 299)
        {
            D3D11_TEXTURE2D_DESC td2; out.t->GetDesc(&td2); td2.BindFlags = 0; td2.Usage = D3D11_USAGE_STAGING; td2.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
            ID3D11Texture2D* s2; g_dev->CreateTexture2D(&td2, nullptr, &s2); g_ctx->CopyResource(s2, out.t);
            D3D11_MAPPED_SUBRESOURCE m2; g_ctx->Map(s2, 0, D3D11_MAP_READ, 0, &m2);
            double sum = 0; int cnt = 0, hi = 0;
            for (int z = 160; z < 352; ++z) for (int x = 0; x < (int)SN; ++x) { float fo = H2F(((unsigned short*)((char*)m2.pData + z * m2.RowPitch))[x * 4 + 3]); sum += fo; ++cnt; if (fo > 0.5f) ++hi; }
            printf("frame %3d: channel foam mean %.3f, cells > 0.5: %.1f%%\n", f, sum / cnt, 100.0 * hi / cnt);
            g_ctx->Unmap(s2, 0); s2->Release();
        }
    }
    // read the shading output
    D3D11_TEXTURE2D_DESC td; out.t->GetDesc(&td); td.BindFlags = 0; td.Usage = D3D11_USAGE_STAGING; td.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    ID3D11Texture2D* stg; g_dev->CreateTexture2D(&td, nullptr, &stg); g_ctx->CopyResource(stg, out.t);
    D3D11_MAPPED_SUBRESOURCE m; g_ctx->Map(stg, 0, D3D11_MAP_READ, 0, &m);
    auto at = [&](int x, int z, int c) { return H2F(((unsigned short*)((char*)m.pData + z * m.RowPitch))[x * 4 + c]); };
    auto speed = [&](int x, int z) { float u = at(x, z, 1), v = at(x, z, 2); return sqrtf(u * u + v * v); };
    int nans = 0; float maxP = 0;
    for (int z = 0; z < (int)SN; ++z) for (int x = 0; x < (int)SN; ++x) for (int c = 0; c < 4; ++c) { float v = at(x, z, c); if (!(v == v)) ++nans; if (c == 0) maxP = fmaxf(maxP, fabsf(v)); }
    float up = 0, side = 0, wake = 0, pileUp = 0, foamUp = 0, foamDown = 0;
    for (int x = 220; x < 236; ++x) up += speed(x, 256) / 16;
    for (int x = 252; x < 260; ++x) side += 0.5f * (speed(x, 264) + speed(x, 248)) / 8;
    for (int x = 264; x < 276; ++x) wake += speed(x, 256) / 12;
    for (int x = 244; x < 249; ++x) pileUp += at(x, 256, 0) / 5;
    for (int x = 220; x < 248; ++x) for (int z = 250; z < 262; ++z) foamUp += at(x, z, 3);
    for (int x = 264; x < 292; ++x) for (int z = 250; z < 262; ++z) foamDown += at(x, z, 3);
    printf("NaN %d, max |surface perturbation| %.3f m\n", nans, maxP);
    printf("speed upstream %.2f, beside rock %.2f, wake %.2f m/s; pile-up in front %.3f m; foam up %.2f down %.2f\n",
        up, side, wake, pileUp, foamUp, foamDown);
    bool pass = nans == 0 && maxP < 0.5f && side > up && wake < up && foamDown > foamUp;
    printf(pass ? "PASS\n" : "FAIL\n");
    return pass ? 0 : 1;
}
