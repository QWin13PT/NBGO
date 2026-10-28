// ADR-0056 S1: the cached far sun map (objects), analysis/adr0056_s1.md. Included by mgsvcs_rt.h after its resources (hooks
// there are marked "cached far sun map hook"); shader rt_s1_cs.hlsl (trace), lookup sunvis_s1.hlsli (sun_light_ps.hlsl b11 / t18).
//
// Why (human 2026-10-22, T1 live 100 % and far shadows still flickering: "a ray tracing issue overall"): the far sun rays answer
// per screen pixel and their sample points slide over the land whenever the view moves, zooms or aims.
// What: two sun-space levels (0.5 m and 2 m texels, 2048 x 2048, stored toroidally round the camera), each texel a fixed line
// through the world traced from above along the light; it keeps the height of the first caster. One level a pass (in turn): a
// new light direction is traced into the level's second slot (16 jobs) and swapped in complete; otherwise the window follows the
// camera (only the entered strips are traced) and 1/16 of the level is re-traced (shadows appear at once, disappear after two
// refreshes found nothing). The private buffer is copied to a shared texture in the same D3D12 list; the published state rides
// with the pass (taken with its output), so the sun pass switches exactly when the data is there.
// [lighting] rt_sun_cache (NOW TESTING, on; safe defaults off). Needs the RT stage (GI RAY TRACED).
#pragma once

static const UINT kS1N = 2048u;                       // texels per side
static const float kS1Cell[2] = { 0.5f, 2.0f };       // m per texel: a 1 km and a 4 km square
static const float kS1Top = 3000.0f;                  // rays start this far above the reference along the light
static const UINT kS1Margin = 32u;                    // texels the lookup keeps off the window's edge
static const UINT kS1Jobs = 16u;                      // a refresh / build job = every 16th row
static ID3D12RootSignature* g_s1Rs = NULL;
static ID3D12PipelineState* g_s1Pso = NULL;
static ID3D12Resource* g_s1Buf = NULL;                // 4 slots x n x n uint: level k in slots 2k, 2k + 1
static ID3D12Resource* g_s1Tex12 = NULL;              // shared copy: n / 4 x 4n R32G32B32A32_UINT (4 texels a texel)
static ID3D11Texture2D* g_s1Tex11 = NULL;
// what the sun pass reads: a private D3D11 copy, refreshed from the shared texture when a pass's output is taken (after the
// fence), never the shared texture itself. 2026-10-22 first in-game test: the far land evenly half-shaded; the sun pass read the
// shared texture while the next D3D12 pass was copying into it (the ray outputs never do: they are copied to private textures the
// same way), and the offline run of the same frame's own triangles gave the right shade
static ID3D11Texture2D* g_s1Priv11 = NULL;
static ID3D11ShaderResourceView* g_s1Srv = NULL;      // of g_s1Priv11
static int g_s1PassCopy[2] = { -1, -1 };              // [pass output index]: the slot that pass copied into the shared texture
static ID3D11Buffer* g_s1Cb = NULL;                   // sun PS b11
static ID3D11Buffer* g_s1OffCb = NULL;                // zeros (off)

struct S1Gen
{
    int valid;
    int slot;          // 0..3
    float X[3], Y[3], L[3];
    float dref;        // height along the light of the code's zero (m, world)
    int iu0, iv0;      // the window's first texel (world texel index)
};
struct S1Lvl
{
    S1Gen pub;         // the map in use
    S1Gen build;       // the next one, being traced
    int building;
    UINT buildJob;
    UINT refreshJob;
    UINT retiredAt[2]; // the pass a slot of this level stopped being the one in use
};
static S1Lvl g_s1Lv[2] = {};
static S1Gen g_s1Pass[2][2] = {};                     // [pass output index][level]: what was published after that pass
static S1Gen g_s1Show[2][2] = {};                     // [copy][level]: what the sun pass uses (taken with the pass's output)
static volatile LONG g_s1ShowIdx = 0;
static volatile LONG g_s1DrawsLive = 0;              // sun draws that used it / did not, since the last log line
static volatile LONG g_s1DrawsOff = 0;
// status counters g_s1Runs / g_s1Gens / g_s1Moves / g_s1Live: mgsvcs_lightmodel.h (the menu is compiled before this file)

