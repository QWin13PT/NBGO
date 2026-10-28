// RTGI v3 offline (ADR-0058, 2026-10-22; analysis/rtgi_v3_design.md): runs the v3 passes (src/shaders/custom/rtgi3_cs.hlsl,
// tests/rt/build_rtgi3.bat -> %TEMP%\mgsvcs_rtgi3\rtgi3_<Pass>.cso) or, for the comparison, the game's own RTGI v2 passes
// (dist/mgsvcs_shaders/rtgi2_*.cso, in the order and with the constants of tests/rt/rtgi2_ingame.cpp) on a snapshot laid out as
// the game hands it over (tests/rt/rtgi2_ingame_prep.py): standing still for K frames, along a camera walk made in memory from
// the snapshot's own points (MGSVCS_G3_WALK, after a still warm-up), or along per-frame input files (MGSVCS_G3_SEQ). The world
// (triangles, lamps, sky) is the snapshot's in every frame.
//
// Usage: rtgi3_offline.exe <ref folder> <v3 cso folder> <tag> [frames 64]
// Writes, v3: <folder>/v3raw_<tag>_{a,b}.bin (the last two frames: float4 per traced pixel, W x H: ambient irradiance in the light
// buffer's units, w = the share the volume holds) + v3full_<tag>_a.bin (the volume's E_full alone = the near field off) +
// v3info_<tag>_a.bin; on a path seq3_<tag>_<f>.bin per frame. v2: ig_<tag>_{a,b}.bin / seq2_<tag>_<f>.bin, the packed ray-pass
// output (tests/rt/rtgi2_ingame_score.py's conversion turns it into ambient light).
//
// Settings (environment; defaults = the Balanced preset of the design, 5 boxes so the far land of the outdoor snapshots is held):
//   MGSVCS_G3_V2 1            run RTGI v2 (cso folder MGSVCS_G3_V2CSO, default dist/mgsvcs_shaders) with MGSVCS_IG_* as rtgi2_ingame
//   MGSVCS_G3_WALK "m deg n [warm]"  camera walk: n frames, m metres sideways and deg degrees of turn in all, after warm (64)
//                             still frames; prints the WALK line, writes walk_<tag>.txt (per frame: % of pixels changing > 3 / 10 /
//                             25 % at the same world point, % compared) and walkimg_<tag>.bin (every 2nd frame, half size)
//   MGSVCS_G3_SEQ <prefix>    camera path from files: ref_in/<prefix>_n.txt (frame count) and <prefix>_<f>_{pos,nrm,ad}.bin
//   MGSVCS_IG_POS / _NRM      other position / normal files in ref_in (the jitter test); MGSVCS_IG_EOFF "x y z" origin shift
//   MGSVCS_G3_ALTPOS <file>   standing still, every odd frame's positions from ref_in/<file> (a quarter-pixel slide): DLAA's
//                             jitter inside one run, so the last two frames are the same view with and without it
//   MGSVCS_IG_LEAF (0.6)      leaf share; MGSVCS_IG_LEAFFIXED, _LAMPS, _STRICT (on unless set to 0)
//   MGSVCS_G3_BOXES 5, _N "24 12 24", _S0 0.25, _MULT 3, _RAYS 128, _INTERVALS "2 4 6 8 12 16" (passes between updates per box)
//   MGSVCS_G3_ROUND 2 (1 = round 1: volume + per-pixel near field), _SPRAYS 4 (x 64 per screen probe), _SPADAPT 1, _SPSHARE 2,
//   _CONTACTK 0.0715 (round 2's contact radius / distance), _FACEPOW 2,
//   MGSVCS_G3_NEAR 1, _NEARRAYS 4, _NEARSCALE 2 in round 2 (the volume's split radius / spacing), 1 in round 1, _HYST 0.97, _DHYST 0.95, _CHANGE 0.4, _CHANGEH 0.5, _NBIAS 0.1, _VBIAS 0.3,
//   _BAND 2, _RELOC 1, _QUARTER 0, _BLEED 1, _CLAMP 0, _FRONT -1 (auto: the front-face test decides), _MAXAGE 600,
//   _VIS 0 (visibility rays to the probes: no gain on the shed, +1.5 ms; caching the volume's light per surface cell was tried
//   too: the shed 83 -> 73 % placed and slower, removed), _WSEED 0 (near-field rays keyed by the world cell: walk 6.7 -> 5.7 % > 3 %, but jitter
//   1.1 -> 5.2 % on the shed), _TOSKY 1 (round 2: screen probes trace to the sky; 0 = they stop at the volume's split), _FEEDBACK 1
//   (round 2: hits on surfaces pixels have shown take those pixels' GI), debug _NOSKY, _BOUNCE (1), _COARSE (1)
//   Round 3 (MGSVCS_G3_ROUND 3, the default): surface probes _PS0 (1/128 m finest spacing), _PK 0.0143 (spacing per metre of
//   distance: 16 half-res pixels at the snapshots' field of view, a world constant; 0.00714 = 8 px: 4x the probes, the same
//   accuracy), _PLEVELS 12, _PHYST 0.98 (0.93: the still view 16.9 % > 3 %), _PLOOPS 1 (x 16 rays per update), _PRCK 2 (contact
//   radius / spacing), _PBUDGET 32768 (probes updated per pass), _PTHICK 0.5, _PSLICES 8 (contact directions), _CWORLD 1 (the
//   contact pass's directions fixed in the world; 0 = SSILVB's screen slices: the canyon walk 11.6 -> 1.8 % > 3 %), _PINSIDE 0 (1 = drop
//   probes that see back faces in 3 rays of 8), _DIRTERM 1 with _PDIRK 0.5 (its strength:
//   1 read the fire scene 7 points less placed, 0 the canyon 6 % bright), _PFILTER 1 (neighbour sharing), _CDEBIAS 1 (the contact
//   pass against its own local mean); MGSVCS_G3_NEAR 0 = no contact pass; MGSVCS_G3_DBGDEPTH 1 = only write dbgdepth_<tag>.bin
//   (per pixel: how far in front of it the camera ray meets the ray scene)
//   Round 4: _CSMOOTH 2 / _CSMALL 0 (the contact smoothing: 5 x 5 kernels; 1 = 3 x 3, Balanced), _CGRID 2 (its local means: a-trous
//   4, 8 with 3 x 3 kernels; 0 = 5 x 5; 1 = a 4 x 4 grid: the walk swam), _HITONE 1 (a ray hit's indirect light from the one probe
//   cell it lies in), _THALF 0 (1 = the probe touch on half the pixels a pass), _QUARTER (surface writes from a quarter of the
//   pixels, Balanced), _PROFILE 1 (round 3's passes timed one by one); debug _TRIALB 1 / 2 (ray hits take the reference's albedo:
//   all / only on surfaces no pixel has shown), _OLDCELLALB 1 (cells made by rays keep their first albedo guess: the grey shed)
//   In-game path (V3-2, 2026-10-22): _GAMEOUT 1 (Rtgi3Resolve3 also packs its result into u13 in RTGI v2's layout, g_flags bit
//   26, written as ig_<tag>_{a,b}.bin: tools/rtgi3_compare.py version r3g scores it through v2's conversion), _OBJTEST 1 (every
//   pixel marked as a moving object, t4 w = 1 with bit 27: the volume + contact path the game gives characters, on the whole frame)
//   MGSVCS_G3_LAG 2 (walk only): the in-game lag. The rays of each frame run on the inputs of the frame `lag` frames before it, as
//   the D3D12 side does in game (the work of frame N lands at N + 2 .. N + 3). What each version keeps per screen pixel (RTGI v2's
//   output, round 2's output, round 1's near field) is then pushed into the current frame as rt_resolve does (3 x 3 position match,
//   holes filled from a pyramid of the ratio to Fox's ambient); what it keeps in the world (the volume, the surface probes) is
//   read at the current frame's pixels; round 3's contact pass runs on the current frame.

#define _CRT_SECURE_NO_WARNINGS
#include <d3d12.h>
#include <dxgi1_6.h>
#include <climits>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <iterator>
#include <map>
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

static void writeFile(const std::string& p, const void* data, size_t n)
{
    FILE* f = fopen(p.c_str(), "wb");
    if (!f)
    {
        printf("cannot write %s\n", p.c_str());
        exit(1);
    }
    fwrite(data, 1, n, f);
    fclose(f);
}

static float envf(const char* n, float d)
{
    const char* v = getenv(n);
    return v ? (float)atof(v) : d;
}

static int envi(const char* n, int d)
{
    const char* v = getenv(n);
    return v ? atoi(v) : d;
}

static ID3D12Device5* g_dev;
static ID3D12GraphicsCommandList4* g_cl;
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

