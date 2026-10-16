#define _CRT_SECURE_NO_WARNINGS
// Offline GPU check of soft hair edges (src/plugin/mgsvcs_hair.h). The plugin's own code creates and updates the hair
// texture (hair_after_dlaa) and binds it around a draw (HairEdgeScope), exactly as in the game; the pixel shader below
// repeats fox3ddf_hair_ps's cut-out lines (d5e8cbe4ed6207cf, analysis/materials.md "Hair": discard when
// alpha < t15.w * m_param.w or fade < t15.x, t15 read at (SV_Position - 0.5) / 8 with a point-wrap sampler).
//
// Image (256 x 136, alpha in R8): rows 0-7 a ramp (alpha = (x + 0.5) / 256) for exact checks, rows 8-135 synthetic hair
// strands (soft Gaussian cross-section, tapered tips). Cases:
//   A Fox (soft edges off)      B ours, 64 DLAA frames      C softness 0 (must equal Fox)
//   D DLAA stalled (must equal Fox, Fox's t15 untouched)   E another shader bound (no swap)
//   F hair shading: our copy of the hair shader (built through the same compile path) bound only for the hair shader
//   G our settings at b12 during a hair draw, Fox's b12 back after
// Writes <out>/hair_{fox,ours1,ours64}.r8 for tests/emu/hair_png.py; exit code 1 on any failed check.
#include <windows.h>
#include <d3d11.h>
#include <d3dcompiler.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <vector>

#pragma comment(lib, "d3d11.lib")
#pragma comment(lib, "d3dcompiler.lib")
#pragma warning(disable : 4505)   // the header's INI / create-hook helpers are not all used here

// ---- what mgsvcs_core.cpp provides to mgsvcs_hair.h
typedef HRESULT(STDMETHODCALLTYPE* CreatePixelShaderFn)(ID3D11Device*, const void*, SIZE_T, ID3D11ClassLinkage*,
    ID3D11PixelShader**);
static int g_dlaaEnable = 1;
static volatile int g_dlaaLive = 1;
static volatile DWORD g_lastDlaaEvalTick = 0;
static LONG g_meshDitherShift = 0;
static __declspec(thread) ID3D11DeviceContext* t_lastPsCtx = NULL;
static __declspec(thread) ID3D11PixelShader* t_lastPs = NULL;
static CreatePixelShaderFn g_origCreatePs = NULL;
static int g_inCreateMagenta = 0;
static void log_core(const char* line)
{
    printf("  log: %s\n", line);
}
#include "../../src/plugin/mgsvcs_hair.h"

// The core's cs_compile reads mgsvcs_shaders\<file> from the game folder; here the repo's copy, same compile flags.
static int cs_compile(ID3D11Device* device, const char* file, const char* target, const D3D_SHADER_MACRO* macros,
    ID3DBlob** blob)
{
    wchar_t path[260];
    swprintf(path, 260, L"src\\shaders\\replacements\\%hs", file);
    ID3DBlob* err = NULL;
    HRESULT hr = D3DCompileFromFile(path, macros, D3D_COMPILE_STANDARD_FILE_INCLUDE, "main", target,
        D3DCOMPILE_OPTIMIZATION_LEVEL3 | D3DCOMPILE_WARNINGS_ARE_ERRORS, 0, blob, &err);
    if (FAILED(hr))
    {
        printf("  compile %s failed: %s\n", file, err ? (const char*)err->GetBufferPointer() : "file not found");
    }
    if (err) err->Release();
    (void)device;
    return SUCCEEDED(hr);
}

static HRESULT STDMETHODCALLTYPE create_ps(ID3D11Device* dev, const void* code, SIZE_T n, ID3D11ClassLinkage* link,
    ID3D11PixelShader** out)
{
    return dev->CreatePixelShader(code, n, link, out);
}

static const int W = 256, H = 136, RAMP_H = 8;

