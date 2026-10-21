// Offline test of the water rays' read and write sides (ADR-0037 amendment 35): tests/rt/rt_water_read_cs.hlsl runs
// water_reflect.hlsli's WRtWaterRead / WRtWaterWrite on a synthetic traced frame built the way rt_prep_cs.hlsl writes one (half-res
// grid 80 x 45 of a 160 x 90 frame; extra row: camera rows, projection, centre offset + full-res size, camera - E) and a lamp output
// whose cells carry: a water ray that hit (a = -2, colour = a smooth function of the cell), the open sky (-3, every 7th column), the
// G-buffer's own R1 ray (a = +1, columns 30-34: must be ignored), nothing (above the horizon).
// Checks:
//   read  - a water point seen at a cell's sample pixel reads that cell's colour (the 3 x 3 Gaussian of a linear colour field is
//           its centre) where all 9 cells hit: error < 0.003; a point inside the R1 block reads nothing; a point next to a sky column
//           reads a sky share between 0 and 1.
//   write - only the cells' sample pixels (2q + 1) write; the position comes back bit-exact, the normal within 0.2 degrees,
//           roughness 0.12 -> 15 / 127, the water bit set.
// Build + run: tests\rt\run_rt_water_read.bat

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

static ID3D11Device* g_dev = nullptr;
static ID3D11DeviceContext* g_ctx = nullptr;
static const int W = 80, H = 45, FW = 160, FH = 90;

