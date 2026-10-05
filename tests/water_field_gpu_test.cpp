// GPU test for the water interaction field (ADR-0031 W6): runs water_field_cs exactly as the plugin
// does, with a static rock (marks) in a uniform 1 m/s current (+x), then a moving body, and checks
// stability (no NaN, bounded height) and that foam trails downstream of the rock.
// Build + run: tests\run_water_field_test.bat

#include <d3d11.h>
#include <d3dcompiler.h>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <vector>

#pragma comment(lib, "d3d11.lib")
#pragma comment(lib, "d3dcompiler.lib")

static ID3D11Device* g_dev = nullptr;
static ID3D11DeviceContext* g_ctx = nullptr;
static const UINT N = 256;

static ID3D11ComputeShader* Cs(const char* entry)
{
    ID3DBlob* b = nullptr;
    ID3DBlob* e = nullptr;
    if (FAILED(D3DCompileFromFile(L"src\\shaders\\custom\\water_field_cs.hlsl", nullptr, D3D_COMPILE_STANDARD_FILE_INCLUDE,
            entry, "cs_5_0", D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &b, &e)))
    {
        printf("compile failed\n%s\n", e ? (const char*)e->GetBufferPointer() : "");
        return nullptr;
    }
    ID3D11ComputeShader* cs = nullptr;
    g_dev->CreateComputeShader(b->GetBufferPointer(), b->GetBufferSize(), nullptr, &cs);
    b->Release();
    return cs;
}

static void Tex(DXGI_FORMAT fmt, bool srv, ID3D11Texture2D** t, ID3D11ShaderResourceView** s, ID3D11UnorderedAccessView** u)
{
    D3D11_TEXTURE2D_DESC td = {};
    td.Width = N;
    td.Height = N;
    td.MipLevels = 1;
    td.ArraySize = 1;
    td.Format = fmt;
    td.SampleDesc.Count = 1;
    td.BindFlags = D3D11_BIND_UNORDERED_ACCESS | (srv ? D3D11_BIND_SHADER_RESOURCE : 0);
    g_dev->CreateTexture2D(&td, nullptr, t);
    if (srv)
    {
        g_dev->CreateShaderResourceView(*t, nullptr, s);
    }
    g_dev->CreateUnorderedAccessView(*t, nullptr, u);
}

static std::vector<float> Read4(ID3D11Texture2D* t)
{
    D3D11_TEXTURE2D_DESC td;
    t->GetDesc(&td);
    td.BindFlags = 0;
    td.Usage = D3D11_USAGE_STAGING;
    td.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    ID3D11Texture2D* st = nullptr;
    g_dev->CreateTexture2D(&td, nullptr, &st);
    g_ctx->CopyResource(st, t);
    D3D11_MAPPED_SUBRESOURCE m;
    g_ctx->Map(st, 0, D3D11_MAP_READ, 0, &m);
    std::vector<float> out(N * N * 4);
    for (UINT y = 0; y < N; ++y)
    {
        const unsigned short* row = (const unsigned short*)((const char*)m.pData + y * m.RowPitch);
        for (UINT x = 0; x < N * 4; ++x)
        {
            // half -> float
            unsigned short h = row[x];
            unsigned sign = (h >> 15) & 1, exp = (h >> 10) & 31, man = h & 1023;
            float f = exp == 0 ? ldexpf((float)man, -24) : (exp == 31 ? NAN : ldexpf((float)(man | 1024), (int)exp - 25));
            out[y * N * 4 + x] = sign ? -f : f;
        }
    }
    g_ctx->Unmap(st, 0);
    st->Release();
    return out;
}

static unsigned short F2H(float f)
{
    unsigned u;
    memcpy(&u, &f, 4);
    unsigned sign = (u >> 16) & 0x8000;
    int exp = (int)((u >> 23) & 255) - 127 + 15;
    unsigned man = (u >> 13) & 1023;
    if (f == 0.0f) return (unsigned short)sign;
    return (unsigned short)(sign | (exp << 10) | man);
}

