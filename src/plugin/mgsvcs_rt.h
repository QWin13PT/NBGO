// Hardware ray tracing in game, step 1b (ADR-0042): interop test. A D3D12 device on the game's own adapter shares four textures
// and one fence with the game's D3D11 device; every frame the G-buffer triangles (streamed out of the voxelizer's re-issue, in
// its world - E frame) go into a BLAS, and inline ray queries trace sky visibility per half-res pixel. The result is only shown
// as a debug view over the final image (menu: Lighting model > Hardware ray tracing test); nothing in the lighting reads it.
//
// Frame flow (Fox records on deferred contexts and submits later):
//   recording, frame N   G-buffer draws stream their triangles into SO slot s = N % 3 (rt_stream_draw, inside vx_after_draw);
//                        at Fox's ambient upsample rt_prep writes slot s's pixel inputs and hands over slot (s + 1) % 3, which
//                        holds frame N - 2: by now all of its command lists have been submitted (same rule as the snapshots).
//   immediate context    at the next ExecuteCommandList (rt_after_execute): pack the slot's triangles into the shared
//                        texture, copy its inputs, Signal; the D3D12 queue Waits, copies, builds BLAS + TLAS, traces, Signals;
//                        the D3D11 queue Waits for that before anything else runs (GPU-side wait, the CPU never blocks).
//   final blit           rt_view_draw draws the last result over the image. It lags the camera by about two frames.
// Only header-safe code: included once from mgsvcs_core.cpp after mgsvcs_snapshot.h (uses snap_so_gs, the stream-out GS).
#pragma once
#include <d3d12.h>
#include <dxgi1_6.h>

static const UINT kRtMaxVerts = 2u << 20;               // 2M vertices = 699k triangles per frame (the test scenes: ~350k)
static const UINT kRtSoBytes = kRtMaxVerts * 16u;
static const UINT kRtGeomW = 4096u;
static const UINT kRtGeomH = kRtMaxVerts / kRtGeomW;
static const int kRtSlots = 3;

// ---- D3D11 side ----
static ID3D11Buffer* g_rtSo[kRtSlots];
static ID3D11ShaderResourceView* g_rtSoSrv[kRtSlots];
static volatile LONG g_rtSoUsed[kRtSlots];
static volatile LONG g_rtSoHole[kRtSlots];             // lowest offset of a draw skipped for lack of room
static int g_rtSlotRecorded[kRtSlots];
static float g_rtSlotE[kRtSlots][3];                   // origin of the slot's triangles (from the voxelizer camera)
static volatile int g_rtSlotEValid[kRtSlots];
static volatile LONG g_rtSlot = 0;
static ID3D11Texture2D* g_rtIn[kRtSlots][3];           // per slot: positions, normals, radiance (half res, private)
static ID3D11UnorderedAccessView* g_rtInUav[kRtSlots][3];
static volatile LONG g_rtPrepSlot = -1;                 // the slot this frame's prep wrote (the combine adds its radiance)
static ID3D11ComputeShader* g_rtRadCs = NULL;
static ID3D11Texture2D* g_rtRad11 = NULL;               // shared radiance (bounce light)
static ID3D12Resource* g_rtRad12 = NULL;
static ID3D12Resource* g_rtRadBuf = NULL;
// lamp shadows: the lamp memory copied for the ray pass, and the ray pass's lamp result (slots + visibility per pixel)
static ID3D11Texture2D* g_rtLamps11 = NULL;             // shared, 768 x 1 (128 lamps x 6 float4)
static ID3D11UnorderedAccessView* g_rtLampsUav = NULL;
static ID3D12Resource* g_rtLamps12 = NULL;
static ID3D12Resource* g_rtLampsBuf = NULL;
static ID3D11ShaderResourceView* g_rtLtTypedSrv = NULL; // float4 view of the lamp memory (for the pack pass)
static ID3D11Texture2D* g_rtOutL11[2] = { NULL, NULL }; // shared lamp result, alternating (R32G32B32A32_UINT, xy used)
static ID3D12Resource* g_rtOutL12[2] = { NULL, NULL };
static ID3D12Resource* g_rtOutLBuf = NULL;
static ID3D12Resource* g_rtOutBufB = NULL;              // denoiser ping-pong partners
static ID3D12Resource* g_rtOutLBufB = NULL;
// ADR-0044 B1 light memory (rt_vis_cs.hlsl u2): world-space hash grid of the light leaving surfaces seen recently, read by rays
// that land off screen. Created zeroed (= empty), kept for the whole session, promoted to UAV implicitly (a buffer).
static ID3D12Resource* g_rtCache = NULL;
static const UINT kRtCacheCap = 1u << 20;   // entries x 16 bytes; rt_vis_cs.hlsl kCacheCap
static ID3D12RootSignature* g_rtDnRs = NULL;            // rt_denoise_cs.cso
static ID3D12PipelineState* g_rtDnPso = NULL;
static ID3D11Texture2D* g_rtShowL11 = NULL;             // private copy the lamp pass reads
static ID3D11ShaderResourceView* g_rtShowLSrv = NULL;
static ID3D11Buffer* g_rtLampCb = NULL;                 // lamp PS b13
static ID3D11Buffer* g_rtLampOffCb = NULL;
static int g_rtLampsOk = 0;                             // the lamp memory went into this pass
static __declspec(thread) ID3D11Buffer* t_rtLampOldCb = NULL;
static __declspec(thread) ID3D11ShaderResourceView* t_rtLampOldSrv[3] = { NULL, NULL, NULL };
static __declspec(thread) int t_rtLampBound = 0;
static ID3D11ComputeShader* g_rtPrepCs = NULL;
static ID3D11ComputeShader* g_rtPackCs = NULL;
static ID3D11VertexShader* g_rtViewVs = NULL;
static ID3D11PixelShader* g_rtViewPs = NULL;
static ID3D11Buffer* g_rtSizeCb = NULL;
static ID3D11Buffer* g_rtPackCb = NULL;
static ID3D11Buffer* g_rtViewCb = NULL;
static ID3D11RasterizerState* g_rtViewRs = NULL;
static ID3D11BlendState* g_rtViewBlend = NULL;
static ID3D11DepthStencilState* g_rtViewDss = NULL;
static ID3D11Texture2D* g_rtGeom11 = NULL;             // shared textures, opened from the D3D12 resources
static ID3D11Texture2D* g_rtPos11 = NULL;
static ID3D11Texture2D* g_rtNrm11 = NULL;
static ID3D11Texture2D* g_rtOut11[2] = { NULL, NULL };   // ray pass output, alternating
static ID3D11Texture2D* g_rtShow11 = NULL;               // private copy the debug view reads
static ID3D11Texture2D* g_rtShowPos11 = NULL;            // the shown pass's pixel positions (for the resolve's match)
static ID3D11ShaderResourceView* g_rtShowPosSrv = NULL;
static float g_rtShowE[4];                               // origin of the shown pass, w = 1 when known
static float g_rtPassE[2][4];                            // origin per output buffer
static float g_rtKickE[4];                               // origin of the slot just handed over (copied at the hand-over)
static ID3D11ComputeShader* g_rtResolveCs = NULL;
static ID3D11Texture2D* g_rtResTex[2] = { NULL, NULL };
static ID3D11UnorderedAccessView* g_rtResUav[2] = { NULL, NULL };
// Hole fill from the nearest rays (S3 follow-up, [lighting] rt_fill_nearest): the fill pyramid, half res with all its mips;
// mip 0 written by the resolve (u2), the rest by rt_fill_pyr_cs.hlsl, read by the FILL_PYRAMID blur. NULL = not available.
static const int kRtPyrMax = 12;
static ID3D11Texture2D* g_rtPyrTex = NULL;
static ID3D11ShaderResourceView* g_rtPyrSrvAll = NULL;
static ID3D11ShaderResourceView* g_rtPyrSrv[kRtPyrMax] = {};
static ID3D11UnorderedAccessView* g_rtPyrUav[kRtPyrMax] = {};
static ID3D11ComputeShader* g_rtPyrCs = NULL;
static int g_rtPyrWritten = 0;   // this frame's resolve wrote mip 0
static ID3D11Buffer* g_rtResolveCb = NULL;
static ID3D11Texture2D* g_rtResStage = NULL;            // staging copy of the resolve output (ambient factor statistics)
static int g_rtResStageFull = 0;
static void* g_rtFoxAmbRes[4] = {};                     // Fox's light buffers seen at the resolve, and their SRVs
static ID3D11ShaderResourceView* g_rtFoxAmbSrv[4] = {};
static UINT g_rtFoxAmbNext = 0;
// ADR-0044 B1 fix: Fox's ambient before our ambient pass and our change to it, half res (rt_rad_cs.hlsl AMB_CAP), so the bounce
// reads each surface's light without our change (no feedback toward black in dark places)
static ID3D11ComputeShader* g_rtAmbCapCs = NULL;
static ID3D11Buffer* g_rtAmbCapCb = NULL;
static ID3D11Texture2D* g_rtAmbCapTex[2] = { NULL, NULL };            // [0] before, [1] before - after
static ID3D11UnorderedAccessView* g_rtAmbCapUav[2] = { NULL, NULL };
static ID3D11ShaderResourceView* g_rtAmbCapSrv[2] = { NULL, NULL };
static volatile DWORD g_rtAmbCapTick = 0;                             // last time [1] was written (phase 1)
// diagnostics (the RT log line): bounce captures made / used by the radiance since the last line
static volatile LONG g_rtAmbCapRuns = 0;
static volatile LONG g_rtRadWith = 0;
static volatile LONG g_rtRadWithout = 0;
static ID3D11Buffer* g_rtStateBuf = NULL;               // rt_prep_cs u2: last frame's camera rows (sun direction)
static ID3D11UnorderedAccessView* g_rtStateUav = NULL;
static ID3D11Buffer* g_rtDrawCb[6] = { NULL, NULL, NULL, NULL, NULL, NULL };   // rt_so_gs b13: x = 1 one-sided static, 2 two-sided,
                                                                          // 3 skinned, [4] 1.25 Fox's terrain (one-sided static; relief
                                                                          // lift lids), [5] 3.5 skinned two-sided (bone-weighted leaf
                                                                          // cards; 2026-10-21: a skinned draw's sidedness is kept)
static ID3D11Buffer* g_rtSunCb = NULL;                  // sun PS b13 (ray sun shadows on)
static ID3D11Buffer* g_rtSunOffCb = NULL;               // sun PS b13 (off: zeros)
static std::unordered_map<void*, ID3D11GeometryShader*>* g_rtGsMap = NULL;
static SRWLOCK g_rtGsLock = SRWLOCK_INIT;
static __declspec(thread) ID3D11Buffer* t_rtSunOldCb = NULL;
static __declspec(thread) ID3D11ShaderResourceView* t_rtSunOldSrv[2] = { NULL, NULL };
static __declspec(thread) int t_rtSunBound = 0;
static __declspec(thread) ID3D11ShaderResourceView* t_rtSunOldT11 = NULL;
static __declspec(thread) ID3D11ShaderResourceView* t_rtSunOldT16 = NULL;   // ADR-0044 B2: the clouds' shadow map slot
static __declspec(thread) ID3D11Buffer* t_rtSunOldB11 = NULL;              // ADR-0056 S1: the cached far sun map (b11 / t18)
static __declspec(thread) ID3D11ShaderResourceView* t_rtSunOldT18 = NULL;
static ID3D11UnorderedAccessView* g_rtGeomUav = NULL;
static ID3D11ShaderResourceView* g_rtOutSrv = NULL;
// RT stage R1 (ray-traced reflections): the resolve (rt_refl_cs.hlsl), its output (half res, the combine's t23) and the light
// pass's mark of the reflective pixels (rt_rad_cs.hlsl b12)
static ID3D11ComputeShader* g_rtReflCs = NULL;
static ID3D11Buffer* g_rtReflCb = NULL;
static ID3D11Buffer* g_rtReflMarkCb = NULL;
static ID3D11Texture2D* g_rtReflTex = NULL;
static ID3D11UnorderedAccessView* g_rtReflUav = NULL;
static ID3D11ShaderResourceView* g_rtReflSrv = NULL;
static UINT g_rtReflW = 0;
static UINT g_rtReflH = 0;
static int g_rtReflFailed = 0;
static volatile LONG g_rtReflRuns = 0;
static ID3D11Fence* g_rtFence11 = NULL;
static UINT g_rtFw = 0;
static UINT g_rtFh = 0;
static UINT g_rtHw = 0;
static UINT g_rtHh = 0;
static UINT g_rtPitch = 0;                              // half-res width rounded up to 32 texels (256-byte rows at 8 bytes)
static volatile LONG g_rtWantW = 0;
static volatile LONG g_rtWantH = 0;
static volatile LONG g_rtReady = 0;
static volatile LONG g_rtKickSlot = -1;
static volatile LONG g_rtKickBytes = 0;
static volatile LONG g_rtHaveOut = 0;

// ---- D3D12 side ----
typedef HRESULT(WINAPI* RtCreateDeviceFn)(IUnknown*, D3D_FEATURE_LEVEL, REFIID, void**);
typedef HRESULT(WINAPI* RtSerializeRsFn)(const D3D12_ROOT_SIGNATURE_DESC*, D3D_ROOT_SIGNATURE_VERSION, ID3DBlob**, ID3DBlob**);
typedef HRESULT(WINAPI* RtCreateFactoryFn)(UINT, REFIID, void**);
static ID3D12Device5* g_rt12 = NULL;
static ID3D12CommandQueue* g_rtQueue = NULL;
static ID3D12CommandAllocator* g_rtAlloc[kRtSlots];
static UINT64 g_rtAllocFence[kRtSlots];
static ID3D12GraphicsCommandList4* g_rtCl = NULL;
static ID3D12Fence* g_rtFence12 = NULL;
static UINT64 g_rtFenceVal = 0;
static ID3D12Resource* g_rtGeom12 = NULL;
static ID3D12Resource* g_rtPos12 = NULL;
static ID3D12Resource* g_rtNrm12 = NULL;
static ID3D12Resource* g_rtOut12[2] = { NULL, NULL };
static UINT64 g_rtLastOut = 0;                            // fence value of the newest submitted ray pass
static ID3D12Resource* g_rtVb = NULL;
static ID3D12Resource* g_rtPosBuf = NULL;
static ID3D12Resource* g_rtNrmBuf = NULL;
static ID3D12Resource* g_rtOutBuf = NULL;
static ID3D12Resource* g_rtBlas = NULL;
static ID3D12Resource* g_rtBlasScratch = NULL;
static ID3D12Resource* g_rtTlas = NULL;
static ID3D12Resource* g_rtTlasScratch = NULL;
static ID3D12Resource* g_rtInst = NULL;                 // unused since the persistent world (instance ring below)
// persistent ray world (rt_world_cs.hlsl)
static const UINT kRtTabCap = 1u << 20;                  // triangle slots (1M): 48 MB vertices + 16 MB keys
static ID3D12Resource* g_rtTabV = NULL;
static ID3D12Resource* g_rtTabM = NULL;
static ID3D12Resource* g_rtTabBlas = NULL;
static ID3D12Resource* g_rtTabScratch = NULL;
static ID3D12RootSignature* g_rtWRs = NULL;
static ID3D12PipelineState* g_rtWPso = NULL;
static ID3D12Resource* g_rtInstRing[kRtSlots];          // 2 instance descs per allocator slot (rewritten every pass)
static UINT g_rtWorldPass = 1;
static float g_rtE0[3];
static int g_rtE0Valid = 0;
static int g_rtTabBuilt = 0;
static UINT g_rtTabAge = 0;                             // passes since the world BLAS was rebuilt
// same-frame tracing (step 1e): which command lists hold the ray inputs (PREP) and the shadow consumers (LIGHT)
static const LONG kRtPrep = 1;
static const LONG kRtLight = 2;
struct RtCtxFlags
{
    void* key;
    LONG flags;
};
static RtCtxFlags g_rtCtxFlags[32];
static RtCtxFlags g_rtListFlags[64];
static UINT g_rtListNext = 0;
static SRWLOCK g_rtFlagLock = SRWLOCK_INIT;
static volatile LONG g_rtSameState = 0;                 // 0 not seen yet, 1 working, 2 impossible (inputs + shadows in one list)
static volatile LONG g_rtSameSlot = -1;                 // the slot this frame's prep wrote, kicked when its list has run
static int g_rtSamePending = 0;                         // a same-frame pass was submitted; its result is taken before the shadows
static int g_rtSameOutIdx = 0;
static void rt_mark(ID3D11DeviceContext* ctx, LONG f);
static void rt_amb_stats(ID3D11DeviceContext* ctx);
static ID3D12QueryHeap* g_rtQh = NULL;
static ID3D12Resource* g_rtQrb[kRtSlots];
static ID3D12RootSignature* g_rtRs = NULL;
static ID3D12PipelineState* g_rtPso = NULL;
static UINT64 g_rtTsFreq = 1;
static UINT g_rtSlotTris[kRtSlots];
static UINT g_rtKickN = 0;
static UINT g_rtSkipped = 0;
static float g_rtMs[3];                                  // copy, BLAS + TLAS, rays (GPU ms, D3D12 queue)

static void rt_fail(const char* why)
{
    char line[300];
    g_rtFailed = 1;
    sprintf_s(g_rtStatus, sizeof(g_rtStatus), "failed: %s", why);
    sprintf_s(line, sizeof(line), "mgsvcs_core: RT test failed: %s", why);
    log_core(line);
}

static ID3D12Resource* rt_buf12(UINT64 size, D3D12_HEAP_TYPE heap, D3D12_RESOURCE_STATES state, D3D12_RESOURCE_FLAGS flags)
{
    D3D12_HEAP_PROPERTIES hp = {};
    hp.Type = heap;
    D3D12_RESOURCE_DESC rd = {};
    rd.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
    rd.Width = size;
    rd.Height = 1;
    rd.DepthOrArraySize = 1;
    rd.MipLevels = 1;
    rd.SampleDesc.Count = 1;
    rd.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
    rd.Flags = flags;
    ID3D12Resource* r = NULL;
    if (FAILED(g_rt12->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &rd, state, NULL, IID_PPV_ARGS(&r))))
    {
        return NULL;
    }
    return r;
}

// A texture both devices see (RGBA32F). First try: made by D3D12 on a shared heap, opened by D3D11. If the game's device
// refuses that, the other direction: made by D3D11 with an NT shared handle, opened by D3D12. Every failing call is logged.
static ID3D12Resource* rt_shared_tex(ID3D11Device5* d5, UINT w, UINT h, D3D12_RESOURCE_FLAGS flags, ID3D11Texture2D** out11,
    DXGI_FORMAT fmt = DXGI_FORMAT_R32G32B32A32_FLOAT)
{
    char line[300];
    D3D12_HEAP_PROPERTIES hp = {};
    hp.Type = D3D12_HEAP_TYPE_DEFAULT;
    D3D12_RESOURCE_DESC rd = {};
    rd.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
    rd.Width = w;
    rd.Height = h;
    rd.DepthOrArraySize = 1;
    rd.MipLevels = 1;
    rd.Format = fmt;
    rd.SampleDesc.Count = 1;
    rd.Layout = D3D12_TEXTURE_LAYOUT_UNKNOWN;
    rd.Flags = flags;
    ID3D12Resource* r = NULL;
    HANDLE h12 = NULL;
    *out11 = NULL;
    HRESULT hc = g_rt12->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_SHARED, &rd, D3D12_RESOURCE_STATE_COMMON, NULL,
        IID_PPV_ARGS(&r));
    HRESULT hh = E_FAIL;
    HRESULT ho = E_FAIL;
    if (SUCCEEDED(hc))
    {
        hh = g_rt12->CreateSharedHandle(r, NULL, GENERIC_ALL, NULL, &h12);
        if (SUCCEEDED(hh))
        {
            ho = d5->OpenSharedResource1(h12, __uuidof(ID3D11Texture2D), reinterpret_cast<void**>(out11));
            CloseHandle(h12);
        }
    }
    if (SUCCEEDED(ho) && *out11 != NULL)
    {
        return r;
    }
    gi_release((IUnknown**)&r);
    *out11 = NULL;
    // D3D11 -> D3D12
    D3D11_TEXTURE2D_DESC td = {};
    td.Width = w;
    td.Height = h;
    td.MipLevels = 1;
    td.ArraySize = 1;
    td.Format = fmt;
    td.SampleDesc.Count = 1;
    td.Usage = D3D11_USAGE_DEFAULT;
    td.BindFlags = D3D11_BIND_SHADER_RESOURCE |
        ((flags & D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS) ? D3D11_BIND_UNORDERED_ACCESS : 0);
    td.MiscFlags = D3D11_RESOURCE_MISC_SHARED | D3D11_RESOURCE_MISC_SHARED_NTHANDLE;
    ID3D11Texture2D* t = NULL;
    IDXGIResource1* dr = NULL;
    HANDLE h11 = NULL;
    HRESULT h2c = d5->CreateTexture2D(&td, NULL, &t);
    HRESULT h2h = E_FAIL;
    HRESULT h2o = E_FAIL;
    if (SUCCEEDED(h2c) && SUCCEEDED(t->QueryInterface(__uuidof(IDXGIResource1), reinterpret_cast<void**>(&dr))))
    {
        h2h = dr->CreateSharedHandle(NULL, DXGI_SHARED_RESOURCE_READ | DXGI_SHARED_RESOURCE_WRITE, NULL, &h11);
        if (SUCCEEDED(h2h))
        {
            h2o = g_rt12->OpenSharedHandle(h11, IID_PPV_ARGS(&r));
            CloseHandle(h11);
        }
        dr->Release();
    }
    sprintf_s(line, sizeof(line), "mgsvcs_core: RT test shared %ux%u: D3D12->D3D11 create %08lx handle %08lx open %08lx; "
        "D3D11->D3D12 create %08lx handle %08lx open %08lx", w, h, (unsigned long)hc, (unsigned long)hh, (unsigned long)ho,
        (unsigned long)h2c, (unsigned long)h2h, (unsigned long)h2o);
    log_core(line);
    if (SUCCEEDED(h2o) && r != NULL)
    {
        *out11 = t;
        return r;
    }
    gi_release((IUnknown**)&t);
    gi_release((IUnknown**)&r);
    return NULL;
}

