// The game's far mountain backdrop and our eye adaptation (Lighting v1, ADR-0044; 2026-10-21). Included by mgsvcs_core.cpp
// after mgsvcs_clouds.h.
//
// What it is (recon: analysis/frames/rdc_sky_phase2a_field_exhigh.txt EID 13771, disassembly analysis/raw/
// asm_phase2a_field_exhigh_13771.txt): after the sky layers Fox draws a 64-triangle cylinder ~3.7 km around the camera with a
// 1024 x 128 mountain panorama, depth test GreaterEqual (the far test), with the generic Prim_Poly_LitDP1_NS_VF_ps
// (efc6e22534d65822): its texture decoded from sRGB, Fox's fog volume over it, encoded to sRGB again, premultiplied by alpha
// (blend src ONE, dst INV_SRC_ALPHA).
// Why: our combine darkens the land by the eye adaptation factor (g_expK; at night its night limit: x0.61 in snapshot
// 20261021_130259) and the sky dome takes the same factor ([lighting] sky_curve), but this draw never did, so at night the far
// ridge kept the game's brightness above a land 0.6x darker (human, freeze card re-test: "the mountain still looks off"; the
// snapshot: ridge 20 / 27 / 33 in both halves, the hills in front 9 / 14 / 17 ours vs 18 / 25 / 26 the game's).
// Fix ([lighting] backdrop_exposure): the same factor on its colour through the blend: src x the blend factor (its output is
// premultiplied), the factor taken to sRGB-encoded space at a typical night level of the ridge (encoded 0.15; exact there, a
// few per cent off elsewhere). Only while the sky dome takes the factor too (our sky copy drew this frame with sky_curve).
// Re-test 2026-10-21 13:36 (snapshot 20261021_133616, human: "improved, but at night it should be even darker"): our far land
// (0.8-2 km) came out 0.23x the game's per unit of light; the eye adaptation is 0.6 of that, the rest is the sunbeams' haze
// (Fog: SUNBEAMS), which dims what lies behind it by lerp(1, exp(-0.0008 / m x z), 0.5) in our combine: x0.69 at 1.2 km, x0.52
// at the backdrop's ~4 km. By day the sunbeams add that light back (the 06:54 pair: far land 0.95x the game's), at night they do
// not. So the factor is also x that dimming, weighted by the night (1 - Fox's day factor): x0.31 at night, where the game's
// ridge is about as bright as the land just below it (0.0081 / 0.0085 linear) and ours then too (0.0025 / 0.0028).

static ID3D11PixelShader* g_backdropPs[4] = {};
static LONG g_backdropPsN = 0;
static SRWLOCK g_backdropLock = SRWLOCK_INIT;
static ID3D11BlendState* g_backdropFoxBs[4] = {};   // Fox's blend states seen at the draw (AddRef'd) ...
static ID3D11BlendState* g_backdropOurBs[4] = {};   // ... and ours for each (NULL = not one we can change)
static int g_backdropBsN = 0;
static LONG g_backdropLogged = 0;
static DWORD g_backdropTick = 0;     // last time the factor was applied (menu)
static float g_backdropK = 1.0f;     // the land's factor then (menu)

// CreatePixelShader hook: Fox's backdrop shader, by its bytecode hash
static void backdrop_on_create_ps(ID3D11PixelShader* ps, uint64_t hash)
{
    if (ps == NULL || hash != 0xefc6e22534d65822ull)
    {
        return;
    }
    AcquireSRWLockExclusive(&g_backdropLock);
    if (g_backdropPsN < 4)
    {
        ps->AddRef();
        g_backdropPs[g_backdropPsN++] = ps;
    }
    ReleaseSRWLockExclusive(&g_backdropLock);
    log_core("mgsvcs_core: far backdrop: Fox's shader captured (Prim_Poly_LitDP1_NS_VF, efc6e22534d65822)");
}

static float backdrop_srgb_dec(float e)
{
    return e <= 0.04045f ? e / 12.92f : powf((e + 0.055f) / 1.055f, 2.4f);
}

static float backdrop_srgb_enc(float l)
{
    return l <= 0.0031308f ? l * 12.92f : 1.055f * powf(l, 1.0f / 2.4f) - 0.055f;
}

