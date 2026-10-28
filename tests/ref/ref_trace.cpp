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
// Probe GI prototype (ADR-0064 P0): REF_PROBES=<spacing m> ref_trace.exe <dir> <rays per probe> <passes> <seed> <out folder>
// (probeMode below; score with tools/gi_probe_score.py, stability with tools/gi_probe_stability.py).
// P1 (rays through the game's voxel world): REF_PROBE_VOXEL=1 (sun traced through the voxels) or =2 (sun from the shadow-map
// stand-in), REF_PROBE_VCOV=1 (4 x 4 x 4 occupancy bricks, the default) / 2 (per-axis masks, REF_PROBE_VMASK) / 0 (whole
// cells), REF_PROBE_VOXMASK / REF_PROBE_VOXALB (+ _RGB) for the view test, REF_PROBE_JITTER=1, REF_PROBE_SHIFT=x,y,z (walk);
// diagnosis only: REF_PROBE_DIAG, _NODIRECT, _VSHADE=exact, _VLIGHT=centroid, _VCELL, _VPAD, _BIAS, _LAMPSTOP, _SUNSTART.
// P3 (contact AO ceiling): REF_AO=<r1,r2,...> ref_trace.exe <dir> <rays per pixel> 1 <seed> <out folder> (aoMode below;
// score with tools/gi_probe_ao.py).
// P4-0 / P4-0b (the plan's configuration and the GPU check): REF_PROBE_BRICKLEVELS=2 (bricks on levels 0-1 only),
// REF_PROBE_LAMPMEM=1 (the lamps' light per voxel side), REF_PROBE_SUNMEM=1
// (+ _BIAS, default 0.10; 0.15 used, _LEVELS, _FAR=exact, _PTN), REF_PROBE_EXPORT=<folder> (the world for
// tests/emu/probe_emu.cpp), REF_PROBE_FULL=1 (the CPU's own field: full_*.bin), REF_PROBE_IMPORT=<folder> (score a field).
// Voxel GI v2 (ADR-0068 V0): REF_VOXGI=1 ref_trace.exe <dir> <rays per pixel> <lit passes> <seed> <out folder> (voxGiMode
// below; score with tools/vgi_v0.py).

#define _CRT_SECURE_NO_WARNINGS
#include <direct.h>
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <string>
#include <thread>
#include <unordered_map>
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
static std::string g_inDir;   // <export dir>/ref_in/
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

// ADR-0068 V0 REF_VG_SKY=map: the sky read as the game's voxel GI reads it today (the irradiance map as radiance)
static bool g_skyAsMap = false;

// what an escaped cosine-sampled ray brings back: pi x sky radiance (SH), or Fox's irradiance map as radiance x pi
static V3 skyE(V3 d)
{
    if (g_hasSH && !g_skyAsMap)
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

// ADR-0061 X2 (2026-10-23): REF_LAMP_NOSHADOW=1 skips the lamps' shadow rays (with REF_LAMP=i, one lamp: shadowed /
// unshadowed lamps.bin = that lamp's visibility per pixel)
static bool g_lampNoShadow = false;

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
        if (g_lampNoShadow || trace(p, toL, std::max(dist - 0.25f, tmin), t, true, tmin) < 0)
            lamps = lamps + L.col * a;
    }
    if (sunVis)
        *sunVis = sv;
    if (lampOut)
        *lampOut = lamps;
    return out + lamps;
}

// ---------------- probe GI prototype (2026-10-24, ADR-0064 P0) ----------------
// REF_PROBES=<spacing m>: instead of path tracing every pixel, light the scene the way a probe GI would (DDGI: Majercik et al.
// 2019, irradiance probes with depth moments) and write what each traced pixel would receive, to compare with the path tracer's
// truth (sky + bounce) offline. Exact triangle rays here (the ceiling of the technique: the game version traces our voxel world).
//   1. A grid of probes over the near surfaces (pixels within 25 m, 1-99 % per axis, + 1 m), at most 60000.
//   2. Each probe: <spp> rays on a rotated spherical Fibonacci set. A miss brings Fox's sky radiance, a hit the light leaving
//      the surface it hit: albedo x (direct sun + lamps with shadow rays + last pass's probe light at the hit) / pi.
//   3. Per probe: irradiance on an 8 x 8 octahedral map of normals, and depth moments (mean, mean square of the ray length,
//      cos^30 lobes) on 16 x 16. A probe with more than 25 % of its rays on back faces is inside geometry: off.
//   4. <bounces> passes: pass k reads pass k-1 at its hits, so pass k holds k + 1 bounces.
//   5. A pixel (and a hit, for the next pass): its 8 surrounding probes, trilinear x smooth back-face weight x Chebyshev
//      visibility (DDGI), from a point lifted 0.25 x spacing towards the normal and the eye.
// Output <out>/probe_irr.bin (H x W x 3, same units as sky.bin + bounce.bin), <out>/probe_info.txt.
static const int kPrIrr = 8, kPrDep = 16;
static inline void octEnc(V3 d, float& u, float& v)
{
    float s = std::fabs(d.x) + std::fabs(d.y) + std::fabs(d.z);
    float px = d.x / s, pz = d.z / s;
    if (d.y < 0.0f)
    {
        float tx = (1.0f - std::fabs(pz)) * (px >= 0.0f ? 1.0f : -1.0f), tz = (1.0f - std::fabs(px)) * (pz >= 0.0f ? 1.0f : -1.0f);
        px = tx, pz = tz;
    }
    u = px * 0.5f + 0.5f, v = pz * 0.5f + 0.5f;
}
static inline V3 octDec(float u, float v)
{
    float px = u * 2.0f - 1.0f, pz = v * 2.0f - 1.0f;
    float y = 1.0f - std::fabs(px) - std::fabs(pz);
    if (y < 0.0f)
    {
        float tx = (1.0f - std::fabs(pz)) * (px >= 0.0f ? 1.0f : -1.0f), tz = (1.0f - std::fabs(px)) * (pz >= 0.0f ? 1.0f : -1.0f);
        px = tx, pz = tz;
    }
    return norm(V3{px, y, pz});
}
static float g_probeBias = 0.25f;   // DDGI's self-shadow bias, x spacing (REF_PROBE_BIAS)
struct ProbeField
{
    V3 org;
    float sp = 1.0f;
    int nx = 0, ny = 0, nz = 0;
    std::vector<unsigned char> on;
    std::vector<V3> off;      // relocation (Majercik et al. 2021): each probe moved off its grid point, |component| <= 0.45 sp
    bool strict = false;
    std::vector<float> irr;   // per probe kPrIrr^2 x rgb
    std::vector<float> dep;   // per probe kPrDep^2 x (mean, mean^2)
    int idx(int x, int y, int z) const { return (z * ny + y) * nx + x; }
    V3 irrAt(int p, V3 n) const
    {
        float u, v;
        octEnc(n, u, v);
        float fx = std::min(std::max(u * kPrIrr - 0.5f, 0.0f), kPrIrr - 1.0f), fy = std::min(std::max(v * kPrIrr - 0.5f, 0.0f), kPrIrr - 1.0f);
        int x0 = (int)fx, y0 = (int)fy, x1 = std::min(x0 + 1, kPrIrr - 1), y1 = std::min(y0 + 1, kPrIrr - 1);
        float ax = fx - x0, ay = fy - y0;
        const float* b = &irr[(size_t)p * kPrIrr * kPrIrr * 3];
        auto at = [&](int x, int y) { const float* s = b + (y * kPrIrr + x) * 3; return V3{s[0], s[1], s[2]}; };
        return at(x0, y0) * ((1 - ax) * (1 - ay)) + at(x1, y0) * (ax * (1 - ay)) + at(x0, y1) * ((1 - ax) * ay) + at(x1, y1) * (ax * ay);
    }
    void depAt(int p, V3 d, float& mu, float& mu2) const
    {
        float u, v;
        octEnc(d, u, v);
        int x = std::min((int)(u * kPrDep), kPrDep - 1), y = std::min((int)(v * kPrDep), kPrDep - 1);
        const float* s = &dep[((size_t)p * kPrDep * kPrDep + y * kPrDep + x) * 2];
        mu = s[0], mu2 = s[1];
    }
    // DDGI's per-point blend of the 8 surrounding probes; wsum 0 = no probe reaches the point
    V3 sample(V3 pnt, V3 n, V3 toEye, float* wsumOut = nullptr) const
    {
        V3 pb = pnt + (n * 0.2f + toEye * 0.8f) * (g_probeBias * sp);
        V3 g = (pb - org) * (1.0f / sp);
        int bx = (int)std::floor(g.x), by = (int)std::floor(g.y), bz = (int)std::floor(g.z);
        float ax = g.x - bx, ay = g.y - by, az = g.z - bz;
        V3 sum{0, 0, 0};
        float ws = 0.0f;
        for (int c = 0; c < 8; ++c)
        {
            int ox = c & 1, oy = (c >> 1) & 1, oz = (c >> 2) & 1;
            int x = bx + ox, y = by + oy, z = bz + oz;
            if (x < 0 || y < 0 || z < 0 || x >= nx || y >= ny || z >= nz)
                continue;
            int p = idx(x, y, z);
            if (!on[p])
                continue;
            V3 q = org + V3{(float)x, (float)y, (float)z} * sp + (off.empty() ? V3{0, 0, 0} : off[p]);
            V3 toP = q - pb;
            float dist = std::sqrt(dot(toP, toP));
            V3 dir = dist > 1e-5f ? toP * (1.0f / dist) : n;
            float tri = (ox ? ax : 1 - ax) * (oy ? ay : 1 - ay) * (oz ? az : 1 - az);
            if (strict && dot(dir, n) < 0.0f)
                continue;   // REF_PROBE_STRICT: a probe behind the surface never counts (dark probes under thin floors)
            float wb = (dot(dir, n) + 1.0f) * 0.5f;
            float w = wb * wb + 0.2f;
            float mu, mu2;
            depAt(p, dir * -1.0f, mu, mu2);
            if (dist > mu)
            {
                float var = std::fabs(mu2 - mu * mu), dd = dist - mu;
                float ch = var / (var + dd * dd);
                w *= std::max(0.05f, ch * ch * ch);
            }
            const float crush = 0.2f;
            if (w < crush)
                w *= w * w / (crush * crush);
            w *= tri;
            sum = sum + irrAt(p, n) * w;
            ws += w;
        }
        if (wsumOut)
            *wsumOut = ws;
        return ws > 1e-6f ? sum * (1.0f / ws) : V3{0, 0, 0};
    }
};

// ---------------- ADR-0064 P1: the voxel world the game traces (REF_PROBE_VOXEL=1 / 2) ----------------
// Nested levels like the game's voxel world (voxel_gi.hlsli): cells 0.25 / 0.5 / 1 / 2 / 4 / 8 m, 128 x 64 x 128 each, centred
// on the eye. Built from the snapshot's triangles (points on each triangle every 1/8 cell; REF_PROBE_VOXMASK=<file in ref_in>,
// one byte per triangle, keeps only the marked ones: the "one view" test). Surface data per cell AND per side (six buckets by
// the outward normal's main axis: a wall's sunlit outside and shaded inside never mix), colour from the screen's albedo where
// the point is visible, else the triangle's. Rays march cell by cell (Amanatides-Woo) and move to the next coarser level when
// they leave a level; an occupied cell stops a ray only where its 4 x 4 coverage mask (seen along the ray's main axis) is set
// (without the masks window bars and narrow gaps closed whole cells: room 20261024_103702 placed 13 % instead of 48 %, 1024
// rays). The sun at a hit: REF_PROBE_VOXEL=1 through the voxels, =2 from the triangles (the game's sun shadow map, which
// keeps a gap narrower than a cell open); lamps through the voxels, from the air side of the hit (the point the ray entered
// the hit cell). Alpha cards: a cell whose triangles are all cards lets a ray through with 1 - opacity.
struct VCell
{
    float alb[6][3] = {};
    float nrm[6][3] = {};
    float pos[6][3] = {};   // summed surface points per side: the side's centroid is where its light is computed
    float w[6] = {};
    float op = 0.0f;
    uint64_t sub = 0;       // 4 x 4 x 4 occupancy inside the cell (REF_PROBE_VCOV=1, the default)
    float spt[6][4][3] = {};   // sun memory: up to 4 surface points per side (reservoir)
    float spn[6][4][3] = {};   // ... and their own triangles' outward normals
    int sptN[6] = {};
    unsigned char sunMem[6] = {};   // 0..255 = the side's sun visibility (P4-0)
    float lampMem[6][3] = {};       // P4-0b: the lamps' light reaching the side (REF_PROBE_LAMPMEM)
    uint64_t cov[3] = {};   // K x K coverage of the cell seen along x, y, z (REF_PROBE_VCOV=2; K = REF_PROBE_VMASK)
};
struct VLevel
{
    float cell = 0.25f;
    V3 org;
    int nx = 128, ny = 64, nz = 128;
    std::vector<unsigned char> occ;
    std::unordered_map<uint32_t, VCell> data;
    bool inside(V3 p) const
    {
        V3 g = (p - org) * (1.0f / cell);
        return g.x >= 0 && g.y >= 0 && g.z >= 0 && g.x < nx && g.y < ny && g.z < nz;
    }
    uint32_t id(int x, int y, int z) const { return (uint32_t)((z * ny + y) * nx + x); }
};
static std::vector<VLevel> g_vox;
static float g_lampStopCells = 2.0f;
// inside an occupied cell (REF_PROBE_VCOV): 1 (default) = a 4 x 4 x 4 brick of occupancy bits, marched by the ray (window
// bars, a fence, a gap narrower than a cell stay open: about 6 cm detail at the finest level, and the ray stops where the
// surface is, not on the cell's boundary); 2 = per-axis coverage masks tested where the ray's middle crosses the cell (leaks:
// a ray crossing a wall at > 45 deg from its normal mostly misses the wall's line in the mask); 0 = every occupied cell stops
// every ray (the game's voxel world today)
static int g_vcov = 1;
static int g_vmask = 4;   // REF_PROBE_VMASK: the masks' side, 4 (16 bits per axis) or 8 (64 bits)
static float g_voxSunStart = 0.33f;   // REF_PROBE_SUNSTART: the voxel shadow ray's start, cells out along the normal (bricks)
// REF_PROBE_BRICKLEVELS (default 6 = all): levels at and above this one keep whole-cell occupancy (ADR-0064 P4 plan: bricks on
// levels 0-1 only)
static int g_brickLevels = 6;
// ADR-0068 V0: the short start only where bricks are marched (levels below g_brickLevels); on whole-cell levels a full cell, as
// the game's cones start (a third of a 2-8 m cell left far rays inside their own surface's cells: blocky shade on far cliffs).
// Off in the probe modes (their recorded results used the short start everywhere).
static bool g_startByLevel = false;
static inline float startCells(int L) { return g_vcov == 1 && (!g_startByLevel || L < g_brickLevels) ? g_voxSunStart : 1.0f; }
// ADR-0064 P4-0 sun memory (REF_PROBE_SUNMEM=1, with REF_PROBE_VOXEL=2): each side of a cell on the levels below
// g_sunMemLevels keeps the sun's visibility as the mean of 4 of its own surface points (kept while voxelizing, a deterministic
// reservoir), each read 10 cm out along its normal by an exact ray (the stand-in for 4 shadow-map reads), stored in 8 bits;
// probe-ray hits read it there. Coarser hits: REF_PROBE_SUNMEM_FAR=voxel (default, the plan: the voxel trace) or exact.
static int g_sunMem = 0;
static int g_sunMemLevels = 2;
static int g_sunMemFarExact = 0;
static float g_sunMemBias = 0.10f;   // REF_PROBE_SUNMEM_BIAS (m): the lift of each point toward its normal (2 / 5 cm: rough
                                     // ground shades itself, room 103702 level 0.77; 10 cm = the exact ray's 0.89-0.91)
