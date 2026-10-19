// Rain combine emulator (S2, ADR-0044 amendment 2026-10-17 (2)): Fox's rain lighting combine DR_TonemapRainFilter_ps
// (d7138b85de8a18b7, its DXBC as dumped from rain_africa.rdc EID 19400: analysis/raw/dxbc_rain_africa_19400_PS_*.bin) and
// our copy (src/shaders/replacements/d7138b85de8a18b7-ps_replace.hlsl = the normal combine copy with MGSVCS_RAIN) run on the
// real GPU over the same synthetic inputs, into RGBA32F targets, and compared. The capture itself is gone, so the inputs are
// generated: G-buffer, light buffers, depth 1-300 m plus sky, fog atlas, occlusion, floor map, a mipped cube and a shelter map;
// constants are the rain frame's (analysis/rain_combine_distant_sun_recon.md 1.5) with a camera at its eye position.
//
// Cases:
//   1 rain frame constants                        Fox vs ours (plain copy, as the plugin binds it with every extra off)
//   2 strong sheen (scale x3, bias 0.05)           Fox vs ours (plain)
//   3 strong sheen                                 Fox vs ours (extras variant, every extra unbound -> must equal Fox)
//   4 strong sheen, open sky (shelter map white)   Fox vs ours _NoIR (no shelter map: the same maths with shelter = 1)
//   5 strong sheen vs sheen scale 0                Fox vs Fox: how much the sheen adds (it must be exercised)
// Pass: max |difference| <= 2e-4 on every channel in cases 1-4 (rounding: Fox's shader was built without optimisation).
//
// Usage: tests\emu\run_rain_emu.bat   (repo root; needs MSVC). Exit code 0 = all cases pass.

#define _CRT_SECURE_NO_WARNINGS
#include <d3d11.h>
#include <d3dcompiler.h>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <string>
#include <vector>

#pragma comment(lib, "d3d11.lib")
#pragma comment(lib, "d3dcompiler.lib")

static ID3D11Device* g_dev = nullptr;
static ID3D11DeviceContext* g_ctx = nullptr;
static const int W = 256;
static const int H = 144;

