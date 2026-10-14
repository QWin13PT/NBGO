// Film print grain (ADR-0047 step F3): drawn after anti-aliasing and before the HUD (mgsvcs_film.h film_grain_pass),
// over a copy of the graded, anti-aliased image. The grain is the negative's density noise: Gaussian per layer,
// partly shared between layers (seen mostly as brightness), clumped over about half a pixel, carried to the screen by
// the film's own slope at that brightness (table row 2). Same maths as tests/film_preview.py grain_post.
// FILM_GRAIN_VS = 1 builds the fullscreen-triangle vertex shader instead.

#ifndef FILM_GRAIN_VS
#define FILM_GRAIN_VS 0
#endif

#if FILM_GRAIN_VS
float4 main(uint vid : SV_VertexID) : SV_Position
{
    float2 uv = float2((vid << 1) & 2, vid & 2);
    return float4(uv * float2(2.0, -2.0) + float2(-1.0, 1.0), 0.0, 1.0);
}
#else
Texture2D<float4> g_src : register(t0);
Texture2D<float> g_tables : register(t1);   // row 2: d display-linear / d log10 E vs display-linear value

cbuffer GrainParams : register(b0)
{
    float4 g_g0;   // x density noise per pixel (sigma, already scaled to the pixel size), y colour share (0..1),
                   // z seed (changes 24 times a second, or every frame), w 1 = the target view is sRGB (decodes itself)
    float4 g_g1;   // x table size, y neighbour weight (clumping), zw unused
};

// Negative layer gammas (mgsvcs_film_model.h film_defaults) and relative graininess of the layers (blue grainiest).
static const float3 kGamma = float3(0.60, 0.62, 0.66);
static const float3 kLayer = float3(1.0, 0.9, 1.4);

uint hash(uint3 v)
{
    v = v * 1664525u + 1013904223u;
    v.x += v.y * v.z;
    v.y += v.z * v.x;
    v.z += v.x * v.y;
    v ^= v >> 16u;
    v.x += v.y * v.z;
    v.y += v.z * v.x;
    v.z += v.x * v.y;
    return v.x ^ v.y ^ v.z;
}

// Standard normal from two hashed uniforms (Box-Muller).
float gauss(int2 p, uint layer)
{
    uint s = asuint(g_g0.z);
    uint a = hash(uint3(uint2(p), s * 4u + layer));
    uint b = hash(uint3(uint2(p) + 7919u, s * 4u + layer + 101u));
    float u1 = max((float)(a & 0xffffffu) / 16777216.0, 1e-7);
    float u2 = (float)(b & 0xffffffu) / 16777216.0;
    return sqrt(-2.0 * log(u1)) * cos(6.2831853 * u2);
}

// Clumped noise of unit variance: the pixel plus its four neighbours.
float clumped(int2 p, uint layer)
{
    float w = g_g1.y;
    float n = gauss(p, layer) + w * (gauss(p + int2(1, 0), layer) + gauss(p - int2(1, 0), layer) +
        gauss(p + int2(0, 1), layer) + gauss(p - int2(0, 1), layer));
    return n / sqrt(1.0 + 4.0 * w * w);
}

float slope(float v)
{
    float n = g_g1.x;
    float x = saturate(v) * (n - 1.0);
    int i0 = (int)floor(x);
    int i1 = min(i0 + 1, (int)n - 1);
    return lerp(g_tables.Load(int3(i0, 2, 0)), g_tables.Load(int3(i1, 2, 0)), x - (float)i0);
}

float3 srgb_decode(float3 v)
{
    v = saturate(v);
    return v <= 0.04045 ? v / 12.92 : pow((v + 0.055) / 1.055, 2.4);
}

float3 srgb_encode(float3 x)
{
    x = saturate(x);
    return x <= 0.0031308 ? x * 12.92 : 1.055 * pow(x, 1.0 / 2.4) - 0.055;
}

float4 main(float4 position : SV_Position) : SV_Target
{
    int2 p = int2(position.xy);
    float4 src = g_src.Load(int3(p, 0));
    float3 lin = g_g0.w > 0.5 ? src.rgb : srgb_decode(src.rgb);
    float common = clumped(p, 3u);
    float3 own = float3(clumped(p, 0u), clumped(p, 1u), clumped(p, 2u));
    float3 n = sqrt(1.0 - g_g0.y) * common + sqrt(g_g0.y) * own;
    float3 dlogE = g_g0.x * kLayer * n / kGamma;
    float3 k = float3(slope(lin.r), slope(lin.g), slope(lin.b));
    float3 outLin = saturate(lin + k * dlogE);
    return float4(g_g0.w > 0.5 ? outLin : srgb_encode(outLin), src.a);
}
#endif
