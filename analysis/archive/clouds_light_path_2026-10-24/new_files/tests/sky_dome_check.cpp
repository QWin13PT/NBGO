// Offline check of our sky copy (src/shaders/custom/sky_dome_ps.hlsl) and the clouds' scale pass (cloud_scale_cs.hlsl) for
// [clouds] light_path (ADR-0044 amendment 2026-10-24: "daytime stays exactly as now"). The real pixel shader runs on a hardware
// D3D11 device over a sky of directions with synthetic inputs (Fox's inscatter table, the model sky LUT, a cloud image with
// every opacity, Fox's clear-day / night material constants from world_state_research 1.3), into a float target, and the
// outputs are compared number for number:
//   G0   the switch off (z = 1) against the sky copy before the light path (argv[1]): must be identical
//   day  the switch on with the scale pass's mode 2 (sun 4 deg+ up) against today's z = 1: must be identical
//   night the switch on, mode 1 (moon 20 deg+ up) against z = 1 without the day factor: must be identical
//   hand-over: the scale pass run on the same inputs (sun 30 deg: mode 2, the ratio kept), then its held scale (mode 0) in the
//        sky copy against today's z = 1 in that frame: the two compute the match in different shaders (compute: level 0)
//   lift: the same comparisons with the deck lift (cloud_game_level) on
// Build + run: cl /O2 /EHsc tests\sky_dome_check.cpp, then sky_dome_check.exe <old sky_dome_ps.hlsl> from the repo root.
#include <d3d11.h>
#include <d3dcompiler.h>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#pragma comment(lib, "d3d11.lib")
#pragma comment(lib, "d3dcompiler.lib")

static ID3D11Device* g_dev = nullptr;
static ID3D11DeviceContext* g_ctx = nullptr;
static const UINT W = 256, H = 144;

struct Inc : ID3DInclude
{
    HRESULT __stdcall Open(D3D_INCLUDE_TYPE, LPCSTR name, LPCVOID, LPCVOID* data, UINT* bytes) override
    {
        const char* roots[] = { "src/shaders/custom/", "src/shaders/common/", "tests/" };
        for (const char* r : roots)
        {
            std::string path = std::string(r) + name;
            FILE* f = nullptr;
            if (fopen_s(&f, path.c_str(), "rb") == 0 && f)
            {
                fseek(f, 0, SEEK_END);
                long n = ftell(f);
                fseek(f, 0, SEEK_SET);
                char* buf = new char[n];
                fread(buf, 1, n, f);
                fclose(f);
                *data = buf;
                *bytes = (UINT)n;
                return S_OK;
            }
        }
        return E_FAIL;
    }
    HRESULT __stdcall Close(LPCVOID data) override
    {
        delete[] (const char*)data;
        return S_OK;
    }
};
static Inc g_inc;

static ID3DBlob* Compile(const wchar_t* path, const char* src, const char* target)
{
    ID3DBlob* b = nullptr;
    ID3DBlob* e = nullptr;
    HRESULT hr = src ? D3DCompile(src, strlen(src), "inline", nullptr, &g_inc, "main", target, D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &b, &e)
                     : D3DCompileFromFile(path, nullptr, &g_inc, "main", target, D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &b, &e);
    if (FAILED(hr))
    {
        printf("compile failed %ls\n%s\n", path ? path : L"inline", e ? (const char*)e->GetBufferPointer() : "");
        exit(1);
    }
    return b;
}

static const char* kVs = R"(
struct O { float4 pos : SV_Position; float3 v1 : TEXCOORD0; float4 v2 : TEXCOORD1; float4 v3 : TEXCOORD2; };
O main(uint id : SV_VertexID)
{
    float2 uv = float2((id << 1) & 2, id & 2);
    O o;
    o.pos = float4(uv * float2(2.0, -2.0) + float2(-1.0, 1.0), 0.0, 1.0);
    // a wide view toward +z (linear in the screen, so the interpolation is exact): ~112 deg across, ~50 deg up to ~11 deg
    // down; the sun's azimuth (0.7 rad) is in it
    o.v1 = float3((uv.x - 0.5) * 3.0, 1.2 - uv.y * 1.4, 1.0);
    o.v2 = float4(0.0, 0.0, 5.0, 5.0);   // the moon's uv outside its quad: no moon
    o.v3 = 0.0;
    return o;
}
)";

