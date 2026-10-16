#define _CRT_SECURE_NO_WARNINGS
#define NOMINMAX
// GPU cost of in-game strand hair (side project "Snake's hair", plan in analysis/hair_strands_plan.md), measured on this
// machine's GPU with D3D11 timestamp queries. Input: the strand prototype's strands (tests/hair_strands.py --export, view
// space, the close-up of capture materials-frame2406) and that frame's depth (reversed-Z, from tools/rdc_export_hair.py).
//
// Per frame, as the game version would do it:
//   1. place  (compute): every strand point rebuilt from its hair-card triangle (3 vertices x barycentrics) + offset
//   2. shadow (compute): every point splatted into a light-space deep opacity grid (512 x 512 x 8, atomic adds)
//   3. draw: every segment as a 1-pixel ribbon (vertex pulling, 6 vertices), depth-tested against the frame, hair shading
//      with the costs of the real one: hair texture, 4 shadow-map comparison taps, deep opacity lookup, ambient load,
//      Kajiya-Kay R / TRT / TT lobes; alpha-blended into an RGBA16F target
// Variants: all points / resampled to N points per strand, a fraction of the strands, the head moved back (fewer pixels).
// Usage: hair_strand_bench.exe <strands_bench.bin> <bald combine_t11.bin>
#include <windows.h>
#include <d3d11.h>
#include <d3dcompiler.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <algorithm>
#include <vector>

#pragma comment(lib, "d3d11.lib")
#pragma comment(lib, "d3dcompiler.lib")
#pragma comment(lib, "dxgi.lib")

static const int W = 1920, H = 1080;

struct Pt
{
    float pos[3], nrm[3], uv[2], op;
};

