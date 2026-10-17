// MGSV-CS hair (side project "Snake's hair", 2026-10-14). Included once in mgsvcs_core.cpp right after the DLAA globals
// (same translation unit: uses g_dlaaEnable, g_dlaaLive, g_lastDlaaEvalTick, g_meshDitherShift, t_lastPs*, log_core,
// g_origCreatePs, g_inCreateMagenta, and cs_compile, declared below, defined later in the core).
// Fox's hair G-buffer shader: fox3ddf_hair_ps d5e8cbe4ed6207cf (FINDINGS "G-buffer", analysis/materials.md "Hair").
//
// 1. Soft hair edges (ADR-0048). Fox throws a hair pixel away when alpha < g_tex_mesh.w * m_param.w, with g_tex_mesh = t15
//    (8x8, A = 64 in every texel) and m_param.w = 1: a hard cut at alpha 0.25, so strand tips are either fully there or gone.
//    For the hair draws only we bind our own 8x8 copy whose A holds a different threshold per pixel, spread round that cut and
//    moved every DLAA frame. DLAA averages the flicker into partly see-through tips (stochastic transparency). R keeps Fox's
//    fade pattern. Only while DLAA runs; with FXAA / SMAA, F6 or a DLAA stall, Fox's own texture stays bound.
// 2. Hair shading (ADR-0049): our copy of the hair shader (mgsvcs_shaders\d5e8cbe4ed6207cf-ps_replace.hlsl, Fox's math when
//    its settings are 0) is bound in place of Fox's (HookPSSetShader -> hair_bind_ps) with its settings at b12 around the draw.
//    Two switches: improved highlights (a second, shifted highlight) and a backlight glow (translucency raised when the eye
//    looks toward the light). Independent of DLAA.

static const uint64_t kHairFoxPsHash = 0xd5e8cbe4ed6207cfull;
#define HAIR_PS_SLOTS 4

static int cs_compile(ID3D11Device* device, const char* file, const char* target, const D3D_SHADER_MACRO* macros,
    ID3DBlob** blob);   // mgsvcs_core.cpp: mgsvcs_shaders\<file> through the shader cache

// ---- settings ([hair])
static int g_hairEnable = 0;          // arms the hooks (restart); archived 2026-10-17, so off by default
static int g_hairSoftEdges = 0;       // live: soft hair edges (needs DLAA); off by default, one layer at a time
static float g_hairSoftness = 1.0f;   // 0 = Fox's hard cut; 1 = thresholds spread evenly over 0 .. 2 x the cut
static float g_hairCut = 0.25f;       // the middle threshold; Fox's is 0.25. Lower keeps more thin strands (fuller hair)
static int g_hairLook = 0;            // live: improved highlights (our hair shader)
static int g_hairGlowOn = 0;          // live: backlight glow (our hair shader)
static float g_hairGain = 1.0f;       // primary highlight strength (1 = Fox's)
static float g_hairShiftR = 0.0f;     // primary shift along the normal (strand tilt)
static float g_hairShiftTRT = 0.15f;  // secondary shift, the other way
static float g_hairSecond = 0.35f;    // secondary strength
static float g_hairSecondExp = 0.25f; // secondary exponent as a fraction of the primary's (wider)
static float g_hairGlow = 0.8f;       // glow: translucency reached when looking straight into the light
static float g_hairGlowPow = 4.0f;    // glow sharpness (higher = only near the light's direction)
static int g_hairStrands = 0;         // live: strand hair test (mgsvcs_hairgroom.h): 0 off, 1 lines over the cards, 2 lines only
static int g_hairStrandEvery = 8;     // strand test: one strand in N drawn as a line
static int g_hairStrandDepth = 1;     // strand test: lines depth-tested against the frame
static int g_hairStrandUndercoat = 1; // lit strands: the game's hair cards stay drawn under them (coverage, the game's
                                      // light and shade at each root); 0 = strands only (the cards left out)