static ID3D11Texture2D* rt_tex11(ID3D11Device* dev, UINT w, UINT h, UINT bind, DXGI_FORMAT fmt = DXGI_FORMAT_R32G32B32A32_FLOAT)
{
    D3D11_TEXTURE2D_DESC td = {};
    td.Width = w;
    td.Height = h;
    td.MipLevels = 1;
    td.ArraySize = 1;
    td.Format = fmt;
    td.SampleDesc.Count = 1;
    td.Usage = D3D11_USAGE_DEFAULT;
    td.BindFlags = bind;
    ID3D11Texture2D* t = NULL;
    if (FAILED(dev->CreateTexture2D(&td, NULL, &t)))
    {
        return NULL;
    }
    return t;
}

static ID3D11Buffer* rt_cb11(ID3D11Device* dev, UINT bytes)
{
    D3D11_BUFFER_DESC bd = {};
    bd.ByteWidth = bytes;
    bd.Usage = D3D11_USAGE_DEFAULT;
    bd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    ID3D11Buffer* b = NULL;
    if (FAILED(dev->CreateBuffer(&bd, NULL, &b)))
    {
        return NULL;
    }
    return b;
}

static int rt_read_binary(const char* path, std::vector<char>* out)
{
    HANDLE h = CreateFileA(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE)
    {
        return 0;
    }
    DWORD size = GetFileSize(h, NULL);
    DWORD got = 0;
    int ok = size != INVALID_FILE_SIZE && size > 0 && size < (8u << 20);
    if (ok)
    {
        out->resize(size);
        ok = ReadFile(h, out->data(), size, &got, NULL) && got == size;
    }
    CloseHandle(h);
    return ok;
}

static void* rt_compile11(ID3D11Device* dev, const char* file, const char* target, const char* macro)
{
    D3D_SHADER_MACRO m[2] = { { macro, "1" }, { NULL, NULL } };
    ID3DBlob* blob = NULL;
    void* out = NULL;
    if (cs_compile(dev, file, target, macro != NULL ? m : NULL, &blob) && blob != NULL)
    {
        HRESULT hr = E_FAIL;
        if (target[0] == 'c')
        {
            hr = dev->CreateComputeShader(blob->GetBufferPointer(), blob->GetBufferSize(), NULL, (ID3D11ComputeShader**)&out);
        }
        else if (target[0] == 'v')
        {
            hr = dev->CreateVertexShader(blob->GetBufferPointer(), blob->GetBufferSize(), NULL, (ID3D11VertexShader**)&out);
        }
        else
        {
            hr = dev->CreatePixelShader(blob->GetBufferPointer(), blob->GetBufferSize(), NULL, (ID3D11PixelShader**)&out);
        }
        if (FAILED(hr))
        {
            out = NULL;
        }
    }
    if (blob != NULL)
    {
        blob->Release();
    }
    return out;
}

// Everything, once, on the immediate context's thread (a single hitch when the test is switched on). Sizes come from the
// first rt_prep call (Fox's full-res depth).
#include "mgsvcs_rt_water.h"   // water session hook (ADR-0037 amendment 35): rays from the sea / river surface (t7 of the ray pass)
#include "mgsvcs_rtgi2.h"      // RTGI v2 hook (ADR-0042 RT stage, 2026-10-20): screen probes + light memory v2 + contact rays
#include "mgsvcs_rtgi3.h"      // RTGI v3 hook (ADR-0058 V3-2, 2026-10-22, NOW TESTING, off): round 3 in v2's place while on
#include "mgsvcs_rt_lift.h"    // relief lift hook (2026-10-20): ray origins above Fox's flat ground under 3D ground relief
#include "mgsvcs_rt_terrain.h" // terrain heightfield hook (2026-10-21): off-screen casters and reflections (t8 of the ray pass)
static UINT rt_sun_rays_const(void);
#include "mgsvcs_rt_sunhist.h" // steady far shadows hook (2026-10-21): the far sun shadows kept over a few passes
#include "mgsvcs_rt_s1.h"      // cached far sun map hook (ADR-0056 S1, 2026-10-22): the far shadows from a world map

// rt_vis_cs g_sunRays: bits 0..7 rays per pixel, bits 8..19 the distance (m) they start at. The archived ray sun shadows
// (g_rtSun) trace at every distance; R2a (g_rtSunFar) only from g_rtSunFarStart, where Fox's maps begin to fade out.
static UINT rt_sun_rays_const(void)
{
    if (!g_rtSun && !g_rtSunFar)
    {
        return 0u;
    }
    UINT rays = g_rtSunRays < 1 ? 1u : (g_rtSunRays > 255 ? 255u : (UINT)g_rtSunRays);
    UINT from = g_rtSun ? 0u : (UINT)(g_rtSunFarStart + 0.5f);
    from = from > 4095u ? 4095u : from;
    // R2a far only: the sun rays' own leaf share ([lighting] rt_sun_far_leaf, bits 20..27) with steady samples (bit 28);
    // 1 = solid cards and the per-frame samples, as before 2026-10-21
    UINT own = 0u;
    if (!g_rtSun && g_rtSunFarLeaf < 0.999f)
    {
        const float lf = g_rtSunFarLeaf < 0.0f ? 0.0f : g_rtSunFarLeaf;
        own = 0x10000000u | ((UINT)(lf * 255.0f + 0.5f) << 20);
    }
    // R2a far only (2026-10-21, [lighting] rt_sun_far_skinned): bone-weighted draws (flag 3 / 3.5: Fox's trees and props, not
    // only characters) cast these rays too (bit 29); the near and lamp rays still skip them
    if (!g_rtSun && g_rtSunFarSkinned)
    {
        own |= 0x20000000u;
    }
    // ... and each leaf card blocks them or not by where it is, the same every pass (bit 30, [lighting] rt_sun_far_leaf_fixed)
    if (!g_rtSun && g_rtSunFarLeafFixed)
    {
        own |= 0x40000000u;
    }
    // ... and terrain casters are left to the terrain sun visibility while it is in the sun light (ADR-0056 T1, bit 31): the
    // terrain triangles and the heightfield march skipped, so no terrain shadow is counted twice
    if (!g_rtSun && sunvis_terrain_live())
    {
        own |= 0x80000000u;
    }
    return rays | (from << 8) | own;
}