static const char kHlsl[] =
    "struct Pt { float3 pos; float3 nrm; float2 uv; float op; };\n"
    "StructuredBuffer<Pt> g_pts : register(t0);\n"
    "StructuredBuffer<uint> g_seg : register(t1);\n"
    "Texture2D g_hair : register(t2);\n"
    "Texture2D g_shadowMap : register(t3);\n"
    "Texture2DArray g_deep : register(t4);\n"
    "Texture2D g_ambient : register(t5);\n"
    "SamplerState g_lin : register(s0);\n"
    "SamplerComparisonState g_cmp : register(s1);\n"
    "cbuffer C : register(b0) { float4x4 g_proj; float4 g_light; float4 g_sun; float4 g_offset; float4 g_shadowRow[3]; };\n"
    "struct V { float4 pos : SV_Position; float3 vp : P; float3 t : T; float3 n : N; float2 uv : UV; float op : OP; };\n"
    "V vs_main(uint vid : SV_VertexID)\n"
    "{\n"
    "    uint seg = vid / 6, c = vid % 6;\n"
    "    uint i0 = g_seg[seg];\n"
    "    Pt a = g_pts[i0], b = g_pts[i0 + 1];\n"
    "    float3 pa = a.pos + g_offset.xyz, pb = b.pos + g_offset.xyz;\n"
    "    float4 ca = mul(g_proj, float4(pa, 1)), cb = mul(g_proj, float4(pb, 1));\n"
    "    float2 sa = ca.xy / ca.w, sb = cb.xy / cb.w;\n"
    "    float2 d = (sb - sa) * float2(1920, 1080);\n"
    "    float2 nrm = normalize(float2(-d.y, d.x) + 1e-6) / float2(1920, 1080);   // 1 px wide\n"
    "    bool useB = (c == 1 || c == 2 || c == 4);\n"
    "    float side = (c == 0 || c == 1 || c == 3) ? -1.0 : 1.0;\n"
    "    float4 cp = useB ? cb : ca;\n"
    "    cp.xy += nrm * side * cp.w;\n"
    "    V o;\n"
    "    o.pos = cp;\n"
    "    o.vp = useB ? pb : pa;\n"
    "    o.t = normalize(pb - pa + 1e-7);\n"
    "    o.n = useB ? b.nrm : a.nrm;\n"
    "    o.uv = useB ? b.uv : a.uv;\n"
    "    o.op = useB ? b.op : a.op;\n"
    "    return o;\n"
    "}\n"
    "float KK(float3 T, float3 H, float n) { float th = dot(T, H); float s = saturate(th + 1);\n"
    "    return s * s * (3 - 2 * s) * pow(sqrt(saturate(1 - th * th)), n); }\n"
    "float4 ps_main(V i) : SV_Target\n"
    "{\n"
    "    float3 L = g_light.xyz, V = -normalize(i.vp), H = normalize(L + V);\n"
    "    float4 hair = g_hair.Sample(g_lin, i.uv);\n"
    "    float shift = hair.a * 2 - 1;\n"
    "    float3 T1 = normalize(i.t + (shift * 0.15 - 0.07) * i.n), T2 = normalize(i.t + (shift * 0.15 + 0.12) * i.n);\n"
    "    float3 sp = float3(dot(g_shadowRow[0].xyz, i.vp), dot(g_shadowRow[1].xyz, i.vp), dot(g_shadowRow[2].xyz, i.vp)) * 0.5 + 0.5;\n"
    "    float sh = 0;\n"
    "    [unroll] for (int k = 0; k < 4; ++k)\n"
    "        sh += g_shadowMap.SampleCmpLevelZero(g_cmp, sp.xy + float2(k & 1, k >> 1) * (1.0 / 4096), sp.z);\n"
    "    sh *= 0.25;\n"
    "    float deep = g_deep.SampleLevel(g_lin, float3(sp.xy, sp.z * 8), 0).r;\n"
    "    float shadow = sh * exp(-0.3 * deep);\n"
    "    float3 amb = g_ambient.Load(int3(i.pos.xy, 0)).rgb;\n"
    "    float tl = dot(i.t, L);\n"
    "    float diff = sqrt(saturate(1 - tl * tl)) * saturate(dot(i.n, L) * 0.5 + 0.5);\n"
    "    float R = 0.2 * KK(T1, H, 60), TRT = 0.6 * KK(T2, H, 15);\n"
    "    float TT = pow(saturate(-dot(V, L)), 6) * 1.2;\n"
    "    float3 c = hair.rgb * (amb + g_sun.rgb * diff * shadow) + g_sun.rgb * shadow * (R + TRT * hair.rgb) + g_sun.rgb * TT * hair.rgb;\n"
    "    return float4(c, i.op * 0.9);\n"
    "}\n"
    "struct Card { float3 p; };\n"
    "RWStructuredBuffer<Pt> g_out : register(u0);\n"
    "StructuredBuffer<float4> g_tri : register(t6);   // per point: 3 card vertices (xyz) + barycentrics packed\n"
    "[numthreads(256, 1, 1)] void cs_place(uint3 id : SV_DispatchThreadID)\n"
    "{\n"
    "    uint n, s; g_pts.GetDimensions(n, s);\n"
    "    if (id.x >= n) return;\n"
    "    float4 a = g_tri[id.x * 3], b = g_tri[id.x * 3 + 1], c = g_tri[id.x * 3 + 2];\n"
    "    Pt p = g_pts[id.x];\n"
    "    p.pos = a.xyz * a.w + b.xyz * b.w + c.xyz * c.w + p.nrm * 0.001;\n"
    "    g_out[id.x] = p;\n"
    "}\n"
    "RWTexture2DArray<uint> g_deepOut : register(u1);\n"
    "[numthreads(256, 1, 1)] void cs_deep(uint3 id : SV_DispatchThreadID)\n"
    "{\n"
    "    uint n, s; g_pts.GetDimensions(n, s);\n"
    "    if (id.x >= n) return;\n"
    "    float3 v = g_pts[id.x].pos;\n"
    "    float3 sp = float3(dot(g_shadowRow[0].xyz, v), dot(g_shadowRow[1].xyz, v), dot(g_shadowRow[2].xyz, v)) * 0.5 + 0.5;\n"
    "    uint3 cell = uint3(saturate(sp.xy) * 511, min(uint(saturate(sp.z) * 8), 7));\n"
    "    InterlockedAdd(g_deepOut[cell], 64);\n"
    "}\n";

static ID3DBlob* compile(const char* entry, const char* target)
{
    ID3DBlob* b = NULL;
    ID3DBlob* e = NULL;
    if (FAILED(D3DCompile(kHlsl, sizeof(kHlsl) - 1, "bench", NULL, NULL, entry, target, D3DCOMPILE_OPTIMIZATION_LEVEL3, 0,
            &b, &e)))
    {
        printf("compile %s: %s\n", entry, e ? (const char*)e->GetBufferPointer() : "?");
        exit(1);
    }
    return b;
}