// Fox's g_tex_mesh ranks (analysis/frames/rdc_small_texture_water_River_africa_1568_t15.txt: R = 4 * rank + 1)
static const unsigned char kFoxRank[64] = {
     7, 39, 15, 47,  5, 37, 13, 45,  55, 23, 63, 31, 53, 21, 61, 29,  11, 43,  3, 35,  9, 41,  1, 33,
    59, 27, 51, 19, 57, 25, 49, 17,   4, 36, 12, 44,  6, 38, 14, 46,  52, 20, 60, 28, 54, 22, 62, 30,
     8, 40,  0, 32, 10, 42,  2, 34,  56, 24, 48, 16, 58, 26, 50, 18 };

static const char kVs[] =
    "float4 main(uint id : SV_VertexID) : SV_Position\n"
    "{\n"
    "    float2 p = float2((id << 1) & 2, id & 2);\n"
    "    return float4(p * float2(2, -2) + float2(-1, 1), 0, 1);\n"
    "}\n";

static const char kPs[] =
    "Texture2D<float> g_alpha : register(t0);\n"
    "Texture2D g_tex_mesh : register(t15);\n"
    "SamplerState g_samplerPoint_Wrap : register(s8);\n"
    "float4 main(float4 pos : SV_Position) : SV_Target\n"
    "{\n"
    "    float alpha = g_alpha.Load(int3(pos.xy, 0));\n"
    "    float4 t = g_tex_mesh.Sample(g_samplerPoint_Wrap, (pos.xy - 0.5) * 0.125);\n"
    "    float fade = 1.0;   // COLOR.w, the object fade\n"
    "    float cut = 1.0;    // m_param.w (1 in both captures)\n"
    "    if (alpha < t.w * cut || fade < t.x) discard;\n"
    "    return float4(1, 1, 1, 1);\n"
    "}\n";

static unsigned g_seed = 12345u;
static float rnd(void)
{
    g_seed = g_seed * 1664525u + 1013904223u;
    return (float)(g_seed >> 8) / 16777216.0f;
}

static void make_alpha(std::vector<unsigned char>& a)
{
    std::vector<float> keep((size_t)W * H, 1.0f);   // product of (1 - strand alpha)
    for (int x = 0; x < W; ++x)
    {
        for (int y = 0; y < RAMP_H; ++y)
        {
            keep[(size_t)y * W + x] = 1.0f - ((float)x + 0.5f) / (float)W;
        }
    }
    for (int s = 0; s < 70; ++s)
    {
        float x0 = rnd() * W, slope = (rnd() - 0.5f) * 0.6f, sway = rnd() * 4.0f, phase = rnd() * 6.28f;
        float sigma = 0.5f + rnd() * 1.1f, peak = 0.55f + rnd() * 0.45f;
        int len = 50 + (int)(rnd() * 78);
        for (int y = RAMP_H; y < RAMP_H + len && y < H; ++y)
        {
            float t = (float)(y - RAMP_H) / (float)len;
            float taper = t < 0.55f ? 1.0f : 1.0f - (t - 0.55f) / 0.45f;   // thins to nothing at the tip
            float cx = x0 + slope * (float)(y - RAMP_H) + sway * sinf(phase + 0.05f * (float)y);
            for (int x = (int)cx - 5; x <= (int)cx + 5; ++x)
            {
                if (x < 0 || x >= W) continue;
                float d = ((float)x + 0.5f - cx) / (sigma * (0.4f + 0.6f * taper));
                float v = peak * taper * expf(-0.5f * d * d);
                keep[(size_t)y * W + x] *= 1.0f - v;
            }
        }
    }
    a.resize((size_t)W * H);
    for (size_t i = 0; i < a.size(); ++i)
    {
        float v = 1.0f - keep[i];
        a[i] = (unsigned char)(v * 255.0f + 0.5f);
    }
}

