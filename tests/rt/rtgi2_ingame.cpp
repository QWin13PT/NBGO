// RTGI v2 in-game check: runs the game's own D3D12 passes (dist/mgsvcs_shaders/rtgi2_*.cso, from src/shaders/custom/rtgi_v2_cs.hlsl)
// on a snapshot laid out as the game hands it over (tests/rt/rtgi2_ingame_prep.py), in the order and with the constants of
// mgsvcs_rtgi2.h rtgi2_dispatch, for K frames standing still (the light memory kept across them), and writes the ray pass
// output of the last two frames (uint4 per half-res pixel, rt_vis_cs.hlsl's format) for tests/rt/rtgi2_ingame_score.py.
//
// Usage: rtgi2_ingame.exe <ref folder> <cso folder> <tag> [frames 64] [near 1] [probe rays 4] [cell rays 4] [cell every 2]

#define _CRT_SECURE_NO_WARNINGS
#include <d3d12.h>
#include <dxgi1_6.h>
#include <cmath>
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

static std::vector<ID3D12Resource*> g_keep;

static ID3D12Resource* upload(const void* data, UINT64 size)
{
    ID3D12Resource* r = makeBuffer(size, D3D12_HEAP_TYPE_UPLOAD, D3D12_RESOURCE_STATE_GENERIC_READ);
    void* p = nullptr;
    CHECK(r->Map(0, nullptr, &p));
    memcpy(p, data, size);
    r->Unmap(0, nullptr);
    g_keep.push_back(r);
    return r;
}

static void barrier(ID3D12Resource* r, D3D12_RESOURCE_STATES a, D3D12_RESOURCE_STATES b)
{
    D3D12_RESOURCE_BARRIER t = {};
    t.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    t.Transition.pResource = r;
    t.Transition.StateBefore = a;
    t.Transition.StateAfter = b;
    t.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
    g_cl->ResourceBarrier(1, &t);
}

