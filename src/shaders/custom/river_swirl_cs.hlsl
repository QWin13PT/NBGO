// River v3 swirling flow (ADR-0037 amendment 27; human 2026-10-18: "try ninjalive swirling flow"). The steady solve
// (river_sim_cs.hlsl) gives a current that never changes, so nothing swirls. Grid fluids like FluidNinja carry the velocity
// along with itself every frame; this pass does that for a PERTURBATION u' of the steady current U, on the same toroidal
// 256 x 256 x 0.5 m window, and writes U + u' back into the flow texture every later pass reads (waves, ripples, foam,
// wakes, surface map, the river surface shader). u' = 0 gives exactly the steady current.
//
// Grid: staggered (MAC). Per cell c the state holds x = u'_x on its +x face (between c and c + (1, 0)), y = u'_z on its +z
// face, z = the shedding clock, w = the stamp of the 256-cell world tile (a texel that wrapped in reads as still water).
// A face is open when both cells are water (geom.x > 0) and in the window. Prototype and reference: tests/river_swirl_ref.py.
//
// Passes (dispatched by mgsvcs_river.h right after vel_main, all 256 x 256):
//   base_main   Ub = the steady current smoothed over 3 x 3 water cells (the swirl feeds on it: the steady solve's bank taper
//               drops to almost still within one cell, which the shear term would turn into a cell-sized zigzag); vortex
//               shedding at rocks (KIND_OBSTACLE): a water cell beside a rock, on its left or right along the current, releases
//               eddies of that side's spin in pulses, the two sides half a cycle apart at f = St |U| / D (D = rock width,
//               scanned); its own clock (no jumps when the current changes), started from a per-rock phase
//   face_main   the total and the base current on the faces; closed faces take their open neighbours' value (slip walls)
//   adv_main    the current carries itself (clamped Catmull-Rom), minus what the base alone would do (U is not a solution of
//               the full equations, so carrying it would push it around for ever), plus the shed eddies (stream function
//               at the cell corners -> face velocities: divergence free)
//   curl_main   spin of u' per cell
//   conf_main   viscosity, vorticity confinement of u' (gives back the spin the grid blurs away; Fedkiw et al. 2001), bed
//               friction (fades over tau x depth / 0.3 m), swirl cap (frac x local current + 0.15 m/s)
//   div_main    divergence of the discharge perturbation H u' (+ resets the pressure of texels that wrapped in)
//   gs_main     one red-black SOR half sweep of div(H grad p) = div(H u') (warm start, K x 2 per frame)
//   fin_main    u' -= grad p -> the state (u2); cell velocity U + face average of u' (speed cap) -> u0
//   out_main    eddy cores dip (rotating water is pushed outwards: Q criterion x L^2 / 2g, blurred 3 x 3) -> the flow
//               texture: xy velocity, z Bernoulli + dip, w Froude number
#define RIVER_NO_TERRAIN
#define RIVER_NO_MAP
#include "river_common.hlsli"

cbuffer cRiverSwirl : register(b10)
{
    float4 s0;   // x shedding strength (0 = off), y friction time tau (s, at 0.3 m depth), z vorticity confinement, w viscosity (m^2/s)
    float4 s1;   // x swirl cap (fraction of the local current), y eddy-core dip gain (x r2.z), z Strouhal number, w eddy size (blob gain)
};

Texture2D<float4> g_geomIn : register(t2);     // x depth H (0 = not water), y kind, zw authored flow
Texture2D<float4> g_steadyIn : register(t6);   // copy of vel_main's flow: xy velocity, z Bernoulli, w Froude
Texture2D<float4> g_statePrev : register(t7);  // last frame's state (see above)
Texture2D<float4> g_baseIn : register(t8);     // base_main: xy Ub, z shed source, w clock (-1 = not a source)
Texture2D<float4> g_faceIn : register(t9);     // face_main: x TX, y TZ (total), z BX, w BZ (base), slipped
Texture2D<float2> g_midIn : register(t10);     // adv_main / conf_main: xy face perturbation
Texture2D<float> g_vortIn : register(t11);     // curl_main
Texture2D<float> g_rhsIn : register(t12);      // div_main
Texture2D<float4> g_velIn : register(t13);     // fin_main: xy cell velocity

