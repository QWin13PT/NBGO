// MGSV-CS strand hair, phase 1 (analysis/hair_strands_plan.md): Snake's groom, attached to his hair cards, drawn as debug
// lines. Included once in mgsvcs_core.cpp after the feature headers (uses log_core, cs_compile, g_origCreatePs,
// t_lastPs*, g_mainDepth, menu_target_size, DrawIndexedFn, hair_is_fox_ps / g_hairStrands from mgsvcs_hair.h).
//
// Per frame, at each of Snake's three hair draws (fox3ddf_hair_ps; told apart from other characters' hair by their
// index counts, one entry per known hair mesh in kHgMeshes: 585 / 1605 / 1248 in the materials captures, 621 / 1677 / 2016
// in the bike captures of 2026-10-14, same texture): the same draw once more with our geometry shader
// (shaders/custom/hair_groom.hlsl gs_so) streaming the cards out in view space into a fixed slot of one buffer, in the
// bake's triangle order. Once (the first time the test is on, and again when his hair mesh changes): that buffer and the
// hair texture's mip 0 are read back on the immediate context and the groom is baked on a worker thread
// (mgsvcs_hairgroom_bake.h, ~2 s). Then, at the final blit: cs_place rebuilds every strand point from this frame's cards,
// and every Nth strand is drawn as a line, depth-tested against the frame (reversed-Z). Nothing derived from the game's
// data leaves memory. Up close only: further away Fox draws his hair with another shader (no hair draws to attach to).

#include <atomic>
#include <thread>
#include "mgsvcs_hairgroom_bake.h"
#include "mgsvcs_hairgroom_types.h"

static const int kHgSoFloats = 23;   // hair_groom.hlsl SoVertex
static const UINT kHgSoStride = kHgSoFloats * 4;
static const int kHgMaxMeshes = 4;
static_assert(kHgMeshCount <= kHgMaxMeshes, "more hair meshes than kHgMaxMeshes");

static SRWLOCK g_hgLock = SRWLOCK_INIT;
static ID3D11GeometryShader* g_hgGs = NULL;
static ID3D11Buffer* g_hgSo = NULL;
static ID3D11ShaderResourceView* g_hgSoSrv = NULL;
static ID3D11Resource* g_hgTex = NULL;            // Fox's hair texture (t0 at Snake's hair draw), AddRef'd
static volatile LONG g_hgSlotFrame[kHgMaxMeshes][3] = {   // per known mesh, the blit frame each draw was last streamed out in
    { -100, -100, -100 }, { -100, -100, -100 }, { -100, -100, -100 }, { -100, -100, -100 } };
static volatile LONG g_hgFrame = 0;               // counted at the final blit
static volatile int g_hgFailed = 0;
static int g_hgState = 0;                         // 0 waiting for cards, 1 read-back copies issued, 2 baking, 3 ready, -1 failed
static int g_hgMesh = -1;                         // the known mesh (kHgMeshes) being read back / baked / drawn
static int g_hgOtherFrames = 0;                   // blits in a row with another known mesh drawn instead (-> bake again)
static volatile LONG g_hgUnknown[8];              // index counts of hair-shader draws that match no known mesh (log)
static volatile LONG g_hgUnknownFrame = -100;
static DWORD g_hgWaitLogTick = 0;
static volatile int g_hairStrandsLive = 0;        // the lines were drawn at the last blit (LINES ONLY hides his cards then)
static ID3D11Buffer* g_hgSoStage = NULL;
static ID3D11Texture2D* g_hgTexStage = NULL;
static std::atomic<int> g_hgBakeDone(0);          // 1 ok, -1 failed
static HgGroom* g_hgGroom = NULL;
static std::string g_hgWhy;
static double g_hgBakeMs = 0;
static ID3D11ComputeShader* g_hgCs = NULL;
static ID3D11VertexShader* g_hgVs = NULL;
static ID3D11PixelShader* g_hgPs = NULL;
static ID3D11Buffer* g_hgCb = NULL;
static ID3D11ShaderResourceView* g_hgStrandSrv = NULL;
static ID3D11ShaderResourceView* g_hgPointSrv = NULL;
static ID3D11ShaderResourceView* g_hgClipSrv = NULL;
static ID3D11UnorderedAccessView* g_hgClipUav = NULL;
static ID3D11ShaderResourceView* g_hgSegSrv = NULL;
static UINT g_hgPoints = 0, g_hgSegs = 0;
static int g_hgSegEvery = 0;                      // the line spacing the segment list was built for
static ID3D11DepthStencilState* g_hgDss = NULL;
static ID3D11DepthStencilState* g_hgDssOff = NULL;
static ID3D11BlendState* g_hgBs = NULL;
static ID3D11RasterizerState* g_hgRs = NULL;
static ID3D11DepthStencilView* g_hgDsv = NULL;
static ID3D11Resource* g_hgDsvRes = NULL;
static LONG g_hgLogged = 0;

