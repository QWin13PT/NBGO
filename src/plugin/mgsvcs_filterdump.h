// ADR-0073 S0 (2026-10-28): the grade's real inputs saved once per automatic test run, so the filter system's look tables
// and gates (tools/filter_bake.py, tests/filter_gates.py) run on frames of the current lighting instead of the old dumps.
// At the game's grade bind (Fox sets resources before the shader): the image, the bloom, Fox's per-scene LUT strip, the eye
// step's tone-curve buffer (a, T, b, factor) and the film meter's state are copied to staging; a few frames later, on the
// immediate context (at_readback), each is written to <run dir>/grade_<name>.bin, described by a line of grade_inputs.txt:
// name width height view-format bytes-per-row.
//   - fd_request: the automatic run asks for one dump (at its start, before the first variant)
//   - fd_at_grade (HookPSSetShader, before film_bind): the copies
//   - fd_readback (at_readback): the files

struct FdPending
{
    std::string name;
    ID3D11Resource* staging;
    UINT w;
    UINT h;
    DXGI_FORMAT format;
    int buffer;
    int frames;
};
static std::vector<FdPending> g_fdPending;
static SRWLOCK g_fdLock = SRWLOCK_INIT;
static volatile LONG g_fdWant = 0;
static std::string g_fdDir;

static void fd_request(const std::string& dir)
{
    AcquireSRWLockExclusive(&g_fdLock);
    g_fdDir = dir;
    ReleaseSRWLockExclusive(&g_fdLock);
    InterlockedExchange(&g_fdWant, 1);
}

static UINT fd_bytes_per_pixel(DXGI_FORMAT f)
{
    switch (f)
    {
    case DXGI_FORMAT_R32G32B32A32_FLOAT:
    case DXGI_FORMAT_R32G32B32A32_TYPELESS:
        return 16;
    case DXGI_FORMAT_R16G16B16A16_FLOAT:
    case DXGI_FORMAT_R16G16B16A16_TYPELESS:
    case DXGI_FORMAT_R16G16B16A16_UNORM:
        return 8;
    case DXGI_FORMAT_R8G8B8A8_UNORM:
    case DXGI_FORMAT_R8G8B8A8_UNORM_SRGB:
    case DXGI_FORMAT_R8G8B8A8_TYPELESS:
    case DXGI_FORMAT_B8G8R8A8_UNORM:
    case DXGI_FORMAT_B8G8R8A8_UNORM_SRGB:
    case DXGI_FORMAT_B8G8R8A8_TYPELESS:
    case DXGI_FORMAT_B8G8R8X8_UNORM:
    case DXGI_FORMAT_R10G10B10A2_UNORM:
    case DXGI_FORMAT_R10G10B10A2_TYPELESS:
    case DXGI_FORMAT_R11G11B10_FLOAT:
    case DXGI_FORMAT_R32_FLOAT:
        return 4;
    default:
        return 0;   // unknown: whole rows as the GPU pitched them
    }
}

static void fd_copy_view(ID3D11DeviceContext* ctx, ID3D11Device* dev, ID3D11ShaderResourceView* srv, const char* name)
{
    if (srv == NULL)
    {
        return;
    }
    D3D11_SHADER_RESOURCE_VIEW_DESC vd = {};
    srv->GetDesc(&vd);
    ID3D11Resource* res = NULL;
    srv->GetResource(&res);
    if (res == NULL)
    {
        return;
    }
    FdPending p = {};
    p.name = name;
    p.format = vd.Format;
    D3D11_RESOURCE_DIMENSION dim = D3D11_RESOURCE_DIMENSION_UNKNOWN;
    res->GetType(&dim);
    if (dim == D3D11_RESOURCE_DIMENSION_TEXTURE2D)
    {
        D3D11_TEXTURE2D_DESC d = {};
        static_cast<ID3D11Texture2D*>(res)->GetDesc(&d);
        D3D11_TEXTURE2D_DESC sd = d;
        sd.MipLevels = 1;
        sd.ArraySize = 1;
        sd.SampleDesc.Count = 1;
        sd.SampleDesc.Quality = 0;
        sd.Usage = D3D11_USAGE_STAGING;
        sd.BindFlags = 0;
        sd.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        sd.MiscFlags = 0;
        ID3D11Texture2D* staging = NULL;
        if (d.SampleDesc.Count == 1 && SUCCEEDED(dev->CreateTexture2D(&sd, NULL, &staging)) && staging != NULL)
        {
            ctx->CopySubresourceRegion(staging, 0, 0, 0, 0, res, 0, NULL);
            p.staging = staging;
            p.w = d.Width;
            p.h = d.Height;
            if (p.format == DXGI_FORMAT_UNKNOWN)
            {
                p.format = d.Format;
            }
        }
    }
    else if (dim == D3D11_RESOURCE_DIMENSION_BUFFER)
    {
        D3D11_BUFFER_DESC d = {};
        static_cast<ID3D11Buffer*>(res)->GetDesc(&d);
        D3D11_BUFFER_DESC sd = {};
        sd.ByteWidth = d.ByteWidth;
        sd.Usage = D3D11_USAGE_STAGING;
        sd.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        ID3D11Buffer* staging = NULL;
        if (SUCCEEDED(dev->CreateBuffer(&sd, NULL, &staging)) && staging != NULL)
        {
            ctx->CopyResource(staging, res);
            p.staging = staging;
            p.w = d.ByteWidth;
            p.h = 1;
            p.buffer = 1;
        }
    }
    res->Release();
    if (p.staging != NULL)
    {
        AcquireSRWLockExclusive(&g_fdLock);
        g_fdPending.push_back(p);
        ReleaseSRWLockExclusive(&g_fdLock);
    }
}

