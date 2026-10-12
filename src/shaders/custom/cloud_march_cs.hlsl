// Volumetric clouds (atmosphere stage 5): two passes chosen by CLOUD_PASS.
//   0 AMBIENT 64 threads: the sky light the clouds receive, from the sky view LUT -> u0 [0] mean radiance of the upper hemisphere,
//                         [1] mean radiance from below (ground, albedo 0.3, lit by the sun through the air + the sky)
//   1 MARCH   8x8 tiles : per pixel, the cloud layer along the view ray -> u0 float4: rgb light the clouds send to the camera
//                         (premultiplied, the air in front of them applied), a = transmittance (how much of what lies behind
//                         shows through). Then the cirrus sheet above, behind the volumetric clouds.
// Model and units: cloud_common.hlsli. No temporal accumulation: each frame stands alone (jitter only).
#include "../common/cloud_common.hlsli"

#ifndef CLOUD_PASS
#define CLOUD_PASS 1
#endif

#if CLOUD_PASS == 0
RWStructuredBuffer<float4> g_ambOut : register(u0);
groupshared float3 gs_up[64];
groupshared float3 gs_dn[64];

[numthreads(64, 1, 1)]
void main(uint gi : SV_GroupIndex)
{
    // 64 directions over the upper hemisphere (Fibonacci), uniform in solid angle
    float k = gi + 0.5;
    float cz = 1.0 - k / 64.0;
    float ph = k * 2.39996323;
    float sz = sqrt(max(1.0 - cz * cz, 0.0));
    float3 d = float3(sz * cos(ph), cz, sz * sin(ph));
    gs_up[gi] = CloudSkyDir(d);
    gs_dn[gi] = CloudSkyDir(d) * cz;   // cosine-weighted, for the light the ground receives from the sky
    GroupMemoryBarrierWithGroupSync();
    for (uint s = 32; s > 0; s >>= 1)
    {
        if (gi < s)
        {
            gs_up[gi] += gs_up[gi + s];
            gs_dn[gi] += gs_dn[gi + s];
        }
        GroupMemoryBarrierWithGroupSync();
    }
    if (gi == 0)
    {
        float3 up = gs_up[0] / 64.0;
        float3 skyE = gs_dn[0] / 64.0 * 2.0 * kAtmoPi;   // irradiance on flat ground from the sky
        float3 g = float3(0.0, 0.0, 0.0);
        float3 sunE = CloudSunAt(float3(0.0, 1.0, 0.0)) * max(g_cSun.y, 0.0);
        g = 0.3 / kAtmoPi * (sunE + skyE);
        g_ambOut[0] = float4(up, 1.0);
        g_ambOut[1] = float4(g, 1.0);
    }
}
#else
RWTexture2D<float4> g_out : register(u0);