int main()
{
    D3D_FEATURE_LEVEL fl = D3D_FEATURE_LEVEL_11_0;
    if (FAILED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, &fl, 1, D3D11_SDK_VERSION, &g_dev, nullptr, &g_ctx)))
    {
        printf("no device\n");
        return 1;
    }
    ID3D11ComputeShader* cs = Cs("main");
    ID3D11ComputeShader* csC = Cs("centre_main");
    if (!cs || !csC) return 1;
    ID3D11Texture2D* st[2]; ID3D11ShaderResourceView* sv[2]; ID3D11UnorderedAccessView* su[2];
    ID3D11Texture2D* outT; ID3D11ShaderResourceView* outS; ID3D11UnorderedAccessView* outU;
    ID3D11Texture2D* marksT; ID3D11UnorderedAccessView* marksU;
    ID3D11Texture2D* velT; ID3D11UnorderedAccessView* velU;
    for (int i = 0; i < 2; ++i) Tex(DXGI_FORMAT_R16G16B16A16_FLOAT, true, &st[i], &sv[i], &su[i]);
    Tex(DXGI_FORMAT_R16G16B16A16_FLOAT, true, &outT, &outS, &outU);
    Tex(DXGI_FORMAT_R32_UINT, false, &marksT, nullptr, &marksU);
    Tex(DXGI_FORMAT_R32_UINT, false, &velT, nullptr, &velU);
    int init[2] = { 0x7fffffff, 0x7fffffff };
    D3D11_BUFFER_DESC bd = {};
    bd.ByteWidth = 8;
    bd.BindFlags = D3D11_BIND_UNORDERED_ACCESS;
    D3D11_SUBRESOURCE_DATA sd = { init, 0, 0 };
    ID3D11Buffer* cb; ID3D11UnorderedAccessView* cbU;
    g_dev->CreateBuffer(&bd, &sd, &cb);
    D3D11_UNORDERED_ACCESS_VIEW_DESC ud = {};
    ud.Format = DXGI_FORMAT_R32_SINT;
    ud.ViewDimension = D3D11_UAV_DIMENSION_BUFFER;
    ud.Buffer.NumElements = 2;
    g_dev->CreateUnorderedAccessView(cb, &ud, &cbU);
    // scene cb: eye at (0, 0, 0) -> field centre cell 0; world cell (cx, cz) = texel & 255
    float scene[30 * 4] = {};
    D3D11_BUFFER_DESC cd = {};
    cd.ByteWidth = sizeof(scene);
    cd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    cd.Usage = D3D11_USAGE_DEFAULT;
    ID3D11Buffer* sceneCb; g_dev->CreateBuffer(&cd, nullptr, &sceneCb);
    g_ctx->UpdateSubresource(sceneCb, 0, nullptr, scene, 0, 0);
    float fp[8] = { 64.0f / 256.0f, 0.12f, 0.985f, 0.016f, 0.25f, 1.0f, 3.0f, 1.0f };
    cd.ByteWidth = sizeof(fp);
    ID3D11Buffer* fieldCb; g_dev->CreateBuffer(&cd, nullptr, &fieldCb);
    g_ctx->UpdateSubresource(fieldCb, 0, nullptr, fp, 0, 0);

    std::vector<unsigned> marks(N * N), vel(N * N);
    unsigned packedVel = F2H(1.0f) | (F2H(0.0f) << 16);
    int ping = 0;
    const int steps = 400;
    for (int step = 0; step < steps; ++step)
    {
        // Rock: disk radius 4 cells at texel (64, 64); moving body after step 200: radius 2 crossing z.
        for (UINT y = 0; y < N; ++y)
            for (UINT x = 0; x < N; ++x)
            {
                float dx = (float)x - 64.0f, dy = (float)y - 64.0f;
                unsigned m = dx * dx + dy * dy < 16.0f ? 255u : 0u;
                if (step >= 200)
                {
                    float bx = (float)x - 190.0f, by = (float)y - (40.0f + (step - 200) * 0.4f);
                    if (bx * bx + by * by < 4.0f) m = 255u;
                }
                marks[y * N + x] = m;
                vel[y * N + x] = (x < 128) ? packedVel : 0u;   // river on the left half only
            }
        g_ctx->UpdateSubresource(marksT, 0, nullptr, marks.data(), N * 4, 0);
        g_ctx->UpdateSubresource(velT, 0, nullptr, vel.data(), N * 4, 0);
        ID3D11UnorderedAccessView* u[5] = { su[ping ^ 1], outU, marksU, cbU, velU };
        g_ctx->CSSetConstantBuffers(2, 1, &sceneCb);
        g_ctx->CSSetConstantBuffers(13, 1, &fieldCb);
        g_ctx->CSSetShaderResources(0, 1, &sv[ping]);
        g_ctx->CSSetUnorderedAccessViews(0, 5, u, nullptr);
        g_ctx->CSSetShader(cs, nullptr, 0);
        g_ctx->Dispatch(N / 8, N / 8, 1);
        g_ctx->CSSetShader(csC, nullptr, 0);
        g_ctx->Dispatch(1, 1, 1);
        ID3D11UnorderedAccessView* nu[5] = {};
        ID3D11ShaderResourceView* ns = nullptr;
        g_ctx->CSSetUnorderedAccessViews(0, 5, nu, nullptr);
        g_ctx->CSSetShaderResources(0, 1, &ns);
        ping ^= 1;
    }
    std::vector<float> o = Read4(outT);
    float maxH = 0.0f, foamUp = 0.0f, foamDown = 0.0f, foamWake = 0.0f;
    int nans = 0;
    for (UINT y = 0; y < N; ++y)
        for (UINT x = 0; x < N; ++x)
        {
            const float* p = &o[(y * N + x) * 4];
            for (int c = 0; c < 4; ++c) if (!(p[c] == p[c])) ++nans;
            maxH = fmaxf(maxH, fabsf(p[0]));
            if (y > 56 && y < 72)
            {
                if (x > 40 && x < 58) foamUp += p[3];       // upstream of the rock
                if (x > 70 && x < 88) foamDown += p[3];     // downstream
            }
            if (x > 180 && x < 200 && y > 40 && y < 110) foamWake += fabsf(p[0]);
        }
    printf("NaN %d, max |h| %.3f, foam upstream %.2f, downstream %.2f, moving-body wave energy %.3f\n",
        nans, maxH, foamUp, foamDown, foamWake);
    bool pass = nans == 0 && maxH < 0.6f && foamDown > foamUp * 1.5f && foamWake > 0.01f;
    printf(pass ? "PASS\n" : "FAIL\n");
    return pass ? 0 : 1;
}
