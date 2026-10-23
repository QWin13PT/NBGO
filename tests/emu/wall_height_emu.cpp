// Wall relief W2 test (ADR-0062): the texture mode of the relief build (src/plugin/mgsvcs_ground_relief.h +
// src/shaders/custom/ground_relief_cs.hlsl) on a real wall normal map. tools/tex_mips.py writes the texture's mips as raw
// blocks (temp folder, game data); this uploads them as the game holds the texture (top mips dropped: the game keeps
// some at half or a quarter of the file size), builds slot 1 of a pool, and writes
//   <out>/<name>_<drop>.gpu.f32       the n x n carved heights (float32, from the R16F slice)
//   <out>/<name>_<drop>.src.f32       the sampled mip as the GPU decodes it (float32 RGBA, w x h)
// and a line "SRC <w> <h> <n> <aspect> <xred> <sigma>" for tools/relief_reference.py --texture ... --compare.
// Usage: wall_height_emu.exe <mip folder> <name> <top mips to drop> <n>
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <d3d11.h>
#include <d3dcompiler.h>
#include <stdio.h>
#include <stdlib.h>
#include <string>
#include <vector>
#pragma comment(lib, "d3d11.lib")
#pragma comment(lib, "d3dcompiler.lib")

#include "../../src/plugin/mgsvcs_ground_relief.h"

static std::vector<unsigned char> slurp(const std::string& p)
{
    std::vector<unsigned char> v;
    FILE* f = NULL;
    if (fopen_s(&f, p.c_str(), "rb") == 0 && f != NULL)
    {
        fseek(f, 0, SEEK_END);
        long n = ftell(f);
        fseek(f, 0, SEEK_SET);
        v.resize((size_t)n);
        if (n > 0) fread(v.data(), 1, (size_t)n, f);
        fclose(f);
    }
    return v;
}

static void spit(const std::string& p, const void* d, size_t n)
{
    FILE* f = NULL;
    if (fopen_s(&f, p.c_str(), "wb") == 0 && f != NULL)
    {
        fwrite(d, 1, n, f);
        fclose(f);
    }
}

static ID3DBlob* compile(const char* src, size_t len, const wchar_t* file, const char* entry)
{
    ID3DBlob* b = NULL;
    ID3DBlob* e = NULL;
    HRESULT hr = file ? D3DCompileFromFile(file, NULL, D3D_COMPILE_STANDARD_FILE_INCLUDE, entry, "cs_5_0", D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &b, &e)
                      : D3DCompile(src, len, "decode", NULL, NULL, entry, "cs_5_0", 0, 0, &b, &e);
    if (FAILED(hr))
    {
        printf("compile %s failed: %s\n", entry, e ? (const char*)e->GetBufferPointer() : "?");
        return NULL;
    }
    return b;
}

static float half_to_float(unsigned short h)
{
    unsigned s = (h >> 15) & 1, e = (h >> 10) & 31, m = h & 1023;
    float v = e == 0 ? ldexpf((float)m, -24) : (e == 31 ? INFINITY : ldexpf((float)(m | 1024), (int)e - 25));
    return s ? -v : v;
}

static const char kDecode[] =
    "Texture2D<float4> t : register(t0); RWStructuredBuffer<float4> o : register(u0);"
    "cbuffer c : register(b0) { uint w, h, lod, pad; };"
    "[numthreads(8, 8, 1)] void main(uint3 id : SV_DispatchThreadID) {"
    "  if (id.x < w && id.y < h) o[id.y * w + id.x] = t.Load(int3(id.xy, lod)); }";

