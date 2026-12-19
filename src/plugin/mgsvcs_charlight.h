// mgsvcs_charlight.h - Character light (ADR-0075, 2026-10-29). Included from mgsvcs_core.cpp before mgsvcs_eye.h.
//
// A rim light on the characters, as Horizon and The Last of Us Part II light theirs in gameplay (human: "Should we add a
// accent/rim/spot light? ... Do it, and on lighting menu"). Off by default (one layer at a time): LIGHT > CHARACTERS.
//
// Which pixels (recon 2026-10-29, tools/rdc_char_stencil.py on two recordings): Fox's object-velocity pass redraws the moving
// meshes; its solid draws (GBufferVelocity_vs e2ecdca3ad9fbcda, not the alpha-cut GBufferMaskedVelocity that sways foliage)
// cover Snake and his gear exactly, and the moving characters and vehicles. Material indices alone also hit props (container
// paint, table legs), and Fox's stencil bit for them is reused before the lighting. So after each solid velocity draw the
// same draw goes depth-only into our own target (as the footprints' "from below" map does, mgsvcs_ground.h), and at the
// combine a pixel is a character's where that depth matches the scene's.
// am. 4 (2026-10-29, second kicker session): the game draws no velocity while it is paused (photo mode), so the light went
// out exactly where the characters are looked at most (0 mask draws in a 10 s window of 878 frames). The velocity pass now
// only says WHICH meshes are characters (their index buffer, offset, first index, base vertex and count); the mask is drawn
// from the G-buffer draws of those meshes, which Fox makes every frame, paused or not. A mesh is forgotten after ~600 frames
// in which the velocity pass ran without it (a vehicle parked), never while the game is paused.
// The light (am. 3, 2026-10-29, human: "Yes, make it directional"): a kicker from behind the character, on a side that follows
// the sun (Fox's cPSLight, copied on the GPU when its sun shader is bound), with a highlight from Fox's G-buffer roughness, on
// Fox's G-buffer normals (taken at the sky light pass), faded in the dark (char_light_ps.hlsl). It is added into the diffuse
// and specular light the combine reads, which are already exposed (am. 2), so its albedo, AO, fog, eye adaptation and night
// darkness apply.

static int g_clEnable = 0;            // the LIGHT row (OFF / RIM)
static float g_clStrength = 0.5f;     // its slider
static float g_clWidth = 3.0f;        // Fresnel power: higher = a thinner rim
static int g_clDebug = 0;             // [char_light] debug = 1: the mask alone, bright green

static const uint64_t kClVelVsHash = 0xe2ecdca3ad9fbcdaull;     // GBufferVelocity_vs (solid)
static const uint64_t kClSkyEncodePsHash = 0x0e9ee951836c5a19ull;   // SSLighting2_SH_SkyLight_Encode_ps (binds the normals at t0)

static ID3D11VertexShader* g_clVelVs[8] = {};
static ID3D11PixelShader* g_clSkyPs = NULL;
static SRWLOCK g_clLock = SRWLOCK_INIT;
static ID3D11ShaderResourceView* g_clNormals = NULL;   // Fox's G-buffer normals (full size), refreshed at the sky light pass
// am. 3: Fox's sun pass (SunLight_DL_CS_ES_ps / SunLight_DL_CS_ps, as mgsvcs_hairgroom.h knows them). Under the lighting add-on
// its draw never reaches HookDraw (the add-on draws its own sun shader and skips the game's), but the add-on binds Fox's
// shader back after its draw with the sun's constants still bound, so the copy is made when the shader is bound.
static const uint64_t kClSunPsHash[2] = { 0x94ebfbaef8847e35ull, 0x88bb7688e2536007ull };
static ID3D11PixelShader* g_clSunPs[2] = {};
static ID3D11Buffer* g_clSunCb = NULL;                 // cPSLight rows 0-1: toward the sun (view space), its colour
static ID3D11ShaderResourceView* g_clSpecGb = NULL;    // Fox's G-buffer RT2 (roughness, specular map), from the sun pass
static volatile LONG g_clSunTick = 0;                  // GetTickCount of the last copy (0 = never)
static volatile LONG g_clSunCopies = 0, g_clSpecDrawn = 0;

