// MGSV-CS strand hair (analysis/hair_strands_plan.md): any character's hair cards (fox3ddf_hair_ps) grown into a groom of
// real strands, attached to the cards, drawn as debug lines (phase 1) or as lit strands in the frame (phase 2).
// Included once in mgsvcs_core.cpp after the feature headers (uses log_core, water_compile_entry, t_lastPs*, g_mainDepth,
// menu_target_size, DrawIndexedFn, hair_is_fox_ps / g_hairStrands* from mgsvcs_hair.h).
//
// Characters: every fox3ddf_hair_ps draw belongs to the character whose hair texture (t0) it reads; a character is learnt
// from the draws it makes over a few frames (index count, first index, base vertex: its "parts"), gets a region of one
// stream-out buffer, and from then on each of its draws is drawn once more with our geometry shader
// (shaders/custom/hair_groom.hlsl gs_so) streaming the cards out in view space into its region. Once per character (and
// again when its draws change: another mesh / outfit) the region and the hair textures are read back on the immediate
// context and the groom is baked on a worker thread (mgsvcs_hairgroom_bake.h, ~2-4 s). Hair types come from the painted
// strand length; a mesh listed in kHgMeshes (Snake's, mgsvcs_hairgroom_types.h) uses its exact per-triangle table.
// Modes ([hair] strands / menu Image > HAIR > Strand hair):
//   1 LINES, 2 LINES ONLY: at the final blit every Nth strand as a coloured line (2: the cards left out of the G-buffer)
//   3 STRANDS: the cards left out of the G-buffer; at Fox's sun pass the diffuse light before the sun and the sun's
//      constants are copied; right before Fox's lighting combine (which fogs and tonemaps) the strands are lit
//      (shaders/custom/hair_strands.hlsl: deep opacity self-shadow, R / TRT / TT lobes, the frame's own light at each
//      root) and written into the combine's two light inputs (ps_compose), so exposure, tone, grade and film apply.
// Nothing derived from the game's data leaves memory. Up close only: further away Fox draws hair with another shader.

#include <atomic>
#include <thread>
#include "mgsvcs_hairgroom_bake.h"
#include "mgsvcs_hairgroom_types.h"

static const int kHgSoFloats = 23;              // hair_groom.hlsl SoVertex
static const UINT kHgSoStride = kHgSoFloats * 4;
static const int kHgMaxSources = 4;             // characters kept at once
static const int kHgMaxParts = 8;               // hair draws per character
static const UINT kHgRegionTris = 4096;         // stream-out triangles per character (Snake 1438, Ocelot's cards 857)
static const LONG kHgLearnFrames = 3;           // a character's draw list must stay the same this long before its bake
static const UINT kHgDomRes = 512;              // deep opacity map size
// the strand lab's tuned look (hair_groom_bake_check.py, calibrated 2026-10-16: analysis/hair_strands_plan.md)
static const float kHgOpacity = 0.4f, kHgShadow = 0.2f, kHgAo = 0.3f, kHgSpec = 0.13f, kHgSpecExp = 50.0f, kHgSecond = 0.4f;
static const float kHgMs = 0.2f, kHgRoot = 0.8f, kHgTip = 1.12f, kHgGlint = 0.03f, kHgWidth = 0.00018f, kHgDepthTol = 0.004f;
static const float kHgDepthTolCards = 0.02f;   // with the cards under the strands: strands this far under the outer card show
static const float kHgNearSkin = 0.015f, kHgTipWidth = 0.35f, kHgLockVary = 0.3f, kHgSkinShadow = 0.6f, kHgSkinAo = 0.35f;

struct HgPart
{
    UINT count, start;
    INT base;
    UINT triStart;                    // its first triangle in the character's region (the bake's triangle order)
    volatile LONG frame;              // the frame it was last drawn in
};

struct HgSource
{
    ID3D11Resource* tex;              // the hair texture its draws read (t0): the character's key, AddRef'd
    ID3D11ShaderResourceView* srv[3]; // t0 colour + alpha, t1 shine mask, t3 shine shift (for the strand pass)
    HgPart parts[kHgMaxParts];
    int nParts;
    LONG learnFrame;                  // the frame its draw list last grew
    int changed;                      // a draw it does not know: learn it again (another mesh)
    int state;                        // 0 learning, 1 streaming out, 2 read-back issued, 3 baking, 4 ready, -1 failed
    LONG regionFrame;
    UINT tris;
    int mesh;                         // kHgMeshes entry or -1
    unsigned gen;                     // bumps on every reset (a bake for an older generation is dropped)
    ID3D11Buffer* soStage;
    ID3D11Texture2D* texStage;
    ID3D11Texture2D* srmStage;
    HgGroom* groom;
    float srmMean;
    double bakeMs;
    // the groom on the GPU (made at its first draw)
    ID3D11ShaderResourceView *strandSrv, *pointSrv, *segSrv, *lineSrv, *viewSrv, *clipSrv, *boundsSrv;
    ID3D11UnorderedAccessView *viewUav, *clipUav, *boundsUav, *rawUav;
    ID3D11Buffer *cb, *lineCb;
    UINT points, segs, lineSegs;
    int lineEvery;
    volatile LONG drawnFrame;         // the frame its strands / lines were last drawn in (its cards stay out then)
};

static SRWLOCK g_hgLock = SRWLOCK_INIT;
static HgSource g_hgSrc[kHgMaxSources];
static ID3D11GeometryShader* g_hgGs = NULL;
static ID3D11Buffer* g_hgSo = NULL;
static ID3D11ShaderResourceView* g_hgSoSrv = NULL;
static volatile LONG g_hgFrame = 0;               // counted at the final blit
static volatile int g_hgFailed = 0;
static std::atomic<int> g_hgBaking(0);            // one bake at a time
static std::atomic<int> g_hgBakeDone(0);          // 1 ok, -1 failed (for g_hgBakeSrc / g_hgBakeGen)
static int g_hgBakeSrc = -1;
static unsigned g_hgBakeGen = 0;
static HgGroom* g_hgBakeOut = NULL;
static std::string g_hgBakeWhy;
static double g_hgBakeMs = 0;
static volatile int g_hairStrandsLive = 0;        // something was drawn at the last pass (kept for the menu / logs)
static DWORD g_hgLogTick = 0;
// line pass (phase 1)
static ID3D11ComputeShader* g_hgCs = NULL;
static ID3D11VertexShader* g_hgVs = NULL;
static ID3D11PixelShader* g_hgPs = NULL;
static ID3D11DepthStencilState* g_hgDss = NULL;
static ID3D11DepthStencilState* g_hgDssOff = NULL;
static ID3D11BlendState* g_hgBs = NULL;
static ID3D11RasterizerState* g_hgRs = NULL;
static ID3D11DepthStencilView* g_hgDsv = NULL;
static ID3D11Resource* g_hgDsvRes = NULL;
// lit pass (phase 2)
static ID3D11PixelShader* g_hsSunPs[2] = { NULL, NULL };   // SunLight_DL_CS_ES_ps 94ebfbaef8847e35 / SunLight_DL_CS_ps 88bb7688e2536007
static ID3D11PixelShader* g_hsCombinePs = NULL;            // DR_VolFog_TppTonemap_ps b94d5406d4afc98b (Fox's lighting combine)
static ID3D11ComputeShader *g_hsCsPoints = NULL, *g_hsCsBounds = NULL, *g_hsCsBoundsFinal = NULL, *g_hsCsSkin = NULL;
static ID3D11VertexShader *g_hsVsDom = NULL, *g_hsVsStrand = NULL, *g_hsVsFull = NULL;
static ID3D11PixelShader *g_hsPsDomFirst = NULL, *g_hsPsDomAcc = NULL, *g_hsPsStrand = NULL, *g_hsPsCompose = NULL;
static ID3D11BlendState *g_hsBsMin = NULL, *g_hsBsAdd = NULL, *g_hsBsOver = NULL, *g_hsBsNone = NULL;
static ID3D11DepthStencilState* g_hsDssOff = NULL;
static ID3D11RasterizerState* g_hsRs = NULL;
static ID3D11SamplerState* g_hsLinear = NULL;
static int g_hsShadersFailed = 0;
static UINT g_hsW = 0, g_hsH = 0;                 // screen-sized targets, made for Fox's light buffers' size
static ID3D11Texture2D *g_hsAmbTex = NULL, *g_hsLdTex = NULL, *g_hsLsTex = NULL, *g_hsHairTex = NULL, *g_hsSkinTex = NULL;
static ID3D11ShaderResourceView *g_hsAmbSrv = NULL, *g_hsLdSrv = NULL, *g_hsLsSrv = NULL, *g_hsHairSrv = NULL, *g_hsSkinSrv = NULL;
static ID3D11RenderTargetView* g_hsHairRtv = NULL;
static ID3D11UnorderedAccessView* g_hsSkinUav = NULL;
static ID3D11Texture2D *g_hsDomTex[3] = { NULL, NULL, NULL };
static ID3D11ShaderResourceView* g_hsDomSrv[3] = { NULL, NULL, NULL };
static ID3D11RenderTargetView* g_hsDomRtv[3] = { NULL, NULL, NULL };
static ID3D11Buffer *g_hsSceneCopy = NULL, *g_hsLightCopy = NULL;   // cPSScene rows 0-23, cPSLight rows 0-8 at the sun pass
static ID3D11Resource *g_hsFoxLd = NULL, *g_hsFoxLs = NULL;        // Fox's diffuse / specular light buffers (the sun's targets)
static ID3D11RenderTargetView *g_hsFoxLdRtv = NULL, *g_hsFoxLsRtv = NULL;
static volatile LONG g_hsSunFrame = -100;         // the frame the light before the sun was copied in
static volatile LONG g_hsLitFrame = -100;         // the frame the strands were last lit in
static LONG g_hsLitLogged = 0;
static LONG g_hsNoSunLogged = 0;

static void hg_rel(IUnknown** p)
{
    if (*p != NULL)
    {
        (*p)->Release();
        *p = NULL;
    }
}

static void hg_log(const char* fmt, ...)
{
    char line[320];
    va_list ap;
    va_start(ap, fmt);
    _vsnprintf_s(line, sizeof(line), _TRUNCATE, fmt, ap);
    va_end(ap);
    log_core(line);
}

static void hg_fail(const char* why)
{
    g_hgFailed = 1;
    hg_log("mgsvcs_core: strand hair off: %s", why);
}

// HookCreatePixelShader (through hair_on_create_ps): Fox's sun and combine shaders, for the lit pass.
static void hair_strands_on_create_ps(ID3D11PixelShader* ps, uint64_t hash)
{
    if (hash == 0x94ebfbaef8847e35ull || hash == 0x88bb7688e2536007ull)
    {
        ID3D11PixelShader** slot = &g_hsSunPs[hash == 0x94ebfbaef8847e35ull ? 0 : 1];
        if (*slot != ps)
        {
            if (*slot) (*slot)->Release();
            *slot = ps;
            ps->AddRef();
        }
    }
    else if (hash == 0xb94d5406d4afc98bull && g_hsCombinePs != ps)
    {
        if (g_hsCombinePs) g_hsCombinePs->Release();
        g_hsCombinePs = ps;
        ps->AddRef();
    }
}

// ------------------------------------------------------------------ characters
static void hg_release_gpu(HgSource& s)
{
    IUnknown** list[] = { (IUnknown**)&s.strandSrv, (IUnknown**)&s.pointSrv, (IUnknown**)&s.segSrv, (IUnknown**)&s.lineSrv,
        (IUnknown**)&s.viewSrv, (IUnknown**)&s.clipSrv, (IUnknown**)&s.boundsSrv, (IUnknown**)&s.viewUav, (IUnknown**)&s.clipUav,
        (IUnknown**)&s.boundsUav, (IUnknown**)&s.rawUav, (IUnknown**)&s.cb, (IUnknown**)&s.lineCb, (IUnknown**)&s.soStage,
        (IUnknown**)&s.texStage, (IUnknown**)&s.srmStage };
    for (IUnknown** p : list) hg_rel(p);
    s.points = s.segs = s.lineSegs = 0;
    s.lineEvery = 0;
}

