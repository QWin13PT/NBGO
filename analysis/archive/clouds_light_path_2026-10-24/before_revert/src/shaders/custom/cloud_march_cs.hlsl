// Volumetric clouds (atmosphere stage 5): passes chosen by CLOUD_PASS.
//   0 AMBIENT 64 threads: the sky light the clouds receive, from the sky view LUT -> u0 [0] mean radiance of the upper hemisphere,
//                         [1] mean radiance from below (ground, albedo 0.3, lit by the sun through the air + the sky),
//                         [2] the clouds' mean underside light (rgb, model units), w the open sky's share (cosine-weighted),
//                         [3] the sky light under our clouds / the clear sky's (rgb, cosine-weighted, from the camera; w valid),
//                         [4] x the clear sky's share that passes them, y the clear sky's cosine-weighted mean luminance, w valid
//   1 MARCH   8x8 tiles : the cloud layer along view rays -> float4: rgb light the clouds send to the camera (premultiplied, the
//                         air in front applied), a = transmittance (how much of what lies behind shows through); then the cirrus
//                         sheet behind. Preview: every pixel. Game (CLOUD_GAME): one pixel of every 2x2 block of the half-
//                         resolution cloud image (which one: g_cGame.x, cycling over 4 frames) -> u0 at quarter resolution.
//   2 REBUILD 8x8 tiles : game only: the half-resolution cloud image. Each pixel takes last frame's image where it was
//                         (reprojected through the cloud's distance: camera turns and travel both handled), blended with this
//                         frame's sample (marched pixel) or a little toward the coarse quarter image (the others).
//                         t0 this frame's samples, t1 last frame's image, t2 last frame's camera; u0 the new image.
//   3 CAMERA  1 thread  : game only: this frame's camera rows -> u0 (read as "last frame" by the next pass 2).
// Model and units: cloud_common.hlsli. Quarter-resolution march + reprojection as Schneider 2015 / 2017 (Nubis) describe it.
#include "cloud_common.hlsli"

#ifndef CLOUD_PASS
#define CLOUD_PASS 1
#endif

#if CLOUD_PASS == 0
RWStructuredBuffer<float4> g_ambOut : register(u0);
groupshared float3 gs_up[64];
groupshared float3 gs_dn[64];
groupshared float3 gs_cl[64];   // clear sky x cos
groupshared float3 gs_cc[64];   // the sky through our clouds x cos
groupshared float4 gs_cb[64];   // the clouds' own light x cos (rgb), their opacity x cos (w)

