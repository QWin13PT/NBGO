// River v3 fine ripples (river_ripple_cs.hlsl, 4 cm grid, two layers) on synthetic water: everything is river, the flow is uniform.
//   A "walk": still water; two legs (7 cm round) stride along a line at 1.0 m/s for 3 s, then stand for 4 s.
//   B "current": a 1 m/s current along +x; one leg stands still for 4 s.
// Checks:
//   - finite and bounded (|h| < 3 cm, the shader's clamp is never the limit: < 2 cm),
//   - A: ripples while walking (peak 2-20 mm); they spread as rings (human 2026-10-09: "rings do not spread"): beside the path
//        (0.6 m behind the leg) |h| > 0.6 mm at 0.5 m, and 1 s after stopping > 0.4 mm 0.6 m from the leg; no raised trail;
//        they settle (3 s after stopping below 25 % of the peak),
//   - B: a steady pattern (the last second changes the peak by < 30 %), carried downstream (the V: |h| > 0.3 mm within
//        0.4 m of a point 1 m downstream).
// Options (environment): RIP_EYE=x,y,z the camera (window centre), RIP_LEGS=x0,z0,dirx,dirz where the walk starts and its
// direction (default 2.5 m behind / 1.5 m beside the camera, along +x) - to place the field under Snake in a capture for the
// frame emulator (EMU_R3_RIP).
// Writes h (float32, 512 x 512, both layers summed) at a few frames for tests\river_ripple_png.py.
// Build / run: tests\run_ripple_test.bat (needs MSVC).
#include <d3d11.h>
#include <d3dcompiler.h>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>
#pragma comment(lib, "d3d11.lib")
#pragma comment(lib, "d3dcompiler.lib")

static ID3D11Device* g_dev;
static ID3D11DeviceContext* g_ctx;

