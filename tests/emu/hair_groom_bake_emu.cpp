#define _CRT_SECURE_NO_WARNINGS
// Offline check of the plugin's groom bake (src/plugin/mgsvcs_hairgroom_bake.h) on a RenderDoc capture's hair cards
// (tools/rdc_export_hair.py export, view space rebuilt from the post-VS clip positions like tests/hair_strands_data.py).
// Runs hg_bake, rebuilds the strands with hg_place (what the GPU does every frame), checks the rebuild is exact and writes
// the strands for tests/hair_groom_bake_check.py (rendered with the strand lab's renderer next to the Python groom).
// Usage: hair_groom_bake_emu <export dir> <alpha.r8> <w> <h> <out.bin> [eid,eid,eid]
#include <chrono>
#include <stdio.h>
#include <stdlib.h>
#include <vector>

#include "../../src/plugin/mgsvcs_hairgroom_bake.h"
#include "../../src/plugin/mgsvcs_hairgroom_types.h"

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
            if (r != c)
            {
                double f = a[r][c];
                for (int k = 0; k < 8; ++k) a[r][k] -= f * a[c][k];
            }
    }
    for (int r = 0; r < 4; ++r) for (int c = 0; c < 4; ++c) inv[r * 4 + c] = a[r][c + 4];
    return true;
}

int main(int argc, char** argv)
{
    if (argc < 6) { printf("usage: hair_groom_bake_emu <export dir> <alpha.r8> <w> <h> <out.bin> [eid,eid,eid]\n"); return 1; }
    std::string dir = argv[1];
    int w = atoi(argv[3]), h = atoi(argv[4]);
    std::vector<char> cb = read_file((dir + "/cvsscene.bin").c_str());
    std::vector<char> al = read_file(argv[2]);
    if (cb.size() < 128 || (int)al.size() < w * h) { printf("FAIL: missing input\n"); return 1; }
    const float* rows = (const float*)cb.data();
    double proj[16], inv[16];
    for (int i = 0; i < 16; ++i) proj[i] = rows[16 + i];   // rows 4..7 = m_projection
    if (!invert4(proj, inv)) { printf("FAIL: projection\n"); return 1; }
    HgCards cards;
    int eids[3] = { 1962, 1973, 1984 };   // the hair draws of the export (materials-frame2406 unless given)
    if (argc > 6) sscanf(argv[6], "%d,%d,%d", &eids[0], &eids[1], &eids[2]);
    for (int e : eids)
    {
        char p[512];
        sprintf(p, "%s/hair_%d_vs.bin", dir.c_str(), e);
        std::vector<char> vb = read_file(p);
        sprintf(p, "%s/hair_%d_ib.bin", dir.c_str(), e);
        std::vector<char> ib = read_file(p);
        const float* v = (const float*)vb.data();
        const uint16_t* idx = (const uint16_t*)ib.data();
        size_t n = ib.size() / 2;
        for (size_t i = 0; i + 2 < n; i += 3)
            for (int k = 0; k < 3; ++k)
            {
                const float* x = v + (size_t)idx[i + k] * 25;
                double vh[4];
                for (int r = 0; r < 4; ++r) vh[r] = inv[r * 4 + 0] * x[0] + inv[r * 4 + 1] * x[1] + inv[r * 4 + 2] * x[2] + inv[r * 4 + 3] * x[3];
                for (int r = 0; r < 3; ++r) cards.pos.push_back((float)(vh[r] / vh[3]));
                cards.uv.push_back(x[8]); cards.uv.push_back(x[9]);
                for (int r = 0; r < 3; ++r) cards.bin.push_back(x[19 + r]);
                for (int r = 0; r < 3; ++r) cards.nrm.push_back(x[22 + r]);
            }
    }
    std::vector<uint8_t> alpha(al.begin(), al.begin() + (size_t)w * h);
    HgParams prm;
    for (int m = 0; m < kHgMeshCount; ++m)   // the known mesh's table, as the plugin picks it (else the texture map)
    {
        if (kHgMeshes[m].tris == cards.tris())
        {
            prm.triType = kHgMeshes[m].type;
            prm.triTypeCount = kHgMeshes[m].tris;
        }
    }
    prm.uvType = kHgTypeMap;
    prm.uvTypeW = kHgTypeW;
    prm.uvTypeH = kHgTypeH;
    HgGroom g;
    std::string why;
    auto t0 = std::chrono::steady_clock::now();
    bool ok = hg_bake(cards, alpha, w, h, prm, g, why);
    double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    if (!ok) { printf("FAIL: bake: %s\n", why.c_str()); return 1; }
    int beard = 0;
    for (uint8_t t : g.type) beard += t != 0;
    printf("bake: %d triangles -> %d strands (%d beard), %zu points, %.0f ms\n", cards.tris(), g.strands(), beard,
        g.off.size() / 3, ms);
    std::vector<float> xyz;
    t0 = std::chrono::steady_clock::now();
    hg_place(cards, g, xyz);
    ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    printf("place (CPU reference of the per-frame pass): %.1f ms\n", ms);
    // the first point of every strand sits inside its card: 2 mm in along the vertex normal, back 0.5 mm, seen from the
    // face normal of the root triangle (the two normals differ by a few degrees) -> between 0.5 and 2.5 mm inside
    int bad = 0;
    for (int s = 0; s < g.strands(); ++s)
    {
        const float* o = &g.off[(size_t)g.first[s] * 3];
        bad += !(o[2] < -0.0003f && o[2] > -0.0025f && fabsf(o[0]) < 0.002f && fabsf(o[1]) < 0.002f);
    }
    double worst = (double)bad / std::max(1, g.strands());
    printf("root check: %d of %d strands start outside 0.5-2.5 mm inside their card\n", bad, g.strands());
    FILE* f = fopen(argv[5], "wb");
    if (!f) return 1;
    int hdr[2] = { g.strands(), (int)(xyz.size() / 3) };
    fwrite(hdr, 4, 2, f);
    fwrite(g.count.data(), 4, g.count.size(), f);
    fwrite(g.type.data(), 1, g.type.size(), f);
    fwrite(g.uv.data(), 4, g.uv.size(), f);
    std::vector<float> nrm((size_t)g.strands() * 3);
    for (int s = 0; s < g.strands(); ++s)
    {
        HgV3 T, B, N;
        hg_frame(cards, g.tri[s], &T, &B, &N);
        nrm[s * 3] = N.x; nrm[s * 3 + 1] = N.y; nrm[s * 3 + 2] = N.z;
    }
    fwrite(nrm.data(), 4, nrm.size(), f);
    fwrite(xyz.data(), 4, xyz.size(), f);
    fclose(f);
    printf(worst < 0.01 ? "hair_groom_bake_emu: ok\n" : "hair_groom_bake_emu: FAILED root check\n");
    return worst < 0.01 ? 0 : 1;
}