// an input buffer in NON_PIXEL_SHADER_RESOURCE, or a working one in UNORDERED_ACCESS (zeroed)
static ID3D12Resource* srvBuf(const std::vector<char>& d)
{
    ID3D12Resource* b = makeBuffer(d.size(), D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_STATE_COPY_DEST);
    g_cl->CopyBufferRegion(b, 0, upload(d.data(), d.size()), 0, d.size());
    barrier(b, D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
    return b;
}
static ID3D12Resource* uavBuf(UINT64 size, const void* init = nullptr)
{
    ID3D12Resource* b = makeBuffer(size, D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_STATE_COPY_DEST,
        D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS);
    std::vector<char> z((size_t)size, 0);
    if (init)
        memcpy(z.data(), init, (size_t)size);
    g_cl->CopyBufferRegion(b, 0, upload(z.data(), size), 0, size);
    barrier(b, D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
    return b;
}

static unsigned short f2h(float f)
{
    unsigned int x;
    memcpy(&x, &f, 4);
    unsigned int s = (x >> 16) & 0x8000u, e = (x >> 23) & 0xffu, m = x & 0x7fffffu;
    if (e == 255)
        return (unsigned short)(s | 0x7c00u | (m ? 0x200u : 0));
    int ee = (int)e - 127 + 15;
    if (ee >= 31)
        return (unsigned short)(s | 0x7c00u);
    if (ee <= 0)
        return (unsigned short)s;
    return (unsigned short)(s | (ee << 10) | (m >> 13));
}

int main(int argc, char** argv)
{
    setvbuf(stdout, nullptr, _IONBF, 0);
    if (argc < 4)
    {
        printf("usage: rtgi2_ingame <ref folder> <cso folder> <tag> [frames 64] [near 1] [probe rays 4] [cell rays 4] [cell every 2]\n");
        return 1;
    }
    std::string folder = argv[1], cso = std::string(argv[2]) + "/", in = folder + "/ref_in/", tag = argv[3];
    const UINT frames = argc > 4 ? (UINT)atoi(argv[4]) : 64;
    const UINT nearOn = argc > 5 ? (UINT)atoi(argv[5]) : 1;
    const UINT probeRays = argc > 6 ? (UINT)atoi(argv[6]) : 4;
    const UINT cellRays = argc > 7 ? (UINT)atoi(argv[7]) : 4;
    const UINT cellEvery = argc > 8 ? (UINT)atoi(argv[8]) : 2;
    UINT W = 0, H = 0, pitch = 0, ntri = 0;
    float eye[3] = {};
    {
        FILE* f = fopen((in + "ig_params.txt").c_str(), "r");
        if (!f || fscanf(f, "size %u %u %u ntri %u eye %f %f %f", &W, &H, &pitch, &ntri, &eye[0], &eye[1], &eye[2]) != 7)
        {
            printf("bad ig_params.txt (run tests/rt/rtgi2_ingame_prep.py)\n");
            return 1;
        }
        fclose(f);
    }
    printf("%s: %ux%u (pitch %u), %u triangles, %u frames, contact %u, probe rays %u, cell rays %u every %u\n", folder.c_str(), W,
        H, pitch, ntri, frames, nearOn, probeRays, cellRays, cellEvery);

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
    UINT64 fv = 0;
    HANDLE ev = CreateEvent(nullptr, FALSE, FALSE, nullptr);
    auto submitWait = [&]() {
        CHECK(g_cl->Close());
        ID3D12CommandList* lists[] = { g_cl };
        queue->ExecuteCommandLists(1, lists);
        CHECK(queue->Signal(fence, ++fv));
        fence->SetEventOnCompletion(fv, ev);
        WaitForSingleObject(ev, INFINITE);
        CHECK(alloc->Reset());
        CHECK(g_cl->Reset(alloc, nullptr));
        g_keep.clear();
    };

    // inputs, as the game hands them to the ray pass
    // MGSVCS_IG_VB: another vertex file in ref_in (e.g. ig_vb_cards.bin: alpha-cut cards flagged 2, as the game's leaves)
    std::vector<char> vbData = readFile(in + (getenv("MGSVCS_IG_VB") ? getenv("MGSVCS_IG_VB") : "ig_vb.bin"));
    ID3D12Resource* vb = srvBuf(vbData);
    // relief lift check (2026-10-20): MGSVCS_IG_POS = another positions file in ref_in (tests/rt/rt_lift_carve.py: the ground
    // carved as 3D ground relief does), MGSVCS_IG_LIFT = run rt_lift_cs.cso on them first with that longest lift (m)
    const char* posName = getenv("MGSVCS_IG_POS");
    const char* liftEnv = getenv("MGSVCS_IG_LIFT");
    const float liftLen = liftEnv ? (float)atof(liftEnv) : 0.0f;
    std::vector<char> posData = readFile(in + (posName ? posName : "ig_pos.bin"));
    ID3D12Resource* posB = liftLen > 0.0f ? uavBuf(posData.size(), posData.data()) : srvBuf(posData);
    std::vector<char> nrmData = readFile(in + (getenv("MGSVCS_IG_NRM") ? getenv("MGSVCS_IG_NRM") : "ig_nrm.bin"));
    ID3D12Resource* nrmB = liftLen > 0.0f ? uavBuf(nrmData.size(), nrmData.data()) : srvBuf(nrmData);
    ID3D12Resource* adB = srvBuf(readFile(in + "ig_ad.bin"));
    ID3D12Resource* tab = srvBuf(std::vector<char>(256, 0));   // no persistent world here (instance 0 only)
    // the lamp memory as the game's (rt_vis_cs t5 layout), from the reference's lamp list (tests/rt/rtgi2_ingame_prep.py)
    std::vector<char> lampData(128 * 6 * 16, 0);
    {
        FILE* lf = fopen((in + "ig_lamps.bin").c_str(), "rb");
        if (lf)
        {
            fread(lampData.data(), 1, lampData.size(), lf);
            fclose(lf);
        }
    }
    ID3D12Resource* igLamps = srvBuf(lampData);

    // BLAS / TLAS: float4 vertices (stride 16) as the game's stream-out
    D3D12_RAYTRACING_GEOMETRY_DESC geo = {};
    geo.Type = D3D12_RAYTRACING_GEOMETRY_TYPE_TRIANGLES;
    geo.Flags = D3D12_RAYTRACING_GEOMETRY_FLAG_OPAQUE;
    geo.Triangles.VertexBuffer.StartAddress = vb->GetGPUVirtualAddress();
    geo.Triangles.VertexBuffer.StrideInBytes = 16;
    geo.Triangles.VertexCount = ntri * 3;
    geo.Triangles.VertexFormat = DXGI_FORMAT_R32G32B32_FLOAT;
    D3D12_BUILD_RAYTRACING_ACCELERATION_STRUCTURE_INPUTS bin = {};
    bin.Type = D3D12_RAYTRACING_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL;
    bin.Flags = D3D12_RAYTRACING_ACCELERATION_STRUCTURE_BUILD_FLAG_PREFER_FAST_TRACE;
    bin.DescsLayout = D3D12_ELEMENTS_LAYOUT_ARRAY;
    bin.NumDescs = 1;
    bin.pGeometryDescs = &geo;
    D3D12_RAYTRACING_ACCELERATION_STRUCTURE_PREBUILD_INFO bp = {};
    g_dev->GetRaytracingAccelerationStructurePrebuildInfo(&bin, &bp);
    ID3D12Resource* blas = makeBuffer(bp.ResultDataMaxSizeInBytes, D3D12_HEAP_TYPE_DEFAULT,
        D3D12_RESOURCE_STATE_RAYTRACING_ACCELERATION_STRUCTURE, D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS);
    ID3D12Resource* bs = makeBuffer(bp.ScratchDataSizeInBytes, D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_STATE_UNORDERED_ACCESS,
        D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS);
    D3D12_BUILD_RAYTRACING_ACCELERATION_STRUCTURE_DESC bb = {};
    bb.Inputs = bin;
    bb.DestAccelerationStructureData = blas->GetGPUVirtualAddress();
    bb.ScratchAccelerationStructureData = bs->GetGPUVirtualAddress();
    g_cl->BuildRaytracingAccelerationStructure(&bb, 0, nullptr);
    D3D12_RESOURCE_BARRIER ub = {};
    ub.Type = D3D12_RESOURCE_BARRIER_TYPE_UAV;
    ub.UAV.pResource = blas;
    g_cl->ResourceBarrier(1, &ub);
    D3D12_RAYTRACING_INSTANCE_DESC inst = {};
    inst.Transform[0][0] = inst.Transform[1][1] = inst.Transform[2][2] = 1.0f;
    inst.InstanceMask = 0xFF;
    inst.AccelerationStructure = blas->GetGPUVirtualAddress();
    ID3D12Resource* instB = makeBuffer(sizeof(inst), D3D12_HEAP_TYPE_UPLOAD, D3D12_RESOURCE_STATE_GENERIC_READ);
    {
        void* p = nullptr;
        instB->Map(0, nullptr, &p);
        memcpy(p, &inst, sizeof(inst));
        instB->Unmap(0, nullptr);
    }
    D3D12_BUILD_RAYTRACING_ACCELERATION_STRUCTURE_INPUTS tin = {};
    tin.Type = D3D12_RAYTRACING_ACCELERATION_STRUCTURE_TYPE_TOP_LEVEL;
    tin.DescsLayout = D3D12_ELEMENTS_LAYOUT_ARRAY;
    tin.NumDescs = 1;
    tin.InstanceDescs = instB->GetGPUVirtualAddress();
    D3D12_RAYTRACING_ACCELERATION_STRUCTURE_PREBUILD_INFO tp = {};
    g_dev->GetRaytracingAccelerationStructurePrebuildInfo(&tin, &tp);
    ID3D12Resource* tlas = makeBuffer(tp.ResultDataMaxSizeInBytes, D3D12_HEAP_TYPE_DEFAULT,
        D3D12_RESOURCE_STATE_RAYTRACING_ACCELERATION_STRUCTURE, D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS);
    ID3D12Resource* ts = makeBuffer(tp.ScratchDataSizeInBytes, D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_STATE_UNORDERED_ACCESS,
        D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS);
    D3D12_BUILD_RAYTRACING_ACCELERATION_STRUCTURE_DESC tb = {};
    tb.Inputs = tin;
    tb.DestAccelerationStructureData = tlas->GetGPUVirtualAddress();
    tb.ScratchAccelerationStructureData = ts->GetGPUVirtualAddress();
    g_cl->BuildRaytracingAccelerationStructure(&tb, 0, nullptr);
    ub.UAV.pResource = tlas;
    g_cl->ResourceBarrier(1, &ub);
    if (liftLen > 0.0f)
    {
        // relief lift (mgsvcs_rt_lift.h): t0 TLAS, t1 triangles, t2 world triangles, u0 positions, u1 normals, b0 8 constants
        D3D12_ROOT_PARAMETER lp[6] = {};
        for (int i = 0; i < 3; ++i)
        {
            lp[i].ParameterType = D3D12_ROOT_PARAMETER_TYPE_SRV;
            lp[i].Descriptor.ShaderRegister = i;
        }
        for (int i = 0; i < 2; ++i)
        {
            lp[3 + i].ParameterType = D3D12_ROOT_PARAMETER_TYPE_UAV;
            lp[3 + i].Descriptor.ShaderRegister = i;
        }
        lp[5].ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
        lp[5].Constants.Num32BitValues = 8;
        D3D12_ROOT_SIGNATURE_DESC lsd = {};
        lsd.NumParameters = 6;
        lsd.pParameters = lp;
        ID3DBlob* lb = nullptr;
        ID3DBlob* le = nullptr;
        CHECK(D3D12SerializeRootSignature(&lsd, D3D_ROOT_SIGNATURE_VERSION_1, &lb, &le));
        ID3D12RootSignature* lrs;
        CHECK(g_dev->CreateRootSignature(0, lb->GetBufferPointer(), lb->GetBufferSize(), IID_PPV_ARGS(&lrs)));
        std::vector<char> code = readFile(cso + "rt_lift_cs.cso");
        D3D12_COMPUTE_PIPELINE_STATE_DESC pd = {};
        pd.pRootSignature = lrs;
        pd.CS.pShaderBytecode = code.data();
        pd.CS.BytecodeLength = code.size();
        ID3D12PipelineState* lpso;
        CHECK(g_dev->CreateComputePipelineState(&pd, IID_PPV_ARGS(&lpso)));
        float farM = 26.0f;
        UINT c[8] = { pitch, W, H, 0, 0, 0, 0, 0 };
        memcpy(&c[3], &liftLen, 4);
        memcpy(&c[4], &farM, 4);
        g_cl->SetPipelineState(lpso);
        g_cl->SetComputeRootSignature(lrs);
        g_cl->SetComputeRootShaderResourceView(0, tlas->GetGPUVirtualAddress());
        g_cl->SetComputeRootShaderResourceView(1, vb->GetGPUVirtualAddress());
        g_cl->SetComputeRootShaderResourceView(2, tab->GetGPUVirtualAddress());
        g_cl->SetComputeRootUnorderedAccessView(3, posB->GetGPUVirtualAddress());
        g_cl->SetComputeRootUnorderedAccessView(4, nrmB->GetGPUVirtualAddress());
        g_cl->SetComputeRoot32BitConstants(5, 8, c, 0);
        g_cl->Dispatch((W + 7) / 8, (H + 7) / 8, 1);
        barrier(posB, D3D12_RESOURCE_STATE_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
        barrier(nrmB, D3D12_RESOURCE_STATE_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
        printf("relief lift run on %s (longest lift %.3f m)\n", posName ? posName : "ig_pos.bin", liftLen);
    }
    // ADR-0056 S1 check (2026-10-22): MGSVCS_IG_S1 = trace the cached far sun map with the game's shader (rt_s1_cs.cso, the root
    // signature of mgsvcs_rt_s1.h) for both levels in full, as a new generation would, with the light of the positions' extra row
    // (row H, as rt_prep_cs writes it), the camera at E (MGSVCS_IG_EOFF, else the eye: 0), leaf share MGSVCS_IG_SUNLEAF (0.5),
    // bone-weighted casters with MGSVCS_IG_SUNSKIN; writes <folder>/s1_<tag>.bin (2 levels x 2048^2 uint codes) and s1_<tag>.txt
    // (each level's axes, reference, window), prints the GPU time per 1/16 job, and exits (tools/s1_check.py reads them)
    if (getenv("MGSVCS_IG_S1"))
    {
        const UINT N = 2048u;
        const float cells[2] = { 0.5f, 2.0f };
        const float top = 3000.0f;
        float E[3] = { 0.0f, 0.0f, 0.0f };
        if (getenv("MGSVCS_IG_EOFF"))
        {
            sscanf(getenv("MGSVCS_IG_EOFF"), "%f %f %f", &E[0], &E[1], &E[2]);
        }
        const float* er = (const float*)posData.data() + (size_t)H * pitch * 4;   // extra row, element 0: toward the sun
        float L[3] = { er[0], er[1], er[2] };
        const float ll = sqrtf(L[0] * L[0] + L[1] * L[1] + L[2] * L[2]);
        if (!(er[3] > 0.5f) || !(ll > 0.5f))
        {
            printf("no sun direction in the positions' extra row\n");
            return 1;
        }
        for (float& v : L)
        {
            v /= ll;
        }
        float leaf = getenv("MGSVCS_IG_SUNLEAF") ? (float)atof(getenv("MGSVCS_IG_SUNLEAF")) : 0.5f;
        const UINT flags = (getenv("MGSVCS_IG_SUNSKIN") ? 1u : 0u) | 2u;
        D3D12_ROOT_PARAMETER sp[5] = {};
        for (int i = 0; i < 3; ++i)
        {
            sp[i].ParameterType = D3D12_ROOT_PARAMETER_TYPE_SRV;
            sp[i].Descriptor.ShaderRegister = i;
        }
        sp[3].ParameterType = D3D12_ROOT_PARAMETER_TYPE_UAV;
        sp[4].ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
        sp[4].Constants.Num32BitValues = 26;
        D3D12_ROOT_SIGNATURE_DESC ssd = {};
        ssd.NumParameters = 5;
        ssd.pParameters = sp;
        ID3DBlob* sb = nullptr;
        ID3DBlob* se = nullptr;
        CHECK(D3D12SerializeRootSignature(&ssd, D3D_ROOT_SIGNATURE_VERSION_1, &sb, &se));
        ID3D12RootSignature* srs;
        CHECK(g_dev->CreateRootSignature(0, sb->GetBufferPointer(), sb->GetBufferSize(), IID_PPV_ARGS(&srs)));
        std::vector<char> code = readFile(cso + "rt_s1_cs.cso");
        D3D12_COMPUTE_PIPELINE_STATE_DESC pd = {};
        pd.pRootSignature = srs;
        pd.CS.pShaderBytecode = code.data();
        pd.CS.BytecodeLength = code.size();
        ID3D12PipelineState* spso;
        CHECK(g_dev->CreateComputePipelineState(&pd, IID_PPV_ARGS(&spso)));
        const UINT64 mapBytes = (UINT64)N * N * 4u * 4u;   // 4 slots, as the game's
        ID3D12Resource* s1 = makeBuffer(mapBytes, D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_STATE_UNORDERED_ACCESS,
            D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS);
        ID3D12Resource* rb = makeBuffer(mapBytes, D3D12_HEAP_TYPE_READBACK, D3D12_RESOURCE_STATE_COPY_DEST);
        submitWait();   // the inputs and the TLAS first
        ID3D12QueryHeap* sq;
        D3D12_QUERY_HEAP_DESC sqd = {};
        sqd.Type = D3D12_QUERY_HEAP_TYPE_TIMESTAMP;
        sqd.Count = 64;
        CHECK(g_dev->CreateQueryHeap(&sqd, IID_PPV_ARGS(&sq)));
        ID3D12Resource* sqrb = makeBuffer(64 * 8, D3D12_HEAP_TYPE_READBACK, D3D12_RESOURCE_STATE_COPY_DEST);
        // the game's basis (mgsvcs_rt_s1.h s1_basis) and window (s1_window)
        float X[3] = { L[2], 0.0f, -L[0] };
        {
            float xl = sqrtf(X[0] * X[0] + X[2] * X[2]);
            if (xl < 1e-4f)
            {
                X[0] = 1.0f;
                X[2] = 0.0f;
                xl = 1.0f;
            }
            X[0] /= xl;
            X[2] /= xl;
        }
        float Y[3] = { L[1] * X[2] - L[2] * X[1], L[2] * X[0] - L[0] * X[2], L[0] * X[1] - L[1] * X[0] };
        const float dref = floorf(E[0] * L[0] + E[1] * L[1] + E[2] * L[2]);
        // MGSVCS_IG_S1CAM "x y z": the camera elsewhere (the window round it), the world where it is: a camera move
        float C[3] = { E[0], E[1], E[2] };
        if (getenv("MGSVCS_IG_S1CAM"))
        {
            float cm[3] = { 0.0f, 0.0f, 0.0f };
            sscanf(getenv("MGSVCS_IG_S1CAM"), "%f %f %f", &cm[0], &cm[1], &cm[2]);
            for (int i = 0; i < 3; ++i)
            {
                C[i] += cm[i];
            }
        }
        int win[2][2];
        g_cl->SetPipelineState(spso);
        g_cl->SetComputeRootSignature(srs);
        g_cl->SetComputeRootShaderResourceView(0, tlas->GetGPUVirtualAddress());
        g_cl->SetComputeRootShaderResourceView(1, vb->GetGPUVirtualAddress());
        g_cl->SetComputeRootShaderResourceView(2, tab->GetGPUVirtualAddress());
        g_cl->SetComputeRootUnorderedAccessView(3, s1->GetGPUVirtualAddress());
        UINT q = 0;
        for (int k = 0; k < 2; ++k)
        {
            const float cell = cells[k];
            const float u = (C[0] * X[0] + C[1] * X[1] + C[2] * X[2]) / cell;
            const float v = (C[0] * Y[0] + C[1] * Y[1] + C[2] * Y[2]) / cell;
            win[k][0] = (int)floorf(u / 16.0f) * 16 - (int)(N / 2u);
            win[k][1] = (int)floorf(v / 16.0f) * 16 - (int)(N / 2u);
            for (UINT job = 0; job < 16u; ++job)
            {
                UINT c[26] = {};
                memcpy(&c[0], X, 12);
                memcpy(&c[3], &cell, 4);
                memcpy(&c[4], Y, 12);
                memcpy(&c[7], &dref, 4);
                memcpy(&c[8], L, 12);
                memcpy(&c[11], &top, 4);
                memcpy(&c[12], E, 12);
                memcpy(&c[15], &leaf, 4);
                memcpy(&c[16], &win[k][0], 4);
                memcpy(&c[17], &win[k][1], 4);
                c[18] = N;
                c[19] = N / 16u;
                c[20] = 16u;
                c[21] = job;
                c[22] = 0u;
                c[23] = (UINT)(k * 2) * N * N;
                c[24] = N;
                c[25] = flags;
                g_cl->EndQuery(sq, D3D12_QUERY_TYPE_TIMESTAMP, q++);
                g_cl->SetComputeRoot32BitConstants(4, 26, c, 0);
                g_cl->Dispatch(N / 8u, (N / 16u + 7u) / 8u, 1);
                g_cl->EndQuery(sq, D3D12_QUERY_TYPE_TIMESTAMP, q++);
            }
        }
        g_cl->ResolveQueryData(sq, D3D12_QUERY_TYPE_TIMESTAMP, 0, q, sqrb, 0);
        barrier(s1, D3D12_RESOURCE_STATE_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_COPY_SOURCE);
        g_cl->CopyResource(rb, s1);
        submitWait();
        UINT64 f = 0;
        CHECK(queue->GetTimestampFrequency(&f));
        UINT64* ts = nullptr;
        CHECK(sqrb->Map(0, nullptr, (void**)&ts));
        double worst = 0.0, sum = 0.0;
        for (UINT j = 0; j < q / 2u; ++j)
        {
            const double ms = (double)(ts[j * 2 + 1] - ts[j * 2]) * 1000.0 / (double)f;
            worst = ms > worst ? ms : worst;
            sum += ms;
        }
        sqrb->Unmap(0, nullptr);
        const unsigned int* m = nullptr;
        CHECK(rb->Map(0, nullptr, (void**)&m));
        std::string outPath = folder + "/s1_" + tag + ".bin";
        FILE* fo = fopen(outPath.c_str(), "wb");
        UINT hits[2] = { 0u, 0u };
        for (int k = 0; k < 2; ++k)
        {
            const unsigned int* lv = m + (size_t)(k * 2) * N * N;
            fwrite(lv, 4, (size_t)N * N, fo);
            for (size_t i = 0; i < (size_t)N * N; ++i)
            {
                hits[k] += (lv[i] & 0x3fffffffu) != 0u ? 1u : 0u;
            }
        }
        fclose(fo);
        rb->Unmap(0, nullptr);
        std::string metaPath = folder + "/s1_" + tag + ".txt";
        FILE* fm = fopen(metaPath.c_str(), "w");
        fprintf(fm, "E %.6f %.6f %.6f\nL %.8f %.8f %.8f\nX %.8f %.8f %.8f\nY %.8f %.8f %.8f\ndref %.6f\ntop %.3f\nn %u\n", E[0], E[1],
            E[2], L[0], L[1], L[2], X[0], X[1], X[2], Y[0], Y[1], Y[2], dref, top, N);
        for (int k = 0; k < 2; ++k)
        {
            fprintf(fm, "level %d cell %.3f window %d %d\n", k, cells[k], win[k][0], win[k][1]);
        }
        fclose(fm);
        printf("S1: 2 levels x %u^2, light (%.3f %.3f %.3f), texels with a caster %.1f %% / %.1f %%; job (1/16 level) mean %.3f ms, "
            "worst %.3f ms -> %s\n", N, L[0], L[1], L[2], 100.0 * hits[0] / ((double)N * N), 100.0 * hits[1] / ((double)N * N),
            sum / (q / 2u), worst, outPath.c_str());
        return 0;
    }
    // RT stage R2 check (2026-10-20): MGSVCS_IG_SUN = run the game's ray pass (rt_vis_cs.cso, its root signature in
    // mgsvcs_rt.h rt_init) once with that many sun rays and nothing else (no sky rays, lamps, reflections, water), cone
    // MGSVCS_IG_CONE (radians, default the game's 0.01) and leaf share MGSVCS_IG_LEAF (default 1 = solid); writes
    // <folder>/rtsun_<tag>.bin (float per traced pixel, W x H: sun visibility, -1 = not traced) and exits
    if (getenv("MGSVCS_IG_SUN") && atoi(getenv("MGSVCS_IG_SUN")) > 0)
    {
        const UINT sunRays = (UINT)atoi(getenv("MGSVCS_IG_SUN"));
        float cone = getenv("MGSVCS_IG_CONE") ? (float)atof(getenv("MGSVCS_IG_CONE")) : 0.01f;
        float leafS = getenv("MGSVCS_IG_LEAF") ? (float)atof(getenv("MGSVCS_IG_LEAF")) : 1.0f;
        const UINT64 pxB = (UINT64)pitch * H * 16;
        ID3D12Resource* radB = srvBuf(std::vector<char>((size_t)pxB, 0));
        ID3D12Resource* lampsB = srvBuf(std::vector<char>(768 * 16, 0));
        ID3D12Resource* waterB = srvBuf(std::vector<char>((size_t)pxB, 0));
        // MGSVCS_IG_TERR (2026-10-21): the terrain heightfield file in ref_in for t8 (tests/rt/rt_terrain_grid.py; the game's
        // mgsvcs_rt_terrain.h layout, 128 x 521 float4), else zeros (no grid)
        ID3D12Resource* terrB = srvBuf(getenv("MGSVCS_IG_TERR") ? readFile(in + getenv("MGSVCS_IG_TERR")) :
            std::vector<char>((size_t)128 * 521 * 16, 0));
        ID3D12Resource* outV = uavBuf(pxB);
        ID3D12Resource* outL = uavBuf(pxB);
        ID3D12Resource* cacheV = uavBuf((UINT64)(1u << 20) * 16);
        ID3D12Resource* rbV = makeBuffer(pxB, D3D12_HEAP_TYPE_READBACK, D3D12_RESOURCE_STATE_COPY_DEST);
        D3D12_ROOT_PARAMETER vp[13] = {};
        for (int i = 0; i < 7; ++i)
        {
            vp[i].ParameterType = D3D12_ROOT_PARAMETER_TYPE_SRV;
            vp[i].Descriptor.ShaderRegister = i;
        }
        vp[7].ParameterType = D3D12_ROOT_PARAMETER_TYPE_UAV;
        vp[8].ParameterType = D3D12_ROOT_PARAMETER_TYPE_UAV;
        vp[8].Descriptor.ShaderRegister = 1;
        vp[9].ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
        vp[9].Constants.Num32BitValues = 16;
        vp[10].ParameterType = D3D12_ROOT_PARAMETER_TYPE_UAV;
        vp[10].Descriptor.ShaderRegister = 2;
        vp[11].ParameterType = D3D12_ROOT_PARAMETER_TYPE_SRV;
        vp[11].Descriptor.ShaderRegister = 7;
        vp[12].ParameterType = D3D12_ROOT_PARAMETER_TYPE_SRV;
        vp[12].Descriptor.ShaderRegister = 8;
        D3D12_ROOT_SIGNATURE_DESC vsd = {};
        vsd.NumParameters = 13;
        vsd.pParameters = vp;
        ID3DBlob* vb2 = nullptr;
        ID3DBlob* ve = nullptr;
        CHECK(D3D12SerializeRootSignature(&vsd, D3D_ROOT_SIGNATURE_VERSION_1, &vb2, &ve));
        ID3D12RootSignature* vrs;
        CHECK(g_dev->CreateRootSignature(0, vb2->GetBufferPointer(), vb2->GetBufferSize(), IID_PPV_ARGS(&vrs)));
        std::vector<char> code = readFile(cso + "rt_vis_cs.cso");
        D3D12_COMPUTE_PIPELINE_STATE_DESC pd = {};
        pd.pRootSignature = vrs;
        pd.CS.pShaderBytecode = code.data();
        pd.CS.BytecodeLength = code.size();
        ID3D12PipelineState* vpso;
        CHECK(g_dev->CreateComputePipelineState(&pd, IID_PPV_ARGS(&vpso)));
        // MGSVCS_IG_SUNLEAF (2026-10-21): the game's R2a packing, the sun rays' own leaf share + steady samples (bit 28);
        // MGSVCS_IG_SEED: the frame seed (steady rays give the same result for every seed)
        UINT sunC = sunRays;
        if (getenv("MGSVCS_IG_SUNLEAF"))
        {
            float sl = (float)atof(getenv("MGSVCS_IG_SUNLEAF"));
            sl = sl < 0.0f ? 0.0f : (sl > 1.0f ? 1.0f : sl);
            sunC |= 0x10000000u | ((UINT)(sl * 255.0f + 0.5f) << 20);
        }
        // MGSVCS_IG_SUNSKIN (2026-10-21): the game's [lighting] rt_sun_far_skinned, bone-weighted triangles (flag 3 / 3.5) cast the
        // sun rays (bit 29); with MGSVCS_IG_VB = the game's own triangles (snapshot RTGEOM) to check the in-game far shadows
        if (getenv("MGSVCS_IG_SUNSKIN"))
        {
            sunC |= 0x20000000u;
        }
        // MGSVCS_IG_SUNFIXED (2026-10-21): [lighting] rt_sun_far_leaf_fixed, each leaf card's choice fixed by where it is (bit 30)
        if (getenv("MGSVCS_IG_SUNFIXED"))
        {
            sunC |= 0x40000000u;
        }
        const UINT seedS = getenv("MGSVCS_IG_SEED") ? (UINT)atoi(getenv("MGSVCS_IG_SEED")) : 1u;
        UINT c[16] = { pitch, W, H, 0u, seedS, sunC, 0u, 0u, 0u, 0u, 0u, 0u, 0u, getenv("MGSVCS_IG_LEAFFIXED") ? 2u : 0u, 0u, 0u };   // [13] bit 1: rt_leaf_fixed
        memcpy(&c[6], &cone, 4);
        memcpy(&c[12], &leafS, 4);   // E = 0 (positions are eye-relative), bounce 0, lamps 0, characters 0, R1 / water off
        // MGSVCS_IG_EOFF "x y z" (2026-10-21): a non-zero E. The positions and triangles stay eye-relative, so only what is keyed by
        // the world position moves (the steady sun samples, the fixed leaves): the same scene with every key shifted, as a
        // camera move re-samples it
        if (getenv("MGSVCS_IG_EOFF"))
        {
            float eo[3] = { 0.0f, 0.0f, 0.0f };
            sscanf(getenv("MGSVCS_IG_EOFF"), "%f %f %f", &eo[0], &eo[1], &eo[2]);
            memcpy(&c[8], eo, 12);
        }
        // MGSVCS_IG_REFL (2026-10-21): R1 on with every pixel a mirror (the radiance buffer is zero: roughness 0), so the share of
        // reflection rays that come back with an answer can be counted (rtrefl_<tag>.bin: a per pixel, 1 = answered)
        const int reflTest = getenv("MGSVCS_IG_REFL") != nullptr;
        if (reflTest)
        {
            const float maxRough = 1.0f;
            c[14] = 1u;
            memcpy(&c[15], &maxRough, 4);
        }
        submitWait();   // the inputs and the TLAS first, so the timing below is the sun rays alone
        ID3D12QueryHeap* sq;
        D3D12_QUERY_HEAP_DESC sqd = {};
        sqd.Type = D3D12_QUERY_HEAP_TYPE_TIMESTAMP;
        sqd.Count = 2;
        CHECK(g_dev->CreateQueryHeap(&sqd, IID_PPV_ARGS(&sq)));
        ID3D12Resource* sqrb = makeBuffer(16, D3D12_HEAP_TYPE_READBACK, D3D12_RESOURCE_STATE_COPY_DEST);
        g_cl->EndQuery(sq, D3D12_QUERY_TYPE_TIMESTAMP, 0);
        g_cl->SetPipelineState(vpso);
        g_cl->SetComputeRootSignature(vrs);
        g_cl->SetComputeRootShaderResourceView(0, tlas->GetGPUVirtualAddress());
        g_cl->SetComputeRootShaderResourceView(1, posB->GetGPUVirtualAddress());
        g_cl->SetComputeRootShaderResourceView(2, nrmB->GetGPUVirtualAddress());
        g_cl->SetComputeRootShaderResourceView(3, vb->GetGPUVirtualAddress());
        g_cl->SetComputeRootShaderResourceView(4, radB->GetGPUVirtualAddress());
        g_cl->SetComputeRootShaderResourceView(5, lampsB->GetGPUVirtualAddress());
        g_cl->SetComputeRootShaderResourceView(6, tab->GetGPUVirtualAddress());
        g_cl->SetComputeRootUnorderedAccessView(7, outV->GetGPUVirtualAddress());
        g_cl->SetComputeRootUnorderedAccessView(8, outL->GetGPUVirtualAddress());
        g_cl->SetComputeRoot32BitConstants(9, 16, c, 0);
        g_cl->SetComputeRootUnorderedAccessView(10, cacheV->GetGPUVirtualAddress());
        g_cl->SetComputeRootShaderResourceView(11, waterB->GetGPUVirtualAddress());
        g_cl->SetComputeRootShaderResourceView(12, terrB->GetGPUVirtualAddress());
        g_cl->Dispatch((W + 7) / 8, (H + 7) / 8, 1);
        g_cl->EndQuery(sq, D3D12_QUERY_TYPE_TIMESTAMP, 1);
        g_cl->ResolveQueryData(sq, D3D12_QUERY_TYPE_TIMESTAMP, 0, 2, sqrb, 0);
        barrier(outV, D3D12_RESOURCE_STATE_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_COPY_SOURCE);
        g_cl->CopyResource(rbV, outV);
        ID3D12Resource* rbL = reflTest ? makeBuffer(pxB, D3D12_HEAP_TYPE_READBACK, D3D12_RESOURCE_STATE_COPY_DEST) : nullptr;
        if (reflTest)
        {
            barrier(outL, D3D12_RESOURCE_STATE_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_COPY_SOURCE);
            g_cl->CopyResource(rbL, outL);
        }
        submitWait();
        if (reflTest)
        {
            const unsigned int* ol = nullptr;
            CHECK(rbL->Map(0, nullptr, (void**)&ol));
            std::vector<float> av((size_t)W * H * 2);
            auto h2f = [](unsigned int hh) {
                unsigned int s2 = (hh >> 15) & 1u, e2 = (hh >> 10) & 31u, m2 = hh & 1023u;
                float v2 = e2 == 0 ? (m2 / 1024.0f) * (1.0f / 16384.0f) : ldexpf(1.0f + m2 / 1024.0f, (int)e2 - 15);
                return s2 ? -v2 : v2;
            };
            UINT answered = 0;
            for (UINT y = 0; y < H; ++y)
                for (UINT x = 0; x < W; ++x)
                {
                    const size_t k = ((size_t)y * pitch + x) * 4;
                    const float r = h2f(ol[k + 2] & 0xffffu), g = h2f(ol[k + 2] >> 16), b = h2f(ol[k + 3] & 0xffffu);
                    const float a = h2f(ol[k + 3] >> 16);
                    av[((size_t)y * W + x) * 2] = a;
                    av[((size_t)y * W + x) * 2 + 1] = 0.2126f * r + 0.7152f * g + 0.0722f * b;
                    answered += a > 0.5f ? 1u : 0u;
                }
            rbL->Unmap(0, nullptr);
            std::string rp = folder + "/rtrefl_" + tag + ".bin";
            FILE* fr = fopen(rp.c_str(), "wb");
            fwrite(av.data(), 4, av.size(), fr);
            fclose(fr);
            printf("reflection rays: %u of %u pixels answered -> %s\n", answered, W * H, rp.c_str());
        }
        UINT64 f = 0;
        CHECK(queue->GetTimestampFrequency(&f));
        UINT64* ts = nullptr;
        CHECK(sqrb->Map(0, nullptr, (void**)&ts));
        const double ms = (double)(ts[1] - ts[0]) * 1000.0 / (double)f;
        sqrb->Unmap(0, nullptr);
        const unsigned int* o = nullptr;
        CHECK(rbV->Map(0, nullptr, (void**)&o));
        std::vector<float> sv((size_t)W * H);
        UINT traced = 0;
        for (UINT y = 0; y < H; ++y)
            for (UINT x = 0; x < W; ++x)
            {
                unsigned int hh = o[((size_t)y * pitch + x) * 4 + 1] >> 16;
                // half -> float (enough for 0..1 and -1)
                unsigned int s = (hh >> 15) & 1u, e = (hh >> 10) & 31u, m = hh & 1023u;
                float v = e == 0 ? (m / 1024.0f) * (1.0f / 16384.0f) : ldexpf(1.0f + m / 1024.0f, (int)e - 15);
                v = s ? -v : v;
                sv[(size_t)y * W + x] = v;
                traced += v >= 0.0f ? 1u : 0u;
            }
        rbV->Unmap(0, nullptr);
        std::string outPath = folder + "/rtsun_" + tag + ".bin";
        FILE* fo = fopen(outPath.c_str(), "wb");
        fwrite(sv.data(), 4, sv.size(), fo);
        fclose(fo);
        printf("sun rays %u per pixel, cone %.4f, leaf %.2f: %.2f ms, %u pixels traced -> %s\n", sunRays, cone, leafS, ms, traced,
            outPath.c_str());
        return 0;
    }

    // working buffers (mgsvcs_rtgi2.h rtgi2_init)
    const UINT tile = 8, tilesX = (W + tile - 1) / tile, tilesY = (H + tile - 1) / tile, nBase = tilesX * tilesY;
    const UINT subX = (W + 3) / 4, subY = (H + 3) / 4, nSub = subX * subY, maxProbes = nBase + nSub;
    const UINT64 pxBytes = (UINT64)pitch * H * 16;
    const UINT kCap = 1u << 19, kStride = 24;
    ID3D12Resource* cache = uavBuf((UINT64)kCap * kStride * 4);
    ID3D12Resource* probe[2] = { uavBuf((UINT64)maxProbes * 6 * 16), uavBuf((UINT64)maxProbes * 6 * 16) };
    ID3D12Resource* nearB[2] = { uavBuf(pxBytes), uavBuf(pxBytes) };
    ID3D12Resource* scratch = uavBuf(((UINT64)nSub + 8) * 4);
    ID3D12Resource* stats = uavBuf(1024);
    ID3D12Resource* dummy = uavBuf(256);
    // the ray pass output as rt_vis_cs.hlsl leaves it: sky pixels (0, (-1, -1)), others sun "not traced" (-1)
    std::vector<unsigned int> out0((size_t)pitch * H * 4, 0);
    {
        std::vector<char> pos = readFile(in + "ig_pos.bin");
        const float* pp = (const float*)pos.data();
        for (UINT y = 0; y < H; ++y)
            for (UINT x = 0; x < pitch; ++x)
            {
                size_t i = (size_t)y * pitch + x;
                float w = pp[i * 4 + 3];
                out0[i * 4 + 1] = w > 0.0f ? ((unsigned)f2h(0.0f) | ((unsigned)f2h(-1.0f) << 16))
                                           : ((unsigned)f2h(-1.0f) | ((unsigned)f2h(-1.0f) << 16));
            }
    }
    ID3D12Resource* outB = uavBuf(pxBytes, out0.data());
    ID3D12Resource* rb = makeBuffer(pxBytes, D3D12_HEAP_TYPE_READBACK, D3D12_RESOURCE_STATE_COPY_DEST);
    ID3D12Resource* rbStats = makeBuffer(256, D3D12_HEAP_TYPE_READBACK, D3D12_RESOURCE_STATE_COPY_DEST);
    submitWait();

    // root signature: t0 TLAS, t1..t7, u0..u5, b0 24 constants (mgsvcs_rtgi2.h)
    D3D12_ROOT_PARAMETER rp[16] = {};
    for (int i = 0; i < 8; ++i)
    {
        rp[i].ParameterType = D3D12_ROOT_PARAMETER_TYPE_SRV;
        rp[i].Descriptor.ShaderRegister = i;
    }
    for (int i = 0; i < 6; ++i)
    {
        rp[8 + i].ParameterType = D3D12_ROOT_PARAMETER_TYPE_UAV;
        rp[8 + i].Descriptor.ShaderRegister = i;
    }
    rp[14].ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
    rp[14].Constants.Num32BitValues = 24;
    D3D12_ROOT_SIGNATURE_DESC rsd = {};
    rp[15].ParameterType = D3D12_ROOT_PARAMETER_TYPE_SRV;   // t8 the lamp memory (ig_lamps.bin, MGSVCS_IG_LAMPS)
    rp[15].Descriptor.ShaderRegister = 8;
    rsd.NumParameters = 16;
    rsd.pParameters = rp;
    ID3DBlob* rsBlob = nullptr;
    ID3DBlob* rsErr = nullptr;
    CHECK(D3D12SerializeRootSignature(&rsd, D3D_ROOT_SIGNATURE_VERSION_1, &rsBlob, &rsErr));
    ID3D12RootSignature* rs;
    CHECK(g_dev->CreateRootSignature(0, rsBlob->GetBufferPointer(), rsBlob->GetBufferSize(), IID_PPV_ARGS(&rs)));
    const char* names[11] = { "RtgiClear", "RtgiCacheWrite", "RtgiCacheResolve", "RtgiProbePlace", "RtgiProbeCover",
        "RtgiProbeTrace", "RtgiProbeFilter", "RtgiNear", "RtgiNearFilter", "RtgiInterp", "RtgiRelight" };
    ID3D12PipelineState* pso[11];
    for (int k = 0; k < 11; ++k)
    {
        std::vector<char> code = readFile(cso + "rtgi2_" + names[k] + ".cso");
        D3D12_COMPUTE_PIPELINE_STATE_DESC pd = {};
        pd.pRootSignature = rs;
        pd.CS.pShaderBytecode = code.data();
        pd.CS.BytecodeLength = code.size();
        CHECK(g_dev->CreateComputePipelineState(&pd, IID_PPV_ARGS(&pso[k])));
    }

    // MGSVCS_IG_LEAF: the leaf share (the game's [lighting] leaf share; 1 = cards stop every ray)
    float nearScale = 10.0f, facePow = 2.0f, leaf = getenv("MGSVCS_IG_LEAF") ? (float)atof(getenv("MGSVCS_IG_LEAF")) : 1.0f,
          bounce = 1.0f;
    UINT nb, fb, lb, bob, eb[3];
    memcpy(&nb, &nearScale, 4);
    memcpy(&fb, &facePow, 4);
    memcpy(&lb, &leaf, 4);
    memcpy(&bob, &bounce, 4);
    memcpy(eb, eye, 12);
    // MGSVCS_IG_EOFF (2026-10-21, tools/rt_stability.py): the origin moved by "x y z" as in the sun test, so every world-keyed
    // choice (light memory cells, steady ray patterns) is re-sampled while the geometry stays
    if (getenv("MGSVCS_IG_EOFF"))
    {
        float eo[3] = { 0.0f, 0.0f, 0.0f };
        sscanf(getenv("MGSVCS_IG_EOFF"), "%f %f %f", &eo[0], &eo[1], &eo[2]);
        const float e2[3] = { eye[0] + eo[0], eye[1] + eo[1], eye[2] + eo[2] };
        memcpy(eb, e2, 12);
    }
    ID3D12QueryHeap* qh;
    D3D12_QUERY_HEAP_DESC qhd = {};
    qhd.Type = D3D12_QUERY_HEAP_TYPE_TIMESTAMP;
    qhd.Count = 2;
    CHECK(g_dev->CreateQueryHeap(&qhd, IID_PPV_ARGS(&qh)));
    ID3D12Resource* qrb = makeBuffer(16, D3D12_HEAP_TYPE_READBACK, D3D12_RESOURCE_STATE_COPY_DEST);
    UINT64 freq = 0;
    queue->GetTimestampFrequency(&freq);
    double lastMs = 0.0;
    for (UINT frame = 1; frame <= frames + 1; ++frame)
    {
        UINT c[24] = { pitch, W, H, frame, tile, probeRays, 1u, 2u, eb[0], eb[1], eb[2], lb, getenv("MGSVCS_IG_LEAFFIXED") ? 2u : 0u, bob, 0u, 1u, 4u, nb, cellRays,
            cellEvery, fb, 300u, 1u | (getenv("MGSVCS_IG_STEADY") ? 2u : 0u) | (getenv("MGSVCS_IG_STRICT") ? 4u : 0u) | (getenv("MGSVCS_IG_LAMPS") ? 8u : 0u), nBase };   // MGSVCS_IG_STEADY / _STRICT: bits 1 / 2
        g_cl->EndQuery(qh, D3D12_QUERY_TYPE_TIMESTAMP, 0);
        g_cl->SetComputeRootSignature(rs);
        g_cl->SetComputeRootShaderResourceView(0, tlas->GetGPUVirtualAddress());
        g_cl->SetComputeRootShaderResourceView(1, posB->GetGPUVirtualAddress());
        g_cl->SetComputeRootShaderResourceView(2, nrmB->GetGPUVirtualAddress());
        g_cl->SetComputeRootShaderResourceView(3, vb->GetGPUVirtualAddress());
        g_cl->SetComputeRootShaderResourceView(4, adB->GetGPUVirtualAddress());
        g_cl->SetComputeRootShaderResourceView(6, tab->GetGPUVirtualAddress());
        g_cl->SetComputeRootShaderResourceView(15, igLamps->GetGPUVirtualAddress());
        g_cl->SetComputeRootUnorderedAccessView(10, scratch->GetGPUVirtualAddress());
        g_cl->SetComputeRootUnorderedAccessView(11, cache->GetGPUVirtualAddress());
        g_cl->SetComputeRootUnorderedAccessView(12, outB->GetGPUVirtualAddress());
        g_cl->SetComputeRootUnorderedAccessView(13, stats->GetGPUVirtualAddress());
        auto run = [&](int k, ID3D12Resource* t5, ID3D12Resource* t7, ID3D12Resource* u0, ID3D12Resource* u1, UINT mode, UINT step,
                       UINT gx, UINT gy) {
            c[14] = mode;
            c[15] = step;
            g_cl->SetPipelineState(pso[k]);
            g_cl->SetComputeRootShaderResourceView(5, (t5 ? t5 : posB)->GetGPUVirtualAddress());
            g_cl->SetComputeRootShaderResourceView(7, (t7 ? t7 : posB)->GetGPUVirtualAddress());
            g_cl->SetComputeRootUnorderedAccessView(8, (u0 ? u0 : dummy)->GetGPUVirtualAddress());
            g_cl->SetComputeRootUnorderedAccessView(9, (u1 ? u1 : dummy)->GetGPUVirtualAddress());
            g_cl->SetComputeRoot32BitConstants(14, 24, c, 0);
            g_cl->Dispatch(gx, gy, 1);
            D3D12_RESOURCE_BARRIER u[6] = {};
            ID3D12Resource* r6[6] = { u0 ? u0 : dummy, u1 ? u1 : dummy, scratch, cache, outB, stats };
            for (int i = 0; i < 6; ++i)
            {
                u[i].Type = D3D12_RESOURCE_BARRIER_TYPE_UAV;
                u[i].UAV.pResource = r6[i];
            }
            g_cl->ResourceBarrier(6, u);
        };
        const UINT gx = (W + 7) / 8, gy = (H + 7) / 8, cg = (kCap + 63) / 64;
        run(0, nullptr, nullptr, nullptr, nullptr, 0, 0, (nSub + 4 + 63) / 64, 1);
        run(1, nullptr, nullptr, nullptr, nullptr, 0, 0, gx, gy);
        run(2, nullptr, nullptr, nullptr, nullptr, 0, 0, cg, 1);
        run(3, nullptr, nullptr, nullptr, probe[0], 0, 0, (tilesX + 7) / 8, (tilesY + 7) / 8);
        run(4, nullptr, nullptr, nullptr, probe[0], 0, 0, (subX + 7) / 8, (subY + 7) / 8);
        run(5, nullptr, nullptr, nullptr, probe[0], 0, 0, 256, (maxProbes + 255) / 256);
        barrier(probe[0], D3D12_RESOURCE_STATE_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
        run(6, probe[0], nullptr, nullptr, probe[1], 0, 0, (maxProbes + 63) / 64, 1);
        barrier(probe[1], D3D12_RESOURCE_STATE_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
        if (nearOn)
        {
            run(7, nullptr, nullptr, nearB[0], nullptr, 0, 0, gx, gy);
            barrier(nearB[0], D3D12_RESOURCE_STATE_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
            run(8, nullptr, nearB[0], nearB[1], nullptr, 0, 1, gx, gy);
            barrier(nearB[1], D3D12_RESOURCE_STATE_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
            barrier(nearB[0], D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
            run(8, nullptr, nearB[1], nearB[0], nullptr, 0, 2, gx, gy);
            barrier(nearB[0], D3D12_RESOURCE_STATE_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
        }
        run(9, probe[1], nearOn ? nearB[0] : nullptr, nullptr, nullptr, nearOn ? 2u : 0u, 0, gx, gy);
        run(10, nullptr, nullptr, nullptr, nullptr, 0, 0, cg, 1);
        g_cl->EndQuery(qh, D3D12_QUERY_TYPE_TIMESTAMP, 1);
        g_cl->ResolveQueryData(qh, D3D12_QUERY_TYPE_TIMESTAMP, 0, 2, qrb, 0);
        // back to writable for the next frame (the game's buffers decay to COMMON between submissions)
        barrier(probe[0], D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
        barrier(probe[1], D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
        if (nearOn)
        {
            barrier(nearB[0], D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
            barrier(nearB[1], D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
        }
        const bool save = frame >= frames;   // the last two frames (flicker)
        if (save)
        {
            barrier(outB, D3D12_RESOURCE_STATE_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_COPY_SOURCE);
            g_cl->CopyBufferRegion(rb, 0, outB, 0, pxBytes);
            barrier(outB, D3D12_RESOURCE_STATE_COPY_SOURCE, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
            barrier(stats, D3D12_RESOURCE_STATE_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_COPY_SOURCE);
            g_cl->CopyBufferRegion(rbStats, 0, stats, 0, 256);
            barrier(stats, D3D12_RESOURCE_STATE_COPY_SOURCE, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
        }
        submitWait();
        {
            UINT64* t = nullptr;
            qrb->Map(0, nullptr, (void**)&t);
            lastMs = (t[1] - t[0]) * 1000.0 / freq;
            qrb->Unmap(0, nullptr);
        }
        if (save)
        {
            void* p = nullptr;
            rb->Map(0, nullptr, &p);
            std::string path = folder + "/ig_" + tag + (frame == frames ? "_a" : "_b") + ".bin";
            FILE* f = fopen(path.c_str(), "wb");
            fwrite(p, 1, (size_t)pxBytes, f);
            fclose(f);
            rb->Unmap(0, nullptr);
            UINT* s = nullptr;
            rbStats->Map(0, nullptr, (void**)&s);
            printf("frame %u: GPU %.2f ms | cells %u (used %u, relit %u, made %u, no slot %u) | guess albedo %u\n", frame, lastMs, s[0],
                s[1], s[2], s[6], s[7], s[23]);
            rbStats->Unmap(0, nullptr);
        }
    }
    printf("wrote %s/ig_%s_{a,b}.bin\nDONE_RTGI2_INGAME\n", folder.c_str(), tag.c_str());
    return 0;
}