static int g_sunMemPtN = 1;          // REF_PROBE_SUNMEM_PTN: 1 = each point's own normal, 0 = the side's mean normal
// P4-0b lamp memory (REF_PROBE_LAMPMEM=1, needs the sun memory's points): each side keeps the light of every lamp reaching its
// own 4 surface points (lifted as for the sun; shadows marched through the voxels as the probe hits did, stopping short of the
// lamp's fixture), so a probe-ray hit reads it instead of marching to every lamp. In game: refreshed when a lamp changes.
static int g_lampMem = 0;
// REF_PROBE_VOXALB=<file in ref_in>, one byte per triangle: triangles not marked keep their shape but get a neutral 0.3 grey
// (the sun's shadow-map draws carry no colour: the game knows a surface's colour only once the camera has drawn it)
static std::vector<unsigned char> g_voxAlbMask;
static V3 g_voxAlbFill{0.3f, 0.3f, 0.3f};   // REF_PROBE_VOXALB_RGB=r,g,b: the colour given to unseen surfaces
static inline int faceOf(V3 n)
{
    float ax = std::fabs(n.x), ay = std::fabs(n.y), az = std::fabs(n.z);
    if (ax >= ay && ax >= az)
        return n.x >= 0 ? 0 : 1;
    if (ay >= az)
        return n.y >= 0 ? 2 : 3;
    return n.z >= 0 ? 4 : 5;
}
static void voxelize(const std::vector<unsigned char>& mask, float frontSign)
{
    g_vox.assign(6, VLevel());
    for (int L = 0; L < 6; ++L)
    {
        VLevel& v = g_vox[L];
        // REF_PROBE_VCELL: the finest cell (default 0.25 m, the game's); a test of how much the cell size itself costs
        v.cell = (getenv("REF_PROBE_VCELL") ? (float)atof(getenv("REF_PROBE_VCELL")) : 0.25f) * (float)(1 << L);
        v.org = V3{-v.nx * 0.5f * v.cell, -v.ny * 0.5f * v.cell, -v.nz * 0.5f * v.cell};
        v.occ.assign((size_t)v.nx * v.ny * v.nz, 0);
    }
    size_t samples = 0;
    for (size_t i = 0; i < g_tri.size(); ++i)
    {
        if (!mask.empty() && !mask[i])
            continue;
        const Tri& t = g_tri[i];
        V3 cr = cross(t.e1, t.e2);
        float area2 = std::sqrt(dot(cr, cr));
        if (area2 < 1e-10f)
            continue;
        V3 nf = cr * (-frontSign / area2);   // the front (outward) side
        V3 e3 = t.e2 - t.e1;
        float maxEdge = std::sqrt(std::max(dot(t.e1, t.e1), std::max(dot(t.e2, t.e2), dot(e3, e3))));
        V3 lo{std::min(t.a.x, std::min(t.a.x + t.e1.x, t.a.x + t.e2.x)), std::min(t.a.y, std::min(t.a.y + t.e1.y, t.a.y + t.e2.y)),
              std::min(t.a.z, std::min(t.a.z + t.e1.z, t.a.z + t.e2.z))};
        V3 hi{std::max(t.a.x, std::max(t.a.x + t.e1.x, t.a.x + t.e2.x)), std::max(t.a.y, std::max(t.a.y + t.e1.y, t.a.y + t.e2.y)),
              std::max(t.a.z, std::max(t.a.z + t.e1.z, t.a.z + t.e2.z))};
        int f = faceOf(nf);
        V3 alb = g_triAlb[i];
        float op = g_triOp[i];
        for (int L = 0; L < 6; ++L)
        {
            VLevel& v = g_vox[L];
            V3 vh = v.org + V3{(float)v.nx, (float)v.ny, (float)v.nz} * v.cell;
            if (hi.x < v.org.x || hi.y < v.org.y || hi.z < v.org.z || lo.x > vh.x || lo.y > vh.y || lo.z > vh.z)
                continue;
            // points every half cell (every 1/8 cell with coverage masks: two per mask square)
            int n = std::max(1, std::min(4096, (int)std::ceil(maxEdge / ((g_vcov ? 0.5f / g_vmask : 0.5f) * v.cell))));
            uint32_t lastId = 0xFFFFFFFFu;
            VCell* lc = nullptr;
            for (int a = 0; a <= n; ++a)
                for (int b = 0; a + b <= n; ++b)
                {
                    V3 p = t.a + t.e1 * ((float)a / n) + t.e2 * ((float)b / n);
                    V3 g = (p - v.org) * (1.0f / v.cell);
                    int x = (int)std::floor(g.x), y = (int)std::floor(g.y), z = (int)std::floor(g.z);
                    if (x < 0 || y < 0 || z < 0 || x >= v.nx || y >= v.ny || z >= v.nz)
                        continue;
                    uint32_t id = v.id(x, y, z);
                    if (id != lastId)
                    {
                        v.occ[id] = 1;
                        lc = &v.data[id];
                        lastId = id;
                    }
                    VCell& c = *lc;
                    {
                        int bx = std::min(3, (int)((g.x - x) * 4.0f)), by = std::min(3, (int)((g.y - y) * 4.0f));
                        int bz = std::min(3, (int)((g.z - z) * 4.0f));
                        c.sub |= 1ull << ((bz * 4 + by) * 4 + bx);
                        const int K = g_vmask;
                        int sx = std::min(K - 1, (int)((g.x - x) * K)), sy = std::min(K - 1, (int)((g.y - y) * K));
                        int sz = std::min(K - 1, (int)((g.z - z) * K));
                        c.cov[0] |= 1ull << (sy * K + sz);
                        c.cov[1] |= 1ull << (sx * K + sz);
                        c.cov[2] |= 1ull << (sx * K + sy);
                    }
                    V3 al = !g_voxAlbMask.empty() && !g_voxAlbMask[i] ? g_voxAlbFill
                            : L <= 1 ? hitAlbedo(p, (int)i) : alb;   // the screen's albedo up close (as the game's surface memory)
                    c.alb[f][0] += al.x, c.alb[f][1] += al.y, c.alb[f][2] += al.z;
                    c.nrm[f][0] += nf.x, c.nrm[f][1] += nf.y, c.nrm[f][2] += nf.z;
                    c.pos[f][0] += p.x, c.pos[f][1] += p.y, c.pos[f][2] += p.z;
                    c.w[f] += 1.0f;
                    c.op = std::max(c.op, op);
                    if (g_sunMem && L < g_sunMemLevels)
                    {
                        // reservoir of 4 surface points per side, deterministic (a hash of the triangle and the point)
                        const int seen = (int)c.w[f];
                        int slot = seen <= 4 ? seen - 1 : -1;
                        if (slot < 0)
                        {
                            uint64_t hh = ((uint64_t)i * 0x9E3779B97F4A7C15ull) ^ ((uint64_t)(a * 4099 + b) * 0xBF58476D1CE4E5B9ull);
                            hh ^= hh >> 29;
                            const int r = (int)(hh % (uint64_t)seen);
                            slot = r < 4 ? r : -1;
                        }
                        if (slot >= 0)
                        {
                            c.spt[f][slot][0] = p.x, c.spt[f][slot][1] = p.y, c.spt[f][slot][2] = p.z;
                            c.spn[f][slot][0] = nf.x, c.spn[f][slot][1] = nf.y, c.spn[f][slot][2] = nf.z;
                            c.sptN[f] = std::min(4, std::max(c.sptN[f], slot + 1));
                        }
                    }
                    ++samples;
                }
        }
    }
    size_t cells = 0;
    for (auto& v : g_vox)
        cells += v.data.size();
    printf("voxels: 6 levels (0.25 .. 8 m), %zu occupied cells from %zu surface points\n", cells, samples);
    if (g_sunMem)
    {
        std::vector<VCell*> todo;
        for (int L = 0; L < std::min(g_sunMemLevels, 6); ++L)
            for (auto& kv : g_vox[L].data)
                todo.push_back(&kv.second);
        std::atomic<size_t> nextC{0};
        std::atomic<long long> sides{0}, lit{0};
        auto wk = [&]() {
            for (size_t k; (k = nextC++) < todo.size();)
            {
                VCell& c = *todo[k];
                for (int f = 0; f < 6; ++f)
                {
                    if (c.sptN[f] <= 0)
                        continue;
                    V3 nn{c.nrm[f][0], c.nrm[f][1], c.nrm[f][2]};
                    nn = dot(nn, nn) > 1e-12f ? norm(nn) : V3{0, 1, 0};
                    float v = 0.0f;
                    if (dot(nn, g_sunDir) > 0.0f)
                        for (int q = 0; q < c.sptN[f]; ++q)
                        {
                            // each point lifted along its own normal (REF_PROBE_SUNMEM_PTN=0: the side's mean normal) by the
                            // bias, as a shadow-map lookup's normal offset; a point facing away from the sun is in shade
                            float t;
                            V3 pn{c.spn[f][q][0], c.spn[f][q][1], c.spn[f][q][2]};
                            V3 off = g_sunMemPtN ? pn : nn;
                            if (g_sunMemPtN && dot(pn, g_sunDir) <= 0.0f)
                                continue;
                            V3 o = V3{c.spt[f][q][0], c.spt[f][q][1], c.spt[f][q][2]} + off * g_sunMemBias;
                            v += trace(o, g_sunDir, 1e5f, t, true, 1e-4f) < 0 ? 1.0f : 0.0f;
                        }
                    v /= (float)c.sptN[f];
                    c.sunMem[f] = (unsigned char)std::lround(std::min(std::max(v, 0.0f), 1.0f) * 255.0f);
                    ++sides;
                    lit += c.sunMem[f] > 0;
                }
            }
        };
        unsigned nt = std::max(1u, std::thread::hardware_concurrency());
        std::vector<std::thread> th;
        for (unsigned k = 0; k < nt; ++k)
            th.emplace_back(wk);
        for (auto& k : th)
            k.join();
        printf("sun memory: %lld sides on levels 0-%d, %lld with sun\n", (long long)sides, g_sunMemLevels - 1, (long long)lit);
    }
}
struct VHit
{
    V3 p;          // entry point (on the cell boundary)
    float t;
    int L;
    uint32_t id;
    int face;      // bucket of the side the ray sees
    bool back;     // that side has no surface while the opposite one has: the ray came through the back of a surface
};
// march from o along d; skip = do not stop in the cell the ray starts in (a point on / in a surface)
static bool vtrace(V3 o, V3 d, float tmax, VHit& h, uint64_t seed, bool skipStart = true)
{
    float t = 0.0f;
    int L = 0;
    while (L < 6 && !g_vox[L].inside(o))
        ++L;
    bool first = true;
    while (L < 6)
    {
        const VLevel& v = g_vox[L];
        V3 p = o + d * t;
        V3 g = (p - v.org) * (1.0f / v.cell);
        int x = std::min(std::max((int)std::floor(g.x), 0), v.nx - 1), y = std::min(std::max((int)std::floor(g.y), 0), v.ny - 1);
        int z = std::min(std::max((int)std::floor(g.z), 0), v.nz - 1);
        int sx = d.x >= 0 ? 1 : -1, sy = d.y >= 0 ? 1 : -1, sz = d.z >= 0 ? 1 : -1;
        auto nextT = [&](float gc, int c, int s, float dc) {
            if (std::fabs(dc) < 1e-9f)
                return 1e30f;
            float b = (float)(c + (s > 0 ? 1 : 0));
            return t + (b - gc) * v.cell / dc;
        };
        float tx = nextT(g.x, x, sx, d.x), ty = nextT(g.y, y, sy, d.y), tz = nextT(g.z, z, sz, d.z);
        float dtx = std::fabs(d.x) > 1e-9f ? v.cell / std::fabs(d.x) : 1e30f, dty = std::fabs(d.y) > 1e-9f ? v.cell / std::fabs(d.y) : 1e30f;
        float dtz = std::fabs(d.z) > 1e-9f ? v.cell / std::fabs(d.z) : 1e30f;
        int lastAxis = -1;
        for (;;)
        {
            uint32_t id = v.id(x, y, z);
            if (v.occ[id] && !(first && skipStart && lastAxis < 0))
            {
                auto it = v.data.find(id);
                bool pass = false;
                float hitT = t;
                int hitAxis = lastAxis;
                if (g_vcov == 1 && L < g_brickLevels && it != v.data.end())
                {
                    // march the cell's 4 x 4 x 4 brick from where the ray entered to where it leaves
                    const uint64_t sb = it->second.sub;
                    float sc = 0.25f * v.cell, texit = std::min(tx, std::min(ty, tz));
                    V3 co = v.org + V3{(float)x, (float)y, (float)z} * v.cell;
                    V3 s = (o + d * t - co) * (1.0f / sc);
                    int ix = std::min(3, std::max(0, (int)std::floor(s.x))), iy = std::min(3, std::max(0, (int)std::floor(s.y)));
                    int iz = std::min(3, std::max(0, (int)std::floor(s.z)));
                    auto nb = [&](float sc0, int c, int st, float dc) {
                        if (std::fabs(dc) < 1e-9f)
                            return 1e30f;
                        return t + ((float)(c + (st > 0 ? 1 : 0)) - sc0) * sc / dc;
                    };
                    float ux = nb(s.x, ix, sx, d.x), uy = nb(s.y, iy, sy, d.y), uz = nb(s.z, iz, sz, d.z);
                    float dux = std::fabs(d.x) > 1e-9f ? sc / std::fabs(d.x) : 1e30f, duy = std::fabs(d.y) > 1e-9f ? sc / std::fabs(d.y) : 1e30f;
                    float duz = std::fabs(d.z) > 1e-9f ? sc / std::fabs(d.z) : 1e30f;
                    float tc = t;
                    int ax = lastAxis;
                    pass = true;
                    for (int k = 0; k < 16; ++k)
                    {
                        if (sb & (1ull << ((iz * 4 + iy) * 4 + ix)))
                        {
                            pass = false, hitT = tc, hitAxis = ax;
                            break;
                        }
                        if (ux < uy && ux < uz)
                            tc = ux, ux += dux, ix += sx, ax = 0;
                        else if (uy < uz)
                            tc = uy, uy += duy, iy += sy, ax = 1;
                        else
                            tc = uz, uz += duz, iz += sz, ax = 2;
                        if (ix < 0 || ix > 3 || iy < 0 || iy > 3 || iz < 0 || iz > 3 || tc > texit + 1e-6f)
                            break;
                    }
                }
                else if (g_vcov == 2 && it != v.data.end())
                {
                    // the ray's middle in this cell, on the 4 x 4 mask seen along its main axis
                    float tm = 0.5f * (t + std::min(tx, std::min(ty, tz)));
                    V3 gm = (o + d * tm - v.org) * (1.0f / v.cell);
                    const int K = g_vmask;
                    int mx = std::min(K - 1, std::max(0, (int)((gm.x - x) * K))), my = std::min(K - 1, std::max(0, (int)((gm.y - y) * K)));
                    int mz = std::min(K - 1, std::max(0, (int)((gm.z - z) * K)));
                    float ax = std::fabs(d.x), ay = std::fabs(d.y), az = std::fabs(d.z);
                    int bit = ax >= ay && ax >= az ? (0 << 8) | (my * K + mz) : ay >= az ? (1 << 8) | (mx * K + mz) : (2 << 8) | (mx * K + my);
                    pass = !(it->second.cov[bit >> 8] & (1ull << (bit & 255)));
                }
                if (!pass && it != v.data.end() && it->second.op < 0.99f)
                {
                    uint64_t hh = (seed ^ ((uint64_t)id * 0x9E3779B97F4A7C15ull) ^ ((uint64_t)L << 56)) * 0xBF58476D1CE4E5B9ull;
                    hh ^= hh >> 31;
                    pass = (hh >> 40) * (1.0f / 16777216.0f) >= it->second.op;
                }
                if (!pass)
                {
                    h.t = hitT;
                    h.p = o + d * hitT;
                    h.L = L;
                    h.id = id;
                    // the side facing the ray: the entry face's outward normal is -d along the axis crossed
                    int f = hitAxis == 0 ? (sx > 0 ? 1 : 0) : hitAxis == 1 ? (sy > 0 ? 3 : 2) : hitAxis == 2 ? (sz > 0 ? 5 : 4) : faceOf(d * -1.0f);
                    h.face = f;
                    h.back = false;
                    if (it != v.data.end())
                    {
                        const VCell& c = it->second;
                        if (c.w[f] <= 0.0f)
                        {
                            // no surface on that side: the best side facing the ray, else the ray hit a back
                            int best = -1;
                            float bw = 0.0f;
                            for (int k = 0; k < 6; ++k)
                            {
                                if (c.w[k] <= 0.0f)
                                    continue;
                                V3 nk{c.nrm[k][0], c.nrm[k][1], c.nrm[k][2]};
                                if (dot(nk, d) < 0.0f && c.w[k] > bw)
                                    bw = c.w[k], best = k;
                            }
                            if (best >= 0)
                                h.face = best;
                            else
                            {
                                // the heaviest side; a back only when it clearly faces away (a ray grazing into a floor
                                // cell from its side is not behind the floor)
                                for (int k = 0; k < 6; ++k)
                                    if (c.w[k] > bw)
                                        bw = c.w[k], h.face = k;
                                V3 nk{c.nrm[h.face][0], c.nrm[h.face][1], c.nrm[h.face][2]};
                                h.back = dot(nk, d) > 0.5f * std::sqrt(std::max(dot(nk, nk), 1e-12f));
                            }
                        }
                    }
                    return true;
                }
            }
            first = false;
            if (tx < ty && tx < tz)
            {
                t = tx, tx += dtx, x += sx, lastAxis = 0;
                if (x < 0 || x >= v.nx)
                    break;
            }
            else if (ty < tz)
            {
                t = ty, ty += dty, y += sy, lastAxis = 1;
                if (y < 0 || y >= v.ny)
                    break;
            }
            else
            {
                t = tz, tz += dtz, z += sz, lastAxis = 2;
                if (z < 0 || z >= v.nz)
                    break;
            }
            if (t > tmax)
                return false;
        }
        ++L;   // left this level: on in the next coarser one from the exit point
        first = false;
    }
    return false;
}
static void vcellSurface(const VHit& h, V3& alb, V3& n, V3* pos = nullptr)
{
    const VCell& c = g_vox[h.L].data.at(h.id);
    float w = std::max(c.w[h.face], 1e-6f);
    alb = V3{c.alb[h.face][0], c.alb[h.face][1], c.alb[h.face][2]} * (1.0f / w);
    if (pos)
        *pos = V3{c.pos[h.face][0], c.pos[h.face][1], c.pos[h.face][2]} * (1.0f / w);
    V3 nn{c.nrm[h.face][0], c.nrm[h.face][1], c.nrm[h.face][2]};
    n = dot(nn, nn) > 1e-12f ? norm(nn) : V3{0, 1, 0};
}
// sun + lamps at a voxel hit, shadows marched through the voxels from the air side; sunMap: the sun's visibility from the
// triangles instead (the stand-in for the game's sun shadow map, which keeps a gap narrower than a voxel open)
static V3 directVoxel(V3 p, V3 n, uint64_t seed, bool sunMap, const VHit* hv = nullptr)
{
    V3 out{0, 0, 0};
    VHit h;
    float ts;
    bool sunDone = false;
    if (g_sunMem && sunMap && hv)
    {
        // P4-0: the side's sun memory on the levels that have it; beyond, the voxel trace (the plan) or the exact ray
        if (hv->L < g_sunMemLevels)
        {
            const VCell& c = g_vox[hv->L].data.at(hv->id);
            if (dot(n, g_sunDir) > 0.0f)
                out = g_sunCol * (dot(n, g_sunDir) * c.sunMem[hv->face] * (1.0f / 255.0f));
            sunDone = true;
        }
        else if (!g_sunMemFarExact)
            sunMap = false;   // the voxel trace below
    }
    if (!sunDone && sunMap && dot(n, g_sunDir) > 0.0f && trace(p, g_sunDir, 1e5f, ts, true, 1e-4f) < 0)
        out = g_sunCol * dot(n, g_sunDir);
    // one cell out along the normal first, so a wall's own neighbouring cells do not shadow it at grazing sun
    int lv = 0;
    while (lv < 5 && !g_vox[lv].inside(p))
        ++lv;
    // with bricks a third of a cell (just over one brick step) is enough and keeps the start on this side of a nearby edge
    p = p + n * startCells(lv) * g_vox[lv].cell;
    float ndl = dot(n, g_sunDir);
    if (!sunDone && !sunMap && ndl > 0.0f && !vtrace(p, g_sunDir, 1e4f, h, seed ^ 0x51ull, g_vcov != 1))
        out = g_sunCol * ndl;
    if (g_lampMem && hv && hv->L < g_sunMemLevels)
    {
        // P4-0b: the side's lamp memory instead of a march to every lamp
        const VCell& c = g_vox[hv->L].data.at(hv->id);
        return out + V3{c.lampMem[hv->face][0], c.lampMem[hv->face][1], c.lampMem[hv->face][2]};
    }
    for (const Lamp& L : g_lamps)
    {
        V3 toL;
        float a = lampAtten(L, p, n, toL);
        if (a <= 0.0f)
            continue;
        float dist = std::sqrt(dot(L.pos - p, L.pos - p));
        // the shadow ray stops short of the light body by REF_PROBE_LAMPSTOP cells of the lamp's level (default 2, at least
        // 0.25 m as the triangle path): the lamp's own fixture fills the cells around its bulb
        int ll = 0;
        while (ll < 5 && !g_vox[ll].inside(L.pos))
            ++ll;
        float stop = std::max(0.25f, g_lampStopCells * g_vox[ll].cell);
        if (!vtrace(p, toL, std::max(dist - stop, 0.0f), h, seed ^ 0x77ull, true))
            out = out + L.col * a;
    }
    return out;
}

