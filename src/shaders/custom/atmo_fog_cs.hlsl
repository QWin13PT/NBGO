// Atmosphere stage 4 (ADR-0030 extended): volumetric fog and distance haze from the ONE atmosphere state, half resolution, per
// frame (no history). For every half-res pixel the view ray is marched to the surface (at most g_f2.x metres) through the air
// of the atmosphere state:
//   haze  : the model's clear air near the ground x the weather's haze multiplier, scale height 1.2 km
//   ground: the weather's ground fog (fog thick, sandstorm dusty, rain light), scale height g_f0.w above the ground under the camera
// lit by the sun / moon (Fox's cascaded shadow atlas: shafts appear by themselves; colour as the sun pass, B), the model sky
// (isotropic, from the matched sky SH) and the 4 lamps of the lamp memory nearest to the ray (unshadowed). Beyond the march the
// rest of the way to the surface is integrated analytically (lit, unshadowed): distance haze.
// Output (half res): rgb = light scattered toward the camera, a = transmittance camera -> surface. The combine (our copy of Fox's
// tonemap combine) applies hdr x a + rgb before Fox's own fog (kept by g_vxP0.w).
//
// t0 depth, t1 Fox's sun shadow atlas, t3 atmosphere state (structured: [0] sun dir, [4] gain, [8..16] sky SH), t4 the model's
// transmittance, t5 lamp memory (raw, 128 x 96 bytes, voxel_lamps_cs.hlsl); s0 shadow comparison, s1 linear clamp;
// b2 cPSScene, b11 copy of the sun's cPSLight, b9 fog settings, b13 sizes (x,y half res, z,w full res).
#include "atmo_sky.hlsli"

cbuffer cPSScene : register(b2)
{
    float4 g_scene[30];
};
cbuffer cMgsvcsFog : register(b9)
{
    float4 g_f0;   // x clear haze extinction near the ground (1/m), y haze multiplier, z ground fog extinction (1/m), w its height (m)
    float4 g_f1;   // rgb single-scattering albedo of the ground fog (sand absorbs blue), w phase anisotropy g
    float4 g_f2;   // x march distance (m), y steps, z lamps in fog, w sky light in fog
    float4 g_f3;   // x sunlight colour through the model's air (0 Fox's), y haze for the sun's dimming, z overall strength, w ground
                   // under the camera (m below the eye)
    float4 g_f4;   // the clouds' shadow map (atmo_cloudshadow_cs.hlsl): x, z origin (world m), z 1 / size (m), w cloud base plane y
    float4 g_f5;   // x 1 = the map is valid: the clouds shade the sunlit air too (human 2026-10-19: "the fog at distance doesn't
                   // match the lighting or the clouds"), y the clouds' cover now, z their wetness (rain), w 1 = our clouds own the
                   // haze: sky light = our clear physical sky (state [28]) x the clouds' ratio (t6 [3]), not the weather's
};
cbuffer cMgsvcsSize : register(b13)
{
    float4 g_size;
};
cbuffer cSunLight : register(b11)
{
    float4 g_light[9];
};

Texture2D<float> g_depth : register(t0);
Texture2D g_shadow : register(t1);
StructuredBuffer<float4> g_atmo : register(t3);
Texture2D<float4> g_trans : register(t4);
ByteAddressBuffer g_lamps : register(t5);
Texture2D<float> g_cloudMap : register(t2);   // the clouds' shadow map (g_f5.x)
StructuredBuffer<float4> g_cloudAmb : register(t6);   // the clouds' ambient (cloud_march_cs pass 0): [3] sky light under them / clear
SamplerComparisonState g_cmp : register(s0);
SamplerState g_lin : register(s1);
RWTexture2D<float4> g_out : register(u0);

static const float kPi = 3.14159265;

float IgnNoise(float2 p)
{
    return frac(52.9829189 * frac(dot(p, float2(0.06711056, 0.00583715))));
}

