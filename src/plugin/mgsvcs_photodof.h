// Photo mode depth of field (ADR-0055, analysis/dof_recon.md section 10): our own lens blur in place of Fox's last
// gameplay DOF draw, DOF_0_ImageBlend (223322ed5a0638a2), while photo mode's "Lens blur: PHOTO" is on.
//
// At that draw (HookDraw, Fox's ImageBlend bound) we run three passes of src/shaders/custom/photo_dof.hlsl into Fox's
// own target and skip Fox's draw: prefilter (half res: linear colour, highlights expanded, signed CoC), gather
// (golden-angle scatter-as-gather, near / far aware, optional blades) and composite (full res). Inputs: ImageBlend's t0
// (the sharp scene), Fox's depth and the cPSScene copy taken at the combine (mgsvcs_photo.h photo_note_combine). The
// bloom and grade run after this slot, so our blur is graded like the rest of the frame. Fox's other 7 DOF draws
// still run; their output is unused while ours is on. Every piece of state we touch is saved and put back.
// Anything missing (no depth yet, no lens measured, compile failed) = Fox's draw runs as usual.
//
// Also closes the ADR-0050 open question (which DOF chain photo mode uses): while photo mode is open it logs, every
// 5 s, how many ImageBlend (gameplay chain) and scatter (cutscene chain) draws ran.
//
// Included once by mgsvcs_core.cpp right after mgsvcs_photo.h (uses its state, read_whole_file, log_core) and after
// mgsvcs_dof.h (g_dofSeen).

static const uint64_t kPhBlendPsHash = 0x223322ed5a0638a2ull;   // DOF_0_ImageBlend_ps
#define PH_BLEND_SLOTS 4
static ID3D11PixelShader* g_pdFoxBlend[PH_BLEND_SLOTS] = { NULL, NULL, NULL, NULL };

static ID3D11VertexShader* g_pdVs = NULL;
static ID3D11PixelShader* g_pdPre = NULL;
static ID3D11PixelShader* g_pdGather = NULL;
static ID3D11PixelShader* g_pdComp = NULL;
static ID3D11Buffer* g_pdCb = NULL;
static ID3D11SamplerState* g_pdPoint = NULL;
static ID3D11SamplerState* g_pdLinear = NULL;
static ID3D11RasterizerState* g_pdRs = NULL;
static ID3D11DepthStencilState* g_pdDss = NULL;
static ID3D11Texture2D* g_pdHalf[2] = { NULL, NULL };
static ID3D11ShaderResourceView* g_pdHalfSrv[2] = { NULL, NULL };
static ID3D11RenderTargetView* g_pdHalfRtv[2] = { NULL, NULL };
static UINT g_pdHalfW = 0, g_pdHalfH = 0;
static volatile int g_pdFailed = 0;
static SRWLOCK g_pdLock = SRWLOCK_INIT;
static volatile LONG g_pdBlendSeen = 0;     // Fox ImageBlend draws while photo mode is open (log)
static volatile LONG g_pdRan = 0;           // ours ran instead (log)
static volatile LONG g_pdScatterBase = -1;
static volatile LONG g_pdLogTick = 0;

// CreatePixelShader: remember Fox's ImageBlend (any device it is created on)
static void pd2_on_create_ps(ID3D11PixelShader* ps, uint64_t hash);   // v2: Fox's bloom extract (below)

static void photo_dof_on_create_ps(ID3D11PixelShader* ps, uint64_t hash)
{
    pd2_on_create_ps(ps, hash);
    if (ps == NULL || hash != kPhBlendPsHash)
    {
        return;
    }
    AcquireSRWLockExclusive(&g_pdLock);
    for (int i = 0; i < PH_BLEND_SLOTS; i++)
    {
        if (g_pdFoxBlend[i] == NULL || g_pdFoxBlend[i] == ps)
        {
            g_pdFoxBlend[i] = ps;
            break;
        }
    }
    ReleaseSRWLockExclusive(&g_pdLock);
    log_core("mgsvcs_core: photo dof: Fox's DOF_0_ImageBlend created (223322ed5a0638a2)");
}

static int ph_is_blend(void* ps)
{
    if (ps == NULL)
    {
        return 0;
    }
    for (int i = 0; i < PH_BLEND_SLOTS; i++)
    {
        if (g_pdFoxBlend[i] == ps)
        {
            return 1;
        }
    }
    return 0;
}

static int pd_compile_one(ID3D11Device* dev, const char* src, const char* entry, const char* target, ID3DBlob** out)
{
    ID3DBlob* err = NULL;
    const HRESULT hr = D3DCompile(src, strlen(src), "photo_dof.hlsl", NULL, NULL, entry, target,
        D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, out, &err);
    if (FAILED(hr))
    {
        char line[600];
        _snprintf_s(line, sizeof(line), _TRUNCATE, "mgsvcs_core: photo dof: %s compile failed: %.500s", entry,
            err != NULL ? (const char*)err->GetBufferPointer() : "");
        log_core(line);
    }
    if (err != NULL)
    {
        err->Release();
    }
    return SUCCEEDED(hr);
}

