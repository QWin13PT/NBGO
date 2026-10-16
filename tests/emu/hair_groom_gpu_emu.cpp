#define _CRT_SECURE_NO_WARNINGS
#define NOMINMAX
// Offline GPU check of the strand hair test's shaders (src/shaders/custom/hair_groom.hlsl) on a capture's real hair cards:
//   1. a stand-in vertex shader outputs the cards exactly as fox3ddf_hair_vs does (clip = m_projection . view, uv,
//      binormal, normal in its TEXCOORD slots); our gs_so streams them out with the plugin's declaration
//      (mgsvcs_hairgroom.h) -> the view positions it rebuilds must match the originals
//   2. the groom is baked on the CPU (mgsvcs_hairgroom_bake.h, as the plugin's worker thread does) and cs_place rebuilds
//      every strand point from the streamed-out cards -> its clip positions must match the CPU reference (hg_place)
//   3. (given a depth file) vs_line / ps_line draw every 8th strand as the plugin does at the final blit, depth-tested
//      against that depth -> some line pixels must reach the target
// Usage: hair_groom_gpu_emu <export dir> <alpha.r8> <w> <h> [eid,eid,eid] [depth.bin [out.rgba]]   (repo root as working directory: reads the HLSL from src/)
#include <windows.h>
#include <d3d11.h>
#include <d3dcompiler.h>
#include <stdio.h>
#include <vector>

#include "../../src/plugin/mgsvcs_hairgroom_bake.h"
#include "../../src/plugin/mgsvcs_hairgroom_types.h"

#pragma comment(lib, "d3d11.lib")
#pragma comment(lib, "d3dcompiler.lib")
#pragma comment(lib, "dxgi.lib")

static std::vector<char> read_file(const char* path)
{
    std::vector<char> d;
    FILE* f = fopen(path, "rb");
    if (!f) return d;
    fseek(f, 0, SEEK_END);
    d.resize((size_t)ftell(f));
    fseek(f, 0, SEEK_SET);
    if (!d.empty()) fread(d.data(), 1, d.size(), f);
    fclose(f);
    return d;
}

static ID3DBlob* compile_file(const wchar_t* file, const char* entry, const char* target)
{
    ID3DBlob* b = NULL;
    ID3DBlob* e = NULL;
    if (FAILED(D3DCompileFromFile(file, NULL, D3D_COMPILE_STANDARD_FILE_INCLUDE, entry, target, D3DCOMPILE_OPTIMIZATION_LEVEL3,
            0, &b, &e)))
    {
        printf("compile %s: %s\n", entry, e ? (const char*)e->GetBufferPointer() : "?");
        return NULL;
    }
    return b;
}

static const char kStandInVs[] =
    "struct V { float4 view; float4 uv_n; float4 nb; };\n"   // view xyz; uv xy, normal x y; normal z, binormal xyz
    "StructuredBuffer<V> g_v : register(t0);\n"
    "cbuffer cVSScene : register(b2) { float4 g_vsScene[30]; };\n"
    "struct HairVsOut { float4 pos : SV_Position; float4 color : COLOR0; float2 uv : TEXCOORD0; float3 t3 : TEXCOORD3;\n"
    "  float3 toEye : TEXCOORD4; float3 tangent : TEXCOORD5; float3 binormal : TEXCOORD6; float3 normal : TEXCOORD7; };\n"
    "HairVsOut main(uint vid : SV_VertexID) {\n"
    "  V v = g_v[vid]; float4 p = float4(v.view.xyz, 1);\n"
    "  HairVsOut o;\n"
    "  o.pos = float4(dot(g_vsScene[4], p), dot(g_vsScene[5], p), dot(g_vsScene[6], p), dot(g_vsScene[7], p));\n"
    "  o.color = 1; o.uv = v.uv_n.xy; o.t3 = 0; o.toEye = -normalize(v.view.xyz); o.tangent = 0;\n"
    "  o.binormal = v.nb.yzw; o.normal = float3(v.uv_n.zw, v.nb.x); return o; }\n";