// --- Fox's cascaded shadow (as sun_shafts_cs.hlsl) ---
float4 PickCascade(float3 shadowPos, float res)
{
    float uvArea = 1.0 - 8.0 / res;
    float area = uvArea * uvArea;
    float shadowDepth = g_scene[16].w;
    float4 lv1 = float4(g_scene[16].x, g_scene[17].x, g_scene[18].x, g_scene[19].x);
    float4 lv2 = float4(g_scene[16].y, g_scene[17].y, g_scene[18].y, g_scene[19].y);
    float4 lv3 = float4(g_scene[16].z, g_scene[17].z, g_scene[18].z, g_scene[19].z);
    float4 p0 = float4(shadowPos, 0.0);
    float4 p1 = float4(lv1.xyz + shadowPos * lv1.w, 1.0);
    float4 p2 = float4(lv2.xyz + shadowPos * lv2.w, 2.0);
    float4 p3 = float4(lv3.xyz + shadowPos * lv3.w, 3.0);
    p0.z = shadowDepth * (p0.z + 1.0);
    p1.z = shadowDepth * (p1.z + 1.0);
    p2.z = shadowDepth * (p2.z + 1.0);
    p3.z = shadowDepth * (p3.z + 1.0);
    float in0 = (area >= p0.x * p0.x && area >= p0.y * p0.y && p0.z >= 0.0) ? 1.0 : 0.0;
    float in1 = (area >= p1.x * p1.x && area >= p1.y * p1.y && p1.z >= 0.0) ? 1.0 : 0.0;
    float in2 = (area >= p2.x * p2.x && area >= p2.y * p2.y && p2.z >= 0.0) ? 1.0 : 0.0;
    float mask0 = in0;
    float hit0 = 1.0 - mask0;
    float mask1 = in1 * hit0;
    float hit1 = (1.0 - mask1) * hit0;
    float mask2 = hit1 * in2;
    float hit2 = hit1 * (1.0 - mask2);
    float4 r = p0 * mask0 + p1 * mask1 + p2 * mask2 + p3 * hit2;
    return float4(r.w, r.x, r.y, max(r.z, 0.000001));
}

float2 CascadeAtlasUv(float level, float2 clipXY, float halfPix)
{
    float2 uv = clipXY * 0.5 + 0.5;
    uv.y = 1.0 - uv.y;
    uv *= 0.5;
    uv = min(uv, 1.0 - halfPix * 2.0);
    float oy = saturate(level - 1.0);
    return uv + float2(level * 0.5 - oy, oy * 0.5) + halfPix;
}

float SunVisibility(float3 p, float res)
{
    float3 baseV = p - float3(0.0, 0.0, g_light[8].x);
    float lenStart = max(length(baseV) - g_light[8].y, 0.0);
    float range = saturate(lenStart * g_light[6].x) * (baseV.z >= 0.0 ? 1.0 : 0.0);
    range *= range;
    if (range >= 0.999)
    {
        return 1.0;
    }
    float4 vp4 = float4(p, 1.0);
    float3 sp = float3(dot(vp4, g_scene[12]), dot(vp4, g_scene[13]), dot(vp4, g_scene[14]));
    float4 cas = PickCascade(sp, res);
    float2 uv = CascadeAtlasUv(cas.x, cas.yz, 0.5 / res);
    float lit = 1.0 - g_shadow.SampleCmpLevelZero(g_cmp, uv, cas.w);
    return lit + (1.0 - lit) * range;
}

// the clouds' transmittance toward the sun at world point p (Lw = world direction to the sun), as the sun pass looks it up:
// where the sun ray from p crosses the cloud-base plane; outside the map or the sun down: 1
float CloudSunT(float3 p, float3 Lw)
{
    if (g_f5.x < 0.5 || Lw.y <= 0.02)
    {
        return 1.0;
    }
    float2 xz = p.xz + Lw.xz / Lw.y * (g_f4.w - p.y);
    float2 uv = (xz - g_f4.xy) * g_f4.z;
    if (any(uv <= 0.0) || any(uv >= 1.0))
    {
        return 1.0;
    }
    float t = g_cloudMap.SampleLevel(g_lin, uv, 0);
    return t == t ? saturate(t) : 1.0;
}

// pi x Henyey-Greenstein (the shafts' units: Fox's diffuse light)
float PhasePi(float g, float c)
{
    return (1.0 - g * g) / (4.0 * pow(max(1.0 + g * g - 2.0 * g * c, 1e-4), 1.5));
}

float3 ToWorldDir(float3 v)
{
    return float3(dot(g_scene[8].xyz, v), dot(g_scene[9].xyz, v), dot(g_scene[10].xyz, v));
}

// The air at world height h above the ground under the camera: (haze extinction, ground fog extinction)
float2 Density(float h)
{
    float hz = g_f0.x * g_f0.y * exp(-max(h, 0.0) / 1200.0);
    float gf = g_f0.z * exp(-max(h, 0.0) / max(g_f0.w, 1.0));
    return float2(hz, gf);
}

float LampAtten(int type, float len, float4 p6)
{
    float l2 = max(len * len, 1e-4);
    float att;
    if (type == 0)
    {
        float dd = len + p6.x;
        float d2 = dd * dd;
        att = 1.0 / d2 - d2 * p6.w;
    }
    else if (type == 1)
    {
        att = 1.0 / l2 - l2 * p6.w;
    }
    else
    {
        float q = l2 * l2;
        q = q * q;
        q = q * q;
        att = (1.0 - q * p6.z) / l2;
    }
    return clamp(att, 0.0, 100.0);
}