static ID3D11Texture2D* g_clMaskTex = NULL;            // R32 typeless: our depth of the solid velocity draws
static ID3D11DepthStencilView* g_clMaskDsv = NULL;
static ID3D11ShaderResourceView* g_clMaskSrv = NULL;
static UINT g_clMaskW = 0, g_clMaskH = 0;
static ID3D11DepthStencilState* g_clDss[2] = {};       // [0] LESS (clear 1), [1] GREATER (Fox's reversed depth, clear 0)
static float g_clClearValue = 1.0f;
static volatile LONG g_clFrame = 1;                    // presents
// The mask is cleared right after the main view's combine read it, on the combine's own context, so in the GPU's order it holds
// the velocity draws since the last combine: this frame's. (The first build stamped it with the present count; the game
// records the velocity pass and the combine on worker threads, a present nearly always fell between them, and the 2026-10-29
// session applied the light 2-8 times in 10 s of ~800 frames.)
static volatile LONG g_clMaskDirty = 0;                // velocity draws since the last clear
static ID3D11DepthStencilView* g_clMaskCleared = NULL; // the mask the first clear was made for
static volatile LONG g_clMaskDraws = 0, g_clApplied = 0, g_clNoTarget = 0, g_clCombines = 0;
// am. 4: the meshes the velocity pass drew (solid), by mesh key; open addressing, never removed (a key is reused in place)
static const int kClKeys = 4096;   // a power of two
struct ClKey
{
    volatile LONG64 key;    // 0 = empty
    volatile LONG seen;     // g_clVelFrame when the velocity pass last drew it
};
static ClKey g_clKey[kClKeys] = {};
static volatile LONG g_clVelFrame = 1;      // frames in which the velocity pass ran (it stops while the game is paused)
static volatile LONG g_clVelThisFrame = 0;  // velocity draws since the last present
static volatile LONG g_clVelSeen = 0, g_clKeysNew = 0;
static const LONG kClKeyFrames = 600;       // forgotten after this many velocity frames without it

static ID3D11VertexShader* g_clVs = NULL;
static ID3D11PixelShader* g_clPs = NULL;
static ID3D11Buffer* g_clCb = NULL;
static ID3D11BlendState* g_clAdd = NULL;
static ID3D11RasterizerState* g_clRs = NULL;
static int g_clTried = 0, g_clFailed = 0;
static ID3D11Resource* g_clRtvOf[8] = {};               // the diffuse and specular light targets seen at the combine, with our views
static ID3D11RenderTargetView* g_clRtv[8] = {};
static int g_clRtvNext = 0;

static int cl_armed(void)
{
    return g_clEnable != 0;
}

// From HookCreateVertexShader: the solid object-velocity VS
static void cl_on_create_vs(const void* bytecode, SIZE_T length, ID3D11VertexShader* vs)
{
    if (vs == NULL || bytecode == NULL || length == 0 || g_inCreateMagenta || fnv1a64(bytecode, (size_t)length) != kClVelVsHash)
    {
        return;
    }
    AcquireSRWLockExclusive(&g_clLock);
    for (int i = 0; i < 8; ++i)
    {
        if (g_clVelVs[i] == vs) break;
        if (g_clVelVs[i] == NULL)
        {
            vs->AddRef();
            g_clVelVs[i] = vs;
            break;
        }
    }
    ReleaseSRWLockExclusive(&g_clLock);
}

// From HookCreatePixelShader: the sky light pass
static void cl_on_create_ps(ID3D11PixelShader* ps, uint64_t hash)
{
    if (ps != NULL && hash == kClSkyEncodePsHash && g_clSkyPs == NULL)
    {
        ps->AddRef();
        g_clSkyPs = ps;
    }
    for (int i = 0; i < 2; ++i)
    {
        if (ps != NULL && hash == kClSunPsHash[i] && g_clSunPs[i] == NULL)
        {
            ps->AddRef();
            g_clSunPs[i] = ps;
        }
    }
}

static int cl_is_vel(ID3D11VertexShader* vs)
{
    for (int i = 0; vs != NULL && i < 8 && g_clVelVs[i] != NULL; ++i)
    {
        if (g_clVelVs[i] == vs) return 1;
    }
    return 0;
}

// HookDraw (any full-screen draw): at the sky light pass, the G-buffer normals it binds at t0
static void cl_note_draw(ID3D11DeviceContext* ctx)
{
    if (!g_clEnable || g_clSkyPs == NULL || t_lastPsCtx != ctx || t_lastPs != g_clSkyPs)
    {
        return;
    }
    ID3D11ShaderResourceView* n = NULL;
    ctx->PSGetShaderResources(0, 1, &n);
    if (n == NULL)
    {
        return;
    }
    AcquireSRWLockExclusive(&g_clLock);
    if (g_clNormals != n)
    {
        if (g_clNormals != NULL) g_clNormals->Release();
        g_clNormals = n;
        n = NULL;
    }
    ReleaseSRWLockExclusive(&g_clLock);
    if (n != NULL) n->Release();
}

