// GAME_BUILD: 1.0.15.4
// Separable Gaussian convolution for the 480×270 bloom ping-pong.
// AXIS 0 = horizontal (e0d3afb9baf01d49, EID 14512 HYPOTHESIS).
// AXIS 1 = vertical   (6630cf9525bb2503, EID 14527 HYPOTHESIS).
// Not FFT / Unreal-style spectral convolution (ADR-0019).

#ifndef MGSVCS_IMAGE_SLOT
#define MGSVCS_IMAGE_SLOT 0
#endif
#ifndef MGSVCS_BLOOM_AXIS
#define MGSVCS_BLOOM_AXIS 0
#endif
#ifndef MGSVCS_BLOOM_INTENSITY
#define MGSVCS_BLOOM_INTENSITY 1.0
#endif

#define MGSVCS_TREG_I(n) t##n
#define MGSVCS_TREG(n) MGSVCS_TREG_I(n)

Texture2D inImage : register(MGSVCS_TREG(MGSVCS_IMAGE_SLOT));

// 7-tap Gaussian, sigma ~1.5 (tighter than the first 9-tap). Center + three pairs = 1.0.
static const float kW[4] = {
    0.2707,
    0.2167,
    0.1113,
    0.0366
};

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
#if MGSVCS_BLOOM_AXIS
    int2 stepv = int2(0, 1);
#else
    int2 stepv = int2(1, 0);
#endif
    float3 acc = inImage.Load(int3(px, 0)).rgb * kW[0];
    acc += inImage.Load(int3(clamp(px + stepv * 1, int2(0, 0), maxp), 0)).rgb * kW[1];
    acc += inImage.Load(int3(clamp(px - stepv * 1, int2(0, 0), maxp), 0)).rgb * kW[1];
    acc += inImage.Load(int3(clamp(px + stepv * 2, int2(0, 0), maxp), 0)).rgb * kW[2];
    acc += inImage.Load(int3(clamp(px - stepv * 2, int2(0, 0), maxp), 0)).rgb * kW[2];
    acc += inImage.Load(int3(clamp(px + stepv * 3, int2(0, 0), maxp), 0)).rgb * kW[3];
    acc += inImage.Load(int3(clamp(px - stepv * 3, int2(0, 0), maxp), 0)).rgb * kW[3];
#if MGSVCS_BLOOM_AXIS
    acc *= (float)MGSVCS_BLOOM_INTENSITY;
#endif
    return float4(acc, 1.0);
}
