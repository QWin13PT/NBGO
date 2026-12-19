// MGSV-CS terrain blending (ADR-0072 B2). Included once in mgsvcs_core.cpp after mgsvcs_wall_relief.h (same translation
// unit: uses the ground module's terrain and camera-velocity shader lists g_gTerrainPs / g_gCamVelPs, ground_copy_for,
// ground_dss_nowrite, water_compile_entry, JitterScope, g_origPSSet, log_core).
//
// Where a still object meets the ground, its foot takes the ground's own material (src/shaders/custom/terrain_blend_ps.hlsl;
// offline: tests/emu/run_terrain_blend_emu.bat). Per frame:
//   - at Fox's terrain colour draws (deferred contexts): its three G-buffer targets, terrain textures (PS t0-t2 atlases,
//     t4 tile map, t6-t8 weight / select / class maps, VS t1 height atlas) and constants (PS b4, VS b4 / b5, copied on the
//     GPU once a frame) are kept, and each draw is drawn once more with ps_terrain_mask into our terrain mask (A8, Fox's
//     depth EQUAL, its own vertex stages: on the ground relief's carved terrain from inside ground_terrain_draw)
//   - at the camera-velocity draw (the G-buffer finished, nothing lit): copies of the three targets, then one full-screen
//     draw into Fox's targets with Fox's cPSScene (b2) left bound; the mask is cleared for the next frame
// Style 2, TERRAIN OVER (amendment 7, the default; the method of ENB / Community Shaders' terrain blending in Skyrim,
// human: "Do it Skyrim's way"): no full-screen pass and no mask. At the first terrain colour draw of each command list
// Fox's target 2 is copied (the classes of what is drawn: rocks and cliffs are blended over); each terrain colour draw is
// drawn once more with ps_terrain_over (everything of the draw kept, Fox's depth read-only, test LESS: the ground only
// where it lies behind something), blended into Fox's targets as its ground decals are. Styles 0 / 1 (amendments 2-6)
// are archived: developer tools only.
// Off by default ([terrain_blend] visual = 0); every failure leaves Fox's frame as it is and is logged once.

static void menu_reset_button(const char* section);   // mgsvcs_menu.h
static int menu_all_off_now(void);                     // mgsvcs_menu.h
static int ini_set_int(const char* section, const char* key, int v);   // mgsvcs_menu.h

// ---- settings ([terrain_blend])
static int g_tbEnable = 1;        // arms the hooks (restart)
static int g_tbVisual = 0;        // the pass runs (WORLD > Terrain Blend (WIP)); not a live switch (companion mode keeps it)
static float g_tbBand = 0.5f;     // m: height of the blend above the ground
static float g_tbStrength = 1.0f; // weight at the ground
static float g_tbNoise = 0.0f;    // m: ragged edge (0 = a smooth gradient)
static float g_tbUp = 1.6f;       // band scale on up-facing surfaces (sand on ledges)
static float g_tbFade = 100.0f;   // m: fades out from here to +40 m
static float g_tbProbe = 0.6f;    // m: "stands up" probes at 1x and 2x this above the pixel
static float g_tbFlat = 0.0f;     // weight kept on things lower than the probes (flat stones)
static float g_tbTol = 1.0f;      // m: probe depth tolerance
static int g_tbGrass = 43;        // G-buffer class of grass and bushes (FINDINGS "Terrain blending B0")
static int g_tbRock = 19;         // the classes blended: rocks and cliffs (human: "the goal is mostly to blend rocks/cliffs")
static int g_tbRock2 = -1;        // a second class (-1 = none)
static float g_tbFillet = 2.0f;   // how fast the normal turns from the ground's (at the foot) back to the rock's
static int g_tbStyle = 2;         // 2 terrain over (amendment 7); archived: 0 foot dust (am. 6), 1 texture (am. 2-4)
static float g_tbGap = 3.0f;      // terrain over: the farthest the ground may lie behind the rock's surface (m)
static float g_tbContact = 0.08f; // m: the ground's own texture and normal at the contact (foot dust)
static float g_tbDustBlur = 16.0f;// the dust colour's blur (x the pixel's footprint on the ground)
static int g_tbDebug = 0;         // 0 look, 1 weight as grey, 2 the ground's material everywhere, 3 terrain mask red / rocks blue
static int g_tbLog = 1;

static void tblend_ini_line(const char* line, const char* val)
{
    const float f = (float)atof(val);
    const int i = atoi(val);
    if (strstr(line, "enable")) g_tbEnable = i != 0;
    else if (strstr(line, "visual")) g_tbVisual = i != 0;
    else if (strstr(line, "band")) g_tbBand = f > 0.05f ? (f < 3.0f ? f : 3.0f) : 0.05f;
    else if (strstr(line, "strength")) g_tbStrength = f < 0.0f ? 0.0f : (f > 1.0f ? 1.0f : f);
    else if (strstr(line, "noise")) g_tbNoise = f < 0.0f ? 0.0f : f;
    else if (strstr(line, "up_scale")) g_tbUp = f < 0.0f ? 0.0f : f;
    else if (strstr(line, "fade_start")) g_tbFade = f < 5.0f ? 5.0f : f;
    else if (strstr(line, "probe")) g_tbProbe = f < 0.1f ? 0.1f : f;
    else if (strstr(line, "flat_keep")) g_tbFlat = f < 0.0f ? 0.0f : (f > 1.0f ? 1.0f : f);
    else if (strstr(line, "tolerance")) g_tbTol = f < 0.1f ? 0.1f : f;
    else if (strstr(line, "grass_class")) g_tbGrass = i;
    else if (strstr(line, "rock_class2")) g_tbRock2 = i;
    else if (strstr(line, "rock_class")) g_tbRock = i;
    else if (strstr(line, "fillet")) g_tbFillet = f < 0.25f ? 0.25f : f;
    else if (strstr(line, "style")) g_tbStyle = i < 0 ? 0 : (i > 2 ? 2 : i);
    else if (strstr(line, "max_gap")) g_tbGap = f < 0.2f ? 0.2f : f;
    else if (strstr(line, "contact")) g_tbContact = f < 0.01f ? 0.01f : f;
    else if (strstr(line, "dust_blur")) g_tbDustBlur = f < 1.0f ? 1.0f : f;
    else if (strstr(line, "debug")) g_tbDebug = i;
    else if (strstr(line, "log")) g_tbLog = i != 0;
}

