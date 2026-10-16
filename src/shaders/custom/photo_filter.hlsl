// Photo mode filters (ADR-0045): black & white and the MGS1 codec green, over the final image.
// Drawn by mgsvcs_photo.h through an ImGui draw callback; the input is a copy of the swapchain image taken in the same
// callback (the image is the bound render target, so it cannot be read directly). Output is opaque.
// GAME_BUILD: 1.0.15.4. Input is the final, display-encoded (gamma) image: all maths here are on display values.

cbuffer FilterParams : register(b0)
{
    uint g_mode;          // 1 = black & white, 2 = MGS1 codec green
    float g_strength;     // 0..1 mix with the original
    float2 g_outSize;     // render target pixels
};

Texture2D<float4> inImage : register(t0);

static const float3 kLuma709 = float3(0.2126, 0.7152, 0.0722);
// black & white: a gentle S-curve so the grey image keeps its punch
static const float kBwContrast = 0.25;
// MGS1 codec: phosphor green ramp (shadow, mid, highlight) on display values
static const float3 kCodecShadow = float3(0.02, 0.07, 0.03);
static const float3 kCodecMid = float3(0.18, 0.62, 0.24);
static const float3 kCodecHigh = float3(0.78, 1.00, 0.62);
static const float kCodecLines = 270.0;        // scanlines per screen height (the PS1's ~240p look at 1080p)
static const float kCodecLineDark = 0.30;      // how dark the gap between two lines is
static const float kCodecVignette = 0.35;

void vs_main(uint id : SV_VertexID, out float4 pos : SV_Position, out float2 uv : TEXCOORD0)
{
    uv = float2((id << 1) & 2, id & 2);
    pos = float4(uv * float2(2.0, -2.0) + float2(-1.0, 1.0), 0.0, 1.0);
}

float3 s_curve(float3 x, float k)
{
    const float3 s = x * x * (3.0 - 2.0 * x);
    return lerp(x, s, k);
}

float4 ps_main(float4 pos : SV_Position, float2 uv : TEXCOORD0) : SV_Target
{
    const float3 src = saturate(inImage.Load(int3(pos.xy, 0)).rgb);
    const float y = dot(src, kLuma709);
    float3 rgb = src;
    if (g_mode == 1)
    {
        rgb = s_curve(y.xxx, kBwContrast);
    }
    else if (g_mode == 2)
    {
        const float t = s_curve(y.xxx, 0.35).x;
        rgb = t < 0.5 ? lerp(kCodecShadow, kCodecMid, t * 2.0) : lerp(kCodecMid, kCodecHigh, t * 2.0 - 1.0);
        // scanlines: a dark band in the lower part of each line
        const float period = max(2.0, g_outSize.y / kCodecLines);
        const float phase = frac(pos.y / period);
        rgb *= 1.0 - kCodecLineDark * smoothstep(0.45, 0.75, phase);
        // vignette
        const float2 c = pos.xy / max(g_outSize, 1.0) * 2.0 - 1.0;
        rgb *= 1.0 - kCodecVignette * saturate(dot(c, c) * 0.5);
    }
    return float4(lerp(src, saturate(rgb), saturate(g_strength)), 1.0);
}
