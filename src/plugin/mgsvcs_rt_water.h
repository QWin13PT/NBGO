#pragma once
// Water rays for RT stage R1 (ADR-0037 amendment 35; the water session's file, included by mgsvcs_rt.h just before rt_init).
// Human 2026-10-19 (relayed by the lighting session): "Apply r1 to the water" - the ray-traced reflections reached Fox's G-buffer
// surfaces only, the sea and the rivers kept their screen-space reflection.
// Why: the ray pass starts its rays from the depth buffer right after Fox's ambient upsample (rt_prep_cs.hlsl), and the water is drawn
// later, so no water pixel is ever a ray origin. So the water shaders leave, per half-res cell of the ray grid, the water surface they
// drew there (water_reflect.hlsli WRtWaterWrite, UAV u6 of the river / sea draws): a private texture per ray slot, written by the
// frame whose prep filled that slot (g_rtPrepSlot), cleared when the slot is reused (rt_water_prep, from rt_prep) and copied into one
// shared texture when the slot is handed over (rt_water_kick, from rt_kick: the same frame rule as the radiance). D3D12 copies it into
// g_rtWaterBuf (rt_water_copy12) and the ray pass reads it at t7 (rt_water_refl.hlsli): one reflection ray from the water point,
// its answer in R1's lamp zw with a < 0. The water shaders read that back (rt_water_result) as link 2 of their reflection chain.
// Layout: R32G32B32A32_UINT, g_rtPitch x g_rtHh (the g_pos grid). Off: [water] rt_reflections = 0 (the shaders write nothing, the
// textures stay cleared, the copy is skipped once it holds nothing).

static ID3D11Texture2D* g_rtWaterIn[kRtSlots];             // per slot, written by the water draws (u6)
static ID3D11UnorderedAccessView* g_rtWaterInUav[kRtSlots];
static volatile LONG g_rtWaterInUsed[kRtSlots];             // the water wrote into the slot since its last clear
static ID3D11Texture2D* g_rtWater11 = NULL;                 // shared with the D3D12 device
static ID3D12Resource* g_rtWater12 = NULL;
static ID3D12Resource* g_rtWaterBuf = NULL;                 // t7 of the ray pass (always exists: zero = no water)
static int g_rtWaterOk = 0;                                 // the water path works (else t7 stays zero)
static int g_rtWaterSharedUsed = 0;                         // the shared texture holds water from an earlier pass
static int g_rtWaterCopied = 0;                             // this pass copied water into the shared texture (D3D12 copies it)
static volatile LONG g_rtWaterKicks = 0;                    // passes with water origins since the last log line
static volatile LONG g_rtWaterReads = 0;                    // water draws that read ray results since the last log line

// rt_init: the slot textures, the shared texture and the ray pass's buffer. Returns 0 only when the buffer could not be made (the root
// signature always names t7, so it must exist); the water path failing alone leaves the rays as they were.
static int rt_water_init(ID3D11Device5* d5)
{
    g_rtWaterBuf = rt_buf12((UINT64)g_rtPitch * g_rtHh * 16, D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_FLAG_NONE);
    if (g_rtWaterBuf == NULL)
    {
        return 0;
    }
    g_rtWater12 = rt_shared_tex(d5, g_rtPitch, g_rtHh, D3D12_RESOURCE_FLAG_NONE, &g_rtWater11, DXGI_FORMAT_R32G32B32A32_UINT);
    int ok = g_rtWater12 != NULL && g_rtWater11 != NULL;
    for (int k = 0; k < kRtSlots && ok; ++k)
    {
        g_rtWaterIn[k] = rt_tex11(d5, g_rtPitch, g_rtHh, D3D11_BIND_UNORDERED_ACCESS, DXGI_FORMAT_R32G32B32A32_UINT);
        ok = g_rtWaterIn[k] != NULL && SUCCEEDED(d5->CreateUnorderedAccessView(g_rtWaterIn[k], NULL, &g_rtWaterInUav[k]));
        g_rtWaterInUsed[k] = 1;   // cleared at its first prep
    }
    g_rtWaterOk = ok;
    log_core(ok ? "mgsvcs_core: RT water rays: inputs ready (rays from the sea / river surface when [water] rt_reflections = 1)"
                : "mgsvcs_core: RT water rays: inputs failed (the water keeps its screen-space reflection)");
    return 1;
}

// rt_prep, slot s about to be filled: no water origins left from the frame that used it last
static void rt_water_prep(ID3D11DeviceContext* ctx, LONG s)
{
    if (!g_rtWaterOk || s < 0 || s >= kRtSlots || !g_rtWaterInUsed[s])
    {
        return;
    }
    const UINT zero[4] = { 0, 0, 0, 0 };
    ctx->ClearUnorderedAccessViewUint(g_rtWaterInUav[s], zero);
    InterlockedExchange(&g_rtWaterInUsed[s], 0);
}

