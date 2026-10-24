// One sun-visibility system (ADR-0056), layer T1: terrain sun visibility at every distance. Shaders: sunvis_terrain_cs.hlsl
// (bake + shadow top), sun_light_ps.hlsl TerrainSunVis (the lookup, b10 / t17). Included by mgsvcs_core.cpp after the water and
// atmosphere headers (it uses the river code's terrain capture and the atmosphere's light direction); the core calls
// sunvis_tick on the immediate context once a frame and sunvis_bind / sunvis_unbind round our sun draws.
//
// Why: Fox's sun-shadow map holds no terrain, so inside its range no hill ever shaded the land, and past it only the per-frame
// rays did, which moved with the view (human 2026-10-21: terrain shadows "flicker" from afar, on zoom, when aiming).
// What: three levels of 512 x 512 world-snapped nodes round the camera (2 m: a 1 km square, 8 m: 4 km, 16 m: 8 km). Each level
// has its heights (Fox's terrain via river_terrain.hlsli) and two slices of shadow tops: the one in use and the one being built.
// One job a frame: bake a level whose window moved, or build an eighth of a level's tops for the current light; a level's
// new tops are used only once all eight parts are done (no half-updated map is ever shown). Light from the atmosphere state
// (g_atmoFox.lightDir, the light the sun pass draws: sun by day, moon by night); a level is rebuilt when the light moved more than
// ~0.05 deg or its window moved. With the sun still (photo mode, held time) nothing runs.
// [lighting] sunvis_terrain (NOW TESTING, on; safe defaults off). Needs the river code's terrain capture (water on, river v3).
// Robustness (2026-10-22, before the first test): the far rays hand terrain over only to a whole, current map (all three levels,
// built for a light within 2 deg of Fox's); a capture older than 3 s (Mother Base, the ACC: no terrain drawn) turns it off; a
// pause in our sun pass with the camera moved (a load, a map change) throws everything away and waits for a capture of the new
// map; heights are re-baked every 3 / 6 / 12 s too, since Fox streams finer terrain in where the camera stands (identical heights
// give identical tops, so a re-bake that finds nothing new changes nothing on screen).
#pragma once

static const UINT kSvN = 512u;
static const float kSvCell[3] = { 2.0f, 8.0f, 16.0f };
static ID3D11ComputeShader* g_svtCs[2] = { NULL, NULL };   // 0 heights, 1 shadow tops
static ID3D11Texture2D* g_svtH = NULL;                       // heights, R32_FLOAT, one slice per level
static ID3D11UnorderedAccessView* g_svtHUav = NULL;
static ID3D11ShaderResourceView* g_svtHSrv = NULL;
static ID3D11Texture2D* g_svtS = NULL;                       // shadow tops (top, width), R32G32_FLOAT, two slices per level
static ID3D11UnorderedAccessView* g_svtSUav = NULL;
static ID3D11ShaderResourceView* g_svtSSrv = NULL;
static ID3D11Buffer* g_svtMax = NULL;                        // per level highest height (raw, 4 x uint)
static ID3D11UnorderedAccessView* g_svtMaxUav = NULL;
static ID3D11ShaderResourceView* g_svtMaxSrv = NULL;
static ID3D11Buffer* g_svtCsCb = NULL;                       // compute constants (sunvis_terrain_cs.hlsl b0)
static ID3D11Buffer* g_svtPsCb = NULL;                       // sun pass constants (sun_light_ps.hlsl b10)
static ID3D11SamplerState* g_svtSmp = NULL;                  // s4 for river_terrain.hlsli (linear wrap, as the river code)
static int g_svtFailed = 0;

struct SvLevel
{
    float hOrigin[2];   // the window its heights were baked for
    int hValid;
    float fOrigin[2];   // the shadow tops in use: their window, slice (-1 = none yet), the light they were built for
    int fSlice;
    float fLight[3];
    DWORD hTime;        // when its heights were last baked (GetTickCount)
    LONG hGen;          // its bakes; fGen = the bake its tops in use were built from
    LONG fGen;
    float fSoft;        // the softness its tops were built with
    DWORD pubN;         // the tick its tops were last published: the slice that retired is not rewritten for 3 ticks (command
                        // lists recorded before the swap may still read it)
};
static const DWORD kSvRebakeMs[3] = { 3000u, 6000u, 12000u };
static DWORD g_svtTickN = 0;               // sun-draw ticks
static double g_svtResetT = -1e9;          // water_now() at the last reset: bakes wait for a terrain capture made after it
static int g_svtCapReady = 0;              // ... and executed (0.1 s old): the copied constants are the new map's
static volatile LONG g_svtFresh = 0;       // the terrain capture is current (terrain drawn: not Mother Base, not the ACC)
static volatile LONG g_svtAligned = 0;     // every level has tops built for a light within 2 deg of the current one
static volatile LONG g_svtState = 0;       // menu: 0 idle, 1 no terrain, 2 building, 3 live, 4 the light jumped (rebuilding)
static volatile LONG g_svtResets = 0;
static LONG g_svtBuildGen = 0;
static float g_svtBuildSoft = 1.0f;
static SvLevel g_svtLv[3] = { { { 0, 0 }, 0, { 0, 0 }, -1, { 0, 0, 0 } }, { { 0, 0 }, 0, { 0, 0 }, -1, { 0, 0, 0 } },
    { { 0, 0 }, 0, { 0, 0 }, -1, { 0, 0, 0 } } };