static int rt_init(ID3D11DeviceContext* ctx)
{
    char line[320];
    ID3D11Device* dev = NULL;
    ID3D11Device5* d5 = NULL;
    IDXGIDevice* dxgiDev = NULL;
    IDXGIAdapter* ad11 = NULL;
    IDXGIFactory4* fac = NULL;
    IDXGIAdapter1* ad = NULL;
    DXGI_ADAPTER_DESC desc = {};
    int ok = 0;
    g_rtFw = (UINT)g_rtWantW;
    g_rtFh = (UINT)g_rtWantH;
    g_rtHw = (g_rtFw + 1) / 2;
    g_rtHh = (g_rtFh + 1) / 2;
    g_rtPitch = (g_rtHw + 31) & ~31u;
    ctx->GetDevice(&dev);
    HMODULE m12 = LoadLibraryA("d3d12.dll");
    HMODULE mdx = LoadLibraryA("dxgi.dll");
    RtCreateDeviceFn createDev = m12 != NULL ? (RtCreateDeviceFn)GetProcAddress(m12, "D3D12CreateDevice") : NULL;
    RtSerializeRsFn serializeRs = m12 != NULL ? (RtSerializeRsFn)GetProcAddress(m12, "D3D12SerializeRootSignature") : NULL;
    RtCreateFactoryFn createFac = mdx != NULL ? (RtCreateFactoryFn)GetProcAddress(mdx, "CreateDXGIFactory2") : NULL;
    do
    {
        if (dev == NULL || createDev == NULL || serializeRs == NULL || createFac == NULL)
        {
            rt_fail("d3d12.dll / dxgi.dll not available");
            break;
        }
        if (FAILED(dev->QueryInterface(__uuidof(ID3D11Device5), reinterpret_cast<void**>(&d5))) || d5 == NULL)
        {
            rt_fail("the game's device has no ID3D11Device5 (shared fences)");
            break;
        }
        // the D3D12 device must sit on the adapter the game renders with (laptops: the RTX, not the integrated GPU)
        if (FAILED(dev->QueryInterface(__uuidof(IDXGIDevice), reinterpret_cast<void**>(&dxgiDev))) ||
            FAILED(dxgiDev->GetAdapter(&ad11)) || FAILED(ad11->GetDesc(&desc)) ||
            FAILED(createFac(0, __uuidof(IDXGIFactory4), reinterpret_cast<void**>(&fac))) ||
            FAILED(fac->EnumAdapterByLuid(desc.AdapterLuid, __uuidof(IDXGIAdapter1), reinterpret_cast<void**>(&ad))))
        {
            rt_fail("could not find the game's adapter");
            break;
        }
        if (FAILED(createDev(ad, D3D_FEATURE_LEVEL_11_0, __uuidof(ID3D12Device5), reinterpret_cast<void**>(&g_rt12))))
        {
            rt_fail("D3D12 device creation failed on the game's adapter");
            break;
        }
        D3D12_FEATURE_DATA_D3D12_OPTIONS5 o5 = {};
        g_rt12->CheckFeatureSupport(D3D12_FEATURE_D3D12_OPTIONS5, &o5, sizeof(o5));
        sprintf_s(line, sizeof(line), "mgsvcs_core: RT test: D3D12 device on %ls, raytracing tier %d, %ux%u -> %ux%u",
            desc.Description, (int)o5.RaytracingTier, g_rtFw, g_rtFh, g_rtHw, g_rtHh);
        log_core(line);
        if (o5.RaytracingTier < D3D12_RAYTRACING_TIER_1_1)
        {
            rt_fail("the game's GPU has no DXR 1.1 (inline ray queries)");
            break;
        }
        D3D12_COMMAND_QUEUE_DESC qd = {};
        qd.Type = D3D12_COMMAND_LIST_TYPE_DIRECT;
        if (FAILED(g_rt12->CreateCommandQueue(&qd, IID_PPV_ARGS(&g_rtQueue))))
        {
            rt_fail("command queue");
            break;
        }
        int allocOk = 1;
        for (int i = 0; i < kRtSlots; ++i)
        {
            allocOk = allocOk && SUCCEEDED(g_rt12->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT,
                IID_PPV_ARGS(&g_rtAlloc[i])));
            g_rtQrb[i] = allocOk ? rt_buf12(4 * 8, D3D12_HEAP_TYPE_READBACK, D3D12_RESOURCE_STATE_COPY_DEST,
                D3D12_RESOURCE_FLAG_NONE) : NULL;
            allocOk = allocOk && g_rtQrb[i] != NULL;
        }
        if (!allocOk || FAILED(g_rt12->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, g_rtAlloc[0], NULL,
                IID_PPV_ARGS(&g_rtCl))) || FAILED(g_rtCl->Close()))
        {
            rt_fail("command allocators / list");
            break;
        }
        g_rtQueue->GetTimestampFrequency(&g_rtTsFreq);
        D3D12_QUERY_HEAP_DESC qhd = {};
        qhd.Type = D3D12_QUERY_HEAP_TYPE_TIMESTAMP;
        qhd.Count = 4 * kRtSlots;
        if (FAILED(g_rt12->CreateQueryHeap(&qhd, IID_PPV_ARGS(&g_rtQh))))
        {
            rt_fail("query heap");
            break;
        }
        // shared fence: one object, signalled and waited on by both devices
        HANDLE hf = NULL;
        if (FAILED(g_rt12->CreateFence(0, D3D12_FENCE_FLAG_SHARED, IID_PPV_ARGS(&g_rtFence12))) ||
            FAILED(g_rt12->CreateSharedHandle(g_rtFence12, NULL, GENERIC_ALL, NULL, &hf)) ||
            FAILED(d5->OpenSharedFence(hf, __uuidof(ID3D11Fence), reinterpret_cast<void**>(&g_rtFence11))))
        {
            if (hf != NULL)
            {
                CloseHandle(hf);
            }
            rt_fail("shared fence");
            break;
        }
        CloseHandle(hf);
        // shared textures
        g_rtGeom12 = rt_shared_tex(d5, kRtGeomW, kRtGeomH, D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS, &g_rtGeom11);
        g_rtPos12 = rt_shared_tex(d5, g_rtPitch, g_rtHh + 1, D3D12_RESOURCE_FLAG_NONE, &g_rtPos11);   // + sun row
        g_rtNrm12 = rt_shared_tex(d5, g_rtPitch, g_rtHh, D3D12_RESOURCE_FLAG_NONE, &g_rtNrm11);
        g_rtOut12[0] = rt_shared_tex(d5, g_rtPitch, g_rtHh, D3D12_RESOURCE_FLAG_NONE, &g_rtOut11[0], DXGI_FORMAT_R32G32B32A32_UINT);
        g_rtOut12[1] = rt_shared_tex(d5, g_rtPitch, g_rtHh, D3D12_RESOURCE_FLAG_NONE, &g_rtOut11[1], DXGI_FORMAT_R32G32B32A32_UINT);
        g_rtRad12 = rt_shared_tex(d5, g_rtPitch, g_rtHh, D3D12_RESOURCE_FLAG_NONE, &g_rtRad11);
        g_rtLamps12 = rt_shared_tex(d5, 768, 1, D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS, &g_rtLamps11);
        g_rtOutL12[0] = rt_shared_tex(d5, g_rtPitch, g_rtHh, D3D12_RESOURCE_FLAG_NONE, &g_rtOutL11[0], DXGI_FORMAT_R32G32B32A32_UINT);   // 4 channels: Windows cannot share R32G32_UINT (E_INVALIDARG)
        g_rtOutL12[1] = rt_shared_tex(d5, g_rtPitch, g_rtHh, D3D12_RESOURCE_FLAG_NONE, &g_rtOutL11[1], DXGI_FORMAT_R32G32B32A32_UINT);   // 4 channels: Windows cannot share R32G32_UINT (E_INVALIDARG)
        if (g_rtGeom12 == NULL || g_rtPos12 == NULL || g_rtNrm12 == NULL || g_rtOut12[0] == NULL || g_rtOut12[1] == NULL ||
            g_rtRad12 == NULL || g_rtLamps12 == NULL || g_rtOutL12[0] == NULL || g_rtOutL12[1] == NULL)
        {
            rt_fail("shared textures (D3D12 -> D3D11)");
            break;
        }
        if (!rt_water_init(d5))   // water session hook (ADR-0037 amendment 35): the water origins (t7)
        {
            rt_fail("water ray inputs (D3D12 buffer)");
            break;
        }
        if (!rt_terrain_init(d5))   // terrain heightfield hook (2026-10-21): t8 of the ray pass
        {
            rt_fail("terrain heightfield (D3D12 buffer)");
            break;
        }
        // D3D12 working buffers
        const UINT64 pxBytes = (UINT64)g_rtPitch * g_rtHh * 16;
        g_rtVb = rt_buf12((UINT64)kRtSoBytes, D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_FLAG_NONE);
        g_rtPosBuf = rt_buf12(pxBytes + (UINT64)g_rtPitch * 16, D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_STATE_COMMON,
            D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS);   // relief lift hook: rt_lift_cs writes it in place
        g_rtNrmBuf = rt_buf12(pxBytes, D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_STATE_COMMON,
            D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS);   // relief lift hook: rt_lift_cs writes it in place
        g_rtRadBuf = rt_buf12(pxBytes, D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_FLAG_NONE);
        g_rtLampsBuf = rt_buf12(768 * 16, D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_FLAG_NONE);
        g_rtOutLBuf = rt_buf12(pxBytes, D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_STATE_COMMON,
            D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS);
        g_rtOutBufB = rt_buf12(pxBytes, D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_STATE_COMMON,
            D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS);
        g_rtOutLBufB = rt_buf12(pxBytes, D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_STATE_COMMON,
            D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS);
        g_rtOutBuf = rt_buf12(pxBytes, D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_STATE_COMMON,
            D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS);
        g_rtCache = rt_buf12((UINT64)kRtCacheCap * 16, D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_STATE_COMMON,
            D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS);
        // BLAS / TLAS sized for the largest frame, the larger of the two build modes
        D3D12_RAYTRACING_GEOMETRY_DESC geo = {};
        geo.Type = D3D12_RAYTRACING_GEOMETRY_TYPE_TRIANGLES;
        geo.Flags = D3D12_RAYTRACING_GEOMETRY_FLAG_OPAQUE;
        geo.Triangles.VertexBuffer.StartAddress = g_rtVb != NULL ? g_rtVb->GetGPUVirtualAddress() : 0;
        geo.Triangles.VertexBuffer.StrideInBytes = 16;
        geo.Triangles.VertexCount = kRtMaxVerts;
        geo.Triangles.VertexFormat = DXGI_FORMAT_R32G32B32_FLOAT;
        D3D12_BUILD_RAYTRACING_ACCELERATION_STRUCTURE_INPUTS bin = {};
        bin.Type = D3D12_RAYTRACING_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL;
        bin.DescsLayout = D3D12_ELEMENTS_LAYOUT_ARRAY;
        bin.NumDescs = 1;
        bin.pGeometryDescs = &geo;
        D3D12_RAYTRACING_ACCELERATION_STRUCTURE_PREBUILD_INFO pa = {};
        D3D12_RAYTRACING_ACCELERATION_STRUCTURE_PREBUILD_INFO pb = {};
        bin.Flags = D3D12_RAYTRACING_ACCELERATION_STRUCTURE_BUILD_FLAG_PREFER_FAST_TRACE;
        g_rt12->GetRaytracingAccelerationStructurePrebuildInfo(&bin, &pa);
        bin.Flags = D3D12_RAYTRACING_ACCELERATION_STRUCTURE_BUILD_FLAG_PREFER_FAST_BUILD;
        g_rt12->GetRaytracingAccelerationStructurePrebuildInfo(&bin, &pb);
        UINT64 blasBytes = pa.ResultDataMaxSizeInBytes > pb.ResultDataMaxSizeInBytes ? pa.ResultDataMaxSizeInBytes :
            pb.ResultDataMaxSizeInBytes;
        UINT64 blasScratch = pa.ScratchDataSizeInBytes > pb.ScratchDataSizeInBytes ? pa.ScratchDataSizeInBytes :
            pb.ScratchDataSizeInBytes;
        g_rtBlas = rt_buf12(blasBytes, D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_STATE_RAYTRACING_ACCELERATION_STRUCTURE,
            D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS);
        g_rtBlasScratch = rt_buf12(blasScratch, D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_STATE_COMMON,
            D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS);
        D3D12_RAYTRACING_INSTANCE_DESC inst = {};
        inst.Transform[0][0] = inst.Transform[1][1] = inst.Transform[2][2] = 1.0f;
        inst.InstanceMask = 0xFF;
        inst.AccelerationStructure = g_rtBlas != NULL ? g_rtBlas->GetGPUVirtualAddress() : 0;
        g_rtInst = rt_buf12(sizeof(inst), D3D12_HEAP_TYPE_UPLOAD, D3D12_RESOURCE_STATE_GENERIC_READ, D3D12_RESOURCE_FLAG_NONE);
        for (int r = 0; r < kRtSlots; ++r)
        {
            g_rtInstRing[r] = rt_buf12(2 * sizeof(inst), D3D12_HEAP_TYPE_UPLOAD, D3D12_RESOURCE_STATE_GENERIC_READ,
                D3D12_RESOURCE_FLAG_NONE);
        }
        // the persistent world: table + its BLAS (all slots; empty ones are NaN = inactive triangles)
        g_rtTabV = rt_buf12((UINT64)kRtTabCap * 48, D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_STATE_COMMON,
            D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS);
        g_rtTabM = rt_buf12((UINT64)kRtTabCap * 16, D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_STATE_COMMON,
            D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS);
        {
            D3D12_RAYTRACING_GEOMETRY_DESC tg = {};
            tg.Type = D3D12_RAYTRACING_GEOMETRY_TYPE_TRIANGLES;
            tg.Flags = D3D12_RAYTRACING_GEOMETRY_FLAG_OPAQUE;
            tg.Triangles.VertexBuffer.StartAddress = g_rtTabV != NULL ? g_rtTabV->GetGPUVirtualAddress() : 0;
            tg.Triangles.VertexBuffer.StrideInBytes = 16;
            tg.Triangles.VertexCount = kRtTabCap * 3;
            tg.Triangles.VertexFormat = DXGI_FORMAT_R32G32B32_FLOAT;
            D3D12_BUILD_RAYTRACING_ACCELERATION_STRUCTURE_INPUTS ti = {};
            ti.Type = D3D12_RAYTRACING_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL;
            ti.Flags = D3D12_RAYTRACING_ACCELERATION_STRUCTURE_BUILD_FLAG_PREFER_FAST_TRACE;
            ti.DescsLayout = D3D12_ELEMENTS_LAYOUT_ARRAY;
            ti.NumDescs = 1;
            ti.pGeometryDescs = &tg;
            D3D12_RAYTRACING_ACCELERATION_STRUCTURE_PREBUILD_INFO tpi = {};
            g_rt12->GetRaytracingAccelerationStructurePrebuildInfo(&ti, &tpi);
            g_rtTabBlas = rt_buf12(tpi.ResultDataMaxSizeInBytes, D3D12_HEAP_TYPE_DEFAULT,
                D3D12_RESOURCE_STATE_RAYTRACING_ACCELERATION_STRUCTURE, D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS);
            g_rtTabScratch = rt_buf12(tpi.ScratchDataSizeInBytes, D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_STATE_COMMON,
                D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS);
            sprintf_s(line, sizeof(line), "mgsvcs_core: RT persistent world: %u slots, BLAS %.0f MB, scratch %.0f MB", kRtTabCap,
                tpi.ResultDataMaxSizeInBytes / 1048576.0, tpi.ScratchDataSizeInBytes / 1048576.0);
            log_core(line);
        }
        if (g_rtInst != NULL)
        {
            void* p = NULL;
            if (SUCCEEDED(g_rtInst->Map(0, NULL, &p)))
            {
                memcpy(p, &inst, sizeof(inst));
                g_rtInst->Unmap(0, NULL);
            }
        }
        D3D12_BUILD_RAYTRACING_ACCELERATION_STRUCTURE_INPUTS tin = {};
        tin.Type = D3D12_RAYTRACING_ACCELERATION_STRUCTURE_TYPE_TOP_LEVEL;
        tin.DescsLayout = D3D12_ELEMENTS_LAYOUT_ARRAY;
        tin.NumDescs = 2;   // this frame + the persistent world
        tin.InstanceDescs = g_rtInst != NULL ? g_rtInst->GetGPUVirtualAddress() : 0;
        D3D12_RAYTRACING_ACCELERATION_STRUCTURE_PREBUILD_INFO tp = {};
        g_rt12->GetRaytracingAccelerationStructurePrebuildInfo(&tin, &tp);
        g_rtTlas = rt_buf12(tp.ResultDataMaxSizeInBytes, D3D12_HEAP_TYPE_DEFAULT,
            D3D12_RESOURCE_STATE_RAYTRACING_ACCELERATION_STRUCTURE, D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS);
        g_rtTlasScratch = rt_buf12(tp.ScratchDataSizeInBytes, D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_STATE_COMMON,
            D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS);
        if (g_rtTabV == NULL || g_rtTabM == NULL || g_rtTabBlas == NULL || g_rtTabScratch == NULL || g_rtInstRing[0] == NULL ||
            g_rtInstRing[1] == NULL || g_rtInstRing[2] == NULL)
        {
            rt_fail("persistent ray world buffers (out of video memory?)");
            break;
        }
        if (g_rtVb == NULL || g_rtPosBuf == NULL || g_rtNrmBuf == NULL || g_rtRadBuf == NULL || g_rtOutBuf == NULL || g_rtCache == NULL ||
            g_rtLampsBuf == NULL || g_rtOutLBuf == NULL || g_rtOutBufB == NULL || g_rtOutLBufB == NULL || g_rtBlas == NULL ||
            g_rtBlasScratch == NULL || g_rtInst == NULL || g_rtTlas == NULL || g_rtTlasScratch == NULL)
        {
            rt_fail("D3D12 buffers (out of video memory?)");
            break;
        }
        // ray pass: t0 TLAS, t1 positions, t2 normals, t3 vertices (sun-shadow flags), t4..t6, u0 output, u1 lamp output,
        // u2 light memory, b0 constants (root descriptors, no heaps)
        std::vector<char> cso;
        if (!rt_read_binary("mgsvcs_shaders\\rt_vis_cs.cso", &cso))
        {
            rt_fail("mgsvcs_shaders\\rt_vis_cs.cso missing (built by tools\\build_plugin.bat with dxc)");
            break;
        }
        D3D12_ROOT_PARAMETER rp[13] = {};   // [11]: water session hook (ADR-0037 amendment 35), t7 water origins; [12]: terrain t8
        for (int i = 0; i < 7; ++i)
        {
            rp[i].ParameterType = D3D12_ROOT_PARAMETER_TYPE_SRV;
            rp[i].Descriptor.ShaderRegister = i;
        }
        rp[7].ParameterType = D3D12_ROOT_PARAMETER_TYPE_UAV;
        rp[8].ParameterType = D3D12_ROOT_PARAMETER_TYPE_UAV;
        rp[8].Descriptor.ShaderRegister = 1;
        rp[9].ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
        rp[9].Constants.Num32BitValues = 16;
        rp[10].ParameterType = D3D12_ROOT_PARAMETER_TYPE_UAV;
        rp[10].Descriptor.ShaderRegister = 2;
        rp[11].ParameterType = D3D12_ROOT_PARAMETER_TYPE_SRV;   // water session hook (ADR-0037 amendment 35): t7 water origins
        rp[11].Descriptor.ShaderRegister = 7;
        rp[12].ParameterType = D3D12_ROOT_PARAMETER_TYPE_SRV;   // terrain heightfield hook (2026-10-21): t8
        rp[12].Descriptor.ShaderRegister = 8;
        D3D12_ROOT_SIGNATURE_DESC rsd = {};
        rsd.NumParameters = 13;
        rsd.pParameters = rp;
        ID3DBlob* rsBlob = NULL;
        ID3DBlob* rsErr = NULL;
        int rsOk = SUCCEEDED(serializeRs(&rsd, D3D_ROOT_SIGNATURE_VERSION_1, &rsBlob, &rsErr)) &&
            SUCCEEDED(g_rt12->CreateRootSignature(0, rsBlob->GetBufferPointer(), rsBlob->GetBufferSize(), IID_PPV_ARGS(&g_rtRs)));
        if (rsBlob != NULL)
        {
            rsBlob->Release();
        }
        if (rsErr != NULL)
        {
            rsErr->Release();
        }
        D3D12_COMPUTE_PIPELINE_STATE_DESC pd = {};
        pd.pRootSignature = g_rtRs;
        pd.CS.pShaderBytecode = cso.data();
        pd.CS.BytecodeLength = cso.size();
        if (!rsOk || FAILED(g_rt12->CreateComputePipelineState(&pd, IID_PPV_ARGS(&g_rtPso))))
        {
            rt_fail("ray pass pipeline (root signature / rt_vis_cs.cso)");
            break;
        }
        // denoiser: t0 positions, t1 normals, t2 result in, t3 lamp result in, u0 / u1 out, b0 constants
        {
            std::vector<char> dcso;
            D3D12_ROOT_PARAMETER dp[7] = {};
            for (int i = 0; i < 4; ++i)
            {
                dp[i].ParameterType = D3D12_ROOT_PARAMETER_TYPE_SRV;
                dp[i].Descriptor.ShaderRegister = i;
            }
            dp[4].ParameterType = D3D12_ROOT_PARAMETER_TYPE_UAV;
            dp[5].ParameterType = D3D12_ROOT_PARAMETER_TYPE_UAV;
            dp[5].Descriptor.ShaderRegister = 1;
            dp[6].ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
            dp[6].Constants.Num32BitValues = 8;
            D3D12_ROOT_SIGNATURE_DESC drs = {};
            drs.NumParameters = 7;
            drs.pParameters = dp;
            ID3DBlob* db = NULL;
            ID3DBlob* de = NULL;
            int dOk = rt_read_binary("mgsvcs_shaders\\rt_denoise_cs.cso", &dcso) &&
                SUCCEEDED(serializeRs(&drs, D3D_ROOT_SIGNATURE_VERSION_1, &db, &de)) &&
                SUCCEEDED(g_rt12->CreateRootSignature(0, db->GetBufferPointer(), db->GetBufferSize(), IID_PPV_ARGS(&g_rtDnRs)));
            gi_release((IUnknown**)&db);
            gi_release((IUnknown**)&de);
            D3D12_COMPUTE_PIPELINE_STATE_DESC dpd = {};
            dpd.pRootSignature = g_rtDnRs;
            dpd.CS.pShaderBytecode = dcso.data();
            dpd.CS.BytecodeLength = dcso.size();
            if (!dOk || FAILED(g_rt12->CreateComputePipelineState(&dpd, IID_PPV_ARGS(&g_rtDnPso))))
            {
                g_rtDnPso = NULL;   // not fatal: results stay raw
                log_core("mgsvcs_core: RT denoiser unavailable (rt_denoise_cs.cso)");
            }
        }
        // persistent world: t0 this frame's vertices, t1 positions, u0 table vertices, u1 table keys, b0 constants
        {
            std::vector<char> wcso;
            D3D12_ROOT_PARAMETER wp[5] = {};
            wp[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_SRV;
            wp[1].ParameterType = D3D12_ROOT_PARAMETER_TYPE_SRV;
            wp[1].Descriptor.ShaderRegister = 1;
            wp[2].ParameterType = D3D12_ROOT_PARAMETER_TYPE_UAV;
            wp[3].ParameterType = D3D12_ROOT_PARAMETER_TYPE_UAV;
            wp[3].Descriptor.ShaderRegister = 1;
            wp[4].ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
            wp[4].Constants.Num32BitValues = 12;
            D3D12_ROOT_SIGNATURE_DESC wrs = {};
            wrs.NumParameters = 5;
            wrs.pParameters = wp;
            ID3DBlob* wb = NULL;
            ID3DBlob* we = NULL;
            int wOk = rt_read_binary("mgsvcs_shaders\\rt_world_cs.cso", &wcso) &&
                SUCCEEDED(serializeRs(&wrs, D3D_ROOT_SIGNATURE_VERSION_1, &wb, &we)) &&
                SUCCEEDED(g_rt12->CreateRootSignature(0, wb->GetBufferPointer(), wb->GetBufferSize(), IID_PPV_ARGS(&g_rtWRs)));
            gi_release((IUnknown**)&wb);
            gi_release((IUnknown**)&we);
            D3D12_COMPUTE_PIPELINE_STATE_DESC wpd = {};
            wpd.pRootSignature = g_rtWRs;
            wpd.CS.pShaderBytecode = wcso.data();
            wpd.CS.BytecodeLength = wcso.size();
            if (!wOk || FAILED(g_rt12->CreateComputePipelineState(&wpd, IID_PPV_ARGS(&g_rtWPso))))
            {
                g_rtWPso = NULL;   // not fatal: rays see this frame's triangles only
                log_core("mgsvcs_core: RT persistent world unavailable (rt_world_cs.cso)");
            }
        }
        // D3D11 side: stream-out slots, pixel inputs per slot, views of the shared textures, shaders
        int soOk = 1;
        for (int s = 0; s < kRtSlots && soOk; ++s)
        {
            D3D11_BUFFER_DESC bd = {};
            bd.ByteWidth = kRtSoBytes;
            bd.Usage = D3D11_USAGE_DEFAULT;
            bd.BindFlags = D3D11_BIND_STREAM_OUTPUT | D3D11_BIND_SHADER_RESOURCE;
            D3D11_SHADER_RESOURCE_VIEW_DESC sd = {};
            sd.Format = DXGI_FORMAT_R32G32B32A32_FLOAT;
            sd.ViewDimension = D3D11_SRV_DIMENSION_BUFFER;
            sd.Buffer.NumElements = kRtMaxVerts;
            soOk = SUCCEEDED(dev->CreateBuffer(&bd, NULL, &g_rtSo[s])) &&
                SUCCEEDED(dev->CreateShaderResourceView(g_rtSo[s], &sd, &g_rtSoSrv[s]));
            for (int k = 0; k < 3 && soOk; ++k)
            {
                g_rtIn[s][k] = rt_tex11(dev, g_rtPitch, g_rtHh + (k == 0 ? 1 : 0),
                    D3D11_BIND_UNORDERED_ACCESS | D3D11_BIND_SHADER_RESOURCE);
                soOk = g_rtIn[s][k] != NULL && SUCCEEDED(dev->CreateUnorderedAccessView(g_rtIn[s][k], NULL, &g_rtInUav[s][k]));
            }
            g_rtSoUsed[s] = 0;
            g_rtSoHole[s] = 0x7fffffff;
            g_rtSlotRecorded[s] = 0;
        }
        if (!soOk || FAILED(dev->CreateUnorderedAccessView(g_rtGeom11, NULL, &g_rtGeomUav)) ||
            (g_rtShow11 = rt_tex11(dev, g_rtPitch, g_rtHh, D3D11_BIND_SHADER_RESOURCE, DXGI_FORMAT_R32G32B32A32_UINT)) == NULL ||
            FAILED(dev->CreateShaderResourceView(g_rtShow11, NULL, &g_rtOutSrv)) ||
            (g_rtShowPos11 = rt_tex11(dev, g_rtPitch, g_rtHh + 1, D3D11_BIND_SHADER_RESOURCE)) == NULL ||
            FAILED(dev->CreateShaderResourceView(g_rtShowPos11, NULL, &g_rtShowPosSrv)) ||
            (g_rtShowL11 = rt_tex11(dev, g_rtPitch, g_rtHh, D3D11_BIND_SHADER_RESOURCE, DXGI_FORMAT_R32G32B32A32_UINT)) == NULL ||
            FAILED(dev->CreateShaderResourceView(g_rtShowL11, NULL, &g_rtShowLSrv)) ||
            FAILED(dev->CreateUnorderedAccessView(g_rtLamps11, NULL, &g_rtLampsUav)) ||
            (g_rtLampCb = rt_cb11(dev, 32)) == NULL)
        {
            rt_fail("D3D11 stream-out buffers / views");
            break;
        }
        int resOk = 1;
        for (int i = 0; i < 2; ++i)
        {
            D3D11_TEXTURE2D_DESC td = {};
            td.Width = g_rtHw;
            td.Height = g_rtHh;
            td.MipLevels = 1;
            td.ArraySize = 1;
            td.Format = DXGI_FORMAT_R16G16B16A16_FLOAT;   // as the near-field targets
            td.SampleDesc.Count = 1;
            td.BindFlags = D3D11_BIND_UNORDERED_ACCESS | D3D11_BIND_SHADER_RESOURCE;
            resOk = resOk && SUCCEEDED(dev->CreateTexture2D(&td, NULL, &g_rtResTex[i])) &&
                SUCCEEDED(dev->CreateUnorderedAccessView(g_rtResTex[i], NULL, &g_rtResUav[i])) &&
                SUCCEEDED(dev->CreateShaderResourceView(g_rtResTex[i], NULL, &g_rtResSrv[i]));
        }
        for (int i = 0; i < 2 && resOk; ++i)
        {
            D3D11_TEXTURE2D_DESC td = {};
            td.Width = g_rtHw;
            td.Height = g_rtHh;
            td.MipLevels = 1;
            td.ArraySize = 1;
            td.Format = DXGI_FORMAT_R16G16B16A16_FLOAT;
            td.SampleDesc.Count = 1;
            td.BindFlags = D3D11_BIND_UNORDERED_ACCESS | D3D11_BIND_SHADER_RESOURCE;
            if (!(SUCCEEDED(dev->CreateTexture2D(&td, NULL, &g_rtAmbCapTex[i])) &&
                SUCCEEDED(dev->CreateUnorderedAccessView(g_rtAmbCapTex[i], NULL, &g_rtAmbCapUav[i])) &&
                SUCCEEDED(dev->CreateShaderResourceView(g_rtAmbCapTex[i], NULL, &g_rtAmbCapSrv[i]))))
            {
                g_rtAmbCapTex[0] = NULL;   // capture off: the bounce reads the light as before (no hard failure)
            }
        }
        g_rtAmbCapCs = g_rtAmbCapTex[0] != NULL ? (ID3D11ComputeShader*)rt_compile11(dev, "rt_rad_cs.hlsl", "cs_5_0", "AMB_CAP") : NULL;
        if (resOk)
        {
            // the fill pyramid (no hard failure: without it the hole fill keeps its old search)
            int levels = 1;
            for (UINT m = g_rtHw > g_rtHh ? g_rtHw : g_rtHh; m > 1 && levels < kRtPyrMax; m >>= 1)
            {
                ++levels;
            }
            D3D11_TEXTURE2D_DESC td = {};
            td.Width = g_rtHw;
            td.Height = g_rtHh;
            td.MipLevels = (UINT)levels;
            td.ArraySize = 1;
            td.Format = DXGI_FORMAT_R16G16B16A16_FLOAT;
            td.SampleDesc.Count = 1;
            td.BindFlags = D3D11_BIND_UNORDERED_ACCESS | D3D11_BIND_SHADER_RESOURCE;
            int pyrOk = SUCCEEDED(dev->CreateTexture2D(&td, NULL, &g_rtPyrTex)) &&
                SUCCEEDED(dev->CreateShaderResourceView(g_rtPyrTex, NULL, &g_rtPyrSrvAll));
            for (int l = 0; l < levels && pyrOk; ++l)
            {
                D3D11_UNORDERED_ACCESS_VIEW_DESC ud = {};
                ud.Format = td.Format;
                ud.ViewDimension = D3D11_UAV_DIMENSION_TEXTURE2D;
                ud.Texture2D.MipSlice = (UINT)l;
                D3D11_SHADER_RESOURCE_VIEW_DESC sd = {};
                sd.Format = td.Format;
                sd.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
                sd.Texture2D.MostDetailedMip = (UINT)l;
                sd.Texture2D.MipLevels = 1;
                pyrOk = SUCCEEDED(dev->CreateUnorderedAccessView(g_rtPyrTex, &ud, &g_rtPyrUav[l])) &&
                    SUCCEEDED(dev->CreateShaderResourceView(g_rtPyrTex, &sd, &g_rtPyrSrv[l]));
            }
            g_rtPyrCs = pyrOk ? (ID3D11ComputeShader*)rt_compile11(dev, "rt_fill_pyr_cs.hlsl", "cs_5_0", NULL) : NULL;
            g_rtPyrLevels = g_rtPyrCs != NULL ? levels : 0;
            if (g_rtPyrLevels == 0)
            {
                log_core("mgsvcs_core: RT hole fill from the nearest rays not available (pyramid build failed)");
            }
        }
        g_rtAmbCapCb = rt_cb11(dev, 16);
        g_rtResolveCs = resOk ? (ID3D11ComputeShader*)rt_compile11(dev, "rt_resolve_cs.hlsl", "cs_5_0", NULL) : NULL;
        g_rtResolveCb = rt_cb11(dev, 64);   // + g_rtP3 (S3 at night)
        g_rtPrepCs = (ID3D11ComputeShader*)rt_compile11(dev, "rt_prep_cs.hlsl", "cs_5_0", NULL);
        g_rtRadCs = (ID3D11ComputeShader*)rt_compile11(dev, "rt_rad_cs.hlsl", "cs_5_0", NULL);
        g_rtPackCs = (ID3D11ComputeShader*)rt_compile11(dev, "rt_pack_cs.hlsl", "cs_5_0", NULL);
        g_rtViewVs = (ID3D11VertexShader*)rt_compile11(dev, "rt_view.hlsl", "vs_5_0", "RT_VS");
        g_rtViewPs = (ID3D11PixelShader*)rt_compile11(dev, "rt_view.hlsl", "ps_5_0", NULL);
        g_rtSizeCb = rt_cb11(dev, 48);
        g_rtSunCb = rt_cb11(dev, 32);
        {
            D3D11_BUFFER_DESC bd = {};
            bd.ByteWidth = 4 * 16;
            bd.Usage = D3D11_USAGE_DEFAULT;
            bd.BindFlags = D3D11_BIND_UNORDERED_ACCESS;
            bd.MiscFlags = D3D11_RESOURCE_MISC_BUFFER_STRUCTURED;
            bd.StructureByteStride = 16;
            const float zero[16] = {};
            D3D11_SUBRESOURCE_DATA init = { zero, 0, 0 };
            if (SUCCEEDED(dev->CreateBuffer(&bd, &init, &g_rtStateBuf)))
            {
                dev->CreateUnorderedAccessView(g_rtStateBuf, NULL, &g_rtStateUav);
            }
            for (int i = 0; i < 6; ++i)
            {
                const float flag[4] = { i == 4 ? 1.25f : (i == 5 ? 3.5f : (float)i), 0.0f, 0.0f, 0.0f };
                D3D11_BUFFER_DESC cd = {};
                cd.ByteWidth = 16;
                cd.Usage = D3D11_USAGE_IMMUTABLE;
                cd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
                D3D11_SUBRESOURCE_DATA ci = { flag, 0, 0 };
                dev->CreateBuffer(&cd, &ci, &g_rtDrawCb[i]);
            }
        }
        g_rtPackCb = rt_cb11(dev, 16);
        g_rtViewCb = rt_cb11(dev, 16);
        D3D11_RASTERIZER_DESC rsd11 = {};
        rsd11.FillMode = D3D11_FILL_SOLID;
        rsd11.CullMode = D3D11_CULL_NONE;
        rsd11.DepthClipEnable = TRUE;
        D3D11_BLEND_DESC bld = {};
        bld.RenderTarget[0].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
        D3D11_DEPTH_STENCIL_DESC dsd = {};
        if (g_rtPrepCs == NULL || g_rtPackCs == NULL || g_rtRadCs == NULL || g_rtResolveCs == NULL || g_rtResolveCb == NULL || g_rtSunCb == NULL ||
            g_rtStateUav == NULL || g_rtDrawCb[1] == NULL || g_rtDrawCb[2] == NULL || g_rtDrawCb[3] == NULL || g_rtViewVs == NULL || g_rtViewPs == NULL || g_rtSizeCb == NULL ||
            g_rtPackCb == NULL || g_rtViewCb == NULL || FAILED(dev->CreateRasterizerState(&rsd11, &g_rtViewRs)) ||
            FAILED(dev->CreateBlendState(&bld, &g_rtViewBlend)) || FAILED(dev->CreateDepthStencilState(&dsd, &g_rtViewDss)))
        {
            rt_fail("D3D11 shaders (rt_prep_cs / rt_pack_cs / rt_view / rt_resolve_cs)");
            break;
        }
        rtgi2_init(dev, d5, serializeRs);   // RTGI v2 hook: not fatal (without it RTGI v1 runs)
        rtgi3_setup(serializeRs);           // RTGI v3 hook: its buffers come the first time it is switched on
        rt_lift_init(serializeRs);          // relief lift hook: not fatal
        rt_sunhist_init(serializeRs);       // steady far shadows hook: not fatal
        rt_s1_init(d5, serializeRs);        // cached far sun map hook: not fatal
        ok = 1;
    } while (0);
    gi_release((IUnknown**)&ad);
    gi_release((IUnknown**)&fac);
    gi_release((IUnknown**)&ad11);
    gi_release((IUnknown**)&dxgiDev);
    gi_release((IUnknown**)&d5);
    gi_release((IUnknown**)&dev);
    if (ok)
    {
        sprintf_s(g_rtStatus, sizeof(g_rtStatus), "starting (%ls)", desc.Description);
        log_core("mgsvcs_core: RT test ready");
        MemoryBarrier();
        InterlockedExchange(&g_rtReady, 1);
    }
    return ok;
}