RWTexture2D<float4> g_out4 : register(u0);
RWTexture2D<float2> g_out2 : register(u0);
RWTexture2D<float> g_out1 : register(u0);
RWTexture2D<float> g_p : register(u1);
RWTexture2D<float4> g_stateOut : register(u2);   // fin_main

static const float kL = 1.0;   // eddy size used for the dip (m)

float SwirlStamp(int2 c)
{
    int2 tile = int2(floor(float2(c) / RN));
    return 1.0 + float((tile.x + 2048) * 4096 + (tile.y + 2048));   // exact in float32 (< 2^24)
}

// integer hash -> [0, 1) (tests/river_swirl_ref.py hash01)
float SwirlHash(int2 c)
{
    uint h = (uint)c.x * 73856093u ^ (uint)c.y * 19349663u;
    h = (h ^ (h >> 13)) * 1274126177u;
    h = h ^ (h >> 16);
    return float(h & 0xFFFFu) / 65536.0;
}

float4 GeomAt(int2 c, int2 lo)
{
    return InWindow(c, lo) ? g_geomIn.Load(int3(TexelOf(c), 0)) : float4(0, 0, 0, 0);
}

bool Water(int2 c, int2 lo)
{
    return GeomAt(c, lo).x > 0.0;
}

float DepthAt(int2 c, int2 lo)
{
    return max(GeomAt(c, lo).x, 0.0);
}

bool OpenX(int2 c, int2 lo)
{
    return Water(c, lo) && Water(c + int2(1, 0), lo);
}

bool OpenZ(int2 c, int2 lo)
{
    return Water(c, lo) && Water(c + int2(0, 1), lo);
}

// last frame's face perturbation of cell c (0 if the texel wrapped in since)
float2 PertPrev(int2 c, int2 lo)
{
    if (!InWindow(c, lo))
    {
        return 0.0;
    }
    float4 s = g_statePrev.Load(int3(TexelOf(c), 0));
    return abs(s.w - SwirlStamp(c)) < 0.5 ? s.xy : float2(0.0, 0.0);
}

float2 SteadyU(int2 c, int2 lo)
{
    return Water(c, lo) ? g_steadyIn.Load(int3(TexelOf(c), 0)).xy : float2(0.0, 0.0);
}

float2 BaseU(int2 c, int2 lo)
{
    return InWindow(c, lo) ? g_baseIn.Load(int3(TexelOf(c), 0)).xy : float2(0.0, 0.0);
}

