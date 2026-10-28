// Probe GI (ADR-0064), in game. P4-1: the voxel world's 4 x 4 x 4 occupancy bricks on levels 0-1 (6 cm detail inside each 25 cm /
// 50 cm cell, so window bars and narrow gaps stay open for the probes' rays; analysis/probe_gi_p4_plan.md, ADR-0064 amendments
// 3 and 7-9). Off by default ([probe_gi] enable = 0, Developer tools > NOW TESTING): off, nothing here runs and the voxel world is
// exactly as before. On (needs the voxel world on): every static re-issued draw also rasterizes levels 0-1 at four times the
// resolution (voxel_vox_gs.hlsl VXGS_BRICK + voxel_occ_ps.hlsl VXPS_BRICK) and sets one bit per 6 cm sub-cell; the carve pass
// clears a cell's brick whenever it clears the cell (voxel_carve_cs.hlsl VXCARVE_BRICK); the voxel debug view can show the
// bricks (voxel_debug_cs.hlsl VXDBG_BRICK). Characters (the per-frame layer) and tessellated draws get no bricks: the probes'
// trace treats an occupied cell without brick bits as solid.
// Included by mgsvcs_core.cpp after the voxel world's buffers (vx_ensure); the brick GS getter sits next to vx_get_gs, the
// snapshot export in mgsvcs_snapshot.h, the menu rows in mgsvcs_menu.h.
#pragma once

static int g_pgEnable = 0;                       // [probe_gi] enable (menu-saved): the probe GI's voxel world additions
static int g_pgBrickView = 0;                    // the voxel debug view shows the bricks (developer, not saved)
static int g_pgLight = 0;                        // [probe_gi] light (menu-saved): the probes' light on screen (mgsvcs_probe_light.h)
static int g_pgQuality = 1;                      // [probe_gi] quality (menu-saved): probes traced per frame, 0..2 = 1024 / 2048 / 4096
static float g_pgStrength = 1.0f;                // [probe_gi] strength (menu-saved): scale on the probes' light
static int g_pgView = 0;                         // developer view (not saved): 1 the probes' light alone, 2 it on grey
static const UINT kPgBrickBytes = 2u * 128u * 64u * 128u * 8u;   // levels 0-1, 64 bits per cell (16 MB)
static ID3D11Buffer* g_pgBrickBuf = NULL;
static ID3D11UnorderedAccessView* g_pgBrickUav = NULL;
static ID3D11ShaderResourceView* g_pgBrickSrv = NULL;
static int g_pgBrickFailed = 0;
static volatile LONG g_pgBrickDraws = 0;         // re-issued draws that also wrote bricks (menu)
static ID3D11PixelShader* g_pgBrickPs = NULL;    // voxel_occ_ps.hlsl VXPS_GS + VXPS_BRICK
static ID3D11ComputeShader* g_pgCarveCs = NULL;  // voxel_carve_cs.hlsl VXCARVE_BRICK
static ID3D11ComputeShader* g_pgDebugCs = NULL;  // voxel_debug_cs.hlsl VXDBG_BRICK
static int g_pgShadersTried = 0;
static int g_pgLogged = 0;

static int pg_bricks_on(void)
{
    return (g_pgEnable || (g_vg2Enable && g_giLive)) && !g_pgBrickFailed;   // ADR-0068 V2 marches them too
}

