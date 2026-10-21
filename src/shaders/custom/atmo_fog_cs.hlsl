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
// S7 (Lighting v1, g_f6.x): u1 = the same for the whole ray, to the end of the air (sky pixels included), for the sky dome.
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
    float4 g_f6;   // x 1 = S7 (one air): also the haze along every ray to the end of the air into u1 (the sky dome applies it
                   // to the sky in place of the game's fog column); y 1 = the thickness from the game's own fog volume (t7, per
                   // pixel and step; our light, its amount; the strength g_f3.z scales its optical depth); z 1 = with it, the
                   // light of the fog is the game's too (its colour and level), ours only its structure (FogLightGame); w unused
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
Texture2D<float4> g_foxFog : register(t7);   // g_f6.y: the game's fog volume (its combine's t12: 128 log-depth slices in 32 x 4
                                             // tiles of 16 x 64 cells over the screen; a = transmittance from the camera)
StructuredBuffer<float4> g_cloudAmb : register(t6);   // the clouds' ambient (cloud_march_cs pass 0): [3] + [4] the sky light
                                                       // under them (AtmoSkyUnderClouds)
SamplerComparisonState g_cmp : register(s0);
SamplerState g_lin : register(s1);
RWTexture2D<float4> g_out : register(u0);
RWTexture2D<float4> g_outSky : register(u1);   // S7: rgb = in-scatter, a = transmittance, camera -> the end of the air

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
    // past the map (20 km around the camera) the map's mean, its 1 x 1 mip, faded in over its outer 10 %; was 1 (no cloud
    // shadow): the haze in front of far mountains stayed sunlit under a rain deck (screenshot 20261019130625)
    float tMean = g_cloudMap.SampleLevel(g_lin, float2(0.5, 0.5), 8.0);
    float edge = saturate(min(min(uv.x, uv.y), min(1.0 - uv.x, 1.0 - uv.y)) * 10.0);
    float t = edge > 0.0 ? g_cloudMap.SampleLevel(g_lin, uv, 0) : tMean;
    t = lerp(tMean, t, edge);
    return t == t ? saturate(t) : 1.0;
}

// The game's fog from the camera to view depth vz (m) at this pixel (ndc), sampled as its combine does (DR_VolFog_TppTonemap:
// zEnc = saturate(log2(vz) x cPSScene[25].x) x 127, two slices blended): rgb = its in-scatter (x cPSScene[25].y, as the combine
// adds it), a = its transmittance
float4 FoxFog(float2 ndc, float vz)
{
    float zEnc = saturate(log2(max(vz, 1e-3)) * g_scene[25].x) * 127.0;
    float4 fuv = ndc.xyxy * float4(15.0 / 1024.0, 63.0 / 512.0, 15.0 / 1024.0, 63.0 / 512.0) +
        float4(1.0 / 64.0, 1.0 / 8.0, 1.0 / 64.0, 1.0 / 8.0);
    float2 zInt = floor(float2(zEnc, min(max(zEnc + 1.0, 0.0), 127.0)));
    float2 zSlice = zInt / 32.0;
    float4 layer = float4(frac(zSlice.x) * 32.0, floor(zSlice.x), frac(zSlice.y) * 32.0, floor(zSlice.y));
    fuv += layer * float4(1.0 / 32.0, 0.25, 1.0 / 32.0, 0.25);
    float4 f0 = g_foxFog.SampleLevel(g_lin, fuv.xy, 0);
    float4 f1 = g_foxFog.SampleLevel(g_lin, fuv.zw, 0);
    float4 f = lerp(f0, f1, frac(zEnc));
    f.rgb *= g_scene[25].y;
    return all(f == f) ? float4(max(f.rgb, 0.0), saturate(f.a)) : float4(0.0, 0.0, 0.0, 1.0);
}

float FoxFogT(float2 ndc, float vz)
{
    return FoxFog(ndc, vz).a;
}

