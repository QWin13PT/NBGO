// ADR-0070 am. 6 check (2026-10-28, human: "the filters need to work with it on, so lets fix it"): draws our grade copy
// (47d41359f6b415ce-ps_replace.hlsl) in its HDR form with the E3 2013 filter on and off over the same synthetic HDR scene, and
// the SDR form the same way, and prints both outputs per column: the filter must change the HDR form as it changes the SDR one.
// Build: tests\emu\run_grade_hdr.bat. Inputs: a 64 x 1 ramp of scene light 0.02 .. 4 (sRGB-encoded linear, as the add-on's
// HDR scene; for the SDR form the game's tone curve applied first), an identity colour LUT, no bloom, the game's TppTonemap
// (a 4.866, T 0.6, b 0.4533), eye factor 1, film state "no meter yet".
#include <d3d11.h>
#include <d3dcompiler.h>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>
#pragma comment(lib, "d3d11.lib")
#pragma comment(lib, "d3dcompiler.lib")

static const int W = 64;
static const float A = 4.866f, T = 0.6f, B = 0.4533f;
static float STRENGTH = 1.0f;   // E3's strength (the menu's Intensity: LOW 0.4, MEDIUM 0.7, HIGH 1)

static float tpp(float x) { return x <= T ? x : T + B - 1.0f / (A * (x - T + B)); }
static float enc(float x) { x = x < 0 ? 0 : x; return x <= 0.0031308f ? x * 12.92f : 1.055f * std::pow(x, 1.0f / 2.4f) - 0.055f; }

static ID3D11Device* dev;
static ID3D11DeviceContext* ctx;

static ID3D11ShaderResourceView* tex2d(int w, int h, DXGI_FORMAT f, const void* data, UINT pitch)
{
    D3D11_TEXTURE2D_DESC d{};
    d.Width = w; d.Height = h; d.MipLevels = d.ArraySize = 1; d.Format = f; d.SampleDesc.Count = 1;
    d.Usage = D3D11_USAGE_DEFAULT; d.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    D3D11_SUBRESOURCE_DATA s{data, pitch, 0};
    ID3D11Texture2D* t{}; dev->CreateTexture2D(&d, &s, &t);
    ID3D11ShaderResourceView* v{}; dev->CreateShaderResourceView(t, nullptr, &v); t->Release();
    return v;
}

static ID3D11ShaderResourceView* structured(const float* v4)
{
    D3D11_BUFFER_DESC d{}; d.ByteWidth = 16; d.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    d.MiscFlags = D3D11_RESOURCE_MISC_BUFFER_STRUCTURED; d.StructureByteStride = 16;
    D3D11_SUBRESOURCE_DATA s{v4, 0, 0};
    ID3D11Buffer* b{}; dev->CreateBuffer(&d, &s, &b);
    ID3D11ShaderResourceView* v{}; dev->CreateShaderResourceView(b, nullptr, &v); b->Release();
    return v;
}