[numthreads(64, 1, 1)]
void main(uint gi : SV_GroupIndex)
{
    CloudInit();
    // 64 directions over the upper hemisphere (Fibonacci), uniform in solid angle
    float k = gi + 0.5;
    float cz = 1.0 - k / 64.0;
    float ph = k * 2.39996323;
    float sz = sqrt(max(1.0 - cz * cz, 0.0));
    float3 d = float3(sz * cos(ph), cz, sz * sin(ph));
    gs_up[gi] = CloudSkyDir(d);
    gs_dn[gi] = CloudSkyDir(d) * cz;   // cosine-weighted, for the light the ground receives from the sky
    // [3] the sky light under our clouds (Lighting v1, human 2026-10-19: "our cloud system should dictate the haze, not the
    // weather"): this direction seen from the camera through the cloud layer (coarse: 20 steps, no detail), the clear sky x the
    // clouds' transmittance + their own light, against the clear sky alone. With the one light path ([clouds] light_path) the
    // land's sun and sky here (the shade and the fog read [2]..[4]); the clouds' own sun and LUT only light their image
    {
        const float3 sunOwn = s_cloudSun;
        s_cloudSun = s_cloudSunLand;
        float3 clr = CloudSkyDirLand(d);
        float3 cam, cR, cU, cF;
        CloudCamera(cam, cR, cU, cF);
        float3 Lc = 0.0;
        float Tc = 1.0;
        float tA, tB;
        if (CloudSegment(cam, d, 1e9, tA, tB))
        {
            const int N = 20;
            float ds = min(tB - tA, 30000.0) / N;
            float cosT = dot(d, s_cloudSun);
            float ms = g_cPhase.w;
            float ph0 = CloudPhase(cosT, 1.0);
            float ph1 = CloudPhase(cosT, ms);
            float3 upC = CloudSkyDirLand(float3(0.0, 1.0, 0.0));
            [loop]
            for (int i = 0; i < N && Tc > 0.01; ++i)
            {
                float3 p = cam + d * (tA + (i + 0.5) * ds);
                float alt = CloudAltitude(p);
                CloudWx wx = CloudWeatherAt(p.xz);
                float dens = CloudDensity(p, alt, wx, 0.0);
                if (dens > 0.0)
                {
                    float sigma = dens * g_cShape.w;
                    float tauL = CloudSunDepth(p);
                    float sunP = ph0 * exp(-tauL) + ms * ph1 * exp(-ms * tauL);
                    sunP = max(sunP, CloudDiffuseFloor(tauL));
                    float hf = saturate((alt - g_cLayer.x) / max(CloudTopOf(wx.type, 1.0) - g_cLayer.x, 1.0));
                    float3 amb = upC * lerp(0.12, 1.0, hf * hf) * g_cLight.x * (1.0 - 0.6 * wx.wet);
                    float3 S = sigma * (1.0 - 0.45 * wx.wet) * (CloudSunAt(p) * sunP + amb);
                    float Ts = exp(-sigma * ds);
                    Lc += Tc * (S - S * Ts) / sigma;
                    Tc *= Ts;
                }
            }
        }
        gs_cl[gi] = clr * cz;
        gs_cc[gi] = (clr * Tc + Lc) * cz;
        gs_cb[gi] = float4(Lc * cz, (1.0 - Tc) * cz);
        s_cloudSun = sunOwn;   // [1] below: the ground under the clouds, lit by their sun
    }
    GroupMemoryBarrierWithGroupSync();
    for (uint s = 32; s > 0; s >>= 1)
    {
        if (gi < s)
        {
            gs_up[gi] += gs_up[gi + s];
            gs_dn[gi] += gs_dn[gi + s];
            gs_cl[gi] += gs_cl[gi + s];
            gs_cc[gi] += gs_cc[gi + s];
            gs_cb[gi] += gs_cb[gi + s];
        }
        GroupMemoryBarrierWithGroupSync();
    }
    if (gi == 0)
    {
        float3 up = gs_up[0] / 64.0;
        float3 skyE = gs_dn[0] / 64.0 * 2.0 * kAtmoPi;   // irradiance on flat ground from the sky
        float3 sunE = CloudSunAt(float3(0.0, 1.0, 0.0)) * max(s_cloudSun.y, 0.0);
        float3 g = 0.3 / kAtmoPi * (sunE + skyE);
        g_ambOut[0] = float4(up, 1.0);
        g_ambOut[1] = float4(g, 1.0);
        // the cosine sum over 64 directions of the upper hemisphere (cz = 1 - k / 64): 32.0
        float cosSum = 0.0;
        [unroll]
        for (int k2 = 0; k2 < 64; ++k2)
        {
            cosSum += 1.0 - (k2 + 0.5) / 64.0;
        }
        float opaque = gs_cb[0].w;
        g_ambOut[2] = float4(opaque > 1e-6 ? gs_cb[0].rgb / opaque : 0.0, saturate(1.0 - opaque / cosSum));
        // [3], [4] the sky light under our clouds (S6 shade, the haze) as two terms: the clear sky dimmed by one factor ([4].x:
        // the share of its light that passes the clouds, luminance-weighted) + the clouds' own light ([3].rgb: its cosine-
        // weighted mean, relative to the clear sky's luminance; atmo_sky.hlsli AtmoSkyUnderClouds). Was one ratio per channel
        // (through / clear) clamped at 4: the clear sky has little red, so under broken cloud red hit the clamp while green did
        // not, and the light came out green (human 2026-10-19, screenshots 20261019142657..142703: the light added between
        // cover 0 and 0.64 was ~3x greener than red or blue)
        const float3 kL = float3(0.2126, 0.7152, 0.0722);
        float clrLum = dot(gs_cl[0], kL);
        float tbar = clrLum > 1e-9 ? dot(gs_cc[0] - gs_cb[0].rgb, kL) / clrLum : 1.0;
        float3 lrel = clrLum > 1e-9 ? gs_cb[0].rgb / clrLum : 0.0;
        bool ok = all(lrel == lrel) && tbar == tbar && clrLum > 1e-9;
        g_ambOut[3] = ok ? float4(clamp(lrel, 0.0, 8.0), 1.0) : float4(0.0, 0.0, 0.0, 0.0);
        // [4].y: the clear sky's cosine-weighted mean luminance (model units), so [3].rgb x [4].y is the clouds' own mean light
        // (sky_dome_ps.hlsl, the deck at the game's sky level)
        g_ambOut[4] = ok ? float4(saturate(tbar), clrLum / cosSum, 0.0, 1.0) : float4(1.0, 0.0, 0.0, 0.0);
    }
}
#else