// Back to learning (its draws changed), or emptied (forgotten: a new character needs the slot). Exclusive lock held.
static void hg_reset(HgSource& s, bool forget)
{
    hg_release_gpu(s);
    delete s.groom;
    s.groom = NULL;
    s.nParts = 0;
    s.changed = 0;
    s.state = 0;
    s.tris = 0;
    s.mesh = -1;
    s.learnFrame = g_hgFrame;
    s.drawnFrame = -100;
    ++s.gen;
    if (forget)
    {
        hg_rel((IUnknown**)&s.tex);
        for (int i = 0; i < 3; ++i) hg_rel((IUnknown**)&s.srv[i]);
    }
}

static LONG hg_last_seen(const HgSource& s)
{
    LONG last = -1000000;
    for (int i = 0; i < s.nParts; ++i) last = s.parts[i].frame > last ? s.parts[i].frame : last;
    return s.nParts ? last : s.learnFrame;
}

// all its parts drawn in the last two frames
static bool hg_fresh(const HgSource& s, LONG frame)
{
    if (s.nParts == 0) return false;
    for (int i = 0; i < s.nParts; ++i)
        if (frame - s.parts[i].frame > 2) return false;
    return true;
}

// The character a hair draw belongs to (its hair texture), made when new. Exclusive lock held.
static int hg_source_for(ID3D11DeviceContext* ctx, ID3D11Resource* tex)
{
    int freeSlot = -1, oldest = -1;
    LONG oldestSeen = 0x7fffffff;
    for (int i = 0; i < kHgMaxSources; ++i)
    {
        if (g_hgSrc[i].tex == tex) return i;
        if (g_hgSrc[i].tex == NULL && freeSlot < 0) freeSlot = i;
        if (g_hgSrc[i].tex != NULL && g_hgSrc[i].state != 3 && hg_last_seen(g_hgSrc[i]) < oldestSeen)
        {
            oldestSeen = hg_last_seen(g_hgSrc[i]);
            oldest = i;
        }
    }
    int k = freeSlot >= 0 ? freeSlot : (g_hgFrame - oldestSeen > 60 ? oldest : -1);
    if (k < 0) return -1;
    HgSource& s = g_hgSrc[k];
    if (s.tex != NULL) hg_reset(s, true);
    s.tex = tex;
    tex->AddRef();
    ctx->PSGetShaderResources(0, 1, &s.srv[0]);
    ctx->PSGetShaderResources(1, 1, &s.srv[1]);
    ctx->PSGetShaderResources(3, 1, &s.srv[2]);
    s.learnFrame = g_hgFrame;
    return k;
}

// The stream-out shader and its buffer (any thread: device calls are free-threaded).
static int hg_init_capture(ID3D11Device* dev)
{
    if (g_hgGs != NULL && g_hgSo != NULL)
    {
        return 1;
    }
    AcquireSRWLockExclusive(&g_hgLock);
    if (g_hgGs == NULL && !g_hgFailed)
    {
        D3D11_SO_DECLARATION_ENTRY decl[7] = {
            { 0, "VPOS", 0, 0, 3, 0 }, { 0, "UV", 0, 0, 2, 0 }, { 0, "NRM", 0, 0, 3, 0 }, { 0, "BIN", 0, 0, 3, 0 },
            { 0, "PR", 0, 0, 4, 0 }, { 0, "PR", 1, 0, 4, 0 }, { 0, "PR", 2, 0, 4, 0 } };
        UINT stride = kHgSoStride;
        ID3DBlob* blob = water_compile_entry("hair_groom.hlsl", "gs_5_0", NULL, "gs_so");
        if (blob == NULL ||
            FAILED(dev->CreateGeometryShaderWithStreamOutput(blob->GetBufferPointer(), blob->GetBufferSize(), decl, 7,
                &stride, 1, D3D11_SO_NO_RASTERIZED_STREAM, NULL, &g_hgGs)))
        {
            g_hgGs = NULL;
        }
        if (blob != NULL) blob->Release();
        D3D11_BUFFER_DESC bd = {};
        bd.ByteWidth = kHgRegionTris * kHgMaxSources * 3 * kHgSoStride;
        bd.Usage = D3D11_USAGE_DEFAULT;
        bd.BindFlags = D3D11_BIND_STREAM_OUTPUT | D3D11_BIND_SHADER_RESOURCE;
        if (g_hgGs != NULL && SUCCEEDED(dev->CreateBuffer(&bd, NULL, &g_hgSo)))
        {
            D3D11_SHADER_RESOURCE_VIEW_DESC sd = {};
            sd.Format = DXGI_FORMAT_R32_FLOAT;
            sd.ViewDimension = D3D11_SRV_DIMENSION_BUFFER;
            sd.Buffer.NumElements = bd.ByteWidth / 4;
            dev->CreateShaderResourceView(g_hgSo, &sd, &g_hgSoSrv);
        }
        if (g_hgGs == NULL || g_hgSo == NULL || g_hgSoSrv == NULL)
        {
            ReleaseSRWLockExclusive(&g_hgLock);
            hg_fail("the stream-out shader or buffer could not be made (hair_groom.hlsl gs_so)");
            return 0;
        }
        log_core("mgsvcs_core: strand hair: capturing hair cards");
    }
    ReleaseSRWLockExclusive(&g_hgLock);
    return g_hgGs != NULL && g_hgSo != NULL;
}

// HookDrawIndexed, before one of Fox's draws: LINES ONLY / STRANDS leave a ready character's hair draws out of the G-buffer
// while its strands are drawn (they are still streamed out after: hair_groom_after_draw).
static int hair_groom_skip_draw(ID3D11DeviceContext* ctx, UINT count)
{
    if (g_hairStrands < 2 || (g_hairStrands == 3 && g_hairStrandUndercoat) || g_hgFailed || t_lastPsCtx != ctx ||
        !hair_is_fox_ps(t_lastPs))
    {
        return 0;
    }
    ID3D11ShaderResourceView* srv = NULL;
    ctx->PSGetShaderResources(0, 1, &srv);
    if (srv == NULL) return 0;
    ID3D11Resource* tex = NULL;
    srv->GetResource(&tex);
    srv->Release();
    int skip = 0;
    AcquireSRWLockShared(&g_hgLock);
    for (int i = 0; i < kHgMaxSources; ++i)
    {
        const HgSource& s = g_hgSrc[i];
        if (s.tex == tex && s.state == 4 && g_hgFrame - s.drawnFrame <= 2)
        {
            for (int k = 0; k < s.nParts; ++k) skip |= s.parts[k].count == count;
        }
    }
    ReleaseSRWLockShared(&g_hgLock);
    if (tex) tex->Release();
    return skip;
}

// HookDrawIndexed, right after one of Fox's draws (still inside its jitter scope, so the clip positions and m_projection
// are this frame's): a hair draw is noted for its character, and once the character has a region, drawn once more into
// its slot of the stream-out buffer.
static void hair_groom_after_draw(ID3D11DeviceContext* ctx, void* fn, UINT count, UINT start, INT base)
{
    if (!g_hairStrands || g_hgFailed || fn == NULL || t_lastPsCtx != ctx || !hair_is_fox_ps(t_lastPs))
    {
        return;
    }
    D3D11_PRIMITIVE_TOPOLOGY topo = D3D11_PRIMITIVE_TOPOLOGY_UNDEFINED;
    ctx->IAGetPrimitiveTopology(&topo);
    if (topo != D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST)
    {
        return;
    }
    ID3D11Device* dev = NULL;
    ctx->GetDevice(&dev);
    if (dev == NULL) return;
    int ok = hg_init_capture(dev);
    dev->Release();
    if (!ok) return;
    ID3D11ShaderResourceView* srv = NULL;
    ctx->PSGetShaderResources(0, 1, &srv);
    if (srv == NULL) return;
    ID3D11Resource* tex = NULL;
    srv->GetResource(&tex);
    srv->Release();
    if (tex == NULL) return;
    UINT offTri = 0;
    bool stream = false;
    AcquireSRWLockExclusive(&g_hgLock);
    int k = hg_source_for(ctx, tex);
    if (k >= 0)
    {
        HgSource& s = g_hgSrc[k];
        int part = -1;
        for (int i = 0; i < s.nParts; ++i)
            if (s.parts[i].count == count && s.parts[i].start == start && s.parts[i].base == base) part = i;
        if (part < 0)
        {
            if (s.state == 0 && s.nParts < kHgMaxParts)
            {
                part = s.nParts++;
                HgPart& p = s.parts[part];
                p.count = count;
                p.start = start;
                p.base = base;
                p.triStart = 0;
                s.learnFrame = g_hgFrame;
            }
            else if (s.state > 0)
            {
                s.changed = 1;   // a draw it does not know: another mesh (outfit), learn again
            }
        }
        if (part >= 0)
        {
            InterlockedExchange(&s.parts[part].frame, g_hgFrame);
            if (s.state >= 1)
            {
                offTri = (UINT)k * kHgRegionTris + s.parts[part].triStart;
                stream = true;
            }
        }
    }
    ReleaseSRWLockExclusive(&g_hgLock);
    tex->Release();
    if (!stream)
    {
        return;
    }
    ID3D11GeometryShader* oldGs = NULL;
    ID3D11ClassInstance* oldGsInst[16];
    UINT oldGsN = 16;
    ID3D11Buffer* oldGsCb = NULL;
    ID3D11Buffer* oldSo = NULL;
    ID3D11Buffer* vsCb = NULL;
    ctx->GSGetShader(&oldGs, oldGsInst, &oldGsN);
    ctx->GSGetConstantBuffers(2, 1, &oldGsCb);
    ctx->SOGetTargets(1, &oldSo);
    ctx->VSGetConstantBuffers(2, 1, &vsCb);
    UINT off = offTri * 3 * kHgSoStride;
    ctx->GSSetShader(g_hgGs, NULL, 0);
    ctx->GSSetConstantBuffers(2, 1, &vsCb);
    ctx->SOSetTargets(1, &g_hgSo, &off);
    reinterpret_cast<DrawIndexedFn>(fn)(ctx, count, start, base);
    UINT zero = 0;
    ctx->SOSetTargets(1, &oldSo, &zero);
    ctx->GSSetConstantBuffers(2, 1, &oldGsCb);
    ctx->GSSetShader(oldGs, oldGsInst, oldGsN);
    if (oldGs) oldGs->Release();
    for (UINT i = 0; i < oldGsN && i < 16; ++i) if (oldGsInst[i]) oldGsInst[i]->Release();
    if (oldGsCb) oldGsCb->Release();
    if (oldSo) oldSo->Release();
    if (vsCb) vsCb->Release();
}