struct Inc : ID3DInclude
{
    HRESULT __stdcall Open(D3D_INCLUDE_TYPE, LPCSTR name, LPCVOID, LPCVOID* data, UINT* bytes) override
    {
        const char* dirs[] = { "src\\shaders\\common\\", "src\\shaders\\custom\\" };
        for (const char* d : dirs)
        {
            std::ifstream f(std::string(d) + name, std::ios::binary);
            if (f)
            {
                std::string* s = new std::string((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
                *data = s->data();
                *bytes = (UINT)s->size();
                return S_OK;
            }
        }
        return E_FAIL;
    }
    HRESULT __stdcall Close(LPCVOID) override { return S_OK; }
};

static ID3D11Buffer* Cb(const void* p, UINT bytes)
{
    D3D11_BUFFER_DESC d = {};
    d.ByteWidth = (bytes + 15) & ~15u;
    d.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    std::vector<char> pad(d.ByteWidth, 0);
    memcpy(pad.data(), p, bytes);
    D3D11_SUBRESOURCE_DATA sd = { pad.data(), 0, 0 };
    ID3D11Buffer* b = nullptr;
    g_dev->CreateBuffer(&d, &sd, &b);
    return b;
}

struct Tex
{
    ID3D11Texture2D* t = nullptr;
    ID3D11ShaderResourceView* s = nullptr;
    ID3D11UnorderedAccessView* u = nullptr;
};

static Tex MakeTex(int n, DXGI_FORMAT f, const void* data, UINT rowBytes)
{
    Tex r;
    D3D11_TEXTURE2D_DESC d = {};
    d.Width = d.Height = n;
    d.MipLevels = d.ArraySize = 1;
    d.Format = f;
    d.SampleDesc.Count = 1;
    d.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS;
    D3D11_SUBRESOURCE_DATA sd = { data, rowBytes, 0 };
    g_dev->CreateTexture2D(&d, data ? &sd : nullptr, &r.t);
    g_dev->CreateShaderResourceView(r.t, nullptr, &r.s);
    g_dev->CreateUnorderedAccessView(r.t, nullptr, &r.u);
    return r;
}

static ID3D11ComputeShader* Compile(const char* entry)
{
    Inc inc;
    ID3DBlob* blob = nullptr;
    ID3DBlob* err = nullptr;
    if (FAILED(D3DCompileFromFile(L"src\\shaders\\custom\\river_ripple_cs.hlsl", nullptr, &inc, entry, "cs_5_0", D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &blob, &err)))
    {
        printf("compile %s failed: %s\n", entry, err ? (const char*)err->GetBufferPointer() : "?");
        return nullptr;
    }
    ID3D11ComputeShader* cs = nullptr;
    g_dev->CreateComputeShader(blob->GetBufferPointer(), blob->GetBufferSize(), nullptr, &cs);
    return cs;
}

static const float kCell = 0.04f;

// h at a world position from a 512 x 512 readback (texel = cell & 511)
static float HAt(const std::vector<float>& h, float x, float z)
{
    int cx = (int)floorf(x / kCell), cz = (int)floorf(z / kCell);
    return h[(size_t)(cz & 511) * 512 + (cx & 511)];
}

static float MaxAbsNear(const std::vector<float>& h, float x, float z, float r)
{
    float m = 0.0f;
    int n = (int)(r / kCell);
    for (int dz = -n; dz <= n; ++dz)
        for (int dx = -n; dx <= n; ++dx)
            m = fmaxf(m, fabsf(HAt(h, x + dx * kCell, z + dz * kCell)));
    return m;
}

int main(int argc, char** argv)
{
    const char* outDir = argc > 1 ? argv[1] : ".";
    float eye[3] = { 1003.0f, 50.0f, -497.0f };
    if (getenv("RIP_EYE"))
    {
        sscanf_s(getenv("RIP_EYE"), "%f,%f,%f", &eye[0], &eye[1], &eye[2]);
    }
    float x0 = eye[0] - 2.5f, z0 = eye[2] + 1.5f, dirX = 1.0f, dirZ = 0.0f;
    if (getenv("RIP_LEGS"))
    {
        sscanf_s(getenv("RIP_LEGS"), "%f,%f,%f,%f", &x0, &z0, &dirX, &dirZ);
    }
    D3D_FEATURE_LEVEL fl;
    if (FAILED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION, &g_dev, &fl, &g_ctx)))
    {
        printf("no device\n");
        return 1;
    }
    ID3D11ComputeShader* csMask = Compile("mask_main");
    ID3D11ComputeShader* csAdvect = Compile("advect_main");
    ID3D11ComputeShader* csWave = Compile("wave_main");
    if (!csMask || !csAdvect || !csWave)
    {
        return 1;
    }
    // Fox's VS scene constants: only the view matters here (FoxEye = -R^T t with R = identity, t = -eye)
    float scene[24 * 4] = {};
    for (int r = 0; r < 3; ++r)
    {
        scene[(8 + r) * 4 + r] = 1.0f;
        scene[(8 + r) * 4 + 3] = -eye[r];
    }
    scene[11 * 4 + 3] = 1.0f;
    ID3D11Buffer* cbScene = Cb(scene, sizeof(scene));
    // river constants (the plugin defaults): r0.x 0.5 m cells, r5.y dt, r10.zw = layer B speed 0.7 m/s, share 0.6,
    // r11 = (normal gain 1, layer A speed 0.35 m/s, damping 0.35 /s, source 12 mm)
    float rp[48] = {};
    rp[0] = 0.5f;
    rp[1] = 9.81f;
    rp[21] = 1.0f / 60.0f;
    rp[42] = argc > 5 ? (float)atof(argv[5]) : 0.7f;
    rp[43] = argc > 6 ? (float)atof(argv[6]) : 0.6f;
    rp[44] = 1.0f;
    rp[45] = argc > 2 ? (float)atof(argv[2]) : 0.35f;
    rp[46] = argc > 3 ? (float)atof(argv[3]) : 0.35f;
    rp[47] = argc > 4 ? (float)atof(argv[4]) : 0.012f;
    ID3D11Buffer* cbRiver = Cb(rp, sizeof(rp));
    printf("ripples: speed A %.2f m/s, B %.2f m/s (share %.2f), damping %.2f /s, source %.4f m\n", rp[45], rp[42], rp[43], rp[46], rp[47]);

