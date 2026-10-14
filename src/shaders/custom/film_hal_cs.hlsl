// Film print halation (ADR-0047 step F2): the scene light that the negative's bottom (red) layer gets a second time,
// after it bounced off the film base. Quarter resolution, two kinds of dispatch:
//   FILM_HAL_DOWN = 1 : grade input (8-bit, sRGB-encoded) -> scene light luminance, 4x4 box per texel
//                       (same inverse as the grade's film path: table row 0 on the brightest channel).
//   FILM_HAL_DOWN = 0 : separable Gaussian, direction g_h0.xy, radius g_h0.z texels (sigma = radius / 3).
// The grade's film path adds strength x this x (1, 0.35, 0.05) to the scene light before the print.

#ifndef FILM_HAL_DOWN
#define FILM_HAL_DOWN 0
#endif

cbuffer HalParams : register(b0)
{
    float4 g_h0;   // down: xy source size, z table size; blur: xy direction, z radius in texels, w sigma
    float4 g_h1;   // xy destination size
};

RWTexture2D<float> g_dst : register(u0);

#if FILM_HAL_DOWN
Texture2D<float4> g_image : register(t0);
Texture2D<float> g_tables : register(t1);

static const float3 kLuma = float3(0.2126, 0.7152, 0.0722);

float inv_curve(float m)
{
    float n = g_h0.z;
    float x = saturate(m) * (n - 1.0);
    int i0 = (int)floor(x);
    int i1 = min(i0 + 1, (int)n - 1);
    return lerp(g_tables.Load(int3(i0, 0, 0)), g_tables.Load(int3(i1, 0, 0)), x - (float)i0);
}

float3 srgb_decode(float3 v)
{
    v = saturate(v);
    return v <= 0.04045 ? v / 12.92 : pow((v + 0.055) / 1.055, 2.4);
}

[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
    if (any(id.xy >= (uint2)g_h1.xy))
    {
        return;
    }
    float acc = 0.0;
    int2 src = int2(g_h0.xy) - 1;
    [unroll]
    for (int y = 0; y < 4; ++y)
    {
        [unroll]
        for (int x = 0; x < 4; ++x)
        {
            float3 lin = srgb_decode(g_image.Load(int3(min(int2(id.xy * 4) + int2(x, y), src), 0)).rgb);
            float m = max(max(lin.r, lin.g), lin.b);
            acc += dot(lin, kLuma) * exp2(inv_curve(m)) / max(m, 1e-6);
        }
    }
    g_dst[id.xy] = acc / 16.0;
}
#else
Texture2D<float> g_src : register(t0);

[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
    if (any(id.xy >= (uint2)g_h1.xy))
    {
        return;
    }
    int r = (int)g_h0.z;
    float inv2s2 = 0.5 / max(g_h0.w * g_h0.w, 1e-4);
    int2 dir = int2(g_h0.xy);
    int2 hi = int2(g_h1.xy) - 1;
    float acc = 0.0;
    float wsum = 0.0;
    for (int k = -r; k <= r; ++k)
    {
        float w = exp(-(float)(k * k) * inv2s2);
        acc += w * g_src.Load(int3(clamp(int2(id.xy) + dir * k, int2(0, 0), hi), 0));
        wsum += w;
    }
    g_dst[id.xy] = acc / wsum;
}
#endif