static int pd_build(ID3D11Device* dev)
{
    char* src = read_whole_file("mgsvcs_shaders\\photo_dof.hlsl");
    ID3DBlob* b[4] = { NULL, NULL, NULL, NULL };
    int ok = 0;
    if (src == NULL)
    {
        log_core("mgsvcs_core: photo dof: shader missing (mgsvcs_shaders\\photo_dof.hlsl)");
        return 0;
    }
    if (pd_compile_one(dev, src, "vs_main", "vs_5_0", &b[0]) && pd_compile_one(dev, src, "ps_prefilter", "ps_5_0", &b[1]) &&
        pd_compile_one(dev, src, "ps_gather", "ps_5_0", &b[2]) && pd_compile_one(dev, src, "ps_composite", "ps_5_0", &b[3]))
    {
        dev->CreateVertexShader(b[0]->GetBufferPointer(), b[0]->GetBufferSize(), NULL, &g_pdVs);
        dev->CreatePixelShader(b[1]->GetBufferPointer(), b[1]->GetBufferSize(), NULL, &g_pdPre);
        dev->CreatePixelShader(b[2]->GetBufferPointer(), b[2]->GetBufferSize(), NULL, &g_pdGather);
        dev->CreatePixelShader(b[3]->GetBufferPointer(), b[3]->GetBufferSize(), NULL, &g_pdComp);
        D3D11_BUFFER_DESC bd = {};
        bd.ByteWidth = 64;
        bd.Usage = D3D11_USAGE_DYNAMIC;
        bd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
        bd.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
        dev->CreateBuffer(&bd, NULL, &g_pdCb);
        D3D11_SAMPLER_DESC sd = {};
        sd.AddressU = sd.AddressV = sd.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
        sd.MaxLOD = D3D11_FLOAT32_MAX;
        sd.Filter = D3D11_FILTER_MIN_MAG_MIP_POINT;
        dev->CreateSamplerState(&sd, &g_pdPoint);
        sd.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
        dev->CreateSamplerState(&sd, &g_pdLinear);
        D3D11_RASTERIZER_DESC rd = {};
        rd.FillMode = D3D11_FILL_SOLID;
        rd.CullMode = D3D11_CULL_NONE;
        rd.DepthClipEnable = TRUE;
        dev->CreateRasterizerState(&rd, &g_pdRs);
        D3D11_DEPTH_STENCIL_DESC dd = {};
        dd.DepthEnable = FALSE;
        dd.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ZERO;
        dd.DepthFunc = D3D11_COMPARISON_ALWAYS;
        dev->CreateDepthStencilState(&dd, &g_pdDss);
        ok = g_pdVs && g_pdPre && g_pdGather && g_pdComp && g_pdCb && g_pdPoint && g_pdLinear && g_pdRs && g_pdDss;
    }
    for (int i = 0; i < 4; i++)
    {
        if (b[i] != NULL)
        {
            b[i]->Release();
        }
    }
    free(src);
    log_core(ok ? "mgsvcs_core: photo dof: lens blur compiled" : "mgsvcs_core: photo dof: lens blur not available");
    return ok;
}

static int pd_half_targets(ID3D11Device* dev, UINT w, UINT h)
{
    if (g_pdHalf[0] != NULL && g_pdHalfW == w && g_pdHalfH == h)
    {
        return 1;
    }
    for (int i = 0; i < 2; i++)
    {
        if (g_pdHalfSrv[i]) { g_pdHalfSrv[i]->Release(); g_pdHalfSrv[i] = NULL; }
        if (g_pdHalfRtv[i]) { g_pdHalfRtv[i]->Release(); g_pdHalfRtv[i] = NULL; }
        if (g_pdHalf[i]) { g_pdHalf[i]->Release(); g_pdHalf[i] = NULL; }
    }
    D3D11_TEXTURE2D_DESC td = {};
    td.Width = w;
    td.Height = h;
    td.MipLevels = 1;
    td.ArraySize = 1;
    td.Format = DXGI_FORMAT_R16G16B16A16_FLOAT;
    td.SampleDesc.Count = 1;
    td.Usage = D3D11_USAGE_DEFAULT;
    td.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET;
    for (int i = 0; i < 2; i++)
    {
        if (FAILED(dev->CreateTexture2D(&td, NULL, &g_pdHalf[i])) ||
            FAILED(dev->CreateShaderResourceView(g_pdHalf[i], NULL, &g_pdHalfSrv[i])) ||
            FAILED(dev->CreateRenderTargetView(g_pdHalf[i], NULL, &g_pdHalfRtv[i])))
        {
            return 0;
        }
    }
    g_pdHalfW = w;
    g_pdHalfH = h;
    return 1;
}

// Fox's state around our passes (we skip Fox's draw, so everything must look as if that draw had run)
struct PdSaved
{
    ID3D11VertexShader* vs;
    ID3D11GeometryShader* gs;
    ID3D11PixelShader* ps;
    ID3D11ShaderResourceView* srv[3];
    ID3D11Buffer* cb[2];
    ID3D11SamplerState* smp[2];
    ID3D11RenderTargetView* rtv;
    ID3D11DepthStencilView* dsv;
    D3D11_VIEWPORT vp[D3D11_VIEWPORT_AND_SCISSORRECT_OBJECT_COUNT_PER_PIPELINE];
    UINT nvp;
    ID3D11InputLayout* il;
    D3D11_PRIMITIVE_TOPOLOGY topo;
    ID3D11RasterizerState* rs;
    ID3D11BlendState* bs;
    float bf[4];
    UINT sm;
    ID3D11DepthStencilState* dss;
    UINT sref;
};

static void pd_save(ID3D11DeviceContext* c, PdSaved& s)
{
    memset(&s, 0, sizeof(s));
    c->VSGetShader(&s.vs, NULL, NULL);
    c->GSGetShader(&s.gs, NULL, NULL);
    c->PSGetShader(&s.ps, NULL, NULL);
    c->PSGetShaderResources(0, 3, s.srv);
    c->PSGetConstantBuffers(6, 2, s.cb);
    c->PSGetSamplers(6, 2, s.smp);
    c->OMGetRenderTargets(1, &s.rtv, &s.dsv);
    s.nvp = D3D11_VIEWPORT_AND_SCISSORRECT_OBJECT_COUNT_PER_PIPELINE;
    c->RSGetViewports(&s.nvp, s.vp);
    c->IAGetInputLayout(&s.il);
    c->IAGetPrimitiveTopology(&s.topo);
    c->RSGetState(&s.rs);
    c->OMGetBlendState(&s.bs, s.bf, &s.sm);
    c->OMGetDepthStencilState(&s.dss, &s.sref);
}

template <typename T> static void pd_rel(T*& p)
{
    if (p != NULL)
    {
        p->Release();
        p = NULL;
    }
}