// ---- state
static SRWLOCK g_tbLock = SRWLOCK_INIT;                 // Fox's views below and the mask (draw threads vs the render thread)
static ID3D11RenderTargetView* g_tbRtv[3] = {};         // Fox's G-buffer targets
static ID3D11ShaderResourceView* g_tbSrv[8] = {};       // PS t0 t1 t2 t4 t6 t7 t8, VS t1 (height atlas)
static ID3D11Buffer* g_tbPsMat = NULL;                  // copies: Fox's terrain PS b4 (128 B), VS b5 (208 B), VS b4 (128 B)
static ID3D11Buffer* g_tbVsObj = NULL;
static ID3D11Buffer* g_tbVsMat = NULL;
static volatile LONG g_tbSeen = 0;                      // constants copied at least once
static volatile LONG g_tbCbFrame = -1;                  // frame of the last constant copy
static volatile LONG g_tbFrame = 0;                     // our frames (camera-velocity draws)
static ID3D11Texture2D* g_tbMask = NULL;                // A8: 1 where Fox's terrain colour pass drew
static ID3D11RenderTargetView* g_tbMaskRtv = NULL;
static ID3D11ShaderResourceView* g_tbMaskSrv = NULL;
static ID3D11Texture2D* g_tbCopy[3] = {};               // copies of the three targets (the pass reads them)
static ID3D11ShaderResourceView* g_tbCopyS[3] = {};
static ID3D11Resource* g_tbDepthRes = NULL;             // Fox's main depth and our views on it
static ID3D11ShaderResourceView* g_tbDepthS = NULL;
static ID3D11ShaderResourceView* g_tbStencilS = NULL;
static ID3D11VertexShader* g_tbVs = NULL;
static ID3D11PixelShader* g_tbPs = NULL;
static ID3D11PixelShader* g_tbMaskPs = NULL;
static ID3D11SamplerState* g_tbSmp[4] = {};             // s8 point wrap, s10 linear wrap, s11 linear clamp, s13 anisotropic clamp
static ID3D11Buffer* g_tbCb = NULL;                     // cTerrainBlend b12
static ID3D11RasterizerState* g_tbRs = NULL;
static ID3D11DepthStencilState* g_tbDss = NULL;
static int g_tbReady = 0;                               // 1 shaders and states made, -1 failed (off for the session)
static volatile LONG g_tbMaskDraws = 0, g_tbRuns = 0, g_tbSkips = 0;
static volatile LONG g_tbTerrDraws = 0;                  // Fox's terrain colour draws seen (the mask should match them)
static volatile LONG g_tbMaskMiss = 0;                   // ... of those, not replayed (no mask, depth or state)
static int g_tbSkipWhy = 0;                             // last reason a frame was skipped (log)
static double g_tbLogT = -1.0;
static int g_tbWasOn = 0;
static thread_local int t_tbMasked = 0;                 // this draw's mask replay is done (inside ground_terrain_draw)
// terrain over (style 2)
static ID3D11DepthStencilView* g_tbDepthRo = NULL;      // read-only depth + stencil view of Fox's main depth
static ID3D11PixelShader* g_tbOverPs = NULL;
static ID3D11BlendState* g_tbOverBs = NULL;             // source alpha into colour rgb, normal rgb, roughness / specular rg
static ID3D11DepthStencilState* g_tbOverDss = NULL;     // test LESS (reversed depth: behind what is there), no writes
static volatile LONG g_tbOverDraws = 0, g_tbOverMiss = 0, g_tbListCopies = 0;
#define TB_LISTS 32
static SRWLOCK g_tbListLock = SRWLOCK_INIT;             // per context: target 2 copied in the command list being recorded
static ID3D11DeviceContext* g_tbListCtx[TB_LISTS] = {};
static int g_tbListCopied[TB_LISTS] = {};

template <typename T>
static void tblend_rel(T*& p)
{
    if (p != NULL)
    {
        p->Release();
        p = NULL;
    }
}

static int tblend_on(void)
{
    return g_tbEnable && g_tbVisual && g_tbReady != -1 && !menu_all_off_now();
}

static int tblend_is_terrain_ps(ID3D11PixelShader* ps)
{
    for (int i = 0; i < GROUND_TERRAIN_SLOTS && g_gTerrainPs[i] != NULL; ++i)
    {
        if (g_gTerrainPs[i] == ps) return 1;
    }
    return 0;
}

// Copy a bound constant buffer range (first n bytes) into ours; 0 if it is not there or too small.
static int tblend_copy_cb(ID3D11DeviceContext* ctx, ID3D11Buffer* fox, UINT first, ID3D11Buffer* ours, UINT n)
{
    if (fox == NULL || ours == NULL)
    {
        return 0;
    }
    D3D11_BUFFER_DESC d = {};
    fox->GetDesc(&d);
    if (d.ByteWidth < first * 16 + n)
    {
        return 0;
    }
    D3D11_BOX b = { first * 16, 0, 0, first * 16 + n, 1, 1 };
    ctx->CopySubresourceRegion(ours, 0, 0, 0, 0, fox, 0, &b);
    return 1;
}

// Terrain over: this context's slot in the list table (under g_tbListLock, exclusive); -1 when full.
static int tblend_list_slot(ID3D11DeviceContext* ctx)
{
    for (int k = 0; k < TB_LISTS; ++k)
    {
        if (g_tbListCtx[k] == ctx) return k;
    }
    for (int k = 0; k < TB_LISTS; ++k)
    {
        if (g_tbListCtx[k] == NULL)
        {
            g_tbListCtx[k] = ctx;
            g_tbListCopied[k] = 0;
            return k;
        }
    }
    return -1;
}

// Terrain over: Fox's target 2 (the classes of everything drawn before the terrain list) copied once per command list,
// at its first terrain colour draw (rt2 = the bound target 2). 1 when this list has its copy.
static int tblend_list_copy(ID3D11DeviceContext* ctx, ID3D11RenderTargetView* rt2)
{
    // no lock held across the D3D calls (a deferred context is recorded by one thread at a time)
    AcquireSRWLockExclusive(&g_tbListLock);
    const int k = tblend_list_slot(ctx);
    int have = k >= 0 && g_tbListCopied[k];
    ReleaseSRWLockExclusive(&g_tbListLock);
    if (k < 0 || have || rt2 == NULL)
    {
        return have;
    }
    AcquireSRWLockShared(&g_tbLock);
    ID3D11Texture2D* copy = g_tbCopy[2];
    if (copy != NULL) copy->AddRef();
    ReleaseSRWLockShared(&g_tbLock);
    ID3D11Resource* r = NULL;
    rt2->GetResource(&r);
    if (copy != NULL && r != NULL)
    {
        D3D11_TEXTURE2D_DESC a = {}, b = {};
        copy->GetDesc(&a);
        static_cast<ID3D11Texture2D*>(r)->GetDesc(&b);
        if (a.Width == b.Width && a.Height == b.Height && a.Format == b.Format)
        {
            ctx->CopyResource(copy, r);
            have = 1;
            InterlockedIncrement(&g_tbListCopies);
        }
    }
    tblend_rel(r);
    tblend_rel(copy);
    if (have)
    {
        AcquireSRWLockExclusive(&g_tbListLock);
        g_tbListCopied[k] = 1;
        ReleaseSRWLockExclusive(&g_tbListLock);
    }
    return have;
}

static int tblend_list_has_copy(ID3D11DeviceContext* ctx)
{
    AcquireSRWLockShared(&g_tbListLock);
    int have = 0;
    for (int k = 0; k < TB_LISTS; ++k)
    {
        if (g_tbListCtx[k] == ctx) have = g_tbListCopied[k];
    }
    ReleaseSRWLockShared(&g_tbListLock);
    return have;
}

// From HookFinishCommandList (and for the immediate context at the camera-velocity draw): the next list copies again.
static void tblend_on_finish(ID3D11DeviceContext* ctx)
{
    AcquireSRWLockExclusive(&g_tbListLock);
    for (int k = 0; k < TB_LISTS; ++k)
    {
        if (g_tbListCtx[k] == ctx) g_tbListCopied[k] = 0;
    }
    ReleaseSRWLockExclusive(&g_tbListLock);
}

