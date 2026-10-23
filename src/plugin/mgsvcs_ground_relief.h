// Ground relief build (ADR-0054): the dispatch chain of ground_relief_cs.hlsl, shared by the plugin (mgsvcs_ground.h)
// and the offline test (tests/emu/relief_emu.cpp), so the test runs the code that ships. Needs only d3d11.h.
//
// Sizes from Fox's terrain normal atlas (FINDINGS "Ground relief from the terrain textures"): 4 x 4 tiles of width / 4,
// each a period of tile x 15 / 16 texels inside a wrapped border of tile / 32 (NFetchTerrainMaterial2's atlas constants:
// 32/1024 offset, 960/1024 scale); the bottom-right tile is the packed low mips, not a layer. Periods above
// RELIEF_MAXN are averaged down (decim 2 or 4): the relief array holds one slice per layer, n x n, R16_FLOAT, in texels
// of that grid, with mips.
#pragma once
#include <d3d11.h>
#include <string.h>

#define RELIEF_LAYERS 16       // slices (layer 15 = the packed-mip tile: stays 0)
#define RELIEF_BUILT_LAYERS 15
#define RELIEF_MAXN 512        // ground_relief_cs.hlsl RELIEF_MAXN

enum { RELIEF_CS_SLOPES, RELIEF_CS_DFT, RELIEF_CS_SOLVE, RELIEF_CS_ROWSQ, RELIEF_CS_FINAL, RELIEF_CS_PROBE, RELIEF_CS_COUNT };
static const char* const kReliefEntries[RELIEF_CS_COUNT] = { "cs_slopes", "cs_dft", "cs_solve", "cs_rowsq", "cs_final", "cs_probe" };

struct ReliefParams
{
    float slopeMax;   // [ground] relief_slope_max
    float cutoff;     // relief_cutoff (fraction of the period)
    float top;        // relief_top (sigma)
    float soft;       // relief_soft (sigma)
};

struct ReliefCb   // cRelief (b0)
{
    UINT n, tile, border, decim;
    UINT layer, axis;
    INT dir;
    UINT pad;
    float slopeMax, cutoff, top, soft;
    float srcLod, aspect;   // texture mode (tile 0, ADR-0062): mip sampled, height / width of the texture
    UINT xRed, pad2;        // texture mode: 1 = x in R (BC1), 0 = x in A (BC3)
};

struct ReliefGpu
{
    ID3D11ComputeShader* cs[RELIEF_CS_COUNT];   // set by the caller (compiled its own way)
    UINT atlasW, n, tile, border, decim;        // tile 0 = texture mode (a pool of whole textures, ADR-0062)
    UINT slots;                                 // slices of the relief array (atlas: RELIEF_LAYERS)
    ID3D11SamplerState* smp;                    // texture mode: linear, wrap
    ID3D11Buffer* buf[2];                       // complex fields, ping-pong
    ID3D11ShaderResourceView* bufS[2];
    ID3D11UnorderedAccessView* bufU[2];
    ID3D11Buffer* part;                         // RELIEF_MAXN row sums + one sigma per slice (texels)
    ID3D11UnorderedAccessView* partU;
    ID3D11Buffer* cb;
    ID3D11Texture2D* tex;                       // the relief array
    ID3D11ShaderResourceView* texS;
    ID3D11UnorderedAccessView* texU;
    ID3D11Buffer* probe;                        // one fingerprint per atlas layer (amendment 3), RELIEF_LAYERS floats
    ID3D11UnorderedAccessView* probeU;
};

template <class T>
static void relief_rel(T*& p)
{
    if (p != NULL)
    {
        p->Release();
        p = NULL;
    }
}

// 0 when the atlas is not the 4 x 4 layout this expects
static int relief_sizes(UINT atlasW, UINT atlasH, UINT& n, UINT& tile, UINT& border, UINT& decim)
{
    if (atlasW != atlasH || atlasW < 512 || (atlasW & (atlasW - 1)) != 0)
    {
        return 0;
    }
    tile = atlasW / 4;
    border = tile / 32;
    UINT period = tile - 2 * border;
    decim = 1;
    while (period / decim > RELIEF_MAXN && decim < 4)
    {
        decim *= 2;
    }
    n = period / decim;
    return n <= RELIEF_MAXN && n * decim == period;
}