static void pd_restore(ID3D11DeviceContext* c, PdSaved& s)
{
    c->VSSetShader(s.vs, NULL, 0);
    c->GSSetShader(s.gs, NULL, 0);
    c->PSSetShader(s.ps, NULL, 0);
    c->PSSetShaderResources(0, 3, s.srv);
    c->PSSetConstantBuffers(6, 2, s.cb);
    c->PSSetSamplers(6, 2, s.smp);
    c->OMSetRenderTargets(1, &s.rtv, s.dsv);
    c->RSSetViewports(s.nvp, s.vp);
    c->IASetInputLayout(s.il);
    c->IASetPrimitiveTopology(s.topo);
    c->RSSetState(s.rs);
    c->OMSetBlendState(s.bs, s.bf, s.sm);
    c->OMSetDepthStencilState(s.dss, s.sref);
    pd_rel(s.vs); pd_rel(s.gs); pd_rel(s.ps);
    for (int i = 0; i < 3; i++) pd_rel(s.srv[i]);
    for (int i = 0; i < 2; i++) { pd_rel(s.cb[i]); pd_rel(s.smp[i]); }
    pd_rel(s.rtv); pd_rel(s.dsv); pd_rel(s.il); pd_rel(s.rs); pd_rel(s.bs); pd_rel(s.dss);
}

static void pd_log_tick(void)
{
    const LONG now = (LONG)GetTickCount();
    const LONG last = g_pdLogTick;
    if (last != 0 && now - last < 5000)
    {
        return;
    }
    if (InterlockedCompareExchange(&g_pdLogTick, now, last) != last)
    {
        return;
    }
    const LONG scatter = g_dofSeen;
    if (last != 0)
    {
        char line[200];
        _snprintf_s(line, sizeof(line), _TRUNCATE,
            "mgsvcs_core: photo dof: last 5 s in photo mode: Fox ImageBlend (gameplay DOF) %ld draws, cutscene scatter %ld "
            "draws, ours ran %ld", InterlockedExchange(&g_pdBlendSeen, 0),
            g_pdScatterBase >= 0 ? scatter - g_pdScatterBase : 0L, InterlockedExchange(&g_pdRan, 0));
        log_core(line);
    }
    g_pdScatterBase = scatter;
}

// v1 (archived 2026-10-21, ADR-0055 amendment 1): the single-pass golden-angle blur at ImageBlend. Kept, off: [photo]
// dof_v1 = 1 brings it back. Called by photo_dof_draw after the counting.
static int g_pdV1 = 0;
static int pd1_draw(ID3D11DeviceContext* ctx, void* ps)
{
    (void)ps;
    if (!g_phDofOverride || !g_phLensBlur || g_pdFailed)
    {
        return 0;
    }
    const float mm = ph_view_focal_mm();
    if (mm <= 0.0f)
    {
        return 0;   // the view's lens is not measured yet
    }
    ID3D11Device* dev = NULL;
    ctx->GetDevice(&dev);
    if (dev == NULL)
    {
        return 0;
    }
    if (g_pdVs == NULL && !pd_build(dev))
    {
        g_pdFailed = 1;
        dev->Release();
        return 0;
    }
    // inputs: ImageBlend's sharp scene (t0) and target, the combine's depth and scene copy
    ID3D11ShaderResourceView* sharp = NULL;
    ID3D11RenderTargetView* rtv = NULL;
    ID3D11ShaderResourceView* depth = NULL;
    ID3D11Buffer* scene = NULL;
    ctx->PSGetShaderResources(0, 1, &sharp);
    ctx->OMGetRenderTargets(1, &rtv, NULL);
    ph_focus_lock();
    depth = g_phDepthSrv;
    scene = g_phSceneCopy;
    if (depth) depth->AddRef();
    if (scene) scene->AddRef();
    LeaveCriticalSection(&g_phFocusLock);
    int ok = 0;
    UINT W = 0, H = 0;
    if (sharp != NULL && rtv != NULL && depth != NULL && scene != NULL)
    {
        ID3D11Resource* res = NULL;
        ID3D11Texture2D* tex = NULL;
        rtv->GetResource(&res);
        if (res != NULL && SUCCEEDED(res->QueryInterface(__uuidof(ID3D11Texture2D), (void**)&tex)))
        {
            D3D11_TEXTURE2D_DESC d;
            tex->GetDesc(&d);
            W = d.Width;
            H = d.Height;
            tex->Release();
        }
        if (res) res->Release();
        ok = W >= 16 && H >= 16 && pd_half_targets(dev, W / 2, H / 2);
    }
    if (ok)
    {
        // lens: the view's 35 mm-equivalent focal length (one lens with the framing), the panel's focus and f-number
        D3D11_MAPPED_SUBRESOURCE m;
        if (SUCCEEDED(ctx->Map(g_pdCb, 0, D3D11_MAP_WRITE_DISCARD, 0, &m)))
        {
            static const float kSteps[2] = { 1.5f, 0.6f };   // STANDARD / HIGH
            const float p[16] = {
                g_ph.dofFocus, mm * 0.001f, g_ph.dofAperture, (float)H,
                (float)(W / 2), (float)(H / 2), g_phMaxBlur * (float)H / 1080.0f, kSteps[g_phDofQuality ? 1 : 0],
                g_phBokeh, (float)g_phBlades, g_phBladeRot * 0.0174533f, 0.0f,
                0.0f, 0.0f, 0.0f, 0.0f };
            memcpy(m.pData, p, sizeof(p));
            ctx->Unmap(g_pdCb, 0);
        }
        PdSaved saved;
        pd_save(ctx, saved);
        ID3D11Buffer* cbs[2] = { g_pdCb, scene };
        ID3D11SamplerState* smp[2] = { g_pdPoint, g_pdLinear };
        ID3D11ShaderResourceView* none[3] = { NULL, NULL, NULL };
        ctx->IASetInputLayout(NULL);
        ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        ctx->VSSetShader(g_pdVs, NULL, 0);
        ctx->GSSetShader(NULL, NULL, 0);
        ctx->RSSetState(g_pdRs);
        ctx->OMSetBlendState(NULL, NULL, 0xffffffff);
        ctx->OMSetDepthStencilState(g_pdDss, 0);
        ctx->PSSetConstantBuffers(6, 2, cbs);
        ctx->PSSetSamplers(6, 2, smp);
        D3D11_VIEWPORT half = { 0, 0, (float)(W / 2), (float)(H / 2), 0, 1 };
        D3D11_VIEWPORT full = { 0, 0, (float)W, (float)H, 0, 1 };
        // 1. prefilter -> half[0]
        ctx->PSSetShaderResources(0, 3, none);
        ctx->OMSetRenderTargets(1, &g_pdHalfRtv[0], NULL);
        ctx->RSSetViewports(1, &half);
        ID3D11ShaderResourceView* in1[2] = { sharp, depth };
        ctx->PSSetShaderResources(0, 2, in1);
        ctx->PSSetShader(g_pdPre, NULL, 0);
        ctx->Draw(3, 0);
        // 2. gather half[0] -> half[1]
        ctx->OMSetRenderTargets(1, &g_pdHalfRtv[1], NULL);
        ctx->PSSetShaderResources(2, 1, &g_pdHalfSrv[0]);
        ctx->PSSetShader(g_pdGather, NULL, 0);
        ctx->Draw(3, 0);
        // 3. composite -> Fox's target, full res
        ctx->PSSetShaderResources(2, 1, none);
        ctx->OMSetRenderTargets(1, &rtv, NULL);
        ctx->RSSetViewports(1, &full);
        ID3D11ShaderResourceView* in3[3] = { sharp, depth, g_pdHalfSrv[1] };
        ctx->PSSetShaderResources(0, 3, in3);
        ctx->PSSetShader(g_pdComp, NULL, 0);
        ctx->Draw(3, 0);
        ctx->PSSetShaderResources(0, 3, none);
        pd_restore(ctx, saved);
        InterlockedIncrement(&g_pdRan);
    }
    if (sharp) sharp->Release();
    if (rtv) rtv->Release();
    if (depth) depth->Release();
    if (scene) scene->Release();
    dev->Release();
    return ok;
}

