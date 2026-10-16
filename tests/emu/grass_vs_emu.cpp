// Grass vertex-shader emulator (ADR-0051). For each exported grass draw (fox3ddf_fast_wave2_clone_vs, instanced) it
// expands every (instance, index) into one packed vertex with all of Fox's inputs, runs Fox's VS bytecode and our port
// (src/shaders/custom/ground_grass_vs.hlsl) on them, captures every output with stream-out and compares:
//   A  our port without GRASS_BEND                    == Fox (within float rounding)
//   B  our port with GRASS_BEND, empty trample field   == Fox (the bend must change nothing where nothing pressed)
//   C  GRASS_BEND with the whole field pressed (1.0): blade roots stay put, tips move by up to blade length,
//      blade lengths are kept (a rotation), reported for the eye
// Usage: grass_vs_emu.exe <capture folder under captures\emu>   (repo root). RESULT PASS / FAIL.

#define main terrain_vs_emu_main   // reuse the loaders (ReadFile, MakeBuffer, LayoutFromSignature) of the VS emulator
#include "terrain_vs_emu.cpp"
#undef main

struct GDraw
{
    int eid = 0, count = 0, start = 0, base = 0, inst = 1, startInst = 0;
    std::string vs;
    std::vector<Draw::Cb> cbs;
    struct L { std::string name; int idx, fmt, slot, off, perInst, rate; };
    std::vector<L> layout;
    struct V { int slot, id, stride, off; };
    std::vector<V> vbs;
    int ib = 0, ibFmt = 57, ibOff = 0;
};

static std::vector<GDraw> ParseGrass()
{
    std::vector<GDraw> out;
    std::ifstream f(g_dir + "\\scene.txt");
    std::string line;
    GDraw cur;
    while (std::getline(f, line))
    {
        std::istringstream s(line);
        std::string k;
        s >> k;
        if (k == "DRAW") { cur = GDraw(); int idx; s >> cur.eid >> cur.count >> cur.start >> cur.base >> cur.inst >> cur.startInst >> idx; }
        else if (k == "SHADER") { std::string st, h; s >> st >> h; if (st == "VS") cur.vs = h; }
        else if (k == "CB") { Draw::Cb c; s >> c.stage >> c.slot >> c.file; cur.cbs.push_back(c); }
        else if (k == "LAYOUT") { GDraw::L l; s >> l.name >> l.idx >> l.fmt >> l.slot >> l.off >> l.perInst >> l.rate; cur.layout.push_back(l); }
        else if (k == "VB") { GDraw::V v; s >> v.slot >> v.id >> v.stride >> v.off; cur.vbs.push_back(v); }
        else if (k == "IB") s >> cur.ib >> cur.ibFmt >> cur.ibOff;
        else if (k == "END") out.push_back(cur);
    }
    return out;
}

static int FmtBytes(int f)
{
    switch (f)
    {
    case 2: return 16;   // R32G32B32A32_FLOAT
    case 6: return 12;   // R32G32B32_FLOAT
    case 10: return 8;   // R16G16B16A16_FLOAT
    case 16: return 8;   // R32G32_FLOAT
    default: return 4;   // R16G16_FLOAT, R8G8B8A8_*, R32_*
    }
}

