// ORIGINAL_HASH: c852433179703ced
// GAME_BUILD: 1.0.15.4
// Bloom extract (EID 14480: 2146 → 2335). Same hash also runs 14496 (2335 → 2340).
// KILL=1: black (debug). Else: 4× downsample + local-peak (not luma cutoff;
// quarter-res pass. Do not hook 15ec856fdd2eaa32 (shared copy).

#ifndef MGSVCS_BLOOM_KILL
#define MGSVCS_BLOOM_KILL 0
#endif
#ifndef MGSVCS_IMAGE_SLOT
#define MGSVCS_IMAGE_SLOT 0
#endif
#ifndef MGSVCS_BLOOM_THRESHOLD
#define MGSVCS_BLOOM_THRESHOLD 0.12
#endif
#ifndef MGSVCS_BLOOM_INTENSITY
#define MGSVCS_BLOOM_INTENSITY 1.0
#endif

#define MGSVCS_TREG_I(n) t##n
#define MGSVCS_TREG(n) MGSVCS_TREG_I(n)

#if MGSVCS_BLOOM_KILL

float4 main(float4 position : SV_Position) : SV_Target
{
    return float4(0.0, 0.0, 0.0, 0.0);
}

#else

Texture2D inImage : register(MGSVCS_TREG(MGSVCS_IMAGE_SLOT));

float3 bloom_load(int2 p, int2 maxp)
{
    p = clamp(p, int2(0, 0), maxp);
    return inImage.Load(int3(p, 0)).rgb;
}

float3 bloom_box4(float2 src_xy, int2 maxp)
{
    int2 base = int2(floor(src_xy));
    float3 a = bloom_load(base + int2(0, 0), maxp);
    float3 b = bloom_load(base + int2(1, 0), maxp);
    float3 c = bloom_load(base + int2(0, 1), maxp);
    float3 d = bloom_load(base + int2(1, 1), maxp);
    return 0.25 * (a + b + c + d);
}

float3 bloom_lowpass(float2 src_xy, int2 maxp)
{
    int2 base = int2(floor(src_xy));
    float3 acc = float3(0.0, 0.0, 0.0);
    [unroll]
    for (int y = -8; y <= 8; y += 4)
    {
        [unroll]
        for (int x = -8; x <= 8; x += 4)
        {
            acc += bloom_load(base + int2(x, y), maxp);
        }
    }
    return acc * (1.0 / 25.0);
}

float3 bloom_threshold(float3 rgb, float3 low)
{
    // 2146 is LDR 8-bit (VERIFIED dump 14480). Sky and sun both clip to 1, so a
    // luma cutoff cannot tell them apart. Subtract the local average: plateaus
    // (sky) die, small peaks (sun edge, speculars) remain.
    float3 peak = max(rgb - low, 0.0);
    float lum = dot(peak, float3(0.2126, 0.7152, 0.0722));
    float thr = max((float)MGSVCS_BLOOM_THRESHOLD, 0.02);
    float t = saturate(lum / thr);
    t = t * t;
    return peak * t * (float)MGSVCS_BLOOM_INTENSITY;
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

    // Extra High: 1920×1080 → 480×270 is 4×. Same shader at 14496 is 1:1.
    if (src_w >= 960u)
    {
        float2 src_xy = (position.xy + 0.5) * 4.0 - 0.5;
        float3 rgb = bloom_box4(src_xy, maxp);
        rgb = bloom_threshold(rgb, bloom_lowpass(src_xy, maxp));
        return float4(rgb, 1.0);
    }

    int2 px = int2(position.xy);
    px = clamp(px, int2(0, 0), maxp);
    return float4(inImage.Load(int3(px, 0)).rgb, 1.0);
}

#endif
