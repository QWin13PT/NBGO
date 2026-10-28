// ADR-0056 W1 step 1: the object-key probe, LOG ONLY (analysis/adr0056_w1_recon.md). Nothing drawn or traced changes.
// Question before the persistent ray world is built: in the real game, does (index buffer + range, cVSObject world translation)
// name one object, frame after frame, and does Fox's object-velocity pass list only the moving ones? The recon answered it on
// two RenderDoc captures; this measures it while the human plays (frames, culling, streaming, levels of detail).
//
// Every 30 s, for a 0.5 s window (the per-draw checks cost a little CPU while it is open): every G-buffer draw (3+ targets + depth), object-velocity draw (one BGRA8 target + depth) and
// sun-shadow draw (no target, square depth >= 2048) gets a key: the mesh (index / vertex buffer pointers + offsets, first index,
// base vertex, index count) and, when the bound cVSObject (VS b5) is the one this thread just uploaded (the Unmap hook reads
// its world translation, rows 4-6, as the motorcycle layer does), the position to 10 cm. One log line per window.
// [lighting] w1_probe = 1 (on for the next test sessions; costs nothing outside the windows).
#pragma once

// [lighting] w1_probe: g_w1Probe in mgsvcs_lightmodel.h (its INI parser)

struct W1Rec
{
    unsigned long long pos;   // the position key it was first seen with (0 = none known)
    unsigned gbuf;            // G-buffer draws in the window
    unsigned velo;            // object-velocity draws
    unsigned shadow;          // sun-shadow draws
};
static SRWLOCK g_w1Lock = SRWLOCK_INIT;
static std::unordered_map<unsigned long long, W1Rec>* g_w1Keys = NULL;   // (mesh, position) -> counts, this window
static volatile LONG g_w1Active = 0;         // a window is open
static DWORD g_w1WindowStart = 0;
static DWORD g_w1NextWindow = 0;
static volatile LONG g_w1Frames = 0;         // sun draws in the window (frames)
static volatile LONG g_w1DrawsG = 0, g_w1DrawsGInst = 0, g_w1DrawsGNoPos = 0, g_w1DrawsV = 0, g_w1DrawsS = 0;

// last 208-byte constant upload on this thread (cVSObject), as the motorcycle layer tracks it
struct W1Map
{
    ID3D11DeviceContext* ctx;
    ID3D11Resource* res;
    void* data;
};
static __declspec(thread) W1Map t_w1Maps[4];
static __declspec(thread) int t_w1MapCount = 0;
static __declspec(thread) ID3D11Resource* t_w1ObjRes = NULL;
static __declspec(thread) float t_w1ObjT[3];

static unsigned long long w1_mix(unsigned long long h, unsigned long long v)
{
    h ^= v + 0x9e3779b97f4a7c15ull + (h << 6) + (h >> 2);
    return h * 0xff51afd7ed558ccdull;
}

// HookMap (any context): remember 208-byte constant buffer maps while a window is open
static void w1_track_map(ID3D11DeviceContext* ctx, ID3D11Resource* res, D3D11_MAP type, void* data)
{
    if (!g_w1Active || data == NULL || type == D3D11_MAP_READ || t_w1MapCount >= 4)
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
    if ((bd.BindFlags & D3D11_BIND_CONSTANT_BUFFER) == 0 || bd.ByteWidth != 208u)
    {
        return;
    }
    W1Map& m = t_w1Maps[t_w1MapCount++];
    m.ctx = ctx;
    m.res = res;
    m.data = data;
}

// HookUnmap: the world translation of a cVSObject upload (rows 4-6, column 3)
static void w1_on_unmap(ID3D11DeviceContext* ctx, ID3D11Resource* res)
{
    if (t_w1MapCount == 0)
    {
        return;
    }
    int k = t_w1MapCount - 1;
    for (; k >= 0; --k)
    {
        if (t_w1Maps[k].res == res && t_w1Maps[k].ctx == ctx)
        {
            break;
        }
    }
    if (k < 0)
    {
        return;
    }
    const float* f = static_cast<const float*>(t_w1Maps[k].data);
    t_w1ObjT[0] = f[19];
    t_w1ObjT[1] = f[23];
    t_w1ObjT[2] = f[27];
    t_w1ObjRes = res;
    for (; k + 1 < t_w1MapCount; ++k)
    {
        t_w1Maps[k] = t_w1Maps[k + 1];
    }
    --t_w1MapCount;
}