// ------------------------------------------------------------------ base_main
[numthreads(8, 8, 1)]
void base_main(uint3 id : SV_DispatchThreadID)
{
    int2 lo = WinLo();
    int2 c = WorldCell(int2(id.xy), lo);
    float2 ub = 0.0;
    float wsum = 0.0;
    [unroll]
    for (int j = -1; j <= 1; ++j)
    {
        [unroll]
        for (int i = -1; i <= 1; ++i)
        {
            int2 n = c + int2(i, j);
            if (Water(n, lo))
            {
                ub += g_steadyIn.Load(int3(TexelOf(n), 0)).xy;
                wsum += 1.0;
            }
        }
    }
    bool water = Water(c, lo);
    ub = water ? ub / max(wsum, 1.0) : float2(0.0, 0.0);

    float src = 0.0;
    float clock = -1.0;
    float sp = length(ub);
    if (water && sp > 0.2 && s0.x > 0.0)
    {
        float cnt = 0.0;
        float2 cen = 0.0;
        [unroll]
        for (int j2 = -1; j2 <= 1; ++j2)
        {
            [unroll]
            for (int i2 = -1; i2 <= 1; ++i2)
            {
                if (GeomAt(c + int2(i2, j2), lo).y == KIND_OBSTACLE)
                {
                    cnt += 1.0;
                    cen += float2(i2, j2);
                }
            }
        }
        float2 d = ub / sp;
        float2 nl = float2(-d.y, d.x);   // left of the current
        float2 r = -cen;                 // from the rock towards this cell
        float lat = dot(r, nl) / (length(r) + 1e-6);
        if (cnt > 0.0 && abs(lat) > 0.5)
        {
            float side = lat > 0.0 ? 1.0 : -1.0;
            float D = 0.0;
            bool inside = true;
            [loop]
            for (int k = 1; k <= 12; ++k)
            {
                int2 q = int2(round(float2(c) - side * nl * k));
                inside = inside && GeomAt(q, lo).y == KIND_OBSTACLE;
                D += inside ? 1.0 : 0.0;
            }
            D = max(D, 1.0) * r0.x;
            float4 st = g_statePrev.Load(int3(id.xy, 0));
            bool valid = abs(st.w - SwirlStamp(c)) < 0.5 && st.z >= 0.0;
            float ph;
            if (valid)
            {
                ph = st.z + s1.z * sp / D * r5.y;
            }
            else
            {
                // per-rock phase: hash of the rock's centre on a 2 m grid (both sides find about the same centre)
                float2 cc = (float2(c) + 0.5) * r0.x - side * nl * (0.5 * D + 0.5 * r0.x);
                ph = SwirlHash(int2(floor(cc / 2.0))) + (side > 0.0 ? 0.0 : 0.5);
            }
            clock = frac(ph);
            float g = max(sin(6.2831853 * clock), 0.0);
            src = -side * g * g * sp * sp * r0.x * s0.x;
        }
    }
    g_out4[id.xy] = float4(ub, src, clock);
}

// ------------------------------------------------------------------ face_main
// raw face values (closed: 0): x = total x-face, y = base x-face, z = total z-face, w = base z-face
float4 RawFaces(int2 c, int2 lo)
{
    float2 ub = BaseU(c, lo);
    float2 pp = PertPrev(c, lo);
    float4 r = 0.0;
    if (OpenX(c, lo))
    {
        float bx = 0.5 * (ub.x + BaseU(c + int2(1, 0), lo).x);
        r.xy = float2(bx + pp.x, bx);
    }
    if (OpenZ(c, lo))
    {
        float bz = 0.5 * (ub.y + BaseU(c + int2(0, 1), lo).y);
        r.zw = float2(bz + pp.y, bz);
    }
    return r;
}

[numthreads(8, 8, 1)]
void face_main(uint3 id : SV_DispatchThreadID)
{
    int2 lo = WinLo();
    int2 c = WorldCell(int2(id.xy), lo);
    float4 r = RawFaces(c, lo);
    bool ox = OpenX(c, lo), oz = OpenZ(c, lo);
    if (!ox || !oz)
    {
        // slip walls: a closed face takes the mean of its open same-kind neighbours (L R B T)
        static const int2 kN[4] = { int2(-1, 0), int2(1, 0), int2(0, -1), int2(0, 1) };
        float4 s = 0.0;
        float nx = 0.0, nz = 0.0;
        [unroll]
        for (int k = 0; k < 4; ++k)
        {
            int2 n = c + kN[k];
            float4 rn = RawFaces(n, lo);
            if (OpenX(n, lo))
            {
                s.xy += rn.xy;
                nx += 1.0;
            }
            if (OpenZ(n, lo))
            {
                s.zw += rn.zw;
                nz += 1.0;
            }
        }
        if (!ox)
        {
            r.xy = nx > 0.0 ? s.xy / nx : float2(0.0, 0.0);
        }
        if (!oz)
        {
            r.zw = nz > 0.0 ? s.zw / nz : float2(0.0, 0.0);
        }
    }
    // stored as (TX, TZ, BX, BZ)
    g_out4[id.xy] = float4(r.x, r.z, r.y, r.w);
}

// ------------------------------------------------------------------ adv_main
// cubic taps: clamped to the window (the reference clamps to its arrays)
float4 FaceAt(int2 c, int2 lo)
{
    int2 d = clamp(c - lo, int2(0, 0), int2(RN - 1, RN - 1));
    return g_faceIn.Load(int3(TexelOf(lo + d), 0));
}

