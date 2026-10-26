// Ocean v2 wave simulation: an HLSL port of GodotOceanWaves (2Retr0, MIT, https://github.com/2Retr0/GodotOceanWaves),
// assets/shaders/compute/*.glsl, kept as close to the original as HLSL allows (human 2026-10-25: "discard our ocean water
// and try this implementation"). One file, one entry point per original compute shader:
//   spectrum_main   spectrum_compute.glsl   TMA spectrum (JONSWAP x Kitaigorodskii depth) x Hasselmann / flat spread
//   modulate_main   spectrum_modulate.glsl  h(k, t) and its gradients, packed as 4 complex spectra (8 real fields)
//   butterfly_main  fft_butterfly.glsl      Stockham butterfly factors (once per map size)
//   fft_main        fft_compute.glsl        one row-wise FFT pass (MAP_SIZE threads per row, groupshared ping-pong)
//   transpose_main  transpose.glsl          32x32 tiled transpose (rows -> columns for the second pass)
//   unpack_main     fft_unpack.glsl         displacement map + (gradient, dDx/dx, foam) map, foam grown / decayed in place
// Sources named by the original: Tessendorf "Simulating Ocean Water", Horvath "Empirical Directional Wave Spectra for
// Computer Graphics", Matusiak (real-valued FFT packing), OTFFT Stockham DIT (Takuya Okahisa, MIT).
//
// Original copyright (MIT): Copyright (c) 2024 Ethan Truong (2Retr0). Permission is hereby granted, free of charge, to any person
// obtaining a copy of this software and associated documentation files (the "Software"), to deal in the Software without
// restriction, including without limitation the rights to use, copy, modify, merge, publish, distribute, sublicense,
// and/or sell copies of the Software, and to permit persons to whom the Software is furnished to do so, subject to the
// following conditions: The above copyright notice and this permission notice shall be included in all copies or
// substantial portions of the Software. THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND.
//
// Differences from the original (HLSL / D3D11 only): push constants -> cbuffer b0; the butterfly indices are stored as
// uints in a struct (the original bit-casts them into a vec4 float buffer); MAP_SIZE is a compile-time define (the FFT's
// thread count); the spectrum texture is read through an SRV in the modulate pass.

#ifndef MAP_SIZE
#define MAP_SIZE 512
#endif
#define PI (3.141592653589793)
#define G (9.81)
#define NUM_SPECTRA (4u)

cbuffer cOcean2 : register(b0)
{
    int2 g_seed;
    float2 g_tileLength;
    float g_alpha;
    float g_peakFrequency;
    float g_windSpeed;
    float g_angle;
    float g_depth;
    float g_swell;
    float g_detail;
    float g_spread;
    uint g_cascade;
    uint g_mapSize;
    uint g_numStages;
    float g_heightScale;   // ours: x the slopes and the whitecap test (the game's wave height; 1 = the original)
    float g_time;
    float g_whitecap;
    float g_foamGrowRate;
    float g_foamDecayRate;
};

struct Butterfly
{
    uint2 readIndices;
    float2 twiddle;
};

// HLSL's tanh is (e^2x - 1) / (e^2x + 1): e^2x overflows past x ~ 44 and gives inf / inf = NaN (GLSL's does not); the
// dispersion relation calls it with k x depth up to ~2000. tanh(15) is 1 in single precision.
float TanhSafe(float x)
{
    return tanh(clamp(x, -15.0, 15.0));
}

float2 MulComplex(float2 a, float2 b)
{
    return float2(a.x * b.x - a.y * b.y, a.x * b.y + a.y * b.x);
}

float2 ConjComplex(float2 x)
{
    return float2(x.x, -x.y);
}

float2 ExpComplex(float x)
{
    return float2(cos(x), sin(x));
}

// (cascade, layer, x, y) -> index into the FFT buffer: map^2 x 4 spectra x 2 (ping-pong regions) per cascade
uint FftIndex(uint cascade, uint region, uint layer, uint2 xy)
{
    return cascade * g_mapSize * g_mapSize * NUM_SPECTRA * 2u + region * NUM_SPECTRA * g_mapSize * g_mapSize +
           layer * g_mapSize * g_mapSize + xy.y * g_mapSize + xy.x;
}

// ------------------------------------------------------------------ spectrum_compute.glsl
#ifdef OCEAN2_SPECTRUM
RWTexture2DArray<float4> g_spectrumOut : register(u0);

