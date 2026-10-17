#define _CRT_SECURE_NO_WARNINGS
#define NOMINMAX
// Offline GPU run of the strand hair phase 2 shaders (src/shaders/custom/hair_strands.hlsl) on a capture: the hair cards
// streamed out through hair_groom.hlsl gs_so (as hair_groom_gpu_emu.cpp), the groom baked on the CPU
// (mgsvcs_hairgroom_bake.h), then cs_points -> cs_bounds -> deep opacity map -> lit strands -> skin opacity, as the plugin
// will run them. Writes the strands' premultiplied HDR colour + coverage and the skin's opacity toward the sun as raw floats
// for tests/hair_strands_gpu_check.py, and the GPU time of every pass.
// Usage: hair_strands_emu <job.txt>   (repo root as working directory; the job file is written by the check script)
#include <windows.h>
#include <d3d11.h>
#include <d3dcompiler.h>
#include <stdio.h>
#include <string>
#include <algorithm>
#include <vector>

#include "../../src/plugin/mgsvcs_hairgroom_bake.h"
#include "../../src/plugin/mgsvcs_hairgroom_types.h"

#pragma comment(lib, "d3d11.lib")
#pragma comment(lib, "d3dcompiler.lib")
#pragma comment(lib, "dxgi.lib")

static UINT W = 1920, H = 1080;   // the frame's size (job: size)
static const UINT kDomRes = 512;

static std::vector<char> read_file(const char* path)
{
    std::vector<char> d;
    FILE* f = fopen(path, "rb");
    if (!f) return d;
    fseek(f, 0, SEEK_END);
    d.resize((size_t)ftell(f));
    fseek(f, 0, SEEK_SET);
    if (!d.empty()) fread(d.data(), 1, d.size(), f);
    fclose(f);
    return d;
}

static bool write_file(const std::string& path, const void* data, size_t n)
{
    FILE* f = fopen(path.c_str(), "wb");
    if (!f) return false;
    fwrite(data, 1, n, f);
    fclose(f);
    return true;
}

static ID3DBlob* compile_file(const wchar_t* file, const char* entry, const char* target)
{
    ID3DBlob* b = NULL;
    ID3DBlob* e = NULL;
    if (FAILED(D3DCompileFromFile(file, NULL, D3D_COMPILE_STANDARD_FILE_INCLUDE, entry, target, D3DCOMPILE_OPTIMIZATION_LEVEL3,
            0, &b, &e)))
    {
        printf("compile %s: %s\n", entry, e ? (const char*)e->GetBufferPointer() : "?");
        return NULL;
    }
    return b;
}

static const char kStandInVs[] =
    "struct V { float4 view; float4 uv_n; float4 nb; };\n"   // view xyz; uv xy, normal x y; normal z, binormal xyz
    "StructuredBuffer<V> g_v : register(t0);\n"
    "cbuffer cVSScene : register(b2) { float4 g_vsScene[30]; };\n"
    "struct HairVsOut { float4 pos : SV_Position; float4 color : COLOR0; float2 uv : TEXCOORD0; float3 t3 : TEXCOORD3;\n"
    "  float3 toEye : TEXCOORD4; float3 tangent : TEXCOORD5; float3 binormal : TEXCOORD6; float3 normal : TEXCOORD7; };\n"
    "HairVsOut main(uint vid : SV_VertexID) {\n"
    "  V v = g_v[vid]; float4 p = float4(v.view.xyz, 1);\n"
    "  HairVsOut o;\n"
    "  o.pos = float4(dot(g_vsScene[4], p), dot(g_vsScene[5], p), dot(g_vsScene[6], p), dot(g_vsScene[7], p));\n"
    "  o.color = 1; o.uv = v.uv_n.xy; o.t3 = 0; o.toEye = -normalize(v.view.xyz); o.tangent = 0;\n"
    "  o.binormal = v.nb.yzw; o.normal = float3(v.uv_n.zw, v.nb.x); return o; }\n";

static bool invert4(const double m[16], double inv[16])
{
    double a[4][8];
    for (int r = 0; r < 4; ++r)
        for (int c = 0; c < 8; ++c) a[r][c] = c < 4 ? m[r * 4 + c] : (c - 4 == r ? 1.0 : 0.0);
    for (int c = 0; c < 4; ++c)
    {
        int piv = c;
        for (int r = c + 1; r < 4; ++r) if (fabs(a[r][c]) > fabs(a[piv][c])) piv = r;
        if (fabs(a[piv][c]) < 1e-15) return false;
        for (int k = 0; k < 8; ++k) { double t = a[c][k]; a[c][k] = a[piv][k]; a[piv][k] = t; }
        double d = a[c][c];
        for (int k = 0; k < 8; ++k) a[c][k] /= d;
        for (int r = 0; r < 4; ++r)
            if (r != c) { double f = a[r][c]; for (int k = 0; k < 8; ++k) a[r][k] -= f * a[c][k]; }
    }
    for (int r = 0; r < 4; ++r) for (int c = 0; c < 4; ++c) inv[r * 4 + c] = a[r][c + 4];
    return true;
}

struct Job
{
    std::string cards, frame, alpha, out, tex[3];
    std::string surfDir, surfTex;   // sculpted hair: the head mesh's export and its colour texture (raw RGBA)
    std::vector<int> surfEids;
    int surfW = 0, surfH = 0, surfStrands = 40000;
    std::vector<int> eids;   // the character's hair draws (any number)
    int typeMap = 0;         // 1: Snake's texture-cell type map for unknown meshes (else painted length only)
    int debugTerm = 0;       // hair_strands.hlsl g_k4.y: one light term only
    int aw = 0, ah = 0, tw[3] = { 0, 0, 0 }, th[3] = { 0, 0, 0 };
    float sun[6] = { 0, 1, 0, 1, 1, 1 };
    float k[15] = { 0.4f, 0.2f, 0.3f, 0.13f, 50.0f, 0.4f, 0.2f, 0.8f, 1.12f, 0.03f, 0.00018f, 0.004f, 0.015f, 0.35f, 0.3f };
    std::vector<std::pair<std::string, float>> bake;   // HgParams overrides by name
};