// ============================================================================================================
// v2 (ADR-0055 amendment 1, 2026-10-21): a port of Otis_Inf's CinematicDOF (src/shaders/custom/photo_cdof.hlsl,
// BSD-2, notice kept there), run BEFORE Fox's bloom: at the first full-res draw of the bloom extract
// (c852433179703ced) the scene is copied, blurred by the 13 passes and written back, so Fox's bloom and lens flare
// are built from the blurred picture, and the scene alpha still holds Fox's HDR luminance (sqrt(L / 32)) that turns
// real lamps into bright bokeh. Fox's DOF chain then runs on the blurred scene; its last draw (ImageBlend) only passes
// our result through (ps_copy). If the bloom slot did not run this frame, the whole blur runs at ImageBlend instead
// (without Fox's HDR, which Fox's DOF has overwritten there).
// ============================================================================================================

static const uint64_t kPdBloomExtractHash = 0xc852433179703cedull;
static ID3D11PixelShader* g_pd2Bloom[PH_BLEND_SLOTS] = { NULL, NULL, NULL, NULL };

enum { kPd2Coc, kPd2TileTmp, kPd2Tile, kPd2TileN, kPd2Buf4, kPd2Buf5,             // full res
       kPd2Gauss1, kPd2Gauss2, kPd2Buf1, kPd2Buf2, kPd2Buf3, kPd2TexCount };      // half res
enum { kPd2PsCoc, kPd2PsTileH, kPd2PsTileV, kPd2PsTileN, kPd2PsGauss1, kPd2PsGauss2, kPd2PsPre, kPd2PsFar,
       kPd2PsNear, kPd2PsTent, kPd2PsCombine, kPd2PsPost1, kPd2PsFinal, kPd2PsCopy, kPd2PsCount };
static const char* const kPd2PsNames[kPd2PsCount] = { "ps_coc", "ps_tile_h", "ps_tile_v", "ps_tile_neighbor",
    "ps_coc_gauss1", "ps_coc_gauss2", "ps_preblur", "ps_far", "ps_near", "ps_tent", "ps_combine", "ps_post1", "ps_final",
    "ps_copy" };

static ID3D11VertexShader* g_pd2Vs = NULL;
static ID3D11PixelShader* g_pd2Ps[kPd2PsCount] = {};
static ID3D11Buffer* g_pd2Cb = NULL;
static ID3D11SamplerState* g_pd2Point = NULL;    // mirror addressing (as the original's samplers)
static ID3D11SamplerState* g_pd2Linear = NULL;
static ID3D11Texture2D* g_pd2Tex[kPd2TexCount] = {};
static ID3D11ShaderResourceView* g_pd2Srv[kPd2TexCount] = {};
static ID3D11RenderTargetView* g_pd2Rtv[kPd2TexCount] = {};
static UINT g_pd2W = 0, g_pd2H = 0;
static ID3D11Texture2D* g_pd2Sharp = NULL;       // copy of the scene at the bloom slot
static ID3D11ShaderResourceView* g_pd2SharpSrv = NULL;
static D3D11_TEXTURE2D_DESC g_pd2SharpDesc = {};
static ID3D11Resource* g_pd2SceneRes = NULL;     // the scene texture we last wrote (key for its RTV)
static ID3D11RenderTargetView* g_pd2SceneRtv = NULL;
static volatile int g_pd2Failed = 0;
static volatile LONG g_pd2BloomRuns = 0;         // bloom-slot runs not yet consumed by an ImageBlend (pass-through)

static void pd2_on_create_ps(ID3D11PixelShader* ps, uint64_t hash)
{
    if (ps == NULL || hash != kPdBloomExtractHash)
    {
        return;
    }
    AcquireSRWLockExclusive(&g_pdLock);
    for (int i = 0; i < PH_BLEND_SLOTS; i++)
    {
        if (g_pd2Bloom[i] == NULL || g_pd2Bloom[i] == ps)
        {
            g_pd2Bloom[i] = ps;
            break;
        }
    }
    ReleaseSRWLockExclusive(&g_pdLock);
}