// P4-0b lamp memory (g_lampMem): after voxelize (its points) and with the march defined
static void lampMemory()
{
    if (!g_lampMem || g_lamps.empty())
        return;
    std::vector<VCell*> todo;
    for (int L = 0; L < std::min(g_sunMemLevels, 6); ++L)
        for (auto& kv : g_vox[L].data)
            todo.push_back(&kv.second);
    std::atomic<size_t> nextC{0};
    std::atomic<long long> lit{0};
    auto wk = [&]() {
        for (size_t k; (k = nextC++) < todo.size();)
        {
            VCell& c = *todo[k];
            for (int f = 0; f < 6; ++f)
            {
                if (c.sptN[f] <= 0)
                    continue;
                V3 nn{c.nrm[f][0], c.nrm[f][1], c.nrm[f][2]};
                nn = dot(nn, nn) > 1e-12f ? norm(nn) : V3{0, 1, 0};
                V3 e{0, 0, 0};
                for (int q = 0; q < c.sptN[f]; ++q)
                {
                    V3 pn{c.spn[f][q][0], c.spn[f][q][1], c.spn[f][q][2]};
                    V3 o = V3{c.spt[f][q][0], c.spt[f][q][1], c.spt[f][q][2]} + (g_sunMemPtN ? pn : nn) * g_sunMemBias;
                    for (size_t li = 0; li < g_lamps.size(); ++li)
                    {
                        const Lamp& Lp = g_lamps[li];
                        V3 toL;
                        float a = lampAtten(Lp, o, nn, toL);
                        if (a <= 0.0f)
                            continue;
                        float dist = std::sqrt(dot(Lp.pos - o, Lp.pos - o));
                        int ll = 0;
                        while (ll < 5 && !g_vox[ll].inside(Lp.pos))
                            ++ll;
                        float stop = std::max(0.25f, g_lampStopCells * g_vox[ll].cell);
                        VHit hl;
                        if (!vtrace(o, toL, std::max(dist - stop, 0.0f), hl, (uint64_t)k * 131 + li * 17 + q, true))
                            e = e + Lp.col * a;
                    }
                }
                e = e * (1.0f / (float)c.sptN[f]);
                c.lampMem[f][0] = e.x, c.lampMem[f][1] = e.y, c.lampMem[f][2] = e.z;
                lit += dot(e, e) > 0.0f;
            }
        }
    };
    unsigned nt = std::max(1u, std::thread::hardware_concurrency());
    std::vector<std::thread> th;
    for (unsigned k = 0; k < nt; ++k)
        th.emplace_back(wk);
    for (auto& k : th)
        k.join();
    printf("lamp memory: %lld sides lit by the %zu lamps\n", (long long)lit, g_lamps.size());
}

// which winding faces out: a short ray from each visible pixel into its own surface (along -normal) hits that surface's
// front; the camera-ray vote in main can find no ray that lands on its pixel (a first-person camera inside a body mesh)
static float frontFromPixels(float frontSign)
{
    {
        double acc = 0.0;
        int n = 0;
        for (size_t i = 0; i < (size_t)W * H; i += 23)
        {
            V3 nn{g_nrm[i * 3], g_nrm[i * 3 + 1], g_nrm[i * 3 + 2]};
            V3 gn{g_gnrm[i * 3], g_gnrm[i * 3 + 1], g_gnrm[i * 3 + 2]};
            V3 p{g_pos[i * 3], g_pos[i * 3 + 1], g_pos[i * 3 + 2]};
            if (dot(nn, nn) < 0.5f || dot(gn, gn) < 0.5f || dot(p, p) > 30.0f * 30.0f)
                continue;
            gn = norm(gn);
            V3 o = p + gn * 0.05f, d = gn * -1.0f;
            float t;
            int h = trace(o, d, 0.15f, t, false, 1e-4f);
            if (h < 0 || g_triOp[h] < 0.99f)
                continue;
            acc += dot(d, cross(g_tri[h].e1, g_tri[h].e2)) > 0.0f ? 1.0 : -1.0;
            ++n;
        }
        if (n > 100)
        {
            float fs = acc >= 0.0 ? 1.0f : -1.0f;
            printf("front side from %d pixels' own surfaces: d . (e1 x e2) %s 0 (%.0f %% agree; camera vote said %s)\n", n,
                   fs > 0 ? ">" : "<", 50.0 * (1.0 + std::fabs(acc) / n), frontSign > 0 ? ">" : "<");
            frontSign = fs;
        }
    }
    return frontSign;
}

