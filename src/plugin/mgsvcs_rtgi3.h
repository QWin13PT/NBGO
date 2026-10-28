// RTGI v3 in game, step V3-2 (ADR-0058, 2026-10-22; [lighting] rtgi3, NOW TESTING, OFF by default): round 3 of the offline
// redesign (analysis/rtgi_v3_design.md sections 9-10) at its Balanced preset, in place of RTGI v2's passes while it is on, so
// the two can be A/B'd in game. Surface probes fixed in the world (each visible surface's light gathered 16 rays at a time and
// kept), the light volume (5 boxes round the camera) where no probe is ready yet and on moving characters, and the contact pass
// for corners. Offline (corrected truth, six snapshots) Balanced placed the light at or above v2 everywhere, stood still and
// walked 10-100x steadier, and cost 6.8-10.0 ms against v2's 8.1-21.9 ms on the RTX 4060 Laptop.
// Shaders: src/shaders/custom/rtgi3_cs.hlsl (D3D12, one .cso per pass; tools/build_plugin.bat -> mgsvcs_shaders\rtgi3_<Pass>.cso).
//
// It reuses RTGI v2's inputs (mgsvcs_rtgi2.h: the albedo / direct texture per pixel, the sky light SH in the extra row; they run
// while either version is on: rtgi_gi_live) and writes v2's output: the GI half of the ray output in v2's layout
// (Rtgi3Resolve3 with g_flags bit 26). The D3D11 resolve, apply, takeover, the denoiser (shadows only) and everything else stay
// as they are. For now every pass runs on the ray frame, 2-3 frames behind the screen, and rt_resolve reprojects the result as
// it does v2's; step V3-2b moves the contact pass and the resolve to D3D11 on the current frame.
// Moving characters: rt_rad_cs.hlsl marks the pixels where Fox's object velocity (the DLAA velocity map, g_dlaaVelSrv) is set
// (the AD texture's w); with [lighting] rtgi3_objects they make no surface probe and take the volume + the contact pass. The
// velocity map also marks wind-swayed trees (FINDINGS: DLAA velocity view), which then take the volume too (HYPOTHESIS: a little
// less accurate there, as round 1 was).
// The buffers (~300 MB of video memory at 2560 x 1440) are made the first time the switch is on (one hitch), and kept.
//
// Per frame (hooks in mgsvcs_rt.h, each marked "RTGI v3 hook"): rtgi3_dispatch right after rtgi2_dispatch (v2 skips itself
// while v3 runs), rtgi3_read_stats with v2's. Included from mgsvcs_rt.h after mgsvcs_rtgi2.h.
#pragma once

#include <climits>
#include <cmath>

// Balanced (tools/rtgi3_compare.py PRESETS["balanced"] on tests/rt/rtgi3_offline.cpp's defaults)
static const UINT kRtgi3Boxes = 5;
static const UINT kRtgi3N[3] = { 24, 12, 24 };
static const UINT kRtgi3PerBox = 24 * 12 * 24;
static const UINT kRtgi3Total = kRtgi3Boxes * kRtgi3PerBox;
static const UINT kRtgi3Rays = 32;                                       // volume rays per probe update
static const float kRtgi3Intervals[kRtgi3Boxes] = { 8, 16, 24, 32, 48 };   // passes between a box's probe updates
static const float kRtgi3S0 = 0.25f;                                     // box 0's spacing (m), x 3 per box
static const UINT kRtgi3S3Words = (1u << 19) * 20u + (1u << 16) * 8u + (1u << 20);   // rtgi3_surface.hlsli
static const UINT kRtgi3PCap = 1u << 18;                                 // rtgi3_sprobe.hlsli kPCap
static const UINT kRtgi3MaxAge = 600;                                    // passes an unused cell / probe keeps its slot
static const UINT kRtgi3RbStats = 0, kRtgi3RbCam = 1024, kRtgi3RbTime = 1040, kRtgi3RbBytes = 1056;

struct Rtgi3Cb   // rtgi3_cs.hlsl Rtgi3Params (tests/rt/rtgi3_offline.cpp Cb)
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
static_assert(sizeof(Rtgi3Cb) == 312, "rtgi3_cs.hlsl Rtgi3Params");

enum
{
    kRtgi3Clear,
    kRtgi3SurfWrite,
    kRtgi3SurfResolve,
    kRtgi3ProbeTrace,
    kRtgi3ProbeBlend,
    kRtgi3PTouch,
    kRtgi3PNorm,
    kRtgi3PTrace,
    kRtgi3PFilter,
    kRtgi3PBlend,
    kRtgi3ContactW,
    kRtgi3NearFilter,
    kRtgi3Resolve3,
    kRtgi3Passes
};
static const char* const kRtgi3Names[kRtgi3Passes] = { "Rtgi3Clear", "Rtgi3SurfWrite", "Rtgi3SurfResolve", "Rtgi3ProbeTrace",
    "Rtgi3ProbeBlend", "Rtgi3PTouch", "Rtgi3PNorm", "Rtgi3PTrace", "Rtgi3PFilter", "Rtgi3PBlend", "Rtgi3ContactW",
    "Rtgi3NearFilter", "Rtgi3Resolve3" };