class CommonInclude : public ID3DInclude
{
public:
    HRESULT STDMETHODCALLTYPE Open(D3D_INCLUDE_TYPE, LPCSTR name, LPCVOID, LPCVOID* data, UINT* bytes) override
    {
        std::string path = std::string("src\\shaders\\common\\") + name;
        FILE* f = fopen(path.c_str(), "rb");
        if (!f) return E_FAIL;
        fseek(f, 0, SEEK_END);
        long n = ftell(f);
        fseek(f, 0, SEEK_SET);
        char* b = (char*)malloc(n);
        fread(b, 1, n, f);
        fclose(f);
        *data = b;
        *bytes = (UINT)n;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE Close(LPCVOID d) override { free((void*)d); return S_OK; }
};

static ID3D11ComputeShader* Cs(const char* entry)
{
    static CommonInclude inc;
    ID3DBlob* b = nullptr;
    ID3DBlob* e = nullptr;
    if (FAILED(D3DCompileFromFile(L"tests\\rt\\rt_water_read_cs.hlsl", nullptr, &inc, entry, "cs_5_0",
            D3DCOMPILE_OPTIMIZATION_LEVEL3 | D3DCOMPILE_WARNINGS_ARE_ERRORS, 0, &b, &e)))
    {
        printf("compile failed %s\n%s\n", entry, e ? (const char*)e->GetBufferPointer() : "");
        return nullptr;
    }
    ID3D11ComputeShader* cs = nullptr;
    g_dev->CreateComputeShader(b->GetBufferPointer(), b->GetBufferSize(), nullptr, &cs);
    return cs;
}

static unsigned short F2H(float f)
{
    unsigned int x;
    memcpy(&x, &f, 4);
    unsigned int sign = (x >> 16) & 0x8000, mant = x & 0x7fffff;
    int exp = (int)((x >> 23) & 0xff) - 127 + 15;
    if (exp <= 0) return (unsigned short)sign;
    if (exp >= 31) return (unsigned short)(sign | 0x7c00);
    return (unsigned short)(sign | (exp << 10) | ((mant + 0x1000) >> 13));
}

static unsigned int Pack2(float a, float b) { return F2H(a) | ((unsigned int)F2H(b) << 16); }

struct V3 { float x, y, z; };
static V3 v3(float x, float y, float z) { V3 r = { x, y, z }; return r; }
static V3 add(V3 a, V3 b) { return v3(a.x + b.x, a.y + b.y, a.z + b.z); }
static V3 mul(V3 a, float s) { return v3(a.x * s, a.y * s, a.z * s); }

template <class T> static ID3D11Buffer* SBuf(const std::vector<T>& v, UINT stride, bool uav, ID3D11ShaderResourceView** srv, ID3D11UnorderedAccessView** u)
{
    D3D11_BUFFER_DESC bd = {};
    bd.ByteWidth = (UINT)(v.size() * sizeof(T));
    bd.BindFlags = D3D11_BIND_SHADER_RESOURCE | (uav ? D3D11_BIND_UNORDERED_ACCESS : 0);
    bd.MiscFlags = D3D11_RESOURCE_MISC_BUFFER_STRUCTURED;
    bd.StructureByteStride = stride;
    D3D11_SUBRESOURCE_DATA sd = { v.data(), 0, 0 };
    ID3D11Buffer* b = nullptr;
    g_dev->CreateBuffer(&bd, &sd, &b);
    if (srv) g_dev->CreateShaderResourceView(b, nullptr, srv);
    if (u) g_dev->CreateUnorderedAccessView(b, nullptr, u);
    return b;
}

static ID3D11Texture2D* Tex(UINT w, UINT h, DXGI_FORMAT f, const void* init, UINT pitch, bool uav, ID3D11ShaderResourceView** srv, ID3D11UnorderedAccessView** u)
{
    D3D11_TEXTURE2D_DESC td = {};
    td.Width = w; td.Height = h; td.MipLevels = 1; td.ArraySize = 1; td.Format = f; td.SampleDesc.Count = 1;
    td.BindFlags = D3D11_BIND_SHADER_RESOURCE | (uav ? D3D11_BIND_UNORDERED_ACCESS : 0);
    D3D11_SUBRESOURCE_DATA sd = { init, pitch, 0 };
    ID3D11Texture2D* t = nullptr;
    g_dev->CreateTexture2D(&td, init ? &sd : nullptr, &t);
    if (srv) g_dev->CreateShaderResourceView(t, nullptr, srv);
    if (u) g_dev->CreateUnorderedAccessView(t, nullptr, u);
    return t;
}

template <class T> static std::vector<T> ReadBack(ID3D11Resource* r, size_t count, UINT rowBytes = 0, UINT rows = 1)
{
    ID3D11Resource* st = nullptr;
    ID3D11Buffer* b = nullptr;
    ID3D11Texture2D* t = nullptr;
    if (SUCCEEDED(r->QueryInterface(__uuidof(ID3D11Buffer), (void**)&b)))
    {
        D3D11_BUFFER_DESC bd = {};
        b->GetDesc(&bd);
        bd.Usage = D3D11_USAGE_STAGING; bd.BindFlags = 0; bd.CPUAccessFlags = D3D11_CPU_ACCESS_READ; bd.MiscFlags = 0; bd.StructureByteStride = 0;
        ID3D11Buffer* s = nullptr;
        g_dev->CreateBuffer(&bd, nullptr, &s);
        st = s;
        b->Release();
    }
    else if (SUCCEEDED(r->QueryInterface(__uuidof(ID3D11Texture2D), (void**)&t)))
    {
        D3D11_TEXTURE2D_DESC td = {};
        t->GetDesc(&td);
        td.Usage = D3D11_USAGE_STAGING; td.BindFlags = 0; td.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        ID3D11Texture2D* s = nullptr;
        g_dev->CreateTexture2D(&td, nullptr, &s);
        st = s;
        t->Release();
    }
    g_ctx->CopyResource(st, r);
    D3D11_MAPPED_SUBRESOURCE m = {};
    g_ctx->Map(st, 0, D3D11_MAP_READ, 0, &m);
    std::vector<T> out(count);
    if (rowBytes == 0)
    {
        memcpy(out.data(), m.pData, count * sizeof(T));
    }
    else
    {
        for (UINT y = 0; y < rows; ++y) memcpy((char*)out.data() + (size_t)y * rowBytes, (const char*)m.pData + (size_t)y * m.RowPitch, rowBytes);
    }
    g_ctx->Unmap(st, 0);
    st->Release();
    return out;
}

int main()
{
    D3D_FEATURE_LEVEL fl = D3D_FEATURE_LEVEL_11_0;
    if (FAILED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, &fl, 1, D3D11_SDK_VERSION, &g_dev, nullptr, &g_ctx))) return 1;
    ID3D11ComputeShader* readCs = Cs("main_read");
    ID3D11ComputeShader* writeCs = Cs("main_write");
    if (!readCs || !writeCs) return 1;

    // the traced frame: camera 3 m above the water (y = 0, world - E), looking 20 degrees down along +z; E = (1000, 0, 2000)
    const float Ex = 1000.0f, Ey = 0.0f, Ez = 2000.0f;
    const float pitch = 20.0f * 3.14159265f / 180.0f;
    V3 right = v3(1, 0, 0), up = v3(0, cosf(pitch), sinf(pitch)), fwd = v3(0, -sinf(pitch), cosf(pitch));
    V3 cam = v3(0.0f, 3.0f, 0.0f);
    const float ty = tanf(30.0f * 3.14159265f / 180.0f), tx = ty * FW / FH;
    std::vector<float> pos((size_t)W * (H + 1) * 4, 0.0f);
    auto setRow = [&](int x, float a, float b, float c, float d) { float* p = &pos[((size_t)H * W + x) * 4]; p[0] = a; p[1] = b; p[2] = c; p[3] = d; };
    setRow(1, right.x, up.x, fwd.x, 0.0f);
    setRow(2, right.y, up.y, fwd.y, 0.0f);
    setRow(3, right.z, up.z, fwd.z, 0.0f);
    setRow(4, tx, ty, 0.0f, 0.0f);
    setRow(5, 0.0f, 0.0f, (float)FW, (float)FH);
    setRow(6, cam.x, cam.y, cam.z, 1.0f);
    // the water point a full-res pixel centre (pf) sees: the view ray meets the plane y = 0 (world - E); false above the horizon
    auto planeAt = [&](float pfx, float pfy, V3* hit) -> bool
    {
        float cx = pfx / FW * 2.0f - 1.0f, cy = 1.0f - pfy / FH * 2.0f;
        V3 d = add(add(mul(right, cx * tx), mul(up, cy * ty)), fwd);
        if (d.y >= -1e-4f) return false;
        float t = -cam.y / d.y;
        if (t > 400.0f) return false;
        *hit = add(cam, mul(d, t));
        return true;
    };
    // the lamp output: what each cell's ray brought
    std::vector<unsigned int> lamp((size_t)W * H * 4, 0u);
    std::vector<int> kind((size_t)W * H, 0);   // 0 none, 1 water hit, 2 water sky, 3 G-buffer R1
    auto colourOf = [](int qx, int qy) { return v3(0.1f + 0.8f * qx / W, 0.1f + 0.8f * qy / H, 0.5f); };
    for (int qy = 0; qy < H; ++qy)
        for (int qx = 0; qx < W; ++qx)
        {
            V3 h;
            size_t i = (size_t)qy * W + qx;
            if (!planeAt(2.0f * qx + 1.5f, 2.0f * qy + 1.5f, &h)) continue;
            int k = (qx >= 30 && qx <= 34) ? 3 : (qx % 7 == 0 ? 2 : 1);
            kind[i] = k;
            V3 c = k == 3 ? v3(1, 0, 0) : colourOf(qx, qy);
            float a = k == 1 ? -2.0f : (k == 2 ? -3.0f : 1.0f);
            lamp[i * 4 + 2] = Pack2(k == 2 ? 0.0f : c.x, k == 2 ? 0.0f : c.y);
            lamp[i * 4 + 3] = Pack2(k == 2 ? 0.0f : c.z, a);
        }
    ID3D11ShaderResourceView* lampSrv = nullptr;
    ID3D11ShaderResourceView* posSrv = nullptr;
    Tex(W, H, DXGI_FORMAT_R32G32B32A32_UINT, lamp.data(), W * 16, false, &lampSrv, nullptr);
    Tex(W, H + 1, DXGI_FORMAT_R32G32B32A32_FLOAT, pos.data(), W * 16, false, &posSrv, nullptr);
    // test points: every cell's sample pixel centre on the water (absolute world)
    std::vector<float> pts;
    std::vector<int> ptCell;
    for (int qy = 0; qy < H; ++qy)
        for (int qx = 0; qx < W; ++qx)
        {
            V3 h;
            if (!planeAt(2.0f * qx + 1.5f, 2.0f * qy + 1.5f, &h)) continue;
            pts.push_back(h.x + Ex); pts.push_back(h.y + Ey); pts.push_back(h.z + Ez); pts.push_back(1.0f);
            ptCell.push_back(qy * W + qx);
        }
    const size_t np = ptCell.size();
    ID3D11ShaderResourceView* ptSrv = nullptr;
    SBuf(pts, 16, false, &ptSrv, nullptr);
    std::vector<float> zeros(np * 4, 0.0f);
    ID3D11UnorderedAccessView* uA = nullptr;
    ID3D11UnorderedAccessView* uB = nullptr;
    ID3D11Buffer* bA = SBuf(zeros, 16, true, nullptr, &uA);
    ID3D11Buffer* bB = SBuf(zeros, 16, true, nullptr, &uB);
    float cb[8] = { Ex, Ey, Ez, 1.0f, (float)W, (float)H, 1.0f, 0.12f };
    D3D11_BUFFER_DESC cd = {};
    cd.ByteWidth = 32;
    cd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    D3D11_SUBRESOURCE_DATA csd = { cb, 0, 0 };
    ID3D11Buffer* cbuf = nullptr;
    g_dev->CreateBuffer(&cd, &csd, &cbuf);
    g_ctx->CSSetConstantBuffers(10, 1, &cbuf);
    g_ctx->CSSetShaderResources(0, 1, &ptSrv);
    ID3D11ShaderResourceView* rt2[2] = { lampSrv, posSrv };
    g_ctx->CSSetShaderResources(29, 2, rt2);
    ID3D11UnorderedAccessView* uab[2] = { uA, uB };
    g_ctx->CSSetUnorderedAccessViews(0, 2, uab, nullptr);
    g_ctx->CSSetShader(readCs, nullptr, 0);
    g_ctx->Dispatch((UINT)((np + 63) / 64), 1, 1);
    ID3D11UnorderedAccessView* nu[2] = {};
    g_ctx->CSSetUnorderedAccessViews(0, 2, nu, nullptr);
    std::vector<float> A = ReadBack<float>(bA, np * 4), B = ReadBack<float>(bB, np * 4);

    bool ok = true;
    double errMax = 0.0, errSum = 0.0;
    int nInterior = 0, nR1Read = 0, nR1 = 0, nSkyMixed = 0, nSkyAdj = 0;
    for (size_t p = 0; p < np; ++p)
    {
        int cell = ptCell[p], qx = cell % W, qy = cell / W;
        bool all9 = qx > 0 && qy > 0 && qx < W - 1 && qy < H - 1;
        for (int oy = -1; oy <= 1 && all9; ++oy)
            for (int ox = -1; ox <= 1 && all9; ++ox)
                all9 = kind[(size_t)(qy + oy) * W + qx + ox] == 1;
        if (all9)
        {
            V3 c = colourOf(qx, qy);
            double e = fabs(A[p * 4] - c.x) + fabs(A[p * 4 + 1] - c.y) + fabs(A[p * 4 + 2] - c.z);
            if (B[p * 4 + 1] < 0.5 || fabs(A[p * 4 + 3] - 1.0) > 1e-3) e = 9.0;
            errMax = std::fmax(errMax, e);
            errSum += e;
            ++nInterior;
        }
        if (qx == 32 && kind[cell] == 3 && qy > 0 && qy < H - 1)
        {
            ++nR1;
            if (B[p * 4 + 1] > 0.5) ++nR1Read;
        }
        if (kind[cell] == 1 && (qx % 7 == 1) && qx > 0 && qx < 29 && qy > 0 && qy < H - 1 && kind[(size_t)(qy - 1) * W + qx] == 1)
        {
            ++nSkyAdj;
            if (B[p * 4] > 0.02 && B[p * 4] < 0.98) ++nSkyMixed;
        }
    }
    printf("read: %d interior water points, colour error mean %.5f max %.5f; R1 block points read as water %d of %d; sky share mixed next to a sky column %d of %d\n",
        nInterior, nInterior ? errSum / nInterior : 0.0, errMax, nR1Read, nR1, nSkyMixed, nSkyAdj);
    if (nInterior < 200 || errMax > 0.003) ok = false;
    if (nR1 == 0 || nR1Read != 0) ok = false;
    if (nSkyAdj == 0 || nSkyMixed != nSkyAdj) ok = false;

    // write side: every pixel of the 2W x 2H image tries; only (2q + 1, 2q + 1) may write
    std::vector<unsigned int> wz((size_t)W * H * 4, 0u);
    ID3D11UnorderedAccessView* wu = nullptr;
    ID3D11Texture2D* wt = Tex(W, H, DXGI_FORMAT_R32G32B32A32_UINT, wz.data(), W * 16, true, nullptr, &wu);
    g_ctx->CSSetUnorderedAccessViews(6, 1, &wu, nullptr);
    g_ctx->CSSetShader(writeCs, nullptr, 0);
    g_ctx->Dispatch(2 * W / 8, (2 * H + 7) / 8, 1);
    ID3D11UnorderedAccessView* n1 = nullptr;
    g_ctx->CSSetUnorderedAccessViews(6, 1, &n1, nullptr);
    std::vector<unsigned int> wr = ReadBack<unsigned int>(wt, (size_t)W * H * 4, W * 16, H);
    int posBad = 0, nrmBad = 0, flagBad = 0, written = 0;
    double angMax = 0.0;
    for (int qy = 0; qy < H; ++qy)
        for (int qx = 0; qx < W; ++qx)
        {
            const unsigned int* v = &wr[((size_t)qy * W + qx) * 4];
            int px = 2 * qx + 1, py = 2 * qy + 1;
            if (px >= 2 * W || py >= 2 * H) continue;
            ++written;
            float wx = 1000.0f + px * 0.01f, wy = 2.0f, wzz = 2000.0f + py * 0.01f;
            float gx, gy, gz;
            memcpy(&gx, &v[0], 4); memcpy(&gy, &v[1], 4); memcpy(&gz, &v[2], 4);
            if (fabsf(gx - wx) > 1e-3f || gy != wy || fabsf(gz - wzz) > 1e-3f) ++posBad;
            if ((v[3] >> 31) != 1u || ((v[3] >> 24) & 127u) != 15u) ++flagBad;
            float ox = (float)(v[3] & 0xfffu) * (2.0f / 4095.0f) - 1.0f, oy = (float)((v[3] >> 12) & 0xfffu) * (2.0f / 4095.0f) - 1.0f;
            float nz = 1.0f - fabsf(ox) - fabsf(oy), nx = ox, ny = oy;
            if (nz < 0.0f)
            {
                nx = (1.0f - fabsf(oy)) * (ox >= 0.0f ? 1.0f : -1.0f);
                ny = (1.0f - fabsf(ox)) * (oy >= 0.0f ? 1.0f : -1.0f);
            }
            float l = sqrtf(nx * nx + ny * ny + nz * nz);
            nx /= l; ny /= l; nz /= l;
            float ex = 0.1f * sinf(px * 0.3f), ez = 0.1f * cosf(py * 0.2f), el = sqrtf(ex * ex + 1.0f + ez * ez);
            double dotv = (nx * ex + ny * 1.0f + nz * ez) / el;
            double ang = acos(std::fmin(1.0, dotv)) * 180.0 / 3.14159265;
            angMax = std::fmax(angMax, ang);
            if (ang > 0.2) ++nrmBad;
        }
    printf("write: %d cells written, position errors %d, normal errors %d (worst %.3f deg), flag / roughness errors %d\n", written,
        posBad, nrmBad, angMax, flagBad);
    if (written < W * H - W || posBad || nrmBad || flagBad) ok = false;
    printf("RESULT: %s\n", ok ? "PASS" : "FAIL");
    return ok ? 0 : 1;
}