static void relief_release(ReliefGpu& r)
{
    for (int i = 0; i < 2; ++i)
    {
        relief_rel(r.bufS[i]);
        relief_rel(r.bufU[i]);
        relief_rel(r.buf[i]);
    }
    relief_rel(r.partU);
    relief_rel(r.part);
    relief_rel(r.cb);
    relief_rel(r.texS);
    relief_rel(r.texU);
    relief_rel(r.tex);
    relief_rel(r.probeU);
    relief_rel(r.probe);
    relief_rel(r.smp);
    r.atlasW = r.n = r.slots = 0;
}

// Buffers and the relief array for an atlas of this size (shaders are the caller's). Returns 0 on failure.
static int relief_create(ID3D11Device* dev, ReliefGpu& r, UINT atlasW, UINT atlasH)
{
    relief_release(r);
    UINT n = 0, tile = 0, border = 0, decim = 0;
    if (!relief_sizes(atlasW, atlasH, n, tile, border, decim))
    {
        return 0;
    }
    int ok = 1;
    for (int i = 0; i < 2 && ok; ++i)
    {
        D3D11_BUFFER_DESC bd = {};
        bd.ByteWidth = n * n * 8;
        bd.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS;
        bd.MiscFlags = D3D11_RESOURCE_MISC_BUFFER_STRUCTURED;
        bd.StructureByteStride = 8;
        ok = SUCCEEDED(dev->CreateBuffer(&bd, NULL, &r.buf[i])) &&
             SUCCEEDED(dev->CreateShaderResourceView(r.buf[i], NULL, &r.bufS[i])) &&
             SUCCEEDED(dev->CreateUnorderedAccessView(r.buf[i], NULL, &r.bufU[i]));
    }
    if (ok)
    {
        D3D11_BUFFER_DESC bd = {};
        bd.ByteWidth = (RELIEF_MAXN + RELIEF_LAYERS) * 4;
        bd.BindFlags = D3D11_BIND_UNORDERED_ACCESS;
        bd.MiscFlags = D3D11_RESOURCE_MISC_BUFFER_STRUCTURED;
        bd.StructureByteStride = 4;
        ok = SUCCEEDED(dev->CreateBuffer(&bd, NULL, &r.part)) && SUCCEEDED(dev->CreateUnorderedAccessView(r.part, NULL, &r.partU));
    }
    if (ok)
    {
        D3D11_BUFFER_DESC bd = {};
        bd.ByteWidth = RELIEF_LAYERS * 4;
        bd.BindFlags = D3D11_BIND_UNORDERED_ACCESS;
        bd.MiscFlags = D3D11_RESOURCE_MISC_BUFFER_STRUCTURED;
        bd.StructureByteStride = 4;
        ok = SUCCEEDED(dev->CreateBuffer(&bd, NULL, &r.probe)) && SUCCEEDED(dev->CreateUnorderedAccessView(r.probe, NULL, &r.probeU));
    }
    if (ok)
    {
        D3D11_BUFFER_DESC bd = {};
        bd.ByteWidth = sizeof(ReliefCb);
        bd.Usage = D3D11_USAGE_DEFAULT;
        bd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
        ok = SUCCEEDED(dev->CreateBuffer(&bd, NULL, &r.cb));
    }
    if (ok)
    {
        D3D11_TEXTURE2D_DESC td = {};
        td.Width = n;
        td.Height = n;
        td.MipLevels = 0;   // full chain
        td.ArraySize = RELIEF_LAYERS;
        td.Format = DXGI_FORMAT_R16_FLOAT;
        td.SampleDesc.Count = 1;
        td.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET | D3D11_BIND_UNORDERED_ACCESS;
        td.MiscFlags = D3D11_RESOURCE_MISC_GENERATE_MIPS;
        ok = SUCCEEDED(dev->CreateTexture2D(&td, NULL, &r.tex)) && SUCCEEDED(dev->CreateShaderResourceView(r.tex, NULL, &r.texS));
        if (ok)
        {
            D3D11_UNORDERED_ACCESS_VIEW_DESC ud = {};
            ud.Format = DXGI_FORMAT_R16_FLOAT;
            ud.ViewDimension = D3D11_UAV_DIMENSION_TEXTURE2DARRAY;
            ud.Texture2DArray.MipSlice = 0;
            ud.Texture2DArray.FirstArraySlice = 0;
            ud.Texture2DArray.ArraySize = RELIEF_LAYERS;
            ok = SUCCEEDED(dev->CreateUnorderedAccessView(r.tex, &ud, &r.texU));
        }
    }
    if (!ok)
    {
        relief_release(r);
        return 0;
    }
    r.atlasW = atlasW;
    r.n = n;
    r.tile = tile;
    r.border = border;
    r.decim = decim;
    r.slots = RELIEF_LAYERS;
    return 1;
}