// BC3 (DXT5) alpha of mip 0: 4 x 4 blocks of 16 bytes, the first 8 the alpha block.
static void hg_bc3_alpha(const unsigned char* data, UINT rowPitch, int w, int h, std::vector<uint8_t>& out)
{
    out.assign((size_t)w * h, 0);
    for (int by = 0; by < (h + 3) / 4; ++by)
    {
        for (int bx = 0; bx < (w + 3) / 4; ++bx)
        {
            const unsigned char* b = data + (size_t)by * rowPitch + (size_t)bx * 16;
            int a0 = b[0], a1 = b[1];
            int pal[8];
            pal[0] = a0;
            pal[1] = a1;
            if (a0 > a1)
            {
                for (int k = 1; k < 7; ++k) pal[k + 1] = ((7 - k) * a0 + k * a1) / 7;
            }
            else
            {
                for (int k = 1; k < 5; ++k) pal[k + 1] = ((5 - k) * a0 + k * a1) / 5;
                pal[6] = 0;
                pal[7] = 255;
            }
            unsigned long long bits = 0;
            for (int k = 0; k < 6; ++k) bits |= (unsigned long long)b[2 + k] << (8 * k);
            for (int i = 0; i < 16; ++i)
            {
                int x = bx * 4 + (i & 3), y = by * 4 + (i >> 2);
                if (x < w && y < h) out[(size_t)y * w + x] = (uint8_t)pal[(bits >> (3 * i)) & 7];
            }
        }
    }
}

// Red channel of a BC1 / BC3 texture's mip 0 (the shine mask), 0..255. blockBytes 8 (BC1) or 16 (BC3: colour after alpha).
static void hg_bc_red(const unsigned char* data, UINT rowPitch, int w, int h, int blockBytes, std::vector<uint8_t>& out)
{
    out.assign((size_t)w * h, 0);
    for (int by = 0; by < (h + 3) / 4; ++by)
    {
        for (int bx = 0; bx < (w + 3) / 4; ++bx)
        {
            const unsigned char* b = data + (size_t)by * rowPitch + (size_t)bx * blockBytes + (blockBytes - 8);
            unsigned c0 = b[0] | (b[1] << 8), c1 = b[2] | (b[3] << 8);
            int r0 = ((c0 >> 11) & 31) * 255 / 31, r1 = ((c1 >> 11) & 31) * 255 / 31;
            int pal[4] = { r0, r1, c0 > c1 ? (2 * r0 + r1) / 3 : (r0 + r1) / 2, c0 > c1 ? (r0 + 2 * r1) / 3 : 0 };
            unsigned bits = b[4] | (b[5] << 8) | (b[6] << 16) | ((unsigned)b[7] << 24);
            for (int i = 0; i < 16; ++i)
            {
                int x = bx * 4 + (i & 3), y = by * 4 + (i >> 2);
                if (x < w && y < h) out[(size_t)y * w + x] = (uint8_t)pal[(bits >> (2 * i)) & 3];
            }
        }
    }
}

static ID3D11Texture2D* hg_stage_tex(ID3D11Device* dev, ID3D11ShaderResourceView* srv, ID3D11DeviceContext* imm)
{
    if (srv == NULL) return NULL;
    ID3D11Resource* r = NULL;
    srv->GetResource(&r);
    ID3D11Texture2D* t = NULL;
    D3D11_TEXTURE2D_DESC td = {};
    if (r != NULL && SUCCEEDED(r->QueryInterface(__uuidof(ID3D11Texture2D), reinterpret_cast<void**>(&t))) && t)
    {
        t->GetDesc(&td);
        t->Release();
    }
    ID3D11Texture2D* st = NULL;
    if (td.Width > 0)
    {
        D3D11_TEXTURE2D_DESC sd = td;
        sd.MipLevels = 1;
        sd.ArraySize = 1;
        sd.Usage = D3D11_USAGE_STAGING;
        sd.BindFlags = 0;
        sd.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        sd.MiscFlags = 0;
        if (SUCCEEDED(dev->CreateTexture2D(&sd, NULL, &st)))
        {
            imm->CopySubresourceRegion(st, 0, 0, 0, 0, r, 0, NULL);
        }
    }
    if (r) r->Release();
    return st;
}

static bool hg_is_bc(DXGI_FORMAT f, bool bc3)
{
    return bc3 ? (f == DXGI_FORMAT_BC3_UNORM || f == DXGI_FORMAT_BC3_TYPELESS || f == DXGI_FORMAT_BC3_UNORM_SRGB)
               : (f == DXGI_FORMAT_BC1_UNORM || f == DXGI_FORMAT_BC1_TYPELESS || f == DXGI_FORMAT_BC1_UNORM_SRGB);
}

// Immediate context, after a command list ran (and at the blit when that is on the immediate context): each character's
// learning, read-back and bake.
static void hair_groom_after_execute(ID3D11DeviceContext* imm)
{
    if (!g_hairStrands || g_hgFailed || imm->GetType() != D3D11_DEVICE_CONTEXT_IMMEDIATE)
    {
        return;
    }
    const LONG f = g_hgFrame;
    AcquireSRWLockExclusive(&g_hgLock);
    // a finished bake
    if (g_hgBaking.load() && g_hgBakeDone.load() != 0)
    {
        int k = g_hgBakeSrc;
        if (k >= 0 && g_hgSrc[k].gen == g_hgBakeGen && g_hgSrc[k].state == 3)
        {
            HgSource& s = g_hgSrc[k];
            if (g_hgBakeDone.load() > 0 && g_hgBakeOut != NULL)
            {
                s.groom = g_hgBakeOut;
                s.bakeMs = g_hgBakeMs;
                s.state = 4;
                hg_log("mgsvcs_core: strand hair: character %d groom baked, %d strands, %zu points, %.0f ms (%s)", k + 1,
                    s.groom->strands(), s.groom->off.size() / 3, s.bakeMs, s.mesh >= 0 ? "known mesh: exact hair types" :
                    "hair types from painted length");
            }
            else
            {
                s.state = -1;
                hg_log("mgsvcs_core: strand hair: character %d left out: %s", k + 1, g_hgBakeWhy.c_str());
                delete g_hgBakeOut;
            }
        }
        else
        {
            delete g_hgBakeOut;   // the character changed while it baked
        }
        g_hgBakeOut = NULL;
        g_hgBakeSrc = -1;
        g_hgBakeDone = 0;
        g_hgBaking = 0;
    }
    ID3D11Device* dev = NULL;
    imm->GetDevice(&dev);
    for (int k = 0; k < kHgMaxSources && dev != NULL; ++k)
    {
        HgSource& s = g_hgSrc[k];
        if (s.tex == NULL)
        {
            continue;
        }
        if (s.changed && s.state != 3)
        {
            hg_log("mgsvcs_core: strand hair: character %d draws its hair differently now (another mesh): learning again", k + 1);
            hg_reset(s, false);
            continue;
        }
        if (s.state == 0 && s.nParts > 0 && f - s.learnFrame >= kHgLearnFrames && hg_fresh(s, f))
        {
            UINT t = 0;
            for (int i = 0; i < s.nParts; ++i)
            {
                s.parts[i].triStart = t;
                t += s.parts[i].count / 3;
            }
            if (t > kHgRegionTris || t < 8)
            {
                s.state = -1;
                hg_log("mgsvcs_core: strand hair: character %d left out (%u card triangles)", k + 1, t);
                continue;
            }
            s.tris = t;
            s.mesh = -1;
            for (int m = 0; m < kHgMeshCount; ++m)
            {
                bool same = s.nParts == 3;
                for (int i = 0; same && i < 3; ++i) same = kHgMeshes[m].idx[i] == s.parts[i].count;
                if (same) s.mesh = m;
            }
            s.state = 1;
            s.regionFrame = f;
            hg_log("mgsvcs_core: strand hair: character %d found, %d hair draws, %u card triangles%s", k + 1, s.nParts, t,
                s.mesh >= 0 ? " (a known mesh of Snake's)" : "");
        }
        else if (s.state == 1 && f - s.regionFrame >= 2 && hg_fresh(s, f))
        {
            D3D11_BUFFER_DESC bd = {};
            bd.ByteWidth = s.tris * 3 * kHgSoStride;
            bd.Usage = D3D11_USAGE_STAGING;
            bd.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
            hg_rel((IUnknown**)&s.soStage);
            hg_rel((IUnknown**)&s.texStage);
            hg_rel((IUnknown**)&s.srmStage);
            if (FAILED(dev->CreateBuffer(&bd, NULL, &s.soStage)))
            {
                continue;
            }
            D3D11_BOX box = { (UINT)k * kHgRegionTris * 3 * kHgSoStride, 0, 0,
                (UINT)k * kHgRegionTris * 3 * kHgSoStride + bd.ByteWidth, 1, 1 };
            imm->CopySubresourceRegion(s.soStage, 0, 0, 0, 0, g_hgSo, 0, &box);
            s.texStage = hg_stage_tex(dev, s.srv[0], imm);
            s.srmStage = hg_stage_tex(dev, s.srv[1], imm);
            if (s.texStage == NULL)
            {
                s.state = -1;
                hg_log("mgsvcs_core: strand hair: character %d left out (its hair texture cannot be read)", k + 1);
                continue;
            }
            s.state = 2;
        }
        else if (s.state == 2 && !g_hgBaking.load())
        {
            D3D11_MAPPED_SUBRESOURCE ms = {}, mt = {}, mr = {};
            HRESULT hs = imm->Map(s.soStage, 0, D3D11_MAP_READ, D3D11_MAP_FLAG_DO_NOT_WAIT, &ms);
            if (hs == DXGI_ERROR_WAS_STILL_DRAWING) continue;
            HRESULT ht = imm->Map(s.texStage, 0, D3D11_MAP_READ, D3D11_MAP_FLAG_DO_NOT_WAIT, &mt);
            if (ht == DXGI_ERROR_WAS_STILL_DRAWING)
            {
                if (SUCCEEDED(hs)) imm->Unmap(s.soStage, 0);
                continue;
            }
            HRESULT hr = s.srmStage ? imm->Map(s.srmStage, 0, D3D11_MAP_READ, D3D11_MAP_FLAG_DO_NOT_WAIT, &mr) : E_FAIL;
            if (hr == DXGI_ERROR_WAS_STILL_DRAWING)
            {
                if (SUCCEEDED(hs)) imm->Unmap(s.soStage, 0);
                if (SUCCEEDED(ht)) imm->Unmap(s.texStage, 0);
                continue;
            }
            D3D11_TEXTURE2D_DESC td = {}, rd = {};
            s.texStage->GetDesc(&td);
            if (s.srmStage) s.srmStage->GetDesc(&rd);
            HgCards cards;
            int bad = 0;
            std::vector<uint8_t> alpha, srm;
            const UINT verts = s.tris * 3;
            if (SUCCEEDED(hs) && SUCCEEDED(ht) && hg_is_bc(td.Format, true))
            {
                const float* v = static_cast<const float*>(ms.pData);
                for (UINT i = 0; i < verts; ++i)
                {
                    const float* x = v + (size_t)i * kHgSoFloats;
                    bad += !(x[2] > 0.05f && x[2] < 200.0f && x[0] == x[0] && x[1] == x[1]);
                    cards.pos.insert(cards.pos.end(), x, x + 3);
                    cards.uv.insert(cards.uv.end(), x + 3, x + 5);
                    cards.nrm.insert(cards.nrm.end(), x + 5, x + 8);
                    cards.bin.insert(cards.bin.end(), x + 8, x + 11);
                }
                hg_bc3_alpha(static_cast<const unsigned char*>(mt.pData), mt.RowPitch, (int)td.Width, (int)td.Height, alpha);
                if (SUCCEEDED(hr) && (hg_is_bc(rd.Format, false) || hg_is_bc(rd.Format, true)))
                    hg_bc_red(static_cast<const unsigned char*>(mr.pData), mr.RowPitch, (int)rd.Width, (int)rd.Height,
                        hg_is_bc(rd.Format, true) ? 16 : 8, srm);
            }
            else
            {
                bad = (int)verts;
            }
            if (SUCCEEDED(hs)) imm->Unmap(s.soStage, 0);
            if (SUCCEEDED(ht)) imm->Unmap(s.texStage, 0);
            if (SUCCEEDED(hr)) imm->Unmap(s.srmStage, 0);
            hg_rel((IUnknown**)&s.soStage);
            hg_rel((IUnknown**)&s.texStage);
            hg_rel((IUnknown**)&s.srmStage);
            if (bad > (int)verts / 20)
            {
                s.state = 1;   // not streamed out yet (a command list not run when copied): again
                s.regionFrame = f;
                continue;
            }
            // the character's own mean shine mask over painted hair (the shader's mask is relative to it)
            s.srmMean = 0.12f;
            if (!srm.empty())
            {
                double sum = 0;
                size_t cnt = 0;
                for (UINT y = 0; y < rd.Height; ++y)
                    for (UINT x = 0; x < rd.Width; ++x)
                    {
                        size_t ax = (size_t)x * td.Width / rd.Width, ay = (size_t)y * td.Height / rd.Height;
                        if (alpha[ay * td.Width + ax] < 115) continue;
                        sum += srm[(size_t)y * rd.Width + x] / 255.0;
                        ++cnt;
                    }
                if (cnt > 0) s.srmMean = (float)(sum / cnt);
            }
            const int w = (int)td.Width, h = (int)td.Height, mesh = s.mesh;
            s.state = 3;
            g_hgBaking = 1;
            g_hgBakeDone = 0;
            g_hgBakeSrc = k;
            g_hgBakeGen = s.gen;
            std::thread([cards, alpha, w, h, mesh]() {
                HgParams p;
                if (mesh >= 0)
                {
                    p.triType = kHgMeshes[mesh].type;
                    p.triTypeCount = kHgMeshes[mesh].tris;
                }
                HgGroom* g = new HgGroom();
                std::string why;
                DWORD t0 = GetTickCount();
                bool ok = hg_bake(cards, alpha, w, h, p, *g, why);
                g_hgBakeMs = (double)(GetTickCount() - t0);
                g_hgBakeOut = g;
                g_hgBakeWhy = ok ? std::string() : "groom bake: " + why;
                g_hgBakeDone = ok ? 1 : -1;
            }).detach();
            hg_log("mgsvcs_core: strand hair: character %d cards and hair texture read back, baking (shine mask mean %.3f)",
                k + 1, s.srmMean);
        }
    }
    if (dev) dev->Release();
    ReleaseSRWLockExclusive(&g_hgLock);
}

