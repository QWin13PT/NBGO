// Contact from below emulator (ADR-0043 amendment 6). Replays Fox's object-velocity draws (every moving animated model,
// with its current bones) with Fox's own vertex shaders, but with cVSScene rows 4..7 (the projection that follows
// m_viewWorld in GBufferVelocity_vs) replaced by "orthographic from below x inverse camera view": an R32 depth map of
// the lowest point of anything moving above each 2.5 cm cell round the camera. Then, with the local ground height
// (median of the static ground in the G-buffer dump, or a constant), it reports which cells are in contact.
// Writes under_<capture>.pgm (height above ground, 0..1 m as 255..0) and contact cells; prints statistics.
// Usage: under_emu.exe <velocity export folder> [ground y]     (repo root)

#define main terrain_vs_emu_main   // reuse ReadFile / MakeBuffer / texture loading of the VS emulator
#include "terrain_vs_emu.cpp"
#undef main

static const int UN = 1024;        // texels per side
static const float UCELL = 0.025f; // m per texel (the contact map's cell)
static const float URANGE = 60.0f; // m of height covered, centred on the eye

struct VDraw
{
    int eid = 0, count = 0, start = 0, base = 0;
    std::string vs;
    std::vector<Draw::Cb> cbs;
    struct L { std::string name; int idx, fmt, slot, off, perInst, rate; };
    std::vector<L> layout;
    struct V { int slot, id, stride, off; };
    std::vector<V> vbs;
    int ib = 0, ibFmt = 57, ibOff = 0;
};

static std::vector<VDraw> ParseVel()
{
    std::vector<VDraw> out;
    std::ifstream f(g_dir + "\\scene.txt");
    std::string line;
    VDraw cur;
    while (std::getline(f, line))
    {
        std::istringstream s(line);
        std::string k;
        s >> k;
        if (k == "DRAW") { cur = VDraw(); int inst, si, idx; s >> cur.eid >> cur.count >> cur.start >> cur.base >> inst >> si >> idx; }
        else if (k == "SHADER") { std::string st, h; s >> st >> h; if (st == "VS") cur.vs = h; }
        else if (k == "CB") { Draw::Cb c; s >> c.stage >> c.slot >> c.file; cur.cbs.push_back(c); }
        else if (k == "LAYOUT") { VDraw::L l; s >> l.name >> l.idx >> l.fmt >> l.slot >> l.off >> l.perInst >> l.rate; cur.layout.push_back(l); }
        else if (k == "VB") { VDraw::V v; s >> v.slot >> v.id >> v.stride >> v.off; cur.vbs.push_back(v); }
        else if (k == "IB") s >> cur.ib >> cur.ibFmt >> cur.ibOff;
        else if (k == "END") out.push_back(cur);
    }
    return out;
}

// rows 4..7 for "world from view, then orthographic from below": clip.x = x across the window, clip.y = -(z across),
// depth = (y - yMin) / range (the lowest point wins with a LESS test on a map cleared to 1).
static void UnderProjection(const float* sc, float x0, float z0, float yMin, float out[16])
{
    // view rows 8..10 of cVSScene (world -> view, VERIFIED in this pass): inverse = [R^T | eye]
    const float* R = sc + 8 * 4;
    float eye[3] = { sc[80], sc[81], sc[82] };
    float inv[4][4] = {
        { R[0], R[4], R[8], eye[0] },
        { R[1], R[5], R[9], eye[1] },
        { R[2], R[6], R[10], eye[2] },
        { 0, 0, 0, 1 } };
    float W = UN * UCELL;
    float O[4][4] = {
        { 2.0f / W, 0, 0, -2.0f * x0 / W - 1.0f },
        { 0, 0, -2.0f / W, 2.0f * z0 / W + 1.0f },
        { 0, 1.0f / URANGE, 0, -yMin / URANGE },
        { 0, 0, 0, 1 } };
    for (int r = 0; r < 4; ++r)
        for (int c = 0; c < 4; ++c)
        {
            double v = 0.0;
            for (int k = 0; k < 4; ++k) v += (double)O[r][k] * inv[k][c];
            out[r * 4 + c] = (float)v;
        }
}

