// MGSV-CS cutscene lens test (ADR-0050, analysis/dof_recon.md section 8). Included once in mgsvcs_core.cpp right after
// g_origCreateVs (same translation unit: uses t_lastPs*, t_lastVs*, log_core, g_origCreatePs, g_origCreateVs,
// g_inCreateMagenta and cs_compile).
//
// Cutscenes draw their depth of field with a sprite-scatter bokeh chain (DOF_Scatter*) that gameplay never runs. Two
// switches, both off by default, each swap one of its shaders for our copy (Fox's math when its b12 setting is 0):
//   1. Bright bokeh: DOF_ScatterBakeFirst_ps 971f77fd83bf5c66. Fox's ColorDecode expands a texel back to the combine's HDR
//      luminance (scene alpha) up to a cap that ships at 0; ours raises the cap to [cutscene_lens] hdr_cap.
//   2. Oval bokeh: DOF_ScatterSprite_vs 786feb31ca8af0d0. Each bokeh quad is [cutscene_lens] squeeze times taller (energy
//      kept), so the round aperture texture stretches into an anamorphic oval.
// Ours are bound in place of Fox's at bind time (HookPSSetShader / HookVSSetShader; t_lastPs / t_lastVs stay Fox's) and
// get b12 around the draw (DofScope); Fox's b12 is put back afterwards.

static const uint64_t kDofBakePsHash = 0x971f77fd83bf5c66ull;
static const uint64_t kDofSpriteVsHash = 0x786feb31ca8af0d0ull;
#define DOF_SLOTS 4

static int cs_compile(ID3D11Device* device, const char* file, const char* target, const D3D_SHADER_MACRO* macros,
    ID3DBlob** blob);   // mgsvcs_core.cpp: mgsvcs_shaders\<file> through the shader cache

// ---- settings ([cutscene_lens])
static int g_dofEnable = 1;           // arms the hooks (restart)
static int g_dofHdr = 0;              // live: bright bokeh (off by default, one layer at a time)
static float g_dofCap = 8.0f;         // bright bokeh: highest luminance a texel is expanded to (x white); Fox ships 0
static int g_dofOval = 0;             // live: oval (anamorphic) bokeh
static float g_dofSqueeze = 1.6f;     // oval bokeh: height / width of a disc

static ID3D11PixelShader* g_dofFoxPs[DOF_SLOTS] = { NULL, NULL, NULL, NULL };
static ID3D11VertexShader* g_dofFoxVs[DOF_SLOTS] = { NULL, NULL, NULL, NULL };
static ID3D11PixelShader* g_dofOurPs = NULL;
static ID3D11VertexShader* g_dofOurVs = NULL;
static volatile int g_dofPsFailed = 0;
static volatile int g_dofVsFailed = 0;
static ID3D11Device* g_dofDev = NULL;
static ID3D11Buffer* g_dofCb = NULL;
static float g_dofCbVals[4] = { -1.0f, 0, 0, 0 };
static SRWLOCK g_dofLock = SRWLOCK_INIT;
static volatile LONG g_dofBakeDraws = 0;     // bake draws that ran our copy (log)
static volatile LONG g_dofSpriteDraws = 0;   // sprite draws that ran our copy (log)
static volatile LONG g_dofSeen = 0;          // draws of either Fox shader, whatever the switches
static volatile LONG g_dofLogTick = 0;

static int dof_armed(void)
{
    return g_dofEnable;
}

static void dof_ini_line(const char* line, const char* val)
{
    float f = (float)atof(val);
    int i = atoi(val);
    if (strstr(line, "enable")) g_dofEnable = i != 0;
    else if (strstr(line, "hdr_bokeh")) g_dofHdr = i != 0;
    else if (strstr(line, "hdr_cap")) g_dofCap = f < 1.0f ? 1.0f : (f > 32.0f ? 32.0f : f);
    else if (strstr(line, "anamorphic")) g_dofOval = i != 0;
    else if (strstr(line, "squeeze")) g_dofSqueeze = f < 1.0f ? 1.0f : (f > 3.0f ? 3.0f : f);
}

static int dof_hdr_live(void)
{
    return g_dofHdr && g_dofOurPs != NULL;
}

static int dof_oval_live(void)
{
    return g_dofOval && g_dofOurVs != NULL;
}