template <class T>
static ID3D11ShaderResourceView* hg_sbuf(ID3D11Device* dev, const std::vector<T>& v, ID3D11UnorderedAccessView** uav)
{
    D3D11_BUFFER_DESC bd = {};
    bd.ByteWidth = (UINT)(v.size() * sizeof(T));
    bd.Usage = D3D11_USAGE_DEFAULT;
    bd.BindFlags = D3D11_BIND_SHADER_RESOURCE | (uav ? D3D11_BIND_UNORDERED_ACCESS : 0);
    bd.MiscFlags = D3D11_RESOURCE_MISC_BUFFER_STRUCTURED;
    bd.StructureByteStride = sizeof(T);
    D3D11_SUBRESOURCE_DATA init = { v.data(), 0, 0 };
    ID3D11Buffer* b = NULL;
    ID3D11ShaderResourceView* srv = NULL;
    if (SUCCEEDED(dev->CreateBuffer(&bd, &init, &b)))
    {
        dev->CreateShaderResourceView(b, NULL, &srv);
        if (uav) dev->CreateUnorderedAccessView(b, NULL, uav);
        b->Release();
    }
    return srv;
}

// A ready character's groom on the GPU: strands (root triangle, barycentrics, type | lock), points (offset, strand |
// parameter), segments; view / clip positions (cs_points), the deep opacity window. Exclusive lock held (hg_prepare).
static bool hg_init_groom(ID3D11Device* dev, HgSource& s)
{
    if (s.strandSrv != NULL) return true;
    const HgGroom& g = *s.groom;
    const UINT n = (UINT)g.strands();
    if (n == 0 || n >= (1u << 17)) return false;
    struct U4 { UINT v[4]; };
    struct F4 { float v[4]; };
    std::vector<U4> strand(n);
    std::vector<F4> pts(g.off.size() / 3);
    std::vector<UINT> seg;
    for (UINT i = 0; i < n; ++i)
    {
        strand[i].v[0] = (UINT)g.tri[i];
        memcpy(&strand[i].v[1], &g.bary[i * 2], 8);
        strand[i].v[3] = (UINT)g.type[i] | ((UINT)g.lock[i] << 3);   // hair_strands.hlsl g_strand.w (bit 2: sculpted, unused)
        const int c = g.count[i];
        const bool shortHair = g.type[i] != 0;
        for (int j = 0; j < c; ++j)
        {
            size_t p = (size_t)g.first[i] + j;
            memcpy(&pts[p].v[0], &g.off[p * 3], 12);
            float fr = c > 1 ? (float)j / (float)(c - 1) : 0.0f;
            float t = shortHair ? 0.6f + 0.4f * fr : fr;   // the strand lab's parameter
            UINT word = i | ((UINT)(t * 32767.0f + 0.5f) << 17);
            memcpy(&pts[p].v[3], &word, 4);
            if (j + 1 < c) seg.push_back((UINT)p);
        }
    }
    std::vector<F4> zero(pts.size());
    s.strandSrv = hg_sbuf(dev, strand, NULL);
    s.pointSrv = hg_sbuf(dev, pts, NULL);
    s.segSrv = hg_sbuf(dev, seg, NULL);
    s.viewSrv = hg_sbuf(dev, zero, &s.viewUav);
    s.clipSrv = hg_sbuf(dev, zero, &s.clipUav);
    std::vector<F4> one(1);
    s.boundsSrv = hg_sbuf(dev, one, &s.boundsUav);
    UINT reset[4] = { 0xffffffffu, 0xffffffffu, 0u, 0u };
    D3D11_BUFFER_DESC rbd = { 16, D3D11_USAGE_DEFAULT, D3D11_BIND_UNORDERED_ACCESS, 0, D3D11_RESOURCE_MISC_BUFFER_ALLOW_RAW_VIEWS, 0 };
    D3D11_SUBRESOURCE_DATA rbi = { reset, 0, 0 };
    ID3D11Buffer* raw = NULL;
    if (SUCCEEDED(dev->CreateBuffer(&rbd, &rbi, &raw)))
    {
        D3D11_UNORDERED_ACCESS_VIEW_DESC ud = {};
        ud.Format = DXGI_FORMAT_R32_TYPELESS;
        ud.ViewDimension = D3D11_UAV_DIMENSION_BUFFER;
        ud.Buffer.NumElements = 4;
        ud.Buffer.Flags = D3D11_BUFFER_UAV_FLAG_RAW;
        dev->CreateUnorderedAccessView(raw, &ud, &s.rawUav);
        raw->Release();
    }
    s.points = (UINT)pts.size();
    s.segs = (UINT)seg.size();
    D3D11_BUFFER_DESC cbd = { 16 * 10, D3D11_USAGE_DEFAULT, D3D11_BIND_CONSTANT_BUFFER, 0, 0, 0 };
    dev->CreateBuffer(&cbd, NULL, &s.cb);
    D3D11_BUFFER_DESC lcb = { 16, D3D11_USAGE_DEFAULT, D3D11_BIND_CONSTANT_BUFFER, 0, 0, 0 };
    UINT lv[4] = { s.points, s.tris, (UINT)(&s - g_hgSrc) * kHgRegionTris, 0 };
    D3D11_SUBRESOURCE_DATA li = { lv, 0, 0 };
    dev->CreateBuffer(&lcb, &li, &s.lineCb);
    bool ok = s.strandSrv && s.pointSrv && s.segSrv && s.viewUav && s.clipUav && s.boundsUav && s.rawUav && s.cb && s.lineCb;
    if (!ok) hg_release_gpu(s);
    return ok;
}

static void hg_build_lines(ID3D11Device* dev, HgSource& s);

// The GPU side of every ready character in view (and its line list), under the exclusive lock: the passes after it only
// read the characters (shared lock).
static void hg_prepare(ID3D11Device* dev, LONG frame, bool lines)
{
    AcquireSRWLockExclusive(&g_hgLock);
    for (int k = 0; k < kHgMaxSources; ++k)
    {
        HgSource& s = g_hgSrc[k];
        if (s.state != 4 || s.groom == NULL || !hg_fresh(s, frame)) continue;
        if (!hg_init_groom(dev, s))
        {
            s.state = -1;
            hg_log("mgsvcs_core: strand hair: character %d left out (its GPU buffers could not be made)", k + 1);
            continue;
        }
        if (lines && (s.lineSrv == NULL || s.lineEvery != g_hairStrandEvery)) hg_build_lines(dev, s);
    }
    ReleaseSRWLockExclusive(&g_hgLock);
}

// ------------------------------------------------------------------ phase 1: debug lines at the final blit
static int hg_init_lines(ID3D11Device* dev)
{
    if (g_hgCs != NULL && g_hgVs != NULL && g_hgPs != NULL && g_hgDss != NULL)
    {
        return 1;
    }
    ID3DBlob* b = water_compile_entry("hair_groom.hlsl", "cs_5_0", NULL, "cs_place");
    if (b) { dev->CreateComputeShader(b->GetBufferPointer(), b->GetBufferSize(), NULL, &g_hgCs); b->Release(); }
    b = water_compile_entry("hair_groom.hlsl", "vs_5_0", NULL, "vs_line");
    if (b) { dev->CreateVertexShader(b->GetBufferPointer(), b->GetBufferSize(), NULL, &g_hgVs); b->Release(); }
    b = water_compile_entry("hair_groom.hlsl", "ps_5_0", NULL, "ps_line");
    if (b) { dev->CreatePixelShader(b->GetBufferPointer(), b->GetBufferSize(), NULL, &g_hgPs); b->Release(); }
    if (g_hgCs == NULL || g_hgVs == NULL || g_hgPs == NULL)
    {
        hg_fail("hair_groom.hlsl (cs_place / vs_line / ps_line) did not compile");
        return 0;
    }
    D3D11_DEPTH_STENCIL_DESC dd = {};
    dd.DepthEnable = TRUE;
    dd.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ZERO;
    dd.DepthFunc = D3D11_COMPARISON_GREATER_EQUAL;   // reversed-Z (FINDINGS 2026-10-15)
    dev->CreateDepthStencilState(&dd, &g_hgDss);
    dd.DepthEnable = FALSE;
    dev->CreateDepthStencilState(&dd, &g_hgDssOff);
    D3D11_BLEND_DESC bl = {};
    bl.RenderTarget[0].BlendEnable = TRUE;
    bl.RenderTarget[0].SrcBlend = D3D11_BLEND_SRC_ALPHA;
    bl.RenderTarget[0].DestBlend = D3D11_BLEND_INV_SRC_ALPHA;
    bl.RenderTarget[0].BlendOp = D3D11_BLEND_OP_ADD;
    bl.RenderTarget[0].SrcBlendAlpha = D3D11_BLEND_ZERO;
    bl.RenderTarget[0].DestBlendAlpha = D3D11_BLEND_ONE;
    bl.RenderTarget[0].BlendOpAlpha = D3D11_BLEND_OP_ADD;
    bl.RenderTarget[0].RenderTargetWriteMask = 15;
    dev->CreateBlendState(&bl, &g_hgBs);
    D3D11_RASTERIZER_DESC rd = {};
    rd.FillMode = D3D11_FILL_SOLID;
    rd.CullMode = D3D11_CULL_NONE;
    rd.DepthClipEnable = TRUE;
    dev->CreateRasterizerState(&rd, &g_hgRs);
    return g_hgDss != NULL && g_hgBs != NULL && g_hgRs != NULL;
}

