// GPU test for the water FFT chain (ADR-0031 W2): runs our compute shaders exactly as the plugin
// does (init -> spectrum -> IFFT rows -> IFFT columns -> assemble) on a hardware D3D11 device and
// writes raw float dumps that tests/water_fft_check.py compares with numpy's FFT.
// Build + run: tests\run_water_fft_test.bat   (needs MSVC; no game, no plugin involved)

#include <d3d11.h>
#include <d3dcompiler.h>
#include <cstdio>
#include <cstring>
#include <vector>
#include <string>
#include <cmath>

#pragma comment(lib, "d3d11.lib")
#pragma comment(lib, "d3dcompiler.lib")

static ID3D11Device* g_dev = nullptr;
static ID3D11DeviceContext* g_ctx = nullptr;
static const UINT N = 256;

static ID3D11ComputeShader* Cs(const wchar_t* path, const D3D_SHADER_MACRO* macros)
{
    ID3DBlob* b = nullptr;
    ID3DBlob* e = nullptr;
    if (FAILED(D3DCompileFromFile(path, macros, D3D_COMPILE_STANDARD_FILE_INCLUDE, "main", "cs_5_0",
            D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &b, &e)))
    {
        printf("compile failed %ls\n%s\n", path, e ? (const char*)e->GetBufferPointer() : "");
        return nullptr;
    }
    ID3D11ComputeShader* cs = nullptr;
    g_dev->CreateComputeShader(b->GetBufferPointer(), b->GetBufferSize(), nullptr, &cs);
    b->Release();
    return cs;
}

struct Arr
{
    ID3D11Texture2D* tex = nullptr;
    ID3D11ShaderResourceView* srv = nullptr;
    ID3D11UnorderedAccessView* uav = nullptr;
    DXGI_FORMAT fmt;
};

static Arr MakeArr(DXGI_FORMAT fmt)
{
    Arr a;
    a.fmt = fmt;
    D3D11_TEXTURE2D_DESC td = {};
    td.Width = N;
    td.Height = N;
    td.MipLevels = 1;
    td.ArraySize = 3;
    td.Format = fmt;
    td.SampleDesc.Count = 1;
    td.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS;
    g_dev->CreateTexture2D(&td, nullptr, &a.tex);
    g_dev->CreateShaderResourceView(a.tex, nullptr, &a.srv);
    D3D11_UNORDERED_ACCESS_VIEW_DESC ud = {};
    ud.Format = fmt;
    ud.ViewDimension = D3D11_UAV_DIMENSION_TEXTURE2DARRAY;
    ud.Texture2DArray.ArraySize = 3;
    g_dev->CreateUnorderedAccessView(a.tex, &ud, &a.uav);
    return a;
}

static void Dump(const Arr& a, UINT bytesPerTexel, const char* path)
{
    D3D11_TEXTURE2D_DESC td;
    a.tex->GetDesc(&td);
    td.BindFlags = 0;
    td.Usage = D3D11_USAGE_STAGING;
    td.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    ID3D11Texture2D* st = nullptr;
    g_dev->CreateTexture2D(&td, nullptr, &st);
    g_ctx->CopyResource(st, a.tex);
    FILE* f = nullptr;
    fopen_s(&f, path, "wb");
    for (UINT s = 0; s < 3; ++s)
    {
        D3D11_MAPPED_SUBRESOURCE m;
        g_ctx->Map(st, s, D3D11_MAP_READ, 0, &m);
        for (UINT y = 0; y < N; ++y)
        {
            fwrite((const char*)m.pData + y * m.RowPitch, bytesPerTexel, N, f);
        }
        g_ctx->Unmap(st, s);
    }
    fclose(f);
    st->Release();
}