static RtSerializeRsFn g_rtgi3SerRs = NULL;   // from rt_init (rtgi3_setup); the buffers come on first use
static int g_rtgi3Tried = 0;
static ID3D12RootSignature* g_rtgi3Rs = NULL;
static ID3D12PipelineState* g_rtgi3Pso[kRtgi3Passes] = {};
// the light volume
static ID3D12Resource* g_rtgi3Irr = NULL;
static ID3D12Resource* g_rtgi3Dist = NULL;
static ID3D12Resource* g_rtgi3State = NULL;
static ID3D12Resource* g_rtgi3RayOut = NULL;
// the surface memory, the surface probes (keys + state, records), the statistics
static ID3D12Resource* g_rtgi3Surf = NULL;
static ID3D12Resource* g_rtgi3PMeta = NULL;
static ID3D12Resource* g_rtgi3PData = NULL;
static ID3D12Resource* g_rtgi3Stats = NULL;
static ID3D12Resource* g_rtgi3Dummy = NULL;
// per pixel: the contact pass (A), its smoothing (B), its local means (C), the result (kept: the contact pass reads it)
static ID3D12Resource* g_rtgi3NA[2] = {};
static ID3D12Resource* g_rtgi3NB[2] = {};
static ID3D12Resource* g_rtgi3NC[2] = {};
static ID3D12Resource* g_rtgi3Fin = NULL;
// per allocator slot: the parameters, the volume's probe list, the readback (statistics, the camera, two timestamps)
static ID3D12Resource* g_rtgi3CbUp[kRtSlots] = {};
static ID3D12Resource* g_rtgi3ListUp[kRtSlots] = {};
static void* g_rtgi3CbMap[kRtSlots] = {};
static UINT* g_rtgi3ListMap[kRtSlots] = {};
static ID3D12Resource* g_rtgi3Rb[kRtSlots] = {};
static ID3D12QueryHeap* g_rtgi3Qh = NULL;
static int g_rtgi3Ran[kRtSlots] = {};
static float g_rtgi3PassE[kRtSlots][3] = {};
// the CPU's volume schedule (tests/rt/rtgi3_offline.cpp): which global probe each slot holds, a round-robin pointer per box
static std::vector<int> g_rtgi3SlotG;
static std::vector<UINT> g_rtgi3Stamp;
static UINT g_rtgi3Rr[kRtgi3Boxes] = {};
static int g_rtgi3Org[kRtgi3Boxes][3] = {};
static int g_rtgi3OrgOk = 0;
static double g_rtgi3Cam[3] = { 0, 0, 0 };   // the camera of the last pass read back (world); E until then
static int g_rtgi3CamOk = 0;
static UINT g_rtgi3LastPass = 0;             // the last pass v3 ran in
static UINT g_rtgi3Epoch = 1;                // rtgi3_cs.hlsl g_epoch: a new one = the surface memory and probes start empty
static UINT g_rtgi3Stat[8] = {};             // last read: probes touched, made, volume probes, pixels without light, no slot, objects
static float g_rtgi3Ms = 0.0f;
// (g_rtgi3, g_rtgi3Objects, g_rtgi3Ok, g_rtgi3Tick, g_rtgi3Status: mgsvcs_lightmodel.h, for the menu and the INI)

static int rtgi3_live(void)
{
    return g_rtgi3 && g_rtgi3Ok && g_rtgi2Ok && g_rtLight && !g_rtFailed;
}

// rt_radiance (via rtgi2_rad_bind): Fox's object velocity for rt_rad_cs.hlsl's t5 while v3 runs and wants it (NULL = none: every
// pixel takes the probes). The DLAA velocity grab (mgsvcs_core.cpp) keeps the view; it runs while DLAA is on (the default).
static ID3D11ShaderResourceView* rtgi3_object_srv(void)
{
    return (rtgi3_live() && g_rtgi3Objects) ? (ID3D11ShaderResourceView*)g_dlaaVelSrv : NULL;
}

// rt_init: only the root-signature serializer for later; the buffers and pipelines are made on first use (rtgi3_make)
static void rtgi3_setup(RtSerializeRsFn serializeRs)
{
    g_rtgi3SerRs = serializeRs;
}

static void rtgi3_fail_status(const char* why)
{
    char line[300];
    _snprintf_s(line, sizeof(line), _TRUNCATE, "mgsvcs_core: RTGI v3 not available (%s): RTGI v2 runs", why ? why : "?");
    log_core(line);
    _snprintf_s(g_rtgi3Status, sizeof(g_rtgi3Status), _TRUNCATE, "not available (%s): RTGI v2 runs", why ? why : "?");
}