// The drawn line segments of one character: every Nth strand, first point index with the hair type in the top 2 bits.
static void hg_build_lines(ID3D11Device* dev, HgSource& s)
{
    const HgGroom& g = *s.groom;
    int every = g_hairStrandEvery < 1 ? 1 : g_hairStrandEvery;
    std::vector<UINT> seg;
    for (int i = 0; i < g.strands(); i += every)
        for (int j = 0; j + 1 < g.count[i]; ++j)
            seg.push_back((UINT)(g.first[i] + j) | ((UINT)(g.type[i] & 3) << 30));
    hg_rel((IUnknown**)&s.lineSrv);
    s.lineSegs = (UINT)seg.size();
    if (!seg.empty()) s.lineSrv = hg_sbuf(dev, seg, NULL);
    s.lineEvery = every;
}

// A depth view of Fox's main depth, when it matches the target (the lines are hidden behind the head).
static ID3D11DepthStencilView* hg_depth_view(ID3D11Device* dev, UINT w, UINT h)
{
    ID3D11Resource* d = g_mainDepth;
    if (!g_hairStrandDepth || d == NULL)
    {
        return NULL;
    }
    if (d != g_hgDsvRes)
    {
        hg_rel((IUnknown**)&g_hgDsv);
        g_hgDsvRes = d;
        ID3D11Texture2D* t = NULL;
        D3D11_TEXTURE2D_DESC td = {};
        if (SUCCEEDED(d->QueryInterface(__uuidof(ID3D11Texture2D), reinterpret_cast<void**>(&t))) && t)
        {
            t->GetDesc(&td);
            t->Release();
        }
        D3D11_DEPTH_STENCIL_VIEW_DESC dv = {};
        dv.ViewDimension = D3D11_DSV_DIMENSION_TEXTURE2D;
        dv.Flags = D3D11_DSV_READ_ONLY_DEPTH | D3D11_DSV_READ_ONLY_STENCIL;
        dv.Format = (td.Format == DXGI_FORMAT_R24G8_TYPELESS) ? DXGI_FORMAT_D24_UNORM_S8_UINT :
                    (td.Format == DXGI_FORMAT_R32_TYPELESS) ? DXGI_FORMAT_D32_FLOAT : DXGI_FORMAT_D32_FLOAT_S8X24_UINT;
        if (td.Width != w || td.Height != h || FAILED(dev->CreateDepthStencilView(d, &dv, &g_hgDsv)))
        {
            g_hgDsv = NULL;
        }
    }
    return g_hgDsv;
}

// Every 15 s while strands are on: what each character is doing.
static void hg_log_status(LONG frame)
{
    DWORD now = GetTickCount();
    if (now - g_hgLogTick < 15000)
    {
        return;
    }
    g_hgLogTick = now;
    char line[400];
    int n = _snprintf_s(line, sizeof(line), _TRUNCATE, "mgsvcs_core: strand hair (mode %d):", g_hairStrands);
    static const char* kState[] = { "learning", "streaming", "reading back", "baking", "ready" };
    int any = 0;
    AcquireSRWLockShared(&g_hgLock);
    for (int k = 0; k < kHgMaxSources; ++k)
    {
        const HgSource& s = g_hgSrc[k];
        if (s.tex == NULL || n < 0 || n >= (int)sizeof(line) - 80) continue;
        any = 1;
        int m = _snprintf_s(line + n, sizeof(line) - n, _TRUNCATE, " | character %d: %s, %d draws, %s", k + 1,
            s.state >= 0 && s.state <= 4 ? kState[s.state] : "left out", s.nParts,
            hg_fresh(s, frame) ? (frame - s.drawnFrame <= 2 ? "drawn" : "in view") : "not in view");
        n = m > 0 ? n + m : n;
    }
    ReleaseSRWLockShared(&g_hgLock);
    if (!any) _snprintf_s(line + n, sizeof(line) - n, _TRUNCATE, " no hair draws up close yet");
    log_core(line);
}

// The final blit (HookDraw / HookDrawIndexed, after Fox's blit, before the HUD overlays of ours): debug lines (LINES /
// LINES ONLY); the frame counter and status log for every mode.
static void hair_groom_after_blit(ID3D11DeviceContext* ctx)
{
    LONG frame = InterlockedIncrement(&g_hgFrame);
    if (!g_hairStrands || g_hgFailed)
    {
        return;
    }
    if (ctx->GetType() == D3D11_DEVICE_CONTEXT_IMMEDIATE)
    {
        hair_groom_after_execute(ctx);
    }
    hg_log_status(frame);
    if (g_hairStrands > 2)
    {
        return;   // STRANDS: drawn before the combine (hair_strands_before_draw)
    }
    UINT w = 0, h = 0;
    if (!menu_target_size(ctx, &w, &h))
    {
        return;
    }
    ID3D11Device* dev = NULL;
    ctx->GetDevice(&dev);
    if (dev == NULL) return;
    if (!hg_init_lines(dev))
    {
        dev->Release();
        return;
    }
    ID3D11DepthStencilView* dsv = hg_depth_view(dev, w, h);
    hg_prepare(dev, frame - 1, true);
    AcquireSRWLockShared(&g_hgLock);
    int drew = 0;
    for (int k = 0; k < kHgMaxSources; ++k)
    {
        HgSource& s = g_hgSrc[k];
        if (s.state != 4 || s.groom == NULL || !hg_fresh(s, frame - 1) || s.strandSrv == NULL || s.lineSegs == 0) continue;
        // 1. strand points from this frame's cards
        ID3D11ComputeShader* oldCs = NULL;
        ID3D11ShaderResourceView* oldCsSrv[3] = { NULL, NULL, NULL };
        ID3D11UnorderedAccessView* oldCsUav = NULL;
        ID3D11Buffer* oldCsCb = NULL;
        ctx->CSGetShader(&oldCs, NULL, NULL);
        ctx->CSGetShaderResources(0, 3, oldCsSrv);
        ctx->CSGetUnorderedAccessViews(0, 1, &oldCsUav);
        ctx->CSGetConstantBuffers(13, 1, &oldCsCb);
        // hair_groom.hlsl cs_place: t1 strands uint4 (tri, b1, b2, type), t2 points (offset, strand index)
        ID3D11ShaderResourceView* csIn[3] = { g_hgSoSrv, s.strandSrv, s.pointSrv };
        ctx->CSSetShader(g_hgCs, NULL, 0);
        ctx->CSSetShaderResources(0, 3, csIn);
        ctx->CSSetUnorderedAccessViews(0, 1, &s.clipUav, NULL);
        ctx->CSSetConstantBuffers(13, 1, &s.lineCb);
        ctx->Dispatch((s.points + 63) / 64, 1, 1);
        ID3D11UnorderedAccessView* noUav = NULL;
        ctx->CSSetUnorderedAccessViews(0, 1, &noUav, NULL);
        ctx->CSSetShaderResources(0, 3, oldCsSrv);
        ctx->CSSetUnorderedAccessViews(0, 1, &oldCsUav, NULL);
        ctx->CSSetConstantBuffers(13, 1, &oldCsCb);
        ctx->CSSetShader(oldCs, NULL, 0);
        for (int i = 0; i < 3; ++i) if (oldCsSrv[i]) oldCsSrv[i]->Release();
        if (oldCs) oldCs->Release();
        if (oldCsUav) oldCsUav->Release();
        if (oldCsCb) oldCsCb->Release();
        // 2. the lines
        ID3D11VertexShader* oldVs = NULL;
        ID3D11PixelShader* oldPs = NULL;
        ID3D11GeometryShader* oldGs = NULL;
        ID3D11InputLayout* oldIl = NULL;
        D3D11_PRIMITIVE_TOPOLOGY oldTopo = D3D11_PRIMITIVE_TOPOLOGY_UNDEFINED;
        ID3D11ShaderResourceView* oldVsSrv[2] = { NULL, NULL };
        ID3D11BlendState* oldBs = NULL;
        FLOAT oldBf[4];
        UINT oldMask = 0;
        ID3D11DepthStencilState* oldDss = NULL;
        UINT oldRef = 0;
        ID3D11RasterizerState* oldRs = NULL;
        ID3D11RenderTargetView* oldRtv = NULL;
        ID3D11DepthStencilView* oldDsv = NULL;
        D3D11_VIEWPORT oldVp[D3D11_VIEWPORT_AND_SCISSORRECT_OBJECT_COUNT_PER_PIPELINE];
        UINT nvp = D3D11_VIEWPORT_AND_SCISSORRECT_OBJECT_COUNT_PER_PIPELINE;
        ctx->VSGetShader(&oldVs, NULL, NULL);
        ctx->PSGetShader(&oldPs, NULL, NULL);
        ctx->GSGetShader(&oldGs, NULL, NULL);
        ctx->IAGetInputLayout(&oldIl);
        ctx->IAGetPrimitiveTopology(&oldTopo);
        ctx->VSGetShaderResources(0, 2, oldVsSrv);
        ctx->OMGetBlendState(&oldBs, oldBf, &oldMask);
        ctx->OMGetDepthStencilState(&oldDss, &oldRef);
        ctx->RSGetState(&oldRs);
        ctx->OMGetRenderTargets(1, &oldRtv, &oldDsv);
        ctx->RSGetViewports(&nvp, oldVp);
        D3D11_VIEWPORT vp = { 0, 0, (float)w, (float)h, 0, 1 };
        ID3D11ShaderResourceView* vsIn[2] = { s.clipSrv, s.lineSrv };
        ctx->OMSetRenderTargets(1, &oldRtv, dsv);
        ctx->RSSetViewports(1, &vp);
        ctx->RSSetState(g_hgRs);
        ctx->OMSetBlendState(g_hgBs, NULL, 0xffffffff);
        ctx->OMSetDepthStencilState(dsv ? g_hgDss : g_hgDssOff, 0);
        ctx->IASetInputLayout(NULL);
        ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_LINELIST);
        ctx->VSSetShader(g_hgVs, NULL, 0);
        ctx->GSSetShader(NULL, NULL, 0);
        ctx->PSSetShader(g_hgPs, NULL, 0);
        ctx->VSSetShaderResources(0, 2, vsIn);
        ctx->Draw(s.lineSegs * 2, 0);
        ctx->VSSetShaderResources(0, 2, oldVsSrv);
        ctx->OMSetRenderTargets(1, &oldRtv, oldDsv);
        ctx->RSSetViewports(nvp, oldVp);
        ctx->RSSetState(oldRs);
        ctx->OMSetBlendState(oldBs, oldBf, oldMask);
        ctx->OMSetDepthStencilState(oldDss, oldRef);
        ctx->IASetInputLayout(oldIl);
        ctx->IASetPrimitiveTopology(oldTopo);
        ctx->VSSetShader(oldVs, NULL, 0);
        ctx->GSSetShader(oldGs, NULL, 0);
        ctx->PSSetShader(oldPs, NULL, 0);
        for (int i = 0; i < 2; ++i) if (oldVsSrv[i]) oldVsSrv[i]->Release();
        if (oldVs) oldVs->Release();
        if (oldPs) oldPs->Release();
        if (oldGs) oldGs->Release();
        if (oldIl) oldIl->Release();
        if (oldBs) oldBs->Release();
        if (oldDss) oldDss->Release();
        if (oldRs) oldRs->Release();
        if (oldRtv) oldRtv->Release();
        if (oldDsv) oldDsv->Release();
        InterlockedExchange(&s.drawnFrame, frame);
        ++drew;
    }
    ReleaseSRWLockShared(&g_hgLock);
    g_hairStrandsLive = drew > 0;
    dev->Release();
}