static int pd2_is_bloom(void* ps)
{
    if (ps == NULL)
    {
        return 0;
    }
    for (int i = 0; i < PH_BLEND_SLOTS; i++)
    {
        if (g_pd2Bloom[i] == ps)
        {
            return 1;
        }
    }
    return 0;
}

static int pd2_build(ID3D11Device* dev)
{
    char* src = read_whole_file("mgsvcs_shaders\\photo_cdof.hlsl");
    ID3DBlob* vs = NULL;
    int ok = 1;
    if (src == NULL)
    {
        log_core("mgsvcs_core: photo dof v2: shader missing (mgsvcs_shaders\\photo_cdof.hlsl)");
        return 0;
    }
    const DWORD t0 = GetTickCount();
    ok = pd_compile_one(dev, src, "vs_main", "vs_5_0", &vs);
    if (ok)
    {
        dev->CreateVertexShader(vs->GetBufferPointer(), vs->GetBufferSize(), NULL, &g_pd2Vs);
        vs->Release();
    }
    for (int i = 0; ok && i < kPd2PsCount; i++)
    {
        ID3DBlob* b = NULL;
        ok = pd_compile_one(dev, src, kPd2PsNames[i], "ps_5_0", &b);
        if (ok)
        {
            ok = SUCCEEDED(dev->CreatePixelShader(b->GetBufferPointer(), b->GetBufferSize(), NULL, &g_pd2Ps[i]));
            b->Release();
        }
    }
    free(src);
    if (ok)
    {
        D3D11_BUFFER_DESC bd = {};
        bd.ByteWidth = 96;
        bd.Usage = D3D11_USAGE_DYNAMIC;
        bd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
        bd.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
        dev->CreateBuffer(&bd, NULL, &g_pd2Cb);
        D3D11_SAMPLER_DESC sd = {};
        sd.AddressU = sd.AddressV = sd.AddressW = D3D11_TEXTURE_ADDRESS_MIRROR;
        sd.MaxLOD = D3D11_FLOAT32_MAX;
        sd.Filter = D3D11_FILTER_MIN_MAG_MIP_POINT;
        dev->CreateSamplerState(&sd, &g_pd2Point);
        sd.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
        dev->CreateSamplerState(&sd, &g_pd2Linear);
        if (g_pdRs == NULL)   // shared with v1
        {
            D3D11_RASTERIZER_DESC rd = {};
            rd.FillMode = D3D11_FILL_SOLID;
            rd.CullMode = D3D11_CULL_NONE;
            rd.DepthClipEnable = TRUE;
            dev->CreateRasterizerState(&rd, &g_pdRs);
        }
        if (g_pdDss == NULL)
        {
            D3D11_DEPTH_STENCIL_DESC dd = {};
            dd.DepthEnable = FALSE;
            dd.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ZERO;
            dd.DepthFunc = D3D11_COMPARISON_ALWAYS;
            dev->CreateDepthStencilState(&dd, &g_pdDss);
        }
        ok = g_pd2Vs && g_pd2Cb && g_pd2Point && g_pd2Linear && g_pdRs && g_pdDss;
    }
    char line[160];
    _snprintf_s(line, sizeof(line), _TRUNCATE, "mgsvcs_core: photo dof v2 (CinematicDOF port): %s (%lu ms)",
        ok ? "compiled" : "not available", (unsigned long)(GetTickCount() - t0));
    log_core(line);
    return ok;
}

static int pd2_targets(ID3D11Device* dev, UINT w, UINT h)
{
    if (g_pd2Tex[0] != NULL && g_pd2W == w && g_pd2H == h)
    {
        return 1;
    }
    for (int i = 0; i < kPd2TexCount; i++)
    {
        pd_rel(g_pd2Srv[i]);
        pd_rel(g_pd2Rtv[i]);
        pd_rel(g_pd2Tex[i]);
    }
    for (int i = 0; i < kPd2TexCount; i++)
    {
        D3D11_TEXTURE2D_DESC td = {};
        const int half = i >= kPd2Gauss1;
        td.Width = half ? (w + 1) / 2 : w;
        td.Height = half ? (h + 1) / 2 : h;
        td.MipLevels = 1;
        td.ArraySize = 1;
        td.Format = (i <= kPd2TileN || i == kPd2Gauss1) ? DXGI_FORMAT_R16_FLOAT :
            i == kPd2Gauss2 ? DXGI_FORMAT_R16G16_FLOAT : DXGI_FORMAT_R16G16B16A16_FLOAT;
        td.SampleDesc.Count = 1;
        td.Usage = D3D11_USAGE_DEFAULT;
        td.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET;
        if (FAILED(dev->CreateTexture2D(&td, NULL, &g_pd2Tex[i])) ||
            FAILED(dev->CreateShaderResourceView(g_pd2Tex[i], NULL, &g_pd2Srv[i])) ||
            FAILED(dev->CreateRenderTargetView(g_pd2Tex[i], NULL, &g_pd2Rtv[i])))
        {
            log_core("mgsvcs_core: photo dof v2: work textures failed");
            return 0;
        }
    }
    g_pd2W = w;
    g_pd2H = h;
    return 1;
}

struct Pd2Saved
{
    ID3D11VertexShader* vs;
    ID3D11GeometryShader* gs;
    ID3D11PixelShader* ps;
    ID3D11ShaderResourceView* srv[6];
    ID3D11Buffer* cb[2];
    ID3D11SamplerState* smp[2];
    ID3D11RenderTargetView* rtv[8];
    ID3D11DepthStencilView* dsv;
    D3D11_VIEWPORT vp[D3D11_VIEWPORT_AND_SCISSORRECT_OBJECT_COUNT_PER_PIPELINE];
    UINT nvp;
    ID3D11InputLayout* il;
    D3D11_PRIMITIVE_TOPOLOGY topo;
    ID3D11RasterizerState* rs;
    ID3D11BlendState* bs;
    float bf[4];
    UINT sm;
    ID3D11DepthStencilState* dss;
    UINT sref;
};