// HookPSSetShader, Fox's sun shader (am. 3): its cPSLight rows 0-1 into our copy (on the GPU, in this context's order, so
// the last copy before the combine is that frame's sun) and the G-buffer RT2 it reads at t1
static void cl_on_bind_ps(ID3D11DeviceContext* ctx, ID3D11PixelShader* ps)
{
    if (!g_clEnable || ps == NULL || (ps != g_clSunPs[0] && ps != g_clSunPs[1]))
    {
        return;
    }
    if (g_clSunCb == NULL)
    {
        ID3D11Device* dev = NULL;
        ctx->GetDevice(&dev);
        ID3D11Buffer* b = NULL;
        D3D11_BUFFER_DESC bd = {};
        bd.ByteWidth = 32;
        bd.Usage = D3D11_USAGE_DEFAULT;
        bd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
        if (dev != NULL && SUCCEEDED(dev->CreateBuffer(&bd, NULL, &b)) && b != NULL &&
            InterlockedCompareExchangePointer((PVOID*)&g_clSunCb, b, NULL) != NULL)
        {
            b->Release();   // another thread made it first
        }
        gi_release((IUnknown**)&dev);
        if (g_clSunCb == NULL)
        {
            return;
        }
    }
    ID3D11Buffer* src = NULL;
    UINT first = 0, num = 0;
    ID3D11DeviceContext1* c1 = NULL;
    if (SUCCEEDED(ctx->QueryInterface(__uuidof(ID3D11DeviceContext1), reinterpret_cast<void**>(&c1))) && c1 != NULL)
    {
        c1->PSGetConstantBuffers1(3, 1, &src, &first, &num);   // Fox binds ranges of one big buffer
        c1->Release();
    }
    else
    {
        ctx->PSGetConstantBuffers(3, 1, &src);
    }
    if (src != NULL)
    {
        D3D11_BUFFER_DESC bd = {};
        src->GetDesc(&bd);
        const UINT from = first * 16;
        if ((bd.BindFlags & D3D11_BIND_CONSTANT_BUFFER) != 0 && from + 32 <= bd.ByteWidth)
        {
            D3D11_BOX box = { from, 0, 0, from + 32, 1, 1 };
            ctx->CopySubresourceRegion(g_clSunCb, 0, 0, 0, 0, src, 0, &box);
            InterlockedExchange(&g_clSunTick, (LONG)(GetTickCount() | 1));
            InterlockedIncrement(&g_clSunCopies);
        }
        src->Release();
    }
    ID3D11ShaderResourceView* sg = NULL;
    ctx->PSGetShaderResources(1, 1, &sg);
    if (sg != NULL)
    {
        AcquireSRWLockExclusive(&g_clLock);
        if (g_clSpecGb != sg)
        {
            if (g_clSpecGb != NULL) g_clSpecGb->Release();
            g_clSpecGb = sg;
            sg = NULL;
        }
        ReleaseSRWLockExclusive(&g_clLock);
        if (sg != NULL) sg->Release();
    }
}

// Our depth target at the velocity pass's size (made once a size)
static int cl_ensure_mask(ID3D11Device* dev, UINT w, UINT h)
{
    if (g_clMaskDsv != NULL && g_clMaskW == w && g_clMaskH == h)
    {
        return 1;
    }
    gi_release((IUnknown**)&g_clMaskSrv);
    gi_release((IUnknown**)&g_clMaskDsv);
    gi_release((IUnknown**)&g_clMaskTex);
    D3D11_TEXTURE2D_DESC td = {};
    td.Width = w;
    td.Height = h;
    td.MipLevels = 1;
    td.ArraySize = 1;
    td.Format = DXGI_FORMAT_R32_TYPELESS;
    td.SampleDesc.Count = 1;
    td.BindFlags = D3D11_BIND_DEPTH_STENCIL | D3D11_BIND_SHADER_RESOURCE;
    D3D11_DEPTH_STENCIL_VIEW_DESC dd = {};
    dd.Format = DXGI_FORMAT_D32_FLOAT;
    dd.ViewDimension = D3D11_DSV_DIMENSION_TEXTURE2D;
    D3D11_SHADER_RESOURCE_VIEW_DESC sd = {};
    sd.Format = DXGI_FORMAT_R32_FLOAT;
    sd.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
    sd.Texture2D.MipLevels = 1;
    if (FAILED(dev->CreateTexture2D(&td, NULL, &g_clMaskTex)) || FAILED(dev->CreateDepthStencilView(g_clMaskTex, &dd, &g_clMaskDsv)) ||
        FAILED(dev->CreateShaderResourceView(g_clMaskTex, &sd, &g_clMaskSrv)))
    {
        gi_release((IUnknown**)&g_clMaskSrv);
        gi_release((IUnknown**)&g_clMaskDsv);
        gi_release((IUnknown**)&g_clMaskTex);
        return 0;
    }
    if (g_clDss[0] == NULL)
    {
        D3D11_DEPTH_STENCIL_DESC ds = {};
        ds.DepthEnable = TRUE;
        ds.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ALL;
        ds.DepthFunc = D3D11_COMPARISON_LESS;
        dev->CreateDepthStencilState(&ds, &g_clDss[0]);
        ds.DepthFunc = D3D11_COMPARISON_GREATER;
        dev->CreateDepthStencilState(&ds, &g_clDss[1]);
    }
    g_clMaskW = w;
    g_clMaskH = h;
    char line[128];
    _snprintf_s(line, sizeof(line), _TRUNCATE, "mgsvcs_core: character light: mask %ux%u made", w, h);
    log_core(line);
    return g_clDss[0] != NULL && g_clDss[1] != NULL;
}