// ------------------------------------------------------------------ phase 2: lit strands before Fox's combine
// Everything the lit pass touches, saved before it and put back after (Fox's combine draws right after it).
struct HsSaved
{
    ID3D11RenderTargetView* rtv[8];
    ID3D11DepthStencilView* dsv;
    ID3D11BlendState* bs;
    FLOAT bf[4];
    UINT mask;
    ID3D11DepthStencilState* dss;
    UINT ref;
    ID3D11RasterizerState* rs;
    D3D11_VIEWPORT vp[D3D11_VIEWPORT_AND_SCISSORRECT_OBJECT_COUNT_PER_PIPELINE];
    UINT nvp;
    ID3D11InputLayout* il;
    D3D11_PRIMITIVE_TOPOLOGY topo;
    ID3D11VertexShader* vs;
    ID3D11PixelShader* ps;
    ID3D11GeometryShader* gs;
    ID3D11ComputeShader* cs;
    ID3D11ShaderResourceView *vsSrv[21], *psSrv[21], *csSrv[21];
    ID3D11UnorderedAccessView* csUav[2];
    ID3D11Buffer *vsCb[4], *psCb[4], *csCb[4];   // b10, b11, b12, b13
    ID3D11SamplerState* psSmp;

    void save(ID3D11DeviceContext* c)
    {
        memset(this, 0, sizeof(*this));
        c->OMGetRenderTargets(8, rtv, &dsv);
        c->OMGetBlendState(&bs, bf, &mask);
        c->OMGetDepthStencilState(&dss, &ref);
        c->RSGetState(&rs);
        nvp = D3D11_VIEWPORT_AND_SCISSORRECT_OBJECT_COUNT_PER_PIPELINE;
        c->RSGetViewports(&nvp, vp);
        c->IAGetInputLayout(&il);
        c->IAGetPrimitiveTopology(&topo);
        c->VSGetShader(&vs, NULL, NULL);
        c->PSGetShader(&ps, NULL, NULL);
        c->GSGetShader(&gs, NULL, NULL);
        c->CSGetShader(&cs, NULL, NULL);
        c->VSGetShaderResources(0, 21, vsSrv);
        c->PSGetShaderResources(0, 21, psSrv);
        c->CSGetShaderResources(0, 21, csSrv);
        c->CSGetUnorderedAccessViews(0, 2, csUav);
        c->VSGetConstantBuffers(10, 4, vsCb);
        c->PSGetConstantBuffers(10, 4, psCb);
        c->CSGetConstantBuffers(10, 4, csCb);
        c->PSGetSamplers(0, 1, &psSmp);
    }

    void restore(ID3D11DeviceContext* c)
    {
        ID3D11UnorderedAccessView* none[2] = { NULL, NULL };
        c->CSSetUnorderedAccessViews(0, 2, none, NULL);
        c->OMSetRenderTargets(8, rtv, dsv);
        c->OMSetBlendState(bs, bf, mask);
        c->OMSetDepthStencilState(dss, ref);
        c->RSSetState(rs);
        c->RSSetViewports(nvp, vp);
        c->IASetInputLayout(il);
        c->IASetPrimitiveTopology(topo);
        c->VSSetShader(vs, NULL, 0);
        c->PSSetShader(ps, NULL, 0);
        c->GSSetShader(gs, NULL, 0);
        c->CSSetShader(cs, NULL, 0);
        c->VSSetShaderResources(0, 21, vsSrv);
        c->PSSetShaderResources(0, 21, psSrv);
        c->CSSetShaderResources(0, 21, csSrv);
        c->CSSetUnorderedAccessViews(0, 2, csUav, NULL);
        c->VSSetConstantBuffers(10, 4, vsCb);
        c->PSSetConstantBuffers(10, 4, psCb);
        c->CSSetConstantBuffers(10, 4, csCb);
        c->PSSetSamplers(0, 1, &psSmp);
        IUnknown* all[] = { dsv, bs, dss, rs, il, vs, ps, gs, cs, psSmp };
        for (IUnknown* u : all) if (u) u->Release();
        for (int i = 0; i < 8; ++i) if (rtv[i]) rtv[i]->Release();
        for (int i = 0; i < 21; ++i)
        {
            if (vsSrv[i]) vsSrv[i]->Release();
            if (psSrv[i]) psSrv[i]->Release();
            if (csSrv[i]) csSrv[i]->Release();
        }
        for (int i = 0; i < 2; ++i) if (csUav[i]) csUav[i]->Release();
        for (int i = 0; i < 4; ++i)
        {
            if (vsCb[i]) vsCb[i]->Release();
            if (psCb[i]) psCb[i]->Release();
            if (csCb[i]) csCb[i]->Release();
        }
    }
};

static bool hs_init_shaders(ID3D11Device* dev)
{
    if (g_hsPsCompose != NULL) return true;
    if (g_hsShadersFailed) return false;
    DWORD t0 = GetTickCount();
    struct { const char* entry; const char* target; void** out; } list[] = {
        { "cs_points", "cs_5_0", (void**)&g_hsCsPoints }, { "cs_bounds", "cs_5_0", (void**)&g_hsCsBounds },
        { "cs_bounds_final", "cs_5_0", (void**)&g_hsCsBoundsFinal }, { "cs_skin", "cs_5_0", (void**)&g_hsCsSkin },
        { "vs_dom", "vs_5_0", (void**)&g_hsVsDom }, { "vs_strand", "vs_5_0", (void**)&g_hsVsStrand },
        { "vs_full", "vs_5_0", (void**)&g_hsVsFull }, { "ps_dom_first", "ps_5_0", (void**)&g_hsPsDomFirst },
        { "ps_dom_acc", "ps_5_0", (void**)&g_hsPsDomAcc }, { "ps_strand", "ps_5_0", (void**)&g_hsPsStrand },
        { "ps_compose", "ps_5_0", (void**)&g_hsPsCompose } };
    for (auto& e : list)
    {
        ID3DBlob* b = water_compile_entry("hair_strands.hlsl", e.target, NULL, e.entry);
        if (b == NULL) continue;
        if (e.target[0] == 'c') dev->CreateComputeShader(b->GetBufferPointer(), b->GetBufferSize(), NULL, (ID3D11ComputeShader**)e.out);
        else if (e.target[0] == 'v') dev->CreateVertexShader(b->GetBufferPointer(), b->GetBufferSize(), NULL, (ID3D11VertexShader**)e.out);
        else dev->CreatePixelShader(b->GetBufferPointer(), b->GetBufferSize(), NULL, (ID3D11PixelShader**)e.out);
        b->Release();
    }
    for (auto& e : list)
    {
        if (*e.out == NULL)
        {
            g_hsShadersFailed = 1;
            hg_log("mgsvcs_core: strand hair: hair_strands.hlsl %s did not compile (lit strands off)", e.entry);
            g_hsPsCompose = NULL;
            return false;
        }
    }
    auto blend = [&](D3D11_BLEND src, D3D11_BLEND dst, D3D11_BLEND_OP op, int n, ID3D11BlendState** out) {
        D3D11_BLEND_DESC bl = {};
        for (int i = 0; i < n; ++i)
        {
            D3D11_RENDER_TARGET_BLEND_DESC& r = bl.RenderTarget[i];
            r.BlendEnable = TRUE;
            r.SrcBlend = src; r.DestBlend = dst; r.BlendOp = op;
            r.SrcBlendAlpha = src == D3D11_BLEND_ONE && dst == D3D11_BLEND_INV_SRC_ALPHA ? D3D11_BLEND_ONE : src;
            r.DestBlendAlpha = src == D3D11_BLEND_ONE && dst == D3D11_BLEND_INV_SRC_ALPHA ? D3D11_BLEND_INV_SRC_ALPHA : dst;
            r.BlendOpAlpha = op;
            r.RenderTargetWriteMask = 15;
        }
        dev->CreateBlendState(&bl, out);
    };
    blend(D3D11_BLEND_ONE, D3D11_BLEND_ONE, D3D11_BLEND_OP_MIN, 1, &g_hsBsMin);
    blend(D3D11_BLEND_ONE, D3D11_BLEND_ONE, D3D11_BLEND_OP_ADD, 2, &g_hsBsAdd);
    blend(D3D11_BLEND_ONE, D3D11_BLEND_INV_SRC_ALPHA, D3D11_BLEND_OP_ADD, 1, &g_hsBsOver);
    D3D11_BLEND_DESC none = {};
    none.RenderTarget[0].RenderTargetWriteMask = 15;
    none.RenderTarget[1].RenderTargetWriteMask = 15;
    none.IndependentBlendEnable = FALSE;
    dev->CreateBlendState(&none, &g_hsBsNone);
    D3D11_DEPTH_STENCIL_DESC dd = {};
    dev->CreateDepthStencilState(&dd, &g_hsDssOff);
    D3D11_RASTERIZER_DESC rd = {};
    rd.FillMode = D3D11_FILL_SOLID;
    rd.CullMode = D3D11_CULL_NONE;
    rd.DepthClipEnable = FALSE;
    dev->CreateRasterizerState(&rd, &g_hsRs);
    D3D11_SAMPLER_DESC sd = {};
    sd.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
    sd.AddressU = sd.AddressV = sd.AddressW = D3D11_TEXTURE_ADDRESS_WRAP;
    sd.MaxLOD = D3D11_FLOAT32_MAX;
    dev->CreateSamplerState(&sd, &g_hsLinear);
    D3D11_BUFFER_DESC cb = { 16 * 24, D3D11_USAGE_DEFAULT, D3D11_BIND_CONSTANT_BUFFER, 0, 0, 0 };
    dev->CreateBuffer(&cb, NULL, &g_hsSceneCopy);
    cb.ByteWidth = 16 * 9;
    dev->CreateBuffer(&cb, NULL, &g_hsLightCopy);
    hg_log("mgsvcs_core: strand hair: lit strand shaders ready (%lu ms)", GetTickCount() - t0);
    return g_hsBsMin && g_hsBsAdd && g_hsBsOver && g_hsBsNone && g_hsDssOff && g_hsRs && g_hsLinear && g_hsSceneCopy &&
           g_hsLightCopy;
}