// The first pass with the switch on (the ray pass's thread): every buffer and pipeline. Not fatal: without it RTGI v2 runs.
static void rtgi3_make(void)
{
    g_rtgi3Tried = 1;
    const char* why = NULL;
    do
    {
        if (g_rt12 == NULL || g_rtgi3SerRs == NULL)
        {
            why = "no D3D12 device";
            break;
        }
        if (!g_rtgi2Ok)
        {
            why = "needs RTGI v2's inputs, which did not start (see its status)";
            break;
        }
        const D3D12_RESOURCE_FLAGS uav = D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;
        const UINT64 pxBytes = (UINT64)g_rtPitch * g_rtHh * 16;
        auto mk = [&](UINT64 bytes) { return rt_buf12(bytes, D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_STATE_COMMON, uav); };
        // created zeroed (= empty), kept for the session
        g_rtgi3Irr = mk((UINT64)kRtgi3Total * 36 * 16);
        g_rtgi3Dist = mk((UINT64)kRtgi3Total * 196 * 4);
        g_rtgi3State = mk((UINT64)kRtgi3Total * 32);
        g_rtgi3RayOut = mk((UINT64)kRtgi3Total * kRtgi3Rays * 16);
        g_rtgi3Surf = mk((UINT64)kRtgi3S3Words * 4);
        g_rtgi3PMeta = mk((UINT64)kRtgi3PCap * 17u * 4u);
        g_rtgi3PData = mk((UINT64)kRtgi3PCap * 17u * 16u);
        g_rtgi3Stats = mk(1024);
        g_rtgi3Dummy = mk(256);
        g_rtgi3Fin = mk(pxBytes);
        int ok = g_rtgi3Irr && g_rtgi3Dist && g_rtgi3State && g_rtgi3RayOut && g_rtgi3Surf && g_rtgi3PMeta && g_rtgi3PData &&
            g_rtgi3Stats && g_rtgi3Dummy && g_rtgi3Fin;
        for (int k = 0; k < 2 && ok; ++k)
        {
            g_rtgi3NA[k] = mk(pxBytes);
            g_rtgi3NB[k] = mk(pxBytes);
            g_rtgi3NC[k] = mk(pxBytes);
            ok = g_rtgi3NA[k] && g_rtgi3NB[k] && g_rtgi3NC[k];
        }
        for (int s = 0; s < kRtSlots && ok; ++s)
        {
            g_rtgi3CbUp[s] = rt_buf12(512, D3D12_HEAP_TYPE_UPLOAD, D3D12_RESOURCE_STATE_GENERIC_READ, D3D12_RESOURCE_FLAG_NONE);
            g_rtgi3ListUp[s] = rt_buf12((UINT64)kRtgi3Total * 4, D3D12_HEAP_TYPE_UPLOAD, D3D12_RESOURCE_STATE_GENERIC_READ,
                D3D12_RESOURCE_FLAG_NONE);
            g_rtgi3Rb[s] = rt_buf12(kRtgi3RbBytes, D3D12_HEAP_TYPE_READBACK, D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_FLAG_NONE);
            ok = g_rtgi3CbUp[s] && g_rtgi3ListUp[s] && g_rtgi3Rb[s];
            // upload buffers stay mapped (written by the CPU only once their slot's pass is done: rt_kick waits for that)
            D3D12_RANGE none = { 0, 0 };
            ok = ok && SUCCEEDED(g_rtgi3CbUp[s]->Map(0, &none, &g_rtgi3CbMap[s])) &&
                SUCCEEDED(g_rtgi3ListUp[s]->Map(0, &none, (void**)&g_rtgi3ListMap[s]));
        }
        if (!ok)
        {
            why = "D3D12 buffers (out of video memory?)";
            break;
        }
        D3D12_QUERY_HEAP_DESC qd = {};
        qd.Type = D3D12_QUERY_HEAP_TYPE_TIMESTAMP;
        qd.Count = 2 * kRtSlots;
        if (FAILED(g_rt12->CreateQueryHeap(&qd, IID_PPV_ARGS(&g_rtgi3Qh))))
        {
            why = "timestamp queries";
            break;
        }
        // root signature (as the offline harness): b0 parameters (CBV), b1 4 constants, t0..t10, u0..u12, t11..t13, u13 = 62 DWORDs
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
        D3D12_ROOT_SIGNATURE_DESC rsd = {};
        rsd.NumParameters = 30;
        rsd.pParameters = rp;
        ID3DBlob* rsBlob = NULL;
        ID3DBlob* rsErr = NULL;
        int rsOk = SUCCEEDED(g_rtgi3SerRs(&rsd, D3D_ROOT_SIGNATURE_VERSION_1, &rsBlob, &rsErr)) &&
            SUCCEEDED(g_rt12->CreateRootSignature(0, rsBlob->GetBufferPointer(), rsBlob->GetBufferSize(), IID_PPV_ARGS(&g_rtgi3Rs)));
        gi_release((IUnknown**)&rsBlob);
        gi_release((IUnknown**)&rsErr);
        if (!rsOk)
        {
            why = "root signature";
            break;
        }
        for (int k = 0; k < kRtgi3Passes; ++k)
        {
            char path[160];
            _snprintf_s(path, sizeof(path), _TRUNCATE, "mgsvcs_shaders\\rtgi3_%s.cso", kRtgi3Names[k]);
            std::vector<char> cso;
            D3D12_COMPUTE_PIPELINE_STATE_DESC pd = {};
            pd.pRootSignature = g_rtgi3Rs;
            if (!rt_read_binary(path, &cso))
            {
                why = "a pass's .cso is missing (tools\\build_plugin.bat builds them with dxc)";
                break;
            }
            pd.CS.pShaderBytecode = cso.data();
            pd.CS.BytecodeLength = cso.size();
            if (FAILED(g_rt12->CreateComputePipelineState(&pd, IID_PPV_ARGS(&g_rtgi3Pso[k]))))
            {
                why = "a pass's pipeline";
                break;
            }
        }
        if (why != NULL)
        {
            break;
        }
        g_rtgi3SlotG.assign((size_t)kRtgi3Total * 3, INT_MIN);
        g_rtgi3Stamp.assign(kRtgi3Total, 0u);
        g_rtgi3Ok = 1;
    } while (0);
    if (!g_rtgi3Ok)
    {
        rtgi3_fail_status(why);
        return;
    }
    char line[300];
    _snprintf_s(line, sizeof(line), _TRUNCATE, "mgsvcs_core: RTGI v3 ready (round 3 Balanced: surface probes, %u-probe light "
        "volume in %u boxes, contact pass; ~%u MB)", kRtgi3Total, kRtgi3Boxes, (UINT)(((UINT64)kRtgi3Total * (576 + 784 + 32 +
        kRtgi3Rays * 16) + (UINT64)kRtgi3S3Words * 4 + (UINT64)kRtgi3PCap * 17 * 20 + (UINT64)g_rtPitch * g_rtHh * 16 * 7) >> 20));
    log_core(line);
    _snprintf_s(g_rtgi3Status, sizeof(g_rtgi3Status), _TRUNCATE, "ready");
}

