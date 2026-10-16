// Offline hitmarker preview: hitmarker.hlsli composited over a screenshot (display-space 8-bit, like the game's final
// image after the HUD). Driven by tests/hitmarker_preview.cpp.
#include "hitmarker.hlsli"

Texture2D<float4> g_bg : register(t0);       // screenshot, UNORM (display values)
RWTexture2D<float4> g_out : register(u0);    // UNORM BGRA

[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
    uint w, h;
    g_out.GetDimensions(w, h);
    if (id.x >= w || id.y >= h)
        return;
    float3 bg = g_bg[id.xy].rgb;
    float4 m = HitmarkerShade(float2(id.xy) + 0.5);   // pixel centres, as SV_Position
    g_out[id.xy] = float4(m.rgb + bg * (1.0 - m.a), 1.0);
}
