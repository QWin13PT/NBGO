// ORIGINAL_HASH: 47d41359f6b415ce
// GAME_BUILD: 1.0.15.4
// Colour-grade pass (EID 15553): inImage + inColorLUT + inBloom → 2146.
// Fox source name: Tonemap_ps.hlsl (VERIFIED, disassembly 2026-10-03).
// Fidelity probe, re-written to Fox's order (our code, same maths):
//   c0 = image^2 ; c1 = min(bloom, 0.5) ; screen(c0, c1) ; sqrt ; FILTERLUT ; alpha = luma.
// Fidelity VERIFIED identical to vanilla (human 2026-10-03).
// Grade v1 on top: INI contrast/saturation (1.0 = vanilla) + dither before the 8-bit write.

#ifndef MGSVCS_IMAGE_SLOT
#define MGSVCS_IMAGE_SLOT 0
#endif
#ifndef MGSVCS_BLOOM_SLOT
#define MGSVCS_BLOOM_SLOT 7
#endif
#ifndef MGSVCS_LUT_SLOT
#define MGSVCS_LUT_SLOT 6
#endif
#ifndef MGSVCS_SAMPLER_SLOT
#define MGSVCS_SAMPLER_SLOT 11
#endif

#ifndef MGSVCS_GRADE_CONTRAST
#define MGSVCS_GRADE_CONTRAST 1.0
#endif
#ifndef MGSVCS_GRADE_SATURATION
#define MGSVCS_GRADE_SATURATION 1.0
#endif
#ifndef MGSVCS_GRADE_DITHER
#define MGSVCS_GRADE_DITHER 1
#endif

#define MGSVCS_TREG_I(n) t##n
#define MGSVCS_TREG(n) MGSVCS_TREG_I(n)
#define MGSVCS_SREG_I(n) s##n
#define MGSVCS_SREG(n) MGSVCS_SREG_I(n)

Texture2D inImage : register(MGSVCS_TREG(MGSVCS_IMAGE_SLOT));
Texture2D inColorLUT : register(MGSVCS_TREG(MGSVCS_LUT_SLOT));
Texture2D inBloom : register(MGSVCS_TREG(MGSVCS_BLOOM_SLOT));
// Fox binds g_samplerLinear_Clamp here; used for both bloom and LUT.
SamplerState inLinearClamp : register(MGSVCS_SREG(MGSVCS_SAMPLER_SLOT));

// 16³ LUT packed as a 256×16 strip; blue picks the slice. Matches Fox indexing.
float3 sample_filterlut(float3 rgb)
{
    float3 uvw = saturate(rgb) * (15.0 / 16.0);
    float slice = floor(uvw.b * 16.0) / 16.0;
    float t = (uvw.b - slice) * 16.0;
    float2 uv0 = float2(uvw.r / 16.0 + slice + 0.5 / 256.0, uvw.g + 0.5 / 16.0);
    float2 uv1 = uv0 + float2(1.0 / 16.0, 0.0);
    float3 a = inColorLUT.SampleLevel(inLinearClamp, uv0, 0).rgb;
    float3 b = inColorLUT.SampleLevel(inLinearClamp, uv1, 0).rgb;
    return lerp(a, b, t);
}

static const float3 kLumaWeights = float3(0.299, 0.587, 0.114);

// Interleaved gradient noise (Jimenez 2014): cheap, evenly spread per pixel.
float ign(float2 p)
{
    return frac(52.9829189 * frac(dot(p, float2(0.06711056, 0.00583715))));
}

float4 main(float4 position : SV_Position) : SV_Target
{
    uint w = 1;
    uint h = 1;
    inImage.GetDimensions(w, h);
    float2 size = float2((float)max(w, 1u), (float)max(h, 1u));
    int2 px = clamp(int2(position.xy), int2(0, 0), int2(size) - 1);

    // Image is gamma-2 encoded; square to get (approximately) linear.
    float3 c0 = inImage.Load(int3(px, 0)).rgb;
    c0 *= c0;

    // Bloom: bilinear, offset by 2 full-res pixels (Fox: pixelSize * 4 * 0.5), capped at 0.5.
    float2 uv = position.xy / size + 2.0 / size;
    float3 c1 = min(inBloom.SampleLevel(inLinearClamp, uv, 0).rgb, 0.5);

    // Screen blend: bright areas cannot exceed 1, so bloom softens instead of clipping.
    float3 c = saturate(c0 + c1 - c0 * c1);

    // Back to gamma-2 (Fox: c * rsqrt(max(c, 1/512))).
    c = c * rsqrt(max(c, 1.0 / 512.0));

    float3 rgb = sample_filterlut(c);

    // Saturation around Fox's own luma weights, then contrast around mid-grey (output encoding).
    float grey = dot(rgb, kLumaWeights);
    rgb = lerp(grey.xxx, rgb, MGSVCS_GRADE_SATURATION);
    rgb = saturate((rgb - 0.5) * MGSVCS_GRADE_CONTRAST + 0.5);

    // Fox writes alpha = luma; later passes may read it. Keep it before dither.
    float lum = dot(rgb, kLumaWeights);

#if MGSVCS_GRADE_DITHER
    // Triangular noise of ±1 step of 8-bit (1/255) so LUT gradients do not band.
    float n = ign(position.xy) + ign(position.xy + float2(47.0, 17.0)) - 1.0;
    rgb = saturate(rgb + n / 255.0);
#endif
    return float4(rgb, lum);
}