static int g_svtBuildLevel = -1;     // the level whose new tops are being built (-1 = none)
static int g_svtBuildRow = 0;        // ... its next row
static int g_svtBuildSlice = 0;      // ... the slice they go to
static float g_svtBuildLight[3] = { 0, 0, 0 };
static float g_svtBuildOrigin[2] = { 0, 0 };
static float g_svtEye[3] = { 0, 0, 0 };   // the camera at the last sun draw (cPSScene row 20)
// the tops in use as the sun draws read them: written whole by sunvis_tick after a swap into the copy not in use, then the index
// flips, so a draw on another thread never sees one level's new slice with its old window (one frame shifted)
static float g_svtPub[2][12] = { { 0, 0, 2, -1, 0, 0, 8, -1, 0, 0, 16, -1 }, { 0, 0, 2, -1, 0, 0, 8, -1, 0, 0, 16, -1 } };
static volatile LONG g_svtPubIdx = 0;
static volatile LONG g_svtEyeTick = 0;
static volatile LONG g_svtBakes = 0;      // heights baked (menu)

// Our sun draw (any context): where the camera is, for the next tick's windows
static void sunvis_note_eye(ID3D11DeviceContext* ctx)
{
    ID3D11Buffer* scene = NULL;
    ctx->PSGetConstantBuffers(2, 1, &scene);
    if (scene == NULL)
    {
        return;
    }
    float r[kSceneCbBytes / 4];
    if (load_scene_upload(ctx, scene, r) || load_scene_upload_any(scene, r))
    {
        if (r[80] == r[80] && r[82] == r[82] && fabsf(r[80]) < 1e6f && fabsf(r[82]) < 1e6f)
        {
            g_svtEye[0] = r[80];
            g_svtEye[1] = r[81];
            g_svtEye[2] = r[82];
            InterlockedExchange(&g_svtEyeTick, (LONG)GetTickCount());
        }
    }
    scene->Release();
}