// rt_kick, when allocator slot a comes round again: what its last v3 pass counted, its camera, its GPU time
static void rtgi3_read_stats(int a)
{
    if (!g_rtgi3Ran[a] || g_rtgi3Rb[a] == NULL)
    {
        return;
    }
    g_rtgi3Ran[a] = 0;
    BYTE* p = NULL;
    D3D12_RANGE rr = { 0, kRtgi3RbBytes };
    if (FAILED(g_rtgi3Rb[a]->Map(0, &rr, (void**)&p)) || p == NULL)
    {
        return;
    }
    const UINT* s = (const UINT*)(p + kRtgi3RbStats);
    g_rtgi3Stat[0] = s[14];   // surface probes touched (kStPTouched)
    g_rtgi3Stat[1] = s[15];   // ... made (kStPMade)
    g_rtgi3Stat[2] = s[0];    // volume probes updated (kStProbes)
    g_rtgi3Stat[3] = s[13];   // pixels neither probes nor the volume hold (kStNoProbe: the resolve's hole fill takes them)
    g_rtgi3Stat[4] = s[8];    // cells / probes that found no free slot (kStNoSlot)
    g_rtgi3Stat[5] = s[26];   // pixels on moving objects (kStObj)
    const float* cam = (const float*)(p + kRtgi3RbCam);
    if (cam[3] > 0.5f && cam[0] == cam[0] && fabsf(cam[0]) < 1e5f && fabsf(cam[2]) < 1e5f)
    {
        for (int k = 0; k < 3; ++k)
        {
            g_rtgi3Cam[k] = (double)g_rtgi3PassE[a][k] + (double)cam[k];
        }
        g_rtgi3CamOk = 1;
    }
    const UINT64* t = (const UINT64*)(p + kRtgi3RbTime);
    if (t[1] > t[0])
    {
        float ms = (float)((double)(t[1] - t[0]) * 1000.0 / (double)g_rtTsFreq);
        g_rtgi3Ms = g_rtgi3Ms > 0.0f ? g_rtgi3Ms * 0.9f + ms * 0.1f : ms;
    }
    D3D12_RANGE none = { 0, 0 };
    g_rtgi3Rb[a]->Unmap(0, &none);
    _snprintf_s(g_rtgi3Status, sizeof(g_rtgi3Status), _TRUNCATE,
        "running: %.2f ms on the GPU | surface probes %u touched (%u new) | volume %u probes updated | %u pixels on moving "
        "objects%s | %u pixels without light (hole fill)%s", (double)g_rtgi3Ms, g_rtgi3Stat[0], g_rtgi3Stat[1], g_rtgi3Stat[2],
        g_rtgi3Stat[5], !g_rtgi3Objects ? " (off: they take the probes)" : (g_dlaaVelSrv == NULL ? " (no velocity map: DLAA off?)" : ""),
        g_rtgi3Stat[3], g_rtgi3Stat[4] ? " | some found no free slot" : "");
    if ((g_rtKickN % 600) == 5)
    {
        char line[400];
        _snprintf_s(line, sizeof(line), _TRUNCATE, "mgsvcs_core: RTGI v3 %s", g_rtgi3Status);
        log_core(line);
    }
}

