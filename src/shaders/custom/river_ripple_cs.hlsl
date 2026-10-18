// River v3 fine ripples (ADR-0037 rounds 6-7): the centimetre waves round a leg in the water, the rings when you wade and the V
// of small waves behind a leg standing in a current. The 0.25 m wave field of river_wave_cs only makes waves of half a metre
// and longer.
// Grid: 512 x 512 cells of 4 cm (20.5 m) round the camera, world-anchored and toroidal like the rest of river v3:
// texel = world cell & 511; every texel carries the stamp of the 20.48 m world tile its data belongs to, so a texel the window
// has just wrapped onto starts from rest instead of showing waves from 20 m away.
// The waves are AIRY surface waves solved in Fourier space (Jeschke & Wojtan 2023, "Generalizing Shallow Water Simulations with
// Dispersive Surface Waves", their surface-wave half; Tessendorf's eWave): every wavelength travels at its true speed,
// omega^2 = (g k + sigma/rho k^3) tanh(k d) - long waves run ahead, short ones follow, a body in a current sheds the real wake
// pattern. Round 6 used two wave equations at fixed speeds (0.35 / 0.7 m/s) as a stand-in for that (human: "rings do not
// spread" with one speed). State: surface height h and surface velocity potential phi (dh/dt = (omega^2 / g) phi,
// dphi/dt = -g h for each wave number), advanced EXACTLY over the frame by a rotation per wave number (exponential integrator):
// unconditionally stable, no numerical dispersion. The toroidal window is periodic, which is what the FFT assumes; a sponge
// near the window's edge stops waves from coming round the other side.
// Per frame, after the coarse flow is solved:
//   mask_main      this frame's waterline contact (obs_main u4: depth pixels 2-30 cm above the river surface, 4 cm cells) ->
//                  a smoothed mask m (3 x 3 binomial: the legs' outline in the water, not single depth pixels)
//   advect_main    h and phi carried by the solved current at full speed (waves travel on the water: Semi-Lagrangian,
//                  Catmull-Rom read clamped to the four nearest values, as the paper), then the sources move the LEVEL:
//                  this frame's change of the mask (a leg arriving raises it, leaving lowers it by as much) and the current
//                  running into the mask (u . grad m: piles up upstream of a leg or rock, drops behind) -> z = h + i phi
//   (river_ripple_fft_cs: rows, then columns, forward)
//   spectrum_main  per wave number: split h and phi (the two real fields packed in one complex FFT), rotate by omega dt, damp
//                  (a little everywhere, more for short waves: viscosity and turbulence), pack again
//   (river_ripple_fft_cs: rows, then columns, inverse)
//   finalize_main  / 512^2, dry cells hold still water (ripples stop at the shore), the edge sponge, stamps, this frame's mask
// State t10 / u0 (h, phi, 0, 0): river3_surface_ps.hlsl reads x (+ z, 0) at t21 as normal detail.
// Constants (river_constants.hlsli): r0.x coarse cell, r5.y dt, r11 = (normal gain, depth for the dispersion (m), damping (1/s),
// source (m of level per unit of mask change)), r10.z extra damping of short waves (m^2/s, like a viscosity).
#define RIVER_NO_TERRAIN
#define RIVER_NO_MAP
#include "river_common.hlsli"

#define PN 512
#define PMASK 511

Texture2D<float4> g_geomIn : register(t2);       // 256^2: y kind
Texture2D<float4> g_flowIn : register(t6);       // 256^2: xy solved velocity (m/s)
Texture2D<uint> g_contactIn : register(t8);      // 512^2: this frame's waterline contact (mask_main)
Texture2D<float> g_maskIn : register(t9);        // 512^2: smoothed contact (advect_main, finalize_main)
Texture2D<float4> g_stateIn : register(t10);     // 512^2: last frame's state (advect_main)
Texture2D<float2> g_metaIn : register(t11);      // 512^2: last mask, stamp (advect_main)
Texture2D<float2> g_zIn : register(t12);         // 512^2: spectrum (spectrum_main) / inverse transform x 512^2 (finalize_main)
RWTexture2D<float> g_maskOut : register(u0);     // mask_main
RWTexture2D<float4> g_stateOut : register(u0);   // finalize_main
RWTexture2D<float2> g_metaRW : register(u1);     // finalize_main: own texel
RWTexture2D<float2> g_zOut : register(u2);       // advect_main (h + i phi), spectrum_main (updated spectrum)