static void pd2_save(ID3D11DeviceContext* c, Pd2Saved& s)
{
    memset(&s, 0, sizeof(s));
    c->VSGetShader(&s.vs, NULL, NULL);
    c->GSGetShader(&s.gs, NULL, NULL);
    c->PSGetShader(&s.ps, NULL, NULL);
    c->PSGetShaderResources(0, 6, s.srv);
    c->PSGetConstantBuffers(6, 2, s.cb);
    c->PSGetSamplers(6, 2, s.smp);
    c->OMGetRenderTargets(8, s.rtv, &s.dsv);
    s.nvp = D3D11_VIEWPORT_AND_SCISSORRECT_OBJECT_COUNT_PER_PIPELINE;
    c->RSGetViewports(&s.nvp, s.vp);
    c->IAGetInputLayout(&s.il);
    c->IAGetPrimitiveTopology(&s.topo);
    c->RSGetState(&s.rs);
    c->OMGetBlendState(&s.bs, s.bf, &s.sm);
    c->OMGetDepthStencilState(&s.dss, &s.sref);
}

static void pd2_restore(ID3D11DeviceContext* c, Pd2Saved& s)
{
    ID3D11ShaderResourceView* none[6] = {};
    c->PSSetShaderResources(0, 6, none);   // our views off first (a target may be bound again below)
    c->VSSetShader(s.vs, NULL, 0);
    c->GSSetShader(s.gs, NULL, 0);
    c->PSSetShader(s.ps, NULL, 0);
    c->OMSetRenderTargets(8, s.rtv, s.dsv);
    c->PSSetShaderResources(0, 6, s.srv);
    c->PSSetConstantBuffers(6, 2, s.cb);
    c->PSSetSamplers(6, 2, s.smp);
    c->RSSetViewports(s.nvp, s.vp);
    c->IASetInputLayout(s.il);
    c->IASetPrimitiveTopology(s.topo);
    c->RSSetState(s.rs);
    c->OMSetBlendState(s.bs, s.bf, s.sm);
    c->OMSetDepthStencilState(s.dss, s.sref);
    pd_rel(s.vs); pd_rel(s.gs); pd_rel(s.ps);
    for (int i = 0; i < 6; i++) pd_rel(s.srv[i]);
    for (int i = 0; i < 2; i++) { pd_rel(s.cb[i]); pd_rel(s.smp[i]); }
    for (int i = 0; i < 8; i++) pd_rel(s.rtv[i]);
    pd_rel(s.dsv); pd_rel(s.il); pd_rel(s.rs); pd_rel(s.bs); pd_rel(s.dss);
}

static void pd2_params(ID3D11DeviceContext* ctx, float mm, UINT W, UINT H, float foxHdr)
{
    D3D11_MAPPED_SUBRESOURCE m;
    if (FAILED(ctx->Map(g_pd2Cb, 0, D3D11_MAP_WRITE_DISCARD, 0, &m)))
    {
        return;
    }
    const int high = g_phDofQuality != 0;
    // anamorphic: the original's factor f gives an oval (2 - f) / f tall, so squeeze s -> f = 2 / (s + 1). Spread 1 =
    // the same oval everywhere; alignment 1 = all upright, lower = turned around the centre ("cat's eye")
    const float ana = g_phLensType == 1 ? 2.0f / (g_phSqueeze + 1.0f) : 1.0f;
    const float p[24] = {
        g_ph.dofFocus, mm, g_ph.dofAperture, g_phMaxBlur * 2.0f * (float)H / 1080.0f,
        (float)W, (float)H, high ? 14.0f : 7.0f, g_phBokeh,
        ana, 1.0f, 1.0f - g_phCatsEye, 0.5f,
        high ? 0.5f : 0.0f, high ? 1.0f : 0.0f, (float)g_phBlades, g_phBladeRot * 0.0174533f,
        foxHdr, 0.0f, 0.0f, 0.0f,
        0.0f, 0.0f, 0.0f, 0.0f };
    memcpy(m.pData, p, sizeof(p));
    ctx->Unmap(g_pd2Cb, 0);
}

static void pd2_pass(ID3D11DeviceContext* ctx, int ps, ID3D11RenderTargetView* rtv, UINT w, UINT h,
    ID3D11ShaderResourceView* a, ID3D11ShaderResourceView* b, ID3D11ShaderResourceView* c)
{
    ID3D11ShaderResourceView* none[4] = {};
    ctx->PSSetShaderResources(2, 4, none);
    ctx->OMSetRenderTargets(1, &rtv, NULL);
    const D3D11_VIEWPORT vp = { 0, 0, (float)w, (float)h, 0, 1 };
    ctx->RSSetViewports(1, &vp);
    ID3D11ShaderResourceView* in[3] = { a, b, c };
    ctx->PSSetShaderResources(2, 3, in);
    ctx->PSSetShader(g_pd2Ps[ps], NULL, 0);
    ctx->Draw(3, 0);
}