// Source: https://www.shadertoy.com/view/Xt3cDn
float2 Hash(uint2 x)
{
    uint h32 = x.y + 374761393u + x.x * 3266489917u;
    h32 = 2246822519u * (h32 ^ (h32 >> 15));
    h32 = 3266489917u * (h32 ^ (h32 >> 13));
    uint n = h32 ^ (h32 >> 16);
    uint2 rz = uint2(n, n * 48271u);
    return float2((rz >> 1) & uint2(0x7FFFFFFFu, 0x7FFFFFFFu)) / float(0x7FFFFFFF);
}

// Box-Muller: a sample of a 2D bivariate normal distribution
float2 Gaussian(float2 x)
{
    float r = sqrt(-2.0 * log(max(x.x, 1e-30)));
    float theta = 2.0 * PI * x.y;
    return float2(r * cos(theta), r * sin(theta));
}

// dispersion relation and its derivative w.r.t. k (finite depth)
float2 DispersionRelation(float k)
{
    float a = k * g_depth;
    float b = TanhSafe(a);
    float w = sqrt(G * k * b);
    float dw = 0.5 * G * (b + a * (1.0 - b * b)) / w;
    return float2(w, dw);
}

// normalisation of the Longuet-Higgins function (the original's approximation)
float LonguetHigginsNormalization(float s)
{
    float a = sqrt(s);
    return (s < 0.4) ? (0.5 / PI) + s * (0.220636 + s * (-0.109 + s * 0.090)) : rsqrt(PI) * (a * 0.5 + (1.0 / a) * 0.0625);
}

float LonguetHigginsFunction(float s, float theta)
{
    return LonguetHigginsNormalization(s) * pow(abs(cos(theta * 0.5)), 2.0 * s);
}

float HasselmannDirectionalSpread(float w, float wp, float windSpeed, float theta)
{
    float p = w / wp;
    float s = (w <= wp) ? 6.97 * pow(abs(p), 4.06) : 9.77 * pow(abs(p), -2.33 - 1.45 * (windSpeed * wp / G - 1.17));
    float sXi = 16.0 * TanhSafe(wp / w) * g_swell * g_swell;
    return LonguetHigginsFunction(s + sXi, theta - g_angle);
}

float TmaSpectrum(float w, float wp, float alpha)
{
    const float beta = 1.25;
    const float gamma = 3.3;
    float sigma = (w <= wp) ? 0.07 : 0.09;
    float r = exp(-(w - wp) * (w - wp) / (2.0 * sigma * sigma * wp * wp));
    float jonswap = (alpha * G * G) / pow(w, 5.0) * exp(-beta * pow(wp / w, 4.0)) * pow(gamma, r);
    float wh = min(w * sqrt(g_depth / G), 2.0);
    float kitaigorodskii = (wh <= 1.0) ? 0.5 * wh * wh : 1.0 - 0.5 * (2.0 - wh) * (2.0 - wh);
    return jonswap * kitaigorodskii;
}

float2 SpectrumAmplitude(int2 id, int2 mapSize)
{
    float2 dk = 2.0 * PI / g_tileLength;
    float2 kVec = (float2(id) - float2(mapSize) * 0.5) * dk;
    float k = length(kVec) + 1e-6;
    // GLSL atan(y, x) with y = k.x, x = k.y; HLSL's atan2(0, 0) is NaN (the k = 0 texel, amplitude 0 anyway)
    float theta = (kVec.x == 0.0 && kVec.y == 0.0) ? 0.0 : atan2(kVec.x, kVec.y);
    float2 dispersion = DispersionRelation(k);
    float w = dispersion.x;
    float wNorm = dispersion.y / k * dk.x * dk.y;
    float s = TmaSpectrum(w, g_peakFrequency, g_alpha);
    float d = lerp(0.5 / PI, HasselmannDirectionalSpread(w, g_peakFrequency, g_windSpeed, theta), 1.0 - g_spread) *
              exp(-(1.0 - g_detail) * (1.0 - g_detail) * k * k);
    return Gaussian(Hash(uint2(id + g_seed))) * sqrt(2.0 * s * d * wNorm);
}

[numthreads(16, 16, 1)]
void spectrum_main(uint3 dtid : SV_DispatchThreadID)
{
    int2 dims = int2(g_mapSize, g_mapSize);
    int2 id0 = int2(dtid.xy);
    int2 id1 = int2((uint2(dims) - dtid.xy) % uint2(dims));   // GLSL mod(-id0, dims): (map - id) % map, always positive
    g_spectrumOut[uint3(dtid.xy, g_cascade)] = float4(SpectrumAmplitude(id0, dims), ConjComplex(SpectrumAmplitude(id1, dims)));
}
#endif