// sun_bind (once a frame): count frames, open / close the windows, log
static void w1_probe_frame(void)
{
    if (!g_w1Probe)
    {
        return;
    }
    const DWORD now = GetTickCount();
    if (g_w1Active)
    {
        InterlockedIncrement(&g_w1Frames);
        if (now - g_w1WindowStart < 500u)
        {
            return;
        }
        // close: summary of the window
        InterlockedExchange(&g_w1Active, 0);
        AcquireSRWLockExclusive(&g_w1Lock);
        const LONG sunDraws = g_w1Frames;
        // frames: the most common G-buffer draw count of an object (one drawn every frame is drawn F times; the sun draw may come
        // twice a frame, main and distant pass, so it only bounds it)
        LONG frames = 0;
        if (g_w1Keys != NULL)
        {
            std::unordered_map<unsigned, unsigned> hist;
            unsigned best = 0;
            for (const auto& kv : *g_w1Keys)
            {
                if (kv.second.gbuf >= 2u && ++hist[kv.second.gbuf] > best)
                {
                    best = hist[kv.second.gbuf];
                    frames = (LONG)kv.second.gbuf;
                }
            }
        }
        unsigned objG = 0, objGPos = 0, stable = 0, objV = 0, objVinG = 0, objS = 0, objSnotG = 0;
        std::unordered_map<unsigned long long, unsigned> meshesAt;   // position -> meshes there (G-buffer)
        if (g_w1Keys != NULL)
        {
            for (const auto& kv : *g_w1Keys)
            {
                const W1Rec& r = kv.second;
                if (r.gbuf > 0)
                {
                    ++objG;
                    if (r.pos != 0)
                    {
                        ++objGPos;
                        ++meshesAt[r.pos];
                    }
                    stable += frames > 0 && r.gbuf * 5u >= (unsigned)frames * 4u ? 1u : 0u;   // drawn in >= 80 % of the frames
                }
                if (r.velo > 0)
                {
                    ++objV;
                    objVinG += r.gbuf > 0 ? 1u : 0u;
                }
                if (r.shadow > 0)
                {
                    ++objS;
                    objSnotG += r.gbuf == 0 ? 1u : 0u;
                }
            }
            g_w1Keys->clear();
        }
        unsigned multi = 0;
        for (const auto& kv : meshesAt)
        {
            multi += kv.second > 1u ? 1u : 0u;
        }
        ReleaseSRWLockExclusive(&g_w1Lock);
        char line[520];
        _snprintf_s(line, sizeof(line), _TRUNCATE,
            "mgsvcs_core: W1 probe (ADR-0056, log only), 0.5 s, %ld frames (%ld sun draws): G-buffer %ld draws (%ld instanced, %ld without an object "
            "position), %u objects (%u with a position, at %u places; %u places with 2+ meshes), drawn in >= 80 %% of the frames: "
            "%.0f %% | velocity pass %ld draws, %u objects, %u of them in the G-buffer set | sun shadow pass %ld draws, %u objects, "
            "%u not in the G-buffer set", (long)frames, (long)sunDraws, (long)g_w1DrawsG, (long)g_w1DrawsGInst, (long)g_w1DrawsGNoPos, objG,
            objGPos, (unsigned)meshesAt.size(), multi, objG > 0 ? 100.0 * stable / objG : 0.0, (long)g_w1DrawsV, objV, objVinG,
            (long)g_w1DrawsS, objS, objSnotG);
        log_core(line);
        g_w1NextWindow = now + 29500u;
        return;
    }
    if (g_w1NextWindow == 0)
    {
        g_w1NextWindow = now + 20000u;   // the first window 20 s after the sun pass starts (past the load)
    }
    if ((LONG)(now - g_w1NextWindow) >= 0)
    {
        AcquireSRWLockExclusive(&g_w1Lock);
        if (g_w1Keys == NULL)
        {
            g_w1Keys = new std::unordered_map<unsigned long long, W1Rec>();
        }
        g_w1Keys->clear();
        ReleaseSRWLockExclusive(&g_w1Lock);
        InterlockedExchange(&g_w1Frames, 0);
        InterlockedExchange(&g_w1DrawsG, 0);
        InterlockedExchange(&g_w1DrawsGInst, 0);
        InterlockedExchange(&g_w1DrawsGNoPos, 0);
        InterlockedExchange(&g_w1DrawsV, 0);
        InterlockedExchange(&g_w1DrawsS, 0);
        g_w1WindowStart = now;
        InterlockedExchange(&g_w1Active, 1);
    }
}