// A mesh's key: its index buffer, the buffer's offset, first index, base vertex and index count (0 = none)
static LONG64 cl_mesh_key(ID3D11DeviceContext* ctx, UINT count, UINT start, INT base)
{
    ID3D11Buffer* ib = NULL;
    DXGI_FORMAT fmt = DXGI_FORMAT_UNKNOWN;
    UINT off = 0;
    ctx->IAGetIndexBuffer(&ib, &fmt, &off);
    if (ib == NULL)
    {
        return 0;
    }
    unsigned long long h = 1469598103934665603ULL;
    const unsigned long long parts[5] = { (unsigned long long)(uintptr_t)ib, off, start, (unsigned long long)(unsigned)base,
        count };
    for (int i = 0; i < 5; ++i)
    {
        h ^= parts[i] + 0x9e3779b97f4a7c15ULL + (h << 6) + (h >> 2);
        h *= 1099511628211ULL;
    }
    ib->Release();
    return (LONG64)(h | 1);
}

// The velocity pass drew this mesh: remember it (or refresh it)
static void cl_key_note(LONG64 key)
{
    const LONG frame = g_clVelFrame;
    for (int i = 0, k = (int)(key & (kClKeys - 1)); i < 64; ++i, k = (k + 1) & (kClKeys - 1))
    {
        const LONG64 cur = g_clKey[k].key;
        if (cur == key)
        {
            g_clKey[k].seen = frame;
            return;
        }
        // empty, or forgotten: take it
        if (cur == 0 || frame - g_clKey[k].seen > kClKeyFrames)
        {
            if (InterlockedCompareExchange64(&g_clKey[k].key, key, cur) == cur)
            {
                g_clKey[k].seen = frame;
                InterlockedIncrement(&g_clKeysNew);
                return;
            }
        }
    }
}

static int cl_key_known(LONG64 key)
{
    const LONG frame = g_clVelFrame;
    for (int i = 0, k = (int)(key & (kClKeys - 1)); i < 64; ++i, k = (k + 1) & (kClKeys - 1))
    {
        const LONG64 cur = g_clKey[k].key;
        if (cur == key)
        {
            return frame - g_clKey[k].seen <= kClKeyFrames;
        }
        if (cur == 0)
        {
            return 0;
        }
    }
    return 0;
}

// After every indexed draw of Fox's (HookDrawIndexed / HookDrawIndexedInstanced). A solid velocity draw: its mesh noted. A
// G-buffer draw (three or more targets) of a noted mesh: once more, depth-only, into our target, with Fox's VS, bones, PS,
// viewport and rasterizer (the PS writes to no target); the first after a combine's clear marks the mask in use.
static void cl_after_velocity(ID3D11DeviceContext* ctx, void* fn, int instanced, UINT count, UINT instances, UINT start,
    INT base, UINT startInstance)
{
    if (!g_clEnable || fn == NULL)
    {
        return;
    }
    if (t_lastVsCtx == ctx && cl_is_vel(t_lastVs))
    {
        const LONG64 key = cl_mesh_key(ctx, count, start, base);
        if (key != 0)
        {
            cl_key_note(key);
            InterlockedIncrement(&g_clVelThisFrame);
            InterlockedIncrement(&g_clVelSeen);
        }
        return;
    }
    const LONG64 key = cl_mesh_key(ctx, count, start, base);
    if (key == 0 || !cl_key_known(key))
    {
        return;
    }
    ID3D11RenderTargetView* rtv[8] = {};
    ID3D11DepthStencilView* dsv = NULL;
    ctx->OMGetRenderTargets(8, rtv, &dsv);
    ID3D11DepthStencilState* dss = NULL;
    UINT sref = 0;
    ctx->OMGetDepthStencilState(&dss, &sref);
    int ok = 0;
    if (dsv != NULL && dss != NULL && rtv[0] != NULL && rtv[1] != NULL && rtv[2] != NULL)   // the G-buffer, not shadows
    {
        ID3D11Resource* r = NULL;
        dsv->GetResource(&r);
        ID3D11Texture2D* t = NULL;
        D3D11_TEXTURE2D_DESC td = {};
        if (r != NULL && SUCCEEDED(r->QueryInterface(__uuidof(ID3D11Texture2D), (void**)&t)) && t != NULL)
        {
            t->GetDesc(&td);
        }
        gi_release((IUnknown**)&t);
        gi_release((IUnknown**)&r);
        ID3D11Device* dev = NULL;
        ctx->GetDevice(&dev);
        ok = td.Width != 0 && dev != NULL && cl_ensure_mask(dev, td.Width, td.Height);
        gi_release((IUnknown**)&dev);
    }
    if (ok)
    {
        D3D11_DEPTH_STENCIL_DESC fd = {};
        dss->GetDesc(&fd);
        const int reversed = fd.DepthFunc == D3D11_COMPARISON_GREATER || fd.DepthFunc == D3D11_COMPARISON_GREATER_EQUAL;
        const float clearValue = reversed ? 0.0f : 1.0f;
        if (g_clMaskCleared != g_clMaskDsv || clearValue != g_clClearValue)
        {
            g_clMaskCleared = g_clMaskDsv;   // a new mask (or depth direction): cleared here once, after each combine from then on
            g_clClearValue = clearValue;
            ctx->ClearDepthStencilView(g_clMaskDsv, D3D11_CLEAR_DEPTH, g_clClearValue, 0);
        }
        InterlockedExchange(&g_clMaskDirty, 1);
        ctx->OMSetRenderTargets(0, NULL, g_clMaskDsv);
        ctx->OMSetDepthStencilState(g_clDss[reversed ? 1 : 0], 0);
        if (instanced)
        {
            reinterpret_cast<DrawIndexedInstancedFn>(fn)(ctx, count, instances, start, base, startInstance);
        }
        else
        {
            reinterpret_cast<DrawIndexedFn>(fn)(ctx, count, start, base);
        }
        InterlockedIncrement(&g_clMaskDraws);
        ctx->OMSetRenderTargets(8, rtv, dsv);
        ctx->OMSetDepthStencilState(dss, sref);
    }
    for (int i = 0; i < 8; ++i)
    {
        gi_release((IUnknown**)&rtv[i]);
    }
    gi_release((IUnknown**)&dsv);
    gi_release((IUnknown**)&dss);
}