// The brick buffer (zeroed when made: a cell marked before the bricks existed reads "no brick data", i.e. solid).
static int pg_ensure(ID3D11Device* dev)
{
    if (g_pgBrickBuf != NULL)
    {
        return 1;
    }
    if (g_pgBrickFailed || dev == NULL)
    {
        return 0;
    }
    D3D11_BUFFER_DESC bd = {};
    bd.ByteWidth = kPgBrickBytes;
    bd.Usage = D3D11_USAGE_DEFAULT;
    bd.BindFlags = D3D11_BIND_UNORDERED_ACCESS | D3D11_BIND_SHADER_RESOURCE;
    bd.MiscFlags = D3D11_RESOURCE_MISC_BUFFER_ALLOW_RAW_VIEWS;
    D3D11_UNORDERED_ACCESS_VIEW_DESC ud = {};
    ud.Format = DXGI_FORMAT_R32_TYPELESS;
    ud.ViewDimension = D3D11_UAV_DIMENSION_BUFFER;
    ud.Buffer.NumElements = kPgBrickBytes / 4;
    ud.Buffer.Flags = D3D11_BUFFER_UAV_FLAG_RAW;
    D3D11_SHADER_RESOURCE_VIEW_DESC sd = {};
    sd.Format = DXGI_FORMAT_R32_TYPELESS;
    sd.ViewDimension = D3D11_SRV_DIMENSION_BUFFEREX;
    sd.BufferEx.NumElements = kPgBrickBytes / 4;
    sd.BufferEx.Flags = D3D11_BUFFEREX_SRV_FLAG_RAW;
    std::vector<unsigned char> zero(kPgBrickBytes, 0);
    D3D11_SUBRESOURCE_DATA init = { zero.data(), 0, 0 };
    HRESULT hr = dev->CreateBuffer(&bd, &init, &g_pgBrickBuf);
    hr = SUCCEEDED(hr) ? dev->CreateUnorderedAccessView(g_pgBrickBuf, &ud, &g_pgBrickUav) : hr;
    hr = SUCCEEDED(hr) ? dev->CreateShaderResourceView(g_pgBrickBuf, &sd, &g_pgBrickSrv) : hr;
    char line[160];
    if (FAILED(hr))
    {
        gi_release((IUnknown**)&g_pgBrickSrv);
        gi_release((IUnknown**)&g_pgBrickUav);
        gi_release((IUnknown**)&g_pgBrickBuf);
        g_pgBrickFailed = 1;
        _snprintf_s(line, sizeof(line), _TRUNCATE, "mgsvcs_core: probe GI bricks off (buffer creation failed, hr %08lx)",
            (unsigned long)hr);
        log_core(line);
        return 0;
    }
    log_core("mgsvcs_core: probe GI bricks on (16 MB, voxel levels 0-1, 4 x 4 x 4 bits per cell)");
    return 1;
}

static int pg_parse_key(const char* section, const char* line, const char* eq)
{
    if (_stricmp(section, "probe_gi") != 0)
    {
        return 0;
    }
    if (strstr(line, "enable"))
    {
        g_pgEnable = atoi(eq + 1) != 0 ? 1 : 0;
        return 1;
    }
    if (strstr(line, "light"))
    {
        g_pgLight = atoi(eq + 1) != 0 ? 1 : 0;
        return 1;
    }
    if (strstr(line, "quality"))
    {
        const int q = atoi(eq + 1);
        g_pgQuality = q < 0 ? 0 : (q > 2 ? 2 : q);
        return 1;
    }
    if (strstr(line, "strength"))
    {
        const float v = (float)atof(eq + 1);
        g_pgStrength = v < 0.0f ? 0.0f : (v > 4.0f ? 4.0f : v);
        return 1;
    }
    return 0;
}

// Whole frame on the GPU (Present to Present), for the menu's Performance list: what turning a layer on or off costs in total,
// including work spread over many draws (the bricks are written inside every re-issued draw, so no single pass holds them).
// Only while the profiler measures.
struct PgFrameQ
{
    ID3D11Query* dj;
    ID3D11Query* t0;
    ID3D11Query* t1;
};
static PgFrameQ g_pgFrameQ[4] = {};
static int g_pgFrameOpen = -1;     // the set measuring the frame in flight
static int g_pgFrameNext = 0;
static int g_pgFrameUsed[4] = { 0, 0, 0, 0 };
static float g_pgFrameMs = 0.0f;
static DWORD g_pgFrameLast = 0;