static ID3D11PixelShader* g_hairFoxPs[HAIR_PS_SLOTS] = { NULL, NULL, NULL, NULL };
static unsigned char g_hairRank[64];  // Fox's Bayer rank per texel (R = 4 * rank + 1), seen when g_tex_mesh is created
static int g_hairRankKnown = 0;
static ID3D11Texture2D* g_hairTex = NULL;
static ID3D11ShaderResourceView* g_hairSrv = NULL;
static volatile int g_hairFailed = 0;
static LONG g_hairFrame = 0;
static volatile LONG g_hairDraws = 0;  // hair draws that got our texture (log)
static ID3D11Device* g_hairDev = NULL; // the device Fox made its hair shader on (lives as long as the game)
static ID3D11PixelShader* g_hairOurPs = NULL;
static volatile int g_hairShadeFailed = 0;
static ID3D11Buffer* g_hairCb = NULL;
static float g_hairCbVals[8] = { -1.0f, 0, 0, 0, 0, 0, 0, 0 };
static SRWLOCK g_hairLock = SRWLOCK_INIT;
static volatile LONG g_hairShadeDraws = 0;
static volatile LONG g_hairSeen = 0;   // draws with Fox's hair shader bound (whatever the switches)
static volatile LONG g_hairLogTick = 0;

static int hair_armed(void)
{
    return g_hairEnable;
}

static void hair_ini_line(const char* line, const char* val)
{
    float f = (float)atof(val);
    int i = atoi(val);
    if (strstr(line, "soft_edges")) g_hairSoftEdges = i != 0;
    else if (strstr(line, "enable")) g_hairEnable = i != 0;
    else if (strstr(line, "softness")) g_hairSoftness = f;
    else if (strstr(line, "cut")) g_hairCut = f;
    else if (strstr(line, "strand_lines_every")) g_hairStrandEvery = i < 1 ? 1 : i;
    else if (strstr(line, "strand_depth")) g_hairStrandDepth = i != 0;
    else if (strstr(line, "strand_undercoat")) g_hairStrandUndercoat = i != 0;
    else if (strstr(line, "strands")) g_hairStrands = i < 0 ? 0 : (i > 3 ? 3 : i);
    else if (strstr(line, "highlights")) g_hairLook = i != 0;
    else if (strstr(line, "glow_on")) g_hairGlowOn = i != 0;
    else if (strstr(line, "glow_sharpness")) g_hairGlowPow = f;
    else if (strstr(line, "glow")) g_hairGlow = f;
    else if (strstr(line, "highlight_strength")) g_hairGain = f;
    else if (strstr(line, "primary_shift")) g_hairShiftR = f;
    else if (strstr(line, "second_shift")) g_hairShiftTRT = f;
    else if (strstr(line, "second_width")) g_hairSecondExp = f;
    else if (strstr(line, "second")) g_hairSecond = f;
}

static int hair_shading_live(void)
{
    return (g_hairLook || g_hairGlowOn) && g_hairOurPs != NULL && g_hairCb != NULL;
}

static ID3D11Buffer* hair_settings_cb(ID3D11Device* dev);

// Our copy of the hair shader, built once on the device Fox made its own on (load time).
static void hair_build_ps(ID3D11Device* dev)
{
    ID3DBlob* blob = NULL;
    if (g_hairOurPs != NULL || g_hairShadeFailed || dev == NULL || g_origCreatePs == NULL)
    {
        return;
    }
    g_inCreateMagenta = 1;   // our own creation: the create hook leaves it alone
    if (!cs_compile(dev, "d5e8cbe4ed6207cf-ps_replace.hlsl", "ps_5_0", NULL, &blob) ||
        FAILED(g_origCreatePs(dev, blob->GetBufferPointer(), blob->GetBufferSize(), NULL, &g_hairOurPs)))
    {
        g_hairOurPs = NULL;
        g_hairShadeFailed = 1;
        log_core("mgsvcs_core: hair shading off (our hair shader did not build; Fox's stays)");
    }
    else
    {
        log_core("mgsvcs_core: hair shading compiled (our copy of fox3ddf_hair_ps)");
    }
    if (blob != NULL)
    {
        blob->Release();
    }
    g_inCreateMagenta = 0;
    ID3D11Buffer* cb = hair_settings_cb(dev);
    if (cb != NULL)
    {
        cb->Release();
    }
}