[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
    if (id.x >= (uint)g_size.x || id.y >= (uint)g_size.y)
    {
        return;
    }
    int2 fullPx = min(int2(id.xy) * 2 + 1, int2(g_size.zw) - 1);
    float depth = g_depth.Load(int3(fullPx, 0));
    if (depth <= 0.0 || g_f3.z <= 0.0)
    {
        g_out[id.xy] = float4(0.0, 0.0, 0.0, 1.0);   // the sky: its own atmosphere (the sky dome)
        return;
    }
    float2 ndc = (float2(fullPx) + 0.5) / g_size.zw * 2.0 - 1.0;
    ndc.y = -ndc.y;
    float2 screen = ndc - g_scene[28].xy;
    float4 proj = g_scene[21];
    float3 dirV = float3(screen * proj.xy, 1.0);
    float dirLen = length(dirV);
    float surfaceDist = (proj.z / (depth - proj.w)) * dirLen;
    float3 E = dirV / dirLen;                 // view space
    float3 Ew = normalize(ToWorldDir(E));     // world
    float camH = g_f3.w;                       // eye height above the ground under the camera
    float dist = min(surfaceDist, g_f2.x);
    int steps = clamp((int)g_f2.y, 4, 64);
    float res = g_scene[29].x;
    float jitter = IgnNoise(float2(id.xy));

    // light sources
    float3 sunColour = g_scene[23].z * g_light[1].xyz;
    if (g_f3.x > 0.0)
    {
        // as the sun pass (B): colour through the model's air, Fox's brightness, dimmed by extra haze
        float3 Lw = normalize(ToWorldDir(g_light[0].xyz));
        // the colour at the height of the visible sun ([lighting] true_sun: atmo_sky_cs [25].w = 2), which goes lower than
        // Fox's light; else the light's own
        float muC = g_atmo[25].w > 1.5 ? g_atmo[25].y : Lw.y;
        float3 T = g_trans.SampleLevel(g_lin, AtmoTransUv(kAtmoRg + ATMO_CAM_H, muC), 0).rgb;
        float lumT = dot(T, float3(0.2126, 0.7152, 0.0722));
        float lumF = dot(sunColour, float3(0.2126, 0.7152, 0.0722));
        float elevDeg = degrees(asin(clamp(muC, -1.0, 1.0)));
        float airMass = 1.0 / (max(muC, 0.0) + 0.50572 * pow(max(elevDeg + 6.07995, 0.01), -1.6364));
        float dim = exp(-(max(g_f3.y, 1.0) - 1.0) * 0.0106 * min(airMass, 40.0));
        float3 phys = lumT > 1e-6 ? T * (lumF / lumT) * dim : sunColour;
        sunColour = lerp(sunColour, phys, saturate(g_f3.x));
    }
    float cosT = dot(E, g_light[0].xyz);
    float phSun = lerp(PhasePi(-0.2, cosT), PhasePi(g_f1.w, cosT), 0.75);
    // sky light in the air: the model sky (matched to Fox), the mean of up and the horizon around
    float3 sky = 0.0;
    if (g_f2.w > 0.0)
    {
        sky = (AtmoSkyMatched(g_atmo, float3(0.0, 1.0, 0.0)) + AtmoSkyMatched(g_atmo, normalize(float3(Ew.x, 0.0, Ew.z) + 1e-4)))
            * 0.5 * g_f2.w * 0.25 * kPi;   // pi x isotropic phase (1/4pi) x 4pi of sky ~ the mean sky radiance x pi
        float4 phys = g_atmo[28];
        float4 rc = g_cloudAmb[3];
        if (g_f5.w > 0.5 && phys.w > 0.5 && rc.w > 0.5)
        {
            // our clouds own the haze: the clear model sky at its physical level (the weather does not change it) x what our
            // clouds let through and add (the sky traced through them from the camera, cloud_march_cs pass 0)
            float3 E0[9];
            [unroll]
            for (int c = 0; c < 9; ++c)
            {
                E0[c] = g_atmo[8 + c].rgb;
            }
            sky = (AtmoShEval(E0, float3(0.0, 1.0, 0.0)) + AtmoShEval(E0, normalize(float3(Ew.x, 0.0, Ew.z) + 1e-4))) * 0.5 *
                phys.x * rc.rgb * g_f2.w * 0.25 * kPi;
        }
        else
        {
            // under our clouds the air is lit by the grey cloud deck, not the clear blue sky: toward grey by the clouds' cover,
            // darker in rain (human 2026-10-19: bright blue haze under grey clouds)
            float cov = saturate(g_f5.y);
            sky = lerp(sky, dot(sky, float3(0.2126, 0.7152, 0.0722)) * (1.0 - 0.5 * saturate(g_f5.z)), cov);
        }
    }
    // the 4 lamps nearest to the ray segment (by their light at the closest point)
    float3 pwCam = float3(g_scene[8].w, g_scene[9].w, g_scene[10].w);
    uint li[4] = { 0xffffffffu, 0xffffffffu, 0xffffffffu, 0xffffffffu };
    float lw[4] = { 0.0, 0.0, 0.0, 0.0 };
    if (g_f2.z > 0.0)
    {
        [loop]
        for (uint i = 0; i < 128; ++i)
        {
            float4 cr = asfloat(g_lamps.Load4(i * 96 + 16));
            if (dot(cr.xyz, 1.0) <= 0.0)
            {
                continue;
            }
            float4 pt = asfloat(g_lamps.Load4(i * 96));
            float4 p6 = asfloat(g_lamps.Load4(i * 96 + 48));
            float3 rel = pt.xyz - pwCam;
            float tc = clamp(dot(rel, Ew), 0.0, dist);
            float len = length(rel - Ew * tc);
            float w = LampAtten((int)pt.w, len, p6) * dot(cr.xyz, 1.0) * max(cr.w, 0.0);
            if (w <= lw[3])
            {
                continue;
            }
            int k = 3;
            while (k > 0 && w > lw[k - 1])
            {
                lw[k] = lw[k - 1];
                li[k] = li[k - 1];
                --k;
            }
            lw[k] = w;
            li[k] = i;
        }
    }

    // the world direction to the sun for the clouds' shadow map
    float3 LwCloud = normalize(ToWorldDir(g_light[0].xyz));
    // march: S per metre = sigma_s x (sun x shadow x phase + sky + lamps), integrated exactly per step
    float3 Lsum = 0.0;
    float3 T = 1.0;
    // steps spaced wider with distance (t = dist x u^2): fine near the camera, still reaching ~1 km
    float tPrev = 0.0;
    float3 albedoFog = g_f1.rgb;
    [loop]
    for (int s = 0; s < steps; ++s)
    {
        float u1 = (s + 1.0) / steps;
        float t1 = dist * u1 * u1;
        float dt = t1 - tPrev;
        float tm = tPrev + jitter * dt;
        tPrev = t1;
        float3 pV = E * tm;
        float3 pW = Ew * tm;
        float h = camH + pW.y;
        float2 d = Density(h);
        float3 sigS = d.x * 0.9 + d.y * albedoFog;   // haze albedo 0.9
        float3 sigT = (d.x + d.y).xxx;
        float3 S = sunColour * phSun * SunVisibility(pV, res) * CloudSunT(pwCam + pW, LwCloud) + sky;
        [unroll]
        for (int k2 = 0; k2 < 4; ++k2)
        {
            if (li[k2] != 0xffffffffu)
            {
                uint b = li[k2] * 96;
                float4 pt = asfloat(g_lamps.Load4(b));
                float4 cr = asfloat(g_lamps.Load4(b + 16));
                float4 p6 = asfloat(g_lamps.Load4(b + 48));
                float len = length(pt.xyz - (pwCam + pW));
                S += g_scene[23].z * cr.xyz * max(cr.w, 0.0) * LampAtten((int)pt.w, len, p6) * 0.25 * g_f2.z;
            }
        }
        S *= sigS;
        float3 Ts = exp(-sigT * dt);
        Lsum += T * (S - S * Ts) / max(sigT, 1e-7);
        T *= Ts;
    }
    // beyond the march: the rest of the way to the surface, lit and unshadowed, density at its middle (distance haze)
    float rest = surfaceDist - dist;
    if (rest > 0.0)
    {
        float2 d = Density(camH + Ew.y * (dist + rest * 0.5));
        float3 sigS = d.x * 0.9 + d.y * albedoFog;
        float3 sigT = (d.x + d.y).xxx;
        // the clouds' shadow over that stretch: three points on it (the map reaches 10 km around the camera)
        float cl = (CloudSunT(pwCam + Ew * (dist + rest * 0.2), LwCloud) + CloudSunT(pwCam + Ew * (dist + rest * 0.5), LwCloud) +
            CloudSunT(pwCam + Ew * (dist + rest * 0.8), LwCloud)) / 3.0;
        float3 S = (sunColour * phSun * cl + sky) * sigS;
        float3 Ts = exp(-sigT * min(rest, 1e5));
        Lsum += T * (S - S * Ts) / max(sigT, 1e-7);
        T *= Ts;
    }
    float k = g_f3.z;
    float3 outL = Lsum * k;
    float a = lerp(1.0, dot(T, float3(0.2126, 0.7152, 0.0722)), k);
    outL = all(outL == outL) ? max(outL, 0.0) : 0.0;
    g_out[id.xy] = float4(outL, saturate(a == a ? a : 1.0));
}