// ------------------------------------------------------------------ spectrum_modulate.glsl
#ifdef OCEAN2_MODULATE
Texture2DArray<float4> g_spectrumIn : register(t0);
RWStructuredBuffer<float2> g_fft : register(u0);

float DispersionRelation(float k)
{
    return sqrt(G * k * TanhSafe(k * g_depth));
}

[numthreads(16, 16, 1)]
void modulate_main(uint3 dtid : SV_DispatchThreadID)
{
    float2 dims = float2(g_mapSize, g_mapSize);
    float2 kVec = (float2(dtid.xy) - dims * 0.5) * 2.0 * PI / g_tileLength;
    float k = length(kVec) + 1e-6;
    float2 kUnit = kVec / k;

    float4 h0 = g_spectrumIn.Load(int4(dtid.xy, g_cascade, 0));   // xy = h0(k), zw = conj(h0(-k))
    float dispersion = DispersionRelation(k) * g_time;
    float2 modulation = ExpComplex(dispersion);
    float2 h = MulComplex(h0.xy, modulation) + MulComplex(h0.zw, ConjComplex(modulation));
    float2 hInv = float2(-h.y, h.x);

    float2 hx = hInv * kUnit.y;
    float2 hy = h;
    float2 hz = hInv * kUnit.x;
    // (the original accesses the k vectors yx here: kept)
    float2 dhyDx = hInv * kVec.y;
    float2 dhyDz = hInv * kVec.x;
    float2 dhxDx = -h * kVec.y * kUnit.y;
    float2 dhzDz = -h * kVec.x * kUnit.x;
    float2 dhzDx = -h * kVec.y * kUnit.x;

    // h is Hermitian (the IFFT is real): two real fields per complex FFT
    g_fft[FftIndex(g_cascade, 0u, 0u, dtid.xy)] = float2(hx.x - hy.y, hx.y + hy.x);
    g_fft[FftIndex(g_cascade, 0u, 1u, dtid.xy)] = float2(hz.x - dhyDx.y, hz.y + dhyDx.x);
    g_fft[FftIndex(g_cascade, 0u, 2u, dtid.xy)] = float2(dhyDz.x - dhxDx.y, dhyDz.y + dhxDx.x);
    g_fft[FftIndex(g_cascade, 0u, 3u, dtid.xy)] = float2(dhzDz.x - dhzDx.y, dhzDz.y + dhzDx.x);
}
#endif

// ------------------------------------------------------------------ fft_butterfly.glsl
#ifdef OCEAN2_BUTTERFLY
RWStructuredBuffer<Butterfly> g_butterflyOut : register(u0);

[numthreads(64, 1, 1)]
void butterfly_main(uint3 dtid : SV_DispatchThreadID)
{
    uint col = dtid.x;     // column in row (0 .. map / 2 - 1)
    uint stage = dtid.y;   // stage of the FFT
    uint stride = 1u << stage, mid = g_mapSize >> (stage + 1u);
    uint i = col >> stage, j = col % stride;
    float2 tw = ExpComplex(PI / float(stride) * float(j));
    uint r0 = stride * (i + 0u) + j, r1 = stride * (i + mid) + j;
    uint w0 = stride * (2u * i + 0u) + j, w1 = stride * (2u * i + 1u) + j;
    Butterfly b;
    b.readIndices = uint2(r0, r1);
    b.twiddle = tw;
    g_butterflyOut[stage * g_mapSize + w0] = b;
    b.twiddle = -tw;
    g_butterflyOut[stage * g_mapSize + w1] = b;
}
#endif

// ------------------------------------------------------------------ fft_compute.glsl (Stockham DIT, one row per group)
#ifdef OCEAN2_FFT
StructuredBuffer<Butterfly> g_butterfly : register(t0);
RWStructuredBuffer<float2> g_fft : register(u0);
groupshared float2 s_row[2 * MAP_SIZE];

