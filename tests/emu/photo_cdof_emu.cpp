// Offline GPU test of the photo-mode lens blur v2 (ADR-0055 amendment 1): the plugin's own pass code (pd2_run in
// src/plugin/mgsvcs_photodof.h) and shader (mgsvcs_shaders\photo_cdof.hlsl) on a D3D11 device of our own, fed with a
// captured frame prepared by tests/emu/photo_cdof_prep.py (colour + Fox HDR alpha as RGBA8, view distance as float).
// Usage (cwd = dist, so the shader path resolves): photo_cdof_emu.exe in.rgba in.depth W H out.rgba
//        focus_m focal_mm fnum [lens 0|1] [squeeze] [blades] [quality 0|1]
#include <windows.h>
#include <d3d11.h>
#include <d3dcompiler.h>
#include <stdio.h>
#include <stdlib.h>
#include <math.h>
#include <vector>
#pragma comment(lib, "d3d11.lib")
#pragma comment(lib, "d3dcompiler.lib")
#include "imgui.h"
static void log_core(const char* s) { printf("  log| %s\n", s); }
static int ll_readable(const void*, size_t) { return 1; }
static char* read_whole_file(const char* path)
{
    FILE* f = NULL;
    if (fopen_s(&f, path, "rb") != 0 || f == NULL)
        return NULL;
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    char* b = (char*)malloc((size_t)n + 1);
    fread(b, 1, (size_t)n, f);
    b[n] = 0;
    fclose(f);
    return b;
}
static int load_scene_upload_any(ID3D11Resource*, float*) { return 0; }
static volatile LONG g_dofSeen = 0;
#include "../../src/plugin/mgsvcs_photo.h"
#include "photo_link_stubs.h"
#include "../../src/plugin/mgsvcs_photodof.h"

static std::vector<unsigned char> slurp(const char* p)
{
    std::vector<unsigned char> v;
    FILE* f = NULL;
    if (fopen_s(&f, p, "rb") != 0 || f == NULL)
        return v;
    fseek(f, 0, SEEK_END);
    v.resize((size_t)ftell(f));
    fseek(f, 0, SEEK_SET);
    fread(v.data(), 1, v.size(), f);
    fclose(f);
    return v;
}

