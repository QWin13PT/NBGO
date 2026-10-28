// RTGI v2 in game (ADR-0042 RT stage, 2026-10-20; [lighting] rtgi2, NOW TESTING, on; RTGI v1's gather archived): the ray pass's
// GI half from screen probes (G2) fed by the light memory v2 (G1) with contact rays (G3). Designed and scored offline against a
// path-traced truth on three snapshots (analysis/rtgi_v2.md: the shed 45 -> 96 % of the light placed within 25 %, the truth's
// warm bounce colour, less flicker than the v1 gather; outdoors unchanged). Shaders: src/shaders/custom/rtgi_v2_cs.hlsl (D3D12,
// one .cso per pass), rt_rad_cs.hlsl (u1: albedo + direct per pixel), rt_prep_cs.hlsl (extra row: sun colour, sky SH),
// rt_resolve_cs.hlsl (RTGI_SKY_SH: the resolve's own sky light as SH).
//
// Per frame (hooks in mgsvcs_rt.h, each marked "RTGI v2 hook"):
//   combine        rt_radiance: rt_rad_cs also writes the slot's albedo / direct texture (rtgi2_rad_bind)
//   resolve        rt_resolve: the sky light SH into a small buffer (rtgi2_sky_sh), read by the next prep
//   prep           rt_prep: binds that buffer (t2); rt_prep_cs writes it and the sun colour into the extra row
//   kick (D3D11)   the slot's albedo / direct into the shared texture (rtgi2_kick11)
//   kick (D3D12)   copy it into a buffer (rtgi2_copy12); after rt_vis_cs (sky rays off while v2 runs: consts[3] = 0) the v2
//                  passes (rtgi2_dispatch) write the GI half of the ray output; the denoiser then filters only the shadows
// Everything else (the D3D11 resolve, sky model, S3 / S6, the takeover, R1, the water rays, the shadows) is unchanged.
// Included from mgsvcs_rt.h after its helpers (rt_buf12, rt_shared_tex, rt_tex11, rt_compile11, rt_read_binary).
#pragma once

static D3D12_RESOURCE_BARRIER rt_transition(ID3D12Resource* r, D3D12_RESOURCE_STATES a, D3D12_RESOURCE_STATES b);   // mgsvcs_rt.h
static int rtgi3_live(void);                               // mgsvcs_rtgi3.h (RTGI v3 hook: it reuses v2's inputs and output)
static ID3D11ShaderResourceView* rtgi3_object_srv(void);   // mgsvcs_rtgi3.h: Fox's object velocity for rt_rad_cs t5, or NULL

// the lamp memory (g_rtLampsBuf, rt_kick) holds this pass's lamps: the light memory may use them for its unseen cells
static int rtgi2_lamps_ok(void)
{
    return g_rtLampsOk && g_rtLampsBuf != NULL;
}

static const UINT kRtgi2CacheCap = 1u << 19;     // rtgi_v2_cs.hlsl kRtgiCacheCap (48 MB)
static const UINT kRtgi2CacheStride = 24u;       // rtgi_cache.hlsli kRtgiCacheStride
static const UINT kRtgi2Tile = 8u;               // probe tile (half-res pixels)
static const UINT kRtgi2Rec = 6u;                // float4 per probe (rtgi_v2_cs.hlsl kRec)
static const UINT kRtgi2MaxAge = 300u;           // passes an unused cell keeps its slot (~5 s; 30 s filled the memory in game)

