// Offline reference renderer (ADR-0040 R2): brute-force path tracing of a captured frame's diffuse light.
//
// Input: a bundle written by tools/ref_prepare.py into <dir>/ref_in/ (params.txt + raw float32 arrays):
//   tris.bin      N x 9  world-space triangles (G-buffer + sun / lamp shadow casters of the frame)
//   tri_alb.bin   N x 3  albedo used when a ray hits a triangle that is not visible on screen
//   px_pos.bin    H x W x 3  world position of each traced pixel (Fox's depth), px_nrm.bin  H x W x 3 world normal
//   scr_depth.bin SH x SW reversed-Z depth, scr_alb.bin SH x SW x 3 albedo (full res, for hits that are on screen)
//   sky.bin       KH x KW x 3  Fox's live sky irradiance map (g_sphericalMaps at SkyLight_Encode)
// Output (<dir>/ref_out/, float32 H x W x 3 each): sun.bin (direct sun x ray visibility), sky.bin (sky light seen
// directly), bounce.bin (light from hit surfaces, N bounces), lamps.bin, vis.bin (x = sky visibility, y = mean
// hit distance, z = sun visibility).
//
// Units: Fox's light buffer. Sky radiance = Fox's irradiance map deconvolved to order-2 SH by tools/ref_prepare.py
// (sky_sh; integrating it over a clear hemisphere gives the map back); without it, map / pi. Sun and lamp colours are
// Fox's own constants x exposure. Alpha-cut cards (grass, leaves) have a measured opacity per material (tri_op.bin).
// Diffuse only (recorded limits, ADR-0040). REF_DEBUG_PX="x y" compares BVH and brute force for one pixel's sun ray.
//
// Build + run: tests\ref\run_ref.bat <capture name> [spp] [bounces] [seed]

#define _CRT_SECURE_NO_WARNINGS
#include <direct.h>
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <thread>
#include <vector>