// Every (instance, index) as one packed vertex; elements in layout order, all per-vertex, slot 0.
static UINT Expand(const GDraw& d, std::vector<char>& packed, std::vector<D3D11_INPUT_ELEMENT_DESC>& ie, UINT& stride)
{
    std::map<int, std::vector<char>> bufs;
    std::map<int, GDraw::V> slots;
    for (auto& v : d.vbs)
    {
        slots[v.slot] = v;
        if (!bufs.count(v.id)) bufs[v.id] = ReadFile("buf_" + std::to_string(v.id) + ".bin");
    }
    std::vector<char> ib = ReadFile("buf_" + std::to_string(d.ib) + ".bin");
    stride = 0;
    std::vector<UINT> offs;
    for (auto& l : d.layout)
    {
        offs.push_back(stride);
        stride += FmtBytes(l.fmt);
    }
    ie.clear();
    for (size_t e = 0; e < d.layout.size(); ++e)
    {
        D3D11_INPUT_ELEMENT_DESC x = {};
        x.SemanticName = d.layout[e].name.c_str();
        x.SemanticIndex = d.layout[e].idx;
        x.Format = (DXGI_FORMAT)d.layout[e].fmt;
        x.InputSlot = 0;
        x.AlignedByteOffset = offs[e];
        x.InputSlotClass = D3D11_INPUT_PER_VERTEX_DATA;
        ie.push_back(x);
    }
    const unsigned short* idx = (const unsigned short*)(ib.data() + d.ibOff);
    UINT n = 0;
    packed.clear();
    for (int j = 0; j < d.inst; ++j)
    {
        for (int i = 0; i < d.count; ++i)
        {
            size_t v = (size_t)idx[d.start + i] + d.base;
            size_t at = packed.size();
            packed.resize(at + stride, 0);
            for (size_t e = 0; e < d.layout.size(); ++e)
            {
                const GDraw::L& l = d.layout[e];
                auto sit = slots.find(l.slot);
                if (sit == slots.end()) continue;
                const std::vector<char>& b = bufs[sit->second.id];
                size_t elem = l.perInst ? (size_t)(d.startInst + j) : v;
                size_t src = sit->second.off + elem * sit->second.stride + l.off;
                int nb = FmtBytes(l.fmt);
                if (src + nb <= b.size()) memcpy(&packed[at + offs[e]], &b[src], nb);
            }
            ++n;
        }
    }
    return n;
}

static bool RunGrass(const GDraw& d, ID3DBlob* code, const std::vector<char>& packed, UINT n, UINT stride,
    const std::vector<D3D11_INPUT_ELEMENT_DESC>& ie, ID3D11ShaderResourceView* trample, ID3D11Buffer* groundCb,
    ID3D11SamplerState* smp, std::vector<float>& out, SoLayout& lay)
{
    lay = LayoutFromSignature(code);
    ID3D11VertexShader* vs = nullptr;
    ID3D11GeometryShader* so = nullptr;
    ID3D11InputLayout* il = nullptr;
    if (FAILED(g_dev->CreateVertexShader(code->GetBufferPointer(), code->GetBufferSize(), nullptr, &vs))) return false;
    UINT strides[1] = { lay.stride };
    if (FAILED(g_dev->CreateGeometryShaderWithStreamOutput(code->GetBufferPointer(), code->GetBufferSize(), lay.decl.data(),
            (UINT)lay.decl.size(), strides, 1, D3D11_SO_NO_RASTERIZED_STREAM, nullptr, &so)))
    {
        printf("  stream-out failed\n");
        return false;
    }
    if (FAILED(g_dev->CreateInputLayout(ie.data(), (UINT)ie.size(), code->GetBufferPointer(), code->GetBufferSize(), &il)))
    {
        printf("  input layout failed\n");
        return false;
    }
    ID3D11Buffer* vb = MakeBuffer(packed.data(), packed.size(), D3D11_BIND_VERTEX_BUFFER);
    D3D11_BUFFER_DESC ob = {};
    ob.ByteWidth = lay.stride * n;
    ob.BindFlags = D3D11_BIND_STREAM_OUTPUT;
    ID3D11Buffer* sob = nullptr;
    g_dev->CreateBuffer(&ob, nullptr, &sob);
    ob.BindFlags = 0;
    ob.Usage = D3D11_USAGE_STAGING;
    ob.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    ID3D11Buffer* st = nullptr;
    g_dev->CreateBuffer(&ob, nullptr, &st);
    g_ctx->ClearState();
    for (auto& c : d.cbs)
    {
        if (c.stage != "VS") continue;
        std::vector<char> b = ReadFile(c.file);
        ID3D11Buffer* cb = MakeBuffer(b.data(), b.size(), D3D11_BIND_CONSTANT_BUFFER);
        g_ctx->VSSetConstantBuffers(c.slot, 1, &cb);
        cb->Release();
    }
    g_ctx->VSSetConstantBuffers(12, 1, &groundCb);
    g_ctx->VSSetShaderResources(5, 1, &trample);
    g_ctx->VSSetSamplers(0, 1, &smp);
    UINT off = 0;
    g_ctx->IASetVertexBuffers(0, 1, &vb, &stride, &off);
    g_ctx->IASetInputLayout(il);
    g_ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_POINTLIST);
    g_ctx->VSSetShader(vs, nullptr, 0);
    g_ctx->GSSetShader(so, nullptr, 0);
    UINT soOff = 0;
    g_ctx->SOSetTargets(1, &sob, &soOff);
    g_ctx->Draw(n, 0);
    ID3D11Buffer* none = nullptr;
    g_ctx->SOSetTargets(1, &none, &soOff);
    g_ctx->CopyResource(st, sob);
    D3D11_MAPPED_SUBRESOURCE m = {};
    g_ctx->Map(st, 0, D3D11_MAP_READ, 0, &m);
    out.assign((const float*)m.pData, (const float*)m.pData + lay.stride / 4 * n);
    g_ctx->Unmap(st, 0);
    st->Release();
    sob->Release();
    vb->Release();
    il->Release();
    so->Release();
    vs->Release();
    return true;
}