static int cl_ensure_pass(ID3D11Device* dev)
{
    if (g_clPs != NULL)
    {
        return 1;
    }
    if (g_clTried || dev == NULL)
    {
        return 0;
    }
    g_clTried = 1;
    ID3DBlob* vb = NULL;
    ID3DBlob* pb = NULL;
    D3D_SHADER_MACRO mv[] = { { "CHAR_LIGHT_VS", "1" }, { NULL, NULL } };
    if (cs_compile(dev, "char_light_ps.hlsl", "vs_5_0", mv, &vb) && cs_compile(dev, "char_light_ps.hlsl", "ps_5_0", NULL, &pb))
    {
        dev->CreateVertexShader(vb->GetBufferPointer(), vb->GetBufferSize(), NULL, &g_clVs);
        g_inCreateMagenta = 1;
        g_origCreatePs(dev, pb->GetBufferPointer(), pb->GetBufferSize(), NULL, &g_clPs);
        g_inCreateMagenta = 0;
    }
    gi_release((IUnknown**)&vb);
    gi_release((IUnknown**)&pb);
    D3D11_BUFFER_DESC bd = {};
    bd.ByteWidth = 32;
    bd.Usage = D3D11_USAGE_DEFAULT;
    bd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    dev->CreateBuffer(&bd, NULL, &g_clCb);
    D3D11_BLEND_DESC bl = {};
    bl.RenderTarget[0].BlendEnable = TRUE;
    bl.RenderTarget[0].SrcBlend = D3D11_BLEND_ONE;
    bl.RenderTarget[0].DestBlend = D3D11_BLEND_ONE;
    bl.RenderTarget[0].BlendOp = D3D11_BLEND_OP_ADD;
    bl.RenderTarget[0].SrcBlendAlpha = D3D11_BLEND_ZERO;
    bl.RenderTarget[0].DestBlendAlpha = D3D11_BLEND_ONE;
    bl.RenderTarget[0].BlendOpAlpha = D3D11_BLEND_OP_ADD;
    bl.RenderTarget[0].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_RED | D3D11_COLOR_WRITE_ENABLE_GREEN | D3D11_COLOR_WRITE_ENABLE_BLUE;
    dev->CreateBlendState(&bl, &g_clAdd);
    D3D11_RASTERIZER_DESC rd = {};
    rd.FillMode = D3D11_FILL_SOLID;
    rd.CullMode = D3D11_CULL_NONE;
    rd.DepthClipEnable = TRUE;
    dev->CreateRasterizerState(&rd, &g_clRs);
    if (g_clVs == NULL || g_clPs == NULL || g_clCb == NULL || g_clAdd == NULL || g_clRs == NULL)
    {
        g_clFailed = 1;
        log_core("mgsvcs_core: character light: the pass failed to build (char_light_ps.hlsl)");
        return 0;
    }
    log_core("mgsvcs_core: character light: pass ready");
    return 1;
}