static int sunvis_ensure(ID3D11Device* dev)
{
    if (g_svtCs[1] != NULL)
    {
        return 1;
    }
    if (g_svtFailed || dev == NULL)
    {
        return 0;
    }
    int ok = 1;
    D3D11_TEXTURE2D_DESC td = {};
    td.Width = kSvN;
    td.Height = kSvN;
    td.MipLevels = 1;
    td.ArraySize = 3;
    td.Format = DXGI_FORMAT_R32_FLOAT;
    td.SampleDesc.Count = 1;
    td.Usage = D3D11_USAGE_DEFAULT;
    td.BindFlags = D3D11_BIND_UNORDERED_ACCESS | D3D11_BIND_SHADER_RESOURCE;
    ok = ok && SUCCEEDED(dev->CreateTexture2D(&td, NULL, &g_svtH)) &&
        SUCCEEDED(dev->CreateUnorderedAccessView(g_svtH, NULL, &g_svtHUav)) &&
        SUCCEEDED(dev->CreateShaderResourceView(g_svtH, NULL, &g_svtHSrv));
    td.ArraySize = 6;
    td.Format = DXGI_FORMAT_R32G32_FLOAT;
    ok = ok && SUCCEEDED(dev->CreateTexture2D(&td, NULL, &g_svtS)) &&
        SUCCEEDED(dev->CreateUnorderedAccessView(g_svtS, NULL, &g_svtSUav)) &&
        SUCCEEDED(dev->CreateShaderResourceView(g_svtS, NULL, &g_svtSSrv));
    if (ok)
    {
        D3D11_BUFFER_DESC bd = {};
        bd.ByteWidth = 16;
        bd.Usage = D3D11_USAGE_DEFAULT;
        bd.BindFlags = D3D11_BIND_UNORDERED_ACCESS | D3D11_BIND_SHADER_RESOURCE;
        bd.MiscFlags = D3D11_RESOURCE_MISC_BUFFER_ALLOW_RAW_VIEWS;
        ok = SUCCEEDED(dev->CreateBuffer(&bd, NULL, &g_svtMax));
        D3D11_UNORDERED_ACCESS_VIEW_DESC ud = {};
        ud.Format = DXGI_FORMAT_R32_TYPELESS;
        ud.ViewDimension = D3D11_UAV_DIMENSION_BUFFER;
        ud.Buffer.NumElements = 4;
        ud.Buffer.Flags = D3D11_BUFFER_UAV_FLAG_RAW;
        D3D11_SHADER_RESOURCE_VIEW_DESC sd = {};
        sd.Format = DXGI_FORMAT_R32_TYPELESS;
        sd.ViewDimension = D3D11_SRV_DIMENSION_BUFFEREX;
        sd.BufferEx.NumElements = 4;
        sd.BufferEx.Flags = D3D11_BUFFEREX_SRV_FLAG_RAW;
        ok = ok && SUCCEEDED(dev->CreateUnorderedAccessView(g_svtMax, &ud, &g_svtMaxUav)) &&
            SUCCEEDED(dev->CreateShaderResourceView(g_svtMax, &sd, &g_svtMaxSrv));
    }
    if (ok)
    {
        D3D11_BUFFER_DESC cd = {};
        cd.ByteWidth = 96;   // g_lvl[3], g_job, g_light, g_misc
        cd.Usage = D3D11_USAGE_DEFAULT;
        cd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
        ok = SUCCEEDED(dev->CreateBuffer(&cd, NULL, &g_svtCsCb));
        D3D11_SAMPLER_DESC smd = {};
        smd.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
        smd.AddressU = smd.AddressV = smd.AddressW = D3D11_TEXTURE_ADDRESS_WRAP;
        smd.MaxLOD = D3D11_FLOAT32_MAX;
        ok = ok && SUCCEEDED(dev->CreateSamplerState(&smd, &g_svtSmp));
    }
    if (ok)
    {
        D3D_SHADER_MACRO mh[2] = { { "SV_PASS_H", "1" }, { NULL, NULL } };
        D3D_SHADER_MACRO ms[2] = { { "SV_PASS_S", "1" }, { NULL, NULL } };
        g_svtCs[0] = gi_compile_cs(dev, "sunvis_terrain_cs.hlsl", mh);
        g_svtCs[1] = g_svtCs[0] != NULL ? gi_compile_cs(dev, "sunvis_terrain_cs.hlsl", ms) : NULL;
        ok = g_svtCs[0] != NULL && g_svtCs[1] != NULL;
    }
    if (!ok)
    {
        g_svtFailed = 1;
        gi_release((IUnknown**)&g_svtCs[0]);
        gi_release((IUnknown**)&g_svtCs[1]);
        log_core("mgsvcs_core: terrain sun visibility (ADR-0056 T1) not available (resources or shaders, see above); the sun pass "
                 "stays as it was");
        return 0;
    }
    g_svtOk = 1;
    log_core("mgsvcs_core: terrain sun visibility (ADR-0056 T1) ready: 3 levels x 512^2 (2 / 8 / 16 m), every distance");
    return 1;
}

// T1 is in the sun light this frame (the far sun rays then leave terrain casters to it: rt_sun_rays_const bit 31). All or
// nothing: a whole map (three levels) for the current terrain and light, else the terrain shades as it did before T1.
static int sunvis_terrain_live(void)
{
    if (!g_svtTerrain || !g_svtOk || g_sunLive != 1 || !g_svtFresh || !g_svtAligned)
    {
        return 0;
    }
    const float* v = g_svtPub[g_svtPubIdx & 1];
    return v[3] >= 0.0f && v[7] >= 0.0f && v[11] >= 0.0f;
}

// A load or a map change: nothing built so far is shown again (the next map's terrain is another), and bakes wait for a capture
// of the terrain made after this moment
static void sunvis_reset(void)
{
    for (int k = 0; k < 3; ++k)
    {
        g_svtLv[k].hValid = 0;
        g_svtLv[k].fSlice = -1;
        g_svtLv[k].pubN = g_svtTickN;
    }
    g_svtBuildLevel = -1;
    g_svtResetT = water_now();
    g_svtCapReady = 0;
    InterlockedExchange(&g_svtAligned, 0);
    InterlockedIncrement(&g_svtResets);
}