[numthreads(MAP_SIZE, 1, 1)]
void fft_main(uint3 dtid : SV_DispatchThreadID)
{
    uint col = dtid.x;
    uint2 xy = dtid.xy;          // col, row
    uint spectrum = dtid.z;      // which of the 4 packed spectra
    s_row[col] = g_fft[FftIndex(g_cascade, 0u, spectrum, xy)];
    for (uint stage = 0u; stage < g_numStages; ++stage)
    {
        GroupMemoryBarrierWithGroupSync();
        uint rd = stage % 2u, wr = (stage + 1u) % 2u;
        Butterfly b = g_butterfly[stage * g_mapSize + col];
        float2 upper = s_row[rd * MAP_SIZE + b.readIndices.x];
        float2 lower = s_row[rd * MAP_SIZE + b.readIndices.y];
        s_row[wr * MAP_SIZE + col] = upper + MulComplex(lower, b.twiddle);
    }
    g_fft[FftIndex(g_cascade, 1u, spectrum, xy)] = s_row[(g_numStages % 2u) * MAP_SIZE + col];
}
#endif

// ------------------------------------------------------------------ transpose.glsl (region 1 -> region 0, transposed)
#ifdef OCEAN2_TRANSPOSE
RWStructuredBuffer<float2> g_fft : register(u0);
groupshared float2 s_tile[32][33];

[numthreads(32, 32, 1)]
void transpose_main(uint3 dtid : SV_DispatchThreadID, uint3 gid : SV_GroupID, uint3 gtid : SV_GroupThreadID)
{
    uint spectrum = dtid.z;
    s_tile[gtid.y][gtid.x] = g_fft[FftIndex(g_cascade, 1u, spectrum, dtid.xy)];
    GroupMemoryBarrierWithGroupSync();
    uint2 xy = gid.yx * 32u + gtid.xy;
    g_fft[FftIndex(g_cascade, 0u, spectrum, xy)] = s_tile[gtid.x][gtid.y];
}
#endif

// ------------------------------------------------------------------ fft_unpack.glsl
#ifdef OCEAN2_UNPACK
StructuredBuffer<float2> g_fftIn : register(t0);
RWTexture2DArray<float4> g_displacementMap : register(u0);
RWTexture2DArray<float4> g_normalMap : register(u1);   // read-write: foam in .a carries over between updates
groupshared float2 s_tile[NUM_SPECTRA][16][16];

[numthreads(16, 16, 2)]
void unpack_main(uint3 dtid : SV_DispatchThreadID, uint3 gtid : SV_GroupThreadID)
{
    uint2 xy = dtid.xy;
    uint3 id = uint3(xy, g_cascade);
    // x (-1)^(x + y): the IFFT output's ifftshift
    float signShift = -2.0 * float((xy.x & 1u) ^ (xy.y & 1u)) + 1.0;
    s_tile[gtid.z * 2u][gtid.y][gtid.x] = g_fftIn[FftIndex(g_cascade, 1u, gtid.z * 2u, xy)];
    s_tile[gtid.z * 2u + 1u][gtid.y][gtid.x] = g_fftIn[FftIndex(g_cascade, 1u, gtid.z * 2u + 1u, xy)];
    GroupMemoryBarrierWithGroupSync();
    if (gtid.z == 0u)
    {
        float hx = s_tile[0][gtid.y][gtid.x].x;
        float hy = s_tile[0][gtid.y][gtid.x].y;
        float hz = s_tile[1][gtid.y][gtid.x].x;
        g_displacementMap[id] = float4(hx, hy, hz, 0.0) * signShift;
    }
    else
    {
        // (ours) scaled with the wave height the draw applies to the displacement, so a lower sea is also less steep and
        // breaks less; the original has no height scale (1)
        float hsc = signShift * g_heightScale;
        float dhyDx = s_tile[1][gtid.y][gtid.x].y * hsc;
        float dhyDz = s_tile[2][gtid.y][gtid.x].x * hsc;
        float dhxDx = s_tile[2][gtid.y][gtid.x].y * hsc;
        float dhzDz = s_tile[3][gtid.y][gtid.x].x * hsc;
        float dhzDx = s_tile[3][gtid.y][gtid.x].y * hsc;
        float jacobian = (1.0 + dhxDx) * (1.0 + dhzDz) - dhzDx * dhzDx;
        float foamFactor = -min(0.0, jacobian - g_whitecap);
        float foam = g_normalMap[id].a;
        foam *= exp(-g_foamDecayRate);
        foam += foamFactor * g_foamGrowRate;
        foam = clamp(foam, 0.0, 1.0);
        float2 gradient = float2(dhyDx, dhyDz) / (1.0 + abs(float2(dhxDx, dhzDz)));
        g_normalMap[id] = float4(gradient, dhxDx, foam);
    }
}
#endif