struct Gpu
{
    ID3D11Device* dev = NULL;
    ID3D11DeviceContext* ctx = NULL;
    ID3D11VertexShader* vs = NULL;
    ID3D11PixelShader* ps = NULL;
    ID3D11PixelShader* otherPs = NULL;
    ID3D11ShaderResourceView* alphaSrv = NULL;
    ID3D11ShaderResourceView* foxSrv = NULL;
    ID3D11Texture2D* rt = NULL;
    ID3D11RenderTargetView* rtv = NULL;
    ID3D11Texture2D* staging = NULL;
    ID3D11SamplerState* point = NULL;
};

static int compile(Gpu& g, const char* src, const char* target, ID3DBlob** out)
{
    ID3DBlob* err = NULL;
    HRESULT hr = D3DCompile(src, strlen(src), "hair_emu", NULL, NULL, "main", target, 0, 0, out, &err);
    if (FAILED(hr))
    {
        printf("compile %s failed: %s\n", target, err ? (const char*)err->GetBufferPointer() : "?");
        return 0;
    }
    (void)g;
    return 1;
}

static int setup(Gpu& g, const std::vector<unsigned char>& alpha)
{
    D3D_DRIVER_TYPE types[2] = { D3D_DRIVER_TYPE_HARDWARE, D3D_DRIVER_TYPE_WARP };
    for (int i = 0; i < 2 && g.dev == NULL; ++i)
    {
        D3D11CreateDevice(NULL, types[i], NULL, 0, NULL, 0, D3D11_SDK_VERSION, &g.dev, NULL, &g.ctx);
    }
    if (g.dev == NULL) return 0;
    ID3DBlob* b = NULL;
    if (!compile(g, kVs, "vs_5_0", &b)) return 0;
    g.dev->CreateVertexShader(b->GetBufferPointer(), b->GetBufferSize(), NULL, &g.vs);
    b->Release();
    if (!compile(g, kPs, "ps_5_0", &b)) return 0;
    g.dev->CreatePixelShader(b->GetBufferPointer(), b->GetBufferSize(), NULL, &g.ps);
    g.dev->CreatePixelShader(b->GetBufferPointer(), b->GetBufferSize(), NULL, &g.otherPs);   // a second object: "not hair"
    b->Release();

    D3D11_TEXTURE2D_DESC d = {};
    d.Width = W;
    d.Height = H;
    d.MipLevels = 1;
    d.ArraySize = 1;
    d.Format = DXGI_FORMAT_R8_UNORM;
    d.SampleDesc.Count = 1;
    d.Usage = D3D11_USAGE_IMMUTABLE;
    d.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    D3D11_SUBRESOURCE_DATA init = { alpha.data(), (UINT)W, 0 };
    ID3D11Texture2D* t = NULL;
    g.dev->CreateTexture2D(&d, &init, &t);
    g.dev->CreateShaderResourceView(t, NULL, &g.alphaSrv);
    t->Release();

    unsigned char fox[64 * 4];   // Fox's g_tex_mesh: B = G = 1, R = 4 * rank + 1, A = 64
    for (int i = 0; i < 64; ++i)
    {
        fox[i * 4 + 0] = 1;
        fox[i * 4 + 1] = 1;
        fox[i * 4 + 2] = (unsigned char)(kFoxRank[i] * 4 + 1);
        fox[i * 4 + 3] = 64;
    }
    d.Width = 8;
    d.Height = 8;
    d.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    init.pSysMem = fox;
    init.SysMemPitch = 32;
    g.dev->CreateTexture2D(&d, &init, &t);
    g.dev->CreateShaderResourceView(t, NULL, &g.foxSrv);
    t->Release();

    d.Width = W;
    d.Height = H;
    d.Format = DXGI_FORMAT_R8_UNORM;
    d.Usage = D3D11_USAGE_DEFAULT;
    d.BindFlags = D3D11_BIND_RENDER_TARGET;
    g.dev->CreateTexture2D(&d, NULL, &g.rt);
    g.dev->CreateRenderTargetView(g.rt, NULL, &g.rtv);
    d.Usage = D3D11_USAGE_STAGING;
    d.BindFlags = 0;
    d.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    g.dev->CreateTexture2D(&d, NULL, &g.staging);

    D3D11_SAMPLER_DESC sd = {};
    sd.Filter = D3D11_FILTER_MIN_MAG_MIP_POINT;
    sd.AddressU = sd.AddressV = sd.AddressW = D3D11_TEXTURE_ADDRESS_WRAP;
    sd.MaxLOD = D3D11_FLOAT32_MAX;
    g.dev->CreateSamplerState(&sd, &g.point);
    return g.vs && g.ps && g.alphaSrv && g.foxSrv && g.rtv && g.staging && g.point;
}