// Fox may create the same shader more than once: keep each object.
static void hair_strands_on_create_ps(ID3D11PixelShader* ps, uint64_t hash);   // mgsvcs_hairgroom.h: sun / combine
static void hair_menu_section(void);   // mgsvcs_hairgroom.h: the developer tools' archived hair section

static void hair_on_create_ps(ID3D11Device* dev, ID3D11PixelShader* ps, uint64_t hash)
{
    if (hair_armed() && ps != NULL)
    {
        hair_strands_on_create_ps(ps, hash);   // strand hair (lit): Fox's sun and lighting combine shaders
    }
    if (!hair_armed() || ps == NULL || hash != kHairFoxPsHash)
    {
        return;
    }
    for (int i = 0; i < HAIR_PS_SLOTS; ++i)
    {
        if (g_hairFoxPs[i] == ps)
        {
            return;
        }
        if (g_hairFoxPs[i] == NULL)
        {
            ps->AddRef();
            g_hairFoxPs[i] = ps;
            log_core("mgsvcs_core: hair captured fox3ddf_hair_ps d5e8cbe4ed6207cf");
            if (g_hairDev == NULL)
            {
                g_hairDev = dev;
            }
            hair_build_ps(dev);
            return;
        }
    }
}

// HookCreateTexture2D found Fox's g_tex_mesh: remember its rank layout so the hair copy's fade pattern matches the body's.
static void hair_note_mesh_ranks(const unsigned char* ranks)
{
    memcpy(g_hairRank, ranks, sizeof(g_hairRank));
    g_hairRankKnown = 1;
}

static int hair_is_fox_ps(ID3D11PixelShader* ps)
{
    if (ps == NULL)
    {
        return 0;
    }
    for (int i = 0; i < HAIR_PS_SLOTS; ++i)
    {
        if (g_hairFoxPs[i] == ps)
        {
            return 1;
        }
    }
    return 0;
}

// HookPSSetShader: our hair shader in place of Fox's while hair shading is on (NULL = bind what Fox asked for).
static ID3D11PixelShader* hair_bind_ps(ID3D11PixelShader* shader)
{
    return (hair_shading_live() && hair_is_fox_ps(shader)) ? g_hairOurPs : NULL;
}

// The settings our hair shader reads at b12 (cMgsvcsHair), rebuilt when a value changes (same scheme as the lamps' b12).
static ID3D11Buffer* hair_settings_cb(ID3D11Device* dev)
{
    float v[8];
    ID3D11Buffer* out;
    v[0] = g_hairLook ? 1.0f : 0.0f;
    v[1] = g_hairShiftR;
    v[2] = g_hairShiftTRT;
    v[3] = g_hairSecond;
    v[4] = g_hairSecondExp;
    v[5] = g_hairGlowOn ? g_hairGlow : 0.0f;
    v[6] = g_hairGlowPow;
    v[7] = g_hairGain;
    AcquireSRWLockExclusive(&g_hairLock);
    if (dev != NULL && (g_hairCb == NULL || memcmp(v, g_hairCbVals, sizeof(v)) != 0))
    {
        D3D11_BUFFER_DESC bd = {};
        D3D11_SUBRESOURCE_DATA init = {};
        ID3D11Buffer* nb = NULL;
        bd.ByteWidth = sizeof(v);
        bd.Usage = D3D11_USAGE_IMMUTABLE;
        bd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
        init.pSysMem = v;
        if (SUCCEEDED(dev->CreateBuffer(&bd, &init, &nb)))
        {
            if (g_hairCb != NULL)
            {
                g_hairCb->Release();
            }
            g_hairCb = nb;
            memcpy(g_hairCbVals, v, sizeof(v));
        }
    }
    out = g_hairCb;
    if (out != NULL)
    {
        out->AddRef();
    }
    ReleaseSRWLockExclusive(&g_hairLock);
    return out;
}

