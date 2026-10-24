// River v3 fine ripples (ADR-0037 rounds 6-7, amendment 29): the centimetre waves round a leg in the water, the rings when you
// wade, splash drops, raindrops and bullets, and the V of small waves behind a leg standing in a current. The 0.25 m wave field of
// river_wave_cs only makes waves of half a metre and longer.
//
// Two grids (river_ripple_common.hlsli), this file compiled once for each: MGSVCS_RIP_CASCADE 0 = NEAR (2 cm cells, 10.24 m,
// centred 4 m ahead of the camera: round Snake), 1 = FAR (8 cm cells, 40.96 m, round the camera). World-anchored and toroidal:
// texel = world cell & 511; every texel carries the stamp of the world tile its data belongs to, so a texel the window has just
// wrapped onto starts from rest instead of showing waves from the other side.
//
// The waves are AIRY surface waves (Jeschke & Wojtan 2023, "Generalizing Shallow Water Simulations with Dispersive Surface Waves",
// the surface-wave half), every wavelength at its true speed: omega^2 = (g k + sigma/rho k^3) tanh(k d) - long waves run ahead,
// short ones follow, a body in a current sheds the real wake pattern. Since amendment 29 in the paper's FLOW-RATE form, so the
// ripples bounce off what breaks the surface (human 2026-10-18: "do the ripples interact or just go through?"):
//   state: h = surface height (cell centres), q = flow rate on the cell faces (x on the +x face, z on the +z face)
//   q_t = -c(k)^2 grad h      the dispersive gradient, in Fourier space: c^2 = omega^2 / K^2 with K the grid's own wave number
//                             (2/dx) sin(k dx / 2), and the half-cell shift of the staggered faces, so that with
//   h_t = -div q              (finite volume, in grid space) the waves have the exact dispersion relation
//   closed faces: q = 0 where either cell is a wall - dry ground (river v3's coarse map), and on the near grid also the waterline
//   contact of the depth buffer (legs, rock edges, banks at 2 cm) - so waves reflect there (the paper: terrain above the water
//   sets the flow rate to zero) and the water volume is kept exactly.
// Time step: symplectic Euler (q from h, then h from the new q) with the frequency corrected to omega_e = (2/dt) sin(omega dt / 2),
// which makes the scheme reproduce omega exactly at a constant dt and keeps it stable at any dt (omega_e dt <= 2). The paper's
// exponential step on q relies on its bulk shallow-water solver for h; on its own it would damp the waves (determinant cos(w dt)).
// Until amendment 29: the (h, phi) form with an exact rotation per wave number, where nothing could block a wave: dry cells were
// zeroed after the step, so a ring that reached a rock or the bank disappeared.
//
// Per frame, after the coarse flow is solved:
//   mask_main      this frame's waterline contact (obs_main) -> a smoothed mask m (3 x 3 binomial: the legs' outline, not single
//                  depth pixels)
//   advect_main    h and q carried by the solved current (semi-Lagrangian, Catmull-Rom read clamped to the four nearest values, as
//                  the paper), then the sources move the LEVEL (outside walls): the change of the mask (a leg arriving raises the
//                  water round it), the current running into the mask, raindrops, splash drops (near), bullets (round
//                  craters at last frame's impact centres) -> z = h for the FFT, qa = (h, qx, qz)
//   (river_ripple_fft_cs: rows, then columns, forward)
//   spectrum_main  per wave number: the dispersive gradient c^2 G h of both face components, packed as one complex field
//   (river_ripple_fft_cs: rows, then columns, inverse)
//   finalize_main  q -= dt x that gradient, damping, faces at walls closed, h -= dt div q, the edge sponge, stamps, this frame's mask
// State (h, qx, qz, contact coverage): river3_surface_ps.hlsl reads x at t21 (near) / t22 (far) as normal detail; the caustics read x (far, t25).
// Constants (river_constants.hlsli): r0.x coarse cell, r5.y dt, r11 = (normal gain, depth for the dispersion (m), damping (1/s),
// source (m of level per unit of mask change)), r10.z extra damping of short waves (m^2/s, like a viscosity), r13.zw rain,
// r16.w splash drops.
#define RIVER_NO_TERRAIN
#define RIVER_NO_MAP
#include "river_common.hlsli"
#include "river_ripple_common.hlsli"