// From both DrawIndexed hooks, before Fox's draw: at a terrain colour draw keep its targets, textures and constants.
static void tblend_note_terrain(ID3D11DeviceContext* ctx)
{
    if (!tblend_on() || t_lastPsCtx != ctx || t_lastPs == NULL || !tblend_is_terrain_ps(t_lastPs))
    {
        return;
    }
    InterlockedIncrement(&g_tbTerrDraws);
    ID3D11ShaderResourceView* ps[9] = {};
    ID3D11ShaderResourceView* height = NULL;
    ctx->PSGetShaderResources(0, 9, ps);   // t0 .. t8
    ctx->VSGetShaderResources(1, 1, &height);
    ID3D11ShaderResourceView* want[8] = { ps[0], ps[1], ps[2], ps[4], ps[6], ps[7], ps[8], height };
    int all = 1, changed = 0;
    for (int k = 0; k < 8; ++k)
    {
        all &= want[k] != NULL;
        changed |= want[k] != g_tbSrv[k];
    }
    ID3D11RenderTargetView* rtv[3] = {};
    ctx->OMGetRenderTargets(3, rtv, NULL);
    const int rtOk = rtv[0] != NULL && rtv[1] != NULL && rtv[2] != NULL;
    const int rtChanged = rtv[0] != g_tbRtv[0] || rtv[1] != g_tbRtv[1] || rtv[2] != g_tbRtv[2];
    if ((all && changed) || (rtOk && rtChanged))
    {
        AcquireSRWLockExclusive(&g_tbLock);
        if (all && changed)
        {
            for (int k = 0; k < 8; ++k)
            {
                tblend_rel(g_tbSrv[k]);
                g_tbSrv[k] = want[k];
                want[k]->AddRef();
            }
        }
        if (rtOk && rtChanged)
        {
            for (int k = 0; k < 3; ++k)
            {
                tblend_rel(g_tbRtv[k]);
                g_tbRtv[k] = rtv[k];
                rtv[k]->AddRef();
            }
        }
        ReleaseSRWLockExclusive(&g_tbLock);
    }
    for (int k = 0; k < 9; ++k) tblend_rel(ps[k]);
    tblend_rel(height);
    if (g_tbStyle == 2 && rtOk)
    {
        tblend_list_copy(ctx, rtv[2]);   // terrain over: the classes, once per command list
    }
    for (int k = 0; k < 3; ++k) tblend_rel(rtv[k]);
    // the constants are the same for every patch of a map (FINDINGS "Terrain layers"): once a frame
    const LONG frame = g_tbFrame;
    if (g_tbPsMat != NULL && InterlockedExchange(&g_tbCbFrame, frame) != frame)
    {
        ID3D11DeviceContext1* c1 = NULL;
        if (SUCCEEDED(ctx->QueryInterface(__uuidof(ID3D11DeviceContext1), (void**)&c1)) && c1 != NULL)
        {
            ID3D11Buffer* pm = NULL;
            ID3D11Buffer* vo = NULL;
            ID3D11Buffer* vm = NULL;
            UINT pF = 0, pN = 0, oF = 0, oN = 0, mF = 0, mN = 0;
            c1->PSGetConstantBuffers1(4, 1, &pm, &pF, &pN);
            c1->VSGetConstantBuffers1(5, 1, &vo, &oF, &oN);
            c1->VSGetConstantBuffers1(4, 1, &vm, &mF, &mN);
            if (tblend_copy_cb(ctx, pm, pF, g_tbPsMat, 128) && tblend_copy_cb(ctx, vo, oF, g_tbVsObj, 208) &&
                tblend_copy_cb(ctx, vm, mF, g_tbVsMat, 128))
            {
                InterlockedExchange(&g_tbSeen, 1);
            }
            tblend_rel(pm);
            tblend_rel(vo);
            tblend_rel(vm);
            c1->Release();
        }
    }
}

// Terrain over (style 2): this terrain colour draw once more, everything of it kept (vertex stages, viewport, Fox's three
// targets) but ps_terrain_over, Fox's depth through our read-only view (test LESS: the ground only where it lies behind
// something; no writes) and the decal blend; PS b3 = the draw's own VS b2 (its camera, jittered as the draw was: read
// inside the JitterScope), t12 = this command list's copy of target 2 (the classes), t14 = the depth; t5 / b6 / b7 = the
// draw's own VS t1 / b5 / b4 (Fox's heightmap and its tile geometry: the rock's height above the ground under it,
// amendment 8). Fox's terrain PS reads none of those slots; they are put back all the same.
static void tblend_over_replay(ID3D11DeviceContext* ctx, void* fn, int instanced, UINT count, UINT instances, UINT start,
    INT base, UINT startInstance, int jitter)
{
    if (g_tbOverPs == NULL || g_tbCb == NULL || !tblend_list_has_copy(ctx))
    {
        InterlockedIncrement(&g_tbOverMiss);
        return;
    }
    AcquireSRWLockShared(&g_tbLock);
    ID3D11DepthStencilView* ro = g_tbDepthRo;
    ID3D11ShaderResourceView* zs = g_tbDepthS;
    ID3D11ShaderResourceView* cs = g_tbCopyS[2];
    ID3D11Resource* zr = g_tbDepthRes;
    if (ro != NULL) ro->AddRef();
    if (zs != NULL) zs->AddRef();
    if (cs != NULL) cs->AddRef();
    ReleaseSRWLockShared(&g_tbLock);
    ID3D11RenderTargetView* rtv[8] = {};
    ID3D11DepthStencilView* dsv = NULL;
    ctx->OMGetRenderTargets(8, rtv, &dsv);
    ID3D11Resource* dr = NULL;
    if (dsv != NULL) dsv->GetResource(&dr);
    ID3D11DeviceContext1* c1 = NULL;
    if (FAILED(ctx->QueryInterface(__uuidof(ID3D11DeviceContext1), (void**)&c1))) c1 = NULL;
    if (ro != NULL && zs != NULL && cs != NULL && dr != NULL && dr == zr && c1 != NULL)
    {
        ID3D11BlendState* bs = NULL;
        float bf[4] = { 0.0f, 0.0f, 0.0f, 0.0f };
        UINT sm = 0;
        ID3D11DepthStencilState* dss = NULL;
        UINT sref = 0;
        ctx->OMGetBlendState(&bs, bf, &sm);
        ctx->OMGetDepthStencilState(&dss, &sref);
        ID3D11PixelShader* ps = NULL;
        ctx->PSGetShader(&ps, NULL, NULL);
        ID3D11ShaderResourceView* old12 = NULL;
        ID3D11ShaderResourceView* old14 = NULL;
        ID3D11ShaderResourceView* old5 = NULL;
        ctx->PSGetShaderResources(12, 1, &old12);
        ctx->PSGetShaderResources(14, 1, &old14);
        ctx->PSGetShaderResources(5, 1, &old5);
        static const UINT kOverCbSlots[4] = { 3, 12, 6, 7 };
        ID3D11Buffer* oldCb[4] = {};
        UINT oF[4] = {}, oN[4] = {};
        for (int k = 0; k < 4; ++k) c1->PSGetConstantBuffers1(kOverCbSlots[k], 1, &oldCb[k], &oF[k], &oN[k]);
        // the heightmap: the draw's own VS t1, b5 (cVSObject), b4 (cVSMaterial; bound as ranges)
        ID3D11ShaderResourceView* height = NULL;
        ctx->VSGetShaderResources(1, 1, &height);
        ID3D11Buffer* vObj = NULL;
        ID3D11Buffer* vMat = NULL;
        UINT voF = 0, voN = 0, vmF = 0, vmN = 0;
        c1->VSGetConstantBuffers1(5, 1, &vObj, &voF, &voN);
        c1->VSGetConstantBuffers1(4, 1, &vMat, &vmF, &vmN);
        ctx->OMSetRenderTargets(8, rtv, ro);
        ctx->OMSetBlendState(g_tbOverBs, NULL, 0xffffffff);
        ctx->OMSetDepthStencilState(g_tbOverDss, 0);
        g_origPSSet(ctx, g_tbOverPs, NULL, 0);   // past the hook: t_lastPs stays Fox's
        ctx->PSSetShaderResources(12, 1, &cs);
        ctx->PSSetShaderResources(14, 1, &zs);
        ctx->PSSetShaderResources(5, 1, &height);
        ctx->PSSetConstantBuffers(12, 1, &g_tbCb);
        if (vObj != NULL) c1->PSSetConstantBuffers1(6, 1, &vObj, &voF, &voN);
        if (vMat != NULL) c1->PSSetConstantBuffers1(7, 1, &vMat, &vmF, &vmN);
        auto draw = [&]() {
            ID3D11Buffer* cam = NULL;
            UINT cF = 0, cN = 0;
            c1->VSGetConstantBuffers1(2, 1, &cam, &cF, &cN);
            if (cam != NULL) c1->PSSetConstantBuffers1(3, 1, &cam, &cF, &cN);
            tblend_rel(cam);
            if (instanced) reinterpret_cast<DrawIndexedInstancedFn>(fn)(ctx, count, instances, start, base, startInstance);
            else reinterpret_cast<DrawIndexedFn>(fn)(ctx, count, start, base);
        };
        // without the heightmap b6 / b7 would be stale: nothing drawn, counted as missed (the state still goes back)
        const int haveHeight = height != NULL && vObj != NULL && vMat != NULL;
        if (haveHeight && jitter)
        {
            JitterScope js(ctx);
            draw();
        }
        else if (haveHeight)
        {
            draw();
        }
        // the depth's shader view out before Fox's writable depth view goes back
        ctx->PSSetShaderResources(12, 1, &old12);
        ctx->PSSetShaderResources(14, 1, &old14);
        ctx->PSSetShaderResources(5, 1, &old5);
        for (int k = 0; k < 4; ++k)
        {
            const UINT slot = kOverCbSlots[k];
            if (oldCb[k] != NULL) c1->PSSetConstantBuffers1(slot, 1, &oldCb[k], &oF[k], &oN[k]);
            else ctx->PSSetConstantBuffers(slot, 1, &oldCb[k]);
            tblend_rel(oldCb[k]);
        }
        tblend_rel(height);
        tblend_rel(vObj);
        tblend_rel(vMat);
        g_origPSSet(ctx, ps, NULL, 0);
        ctx->OMSetRenderTargets(8, rtv, dsv);
        ctx->OMSetBlendState(bs, bf, sm);
        ctx->OMSetDepthStencilState(dss, sref);
        InterlockedIncrement(haveHeight ? &g_tbOverDraws : &g_tbOverMiss);
        t_tbMasked = 1;
        tblend_rel(bs);
        tblend_rel(dss);
        tblend_rel(ps);
        tblend_rel(old12);
        tblend_rel(old14);
        tblend_rel(old5);
    }
    else
    {
        InterlockedIncrement(&g_tbOverMiss);
    }
    for (int k = 0; k < 8; ++k) tblend_rel(rtv[k]);
    tblend_rel(dsv);
    tblend_rel(dr);
    tblend_rel(c1);
    tblend_rel(ro);
    tblend_rel(zs);
    tblend_rel(cs);
}

