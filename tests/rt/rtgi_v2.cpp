// RTGI v2 offline harness (G0 / G1 / G2, ADR-0042 RT stage): runs the GI estimators of tests/rt/rtgi_passes_cs.hlsl on one reference
// bundle (tests/rt/rtgi_prep.py) with DXR 1.1 inline ray queries, times every pass on the GPU and writes each estimator's ambient
// irradiance per traced pixel for tools/rtgi_score.py:
//   <folder>/rtgi_<tag>_base_raw.bin   baseline (the RTGI v1 gather): N rays per traced pixel, before the filter
//   <folder>/rtgi_<tag>_base.bin       ... after the three a-trous passes (steps 1, 2, 4)
//   <folder>/rtgi_<tag>_g2.bin         G2: screen probes (place, adaptive cover, trace, share, interpolate)
//   <folder>/rtgi_<tag>_where.bin      diagnostic: where the baseline's rays land (on screen, off screen, sky shares; w = share of
//                                      the light that off-screen hits bring)
// float4 per pixel (rgb, 1 = surface), W x H of the traced grid.
// G1 (g1=K, hit=3): the light memory v2 (src/shaders/custom/rtgi_cache.hlsli) built as K frames of the game's loop while standing
// still (the visible pixels into their cells, a G2 gather that makes the cells its rays land on, one relight of every cell);
// the outputs are the gathers of frame K + 1.
//
// Usage: rtgi_v2.exe <ref folder> <cso folder> <rad file in ref_in> <tag> [name=value ...]
//   rays=8 (baseline rays per pixel)  tile=8  share=2 (probe sharing radius)  adaptive=1  seed=1
//   hit=0 (0 off-screen stand-in, 1 ideal light memory, 2 timing only, 3 G1 light memory v2)  prays=4 (x 64 rays per probe)
//   g2only=0  face=2 (facing exponent)  arays=1 (adaptive probes, x 64)  jitter=0 (probe placement)
//   g1=0 (frames of the light memory loop; needs hit=3)  g1rays=16 (relight rays per cell and frame)
//   g3=0 (bits: 1 the probes' direction term at each pixel's normal, 2 contact rays)  crad=30 (contact radius, tenths of a
//   probe tile)  crays=8 (contact rays per pixel)

#define _CRT_SECURE_NO_WARNINGS
#include <d3d12.h>
#include <dxgi1_6.h>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#pragma comment(lib, "d3d12.lib")
#pragma comment(lib, "dxgi.lib")

#define CHECK(x)                                                                                                         \
    do                                                                                                                   \
    {                                                                                                                    \
        HRESULT hr_ = (x);                                                                                               \
        if (FAILED(hr_))                                                                                                 \
        {                                                                                                                \
            printf("FAILED %s (0x%08x) line %d\n", #x, (unsigned)hr_, __LINE__);                                         \
            exit(1);                                                                                                     \
        }                                                                                                                \
    } while (0)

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
    d.resize(ftell(f));
    fseek(f, 0, SEEK_SET);
    fread(d.data(), 1, d.size(), f);
    fclose(f);
    return d;
}

static ID3D12Device5* g_dev;
static ID3D12GraphicsCommandList4* g_cl;

static ID3D12Resource* makeBuffer(UINT64 size, D3D12_HEAP_TYPE heap, D3D12_RESOURCE_STATES state,
    D3D12_RESOURCE_FLAGS flags = D3D12_RESOURCE_FLAG_NONE)
{
    D3D12_HEAP_PROPERTIES hp = {};
    hp.Type = heap;
    D3D12_RESOURCE_DESC rd = {};
    rd.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
    rd.Width = size < 256 ? 256 : size;
    rd.Height = 1;
    rd.DepthOrArraySize = 1;
    rd.MipLevels = 1;
    rd.SampleDesc.Count = 1;
    rd.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
    rd.Flags = flags;
    ID3D12Resource* r = nullptr;
    CHECK(g_dev->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &rd, state, nullptr, IID_PPV_ARGS(&r)));
    return r;
}

static ID3D12Resource* upload(const void* data, UINT64 size)
{
    ID3D12Resource* r = makeBuffer(size, D3D12_HEAP_TYPE_UPLOAD, D3D12_RESOURCE_STATE_GENERIC_READ);
    void* p = nullptr;
    CHECK(r->Map(0, nullptr, &p));
    memcpy(p, data, size);
    r->Unmap(0, nullptr);
    return r;
}