// D3D11
static ID3D11Texture2D* g_rtgi2InAD[kRtSlots] = {};          // per slot: albedo / direct (written at the combine)
static ID3D11UnorderedAccessView* g_rtgi2InADUav[kRtSlots] = {};
static ID3D11Texture2D* g_rtgi2AD11 = NULL;                  // shared
static ID3D11Buffer* g_rtgi2Sh = NULL;                       // the sky light SH (10 float4)
static ID3D11UnorderedAccessView* g_rtgi2ShUav = NULL;
static ID3D11ShaderResourceView* g_rtgi2ShSrv = NULL;
static ID3D11ComputeShader* g_rtgi2ShCs = NULL;
static __declspec(thread) ID3D11ShaderResourceView* t_rtgi2OldT4 = NULL;
static __declspec(thread) ID3D11UnorderedAccessView* t_rtgi2OldU1 = NULL;
static __declspec(thread) ID3D11ShaderResourceView* t_rtgi2OldT5 = NULL;
// D3D12
static ID3D12Resource* g_rtgi2AD12 = NULL;
static ID3D12Resource* g_rtgi2ADBuf = NULL;
static ID3D12Resource* g_rtgi2Cache = NULL;
static ID3D12Resource* g_rtgi2Probe[2] = { NULL, NULL };
static ID3D12Resource* g_rtgi2NearBuf[2] = { NULL, NULL };
static ID3D12Resource* g_rtgi2Scratch = NULL;
static ID3D12Resource* g_rtgi2Stats = NULL;
static ID3D12Resource* g_rtgi2Dummy = NULL;
static ID3D12Resource* g_rtgi2StatsRb[kRtSlots] = {};
static int g_rtgi2Ran[kRtSlots] = {};
static ID3D12RootSignature* g_rtgi2Rs = NULL;
enum
{
    kRtgi2Clear,
    kRtgi2CacheWrite,
    kRtgi2CacheResolve,
    kRtgi2ProbePlace,
    kRtgi2ProbeCover,
    kRtgi2ProbeTrace,
    kRtgi2ProbeFilter,
    kRtgi2Near,
    kRtgi2NearFilter,
    kRtgi2Interp,
    kRtgi2Relight,
    kRtgi2Passes
};
static const char* const kRtgi2Names[kRtgi2Passes] = { "RtgiClear", "RtgiCacheWrite", "RtgiCacheResolve", "RtgiProbePlace",
    "RtgiProbeCover", "RtgiProbeTrace", "RtgiProbeFilter", "RtgiNear", "RtgiNearFilter", "RtgiInterp", "RtgiRelight" };
static ID3D12PipelineState* g_rtgi2Pso[kRtgi2Passes] = {};
static UINT g_rtgi2Stat[8] = {};          // last read: cells, used, relit, made by rays, no slot, adaptive probes, fallback pixels
// (g_rtgi2Ok, g_rtgi2Tick, g_rtgi2Status: mgsvcs_lightmodel.h, for the menu)

static int rtgi2_live(void)
{
    return g_rtgi2 && g_rtgi2Ok && g_rtLight && !g_rtFailed;
}

// RTGI v2 or v3 writes the GI half of the ray output (RTGI v3 hook, mgsvcs_rtgi3.h: v3 reuses v2's inputs and its output
// layout): v2's inputs run (albedo / direct per pixel, the sky light SH), rt_vis_cs traces no sky rays, the denoiser keeps to
// the shadows
static int rtgi_gi_live(void)
{
    return rtgi2_live() || rtgi3_live();
}

static void rtgi2_sizes(UINT* tilesX, UINT* tilesY, UINT* subX, UINT* subY)
{
    *tilesX = (g_rtHw + kRtgi2Tile - 1) / kRtgi2Tile;
    *tilesY = (g_rtHh + kRtgi2Tile - 1) / kRtgi2Tile;
    *subX = (g_rtHw + kRtgi2Tile / 2 - 1) / (kRtgi2Tile / 2);
    *subY = (g_rtHh + kRtgi2Tile / 2 - 1) / (kRtgi2Tile / 2);
}