// The terrain mask: this terrain colour draw once more, everything of it kept (vertex stages, viewport, Fox's depth with
// its EQUAL test, writes off) but ps_terrain_mask and our mask as the only target. jitter: wrap the draw in JitterScope
// (from the hooks; ground_terrain_draw calls it inside the hook's own scope with 0). Style 2: terrain over instead.
static void tblend_mask_replay(ID3D11DeviceContext* ctx, void* fn, int instanced, UINT count, UINT instances, UINT start,
    INT base, UINT startInstance, int jitter)
{
    if (!tblend_on() || fn == NULL || g_tbMaskPs == NULL || g_origPSSet == NULL || t_lastPsCtx != ctx || t_lastPs == NULL ||
        !tblend_is_terrain_ps(t_lastPs))
    {
        return;
    }
    if (g_tbStyle == 2)
    {
        tblend_over_replay(ctx, fn, instanced, count, instances, start, base, startInstance, jitter);
        return;
    }
    AcquireSRWLockShared(&g_tbLock);
    ID3D11RenderTargetView* mask = g_tbMaskRtv;
    if (mask != NULL) mask->AddRef();
    ReleaseSRWLockShared(&g_tbLock);
    if (mask == NULL)
    {
        InterlockedIncrement(&g_tbMaskMiss);
        return;   // made at the first camera-velocity draw
    }
    ID3D11RenderTargetView* rtv[8] = {};
    ID3D11DepthStencilView* dsv = NULL;
    ctx->OMGetRenderTargets(8, rtv, &dsv);
    ID3D11BlendState* bs = NULL;
    float bf[4] = { 0.0f, 0.0f, 0.0f, 0.0f };
    UINT sm = 0;
    ID3D11DepthStencilState* dss = NULL;
    UINT sref = 0;
    ctx->OMGetBlendState(&bs, bf, &sm);
    ctx->OMGetDepthStencilState(&dss, &sref);
    ID3D11PixelShader* ps = NULL;
    ctx->PSGetShader(&ps, NULL, NULL);
    ID3D11Device* dev = NULL;
    ctx->GetDevice(&dev);
    ID3D11DepthStencilState* ours = (dev != NULL && dss != NULL) ? ground_dss_nowrite(dev, dss) : NULL;
    if (dsv != NULL && ours != NULL)
    {
        ctx->OMSetRenderTargets(1, &mask, dsv);
        ctx->OMSetBlendState(NULL, NULL, 0xffffffff);
        ctx->OMSetDepthStencilState(ours, sref);
        g_origPSSet(ctx, g_tbMaskPs, NULL, 0);   // past the hook: t_lastPs stays Fox's
        if (jitter)
        {
            JitterScope js(ctx);
            if (instanced) reinterpret_cast<DrawIndexedInstancedFn>(fn)(ctx, count, instances, start, base, startInstance);
            else reinterpret_cast<DrawIndexedFn>(fn)(ctx, count, start, base);
        }
        else
        {
            if (instanced) reinterpret_cast<DrawIndexedInstancedFn>(fn)(ctx, count, instances, start, base, startInstance);
            else reinterpret_cast<DrawIndexedFn>(fn)(ctx, count, start, base);
        }
        g_origPSSet(ctx, ps, NULL, 0);
        ctx->OMSetRenderTargets(8, rtv, dsv);
        ctx->OMSetBlendState(bs, bf, sm);
        ctx->OMSetDepthStencilState(dss, sref);
        InterlockedIncrement(&g_tbMaskDraws);
        t_tbMasked = 1;
    }
    else
    {
        InterlockedIncrement(&g_tbMaskMiss);
    }
    for (int k = 0; k < 8; ++k) tblend_rel(rtv[k]);
    tblend_rel(dsv);
    tblend_rel(bs);
    tblend_rel(dss);
    tblend_rel(ps);
    tblend_rel(dev);
    mask->Release();
}