// white noise per pixel and frame (a structured pattern such as interleaved gradient noise shows as moire)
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

// the step offset along a ray, 0..1: white noise per pixel and frame, or our blue noise (noisePx: the pixel among this frame's
// marched pixels), so neighbours' offsets are evenly spread and the image keeps less grain; shifted each frame (g_cStab.z = 1)
// by the golden ratio (one pixel's offsets also spread evenly over its frames) or (2) by a random amount (its frames
// independent, as white noise's)
float CloudJitter(uint2 seedPx, uint2 noisePx, uint frame)
{
    float j;
    [branch]
    if (g_cStab.z > 0.5)
    {
        const float shift = g_cStab.z > 1.5 ? Rand(uint2(0u, 0u), frame) : 0.61803399 * (float)(frame & 4095u);
        j = frac(g_cloudBlue.Load(int3(noisePx & 63u, 0)) + shift);
    }
    else
    {
        j = Rand(seedPx, frame);
    }
    return j;
}

// the clouds along one view ray: rgb premultiplied light, a transmittance; depthOut: (sum of opacity x distance, sum of
// opacity) over every layer, for the reprojection by the cloud's own distance (g_cStab.y)
float4 CloudMarch(float3 cam, float3 dir, uint2 seedPx, uint2 noisePx, uint frame, out float2 depthOut)
{
    // opaque geometry: the ground sphere (in the game the clouds only land on sky pixels; the sky draw's depth test does that)
    float3 o = CloudPlanet(cam);
    float g0, g1;
    float tMax = (CloudSphere(o, dir, kCloudRg, g0, g1) && g0 > 0.0) ? g0 : 1e9;

    float3 L = 0.0;
    float T = 1.0;
    float depthW = 0.0;
    float wSum = 0.0;
    float tA, tB;
    float cosT = dot(dir, s_cloudSun);
    // the sky light (x CloudSkyW: with the one light path its twilight part fades out at Fox's sun-to-moon switch)
    const float skyW = CloudSkyW();
    const float keyW = CloudKeyW();   // ... and the sun / moon (crossing through 0 at Fox's switch)
    float3 up = g_cloudAmb[0].rgb * skyW;
    float3 dn = g_cloudAmb[1].rgb * skyW;
    if (CloudSegment(cam, dir, tMax, tA, tB))
    {
        float len = min(tB - tA, g_cView.w);
        float ms = g_cPhase.w;
        // phase per scattering octave (Wrenninge: anisotropy x c^i)
        float ph0 = CloudPhase(cosT, 1.0);
        float ph1 = CloudPhase(cosT, ms);
        float ph2 = CloudPhase(cosT, ms * ms);
        // steps grow with distance (a cloud far away covers few pixels): 1.2 % of the distance, 40..g_cView.z m
        float ds = clamp(tA * 0.012, 40.0, g_cView.z);
        float t = tA + ds * CloudJitter(seedPx, noisePx, frame);
        // g_cStab.w: the angle one pixel of this image covers (centre of the view), for the noise mip levels by distance
        float pxAng = 0.0;
        if (g_cStab.w > 0.5)
        {
            float3 c0, R0, U0, F0;
            CloudCamera(c0, R0, U0, F0);
            pxAng = 2.0 * length(R0) / max(g_cView.x, 1.0);
        }
        [loop]
        for (int i = 0; i < 400; ++i)
        {
            if (t >= tA + len || T < 0.004)
            {
                break;
            }
            ds = clamp(t * 0.012, 40.0, g_cView.z);
            if (pxAng > 0.0)
            {
                // the pixel's footprint here against each noise's texel: a coarser level only where a texel is under a pixel
                const float fp = t * pxAng;
                s_cloudLodB = max(log2(fp / (g_cShape.x / 128.0)), 0.0);
                s_cloudLodD = max(log2(fp / (g_cShape.y / 32.0)), 0.0);
            }
            float3 p = cam + dir * t;
            float alt = CloudAltitude(p);
            CloudWx wx = CloudWeatherAt(p.xz);
            float dens = CloudDensity(p, alt, wx, 1.0);
            if (dens > 0.0)
            {
                float sigma = dens * g_cShape.w;
                float tauL = CloudSunDepth(p);
                float3 sunE = CloudSunAt(p) * keyW;
                // multiple scattering octaves: scattering a^i, extinction b^i, anisotropy c^i (a = b = c = ms)
                float sunP = ph0 * exp(-tauL) + ms * ph1 * exp(-ms * tauL) + ms * ms * ph2 * exp(-ms * ms * tauL);
                // deep inside thick cloud the octaves die out exponentially, but real decks pass diffused light: the two-stream
                // diffuse transmission 1 / (1 + 0.75 (1 - g) tau) with g ~ 0.8, isotropic (grey overcast light under a deck)
                sunP = max(sunP, CloudDiffuseFloor(tauL));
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
        s_cloudLodB = 0.0;
        s_cloudLodD = 0.0;
    }
    float2 dAcc = float2(depthW, wSum);
    // the air between the camera and the clouds: their light dims, the sky's in-scatter (along this direction) fills in
    float3 sky = CloudSkyDir(dir);
    // under an overcast the air below the deck is lit by the deck's grey light, not the clear sky's blue
    float overcast = g_cWeather.x * g_cWeather.x;
    if (g_cHaze.y > 0.5 && g_cloudAmb[3].w > 0.5)
    {
        // the haze is ours: lit by what is above it, the open sky (this direction's clear in-scatter) for the open share of the
        // sky and the clouds' mean underside light for the rest (cloud_march_cs pass 0 [2]); a ratio on the bright horizon tinted
        // an overcast horizon tan (preview 2026-10-19)
        float4 cb2 = g_cloudAmb[2];
        sky = sky * cb2.w + cb2.rgb * (1.0 - cb2.w);
    }
    else
    {
        sky = lerp(sky, dot(sky, float3(0.2126, 0.7152, 0.0722)) * 0.7, overcast);
    }
    sky *= skyW;
    if (wSum > 1e-4)
    {
        float3 Ta = CloudAirHazeT(cam, dir, depthW / wSum);
        L = L * Ta + sky * (1.0 - Ta) * (1.0 - T);
    }

    // mid-level sheet (formation v2: altocumulus / altostratus, g_cCamR.w amount, g_cCamU.w altitude): small cells ("mackerel
    // sky") in patches that come and go, a uniform grey-white sheet when there is a lot of it; behind the volumetric layer
    // (cumulus tops are lower), in front of the cirrus. Single scattering, dimmed by its own depth, + a diffuse floor.
    if (CloudV2() && g_cCamR.w > 0.0)
    {
        float a0, a1;
        if (CloudSphere(o, dir, kCloudRg + g_cCamU.w, a0, a1))
        {
            float ta = a0 > 0.0 ? a0 : a1;
            if (ta > 0.0 && ta < tMax)
            {
                float3 p = cam + dir * ta;
                float2 q = p.xz - g_cWind.xy * 1.25;
                float patch = g_cloudWeather.SampleLevel(g_cloudWrap, q / (g_cLayer.z * 0.6) + 0.53, 0).b;
                float amt = saturate((patch - (1.0 - g_cCamR.w)) * 3.0);
                float4 n = g_cloudBase.SampleLevel(g_cloudWrap, float3(q.x / 4200.0, 0.53, q.y / 3600.0), 0);
                float cells = saturate((n.b * 0.7 + n.a * 0.3) * 1.6 - 0.55);
                float dens = amt * lerp(cells, 1.0, smoothstep(0.75, 1.0, g_cCamR.w));
                float tau = dens * 2.2;
                if (tau > 0.0)
                {
                    float alpha = 1.0 - exp(-tau);
                    float ph = lerp(CloudHG(cosT, 0.6), CloudHG(cosT, -0.25), 0.25);
                    // in wet weather the sheet is the upper part of a deep system: more cloud above it, less sun (a gap in a
                    // rain deck showed a sunlit white sheet, preview 2026-10-18)
                    float wetDim = 1.0 - 0.75 * g_cWeather.z;
                    float3 Lc = alpha * (CloudSunAt(p) * keyW * wetDim * (ph * exp(-tau * 0.5) + 0.06) +
                        up * lerp(0.8, 0.5, g_cWeather.z));
                    float3 Ta = CloudAirHazeT(cam, dir, ta);
                    Lc = Lc * Ta + sky * (1.0 - Ta) * alpha;
                    L += T * Lc;
                    dAcc += float2(ta, 1.0) * (T * alpha);
                    T *= 1.0 - alpha;
                }
            }
        }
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
                    float3 Lc = alpha * (CloudSunAt(p) * keyW * lerp(CloudHG(cosT, 0.65), CloudHG(cosT, -0.2), 0.25) +
                        up * 0.9);
                    float3 Ta = CloudAirHazeT(cam, dir, tc);
                    Lc = Lc * Ta + sky * (1.0 - Ta) * alpha;
                    L += T * Lc;
                    dAcc += float2(tc, 1.0) * (T * alpha);
                    T *= 1.0 - alpha;
                }
            }
        }
    }
    float4 r = float4(max(L, 0.0), T);
    depthOut = all(dAcc == dAcc) ? dAcc : float2(0.0, 0.0);
    return all(r == r) ? r : float4(0.0, 0.0, 0.0, 1.0);
}