// ---- ADR-0064 amendment 14: which "skinned" draws are really static ------------------------------------------------------
// The voxelizer puts every draw whose vertex shader takes bone inputs (BLENDINDICES / BLENDWEIGHT) in the per-frame
// (character) layer, which the probes never read. Fox's main mesh shaders at Mother Base (fox3ddf_blin, _nc, _subnorm, _decal)
// all take them, so the persistent world there was empty (FINDINGS 2026-10-25). With the probe GI on (step 1), such a draw goes
// to the persistent world when the same object was drawn at the same place with the same bone pose in each of the last 3
// frames. Object = its mesh (index buffer, first index, base vertex, index count) + its cVSObject world rows (VS b5, 208 B,
// rows 4-6, bit-exact); pose = the current bone block of VSBones (VS b6, 3072 B: g_vsBone at 0; the "previous" block at +1536
// is stale outside the velocity pass, FINDINGS 2026-10-22, so it is never read). Animated characters change pose every frame
// and moving objects change place, so they stay per-frame; a parked vehicle or a body lying still counts as world (the carve
// clears it once the camera sees through where it was). Uploads are read at Unmap on the uploading thread, as the motorcycle
// layer and the W1 probe do (Fox maps both buffers with WRITE_DISCARD right before the object's draws, which reuse them).
struct PgOpenMap
{
    ID3D11DeviceContext* ctx;
    ID3D11Resource* res;
    void* data;
    UINT bytes;
};
struct PgUpload
{
    ID3D11Resource* res;
    unsigned long long hash;
};
static __declspec(thread) PgOpenMap t_pgMaps[8];
static __declspec(thread) int t_pgMapCount = 0;
static __declspec(thread) PgUpload t_pgUploads[8];   // last upload per buffer on this thread (round-robin)
static __declspec(thread) int t_pgUploadNext = 0;
struct PgObjRec
{
    unsigned long long pose;
    LONG lastFrame;
    int run;   // frames in a row (gaps up to 2 frames allowed) with this pose at this place
};
static SRWLOCK g_pgObjLock = SRWLOCK_INIT;
static std::unordered_map<unsigned long long, PgObjRec>* g_pgObjs = NULL;
static volatile LONG g_pgFrameIdx = 0;   // presents (pg_frame_tick)
static volatile LONG g_pgBoneDraws = 0;   // counts since the last log line
static volatile LONG g_pgBoneNoUpload = 0;
static volatile LONG g_pgBoneStatic = 0;
static DWORD g_pgObjLogTick = 0;

static unsigned long long pg_hash_words(const void* p, int n)
{
    const unsigned int* u = static_cast<const unsigned int*>(p);
    unsigned long long h = 1469598103934665603ull;
    for (int i = 0; i < n; ++i)
    {
        h ^= u[i];
        h *= 1099511628211ull;
    }
    return h ^ (h >> 29);
}

static unsigned long long pg_mix(unsigned long long h, unsigned long long v)
{
    h ^= v + 0x9e3779b97f4a7c15ull + (h << 6) + (h >> 2);
    return h * 0xff51afd7ed558ccdull;
}

// HookMap (any context): remember cVSObject / VSBones-sized constant buffer maps while the probe GI is on
static void pg_track_map(ID3D11DeviceContext* ctx, ID3D11Resource* res, D3D11_MAP type, void* data)
{
    if (!g_pgEnable || data == NULL || type == D3D11_MAP_READ || res == NULL || t_pgMapCount >= 8)
    {
        return;
    }
    D3D11_RESOURCE_DIMENSION kind = D3D11_RESOURCE_DIMENSION_UNKNOWN;
    res->GetType(&kind);
    if (kind != D3D11_RESOURCE_DIMENSION_BUFFER)
    {
        return;
    }
    D3D11_BUFFER_DESC bd = {};
    static_cast<ID3D11Buffer*>(res)->GetDesc(&bd);
    if ((bd.BindFlags & D3D11_BIND_CONSTANT_BUFFER) == 0 || (bd.ByteWidth != 208u && bd.ByteWidth != 3072u))
    {
        return;
    }
    PgOpenMap& m = t_pgMaps[t_pgMapCount++];
    m.ctx = ctx;
    m.res = res;
    m.data = data;
    m.bytes = bd.ByteWidth;
}