// Once, at the end of rt_init (both devices made). Not fatal: without it RTGI v1 runs.
static void rtgi2_init(ID3D11Device* dev, ID3D11Device5* d5, RtSerializeRsFn serializeRs)
{
    char line[300];
    const char* why = NULL;
    do
    {
        for (int s = 0; s < kRtSlots; ++s)
        {
            g_rtgi2InAD[s] = rt_tex11(dev, g_rtPitch, g_rtHh, D3D11_BIND_UNORDERED_ACCESS | D3D11_BIND_SHADER_RESOURCE,
                DXGI_FORMAT_R32G32B32A32_UINT);
            if (g_rtgi2InAD[s] == NULL || FAILED(dev->CreateUnorderedAccessView(g_rtgi2InAD[s], NULL, &g_rtgi2InADUav[s])))
            {
                why = "albedo / direct textures (D3D11)";
                break;
            }
        }
        if (why != NULL)
        {
            break;
        }
        g_rtgi2AD12 = rt_shared_tex(d5, g_rtPitch, g_rtHh, D3D12_RESOURCE_FLAG_NONE, &g_rtgi2AD11, DXGI_FORMAT_R32G32B32A32_UINT);
        if (g_rtgi2AD12 == NULL || g_rtgi2AD11 == NULL)
        {
            why = "shared albedo / direct texture";
            break;
        }
        {
            D3D11_BUFFER_DESC bd = {};
            bd.ByteWidth = 10 * 16;
            bd.Usage = D3D11_USAGE_DEFAULT;
            bd.BindFlags = D3D11_BIND_UNORDERED_ACCESS | D3D11_BIND_SHADER_RESOURCE;
            bd.MiscFlags = D3D11_RESOURCE_MISC_BUFFER_STRUCTURED;
            bd.StructureByteStride = 16;
            const float zero[40] = {};
            D3D11_SUBRESOURCE_DATA init = { zero, 0, 0 };
            if (FAILED(dev->CreateBuffer(&bd, &init, &g_rtgi2Sh)) ||
                FAILED(dev->CreateUnorderedAccessView(g_rtgi2Sh, NULL, &g_rtgi2ShUav)) ||
                FAILED(dev->CreateShaderResourceView(g_rtgi2Sh, NULL, &g_rtgi2ShSrv)))
            {
                why = "sky SH buffer";
                break;
            }
        }
        g_rtgi2ShCs = (ID3D11ComputeShader*)rt_compile11(dev, "rt_resolve_cs.hlsl", "cs_5_0", "RTGI_SKY_SH");
        if (g_rtgi2ShCs == NULL)
        {
            why = "rt_resolve_cs.hlsl (RTGI_SKY_SH)";
            break;
        }
        UINT tilesX, tilesY, subX, subY;
        rtgi2_sizes(&tilesX, &tilesY, &subX, &subY);
        const UINT64 maxProbes = (UINT64)tilesX * tilesY + (UINT64)subX * subY;
        const UINT64 pxBytes = (UINT64)g_rtPitch * g_rtHh * 16;
        const D3D12_RESOURCE_FLAGS uav = D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;
        g_rtgi2ADBuf = rt_buf12(pxBytes, D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_FLAG_NONE);
        g_rtgi2Cache = rt_buf12((UINT64)kRtgi2CacheCap * kRtgi2CacheStride * 4, D3D12_HEAP_TYPE_DEFAULT,
            D3D12_RESOURCE_STATE_COMMON, uav);   // created zeroed (= empty), kept for the session
        g_rtgi2Probe[0] = rt_buf12(maxProbes * kRtgi2Rec * 16, D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_STATE_COMMON, uav);
        g_rtgi2Probe[1] = rt_buf12(maxProbes * kRtgi2Rec * 16, D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_STATE_COMMON, uav);
        g_rtgi2NearBuf[0] = rt_buf12(pxBytes, D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_STATE_COMMON, uav);
        g_rtgi2NearBuf[1] = rt_buf12(pxBytes, D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_STATE_COMMON, uav);
        g_rtgi2Scratch = rt_buf12(((UINT64)subX * subY + 8) * 4, D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_STATE_COMMON, uav);
        g_rtgi2Stats = rt_buf12(1024, D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_STATE_COMMON, uav);   // 256 uints (rtgi_v2_cs.hlsl u5)
        g_rtgi2Dummy = rt_buf12(256, D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_STATE_COMMON, uav);
        int bufOk = g_rtgi2ADBuf && g_rtgi2Cache && g_rtgi2Probe[0] && g_rtgi2Probe[1] && g_rtgi2NearBuf[0] && g_rtgi2NearBuf[1] &&
            g_rtgi2Scratch && g_rtgi2Stats && g_rtgi2Dummy;
        for (int s = 0; s < kRtSlots && bufOk; ++s)
        {
            g_rtgi2StatsRb[s] = rt_buf12(256, D3D12_HEAP_TYPE_READBACK, D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_FLAG_NONE);
            bufOk = g_rtgi2StatsRb[s] != NULL;
        }
        if (!bufOk)
        {
            why = "D3D12 buffers (out of video memory?)";
            break;
        }
        // root signature: t0 TLAS, t1..t7, u0..u5, b0 24 constants (root descriptors, no heaps)
        D3D12_ROOT_PARAMETER rp[16] = {};   // [15]: t8 the lamp memory (rtgi2_lamps)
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
        rp[15].ParameterType = D3D12_ROOT_PARAMETER_TYPE_SRV;
        rp[15].Descriptor.ShaderRegister = 8;
        rsd.NumParameters = 16;
        rsd.pParameters = rp;
        ID3DBlob* rsBlob = NULL;
        ID3DBlob* rsErr = NULL;
        int rsOk = SUCCEEDED(serializeRs(&rsd, D3D_ROOT_SIGNATURE_VERSION_1, &rsBlob, &rsErr)) &&
            SUCCEEDED(g_rt12->CreateRootSignature(0, rsBlob->GetBufferPointer(), rsBlob->GetBufferSize(), IID_PPV_ARGS(&g_rtgi2Rs)));
        gi_release((IUnknown**)&rsBlob);
        gi_release((IUnknown**)&rsErr);
        if (!rsOk)
        {
            why = "root signature";
            break;
        }
        for (int k = 0; k < kRtgi2Passes; ++k)
        {
            char path[160];
            _snprintf_s(path, sizeof(path), _TRUNCATE, "mgsvcs_shaders\\rtgi2_%s.cso", kRtgi2Names[k]);
            std::vector<char> cso;
            D3D12_COMPUTE_PIPELINE_STATE_DESC pd = {};
            pd.pRootSignature = g_rtgi2Rs;
            if (!rt_read_binary(path, &cso))
            {
                why = "a pass's .cso is missing (tools\\build_plugin.bat builds them with dxc)";
                break;
            }
            pd.CS.pShaderBytecode = cso.data();
            pd.CS.BytecodeLength = cso.size();
            if (FAILED(g_rt12->CreateComputePipelineState(&pd, IID_PPV_ARGS(&g_rtgi2Pso[k]))))
            {
                why = "a pass's pipeline";
                break;
            }
        }
        if (why != NULL)
        {
            break;
        }
        g_rtgi2Ok = 1;
    } while (0);
    if (g_rtgi2Ok)
    {
        UINT tilesX, tilesY, subX, subY;
        rtgi2_sizes(&tilesX, &tilesY, &subX, &subY);
        _snprintf_s(line, sizeof(line), _TRUNCATE, "mgsvcs_core: RTGI v2 ready (screen probes %ux%u + up to %u adaptive, light "
            "memory v2 %u cells, contact rays)", tilesX, tilesY, subX * subY, kRtgi2CacheCap);
    }
    else
    {
        _snprintf_s(line, sizeof(line), _TRUNCATE, "mgsvcs_core: RTGI v2 not available (%s): RTGI v1 runs", why ? why : "?");
    }
    log_core(line);
    _snprintf_s(g_rtgi2Status, sizeof(g_rtgi2Status), _TRUNCATE, "%s", g_rtgi2Ok ? "ready" : line + 13);
}