// view ray through a position of an image of size sz (ndc y up)
float3 CloudRay(float2 px, float2 sz, out float3 cam)
{
    float3 R, U, F;
    CloudCamera(cam, R, U, F);
    float2 ndc = px / sz * 2.0 - 1.0;
    return normalize(F + ndc.x * R - ndc.y * U);
}

// which pixel of each 2x2 block of the cloud image is marched this frame
uint2 CloudPattern()
{
    uint k = (uint)g_cGame.x & 3u;
    return uint2(k & 1u, k >> 1u);
}

#if CLOUD_PASS == 1
RWTexture2D<float4> g_out : register(u0);
#ifdef CLOUD_GAME
RWTexture2D<float2> g_outDepth : register(u1);   // g_cStab.y: (opacity x distance, opacity) of each marched pixel (else unbound)
#endif

[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
    CloudInit();
#ifdef CLOUD_GAME
    // g_cView.xy = the half-resolution cloud image; this frame marches pixel 2 id + pattern of it
    uint2 qs = (uint2(g_cView.xy) + 1u) / 2u;
    if (id.x >= qs.x || id.y >= qs.y)
    {
        return;
    }
    uint2 px = min(id.xy * 2u + CloudPattern(), uint2(g_cView.xy) - 1u);
#else
    if (id.x >= (uint)g_cView.x || id.y >= (uint)g_cView.y)
    {
        return;
    }
    uint2 px = id.xy;
#endif
    float3 cam;
    float3 dir = CloudRay(float2(px) + 0.5, g_cView.xy, cam);
    float2 depth;
    // the blue noise runs over this frame's marched pixels (id), so they are evenly spread among themselves
    g_out[id.xy] = CloudMarch(cam, dir, px, id.xy, (uint)g_cCamPos.w, depth);
#ifdef CLOUD_GAME
    if (g_cStab.y > 0.5)
    {
        g_outDepth[id.xy] = depth;
    }
#endif
}

