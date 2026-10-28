// Steady far shadows check (2026-10-21): runs the game's rt_sunhist_cs.cso (mgsvcs_rt_sunhist.h's root signature) on a plugin
// snapshot's own ray result and positions (the RTSUN line: t13 result, t14 positions + extra row) in four cases:
//   A first pass (no history)        the result must stay as it is, the history = its sun visibility
//   B still camera, history 0        every traced point finds itself: sun = 0.25 x its own (alpha 0.25)
//   C origin moved (E + d, dE = d)   the same points, positions relative to another origin: as B
//   D sun moved 2 degrees            the history must not count: the result stays as it is
// Usage: rt_sunhist_test.exe <snapshot folder> <cso folder>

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

static ID3D12Device* g_dev;
static ID3D12GraphicsCommandList* g_cl;
static std::vector<ID3D12Resource*> g_keep;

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

static ID3D12Resource* buf(const void* data, UINT64 size, bool uav)
{
    ID3D12Resource* up = makeBuffer(size, D3D12_HEAP_TYPE_UPLOAD, D3D12_RESOURCE_STATE_GENERIC_READ);
    void* p = nullptr;
    CHECK(up->Map(0, nullptr, &p));
    memcpy(p, data, (size_t)size);
    up->Unmap(0, nullptr);
    g_keep.push_back(up);
    ID3D12Resource* b = makeBuffer(size, D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_STATE_COPY_DEST,
        uav ? D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS : D3D12_RESOURCE_FLAG_NONE);
    g_cl->CopyBufferRegion(b, 0, up, 0, size);
    barrier(b, D3D12_RESOURCE_STATE_COPY_DEST,
        uav ? D3D12_RESOURCE_STATE_UNORDERED_ACCESS : D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
    return b;
}

static float h2f(unsigned short h)
{
    unsigned int s = (h & 0x8000u) << 16, e = (h >> 10) & 0x1fu, m = h & 0x3ffu, x;
    if (e == 0)
    {
        float f = std::ldexp((float)m, -24);
        return s ? -f : f;
    }
    if (e == 31)
    {
        x = s | 0x7f800000u | (m << 13);
    }
    else
    {
        x = s | ((e - 15 + 127) << 23) | (m << 13);
    }
    float f;
    memcpy(&f, &x, 4);
    return f;
}

int main(int argc, char** argv)
{
    setvbuf(stdout, nullptr, _IONBF, 0);
    if (argc < 3)
    {
        printf("usage: rt_sunhist_test <snapshot folder> <cso folder>\n");
        return 1;
    }
    std::string folder = std::string(argv[1]) + "/", cso = std::string(argv[2]) + "/";
    unsigned ta = 0, W = 0, H = 0, tb = 0, W2 = 0, H2 = 0;
    {
        std::vector<char> scene = readFile(folder + "scene.txt");
        scene.push_back(0);
        const char* p = strstr(scene.data(), "RTSUN tex_");
        if (!p || sscanf(p, "RTSUN tex_%u.bin %u %u tex_%u.bin %u %u", &ta, &W, &H, &tb, &W2, &H2) != 6 || W2 != W || H2 != H + 1)
        {
            printf("no RTSUN line\n");
            return 1;
        }
    }
    const UINT pitch = W;
    std::vector<char> outD = readFile(folder + "tex_" + std::to_string(ta) + ".bin");
    std::vector<char> posD = readFile(folder + "tex_" + std::to_string(tb) + ".bin");
    printf("%s: %u x %u\n", argv[1], W, H);

    IDXGIFactory6* fac = nullptr;
    IDXGIAdapter1* adapter = nullptr;
    CHECK(CreateDXGIFactory1(IID_PPV_ARGS(&fac)));
    CHECK(fac->EnumAdapterByGpuPreference(0, DXGI_GPU_PREFERENCE_HIGH_PERFORMANCE, IID_PPV_ARGS(&adapter)));
    CHECK(D3D12CreateDevice(adapter, D3D_FEATURE_LEVEL_12_0, IID_PPV_ARGS(&g_dev)));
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

    // root signature and pipeline as mgsvcs_rt_sunhist.h
    D3D12_ROOT_PARAMETER rp[6] = {};
    for (int i = 0; i < 3; ++i)
    {
        rp[i].ParameterType = D3D12_ROOT_PARAMETER_TYPE_SRV;
        rp[i].Descriptor.ShaderRegister = i;
    }
    for (int i = 0; i < 2; ++i)
    {
        rp[3 + i].ParameterType = D3D12_ROOT_PARAMETER_TYPE_UAV;
        rp[3 + i].Descriptor.ShaderRegister = i;
    }
    rp[5].ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
    rp[5].Constants.Num32BitValues = 12;
    D3D12_ROOT_SIGNATURE_DESC rsd = {};
    rsd.NumParameters = 6;
    rsd.pParameters = rp;
    ID3DBlob* rb = nullptr;
    ID3DBlob* re = nullptr;
    CHECK(D3D12SerializeRootSignature(&rsd, D3D_ROOT_SIGNATURE_VERSION_1, &rb, &re));
    ID3D12RootSignature* rs;
    CHECK(g_dev->CreateRootSignature(0, rb->GetBufferPointer(), rb->GetBufferSize(), IID_PPV_ARGS(&rs)));
    std::vector<char> code = readFile(cso + "rt_sunhist_cs.cso");
    D3D12_COMPUTE_PIPELINE_STATE_DESC pd = {};
    pd.pRootSignature = rs;
    pd.CS.pShaderBytecode = code.data();
    pd.CS.BytecodeLength = code.size();
    ID3D12PipelineState* pso;
    CHECK(g_dev->CreateComputePipelineState(&pd, IID_PPV_ARGS(&pso)));

    const size_t n = (size_t)pitch * H;
    const uint32_t* out0 = (const uint32_t*)outD.data();
    const float* pos0 = (const float*)posD.data();
    std::vector<float> sun(n);
    size_t traced = 0;
    for (size_t i = 0; i < n; ++i)
    {
        sun[i] = h2f((unsigned short)(out0[i * 4 + 1] >> 16));
        traced += (pos0[i * 4 + 3] > 0.0f && sun[i] >= 0.0f) ? 1 : 0;
    }
    printf("traced points: %zu of %zu\n", traced, n);

    // one run: positions now / before, history before, flags, dE, alpha -> result sun + history
    auto run = [&](const std::vector<float>& posNow, const std::vector<float>& posPrev, const std::vector<float>& histPrev,
                   UINT flags, const float dE[3], std::vector<float>& sunOut, std::vector<float>& histOut) {
        ID3D12Resource* p0 = buf(posNow.data(), posNow.size() * 4, false);
        ID3D12Resource* p1 = buf(posPrev.data(), posPrev.size() * 4, false);
        ID3D12Resource* hp = buf(histPrev.data(), histPrev.size() * 4, false);
        ID3D12Resource* o = buf(outD.data(), outD.size(), true);
        std::vector<float> hz(n, -2.0f);
        ID3D12Resource* hc = buf(hz.data(), n * 4, true);
        const float alpha = 0.25f, sunCos = 0.99996f;
        UINT c[12] = { pitch, W, H, flags, 0, 0, 0, 0, 0, 0, 0, 0 };
        memcpy(&c[4], &alpha, 4);
        memcpy(&c[5], dE, 12);
        memcpy(&c[8], &sunCos, 4);
        g_cl->SetPipelineState(pso);
        g_cl->SetComputeRootSignature(rs);
        g_cl->SetComputeRootShaderResourceView(0, p0->GetGPUVirtualAddress());
        g_cl->SetComputeRootShaderResourceView(1, p1->GetGPUVirtualAddress());
        g_cl->SetComputeRootShaderResourceView(2, hp->GetGPUVirtualAddress());
        g_cl->SetComputeRootUnorderedAccessView(3, o->GetGPUVirtualAddress());
        g_cl->SetComputeRootUnorderedAccessView(4, hc->GetGPUVirtualAddress());
        g_cl->SetComputeRoot32BitConstants(5, 12, c, 0);
        g_cl->Dispatch((W + 7) / 8, (H + 7) / 8, 1);
        ID3D12Resource* rbo = makeBuffer(outD.size(), D3D12_HEAP_TYPE_READBACK, D3D12_RESOURCE_STATE_COPY_DEST);
        ID3D12Resource* rbh = makeBuffer(n * 4, D3D12_HEAP_TYPE_READBACK, D3D12_RESOURCE_STATE_COPY_DEST);
        barrier(o, D3D12_RESOURCE_STATE_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_COPY_SOURCE);
        barrier(hc, D3D12_RESOURCE_STATE_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_COPY_SOURCE);
        g_cl->CopyBufferRegion(rbo, 0, o, 0, outD.size());
        g_cl->CopyBufferRegion(rbh, 0, hc, 0, n * 4);
        submitWait();
        void* m = nullptr;
        CHECK(rbo->Map(0, nullptr, &m));
        sunOut.resize(n);
        for (size_t i = 0; i < n; ++i)
        {
            sunOut[i] = h2f((unsigned short)(((const uint32_t*)m)[i * 4 + 1] >> 16));
        }
        rbo->Unmap(0, nullptr);
        CHECK(rbh->Map(0, nullptr, &m));
        histOut.assign((const float*)m, (const float*)m + n);
        rbh->Unmap(0, nullptr);
        for (ID3D12Resource* r : { p0, p1, hp, o, hc, rbo, rbh })
        {
            r->Release();
        }
    };

    std::vector<float> pos(pos0, pos0 + posD.size() / 4);
    std::vector<float> hist0(n, -1.0f), hist00(n, -1.0f);
    for (size_t i = 0; i < n; ++i)
    {
        hist00[i] = (pos0[i * 4 + 3] > 0.0f && sun[i] >= 0.0f) ? 0.0f : -1.0f;
    }
    const float zero[3] = { 0, 0, 0 };
    std::vector<float> so, ho;
    auto score = [&](const char* name, const std::vector<float>& so, const std::vector<float>& ho, float k) {
        size_t okSun = 0, okHist = 0, untouched = 0, nonTraced = 0;
        for (size_t i = 0; i < n; ++i)
        {
            const bool t = pos0[i * 4 + 3] > 0.0f && sun[i] >= 0.0f;
            if (!t)
            {
                nonTraced++;
                untouched += (so[i] == sun[i] || (std::isnan(so[i]) && std::isnan(sun[i]))) && ho[i] == -1.0f ? 1 : 0;
                continue;
            }
            okSun += std::fabs(so[i] - k * sun[i]) < 2e-3f ? 1 : 0;
            okHist += std::fabs(ho[i] - k * sun[i]) < 2e-3f ? 1 : 0;
        }
        printf("%-34s traced: sun as expected %6.2f %%, history %6.2f %% | not traced kept as is %6.2f %%\n", name,
            100.0 * okSun / traced, 100.0 * okHist / traced, 100.0 * untouched / (nonTraced ? nonTraced : 1));
    };
    run(pos, pos, hist0, 0u, zero, so, ho);
    score("A first pass (no history)", so, ho, 1.0f);
    run(pos, pos, hist00, 1u, zero, so, ho);
    score("B still camera, history 0", so, ho, 0.25f);
    {
        const float d[3] = { 8.0f, 0.0f, -16.0f };
        std::vector<float> moved = pos;
        for (size_t i = 0; i < n; ++i)
        {
            if (pos0[i * 4 + 3] > 0.0f)
            {
                moved[i * 4 + 0] -= d[0];
                moved[i * 4 + 1] -= d[1];
                moved[i * 4 + 2] -= d[2];
            }
        }
        run(moved, pos, hist00, 1u, d, so, ho);
        score("C origin moved by (8, 0, -16) m", so, ho, 0.25f);
    }
    {
        std::vector<float> sunMoved = pos;
        float* s = &sunMoved[n * 4];
        const float a = 2.0f * 3.14159265f / 180.0f, x = s[0], z = s[2];
        s[0] = x * std::cos(a) - z * std::sin(a);
        s[2] = x * std::sin(a) + z * std::cos(a);
        run(sunMoved, pos, hist00, 1u, zero, so, ho);
        score("D sun moved 2 degrees", so, ho, 1.0f);
    }
    return 0;
}