// Around Fox's indexed draw in the hooks: the replay after it, unless ground_terrain_draw already drew it on its stages.
static void tblend_before_draw(void)
{
    t_tbMasked = 0;
}

static void tblend_after_draw(ID3D11DeviceContext* ctx, void* fn, int instanced, UINT count, UINT instances, UINT start,
    INT base, UINT startInstance)
{
    if (t_tbMasked)
    {
        t_tbMasked = 0;
        return;
    }
    tblend_mask_replay(ctx, fn, instanced, count, instances, start, base, startInstance, 1);
}

// Shaders, samplers, states, constant buffers (once).
static int tblend_prepare(ID3D11Device* dev)
{
    if (g_tbReady != 0)
    {
        return g_tbReady == 1;
    }
    g_tbReady = -1;
    ID3DBlob* vb = water_compile_entry("terrain_blend_ps.hlsl", "vs_5_0", NULL, "vs_fullscreen");
    ID3DBlob* pb = water_compile_entry("terrain_blend_ps.hlsl", "ps_5_0", NULL, "ps_blend");
    ID3DBlob* mb = water_compile_entry("terrain_blend_ps.hlsl", "ps_5_0", NULL, "ps_terrain_mask");
    ID3DBlob* ob = water_compile_entry("terrain_blend_ps.hlsl", "ps_5_0", NULL, "ps_terrain_over");
    int ok = vb != NULL && pb != NULL && mb != NULL && ob != NULL;
    g_inCreateMagenta = 1;
    ok = ok && SUCCEEDED(dev->CreateVertexShader(vb->GetBufferPointer(), vb->GetBufferSize(), NULL, &g_tbVs));
    ok = ok && SUCCEEDED(dev->CreatePixelShader(pb->GetBufferPointer(), pb->GetBufferSize(), NULL, &g_tbPs));
    ok = ok && SUCCEEDED(dev->CreatePixelShader(mb->GetBufferPointer(), mb->GetBufferSize(), NULL, &g_tbMaskPs));
    ok = ok && SUCCEEDED(dev->CreatePixelShader(ob->GetBufferPointer(), ob->GetBufferSize(), NULL, &g_tbOverPs));
    g_inCreateMagenta = 0;
    tblend_rel(vb);
    tblend_rel(pb);
    tblend_rel(mb);
    tblend_rel(ob);
    // terrain over: blended as Fox's ground decals (source alpha; colour rgb, normal rgb, roughness / specular rg), depth
    // test LESS without writes (reversed depth: the ground behind what is there)
    D3D11_BLEND_DESC bld = {};
    bld.IndependentBlendEnable = TRUE;
    for (int k = 0; k < 3; ++k)
    {
        D3D11_RENDER_TARGET_BLEND_DESC& r = bld.RenderTarget[k];
        r.BlendEnable = TRUE;
        r.SrcBlend = D3D11_BLEND_SRC_ALPHA;
        r.DestBlend = D3D11_BLEND_INV_SRC_ALPHA;
        r.BlendOp = D3D11_BLEND_OP_ADD;
        r.SrcBlendAlpha = D3D11_BLEND_ZERO;
        r.DestBlendAlpha = D3D11_BLEND_ONE;
        r.BlendOpAlpha = D3D11_BLEND_OP_ADD;
        r.RenderTargetWriteMask = k < 2 ? (D3D11_COLOR_WRITE_ENABLE_RED | D3D11_COLOR_WRITE_ENABLE_GREEN |
            D3D11_COLOR_WRITE_ENABLE_BLUE) : (D3D11_COLOR_WRITE_ENABLE_RED | D3D11_COLOR_WRITE_ENABLE_GREEN);
    }
    ok = ok && SUCCEEDED(dev->CreateBlendState(&bld, &g_tbOverBs));
    D3D11_DEPTH_STENCIL_DESC od = {};
    od.DepthEnable = TRUE;
    od.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ZERO;
    od.DepthFunc = D3D11_COMPARISON_LESS;
    ok = ok && SUCCEEDED(dev->CreateDepthStencilState(&od, &g_tbOverDss));
    // Fox's four terrain samplers as its terrain draw sets them (FINDINGS "Terrain blending B1" export)
    static const D3D11_FILTER kFilt[4] = { D3D11_FILTER_MIN_MAG_MIP_POINT, D3D11_FILTER_MIN_MAG_MIP_LINEAR,
        D3D11_FILTER_MIN_MAG_MIP_LINEAR, D3D11_FILTER_ANISOTROPIC };
    static const D3D11_TEXTURE_ADDRESS_MODE kAddr[4] = { D3D11_TEXTURE_ADDRESS_WRAP, D3D11_TEXTURE_ADDRESS_WRAP,
        D3D11_TEXTURE_ADDRESS_CLAMP, D3D11_TEXTURE_ADDRESS_CLAMP };
    for (int k = 0; k < 4 && ok; ++k)
    {
        D3D11_SAMPLER_DESC sd = {};
        sd.Filter = kFilt[k];
        sd.AddressU = sd.AddressV = sd.AddressW = kAddr[k];
        sd.MaxAnisotropy = k == 3 ? 4 : 1;
        sd.ComparisonFunc = D3D11_COMPARISON_NEVER;
        sd.MaxLOD = D3D11_FLOAT32_MAX;
        ok = SUCCEEDED(dev->CreateSamplerState(&sd, &g_tbSmp[k]));
    }
    D3D11_BUFFER_DESC bd = {};
    bd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    bd.ByteWidth = 112;
    ok = ok && SUCCEEDED(dev->CreateBuffer(&bd, NULL, &g_tbCb));
    bd.ByteWidth = 128;
    ok = ok && SUCCEEDED(dev->CreateBuffer(&bd, NULL, &g_tbPsMat)) && SUCCEEDED(dev->CreateBuffer(&bd, NULL, &g_tbVsMat));
    bd.ByteWidth = 208;
    ok = ok && SUCCEEDED(dev->CreateBuffer(&bd, NULL, &g_tbVsObj));
    D3D11_RASTERIZER_DESC rd = {};
    rd.FillMode = D3D11_FILL_SOLID;
    rd.CullMode = D3D11_CULL_NONE;
    rd.DepthClipEnable = TRUE;
    ok = ok && SUCCEEDED(dev->CreateRasterizerState(&rd, &g_tbRs));
    D3D11_DEPTH_STENCIL_DESC dd = {};
    dd.DepthEnable = FALSE;
    dd.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ZERO;
    dd.DepthFunc = D3D11_COMPARISON_ALWAYS;
    ok = ok && SUCCEEDED(dev->CreateDepthStencilState(&dd, &g_tbDss));
    if (ok)
    {
        g_tbReady = 1;
    }
    log_core(ok ? "mgsvcs_core: terrain blend ready (ADR-0072)"
                : "mgsvcs_core: terrain blend FAILED (shaders or states, see above): Fox's ground stays as it is");
    return ok;
}