static int probeMode(const std::string& out, float spacing, int rays, int passes, int seed, float frontSign)
{
    frontSign = frontFromPixels(frontSign);
    // 1. the grid over the near surfaces
    std::vector<float> xs, ys, zs;
    for (size_t i = 0; i < (size_t)W * H; ++i)
    {
        V3 n{g_nrm[i * 3], g_nrm[i * 3 + 1], g_nrm[i * 3 + 2]};
        V3 p{g_pos[i * 3], g_pos[i * 3 + 1], g_pos[i * 3 + 2]};
        if (dot(n, n) < 0.5f || dot(p, p) > 25.0f * 25.0f)
            continue;
        xs.push_back(p.x), ys.push_back(p.y), zs.push_back(p.z);
    }
    if (xs.size() < 100)
    {
        printf("probes: too few near pixels\n");
        return 1;
    }
    auto pct = [](std::vector<float>& v, float q) {
        size_t k = (size_t)(q * (v.size() - 1));
        std::nth_element(v.begin(), v.begin() + k, v.end());
        return v[k];
    };
    V3 lo{pct(xs, 0.01f) - 1.0f, pct(ys, 0.01f) - 1.0f, pct(zs, 0.01f) - 1.0f};
    V3 hi{pct(xs, 0.99f) + 1.0f, pct(ys, 0.99f) + 1.0f, pct(zs, 0.99f) + 1.0f};
    ProbeField F;
    F.sp = spacing;
    for (;;)
    {
        F.nx = (int)std::ceil((hi.x - lo.x) / F.sp) + 1, F.ny = (int)std::ceil((hi.y - lo.y) / F.sp) + 1;
        F.nz = (int)std::ceil((hi.z - lo.z) / F.sp) + 1;
        if ((long long)F.nx * F.ny * F.nz <= 60000)
            break;
        F.sp *= 1.1f;
    }
    F.org = lo;
    // stability gate "walking": REF_PROBE_SHIFT=x,y,z moves the grid by that fraction of a probe cell (one more probe per
    // axis keeps the box covered)
    if (const char* sh = getenv("REF_PROBE_SHIFT"))
    {
        V3 f{0, 0, 0};
        sscanf(sh, "%f,%f,%f", &f.x, &f.y, &f.z);
        F.org = lo - f * F.sp;
        ++F.nx, ++F.ny, ++F.nz;
        printf("probes: grid moved by (%.2f, %.2f, %.2f) cells\n", f.x, f.y, f.z);
    }
    const int NP = F.nx * F.ny * F.nz;
    F.on.assign(NP, 1);
    F.irr.assign((size_t)NP * kPrIrr * kPrIrr * 3, 0.0f);
    F.dep.assign((size_t)NP * kPrDep * kPrDep * 2, 0.0f);
    printf("probes: %d x %d x %d = %d at %.2f m (box %.1f x %.1f x %.1f m), %d rays, %d passes\n", F.nx, F.ny, F.nz, NP, F.sp,
           hi.x - lo.x, hi.y - lo.y, hi.z - lo.z, rays, passes);
    // ray set: spherical Fibonacci
    std::vector<V3> fib(rays);
    for (int r = 0; r < rays; ++r)
    {
        float z = 1.0f - (2.0f * r + 1.0f) / rays, rr = std::sqrt(std::max(0.0f, 1.0f - z * z));
        float ph = 2.39996323f * r;
        fib[r] = V3{rr * std::cos(ph), z, rr * std::sin(ph)};
    }
    std::vector<V3> irrDir(kPrIrr * kPrIrr), depDir(kPrDep * kPrDep);
    for (int j = 0; j < kPrIrr; ++j)
        for (int i = 0; i < kPrIrr; ++i)
            irrDir[j * kPrIrr + i] = octDec((i + 0.5f) / kPrIrr, (j + 0.5f) / kPrIrr);
    for (int j = 0; j < kPrDep; ++j)
        for (int i = 0; i < kPrDep; ++i)
            depDir[j * kPrDep + i] = octDec((i + 0.5f) / kPrDep, (j + 0.5f) / kPrDep);
    const float kPi = 3.14159265f;
    unsigned nt = std::max(1u, std::thread::hardware_concurrency());
    // P1 (REF_PROBE_VOXEL=1): rays, hits and their sun / lamp shadows through the voxel world instead of the triangles
    // REF_PROBE_VOXEL=2: the same, but the sun at each hit from the shadow-map stand-in (directVoxel sunMap)
    const bool voxMode = getenv("REF_PROBE_VOXEL") && atoi(getenv("REF_PROBE_VOXEL")) != 0;
    const bool sunMap = voxMode && atoi(getenv("REF_PROBE_VOXEL")) == 2;
    const bool noDirect = getenv("REF_PROBE_NODIRECT") != nullptr;   // diagnosis: the sky part alone
    const bool vlightBoundary = !(getenv("REF_PROBE_VLIGHT") && std::string(getenv("REF_PROBE_VLIGHT")) == "centroid");
    const bool vshadeExact = getenv("REF_PROBE_VSHADE") && std::string(getenv("REF_PROBE_VSHADE")) == "exact";
    if (getenv("REF_PROBE_BIAS"))
        g_probeBias = (float)atof(getenv("REF_PROBE_BIAS"));
    if (getenv("REF_PROBE_VCOV"))
        g_vcov = atoi(getenv("REF_PROBE_VCOV"));
    if (getenv("REF_PROBE_BRICKLEVELS"))
        g_brickLevels = atoi(getenv("REF_PROBE_BRICKLEVELS"));
    if (getenv("REF_PROBE_SUNMEM"))
        g_sunMem = atoi(getenv("REF_PROBE_SUNMEM")) != 0;
    if (getenv("REF_PROBE_SUNMEM_LEVELS"))
        g_sunMemLevels = atoi(getenv("REF_PROBE_SUNMEM_LEVELS"));
    g_sunMemFarExact = getenv("REF_PROBE_SUNMEM_FAR") && std::string(getenv("REF_PROBE_SUNMEM_FAR")) == "exact";
    if (getenv("REF_PROBE_SUNMEM_BIAS"))
        g_sunMemBias = (float)atof(getenv("REF_PROBE_SUNMEM_BIAS"));
    if (getenv("REF_PROBE_LAMPMEM"))
        g_lampMem = atoi(getenv("REF_PROBE_LAMPMEM")) != 0;
    if (getenv("REF_PROBE_SUNMEM_PTN"))
        g_sunMemPtN = atoi(getenv("REF_PROBE_SUNMEM_PTN")) != 0;
    if (getenv("REF_PROBE_SUNSTART"))
        g_voxSunStart = (float)atof(getenv("REF_PROBE_SUNSTART"));
    if (getenv("REF_PROBE_VMASK"))
        g_vmask = atoi(getenv("REF_PROBE_VMASK")) >= 8 ? 8 : 4;
    if (getenv("REF_PROBE_LAMPSTOP"))
        g_lampStopCells = (float)atof(getenv("REF_PROBE_LAMPSTOP"));
    if (voxMode)
    {
        std::vector<unsigned char> mask;
        if (const char* mk = getenv("REF_PROBE_VOXMASK"))
        {
            FILE* mf = fopen((g_inDir + mk).c_str(), "rb");
            mask.assign(g_tri.size(), 0);
            if (!mf || fread(mask.data(), 1, mask.size(), mf) != mask.size())
            {
                printf("bad REF_PROBE_VOXMASK %s\n", mk);
                return 1;
            }
            fclose(mf);
            size_t kept = 0;
            for (unsigned char c : mask)
                kept += c != 0;
            printf("voxels: %zu of %zu triangles kept by %s\n", kept, mask.size(), mk);
        }
        if (const char* rgb = getenv("REF_PROBE_VOXALB_RGB"))
            sscanf(rgb, "%f,%f,%f", &g_voxAlbFill.x, &g_voxAlbFill.y, &g_voxAlbFill.z);
        if (const char* am = getenv("REF_PROBE_VOXALB"))
        {
            FILE* af = fopen((g_inDir + am).c_str(), "rb");
            g_voxAlbMask.assign(g_tri.size(), 0);
            if (!af || fread(g_voxAlbMask.data(), 1, g_voxAlbMask.size(), af) != g_voxAlbMask.size())
            {
                printf("bad REF_PROBE_VOXALB %s\n", am);
                return 1;
            }
            fclose(af);
        }
        voxelize(mask, frontSign);
        lampMemory();
        if (getenv("REF_PROBE_DIAG"))
        {
            // per pixel: sun visibility and sky openness (32 cosine rays), exact triangles vs the voxel world -> px_vdiag.bin
            std::vector<float> dg((size_t)W * H * 4, -1.0f);
            std::atomic<int> nextRow{0};
            auto wk = [&]() {
                for (int y; (y = nextRow++) < H;)
                    for (int x = 0; x < W; ++x)
                    {
                        size_t i = (size_t)y * W + x;
                        V3 gn{g_gnrm[i * 3], g_gnrm[i * 3 + 1], g_gnrm[i * 3 + 2]};
                        V3 p{g_pos[i * 3], g_pos[i * 3 + 1], g_pos[i * 3 + 2]};
                        if (dot(gn, gn) < 0.5f || dot(p, p) > 25.0f * 25.0f)
                            continue;
                        gn = norm(gn);
                        int lv = 0;
                        while (lv < 5 && !g_vox[lv].inside(p))
                            ++lv;
                        V3 pe = p + gn * 0.01f, pv = p + gn * (g_vcov == 1 ? g_voxSunStart : 1.0f) * g_vox[lv].cell;
                        float t;
                        VHit h;
                        float* o = &dg[i * 4];
                        o[0] = dot(gn, g_sunDir) > 0.0f && trace(pe, g_sunDir, 1e5f, t, true, 1e-4f) < 0 ? 1.0f : 0.0f;
                        // voxel sun: 1 lit, else minus the distance where the shadow ray stopped (0: facing away)
                        o[1] = 0.0f;
                        if (dot(gn, g_sunDir) > 0.0f)
                            o[1] = !vtrace(pv, g_sunDir, 1e4f, h, i, g_vcov != 1) ? 1.0f : -std::max(h.t, 1e-3f);
                        Rng rng{(uint64_t)i * 0x9E3779B97F4A7C15ull + 1};
                        V3 up = std::fabs(gn.y) < 0.95f ? V3{0, 1, 0} : V3{1, 0, 0};
                        V3 t1 = norm(cross(up, gn)), t2 = cross(gn, t1);
                        int se = 0, sv = 0;
                        for (int r = 0; r < 32; ++r)
                        {
                            float u = rng.next(), ph = 6.2831853f * rng.next(), sr = std::sqrt(u);
                            V3 d = norm(t1 * (sr * std::cos(ph)) + t2 * (sr * std::sin(ph)) + gn * std::sqrt(1.0f - u));
                            se += trace(pe, d, 1e5f, t, true, 1e-4f) < 0;
                            sv += !vtrace(pv, d, 1e5f, h, i * 64 + r, true);
                        }
                        o[2] = se / 32.0f, o[3] = sv / 32.0f;
                    }
            };
            std::vector<std::thread> th;
            for (unsigned k = 0; k < nt; ++k)
                th.emplace_back(wk);
            for (auto& k : th)
                k.join();
            FILE* df = fopen((out + "px_vdiag.bin").c_str(), "wb");
            if (df)
                fwrite(dg.data(), sizeof(float), dg.size(), df), fclose(df);
            printf("DONE_DIAG\n");
            return 0;
        }
    }
    auto voxOcc = [&](V3 p) {
        for (const VLevel& v : g_vox)
            if (v.inside(p))
            {
                V3 g = (p - v.org) * (1.0f / v.cell);
                int x = (int)g.x, y = (int)g.y, z = (int)g.z;
                uint32_t id = v.id(x, y, z);
                if (!v.occ[id] || g_vcov != 1 || (int)(&v - &g_vox[0]) >= g_brickLevels)
                    return v.occ[id] != 0;
                const VCell& c = v.data.at(id);   // with bricks: occupied only where the point's brick bit is
                int bx = std::min(3, (int)((g.x - x) * 4.0f)), by = std::min(3, (int)((g.y - y) * 4.0f)), bz = std::min(3, (int)((g.z - z) * 4.0f));
                return (c.sub >> ((bz * 4 + by) * 4 + bx) & 1ull) != 0;
            }
        return false;
    };
    struct PHit
    {
        VHit vh{};   // voxel mode: the cell the ray stopped in (its level, id and side)
        bool hit = false, back = false;
        float t = 0.0f, pad = 0.0f;   // pad: how far the surface may lie past the hit (voxel mode: within the hit cell)
        V3 p, n, alb;
    };
    // REF_PROBE_VPAD (cells, default 0.5): voxel hits stop on a cell's boundary, the surface lies somewhere inside it; the
    // depth the probe stores is taken that much further, so a real surface the pixels read is not "behind" its own probe's wall
    const float vpad = getenv("REF_PROBE_VPAD") ? (float)atof(getenv("REF_PROBE_VPAD")) : 0.5f;
    auto cast = [&](V3 q, V3 d, float tmax, uint64_t sd) {
        PHit r;
        if (voxMode)
        {
            VHit h;
            if (!vtrace(q, d, tmax, h, sd, false))
                return r;
            r.hit = true, r.t = h.t, r.back = h.back, r.pad = vpad * g_vox[h.L].cell;
            r.vh = h;
            V3 cen;
            vcellSurface(h, r.alb, r.n, &cen);
            if (dot(r.n, d) > 0.0f)
                r.n = r.n * -1.0f;   // lit on the ray's side, as the triangle path flips its normal
            // where the hit is lit: the point the ray entered the cell (default; measured better), or REF_PROBE_VLIGHT=centroid
            // the side's mean surface point 2 cm out along its normal (lower: on bumpy and convex surfaces it lies in their shade)
            r.p = vlightBoundary ? h.p - d * (0.01f * g_vox[h.L].cell) : cen + r.n * 0.02f;
            if (vshadeExact)
            {
                // diagnosis REF_PROBE_VSHADE=exact: the voxels decide where the ray stops, the triangles say what it
                // stopped on (traced from one cell before the hit cell to two cells past its entry)
                float c = g_vox[h.L].cell, te;
                V3 o2 = h.p - d * c;
                int ht = trace(o2, d, 3.0f * c, te, false, 1e-4f);
                if (ht >= 0)
                {
                    const Tri& tr = g_tri[ht];
                    V3 ng = norm(cross(tr.e1, tr.e2));
                    if (dot(ng, d) > 0.0f)
                        ng = ng * -1.0f;
                    V3 hp = o2 + d * te;
                    r.n = ng, r.alb = hitAlbedo(hp, ht), r.p = hp + ng * 0.01f;
                }
            }
            return r;
        }
        float t;
        int h = trace(q, d, tmax, t, false, 1e-4f);
        if (h < 0)
            return r;
        const Tri& tr = g_tri[h];
        r.hit = true, r.t = t;
        r.back = ((dot(d, cross(tr.e1, tr.e2)) > 0.0f) != (frontSign > 0.0f)) && g_triOp[h] >= 0.99f;
        V3 ng = norm(cross(tr.e1, tr.e2));
        if (dot(ng, d) > 0.0f)
            ng = ng * -1.0f;
        V3 hp = q + d * t;
        r.n = ng, r.alb = hitAlbedo(hp, h), r.p = hp + ng * 0.01f;
        return r;
    };
    // relocation (REF_PROBE_RELOCATE, default on): a probe inside geometry (> 25 % of its rays on back faces) moves out
    // through the nearest back face; one nearer than 0.3 sp to a front face moves away from it; offsets kept within 0.45 sp
    // per axis. Three rounds, then a probe still inside stays off.
    F.off.assign(NP, V3{0, 0, 0});
    F.strict = getenv("REF_PROBE_STRICT") && atoi(getenv("REF_PROBE_STRICT")) != 0;
    const bool relocate = !getenv("REF_PROBE_RELOCATE") || atoi(getenv("REF_PROBE_RELOCATE")) != 0;
    for (int round = 0; relocate && round < 3; ++round)
    {
        std::atomic<int> next{0}, moved{0};
        auto worker = [&]() {
            for (;;)
            {
                int p = next++;
                if (p >= NP)
                    break;
                int x = p % F.nx, y = (p / F.nx) % F.ny, z = p / (F.nx * F.ny);
                V3 base = F.org + V3{(float)x, (float)y, (float)z} * F.sp;
                V3 q = base + F.off[p];
                V3 o = F.off[p];
                float lim = 0.45f * F.sp;
                if (voxMode && voxOcc(q))
                {
                    // in an occupied voxel: the nearest free point within the offset limit (7 x 7 x 7 candidates)
                    float bestD = 1e30f;
                    V3 bestO = o;
                    for (int k = 0; k < 343; ++k)
                    {
                        V3 c{(k % 7 - 3) / 3.0f * lim, ((k / 7) % 7 - 3) / 3.0f * lim, (k / 49 - 3) / 3.0f * lim};
                        if (!voxOcc(base + c) && dot(c - o, c - o) < bestD)
                            bestD = dot(c - o, c - o), bestO = c;
                    }
                    if (bestD < 1e29f)
                    {
                        F.off[p] = bestO;
                        ++moved;
                    }
                    continue;
                }
                int back = 0;
                float tb = 1e30f, tf = 1e30f;
                V3 db{0, 0, 0}, df{0, 0, 0};
                for (int r = 0; r < rays; r += 2)
                {
                    V3 d = fib[r];
                    PHit h = cast(q, d, F.sp * 2.0f, (uint64_t)p * 131 + r);
                    if (!h.hit)
                        continue;
                    float t = h.t;
                    if (h.back)
                    {
                        ++back;
                        if (t < tb)
                            tb = t, db = d;
                    }
                    else if (t < tf)
                        tf = t, df = d;
                }
                if (back > rays / 8)   // > 25 % of the rays cast this round
                    o = o + db * (tb + 0.05f * F.sp);
                else if (tf < 0.3f * F.sp)
                    o = o - df * (0.3f * F.sp - tf);
                else
                    continue;
                o = V3{std::min(std::max(o.x, -lim), lim), std::min(std::max(o.y, -lim), lim), std::min(std::max(o.z, -lim), lim)};
                F.off[p] = o;
                ++moved;
            }
        };
        std::vector<std::thread> th;
        for (unsigned t = 0; t < nt; ++t)
            th.emplace_back(worker);
        for (auto& t : th)
            t.join();
        printf("  relocation round %d: %d probes moved\n", round, (int)moved);
    }
    // ADR-0064 P4-0: REF_PROBE_EXPORT=<folder under out> writes what the GPU harness (tests/emu/probe_emu.cpp) needs to trace
    // the same probes through the same voxel world: occupancy bits, bricks, per-side surface data + sun memory, probe positions,
    // each pass's ray rotations, the ray set, the sky as an octahedral table, the lamps; probe_emu then writes full_*.bin, and
    // REF_PROBE_IMPORT=<that folder> scores that field at the pixels exactly as this code scores its own.
    if (const char* ex = getenv("REF_PROBE_EXPORT"))
    {
        const std::string ed = out + ex + "/";
        _mkdir(ed.c_str());
        auto wr = [&](const char* name, const void* d, size_t bytes) {
            FILE* fo = fopen((ed + name).c_str(), "wb");
            if (fo)
                fwrite(d, 1, bytes, fo), fclose(fo);
        };
        const size_t VC = (size_t)128 * 64 * 128;
        std::vector<uint32_t> occ(6 * VC / 32, 0u), slotIdx(6 * VC, 0xFFFFFFFFu), brick((size_t)std::max(g_brickLevels, 0) * VC * 2, 0u);
        std::vector<float> slots;
        const int BL = std::min(std::max(g_brickLevels, 0), 6);
        for (int L = 0; L < 6; ++L)
        {
            const VLevel& v = g_vox[L];
            for (size_t id = 0; id < VC; ++id)
                if (v.occ[id])
                    occ[(L * VC + id) >> 5] |= 1u << ((L * VC + id) & 31);
            for (const auto& kv : v.data)
            {
                const VCell& c = kv.second;
                slotIdx[L * VC + kv.first] = (uint32_t)(slots.size() / 52);
                for (int f = 0; f < 6; ++f)
                {
                    V3 nn{c.nrm[f][0], c.nrm[f][1], c.nrm[f][2]};
                    nn = dot(nn, nn) > 1e-12f ? norm(nn) : V3{0, 1, 0};
                    float w = c.w[f];
                    uint32_t a8 = 0;
                    if (w > 0.0f)
                    {
                        auto q8 = [](float x) { return (uint32_t)std::lround(std::min(std::max(x, 0.0f), 1.0f) * 255.0f); };
                        a8 = q8(c.alb[f][0] / w) | (q8(c.alb[f][1] / w) << 8) | (q8(c.alb[f][2] / w) << 16) | ((uint32_t)c.sunMem[f] << 24);
                    }
                    float a8f;
                    memcpy(&a8f, &a8, 4);
                    slots.insert(slots.end(), {nn.x, nn.y, nn.z, w, a8f});
                }
                slots.insert(slots.end(), {c.op, 0.0f, 0.0f, 0.0f});
                for (int f = 0; f < 6; ++f)
                    slots.insert(slots.end(), {c.lampMem[f][0], c.lampMem[f][1], c.lampMem[f][2]});
                if (L < BL)
                {
                    brick[(L * VC + kv.first) * 2] = (uint32_t)(c.sub & 0xFFFFFFFFull);
                    brick[(L * VC + kv.first) * 2 + 1] = (uint32_t)(c.sub >> 32);
                }
            }
        }
        wr("gpu_occ.bin", occ.data(), occ.size() * 4);
        wr("gpu_slotidx.bin", slotIdx.data(), slotIdx.size() * 4);
        wr("gpu_slots.bin", slots.data(), slots.size() * 4);
        wr("gpu_brick.bin", brick.data(), (size_t)BL * VC * 8);
        std::vector<float> pr((size_t)NP * 4), rot((size_t)passes * NP * 9), fb((size_t)rays * 4), sky(256 * 256 * 4);
        for (int pp = 0; pp < NP; ++pp)
        {
            int x = pp % F.nx, y = (pp / F.nx) % F.ny, z = pp / (F.nx * F.ny);
            V3 q = F.org + V3{(float)x, (float)y, (float)z} * F.sp + F.off[pp];
            pr[pp * 4] = q.x, pr[pp * 4 + 1] = q.y, pr[pp * 4 + 2] = q.z, pr[pp * 4 + 3] = F.on[pp];
            for (int ps = 0; ps < passes; ++ps)
            {
                Rng rng{(uint64_t)(seed * 7919 + ps * 104729) * 0x9E3779B97F4A7C15ull ^ ((uint64_t)pp * 0xBF58476D1CE4E5B9ull)};
                V3 a = norm(V3{rng.next() * 2 - 1, rng.next() * 2 - 1, rng.next() * 2 - 1});
                V3 up = std::fabs(a.y) < 0.95f ? V3{0, 1, 0} : V3{1, 0, 0};
                V3 t1 = norm(cross(up, a)), t2 = cross(a, t1);
                float* rr = &rot[((size_t)ps * NP + pp) * 9];
                rr[0] = t1.x, rr[1] = t1.y, rr[2] = t1.z, rr[3] = a.x, rr[4] = a.y, rr[5] = a.z, rr[6] = t2.x, rr[7] = t2.y, rr[8] = t2.z;
            }
        }
        for (int r = 0; r < rays; ++r)
            fb[r * 4] = fib[r].x, fb[r * 4 + 1] = fib[r].y, fb[r * 4 + 2] = fib[r].z;
        for (int j = 0; j < 256; ++j)
            for (int i = 0; i < 256; ++i)
            {
                V3 e = skyE(octDec((i + 0.5f) / 256.0f, (j + 0.5f) / 256.0f));
                float* o4 = &sky[(j * 256 + i) * 4];
                o4[0] = e.x, o4[1] = e.y, o4[2] = e.z;
            }
        wr("gpu_probes.bin", pr.data(), pr.size() * 4);
        wr("gpu_rot.bin", rot.data(), rot.size() * 4);
        wr("gpu_fib.bin", fb.data(), fb.size() * 4);
        wr("gpu_sky.bin", sky.data(), sky.size() * 4);
        std::vector<float> lm;
        for (const Lamp& L : g_lamps)
            lm.insert(lm.end(), {(float)L.family, L.pos.x, L.pos.y, L.pos.z, L.col.x, L.col.y, L.col.z, L.att[0], L.att[1], L.att[2],
                                 L.att[3], L.minDist, L.maxAtt, L.dir.x, L.dir.y, L.dir.z, L.cone[0], L.cone[1], L.cone[2], 0.0f});
        wr("gpu_lamps.bin", lm.data(), lm.size() * 4);
        FILE* fo = fopen((ed + "gpu_scene.txt").c_str(), "w");
        if (fo)
        {
            fprintf(fo, "np %d\ngrid %d %d %d\nspacing %.9g\norigin %.9g %.9g %.9g\nrays %d\npasses %d\nlamps %d\n", NP, F.nx, F.ny,
                    F.nz, F.sp, F.org.x, F.org.y, F.org.z, rays, passes, (int)g_lamps.size());
            fprintf(fo, "slots %zu\nlampmem %d\nbrick_levels %d\nsunmem_levels %d\nsunmem %d\nvcell %.9g\n", slots.size() / 52,
                    g_lampMem, BL,
                    g_sunMem ? g_sunMemLevels : 0, g_sunMem, g_vox[0].cell);
            for (int L = 0; L < 6; ++L)
                fprintf(fo, "level %d %.9g %.9g %.9g %.9g\n", L, g_vox[L].cell, g_vox[L].org.x, g_vox[L].org.y, g_vox[L].org.z);
            fprintf(fo, "sun %.9g %.9g %.9g %.9g %.9g %.9g\n", g_sunDir.x, g_sunDir.y, g_sunDir.z, g_sunCol.x, g_sunCol.y, g_sunCol.z);
            fprintf(fo, "probe_bias %.9g\nvpad %.9g\nlamp_stop %.9g\nsun_start %.9g\nsun_map %d\n", g_probeBias, vpad, g_lampStopCells,
                    g_voxSunStart, sunMap ? 1 : 0);
            fclose(fo);
        }
        printf("exported the probe world to %s (%zu slots)\n", ed.c_str(), slots.size() / 52);
    }
    // REF_PROBE_IMPORT=<folder under out>: the field comes from there (probe_emu's full_irr / full_dep / full_on.bin): no passes
    int passesRun = passes;
    if (const char* im = getenv("REF_PROBE_IMPORT"))
    {
        const std::string idir = out + im + "/";
        std::vector<float> on((size_t)NP);
        auto rd = [&](const char* name, void* d, size_t bytes) {
            FILE* fi = fopen((idir + name).c_str(), "rb");
            size_t got = fi ? fread(d, 1, bytes, fi) : 0;
            if (fi)
                fclose(fi);
            return got == bytes;
        };
        if (!rd("full_irr.bin", F.irr.data(), F.irr.size() * 4) || !rd("full_dep.bin", F.dep.data(), F.dep.size() * 4) ||
            !rd("full_on.bin", on.data(), on.size() * 4))
        {
            printf("bad REF_PROBE_IMPORT %s\n", idir.c_str());
            return 1;
        }
        for (int pp = 0; pp < NP; ++pp)
            F.on[pp] = on[pp] > 0.5f ? 1 : 0;
        passesRun = 0;
        printf("imported the probe field from %s\n", idir.c_str());
    }
    for (int pass = 0; pass < passesRun; ++pass)
    {
        ProbeField prev = F;   // this pass's hits read the last pass (pass 0: none)
        std::atomic<int> next{0}, backOff{0};
        std::atomic<long long> nMiss{0}, nHit{0}, nBack{0}, nLit{0}, sAlb{0}, sE{0};
        auto worker = [&]() {
            std::vector<V3> L(rays), D(rays);
            std::vector<float> T(rays);
            for (;;)
            {
                int p = next++;
                if (p >= NP)
                    break;
                int x = p % F.nx, y = (p / F.nx) % F.ny, z = p / (F.nx * F.ny);
                V3 q = F.org + V3{(float)x, (float)y, (float)z} * F.sp + F.off[p];
                Rng rng{(uint64_t)(seed * 7919 + pass * 104729) * 0x9E3779B97F4A7C15ull ^ ((uint64_t)p * 0xBF58476D1CE4E5B9ull)};
                // a random rotation of the ray set per probe and pass
                V3 a = norm(V3{rng.next() * 2 - 1, rng.next() * 2 - 1, rng.next() * 2 - 1});
                V3 up = std::fabs(a.y) < 0.95f ? V3{0, 1, 0} : V3{1, 0, 0};
                V3 t1 = norm(cross(up, a)), t2 = cross(a, t1);
                int back = 0;
                for (int r = 0; r < rays; ++r)
                {
                    V3 d = norm(t1 * fib[r].x + a * fib[r].y + t2 * fib[r].z);
                    uint64_t sd = ((uint64_t)p * 1000003ull + (uint64_t)r) ^ ((uint64_t)(seed * 31 + pass) << 40);
                    PHit h = cast(q, d, 1e5f, sd);
                    D[r] = d;
                    if (!h.hit)
                    {
                        L[r] = skyE(d) * (1.0f / kPi), T[r] = 20.0f;
                        if (pass == 0)
                            ++nMiss;
                        continue;
                    }
                    if (h.back)
                        ++back;
                    V3 E = noDirect ? V3{0, 0, 0} : voxMode ? directVoxel(h.p, h.n, sd, sunMap, &h.vh) : directAt(h.p, h.n);
                    if (pass == 0)
                    {
                        ++nHit;
                        nBack += h.back;
                        nLit += dot(E, E) > 0.0f;
                        sAlb += (long long)(1000.0f * (h.alb.x + h.alb.y + h.alb.z) / 3.0f);
                        sE += (long long)(1000.0f * (E.x + E.y + E.z) / 3.0f);
                    }
                    if (pass > 0)
                        E = E + prev.sample(h.p, h.n, d * -1.0f);
                    L[r] = mul(h.alb, E) * (1.0f / kPi);
                    T[r] = std::min(h.t + h.pad, 20.0f);
                }
                if (back > rays / 4)
                {
                    F.on[p] = 0;
                    ++backOff;
                    continue;
                }
                float* ib = &F.irr[(size_t)p * kPrIrr * kPrIrr * 3];
                for (int k = 0; k < kPrIrr * kPrIrr; ++k)
                {
                    V3 s{0, 0, 0};
                    for (int r = 0; r < rays; ++r)
                    {
                        float c = dot(irrDir[k], D[r]);
                        if (c > 0.0f)
                            s = s + L[r] * c;
                    }
                    s = s * (4.0f * kPi / rays);
                    ib[k * 3] = s.x, ib[k * 3 + 1] = s.y, ib[k * 3 + 2] = s.z;
                }
                float* db = &F.dep[(size_t)p * kPrDep * kPrDep * 2];
                for (int k = 0; k < kPrDep * kPrDep; ++k)
                {
                    double ws = 0, m1 = 0, m2 = 0;
                    for (int r = 0; r < rays; ++r)
                    {
                        float c = dot(depDir[k], D[r]);
                        if (c <= 0.0f)
                            continue;
                        double w = std::pow((double)c, 30.0);
                        ws += w, m1 += w * T[r], m2 += w * T[r] * T[r];
                    }
                    db[k * 2] = ws > 0 ? (float)(m1 / ws) : 20.0f;
                    db[k * 2 + 1] = ws > 0 ? (float)(m2 / ws) : 400.0f;
                }
            }
        };
        std::vector<std::thread> th;
        for (unsigned t = 0; t < nt; ++t)
            th.emplace_back(worker);
        for (auto& t : th)
            t.join();
        int onCount = 0;
        for (unsigned char c : F.on)
            onCount += c;
        printf("  pass %d: %d probes on, %d off (inside geometry this pass)\n", pass, onCount, (int)backOff);
        if (pass == 0)
            printf("  pass 0 rays: %.1f %% to the sky, %.1f %% on surfaces (%.1f %% of those backs, %.1f %% sun- or lamp-lit)\n",
                   100.0 * nMiss / std::max(1ll, nMiss + nHit), 100.0 * nHit / std::max(1ll, nMiss + nHit),
                   100.0 * nBack / std::max(1ll, (long long)nHit), 100.0 * nLit / std::max(1ll, (long long)nHit));
        if (pass == 0)
            printf("  pass 0 hits: mean albedo %.3f, mean direct light %.3f\n", 0.001 * sAlb / std::max(1ll, (long long)nHit),
                   0.001 * sE / std::max(1ll, (long long)nHit));
        fflush(stdout);
    }
    // the field itself (P4-0 comparison with the GPU harness): full_irr.bin (NP x 64 x 3), full_dep.bin (NP x 256 x 2), full_on.bin
    if (getenv("REF_PROBE_FULL"))
    {
        std::vector<float> on((size_t)NP);
        for (int pp = 0; pp < NP; ++pp)
            on[pp] = F.on[pp];
        FILE* fo = fopen((out + "full_irr.bin").c_str(), "wb");
        if (fo)
            fwrite(F.irr.data(), 4, F.irr.size(), fo), fclose(fo);
        fo = fopen((out + "full_dep.bin").c_str(), "wb");
        if (fo)
            fwrite(F.dep.data(), 4, F.dep.size(), fo), fclose(fo);
        fo = fopen((out + "full_on.bin").c_str(), "wb");
        if (fo)
            fwrite(on.data(), 4, on.size(), fo), fclose(fo);
    }
    // 5. what each traced pixel receives
    std::vector<float> o((size_t)W * H * 3, 0.0f), ow((size_t)W * H, 0.0f);
    for (size_t i = 0; i < (size_t)W * H; ++i)
    {
        V3 n{g_nrm[i * 3], g_nrm[i * 3 + 1], g_nrm[i * 3 + 2]};
        if (dot(n, n) < 0.5f)
            continue;
        n = norm(n);
        V3 p{g_pos[i * 3], g_pos[i * 3 + 1], g_pos[i * 3 + 2]};
        float len = std::sqrt(dot(p, p));
        V3 toEye = len > 1e-4f ? p * (-1.0f / len) : n;
        float ws;
        V3 e = F.sample(p, n, toEye, &ws);
        o[i * 3] = e.x, o[i * 3 + 1] = e.y, o[i * 3 + 2] = e.z;
        ow[i] = ws;
    }
    FILE* f = fopen((out + "probe_irr.bin").c_str(), "wb");
    if (f)
        fwrite(o.data(), sizeof(float), o.size(), f), fclose(f);
    // stability gate "jitter": every pixel's point moved a quarter of the way to its right neighbour (DLAA's largest offset)
    if (getenv("REF_PROBE_JITTER"))
    {
        std::vector<float> oj(o.size(), 0.0f);
        for (int y = 0; y < H; ++y)
            for (int x = 0; x + 1 < W; ++x)
            {
                size_t i = (size_t)y * W + x, j = i + 1;
                V3 n{g_nrm[i * 3], g_nrm[i * 3 + 1], g_nrm[i * 3 + 2]};
                if (dot(n, n) < 0.5f)
                    continue;
                n = norm(n);
                V3 p{g_pos[i * 3], g_pos[i * 3 + 1], g_pos[i * 3 + 2]}, q{g_pos[j * 3], g_pos[j * 3 + 1], g_pos[j * 3 + 2]};
                if (dot(q - p, q - p) < 0.09f)
                    p = p + (q - p) * 0.25f;
                float len = std::sqrt(dot(p, p));
                V3 e = F.sample(p, n, len > 1e-4f ? p * (-1.0f / len) : n);
                oj[i * 3] = e.x, oj[i * 3 + 1] = e.y, oj[i * 3 + 2] = e.z;
            }
        f = fopen((out + "probe_irr_j.bin").c_str(), "wb");
        if (f)
            fwrite(oj.data(), sizeof(float), oj.size(), f), fclose(f);
    }
    // per probe: on, offset xyz, mean irradiance over its directions rgb (P1 diagnosis: field vs lookup)
    {
        std::vector<float> pf((size_t)NP * 7, 0.0f);
        for (int p = 0; p < NP; ++p)
        {
            pf[p * 7] = F.on[p], pf[p * 7 + 1] = F.off[p].x, pf[p * 7 + 2] = F.off[p].y, pf[p * 7 + 3] = F.off[p].z;
            for (int k = 0; k < kPrIrr * kPrIrr; ++k)
                for (int c = 0; c < 3; ++c)
                    pf[p * 7 + 4 + c] += F.irr[((size_t)p * kPrIrr * kPrIrr + k) * 3 + c] / (kPrIrr * kPrIrr);
        }
        f = fopen((out + "probe_field.bin").c_str(), "wb");
        if (f)
            fwrite(pf.data(), sizeof(float), pf.size(), f), fclose(f);
    }
    f = fopen((out + "probe_w.bin").c_str(), "wb");
    if (f)
        fwrite(ow.data(), sizeof(float), ow.size(), f), fclose(f);
    f = fopen((out + "probe_info.txt").c_str(), "w");
    if (f)
    {
        int onCount = 0;
        for (unsigned char c : F.on)
            onCount += c;
        fprintf(f, "grid %d %d %d spacing %.3f origin %.3f %.3f %.3f rays %d passes %d on %d\n", F.nx, F.ny, F.nz, F.sp, F.org.x,
                F.org.y, F.org.z, rays, passes, onCount);
        fclose(f);
    }
    printf("DONE_PROBES\n");
    return 0;
}

