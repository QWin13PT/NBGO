// Offline cloud preview only (tests/cloud_preview.cpp): the model sky + sun disc + a flat ground (with cloud shadows and the air
// in front of it) under the cloud layer from cloud_march_cs.hlsl, exposed and tone-mapped (ACES fit, Narkowicz 2015) to BGRA8.
// CLOUD_VIEW 0 = final image, 1 = cloud transmittance only (white = clear), 2 = weather map coverage seen from above.
#include "../src/shaders/common/cloud_common.hlsli"

#ifndef CLOUD_VIEW
#define CLOUD_VIEW 0
#endif

cbuffer cPreview : register(b0)
{
    float4 g_pv;   // x exposure
};

Texture2D<float4> g_clouds : register(t0);
#if CLOUD_VIEW == 9 || CLOUD_VIEW == 8
Texture2D<float4> g_half : register(t1);   // view 8: the game path's half-resolution cloud image
RWTexture2D<unorm float4> g_ldr : register(u1);   // unused here
RWTexture2D<float4> g_acc : register(u0);   // average of g_pv.y jittered frames (the preview judges the converged look)
#else
RWTexture2D<unorm float4> g_ldr : register(u0);
#endif

float3 Aces(float3 x)
{
    return saturate((x * (2.51 * x + 0.03)) / (x * (2.43 * x + 0.59) + 0.14));
}

float3 Srgb(float3 c)
{
    return c <= 0.0031308 ? c * 12.92 : 1.055 * pow(max(c, 1e-6), 1.0 / 2.4) - 0.055;
}

[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
    if (id.x >= (uint)g_cView.x || id.y >= (uint)g_cView.y)
    {
        return;
    }
    float2 ndc = (float2(id.xy) + 0.5) / g_cView.xy * 2.0 - 1.0;
    float3 dir = normalize(g_cCamF.xyz + ndc.x * g_cCamR.xyz - ndc.y * g_cCamU.xyz);
    float3 cam = g_cCamPos.xyz;
    float4 cl = g_clouds[id.xy];
#if CLOUD_VIEW == 9
    g_acc[id.xy] = (g_pv.z > 0.5 ? g_acc[id.xy] : 0.0) + cl / g_pv.y;
    return;
#elif CLOUD_VIEW == 8
    g_acc[id.xy] = g_half.SampleLevel(g_cloudClamp, (float2(id.xy) + 0.5) / g_cView.xy, 0);
    return;
#elif CLOUD_VIEW == 1
    g_ldr[id.xy] = float4(cl.aaa, 1.0).bgra;
    return;
#elif CLOUD_VIEW == 2
    float2 uv = (float2(id.xy) + 0.5) / g_cView.xy;
    CloudWx wx = CloudWeatherAt((uv - 0.5) * g_cLayer.z);
    g_ldr[id.xy] = float4(wx.cover, wx.type, wx.cirrus, 1.0).bgra;
    return;
#endif
    float3 bg = CloudSkyDir(dir);
    float3 o = CloudPlanet(cam);
    float ovc = g_cWeather.x * g_cWeather.x;   // as cloud_march_cs: grey air under an overcast
    float g0, g1;
    if (CloudSphere(o, dir, kCloudRg, g0, g1) && g0 > 0.0)
    {
        float3 pg = cam + dir * g0;
        float3 n = normalize(CloudPlanet(pg));
        // fields 400 m across, a little brightness variation so cloud shadows read against it
        float2 f = floor(pg.xz / 400.0);
        float alb = 0.18 + 0.06 * frac(sin(dot(f, float2(12.9898, 78.233))) * 43758.5453);
        float3 E = CloudSunAt(pg + n * 2.0) * max(dot(n, s_cloudSun), 0.0) * CloudShadowT(pg + n * 2.0)
            + lerp(g_cloudAmb[0].rgb, dot(g_cloudAmb[0].rgb, 0.333), g_cWeather.x) * kAtmoPi * (1.0 - 0.6 * g_cWeather.x);
        float3 Ta = CloudAirT(cam, dir, g0);
        bg = lerp(bg, dot(bg, float3(0.2126, 0.7152, 0.0722)) * 0.7, ovc);
        bg = alb / kAtmoPi * E * Ta + bg;   // the sky view LUT below the horizon is the in-scatter up to the ground
    }
    else
    {
        // sun disc (0.53 deg), seen through the air
        float c = dot(dir, s_cloudSun);
        float disc = smoothstep(cos(0.0046 * 1.15), cos(0.0046 * 0.85), c);
        bg += disc * CloudSunAt(cam) / (kAtmoPi * 0.0046 * 0.0046);
    }
    float3 col = bg * cl.a + cl.rgb;
    float3 ldr = Srgb(Aces(col * g_pv.x));
    g_ldr[id.xy] = float4(ldr, 1.0).bgra;
}