static UINT hg_tris_max(void)
{
    int n = 0;
    for (int m = 0; m < kHgMeshCount; ++m)
    {
        n = kHgMeshes[m].tris > n ? kHgMeshes[m].tris : n;
    }
    return (UINT)n;
}

// The first triangle of draw `slot` of mesh m in the stream-out buffer (the bake's triangle order: the draws in turn).
static UINT hg_tri_start(int m, int slot)
{
    UINT t = 0;
    for (int i = 0; i < slot; ++i)
    {
        t += kHgMeshes[m].idx[i] / 3;
    }
    return t;
}

// Which known mesh and which of its draws an index count is (-1: none).
static int hg_slot(UINT count, int* mesh)
{
    for (int m = 0; m < kHgMeshCount; ++m)
    {
        for (int i = 0; i < 3; ++i)
        {
            if (kHgMeshes[m].idx[i] == count)
            {
                *mesh = m;
                return i;
            }
        }
    }
    return -1;
}

// The known mesh whose three draws were all streamed out in the last two frames (-1: none).
static int hg_fresh_mesh(LONG frame)
{
    for (int m = 0; m < kHgMeshCount; ++m)
    {
        if (frame - g_hgSlotFrame[m][0] <= 2 && frame - g_hgSlotFrame[m][1] <= 2 && frame - g_hgSlotFrame[m][2] <= 2)
        {
            return m;
        }
    }
    return -1;
}

static void hg_note_unknown(UINT count)
{
    InterlockedExchange(&g_hgUnknownFrame, g_hgFrame);
    for (int i = 0; i < 8; ++i)
    {
        LONG v = g_hgUnknown[i];
        if (v == (LONG)count)
        {
            return;
        }
        if (v == 0 && InterlockedCompareExchange(&g_hgUnknown[i], (LONG)count, 0) == 0)
        {
            return;
        }
    }
}

static void hg_fail(const char* why)
{
    g_hgFailed = 1;
    g_hgState = -1;
    char line[256];
    sprintf_s(line, sizeof(line), "mgsvcs_core: strand hair test off: %s", why);
    log_core(line);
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
        ID3DBlob* blob = NULL;
        D3D11_SO_DECLARATION_ENTRY decl[7] = {
            { 0, "VPOS", 0, 0, 3, 0 }, { 0, "UV", 0, 0, 2, 0 }, { 0, "NRM", 0, 0, 3, 0 }, { 0, "BIN", 0, 0, 3, 0 },
            { 0, "PR", 0, 0, 4, 0 }, { 0, "PR", 1, 0, 4, 0 }, { 0, "PR", 2, 0, 4, 0 } };
        UINT stride = kHgSoStride;
        blob = water_compile_entry("hair_groom.hlsl", "gs_5_0", NULL, "gs_so");
        if (blob == NULL ||
            FAILED(dev->CreateGeometryShaderWithStreamOutput(blob->GetBufferPointer(), blob->GetBufferSize(), decl, 7,
                &stride, 1, D3D11_SO_NO_RASTERIZED_STREAM, NULL, &g_hgGs)))
        {
            g_hgGs = NULL;
        }
        if (blob != NULL)
        {
            blob->Release();
        }
        D3D11_BUFFER_DESC bd = {};
        bd.ByteWidth = hg_tris_max() * 3 * kHgSoStride;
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
        log_core("mgsvcs_core: strand hair test: capturing Snake's hair cards");
    }
    ReleaseSRWLockExclusive(&g_hgLock);
    return g_hgGs != NULL && g_hgSo != NULL;
}