// a buffer with its current state, moved between UAV and SRV use by barriers
struct Buf
{
    ID3D12Resource* r = nullptr;
    D3D12_RESOURCE_STATES s = D3D12_RESOURCE_STATE_COMMON;
    UINT64 size = 0;
};

static void toState(Buf& b, D3D12_RESOURCE_STATES s)
{
    if (b.r == nullptr || b.s == s)
        return;
    D3D12_RESOURCE_BARRIER bar = {};
    bar.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    bar.Transition.pResource = b.r;
    bar.Transition.StateBefore = b.s;
    bar.Transition.StateAfter = s;
    bar.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
    g_cl->ResourceBarrier(1, &bar);
    b.s = s;
}

static Buf gpuBuf(UINT64 size, bool uav)
{
    Buf b;
    b.size = size;
    b.s = uav ? D3D12_RESOURCE_STATE_UNORDERED_ACCESS : D3D12_RESOURCE_STATE_COPY_DEST;
    b.r = makeBuffer(size, D3D12_HEAP_TYPE_DEFAULT, b.s, uav ? D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS : D3D12_RESOURCE_FLAG_NONE);
    return b;
}

static std::vector<ID3D12Resource*> g_keep;   // upload buffers alive until the list ran

static Buf srvFrom(const std::vector<char>& d)
{
    Buf b = gpuBuf(d.size(), false);
    ID3D12Resource* up = upload(d.data(), d.size());
    g_keep.push_back(up);
    g_cl->CopyBufferRegion(b.r, 0, up, 0, d.size());
    toState(b, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
    return b;
}

struct PassConsts
{
    UINT mode, step, rays, seed, count, tile, flags, hitModel, iter, cacheMode, parity, relightRays;
};

static UINT opt(int argc, char** argv, const char* name, UINT def)
{
    size_t n = strlen(name);
    for (int i = 5; i < argc; ++i)
        if (strncmp(argv[i], name, n) == 0 && argv[i][n] == '=')
            return (UINT)atoi(argv[i] + n + 1);
    return def;
}

int main(int argc, char** argv)
{
    setvbuf(stdout, nullptr, _IONBF, 0);   // a crash keeps what was printed
    if (argc < 5)
    {
        printf("usage: rtgi_v2 <ref folder> <cso folder> <rad file> <tag> [name=value ...] (see the header)\n");
        return 1;
    }
    std::string folder = argv[1], cso = std::string(argv[2]) + "/", in = folder + "/ref_in/";
    std::string radName = argv[3], tag = argv[4];
    const UINT baseRays = opt(argc, argv, "rays", 8), tile = opt(argc, argv, "tile", 8), filterRad = opt(argc, argv, "share", 2);
    const UINT adaptive = opt(argc, argv, "adaptive", 1), seed = opt(argc, argv, "seed", 1), hitModel = opt(argc, argv, "hit", 0);
    const UINT probeRays = opt(argc, argv, "prays", 4), g2only = opt(argc, argv, "g2only", 0), facePow = opt(argc, argv, "face", 2);
    const UINT adaptRays = opt(argc, argv, "arays", 1), placeJitter = opt(argc, argv, "jitter", 0);
    const UINT g1Frames = opt(argc, argv, "g1", 0), g1Rays = opt(argc, argv, "g1rays", 16);
    const UINT g3 = opt(argc, argv, "g3", 0), cradTenths = opt(argc, argv, "crad", 30), cRays = opt(argc, argv, "crays", 8);

    std::vector<char> scene = readFile(in + "gi_scene.bin");
    const float* sc = (const float*)scene.data();
    UINT W = (UINT)sc[0], H = (UINT)sc[1];
    int ntri = 0;
    {
        FILE* f = fopen((in + "params.txt").c_str(), "r");
        char k[64];
        while (f && fscanf(f, "%63s", k) == 1)
        {
            if (std::string(k) == "ntri")
                fscanf(f, "%d", &ntri);
        }
        if (f)
            fclose(f);
    }
    std::vector<char> tris = readFile(in + "tris.bin");
    static const char* kHit[] = { "stand-in (sun + sky)", "ideal light memory (3-bounce paths)", "timing only", "G1 light memory v2" };
    printf("%s: %d triangles, %ux%u traced pixels, hit light %s, off-screen hits: %s%s\n", folder.c_str(), ntri, W, H,
        radName.c_str(), kHit[hitModel < 4 ? hitModel : 0], g1Frames ? " (built over frames standing still)" : "");

    // ---- device (the high-performance GPU) ----
    IDXGIFactory6* fac = nullptr;
    IDXGIAdapter1* adapter = nullptr;
    CHECK(CreateDXGIFactory1(IID_PPV_ARGS(&fac)));
    CHECK(fac->EnumAdapterByGpuPreference(0, DXGI_GPU_PREFERENCE_HIGH_PERFORMANCE, IID_PPV_ARGS(&adapter)));
    CHECK(D3D12CreateDevice(adapter, D3D_FEATURE_LEVEL_12_1, IID_PPV_ARGS(&g_dev)));
    D3D12_COMMAND_QUEUE_DESC qd = {};
    qd.Type = D3D12_COMMAND_LIST_TYPE_DIRECT;
    ID3D12CommandQueue* queue;
    CHECK(g_dev->CreateCommandQueue(&qd, IID_PPV_ARGS(&queue)));
    ID3D12CommandAllocator* alloc;
    CHECK(g_dev->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&alloc)));
    CHECK(g_dev->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, alloc, nullptr, IID_PPV_ARGS(&g_cl)));
    ID3D12Fence* fence;
    CHECK(g_dev->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&fence)));
    UINT64 fenceVal = 0;
    HANDLE ev = CreateEvent(nullptr, FALSE, FALSE, nullptr);
    auto submitWait = [&]() {
        CHECK(g_cl->Close());
        ID3D12CommandList* lists[] = { g_cl };
        queue->ExecuteCommandLists(1, lists);
        CHECK(queue->Signal(fence, ++fenceVal));
        fence->SetEventOnCompletion(fenceVal, ev);
        WaitForSingleObject(ev, INFINITE);
        CHECK(alloc->Reset());
        CHECK(g_cl->Reset(alloc, nullptr));
    };

    // ---- inputs ----
    Buf bTri = srvFrom(tris);
    Buf bPos = srvFrom(readFile(in + "gi_pos.bin"));
    Buf bNrm = srvFrom(readFile(in + "gi_nrm.bin"));
    Buf bGn = srvFrom(readFile(in + "gi_gnrm.bin"));
    Buf bAlb = srvFrom(readFile(in + "gi_trialb.bin"));
    Buf bRad = srvFrom(readFile(in + radName));
    Buf bPxAlb = srvFrom(readFile(in + "gi_alb.bin"));
    Buf bPxDir = srvFrom(readFile(in + "gi_direct.bin"));
    std::vector<char> sceneCb(512, 0);
    memcpy(sceneCb.data(), scene.data(), scene.size() < 272 ? scene.size() : 272);
    {
        const float g3row[4] = { cradTenths / 10.0f, (float)cRays, 0.0f, 0.0f };   // rtgi_common.hlsli g_g3 (row 17)
        memcpy(sceneCb.data() + 272, g3row, sizeof(g3row));
    }
    ID3D12Resource* cbScene = upload(sceneCb.data(), sceneCb.size());

    // ---- acceleration structures ----
    D3D12_RAYTRACING_GEOMETRY_DESC geo = {};
    geo.Type = D3D12_RAYTRACING_GEOMETRY_TYPE_TRIANGLES;
    geo.Flags = D3D12_RAYTRACING_GEOMETRY_FLAG_OPAQUE;
    geo.Triangles.VertexBuffer.StartAddress = bTri.r->GetGPUVirtualAddress();
    geo.Triangles.VertexBuffer.StrideInBytes = 12;
    geo.Triangles.VertexCount = (UINT)ntri * 3;
    geo.Triangles.VertexFormat = DXGI_FORMAT_R32G32B32_FLOAT;
    D3D12_BUILD_RAYTRACING_ACCELERATION_STRUCTURE_INPUTS bin = {};
    bin.Type = D3D12_RAYTRACING_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL;
    bin.Flags = D3D12_RAYTRACING_ACCELERATION_STRUCTURE_BUILD_FLAG_PREFER_FAST_TRACE;
    bin.DescsLayout = D3D12_ELEMENTS_LAYOUT_ARRAY;
    bin.NumDescs = 1;
    bin.pGeometryDescs = &geo;
    D3D12_RAYTRACING_ACCELERATION_STRUCTURE_PREBUILD_INFO bpre = {};
    g_dev->GetRaytracingAccelerationStructurePrebuildInfo(&bin, &bpre);
    ID3D12Resource* blas = makeBuffer(bpre.ResultDataMaxSizeInBytes, D3D12_HEAP_TYPE_DEFAULT,
        D3D12_RESOURCE_STATE_RAYTRACING_ACCELERATION_STRUCTURE, D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS);
    ID3D12Resource* scratchAs = makeBuffer(bpre.ScratchDataSizeInBytes, D3D12_HEAP_TYPE_DEFAULT,
        D3D12_RESOURCE_STATE_UNORDERED_ACCESS, D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS);
    D3D12_BUILD_RAYTRACING_ACCELERATION_STRUCTURE_DESC bb = {};
    bb.Inputs = bin;
    bb.DestAccelerationStructureData = blas->GetGPUVirtualAddress();
    bb.ScratchAccelerationStructureData = scratchAs->GetGPUVirtualAddress();
    g_cl->BuildRaytracingAccelerationStructure(&bb, 0, nullptr);
    D3D12_RESOURCE_BARRIER uavb = {};
    uavb.Type = D3D12_RESOURCE_BARRIER_TYPE_UAV;
    uavb.UAV.pResource = blas;
    g_cl->ResourceBarrier(1, &uavb);
    D3D12_RAYTRACING_INSTANCE_DESC inst = {};
    inst.Transform[0][0] = inst.Transform[1][1] = inst.Transform[2][2] = 1.0f;
    inst.InstanceMask = 0xFF;
    inst.AccelerationStructure = blas->GetGPUVirtualAddress();
    ID3D12Resource* instBuf = upload(&inst, sizeof(inst));
    D3D12_BUILD_RAYTRACING_ACCELERATION_STRUCTURE_INPUTS tin = {};
    tin.Type = D3D12_RAYTRACING_ACCELERATION_STRUCTURE_TYPE_TOP_LEVEL;
    tin.DescsLayout = D3D12_ELEMENTS_LAYOUT_ARRAY;
    tin.NumDescs = 1;
    tin.InstanceDescs = instBuf->GetGPUVirtualAddress();
    D3D12_RAYTRACING_ACCELERATION_STRUCTURE_PREBUILD_INFO tpre = {};
    g_dev->GetRaytracingAccelerationStructurePrebuildInfo(&tin, &tpre);
    ID3D12Resource* tlas = makeBuffer(tpre.ResultDataMaxSizeInBytes, D3D12_HEAP_TYPE_DEFAULT,
        D3D12_RESOURCE_STATE_RAYTRACING_ACCELERATION_STRUCTURE, D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS);
    ID3D12Resource* tscratch = makeBuffer(tpre.ScratchDataSizeInBytes, D3D12_HEAP_TYPE_DEFAULT,
        D3D12_RESOURCE_STATE_UNORDERED_ACCESS, D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS);
    D3D12_BUILD_RAYTRACING_ACCELERATION_STRUCTURE_DESC tb = {};
    tb.Inputs = tin;
    tb.DestAccelerationStructureData = tlas->GetGPUVirtualAddress();
    tb.ScratchAccelerationStructureData = tscratch->GetGPUVirtualAddress();
    g_cl->BuildRaytracingAccelerationStructure(&tb, 0, nullptr);
    uavb.UAV.pResource = tlas;
    g_cl->ResourceBarrier(1, &uavb);

    // ---- working buffers ----
    const UINT npx = W * H;
    const UINT tilesX = (W + tile - 1) / tile, tilesY = (H + tile - 1) / tile, nBase = tilesX * tilesY;
    const UINT sub = tile / 2 > 0 ? tile / 2 : 1;
    const UINT subX = (W + sub - 1) / sub, subY = (H + sub - 1) / sub, nSub = subX * subY;
    const UINT maxProbes = nBase + nSub;
    const UINT kCacheCap = 1u << 20, kCacheStride = 24;   // rtgi_common.hlsli / rtgi_cache.hlsli
    Buf bRaw = gpuBuf((UINT64)npx * 16, true), bA = gpuBuf((UINT64)npx * 16, true), bB = gpuBuf((UINT64)npx * 16, true);
    Buf bG2 = gpuBuf((UINT64)npx * 16, true);
    Buf bProbeA = gpuBuf((UINT64)maxProbes * 128, true), bProbeB = gpuBuf((UINT64)maxProbes * 128, true);   // 8 float4 each
    Buf bC1 = gpuBuf((UINT64)npx * 16, true), bC2 = gpuBuf((UINT64)npx * 16, true);   // G3 contact result
    Buf bScratch = gpuBuf((UINT64)(nSub + 4) * 4, true);
    Buf bDummy0 = gpuBuf(256, true), bDummy1 = gpuBuf(256, true);   // unused u0 / u1 slots
    Buf bCache = gpuBuf(g1Frames ? (UINT64)kCacheCap * kCacheStride * 4 : 256, true);
    Buf bStats = gpuBuf(256, true);
    submitWait();
    g_keep.clear();

    // ---- root signature: t0 TLAS, t1..t10, u0..u4, b0 scene, b1 pass constants ----
    D3D12_ROOT_PARAMETER rp[18] = {};
    for (int i = 0; i < 11; ++i)
    {
        rp[i].ParameterType = D3D12_ROOT_PARAMETER_TYPE_SRV;
        rp[i].Descriptor.ShaderRegister = i;
    }
    for (int i = 0; i < 5; ++i)
    {
        rp[11 + i].ParameterType = D3D12_ROOT_PARAMETER_TYPE_UAV;
        rp[11 + i].Descriptor.ShaderRegister = i;
    }
    rp[16].ParameterType = D3D12_ROOT_PARAMETER_TYPE_CBV;
    rp[16].Descriptor.ShaderRegister = 0;
    rp[17].ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
    rp[17].Constants.ShaderRegister = 1;
    rp[17].Constants.Num32BitValues = 12;
    D3D12_ROOT_SIGNATURE_DESC rsd = {};
    rsd.NumParameters = 18;
    rsd.pParameters = rp;
    ID3DBlob* rsBlob = nullptr;
    ID3DBlob* rsErr = nullptr;
    if (FAILED(D3D12SerializeRootSignature(&rsd, D3D_ROOT_SIGNATURE_VERSION_1, &rsBlob, &rsErr)))
    {
        printf("root signature: %s\n", rsErr ? (const char*)rsErr->GetBufferPointer() : "?");
        return 1;
    }
    ID3D12RootSignature* rs;
    CHECK(g_dev->CreateRootSignature(0, rsBlob->GetBufferPointer(), rsBlob->GetBufferSize(), IID_PPV_ARGS(&rs)));
    auto pso = [&](const char* name) {
        if (getenv("RTGI_TRACE"))
            printf("pipeline %s\n", name);
        std::vector<char> code = readFile(cso + name + ".cso");
        D3D12_COMPUTE_PIPELINE_STATE_DESC pd = {};
        pd.pRootSignature = rs;
        pd.CS.pShaderBytecode = code.data();
        pd.CS.BytecodeLength = code.size();
        ID3D12PipelineState* p;
        CHECK(g_dev->CreateComputePipelineState(&pd, IID_PPV_ARGS(&p)));
        return p;
    };
    ID3D12PipelineState* psoPp = pso("PpTrace");
    ID3D12PipelineState* psoAt = pso("Atrous");
    ID3D12PipelineState* psoWhere = pso("PpWhere");
    ID3D12PipelineState* psoPlace = pso("ProbePlace");
    ID3D12PipelineState* psoCover = pso("ProbeCover");
    ID3D12PipelineState* psoTrace = pso("ProbeTrace");
    ID3D12PipelineState* psoFilter = pso("ProbeFilter");
    ID3D12PipelineState* psoInterp = pso("ProbeInterp");
    ID3D12PipelineState* psoCClear = pso("CacheClear");
    ID3D12PipelineState* psoCWrite = pso("CacheWritePixels");
    ID3D12PipelineState* psoCResolve = pso("CacheResolve");
    ID3D12PipelineState* psoCRelight = pso("CacheRelight");
    ID3D12PipelineState* psoCStats = pso("CacheStats");
    ID3D12PipelineState* psoKTrace = pso("ContactTrace");
    ID3D12PipelineState* psoKFilter = pso("ContactFilter");

    // ---- timing ----
    ID3D12QueryHeap* qh;
    D3D12_QUERY_HEAP_DESC qhd = {};
    qhd.Type = D3D12_QUERY_HEAP_TYPE_TIMESTAMP;
    qhd.Count = 256;
    CHECK(g_dev->CreateQueryHeap(&qhd, IID_PPV_ARGS(&qh)));
    ID3D12Resource* qrb = makeBuffer(256 * 8, D3D12_HEAP_TYPE_READBACK, D3D12_RESOURCE_STATE_COPY_DEST);
    UINT q = 0;
    std::vector<std::string> qNames;
    auto stamp = [&](const char* name) {
        g_cl->EndQuery(qh, D3D12_QUERY_TYPE_TIMESTAMP, q++);
        qNames.push_back(name);
    };

    // one dispatch: t7 / t8 inputs and u0 / u1 / u2 outputs (nullptr = a dummy of the right kind), then UAV barriers
    auto run = [&](ID3D12PipelineState* p, PassConsts pc, Buf* t7, Buf* t8, Buf* u0, Buf* u1, Buf* u2, UINT gx, UINT gy) {
        Buf* uavs[5] = { u0 ? u0 : &bDummy0, u1 ? u1 : &bDummy1, u2 ? u2 : &bScratch, &bCache, &bStats };
        Buf* srvs[2] = { t7 ? t7 : &bPos, t8 ? t8 : &bPos };
        for (Buf* b : srvs)
            if (b != &bPos)
                toState(*b, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
        for (Buf* b : uavs)
            toState(*b, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
        g_cl->SetPipelineState(p);
        g_cl->SetComputeRootSignature(rs);
        g_cl->SetComputeRootShaderResourceView(0, tlas->GetGPUVirtualAddress());
        g_cl->SetComputeRootShaderResourceView(1, bPos.r->GetGPUVirtualAddress());
        g_cl->SetComputeRootShaderResourceView(2, bNrm.r->GetGPUVirtualAddress());
        g_cl->SetComputeRootShaderResourceView(3, bGn.r->GetGPUVirtualAddress());
        g_cl->SetComputeRootShaderResourceView(4, bTri.r->GetGPUVirtualAddress());
        g_cl->SetComputeRootShaderResourceView(5, bAlb.r->GetGPUVirtualAddress());
        g_cl->SetComputeRootShaderResourceView(6, bRad.r->GetGPUVirtualAddress());
        g_cl->SetComputeRootShaderResourceView(7, srvs[0]->r->GetGPUVirtualAddress());
        g_cl->SetComputeRootShaderResourceView(8, srvs[1]->r->GetGPUVirtualAddress());
        g_cl->SetComputeRootShaderResourceView(9, bPxAlb.r->GetGPUVirtualAddress());
        g_cl->SetComputeRootShaderResourceView(10, bPxDir.r->GetGPUVirtualAddress());
        for (int i = 0; i < 5; ++i)
            g_cl->SetComputeRootUnorderedAccessView(11 + i, uavs[i]->r->GetGPUVirtualAddress());
        g_cl->SetComputeRootConstantBufferView(16, cbScene->GetGPUVirtualAddress());
        pc.hitModel = hitModel;
        g_cl->SetComputeRoot32BitConstants(17, 12, &pc, 0);
        g_cl->Dispatch(gx, gy, 1);
        D3D12_RESOURCE_BARRIER u[5] = {};
        for (int i = 0; i < 5; ++i)
        {
            u[i].Type = D3D12_RESOURCE_BARRIER_TYPE_UAV;
            u[i].UAV.pResource = uavs[i]->r;
        }
        g_cl->ResourceBarrier(5, u);
    };
    auto zero = [&](Buf& b) {
        std::vector<char> zeros((size_t)b.size, 0);
        ID3D12Resource* up = upload(zeros.data(), zeros.size());
        g_keep.push_back(up);
        toState(b, D3D12_RESOURCE_STATE_COPY_DEST);
        g_cl->CopyBufferRegion(b.r, 0, up, 0, zeros.size());
    };
    const UINT gx = (W + 7) / 8, gy = (H + 7) / 8;
    const UINT cacheGroups = (kCacheCap + 63) / 64;

    // the RTGI v1 gather: N rays per pixel + a-trous 1, 2, 4 (into bA; raw in bRaw)
    auto runBase = [&](UINT cacheMode, UINT parity) {
        run(psoPp, { 0, 1, baseRays, seed, 0, tile, 0, 0, 0, cacheMode, parity, 0 }, nullptr, nullptr, &bRaw, nullptr, nullptr, gx, gy);
        stamp("base trace");
        run(psoAt, { 0, 1, 0, seed, 0, tile, 0, 0, 0, cacheMode, parity, 0 }, &bRaw, nullptr, &bA, nullptr, nullptr, gx, gy);
        run(psoAt, { 0, 2, 0, seed, 0, tile, 0, 0, 0, cacheMode, parity, 0 }, &bA, nullptr, &bB, nullptr, nullptr, gx, gy);
        run(psoAt, { 0, 4, 0, seed, 0, tile, 0, 0, 0, cacheMode, parity, 0 }, &bB, nullptr, &bA, nullptr, nullptr, gx, gy);
        stamp("base filter");
    };
    // G2: screen probes (into bG2)
    auto runG2 = [&](UINT cacheMode, UINT parity, UINT frameSeed) {
        zero(bScratch);
        stamp("g2 start");
        run(psoPlace, { placeJitter, facePow, 0, frameSeed, 0, tile, 0, 0, 0, cacheMode, parity, 0 }, nullptr, nullptr, nullptr,
            &bProbeA, nullptr, (tilesX + 7) / 8, (tilesY + 7) / 8);
        run(psoCover, { adaptive, facePow, 0, frameSeed, 0, tile, 0, 0, 0, cacheMode, parity, 0 }, nullptr, nullptr, nullptr,
            &bProbeA, &bScratch, (subX + 7) / 8, (subY + 7) / 8);
        stamp("g2 place");
        run(psoTrace, { 0, facePow, probeRays, frameSeed, adaptRays, tile, 0, 0, 0, cacheMode, parity, 0 }, nullptr, nullptr, nullptr,
            &bProbeA, &bScratch, 256, (maxProbes + 255) / 256);
        stamp("g2 trace");
        run(psoFilter, { 0, facePow, 0, frameSeed, 0, tile, filterRad, 0, 0, cacheMode, parity, 0 }, nullptr, &bProbeA, nullptr,
            &bProbeB, &bScratch, (maxProbes + 63) / 64, 1);
        Buf* contact = nullptr;
        if (g3 & 2u)
        {
            stamp("g2 share");
            run(psoKTrace, { 0, 1, 0, frameSeed, 0, tile, 0, 0, 0, cacheMode, parity, 0 }, nullptr, nullptr, &bC1, nullptr, nullptr,
                gx, gy);
            run(psoKFilter, { 0, 1, 0, frameSeed, 0, tile, 0, 0, 0, cacheMode, parity, 0 }, &bC1, nullptr, &bC2, nullptr, nullptr,
                gx, gy);
            run(psoKFilter, { 0, 2, 0, frameSeed, 0, tile, 0, 0, 0, cacheMode, parity, 0 }, &bC2, nullptr, &bC1, nullptr, nullptr,
                gx, gy);
            stamp("g3 contact");
            contact = &bC1;
        }
        run(psoInterp, { g3, facePow, 0, frameSeed, 0, tile, 0, 0, 0, cacheMode, parity, 0 }, contact, &bProbeB, &bG2, nullptr,
            &bScratch, gx, gy);
        stamp("g2 share + interpolate");
    };

    // ---- G1: the light memory built over g1Frames frames standing still ----
    UINT parity = 0;
    zero(bStats);
    stamp("start");
    if (g1Frames)
    {
        run(psoCClear, {}, nullptr, nullptr, nullptr, nullptr, nullptr, cacheGroups, 1);
        run(psoCWrite, {}, nullptr, nullptr, nullptr, nullptr, nullptr, gx, gy);
        run(psoCResolve, {}, nullptr, nullptr, nullptr, nullptr, nullptr, cacheGroups, 1);
        stamp("g1 pixels");
        for (UINT k = 0; k < g1Frames; ++k)
        {
            runG2(2, parity, seed * 1000 + k);   // this frame's gather: makes the cells its rays land on
            run(psoCRelight, { 0, 0, 0, seed, 0, tile, 0, 0, k, 2, parity, g1Rays }, nullptr, nullptr, nullptr, nullptr, nullptr,
                cacheGroups, 1);
            stamp("g1 relight");
            parity ^= 1u;
        }
        zero(bStats);
    }
    const UINT cm = g1Frames ? 2u : 0u;
    UINT t0Base = q;
    if (!g2only)
    {
        runBase(cm, parity);
        run(psoWhere, { 0, 1, baseRays, seed, 0, tile, 0, 0, 0, cm, parity, 0 }, nullptr, nullptr, &bB, nullptr, nullptr, gx, gy);
    }
    UINT t1Base = q;
    runG2(cm, parity, seed);
    UINT t1G2 = q;
    if (g1Frames)
        run(psoCStats, {}, nullptr, nullptr, nullptr, nullptr, nullptr, cacheGroups, 1);
    stamp("end");
    g_cl->ResolveQueryData(qh, D3D12_QUERY_TYPE_TIMESTAMP, 0, q, qrb, 0);

    // ---- read back ----
    struct Out
    {
        Buf* b;
        std::string name;
    } outs[] = { { &bRaw, "base_raw" }, { &bA, "base" }, { &bG2, "g2" }, { &bB, "where" } };
    std::vector<ID3D12Resource*> rbs;
    for (auto& o : outs)
    {
        if (g2only && o.b != &bG2)
        {
            rbs.push_back(nullptr);
            continue;
        }
        ID3D12Resource* rb = makeBuffer(o.b->size, D3D12_HEAP_TYPE_READBACK, D3D12_RESOURCE_STATE_COPY_DEST);
        toState(*o.b, D3D12_RESOURCE_STATE_COPY_SOURCE);
        g_cl->CopyBufferRegion(rb, 0, o.b->r, 0, o.b->size);
        rbs.push_back(rb);
    }
    ID3D12Resource* srb = makeBuffer(bScratch.size, D3D12_HEAP_TYPE_READBACK, D3D12_RESOURCE_STATE_COPY_DEST);
    toState(bScratch, D3D12_RESOURCE_STATE_COPY_SOURCE);
    g_cl->CopyBufferRegion(srb, 0, bScratch.r, 0, bScratch.size);
    ID3D12Resource* strb = makeBuffer(bStats.size, D3D12_HEAP_TYPE_READBACK, D3D12_RESOURCE_STATE_COPY_DEST);
    toState(bStats, D3D12_RESOURCE_STATE_COPY_SOURCE);
    g_cl->CopyBufferRegion(strb, 0, bStats.r, 0, bStats.size);
    submitWait();

    UINT64 freq = 0;
    queue->GetTimestampFrequency(&freq);
    {
        UINT64* t = nullptr;
        qrb->Map(0, nullptr, (void**)&t);
        auto ms = [&](UINT a, UINT b) { return (t[b] - t[a]) * 1000.0 / freq; };
        double relight = 0.0;
        for (UINT i = 1; i < t0Base; ++i)
            if (qNames[i] == "g1 relight")
                relight += ms(i - 1, i);
        printf("GPU:");
        if (g1Frames)
            printf(" G1 build %u frames %.2f ms (relight %.2f ms per frame);", g1Frames, ms(0, t0Base - 1), relight / g1Frames);
        double base = 0.0, g2 = 0.0;
        for (UINT i = t0Base; i < q; ++i)
        {
            const std::string& n = qNames[i];
            if (n.rfind("base", 0) == 0)
                base += ms(i - 1, i);
            else if (n.rfind("g2", 0) == 0 || n.rfind("g3", 0) == 0)
                g2 += ms(i - 1, i);
        }
        if (!g2only)
            printf(" baseline %.2f ms;", base);
        printf(" G2 %.2f ms", g2);
        for (UINT i = t1Base; i < t1G2; ++i)
            printf("%s %s %.2f", i == t1Base ? " (" : ",", qNames[i].c_str(), ms(i - 1, i));
        printf(")\n");
        qrb->Unmap(0, nullptr);
    }
    {
        UINT* s = nullptr;
        srb->Map(0, nullptr, (void**)&s);
        UINT nAdapt = s[0], nFall = s[1 + nSub];
        printf("G2: %u base probes (%ux%u tiles of %u), %u adaptive (%.1f %% of %u sub-tiles), %u pixels on their own rays "
               "(%.2f %%); rays: baseline %.2f M, G2 %.2f M\n",
            nBase, tilesX, tilesY, tile, nAdapt, 100.0 * nAdapt / nSub, nSub, nFall, 100.0 * nFall / npx,
            npx * (double)baseRays / 1e6,
            (nBase * 64.0 * probeRays + nAdapt * 64.0 * (adaptRays ? adaptRays : probeRays) + nFall * 8.0) / 1e6);
        srb->Unmap(0, nullptr);
    }
    if (g1Frames)
    {
        UINT* s = nullptr;
        strb->Map(0, nullptr, (void**)&s);
        double hits = (double)s[2] + s[3] + s[4];
        printf("G1: %u cells (%u seen on screen, %u made by rays), %.2f M relight rays per frame; final gather hits: %.0f %% on "
               "screen, %.0f %% from a cell, %.1f %% not there yet (made now: albedo guess x sun)%s\n",
            s[0], s[1], s[0] - s[1], s[0] * (double)g1Rays / 1e6, 100.0 * s[2] / (hits > 0 ? hits : 1),
            100.0 * s[3] / (hits > 0 ? hits : 1), 100.0 * s[4] / (hits > 0 ? hits : 1), s[5] ? " | table full for some pixels" : "");
        strb->Unmap(0, nullptr);
    }
    for (size_t i = 0; i < rbs.size(); ++i)
    {
        if (rbs[i] == nullptr)
            continue;
        void* p = nullptr;
        rbs[i]->Map(0, nullptr, &p);
        std::string path = folder + "/rtgi_" + tag + "_" + outs[i].name + ".bin";
        FILE* f = fopen(path.c_str(), "wb");
        fwrite(p, 1, (size_t)outs[i].b->size, f);
        fclose(f);
        rbs[i]->Unmap(0, nullptr);
    }
    printf("wrote %s/rtgi_%s_{base_raw,base,g2,where}.bin\nDONE_RTGI_V2\n", folder.c_str(), tag.c_str());
    return 0;
}