// A render target view of the diffuse light the combine reads (the game's, or the lighting add-on's with its GI): made once
// a resource; null when it can't be drawn into
static ID3D11RenderTargetView* cl_target_of(ID3D11Device* dev, ID3D11Resource* r)
{
    for (int i = 0; i < 8; ++i)
    {
        if (g_clRtvOf[i] == r && r != NULL) return g_clRtv[i];
    }
    ID3D11Texture2D* t = NULL;
    D3D11_TEXTURE2D_DESC td = {};
    if (r == NULL || FAILED(r->QueryInterface(__uuidof(ID3D11Texture2D), (void**)&t)) || t == NULL)
    {
        return NULL;
    }
    t->GetDesc(&td);
    t->Release();
    ID3D11RenderTargetView* v = NULL;
    DXGI_FORMAT f = DXGI_FORMAT_UNKNOWN;
    switch (td.Format)
    {
    case DXGI_FORMAT_R16G16B16A16_FLOAT:
    case DXGI_FORMAT_R16G16B16A16_TYPELESS: f = DXGI_FORMAT_R16G16B16A16_FLOAT; break;
    case DXGI_FORMAT_R11G11B10_FLOAT: f = DXGI_FORMAT_R11G11B10_FLOAT; break;   // am. 4: float light buffers of other kinds
    case DXGI_FORMAT_R32G32B32A32_FLOAT:
    case DXGI_FORMAT_R32G32B32A32_TYPELESS: f = DXGI_FORMAT_R32G32B32A32_FLOAT; break;
    default: break;
    }
    if ((td.BindFlags & D3D11_BIND_RENDER_TARGET) == 0 || f == DXGI_FORMAT_UNKNOWN)
    {
        return NULL;
    }
    D3D11_RENDER_TARGET_VIEW_DESC vd = {};
    vd.Format = f;
    vd.ViewDimension = D3D11_RTV_DIMENSION_TEXTURE2D;
    if (FAILED(dev->CreateRenderTargetView(r, &vd, &v)))
    {
        return NULL;
    }
    const int k = g_clRtvNext++ & 7;
    // the old pair is kept alive on purpose (another thread may still draw with it); a few views a session at most
    r->AddRef();
    g_clRtvOf[k] = r;
    g_clRtv[k] = v;
    return v;
}

// A texture's size (0 x 0 when not a 2D texture)
static void cl_size_of(ID3D11Resource* r, UINT* w, UINT* h)
{
    *w = *h = 0;
    ID3D11Texture2D* t = NULL;
    if (r != NULL && SUCCEEDED(r->QueryInterface(__uuidof(ID3D11Texture2D), (void**)&t)) && t != NULL)
    {
        D3D11_TEXTURE2D_DESC td = {};
        t->GetDesc(&td);
        t->Release();
        *w = td.Width;
        *h = td.Height;
    }
}