static int g_fail = 0;
#define CHECK(cond, ...) do { if (!(cond)) { printf("FAIL: " __VA_ARGS__); printf("\n"); g_fail = 1; } } while (0)

// One frame: (DLAA evaluated -> next thresholds), Fox binds t15, the hair draw inside HairEdgeScope. Returns the coverage.
static void frame(Gpu& g, ID3D11PixelShader* ps, int dlaaFresh, std::vector<unsigned char>& out)
{
    g_lastDlaaEvalTick = dlaaFresh ? GetTickCount() : GetTickCount() - 1000;
    if (dlaaFresh)
    {
        hair_after_dlaa(g.ctx);   // dlaa_run after an evaluation
    }
    const float zero[4] = { 0, 0, 0, 0 };
    g.ctx->ClearRenderTargetView(g.rtv, zero);
    g.ctx->OMSetRenderTargets(1, &g.rtv, NULL);
    D3D11_VIEWPORT vp = { 0, 0, (float)W, (float)H, 0, 1 };
    g.ctx->RSSetViewports(1, &vp);
    g.ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    g.ctx->VSSetShader(g.vs, NULL, 0);
    g.ctx->PSSetShader(ps, NULL, 0);
    t_lastPsCtx = g.ctx;   // what HookPSSetShader records
    t_lastPs = ps;
    g.ctx->PSSetShaderResources(0, 1, &g.alphaSrv);
    g.ctx->PSSetShaderResources(15, 1, &g.foxSrv);   // Fox binds its g_tex_mesh
    g.ctx->PSSetSamplers(8, 1, &g.point);
    {
        HairEdgeScope hair(g.ctx);
        g.ctx->Draw(3, 0);
    }
    ID3D11ShaderResourceView* now = NULL;
    g.ctx->PSGetShaderResources(15, 1, &now);
    CHECK(now == g.foxSrv, "Fox's t15 not restored after the hair draw");
    if (now) now->Release();
    g.ctx->CopyResource(g.staging, g.rt);
    D3D11_MAPPED_SUBRESOURCE m;
    out.resize((size_t)W * H);
    if (SUCCEEDED(g.ctx->Map(g.staging, 0, D3D11_MAP_READ, 0, &m)))
    {
        for (int y = 0; y < H; ++y) memcpy(&out[(size_t)y * W], (char*)m.pData + (size_t)y * m.RowPitch, W);
        g.ctx->Unmap(g.staging, 0);
    }
}

static void save(const char* dir, const char* name, const std::vector<unsigned char>& img)
{
    char path[512];
    sprintf(path, "%s/%s", dir, name);
    FILE* f = fopen(path, "wb");
    if (f)
    {
        fwrite(img.data(), 1, img.size(), f);
        fclose(f);
    }
}