static std::vector<char> read_file(const char* path)
{
    std::vector<char> d;
    FILE* f = fopen(path, "rb");
    if (!f) return d;
    fseek(f, 0, SEEK_END);
    d.resize((size_t)ftell(f));
    fseek(f, 0, SEEK_SET);
    fread(d.data(), 1, d.size(), f);
    fclose(f);
    return d;
}

struct Strands
{
    std::vector<Pt> pts;
    std::vector<uint32_t> seg;   // first point of each segment
};

// Every strand resampled to n points by arc length (0 = keep as traced), keeping every `stride`-th strand.
static Strands build(const std::vector<int>& first, const std::vector<Pt>& src, int n, int stride)
{
    Strands s;
    for (size_t k = 0; k < first.size(); k += stride)
    {
        int a = first[k], b = (k + 1 < first.size()) ? first[k + 1] : (int)src.size();
        if (b - a < 2) continue;
        uint32_t base = (uint32_t)s.pts.size();
        if (n <= 0)
        {
            for (int i = a; i < b; ++i) s.pts.push_back(src[i]);
        }
        else
        {
            std::vector<float> acc(1, 0.0f);
            for (int i = a + 1; i < b; ++i)
            {
                float dx = src[i].pos[0] - src[i - 1].pos[0], dy = src[i].pos[1] - src[i - 1].pos[1],
                      dz = src[i].pos[2] - src[i - 1].pos[2];
                acc.push_back(acc.back() + sqrtf(dx * dx + dy * dy + dz * dz));
            }
            for (int j = 0; j < n; ++j)
            {
                float t = acc.back() * j / (n - 1);
                int i = (int)(std::upper_bound(acc.begin(), acc.end(), t) - acc.begin());
                i = std::min(std::max(i, 1), b - a - 1);
                float f = (t - acc[i - 1]) / std::max(acc[i] - acc[i - 1], 1e-9f);
                Pt p = src[a + i - 1], q = src[a + i], r;
                for (int c = 0; c < 3; ++c) r.pos[c] = p.pos[c] + (q.pos[c] - p.pos[c]) * f;
                for (int c = 0; c < 3; ++c) r.nrm[c] = p.nrm[c];
                r.uv[0] = p.uv[0];
                r.uv[1] = p.uv[1];
                r.op = p.op + (q.op - p.op) * f;
                s.pts.push_back(r);
            }
        }
        uint32_t cnt = (uint32_t)s.pts.size() - base;
        for (uint32_t i = 0; i + 1 < cnt; ++i) s.seg.push_back(base + i);
    }
    return s;
}

template <class T>
static ID3D11ShaderResourceView* sbuf(ID3D11Device* dev, const std::vector<T>& v, ID3D11Buffer** outBuf, bool uav)
{
    D3D11_BUFFER_DESC bd = {};
    bd.ByteWidth = (UINT)(v.size() * sizeof(T));
    bd.Usage = D3D11_USAGE_DEFAULT;
    bd.BindFlags = D3D11_BIND_SHADER_RESOURCE | (uav ? D3D11_BIND_UNORDERED_ACCESS : 0);
    bd.MiscFlags = D3D11_RESOURCE_MISC_BUFFER_STRUCTURED;
    bd.StructureByteStride = sizeof(T);
    D3D11_SUBRESOURCE_DATA init = { v.data(), 0, 0 };
    ID3D11Buffer* b = NULL;
    dev->CreateBuffer(&bd, &init, &b);
    ID3D11ShaderResourceView* srv = NULL;
    dev->CreateShaderResourceView(b, NULL, &srv);
    if (outBuf) *outBuf = b; else b->Release();
    return srv;
}

static ID3D11ShaderResourceView* tex2d(ID3D11Device* dev, int w, int h, int slices, DXGI_FORMAT fmt, const void* data, int pitch)
{
    D3D11_TEXTURE2D_DESC d = {};
    d.Width = w;
    d.Height = h;
    d.MipLevels = 1;
    d.ArraySize = slices;
    d.Format = fmt;
    d.SampleDesc.Count = 1;
    d.Usage = D3D11_USAGE_DEFAULT;
    d.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    std::vector<D3D11_SUBRESOURCE_DATA> init(slices, { data, (UINT)pitch, (UINT)(pitch * h) });
    ID3D11Texture2D* t = NULL;
    dev->CreateTexture2D(&d, data ? init.data() : NULL, &t);
    ID3D11ShaderResourceView* srv = NULL;
    dev->CreateShaderResourceView(t, NULL, &srv);
    t->Release();
    return srv;
}