// Texture mode (ADR-0062 wall relief): a pool of `slots` heights, n x n each (n <= RELIEF_MAXN), for whole textures
// that repeat. Same buffers as an atlas build, plus the sampler cs_slopes reads the texture with. Returns 0 on failure.
static int relief_create_pool(ID3D11Device* dev, ReliefGpu& r, UINT n, UINT slots)
{
    relief_release(r);
    if (n == 0 || n > RELIEF_MAXN || slots == 0 || slots > 2048)
    {
        return 0;
    }
    int ok = 1;
    for (int i = 0; i < 2 && ok; ++i)
    {
        D3D11_BUFFER_DESC bd = {};
        bd.ByteWidth = n * n * 8;
        bd.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS;
        bd.MiscFlags = D3D11_RESOURCE_MISC_BUFFER_STRUCTURED;
        bd.StructureByteStride = 8;
        ok = SUCCEEDED(dev->CreateBuffer(&bd, NULL, &r.buf[i])) &&
             SUCCEEDED(dev->CreateShaderResourceView(r.buf[i], NULL, &r.bufS[i])) &&
             SUCCEEDED(dev->CreateUnorderedAccessView(r.buf[i], NULL, &r.bufU[i]));
    }
    if (ok)
    {
        D3D11_BUFFER_DESC bd = {};
        bd.ByteWidth = (RELIEF_MAXN + slots) * 4;
        bd.BindFlags = D3D11_BIND_UNORDERED_ACCESS;
        bd.MiscFlags = D3D11_RESOURCE_MISC_BUFFER_STRUCTURED;
        bd.StructureByteStride = 4;
        ok = SUCCEEDED(dev->CreateBuffer(&bd, NULL, &r.part)) && SUCCEEDED(dev->CreateUnorderedAccessView(r.part, NULL, &r.partU));
    }
    if (ok)
    {
        D3D11_BUFFER_DESC bd = {};
        bd.ByteWidth = sizeof(ReliefCb);
        bd.Usage = D3D11_USAGE_DEFAULT;
        bd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
        ok = SUCCEEDED(dev->CreateBuffer(&bd, NULL, &r.cb));
    }
    if (ok)
    {
        D3D11_SAMPLER_DESC sd = {};
        sd.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
        sd.AddressU = sd.AddressV = sd.AddressW = D3D11_TEXTURE_ADDRESS_WRAP;
        sd.MaxLOD = D3D11_FLOAT32_MAX;
        ok = SUCCEEDED(dev->CreateSamplerState(&sd, &r.smp));
    }
    if (ok)
    {
        D3D11_TEXTURE2D_DESC td = {};
        td.Width = n;
        td.Height = n;
        td.MipLevels = 0;
        td.ArraySize = slots;
        td.Format = DXGI_FORMAT_R16_FLOAT;
        td.SampleDesc.Count = 1;
        td.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET | D3D11_BIND_UNORDERED_ACCESS;
        td.MiscFlags = D3D11_RESOURCE_MISC_GENERATE_MIPS;
        ok = SUCCEEDED(dev->CreateTexture2D(&td, NULL, &r.tex)) && SUCCEEDED(dev->CreateShaderResourceView(r.tex, NULL, &r.texS));
        if (ok)
        {
            D3D11_UNORDERED_ACCESS_VIEW_DESC ud = {};
            ud.Format = DXGI_FORMAT_R16_FLOAT;
            ud.ViewDimension = D3D11_UAV_DIMENSION_TEXTURE2DARRAY;
            ud.Texture2DArray.ArraySize = slots;
            ok = SUCCEEDED(dev->CreateUnorderedAccessView(r.tex, &ud, &r.texU));
        }
    }
    if (!ok)
    {
        relief_release(r);
        return 0;
    }
    r.atlasW = 0;
    r.n = n;
    r.tile = 0;
    r.border = 0;
    r.decim = 1;
    r.slots = slots;
    return 1;
}