// HookDrawIndexed, before one of Fox's draws: LINES ONLY leaves out Snake's own hair draws (the baked mesh; other
// characters keep theirs) while the lines are drawn. They are still streamed out after (hair_groom_after_draw).
static int hair_groom_skip_draw(ID3D11DeviceContext* ctx, UINT count)
{
    if (g_hairStrands != 2 || !g_hairStrandsLive || g_hgMesh < 0 || t_lastPsCtx != ctx || !hair_is_fox_ps(t_lastPs))
    {
        return 0;
    }
    int mesh = -1;
    return hg_slot(count, &mesh) >= 0 && mesh == g_hgMesh;
}

// HookDrawIndexed, right after one of Fox's draws (still inside its jitter scope, so the clip positions and m_projection
// are this frame's): Snake's hair draws are drawn once more into their slot of the stream-out buffer.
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
    int mesh = -1;
    int slot = hg_slot(count, &mesh);
    if (slot < 0)
    {
        hg_note_unknown(count);   // another character's hair, or Snake in a hair mesh we have no table for (log)
        return;
    }
    ID3D11Device* dev = NULL;
    ctx->GetDevice(&dev);
    if (dev == NULL)
    {
        return;
    }
    int ok = hg_init_capture(dev);
    dev->Release();
    if (!ok)
    {
        return;
    }
    if (g_hgTex == NULL)
    {
        ID3D11ShaderResourceView* srv = NULL;
        ctx->PSGetShaderResources(0, 1, &srv);
        if (srv != NULL)
        {
            ID3D11Resource* r = NULL;
            srv->GetResource(&r);
            if (r != NULL && InterlockedCompareExchangePointer(reinterpret_cast<void* volatile*>(&g_hgTex), r, NULL) != NULL)
            {
                r->Release();
            }
            srv->Release();
        }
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
    UINT off = hg_tri_start(mesh, slot) * 3 * kHgSoStride;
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
    InterlockedExchange(&g_hgSlotFrame[mesh][slot], g_hgFrame);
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

// Immediate context, after a command list ran (and at the blit when that is on the immediate context): read-back and bake.
static void hair_groom_after_execute(ID3D11DeviceContext* imm)
{
    if (!g_hairStrands || g_hgFailed || g_hgState == 3 || imm->GetType() != D3D11_DEVICE_CONTEXT_IMMEDIATE)
    {
        return;
    }
    if (g_hgState == 2)
    {
        int done = g_hgBakeDone.load();
        if (done == 0)
        {
            return;
        }
        if (done < 0 || g_hgGroom == NULL)
        {
            hg_fail(g_hgWhy.empty() ? "the groom bake failed" : g_hgWhy.c_str());
            return;
        }
        g_hgState = 3;
        char line[200];
        sprintf_s(line, sizeof(line), "mgsvcs_core: strand hair test: groom baked, %d strands, %zu points, %.0f ms",
            g_hgGroom->strands(), g_hgGroom->off.size() / 3, g_hgBakeMs);
        log_core(line);
        return;
    }
    LONG f = g_hgFrame;
    if (g_hgState == 0)
    {
        // all three of Snake's hair draws (one known mesh) streamed out in the last two frames, and his hair texture known
        int mesh = hg_fresh_mesh(f);
        if (mesh < 0 || g_hgTex == NULL || g_hgSo == NULL)
        {
            return;
        }
        g_hgMesh = mesh;
        ID3D11Device* dev = NULL;
        imm->GetDevice(&dev);
        ID3D11Texture2D* tex = NULL;
        D3D11_TEXTURE2D_DESC td = {};
        if (SUCCEEDED(g_hgTex->QueryInterface(__uuidof(ID3D11Texture2D), reinterpret_cast<void**>(&tex))) && tex)
        {
            tex->GetDesc(&td);
            tex->Release();
        }
        if (td.Format != DXGI_FORMAT_BC3_UNORM && td.Format != DXGI_FORMAT_BC3_TYPELESS && td.Format != DXGI_FORMAT_BC3_UNORM_SRGB)
        {
            dev->Release();
            hg_fail("Snake's hair texture is not BC3 (unexpected asset)");
            return;
        }
        D3D11_BUFFER_DESC bd = {};
        bd.ByteWidth = (UINT)kHgMeshes[mesh].tris * 3 * kHgSoStride;
        bd.Usage = D3D11_USAGE_STAGING;
        bd.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        D3D11_TEXTURE2D_DESC sd = td;
        sd.MipLevels = 1;
        sd.ArraySize = 1;
        sd.Usage = D3D11_USAGE_STAGING;
        sd.BindFlags = 0;
        sd.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        sd.MiscFlags = 0;
        if (FAILED(dev->CreateBuffer(&bd, NULL, &g_hgSoStage)) || FAILED(dev->CreateTexture2D(&sd, NULL, &g_hgTexStage)))
        {
            dev->Release();
            hg_fail("the read-back copies could not be made");
            return;
        }
        dev->Release();
        D3D11_BOX box = { 0, 0, 0, bd.ByteWidth, 1, 1 };
        imm->CopySubresourceRegion(g_hgSoStage, 0, 0, 0, 0, g_hgSo, 0, &box);
        imm->CopySubresourceRegion(g_hgTexStage, 0, 0, 0, 0, g_hgTex, 0, NULL);
        g_hgState = 1;
        char line[160];
        sprintf_s(line, sizeof(line), "mgsvcs_core: strand hair test: Snake's hair found (mesh %d: %u / %u / %u indices), reading it back",
            mesh + 1, kHgMeshes[mesh].idx[0], kHgMeshes[mesh].idx[1], kHgMeshes[mesh].idx[2]);
        log_core(line);
        return;
    }
    if (g_hgState == 1)
    {
        D3D11_MAPPED_SUBRESOURCE ms = {}, mt = {};
        HRESULT hs = imm->Map(g_hgSoStage, 0, D3D11_MAP_READ, D3D11_MAP_FLAG_DO_NOT_WAIT, &ms);
        if (hs == DXGI_ERROR_WAS_STILL_DRAWING)
        {
            return;
        }
        HRESULT ht = imm->Map(g_hgTexStage, 0, D3D11_MAP_READ, D3D11_MAP_FLAG_DO_NOT_WAIT, &mt);
        if (ht == DXGI_ERROR_WAS_STILL_DRAWING)
        {
            if (SUCCEEDED(hs)) imm->Unmap(g_hgSoStage, 0);
            return;
        }
        if (FAILED(hs) || FAILED(ht))
        {
            if (SUCCEEDED(hs)) imm->Unmap(g_hgSoStage, 0);
            if (SUCCEEDED(ht)) imm->Unmap(g_hgTexStage, 0);
            hg_fail("read-back failed");
            return;
        }
        HgCards cards;
        const float* v = static_cast<const float*>(ms.pData);
        const int mesh = g_hgMesh;
        const UINT verts = (UINT)kHgMeshes[mesh].tris * 3;
        int bad = 0;
        for (UINT i = 0; i < verts; ++i)
        {
            const float* x = v + (size_t)i * kHgSoFloats;
            bad += !(x[2] > 0.05f && x[2] < 200.0f && x[0] == x[0] && x[1] == x[1]);
            cards.pos.insert(cards.pos.end(), x, x + 3);
            cards.uv.insert(cards.uv.end(), x + 3, x + 5);
            cards.nrm.insert(cards.nrm.end(), x + 5, x + 8);
            cards.bin.insert(cards.bin.end(), x + 8, x + 11);
        }
        D3D11_TEXTURE2D_DESC td = {};
        g_hgTexStage->GetDesc(&td);
        std::vector<uint8_t> alpha;
        hg_bc3_alpha(static_cast<const unsigned char*>(mt.pData), mt.RowPitch, (int)td.Width, (int)td.Height, alpha);
        imm->Unmap(g_hgSoStage, 0);
        imm->Unmap(g_hgTexStage, 0);
        g_hgSoStage->Release();
        g_hgSoStage = NULL;
        g_hgTexStage->Release();
        g_hgTexStage = NULL;
        if (bad > (int)verts / 20)
        {
            char line[160];
            sprintf_s(line, sizeof(line), "mgsvcs_core: strand hair test: captured cards not usable (%d bad vertices); retrying", bad);
            log_core(line);
            g_hgState = 0;
            return;
        }
        int w = (int)td.Width, h = (int)td.Height;
        g_hgState = 2;
        std::thread([cards, alpha, w, h, mesh]() {
            HgParams p;
            p.triType = kHgMeshes[mesh].type;
            p.triTypeCount = kHgMeshes[mesh].tris;
            p.uvType = kHgTypeMap;
            p.uvTypeW = kHgTypeW;
            p.uvTypeH = kHgTypeH;
            HgGroom* g = new HgGroom();
            std::string why;
            DWORD t0 = GetTickCount();
            bool ok = hg_bake(cards, alpha, w, h, p, *g, why);
            g_hgBakeMs = (double)(GetTickCount() - t0);
            if (ok)
            {
                g_hgGroom = g;
                g_hgBakeDone = 1;
            }
            else
            {
                delete g;
                g_hgWhy = "groom bake: " + why;
                g_hgBakeDone = -1;
            }
        }).detach();
        log_core("mgsvcs_core: strand hair test: cards and hair texture read back, baking the groom");
    }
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

// The GPU side of the baked groom (blit time, once per bake): shaders and states (once), the groom's buffers.
static int hg_init_draw(ID3D11Device* dev)
{
    if (g_hgCs != NULL && g_hgVs != NULL && g_hgPs != NULL && g_hgClipUav != NULL)
    {
        return 1;
    }
    if (g_hgCs == NULL || g_hgVs == NULL || g_hgPs == NULL)
    {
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
    }
    const HgGroom& g = *g_hgGroom;
    std::vector<UINT> strand((size_t)g.strands() * 4);
    for (int s = 0; s < g.strands(); ++s)
    {
        strand[s * 4] = (UINT)g.tri[s];
        memcpy(&strand[s * 4 + 1], &g.bary[s * 2], 8);
        strand[s * 4 + 3] = g.type[s];
    }
    std::vector<float> pts(g.off.size() / 3 * 4);
    for (int s = 0; s < g.strands(); ++s)
    {
        for (int j = 0; j < g.count[s]; ++j)
        {
            size_t i = (size_t)g.first[s] + j;
            pts[i * 4] = g.off[i * 3];
            pts[i * 4 + 1] = g.off[i * 3 + 1];
            pts[i * 4 + 2] = g.off[i * 3 + 2];
            UINT si = (UINT)s;
            memcpy(&pts[i * 4 + 3], &si, 4);
        }
    }
    g_hgPoints = (UINT)(g.off.size() / 3);
    std::vector<float> zero((size_t)g_hgPoints * 4, 0.0f);
    struct U4 { UINT v[4]; };
    struct F4 { float v[4]; };
    std::vector<U4> su(g.strands());
    memcpy(su.data(), strand.data(), strand.size() * 4);
    std::vector<F4> pf(g_hgPoints);
    memcpy(pf.data(), pts.data(), pts.size() * 4);
    std::vector<F4> zf(g_hgPoints);
    memcpy(zf.data(), zero.data(), zero.size() * 4);
    g_hgStrandSrv = hg_sbuf(dev, su, NULL);
    g_hgPointSrv = hg_sbuf(dev, pf, NULL);
    g_hgClipSrv = hg_sbuf(dev, zf, &g_hgClipUav);
    D3D11_BUFFER_DESC cbd = { 16, D3D11_USAGE_DEFAULT, D3D11_BIND_CONSTANT_BUFFER, 0, 0, 0 };
    UINT cbv[4] = { g_hgPoints, (UINT)kHgMeshes[g_hgMesh].tris, 0, 0 };
    D3D11_SUBRESOURCE_DATA ci = { cbv, 0, 0 };
    dev->CreateBuffer(&cbd, &ci, &g_hgCb);
    if (g_hgDss == NULL)
    {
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
    }
    if (g_hgStrandSrv == NULL || g_hgPointSrv == NULL || g_hgClipUav == NULL || g_hgCb == NULL || g_hgDss == NULL ||
        g_hgBs == NULL || g_hgRs == NULL)
    {
        hg_fail("the groom's GPU buffers could not be made");
        return 0;
    }
    return 1;
}

// The drawn segments: every Nth strand, first point index with the hair type in the top 2 bits.
static void hg_build_segs(ID3D11Device* dev)
{
    const HgGroom& g = *g_hgGroom;
    int every = g_hairStrandEvery < 1 ? 1 : g_hairStrandEvery;
    std::vector<UINT> seg;
    for (int s = 0; s < g.strands(); s += every)
    {
        for (int j = 0; j + 1 < g.count[s]; ++j)
        {
            seg.push_back((UINT)(g.first[s] + j) | ((UINT)(g.type[s] & 3) << 30));
        }
    }
    if (g_hgSegSrv) { g_hgSegSrv->Release(); g_hgSegSrv = NULL; }
    g_hgSegs = (UINT)seg.size();
    if (!seg.empty()) g_hgSegSrv = hg_sbuf(dev, seg, NULL);
    g_hgSegEvery = every;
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
        if (g_hgDsv) { g_hgDsv->Release(); g_hgDsv = NULL; }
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

// Snake's hair mesh changed (another outfit's head): drop the groom and its buffers, bake again from the new mesh (blit
// time: the only user of the groom's buffers; the stream-out keeps going for every known mesh).
static void hg_reset(int newMesh)
{
    if (g_hgStrandSrv) { g_hgStrandSrv->Release(); g_hgStrandSrv = NULL; }
    if (g_hgPointSrv) { g_hgPointSrv->Release(); g_hgPointSrv = NULL; }
    if (g_hgClipSrv) { g_hgClipSrv->Release(); g_hgClipSrv = NULL; }
    if (g_hgClipUav) { g_hgClipUav->Release(); g_hgClipUav = NULL; }
    if (g_hgSegSrv) { g_hgSegSrv->Release(); g_hgSegSrv = NULL; }
    if (g_hgCb) { g_hgCb->Release(); g_hgCb = NULL; }
    g_hgSegs = 0;
    g_hgPoints = 0;
    delete g_hgGroom;
    g_hgGroom = NULL;
    g_hgBakeDone = 0;
    g_hgWhy.clear();
    ID3D11Resource* tex = reinterpret_cast<ID3D11Resource*>(InterlockedExchangePointer(reinterpret_cast<void* volatile*>(&g_hgTex), NULL));
    if (tex) tex->Release();
    char line[160];
    sprintf_s(line, sizeof(line), "mgsvcs_core: strand hair test: Snake's hair mesh changed (mesh %d -> %d), baking again",
        g_hgMesh + 1, newMesh + 1);
    log_core(line);
    g_hgMesh = -1;
    g_hgOtherFrames = 0;
    MemoryBarrier();
    g_hgState = 0;
}

// Every 15 s while the test is on and nothing is drawn: why (no known hair mesh in view, and what hair draws there were).
static void hg_log_waiting(LONG frame)
{
    DWORD now = GetTickCount();
    if (now - g_hgWaitLogTick < 15000)
    {
        return;
    }
    g_hgWaitLogTick = now;
    char line[320];
    int n = sprintf_s(line, sizeof(line), "mgsvcs_core: strand hair test: waiting for Snake's hair up close (state %d)", g_hgState);
    if (frame - g_hgUnknownFrame <= 2)
    {
        n += sprintf_s(line + n, sizeof(line) - n, "; hair-shader draws of no known hair mesh, index counts:");
        for (int i = 0; i < 8 && n < 280; ++i)
        {
            if (g_hgUnknown[i] != 0)
            {
                n += sprintf_s(line + n, sizeof(line) - n, " %ld", (long)g_hgUnknown[i]);
            }
        }
    }
    for (int i = 0; i < 8; ++i)
    {
        InterlockedExchange(&g_hgUnknown[i], 0);
    }
    log_core(line);
}

// The final blit (HookDraw / HookDrawIndexed, after Fox's blit, before the HUD overlays of ours): place the strands from
// this frame's cards and draw the lines.
static void hair_groom_after_blit(ID3D11DeviceContext* ctx)
{
    LONG frame = InterlockedIncrement(&g_hgFrame);
    g_hairStrandsLive = 0;   // Fox's hair cards are hidden (LINES ONLY) only while the lines are drawn
    if (!g_hairStrands || g_hgFailed)
    {
        return;
    }
    if (ctx->GetType() == D3D11_DEVICE_CONTEXT_IMMEDIATE)
    {
        hair_groom_after_execute(ctx);
    }
    int fresh = hg_fresh_mesh(frame);
    if (g_hgState == 3 && fresh >= 0 && fresh != g_hgMesh)
    {
        if (++g_hgOtherFrames > 30)
        {
            hg_reset(fresh);
        }
        return;
    }
    g_hgOtherFrames = 0;
    if (g_hgState != 3 || g_hgGroom == NULL || fresh != g_hgMesh)
    {
        if (fresh < 0)
        {
            hg_log_waiting(frame);   // Snake's hair was not drawn just now (far away, other view, cutscene model, menu)
        }
        return;
    }
    UINT w = 0, h = 0;
    if (!menu_target_size(ctx, &w, &h))
    {
        return;
    }
    ID3D11Device* dev = NULL;
    ctx->GetDevice(&dev);
    if (dev == NULL)
    {
        return;
    }
    if (!hg_init_draw(dev))
    {
        dev->Release();
        return;
    }
    if (g_hgSegSrv == NULL || g_hgSegEvery != g_hairStrandEvery)
    {
        hg_build_segs(dev);
    }
    ID3D11DepthStencilView* dsv = hg_depth_view(dev, w, h);
    dev->Release();
    if (g_hgSegs == 0)
    {
        return;
    }

    // 1. strand points from this frame's cards
    ID3D11ComputeShader* oldCs = NULL;
    ID3D11ShaderResourceView* oldCsSrv[3] = { NULL, NULL, NULL };
    ID3D11UnorderedAccessView* oldCsUav = NULL;
    ID3D11Buffer* oldCsCb = NULL;
    ctx->CSGetShader(&oldCs, NULL, NULL);
    ctx->CSGetShaderResources(0, 3, oldCsSrv);
    ctx->CSGetUnorderedAccessViews(0, 1, &oldCsUav);
    ctx->CSGetConstantBuffers(13, 1, &oldCsCb);
    ID3D11ShaderResourceView* csIn[3] = { g_hgSoSrv, g_hgStrandSrv, g_hgPointSrv };
    ctx->CSSetShader(g_hgCs, NULL, 0);
    ctx->CSSetShaderResources(0, 3, csIn);
    ctx->CSSetUnorderedAccessViews(0, 1, &g_hgClipUav, NULL);
    ctx->CSSetConstantBuffers(13, 1, &g_hgCb);
    ctx->Dispatch((g_hgPoints + 63) / 64, 1, 1);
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
    ID3D11ShaderResourceView* vsIn[2] = { g_hgClipSrv, g_hgSegSrv };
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
    ctx->Draw(g_hgSegs * 2, 0);
    g_hairStrandsLive = 1;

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
    if (InterlockedIncrement(&g_hgLogged) == 1 || (frame % 3600) == 0)
    {
        char line[200];
        sprintf_s(line, sizeof(line), "mgsvcs_core: strand hair test: drawing %u line segments (every %d strands), depth %s",
            g_hgSegs, g_hgSegEvery, dsv ? "on" : "off (no matching depth)");
        log_core(line);
    }
}