// HookUnmap, before the real Unmap (the pointer is still valid): hash what was written
static void pg_on_unmap(ID3D11DeviceContext* ctx, ID3D11Resource* res)
{
    if (t_pgMapCount == 0)
    {
        return;
    }
    int k = t_pgMapCount - 1;
    for (; k >= 0; --k)
    {
        if (t_pgMaps[k].res == res && t_pgMaps[k].ctx == ctx)
        {
            break;
        }
    }
    if (k < 0)
    {
        return;
    }
    const float* f = static_cast<const float*>(t_pgMaps[k].data);
    const unsigned long long h = t_pgMaps[k].bytes == 208u ? pg_hash_words(f + 16, 12) : pg_hash_words(f, 384);
    int slot = -1;
    for (int i = 0; i < 8; ++i)
    {
        if (t_pgUploads[i].res == res)
        {
            slot = i;
            break;
        }
    }
    if (slot < 0)
    {
        slot = t_pgUploadNext;
        t_pgUploadNext = (t_pgUploadNext + 1) & 7;
    }
    t_pgUploads[slot].res = res;
    t_pgUploads[slot].hash = h;
    for (; k + 1 < t_pgMapCount; ++k)
    {
        t_pgMaps[k] = t_pgMaps[k + 1];
    }
    --t_pgMapCount;
}

static int pg_upload_hash(ID3D11Buffer* b, unsigned long long* h)
{
    for (int i = 0; i < 8; ++i)
    {
        if (b != NULL && t_pgUploads[i].res == b)
        {
            *h = t_pgUploads[i].hash;
            return 1;
        }
    }
    return 0;
}

// vx_after_draw, a non-instanced G-buffer draw whose VS takes bone inputs: 1 = static (the persistent world)
static int pg_static_draw(ID3D11DeviceContext* ctx, UINT count, UINT start, INT base)
{
    ID3D11Buffer* cbs[2] = { NULL, NULL };
    ctx->VSGetConstantBuffers(5, 2, cbs);
    unsigned long long hw = 0;
    unsigned long long hb = 0;
    const int known = pg_upload_hash(cbs[0], &hw) && pg_upload_hash(cbs[1], &hb);
    gi_release((IUnknown**)&cbs[0]);
    gi_release((IUnknown**)&cbs[1]);
    InterlockedIncrement(&g_pgBoneDraws);
    if (!known)
    {
        InterlockedIncrement(&g_pgBoneNoUpload);
        return 0;
    }
    ID3D11Buffer* ib = NULL;
    DXGI_FORMAT fmt = DXGI_FORMAT_UNKNOWN;
    UINT off = 0;
    ctx->IAGetIndexBuffer(&ib, &fmt, &off);
    const unsigned long long key = pg_mix(pg_mix(pg_mix((unsigned long long)(uintptr_t)ib, off),
        ((unsigned long long)start << 32) ^ (unsigned long long)(unsigned)base), ((unsigned long long)count << 32) ^ hw);
    gi_release((IUnknown**)&ib);
    const LONG frame = g_pgFrameIdx;
    int run = 0;
    AcquireSRWLockExclusive(&g_pgObjLock);
    if (g_pgObjs == NULL)
    {
        g_pgObjs = new std::unordered_map<unsigned long long, PgObjRec>();
    }
    PgObjRec& r = (*g_pgObjs)[key];
    if (r.run > 0 && r.pose == hb && frame - r.lastFrame <= 3)
    {
        if (frame != r.lastFrame)
        {
            r.run = r.run < 1000 ? r.run + 1 : r.run;
        }
    }
    else
    {
        r.run = 1;
        r.pose = hb;
    }
    r.lastFrame = frame;
    run = r.run;
    if (g_pgObjs->size() > 200000u)
    {
        // forget objects not drawn for ~600 frames (keeps the table small while the player travels)
        for (std::unordered_map<unsigned long long, PgObjRec>::iterator it = g_pgObjs->begin(); it != g_pgObjs->end();)
        {
            if (frame - it->second.lastFrame > 600)
            {
                it = g_pgObjs->erase(it);
            }
            else
            {
                ++it;
            }
        }
    }
    ReleaseSRWLockExclusive(&g_pgObjLock);
    if (run >= 3)
    {
        InterlockedIncrement(&g_pgBoneStatic);
        return 1;
    }
    return 0;
}