// One setting per line, fields separated by tabs (paths may hold spaces): key, then its values.
static bool read_job(const char* path, Job& j)
{
    std::vector<char> d = read_file(path);
    if (d.empty()) return false;
    d.push_back(0);
    char* ctx = NULL;
    for (char* line = strtok_s(d.data(), "\r\n", &ctx); line; line = strtok_s(NULL, "\r\n", &ctx))
    {
        std::vector<std::string> f;
        for (const char* p = line;;)
        {
            const char* tab = strchr(p, '\t');
            f.push_back(tab ? std::string(p, tab - p) : std::string(p));
            if (!tab) break;
            p = tab + 1;
        }
        const std::string& key = f[0];
        auto num = [&](size_t i) { return i < f.size() ? (float)atof(f[i].c_str()) : 0.0f; };
        if (key == "cards" && f.size() > 2)
        {
            j.cards = f[1];
            for (const char* q = f[2].c_str(); *q;)
            {
                j.eids.push_back(atoi(q));
                const char* comma = strchr(q, ',');
                if (!comma) break;
                q = comma + 1;
            }
        }
        else if (key == "size" && f.size() > 2) { W = (UINT)atoi(f[1].c_str()); H = (UINT)atoi(f[2].c_str()); }
        else if (key == "typemap" && f.size() > 1) j.typeMap = atoi(f[1].c_str());
        else if (key == "surface" && f.size() > 5)
        {
            j.surfDir = f[1];
            for (const char* q = f[2].c_str(); *q;)
            {
                j.surfEids.push_back(atoi(q));
                const char* comma = strchr(q, ',');
                if (!comma) break;
                q = comma + 1;
            }
            j.surfTex = f[3];
            j.surfW = atoi(f[4].c_str());
            j.surfH = atoi(f[5].c_str());
        }
        else if (key == "surfstrands" && f.size() > 1) j.surfStrands = atoi(f[1].c_str());
        else if (key == "debug" && f.size() > 1) j.debugTerm = atoi(f[1].c_str());
        else if (key == "frame" && f.size() > 1) j.frame = f[1];
        else if (key == "out" && f.size() > 1) j.out = f[1];
        else if (key == "alpha" && f.size() > 3) { j.alpha = f[1]; j.aw = atoi(f[2].c_str()); j.ah = atoi(f[3].c_str()); }
        else if (key == "tex" && f.size() > 4)
        {
            int i = f[1] == "diffuse" ? 0 : f[1] == "srm" ? 1 : f[1] == "shift" ? 2 : -1;
            if (i >= 0) { j.tex[i] = f[2]; j.tw[i] = atoi(f[3].c_str()); j.th[i] = atoi(f[4].c_str()); }
        }
        else if (key == "sun") for (int i = 0; i < 6; ++i) j.sun[i] = num(1 + i);
        else if (key == "k") for (int i = 0; i < 15 && 1 + i < (int)f.size(); ++i) j.k[i] = num(1 + i);
        else if (key == "bake" && f.size() > 2) j.bake.push_back(std::make_pair(f[1], num(2)));
    }
    return !j.cards.empty() && !j.frame.empty() && !j.alpha.empty() && !j.out.empty();
}

struct Gpu
{
    ID3D11Device* dev = NULL;
    ID3D11DeviceContext* ctx = NULL;

    ID3D11Buffer* sbuf(const void* data, UINT count, UINT stride, bool uav, ID3D11ShaderResourceView** srv,
        ID3D11UnorderedAccessView** u)
    {
        D3D11_BUFFER_DESC d = {};
        d.ByteWidth = count * stride; d.Usage = D3D11_USAGE_DEFAULT;
        d.BindFlags = D3D11_BIND_SHADER_RESOURCE | (uav ? D3D11_BIND_UNORDERED_ACCESS : 0);
        d.MiscFlags = D3D11_RESOURCE_MISC_BUFFER_STRUCTURED; d.StructureByteStride = stride;
        D3D11_SUBRESOURCE_DATA i0 = { data, 0, 0 };
        ID3D11Buffer* b = NULL;
        dev->CreateBuffer(&d, data ? &i0 : NULL, &b);
        if (srv) dev->CreateShaderResourceView(b, NULL, srv);
        if (uav && u) dev->CreateUnorderedAccessView(b, NULL, u);
        return b;
    }

    ID3D11Texture2D* tex(UINT w, UINT h, DXGI_FORMAT fmt, UINT bind, const void* data, UINT pitch, DXGI_FORMAT srvFmt,
        ID3D11ShaderResourceView** srv)
    {
        D3D11_TEXTURE2D_DESC td = {};
        td.Width = w; td.Height = h; td.MipLevels = 1; td.ArraySize = 1; td.SampleDesc.Count = 1;
        td.Usage = D3D11_USAGE_DEFAULT; td.Format = fmt; td.BindFlags = bind;
        D3D11_SUBRESOURCE_DATA i0 = { data, pitch, 0 };
        ID3D11Texture2D* t = NULL;
        if (FAILED(dev->CreateTexture2D(&td, data ? &i0 : NULL, &t))) return NULL;
        if (srv)
        {
            D3D11_SHADER_RESOURCE_VIEW_DESC sd = {};
            sd.Format = srvFmt; sd.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D; sd.Texture2D.MipLevels = 1;
            dev->CreateShaderResourceView(t, &sd, srv);
        }
        return t;
    }

    template <class T> T* shader(const wchar_t* file, const char* entry, const char* target);
};

template <> ID3D11ComputeShader* Gpu::shader<ID3D11ComputeShader>(const wchar_t* file, const char* entry, const char* target)
{
    ID3DBlob* b = compile_file(file, entry, target);
    ID3D11ComputeShader* s = NULL;
    if (b) dev->CreateComputeShader(b->GetBufferPointer(), b->GetBufferSize(), NULL, &s);
    return s;
}
template <> ID3D11VertexShader* Gpu::shader<ID3D11VertexShader>(const wchar_t* file, const char* entry, const char* target)
{
    ID3DBlob* b = compile_file(file, entry, target);
    ID3D11VertexShader* s = NULL;
    if (b) dev->CreateVertexShader(b->GetBufferPointer(), b->GetBufferSize(), NULL, &s);
    return s;
}
template <> ID3D11PixelShader* Gpu::shader<ID3D11PixelShader>(const wchar_t* file, const char* entry, const char* target)
{
    ID3DBlob* b = compile_file(file, entry, target);
    ID3D11PixelShader* s = NULL;
    if (b) dev->CreatePixelShader(b->GetBufferPointer(), b->GetBufferSize(), NULL, &s);
    return s;
}

struct Timer
{
    ID3D11Query* disjoint = NULL;
    std::vector<ID3D11Query*> marks;
    std::vector<const char*> names;
    void begin(ID3D11Device* dev, ID3D11DeviceContext* ctx)
    {
        D3D11_QUERY_DESC qd = { D3D11_QUERY_TIMESTAMP_DISJOINT, 0 };
        dev->CreateQuery(&qd, &disjoint);
        ctx->Begin(disjoint);
        mark(dev, ctx, "start");
    }
    void mark(ID3D11Device* dev, ID3D11DeviceContext* ctx, const char* name)
    {
        D3D11_QUERY_DESC qd = { D3D11_QUERY_TIMESTAMP, 0 };
        ID3D11Query* q = NULL;
        dev->CreateQuery(&qd, &q);
        ctx->End(q);
        marks.push_back(q);
        names.push_back(name);
    }
    void report(ID3D11DeviceContext* ctx)
    {
        ctx->End(disjoint);
        D3D11_QUERY_DATA_TIMESTAMP_DISJOINT dj = {};
        while (ctx->GetData(disjoint, &dj, sizeof(dj), 0) == S_FALSE) {}
        std::vector<UINT64> t(marks.size());
        for (size_t i = 0; i < marks.size(); ++i)
            while (ctx->GetData(marks[i], &t[i], sizeof(UINT64), 0) == S_FALSE) {}
        if (dj.Disjoint) { printf("GPU times: disjoint, not valid\n"); return; }
        printf("GPU times (ms):");
        for (size_t i = 1; i < marks.size(); ++i)
            printf(" %s %.3f", names[i], (double)(t[i] - t[i - 1]) * 1000.0 / (double)dj.Frequency);
        printf(" | total %.3f\n", (double)(t.back() - t[0]) * 1000.0 / (double)dj.Frequency);
    }
};