// the volume's list for this pass (tests/rt/rtgi3_offline.cpp): per box, the slots whose probe changed (the box moved with the
// camera) first, then the oldest round-robin, up to the box's share (its probes / its update interval)
static UINT rtgi3_schedule(UINT pass, const double cam[3], int org[kRtgi3Boxes][4], UINT* list)
{
    UINT count = 0;
    for (UINT b = 0; b < kRtgi3Boxes; ++b)
    {
        const double s = (double)kRtgi3S0 * pow(3.0, (double)b);
        for (int a = 0; a < 3; ++a)
        {
            org[b][a] = (int)floor(cam[a] / s) - (int)(kRtgi3N[a] / 2u);
        }
        org[b][3] = 0;
    }
    for (UINT b = 0; b < kRtgi3Boxes; ++b)
    {
        const UINT quota = (UINT)ceil(kRtgi3PerBox / (double)kRtgi3Intervals[b]);
        UINT added = 0;
        const int moved = !g_rtgi3OrgOk || org[b][0] != g_rtgi3Org[b][0] || org[b][1] != g_rtgi3Org[b][1] ||
            org[b][2] != g_rtgi3Org[b][2];
        for (UINT sl = 0; sl < kRtgi3PerBox && moved; ++sl)
        {
            // the global probe slot sl holds now (toroidal: rtgi3_volume.hlsli Rtgi3Expected)
            const UINT sx = sl % kRtgi3N[0], t = sl / kRtgi3N[0], sz = t % kRtgi3N[2], sy = t / kRtgi3N[2];
            const int sv[3] = { (int)sx, (int)sy, (int)sz };
            int g[3];
            for (int a = 0; a < 3; ++a)
            {
                int m = (sv[a] - org[b][a]) % (int)kRtgi3N[a];
                m = m < 0 ? m + (int)kRtgi3N[a] : m;
                g[a] = org[b][a] + m;
            }
            const size_t p = (size_t)b * kRtgi3PerBox + sl;
            if (g_rtgi3SlotG[p * 3] != g[0] || g_rtgi3SlotG[p * 3 + 1] != g[1] || g_rtgi3SlotG[p * 3 + 2] != g[2])
            {
                list[count++] = (UINT)p;
                g_rtgi3Stamp[p] = pass;
                g_rtgi3SlotG[p * 3] = g[0];
                g_rtgi3SlotG[p * 3 + 1] = g[1];
                g_rtgi3SlotG[p * 3 + 2] = g[2];
                ++added;
            }
        }
        for (UINT visited = 0; visited < kRtgi3PerBox && added < quota; ++visited)
        {
            const UINT sl = g_rtgi3Rr[b];
            g_rtgi3Rr[b] = (g_rtgi3Rr[b] + 1u) % kRtgi3PerBox;
            const size_t p = (size_t)b * kRtgi3PerBox + sl;
            if (g_rtgi3Stamp[p] == pass)
            {
                continue;
            }
            list[count++] = (UINT)p;
            g_rtgi3Stamp[p] = pass;
            ++added;
        }
        for (int a = 0; a < 3; ++a)
        {
            g_rtgi3Org[b][a] = org[b][a];
        }
    }
    g_rtgi3OrgOk = 1;
    return count;
}