static void s1_basis(const float L[3], float X[3], float Y[3])
{
    // X across the light's direction on the ground, Y = L x X (an orthonormal frame; L straight up: any horizontal X)
    float x0 = L[2], x2 = -L[0];
    float l = sqrtf(x0 * x0 + x2 * x2);
    if (l < 1e-4f)
    {
        x0 = 1.0f;
        x2 = 0.0f;
        l = 1.0f;
    }
    X[0] = x0 / l;
    X[1] = 0.0f;
    X[2] = x2 / l;
    Y[0] = L[1] * X[2] - L[2] * X[1];
    Y[1] = L[2] * X[0] - L[0] * X[2];
    Y[2] = L[0] * X[1] - L[1] * X[0];
}

static void s1_window(const S1Gen& g, int level, const float C[3], int* iu0, int* iv0)
{
    const float c = kS1Cell[level];
    const float u = (C[0] * g.X[0] + C[1] * g.X[1] + C[2] * g.X[2]) / c;
    const float v = (C[0] * g.Y[0] + C[1] * g.Y[1] + C[2] * g.Y[2]) / c;
    *iu0 = (int)floorf(u / 16.0f) * 16 - (int)(kS1N / 2u);
    *iv0 = (int)floorf(v / 16.0f) * 16 - (int)(kS1N / 2u);
}