// Our 8x8 texels (B G R A). G = 0 on purpose: HookCreateTexture2D recognises Fox's texture by G = B = 1, A = 64, and with
// softness 0 ours would otherwise match it. The hair shader reads only R and A.
static void hair_texels(unsigned char* texels, LONG foxShift, LONG step)
{
    float soft = g_hairSoftness < 0.0f ? 0.0f : (g_hairSoftness > 1.0f ? 1.0f : g_hairSoftness);
    float cut = g_hairCut < 0.02f ? 0.02f : (g_hairCut > 0.5f ? 0.5f : g_hairCut);
    for (int i = 0; i < 64; ++i)
    {
        int rank = g_hairRank[i];
        // threshold rank: Fox's ordered pattern moved by 39 a frame (odd, so each pixel visits all 64 in turn; 39 / 64 is
        // close to the golden ratio, so consecutive frames land far apart: the P.T. port's step)
        int a = (rank + step) & 63;
        float t = cut + cut * soft * (((float)a + 0.5f) / 32.0f - 1.0f);
        int A = (int)(t * 255.0f + 0.5f);
        texels[i * 4 + 0] = 1;
        texels[i * 4 + 1] = 0;
        texels[i * 4 + 2] = (unsigned char)(((rank + foxShift) & 63) * 4 + 1);
        texels[i * 4 + 3] = (unsigned char)(A < 1 ? 1 : (A > 255 ? 255 : A));   // >= 1: alpha 0 is always cut
    }
}

static void hair_create(ID3D11DeviceContext* imm)
{
    ID3D11Device* dev = NULL;
    unsigned char texels[8 * 8 * 4];
    if (!g_hairRankKnown)
    {
        // Fox's texture was not seen at creation: its ranks as dumped from the River Africa capture (EID 1568 t15,
        // analysis/frames/rdc_small_texture_water_River_africa_1568_t15.txt; a Bayer matrix moved by 2 rows, 6 columns)
        static const unsigned char kFoxRank[64] = {
             7, 39, 15, 47,  5, 37, 13, 45,  55, 23, 63, 31, 53, 21, 61, 29,  11, 43,  3, 35,  9, 41,  1, 33,
            59, 27, 51, 19, 57, 25, 49, 17,   4, 36, 12, 44,  6, 38, 14, 46,  52, 20, 60, 28, 54, 22, 62, 30,
             8, 40,  0, 32, 10, 42,  2, 34,  56, 24, 48, 16, 58, 26, 50, 18 };
        memcpy(g_hairRank, kFoxRank, sizeof(g_hairRank));
        log_core("mgsvcs_core: hair: Fox's g_tex_mesh was not seen at creation; using its ranks from the capture");
    }
    hair_texels(texels, 0, 0);
    imm->GetDevice(&dev);
    if (dev == NULL)
    {
        g_hairFailed = 1;
        return;
    }
    D3D11_TEXTURE2D_DESC d = {};
    d.Width = 8;
    d.Height = 8;
    d.MipLevels = 1;
    d.ArraySize = 1;
    d.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    d.SampleDesc.Count = 1;
    d.Usage = D3D11_USAGE_DEFAULT;
    d.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    D3D11_SUBRESOURCE_DATA init = { texels, 8 * 4, 0 };
    if (FAILED(dev->CreateTexture2D(&d, &init, &g_hairTex)) || g_hairTex == NULL ||
        FAILED(dev->CreateShaderResourceView(g_hairTex, NULL, &g_hairSrv)) || g_hairSrv == NULL)
    {
        g_hairFailed = 1;
        log_core("mgsvcs_core: hair: texture create failed; soft hair edges off");
    }
    else
    {
        log_core("mgsvcs_core: hair: soft edges texture ready");
    }
    dev->Release();
}

