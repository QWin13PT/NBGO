#pragma once
// Terrain heightfield for the ray pass (lighting session, 2026-10-21, after the Lighting v1 freeze; included by mgsvcs_rt.h just
// before rt_init). Human: "Do far sun shadows, part 2 and reflections that see off-screen".
// Why: the ray scene is this frame's draws only (the persistent world is off), so a ridge behind the camera never shaded the
// valley in front of it, and a reflection ray that left the screen found nothing (the game's sky reflection stayed).
// What: Fox's whole terrain is one height lookup (river_terrain.hlsli, the port of its terrain vertex shader the river code
// captures: tile table + height atlas + the two constant buffers, mgsvcs_river.h river3_terrain_capture). At every ray pass
// hand-over it is baked into 512 x 512 nodes 16 m apart around the slot's origin (snapped to 128 m), packed with 128 m block
// maxima and a header into one shared texture (rt_terrain_cs.hlsl); D3D12 copies it into g_rtTerrBuf, t8 of the ray pass
// (rt_vis_cs.hlsl TerrainMarch): sun rays past 48 m test it for casters off screen ([lighting] rt_terrain_shadows), reflection
// rays that leave the ray scene test it and light what they hit ([lighting] rt_terrain_refl).
// Needs the river code's terrain capture (water on, river v3 on): without it the header stays invalid and nothing changes.

static const UINT kRtTerrN = 512u;                   // nodes per side
static const UINT kRtTerrW = kRtTerrN / 4u;          // texels per row (4 nodes each)
static const UINT kRtTerrRows = kRtTerrN + 8u + 1u;  // + 8 rows of block maxima + the header row
static const float kRtTerrCell = 16.0f;              // m between nodes (8.2 km square)
static ID3D11ComputeShader* g_rtTerrCs[2] = { NULL, NULL };
static ID3D11Buffer* g_rtTerrCb = NULL;
static ID3D11Texture2D* g_rtTerrFine = NULL;           // private: the nodes (R32_FLOAT)
static ID3D11UnorderedAccessView* g_rtTerrFineUav = NULL;
static ID3D11ShaderResourceView* g_rtTerrFineSrv = NULL;
static ID3D11SamplerState* g_rtTerrSmp = NULL;         // linear wrap, as the river code samples the atlas
static ID3D11Texture2D* g_rtTerr11 = NULL;             // shared with the D3D12 device
static ID3D11UnorderedAccessView* g_rtTerrUav = NULL;
static ID3D12Resource* g_rtTerr12 = NULL;
static ID3D12Resource* g_rtTerrBuf = NULL;             // t8 of the ray pass (always exists: zero = no terrain)
static int g_rtTerrCopy = 0;                           // this pass changed the shared texture (D3D12 copies it)
static volatile LONG g_rtTerrBakes = 0;                // bakes since the last log line
static float g_rtTerrOrigin[2] = { 0.0f, 0.0f };       // the last grid's node (0, 0), world x / z (menu)

// rt_init: the buffer the root signature names (always), then the bake path (failing alone leaves the rays as they were)
static int rt_terrain_init(ID3D11Device5* d5)
{
    g_rtTerrBuf = rt_buf12((UINT64)kRtTerrW * kRtTerrRows * 16, D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_STATE_COMMON,
        D3D12_RESOURCE_FLAG_NONE);
    if (g_rtTerrBuf == NULL)
    {
        return 0;
    }
    g_rtTerr12 = rt_shared_tex(d5, kRtTerrW, kRtTerrRows, D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS, &g_rtTerr11);
    int ok = g_rtTerr12 != NULL && g_rtTerr11 != NULL && SUCCEEDED(d5->CreateUnorderedAccessView(g_rtTerr11, NULL, &g_rtTerrUav));
    g_rtTerrFine = ok ? rt_tex11(d5, kRtTerrN, kRtTerrN, D3D11_BIND_UNORDERED_ACCESS | D3D11_BIND_SHADER_RESOURCE,
        DXGI_FORMAT_R32_FLOAT) : NULL;
    ok = ok && g_rtTerrFine != NULL && SUCCEEDED(d5->CreateUnorderedAccessView(g_rtTerrFine, NULL, &g_rtTerrFineUav)) &&
        SUCCEEDED(d5->CreateShaderResourceView(g_rtTerrFine, NULL, &g_rtTerrFineSrv));
    if (ok)
    {
        D3D11_BUFFER_DESC cd = {};
        cd.ByteWidth = 16;
        cd.Usage = D3D11_USAGE_DEFAULT;
        cd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
        ok = SUCCEEDED(d5->CreateBuffer(&cd, NULL, &g_rtTerrCb));
        D3D11_SAMPLER_DESC sd = {};
        sd.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
        sd.AddressU = sd.AddressV = sd.AddressW = D3D11_TEXTURE_ADDRESS_WRAP;
        sd.MaxLOD = D3D11_FLOAT32_MAX;
        ok = ok && SUCCEEDED(d5->CreateSamplerState(&sd, &g_rtTerrSmp));
    }
    if (ok)
    {
        g_rtTerrCs[0] = (ID3D11ComputeShader*)rt_compile11(d5, "rt_terrain_cs.hlsl", "cs_5_0", "TERR_PASS0");
        g_rtTerrCs[1] = (ID3D11ComputeShader*)rt_compile11(d5, "rt_terrain_cs.hlsl", "cs_5_0", "TERR_PASS1");
        ok = g_rtTerrCs[0] != NULL && g_rtTerrCs[1] != NULL;
    }
    g_rtTerrOk = ok;
    g_rtTerrSnapTex = ok ? g_rtTerr11 : NULL;
    log_core(ok ? "mgsvcs_core: RT terrain: heightfield ready (512 x 512 nodes, 16 m; off-screen casters and reflections)"
                : "mgsvcs_core: RT terrain: heightfield failed (the rays keep this frame's draws only)");
    return 1;
}