// rt_radiance: before its dispatch. Returns 1 when rt_rad_cs should write the slot's albedo / direct (cb b12.z).
// RTGI v3 hook: bit 2 of the result = t5 holds Fox's object velocity too (cb b12.w: rt_rad_cs marks the moving objects in w)
static int rtgi2_rad_bind(ID3D11DeviceContext* ctx, LONG s, int capOk)
{
    if (!rtgi_gi_live() || !capOk || s < 0 || s >= kRtSlots || g_rtgi2InADUav[s] == NULL || g_rtAmbCapSrv[0] == NULL)
    {
        return 0;
    }
    ctx->CSGetShaderResources(4, 1, &t_rtgi2OldT4);
    ctx->CSGetUnorderedAccessViews(1, 1, &t_rtgi2OldU1);
    ctx->CSSetShaderResources(4, 1, &g_rtAmbCapSrv[0]);
    ctx->CSSetUnorderedAccessViews(1, 1, &g_rtgi2InADUav[s], NULL);
    ID3D11ShaderResourceView* vel = rtgi3_object_srv();
    if (vel == NULL)
    {
        return 1;
    }
    ctx->CSGetShaderResources(5, 1, &t_rtgi2OldT5);
    ctx->CSSetShaderResources(5, 1, &vel);
    return 3;
}

