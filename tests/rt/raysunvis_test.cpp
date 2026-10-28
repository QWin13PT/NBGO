// GPU test of the sun pass's far-shadow lookup (sun_light_ps.hlsl RaySunVis), 2026-10-22. Human: "snake leaves a trail if
// he's blocking the rt shadows at the distance": a far point the rays' frame saw only behind a near silhouette found no stored
// point of its own surface and fell back to lit. The ring search added that day must answer it from the same surface beside
// the silhouette, and must still answer nothing for near untraced points and for points with no stored surface nearby.
//
// Synthetic ray frame (half-res 64 x 16 + the extra row): far ground at 200-230 m, x = 0.35 m per half-res pixel, in shadow
// for x < 32 and lit beyond; a near silhouette ("Snake", 3 m, not traced: -1) over x = 20..28 in every row. No reprojection
// (the extra row marked invalid), so a query's own pixel is where it is looked up.
// Build: tests\rt\build_raysunvis_test.bat (or cl as below); run from the repo root.

#define NOMINMAX
#include <d3d11.h>
#include <d3dcompiler.h>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>
#include <DirectXPackedVector.h>

#pragma comment(lib, "d3d11.lib")
#pragma comment(lib, "d3dcompiler.lib")

class Inc : public ID3DInclude
{
public:
    HRESULT __stdcall Open(D3D_INCLUDE_TYPE, LPCSTR name, LPCVOID, LPCVOID* data, UINT* bytes) override
    {
        const char* dirs[] = { "src\\shaders\\common\\", "src\\shaders\\custom\\", "tests\\rt\\" };
        for (const char* d : dirs)
        {
            std::ifstream f(std::string(d) + name, std::ios::binary);
            if (!f)
            {
                continue;
            }
            std::stringstream ss;
            ss << f.rdbuf();
            std::string* s = new std::string(ss.str());
            *data = s->data();
            *bytes = (UINT)s->size();
            m_keep.push_back(s);
            return S_OK;
        }
        return E_FAIL;
    }
    HRESULT __stdcall Close(LPCVOID) override
    {
        return S_OK;
    }
    std::vector<std::string*> m_keep;
};

static const int W = 64, H = 16;