static void sunvis_publish(void)
{
    const LONG next = (g_svtPubIdx & 1) ^ 1;
    float* v = g_svtPub[next];
    for (int k = 0; k < 3; ++k)
    {
        v[k * 4 + 0] = g_svtLv[k].fOrigin[0];
        v[k * 4 + 1] = g_svtLv[k].fOrigin[1];
        v[k * 4 + 2] = kSvCell[k];
        v[k * 4 + 3] = g_svtLv[k].fSlice >= 0 ? (float)g_svtLv[k].fSlice : -1.0f;
    }
    InterlockedExchange(&g_svtPubIdx, next);
}

static void sunvis_tick(ID3D11DeviceContext* ctx)
{
    static LONG lastEye = 0;
    if (!g_svtTerrain || g_svtFailed || ctx == NULL || ctx->GetType() != D3D11_DEVICE_CONTEXT_IMMEDIATE)
    {
        return;
    }
    static float lastEyePos[3] = { 0, 0, 0 };
    const LONG eyeTick = g_svtEyeTick;
    const DWORD now = GetTickCount();
    if (eyeTick == lastEye || eyeTick == 0 || now - (DWORD)eyeTick > 1000)
    {
        return;   // one job per sun draw (a frame), and only while the sun pass runs
    }
    // our sun pass stopped for a while and the camera is elsewhere now: a load (another map, a checkpoint) -> start again
    const DWORD gap = lastEye != 0 ? (DWORD)eyeTick - (DWORD)lastEye : 0u;
    const float mx = g_svtEye[0] - lastEyePos[0], my = g_svtEye[1] - lastEyePos[1], mz = g_svtEye[2] - lastEyePos[2];
    lastEye = eyeTick;
    memcpy(lastEyePos, g_svtEye, sizeof(lastEyePos));
    ++g_svtTickN;
    if (gap > 2000u && mx * mx + my * my + mz * mz > 4.0f)
    {
        sunvis_reset();
        sunvis_publish();
        char line[200];
        _snprintf_s(line, sizeof(line), _TRUNCATE, "mgsvcs_core: terrain sun visibility (ADR-0056 T1): the sun pass paused %.1f s and "
            "the camera moved %.0f m (a load): rebuilt from the new terrain", (double)gap / 1000.0,
            (double)sqrtf(mx * mx + my * my + mz * mz));
        log_core(line);
    }
    // the river code's terrain capture: current (terrain is drawn), and one made after the last reset has reached the GPU
    const double wnow = water_now();
    const double capT = g_river3TerrainT;
    const int fresh = g_river3TerrainSeen && capT > g_svtResetT && wnow - capT < 3.0;
    InterlockedExchange(&g_svtFresh, fresh);
    if (fresh && wnow - capT > 0.1)
    {
        g_svtCapReady = 1;
    }
    if (!fresh)
    {
        InterlockedExchange(&g_svtState, 1);
    }
    if (g_atmoFox.tick == 0 || now - g_atmoFox.tick > 2000 || g_atmoFox.lightDir[3] < 0.5f)
    {
        return;   // no light direction yet (the atmosphere state is read back twice a second)
    }
    ID3D11Device* dev = NULL;
    ctx->GetDevice(&dev);
    const int ready = dev != NULL && sunvis_ensure(dev);
    if (dev != NULL)
    {
        dev->Release();
    }
    if (!ready)
    {
        return;
    }
    float light[3] = { g_atmoFox.lightDir[0], g_atmoFox.lightDir[1], g_atmoFox.lightDir[2] };
    const float ll = sqrtf(light[0] * light[0] + light[1] * light[1] + light[2] * light[2]);
    if (!(ll > 0.5f))
    {
        return;
    }
    light[0] /= ll;
    light[1] /= ll;
    light[2] /= ll;
    float want[3][2];
    for (int k = 0; k < 3; ++k)
    {
        const float snap = kSvCell[k] * 16.0f;
        const float half = kSvCell[k] * (float)(kSvN / 2u);
        want[k][0] = floorf(g_svtEye[0] / snap) * snap - half;
        want[k][1] = floorf(g_svtEye[2] / snap) * snap - half;
    }
    // CS state round our dispatches (immediate context, between the game's command lists)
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
    float c[24] = {};
    for (int k = 0; k < 3; ++k)
    {
        c[k * 4 + 0] = g_svtLv[k].hOrigin[0];
        c[k * 4 + 1] = g_svtLv[k].hOrigin[1];
        c[k * 4 + 2] = kSvCell[k];
        c[k * 4 + 3] = g_svtLv[k].hValid ? 1.0f : 0.0f;
    }
    // g_misc: penumbra width per metre of occluder distance (the sun disc, 0.53 deg x softness), the smallest width (cells),
    // s_min (cells: the slope at the point itself is Fox's N.L), nodes per side
    c[20] = 0.0093f * (g_svtSoft < 0.1f ? 0.1f : g_svtSoft);
    c[21] = 0.5f;
    c[22] = 2.0f;
    c[23] = (float)kSvN;
    // 1) a level whose heights are not for its window, or are due a re-bake: bake it (this frame's one job)
    int baked = 0;
    if (g_svtBuildLevel < 0 && fresh && g_svtCapReady)
    {
        for (int k = 0; k < 3 && !baked; ++k)
        {
            if (g_svtLv[k].hValid && g_svtLv[k].hOrigin[0] == want[k][0] && g_svtLv[k].hOrigin[1] == want[k][1] &&
                now - g_svtLv[k].hTime < kSvRebakeMs[k])
            {
                continue;
            }
            AcquireSRWLockShared(&g_waterLock);   // the river code swaps these under it
            ID3D11Buffer* objCb = g_river3ObjCb;
            ID3D11Buffer* matCb = g_river3MatCb;
            ID3D11ShaderResourceView* tile = g_river3TileSrv;
            ID3D11ShaderResourceView* atlas = g_river3AtlasSrv;
            if (g_river3TerrainSeen && objCb != NULL && matCb != NULL && tile != NULL && atlas != NULL)
            {
                const UINT zero[4] = { 0u, 0u, 0u, 0u };
                D3D11_BOX box = { (UINT)k * 4u, 0u, 0u, (UINT)k * 4u + 4u, 1u, 1u };
                ctx->UpdateSubresource(g_svtMax, 0, &box, zero, 0, 0);
                float cb[24];
                memcpy(cb, c, sizeof(cb));
                cb[k * 4 + 0] = want[k][0];
                cb[k * 4 + 1] = want[k][1];
                cb[k * 4 + 3] = 1.0f;
                cb[12] = (float)k;     // job: level
                cb[13] = 0.0f;         // first row
                cb[14] = (float)kSvN;  // rows
                cb[15] = (float)k;     // the level's height slice
                ctx->UpdateSubresource(g_svtCsCb, 0, NULL, cb, 0, 0);
                ID3D11Buffer* cbs[8] = { g_svtCsCb, NULL, NULL, NULL, NULL, NULL, objCb, matCb };
                ctx->CSSetConstantBuffers(0, 8, cbs);
                ID3D11ShaderResourceView* srvs[6] = { NULL, NULL, NULL, NULL, tile, atlas };
                ctx->CSSetShaderResources(0, 6, srvs);
                ctx->CSSetSamplers(4, 1, &g_svtSmp);
                ID3D11UnorderedAccessView* uavs[2] = { g_svtHUav, g_svtMaxUav };
                ctx->CSSetUnorderedAccessViews(0, 2, uavs, NULL);
                ctx->CSSetShader(g_svtCs[0], NULL, 0);
                ctx->Dispatch(kSvN / 8u, kSvN / 8u, 1);
                g_svtLv[k].hOrigin[0] = want[k][0];
                g_svtLv[k].hOrigin[1] = want[k][1];
                g_svtLv[k].hValid = 1;
                g_svtLv[k].hTime = now;
                ++g_svtLv[k].hGen;
                InterlockedIncrement(&g_svtBakes);
            }
            ReleaseSRWLockShared(&g_waterLock);
            baked = 1;   // tried this frame's job (without the terrain capture nothing is built yet)
        }
    }
    // 2) else build a level's tops: start one whose tops are stale (window, heights, light or softness), then an eighth a frame
    const float soft = g_svtSoft < 0.1f ? 0.1f : g_svtSoft;
    if (!baked)
    {
        if (g_svtBuildLevel < 0)
        {
            for (int k = 0; k < 3; ++k)
            {
                const SvLevel& L = g_svtLv[k];
                if (!L.hValid || g_svtTickN - L.pubN < 3u)
                {
                    continue;
                }
                const float dx = L.fLight[0] - light[0], dy = L.fLight[1] - light[1], dz = L.fLight[2] - light[2];
                const int stale = L.fSlice < 0 || L.fOrigin[0] != L.hOrigin[0] || L.fOrigin[1] != L.hOrigin[1] ||
                    L.fGen != L.hGen || L.fSoft != soft || dx * dx + dy * dy + dz * dz > 0.000873f * 0.000873f;   // ~0.05 deg
                if (stale)
                {
                    g_svtBuildLevel = k;
                    g_svtBuildRow = 0;
                    g_svtBuildSlice = L.fSlice == k * 2 ? k * 2 + 1 : k * 2;
                    memcpy(g_svtBuildLight, light, sizeof(light));
                    g_svtBuildOrigin[0] = L.hOrigin[0];
                    g_svtBuildOrigin[1] = L.hOrigin[1];
                    g_svtBuildGen = L.hGen;
                    g_svtBuildSoft = soft;
                    break;
                }
            }
        }
        const int k = g_svtBuildLevel;
        if (k >= 0)
        {
            if (g_svtLv[k].hOrigin[0] != g_svtBuildOrigin[0] || g_svtLv[k].hOrigin[1] != g_svtBuildOrigin[1])
            {
                g_svtBuildRow = 0;   // its heights moved under the build: start the level again
                g_svtBuildOrigin[0] = g_svtLv[k].hOrigin[0];
                g_svtBuildOrigin[1] = g_svtLv[k].hOrigin[1];
            }
            const int rows = (int)kSvN / 8;   // an eighth of a level a frame: <= ~0.4 ms at a 15 deg sun (tests/emu/sunvis_emu.cpp)
            float cb[24];
            memcpy(cb, c, sizeof(cb));
            cb[12] = (float)k;
            cb[13] = (float)g_svtBuildRow;
            cb[14] = (float)rows;
            cb[15] = (float)g_svtBuildSlice;
            cb[16] = g_svtBuildLight[0];
            cb[17] = g_svtBuildLight[1];
            cb[18] = g_svtBuildLight[2];
            cb[19] = 1.0f;
            cb[20] = 0.0093f * g_svtBuildSoft;
            ctx->UpdateSubresource(g_svtCsCb, 0, NULL, cb, 0, 0);
            ctx->CSSetShader(g_svtCs[1], NULL, 0);
            ID3D11Buffer* cbs[1] = { g_svtCsCb };
            ctx->CSSetConstantBuffers(0, 1, cbs);
            ID3D11ShaderResourceView* srvs[2] = { g_svtHSrv, g_svtMaxSrv };
            ctx->CSSetShaderResources(0, 2, srvs);
            ID3D11UnorderedAccessView* uavs[2] = { g_svtSUav, NULL };
            ctx->CSSetUnorderedAccessViews(0, 2, uavs, NULL);
            ctx->Dispatch(kSvN / 8u, (UINT)rows / 8u, 1);
            g_svtBuildRow += rows;
            if (g_svtBuildRow >= (int)kSvN)
            {
                g_svtLv[k].fSlice = g_svtBuildSlice;
                g_svtLv[k].fOrigin[0] = g_svtBuildOrigin[0];
                g_svtLv[k].fOrigin[1] = g_svtBuildOrigin[1];
                memcpy(g_svtLv[k].fLight, g_svtBuildLight, sizeof(g_svtBuildLight));
                g_svtLv[k].fGen = g_svtBuildGen;
                g_svtLv[k].fSoft = g_svtBuildSoft;
                g_svtLv[k].pubN = g_svtTickN;
                g_svtBuildLevel = -1;
                InterlockedIncrement(&g_svtBuilds);
                sunvis_publish();
            }
        }
    }
    // every level's tops within 2 deg of the light now (a jump: the switch to the moon, the photo-mode time slider -> off until
    // rebuilt, never shadows cast the wrong way)
    int aligned = 1;
    for (int k = 0; k < 3; ++k)
    {
        const SvLevel& L = g_svtLv[k];
        const float d = L.fLight[0] * light[0] + L.fLight[1] * light[1] + L.fLight[2] * light[2];
        aligned = aligned && L.fSlice >= 0 && d > 0.99939f;
    }
    InterlockedExchange(&g_svtAligned, aligned);
    int built = g_svtLv[0].fSlice >= 0 && g_svtLv[1].fSlice >= 0 && g_svtLv[2].fSlice >= 0;
    InterlockedExchange(&g_svtState, !fresh ? 1 : (!built ? 2 : (aligned ? 3 : 4)));
    // a status line every 30 s: how much of the time T1 shaded, and why not (2026-10-22: the first in-game test could not tell)
    static LONG cnt[5] = { 0, 0, 0, 0, 0 };   // live, no terrain capture, building, built but not live (our sun pass), light moved
    static DWORD logT = 0;
    const int st = !fresh ? 1 : (!built ? 2 : (aligned ? (sunvis_terrain_live() ? 0 : 3) : 4));
    ++cnt[st];
    if (logT == 0)
    {
        logT = now;
    }
    if (now - logT > 30000)
    {
        const LONG all = cnt[0] + cnt[1] + cnt[2] + cnt[3] + cnt[4];
        const float d0 = g_svtLv[0].fLight[0] * light[0] + g_svtLv[0].fLight[1] * light[1] + g_svtLv[0].fLight[2] * light[2];
        char line[320];
        _snprintf_s(line, sizeof(line), _TRUNCATE, "mgsvcs_core: terrain sun visibility (ADR-0056 T1), last 30 s: live %.0f %% of %ld "
            "frames (no terrain capture %ld, building %ld, not our sun pass %ld, light moved %ld); %ld level builds, %ld bakes, %ld "
            "resets; light elevation %.1f deg, level 0 built %.2f deg from it, window (%.0f, %.0f)", all > 0 ? 100.0 * cnt[0] / all :
            0.0, (long)all, (long)cnt[1], (long)cnt[2], (long)cnt[3], (long)cnt[4], (long)g_svtBuilds, (long)g_svtBakes,
            (long)g_svtResets, (double)(asinf(light[1] < -1.0f ? -1.0f : (light[1] > 1.0f ? 1.0f : light[1])) * 57.2958f),
            (double)(acosf(d0 < -1.0f ? -1.0f : (d0 > 1.0f ? 1.0f : d0)) * 57.2958f), (double)g_svtLv[0].fOrigin[0],
            (double)g_svtLv[0].fOrigin[1]);
        log_core(line);
        logT = now;
        memset(cnt, 0, sizeof(cnt));
    }
    ID3D11ShaderResourceView* noSrv[6] = {};
    ctx->CSSetShaderResources(0, 6, noSrv);
    ID3D11UnorderedAccessView* noUav[2] = {};
    ctx->CSSetUnorderedAccessViews(0, 2, noUav, NULL);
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
}