// One shader of ours, built once on the device Fox made its own on (load time).
static void dof_build(ID3D11Device* dev, int vertex)
{
    ID3DBlob* blob = NULL;
    if (dev == NULL || (vertex ? (g_dofOurVs != NULL || g_dofVsFailed || g_origCreateVs == NULL) :
        (g_dofOurPs != NULL || g_dofPsFailed || g_origCreatePs == NULL)))
    {
        return;
    }
    int ok;
    if (vertex)
    {
        ok = cs_compile(dev, "786feb31ca8af0d0-vs_replace.hlsl", "vs_5_0", NULL, &blob) &&
            SUCCEEDED(g_origCreateVs(dev, blob->GetBufferPointer(), blob->GetBufferSize(), NULL, &g_dofOurVs));
    }
    else
    {
        g_inCreateMagenta = 1;   // our own creation: the PS create hook leaves it alone
        ok = cs_compile(dev, "971f77fd83bf5c66-ps_replace.hlsl", "ps_5_0", NULL, &blob) &&
            SUCCEEDED(g_origCreatePs(dev, blob->GetBufferPointer(), blob->GetBufferSize(), NULL, &g_dofOurPs));
        g_inCreateMagenta = 0;
    }
    if (!ok)
    {
        if (vertex)
        {
            g_dofOurVs = NULL;
            g_dofVsFailed = 1;
        }
        else
        {
            g_dofOurPs = NULL;
            g_dofPsFailed = 1;
        }
    }
    log_core(!ok ? (vertex ? "mgsvcs_core: cutscene lens: oval bokeh off (our sprite VS did not build; Fox's stays)" :
                             "mgsvcs_core: cutscene lens: bright bokeh off (our bake PS did not build; Fox's stays)") :
                   (vertex ? "mgsvcs_core: cutscene lens: our DOF_ScatterSprite_vs compiled" :
                             "mgsvcs_core: cutscene lens: our DOF_ScatterBakeFirst_ps compiled"));
    if (blob != NULL)
    {
        blob->Release();
    }
}

// Fox may create the same shader more than once: keep each object.
template <typename T>
static int dof_keep(T* list[DOF_SLOTS], T* shader)
{
    for (int i = 0; i < DOF_SLOTS; ++i)
    {
        if (list[i] == shader)
        {
            return 0;
        }
        if (list[i] == NULL)
        {
            shader->AddRef();
            list[i] = shader;
            return 1;
        }
    }
    return 0;
}

static void dof_on_create_ps(ID3D11Device* dev, ID3D11PixelShader* ps, uint64_t hash)
{
    if (!dof_armed() || ps == NULL || hash != kDofBakePsHash || !dof_keep(g_dofFoxPs, ps))
    {
        return;
    }
    log_core("mgsvcs_core: cutscene lens captured DOF_ScatterBakeFirst_ps 971f77fd83bf5c66");
    if (g_dofDev == NULL)
    {
        g_dofDev = dev;
    }
    dof_build(dev, 0);
}

static void dof_on_create_vs(ID3D11Device* dev, ID3D11VertexShader* vs, const void* bytes, SIZE_T size)
{
    if (!dof_armed() || vs == NULL || bytes == NULL || size == 0 || fnv1a64(bytes, (size_t)size) != kDofSpriteVsHash ||
        !dof_keep(g_dofFoxVs, vs))
    {
        return;
    }
    log_core("mgsvcs_core: cutscene lens captured DOF_ScatterSprite_vs 786feb31ca8af0d0");
    if (g_dofDev == NULL)
    {
        g_dofDev = dev;
    }
    dof_build(dev, 1);
}

template <typename T>
static int dof_is(T* const list[DOF_SLOTS], T* shader)
{
    if (shader == NULL)
    {
        return 0;
    }
    for (int i = 0; i < DOF_SLOTS; ++i)
    {
        if (list[i] == shader)
        {
            return 1;
        }
    }
    return 0;
}

// HookPSSetShader / HookVSSetShader: ours in place of Fox's while its switch is on (NULL = bind what Fox asked for).
static ID3D11PixelShader* dof_bind_ps(ID3D11PixelShader* shader)
{
    return (dof_hdr_live() && dof_is(g_dofFoxPs, shader)) ? g_dofOurPs : NULL;
}

static ID3D11VertexShader* dof_bind_vs(ID3D11VertexShader* shader)
{
    return (dof_oval_live() && dof_is(g_dofFoxVs, shader)) ? g_dofOurVs : NULL;
}