// HookPSSetShader: `shader` is the game's grade (before any swap of ours)
static void fd_at_grade(ID3D11DeviceContext* ctx, ID3D11PixelShader* shader)
{
    if (g_fdWant == 0 || shader == NULL || shader != g_bloomGradeOrigPs || InterlockedExchange(&g_fdWant, 0) == 0)
    {
        return;
    }
    ID3D11Device* dev = NULL;
    ctx->GetDevice(&dev);
    if (dev == NULL)
    {
        return;
    }
    const UINT slots[3] = { g_bloomImageSlot, g_bloomTexSlot, g_gradeLutSlot };
    const char* names[3] = { "image", "bloom", "lutstrip" };
    for (int i = 0; i < 3; ++i)
    {
        ID3D11ShaderResourceView* srv = NULL;
        ctx->PSGetShaderResources(slots[i], 1, &srv);
        fd_copy_view(ctx, dev, srv, names[i]);
        gi_release((IUnknown**)&srv);
    }
    fd_copy_view(ctx, dev, g_eyeCurveSrv, "curve");   // a, T, b, factor (zeros when the eye step has not run)
    fd_copy_view(ctx, dev, g_filmStateSrv, "meter");  // x timing, y valid, z log2 average scene light
    dev->Release();
    log_core("mgsvcs_core: filter dump: the grade's inputs copied (ADR-0073 S0)");
}

// Immediate context (at_readback): the copies a few frames old, written as they are.
static void fd_readback(ID3D11DeviceContext* ctx)
{
    AcquireSRWLockExclusive(&g_fdLock);
    for (size_t i = 0; i < g_fdPending.size();)
    {
        FdPending& p = g_fdPending[i];
        if (++p.frames < 3)
        {
            ++i;
            continue;
        }
        D3D11_MAPPED_SUBRESOURCE m = {};
        const HRESULT hr = ctx->Map(p.staging, 0, D3D11_MAP_READ, D3D11_MAP_FLAG_DO_NOT_WAIT, &m);
        if (hr == DXGI_ERROR_WAS_STILL_DRAWING && p.frames < 120)
        {
            ++i;
            continue;
        }
        if (SUCCEEDED(hr))
        {
            const UINT bpp = fd_bytes_per_pixel(p.format);
            const UINT row = p.buffer ? p.w : (bpp != 0 ? p.w * bpp : m.RowPitch);
            const std::string path = g_fdDir + "\\grade_" + p.name + ".bin";
            FILE* f = NULL;
            if (fopen_s(&f, path.c_str(), "wb") == 0 && f != NULL)
            {
                for (UINT y = 0; y < p.h; ++y)
                {
                    fwrite((const unsigned char*)m.pData + (size_t)y * m.RowPitch, 1, row, f);
                }
                fclose(f);
            }
            ctx->Unmap(p.staging, 0);
            char line[200];
            _snprintf_s(line, sizeof(line), _TRUNCATE, "%s %u %u %d %u%s\n", p.name.c_str(), p.w, p.h, (int)p.format, row,
                p.buffer ? " buffer" : "");
            FILE* t = NULL;
            if (fopen_s(&t, (g_fdDir + "\\grade_inputs.txt").c_str(), "ab") == 0 && t != NULL)
            {
                fputs(line, t);
                fclose(t);
            }
        }
        p.staging->Release();
        g_fdPending.erase(g_fdPending.begin() + i);
    }
    ReleaseSRWLockExclusive(&g_fdLock);
}