int main(int argc, char** argv)
{
    const char* outDir = argc > 1 ? argv[1] : ".";
    D3D_FEATURE_LEVEL fl = D3D_FEATURE_LEVEL_11_0;
    if (FAILED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, &fl, 1, D3D11_SDK_VERSION, &g_dev,
            nullptr, &g_ctx)))
    {
        printf("no D3D11 device\n");
        return 1;
    }
    D3D_SHADER_MACRO vert[2] = { { "MGSVCS_FFT_VERTICAL", "1" }, { nullptr, nullptr } };
    ID3D11ComputeShader* csInit = Cs(L"src\\shaders\\custom\\water_fft_init_cs.hlsl", nullptr);
    ID3D11ComputeShader* csSpec = Cs(L"src\\shaders\\custom\\water_fft_spectrum_cs.hlsl", nullptr);
    ID3D11ComputeShader* csH = Cs(L"src\\shaders\\custom\\water_fft_cs.hlsl", nullptr);
    ID3D11ComputeShader* csV = Cs(L"src\\shaders\\custom\\water_fft_cs.hlsl", vert);
    ID3D11ComputeShader* csAsm = Cs(L"src\\shaders\\custom\\water_fft_assemble_cs.hlsl", nullptr);
    if (!csInit || !csSpec || !csH || !csV || !csAsm)
    {
        return 1;
    }
    Arr h0 = MakeArr(DXGI_FORMAT_R32G32B32A32_FLOAT);
    Arr a0 = MakeArr(DXGI_FORMAT_R32G32B32A32_FLOAT), b0 = MakeArr(DXGI_FORMAT_R32G32B32A32_FLOAT);
    Arr a1 = MakeArr(DXGI_FORMAT_R32G32B32A32_FLOAT), b1 = MakeArr(DXGI_FORMAT_R32G32B32A32_FLOAT);
    Arr disp = MakeArr(DXGI_FORMAT_R32G32B32A32_FLOAT), slope = MakeArr(DXGI_FORMAT_R32G32B32A32_FLOAT);
    Arr foam0 = MakeArr(DXGI_FORMAT_R32G32B32A32_FLOAT), foam1 = MakeArr(DXGI_FORMAT_R32G32B32A32_FLOAT);
    Arr deriv = MakeArr(DXGI_FORMAT_R32G32B32A32_FLOAT);

    // Same constants as water_run_fft() in mgsvcs_water.h (defaults).
    float cb[32] = {};
    const float pi = 3.14159265f;
    float dirRad = 37.0f * pi / 180.0f;
    cb[0] = 250.0f; cb[1] = 37.0f; cb[2] = 5.5f; cb[3] = 1337.0f;
    cb[4] = cosf(dirRad); cb[5] = sinf(dirRad); cb[6] = 6.5f; cb[7] = 80.0f;
    cb[8] = 0.0f; cb[9] = 2.0f * pi / 37.0f * 6.0f; cb[10] = 2.0f * pi / 5.5f * 6.0f; cb[11] = 1e6f;
    cb[12] = 6.0f; cb[13] = 0.2f; cb[14] = 0.01f; cb[15] = 1.0f;
    if (getenv("MGSVCS_FFT_PROD"))
    {
        // plugin settings since 2026-10-06: 1 km cascade 0, band split at k 0.6, swell slider (0..1 -> 0..1.2 m)
        cb[0] = 1000.0f;
        cb[9] = 0.6f;
        cb[13] = (float)atof(getenv("MGSVCS_FFT_PROD"));   // swell significant height (m)
        if (getenv("MGSVCS_FFT_WIND")) cb[6] = (float)atof(getenv("MGSVCS_FFT_WIND"));
        if (getenv("MGSVCS_FFT_FETCH")) cb[7] = (float)atof(getenv("MGSVCS_FFT_FETCH"));
        cb[28] = getenv("MGSVCS_FFT_SWELLT") ? (float)atof(getenv("MGSVCS_FFT_SWELLT")) : 11.0f;
        cb[29] = 40.0f;
    }
    cb[16] = getenv("MGSVCS_FFT_TIME") ? (float)atof(getenv("MGSVCS_FFT_TIME")) : 12.34f; cb[17] = 256.0f; cb[18] = 0.016f;
    cb[20] = 1.0f; cb[21] = 1.1f; cb[22] = 0.55f; cb[23] = 2.5f; cb[24] = 0.5f; cb[25] = 1.0f;
    D3D11_BUFFER_DESC bd = {};
    bd.ByteWidth = sizeof(cb);
    bd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    D3D11_SUBRESOURCE_DATA sd = { cb, 0, 0 };
    ID3D11Buffer* cbuf = nullptr;
    g_dev->CreateBuffer(&bd, &sd, &cbuf);
    g_ctx->CSSetConstantBuffers(13, 1, &cbuf);
    ID3D11UnorderedAccessView* nu[3] = {};
    ID3D11ShaderResourceView* ns[3] = {};

    g_ctx->CSSetShader(csInit, nullptr, 0);
    g_ctx->CSSetUnorderedAccessViews(0, 1, &h0.uav, nullptr);
    g_ctx->Dispatch(N / 8, N / 8, 3);
    g_ctx->CSSetUnorderedAccessViews(0, 3, nu, nullptr);

    {
        ID3D11UnorderedAccessView* u[2] = { a0.uav, b0.uav };
        g_ctx->CSSetShader(csSpec, nullptr, 0);
        g_ctx->CSSetShaderResources(0, 1, &h0.srv);
        g_ctx->CSSetUnorderedAccessViews(0, 2, u, nullptr);
        g_ctx->Dispatch(N / 8, N / 8, 3);
        g_ctx->CSSetUnorderedAccessViews(0, 3, nu, nullptr);
        g_ctx->CSSetShaderResources(0, 3, ns);
    }
    Dump(a0, 16, (std::string(outDir) + "\\fft_specA.bin").c_str());
    Dump(b0, 16, (std::string(outDir) + "\\fft_specB.bin").c_str());
    {
        ID3D11ShaderResourceView* s[2] = { a0.srv, b0.srv };
        ID3D11UnorderedAccessView* u[2] = { a1.uav, b1.uav };
        g_ctx->CSSetShader(csH, nullptr, 0);
        g_ctx->CSSetShaderResources(0, 2, s);
        g_ctx->CSSetUnorderedAccessViews(0, 2, u, nullptr);
        g_ctx->Dispatch(1, N, 3);
        g_ctx->CSSetUnorderedAccessViews(0, 3, nu, nullptr);
        g_ctx->CSSetShaderResources(0, 3, ns);
    }
    {
        ID3D11ShaderResourceView* s[2] = { a1.srv, b1.srv };
        ID3D11UnorderedAccessView* u[2] = { a0.uav, b0.uav };
        g_ctx->CSSetShader(csV, nullptr, 0);
        g_ctx->CSSetShaderResources(0, 2, s);
        g_ctx->CSSetUnorderedAccessViews(0, 2, u, nullptr);
        g_ctx->Dispatch(1, N, 3);
        g_ctx->CSSetUnorderedAccessViews(0, 3, nu, nullptr);
        g_ctx->CSSetShaderResources(0, 3, ns);
    }
    Dump(a0, 16, (std::string(outDir) + "\\fft_spatialA.bin").c_str());
    {
        ID3D11ShaderResourceView* s[3] = { a0.srv, b0.srv, foam0.srv };
        ID3D11UnorderedAccessView* u[4] = { disp.uav, slope.uav, foam1.uav, deriv.uav };
        ID3D11UnorderedAccessView* nu4[4] = {};
        g_ctx->CSSetShader(csAsm, nullptr, 0);
        g_ctx->CSSetShaderResources(0, 3, s);
        g_ctx->CSSetUnorderedAccessViews(0, 4, u, nullptr);
        g_ctx->Dispatch(N / 8, N / 8, 3);
        g_ctx->CSSetUnorderedAccessViews(0, 4, nu4, nullptr);
        g_ctx->CSSetShaderResources(0, 3, ns);
    }
    Dump(disp, 16, (std::string(outDir) + "\\fft_disp.bin").c_str());
    Dump(slope, 16, (std::string(outDir) + "\\fft_slope.bin").c_str());
    Dump(foam1, 16, (std::string(outDir) + "\\fft_foam.bin").c_str());
    Dump(deriv, 16, (std::string(outDir) + "\\fft_deriv.bin").c_str());
    printf("DONE_FFT_GPU_TEST\n");
    return 0;
}