// neighbour averages: 0 outside the window
float4 FaceAt0(int2 c, int2 lo)
{
    return InWindow(c, lo) ? g_faceIn.Load(int3(TexelOf(c), 0)) : float4(0, 0, 0, 0);
}

float4 CatRom(float f)
{
    float f2 = f * f, f3 = f2 * f;
    return float4(-0.5 * f3 + f2 - 0.5 * f, 1.5 * f3 - 2.5 * f2 + 1.0, -1.5 * f3 + 2.0 * f2 + 0.5 * f, 0.5 * f3 - 0.5 * f2);
}

// channel ch of the face texture at fractional cell position p (window cells): Catmull-Rom over 4 x 4, clamped to the 2 x 2
float FaceCubic(float2 p, int ch, int2 lo)
{
    float2 q = clamp(p, float2(lo), float2(lo) + (RN - 1.001));
    int2 i0 = int2(floor(q));
    float2 f = q - float2(i0);
    float4 wx = CatRom(f.x), wy = CatRom(f.y);
    float acc = 0.0;
    float mn = 1e9, mx = -1e9;
    [unroll]
    for (int j = 0; j < 4; ++j)
    {
        float row = 0.0;
        [unroll]
        for (int i = 0; i < 4; ++i)
        {
            float v = FaceAt(i0 + int2(i - 1, j - 1), lo)[ch];
            row += wx[i] * v;
            if (i >= 1 && i <= 2 && j >= 1 && j <= 2)
            {
                mn = min(mn, v);
                mx = max(mx, v);
            }
        }
        acc += wy[j] * row;
    }
    return clamp(acc, mn, mx);
}

float ShedAt(int2 c, int2 lo)
{
    return InWindow(c, lo) ? g_baseIn.Load(int3(TexelOf(c), 0)).z : 0.0;
}

[numthreads(8, 8, 1)]
void adv_main(uint3 id : SV_DispatchThreadID)
{
    int2 lo = WinLo();
    int2 c = WorldCell(int2(id.xy), lo);
    float dts = r5.y / r0.x;
    float2 outv = 0.0;
    bool ox = OpenX(c, lo), oz = OpenZ(c, lo);
    if (ox)
    {
        float4 f0 = FaceAt0(c, lo);
        float4 f1 = FaceAt0(c + int2(1, 0), lo), f2 = FaceAt0(c + int2(0, -1), lo), f3 = FaceAt0(c + int2(1, -1), lo);
        float zt = 0.25 * (f0.y + f1.y + f2.y + f3.y);
        float zb = 0.25 * (f0.w + f1.w + f2.w + f3.w);
        float at = FaceCubic(float2(c) - float2(f0.x, zt) * dts, 0, lo);
        float ab = FaceCubic(float2(c) - float2(f0.z, zb) * dts, 2, lo);
        outv.x = at - ab;
    }
    if (oz)
    {
        float4 f0 = FaceAt0(c, lo);
        float4 f1 = FaceAt0(c + int2(-1, 0), lo), f2 = FaceAt0(c + int2(0, 1), lo), f3 = FaceAt0(c + int2(-1, 1), lo);
        float xt = 0.25 * (f0.x + f1.x + f2.x + f3.x);
        float xb = 0.25 * (f0.z + f1.z + f2.z + f3.z);
        float at = FaceCubic(float2(c) - float2(xt, f0.y) * dts, 1, lo);
        float ab = FaceCubic(float2(c) - float2(xb, f0.w) * dts, 3, lo);
        outv.y = at - ab;
    }
    if ((ox || oz) && s0.x > 0.0)
    {
        // shed eddies: sources s (5 x 5 round c) -> corner stream function (4 cells round each corner, then [1 2 1]^2), whose
        // differences give divergence-free face velocities. psi[a][b] = corner at c + (a - 1, b - 1) (its +x+z corner).
        float sp5[5][5];
        [unroll]
        for (int j = 0; j < 5; ++j)
        {
            [unroll]
            for (int i = 0; i < 5; ++i)
            {
                sp5[j][i] = ShedAt(c + int2(i - 2, j - 2), lo);
            }
        }
        float cs4[4][4];   // corner sums at offsets -2..1
        [unroll]
        for (int j3 = 0; j3 < 4; ++j3)
        {
            [unroll]
            for (int i3 = 0; i3 < 4; ++i3)
            {
                cs4[j3][i3] = 0.25 * (sp5[j3][i3] + sp5[j3][i3 + 1] + sp5[j3 + 1][i3] + sp5[j3 + 1][i3 + 1]);
            }
        }
        static const float kW[3] = { 0.25, 0.5, 0.25 };
        float psi00 = 0.0, psiZm = 0.0, psiXm = 0.0;   // corners of c, c - z, c - x
        [unroll]
        for (int b = -1; b <= 1; ++b)
        {
            [unroll]
            for (int a = -1; a <= 1; ++a)
            {
                float w = kW[a + 1] * kW[b + 1];
                psi00 += w * cs4[b + 2][a + 2];
                psiZm += w * cs4[b + 1][a + 2];
                psiXm += w * cs4[b + 2][a + 1];
            }
        }
        float g = r5.y * s1.w / r0.x;
        if (ox)
        {
            outv.x += g * (psi00 - psiZm);
        }
        if (oz)
        {
            outv.y -= g * (psi00 - psiXm);
        }
    }
    g_out2[id.xy] = outv;
}

