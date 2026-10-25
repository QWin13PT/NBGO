// Ocean wave spectrum, initial amplitudes h0(k) for three cascades (ADR-0031 W2).
// Run once (and when wind / wave settings change). Tessendorf 2001 ("Simulating Ocean Water") with a
// JONSWAP spectrum (Hasselmann et al. 1973) and a cosine-power directional spread (Mitsuyasu 1975).
// Written for MGSV-CS; formulas from the papers, no third-party code.
//
// Output u0: RWTexture2DArray<float4>, 256x256x3: xy = h0(k), zw = conj(h0(-k)).
// b13 cMgsvcsWaterFft: see below.

#define N 256

cbuffer cMgsvcsWaterFft : register(b13)
{
    float4 g_tile;     // tile size (m) per cascade x,y,z; w = seed
    float4 g_wind;     // xy wind direction (normalised), z wind speed (m/s), w fetch (km)
    float4 g_cut;      // per-cascade wavenumber band: cascade c keeps k in [g_cut[c], g_cut[c+1])  (x,y,z,w)
    float4 g_shape;    // x spread exponent s, y swell significant height (m), z small-wave damping (m), w amplitude scale
    float4 g_time;
    float4 g_post;
    float4 g_post2;    // z = 1: wind direction from Fox's ocean material (b4), w = cloud cover -> wind weight
    float4 g_swell;    // x swell peak period (s), y swell direction (degrees off the wind)
    // Wave shape (ocean lab 2026-10-25, step 1 of the Crest-style look): zero = off (the plugin leaves them 0).
    float4 g_band[4];  // amplitude gain per octave: node o at wavelength 2^(o-4) m (6.25 cm .. 2 km), linear in log2
    float4 g_shape2;   // x 1 = per-octave gains on, y peak angular frequency (rad/s) set directly (0 = from wind + fetch)
};

// Fox's ocean material (cVSMaterial, bound by the plugin at the ocean draw). [1].xy = wind direction
// in world xz (Primitive_TppFourierOceanHQ_vs: normalised and dotted with the view direction).
cbuffer cVSMaterial : register(b4)
{
    float4 g_foxMat[8];
};

float2 WindDir()
{
    float2 fox = g_foxMat[1].xy;
    if (g_post2.z > 0.5 && dot(fox, fox) > 0.01)
    {
        // Fox's vector is reversed relative to where its waves run (human 2026-10-06: ours ran opposite to
        // Fox's sea with the vector as-is)
        return -normalize(fox);
    }
    return g_wind.xy;
}

RWTexture2DArray<float4> g_h0 : register(u0);

static const float G = 9.81;
static const float PI = 3.14159265;

float Hash(uint3 p)
{
    // pcg3d-style integer hash -> [0,1)
    p = p * 1664525u + 1013904223u;
    p.x += p.y * p.z; p.y += p.z * p.x; p.z += p.x * p.y;
    p ^= p >> 16u;
    p.x += p.y * p.z; p.y += p.z * p.x; p.z += p.x * p.y;
    return float(p.x & 0x00ffffffu) / 16777216.0;
}

float2 Gauss(uint2 idx, uint cascade, uint seed)
{
    float u1 = max(Hash(uint3(idx.x, idx.y, cascade * 7919u + seed)), 1e-7);
    float u2 = Hash(uint3(idx.y + 911u, idx.x + 3571u, cascade * 104729u + seed + 17u));
    float r = sqrt(-2.0 * log(u1));
    return float2(r * cos(2.0 * PI * u2), r * sin(2.0 * PI * u2));
}

float Jonswap(float omega, float U, float fetchM, float wpSet)
{
    // A peak set directly (Water Pro's "peak wavelength") is the fetch whose JONSWAP peak it is
    // (wp = 22 (g^2 / (U F))^(1/3) solved for F); past full development the peak stays where it was set
    // and the level is the developed sea's (alpha ~0.0084, gamma 1).
    if (wpSet > 0.0)
    {
        fetchM = pow(22.0 / wpSet, 3.0) * G * G / U;
    }
    // A sea stops growing once fully developed (waves as fast as the wind): the JONSWAP fetch laws only
    // hold up to a dimensionless fetch g F / U^2 ~ 2.2e4 (Pierson-Moskowitz limit; e.g. ~68 km at 5.5 m/s).
    // Without the cap an ocean-scale fetch gave 2.7 m seas at 5.5 m/s instead of ~0.7 m (GPU test 2026-10-06).
    float devel = saturate(fetchM * G / (U * U) / 2.2e4);
    fetchM = min(fetchM, 2.2e4 * U * U / G);
    float alpha = 0.076 * pow(U * U / (fetchM * G), 0.22);
    float wp = wpSet > 0.0 ? wpSet : 22.0 * pow(G * G / (U * fetchM), 1.0 / 3.0);
    float gamma = lerp(3.3, 1.0, devel * devel);   // peak enhancement of a growing sea relaxes to PM (1) at full development
    float sigma = omega <= wp ? 0.07 : 0.09;
    float r = exp(-(omega - wp) * (omega - wp) / (2.0 * sigma * sigma * wp * wp));
    float w4 = (wp / omega);
    w4 = w4 * w4 * w4 * w4;
    return alpha * G * G / pow(omega, 5.0) * exp(-1.25 * w4) * pow(gamma, r);
}

