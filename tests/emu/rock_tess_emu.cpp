// Rock / cliff tessellation, offline (ADR-0062 amendment 8). For each exported draw of Fox's layered Afghan rock / cliff
// shaders (fox3ddf_blin_lym_subnm_nu PS 9eb0160f77826c1a, fox3ddf_blin_ly_sbl_2snm_nu PS 709aad56cac3109a;
// tools/rdc_export_draws.py), always with Fox's own pixel shader:
//   T0    Fox's vertex shader rebuilt from its own source (mgsvcs_fox_source.h) with each subset of the USE_* macros it
//         tests: bit-exact with Fox's on the three G-buffer targets
//   FLAT  src/shaders/custom/rock_tess.hlsli appended to that source: vs_tess + hs_main + ds_main with no displacement:
//         Fox's picture again (the tessellated triangles lie on Fox's; only rounding)
//   ON    the model's main normal map's heights (the plugin's relief build, texture mode), centred on their mean, move
//         the surface in and out: pixels changed, depth moved, holes (uncovered pixels with the surface all round them:
//         cracks at uv seams), images at the capture's view and zoomed 4x on the rock (Fox left, tessellated right):
//         _lit (Fox's normal-map lighting), _holes (red), _shape (the depth buffer lit: what depth effects see)
// RESULT PASS when T0 is bit-exact and FLAT within 1 / 255 on 99.9 % of values; the images are for the eye.
// Settings (environment): MGSVCS_RT_STRENGTH (1), MGSVCS_RT_DEEPEST (soft limit either way, m, 0.3), MGSVCS_RT_EDGE (px, 8),
// MGSVCS_RT_HOLD_RIMS (0; 1 holds the open edges in place like the seams).
// Usage: rock_tess_emu.exe <capture folder under captures\emu> <image folder>   (repo root)
#define BLINN_NO_MAIN
#include "blinn_ps_emu.cpp"
#include <algorithm>
#include <array>
#include <map>

static float g_zoom = 1.0f, g_zoomCx = 0.0f, g_zoomCy = 0.0f;   // the capture's camera magnified about (cx, cy) in NDC
static ID3D11Texture2D* g_depth = nullptr;                     // reversed depth like Fox's G-buffer pass: cleared to 0,
static ID3D11DepthStencilView* g_dsv = nullptr;                // GREATER_EQUAL, written (DEPTH 1 1 7 at the rock draws)

// m_projection as BindVs gives it (cScene floats 16..31, column-major, mul(v, M), w = view z), magnified g_zoom times
// about (g_zoomCx, g_zoomCy).
static void ZoomProjection(float* f)
{
    if (g_zoom == 1.0f) return;
    f[16] *= g_zoom;
    f[17] *= g_zoom;
    f[18] = g_zoom * (f[18] - g_zoomCx * f[30]);
    f[20] *= g_zoom;
    f[21] *= g_zoom;
    f[22] = g_zoom * (f[22] - g_zoomCy * f[30]);
}

// The draw's VS constants to VS (and DS), the projection zoomed.
static void BindVs(const Draw& d, bool ds)
{
    for (auto& c : d.cbs)
    {
        if (c.stage != "VS") continue;
        std::vector<char> b = ReadFile(c.file);
        if (c.slot == 2 && b.size() >= 32 * 4) ZoomProjection((float*)b.data());
        ID3D11Buffer* cb = MakeBuffer(b.data(), b.size(), D3D11_BIND_CONSTANT_BUFFER);
        g_ctx->VSSetConstantBuffers(c.slot, 1, &cb);
        if (ds) g_ctx->DSSetConstantBuffers(c.slot, 1, &cb);
        cb->Release();
    }
}

struct Stages
{
    ID3DBlob* vsCode = nullptr;   // for the input layout
    ID3D11VertexShader* vs = nullptr;
    ID3D11HullShader* hs = nullptr;
    ID3D11DomainShader* ds = nullptr;
};