int main(int argc, char** argv)
{
    Job job;
    if (argc < 2 || !read_job(argv[1], job)) { printf("usage: hair_strands_emu <job.txt>\n"); return 1; }

    // ---- cards (the export's post-VS vertices back to view space) and the scene constants
    std::vector<char> cbRaw = read_file((job.cards + "/cvsscene.bin").c_str());
    std::vector<char> al = read_file(job.alpha.c_str());
    if (cbRaw.size() < 480 || (int)al.size() < job.aw * job.ah) { printf("FAIL: missing cvsscene / alpha\n"); return 1; }
    const float* rows = (const float*)cbRaw.data();
    double proj[16], inv[16];
    for (int i = 0; i < 16; ++i) proj[i] = rows[16 + i];
    invert4(proj, inv);
    // the post-VS layout from the export's description ("stride N", "out NAME comps=C reg=R" in output order): position,
    // texture position, binormal (TEXCOORD6), normal (TEXCOORD7) of fox3ddf_hair_vs and the skinned head's VS alike
    HgCards cards, head;
    std::vector<float> vin;
    auto load = [&](const std::string& dir, const std::vector<int>& eids, HgCards& out) {
        for (int e : eids)
        {
            char p[600];
            sprintf(p, "%s/hair_%d_vs.txt", dir.c_str(), e);
            std::vector<char> desc = read_file(p);
            desc.push_back(0);
            int stride = 0, offUv = -1, offBin = -1, offNrm = -1, at = 0;
            char* ctx2 = NULL;
            for (char* line = strtok_s(desc.data(), "\r\n", &ctx2); line; line = strtok_s(NULL, "\r\n", &ctx2))
            {
                char name[64] = {};
                int comps = 0;
                if (sscanf(line, "stride %d", &stride) == 1) continue;
                if (sscanf(line, "out %63s comps=%d", name, &comps) == 2)
                {
                    if (!strcmp(name, "TEXCOORD0")) offUv = at;
                    if (!strcmp(name, "TEXCOORD6")) offBin = at;
                    if (!strcmp(name, "TEXCOORD7")) offNrm = at;
                    at += comps;
                }
            }
            sprintf(p, "%s/hair_%d_vs.bin", dir.c_str(), e);
            std::vector<char> vb = read_file(p);
            sprintf(p, "%s/hair_%d_ib.bin", dir.c_str(), e);
            std::vector<char> ib = read_file(p);
            if (vb.empty() || ib.empty() || stride <= 0 || offUv < 0 || offBin < 0 || offNrm < 0)
            {
                printf("FAIL: draw %d of %s not exported or its layout unknown\n", e, dir.c_str());
                return false;
            }
            const int fl = stride / 4;
            const float* v = (const float*)vb.data();
            const uint16_t* idx = (const uint16_t*)ib.data();
            for (size_t i = 0; i + 2 < ib.size() / 2; i += 3)
                for (int k = 0; k < 3; ++k)
                {
                    const float* x = v + (size_t)idx[i + k] * fl;
                    double vh[4];
                    for (int r = 0; r < 4; ++r) vh[r] = inv[r * 4] * x[0] + inv[r * 4 + 1] * x[1] + inv[r * 4 + 2] * x[2] + inv[r * 4 + 3] * x[3];
                    float vp[3] = { (float)(vh[0] / vh[3]), (float)(vh[1] / vh[3]), (float)(vh[2] / vh[3]) };
                    out.pos.insert(out.pos.end(), vp, vp + 3);
                    out.uv.push_back(x[offUv]); out.uv.push_back(x[offUv + 1]);
                    for (int r = 0; r < 3; ++r) out.bin.push_back(x[offBin + r]);
                    for (int r = 0; r < 3; ++r) out.nrm.push_back(x[offNrm + r]);
                    float row[12] = { vp[0], vp[1], vp[2], 0, x[offUv], x[offUv + 1], x[offNrm], x[offNrm + 1], x[offNrm + 2],
                        x[offBin], x[offBin + 1], x[offBin + 2] };
                    vin.insert(vin.end(), row, row + 12);
                }
        }
        return true;
    };
    if (!load(job.cards, job.eids, cards)) return 1;
    if (!job.surfDir.empty() && !load(job.surfDir, job.surfEids, head)) return 1;
    const int ntCards = cards.tris();
    const UINT nv = (UINT)(vin.size() / 12);

    // ---- the groom (the plugin's bake)
    std::vector<uint8_t> alpha(al.begin(), al.begin() + (size_t)job.aw * job.ah);
    HgParams prm;
    for (int k = 0; k < kHgMeshCount; ++k)
        if (kHgMeshes[k].tris == cards.tris()) { prm.triType = kHgMeshes[k].type; prm.triTypeCount = kHgMeshes[k].tris; }
    if (job.typeMap) { prm.uvType = kHgTypeMap; prm.uvTypeW = kHgTypeW; prm.uvTypeH = kHgTypeH; }
    printf("hair types: %s\n", prm.triType ? "known mesh table" : job.typeMap ? "Snake's texture map" : "painted length");
    for (const auto& kv : job.bake)
    {
        struct { const char* name; float* v; } fields[] = {
            { "scalpScale", &prm.scalpScale }, { "inertia", &prm.inertia }, { "tousle", &prm.tousle },
            { "flyaway", &prm.flyaway }, { "lockRadius", &prm.lockRadius }, { "lockFollow", &prm.lockFollow },
            { "lockConverge", &prm.lockConverge }, { "bundleRadius", &prm.bundleRadius },
            { "bundleFollow", &prm.bundleFollow }, { "bundleConverge", &prm.bundleConverge },
            { "followTousle", &prm.followTousle }, { "guideTousle", &prm.guideTousle },
            { "guideOutside", &prm.guideOutside }, { "pointSpacing", &prm.pointSpacing }, { "waveJitter", &prm.waveJitter },
            { "lockLiftMin", &prm.lockLiftMin }, { "lockLiftMax", &prm.lockLiftMax }, { "waveAmp", &prm.waveAmp }, { "waveLen", &prm.waveLen },
            { "beardKeep", &prm.beardKeep }, { "clumpFrac", &prm.clumpFrac }, { "clumpAmount", &prm.clumpAmount } };
        bool known = false;
        for (auto& fl : fields)
            if (kv.first == fl.name) { *fl.v = kv.second; known = true; }
        if (kv.first == "strands") { prm.strands = (int)kv.second; known = true; }
        if (kv.first == "traceGuides") { prm.traceGuides = (int)kv.second; known = true; }
        if (!known) { printf("FAIL: unknown bake setting %s\n", kv.first.c_str()); return 1; }
    }
    HgGroom g;
    std::string why;
    if (!hg_bake(cards, alpha, job.aw, job.ah, prm, g, why)) { printf("FAIL: bake: %s\n", why.c_str()); return 1; }
    // sculpted hair: strands over the hair painted into the head's texture (hg_surface_hair_map), the game's hair under them
    HgGroom gs;
    std::vector<uint8_t> headRgba;
    if (head.tris() > 0)
    {
        std::vector<char> t = read_file(job.surfTex.c_str());
        if (t.size() != (size_t)job.surfW * job.surfH * 4) { printf("FAIL: head colour texture\n"); return 1; }
        headRgba.assign(t.begin(), t.end());
        std::vector<uint8_t> mask;
        std::vector<float> strokes;
        DWORD t0 = GetTickCount();
        hg_surface_hair_map(headRgba, job.surfW, job.surfH, mask, strokes);
        size_t hairTexels = 0;
        for (uint8_t m : mask) hairTexels += m != 0;
        HgParams ps = prm;
        ps.surface = 1;
        ps.strands = job.surfStrands;
        ps.rootDepth = 0.0003f;
        ps.lockLiftMin = 0.0f;
        ps.lockLiftMax = 0.0025f;
        ps.triType = nullptr;
        ps.triTypeCount = 0;
        ps.uvType = nullptr;
        if (!hg_bake(head, mask, job.surfW, job.surfH, ps, gs, why, &strokes)) { printf("FAIL: surface bake: %s\n", why.c_str()); return 1; }
        printf("sculpted hair: %d head triangles, hair painted on %.1f %% of its texture, %d strands, %.0f ms\n", head.tris(),
            100.0 * hairTexels / mask.size(), gs.strands(), (double)(GetTickCount() - t0));
    }
    const UINT strandsA = (UINT)g.strands(), strandsAll = strandsA + (UINT)gs.strands();
    if (strandsAll >= (1u << 17)) { printf("FAIL: %u strands (the point word holds 131071)\n", strandsAll); return 1; }
    const UINT np = (UINT)((g.off.size() + gs.off.size()) / 3);
    std::vector<UINT> strand((size_t)strandsAll * 4);
    std::vector<float> pts((size_t)np * 4);
    std::vector<UINT> seg;
    // one strand set: the cards' groom, then the sculpted hair's (its triangles after the cards' in the stream-out, its
    // locks numbered after the cards' strands, hair_strands.hlsl g_strand.w bit 2 = from the head's texture)
    auto append = [&](const HgGroom& gg, UINT strandBase, UINT pointBase, UINT triBase, UINT surfaceBit) {
        for (int s0 = 0; s0 < gg.strands(); ++s0)
        {
            const UINT s = strandBase + (UINT)s0;
            strand[s * 4] = (UINT)gg.tri[s0] + triBase;
            memcpy(&strand[s * 4 + 1], &gg.bary[s0 * 2], 8);
            strand[s * 4 + 3] = (UINT)gg.type[s0] | (surfaceBit << 2) | (((UINT)gg.lock[s0] + strandBase) << 3);
            const int c = gg.count[s0];
            const bool shortHair = gg.type[s0] != 0;
            for (int j = 0; j < c; ++j)
            {
                size_t i = (size_t)pointBase + gg.first[s0] + j;
                memcpy(&pts[i * 4], &gg.off[((size_t)gg.first[s0] + j) * 3], 12);
                float f = c > 1 ? (float)j / (float)(c - 1) : 0.0f;
                float t = shortHair ? 0.6f + 0.4f * f : f;   // the strand lab's parameter (hair_groom_bake_check.load_strands)
                UINT word = s | ((UINT)(t * 32767.0f + 0.5f) << 17);
                memcpy(&pts[i * 4 + 3], &word, 4);
                if (j + 1 < c) seg.push_back((UINT)i);
            }
        }
    };
    append(g, 0, 0, 0, 0);
    append(gs, strandsA, (UINT)(g.off.size() / 3), (UINT)ntCards, 1);
    printf("groom: %u strands, %u points, %zu segments\n", strandsAll, np, seg.size());
    {
        // shape: how far scalp strands (8+ points) bend away from their root -> tip chord, and how often they turn
        // (sign changes of the bend across the chord, in the root frame's t-b plane = along the scalp), median over strands
        std::vector<float> bend, turns;
        for (int s = 0; s < g.strands(); ++s)
        {
            if (g.type[s] != 0 || g.count[s] < 8) continue;
            const float* o = &g.off[(size_t)g.first[s] * 3];
            const int c = g.count[s];
            float ax = o[(c - 1) * 3] - o[0], ay = o[(c - 1) * 3 + 1] - o[1], az = o[(c - 1) * 3 + 2] - o[2];
            float chord = sqrtf(ax * ax + ay * ay + az * az) + 1e-9f;
            ax /= chord; ay /= chord; az /= chord;
            float worst = 0;
            int flips = 0;
            float prev = 0;
            for (int j = 1; j + 1 < c; ++j)
            {
                // second difference, its component across the chord within the t-b plane: the local sideways bend
                float dx = o[(j + 1) * 3] - 2 * o[j * 3] + o[(j - 1) * 3];
                float dy = o[(j + 1) * 3 + 1] - 2 * o[j * 3 + 1] + o[(j - 1) * 3 + 1];
                float side = -dx * ay + dy * ax;
                if (j > 1 && side * prev < 0) ++flips;
                prev = side;
                float px = o[j * 3] - o[0], py = o[j * 3 + 1] - o[1], pz = o[j * 3 + 2] - o[2];
                float along = px * ax + py * ay + pz * az;
                float qx = px - ax * along, qy = py - ay * along, qz = pz - az * along;
                worst = std::max(worst, sqrtf(qx * qx + qy * qy + qz * qz));
            }
            bend.push_back(worst);
            turns.push_back((float)flips);
        }
        if (!bend.empty())
        {
            std::sort(bend.begin(), bend.end());
            std::sort(turns.begin(), turns.end());
            printf("groom shape: %zu scalp strands, median bend from the chord %.1f mm, median sideways turns %.0f\n",
                bend.size(), bend[bend.size() / 2] * 1000.0f, turns[turns.size() / 2]);
        }
    }

    // ---- device: the GPU with the most dedicated memory (the game's)
    IDXGIFactory1* fac = NULL;
    CreateDXGIFactory1(__uuidof(IDXGIFactory1), (void**)&fac);
    IDXGIAdapter1* best = NULL;
    SIZE_T mem = 0;
    IDXGIAdapter1* a1 = NULL;
    for (UINT i = 0; fac && fac->EnumAdapters1(i, &a1) != DXGI_ERROR_NOT_FOUND; ++i)
    {
        DXGI_ADAPTER_DESC1 d;
        a1->GetDesc1(&d);
        if (!(d.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) && d.DedicatedVideoMemory > mem) { if (best) best->Release(); best = a1; mem = d.DedicatedVideoMemory; }
        else a1->Release();
    }
    Gpu gpu;
    D3D11CreateDevice(best, best ? D3D_DRIVER_TYPE_UNKNOWN : D3D_DRIVER_TYPE_HARDWARE, NULL, 0, NULL, 0, D3D11_SDK_VERSION,
        &gpu.dev, NULL, &gpu.ctx);
    if (!gpu.dev) { printf("FAIL: no device\n"); return 1; }
    ID3D11Device* dev = gpu.dev;
    ID3D11DeviceContext* ctx = gpu.ctx;

    // ---- the cards streamed out exactly as in the game (hair_groom.hlsl gs_so)
    ID3DBlob* b = NULL;
    ID3DBlob* e = NULL;
    if (FAILED(D3DCompile(kStandInVs, sizeof(kStandInVs) - 1, "standin", NULL, NULL, "main", "vs_5_0", 0, 0, &b, &e)))
    { printf("FAIL: stand-in VS\n"); return 1; }
    ID3D11VertexShader* standVs; dev->CreateVertexShader(b->GetBufferPointer(), b->GetBufferSize(), NULL, &standVs);
    b = compile_file(L"src\\shaders\\custom\\hair_groom.hlsl", "gs_so", "gs_5_0");
    if (!b) return 1;
    D3D11_SO_DECLARATION_ENTRY decl[7] = {
        { 0, "VPOS", 0, 0, 3, 0 }, { 0, "UV", 0, 0, 2, 0 }, { 0, "NRM", 0, 0, 3, 0 }, { 0, "BIN", 0, 0, 3, 0 },
        { 0, "PR", 0, 0, 4, 0 }, { 0, "PR", 1, 0, 4, 0 }, { 0, "PR", 2, 0, 4, 0 } };
    UINT soStride = 23 * 4;
    ID3D11GeometryShader* gsSo = NULL;
    if (FAILED(dev->CreateGeometryShaderWithStreamOutput(b->GetBufferPointer(), b->GetBufferSize(), decl, 7, &soStride, 1,
            D3D11_SO_NO_RASTERIZED_STREAM, NULL, &gsSo)))
    { printf("FAIL: gs_so\n"); return 1; }
    ID3D11ShaderResourceView* vinSrv = NULL;
    gpu.sbuf(vin.data(), nv, 48, false, &vinSrv, NULL);
    D3D11_BUFFER_DESC cbd = { 480, D3D11_USAGE_DEFAULT, D3D11_BIND_CONSTANT_BUFFER, 0, 0, 0 };
    D3D11_SUBRESOURCE_DATA cbi = { rows, 0, 0 };
    ID3D11Buffer* sceneCb; dev->CreateBuffer(&cbd, &cbi, &sceneCb);
    D3D11_BUFFER_DESC sod = {};
    sod.ByteWidth = nv * soStride; sod.Usage = D3D11_USAGE_DEFAULT; sod.BindFlags = D3D11_BIND_STREAM_OUTPUT | D3D11_BIND_SHADER_RESOURCE;
    ID3D11Buffer* so; dev->CreateBuffer(&sod, NULL, &so);
    D3D11_SHADER_RESOURCE_VIEW_DESC srd = {};
    srd.Format = DXGI_FORMAT_R32_FLOAT; srd.ViewDimension = D3D11_SRV_DIMENSION_BUFFER; srd.Buffer.NumElements = sod.ByteWidth / 4;
    ID3D11ShaderResourceView* soSrv; dev->CreateShaderResourceView(so, &srd, &soSrv);
    UINT off = 0;
    ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    ctx->VSSetShader(standVs, NULL, 0);
    ctx->VSSetShaderResources(0, 1, &vinSrv);
    ctx->VSSetConstantBuffers(2, 1, &sceneCb);
    ctx->GSSetShader(gsSo, NULL, 0);
    ctx->GSSetConstantBuffers(2, 1, &sceneCb);
    ctx->SOSetTargets(1, &so, &off);
    ctx->Draw(nv, 0);
    ID3D11Buffer* noSo = NULL;
    ctx->SOSetTargets(1, &noSo, &off);
    ctx->GSSetShader(NULL, NULL, 0);

    // ---- the frame without the hair cards, the hair textures
    std::vector<char> amb = read_file((job.frame + "/ambient_diffuse.bin").c_str());
    std::vector<char> ld = read_file((job.frame + "/combine_t9.bin").c_str());
    std::vector<char> lsRaw = read_file((job.frame + "/combine_t10.bin").c_str());   // specular light (the game's compose)
    std::vector<char> dz = read_file((job.frame + "/combine_t11.bin").c_str());
    if (amb.size() != (size_t)W * H * 8 || ld.size() != (size_t)W * H * 8 || dz.size() != (size_t)W * H * 8)
    { printf("FAIL: frame buffers missing or not %ux%u\n", W, H); return 1; }
    ID3D11ShaderResourceView *ambSrv = NULL, *ldSrv = NULL, *lsSrv = NULL, *depthSrv = NULL, *texSrv[3] = { NULL, NULL, NULL };
    if (lsRaw.size() == (size_t)W * H * 8)
        gpu.tex(W, H, DXGI_FORMAT_R16G16B16A16_FLOAT, D3D11_BIND_SHADER_RESOURCE, lsRaw.data(), W * 8, DXGI_FORMAT_R16G16B16A16_FLOAT, &lsSrv);
    gpu.tex(W, H, DXGI_FORMAT_R16G16B16A16_FLOAT, D3D11_BIND_SHADER_RESOURCE, amb.data(), W * 8, DXGI_FORMAT_R16G16B16A16_FLOAT, &ambSrv);
    gpu.tex(W, H, DXGI_FORMAT_R16G16B16A16_FLOAT, D3D11_BIND_SHADER_RESOURCE, ld.data(), W * 8, DXGI_FORMAT_R16G16B16A16_FLOAT, &ldSrv);
    gpu.tex(W, H, DXGI_FORMAT_R32G8X24_TYPELESS, D3D11_BIND_SHADER_RESOURCE, dz.data(), W * 8,
        DXGI_FORMAT_R32_FLOAT_X8X24_TYPELESS, &depthSrv);
    for (int i = 0; i < 3; ++i)
    {
        std::vector<char> t = read_file(job.tex[i].c_str());
        if (t.size() != (size_t)job.tw[i] * job.th[i] * 4) { printf("FAIL: hair texture %d\n", i); return 1; }
        gpu.tex(job.tw[i], job.th[i], DXGI_FORMAT_R8G8B8A8_UNORM, D3D11_BIND_SHADER_RESOURCE, t.data(), job.tw[i] * 4,
            DXGI_FORMAT_R8G8B8A8_UNORM, &texSrv[i]);
    }
    if (!ambSrv || !ldSrv || !depthSrv || !texSrv[0] || !texSrv[1] || !texSrv[2]) { printf("FAIL: textures\n"); return 1; }
    // the head's colour texture (sculpted hair strands take their colour from it); a grey texel without one
    ID3D11ShaderResourceView* headSrv = NULL;
    const uint8_t grey[4] = { 128, 128, 128, 255 };
    if (!headRgba.empty())
    {
        // with its mip chain, as the game's texture has (the strands read a blurred level)
        D3D11_TEXTURE2D_DESC td = {};
        td.Width = job.surfW; td.Height = job.surfH; td.MipLevels = 0; td.ArraySize = 1; td.SampleDesc.Count = 1;
        td.Usage = D3D11_USAGE_DEFAULT; td.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
        td.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET; td.MiscFlags = D3D11_RESOURCE_MISC_GENERATE_MIPS;
        ID3D11Texture2D* ht = NULL;
        dev->CreateTexture2D(&td, NULL, &ht);
        dev->CreateShaderResourceView(ht, NULL, &headSrv);
        ctx->UpdateSubresource(ht, 0, NULL, headRgba.data(), job.surfW * 4, 0);
        ctx->GenerateMips(headSrv);
    }
    else
        gpu.tex(1, 1, DXGI_FORMAT_R8G8B8A8_UNORM, D3D11_BIND_SHADER_RESOURCE, grey, 4, DXGI_FORMAT_R8G8B8A8_UNORM, &headSrv);

    // ---- the groom's buffers and settings
    ID3D11ShaderResourceView *strandSrv, *pointSrv, *segSrv, *viewSrv, *clipSrv, *boundsSrv;
    ID3D11UnorderedAccessView *viewUav, *clipUav, *boundsUav;
    gpu.sbuf(strand.data(), strandsAll, 16, false, &strandSrv, NULL);
    gpu.sbuf(pts.data(), np, 16, false, &pointSrv, NULL);
    gpu.sbuf(seg.data(), (UINT)seg.size(), 4, false, &segSrv, NULL);
    gpu.sbuf(NULL, np, 16, true, &viewSrv, &viewUav);
    gpu.sbuf(NULL, np, 16, true, &clipSrv, &clipUav);
    gpu.sbuf(NULL, 1, 16, true, &boundsSrv, &boundsUav);
    UINT reset[4] = { 0xffffffffu, 0xffffffffu, 0u, 0u };
    D3D11_BUFFER_DESC rbd = { 16, D3D11_USAGE_DEFAULT, D3D11_BIND_UNORDERED_ACCESS, 0, D3D11_RESOURCE_MISC_BUFFER_ALLOW_RAW_VIEWS, 0 };
    D3D11_SUBRESOURCE_DATA rbi = { reset, 0, 0 };
    ID3D11Buffer* rawBuf; dev->CreateBuffer(&rbd, &rbi, &rawBuf);
    D3D11_UNORDERED_ACCESS_VIEW_DESC rud = {};
    rud.Format = DXGI_FORMAT_R32_TYPELESS; rud.ViewDimension = D3D11_UAV_DIMENSION_BUFFER; rud.Buffer.NumElements = 4;
    rud.Buffer.Flags = D3D11_BUFFER_UAV_FLAG_RAW;
    ID3D11UnorderedAccessView* rawUav; dev->CreateUnorderedAccessView(rawBuf, &rud, &rawUav);
    // the character's own mean shine mask (srm.x where hair is painted): the shader's shine mask is relative to it
    float srmMean = 0.12f;
    {
        std::vector<char> srm = read_file(job.tex[1].c_str());
        double sum = 0;
        size_t cnt = 0;
        for (int y = 0; y < job.th[1]; ++y)
            for (int x = 0; x < job.tw[1]; ++x)
            {
                int ax = x * job.aw / job.tw[1], ay = y * job.ah / job.th[1];
                if (alpha[(size_t)ay * job.aw + ax] < 115) continue;   // painted hair (alpha > 0.45)
                sum += (unsigned char)srm[((size_t)y * job.tw[1] + x) * 4] / 255.0;
                ++cnt;
            }
        if (cnt > 0) srmMean = (float)(sum / cnt);
        printf("shine mask mean over painted hair: %.3f\n", srmMean);
    }
    float L[3] = { job.sun[0], job.sun[1], job.sun[2] };
    float ln = sqrtf(L[0] * L[0] + L[1] * L[1] + L[2] * L[2]);
    struct Cb
    {
        UINT n[4];
        float scr[4], sun[4], sunRgb[4], k0[4], k1[4], k2[4], k3[4], k4[4], k5[4];
    } cbv = {
        { np, (UINT)(cards.tris() + head.tris()), (UINT)seg.size(), 0 },
        { (float)W, (float)H, 1.0f / W, 1.0f / H },
        { L[0] / ln, L[1] / ln, L[2] / ln, 0 },
        { job.sun[3], job.sun[4], job.sun[5], 0.2126f * job.sun[3] + 0.7152f * job.sun[4] + 0.0722f * job.sun[5] },
        { job.k[0], job.k[1], job.k[2], job.k[3] },
        { job.k[4], job.k[5], job.k[6], job.k[7] },
        { job.k[8], job.k[9], job.k[10], job.k[11] },
        { job.k[12], (float)kDomRes, job.k[13], job.k[14] },
        { srmMean, (float)job.debugTerm, 3.0f, 0 },   // head texture mip 3: 8 x 8 texels averaged; the sun from g_sun
        { 0.6f, 0.35f, 0, 0 } };   // the hair's shadow / occlusion on the surface under it (game compose; the lab's)
    D3D11_BUFFER_DESC hcd = { sizeof(Cb), D3D11_USAGE_DEFAULT, D3D11_BIND_CONSTANT_BUFFER, 0, 0, 0 };
    D3D11_SUBRESOURCE_DATA hci = { &cbv, 0, 0 };
    ID3D11Buffer* hairCb; dev->CreateBuffer(&hcd, &hci, &hairCb);

    const wchar_t* hl = L"src\\shaders\\custom\\hair_strands.hlsl";
    ID3D11ComputeShader* csPoints = gpu.shader<ID3D11ComputeShader>(hl, "cs_points", "cs_5_0");
    ID3D11ComputeShader* csBounds = gpu.shader<ID3D11ComputeShader>(hl, "cs_bounds", "cs_5_0");
    ID3D11ComputeShader* csBoundsFinal = gpu.shader<ID3D11ComputeShader>(hl, "cs_bounds_final", "cs_5_0");
    ID3D11VertexShader* vsDom = gpu.shader<ID3D11VertexShader>(hl, "vs_dom", "vs_5_0");
    ID3D11PixelShader* psDomFirst = gpu.shader<ID3D11PixelShader>(hl, "ps_dom_first", "ps_5_0");
    ID3D11PixelShader* psDomAcc = gpu.shader<ID3D11PixelShader>(hl, "ps_dom_acc", "ps_5_0");
    ID3D11VertexShader* vsStrand = gpu.shader<ID3D11VertexShader>(hl, "vs_strand", "vs_5_0");
    ID3D11PixelShader* psStrand = gpu.shader<ID3D11PixelShader>(hl, "ps_strand", "ps_5_0");
    ID3D11ComputeShader* csSkin = gpu.shader<ID3D11ComputeShader>(hl, "cs_skin", "cs_5_0");
    ID3D11VertexShader* vsFull = gpu.shader<ID3D11VertexShader>(hl, "vs_full", "vs_5_0");
    ID3D11PixelShader* psCompose = gpu.shader<ID3D11PixelShader>(hl, "ps_compose", "ps_5_0");
    if (!csPoints || !csBounds || !csBoundsFinal || !vsDom || !psDomFirst || !psDomAcc || !vsStrand || !psStrand || !csSkin ||
        !vsFull || !psCompose)
        return 1;

    // targets
    ID3D11ShaderResourceView *domFirstSrv, *domASrv, *domBSrv, *hairSrv;
    ID3D11Texture2D* domFirst = gpu.tex(kDomRes, kDomRes, DXGI_FORMAT_R32_FLOAT, D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE,
        NULL, 0, DXGI_FORMAT_R32_FLOAT, &domFirstSrv);
    ID3D11Texture2D* domA = gpu.tex(kDomRes, kDomRes, DXGI_FORMAT_R16G16B16A16_FLOAT, D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE,
        NULL, 0, DXGI_FORMAT_R16G16B16A16_FLOAT, &domASrv);
    ID3D11Texture2D* domB = gpu.tex(kDomRes, kDomRes, DXGI_FORMAT_R16G16B16A16_FLOAT, D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE,
        NULL, 0, DXGI_FORMAT_R16G16B16A16_FLOAT, &domBSrv);
    ID3D11Texture2D* hair = gpu.tex(W, H, DXGI_FORMAT_R32G32B32A32_FLOAT, D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE,
        NULL, 0, DXGI_FORMAT_R32G32B32A32_FLOAT, &hairSrv);
    ID3D11ShaderResourceView* skinSrv = NULL;
    ID3D11Texture2D* skin = gpu.tex(W, H, DXGI_FORMAT_R32_FLOAT, D3D11_BIND_UNORDERED_ACCESS | D3D11_BIND_SHADER_RESOURCE, NULL, 0,
        DXGI_FORMAT_R32_FLOAT, &skinSrv);
    ID3D11RenderTargetView *domFirstRtv, *domRtv[2], *hairRtv;
    dev->CreateRenderTargetView(domFirst, NULL, &domFirstRtv);
    dev->CreateRenderTargetView(domA, NULL, &domRtv[0]);
    dev->CreateRenderTargetView(domB, NULL, &domRtv[1]);
    dev->CreateRenderTargetView(hair, NULL, &hairRtv);
    ID3D11UnorderedAccessView* skinUav; dev->CreateUnorderedAccessView(skin, NULL, &skinUav);
    // states
    auto blend = [&](D3D11_BLEND src, D3D11_BLEND dst, D3D11_BLEND_OP op, D3D11_BLEND srcA, D3D11_BLEND dstA, D3D11_BLEND_OP opA, int n) {
        D3D11_BLEND_DESC bl = {};
        bl.IndependentBlendEnable = FALSE;
        for (int i = 0; i < n; ++i)
        {
            D3D11_RENDER_TARGET_BLEND_DESC& r = bl.RenderTarget[i];
            r.BlendEnable = TRUE; r.SrcBlend = src; r.DestBlend = dst; r.BlendOp = op;
            r.SrcBlendAlpha = srcA; r.DestBlendAlpha = dstA; r.BlendOpAlpha = opA; r.RenderTargetWriteMask = 15;
        }
        ID3D11BlendState* s = NULL;
        dev->CreateBlendState(&bl, &s);
        return s;
    };
    ID3D11BlendState* bsMin = blend(D3D11_BLEND_ONE, D3D11_BLEND_ONE, D3D11_BLEND_OP_MIN, D3D11_BLEND_ONE, D3D11_BLEND_ONE, D3D11_BLEND_OP_MIN, 1);
    ID3D11BlendState* bsAdd = blend(D3D11_BLEND_ONE, D3D11_BLEND_ONE, D3D11_BLEND_OP_ADD, D3D11_BLEND_ONE, D3D11_BLEND_ONE, D3D11_BLEND_OP_ADD, 1);
    ID3D11BlendState* bsOver = blend(D3D11_BLEND_ONE, D3D11_BLEND_INV_SRC_ALPHA, D3D11_BLEND_OP_ADD, D3D11_BLEND_ONE,
        D3D11_BLEND_INV_SRC_ALPHA, D3D11_BLEND_OP_ADD, 1);
    D3D11_DEPTH_STENCIL_DESC dd = {};
    ID3D11DepthStencilState* dssOff; dev->CreateDepthStencilState(&dd, &dssOff);
    D3D11_RASTERIZER_DESC rd = {};
    rd.FillMode = D3D11_FILL_SOLID; rd.CullMode = D3D11_CULL_NONE; rd.DepthClipEnable = FALSE;
    ID3D11RasterizerState* rs; dev->CreateRasterizerState(&rd, &rs);
    D3D11_SAMPLER_DESC sd = {};
    sd.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR; sd.AddressU = sd.AddressV = sd.AddressW = D3D11_TEXTURE_ADDRESS_WRAP;
    sd.MaxLOD = D3D11_FLOAT32_MAX;
    ID3D11SamplerState* linear; dev->CreateSamplerState(&sd, &linear);

    ID3D11ShaderResourceView* none[16] = {};
    ID3D11UnorderedAccessView* noUav[2] = { NULL, NULL };
    // two runs: the first warms the driver up (it finishes the shaders at their first use), the second is timed
    for (int run = 0; run < 2; ++run)
    {
        Timer tm;
        tm.begin(dev, ctx);
        // 1. strand points
        ctx->CSSetConstantBuffers(13, 1, &hairCb);
        ID3D11ShaderResourceView* cs1[6] = { NULL, NULL, NULL, strandSrv, soSrv, pointSrv };
        ID3D11UnorderedAccessView* cu1[2] = { viewUav, clipUav };
        ctx->CSSetShaderResources(0, 6, cs1);
        ctx->CSSetUnorderedAccessViews(0, 2, cu1, NULL);
        ctx->CSSetShader(csPoints, NULL, 0);
        ctx->Dispatch((np + 63) / 64, 1, 1);
        ctx->CSSetUnorderedAccessViews(0, 2, noUav, NULL);
        ctx->CSSetShaderResources(0, 16, none);
        tm.mark(dev, ctx, "points");
        // 2. bounds across the sun
        ID3D11UnorderedAccessView* cu2[2] = { rawUav, boundsUav };
        ctx->CSSetShaderResources(0, 1, &viewSrv);
        ctx->CSSetUnorderedAccessViews(0, 2, cu2, NULL);
        ctx->CSSetShader(csBounds, NULL, 0);
        ctx->Dispatch((np / 16 + 64) / 64, 1, 1);
        ctx->CSSetShader(csBoundsFinal, NULL, 0);
        ctx->Dispatch(1, 1, 1);
        ctx->CSSetUnorderedAccessViews(0, 2, noUav, NULL);
        ctx->CSSetShaderResources(0, 16, none);
        tm.mark(dev, ctx, "bounds");
        // 3. deep opacity map
        D3D11_VIEWPORT dvp = { 0, 0, (float)kDomRes, (float)kDomRes, 0, 1 };
        const float far_[4] = { 1e9f, 1e9f, 1e9f, 1e9f }, zero[4] = { 0, 0, 0, 0 };
        ctx->ClearRenderTargetView(domFirstRtv, far_);
        ctx->ClearRenderTargetView(domRtv[0], zero);
        ctx->ClearRenderTargetView(domRtv[1], zero);
        ID3D11ShaderResourceView* vsIn[7] = { viewSrv, segSrv, boundsSrv, strandSrv, soSrv, pointSrv, clipSrv };
        ctx->IASetInputLayout(NULL);
        ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_LINELIST);
        ctx->RSSetState(rs);
        ctx->RSSetViewports(1, &dvp);
        ctx->OMSetDepthStencilState(dssOff, 0);
        ctx->VSSetConstantBuffers(13, 1, &hairCb);
        ctx->PSSetConstantBuffers(13, 1, &hairCb);
        ctx->VSSetShaderResources(0, 7, vsIn);
        ctx->VSSetShader(vsDom, NULL, 0);
        ctx->OMSetRenderTargets(1, &domFirstRtv, NULL);
        ctx->OMSetBlendState(bsMin, NULL, 0xffffffff);
        ctx->PSSetShader(psDomFirst, NULL, 0);
        ctx->Draw((UINT)seg.size() * 2, 0);
        ctx->OMSetRenderTargets(2, domRtv, NULL);
        ctx->PSSetShaderResources(11, 1, &domFirstSrv);
        ctx->OMSetBlendState(bsAdd, NULL, 0xffffffff);
        ctx->PSSetShader(psDomAcc, NULL, 0);
        ctx->Draw((UINT)seg.size() * 2, 0);
        ID3D11RenderTargetView* noRtv[2] = { NULL, NULL };
        ctx->OMSetRenderTargets(2, noRtv, NULL);
        tm.mark(dev, ctx, "deep-opacity");
        // 4. lit strands
        D3D11_VIEWPORT vp = { 0, 0, (float)W, (float)H, 0, 1 };
        ctx->ClearRenderTargetView(hairRtv, zero);
        ctx->RSSetViewports(1, &vp);
        ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        ctx->OMSetRenderTargets(1, &hairRtv, NULL);
        ctx->OMSetBlendState(bsOver, NULL, 0xffffffff);
        ID3D11ShaderResourceView* psIn[16] = { NULL, NULL, boundsSrv, NULL, soSrv, NULL, NULL, texSrv[0], texSrv[1], texSrv[2],
            depthSrv, domFirstSrv, domASrv, domBSrv, ambSrv, ldSrv };
        ctx->PSSetShaderResources(0, 16, psIn);
        ctx->PSSetShaderResources(16, 1, &headSrv);
        ID3D11ShaderResourceView* vsLight[2] = { ambSrv, ldSrv };   // the roots' light (vs_strand)
        ctx->VSSetShaderResources(14, 2, vsLight);
        ctx->PSSetSamplers(0, 1, &linear);
        ctx->VSSetShader(vsStrand, NULL, 0);
        ctx->PSSetShader(psStrand, NULL, 0);
        ctx->Draw((UINT)seg.size() * 6, 0);
        ctx->OMSetRenderTargets(1, noRtv, NULL);
        tm.mark(dev, ctx, "strands");
        // 5. the skin's opacity toward the sun
        ID3D11ShaderResourceView* csIn[16] = { NULL, NULL, boundsSrv, NULL, soSrv, NULL, NULL, NULL, NULL, NULL, depthSrv,
            domFirstSrv, domASrv, domBSrv, NULL, NULL };
        ctx->CSSetShaderResources(0, 16, csIn);
        const float zero4[4] = { 0, 0, 0, 0 };
        ctx->ClearUnorderedAccessViewFloat(skinUav, zero4);   // cs_skin adds up (one character after another)
        ctx->CSSetUnorderedAccessViews(0, 1, &skinUav, NULL);
        ctx->CSSetShader(csSkin, NULL, 0);
        ctx->Dispatch((W + 7) / 8, (H + 7) / 8, 1);
        ctx->CSSetUnorderedAccessViews(0, 1, noUav, NULL);
        tm.mark(dev, ctx, "skin");
        if (run == 1) tm.report(ctx);
    }

    // ---- read back
    auto readback = [&](ID3D11Texture2D* t, UINT bpp, const std::string& path, std::vector<float>* keep) {
        D3D11_TEXTURE2D_DESC td;
        t->GetDesc(&td);
        td.Usage = D3D11_USAGE_STAGING; td.BindFlags = 0; td.CPUAccessFlags = D3D11_CPU_ACCESS_READ; td.MiscFlags = 0;
        ID3D11Texture2D* st = NULL;
        dev->CreateTexture2D(&td, NULL, &st);
        ctx->CopyResource(st, t);
        D3D11_MAPPED_SUBRESOURCE m;
        ctx->Map(st, 0, D3D11_MAP_READ, 0, &m);
        std::vector<float> out((size_t)td.Width * td.Height * bpp / 4);
        for (UINT y = 0; y < td.Height; ++y)
            memcpy(&out[(size_t)y * td.Width * bpp / 4], (const char*)m.pData + (size_t)y * m.RowPitch, td.Width * bpp);
        ctx->Unmap(st, 0);
        write_file(path, out.data(), out.size() * 4);
        if (keep) *keep = out;
    };
    std::vector<float> hairPx, skinPx;
    readback(hair, 16, job.out + "/hair_rgba.f32", &hairPx);
    readback(skin, 4, job.out + "/skin_opacity.f32", &skinPx);
    // the game's compose (ps_compose, as the plugin runs it before Fox's combine): the strands into the frame's diffuse and
    // specular light; tests/hair_strands_gpu_check.py turns albedo x diffuse + specular into screen colour and compares
    if (lsSrv != NULL)
    {
        ID3D11ShaderResourceView* hairRead = NULL;
        dev->CreateShaderResourceView(hair, NULL, &hairRead);
        ID3D11ShaderResourceView* outSrv[2] = { NULL, NULL };
        ID3D11Texture2D* outLd = gpu.tex(W, H, DXGI_FORMAT_R32G32B32A32_FLOAT, D3D11_BIND_RENDER_TARGET, NULL, 0, DXGI_FORMAT_UNKNOWN, NULL);
        ID3D11Texture2D* outLs = gpu.tex(W, H, DXGI_FORMAT_R32G32B32A32_FLOAT, D3D11_BIND_RENDER_TARGET, NULL, 0, DXGI_FORMAT_UNKNOWN, NULL);
        ID3D11RenderTargetView* outRtv[2] = { NULL, NULL };
        dev->CreateRenderTargetView(outLd, NULL, &outRtv[0]);
        dev->CreateRenderTargetView(outLs, NULL, &outRtv[1]);
        ID3D11ShaderResourceView* in[21] = {};
        in[14] = ambSrv;
        in[15] = ldSrv;
        in[18] = lsSrv;
        in[19] = hairRead;
        in[20] = skinSrv;
        ID3D11UnorderedAccessView* noU = NULL;
        ctx->CSSetUnorderedAccessViews(0, 1, &noU, NULL);
        ctx->OMSetRenderTargets(2, outRtv, NULL);
        ctx->PSSetShaderResources(0, 21, in);
        ctx->PSSetConstantBuffers(13, 1, &hairCb);
        D3D11_VIEWPORT cvp = { 0, 0, (float)W, (float)H, 0, 1 };
        ctx->RSSetViewports(1, &cvp);
        ctx->OMSetBlendState(NULL, NULL, 0xffffffff);
        ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        ctx->VSSetShader(vsFull, NULL, 0);
        ctx->PSSetShader(psCompose, NULL, 0);
        ctx->Draw(3, 0);
        ID3D11RenderTargetView* noR[2] = { NULL, NULL };
        ctx->OMSetRenderTargets(2, noR, NULL);
        readback(outLd, 16, job.out + "/compose_ld.f32", NULL);
        readback(outLs, 16, job.out + "/compose_ls.f32", NULL);
        (void)outSrv;
        printf("compose: the frame's light with the strands in written (compose_ld / compose_ls)\n");
    }
    D3D11_BUFFER_DESC bst = { 16, D3D11_USAGE_STAGING, 0, D3D11_CPU_ACCESS_READ, 0, 0 };
    ID3D11Buffer* bStage; dev->CreateBuffer(&bst, NULL, &bStage);
    ID3D11Resource* bRes = NULL;
    boundsSrv->GetResource(&bRes);
    ctx->CopyResource(bStage, bRes);
    D3D11_MAPPED_SUBRESOURCE bm;
    ctx->Map(bStage, 0, D3D11_MAP_READ, 0, &bm);
    const float* bv = (const float*)bm.pData;
    printf("deep opacity window: %.3f x %.3f m from (%.3f, %.3f)\n", bv[2], bv[2], bv[0], bv[1]);
    ctx->Unmap(bStage, 0);
    // cs_points against the CPU reference of the per-frame placement
    std::vector<float> xyz;
    hg_place(cards, g, xyz);
    if (gs.strands() > 0)
    {
        std::vector<float> xyzS;
        hg_place(head, gs, xyzS);
        xyz.insert(xyz.end(), xyzS.begin(), xyzS.end());
    }
    D3D11_BUFFER_DESC vst = { np * 16, D3D11_USAGE_STAGING, 0, D3D11_CPU_ACCESS_READ, D3D11_RESOURCE_MISC_BUFFER_STRUCTURED, 16 };
    ID3D11Buffer* vStage; dev->CreateBuffer(&vst, NULL, &vStage);
    ID3D11Resource* vRes = NULL;
    viewSrv->GetResource(&vRes);
    ctx->CopyResource(vStage, vRes);
    D3D11_MAPPED_SUBRESOURCE vm;
    ctx->Map(vStage, 0, D3D11_MAP_READ, 0, &vm);
    const float* gv = (const float*)vm.pData;
    double worst = 0;
    for (UINT i = 0; i < np; ++i)
        for (int c = 0; c < 3; ++c) worst = std::max(worst, (double)fabsf(gv[i * 4 + c] - xyz[i * 3 + c]));
    ctx->Unmap(vStage, 0);
    printf("strand points: worst distance from the CPU placement %.2e m\n", worst);
    double cov = 0, maxSkin = 0;
    UINT covered = 0, bad = 0;
    for (size_t i = 0; i < hairPx.size(); i += 4)
    {
        for (int c = 0; c < 4; ++c) bad += !(hairPx[i + c] == hairPx[i + c]) || hairPx[i + c] < 0.0f;
        cov += hairPx[i + 3];
        covered += hairPx[i + 3] > 0.02f;
    }
    for (float v : skinPx) maxSkin = v > maxSkin ? v : maxSkin;
    printf("strands: %u px covered (coverage > 0.02), coverage sum %.0f, %u NaN / negative values; skin opacity max %.2f\n",
        covered, cov, bad, maxSkin);
    printf(bad == 0 && covered > 0 ? "hair_strands_emu: ok\n" : "hair_strands_emu: FAILED\n");
    return bad == 0 && covered > 0 ? 0 : 1;
}