// rt_init, after the ray pass's own buffers: not fatal (without it the far shadows stay the per-pixel rays)
static void rt_s1_init(ID3D11Device5* d5, RtSerializeRsFn serializeRs)
{
    const char* why = NULL;
    do
    {
        g_s1Buf = rt_buf12((UINT64)kS1N * kS1N * 4u * 4u, D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_STATE_COMMON,
            D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS);
        g_s1Tex12 = g_s1Buf != NULL ? rt_shared_tex(d5, kS1N / 4u, kS1N * 4u, D3D12_RESOURCE_FLAG_NONE, &g_s1Tex11,
            DXGI_FORMAT_R32G32B32A32_UINT) : NULL;
        if (g_s1Buf == NULL || g_s1Tex12 == NULL || g_s1Tex11 == NULL)
        {
            why = "buffers (64 MB + 64 MB shared)";
            break;
        }
        {
            // the private copy, zeroed (code 0 = no caster) so nothing from a previous allocation is ever read as a caster
            std::vector<UINT> zero((size_t)kS1N * kS1N * 4u, 0u);
            D3D11_TEXTURE2D_DESC td = {};
            td.Width = kS1N / 4u;
            td.Height = kS1N * 4u;
            td.MipLevels = 1;
            td.ArraySize = 1;
            td.Format = DXGI_FORMAT_R32G32B32A32_UINT;
            td.SampleDesc.Count = 1;
            td.Usage = D3D11_USAGE_DEFAULT;
            td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
            D3D11_SUBRESOURCE_DATA zi = { zero.data(), kS1N * 4u, 0 };
            if (FAILED(d5->CreateTexture2D(&td, &zi, &g_s1Priv11)) ||
                FAILED(d5->CreateShaderResourceView(g_s1Priv11, NULL, &g_s1Srv)))
            {
                why = "the private copy (64 MB)";
                break;
            }
            // the shared texture zeroed too (made without contents): a copy that never lands then reads as "no caster"
            ID3D11DeviceContext* imm = NULL;
            d5->GetImmediateContext(&imm);
            if (imm != NULL)
            {
                imm->UpdateSubresource(g_s1Tex11, 0, NULL, zero.data(), kS1N * 4u, 0);
                imm->Release();
            }
        }
        g_s1Cb = rt_cb11(d5, 9 * 16);
        D3D11_BUFFER_DESC bd = {};
        bd.ByteWidth = 9 * 16;
        bd.Usage = D3D11_USAGE_IMMUTABLE;
        bd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
        const float zero[36] = {};
        D3D11_SUBRESOURCE_DATA init = { zero, 0, 0 };
        if (g_s1Cb == NULL || FAILED(d5->CreateBuffer(&bd, &init, &g_s1OffCb)))
        {
            why = "constant buffers";
            break;
        }
        // root signature: t0 TLAS, t1 triangles, t2 persistent world, u0 map, b0 26 constants
        D3D12_ROOT_PARAMETER rp[5] = {};
        for (int i = 0; i < 3; ++i)
        {
            rp[i].ParameterType = D3D12_ROOT_PARAMETER_TYPE_SRV;
            rp[i].Descriptor.ShaderRegister = i;
        }
        rp[3].ParameterType = D3D12_ROOT_PARAMETER_TYPE_UAV;
        rp[3].Descriptor.ShaderRegister = 0;
        rp[4].ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
        rp[4].Constants.Num32BitValues = 26;
        D3D12_ROOT_SIGNATURE_DESC rsd = {};
        rsd.NumParameters = 5;
        rsd.pParameters = rp;
        ID3DBlob* rsBlob = NULL;
        ID3DBlob* rsErr = NULL;
        const int rsOk = SUCCEEDED(serializeRs(&rsd, D3D_ROOT_SIGNATURE_VERSION_1, &rsBlob, &rsErr)) &&
            SUCCEEDED(g_rt12->CreateRootSignature(0, rsBlob->GetBufferPointer(), rsBlob->GetBufferSize(), IID_PPV_ARGS(&g_s1Rs)));
        gi_release((IUnknown**)&rsBlob);
        gi_release((IUnknown**)&rsErr);
        if (!rsOk)
        {
            why = "root signature";
            break;
        }
        std::vector<char> cso;
        if (!rt_read_binary("mgsvcs_shaders\\rt_s1_cs.cso", &cso))
        {
            why = "rt_s1_cs.cso is missing (tools\\build_plugin.bat builds it with dxc)";
            break;
        }
        D3D12_COMPUTE_PIPELINE_STATE_DESC pd = {};
        pd.pRootSignature = g_s1Rs;
        pd.CS.pShaderBytecode = cso.data();
        pd.CS.BytecodeLength = cso.size();
        if (FAILED(g_rt12->CreateComputePipelineState(&pd, IID_PPV_ARGS(&g_s1Pso))))
        {
            why = "pipeline";
            break;
        }
        g_rtSunCacheOk = 1;
    } while (0);
    char line[200];
    _snprintf_s(line, sizeof(line), _TRUNCATE, "mgsvcs_core: cached far sun map (ADR-0056 S1) %s%s", g_rtSunCacheOk ? "ready" :
        "not available: ", g_rtSunCacheOk ? ": 2 levels x 2048^2 (0.5 / 2 m), the far shadows off the screen" : why);
    log_core(line);
}

// one dispatch: a rectangle of texels (rows every stride from phase) of generation g into its slot
static void s1_job(const S1Gen& g, int level, int i0, int j0, UINT w, UINT rows, UINT stride, UINT phase, UINT mode, const float E[3])
{
    if (w == 0u || rows == 0u)
    {
        return;
    }
    const float cell = kS1Cell[level];
    const float top = kS1Top;
    float leaf = g_rtSunFarLeaf < 0.0f ? 0.0f : (g_rtSunFarLeaf > 1.0f ? 1.0f : g_rtSunFarLeaf);
    UINT c[26] = {};
    memcpy(&c[0], g.X, 12);
    memcpy(&c[3], &cell, 4);
    memcpy(&c[4], g.Y, 12);
    memcpy(&c[7], &g.dref, 4);
    memcpy(&c[8], g.L, 12);
    memcpy(&c[11], &top, 4);
    memcpy(&c[12], E, 12);
    memcpy(&c[15], &leaf, 4);
    memcpy(&c[16], &i0, 4);
    memcpy(&c[17], &j0, 4);
    c[18] = w;
    c[19] = rows;
    c[20] = stride;
    c[21] = phase;
    c[22] = mode;
    c[23] = (UINT)g.slot * kS1N * kS1N;
    c[24] = kS1N;
    c[25] = (g_rtSunFarSkinned ? 1u : 0u) | 2u;   // terrain: ADR-0056 T1's
    g_rtCl->SetComputeRoot32BitConstants(4, 26, c, 0);
    g_rtCl->Dispatch((w + 7u) / 8u, (rows + 7u) / 8u, 1);
    D3D12_RESOURCE_BARRIER u = {};
    u.Type = D3D12_RESOURCE_BARRIER_TYPE_UAV;
    u.UAV.pResource = g_s1Buf;
    g_rtCl->ResourceBarrier(1, &u);   // the next job may read what this one wrote (refresh after a strip)
}