// The mask sized like Fox's G-buffer (render thread; the draw threads take it under the lock).
static int tblend_mask_for(ID3D11Device* dev, UINT w, UINT h)
{
    if (g_tbMask != NULL)
    {
        D3D11_TEXTURE2D_DESC d = {};
        g_tbMask->GetDesc(&d);
        if (d.Width == w && d.Height == h)
        {
            return 1;
        }
    }
    D3D11_TEXTURE2D_DESC td = {};
    td.Width = w;
    td.Height = h;
    td.MipLevels = 1;
    td.ArraySize = 1;
    td.Format = DXGI_FORMAT_A8_UNORM;
    td.SampleDesc.Count = 1;
    td.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
    ID3D11Texture2D* t = NULL;
    ID3D11RenderTargetView* r = NULL;
    ID3D11ShaderResourceView* s = NULL;
    if (FAILED(dev->CreateTexture2D(&td, NULL, &t)) || FAILED(dev->CreateRenderTargetView(t, NULL, &r)) ||
        FAILED(dev->CreateShaderResourceView(t, NULL, &s)))
    {
        tblend_rel(t);
        tblend_rel(r);
        tblend_rel(s);
        return 0;
    }
    AcquireSRWLockExclusive(&g_tbLock);
    tblend_rel(g_tbMask);
    tblend_rel(g_tbMaskRtv);
    tblend_rel(g_tbMaskSrv);
    g_tbMask = t;
    g_tbMaskRtv = r;
    g_tbMaskSrv = s;
    ReleaseSRWLockExclusive(&g_tbLock);
    return 1;
}

// Depth + stencil views and a read-only depth view (terrain over) on Fox's main depth (D32S8 typeless, as the
// footprints'; FINDINGS "Terrain blending B0"). Made on the render thread, swapped in under the lock (the terrain-over
// replay on the draw threads reads them).
static int tblend_depth_views(ID3D11Device* dev, ID3D11Resource* depth)
{
    if (depth == g_tbDepthRes && g_tbDepthS != NULL && g_tbStencilS != NULL && g_tbDepthRo != NULL)
    {
        return 1;
    }
    D3D11_TEXTURE2D_DESC dd = {};
    static_cast<ID3D11Texture2D*>(depth)->GetDesc(&dd);
    if (dd.Format != DXGI_FORMAT_R32G8X24_TYPELESS)
    {
        return 0;
    }
    ID3D11ShaderResourceView* ds = NULL;
    ID3D11ShaderResourceView* ss = NULL;
    ID3D11DepthStencilView* ro = NULL;
    D3D11_SHADER_RESOURCE_VIEW_DESC sd = {};
    sd.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
    sd.Texture2D.MipLevels = 1;
    sd.Format = DXGI_FORMAT_R32_FLOAT_X8X24_TYPELESS;
    HRESULT h1 = dev->CreateShaderResourceView(depth, &sd, &ds);
    sd.Format = DXGI_FORMAT_X32_TYPELESS_G8X24_UINT;
    HRESULT h2 = dev->CreateShaderResourceView(depth, &sd, &ss);
    D3D11_DEPTH_STENCIL_VIEW_DESC vd = {};
    vd.Format = DXGI_FORMAT_D32_FLOAT_S8X24_UINT;
    vd.ViewDimension = D3D11_DSV_DIMENSION_TEXTURE2D;
    vd.Flags = D3D11_DSV_READ_ONLY_DEPTH | D3D11_DSV_READ_ONLY_STENCIL;
    HRESULT h3 = dev->CreateDepthStencilView(depth, &vd, &ro);
    if (FAILED(h1) || FAILED(h2) || FAILED(h3))
    {
        tblend_rel(ds);
        tblend_rel(ss);
        tblend_rel(ro);
        return 0;
    }
    depth->AddRef();
    AcquireSRWLockExclusive(&g_tbLock);
    tblend_rel(g_tbDepthS);
    tblend_rel(g_tbStencilS);
    tblend_rel(g_tbDepthRo);
    tblend_rel(g_tbDepthRes);
    g_tbDepthS = ds;
    g_tbStencilS = ss;
    g_tbDepthRo = ro;
    g_tbDepthRes = depth;
    ReleaseSRWLockExclusive(&g_tbLock);
    return 1;
}

static void tblend_release_fox_refs(void)
{
    AcquireSRWLockExclusive(&g_tbLock);
    for (int k = 0; k < 3; ++k) tblend_rel(g_tbRtv[k]);
    for (int k = 0; k < 8; ++k) tblend_rel(g_tbSrv[k]);
    tblend_rel(g_tbDepthS);
    tblend_rel(g_tbStencilS);
    tblend_rel(g_tbDepthRo);
    tblend_rel(g_tbDepthRes);
    ReleaseSRWLockExclusive(&g_tbLock);
    InterlockedExchange(&g_tbSeen, 0);
}

// Pipeline state the pass touches.
struct TbSaved
{
    ID3D11RenderTargetView* rtv[8];
    ID3D11DepthStencilView* dsv;
    ID3D11VertexShader* vs;
    ID3D11PixelShader* ps;
    ID3D11GeometryShader* gs;
    ID3D11HullShader* hs;
    ID3D11DomainShader* ds;
    ID3D11InputLayout* il;
    D3D11_PRIMITIVE_TOPOLOGY topo;
    ID3D11RasterizerState* rs;
    D3D11_VIEWPORT vp[D3D11_VIEWPORT_AND_SCISSORRECT_OBJECT_COUNT_PER_PIPELINE];
    UINT nvp;
    ID3D11BlendState* bs;
    float bf[4];
    UINT sm;
    ID3D11DepthStencilState* dss;
    UINT sref;
    ID3D11ShaderResourceView* srv[17];
    ID3D11SamplerState* smp[6];
    ID3D11Buffer* cb[4];   // b4 b6 b7 b12 (ranges: Fox binds some as parts of a larger buffer)
    UINT cbFirst[4], cbNum[4];
    ID3D11DeviceContext1* c1;
};
static const UINT kTbCbSlots[4] = { 4, 6, 7, 12 };

static void tblend_save(ID3D11DeviceContext* c, TbSaved& s)
{
    memset(&s, 0, sizeof(s));
    if (FAILED(c->QueryInterface(__uuidof(ID3D11DeviceContext1), (void**)&s.c1)))
    {
        s.c1 = NULL;
    }
    c->OMGetRenderTargets(8, s.rtv, &s.dsv);
    c->VSGetShader(&s.vs, NULL, NULL);
    c->PSGetShader(&s.ps, NULL, NULL);
    c->GSGetShader(&s.gs, NULL, NULL);
    c->HSGetShader(&s.hs, NULL, NULL);
    c->DSGetShader(&s.ds, NULL, NULL);
    c->IAGetInputLayout(&s.il);
    c->IAGetPrimitiveTopology(&s.topo);
    c->RSGetState(&s.rs);
    s.nvp = D3D11_VIEWPORT_AND_SCISSORRECT_OBJECT_COUNT_PER_PIPELINE;
    c->RSGetViewports(&s.nvp, s.vp);
    c->OMGetBlendState(&s.bs, s.bf, &s.sm);
    c->OMGetDepthStencilState(&s.dss, &s.sref);
    c->PSGetShaderResources(0, 17, s.srv);
    c->PSGetSamplers(8, 6, s.smp);
    for (int k = 0; k < 4; ++k)
    {
        if (s.c1 != NULL) s.c1->PSGetConstantBuffers1(kTbCbSlots[k], 1, &s.cb[k], &s.cbFirst[k], &s.cbNum[k]);
        else c->PSGetConstantBuffers(kTbCbSlots[k], 1, &s.cb[k]);
    }
}