static void relief_clear(ID3D11DeviceContext* ctx, ReliefGpu& r)
{
    const float zero[4] = { 0.0f, 0.0f, 0.0f, 0.0f };
    ctx->ClearUnorderedAccessViewFloat(r.texU, zero);
}

// The passes of one build (slice c.layer from `atlas`): 8 dispatches (CS b0, t0..t1, u0..u2; CS b0 is put back, the
// other slots are left empty: the caller saves and restores them).
static void relief_run(ID3D11DeviceContext* ctx, ReliefGpu& r, ID3D11ShaderResourceView* atlas, ReliefCb& c)
{
    ID3D11Buffer* oCb = NULL;
    ctx->CSGetConstantBuffers(0, 1, &oCb);
    ctx->CSSetConstantBuffers(0, 1, &r.cb);
    ID3D11ShaderResourceView* noS[2] = { NULL, NULL };
    ID3D11UnorderedAccessView* noU[3] = { NULL, NULL, NULL };
    const UINT g8 = (r.n + 7) / 8;
    // pass: cs, axis, dir, source (-1 = the atlas), destination buffer
    struct Pass { int cs, axis, dir, src, dst; };
    static const Pass kPasses[] = {
        { RELIEF_CS_SLOPES, 0, 0, -1, 0 },
        { RELIEF_CS_DFT, 0, -1, 0, 1 },    // rows, forward
        { RELIEF_CS_DFT, 1, -1, 1, 0 },    // columns, forward
        { RELIEF_CS_SOLVE, 0, 0, 0, 1 },
        { RELIEF_CS_DFT, 1, 1, 1, 0 },     // columns, inverse
        { RELIEF_CS_DFT, 0, 1, 0, 1 },     // rows, inverse: h x N^2 in buffer 1
        { RELIEF_CS_ROWSQ, 0, 0, 1, -1 },
        { RELIEF_CS_FINAL, 0, 0, 1, -1 },
    };
    for (size_t k = 0; k < sizeof(kPasses) / sizeof(kPasses[0]); ++k)
    {
        const Pass& s = kPasses[k];
        c.axis = (UINT)s.axis;
        c.dir = s.dir;
        ctx->UpdateSubresource(r.cb, 0, NULL, &c, 0, 0);
        ctx->CSSetShaderResources(0, 2, noS);
        ctx->CSSetUnorderedAccessViews(0, 3, noU, NULL);
        ID3D11ShaderResourceView* in[2] = { s.src < 0 ? atlas : NULL, s.src >= 0 ? r.bufS[s.src] : NULL };
        ID3D11UnorderedAccessView* out[3] = { s.dst >= 0 ? r.bufU[s.dst] : NULL, r.partU,
            s.cs == RELIEF_CS_FINAL ? r.texU : NULL };
        ctx->CSSetShaderResources(0, 2, in);
        ctx->CSSetUnorderedAccessViews(0, 3, out, NULL);
        ctx->CSSetShader(r.cs[s.cs], NULL, 0);
        if (s.cs == RELIEF_CS_DFT || s.cs == RELIEF_CS_ROWSQ)
        {
            ctx->Dispatch(r.n, 1, 1);   // one group per line
        }
        else
        {
            ctx->Dispatch(g8, g8, 1);
        }
    }
    ctx->CSSetShaderResources(0, 2, noS);
    ctx->CSSetUnorderedAccessViews(0, 3, noU, NULL);
    ctx->CSSetConstantBuffers(0, 1, &oCb);
    relief_rel(oCb);
}