struct V3
{
    float x, y, z;
};
static inline V3 operator+(V3 a, V3 b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
static inline V3 operator-(V3 a, V3 b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
static inline V3 operator*(V3 a, float s) { return {a.x * s, a.y * s, a.z * s}; }
static inline V3 mul(V3 a, V3 b) { return {a.x * b.x, a.y * b.y, a.z * b.z}; }
static inline float dot(V3 a, V3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
static inline V3 cross(V3 a, V3 b) { return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x}; }
static inline V3 norm(V3 a)
{
    float l = std::sqrt(dot(a, a));
    return l > 1e-20f ? a * (1.0f / l) : V3{0, 0, 1};
}
static inline float comp(V3 a, int i) { return i == 0 ? a.x : (i == 1 ? a.y : a.z); }

// ---------------- BVH (binned SAH) ----------------
struct Box
{
    V3 lo{1e30f, 1e30f, 1e30f}, hi{-1e30f, -1e30f, -1e30f};
    void add(V3 p)
    {
        lo = {std::min(lo.x, p.x), std::min(lo.y, p.y), std::min(lo.z, p.z)};
        hi = {std::max(hi.x, p.x), std::max(hi.y, p.y), std::max(hi.z, p.z)};
    }
    void add(const Box& b) { add(b.lo), add(b.hi); }
    float area() const
    {
        V3 d = hi - lo;
        return d.x < 0 ? 0.0f : 2.0f * (d.x * d.y + d.y * d.z + d.z * d.x);
    }
};
struct Node
{
    Box box;
    int left = -1, first = 0, count = 0;  // leaf when count > 0; children = left, left + 1
};
struct Tri
{
    V3 a, e1, e2;
};

static std::vector<Tri> g_tri;
static std::vector<V3> g_triAlb;
static std::vector<float> g_triOp;   // opacity: 1 solid, < 1 alpha-cut-out card (rays pass with 1 - opacity)
static thread_local uint64_t t_alphaSeed = 1;
static std::vector<int> g_idx;
static std::vector<Node> g_nodes;

static void build(int ni, int first, int count, const std::vector<Box>& tb, const std::vector<V3>& cen)
{
    Node& n = g_nodes[ni];
    for (int i = first; i < first + count; ++i)
        n.box.add(tb[g_idx[i]]);
    if (count <= 4)
    {
        n.first = first, n.count = count;
        return;
    }
    Box cb;
    for (int i = first; i < first + count; ++i)
        cb.add(cen[g_idx[i]]);
    const int B = 12;
    float best = 1e30f;
    int bestAxis = -1, bestSplit = 0;
    for (int ax = 0; ax < 3; ++ax)
    {
        float lo = comp(cb.lo, ax), hi = comp(cb.hi, ax);
        if (hi - lo < 1e-6f)
            continue;
        Box bins[B];
        int cnt[B] = {};
        float sc = B / (hi - lo);
        for (int i = first; i < first + count; ++i)
        {
            int b = std::min(B - 1, (int)((comp(cen[g_idx[i]], ax) - lo) * sc));
            bins[b].add(tb[g_idx[i]]);
            cnt[b]++;
        }
        float la[B], ra[B];
        int lc[B], rc[B];
        Box acc;
        int c = 0;
        for (int b = 0; b < B; ++b)
        {
            acc.add(bins[b]), c += cnt[b];
            la[b] = acc.area(), lc[b] = c;
        }
        acc = Box();
        c = 0;
        for (int b = B - 1; b >= 0; --b)
        {
            acc.add(bins[b]), c += cnt[b];
            ra[b] = acc.area(), rc[b] = c;
        }
        for (int b = 0; b < B - 1; ++b)
        {
            float cost = la[b] * lc[b] + ra[b + 1] * rc[b + 1];
            if (lc[b] > 0 && rc[b + 1] > 0 && cost < best)
                best = cost, bestAxis = ax, bestSplit = b;
        }
    }
    int mid;
    if (bestAxis < 0)
        mid = first + count / 2;
    else
    {
        float lo = comp(cb.lo, bestAxis), hi = comp(cb.hi, bestAxis);
        float sc = B / (hi - lo);
        auto it = std::partition(g_idx.begin() + first, g_idx.begin() + first + count, [&](int t) {
            return std::min(B - 1, (int)((comp(cen[t], bestAxis) - lo) * sc)) <= bestSplit;
        });
        mid = (int)(it - g_idx.begin());
        if (mid == first || mid == first + count)
            mid = first + count / 2;
    }
    int l = (int)g_nodes.size();
    g_nodes.emplace_back();
    g_nodes.emplace_back();
    g_nodes[ni].left = l;
    build(l, first, mid - first, tb, cen);
    build(l + 1, mid, first + count - mid, tb, cen);
}

static inline bool hitBox(const Box& b, V3 o, V3 inv, float tmax)
{
    float t0 = 0.0f, t1 = tmax;
    float a = (b.lo.x - o.x) * inv.x, c = (b.hi.x - o.x) * inv.x;
    t0 = std::max(t0, std::min(a, c)), t1 = std::min(t1, std::max(a, c));
    a = (b.lo.y - o.y) * inv.y, c = (b.hi.y - o.y) * inv.y;
    t0 = std::max(t0, std::min(a, c)), t1 = std::min(t1, std::max(a, c));
    a = (b.lo.z - o.z) * inv.z, c = (b.hi.z - o.z) * inv.z;
    t0 = std::max(t0, std::min(a, c)), t1 = std::min(t1, std::max(a, c));
    return t0 <= t1;
}

// Closest hit (anyHit = false) or occlusion test. Returns triangle index or -1.
static int trace(V3 o, V3 d, float tmax, float& tOut, bool anyHit, float tmin = 1e-4f)
{
    V3 inv{1.0f / (std::fabs(d.x) > 1e-12f ? d.x : 1e-12f), 1.0f / (std::fabs(d.y) > 1e-12f ? d.y : 1e-12f),
           1.0f / (std::fabs(d.z) > 1e-12f ? d.z : 1e-12f)};
    uint32_t ob[6];
    memcpy(ob, &o, 12), memcpy(ob + 3, &d, 12);
    t_alphaSeed = 1469598103934665603ull;
    for (uint32_t w : ob)
        t_alphaSeed = (t_alphaSeed ^ w) * 1099511628211ull;
    int stack[96];
    int sp = 0, hit = -1;
    float best = tmax;
    stack[sp++] = 0;
    while (sp)
    {
        const Node& n = g_nodes[stack[--sp]];
        if (!hitBox(n.box, o, inv, best))
            continue;
        if (n.count)
        {
            for (int i = n.first; i < n.first + n.count; ++i)
            {
                const Tri& t = g_tri[g_idx[i]];
                V3 p = cross(d, t.e2);
                float det = dot(t.e1, p);
                if (std::fabs(det) < 1e-12f)
                    continue;
                float id = 1.0f / det;
                V3 s = o - t.a;
                float u = dot(s, p) * id;
                if (u < 0.0f || u > 1.0f)
                    continue;
                V3 q = cross(s, t.e1);
                float v = dot(d, q) * id;
                if (v < 0.0f || u + v > 1.0f)
                    continue;
                float tt = dot(t.e2, q) * id;
                if (tt > tmin && tt < best)
                {
                    float op = g_triOp[g_idx[i]];
                    if (op < 1.0f)
                    {
                        // stochastic coverage, fixed per (ray, triangle): the same ray always passes the same card
                        uint64_t h = (t_alphaSeed ^ ((uint64_t)g_idx[i] * 0x9E3779B97F4A7C15ull)) * 0xBF58476D1CE4E5B9ull;
                        h ^= h >> 31;
                        if ((h >> 40) * (1.0f / 16777216.0f) >= op)
                            continue;
                    }
                    best = tt, hit = g_idx[i];
                    if (anyHit)
                    {
                        tOut = best;
                        return hit;
                    }
                }
            }
        }
        else if (sp < 94)
        {
            stack[sp++] = n.left;
            stack[sp++] = n.left + 1;
        }
    }
    tOut = best;
    return hit;
}

// ---------------- scene inputs ----------------
static int W, H, SW, SH, KW, KH;
static std::vector<float> g_pos, g_nrm, g_gnrm, g_depth, g_alb, g_sky;
static float g_projView[16];     // world -> clip (combine's cPSScene rows 0..3)
static float g_invViewRot[9];    // view -> world rotation (rows 8..10 xyz); the sky map is indexed in view space
static float g_skyScale[2];      // cPSObject[9].zw
static float g_skySH[27];        // sky radiance, order-2 SH (9 x rgb), from tools/ref_prepare.py
static bool g_hasSH = false;
static V3 g_sunDir, g_sunCol;
static float g_biasAbs = 0.005f, g_biasRel = 0.0005f;  // ray start offset along the normal: metres + share of distance
struct Lamp
{
    // Fox's own lamp constants (cPSLight, cPSMaterial at the lamp draw), positions relative to the eye, world space
    int family;       // 0 SSLighting2 point, 1 SSLighting2 spot, 2 Lighting_*_NA point, 3 Lighting_*_NA spot
    V3 pos, col;      // col = cPSLight[4].rgb x exposure cPSScene[23].z x diffuse rate cPSLight[8].y
    float att[4];     // cPSLight[6]: x add distance, z NA falloff, w SSLighting2 falloff
    float minDist, maxAtt;  // cPSMaterial[7].x / .w
    V3 dir;           // spot direction (cPSLight[5])
    float cone[3];    // cPSLight[7]: umbra cos, 1 / penumbra range, exponent
};
static std::vector<Lamp> g_lamps;

static bool readRaw(const std::string& p, std::vector<float>& v, size_t n)
{
    FILE* f = fopen(p.c_str(), "rb");
    if (!f)
        return false;
    v.resize(n);
    size_t r = fread(v.data(), sizeof(float), n, f);
    fclose(f);
    return r == n;
}

// what an escaped cosine-sampled ray brings back: pi x sky radiance (SH), or Fox's irradiance map as radiance x pi
static V3 skyE(V3 d)
{
    if (g_hasSH)
    {
        float b[9] = {0.282095f, 0.488603f * d.y, 0.488603f * d.z, 0.488603f * d.x, 1.092548f * d.x * d.y,
                      1.092548f * d.y * d.z, 0.315392f * (3 * d.z * d.z - 1), 1.092548f * d.x * d.z, 0.546274f * (d.x * d.x - d.y * d.y)};
        V3 L{0, 0, 0};
        for (int j = 0; j < 9; ++j)
            L = L + V3{g_skySH[j * 3], g_skySH[j * 3 + 1], g_skySH[j * 3 + 2]} * b[j];
        return V3{std::max(L.x, 0.0f), std::max(L.y, 0.0f), std::max(L.z, 0.0f)} * 3.14159265f;
    }
    // FoxSky (voxel_nf_cs.hlsl): world -> view (transpose of inverse-view rotation), equal-area map, bilinear wrap
    const float* m = g_invViewRot;
    V3 v{m[0] * d.x + m[3] * d.y + m[6] * d.z, m[1] * d.x + m[4] * d.y + m[7] * d.z, m[2] * d.x + m[5] * d.y + m[8] * d.z};
    float r = std::sqrt(std::min(std::max(0.5f * v.z + 0.5f, 0.0f), 1.0f));
    float l = std::sqrt(v.x * v.x + v.y * v.y);
    float dx = l > 1e-6f ? v.x / l : 1.0f, dy = l > 1e-6f ? v.y / l : 0.0f;
    float u = (-dx * r * 0.40625f + 0.5f) * g_skyScale[0], w = (-dy * r * 0.40625f + 0.5f) * g_skyScale[1];
    float fx = u * KW - 0.5f, fy = w * KH - 0.5f;
    int x0 = (int)std::floor(fx), y0 = (int)std::floor(fy);
    float ax = fx - x0, ay = fy - y0;
    V3 out{0, 0, 0};
    for (int j = 0; j < 2; ++j)
        for (int i = 0; i < 2; ++i)
        {
            int xx = ((x0 + i) % KW + KW) % KW, yy = ((y0 + j) % KH + KH) % KH;
            float wgt = (i ? ax : 1 - ax) * (j ? ay : 1 - ay);
            const float* s = &g_sky[(yy * KW + xx) * 3];
            out = out + V3{s[0], s[1], s[2]} * wgt;
        }
    return out;
}

// albedo of a hit: Fox's G-buffer when the hit point is the visible surface at its pixel, else the triangle's
static V3 hitAlbedo(V3 p, int tri)
{
    const float* m = g_projView;
    float cx = m[0] * p.x + m[1] * p.y + m[2] * p.z + m[3];
    float cy = m[4] * p.x + m[5] * p.y + m[6] * p.z + m[7];
    float cz = m[8] * p.x + m[9] * p.y + m[10] * p.z + m[11];
    float cw = m[12] * p.x + m[13] * p.y + m[14] * p.z + m[15];
    if (cw > 1e-3f)
    {
        float nx = cx / cw, ny = cy / cw, nz = cz / cw;
        int px = (int)((nx * 0.5f + 0.5f) * SW), py = (int)((0.5f - ny * 0.5f) * SH);
        if (px >= 0 && px < SW && py >= 0 && py < SH && nz > 0.0f)
        {
            float d = g_depth[py * SW + px];
            if (std::fabs(d - nz) <= d * 0.01f)
            {
                const float* a = &g_alb[(py * SW + px) * 3];
                return {a[0], a[1], a[2]};
            }
        }
    }
    return g_triAlb[tri];
}

struct Rng
{
    uint64_t s;
    float next()
    {
        s = s * 6364136223846793005ull + 1442695040888963407ull;
        uint32_t x = (uint32_t)(((s >> 18u) ^ s) >> 27u);
        uint32_t rot = (uint32_t)(s >> 59u);
        x = (x >> rot) | (x << ((32 - rot) & 31));
        return (x >> 8) * (1.0f / 16777216.0f);
    }
};

static V3 cosDir(V3 n, Rng& r)
{
    float u1 = r.next(), u2 = r.next();
    float rr = std::sqrt(u1), ph = 6.2831853f * u2;
    V3 up = std::fabs(n.y) < 0.95f ? V3{0, 1, 0} : V3{1, 0, 0};
    V3 t = norm(cross(up, n)), b = cross(n, t);
    return norm(t * (rr * std::cos(ph)) + b * (rr * std::sin(ph)) + n * std::sqrt(std::max(0.0f, 1.0f - u1)));
}

static float lampAtten(const Lamp& L, V3 p, V3 n, V3& toL)
{
    V3 d = L.pos - p;
    float len = std::sqrt(dot(d, d));
    toL = d * (1.0f / std::max(len, 1e-4f));
    float ndl = dot(n, toL);
    if (ndl <= 0.0f)
        return 0.0f;
    float a;
    if (L.family == 0)
    {
        // SSLighting2 point (local_light_ps.hlsl, Fox-exact): d = max(minDist, len) + add; 1/d^2 - d^2 x falloff
        float dd = std::max(L.minDist, len) + L.att[0];
        a = std::max(1.0f / (dd * dd) - dd * dd * L.att[3], 0.0f);
    }
    else if (L.family == 1)
    {
        float l2 = len * len;
        a = std::min(std::max(1.0f / l2 - l2 * L.att[3], 0.0f), L.maxAtt > 0.0f ? L.maxAtt : 1e30f);
    }
    else
    {
        // Lighting_*_NA (ADR-0039 spot decode): (1 - (len^2)^8 x falloff) / len^2
        float l2 = std::max(len * len, 1e-4f);
        a = std::max((1.0f - std::pow(l2, 8.0f) * L.att[2]) / l2, 0.0f);
    }
    if (L.family == 1 || L.family == 3)
    {
        float c = dot(L.dir, toL * -1.0f);
        a *= std::pow(std::min(std::max((c - L.cone[0]) * L.cone[1], 0.0f), 1.0f), L.cone[2]);
    }
    return a * ndl;
}

// direct light (sun + lamps) arriving at p with normal n, shadow rays included
static V3 directAt(V3 p, V3 n, float* sunVis = nullptr, V3* lampOut = nullptr, float tmin = 1e-4f)
{
    V3 out{0, 0, 0}, lamps{0, 0, 0};
    float ndl = dot(n, g_sunDir);
    float sv = 0.0f;
    if (ndl > 0.0f)
    {
        float t;
        if (trace(p, g_sunDir, 1e5f, t, true, tmin) < 0)
            sv = 1.0f, out = g_sunCol * ndl;
    }
    for (const Lamp& L : g_lamps)
    {
        V3 toL;
        float a = lampAtten(L, p, n, toL);
        if (a <= 0.0f)
            continue;
        // the shadow ray stops short of the light body, as the game's ray pass does (rt_vis_cs: lamp distance - 0.25 m):
        // stopping only 5 cm short let a lantern's own frame and cap block its light (snapshot 155239: 4 % of Fox's light
        // on the wall next to it), and with it every bounce of that light
        float t, dist = std::sqrt(dot(L.pos - p, L.pos - p));
        if (trace(p, toL, std::max(dist - 0.25f, tmin), t, true, tmin) < 0)
            lamps = lamps + L.col * a;
    }
    if (sunVis)
        *sunVis = sv;
    if (lampOut)
        *lampOut = lamps;
    return out + lamps;
}

int main(int argc, char** argv)
{
    if (argc < 2)
    {
        printf("usage: ref_trace <export dir> [spp 256] [bounces 3] [seed 1]\n");
        return 1;
    }
    std::string dir = argv[1];
    int spp = argc > 2 ? atoi(argv[2]) : 256;
    int bounces = argc > 3 ? atoi(argv[3]) : 3;
    int seed = argc > 4 ? atoi(argv[4]) : 1;
    std::string in = dir + "/ref_in/", out = dir + "/" + (argc > 5 ? argv[5] : "ref_out") + "/";
    _mkdir(out.c_str());
    FILE* pf = fopen((in + "params.txt").c_str(), "r");
    if (!pf)
    {
        printf("no %sparams.txt (run tools/ref_prepare.py)\n", in.c_str());
        return 1;
    }
    int ntri = 0;
    char key[64];
    while (fscanf(pf, "%63s", key) == 1)
    {
        std::string k = key;
        if (k == "ntri") fscanf(pf, "%d", &ntri);
        else if (k == "trace_size") fscanf(pf, "%d %d", &W, &H);
        else if (k == "screen_size") fscanf(pf, "%d %d", &SW, &SH);
        else if (k == "sky_size") fscanf(pf, "%d %d", &KW, &KH);
        else if (k == "sky_scale") fscanf(pf, "%f %f", &g_skyScale[0], &g_skyScale[1]);
        else if (k == "proj_view")
            for (float& f : g_projView) fscanf(pf, "%f", &f);
        else if (k == "inv_view_rot")
            for (float& f : g_invViewRot) fscanf(pf, "%f", &f);
        else if (k == "sun_dir") fscanf(pf, "%f %f %f", &g_sunDir.x, &g_sunDir.y, &g_sunDir.z);
        else if (k == "sun_col") fscanf(pf, "%f %f %f", &g_sunCol.x, &g_sunCol.y, &g_sunCol.z);
        else if (k == "sky_sh")
        {
            for (float& f : g_skySH) fscanf(pf, "%f", &f);
            g_hasSH = true;
        }
        else if (k == "ray_bias") fscanf(pf, "%f %f", &g_biasAbs, &g_biasRel);
        else if (k == "lamp")
        {
            Lamp L;
            fscanf(pf, "%d %f %f %f %f %f %f %f %f %f %f %f %f %f %f %f %f %f %f", &L.family, &L.pos.x, &L.pos.y, &L.pos.z,
                   &L.col.x, &L.col.y, &L.col.z, &L.att[0], &L.att[1], &L.att[2], &L.att[3], &L.minDist, &L.maxAtt,
                   &L.dir.x, &L.dir.y, &L.dir.z, &L.cone[0], &L.cone[1], &L.cone[2]);
            g_lamps.push_back(L);
        }
    }
    fclose(pf);
    g_sunDir = norm(g_sunDir);
    std::vector<float> tris, alb;
    if (!readRaw(in + "tris.bin", tris, (size_t)ntri * 9) || !readRaw(in + "tri_alb.bin", alb, (size_t)ntri * 3) ||
        !readRaw(in + "tri_op.bin", g_triOp, (size_t)ntri) ||
        !readRaw(in + "px_pos.bin", g_pos, (size_t)W * H * 3) || !readRaw(in + "px_nrm.bin", g_nrm, (size_t)W * H * 3) ||
        !readRaw(in + "px_gnrm.bin", g_gnrm, (size_t)W * H * 3) ||
        !readRaw(in + "scr_depth.bin", g_depth, (size_t)SW * SH) || !readRaw(in + "scr_alb.bin", g_alb, (size_t)SW * SH * 3) ||
        !readRaw(in + "sky.bin", g_sky, (size_t)KW * KH * 3))
    {
        printf("missing / short input in %s\n", in.c_str());
        return 1;
    }
    g_tri.resize(ntri);
    g_triAlb.resize(ntri);
    std::vector<Box> tb(ntri);
    std::vector<V3> cen(ntri);
    for (int i = 0; i < ntri; ++i)
    {
        V3 a{tris[i * 9], tris[i * 9 + 1], tris[i * 9 + 2]}, b{tris[i * 9 + 3], tris[i * 9 + 4], tris[i * 9 + 5]},
            c{tris[i * 9 + 6], tris[i * 9 + 7], tris[i * 9 + 8]};
        g_tri[i] = {a, b - a, c - a};
        g_triAlb[i] = {alb[i * 3], alb[i * 3 + 1], alb[i * 3 + 2]};
        tb[i].add(a), tb[i].add(b), tb[i].add(c);
        cen[i] = (a + b + c) * (1.0f / 3.0f);
    }
    g_idx.resize(ntri);
    for (int i = 0; i < ntri; ++i)
        g_idx[i] = i;
    g_nodes.reserve((size_t)ntri * 2 + 8);
    g_nodes.emplace_back();
    build(0, 0, ntri, tb, cen);
    printf("bvh: %d triangles, %zu nodes; %dx%d pixels, %d spp, %d bounces, %zu lamps\n", ntri, g_nodes.size(), W, H,
           spp, bounces, g_lamps.size());

    if (const char* dbg = getenv("REF_DEBUG_PX"))
    {
        int dx = 0, dy = 0;
        sscanf(dbg, "%d %d", &dx, &dy);
        size_t i = (size_t)dy * W + dx;
        V3 p{g_pos[i * 3], g_pos[i * 3 + 1], g_pos[i * 3 + 2]};
        V3 gn = norm(V3{g_gnrm[i * 3], g_gnrm[i * 3 + 1], g_gnrm[i * 3 + 2]});
        V3 o = p + gn * (g_biasAbs + g_biasRel * std::sqrt(dot(p, p)));
        float t1 = 0, t2 = 0;
        int h1 = trace(o, g_sunDir, 1e5f, t1, false), h2 = trace(o, g_sunDir, 1e5f, t2, true);
        int hb = -1;
        float tb = 1e30f;
        for (int k = 0; k < ntri; ++k)
        {
            const Tri& t = g_tri[k];
            V3 pp = cross(g_sunDir, t.e2);
            float det = dot(t.e1, pp);
            if (std::fabs(det) < 1e-12f) continue;
            float id = 1.0f / det;
            V3 sv = o - t.a;
            float u = dot(sv, pp) * id;
            if (u < 0 || u > 1) continue;
            V3 q = cross(sv, t.e1);
            float v = dot(g_sunDir, q) * id;
            if (v < 0 || u + v > 1) continue;
            float tt = dot(t.e2, q) * id;
            if (tt > 1e-4f && tt < tb) tb = tt, hb = k;
        }
        printf("debug px %d %d: o %.4f %.4f %.4f bvh closest %d t %.3f, any %d t %.3f, brute %d t %.3f\n", dx, dy, o.x, o.y, o.z,
               h1, t1, h2, t2, hb, tb);
        return 0;
    }
    std::vector<float> oSun((size_t)W * H * 3), oSky(oSun.size()), oBounce(oSun.size()), oLamp(oSun.size()),
        oVis(oSun.size());
    std::atomic<int> nextRow{0}, doneRows{0};
    auto worker = [&]() {
        for (;;)
        {
            int y = nextRow++;
            if (y >= H)
                break;
            for (int x = 0; x < W; ++x)
            {
                size_t i = (size_t)y * W + x;
                V3 n{g_nrm[i * 3], g_nrm[i * 3 + 1], g_nrm[i * 3 + 2]};
                if (dot(n, n) < 0.5f)
                    continue;  // sky / no surface
                n = norm(n);
                V3 p{g_pos[i * 3], g_pos[i * 3 + 1], g_pos[i * 3 + 2]};
                V3 eye{0, 0, 0};
                float dist = std::sqrt(dot(p, p));  // positions are written relative to the eye
                V3 gn = norm(V3{g_gnrm[i * 3], g_gnrm[i * 3 + 1], g_gnrm[i * 3 + 2]});
                V3 o = p + gn * (g_biasAbs + g_biasRel * dist);  // leave along the real surface, shade with n
                // rays leaving a screen pixel ignore hits nearer than 2 cm + 0.2 % of the distance: thin grass blades and
                // normal-mapped surfaces would otherwise hit themselves; sub-2 cm contact is the screen-space band (ADR-0040)
                float tmin0 = 0.02f + 0.002f * dist;
                (void)eye;
                Rng r{(uint64_t)seed * 0x9E3779B97F4A7C15ull ^ (i * 0xBF58476D1CE4E5B9ull)};
                float sunVis = 0.0f;
                V3 lampsD{0, 0, 0};
                V3 directD = directAt(o, n, &sunVis, &lampsD, tmin0);  // gn only moves the ray start (far depth normals are rough)
                V3 sunD = directD - lampsD;
                V3 sky{0, 0, 0}, bounce{0, 0, 0};
                int escaped = 0;
                double hitDist = 0.0;
                int nHit = 0;
                for (int s = 0; s < spp; ++s)
                {
                    V3 d = cosDir(n, r);
                    if (dot(d, gn) <= 0.0f)
                        d = norm(d - gn * (2.0f * dot(d, gn)));  // mirrored above the real surface
                    V3 ro = o, thr{1, 1, 1};
                    for (int b = 0; b <= bounces; ++b)
                    {
                        float t;
                        int h = trace(ro, d, 1e5f, t, false, b == 0 ? tmin0 : 1e-4f);
                        if (h < 0)
                        {
                            V3 e = mul(thr, skyE(d));
                            if (b == 0)
                                sky = sky + e, escaped++;
                            else
                                bounce = bounce + e;
                            break;
                        }
                        if (b == bounces)
                            break;
                        V3 hp = ro + d * t;
                        if (b == 0)
                            hitDist += t, nHit++;
                        const Tri& tr = g_tri[h];
                        V3 ng = norm(cross(tr.e1, tr.e2));
                        if (dot(ng, d) > 0.0f)
                            ng = ng * -1.0f;
                        thr = mul(thr, hitAlbedo(hp, h));
                        V3 hro = hp + ng * 0.01f;
                        bounce = bounce + mul(thr, directAt(hro, ng));
                        ro = hro;
                        d = cosDir(ng, r);
                        if (std::max(thr.x, std::max(thr.y, thr.z)) < 1e-3f)
                            break;
                    }
                }
                float k = 1.0f / spp;
                oSun[i * 3] = sunD.x, oSun[i * 3 + 1] = sunD.y, oSun[i * 3 + 2] = sunD.z;
                oLamp[i * 3] = lampsD.x, oLamp[i * 3 + 1] = lampsD.y, oLamp[i * 3 + 2] = lampsD.z;
                oSky[i * 3] = sky.x * k, oSky[i * 3 + 1] = sky.y * k, oSky[i * 3 + 2] = sky.z * k;
                oBounce[i * 3] = bounce.x * k, oBounce[i * 3 + 1] = bounce.y * k, oBounce[i * 3 + 2] = bounce.z * k;
                oVis[i * 3] = escaped * k;
                oVis[i * 3 + 1] = nHit ? (float)(hitDist / nHit) : -1.0f;
                oVis[i * 3 + 2] = sunVis;
            }
            int d = ++doneRows;
            if (d % 54 == 0)
            {
                printf("  %d / %d rows\n", d, H);
                fflush(stdout);
            }
        }
    };
    unsigned nt = std::max(1u, std::thread::hardware_concurrency());
    std::vector<std::thread> th;
    for (unsigned t = 0; t < nt; ++t)
        th.emplace_back(worker);
    for (auto& t : th)
        t.join();
    auto save = [&](const char* name, const std::vector<float>& v) {
        FILE* f = fopen((out + name).c_str(), "wb");
        if (f)
            fwrite(v.data(), sizeof(float), v.size(), f), fclose(f);
    };
    save("sun.bin", oSun);
    save("sky.bin", oSky);
    save("bounce.bin", oBounce);
    save("lamps.bin", oLamp);
    save("vis.bin", oVis);
    printf("DONE_REF_TRACE\n");
    return 0;
}