static const float kRipCell = 0.04;
static const float kG = 9.81;
static const float kSigma = 7.28e-5;   // surface tension / density (m^3/s^2): capillary part of the dispersion

int2 RipLo()
{
    return int2(floor(FoxEye().xz / kRipCell)) - PN / 2;
}

int2 RipCell(int2 t, int2 lo)
{
    return lo + ((t - lo) & PMASK);
}

bool InRip(int2 c, int2 lo)
{
    int2 d = c - lo;
    return all(d >= 0) && all(d < PN);
}

// which 20.48 m world tile a cell's data belongs to (exact in float32: < 2^20)
float RipStamp(int2 c)
{
    int2 tile = int2(floor(float2(c) / float(PN)));
    return 1.0 + float((tile.x + 512) * 1024 + (tile.y + 512));
}

// last frame's state of a world cell (zero outside the window or where the texel holds another tile's data)
float4 OldStateAt(int2 c, int2 lo)
{
    if (!InRip(c, lo))
    {
        return 0.0;
    }
    float stamp = g_metaIn.Load(int3(c & PMASK, 0)).y;
    return abs(stamp - RipStamp(c)) < 0.5 ? g_stateIn.Load(int3(c & PMASK, 0)) : float4(0.0, 0.0, 0.0, 0.0);
}

float MaskAt(int2 c, int2 lo)
{
    return InRip(c, lo) ? g_maskIn.Load(int3(c & PMASK, 0)) : 0.0;
}

float ContactAt(int2 c, int2 lo)
{
    return InRip(c, lo) ? (float)g_contactIn.Load(int3(c & PMASK, 0)) : 0.0;
}

// coarse fields (0.5 m cells, window aware), bilinear at a world position
float4 CoarseAt(Texture2D<float4> tex, int2 c, int2 lo)
{
    return InWindow(c, lo) ? tex.Load(int3(TexelOf(c), 0)) : float4(0.0, 0.0, 0.0, 0.0);
}

float WaterAt(int2 c, int2 lo)
{
    return (InWindow(c, lo) && g_geomIn.Load(int3(TexelOf(c), 0)).y == KIND_WATER) ? 1.0 : 0.0;
}

void CoarseFlowWater(float2 xz, out float2 u, out float water)
{
    int2 lo = WinLo();
    float2 p = xz / r0.x - 0.5;
    int2 i = int2(floor(p));
    float2 f = p - float2(i);
    float4 a = lerp(CoarseAt(g_flowIn, i, lo), CoarseAt(g_flowIn, i + int2(1, 0), lo), f.x);
    float4 b = lerp(CoarseAt(g_flowIn, i + int2(0, 1), lo), CoarseAt(g_flowIn, i + int2(1, 1), lo), f.x);
    u = lerp(a, b, f.y).xy;
    water = lerp(lerp(WaterAt(i, lo), WaterAt(i + int2(1, 0), lo), f.x), lerp(WaterAt(i + int2(0, 1), lo), WaterAt(i + int2(1, 1), lo), f.x), f.y);
}

float RipDt()
{
    return min(r5.y, 0.05);   // the wave step is exact at any dt; the cap only keeps the transport sensible after a hitch
}

// ------------------------------------------------------------------ mask
[numthreads(8, 8, 1)]
void mask_main(uint3 id : SV_DispatchThreadID)
{
    int2 lo = RipLo();
    int2 c = RipCell(int2(id.xy), lo);
    float m = 0.0;
    [unroll]
    for (int y = -1; y <= 1; ++y)
    {
        [unroll]
        for (int x = -1; x <= 1; ++x)
        {
            m += ContactAt(c + int2(x, y), lo) * ((x == 0 ? 2.0 : 1.0) * (y == 0 ? 2.0 : 1.0));
        }
    }
    g_maskOut[id.xy] = saturate(m / 16.0 * 2.0);   // a cell fully inside a leg (or half its neighbours) reads 1
}

// Raindrops (ADR-0037 amendment 21): r13.z drops per m^2 per second while it rains, r13.w the dip one drop makes (m). Each 4 cm cell
// draws a drop with probability rate x area x dt from a hash of (cell, frame); its shape spans the 5 x 5 cells round it: a crater in
// the middle and a crown round it that hold the same water (a dip alone made the whole river's level sink in a long shower), so
// it rings out as a small circle and the mean level stays put. RainDip returns how much this cell drops (negative = it rises).
uint RainHash(int2 c, uint frame)
{
    uint h = (uint)c.x * 73856093u ^ (uint)c.y * 19349663u ^ frame * 83492791u;
    h ^= h >> 13;
    h *= 0x5bd1e995u;
    h ^= h >> 15;
    return h;
}