// The combine (eye_companion_combine, the main view, before its draw): the kicker into the diffuse light (t9) and its
// highlight into the specular light (t10) the combine reads
static void cl_apply(ID3D11DeviceContext* ctx)
{
    if (!g_clEnable)
    {
        return;
    }
    InterlockedIncrement(&g_clCombines);
    if (g_clFailed || g_clMaskSrv == NULL || g_clMaskDirty == 0)
    {
        return;   // no moving mesh drawn since the last combine: nothing to light
    }
    ID3D11ShaderResourceView* normals = NULL;
    ID3D11ShaderResourceView* specGb = NULL;
    AcquireSRWLockShared(&g_clLock);
    normals = g_clNormals;
    if (normals != NULL) normals->AddRef();
    specGb = g_clSpecGb;
    if (specGb != NULL) specGb->AddRef();
    ReleaseSRWLockShared(&g_clLock);
    ID3D11ShaderResourceView* lightSrv[2] = {};   // t9 diffuse, t10 specular
    ID3D11ShaderResourceView* depth = NULL;
    ctx->PSGetShaderResources(9, 2, lightSrv);
    ctx->PSGetShaderResources(11, 1, &depth);
    ID3D11Device* dev = NULL;
    ctx->GetDevice(&dev);
    ID3D11Resource* dr = NULL;
    ID3D11Resource* sr = NULL;
    if (lightSrv[0] != NULL) lightSrv[0]->GetResource(&dr);
    if (lightSrv[1] != NULL) lightSrv[1]->GetResource(&sr);
    ID3D11RenderTargetView* target[2] = {};
    UINT w = 0, h = 0;
    if (normals != NULL && depth != NULL && dr != NULL && dev != NULL && cl_ensure_pass(dev))
    {
        target[0] = cl_target_of(dev, dr);
        cl_size_of(dr, &w, &h);
        UINT sw = 0, shh = 0;
        cl_size_of(sr, &sw, &shh);
        if (sr != NULL && sw == w && shh == h)
        {
            target[1] = cl_target_of(dev, sr);   // null when it can't be drawn into: the highlight is dropped
        }
    }
    if (target[0] == NULL || w != g_clMaskW || h != g_clMaskH)
    {
        if (normals != NULL && dr != NULL)
        {
            InterlockedIncrement(&g_clNoTarget);
            // am. 4: why, once for each new kind (the first 40 s of two sessions had no usable target)
            ID3D11Texture2D* tt = NULL;
            D3D11_TEXTURE2D_DESC td = {};
            if (SUCCEEDED(dr->QueryInterface(__uuidof(ID3D11Texture2D), (void**)&tt)) && tt != NULL)
            {
                tt->GetDesc(&td);
                tt->Release();
            }
            static UINT lastFmt = 0xffffffff, lastW = 0, lastMaskW = 0, lastFlags = 0;
            if (td.Format != lastFmt || td.Width != lastW || g_clMaskW != lastMaskW || td.BindFlags != lastFlags)
            {
                lastFmt = td.Format;
                lastW = td.Width;
                lastMaskW = g_clMaskW;
                lastFlags = td.BindFlags;
                char line[200];
                _snprintf_s(line, sizeof(line), _TRUNCATE,
                    "mgsvcs_core: character light: no usable target at the combine: diffuse light %ux%u format %u bind 0x%x, "
                    "mask %ux%u, view %s", td.Width, td.Height, (unsigned)td.Format, td.BindFlags, g_clMaskW, g_clMaskH,
                    target[0] != NULL ? "made" : "not made");
                log_core(line);
            }
        }
    }
    else
    {
        const DWORD sunTick = (DWORD)g_clSunTick;
        const int sunOk = g_clSunCb != NULL && sunTick != 0 && GetTickCount() - sunTick < 2000;   // seen in the last 2 s
        const int specOk = target[1] != NULL && specGb != NULL;
        const float cb[8] = { g_clStrength, g_clWidth < 1.0f ? 1.0f : g_clWidth, g_clDebug ? 1.0f : 0.0f, 1.0f / (float)w,
            1.0f / (float)h, g_clClearValue, sunOk ? 1.0f : 0.0f, specOk ? 1.0f : 0.0f };
        ctx->UpdateSubresource(g_clCb, 0, NULL, cb, 0, 0);

        ID3D11RenderTargetView* oldRtv[8] = {};
        ID3D11DepthStencilView* oldDsv = NULL;
        ID3D11VertexShader* oldVs = NULL;
        ID3D11PixelShader* oldPs = NULL;
        ID3D11InputLayout* oldIl = NULL;
        D3D11_PRIMITIVE_TOPOLOGY oldTopo = D3D11_PRIMITIVE_TOPOLOGY_UNDEFINED;
        ID3D11ShaderResourceView* oldSrv[4] = {};
        ID3D11Buffer* oldCb[2] = {};   // b12, b13
        ID3D11BlendState* oldBs = NULL;
        FLOAT oldBf[4];
        UINT oldMask = 0;
        ID3D11DepthStencilState* oldDss = NULL;
        UINT oldRef = 0;
        ID3D11RasterizerState* oldRs = NULL;
        D3D11_VIEWPORT oldVp[D3D11_VIEWPORT_AND_SCISSORRECT_OBJECT_COUNT_PER_PIPELINE];
        UINT nvp = D3D11_VIEWPORT_AND_SCISSORRECT_OBJECT_COUNT_PER_PIPELINE;
        ctx->OMGetRenderTargets(8, oldRtv, &oldDsv);
        ctx->VSGetShader(&oldVs, NULL, NULL);
        ctx->PSGetShader(&oldPs, NULL, NULL);
        ctx->IAGetInputLayout(&oldIl);
        ctx->IAGetPrimitiveTopology(&oldTopo);
        ctx->PSGetShaderResources(0, 4, oldSrv);
        ctx->PSGetConstantBuffers(12, 2, oldCb);
        ctx->OMGetBlendState(&oldBs, oldBf, &oldMask);
        ctx->OMGetDepthStencilState(&oldDss, &oldRef);
        ctx->RSGetState(&oldRs);
        ctx->RSGetViewports(&nvp, oldVp);

        D3D11_VIEWPORT vp = {};
        vp.Width = (float)w;
        vp.Height = (float)h;
        vp.MaxDepth = 1.0f;
        // the light buffers leave the combine's inputs while they are our targets (put back below)
        ID3D11ShaderResourceView* nullSrv2[2] = {};
        ctx->PSSetShaderResources(9, 2, nullSrv2);
        ID3D11ShaderResourceView* srv[4] = { g_clMaskSrv, depth, normals, specOk ? specGb : NULL };
        ID3D11Buffer* cbs[2] = { sunOk ? g_clSunCb : g_clCb, g_clCb };   // b12 unread by the shader when the sun is not seen
        ctx->OMSetRenderTargets(2, target, NULL);
        ctx->VSSetShader(g_clVs, NULL, 0);
        g_origPSSet(ctx, g_clPs, NULL, 0);
        ctx->IASetInputLayout(NULL);
        ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        ctx->PSSetShaderResources(0, 4, srv);
        ctx->PSSetConstantBuffers(12, 2, cbs);
        ctx->OMSetBlendState(g_clAdd, NULL, 0xffffffff);
        ctx->OMSetDepthStencilState(NULL, 0);
        ctx->RSSetState(g_clRs);
        ctx->RSSetViewports(1, &vp);
        DrawFn rawDraw = reinterpret_cast<DrawFn>(find_vtable_orig(g_drawOrig, ctx));
        if (rawDraw != NULL)
        {
            rawDraw(ctx, 3, 0);
        }
        else
        {
            ctx->Draw(3, 0);
        }
        InterlockedIncrement(&g_clApplied);
        if (specOk)
        {
            InterlockedIncrement(&g_clSpecDrawn);
        }

        ID3D11ShaderResourceView* nullSrv4[4] = {};
        ctx->PSSetShaderResources(0, 4, nullSrv4);
        ctx->OMSetRenderTargets(8, oldRtv, oldDsv);
        ctx->PSSetShaderResources(9, 2, lightSrv);
        ctx->VSSetShader(oldVs, NULL, 0);
        g_origPSSet(ctx, oldPs, NULL, 0);
        ctx->IASetInputLayout(oldIl);
        ctx->IASetPrimitiveTopology(oldTopo);
        ctx->PSSetShaderResources(0, 4, oldSrv);
        ctx->PSSetConstantBuffers(12, 2, oldCb);
        ctx->OMSetBlendState(oldBs, oldBf, oldMask);
        ctx->OMSetDepthStencilState(oldDss, oldRef);
        ctx->RSSetState(oldRs);
        ctx->RSSetViewports(nvp, oldVp);
        for (int i = 0; i < 8; ++i)
        {
            gi_release((IUnknown**)&oldRtv[i]);
        }
        gi_release((IUnknown**)&oldDsv);
        gi_release((IUnknown**)&oldVs);
        gi_release((IUnknown**)&oldPs);
        gi_release((IUnknown**)&oldIl);
        for (int i = 0; i < 4; ++i)
        {
            gi_release((IUnknown**)&oldSrv[i]);
        }
        gi_release((IUnknown**)&oldCb[0]);
        gi_release((IUnknown**)&oldCb[1]);
        gi_release((IUnknown**)&oldBs);
        gi_release((IUnknown**)&oldDss);
        gi_release((IUnknown**)&oldRs);
    }
    gi_release((IUnknown**)&dr);
    gi_release((IUnknown**)&sr);
    gi_release((IUnknown**)&dev);
    gi_release((IUnknown**)&lightSrv[0]);
    gi_release((IUnknown**)&lightSrv[1]);
    gi_release((IUnknown**)&depth);
    gi_release((IUnknown**)&normals);
    gi_release((IUnknown**)&specGb);
}