// ------------------------------------------------------------------ curl_main
float2 MidAt(int2 c, int2 lo)
{
    return InWindow(c, lo) ? g_midIn.Load(int3(TexelOf(c), 0)) : float2(0.0, 0.0);
}

// perturbation velocity at the cell centre (0 outside the water)
float2 PertCell(int2 c, int2 lo)
{
    if (!Water(c, lo))
    {
        return 0.0;
    }
    return float2(0.5 * (MidAt(c, lo).x + MidAt(c + int2(-1, 0), lo).x), 0.5 * (MidAt(c, lo).y + MidAt(c + int2(0, -1), lo).y));
}

[numthreads(8, 8, 1)]
void curl_main(uint3 id : SV_DispatchThreadID)
{
    int2 lo = WinLo();
    int2 c = WorldCell(int2(id.xy), lo);
    float w = 0.0;
    if (Water(c, lo))
    {
        float dvdx = (PertCell(c + int2(1, 0), lo).y - PertCell(c + int2(-1, 0), lo).y) / (2.0 * r0.x);
        float dudz = (PertCell(c + int2(0, 1), lo).x - PertCell(c + int2(0, -1), lo).x) / (2.0 * r0.x);
        w = dvdx - dudz;
    }
    g_out1[id.xy] = w;
}

// ------------------------------------------------------------------ conf_main
float VortAt(int2 c, int2 lo)
{
    return InWindow(c, lo) ? g_vortIn.Load(int3(TexelOf(c), 0)) : 0.0;
}

// confinement force at a cell centre (0 outside the water)
float2 ConfForce(int2 c, int2 lo)
{
    if (!Water(c, lo))
    {
        return 0.0;
    }
    float w = VortAt(c, lo);
    float gx = (abs(VortAt(c + int2(1, 0), lo)) - abs(VortAt(c + int2(-1, 0), lo))) / (2.0 * r0.x);
    float gz = (abs(VortAt(c + int2(0, 1), lo)) - abs(VortAt(c + int2(0, -1), lo))) / (2.0 * r0.x);
    float gl = sqrt(gx * gx + gz * gz) + 1e-6;
    return float2(gz / gl, -gx / gl) * w * s0.z * r0.x;
}