// Round our sun draw (sun_bind / the two unbind sites): b10 + t17 for TerrainSunVis, always something at b10 (zeros = off)
static __declspec(thread) ID3D11Buffer* t_svtOldCb = NULL;
static __declspec(thread) ID3D11ShaderResourceView* t_svtOldSrv = NULL;
static __declspec(thread) int t_svtBound = 0;

// Any consumer's draw: the shared lookup's constants at PS b<cbSlot> and the tops at t<srvSlot> (sunvis.hlsli), the old bindings
// kept in *oldCb / *oldSrv for sunvis_unbind_at. Always something at the constants (zeros = off), with T1 off too.
static void sunvis_bind_at(ID3D11DeviceContext* ctx, UINT cbSlot, UINT srvSlot, ID3D11Buffer** oldCb, ID3D11ShaderResourceView** oldSrv)
{
    *oldCb = NULL;
    *oldSrv = NULL;
    if (g_svtPsCb == NULL)
    {
        // made once by whichever thread gets here first
        ID3D11Device* dev = NULL;
        ctx->GetDevice(&dev);
        if (dev != NULL)
        {
            D3D11_BUFFER_DESC cd = {};
            cd.ByteWidth = 64;
            cd.Usage = D3D11_USAGE_DEFAULT;
            cd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
            const float zero[16] = {};
            D3D11_SUBRESOURCE_DATA init = { zero, 0, 0 };
            ID3D11Buffer* nb = NULL;
            if (SUCCEEDED(dev->CreateBuffer(&cd, &init, &nb)) &&
                InterlockedCompareExchangePointer((PVOID*)&g_svtPsCb, nb, NULL) != NULL)
            {
                nb->Release();   // another thread made it first
            }
            dev->Release();
        }
        if (g_svtPsCb == NULL)
        {
            return;
        }
    }
    float v[16] = {};
    memcpy(v, g_svtPub[g_svtPubIdx & 1], sizeof(g_svtPub[0]));
    const int live = sunvis_terrain_live();
    for (int k = 0; k < 3; ++k)
    {
        v[k * 4 + 3] = live ? v[k * 4 + 3] : -1.0f;
    }
    v[12] = live ? 1.0f : 0.0f;
    v[13] = (float)kSvN;
    v[14] = g_svtBias;
    v[15] = g_svtBiasPerM;
    ctx->UpdateSubresource(g_svtPsCb, 0, NULL, v, 0, 0);
    ctx->PSGetConstantBuffers(cbSlot, 1, oldCb);
    ctx->PSGetShaderResources(srvSlot, 1, oldSrv);
    ctx->PSSetConstantBuffers(cbSlot, 1, &g_svtPsCb);
    ID3D11ShaderResourceView* sv = live ? g_svtSSrv : NULL;
    ctx->PSSetShaderResources(srvSlot, 1, &sv);
}