// Screen-sized targets for Fox's light buffers' size and format: the light before the sun, copies of the diffuse and
// specular light, the strands (premultiplied HDR colour + coverage), the hair's opacity at the surface; the deep opacity map.
static bool hs_init_targets(ID3D11Device* dev, ID3D11Resource* ld)
{
    ID3D11Texture2D* t = NULL;
    D3D11_TEXTURE2D_DESC td = {};
    if (ld == NULL || FAILED(ld->QueryInterface(__uuidof(ID3D11Texture2D), reinterpret_cast<void**>(&t))) || t == NULL)
        return false;
    t->GetDesc(&td);
    t->Release();
    if (g_hsAmbTex != NULL && td.Width == g_hsW && td.Height == g_hsH) return true;
    IUnknown** list[] = { (IUnknown**)&g_hsAmbTex, (IUnknown**)&g_hsLdTex, (IUnknown**)&g_hsLsTex, (IUnknown**)&g_hsHairTex,
        (IUnknown**)&g_hsSkinTex, (IUnknown**)&g_hsAmbSrv, (IUnknown**)&g_hsLdSrv, (IUnknown**)&g_hsLsSrv,
        (IUnknown**)&g_hsHairSrv, (IUnknown**)&g_hsSkinSrv, (IUnknown**)&g_hsHairRtv, (IUnknown**)&g_hsSkinUav };
    for (IUnknown** p : list) hg_rel(p);
    D3D11_TEXTURE2D_DESC cd = td;
    cd.MipLevels = 1;
    cd.ArraySize = 1;
    cd.SampleDesc.Count = 1;
    cd.SampleDesc.Quality = 0;
    cd.Usage = D3D11_USAGE_DEFAULT;
    cd.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    cd.CPUAccessFlags = 0;
    cd.MiscFlags = 0;
    D3D11_SHADER_RESOURCE_VIEW_DESC sd = {};
    sd.Format = DXGI_FORMAT_R16G16B16A16_FLOAT;   // Fox's light buffers: R16G16B16A16_TYPELESS (recon 2026-10-16)
    sd.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
    sd.Texture2D.MipLevels = 1;
    bool ok = true;
    ok &= SUCCEEDED(dev->CreateTexture2D(&cd, NULL, &g_hsAmbTex)) && SUCCEEDED(dev->CreateShaderResourceView(g_hsAmbTex, &sd, &g_hsAmbSrv));
    ok &= SUCCEEDED(dev->CreateTexture2D(&cd, NULL, &g_hsLdTex)) && SUCCEEDED(dev->CreateShaderResourceView(g_hsLdTex, &sd, &g_hsLdSrv));
    ok &= SUCCEEDED(dev->CreateTexture2D(&cd, NULL, &g_hsLsTex)) && SUCCEEDED(dev->CreateShaderResourceView(g_hsLsTex, &sd, &g_hsLsSrv));
    D3D11_TEXTURE2D_DESC hd = cd;
    hd.Format = DXGI_FORMAT_R16G16B16A16_FLOAT;
    hd.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET;
    ok &= SUCCEEDED(dev->CreateTexture2D(&hd, NULL, &g_hsHairTex)) && SUCCEEDED(dev->CreateShaderResourceView(g_hsHairTex, NULL, &g_hsHairSrv)) &&
          SUCCEEDED(dev->CreateRenderTargetView(g_hsHairTex, NULL, &g_hsHairRtv));
    hd.Format = DXGI_FORMAT_R32_FLOAT;
    hd.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS;
    ok &= SUCCEEDED(dev->CreateTexture2D(&hd, NULL, &g_hsSkinTex)) && SUCCEEDED(dev->CreateShaderResourceView(g_hsSkinTex, NULL, &g_hsSkinSrv)) &&
          SUCCEEDED(dev->CreateUnorderedAccessView(g_hsSkinTex, NULL, &g_hsSkinUav));
    if (g_hsDomTex[0] == NULL)
    {
        D3D11_TEXTURE2D_DESC dm = {};
        dm.Width = dm.Height = kHgDomRes;
        dm.MipLevels = dm.ArraySize = 1;
        dm.SampleDesc.Count = 1;
        dm.Usage = D3D11_USAGE_DEFAULT;
        dm.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET;
        for (int i = 0; i < 3; ++i)
        {
            dm.Format = i == 0 ? DXGI_FORMAT_R32_FLOAT : DXGI_FORMAT_R16G16B16A16_FLOAT;
            ok &= SUCCEEDED(dev->CreateTexture2D(&dm, NULL, &g_hsDomTex[i])) &&
                  SUCCEEDED(dev->CreateShaderResourceView(g_hsDomTex[i], NULL, &g_hsDomSrv[i])) &&
                  SUCCEEDED(dev->CreateRenderTargetView(g_hsDomTex[i], NULL, &g_hsDomRtv[i]));
        }
    }
    g_hsW = td.Width;
    g_hsH = td.Height;
    if (!ok) hg_log("mgsvcs_core: strand hair: screen targets could not be made (%ux%u)", td.Width, td.Height);
    return ok;
}

// A render target view of one of Fox's light buffers (cached per resource).
static ID3D11RenderTargetView* hs_fox_rtv(ID3D11Device* dev, ID3D11Resource* r, ID3D11Resource** cachedRes,
    ID3D11RenderTargetView** cachedRtv)
{
    if (r != *cachedRes)
    {
        hg_rel((IUnknown**)cachedRtv);
        hg_rel((IUnknown**)cachedRes);
        D3D11_RENDER_TARGET_VIEW_DESC rd = {};
        rd.Format = DXGI_FORMAT_R16G16B16A16_FLOAT;
        rd.ViewDimension = D3D11_RTV_DIMENSION_TEXTURE2D;
        if (r != NULL && SUCCEEDED(dev->CreateRenderTargetView(r, &rd, cachedRtv)))
        {
            *cachedRes = r;
            r->AddRef();
        }
    }
    return *cachedRtv;
}

// A constant buffer's bound range (b2 / b3 at the sun pass; Fox may bind them as ranges) copied into ours.
static void hs_copy_cb(ID3D11DeviceContext* ctx, UINT slot, ID3D11Buffer* dst, UINT rows)
{
    ID3D11Buffer* src = NULL;
    UINT first = 0, num = 0;
    ID3D11DeviceContext1* c1 = NULL;
    if (SUCCEEDED(ctx->QueryInterface(__uuidof(ID3D11DeviceContext1), reinterpret_cast<void**>(&c1))) && c1)
    {
        c1->PSGetConstantBuffers1(slot, 1, &src, &first, &num);
        c1->Release();
    }
    else
    {
        ctx->PSGetConstantBuffers(slot, 1, &src);
    }
    if (src == NULL) return;
    D3D11_BUFFER_DESC bd = {};
    src->GetDesc(&bd);
    UINT from = first * 16;
    if (from + rows * 16 <= bd.ByteWidth)
    {
        D3D11_BOX box = { from, 0, 0, from + rows * 16, 1, 1 };
        ctx->CopySubresourceRegion(dst, 0, 0, 0, 0, src, 0, &box);
    }
    src->Release();
}

// At Fox's combine in a frame without its sun pass (the helicopter, interiors): its diffuse / specular light inputs
// (t9 / t10, recon 2026-10-16) as the strands' light (all of it ambient, no sun) and as the targets they go into.
static bool hs_light_at_combine(ID3D11DeviceContext* ctx, ID3D11Device* dev)
{
    ID3D11ShaderResourceView* srv[2] = { NULL, NULL };
    ctx->PSGetShaderResources(9, 2, srv);
    ID3D11Resource *ld = NULL, *ls = NULL;
    if (srv[0]) srv[0]->GetResource(&ld);
    if (srv[1]) srv[1]->GetResource(&ls);
    bool ok = ld != NULL && ls != NULL;
    if (ok)
    {
        ID3D11Texture2D* t = NULL;
        D3D11_TEXTURE2D_DESC td = {};
        ok = SUCCEEDED(ld->QueryInterface(__uuidof(ID3D11Texture2D), reinterpret_cast<void**>(&t))) && t != NULL;
        if (t) { t->GetDesc(&td); t->Release(); }
        ok = ok && (td.Format == DXGI_FORMAT_R16G16B16A16_TYPELESS || td.Format == DXGI_FORMAT_R16G16B16A16_FLOAT) &&
             hs_init_targets(dev, ld);
    }
    if (ok)
    {
        ctx->CopyResource(g_hsAmbTex, ld);
        ok = hs_fox_rtv(dev, ld, &g_hsFoxLd, &g_hsFoxLdRtv) != NULL && hs_fox_rtv(dev, ls, &g_hsFoxLs, &g_hsFoxLsRtv) != NULL;
    }
    for (int i = 0; i < 2; ++i) if (srv[i]) srv[i]->Release();
    if (ld) ld->Release();
    if (ls) ls->Release();
    if (ok && InterlockedIncrement(&g_hsNoSunLogged) == 1)
    {
        hg_log("mgsvcs_core: strand hair: a frame without Fox's sun pass (helicopter / interior): strands lit by the light at their roots");
    }
    return ok;
}