int main(int argc, char** argv)
{
    if (argc < 5)
    {
        printf("usage: wall_height_emu.exe <mip folder> <name> <top mips to drop> <n>\n");
        return 1;
    }
    std::string dir = argv[1], name = argv[2];
    unsigned drop = (unsigned)atoi(argv[3]), n = (unsigned)atoi(argv[4]);
    std::vector<unsigned char> desc = slurp(dir + "\\" + name + ".desc");
    unsigned W = 0, H = 0, mips = 0, bc = 0;
    if (desc.empty() || sscanf_s(std::string(desc.begin(), desc.end()).c_str(), "%u %u %u %u", &W, &H, &mips, &bc) != 4 || drop >= mips)
    {
        printf("bad desc for %s\n", name.c_str());
        return 1;
    }
    ID3D11Device* dev = NULL;
    ID3D11DeviceContext* ctx = NULL;
    D3D_FEATURE_LEVEL fl = D3D_FEATURE_LEVEL_11_0;
    if (FAILED(D3D11CreateDevice(NULL, D3D_DRIVER_TYPE_HARDWARE, NULL, 0, &fl, 1, D3D11_SDK_VERSION, &dev, NULL, &ctx)))
    {
        printf("no D3D11 device\n");
        return 1;
    }
    // the texture as the game holds it: mips drop .. mips-1
    const unsigned w = W >> drop, h = H >> drop, m = mips - drop;
    std::vector<std::vector<unsigned char>> raw(m);
    std::vector<D3D11_SUBRESOURCE_DATA> init(m);
    for (unsigned k = 0; k < m; ++k)
    {
        raw[k] = slurp(dir + "\\" + name + ".mip" + std::to_string(k + drop));
        unsigned mw = (w >> k) ? (w >> k) : 1;
        init[k].pSysMem = raw[k].data();
        init[k].SysMemPitch = ((mw + 3) / 4) * (bc == 1 ? 8 : 16);
    }
    D3D11_TEXTURE2D_DESC td = {};
    td.Width = w;
    td.Height = h;
    td.MipLevels = m;
    td.ArraySize = 1;
    td.Format = bc == 1 ? DXGI_FORMAT_BC1_UNORM : DXGI_FORMAT_BC3_UNORM;
    td.SampleDesc.Count = 1;
    td.Usage = D3D11_USAGE_IMMUTABLE;
    td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    ID3D11Texture2D* tex = NULL;
    ID3D11ShaderResourceView* srv = NULL;
    if (FAILED(dev->CreateTexture2D(&td, init.data(), &tex)) || FAILED(dev->CreateShaderResourceView(tex, NULL, &srv)))
    {
        printf("texture upload failed\n");
        return 1;
    }
    // the chain, as the plugin compiles it
    static ReliefGpu r = {};
    const wchar_t* file = L"src\\shaders\\custom\\ground_relief_cs.hlsl";
    for (int i = 0; i < RELIEF_CS_COUNT; ++i)
    {
        ID3DBlob* b = compile(NULL, 0, file, kReliefEntries[i]);
        if (!b) return 1;
        dev->CreateComputeShader(b->GetBufferPointer(), b->GetBufferSize(), NULL, &r.cs[i]);
        b->Release();
    }
    if (!relief_create_pool(dev, r, n, 2))
    {
        printf("pool failed\n");
        return 1;
    }
    relief_clear(ctx, r);
    ReliefParams rp = { 2.0f, 0.25f, 2.0f, 0.5f };
    const UINT slot = 1;
    relief_build_texture(ctx, r, srv, w, h, bc == 1, slot, rp);
    // read back the slice (mip 0) and the sigma
    D3D11_TEXTURE2D_DESC sd = {};
    sd.Width = n;
    sd.Height = n;
    sd.MipLevels = 1;
    sd.ArraySize = 1;
    sd.Format = DXGI_FORMAT_R16_FLOAT;
    sd.SampleDesc.Count = 1;
    sd.Usage = D3D11_USAGE_STAGING;
    sd.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    ID3D11Texture2D* st = NULL;
    dev->CreateTexture2D(&sd, NULL, &st);
    D3D11_TEXTURE2D_DESC pd = {};
    r.tex->GetDesc(&pd);
    ctx->CopySubresourceRegion(st, 0, 0, 0, 0, r.tex, D3D11CalcSubresource(0, slot, pd.MipLevels), NULL);
    D3D11_BUFFER_DESC bd = {};
    bd.ByteWidth = (RELIEF_MAXN + r.slots) * 4;
    bd.Usage = D3D11_USAGE_STAGING;
    bd.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    ID3D11Buffer* sp = NULL;
    dev->CreateBuffer(&bd, NULL, &sp);
    ctx->CopyResource(sp, r.part);
    std::vector<float> out((size_t)n * n);
    D3D11_MAPPED_SUBRESOURCE mm = {};
    ctx->Map(st, 0, D3D11_MAP_READ, 0, &mm);
    for (unsigned y = 0; y < n; ++y)
    {
        const unsigned short* row = (const unsigned short*)((const unsigned char*)mm.pData + (size_t)y * mm.RowPitch);
        for (unsigned x = 0; x < n; ++x) out[(size_t)y * n + x] = half_to_float(row[x]);
    }
    ctx->Unmap(st, 0);
    float sigma = 0.0f;
    ctx->Map(sp, 0, D3D11_MAP_READ, 0, &mm);
    sigma = ((const float*)mm.pData)[RELIEF_MAXN + slot];
    ctx->Unmap(sp, 0);
    std::string tag = dir + "\\" + name + "_" + std::to_string(drop);
    spit(tag + ".gpu.f32", out.data(), out.size() * 4);
    // the sampled mip as the GPU decodes it
    unsigned lod = 0;
    while ((w >> (lod + 1)) >= n) ++lod;
    const unsigned sw = (w >> lod) ? (w >> lod) : 1, sh = (h >> lod) ? (h >> lod) : 1;
    ID3DBlob* db = compile(kDecode, sizeof(kDecode) - 1, NULL, "main");
    if (!db) return 1;
    ID3D11ComputeShader* dcs = NULL;
    dev->CreateComputeShader(db->GetBufferPointer(), db->GetBufferSize(), NULL, &dcs);
    D3D11_BUFFER_DESC ob = {};
    ob.ByteWidth = sw * sh * 16;
    ob.BindFlags = D3D11_BIND_UNORDERED_ACCESS;
    ob.MiscFlags = D3D11_RESOURCE_MISC_BUFFER_STRUCTURED;
    ob.StructureByteStride = 16;
    ID3D11Buffer* obuf = NULL;
    ID3D11UnorderedAccessView* ou = NULL;
    dev->CreateBuffer(&ob, NULL, &obuf);
    dev->CreateUnorderedAccessView(obuf, NULL, &ou);
    unsigned cbv[4] = { sw, sh, lod, 0 };
    D3D11_BUFFER_DESC cd = {};
    cd.ByteWidth = 16;
    cd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    D3D11_SUBRESOURCE_DATA ci = { cbv, 0, 0 };
    ID3D11Buffer* cb = NULL;
    dev->CreateBuffer(&cd, &ci, &cb);
    ctx->CSSetShader(dcs, NULL, 0);
    ctx->CSSetShaderResources(0, 1, &srv);
    ctx->CSSetUnorderedAccessViews(0, 1, &ou, NULL);
    ctx->CSSetConstantBuffers(0, 1, &cb);
    ctx->Dispatch((sw + 7) / 8, (sh + 7) / 8, 1);
    D3D11_BUFFER_DESC rb = ob;
    rb.BindFlags = 0;
    rb.Usage = D3D11_USAGE_STAGING;
    rb.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    ID3D11Buffer* rbuf = NULL;
    dev->CreateBuffer(&rb, NULL, &rbuf);
    ctx->CopyResource(rbuf, obuf);
    ctx->Map(rbuf, 0, D3D11_MAP_READ, 0, &mm);
    spit(tag + ".src.f32", mm.pData, (size_t)sw * sh * 16);
    ctx->Unmap(rbuf, 0);
    printf("SRC %u %u %u %.6f %d %.4f   (%s held at %ux%u, sampled mip %u)\n", sw, sh, n, (double)h / (double)w, bc == 1 ? 1 : 0,
        (double)sigma, name.c_str(), w, h, lod);
    return 0;
}