// The settings our two shaders read at b12 (cMgsvcsDof), rebuilt when a value changes.
static ID3D11Buffer* dof_settings_cb(void)
{
    float v[4];
    ID3D11Buffer* out;
    v[0] = g_dofOval ? g_dofSqueeze : 0.0f;
    v[1] = g_dofHdr ? g_dofCap : 0.0f;
    v[2] = 0.0f;
    v[3] = 0.0f;
    AcquireSRWLockExclusive(&g_dofLock);
    if (g_dofDev != NULL && (g_dofCb == NULL || memcmp(v, g_dofCbVals, sizeof(v)) != 0))
    {
        D3D11_BUFFER_DESC bd = {};
        D3D11_SUBRESOURCE_DATA init = {};
        ID3D11Buffer* nb = NULL;
        bd.ByteWidth = sizeof(v);
        bd.Usage = D3D11_USAGE_IMMUTABLE;
        bd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
        init.pSysMem = v;
        if (SUCCEEDED(g_dofDev->CreateBuffer(&bd, &init, &nb)))
        {
            if (g_dofCb != NULL)
            {
                g_dofCb->Release();
            }
            g_dofCb = nb;
            memcpy(g_dofCbVals, v, sizeof(v));
        }
    }
    out = g_dofCb;
    if (out != NULL)
    {
        out->AddRef();
    }
    ReleaseSRWLockExclusive(&g_dofLock);
    return out;
}

// Around one of Fox's draws while its bake PS or sprite VS is the one bound (t_lastPs / t_lastVs are what Fox asked for,
// even when our copy is the one on the GPU): b12 = our settings for the stage that runs our copy, Fox's put back after.
struct DofScope
{
    ID3D11DeviceContext* psCtx;
    ID3D11DeviceContext* vsCtx;
    ID3D11Buffer* oldPs;
    ID3D11Buffer* oldVs;
    ID3D11Buffer* ours;

    explicit DofScope(ID3D11DeviceContext* c) : psCtx(NULL), vsCtx(NULL), oldPs(NULL), oldVs(NULL), ours(NULL)
    {
        const int bake = t_lastPsCtx == c && dof_is(g_dofFoxPs, t_lastPs);
        const int sprite = t_lastVsCtx == c && dof_is(g_dofFoxVs, t_lastVs);
        if (!bake && !sprite)
        {
            return;
        }
        InterlockedIncrement(&g_dofSeen);
        const LONG now = (LONG)GetTickCount();
        const LONG last = g_dofLogTick;
        if (now - last > 10000 && InterlockedCompareExchange(&g_dofLogTick, now, last) == last)
        {
            // every 10 s while a cutscene draws its DOF: proof of what reached those draws (counts since start)
            char line[200];
            _snprintf_s(line, sizeof(line), _TRUNCATE, "mgsvcs_core: cutscene lens: DOF draws seen=%ld bright=%ld oval=%ld | "
                "switches: bright bokeh %d (cap %.1f) oval bokeh %d (squeeze %.2f)", (long)g_dofSeen, (long)g_dofBakeDraws,
                (long)g_dofSpriteDraws, g_dofHdr, g_dofCap, g_dofOval, g_dofSqueeze);
            log_core(line);
        }
        const int psOurs = bake && dof_hdr_live();
        const int vsOurs = sprite && dof_oval_live();
        if (!psOurs && !vsOurs)
        {
            return;
        }
        ours = dof_settings_cb();
        if (ours == NULL)
        {
            return;
        }
        if (psOurs)
        {
            c->PSGetConstantBuffers(12, 1, &oldPs);
            c->PSSetConstantBuffers(12, 1, &ours);
            psCtx = c;
            InterlockedIncrement(&g_dofBakeDraws);
        }
        if (vsOurs)
        {
            c->VSGetConstantBuffers(12, 1, &oldVs);
            c->VSSetConstantBuffers(12, 1, &ours);
            vsCtx = c;
            InterlockedIncrement(&g_dofSpriteDraws);
        }
    }

    ~DofScope()
    {
        if (psCtx != NULL)
        {
            psCtx->PSSetConstantBuffers(12, 1, &oldPs);
        }
        if (vsCtx != NULL)
        {
            vsCtx->VSSetConstantBuffers(12, 1, &oldVs);
        }
        if (oldPs != NULL)
        {
            oldPs->Release();
        }
        if (oldVs != NULL)
        {
            oldVs->Release();
        }
        if (ours != NULL)
        {
            ours->Release();
        }
    }
};