// One atlas layer into its slice.
static void relief_build_layer(ID3D11DeviceContext* ctx, ReliefGpu& r, ID3D11ShaderResourceView* atlas, UINT layer,
    const ReliefParams& p)
{
    ReliefCb c = {};
    c.n = r.n;
    c.tile = r.tile;
    c.border = r.border;
    c.decim = r.decim;
    c.layer = layer;
    c.slopeMax = p.slopeMax;
    c.cutoff = p.cutoff;
    c.top = p.top;
    c.soft = p.soft;
    relief_run(ctx, r, atlas, c);
}

// Texture mode (ADR-0062): one whole texture of srcW x srcH texels as the game holds it into pool slot `slot`. It is
// sampled from the mip nearest to n wide (never below mip 0); the y slopes are scaled by srcH / srcW. CS s0 is put back.
static void relief_build_texture(ID3D11DeviceContext* ctx, ReliefGpu& r, ID3D11ShaderResourceView* tex, UINT srcW, UINT srcH,
    int xRed, UINT slot, const ReliefParams& p)
{
    if (r.tile != 0 || slot >= r.slots || srcW == 0 || srcH == 0)
    {
        return;
    }
    ReliefCb c = {};
    c.n = r.n;
    c.decim = 1;
    c.layer = slot;
    c.slopeMax = p.slopeMax;
    c.cutoff = p.cutoff;
    c.top = p.top;
    c.soft = p.soft;
    UINT lod = 0;
    while ((srcW >> (lod + 1)) >= r.n) ++lod;
    c.srcLod = (float)lod;
    c.aspect = (float)srcH / (float)srcW;
    c.xRed = xRed ? 1u : 0u;
    ID3D11SamplerState* oS = NULL;
    ctx->CSGetSamplers(0, 1, &oS);
    ctx->CSSetSamplers(0, 1, &r.smp);
    relief_run(ctx, r, tex, c);
    ctx->CSSetSamplers(0, 1, &oS);
    relief_rel(oS);
}

// Fingerprints of every atlas layer into r.probe (one dispatch; CS b0, t0, u4 used and cleared, b0 put back). Copy
// r.probe to a staging buffer to read them (amendment 3: layers rewritten in place are rebuilt).
static void relief_probe(ID3D11DeviceContext* ctx, ReliefGpu& r, ID3D11ShaderResourceView* atlas)
{
    ID3D11Buffer* oCb = NULL;
    ctx->CSGetConstantBuffers(0, 1, &oCb);
    ReliefCb c = {};
    c.n = r.n;
    c.tile = r.tile;
    c.border = r.border;
    c.decim = r.decim;
    ctx->UpdateSubresource(r.cb, 0, NULL, &c, 0, 0);
    ctx->CSSetConstantBuffers(0, 1, &r.cb);
    ctx->CSSetShaderResources(0, 1, &atlas);
    ctx->CSSetUnorderedAccessViews(4, 1, &r.probeU, NULL);
    ctx->CSSetShader(r.cs[RELIEF_CS_PROBE], NULL, 0);
    ctx->Dispatch(RELIEF_LAYERS, 1, 1);
    ID3D11ShaderResourceView* noS = NULL;
    ID3D11UnorderedAccessView* noU = NULL;
    ctx->CSSetShaderResources(0, 1, &noS);
    ctx->CSSetUnorderedAccessViews(4, 1, &noU, NULL);
    ctx->CSSetConstantBuffers(0, 1, &oCb);
    relief_rel(oCb);
}

// After the last layer: mips for the domain shader's distance-dependent reads.
static void relief_finish(ID3D11DeviceContext* ctx, ReliefGpu& r)
{
    ctx->GenerateMips(r.texS);
}