int main(int argc, char** argv)
{
    g_dir = std::string("captures\\emu\\") + (argc > 1 ? argv[1] : "materials-frame3483_vel");
    float groundY = argc > 2 ? (float)atof(argv[2]) : 301.89f;   // median static ground of the dump (tests/ground_check.py)
    D3D_FEATURE_LEVEL fl = D3D_FEATURE_LEVEL_11_0;
    if (FAILED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, &fl, 1, D3D11_SDK_VERSION, &g_dev, nullptr, &g_ctx)))
    {
        printf("no D3D11 device\n");
        return 1;
    }
    std::vector<VDraw> draws = ParseVel();
    if (draws.empty()) { printf("no draws\n"); return 1; }

    // the window: centred on the eye of the first draw's scene constants, snapped to cells
    std::vector<char> sc0 = ReadFile(draws[0].cbs[0].stage == "VS" ? "cb_" + std::to_string(draws[0].eid) + "_VS_2.bin" : "");
    const float* sc = (const float*)sc0.data();
    float ex = sc[80], ey = sc[81], ez = sc[82];
    float x0 = (floorf(ex / UCELL) - UN / 2) * UCELL, z0 = (floorf(ez / UCELL) - UN / 2) * UCELL, yMin = ey - URANGE * 0.5f;
    float P[16];
    UnderProjection(sc, x0, z0, yMin, P);
    printf("eye (%.2f, %.2f, %.2f), window x %.2f..%.2f z %.2f..%.2f, ground y %.2f\n", ex, ey, ez, x0, x0 + UN * UCELL, z0,
        z0 + UN * UCELL, groundY);

    D3D11_TEXTURE2D_DESC td = {};
    td.Width = td.Height = UN;
    td.MipLevels = td.ArraySize = 1;
    td.Format = DXGI_FORMAT_D32_FLOAT;
    td.SampleDesc.Count = 1;
    td.BindFlags = D3D11_BIND_DEPTH_STENCIL;
    ID3D11Texture2D* depth = nullptr;
    ID3D11DepthStencilView* dsv = nullptr;
    g_dev->CreateTexture2D(&td, nullptr, &depth);
    g_dev->CreateDepthStencilView(depth, nullptr, &dsv);
    g_ctx->ClearDepthStencilView(dsv, D3D11_CLEAR_DEPTH, 1.0f, 0);
    D3D11_DEPTH_STENCIL_DESC dd = {};
    dd.DepthEnable = TRUE;
    dd.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ALL;
    dd.DepthFunc = D3D11_COMPARISON_LESS;
    ID3D11DepthStencilState* dss = nullptr;
    g_dev->CreateDepthStencilState(&dd, &dss);
    D3D11_RASTERIZER_DESC rd = {};
    rd.FillMode = D3D11_FILL_SOLID;
    rd.CullMode = D3D11_CULL_NONE;
    rd.DepthClipEnable = TRUE;
    ID3D11RasterizerState* rs = nullptr;
    g_dev->CreateRasterizerState(&rd, &rs);

    std::map<int, ID3D11Buffer*> bufs;
    int drawn = 0;
    for (auto& d : draws)
    {
        std::vector<char> code = ReadFile("sh_" + d.vs + ".dxbc");
        if (code.empty()) continue;
        ID3D11VertexShader* vs = nullptr;
        g_dev->CreateVertexShader(code.data(), code.size(), nullptr, &vs);
        std::vector<D3D11_INPUT_ELEMENT_DESC> ie;
        for (auto& l : d.layout)
        {
            D3D11_INPUT_ELEMENT_DESC x = {};
            x.SemanticName = l.name.c_str();
            x.SemanticIndex = l.idx;
            x.Format = (DXGI_FORMAT)l.fmt;
            x.InputSlot = l.slot;
            x.AlignedByteOffset = l.off;
            x.InputSlotClass = l.perInst ? D3D11_INPUT_PER_INSTANCE_DATA : D3D11_INPUT_PER_VERTEX_DATA;
            x.InstanceDataStepRate = l.perInst ? l.rate : 0;
            ie.push_back(x);
        }
        ID3D11InputLayout* il = nullptr;
        if (FAILED(g_dev->CreateInputLayout(ie.data(), (UINT)ie.size(), code.data(), code.size(), &il)))
        {
            printf("EID %d: input layout failed\n", d.eid);
            vs->Release();
            continue;
        }
        g_ctx->ClearState();
        for (auto& v : d.vbs)
        {
            if (!bufs.count(v.id))
            {
                std::vector<char> b = ReadFile("buf_" + std::to_string(v.id) + ".bin");
                bufs[v.id] = MakeBuffer(b.data(), b.size(), D3D11_BIND_VERTEX_BUFFER);
            }
            UINT st = v.stride, of = v.off;
            g_ctx->IASetVertexBuffers(v.slot, 1, &bufs[v.id], &st, &of);
        }
        if (!bufs.count(-d.ib - 1))
        {
            std::vector<char> b = ReadFile("buf_" + std::to_string(d.ib) + ".bin");
            bufs[-d.ib - 1] = MakeBuffer(b.data(), b.size(), D3D11_BIND_INDEX_BUFFER);
        }
        g_ctx->IASetIndexBuffer(bufs[-d.ib - 1], (DXGI_FORMAT)d.ibFmt, d.ibOff);
        g_ctx->IASetInputLayout(il);
        g_ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        for (auto& c : d.cbs)
        {
            if (c.stage != "VS") continue;
            std::vector<char> b = ReadFile(c.file);
            if (c.slot == 2 && b.size() >= 128)
            {
                memcpy(b.data() + 64, P, 64);   // rows 4..7: from below
            }
            ID3D11Buffer* cb = MakeBuffer(b.data(), b.size(), D3D11_BIND_CONSTANT_BUFFER);
            g_ctx->VSSetConstantBuffers(c.slot, 1, &cb);
            cb->Release();
        }
        g_ctx->VSSetShader(vs, nullptr, 0);
        g_ctx->RSSetState(rs);
        D3D11_VIEWPORT vp = { 0, 0, (float)UN, (float)UN, 0, 1 };
        g_ctx->RSSetViewports(1, &vp);
        g_ctx->OMSetDepthStencilState(dss, 0);
        g_ctx->OMSetRenderTargets(0, nullptr, dsv);
        g_ctx->DrawIndexed(d.count, d.start, d.base);
        ++drawn;
        il->Release();
        vs->Release();
    }
    g_ctx->ClearState();

    // read back
    D3D11_TEXTURE2D_DESC sd = td;
    sd.BindFlags = 0;
    sd.Usage = D3D11_USAGE_STAGING;
    sd.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    ID3D11Texture2D* st = nullptr;
    g_dev->CreateTexture2D(&sd, nullptr, &st);
    g_ctx->CopyResource(st, depth);
    D3D11_MAPPED_SUBRESOURCE m = {};
    g_ctx->Map(st, 0, D3D11_MAP_READ, 0, &m);
    std::vector<float> z((size_t)UN * UN);
    for (int y = 0; y < UN; ++y) memcpy(&z[(size_t)y * UN], (const char*)m.pData + (size_t)y * m.RowPitch, UN * 4);
    g_ctx->Unmap(st, 0);

    size_t covered = 0, contact = 0;
    int minU = UN, maxU = -1, minV = UN, maxV = -1;
    double lowest = 1e9;
    std::vector<unsigned char> img((size_t)UN * UN, 0);
    for (int v = 0; v < UN; ++v)
        for (int u = 0; u < UN; ++u)
        {
            float d = z[(size_t)v * UN + u];
            if (d >= 1.0f) continue;
            ++covered;
            double y = yMin + d * URANGE;
            double h = y - groundY;
            if (y < lowest) lowest = y;
            img[(size_t)v * UN + u] = (unsigned char)(h <= 0.0 ? 255 : (h >= 1.0 ? 40 : 255 - h * 215));
            if (h < 0.10 && h > -0.10)
            {
                ++contact;
                minU = u < minU ? u : minU; maxU = u > maxU ? u : maxU;
                minV = v < minV ? v : minV; maxV = v > maxV ? v : maxV;
            }
        }
    printf("%d draws replayed; %zu cells covered from below; lowest point y %.3f (%.3f above the ground)\n", drawn, covered,
        lowest, lowest - groundY);
    printf("cells within 10 cm of the ground: %zu", contact);
    if (contact) printf("  (texels u %d..%d, v %d..%d = %.2f x %.2f m)", minU, maxU, minV, maxV, (maxU - minU + 1) * UCELL,
        (maxV - minV + 1) * UCELL);
    printf("\n");
    std::string out = std::string(getenv("TEMP")) + "\\under_" + (argc > 1 ? argv[1] : "materials-frame3483_vel") + ".pgm";
    FILE* f = nullptr;
    fopen_s(&f, out.c_str(), "wb");
    if (f)
    {
        fprintf(f, "P5\n%d %d\n255\n", UN, UN);
        fwrite(img.data(), 1, img.size(), f);
        fclose(f);
        printf("wrote %s\n", out.c_str());
    }
    printf("RESULT %s\n", (drawn > 0 && contact > 0 && contact < covered) ? "PASS" : "FAIL");
    return 0;
}