static void tblend_restore(ID3D11DeviceContext* c, TbSaved& s)
{
    c->OMSetRenderTargets(8, s.rtv, s.dsv);
    c->VSSetShader(s.vs, NULL, 0);
    g_origPSSet(c, s.ps, NULL, 0);
    c->GSSetShader(s.gs, NULL, 0);
    c->HSSetShader(s.hs, NULL, 0);
    c->DSSetShader(s.ds, NULL, 0);
    c->IASetInputLayout(s.il);
    c->IASetPrimitiveTopology(s.topo);
    c->RSSetState(s.rs);
    c->RSSetViewports(s.nvp, s.vp);
    c->OMSetBlendState(s.bs, s.bf, s.sm);
    c->OMSetDepthStencilState(s.dss, s.sref);
    c->PSSetShaderResources(0, 17, s.srv);
    c->PSSetSamplers(8, 6, s.smp);
    for (int k = 0; k < 4; ++k)
    {
        // a NULL buffer comes back with count 0, which SetConstantBuffers1 rejects: plain NULL then
        if (s.c1 != NULL && s.cb[k] != NULL) s.c1->PSSetConstantBuffers1(kTbCbSlots[k], 1, &s.cb[k], &s.cbFirst[k], &s.cbNum[k]);
        else c->PSSetConstantBuffers(kTbCbSlots[k], 1, &s.cb[k]);
        tblend_rel(s.cb[k]);
    }
    for (int k = 0; k < 8; ++k) tblend_rel(s.rtv[k]);
    tblend_rel(s.dsv);
    tblend_rel(s.vs);
    tblend_rel(s.ps);
    tblend_rel(s.gs);
    tblend_rel(s.hs);
    tblend_rel(s.ds);
    tblend_rel(s.il);
    tblend_rel(s.rs);
    tblend_rel(s.bs);
    tblend_rel(s.dss);
    for (int k = 0; k < 17; ++k) tblend_rel(s.srv[k]);
    for (int k = 0; k < 6; ++k) tblend_rel(s.smp[k]);
    tblend_rel(s.c1);
}

// Every 30 s while the blend is on, and once more when it is switched off (short A/B looks leave a line too).
static void tblend_summary(int force)
{
    const double now = water_now();
    if (!g_tbLog || (!force && g_tbLogT >= 0.0 && now - g_tbLogT < 30.0))
    {
        return;
    }
    const double span = g_tbLogT >= 0.0 ? now - g_tbLogT : 0.0;
    g_tbLogT = now;
    static const char* const kWhy[] = { "-", "no scene constants", "no depth", "Fox's terrain not seen yet", "no copies",
        "no mask", "depth views" };
    char line[360];
    _snprintf_s(line, sizeof(line), _TRUNCATE, "mgsvcs_core: terrain blend (%.0f s, style %d): %ld frames, %ld skipped (last: %s), "
        "Fox's terrain colour draws %ld: terrain mask drawn %ld, missed %ld; terrain over drawn %ld, missed %ld, target-2 "
        "copies %ld", span, g_tbStyle, (long)InterlockedExchange(&g_tbRuns, 0), (long)InterlockedExchange(&g_tbSkips, 0),
        kWhy[g_tbSkipWhy >= 0 && g_tbSkipWhy < 7 ? g_tbSkipWhy : 0], (long)InterlockedExchange(&g_tbTerrDraws, 0),
        (long)InterlockedExchange(&g_tbMaskDraws, 0), (long)InterlockedExchange(&g_tbMaskMiss, 0),
        (long)InterlockedExchange(&g_tbOverDraws, 0), (long)InterlockedExchange(&g_tbOverMiss, 0),
        (long)InterlockedExchange(&g_tbListCopies, 0));
    log_core(line);
}