int main(int argc, char** argv)
{
    if (argc < 9)
    {
        printf("usage: photo_cdof_emu in.rgba in.depth W H out.rgba focus_m focal_mm fnum [lens] [squeeze] [blades] [quality]\n");
        return 2;
    }
    const UINT W = (UINT)atoi(argv[3]), H = (UINT)atoi(argv[4]);
    std::vector<unsigned char> rgba = slurp(argv[1]);
    std::vector<unsigned char> depthM = slurp(argv[2]);
    if (rgba.size() != (size_t)W * H * 4 || depthM.size() != (size_t)W * H * 4)
    {
        printf("FAIL: input sizes\n");
        return 1;
    }
    g_ph.dofFocus = (float)atof(argv[6]);
    const float mm = (float)atof(argv[7]);
    g_ph.dofAperture = (float)atof(argv[8]);
    g_phLensType = argc > 9 ? atoi(argv[9]) : 0;
    g_phSqueeze = argc > 10 ? (float)atof(argv[10]) : 1.5f;
    g_phBlades = argc > 11 ? atoi(argv[11]) : 0;
    g_phDofQuality = argc > 12 ? atoi(argv[12]) : 0;

    ID3D11Device* dev = NULL;
    ID3D11DeviceContext* ctx = NULL;
    if (FAILED(D3D11CreateDevice(NULL, D3D_DRIVER_TYPE_HARDWARE, NULL, 0, NULL, 0, D3D11_SDK_VERSION, &dev, NULL, &ctx)))
    {
        printf("FAIL: no D3D11 device\n");
        return 1;
    }
    // scene (B8G8R8A8 like Fox's, render target + shader resource), depth (reversed Z, R32F), scene constants
    D3D11_TEXTURE2D_DESC td = {};
    td.Width = W;
    td.Height = H;
    td.MipLevels = 1;
    td.ArraySize = 1;
    td.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    td.SampleDesc.Count = 1;
    td.Usage = D3D11_USAGE_DEFAULT;
    td.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET;
    D3D11_SUBRESOURCE_DATA init = { rgba.data(), W * 4, 0 };
    ID3D11Texture2D* sharpTex = NULL;
    ID3D11Texture2D* outTex = NULL;
    dev->CreateTexture2D(&td, &init, &sharpTex);
    dev->CreateTexture2D(&td, NULL, &outTex);
    ID3D11ShaderResourceView* sharpSrv = NULL;
    ID3D11RenderTargetView* outRtv = NULL;
    dev->CreateShaderResourceView(sharpTex, NULL, &sharpSrv);
    dev->CreateRenderTargetView(outTex, NULL, &outRtv);
    // reversed Z with m_projectionParam z = 0.1, w = 0: d = 0.1 / viewZ (sky = 0)
    std::vector<float> d(W * H);
    const float* z = (const float*)depthM.data();
    for (size_t i = 0; i < d.size(); i++)
        d[i] = z[i] >= 1e5f ? 0.0f : 0.1f / z[i];
    td.Format = DXGI_FORMAT_R32_FLOAT;
    td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    D3D11_SUBRESOURCE_DATA dinit = { d.data(), W * 4, 0 };
    ID3D11Texture2D* depthTex = NULL;
    ID3D11ShaderResourceView* depthSrv = NULL;
    dev->CreateTexture2D(&td, &dinit, &depthTex);
    dev->CreateShaderResourceView(depthTex, NULL, &depthSrv);
    float scene[120] = {};
    scene[4 * 21 + 2] = 0.1f;
    scene[4 * 21 + 3] = 0.0f;
    D3D11_BUFFER_DESC bd = {};
    bd.ByteWidth = sizeof(scene);
    bd.Usage = D3D11_USAGE_DEFAULT;
    bd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    D3D11_SUBRESOURCE_DATA cinit = { scene, 0, 0 };
    ID3D11Buffer* sceneCb = NULL;
    dev->CreateBuffer(&bd, &cinit, &sceneCb);

    if (!pd2_ready(dev) || !pd2_targets(dev, W, H))
    {
        printf("FAIL: build\n");
        return 1;
    }
    Pd2Saved saved;
    pd2_save(ctx, saved);
    pd2_params(ctx, mm, W, H, g_phFoxHdr);
    // timing: GPU queries around the 13 passes
    D3D11_QUERY_DESC qd = { D3D11_QUERY_TIMESTAMP_DISJOINT, 0 };
    ID3D11Query* qDis = NULL;
    ID3D11Query* q0 = NULL;
    ID3D11Query* q1 = NULL;
    dev->CreateQuery(&qd, &qDis);
    qd.Query = D3D11_QUERY_TIMESTAMP;
    dev->CreateQuery(&qd, &q0);
    dev->CreateQuery(&qd, &q1);
    for (int warm = 0; warm < 2; warm++)
    {
        ctx->Begin(qDis);
        ctx->End(q0);
        pd2_run(ctx, sharpSrv, depthSrv, sceneCb, outRtv, W, H);
        ctx->End(q1);
        ctx->End(qDis);
    }
    // wall-clock over 10 runs, each waited for with an event query (timestamps alone read 0 on some drivers)
    D3D11_QUERY_DESC ed = { D3D11_QUERY_EVENT, 0 };
    ID3D11Query* ev = NULL;
    dev->CreateQuery(&ed, &ev);
    ctx->End(ev);
    while (ctx->GetData(ev, NULL, 0, 0) != S_OK) Sleep(0);
    LARGE_INTEGER f0, c0, c1;
    QueryPerformanceFrequency(&f0);
    QueryPerformanceCounter(&c0);
    for (int i = 0; i < 10; i++)
    {
        pd2_run(ctx, sharpSrv, depthSrv, sceneCb, outRtv, W, H);
    }
    ctx->End(ev);
    while (ctx->GetData(ev, NULL, 0, 0) != S_OK) Sleep(0);
    QueryPerformanceCounter(&c1);
    pd2_restore(ctx, saved);
    const double ms = (double)(c1.QuadPart - c0.QuadPart) * 1000.0 / (double)f0.QuadPart / 10.0;
    (void)qDis; (void)q0; (void)q1;

    // read back
    td.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    td.Usage = D3D11_USAGE_STAGING;
    td.BindFlags = 0;
    td.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    ID3D11Texture2D* stage = NULL;
    dev->CreateTexture2D(&td, NULL, &stage);
    ctx->CopyResource(stage, outTex);
    D3D11_MAPPED_SUBRESOURCE m;
    ctx->Map(stage, 0, D3D11_MAP_READ, 0, &m);
    FILE* f = NULL;
    fopen_s(&f, argv[5], "wb");
    for (UINT y = 0; y < H; y++)
        fwrite((const unsigned char*)m.pData + (size_t)y * m.RowPitch, 1, W * 4, f);
    fclose(f);
    ctx->Unmap(stage, 0);
    printf("ok: %ux%u, focus %.2f m, %.0f mm, f/%.1f, lens %d, GPU %.2f ms\n", W, H, g_ph.dofFocus, mm, g_ph.dofAperture,
        g_phLensType, ms);
    return 0;
}