static int rt_terrain_wanted(void)
{
    return g_rtTerrOk && (g_rtTerrainShadows || g_rtTerrainRefl);
}

// rt_kick, immediate context, before the fence signal: bake around the slot's origin into the shared texture (or clear it
// once when it is switched off or the terrain is not known)
static void rt_terrain_kick(ID3D11DeviceContext* ctx)
{
    g_rtTerrCopy = 0;
    if (!g_rtTerrOk)
    {
        return;
    }
    // the capture must be current (terrain drawn this moment: none at Mother Base or in the ACC, whose rays would otherwise meet
    // the last map's hills) and have been current for 0.2 s (after a load, its first copy of the new map's constants has reached
    // the GPU)
    static double freshSince = -1.0;
    const double wnow = water_now();
    const int fresh = g_river3TerrainSeen && wnow - g_river3TerrainT < 3.0;
    if (!fresh)
    {
        freshSince = -1.0;
    }
    else if (freshSince < 0.0)
    {
        freshSince = wnow;
    }
    AcquireSRWLockShared(&g_waterLock);   // the river code swaps these under it
    ID3D11Buffer* objCb = g_river3ObjCb;
    ID3D11Buffer* matCb = g_river3MatCb;
    ID3D11ShaderResourceView* tile = g_river3TileSrv;
    ID3D11ShaderResourceView* atlas = g_river3AtlasSrv;
    const int have = rt_terrain_wanted() && fresh && wnow - freshSince > 0.2 && objCb != NULL && matCb != NULL && tile != NULL &&
        atlas != NULL && g_rtKickE[3] > 0.5f;
    if (!have)
    {
        ReleaseSRWLockShared(&g_waterLock);
        if (g_rtTerrBaked)
        {
            const FLOAT zero[4] = { 0.0f, 0.0f, 0.0f, 0.0f };
            ctx->ClearUnorderedAccessViewFloat(g_rtTerrUav, zero);   // header 0: the ray pass ignores the grid
            g_rtTerrBaked = 0;
            g_rtTerrCopy = 1;
        }
        return;
    }
    // node (0, 0) so the grid shifts by whole 128 m blocks around the slot's origin (no crawling heights)
    const float block = kRtTerrCell * 8.0f;
    const float half = kRtTerrCell * (float)(kRtTerrN / 2u);
    const float ox = floorf(g_rtKickE[0] / block) * block - half;
    const float oz = floorf(g_rtKickE[2] / block) * block - half;
    const float flags = (float)((g_rtTerrainShadows ? 1 : 0) | (g_rtTerrainRefl ? 2 : 0));
    const float cbv[4] = { ox, oz, kRtTerrCell, flags };
    ctx->UpdateSubresource(g_rtTerrCb, 0, NULL, cbv, 0, 0);
    ID3D11ComputeShader* oldCs = NULL;
    ID3D11ClassInstance* oldInst[16] = {};
    UINT oldInstN = 16;
    ctx->CSGetShader(&oldCs, oldInst, &oldInstN);
    ID3D11Buffer* oldCb[8] = {};
    ctx->CSGetConstantBuffers(0, 8, oldCb);
    ID3D11ShaderResourceView* oldSrv[6] = {};
    ctx->CSGetShaderResources(0, 6, oldSrv);
    ID3D11UnorderedAccessView* oldUav[2] = {};
    ctx->CSGetUnorderedAccessViews(0, 2, oldUav);
    ID3D11SamplerState* oldSmp = NULL;
    ctx->CSGetSamplers(4, 1, &oldSmp);
    ID3D11Buffer* cbs[8] = { g_rtTerrCb, NULL, NULL, NULL, NULL, NULL, objCb, matCb };
    ctx->CSSetConstantBuffers(0, 8, cbs);
    ID3D11ShaderResourceView* srvs[6] = { NULL, NULL, NULL, NULL, tile, atlas };
    ctx->CSSetShaderResources(0, 6, srvs);
    ctx->CSSetSamplers(4, 1, &g_rtTerrSmp);
    ID3D11UnorderedAccessView* uavs0[2] = { g_rtTerrFineUav, NULL };
    ctx->CSSetUnorderedAccessViews(0, 2, uavs0, NULL);
    ctx->CSSetShader(g_rtTerrCs[0], NULL, 0);
    ctx->Dispatch(kRtTerrN / 8u, kRtTerrN / 8u, 1);
    ReleaseSRWLockShared(&g_waterLock);
    ID3D11UnorderedAccessView* uavs1[2] = { NULL, g_rtTerrUav };
    ctx->CSSetUnorderedAccessViews(0, 2, uavs1, NULL);
    ID3D11ShaderResourceView* srvs1[1] = { g_rtTerrFineSrv };
    ctx->CSSetShaderResources(0, 1, srvs1);
    ctx->CSSetShader(g_rtTerrCs[1], NULL, 0);
    ctx->Dispatch((kRtTerrW + 7u) / 8u, (kRtTerrRows + 7u) / 8u, 1);
    ID3D11ShaderResourceView* noSrv[6] = {};
    ctx->CSSetShaderResources(0, 6, noSrv);
    ctx->CSSetShaderResources(0, 6, oldSrv);
    ctx->CSSetUnorderedAccessViews(0, 2, oldUav, NULL);
    ctx->CSSetConstantBuffers(0, 8, oldCb);
    ctx->CSSetSamplers(4, 1, &oldSmp);
    ctx->CSSetShader(oldCs, oldInst, oldInstN);
    gi_release((IUnknown**)&oldCs);
    for (UINT i = 0; i < oldInstN && i < 16; ++i)
    {
        gi_release((IUnknown**)&oldInst[i]);
    }
    for (int i = 0; i < 8; ++i)
    {
        gi_release((IUnknown**)&oldCb[i]);
    }
    for (int i = 0; i < 6; ++i)
    {
        gi_release((IUnknown**)&oldSrv[i]);
    }
    gi_release((IUnknown**)&oldUav[0]);
    gi_release((IUnknown**)&oldUav[1]);
    gi_release((IUnknown**)&oldSmp);
    g_rtTerrOrigin[0] = ox;
    g_rtTerrOrigin[1] = oz;
    g_rtTerrBaked = 1;
    g_rtTerrCopy = 1;
    InterlockedIncrement(&g_rtTerrBakes);
    static DWORD logT = 0;
    const DWORD now = GetTickCount();
    if (now - logT > 60000)
    {
        logT = now;
        char line[200];
        _snprintf_s(line, sizeof(line), _TRUNCATE, "mgsvcs_core: RT terrain: %ld bakes in the last minute, grid from (%.0f, %.0f) m, "
            "16 m x 512 (shadows %s, reflections %s)", (long)InterlockedExchange(&g_rtTerrBakes, 0), (double)ox, (double)oz,
            g_rtTerrainShadows ? "on" : "off", g_rtTerrainRefl ? "on" : "off");
        log_core(line);
    }
}