// once a frame (pg_frame_tick): the frame index, and every 30 s while the probe GI is on a log line of the decisions
static void pg_objects_frame(void)
{
    InterlockedIncrement(&g_pgFrameIdx);
    if (!g_pgEnable)
    {
        return;
    }
    const DWORD now = GetTickCount();
    if (g_pgObjLogTick == 0)
    {
        g_pgObjLogTick = now;
        return;
    }
    if (now - g_pgObjLogTick < 30000u)
    {
        return;
    }
    g_pgObjLogTick = now;
    size_t objs = 0;
    AcquireSRWLockShared(&g_pgObjLock);
    objs = g_pgObjs != NULL ? g_pgObjs->size() : 0;
    ReleaseSRWLockShared(&g_pgObjLock);
    const LONG d = InterlockedExchange(&g_pgBoneDraws, 0);
    const LONG nu = InterlockedExchange(&g_pgBoneNoUpload, 0);
    const LONG st = InterlockedExchange(&g_pgBoneStatic, 0);
    char line[300];
    _snprintf_s(line, sizeof(line), _TRUNCATE, "mgsvcs_core: probe GI static test (30 s): %ld G-buffer draws with bone shaders, %ld put "
        "in the persistent world (%.0f %%), %ld without a known upload, %ld kept per-frame; %lu objects tracked", (long)d, (long)st,
        d > 0 ? 100.0 * st / d : 0.0, (long)nu, (long)(d - st - nu), (unsigned long)objs);
    log_core(line);
}

static void pg_frame_tick(IDXGISwapChain* swap, volatile int profOn)
{
    pg_objects_frame();   // amendment 14: the frame index for the static test (every present, profiler or not)
    if (!profOn || swap == NULL)
    {
        return;
    }
    ID3D11Device* dev = NULL;
    if (FAILED(swap->GetDevice(__uuidof(ID3D11Device), (void**)&dev)) || dev == NULL)
    {
        return;
    }
    ID3D11DeviceContext* ic = NULL;
    dev->GetImmediateContext(&ic);
    if (ic != NULL)
    {
        // collect what has finished
        for (int i = 0; i < 4; ++i)
        {
            if (g_pgFrameUsed[i] != 2)
            {
                continue;
            }
            D3D11_QUERY_DATA_TIMESTAMP_DISJOINT dd = {};
            UINT64 a = 0;
            UINT64 b = 0;
            if (ic->GetData(g_pgFrameQ[i].dj, &dd, sizeof(dd), D3D11_ASYNC_GETDATA_DONOTFLUSH) == S_OK &&
                ic->GetData(g_pgFrameQ[i].t0, &a, sizeof(a), D3D11_ASYNC_GETDATA_DONOTFLUSH) == S_OK &&
                ic->GetData(g_pgFrameQ[i].t1, &b, sizeof(b), D3D11_ASYNC_GETDATA_DONOTFLUSH) == S_OK)
            {
                if (!dd.Disjoint && dd.Frequency != 0 && b >= a)
                {
                    const float ms = (float)((double)(b - a) / (double)dd.Frequency * 1000.0);
                    g_pgFrameMs = g_pgFrameLast == 0 ? ms : g_pgFrameMs * 0.9f + ms * 0.1f;
                    g_pgFrameLast = GetTickCount();
                }
                g_pgFrameUsed[i] = 0;
            }
        }
        // close the frame in flight, open the next
        if (g_pgFrameOpen >= 0)
        {
            ic->End(g_pgFrameQ[g_pgFrameOpen].t1);
            ic->End(g_pgFrameQ[g_pgFrameOpen].dj);
            g_pgFrameUsed[g_pgFrameOpen] = 2;
            g_pgFrameOpen = -1;
        }
        const int k = g_pgFrameNext;
        if (g_pgFrameUsed[k] == 0)
        {
            if (g_pgFrameQ[k].dj == NULL)
            {
                D3D11_QUERY_DESC qd = { D3D11_QUERY_TIMESTAMP_DISJOINT, 0 };
                dev->CreateQuery(&qd, &g_pgFrameQ[k].dj);
                qd.Query = D3D11_QUERY_TIMESTAMP;
                dev->CreateQuery(&qd, &g_pgFrameQ[k].t0);
                dev->CreateQuery(&qd, &g_pgFrameQ[k].t1);
            }
            if (g_pgFrameQ[k].dj != NULL && g_pgFrameQ[k].t0 != NULL && g_pgFrameQ[k].t1 != NULL)
            {
                ic->Begin(g_pgFrameQ[k].dj);
                ic->End(g_pgFrameQ[k].t0);
                g_pgFrameUsed[k] = 1;
                g_pgFrameOpen = k;
                g_pgFrameNext = (k + 1) & 3;
            }
        }
        ic->Release();
    }
    dev->Release();
}