static std::vector<float> run(const char* path, int film, int hdr)
{
    D3D_SHADER_MACRO m[] = { { "MGSVCS_FILM", film ? "1" : "0" }, { "MGSVCS_EYE", "1" }, { "MGSVCS_HDR", hdr ? "1" : "0" },
        { "MGSVCS_GRADE_DITHER", "0" }, { nullptr, nullptr } };
    std::wstring wp(path, path + strlen(path));
    ID3DBlob* blob{}; ID3DBlob* err{};
    if (FAILED(D3DCompileFromFile(wp.c_str(), m, nullptr, "main", "ps_5_0", D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &blob, &err)))
    {
        printf("compile failed: %s\n", err ? (const char*)err->GetBufferPointer() : "?");
        return {};
    }
    ID3D11PixelShader* ps{}; dev->CreatePixelShader(blob->GetBufferPointer(), blob->GetBufferSize(), nullptr, &ps);
    static const char vsSrc[] = "float4 main(uint i : SV_VertexID) : SV_Position { float2 uv = float2((i << 1) & 2, i & 2); return float4(uv * float2(2, -2) + float2(-1, 1), 0, 1); }";
    ID3DBlob* vb{}; D3DCompile(vsSrc, sizeof(vsSrc) - 1, "vs", nullptr, nullptr, "main", "vs_5_0", 0, 0, &vb, nullptr);
    ID3D11VertexShader* vs{}; dev->CreateVertexShader(vb->GetBufferPointer(), vb->GetBufferSize(), nullptr, &vs);

    // the scene: HDR = the light sRGB-encoded (values above 1); SDR = the game's curve, then encoded
    std::vector<unsigned short> img(W * 4);
    std::vector<float> light(W);
    for (int x = 0; x < W; ++x)
    {
        const float l = 0.02f * std::pow(200.0f, x / float(W - 1));   // 0.02 .. 4
        light[x] = l;
        const float r = l * 1.0f, g = l * 0.8f, b = l * 0.55f;      // a warm sandy colour
        const float v[3] = { hdr ? enc(r) : enc(tpp(r)), hdr ? enc(g) : enc(tpp(g)), hdr ? enc(b) : enc(tpp(b)) };
        for (int c = 0; c < 3; ++c)
        {
            // float -> half
            float f = v[c]; unsigned int u; memcpy(&u, &f, 4);
            unsigned short h = (unsigned short)(((u >> 16) & 0x8000) | ((((u & 0x7f800000) - 0x38000000) >> 13) & 0x7c00) | ((u >> 13) & 0x03ff));
            if (f == 0.0f) h = 0;
            img[x * 4 + c] = h;
        }
        img[x * 4 + 3] = 0x3c00;
    }
    ID3D11ShaderResourceView* image = tex2d(W, 1, DXGI_FORMAT_R16G16B16A16_FLOAT, img.data(), W * 8);
    std::vector<unsigned char> lut(256 * 16 * 4);
    for (int y = 0; y < 16; ++y)
        for (int x = 0; x < 256; ++x)
        {
            unsigned char* p = &lut[(y * 256 + x) * 4];
            p[0] = (unsigned char)((x % 16) * 17); p[1] = (unsigned char)(y * 17); p[2] = (unsigned char)((x / 16) * 17); p[3] = 255;
        }
    ID3D11ShaderResourceView* lutView = tex2d(256, 16, DXGI_FORMAT_R8G8B8A8_UNORM, lut.data(), 256 * 4);
    const unsigned char black[4] = { 0, 0, 0, 255 };
    ID3D11ShaderResourceView* bloom = tex2d(1, 1, DXGI_FORMAT_R8G8B8A8_UNORM, black, 4);
    const float curve[4] = { A, T, B, 0 }, eye[4] = { A, T, B, 1.0f };
    ID3D11ShaderResourceView* curveView = structured(curve);
    ID3D11ShaderResourceView* eyeView = structured(eye);
    const float state[4] = { 0, 0, 0, 0 };   // the film meter's state: none yet (E3: average light 0.259)
    ID3D11ShaderResourceView* stateView = tex2d(1, 1, DXGI_FORMAT_R32G32B32A32_FLOAT, state, 16);

    // b12 FilmParams: E3 2013 at full strength
    const float fp[12] = { STRENGTH, 0, 0, 65, -8, 16, 256, 0, 0, 1, 0, 0 };
    D3D11_BUFFER_DESC cd{}; cd.ByteWidth = 48; cd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    D3D11_SUBRESOURCE_DATA cs{fp, 0, 0};
    ID3D11Buffer* cb{}; dev->CreateBuffer(&cd, &cs, &cb);

    D3D11_TEXTURE2D_DESC od{}; od.Width = W; od.Height = 1; od.MipLevels = od.ArraySize = 1; od.Format = DXGI_FORMAT_R32G32B32A32_FLOAT;
    od.SampleDesc.Count = 1; od.Usage = D3D11_USAGE_DEFAULT; od.BindFlags = D3D11_BIND_RENDER_TARGET;
    ID3D11Texture2D* out{}; dev->CreateTexture2D(&od, nullptr, &out);
    ID3D11RenderTargetView* rtv{}; dev->CreateRenderTargetView(out, nullptr, &rtv);
    od.Usage = D3D11_USAGE_STAGING; od.BindFlags = 0; od.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    ID3D11Texture2D* stage{}; dev->CreateTexture2D(&od, nullptr, &stage);

    D3D11_SAMPLER_DESC sd{}; sd.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
    sd.AddressU = sd.AddressV = sd.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP; sd.MaxLOD = D3D11_FLOAT32_MAX;
    ID3D11SamplerState* samp{}; dev->CreateSamplerState(&sd, &samp);

    ID3D11ShaderResourceView* t0 = image;
    ctx->PSSetShaderResources(0, 1, &t0);
    ctx->PSSetShaderResources(6, 1, &lutView);
    ctx->PSSetShaderResources(7, 1, &bloom);
    ctx->PSSetShaderResources(8, 1, &curveView);
    ctx->PSSetShaderResources(22, 1, &stateView);
    ctx->PSSetShaderResources(24, 1, &eyeView);
    ctx->PSSetSamplers(11, 1, &samp);
    ctx->PSSetConstantBuffers(12, 1, &cb);
    ctx->OMSetRenderTargets(1, &rtv, nullptr);
    D3D11_VIEWPORT vp{0, 0, (float)W, 1, 0, 1};
    ctx->RSSetViewports(1, &vp);
    ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    ctx->VSSetShader(vs, nullptr, 0);
    ctx->PSSetShader(ps, nullptr, 0);
    ctx->Draw(3, 0);
    ctx->CopyResource(stage, out);
    D3D11_MAPPED_SUBRESOURCE mr{};
    ctx->Map(stage, 0, D3D11_MAP_READ, 0, &mr);
    std::vector<float> res((const float*)mr.pData, (const float*)mr.pData + W * 4);
    ctx->Unmap(stage, 0);
    return res;
}

int main(int argc, char** argv)
{
    const char* path = argc > 1 ? argv[1] : "src/shaders/replacements/47d41359f6b415ce-ps_replace.hlsl";
    if (argc > 2) STRENGTH = (float)atof(argv[2]);
    printf("E3 strength %.2f\n", STRENGTH);
    if (FAILED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION, &dev, nullptr, &ctx)))
    {
        printf("no device\n");
        return 1;
    }
    for (int hdr = 0; hdr < 2; ++hdr)
    {
        auto off = run(path, 0, hdr), on = run(path, 1, hdr);
        if (off.empty() || on.empty()) return 1;
        double diff = 0;
        printf("%s form: column, filter off rgb, E3 on rgb\n", hdr ? "HDR" : "SDR");
        for (int x = 0; x < W; x += 9)
            printf("  %2d  off %.3f %.3f %.3f   on %.3f %.3f %.3f\n", x, off[x * 4], off[x * 4 + 1], off[x * 4 + 2], on[x * 4], on[x * 4 + 1], on[x * 4 + 2]);
        for (int i = 0; i < W * 4; ++i) diff += std::fabs(on[i] - off[i]);
        printf("  mean |on - off| = %.4f\n", diff / (W * 4));
    }
    return 0;
}