static void sunvis_unbind_at(ID3D11DeviceContext* ctx, UINT cbSlot, UINT srvSlot, ID3D11Buffer** oldCb, ID3D11ShaderResourceView** oldSrv)
{
    ctx->PSSetConstantBuffers(cbSlot, 1, oldCb);
    ctx->PSSetShaderResources(srvSlot, 1, oldSrv);
    gi_release((IUnknown**)oldCb);
    gi_release((IUnknown**)oldSrv);
}

// Our sun draws (sun_bind / the two unbind sites in the core): b10 / t17 (sun_light_ps.hlsl), and where the camera is for T1
static void sunvis_bind(ID3D11DeviceContext* ctx)
{
    if (g_svtTerrain && !g_svtFailed)
    {
        sunvis_note_eye(ctx);
    }
    sunvis_bind_at(ctx, 10, 17, &t_svtOldCb, &t_svtOldSrv);
    t_svtBound = 1;
}

static void sunvis_unbind(ID3D11DeviceContext* ctx)
{
    if (!t_svtBound)
    {
        return;
    }
    t_svtBound = 0;
    sunvis_unbind_at(ctx, 10, 17, &t_svtOldCb, &t_svtOldSrv);
}

// Snapshot (mgsvcs_snapshot.h, the COMBINE capture): the tops in use, the three levels stacked into one 512 x 1536 texture
// (the snapshot copies plain 2D textures), and a text line with their windows. Returns NULL while T1 has made nothing.
static ID3D11Texture2D* g_svtSnapTex = NULL;