static ID3D11Buffer* Cb(UINT bytes, const void* init)
{
    D3D11_BUFFER_DESC d = {};
    d.ByteWidth = (bytes + 15) & ~15u;
    d.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    std::vector<char> z(d.ByteWidth, 0);
    memcpy(z.data(), init, bytes);
    D3D11_SUBRESOURCE_DATA sd = { z.data(), 0, 0 };
    ID3D11Buffer* b = nullptr;
    g_dev->CreateBuffer(&d, &sd, &b);
    return b;
}

static void SetCb(ID3D11Buffer* b, const void* data, UINT bytes)
{
    D3D11_BUFFER_DESC d = {};
    b->GetDesc(&d);
    std::vector<char> z(d.ByteWidth, 0);
    memcpy(z.data(), data, bytes);
    g_ctx->UpdateSubresource(b, 0, nullptr, z.data(), 0, 0);
}

static ID3D11ShaderResourceView* Tex(UINT w, UINT h, DXGI_FORMAT fmt, const void* data, UINT pitch)
{
    D3D11_TEXTURE2D_DESC d = {};
    d.Width = w; d.Height = h; d.MipLevels = 1; d.ArraySize = 1; d.Format = fmt; d.SampleDesc.Count = 1;
    d.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    D3D11_SUBRESOURCE_DATA sd = { data, pitch, 0 };
    ID3D11Texture2D* t = nullptr;
    g_dev->CreateTexture2D(&d, &sd, &t);
    ID3D11ShaderResourceView* v = nullptr;
    g_dev->CreateShaderResourceView(t, nullptr, &v);
    t->Release();
    return v;
}

static unsigned short F16(float f)
{
    unsigned int x;
    memcpy(&x, &f, 4);
    unsigned int s = (x >> 16) & 0x8000, e = ((x >> 23) & 0xff), m = x & 0x7fffff;
    if (e < 103) return (unsigned short)s;
    if (e > 142) return (unsigned short)(s | 0x7bff);
    if (e < 113) return (unsigned short)(s | ((m | 0x800000) >> (126 - e)));
    return (unsigned short)(s | ((e - 112) << 10) | (m >> 13));
}

struct Buf { ID3D11Buffer* b; ID3D11ShaderResourceView* srv; ID3D11UnorderedAccessView* uav; };
static Buf Structured(UINT rows, const float* init)
{
    Buf o = {};
    D3D11_BUFFER_DESC d = {};
    d.ByteWidth = rows * 16; d.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS;
    d.MiscFlags = D3D11_RESOURCE_MISC_BUFFER_STRUCTURED; d.StructureByteStride = 16;
    D3D11_SUBRESOURCE_DATA sd = { init, 0, 0 };
    g_dev->CreateBuffer(&d, &sd, &o.b);
    g_dev->CreateShaderResourceView(o.b, nullptr, &o.srv);
    g_dev->CreateUnorderedAccessView(o.b, nullptr, &o.uav);
    return o;
}

static void ReadBuf(ID3D11Buffer* b, float* out, UINT rows)
{
    D3D11_BUFFER_DESC d = {};
    d.ByteWidth = rows * 16; d.Usage = D3D11_USAGE_STAGING; d.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    ID3D11Buffer* s = nullptr;
    g_dev->CreateBuffer(&d, nullptr, &s);
    g_ctx->CopyResource(s, b);
    D3D11_MAPPED_SUBRESOURCE m = {};
    g_ctx->Map(s, 0, D3D11_MAP_READ, 0, &m);
    memcpy(out, m.pData, rows * 16);
    g_ctx->Unmap(s, 0);
    s->Release();
}

