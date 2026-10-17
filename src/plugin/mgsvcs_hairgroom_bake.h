// MGSV-CS strand hair: the groom bake (side project "Snake's hair", analysis/hair_strands_plan.md phase 1).
// Pure C++ (no D3D): the plugin runs it once on a worker thread from one captured frame of the hair cards; the offline
// check tests/emu/hair_groom_bake_emu.cpp runs the same code on a RenderDoc capture's cards.
//
// The C++ port of tests/hair_groom.py, view-independent (the prototype used the hairless frame for roots and the head;
// in game there is no such frame):
//   1. orientation of the painted strands in the hair texture's alpha (structure tensor)
//   2. card samples where hair is painted, each with the painted direction lifted to 3D through the card's UV frame,
//      root -> tip along the card's binormal
//   3. a sparse 1.5 mm flow grid over those samples, dilated a few cells into the hair volume
//   4. roots on the cards (2 mm inside, toward the head), each bound to its card triangle (index + barycentrics)
//   5. hair type and length per root from the painted strand's own length (texture trace): short = beard / stubble
//   6. growth along the flow (inertia, tousle, stray hairs), inside the volume, never deeper than the root
//   7. locks (strands gather into waving locks and bundles behind a guide strand), resampling to at most
//      kHgMaxPts points per strand
//   8. every point stored relative to its root triangle (tangent / bitangent / normal frame), so the strands follow the
//      cards as they are skinned each frame
// Nothing derived from game files is written to disk: input and output live in memory only.

#pragma once
#include <math.h>
#include <stdint.h>
#include <string.h>
#include <algorithm>
#include <functional>
#include <random>
#include <string>
#include <unordered_map>
#include <vector>

// windows.h (in the plugin's translation unit) defines min / max as macros: off for this file, restored at its end
#pragma push_macro("min")
#pragma push_macro("max")
#undef min
#undef max

static const int kHgMaxPts = 32;
static const int kHgFirstMaxPts = 16;   // the first groom's limit (lockRadius = 0)

struct HgParams
{
    int strands = 60000;
    float cell = 0.0015f;          // flow grid cell (m)
    int dilate = 4;                // cells the hair volume reaches beyond the cards
    float rootDepth = 0.002f;      // roots this far inside the cards (toward the head)
    float beardBelow = 0.015f;     // painted strand shorter than this (m) = beard / stubble type
    float scalpScale = 2.5f;       // scalp hair length = painted length x this (cards cut strands short)
    float scalpMin = 0.03f, scalpMax = 0.15f;
    float beardMin = 0.006f, beardMax = 0.014f;
    float inertia = 0.65f;
    float tousle = 0.22f;
    float flyaway = 0.05f;         // share of scalp strands allowed 4 mm past the outline
    float clumpFrac = 0.02f, clumpAmount = 0.7f;   // the first groom's clumps (shape copied from a guide): lockRadius = 0
    // locks (2026-10-16, human: "the hair lines / geometry don't look right"): scalp strands gather into locks led by a
    // guide strand (roots at least lockRadius apart), follow its path and close in on it toward the tip; strand bundles
    // inside each lock the same way at bundleRadius. Only lock guides wander (tousle) and wave; followers stay close to them.
    float lockRadius = 0.005f;
    float lockFollow = 0.85f, lockConverge = 0.75f;
    float bundleRadius = 0.0015f;
    float bundleFollow = 0.6f, bundleConverge = 0.6f;
    float guideTousle = 0.12f;     // a lock guide's wander (the first groom's tousle made guides leave the volume early,
                                   // and a lock ends with its guide)
    float followTousle = 0.05f;    // a follower's own wander
    float guideOutside = 3.0f;     // mm a lock guide may run past the edge of the hair volume
    // lock guides trace the painted stroke under their root across their own card (the artist's curve and waves: the
    // hairstyle comes from each character's own texture), at a height of their own over the card (the lock's thickness),
    // then grow on along the flow
    int traceGuides = 1;
    // sculpted hair: the "cards" are a head mesh whose texture is painted with hair (alpha = hg_surface_hair_map's mask,
    // strokes = its stroke image): every strand roots on the surface and traces the painted strokes across it at its own
    // height (lockLift), over the game's own hair, which stays drawn under the strands; all of them scalp hair
    int surface = 0;
    float lockLiftMin = -0.001f, lockLiftMax = 0.003f;   // a guide's height over its card once clear of the root (m)
    float waveAmp = 0.0f, waveLen = 0.012f;     // a sine wave per lock (m): amplitude, wavelength. Off: it reads as frizz,
                                                // not as the artist's waves (2026-10-16); kept for comparison
    float waveJitter = 0.8f;       // radians of phase (and +-10 % wavelength) each lock departs from the common wave:
                                   // neighbouring locks wave together (random phases blur into nothing where locks overlap)
    float pointSpacing = 0.002f;   // stored points this far apart (up to kHgMaxPts): enough to keep the waves
    float beardKeep = 0.5f;        // share of beard roots kept (stubble is sparser than scalp hair)
    unsigned seed = 11;
    // hair type per card triangle (exact for one asset while the triangle count matches), else per texture cell, else
    // from the painted strand length (beardBelow); mgsvcs_hairgroom_types.h for Snake. 0 scalp, 1 beard, 2 sideburn
    const unsigned char* triType = nullptr;
    int triTypeCount = 0;
    const unsigned char* uvType = nullptr;
    int uvTypeW = 0, uvTypeH = 0;
};

struct HgCards   // one frame of the hair cards: 3 vertices per triangle, view space (m)
{
    std::vector<float> pos, nrm, bin;   // 9 floats per triangle
    std::vector<float> uv;              // 6 floats per triangle
    int tris() const { return (int)(pos.size() / 9); }
};

struct HgGroom
{
    std::vector<int> tri;          // per strand: root triangle
    std::vector<float> bary;       // per strand: barycentrics b1, b2 of the root on it
    std::vector<int> first, count; // per strand: its points in off
    std::vector<float> off;        // per point: offset in the root triangle's frame (t, b, n), m
    std::vector<float> uv;         // per strand: texture position (hair colour)
    std::vector<uint8_t> type;     // per strand: 0 scalp, 1 beard, 2 sideburn
    std::vector<int> lock;         // per strand: the lock it belongs to (its guide's index; its own when free)
    int strands() const { return (int)tri.size(); }
};