// Includes as the plugin sees them (one flat mgsvcs_shaders folder): replacements first, then common.
class FlatInclude : public ID3DInclude
{
public:
    HRESULT __stdcall Open(D3D_INCLUDE_TYPE, LPCSTR name, LPCVOID, LPCVOID* data, UINT* bytes) override
    {
        const char* dirs[2] = { "src\\shaders\\replacements\\", "src\\shaders\\common\\" };
        for (const char* d : dirs)
        {
            std::ifstream f(std::string(d) + name, std::ios::binary);
            if (f)
            {
                std::string s((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
                char* p = (char*)malloc(s.size());
                memcpy(p, s.data(), s.size());
                *data = p;
                *bytes = (UINT)s.size();
                return S_OK;
            }
        }
        return E_FAIL;
    }
    HRESULT __stdcall Close(LPCVOID data) override
    {
        free((void*)data);
        return S_OK;
    }
};

static unsigned g_seed = 12345u;
static float rnd()
{
    g_seed = g_seed * 1664525u + 1013904223u;
    return (float)((g_seed >> 8) & 0xFFFFFF) / 16777216.0f;
}

// EMU_RAIN_SMOOTH=1: low-frequency inputs (as a real G-buffer is at pixel scale) instead of white noise per texel. Noise puts
// every 1/256 bilinear step at full contrast, so one bit of rounding in a texture address shows up at 1e-3; smooth inputs
// measure the maths.
static bool g_smooth = false;
static float field(int x, int y, int k)
{
    if (!g_smooth)
    {
        return rnd();
    }
    return 0.5f + 0.45f * sinf(0.031f * x * (1 + k % 3) + 0.7f * k) * cosf(0.027f * y * (1 + k % 2) + 1.3f * k);
}

static ID3D11ShaderResourceView* tex2d(DXGI_FORMAT fmt, int w, int h, const void* data, int pitch, bool mips)
{
    D3D11_TEXTURE2D_DESC td = {};
    td.Width = w;
    td.Height = h;
    td.MipLevels = mips ? 0 : 1;
    td.ArraySize = 1;
    td.Format = fmt;
    td.SampleDesc.Count = 1;
    td.BindFlags = D3D11_BIND_SHADER_RESOURCE | (mips ? D3D11_BIND_RENDER_TARGET : 0);
    td.MiscFlags = mips ? D3D11_RESOURCE_MISC_GENERATE_MIPS : 0;
    ID3D11Texture2D* t = nullptr;
    D3D11_SUBRESOURCE_DATA sd = { data, (UINT)pitch, 0 };
    if (FAILED(g_dev->CreateTexture2D(&td, mips ? nullptr : &sd, &t)))
    {
        return nullptr;
    }
    ID3D11ShaderResourceView* v = nullptr;
    g_dev->CreateShaderResourceView(t, nullptr, &v);
    if (mips)
    {
        g_ctx->UpdateSubresource(t, 0, nullptr, data, pitch, 0);
        g_ctx->GenerateMips(v);
    }
    t->Release();
    return v;
}

static ID3D11ShaderResourceView* cube(int s, const std::vector<unsigned>& faces)
{
    D3D11_TEXTURE2D_DESC td = {};
    td.Width = s;
    td.Height = s;
    td.MipLevels = 0;
    td.ArraySize = 6;
    td.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    td.SampleDesc.Count = 1;
    td.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET;
    td.MiscFlags = D3D11_RESOURCE_MISC_TEXTURECUBE | D3D11_RESOURCE_MISC_GENERATE_MIPS;
    ID3D11Texture2D* t = nullptr;
    if (FAILED(g_dev->CreateTexture2D(&td, nullptr, &t)))
    {
        return nullptr;
    }
    UINT mipCount = 1;
    for (int x = s; x > 1; x >>= 1)
    {
        ++mipCount;
    }
    for (int f = 0; f < 6; ++f)
    {
        g_ctx->UpdateSubresource(t, D3D11CalcSubresource(0, f, mipCount), nullptr, faces.data() + (size_t)f * s * s, s * 4, 0);
    }
    D3D11_SHADER_RESOURCE_VIEW_DESC vd = {};
    vd.Format = td.Format;
    vd.ViewDimension = D3D11_SRV_DIMENSION_TEXTURECUBE;
    vd.TextureCube.MipLevels = (UINT)-1;
    ID3D11ShaderResourceView* v = nullptr;
    g_dev->CreateShaderResourceView(t, &vd, &v);
    g_ctx->GenerateMips(v);
    t->Release();
    return v;
}

static ID3D11Buffer* cbuf(const void* data, int bytes)
{
    D3D11_BUFFER_DESC bd = {};
    bd.ByteWidth = (UINT)((bytes + 15) & ~15);
    bd.Usage = D3D11_USAGE_DEFAULT;
    bd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    std::vector<char> pad(bd.ByteWidth, 0);
    memcpy(pad.data(), data, bytes);
    D3D11_SUBRESOURCE_DATA sd = { pad.data(), 0, 0 };
    ID3D11Buffer* b = nullptr;
    g_dev->CreateBuffer(&bd, &sd, &b);
    return b;
}

static unsigned pack8(float r, float g, float b, float a)
{
    auto q = [](float v) { v = v < 0.0f ? 0.0f : (v > 1.0f ? 1.0f : v); return (unsigned)(v * 255.0f + 0.5f); };
    return q(r) | (q(g) << 8) | (q(b) << 16) | (q(a) << 24);
}

static ID3D11PixelShader* compile_ours(const char* file, int gi)
{
    D3D_SHADER_MACRO m[] = { { "MGSVCS_TONE_HUE", "0.000" }, { "MGSVCS_TONE_DEBUG", "0" }, { "MGSVCS_TONE_GI", gi ? "1" : "0" },
        { "MGSVCS_GI_INTENSITY", "6.0000" }, { nullptr, nullptr } };
    std::ifstream f(std::string("src\\shaders\\replacements\\") + file, std::ios::binary);
    std::string src((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    FlatInclude inc;
    ID3DBlob* blob = nullptr;
    ID3DBlob* err = nullptr;
    HRESULT hr = D3DCompile(src.data(), src.size(), file, m, &inc, "main", "ps_5_0", D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &blob,
        &err);
    if (err)
    {
        printf("%s (gi %d): %s\n", file, gi, (const char*)err->GetBufferPointer());
        err->Release();
    }
    if (FAILED(hr))
    {
        return nullptr;
    }
    ID3D11PixelShader* ps = nullptr;
    g_dev->CreatePixelShader(blob->GetBufferPointer(), blob->GetBufferSize(), nullptr, &ps);
    blob->Release();
    return ps;
}

static const char* kVs =
    "struct O { float4 pos : SV_Position; float4 clip : TEXCOORD0; };\n"
    "O main(uint id : SV_VertexID) {\n"
    "  float2 p = float2((id << 1) & 2, id & 2);\n"          // (0,0) (2,0) (0,2), as DR_TonemapRainFilter_vs
    "  O o; float2 c = float2(2.0 * p.x - 1.0, 1.0 - 2.0 * p.y);\n"
    "  o.pos = float4(c, 1.0, 1.0); o.clip = float4(c, 0.0, 0.0); return o; }\n";

struct Scene
{
    ID3D11ShaderResourceView* srv[14] = {};
    ID3D11SamplerState* smp[4] = {};
    ID3D11Buffer* cb0 = nullptr;
    ID3D11Buffer* cb2 = nullptr;
};

static std::vector<float> run(ID3D11PixelShader* ps, ID3D11VertexShader* vs, const Scene& sc, ID3D11Buffer* cb4)
{
    D3D11_TEXTURE2D_DESC td = {};
    td.Width = W;
    td.Height = H;
    td.MipLevels = 1;
    td.ArraySize = 1;
    td.Format = DXGI_FORMAT_R32G32B32A32_FLOAT;
    td.SampleDesc.Count = 1;
    td.BindFlags = D3D11_BIND_RENDER_TARGET;
    ID3D11Texture2D* rt = nullptr;
    g_dev->CreateTexture2D(&td, nullptr, &rt);
    ID3D11RenderTargetView* rtv = nullptr;
    g_dev->CreateRenderTargetView(rt, nullptr, &rtv);
    float clear[4] = { 0, 0, 0, 0 };
    g_ctx->ClearRenderTargetView(rtv, clear);
    g_ctx->OMSetRenderTargets(1, &rtv, nullptr);
    D3D11_VIEWPORT vp = { 0, 0, (float)W, (float)H, 0, 1 };
    g_ctx->RSSetViewports(1, &vp);
    g_ctx->IASetInputLayout(nullptr);
    g_ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    g_ctx->VSSetShader(vs, nullptr, 0);
    g_ctx->PSSetShader(ps, nullptr, 0);
    g_ctx->PSSetShaderResources(0, 14, sc.srv);
    g_ctx->PSSetSamplers(8, 4, sc.smp);
    ID3D11Buffer* cbs[5] = { sc.cb0, nullptr, sc.cb2, nullptr, cb4 };
    g_ctx->PSSetConstantBuffers(0, 5, cbs);
    g_ctx->Draw(3, 0);
    td.Usage = D3D11_USAGE_STAGING;
    td.BindFlags = 0;
    td.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    ID3D11Texture2D* st = nullptr;
    g_dev->CreateTexture2D(&td, nullptr, &st);
    g_ctx->CopyResource(st, rt);
    std::vector<float> out((size_t)W * H * 4);
    D3D11_MAPPED_SUBRESOURCE m = {};
    g_ctx->Map(st, 0, D3D11_MAP_READ, 0, &m);
    for (int y = 0; y < H; ++y)
    {
        memcpy(out.data() + (size_t)y * W * 4, (const char*)m.pData + (size_t)y * m.RowPitch, (size_t)W * 16);
    }
    g_ctx->Unmap(st, 0);
    st->Release();
    rtv->Release();
    rt->Release();
    return out;
}

static const std::vector<float>* g_dbgDepth = nullptr;   // inputs, for the outlier report
static const std::vector<float>* g_dbgDiff = nullptr;
static const std::vector<float>* g_dbgSpec = nullptr;

// Fox's tone curve x <= T ? x : T + b - 1 / (a (x - T + b)) has a pole at x = T - b (0.14667 with the rain frame's curve).
// Below T Fox multiplies the shoulder by 0, but the GPU driver turns Fox's unoptimised code into shoulder + mask (x - shoulder),
// which cancels catastrophically next to the pole: Fox's output snaps to multiples of 1/512 there (or NaN on it). Our copy
// returns x. Those values are counted apart (at most ~0.006 in one channel, on a sliver of brightness) and do not fail the gate.
static const double kPole = 0.6 - 0.453333;
static bool at_pole(size_t i, float ours)
{
    return (i % 4) != 3 && fabs((double)ours - kPole) < 0.01;
}
// exactly on the pole Fox's GPU code returns garbage of any size (0.25 seen, or NaN); ours returns x
static bool on_pole(size_t i, float ours)
{
    return (i % 4) != 3 && fabs((double)ours - kPole) < 2e-5;
}

static bool compare(const char* name, const std::vector<float>& a, const std::vector<float>& b, double tol)
{
    double maxd = 0.0, sum = 0.0, maxPole = 0.0;
    int bad = 0, nan = 0, pole = 0;
    for (size_t i = 0; i < a.size(); ++i)
    {
        if (a[i] != a[i] || b[i] != b[i])
        {
            if ((a[i] != a[i]) != (b[i] != b[i]))
            {
                if (b[i] == b[i] && at_pole(i, b[i]))
                {
                    ++pole;   // Fox NaN exactly on the pole, ours x
                }
                else
                {
                    ++nan;
                }
            }
            continue;
        }
        double d = fabs((double)a[i] - (double)b[i]);
        sum += d;
        if (tol >= 0.0 && d > tol && ((at_pole(i, b[i]) && d < 0.01) || on_pole(i, b[i])))
        {
            ++pole;
            maxPole = d > maxPole ? d : maxPole;
            continue;
        }
        maxd = d > maxd ? d : maxd;
        bad += d > tol;
    }
    bool ok = tol < 0.0 || (maxd <= tol && nan == 0);
    if (pole > 0)
    {
        printf("    (%d values at Fox's tone-curve pole x = T - b, max |d| %.3g: Fox's GPU rounding, not counted)\n", pole, maxPole);
    }
    if (!ok)   // the worst values: pixel, channel, both results (to tell rounding from a different branch)
    {
        std::vector<size_t> idx;
        for (size_t i = 0; i < a.size(); ++i)
        {
            double d = fabs((double)a[i] - (double)b[i]);
            if ((d > tol && !((at_pole(i, b[i]) && d < 0.01) || on_pole(i, b[i]))) || ((a[i] != a[i]) != (b[i] != b[i]) && !(b[i] == b[i] && at_pole(i, b[i]))))
            {
                idx.push_back(i);
            }
        }
        for (size_t k = 0; k < idx.size() && k < 6; ++k)
        {
            size_t i = idx[k];
            size_t px = i / 4;
            printf("    x %3zu y %3zu ch %zu: Fox %.7g ours %.7g | Fox rgba %.6g %.6g %.6g %.6g ours %.6g %.6g %.6g %.6g\n",
                px % W, px / W, i % 4, a[i], b[i], a[px * 4], a[px * 4 + 1], a[px * 4 + 2], a[px * 4 + 3], b[px * 4], b[px * 4 + 1],
                b[px * 4 + 2], b[px * 4 + 3]);
            if (g_dbgDepth)
            {
                float d = (*g_dbgDepth)[px];
                printf("        depth %.9g -> view z %.6g m | diff %.5g %.5g %.5g spec %.5g %.5g %.5g\n", d,
                    0.0690012f / (d - -1.72503e-05f), (*g_dbgDiff)[px * 4], (*g_dbgDiff)[px * 4 + 1], (*g_dbgDiff)[px * 4 + 2],
                    (*g_dbgSpec)[px * 4], (*g_dbgSpec)[px * 4 + 1], (*g_dbgSpec)[px * 4 + 2]);
            }
        }
    }
    printf("%-58s max |d| %.3g, mean %.3g, over %.0e: %d, NaN mismatches %d  %s\n", name, maxd, sum / (double)a.size(), tol < 0 ? 0.0 : tol,
        bad, nan, tol < 0.0 ? "(info)" : (ok ? "PASS" : "FAIL"));
    return ok;
}

int main()
{
    const char* sm = getenv("EMU_RAIN_SMOOTH");
    g_smooth = sm != nullptr && sm[0] == '1';
    if (FAILED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION, &g_dev, nullptr, &g_ctx)))
    {
        printf("no D3D11 device\n");
        return 2;
    }
    // Fox's shader, as dumped from the capture
    std::ifstream ff("analysis\\raw\\dxbc_rain_africa_19400_PS_d7138b85de8a18b7.bin", std::ios::binary);
    std::string fox((std::istreambuf_iterator<char>(ff)), std::istreambuf_iterator<char>());
    ID3D11PixelShader* foxPs = nullptr;
    if (fox.size() < 32 || FAILED(g_dev->CreatePixelShader(fox.data(), fox.size(), nullptr, &foxPs)))
    {
        printf("Fox's DXBC missing or rejected (analysis/raw/dxbc_rain_africa_19400_PS_d7138b85de8a18b7.bin)\n");
        return 2;
    }
    ID3D11PixelShader* ours = compile_ours("d7138b85de8a18b7-ps_replace.hlsl", 0);
    ID3D11PixelShader* oursGi = compile_ours("d7138b85de8a18b7-ps_replace.hlsl", 1);
    ID3D11PixelShader* oursNoIr = compile_ours("ecc2ed5838132f1a-ps_replace.hlsl", 0);
    ID3DBlob* vb = nullptr;
    ID3DBlob* ve = nullptr;
    D3DCompile(kVs, strlen(kVs), "vs", nullptr, nullptr, "main", "vs_5_0", 0, 0, &vb, &ve);
    ID3D11VertexShader* vs = nullptr;
    if (vb)
    {
        g_dev->CreateVertexShader(vb->GetBufferPointer(), vb->GetBufferSize(), nullptr, &vs);
    }
    if (!ours || !oursGi || !oursNoIr || !vs)
    {
        printf("compile failed\n");
        return 2;
    }

    // ---- camera at the rain frame's eye, looking 17 deg down
    const float eye[3] = { 2439.3f, 196.888f, -2430.82f };
    float f[3] = { 0.25f, -0.3f, 0.92f };
    float fl = sqrtf(f[0] * f[0] + f[1] * f[1] + f[2] * f[2]);
    for (float& v : f) v /= fl;
    float r[3] = { f[2], 0.0f, -f[0] };   // right = up x forward (up = +y)
    float rl = sqrtf(r[0] * r[0] + r[2] * r[2]);
    r[0] /= rl;
    r[2] /= rl;
    float u[3] = { f[1] * r[2] - f[2] * r[1], f[2] * r[0] - f[0] * r[2], f[0] * r[1] - f[1] * r[0] };   // forward x right
    float scene[30][4] = {};
    for (int i = 0; i < 3; ++i)   // rows 8..10: view -> world (columns: view x, y, z, translation)
    {
        scene[8 + i][0] = r[i];
        scene[8 + i][1] = u[i];
        scene[8 + i][2] = f[i];
        scene[8 + i][3] = eye[i];
    }
    scene[20][0] = eye[0];
    scene[20][1] = eye[1];
    scene[20][2] = eye[2];
    const float proj[4] = { -0.571429f, 0.321429f, 0.0690012f, -1.72503e-05f };
    memcpy(scene[21], proj, sizeof(proj));
    scene[23][0] = 0.0176f;
    scene[23][1] = 1.8f;
    scene[23][2] = 0.0317f;
    scene[25][0] = 0.0844f;
    scene[25][1] = 0.1171f;
    scene[28][0] = 0.0123f;    // camera centre offset: 0 in the capture; non-zero here to test that Fox's shift is copied
    scene[28][1] = -0.0071f;
    float sys[3][4] = {};
    sys[2][2] = 1.0f / W;
    sys[2][3] = 1.0f / H;

    Scene sc;
    sc.cb0 = cbuf(sys, sizeof(sys));
    sc.cb2 = cbuf(scene, sizeof(scene));

    // ---- inputs
    std::vector<unsigned> floorMap(256 * 256), rt2((size_t)W * H), nrm((size_t)W * H), alb((size_t)W * H), occ8((size_t)W * H);
    for (int i = 0; i < 256 * 256; ++i)
    {
        floorMap[i] = pack8(field(i % 256, i / 256, 1), field(i % 256, i / 256, 2), field(i % 256, i / 256, 3), field(i % 256, i / 256, 4));
    }
    std::vector<unsigned> faces(6 * 64 * 64);
    for (int i = 0; i < 6 * 64 * 64; ++i)
    {
        int x = i % 64, y = (i / 64) % 64, fc = i / 4096;
        faces[i] = pack8(0.5f + 0.5f * sinf(0.2f * x + fc), 0.5f + 0.5f * cosf(0.15f * y + 2 * fc), 0.4f + 0.3f * field(x, y, 5 + fc),
            0.2f + 0.6f * field(x, y, 11 + fc));
    }
    std::vector<unsigned> shelter(512 * 512), white(512 * 512, 0xFFFFFFFFu);
    for (int y = 0; y < 512; ++y)
    {
        for (int x = 0; x < 512; ++x)
        {
            bool roof = (x > 200 && x < 330 && y > 180 && y < 300) || (x > 380 && y < 90);
            // BGRA in memory (B8G8R8A8): R, B = heights (1 = nothing), G, A = transmittance
            float hR = 1.0f, hB = roof ? 0.36f + 0.2f * field(x, y, 17) : 1.0f, tG = 1.0f, tA = roof ? 0.1f * field(x, y, 18) : 1.0f;
            shelter[(size_t)y * 512 + x] = pack8(hB, tG, hR, tA);
        }
    }
    std::vector<float> diff((size_t)W * H * 4), spec((size_t)W * H * 4), depth((size_t)W * H), fog(512 * 256 * 4);
    for (int y = 0; y < H; ++y)
    {
        for (int x = 0; x < W; ++x)
        {
            size_t i = (size_t)y * W + x;
            float vz = 1.0f + 300.0f * powf((float)x / (W - 1), 2.2f) * (0.6f + 0.4f * (float)y / (H - 1));
            depth[i] = (y < 12) ? 0.0f : proj[2] / vz + proj[3];   // top rows: sky (depth 0)
            for (int c = 0; c < 3; ++c)
            {
                diff[i * 4 + c] = 4.0f * field(x, y, 20 + c) * field(x, y, 23 + c);
                spec[i * 4 + c] = 1.5f * field(x, y, 26 + c) * field(x, y, 29 + c);
            }
            diff[i * 4 + 3] = spec[i * 4 + 3] = 1.0f;
            rt2[i] = pack8(field(x, y, 32), field(x, y, 33), field(x, y, 34), field(x, y, 35));
            // view-space normal: mostly the world up direction seen from the camera, tilted at random (some walls / down)
            float n[3] = { r[1] + 0.8f * (field(x, y, 36) - 0.5f), u[1] + 0.8f * (field(x, y, 37) - 0.5f),
                f[1] + 0.8f * (field(x, y, 38) - 0.5f) };
            if (g_smooth ? (x > 200 && y > 100) : (i % 7) == 0)   // some down / wall facing pixels
            {
                n[1] = -n[1];
            }
            float nl = sqrtf(n[0] * n[0] + n[1] * n[1] + n[2] * n[2]);
            for (float& v : n) v /= nl;
            nrm[i] = pack8(n[0] * 0.5f + 0.5f, n[1] * 0.5f + 0.5f, sqrtf((n[2] + 1.0f) * 0.5f), 1.0f);
            alb[i] = pack8(field(x, y, 39), field(x, y, 40), field(x, y, 41), 1.0f);
            occ8[i] = (unsigned)(77 + (int)(field(x, y, 42) * 178.0f));
        }
    }
    for (int i = 0; i < 512 * 256; ++i)
    {
        int x = i % 512, y = i / 512;
        fog[(size_t)i * 4 + 0] = 0.3f + 0.2f * sinf(x * 0.05f);
        fog[(size_t)i * 4 + 1] = 0.3f + 0.2f * cosf(y * 0.07f);
        fog[(size_t)i * 4 + 2] = 0.4f;
        fog[(size_t)i * 4 + 3] = 0.5f + 0.5f * field(x, y, 43);
    }
    g_dbgDepth = &depth;
    g_dbgDiff = &diff;
    g_dbgSpec = &spec;
    std::vector<unsigned char> occ((size_t)W * H);
    for (size_t i = 0; i < occ.size(); ++i) occ[i] = (unsigned char)occ8[i];

    sc.srv[0] = tex2d(DXGI_FORMAT_R8G8B8A8_UNORM, 256, 256, floorMap.data(), 256 * 4, true);
    sc.srv[1] = cube(64, faces);
    sc.srv[2] = tex2d(DXGI_FORMAT_B8G8R8A8_UNORM, 512, 512, shelter.data(), 512 * 4, false);
    sc.srv[3] = tex2d(DXGI_FORMAT_R8G8B8A8_UNORM, W, H, rt2.data(), W * 4, false);
    sc.srv[4] = tex2d(DXGI_FORMAT_R8G8B8A8_UNORM, W, H, nrm.data(), W * 4, false);
    sc.srv[8] = tex2d(DXGI_FORMAT_R8G8B8A8_UNORM_SRGB, W, H, alb.data(), W * 4, false);
    sc.srv[9] = tex2d(DXGI_FORMAT_R32G32B32A32_FLOAT, W, H, diff.data(), W * 16, false);
    sc.srv[10] = tex2d(DXGI_FORMAT_R32G32B32A32_FLOAT, W, H, spec.data(), W * 16, false);
    sc.srv[11] = tex2d(DXGI_FORMAT_R32_FLOAT, W, H, depth.data(), W * 4, false);
    sc.srv[12] = tex2d(DXGI_FORMAT_R32G32B32A32_FLOAT, 512, 256, fog.data(), 512 * 16, false);
    sc.srv[13] = tex2d(DXGI_FORMAT_R8_UNORM, W, H, occ.data(), W, false);
    ID3D11ShaderResourceView* whiteSrv = tex2d(DXGI_FORMAT_B8G8R8A8_UNORM, 512, 512, white.data(), 512 * 4, false);
    for (int i : { 0, 1, 2, 3, 4, 8, 9, 10, 11, 12, 13 })
    {
        if (!sc.srv[i] || !whiteSrv)
        {
            printf("texture %d failed\n", i);
            return 2;
        }
    }
    D3D11_SAMPLER_DESC sd = {};
    sd.MaxLOD = D3D11_FLOAT32_MAX;
    sd.ComparisonFunc = D3D11_COMPARISON_NEVER;
    const D3D11_FILTER filt[4] = { D3D11_FILTER_MIN_MAG_MIP_POINT, D3D11_FILTER_MIN_MAG_MIP_POINT, D3D11_FILTER_MIN_MAG_MIP_LINEAR,
        D3D11_FILTER_MIN_MAG_MIP_LINEAR };
    const D3D11_TEXTURE_ADDRESS_MODE addr[4] = { D3D11_TEXTURE_ADDRESS_WRAP, D3D11_TEXTURE_ADDRESS_CLAMP, D3D11_TEXTURE_ADDRESS_WRAP,
        D3D11_TEXTURE_ADDRESS_CLAMP };
    for (int i = 0; i < 4; ++i)   // s8 point wrap, s9 point clamp, s10 linear wrap, s11 linear clamp
    {
        sd.Filter = filt[i];
        sd.AddressU = sd.AddressV = sd.AddressW = addr[i];
        g_dev->CreateSamplerState(&sd, &sc.smp[i]);
    }

    // ---- cPSMaterial: the rain frame's rows (recon 1.5), with [3] / [5] following this camera
    float mat[8][4] = { { 4.86592f, 0.6f, 0.453333f, 0.0f }, { 0.65f, 0.0f, 0.164938f, 0.65f }, { 0.0f, 5.0f, 30.0f, 170.0f },
        { eye[0], -eye[2], 0.047102f, eye[1] + 35.0f }, { 0.2f, 0.00714286f, 0.02f, 0.296677f }, { eye[0], eye[1], eye[2], 0.0f },
        { 0.0f, 0.0f, 0.0f, 0.0f }, { 0.614451f, 0.343707f, -1.0f, 1.0f } };
    ID3D11Buffer* cbReal = cbuf(mat, sizeof(mat));
    mat[1][0] = 1.95f;   // strong sheen: x3 the scale, bias 0.05
    mat[1][1] = 0.05f;
    ID3D11Buffer* cbStrong = cbuf(mat, sizeof(mat));
    mat[1][0] = 0.0f;    // no sheen
    mat[1][1] = 0.0f;
    ID3D11Buffer* cbNone = cbuf(mat, sizeof(mat));

    const double tol = 2e-4;
    bool ok = true;
    printf("rain combine emulator: %dx%d, Fox DXBC %zu bytes, %s inputs\n", W, H, fox.size(), g_smooth ? "smooth" : "noise");
    // determinism: the same shader twice on the same inputs must give the same bits
    compare("D1 determinism: Fox vs Fox", run(foxPs, vs, sc, cbReal), run(foxPs, vs, sc, cbReal), 0.0);
    compare("D2 determinism: ours vs ours", run(ours, vs, sc, cbReal), run(ours, vs, sc, cbReal), 0.0);
    // 0: no sheen at all -> only the shared base / fog / curve maths differ (isolates the rain term from the rest)
    ok &= compare("0 no sheen: Fox vs ours (plain)", run(foxPs, vs, sc, cbNone), run(ours, vs, sc, cbNone), tol);
    ok &= compare("1 rain frame constants: Fox vs ours (plain)", run(foxPs, vs, sc, cbReal), run(ours, vs, sc, cbReal), tol);
    std::vector<float> foxStrong = run(foxPs, vs, sc, cbStrong);
    ok &= compare("2 strong sheen: Fox vs ours (plain)", foxStrong, run(ours, vs, sc, cbStrong), tol);
    ok &= compare("3 strong sheen: Fox vs ours (extras variant, all unbound)", foxStrong, run(oursGi, vs, sc, cbStrong), tol);
    Scene open = sc;
    open.srv[2] = whiteSrv;
    ok &= compare("4 open sky: Fox vs ours _NoIR", run(foxPs, vs, open, cbStrong), run(oursNoIr, vs, open, cbStrong), tol);
    compare("5 sheen exercised: Fox strong vs Fox no sheen", foxStrong, run(foxPs, vs, sc, cbNone), -1.0);
    printf(ok ? "ALL PASS\n" : "SOME CASES FAILED\n");
    return ok ? 0 : 1;
}