// ADR-0064 P3: the exact short-range AO, the ceiling for a contact AO on top of the probes. REF_AO=<r1,r2,...> (m)
// ref_trace.exe <dir> <rays per pixel> <bounces, unused> <seed> <out folder>: per pixel, cosine-weighted rays round the
// pixel's normal from 1 cm above its surface (a ray below the surface is mirrored up); a ray that hits anything within r
// counts as blocked, except a back face within 25 cm + 2 % of the distance (REF_UNBURY's rule: the relief-mapped ground
// is drawn below the triangles, so its pixels lie just under the ground the rays see; without it they read black). Output <out>/px_ao.bin, H x W x (number of radii) float32 = the unblocked fraction (1 off-geometry).
static int aoMode(const std::string& out, const char* radii, int rays, int seed, float frontSign)
{
    std::vector<float> R;
    for (const char* c = radii; *c;)
    {
        R.push_back((float)atof(c));
        while (*c && *c != ',')
            ++c;
        if (*c == ',')
            ++c;
    }
    const int nR = (int)R.size();
    const float rMax = *std::max_element(R.begin(), R.end());
    std::vector<float> ao((size_t)W * H * nR, 1.0f);
    std::atomic<int> nextRow{0};
    auto wk = [&]() {
        std::vector<int> blocked(nR);
        for (int y; (y = nextRow++) < H;)
            for (int x = 0; x < W; ++x)
            {
                size_t i = (size_t)y * W + x;
                V3 n{g_nrm[i * 3], g_nrm[i * 3 + 1], g_nrm[i * 3 + 2]}, gn{g_gnrm[i * 3], g_gnrm[i * 3 + 1], g_gnrm[i * 3 + 2]};
                if (dot(n, n) < 0.5f || dot(gn, gn) < 0.5f)
                    continue;
                n = norm(n), gn = norm(gn);
                V3 p{g_pos[i * 3], g_pos[i * 3 + 1], g_pos[i * 3 + 2]};
                V3 o = p + gn * 0.01f;
                const float dist = std::sqrt(dot(p, p));
                V3 up = std::fabs(n.y) < 0.95f ? V3{0, 1, 0} : V3{1, 0, 0};
                V3 t1 = norm(cross(up, n)), t2 = cross(n, t1);
                Rng rng{(uint64_t)i * 0x9E3779B97F4A7C15ull + (uint64_t)seed * 0xD1B54A32D192ED03ull + 7};
                std::fill(blocked.begin(), blocked.end(), 0);
                for (int r = 0; r < rays; ++r)
                {
                    float u = rng.next(), ph = 6.2831853f * rng.next(), sr = std::sqrt(u);
                    V3 d = norm(t1 * (sr * std::cos(ph)) + t2 * (sr * std::sin(ph)) + n * std::sqrt(1.0f - u));
                    if (dot(d, gn) < 0.0f)
                        d = d - gn * (2.0f * dot(d, gn));
                    float t;
                    int h = trace(o, d, rMax, t, false, 1e-4f);
                    for (int rr = 0; rr < 2 && h >= 0 && t < 0.25f + 0.02f * dist; ++rr)
                    {
                        const bool back = (dot(d, cross(g_tri[h].e1, g_tri[h].e2)) > 0.0f) != (frontSign > 0.0f);
                        if (!back || g_triOp[h] < 0.99f)
                            break;
                        float t2;
                        h = trace(o, d, rMax, t2, false, t + 0.002f + 0.0005f * dist);
                        t = t2;
                    }
                    if (h < 0)
                        continue;
                    for (int k = 0; k < nR; ++k)
                        blocked[k] += t < R[k];
                }
                for (int k = 0; k < nR; ++k)
                    ao[i * nR + k] = 1.0f - (float)blocked[k] / rays;
            }
    };
    unsigned nt = std::max(1u, std::thread::hardware_concurrency());
    std::vector<std::thread> th;
    for (unsigned k = 0; k < nt; ++k)
        th.emplace_back(wk);
    for (auto& k : th)
        k.join();
    FILE* f = fopen((out + "px_ao.bin").c_str(), "wb");
    if (f)
        fwrite(ao.data(), sizeof(float), ao.size(), f), fclose(f);
    printf("ao: %d radii up to %.2f m, %d rays per pixel\nDONE_AO\n", nR, rMax, rays);
    return 0;
}