// rt_kick, slot k handed over (immediate context, before the fence signal): its water origins into the shared texture
static void rt_water_kick(ID3D11DeviceContext* ctx, LONG k)
{
    g_rtWaterCopied = 0;
    if (!g_rtWaterOk || k < 0 || k >= kRtSlots)
    {
        return;
    }
    static DWORD logT = 0;
    DWORD now = GetTickCount();
    if (water_rt_on() && now - logT > 10000)
    {
        logT = now;
        char line[200];
        _snprintf_s(line, sizeof(line), _TRUNCATE, "mgsvcs_core: RT water rays (10 s): passes with water origins %ld, water draws reading "
            "ray results %ld", (long)InterlockedExchange(&g_rtWaterKicks, 0), (long)InterlockedExchange(&g_rtWaterReads, 0));
        log_core(line);
    }
    if (g_rtWaterInUsed[k] || g_rtWaterSharedUsed)
    {
        // copied while it holds water, and once more after (an empty slot clears the shared texture)
        ctx->CopyResource(g_rtWater11, g_rtWaterIn[k]);
        g_rtWaterSharedUsed = g_rtWaterInUsed[k] != 0;
        g_rtWaterCopied = 1;
        if (g_rtWaterInUsed[k])
        {
            InterlockedIncrement(&g_rtWaterKicks);
        }
    }
}

// D3D12 command list, with the other input copies: the shared texture into the ray pass's buffer
static void rt_water_copy12(void)
{
    if (!g_rtWaterOk || !g_rtWaterCopied)
    {
        return;   // the buffer keeps what it holds (zero until water has been copied, cleared by the copy of an empty slot)
    }
    D3D12_TEXTURE_COPY_LOCATION dst = {};
    dst.pResource = g_rtWaterBuf;
    dst.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
    dst.PlacedFootprint.Footprint.Format = DXGI_FORMAT_R32G32B32A32_UINT;
    dst.PlacedFootprint.Footprint.Width = g_rtPitch;
    dst.PlacedFootprint.Footprint.Height = g_rtHh;
    dst.PlacedFootprint.Footprint.Depth = 1;
    dst.PlacedFootprint.Footprint.RowPitch = g_rtPitch * 16;
    D3D12_TEXTURE_COPY_LOCATION src = {};
    src.pResource = g_rtWater12;
    src.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
    D3D12_BOX box = { 0, 0, 0, g_rtPitch, g_rtHh, 1 };
    g_rtCl->CopyTextureRegion(&dst, 0, 0, 0, &src, &box);
    D3D12_RESOURCE_BARRIER b = {};
    b.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    b.Transition.pResource = g_rtWaterBuf;
    b.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
    b.Transition.StateBefore = D3D12_RESOURCE_STATE_COPY_DEST;
    b.Transition.StateAfter = D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
    g_rtCl->ResourceBarrier(1, &b);
}

// the ray pass's t7 (root SRV)
static D3D12_GPU_VIRTUAL_ADDRESS rt_water_buf_va(void)
{
    return g_rtWaterBuf->GetGPUVirtualAddress();
}

// ---- for the water draws (declared in mgsvcs_water.h) ----

// Where this frame's water draws leave their surface for the ray pass (u6), or NULL (rays off, the switch off, nothing ready).
static ID3D11UnorderedAccessView* rt_water_origin_uav(void)
{
    LONG s = g_rtPrepSlot;
    if (!water_rt_on() || !g_rtLive || g_rtFailed || !g_rtReady || !g_rtWaterOk || s < 0 || s >= kRtSlots)
    {
        return NULL;
    }
    InterlockedExchange(&g_rtWaterInUsed[s], 1);
    return g_rtWaterInUav[s];
}

// The newest ray results for the water's link 2: the lamp output (zw), its positions (extra row = the traced camera), and the
// constants of water_reflect.hlsli's cRtWater (b10): E of the traced pass + valid, half-res size, write flag, roughness.
// Returns 0 when nothing is to be read (the write flag may still be on).
static int rt_water_result(ID3D11ShaderResourceView** lamp, ID3D11ShaderResourceView** pos, float cb[8], int writing)
{
    *lamp = NULL;
    *pos = NULL;
    for (int k = 0; k < 8; ++k)
    {
        cb[k] = 0.0f;
    }
    if (!water_rt_on() || !g_rtLive || g_rtFailed || !g_rtReady || !g_rtWaterOk)
    {
        return 0;
    }
    cb[4] = (float)g_rtHw;
    cb[5] = (float)g_rtHh;
    cb[6] = writing ? 1.0f : 0.0f;
    cb[7] = 0.12f;   // the roughness the water rays spread by (a rippled surface: ~0.6 deg cone; the ripples bend the rest)
    if (!g_rtHaveOut || g_rtShowE[3] < 0.5f || g_rtShowLSrv == NULL || g_rtShowPosSrv == NULL)
    {
        return 0;
    }
    cb[0] = g_rtShowE[0];
    cb[1] = g_rtShowE[1];
    cb[2] = g_rtShowE[2];
    cb[3] = 1.0f;
    *lamp = g_rtShowLSrv;
    *pos = g_rtShowPosSrv;
    InterlockedIncrement(&g_rtWaterReads);
    return 1;
}