float RainDip(int2 c, float dt)
{
    // a drop's shape over 5 x 5 cells (20 cm): a Gaussian crater (sigma one cell) minus its mean, scaled so the centre is 1: the
    // crown round it holds the crater's water
    float p = r13.z * kRipCell * kRipCell * dt;   // expected drops in one cell this frame
    uint frame = (uint)r5.x;
    float dip = 0.0;
    [unroll]
    for (int j = -2; j <= 2; ++j)
    {
        [unroll]
        for (int i = -2; i <= 2; ++i)
        {
            uint h = RainHash(c + int2(i, j), frame);
            if (float(h & 0xFFFFFFu) * (1.0 / 16777216.0) < p)
            {
                dip += (exp(-0.5 * float(i * i + j * j)) - 0.24683) * (1.0 / 0.75317);
            }
        }
    }
    return dip * r13.w;
}

// Splash droplets (ADR-0037 amendment 26; human 2026-10-18: the wading ripples looked low-res, "even Skyrim's look better"). A leg's
// push only makes waves of its own size (~30 cm, soft rings); the crisp ringlets of a real wade come from the water thrown up by a
// moving leg falling back as drops. Where a leg's outline moved this frame (the change of contact at a cell), a drop lands there
// with probability r16.w x that change: the raindrop's shape (crater + crown, the level stays put), 1 mm deep. Standing still: none.
float ContactChange(int2 n, int2 lo)
{
    if (!InRip(n, lo))
    {
        return 0.0;
    }
    float2 meta = g_metaIn.Load(int3(n & PMASK, 0));
    float m = g_maskIn.Load(int3(n & PMASK, 0));
    float mp = abs(meta.y - RipStamp(n)) < 0.5 ? meta.x : m;
    return abs(m - mp);
}

float SplashDip(int2 c, int2 lo)
{
    uint frame = (uint)r5.x ^ 0x9e3779b9u;
    float dip = 0.0;
    [unroll]
    for (int j = -2; j <= 2; ++j)
    {
        [unroll]
        for (int i = -2; i <= 2; ++i)
        {
            int2 n = c + int2(i, j);
            float a = ContactChange(n, lo);
            if (a > 0.05)
            {
                uint h = RainHash(n, frame);
                if (float(h & 0xFFFFFFu) * (1.0 / 16777216.0) < saturate(r16.w * a))
                {
                    dip += (exp(-0.5 * float(i * i + j * j)) - 0.24683) * (1.0 / 0.75317);
                }
            }
        }
    }
    return dip * 0.001;
}

// ------------------------------------------------------------------ transport by the current + sources
float4 CatmullRom(float t)
{
    float t2 = t * t;
    float t3 = t2 * t;
    return float4(-0.5 * t3 + t2 - 0.5 * t, 1.5 * t3 - 2.5 * t2 + 1.0, -1.5 * t3 + 2.0 * t2 + 0.5 * t, 0.5 * t3 - 0.5 * t2);
}

[numthreads(8, 8, 1)]
void advect_main(uint3 id : SV_DispatchThreadID)
{
    int2 lo = RipLo();
    int2 c = RipCell(int2(id.xy), lo);
    float2 xz = (float2(c) + 0.5) * kRipCell;
    float2 hp = OldStateAt(c, lo).xy;
    float2 u;
    float water;
    CoarseFlowWater(xz, u, water);
    float dt = RipDt();
    if (dot(u, u) * dt * dt > 1e-6)
    {
        float2 p = (xz - u * dt) / kRipCell - 0.5;   // departure point, cell coordinates
        int2 i = int2(floor(p));
        float2 f = p - float2(i);
        float4 wx = CatmullRom(f.x);
        float4 wz = CatmullRom(f.y);
        float2 acc = 0.0;
        float2 lo4 = 1e9, hi4 = -1e9;
        [unroll]
        for (int b = 0; b < 4; ++b)
        {
            float2 row = 0.0;
            [unroll]
            for (int a = 0; a < 4; ++a)
            {
                float2 q = OldStateAt(i + int2(a - 1, b - 1), lo).xy;
                row += q * wx[a];
                if ((a == 1 || a == 2) && (b == 1 || b == 2))
                {
                    lo4 = min(lo4, q);
                    hi4 = max(hi4, q);
                }
            }
            acc += row * wz[b];
        }
        hp = clamp(acc, lo4, hi4);
    }
    // sources: the level moved by this frame's change of the legs' outline, and by the current running into it
    float2 meta = g_metaIn.Load(int3(id.xy, 0));
    float m = MaskAt(c, lo);
    float mPrev = abs(meta.y - RipStamp(c)) < 0.5 ? meta.x : m;   // a texel just wrapped onto: no change of contact yet
    float dm = m - mPrev;
    dm = sign(dm) * max(abs(dm) - 0.1, 0.0);                     // flicker of single depth pixels makes no ripples
    float2 gm = float2(MaskAt(c + int2(1, 0), lo) - MaskAt(c + int2(-1, 0), lo),
                       MaskAt(c + int2(0, 1), lo) - MaskAt(c + int2(0, -1), lo)) / (2.0 * kRipCell);
    float push = clamp(dot(u, gm), -40.0, 40.0);                 // 1/s: the current into (+) / out of (-) the contact
    if (r11.x > 0.0 && water > 0.0)
    {
        hp.x += r11.w * (dm + 0.5 * push * dt);
        if (r13.z > 0.0)
        {
            hp.x -= RainDip(c, dt);   // raindrops (amendment 21)
        }
        if (r16.w > 0.0)
        {
            hp.x -= SplashDip(c, lo);   // splash droplets round moving legs (amendment 26)
        }
    }
    g_zOut[id.xy] = hp;
}