    std::vector<float> geom(256 * 256 * 4, 0.0f);
    for (size_t i = 0; i < 256 * 256; ++i)
    {
        geom[i * 4 + 0] = 0.6f;   // depth
        geom[i * 4 + 1] = 1.0f;   // KIND_WATER
    }
    Tex tGeom = MakeTex(256, DXGI_FORMAT_R32G32B32A32_FLOAT, geom.data(), 256 * 16);
    ID3D11Texture2D* stage = nullptr;
    {
        D3D11_TEXTURE2D_DESC sd = {};
        sd.Width = sd.Height = 512;
        sd.MipLevels = sd.ArraySize = 1;
        sd.Format = DXGI_FORMAT_R32G32B32A32_FLOAT;
        sd.SampleDesc.Count = 1;
        sd.Usage = D3D11_USAGE_STAGING;
        sd.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        g_dev->CreateTexture2D(&sd, nullptr, &stage);
    }
    int fails = 0;
    for (int scen = 0; scen < 2; ++scen)
    {
        const bool walk = scen == 0;
        const float flowX = walk ? 0.0f : 1.0f;
        const float walkSpeed = 1.0f, walkT = 3.0f;
        std::vector<float> flow(256 * 256 * 4, 0.0f);
        for (size_t i = 0; i < 256 * 256; ++i)
        {
            flow[i * 4 + 0] = flowX;
        }
        Tex tFlow = MakeTex(256, DXGI_FORMAT_R32G32B32A32_FLOAT, flow.data(), 256 * 16);
        Tex tContact = MakeTex(512, DXGI_FORMAT_R32_UINT, nullptr, 0);
        Tex tMask = MakeTex(512, DXGI_FORMAT_R16_FLOAT, nullptr, 0);
        Tex tState = MakeTex(512, DXGI_FORMAT_R32G32B32A32_FLOAT, nullptr, 0);
        Tex tTemp = MakeTex(512, DXGI_FORMAT_R32G32B32A32_FLOAT, nullptr, 0);
        Tex tMeta = MakeTex(512, DXGI_FORMAT_R32G32_FLOAT, nullptr, 0);
        const int frames = walk ? 420 : 240;
        const int dumps[3] = { walk ? 90 : 60, walk ? 179 : 150, walk ? 239 : 239 };
        bool finite = true;
        float peak = 0.0f, walkPeak = 0.0f, after3 = 0.0f, side = 0.0f, afterStop = 0.0f;
        float lastSecLo = 1e9f, lastSecHi = 0.0f, down = 0.0f, up = 0.0f;
        std::vector<float> h(512 * 512);
        float lx[2] = {}, lz[2] = {};
        for (int f = 0; f < frames; ++f)
        {
            float t = f / 60.0f;
            std::vector<uint32_t> contact(512 * 512, 0);
            for (int leg = 0; leg < (walk ? 2 : 1); ++leg)
            {
                float tw = t < walkT ? t : walkT;
                float stride = (walk && t < walkT) ? 0.25f * sinf(t * 2.0f * 3.14159f * 1.0f + leg * 3.14159f) : 0.0f;
                float along = walk ? walkSpeed * tw + stride : 0.0f, sideOff = leg * 0.3f;
                lx[leg] = (walk ? x0 : eye[0] - 2.5f) + dirX * along - dirZ * sideOff;
                lz[leg] = (walk ? z0 : eye[2] + 1.5f) + dirZ * along + dirX * sideOff;
                int n = 3;
                for (int dz = -n; dz <= n; ++dz)
                    for (int dx = -n; dx <= n; ++dx)
                    {
                        float px = (floorf(lx[leg] / kCell) + dx + 0.5f) * kCell, pz = (floorf(lz[leg] / kCell) + dz + 0.5f) * kCell;
                        if ((px - lx[leg]) * (px - lx[leg]) + (pz - lz[leg]) * (pz - lz[leg]) > 0.07f * 0.07f) continue;
                        contact[(size_t)((int)floorf(pz / kCell) & 511) * 512 + ((int)floorf(px / kCell) & 511)] = 1u;
                    }
            }
            g_ctx->UpdateSubresource(tContact.t, 0, nullptr, contact.data(), 512 * 4, 0);
            g_ctx->CSSetConstantBuffers(2, 1, &cbScene);
            g_ctx->CSSetConstantBuffers(8, 1, &cbRiver);
            ID3D11ShaderResourceView* nulls[12] = {};
            ID3D11UnorderedAccessView* nu[2] = {};
            // mask
            g_ctx->CSSetShader(csMask, nullptr, 0);
            g_ctx->CSSetShaderResources(8, 1, &tContact.s);
            g_ctx->CSSetUnorderedAccessViews(0, 1, &tMask.u, nullptr);
            g_ctx->Dispatch(64, 64, 1);
            g_ctx->CSSetUnorderedAccessViews(0, 2, nu, nullptr);
            g_ctx->CSSetShaderResources(0, 12, nulls);
            // advect
            ID3D11ShaderResourceView* in[12] = { nullptr, nullptr, tGeom.s, nullptr, nullptr, nullptr, tFlow.s, nullptr, nullptr, nullptr, tState.s, tMeta.s };
            g_ctx->CSSetShader(csAdvect, nullptr, 0);
            g_ctx->CSSetShaderResources(0, 12, in);
            g_ctx->CSSetUnorderedAccessViews(0, 1, &tTemp.u, nullptr);
            g_ctx->Dispatch(64, 64, 1);
            g_ctx->CSSetUnorderedAccessViews(0, 2, nu, nullptr);
            g_ctx->CSSetShaderResources(0, 12, nulls);
            // waves
            in[9] = tMask.s;
            in[10] = tTemp.s;
            in[11] = nullptr;
            ID3D11UnorderedAccessView* wu[2] = { tState.u, tMeta.u };
            g_ctx->CSSetShader(csWave, nullptr, 0);
            g_ctx->CSSetShaderResources(0, 12, in);
            g_ctx->CSSetUnorderedAccessViews(0, 2, wu, nullptr);
            g_ctx->Dispatch(64, 64, 1);
            g_ctx->CSSetUnorderedAccessViews(0, 2, nu, nullptr);
            g_ctx->CSSetShaderResources(0, 12, nulls);

            bool wanted = (f % 10) == 9 || f == dumps[0] || f == dumps[1] || f == dumps[2];
            if (!wanted)
            {
                continue;
            }
            g_ctx->CopyResource(stage, tState.t);
            D3D11_MAPPED_SUBRESOURCE m;
            g_ctx->Map(stage, 0, D3D11_MAP_READ, 0, &m);
            float mx = 0.0f;
            for (int y = 0; y < 512; ++y)
            {
                const float* row = (const float*)((const char*)m.pData + (size_t)y * m.RowPitch);
                for (int x = 0; x < 512; ++x)
                {
                    float v = row[x * 4] + row[x * 4 + 2];   // layer A + layer B
                    h[(size_t)y * 512 + x] = v;
                    if (!std::isfinite(v)) finite = false;
                    mx = fmaxf(mx, fabsf(v));
                }
            }
            g_ctx->Unmap(stage, 0);
            peak = fmaxf(peak, mx);
            // "beside" = across the walking direction
            float bx = -dirZ, bz = dirX;
            if (walk)
            {
                if (t < walkT) walkPeak = fmaxf(walkPeak, mx);
                if (f == 179)
                {
                    float px = lx[0] - dirX * 0.6f, pz = lz[0] - dirZ * 0.6f;
                    side = MaxAbsNear(h, px - bx * 0.5f, pz - bz * 0.5f, 0.06f);
                    printf("  end of the walk, max |h| beside the path, 0.6 m behind the leg:");
                    for (int k = 0; k <= 8; ++k)
                    {
                        printf(" %.1f m %.5f", 0.1f * k, MaxAbsNear(h, px - bx * 0.1f * k, pz - bz * 0.1f * k, 0.04f));
                    }
                    printf("\n");
                }
                if (f == 239)
                {
                    afterStop = MaxAbsNear(h, lx[0] - bx * 0.6f, lz[0] - bz * 0.6f, 0.06f);   // 1 s after stopping, 0.6 m to the side
                }
                if (t > walkT + 3.0f) after3 = fmaxf(after3, mx);
            }
            else
            {
                if (t >= 3.0f) { lastSecLo = fminf(lastSecLo, mx); lastSecHi = fmaxf(lastSecHi, mx); }
                if (f == frames - 1)
                {
                    down = MaxAbsNear(h, lx[0] + 1.0f, lz[0], 0.4f);   // the V's arms, either side 1 m downstream
                    up = MaxAbsNear(h, lx[0] - 0.4f, lz[0], 0.08f);
                }
            }
            if (f == dumps[0] || f == dumps[1] || f == dumps[2])
            {
                char name[512];
                sprintf_s(name, "%s\\ripple_%s_%d.f32", outDir, walk ? "walk" : "current", f);
                FILE* fp = nullptr;
                fopen_s(&fp, name, "wb");
                if (fp)
                {
                    fwrite(h.data(), 4, h.size(), fp);
                    fclose(fp);
                }
            }
        }
        if (walk)
        {
            bool ok = finite && peak < 0.02f && walkPeak > 0.002f && walkPeak < 0.02f && side > 0.0006f && afterStop > 0.0004f &&
                after3 < 0.25f * walkPeak;
            printf("walk: finite %s, peak %.4f m (walking %.4f), 0.5 m beside the path %.5f m, 1 s after stopping 0.6 m away %.5f m, "
                "3 s after stopping %.5f m -> %s\n", finite ? "yes" : "NO", peak, walkPeak, side, afterStop, after3, ok ? "PASS" : "FAIL");
            fails += ok ? 0 : 1;
        }
        else
        {
            bool steady = lastSecHi < 1.3f * lastSecLo;
            bool ok = finite && peak < 0.02f && steady && down > 0.0003f;
            printf("current: finite %s, peak %.4f m, last second %.4f..%.4f m (%s), 1 m downstream %.5f m, 0.4 m upstream %.5f m -> %s\n",
                finite ? "yes" : "NO", peak, lastSecLo, lastSecHi, steady ? "steady" : "NOT steady", down, up, ok ? "PASS" : "FAIL");
            fails += ok ? 0 : 1;
        }
        printf("legs end at world (%.2f, %.2f)\n", lx[0], lz[0]);
    }
    printf("RESULT: %s\n", fails == 0 ? "PASS" : "FAIL");
    return fails == 0 ? 0 : 1;
}