// One draw: Fox's pixel shader and bindings, our vertex stages (a patch list when hs / ds are set).
static void DrawRock(const Draw& d, const MDraw& m, const Stages& st, ID3D11PixelShader* ps, Frame& f, int w, int h,
    const std::function<void()>& extra = std::function<void()>())
{
    g_ctx->ClearState();
    BindVs(d, st.ds != nullptr);
    BindStage(d, "PS");
    std::vector<char> packed;
    std::vector<D3D11_INPUT_ELEMENT_DESC> ie;
    UINT stride = 0;
    UINT n = Expand(m, packed, ie, stride);
    ID3D11InputLayout* il = nullptr;
    g_dev->CreateInputLayout(ie.data(), (UINT)ie.size(), st.vsCode->GetBufferPointer(), st.vsCode->GetBufferSize(), &il);
    ID3D11Buffer* vb = MakeBuffer(packed.data(), packed.size(), D3D11_BIND_VERTEX_BUFFER);
    UINT off = 0;
    g_ctx->IASetVertexBuffers(0, 1, &vb, &stride, &off);
    g_ctx->IASetInputLayout(il);
    g_ctx->IASetPrimitiveTopology(st.hs ? D3D11_PRIMITIVE_TOPOLOGY_3_CONTROL_POINT_PATCHLIST : D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    g_ctx->VSSetShader(st.vs, nullptr, 0);
    g_ctx->HSSetShader(st.hs, nullptr, 0);
    g_ctx->DSSetShader(st.ds, nullptr, 0);
    g_ctx->PSSetShader(ps, nullptr, 0);
    D3D11_RASTERIZER_DESC rd = {};
    rd.FillMode = D3D11_FILL_SOLID;
    rd.CullMode = CullOf(m.cull);
    rd.FrontCounterClockwise = m.frontCCW ? TRUE : FALSE;
    rd.DepthClipEnable = TRUE;
    ID3D11RasterizerState* rs = nullptr;
    g_dev->CreateRasterizerState(&rd, &rs);
    g_ctx->RSSetState(rs);
    D3D11_VIEWPORT vp = { 0, 0, (float)w, (float)h, 0, 1 };
    g_ctx->RSSetViewports(1, &vp);
    D3D11_DEPTH_STENCIL_DESC dd = {};
    dd.DepthEnable = TRUE;
    dd.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ALL;
    dd.DepthFunc = D3D11_COMPARISON_GREATER_EQUAL;
    ID3D11DepthStencilState* dss = nullptr;
    g_dev->CreateDepthStencilState(&dd, &dss);
    g_ctx->ClearDepthStencilView(g_dsv, D3D11_CLEAR_DEPTH, 0.0f, 0);
    g_ctx->OMSetDepthStencilState(dss, 0);
    g_ctx->OMSetRenderTargets(3, f.rtv, g_dsv);
    if (extra) extra();
    g_ctx->Draw(n, 0);
    g_ctx->ClearState();
    dss->Release();
    rs->Release();
    vb->Release();
    il->Release();
}

static ID3DBlob* CompileEntry(const std::string& src, const std::vector<std::string>& defs, const char* entry, const char* target)
{
    std::vector<D3D_SHADER_MACRO> mac;
    for (auto& d : defs) mac.push_back({ d.c_str(), "1" });
    mac.push_back({ nullptr, nullptr });
    ID3DBlob* b = nullptr;
    ID3DBlob* e = nullptr;
    if (FAILED(D3DCompile(src.data(), src.size(), "fox_vs", mac.data(), nullptr, entry, target, D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &b, &e)))
    {
        printf("   %s: compile failed: %s\n", entry, e ? (const char*)e->GetBufferPointer() : "?");
        if (e) e->Release();
        return nullptr;
    }
    if (e) e->Release();
    return b;
}

static float HalfToFloat(unsigned short v)
{
    const unsigned s = (v >> 15) & 1, e = (v >> 10) & 31, m = v & 1023;
    const float f = e == 0 ? ldexpf((float)m, -24) : (e == 31 ? INFINITY : ldexpf((float)(m | 1024), (int)e - 25));
    return s ? -f : f;
}

// rock_tess.hlsli's t_rtVert for the draw as Expand lays it out (one vertex per triangle corner): per vertex the mean
// |dP/du| of the zw set over the triangles at its position (model units), and 1 (held in place) where vertices at one
// position have different zw (a uv seam) or the position is on an open edge of the mesh (an edge of one triangle only:
// where the model meets the ground or the next model, which do not move with it). The plugin would make the same from
// the mesh once (a compute pass); here from the export.
static ID3D11ShaderResourceView* VertexInfo(const MDraw& m, size_t& seams, size_t& rims, size_t& stretched, float& mpuMedian)
{
    std::vector<char> packed;
    std::vector<D3D11_INPUT_ELEMENT_DESC> ie;
    UINT stride = 0;
    const UINT nv = Expand(m, packed, ie, stride);
    UINT offPos = 0, offZw = 0;
    int haveZw = 0;
    for (auto& e : ie)
    {
        if (strcmp(e.SemanticName, "POSITION") == 0 && e.SemanticIndex == 0) offPos = e.AlignedByteOffset;
        if (strcmp(e.SemanticName, "TEXCOORD") == 0 && e.SemanticIndex == 2 && e.Format == DXGI_FORMAT_R16G16_FLOAT)
        {
            offZw = e.AlignedByteOffset;
            haveZw = 1;
        }
    }
    if (!haveZw || nv < 3)
    {
        return nullptr;
    }
    std::vector<float> P(nv * 3), Z(nv * 2);
    for (UINT v = 0; v < nv; ++v)
    {
        memcpy(&P[v * 3], &packed[(size_t)v * stride + offPos], 12);
        const unsigned short* z = (const unsigned short*)&packed[(size_t)v * stride + offZw];
        Z[v * 2] = HalfToFloat(z[0]);
        Z[v * 2 + 1] = HalfToFloat(z[1]);
    }
    struct Acc { double sum = 0.0; int count = 0; float z0 = 0.0f, z1 = 0.0f; int haveZ = 0, seam = 0, rim = 0; float stretch = 0.0f; };
    typedef std::array<long long, 3> Key;
    std::map<Key, Acc> byPos;
    auto key = [&](UINT v) {
        return Key{ llround(P[v * 3] * 1e4), llround(P[v * 3 + 1] * 1e4), llround(P[v * 3 + 2] * 1e4) };
    };
    std::map<std::pair<Key, Key>, int> edges;   // by position, either direction
    for (UINT t = 0; t + 2 < nv; t += 3)
    {
        for (UINT c = 0; c < 3; ++c)
        {
            Key a = key(t + c), b = key(t + (c + 1) % 3);
            if (b < a) std::swap(a, b);
            ++edges[std::make_pair(a, b)];
        }
    }
    for (auto& e : edges)
    {
        if (e.second == 1)
        {
            byPos[e.first.first].rim = 1;
            byPos[e.first.second].rim = 1;
        }
    }
    // per triangle |dP/du| and log(|dP/dv| / |dP/du|): the map's stretch (0 = square texels)
    std::vector<float> triMpu(nv / 3, 0.0f), triAniso(nv / 3, 0.0f);
    std::vector<char> triOk(nv / 3, 0);
    for (UINT t = 0; t + 2 < nv; t += 3)
    {
        const float e1u = Z[(t + 1) * 2] - Z[t * 2], e1v = Z[(t + 1) * 2 + 1] - Z[t * 2 + 1];
        const float e2u = Z[(t + 2) * 2] - Z[t * 2], e2v = Z[(t + 2) * 2 + 1] - Z[t * 2 + 1];
        const float det = e1u * e2v - e2u * e1v;
        if (fabsf(det) < 1e-12f) continue;
        float pu[3], pv[3];
        for (int k = 0; k < 3; ++k)
        {
            const float q1 = P[(t + 1) * 3 + k] - P[t * 3 + k], q2 = P[(t + 2) * 3 + k] - P[t * 3 + k];
            pu[k] = (q1 * e2v - q2 * e1v) / det;
            pv[k] = (q2 * e1u - q1 * e2u) / det;
        }
        triMpu[t / 3] = sqrtf(pu[0] * pu[0] + pu[1] * pu[1] + pu[2] * pu[2]);
        const float mpv = sqrtf(pv[0] * pv[0] + pv[1] * pv[1] + pv[2] * pv[2]);
        if (triMpu[t / 3] <= 0.0f || mpv <= 0.0f) continue;
        triAniso[t / 3] = logf(mpv / triMpu[t / 3]);
        triOk[t / 3] = 1;
    }
    std::vector<float> an;
    for (size_t k = 0; k < triOk.size(); ++k)
    {
        if (triOk[k]) an.push_back(triAniso[k]);
    }
    std::sort(an.begin(), an.end());
    const float anMed = an.empty() ? 0.0f : an[an.size() / 2];
    for (UINT t = 0; t + 2 < nv; t += 3)
    {
        if (!triOk[t / 3]) continue;
        // the map stretched against the rest of the mesh (2x to 3x): its heights are smears there, held at 0
        const float s = (fabsf(triAniso[t / 3] - anMed) - logf(2.0f)) / (logf(3.0f) - logf(2.0f));
        const float stretch = s < 0.0f ? 0.0f : (s > 1.0f ? 1.0f : s);
        for (UINT c = 0; c < 3; ++c)
        {
            Acc& a = byPos[key(t + c)];
            a.sum += triMpu[t / 3];
            ++a.count;
            a.stretch = stretch > a.stretch ? stretch : a.stretch;
        }
    }
    for (UINT v = 0; v < nv; ++v)
    {
        Acc& a = byPos[key(v)];
        if (!a.haveZ)
        {
            a.z0 = Z[v * 2];
            a.z1 = Z[v * 2 + 1];
            a.haveZ = 1;
        }
        else if (fabsf(a.z0 - Z[v * 2]) > 1e-3f || fabsf(a.z1 - Z[v * 2 + 1]) > 1e-3f)
        {
            a.seam = 1;
        }
    }
    std::vector<float> info(nv * 3);
    seams = 0;
    rims = 0;
    stretched = 0;
    for (auto& kv : byPos)
    {
        seams += kv.second.seam;
        rims += kv.second.rim;
    }
    for (UINT v = 0; v < nv; ++v)
    {
        const Acc& a = byPos[key(v)];
        info[v * 3] = a.count ? (float)(a.sum / a.count) : 0.0f;
        info[v * 3 + 1] = a.seam ? 1.0f : a.stretch;
        info[v * 3 + 2] = (float)a.rim;
        stretched += a.stretch >= 1.0f;
    }
    std::vector<float> sorted = triMpu;
    std::sort(sorted.begin(), sorted.end());
    mpuMedian = sorted.empty() ? 0.0f : sorted[sorted.size() / 2];
    D3D11_BUFFER_DESC bd = {};
    bd.ByteWidth = nv * 12;
    bd.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    bd.MiscFlags = D3D11_RESOURCE_MISC_BUFFER_STRUCTURED;
    bd.StructureByteStride = 12;
    D3D11_SUBRESOURCE_DATA init = { info.data(), 0, 0 };
    ID3D11Buffer* b = nullptr;
    ID3D11ShaderResourceView* s = nullptr;
    if (SUCCEEDED(g_dev->CreateBuffer(&bd, &init, &b)))
    {
        g_dev->CreateShaderResourceView(b, nullptr, &s);
        b->Release();
    }
    return s;
}

// g_depth to view z (m; 0 where nothing was drawn): Fox's reversed depth is z_ndc = A + B / view z (A, B = m_projection
// floats 26, 27).
static std::vector<float> ReadViewZ(int w, int h, float A, float B)
{
    D3D11_TEXTURE2D_DESC d;
    g_depth->GetDesc(&d);
    d.Usage = D3D11_USAGE_STAGING;
    d.BindFlags = 0;
    d.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    ID3D11Texture2D* s = nullptr;
    std::vector<float> z((size_t)w * h, 0.0f);
    if (FAILED(g_dev->CreateTexture2D(&d, nullptr, &s))) return z;
    g_ctx->CopyResource(s, g_depth);
    D3D11_MAPPED_SUBRESOURCE ms;
    if (SUCCEEDED(g_ctx->Map(s, 0, D3D11_MAP_READ, 0, &ms)))
    {
        for (int y = 0; y < h; ++y)
        {
            const float* row = (const float*)((const char*)ms.pData + (size_t)y * ms.RowPitch);
            for (int x = 0; x < w; ++x)
            {
                const float dz = row[x] - A;
                z[(size_t)y * w + x] = row[x] > 0.0f && dz > 0.0f ? B / dz : 0.0f;
            }
        }
        g_ctx->Unmap(s, 0);
    }
    s->Release();
    return z;
}

// The surface as depth-based effects see it: view-space positions from the view z (projection p, zoomed), their
// normals from neighbouring pixels, lit grey from the upper left. Fox's lighting uses the normal maps instead (the
// lit images), which tessellation does not change.
static std::vector<unsigned char> Shape(const std::vector<float>& z, int w, int h, const float* p)
{
    std::vector<unsigned char> o((size_t)w * h * 4, 0);
    auto pos = [&](int x, int y, float* v) {
        const float vz = z[(size_t)y * w + x];
        const float nx = (x + 0.5f) / w * 2.0f - 1.0f, ny = 1.0f - (y + 0.5f) / h * 2.0f;
        v[0] = (nx * vz - p[18] * vz - p[19]) / p[16];
        v[1] = (ny * vz - p[22] * vz - p[23]) / p[21];
        v[2] = vz;
        return vz > 0.0f;
    };
    const float L[3] = { -0.48f, 0.64f, -0.6f };   // towards the light (view space: x right, y up, z away)
    for (int y = 1; y < h - 1; ++y)
    {
        for (int x = 1; x < w - 1; ++x)
        {
            float c[3], r[3], l[3], u[3], d[3];
            if (!pos(x, y, c)) continue;
            // the nearer neighbour on each axis (no normals across silhouettes)
            const bool hr = pos(x + 1, y, r), hl = pos(x - 1, y, l), hu = pos(x, y - 1, u), hd = pos(x, y + 1, d);
            float dx[3], dy[3];
            const bool useR = hr && (!hl || fabsf(r[2] - c[2]) < fabsf(c[2] - l[2]));
            const bool useD = hd && (!hu || fabsf(d[2] - c[2]) < fabsf(c[2] - u[2]));
            if (!(useR || hl) || !(useD || hu)) continue;
            for (int k = 0; k < 3; ++k)
            {
                dx[k] = useR ? r[k] - c[k] : c[k] - l[k];
                dy[k] = useD ? c[k] - d[k] : u[k] - c[k];   // upwards on screen
            }
            float n[3] = { dy[1] * dx[2] - dy[2] * dx[1], dy[2] * dx[0] - dy[0] * dx[2], dy[0] * dx[1] - dy[1] * dx[0] };
            const float len = sqrtf(n[0] * n[0] + n[1] * n[1] + n[2] * n[2]);
            if (len <= 0.0f) continue;
            if (n[2] > 0.0f) { n[0] = -n[0]; n[1] = -n[1]; n[2] = -n[2]; }   // towards the camera
            const float ndl = (n[0] * L[0] + n[1] * L[1] + n[2] * L[2]) / len;
            const unsigned char g = (unsigned char)(255.0f * (0.12f + 0.88f * (ndl > 0.0f ? ndl : 0.0f)));
            unsigned char* q = &o[((size_t)y * w + x) * 4];
            q[0] = q[1] = q[2] = g;
            q[3] = 255;
        }
    }
    return o;
}

// Coverage from target 1 (Fox's encoded normal: never all zero where drawn).
static std::vector<unsigned char> Coverage(const std::vector<unsigned char>& t1, int w, int h)
{
    std::vector<unsigned char> c((size_t)w * h);
    for (size_t p = 0; p < c.size(); ++p) c[p] = memcmp(&t1[p * 4], "\0\0\0\0", 4) != 0;
    return c;
}

int main(int argc, char** argv)
{
    if (argc < 3)
    {
        printf("usage: rock_tess_emu.exe <capture folder under captures\\emu> <image folder>\n");
        return 1;
    }
    g_dir = std::string("captures\\emu\\") + argv[1];
    const std::string out = argv[2];
    D3D_FEATURE_LEVEL fl = D3D_FEATURE_LEVEL_11_0;
    if (FAILED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, &fl, 1, D3D11_SDK_VERSION, &g_dev, nullptr, &g_ctx)))
    {
        printf("no D3D11 device\n");
        return 1;
    }
    Parse();
    std::vector<MDraw> mds = ParseModel();
    for (auto& kv : g_tex) CreateTex(kv.first, kv.second);
    const float strength = WrEnv("MGSVCS_RT_STRENGTH", 1.0f), deepest = WrEnv("MGSVCS_RT_DEEPEST", 0.3f), edgePx = WrEnv("MGSVCS_RT_EDGE", 8.0f);
    const float holdRims = WrEnv("MGSVCS_RT_HOLD_RIMS", 0.0f);
    const int w = 1920, h = 1080;
    Frame f = MakeFrame(w, h);
    {
        D3D11_TEXTURE2D_DESC dd = {};
        dd.Width = w;
        dd.Height = h;
        dd.MipLevels = 1;
        dd.ArraySize = 1;
        dd.Format = DXGI_FORMAT_D32_FLOAT;
        dd.SampleDesc.Count = 1;
        dd.BindFlags = D3D11_BIND_DEPTH_STENCIL;
        if (FAILED(g_dev->CreateTexture2D(&dd, nullptr, &g_depth)) || FAILED(g_dev->CreateDepthStencilView(g_depth, nullptr, &g_dsv)))
        {
            printf("no depth buffer\n");
            return 1;
        }
    }
    std::string tessText = ReadText("src\\shaders\\custom\\rock_tess.hlsli");
    if (tessText.empty())
    {
        printf("src\\shaders\\custom\\rock_tess.hlsli missing\n");
        return 1;
    }
    // heights: the plugin's chain, one pool slot per draw (its main normal map, t1)
    static ReliefGpu r = {};
    for (int i = 0; i < RELIEF_CS_COUNT; ++i)
    {
        ID3DBlob* b = nullptr;
        ID3DBlob* e = nullptr;
        if (FAILED(D3DCompileFromFile(L"src\\shaders\\custom\\ground_relief_cs.hlsl", nullptr, D3D_COMPILE_STANDARD_FILE_INCLUDE,
                kReliefEntries[i], "cs_5_0", D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &b, &e)))
        {
            printf("relief %s failed\n", kReliefEntries[i]);
            return 1;
        }
        g_dev->CreateComputeShader(b->GetBufferPointer(), b->GetBufferSize(), nullptr, &r.cs[i]);
        b->Release();
    }
    const UINT n = 256;
    relief_create_pool(g_dev, r, n, (UINT)mds.size());
    relief_clear(g_ctx, r);
    const ReliefParams rp = { 2.0f, 0.25f, 2.0f, 0.5f };
    for (size_t i = 0; i < mds.size(); ++i)
    {
        auto it = g_tex.find(PsTex(g_draws[i], 1));
        if (WrModeOf(mds[i].ps) == 0 || it == g_tex.end() || it->second.tex == nullptr) continue;
        ID3D11ShaderResourceView* s = nullptr;
        g_dev->CreateShaderResourceView(it->second.tex, nullptr, &s);
        relief_build_texture(g_ctx, r, s, it->second.w, it->second.h, it->second.fmt >= 70 && it->second.fmt <= 72, (UINT)i, rp);
        s->Release();
    }
    relief_finish(g_ctx, r);
    ID3D11Buffer* cbT = MakeCb(48);
    int ok = 1;
    std::map<std::string, std::vector<std::string>> vsDefs;   // the define set that rebuilt each vertex shader exactly
    for (size_t i = 0; i < mds.size(); ++i)
    {
        const MDraw& m = mds[i];
        if (WrModeOf(m.ps) == 0) continue;
        g_zoom = 1.0f;
        ID3DBlob* foxVs = LoadBlob("sh_" + m.vs + ".dxbc");
        ID3DBlob* foxPs = LoadBlob("sh_" + m.ps + ".dxbc");
        ID3D11PixelShader* ps = nullptr;
        g_dev->CreatePixelShader(foxPs->GetBufferPointer(), foxPs->GetBufferSize(), nullptr, &ps);
        Stages fox;
        fox.vsCode = foxVs;
        g_dev->CreateVertexShader(foxVs->GetBufferPointer(), foxVs->GetBufferSize(), nullptr, &fox.vs);
        Clear(f, false);
        DrawRock(g_draws[i], m, fox, ps, f, w, h);
        std::array<std::vector<unsigned char>, 3> ref;
        for (int t = 0; t < 3; ++t) ref[t] = ReadRt(f.rt[t], w, h);
        std::vector<unsigned char> cov0 = Coverage(ref[1], w, h);
        size_t px = 0;
        int bx[4] = { w, h, 0, 0 };
        for (int y = 0; y < h; ++y)
        {
            for (int x = 0; x < w; ++x)
            {
                if (!cov0[(size_t)y * w + x]) continue;
                ++px;
                bx[0] = x < bx[0] ? x : bx[0]; bx[1] = y < bx[1] ? y : bx[1];
                bx[2] = x + 1 > bx[2] ? x + 1 : bx[2]; bx[3] = y + 1 > bx[3] ? y + 1 : bx[3];
            }
        }
        printf("eid %d (%s, VS %s): %zu px\n", m.eid, WrModeOf(m.ps) == 1 ? "rock" : "cliff", m.vs.c_str(), px);
        std::string src;
        if (!fox_source_from_dxbc(foxVs->GetBufferPointer(), foxVs->GetBufferSize(), src))
        {
            printf("   no source in the VS\n");
            ok = 0;
            continue;
        }
        // T0: the VS rebuilt from its source
        auto diffOf = [&](const Stages& st, int& maxd) {
            Clear(f, false);
            DrawRock(g_draws[i], m, st, ps, f, w, h);
            size_t diff = 0;
            maxd = 0;
            for (int t = 0; t < 3; ++t)
            {
                std::vector<unsigned char> o = ReadRt(f.rt[t], w, h);
                for (size_t q = 0; q < o.size(); ++q)
                {
                    const int dd = abs((int)o[q] - (int)ref[t][q]);
                    diff += dd > 0;
                    maxd = dd > maxd ? dd : maxd;
                }
            }
            return diff;
        };
        if (!vsDefs.count(m.vs))
        {
            std::vector<std::string> free = FreeMacros(src);
            for (unsigned mask = 0; mask < (1u << free.size()); ++mask)
            {
                std::vector<std::string> defs;
                for (size_t k = 0; k < free.size(); ++k)
                {
                    if (mask >> k & 1u) defs.push_back(free[k]);
                }
                ID3DBlob* b = CompileEntry(src, defs, "vs_main", "vs_5_0");
                if (!b) continue;
                Stages re;
                re.vsCode = b;
                g_dev->CreateVertexShader(b->GetBufferPointer(), b->GetBufferSize(), nullptr, &re.vs);
                int maxd = 0;
                const size_t diff = diffOf(re, maxd);
                re.vs->Release();
                b->Release();
                if (diff == 0)
                {
                    vsDefs[m.vs] = defs;
                    std::string name;
                    for (auto& d : defs) name += (name.empty() ? "" : "+") + d;
                    printf("   T0: VS rebuilt bit-exact with %s (of %zu free macros)\n", name.empty() ? "(none)" : name.c_str(), free.size());
                    break;
                }
            }
            if (!vsDefs.count(m.vs))
            {
                printf("   T0: NO define set rebuilds the VS exactly\n");
                ok = 0;
                continue;
            }
        }
        // the tessellation stages
        const std::string tsrc = src + "\n" + tessText;
        Stages ts;
        ts.vsCode = CompileEntry(tsrc, vsDefs[m.vs], "vs_tess", "vs_5_0");
        ID3DBlob* hb = CompileEntry(tsrc, vsDefs[m.vs], "hs_main", "hs_5_0");
        ID3DBlob* db = CompileEntry(tsrc, vsDefs[m.vs], "ds_main", "ds_5_0");
        if (!ts.vsCode || !hb || !db)
        {
            ok = 0;
            continue;
        }
        g_dev->CreateVertexShader(ts.vsCode->GetBufferPointer(), ts.vsCode->GetBufferSize(), nullptr, &ts.vs);
        g_dev->CreateHullShader(hb->GetBufferPointer(), hb->GetBufferSize(), nullptr, &ts.hs);
        g_dev->CreateDomainShader(db->GetBufferPointer(), db->GetBufferSize(), nullptr, &ts.ds);
        size_t seams = 0, rims = 0, stretched = 0;
        float mpuMed = 0.0f;
        ID3D11ShaderResourceView* vinfo = VertexInfo(m, seams, rims, stretched, mpuMed);
        printf("   mesh: %zu seam positions, %zu on open edges, %zu vertices on stretched uvs (held), median %.2f model units per zw"
            " unit (main map grid texel %.1f cm)\n", seams, rims, stretched, mpuMed, mpuMed / n * 100.0f);
        {
            // the slice's heights (mip 0, grid texels; 0 = the top) and its mean from the last mip, which the DS uses
            D3D11_TEXTURE2D_DESC td;
            r.tex->GetDesc(&td);
            auto readMip = [&](UINT mip, std::vector<float>& v) {
                D3D11_TEXTURE2D_DESC sd = td;
                sd.Width = (td.Width >> mip) ? (td.Width >> mip) : 1;
                sd.Height = (td.Height >> mip) ? (td.Height >> mip) : 1;
                sd.MipLevels = 1;
                sd.ArraySize = 1;
                sd.Usage = D3D11_USAGE_STAGING;
                sd.BindFlags = 0;
                sd.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
                sd.MiscFlags = 0;
                ID3D11Texture2D* s = nullptr;
                if (FAILED(g_dev->CreateTexture2D(&sd, nullptr, &s))) return;
                g_ctx->CopySubresourceRegion(s, 0, 0, 0, 0, r.tex, D3D11CalcSubresource(mip, (UINT)i, td.MipLevels), nullptr);
                D3D11_MAPPED_SUBRESOURCE ms;
                if (SUCCEEDED(g_ctx->Map(s, 0, D3D11_MAP_READ, 0, &ms)))
                {
                    for (UINT y = 0; y < sd.Height; ++y)
                    {
                        const unsigned short* row = (const unsigned short*)((const char*)ms.pData + (size_t)y * ms.RowPitch);
                        for (UINT x = 0; x < sd.Width; ++x) v.push_back(HalfToFloat(row[x]));
                    }
                    g_ctx->Unmap(s, 0);
                }
                s->Release();
            };
            std::vector<float> hv, last;
            readMip(0, hv);
            readMip(td.MipLevels - 1, last);
            double mean = 0.0, var = 0.0;
            for (float v : hv) mean += v;
            mean /= hv.empty() ? 1 : hv.size();
            for (float v : hv) var += (v - mean) * (v - mean);
            const double sd = sqrt(var / (hv.empty() ? 1 : hv.size()));
            std::sort(hv.begin(), hv.end());
            auto q = [&](double f) { return hv.empty() ? 0.0f : hv[(size_t)(f * (hv.size() - 1))]; };
            const float cm = mpuMed / n * 100.0f;   // one grid texel at the median, cm
            printf("   heights (texels): min %.2f p10 %.2f median %.2f p90 %.2f max %.2f, mean %.2f sd %.2f, last mip (%u) %.2f;"
                " sd = %.1f cm at the median scale\n", q(0.0), q(0.1), q(0.5), q(0.9), q(1.0), mean, sd, td.MipLevels - 1,
                last.empty() ? 0.0f : last[0], sd * cm);
        }
        float proj[32] = {};   // cScene floats 0..31 (m_projection = 16..31)
        for (auto& c : g_draws[i].cbs)
        {
            if (c.stage != "VS" || c.slot != 2) continue;
            std::vector<char> b = ReadFile(c.file);
            if (b.size() >= sizeof(proj)) memcpy(proj, b.data(), sizeof(proj));
        }
        auto tessBind = [&](float live) {
            const float c[12] = { live, strength, deepest, edgePx, (float)i, (float)n, (float)w, (float)h, 0.0f, holdRims, 0.0f, 0.0f };
            g_ctx->UpdateSubresource(cbT, 0, nullptr, c, 0, 0);
            return [&]() {
                g_ctx->HSSetConstantBuffers(12, 1, &cbT);
                g_ctx->DSSetConstantBuffers(12, 1, &cbT);
                g_ctx->DSSetShaderResources(13, 1, &r.texS);
                g_ctx->DSSetSamplers(13, 1, &r.smp);
                g_ctx->VSSetShaderResources(14, 1, &vinfo);
            };
        };
        // FLAT
        {
            auto ex = tessBind(0.0f);
            Clear(f, false);
            DrawRock(g_draws[i], m, ts, ps, f, w, h, ex);
            size_t diff = 0, values = 0;
            int maxd = 0;
            for (int t = 0; t < 3; ++t)
            {
                std::vector<unsigned char> o = ReadRt(f.rt[t], w, h);
                for (size_t q = 0; q < o.size(); ++q)
                {
                    if (!cov0[q / 4]) continue;
                    ++values;
                    const int dd = abs((int)o[q] - (int)ref[t][q]);
                    diff += dd > 1;
                    maxd = dd > maxd ? dd : maxd;
                }
            }
            printf("   FLAT: %zu of %zu values differ by more than 1 / 255 (max %d)\n", diff, values, maxd);
            ok &= diff * 1000 <= values;
        }
        // ON, at the capture's view and zoomed on the rock
        for (int zi = 0; zi < 2; ++zi)
        {
            g_zoom = zi == 0 ? 1.0f : 4.0f;
            g_zoomCx = ((bx[0] + bx[2]) * 0.5f / w) * 2.0f - 1.0f;
            g_zoomCy = 1.0f - ((bx[1] + bx[3]) * 0.5f / h) * 2.0f;
            std::array<std::vector<unsigned char>, 2> foxImg, tessImg;
            float pz[32];
            memcpy(pz, proj, sizeof(pz));
            ZoomProjection(pz);
            Clear(f, false);
            DrawRock(g_draws[i], m, fox, ps, f, w, h);
            foxImg[0] = ReadRt(f.rt[0], w, h);
            foxImg[1] = ReadRt(f.rt[1], w, h);
            const std::vector<float> zF = ReadViewZ(w, h, pz[26], pz[27]);
            std::vector<unsigned char> covF = Coverage(foxImg[1], w, h);
            auto ex = tessBind(1.0f);
            Clear(f, false);
            DrawRock(g_draws[i], m, ts, ps, f, w, h, ex);
            tessImg[0] = ReadRt(f.rt[0], w, h);
            tessImg[1] = ReadRt(f.rt[1], w, h);
            const std::vector<float> zT = ReadViewZ(w, h, pz[26], pz[27]);
            std::vector<unsigned char> covT = Coverage(tessImg[1], w, h);
            // how far the surface moved along the view ray where both drew (m; + = carved in, away from the camera)
            std::vector<float> moved;
            for (size_t p = 0; p < zF.size(); ++p)
            {
                if (zF[p] > 0.0f && zT[p] > 0.0f) moved.push_back(zT[p] - zF[p]);
            }
            std::sort(moved.begin(), moved.end());
            auto at = [&](double q) { return moved.empty() ? 0.0f : moved[(size_t)(q * (moved.size() - 1))]; };
            printf("   ON x%.0f depth moved (cm): p1 %.1f, median %.1f, p90 %.1f, p99 %.1f, max %.1f (view z median %.1f m)\n",
                g_zoom, at(0.01) * 100.0f, at(0.5) * 100.0f, at(0.9) * 100.0f, at(0.99) * 100.0f, at(1.0) * 100.0f,
                [&]() { std::vector<float> zz; for (float v : zF) if (v > 0.0f) zz.push_back(v); std::sort(zz.begin(), zz.end());
                        return zz.empty() ? 0.0f : zz[zz.size() / 2]; }());
            // holes: not drawn, but drawn by Fox and with the tessellated surface on >= 20 of its 24 neighbours
            size_t holes = 0, changed = 0, covered = 0;
            for (int y = 2; y < h - 2; ++y)
            {
                for (int x = 2; x < w - 2; ++x)
                {
                    const size_t p = (size_t)y * w + x;
                    if (covF[p])
                    {
                        ++covered;
                        int dd = 0;
                        for (int k = 0; k < 3; ++k) dd += abs((int)tessImg[0][p * 4 + k] - (int)foxImg[0][p * 4 + k]);
                        changed += dd > 6;
                    }
                    if (covT[p] || !covF[p]) continue;
                    int nb = 0;
                    for (int dy = -2; dy <= 2; ++dy)
                    {
                        for (int dx = -2; dx <= 2; ++dx) nb += covT[(size_t)(y + dy) * w + x + dx];
                    }
                    holes += nb >= 20;
                }
            }
            printf("   ON x%.0f (strength %.2f, deepest %.2f m, edge %.0f px): albedo changed on %.1f %% of %zu px; holes %zu px\n",
                g_zoom, strength, deepest, edgePx, covered ? 100.0 * changed / covered : 0.0, covered, holes);
            int box[4] = { bx[0], bx[1], bx[2], bx[3] };
            if (zi == 1)
            {
                box[0] = w / 4; box[1] = h / 4; box[2] = w * 3 / 4; box[3] = h * 3 / 4;
            }
            const std::string tag = out + "\\rt_" + std::to_string(m.eid) + (zi == 0 ? "_view" : "_x4");
            WritePpm(tag + "_lit_a_fox.ppm", Lit(foxImg[0], foxImg[1], (size_t)w * h), w, box);
            WritePpm(tag + "_lit_b_pom.ppm", Lit(tessImg[0], tessImg[1], (size_t)w * h), w, box);
            // holes in red over the tessellated albedo, for finding them
            std::vector<unsigned char> hv = tessImg[0];
            for (size_t p = 0; p < (size_t)w * h; ++p)
            {
                if (covF[p] && !covT[p]) { hv[p * 4 + 2] = 255; hv[p * 4 + 1] = 0; hv[p * 4 + 0] = 0; }
            }
            WritePpm(tag + "_holes_a_fox.ppm", foxImg[0], w, box);
            WritePpm(tag + "_holes_b_pom.ppm", hv, w, box);
            WritePpm(tag + "_shape_a_fox.ppm", Shape(zF, w, h, pz), w, box);
            WritePpm(tag + "_shape_b_pom.ppm", Shape(zT, w, h, pz), w, box);
        }
        if (vinfo) vinfo->Release();
        ts.vs->Release(); ts.hs->Release(); ts.ds->Release();
        ts.vsCode->Release(); hb->Release(); db->Release();
        fox.vs->Release();
        ps->Release();
        foxVs->Release();
        foxPs->Release();
    }
    printf("RESULT %s\n", ok ? "PASS" : "FAIL");
    return ok ? 0 : 1;
}