// Fox's road decals drawn from above (ADR-0054 amendment 1). NewTerrain_Decal_vs computes clip = rows 4..7 of cVSScene
// (m_projection) x m_viewWorld x position, and clips the decal by four planes given in the camera's clip space
// (VsUserWork g_clipPlaneList, VS b7: each road segment is cut out by its two ends and two sides; read from its debug
// source). Rows 4..7 := T = O x inverse view, O orthographic over the world window [x0, x0 + size] x [z0, z0 + size]
// (texel u along +x, v along +z; depth from the world height, so T can be inverted), make the same draw land from above.
// A plane p in camera clip space then becomes (P T^-1)^T p in ours (P = the camera's rows 4..7): planeXf holds that
// matrix (row-major: plane_out = planeXf x plane_in). sc = the scene constants as floats (rows 4..7 projection, 8..11
// view, 20 eye); rows47 / planeXf: 16 floats each. Returns 0 when a matrix cannot be inverted.
static int relief_invert4(const double m[4][4], double out[4][4])
{
    double a[4][8];
    for (int r = 0; r < 4; ++r)
    {
        for (int c = 0; c < 4; ++c)
        {
            a[r][c] = m[r][c];
            a[r][c + 4] = r == c ? 1.0 : 0.0;
        }
    }
    for (int c = 0; c < 4; ++c)
    {
        int piv = c;
        for (int r = c + 1; r < 4; ++r)
        {
            if ((a[r][c] < 0 ? -a[r][c] : a[r][c]) > (a[piv][c] < 0 ? -a[piv][c] : a[piv][c])) piv = r;
        }
        if ((a[piv][c] < 0 ? -a[piv][c] : a[piv][c]) < 1e-20) return 0;
        for (int k = 0; k < 8; ++k) { double t = a[c][k]; a[c][k] = a[piv][k]; a[piv][k] = t; }
        double d = a[c][c];
        for (int k = 0; k < 8; ++k) a[c][k] /= d;
        for (int r = 0; r < 4; ++r)
        {
            if (r == c) continue;
            double f = a[r][c];
            for (int k = 0; k < 8; ++k) a[r][k] -= f * a[c][k];
        }
    }
    for (int r = 0; r < 4; ++r) for (int c = 0; c < 4; ++c) out[r][c] = a[r][c + 4];
    return 1;
}

static int relief_roadtop_matrices(const float* sc, float x0, float z0, float size, float* rows47, float* planeXf)
{
    double V[4][4], P[4][4];
    for (int r = 0; r < 4; ++r)
    {
        for (int c = 0; c < 4; ++c)
        {
            P[r][c] = sc[(4 + r) * 4 + c];
            V[r][c] = sc[(8 + r) * 4 + c];
        }
    }
    double S = size;
    double O[4][4] = {
        { 2.0 / S, 0.0, 0.0, -2.0 * x0 / S - 1.0 },
        { 0.0, 0.0, -2.0 / S, 2.0 * z0 / S + 1.0 },
        { 0.0, 1.0 / 4000.0, 0.0, 0.5 - sc[81] / 4000.0 },   // depth 0.5 at eye height, +-2 km stays inside 0..1
        { 0.0, 0.0, 0.0, 1.0 } };
    double Vi[4][4], T[4][4], Ti[4][4], M[4][4];
    if (!relief_invert4(V, Vi)) return 0;
    for (int r = 0; r < 4; ++r)
        for (int c = 0; c < 4; ++c)
        {
            double v = 0.0;
            for (int k = 0; k < 4; ++k) v += O[r][k] * Vi[k][c];
            T[r][c] = v;
        }
    if (!relief_invert4(T, Ti)) return 0;
    for (int r = 0; r < 4; ++r)
        for (int c = 0; c < 4; ++c)
        {
            double v = 0.0;
            for (int k = 0; k < 4; ++k) v += P[r][k] * Ti[k][c];
            M[r][c] = v;
        }
    for (int r = 0; r < 4; ++r)
    {
        for (int c = 0; c < 4; ++c)
        {
            rows47[r * 4 + c] = (float)T[r][c];
            planeXf[r * 4 + c] = (float)M[c][r];   // transpose
        }
    }
    return 1;
}