struct HgV3
{
    float x, y, z;
};
static inline HgV3 hg_v(float x, float y, float z) { HgV3 r = { x, y, z }; return r; }
static inline HgV3 operator+(HgV3 a, HgV3 b) { return hg_v(a.x + b.x, a.y + b.y, a.z + b.z); }
static inline HgV3 operator-(HgV3 a, HgV3 b) { return hg_v(a.x - b.x, a.y - b.y, a.z - b.z); }
static inline HgV3 operator*(HgV3 a, float s) { return hg_v(a.x * s, a.y * s, a.z * s); }
static inline float hg_dot(HgV3 a, HgV3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
static inline HgV3 hg_cross(HgV3 a, HgV3 b) { return hg_v(a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x); }
static inline float hg_len(HgV3 a) { return sqrtf(hg_dot(a, a)); }
static inline HgV3 hg_norm(HgV3 a) { float l = hg_len(a); return l > 1e-12f ? a * (1.0f / l) : hg_v(0, 0, 0); }
static inline HgV3 hg_at(const std::vector<float>& a, int t, int k) { const float* p = &a[(size_t)t * 9 + k * 3]; return hg_v(p[0], p[1], p[2]); }

// The root triangle's frame, the same at bake time and every frame (shaders/custom/hair_groom.hlsl HgFrame):
// t along edge 0 -> 1, n = the face normal turned to the cards' own normals, b = n x t.
static inline void hg_frame(const HgCards& c, int t, HgV3* T, HgV3* B, HgV3* N)
{
    HgV3 p0 = hg_at(c.pos, t, 0), p1 = hg_at(c.pos, t, 1), p2 = hg_at(c.pos, t, 2);
    HgV3 n = hg_norm(hg_cross(p1 - p0, p2 - p0));
    HgV3 avg = hg_at(c.nrm, t, 0) + hg_at(c.nrm, t, 1) + hg_at(c.nrm, t, 2);
    if (hg_dot(n, avg) < 0) n = n * -1.0f;
    *T = hg_norm(p1 - p0);
    *N = n;
    *B = hg_cross(n, *T);
}

static void hg_blur(std::vector<float>& img, int w, int h, float sigma)
{
    int r = (int)(3 * sigma + 0.5f);
    std::vector<float> k(2 * r + 1);
    float s = 0;
    for (int i = -r; i <= r; ++i) s += (k[i + r] = expf(-0.5f * (i / sigma) * (i / sigma)));
    for (float& v : k) v /= s;
    std::vector<float> tmp(img.size());
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x)
        {
            float a = 0;
            for (int i = -r; i <= r; ++i) a += k[i + r] * img[(size_t)y * w + std::min(std::max(x + i, 0), w - 1)];
            tmp[(size_t)y * w + x] = a;
        }
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x)
        {
            float a = 0;
            for (int i = -r; i <= r; ++i) a += k[i + r] * tmp[(size_t)std::min(std::max(y + i, 0), h - 1) * w + x];
            img[(size_t)y * w + x] = a;
        }
}

static inline float hg_bilinear(const std::vector<float>& img, int w, int h, float x, float y)
{
    x = std::min(std::max(x, 0.0f), w - 1.001f);
    y = std::min(std::max(y, 0.0f), h - 1.001f);
    int x0 = (int)x, y0 = (int)y;
    float fx = x - x0, fy = y - y0;
    const float* r0 = &img[(size_t)y0 * w + x0];
    const float* r1 = r0 + w;
    return r0[0] * (1 - fx) * (1 - fy) + r0[1] * fx * (1 - fy) + r1[0] * (1 - fx) * fy + r1[1] * fx * fy;
}

// Sculpted hair (hairstyles modelled into the head mesh and painted into its texture, drawn with the skin shader: Ocelot,
// FINDINGS 2026-10-16): where the head texture is painted hair = many fine parallel strokes (coherent high-pass detail), a
// colour away from the skin's, in large connected areas. rgba: w x h x 4 bytes (the head's colour texture). Out: mask (255 =
// hair, the bake's "alpha" for a surface) and the stroke image (high-pass luminance: its structure tensor gives the strands'
// direction).
static float hg_percentile(std::vector<float> v, float q)
{
    if (v.empty()) return 0.0f;
    size_t k = std::min(v.size() - 1, (size_t)(q * (v.size() - 1)));
    std::nth_element(v.begin(), v.begin() + k, v.end());
    return v[k];
}