// HookDraw, before every Fox draw (lit strands only): at Fox's sun pass, the diffuse light before the sun and the sun's
// constants; at Fox's lighting combine, the strands into its light inputs.
static void hair_strands_before_draw(ID3D11DeviceContext* ctx)
{
    if (g_hairStrands != 3 || g_hgFailed || g_hsShadersFailed || t_lastPsCtx != ctx || t_lastPs == NULL)
    {
        return;
    }
    const bool sun = t_lastPs == g_hsSunPs[0] || t_lastPs == g_hsSunPs[1];
    const bool combine = t_lastPs == g_hsCombinePs;
    if (!sun && !combine)
    {
        return;
    }
    const LONG frame = g_hgFrame;
    bool anyReady = false;
    AcquireSRWLockShared(&g_hgLock);
    for (int k = 0; k < kHgMaxSources; ++k) anyReady |= g_hgSrc[k].state == 4 && hg_fresh(g_hgSrc[k], frame);
    ReleaseSRWLockShared(&g_hgLock);
    if (!anyReady)
    {
        return;
    }
    ID3D11Device* dev = NULL;
    ctx->GetDevice(&dev);
    if (dev == NULL) return;
    if (!hs_init_shaders(dev))
    {
        dev->Release();
        return;
    }
    if (sun)
    {
        if (g_hsSunFrame != frame)   // the first sun draw of the frame: before any sun light is in
        {
            ID3D11RenderTargetView* rtv[2] = { NULL, NULL };
            ctx->OMGetRenderTargets(2, rtv, NULL);
            ID3D11Resource *ld = NULL, *ls = NULL;
            if (rtv[0]) rtv[0]->GetResource(&ld);
            if (rtv[1]) rtv[1]->GetResource(&ls);
            if (ld != NULL && ls != NULL && hs_init_targets(dev, ld))
            {
                ctx->CopyResource(g_hsAmbTex, ld);
                hs_copy_cb(ctx, 2, g_hsSceneCopy, 24);
                hs_copy_cb(ctx, 3, g_hsLightCopy, 9);
                hs_fox_rtv(dev, ld, &g_hsFoxLd, &g_hsFoxLdRtv);
                hs_fox_rtv(dev, ls, &g_hsFoxLs, &g_hsFoxLsRtv);
                InterlockedExchange(&g_hsSunFrame, frame);
            }
            for (int i = 0; i < 2; ++i) if (rtv[i]) rtv[i]->Release();
            if (ld) ld->Release();
            if (ls) ls->Release();
        }
        dev->Release();
        return;
    }
    // the combine: once a frame, with this frame's light before the sun (or, with no sun pass this frame, all its light)
    if (g_hsLitFrame == frame)
    {
        dev->Release();
        return;
    }
    const bool noSun = g_hsSunFrame != frame;
    if ((noSun && !hs_light_at_combine(ctx, dev)) || g_hsFoxLdRtv == NULL || g_hsFoxLsRtv == NULL)
    {
        dev->Release();
        return;
    }
    ID3D11ShaderResourceView* depthSrv = NULL;
    ctx->PSGetShaderResources(11, 1, &depthSrv);   // Fox's depth (combine t11, recon 2026-10-16)
    if (depthSrv == NULL)
    {
        dev->Release();
        return;
    }
    InterlockedExchange(&g_hsLitFrame, frame);
    HsSaved saved;
    saved.save(ctx);
    ctx->CopyResource(g_hsLdTex, g_hsFoxLd);
    ctx->CopyResource(g_hsLsTex, g_hsFoxLs);
    const float zero[4] = { 0, 0, 0, 0 }, far_[4] = { 1e9f, 1e9f, 1e9f, 1e9f };
    ctx->ClearRenderTargetView(g_hsHairRtv, zero);
    ctx->ClearUnorderedAccessViewFloat(g_hsSkinUav, zero);
    ID3D11RenderTargetView* noRtv[8] = {};
    ID3D11ShaderResourceView* noSrv[21] = {};
    ID3D11UnorderedAccessView* noUav[2] = { NULL, NULL };
    ctx->OMSetRenderTargets(8, noRtv, NULL);
    ctx->PSSetShaderResources(0, 21, noSrv);
    ctx->VSSetShaderResources(0, 21, noSrv);
    ctx->GSSetShader(NULL, NULL, 0);
    ctx->IASetInputLayout(NULL);
    ctx->RSSetState(g_hsRs);
    ctx->OMSetDepthStencilState(g_hsDssOff, 0);
    ID3D11Buffer* sunCbs[2] = { g_hsSceneCopy, g_hsLightCopy };
    ctx->VSSetConstantBuffers(10, 2, sunCbs);
    ctx->PSSetConstantBuffers(10, 2, sunCbs);
    ctx->CSSetConstantBuffers(10, 2, sunCbs);
    ctx->PSSetSamplers(0, 1, &g_hsLinear);
    int drew = 0;
    UINT segsDrawn = 0;
    hg_prepare(dev, frame, false);
    AcquireSRWLockShared(&g_hgLock);
    for (int k = 0; k < kHgMaxSources; ++k)
    {
        HgSource& s = g_hgSrc[k];
        if (s.state != 4 || s.groom == NULL || !hg_fresh(s, frame) || s.strandSrv == NULL) continue;
        struct Cb
        {
            UINT n[4];
            float scr[4], sun[4], sunRgb[4], k0[4], k1[4], k2[4], k3[4], k4[4], k5[4];
        } cbv = {
            { s.points, s.tris, s.segs, (UINT)k * kHgRegionTris },
            { (float)g_hsW, (float)g_hsH, 1.0f / g_hsW, 1.0f / g_hsH },
            { 0, 1, 0, 0 }, { 0, 0, 0, 1 },
            { kHgOpacity, kHgShadow, kHgAo, kHgSpec },
            { kHgSpecExp, kHgSecond, kHgMs, kHgRoot },
            { kHgTip, kHgGlint, kHgWidth, g_hairStrandUndercoat ? kHgDepthTolCards : kHgDepthTol },
            { kHgNearSkin, (float)kHgDomRes, kHgTipWidth, kHgLockVary },
            { s.srmMean, 0.0f, 3.0f, noSun ? 0.0f : 1.0f },   // shine mask mean, debug off, (sculpted mip), the game's sun
                                                              // (0: g_sun / g_sunRgb above, no sun light)
            { kHgSkinShadow, kHgSkinAo, 0, 0 } };
        ctx->UpdateSubresource(s.cb, 0, NULL, &cbv, 0, 0);
        ctx->CSSetConstantBuffers(13, 1, &s.cb);
        ctx->VSSetConstantBuffers(13, 1, &s.cb);
        ctx->PSSetConstantBuffers(13, 1, &s.cb);
        // 1. strand points from this frame's cards
        ID3D11ShaderResourceView* c1[6] = { NULL, NULL, NULL, s.strandSrv, g_hgSoSrv, s.pointSrv };
        ID3D11UnorderedAccessView* u1[2] = { s.viewUav, s.clipUav };
        ctx->CSSetShaderResources(0, 6, c1);
        ctx->CSSetUnorderedAccessViews(0, 2, u1, NULL);
        ctx->CSSetShader(g_hsCsPoints, NULL, 0);
        ctx->Dispatch((s.points + 63) / 64, 1, 1);
        ctx->CSSetUnorderedAccessViews(0, 2, noUav, NULL);
        ctx->CSSetShaderResources(0, 21, noSrv);
        // 2. the groom's extent across the sun
        ID3D11UnorderedAccessView* u2[2] = { s.rawUav, s.boundsUav };
        ctx->CSSetShaderResources(0, 1, &s.viewSrv);
        ctx->CSSetUnorderedAccessViews(0, 2, u2, NULL);
        ctx->CSSetShader(g_hsCsBounds, NULL, 0);
        ctx->Dispatch((s.points / 16 + 64) / 64, 1, 1);
        ctx->CSSetShader(g_hsCsBoundsFinal, NULL, 0);
        ctx->Dispatch(1, 1, 1);
        ctx->CSSetUnorderedAccessViews(0, 2, noUav, NULL);
        ctx->CSSetShaderResources(0, 21, noSrv);
        // 3. deep opacity map
        D3D11_VIEWPORT dvp = { 0, 0, (float)kHgDomRes, (float)kHgDomRes, 0, 1 };
        ctx->ClearRenderTargetView(g_hsDomRtv[0], far_);
        ctx->ClearRenderTargetView(g_hsDomRtv[1], zero);
        ctx->ClearRenderTargetView(g_hsDomRtv[2], zero);
        ID3D11ShaderResourceView* vsIn[7] = { s.viewSrv, s.segSrv, s.boundsSrv, s.strandSrv, g_hgSoSrv, s.pointSrv, s.clipSrv };
        ctx->VSSetShaderResources(0, 7, vsIn);
        ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_LINELIST);
        ctx->RSSetViewports(1, &dvp);
        ctx->VSSetShader(g_hsVsDom, NULL, 0);
        ctx->OMSetRenderTargets(1, &g_hsDomRtv[0], NULL);
        ctx->OMSetBlendState(g_hsBsMin, NULL, 0xffffffff);
        ctx->PSSetShader(g_hsPsDomFirst, NULL, 0);
        ctx->Draw(s.segs * 2, 0);
        ctx->OMSetRenderTargets(2, &g_hsDomRtv[1], NULL);
        ctx->PSSetShaderResources(11, 1, &g_hsDomSrv[0]);
        ctx->OMSetBlendState(g_hsBsAdd, NULL, 0xffffffff);
        ctx->PSSetShader(g_hsPsDomAcc, NULL, 0);
        ctx->Draw(s.segs * 2, 0);
        ctx->OMSetRenderTargets(8, noRtv, NULL);
        // 4. the lit strands
        D3D11_VIEWPORT vp = { 0, 0, (float)g_hsW, (float)g_hsH, 0, 1 };
        ID3D11ShaderResourceView* psIn[16] = { NULL, NULL, s.boundsSrv, NULL, g_hgSoSrv, NULL, NULL, s.srv[0], s.srv[1], s.srv[2],
            depthSrv, g_hsDomSrv[0], g_hsDomSrv[1], g_hsDomSrv[2], g_hsAmbSrv, g_hsLdSrv };
        ID3D11ShaderResourceView* vsLight[2] = { g_hsAmbSrv, g_hsLdSrv };
        ctx->VSSetShaderResources(14, 2, vsLight);
        ctx->PSSetShaderResources(0, 16, psIn);
        ctx->RSSetViewports(1, &vp);
        ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        ctx->OMSetRenderTargets(1, &g_hsHairRtv, NULL);
        ctx->OMSetBlendState(g_hsBsOver, NULL, 0xffffffff);
        ctx->VSSetShader(g_hsVsStrand, NULL, 0);
        ctx->PSSetShader(g_hsPsStrand, NULL, 0);
        ctx->Draw(s.segs * 6, 0);
        ctx->OMSetRenderTargets(8, noRtv, NULL);
        ctx->PSSetShaderResources(0, 21, noSrv);
        ctx->VSSetShaderResources(0, 21, noSrv);
        // 5. the hair's opacity toward the sun at the frame's own surface (added up over characters)
        ID3D11ShaderResourceView* c5[14] = { NULL, NULL, s.boundsSrv, NULL, g_hgSoSrv, NULL, NULL, NULL, NULL, NULL, depthSrv,
            g_hsDomSrv[0], g_hsDomSrv[1], g_hsDomSrv[2] };
        ctx->CSSetShaderResources(0, 14, c5);
        ctx->CSSetUnorderedAccessViews(0, 1, &g_hsSkinUav, NULL);
        ctx->CSSetShader(g_hsCsSkin, NULL, 0);
        ctx->Dispatch((g_hsW + 7) / 8, (g_hsH + 7) / 8, 1);
        ctx->CSSetUnorderedAccessViews(0, 2, noUav, NULL);
        ctx->CSSetShaderResources(0, 21, noSrv);
        InterlockedExchange(&s.drawnFrame, frame);
        ++drew;
        segsDrawn += s.segs;
    }
    ReleaseSRWLockShared(&g_hgLock);
    if (drew > 0)
    {
        // 6. the strands into Fox's diffuse and specular light (its combine fogs, exposes and tonemaps them)
        D3D11_VIEWPORT vp = { 0, 0, (float)g_hsW, (float)g_hsH, 0, 1 };
        ID3D11RenderTargetView* out[2] = { g_hsFoxLdRtv, g_hsFoxLsRtv };
        ID3D11ShaderResourceView* in[21] = {};
        in[14] = g_hsAmbSrv;
        in[15] = g_hsLdSrv;
        in[18] = g_hsLsSrv;
        in[19] = g_hsHairSrv;
        in[20] = g_hsSkinSrv;
        ctx->OMSetRenderTargets(2, out, NULL);
        ctx->PSSetShaderResources(0, 21, in);
        ctx->RSSetViewports(1, &vp);
        ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        ctx->OMSetBlendState(g_hsBsNone, NULL, 0xffffffff);
        ctx->VSSetShader(g_hsVsFull, NULL, 0);
        ctx->PSSetShader(g_hsPsCompose, NULL, 0);
        ctx->Draw(3, 0);
    }
    saved.restore(ctx);
    depthSrv->Release();
    dev->Release();
    g_hairStrandsLive = drew > 0;
    if (drew > 0 && (InterlockedIncrement(&g_hsLitLogged) == 1 || (frame % 3600) == 0))
    {
        hg_log("mgsvcs_core: strand hair: lit strands drawn, %d character(s), %u segments, %ux%u", drew, segsDrawn, g_hsW, g_hsH);
    }
}

// ------------------------------------------------------------------ developer tools (archived)
// Archived 2026-10-17 (human: "that's not working properly, archive everything hair related"; ADR-0052 amendment 2):
// out of the end-user menu, [hair] enable = 0 by default. With enable = 1 (restart) every hair switch is here, all off.
static void hair_menu_section(void)
{
    if (!hair_armed())
    {
        menu_off_note("[hair] enable = 1");
        return;
    }
    menu_about("Archived 2026-10-17: not good enough yet. Soft edges and highlights change the game's hair cards (ADR-0048 / "
        "0049); strand hair grows real strands from them (ADR-0052): LINES draws debug lines, STRANDS lights them (only "
        "where Fox's sun pass runs, plus a no-sun fallback). Plan: analysis/hair_strands_plan.md.",
        "Nothing by default: kept for later work.");
    menu_live_toggle("Soft hair edges (needs DLAA)##hair", &g_hairSoftEdges);
    ImGui::SliderFloat("Edge softness##hair", &g_hairSoftness, 0.0f, 1.0f, "%.2f");
    ImGui::SliderFloat("Thickness cut##hair", &g_hairCut, 0.05f, 0.5f, "%.2f");
    menu_live_toggle("Hair highlights (our hair shader)##hair", &g_hairLook);
    ImGui::SliderFloat("Highlight strength##hair", &g_hairGain, 0.0f, 3.0f, "%.2f");
    ImGui::SliderFloat("Second highlight##hair", &g_hairSecond, 0.0f, 1.0f, "%.2f");
    menu_live_toggle("Backlight glow##hair", &g_hairGlowOn);
    ImGui::SliderFloat("Glow strength##hair", &g_hairGlow, 0.0f, 1.0f, "%.2f");
    ImGui::SliderFloat("Glow sharpness##hair", &g_hairGlowPow, 1.0f, 12.0f, "%.1f");
    if (g_hairShadeFailed)
    {
        ImGui::TextDisabled("Our hair shader failed to build: see mgsvcs_core.log.");
    }
    static const char* const kModes[] = { "Off", "Lines", "Lines only", "Strands" };
    int mode = g_hairStrands;
    if (ImGui::Combo("Strand hair##hair", &mode, kModes, 4))
    {
        g_hairStrands = mode < 0 ? 0 : (mode > 3 ? 3 : mode);
    }
    menu_live_toggle("Game's hair under the lit strands##hair", &g_hairStrandUndercoat);
    if (g_hgFailed)
    {
        ImGui::TextDisabled("Strand hair failed: see mgsvcs_core.log (lines \"strand hair\").");
    }
}
