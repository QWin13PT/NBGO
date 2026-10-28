// ADR-0064 P4-0: the probe GI trace on the GPU (tests/emu/probe_emu_cs.hlsl), on the world tests/ref/ref_trace.cpp exports
// with REF_PROBE_EXPORT, timed with GPU timestamps. Writes the field (full_irr.bin, full_dep.bin, full_on.bin) for
// REF_PROBE_IMPORT, so the GPU field is scored at the pixels by the same code as the CPU's.
//
// Usage: probe_emu.exe <export dir> [probes per dispatch, default 256]
//   stdout: per pass the trace and integrate times and the rays per millisecond; a line per dispatch size for the cost of one
//   frame's budget (probes per dispatch x rays per probe = rays in that dispatch)
// Built by tests\emu\run_probe_emu.bat.

#define _CRT_SECURE_NO_WARNINGS
#define NOMINMAX
#include <d3d11.h>
#include <d3dcompiler.h>
#include <dxgi.h>
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <string>
#include <vector>

#pragma comment(lib, "d3d11.lib")
#pragma comment(lib, "d3dcompiler.lib")
#pragma comment(lib, "dxgi.lib")

static std::vector<char> readFile(const std::string& p)
{
    std::vector<char> d;
    FILE* f = fopen(p.c_str(), "rb");
    if (!f)
    {
        printf("missing %s\n", p.c_str());
        exit(1);
    }
    fseek(f, 0, SEEK_END);
    d.resize((size_t)ftell(f));
    fseek(f, 0, SEEK_SET);
    if (!d.empty() && fread(d.data(), 1, d.size(), f) != d.size())
    {
        printf("short read %s\n", p.c_str());
        exit(1);
    }
    fclose(f);
    return d;
}

static ID3D11ComputeShader* compile(ID3D11Device* dev, const char* define)
{
    // PROBE_EMU_COST=nodirect: the cost check without any light at the hits (the march alone + the sky)
    const char* cost = getenv("PROBE_EMU_COST");
    const bool noDirect = cost && strstr(cost, "nodirect") != nullptr;
    // PROBE_EMU_OPT: P4-0b switches, any of skip / short / naive (the first integration), comma separated
    const char* opt = getenv("PROBE_EMU_OPT");
    std::vector<D3D_SHADER_MACRO> m = { { define, "1" } };
    if (noDirect)
        m.push_back({ "PROBE_NO_DIRECT", "1" });
    if (opt && strstr(opt, "skip"))
        m.push_back({ "PROBE_SKIP", "1" });
    if (opt && strstr(opt, "short"))
        m.push_back({ "PROBE_SHORT", "1" });
    if (cost && strstr(cost, "nobounce"))
        m.push_back({ "PROBE_NO_BOUNCE", "1" });   // the cost check without the 8-probe lookup at the hits
    if (opt && strstr(opt, "brickbox"))
        m.push_back({ "PROBE_BRICKBOX", "1" });
    if (opt && strstr(opt, "blocks"))
        m.push_back({ "PROBE_BLOCKS", "1" });
    if (opt && strstr(opt, "memonly"))
        m.push_back({ "PROBE_MEMONLY", "1" });
    if (opt && strstr(opt, "fast"))
        m.push_back({ "PROBE_FAST", "1" });
    if (opt && strstr(opt, "naive"))
        m.push_back({ "PROBE_INTEGRATE_NAIVE", "1" });
    m.push_back({ nullptr, nullptr });
    ID3DBlob* b = nullptr;
    ID3DBlob* e = nullptr;
    if (FAILED(D3DCompileFromFile(L"tests\\emu\\probe_emu_cs.hlsl", m.data(), D3D_COMPILE_STANDARD_FILE_INCLUDE, "main", "cs_5_0",
                                  D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &b, &e)))
    {
        printf("compile failed (%s)\n%s\n", define, e ? (const char*)e->GetBufferPointer() : "");
        exit(1);
    }
    ID3D11ComputeShader* cs = nullptr;
    dev->CreateComputeShader(b->GetBufferPointer(), b->GetBufferSize(), nullptr, &cs);
    b->Release();
    return cs;
}

// a raw (ByteAddressBuffer) or structured buffer with an SRV, optionally a UAV
struct Buf
{
    ID3D11Buffer* b = nullptr;
    ID3D11ShaderResourceView* srv = nullptr;
    ID3D11UnorderedAccessView* uav = nullptr;
    UINT bytes = 0;
};