// The stream-out GS for one Fox VS (rt_so_gs.hlsl with that VS's output struct), compiled the first time, cached.
static ID3D11GeometryShader* rt_so_gs(ID3D11Device* dev, void* vs)
{
    AcquireSRWLockExclusive(&g_rtGsLock);
    if (g_rtGsMap == NULL)
    {
        g_rtGsMap = new std::unordered_map<void*, ID3D11GeometryShader*>();
    }
    std::unordered_map<void*, ID3D11GeometryShader*>::iterator it = g_rtGsMap->find(vs);
    if (it != g_rtGsMap->end())
    {
        ID3D11GeometryShader* found = it->second;
        ReleaseSRWLockExclusive(&g_rtGsLock);
        return found;
    }
    std::string fields;
    std::string pos;
    AcquireSRWLockShared(&g_vxLock);
    if (g_vxVsMap != NULL)
    {
        std::unordered_map<void*, VxVsInfo>::const_iterator v = g_vxVsMap->find(vs);
        if (v != g_vxVsMap->end())
        {
            fields = v->second.fields;
            pos = v->second.pos;
        }
    }
    ReleaseSRWLockShared(&g_vxLock);
    ID3D11GeometryShader* gs = NULL;
    if (!fields.empty())
    {
        D3D_SHADER_MACRO m[3] = { { "VSOUT_FIELDS", fields.c_str() }, { "VSOUT_POS", pos.c_str() }, { NULL, NULL } };
        ID3DBlob* blob = NULL;
        D3D11_SO_DECLARATION_ENTRY decl = { 0, "POSITION", 0, 0, 4, 0 };
        UINT stride = 16;
        if (cs_compile(dev, "rt_so_gs.hlsl", "gs_5_0", m, &blob))
        {
            dev->CreateGeometryShaderWithStreamOutput(blob->GetBufferPointer(), blob->GetBufferSize(), &decl, 1, &stride, 1,
                D3D11_SO_NO_RASTERIZED_STREAM, NULL, &gs);
        }
        if (blob != NULL)
        {
            blob->Release();
        }
    }
    (*g_rtGsMap)[vs] = gs;
    ReleaseSRWLockExclusive(&g_rtGsLock);
    return gs;
}

// After a G-buffer draw's voxel re-issue (vx_after_draw, GS path, Fox's VS bound with the private cVSScene that outputs
// world - E): the same draw once more, its triangles streamed into this frame's slot. kind (the vertex flag): 1 static one-sided
// (blocks every ray; kept by the persistent world), 2 static two-sided (leaf / grass cards: block a share of the rays; kept),
// 3 skinned characters (block sky rays, sun / lamp rays only in same-frame tracing; never kept).
static void rt_stream_draw(ID3D11DeviceContext* ctx, ID3D11Device* dev, const float* E, int kind, void* issue, int instanced,
    UINT count, UINT instances, UINT start, INT base, UINT startInstance)
{
    if (!g_rtReady || !g_rtLive || g_rtFailed || t_lastVs == NULL || count < 3)
    {
        return;
    }
    D3D11_PRIMITIVE_TOPOLOGY topo = D3D11_PRIMITIVE_TOPOLOGY_UNDEFINED;
    ctx->IAGetPrimitiveTopology(&topo);
    UINT tris = topo == D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST ? count / 3 :
        (topo == D3D11_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP ? count - 2 : 0);
    ID3D11GeometryShader* gs = tris > 0 ? rt_so_gs(dev, t_lastVs) : NULL;
    if (gs == NULL)
    {
        return;
    }
    UINT inst = instanced ? (instances < 1 ? 1 : instances) : 1;
    UINT bytes = tris * 3 * inst * 16;
    LONG s = g_rtSlot;
    // the triangles' origin for this slot: the pixel pass uses exactly this value (rt_prep), so the two never disagree
    g_rtSlotE[s][0] = E[0];
    g_rtSlotE[s][1] = E[1];
    g_rtSlotE[s][2] = E[2];
    g_rtSlotEValid[s] = 1;
    LONG off = InterlockedExchangeAdd(&g_rtSoUsed[s], (LONG)bytes);
    if (off < 0 || (UINT)off + bytes > kRtSoBytes)
    {
        LONG cur = g_rtSoHole[s];
        while (off < cur && InterlockedCompareExchange(&g_rtSoHole[s], off, cur) != cur)
        {
            cur = g_rtSoHole[s];
        }
        return;
    }
    ID3D11Buffer* oldSo = NULL;
    ID3D11Buffer* oldGsCb = NULL;
    ctx->SOGetTargets(1, &oldSo);
    ctx->GSGetConstantBuffers(13, 1, &oldGsCb);
    UINT soOff = (UINT)off;
    ctx->GSSetShader(gs, NULL, 0);
    ctx->GSSetConstantBuffers(13, 1, &g_rtDrawCb[kind < 1 ? 1 : (kind > 5 ? 5 : kind)]);
    ctx->SOSetTargets(1, &g_rtSo[s], &soOff);
    if (instanced)
    {
        reinterpret_cast<DrawIndexedInstancedFn>(issue)(ctx, count, inst, start, base, startInstance);
    }
    else
    {
        reinterpret_cast<DrawIndexedFn>(issue)(ctx, count, start, base);
    }
    UINT zero = 0;
    ctx->SOSetTargets(1, &oldSo, &zero);
    ctx->GSSetConstantBuffers(13, 1, &oldGsCb);
    gi_release((IUnknown**)&oldSo);
    gi_release((IUnknown**)&oldGsCb);
}

// At Fox's ambient upsample (amb_after_draw, CS state saved by the caller except u1): this frame's pixel inputs, then the
// frame advance. b2 = cPSScene is already bound by the caller.
static void rt_prep(ID3D11DeviceContext* ctx, ID3D11ShaderResourceView* depth, ID3D11ShaderResourceView* normal, UINT fw, UINT fh)
{
    if (!g_rtLive || g_rtFailed || depth == NULL || normal == NULL)
    {
        return;
    }
    if (!g_rtReady)
    {
        InterlockedExchange(&g_rtWantW, (LONG)fw);
        InterlockedExchange(&g_rtWantH, (LONG)fh);
        return;
    }
    if (fw != g_rtFw || fh != g_rtFh)
    {
        rt_fail("the resolution changed: restart the game to use the RT test at the new size");
        return;
    }
    LONG s = g_rtSlot;
    ID3D11UnorderedAccessView* oldU1 = NULL;
    ID3D11UnorderedAccessView* nullU[2] = { NULL, NULL };
    ID3D11ShaderResourceView* nullS[2] = { NULL, NULL };
    ID3D11ShaderResourceView* in2[2] = { depth, normal };
    const int sunOk = g_sunLightCopied && g_sunLightCopy != NULL;
    float cb[12] = { (float)g_rtHw, (float)g_rtHh, (float)g_rtFw, (float)g_rtFh, g_rtSlotE[s][0], g_rtSlotE[s][1],
        g_rtSlotE[s][2], g_rtSlotEValid[s] ? 1.0f : 0.0f, sunOk ? 1.0f : 0.0f, 0.0f, 0.0f, 0.0f };
    ID3D11UnorderedAccessView* oldU2 = NULL;
    ID3D11Buffer* oldB3 = NULL;
    ID3D11UnorderedAccessView* u3[3] = { g_rtInUav[s][0], g_rtInUav[s][1], g_rtStateUav };
    ID3D11UnorderedAccessView* nullU3[3] = { NULL, NULL, NULL };
    ctx->UpdateSubresource(g_rtSizeCb, 0, NULL, cb, 0, 0);
    ctx->CSGetUnorderedAccessViews(1, 1, &oldU1);
    ctx->CSGetUnorderedAccessViews(2, 1, &oldU2);
    ctx->CSGetConstantBuffers(3, 1, &oldB3);
    ctx->CSSetShader(g_rtPrepCs, NULL, 0);
    ctx->CSSetConstantBuffers(13, 1, &g_rtSizeCb);
    if (sunOk)
    {
        ctx->CSSetConstantBuffers(3, 1, &g_sunLightCopy);
    }
    ctx->CSSetShaderResources(0, 2, in2);
    ID3D11ShaderResourceView* skySh = rtgi2_prep_srv();   // RTGI v2 hook: the sky light SH into the extra row (t2)
    ctx->CSSetShaderResources(2, 1, &skySh);
    ctx->CSSetUnorderedAccessViews(0, 3, u3, NULL);
    ctx->Dispatch((g_rtHw + 7) / 8, (g_rtHh + 7) / 8, 1);
    ctx->CSSetUnorderedAccessViews(0, 3, nullU3, NULL);
    ctx->CSSetShaderResources(0, 2, nullS);
    ctx->CSSetShaderResources(2, 1, nullS);
    ctx->CSSetUnorderedAccessViews(1, 1, &oldU1, NULL);
    ctx->CSSetUnorderedAccessViews(2, 1, &oldU2, NULL);
    ctx->CSSetConstantBuffers(3, 1, &oldB3);
    gi_release((IUnknown**)&oldU1);
    gi_release((IUnknown**)&oldU2);
    gi_release((IUnknown**)&oldB3);
    rt_water_prep(ctx, s);   // water session hook (ADR-0037 amendment 35): no water origins left in the reused slot
    // the slot recorded two frames ago is complete and submitted: hand it to the immediate context; its storage is reused
    // from the next frame on (the kick runs before any of that frame's command lists)
    LONG next = (s + 1) % kRtSlots;
    rt_mark(ctx, kRtPrep);
    static int sameWait = 0;
    if (g_rtSameFrame && g_rtSameState == 0 && ++sameWait > 120)
    {
        // two seconds without a list that holds only the ray inputs (e.g. recorded on the immediate context): fall back
        InterlockedExchange(&g_rtSameState, 2);
        log_core("mgsvcs_core: RT same-frame tracing not possible: no separate command list for the ray inputs");
    }
    if (g_rtSameState == 1)
    {
        sameWait = 0;
    }
    const int sameOn = g_rtSameFrame && g_rtSameState != 2;
    if (sameOn)
    {
        InterlockedExchange(&g_rtSameSlot, s);   // kicked when the list holding this prep has run (rt_after_execute_list)
    }
    if (g_rtSlotRecorded[next] && !sameOn)
    {
        LONG used = g_rtSoUsed[next];
        LONG hole = g_rtSoHole[next];
        LONG bytes = used < hole ? used : hole;
        bytes = bytes > (LONG)kRtSoBytes ? (LONG)kRtSoBytes : bytes;
        g_rtKickE[0] = g_rtSlotE[next][0];
        g_rtKickE[1] = g_rtSlotE[next][1];
        g_rtKickE[2] = g_rtSlotE[next][2];
        g_rtKickE[3] = g_rtSlotEValid[next] ? 1.0f : 0.0f;
        InterlockedExchange(&g_rtKickBytes, bytes);
        InterlockedExchange(&g_rtKickSlot, next);
    }
    InterlockedExchange(&g_rtSoUsed[next], 0);
    InterlockedExchange(&g_rtSoHole[next], 0x7fffffff);
    g_rtSlotEValid[next] = 0;
    g_rtSlotRecorded[s] = 1;
    InterlockedExchange(&g_rtPrepSlot, s);
    InterlockedExchange(&g_rtSlot, next);
}

static D3D12_RESOURCE_BARRIER rt_transition(ID3D12Resource* r, D3D12_RESOURCE_STATES a, D3D12_RESOURCE_STATES b)
{
    D3D12_RESOURCE_BARRIER bar = {};
    bar.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    bar.Transition.pResource = r;
    bar.Transition.StateBefore = a;
    bar.Transition.StateAfter = b;
    bar.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
    return bar;
}

static void rt_copy_tex_to_buf(ID3D12Resource* buf, ID3D12Resource* tex, UINT w, UINT h)
{
    D3D12_TEXTURE_COPY_LOCATION dst = {};
    dst.pResource = buf;
    dst.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
    dst.PlacedFootprint.Footprint.Format = DXGI_FORMAT_R32G32B32A32_FLOAT;
    dst.PlacedFootprint.Footprint.Width = w;
    dst.PlacedFootprint.Footprint.Height = h;
    dst.PlacedFootprint.Footprint.Depth = 1;
    dst.PlacedFootprint.Footprint.RowPitch = w * 16;
    D3D12_TEXTURE_COPY_LOCATION src = {};
    src.pResource = tex;
    src.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
    D3D12_BOX box = { 0, 0, 0, w, h, 1 };
    g_rtCl->CopyTextureRegion(&dst, 0, 0, 0, &src, &box);
}

// Same-frame tracing: remember, per deferred context, whether it recorded our ray inputs (rt_prep) or a shadow consumer (our
// sun / lamp pass); the flags move to the command list at FinishCommandList and are looked up when the list is executed.
static void rt_mark(ID3D11DeviceContext* ctx, LONG f)
{
    if (!g_rtSameFrame || ctx == NULL || ctx->GetType() == D3D11_DEVICE_CONTEXT_IMMEDIATE)
    {
        return;
    }
    AcquireSRWLockExclusive(&g_rtFlagLock);
    int freeIdx = -1;
    for (int i = 0; i < 32; ++i)
    {
        if (g_rtCtxFlags[i].key == ctx)
        {
            g_rtCtxFlags[i].flags |= f;
            ReleaseSRWLockExclusive(&g_rtFlagLock);
            return;
        }
        if (freeIdx < 0 && g_rtCtxFlags[i].key == NULL)
        {
            freeIdx = i;
        }
    }
    if (freeIdx >= 0)
    {
        g_rtCtxFlags[freeIdx].key = ctx;
        g_rtCtxFlags[freeIdx].flags = f;
    }
    ReleaseSRWLockExclusive(&g_rtFlagLock);
}

static void rt_on_finish(ID3D11DeviceContext* ctx, ID3D11CommandList* list)
{
    if (!g_rtSameFrame || ctx == NULL || list == NULL)
    {
        return;
    }
    AcquireSRWLockExclusive(&g_rtFlagLock);
    for (int i = 0; i < 32; ++i)
    {
        if (g_rtCtxFlags[i].key == ctx)
        {
            RtCtxFlags& e = g_rtListFlags[g_rtListNext++ % 64];
            e.key = list;
            e.flags = g_rtCtxFlags[i].flags;
            g_rtCtxFlags[i].key = NULL;
            g_rtCtxFlags[i].flags = 0;
            break;
        }
    }
    ReleaseSRWLockExclusive(&g_rtFlagLock);
}

static LONG rt_list_flags(ID3D11CommandList* list, int take)
{
    LONG f = 0;
    if (list == NULL)
    {
        return 0;
    }
    AcquireSRWLockExclusive(&g_rtFlagLock);
    for (int i = 0; i < 64; ++i)
    {
        if (g_rtListFlags[i].key == list)
        {
            f = g_rtListFlags[i].flags;
            if (take)
            {
                g_rtListFlags[i].key = NULL;
                g_rtListFlags[i].flags = 0;
            }
            break;
        }
    }
    ReleaseSRWLockExclusive(&g_rtFlagLock);
    return f;
}