int main(int argc, char** argv)
{
    const char* dir = argc > 1 ? argv[1] : ".";
    std::vector<unsigned char> alpha;
    make_alpha(alpha);
    save(dir, "hair_alpha.r8", alpha);
    Gpu g;
    if (!setup(g, alpha))
    {
        printf("FAIL: D3D11 setup\n");
        return 1;
    }
    g_origCreatePs = create_ps;
    hair_note_mesh_ranks(kFoxRank);          // HookCreateTexture2D saw Fox's g_tex_mesh
    hair_on_create_ps(g.dev, g.ps, kHairFoxPsHash);   // HookCreatePixelShader saw fox3ddf_hair_ps: builds our copy
    hair_on_create_ps(g.dev, g.otherPs, 0x1234ull);   // any other shader: ignored
    CHECK(g_hairOurPs != NULL && g_hairCb != NULL, "our hair shader or its settings buffer was not built");

    // A: soft edges off -> Fox's hard cut at 64 / 255
    std::vector<unsigned char> fox, img;
    g_hairSoftEdges = 0;
    frame(g, g.ps, 1, fox);
    int bad = 0;
    for (int y = 0; y < RAMP_H; ++y)
        for (int x = 0; x < W; ++x)
        {
            const float a = (float)(int)(((float)x + 0.5f) / W * 255.0f + 0.5f) / 255.0f;   // the R8 value the PS reads
            bad += (fox[(size_t)y * W + x] != 0) != (a >= 64.0f / 255.0f);
        }
    CHECK(bad == 0, "A: Fox's cut is not a step at 64/255 (%d pixels)", bad);
    save(dir, "hair_fox.r8", fox);

    // B: soft edges on, 64 DLAA frames
    g_hairSoftEdges = 1;
    g_hairSoftness = 1.0f;
    g_hairCut = 0.25f;
    std::vector<double> sum((size_t)W * H, 0.0);
    std::vector<unsigned char> first;
    for (int f = 0; f < 64; ++f)
    {
        frame(g, g.ps, 1, img);
        if (f == 0) first = img;
        for (size_t i = 0; i < img.size(); ++i) sum[i] += img[i] / 255.0;
    }
    CHECK(g_hairTex != NULL && g_hairDraws == 64, "B: our texture was not bound for every hair draw (%ld)", (long)g_hairDraws);
    std::vector<unsigned char> avg(img.size());
    for (size_t i = 0; i < img.size(); ++i) avg[i] = (unsigned char)(sum[i] / 64.0 * 255.0 + 0.5);
    save(dir, "hair_ours1.r8", first);
    save(dir, "hair_ours64.r8", avg);
    // every pixel of a ramp column must reach the same 64-frame coverage (each visits all 64 cuts), close to the ideal
    // soft ramp min(1, alpha / (2 * cut)), with the same total coverage as Fox's cut
    double maxSpread = 0, maxIdeal = 0, areaFox = 0, areaOurs = 0;
    for (int x = 0; x < W; ++x)
    {
        double lo = 1, hi = 0;
        const double a = (double)(int)(((double)x + 0.5) / W * 255.0 + 0.5) / 255.0;
        for (int y = 0; y < RAMP_H; ++y)
        {
            const double c = sum[(size_t)y * W + x] / 64.0;
            lo = c < lo ? c : lo;
            hi = c > hi ? c : hi;
            areaOurs += c;
            areaFox += fox[(size_t)y * W + x] / 255.0;
        }
        const double ideal = a / 0.5 > 1.0 ? 1.0 : a / 0.5;
        maxSpread = hi - lo > maxSpread ? hi - lo : maxSpread;
        maxIdeal = fabs(lo - ideal) > maxIdeal ? fabs(lo - ideal) : maxIdeal;
    }
    areaFox /= W * RAMP_H;
    areaOurs /= W * RAMP_H;
    printf("B: 64-frame coverage: spread within a column %.4f, max distance from the ideal ramp %.4f, "
        "ramp coverage Fox %.4f ours %.4f\n", maxSpread, maxIdeal, areaFox, areaOurs);
    CHECK(maxSpread < 1e-6, "B: pixels of one column differ after 64 frames (%.4f)", maxSpread);
    CHECK(maxIdeal <= 1.0 / 64.0 + 0.01, "B: coverage is not the soft ramp (%.4f)", maxIdeal);
    CHECK(fabs(areaFox - areaOurs) < 0.01, "B: total coverage moved (Fox %.4f, ours %.4f)", areaFox, areaOurs);
    double strandFox = 0, strandOurs = 0;
    for (size_t i = (size_t)RAMP_H * W; i < avg.size(); ++i)
    {
        strandFox += fox[i] / 255.0;
        strandOurs += sum[i] / 64.0;
    }
    printf("B: strands: covered area Fox %.0f px, ours %.0f px (%.1f %%)\n", strandFox, strandOurs,
        100.0 * (strandOurs - strandFox) / strandFox);

    // C: softness 0 -> exactly Fox's picture
    g_hairSoftness = 0.0f;
    frame(g, g.ps, 1, img);
    CHECK(img == fox, "C: softness 0 differs from Fox");
    g_hairSoftness = 1.0f;

    // D: DLAA stalled -> no swap, Fox's picture
    LONG draws = g_hairDraws;
    frame(g, g.ps, 0, img);
    CHECK(img == fox && g_hairDraws == draws, "D: swapped while DLAA was stalled");

    // E: another shader -> no swap
    frame(g, g.otherPs, 1, img);
    CHECK(img == fox && g_hairDraws == draws, "E: swapped for a shader that is not fox3ddf_hair_ps");

    // F: hair shading. Off -> Fox's shader is bound; highlights or glow on -> ours, only for the hair shader
    g_hairSoftEdges = 0;
    CHECK(hair_bind_ps(g.ps) == NULL, "F: our hair shader bound while hair shading is off");
    g_hairLook = 1;
    CHECK(hair_bind_ps(g.ps) == g_hairOurPs && hair_bind_ps(g.otherPs) == NULL, "F: highlights on: wrong shader bound");
    g_hairLook = 0;
    g_hairGlowOn = 1;
    CHECK(hair_bind_ps(g.ps) == g_hairOurPs, "F: glow on: our hair shader not bound");

    // G: around a hair draw b12 = our settings (look 1, glow strength, primary strength), Fox's b12 back after
    g_hairLook = 1;
    g_hairGlow = 0.7f;
    float foxVals[4] = { 9, 9, 9, 9 };
    D3D11_BUFFER_DESC bd = { 16, D3D11_USAGE_IMMUTABLE, D3D11_BIND_CONSTANT_BUFFER, 0, 0, 0 };
    D3D11_SUBRESOURCE_DATA bi = { foxVals, 0, 0 };
    ID3D11Buffer* foxCb = NULL;
    g.dev->CreateBuffer(&bd, &bi, &foxCb);
    g.ctx->PSSetConstantBuffers(12, 1, &foxCb);
    float seen[8] = { 0 };
    {
        t_lastPsCtx = g.ctx;
        t_lastPs = g.ps;
        HairEdgeScope hair(g.ctx);
        ID3D11Buffer* now = NULL;
        g.ctx->PSGetConstantBuffers(12, 1, &now);
        if (now != NULL && now != foxCb)
        {
            D3D11_BUFFER_DESC sd = { 32, D3D11_USAGE_STAGING, 0, D3D11_CPU_ACCESS_READ, 0, 0 };
            ID3D11Buffer* st = NULL;
            g.dev->CreateBuffer(&sd, NULL, &st);
            g.ctx->CopyResource(st, now);
            D3D11_MAPPED_SUBRESOURCE m;
            if (SUCCEEDED(g.ctx->Map(st, 0, D3D11_MAP_READ, 0, &m)))
            {
                memcpy(seen, m.pData, sizeof(seen));
                g.ctx->Unmap(st, 0);
            }
            st->Release();
        }
        if (now) now->Release();
    }
    printf("G: b12 during the hair draw = %.2f %.2f %.2f %.2f | %.2f %.2f %.2f %.2f\n", seen[0], seen[1], seen[2], seen[3],
        seen[4], seen[5], seen[6], seen[7]);
    CHECK(seen[0] == 1.0f && fabsf(seen[5] - 0.7f) < 1e-6f && seen[7] == 1.0f, "G: our settings were not at b12");
    ID3D11Buffer* after = NULL;
    g.ctx->PSGetConstantBuffers(12, 1, &after);
    CHECK(after == foxCb, "G: Fox's b12 not restored after the hair draw");
    if (after) after->Release();
    foxCb->Release();

    printf(g_fail ? "hair_emu: FAILED\n" : "hair_emu: all checks passed\n");
    return g_fail;
}