static void hg_surface_hair_map(const std::vector<uint8_t>& rgba, int w, int h, std::vector<uint8_t>& mask,
    std::vector<float>& strokes)
{
    const size_t n = (size_t)w * h;
    std::vector<float> lum(n), col(n * 3);
    for (size_t i = 0; i < n; ++i)
    {
        float r = rgba[i * 4] / 255.0f, g = rgba[i * 4 + 1] / 255.0f, b = rgba[i * 4 + 2] / 255.0f;
        col[i * 3] = r; col[i * 3 + 1] = g; col[i * 3 + 2] = b;
        lum[i] = 0.2126f * r + 0.7152f * g + 0.0722f * b;
    }
    std::vector<float> low(lum);
    hg_blur(low, w, h, 2.0f);
    strokes.resize(n);
    for (size_t i = 0; i < n; ++i) strokes[i] = lum[i] - low[i];   // fine detail only: strokes, pores (not big edges)
    std::vector<float> j11(n), j22(n), j12(n);
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x)
        {
            float gx = (strokes[(size_t)y * w + std::min(x + 1, w - 1)] - strokes[(size_t)y * w + std::max(x - 1, 0)]) * 0.5f;
            float gy = (strokes[(size_t)std::min(y + 1, h - 1) * w + x] - strokes[(size_t)std::max(y - 1, 0) * w + x]) * 0.5f;
            j11[(size_t)y * w + x] = gx * gx;
            j22[(size_t)y * w + x] = gy * gy;
            j12[(size_t)y * w + x] = gx * gy;
        }
    hg_blur(j11, w, h, 5.0f);
    hg_blur(j22, w, h, 5.0f);
    hg_blur(j12, w, h, 5.0f);
    std::vector<float> coh(n), energy(n);
    for (size_t i = 0; i < n; ++i)
    {
        float tr = j11[i] + j22[i];
        energy[i] = tr;
        coh[i] = sqrtf((j11[i] - j22[i]) * (j11[i] - j22[i]) + 4 * j12[i] * j12[i]) / std::max(tr, 1e-12f);
    }
    const float e90 = std::max(hg_percentile(energy, 0.9f), 1e-12f);
    // the skin's colour: the median of texels with detail that is not stroke-like (pores, wrinkles)
    const float c40 = hg_percentile(coh, 0.4f), e30 = hg_percentile(energy, 0.3f);
    std::vector<float> sr, sg, sb;
    for (size_t i = 0; i < n; ++i)
        if (coh[i] < c40 && energy[i] > e30) { sr.push_back(col[i * 3]); sg.push_back(col[i * 3 + 1]); sb.push_back(col[i * 3 + 2]); }
    const float skin[3] = { hg_percentile(sr, 0.5f), hg_percentile(sg, 0.5f), hg_percentile(sb, 0.5f) };
    std::vector<float> score(n);
    for (size_t i = 0; i < n; ++i)
    {
        float dr = col[i * 3] - skin[0], dg = col[i * 3 + 1] - skin[1], db = col[i * 3 + 2] - skin[2];
        float cdist = std::min(sqrtf(dr * dr + dg * dg + db * db) / 0.12f, 1.0f);
        score[i] = coh[i] * std::min(energy[i] / e90, 1.0f) * cdist;
    }
    hg_blur(score, w, h, 3.0f);
    // quarter resolution: opening (thin outlines go), large connected areas only, closing (small holes fill)
    const int qw = (w + 3) / 4, qh = (h + 3) / 4;
    std::vector<uint8_t> q((size_t)qw * qh, 0);
    for (int y = 0; y < qh; ++y)
        for (int x = 0; x < qw; ++x)
            q[(size_t)y * qw + x] = score[(size_t)std::min(y * 4, h - 1) * w + std::min(x * 4, w - 1)] > 0.18f;
    auto morph = [&](std::vector<uint8_t>& m, int r, bool grow) {
        std::vector<uint8_t> o(m.size());
        for (int y = 0; y < qh; ++y)
            for (int x = 0; x < qw; ++x)
            {
                bool any = false, all = true;
                for (int dy = -r; dy <= r; ++dy)
                    for (int dx = -r; dx <= r; ++dx)
                    {
                        int yy = y + dy, xx = x + dx;
                        bool v = yy >= 0 && xx >= 0 && yy < qh && xx < qw && m[(size_t)yy * qw + xx];
                        any |= v;
                        all &= v;
                    }
                o[(size_t)y * qw + x] = grow ? any : all;
            }
        m.swap(o);
    };
    morph(q, 2, false);
    morph(q, 2, true);
    std::vector<int> lab(q.size(), 0), sizes(1, 0);
    for (size_t s0 = 0; s0 < q.size(); ++s0)
    {
        if (!q[s0] || lab[s0]) continue;
        int id = (int)sizes.size();
        int cnt = 0;
        std::vector<size_t> stack(1, s0);
        lab[s0] = id;
        while (!stack.empty())
        {
            size_t c = stack.back();
            stack.pop_back();
            ++cnt;
            int cy = (int)(c / qw), cx = (int)(c % qw);
            const int off[4][2] = { { 1, 0 }, { -1, 0 }, { 0, 1 }, { 0, -1 } };
            for (const auto& o : off)
            {
                int yy = cy + o[0], xx = cx + o[1];
                if (yy < 0 || xx < 0 || yy >= qh || xx >= qw) continue;
                size_t nb = (size_t)yy * qw + xx;
                if (q[nb] && !lab[nb]) { lab[nb] = id; stack.push_back(nb); }
            }
        }
        sizes.push_back(cnt);
    }
    int largest = 0;
    for (int s : sizes) largest = std::max(largest, s);
    const float keepAbove = std::max(0.004f * (float)q.size(), 0.15f * (float)largest);
    for (size_t i = 0; i < q.size(); ++i) q[i] = lab[i] > 0 && (float)sizes[lab[i]] > keepAbove;
    morph(q, 2, true);
    morph(q, 2, false);
    mask.assign(n, 0);
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) mask[(size_t)y * w + x] = q[(size_t)(y / 4) * qw + x / 4] ? 255 : 0;
}

struct HgCell
{
    float d[3];
    float uv[2];
    int level;
};

static inline int64_t hg_key(int64_t i, int64_t j, int64_t k) { return (i << 42) ^ (j << 21) ^ k; }

