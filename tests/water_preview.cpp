// Offline preview of the full ocean pipeline (ADR-0031): FFT chain -> our 3D grid VS -> our ocean PS,
// on a hardware D3D11 device, outside the game. Fox's inputs are replaced by a synthetic scene
// (sandy seabed at -12 m + an orange pillar breaking the surface, i.e. a Mother Base strut) and
// Fox-like constants taken from the water_ocean_mb capture (sun, exposure, tonemap, material).
// Writes raw BGRA frames; tests/water_preview.py turns them into PNGs.
// Build + run: tests\run_water_preview.bat

#include <d3d11.h>
#include <d3dcompiler.h>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#pragma comment(lib, "d3d11.lib")
#pragma comment(lib, "d3dcompiler.lib")
#pragma comment(lib, "dxgi.lib")
#include <dxgi.h>

static ID3D11Device* g_dev = nullptr;
static ID3D11DeviceContext* g_ctx = nullptr;
static const UINT N = 256;
static const UINT W = 2560, H = 1440;   // game resolution (human: 2560x1440)

struct V3 { float x, y, z; };
static V3 operator-(V3 a, V3 b) { return { a.x - b.x, a.y - b.y, a.z - b.z }; }
static V3 operator+(V3 a, V3 b) { return { a.x + b.x, a.y + b.y, a.z + b.z }; }
static V3 operator*(V3 a, float s) { return { a.x * s, a.y * s, a.z * s }; }
static float Dot(V3 a, V3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
static V3 Cross(V3 a, V3 b) { return { a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x }; }
static V3 Norm(V3 a) { float l = sqrtf(Dot(a, a)); return a * (1.0f / l); }

static ID3DBlob* Compile(const wchar_t* path, const char* target, const D3D_SHADER_MACRO* m, const char* entry = "main")
{
    ID3DBlob* b = nullptr;
    ID3DBlob* e = nullptr;
    if (FAILED(D3DCompileFromFile(path, m, D3D_COMPILE_STANDARD_FILE_INCLUDE, entry, target, D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &b, &e)))
    {
        printf("compile failed %ls\n%s\n", path, e ? (const char*)e->GetBufferPointer() : "");
        return nullptr;
    }
    return b;
}

struct Arr { ID3D11Texture2D* tex; ID3D11ShaderResourceView* srv; ID3D11UnorderedAccessView* uav; };
static Arr MakeArr(DXGI_FORMAT fmt, bool mips)
{
    Arr a = {};
    D3D11_TEXTURE2D_DESC td = {};
    td.Width = N; td.Height = N; td.MipLevels = mips ? 0 : 1; td.ArraySize = 3; td.Format = fmt; td.SampleDesc.Count = 1;
    td.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS | (mips ? D3D11_BIND_RENDER_TARGET : 0);
    td.MiscFlags = mips ? D3D11_RESOURCE_MISC_GENERATE_MIPS : 0;
    g_dev->CreateTexture2D(&td, nullptr, &a.tex);
    g_dev->CreateShaderResourceView(a.tex, nullptr, &a.srv);
    D3D11_UNORDERED_ACCESS_VIEW_DESC ud = {};
    ud.Format = fmt; ud.ViewDimension = D3D11_UAV_DIMENSION_TEXTURE2DARRAY; ud.Texture2DArray.ArraySize = 3;
    g_dev->CreateUnorderedAccessView(a.tex, &ud, &a.uav);
    return a;
}

static ID3D11ShaderResourceView* Tex2D(UINT w, UINT h, DXGI_FORMAT fmt, const void* data, UINT pitch, ID3D11Texture2D** out = nullptr)
{
    D3D11_TEXTURE2D_DESC td = {};
    td.Width = w; td.Height = h; td.MipLevels = 1; td.ArraySize = 1; td.Format = fmt; td.SampleDesc.Count = 1;
    td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    D3D11_SUBRESOURCE_DATA sd = { data, pitch, 0 };
    ID3D11Texture2D* t = nullptr;
    g_dev->CreateTexture2D(&td, &sd, &t);
    ID3D11ShaderResourceView* s = nullptr;
    g_dev->CreateShaderResourceView(t, nullptr, &s);
    if (out) *out = t; else t->Release();
    return s;
}

static ID3D11Buffer* Cb(const void* data, UINT bytes)
{
    D3D11_BUFFER_DESC bd = {};
    bd.ByteWidth = (bytes + 15) & ~15u;
    bd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    std::vector<char> tmp(bd.ByteWidth, 0);
    memcpy(tmp.data(), data, bytes);
    D3D11_SUBRESOURCE_DATA sd = { tmp.data(), 0, 0 };
    ID3D11Buffer* b = nullptr;
    g_dev->CreateBuffer(&bd, &sd, &b);
    return b;
}

int main(int argc, char** argv)
{
    std::string out = argc > 1 ? argv[1] : ".";
    // Pick the adapter with the most dedicated video memory (the RTX on a laptop, like the game uses);
    // the default adapter of a plain test exe is often the integrated GPU.
    IDXGIFactory1* fac = nullptr;
    CreateDXGIFactory1(__uuidof(IDXGIFactory1), (void**)&fac);
    IDXGIAdapter1* best = nullptr;
    SIZE_T bestMem = 0;
    for (UINT i = 0;; ++i)
    {
        IDXGIAdapter1* a = nullptr;
        if (fac->EnumAdapters1(i, &a) != S_OK) break;
        DXGI_ADAPTER_DESC1 d;
        a->GetDesc1(&d);
        if (d.DedicatedVideoMemory > bestMem) { bestMem = d.DedicatedVideoMemory; if (best) best->Release(); best = a; } else a->Release();
    }
    DXGI_ADAPTER_DESC1 bd1;
    best->GetDesc1(&bd1);
    printf("adapter: %ls\n", bd1.Description);
    D3D_FEATURE_LEVEL fl = D3D_FEATURE_LEVEL_11_0;
    if (FAILED(D3D11CreateDevice(best, D3D_DRIVER_TYPE_UNKNOWN, nullptr, 0, &fl, 1, D3D11_SDK_VERSION, &g_dev, nullptr, &g_ctx)))
        return 1;

    // ---------------- FFT (same as the plugin's water_run_fft)
    D3D_SHADER_MACRO vert[2] = { { "MGSVCS_FFT_VERTICAL", "1" }, { nullptr, nullptr } };
    ID3D11ComputeShader *csInit, *csSpec, *csH, *csV, *csAsm;
    ID3DBlob* b;
    b = Compile(L"src\\shaders\\custom\\water_fft_init_cs.hlsl", "cs_5_0", nullptr); if (!b) return 1; g_dev->CreateComputeShader(b->GetBufferPointer(), b->GetBufferSize(), nullptr, &csInit);
    b = Compile(L"src\\shaders\\custom\\water_fft_spectrum_cs.hlsl", "cs_5_0", nullptr); if (!b) return 1; g_dev->CreateComputeShader(b->GetBufferPointer(), b->GetBufferSize(), nullptr, &csSpec);
    b = Compile(L"src\\shaders\\custom\\water_fft_cs.hlsl", "cs_5_0", nullptr); if (!b) return 1; g_dev->CreateComputeShader(b->GetBufferPointer(), b->GetBufferSize(), nullptr, &csH);
    b = Compile(L"src\\shaders\\custom\\water_fft_cs.hlsl", "cs_5_0", vert); if (!b) return 1; g_dev->CreateComputeShader(b->GetBufferPointer(), b->GetBufferSize(), nullptr, &csV);
    b = Compile(L"src\\shaders\\custom\\water_fft_assemble_cs.hlsl", "cs_5_0", nullptr); if (!b) return 1; g_dev->CreateComputeShader(b->GetBufferPointer(), b->GetBufferSize(), nullptr, &csAsm);
    Arr h0 = MakeArr(DXGI_FORMAT_R32G32B32A32_FLOAT, false), a0 = MakeArr(DXGI_FORMAT_R32G32B32A32_FLOAT, false),
        b0 = MakeArr(DXGI_FORMAT_R32G32B32A32_FLOAT, false), a1 = MakeArr(DXGI_FORMAT_R32G32B32A32_FLOAT, false),
        b1 = MakeArr(DXGI_FORMAT_R32G32B32A32_FLOAT, false), disp = MakeArr(DXGI_FORMAT_R16G16B16A16_FLOAT, true),
        slope = MakeArr(DXGI_FORMAT_R16G16B16A16_FLOAT, true), foam[2] = { MakeArr(DXGI_FORMAT_R16G16B16A16_FLOAT, true), MakeArr(DXGI_FORMAT_R16G16B16A16_FLOAT, true) },
        deriv = MakeArr(DXGI_FORMAT_R16G16B16A16_FLOAT, true);
    { const FLOAT none[4] = { -1, -1, -1, -1 }; g_ctx->ClearUnorderedAccessViewFloat(foam[0].uav, none); g_ctx->ClearUnorderedAccessViewFloat(foam[1].uav, none); }
    const float pi = 3.14159265f;
    float wind = argc > 2 ? (float)atof(argv[2]) : 6.5f;
    float fcb[32] = {};
    float dirRad = 37.0f * pi / 180.0f;
    fcb[0] = 250; fcb[1] = 37; fcb[2] = 5.5f; fcb[3] = 1337;
    fcb[4] = cosf(dirRad); fcb[5] = sinf(dirRad); fcb[6] = wind; fcb[7] = 80;
    fcb[8] = 0; fcb[9] = 2 * pi / 37 * 6; fcb[10] = 2 * pi / 5.5f * 6; fcb[11] = 1e6f;
    fcb[12] = 6; fcb[13] = 0.2f; fcb[14] = 0.01f; fcb[15] = 1;
    fcb[17] = 256; fcb[18] = 1.0f / 30.0f;
    fcb[20] = 1; fcb[21] = 1.1f; fcb[22] = 0.65f; fcb[23] = 2.5f; fcb[24] = 0.5f; fcb[25] = 1;   // foam persistence, foam on
    ID3D11Buffer* fftCb = Cb(fcb, sizeof(fcb));
    ID3D11UnorderedAccessView* nu[3] = {};
    ID3D11ShaderResourceView* ns[3] = {};
    g_ctx->CSSetConstantBuffers(13, 1, &fftCb);
    g_ctx->CSSetShader(csInit, nullptr, 0);
    g_ctx->CSSetUnorderedAccessViews(0, 1, &h0.uav, nullptr);
    g_ctx->Dispatch(N / 8, N / 8, 3);
    g_ctx->CSSetUnorderedAccessViews(0, 3, nu, nullptr);
    int ping = 0;
    // 90 frames at 30 fps so whitecap foam has accumulated like in a running game
    for (int f = 0; f < 90; ++f)
    {
        fcb[16] = 10.0f + f / 30.0f;
        g_ctx->UpdateSubresource(fftCb, 0, nullptr, fcb, 0, 0);
        { ID3D11UnorderedAccessView* u[2] = { a0.uav, b0.uav }; g_ctx->CSSetShader(csSpec, nullptr, 0); g_ctx->CSSetShaderResources(0, 1, &h0.srv); g_ctx->CSSetUnorderedAccessViews(0, 2, u, nullptr); g_ctx->Dispatch(N / 8, N / 8, 3); g_ctx->CSSetUnorderedAccessViews(0, 3, nu, nullptr); g_ctx->CSSetShaderResources(0, 3, ns); }
        { ID3D11ShaderResourceView* s[2] = { a0.srv, b0.srv }; ID3D11UnorderedAccessView* u[2] = { a1.uav, b1.uav }; g_ctx->CSSetShader(csH, nullptr, 0); g_ctx->CSSetShaderResources(0, 2, s); g_ctx->CSSetUnorderedAccessViews(0, 2, u, nullptr); g_ctx->Dispatch(1, N, 3); g_ctx->CSSetUnorderedAccessViews(0, 3, nu, nullptr); g_ctx->CSSetShaderResources(0, 3, ns); }
        { ID3D11ShaderResourceView* s[2] = { a1.srv, b1.srv }; ID3D11UnorderedAccessView* u[2] = { a0.uav, b0.uav }; g_ctx->CSSetShader(csV, nullptr, 0); g_ctx->CSSetShaderResources(0, 2, s); g_ctx->CSSetUnorderedAccessViews(0, 2, u, nullptr); g_ctx->Dispatch(1, N, 3); g_ctx->CSSetUnorderedAccessViews(0, 3, nu, nullptr); g_ctx->CSSetShaderResources(0, 3, ns); }
        { ID3D11ShaderResourceView* s[3] = { a0.srv, b0.srv, foam[ping].srv }; ID3D11UnorderedAccessView* u[4] = { disp.uav, slope.uav, foam[ping ^ 1].uav, deriv.uav }; ID3D11UnorderedAccessView* nu4[4] = {}; g_ctx->CSSetShader(csAsm, nullptr, 0); g_ctx->CSSetShaderResources(0, 3, s); g_ctx->CSSetUnorderedAccessViews(0, 4, u, nullptr); g_ctx->Dispatch(N / 8, N / 8, 3); g_ctx->CSSetUnorderedAccessViews(0, 4, nu4, nullptr); g_ctx->CSSetShaderResources(0, 3, ns); ping ^= 1; }
    }
    g_ctx->GenerateMips(disp.srv);
    g_ctx->GenerateMips(slope.srv);
    g_ctx->GenerateMips(deriv.srv);
    g_ctx->GenerateMips(foam[ping].srv);
    // GPU timing: one more FFT frame (spectrum -> IFFT x2 -> assemble -> mips). Wait for the GPU to finish the
    // warm-up frames first, or the start timestamp lands before their queued work and the frame reads seconds.
    { D3D11_QUERY_DESC ed = { D3D11_QUERY_EVENT, 0 }; ID3D11Query* ev; g_dev->CreateQuery(&ed, &ev); g_ctx->End(ev); BOOL done = FALSE; while (g_ctx->GetData(ev, &done, sizeof(done), 0) != S_OK || !done) {} ev->Release(); }
    D3D11_QUERY_DESC qd = { D3D11_QUERY_TIMESTAMP_DISJOINT, 0 };
    ID3D11Query* qDis; g_dev->CreateQuery(&qd, &qDis);
    qd.Query = D3D11_QUERY_TIMESTAMP;
    ID3D11Query* qT[4]; for (int i = 0; i < 4; ++i) g_dev->CreateQuery(&qd, &qT[i]);
    g_ctx->Begin(qDis);
    g_ctx->End(qT[0]);
    { ID3D11UnorderedAccessView* u[2] = { a0.uav, b0.uav }; g_ctx->CSSetShader(csSpec, nullptr, 0); g_ctx->CSSetShaderResources(0, 1, &h0.srv); g_ctx->CSSetUnorderedAccessViews(0, 2, u, nullptr); g_ctx->Dispatch(N / 8, N / 8, 3); g_ctx->CSSetUnorderedAccessViews(0, 3, nu, nullptr); g_ctx->CSSetShaderResources(0, 3, ns); }
    { ID3D11ShaderResourceView* s[2] = { a0.srv, b0.srv }; ID3D11UnorderedAccessView* u[2] = { a1.uav, b1.uav }; g_ctx->CSSetShader(csH, nullptr, 0); g_ctx->CSSetShaderResources(0, 2, s); g_ctx->CSSetUnorderedAccessViews(0, 2, u, nullptr); g_ctx->Dispatch(1, N, 3); g_ctx->CSSetUnorderedAccessViews(0, 3, nu, nullptr); g_ctx->CSSetShaderResources(0, 3, ns); }
    { ID3D11ShaderResourceView* s[2] = { a1.srv, b1.srv }; ID3D11UnorderedAccessView* u[2] = { a0.uav, b0.uav }; g_ctx->CSSetShader(csV, nullptr, 0); g_ctx->CSSetShaderResources(0, 2, s); g_ctx->CSSetUnorderedAccessViews(0, 2, u, nullptr); g_ctx->Dispatch(1, N, 3); g_ctx->CSSetUnorderedAccessViews(0, 3, nu, nullptr); g_ctx->CSSetShaderResources(0, 3, ns); }
    { ID3D11ShaderResourceView* s[3] = { a0.srv, b0.srv, foam[ping].srv }; ID3D11UnorderedAccessView* u[4] = { disp.uav, slope.uav, foam[ping ^ 1].uav, deriv.uav }; ID3D11UnorderedAccessView* nu4[4] = {}; g_ctx->CSSetShader(csAsm, nullptr, 0); g_ctx->CSSetShaderResources(0, 3, s); g_ctx->CSSetUnorderedAccessViews(0, 4, u, nullptr); g_ctx->Dispatch(N / 8, N / 8, 3); g_ctx->CSSetUnorderedAccessViews(0, 4, nu4, nullptr); g_ctx->CSSetShaderResources(0, 3, ns); ping ^= 1; }
    g_ctx->GenerateMips(disp.srv);
    g_ctx->GenerateMips(slope.srv);
    g_ctx->GenerateMips(deriv.srv);
    g_ctx->GenerateMips(foam[ping].srv);
    g_ctx->End(qT[1]);

    // ---------------- camera + synthetic scene (Fox inputs)
    V3 eye = { 0, 9, 0 };
    V3 fwd = Norm(V3{ 0.15f, -0.16f, 1.0f });
    V3 right = Norm(Cross(V3{ 0, 1, 0 }, fwd));
    V3 up = Cross(fwd, right);
    float fovY = 55.0f * pi / 180.0f, fy = 1.0f / tanf(fovY * 0.5f), fx = fy * H / W, zn = 0.1f;
    float view[4][4] = { { right.x, right.y, right.z, -Dot(right, eye) }, { up.x, up.y, up.z, -Dot(up, eye) },
        { fwd.x, fwd.y, fwd.z, -Dot(fwd, eye) }, { 0, 0, 0, 1 } };
    float proj[4][4] = { { fx, 0, 0, 0 }, { 0, fy, 0, 0 }, { 0, 0, 0, zn }, { 0, 0, 1, 0 } };   // reversed infinite Z
    float pv[4][4];
    for (int i = 0; i < 4; ++i) for (int j = 0; j < 4; ++j) { pv[i][j] = 0; for (int k = 0; k < 4; ++k) pv[i][j] += proj[i][k] * view[k][j]; }
    float scene[30][4] = {};
    memcpy(scene[0], pv, 64); memcpy(scene[4], proj, 64); memcpy(scene[8], view, 64);
    // shadow: everything maps to the centre of cascade 0 (lit; the shadow texture holds 0)
    scene[12][0] = 0; scene[13][1] = 0; scene[14][2] = 0; scene[14][3] = 0.5f; scene[15][3] = 1;
    scene[16][3] = 0.5f;
    scene[20][0] = eye.x; scene[20][1] = eye.y; scene[20][2] = eye.z; scene[20][3] = 1;
    scene[21][2] = zn; scene[21][3] = 0;
    scene[22][0] = (float)W; scene[22][1] = (float)H;
    scene[23][2] = 9.6342e-05f;
    scene[25][0] = 1.0f / log2f(4000.0f); scene[25][1] = 1;
    scene[29][0] = 2048;
    ID3D11Buffer* sceneCb = Cb(scene, sizeof(scene));
    float sys[4][4] = { { 0 }, { (float)W, (float)H, 0, 0 }, { (float)W, (float)H, 1.0f / W, 1.0f / H }, { 0 } };
    ID3D11Buffer* sysCb = Cb(sys, sizeof(sys));
    float light[11][4] = {}; light[8][0] = 0; light[8][1] = 0; light[8][3] = 0;
    ID3D11Buffer* lightCb = Cb(light, sizeof(light));
    // cPSMaterial (= cVSMaterial) from the capture
    float mat[8][4] = { { -0.5322f, -0.39915f, -23.4f, 1.75f }, { 0.8f, 0.6f, 1, 32 }, { 0.018f, 0.8f, 5, 2 }, { -0.59756f, 0.044437f, 0.80059f, 0 },
        { 4.8659f, 0.6f, 0.45333f, 0.60289f }, { 50, 220, 100, 0.55556f }, { 0.605f, 16.234f, 32.149f, 0 }, { 1812.6f, 1812.6f, 1812.6f, 0 } };
    ID3D11Buffer* matCb = Cb(mat, sizeof(mat));
    float obj[13][4] = {};
    obj[4][0] = 1; obj[5][1] = 1; obj[6][2] = 1; obj[7][3] = 1; obj[5][3] = 0;   // sea level 0
    V3 sun = Norm(V3{ 0.25f, 0.30f, 0.92f });   // low sun ahead: glitter path toward the camera
    obj[9][0] = sun.x; obj[9][1] = sun.y; obj[9][2] = sun.z;
    ID3D11Buffer* objCb = Cb(obj, sizeof(obj));
    float wp[64] = {};
    wp[41] = 0.7f;   // foam sharpness (plugin default)
    if (getenv("WP_FOAM_SHARP")) wp[41] = (float)atof(getenv("WP_FOAM_SHARP"));
    wp[0] = 31; wp[1] = 13.0f; wp[2] = argc > 3 ? (float)atof(argv[3]) : 0.0f; wp[3] = 1;
    wp[4] = 1; wp[5] = 1.1f; wp[6] = 0.35f; wp[7] = 1;
    wp[8] = 1; wp[9] = 1; wp[10] = 1; wp[11] = 1;
    wp[12] = 1; wp[13] = 8; wp[14] = 1.5f; wp[15] = 1;
    wp[16] = 250; wp[17] = 37; wp[18] = 5.5f; wp[19] = 600;
    wp[20] = 0; wp[21] = 1; wp[22] = 1.0f / 30.0f; wp[23] = 64;
    wp[28] = 90; wp[29] = 1; wp[30] = 1; wp[31] = 0;
    if (getenv("WP_SSR")) wp[8] = (float)atof(getenv("WP_SSR"));
    if (getenv("WP_CAUSTICS")) wp[21] = (float)atof(getenv("WP_CAUSTICS"));
    if (getenv("WP_GLITTER")) wp[12] = (float)atof(getenv("WP_GLITTER"));
    if (getenv("WP_REFR")) wp[9] = (float)atof(getenv("WP_REFR"));
    ID3D11Buffer* waterCb = Cb(wp, sizeof(wp));

    // Synthetic sky (encoded 0..1, as Fox's LDR frame): gradient, a glow round the sun, cloud bands. The sky map pass
    // (water_skypano_cs.hlsl) must reproduce it in every direction it sees; the ocean then reflects it (WP_SKY=0: unbound, palette).
    auto skyColour = [&](V3 d) -> V3 {
        float el = fmaxf(d.y, 0.0f), az = atan2f(d.z, d.x);
        float t = sqrtf(el);
        V3 c = V3{ 0.75f, 0.72f, 0.68f } * (1 - t) + V3{ 0.25f, 0.42f, 0.75f } * t;
        float sd = fmaxf(Dot(d, sun), 0.0f);
        c = c + V3{ 0.25f, 0.2f, 0.1f } * powf(sd, 64.0f);
        float band = 0.5f + 0.5f * sinf(az * 7.0f) * sinf(el * 25.0f + 1.0f);
        float cloud = fminf(fmaxf((band - 0.6f) / 0.15f, 0.0f), 1.0f);
        c = c * (1 - cloud) + V3{ 0.92f, 0.92f, 0.94f } * cloud;
        return c;
    };
    // Scene raycast: seabed y = -12 (sand), pillar radius 5 at (6, *, 45) from y=-12 to +14 (orange), sky = skyColour.
    std::vector<float> depth(W * H);
    std::vector<unsigned> color(W * H);
    for (UINT y = 0; y < H; ++y)
        for (UINT x = 0; x < W; ++x)
        {
            float ndcX = (x + 0.5f) / W * 2 - 1, ndcY = 1 - (y + 0.5f) / H * 2;
            V3 dir = Norm(fwd + right * (ndcX / fx) + up * (ndcY / fy));
            float tBest = 1e9f; V3 c = skyColour(dir); float dOut = 0;   // sky/clear: depth 0
            if (dir.y < 0) { float t = (-12 - eye.y) / dir.y; if (t < tBest) { tBest = t; V3 p = eye + dir * t; float chk = (fmodf(fabsf(p.x * 0.5f), 2.0f) > 1.0f) ^ (fmodf(fabsf(p.z * 0.5f), 2.0f) > 1.0f) ? 0.05f : 0.0f; c = { 0.62f + chk, 0.55f + chk, 0.40f + chk }; } }
            // pillar
            float ox = eye.x - 6, oz = eye.z - 45;
            float A = dir.x * dir.x + dir.z * dir.z, B = 2 * (ox * dir.x + oz * dir.z), C = ox * ox + oz * oz - 25;
            float disc = B * B - 4 * A * C;
            if (disc > 0) { float t = (-B - sqrtf(disc)) / (2 * A); V3 p = eye + dir * t; if (t > 0 && t < tBest && p.y > -12 && p.y < 14) { tBest = t; float shade = 0.6f + 0.4f * fmaxf(0, (p.x - 6) / 5 * sun.x + (p.z - 45) / 5 * sun.z); c = { 0.78f * shade, 0.42f * shade, 0.2f * shade }; if (p.y < 0.6f && p.y > -0.2f) c = c * 0.6f; } }
            if (tBest < 1e8f) { float vz = Dot(dir * tBest, fwd); dOut = zn / vz; }
            depth[y * W + x] = dOut;
            unsigned r = (unsigned)(fminf(c.x, 1) * 255), g = (unsigned)(fminf(c.y, 1) * 255), bl = (unsigned)(fminf(c.z, 1) * 255);
            color[y * W + x] = 0xff000000u | (r << 16) | (g << 8) | bl;   // BGRA
        }
    ID3D11Texture2D* depthTex = nullptr;
    ID3D11ShaderResourceView* depthSrv = Tex2D(W, H, DXGI_FORMAT_R32_FLOAT, depth.data(), W * 4, &depthTex);
    ID3D11ShaderResourceView* copySrv = Tex2D(W, H, DXGI_FORMAT_B8G8R8A8_UNORM, color.data(), W * 4);
    // depth-stencil (pillar occludes the water) initialised with the same depth
    D3D11_TEXTURE2D_DESC dd = {};
    dd.Width = W; dd.Height = H; dd.MipLevels = 1; dd.ArraySize = 1; dd.Format = DXGI_FORMAT_D32_FLOAT; dd.SampleDesc.Count = 1; dd.BindFlags = D3D11_BIND_DEPTH_STENCIL;
    ID3D11Texture2D* dsTex; g_dev->CreateTexture2D(&dd, nullptr, &dsTex);
    ID3D11DepthStencilView* dsv; g_dev->CreateDepthStencilView(dsTex, nullptr, &dsv);
    // colour target starts as the scene (what Fox has drawn before the ocean)
    D3D11_TEXTURE2D_DESC rd = {};
    rd.Width = W; rd.Height = H; rd.MipLevels = 1; rd.ArraySize = 1; rd.Format = DXGI_FORMAT_B8G8R8A8_UNORM; rd.SampleDesc.Count = 1; rd.BindFlags = D3D11_BIND_RENDER_TARGET;
    D3D11_SUBRESOURCE_DATA csd = { color.data(), W * 4, 0 };
    ID3D11Texture2D* rtTex; g_dev->CreateTexture2D(&rd, &csd, &rtTex);
    ID3D11RenderTargetView* rtv; g_dev->CreateRenderTargetView(rtTex, nullptr, &rtv);
    // depth buffer content: draw nothing but write via a clear + copy is not possible for D32 from R32:
    // instead the PS edge term (scene depth vs water) hides water behind the pillar; depth test only vs 0.
    g_ctx->ClearDepthStencilView(dsv, D3D11_CLEAR_DEPTH, 0.0f, 0);

    // Fox textures: fog (0,0,0,1), shadow 0 (lit), flat detail normal (0.5), neutral foam/noise
    std::vector<unsigned short> fog(512 * 256 * 4, 0);
    for (size_t i = 0; i < fog.size(); i += 4) fog[i + 3] = 0x3c00;   // half 1.0
    ID3D11ShaderResourceView* fogSrv = Tex2D(512, 256, DXGI_FORMAT_R16G16B16A16_FLOAT, fog.data(), 512 * 8);
    std::vector<float> sh(64 * 64, 0.0f);
    ID3D11ShaderResourceView* shadowSrv = Tex2D(64, 64, DXGI_FORMAT_R32_FLOAT, sh.data(), 64 * 4);
    std::vector<unsigned> flat(64 * 64, 0x80808080u);
    ID3D11ShaderResourceView* flatSrv = Tex2D(64, 64, DXGI_FORMAT_R8G8B8A8_UNORM, flat.data(), 64 * 4);
    std::vector<unsigned> noise(256 * 256);
    unsigned seed = 12345;
    for (auto& n : noise) { seed = seed * 1664525u + 1013904223u; unsigned v = (seed >> 24); n = 0xff000000u | (v << 16) | (((v * 7) & 255) << 8) | ((v * 13) & 255); }
    ID3D11ShaderResourceView* noiseSrv = Tex2D(256, 256, DXGI_FORMAT_R8G8B8A8_UNORM, noise.data(), 256 * 4);

    // samplers
    ID3D11SamplerState *sPoint, *sLinWrap, *sLinClamp, *sAniso, *sCmp;
    D3D11_SAMPLER_DESC sdsc = {};
    sdsc.Filter = D3D11_FILTER_MIN_MAG_MIP_POINT; sdsc.AddressU = sdsc.AddressV = sdsc.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP; sdsc.MaxLOD = D3D11_FLOAT32_MAX;
    g_dev->CreateSamplerState(&sdsc, &sPoint);
    sdsc.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR; g_dev->CreateSamplerState(&sdsc, &sLinClamp);
    sdsc.AddressU = sdsc.AddressV = sdsc.AddressW = D3D11_TEXTURE_ADDRESS_WRAP; g_dev->CreateSamplerState(&sdsc, &sLinWrap);
    sdsc.Filter = D3D11_FILTER_ANISOTROPIC; sdsc.MaxAnisotropy = 8; g_dev->CreateSamplerState(&sdsc, &sAniso);
    sdsc.Filter = D3D11_FILTER_COMPARISON_MIN_MAG_LINEAR_MIP_POINT; sdsc.ComparisonFunc = D3D11_COMPARISON_LESS; sdsc.AddressU = sdsc.AddressV = sdsc.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
    g_dev->CreateSamplerState(&sdsc, &sCmp);

    // pipeline
    // From the flat deploy folder (dist/), exactly as the plugin compiles them in the game folder.
    ID3DBlob* vsb = Compile(L"dist\\mgsvcs_shaders\\water_ocean_grid_vs.hlsl", "vs_5_0", nullptr);
    ID3DBlob* psb = Compile(L"dist\\mgsvcs_shaders\\a0f7776719426909-ps_replace.hlsl", "ps_5_0", nullptr);
    if (!vsb || !psb) return 1;
    ID3D11VertexShader* vs; g_dev->CreateVertexShader(vsb->GetBufferPointer(), vsb->GetBufferSize(), nullptr, &vs);
    ID3D11PixelShader* ps; g_dev->CreatePixelShader(psb->GetBufferPointer(), psb->GetBufferSize(), nullptr, &ps);
    D3D11_BLEND_DESC bdsc = {};
    bdsc.RenderTarget[0].BlendEnable = TRUE; bdsc.RenderTarget[0].SrcBlend = D3D11_BLEND_ONE; bdsc.RenderTarget[0].DestBlend = D3D11_BLEND_INV_SRC_ALPHA;
    bdsc.RenderTarget[0].BlendOp = D3D11_BLEND_OP_ADD; bdsc.RenderTarget[0].SrcBlendAlpha = D3D11_BLEND_ONE; bdsc.RenderTarget[0].DestBlendAlpha = D3D11_BLEND_INV_SRC_ALPHA;
    bdsc.RenderTarget[0].BlendOpAlpha = D3D11_BLEND_OP_ADD; bdsc.RenderTarget[0].RenderTargetWriteMask = 15;
    ID3D11BlendState* bs; g_dev->CreateBlendState(&bdsc, &bs);
    D3D11_DEPTH_STENCIL_DESC dsd = {}; dsd.DepthEnable = TRUE; dsd.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ALL; dsd.DepthFunc = D3D11_COMPARISON_GREATER_EQUAL;
    ID3D11DepthStencilState* dss; g_dev->CreateDepthStencilState(&dsd, &dss);
    D3D11_RASTERIZER_DESC rsd = {}; rsd.FillMode = D3D11_FILL_SOLID; rsd.CullMode = D3D11_CULL_NONE; rsd.DepthClipEnable = TRUE;
    ID3D11RasterizerState* rs; g_dev->CreateRasterizerState(&rsd, &rs);

    ID3D11Buffer* vsCbs[13] = {}; vsCbs[2] = sceneCb; vsCbs[4] = matCb; vsCbs[5] = objCb; vsCbs[12] = waterCb;
    g_ctx->VSSetConstantBuffers(0, 13, vsCbs);
    ID3D11Buffer* psCbs[13] = {}; psCbs[0] = sysCb; psCbs[2] = sceneCb; psCbs[3] = lightCb; psCbs[4] = matCb; psCbs[5] = objCb; psCbs[12] = waterCb;
    g_ctx->PSSetConstantBuffers(0, 13, psCbs);
    g_ctx->VSSetShaderResources(21, 1, &disp.srv);
    ID3D11SamplerState* smp[16] = {}; smp[9] = sPoint; smp[10] = sLinWrap; smp[11] = sLinClamp; smp[12] = sAniso; smp[15] = sCmp;
    g_ctx->VSSetSamplers(0, 16, smp);
    g_ctx->PSSetSamplers(0, 16, smp);
    // the sky map from that frame (the plugin builds it at the sea's first draw, from the same frame copy)
    ID3D11ShaderResourceView* panoSrv = nullptr;
    ID3D11ShaderResourceView* rowsSrv = nullptr;
    if (!getenv("WP_SKY") || atoi(getenv("WP_SKY")) != 0)
    {
        ID3DBlob* pb = Compile(L"dist\\mgsvcs_shaders\\water_skypano_cs.hlsl", "cs_5_0", nullptr);
        if (!pb) return 1;
        ID3D11ComputeShader* pcs = nullptr;
        g_dev->CreateComputeShader(pb->GetBufferPointer(), pb->GetBufferSize(), nullptr, &pcs);
        D3D11_TEXTURE2D_DESC td = {};
        td.Width = 512; td.Height = 128; td.MipLevels = td.ArraySize = 1; td.Format = DXGI_FORMAT_R16G16B16A16_FLOAT; td.SampleDesc.Count = 1;
        td.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS;
        ID3D11Texture2D* pt[2] = {};
        ID3D11ShaderResourceView* ps2[2] = {};
        ID3D11UnorderedAccessView* pu = nullptr;
        for (int i = 0; i < 2; ++i) { g_dev->CreateTexture2D(&td, nullptr, &pt[i]); g_dev->CreateShaderResourceView(pt[i], nullptr, &ps2[i]); }
        g_dev->CreateUnorderedAccessView(pt[1], nullptr, &pu);
        float pc[4] = { 0.25f, 1.0f / 3600.0f, 1.0f, 0.0f };
        ID3D11Buffer* pcb = Cb(pc, sizeof(pc));
        g_ctx->CSSetShader(pcs, nullptr, 0);
        ID3D11Buffer* ccb[11] = {}; ccb[0] = sysCb; ccb[2] = sceneCb; ccb[10] = pcb;
        g_ctx->CSSetConstantBuffers(0, 11, ccb);
        ID3D11ShaderResourceView* cin[3] = { copySrv, depthSrv, ps2[0] };
        g_ctx->CSSetShaderResources(0, 3, cin);
        g_ctx->CSSetSamplers(0, 1, &sLinClamp);
        g_ctx->CSSetUnorderedAccessViews(0, 1, &pu, nullptr);
        g_ctx->Dispatch(64, 16, 1);
        ID3D11ShaderResourceView* nsr[3] = {};
        ID3D11UnorderedAccessView* nu = nullptr;
        g_ctx->CSSetShaderResources(0, 3, nsr);
        g_ctx->CSSetUnorderedAccessViews(0, 1, &nu, nullptr);
        panoSrv = ps2[1];
        {
            // rows_main: mean per elevation row, unseen rows filled from the nearest seen one
            ID3DBlob* rb = nullptr;
            ID3DBlob* re = nullptr;
            if (FAILED(D3DCompileFromFile(L"dist\\mgsvcs_shaders\\water_skypano_cs.hlsl", nullptr, D3D_COMPILE_STANDARD_FILE_INCLUDE, "rows_main", "cs_5_0",
                    D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &rb, &re)))
            {
                printf("rows_main compile failed: %s\n", re ? (const char*)re->GetBufferPointer() : "");
                return 1;
            }
            ID3D11ComputeShader* rcs = nullptr;
            g_dev->CreateComputeShader(rb->GetBufferPointer(), rb->GetBufferSize(), nullptr, &rcs);
            D3D11_TEXTURE2D_DESC rd2 = {};
            rd2.Width = 1; rd2.Height = 128; rd2.MipLevels = rd2.ArraySize = 1; rd2.Format = DXGI_FORMAT_R16G16B16A16_FLOAT; rd2.SampleDesc.Count = 1;
            rd2.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS;
            ID3D11Texture2D* rt2 = nullptr;
            ID3D11UnorderedAccessView* ru = nullptr;
            g_dev->CreateTexture2D(&rd2, nullptr, &rt2);
            g_dev->CreateShaderResourceView(rt2, nullptr, &rowsSrv);
            g_dev->CreateUnorderedAccessView(rt2, nullptr, &ru);
            g_ctx->CSSetShader(rcs, nullptr, 0);
            g_ctx->CSSetShaderResources(0, 1, &panoSrv);
            g_ctx->CSSetUnorderedAccessViews(0, 1, &ru, nullptr);
            g_ctx->Dispatch(1, 1, 1);
            g_ctx->CSSetShaderResources(0, 3, nsr);
            g_ctx->CSSetUnorderedAccessViews(0, 1, &nu, nullptr);
        }
        // check: every texel the pass saw must hold the sky colour of its own direction (projection + mapping)
        D3D11_TEXTURE2D_DESC sd2 = td; sd2.BindFlags = 0; sd2.Usage = D3D11_USAGE_STAGING; sd2.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        ID3D11Texture2D* st = nullptr;
        g_dev->CreateTexture2D(&sd2, nullptr, &st);
        g_ctx->CopyResource(st, pt[1]);
        D3D11_MAPPED_SUBRESOURCE m;
        g_ctx->Map(st, 0, D3D11_MAP_READ, 0, &m);
        int seen = 0;
        double errSum = 0.0, errMax = 0.0;
        for (int y = 0; y < 128; ++y)
            for (int x = 0; x < 512; ++x)
            {
                const unsigned short* q = (const unsigned short*)((const char*)m.pData + y * m.RowPitch) + x * 4;
                auto h2f = [](unsigned short h) { unsigned e = (h >> 10) & 31, f = h & 1023; float v = e == 0 ? f / 1024.0f * powf(2.0f, -14.0f) : (1 + f / 1024.0f) * powf(2.0f, (float)e - 15.0f); return (h & 0x8000) ? -v : v; };
                if (h2f(q[3]) < 0.5f) continue;
                float u = (x + 0.5f) / 512.0f, v = (y + 0.5f) / 128.0f;
                float az = (u - 0.5f) * 2 * pi, tt = 1 - v, el = tt * tt * 0.5f * pi;
                V3 d = { cosf(el) * cosf(az), sinf(el), cosf(el) * sinf(az) };
                V3 ref = skyColour(d);
                double e = fmax(fabs(h2f(q[0]) - fminf(ref.x, 1)), fmax(fabs(h2f(q[1]) - fminf(ref.y, 1)), fabs(h2f(q[2]) - fminf(ref.z, 1))));
                errSum += e; errMax = fmax(errMax, e); ++seen;
            }
        g_ctx->Unmap(st, 0);
        printf("sky map: %d of %d texels seen; colour error vs the sky function: mean %.4f, max %.4f\n", seen, 512 * 128, seen ? errSum / seen : 0.0, errMax);
        // write it as a PNG source (raw bgra8) for a look
        std::vector<unsigned> img(512 * 128);
        g_ctx->Map(st, 0, D3D11_MAP_READ, 0, &m);
        for (int y = 0; y < 128; ++y)
            for (int x = 0; x < 512; ++x)
            {
                const unsigned short* q = (const unsigned short*)((const char*)m.pData + y * m.RowPitch) + x * 4;
                auto h2f = [](unsigned short h) { unsigned e = (h >> 10) & 31, f = h & 1023; float v = e == 0 ? f / 1024.0f * powf(2.0f, -14.0f) : (1 + f / 1024.0f) * powf(2.0f, (float)e - 15.0f); return (h & 0x8000) ? -v : v; };
                unsigned r = (unsigned)(fminf(fmaxf(h2f(q[0]), 0), 1) * 255), g = (unsigned)(fminf(fmaxf(h2f(q[1]), 0), 1) * 255), b = (unsigned)(fminf(fmaxf(h2f(q[2]), 0), 1) * 255);
                img[y * 512 + x] = 0xff000000u | (r << 16) | (g << 8) | b;
            }
        g_ctx->Unmap(st, 0);
        FILE* f = nullptr;
        fopen_s(&f, (out + "\\skymap_512x128.bgra").c_str(), "wb");
        if (f) { fwrite(img.data(), 4, img.size(), f); fclose(f); }
    }
    ID3D11ShaderResourceView* psSrv[29] = {};
    psSrv[1] = flatSrv; psSrv[2] = noiseSrv; psSrv[3] = noiseSrv; psSrv[4] = flatSrv; psSrv[5] = noiseSrv;
    psSrv[12] = fogSrv; psSrv[13] = depthSrv; psSrv[14] = shadowSrv;
    psSrv[20] = copySrv; psSrv[21] = disp.srv; psSrv[22] = slope.srv; psSrv[23] = foam[ping].srv; psSrv[24] = nullptr; psSrv[26] = deriv.srv;
    psSrv[27] = panoSrv;   // the real sky (WP_SKY=0: none, Fox's palette)
    psSrv[28] = rowsSrv;   // its mean per elevation row
    g_ctx->PSSetShaderResources(0, 29, psSrv);
    D3D11_VIEWPORT vp = { 0, 0, (float)W, (float)H, 0, 1 };
    g_ctx->RSSetViewports(1, &vp);
    g_ctx->RSSetState(rs);
    g_ctx->OMSetRenderTargets(1, &rtv, dsv);
    float bf[4] = {};
    g_ctx->OMSetBlendState(bs, bf, 0xffffffff);
    g_ctx->OMSetDepthStencilState(dss, 0);
    g_ctx->IASetInputLayout(nullptr);
    g_ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    g_ctx->VSSetShader(vs, nullptr, 0);
    g_ctx->PSSetShader(ps, nullptr, 0);
    for (int k = 0; k < 150; ++k) g_ctx->Draw((200u - 1u) * 192u * 6u, 0);   // warm-up: let the GPU clock up
    g_ctx->End(qT[2]);
    for (int k = 0; k < 50; ++k) g_ctx->Draw((200u - 1u) * 192u * 6u, 0);
    g_ctx->End(qT[3]);
    g_ctx->End(qDis);
    D3D11_QUERY_DATA_TIMESTAMP_DISJOINT dis;
    while (g_ctx->GetData(qDis, &dis, sizeof(dis), 0) != S_OK) {}
    UINT64 t[4];
    for (int i = 0; i < 4; ++i) while (g_ctx->GetData(qT[i], &t[i], sizeof(UINT64), 0) != S_OK) {}
    if (!dis.Disjoint)
    {
        printf("GPU: FFT frame %.3f ms, ocean draw (grid + PS, 2560x1440, ocean fills ~65%% of screen) %.3f ms\n",
            (t[1] - t[0]) * 1000.0 / dis.Frequency, (t[3] - t[2]) * 1000.0 / dis.Frequency / 50.0);
    }

    // read back
    rd.BindFlags = 0; rd.Usage = D3D11_USAGE_STAGING; rd.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    ID3D11Texture2D* st; g_dev->CreateTexture2D(&rd, nullptr, &st);
    g_ctx->CopyResource(st, rtTex);
    D3D11_MAPPED_SUBRESOURCE m; g_ctx->Map(st, 0, D3D11_MAP_READ, 0, &m);
    std::string path = out + "\\preview_" + std::to_string((int)wp[2]) + "_" + std::to_string((int)wind) + ".bgra";
    FILE* f = nullptr; fopen_s(&f, path.c_str(), "wb");
    for (UINT y = 0; y < H; ++y) fwrite((char*)m.pData + y * m.RowPitch, 4, W, f);
    fclose(f);
    g_ctx->Unmap(st, 0);
    printf("wrote %s\n", path.c_str());
    return 0;
}
