// Ground relief build emulator (ADR-0054). On an export with a terrain colour draw (Fox's normal atlas at PS t1) it runs
// the plugin's own build chain (src/plugin/mgsvcs_ground_relief.h + ground_relief_cs.hlsl) for every layer, times it,
// and writes into the output folder:
//   decoded.bin    float32 (A, G) of each layer's period, from the GPU's BC3 decode (input of the numpy reference)
//   relief_gpu.bin float32 [15][n][n] carved heights (mip 0 of the relief array, texels)
// run_relief_emu.bat then runs tools/relief_reference.py --decoded ... --compare relief_gpu.bin (RESULT PASS / FAIL).
// Usage: relief_emu.exe <capture under captures\emu> <output folder>    (repo root)

#define main terrain_vs_emu_main   // reuse the loaders of the VS emulator, not its entry point
#include "terrain_vs_emu.cpp"
#undef main

#include "../../src/plugin/mgsvcs_ground_relief.h"
#include <dxgi1_6.h>
#pragma comment(lib, "dxgi.lib")

static ID3DBlob* CompileCs(const char* entry, const char* srcFile)
{
    ID3DBlob* b = nullptr;
    ID3DBlob* e = nullptr;
    std::wstring w(srcFile, srcFile + strlen(srcFile));
    if (FAILED(D3DCompileFromFile(w.c_str(), nullptr, nullptr, entry, "cs_5_0", D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &b, &e)))
    {
        printf("compile %s failed: %s\n", entry, e ? (const char*)e->GetBufferPointer() : "?");
        return nullptr;
    }
    return b;
}

static float HalfToFloat(unsigned short h)
{
    unsigned int s = (h >> 15) & 1, e = (h >> 10) & 31, m = h & 1023;
    float v = e == 0 ? ldexpf((float)m, -24) : (e == 31 ? INFINITY : ldexpf((float)(m | 1024), (int)e - 25));
    return s ? -v : v;
}

static void WriteFile(const std::string& path, const void* data, size_t n)
{
    FILE* f = nullptr;
    fopen_s(&f, path.c_str(), "wb");
    if (f)
    {
        fwrite(data, 1, n, f);
        fclose(f);
    }
}