// dlaa_run, after DLAA evaluated a frame (immediate context): the next frame's hair thresholds.
static void hair_after_dlaa(ID3D11DeviceContext* imm)
{
    if (!g_hairSoftEdges || g_hairFailed || g_hairFoxPs[0] == NULL)
    {
        return;
    }
    if (g_hairTex == NULL)
    {
        hair_create(imm);
        if (g_hairTex == NULL)
        {
            return;
        }
    }
    unsigned char texels[8 * 8 * 4];
    hair_texels(texels, g_meshDitherShift, (LONG)((++g_hairFrame * 39) & 63));
    imm->UpdateSubresource(g_hairTex, 0, NULL, texels, 8 * 4, 0);
    if (g_hairFrame == 1 || g_hairFrame % 3600 == 0)
    {
        char line[160];
        sprintf_s(line, sizeof(line), "mgsvcs_core: hair: soft edges frames=%ld hair draws=%ld softness=%.2f cut=%.2f; "
            "shaded draws=%ld", (long)g_hairFrame, (long)g_hairDraws, g_hairSoftness, g_hairCut, (long)g_hairShadeDraws);
        log_core(line);
    }
}

// Around one of Fox's draws while its hair shader is the one bound (t_lastPs is what Fox asked for, even when our copy is
// the one on the GPU): soft edges -> t15 = our texture (DLAA running); hair shading -> b12 = our settings. Fox's bindings
// are put back after the draw.
struct HairEdgeScope
{
    ID3D11DeviceContext* ctx;
    ID3D11ShaderResourceView* old;
    ID3D11DeviceContext* cbCtx;
    ID3D11Buffer* oldCb;
    ID3D11Buffer* ourCb;

    explicit HairEdgeScope(ID3D11DeviceContext* c) : ctx(NULL), old(NULL), cbCtx(NULL), oldCb(NULL), ourCb(NULL)
    {
        if (t_lastPsCtx != c || !hair_is_fox_ps(t_lastPs))
        {
            return;
        }
        InterlockedIncrement(&g_hairSeen);
        const LONG now = (LONG)GetTickCount();
        const LONG last = g_hairLogTick;
        if (now - last > 10000 && InterlockedCompareExchange(&g_hairLogTick, now, last) == last)
        {
            // every 10 s while hair is drawn: proof of what reached the hair draws (counts since start)
            char line[200];
            sprintf_s(line, sizeof(line), "mgsvcs_core: hair: draws seen=%ld soft-edge=%ld shaded=%ld | switches: soft edges %d "
                "(DLAA live %d) highlights %d glow %d gain %.2f second %.2f glow %.2f", (long)g_hairSeen, (long)g_hairDraws,
                (long)g_hairShadeDraws, g_hairSoftEdges, (int)g_dlaaLive, g_hairLook, g_hairGlowOn, g_hairGain, g_hairSecond,
                g_hairGlow);
            log_core(line);
        }
        if (g_hairSoftEdges && g_hairSrv != NULL && g_dlaaLive && GetTickCount() - g_lastDlaaEvalTick <= 300)
        {
            c->PSGetShaderResources(15, 1, &old);
            c->PSSetShaderResources(15, 1, &g_hairSrv);
            ctx = c;
            InterlockedIncrement(&g_hairDraws);
        }
        if (hair_shading_live())
        {
            ourCb = hair_settings_cb(g_hairDev);
            if (ourCb != NULL)
            {
                c->PSGetConstantBuffers(12, 1, &oldCb);
                c->PSSetConstantBuffers(12, 1, &ourCb);
                cbCtx = c;
                InterlockedIncrement(&g_hairShadeDraws);
            }
        }
    }

    ~HairEdgeScope()
    {
        if (ctx != NULL)
        {
            ctx->PSSetShaderResources(15, 1, &old);
        }
        if (old != NULL)
        {
            old->Release();
        }
        if (cbCtx != NULL)
        {
            cbCtx->PSSetConstantBuffers(12, 1, &oldCb);
        }
        if (oldCb != NULL)
        {
            oldCb->Release();
        }
        if (ourCb != NULL)
        {
            ourCb->Release();
        }
    }
};