static ID3DBlob* CompileGrass(bool bend)
{
    D3D_SHADER_MACRO m[2] = { { bend ? "GRASS_BEND" : "GRASS_PLAIN", "1" }, { nullptr, nullptr } };
    ID3DBlob* b = nullptr;
    ID3DBlob* e = nullptr;
    if (FAILED(D3DCompileFromFile(L"src\\shaders\\custom\\ground_grass_vs.hlsl", m, nullptr, "vs_main", "vs_5_0",
            D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &b, &e)))
    {
        printf("compile failed: %s\n", e ? (const char*)e->GetBufferPointer() : "?");
        return nullptr;
    }
    return b;
}

// Compare two stream-out results; returns the worst error (absolute for non-position, relative to w for position).
static bool Compare(const SoLayout& la, const std::vector<float>& a, const std::vector<float>& b, UINT n, const char* tag)
{
    UINT per = la.stride / 4;
    bool ok = true;
    int col = 0;
    for (size_t e = 0; e < la.names.size(); ++e)
    {
        bool pos = la.names[e] == "SV_Position0";
        double worst = 0.0;
        for (UINT v = 0; v < n; ++v)
        {
            double w = pos ? fabs(a[v * per + col + 3]) : 1.0;
            for (int c = 0; c < la.widths[e]; ++c)
            {
                double d = fabs(a[v * per + col + c] - b[v * per + col + c]) / (w > 1e-6 ? w : 1.0);
                if (d > worst) worst = d;
            }
        }
        bool good = worst < 2e-5;
        ok = ok && good;
        printf("    %s %-13s worst %.3g %s\n", tag, la.names[e].c_str(), worst, good ? "ok" : "DIFFERS");
        col += la.widths[e];
    }
    return ok;
}