// white noise per pixel and frame (a structured pattern such as interleaved gradient noise shows as moire without a history)
float Rand(uint2 px, uint frame)
{
    uint h = px.x * 1973u + px.y * 9277u + frame * 26699u;
    h = (h ^ 61u) ^ (h >> 16u);
    h *= 9u;
    h ^= h >> 4u;
    h *= 0x27d4eb2du;
    h ^= h >> 15u;
    return (h & 0xffffffu) / 16777216.0;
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

    // opaque geometry: the ground sphere here; in the game the depth buffer
    float3 o = CloudPlanet(cam);
    float g0, g1;
    float tMax = (CloudSphere(o, dir, kCloudRg, g0, g1) && g0 > 0.0) ? g0 : 1e9;

    float3 L = 0.0;
    float T = 1.0;
    float depthW = 0.0;
    float wSum = 0.0;
    float tA, tB;
    float cosT = dot(dir, g_cSun.xyz);
    float3 up = g_cloudAmb[0].rgb;
    float3 dn = g_cloudAmb[1].rgb;
    if (CloudSegment(cam, dir, tMax, tA, tB))
    {
        float len = min(tB - tA, g_cView.w);
        // steps grow with distance (a cloud far away covers few pixels): 1.2 % of the distance, 40..g_cView.z m
        float ms = g_cPhase.w;
        // phase per scattering octave (Wrenninge: anisotropy x c^i)
        float ph0 = CloudPhase(cosT, 1.0);
        float ph1 = CloudPhase(cosT, ms);
        float ph2 = CloudPhase(cosT, ms * ms);
        float ds = clamp(tA * 0.012, 40.0, g_cView.z);
        float t = tA + ds * Rand(id.xy, (uint)g_cCamPos.w);
        [loop]
        for (int i = 0; i < 400; ++i)
        {
            if (t >= tA + len || T < 0.004)
            {
                break;
            }
            ds = clamp(t * 0.012, 40.0, g_cView.z);
            float3 p = cam + dir * t;
            float alt = CloudAltitude(p);
            CloudWx wx = CloudWeatherAt(p.xz);
            float dens = CloudDensity(p, alt, wx, 1.0);
            if (dens > 0.0)
            {
                float sigma = dens * g_cShape.w;
                float tauL = CloudSunDepth(p);
                float3 sunE = CloudSunAt(p);
                // multiple scattering octaves: scattering a^i, extinction b^i, anisotropy c^i (a = b = c = ms)
                float sunP = ph0 * exp(-tauL) + ms * ph1 * exp(-ms * tauL) + ms * ms * ph2 * exp(-ms * ms * tauL);
                // deep inside thick cloud the octaves die out exponentially, but real decks pass diffused light: the two-stream
                // diffuse transmission 1 / (1 + 0.75 (1 - g) tau) with g ~ 0.8, isotropic (grey overcast light under a deck)
                sunP = max(sunP, ms * (0.25 / kAtmoPi) / (1.0 + 0.15 * tauL));
                // powder: the dark rims of a cloud seen away from the sun (light has not built up in its thin outer layer yet)
                float powder = 1.0 - exp(-sigma * 400.0);
                sunP *= lerp(1.0, powder, g_cLight.y * saturate(0.5 - 0.5 * cosT));
                // sky light: from above, blocked by the cloud over the sample (height in the whole layer); bounce from below
                float hf = saturate((alt - g_cLayer.x) / max(CloudTopOf(wx.type, 1.0) - g_cLayer.x, 1.0));
                float3 amb = (up * lerp(0.12, 1.0, hf * hf) + dn * (1.0 - hf) * (1.0 - 0.6 * wx.cover)) * g_cLight.x;
                // rain clouds: big droplets absorb more and the deck above shades the sky light
                amb *= 1.0 - 0.6 * wx.wet;
                float albedo = 1.0 - 0.45 * wx.wet;
                float3 S = sigma * albedo * (sunE * sunP + amb);
                float Ts = exp(-sigma * ds);
                L += T * (S - S * Ts) / sigma;
                float a = T * (1.0 - Ts);
                depthW += a * t;
                wSum += a;
                T *= Ts;
            }
            t += ds;
        }
        T = T < 0.004 ? 0.0 : T;   // the march stopped: opaque (else a sun disc behind shows through)
    }
    // the air between the camera and the clouds: their light dims, the sky's in-scatter (along this direction) fills in
    float3 sky = CloudSkyDir(dir);
    // under an overcast the air below the deck is lit by the deck's grey light, not the clear sky's blue
    float overcast = g_cWeather.x * g_cWeather.x;
    sky = lerp(sky, dot(sky, float3(0.2126, 0.7152, 0.0722)) * 0.7, overcast);
    if (wSum > 1e-4)
    {
        float3 Ta = CloudAirT(cam, dir, depthW / wSum);
        L = L * Ta + sky * (1.0 - Ta) * (1.0 - T);
    }

    // cirrus sheet (thin ice cloud, single scattering), behind the volumetric layer
    if (g_cWeather.w > 0.0)
    {
        float c0, c1;
        if (CloudSphere(o, dir, kCloudRg + g_cLayer.w, c0, c1))
        {
            float tc = c0 > 0.0 ? c0 : c1;
            if (tc > 0.0 && tc < tMax)
            {
                float3 p = cam + dir * tc;
                CloudWx wx = CloudWeatherAt(p.xz);
                float2 q = (p.xz - g_cWind.xy * 1.6) / float2(26000.0, 7000.0);
                float4 n = g_cloudBase.SampleLevel(g_cloudWrap, float3(q.x, 0.37, q.y), 0);
                float4 n2 = g_cloudBase.SampleLevel(g_cloudWrap, float3(q.x * 3.1, 0.71, q.y * 2.3), 0);
                float dens = wx.cirrus * saturate(n.g * 1.4 - 0.45) * saturate(0.4 + n2.b);
                float tau = dens * 0.9;
                if (tau > 0.0)
                {
                    float alpha = 1.0 - exp(-tau);
                    float3 Lc = alpha * (CloudSunAt(p) * lerp(CloudHG(cosT, 0.65), CloudHG(cosT, -0.2), 0.25) + up * 0.9);
                    float3 Ta = CloudAirT(cam, dir, tc);
                    Lc = Lc * Ta + sky * (1.0 - Ta) * alpha;
                    L += T * Lc;
                    T *= 1.0 - alpha;
                }
            }
        }
    }
    g_out[id.xy] = float4(max(L, 0.0), T);
}
#endif
