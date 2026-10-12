// Volumetric clouds: the noise volumes, generated once at start-up (no game or third-party assets). Tileable in all axes.
//   CLOUD_NOISE_PASS 0: base 128^3 RGBA8: r Perlin-Worley (Perlin fbm remapped by low Worley fbm), g/b/a Worley fbm at 4/8/16 cells
//   CLOUD_NOISE_PASS 1: detail 32^3 RGBA8: r/g/b Worley fbm at 2/4/8 cells
//   CLOUD_NOISE_PASS 2: weather map 512^2 RGBA16F: r coverage field (fbm + Worley clumps, spread over 0..1), g type field,
//                       b wetness field, a cirrus field (fbm stretched along x: streaks)
// b0: x seed. u0: the volume / map.
#ifndef CLOUD_NOISE_PASS
#define CLOUD_NOISE_PASS 0
#endif

cbuffer cNoise : register(b0)
{
    float4 g_seed;   // x seed
};

#if CLOUD_NOISE_PASS == 2
RWTexture2D<float4> g_out : register(u0);
#else
RWTexture3D<float4> g_out : register(u0);
#endif

uint3 Pcg3(uint3 v)
{
    v = v * 1664525u + 1013904223u;
    v.x += v.y * v.z;
    v.y += v.z * v.x;
    v.z += v.x * v.y;
    v ^= v >> 16u;
    v.x += v.y * v.z;
    v.y += v.z * v.x;
    v.z += v.x * v.y;
    return v;
}

float3 Hash3(int3 c)
{
    uint s = (uint)g_seed.x;
    return float3(Pcg3(uint3(c) + uint3(s, s * 7u + 3u, s * 13u + 5u))) * (1.0 / 4294967296.0);
}

// 1 - distance to the nearest feature point (one per cell), cells = cells per tile, p in tile units 0..1
float Worley(float3 p, int cells)
{
    float3 x = p * cells;
    int3 c = int3(floor(x));
    float3 f = x - c;
    float d2 = 9.0;
    [unroll]
    for (int k = -1; k <= 1; ++k)
    {
        [unroll]
        for (int j = -1; j <= 1; ++j)
        {
            [unroll]
            for (int i = -1; i <= 1; ++i)
            {
                int3 o = int3(i, j, k);
                int3 cc = int3(uint3(c + o + cells * 16) % (uint)cells);   // never negative here: unsigned modulo
                float3 v = float3(o) + Hash3(cc) - f;
                d2 = min(d2, dot(v, v));
            }
        }
    }
    return saturate(1.0 - sqrt(d2));
}

// stretched to about 0..1 (measured by tests/cloud_preview.cpp: raw 5th..95th percentiles 0.29..0.67)
float WorleyFbm(float3 p, int cells)
{
    float w = Worley(p, cells) * 0.625 + Worley(p, cells * 2) * 0.25 + Worley(p, cells * 4) * 0.125;
    return saturate((w - 0.24) / 0.48);
}

float3 Grad(int3 c, int3 period)
{
    float3 h = Hash3(int3(uint3(c + period * 16) % uint3(period)) + int3(101, 211, 307));
    float z = h.x * 2.0 - 1.0;
    float a = h.y * 6.2831853;
    float s = sqrt(max(1.0 - z * z, 0.0));
    return float3(s * cos(a), s * sin(a), z);
}

// tileable gradient noise, -1..1 (about); period = lattice cells per tile on each axis
float Perlin(float3 p, int3 period)
{
    float3 x = p * period;
    int3 c = int3(floor(x));
    float3 f = x - c;
    float3 u = f * f * f * (f * (f * 6.0 - 15.0) + 10.0);
    float n000 = dot(Grad(c + int3(0, 0, 0), period), f - float3(0, 0, 0));
    float n100 = dot(Grad(c + int3(1, 0, 0), period), f - float3(1, 0, 0));
    float n010 = dot(Grad(c + int3(0, 1, 0), period), f - float3(0, 1, 0));
    float n110 = dot(Grad(c + int3(1, 1, 0), period), f - float3(1, 1, 0));
    float n001 = dot(Grad(c + int3(0, 0, 1), period), f - float3(0, 0, 1));
    float n101 = dot(Grad(c + int3(1, 0, 1), period), f - float3(1, 0, 1));
    float n011 = dot(Grad(c + int3(0, 1, 1), period), f - float3(0, 1, 1));
    float n111 = dot(Grad(c + int3(1, 1, 1), period), f - float3(1, 1, 1));
    float nx00 = lerp(n000, n100, u.x);
    float nx10 = lerp(n010, n110, u.x);
    float nx01 = lerp(n001, n101, u.x);
    float nx11 = lerp(n011, n111, u.x);
    return lerp(lerp(nx00, nx10, u.y), lerp(nx01, nx11, u.y), u.z) * 1.6;
}

float PerlinFbm(float3 p, int3 period, int octaves)
{
    float s = 0.0;
    float a = 0.5;
    float w = 0.0;
    for (int i = 0; i < octaves; ++i)
    {
        s += Perlin(p, period) * a;
        w += a;
        a *= 0.5;
        period *= 2;
    }
    return s / w;
}

float Remap01(float v, float lo, float hi, float nlo, float nhi)
{
    return nlo + (v - lo) / max(hi - lo, 1e-5) * (nhi - nlo);
}

#if CLOUD_NOISE_PASS == 2
[numthreads(8, 8, 1)]
#else
[numthreads(4, 4, 4)]
#endif
void main(uint3 id : SV_DispatchThreadID)
{
#if CLOUD_NOISE_PASS == 0
    float3 p = (float3(id) + 0.5) / 128.0;
    float perlin = saturate(PerlinFbm(p, 4, 4) * 0.5 + 0.5);
    float w4 = WorleyFbm(p, 4);
    float pw = saturate(Remap01(perlin, 0.0, 1.0, w4, 1.0));
    pw = saturate((pw - 0.45) / 0.5);   // stretched to about 0..1
    g_out[id] = float4(pw, w4, WorleyFbm(p, 8), WorleyFbm(p, 16));
#elif CLOUD_NOISE_PASS == 1
    float3 p = (float3(id) + 0.5) / 32.0;
    g_out[id] = float4(WorleyFbm(p, 2), WorleyFbm(p, 4), WorleyFbm(p, 8), 1.0);
#else
    float2 uv = (float2(id.xy) + 0.5) / 512.0;
    float3 p = float3(uv.x, 0.31, uv.y);
    // coverage: smooth fbm only (cloudier and clearer regions a few km wide); single clouds come from the 3D noise, not from
    // this map (cells drawn here get extruded into walls)
    float big = PerlinFbm(p, 4, 4);
    float cov = saturate(0.5 + big * 1.6);
    float type = saturate(0.5 + PerlinFbm(float3(uv.x, 0.77, uv.y), 2, 3) * 1.4);
    float wet = saturate(0.5 + PerlinFbm(float3(uv.x, 0.11, uv.y), 4, 3) * 1.4);
    // cirrus: streaks along x (2 lattice cells along x, 16 across z, both whole numbers so the map still tiles)
    float cirrus = saturate(0.5 + PerlinFbm(p, int3(2, 4, 16), 4) * 1.8);
    g_out[id.xy] = float4(cov, type, wet, cirrus);
#endif
}