int main(int argc, char** argv)
{
    g_dir = std::string("captures\\emu\\") + (argc > 1 ? argv[1] : "materials-frame3483_grass");
    D3D_FEATURE_LEVEL fl = D3D_FEATURE_LEVEL_11_0;
    if (FAILED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, &fl, 1, D3D11_SDK_VERSION, &g_dev, nullptr, &g_ctx)))
    {
        printf("no D3D11 device\n");
        return 1;
    }
    ID3DBlob* plain = CompileGrass(false);
    ID3DBlob* bend = CompileGrass(true);
    if (!plain || !bend) return 1;

    // trample fields: empty, and pressed everywhere (R16_FLOAT 1.0 = 0x3C00); cGround: cell 2.5 cm, range huge,
    // g6 = (max bend 1.2 rad, sample radius 0.3 m, on)
    const int GN = 2048;
    std::vector<unsigned short> zero((size_t)GN * GN, 0), full((size_t)GN * GN, 0x3C00);
    auto makeField = [&](std::vector<unsigned short>& px) {
        D3D11_TEXTURE2D_DESC d = {};
        d.Width = d.Height = GN;
        d.MipLevels = d.ArraySize = 1;
        d.Format = DXGI_FORMAT_R16_FLOAT;
        d.SampleDesc.Count = 1;
        d.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        D3D11_SUBRESOURCE_DATA sd = { px.data(), (UINT)(GN * 2), 0 };
        ID3D11Texture2D* t = nullptr;
        g_dev->CreateTexture2D(&d, &sd, &t);
        ID3D11ShaderResourceView* s = nullptr;
        g_dev->CreateShaderResourceView(t, nullptr, &s);
        t->Release();
        return s;
    };
    ID3D11ShaderResourceView* fZero = makeField(zero);
    ID3D11ShaderResourceView* fFull = makeField(full);
    std::vector<float> gc(28 + 256, 0.0f);
    gc[0] = 0.025f;
    gc[1] = 1e6f;
    gc[24] = 1.2f;
    gc[25] = 0.3f;
    gc[26] = 1.0f;
    ID3D11Buffer* gcb = MakeBuffer(gc.data(), gc.size() * 4, D3D11_BIND_CONSTANT_BUFFER);
    D3D11_SAMPLER_DESC sd = {};
    sd.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
    sd.AddressU = sd.AddressV = sd.AddressW = D3D11_TEXTURE_ADDRESS_WRAP;
    sd.MaxLOD = D3D11_FLOAT32_MAX;
    ID3D11SamplerState* smp = nullptr;
    g_dev->CreateSamplerState(&sd, &smp);

    int fails = 0, runs = 0;
    for (auto& d : ParseGrass())
    {
        std::vector<char> fb = ReadFile("sh_" + d.vs + ".dxbc");
        if (fb.empty()) continue;
        ID3DBlob* fox = nullptr;
        D3DCreateBlob(fb.size(), &fox);
        memcpy(fox->GetBufferPointer(), fb.data(), fb.size());
        std::vector<char> packed;
        std::vector<D3D11_INPUT_ELEMENT_DESC> ie;
        UINT stride = 0;
        UINT n = Expand(d, packed, ie, stride);
        std::vector<float> rf, ra, rb, rc;
        SoLayout lf, la, lb, lc;
        ++runs;
        printf("EID %d: %d indices x %d instances = %u vertices\n", d.eid, d.count, d.inst, n);
        if (!RunGrass(d, fox, packed, n, stride, ie, fZero, gcb, smp, rf, lf) ||
            !RunGrass(d, plain, packed, n, stride, ie, fZero, gcb, smp, ra, la) ||
            !RunGrass(d, bend, packed, n, stride, ie, fZero, gcb, smp, rb, lb) ||
            !RunGrass(d, bend, packed, n, stride, ie, fFull, gcb, smp, rc, lc) || lf.stride != la.stride)
        {
            ++fails;
            continue;
        }
        bool okA = Compare(lf, rf, ra, n, "A port      ");
        bool okB = Compare(lf, rf, rb, n, "B bend, idle");
        // C: how far the clip-space positions moved, in screen fractions (an eye check, not a gate)
        UINT per = lf.stride / 4;
        double moved = 0.0;
        for (UINT v = 0; v < n; ++v)
        {
            double wa = rf[v * per + 3], wc = rc[v * per + 3];
            if (fabs(wa) < 1e-6 || fabs(wc) < 1e-6) continue;
            double dx = rf[v * per] / wa - rc[v * per] / wc, dy = rf[v * per + 1] / wa - rc[v * per + 1] / wc;
            double m = sqrt(dx * dx + dy * dy);
            if (m > moved) moved = m;
        }
        printf("    C bend, pressed: vertices moved up to %.3f of the screen height\n", moved * 0.5);
        bool ok = okA && okB && moved > 0.0;
        printf("  %s\n", ok ? "PASS" : "FAIL");
        fails += ok ? 0 : 1;
        fox->Release();
    }
    printf("RESULT %s (%d draws, %d failed)\n", (fails == 0 && runs > 0) ? "PASS" : "FAIL", runs, fails);
    return fails == 0 && runs > 0 ? 0 : 1;
}