[numthreads(8, 8, 1)]
void conf_main(uint3 id : SV_DispatchThreadID)
{
    int2 lo = WinLo();
    int2 c = WorldCell(int2(id.xy), lo);
    bool ox = OpenX(c, lo), oz = OpenZ(c, lo);
    float2 outv = 0.0;
    if (ox || oz)
    {
        static const int2 kN[4] = { int2(-1, 0), int2(1, 0), int2(0, -1), int2(0, 1) };
        float a = min(s0.w * r5.y / (r0.x * r0.x), 0.2);
        float2 m = MidAt(c, lo);
        float2 lap = 0.0;
        [unroll]
        for (int k = 0; k < 4; ++k)
        {
            int2 n = c + kN[k];
            float2 mn = MidAt(n, lo);
            lap.x += OpenX(n, lo) ? mn.x - m.x : 0.0;
            lap.y += OpenZ(n, lo) ? mn.y - m.y : 0.0;
        }
        float2 v = m + a * lap;   // viscosity
        float2 fc = ConfForce(c, lo);
        float2 ub = BaseU(c, lo);
        if (ox)
        {
            float2 ubx = BaseU(c + int2(1, 0), lo);
            float hx = 0.5 * (DepthAt(c, lo) + DepthAt(c + int2(1, 0), lo));
            float x = v.x + r5.y * 0.5 * (fc.x + ConfForce(c + int2(1, 0), lo).x);
            x *= exp(-r5.y / (s0.y * clamp(hx / 0.3, 0.15, 1.5)));
            float cap = s1.x * length(0.5 * (ub + ubx)) + 0.15;
            outv.x = clamp(x, -cap, cap);
        }
        if (oz)
        {
            float2 ubz = BaseU(c + int2(0, 1), lo);
            float hz = 0.5 * (DepthAt(c, lo) + DepthAt(c + int2(0, 1), lo));
            float z = v.y + r5.y * 0.5 * (fc.y + ConfForce(c + int2(0, 1), lo).y);
            z *= exp(-r5.y / (s0.y * clamp(hz / 0.3, 0.15, 1.5)));
            float cap = s1.x * length(0.5 * (ub + ubz)) + 0.15;
            outv.y = clamp(z, -cap, cap);
        }
    }
    g_out2[id.xy] = outv;
}

// ------------------------------------------------------------------ projection
float HX(int2 c, int2 lo)
{
    return OpenX(c, lo) ? 0.5 * (DepthAt(c, lo) + DepthAt(c + int2(1, 0), lo)) : 0.0;
}

float HZ(int2 c, int2 lo)
{
    return OpenZ(c, lo) ? 0.5 * (DepthAt(c, lo) + DepthAt(c + int2(0, 1), lo)) : 0.0;
}

[numthreads(8, 8, 1)]
void div_main(uint3 id : SV_DispatchThreadID)
{
    int2 lo = WinLo();
    int2 c = WorldCell(int2(id.xy), lo);
    float d = 0.0;
    if (Water(c, lo))
    {
        int2 l = c + int2(-1, 0), b = c + int2(0, -1);
        d = (HX(c, lo) * MidAt(c, lo).x - HX(l, lo) * MidAt(l, lo).x + HZ(c, lo) * MidAt(c, lo).y - HZ(b, lo) * MidAt(b, lo).y) * r0.x;
    }
    g_out1[id.xy] = d;
    // a texel that wrapped in starts from p = 0
    float4 st = g_statePrev.Load(int3(id.xy, 0));
    if (abs(st.w - SwirlStamp(c)) >= 0.5 || !Water(c, lo))
    {
        g_p[id.xy] = 0.0;
    }
}

float PAt(int2 c, int2 lo)
{
    return InWindow(c, lo) ? g_p[TexelOf(c)] : 0.0;
}

[numthreads(8, 8, 1)]
void gs_main(uint3 id : SV_DispatchThreadID)
{
    int2 lo = WinLo();
    int2 c = WorldCell(int2(id.xy), lo);
    if (((c.x + c.y) & 1) != (int)r0.w || !Water(c, lo))
    {
        return;
    }
    int2 l = c + int2(-1, 0), b = c + int2(0, -1);
    float hr = HX(c, lo), hl = HX(l, lo), ht = HZ(c, lo), hb = HZ(b, lo);
    float s = hr * PAt(c + int2(1, 0), lo) + hl * PAt(l, lo) + ht * PAt(c + int2(0, 1), lo) + hb * PAt(b, lo);
    float pn = (s - g_rhsIn.Load(int3(id.xy, 0))) / (hr + hl + ht + hb + r1.y * 0.3);
    g_p[id.xy] = g_p[id.xy] + r1.x * (pn - g_p[id.xy]);
}