// One ray pass for slot k (immediate context).
static void rt_kick(ID3D11DeviceContext* ctx, LONG k, UINT bytes, int same)
{
    ID3D11DeviceContext4* ctx4 = NULL;
    UINT n = bytes / 16;
    n -= n % 3;
    int a = (int)(g_rtKickN % kRtSlots);
    if (g_rtFence12->GetCompletedValue() < g_rtAllocFence[a])
    {
        ++g_rtSkipped;   // the GPU is still on an older pass: skip this frame rather than block the CPU
        return;
    }
    if (g_rtAllocFence[a] != 0)
    {
        UINT64* t = NULL;
        D3D12_RANGE rr = { 0, 4 * 8 };
        if (SUCCEEDED(g_rtQrb[a]->Map(0, &rr, (void**)&t)) && t != NULL)
        {
            for (int i = 0; i < 3; ++i)
            {
                float ms = (float)((double)(t[i + 1] - t[i]) * 1000.0 / (double)g_rtTsFreq);
                g_rtMs[i] = g_rtMs[i] * 0.9f + ms * 0.1f;
            }
            D3D12_RANGE none = { 0, 0 };
            g_rtQrb[a]->Unmap(0, &none);
        }
        rtgi2_read_stats(a);   // RTGI v2 hook: what this slot's last v2 pass counted
        rtgi3_read_stats(a);   // RTGI v3 hook: the same for v3 (+ its camera, its GPU time)
        diag_rt_pass(g_rtSlotTris[a], g_rtgi2Stat[5], g_rtgi2Stat[0], g_rtSkipped);   // diagnostics: GI input spread (photo mode)
        sprintf_s(g_rtStatus, sizeof(g_rtStatus),
            "running: %uk triangles, %ux%u x %d rays | GPU: copy %.2f ms, BLAS+TLAS+world %.2f ms (%s), rays+denoise %.2f ms | "
            "skipped %u | same-frame: %s",
            g_rtSlotTris[a] / 1000, g_rtHw, g_rtHh, g_rtRays, (double)g_rtMs[0], (double)g_rtMs[1],
            g_rtFastBuild ? "fast build" : "fast trace", (double)g_rtMs[2], g_rtSkipped,
            !g_rtSameFrame ? "off" : (g_rtSameState == 1 ? "working" : (g_rtSameState == 2 ? "not possible here" : "waiting")));
        if ((g_rtKickN % 600) == 3)
        {
            char line[420];
            // ADR-0044 B1: how often the bounce read the light without our ambient change (should be every frame)
            sprintf_s(line, sizeof(line), "mgsvcs_core: RT test %s | bounce: captures %ld, radiance with %ld / without %ld",
                g_rtStatus, (long)InterlockedExchange(&g_rtAmbCapRuns, 0), (long)InterlockedExchange(&g_rtRadWith, 0),
                (long)InterlockedExchange(&g_rtRadWithout, 0));
            log_core(line);
        }
    }
    if (n < 3)
    {
        sprintf_s(g_rtStatus, sizeof(g_rtStatus), "running, but no triangles this frame (voxel world on?)");
        return;
    }
    if (FAILED(ctx->QueryInterface(__uuidof(ID3D11DeviceContext4), reinterpret_cast<void**>(&ctx4))) || ctx4 == NULL)
    {
        rt_fail("no ID3D11DeviceContext4 (fence signal / wait)");
        return;
    }
    // --- D3D11: the previous pass is done (normally long since: it ran during the last frame); show it, then reuse the
    // shared inputs. No wait for this frame's pass: the two devices overlap instead of taking turns. ---
    if (g_rtLastOut != 0)
    {
        ctx4->Wait(g_rtFence11, g_rtLastOut);
    }
    if (g_rtLastOut != 0 && !same)   // same-frame: the result is taken just before the shadow passes (rt_before_execute)
    {
        ctx->CopyResource(g_rtShow11, g_rtOut11[(g_rtKickN + 1) % 2]);
        ctx->CopyResource(g_rtShowL11, g_rtOutL11[(g_rtKickN + 1) % 2]);
        ctx->CopyResource(g_rtShowPos11, g_rtPos11);   // still the previous pass's inputs: new ones are copied below
        memcpy(g_rtShowE, g_rtPassE[(g_rtKickN + 1) % 2], sizeof(g_rtShowE));
        rt_s1_take(ctx, (g_rtKickN + 1) % 2);   // cached far sun map hook: what that pass published (into its private copy)
        InterlockedExchange(&g_rtHaveOut, 1);
    }
    if (g_rtPause)
    {
        ctx4->Release();
        sprintf_s(g_rtStatus, sizeof(g_rtStatus), "paused: triangles still collected (%uk this frame), no rays", n / 3000);
        return;
    }
    // --- D3D11: triangles into the shared texture, pixel inputs, signal ---
    {
        ID3D11ComputeShader* oldCs = NULL;
        ID3D11ClassInstance* oldInst[16];
        UINT oldInstN = 16;
        ID3D11Buffer* oldCb = NULL;
        ID3D11ShaderResourceView* oldSrv = NULL;
        ID3D11UnorderedAccessView* oldUav = NULL;
        ID3D11ShaderResourceView* nullSrv = NULL;
        ID3D11UnorderedAccessView* nullUav = NULL;
        UINT pack[4] = { n, 0, 0, 0 };
        ctx->CSGetShader(&oldCs, oldInst, &oldInstN);
        ctx->CSGetConstantBuffers(0, 1, &oldCb);
        ctx->CSGetShaderResources(0, 1, &oldSrv);
        ctx->CSGetUnorderedAccessViews(0, 1, &oldUav);
        ctx->UpdateSubresource(g_rtPackCb, 0, NULL, pack, 0, 0);
        ctx->CSSetShader(g_rtPackCs, NULL, 0);
        ctx->CSSetConstantBuffers(0, 1, &g_rtPackCb);
        ctx->CSSetShaderResources(0, 1, &g_rtSoSrv[k]);
        ctx->CSSetUnorderedAccessViews(0, 1, &g_rtGeomUav, NULL);
        ctx->Dispatch((n + 255) / 256, 1, 1);
        ctx->CSSetUnorderedAccessViews(0, 1, &nullUav, NULL);
        ctx->CSSetShaderResources(0, 1, &nullSrv);
        ctx->CSSetShader(oldCs, oldInstN > 0 ? oldInst : NULL, oldInstN);
        ctx->CSSetConstantBuffers(0, 1, &oldCb);
        ctx->CSSetShaderResources(0, 1, &oldSrv);
        ctx->CSSetUnorderedAccessViews(0, 1, &oldUav, NULL);
        gi_release((IUnknown**)&oldCs);
        for (UINT i = 0; i < oldInstN && i < 16; ++i)
        {
            gi_release((IUnknown**)&oldInst[i]);
        }
        gi_release((IUnknown**)&oldCb);
        gi_release((IUnknown**)&oldSrv);
        gi_release((IUnknown**)&oldUav);
    }
    ctx->CopyResource(g_rtPos11, g_rtIn[k][0]);
    ctx->CopyResource(g_rtNrm11, g_rtIn[k][1]);
    // radiance (bounce): written at the combine; in same-frame mode this frame's is not there yet, so last frame's slot
    ctx->CopyResource(g_rtRad11, g_rtIn[same ? (k + kRtSlots - 1) % kRtSlots : k][2]);
    rt_water_kick(ctx, same ? (k + kRtSlots - 1) % kRtSlots : k);   // water session hook (ADR-0037 amendment 35): the slot's water origins, same rule
    rtgi2_kick11(ctx, same ? (k + kRtSlots - 1) % kRtSlots : k);   // RTGI v2 hook: the slot's albedo / direct light, same rule
    g_rtLampsOk = 0;
    // RT lamps hook (2026-10-20): RTGI v2's light memory uses the lamp memory too (rtgi2_lamps); without the voxel GI the core
    // captures and merges it for us while this is set (lamp_capture, rtlamp_merge)
    InterlockedExchange(&g_rtWantsLamps, (g_rtLamp || (g_rtgi2Lamps && rtgi_gi_live())) ? 1 : 0);   // RTGI v2 / v3 hook
    rt_terrain_kick(ctx);   // terrain heightfield hook (2026-10-21): bake around the slot's origin before the hand-over
    // RT capture census (log only): one frame sampled every 600 passes
    if (g_rtSkipProbe)
    {
        InterlockedExchange(&g_rtSkipProbe, 0);
        rt_skip_report();
    }
    else if ((g_rtKickN % 600) == 300)
    {
        InterlockedExchange(&g_rtSkipProbe, 1);
    }
    if ((g_rtLamp || g_rtWantsLamps) && g_ltBuf != NULL)
    {
        if (g_rtLtTypedSrv == NULL)
        {
            ID3D11Device* dev = NULL;
            ctx->GetDevice(&dev);
            if (dev != NULL)
            {
                D3D11_SHADER_RESOURCE_VIEW_DESC sd = {};
                sd.Format = DXGI_FORMAT_R32G32B32A32_FLOAT;
                sd.ViewDimension = D3D11_SRV_DIMENSION_BUFFER;
                sd.Buffer.NumElements = 768;
                dev->CreateShaderResourceView(g_ltBuf, &sd, &g_rtLtTypedSrv);
                dev->Release();
            }
        }
        if (g_rtLtTypedSrv != NULL)
        {
            ID3D11ComputeShader* oldCs = NULL;
            ID3D11ClassInstance* oldInst[16];
            UINT oldInstN = 16;
            ID3D11Buffer* oldCb = NULL;
            ID3D11ShaderResourceView* oldSrv = NULL;
            ID3D11UnorderedAccessView* oldUav = NULL;
            ID3D11ShaderResourceView* nullSrv = NULL;
            ID3D11UnorderedAccessView* nullUav = NULL;
            UINT pack[4] = { 768, 0, 0, 0 };
            ctx->CSGetShader(&oldCs, oldInst, &oldInstN);
            ctx->CSGetConstantBuffers(0, 1, &oldCb);
            ctx->CSGetShaderResources(0, 1, &oldSrv);
            ctx->CSGetUnorderedAccessViews(0, 1, &oldUav);
            ctx->UpdateSubresource(g_rtPackCb, 0, NULL, pack, 0, 0);
            ctx->CSSetShader(g_rtPackCs, NULL, 0);
            ctx->CSSetConstantBuffers(0, 1, &g_rtPackCb);
            ctx->CSSetShaderResources(0, 1, &g_rtLtTypedSrv);
            ctx->CSSetUnorderedAccessViews(0, 1, &g_rtLampsUav, NULL);
            ctx->Dispatch(3, 1, 1);
            ctx->CSSetUnorderedAccessViews(0, 1, &nullUav, NULL);
            ctx->CSSetShaderResources(0, 1, &nullSrv);
            ctx->CSSetShader(oldCs, oldInstN > 0 ? oldInst : NULL, oldInstN);
            ctx->CSSetConstantBuffers(0, 1, &oldCb);
            ctx->CSSetShaderResources(0, 1, &oldSrv);
            ctx->CSSetUnorderedAccessViews(0, 1, &oldUav, NULL);
            gi_release((IUnknown**)&oldCs);
            for (UINT i = 0; i < oldInstN && i < 16; ++i)
            {
                gi_release((IUnknown**)&oldInst[i]);
            }
            gi_release((IUnknown**)&oldCb);
            gi_release((IUnknown**)&oldSrv);
            gi_release((IUnknown**)&oldUav);
            g_rtLampsOk = 1;
        }
    }
    const UINT64 vIn = ++g_rtFenceVal;
    ctx4->Signal(g_rtFence11, vIn);
    ctx->Flush();   // the D3D12 queue waits on this signal: submit it now
    // --- D3D12: copies, BLAS + TLAS, rays, result into the shared texture ---
    g_rtAlloc[a]->Reset();
    g_rtCl->Reset(g_rtAlloc[a], g_rtPso);
    const UINT q0 = (UINT)a * 4;
    const UINT rows = (n + kRtGeomW - 1) / kRtGeomW;
    g_rtCl->EndQuery(g_rtQh, D3D12_QUERY_TYPE_TIMESTAMP, q0);
    // the shared textures sit in COMMON between the devices; copies promote them to COPY_SOURCE and they decay back. The
    // buffers promote from COMMON on first use and decay at the end of the submission.
    rt_copy_tex_to_buf(g_rtVb, g_rtGeom12, kRtGeomW, rows);
    rt_copy_tex_to_buf(g_rtPosBuf, g_rtPos12, g_rtPitch, g_rtHh + 1);   // + the sun row
    rt_copy_tex_to_buf(g_rtNrmBuf, g_rtNrm12, g_rtPitch, g_rtHh);
    rt_copy_tex_to_buf(g_rtRadBuf, g_rtRad12, g_rtPitch, g_rtHh);
    rt_copy_tex_to_buf(g_rtLampsBuf, g_rtLamps12, 768, 1);
    rt_water_copy12();   // water session hook (ADR-0037 amendment 35): water origins -> t7 (own barrier)
    rtgi2_copy12();      // RTGI v2 hook: albedo / direct light -> its buffer (own barrier)
    rt_terrain_copy12(); // terrain heightfield hook: the grid -> t8 when it changed (own barrier)
    {
        D3D12_RESOURCE_BARRIER b[5] = {
            rt_transition(g_rtVb, D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE),
            rt_transition(g_rtPosBuf, D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE),
            rt_transition(g_rtNrmBuf, D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE),
            rt_transition(g_rtRadBuf, D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE),
            rt_transition(g_rtLampsBuf, D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE) };
        g_rtCl->ResourceBarrier(5, b);
    }
    g_rtCl->EndQuery(g_rtQh, D3D12_QUERY_TYPE_TIMESTAMP, q0 + 1);
    {
        D3D12_RAYTRACING_GEOMETRY_DESC geo = {};
        geo.Type = D3D12_RAYTRACING_GEOMETRY_TYPE_TRIANGLES;
        geo.Flags = D3D12_RAYTRACING_GEOMETRY_FLAG_OPAQUE;
        geo.Triangles.VertexBuffer.StartAddress = g_rtVb->GetGPUVirtualAddress();
        geo.Triangles.VertexBuffer.StrideInBytes = 16;
        geo.Triangles.VertexCount = n;
        geo.Triangles.VertexFormat = DXGI_FORMAT_R32G32B32_FLOAT;
        D3D12_BUILD_RAYTRACING_ACCELERATION_STRUCTURE_DESC bb = {};
        bb.Inputs.Type = D3D12_RAYTRACING_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL;
        bb.Inputs.Flags = g_rtFastBuild ? D3D12_RAYTRACING_ACCELERATION_STRUCTURE_BUILD_FLAG_PREFER_FAST_BUILD :
            D3D12_RAYTRACING_ACCELERATION_STRUCTURE_BUILD_FLAG_PREFER_FAST_TRACE;
        bb.Inputs.DescsLayout = D3D12_ELEMENTS_LAYOUT_ARRAY;
        bb.Inputs.NumDescs = 1;
        bb.Inputs.pGeometryDescs = &geo;
        bb.DestAccelerationStructureData = g_rtBlas->GetGPUVirtualAddress();
        bb.ScratchAccelerationStructureData = g_rtBlasScratch->GetGPUVirtualAddress();
        g_rtCl->BuildRaytracingAccelerationStructure(&bb, 0, NULL);
        D3D12_RESOURCE_BARRIER u = {};
        u.Type = D3D12_RESOURCE_BARRIER_TYPE_UAV;
        u.UAV.pResource = g_rtBlas;
        g_rtCl->ResourceBarrier(1, &u);
        // ---- persistent world (rt_world_cs.hlsl): insert this frame's static triangles, forget stale ones, rebuild its BLAS
        // every few passes. Table positions are world - E0; this pass's are world - E: the world instance is moved by -(E - E0).
        float dE[3] = { 0.0f, 0.0f, 0.0f };
        int worldOn = g_rtWorld && g_rtWPso != NULL && g_rtKickE[3] > 0.5f;
        if (worldOn)
        {
            int clear = 0;
            if (!g_rtE0Valid || fabsf(g_rtKickE[0] - g_rtE0[0]) > 1500.0f || fabsf(g_rtKickE[1] - g_rtE0[1]) > 1500.0f ||
                fabsf(g_rtKickE[2] - g_rtE0[2]) > 1500.0f)
            {
                memcpy(g_rtE0, g_rtKickE, sizeof(g_rtE0));   // new origin (first pass, or 1.5 km away): start empty
                g_rtE0Valid = 1;
                g_rtTabBuilt = 0;
                clear = 1;
            }
            for (int k3 = 0; k3 < 3; ++k3)
            {
                dE[k3] = g_rtKickE[k3] - g_rtE0[k3];
            }
            ++g_rtWorldPass;
            UINT dEb[3];
            memcpy(dEb, dE, sizeof(dEb));
            float radius = g_rtWorldRadius;
            UINT radiusBits = 0;
            memcpy(&radiusBits, &radius, 4);
            g_rtCl->SetPipelineState(g_rtWPso);
            g_rtCl->SetComputeRootSignature(g_rtWRs);
            g_rtCl->SetComputeRootShaderResourceView(0, g_rtVb->GetGPUVirtualAddress());
            g_rtCl->SetComputeRootShaderResourceView(1, g_rtPosBuf->GetGPUVirtualAddress());
            g_rtCl->SetComputeRootUnorderedAccessView(2, g_rtTabV->GetGPUVirtualAddress());
            g_rtCl->SetComputeRootUnorderedAccessView(3, g_rtTabM->GetGPUVirtualAddress());
            D3D12_RESOURCE_BARRIER wu[2] = {};
            wu[0].Type = D3D12_RESOURCE_BARRIER_TYPE_UAV;
            wu[0].UAV.pResource = g_rtTabV;
            wu[1].Type = D3D12_RESOURCE_BARRIER_TYPE_UAV;
            wu[1].UAV.pResource = g_rtTabM;
            for (int mode = clear ? 0 : 1; mode <= 2; ++mode)
            {
                UINT cnt = mode == 1 ? n / 3 : kRtTabCap;
                UINT wc[12] = { (UINT)mode, cnt, g_rtWorldPass, kRtTabCap, dEb[0], dEb[1], dEb[2], radiusBits,
                    (UINT)(g_rtWorldAgeSec * 60.0f), g_rtPitch, g_rtHw, g_rtHh };
                g_rtCl->SetComputeRoot32BitConstants(4, 12, wc, 0);
                g_rtCl->Dispatch((cnt + 255) / 256, 1, 1);
                g_rtCl->ResourceBarrier(2, wu);
            }
            // the table's vertices are read below (its BLAS) and by the ray pass (sun / lamp flags)
            D3D12_RESOURCE_BARRIER tv = rt_transition(g_rtTabV, D3D12_RESOURCE_STATE_UNORDERED_ACCESS,
                D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
            g_rtCl->ResourceBarrier(1, &tv);
            if (!g_rtTabBuilt || ++g_rtTabAge >= (UINT)g_rtWorldRebuild)
            {
                D3D12_RAYTRACING_GEOMETRY_DESC tg = {};
                tg.Type = D3D12_RAYTRACING_GEOMETRY_TYPE_TRIANGLES;
                tg.Flags = D3D12_RAYTRACING_GEOMETRY_FLAG_OPAQUE;
                tg.Triangles.VertexBuffer.StartAddress = g_rtTabV->GetGPUVirtualAddress();
                tg.Triangles.VertexBuffer.StrideInBytes = 16;
                tg.Triangles.VertexCount = kRtTabCap * 3;
                tg.Triangles.VertexFormat = DXGI_FORMAT_R32G32B32_FLOAT;
                D3D12_BUILD_RAYTRACING_ACCELERATION_STRUCTURE_DESC wb = {};
                wb.Inputs.Type = D3D12_RAYTRACING_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL;
                wb.Inputs.Flags = D3D12_RAYTRACING_ACCELERATION_STRUCTURE_BUILD_FLAG_PREFER_FAST_TRACE;
                wb.Inputs.DescsLayout = D3D12_ELEMENTS_LAYOUT_ARRAY;
                wb.Inputs.NumDescs = 1;
                wb.Inputs.pGeometryDescs = &tg;
                wb.DestAccelerationStructureData = g_rtTabBlas->GetGPUVirtualAddress();
                wb.ScratchAccelerationStructureData = g_rtTabScratch->GetGPUVirtualAddress();
                g_rtCl->BuildRaytracingAccelerationStructure(&wb, 0, NULL);
                D3D12_RESOURCE_BARRIER ub = {};
                ub.Type = D3D12_RESOURCE_BARRIER_TYPE_UAV;
                ub.UAV.pResource = g_rtTabBlas;
                g_rtCl->ResourceBarrier(1, &ub);
                g_rtTabBuilt = 1;
                g_rtTabAge = 0;
            }
            g_rtCl->SetPipelineState(g_rtPso);   // back to the ray pass
        }
        // instances: 0 = this frame (identity), 1 = the persistent world (moved by -(E - E0))
        D3D12_RAYTRACING_INSTANCE_DESC insts[2] = {};
        insts[0].Transform[0][0] = insts[0].Transform[1][1] = insts[0].Transform[2][2] = 1.0f;
        insts[0].InstanceMask = 0xFF;
        insts[0].AccelerationStructure = g_rtBlas->GetGPUVirtualAddress();
        insts[1] = insts[0];
        insts[1].InstanceID = 1;
        insts[1].Transform[0][3] = -dE[0];
        insts[1].Transform[1][3] = -dE[1];
        insts[1].Transform[2][3] = -dE[2];
        insts[1].AccelerationStructure = g_rtTabBlas->GetGPUVirtualAddress();
        const UINT nInst = (worldOn && g_rtTabBuilt) ? 2u : 1u;
        {
            void* ip = NULL;
            if (SUCCEEDED(g_rtInstRing[a]->Map(0, NULL, &ip)) && ip != NULL)
            {
                memcpy(ip, insts, sizeof(insts));
                g_rtInstRing[a]->Unmap(0, NULL);
            }
        }
        D3D12_BUILD_RAYTRACING_ACCELERATION_STRUCTURE_DESC tb = {};
        tb.Inputs.Type = D3D12_RAYTRACING_ACCELERATION_STRUCTURE_TYPE_TOP_LEVEL;
        tb.Inputs.DescsLayout = D3D12_ELEMENTS_LAYOUT_ARRAY;
        tb.Inputs.NumDescs = nInst;
        tb.Inputs.InstanceDescs = g_rtInstRing[a]->GetGPUVirtualAddress();
        tb.DestAccelerationStructureData = g_rtTlas->GetGPUVirtualAddress();
        tb.ScratchAccelerationStructureData = g_rtTlasScratch->GetGPUVirtualAddress();
        g_rtCl->BuildRaytracingAccelerationStructure(&tb, 0, NULL);
        u.UAV.pResource = g_rtTlas;
        g_rtCl->ResourceBarrier(1, &u);
    }
    if (rt_lift_dispatch())   // relief lift hook: ray origins above Fox's flat ground (3D ground relief), before any ray
    {
        g_rtCl->SetPipelineState(g_rtPso);
    }
    g_rtCl->EndQuery(g_rtQh, D3D12_QUERY_TYPE_TIMESTAMP, q0 + 2);
    {
        float cone = g_atmoOn ? g_atmo.cone : g_rtSunCone;   // the atmosphere widens the sun in overcast / fog
        UINT coneBits = 0;
        memcpy(&coneBits, &cone, 4);
        float bounce = g_rtBounce ? g_rtBounceGain : 0.0f;
        UINT bounceBits = 0;
        memcpy(&bounceBits, &bounce, 4);
        UINT eBits[3] = { 0, 0, 0 };
        memcpy(eBits, g_rtKickE, sizeof(eBits));
        float leaf = g_rtLeaf;
        UINT leafBits = 0;
        memcpy(&leafBits, &leaf, 4);
        // RTGI v2 / v3 hook: while v2 or v3 gathers the GI, rt_vis_cs traces no sky rays (shadows, R1 and the water rays stay)
        UINT consts[16] = { g_rtPitch, g_rtHw, g_rtHh, rtgi_gi_live() ? 0u : (UINT)g_rtRays, g_rtKickN, rt_sun_rays_const(), coneBits,
            bounceBits, eBits[0], eBits[1], eBits[2], (g_rtLamp && g_rtLampsOk) ? (UINT)g_rtLampRays : 0u, leafBits,
            ((same && g_rtCharCast) ? 1u : 0u) | (g_rtLeafFixed ? 2u : 0u), (g_rtRefl ? 1u : 0u) | (water_rt_on() ? 2u : 0u), 0u };   // [14] bit 1: water rays (water session, amendment 35)
        memcpy(&consts[15], &g_rtReflMaxRough, 4);   // RT stage R1: the highest roughness reflected (rt_vis_cs g_reflMaxRough)
        g_rtCl->SetComputeRootSignature(g_rtRs);
        g_rtCl->SetComputeRootShaderResourceView(0, g_rtTlas->GetGPUVirtualAddress());
        g_rtCl->SetComputeRootShaderResourceView(1, g_rtPosBuf->GetGPUVirtualAddress());
        g_rtCl->SetComputeRootShaderResourceView(2, g_rtNrmBuf->GetGPUVirtualAddress());
        g_rtCl->SetComputeRootShaderResourceView(3, g_rtVb->GetGPUVirtualAddress());
        g_rtCl->SetComputeRootShaderResourceView(4, g_rtRadBuf->GetGPUVirtualAddress());
        g_rtCl->SetComputeRootShaderResourceView(5, g_rtLampsBuf->GetGPUVirtualAddress());
        g_rtCl->SetComputeRootShaderResourceView(6, g_rtTabV->GetGPUVirtualAddress());
        g_rtCl->SetComputeRootUnorderedAccessView(7, g_rtOutBuf->GetGPUVirtualAddress());
        g_rtCl->SetComputeRootUnorderedAccessView(8, g_rtOutLBuf->GetGPUVirtualAddress());
        g_rtCl->SetComputeRoot32BitConstants(9, 16, consts, 0);
        g_rtCl->SetComputeRootUnorderedAccessView(10, g_rtCache->GetGPUVirtualAddress());
        g_rtCl->SetComputeRootShaderResourceView(11, rt_water_buf_va());   // water session hook (ADR-0037 amendment 35): t7 water origins
        g_rtCl->SetComputeRootShaderResourceView(12, rt_terrain_buf_va());   // terrain heightfield hook: t8
        g_rtCl->Dispatch((g_rtHw + 7) / 8, (g_rtHh + 7) / 8, 1);
        rt_s1_kick(g_rtKickE, g_rtKickN % 2);   // cached far sun map hook: one level's jobs + its copy (sets its own pipeline)
        // RTGI v2 hook: the GI half of the output from the v2 passes (already smooth: the denoiser keeps to the shadows)
        const int v2 = rtgi_gi_live();   // RTGI v3 hook: v3 writes the same, already smooth GI half
        // RTGI v2 its own leaf share (rtgi2_leaf): the truth's cards let 20-60 % through; 1 = solid (the far sun rays keep g_rtLeaf)
        UINT leafBits2 = 0;
        memcpy(&leafBits2, &g_rtgi2Leaf, 4);
        rtgi2_dispatch(a, eBits, leafBits2, bounceBits, ((same && g_rtCharCast) ? 1u : 0u) | (g_rtLeafFixed ? 2u : 0u));   // bit 1: rt_leaf_fixed
        rtgi3_dispatch(a, eBits, leafBits2, bounceBits);   // RTGI v3 hook (NOW TESTING): round 3 in v2's place while it is on
        // edge-aware a-trous denoiser (rt_denoise_cs.hlsl): steps 1, 2, 4; shadows only in the first two (sharp edges)
        ID3D12Resource* finM = g_rtOutBuf;
        ID3D12Resource* finL = g_rtOutLBuf;
        if (g_rtDenoise && g_rtDnPso != NULL)
        {
            ID3D12Resource* dstM = g_rtOutBufB;
            ID3D12Resource* dstL = g_rtOutLBufB;
            const UINT steps[3] = { 1, 2, 4 };
            const UINT flags[3] = { v2 ? 2u : 3u, v2 ? 2u : 3u, 1 };
            g_rtCl->SetPipelineState(g_rtDnPso);
            g_rtCl->SetComputeRootSignature(g_rtDnRs);
            for (int p = 0; p < (v2 ? 2 : 3); ++p)
            {
                D3D12_RESOURCE_BARRIER tb[4];
                UINT nb = 0;
                tb[nb++] = rt_transition(finM, D3D12_RESOURCE_STATE_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
                tb[nb++] = rt_transition(finL, D3D12_RESOURCE_STATE_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
                if (p > 0)
                {
                    // the previous pass read these: back to writable (the first pass promotes them from COMMON itself)
                    tb[nb++] = rt_transition(dstM, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
                    tb[nb++] = rt_transition(dstL, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
                }
                g_rtCl->ResourceBarrier(nb, tb);
                UINT dc[8] = { g_rtPitch, g_rtHw, g_rtHh, steps[p], flags[p], 0, 0, 0 };
                g_rtCl->SetComputeRootShaderResourceView(0, g_rtPosBuf->GetGPUVirtualAddress());
                g_rtCl->SetComputeRootShaderResourceView(1, g_rtNrmBuf->GetGPUVirtualAddress());
                g_rtCl->SetComputeRootShaderResourceView(2, finM->GetGPUVirtualAddress());
                g_rtCl->SetComputeRootShaderResourceView(3, finL->GetGPUVirtualAddress());
                g_rtCl->SetComputeRootUnorderedAccessView(4, dstM->GetGPUVirtualAddress());
                g_rtCl->SetComputeRootUnorderedAccessView(5, dstL->GetGPUVirtualAddress());
                g_rtCl->SetComputeRoot32BitConstants(6, 8, dc, 0);
                g_rtCl->Dispatch((g_rtHw + 7) / 8, (g_rtHh + 7) / 8, 1);
                ID3D12Resource* t = finM;
                finM = dstM;
                dstM = t;
                t = finL;
                finL = dstL;
                dstL = t;
            }
        }
        rt_sunhist_dispatch(finM, g_rtKickE);   // steady far shadows hook: the sun half blended with the previous passes
        D3D12_RESOURCE_BARRIER b[2] = {
            rt_transition(finM, D3D12_RESOURCE_STATE_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_COPY_SOURCE),
            rt_transition(g_rtOut12[g_rtKickN % 2], D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_COPY_DEST) };
        g_rtCl->ResourceBarrier(2, b);
        D3D12_TEXTURE_COPY_LOCATION dst = {};
        dst.pResource = g_rtOut12[g_rtKickN % 2];
        dst.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
        D3D12_TEXTURE_COPY_LOCATION src = {};
        src.pResource = finM;
        src.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
        src.PlacedFootprint.Footprint.Format = DXGI_FORMAT_R32G32B32A32_UINT;   // packed halves (rt_vis_cs.hlsl)
        src.PlacedFootprint.Footprint.Width = g_rtPitch;
        src.PlacedFootprint.Footprint.Height = g_rtHh;
        src.PlacedFootprint.Footprint.Depth = 1;
        src.PlacedFootprint.Footprint.RowPitch = g_rtPitch * 16;
        g_rtCl->CopyTextureRegion(&dst, 0, 0, 0, &src, NULL);
        D3D12_RESOURCE_BARRIER back = rt_transition(g_rtOut12[g_rtKickN % 2], D3D12_RESOURCE_STATE_COPY_DEST,
            D3D12_RESOURCE_STATE_COMMON);
        g_rtCl->ResourceBarrier(1, &back);
        D3D12_RESOURCE_BARRIER bl[2] = {
            rt_transition(finL, D3D12_RESOURCE_STATE_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_COPY_SOURCE),
            rt_transition(g_rtOutL12[g_rtKickN % 2], D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_COPY_DEST) };
        g_rtCl->ResourceBarrier(2, bl);
        dst.pResource = g_rtOutL12[g_rtKickN % 2];
        src.pResource = finL;
        src.PlacedFootprint.Footprint.Format = DXGI_FORMAT_R32G32B32A32_UINT;
        src.PlacedFootprint.Footprint.RowPitch = g_rtPitch * 16;
        g_rtCl->CopyTextureRegion(&dst, 0, 0, 0, &src, NULL);
        D3D12_RESOURCE_BARRIER backL = rt_transition(g_rtOutL12[g_rtKickN % 2], D3D12_RESOURCE_STATE_COPY_DEST,
            D3D12_RESOURCE_STATE_COMMON);
        g_rtCl->ResourceBarrier(1, &backL);
    }
    g_rtCl->EndQuery(g_rtQh, D3D12_QUERY_TYPE_TIMESTAMP, q0 + 3);
    g_rtCl->ResolveQueryData(g_rtQh, D3D12_QUERY_TYPE_TIMESTAMP, q0, 4, g_rtQrb[a], 0);
    if (FAILED(g_rtCl->Close()))
    {
        ctx4->Release();
        rt_fail("D3D12 command list rejected");
        return;
    }
    ID3D12CommandList* lists[1] = { g_rtCl };
    g_rtQueue->Wait(g_rtFence12, vIn);
    g_rtQueue->ExecuteCommandLists(1, lists);
    const UINT64 vOut = ++g_rtFenceVal;
    g_rtQueue->Signal(g_rtFence12, vOut);
    g_rtAllocFence[a] = vOut;
    g_rtLastOut = vOut;
    memcpy(g_rtPassE[g_rtKickN % 2], g_rtKickE, sizeof(g_rtKickE));
    if (same)
    {
        g_rtSameOutIdx = (int)(g_rtKickN % 2);
        g_rtSamePending = 1;
    }
    ctx4->Release();
    g_rtSlotTris[a] = n / 3;
    InterlockedExchange(&g_rtSnapTris, (LONG)(n / 3));   // far sun shadow check: for the snapshot's RTSUN line
    memcpy(g_rtSnapE, g_rtKickE, sizeof(g_rtSnapE));
    ++g_rtKickN;
}

// HookExecuteCommandList, immediate context only: create everything once, then one ray pass per handed-over slot.
static void rt_after_execute(ID3D11DeviceContext* ctx)
{
    static int lastMode = -1;
    int mode = ctx != NULL && ctx->GetType() == D3D11_DEVICE_CONTEXT_IMMEDIATE ? (g_rtLive ? (g_rtPause ? 2 : 1) : 0) : lastMode;
    if (mode != lastMode)
    {
        // marks the switch in the log, so the frame rate of each mode can be read from the "watch binds" lines
        char line[120];
        sprintf_s(line, sizeof(line), "mgsvcs_core: RT test mode %s (t=%lu)", mode == 0 ? "off" : (mode == 1 ? "on" : "paused"),
            (unsigned long)GetTickCount());
        log_core(line);
        lastMode = mode;
    }
    if (!g_rtLive || g_rtFailed || ctx == NULL || ctx->GetType() != D3D11_DEVICE_CONTEXT_IMMEDIATE)
    {
        return;
    }
    if (!g_rtReady)
    {
        if (g_rtWantW > 0 && g_rtWantH > 0)
        {
            rt_init(ctx);
        }
        return;
    }
    LONG k = InterlockedExchange(&g_rtKickSlot, -1);
    if (k >= 0)
    {
        rt_kick(ctx, k, (UINT)g_rtKickBytes, 0);
    }
    rt_amb_stats(ctx);
}

// HookExecuteCommandList, immediate context, BEFORE the list runs: a list with our sun / lamp passes takes this frame's ray
// result (the D3D12 pass submitted after the ray-input list); a list with both inputs and shadows makes same-frame impossible.
static void rt_before_execute(ID3D11DeviceContext* ctx, ID3D11CommandList* list)
{
    if (!g_rtSameFrame || !g_rtLive || g_rtFailed || !g_rtReady || ctx == NULL || ctx->GetType() != D3D11_DEVICE_CONTEXT_IMMEDIATE)
    {
        return;
    }
    LONG f = rt_list_flags(list, 0);
    if ((f & kRtPrep) && (f & kRtLight))
    {
        if (InterlockedExchange(&g_rtSameState, 2) != 2)
        {
            log_core("mgsvcs_core: RT same-frame tracing not possible: the ray inputs and the shadow passes are in one command list");
        }
        return;
    }
    if ((f & kRtLight) && g_rtSamePending)
    {
        ID3D11DeviceContext4* ctx4 = NULL;
        if (SUCCEEDED(ctx->QueryInterface(__uuidof(ID3D11DeviceContext4), reinterpret_cast<void**>(&ctx4))) && ctx4 != NULL)
        {
            ctx4->Wait(g_rtFence11, g_rtLastOut);   // GPU-side: the shadow passes wait for this frame's rays
            ctx->CopyResource(g_rtShow11, g_rtOut11[g_rtSameOutIdx]);
            ctx->CopyResource(g_rtShowL11, g_rtOutL11[g_rtSameOutIdx]);
            ctx->CopyResource(g_rtShowPos11, g_rtPos11);
            memcpy(g_rtShowE, g_rtPassE[g_rtSameOutIdx], sizeof(g_rtShowE));
            rt_s1_take(ctx, (UINT)g_rtSameOutIdx);   // cached far sun map hook
            InterlockedExchange(&g_rtHaveOut, 1);
            ctx4->Release();
            if (InterlockedExchange(&g_rtSameState, 1) != 1)
            {
                log_core("mgsvcs_core: RT same-frame tracing working (shadows use this frame's rays)");
            }
        }
        g_rtSamePending = 0;
    }
}

// HookExecuteCommandList, immediate context, AFTER the list ran: the list that held this frame's ray inputs (and no shadow pass)
// starts this frame's ray pass.
static void rt_after_execute_list(ID3D11DeviceContext* ctx, ID3D11CommandList* list)
{
    if (!g_rtSameFrame || !g_rtLive || g_rtFailed || !g_rtReady || g_rtSameState == 2 || ctx == NULL ||
        ctx->GetType() != D3D11_DEVICE_CONTEXT_IMMEDIATE)
    {
        rt_list_flags(list, 1);
        return;
    }
    LONG f = rt_list_flags(list, 1);
    if ((f & kRtPrep) && !(f & kRtLight))
    {
        LONG s = InterlockedExchange(&g_rtSameSlot, -1);
        if (s >= 0)
        {
            LONG used = g_rtSoUsed[s];
            LONG hole = g_rtSoHole[s];
            LONG bytes = used < hole ? used : hole;
            bytes = bytes > (LONG)kRtSoBytes ? (LONG)kRtSoBytes : bytes;
            g_rtKickE[0] = g_rtSlotE[s][0];
            g_rtKickE[1] = g_rtSlotE[s][1];
            g_rtKickE[2] = g_rtSlotE[s][2];
            g_rtKickE[3] = g_rtSlotEValid[s] ? 1.0f : 0.0f;
            rt_kick(ctx, s, (UINT)bytes, 1);
        }
    }
}

// Right after Fox's final blit (the swapchain image is bound): the debug view over the image.
static void rt_view_draw(ID3D11DeviceContext* ctx, UINT w, UINT h)
{
    if (!g_rtLive || g_rtFailed || !g_rtReady || !g_rtHaveOut || w == 0 || h == 0)
    {
        return;
    }
    ID3D11VertexShader* oldVs = NULL;
    ID3D11PixelShader* oldPs = NULL;
    ID3D11InputLayout* oldIl = NULL;
    D3D11_PRIMITIVE_TOPOLOGY oldTopo = D3D11_PRIMITIVE_TOPOLOGY_UNDEFINED;
    ID3D11RasterizerState* oldRs = NULL;
    ID3D11BlendState* oldBs = NULL;
    FLOAT oldBf[4];
    UINT oldMask = 0;
    ID3D11DepthStencilState* oldDss = NULL;
    UINT oldRef = 0;
    D3D11_VIEWPORT oldVp[D3D11_VIEWPORT_AND_SCISSORRECT_OBJECT_COUNT_PER_PIPELINE];
    UINT nvp = D3D11_VIEWPORT_AND_SCISSORRECT_OBJECT_COUNT_PER_PIPELINE;
    ID3D11ShaderResourceView* oldSrv = NULL;
    ID3D11Buffer* oldCb = NULL;
    ctx->VSGetShader(&oldVs, NULL, NULL);
    ctx->PSGetShader(&oldPs, NULL, NULL);
    ctx->IAGetInputLayout(&oldIl);
    ctx->IAGetPrimitiveTopology(&oldTopo);
    ctx->RSGetState(&oldRs);
    ctx->OMGetBlendState(&oldBs, oldBf, &oldMask);
    ctx->OMGetDepthStencilState(&oldDss, &oldRef);
    ctx->RSGetViewports(&nvp, oldVp);
    ctx->PSGetShaderResources(0, 1, &oldSrv);
    ctx->PSGetConstantBuffers(0, 1, &oldCb);
    float vp[4] = { (float)g_rtHw, (float)g_rtHh, g_rtSplit ? 1.0f : 0.0f, (float)g_rtViewSun };
    ID3D11ShaderResourceView* oldT1 = NULL;
    ctx->PSGetShaderResources(1, 1, &oldT1);
    ctx->PSSetShaderResources(1, 1, &g_rtResSrv[1]);
    ctx->UpdateSubresource(g_rtViewCb, 0, NULL, vp, 0, 0);
    D3D11_VIEWPORT v = {};
    v.Width = (float)w;
    v.Height = (float)h;
    v.MaxDepth = 1.0f;
    ctx->VSSetShader(g_rtViewVs, NULL, 0);
    g_origPSSet(ctx, g_rtViewPs, NULL, 0);
    ctx->IASetInputLayout(NULL);
    ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    ctx->RSSetState(g_rtViewRs);
    ctx->OMSetBlendState(g_rtViewBlend, NULL, 0xffffffff);
    ctx->OMSetDepthStencilState(g_rtViewDss, 0);
    ctx->RSSetViewports(1, &v);
    ctx->PSSetShaderResources(0, 1, &g_rtOutSrv);
    ctx->PSSetConstantBuffers(0, 1, &g_rtViewCb);
    DrawFn rawDraw = reinterpret_cast<DrawFn>(find_vtable_orig(g_drawOrig, ctx));
    if (rawDraw != NULL)
    {
        rawDraw(ctx, 3, 0);
    }
    else
    {
        ctx->Draw(3, 0);
    }
    ctx->VSSetShader(oldVs, NULL, 0);
    g_origPSSet(ctx, oldPs, NULL, 0);
    ctx->IASetInputLayout(oldIl);
    ctx->IASetPrimitiveTopology(oldTopo);
    ctx->RSSetState(oldRs);
    ctx->OMSetBlendState(oldBs, oldBf, oldMask);
    ctx->OMSetDepthStencilState(oldDss, oldRef);
    ctx->RSSetViewports(nvp, oldVp);
    ctx->PSSetShaderResources(0, 1, &oldSrv);
    ctx->PSSetShaderResources(1, 1, &oldT1);
    gi_release((IUnknown**)&oldT1);
    ctx->PSSetConstantBuffers(0, 1, &oldCb);
    gi_release((IUnknown**)&oldVs);
    gi_release((IUnknown**)&oldPs);
    gi_release((IUnknown**)&oldIl);
    gi_release((IUnknown**)&oldRs);
    gi_release((IUnknown**)&oldBs);
    gi_release((IUnknown**)&oldDss);
    gi_release((IUnknown**)&oldSrv);
    gi_release((IUnknown**)&oldCb);
}

static void rt_after_blit(ID3D11DeviceContext* ctx)
{
    UINT w = 0;
    UINT h = 0;
    if (g_rtLive && g_rtView && g_rtHaveOut && menu_target_size(ctx, &w, &h))
    {
        rt_view_draw(ctx, w, h);
    }
}

// Near-field pass (amb_after_draw), after its CS and before its blur; b2 scene, b10 sky object, b13 sizes, s0 linear clamp are
// bound by the caller. Writes g_rtResSrv (B, R) for the blur; returns 0 (the blur reads the near field's own) when it did not run.
// An SRV of the resource behind a render target view (Fox's light buffers: a 4-entry cache), NULL when none.
static ID3D11ShaderResourceView* rt_rtv_srv(ID3D11DeviceContext* ctx, ID3D11RenderTargetView* rtv)
{
    ID3D11ShaderResourceView* found = NULL;
    if (rtv == NULL)
    {
        return NULL;
    }
    ID3D11Resource* res = NULL;
    rtv->GetResource(&res);
    for (int i = 0; i < 4 && res != NULL; ++i)
    {
        if (g_rtFoxAmbRes[i] == res)
        {
            found = g_rtFoxAmbSrv[i];
            break;
        }
    }
    if (found == NULL && res != NULL)
    {
        ID3D11Device* dev = NULL;
        ctx->GetDevice(&dev);
        ID3D11ShaderResourceView* srv = NULL;
        // Fox's light buffers are TYPELESS (R16G16B16A16_TYPELESS, plugin snapshots): an SRV needs the format named, so it
        // takes the render target view's (a NULL description failed silently, and with it the bounce capture and the
        // ambient takeover; B3 hangar test 2026-10-14)
        D3D11_RENDER_TARGET_VIEW_DESC rd = {};
        rtv->GetDesc(&rd);
        D3D11_SHADER_RESOURCE_VIEW_DESC sd = {};
        sd.Format = rd.Format;
        sd.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
        sd.Texture2D.MostDetailedMip = rd.ViewDimension == D3D11_RTV_DIMENSION_TEXTURE2D ? rd.Texture2D.MipSlice : 0;
        sd.Texture2D.MipLevels = 1;
        HRESULT hr = E_FAIL;
        if (dev != NULL && rd.ViewDimension == D3D11_RTV_DIMENSION_TEXTURE2D)
        {
            hr = dev->CreateShaderResourceView(res, &sd, &srv);
        }
        if (FAILED(hr) && dev != NULL)
        {
            hr = dev->CreateShaderResourceView(res, NULL, &srv);   // typed resources
        }
        static volatile LONG logged = 0;
        if (InterlockedCompareExchange(&logged, 1, 0) == 0)
        {
            char line[160];
            sprintf_s(line, sizeof(line), "mgsvcs_core: RT: Fox's light buffer as a texture: format %d, view %d, %s", (int)rd.Format,
                (int)rd.ViewDimension, SUCCEEDED(hr) ? "ok" : "FAILED");
            log_core(line);
        }
        if (SUCCEEDED(hr))
        {
            int slot = (int)(g_rtFoxAmbNext++ % 4);
            gi_release((IUnknown**)&g_rtFoxAmbSrv[slot]);
            g_rtFoxAmbRes[slot] = res;   // identity only (the SRV holds the reference)
            g_rtFoxAmbSrv[slot] = srv;
            found = srv;
        }
        gi_release((IUnknown**)&dev);
    }
    gi_release((IUnknown**)&res);
    return found;
}

// ADR-0044 B1 fix: at Fox's ambient upsample, phase 0 right before our ambient pass draws, phase 1 right after it: Fox's ambient
// and our change to it at the ray pixels (rt_rad_cs.hlsl AMB_CAP), so rt_radiance can undo our change for the bounce. The light
// buffer is unbound from the output merger while it is read and bound back after.
static void rt_amb_cap(ID3D11DeviceContext* ctx, int phase)
{
    if (!g_rtLive || !g_rtBounce || g_rtFailed || !g_rtReady || g_rtAmbCapCs == NULL || g_rtAmbCapCb == NULL ||
        g_rtAmbCapTex[0] == NULL)
    {
        return;
    }
    ID3D11RenderTargetView* oldRtv[8] = {};
    ID3D11DepthStencilView* oldDsv = NULL;
    ctx->OMGetRenderTargets(8, oldRtv, &oldDsv);
    ID3D11ShaderResourceView* light = rt_rtv_srv(ctx, oldRtv[0]);
    if (light != NULL)
    {
        ID3D11ComputeShader* oldCs = NULL;
        ID3D11ClassInstance* oldInst[16];
        UINT oldInstN = 16;
        ID3D11Buffer* oldCb[2] = { NULL, NULL };   // b12, b13
        ID3D11ShaderResourceView* oldSrv[3] = { NULL, NULL, NULL };
        ID3D11UnorderedAccessView* oldUav = NULL;
        ID3D11ShaderResourceView* null2[3] = { NULL, NULL, NULL };
        ID3D11UnorderedAccessView* nullUav = NULL;
        ctx->CSGetShader(&oldCs, oldInst, &oldInstN);
        ctx->CSGetConstantBuffers(12, 2, oldCb);
        ctx->CSGetShaderResources(0, 3, oldSrv);
        ctx->CSGetUnorderedAccessViews(0, 1, &oldUav);
        ctx->OMSetRenderTargets(0, NULL, NULL);
        // ADR-0044 A2 step 3: with the deliberate interior lift the bounce gets the physical shade (Fox x the blurred ray ratio,
        // g_nfSrv[3], the one the apply pass just used) instead of Fox's ambient
        int lift = phase != 0 && g_lmLiftNow && g_nfSrv[3] != NULL;
        float cb[4] = { (float)phase, lift ? 1.0f : 0.0f, 0.0f, 0.0f };
        ctx->UpdateSubresource(g_rtAmbCapCb, 0, NULL, cb, 0, 0);
        ID3D11Buffer* cbs[2] = { g_rtAmbCapCb, g_rtSizeCb };   // b12 phase, b13 sizes (first row)
        ID3D11ShaderResourceView* in2[3] = { light, phase != 0 ? g_rtAmbCapSrv[0] : NULL, lift ? g_nfSrv[3] : NULL };
        ctx->CSSetShader(g_rtAmbCapCs, NULL, 0);
        ctx->CSSetConstantBuffers(12, 2, cbs);
        ctx->CSSetShaderResources(0, 3, in2);
        ctx->CSSetUnorderedAccessViews(0, 1, &g_rtAmbCapUav[phase != 0 ? 1 : 0], NULL);
        ctx->Dispatch((g_rtHw + 7) / 8, (g_rtHh + 7) / 8, 1);
        ctx->CSSetUnorderedAccessViews(0, 1, &nullUav, NULL);
        ctx->CSSetShaderResources(0, 3, null2);
        ctx->CSSetShader(oldCs, oldInstN > 0 ? oldInst : NULL, oldInstN);
        ctx->CSSetConstantBuffers(12, 2, oldCb);
        ctx->CSSetShaderResources(0, 3, oldSrv);
        ctx->CSSetUnorderedAccessViews(0, 1, &oldUav, NULL);
        ctx->OMSetRenderTargets(8, oldRtv, oldDsv);
        gi_release((IUnknown**)&oldCs);
        for (UINT i = 0; i < oldInstN && i < 16; ++i)
        {
            gi_release((IUnknown**)&oldInst[i]);
        }
        gi_release((IUnknown**)&oldCb[0]);
        gi_release((IUnknown**)&oldCb[1]);
        gi_release((IUnknown**)&oldSrv[0]);
        gi_release((IUnknown**)&oldSrv[1]);
        gi_release((IUnknown**)&oldSrv[2]);
        gi_release((IUnknown**)&oldUav);
        if (phase != 0)
        {
            g_rtAmbCapTick = GetTickCount();
            InterlockedIncrement(&g_rtAmbCapRuns);
        }
    }
    for (int i = 0; i < 8; ++i)
    {
        gi_release((IUnknown**)&oldRtv[i]);
    }
    gi_release((IUnknown**)&oldDsv);
}

static int rt_resolve(ID3D11DeviceContext* ctx, ID3D11ShaderResourceView* depth, ID3D11ShaderResourceView* normal,
    ID3D11ShaderResourceView* nfB, ID3D11ShaderResourceView* nfR, ID3D11ShaderResourceView* skyMap, UINT hw, UINT hh, int atmoSky)
{
    if (!g_rtLive || !g_rtLight || g_rtFailed || !g_rtReady || !g_rtHaveOut || g_rtResolveCs == NULL || hw != g_rtHw ||
        hh != g_rtHh || depth == NULL || normal == NULL)
    {
        return 0;
    }
    // nfB / nfR NULL: stand-alone (ADR-0044 B1), the ray-traced GI without the voxel band (rt_resolve_cs.hlsl g_rtP2.x)
    // Stand-alone always takes over (ambient = the rays' bounce + the sky they see): multiplying Fox's ambient by a ratio
    // against the open sky darkened shelters twice, since Fox's sheltered ambient (probes) is already darker (B1 test: dark
    // places far too dark).
    const int alone = nfB == NULL || nfR == NULL;
    // S3: with our sky as the sky light, its hand-back to Fox's sky map in bad weather (the visible sky's sky_overcast amount)
    float skyHandBack = 0.0f;
    // S6: our clouds own the sky light (the stand-alone ray GI with the model sky): no hand-back to Fox's weather sky map
    const int s6 = alone && atmoSky && g_cloudShade && clouds_drawing() && g_atmo.day > 0.0f;   // night: as before S6
    if (atmoSky && g_atmoSkyOvercast && g_atmo.known && !s6)
    {
        skyHandBack = atmo_wx_mix(g_atmo, &AtmoWx::overcast);
        skyHandBack = skyHandBack < 0.0f ? 0.0f : (skyHandBack > 1.0f ? 1.0f : skyHandBack);
    }
    g_rtSkyHandBack = skyHandBack;
    // hole fill from the nearest rays (stand-alone only: the voxel band fills its own holes)
    const int pyr = alone && g_rtFillNearest && g_rtPyrLevels > 0;
    g_rtPyrWritten = 0;
    // g_rtP3.x: S3 at night ([lighting] rt_night_sky): Fox's day factor, so the model sky hands back to Fox's sky map at night
    const float dayW = !g_rtNightSky ? 1.0f : (g_atmo.known ? (g_atmo.day < 0.0f ? 0.0f : (g_atmo.day > 1.0f ? 1.0f : g_atmo.day)) : 0.0f);
    float cb[16] = { g_rtShowE[0], g_rtShowE[1], g_rtShowE[2], g_rtShowE[3], g_rtReach, skyMap != NULL ? 1.0f : 0.0f,
        atmoSky ? 1.0f : 0.0f, alone ? 1.0f : (atmoSky ? g_atmoTakeover : 0.0f),   // z: the model sky (t11), w: takeover
        alone ? 1.0f : 0.0f, skyHandBack, pyr ? 1.0f : 0.0f, s6 ? 1.0f : 0.0f,   // y: S3 hand-back, z: fill pyramid, w: S6
        dayW, g_cloudShadeLevel ? 1.0f : 0.0f, 0.0f, 0.0f };   // P3.y: S6 at the game's sky level
    // Fox's ambient for the takeover: the light buffer its ambient upsample just drew (render target 0). It is unbound from the
    // output merger while this pass reads it (a resource bound as a target cannot be read), and bound back after.
    ID3D11RenderTargetView* oldRtv[8] = {};
    ID3D11DepthStencilView* oldDsv = NULL;
    ctx->OMGetRenderTargets(8, oldRtv, &oldDsv);
    ID3D11ShaderResourceView* foxAmb = rt_rtv_srv(ctx, oldRtv[0]);
    if (foxAmb == NULL)
    {
        cb[7] = 0.0f;   // no Fox ambient to divide by: reshape only
    }
    ctx->OMSetRenderTargets(0, NULL, NULL);
    ID3D11ShaderResourceView* in6[6] = { depth, normal, nfB, nfR, g_rtOutSrv, g_rtShowPosSrv };
    ID3D11ShaderResourceView* null6[6] = { NULL, NULL, NULL, NULL, NULL, NULL };
    ID3D11UnorderedAccessView* null3[3] = { NULL, NULL, NULL };
    ID3D11UnorderedAccessView* out3[3] = { g_rtResUav[0], g_rtResUav[1], pyr ? g_rtPyrUav[0] : NULL };
    ctx->UpdateSubresource(g_rtResolveCb, 0, NULL, cb, 0, 0);
    ctx->CSSetConstantBuffers(12, 1, &g_rtResolveCb);
    ctx->CSSetShaderResources(0, 6, in6);
    ctx->CSSetShaderResources(9, 1, &skyMap);
    ctx->CSSetShaderResources(11, 1, &g_atmoStateSrv);
    ctx->CSSetShaderResources(6, 1, &foxAmb);
    ID3D11UnorderedAccessView* oldU2 = NULL;
    ctx->CSGetUnorderedAccessViews(2, 1, &oldU2);
    ID3D11ShaderResourceView* oldT8 = NULL;   // S6: the clouds' ambient
    ctx->CSGetShaderResources(8, 1, &oldT8);
    ID3D11ShaderResourceView* cloudAmb = s6 ? g_cloudAmbShared : NULL;
    ctx->CSSetShaderResources(8, 1, &cloudAmb);
    ctx->CSSetShader(g_rtResolveCs, NULL, 0);
    ctx->CSSetUnorderedAccessViews(0, 3, out3, NULL);
    ctx->Dispatch((hw + 7) / 8, (hh + 7) / 8, 1);
    ctx->CSSetUnorderedAccessViews(0, 3, null3, NULL);
    rtgi2_sky_sh(ctx);   // RTGI v2 hook: this resolve's sky light as SH (its inputs still bound)
    ctx->CSSetUnorderedAccessViews(2, 1, &oldU2, NULL);
    gi_release((IUnknown**)&oldU2);
    ctx->CSSetShaderResources(8, 1, &oldT8);
    gi_release((IUnknown**)&oldT8);
    g_rtPyrWritten = pyr;
    ctx->CSSetShaderResources(0, 6, null6);
    ctx->CSSetShaderResources(9, 1, null6);
    ctx->CSSetShaderResources(11, 1, null6);
    ctx->CSSetShaderResources(6, 1, null6);
    ctx->OMSetRenderTargets(8, oldRtv, oldDsv);
    for (int i = 0; i < 8; ++i)
    {
        gi_release((IUnknown**)&oldRtv[i]);
    }
    gi_release((IUnknown**)&oldDsv);
    g_rtResolveTick = GetTickCount();
    return 1;
}

// At the sun pass (sun_bind, our sun PS bound): b13 + t13/t14 for the ray-traced sun shadow, always something at b13 (zeros = off)
// because our sun PS reads it. rt_sun_unbind after the draw puts Fox's bindings back.
static void rt_sun_bind(ID3D11DeviceContext* ctx)
{
    ID3D11Buffer* cb = NULL;
    rt_mark(ctx, kRtLight);
    // RT stage R2a (g_rtSunFar): w = 1, the rays only past the cascades (the archived g_rtSun, all distances, wins when on)
    const int on = g_rtLive && (g_rtSun || g_rtSunFar) && !g_rtFailed && g_rtReady && g_rtHaveOut && g_rtSunCb != NULL;
    g_rtSunSnapTex[0] = g_rtShow11;
    g_rtSunSnapTex[1] = g_rtShowPos11;
    g_rtSunSnapTex[2] = g_rtGeom11;
    g_rtSunSnapTex[3] = g_rtNrm11;
    if (on)
    {
        float v[8] = { g_rtShowE[0], g_rtShowE[1], g_rtShowE[2], g_rtShowE[3], 1.0f, (float)g_rtHw, (float)g_rtHh,
            g_rtSun ? 0.0f : 1.0f };
        ctx->UpdateSubresource(g_rtSunCb, 0, NULL, v, 0, 0);
        cb = g_rtSunCb;
        memcpy(g_rtSunLastV, v, sizeof(v));
        InterlockedIncrement(&g_rtSunBindOn);
    }
    else
    {
        InterlockedIncrement(&g_rtSunBindOff);
        InterlockedExchange(&g_rtSunWhyOff, (!g_rtLive ? 1 : 0) | (!(g_rtSun || g_rtSunFar) ? 2 : 0) | (g_rtFailed ? 4 : 0) |
            (!g_rtReady ? 8 : 0) | (!g_rtHaveOut ? 16 : 0) | (g_rtSunCb == NULL ? 32 : 0));
    }
    {
        // far sun shadow check (2026-10-21): once a minute, how many sun draws got the ray result and with what b13
        static volatile LONG s_logT = 0;
        const LONG nowT = (LONG)GetTickCount();
        const LONG lastT = s_logT;
        if (nowT - lastT > 60000 && InterlockedCompareExchange(&s_logT, nowT, lastT) == lastT)
        {
            char line[400];
            const LONG nOn = InterlockedExchange(&g_rtSunBindOn, 0);
            const LONG nOff = InterlockedExchange(&g_rtSunBindOff, 0);
            _snprintf_s(line, sizeof(line), _TRUNCATE,
                "mgsvcs_core: RT sun inputs (last minute): %ld sun draws given the ray result, %ld not (last why %ld: 1 rays off, "
                "2 switches off, 4 failed, 8 not ready, 16 no result, 32 no buffer) | b13 E (%.1f %.1f %.1f) w %.0f, on %.0f, "
                "%.0f x %.0f, far only %.0f | t13 %p t14 %p", nOn, nOff, (long)g_rtSunWhyOff, (double)g_rtSunLastV[0],
                (double)g_rtSunLastV[1], (double)g_rtSunLastV[2], (double)g_rtSunLastV[3], (double)g_rtSunLastV[4],
                (double)g_rtSunLastV[5], (double)g_rtSunLastV[6], (double)g_rtSunLastV[7], (void*)g_rtOutSrv,
                (void*)g_rtShowPosSrv);
            log_core(line);
        }
    }
    if (!on)
    {
        if (g_rtSunOffCb == NULL)
        {
            ID3D11Device* dev = NULL;
            ctx->GetDevice(&dev);
            if (dev != NULL)
            {
                const float zero[8] = {};
                D3D11_BUFFER_DESC bd = {};
                bd.ByteWidth = sizeof(zero);
                bd.Usage = D3D11_USAGE_IMMUTABLE;
                bd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
                D3D11_SUBRESOURCE_DATA init = { zero, 0, 0 };
                ID3D11Buffer* nb = NULL;
                if (SUCCEEDED(dev->CreateBuffer(&bd, &init, &nb)) &&
                    InterlockedCompareExchangePointer((PVOID*)&g_rtSunOffCb, nb, NULL) != NULL)
                {
                    nb->Release();   // another thread made it first
                }
                dev->Release();
            }
        }
        cb = g_rtSunOffCb;
    }
    if (cb == NULL)
    {
        return;
    }
    ctx->PSGetConstantBuffers(13, 1, &t_rtSunOldCb);
    ctx->PSGetShaderResources(13, 2, t_rtSunOldSrv);
    ctx->PSGetShaderResources(11, 1, &t_rtSunOldT11);
    ctx->PSGetShaderResources(16, 1, &t_rtSunOldT16);
    ctx->PSGetConstantBuffers(11, 1, &t_rtSunOldB11);
    ctx->PSGetShaderResources(18, 1, &t_rtSunOldT18);
    ctx->PSSetConstantBuffers(13, 1, &cb);
    {
        // ADR-0056 S1: the cached far sun map (sunvis_s1.hlsli; zeros = off, the far rays then answer as before)
        ID3D11Buffer* s1cb = rt_s1_cb(ctx, g_rtLive && !g_rtFailed && g_rtReady && g_rtHaveOut);
        ID3D11ShaderResourceView* s1srv = g_s1Live ? g_s1Srv : NULL;
        ctx->PSSetConstantBuffers(11, 1, &s1cb);
        ctx->PSSetShaderResources(18, 1, &s1srv);
    }
    // ADR-0044 B2: the volumetric clouds' shadow map (sun_light_ps t16; used when its settings say so)
    {
        ID3D11ShaderResourceView* cl = cloud_shadow_valid() ? g_cloudShadowSrv : NULL;
        ctx->PSSetShaderResources(16, 1, &cl);
    }
    // ADR-0030 extended (B): the model's transmittance for the sun's colour (sun_light_ps t11)
    ctx->PSSetShaderResources(11, 1, &g_atmoLutSrv[0]);
    if (on)
    {
        ID3D11ShaderResourceView* in2[2] = { g_rtOutSrv, g_rtShowPosSrv };
        ctx->PSSetShaderResources(13, 2, in2);
    }
    t_rtSunBound = 1;
}

static void rt_sun_unbind(ID3D11DeviceContext* ctx)
{
    if (!t_rtSunBound)
    {
        return;
    }
    t_rtSunBound = 0;
    ctx->PSSetConstantBuffers(13, 1, &t_rtSunOldCb);
    ctx->PSSetShaderResources(13, 2, t_rtSunOldSrv);
    ctx->PSSetShaderResources(11, 1, &t_rtSunOldT11);
    ctx->PSSetShaderResources(16, 1, &t_rtSunOldT16);
    ctx->PSSetConstantBuffers(11, 1, &t_rtSunOldB11);
    ctx->PSSetShaderResources(18, 1, &t_rtSunOldT18);
    gi_release((IUnknown**)&t_rtSunOldT11);
    gi_release((IUnknown**)&t_rtSunOldT16);
    gi_release((IUnknown**)&t_rtSunOldB11);
    gi_release((IUnknown**)&t_rtSunOldT18);
    gi_release((IUnknown**)&t_rtSunOldCb);
    gi_release((IUnknown**)&t_rtSunOldSrv[0]);
    gi_release((IUnknown**)&t_rtSunOldSrv[1]);
}

// At Fox's lighting combine (gi_draw, deferred context): the light leaving every visible surface of this frame (albedo x
// diffuse light) into the slot this frame's prep wrote, for the ray pass's bounce light.
static void rt_radiance(ID3D11DeviceContext* ctx, ID3D11ShaderResourceView* albedo, ID3D11ShaderResourceView* diffuse)
{
    LONG s = g_rtPrepSlot;
    if (!g_rtLive || (!g_rtBounce && !g_rtRefl && !rtgi_gi_live()) || g_rtFailed || !g_rtReady || g_rtRadCs == NULL || s < 0 ||
        albedo == NULL || diffuse == NULL)
    {
        return;
    }
    ID3D11ComputeShader* oldCs = NULL;
    ID3D11ClassInstance* oldInst[16];
    UINT oldInstN = 16;
    ID3D11Buffer* oldCb = NULL;
    ID3D11ShaderResourceView* oldSrv[3] = { NULL, NULL, NULL };
    ID3D11UnorderedAccessView* oldUav = NULL;
    // RT stage R1: the reflective pixels marked for the ray pass (a = roughness), from the game's specular G-buffer (sun pass t1)
    if (g_rtReflMarkCb == NULL)
    {
        ID3D11Device* dev = NULL;
        ctx->GetDevice(&dev);
        if (dev != NULL)
        {
            g_rtReflMarkCb = rt_cb11(dev, 16);
            dev->Release();
        }
    }
    const int mark = g_rtRefl && g_sunMatSrv[0] != NULL && g_rtReflMarkCb != NULL;
    // RTGI v2 hook: the slot's albedo / direct light too (u1), when this frame's ambient capture is there (see capOk below)
    const int capOk = g_rtAmbCapTex[0] != NULL && GetTickCount() - g_rtAmbCapTick < 500;
    const int adOut = rtgi2_rad_bind(ctx, s, capOk);
    if (g_rtReflMarkCb != NULL)
    {
        const float mk[4] = { mark ? 1.0f : 0.0f, g_rtReflMaxRough, adOut ? 1.0f : 0.0f, (adOut & 2) ? 1.0f : 0.0f };   // w: RTGI v3 hook (t5)
        ctx->UpdateSubresource(g_rtReflMarkCb, 0, NULL, mk, 0, 0);
    }
    ID3D11Buffer* oldB12 = NULL;
    ID3D11ShaderResourceView* oldT3 = NULL;
    ctx->CSGetConstantBuffers(12, 1, &oldB12);
    ctx->CSGetShaderResources(3, 1, &oldT3);
    ctx->CSSetConstantBuffers(12, 1, &g_rtReflMarkCb);
    ID3D11ShaderResourceView* spec3 = mark ? g_sunMatSrv[0] : NULL;
    ctx->CSSetShaderResources(3, 1, &spec3);
    // t2: our ambient change of this frame undone (rt_amb_cap), so the bounce reads the light as the game made it
    // The game records its lists on several threads, so this combine may be recorded before that frame's ambient pass: a
    // "captured this frame" flag missed it and the bounce fell back into the feedback (hangar test: shade at 4 % of the
    // reference). The GPU runs the ambient pass's list before the combine's, so the latest capture is always this frame's.
    // (capOk: worked out above, for the RTGI v2 output too)
    ID3D11ShaderResourceView* in2[3] = { albedo, diffuse, capOk ? g_rtAmbCapSrv[1] : NULL };
    InterlockedIncrement(capOk ? &g_rtRadWith : &g_rtRadWithout);
    ID3D11ShaderResourceView* null2[3] = { NULL, NULL, NULL };
    ID3D11UnorderedAccessView* nullUav = NULL;
    ctx->CSGetShader(&oldCs, oldInst, &oldInstN);
    ctx->CSGetConstantBuffers(13, 1, &oldCb);
    ctx->CSGetShaderResources(0, 3, oldSrv);
    ctx->CSGetUnorderedAccessViews(0, 1, &oldUav);
    ctx->CSSetShader(g_rtRadCs, NULL, 0);
    ctx->CSSetConstantBuffers(13, 1, &g_rtSizeCb);   // x,y half res, z,w full res (its first row)
    ctx->CSSetShaderResources(0, 3, in2);
    ctx->CSSetUnorderedAccessViews(0, 1, &g_rtInUav[s][2], NULL);
    ctx->Dispatch((g_rtHw + 7) / 8, (g_rtHh + 7) / 8, 1);
    ctx->CSSetUnorderedAccessViews(0, 1, &nullUav, NULL);
    ctx->CSSetShaderResources(0, 3, null2);
    ctx->CSSetShader(oldCs, oldInstN > 0 ? oldInst : NULL, oldInstN);
    ctx->CSSetConstantBuffers(13, 1, &oldCb);
    ctx->CSSetShaderResources(0, 3, oldSrv);
    ctx->CSSetUnorderedAccessViews(0, 1, &oldUav, NULL);
    gi_release((IUnknown**)&oldCs);
    for (UINT i = 0; i < oldInstN && i < 16; ++i)
    {
        gi_release((IUnknown**)&oldInst[i]);
    }
    gi_release((IUnknown**)&oldCb);
    gi_release((IUnknown**)&oldSrv[0]);
    gi_release((IUnknown**)&oldSrv[1]);
    gi_release((IUnknown**)&oldSrv[2]);
    gi_release((IUnknown**)&oldUav);
    ctx->CSSetConstantBuffers(12, 1, &oldB12);
    ctx->CSSetShaderResources(3, 1, &oldT3);
    gi_release((IUnknown**)&oldB12);
    gi_release((IUnknown**)&oldT3);
    rtgi2_rad_unbind(ctx, adOut);   // RTGI v2 hook
}

// RT stage R1 (ray-traced reflections): at Fox's lighting combine, after rt_radiance: the shown ray pass's reflection rays (the
// lamp output's zw, rt_vis_cs.hlsl) turned into the change to the game's reflection (rt_refl_cs.hlsl), half res, for the
// combine's t23 (as the voxel reflections). Returns the SRV to bind there, or NULL (reflections off / no ray result / inputs
// missing): the caller keeps the voxel reflections or nothing.
static ID3D11ShaderResourceView* rt_refl_resolve(ID3D11DeviceContext* ctx, ID3D11ShaderResourceView* depth,
    ID3D11ShaderResourceView* normal, ID3D11Buffer* sceneCb)
{
    if (!g_rtLive || !g_rtRefl || g_rtFailed || !g_rtReady || !g_rtHaveOut || g_rtReflFailed || depth == NULL || normal == NULL ||
        sceneCb == NULL || g_rtShowLSrv == NULL || g_rtShowPosSrv == NULL || g_rtShowE[3] < 0.5f || g_sunMatSrv[0] == NULL ||
        g_sunMatSrv[1] == NULL || g_sunMatSrv[2] == NULL || g_sunMatSrv[3] == NULL || g_sunLightCopy == NULL ||
        g_rtSizeCb == NULL || g_rtHw == 0 || g_rtHh == 0)
    {
        return NULL;
    }
    ID3D11Device* dev = NULL;
    ctx->GetDevice(&dev);
    if (dev == NULL)
    {
        return NULL;
    }
    if (g_rtReflCs == NULL)
    {
        g_rtReflCs = (ID3D11ComputeShader*)rt_compile11(dev, "rt_refl_cs.hlsl", "cs_5_0", NULL);
        g_rtReflCb = rt_cb11(dev, 32);
        if (g_rtReflCs == NULL || g_rtReflCb == NULL)
        {
            g_rtReflFailed = 1;
            log_core("mgsvcs_core: RT reflections failed (rt_refl_cs.hlsl): the game's reflections stay");
            dev->Release();
            return NULL;
        }
        log_core("mgsvcs_core: RT reflections ready (RT stage R1: one reflection ray per reflective pixel)");
    }
    if (g_rtReflTex == NULL || g_rtReflW != g_rtHw || g_rtReflH != g_rtHh)
    {
        gi_release((IUnknown**)&g_rtReflSrv);
        gi_release((IUnknown**)&g_rtReflUav);
        gi_release((IUnknown**)&g_rtReflTex);
        D3D11_TEXTURE2D_DESC td = {};
        td.Width = g_rtHw;
        td.Height = g_rtHh;
        td.MipLevels = 1;
        td.ArraySize = 1;
        td.Format = DXGI_FORMAT_R16G16B16A16_FLOAT;
        td.SampleDesc.Count = 1;
        td.BindFlags = D3D11_BIND_UNORDERED_ACCESS | D3D11_BIND_SHADER_RESOURCE;
        if (FAILED(dev->CreateTexture2D(&td, NULL, &g_rtReflTex)) ||
            FAILED(dev->CreateUnorderedAccessView(g_rtReflTex, NULL, &g_rtReflUav)) ||
            FAILED(dev->CreateShaderResourceView(g_rtReflTex, NULL, &g_rtReflSrv)))
        {
            gi_release((IUnknown**)&g_rtReflSrv);
            gi_release((IUnknown**)&g_rtReflUav);
            gi_release((IUnknown**)&g_rtReflTex);
            dev->Release();
            return NULL;
        }
        g_rtReflW = g_rtHw;
        g_rtReflH = g_rtHh;
    }
    dev->Release();
    const float cb[8] = { g_rtShowE[0], g_rtShowE[1], g_rtShowE[2], g_rtShowE[3], g_rtReflStrength, g_rtReflMaxRough,
        g_rtReflBlur, 0.0f };
    ctx->UpdateSubresource(g_rtReflCb, 0, NULL, cb, 0, 0);
    ID3D11ComputeShader* oldCs = NULL;
    ID3D11ClassInstance* oldInst[16];
    UINT oldInstN = 16;
    ID3D11Buffer* oldCb[4] = { NULL, NULL, NULL, NULL };   // b2, b11, b12, b13
    ID3D11ShaderResourceView* oldSrv[9] = {};
    ID3D11SamplerState* oldSmp = NULL;
    ID3D11UnorderedAccessView* oldUav = NULL;
    ctx->CSGetShader(&oldCs, oldInst, &oldInstN);
    ctx->CSGetConstantBuffers(2, 1, &oldCb[0]);
    ctx->CSGetConstantBuffers(11, 1, &oldCb[1]);
    ctx->CSGetConstantBuffers(12, 1, &oldCb[2]);
    ctx->CSGetConstantBuffers(13, 1, &oldCb[3]);
    ctx->CSGetShaderResources(0, 9, oldSrv);
    ctx->CSGetSamplers(0, 1, &oldSmp);
    ctx->CSGetUnorderedAccessViews(0, 1, &oldUav);
    ID3D11ShaderResourceView* in9[9] = { depth, normal, g_sunMatSrv[0], g_sunMatSrv[2], g_sunMatSrv[1], g_rtShowLSrv,
        g_rtShowPosSrv, NULL, g_sunMatSrv[3] };
    ID3D11ShaderResourceView* null9[9] = {};
    ID3D11UnorderedAccessView* nullUav = NULL;
    ctx->CSSetShader(g_rtReflCs, NULL, 0);
    ctx->CSSetConstantBuffers(2, 1, &sceneCb);
    ctx->CSSetConstantBuffers(11, 1, &g_sunLightCopy);
    ctx->CSSetConstantBuffers(12, 1, &g_rtReflCb);
    ctx->CSSetConstantBuffers(13, 1, &g_rtSizeCb);   // x,y half res, z,w full res (its first row)
    ctx->CSSetShaderResources(0, 9, in9);
    ctx->CSSetSamplers(0, 1, &g_aoSmp);
    ctx->CSSetUnorderedAccessViews(0, 1, &g_rtReflUav, NULL);
    ctx->Dispatch((g_rtHw + 7) / 8, (g_rtHh + 7) / 8, 1);
    ctx->CSSetUnorderedAccessViews(0, 1, &nullUav, NULL);
    ctx->CSSetShaderResources(0, 9, null9);
    ctx->CSSetShader(oldCs, oldInstN > 0 ? oldInst : NULL, oldInstN);
    ctx->CSSetConstantBuffers(2, 1, &oldCb[0]);
    ctx->CSSetConstantBuffers(11, 1, &oldCb[1]);
    ctx->CSSetConstantBuffers(12, 1, &oldCb[2]);
    ctx->CSSetConstantBuffers(13, 1, &oldCb[3]);
    ctx->CSSetShaderResources(0, 9, oldSrv);
    ctx->CSSetSamplers(0, 1, &oldSmp);
    ctx->CSSetUnorderedAccessViews(0, 1, &oldUav, NULL);
    gi_release((IUnknown**)&oldCs);
    for (UINT i = 0; i < oldInstN && i < 16; ++i)
    {
        gi_release((IUnknown**)&oldInst[i]);
    }
    for (int i = 0; i < 4; ++i)
    {
        gi_release((IUnknown**)&oldCb[i]);
    }
    for (int i = 0; i < 9; ++i)
    {
        gi_release((IUnknown**)&oldSrv[i]);
    }
    gi_release((IUnknown**)&oldSmp);
    gi_release((IUnknown**)&oldUav);
    InterlockedIncrement(&g_rtReflRuns);
    g_rtReflTick = GetTickCount();
    return g_rtReflSrv;
}

// At a lamp draw that uses our lamp PS (lls_draw): b13 + t13..t15 for the ray-traced lamp shadow, always something at b13
// (zeros = off) because the PS reads it; rt_lamp_unbind after the draw puts Fox's bindings back.
static void rt_lamp_bind(ID3D11DeviceContext* ctx)
{
    ID3D11Buffer* cb = NULL;
    rt_mark(ctx, kRtLight);
    const int on = g_rtLive && g_rtLamp && !g_rtFailed && g_rtReady && g_rtHaveOut && g_rtLampCb != NULL && g_ltSrv != NULL;
    if (on)
    {
        float v[8] = { g_rtShowE[0], g_rtShowE[1], g_rtShowE[2], g_rtShowE[3], 1.0f, (float)g_rtHw, (float)g_rtHh, 0.0f };
        ctx->UpdateSubresource(g_rtLampCb, 0, NULL, v, 0, 0);
        cb = g_rtLampCb;
    }
    else
    {
        if (g_rtLampOffCb == NULL)
        {
            ID3D11Device* dev = NULL;
            ctx->GetDevice(&dev);
            if (dev != NULL)
            {
                const float zero[8] = {};
                D3D11_BUFFER_DESC bd = {};
                bd.ByteWidth = sizeof(zero);
                bd.Usage = D3D11_USAGE_IMMUTABLE;
                bd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
                D3D11_SUBRESOURCE_DATA init = { zero, 0, 0 };
                ID3D11Buffer* nb = NULL;
                if (SUCCEEDED(dev->CreateBuffer(&bd, &init, &nb)) &&
                    InterlockedCompareExchangePointer((PVOID*)&g_rtLampOffCb, nb, NULL) != NULL)
                {
                    nb->Release();
                }
                dev->Release();
            }
        }
        cb = g_rtLampOffCb;
    }
    if (cb == NULL)
    {
        return;
    }
    ctx->PSGetConstantBuffers(13, 1, &t_rtLampOldCb);
    ctx->PSGetShaderResources(13, 3, t_rtLampOldSrv);
    ctx->PSSetConstantBuffers(13, 1, &cb);
    if (on)
    {
        ID3D11ShaderResourceView* in3[3] = { g_rtShowLSrv, g_rtShowPosSrv, g_ltSrv };
        ctx->PSSetShaderResources(13, 3, in3);
    }
    t_rtLampBound = 1;
}

static void rt_lamp_unbind(ID3D11DeviceContext* ctx)
{
    if (!t_rtLampBound)
    {
        return;
    }
    t_rtLampBound = 0;
    ctx->PSSetConstantBuffers(13, 1, &t_rtLampOldCb);
    ctx->PSSetShaderResources(13, 3, t_rtLampOldSrv);
    gi_release((IUnknown**)&t_rtLampOldCb);
    for (int i = 0; i < 3; ++i)
    {
        gi_release((IUnknown**)&t_rtLampOldSrv[i]);
    }
}

static float rt_half(unsigned short h)
{
    unsigned int s = (h >> 15) & 1u;
    unsigned int e = (h >> 10) & 31u;
    unsigned int m = h & 1023u;
    float v = e == 0 ? (float)m * (1.0f / 16777216.0f) : (e == 31 ? 65504.0f : ldexpf(1.0f + (float)m / 1024.0f, (int)e - 15));
    return s ? -v : v;
}

// After rt_resolve wrote the fill pyramid's mip 0 (rt_fill_nearest): the coarser levels, each the 2 x 2 mean of the one below
// (rt_fill_pyr_cs.hlsl). Returns the pyramid (all mips) for the FILL_PYRAMID blur at t4, NULL when the fill is off. Uses and
// clears t0 / u0 (the caller binds the blur's own after this).
static ID3D11ShaderResourceView* rt_fill_pyramid(ID3D11DeviceContext* ctx)
{
    if (!g_rtPyrWritten || g_rtPyrCs == NULL || g_rtPyrLevels < 2)
    {
        return NULL;
    }
    g_rtPyrWritten = 0;
    ID3D11ShaderResourceView* nullSrv = NULL;
    ID3D11UnorderedAccessView* nullUav = NULL;
    ctx->CSSetShader(g_rtPyrCs, NULL, 0);
    for (int l = 1; l < g_rtPyrLevels; ++l)
    {
        UINT w = g_rtHw >> l;
        UINT h = g_rtHh >> l;
        w = w < 1 ? 1 : w;
        h = h < 1 ? 1 : h;
        ctx->CSSetShaderResources(0, 1, &nullSrv);
        ctx->CSSetUnorderedAccessViews(0, 1, &g_rtPyrUav[l], NULL);
        ctx->CSSetShaderResources(0, 1, &g_rtPyrSrv[l - 1]);
        ctx->Dispatch((w + 7) / 8, (h + 7) / 8, 1);
    }
    ctx->CSSetShaderResources(0, 1, &nullSrv);
    ctx->CSSetUnorderedAccessViews(0, 1, &nullUav, NULL);
    return g_rtPyrSrvAll;
}

// Immediate context, once a second: statistics of the ambient factor the resolve applied (copy now, read the previous copy).
static void rt_amb_stats(ID3D11DeviceContext* ctx)
{
    static DWORD last = 0;
    DWORD now = GetTickCount();
    if (!g_rtReady || g_rtResTex[1] == NULL || now - last < 1000 || GetTickCount() - g_rtResolveTick > 500)
    {
        return;
    }
    last = now;
    if (g_rtResStage == NULL)
    {
        D3D11_TEXTURE2D_DESC td = {};
        g_rtResTex[1]->GetDesc(&td);
        td.BindFlags = 0;
        td.Usage = D3D11_USAGE_STAGING;
        td.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        td.MiscFlags = 0;
        ID3D11Device* dev = NULL;
        ctx->GetDevice(&dev);
        if (dev == NULL || FAILED(dev->CreateTexture2D(&td, NULL, &g_rtResStage)))
        {
            g_rtResStage = NULL;
        }
        gi_release((IUnknown**)&dev);
        if (g_rtResStage == NULL)
        {
            return;
        }
    }
    if (g_rtResStageFull)
    {
        D3D11_MAPPED_SUBRESOURCE m = {};
        if (SUCCEEDED(ctx->Map(g_rtResStage, 0, D3D11_MAP_READ, D3D11_MAP_FLAG_DO_NOT_WAIT, &m)) && m.pData != NULL)
        {
            std::vector<float> f;
            f.reserve((size_t)g_rtHw * g_rtHh / 16 + 16);
            size_t total = 0;
            for (UINT y = 0; y < g_rtHh; y += 4)
            {
                const unsigned short* row = (const unsigned short*)((const unsigned char*)m.pData + (size_t)y * m.RowPitch);
                for (UINT x = 0; x < g_rtHw; x += 4)
                {
                    const unsigned short* p = row + (size_t)x * 4;
                    float a = rt_half(p[3]);
                    ++total;
                    if (a > 0.01f)
                    {
                        float k = 0.2126f * rt_half(p[0]) + 0.7152f * rt_half(p[1]) + 0.0722f * rt_half(p[2]);
                        f.push_back(1.0f + (k - 1.0f) * (a > 1.0f ? 1.0f : a));
                    }
                }
            }
            ctx->Unmap(g_rtResStage, 0);
            if (!f.empty())
            {
                std::sort(f.begin(), f.end());
                g_rtAmbStats[0] = f[f.size() / 10];
                g_rtAmbStats[1] = f[f.size() / 2];
                g_rtAmbStats[2] = f[f.size() * 9 / 10];
                g_rtAmbStats[3] = total > 0 ? (float)f.size() / (float)total : 0.0f;
                static DWORD lastLog = 0;
                if (now - lastLog > 10000)
                {
                    lastLog = now;
                    char line[220];
                    sprintf_s(line, sizeof(line), "mgsvcs_core: RT ambient factor vs Fox: p10 %.2f median %.2f p90 %.2f, covered %.0f%% "
                        "(physical ambient %.2f, sky level %.2f, correction %.2f)", (double)g_rtAmbStats[0], (double)g_rtAmbStats[1],
                        (double)g_rtAmbStats[2], (double)(g_rtAmbStats[3] * 100.0f), (double)g_atmoTakeover, (double)g_atmoBalance,
                        (double)g_atmoPhysMul);
                    log_core(line);
                }
            }
        }
    }
    ctx->CopyResource(g_rtResStage, g_rtResTex[1]);
    g_rtResStageFull = 1;
}