#ifndef MGSVCS_RIP_CASCADE
#define MGSVCS_RIP_CASCADE 1
#endif
#if MGSVCS_RIP_CASCADE == 0
static const float kRipCell = kRipCellNear;
#ifndef RIP_CONTACT_WALLS
#define RIP_CONTACT_WALLS 1   // legs, rock edges and banks at 2 cm block the ripples
#endif
#define RIP_DROP_R 2          // raindrop / splash drop shape: 5 x 5 cells (10 cm)
#else
static const float kRipCell = kRipCellFar;
#ifndef RIP_CONTACT_WALLS
#define RIP_CONTACT_WALLS 0   // 8 cm: only the coarse dry ground blocks (a leg is smaller than a cell)
#endif
#define RIP_DROP_R 1          // 3 x 3 cells (24 cm)
#endif
#define PN RIP_PN
#define PMASK RIP_PMASK

Texture2D<float4> g_geomIn : register(t2);       // 256^2: y kind
Texture2D<float4> g_flowIn : register(t6);       // 256^2: xy solved velocity (m/s)
Texture2D<uint> g_contactIn : register(t8);      // 512^2: this frame's waterline contact (mask_main, walls)
Texture2D<float> g_maskIn : register(t9);        // 512^2: smoothed contact (advect_main, finalize_main)
Texture2D<float4> g_stateIn : register(t10);     // 512^2: last frame's state (advect_main)
Texture2D<float2> g_metaIn : register(t11);      // 512^2: last mask, stamp (advect_main)
Texture2D<float2> g_zIn : register(t12);         // 512^2: spectrum (spectrum_main) / inverse transform x 512^2 (finalize_main)
Texture2D<float4> g_qaIn : register(t13);        // 512^2: advected h, qx, qz (finalize_main)
RWTexture2D<float> g_maskOut : register(u0);     // mask_main
RWTexture2D<float4> g_stateOut : register(u0);   // finalize_main
RWTexture2D<float2> g_metaRW : register(u1);     // finalize_main: own texel
RWTexture2D<float2> g_zOut : register(u2);       // advect_main (h + 0 i), spectrum_main (the packed gradient)
RWTexture2D<float4> g_qaOut : register(u3);      // advect_main

static const float kG = 9.81;
static const float kSigma = 7.28e-5;        // surface tension / density (m^3/s^2): capillary part of the dispersion
static const float kLevelRelax = 0.05;      // 1/s: the mean level drifts back to rest (sources are not all volume-neutral)