static ID3D11Texture2D* sunvis_snap_prepare(ID3D11DeviceContext* ctx, char* line, size_t lineSize)
{
    if (g_svtS == NULL || ctx == NULL)
    {
        return NULL;
    }
    if (g_svtSnapTex == NULL)
    {
        ID3D11Device* dev = NULL;
        ctx->GetDevice(&dev);
        if (dev == NULL)
        {
            return NULL;
        }
        D3D11_TEXTURE2D_DESC td = {};
        td.Width = kSvN;
        td.Height = kSvN * 3u;
        td.MipLevels = 1;
        td.ArraySize = 1;
        td.Format = DXGI_FORMAT_R32G32_FLOAT;
        td.SampleDesc.Count = 1;
        td.Usage = D3D11_USAGE_DEFAULT;
        td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        dev->CreateTexture2D(&td, NULL, &g_svtSnapTex);
        dev->Release();
        if (g_svtSnapTex == NULL)
        {
            return NULL;
        }
    }
    for (int k = 0; k < 3; ++k)
    {
        if (g_svtLv[k].fSlice >= 0)
        {
            ctx->CopySubresourceRegion(g_svtSnapTex, 0, 0, (UINT)k * kSvN, 0, g_svtS,
                D3D11CalcSubresource(0, (UINT)g_svtLv[k].fSlice, 1), NULL);
        }
    }
    _snprintf_s(line, lineSize, _TRUNCATE,
        "SUNVIS levels (origin x, origin z, cell, slice; light the tops were built for): %.1f %.1f %.0f %d (%.4f %.4f %.4f) | "
        "%.1f %.1f %.0f %d (%.4f %.4f %.4f) | %.1f %.1f %.0f %d (%.4f %.4f %.4f) | live %d bias %.3f per m %.4f",
        g_svtLv[0].fOrigin[0], g_svtLv[0].fOrigin[1], kSvCell[0], g_svtLv[0].fSlice, g_svtLv[0].fLight[0], g_svtLv[0].fLight[1],
        g_svtLv[0].fLight[2], g_svtLv[1].fOrigin[0], g_svtLv[1].fOrigin[1], kSvCell[1], g_svtLv[1].fSlice, g_svtLv[1].fLight[0],
        g_svtLv[1].fLight[1], g_svtLv[1].fLight[2], g_svtLv[2].fOrigin[0], g_svtLv[2].fOrigin[1], kSvCell[2], g_svtLv[2].fSlice,
        g_svtLv[2].fLight[0], g_svtLv[2].fLight[1], g_svtLv[2].fLight[2], sunvis_terrain_live(), (double)g_svtBias,
        (double)g_svtBiasPerM);
    return g_svtSnapTex;
}