int main(int argc, char** argv)
{
    if (argc < 3)
    {
        printf("usage: relief_emu.exe <capture> <out folder>\n");
        return 1;
    }
    g_dir = std::string("captures\\emu\\") + argv[1];
    std::string out = argv[2];
    D3D_FEATURE_LEVEL fl = D3D_FEATURE_LEVEL_11_0;
    // the game's GPU: on the laptop the default adapter is the integrated one (ADR-0042), so time on the fast one
    IDXGIFactory6* fac = nullptr;
    IDXGIAdapter1* ad = nullptr;
    if (SUCCEEDED(CreateDXGIFactory1(IID_PPV_ARGS(&fac))))
    {
        fac->EnumAdapterByGpuPreference(0, DXGI_GPU_PREFERENCE_HIGH_PERFORMANCE, IID_PPV_ARGS(&ad));
    }
    if (FAILED(D3D11CreateDevice(ad, ad ? D3D_DRIVER_TYPE_UNKNOWN : D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, &fl, 1,
            D3D11_SDK_VERSION, &g_dev, nullptr, &g_ctx)))
    {
        printf("no D3D11 device\n");
        return 1;
    }
    if (ad)
    {
        DXGI_ADAPTER_DESC1 add = {};
        ad->GetDesc1(&add);
        printf("adapter: %ls\n", add.Description);
    }
    Parse();
    int atlasId = -1, eid = -1;
    for (auto& d : g_draws)
    {
        for (auto& v : d.srvs)
        {
            if (v.stage == "PS" && v.slot == 1 && v.fmt == 77 && atlasId < 0) { atlasId = v.id; eid = d.eid; }
        }
    }
    if (atlasId < 0)
    {
        printf("no terrain colour draw (PS t1 BC3) in the export\n");
        return 1;
    }
    Tex& at = g_tex[atlasId];
    CreateTex(atlasId, at);
    if (!at.tex)
    {
        printf("atlas %d missing\n", atlasId);
        return 1;
    }
    ID3D11ShaderResourceView* atlas = nullptr;
    g_dev->CreateShaderResourceView(at.tex, nullptr, &atlas);
    printf("atlas res %d (EID %d): %dx%d, %d mips\n", atlasId, eid, at.w, at.h, at.mips);

    ReliefGpu r = {};
    for (int i = 0; i < RELIEF_CS_COUNT; ++i)
    {
        ID3DBlob* b = CompileCs(kReliefEntries[i], "src\\shaders\\custom\\ground_relief_cs.hlsl");
        if (!b) return 1;
        g_dev->CreateComputeShader(b->GetBufferPointer(), b->GetBufferSize(), nullptr, &r.cs[i]);
        b->Release();
    }
    if (!relief_create(g_dev, r, at.w, at.h))
    {
        printf("relief_create failed for %dx%d\n", at.w, at.h);
        return 1;
    }
    printf("period %u texels (tile %u, border %u, decim %u)\n", r.n, r.tile, r.border, r.decim);
    relief_clear(g_ctx, r);
    ReliefParams p = { 2.0f, 0.25f, 2.0f, 0.5f };

    // GPU time per layer
    D3D11_QUERY_DESC qd = { D3D11_QUERY_TIMESTAMP_DISJOINT, 0 };
    ID3D11Query* dis = nullptr;
    g_dev->CreateQuery(&qd, &dis);
    qd.Query = D3D11_QUERY_TIMESTAMP;
    ID3D11Query* ts[RELIEF_BUILT_LAYERS + 1] = {};
    for (auto& q : ts) g_dev->CreateQuery(&qd, &q);
    g_ctx->Begin(dis);
    g_ctx->End(ts[0]);
    for (UINT L = 0; L < RELIEF_BUILT_LAYERS; ++L)
    {
        relief_build_layer(g_ctx, r, atlas, L, p);
        g_ctx->End(ts[L + 1]);
    }
    relief_finish(g_ctx, r);
    g_ctx->End(dis);
    D3D11_QUERY_DATA_TIMESTAMP_DISJOINT dj = {};
    while (g_ctx->GetData(dis, &dj, sizeof(dj), 0) == S_FALSE) {}
    UINT64 t[RELIEF_BUILT_LAYERS + 1] = {};
    for (int i = 0; i <= RELIEF_BUILT_LAYERS; ++i)
    {
        while (g_ctx->GetData(ts[i], &t[i], sizeof(UINT64), 0) == S_FALSE) {}
    }
    double worstMs = 0.0, totalMs = 0.0;
    for (int i = 0; i < RELIEF_BUILT_LAYERS; ++i)
    {
        double ms = dj.Disjoint ? -1.0 : (double)(t[i + 1] - t[i]) * 1000.0 / (double)dj.Frequency;
        worstMs = ms > worstMs ? ms : worstMs;
        totalMs += ms;
    }
    printf("GPU: %.2f ms for 15 layers, worst layer %.2f ms%s\n", totalMs, worstMs, dj.Disjoint ? " (disjoint, not timed)" : "");

    // relief mip 0, all slices
    const UINT n = r.n;
    D3D11_TEXTURE2D_DESC td = {};
    r.tex->GetDesc(&td);
    td.MipLevels = 1;
    td.BindFlags = 0;
    td.MiscFlags = 0;
    td.Usage = D3D11_USAGE_STAGING;
    td.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    ID3D11Texture2D* st = nullptr;
    g_dev->CreateTexture2D(&td, nullptr, &st);
    D3D11_TEXTURE2D_DESC full = {};
    r.tex->GetDesc(&full);
    std::vector<float> heights((size_t)RELIEF_BUILT_LAYERS * n * n);
    for (UINT L = 0; L < RELIEF_BUILT_LAYERS; ++L)
    {
        g_ctx->CopySubresourceRegion(st, D3D11CalcSubresource(0, L, 1), 0, 0, 0, r.tex, D3D11CalcSubresource(0, L, full.MipLevels), nullptr);
        D3D11_MAPPED_SUBRESOURCE m = {};
        g_ctx->Map(st, D3D11CalcSubresource(0, L, 1), D3D11_MAP_READ, 0, &m);
        for (UINT y = 0; y < n; ++y)
        {
            const unsigned short* row = (const unsigned short*)((const char*)m.pData + (size_t)y * m.RowPitch);
            for (UINT x = 0; x < n; ++x) heights[((size_t)L * n + y) * n + x] = HalfToFloat(row[x]);
        }
        g_ctx->Unmap(st, D3D11CalcSubresource(0, L, 1));
    }
    WriteFile(out + "\\relief_gpu.bin", heights.data(), heights.size() * 4);
    size_t positive = 0, nans = 0;
    for (float h : heights)
    {
        positive += h > 0.0f;
        nans += !(h == h);
    }
    printf("relief: %zu texels above 0 (carve only: must be 0), %zu NaN\n", positive, nans);

    // sigmas (texels) from the part buffer
    D3D11_BUFFER_DESC bd = {};
    r.part->GetDesc(&bd);
    bd.BindFlags = 0;
    bd.MiscFlags = 0;
    bd.Usage = D3D11_USAGE_STAGING;
    bd.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    ID3D11Buffer* sb = nullptr;
    g_dev->CreateBuffer(&bd, nullptr, &sb);
    g_ctx->CopyResource(sb, r.part);
    D3D11_MAPPED_SUBRESOURCE mm = {};
    g_ctx->Map(sb, 0, D3D11_MAP_READ, 0, &mm);
    const float* sig = (const float*)mm.pData + RELIEF_MAXN;
    // metres per texel: VS localParam[1].x (map size) / PS m_materials[2].x (repeats per map) / n
    std::vector<char> c5 = ReadFile("cb_" + std::to_string(eid) + "_VS_5.bin");
    std::vector<char> c4 = ReadFile("cb_" + std::to_string(eid) + "_PS_4.bin");
    float texelCm = 0.0f;
    if (c5.size() >= 11 * 16 && c4.size() >= 3 * 16)
    {
        float mapX = ((const float*)c5.data())[10 * 4];
        float rep = ((const float*)c4.data())[2 * 4];
        texelCm = rep > 0.0f ? mapX / rep / (float)n * 100.0f : 0.0f;
        printf("map %.0f m, %.0f repeats: %.2f m per repeat, %.3f cm per relief texel\n", mapX, rep, mapX / rep, texelCm);
    }
    printf("sigma per layer (cm):");
    for (int L = 0; L < RELIEF_BUILT_LAYERS; ++L) printf(" %.2f", sig[L] * texelCm);
    printf("\n");
    g_ctx->Unmap(sb, 0);

    // the decoded atlas, as the shader reads it (A, G of each layer's period at full atlas resolution)
    const char* dump =
        "Texture2D<float4> a : register(t0); RWStructuredBuffer<float2> o : register(u0);"
        "cbuffer c : register(b0) { uint per, tile, border, layer; };"
        "[numthreads(8,8,1)] void main(uint3 id : SV_DispatchThreadID) { if (id.x >= per || id.y >= per) return;"
        "uint2 org = uint2((layer & 3u) * tile + border, (layer >> 2) * tile + border);"
        "float4 c = a.Load(int3(org + id.xy, 0)); o[layer * per * per + id.y * per + id.x] = float2(c.a, c.g); }";
    ID3DBlob* db = nullptr;
    ID3DBlob* de = nullptr;
    if (FAILED(D3DCompile(dump, strlen(dump), "dump", nullptr, nullptr, "main", "cs_5_0", 0, 0, &db, &de)))
    {
        printf("dump compile failed: %s\n", de ? (const char*)de->GetBufferPointer() : "?");
        return 1;
    }
    ID3D11ComputeShader* dcs = nullptr;
    g_dev->CreateComputeShader(db->GetBufferPointer(), db->GetBufferSize(), nullptr, &dcs);
    const UINT per = r.n * r.decim;
    D3D11_BUFFER_DESC ob = {};
    ob.ByteWidth = RELIEF_BUILT_LAYERS * per * per * 8;
    ob.BindFlags = D3D11_BIND_UNORDERED_ACCESS;
    ob.MiscFlags = D3D11_RESOURCE_MISC_BUFFER_STRUCTURED;
    ob.StructureByteStride = 8;
    ID3D11Buffer* obuf = nullptr;
    ID3D11UnorderedAccessView* ou = nullptr;
    g_dev->CreateBuffer(&ob, nullptr, &obuf);
    g_dev->CreateUnorderedAccessView(obuf, nullptr, &ou);
    for (UINT L = 0; L < RELIEF_BUILT_LAYERS; ++L)
    {
        UINT c[4] = { per, r.tile, r.border, L };
        ID3D11Buffer* cb = MakeBuffer(c, sizeof(c), D3D11_BIND_CONSTANT_BUFFER);
        g_ctx->CSSetShader(dcs, nullptr, 0);
        g_ctx->CSSetConstantBuffers(0, 1, &cb);
        g_ctx->CSSetShaderResources(0, 1, &atlas);
        g_ctx->CSSetUnorderedAccessViews(0, 1, &ou, nullptr);
        g_ctx->Dispatch((per + 7) / 8, (per + 7) / 8, 1);
        cb->Release();
    }
    ob.BindFlags = 0;
    ob.MiscFlags = 0;
    ob.Usage = D3D11_USAGE_STAGING;
    ob.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    ID3D11Buffer* os = nullptr;
    g_dev->CreateBuffer(&ob, nullptr, &os);
    g_ctx->CopyResource(os, obuf);
    g_ctx->Map(os, 0, D3D11_MAP_READ, 0, &mm);
    WriteFile(out + "\\decoded.bin", mm.pData, ob.ByteWidth);
    g_ctx->Unmap(os, 0);
    printf("wrote decoded.bin (period %u) and relief_gpu.bin (n %u) to %s\n", per, n, out.c_str());
    printf("DECIM %u PERIOD %u\n", r.decim, per);

    // Amendment 3: Fox rewriting a layer in place. A copy of the atlas gets layer 3's tile (every mip) over layer 14's;
    // the probe must flag layer 14 alone, and rebuilding that one layer must give layer 3's heights exactly.
    bool probeOk = true;
    {
        auto readProbe = [&](float* out16) {
            D3D11_BUFFER_DESC pd = {};
            r.probe->GetDesc(&pd);
            pd.BindFlags = 0;
            pd.MiscFlags = 0;
            pd.Usage = D3D11_USAGE_STAGING;
            pd.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
            ID3D11Buffer* ps = nullptr;
            g_dev->CreateBuffer(&pd, nullptr, &ps);
            g_ctx->CopyResource(ps, r.probe);
            D3D11_MAPPED_SUBRESOURCE pm = {};
            g_ctx->Map(ps, 0, D3D11_MAP_READ, 0, &pm);
            memcpy(out16, pm.pData, RELIEF_LAYERS * 4);
            g_ctx->Unmap(ps, 0);
            ps->Release();
        };
        float before[RELIEF_LAYERS], after[RELIEF_LAYERS];
        relief_probe(g_ctx, r, atlas);
        readProbe(before);
        D3D11_TEXTURE2D_DESC ad = {};
        at.tex->GetDesc(&ad);
        ID3D11Texture2D* copy = nullptr;
        g_dev->CreateTexture2D(&ad, nullptr, &copy);
        g_ctx->CopyResource(copy, at.tex);
        const UINT src = 3, dst = 14;
        for (UINT m = 0; m < ad.MipLevels; ++m)
        {
            UINT t = (r.tile >> m) & ~3u;   // tile size at this mip, whole BC blocks
            if (t < 4) break;
            D3D11_BOX b = { (src & 3) * t, (src >> 2) * t, 0, (src & 3) * t + t, (src >> 2) * t + t, 1 };
            g_ctx->CopySubresourceRegion(copy, m, (dst & 3) * t, (dst >> 2) * t, 0, at.tex, m, &b);
        }
        ID3D11ShaderResourceView* copyS = nullptr;
        g_dev->CreateShaderResourceView(copy, nullptr, &copyS);
        relief_probe(g_ctx, r, copyS);
        readProbe(after);
        int flagged = 0, wrong = 0;
        for (int L = 0; L < RELIEF_BUILT_LAYERS; ++L)
        {
            bool changed = fabsf(after[L] - before[L]) > 1e-3f * (std::max)(1.0f, fabsf(before[L]));
            if (changed) ++flagged;
            if (changed != (L == (int)dst)) ++wrong;
        }
        // rebuild layer 14 only from the rewritten atlas: its slice must now be layer 3's
        relief_build_layer(g_ctx, r, copyS, dst, p);
        std::vector<unsigned short> s3(n * n), s14(n * n);
        for (UINT L : { src, dst })
        {
            g_ctx->CopySubresourceRegion(st, D3D11CalcSubresource(0, L, 1), 0, 0, 0, r.tex, D3D11CalcSubresource(0, L, full.MipLevels), nullptr);
            D3D11_MAPPED_SUBRESOURCE m2 = {};
            g_ctx->Map(st, D3D11CalcSubresource(0, L, 1), D3D11_MAP_READ, 0, &m2);
            for (UINT y = 0; y < n; ++y) memcpy(&(L == src ? s3 : s14)[(size_t)y * n], (const char*)m2.pData + (size_t)y * m2.RowPitch, n * 2);
            g_ctx->Unmap(st, D3D11CalcSubresource(0, L, 1));
        }
        size_t diff = 0;
        for (size_t i = 0; i < s3.size(); ++i) diff += s3[i] != s14[i];
        probeOk = flagged == 1 && wrong == 0 && diff == 0;
        printf("probe: %d layer(s) flagged after rewriting layer %u (wrong flags %d); rebuilt layer %u differs from layer %u on "
            "%zu texels  %s\n", flagged, dst, wrong, dst, src, diff, probeOk ? "ok" : "FAIL");
        copyS->Release();
        copy->Release();
    }
    return positive == 0 && nans == 0 && probeOk ? 0 : 1;
}