// The 13 passes: sharp + depth + scene constants -> out (full res). The caller saves / restores the state.
static void pd2_run(ID3D11DeviceContext* ctx, ID3D11ShaderResourceView* sharp, ID3D11ShaderResourceView* depth,
    ID3D11Buffer* scene, ID3D11RenderTargetView* out, UINT W, UINT H)
{
    const UINT w = (W + 1) / 2, h = (H + 1) / 2;
    ID3D11Buffer* cbs[2] = { g_pd2Cb, scene };
    ID3D11SamplerState* smp[2] = { g_pd2Point, g_pd2Linear };
    ID3D11ShaderResourceView* base[2] = { sharp, depth };
    ctx->IASetInputLayout(NULL);
    ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    ctx->VSSetShader(g_pd2Vs, NULL, 0);
    ctx->GSSetShader(NULL, NULL, 0);
    ctx->RSSetState(g_pdRs);
    ctx->OMSetBlendState(NULL, NULL, 0xffffffff);
    ctx->OMSetDepthStencilState(g_pdDss, 0);
    ctx->PSSetConstantBuffers(6, 2, cbs);
    ctx->PSSetSamplers(6, 2, smp);
    ID3D11ShaderResourceView** S = g_pd2Srv;
    ID3D11RenderTargetView** R = g_pd2Rtv;
    ctx->OMSetRenderTargets(1, &R[kPd2Coc], NULL);
    ctx->PSSetShaderResources(0, 2, base);
    pd2_pass(ctx, kPd2PsCoc, R[kPd2Coc], W, H, NULL, NULL, NULL);
    pd2_pass(ctx, kPd2PsTileH, R[kPd2TileTmp], W, H, S[kPd2Coc], NULL, NULL);
    pd2_pass(ctx, kPd2PsTileV, R[kPd2Tile], W, H, S[kPd2TileTmp], NULL, NULL);
    pd2_pass(ctx, kPd2PsTileN, R[kPd2TileN], W, H, S[kPd2Tile], NULL, NULL);
    pd2_pass(ctx, kPd2PsGauss1, R[kPd2Gauss1], w, h, S[kPd2TileN], NULL, NULL);
    pd2_pass(ctx, kPd2PsGauss2, R[kPd2Gauss2], w, h, S[kPd2Gauss1], S[kPd2TileN], NULL);
    pd2_pass(ctx, kPd2PsPre, R[kPd2Buf1], w, h, S[kPd2Coc], NULL, NULL);
    pd2_pass(ctx, kPd2PsFar, R[kPd2Buf2], w, h, S[kPd2Buf1], S[kPd2Coc], NULL);
    pd2_pass(ctx, kPd2PsNear, R[kPd2Buf1], w, h, S[kPd2Buf2], S[kPd2Gauss2], NULL);
    pd2_pass(ctx, kPd2PsTent, R[kPd2Buf3], w, h, S[kPd2Buf2], NULL, NULL);
    pd2_pass(ctx, kPd2PsCombine, R[kPd2Buf4], W, H, S[kPd2Buf3], S[kPd2Buf1], S[kPd2Coc]);
    pd2_pass(ctx, kPd2PsPost1, R[kPd2Buf5], W, H, S[kPd2Buf4], NULL, S[kPd2Coc]);
    pd2_pass(ctx, kPd2PsFinal, out, W, H, S[kPd2Buf5], S[kPd2Buf4], S[kPd2Coc]);
    ID3D11ShaderResourceView* none6[6] = {};
    ctx->PSSetShaderResources(0, 6, none6);
}

// inputs shared by both slots (AddRef'd here; the caller releases them)
static int pd2_inputs(ID3D11ShaderResourceView** depth, ID3D11Buffer** scene)
{
    ph_focus_lock();
    *depth = g_phDepthSrv;
    *scene = g_phSceneCopy;
    if (*depth) (*depth)->AddRef();
    if (*scene) (*scene)->AddRef();
    LeaveCriticalSection(&g_phFocusLock);
    return *depth != NULL && *scene != NULL;
}

static int pd2_ready(ID3D11Device* dev)
{
    if (g_pd2Failed)
    {
        return 0;
    }
    if (g_pd2Vs == NULL && !pd2_build(dev))
    {
        g_pd2Failed = 1;
        return 0;
    }
    return 1;
}

static int pd2_wanted(void)
{
    return g_photoActive && g_phDofOverride && g_phLensBlur && !g_pdV1 && ph_view_focal_mm() > 0.0f;
}

// HookDraw at Fox's bloom extract (before its draw). The first, full-res draw of the frame: blur the scene in place.
static void photo_dof_before_bloom(ID3D11DeviceContext* ctx, void* ps)
{
    if (!pd2_wanted() || !pd2_is_bloom(ps))
    {
        return;
    }
    ID3D11ShaderResourceView* sceneSrv = NULL;
    ctx->PSGetShaderResources(0, 1, &sceneSrv);
    if (sceneSrv == NULL)
    {
        return;
    }
    ID3D11Resource* res = NULL;
    ID3D11Texture2D* tex = NULL;
    sceneSrv->GetResource(&res);
    sceneSrv->Release();
    if (res == NULL || FAILED(res->QueryInterface(__uuidof(ID3D11Texture2D), (void**)&tex)))
    {
        pd_rel(res);
        return;
    }
    D3D11_TEXTURE2D_DESC d;
    tex->GetDesc(&d);
    ID3D11Device* dev = NULL;
    ctx->GetDevice(&dev);
    ID3D11ShaderResourceView* depth = NULL;
    ID3D11Buffer* scene = NULL;
    // the full-res draw only (the second extract draw reads a 480x270 buffer), a target we can write, single sample
    const int big = d.Width >= 640 && d.Height >= 360 && (d.BindFlags & D3D11_BIND_RENDER_TARGET) && d.SampleDesc.Count == 1 &&
        d.ArraySize == 1;
    if (big && dev != NULL && pd2_ready(dev) && pd2_inputs(&depth, &scene) && pd2_targets(dev, d.Width, d.Height))
    {
        // our copy of the scene (the sharp input) and a target view on the scene itself (cached by resource)
        if (g_pd2Sharp == NULL || g_pd2SharpDesc.Width != d.Width || g_pd2SharpDesc.Height != d.Height ||
            g_pd2SharpDesc.Format != d.Format || g_pd2SharpDesc.MipLevels != d.MipLevels)
        {
            pd_rel(g_pd2SharpSrv);
            pd_rel(g_pd2Sharp);
            D3D11_TEXTURE2D_DESC c = d;
            c.Usage = D3D11_USAGE_DEFAULT;
            c.BindFlags = D3D11_BIND_SHADER_RESOURCE;
            c.CPUAccessFlags = 0;
            c.MiscFlags = 0;
            D3D11_SHADER_RESOURCE_VIEW_DESC sd = {};
            sd.Format = ph_typed(d.Format);
            sd.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
            sd.Texture2D.MipLevels = 1;
            if (FAILED(dev->CreateTexture2D(&c, NULL, &g_pd2Sharp)) ||
                FAILED(dev->CreateShaderResourceView(g_pd2Sharp, &sd, &g_pd2SharpSrv)))
            {
                pd_rel(g_pd2SharpSrv);
                pd_rel(g_pd2Sharp);
            }
            g_pd2SharpDesc = d;
        }
        if (g_pd2SceneRes != res)
        {
            pd_rel(g_pd2SceneRtv);
            pd_rel(g_pd2SceneRes);
            D3D11_RENDER_TARGET_VIEW_DESC rd = {};
            rd.Format = ph_typed(d.Format);
            rd.ViewDimension = D3D11_RTV_DIMENSION_TEXTURE2D;
            if (SUCCEEDED(dev->CreateRenderTargetView(res, &rd, &g_pd2SceneRtv)))
            {
                g_pd2SceneRes = res;
                res->AddRef();
            }
        }
        if (g_pd2Sharp != NULL && g_pd2SharpSrv != NULL && g_pd2SceneRtv != NULL)
        {
            Pd2Saved saved;
            pd2_save(ctx, saved);
            ID3D11ShaderResourceView* none6[6] = {};
            ctx->PSSetShaderResources(0, 6, none6);   // the scene is Fox's t0 here: unbind before writing to it
            ctx->CopyResource(g_pd2Sharp, tex);
            pd2_params(ctx, ph_view_focal_mm(), d.Width, d.Height, g_phFoxHdr);
            pd2_run(ctx, g_pd2SharpSrv, depth, scene, g_pd2SceneRtv, d.Width, d.Height);
            pd2_restore(ctx, saved);
            InterlockedIncrement(&g_pd2BloomRuns);
        }
    }
    pd_rel(depth);
    pd_rel(scene);
    pd_rel(dev);
    tex->Release();
    res->Release();
}