// After the main view's combine draw (eye_companion_combine), on its context: the mask emptied for the next frame's velocity draws
static void cl_after_combine(ID3D11DeviceContext* ctx)
{
    if (g_clMaskDsv != NULL && g_clMaskCleared == g_clMaskDsv && InterlockedExchange(&g_clMaskDirty, 0) != 0)
    {
        ctx->ClearDepthStencilView(g_clMaskDsv, D3D11_CLEAR_DEPTH, g_clClearValue, 0);
    }
}

// companion_present: a new frame; every 10 s while on, what ran
static void cl_present(void)
{
    InterlockedIncrement(&g_clFrame);
    if (InterlockedExchange(&g_clVelThisFrame, 0) != 0)
    {
        InterlockedIncrement(&g_clVelFrame);   // the velocity pass ran this frame (not while paused)
    }
    static DWORD last = 0;
    const DWORD now = GetTickCount();
    if (g_clEnable && now - last >= 10000)
    {
        last = now;
        const DWORD sunTick = (DWORD)g_clSunTick;
        char line[420];
        _snprintf_s(line, sizeof(line), _TRUNCATE,
            "mgsvcs_core: character light (10 s): %ld mask draws, applied at %ld of %ld main-view combines (with the highlight "
            "%ld), %ld combines without a usable target, normals %s, sun copied %ld times (last %s); velocity draws %ld, new "
            "meshes %ld",
            (long)InterlockedExchange(&g_clMaskDraws, 0), (long)InterlockedExchange(&g_clApplied, 0),
            (long)InterlockedExchange(&g_clCombines, 0), (long)InterlockedExchange(&g_clSpecDrawn, 0),
            (long)InterlockedExchange(&g_clNoTarget, 0), g_clNormals != NULL ? "seen" : "not seen yet",
            (long)InterlockedExchange(&g_clSunCopies, 0),
            sunTick == 0 ? "never: the kicker's side is fixed" : (now - sunTick < 2000 ? "now" : "over 2 s ago: side fixed"),
            (long)InterlockedExchange(&g_clVelSeen, 0), (long)InterlockedExchange(&g_clKeysNew, 0));
        log_core(line);
    }
}