static void rtgi2_rad_unbind(ID3D11DeviceContext* ctx, int bound)
{
    if (!bound)
    {
        return;
    }
    ID3D11UnorderedAccessView* nullUav = NULL;
    ctx->CSSetUnorderedAccessViews(1, 1, &nullUav, NULL);
    ctx->CSSetShaderResources(4, 1, &t_rtgi2OldT4);
    ctx->CSSetUnorderedAccessViews(1, 1, &t_rtgi2OldU1, NULL);
    gi_release((IUnknown**)&t_rtgi2OldT4);
    gi_release((IUnknown**)&t_rtgi2OldU1);
    if ((bound & 2) != 0)
    {
        ctx->CSSetShaderResources(5, 1, &t_rtgi2OldT5);
        gi_release((IUnknown**)&t_rtgi2OldT5);
    }
}

// rt_resolve: right after its dispatch (its constants, sky map, atmosphere and cloud inputs still bound): the sky light as SH
static void rtgi2_sky_sh(ID3D11DeviceContext* ctx)
{
    if (!rtgi_gi_live() || g_rtgi2ShCs == NULL || g_rtgi2ShUav == NULL)
    {
        return;
    }
    ID3D11UnorderedAccessView* nullUav = NULL;
    ctx->CSSetShader(g_rtgi2ShCs, NULL, 0);
    ctx->CSSetUnorderedAccessViews(3, 1, &g_rtgi2ShUav, NULL);
    ctx->Dispatch(1, 1, 1);
    ctx->CSSetUnorderedAccessViews(3, 1, &nullUav, NULL);
}

// rt_prep: the SH for its t2 (NULL = not running: the extra row gets zeros, the relight then has no sky light)
static ID3D11ShaderResourceView* rtgi2_prep_srv(void)
{
    return rtgi_gi_live() ? g_rtgi2ShSrv : NULL;
}

// rt_kick, D3D11 side: the slot's albedo / direct into the shared texture (same slot rule as the radiance)
static void rtgi2_kick11(ID3D11DeviceContext* ctx, LONG slot)
{
    if (rtgi_gi_live() && slot >= 0 && slot < kRtSlots && g_rtgi2InAD[slot] != NULL)
    {
        ctx->CopyResource(g_rtgi2AD11, g_rtgi2InAD[slot]);
    }
}