#elif CLOUD_PASS == 2
Texture2D<float4> g_fresh : register(t0);
Texture2D<float4> g_hist : register(t1);
StructuredBuffer<float4> g_prevCam : register(t2);
Texture2D<float2> g_freshDepth : register(t3);   // g_cStab.y: pass 1's (opacity x distance, opacity) per marched pixel
RWTexture2D<float4> g_out : register(u0);

// distance used to reproject a direction: where the ray meets the cloud base (or top, from above / inside); the clouds are km
// away, so this is close enough for both camera turns and travel
float CloudReprojDist(float3 cam, float3 dir)
{
    float3 o = CloudPlanet(cam);
    float r = length(o);
    float b0, b1;
    float R = kCloudRg + (r < kCloudRg + g_cLayer.x ? g_cLayer.x : g_cLayer.y);
    float d = 20000.0;
    if (CloudSphere(o, dir, R, b0, b1))
    {
        d = b0 > 0.0 ? b0 : (b1 > 0.0 ? b1 : d);
    }
    return clamp(d, 500.0, 60000.0);
}

[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
    CloudInit();
    uint2 sz = uint2(g_cView.xy);
    if (id.x >= sz.x || id.y >= sz.y)
    {
        return;
    }
    float2 uv = (float2(id.xy) + 0.5) / g_cView.xy;
    float3 cam;
    float3 dir = CloudRay(float2(id.xy) + 0.5, g_cView.xy, cam);
    float4 coarse = g_fresh.SampleLevel(g_cloudClamp, uv, 0);
    bool marched = all((id.xy & 1u) == CloudPattern());
    float4 fresh = marched ? g_fresh[id.xy >> 1] : coarse;
    // where this direction was on last frame's screen: through the cloud base (or top), or (g_cStab.y) through this pixel's
    // own cloud distance from this frame's samples (its own where marched, else the nearest samples', opacity-weighted), so
    // towers, anvils, the mid-level sheet and the cirrus move with their own parallax; the base where the sky is clear
    float dist = CloudReprojDist(cam, dir);
    if (g_cStab.y > 0.5)
    {
        float2 dq = marched ? g_freshDepth[id.xy >> 1] : g_freshDepth.SampleLevel(g_cloudClamp, uv, 0);
        dist = dq.y > 0.05 ? clamp(dq.x / dq.y, 200.0, 400000.0) : dist;
    }
    float3 X = cam + dir * dist;
    float4 r8 = g_prevCam[0];
    float4 r9 = g_prevCam[1];
    float4 r10 = g_prevCam[2];
    float4 r21 = g_prevCam[4];
    float3 v = float3(dot(r8.xyz, X) + r8.w, dot(r9.xyz, X) + r9.w, dot(r10.xyz, X) + r10.w);
    float2 pn = (v.z > 1e-3 && abs(r21.x) > 1e-6 && abs(r21.y) > 1e-6) ?
        float2(v.x / (v.z * r21.x), v.y / (v.z * r21.y)) : float2(9.0, 9.0);
    float2 puv = float2(pn.x * 0.5 + 0.5, 0.5 - pn.y * 0.5);
    bool valid = g_cGame.y > 0.5 && r21.w > 0.5 && all(puv > 0.0) && all(puv < 1.0);
    // g_cStab.x: a camera cut (a jump of more than 25 m or a turn of more than 30 deg since last frame: cutscene cuts, loads,
    // teleports) drops the history, so the last shot's clouds do not fade over the new one
    if (g_cStab.x > 0.5 && r21.w > 0.5)
    {
        float3 c1, R1, U1, F1;
        CloudCamera(c1, R1, U1, F1);
        const float3 prevF = g_prevCam[2].xyz;
        const bool cut = length(c1 - g_prevCam[3].xyz) > 25.0 ||
            dot(normalize(F1), prevF / max(length(prevF), 1e-6)) < 0.8660254;
        valid = valid && !cut;
    }
    float4 hist = valid ? g_hist.SampleLevel(g_cloudClamp, puv, 0) : fresh;
    // marched: take g_cGame.z of the new sample; not marched: drift g_cGame.w toward the coarse image so nothing goes stale
    float4 o = valid ? lerp(hist, marched ? fresh : coarse, marched ? g_cGame.z : g_cGame.w) : fresh;
    g_out[id.xy] = all(o == o) ? o : float4(0.0, 0.0, 0.0, 1.0);
}

#else
RWStructuredBuffer<float4> g_camOut : register(u0);

[numthreads(1, 1, 1)]
void main()
{
#ifdef CLOUD_GAME
    g_camOut[0] = g_scene[8];
    g_camOut[1] = g_scene[9];
    g_camOut[2] = g_scene[10];
    g_camOut[3] = g_scene[20];
    g_camOut[4] = float4(g_scene[21].xy, 0.0, 1.0);   // w = 1: written
#else
    g_camOut[4] = 0.0;
#endif
}
#endif
#endif