// rt_kick, D3D12, after the ray pass's dispatch (the TLAS and both triangle buffers readable). One level a pass; out = this
// pass's output index (its published state goes with it). The caller sets its own pipeline afterwards.
static void rt_s1_kick(const float E[3], UINT out)
{
    const int on = g_rtSunCacheOk && g_rtSunCache;
    g_s1PassCopy[out] = -1;
    if (!on)
    {
        // off: drop everything, so switching it on again starts from the scene as it is then
        for (int k = 0; k < 2; ++k)
        {
            g_s1Lv[k].pub.valid = 0;
            g_s1Lv[k].building = 0;
            g_s1Pass[out][k].valid = 0;
        }
        return;
    }
    const int k = (int)(g_rtKickN & 1);
    S1Lvl& V = g_s1Lv[k];
    const int lightOk = g_atmoFox.tick != 0 && GetTickCount() - g_atmoFox.tick < 2000 && g_atmoFox.lightDir[3] > 0.5f;
    float L[3] = { g_atmoFox.lightDir[0], g_atmoFox.lightDir[1], g_atmoFox.lightDir[2] };
    const float ll = sqrtf(L[0] * L[0] + L[1] * L[1] + L[2] * L[2]);
    int copySlot = -1;
    if (lightOk && ll > 0.5f)
    {
        L[0] /= ll;
        L[1] /= ll;
        L[2] /= ll;
        g_rtCl->SetPipelineState(g_s1Pso);
        g_rtCl->SetComputeRootSignature(g_s1Rs);
        g_rtCl->SetComputeRootShaderResourceView(0, g_rtTlas->GetGPUVirtualAddress());
        g_rtCl->SetComputeRootShaderResourceView(1, g_rtVb->GetGPUVirtualAddress());
        g_rtCl->SetComputeRootShaderResourceView(2, g_rtTabV->GetGPUVirtualAddress());
        g_rtCl->SetComputeRootUnorderedAccessView(3, g_s1Buf->GetGPUVirtualAddress());
        if (!V.building)
        {
            // a new generation: none yet, the light moved more than 0.3 deg, or the camera jumped past a quarter of the window
            int need = !V.pub.valid ||
                V.pub.L[0] * L[0] + V.pub.L[1] * L[1] + V.pub.L[2] * L[2] < 0.9999863f;
            if (!need)
            {
                int iu0, iv0;
                s1_window(V.pub, k, E, &iu0, &iv0);
                need = abs(iu0 - V.pub.iu0) > (int)(kS1N / 4u) || abs(iv0 - V.pub.iv0) > (int)(kS1N / 4u);
            }
            const int target = V.pub.valid ? (V.pub.slot ^ 1) : k * 2;
            if (need && g_rtKickN - V.retiredAt[target & 1] >= 3)
            {
                S1Gen& B = V.build;
                B.valid = 1;
                B.slot = target;
                memcpy(B.L, L, sizeof(L));
                s1_basis(L, B.X, B.Y);
                B.dref = floorf(E[0] * L[0] + E[1] * L[1] + E[2] * L[2]);
                s1_window(B, k, E, &B.iu0, &B.iv0);
                V.building = 1;
                V.buildJob = 0;
            }
        }
        if (V.building)
        {
            const S1Gen& B = V.build;
            s1_job(B, k, B.iu0, B.iv0, kS1N, kS1N / kS1Jobs, kS1Jobs, V.buildJob, 0u, E);
            copySlot = B.slot;
            if (++V.buildJob >= kS1Jobs)
            {
                if (V.pub.valid)
                {
                    V.retiredAt[V.pub.slot & 1] = g_rtKickN;
                }
                V.pub = B;
                V.building = 0;
                V.refreshJob = 0;
                InterlockedIncrement(&g_s1Gens);
            }
        }
        else if (V.pub.valid)
        {
            // the window follows the camera, at most 16 texels a step: only the strips that entered are traced
            S1Gen& P = V.pub;
            int iu0, iv0;
            s1_window(P, k, E, &iu0, &iv0);
            const int du = iu0 > P.iu0 ? 16 : (iu0 < P.iu0 ? -16 : 0);
            const int dv = iv0 > P.iv0 ? 16 : (iv0 < P.iv0 ? -16 : 0);
            if (du != 0)
            {
                const int first = du > 0 ? P.iu0 + (int)kS1N : P.iu0 + du;
                s1_job(P, k, first, P.iv0, 16u, kS1N, 1u, 0u, 0u, E);
                P.iu0 += du;
                InterlockedIncrement(&g_s1Moves);
            }
            if (dv != 0)
            {
                const int first = dv > 0 ? P.iv0 + (int)kS1N : P.iv0 + dv;
                s1_job(P, k, P.iu0, first, kS1N, 16u, 1u, 0u, 0u, E);
                P.iv0 += dv;
                InterlockedIncrement(&g_s1Moves);
            }
            s1_job(P, k, P.iu0, P.iv0, kS1N, kS1N / kS1Jobs, kS1Jobs, V.refreshJob, 1u, E);
            V.refreshJob = (V.refreshJob + 1u) % kS1Jobs;
            copySlot = P.slot;
        }
    }
    if (copySlot >= 0)
    {
        // the slot into the shared texture (rows slot x n ...), the sun pass reads it after this pass's fence
        D3D12_RESOURCE_BARRIER b[2] = {
            rt_transition(g_s1Buf, D3D12_RESOURCE_STATE_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_COPY_SOURCE),
            rt_transition(g_s1Tex12, D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_COPY_DEST) };
        g_rtCl->ResourceBarrier(2, b);
        D3D12_TEXTURE_COPY_LOCATION dst = {};
        dst.pResource = g_s1Tex12;
        dst.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
        D3D12_TEXTURE_COPY_LOCATION src = {};
        src.pResource = g_s1Buf;
        src.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
        src.PlacedFootprint.Offset = (UINT64)copySlot * kS1N * kS1N * 4u;
        src.PlacedFootprint.Footprint.Format = DXGI_FORMAT_R32G32B32A32_UINT;
        src.PlacedFootprint.Footprint.Width = kS1N / 4u;
        src.PlacedFootprint.Footprint.Height = kS1N;
        src.PlacedFootprint.Footprint.Depth = 1;
        src.PlacedFootprint.Footprint.RowPitch = kS1N * 4u;
        g_rtCl->CopyTextureRegion(&dst, 0, (UINT)copySlot * kS1N, 0, &src, NULL);
        D3D12_RESOURCE_BARRIER back[2] = {
            rt_transition(g_s1Buf, D3D12_RESOURCE_STATE_COPY_SOURCE, D3D12_RESOURCE_STATE_UNORDERED_ACCESS),
            rt_transition(g_s1Tex12, D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_COMMON) };
        g_rtCl->ResourceBarrier(2, back);
        InterlockedIncrement(&g_s1Runs);
    }
    for (int j = 0; j < 2; ++j)
    {
        g_s1Pass[out][j] = g_s1Lv[j].pub;
    }
    g_s1PassCopy[out] = copySlot;
    // a status line every 30 s (log)
    static DWORD logT = 0;
    const DWORD now = GetTickCount();
    if (logT == 0)
    {
        logT = now;
    }
    if (now - logT > 30000)
    {
        logT = now;
        const LONG nl = InterlockedExchange(&g_s1DrawsLive, 0);
        const LONG no = InterlockedExchange(&g_s1DrawsOff, 0);
        char line[300];
        _snprintf_s(line, sizeof(line), _TRUNCATE, "mgsvcs_core: cached far sun map (ADR-0056 S1), last 30 s: used by %.0f %% of %ld sun "
            "draws; %ld passes, %ld light directions, %ld window steps; level 0 %s, level 1 %s", nl + no > 0 ? 100.0 * nl / (nl + no) :
            0.0, (long)(nl + no), (long)g_s1Runs, (long)g_s1Gens, (long)g_s1Moves, g_s1Lv[0].building ? "building" :
            (g_s1Lv[0].pub.valid ? "ready" : "none"), g_s1Lv[1].building ? "building" : (g_s1Lv[1].pub.valid ? "ready" : "none"));
        log_core(line);
    }
}