// the DrawIndexed / DrawIndexedInstanced hooks, after Fox's draw: classify the pass, key the object
static void w1_probe_draw(ID3D11DeviceContext* ctx, UINT count, UINT instances, UINT start, INT base)
{
    if (!g_w1Active)
    {
        return;
    }
    ID3D11RenderTargetView* rtv[8] = {};
    ID3D11DepthStencilView* dsv = NULL;
    ctx->OMGetRenderTargets(8, rtv, &dsv);
    int nrt = 0;
    int bgra = 0;
    for (int i = 0; i < 8; ++i)
    {
        if (rtv[i] != NULL)
        {
            ++nrt;
            if (i == 0)
            {
                D3D11_RENDER_TARGET_VIEW_DESC rd = {};
                rtv[0]->GetDesc(&rd);
                bgra = rd.Format == DXGI_FORMAT_B8G8R8A8_UNORM || rd.Format == DXGI_FORMAT_B8G8R8A8_UNORM_SRGB ||
                    rd.Format == DXGI_FORMAT_B8G8R8A8_TYPELESS;
            }
            rtv[i]->Release();
        }
    }
    int pass = 0;   // 1 G-buffer, 2 velocity, 3 sun shadow
    if (dsv != NULL)
    {
        if (nrt >= 3)
        {
            pass = 1;
        }
        else if (nrt == 1 && bgra)
        {
            pass = 2;
        }
        else if (nrt == 0)
        {
            ID3D11Resource* dr = NULL;
            dsv->GetResource(&dr);
            if (dr != NULL)
            {
                D3D11_RESOURCE_DIMENSION kind = D3D11_RESOURCE_DIMENSION_UNKNOWN;
                dr->GetType(&kind);
                if (kind == D3D11_RESOURCE_DIMENSION_TEXTURE2D)
                {
                    D3D11_TEXTURE2D_DESC td = {};
                    static_cast<ID3D11Texture2D*>(dr)->GetDesc(&td);
                    pass = td.Width == td.Height && td.Width >= 2048u ? 3 : 0;
                }
                dr->Release();
            }
        }
        dsv->Release();
    }
    if (pass == 0)
    {
        return;
    }
    ID3D11Buffer* ib = NULL;
    DXGI_FORMAT ifmt = DXGI_FORMAT_UNKNOWN;
    UINT ioff = 0;
    ctx->IAGetIndexBuffer(&ib, &ifmt, &ioff);
    ID3D11Buffer* vb = NULL;
    UINT vstride = 0, voff = 0;
    ctx->IAGetVertexBuffers(0, 1, &vb, &vstride, &voff);
    // the mesh: index buffer + range (the vertex buffer left out: a pass may feed the same mesh another stream, the recon matched
    // the G-buffer, velocity and shadow passes by index buffer + range + position)
    unsigned long long mesh = w1_mix(w1_mix(w1_mix(w1_mix(1469598103934665603ull, (unsigned long long)(size_t)ib), ioff), start),
        ((unsigned long long)(unsigned)base << 32) | count);
    (void)voff;
    gi_release((IUnknown**)&ib);
    gi_release((IUnknown**)&vb);
    // the object's position: the cVSObject bound at VS b5, when it is the one this thread just uploaded
    unsigned long long pos = 0;
    ID3D11Buffer* b5 = NULL;
    ctx->VSGetConstantBuffers(5, 1, &b5);
    if (b5 != NULL)
    {
        if ((ID3D11Resource*)b5 == t_w1ObjRes)
        {
            const long long qx = (long long)floorf(t_w1ObjT[0] * 10.0f + 0.5f);
            const long long qy = (long long)floorf(t_w1ObjT[1] * 10.0f + 0.5f);
            const long long qz = (long long)floorf(t_w1ObjT[2] * 10.0f + 0.5f);
            pos = w1_mix(w1_mix(w1_mix(7ull, (unsigned long long)qx), (unsigned long long)qy), (unsigned long long)qz) | 1ull;
        }
        b5->Release();
    }
    if (pass == 1)
    {
        InterlockedIncrement(&g_w1DrawsG);
        if (instances > 1)
        {
            InterlockedIncrement(&g_w1DrawsGInst);
        }
        if (pos == 0)
        {
            InterlockedIncrement(&g_w1DrawsGNoPos);
        }
    }
    else if (pass == 2)
    {
        InterlockedIncrement(&g_w1DrawsV);
    }
    else
    {
        InterlockedIncrement(&g_w1DrawsS);
    }
    const unsigned long long key = w1_mix(mesh, pos);
    AcquireSRWLockExclusive(&g_w1Lock);
    if (g_w1Keys != NULL && g_w1Active)
    {
        W1Rec& r = (*g_w1Keys)[key];
        r.pos = pos;
        r.gbuf += pass == 1 ? 1u : 0u;
        r.velo += pass == 2 ? 1u : 0u;
        r.shadow += pass == 3 ? 1u : 0u;
    }
    ReleaseSRWLockExclusive(&g_w1Lock);
}