static ID3D12Resource* upload(const void* data, UINT64 size)
{
    ID3D12Resource* r = makeBuffer(size, D3D12_HEAP_TYPE_UPLOAD, D3D12_RESOURCE_STATE_GENERIC_READ);
    void* p = nullptr;
    CHECK(r->Map(0, nullptr, &p));
    memcpy(p, data, (size_t)size);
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

static void uavBarrierAll()
{
    D3D12_RESOURCE_BARRIER u = {};
    u.Type = D3D12_RESOURCE_BARRIER_TYPE_UAV;
    u.UAV.pResource = nullptr;
    g_cl->ResourceBarrier(1, &u);
}

static ID3D12Resource* srvBuf(const std::vector<char>& d)
{
    ID3D12Resource* b = makeBuffer(d.size(), D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_STATE_COPY_DEST);
    g_cl->CopyBufferRegion(b, 0, upload(d.data(), d.size()), 0, d.size());
    barrier(b, D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
    return b;
}

// a new frame's contents for an input buffer made by srvBuf
static void updateBuf(ID3D12Resource* b, const std::vector<char>& d)
{
    barrier(b, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_COPY_DEST);
    g_cl->CopyBufferRegion(b, 0, upload(d.data(), d.size()), 0, d.size());
    barrier(b, D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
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

static ID3D12RootSignature* makeRs(D3D12_ROOT_PARAMETER* rp, UINT n)
{
    D3D12_ROOT_SIGNATURE_DESC rsd = {};
    rsd.NumParameters = n;
    rsd.pParameters = rp;
    ID3DBlob* blob = nullptr;
    ID3DBlob* err = nullptr;
    HRESULT hr = D3D12SerializeRootSignature(&rsd, D3D_ROOT_SIGNATURE_VERSION_1, &blob, &err);
    if (FAILED(hr))
    {
        printf("root signature: %s\n", err ? (const char*)err->GetBufferPointer() : "?");
        exit(1);
    }
    ID3D12RootSignature* rs;
    CHECK(g_dev->CreateRootSignature(0, blob->GetBufferPointer(), blob->GetBufferSize(), IID_PPV_ARGS(&rs)));
    return rs;
}

static ID3D12PipelineState* makePso(ID3D12RootSignature* rs, const std::string& path)
{
    std::vector<char> code = readFile(path);
    D3D12_COMPUTE_PIPELINE_STATE_DESC pd = {};
    pd.pRootSignature = rs;
    pd.CS.pShaderBytecode = code.data();
    pd.CS.BytecodeLength = code.size();
    ID3D12PipelineState* p;
    CHECK(g_dev->CreateComputePipelineState(&pd, IID_PPV_ARGS(&p)));
    return p;
}

// rtgi3_cs.hlsl cbuffer Rtgi3Params (78 dwords; the upload buffer is 512 bytes)
struct Cb
{
    UINT pitch, w, h, pass;
    float E[3];
    float expo;
    UINT n[3];
    UINT boxes;
    float s0, mult, band, nearScale;
    int org[6][4];
    UINT rays, listCount, nearRays, flags;
    float hyst, distHyst, change, changeH;
    float normalBias, viewBias, leaf, bounce;
    float bleed, albMax, rayClamp, maxDistMul;
    UINT maxAge, relocN;
    float minFront, insideShare;
    UINT round, spTile, spRays, spAdaptRays, spShare, spBase;
    float facePow, contactK;
    float pS0, pK;
    UINT pLevels;
    float pHyst, pRcK;
    UINT pBudget;
    float pThick;
    UINT pSlices, pLoops;
    float pDirK;
};
static_assert(sizeof(Cb) == 312, "Rtgi3Params layout");

// one frame's inputs as the ray pass gets them, and which snapshot pixel each pixel shows (the walk's own bookkeeping)
struct FrameData
{
    std::vector<char> pos, nrm, ad;
    std::vector<int> src;
};

int main(int argc, char** argv)
{
    setvbuf(stdout, nullptr, _IONBF, 0);
    if (argc < 4)
    {
        printf("usage: rtgi3_offline <ref folder> <v3 cso folder> <tag> [frames 64]\n");
        return 1;
    }
    std::string folder = argv[1], cso = std::string(argv[2]) + "/", in = folder + "/ref_in/", tag = argv[3];
    const UINT framesStill = argc > 4 ? (UINT)atoi(argv[4]) : 64;
    const bool v2 = envi("MGSVCS_G3_V2", 0) != 0;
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
    float eoff[3] = { 0.0f, 0.0f, 0.0f };
    if (getenv("MGSVCS_IG_EOFF"))
    {
        sscanf(getenv("MGSVCS_IG_EOFF"), "%f %f %f", &eoff[0], &eoff[1], &eoff[2]);
    }
    const double Ew[3] = { (double)eye[0] + eoff[0], (double)eye[1] + eoff[1], (double)eye[2] + eoff[2] };
    // a camera path: per frame positions / normals / albedo-direct
    std::string seq = getenv("MGSVCS_G3_SEQ") ? getenv("MGSVCS_G3_SEQ") : "";
    UINT seqN = 0;
    if (!seq.empty())
    {
        FILE* f = fopen((in + seq + "_n.txt").c_str(), "r");
        if (!f || fscanf(f, "%u", &seqN) != 1 || seqN == 0)
        {
            printf("bad %s_n.txt\n", seq.c_str());
            return 1;
        }
        fclose(f);
    }
    // a camera walk made here (MGSVCS_G3_WALK "sideways-m turn-deg frames [warm-up 64]"): standing still for the warm-up (each
    // system's memory filled as in the still runs; a walk from an empty volume measured its filling, not its motion), then the
    // walk; no per-frame files (they filled the disk: 55 MB a frame)
    float walkSide = 0.0f, walkTurn = 0.0f;
    UINT walkN = 0, walkWarm = 64;
    if (getenv("MGSVCS_G3_WALK"))
    {
        sscanf(getenv("MGSVCS_G3_WALK"), "%f %f %u %u", &walkSide, &walkTurn, &walkN, &walkWarm);
    }
    const bool walk = walkN > 1;
    const bool pathMode = walk || !seq.empty();
    const UINT nFrames = walk ? walkWarm + walkN : (seq.empty() ? framesStill + 1 : seqN);
    printf("%s: %ux%u (pitch %u), %u triangles, %s, %s %u frames\n", folder.c_str(), W, H, pitch, ntri, v2 ? "RTGI v2" : "RTGI v3",
        walk ? "camera walk" : (seq.empty() ? "standing still" : ("camera path " + seq).c_str()), nFrames);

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
    UINT64 freq = 0;
    queue->GetTimestampFrequency(&freq);

    // ---- inputs, as the game hands them to the ray pass ----
    std::vector<char> vbData = readFile(in + (getenv("MGSVCS_IG_VB") ? getenv("MGSVCS_IG_VB") : "ig_vb.bin"));
    ID3D12Resource* vb = srvBuf(vbData);
    auto frameFile = [&](UINT f, const char* kind, const char* still) {
        if (seq.empty())
        {
            return in + still;
        }
        char b[512];
        _snprintf_s(b, sizeof(b), _TRUNCATE, "%s%s_%u_%s.bin", in.c_str(), seq.c_str(), f, kind);
        return std::string(b);
    };
    const char* posName = getenv("MGSVCS_IG_POS") ? getenv("MGSVCS_IG_POS") : "ig_pos.bin";
    const char* nrmName = getenv("MGSVCS_IG_NRM") ? getenv("MGSVCS_IG_NRM") : "ig_nrm.bin";
    std::vector<char> posData = readFile(frameFile(0, "pos", posName));
    ID3D12Resource* posB = srvBuf(posData);
    ID3D12Resource* nrmB = srvBuf(readFile(frameFile(0, "nrm", nrmName)));
    ID3D12Resource* adB = srvBuf(readFile(frameFile(0, "ad", "ig_ad.bin")));
    ID3D12Resource* tab = srvBuf(std::vector<char>(256, 0));
    std::vector<char> lampData(128 * 6 * 16, 0);
    {
        FILE* lf = fopen((in + "ig_lamps.bin").c_str(), "rb");
        if (lf)
        {
            fread(lampData.data(), 1, lampData.size(), lf);
            fclose(lf);
        }
    }
    ID3D12Resource* lampsB = srvBuf(lampData);

    // ---- BLAS / TLAS (float4 vertices, as the game's stream-out) ----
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

    const UINT64 pxBytes = (UINT64)pitch * H * 16;
    // ---- the camera walk, in memory: each frame the camera moves sideways along its
    // right vector and turns about the vertical by its share of the totals; the snapshot's visible points are splatted into the
    // new view nearest first, then one-pixel cracks filled; src[j] = the snapshot pixel the walk's pixel j shows (-1 none). Frames
// are made when first needed and kept while the ray side may still ask for them (the lag).
    const std::vector<char> pos0 = posData;
    const std::vector<char> nrm0 = readFile(frameFile(0, "nrm", nrmName));
    const std::vector<char> ad0 = readFile(frameFile(0, "ad", "ig_ad.bin"));
    std::vector<int> walkSrc((size_t)W * H, -1);
    for (UINT y = 0; y < H; ++y)
        for (UINT x = 0; x < W; ++x)
            walkSrc[(size_t)y * W + x] = ((const float*)pos0.data())[((size_t)y * pitch + x) * 4 + 3] > 0.0f ? (int)(y * W + x) : -1;
    const FrameData fd0 = { pos0, nrm0, ad0, walkSrc };
    auto genWalk = [&](UINT f) {
        FrameData fd;
        std::vector<int>& ws = fd.src;
        ws.assign((size_t)W * H, -1);
        const float* P0 = (const float*)pos0.data();
        const float* er0 = P0 + (size_t)H * pitch * 4;
        double R[3][3];
        for (int k = 0; k < 3; ++k)
            for (int c = 0; c < 3; ++c)
                R[k][c] = er0[(1 + k) * 4 + c];
        const double a = (double)f / (double)(walkN - 1);
        const double th = walkTurn * 3.14159265358979 / 180.0 * a, ct = cos(th), st = sin(th);
        double R2[3][3];
        for (int c = 0; c < 3; ++c)
        {
            R2[0][c] = ct * R[0][c] + st * R[2][c];
            R2[1][c] = R[1][c];
            R2[2][c] = -st * R[0][c] + ct * R[2][c];
        }
        const double t[3] = { R[0][0] * walkSide * a, R[1][0] * walkSide * a, R[2][0] * walkSide * a };
        const double px = er0[4 * 4], py = er0[4 * 4 + 1], cx = er0[5 * 4], cy = er0[5 * 4 + 1], SW = er0[5 * 4 + 2], SH = er0[5 * 4 + 3];
        std::vector<float> depth((size_t)W * H, 1e30f);
        std::vector<double> qx((size_t)W * H, -1e9), qy((size_t)W * H, -1e9), dist((size_t)W * H, 0.0);
        for (UINT y = 0; y < H; ++y)
            for (UINT x = 0; x < W; ++x)
            {
                const float* p = P0 + ((size_t)y * pitch + x) * 4;
                if (!(p[3] > 0.0f))
                    continue;
                const double d[3] = { p[0] - t[0], p[1] - t[1], p[2] - t[2] };
                const double v[3] = { d[0] * R2[0][0] + d[1] * R2[1][0] + d[2] * R2[2][0], d[0] * R2[0][1] + d[1] * R2[1][1] + d[2] * R2[2][1],
                    d[0] * R2[0][2] + d[1] * R2[1][2] + d[2] * R2[2][2] };
                if (v[2] <= 0.05)
                    continue;
                const double clx = v[0] / (px * v[2]) + cx, cly = v[1] / (py * v[2]) + cy;
                if (fabs(clx) >= 1.0 || fabs(cly) >= 1.0)
                    continue;
                const size_t s = (size_t)y * W + x;
                qx[s] = ((clx * 0.5 + 0.5) * SW - 1.5) * 0.5;
                qy[s] = ((0.5 - cly * 0.5) * SH - 1.5) * 0.5;
                dist[s] = sqrt(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
            }
        // nearest point per pixel; then one-pixel cracks: an empty pixel takes the nearest point landing within half a pixel
        auto splat = [&](double ox, double oy, const std::vector<int>* keep) {
            for (size_t s = 0; s < (size_t)W * H; ++s)
            {
                if (qx[s] < -1e8)
                    continue;
                const int ix = (int)floor(qx[s] + ox + 0.5), iy = (int)floor(qy[s] + oy + 0.5);
                if (ix < 0 || iy < 0 || ix >= (int)W || iy >= (int)H)
                    continue;
                const size_t j = (size_t)iy * W + ix;
                if (keep && (*keep)[j] >= 0)
                    continue;   // a pixel a point landed on directly keeps it
                if (dist[s] < depth[j])
                {
                    depth[j] = (float)dist[s];
                    ws[j] = (int)s;
                }
            }
        };
        splat(0.0, 0.0, nullptr);
        const std::vector<int> direct = ws;
        const double o[4][2] = { { 0.5, 0.0 }, { -0.5, 0.0 }, { 0.0, 0.5 }, { 0.0, -0.5 } };
        for (int k = 0; k < 4; ++k)
        {
            splat(o[k][0], o[k][1], &direct);
        }
        std::vector<char> pw(pos0.size(), 0), nw(nrm0.size(), 0), aw(ad0.size(), 0);
        float* Pp = (float*)pw.data();
        for (UINT y = 0; y < H; ++y)
            for (UINT x = 0; x < W; ++x)
            {
                const int s = ws[(size_t)y * W + x];
                if (s < 0)
                    continue;
                const size_t so = ((size_t)(s / W) * pitch + (s % W)), dj = (size_t)y * pitch + x;
                memcpy(Pp + dj * 4, P0 + so * 4, 12);
                Pp[dj * 4 + 3] = (float)dist[s];
                memcpy(nw.data() + dj * 16, nrm0.data() + so * 16, 16);
                memcpy(aw.data() + dj * 16, ad0.data() + so * 16, 16);
            }
        float* er = Pp + (size_t)H * pitch * 4;
        memcpy(er, er0, (size_t)pitch * 16);
        for (int k = 0; k < 3; ++k)
            for (int c = 0; c < 3; ++c)
                er[(1 + k) * 4 + c] = (float)R2[k][c];
        er[6 * 4] = (float)t[0];
        er[6 * 4 + 1] = (float)t[1];
        er[6 * 4 + 2] = (float)t[2];
        er[6 * 4 + 3] = 1.0f;
        fd.pos.swap(pw);
        fd.nrm.swap(nw);
        fd.ad.swap(aw);
        return fd;
    };
    // the lag (walk only): the ray side runs on the inputs of walk frame i - lag while the apply side shows frame i; the apply
    // side's own input buffers exist only then
    const UINT lag = walk ? (UINT)envi("MGSVCS_G3_LAG", 2) : 0u;
    // the jitter inside one run (MGSVCS_G3_ALTPOS): the odd frames' positions
    const std::string altPos = (!walk && seq.empty() && getenv("MGSVCS_G3_ALTPOS")) ? getenv("MGSVCS_G3_ALTPOS") : "";
    const std::vector<char> altPosData = altPos.empty() ? std::vector<char>() : readFile(in + altPos);
    ID3D12Resource* posA = lag ? srvBuf(pos0) : posB;
    ID3D12Resource* nrmA = lag ? srvBuf(nrm0) : nrmB;
    ID3D12Resource* adA = lag ? srvBuf(ad0) : adB;
    std::vector<char> posApply = posData;   // the apply frame's positions (posData: the ray frame's)
    std::vector<int> walkSrcRay = walkSrc;  // walkSrc: the apply frame's
    std::map<UINT, FrameData> walkCache;
    auto walkData = [&](UINT wi) -> const FrameData& {
        if (wi == 0u)
        {
            return fd0;
        }
        auto it = walkCache.find(wi);
        if (it == walkCache.end())
        {
            it = walkCache.emplace(wi, genWalk(wi)).first;
        }
        return it->second;
    };
    UINT rayWi = 0u, applyWi = 0u;
    auto loadFrame = [&](UINT f) {
        if (walk)
        {
            const UINT wi = f > walkWarm ? f - walkWarm : 0u;
            const UINT wr = wi > lag ? wi - lag : 0u;
            if (wr != rayWi)
            {
                const FrameData& d = walkData(wr);
                posData = d.pos;
                walkSrcRay = d.src;
                updateBuf(posB, d.pos);
                updateBuf(nrmB, d.nrm);
                updateBuf(adB, d.ad);
                rayWi = wr;
            }
            if (wi != applyWi)
            {
                const FrameData& d = walkData(wi);
                posApply = d.pos;
                walkSrc = d.src;
                if (lag)
                {
                    updateBuf(posA, d.pos);
                    updateBuf(nrmA, d.nrm);
                    updateBuf(adA, d.ad);
                }
                applyWi = wi;
            }
            for (auto it = walkCache.begin(); it != walkCache.end();)
            {
                it = it->first < wr ? walkCache.erase(it) : std::next(it);
            }
            return;
        }
        if (!altPos.empty())
        {
            posData = (f & 1u) ? altPosData : pos0;
            updateBuf(posB, posData);
            return;
        }
        if (seq.empty() || f == 0)
        {
            return;
        }
        posData = readFile(frameFile(f, "pos", posName));
        updateBuf(posB, posData);
        updateBuf(nrmB, readFile(frameFile(f, "nrm", nrmName)));
        updateBuf(adB, readFile(frameFile(f, "ad", "ig_ad.bin")));
    };
    // Fox's own ambient (ref_in/fox_amb.npy, float64 H x W x 3): the far fallback beyond v3's boxes, per snapshot pixel
    std::vector<float> fox((size_t)W * H * 3, 0.0f);
    {
        FILE* fn = fopen((in + "fox_amb.npy").c_str(), "rb");
        if (fn)
        {
            unsigned char hdr[10];
            if (fread(hdr, 1, 10, fn) == 10)
            {
                const unsigned hl = hdr[8] | (hdr[9] << 8);
                fseek(fn, 10 + hl, SEEK_SET);
                std::vector<double> dv((size_t)W * H * 3);
                if (fread(dv.data(), 8, dv.size(), fn) == dv.size())
                    for (size_t k = 0; k < dv.size(); ++k)
                        fox[k] = (float)dv[k];
            }
            fclose(fn);
        }
    }
    auto h2f = [](unsigned int hh) {
        unsigned int s2 = (hh >> 15) & 1u, e2 = (hh >> 10) & 31u, m2 = hh & 1023u;
        float vf = e2 == 0 ? (m2 / 1024.0f) * (1.0f / 16384.0f) : (e2 == 31 ? 65504.0f : ldexpf(1.0f + m2 / 1024.0f, (int)e2 - 15));
        return s2 ? -vf : vf;
    };
    // the walk's measure: each frame against the frame before AT THE SAME WORLD POINT (the same snapshot pixel)
    std::vector<float> walkPrev((size_t)W * H, -1.0f), walkCur((size_t)W * H, -1.0f);
    std::vector<double> walkRows;
    std::vector<float> walkImg;
    auto walkFrame = [&](UINT f, const std::vector<float>& E) {   // E: W x H x 3 ambient, < 0 = no surface
        std::fill(walkCur.begin(), walkCur.end(), -1.0f);
        UINT n = 0, c3 = 0, c10 = 0, c25 = 0;
        for (size_t j = 0; j < (size_t)W * H; ++j)
        {
            const int s = walkSrc[j];
            if (s < 0 || E[j * 3] < 0.0f)
                continue;
            const float l = 0.2126f * E[j * 3] + 0.7152f * E[j * 3 + 1] + 0.0722f * E[j * 3 + 2];
            walkCur[s] = l;
            const float pv = walkPrev[s];
            if (f == 0 || pv <= 0.0f || l <= 0.0f)
                continue;
            const float rel = fabsf(l - pv) / fmaxf(fmaxf(l, pv), 1e-4f);
            ++n;
            c3 += rel > 0.03f ? 1u : 0u;
            c10 += rel > 0.10f ? 1u : 0u;
            c25 += rel > 0.25f ? 1u : 0u;
        }
        if (f > 0)
        {
            walkRows.push_back(n ? 100.0 * c3 / n : 0.0);
            walkRows.push_back(n ? 100.0 * c10 / n : 0.0);
            walkRows.push_back(n ? 100.0 * c25 / n : 0.0);
            walkRows.push_back(100.0 * n / ((double)W * H));
        }
        walkPrev.swap(walkCur);
        // every 2nd frame for the animation: ambient x albedo at half size
        if ((f & 1u) == 0u)
        {
            const UINT w2 = W / 2, hh2 = H / 2;
            for (UINT y = 0; y < hh2; ++y)
                for (UINT x = 0; x < w2; ++x)
                {
                    float acc[3] = { 0.0f, 0.0f, 0.0f };
                    for (int k = 0; k < 4; ++k)
                    {
                        const size_t j = (size_t)(y * 2 + (k >> 1)) * W + x * 2 + (k & 1);
                        const int s = walkSrc[j];
                        if (s < 0 || E[j * 3] < 0.0f)
                            continue;
                        const unsigned int* a4 = (const unsigned int*)ad0.data() + ((size_t)(s / W) * pitch + (s % W)) * 4;
                        const float al[3] = { h2f(a4[0] & 0xffffu), h2f(a4[0] >> 16), h2f(a4[1] & 0xffffu) };
                        for (int c = 0; c < 3; ++c)
                            acc[c] += 0.25f * E[j * 3 + c] * al[c];
                    }
                    for (int c = 0; c < 3; ++c)
                        walkImg.push_back(acc[c]);
                }
        }
    };
    auto octDecode = [](float ex, float ey, float* n) {
        float z = 1.0f - fabsf(ex) - fabsf(ey), x = ex, y = ey;
        if (z < 0.0f)
        {
            x = (1.0f - fabsf(ey)) * (ex >= 0.0f ? 1.0f : -1.0f);
            y = (1.0f - fabsf(ex)) * (ey >= 0.0f ? 1.0f : -1.0f);
        }
        const float l = sqrtf(x * x + y * y + z * z);
        n[0] = x / l;
        n[1] = y / l;
        n[2] = z / l;
    };
    // A result kept per screen pixel of the ray frame, pushed into the apply frame as rt_resolve does in game: each apply pixel's
    // world point projected into the ray frame's camera, the ray-frame pixel there taken (3 x 3) if it shows the same surface
    // (within 0.02 + 0.01 x distance, geometric normals within 37 deg); the rest are holes, filled from a pyramid of the matched
    // pixels (ratio: their ratio to Fox's ambient, times Fox's ambient at the hole, as the game's R). vals: W x H x C on the ray
    // frame, < 0 = no surface. Returns the share of the apply frame's surface pixels that were holes.
    auto reproject = [&](const std::vector<float>& vals, int C, bool ratio, const FrameData& rf, const FrameData& af,
                         std::vector<float>& outv) {
        const float* Pr = (const float*)rf.pos.data();
        const float* Pa = (const float*)af.pos.data();
        const float* Nr = (const float*)rf.nrm.data();
        const float* Na = (const float*)af.nrm.data();
        const float* er = Pr + (size_t)H * pitch * 4;
        auto foxAt = [&](const FrameData& fdd, size_t j, int c) {
            const int sp = fdd.src[j];
            return sp >= 0 ? fmaxf(fox[(size_t)sp * 3 + c], 1e-4f) : 1.0f;
        };
        outv.assign((size_t)W * H * C, -1.0f);
        // pyramid level 0: the matched values (ratios), weight 1
        std::vector<std::vector<float>> pyr(1, std::vector<float>((size_t)W * H * (C + 1), 0.0f));
        std::vector<char> hole((size_t)W * H, 0);
        size_t nSurf = 0, nHole = 0;
        for (UINT y = 0; y < H; ++y)
            for (UINT x = 0; x < W; ++x)
            {
                const size_t j = (size_t)y * W + x, i = (size_t)y * pitch + x;
                if (!(Pa[i * 4 + 3] > 0.0f))
                    continue;
                ++nSurf;
                const float* P = Pa + i * 4;
                float na[3];
                octDecode(Na[i * 4 + 2], Na[i * 4 + 3], na);
                const double d[3] = { P[0] - er[6 * 4], P[1] - er[6 * 4 + 1], P[2] - er[6 * 4 + 2] };
                double v[3];
                for (int c = 0; c < 3; ++c)
                    v[c] = d[0] * er[1 * 4 + c] + d[1] * er[2 * 4 + c] + d[2] * er[3 * 4 + c];
                int best = -1;
                if (v[2] > 0.01)
                {
                    const double clx = v[0] / (er[4 * 4] * v[2]) + er[5 * 4], cly = v[1] / (er[4 * 4 + 1] * v[2]) + er[5 * 4 + 1];
                    if (fabs(clx) < 1.0 && fabs(cly) < 1.0)
                    {
                        const int qx = (int)(((clx * 0.5 + 0.5) * er[5 * 4 + 2] - 1.0) * 0.5);
                        const int qy = (int)(((0.5 - cly * 0.5) * er[5 * 4 + 3] - 1.0) * 0.5);
                        const float tol = 0.02f + 0.01f * P[3];
                        float bd = 1e30f;
                        for (int dy = -1; dy <= 1; ++dy)
                            for (int dx = -1; dx <= 1; ++dx)
                            {
                                const int kx = qx + dx, ky = qy + dy;
                                if (kx < 0 || ky < 0 || kx >= (int)W || ky >= (int)H)
                                    continue;
                                const size_t ki = (size_t)ky * pitch + kx, kj = (size_t)ky * W + kx;
                                if (!(Pr[ki * 4 + 3] > 0.0f) || vals[kj * C] < 0.0f)
                                    continue;
                                const float e0 = Pr[ki * 4] - P[0], e1 = Pr[ki * 4 + 1] - P[1], e2 = Pr[ki * 4 + 2] - P[2];
                                const float dd = sqrtf(e0 * e0 + e1 * e1 + e2 * e2);
                                if (dd > tol || dd >= bd)
                                    continue;
                                float nr[3];
                                octDecode(Nr[ki * 4 + 2], Nr[ki * 4 + 3], nr);
                                if (nr[0] * na[0] + nr[1] * na[1] + nr[2] * na[2] < 0.8f)
                                    continue;
                                bd = dd;
                                best = (int)kj;
                            }
                    }
                }
                if (best < 0)
                {
                    hole[j] = 1;
                    ++nHole;
                    continue;
                }
                float* o = &pyr[0][j * (C + 1)];
                for (int c = 0; c < C; ++c)
                    o[c] = vals[(size_t)best * C + c] / (ratio && c < 3 ? foxAt(rf, (size_t)best, c) : 1.0f);
                o[C] = 1.0f;
            }
        // coarser levels: the sums of the matched pixels below
        std::vector<UINT> lw(1, W), lh(1, H);
        while (lw.back() > 1 || lh.back() > 1)
        {
            const UINT w2 = (lw.back() + 1) / 2, h2 = (lh.back() + 1) / 2;
            std::vector<float> nx((size_t)w2 * h2 * (C + 1), 0.0f);
            const std::vector<float>& pv = pyr.back();
            for (UINT y = 0; y < lh.back(); ++y)
                for (UINT x = 0; x < lw.back(); ++x)
                {
                    const float* a = &pv[((size_t)y * lw.back() + x) * (C + 1)];
                    float* b = &nx[((size_t)(y / 2) * w2 + x / 2) * (C + 1)];
                    for (int c = 0; c <= C; ++c)
                        b[c] += a[c];
                }
            pyr.push_back(std::move(nx));
            lw.push_back(w2);
            lh.push_back(h2);
        }
        for (UINT y = 0; y < H; ++y)
            for (UINT x = 0; x < W; ++x)
            {
                const size_t j = (size_t)y * W + x;
                if (!(Pa[((size_t)y * pitch + x) * 4 + 3] > 0.0f))
                    continue;
                const float* src = nullptr;
                if (!hole[j])
                {
                    src = &pyr[0][j * (C + 1)];
                }
                else
                {
                    for (size_t l = 1; l < pyr.size() && !src; ++l)
                    {
                        const float* q = &pyr[l][((size_t)(y >> l) * lw[l] + (x >> l)) * (C + 1)];
                        if (q[C] > 0.0f)
                            src = q;
                    }
                }
                if (!src)
                    continue;
                for (int c = 0; c < C; ++c)
                    outv[j * C + c] = src[c] / src[C] * (ratio && c < 3 ? foxAt(af, j, c) : 1.0f);
            }
        return nSurf ? (double)nHole / (double)nSurf : 0.0;
    };
    std::vector<double> holeRows;   // per walk frame: the share of the view the lag left as holes (screen-space results)
    auto v2Ambient = [&](const unsigned int* o) {
        std::vector<float> E((size_t)W * H * 3, -1.0f);
        const float* P = (const float*)posData.data();
        const float* er = P + (size_t)H * pitch * 4;
        for (UINT y = 0; y < H; ++y)
            for (UINT x = 0; x < W; ++x)
            {
                const size_t i = (size_t)y * pitch + x, j = (size_t)y * W + x;
                if (!(P[i * 4 + 3] > 0.0f))
                    continue;
                float d[3];
                octDecode(h2f(o[i * 4] & 0xffffu), h2f(o[i * 4] >> 16), d);
                const float vis = fminf(fmaxf(h2f(o[i * 4 + 1] & 0xffffu), 0.0f), 1.0f);
                const float hb[3] = { h2f(o[i * 4 + 2] & 0xffffu), h2f(o[i * 4 + 2] >> 16), h2f(o[i * 4 + 3] & 0xffffu) };
                const float b[9] = { 0.282095f, 0.488603f * d[1], 0.488603f * d[2], 0.488603f * d[0], 1.092548f * d[0] * d[1],
                    1.092548f * d[1] * d[2], 0.315392f * (3.0f * d[2] * d[2] - 1.0f), 1.092548f * d[0] * d[2], 0.546274f * (d[0] * d[0] - d[1] * d[1]) };
                for (int c = 0; c < 3; ++c)
                {
                    float sky = 0.0f;
                    for (int k = 0; k < 9; ++k)
                        sky += er[(8 + k) * 4 + c] * b[k];
                    const float e = hb[c] + vis * fmaxf(sky, 0.0f);
                    E[j * 3 + c] = e == e ? e : 0.0f;
                }
            }
        return E;
    };
    auto walkFinish = [&](const char* sysName) {
        const size_t nr = walkRows.size() / 4;
        double m[4] = {}, wst[3] = {};
        UINT cnt = 0;
        for (size_t r = 0; r < nr; ++r)
        {
            for (int k = 0; k < 4; ++k)
                m[k] += walkRows[r * 4 + k];
            for (int k = 0; k < 3; ++k)
                wst[k] = walkRows[r * 4 + k] > wst[k] ? walkRows[r * 4 + k] : wst[k];
            ++cnt;
        }
        for (int k = 0; k < 4; ++k)
            m[k] /= cnt ? cnt : 1;
        double hm = 0.0, hw = 0.0;
        for (double h : holeRows)
        {
            hm += h / (double)holeRows.size();
            hw = h > hw ? h : hw;
        }
        printf("WALK %s: frames 1-%u after the warm-up, %% of pixels changing at the same world point between frames > 3 / 10 / 25 %%: mean %.2f / %.2f / "
               "%.2f, worst frame %.2f / %.2f / %.2f (compared %.0f %% of the view); lag %u frames: %.2f %% of the view filled as holes (worst "
               "%.2f %%)\n", sysName, (UINT)nr, m[0], m[1], m[2], wst[0], wst[1], wst[2], m[3], lag, 100.0 * hm, 100.0 * hw);
        std::string pth = folder + "/walk_" + tag + ".txt";
        FILE* fo = fopen(pth.c_str(), "w");
        for (size_t r = 0; r < nr; ++r)
            fprintf(fo, "%.3f %.3f %.3f %.2f\n", walkRows[r * 4], walkRows[r * 4 + 1], walkRows[r * 4 + 2], walkRows[r * 4 + 3]);
        fclose(fo);
        writeFile(folder + "/walkimg_" + tag + ".bin", walkImg.data(), walkImg.size() * 4);
    };
    // the camera (world - E) of the frame in the positions' extra row, element 6
    auto camOfFrame = [&](double* c) {
        const float* er = (const float*)posData.data() + (size_t)H * pitch * 4;
        for (int a = 0; a < 3; ++a)
        {
            c[a] = Ew[a] + (double)er[6 * 4 + a] - eoff[a];
        }
    };
    const bool leafFixed = envi("MGSVCS_IG_LEAFFIXED", 1) != 0;
    const bool lamps = envi("MGSVCS_IG_LAMPS", 1) != 0;
    const bool strict = envi("MGSVCS_IG_STRICT", 1) != 0;
    const float leaf = envf("MGSVCS_IG_LEAF", 0.6f);

    if (v2)
    {
        // ======== RTGI v2, the game's passes (tests/rt/rtgi2_ingame.cpp's loop, with a new frame's inputs per frame) ========
        std::string v2cso = std::string(getenv("MGSVCS_G3_V2CSO") ? getenv("MGSVCS_G3_V2CSO") : "dist/mgsvcs_shaders") + "/";
        const UINT tile = 8, tilesX = (W + tile - 1) / tile, tilesY = (H + tile - 1) / tile, nBase = tilesX * tilesY;
        const UINT subX = (W + 3) / 4, subY = (H + 3) / 4, nSub = subX * subY, maxProbes = nBase + nSub;
        const UINT kCap = 1u << 19, kStride = 24;
        ID3D12Resource* cache = uavBuf((UINT64)kCap * kStride * 4);
        ID3D12Resource* probe[2] = { uavBuf((UINT64)maxProbes * 6 * 16), uavBuf((UINT64)maxProbes * 6 * 16) };
        ID3D12Resource* nearB[2] = { uavBuf(pxBytes), uavBuf(pxBytes) };
        ID3D12Resource* scratch = uavBuf(((UINT64)nSub + 8) * 4);
        ID3D12Resource* stats = uavBuf(1024);
        ID3D12Resource* dummy = uavBuf(256);
        std::vector<unsigned int> out0((size_t)pitch * H * 4, 0);
        {
            const float* pp = (const float*)posData.data();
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
        submitWait();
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
        rp[15].ParameterType = D3D12_ROOT_PARAMETER_TYPE_SRV;
        rp[15].Descriptor.ShaderRegister = 8;
        ID3D12RootSignature* rs = makeRs(rp, 16);
        const char* names[11] = { "RtgiClear", "RtgiCacheWrite", "RtgiCacheResolve", "RtgiProbePlace", "RtgiProbeCover",
            "RtgiProbeTrace", "RtgiProbeFilter", "RtgiNear", "RtgiNearFilter", "RtgiInterp", "RtgiRelight" };
        ID3D12PipelineState* pso[11];
        for (int k = 0; k < 11; ++k)
        {
            pso[k] = makePso(rs, v2cso + "rtgi2_" + names[k] + ".cso");
        }
        float nearScale = 10.0f, facePow = 2.0f, bounce = 1.0f;
        UINT nb, fb, lb, bob, eb[3];
        memcpy(&nb, &nearScale, 4);
        memcpy(&fb, &facePow, 4);
        memcpy(&lb, &leaf, 4);
        memcpy(&bob, &bounce, 4);
        const float e3[3] = { (float)Ew[0], (float)Ew[1], (float)Ew[2] };
        memcpy(eb, e3, 12);
        const UINT insertBits = 1u | (envi("MGSVCS_IG_STEADY", 1) ? 2u : 0u) | (strict ? 4u : 0u) | (lamps ? 8u : 0u);
        // GPU timestamps round the frame's passes, for the cost comparison with v3
        ID3D12QueryHeap* qh2;
        D3D12_QUERY_HEAP_DESC qhd2 = {};
        qhd2.Type = D3D12_QUERY_HEAP_TYPE_TIMESTAMP;
        qhd2.Count = 2;
        CHECK(g_dev->CreateQueryHeap(&qhd2, IID_PPV_ARGS(&qh2)));
        ID3D12Resource* qrb2 = makeBuffer(64, D3D12_HEAP_TYPE_READBACK, D3D12_RESOURCE_STATE_COPY_DEST);
        double v2ms = 0.0;
        UINT v2n = 0;
        for (UINT frame = 1; frame <= nFrames; ++frame)
        {
            loadFrame(frame - 1);
            UINT c[24] = { pitch, W, H, frame, tile, 4u, 1u, 2u, eb[0], eb[1], eb[2], lb, leafFixed ? 2u : 0u, bob, 0u, 1u, 4u, nb, 4u,
                2u, fb, 300u, insertBits, nBase };
            g_cl->SetComputeRootSignature(rs);
            g_cl->SetComputeRootShaderResourceView(0, tlas->GetGPUVirtualAddress());
            g_cl->SetComputeRootShaderResourceView(1, posB->GetGPUVirtualAddress());
            g_cl->SetComputeRootShaderResourceView(2, nrmB->GetGPUVirtualAddress());
            g_cl->SetComputeRootShaderResourceView(3, vb->GetGPUVirtualAddress());
            g_cl->SetComputeRootShaderResourceView(4, adB->GetGPUVirtualAddress());
            g_cl->SetComputeRootShaderResourceView(6, tab->GetGPUVirtualAddress());
            g_cl->SetComputeRootShaderResourceView(15, lampsB->GetGPUVirtualAddress());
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
                uavBarrierAll();
            };
            const UINT gx = (W + 7) / 8, gy = (H + 7) / 8, cg = (kCap + 63) / 64;
            g_cl->EndQuery(qh2, D3D12_QUERY_TYPE_TIMESTAMP, 0);
            run(0, nullptr, nullptr, nullptr, nullptr, 0, 0, (nSub + 4 + 63) / 64, 1);
            run(1, nullptr, nullptr, nullptr, nullptr, 0, 0, gx, gy);
            run(2, nullptr, nullptr, nullptr, nullptr, 0, 0, cg, 1);
            run(3, nullptr, nullptr, nullptr, probe[0], 0, 0, (tilesX + 7) / 8, (tilesY + 7) / 8);
            run(4, nullptr, nullptr, nullptr, probe[0], 0, 0, (subX + 7) / 8, (subY + 7) / 8);
            run(5, nullptr, nullptr, nullptr, probe[0], 0, 0, 256, (maxProbes + 255) / 256);
            barrier(probe[0], D3D12_RESOURCE_STATE_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
            run(6, probe[0], nullptr, nullptr, probe[1], 0, 0, (maxProbes + 63) / 64, 1);
            barrier(probe[1], D3D12_RESOURCE_STATE_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
            run(7, nullptr, nullptr, nearB[0], nullptr, 0, 0, gx, gy);
            barrier(nearB[0], D3D12_RESOURCE_STATE_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
            run(8, nullptr, nearB[0], nearB[1], nullptr, 0, 1, gx, gy);
            barrier(nearB[1], D3D12_RESOURCE_STATE_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
            barrier(nearB[0], D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
            run(8, nullptr, nearB[1], nearB[0], nullptr, 0, 2, gx, gy);
            barrier(nearB[0], D3D12_RESOURCE_STATE_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
            run(9, probe[1], nearB[0], nullptr, nullptr, 2u, 0, gx, gy);
            run(10, nullptr, nullptr, nullptr, nullptr, 0, 0, cg, 1);
            g_cl->EndQuery(qh2, D3D12_QUERY_TYPE_TIMESTAMP, 1);
            g_cl->ResolveQueryData(qh2, D3D12_QUERY_TYPE_TIMESTAMP, 0, 2, qrb2, 0);
            barrier(probe[0], D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
            barrier(probe[1], D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
            barrier(nearB[0], D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
            barrier(nearB[1], D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
            const bool save = pathMode || frame >= nFrames - 1;
            if (save)
            {
                barrier(outB, D3D12_RESOURCE_STATE_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_COPY_SOURCE);
                g_cl->CopyBufferRegion(rb, 0, outB, 0, pxBytes);
                barrier(outB, D3D12_RESOURCE_STATE_COPY_SOURCE, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
            }
            submitWait();
            if (frame > 8 && !walk)
            {
                UINT64* tq = nullptr;
                qrb2->Map(0, nullptr, (void**)&tq);
                v2ms += (double)(tq[1] - tq[0]) * 1000.0 / (double)freq;
                ++v2n;
                qrb2->Unmap(0, nullptr);
            }
            if (save)
            {
                void* p = nullptr;
                rb->Map(0, nullptr, &p);
                if (walk)
                {
                    if (frame - 1 >= walkWarm)
                    {
                        // v2's output is per screen pixel of the ray frame: into the current frame as rt_resolve does
                        std::vector<float> E = v2Ambient((const unsigned int*)p);
                        if (lag)
                        {
                            std::vector<float> Ea;
                            holeRows.push_back(reproject(E, 3, true, walkData(rayWi), walkData(applyWi), Ea));
                            E.swap(Ea);
                        }
                        walkFrame(frame - 1 - walkWarm, E);
                    }
                }
                else
                {
                    char name[512];
                    if (seq.empty())
                    {
                        _snprintf_s(name, sizeof(name), _TRUNCATE, "%s/ig_%s_%s.bin", folder.c_str(), tag.c_str(), frame == nFrames - 1 ? "a" : "b");
                    }
                    else
                    {
                        _snprintf_s(name, sizeof(name), _TRUNCATE, "%s/seq2_%s_%u.bin", folder.c_str(), tag.c_str(), frame - 1);
                    }
                    writeFile(name, p, (size_t)pxBytes);
                }
                rb->Unmap(0, nullptr);
            }
        }
        if (walk)
        {
            walkFinish("v2");
        }
        if (v2n > 0)
        {
            printf("GPU per frame (mean of %u): RTGI v2's passes %.2f ms\n", v2n, v2ms / v2n);
        }
        printf("DONE_RTGI3_OFFLINE (v2)\n");
        return 0;
    }

    // ======== RTGI v3 ========
    const UINT boxes = (UINT)envi("MGSVCS_G3_BOXES", 5);
    UINT nx = 24, ny = 12, nz = 24;
    if (getenv("MGSVCS_G3_N"))
    {
        sscanf(getenv("MGSVCS_G3_N"), "%u %u %u", &nx, &ny, &nz);
    }
    const UINT NP = nx * ny * nz, total = boxes * NP;
    const UINT rays = (UINT)envi("MGSVCS_G3_RAYS", 128);
    float intervals[6] = { 2, 4, 6, 8, 12, 16 };
    if (getenv("MGSVCS_G3_INTERVALS"))
    {
        sscanf(getenv("MGSVCS_G3_INTERVALS"), "%f %f %f %f %f %f", &intervals[0], &intervals[1], &intervals[2], &intervals[3],
            &intervals[4], &intervals[5]);
    }
    Cb cb = {};
    cb.pitch = pitch;
    cb.w = W;
    cb.h = H;
    cb.E[0] = (float)Ew[0];
    cb.E[1] = (float)Ew[1];
    cb.E[2] = (float)Ew[2];
    cb.expo = 1.0f;   // the snapshot's light buffer is the exposure-free reference (rt_prep's exposure row is 1 offline)
    cb.n[0] = nx;
    cb.n[1] = ny;
    cb.n[2] = nz;
    cb.boxes = boxes;
    cb.s0 = envf("MGSVCS_G3_S0", 0.25f);
    cb.mult = envf("MGSVCS_G3_MULT", 3.0f);
    cb.band = envf("MGSVCS_G3_BAND", 2.0f);
    // round 3 (default): surface probes + the current-frame contact pass; round 2: screen probes between the contact rays and the
    // volume (its split radius R = 2 x the spacing); round 1: the volume + per-pixel near rays
    cb.round = (UINT)envi("MGSVCS_G3_ROUND", 3);
    const bool r3 = cb.round == 3u;
    // round 3's contact pass: directions fixed in the world (1) or the screen-space slices of SSILVB (0)
    const bool cWorld = envi("MGSVCS_G3_CWORLD", 1) != 0;
    // the contact pass's smoothing: 2 = a-trous steps 1 and 2, 1 = step 1 twice, 0 = none (round 3 only; rounds 1-2 always 2)
    const int cSmooth = r3 ? envi("MGSVCS_G3_CSMOOTH", 2) : 2;
    // round 3's cost cuts (each measured): the smoothing with 3 x 3 kernels, the local means on a 4 x 4 grid, a ray hit's indirect
    // light from the one probe cell it lies in
    const bool cSmall = envi("MGSVCS_G3_CSMALL", 0) != 0;   // 1 at Balanced: canyon walk 1.42 -> 2.05 % > 3 %, -0.9 ms
    // the local means: 0 = a-trous steps 4, 8 with 5 x 5 kernels, 1 = a 4 x 4 grid (screen-fixed cells: the canyon walk read
    // 1.9 -> 5.6 % > 3 %, the cell centres land on other surfaces as the view moves), 2 = the same steps with 3 x 3 kernels
    const int cGrid = envi("MGSVCS_G3_CGRID", 2);
    cb.nearScale = envf("MGSVCS_G3_NEARSCALE", cb.round == 2u ? 2.0f : 1.0f);
    cb.rays = rays;
    cb.nearRays = (UINT)envi("MGSVCS_G3_NEARRAYS", 4);
    const bool nearOn = envi("MGSVCS_G3_NEAR", 1) != 0;
    int front = envi("MGSVCS_G3_FRONT", -1);
    auto flagsNow = [&]() {
        return (leafFixed ? 1u : 0u) | (lamps ? 2u : 0u) | (strict ? 4u : 0u) | (front == 1 ? 8u : 0u) | (nearOn ? 16u : 0u) |
            (envi("MGSVCS_G3_RELOC", 1) ? 32u : 0u) | (envi("MGSVCS_G3_QUARTER", 0) ? 64u : 0u) |
            (envi("MGSVCS_G3_COARSE", 1) ? 128u : 0u) | (envi("MGSVCS_G3_NOSKY", 0) ? 256u : 0u) |
            (envi("MGSVCS_G3_VIS", 0) ? 512u : 0u) | 
            (envi("MGSVCS_G3_WSEED", 0) ? 2048u : 0u) | (envi("MGSVCS_G3_TOSKY", 1) ? 4096u : 0u) |
            (envi("MGSVCS_G3_FEEDBACK", 1) ? 8192u : 0u) | (envi("MGSVCS_G3_DIRTERM", 1) ? 16384u : 0u) |
            (envi("MGSVCS_G3_PFILTER", 1) ? 0u : 32768u) | (envi("MGSVCS_G3_CDEBIAS", 1) ? 65536u : 0u) |
            (envi("MGSVCS_G3_DBGCNT", 0) ? 262144u : 0u) | (envi("MGSVCS_G3_PINSIDE", 0) ? 524288u : 0u) |
            (envi("MGSVCS_G3_TRIALB", 0) ? 1048576u : 0u) | (envi("MGSVCS_G3_TRIALB", 0) == 2 ? 2097152u : 0u) |
            (envi("MGSVCS_G3_HITONE", 1) ? 4194304u : 0u) | (envi("MGSVCS_G3_THALF", 0) ? 8388608u : 0u) |
            (envi("MGSVCS_G3_OLDCELLALB", 0) ? 16777216u : 0u) | (envi("MGSVCS_G3_CGRID", 2) == 1 ? 33554432u : 0u) |
            (r3 && envi("MGSVCS_G3_GAMEOUT", 0) ? 67108864u : 0u) | (r3 && envi("MGSVCS_G3_OBJTEST", 0) ? 134217728u : 0u);
    };
    cb.hyst = envf("MGSVCS_G3_HYST", 0.97f);
    cb.distHyst = envf("MGSVCS_G3_DHYST", 0.95f);
    cb.change = envf("MGSVCS_G3_CHANGE", 0.4f);
    cb.changeH = envf("MGSVCS_G3_CHANGEH", 0.5f);
    cb.normalBias = envf("MGSVCS_G3_NBIAS", 0.1f);
    cb.viewBias = envf("MGSVCS_G3_VBIAS", 0.3f);
    cb.leaf = leaf;
    cb.bounce = envf("MGSVCS_G3_BOUNCE", 1.0f);
    cb.bleed = envf("MGSVCS_G3_BLEED", 1.0f);
    cb.albMax = 0.9f;
    cb.rayClamp = envf("MGSVCS_G3_CLAMP", 0.0f);
    cb.maxDistMul = 1.5f * 1.7320508f;
    cb.maxAge = (UINT)envi("MGSVCS_G3_MAXAGE", 600);
    cb.relocN = 8;
    cb.minFront = 0.1f;
    cb.insideShare = 0.25f;
    const UINT spTile = 8u, spTilesX = (W + spTile - 1) / spTile, spTilesY = (H + spTile - 1) / spTile, spBase = spTilesX * spTilesY;
    const UINT spSubX = (W + spTile / 2 - 1) / (spTile / 2), spSubY = (H + spTile / 2 - 1) / (spTile / 2), spSub = spSubX * spSubY;
    const UINT spMax = spBase + spSub;
    cb.spTile = spTile;
    cb.spRays = (UINT)envi("MGSVCS_G3_SPRAYS", 4);
    cb.spAdaptRays = (UINT)envi("MGSVCS_G3_SPADAPT", 1);
    cb.spShare = (UINT)envi("MGSVCS_G3_SPSHARE", 2);
    cb.spBase = spBase;
    cb.facePow = envf("MGSVCS_G3_FACEPOW", 2.0f);
    cb.contactK = envf("MGSVCS_G3_CONTACTK", 0.0715f);
    cb.pS0 = envf("MGSVCS_G3_PS0", 1.0f / 128.0f);
    cb.pK = envf("MGSVCS_G3_PK", 0.0143f);
    cb.pLevels = (UINT)envi("MGSVCS_G3_PLEVELS", 12);
    cb.pHyst = envf("MGSVCS_G3_PHYST", 0.98f);
    cb.pRcK = envf("MGSVCS_G3_PRCK", 2.0f);
    cb.pBudget = (UINT)envi("MGSVCS_G3_PBUDGET", 32768);
    cb.pThick = envf("MGSVCS_G3_PTHICK", 0.5f);
    cb.pSlices = (UINT)envi("MGSVCS_G3_PSLICES", 8);
    cb.pLoops = (UINT)envi("MGSVCS_G3_PLOOPS", 1);
    cb.pDirK = envf("MGSVCS_G3_PDIRK", 0.5f);
    printf("v3 round %u: %u boxes of %ux%ux%u (spacing %.2f x %.1f^b), %u rays, split x%.2f, %s (%u rays), hysteresis %.3f%s\n", cb.round,
        boxes, nx, ny, nz, cb.s0, cb.mult, rays, cb.nearScale,
        nearOn ? (r3 ? "contact pass (current frame)" : (cb.round == 2u ? "contact rays" : "near field")) : "no per-pixel term", cb.nearRays,
        cb.hyst, cb.round == 2u ? "; screen probes 8 x 8 tiles" : "");
    if (r3)
    {
        printf("surface probes: spacing %.4f m x 2^l (%u levels), %.5f m per m of distance, %u rays per update, hysteresis %.2f, contact "
               "radius %.1f x spacing (%u slices, thickness %.2f), up to %u updates per pass, direction term %s\n", cb.pS0, cb.pLevels, cb.pK,
            16u * cb.pLoops, cb.pHyst, cb.pRcK, cb.pSlices, cb.pThick, cb.pBudget, envi("MGSVCS_G3_DIRTERM", 1) ? "on" : "off");
    }
    if (lag)
    {
        printf("walk with the in-game lag: the rays run %u frames behind the frame shown\n", lag);
    }

    const UINT kS3Words = (1u << 19) * 20u + (1u << 16) * 8u + (1u << 20);   // rtgi3_surface.hlsli
    ID3D12Resource* irr = uavBuf((UINT64)total * 36 * 16);
    ID3D12Resource* dist = uavBuf((UINT64)total * 196 * 4);
    ID3D12Resource* state = uavBuf((UINT64)total * 32);
    ID3D12Resource* rayOut = uavBuf((UINT64)total * rays * 16);
    ID3D12Resource* surf = uavBuf((UINT64)kS3Words * 4);
    ID3D12Resource* nA[2] = { uavBuf(pxBytes), uavBuf(pxBytes) };
    ID3D12Resource* nB[2] = { uavBuf(pxBytes), uavBuf(pxBytes) };
    ID3D12Resource* fin = uavBuf(pxBytes);
    ID3D12Resource* stats = uavBuf(1024);
    ID3D12Resource* dummyU = uavBuf(256);
    ID3D12Resource* cbUp = makeBuffer(512, D3D12_HEAP_TYPE_UPLOAD, D3D12_RESOURCE_STATE_GENERIC_READ);
    ID3D12Resource* spA = uavBuf((UINT64)spMax * 6 * 16);
    ID3D12Resource* spB = uavBuf((UINT64)spMax * 6 * 16);
    ID3D12Resource* spScratch = uavBuf(((UINT64)spSub + 8) * 4);
    ID3D12Resource* rbSp = makeBuffer(((UINT64)spSub + 8) * 4, D3D12_HEAP_TYPE_READBACK, D3D12_RESOURCE_STATE_COPY_DEST);
    ID3D12Resource* listUp = makeBuffer((UINT64)total * 4, D3D12_HEAP_TYPE_UPLOAD, D3D12_RESOURCE_STATE_GENERIC_READ);
    ID3D12Resource* rbFin = makeBuffer(pxBytes, D3D12_HEAP_TYPE_READBACK, D3D12_RESOURCE_STATE_COPY_DEST);
    ID3D12Resource* rbFull = makeBuffer(pxBytes, D3D12_HEAP_TYPE_READBACK, D3D12_RESOURCE_STATE_COPY_DEST);
    ID3D12Resource* rbInfo = makeBuffer(pxBytes, D3D12_HEAP_TYPE_READBACK, D3D12_RESOURCE_STATE_COPY_DEST);
    ID3D12Resource* rbStats = makeBuffer(1024, D3D12_HEAP_TYPE_READBACK, D3D12_RESOURCE_STATE_COPY_DEST);
    // round 3: the surface probes (rtgi3_sprobe.hlsli: 2^18 slots x 16 uints + the touched list; 2^18 x 7 records + 2 x 5
    // scratch)
    const UINT kPCap = 1u << 18;
    ID3D12Resource* pMeta = r3 ? uavBuf((UINT64)kPCap * 17u * 4u) : dummyU;
    ID3D12Resource* pData = r3 ? uavBuf((UINT64)kPCap * 17u * 16u) : dummyU;
    // round 1 under the lag: its near field read back, pushed into the current frame, put back
    ID3D12Resource* rbNear[2] = { nullptr, nullptr };
    if (lag && cb.round == 1u)
    {
        rbNear[0] = makeBuffer(pxBytes, D3D12_HEAP_TYPE_READBACK, D3D12_RESOURCE_STATE_COPY_DEST);
        rbNear[1] = makeBuffer(pxBytes, D3D12_HEAP_TYPE_READBACK, D3D12_RESOURCE_STATE_COPY_DEST);
    }
    submitWait();

    // round 3: the contact pass's local means (two more a-trous steps, 4 and 8, over the filtered result)
    ID3D12Resource* nC[2] = { r3 ? uavBuf(pxBytes) : dummyU, r3 ? uavBuf(pxBytes) : dummyU };
    // the in-game output path (MGSVCS_G3_GAMEOUT) and the moving-object path on every pixel (MGSVCS_G3_OBJTEST)
    const bool gameOut = r3 && envi("MGSVCS_G3_GAMEOUT", 0) != 0;
    const bool objTest = r3 && envi("MGSVCS_G3_OBJTEST", 0) != 0;
    ID3D12Resource* gameOutB = gameOut ? uavBuf(pxBytes) : dummyU;
    ID3D12Resource* rbGame = gameOut ? makeBuffer(pxBytes, D3D12_HEAP_TYPE_READBACK, D3D12_RESOURCE_STATE_COPY_DEST) : nullptr;
    if (objTest)
    {
        std::vector<char> ad = readFile(frameFile(0, "ad", "ig_ad.bin"));
        const UINT one = 1u;
        for (size_t k = 0; k + 16 <= ad.size(); k += 16)
        {
            memcpy(ad.data() + k + 12, &one, 4);
        }
        updateBuf(adB, ad);
    }
    // debug (MGSVCS_G3_TRIALB): the reference's albedo per triangle (ref_in/tri_alb.bin, the same order as ig_vb.bin)
    ID3D12Resource* triAlbB = nullptr;
    {
        std::vector<char> ta((size_t)ntri * 16, 0);
        if (envi("MGSVCS_G3_TRIALB", 0))
        {
            std::vector<char> raw = readFile(in + "tri_alb.bin");
            for (UINT t = 0; t < ntri && (size_t)(t + 1) * 12 <= raw.size(); ++t)
                memcpy(ta.data() + (size_t)t * 16, raw.data() + (size_t)t * 12, 12);
        }
        triAlbB = srvBuf(ta);
    }
    // root signature: b0 parameters (CBV), b1 4 constants, t0..t10, u0..u12, t11..t13, u13 (rtgi3_cs.hlsl; u13 = the game's ray
    // output, written only with g_flags bit 26: never here, so a dummy)
    D3D12_ROOT_PARAMETER rp[30] = {};
    rp[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_CBV;
    rp[0].Descriptor.ShaderRegister = 0;
    rp[1].ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
    rp[1].Constants.ShaderRegister = 1;
    rp[1].Constants.Num32BitValues = 4;
    for (int i = 0; i < 11; ++i)
    {
        rp[2 + i].ParameterType = D3D12_ROOT_PARAMETER_TYPE_SRV;
        rp[2 + i].Descriptor.ShaderRegister = i;
    }
    for (int i = 0; i < 13; ++i)
    {
        rp[13 + i].ParameterType = D3D12_ROOT_PARAMETER_TYPE_UAV;
        rp[13 + i].Descriptor.ShaderRegister = i;
    }
    for (int i = 0; i < 3; ++i)
    {
        rp[26 + i].ParameterType = D3D12_ROOT_PARAMETER_TYPE_SRV;
        rp[26 + i].Descriptor.ShaderRegister = 11 + i;
    }
    rp[29].ParameterType = D3D12_ROOT_PARAMETER_TYPE_UAV;
    rp[29].Descriptor.ShaderRegister = 13;
    ID3D12RootSignature* rs = makeRs(rp, 30);
    enum
    {
        kClear,
        kSurfWrite,
        kSurfResolve,
        kTrace,
        kBlend,
        kNear,
        kNearFilter,
        kResolve,
        kFront,
        kSpClear,
        kSpPlace,
        kSpCover,
        kSpTrace,
        kSpFilter,
        kResolve2,
        kSurfGI,
        kSurfGIResolve,
        kPTouch,
        kPNorm,
        kPTrace,
        kPFilter,
        kPBlend,
        kContact,
        kResolve3,
        kDbgDepth,
        kContactW,
        kCMean,
        kPasses
    };
    const char* names[kPasses] = { "Rtgi3Clear", "Rtgi3SurfWrite", "Rtgi3SurfResolve", "Rtgi3ProbeTrace", "Rtgi3ProbeBlend", "Rtgi3Near",
        "Rtgi3NearFilter", "Rtgi3Resolve", "Rtgi3FrontTest", "Rtgi3SpClear", "Rtgi3SpPlace", "Rtgi3SpCover", "Rtgi3SpTrace",
        "Rtgi3SpFilter", "Rtgi3Resolve2", "Rtgi3SurfGI", "Rtgi3SurfGIResolve", "Rtgi3PTouch", "Rtgi3PNorm", "Rtgi3PTrace", "Rtgi3PFilter", "Rtgi3PBlend",
        "Rtgi3Contact", "Rtgi3Resolve3", "Rtgi3DbgDepth", "Rtgi3ContactW", "Rtgi3CMean" };
    ID3D12PipelineState* pso[kPasses];
    for (int k = 0; k < kPasses; ++k)
    {
        pso[k] = makePso(rs, cso + "rtgi3_" + names[k] + ".cso");
    }
    ID3D12QueryHeap* qh;
    D3D12_QUERY_HEAP_DESC qhd = {};
    qhd.Type = D3D12_QUERY_HEAP_TYPE_TIMESTAMP;
    qhd.Count = 16;
    CHECK(g_dev->CreateQueryHeap(&qhd, IID_PPV_ARGS(&qh)));
    ID3D12Resource* qrb = makeBuffer(128, D3D12_HEAP_TYPE_READBACK, D3D12_RESOURCE_STATE_COPY_DEST);
    double prof[6] = {};   // round 3: touch, settle, trace, share, blend; contact pass alone (MGSVCS_G3_PROFILE)

    // CPU schedule: which global probe each slot holds (as the GPU state will after its update) and a round-robin pointer per box
    std::vector<int> slotG((size_t)total * 3, INT_MIN);
    std::vector<UINT> rr(boxes, 0u);
    std::vector<UINT> stamp(total, 0u);
    std::vector<UINT> list;
    list.reserve(total);
    auto spacing = [&](UINT b) { return (double)cb.s0 * pow((double)cb.mult, (double)b); };
    ID3D12Resource* spInNow = spB;
    ID3D12Resource* spOutNow = spA;
    // apply: the passes that run on the frame shown (round 3's contact pass and resolve, round 1's resolve) read its inputs; the
    // rest read the ray frame's (the same buffers unless a walk lags)
    auto bindAll = [&](ID3D12Resource* t8, ID3D12Resource* t9, ID3D12Resource* u5, ID3D12Resource* u6, bool apply = false,
                       ID3D12Resource* t11 = nullptr, ID3D12Resource* t12 = nullptr) {
        g_cl->SetComputeRootSignature(rs);
        g_cl->SetComputeRootConstantBufferView(0, cbUp->GetGPUVirtualAddress());
        g_cl->SetComputeRootShaderResourceView(2, tlas->GetGPUVirtualAddress());
        g_cl->SetComputeRootShaderResourceView(3, (apply ? posA : posB)->GetGPUVirtualAddress());
        g_cl->SetComputeRootShaderResourceView(4, (apply ? nrmA : nrmB)->GetGPUVirtualAddress());
        g_cl->SetComputeRootShaderResourceView(5, vb->GetGPUVirtualAddress());
        g_cl->SetComputeRootShaderResourceView(6, (apply ? adA : adB)->GetGPUVirtualAddress());
        g_cl->SetComputeRootShaderResourceView(7, lampsB->GetGPUVirtualAddress());
        g_cl->SetComputeRootShaderResourceView(8, tab->GetGPUVirtualAddress());
        g_cl->SetComputeRootShaderResourceView(9, listUp->GetGPUVirtualAddress());
        g_cl->SetComputeRootShaderResourceView(10, (t8 ? t8 : posB)->GetGPUVirtualAddress());
        g_cl->SetComputeRootShaderResourceView(11, (t9 ? t9 : posB)->GetGPUVirtualAddress());
        g_cl->SetComputeRootShaderResourceView(12, spInNow->GetGPUVirtualAddress());
        g_cl->SetComputeRootUnorderedAccessView(13, irr->GetGPUVirtualAddress());
        g_cl->SetComputeRootUnorderedAccessView(14, dist->GetGPUVirtualAddress());
        g_cl->SetComputeRootUnorderedAccessView(15, state->GetGPUVirtualAddress());
        g_cl->SetComputeRootUnorderedAccessView(16, rayOut->GetGPUVirtualAddress());
        g_cl->SetComputeRootUnorderedAccessView(17, surf->GetGPUVirtualAddress());
        g_cl->SetComputeRootUnorderedAccessView(18, (u5 ? u5 : dummyU)->GetGPUVirtualAddress());
        g_cl->SetComputeRootUnorderedAccessView(19, (u6 ? u6 : dummyU)->GetGPUVirtualAddress());
        g_cl->SetComputeRootUnorderedAccessView(20, fin->GetGPUVirtualAddress());
        g_cl->SetComputeRootUnorderedAccessView(21, stats->GetGPUVirtualAddress());
        g_cl->SetComputeRootUnorderedAccessView(22, spOutNow->GetGPUVirtualAddress());
        g_cl->SetComputeRootUnorderedAccessView(23, spScratch->GetGPUVirtualAddress());
        g_cl->SetComputeRootUnorderedAccessView(24, pMeta->GetGPUVirtualAddress());
        g_cl->SetComputeRootUnorderedAccessView(25, pData->GetGPUVirtualAddress());
        g_cl->SetComputeRootShaderResourceView(26, (t11 ? t11 : posB)->GetGPUVirtualAddress());
        g_cl->SetComputeRootShaderResourceView(27, (t12 ? t12 : posB)->GetGPUVirtualAddress());
        g_cl->SetComputeRootShaderResourceView(28, triAlbB->GetGPUVirtualAddress());
        g_cl->SetComputeRootUnorderedAccessView(29, gameOutB->GetGPUVirtualAddress());
    };
    auto dispatch = [&](int k, UINT gx, UINT gy, UINT mode = 0, UINT step = 0) {
        UINT c[4] = { mode, step, 0u, 0u };
        g_cl->SetPipelineState(pso[k]);
        g_cl->SetComputeRoot32BitConstants(1, 4, c, 0);
        if (gx > 0 && gy > 0)
        {
            g_cl->Dispatch(gx, gy, 1);
        }
        uavBarrierAll();
    };
    auto writeCb = [&]() {
        void* p = nullptr;
        CHECK(cbUp->Map(0, nullptr, &p));
        memcpy(p, &cb, sizeof(cb));
        cbUp->Unmap(0, nullptr);
    };
    const UINT gx = (W + 7) / 8, gy = (H + 7) / 8;

    // which winding DXR calls the front of the game's surfaces
    {
        cb.flags = flagsNow();
        writeCb();
        bindAll(nullptr, nullptr, nullptr, nullptr);
        dispatch(kClear, 1, 1);
        dispatch(kFront, (W / 4 + 7) / 8, (H / 4 + 7) / 8);
        barrier(stats, D3D12_RESOURCE_STATE_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_COPY_SOURCE);
        g_cl->CopyBufferRegion(rbStats, 0, stats, 0, 1024);
        barrier(stats, D3D12_RESOURCE_STATE_COPY_SOURCE, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
        submitWait();
        UINT* s = nullptr;
        rbStats->Map(0, nullptr, (void**)&s);
        const UINT fr = s[9], bk = s[10];
        rbStats->Unmap(0, nullptr);
        // the convention is the capture pipeline's (Fox's winding through the stream-out), the same in every snapshot measured
        // (shed, canyon, desert, dusk, cloudy: 94-100 % of the camera rays hit DXR's back): inverted unless enough rays say not
        if (front < 0)
        {
            front = (fr + bk >= 1000u && fr > bk) ? 0 : 1;
        }
        printf("front-face test: %u camera rays hit DXR's front, %u its back -> the game's front = DXR's %s\n", fr, bk,
            front == 1 ? "back (inverted)" : "front");
    }
    if (envi("MGSVCS_G3_DBGDEPTH", 0))
    {
        // debug: per pixel, how far in front of it the camera ray meets the ray scene -> dbgdepth_<tag>.bin (W x H float4)
        bindAll(nullptr, nullptr, nB[0], nB[1]);
        dispatch(kDbgDepth, gx, gy);
        barrier(nB[0], D3D12_RESOURCE_STATE_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_COPY_SOURCE);
        g_cl->CopyBufferRegion(rbFull, 0, nB[0], 0, pxBytes);
        barrier(nB[0], D3D12_RESOURCE_STATE_COPY_SOURCE, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
        submitWait();
        float* p = nullptr;
        rbFull->Map(0, nullptr, (void**)&p);
        std::vector<float> o((size_t)W * H * 4);
        for (UINT y = 0; y < H; ++y)
            memcpy(&o[(size_t)y * W * 4], p + (size_t)y * pitch * 4, (size_t)W * 16);
        rbFull->Unmap(0, nullptr);
        writeFile(folder + "/dbgdepth_" + tag + ".bin", o.data(), o.size() * 4);
        printf("DONE_RTGI3_OFFLINE (depth debug)\n");
        return 0;
    }

    double msSum[7] = {};
    UINT msN = 0;
    for (UINT frame = 1; frame <= nFrames; ++frame)
    {
        loadFrame(frame - 1);
        double cam[3];
        camOfFrame(cam);
        for (UINT b = 0; b < boxes; ++b)
        {
            const double s = spacing(b);
            const UINT n3[3] = { nx, ny, nz };
            for (int a = 0; a < 3; ++a)
            {
                cb.org[b][a] = (int)floor(cam[a] / s) - (int)(n3[a] / 2u);
            }
            cb.org[b][3] = 0;
        }
        // the list: probes new to their slot first, then the oldest, up to each box's share
        list.clear();
        UINT fresh = 0;
        for (UINT b = 0; b < boxes; ++b)
        {
            const UINT quota = (UINT)ceil(NP / (double)intervals[b < 6 ? b : 5]);
            UINT added = 0;
            auto expected = [&](UINT s, int* g) {
                const UINT sx = s % nx, t = s / nx, sz = t % nz, sy = t / nz;
                const int sl[3] = { (int)sx, (int)sy, (int)sz };
                const int n3[3] = { (int)nx, (int)ny, (int)nz };
                for (int a = 0; a < 3; ++a)
                {
                    int m = (sl[a] - cb.org[b][a]) % n3[a];
                    m = m < 0 ? m + n3[a] : m;
                    g[a] = cb.org[b][a] + m;
                }
            };
            for (UINT s = 0; s < NP; ++s)
            {
                int g[3];
                expected(s, g);
                const size_t p = (size_t)b * NP + s;
                if (slotG[p * 3] != g[0] || slotG[p * 3 + 1] != g[1] || slotG[p * 3 + 2] != g[2])
                {
                    list.push_back((UINT)p);
                    stamp[p] = frame;
                    slotG[p * 3] = g[0];
                    slotG[p * 3 + 1] = g[1];
                    slotG[p * 3 + 2] = g[2];
                    ++added;
                    ++fresh;
                }
            }
            for (UINT visited = 0; visited < NP && added < quota; ++visited)
            {
                const UINT s = rr[b];
                rr[b] = (rr[b] + 1u) % NP;
                const size_t p = (size_t)b * NP + s;
                if (stamp[p] == frame)
                {
                    continue;
                }
                list.push_back((UINT)p);
                stamp[p] = frame;
                ++added;
            }
        }
        cb.pass = frame;
        cb.listCount = (UINT)list.size();
        cb.flags = flagsNow();
        writeCb();
        {
            void* p = nullptr;
            CHECK(listUp->Map(0, nullptr, &p));
            memcpy(p, list.data(), list.size() * 4);
            listUp->Unmap(0, nullptr);
        }
        bindAll(nullptr, nullptr, nullptr, nullptr);
        g_cl->EndQuery(qh, D3D12_QUERY_TYPE_TIMESTAMP, 0);
        dispatch(kClear, 1, 1);
        dispatch(kSurfWrite, gx, gy);
        dispatch(kSurfResolve, (1u << 20) / 64u, 1);
        g_cl->EndQuery(qh, D3D12_QUERY_TYPE_TIMESTAMP, 1);
        dispatch(kTrace, cb.listCount, 1);
        g_cl->EndQuery(qh, D3D12_QUERY_TYPE_TIMESTAMP, 2);
        dispatch(kBlend, cb.listCount, 1);
        g_cl->EndQuery(qh, D3D12_QUERY_TYPE_TIMESTAMP, 3);
        if (cb.round == 2u)
        {
            // screen probes: place, adaptive, trace (into spA), share (spA -> spB); the resolve reads spB
            spInNow = spB;
            spOutNow = spA;
            bindAll(nullptr, nullptr, nullptr, nullptr);
            dispatch(kSpClear, (spSub + 4 + 63) / 64, 1);
            dispatch(kSpPlace, (spTilesX + 7) / 8, (spTilesY + 7) / 8);
            dispatch(kSpCover, (spSubX + 7) / 8, (spSubY + 7) / 8);
            dispatch(kSpTrace, 256, (spMax + 255) / 256);
            barrier(spA, D3D12_RESOURCE_STATE_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
            barrier(spB, D3D12_RESOURCE_STATE_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
            spInNow = spA;
            spOutNow = spB;
            barrier(spB, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
            bindAll(nullptr, nullptr, nullptr, nullptr);
            dispatch(kSpFilter, (spMax + 63) / 64, 1);
            barrier(spB, D3D12_RESOURCE_STATE_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
            barrier(spA, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
            spInNow = spB;   // read by the resolve
            spOutNow = spA;
        }
        if (r3)
        {
            // the surface probes: touched by the ray frame's pixels, traced (4 per group, all slots' worth: the count is the GPU's),
            // blended
            bindAll(nullptr, nullptr, nullptr, nullptr);
            dispatch(kPTouch, gx, gy);
            g_cl->EndQuery(qh, D3D12_QUERY_TYPE_TIMESTAMP, 8);
            dispatch(kPNorm, 256, kPCap / 64u / 256u);
            g_cl->EndQuery(qh, D3D12_QUERY_TYPE_TIMESTAMP, 9);
            dispatch(kPTrace, 256, kPCap / 4u / 256u);
            g_cl->EndQuery(qh, D3D12_QUERY_TYPE_TIMESTAMP, 10);
            dispatch(kPFilter, 256, kPCap / 64u / 256u);
            g_cl->EndQuery(qh, D3D12_QUERY_TYPE_TIMESTAMP, 11);
            dispatch(kPBlend, 256, kPCap / 64u / 256u);
        }
        g_cl->EndQuery(qh, D3D12_QUERY_TYPE_TIMESTAMP, 4);
        if (nearOn)
        {
            // round 3: the contact pass, on the frame shown; rounds 1-2: the per-pixel rays, on the ray frame
            bindAll(nullptr, nullptr, nA[0], nA[1], r3);
            dispatch(r3 ? (cWorld ? kContactW : kContact) : kNear, gx, gy);
            g_cl->EndQuery(qh, D3D12_QUERY_TYPE_TIMESTAMP, 12);
            barrier(nA[0], D3D12_RESOURCE_STATE_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
            barrier(nA[1], D3D12_RESOURCE_STATE_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
            // the per-pixel values smoothed (a-trous 1, 2): the screen-space slices are noisy, and the world-direction pass flickers
            // by the pixel (it reads the depth buffer at the nearest pixel): without this its canyon walk read 1.8 -> 6.3 % > 3 %
            if (cSmooth > 0)
            {
                bindAll(nA[0], nA[1], nB[0], nB[1], r3);
                dispatch(kNearFilter, gx, gy, r3 && cSmall ? 1 : 0, 1);
                barrier(nB[0], D3D12_RESOURCE_STATE_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
                barrier(nB[1], D3D12_RESOURCE_STATE_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
                barrier(nA[0], D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
                barrier(nA[1], D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
                bindAll(nB[0], nB[1], nA[0], nA[1], r3);
                dispatch(kNearFilter, gx, gy, r3 && cSmall ? 1 : 0, cSmooth > 1 ? 2 : 1);
                barrier(nA[0], D3D12_RESOURCE_STATE_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
                barrier(nA[1], D3D12_RESOURCE_STATE_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
                barrier(nB[0], D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
                barrier(nB[1], D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
            }
            g_cl->EndQuery(qh, D3D12_QUERY_TYPE_TIMESTAMP, 13);
            if (r3 && cGrid == 1)
            {
                // the local means on the 4 x 4 grid: nA (smoothed) -> nC
                bindAll(nA[0], nA[1], nC[0], nC[1], true);
                dispatch(kCMean, ((W + 3) / 4 + 7) / 8, ((H + 3) / 4 + 7) / 8);
                barrier(nC[0], D3D12_RESOURCE_STATE_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
                barrier(nC[1], D3D12_RESOURCE_STATE_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
            }
            else if (r3)
            {
                // the local means: nA (filtered) -> step 4 -> nB -> step 8 -> nC
                bindAll(nA[0], nA[1], nB[0], nB[1], true);
                dispatch(kNearFilter, gx, gy, cGrid == 2 ? 1 : 0, 4);
                barrier(nB[0], D3D12_RESOURCE_STATE_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
                barrier(nB[1], D3D12_RESOURCE_STATE_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
                bindAll(nB[0], nB[1], nC[0], nC[1], true);
                dispatch(kNearFilter, gx, gy, cGrid == 2 ? 1 : 0, 8);
                barrier(nC[0], D3D12_RESOURCE_STATE_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
                barrier(nC[1], D3D12_RESOURCE_STATE_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
                barrier(nB[0], D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
                barrier(nB[1], D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
            }
        }
        if (nearOn && lag && cb.round == 1u)
        {
            // round 1's near field is per screen pixel of the ray frame: into the frame shown, as rt_resolve would, before its
            // resolve reads the volume there (this frame's timings then include the CPU's part)
            for (int k = 0; k < 2; ++k)
            {
                barrier(nA[k], D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_COPY_SOURCE);
                g_cl->CopyBufferRegion(rbNear[k], 0, nA[k], 0, pxBytes);
                barrier(nA[k], D3D12_RESOURCE_STATE_COPY_SOURCE, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
            }
            submitWait();
            double hsum = 0.0;
            for (int k = 0; k < 2; ++k)
            {
                float* q = nullptr;
                rbNear[k]->Map(0, nullptr, (void**)&q);
                std::vector<float> v((size_t)W * H * 4, -1.0f);
                const float* Pr = (const float*)posData.data();
                for (UINT y = 0; y < H; ++y)
                    for (UINT x = 0; x < W; ++x)
                    {
                        const size_t i = (size_t)y * pitch + x, j = (size_t)y * W + x;
                        if (Pr[i * 4 + 3] > 0.0f)
                            for (int c = 0; c < 4; ++c)
                                v[j * 4 + c] = fmaxf(q[i * 4 + c], 0.0f);
                    }
                rbNear[k]->Unmap(0, nullptr);
                std::vector<float> va;
                hsum += reproject(v, 4, false, walkData(rayWi), walkData(applyWi), va);
                std::vector<float> back((size_t)pitch * H * 4, 0.0f);
                for (UINT y = 0; y < H; ++y)
                    for (UINT x = 0; x < W; ++x)
                    {
                        const size_t i = (size_t)y * pitch + x, j = (size_t)y * W + x;
                        for (int c = 0; c < 4; ++c)
                            back[i * 4 + c] = va[j * 4] < 0.0f ? (c == 3 ? 1.0f : 0.0f) : va[j * 4 + c];
                    }
                barrier(nA[k], D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_COPY_DEST);
                g_cl->CopyBufferRegion(nA[k], 0, upload(back.data(), pxBytes), 0, pxBytes);
                barrier(nA[k], D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
            }
            if (frame - 1 >= walkWarm)
            {
                holeRows.push_back(0.5 * hsum);
            }
        }
        g_cl->EndQuery(qh, D3D12_QUERY_TYPE_TIMESTAMP, 5);
        bindAll(nearOn ? nA[0] : nullptr, nearOn ? nA[1] : nullptr, nB[0], nB[1], cb.round != 2u, r3 && nearOn ? nC[0] : nullptr,
            r3 && nearOn ? nC[1] : nullptr);
        dispatch(r3 ? kResolve3 : (cb.round == 2u ? kResolve2 : kResolve), gx, gy);
        g_cl->EndQuery(qh, D3D12_QUERY_TYPE_TIMESTAMP, 6);
        g_cl->ResolveQueryData(qh, D3D12_QUERY_TYPE_TIMESTAMP, 0, 14, qrb, 0);
        if (cb.round == 2u)
        {
            if ((cb.flags & 8192u) != 0u)
            {
                // the pixels' GI into their surface cells, for the next pass's hits
                dispatch(kSurfGI, gx, gy);
                dispatch(kSurfGIResolve, (1u << 20) / 64u, 1);
            }
            // back to writable for the next frame
            barrier(spB, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
        }
        if (nearOn)
        {
            barrier(nA[0], D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
            barrier(nA[1], D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
            if (r3)
            {
                barrier(nC[0], D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
                barrier(nC[1], D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
            }
        }
        const bool save = pathMode || frame >= nFrames - 1;
        const bool last = frame == nFrames - 1 || (pathMode && frame == nFrames);
        if (save)
        {
            barrier(fin, D3D12_RESOURCE_STATE_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_COPY_SOURCE);
            g_cl->CopyBufferRegion(rbFin, 0, fin, 0, pxBytes);
            barrier(fin, D3D12_RESOURCE_STATE_COPY_SOURCE, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
            barrier(nB[0], D3D12_RESOURCE_STATE_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_COPY_SOURCE);
            g_cl->CopyBufferRegion(rbFull, 0, nB[0], 0, pxBytes);
            barrier(nB[0], D3D12_RESOURCE_STATE_COPY_SOURCE, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
            barrier(nB[1], D3D12_RESOURCE_STATE_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_COPY_SOURCE);
            g_cl->CopyBufferRegion(rbInfo, 0, nB[1], 0, pxBytes);
            barrier(nB[1], D3D12_RESOURCE_STATE_COPY_SOURCE, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
            barrier(stats, D3D12_RESOURCE_STATE_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_COPY_SOURCE);
            g_cl->CopyBufferRegion(rbStats, 0, stats, 0, 1024);
            barrier(stats, D3D12_RESOURCE_STATE_COPY_SOURCE, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
            if (gameOut)
            {
                barrier(gameOutB, D3D12_RESOURCE_STATE_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_COPY_SOURCE);
                g_cl->CopyBufferRegion(rbGame, 0, gameOutB, 0, pxBytes);
                barrier(gameOutB, D3D12_RESOURCE_STATE_COPY_SOURCE, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
            }
            barrier(spScratch, D3D12_RESOURCE_STATE_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_COPY_SOURCE);
            g_cl->CopyBufferRegion(rbSp, 0, spScratch, 0, ((UINT64)spSub + 8) * 4);
            barrier(spScratch, D3D12_RESOURCE_STATE_COPY_SOURCE, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
        }
        submitWait();
        double ms[6] = {};
        {
            UINT64* t = nullptr;
            qrb->Map(0, nullptr, (void**)&t);
            for (int k = 0; k < 6; ++k)
            {
                ms[k] = (double)(t[k + 1] - t[k]) * 1000.0 / (double)freq;
            }
            if (r3 && frame > 8)
            {
                const double f = 1000.0 / (double)freq;
                prof[0] += (t[8] - t[3]) * f;
                prof[1] += (t[9] - t[8]) * f;
                prof[2] += (t[10] - t[9]) * f;
                prof[3] += (t[11] - t[10]) * f;
                prof[4] += (t[4] - t[11]) * f;
                prof[5] += nearOn ? (t[12] - t[4]) * f : 0.0;
            }
            qrb->Unmap(0, nullptr);
        }
        if (frame > 8)
        {
            for (int k = 0; k < 6; ++k)
            {
                msSum[k] += ms[k];
                msSum[6] += ms[k];
            }
            ++msN;
        }
        if (save)
        {
            // crop the pitch away: W x H float4
            auto crop = [&](ID3D12Resource* r, const std::string& path) {
                float* p = nullptr;
                r->Map(0, nullptr, (void**)&p);
                std::vector<float> o((size_t)W * H * 4);
                for (UINT y = 0; y < H; ++y)
                {
                    memcpy(&o[(size_t)y * W * 4], p + (size_t)y * pitch * 4, (size_t)W * 16);
                }
                r->Unmap(0, nullptr);
                writeFile(path, o.data(), o.size() * 4);
            };
            char name[512];
            if (walk)
            {
                // the result where the boxes hold the point, Fox's own ambient for the rest (as the game's far fallback); round 2
                // resolves on the ray frame (its result is per screen pixel there, pushed into the frame shown below), rounds 1 and
                // 3 on the frame shown
                const bool onRay = cb.round == 2u;
                const std::vector<int>& srcv = onRay ? walkSrcRay : walkSrc;
                const float* p = nullptr;
                rbFin->Map(0, nullptr, (void**)&p);
                std::vector<float> E((size_t)W * H * 3, -1.0f);
                const float* P = (const float*)(onRay ? posData : posApply).data();
                for (UINT y = 0; y < H; ++y)
                    for (UINT x = 0; x < W; ++x)
                    {
                        const size_t i = (size_t)y * pitch + x, j = (size_t)y * W + x;
                        const int sp = srcv[j];
                        if (!(P[i * 4 + 3] > 0.0f) || sp < 0)
                            continue;
                        const float w = fminf(fmaxf(p[i * 4 + 3], 0.0f), 1.0f);
                        for (int c = 0; c < 3; ++c)
                            E[j * 3 + c] = w * p[i * 4 + c] + (1.0f - w) * fox[(size_t)sp * 3 + c];
                    }
                rbFin->Unmap(0, nullptr);
                if (onRay && lag && frame - 1 >= walkWarm)
                {
                    std::vector<float> Ea;
                    holeRows.push_back(reproject(E, 3, true, walkData(rayWi), walkData(applyWi), Ea));
                    E.swap(Ea);
                }
                if (frame - 1 >= walkWarm)
                {
                    walkFrame(frame - 1 - walkWarm, E);
                }
            }
            else
            {
                if (seq.empty())
                {
                    _snprintf_s(name, sizeof(name), _TRUNCATE, "%s/v3raw_%s_%s.bin", folder.c_str(), tag.c_str(), frame == nFrames - 1 ? "a" : "b");
                }
                else
                {
                    _snprintf_s(name, sizeof(name), _TRUNCATE, "%s/seq3_%s_%u.bin", folder.c_str(), tag.c_str(), frame - 1);
                }
                crop(rbFin, name);
                if (gameOut && seq.empty())
                {
                    // the packed ray output as the game's resolve would read it (pitch layout, as RTGI v2's ig_ files)
                    _snprintf_s(name, sizeof(name), _TRUNCATE, "%s/ig_%s_%s.bin", folder.c_str(), tag.c_str(), frame == nFrames - 1 ? "a" : "b");
                    void* gp = nullptr;
                    rbGame->Map(0, nullptr, &gp);
                    writeFile(name, gp, (size_t)pxBytes);
                    rbGame->Unmap(0, nullptr);
                }
            }
            if (last && !walk)
            {
                crop(rbFull, folder + "/v3full_" + tag + "_a.bin");
                crop(rbInfo, folder + "/v3info_" + tag + "_a.bin");
            }
            UINT* s = nullptr;
            rbStats->Map(0, nullptr, (void**)&s);
            if (last || frame == nFrames)
            {
                UINT* sq = nullptr;
                rbSp->Map(0, nullptr, (void**)&sq);
                const UINT spAdaptive = sq[0], spNone = sq[1 + spSub];
                rbSp->Unmap(0, nullptr);
                printf("frame %u: %u probes (%u new), %u rays (%.1f %% back faces), inside %u, moved %u, fast %u | surface cells touched "
                       "%u, made by rays %u, no slot %u | near %u px, no probe %u px | screen probes %u + %u adaptive, %u px without | surface "
                       "probes touched %u, made %u | ms: surface %.2f trace %.2f blend %.2f %s %.2f %s %.2f resolve %.2f\n",
                    frame, s[0], s[12], s[1], s[1] ? 100.0 * s[2] / s[1] : 0.0, s[3], s[4], s[5], s[6], s[7], s[8], s[11], s[13],
                    cb.round == 2u ? spBase : 0u, cb.round == 2u ? spAdaptive : 0u, cb.round == 2u ? spNone : 0u, r3 ? s[14] : 0u,
                    r3 ? s[15] : 0u, ms[0], ms[1], ms[2], r3 ? "surface probes" : "screen probes", ms[3], r3 ? "contact" : "near", ms[4],
                    ms[5]);
            }
            rbStats->Unmap(0, nullptr);
        }
    }
    if (walk)
    {
        walkFinish("v3");
    }
    if (msN > 0)
    {
        printf("GPU per frame (mean of %u): surface %.2f, probe trace %.2f, blend %.2f, %s %.2f, %s %.2f, resolve %.2f = %.2f ms\n", msN,
            msSum[0] / msN, msSum[1] / msN, msSum[2] / msN, r3 ? "surface probes" : "screen probes", msSum[3] / msN,
            r3 ? "contact" : "near", msSum[4] / msN, msSum[5] / msN, msSum[6] / msN);
    }
    if (r3 && msN > 0 && envi("MGSVCS_G3_PROFILE", 0))
    {
        printf("PROFILE round 3 (ms, mean of %u): touch %.2f, settle %.2f, trace %.2f, share %.2f, blend %.2f; contact pass %.2f "
               "(smoothing and means: the rest of 'contact')\n", msN, prof[0] / msN, prof[1] / msN, prof[2] / msN, prof[3] / msN,
            prof[4] / msN, prof[5] / msN);
    }
    printf("DONE_RTGI3_OFFLINE (v3)\n");
    return 0;
}