// ImageBlend while v2 is on: pass our result through (it already ran at the bloom), or run it here as a fallback.
static int pd2_at_blend(ID3D11DeviceContext* ctx)
{
    ID3D11Device* dev = NULL;
    ctx->GetDevice(&dev);
    if (dev == NULL || !pd2_ready(dev))
    {
        pd_rel(dev);
        return 0;
    }
    ID3D11ShaderResourceView* sharp = NULL;
    ID3D11RenderTargetView* rtv = NULL;
    ctx->PSGetShaderResources(0, 1, &sharp);
    ctx->OMGetRenderTargets(1, &rtv, NULL);
    int ok = 0;
    UINT W = 0, H = 0;
    if (sharp != NULL && rtv != NULL)
    {
        ID3D11Resource* res = NULL;
        ID3D11Texture2D* tex = NULL;
        rtv->GetResource(&res);
        if (res != NULL && SUCCEEDED(res->QueryInterface(__uuidof(ID3D11Texture2D), (void**)&tex)))
        {
            D3D11_TEXTURE2D_DESC d;
            tex->GetDesc(&d);
            W = d.Width;
            H = d.Height;
            tex->Release();
        }
        pd_rel(res);
    }
    if (W >= 16 && H >= 16)
    {
        Pd2Saved saved;
        if (InterlockedExchange(&g_pd2BloomRuns, 0) > 0)
        {
            // pass-through: Fox's sharp input (t0) is our blurred scene; written with alpha 1 like ImageBlend
            pd2_save(ctx, saved);
            ID3D11Buffer* cbs[1] = { g_pd2Cb };
            ctx->IASetInputLayout(NULL);
            ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
            ctx->VSSetShader(g_pd2Vs, NULL, 0);
            ctx->GSSetShader(NULL, NULL, 0);
            ctx->RSSetState(g_pdRs);
            ctx->OMSetBlendState(NULL, NULL, 0xffffffff);
            ctx->OMSetDepthStencilState(g_pdDss, 0);
            ctx->PSSetConstantBuffers(6, 1, cbs);
            ctx->OMSetRenderTargets(1, &rtv, NULL);
            const D3D11_VIEWPORT vp = { 0, 0, (float)W, (float)H, 0, 1 };
            ctx->RSSetViewports(1, &vp);
            ctx->PSSetShaderResources(0, 1, &sharp);
            ctx->PSSetShader(g_pd2Ps[kPd2PsCopy], NULL, 0);
            ctx->Draw(3, 0);
            pd2_restore(ctx, saved);
            ok = 1;
        }
        else
        {
            // fallback: the whole blur here (the scene alpha is Fox's DOF ratio by now, so no Fox HDR)
            ID3D11ShaderResourceView* depth = NULL;
            ID3D11Buffer* scene = NULL;
            if (pd2_inputs(&depth, &scene) && pd2_targets(dev, W, H))
            {
                pd2_save(ctx, saved);
                pd2_params(ctx, ph_view_focal_mm(), W, H, 0.0f);
                pd2_run(ctx, sharp, depth, scene, rtv, W, H);
                pd2_restore(ctx, saved);
                ok = 1;
            }
            pd_rel(depth);
            pd_rel(scene);
        }
    }
    pd_rel(sharp);
    pd_rel(rtv);
    dev->Release();
    return ok;
}

// HookDraw at Fox's ImageBlend, before its draw. 1 = ours drew (skip Fox's draw), 0 = let Fox draw.
static int photo_dof_draw(ID3D11DeviceContext* ctx, void* ps)
{
    if (!g_photoActive || !ph_is_blend(ps))
    {
        return 0;
    }
    InterlockedIncrement(&g_pdBlendSeen);
    pd_log_tick();
    if (g_pdV1)
    {
        return pd1_draw(ctx, ps);
    }
    if (!pd2_wanted())
    {
        InterlockedExchange(&g_pd2BloomRuns, 0);
        return 0;
    }
    const int ran = pd2_at_blend(ctx);
    if (ran)
    {
        InterlockedIncrement(&g_pdRan);
    }
    return ran;
}
