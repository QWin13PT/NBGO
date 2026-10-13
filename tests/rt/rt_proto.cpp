// Stage 1 prototype (ADR-0042): hardware ray tracing (DXR 1.1 inline ray queries) on a plugin snapshot, outside the game.
// Loads the reference input bundle of a snapshot (captures/emu/ref_<name>/ref_in, written by tools/ref_prepare.py: the frame's
// triangles relative to the eye, per-pixel position / normals, sky SH), builds a BLAS + TLAS on the GPU, traces N rays per
// half-res pixel for the sky light (tests/rt/rt_sky_cs.hlsl), times it with GPU timestamps and writes rt_sky.bin (float4 per
// pixel: sky rgb, visibility) for tools/rt_compare.py.
//
// Usage: rt_proto.exe <ref folder> <compiled shader .cso> [rays per pixel 4] [repeats 20]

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

int main(int argc, char** argv)
{
    if (argc < 3)
    {
        printf("usage: rt_proto <ref folder> <shader.cso> [rays 4] [repeats 20]\n");
        return 1;
    }
    std::string dir = std::string(argv[1]) + "/ref_in/";
    std::vector<char> cso = readFile(argv[2]);
    UINT rays = argc > 3 ? (UINT)atoi(argv[3]) : 4;
    int repeats = argc > 4 ? atoi(argv[4]) : 20;

    // ---- params.txt ----
    int ntri = 0, W = 0, H = 0;
    float sh[27] = {};
    {
        FILE* f = fopen((dir + "params.txt").c_str(), "r");
        if (!f)
        {
            printf("no params.txt\n");
            return 1;
        }
        char k[64];
        while (fscanf(f, "%63s", k) == 1)
        {
            std::string key = k;
            if (key == "ntri")
                fscanf(f, "%d", &ntri);
            else if (key == "trace_size")
                fscanf(f, "%d %d", &W, &H);
            else if (key == "sky_sh")
                for (float& x : sh)
                    fscanf(f, "%f", &x);
        }
        fclose(f);
    }
    std::vector<char> tris = readFile(dir + "tris.bin");
    std::vector<char> pos = readFile(dir + "px_pos.bin");
    std::vector<char> nrm = readFile(dir + "px_nrm.bin");
    std::vector<char> gnrm = readFile(dir + "px_gnrm.bin");
    printf("snapshot: %d triangles, %dx%d pixels, %u rays per pixel\n", ntri, W, H, rays);

    // ---- device ----
    // laptops list the integrated GPU first: ask for the high-performance one (the RTX GPU the game runs on)
    IDXGIFactory6* fac = nullptr;
    IDXGIAdapter1* adapter = nullptr;
    CHECK(CreateDXGIFactory1(IID_PPV_ARGS(&fac)));
    CHECK(fac->EnumAdapterByGpuPreference(0, DXGI_GPU_PREFERENCE_HIGH_PERFORMANCE, IID_PPV_ARGS(&adapter)));
    {
        DXGI_ADAPTER_DESC1 ad = {};
        adapter->GetDesc1(&ad);
        printf("adapter: %ls\n", ad.Description);
    }
    CHECK(D3D12CreateDevice(adapter, D3D_FEATURE_LEVEL_12_1, IID_PPV_ARGS(&g_dev)));
    D3D12_FEATURE_DATA_D3D12_OPTIONS5 o5 = {};
    g_dev->CheckFeatureSupport(D3D12_FEATURE_D3D12_OPTIONS5, &o5, sizeof(o5));
    printf("raytracing tier %d (need 11 = DXR 1.1 for inline ray queries)\n", (int)o5.RaytracingTier);
    if (o5.RaytracingTier < D3D12_RAYTRACING_TIER_1_1)
    {
        printf("no DXR 1.1\n");
        return 1;
    }
    D3D12_COMMAND_QUEUE_DESC qd = {};
    qd.Type = D3D12_COMMAND_LIST_TYPE_DIRECT;
    ID3D12CommandQueue* queue;
    CHECK(g_dev->CreateCommandQueue(&qd, IID_PPV_ARGS(&queue)));
    ID3D12CommandAllocator* alloc;
    CHECK(g_dev->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&alloc)));
    ID3D12GraphicsCommandList4* cl;
    CHECK(g_dev->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, alloc, nullptr, IID_PPV_ARGS(&cl)));
    ID3D12Fence* fence;
    CHECK(g_dev->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&fence)));
    UINT64 fenceVal = 0;
    HANDLE ev = CreateEvent(nullptr, FALSE, FALSE, nullptr);
    auto submitWait = [&]() {
        CHECK(cl->Close());
        ID3D12CommandList* lists[] = { cl };
        queue->ExecuteCommandLists(1, lists);
        CHECK(queue->Signal(fence, ++fenceVal));
        fence->SetEventOnCompletion(fenceVal, ev);
        WaitForSingleObject(ev, INFINITE);
        CHECK(alloc->Reset());
        CHECK(cl->Reset(alloc, nullptr));
    };

    // ---- acceleration structures ----
    ID3D12Resource* vbUp = upload(tris.data(), tris.size());
    ID3D12Resource* vb = makeBuffer(tris.size(), D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_STATE_COPY_DEST);
    cl->CopyResource(vb, vbUp);
    D3D12_RESOURCE_BARRIER bar = {};
    bar.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    bar.Transition.pResource = vb;
    bar.Transition.StateBefore = D3D12_RESOURCE_STATE_COPY_DEST;
    bar.Transition.StateAfter = D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
    bar.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
    cl->ResourceBarrier(1, &bar);

    D3D12_RAYTRACING_GEOMETRY_DESC geo = {};
    geo.Type = D3D12_RAYTRACING_GEOMETRY_TYPE_TRIANGLES;
    geo.Flags = D3D12_RAYTRACING_GEOMETRY_FLAG_OPAQUE;
    geo.Triangles.VertexBuffer.StartAddress = vb->GetGPUVirtualAddress();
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
    ID3D12Resource* scratch = makeBuffer(bpre.ScratchDataSizeInBytes, D3D12_HEAP_TYPE_DEFAULT,
        D3D12_RESOURCE_STATE_UNORDERED_ACCESS, D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS);
    D3D12_BUILD_RAYTRACING_ACCELERATION_STRUCTURE_DESC bb = {};
    bb.Inputs = bin;
    bb.DestAccelerationStructureData = blas->GetGPUVirtualAddress();
    bb.ScratchAccelerationStructureData = scratch->GetGPUVirtualAddress();

    ID3D12QueryHeap* qh;
    D3D12_QUERY_HEAP_DESC qhd = {};
    qhd.Type = D3D12_QUERY_HEAP_TYPE_TIMESTAMP;
    qhd.Count = 64;
    CHECK(g_dev->CreateQueryHeap(&qhd, IID_PPV_ARGS(&qh)));
    ID3D12Resource* qrb = makeBuffer(64 * 8, D3D12_HEAP_TYPE_READBACK, D3D12_RESOURCE_STATE_COPY_DEST);
    cl->EndQuery(qh, D3D12_QUERY_TYPE_TIMESTAMP, 0);
    cl->BuildRaytracingAccelerationStructure(&bb, 0, nullptr);
    D3D12_RESOURCE_BARRIER uav = {};
    uav.Type = D3D12_RESOURCE_BARRIER_TYPE_UAV;
    uav.UAV.pResource = blas;
    cl->ResourceBarrier(1, &uav);
    cl->EndQuery(qh, D3D12_QUERY_TYPE_TIMESTAMP, 1);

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
    cl->BuildRaytracingAccelerationStructure(&tb, 0, nullptr);
    uav.UAV.pResource = tlas;
    cl->ResourceBarrier(1, &uav);
    cl->EndQuery(qh, D3D12_QUERY_TYPE_TIMESTAMP, 2);
    cl->ResolveQueryData(qh, D3D12_QUERY_TYPE_TIMESTAMP, 0, 3, qrb, 0);
    submitWait();
    UINT64 freq = 0;
    queue->GetTimestampFrequency(&freq);
    {
        UINT64* t = nullptr;
        qrb->Map(0, nullptr, (void**)&t);
        printf("BLAS build %.2f ms (%.1f MB), TLAS %.3f ms\n", (t[1] - t[0]) * 1000.0 / freq,
            bpre.ResultDataMaxSizeInBytes / 1048576.0, (t[2] - t[1]) * 1000.0 / freq);
        qrb->Unmap(0, nullptr);
    }

    // ---- per-pixel inputs, output ----
    auto makeSrvBuf = [&](const std::vector<char>& d) {
        ID3D12Resource* up = upload(d.data(), d.size());
        ID3D12Resource* b = makeBuffer(d.size(), D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_STATE_COPY_DEST);
        cl->CopyResource(b, up);
        D3D12_RESOURCE_BARRIER tb2 = bar;
        tb2.Transition.pResource = b;
        cl->ResourceBarrier(1, &tb2);
        return b;
    };
    ID3D12Resource* bPos = makeSrvBuf(pos);
    ID3D12Resource* bNrm = makeSrvBuf(nrm);
    ID3D12Resource* bGn = makeSrvBuf(gnrm);
    UINT npx = (UINT)(W * H);
    ID3D12Resource* bOut = makeBuffer((UINT64)npx * 16, D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_STATE_UNORDERED_ACCESS,
        D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS);
    ID3D12Resource* bRb = makeBuffer((UINT64)npx * 16, D3D12_HEAP_TYPE_READBACK, D3D12_RESOURCE_STATE_COPY_DEST);
    submitWait();

    // ---- root signature (t0 TLAS, t1..t3 buffers, u0, b0 constants) + pipeline ----
    D3D12_ROOT_PARAMETER rp[6] = {};
    for (int i = 0; i < 4; ++i)
    {
        rp[i].ParameterType = D3D12_ROOT_PARAMETER_TYPE_SRV;
        rp[i].Descriptor.ShaderRegister = i;
    }
    rp[4].ParameterType = D3D12_ROOT_PARAMETER_TYPE_UAV;
    rp[4].Descriptor.ShaderRegister = 0;
    rp[5].ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
    rp[5].Constants.ShaderRegister = 0;
    rp[5].Constants.Num32BitValues = 4 + 36;
    D3D12_ROOT_SIGNATURE_DESC rsd = {};
    rsd.NumParameters = 6;
    rsd.pParameters = rp;
    ID3DBlob* rsBlob = nullptr;
    ID3DBlob* rsErr = nullptr;
    CHECK(D3D12SerializeRootSignature(&rsd, D3D_ROOT_SIGNATURE_VERSION_1, &rsBlob, &rsErr));
    ID3D12RootSignature* rs;
    CHECK(g_dev->CreateRootSignature(0, rsBlob->GetBufferPointer(), rsBlob->GetBufferSize(), IID_PPV_ARGS(&rs)));
    D3D12_COMPUTE_PIPELINE_STATE_DESC pd = {};
    pd.pRootSignature = rs;
    pd.CS.pShaderBytecode = cso.data();
    pd.CS.BytecodeLength = cso.size();
    ID3D12PipelineState* pso;
    CHECK(g_dev->CreateComputePipelineState(&pd, IID_PPV_ARGS(&pso)));

    UINT consts[40] = { (UINT)W, (UINT)H, rays, 1u };
    for (int i = 0; i < 9; ++i)
        for (int c = 0; c < 3; ++c)
            memcpy(&consts[4 + i * 4 + c], &sh[i * 3 + c], 4);

    // ---- trace: repeats x dispatch, timed ----
    cl->SetPipelineState(pso);
    cl->SetComputeRootSignature(rs);
    cl->SetComputeRootShaderResourceView(0, tlas->GetGPUVirtualAddress());
    cl->SetComputeRootShaderResourceView(1, bPos->GetGPUVirtualAddress());
    cl->SetComputeRootShaderResourceView(2, bNrm->GetGPUVirtualAddress());
    cl->SetComputeRootShaderResourceView(3, bGn->GetGPUVirtualAddress());
    cl->SetComputeRootUnorderedAccessView(4, bOut->GetGPUVirtualAddress());
    cl->SetComputeRoot32BitConstants(5, 40, consts, 0);
    int reps = repeats < 1 ? 1 : (repeats > 30 ? 30 : repeats);
    for (int r = 0; r < reps; ++r)
    {
        cl->EndQuery(qh, D3D12_QUERY_TYPE_TIMESTAMP, 2 * r);
        cl->Dispatch((W + 7) / 8, (H + 7) / 8, 1);
        D3D12_RESOURCE_BARRIER u2 = {};
        u2.Type = D3D12_RESOURCE_BARRIER_TYPE_UAV;
        u2.UAV.pResource = bOut;
        cl->ResourceBarrier(1, &u2);
        cl->EndQuery(qh, D3D12_QUERY_TYPE_TIMESTAMP, 2 * r + 1);
    }
    cl->ResolveQueryData(qh, D3D12_QUERY_TYPE_TIMESTAMP, 0, 2 * reps, qrb, 0);
    D3D12_RESOURCE_BARRIER tb3 = {};
    tb3.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    tb3.Transition.pResource = bOut;
    tb3.Transition.StateBefore = D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
    tb3.Transition.StateAfter = D3D12_RESOURCE_STATE_COPY_SOURCE;
    tb3.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
    cl->ResourceBarrier(1, &tb3);
    cl->CopyResource(bRb, bOut);
    submitWait();
    {
        UINT64* t = nullptr;
        qrb->Map(0, nullptr, (void**)&t);
        double best = 1e9, sum = 0;
        for (int r = 0; r < reps; ++r)
        {
            double ms = (t[2 * r + 1] - t[2 * r]) * 1000.0 / freq;
            best = ms < best ? ms : best;
            sum += ms;
        }
        printf("trace %dx%d x %u rays: %.3f ms (best %.3f ms over %d runs)\n", W, H, rays, sum / reps, best, reps);
        qrb->Unmap(0, nullptr);
    }
    {
        void* p = nullptr;
        bRb->Map(0, nullptr, &p);
        std::string out = std::string(argv[1]) + "/rt_sky.bin";
        FILE* f = fopen(out.c_str(), "wb");
        fwrite(p, 16, npx, f);
        fclose(f);
        bRb->Unmap(0, nullptr);
        printf("wrote %s\nDONE_RT_PROTO\n", out.c_str());
    }
    return 0;
}