// ------------------------------------------------------------------ fin_main
float2 Corrected(int2 c, int2 lo)
{
    float2 m = MidAt(c, lo);
    float pc = PAt(c, lo);
    return float2(OpenX(c, lo) ? m.x - (PAt(c + int2(1, 0), lo) - pc) / r0.x : 0.0,
                  OpenZ(c, lo) ? m.y - (PAt(c + int2(0, 1), lo) - pc) / r0.x : 0.0);
}

[numthreads(8, 8, 1)]
void fin_main(uint3 id : SV_DispatchThreadID)
{
    int2 lo = WinLo();
    int2 c = WorldCell(int2(id.xy), lo);
    float2 xz = Corrected(c, lo);
    float2 u = 0.0;
    if (Water(c, lo))
    {
        float2 du = float2(0.5 * (xz.x + Corrected(c + int2(-1, 0), lo).x), 0.5 * (xz.y + Corrected(c + int2(0, -1), lo).y));
        u = g_steadyIn.Load(int3(id.xy, 0)).xy + du;
        float sp = length(u);
        u = sp > r3.y ? u * (r3.y / sp) : u;
    }
    g_out4[id.xy] = float4(u, 0.0, 0.0);
    g_stateOut[id.xy] = float4(xz, g_baseIn.Load(int3(id.xy, 0)).w, SwirlStamp(c));
}

// ------------------------------------------------------------------ out_main
float2 VelAt(int2 c, int2 lo)
{
    return InWindow(c, lo) ? g_velIn.Load(int3(TexelOf(c), 0)).xy : float2(0.0, 0.0);
}

// rotation minus strain (Q criterion), positive where the water turns
float QAt(int2 c, int2 lo)
{
    if (!Water(c, lo))
    {
        return 0.0;
    }
    float2 ux1 = VelAt(c + int2(1, 0), lo), ux0 = VelAt(c + int2(-1, 0), lo);
    float2 uz1 = VelAt(c + int2(0, 1), lo), uz0 = VelAt(c + int2(0, -1), lo);
    float ux = (ux1.x - ux0.x) / (2.0 * r0.x), vx = (ux1.y - ux0.y) / (2.0 * r0.x);
    float uz = (uz1.x - uz0.x) / (2.0 * r0.x), vz = (uz1.y - uz0.y) / (2.0 * r0.x);
    float q = 0.5 * (0.5 * (vx - uz) * (vx - uz) - (ux * ux + vz * vz + 0.5 * (uz + vx) * (uz + vx)));
    return max(q, 0.0);
}

[numthreads(8, 8, 1)]
void out_main(uint3 id : SV_DispatchThreadID)
{
    int2 lo = WinLo();
    int2 c = WorldCell(int2(id.xy), lo);
    float4 st = g_steadyIn.Load(int3(id.xy, 0));
    float4 G = GeomAt(c, lo);
    if (G.x <= 0.0)
    {
        g_out4[id.xy] = st;   // not water: whatever vel_main wrote (zeros)
        return;
    }
    float qb = 0.0;
    [unroll]
    for (int j = -1; j <= 1; ++j)
    {
        [unroll]
        for (int i = -1; i <= 1; ++i)
        {
            qb += QAt(c + int2(i, j), lo);
        }
    }
    float dip = -(qb / 9.0) * kL * kL / (2.0 * r0.y);
    float2 u = VelAt(c, lo);
    float H = G.x;
    float bern = clamp(st.z + dip * r2.z * s1.y, -0.7 * H, 0.35);
    float Fr = length(u) / sqrt(r0.y * max(H, r0.z));
    g_out4[id.xy] = float4(u, bern, Fr);
}