int2 RipLo()
{
#if MGSVCS_RIP_CASCADE == 0
    return RipLoAt(RipCentreNear(FoxEye(), g_view[2].xyz), kRipCell);
#else
    return RipLoAt(FoxEye().xz, kRipCell);
#endif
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

// which world tile of PN cells a cell's data belongs to (exact in float32)
float RipStamp(int2 c)
{
    int2 tile = int2(floor(float2(c) / float(PN)));
    return 1.0 + float((tile.x + 2048) * 4096 + (tile.y + 2048));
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

// the coarse map's water fraction at a fine cell's centre (bilinear over the 0.5 m cells)
float CoarseWater(int2 c)
{
    int2 lo = WinLo();
    float2 p = (float2(c) + 0.5) * kRipCell / r0.x - 0.5;
    int2 i = int2(floor(p));
    float2 f = p - float2(i);
    return lerp(lerp(WaterAt(i, lo), WaterAt(i + int2(1, 0), lo), f.x), lerp(WaterAt(i + int2(0, 1), lo), WaterAt(i + int2(1, 1), lo), f.x), f.y);
}

// A wall blocks the ripples: dry ground, outside the window, and (near grid) the waterline contact of something that has STOOD at
// this cell for a while - a rock's edge, the bank, a leg standing still. wcov = how much of the last ~0.4 s the cell was in contact
// (state.w). A walking leg crosses a 2 cm cell in a few frames and never becomes a wall: walls that appear and vanish every frame
// threw grid-sized stripes into the wake (ripple test, 2026-10-18); it pushes the water as a source instead.
static const float kStaticTime = 0.4;   // s over which contact builds up to a wall
static const float kStaticWall = 0.7;

bool WallAtW(int2 c, int2 lo, float wcov)
{
    if (!InRip(c, lo) || CoarseWater(c) < 0.5)
    {
        return true;
    }
#if RIP_CONTACT_WALLS
    return ContactAt(c, lo) > 0.5 && wcov > kStaticWall;
#else
    return false;
#endif
}

float RipDt()
{
    return min(r5.y, 0.05);   // the transport and the frequency correction keep sense after a hitch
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

// Drop shape (raindrops, splash drops): a Gaussian crater of one cell's sigma minus its mean over the (2R+1)^2 cells, scaled so the
// centre is 1: the crown round it holds the crater's water, so it rings out as a small circle and the mean level stays put
#if RIP_DROP_R == 2
static const float kDropMean = 0.24676;   // mean of exp(-r^2 / 2) over 5 x 5 cells
#else
static const float kDropMean = 0.54418;   // over 3 x 3 cells
#endif

float DropShape(int i, int j)
{
    return (exp(-0.5 * float(i * i + j * j)) - kDropMean) / (1.0 - kDropMean);
}

// Raindrops (ADR-0037 amendment 21): r13.z drops per m^2 per second while it rains, r13.w the dip one drop makes (m). Each cell
// draws a drop with probability rate x area x dt from a hash of (cell, frame). RainDip returns how much this cell drops.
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
    float p = r13.z * kRipCell * kRipCell * dt;   // expected drops in one cell this frame
    uint frame = (uint)r5.x;
    float dip = 0.0;
    [unroll]
    for (int j = -RIP_DROP_R; j <= RIP_DROP_R; ++j)
    {
        [unroll]
        for (int i = -RIP_DROP_R; i <= RIP_DROP_R; ++i)
        {
            uint h = RainHash(c + int2(i, j), frame);
            if (float(h & 0xFFFFFFu) * (1.0 / 16777216.0) < p)
            {
                dip += DropShape(i, j);
            }
        }
    }
    return dip * r13.w;
}

#if MGSVCS_RIP_CASCADE == 0
// Splash droplets (ADR-0037 amendment 26): where a leg's outline moved this frame (the change of contact at a cell), a drop lands
// there with probability r16.w x that change: the drop shape, 1 mm deep. Standing still: none. Near grid only (2 cm drops).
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
    for (int j = -RIP_DROP_R; j <= RIP_DROP_R; ++j)
    {
        [unroll]
        for (int i = -RIP_DROP_R; i <= RIP_DROP_R; ++i)
        {
            int2 n = c + int2(i, j);
            float a = ContactChange(n, lo);
            if (a > 0.05)
            {
                uint h = RainHash(n, frame);
                if (float(h & 0xFFFFFFu) * (1.0 / 16777216.0) < saturate(r16.w * a))
                {
                    dip += DropShape(i, j);
                }
            }
        }
    }
    return dip * 0.001;
}
#endif

// Bullets (amendment 30; human 2026-10-18: "bullets make square ripples instead of round, thin ones"): the impact centres water_hit_ps
// summed into 1 m buckets last frame. A bucket seen now and not in the frame before is a new impact: a round crater at its mean
// position, the 2D Mexican hat (1 - r^2/2) exp(-r^2/2) - a dip with a crown that holds its water, sigma 3.5 cm (or 1.25 cells where
// the cell is coarser) - which the dispersion turns into thin rings running out. Amendment 29 pushed down every cell under the
// splash (smoothed 3 x 3): a square patch the size of the splash's footprint, square rings.
StructuredBuffer<uint4> g_bucketNow : register(t15);    // this frame's splash buckets (unbound = none)
StructuredBuffer<uint4> g_bucketPrev : register(t16);   // the frame before's
static const float kImpactDip = 0.015;       // m: the crater's depth at its centre
static const float kImpactSigma = 0.035;     // m
static const uint kImpactPixels = 8u;        // splash pixels a bucket needs to count

float ImpactDip(float2 xz)
{
    // at least 1.25 cells: a crater narrower than a cell lands on the grid as a cross (far grid: weakest direction 21 % of the
    // strongest at 0.7 cells, ripple test)
    float sigma = max(kImpactSigma, 1.25 * kRipCell);
    int2 b0 = int2(floor(xz / kRipBucket));
    float dip = 0.0;
    [unroll]
    for (int j = -1; j <= 1; ++j)
    {
        [unroll]
        for (int i = -1; i <= 1; ++i)
        {
            int2 bc = b0 + int2(i, j);
            uint bi = RipBucketIndex(bc);
            uint st = RipBucketStamp(bc);
            uint4 now = g_bucketNow[bi];
            if (now.z < kImpactPixels || now.w != st)
            {
                continue;
            }
            uint4 pv = g_bucketPrev[bi];
            if (pv.z >= kImpactPixels && pv.w == st)
            {
                continue;   // the same splash as the frame before: its crater is already in the water
            }
            // One splash, one crater (amendment 37; human 2026-10-24: "a single shot shows several ripples"): a shot's splash covers
            // several 1 m buckets and drifts into new ones over the next frames, and each rang. A bucket rings only if it leads its
            // splash (no bucket within 2 has more pixels; equal: the lower index) and nothing within 2 was splashing the frame
            // before; its crater sits at the centre of all the splash's pixels within 1 bucket.
            bool lead = true;
            float2 sum = float2(bc) * float(now.z) + float2(now.xy) / 4095.0;
            float cnt = float(now.z);
            [loop]
            for (int nj = -2; nj <= 2 && lead; ++nj)
            {
                [loop]
                for (int ni = -2; ni <= 2 && lead; ++ni)
                {
                    if (ni == 0 && nj == 0)
                    {
                        continue;
                    }
                    int2 nb = bc + int2(ni, nj);
                    uint nbi = RipBucketIndex(nb);
                    uint nst = RipBucketStamp(nb);
                    uint4 np = g_bucketPrev[nbi];
                    uint4 nn = g_bucketNow[nbi];
                    bool nNow = nn.w == nst && nn.z >= kImpactPixels;
                    if ((np.w == nst && np.z >= kImpactPixels) || (nNow && (nn.z > now.z || (nn.z == now.z && nbi < bi))))
                    {
                        lead = false;
                    }
                    else if (nn.w == nst && nn.z > 0u && abs(ni) <= 1 && abs(nj) <= 1)
                    {
                        sum += float2(nb) * float(nn.z) + float2(nn.xy) / 4095.0;
                        cnt += float(nn.z);
                    }
                }
            }
            if (!lead)
            {
                continue;
            }
            float2 centre = sum / cnt * kRipBucket;
            float2 d = xz - centre;
            float r2 = dot(d, d) / (sigma * sigma);
            if (r2 < 25.0)
            {
                dip += (1.0 - 0.5 * r2) * exp(-0.5 * r2);
            }
        }
    }
    return dip * kImpactDip;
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
    float4 old = OldStateAt(c, lo);
    float3 s = old.xyz;                 // h, qx, qz (carried by the current below)
    float wOld = old.w;                 // contact coverage of this world cell (not carried: it belongs to the cell)
    float2 u;
    float water;
    CoarseFlowWater(xz, u, water);
    float dt = RipDt();
    if (dot(u, u) * dt * dt > 1e-8)
    {
        // every field moves by the same displacement from its own sample points (centres, +x faces, +z faces), so the departure
        // point in index space is the same for all three
        float2 p = float2(c) - u * dt / kRipCell;
        int2 i = int2(floor(p));
        float2 f = p - float2(i);
        float4 wx = CatmullRom(f.x);
        float4 wz = CatmullRom(f.y);
        float3 acc = 0.0;
        float3 lo4 = 1e9, hi4 = -1e9;
        [unroll]
        for (int b = 0; b < 4; ++b)
        {
            float3 row = 0.0;
            [unroll]
            for (int a = 0; a < 4; ++a)
            {
                float3 q = OldStateAt(i + int2(a - 1, b - 1), lo).xyz;
                row += q * wx[a];
                if ((a == 1 || a == 2) && (b == 1 || b == 2))
                {
                    lo4 = min(lo4, q);
                    hi4 = max(hi4, q);
                }
            }
            acc += row * wz[b];
        }
        s = clamp(acc, lo4, hi4);
    }
    // sources (outside walls: water inside a leg or a rock is not part of the waves): the level moved by this frame's change of the
    // legs' outline (the smoothed mask reaches a cell beyond the wall, so a leg arriving raises the water round it), by the current
    // running into it, raindrops, splash drops, bullets
    float2 meta = g_metaIn.Load(int3(id.xy, 0));
    float m = MaskAt(c, lo);
    float mPrev = abs(meta.y - RipStamp(c)) < 0.5 ? meta.x : m;   // a texel just wrapped onto: no change of contact yet
    float dm = m - mPrev;
    dm = sign(dm) * max(abs(dm) - 0.1, 0.0);                     // flicker of single depth pixels makes no ripples
    float2 gm = float2(MaskAt(c + int2(1, 0), lo) - MaskAt(c + int2(-1, 0), lo),
                       MaskAt(c + int2(0, 1), lo) - MaskAt(c + int2(0, -1), lo)) / (2.0 * kRipCell);
    float push = clamp(dot(u, gm), -40.0, 40.0);                 // 1/s: the current into (+) / out of (-) the contact
    if (r11.x > 0.0 && water > 0.0 && !WallAtW(c, lo, wOld))
    {
        s.x += r11.w * (dm + 0.5 * push * dt);
        if (r13.z > 0.0)
        {
            s.x -= RainDip(c, dt);       // raindrops (amendment 21)
        }
#if MGSVCS_RIP_CASCADE == 0
        if (r16.w > 0.0)
        {
            s.x -= SplashDip(c, lo);     // splash droplets round moving legs (amendment 26)
        }
#endif
        s.x -= ImpactDip(xz);            // bullets and grenades (amendment 30)
    }
    s.x *= exp(-kLevelRelax * dt);
    g_zOut[id.xy] = float2(s.x, 0.0);
    g_qaOut[id.xy] = float4(s, wOld);
}

// ------------------------------------------------------------------ the dispersive gradient, per wave number
float2 CMul(float2 a, float2 b)
{
    return float2(a.x * b.x - a.y * b.y, a.x * b.y + a.y * b.x);
}

[numthreads(8, 8, 1)]
void spectrum_main(uint3 id : SV_DispatchThreadID)
{
    uint2 t = id.xy;
    float2 H = g_zIn.Load(int3(t, 0));                           // h is real, so its transform is the field itself
    float2 kv = float2(t.x < PN / 2 ? (float)t.x : (float)t.x - PN, t.y < PN / 2 ? (float)t.y : (float)t.y - PN) * (6.2831853 / (PN * kRipCell));
    float k = length(kv);
    float2 outv = 0.0;
    if (k > 1e-4)
    {
        float dt = RipDt();
        float omega = sqrt((kG * k + kSigma * k * k * k) * tanh(k * max(r11.y, 0.02)));
        float omegaE = dt > 1e-5 ? (2.0 / dt) * sin(min(0.5 * omega * dt, 1.5707963)) : omega;
        // the grid's own wave numbers (finite-volume divergence on the faces): K = (2 / dx) sin(k dx / 2)
        float2 th = 0.5 * kv * kRipCell;
        float2 Kd = (2.0 / kRipCell) * sin(th);
        float c2 = omegaE * omegaE / max(dot(Kd, Kd), 1e-8);
        // gradient centre -> face: e^(i k dx / 2) i K (the face sits half a cell ahead)
        float2 Gx = float2(-Kd.x * sin(th.x), Kd.x * cos(th.x));
        float2 Gz = float2(-Kd.y * sin(th.y), Kd.y * cos(th.y));
        float2 Fx = c2 * CMul(Gx, H);
        float2 Fz = c2 * CMul(Gz, H);
        outv = Fx + float2(-Fz.y, Fz.x);                         // Fx + i Fz: two real fields in one complex one
    }
    g_zOut[t] = outv;
}

// ------------------------------------------------------------------ the step on the grid
float4 QaAt(int2 c, int2 lo)
{
    return InRip(c, lo) ? g_qaIn.Load(int3(c & PMASK, 0)) : float4(0.0, 0.0, 0.0, 0.0);
}

float SpongeAt(int2 c, int2 lo)
{
    int2 dEdge = min(c - lo, lo + (PN - 1) - c);
    float sp = saturate(float(min(dEdge.x, dEdge.y)) / float(kRipSponge));   // no waves come round the window
    return sp * sp;
}

// the new flow rates on cell c's +x and +z faces: minus dt x the dispersive gradient, damped, closed at walls
float2 NewQ(int2 c, int2 lo, float dt, float damp, float visc)
{
    if (!InRip(c, lo))
    {
        return 0.0;
    }
    float2 F = g_zIn.Load(int3(c & PMASK, 0)) * (1.0 / (PN * PN));
    float2 q = QaAt(c, lo).yz;
    float2 lap = QaAt(c + int2(1, 0), lo).yz + QaAt(c + int2(-1, 0), lo).yz + QaAt(c + int2(0, 1), lo).yz + QaAt(c + int2(0, -1), lo).yz - 4.0 * q;
    q = (q - dt * F + visc * lap) * damp;
    bool wc = WallAtW(c, lo, QaAt(c, lo).w);
    if (wc || WallAtW(c + int2(1, 0), lo, QaAt(c + int2(1, 0), lo).w))
    {
        q.x = 0.0;
    }
    if (wc || WallAtW(c + int2(0, 1), lo, QaAt(c + int2(0, 1), lo).w))
    {
        q.y = 0.0;
    }
    return q * SpongeAt(c, lo);
}

[numthreads(8, 8, 1)]
void finalize_main(uint3 id : SV_DispatchThreadID)
{
    int2 lo = RipLo();
    int2 c = RipCell(int2(id.xy), lo);
    float dt = RipDt();
    // velocity damping: twice the amplitude rate (half of a wave's energy is in q); short waves: 4 x the viscosity as diffusion of q
    float damp = exp(-2.0 * r11.z * dt);
    float visc = min(4.0 * r10.z * dt / (kRipCell * kRipCell), 0.2);
    float2 q = NewQ(c, lo, dt, damp, visc);
    float qxL = NewQ(c + int2(-1, 0), lo, dt, damp, visc).x;
    float qzB = NewQ(c + int2(0, -1), lo, dt, damp, visc).y;
    float h = QaAt(c, lo).x - dt * ((q.x - qxL) + (q.y - qzB)) / kRipCell;
    if (CoarseWater(c) < 0.5)
    {
        h = 0.0;   // dry ground holds no ripples
    }
    else if (WallAtW(c, lo, QaAt(c, lo).w))
    {
        // inside a leg or a rock edge the water is not part of the waves: it settles (0.15 s) instead of keeping the height it had
        // when the leg arrived, so a leg that moves on leaves no bump behind
        h *= exp(-dt / 0.15);
    }
    h *= SpongeAt(c, lo);
    if (r11.x <= 0.0)
    {
        h = 0.0;
        q = 0.0;
    }
    // contact coverage over the last ~0.4 s (walls: something that stood here), from this frame's raw contact
    float wNew = lerp(QaAt(c, lo).w, ContactAt(c, lo), 1.0 - exp(-dt / kStaticTime));
    g_stateOut[id.xy] = float4(clamp(h, -0.03, 0.03), clamp(q, -0.05, 0.05), wNew);
    g_metaRW[id.xy] = float2(MaskAt(c, lo), RipStamp(c));
}