int main()
{
    ID3D11Device* dev = nullptr;
    ID3D11DeviceContext* ctx = nullptr;
    D3D_FEATURE_LEVEL fl = D3D_FEATURE_LEVEL_11_0;
    if (FAILED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, &fl, 1, D3D11_SDK_VERSION, &dev, nullptr, &ctx)))
    {
        printf("no device\n");
        return 1;
    }
    std::ifstream f("tests\\rt\\raysunvis_test_cs.hlsl", std::ios::binary);
    std::stringstream ss;
    ss << f.rdbuf();
    std::string src = ss.str();
    Inc inc;
    ID3DBlob* blob = nullptr;
    ID3DBlob* err = nullptr;
    D3D_SHADER_MACRO macros[] = { { "MGSVCS_SUN_ES", "1" }, { nullptr, nullptr } };
    if (FAILED(D3DCompile(src.data(), src.size(), "raysunvis_test_cs.hlsl", macros, &inc, "csmain", "cs_5_0",
        D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &blob, &err)))
    {
        printf("compile failed: %s\n", err ? (const char*)err->GetBufferPointer() : "?");
        return 1;
    }
    ID3D11ComputeShader* cs = nullptr;
    dev->CreateComputeShader(blob->GetBufferPointer(), blob->GetBufferSize(), nullptr, &cs);

    // the ray frame: positions (world - E, w = distance) and the packed output (y high half = sun visibility, -1 untraced)
    std::vector<float> pos((size_t)W * (H + 1) * 4, 0.0f);
    std::vector<unsigned> out((size_t)W * H * 4, 0u);
    auto ground = [](int x, int y, float* p) {
        p[0] = x * 0.35f;
        p[1] = 0.0f;
        p[2] = 200.0f + y * 2.0f;
        p[3] = sqrtf(p[0] * p[0] + p[2] * p[2]);
    };
    for (int y = 0; y < H; ++y)
    {
        for (int x = 0; x < W; ++x)
        {
            float* p = &pos[((size_t)y * W + x) * 4];
            float sv;
            if (x >= 20 && x <= 28)
            {
                p[0] = x * 0.01f;
                p[1] = 1.0f;
                p[2] = 3.0f;
                p[3] = 3.2f;
                sv = -1.0f;   // the near silhouette: nearer than the rays' start, not traced
            }
            else
            {
                ground(x, y, p);
                sv = x < 32 ? 0.0f : 1.0f;
            }
            out[((size_t)y * W + x) * 4 + 1] = (unsigned)DirectX::PackedVector::XMConvertFloatToHalf(sv) << 16;
        }
    }
    // extra row: (6, H).w = 0 -> no reprojection
    D3D11_TEXTURE2D_DESC td = {};
    td.Width = W;
    td.Height = H + 1;
    td.MipLevels = 1;
    td.ArraySize = 1;
    td.Format = DXGI_FORMAT_R32G32B32A32_FLOAT;
    td.SampleDesc.Count = 1;
    td.Usage = D3D11_USAGE_DEFAULT;
    td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    D3D11_SUBRESOURCE_DATA sd = { pos.data(), W * 16, 0 };
    ID3D11Texture2D* posTex = nullptr;
    ID3D11ShaderResourceView* posSrv = nullptr;
    dev->CreateTexture2D(&td, &sd, &posTex);
    dev->CreateShaderResourceView(posTex, nullptr, &posSrv);
    td.Height = H;
    td.Format = DXGI_FORMAT_R32G32B32A32_UINT;
    D3D11_SUBRESOURCE_DATA so = { out.data(), W * 16, 0 };
    ID3D11Texture2D* outTex = nullptr;
    ID3D11ShaderResourceView* outSrv = nullptr;
    dev->CreateTexture2D(&td, &so, &outTex);
    dev->CreateShaderResourceView(outTex, nullptr, &outSrv);

    // constants: b2 g_scene rows 8..10 = identity (world = view), b13 g_rtSunE = (0, 0, 0, 1), g_rtSunP = (1, W, H, 1)
    float scene[30 * 4] = {};
    scene[8 * 4 + 0] = 1.0f;
    scene[9 * 4 + 1] = 1.0f;
    scene[10 * 4 + 2] = 1.0f;
    float rt[8] = { 0.0f, 0.0f, 0.0f, 1.0f, 1.0f, (float)W, (float)H, 1.0f };
    D3D11_BUFFER_DESC bd = {};
    bd.Usage = D3D11_USAGE_DEFAULT;
    bd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    bd.ByteWidth = sizeof(scene);
    D3D11_SUBRESOURCE_DATA cd = { scene, 0, 0 };
    ID3D11Buffer* sceneCb = nullptr;
    dev->CreateBuffer(&bd, &cd, &sceneCb);
    bd.ByteWidth = 32;
    cd.pSysMem = rt;
    ID3D11Buffer* rtCb = nullptr;
    dev->CreateBuffer(&bd, &cd, &rtCb);

    // queries: view position (= world) and the full-res pixel (half-res pixel x 2)
    struct Q
    {
        const char* name;
        float p[3];
        int qx, qy;
        int wantFound;
        float wantV;
    };
    float g10[4], g40[4], g24[4], g27[4];
    ground(10, 8, g10);
    ground(40, 8, g40);
    ground(24, 8, g24);
    ground(27, 8, g27);
    Q qs[] = {
        { "far ground in shade, in the open", { g10[0], g10[1], g10[2] }, 10, 8, 1, 0.0f },
        { "far ground in the sun, in the open", { g40[0], g40[1], g40[2] }, 40, 8, 1, 1.0f },
        { "far ground behind the silhouette's middle (the trail)", { g24[0], g24[1], g24[2] }, 24, 8, 1, 0.0f },
        { "far ground behind the silhouette's edge", { g27[0], g27[1], g27[2] }, 27, 8, 1, 0.0f },
        { "the near silhouette itself (untraced: no answer)", { 0.24f, 1.0f, 3.0f }, 24, 8, 0, 1.0f },
        { "a point with no stored surface near it (no answer)", { 500.0f, 0.0f, 500.0f }, 24, 8, 0, 1.0f },
    };
    const int n = (int)(sizeof(qs) / sizeof(qs[0]));
    std::vector<float> qd((size_t)n * 8, 0.0f);
    for (int i = 0; i < n; ++i)
    {
        qd[i * 8 + 0] = qs[i].p[0];
        qd[i * 8 + 1] = qs[i].p[1];
        qd[i * 8 + 2] = qs[i].p[2];
        qd[i * 8 + 4] = qs[i].qx * 2.0f + 0.25f;
        qd[i * 8 + 5] = qs[i].qy * 2.0f + 0.25f;
    }
    D3D11_BUFFER_DESC qb = {};
    qb.ByteWidth = (UINT)(qd.size() * 4);
    qb.Usage = D3D11_USAGE_DEFAULT;
    qb.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    qb.MiscFlags = D3D11_RESOURCE_MISC_BUFFER_STRUCTURED;
    qb.StructureByteStride = 16;
    D3D11_SUBRESOURCE_DATA qi = { qd.data(), 0, 0 };
    ID3D11Buffer* qBuf = nullptr;
    dev->CreateBuffer(&qb, &qi, &qBuf);
    ID3D11ShaderResourceView* qSrv = nullptr;
    dev->CreateShaderResourceView(qBuf, nullptr, &qSrv);
    D3D11_BUFFER_DESC rb = {};
    rb.ByteWidth = n * 8;
    rb.Usage = D3D11_USAGE_DEFAULT;
    rb.BindFlags = D3D11_BIND_UNORDERED_ACCESS;
    rb.MiscFlags = D3D11_RESOURCE_MISC_BUFFER_STRUCTURED;
    rb.StructureByteStride = 8;
    ID3D11Buffer* rBuf = nullptr;
    dev->CreateBuffer(&rb, nullptr, &rBuf);
    ID3D11UnorderedAccessView* rUav = nullptr;
    dev->CreateUnorderedAccessView(rBuf, nullptr, &rUav);

    ctx->CSSetShader(cs, nullptr, 0);
    ctx->CSSetConstantBuffers(2, 1, &sceneCb);
    ctx->CSSetConstantBuffers(13, 1, &rtCb);
    ID3D11ShaderResourceView* t13[2] = { outSrv, posSrv };
    ctx->CSSetShaderResources(13, 2, t13);
    ctx->CSSetShaderResources(20, 1, &qSrv);
    ctx->CSSetUnorderedAccessViews(0, 1, &rUav, nullptr);
    ctx->Dispatch(n, 1, 1);

    rb.Usage = D3D11_USAGE_STAGING;
    rb.BindFlags = 0;
    rb.MiscFlags = 0;
    rb.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    ID3D11Buffer* st = nullptr;
    dev->CreateBuffer(&rb, nullptr, &st);
    ctx->CopyResource(st, rBuf);
    D3D11_MAPPED_SUBRESOURCE m = {};
    ctx->Map(st, 0, D3D11_MAP_READ, 0, &m);
    const float* r = (const float*)m.pData;
    int fails = 0;
    for (int i = 0; i < n; ++i)
    {
        const int found = r[i * 2] > 0.5f;
        const float v = r[i * 2 + 1];
        const bool ok = found == qs[i].wantFound && (!found || fabsf(v - qs[i].wantV) < 0.01f);
        fails += !ok;
        printf("%-56s found %d vis %.2f   %s\n", qs[i].name, found, v, ok ? "PASS" : "FAIL");
    }
    ctx->Unmap(st, 0);
    printf("%s (%d of %d)\n", fails == 0 ? "ALL PASS" : "FAILED", n - fails, n);
    return fails == 0 ? 0 : 1;
}