// From HookDraw, before Fox's camera-velocity draw (and before the footprints there): the blend.
static void tblend_draw(ID3D11DeviceContext* ctx, DrawFn orig)
{
    if (!g_tbEnable || orig == NULL || g_gCamVelPs == NULL || t_lastPsCtx != ctx || t_lastPs != g_gCamVelPs ||
        g_origPSSet == NULL)
    {
        return;
    }
    const int on = tblend_on();
    if (on != g_tbWasOn)
    {
        g_tbWasOn = on;
        if (!on)
        {
            tblend_release_fox_refs();
            tblend_summary(1);
        }
        log_core(on ? "mgsvcs_core: terrain blend on" : "mgsvcs_core: terrain blend off: Fox's targets released");
    }
    if (!on)
    {
        return;
    }
    InterlockedIncrement(&g_tbFrame);
    ID3D11Device* dev = NULL;
    ctx->GetDevice(&dev);
    if (dev == NULL || !tblend_prepare(dev))
    {
        tblend_rel(dev);
        return;
    }
    int why = 0;
    ID3D11Buffer* scene = NULL;
    UINT sFirst = 0, sNum = 0;
    ID3D11DeviceContext1* c1 = NULL;
    if (SUCCEEDED(ctx->QueryInterface(__uuidof(ID3D11DeviceContext1), (void**)&c1)) && c1 != NULL)
    {
        c1->PSGetConstantBuffers1(2, 1, &scene, &sFirst, &sNum);
        c1->Release();
    }
    if (scene != NULL)
    {
        D3D11_BUFFER_DESC sb = {};
        scene->GetDesc(&sb);
        if (sb.ByteWidth < sFirst * 16 + 480) why = 1;
    }
    else
    {
        why = 1;
    }
    ID3D11DepthStencilView* dsv = NULL;
    ID3D11RenderTargetView* cur = NULL;
    ctx->OMGetRenderTargets(1, &cur, &dsv);
    ID3D11Resource* depthRes = NULL;
    if (dsv != NULL) dsv->GetResource(&depthRes);
    if (!why && depthRes == NULL) why = 2;
    ID3D11RenderTargetView* gb[3] = {};
    ID3D11ShaderResourceView* srv[8] = {};
    AcquireSRWLockShared(&g_tbLock);
    for (int k = 0; k < 3; ++k)
    {
        gb[k] = g_tbRtv[k];
        if (gb[k] != NULL) gb[k]->AddRef();
    }
    for (int k = 0; k < 8; ++k)
    {
        srv[k] = g_tbSrv[k];
        if (srv[k] != NULL) srv[k]->AddRef();
    }
    ReleaseSRWLockShared(&g_tbLock);
    int have = g_tbSeen && gb[0] != NULL && gb[1] != NULL && gb[2] != NULL;
    for (int k = 0; k < 8; ++k) have &= srv[k] != NULL;
    if (!why && !have) why = 3;
    D3D11_TEXTURE2D_DESC gd = {};
    if (!why)
    {
        ID3D11Resource* r = NULL;
        gb[0]->GetResource(&r);
        if (r != NULL) static_cast<ID3D11Texture2D*>(r)->GetDesc(&gd);
        tblend_rel(r);
        D3D11_TEXTURE2D_DESC dd = {};
        static_cast<ID3D11Texture2D*>(depthRes)->GetDesc(&dd);
        if (gd.Width != dd.Width || gd.Height != dd.Height) why = 3;   // the targets we hold belong to another view
    }
    const int over = g_tbStyle == 2;
    if (!why)
    {
        // target 2's copy is what the terrain-over replay copies into on the draw threads: swapped under the lock
        AcquireSRWLockExclusive(&g_tbLock);
        const int c2 = ground_copy_for(dev, gb[2], &g_tbCopy[2], &g_tbCopyS[2]);
        ReleaseSRWLockExclusive(&g_tbLock);
        if (!c2 || (!over && !(ground_copy_for(dev, gb[0], &g_tbCopy[0], &g_tbCopyS[0]) &&
                                ground_copy_for(dev, gb[1], &g_tbCopy[1], &g_tbCopyS[1]))))
        {
            why = 4;
        }
    }
    if (!why && !over && !tblend_mask_for(dev, gd.Width, gd.Height)) why = 5;
    if (!why && !tblend_depth_views(dev, depthRes)) why = 6;
    const float c[28] = {
        (float)gd.Width, (float)gd.Height, gd.Width ? 1.0f / gd.Width : 0.0f, gd.Height ? 1.0f / gd.Height : 0.0f,
        g_tbBand, g_tbStrength, g_tbNoise, g_tbUp,
        g_tbFade, g_tbFade + 40.0f, (float)g_tbGrass, (float)g_tbDebug,
        g_tbProbe, g_tbFlat, g_tbTol, 0.0f,
        (float)g_tbRock, (float)g_tbRock2, g_tbFillet, 0.0f,
        (float)g_tbStyle, g_tbContact, g_tbDustBlur, 0.0f,
        g_tbGap, 0.0f, 0.0f, 0.0f };
    if (why)
    {
        g_tbSkipWhy = why;
        InterlockedIncrement(&g_tbSkips);
    }
    else if (over)
    {
        // terrain over: nothing to draw here; the constants for the next frame's replays, and the immediate context
        // copies target 2 again at its next terrain list
        ctx->UpdateSubresource(g_tbCb, 0, NULL, c, 0, 0);
        tblend_on_finish(ctx);
        InterlockedIncrement(&g_tbRuns);
    }
    else
    {
        for (int k = 0; k < 3; ++k)
        {
            ID3D11Resource* r = NULL;
            gb[k]->GetResource(&r);
            if (r != NULL) ctx->CopyResource(g_tbCopy[k], r);
            tblend_rel(r);
        }
        ctx->UpdateSubresource(g_tbCb, 0, NULL, c, 0, 0);
        TbSaved saved;
        tblend_save(ctx, saved);
        ctx->OMSetRenderTargets(3, gb, NULL);
        ctx->OMSetBlendState(NULL, NULL, 0xffffffff);
        ctx->OMSetDepthStencilState(g_tbDss, 0);
        ctx->RSSetState(g_tbRs);
        D3D11_VIEWPORT vp = { 0.0f, 0.0f, (float)gd.Width, (float)gd.Height, 0.0f, 1.0f };
        ctx->RSSetViewports(1, &vp);
        ctx->IASetInputLayout(NULL);
        ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        ctx->VSSetShader(g_tbVs, NULL, 0);
        ctx->GSSetShader(NULL, NULL, 0);
        ctx->HSSetShader(NULL, NULL, 0);
        ctx->DSSetShader(NULL, NULL, 0);
        g_origPSSet(ctx, g_tbPs, NULL, 0);   // past the hook: t_lastPs stays Fox's camera-velocity PS for the footprints
        ID3D11ShaderResourceView* t[17] = {
            srv[0], srv[1], srv[2], NULL, srv[3], srv[7], srv[4], srv[5], srv[6], NULL,
            g_tbCopyS[0], g_tbCopyS[1], g_tbCopyS[2], NULL, g_tbDepthS, g_tbStencilS, g_tbMaskSrv };
        ctx->PSSetShaderResources(0, 17, t);
        ID3D11SamplerState* s[6] = { g_tbSmp[0], NULL, g_tbSmp[1], g_tbSmp[2], NULL, g_tbSmp[3] };
        ctx->PSSetSamplers(8, 6, s);
        ctx->PSSetConstantBuffers(4, 1, &g_tbPsMat);
        ctx->PSSetConstantBuffers(6, 1, &g_tbVsObj);
        ctx->PSSetConstantBuffers(7, 1, &g_tbVsMat);
        ctx->PSSetConstantBuffers(12, 1, &g_tbCb);
        orig(ctx, 3, 0);
        tblend_restore(ctx, saved);
        InterlockedIncrement(&g_tbRuns);
    }
    // the mask is for one frame: cleared after its use (Fox's next terrain lists execute after this draw)
    if (!over && g_tbMaskRtv != NULL)
    {
        const float zero[4] = { 0.0f, 0.0f, 0.0f, 0.0f };
        ctx->ClearRenderTargetView(g_tbMaskRtv, zero);
    }
    tblend_summary(0);
    for (int k = 0; k < 3; ++k) tblend_rel(gb[k]);
    for (int k = 0; k < 8; ++k) tblend_rel(srv[k]);
    tblend_rel(scene);
    tblend_rel(cur);
    tblend_rel(dsv);
    tblend_rel(depthRes);
    tblend_rel(dev);
}

// Developer tools section (mgsvcs_menu.h).
static void tblend_menu_section(void)
{
    ImGui::TextWrapped("Where a cliff or boulder stands in the ground, its foot blends with the ground. TERRAIN OVER (as "
                       "Skyrim's ENB / Community Shaders): the real ground, drawn over the rock's foot where it runs just "
                       "behind it, fading with the height. Archived: FOOT DUST (the rock tinted with the ground's colour) "
                       "and TEXTURE (the ground's textures on the rock's face). Rocks and cliffs only.");
    static const char* const kStyle[] = { "Foot dust (archived)", "Texture (archived)", "Terrain over" };
    ImGui::Combo("Style##tb", &g_tbStyle, kStyle, 3);
    bool on = g_tbVisual != 0;
    if (ImGui::Checkbox("Terrain blend##tb", &on))
    {
        g_tbVisual = on ? 1 : 0;
        ini_set_int("terrain_blend", "visual", g_tbVisual);
    }
    ImGui::SliderFloat("Height (m)##tb", &g_tbBand, 0.1f, 2.0f, "%.2f");
    ImGui::SliderFloat("Strength##tb", &g_tbStrength, 0.0f, 1.0f, "%.2f");
    ImGui::SliderFloat("Ragged edge (m)##tb", &g_tbNoise, 0.0f, 0.5f, "%.2f");
    ImGui::SliderFloat("Ledges x##tb", &g_tbUp, 0.0f, 3.0f, "%.2f");
    ImGui::SliderFloat("Stands-up probe (m)##tb", &g_tbProbe, 0.1f, 2.0f, "%.2f");
    ImGui::SliderFloat("Flat things keep##tb", &g_tbFlat, 0.0f, 1.0f, "%.2f");
    ImGui::SliderFloat("Fade from (m)##tb", &g_tbFade, 10.0f, 300.0f, "%.0f");
    ImGui::SliderFloat("Ground at most behind (m, over)##tb", &g_tbGap, 0.2f, 10.0f, "%.1f");
    ImGui::SliderFloat("Sand fillet (texture)##tb", &g_tbFillet, 0.25f, 6.0f, "%.2f");
    ImGui::SliderFloat("Contact (m, dust)##tb", &g_tbContact, 0.01f, 0.3f, "%.2f");
    ImGui::SliderFloat("Dust blur (dust)##tb", &g_tbDustBlur, 1.0f, 64.0f, "%.0f");
    static const char* const kDbg[] = { "Look", "Weight (grey)", "Ground material everywhere", "Terrain mask (red) / rocks (blue)" };
    ImGui::Combo("View##tb", &g_tbDebug, kDbg, 4);
    if (g_tbReady == -1)
    {
        ImGui::TextColored(ImVec4(1.0f, 0.4f, 0.4f, 1.0f), "Shaders failed to build (see mgsvcs_core.log).");
    }
    menu_reset_button("terrain_blend");
}
