// GPU test of the flicker meter (src/shaders/custom/diag_flicker_cs.hlsl, 2026-10-22): synthetic 64 x 64 frames through the
// plugin's own shader with mgsvcs_diag.h's bindings. Expect: the first frame only stored; an identical frame -> 0 changed; a
// frame with one 16 x 16 block brighter by 0.5 -> 64 of 1024 half-res pixels changed (6.25 %), all of them > 10 %; jitter
// phases kept apart (a different slice compares with its own earlier frame).
// Build: cl /O2 /EHsc tests\diag\flicker_test.cpp (d3d11, d3dcompiler); run from the repo root.

#include <d3d11.h>
#include <d3dcompiler.h>
#include <cstdio>
#include <cstring>
#include <vector>

#pragma comment(lib, "d3d11.lib")
#pragma comment(lib, "d3dcompiler.lib")

static const UINT W = 64, H = 64;
static ID3D11Device* dev;
static ID3D11DeviceContext* ctx;

int main()
{
    D3D_FEATURE_LEVEL fl = D3D_FEATURE_LEVEL_11_0;
    if (FAILED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, &fl, 1, D3D11_SDK_VERSION, &dev, nullptr, &ctx)))
    {
        printf("no device\n");
        return 1;
    }
    ID3DBlob* blob = nullptr;
    ID3DBlob* err = nullptr;
    if (FAILED(D3DCompileFromFile(L"src\\shaders\\custom\\diag_flicker_cs.hlsl", nullptr, D3D_COMPILE_STANDARD_FILE_INCLUDE, "main",
        "cs_5_0", D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &blob, &err)))
    {
        printf("compile failed: %s\n", err ? (const char*)err->GetBufferPointer() : "?");
        return 1;
    }
    ID3D11ComputeShader* cs = nullptr;
    dev->CreateComputeShader(blob->GetBufferPointer(), blob->GetBufferSize(), nullptr, &cs);
    D3D11_TEXTURE2D_DESC td = {};
    td.Width = W;
    td.Height = H;
    td.MipLevels = 1;
    td.ArraySize = 1;
    td.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    td.SampleDesc.Count = 1;
    td.Usage = D3D11_USAGE_DEFAULT;
    td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    ID3D11Texture2D* img = nullptr;
    dev->CreateTexture2D(&td, nullptr, &img);
    ID3D11ShaderResourceView* imgSrv = nullptr;
    dev->CreateShaderResourceView(img, nullptr, &imgSrv);
    D3D11_TEXTURE2D_DESC rd = {};
    rd.Width = W / 2;
    rd.Height = H / 2;
    rd.MipLevels = 1;
    rd.ArraySize = 16;
    rd.Format = DXGI_FORMAT_R32_FLOAT;
    rd.SampleDesc.Count = 1;
    rd.Usage = D3D11_USAGE_DEFAULT;
    rd.BindFlags = D3D11_BIND_UNORDERED_ACCESS;
    ID3D11Texture2D* ring = nullptr;
    dev->CreateTexture2D(&rd, nullptr, &ring);
    ID3D11UnorderedAccessView* ringUav = nullptr;
    dev->CreateUnorderedAccessView(ring, nullptr, &ringUav);
    D3D11_BUFFER_DESC bd = {};
    bd.ByteWidth = 16;
    bd.Usage = D3D11_USAGE_DEFAULT;
    bd.BindFlags = D3D11_BIND_UNORDERED_ACCESS;
    bd.MiscFlags = D3D11_RESOURCE_MISC_BUFFER_ALLOW_RAW_VIEWS;
    const UINT zero[4] = {};
    D3D11_SUBRESOURCE_DATA zi = { zero, 0, 0 };
    ID3D11Buffer* count = nullptr;
    dev->CreateBuffer(&bd, &zi, &count);
    D3D11_UNORDERED_ACCESS_VIEW_DESC ud = {};
    ud.Format = DXGI_FORMAT_R32_TYPELESS;
    ud.ViewDimension = D3D11_UAV_DIMENSION_BUFFER;
    ud.Buffer.NumElements = 4;
    ud.Buffer.Flags = D3D11_BUFFER_UAV_FLAG_RAW;
    ID3D11UnorderedAccessView* countUav = nullptr;
    dev->CreateUnorderedAccessView(count, &ud, &countUav);
    D3D11_BUFFER_DESC sd = {};
    sd.ByteWidth = 16;
    sd.Usage = D3D11_USAGE_STAGING;
    sd.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    ID3D11Buffer* stage = nullptr;
    dev->CreateBuffer(&sd, nullptr, &stage);
    D3D11_BUFFER_DESC cd = {};
    cd.ByteWidth = 16;
    cd.Usage = D3D11_USAGE_DEFAULT;
    cd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    ID3D11Buffer* cb = nullptr;
    dev->CreateBuffer(&cd, nullptr, &cb);

    std::vector<UINT> px(W * H);
    auto frame = [&](float base, int block, UINT slice, UINT valid, UINT out[4]) {
        const UINT g = (UINT)(base * 255.0f + 0.5f);
        const UINT gb = (UINT)((base + 0.5f) * 255.0f + 0.5f);
        for (UINT y = 0; y < H; ++y)
        {
            for (UINT x = 0; x < W; ++x)
            {
                const UINT v = (block && x >= 8 && x < 24 && y >= 8 && y < 24) ? gb : g;
                px[y * W + x] = 0xff000000u | (v << 16) | (v << 8) | v;
            }
        }
        ctx->UpdateSubresource(img, 0, nullptr, px.data(), W * 4, 0);
        const UINT c[4] = { W / 2, H / 2, slice, valid };
        ctx->UpdateSubresource(cb, 0, nullptr, c, 0, 0);
        ctx->CSSetShader(cs, nullptr, 0);
        ctx->CSSetConstantBuffers(0, 1, &cb);
        ctx->CSSetShaderResources(0, 1, &imgSrv);
        ID3D11UnorderedAccessView* u[2] = { ringUav, countUav };
        ctx->CSSetUnorderedAccessViews(0, 2, u, nullptr);
        ctx->Dispatch(W / 2 / 8, H / 2 / 8, 1);
        ctx->CopyResource(stage, count);
        D3D11_MAPPED_SUBRESOURCE m = {};
        ctx->Map(stage, 0, D3D11_MAP_READ, 0, &m);
        memcpy(out, m.pData, 16);
        ctx->Unmap(stage, 0);
    };
    UINT a[4], b[4], c[4], d[4], e[4];
    frame(0.4f, 0, 0, 0, a);   // stored only
    frame(0.4f, 0, 0, 1, b);   // identical
    frame(0.4f, 1, 0, 1, c);   // a 16 x 16 block brighter by 0.5
    frame(0.4f, 1, 5, 0, d);   // another jitter phase: stored only
    frame(0.4f, 1, 5, 1, e);   // same phase again, identical
    int fails = 0;
    auto check = [&](const char* name, bool ok) {
        printf("%-62s %s\n", name, ok ? "PASS" : "FAIL");
        fails += !ok;
    };
    check("first frame only stored (nothing compared)", a[0] == 0u);
    check("identical frame: 1024 compared, 0 changed", b[0] - a[0] == 1024u && b[1] - a[1] == 0u);
    check("block brighter by 0.5: 64 of 1024 changed > 3 % and > 10 %", c[0] - b[0] == 1024u && c[1] - b[1] == 64u && c[2] - b[2] == 64u);
    check("a new jitter phase is stored, not compared", d[0] == c[0]);
    check("the same phase again (identical): 0 changed", e[0] - d[0] == 1024u && e[1] - d[1] == 0u);
    printf("counts after: compared %u, > 3 %% %u, > 10 %% %u, sum |dY| x 1024 %u\n", e[0], e[1], e[2], e[3]);
    printf("%s\n", fails == 0 ? "ALL PASS" : "FAILED");
    return fails ? 1 : 0;
}
