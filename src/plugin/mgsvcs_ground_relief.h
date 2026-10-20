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

enum { RELIEF_CS_SLOPES, RELIEF_CS_DFT, RELIEF_CS_SOLVE, RELIEF_CS_ROWSQ, RELIEF_CS_FINAL, RELIEF_CS_COUNT };
static const char* const kReliefEntries[RELIEF_CS_COUNT] = { "cs_slopes", "cs_dft", "cs_solve", "cs_rowsq", "cs_final" };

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
};

struct ReliefGpu
{
    ID3D11ComputeShader* cs[RELIEF_CS_COUNT];   // set by the caller (compiled its own way)
    UINT atlasW, n, tile, border, decim;
    ID3D11Buffer* buf[2];                       // complex fields, ping-pong
    ID3D11ShaderResourceView* bufS[2];
    ID3D11UnorderedAccessView* bufU[2];
    ID3D11Buffer* part;                         // RELIEF_MAXN row sums + RELIEF_LAYERS sigmas (texels)
    ID3D11UnorderedAccessView* partU;
    ID3D11Buffer* cb;
    ID3D11Texture2D* tex;                       // the relief array
    ID3D11ShaderResourceView* texS;
    ID3D11UnorderedAccessView* texU;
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
    r.atlasW = r.n = 0;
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
    return 1;
}

static void relief_clear(ID3D11DeviceContext* ctx, ReliefGpu& r)
{
    const float zero[4] = { 0.0f, 0.0f, 0.0f, 0.0f };
    ctx->ClearUnorderedAccessViewFloat(r.texU, zero);
}

// One layer: 9 dispatches (CS b0, t0..t1, u0..u2; CS b0 is put back, the other slots are left empty: the caller saves
// and restores them).
static void relief_build_layer(ID3D11DeviceContext* ctx, ReliefGpu& r, ID3D11ShaderResourceView* atlas, UINT layer,
    const ReliefParams& p)
{
    ID3D11Buffer* oCb = NULL;
    ctx->CSGetConstantBuffers(0, 1, &oCb);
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

// After the last layer: mips for the domain shader's distance-dependent reads.
static void relief_finish(ID3D11DeviceContext* ctx, ReliefGpu& r)
{
    ctx->GenerateMips(r.texS);
}