// ------------------------------------------------------------------ the Airy step, per wave number
float2 CMul(float2 a, float2 b)
{
    return float2(a.x * b.x - a.y * b.y, a.x * b.y + a.y * b.x);
}

float2 Conj(float2 a)
{
    return float2(a.x, -a.y);
}

[numthreads(8, 8, 1)]
void spectrum_main(uint3 id : SV_DispatchThreadID)
{
    uint2 t = id.xy;
    uint2 tn = (PN - t) & PMASK;                                 // the texel of -k
    float2 Z = g_zIn.Load(int3(t, 0));
    float2 Zn = Conj(g_zIn.Load(int3(tn, 0)));
    // z = h + i phi with h, phi real: H = (Z(k) + conj Z(-k)) / 2, PHI = (Z(k) - conj Z(-k)) / 2i
    float2 H = 0.5 * (Z + Zn);
    float2 d = 0.5 * (Z - Zn);
    float2 P = float2(d.y, -d.x);                                // d / i
    float2 kv = float2(t.x < PN / 2 ? (float)t.x : (float)t.x - PN, t.y < PN / 2 ? (float)t.y : (float)t.y - PN) * (6.2831853 / (PN * kRipCell));
    float k = length(kv);
    float dt = RipDt();
    float2 Hn, Pn;
    if (k < 1e-4)
    {
        Hn = H * exp(-1.0 * dt);   // the mean level: no wave, let it settle
        Pn = 0.0;
    }
    else
    {
        float omega = sqrt((kG * k + kSigma * k * k * k) * tanh(k * max(r11.y, 0.02)));
        float cs = cos(omega * dt);
        float sn = sin(omega * dt);
        float a = omega / kG;
        Hn = H * cs + P * (a * sn);
        Pn = P * cs - H * (sn / a);
        float damp = exp(-(r11.z + 2.0 * r10.z * k * k) * dt);   // a little everywhere, more for short waves
        Hn *= damp;
        Pn *= damp;
    }
    g_zOut[t] = Hn + float2(-Pn.y, Pn.x);                        // H + i PHI
}

// ------------------------------------------------------------------ back to the grid
[numthreads(8, 8, 1)]
void finalize_main(uint3 id : SV_DispatchThreadID)
{
    int2 lo = RipLo();
    int2 c = RipCell(int2(id.xy), lo);
    float2 xz = (float2(c) + 0.5) * kRipCell;
    float2 hp = g_zIn.Load(int3(id.xy, 0)) * (1.0 / (PN * PN));
    float2 u;
    float water;
    CoarseFlowWater(xz, u, water);
    int2 dEdge = min(c - lo, lo + (PN - 1) - c);
    float sponge = saturate(float(min(dEdge.x, dEdge.y)) / 32.0);   // ~1.3 m at the window's edge: no waves come round
    hp *= water * sponge * sponge;
    if (r11.x <= 0.0)
    {
        hp = 0.0;
    }
    g_stateOut[id.xy] = float4(clamp(hp.x, -0.03, 0.03), clamp(hp.y, -0.1, 0.1), 0.0, 0.0);
    g_metaRW[id.xy] = float2(MaskAt(c, lo), RipStamp(c));
}