// ---------------- ADR-0068 V0 (2026-10-26): voxel GI v2, per pixel ----------------
// REF_VOXGI=1 ref_trace.exe <dir> <rays per pixel> <lit passes> <seed> <out folder>: the ambient each traced pixel receives
// (sky + bounce, the truth's quantity, Fox's light-buffer units) from the probe prototype's game-like voxel world (voxelize
// above), lit the way the game's voxel lighting would light it, gathered four ways:
//   vg_rays.bin     cosine rays per pixel through the world (bricks marched on levels 0-1); a hit brings the light leaving the
//                   cell side it hit (the lit grid, per side), an escape the sky's radiance: the upper bound of a voxel gather
//   vg_rays_c2.bin  the same rays reading an isotropic lit grid at twice the cell, trilinear (the game's radiance grid: one
//                   colour per 0.5 m cell, a wall's sunlit outside and shaded inside mixed; each side lit right before mixing)
//   vg_cone0.bin    the game's 6 cones (voxel_gi_cs.hlsl): density = whole-cell occupancy + the 0.25 face spread on levels 0-1
//                   (voxel_dens_cs.hlsl), trilinear, alpha 1 - exp(-3 d ds), the 0.5 m isotropic lit grid; + the sky for
//                   what the cone keeps (the path-traced ambient's rule)
//   vg_cone1.bin    6 anisotropic cones: per cell and axis the share of its 4 x 4 x 4 brick's columns holding a surface (a gap
//                   stays open at every level), the light of the sides facing the cone, premultiplied trilinear
//   vg_cache.bin    no gather at the pixel: the lit grid's own ambient per side (what its rays brought: sky + bounce), read at
//                   the pixel by its normal (ambient cube) and trilinear over the nearest cells: a world-space surface cache
// The lit grid (<lit passes> passes, each from the last): every cell side with a surface, at its surface points' centroid:
// E = sun + lamps (directVoxel) + pi x the mean over REF_VG_SIDERAYS (32) cosine rays (hit: the last pass's light leaving the
// hit side, escape: sky radiance); light leaving = albedo x E / pi.
// REF_VG_SIDE2=1: the lit grid and the cache per side of 2 x 2 x 2 blocks (the game's 0.5 m radiance grid) instead of per cell
// side. REF_VG_CACHERAYS (256): the cache's rays per side on the finished lit grid (a converged cache: 2048).
// REF_VG_WORLD=v2 (default: bricks on levels 0-1, sun from the shadow-map stand-in, sun memory + lamp memory on levels 0-1) or
// today (whole cells, the sun traced through the voxels: the game's voxel world now). REF_VG_SKY=map: the sky as the game's
// voxel GI reads it. REF_VG_REACH (m, default 20: the human's rt_gi_reach): the cones' reach. REF_VG_CONTACT=<m>: every pixel
// ray first looks for the exact triangles within that distance (the screen's contact band) and takes the light of the voxel
// side there; the cones take that part from the same rays. vg_vis.bin: x the rays' sky share, y the contact share, z the
// mean hit distance. Score with tools/vgi_v0.py.
static int voxGiMode(const std::string& out, int rays, int passes, int seed, float frontSign)
{
    const char* wv = getenv("REF_VG_WORLD");
    const bool today = wv && std::string(wv) == "today";
    g_startByLevel = !(getenv("REF_VG_SHORTSTART") && atoi(getenv("REF_VG_SHORTSTART")) != 0);
    g_vcov = today ? 0 : 1;
    g_brickLevels = today ? 0 : 2;
    g_sunMem = today ? 0 : 1;
    g_sunMemLevels = 2;
    g_sunMemFarExact = today ? 0 : 1;   // v2: the shadow map's stand-in beyond the memory's levels too
    g_sunMemBias = 0.15f;                // ADR-0064 P4-0's value
    g_lampMem = today ? 0 : 1;
    bool sunMap = !today;
    // diagnosis: REF_VG_VCOV=0 / 1 (whole cells / bricks on levels 0-1) and REF_VG_SUN=voxel / map on top of the world chosen
    if (const char* vc = getenv("REF_VG_VCOV"))
    {
        g_vcov = atoi(vc) != 0 ? 1 : 0;
        g_brickLevels = g_vcov ? 2 : 0;
    }
    if (const char* sv = getenv("REF_VG_SUN"))
    {
        sunMap = std::string(sv) == "map";
        g_sunMem = sunMap ? 1 : 0;
        g_sunMemFarExact = sunMap ? 1 : 0;
        g_lampMem = sunMap ? 1 : 0;
    }
    g_skyAsMap = getenv("REF_VG_SKY") && std::string(getenv("REF_VG_SKY")) == "map";
    const int sideRays = getenv("REF_VG_SIDERAYS") ? std::max(1, atoi(getenv("REF_VG_SIDERAYS"))) : 32;
    const float reach = getenv("REF_VG_REACH") ? (float)atof(getenv("REF_VG_REACH")) : 20.0f;
    const float contact = getenv("REF_VG_CONTACT") ? (float)atof(getenv("REF_VG_CONTACT")) : 0.0f;
    const float kPi = 3.14159265f;
    const unsigned nt = std::max(1u, std::thread::hardware_concurrency());
    printf("voxel GI v2 (V0): world %s, sky %s, %d rays per pixel, %d lit passes x %d rays per side, cone reach %.0f m, contact %.2f m\n",
           today ? "today (whole cells, voxel sun)" : "v2 (bricks on levels 0-1, shadow-map sun)", g_skyAsMap ? "map as radiance" : "radiance",
           rays, passes, sideRays, reach, contact);
    frontSign = frontFromPixels(frontSign);
    voxelize(std::vector<unsigned char>(), frontSign);
    lampMemory();
    auto parallel = [&](size_t n, const std::function<void(size_t)>& fn) {
        std::atomic<size_t> next{0};
        std::vector<std::thread> th;
        for (unsigned k = 0; k < nt; ++k)
            th.emplace_back([&]() {
                for (size_t i; (i = next++) < n;)
                    fn(i);
            });
        for (auto& t : th)
            t.join();
    };
    auto skyRad = [&](V3 d) { return skyE(d) * (1.0f / kPi); };

    // 1. the sides: one entry per cell side with a surface; REF_VG_SIDE2=1: per side of a 2 x 2 x 2 block of cells (the game's
    // radiance grid, 0.5 m at the finest level), its surface and direct light the weighted mean of its cells' sides
    const bool side2 = getenv("REF_VG_SIDE2") && atoi(getenv("REF_VG_SIDE2")) != 0;
    auto groupId = [&](int L, uint32_t id) -> uint32_t {
        if (!side2)
            return id;
        const VLevel& v = g_vox[L];
        uint32_t x = id % (uint32_t)v.nx, y = (id / (uint32_t)v.nx) % (uint32_t)v.ny, z = id / (uint32_t)(v.nx * v.ny);
        return ((z / 2) * (uint32_t)(v.ny / 2) + y / 2) * (uint32_t)(v.nx / 2) + x / 2;
    };
    struct Side
    {
        int L, f;
        uint32_t id;   // the cell, or the 2 x 2 x 2 block
        V3 p, n, alb;
    };
    std::vector<Side> sides;
    std::vector<std::unordered_map<uint32_t, int>> cellBase(6);   // level, cell (block) -> its first slot in slot6
    std::vector<int> slot6;
    std::vector<V3> Ed;
    {
        struct Child
        {
            int L, f;
            uint32_t id;
            V3 p, n, alb;
            float w;
            int side;
        };
        std::vector<Child> ch;
        for (int L = 0; L < 6; ++L)
            for (const auto& kv : g_vox[L].data)
            {
                const VCell& c = kv.second;
                const uint32_t g = groupId(L, kv.first);
                auto it = cellBase[L].find(g);
                int base;
                if (it == cellBase[L].end())
                {
                    base = (int)(slot6.size() / 6);
                    cellBase[L][g] = base;
                    slot6.insert(slot6.end(), 6, -1);
                }
                else
                    base = it->second;
                for (int f = 0; f < 6; ++f)
                {
                    if (c.w[f] <= 0.0f)
                        continue;
                    int& sl = slot6[(size_t)base * 6 + f];
                    if (sl < 0)
                    {
                        sl = (int)sides.size();
                        sides.push_back(Side{L, f, g, V3{0, 0, 0}, V3{0, 0, 0}, V3{0, 0, 0}});
                    }
                    Child k{L, f, kv.first, V3{0, 0, 0}, V3{0, 0, 0}, V3{0, 0, 0}, c.w[f], sl};
                    vcellSurface(VHit{V3{0, 0, 0}, 0.0f, L, kv.first, f, false}, k.alb, k.n, &k.p);
                    ch.push_back(k);
                }
            }
        std::vector<V3> Ec(ch.size());
        parallel(ch.size(), [&](size_t k) {
            const Child& c = ch[k];
            VHit vh{c.p, 0.0f, c.L, c.id, c.f, false};
            Ec[k] = directVoxel(c.p + c.n * 0.02f, c.n, (uint64_t)k * 7919u + 3u, sunMap, &vh);
        });
        std::vector<float> ws(sides.size(), 0.0f);
        Ed.assign(sides.size(), V3{0, 0, 0});
        for (size_t k = 0; k < ch.size(); ++k)
        {
            const Child& c = ch[k];
            Side& sd = sides[(size_t)c.side];
            sd.p = sd.p + c.p * c.w, sd.n = sd.n + c.n * c.w, sd.alb = sd.alb + c.alb * c.w;
            Ed[(size_t)c.side] = Ed[(size_t)c.side] + Ec[k] * c.w;
            ws[(size_t)c.side] += c.w;
        }
        for (size_t j = 0; j < sides.size(); ++j)
        {
            const float iw = 1.0f / std::max(ws[j], 1e-6f);
            sides[j].p = sides[j].p * iw, sides[j].alb = sides[j].alb * iw, Ed[j] = Ed[j] * iw;
            sides[j].n = dot(sides[j].n, sides[j].n) > 1e-12f ? norm(sides[j].n) : V3{0, 1, 0};
        }
        printf("lit grid: %zu sides%s (from %zu cell sides)\n", sides.size(), side2 ? " of 2 x 2 x 2 blocks" : "", ch.size());
        fflush(stdout);
    }
    auto sideOf = [&](int L, uint32_t id, int f) {
        auto it = cellBase[L].find(groupId(L, id));
        return it == cellBase[L].end() ? -1 : slot6[(size_t)it->second * 6 + f];
    };
    std::vector<V3> Lo(sides.size(), V3{0, 0, 0}), Ln(sides.size()), Ei(sides.size(), V3{0, 0, 0});
    for (int pass = 0; pass < passes; ++pass)
    {
        parallel(sides.size(), [&](size_t k) {
            const Side& s = sides[k];
            Rng rng{((uint64_t)seed * 1000003ull + (uint64_t)pass * 7919ull) ^ ((uint64_t)k * 0x9E3779B97F4A7C15ull)};
            V3 start = s.p + s.n * (startCells(s.L) * g_vox[s.L].cell);
            V3 acc{0, 0, 0};
            for (int r = 0; r < sideRays; ++r)
            {
                V3 d = cosDir(s.n, rng);
                VHit h;
                if (!vtrace(start, d, 1e5f, h, (uint64_t)k * 131u + (uint64_t)r + ((uint64_t)pass << 48), true))
                    acc = acc + skyRad(d);
                else if (!h.back)
                {
                    int j = sideOf(h.L, h.id, h.face);
                    if (j >= 0)
                        acc = acc + Lo[j];
                }
            }
            Ei[k] = acc * (kPi / sideRays);   // the side's own ambient (sky + bounce): the surface cache the pixels can read
            V3 E = Ed[k] + Ei[k];
            Ln[k] = mul(s.alb, E) * (1.0f / kPi);
        });
        Lo.swap(Ln);
        double m = 0.0;
        for (const V3& l : Lo)
            m += (l.x + l.y + l.z) / 3.0;
        printf("  lit pass %d: mean light leaving a side %.4f\n", pass, m / std::max<size_t>(1, Lo.size()));
        fflush(stdout);
    }
    // the surface cache as the game would hold it after many frames: one more set of rays per side (REF_VG_CACHERAYS, 256)
    // reading the finished lit grid, so the cache carries as many bounces as the pixel rays see
    {
        const int cacheRays = getenv("REF_VG_CACHERAYS") ? std::max(1, atoi(getenv("REF_VG_CACHERAYS"))) : 256;
        parallel(sides.size(), [&](size_t k) {
            const Side& s = sides[k];
            Rng rng{((uint64_t)seed * 1000003ull + 99991ull) ^ ((uint64_t)k * 0x9E3779B97F4A7C15ull)};
            V3 start = s.p + s.n * (startCells(s.L) * g_vox[s.L].cell);
            V3 acc{0, 0, 0};
            for (int r = 0; r < cacheRays; ++r)
            {
                V3 d = cosDir(s.n, rng);
                VHit h;
                if (!vtrace(start, d, 1e5f, h, (uint64_t)k * 131u + (uint64_t)r + (77ull << 48), true))
                    acc = acc + skyRad(d);
                else if (!h.back)
                {
                    int j = sideOf(h.L, h.id, h.face);
                    if (j >= 0)
                        acc = acc + Lo[j];
                }
            }
            Ei[k] = acc * (kPi / cacheRays);
        });
        printf("  surface cache: %d rays per side on the finished lit grid\n", cacheRays);
        fflush(stdout);
    }

    // 2. the game's isotropic radiance grid: twice the cell, the sides of its 8 cells mixed by their surface weight
    const int RX = 64, RY = 32, RZ = 64;
    std::vector<std::vector<V3>> lit2(6, std::vector<V3>((size_t)RX * RY * RZ, V3{0, 0, 0}));
    for (int L = 0; L < 6; ++L)
    {
        const VLevel& v = g_vox[L];
        std::vector<float> wsum((size_t)RX * RY * RZ, 0.0f);
        for (const auto& kv : v.data)
        {
            uint32_t id = kv.first;
            int x = (int)(id % v.nx), y = (int)((id / v.nx) % v.ny), z = (int)(id / (v.nx * v.ny));
            size_t r = ((size_t)(z / 2) * RY + (y / 2)) * RX + (x / 2);
            for (int f = 0; f < 6; ++f)
            {
                int j = sideOf(L, id, f);
                if (j < 0)
                    continue;
                float w = kv.second.w[f];
                lit2[L][r] = lit2[L][r] + Lo[j] * w;
                wsum[r] += w;
            }
        }
        for (size_t r = 0; r < wsum.size(); ++r)
            if (wsum[r] > 0.0f)
                lit2[L][r] = lit2[L][r] * (1.0f / wsum[r]);
    }
    // VrLitSmooth: trilinear over the 8 nearest radiance cells, only those that hold light
    auto litSmooth = [&](int L, V3 p) {
        const VLevel& v = g_vox[L];
        V3 g = (p - v.org) * (1.0f / (2.0f * v.cell)) - V3{0.5f, 0.5f, 0.5f};
        int x0 = (int)std::floor(g.x), y0 = (int)std::floor(g.y), z0 = (int)std::floor(g.z);
        V3 fr{g.x - x0, g.y - y0, g.z - z0}, sum{0, 0, 0};
        float ws = 0.0f;
        for (int i = 0; i < 8; ++i)
        {
            int ox = i & 1, oy = (i >> 1) & 1, oz = i >> 2;
            int cx = x0 + ox, cy = y0 + oy, cz = z0 + oz;
            if (cx < 0 || cy < 0 || cz < 0 || cx >= RX || cy >= RY || cz >= RZ)
                continue;
            const V3& l = lit2[L][((size_t)cz * RY + cy) * RX + cx];
            if (l.x + l.y + l.z <= 0.0f)
                continue;
            float w = (ox ? fr.x : 1 - fr.x) * (oy ? fr.y : 1 - fr.y) * (oz ? fr.z : 1 - fr.z);
            sum = sum + l * w, ws += w;
        }
        return ws > 1e-4f ? sum * (1.0f / ws) : V3{0, 0, 0};
    };

    // 3. the cones' volumes. C0: the game's density (whole cells + the face spread on levels 0-1). C1: per cell, the share of
    // its brick's columns along each axis that hold a surface, and (premultiplied by it) the light of the sides facing a cone
    // travelling along +x, -x, +y, -y, +z, -z
    const size_t VC = (size_t)128 * 64 * 128;
    std::vector<std::vector<float>> dens(6, std::vector<float>(VC, 0.0f));
    struct ACell
    {
        float a[3];
        V3 l[6];
    };
    std::vector<std::vector<ACell>> an(6, std::vector<ACell>(VC, ACell{{0, 0, 0}, {}}));
    parallel(6, [&](size_t Ls) {
        const int L = (int)Ls;
        const VLevel& v = g_vox[L];
        auto occ = [&](int x, int y, int z) {
            return x >= 0 && y >= 0 && z >= 0 && x < v.nx && y < v.ny && z < v.nz && v.occ[v.id(x, y, z)] ? 1.0f : 0.0f;
        };
        const float spread = L < 2 ? 0.25f : 0.0f;
        for (int z = 0; z < v.nz; ++z)
            for (int y = 0; y < v.ny; ++y)
                for (int x = 0; x < v.nx; ++x)
                {
                    float faces = occ(x + 1, y, z) + occ(x - 1, y, z) + occ(x, y + 1, z) + occ(x, y - 1, z) + occ(x, y, z + 1) + occ(x, y, z - 1);
                    dens[L][v.id(x, y, z)] = std::min(1.0f, occ(x, y, z) + spread * faces);
                }
        static const V3 kDir[6] = {{1, 0, 0}, {-1, 0, 0}, {0, 1, 0}, {0, -1, 0}, {0, 0, 1}, {0, 0, -1}};
        for (const auto& kv : v.data)
        {
            const VCell& c = kv.second;
            ACell& o = an[L][kv.first];
            const uint64_t sb = c.sub ? c.sub : ~0ull;
            for (int ax = 0; ax < 3; ++ax)
            {
                int cols = 0;
                for (int u = 0; u < 4; ++u)
                    for (int w2 = 0; w2 < 4; ++w2)
                    {
                        bool any = false;
                        for (int s = 0; s < 4 && !any; ++s)
                        {
                            int bx = ax == 0 ? s : u, by = ax == 1 ? s : (ax == 0 ? u : w2), bz = ax == 2 ? s : w2;
                            any = (sb >> ((bz * 4 + by) * 4 + bx) & 1ull) != 0;
                        }
                        cols += any;
                    }
                o.a[ax] = (cols / 16.0f) * (c.op < 0.99f ? c.op : 1.0f);
            }
            for (int k = 0; k < 6; ++k)
            {
                V3 sum{0, 0, 0}, all{0, 0, 0};
                float ws = 0.0f, wa = 0.0f;
                for (int f = 0; f < 6; ++f)
                {
                    int j = sideOf(L, kv.first, f);
                    if (j < 0)
                        continue;
                    V3 nn{c.nrm[f][0], c.nrm[f][1], c.nrm[f][2]};
                    nn = dot(nn, nn) > 1e-12f ? norm(nn) : V3{0, 1, 0};
                    float w = c.w[f] * std::max(0.0f, -dot(nn, kDir[k]));
                    sum = sum + Lo[j] * w, ws += w;
                    all = all + Lo[j] * c.w[f], wa += c.w[f];
                }
                V3 lv = ws > 0.0f ? sum * (1.0f / ws) : (wa > 0.0f ? all * (1.0f / wa) : V3{0, 0, 0});
                o.l[k] = lv * o.a[k / 2];
            }
        }
    });
    // VgSample's level choice: the finest level whose cell is at least minCell, with the point half a cell inside it
    auto pickLevel = [&](V3 p, float minCell, V3& g) {
        for (int L = 0; L < 6; ++L)
        {
            const VLevel& v = g_vox[L];
            if (v.cell < minCell && L < 5)
                continue;
            g = (p - v.org) * (1.0f / v.cell);
            if (g.x >= 0.5f && g.y >= 0.5f && g.z >= 0.5f && g.x <= v.nx - 0.5f && g.y <= v.ny - 0.5f && g.z <= v.nz - 0.5f)
                return L;
        }
        return -1;
    };
    auto cone0 = [&](V3 p0, V3 dir, float startCell) {
        float T = 1.0f, t = startCell;
        V3 Lsum{0, 0, 0};
        for (int s = 0; s < 40 && t < reach && T > 0.03f; ++s)
        {
            float r = std::max(startCell * 0.5f, t * 0.577f);
            V3 p = p0 + dir * t, g;
            int L = pickLevel(p, r, g);
            if (L < 0)
                break;
            const VLevel& v = g_vox[L];
            V3 q = g - V3{0.5f, 0.5f, 0.5f};
            int x0 = (int)std::floor(q.x), y0 = (int)std::floor(q.y), z0 = (int)std::floor(q.z);
            V3 fr{q.x - x0, q.y - y0, q.z - z0};
            float d = 0.0f;
            for (int i = 0; i < 8; ++i)
            {
                int ox = i & 1, oy = (i >> 1) & 1, oz = i >> 2;
                int cx = std::min(std::max(x0 + ox, 0), v.nx - 1), cy = std::min(std::max(y0 + oy, 0), v.ny - 1);
                int cz = std::min(std::max(z0 + oz, 0), v.nz - 1);
                d += dens[L][v.id(cx, cy, cz)] * (ox ? fr.x : 1 - fr.x) * (oy ? fr.y : 1 - fr.y) * (oz ? fr.z : 1 - fr.z);
            }
            float ds = std::max(v.cell * 0.8f, r);
            float a = 1.0f - std::exp(-3.0f * d * ds);
            if (a > 1e-3f)
            {
                Lsum = Lsum + litSmooth(L, p) * (T * a);
                T *= 1.0f - a;
            }
            t += ds;
        }
        return Lsum + skyRad(dir) * T;
    };
    auto cone1 = [&](V3 p0, V3 dir, float startCell) {
        float T = 1.0f, t = startCell;
        V3 Lsum{0, 0, 0};
        const float w2[3] = {dir.x * dir.x, dir.y * dir.y, dir.z * dir.z};
        const int kk[3] = {dir.x >= 0 ? 0 : 1, dir.y >= 0 ? 2 : 3, dir.z >= 0 ? 4 : 5};
        for (int s = 0; s < 64 && t < reach && T > 0.03f; ++s)
        {
            float r = std::max(startCell * 0.5f, t * 0.577f);
            V3 p = p0 + dir * t, g;
            int L = pickLevel(p, r, g);
            if (L < 0)
                break;
            const VLevel& v = g_vox[L];
            V3 q = g - V3{0.5f, 0.5f, 0.5f};
            int x0 = (int)std::floor(q.x), y0 = (int)std::floor(q.y), z0 = (int)std::floor(q.z);
            V3 fr{q.x - x0, q.y - y0, q.z - z0};
            float a = 0.0f;
            V3 lp{0, 0, 0};
            for (int i = 0; i < 8; ++i)
            {
                int ox = i & 1, oy = (i >> 1) & 1, oz = i >> 2;
                int cx = std::min(std::max(x0 + ox, 0), v.nx - 1), cy = std::min(std::max(y0 + oy, 0), v.ny - 1);
                int cz = std::min(std::max(z0 + oz, 0), v.nz - 1);
                const ACell& c = an[L][v.id(cx, cy, cz)];
                float w = (ox ? fr.x : 1 - fr.x) * (oy ? fr.y : 1 - fr.y) * (oz ? fr.z : 1 - fr.z);
                for (int ax = 0; ax < 3; ++ax)
                {
                    a += w * w2[ax] * c.a[ax];
                    lp = lp + c.l[kk[ax]] * (w * w2[ax]);
                }
            }
            float ds = std::max(v.cell * 0.8f, r);
            if (a > 1e-4f)
            {
                float as = 1.0f - std::pow(std::max(1.0f - std::min(a, 1.0f), 0.0f), ds / v.cell);
                Lsum = Lsum + lp * (T * as / a);
                T *= 1.0f - as;
            }
            t += ds;
        }
        return Lsum + skyRad(dir) * T;
    };

    // 4. per pixel
    std::vector<float> oR((size_t)W * H * 3, 0.0f), oR2(oR.size(), 0.0f), oC0(oR.size(), 0.0f), oC1(oR.size(), 0.0f),
        oCa(oR.size(), 0.0f), oVis(oR.size(), 0.0f);
    std::atomic<int> rowsDone{0};
    parallel((size_t)H, [&](size_t yy) {
        const int y = (int)yy;
        for (int x = 0; x < W; ++x)
        {
            size_t i = (size_t)y * W + x;
            V3 n{g_nrm[i * 3], g_nrm[i * 3 + 1], g_nrm[i * 3 + 2]};
            V3 gn{g_gnrm[i * 3], g_gnrm[i * 3 + 1], g_gnrm[i * 3 + 2]};
            if (dot(n, n) < 0.5f || dot(gn, gn) < 0.5f)
                continue;
            n = norm(n), gn = norm(gn);
            V3 p{g_pos[i * 3], g_pos[i * 3 + 1], g_pos[i * 3 + 2]};
            float dist = std::sqrt(dot(p, p));
            int lv = 0;
            while (lv < 5 && !g_vox[lv].inside(p))
                ++lv;
            V3 pv = p + gn * (startCells(lv) * g_vox[lv].cell);
            V3 o = p + gn * (g_biasAbs + g_biasRel * dist);
            float tmin0 = 0.02f + 0.002f * dist;
            Rng rng{(uint64_t)seed * 0x9E3779B97F4A7C15ull ^ (i * 0xBF58476D1CE4E5B9ull)};
            V3 aR{0, 0, 0}, aR2{0, 0, 0}, aCt{0, 0, 0};
            int sky = 0, nContact = 0, nHit = 0;
            double hd = 0.0;
            for (int s = 0; s < rays; ++s)
            {
                V3 d = cosDir(n, rng);
                if (dot(d, gn) <= 0.0f)
                    d = norm(d - gn * (2.0f * dot(d, gn)));
                if (contact > 0.0f)
                {
                    float tc;
                    int hc = trace(o, d, contact, tc, false, tmin0);
                    if (hc >= 0)
                    {
                        // the voxel side at the contact hit, facing the ray
                        V3 hp = o + d * tc;
                        int L = 0;
                        while (L < 5 && !g_vox[L].inside(hp))
                            ++L;
                        const VLevel& v = g_vox[L];
                        V3 g = (hp - v.org) * (1.0f / v.cell);
                        uint32_t id = v.id(std::min(std::max((int)g.x, 0), v.nx - 1), std::min(std::max((int)g.y, 0), v.ny - 1),
                                           std::min(std::max((int)g.z, 0), v.nz - 1));
                        V3 lc{0, 0, 0};
                        auto it = v.data.find(id);
                        if (it != v.data.end())
                        {
                            int best = -1;
                            float bw = 0.0f;
                            for (int f = 0; f < 6; ++f)
                            {
                                V3 nk{it->second.nrm[f][0], it->second.nrm[f][1], it->second.nrm[f][2]};
                                float w = it->second.w[f] * std::max(0.0f, -dot(nk, d) / std::sqrt(std::max(dot(nk, nk), 1e-12f)));
                                if (w > bw)
                                    bw = w, best = f;
                            }
                            int j = best >= 0 ? sideOf(L, id, best) : -1;
                            if (j >= 0)
                                lc = Lo[j];
                        }
                        aR = aR + lc, aR2 = aR2 + lc, aCt = aCt + lc;
                        ++nContact;
                        continue;
                    }
                }
                VHit h;
                if (!vtrace(pv, d, 1e5f, h, (uint64_t)i * 977u + (uint64_t)s, true))
                {
                    V3 e = skyRad(d);
                    aR = aR + e, aR2 = aR2 + e;
                    ++sky;
                    continue;
                }
                ++nHit, hd += h.t;
                if (h.back)
                    continue;
                int j = sideOf(h.L, h.id, h.face);
                if (j >= 0)
                    aR = aR + Lo[j];
                aR2 = aR2 + litSmooth(h.L, h.p);
            }
            const float k = kPi / rays;
            V3 eR = aR * k, eR2 = aR2 * k;
            // cones (voxel_gi_cs.hlsl): one along the normal (weight 1/4) + five at 60 degrees (3/20 each), from one cell out
            float cell = g_vox[5].cell;   // VgCellAt: the finest level holding the point one cell inside its edge
            for (int L = 0; L < 6; ++L)
            {
                const VLevel& v = g_vox[L];
                V3 g = (p - v.org) * (1.0f / v.cell);
                if (g.x >= 1.0f && g.y >= 1.0f && g.z >= 1.0f && g.x <= v.nx - 1.0f && g.y <= v.ny - 1.0f && g.z <= v.nz - 1.0f)
                {
                    cell = v.cell;
                    break;
                }
            }
            V3 p0 = p + n * cell;
            V3 up = std::fabs(n.y) < 0.95f ? V3{0, 1, 0} : V3{1, 0, 0};
            V3 tt = norm(cross(up, n)), bb = cross(n, tt);
            V3 c0 = cone0(p0, n, cell) * 0.25f, c1 = cone1(p0, n, cell) * 0.25f;
            for (int q = 0; q < 5; ++q)
            {
                float ph = q * (6.2831853f / 5.0f);
                V3 dq = norm(n * 0.5f + (tt * std::cos(ph) + bb * std::sin(ph)) * 0.866f);
                c0 = c0 + cone0(p0, dq, cell) * 0.15f;
                c1 = c1 + cone1(p0, dq, cell) * 0.15f;
            }
            // the surface cache: the sides' own ambient at the pixel, ambient-cube by the normal (n.x^2 of the +x / -x side ...),
            // trilinear over the 8 nearest cells of the finest level, only sides that hold a surface
            V3 eCache{0, 0, 0};
            const int gs = side2 ? 2 : 1;   // the cache's grid: cells, or 2 x 2 x 2 blocks
            for (int L = lv; L < 6; ++L)
            {
                const VLevel& v = g_vox[L];
                const int gnx = v.nx / gs, gny = v.ny / gs, gnz = v.nz / gs;
                V3 q = (p - v.org) * (1.0f / (v.cell * gs)) - V3{0.5f, 0.5f, 0.5f};
                int x0 = (int)std::floor(q.x), y0 = (int)std::floor(q.y), z0 = (int)std::floor(q.z);
                V3 fr{q.x - x0, q.y - y0, q.z - z0}, sum{0, 0, 0};
                float ws = 0.0f;
                const float n2[3] = {n.x * n.x, n.y * n.y, n.z * n.z};
                const int fc[3] = {n.x >= 0 ? 0 : 1, n.y >= 0 ? 2 : 3, n.z >= 0 ? 4 : 5};
                for (int c8 = 0; c8 < 8; ++c8)
                {
                    int ox = c8 & 1, oy = (c8 >> 1) & 1, oz = c8 >> 2;
                    int cx = x0 + ox, cy = y0 + oy, cz = z0 + oz;
                    if (cx < 0 || cy < 0 || cz < 0 || cx >= gnx || cy >= gny || cz >= gnz)
                        continue;
                    float wt = (ox ? fr.x : 1 - fr.x) * (oy ? fr.y : 1 - fr.y) * (oz ? fr.z : 1 - fr.z);
                    const uint32_t cid = v.id(cx * gs, cy * gs, cz * gs);   // a cell of the block (sideOf maps it to the block)
                    for (int ax = 0; ax < 3; ++ax)
                    {
                        int j = n2[ax] > 1e-4f ? sideOf(L, cid, fc[ax]) : -1;
                        if (j >= 0)
                            sum = sum + Ei[j] * (wt * n2[ax]), ws += wt * n2[ax];
                    }
                }
                if (ws > 1e-3f)
                {
                    eCache = sum * (1.0f / ws);
                    break;
                }
            }
            // with a contact band: the cones and the cache only for the share of directions the band left open
            const float open = 1.0f - (float)nContact / rays;
            V3 eC0 = c0 * (kPi * open) + aCt * k, eC1 = c1 * (kPi * open) + aCt * k, eCa = eCache * open + aCt * k;
            float* w4[5] = {&oR[i * 3], &oR2[i * 3], &oC0[i * 3], &oC1[i * 3], &oCa[i * 3]};
            V3 v4[5] = {eR, eR2, eC0, eC1, eCa};
            for (int m = 0; m < 5; ++m)
                w4[m][0] = v4[m].x, w4[m][1] = v4[m].y, w4[m][2] = v4[m].z;
            oVis[i * 3] = (float)sky / rays, oVis[i * 3 + 1] = (float)nContact / rays, oVis[i * 3 + 2] = nHit ? (float)(hd / nHit) : -1.0f;
        }
        int d = ++rowsDone;
        if (d % 54 == 0)
        {
            printf("  %d / %d rows\n", d, H);
            fflush(stdout);
        }
    });
    auto save = [&](const char* name, const std::vector<float>& v) {
        FILE* f = fopen((out + name).c_str(), "wb");
        if (f)
            fwrite(v.data(), sizeof(float), v.size(), f), fclose(f);
    };
    save("vg_rays.bin", oR);
    save("vg_rays_c2.bin", oR2);
    save("vg_cone0.bin", oC0);
    save("vg_cone1.bin", oC1);
    save("vg_cache.bin", oCa);
    save("vg_vis.bin", oVis);
    FILE* f = fopen((out + "vg_info.txt").c_str(), "w");
    if (f)
    {
        fprintf(f, "world %s\nsky %s\nrays %d\npasses %d\nside_rays %d\nreach %.3f\ncontact %.3f\nsides %zu\nside2 %d\n",
                today ? "today" : "v2", g_skyAsMap ? "map" : "radiance", rays, passes, sideRays, reach, contact, sides.size(), side2 ? 1 : 0);
        fclose(f);
    }
    printf("DONE_VOXGI\n");
    return 0;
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
    g_inDir = in;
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
    // ADR-0061 X2: REF_LAMP=i keeps only lamp i of params.txt (its own shadow per pixel), REF_LAMP_NOSHADOW=1 its light
    // without shadow rays
    if (const char* li = getenv("REF_LAMP"))
    {
        const int k = atoi(li);
        if (k >= 0 && k < (int)g_lamps.size())
        {
            const Lamp keep = g_lamps[(size_t)k];
            g_lamps.assign(1, keep);
        }
    }
    g_lampNoShadow = getenv("REF_LAMP_NOSHADOW") && atoi(getenv("REF_LAMP_NOSHADOW")) != 0;
    g_sunDir = norm(g_sunDir);
    std::vector<float> tris, alb;
    if (!readRaw(in + "tris.bin", tris, (size_t)ntri * 9) || !readRaw(in + "tri_alb.bin", alb, (size_t)ntri * 3) ||
        !readRaw(in + "tri_op.bin", g_triOp, (size_t)ntri) ||
        !readRaw(in + (getenv("REF_POS") ? getenv("REF_POS") : "px_pos.bin"), g_pos, (size_t)W * H * 3) ||
        !readRaw(in + "px_nrm.bin", g_nrm, (size_t)W * H * 3) ||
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
    // REF_POS: another position file in ref_in; REF_MASK: a W x H byte file in ref_in, only the pixels it marks are traced (the
    // rest stay 0); REF_UNBURY=1: a pixel's first ray segment goes on past a back face it meets within 25 cm + 2 % of the
    // distance (tools/ref_unbury.py): the pixel lies just behind a surface the rays see but the screen does not (the ground
    // of the mod's relief drawn under the triangles; the shadow pass's own copies of things: a drawer drawn open, closed in
    // the shadow pass). Without it those rays read the pixel dark at once. Which side is the front: camera rays to visible
    // pixels decide (the majority sign of d . (e1 x e2) where they land on their pixel)
    const bool unbury = getenv("REF_UNBURY") && atoi(getenv("REF_UNBURY")) != 0;
    const char* probeSp = getenv("REF_PROBES");   // probe GI prototype (probeMode above): needs the front side too
    float frontSign = 1.0f;
    if (unbury || probeSp || getenv("REF_AO") || getenv("REF_VOXGI"))
    {
        double acc = 0.0;
        int n = 0;
        for (size_t i = 0; i < (size_t)W * H; i += 37)
        {
            V3 p{g_pos[i * 3], g_pos[i * 3 + 1], g_pos[i * 3 + 2]};
            V3 nn{g_nrm[i * 3], g_nrm[i * 3 + 1], g_nrm[i * 3 + 2]};
            float len = std::sqrt(dot(p, p));
            if (dot(nn, nn) < 0.5f || len < 0.2f)
                continue;
            V3 d = p * (1.0f / len);
            float t;
            int h = trace(V3{0, 0, 0}, d, len + 1.0f, t, false, 0.05f);
            if (h < 0 || std::fabs(t - len) > 0.05f + 0.01f * len || g_triOp[h] < 0.99f)
                continue;
            acc += dot(d, cross(g_tri[h].e1, g_tri[h].e2)) > 0.0f ? 1.0 : -1.0;
            ++n;
        }
        frontSign = acc >= 0.0 ? 1.0f : -1.0f;
        printf("unbury: camera rays to %d pixels: the front is where d . (e1 x e2) %s 0 (%.0f %% agree)\n", n,
               frontSign > 0 ? ">" : "<", n ? 50.0 * (1.0 + std::fabs(acc) / n) : 0.0);
    }
    if (probeSp)
        return probeMode(out, (float)atof(probeSp), spp, bounces, seed, frontSign);
    if (const char* aoR = getenv("REF_AO"))
        return aoMode(out, aoR, spp, seed, frontSign);
    if (getenv("REF_VOXGI"))
        return voxGiMode(out, spp, bounces, seed, frontSign);
    std::vector<unsigned char> mask;
    if (const char* mk = getenv("REF_MASK"))
    {
        FILE* mf = fopen((in + mk).c_str(), "rb");
        mask.assign((size_t)W * H, 0);
        if (!mf || fread(mask.data(), 1, mask.size(), mf) != mask.size())
        {
            printf("bad REF_MASK %s\n", mk);
            return 1;
        }
        fclose(mf);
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
                if (!mask.empty() && mask[i] == 0)
                    continue;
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
                        for (int rr = 0; unbury && b == 0 && rr < 2 && h >= 0 && t < 0.25f + 0.02f * dist; ++rr)
                        {
                            const bool back = (dot(d, cross(g_tri[h].e1, g_tri[h].e2)) > 0.0f) != (frontSign > 0.0f);
                            if (!back || g_triOp[h] < 0.99f)
                                break;
                            float t2;
                            h = trace(ro, d, 1e5f, t2, false, t + 0.002f + 0.0005f * dist);
                            t = t2;
                        }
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