static bool invert4(const double m[16], double inv[16])
{
    double a[4][8];
    for (int r = 0; r < 4; ++r)
        for (int c = 0; c < 8; ++c) a[r][c] = c < 4 ? m[r * 4 + c] : (c - 4 == r ? 1.0 : 0.0);
    for (int c = 0; c < 4; ++c)
    {
        int piv = c;
        for (int r = c + 1; r < 4; ++r) if (fabs(a[r][c]) > fabs(a[piv][c])) piv = r;
        if (fabs(a[piv][c]) < 1e-15) return false;
        for (int k = 0; k < 8; ++k) { double t = a[c][k]; a[c][k] = a[piv][k]; a[piv][k] = t; }
        double d = a[c][c];
        for (int k = 0; k < 8; ++k) a[c][k] /= d;
        for (int r = 0; r < 4; ++r)
            if (r != c) { double f = a[r][c]; for (int k = 0; k < 8; ++k) a[r][k] -= f * a[c][k]; }
    }
    for (int r = 0; r < 4; ++r) for (int c = 0; c < 4; ++c) inv[r * 4 + c] = a[r][c + 4];
    return true;
}

int main(int argc, char** argv)
{
    if (argc < 5) { printf("usage: hair_groom_gpu_emu <export dir> <alpha.r8> <w> <h> [eid,eid,eid] [depth.bin [out.rgba]]\n"); return 1; }
    std::string dir = argv[1];
    int w = atoi(argv[3]), h = atoi(argv[4]);
    std::vector<char> cbRaw = read_file((dir + "/cvsscene.bin").c_str());
    std::vector<char> al = read_file(argv[2]);
    if (cbRaw.size() < 480 || (int)al.size() < w * h) { printf("FAIL: missing input\n"); return 1; }
    const float* rows = (const float*)cbRaw.data();
    double proj[16], inv[16];
    for (int i = 0; i < 16; ++i) proj[i] = rows[16 + i];
    invert4(proj, inv);
    HgCards cards;
    std::vector<float> vin;   // stand-in VS input: 12 floats per vertex
    int eids[3] = { 1962, 1973, 1984 };   // the hair draws of the export (materials-frame2406 unless given)
    if (argc > 5) sscanf(argv[5], "%d,%d,%d", &eids[0], &eids[1], &eids[2]);
    for (int e : eids)
    {
        char p[512];
        sprintf(p, "%s/hair_%d_vs.bin", dir.c_str(), e);
        std::vector<char> vb = read_file(p);
        sprintf(p, "%s/hair_%d_ib.bin", dir.c_str(), e);
        std::vector<char> ib = read_file(p);
        const float* v = (const float*)vb.data();
        const uint16_t* idx = (const uint16_t*)ib.data();
        for (size_t i = 0; i + 2 < ib.size() / 2; i += 3)
            for (int k = 0; k < 3; ++k)
            {
                const float* x = v + (size_t)idx[i + k] * 25;
                double vh[4];
                for (int r = 0; r < 4; ++r) vh[r] = inv[r * 4] * x[0] + inv[r * 4 + 1] * x[1] + inv[r * 4 + 2] * x[2] + inv[r * 4 + 3] * x[3];
                float vp[3] = { (float)(vh[0] / vh[3]), (float)(vh[1] / vh[3]), (float)(vh[2] / vh[3]) };
                cards.pos.insert(cards.pos.end(), vp, vp + 3);
                cards.uv.push_back(x[8]); cards.uv.push_back(x[9]);
                for (int r = 0; r < 3; ++r) cards.bin.push_back(x[19 + r]);
                for (int r = 0; r < 3; ++r) cards.nrm.push_back(x[22 + r]);
                float row[12] = { vp[0], vp[1], vp[2], 0, x[8], x[9], x[22], x[23], x[24], x[19], x[20], x[21] };
                vin.insert(vin.end(), row, row + 12);
            }
    }
    const UINT nv = (UINT)(vin.size() / 12);
    printf("cards: %d triangles\n", cards.tris());

    // device: the GPU with the most dedicated memory (the game's)
    IDXGIFactory1* fac = NULL;
    CreateDXGIFactory1(__uuidof(IDXGIFactory1), (void**)&fac);
    IDXGIAdapter1* best = NULL;
    SIZE_T mem = 0;
    IDXGIAdapter1* a1 = NULL;
    for (UINT i = 0; fac && fac->EnumAdapters1(i, &a1) != DXGI_ERROR_NOT_FOUND; ++i)
    {
        DXGI_ADAPTER_DESC1 d;
        a1->GetDesc1(&d);
        if (!(d.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) && d.DedicatedVideoMemory > mem) { if (best) best->Release(); best = a1; mem = d.DedicatedVideoMemory; }
        else a1->Release();
    }
    ID3D11Device* dev = NULL;
    ID3D11DeviceContext* ctx = NULL;
    D3D11CreateDevice(best, best ? D3D_DRIVER_TYPE_UNKNOWN : D3D_DRIVER_TYPE_HARDWARE, NULL, 0, NULL, 0, D3D11_SDK_VERSION, &dev, NULL, &ctx);
    if (!dev) { printf("FAIL: no device\n"); return 1; }

    // 1. stream-out through our gs_so with the plugin's declaration
    ID3DBlob* b = NULL;
    ID3DBlob* e = NULL;
    if (FAILED(D3DCompile(kStandInVs, sizeof(kStandInVs) - 1, "standin", NULL, NULL, "main", "vs_5_0", 0, 0, &b, &e)))
    { printf("FAIL: stand-in VS: %s\n", e ? (const char*)e->GetBufferPointer() : "?"); return 1; }
    ID3D11VertexShader* vs; dev->CreateVertexShader(b->GetBufferPointer(), b->GetBufferSize(), NULL, &vs);
    const wchar_t* hl = L"src\\shaders\\custom\\hair_groom.hlsl";
    b = compile_file(hl, "gs_so", "gs_5_0");
    if (!b) return 1;
    D3D11_SO_DECLARATION_ENTRY decl[7] = {
        { 0, "VPOS", 0, 0, 3, 0 }, { 0, "UV", 0, 0, 2, 0 }, { 0, "NRM", 0, 0, 3, 0 }, { 0, "BIN", 0, 0, 3, 0 },
        { 0, "PR", 0, 0, 4, 0 }, { 0, "PR", 1, 0, 4, 0 }, { 0, "PR", 2, 0, 4, 0 } };
    UINT stride = 23 * 4;
    ID3D11GeometryShader* gs = NULL;
    if (FAILED(dev->CreateGeometryShaderWithStreamOutput(b->GetBufferPointer(), b->GetBufferSize(), decl, 7, &stride, 1,
            D3D11_SO_NO_RASTERIZED_STREAM, NULL, &gs)))
    { printf("FAIL: gs_so with the plugin's declaration\n"); return 1; }
    D3D11_BUFFER_DESC bd = {};
    bd.ByteWidth = nv * 48; bd.Usage = D3D11_USAGE_DEFAULT; bd.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    bd.MiscFlags = D3D11_RESOURCE_MISC_BUFFER_STRUCTURED; bd.StructureByteStride = 48;
    D3D11_SUBRESOURCE_DATA init = { vin.data(), 0, 0 };
    ID3D11Buffer* vbuf; dev->CreateBuffer(&bd, &init, &vbuf);
    ID3D11ShaderResourceView* vsrv; dev->CreateShaderResourceView(vbuf, NULL, &vsrv);
    D3D11_BUFFER_DESC cbd = { 480, D3D11_USAGE_DEFAULT, D3D11_BIND_CONSTANT_BUFFER, 0, 0, 0 };
    D3D11_SUBRESOURCE_DATA cbi = { rows, 0, 0 };
    ID3D11Buffer* sceneCb; dev->CreateBuffer(&cbd, &cbi, &sceneCb);
    D3D11_BUFFER_DESC sod = {};
    sod.ByteWidth = nv * stride; sod.Usage = D3D11_USAGE_DEFAULT; sod.BindFlags = D3D11_BIND_STREAM_OUTPUT | D3D11_BIND_SHADER_RESOURCE;
    ID3D11Buffer* so; dev->CreateBuffer(&sod, NULL, &so);
    D3D11_SHADER_RESOURCE_VIEW_DESC srd = {};
    srd.Format = DXGI_FORMAT_R32_FLOAT; srd.ViewDimension = D3D11_SRV_DIMENSION_BUFFER; srd.Buffer.NumElements = sod.ByteWidth / 4;
    ID3D11ShaderResourceView* soSrv; dev->CreateShaderResourceView(so, &srd, &soSrv);
    UINT off = 0;
    ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    ctx->VSSetShader(vs, NULL, 0);
    ctx->VSSetShaderResources(0, 1, &vsrv);
    ctx->VSSetConstantBuffers(2, 1, &sceneCb);
    ctx->GSSetShader(gs, NULL, 0);
    ctx->GSSetConstantBuffers(2, 1, &sceneCb);
    ctx->SOSetTargets(1, &so, &off);
    ctx->Draw(nv, 0);
    ID3D11Buffer* noSo = NULL;
    ctx->SOSetTargets(1, &noSo, &off);
    D3D11_BUFFER_DESC std_ = sod;
    std_.Usage = D3D11_USAGE_STAGING; std_.BindFlags = 0; std_.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    ID3D11Buffer* soSt; dev->CreateBuffer(&std_, NULL, &soSt);
    ctx->CopyResource(soSt, so);
    D3D11_MAPPED_SUBRESOURCE m;
    ctx->Map(soSt, 0, D3D11_MAP_READ, 0, &m);
    const float* sov = (const float*)m.pData;
    double worstPos = 0, worstUv = 0;
    for (UINT i = 0; i < nv; ++i)
    {
        for (int k = 0; k < 3; ++k) worstPos = std::max(worstPos, (double)fabsf(sov[i * 23 + k] - cards.pos[i * 3 + k]));
        for (int k = 0; k < 2; ++k) worstUv = std::max(worstUv, (double)fabsf(sov[i * 23 + 3 + k] - cards.uv[i * 2 + k]));
    }
    ctx->Unmap(soSt, 0);
    printf("1. stream-out: worst view position error %.2e m, uv error %.2e\n", worstPos, worstUv);

    // 2. bake on the CPU, rebuild every strand point on the GPU from the streamed-out cards
    std::vector<uint8_t> alpha(al.begin(), al.begin() + (size_t)w * h);
    HgParams prm;
    for (int k = 0; k < kHgMeshCount; ++k)   // the known mesh's table, as the plugin picks it (else the texture map)
        if (kHgMeshes[k].tris == cards.tris()) { prm.triType = kHgMeshes[k].type; prm.triTypeCount = kHgMeshes[k].tris; }
    prm.uvType = kHgTypeMap; prm.uvTypeW = kHgTypeW; prm.uvTypeH = kHgTypeH;
    HgGroom g;
    std::string why;
    if (!hg_bake(cards, alpha, w, h, prm, g, why)) { printf("FAIL: bake: %s\n", why.c_str()); return 1; }
    const UINT np = (UINT)(g.off.size() / 3);
    std::vector<UINT> strand((size_t)g.strands() * 4);
    for (int s = 0; s < g.strands(); ++s)
    {
        strand[s * 4] = (UINT)g.tri[s];
        memcpy(&strand[s * 4 + 1], &g.bary[s * 2], 8);
        strand[s * 4 + 3] = g.type[s];
    }
    std::vector<float> pts((size_t)np * 4);
    for (int s = 0; s < g.strands(); ++s)
        for (int j = 0; j < g.count[s]; ++j)
        {
            size_t i = (size_t)g.first[s] + j;
            memcpy(&pts[i * 4], &g.off[i * 3], 12);
            UINT si = (UINT)s;
            memcpy(&pts[i * 4 + 3], &si, 4);
        }
    auto sbuf = [&](const void* data, UINT count, UINT strideB, bool uav, ID3D11ShaderResourceView** srv, ID3D11UnorderedAccessView** u, ID3D11Buffer** buf) {
        D3D11_BUFFER_DESC d = {};
        d.ByteWidth = count * strideB; d.Usage = D3D11_USAGE_DEFAULT;
        d.BindFlags = D3D11_BIND_SHADER_RESOURCE | (uav ? D3D11_BIND_UNORDERED_ACCESS : 0);
        d.MiscFlags = D3D11_RESOURCE_MISC_BUFFER_STRUCTURED; d.StructureByteStride = strideB;
        D3D11_SUBRESOURCE_DATA i0 = { data, 0, 0 };
        dev->CreateBuffer(&d, data ? &i0 : NULL, buf);
        dev->CreateShaderResourceView(*buf, NULL, srv);
        if (uav) dev->CreateUnorderedAccessView(*buf, NULL, u);
    };
    ID3D11Buffer *bs, *bp, *bc;
    ID3D11ShaderResourceView *ss, *sp, *sc;
    ID3D11UnorderedAccessView* uc = NULL;
    sbuf(strand.data(), g.strands(), 16, false, &ss, NULL, &bs);
    sbuf(pts.data(), np, 16, false, &sp, NULL, &bp);
    sbuf(NULL, np, 16, true, &sc, &uc, &bc);
    b = compile_file(hl, "cs_place", "cs_5_0");
    if (!b) return 1;
    ID3D11ComputeShader* cs; dev->CreateComputeShader(b->GetBufferPointer(), b->GetBufferSize(), NULL, &cs);
    UINT cbv[4] = { np, (UINT)cards.tris(), 0, 0 };
    D3D11_BUFFER_DESC c2 = { 16, D3D11_USAGE_DEFAULT, D3D11_BIND_CONSTANT_BUFFER, 0, 0, 0 };
    D3D11_SUBRESOURCE_DATA c2i = { cbv, 0, 0 };
    ID3D11Buffer* hgCb; dev->CreateBuffer(&c2, &c2i, &hgCb);
    ID3D11ShaderResourceView* csIn[3] = { soSrv, ss, sp };
    ctx->CSSetShader(cs, NULL, 0);
    ctx->CSSetShaderResources(0, 3, csIn);
    ctx->CSSetUnorderedAccessViews(0, 1, &uc, NULL);
    ctx->CSSetConstantBuffers(13, 1, &hgCb);
    ctx->Dispatch((np + 63) / 64, 1, 1);
    D3D11_BUFFER_DESC cst = {};
    cst.ByteWidth = np * 16; cst.Usage = D3D11_USAGE_STAGING; cst.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    cst.MiscFlags = D3D11_RESOURCE_MISC_BUFFER_STRUCTURED; cst.StructureByteStride = 16;
    ID3D11Buffer* cSt; dev->CreateBuffer(&cst, NULL, &cSt);
    ctx->CopyResource(cSt, bc);
    ctx->Map(cSt, 0, D3D11_MAP_READ, 0, &m);
    const float* gpu = (const float*)m.pData;
    std::vector<float> xyz;
    hg_place(cards, g, xyz);
    double worstClip = 0, worstPx = 0;
    for (UINT i = 0; i < np; ++i)
    {
        double v4[4] = { xyz[i * 3], xyz[i * 3 + 1], xyz[i * 3 + 2], 1.0 };
        double c[4];
        for (int r = 0; r < 4; ++r) c[r] = proj[r * 4] * v4[0] + proj[r * 4 + 1] * v4[1] + proj[r * 4 + 2] * v4[2] + proj[r * 4 + 3] * v4[3];
        for (int k = 0; k < 4; ++k) worstClip = std::max(worstClip, fabs(gpu[i * 4 + k] - c[k]));
        double ex = fabs(gpu[i * 4] / gpu[i * 4 + 3] - c[0] / c[3]) * 960.0, ey = fabs(gpu[i * 4 + 1] / gpu[i * 4 + 3] - c[1] / c[3]) * 540.0;
        worstPx = std::max(worstPx, std::max(ex, ey));
    }
    ctx->Unmap(cSt, 0);
    printf("2. placement: %d strands, %u points; worst clip error %.2e, worst screen error %.3f px (1080p)\n",
        g.strands(), np, worstClip, worstPx);
    bool ok = worstPos < 1e-4 && worstUv < 1e-6 && worstPx < 0.05;

    // 3. (with a depth file) the debug lines as the plugin draws them at the final blit: every 8th strand into a
    //    1920 x 1080 sRGB target, the frame's main depth (raw D32S8 texels, e.g. captured at Fox's final blit) bound
    //    read-only with GREATER_EQUAL (reversed-Z), the plugin's blend / rasterizer states; counts what reaches the target
    if (argc > 6)
    {
        const UINT W = 1920, H = 1080;
        std::vector<char> dz = read_file(argv[6]);
        if (dz.size() != (size_t)W * H * 8) { printf("FAIL: depth file is not 1920x1080 D32S8\n"); return 1; }
        D3D11_TEXTURE2D_DESC td = {};
        td.Width = W; td.Height = H; td.MipLevels = 1; td.ArraySize = 1; td.SampleDesc.Count = 1;
        td.Usage = D3D11_USAGE_DEFAULT;
        td.Format = DXGI_FORMAT_R32G8X24_TYPELESS; td.BindFlags = D3D11_BIND_DEPTH_STENCIL;
        D3D11_SUBRESOURCE_DATA di = { dz.data(), W * 8, 0 };
        ID3D11Texture2D* depthTex = NULL;
        if (FAILED(dev->CreateTexture2D(&td, &di, &depthTex))) { printf("FAIL: depth texture\n"); return 1; }
        D3D11_DEPTH_STENCIL_VIEW_DESC dv = {};
        dv.Format = DXGI_FORMAT_D32_FLOAT_S8X24_UINT; dv.ViewDimension = D3D11_DSV_DIMENSION_TEXTURE2D;
        dv.Flags = D3D11_DSV_READ_ONLY_DEPTH | D3D11_DSV_READ_ONLY_STENCIL;
        ID3D11DepthStencilView* dsv = NULL;
        dev->CreateDepthStencilView(depthTex, &dv, &dsv);
        td.Format = DXGI_FORMAT_R8G8B8A8_UNORM_SRGB; td.BindFlags = D3D11_BIND_RENDER_TARGET;
        ID3D11Texture2D* rtTex = NULL;
        dev->CreateTexture2D(&td, NULL, &rtTex);
        ID3D11RenderTargetView* rtv = NULL;
        dev->CreateRenderTargetView(rtTex, NULL, &rtv);
        const float black[4] = { 0, 0, 0, 1 };
        ctx->ClearRenderTargetView(rtv, black);
        std::vector<UINT> seg;
        for (int s = 0; s < g.strands(); s += 8)
            for (int j = 0; j + 1 < g.count[s]; ++j)
                seg.push_back((UINT)(g.first[s] + j) | ((UINT)(g.type[s] & 3) << 30));
        ID3D11Buffer* bseg; ID3D11ShaderResourceView* sseg;
        sbuf(seg.data(), (UINT)seg.size(), 4, false, &sseg, NULL, &bseg);
        ID3DBlob* vb = compile_file(hl, "vs_line", "vs_5_0");
        ID3DBlob* pb = compile_file(hl, "ps_line", "ps_5_0");
        if (!vb || !pb) return 1;
        ID3D11VertexShader* lvs; dev->CreateVertexShader(vb->GetBufferPointer(), vb->GetBufferSize(), NULL, &lvs);
        ID3D11PixelShader* lps; dev->CreatePixelShader(pb->GetBufferPointer(), pb->GetBufferSize(), NULL, &lps);
        D3D11_DEPTH_STENCIL_DESC dd = {};
        dd.DepthEnable = TRUE; dd.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ZERO; dd.DepthFunc = D3D11_COMPARISON_GREATER_EQUAL;
        ID3D11DepthStencilState* dss; dev->CreateDepthStencilState(&dd, &dss);
        D3D11_BLEND_DESC bl = {};
        bl.RenderTarget[0].BlendEnable = TRUE;
        bl.RenderTarget[0].SrcBlend = D3D11_BLEND_SRC_ALPHA; bl.RenderTarget[0].DestBlend = D3D11_BLEND_INV_SRC_ALPHA;
        bl.RenderTarget[0].BlendOp = D3D11_BLEND_OP_ADD;
        bl.RenderTarget[0].SrcBlendAlpha = D3D11_BLEND_ZERO; bl.RenderTarget[0].DestBlendAlpha = D3D11_BLEND_ONE;
        bl.RenderTarget[0].BlendOpAlpha = D3D11_BLEND_OP_ADD; bl.RenderTarget[0].RenderTargetWriteMask = 15;
        ID3D11BlendState* bst; dev->CreateBlendState(&bl, &bst);
        D3D11_RASTERIZER_DESC rd = {};
        rd.FillMode = D3D11_FILL_SOLID; rd.CullMode = D3D11_CULL_NONE; rd.DepthClipEnable = TRUE;
        ID3D11RasterizerState* rs; dev->CreateRasterizerState(&rd, &rs);
        D3D11_QUERY_DESC qd = { D3D11_QUERY_OCCLUSION, 0 };
        ID3D11Query* q; dev->CreateQuery(&qd, &q);
        D3D11_VIEWPORT vp = { 0, 0, (float)W, (float)H, 0, 1 };
        ID3D11ShaderResourceView* noSrv[3] = { NULL, NULL, NULL };
        ID3D11UnorderedAccessView* noUav = NULL;
        ctx->CSSetShaderResources(0, 3, noSrv);
        ctx->CSSetUnorderedAccessViews(0, 1, &noUav, NULL);
        ID3D11ShaderResourceView* vsIn[2] = { sc, sseg };
        ctx->OMSetRenderTargets(1, &rtv, dsv);
        ctx->RSSetViewports(1, &vp);
        ctx->RSSetState(rs);
        ctx->OMSetBlendState(bst, NULL, 0xffffffff);
        ctx->OMSetDepthStencilState(dss, 0);
        ctx->IASetInputLayout(NULL);
        ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_LINELIST);
        ctx->VSSetShader(lvs, NULL, 0);
        ctx->GSSetShader(NULL, NULL, 0);
        ctx->PSSetShader(lps, NULL, 0);
        ctx->VSSetShaderResources(0, 2, vsIn);
        ctx->Begin(q);
        ctx->Draw((UINT)seg.size() * 2, 0);
        ctx->End(q);
        UINT64 passed = 0;
        while (ctx->GetData(q, &passed, sizeof(passed), 0) == S_FALSE) {}
        td.Format = DXGI_FORMAT_R8G8B8A8_UNORM_SRGB; td.BindFlags = 0; td.Usage = D3D11_USAGE_STAGING;
        td.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        ID3D11Texture2D* rtSt; dev->CreateTexture2D(&td, NULL, &rtSt);
        ctx->CopyResource(rtSt, rtTex);
        ctx->Map(rtSt, 0, D3D11_MAP_READ, 0, &m);
        UINT lit = 0;
        for (UINT y = 0; y < H; ++y)
        {
            const unsigned char* row = (const unsigned char*)m.pData + (size_t)y * m.RowPitch;
            for (UINT x = 0; x < W; ++x) lit += (row[x * 4] | row[x * 4 + 1] | row[x * 4 + 2]) != 0;
        }
        if (argc > 7)
        {
            FILE* f = fopen(argv[7], "wb");
            if (f)
            {
                for (UINT y = 0; y < H; ++y) fwrite((const unsigned char*)m.pData + (size_t)y * m.RowPitch, 1, W * 4, f);
                fclose(f);
            }
        }
        ctx->Unmap(rtSt, 0);
        printf("3. lines: %zu segments drawn, %llu samples passed the depth test, %u pixels of the target coloured\n",
            seg.size(), (unsigned long long)passed, lit);
        ok = ok && lit > 0;
    }
    printf(ok ? "hair_groom_gpu_emu: all checks passed\n" : "hair_groom_gpu_emu: FAILED\n");
    return ok ? 0 : 1;
}