// rt_kick, D3D12 side, with the other input copies: the shared texture into a buffer the passes read
static void rtgi2_copy12(void)
{
    if (!rtgi_gi_live())
    {
        return;
    }
    D3D12_TEXTURE_COPY_LOCATION dst = {};
    dst.pResource = g_rtgi2ADBuf;
    dst.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
    dst.PlacedFootprint.Footprint.Format = DXGI_FORMAT_R32G32B32A32_UINT;
    dst.PlacedFootprint.Footprint.Width = g_rtPitch;
    dst.PlacedFootprint.Footprint.Height = g_rtHh;
    dst.PlacedFootprint.Footprint.Depth = 1;
    dst.PlacedFootprint.Footprint.RowPitch = g_rtPitch * 16;
    D3D12_TEXTURE_COPY_LOCATION src = {};
    src.pResource = g_rtgi2AD12;
    src.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
    D3D12_BOX box = { 0, 0, 0, g_rtPitch, g_rtHh, 1 };
    g_rtCl->CopyTextureRegion(&dst, 0, 0, 0, &src, &box);
    D3D12_RESOURCE_BARRIER b = rt_transition(g_rtgi2ADBuf, D3D12_RESOURCE_STATE_COPY_DEST,
        D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
    g_rtCl->ResourceBarrier(1, &b);
}

// rt_kick, when allocator slot a comes round again: what its last v2 pass counted
static void rtgi2_read_stats(int a)
{
    if (!g_rtgi2Ran[a] || g_rtgi2StatsRb[a] == NULL)
    {
        return;
    }
    UINT* s = NULL;
    D3D12_RANGE rr = { 0, 256 };
    if (SUCCEEDED(g_rtgi2StatsRb[a]->Map(0, &rr, (void**)&s)) && s != NULL)
    {
        g_rtgi2Stat[0] = s[0];
        g_rtgi2Stat[1] = s[1];
        g_rtgi2Stat[2] = s[2];
        g_rtgi2Stat[3] = s[6];
        g_rtgi2Stat[4] = s[7];
        g_rtgi2Stat[5] = s[32];
        g_rtgi2Stat[6] = s[33];
        D3D12_RANGE none = { 0, 0 };
        g_rtgi2StatsRb[a]->Unmap(0, &none);
    }
    _snprintf_s(g_rtgi2Status, sizeof(g_rtgi2Status), _TRUNCATE,
        "running: light memory %u live cells (%u used this pass, %u relit, %u made by rays), %u adaptive probes, %u pixels on "
        "their own rays%s", g_rtgi2Stat[0], g_rtgi2Stat[1], g_rtgi2Stat[2], g_rtgi2Stat[3], g_rtgi2Stat[5], g_rtgi2Stat[6],
        g_rtgi2Stat[4] ? " (some pixels found no free cell)" : "");
    if ((g_rtKickN % 600) == 4)
    {
        char line[320];
        _snprintf_s(line, sizeof(line), _TRUNCATE, "mgsvcs_core: RTGI v2 %s", g_rtgi2Status);
        log_core(line);
    }
}

struct Rtgi2Buf
{
    ID3D12Resource* r;
    D3D12_RESOURCE_STATES s;
};

static void rtgi2_to(Rtgi2Buf* b, D3D12_RESOURCE_STATES s)
{
    if (b->s != s)
    {
        D3D12_RESOURCE_BARRIER t = rt_transition(b->r, b->s, s);
        g_rtCl->ResourceBarrier(1, &t);
        b->s = s;
    }
}

// rt_kick, D3D12 side, right after the rt_vis_cs dispatch (its root signature and pipeline were bound): the v2 passes. They
// write the GI half of g_rtOutBuf (left as a UAV for the denoiser). a = the allocator slot (statistics readback).
static void rtgi2_dispatch(int a, const UINT eBits[3], UINT leafBits, UINT bounceBits, UINT charCast)
{
    g_rtgi2Ran[a] = 0;
    if (!rtgi2_live() || rtgi3_live())   // RTGI v3 hook: v3 runs in v2's place (rtgi3_dispatch, right after this)
    {
        return;
    }
    UINT tilesX, tilesY, subX, subY;
    rtgi2_sizes(&tilesX, &tilesY, &subX, &subY);
    const UINT nBase = tilesX * tilesY;
    const UINT nSub = subX * subY;
    const UINT maxProbes = nBase + nSub;
    float nearScale = g_rtgi2NearRadius;
    float facePow = 2.0f;
    UINT nearBits = 0;
    UINT faceBits = 0;
    memcpy(&nearBits, &nearScale, 4);
    memcpy(&faceBits, &facePow, 4);
    UINT c[24] = { g_rtPitch, g_rtHw, g_rtHh, g_rtKickN, kRtgi2Tile, (UINT)g_rtgi2ProbeRays, 1u, 2u, eBits[0], eBits[1], eBits[2],
        leafBits, charCast, bounceBits, 0u, 1u, (UINT)g_rtgi2NearRays, nearBits, (UINT)g_rtgi2CellRays, (UINT)g_rtgi2CellEvery,
        faceBits, kRtgi2MaxAge, 1u | (g_rtgi2Steady ? 2u : 0u) | (g_rtgi2Strict ? 4u : 0u) | ((g_rtgi2Lamps && rtgi2_lamps_ok()) ? 8u : 0u), nBase };   // [22] bit 1: steady rays (PatSeed), bit 2: strict screen lookup
    // every v2 buffer starts the submission in COMMON (buffers decay at the end of each one)
    Rtgi2Buf pa = { g_rtgi2Probe[0], D3D12_RESOURCE_STATE_COMMON };
    Rtgi2Buf pb = { g_rtgi2Probe[1], D3D12_RESOURCE_STATE_COMMON };
    Rtgi2Buf n0 = { g_rtgi2NearBuf[0], D3D12_RESOURCE_STATE_COMMON };
    Rtgi2Buf n1 = { g_rtgi2NearBuf[1], D3D12_RESOURCE_STATE_COMMON };
    Rtgi2Buf sc = { g_rtgi2Scratch, D3D12_RESOURCE_STATE_COMMON };
    Rtgi2Buf ca = { g_rtgi2Cache, D3D12_RESOURCE_STATE_COMMON };
    Rtgi2Buf st = { g_rtgi2Stats, D3D12_RESOURCE_STATE_COMMON };
    Rtgi2Buf du = { g_rtgi2Dummy, D3D12_RESOURCE_STATE_COMMON };
    rtgi2_to(&sc, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
    rtgi2_to(&ca, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
    rtgi2_to(&st, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
    rtgi2_to(&du, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
    {
        // rt_vis_cs.hlsl wrote g_rtOutBuf (sun visibility, which Interp keeps): finish that first
        D3D12_RESOURCE_BARRIER u = {};
        u.Type = D3D12_RESOURCE_BARRIER_TYPE_UAV;
        u.UAV.pResource = g_rtOutBuf;
        g_rtCl->ResourceBarrier(1, &u);
    }
    g_rtCl->SetComputeRootSignature(g_rtgi2Rs);
    g_rtCl->SetComputeRootShaderResourceView(0, g_rtTlas->GetGPUVirtualAddress());
    g_rtCl->SetComputeRootShaderResourceView(1, g_rtPosBuf->GetGPUVirtualAddress());
    g_rtCl->SetComputeRootShaderResourceView(2, g_rtNrmBuf->GetGPUVirtualAddress());
    g_rtCl->SetComputeRootShaderResourceView(3, g_rtVb->GetGPUVirtualAddress());
    g_rtCl->SetComputeRootShaderResourceView(4, g_rtgi2ADBuf->GetGPUVirtualAddress());
    g_rtCl->SetComputeRootShaderResourceView(6, g_rtTabV->GetGPUVirtualAddress());
    g_rtCl->SetComputeRootShaderResourceView(15, (g_rtLampsBuf != NULL ? g_rtLampsBuf : g_rtPosBuf)->GetGPUVirtualAddress());   // t8 lamps
    g_rtCl->SetComputeRootUnorderedAccessView(10, g_rtgi2Scratch->GetGPUVirtualAddress());
    g_rtCl->SetComputeRootUnorderedAccessView(11, g_rtgi2Cache->GetGPUVirtualAddress());
    g_rtCl->SetComputeRootUnorderedAccessView(12, g_rtOutBuf->GetGPUVirtualAddress());
    g_rtCl->SetComputeRootUnorderedAccessView(13, g_rtgi2Stats->GetGPUVirtualAddress());
    // one pass: t5 / t7 inputs, u0 / u1 outputs (NULL = something harmless of the right kind), mode / step, then UAV barriers
    auto run = [&](int k, ID3D12Resource* t5, ID3D12Resource* t7, ID3D12Resource* u0, ID3D12Resource* u1, UINT mode, UINT step,
                   UINT gx, UINT gy) {
        c[14] = mode;
        c[15] = step;
        g_rtCl->SetPipelineState(g_rtgi2Pso[k]);
        g_rtCl->SetComputeRootShaderResourceView(5, (t5 ? t5 : g_rtPosBuf)->GetGPUVirtualAddress());
        g_rtCl->SetComputeRootShaderResourceView(7, (t7 ? t7 : g_rtPosBuf)->GetGPUVirtualAddress());
        g_rtCl->SetComputeRootUnorderedAccessView(8, (u0 ? u0 : g_rtgi2Dummy)->GetGPUVirtualAddress());
        g_rtCl->SetComputeRootUnorderedAccessView(9, (u1 ? u1 : g_rtgi2Dummy)->GetGPUVirtualAddress());
        g_rtCl->SetComputeRoot32BitConstants(14, 24, c, 0);
        g_rtCl->Dispatch(gx, gy, 1);
        D3D12_RESOURCE_BARRIER u[6] = {};
        ID3D12Resource* rs[6] = { u0 ? u0 : g_rtgi2Dummy, u1 ? u1 : g_rtgi2Dummy, g_rtgi2Scratch, g_rtgi2Cache, g_rtOutBuf,
            g_rtgi2Stats };
        for (int i = 0; i < 6; ++i)
        {
            u[i].Type = D3D12_RESOURCE_BARRIER_TYPE_UAV;
            u[i].UAV.pResource = rs[i];
        }
        g_rtCl->ResourceBarrier(6, u);
    };
    const UINT gx = (g_rtHw + 7) / 8, gy = (g_rtHh + 7) / 8;
    const UINT cacheGroups = (kRtgi2CacheCap + 63) / 64;
    // G1: the visible pixels into the light memory
    run(kRtgi2Clear, NULL, NULL, NULL, NULL, 0, 0, (nSub + 4 + 63) / 64, 1);
    run(kRtgi2CacheWrite, NULL, NULL, NULL, NULL, 0, 0, gx, gy);
    run(kRtgi2CacheResolve, NULL, NULL, NULL, NULL, 0, 0, cacheGroups, 1);
    // G2: probes
    rtgi2_to(&pa, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
    run(kRtgi2ProbePlace, NULL, NULL, NULL, pa.r, 0, 0, (tilesX + 7) / 8, (tilesY + 7) / 8);
    run(kRtgi2ProbeCover, NULL, NULL, NULL, pa.r, 0, 0, (subX + 7) / 8, (subY + 7) / 8);
    run(kRtgi2ProbeTrace, NULL, NULL, NULL, pa.r, 0, 0, 256, (maxProbes + 255) / 256);
    rtgi2_to(&pa, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
    rtgi2_to(&pb, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
    run(kRtgi2ProbeFilter, pa.r, NULL, NULL, pb.r, 0, 0, (maxProbes + 63) / 64, 1);
    rtgi2_to(&pb, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
    // G3: contact rays, smoothed twice on their own surface
    const int nearOn = g_rtgi2Near != 0;
    if (nearOn)
    {
        rtgi2_to(&n0, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
        run(kRtgi2Near, NULL, NULL, n0.r, NULL, 0, 0, gx, gy);
        rtgi2_to(&n0, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
        rtgi2_to(&n1, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
        run(kRtgi2NearFilter, NULL, n0.r, n1.r, NULL, 0, 1, gx, gy);
        rtgi2_to(&n1, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
        rtgi2_to(&n0, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
        run(kRtgi2NearFilter, NULL, n1.r, n0.r, NULL, 0, 2, gx, gy);
        rtgi2_to(&n0, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
    }
    // each pixel from its probes (+ contact): the GI half of the ray output
    run(kRtgi2Interp, pb.r, nearOn ? n0.r : NULL, NULL, NULL, nearOn ? 2u : 0u, 0, gx, gy);
    // G1: relight a share of the used cells (one more bounce each)
    run(kRtgi2Relight, NULL, NULL, NULL, NULL, 0, 0, cacheGroups, 1);
    // statistics (+ the adaptive probe count and the fallback pixels from the scratch) for the readback of slot a
    rtgi2_to(&st, D3D12_RESOURCE_STATE_COPY_SOURCE);
    rtgi2_to(&sc, D3D12_RESOURCE_STATE_COPY_SOURCE);
    g_rtCl->CopyBufferRegion(g_rtgi2StatsRb[a], 0, g_rtgi2Stats, 0, 128);
    g_rtCl->CopyBufferRegion(g_rtgi2StatsRb[a], 128, g_rtgi2Scratch, 0, 4);
    g_rtCl->CopyBufferRegion(g_rtgi2StatsRb[a], 132, g_rtgi2Scratch, (UINT64)(1 + nSub) * 4, 4);
    g_rtgi2Ran[a] = 1;
    g_rtgi2Tick = GetTickCount();
}