// alpha: the hair texture's alpha, w x h bytes (BC3 decoded), or a sculpted head's hair mask (p.surface); strokes: the image
// whose structure gives the strand direction (default: the alpha). Returns false (and why) when the cards are unusable.
static bool hg_bake(const HgCards& c, const std::vector<uint8_t>& alpha8, int w, int h, const HgParams& p, HgGroom& out,
    std::string& why, const std::vector<float>* strokes = nullptr)
{
    const int nt = c.tris();
    if (nt < 8 || (int)alpha8.size() < w * h) { why = "no hair cards or texture"; return false; }
    std::mt19937 rng(p.seed);
    std::uniform_real_distribution<float> U(0.0f, 1.0f);
    std::normal_distribution<float> G(0.0f, 1.0f);

    // 1. orientation field of the painted strands: perpendicular to the dominant alpha gradient
    std::vector<float> alpha(alpha8.size());
    for (size_t i = 0; i < alpha.size(); ++i) alpha[i] = alpha8[i] / 255.0f;
    std::vector<float> sm(strokes != nullptr && strokes->size() == alpha.size() ? *strokes : alpha);
    hg_blur(sm, w, h, strokes != nullptr ? 0.7f : 0.8f);
    std::vector<float> j11((size_t)w * h), j22((size_t)w * h), j12((size_t)w * h);
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x)
        {
            float gx = (sm[(size_t)y * w + std::min(x + 1, w - 1)] - sm[(size_t)y * w + std::max(x - 1, 0)]) * 0.5f;
            float gy = (sm[(size_t)std::min(y + 1, h - 1) * w + x] - sm[(size_t)std::max(y - 1, 0) * w + x]) * 0.5f;
            j11[(size_t)y * w + x] = gx * gx;
            j22[(size_t)y * w + x] = gy * gy;
            j12[(size_t)y * w + x] = gx * gy;
        }
    hg_blur(j11, w, h, 2.0f);
    hg_blur(j22, w, h, 2.0f);
    hg_blur(j12, w, h, 2.0f);
    std::vector<float> odx((size_t)w * h), ody((size_t)w * h);
    for (size_t i = 0; i < odx.size(); ++i)
    {
        float th = 0.5f * atan2f(2 * j12[i], j11[i] - j22[i]) + 1.5707963f;
        odx[i] = cosf(th);
        ody[i] = sinf(th);
    }

    // 2. card samples: area-weighted, where hair is painted; painted direction in 3D through dP/duv
    std::vector<float> J((size_t)nt * 6), area(nt);
    double total = 0;
    for (int t = 0; t < nt; ++t)
    {
        HgV3 p0 = hg_at(c.pos, t, 0), e1 = hg_at(c.pos, t, 1) - p0, e2 = hg_at(c.pos, t, 2) - p0;
        const float* uv = &c.uv[(size_t)t * 6];
        float a = uv[2] - uv[0], b = uv[4] - uv[0], cc = uv[3] - uv[1], d = uv[5] - uv[1];   // [du1 du2; dv1 dv2]
        float det = a * d - b * cc;
        area[t] = 0;
        if (fabsf(det) < 1e-9f) continue;
        float i00 = d / det, i01 = -b / det, i10 = -cc / det, i11 = a / det;   // inverse of [a b; cc d]
        // J = [e1 e2] * inv: column 0 = dP/du, column 1 = dP/dv
        HgV3 du = e1 * i00 + e2 * i10, dv = e1 * i01 + e2 * i11;
        float* Jt = &J[(size_t)t * 6];
        Jt[0] = du.x; Jt[1] = du.y; Jt[2] = du.z; Jt[3] = dv.x; Jt[4] = dv.y; Jt[5] = dv.z;
        area[t] = 0.5f * hg_len(hg_cross(e1, e2));
        total += area[t];
    }
    if (total <= 0) { why = "degenerate hair cards"; return false; }
    // cards: triangles joined by shared corners (the same skinned vertex streams out at the same position)
    std::vector<int> cardOf(nt);
    for (int t = 0; t < nt; ++t) cardOf[t] = t;
    std::function<int(int)> cardRoot = [&](int a) { while (cardOf[a] != a) a = cardOf[a] = cardOf[cardOf[a]]; return a; };
    {
        std::unordered_map<int64_t, int> corner;
        corner.reserve((size_t)nt * 3);
        for (int t = 0; t < nt; ++t)
            for (int k = 0; k < 3; ++k)
            {
                const float* q = &c.pos[(size_t)t * 9 + k * 3];
                int64_t key = hg_key((int64_t)floorf(q[0] / 1e-5f), (int64_t)floorf(q[1] / 1e-5f), (int64_t)floorf(q[2] / 1e-5f));
                std::unordered_map<int64_t, int>::iterator it = corner.find(key);
                if (it == corner.end()) corner.emplace(key, t);
                else { int a = cardRoot(t), b = cardRoot(it->second); if (a != b) cardOf[a] = b; }
            }
    }
    std::unordered_map<int, std::vector<int>> cardTris;
    for (int t = 0; t < nt; ++t) cardTris[cardRoot(t)].push_back(t);
    for (int t = 0; t < nt; ++t) cardOf[t] = cardRoot(t);
    // the triangle of a card under texture position (u, v), and the barycentrics there (the hint first)
    auto findUv = [&](int card, float u, float v, int* tri, float* b1, float* b2) {
        auto test = [&](int t) {
            const float* uv = &c.uv[(size_t)t * 6];
            float a = uv[2] - uv[0], b = uv[4] - uv[0], cc = uv[3] - uv[1], d = uv[5] - uv[1];
            float det = a * d - b * cc;
            if (fabsf(det) < 1e-12f) return false;
            float du = u - uv[0], dv = v - uv[1];
            float x1 = (d * du - b * dv) / det, x2 = (a * dv - cc * du) / det;
            if (x1 < -1e-4f || x2 < -1e-4f || x1 + x2 > 1.0001f) return false;
            *tri = t; *b1 = x1; *b2 = x2;
            return true;
        };
        if (test(*tri)) return true;
        for (int t : cardTris[card]) if (t != *tri && test(t)) return true;
        return false;
    };
    struct Sample { HgV3 p, d, n; float u, v; int t; float b1, b2; };
    std::vector<Sample> samples;
    samples.reserve(500000);
    std::discrete_distribution<int> pickTri(area.begin(), area.end());
    for (int s = 0; s < 500000; ++s)
    {
        int t = pickTri(rng);
        float r1 = sqrtf(U(rng)), r2 = U(rng);
        float b0 = 1 - r1, b1 = r1 * (1 - r2), b2 = r1 * r2;
        const float* uv = &c.uv[(size_t)t * 6];
        float u = uv[0] * b0 + uv[2] * b1 + uv[4] * b2, v = uv[1] * b0 + uv[3] * b1 + uv[5] * b2;
        float a = hg_bilinear(alpha, w, h, u * w, v * h);
        if (a <= 0.3f) continue;
        float dx = hg_bilinear(odx, w, h, u * w, v * h) / w, dy = hg_bilinear(ody, w, h, u * w, v * h) / h;
        const float* Jt = &J[(size_t)t * 6];
        HgV3 d = hg_norm(hg_v(Jt[0] * dx + Jt[3] * dy, Jt[1] * dx + Jt[4] * dy, Jt[2] * dx + Jt[5] * dy));
        HgV3 bn = hg_at(c.bin, t, 0) * b0 + hg_at(c.bin, t, 1) * b1 + hg_at(c.bin, t, 2) * b2;
        if (hg_dot(d, bn) < 0) d = d * -1.0f;   // root -> tip: down the card's binormal
        Sample sm1;
        sm1.p = hg_at(c.pos, t, 0) * b0 + hg_at(c.pos, t, 1) * b1 + hg_at(c.pos, t, 2) * b2;
        sm1.n = hg_norm(hg_at(c.nrm, t, 0) * b0 + hg_at(c.nrm, t, 1) * b1 + hg_at(c.nrm, t, 2) * b2);
        sm1.d = d;
        sm1.u = u;
        sm1.v = v;
        sm1.t = t;
        sm1.b1 = b1;
        sm1.b2 = b2;
        samples.push_back(sm1);
    }
    if (samples.size() < 1000) { why = "almost no painted hair on the cards"; return false; }

    // 3. flow grid, dilated into the hair volume
    HgV3 lo = samples[0].p;
    for (const Sample& s : samples) { lo.x = std::min(lo.x, s.p.x); lo.y = std::min(lo.y, s.p.y); lo.z = std::min(lo.z, s.p.z); }
    lo = lo - hg_v(1, 1, 1) * (p.cell * (p.dilate + 3));
    auto cellOf = [&](HgV3 q, int64_t* i, int64_t* j, int64_t* k) {
        *i = (int64_t)floorf((q.x - lo.x) / p.cell); *j = (int64_t)floorf((q.y - lo.y) / p.cell); *k = (int64_t)floorf((q.z - lo.z) / p.cell);
    };
    std::unordered_map<int64_t, HgCell> grid;
    grid.reserve(1 << 20);
    for (const Sample& s : samples)
    {
        int64_t i, j, k;
        cellOf(s.p, &i, &j, &k);
        HgCell& g = grid[hg_key(i, j, k)];
        if (g.level == 0 && g.d[0] == 0 && g.d[1] == 0 && g.d[2] == 0) { g.uv[0] = s.u; g.uv[1] = s.v; }
        g.d[0] += s.d.x; g.d[1] += s.d.y; g.d[2] += s.d.z;
    }
    // the dilation front keeps each cell's coordinates beside it (keys do not decode back cheaply)
    struct FrontCell { int64_t i, j, k; HgCell c; };
    std::vector<FrontCell> cur;
    {
        std::unordered_map<int64_t, char> seen;
        for (const Sample& s : samples)
        {
            int64_t i, j, k;
            cellOf(s.p, &i, &j, &k);
            int64_t key = hg_key(i, j, k);
            if (seen.emplace(key, (char)1).second) { FrontCell f = { i, j, k, grid[key] }; cur.push_back(f); }
        }
    }
    static const int kOff[6][3] = { { 1, 0, 0 }, { -1, 0, 0 }, { 0, 1, 0 }, { 0, -1, 0 }, { 0, 0, 1 }, { 0, 0, -1 } };
    for (int lev = 1; lev <= p.dilate; ++lev)
    {
        std::unordered_map<int64_t, FrontCell> next;
        for (const FrontCell& f : cur)
            for (int o = 0; o < 6; ++o)
            {
                int64_t i = f.i + kOff[o][0], j = f.j + kOff[o][1], k = f.k + kOff[o][2];
                int64_t key = hg_key(i, j, k);
                if (grid.count(key)) continue;
                std::unordered_map<int64_t, FrontCell>::iterator it = next.find(key);
                if (it == next.end())
                {
                    FrontCell n = { i, j, k, f.c };
                    n.c.level = lev;
                    next.emplace(key, n);
                }
                else
                {
                    for (int q = 0; q < 3; ++q) it->second.c.d[q] += f.c.d[q];
                }
            }
        cur.clear();
        for (auto& kv : next) { grid.emplace(kv.first, kv.second.c); cur.push_back(kv.second); }
    }
    auto query = [&](HgV3 q, HgV3* d, int* level, float* uv) -> bool {
        int64_t i, j, k;
        cellOf(q, &i, &j, &k);
        std::unordered_map<int64_t, HgCell>::const_iterator it = grid.find(hg_key(i, j, k));
        if (it == grid.end()) return false;
        *d = hg_norm(hg_v(it->second.d[0], it->second.d[1], it->second.d[2]));
        if (level) *level = it->second.level;
        if (uv) { uv[0] = it->second.uv[0]; uv[1] = it->second.uv[1]; }
        return true;
    };

    // sculpted hair: roots well inside the painted hair (its edge meets the skin: a root there would carry skin colour)
    std::vector<float> rootOk;
    if (p.surface)
    {
        rootOk = alpha;
        hg_blur(rootOk, w, h, 4.0f);
    }
    // 4-5. roots on the cards, type and length from the painted strand through the root (texture trace both ways)
    std::vector<int> rootSample;
    std::vector<float> roots;   // xyz
    std::vector<float> want;
    std::vector<uint8_t> type;
    std::uniform_int_distribution<int> pickS(0, (int)samples.size() - 1);
    for (int r = 0; r < p.strands * 4 && (int)rootSample.size() < p.strands; ++r)
    {
        const Sample& s = samples[pickS(rng)];
        if (hg_bilinear(alpha, w, h, s.u * w, s.v * h) < 0.45f) continue;
        if (p.surface && hg_bilinear(rootOk, w, h, s.u * w, s.v * h) < 0.95f) continue;
        float px = 0;
        for (int dir = -1; dir <= 1; dir += 2)
        {
            float x = s.u * w, y = s.v * h;
            float pdx = hg_bilinear(odx, w, h, x, y) * dir, pdy = hg_bilinear(ody, w, h, x, y) * dir;
            for (int st = 0; st < 500; ++st)
            {
                float dx = hg_bilinear(odx, w, h, x, y), dy = hg_bilinear(ody, w, h, x, y);
                if (dx * pdx + dy * pdy < 0) { dx = -dx; dy = -dy; }
                x += dx * 0.75f; y += dy * 0.75f; pdx = dx; pdy = dy;
                if (x < 1 || y < 1 || x > w - 2 || y > h - 2 || hg_bilinear(alpha, w, h, x, y) < 0.12f) break;
                px += 0.75f;
            }
        }
        const float* Jt = &J[(size_t)s.t * 6];
        float dx = hg_bilinear(odx, w, h, s.u * w, s.v * h) / w, dy = hg_bilinear(ody, w, h, s.u * w, s.v * h) / h;
        float mPerPx = hg_len(hg_v(Jt[0] * dx + Jt[3] * dy, Jt[1] * dx + Jt[4] * dy, Jt[2] * dx + Jt[5] * dy));
        float painted = px * mPerPx * (0.7f + 0.55f * U(rng));
        int ty = painted < p.beardBelow ? 1 : 0;
        if (p.triType != nullptr && p.triTypeCount == nt)
            ty = p.triType[s.t];
        else if (p.uvType != nullptr && p.uvTypeW > 0)
            ty = p.uvType[std::min((int)(s.v * p.uvTypeH), p.uvTypeH - 1) * p.uvTypeW + std::min((int)(s.u * p.uvTypeW), p.uvTypeW - 1)];
        if (p.surface) ty = 0;   // sculpted hair: scalp
        if (ty != 0 && U(rng) > p.beardKeep) continue;
        bool beard = ty != 0;
        float L = ty == 1 ? p.beardMin + (p.beardMax - p.beardMin) * U(rng)
                : ty == 2 ? p.beardMin + (p.beardMax * 1.8f - p.beardMin) * U(rng)
                          : p.surface ? p.scalpMax   // as far as the painted strokes go (step 6)
                          : std::min(std::max(painted * p.scalpScale, p.scalpMin), p.scalpMax);
        rootSample.push_back((int)(&s - &samples[0]));
        HgV3 fT, fB, fN;
        hg_frame(c, s.t, &fT, &fB, &fN);   // inward along the binding frame's normal: the root depth stays exact
        HgV3 rp = s.p - fN * p.rootDepth;
        roots.push_back(rp.x); roots.push_back(rp.y); roots.push_back(rp.z);
        want.push_back(L);
        type.push_back((uint8_t)ty);
        (void)beard;
    }
    const int n = (int)rootSample.size();

    // 6. growth. With locks (lockRadius > 0) the lock guides and bundle leaders are picked first (from the roots), and only
    // they wander; everyone else grows calmly and is pulled onto them in step 7.
    std::vector<uint8_t> fly(n);
    std::vector<HgV3> rootN(n);
    for (int i = 0; i < n; ++i)
    {
        fly[i] = type[i] == 0 && U(rng) < p.flyaway;
        HgV3 fT, fB;
        hg_frame(c, samples[rootSample[i]].t, &fT, &fB, &rootN[i]);
    }
    const bool locks = p.lockRadius > 0;
    std::vector<int> lockOf(n, -1), bundleOf(n, -1);
    // leaders by dart throwing over the roots (random order): a root leads when no leader of its group with a similar
    // start direction is within the radius; everyone else joins the nearest such leader
    auto pickLeaders = [&](float radius, const std::vector<int>& group, std::vector<int>& leader) {
        std::vector<int> order;
        for (int i = 0; i < n; ++i) if (group[i] >= 0) order.push_back(i);
        std::shuffle(order.begin(), order.end(), rng);
        std::unordered_map<int64_t, std::vector<int>> cells;
        auto key = [&](HgV3 r, int a, int b, int e) {
            return hg_key((int64_t)floorf(r.x / radius) + a, (int64_t)floorf(r.y / radius) + b, (int64_t)floorf(r.z / radius) + e);
        };
        auto rootOf = [&](int i) { return hg_v(roots[i * 3], roots[i * 3 + 1], roots[i * 3 + 2]); };
        auto nearest = [&](int i, float within) {
            HgV3 r = rootOf(i);
            int best = -1;
            float bd = within;
            for (int a = -1; a <= 1; ++a)
                for (int b = -1; b <= 1; ++b)
                    for (int e = -1; e <= 1; ++e)
                    {
                        std::unordered_map<int64_t, std::vector<int>>::const_iterator it = cells.find(key(r, a, b, e));
                        if (it == cells.end()) continue;
                        for (int g : it->second)
                        {
                            float dd = hg_len(rootOf(g) - r);
                            if (group[g] == group[i] && dd < bd && hg_dot(samples[rootSample[g]].d, samples[rootSample[i]].d) > 0.3f)
                            {
                                bd = dd;
                                best = g;
                            }
                        }
                    }
            return best;
        };
        for (int i : order)
            if (nearest(i, radius) < 0) { cells[key(rootOf(i), 0, 0, 0)].push_back(i); leader[i] = i; }
        for (int i : order)
            if (leader[i] < 0) { int g = nearest(i, radius * 1.5f); leader[i] = g >= 0 ? g : i; }
    };
    if (locks)
    {
        std::vector<int> scalp(n, -1);
        for (int i = 0; i < n; ++i) scalp[i] = (type[i] == 0 && !fly[i]) ? 0 : -1;
        pickLeaders(p.lockRadius, scalp, lockOf);
        pickLeaders(p.bundleRadius, lockOf, bundleOf);   // bundles never cross from one lock into another
    }
    std::vector<std::vector<HgV3>> pts(n);
    for (int i = 0; i < n; ++i)
    {
        const Sample& s = samples[rootSample[i]];
        bool beard = type[i] != 0;
        HgV3 fN = rootN[i];
        HgV3 root = hg_v(roots[i * 3], roots[i * 3 + 1], roots[i * 3 + 2]);
        HgV3 pos = root + fN * 0.0005f;
        HgV3 f;
        if (!query(pos, &f, NULL, NULL)) f = s.d;
        if (hg_dot(f, s.d) < 0) f = f * -1.0f;
        HgV3 d = hg_norm(f * (beard ? 0.5f : 0.75f) + s.n * (beard ? 0.9f : 0.45f));
        float inertia = beard ? 0.85f : (fly[i] ? 0.85f : p.inertia);
        float tousle = beard ? 0.0f : p.tousle * (fly[i] ? 2.5f : 1.0f);
        if (locks && !beard && !fly[i])
            tousle = lockOf[i] == i ? p.guideTousle : bundleOf[i] == i ? 0.5f * (p.guideTousle + p.followTousle) : p.followTousle;
        float mayLeave = fly[i] ? 4.0f : (locks && lockOf[i] == i) ? p.guideOutside : 0.0f;
        float curl = beard ? 0.25f : 0.0f;
        HgV3 wander = hg_norm(hg_v(G(rng), G(rng), G(rng)));
        float length = 0, outside = 0;
        std::vector<HgV3>& q = pts[i];
        q.push_back(pos);
        if (p.surface || (locks && p.traceGuides && lockOf[i] == i))
        {
            // the painted stroke under the root, followed across the guide's own card in half-texel steps; the guide
            // rises from the root's depth to its own height over the card within the first 6 mm
            const float lift = p.lockLiftMin + (p.lockLiftMax - p.lockLiftMin) * U(rng);
            int tri = s.t;
            const int card = cardOf[tri];
            float x = s.u * w, y = s.v * h;
            float pdx = hg_bilinear(odx, w, h, x, y), pdy = hg_bilinear(ody, w, h, x, y);
            const float* Jt = &J[(size_t)tri * 6];
            HgV3 d3 = hg_v(Jt[0] * pdx / w + Jt[3] * pdy / h, Jt[1] * pdx / w + Jt[4] * pdy / h, Jt[2] * pdx / w + Jt[5] * pdy / h);
            if (hg_dot(d3, s.d) < 0) { pdx = -pdx; pdy = -pdy; }   // root -> tip, as the sample's direction
            HgV3 prevCard = s.p, last = pos;
            float traced = 0;
            for (int st = 0; st < 4000 && length < want[i]; ++st)
            {
                float dx = hg_bilinear(odx, w, h, x, y), dy = hg_bilinear(ody, w, h, x, y);
                if (dx * pdx + dy * pdy < 0) { dx = -dx; dy = -dy; }
                x += dx * 0.5f;
                y += dy * 0.5f;
                pdx = dx;
                pdy = dy;
                if (x < 1 || y < 1 || x > w - 2 || y > h - 2 || hg_bilinear(alpha, w, h, x, y) < 0.12f) break;
                float b1 = 0, b2 = 0;
                if (!findUv(card, x / w, y / h, &tri, &b1, &b2)) break;   // the stroke runs off the card
                HgV3 p0 = hg_at(c.pos, tri, 0);
                HgV3 pc = p0 + (hg_at(c.pos, tri, 1) - p0) * b1 + (hg_at(c.pos, tri, 2) - p0) * b2;
                traced += hg_len(pc - prevCard);
                prevCard = pc;
                HgV3 cT, cB, cN;
                hg_frame(c, tri, &cT, &cB, &cN);
                HgV3 pt = pc + cN * (-p.rootDepth + (lift + p.rootDepth) * std::min(traced / 0.006f, 1.0f));
                float below = hg_dot(pt - root, fN);
                if (!p.surface && below < -0.001f) pt = pt - fN * (below + 0.001f);   // (a head curves away: no clamp)
                float stepLen = hg_len(pt - last);
                if (stepLen >= 0.001f)
                {
                    d = (pt - last) * (1.0f / stepLen);
                    last = pt;
                    length += stepLen;
                    q.push_back(pt);
                }
            }
            pos = last;   // past the end of the painted stroke: on along the flow
            if (p.surface)
            {
                // sculpted hair ends with its painted strokes; strands end at 55-100 % of that, so the ends thin out
                size_t keep = std::max<size_t>(3, (size_t)((float)q.size() * (0.55f + 0.45f * U(rng))));
                if (q.size() > keep) q.resize(keep);
                continue;
            }
        }
        for (int st = 0; st < 220 && length < want[i]; ++st)
        {
            HgV3 fd;
            bool in = query(pos, &fd, NULL, NULL);
            if (!in) fd = hg_v(0, 0, 0);
            if (hg_dot(fd, d) < 0) fd = fd * -1.0f;
            wander = hg_norm(wander * 0.92f + hg_v(G(rng), G(rng), G(rng)) * 0.08f);
            HgV3 nd = hg_norm(d * inertia + fd * (1 - inertia) + hg_v(G(rng), G(rng), G(rng)) * (curl * 0.35f) +
                wander * tousle);
            HgV3 np = pos + nd * 0.001f;
            float below = hg_dot(np - root, fN);
            if (below < -0.001f) np = np - fN * (below + 0.001f);   // never deeper than the root: stays out of the head
            bool inside = query(np, &fd, NULL, NULL);
            outside = inside ? 0.0f : outside + 1.0f;
            if (!inside && outside > mayLeave) break;
            pos = np;
            d = nd;
            length += 0.001f;
            q.push_back(pos);
        }
    }
    auto keepOut = [&](int i, HgV3 q) {   // never deeper than the strand's root (1 mm slack): stays out of the head
        if (p.surface) return q;          // (on a head the strands follow its curve, and the game's hair is under them)
        HgV3 root = hg_v(roots[i * 3], roots[i * 3 + 1], roots[i * 3 + 2]);
        float below = hg_dot(q - root, rootN[i]);
        return below < -0.001f ? q - rootN[i] * (below + 0.001f) : q;
    };

    if (locks)
    {
        // 6b. each lock guide waves sideways (across its path, along the scalp), roughly in step with the others (common
        // wavelength and phase, a little of its own), fading in over the first centimetre
        const float ph0 = 6.2831853f * U(rng);
        for (int i = 0; i < n; ++i)
        {
            if (lockOf[i] != i || pts[i].size() < 4 || p.waveAmp <= 0) continue;
            std::vector<HgV3>& q = pts[i];
            float amp = p.waveAmp * (0.4f + 0.6f * U(rng));
            float k = 6.2831853f / (p.waveLen * (0.9f + 0.2f * U(rng)));
            float ph = ph0 + p.waveJitter * (U(rng) - 0.5f);
            std::vector<HgV3> o(q);
            float s = 0;
            for (size_t j = 1; j < q.size(); ++j)
            {
                s += hg_len(o[j] - o[j - 1]);
                HgV3 tan = hg_norm(o[std::min(j + 1, o.size() - 1)] - o[j - 1]);
                HgV3 side = hg_norm(hg_cross(tan, rootN[i]));
                float disp = amp * std::min(s / 0.01f, 1.0f) * sinf(k * s + ph);
                q[j] = keepOut(i, o[j] + side * disp);
            }
        }
        // 7. locks, then bundles: a strand follows its leader's path (at the same distance along it) and closes in on it
        // toward the tip; the pull fades in over the first 4 mm so the roots stay where they grow. A strand ends within
        // its leader's length (75-100 %): the lock's tip tapers, and nothing runs on past a leader that stopped early at
        // the edge of the hair volume
        auto pull = [&](const std::vector<int>& leader, float follow, float converge) {
            std::vector<std::vector<HgV3>> orig(pts);
            std::vector<std::vector<float>> acc(n);
            for (int i = 0; i < n; ++i)
            {
                acc[i].assign(orig[i].size(), 0.0f);
                for (size_t k = 1; k < orig[i].size(); ++k) acc[i][k] = acc[i][k - 1] + hg_len(orig[i][k] - orig[i][k - 1]);
            }
            auto along = [&](int g, float s) {
                const std::vector<HgV3>& q = orig[g];
                const std::vector<float>& a = acc[g];
                if (s >= a.back()) return q.back();
                size_t k = (size_t)(std::upper_bound(a.begin(), a.end(), s) - a.begin());
                k = std::max<size_t>(k, 1);
                float f = a[k] > a[k - 1] ? (s - a[k - 1]) / (a[k] - a[k - 1]) : 0.0f;
                return q[k - 1] + (q[k] - q[k - 1]) * f;
            };
            for (int i = 0; i < n; ++i)
            {
                int g = leader[i];
                if (g < 0 || g == i || orig[i].size() < 2 || orig[g].size() < 2) continue;
                float limit = acc[g].back() * (0.75f + 0.25f * U(rng));
                size_t keep = 1;
                while (keep < orig[i].size() && acc[i][keep] <= limit) ++keep;
                if (keep < 3) keep = std::min<size_t>(3, orig[i].size());
                pts[i].resize(keep);
                HgV3 off0 = orig[i][0] - orig[g][0];
                float L = std::max(acc[i][keep - 1], 1e-4f);
                for (size_t k = 1; k < keep; ++k)
                {
                    float s = acc[i][k];
                    float u = s / L;
                    HgV3 target = along(g, s) + off0 * (1.0f - converge * powf(u, 1.2f));
                    float wt = follow * std::min(s / 0.004f, 1.0f);
                    pts[i][k] = keepOut(i, orig[i][k] + (target - orig[i][k]) * wt);
                }
            }
        };
        pull(lockOf, p.lockFollow, p.lockConverge);
        pull(bundleOf, p.bundleFollow, p.bundleConverge);
    }
    else
    {
        // 7. (first groom) clumps: strands pulled toward their nearest guide's shape, more toward the tip
        std::vector<int> guides;
        for (int i = 0; i < n; ++i) if (U(rng) < p.clumpFrac && pts[i].size() >= 4) guides.push_back(i);
        if (!guides.empty() && p.clumpAmount > 0)
        {
            std::unordered_map<int64_t, std::vector<int>> gcell;
            const float gc = 0.01f;
            for (int g : guides)
            {
                HgV3 r = pts[g][0];
                gcell[hg_key((int64_t)floorf(r.x / gc), (int64_t)floorf(r.y / gc), (int64_t)floorf(r.z / gc))].push_back(g);
            }
            std::vector<std::vector<HgV3>> orig(pts);
            for (int i = 0; i < n; ++i)
            {
                if (pts[i].size() < 2) continue;
                HgV3 r = orig[i][0];
                int64_t ci = (int64_t)floorf(r.x / gc), cj = (int64_t)floorf(r.y / gc), ck = (int64_t)floorf(r.z / gc);
                int best = -1;
                float bd = 1e9f;
                for (int a = -1; a <= 1; ++a)
                    for (int b = -1; b <= 1; ++b)
                        for (int e = -1; e <= 1; ++e)
                        {
                            std::unordered_map<int64_t, std::vector<int>>::const_iterator it = gcell.find(hg_key(ci + a, cj + b, ck + e));
                            if (it == gcell.end()) continue;
                            for (int g : it->second)
                            {
                                float dd = hg_len(orig[g][0] - r);
                                if (dd < bd) { bd = dd; best = g; }
                            }
                        }
                if (best < 0 || best == i) continue;
                const std::vector<HgV3>& gq = orig[best];
                size_t m = std::min(gq.size(), orig[i].size());
                for (size_t k = 0; k < m; ++k)
                {
                    float t = (float)k / (float)(orig[i].size() - 1);
                    HgV3 pull = (gq[k] - gq[0]) - (orig[i][k] - orig[i][0]);
                    pts[i][k] = orig[i][k] + pull * (p.clumpAmount * powf(t, 1.5f));
                }
            }
        }
    }

    // 8. resample and store relative to the root triangle
    out = HgGroom();
    for (int i = 0; i < n; ++i)
    {
        const std::vector<HgV3>& q = pts[i];
        if (q.size() < 3) continue;
        const Sample& s = samples[rootSample[i]];
        std::vector<float> acc(q.size(), 0.0f);
        for (size_t k = 1; k < q.size(); ++k) acc[k] = acc[k - 1] + hg_len(q[k] - q[k - 1]);
        int m = locks ? std::min(kHgMaxPts, std::max(2, (int)(acc.back() / p.pointSpacing + 1.5f)))
                      : std::min(kHgFirstMaxPts, std::max(2, (int)q.size()));
        HgV3 T, B, N;
        hg_frame(c, s.t, &T, &B, &N);
        HgV3 p0 = hg_at(c.pos, s.t, 0), p1 = hg_at(c.pos, s.t, 1), p2 = hg_at(c.pos, s.t, 2);
        HgV3 r = p0 + (p1 - p0) * s.b1 + (p2 - p0) * s.b2;
        out.tri.push_back(s.t);
        out.bary.push_back(s.b1);
        out.bary.push_back(s.b2);
        out.first.push_back((int)(out.off.size() / 3));
        out.count.push_back(m);
        out.uv.push_back(s.u);
        out.uv.push_back(s.v);
        out.type.push_back(type[i]);
        out.lock.push_back(lockOf[i] >= 0 ? lockOf[i] : i);
        size_t k = 0;
        for (int j = 0; j < m; ++j)
        {
            float target = acc.back() * j / (m - 1);
            while (k + 1 < q.size() && acc[k + 1] < target) ++k;
            size_t k1 = std::min(k + 1, q.size() - 1);
            float f = acc[k1] > acc[k] ? (target - acc[k]) / (acc[k1] - acc[k]) : 0.0f;
            HgV3 pt = q[k] + (q[k1] - q[k]) * f;
            HgV3 o = pt - r;
            out.off.push_back(hg_dot(o, T));
            out.off.push_back(hg_dot(o, B));
            out.off.push_back(hg_dot(o, N));
        }
    }
    why.clear();
    return out.strands() > 0;
}

// Rebuild one frame's strand points from the cards (CPU reference of shaders/custom/hair_groom.hlsl cs_place).
static void hg_place(const HgCards& c, const HgGroom& g, std::vector<float>& xyz)
{
    xyz.assign(g.off.size(), 0.0f);
    for (int s = 0; s < g.strands(); ++s)
    {
        int t = g.tri[s];
        HgV3 T, B, N;
        hg_frame(c, t, &T, &B, &N);
        HgV3 p0 = hg_at(c.pos, t, 0), p1 = hg_at(c.pos, t, 1), p2 = hg_at(c.pos, t, 2);
        HgV3 r = p0 + (p1 - p0) * g.bary[s * 2] + (p2 - p0) * g.bary[s * 2 + 1];
        for (int j = 0; j < g.count[s]; ++j)
        {
            const float* o = &g.off[(size_t)(g.first[s] + j) * 3];
            HgV3 q = r + T * o[0] + B * o[1] + N * o[2];
            float* d = &xyz[(size_t)(g.first[s] + j) * 3];
            d[0] = q.x; d[1] = q.y; d[2] = q.z;
        }
    }
}

#pragma pop_macro("max")
#pragma pop_macro("min")