// Crest-style per-octave amplitude gain (OceanWaveSpectrum: a power per octave), linear between octave nodes
float BandGain(float kl)
{
    if (g_shape2.x < 0.5)
    {
        return 1.0;
    }
    float o = clamp(log2(2.0 * PI / kl) + 4.0, 0.0, 15.0);
    uint i = min((uint)o, 14u);
    float g0 = g_band[i >> 2][i & 3u];
    float g1 = g_band[(i + 1u) >> 2][(i + 1u) & 3u];
    return max(lerp(g0, g1, o - (float)i), 0.0);
}

float Spread(float theta, float s)
{
    // normalised |cos(theta/2)|^(2s); Gamma ratio approximated (s >= 1).
    float norm = sqrt(s) * (1.0 + 1.0 / (8.0 * s)) / (2.0 * sqrt(PI));
    return norm * pow(abs(cos(0.5 * theta)), 2.0 * s);
}

float2 Amplitude(int2 n, uint cascade, float L, float kLo, float kHi)
{
    float2 k = (2.0 * PI / L) * float2(n);
    float kl = length(k);
    if (kl < kLo || kl >= kHi || kl < 1e-6)
    {
        return 0.0;
    }
    float U = max(g_wind.z, 0.5);
    // weather: overcast skies blow harder. Fox's ocean material [6].x goes 0.61 (clear) -> 0.89 (overcast) at
    // Mother Base (HYPOTHESIS: cloud cover); only used with Fox's material bound (follow-game-wind mode).
    if (g_post2.z > 0.5 && g_post2.w > 0.0)
    {
        U *= 1.0 + g_post2.w * saturate((g_foxMat[6].x - 0.61) / 0.28);
    }
    float fetchM = max(g_wind.w, 1.0) * 1000.0;
    float omega = sqrt(G * kl);
    float dOmegaDk = G / (2.0 * omega);
    float2 wd = WindDir();
    float theta = atan2(k.y, k.x) - atan2(wd.y, wd.x);
    float s = max(g_shape.x, 1.0);
    float S = Jonswap(omega, U, fetchM, g_shape2.y) * Spread(theta, s);
    // Swell: long regular waves from distant storms, independent of the local wind (real seas are almost
    // always wind sea + swell). Bretschneider spectrum normalised to its significant height (integral =
    // Hs^2 / 16) with JONSWAP peak enhancement (gamma 5, Goda's 1 - 0.287 ln gamma), peak period and
    // direction from the ocean preset (g_swell), narrow spreading (s = 24).
    float swellHs = max(g_shape.y, 0.0);
    if (swellHs > 0.0)
    {
        float wps = 2.0 * PI / clamp(g_swell.x, 5.0, 20.0);
        float w4s = wps / omega;
        w4s = w4s * w4s * w4s * w4s;
        float sig = omega <= wps ? 0.07 : 0.09;
        float rS = exp(-(omega - wps) * (omega - wps) / (2.0 * sig * sig * wps * wps));
        const float gam = 5.0;
        float Ss = (5.0 / 16.0) * swellHs * swellHs * w4s / omega * exp(-1.25 * w4s);   // wp^4 / w^5 = w4s / w
        Ss *= pow(gam, rS) * (1.0 - 0.287 * log(gam));
        float sa = g_swell.y * (PI / 180.0);
        float2 sd = float2(wd.x * cos(sa) - wd.y * sin(sa), wd.x * sin(sa) + wd.y * cos(sa));
        float thetaS = atan2(k.y, k.x) - atan2(sd.y, sd.x);
        S += Ss * Spread(thetaS, 24.0);
    }
    float dk = 2.0 * PI / L;
    float damp = exp(-kl * kl * g_shape.z * g_shape.z);
    // variance of the real field = sum 2|h0|^2 = integral of S  ->  |h0|^2 = S dk^2 / 2 (GPU test: tests/water_fft_check.py)
    float a = sqrt(max(0.5 * S * dOmegaDk / kl * dk * dk, 0.0)) * damp * g_shape.w * BandGain(kl);
    uint2 idx = uint2(n + N / 2) % N;
    return Gauss(idx, cascade, (uint)g_tile.w) * a * 0.70710678;   // E|xi|^2 = 1
}

[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
    uint c = id.z;
    float L = c == 0 ? g_tile.x : (c == 1 ? g_tile.y : g_tile.z);
    float kLo = c == 0 ? g_cut.x : (c == 1 ? g_cut.y : g_cut.z);
    float kHi = c == 0 ? g_cut.y : (c == 1 ? g_cut.z : g_cut.w);
    int2 n = int2(id.xy) - N / 2;
    float2 hk = Amplitude(n, c, L, kLo, kHi);
    float2 hmk = Amplitude(-n, c, L, kLo, kHi);
    g_h0[id] = float4(hk, hmk.x, -hmk.y);
}