int main(int argc, char** argv)
{
    if (argc < 2)
    {
        printf("usage: sky_dome_check <the sky copy before the light path (.hlsl)>\n");
        return 1;
    }
    D3D_FEATURE_LEVEL fl = D3D_FEATURE_LEVEL_11_0;
    if (FAILED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, &fl, 1, D3D11_SDK_VERSION, &g_dev, nullptr, &g_ctx)))
    {
        printf("no device\n");
        return 1;
    }
    std::wstring oldPath(argv[1], argv[1] + strlen(argv[1]));
    ID3DBlob* vsB = Compile(nullptr, kVs, "vs_5_0");
    ID3DBlob* psOldB = Compile(oldPath.c_str(), nullptr, "ps_5_0");
    ID3DBlob* psNewB = Compile(L"src\\shaders\\custom\\sky_dome_ps.hlsl", nullptr, "ps_5_0");
    ID3DBlob* csB = Compile(L"src\\shaders\\custom\\cloud_scale_cs.hlsl", nullptr, "cs_5_0");
    ID3D11VertexShader* vs = nullptr;
    ID3D11PixelShader* psOld = nullptr;
    ID3D11PixelShader* psNew = nullptr;
    ID3D11ComputeShader* cs = nullptr;
    g_dev->CreateVertexShader(vsB->GetBufferPointer(), vsB->GetBufferSize(), nullptr, &vs);
    g_dev->CreatePixelShader(psOldB->GetBufferPointer(), psOldB->GetBufferSize(), nullptr, &psOld);
    g_dev->CreatePixelShader(psNewB->GetBufferPointer(), psNewB->GetBufferSize(), nullptr, &psNew);
    g_dev->CreateComputeShader(csB->GetBufferPointer(), csB->GetBufferSize(), nullptr, &cs);

    // ---- inputs ----
    std::vector<unsigned int> tab(512 * 288);   // Fox's inscatter table (BGRA8 in the game): smooth, every channel used
    for (UINT y = 0; y < 288; ++y)
        for (UINT x = 0; x < 512; ++x)
        {
            const float u = x / 511.0f, v = y / 287.0f;
            const unsigned r = (unsigned)(255 * (0.15f + 0.5f * v * (0.6f + 0.4f * sinf(u * 9.0f))));
            const unsigned g = (unsigned)(255 * (0.25f + 0.55f * v * (0.7f + 0.3f * cosf(u * 7.0f))));
            const unsigned b = (unsigned)(255 * (0.4f + 0.55f * v));
            const unsigned a = (unsigned)(255 * (0.1f + 0.3f * u * v));
            tab[y * 512 + x] = r | (g << 8) | (b << 16) | (a << 24);
        }
    ID3D11ShaderResourceView* tabV = Tex(512, 288, DXGI_FORMAT_R8G8B8A8_UNORM, tab.data(), 512 * 4);
    std::vector<unsigned short> lut(192 * 108 * 4);   // the model sky view LUT
    for (UINT y = 0; y < 108; ++y)
        for (UINT x = 0; x < 192; ++x)
        {
            const float u = x / 191.0f, v = y / 107.0f;
            const float c[4] = { 0.03f + 0.08f * (1.0f - v) + 0.02f * u, 0.05f + 0.12f * (1.0f - v), 0.09f + 0.2f * (1.0f - v), 1.0f };
            for (int k = 0; k < 4; ++k) lut[(y * 192 + x) * 4 + k] = F16(c[k]);
        }
    ID3D11ShaderResourceView* lutV = Tex(192, 108, DXGI_FORMAT_R16G16B16A16_FLOAT, lut.data(), 192 * 8);
    std::vector<unsigned short> cl(W * H * 4);   // the cloud image: light (model units) and every transmittance
    for (UINT y = 0; y < H; ++y)
        for (UINT x = 0; x < W; ++x)
        {
            const float u = x / (float)(W - 1), v = y / (float)(H - 1);
            const float c[4] = { 0.02f + 0.1f * u, 0.025f + 0.09f * v, 0.03f + 0.05f * u * v, 0.5f + 0.5f * sinf(u * 25.0f) * cosf(v * 13.0f) };
            for (int k = 0; k < 4; ++k) cl[(y * W + x) * 4 + k] = F16(c[k]);
        }
    ID3D11ShaderResourceView* clV = Tex(W, H, DXGI_FORMAT_R16G16B16A16_FLOAT, cl.data(), W * 8);
    unsigned int white[16];
    for (int i = 0; i < 16; ++i) white[i] = 0xffffffffu;
    ID3D11ShaderResourceView* moonV = Tex(4, 4, DXGI_FORMAT_R8G8B8A8_UNORM, white, 16);
    unsigned char dith[64];
    for (int i = 0; i < 64; ++i) dith[i] = (unsigned char)((i * 37) & 255);
    ID3D11ShaderResourceView* dithV = Tex(8, 8, DXGI_FORMAT_R8_UNORM, dith, 8);
    unsigned int fogT[64 * 64];
    for (int i = 0; i < 64 * 64; ++i) fogT[i] = 0x80808080u;
    ID3D11ShaderResourceView* fogV = Tex(64, 64, DXGI_FORMAT_R8G8B8A8_UNORM, fogT, 64 * 4);
    float amb[5 * 4] = { 0, 0, 0, 0,  0, 0, 0, 0,  0.08f, 0.09f, 0.1f, 0.35f,  0.6f, 0.62f, 0.66f, 1.0f,  0.4f, 0.12f, 0.0f, 1.0f };
    Buf ambB = Structured(5, amb);

    D3D11_SAMPLER_DESC sd = {};
    sd.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
    sd.AddressU = sd.AddressV = sd.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
    sd.MaxLOD = D3D11_FLOAT32_MAX;
    ID3D11SamplerState* linClamp = nullptr;
    g_dev->CreateSamplerState(&sd, &linClamp);
    sd.Filter = D3D11_FILTER_MIN_MAG_MIP_POINT;
    sd.AddressU = sd.AddressV = sd.AddressW = D3D11_TEXTURE_ADDRESS_WRAP;
    ID3D11SamplerState* ptWrap = nullptr;
    g_dev->CreateSamplerState(&sd, &ptWrap);

    D3D11_TEXTURE2D_DESC td = {};
    td.Width = W; td.Height = H; td.MipLevels = 1; td.ArraySize = 1; td.Format = DXGI_FORMAT_R32G32B32A32_FLOAT;
    td.SampleDesc.Count = 1; td.BindFlags = D3D11_BIND_RENDER_TARGET;
    ID3D11Texture2D* rt = nullptr;
    g_dev->CreateTexture2D(&td, nullptr, &rt);
    ID3D11RenderTargetView* rtv = nullptr;
    g_dev->CreateRenderTargetView(rt, nullptr, &rtv);
    td.BindFlags = 0; td.Usage = D3D11_USAGE_STAGING; td.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    ID3D11Texture2D* rb = nullptr;
    g_dev->CreateTexture2D(&td, nullptr, &rb);

    // Fox's sky draw constants (world_state_research 1.3: clear day and night AFGH); the sun / moon direction set per case
    float sys[16] = { 0, 0, 0, 0,  (float)W, (float)H, 0, 0 };
    float scene[30 * 4] = {};
    scene[20 * 4 + 1] = 120.0f;                 // eye y
    scene[23 * 4 + 2] = 8.4e-5f;                // exposure (clear noon)
    scene[25 * 4 + 1] = 1.0f;
    float obj[11 * 4] = {};
    ID3D11Buffer* sysB = Cb(sizeof(sys), sys);
    ID3D11Buffer* sceneB = Cb(sizeof(scene), scene);
    ID3D11Buffer* objB = Cb(sizeof(obj), obj);
    float mat[8 * 4] = {};
    ID3D11Buffer* matB = Cb(sizeof(mat), mat);
    float sky[28] = {};
    ID3D11Buffer* skyB = Cb(sizeof(sky), sky);
    float scb[20] = {};
    ID3D11Buffer* scaleB = Cb(sizeof(scb), scb);
    float state[40 * 4] = {};
    Buf stB = Structured(40, state);

    auto setMat = [&](float elDeg, bool night)
    {
        const float e = elDeg * 3.14159265f / 180.0f, az = 0.7f;
        const float m[8 * 4] = {
            0.0058f, 0.0135f, 0.0331f, night ? 2.0f : 1.25f,
            4.866f, 0.6f, 0.453f, 0.0f,
            0.873f, 1.2f, 0.0f, 0.0f,
            cosf(e) * sinf(az), sinf(e), cosf(e) * cosf(az), night ? 31.4f : 1.57e5f,
            night ? 338.0f : 2.9e6f, night ? 283.0f : 2.52e6f, night ? 237.0f : 1.86e6f, night ? 3.5f : 1.12f,
            0.0f, 0.0f, 0.0f, 0.0f,
            0.0f, 0.5f, 0.0f, night ? 4.0f : 1.10f,
            night ? 104.0f : 15706.0f, 0.0f, 0.0f, 0.0f };
        memcpy(mat, m, sizeof(m));
        SetCb(matB, mat, sizeof(mat));
        scene[23 * 4 + 2] = night ? 0.0115f : 8.4e-5f;
        SetCb(sceneB, scene, sizeof(scene));
    };
    auto setState = [&](float mode, float r, float g, float b)
    {
        for (int i = 0; i < 40 * 4; ++i) state[i] = 0.0f;
        for (int k = 0; k < 4; ++k) { state[29 * 4 + k] = 1.0f; state[30 * 4 + k] = 1.0f; }
        state[22 * 4 + 0] = 26800.0f; state[22 * 4 + 1] = 9.1f; state[22 * 4 + 3] = 1.0f;   // anchor held, live moon
        state[24 * 4 + 0] = 9.2f; state[24 * 4 + 3] = 1.0f;                                  // calibration held
        state[38 * 4 + 0] = r; state[38 * 4 + 1] = g; state[38 * 4 + 2] = b; state[38 * 4 + 3] = mode;
        g_ctx->UpdateSubresource(stB.b, 0, nullptr, state, 0, 0);
    };
    // the sky copy's settings: blend 1 (model sky), physical colour 0.5, z, w, clear copy 0, hold 1, P2.z day factor
    auto setSky = [&](float z, float w, float dayF, bool lift)
    {
        for (int i = 0; i < 28; ++i) sky[i] = 0.0f;
        sky[0] = 1.0f; sky[1] = 0.5f; sky[2] = z; sky[3] = w;
        sky[4] = 0.0f; sky[5] = 1.0f; sky[6] = dayF;
        sky[20] = lift ? 1.0f : 0.0f; sky[21] = 1.0f; sky[22] = 16.0f; sky[23] = 1.0f;   // P6: lift, night game sky, max, day
        SetCb(skyB, sky, sizeof(sky));
    };
    std::vector<float> img(W * H * 4);
    auto render = [&](ID3D11PixelShader* ps) -> std::vector<float>
    {
        D3D11_VIEWPORT vp = { 0, 0, (float)W, (float)H, 0, 1 };
        g_ctx->RSSetViewports(1, &vp);
        g_ctx->OMSetRenderTargets(1, &rtv, nullptr);
        g_ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        g_ctx->IASetInputLayout(nullptr);
        g_ctx->VSSetShader(vs, nullptr, 0);
        g_ctx->PSSetShader(ps, nullptr, 0);
        ID3D11Buffer* cbs[14] = { sysB, nullptr, sceneB, nullptr, matB, objB, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, skyB };
        g_ctx->PSSetConstantBuffers(0, 14, cbs);
        ID3D11ShaderResourceView* srvs[13] = { moonV, nullptr, nullptr, tabV, lutV, clV, nullptr, stB.srv, dithV, tabV, ambB.srv, nullptr, fogV };
        g_ctx->PSSetShaderResources(0, 13, srvs);
        ID3D11SamplerState* smp[12] = { linClamp, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, ptWrap, nullptr, nullptr, linClamp };
        g_ctx->PSSetSamplers(0, 12, smp);
        g_ctx->Draw(3, 0);
        ID3D11ShaderResourceView* ns[13] = {};
        g_ctx->PSSetShaderResources(0, 13, ns);
        g_ctx->CopyResource(rb, rt);
        D3D11_MAPPED_SUBRESOURCE m = {};
        g_ctx->Map(rb, 0, D3D11_MAP_READ, 0, &m);
        std::vector<float> out(W * H * 4);
        for (UINT y = 0; y < H; ++y) memcpy(&out[y * W * 4], (const char*)m.pData + y * m.RowPitch, W * 16);
        g_ctx->Unmap(rb, 0);
        return out;
    };
    // identical = every float bit the same; else the largest difference (outputs are 0..1, sRGB-encoded)
    auto compare = [&](const char* name, const std::vector<float>& a, const std::vector<float>& b, bool mustMatch) -> bool
    {
        double worst = 0.0;
        size_t diffs = 0;
        for (size_t i = 0; i < a.size(); ++i)
        {
            if (memcmp(&a[i], &b[i], 4) != 0)
            {
                ++diffs;
                worst = fmax(worst, fabs((double)a[i] - (double)b[i]));
            }
        }
        const bool ok = mustMatch ? diffs == 0 : worst * 255.0 < 0.5;
        printf("  %-62s %s (%zu values differ, worst %.3g = %.3f / 255)\n", name, ok ? "PASS" : "FAIL", diffs, worst, worst * 255.0);
        return ok;
    };
    auto runScale = [&](bool day, float sinStop4, float sinStop20)
    {
        const float c[20] = { day ? 1.0f : 0.0f, 0.0f, 0.5f, 1.0f,  0, 0, 0, 0,  0, 0, 0, 0,  0, 0, sinStop4, sinStop20,  0, 0, 0, 0 };
        SetCb(scaleB, c, sizeof(c));
        ID3D11Buffer* cbs[3] = { matB, scaleB, sceneB };
        g_ctx->CSSetConstantBuffers(0, 3, cbs);
        ID3D11ShaderResourceView* srvs[2] = { tabV, lutV };
        g_ctx->CSSetShaderResources(0, 2, srvs);
        g_ctx->CSSetSamplers(0, 1, &linClamp);
        g_ctx->CSSetUnorderedAccessViews(0, 1, &stB.uav, nullptr);
        g_ctx->CSSetShader(cs, nullptr, 0);
        g_ctx->Dispatch(1, 1, 1);
        ID3D11UnorderedAccessView* nu = nullptr;
        g_ctx->CSSetUnorderedAccessViews(0, 1, &nu, nullptr);
    };

    bool all = true;
    const float b = 0.49f;
    for (int lift = 0; lift < 2; ++lift)
    {
        printf("deck lift (cloud_game_level) %s\n", lift ? "ON" : "off");
        // G0: the switch off, before vs now (day noon; a dusk day factor; night)
        const struct { float el; bool night; float dayF; const char* name; } g0[3] = {
            { 30.0f, false, 1.0f, "G0 switch off = before: noon (sun 30 deg)" },
            { 2.0f, false, 0.6f, "G0 switch off = before: dusk (sun 2 deg, day factor 0.6)" },
            { 40.0f, true, 0.0f, "G0 switch off = before: night (moon 40 deg)" } };
        for (const auto& c : g0)
        {
            setMat(c.el, c.night);
            setState(-1.0f, 0, 0, 0);
            setSky(1.0f, b * c.dayF, c.dayF, lift != 0);
            std::vector<float> a = render(psOld);
            std::vector<float> n = render(psNew);
            all &= compare(c.name, a, n, true);
        }
        // day: mode 2 against today's z = 1 (sun 30 deg and 5 deg)
        for (float el : { 30.0f, 5.0f })
        {
            setMat(el, false);
            setState(-1.0f, 0, 0, 0);
            setSky(1.0f, b, 1.0f, lift != 0);
            std::vector<float> today = render(psNew);
            setState(2.0f, 0, 0, 0);
            setSky(3.0f, b, 1.0f, lift != 0);
            std::vector<float> on = render(psNew);
            char nm[96];
            sprintf_s(nm, "day: switch on (mode 2) = today, sun %.0f deg", el);
            all &= compare(nm, today, on, true);
        }
        // no ratio yet (mode -1) at dusk: today's match with its fades
        {
            setMat(2.0f, false);
            setState(-1.0f, 0, 0, 0);
            setSky(1.0f, b * 0.6f, 0.6f, lift != 0);
            std::vector<float> today = render(psNew);
            setSky(3.0f, b, 0.6f, lift != 0);
            std::vector<float> on = render(psNew);
            all &= compare("no ratio yet (mode -1) = today, sun 2 deg, day factor 0.6", today, on, false);
        }
        // night: mode 1 against z = 1 without the day factor (moon 40 deg)
        {
            setMat(40.0f, true);
            setState(-1.0f, 0, 0, 0);
            setSky(1.0f, b, 1.0f, lift != 0);
            std::vector<float> match = render(psNew);
            setState(1.0f, 0, 0, 0);
            setSky(3.0f, b, 0.0f, lift != 0);
            std::vector<float> on = render(psNew);
            all &= compare("night: switch on (mode 1) = the match without the fades, moon 40", match, on, true);
        }
        // hand-over: the scale pass at sun 30 deg keeps the ratio (mode 2); its held scale (mode 0) in the sky copy against
        // today's z = 1 in that same frame
        {
            setMat(30.0f, false);
            setState(-1.0f, 0, 0, 0);
            runScale(true, sinf(4.0f * 3.14159265f / 180.0f), sinf(20.0f * 3.14159265f / 180.0f));
            float st[40 * 4];
            ReadBuf(stB.b, st, 40);
            const float K = 26800.0f * 9.2f * scene[23 * 4 + 2];
            printf("  scale pass at sun 30 deg: mode %.0f, ratio %.6g %.6g %.6g (valid %.0f), match lum %.6g, physical %.6g\n",
                st[38 * 4 + 3], st[36 * 4 + 0], st[36 * 4 + 1], st[36 * 4 + 2], st[36 * 4 + 3], st[39 * 4 + 0], st[39 * 4 + 1]);
            setState(-1.0f, 0, 0, 0);
            setSky(1.0f, b, 1.0f, lift != 0);
            std::vector<float> today = render(psNew);
            setState(0.0f, st[36 * 4 + 0] * K, st[36 * 4 + 1] * K, st[36 * 4 + 2] * K);
            setSky(3.0f, b, 1.0f, lift != 0);
            std::vector<float> held = render(psNew);
            all &= compare("hand-over: held scale (mode 0) = today's match, same frame", today, held, false);
            // then the sun at 2 deg: the pass must hold (mode 0) and keep the ratio
            setMat(2.0f, false);
            float keep[40 * 4];
            memcpy(keep, st, sizeof(keep));
            keep[38 * 4 + 3] = 2.0f;
            g_ctx->UpdateSubresource(stB.b, 0, nullptr, keep, 0, 0);
            runScale(true, sinf(4.0f * 3.14159265f / 180.0f), sinf(20.0f * 3.14159265f / 180.0f));
            float st2[40 * 4];
            ReadBuf(stB.b, st2, 40);
            const bool heldOk = fabsf(st2[38 * 4 + 3]) < 0.5f && memcmp(&st2[36 * 4], &st[36 * 4], 16) == 0 &&
                fabsf(st2[38 * 4 + 1] / (st[36 * 4 + 1] * K) - 1.0f) < 1e-6f;
            printf("  %-62s %s (mode %.0f, ratio kept %s, scale %.6g)\n", "below 4 deg: the pass holds the ratio", heldOk ? "PASS" : "FAIL",
                st2[38 * 4 + 3], memcmp(&st2[36 * 4], &st[36 * 4], 16) == 0 ? "bit for bit" : "CHANGED", st2[38 * 4 + 1]);
            all &= heldOk;
        }
    }
    printf("%s\n", all ? "ALL PASS" : "SOME FAILED");
    return all ? 0 : 2;
}