// rt_kick, D3D12 side, right after rtgi2_dispatch (which skips itself while v3 runs): the round-3 passes, in the offline
// harness's order and with its Balanced settings. They write the GI half of g_rtOutBuf (left as a UAV for the denoiser).
// a = the allocator slot; eBits = the ray frame's origin E; leafBits = the leaf share (rtgi2_leaf, as v2); bounceBits = the
// bounce strength (0 with the bounce off, as v2).
static void rtgi3_dispatch(int a, const UINT eBits[3], UINT leafBits, UINT bounceBits)
{
    g_rtgi3Ran[a] = 0;
    if (g_rtgi3 && !g_rtgi3Tried && g_rtgi2Ok && g_rtLight && !g_rtFailed)
    {
        rtgi3_make();
    }
    if (!rtgi3_live())
    {
        return;
    }
    const UINT pass = g_rtKickN;
    // back on after more than the memory's age limit off: the light kept is stale (another place, another hour), so the surface
    // memory and the probes start empty (a new key set; the old slots are all free to reuse by then)
    if (g_rtgi3LastPass != 0 && pass - g_rtgi3LastPass > kRtgi3MaxAge)
    {
        ++g_rtgi3Epoch;
    }
    g_rtgi3LastPass = pass;
    float E[3];
    memcpy(E, eBits, sizeof(E));
    double cam[3] = { E[0], E[1], E[2] };   // E = the eye snapped to 8 m until a pass's camera is read back
    if (g_rtgi3CamOk)
    {
        memcpy(cam, g_rtgi3Cam, sizeof(cam));
    }
    Rtgi3Cb cb = {};
    cb.listCount = rtgi3_schedule(pass, cam, cb.org, g_rtgi3ListMap[a]);
    cb.pitch = g_rtPitch;
    cb.w = g_rtHw;
    cb.h = g_rtHh;
    cb.pass = pass;
    memcpy(cb.E, E, sizeof(cb.E));
    cb.expo = 0.0f;   // in game: from Fox's exposure (extra row 18, rtgi3_cs.hlsl Rtgi3Expo)
    for (int k = 0; k < 3; ++k)
    {
        cb.n[k] = kRtgi3N[k];
    }
    cb.boxes = kRtgi3Boxes;
    cb.s0 = kRtgi3S0;
    cb.mult = 3.0f;
    cb.band = 2.0f;
    cb.nearScale = 1.0f;
    cb.rays = kRtgi3Rays;
    cb.nearRays = 4;
    // the harness's round 3 at Balanced: leaves by where they are (rt_leaf_fixed), lamps for unseen surfaces, strict screen hits
    // (rtgi2_strict), the game's front = DXR's back (VERIFIED on every snapshot), the contact pass, relocation, the surface
    // memory fed by a quarter of the pixels a pass, coarse albedo, (round 2's 12 / 13, as the harness sets them), the direction
    // term, the contact pass against its own local mean, a hit's light from its one probe cell, the probe touch on half the
    // pixels a pass; bit 26 the output in v2's layout, bit 27 moving objects on the volume
    cb.flags = (g_rtLeafFixed ? 1u : 0u) | ((g_rtgi2Lamps && rtgi2_lamps_ok()) ? 2u : 0u) | (g_rtgi2Strict ? 4u : 0u) | 8u | 16u |
        32u | 64u | 128u | 4096u | 8192u | 16384u | 65536u | 4194304u | 8388608u | 67108864u |
        ((g_rtgi3Objects && g_dlaaVelSrv != NULL) ? 134217728u : 0u);
    cb.hyst = 0.97f;
    cb.distHyst = 0.95f;
    cb.change = 0.4f;
    cb.changeH = 0.5f;
    cb.normalBias = 0.1f;
    cb.viewBias = 0.3f;
    memcpy(&cb.leaf, &leafBits, 4);
    memcpy(&cb.bounce, &bounceBits, 4);
    cb.bleed = 1.0f;
    cb.albMax = 0.9f;
    cb.rayClamp = 0.0f;
    cb.maxDistMul = 1.5f * 1.7320508f;
    cb.maxAge = kRtgi3MaxAge;
    cb.relocN = 8;
    cb.minFront = 0.1f;
    cb.insideShare = 0.25f;
    cb.round = 3;
    cb.spTile = 8;
    cb.spRays = 4;
    cb.spAdaptRays = 1;
    cb.spShare = 2;
    cb.spBase = ((g_rtHw + 7) / 8) * ((g_rtHh + 7) / 8);
    cb.facePow = 2.0f;
    cb.contactK = 0.0715f;
    cb.pS0 = 1.0f / 128.0f;
    cb.pK = 0.0143f;
    cb.pLevels = 12;
    cb.pHyst = 0.98f;
    cb.pRcK = 2.0f;
    cb.pBudget = 20480;
    cb.pThick = 0.5f;
    cb.pSlices = 3;
    cb.pLoops = 1;
    cb.pDirK = 0.5f;
    memcpy(g_rtgi3CbMap[a], &cb, sizeof(cb));
    memcpy(g_rtgi3PassE[a], E, sizeof(E));

    // every v3 buffer starts the submission in COMMON (buffers decay at the end of each one)
    Rtgi2Buf nA0 = { g_rtgi3NA[0], D3D12_RESOURCE_STATE_COMMON };
    Rtgi2Buf nA1 = { g_rtgi3NA[1], D3D12_RESOURCE_STATE_COMMON };
    Rtgi2Buf nB0 = { g_rtgi3NB[0], D3D12_RESOURCE_STATE_COMMON };
    Rtgi2Buf nB1 = { g_rtgi3NB[1], D3D12_RESOURCE_STATE_COMMON };
    Rtgi2Buf nC0 = { g_rtgi3NC[0], D3D12_RESOURCE_STATE_COMMON };
    Rtgi2Buf nC1 = { g_rtgi3NC[1], D3D12_RESOURCE_STATE_COMMON };
    Rtgi2Buf st = { g_rtgi3Stats, D3D12_RESOURCE_STATE_COMMON };
    {
        ID3D12Resource* rw[] = { g_rtgi3Irr, g_rtgi3Dist, g_rtgi3State, g_rtgi3RayOut, g_rtgi3Surf, g_rtgi3PMeta, g_rtgi3PData,
            g_rtgi3Dummy, g_rtgi3Fin };
        D3D12_RESOURCE_BARRIER tb[16];
        UINT nb = 0;
        for (ID3D12Resource* r : rw)
        {
            tb[nb++] = rt_transition(r, D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
        }
        // rt_vis_cs.hlsl wrote g_rtOutBuf (the sun visibility, which the resolve keeps): finish that first
        tb[nb].Type = D3D12_RESOURCE_BARRIER_TYPE_UAV;
        tb[nb].Flags = D3D12_RESOURCE_BARRIER_FLAG_NONE;
        tb[nb].UAV.pResource = g_rtOutBuf;
        ++nb;
        g_rtCl->ResourceBarrier(nb, tb);
    }
    rtgi2_to(&nA0, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
    rtgi2_to(&nA1, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
    rtgi2_to(&nB0, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
    rtgi2_to(&nB1, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
    rtgi2_to(&nC0, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
    rtgi2_to(&nC1, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
    rtgi2_to(&st, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
    g_rtCl->EndQuery(g_rtgi3Qh, D3D12_QUERY_TYPE_TIMESTAMP, (UINT)a * 2);

    ID3D12Resource* const pos = g_rtPosBuf;   // a harmless SRV for the inputs a pass does not read
    g_rtCl->SetComputeRootSignature(g_rtgi3Rs);
    g_rtCl->SetComputeRootConstantBufferView(0, g_rtgi3CbUp[a]->GetGPUVirtualAddress());
    g_rtCl->SetComputeRootShaderResourceView(2, g_rtTlas->GetGPUVirtualAddress());
    g_rtCl->SetComputeRootShaderResourceView(3, g_rtPosBuf->GetGPUVirtualAddress());
    g_rtCl->SetComputeRootShaderResourceView(4, g_rtNrmBuf->GetGPUVirtualAddress());
    g_rtCl->SetComputeRootShaderResourceView(5, g_rtVb->GetGPUVirtualAddress());
    g_rtCl->SetComputeRootShaderResourceView(6, g_rtgi2ADBuf->GetGPUVirtualAddress());
    g_rtCl->SetComputeRootShaderResourceView(7, (g_rtLampsBuf != NULL ? g_rtLampsBuf : pos)->GetGPUVirtualAddress());   // t5 lamps
    g_rtCl->SetComputeRootShaderResourceView(8, g_rtTabV->GetGPUVirtualAddress());
    g_rtCl->SetComputeRootShaderResourceView(9, g_rtgi3ListUp[a]->GetGPUVirtualAddress());
    g_rtCl->SetComputeRootShaderResourceView(12, pos->GetGPUVirtualAddress());   // t10 round 2's screen probes: unused
    g_rtCl->SetComputeRootUnorderedAccessView(13, g_rtgi3Irr->GetGPUVirtualAddress());
    g_rtCl->SetComputeRootUnorderedAccessView(14, g_rtgi3Dist->GetGPUVirtualAddress());
    g_rtCl->SetComputeRootUnorderedAccessView(15, g_rtgi3State->GetGPUVirtualAddress());
    g_rtCl->SetComputeRootUnorderedAccessView(16, g_rtgi3RayOut->GetGPUVirtualAddress());
    g_rtCl->SetComputeRootUnorderedAccessView(17, g_rtgi3Surf->GetGPUVirtualAddress());
    g_rtCl->SetComputeRootUnorderedAccessView(20, g_rtgi3Fin->GetGPUVirtualAddress());
    g_rtCl->SetComputeRootUnorderedAccessView(21, g_rtgi3Stats->GetGPUVirtualAddress());
    g_rtCl->SetComputeRootUnorderedAccessView(22, g_rtgi3Dummy->GetGPUVirtualAddress());   // u9 / u10 round 2's: unused
    g_rtCl->SetComputeRootUnorderedAccessView(23, g_rtgi3Dummy->GetGPUVirtualAddress());
    g_rtCl->SetComputeRootUnorderedAccessView(24, g_rtgi3PMeta->GetGPUVirtualAddress());
    g_rtCl->SetComputeRootUnorderedAccessView(25, g_rtgi3PData->GetGPUVirtualAddress());
    g_rtCl->SetComputeRootShaderResourceView(28, pos->GetGPUVirtualAddress());   // t13 debug only
    g_rtCl->SetComputeRootUnorderedAccessView(29, g_rtOutBuf->GetGPUVirtualAddress());
    // one pass: t8 / t9 inputs, u5 / u6 outputs (NULL = something harmless of the right kind; only the contact pass, its
    // smoothing and the resolve read or write them), t11 / t12, mode / step / epoch, then a UAV barrier on everything
    auto run = [&](int k, ID3D12Resource* t8, ID3D12Resource* t9, ID3D12Resource* u5, ID3D12Resource* u6, ID3D12Resource* t11,
                   ID3D12Resource* t12, UINT mode, UINT step, UINT gx, UINT gy) {
        UINT c[4] = { mode, step, 0u, g_rtgi3Epoch };
        g_rtCl->SetPipelineState(g_rtgi3Pso[k]);
        g_rtCl->SetComputeRoot32BitConstants(1, 4, c, 0);
        g_rtCl->SetComputeRootShaderResourceView(10, (t8 ? t8 : pos)->GetGPUVirtualAddress());
        g_rtCl->SetComputeRootShaderResourceView(11, (t9 ? t9 : pos)->GetGPUVirtualAddress());
        g_rtCl->SetComputeRootUnorderedAccessView(18, (u5 ? u5 : g_rtgi3Dummy)->GetGPUVirtualAddress());
        g_rtCl->SetComputeRootUnorderedAccessView(19, (u6 ? u6 : g_rtgi3Dummy)->GetGPUVirtualAddress());
        g_rtCl->SetComputeRootShaderResourceView(26, (t11 ? t11 : pos)->GetGPUVirtualAddress());
        g_rtCl->SetComputeRootShaderResourceView(27, (t12 ? t12 : pos)->GetGPUVirtualAddress());
        if (gx > 0 && gy > 0)
        {
            g_rtCl->Dispatch(gx, gy, 1);
        }
        D3D12_RESOURCE_BARRIER u = {};
        u.Type = D3D12_RESOURCE_BARRIER_TYPE_UAV;
        u.UAV.pResource = NULL;   // every UAV access
        g_rtCl->ResourceBarrier(1, &u);
    };
    const UINT gx = (g_rtHw + 7) / 8, gy = (g_rtHh + 7) / 8;
    // the surface memory (this pass's pixels), the volume (the listed probes)
    run(kRtgi3Clear, NULL, NULL, NULL, NULL, NULL, NULL, 0, 0, 1, 1);
    run(kRtgi3SurfWrite, NULL, NULL, NULL, NULL, NULL, NULL, 0, 0, gx, gy);
    run(kRtgi3SurfResolve, NULL, NULL, NULL, NULL, NULL, NULL, 0, 0, (1u << 20) / 64u, 1);
    run(kRtgi3ProbeTrace, NULL, NULL, NULL, NULL, NULL, NULL, 0, 0, cb.listCount, 1);
    run(kRtgi3ProbeBlend, NULL, NULL, NULL, NULL, NULL, NULL, 0, 0, cb.listCount, 1);
    // the surface probes: touched by the pixels, settled, traced, shared, blended
    run(kRtgi3PTouch, NULL, NULL, NULL, NULL, NULL, NULL, 0, 0, gx, gy);
    run(kRtgi3PNorm, NULL, NULL, NULL, NULL, NULL, NULL, 0, 0, 256, kRtgi3PCap / 64u / 256u);
    run(kRtgi3PTrace, NULL, NULL, NULL, NULL, NULL, NULL, 0, 0, 256, kRtgi3PCap / 4u / 256u);
    run(kRtgi3PFilter, NULL, NULL, NULL, NULL, NULL, NULL, 0, 0, 256, kRtgi3PCap / 64u / 256u);
    run(kRtgi3PBlend, NULL, NULL, NULL, NULL, NULL, NULL, 0, 0, 256, kRtgi3PCap / 64u / 256u);
    // the contact pass (world-fixed directions) -> A; smoothed (a-trous 1, 2; 3 x 3 at Balanced) A -> B -> A; its local means
    // (a-trous 4, 8, 3 x 3) A -> B -> C
    run(kRtgi3ContactW, NULL, NULL, nA0.r, nA1.r, NULL, NULL, 0, 0, gx, gy);
    rtgi2_to(&nA0, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
    rtgi2_to(&nA1, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
    run(kRtgi3NearFilter, nA0.r, nA1.r, nB0.r, nB1.r, NULL, NULL, 1, 1, gx, gy);
    rtgi2_to(&nB0, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
    rtgi2_to(&nB1, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
    rtgi2_to(&nA0, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
    rtgi2_to(&nA1, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
    run(kRtgi3NearFilter, nB0.r, nB1.r, nA0.r, nA1.r, NULL, NULL, 1, 2, gx, gy);
    rtgi2_to(&nA0, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
    rtgi2_to(&nA1, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
    rtgi2_to(&nB0, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
    rtgi2_to(&nB1, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
    run(kRtgi3NearFilter, nA0.r, nA1.r, nB0.r, nB1.r, NULL, NULL, 1, 4, gx, gy);
    rtgi2_to(&nB0, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
    rtgi2_to(&nB1, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
    run(kRtgi3NearFilter, nB0.r, nB1.r, nC0.r, nC1.r, NULL, NULL, 1, 8, gx, gy);
    rtgi2_to(&nC0, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
    rtgi2_to(&nC1, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
    rtgi2_to(&nB0, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
    rtgi2_to(&nB1, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
    // each pixel: its probes (+ the contact pass), the volume where none is ready or on moving objects -> g_rtOutBuf (v2's layout)
    run(kRtgi3Resolve3, nA0.r, nA1.r, nB0.r, nB1.r, nC0.r, nC1.r, 0, 0, gx, gy);
    g_rtCl->EndQuery(g_rtgi3Qh, D3D12_QUERY_TYPE_TIMESTAMP, (UINT)a * 2 + 1);
    // the readback of slot a: the statistics, this pass's camera (extra row 6: camera - E), the two timestamps
    rtgi2_to(&st, D3D12_RESOURCE_STATE_COPY_SOURCE);
    g_rtCl->CopyBufferRegion(g_rtgi3Rb[a], kRtgi3RbStats, g_rtgi3Stats, 0, 1024);
    {
        D3D12_RESOURCE_BARRIER b = rt_transition(g_rtPosBuf, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE,
            D3D12_RESOURCE_STATE_COPY_SOURCE);
        g_rtCl->ResourceBarrier(1, &b);
        g_rtCl->CopyBufferRegion(g_rtgi3Rb[a], kRtgi3RbCam, g_rtPosBuf, ((UINT64)g_rtHh * g_rtPitch + 6) * 16, 16);
        b = rt_transition(g_rtPosBuf, D3D12_RESOURCE_STATE_COPY_SOURCE, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
        g_rtCl->ResourceBarrier(1, &b);
    }
    g_rtCl->ResolveQueryData(g_rtgi3Qh, D3D12_QUERY_TYPE_TIMESTAMP, (UINT)a * 2, 2, g_rtgi3Rb[a], kRtgi3RbTime);
    g_rtgi3Ran[a] = 1;
    g_rtgi3Tick = GetTickCount();
}