// rt_kick / rt_before_execute, D3D11 immediate context, when a pass's output is taken (after the wait for its fence, before the
// next pass may start): the slot that pass wrote goes into the private copy, and its published state becomes the sun pass's (a
// whole copy written, then the index flips: draws on other threads never see half of one)
static void rt_s1_take(ID3D11DeviceContext* ctx, UINT out)
{
    const int slot = g_s1PassCopy[out];
    if (slot >= 0 && slot < 4 && g_s1Priv11 != NULL && g_s1Tex11 != NULL)
    {
        D3D11_BOX box = { 0u, (UINT)slot * kS1N, 0u, kS1N / 4u, (UINT)slot * kS1N + kS1N, 1u };
        ctx->CopySubresourceRegion(g_s1Priv11, 0, 0, (UINT)slot * kS1N, 0, g_s1Tex11, 0, &box);
        g_s1PassCopy[out] = -1;   // taken (a second take of the same pass copies nothing new)
    }
    const LONG next = (g_s1ShowIdx & 1) ^ 1;
    g_s1Show[next][0] = g_s1Pass[out][0];
    g_s1Show[next][1] = g_s1Pass[out][1];
    InterlockedExchange(&g_s1ShowIdx, next);
}

// rt_sun_bind (any context): the constants for sunvis_s1.hlsli; returns the buffer to bind at b11 (zeros = off)
static ID3D11Buffer* rt_s1_cb(ID3D11DeviceContext* ctx, int raysLive)
{
    if (!g_rtSunCacheOk || !g_rtSunCache || !raysLive || g_s1Cb == NULL)
    {
        InterlockedExchange(&g_s1Live, 0);
        return g_s1OffCb;
    }
    S1Gen s[2];
    memcpy(s, g_s1Show[g_s1ShowIdx & 1], sizeof(s));
    const int lightOk = g_atmoFox.tick != 0 && GetTickCount() - g_atmoFox.tick < 2000 && g_atmoFox.lightDir[3] > 0.5f;
    int live = lightOk && s[0].valid && s[1].valid;
    if (live)
    {
        // every level built for a light within 2 deg of the current one (a jump: the moon taking over, the time slider)
        const float* Lc = g_atmoFox.lightDir;
        const float lc = sqrtf(Lc[0] * Lc[0] + Lc[1] * Lc[1] + Lc[2] * Lc[2]);
        for (int k = 0; k < 2 && live; ++k)
        {
            const float d = (s[k].L[0] * Lc[0] + s[k].L[1] * Lc[1] + s[k].L[2] * Lc[2]) / (lc > 1e-6f ? lc : 1.0f);
            live = d > 0.99939f;
        }
    }
    InterlockedExchange(&g_s1Live, live);
    InterlockedIncrement(live ? &g_s1DrawsLive : &g_s1DrawsOff);
    if (!live)
    {
        return g_s1OffCb;
    }
    float v[36] = {};
    for (int k = 0; k < 2; ++k)
    {
        v[0 + k * 4 + 0] = s[k].X[0];
        v[0 + k * 4 + 1] = s[k].X[1];
        v[0 + k * 4 + 2] = s[k].X[2];
        v[0 + k * 4 + 3] = kS1Cell[k];
        v[8 + k * 4 + 0] = s[k].Y[0];
        v[8 + k * 4 + 1] = s[k].Y[1];
        v[8 + k * 4 + 2] = s[k].Y[2];
        v[8 + k * 4 + 3] = s[k].dref;
        v[16 + k * 4 + 0] = s[k].L[0];
        v[16 + k * 4 + 1] = s[k].L[1];
        v[16 + k * 4 + 2] = s[k].L[2];
        v[16 + k * 4 + 3] = (float)s[k].slot;
        v[24 + k * 4 + 0] = (float)s[k].iu0;
        v[24 + k * 4 + 1] = (float)s[k].iv0;
        v[24 + k * 4 + 2] = (float)kS1N;
        v[24 + k * 4 + 3] = (float)kS1Margin;
    }
    v[32] = 1.0f;     // live
    v[33] = 0.15f;    // depth bias (m) on top of half a texel
    v[34] = 0.5f;     // normal offset (texels)
    ctx->UpdateSubresource(g_s1Cb, 0, NULL, v, 0, 0);
    return g_s1Cb;
}