static Buf makeBuf(ID3D11Device* dev, const void* data, size_t bytes, UINT stride, bool raw, bool uav)
{
    Buf r;
    bytes = std::max<size_t>(bytes, 16);
    D3D11_BUFFER_DESC bd = {};
    bd.ByteWidth = (UINT)((bytes + 15) & ~size_t(15));
    bd.Usage = D3D11_USAGE_DEFAULT;
    bd.BindFlags = D3D11_BIND_SHADER_RESOURCE | (uav ? D3D11_BIND_UNORDERED_ACCESS : 0);
    bd.MiscFlags = raw ? D3D11_RESOURCE_MISC_BUFFER_ALLOW_RAW_VIEWS : D3D11_RESOURCE_MISC_BUFFER_STRUCTURED;
    bd.StructureByteStride = raw ? 0 : stride;
    if (!raw)
        bd.ByteWidth = (UINT)(((bytes + stride - 1) / stride) * stride);
    std::vector<char> pad(bd.ByteWidth, 0);
    if (data)
        memcpy(pad.data(), data, std::min<size_t>(bytes, pad.size()));
    D3D11_SUBRESOURCE_DATA sd = { pad.data(), 0, 0 };
    if (FAILED(dev->CreateBuffer(&bd, &sd, &r.b)))
    {
        printf("buffer of %u bytes failed\n", bd.ByteWidth);
        exit(1);
    }
    r.bytes = bd.ByteWidth;
    D3D11_SHADER_RESOURCE_VIEW_DESC sv = {};
    sv.ViewDimension = D3D11_SRV_DIMENSION_BUFFEREX;
    sv.Format = raw ? DXGI_FORMAT_R32_TYPELESS : DXGI_FORMAT_UNKNOWN;
    sv.BufferEx.NumElements = raw ? bd.ByteWidth / 4 : bd.ByteWidth / stride;
    sv.BufferEx.Flags = raw ? D3D11_BUFFEREX_SRV_FLAG_RAW : 0;
    dev->CreateShaderResourceView(r.b, &sv, &r.srv);
    if (uav)
    {
        D3D11_UNORDERED_ACCESS_VIEW_DESC uv = {};
        uv.ViewDimension = D3D11_UAV_DIMENSION_BUFFER;
        uv.Format = raw ? DXGI_FORMAT_R32_TYPELESS : DXGI_FORMAT_UNKNOWN;
        uv.Buffer.NumElements = sv.BufferEx.NumElements;
        uv.Buffer.Flags = raw ? D3D11_BUFFER_UAV_FLAG_RAW : 0;
        dev->CreateUnorderedAccessView(r.b, &uv, &r.uav);
    }
    return r;
}

static std::vector<char> readBack(ID3D11Device* dev, ID3D11DeviceContext* ctx, ID3D11Buffer* src, UINT bytes)
{
    D3D11_BUFFER_DESC bd = {};
    bd.ByteWidth = bytes;
    bd.Usage = D3D11_USAGE_STAGING;
    bd.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    ID3D11Buffer* st = nullptr;
    dev->CreateBuffer(&bd, nullptr, &st);
    ctx->CopyResource(st, src);
    D3D11_MAPPED_SUBRESOURCE ms = {};
    ctx->Map(st, 0, D3D11_MAP_READ, 0, &ms);
    std::vector<char> out(bytes);
    memcpy(out.data(), ms.pData, bytes);
    ctx->Unmap(st, 0);
    st->Release();
    return out;
}

struct Cb
{
    float org[4];
    unsigned dims[4];
    unsigned run[4];
    float sun[4];
    float sunCol[4];
    float misc[4];
    unsigned batch[4];
    float lv[6][4];
};