int main(int argc, char** argv)
{
    if (argc < 3)
    {
        printf("usage: hair_strand_bench <strands_bench.bin> <bald combine_t11.bin>\n");
        return 1;
    }
    std::vector<char> raw = read_file(argv[1]);
    std::vector<char> depthRaw = read_file(argv[2]);
    if (raw.size() < 8 || depthRaw.size() != (size_t)W * H * 8)
    {
        printf("missing input\n");
        return 1;
    }
    const int* hdr = (const int*)raw.data();
    int nStr = hdr[0], nPts = hdr[1];
    std::vector<int> first(hdr + 2, hdr + 2 + nStr);
    const Pt* p0 = (const Pt*)(hdr + 2 + nStr);
    std::vector<Pt> src(p0, p0 + nPts);
    float proj[16];
    memcpy(proj, (const char*)(p0 + nPts), sizeof(proj));
    std::vector<float> depth((size_t)W * H);
    for (size_t i = 0; i < depth.size(); ++i) depth[i] = ((const float*)depthRaw.data())[i * 2];

    // the GPU the game runs on: on a laptop with two GPUs, the one with the most dedicated memory (not the default adapter)
    IDXGIFactory1* fac = NULL;
    CreateDXGIFactory1(__uuidof(IDXGIFactory1), (void**)&fac);
    IDXGIAdapter1* best = NULL;
    SIZE_T bestMem = 0;
    IDXGIAdapter1* a1 = NULL;
    for (UINT i = 0; fac && fac->EnumAdapters1(i, &a1) != DXGI_ERROR_NOT_FOUND; ++i)
    {
        DXGI_ADAPTER_DESC1 d1;
        a1->GetDesc1(&d1);
        if (!(d1.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) && d1.DedicatedVideoMemory > bestMem)
        {
            if (best) best->Release();
            best = a1;
            bestMem = d1.DedicatedVideoMemory;
        }
        else
        {
            a1->Release();
        }
    }
    ID3D11Device* dev = NULL;
    ID3D11DeviceContext* ctx = NULL;
    D3D11CreateDevice(best, best ? D3D_DRIVER_TYPE_UNKNOWN : D3D_DRIVER_TYPE_HARDWARE, NULL, 0, NULL, 0, D3D11_SDK_VERSION,
        &dev, NULL, &ctx);
    if (!dev) { printf("no device\n"); return 1; }
    IDXGIDevice* xd = NULL;
    dev->QueryInterface(__uuidof(IDXGIDevice), (void**)&xd);
    IDXGIAdapter* ad = NULL;
    xd->GetAdapter(&ad);
    DXGI_ADAPTER_DESC adesc;
    ad->GetDesc(&adesc);
    printf("GPU: %ls (%zu MB dedicated)\n", adesc.Description, adesc.DedicatedVideoMemory >> 20);

    ID3DBlob* b;
    ID3D11VertexShader* vs; b = compile("vs_main", "vs_5_0"); dev->CreateVertexShader(b->GetBufferPointer(), b->GetBufferSize(), NULL, &vs);
    ID3D11PixelShader* ps; b = compile("ps_main", "ps_5_0"); dev->CreatePixelShader(b->GetBufferPointer(), b->GetBufferSize(), NULL, &ps);
    ID3D11ComputeShader* csPlace; b = compile("cs_place", "cs_5_0"); dev->CreateComputeShader(b->GetBufferPointer(), b->GetBufferSize(), NULL, &csPlace);
    ID3D11ComputeShader* csDeep; b = compile("cs_deep", "cs_5_0"); dev->CreateComputeShader(b->GetBufferPointer(), b->GetBufferSize(), NULL, &csDeep);

    // frame-sized targets: colour RGBA16F (the scene before the combine), the frame's own depth (reversed-Z)
    D3D11_TEXTURE2D_DESC td = {};
    td.Width = W; td.Height = H; td.MipLevels = 1; td.ArraySize = 1; td.SampleDesc.Count = 1; td.Usage = D3D11_USAGE_DEFAULT;
    td.Format = DXGI_FORMAT_R16G16B16A16_FLOAT; td.BindFlags = D3D11_BIND_RENDER_TARGET;
    ID3D11Texture2D* rt; dev->CreateTexture2D(&td, NULL, &rt);
    ID3D11RenderTargetView* rtv; dev->CreateRenderTargetView(rt, NULL, &rtv);
    td.Format = DXGI_FORMAT_D32_FLOAT; td.BindFlags = D3D11_BIND_DEPTH_STENCIL;
    D3D11_SUBRESOURCE_DATA di = { depth.data(), W * 4, 0 };
    ID3D11Texture2D* dt; dev->CreateTexture2D(&td, &di, &dt);
    ID3D11DepthStencilView* dsv; dev->CreateDepthStencilView(dt, NULL, &dsv);
    D3D11_DEPTH_STENCIL_DESC dsd = {};
    dsd.DepthEnable = TRUE; dsd.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ZERO; dsd.DepthFunc = D3D11_COMPARISON_GREATER_EQUAL;
    ID3D11DepthStencilState* dss; dev->CreateDepthStencilState(&dsd, &dss);
    D3D11_BLEND_DESC bld = {};
    bld.RenderTarget[0].BlendEnable = TRUE;
    bld.RenderTarget[0].SrcBlend = D3D11_BLEND_SRC_ALPHA; bld.RenderTarget[0].DestBlend = D3D11_BLEND_INV_SRC_ALPHA;
    bld.RenderTarget[0].BlendOp = D3D11_BLEND_OP_ADD; bld.RenderTarget[0].SrcBlendAlpha = D3D11_BLEND_ONE;
    bld.RenderTarget[0].DestBlendAlpha = D3D11_BLEND_INV_SRC_ALPHA; bld.RenderTarget[0].BlendOpAlpha = D3D11_BLEND_OP_ADD;
    bld.RenderTarget[0].RenderTargetWriteMask = 15;
    ID3D11BlendState* bs; dev->CreateBlendState(&bld, &bs);
    D3D11_RASTERIZER_DESC rd = {}; rd.FillMode = D3D11_FILL_SOLID; rd.CullMode = D3D11_CULL_NONE; rd.DepthClipEnable = TRUE;
    ID3D11RasterizerState* rs; dev->CreateRasterizerState(&rd, &rs);

    // stand-ins with the real sizes: hair texture 512x1024 RGBA8, shadow atlas 4096^2 (Fox's is 8192^2 R32),
    // deep opacity 512x512x8, ambient 1920x1080 RGBA16F
    std::vector<uint32_t> noise(512 * 1024);
    for (size_t i = 0; i < noise.size(); ++i) noise[i] = (uint32_t)(i * 2654435761u);
    ID3D11ShaderResourceView* hairSrv = tex2d(dev, 512, 1024, 1, DXGI_FORMAT_R8G8B8A8_UNORM, noise.data(), 512 * 4);
    std::vector<float> sm((size_t)4096 * 4096, 0.5f);
    ID3D11ShaderResourceView* smSrv = tex2d(dev, 4096, 4096, 1, DXGI_FORMAT_R32_FLOAT, sm.data(), 4096 * 4);
    std::vector<uint16_t> amb((size_t)W * H * 4, 0x3400);
    ID3D11ShaderResourceView* ambSrv = tex2d(dev, W, H, 1, DXGI_FORMAT_R16G16B16A16_FLOAT, amb.data(), W * 8);
    D3D11_TEXTURE2D_DESC dd = {};
    dd.Width = 512; dd.Height = 512; dd.MipLevels = 1; dd.ArraySize = 8; dd.SampleDesc.Count = 1; dd.Usage = D3D11_USAGE_DEFAULT;
    dd.Format = DXGI_FORMAT_R32_UINT; dd.BindFlags = D3D11_BIND_UNORDERED_ACCESS | D3D11_BIND_SHADER_RESOURCE;
    ID3D11Texture2D* deepTex; dev->CreateTexture2D(&dd, NULL, &deepTex);
    ID3D11UnorderedAccessView* deepUav; dev->CreateUnorderedAccessView(deepTex, NULL, &deepUav);
    std::vector<float> deepF((size_t)512 * 512, 0.0f);
    ID3D11ShaderResourceView* deepSrv = tex2d(dev, 512, 512, 8, DXGI_FORMAT_R32_FLOAT, deepF.data(), 512 * 4);
    D3D11_SAMPLER_DESC sd = {};
    sd.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR; sd.AddressU = sd.AddressV = sd.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
    sd.MaxLOD = D3D11_FLOAT32_MAX;
    ID3D11SamplerState* lin; dev->CreateSamplerState(&sd, &lin);
    sd.Filter = D3D11_FILTER_COMPARISON_MIN_MAG_LINEAR_MIP_POINT; sd.ComparisonFunc = D3D11_COMPARISON_LESS_EQUAL;
    ID3D11SamplerState* cmp; dev->CreateSamplerState(&sd, &cmp);

    struct Cb { float proj[16]; float light[4]; float sun[4]; float offset[4]; float shadowRow[12]; } cbv = {};
    for (int r = 0; r < 4; ++r) for (int c = 0; c < 4; ++c) cbv.proj[c * 4 + r] = proj[r * 4 + c];   // HLSL column-major
    float L[3] = { -0.60f, 0.55f, -0.55f };
    float ln = sqrtf(L[0] * L[0] + L[1] * L[1] + L[2] * L[2]);
    for (int i = 0; i < 3; ++i) cbv.light[i] = L[i] / ln;
    cbv.sun[0] = 1.24f; cbv.sun[1] = 1.19f; cbv.sun[2] = 1.12f;
    float rows[12] = { 4, 0, 0, 0, 0, 4, 0, 0, 0, 0, 2, 0 };   // a light-space box round the head
    memcpy(cbv.shadowRow, rows, sizeof(rows));
    D3D11_BUFFER_DESC cbd = { sizeof(Cb), D3D11_USAGE_DEFAULT, D3D11_BIND_CONSTANT_BUFFER, 0, 0, 0 };
    D3D11_SUBRESOURCE_DATA ci = { &cbv, 0, 0 };
    ID3D11Buffer* cb; dev->CreateBuffer(&cbd, &ci, &cb);

    D3D11_QUERY_DESC qd = { D3D11_QUERY_TIMESTAMP_DISJOINT, 0 };
    ID3D11Query* disj; dev->CreateQuery(&qd, &disj);
    qd.Query = D3D11_QUERY_TIMESTAMP;
    ID3D11Query* ts[4];
    for (int i = 0; i < 4; ++i) dev->CreateQuery(&qd, &ts[i]);

    struct Variant { const char* name; int resample; int stride; float back; };
    Variant variants[] = {
        { "close-up, all points (as traced)", 0, 1, 0.0f },
        { "close-up, 16 points per strand", 16, 1, 0.0f },
        { "close-up, 16 points, half the strands", 16, 2, 0.0f },
        { "close-up, 12 points, a third of the strands", 12, 3, 0.0f },
        { "head 2.5 m away (normal play), 16 points, all", 16, 1, 1.7f },
        { "head 6 m away, 8 points, a quarter", 8, 4, 5.2f },
    };
    printf("\n%-48s %9s %9s | %7s %7s %7s %7s\n", "variant", "strands", "segments", "place", "shadow", "draw", "total");
    for (const Variant& v : variants)
    {
        Strands s = build(first, src, v.resample, v.stride);
        ID3D11Buffer* ptBuf = NULL;
        ID3D11ShaderResourceView* ptSrv = sbuf(dev, s.pts, &ptBuf, false);
        ID3D11ShaderResourceView* segSrv = sbuf(dev, s.seg, NULL, false);
        std::vector<float> tri(s.pts.size() * 12);
        for (size_t i = 0; i < s.pts.size(); ++i)
            for (int k = 0; k < 3; ++k)
            {
                memcpy(&tri[(i * 3 + k) * 4], s.pts[i].pos, 12);
                tri[(i * 3 + k) * 4 + 3] = 1.0f / 3.0f;
            }
        ID3D11ShaderResourceView* triSrv = sbuf(dev, tri, NULL, false);
        D3D11_BUFFER_DESC ob = {};
        ob.ByteWidth = (UINT)(s.pts.size() * sizeof(Pt)); ob.Usage = D3D11_USAGE_DEFAULT;
        ob.BindFlags = D3D11_BIND_UNORDERED_ACCESS; ob.MiscFlags = D3D11_RESOURCE_MISC_BUFFER_STRUCTURED;
        ob.StructureByteStride = sizeof(Pt);
        ID3D11Buffer* outBuf; dev->CreateBuffer(&ob, NULL, &outBuf);
        ID3D11UnorderedAccessView* outUav; dev->CreateUnorderedAccessView(outBuf, NULL, &outUav);
        cbv.offset[2] = v.back;
        ctx->UpdateSubresource(cb, 0, NULL, &cbv, 0, 0);

        std::vector<double> tp, tsh, tdr;
        for (int frame = 0; frame < 120; ++frame)
        {
            ctx->Begin(disj);
            ctx->End(ts[0]);
            ID3D11ShaderResourceView* csIn[7] = { ptSrv, NULL, NULL, NULL, NULL, NULL, triSrv };
            ctx->CSSetShaderResources(0, 7, csIn);
            ctx->CSSetConstantBuffers(0, 1, &cb);
            ctx->CSSetShader(csPlace, NULL, 0);
            ctx->CSSetUnorderedAccessViews(0, 1, &outUav, NULL);
            ctx->Dispatch((UINT)((s.pts.size() + 255) / 256), 1, 1);
            ctx->End(ts[1]);
            ID3D11UnorderedAccessView* none = NULL;
            ctx->CSSetUnorderedAccessViews(0, 1, &none, NULL);
            const UINT zero[4] = { 0, 0, 0, 0 };
            ctx->ClearUnorderedAccessViewUint(deepUav, zero);
            ctx->CSSetShader(csDeep, NULL, 0);
            ctx->CSSetUnorderedAccessViews(1, 1, &deepUav, NULL);
            ctx->Dispatch((UINT)((s.pts.size() + 255) / 256), 1, 1);
            ctx->CSSetUnorderedAccessViews(1, 1, &none, NULL);
            ctx->End(ts[2]);
            const float clr[4] = { 0, 0, 0, 0 };
            ctx->ClearRenderTargetView(rtv, clr);
            ctx->OMSetRenderTargets(1, &rtv, dsv);
            ctx->OMSetDepthStencilState(dss, 0);
            ctx->OMSetBlendState(bs, NULL, 0xffffffff);
            ctx->RSSetState(rs);
            D3D11_VIEWPORT vp = { 0, 0, (float)W, (float)H, 0, 1 };
            ctx->RSSetViewports(1, &vp);
            ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
            ctx->IASetInputLayout(NULL);
            ctx->VSSetShader(vs, NULL, 0);
            ID3D11ShaderResourceView* vsIn[2] = { ptSrv, segSrv };
            ctx->VSSetShaderResources(0, 2, vsIn);
            ctx->VSSetConstantBuffers(0, 1, &cb);
            ctx->PSSetShader(ps, NULL, 0);
            ID3D11ShaderResourceView* psIn[4] = { hairSrv, smSrv, deepSrv, ambSrv };
            ctx->PSSetShaderResources(2, 4, psIn);
            ID3D11SamplerState* smp[2] = { lin, cmp };
            ctx->PSSetSamplers(0, 2, smp);
            ctx->PSSetConstantBuffers(0, 1, &cb);
            ctx->Draw((UINT)(s.seg.size() * 6), 0);
            ctx->End(ts[3]);
            ctx->End(disj);
            D3D11_QUERY_DATA_TIMESTAMP_DISJOINT dj;
            while (ctx->GetData(disj, &dj, sizeof(dj), 0) != S_OK) {}
            UINT64 t[4];
            for (int i = 0; i < 4; ++i) while (ctx->GetData(ts[i], &t[i], sizeof(UINT64), 0) != S_OK) {}
            if (frame >= 20 && !dj.Disjoint)
            {
                tp.push_back((t[1] - t[0]) * 1000.0 / dj.Frequency);
                tsh.push_back((t[2] - t[1]) * 1000.0 / dj.Frequency);
                tdr.push_back((t[3] - t[2]) * 1000.0 / dj.Frequency);
            }
        }
        auto med = [](std::vector<double> x) { std::sort(x.begin(), x.end()); return x.empty() ? 0.0 : x[x.size() / 2]; };
        double a = med(tp), sh = med(tsh), d = med(tdr);
        printf("%-48s %9zu %9zu | %6.2fms %6.2fms %6.2fms %6.2fms\n", v.name, (size_t)(first.size() + v.stride - 1) / v.stride,
            s.seg.size(), a, sh, d, a + sh + d);
        ptSrv->Release(); ptBuf->Release(); segSrv->Release(); triSrv->Release(); outUav->Release(); outBuf->Release();
    }
    return 0;
}