// Home snapshots (mgsvcs_snapshot.h): the state the sun pass uses, one text line
static void rt_s1_snap_line(char* line, size_t size)
{
    S1Gen s[2];
    memcpy(s, g_s1Show[g_s1ShowIdx & 1], sizeof(s));
    _snprintf_s(line, size, _TRUNCATE, "S1 (cached far sun map) on %d ok %d live %ld runs %ld gens %ld moves %ld | L0 valid %d slot %d "
        "L (%.4f %.4f %.4f) dref %.1f window %d %d | L1 valid %d slot %d L (%.4f %.4f %.4f) dref %.1f window %d %d", g_rtSunCache,
        g_rtSunCacheOk, (long)g_s1Live, (long)g_s1Runs, (long)g_s1Gens, (long)g_s1Moves, s[0].valid, s[0].slot,
        (double)s[0].L[0], (double)s[0].L[1], (double)s[0].L[2], (double)s[0].dref, s[0].iu0, s[0].iv0, s[1].valid, s[1].slot,
        (double)s[1].L[0], (double)s[1].L[1], (double)s[1].L[2], (double)s[1].dref, s[1].iu0, s[1].iv0);
}

// Home snapshots: level 0's map in use (its slot of the private copy, 2048 x 2048 codes as 512 x 2048 uint4); NULL when none
static ID3D11Texture2D* g_s1SnapTex = NULL;