// Our blend state for Fox's: its own with the colour source x the blend factor (cached per Fox state; NULL when its colour
// source is not ONE, i.e. not the premultiplied output this was written for)
static ID3D11BlendState* backdrop_blend_for(ID3D11DeviceContext* ctx, ID3D11BlendState* fox)
{
    ID3D11BlendState* ours = NULL;
    AcquireSRWLockExclusive(&g_backdropLock);
    for (int i = 0; i < g_backdropBsN; ++i)
    {
        if (g_backdropFoxBs[i] == fox)
        {
            ours = g_backdropOurBs[i];
            ReleaseSRWLockExclusive(&g_backdropLock);
            return ours;
        }
    }
    D3D11_BLEND_DESC d = {};
    fox->GetDesc(&d);
    if (d.RenderTarget[0].BlendEnable && d.RenderTarget[0].SrcBlend == D3D11_BLEND_ONE)
    {
        d.RenderTarget[0].SrcBlend = D3D11_BLEND_BLEND_FACTOR;
        ID3D11Device* dev = NULL;
        ctx->GetDevice(&dev);
        if (dev != NULL)
        {
            if (FAILED(dev->CreateBlendState(&d, &ours)))
            {
                ours = NULL;
            }
            dev->Release();
        }
    }
    if (g_backdropBsN < 4)
    {
        fox->AddRef();
        g_backdropFoxBs[g_backdropBsN] = fox;
        g_backdropOurBs[g_backdropBsN] = ours;
        ++g_backdropBsN;
    }
    ReleaseSRWLockExclusive(&g_backdropLock);
    return ours;
}

// Draw hooks (Draw / DrawIndexed), before Fox's draw. 1 = issued here with the factor.
static int backdrop_draw(ID3D11DeviceContext* ctx, CsDrawFn issue, void* fn, UINT a, UINT b, INT c)
{
    if (!g_backdropExposure || g_backdropPsN == 0 || fn == NULL || t_lastPsCtx != ctx || t_lastPs == NULL)
    {
        return 0;
    }
    // this frame's combine and our sky copy both ran (the sky dome takes the land's eye adaptation only with S7 one curve)
    if (g_backdropDomeSeq != g_backdropCombineSeq)
    {
        return 0;
    }
    const float night = 1.0f - (g_atmo.day < 0.0f ? 0.0f : (g_atmo.day > 1.0f ? 1.0f : g_atmo.day));
    const float dim = 1.0f + (g_backdropShaftDim - 1.0f) * night;
    const float k = (g_s7Curve && g_expK > 0.0f ? g_expK : 1.0f) * dim;
    if (k > 0.999f)
    {
        return 0;
    }
    int hit = 0;
    AcquireSRWLockShared(&g_backdropLock);
    for (int i = 0; i < g_backdropPsN && !hit; ++i)
    {
        hit = g_backdropPs[i] == t_lastPs;
    }
    ReleaseSRWLockShared(&g_backdropLock);
    if (!hit)
    {
        return 0;
    }
    // the far test sets the backdrop apart from the shader's other uses (a generic forward primitive)
    ID3D11DepthStencilState* ds = NULL;
    UINT sref = 0;
    ctx->OMGetDepthStencilState(&ds, &sref);
    if (ds == NULL)
    {
        return 0;
    }
    D3D11_DEPTH_STENCIL_DESC dd = {};
    ds->GetDesc(&dd);
    ds->Release();
    if (!dd.DepthEnable || dd.DepthFunc != D3D11_COMPARISON_GREATER_EQUAL)
    {
        return 0;
    }
    ID3D11BlendState* old = NULL;
    float oldF[4] = { 1.0f, 1.0f, 1.0f, 1.0f };
    UINT oldMask = 0xffffffffu;
    ctx->OMGetBlendState(&old, oldF, &oldMask);
    if (old == NULL)
    {
        return 0;
    }
    ID3D11BlendState* ours = backdrop_blend_for(ctx, old);
    if (ours == NULL)
    {
        old->Release();
        return 0;
    }
    const float ref = 0.15f;
    float ke = backdrop_srgb_enc(k * backdrop_srgb_dec(ref)) / ref;
    ke = ke < 0.0f ? 0.0f : (ke > 1.0f ? 1.0f : ke);
    const float f[4] = { ke, ke, ke, 1.0f };
    ctx->OMSetBlendState(ours, f, oldMask);
    issue(ctx, fn, a, b, c);
    ctx->OMSetBlendState(old, oldF, oldMask);
    old->Release();
    g_backdropTick = GetTickCount();
    g_backdropK = k;
    if (InterlockedExchange(&g_backdropLogged, 1) == 0)
    {
        char line[200];
        _snprintf_s(line, sizeof(line), _TRUNCATE, "mgsvcs_core: far backdrop: darkened with the land (x%.3f linear = eye adaptation "
            "x sunbeam haze %.3f, x%.3f on its encoded colour)", (double)k, (double)dim, (double)ke);
        log_core(line);
    }
    return 1;
}
