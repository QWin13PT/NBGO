// ORIGINAL_HASH: 47d41359f6b415ce
// GAME_BUILD: 1.0.15.4
// Colour-grade pass (EID 15553): inImage + inColorLUT + inBloom → 2146.
// Fidelity probe: sample Fox's 16³ FILTERLUT (256×16 strip) then add inBloom.
// GRADE ON should nearly match vanilla. Additive mix is HYPOTHESIS.

#ifndef MGSVCS_IMAGE_SLOT
#define MGSVCS_IMAGE_SLOT 0
#endif
#ifndef MGSVCS_BLOOM_SLOT
#define MGSVCS_BLOOM_SLOT 2
#endif
#ifndef MGSVCS_LUT_SLOT
#define MGSVCS_LUT_SLOT 1
#endif
#ifndef MGSVCS_SAMPLER_SLOT
#define MGSVCS_SAMPLER_SLOT 0
#endif

#define MGSVCS_TREG_I(n) t##n
#define MGSVCS_TREG(n) MGSVCS_TREG_I(n)
#define MGSVCS_SREG_I(n) s##n
#define MGSVCS_SREG(n) MGSVCS_SREG_I(n)

Texture2D inImage : register(MGSVCS_TREG(MGSVCS_IMAGE_SLOT));
Texture2D inColorLUT : register(MGSVCS_TREG(MGSVCS_LUT_SLOT));
Texture2D inBloom : register(MGSVCS_TREG(MGSVCS_BLOOM_SLOT));
SamplerState inLutSampler : register(MGSVCS_SREG(MGSVCS_SAMPLER_SLOT));

float3 sample_filterlut(float3 rgb)
{
    rgb = saturate(rgb);
    const float n = 16.0;
    float blue = rgb.b * (n - 1.0);
    float s0 = floor(blue);
    float t = saturate(blue - s0);
    float2 texel = float2(1.0 / (n * n), 1.0 / n);
    float2 uv0;
    uv0.x = (rgb.r * (n - 1.0) + 0.5) * texel.x + s0 * (1.0 / n);
    uv0.y = (rgb.g * (n - 1.0) + 0.5) * texel.y;
    float2 uv1 = uv0;
    uv1.x = uv0.x + (1.0 / n);
    float3 a = inColorLUT.SampleLevel(inLutSampler, uv0, 0).rgb;
    float3 b = inColorLUT.SampleLevel(inLutSampler, uv1, 0).rgb;
    return lerp(a, b, t);
}

float4 main(float4 position : SV_Position) : SV_Target
{
    uint src_w = 1;
    uint src_h = 1;
    inImage.GetDimensions(src_w, src_h);
    src_w = max(src_w, 1u);
    src_h = max(src_h, 1u);
    int2 maxp = int2((int)src_w - 1, (int)src_h - 1);
    maxp = max(maxp, int2(0, 0));
    int2 px = clamp(int2(position.xy), int2(0, 0), maxp);
    float3 rgb = sample_filterlut(inImage.Load(int3(px, 0)).rgb);

    uint bw = 1;
    uint bh = 1;
    inBloom.GetDimensions(bw, bh);
    bw = max(bw, 1u);
    bh = max(bh, 1u);
    float2 uv = (float2(px) + 0.5) / float2((float)src_w, (float)src_h);
    int2 bt = int2(uv * float2((float)bw, (float)bh));
    bt = clamp(bt, int2(0, 0), int2((int)bw - 1, (int)bh - 1));
    rgb += inBloom.Load(int3(bt, 0)).rgb;
    return float4(rgb, 1.0);
}