static ID3D11Texture2D* rt_s1_snap_prepare(ID3D11DeviceContext* ctx, int* slot)
{
    *slot = -1;
    const S1Gen& g = g_s1Show[g_s1ShowIdx & 1][0];
    if (g_s1Priv11 == NULL || !g.valid || ctx == NULL)
    {
        return NULL;
    }
    if (g_s1SnapTex == NULL)
    {
        ID3D11Device* dev = NULL;
        ctx->GetDevice(&dev);
        if (dev == NULL)
        {
            return NULL;
        }
        D3D11_TEXTURE2D_DESC td = {};
        td.Width = kS1N / 4u;
        td.Height = kS1N;
        td.MipLevels = 1;
        td.ArraySize = 1;
        td.Format = DXGI_FORMAT_R32G32B32A32_UINT;
        td.SampleDesc.Count = 1;
        td.Usage = D3D11_USAGE_DEFAULT;
        td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        dev->CreateTexture2D(&td, NULL, &g_s1SnapTex);
        dev->Release();
        if (g_s1SnapTex == NULL)
        {
            return NULL;
        }
    }
    D3D11_BOX box = { 0u, (UINT)g.slot * kS1N, 0u, kS1N / 4u, (UINT)g.slot * kS1N + kS1N, 1u };
    ctx->CopySubresourceRegion(g_s1SnapTex, 0, 0, 0, 0, g_s1Priv11, 0, &box);
    *slot = g.slot;
    return g_s1SnapTex;
}