int main(int argc, char** argv)
{
    if (argc < 2)
    {
        printf("usage: probe_emu.exe <export dir> [probes per dispatch]\n");
        return 1;
    }
    const std::string dir = std::string(argv[1]) + "\\";
    const unsigned batchN = argc > 2 ? (unsigned)atoi(argv[2]) : 256u;

    // the scene description ref_trace wrote
    std::map<std::string, std::vector<double>> kv;
    {
        std::vector<char> t = readFile(dir + "gpu_scene.txt");
        t.push_back(0);
        char* save = nullptr;
        for (char* line = strtok_s(t.data(), "\n", &save); line; line = strtok_s(nullptr, "\n", &save))
        {
            char key[64] = {};
            int used = 0;
            if (sscanf(line, "%63s%n", key, &used) != 1)
                continue;
            std::string k = key;
            std::vector<double> v;
            const char* c = line + used;
            double x;
            int n2 = 0;
            while (sscanf(c, "%lf%n", &x, &n2) == 1)
                v.push_back(x), c += n2;
            if (k == "level")
                k += std::to_string((int)v[0]), v.erase(v.begin());
            kv[k] = v;
        }
    }
    const unsigned NP = (unsigned)kv["np"][0], rays = (unsigned)kv["rays"][0], passes = (unsigned)kv["passes"][0];
    const unsigned nLamps = (unsigned)kv["lamps"][0];
    Cb cb = {};
    cb.org[0] = (float)kv["origin"][0], cb.org[1] = (float)kv["origin"][1], cb.org[2] = (float)kv["origin"][2];
    cb.org[3] = (float)kv["spacing"][0];
    cb.dims[0] = (unsigned)kv["grid"][0], cb.dims[1] = (unsigned)kv["grid"][1], cb.dims[2] = (unsigned)kv["grid"][2], cb.dims[3] = NP;
    cb.run[0] = rays, cb.run[2] = (unsigned)kv["brick_levels"][0], cb.run[3] = (unsigned)kv["sunmem_levels"][0];
    if (getenv("PROBE_EMU_BRICKS"))
        cb.run[2] = (unsigned)atoi(getenv("PROBE_EMU_BRICKS"));   // timing only: bricks on fewer levels than the export
    for (int i = 0; i < 3; ++i)
        cb.sun[i] = (float)kv["sun"][i], cb.sunCol[i] = (float)kv["sun"][3 + i];
    cb.sun[3] = (float)nLamps;
    if (getenv("PROBE_EMU_COST") && strstr(getenv("PROBE_EMU_COST"), "nolamps"))
        cb.sun[3] = 0.0f;   // the cost check without the lamps' shadow rays
    printf("cost check: %s\n", getenv("PROBE_EMU_COST") ? getenv("PROBE_EMU_COST") : "full (sun memory / voxel sun, lamps, bounce)");
    cb.sunCol[3] = (float)kv["probe_bias"][0];
    cb.misc[0] = (float)kv["vpad"][0], cb.misc[1] = (float)kv["lamp_stop"][0], cb.misc[2] = (float)kv["sun_start"][0];
    cb.misc[3] = getenv("PROBE_EMU_SHORT") ? (float)atof(getenv("PROBE_EMU_SHORT")) : 0.0f;   // short rays: metres (opt "short")
    cb.batch[1] = 1;
    cb.batch[2] = kv.count("lampmem") && kv["lampmem"][0] > 0.5 ? 1u : 0u;   // P4-0b: the slots hold a lamp memory
    if (kv.count("lampmem") == 0)
    {
        printf("this export has no lamp memory (an older ref_trace): re-export\n");
        return 1;
    }
    for (int L = 0; L < 6; ++L)
        for (int i = 0; i < 4; ++i)
            cb.lv[L][i] = (float)kv["level" + std::to_string(L)][i];
    if (kv["sunmem"][0] < 0.5 || kv["sun_map"][0] < 0.5)
        printf("note: the export was made without the sun memory / shadow-map sun: the GPU uses its sun memory anyway\n");

    // the adapter with the most dedicated video memory (a laptop's discrete GPU, the one the game runs on; the default adapter
    // is often the integrated one)
    ID3D11Device* dev = nullptr;
    ID3D11DeviceContext* ctx = nullptr;
    IDXGIAdapter1* best = nullptr;
    {
        IDXGIFactory1* fac = nullptr;
        SIZE_T bestMem = 0;
        if (SUCCEEDED(CreateDXGIFactory1(__uuidof(IDXGIFactory1), (void**)&fac)))
        {
            IDXGIAdapter1* ad = nullptr;
            for (UINT i = 0; fac->EnumAdapters1(i, &ad) != DXGI_ERROR_NOT_FOUND; ++i)
            {
                DXGI_ADAPTER_DESC1 d1 = {};
                ad->GetDesc1(&d1);
                if (!(d1.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) && d1.DedicatedVideoMemory > bestMem)
                {
                    if (best)
                        best->Release();
                    best = ad;
                    bestMem = d1.DedicatedVideoMemory;
                }
                else
                    ad->Release();
            }
            fac->Release();
        }
    }
    D3D_FEATURE_LEVEL fl = D3D_FEATURE_LEVEL_11_0;
    if (FAILED(D3D11CreateDevice(best, best ? D3D_DRIVER_TYPE_UNKNOWN : D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, &fl, 1,
                                 D3D11_SDK_VERSION, &dev, nullptr, &ctx)))
    {
        printf("no D3D11 device\n");
        return 1;
    }
    if (best)
    {
        DXGI_ADAPTER_DESC1 d1 = {};
        best->GetDesc1(&d1);
        printf("GPU: %ls (%.1f GB)\n", d1.Description, d1.DedicatedVideoMemory / 1073741824.0);
    }
    // PROBE_EMU_OPT=split: the lean march + the shading pass instead of the one trace kernel (the same results)
    const bool split = getenv("PROBE_EMU_OPT") && strstr(getenv("PROBE_EMU_OPT"), "split");
    ID3D11ComputeShader* traceCs = compile(dev, split ? "PROBE_MARCH" : "PROBE_TRACE");
    ID3D11ComputeShader* shadeCs = split ? compile(dev, "PROBE_SHADE") : nullptr;
    ID3D11ComputeShader* intCs = compile(dev, "PROBE_INTEGRATE");

    std::vector<char> occ = readFile(dir + "gpu_occ.bin"), brick = readFile(dir + "gpu_brick.bin");
    std::vector<char> sidx = readFile(dir + "gpu_slotidx.bin"), slots = readFile(dir + "gpu_slots.bin");
    std::vector<char> probes = readFile(dir + "gpu_probes.bin"), rot = readFile(dir + "gpu_rot.bin"), fib = readFile(dir + "gpu_fib.bin");
    std::vector<char> sky = readFile(dir + "gpu_sky.bin"), lamps = readFile(dir + "gpu_lamps.bin");
    Buf bOcc = makeBuf(dev, occ.data(), occ.size(), 4, true, false);
    // P4-0b: one bit per 4 x 4 x 4 block of cells, per level (32 x 16 x 32), from the occupancy bits
    std::vector<unsigned> blk(6 * 16384 / 32, 0u);
    {
        const unsigned* ob = reinterpret_cast<const unsigned*>(occ.data());
        for (unsigned L = 0; L < 6; ++L)
            for (unsigned z = 0; z < 128; ++z)
                for (unsigned y = 0; y < 64; ++y)
                    for (unsigned x = 0; x < 128; ++x)
                    {
                        const unsigned idx = L * 128u * 64u * 128u + (z * 64u + y) * 128u + x;
                        if ((ob[idx >> 5] >> (idx & 31u)) & 1u)
                        {
                            const unsigned bi = L * 16384u + ((z >> 2) * 16u + (y >> 2)) * 32u + (x >> 2);
                            blk[bi >> 5] |= 1u << (bi & 31u);
                        }
                    }
    }
    Buf bBlk = makeBuf(dev, blk.data(), blk.size() * 4, 4, true, false);
    // P4-0b (opt blocks): the occupancy again, block by block: 64 bits per 4 x 4 x 4 cells
    std::vector<unsigned> bmask(6 * 16384 * 2, 0u);
    {
        const unsigned* ob = reinterpret_cast<const unsigned*>(occ.data());
        for (unsigned L = 0; L < 6; ++L)
            for (unsigned z = 0; z < 128; ++z)
                for (unsigned y = 0; y < 64; ++y)
                    for (unsigned x = 0; x < 128; ++x)
                    {
                        const unsigned idx = L * 128u * 64u * 128u + (z * 64u + y) * 128u + x;
                        if ((ob[idx >> 5] >> (idx & 31u)) & 1u)
                        {
                            const unsigned bi = L * 16384u + ((z >> 2) * 16u + (y >> 2)) * 32u + (x >> 2);
                            const unsigned cb = ((z & 3u) * 4u + (y & 3u)) * 4u + (x & 3u);
                            bmask[bi * 2 + (cb >> 5)] |= 1u << (cb & 31u);
                        }
                    }
    }
    Buf bBmask = makeBuf(dev, bmask.data(), bmask.size() * 4, 4, true, false);
    // P4-0b (opt brickbox): each brick's box of set sub-cells, 2 bits per bound
    const unsigned brickLevels = (unsigned)kv["brick_levels"][0];
    std::vector<unsigned> bbox((size_t)std::max(brickLevels, 1u) * 128 * 64 * 128, 0u);
    {
        const unsigned* bw = reinterpret_cast<const unsigned*>(brick.data());
        for (size_t i = 0; i < (size_t)brickLevels * 128 * 64 * 128; ++i)
        {
            const unsigned long long m = (unsigned long long)bw[i * 2] | ((unsigned long long)bw[i * 2 + 1] << 32);
            if (!m)
                continue;
            unsigned lo[3] = { 3, 3, 3 }, hi[3] = { 0, 0, 0 };
            for (unsigned bit = 0; bit < 64; ++bit)
                if ((m >> bit) & 1ull)
                {
                    const unsigned c3[3] = { bit & 3u, (bit >> 2) & 3u, (bit >> 4) & 3u };
                    for (int a = 0; a < 3; ++a)
                        lo[a] = std::min(lo[a], c3[a]), hi[a] = std::max(hi[a], c3[a]);
                }
            bbox[i] = lo[0] | (hi[0] << 2) | (lo[1] << 4) | (hi[1] << 6) | (lo[2] << 8) | (hi[2] << 10);
        }
    }
    Buf bBbox = makeBuf(dev, bbox.data(), bbox.size() * 4, 4, true, false);
    // P4-0b (opt fast): one bit per see-through cell, and the rotations as 3 float4 (t1, a, t2 packed)
    std::vector<unsigned> alpha(6 * 128 * 64 * 128 / 32, 0u);
    {
        const unsigned* si = reinterpret_cast<const unsigned*>(sidx.data());
        const float* sl = reinterpret_cast<const float*>(slots.data());
        for (size_t i = 0; i < (size_t)6 * 128 * 64 * 128; ++i)
            if (si[i] != 0xFFFFFFFFu && sl[(size_t)si[i] * 52 + 30] < 0.99f)
                alpha[i >> 5] |= 1u << (i & 31u);
    }
    Buf bAlpha = makeBuf(dev, alpha.data(), alpha.size() * 4, 4, true, false);
    std::vector<float> rot4((rot.size() / 4 / 9) * 12, 0.0f);
    for (size_t k = 0; k < rot.size() / 4 / 9; ++k)
        memcpy(&rot4[k * 12], reinterpret_cast<const float*>(rot.data()) + k * 9, 9 * 4);
    Buf bRot4 = makeBuf(dev, rot4.data(), rot4.size() * 4, 16, false, false);
    Buf bBrick = makeBuf(dev, brick.data(), brick.size(), 4, true, false);
    Buf bSidx = makeBuf(dev, sidx.data(), sidx.size(), 4, true, false);
    Buf bSlots = makeBuf(dev, slots.data(), slots.size(), 4, true, false);
    Buf bProbes = makeBuf(dev, probes.data(), probes.size(), 16, false, false);
    Buf bRot = makeBuf(dev, rot.data(), rot.size(), 4, false, false);
    Buf bFib = makeBuf(dev, fib.data(), fib.size(), 16, false, false);
    Buf bLamps = makeBuf(dev, lamps.data(), std::max<size_t>(lamps.size(), 80), 4, false, false);
    // the field: last pass (read) and this pass (written), on flags from relocation
    std::vector<float> on0(NP), zeroIrr((size_t)NP * 64 * 3, 0.0f), zeroDep((size_t)NP * 256 * 2, 0.0f);
    for (unsigned p = 0; p < NP; ++p)
        on0[p] = reinterpret_cast<const float*>(probes.data())[p * 4 + 3];
    Buf prevIrr = makeBuf(dev, zeroIrr.data(), zeroIrr.size() * 4, 4, false, false);
    Buf prevDep = makeBuf(dev, zeroDep.data(), zeroDep.size() * 4, 4, false, false);
    Buf prevOn = makeBuf(dev, on0.data(), on0.size() * 4, 4, false, false);
    Buf curIrr = makeBuf(dev, zeroIrr.data(), zeroIrr.size() * 4, 4, false, true);
    Buf curDep = makeBuf(dev, zeroDep.data(), zeroDep.size() * 4, 4, false, true);
    Buf curOn = makeBuf(dev, on0.data(), on0.size() * 4, 4, false, true);
    Buf rayBuf = makeBuf(dev, nullptr, (size_t)batchN * rays * 16, 16, false, true);
    Buf hitBuf = split ? makeBuf(dev, nullptr, (size_t)batchN * rays * 16, 16, false, true) : Buf();
    ID3D11ShaderResourceView* skySrv = nullptr;
    {
        D3D11_TEXTURE2D_DESC td = {};
        td.Width = td.Height = 256;
        td.MipLevels = td.ArraySize = 1;
        td.Format = DXGI_FORMAT_R32G32B32A32_FLOAT;
        td.SampleDesc.Count = 1;
        td.Usage = D3D11_USAGE_IMMUTABLE;
        td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        D3D11_SUBRESOURCE_DATA sd = { sky.data(), 256 * 16, 0 };
        ID3D11Texture2D* t = nullptr;
        dev->CreateTexture2D(&td, &sd, &t);
        dev->CreateShaderResourceView(t, nullptr, &skySrv);
        t->Release();
    }
    ID3D11SamplerState* smp = nullptr;
    {
        D3D11_SAMPLER_DESC sd = {};
        sd.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
        sd.AddressU = sd.AddressV = sd.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
        sd.MaxLOD = D3D11_FLOAT32_MAX;
        dev->CreateSamplerState(&sd, &smp);
    }
    ID3D11Buffer* cbuf = nullptr;
    {
        D3D11_BUFFER_DESC bd = {};
        bd.ByteWidth = (sizeof(Cb) + 15) & ~15u;
        bd.Usage = D3D11_USAGE_DYNAMIC;
        bd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
        bd.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
        dev->CreateBuffer(&bd, nullptr, &cbuf);
    }
    auto setCb = [&](unsigned pass, unsigned first) {
        cb.run[1] = pass;
        cb.batch[0] = first;
        D3D11_MAPPED_SUBRESOURCE ms = {};
        ctx->Map(cbuf, 0, D3D11_MAP_WRITE_DISCARD, 0, &ms);
        memcpy(ms.pData, &cb, sizeof(cb));
        ctx->Unmap(cbuf, 0);
    };

    const unsigned nBatch = (NP + batchN - 1) / batchN;
    std::vector<ID3D11Query*> qs((size_t)nBatch * 4);
    D3D11_QUERY_DESC qd = { D3D11_QUERY_TIMESTAMP, 0 };
    for (auto& q : qs)
        dev->CreateQuery(&qd, &q);
    qd.Query = D3D11_QUERY_TIMESTAMP_DISJOINT;
    ID3D11Query* dj = nullptr;
    dev->CreateQuery(&qd, &dj);
    ID3D11ShaderResourceView* nullSrv[19] = {};
    ID3D11UnorderedAccessView* nullUav[3] = {};
    double traceAll = 0.0, intAll = 0.0;
    for (unsigned pass = 0; pass < passes; ++pass)
    {
        ctx->Begin(dj);
        for (unsigned b = 0; b < nBatch; ++b)
        {
            const unsigned first = b * batchN, count = std::min(batchN, NP - first);
            setCb(pass, first);
            ID3D11ShaderResourceView* t[12] = { bOcc.srv, bBrick.srv, bSidx.srv, bSlots.srv, bProbes.srv, bRot.srv, bFib.srv, skySrv,
                                                bLamps.srv, prevIrr.srv, prevDep.srv, prevOn.srv };
            ctx->CSSetConstantBuffers(0, 1, &cbuf);
            ctx->CSSetSamplers(0, 1, &smp);
            ctx->End(qs[b * 4]);
            ctx->CSSetShader(traceCs, nullptr, 0);
            ctx->CSSetShaderResources(0, 12, t);
            ctx->CSSetShaderResources(13, 1, &bBlk.srv);
            ctx->CSSetShaderResources(15, 1, &bAlpha.srv);
            ctx->CSSetShaderResources(16, 1, &bRot4.srv);
            ctx->CSSetShaderResources(17, 1, &bBmask.srv);
            ctx->CSSetShaderResources(18, 1, &bBbox.srv);
            ctx->CSSetUnorderedAccessViews(0, 1, split ? &hitBuf.uav : &rayBuf.uav, nullptr);
            ctx->Dispatch((rays + 63) / 64, count, 1);
            ctx->CSSetUnorderedAccessViews(0, 1, nullUav, nullptr);
            ctx->End(qs[b * 4 + 3]);
            if (split)
            {
                ctx->CSSetShader(shadeCs, nullptr, 0);
                ctx->CSSetShaderResources(14, 1, &hitBuf.srv);
                ctx->CSSetUnorderedAccessViews(0, 1, &rayBuf.uav, nullptr);
                ctx->Dispatch((rays + 63) / 64, count, 1);
                ctx->CSSetUnorderedAccessViews(0, 1, nullUav, nullptr);
                ID3D11ShaderResourceView* n1 = nullptr;
                ctx->CSSetShaderResources(14, 1, &n1);
            }
            ctx->End(qs[b * 4 + 1]);
            ctx->CSSetShader(intCs, nullptr, 0);
            ctx->CSSetShaderResources(12, 1, &rayBuf.srv);
            ID3D11UnorderedAccessView* u[3] = { curIrr.uav, curDep.uav, curOn.uav };
            ctx->CSSetUnorderedAccessViews(0, 3, u, nullptr);
            ctx->Dispatch(count, 1, 1);
            ctx->CSSetUnorderedAccessViews(0, 3, nullUav, nullptr);
            ctx->CSSetShaderResources(0, 19, nullSrv);
            ctx->End(qs[b * 4 + 2]);
        }
        ctx->End(dj);
        D3D11_QUERY_DATA_TIMESTAMP_DISJOINT dd = {};
        while (ctx->GetData(dj, &dd, sizeof(dd), 0) != S_OK)
        {
        }
        double tr = 0.0, in = 0.0, worst = 0.0, march = 0.0;
        for (unsigned b = 0; b < nBatch; ++b)
        {
            UINT64 a = 0, m = 0, e = 0, mm = 0;
            while (ctx->GetData(qs[b * 4], &a, sizeof(a), 0) != S_OK)
            {
            }
            while (ctx->GetData(qs[b * 4 + 1], &m, sizeof(m), 0) != S_OK)
            {
            }
            while (ctx->GetData(qs[b * 4 + 2], &e, sizeof(e), 0) != S_OK)
            {
            }
            while (ctx->GetData(qs[b * 4 + 3], &mm, sizeof(mm), 0) != S_OK)
            {
            }
            const double t1 = (double)(m - a) * 1000.0 / dd.Frequency, t2 = (double)(e - m) * 1000.0 / dd.Frequency;
            march += (double)(mm - a) * 1000.0 / dd.Frequency;
            tr += t1, in += t2;
            if (b + 1 < nBatch || NP % batchN == 0)
                worst = std::max(worst, t1);
        }
        traceAll += tr, intAll += in;
        if (split)
            printf("pass %u: of the trace, the march %.1f ms and the shading %.1f ms\n", pass, march, tr - march);
        printf("pass %u: trace %.1f ms (%.0f rays per ms), integrate %.1f ms; %u probes x %u rays per dispatch (%.2f M rays): "
               "slowest dispatch %.2f ms%s\n", pass, tr, (double)NP * rays / std::max(tr, 1e-6), in, batchN, rays,
               batchN * (double)rays * 1e-6, worst, dd.Disjoint ? " (timestamps disjoint: ignore)" : "");
        ctx->CopyResource(prevIrr.b, curIrr.b);
        ctx->CopyResource(prevDep.b, curDep.b);
        ctx->CopyResource(prevOn.b, curOn.b);
    }
    printf("total: trace %.1f ms, integrate %.1f ms for %u passes of %u probes x %u rays\n", traceAll, intAll, passes, NP, rays);
    std::vector<char> irr = readBack(dev, ctx, curIrr.b, curIrr.bytes), dep = readBack(dev, ctx, curDep.b, curDep.bytes);
    std::vector<char> onv = readBack(dev, ctx, curOn.b, curOn.bytes);
    auto wr = [&](const char* name, const std::vector<char>& v, size_t bytes) {
        FILE* f = fopen((dir + name).c_str(), "wb");
        if (f)
            fwrite(v.data(), 1, bytes, f), fclose(f);
    };
    wr("full_irr.bin", irr, (size_t)NP * 64 * 3 * 4);
    wr("full_dep.bin", dep, (size_t)NP * 256 * 2 * 4);
    wr("full_on.bin", onv, (size_t)NP * 4);
    int onN = 0;
    for (unsigned p = 0; p < NP; ++p)
        onN += reinterpret_cast<const float*>(onv.data())[p] > 0.5f;
    printf("DONE_PROBE_EMU: %d of %u probes on\n", onN, NP);
    return 0;
}