// Lighting v1 (2026-10-19): the fog's light from the game's fog, ours as its structure. With the game's thickness our own light
// came out a white veil about twice as bright as the game's fog colour (screenshots 20261019153253 / 153345: far valley 214 /
// 206 / 206 vs the game's 143 / 145 / 142), and the game's far backdrop mountains keep its teal fog. So: the game's in-scatter
// (fx, at our opacity) x how much of the light our march found against the same march in clear, unshadowed light (m: sunbeams,
// cloud shadows, the sky dimmed under our clouds; one factor, so the hue stays the game's), turning to our own light at the
// game's level by w (our clouds' cover); our lamps' glow on top.
float3 FogLightGame(float4 fx, float3 Lact, float3 Lref, float3 Llamp, float3 T, float w)
{
    const float3 kL = float3(0.2126, 0.7152, 0.0722);
    float lumRef = dot(Lref, kL);
    float m = lumRef > 1e-9 ? clamp(dot(Lact, kL) / lumRef, 0.0, 2.0) : 1.0;
    float op = saturate(1.0 - dot(T, kL));
    float opF = max(1.0 - fx.a, 1e-4);
    float3 Lfox = fx.rgb * min(op / opF, 4.0);
    float3 ours = Lact * (lumRef > 1e-9 ? dot(Lfox, kL) / lumRef : 0.0);
    return lerp(Lfox * m, ours, saturate(w)) + Llamp;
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
    const bool s7 = g_f6.x > 0.5;
    if (g_f3.z <= 0.0 || (depth <= 0.0 && !s7))
    {
        g_out[id.xy] = float4(0.0, 0.0, 0.0, 1.0);   // the sky: its own atmosphere (the sky dome)
        if (s7)
        {
            g_outSky[id.xy] = float4(0.0, 0.0, 0.0, 1.0);
        }
        return;
    }
    const bool skyPx = depth <= 0.0;   // S7 only: the sky's ray is marched like the land's, then carried to the end of the air
    // Lighting v1 (2026-10-19): how thick the fog is comes from the game's own fog volume, how it is lit from ours. Measured on
    // two captures, the game's fog is ~10-20x thicker than our haze at 0.3-4 km (human: "things far away seem much crisper");
    // its volume also carries its weather, places and mission fogs
    const bool foxThick = g_f6.y > 0.5;
    const bool foxLight = foxThick && g_f6.z > 0.5;   // the fog's light from the game's fog too (FogLightGame)
    // our own colour by how much our clouds cover the sky (a few clouds: the game's colour; a deck: ours)
    const float wCol = (foxLight && g_f5.x > 0.5) ? saturate((g_f5.y - 0.3) / 0.6) : 0.0;
    float2 ndc = (float2(fullPx) + 0.5) / g_size.zw * 2.0 - 1.0;
    ndc.y = -ndc.y;
    float2 screen = ndc - g_scene[28].xy;
    float4 proj = g_scene[21];
    float3 dirV = float3(screen * proj.xy, 1.0);
    float dirLen = length(dirV);
    float surfaceDist = skyPx ? 1e9 : (proj.z / (depth - proj.w)) * dirLen;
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
    float3 skyRef = 0.0;   // the same without our clouds (the reference for FogLightGame)
    if (g_f2.w > 0.0)
    {
        sky = (AtmoSkyMatched(g_atmo, float3(0.0, 1.0, 0.0)) + AtmoSkyMatched(g_atmo, normalize(float3(Ew.x, 0.0, Ew.z) + 1e-4)))
            * 0.5 * g_f2.w * 0.25 * kPi;   // pi x isotropic phase (1/4pi) x 4pi of sky ~ the mean sky radiance x pi
        skyRef = sky;
        // under our clouds the air is lit by the grey cloud deck, not the clear blue sky: toward grey by the clouds' cover,
        // darker in rain (human 2026-10-19: bright blue haze under grey clouds)
        float cov = saturate(g_f5.y);
        sky = lerp(sky, dot(sky, float3(0.2126, 0.7152, 0.0722)) * (1.0 - 0.5 * saturate(g_f5.z)), cov);
        float4 phys = g_atmo[28];
        float4 rc = g_cloudAmb[3];
        float4 rc4 = g_cloudAmb[4];
        // the own haze's weight: Fox's day factor ([28].w; at night the model sky is black: the path above, as before)
        const float wOwn = (g_f5.w > 0.5 && rc.w > 0.5 && rc4.w > 0.5) ? saturate(phys.w) : 0.0;
        if (wOwn > 0.0)
        {
            // our clouds own the haze: the clear model sky at its physical level (the weather does not change it) x what our
            // clouds let through and add (the sky traced through them from the camera, cloud_march_cs pass 0)
            float3 E0[9];
            [unroll]
            for (int c = 0; c < 9; ++c)
            {
                E0[c] = g_atmo[8 + c].rgb;
            }
            // the level (g_f5.w = 2, [lighting] cloud_shade_level, 2026-10-20): the GAME's, as the shade's (rt_resolve_cs SkyLight):
            // straight up the sky under our clouds equals the match to Fox's sky map; the physical level was ~20x darker at dusk
            // and uncalibrated in a fresh session (dark haze, faint sunbeams)
            float lvl = phys.x;
            if (g_f5.w > 1.5 && g_atmo[4].w > 0.5)
            {
                const float3 kL = float3(0.2126, 0.7152, 0.0722);
                const float upClouds = dot(AtmoSkyUnderClouds(E0, float3(0.0, 1.0, 0.0), rc, rc4), kL);
                const float upGame = dot(AtmoSkyMatched(g_atmo, float3(0.0, 1.0, 0.0)), kL);
                lvl = upClouds > 1e-12 && upGame > 0.0 ? upGame / upClouds : phys.x;
            }
            float3 own = (AtmoSkyUnderClouds(E0, float3(0.0, 1.0, 0.0), rc, rc4) +
                AtmoSkyUnderClouds(E0, normalize(float3(Ew.x, 0.0, Ew.z) + 1e-4), rc, rc4)) * 0.5 * lvl * g_f2.w * 0.25 * kPi;
            sky = lerp(sky, own, wOwn);
            float3 ownClear = (AtmoShEval(E0, float3(0.0, 1.0, 0.0)) + AtmoShEval(E0, normalize(float3(Ew.x, 0.0, Ew.z) + 1e-4))) *
                0.5 * lvl * g_f2.w * 0.25 * kPi;
            skyRef = lerp(skyRef, ownClear, wOwn);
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
    float TfPrev = foxThick ? FoxFogT(ndc, 0.05) : 1.0;   // the game's transmittance at the last step (never rises again)
    float3 Lref = 0.0;    // with the game's thickness: the same march in clear, unshadowed light (no lamps)
    float3 Llamp = 0.0;   // ... and the lamps' glow on its own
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
        float3 Sl = 0.0;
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
                Sl += g_scene[23].z * cr.xyz * max(cr.w, 0.0) * LampAtten((int)pt.w, len, p6) * 0.25 * g_f2.z;
            }
        }
        if (foxThick)
        {
            // this step's optical depth = the drop of the game's fog transmittance over it (x the strength); the light ours,
            // the albedo our mix of haze and ground fog at this height
            float Tf1 = min(FoxFogT(ndc, t1 / dirLen), TfPrev);
            float dTau = max(log(max(TfPrev, 1e-6)) - log(max(Tf1, 1e-6)), 0.0) * g_f3.z;
            TfPrev = Tf1;
            float3 alb = (d.x + d.y) > 1e-12 ? sigS / (d.x + d.y) : 0.9;
            float Ts1 = exp(-dTau);
            float3 wgt = T * alb * (1.0 - Ts1);
            Lsum += wgt * S;
            Lref += wgt * (sunColour * phSun + skyRef);
            Llamp += wgt * Sl;
            T *= Ts1;
        }
        else
        {
            S = (S + Sl) * sigS;
            float3 Ts = exp(-sigT * dt);
            Lsum += T * (S - S * Ts) / max(sigT, 1e-7);
            T *= Ts;
        }
    }
    if (s7)
    {
        // S7 (Lighting v1, one air): the same air from the end of the march to the end of the atmosphere, in closed form, for
        // the sky dome (u1; it applies sky x a + rgb in place of the game's fog column), so the sky behind the far land ends in
        // the land's own haze. Exponential layers (haze 1.2 km, ground fog g_f0.w) from the height reached; the earth's curve
        // bounds a level ray: mu_eff = (mu + sqrt(mu^2 + 4 c^2)) / 2, c = sqrt(2H / (pi R)) (air mass sqrt(pi R H / 2) at mu = 0,
        // ~110 km for the haze; within 6 % of a numeric integration on the sphere at every height); a ray below the horizon
        // counts as level. Land pixels get it too (as if the surface were not there), so the dome's
        // bilinear fetch next to the land is smooth.
        float mu = max(Ew.y, 0.0);
        float hs = max(camH + Ew.y * dist, 0.0);
        float2 d0 = Density(hs);
        float fogH = max(g_f0.w, 1.0);
        float muH = 0.5 * (mu + sqrt(mu * mu + 4.0 * 2.0 * 1200.0 / (kPi * 6.36e6)));
        float muF = 0.5 * (mu + sqrt(mu * mu + 4.0 * 2.0 * fogH / (kPi * 6.36e6)));
        float tauH = d0.x * 1200.0 / muH;
        float tauF = d0.y * fogH / muF;
        float tau = tauH + tauF;
        if (foxThick)
        {
            // the game's thickness from here to its volume's far end (where it takes its own fog over the sky: the last slice)
            float Tfar = min(FoxFogT(ndc, 1e9), TfPrev);
            tau = max(log(max(TfPrev, 1e-6)) - log(max(Tfar, 1e-6)), 0.0) * g_f3.z;
        }
        // the clouds' shadow where the haze lies along the ray (a quarter, half and three quarters of its depth; past the
        // clouds' map: its mean)
        float sH = 1200.0 / muH;
        float clS = (CloudSunT(pwCam + Ew * (dist + sH * 0.29), LwCloud) + CloudSunT(pwCam + Ew * (dist + sH * 0.69), LwCloud) +
            CloudSunT(pwCam + Ew * (dist + sH * 1.39), LwCloud)) / 3.0;
        float3 albS = (tauH + tauF) > 1e-9 ? (0.9 * tauH + albedoFog * tauF) / (tauH + tauF) : 0.9;
        float Ti = exp(-min(tau, 60.0));
        float3 Linf = Lsum + T * (sunColour * phSun * clS + sky) * albS * (1.0 - Ti);
        float3 Tinf = T * Ti;
        const float kS = foxThick ? 1.0 : g_f3.z;   // with the game's thickness the strength already scaled the optical depth
        float3 oL = Linf * kS;
        if (foxThick)
        {
            float3 LinfRef = Lref + T * (sunColour * phSun + skyRef) * albS * (1.0 - Ti);
            // the game's own sky fog is its volume's far end (the sky dome takes it by its sky-fog amount)
            oL = foxLight ? FogLightGame(FoxFog(ndc, 1e9), Linf, LinfRef, Llamp, Tinf, wCol) : Linf + Llamp;
        }
        float aS = lerp(1.0, dot(Tinf, float3(0.2126, 0.7152, 0.0722)), kS);
        g_outSky[id.xy] = float4(all(oL == oL) ? max(oL, 0.0) : 0.0, saturate(aS == aS ? aS : 1.0));
    }
    if (skyPx)
    {
        g_out[id.xy] = float4(0.0, 0.0, 0.0, 1.0);   // the combine: no fog of its own on a sky pixel (the dome takes u1)
        return;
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
        if (foxThick)
        {
            float TfS = min(FoxFogT(ndc, surfaceDist / dirLen), TfPrev);
            float dTau = max(log(max(TfPrev, 1e-6)) - log(max(TfS, 1e-6)), 0.0) * g_f3.z;
            float3 alb = (d.x + d.y) > 1e-12 ? sigS / (d.x + d.y) : 0.9;
            float Ts1 = exp(-dTau);
            float3 wgt = T * alb * (1.0 - Ts1);
            Lsum += wgt * (sunColour * phSun * cl + sky);
            Lref += wgt * (sunColour * phSun + skyRef);
            T *= Ts1;
        }
        else
        {
            float3 S = (sunColour * phSun * cl + sky) * sigS;
            float3 Ts = exp(-sigT * min(rest, 1e5));
            Lsum += T * (S - S * Ts) / max(sigT, 1e-7);
            T *= Ts;
        }
    }
    float k = foxThick ? 1.0 : g_f3.z;   // with the game's thickness the strength already scaled the optical depth
    float3 outL = Lsum * k;
    if (foxThick)
    {
        outL = foxLight ? FogLightGame(FoxFog(ndc, surfaceDist / dirLen), Lsum, Lref, Llamp, T, wCol) : Lsum + Llamp;
    }
    float a = lerp(1.0, dot(T, float3(0.2126, 0.7152, 0.0722)), k);
    outL = all(outL == outL) ? max(outL, 0.0) : 0.0;
    g_out[id.xy] = float4(outL, saturate(a == a ? a : 1.0));
}