// D3D12, after the other copies: the shared texture into t8 when it changed (its own barrier)
static void rt_terrain_copy12(void)
{
    if (!g_rtTerrOk || !g_rtTerrCopy)
    {
        return;   // the buffer keeps what it holds (zero until the first bake)
    }
    D3D12_TEXTURE_COPY_LOCATION dst = {};
    dst.pResource = g_rtTerrBuf;
    dst.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
    dst.PlacedFootprint.Footprint.Format = DXGI_FORMAT_R32G32B32A32_FLOAT;
    dst.PlacedFootprint.Footprint.Width = kRtTerrW;
    dst.PlacedFootprint.Footprint.Height = kRtTerrRows;
    dst.PlacedFootprint.Footprint.Depth = 1;
    dst.PlacedFootprint.Footprint.RowPitch = kRtTerrW * 16;
    D3D12_TEXTURE_COPY_LOCATION src = {};
    src.pResource = g_rtTerr12;
    src.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
    D3D12_BOX box = { 0, 0, 0, kRtTerrW, kRtTerrRows, 1 };
    g_rtCl->CopyTextureRegion(&dst, 0, 0, 0, &src, &box);
    D3D12_RESOURCE_BARRIER b = {};
    b.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    b.Transition.pResource = g_rtTerrBuf;
    b.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
    b.Transition.StateBefore = D3D12_RESOURCE_STATE_COPY_DEST;
    b.Transition.StateAfter = D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
    g_rtCl->ResourceBarrier(1, &b);
}

static D3D12_GPU_VIRTUAL_ADDRESS rt_terrain_buf_va(void)
{
    return g_rtTerrBuf->GetGPUVirtualAddress();
}
