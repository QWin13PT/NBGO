// Spray particles, pixel shader (ADR-0031). Drawn inside Fox's ocean draw state (same cbuffers as our ocean PS):
// sun direction / colour, Fox's cascaded sun shadow (t14 + s15 + cPSLight fade, bound by Fox for the ocean),
// VolFog atlas, TppTonemap + gamma, scene depth. Premultiplied alpha (Fox's water blend).
//   droplets (kind 0): a clump of drops; the quad is stretched along the motion, so each drop is a short streak
//   mist (kind 1):     a soft, broken-up puff
// Light: the sun only where Fox's shadow map sees it (spray under the platform is lit by the sky alone), scattered
// mostly forward (Henyey-Greenstein: backlit spray glows), plus skylight. Soft fade against the scene depth.
// MGSVCS_SPRAY_RIVER = 1: river spray (river_spray_cs), drawn inside Fox's RIVER draw state after the last river piece: the
// river's sun (cPSObject [0] direction, [1] colour x exposure) and sky (cPSLight, as Fox's river shader), and no tonemap
// (Fox's river output is not tonemapped either).
#ifndef MGSVCS_SPRAY_RIVER
#define MGSVCS_SPRAY_RIVER 0
#endif
#include "water_common.hlsli"

Texture2D g_sprayFog : register(t12);     // Fox VolFog atlas (as the ocean PS)
Texture2D g_sprayDepth : register(t13);   // Fox scene depth
Texture2D g_sprayShadow : register(t14);  // Fox sun shadow atlas

struct SprayVsOut
{
    float4 pos : SV_Position;
    float2 uv : TEXCOORD0;
    float4 world : TEXCOORD1;
    float4 seed : TEXCOORD2;
};

float SprayHash(float2 p)
{
    float3 q = frac(float3(p.xyx) * 0.1031);
    q += dot(q, q.yzx + 33.33);
    return frac((q.x + q.y) * q.z);
}

float SprayNoise(float2 p)
{
    float2 i = floor(p);
    float2 f = frac(p);
    f = f * f * (3.0 - 2.0 * f);
    return lerp(lerp(SprayHash(i), SprayHash(i + float2(1, 0)), f.x), lerp(SprayHash(i + float2(0, 1)), SprayHash(i + float2(1, 1)), f.x), f.y);
}

float SprayPhase(float cosT, float g)
{
    return (1.0 - g * g) / pow(max(1.0 + g * g - 2.0 * g * cosT, 1e-4), 1.5) / (4.0 * 3.14159265);
}

float4 main(SprayVsOut i) : SV_Target
{
    float r = length(i.uv);
    if (r >= 1.0 || i.world.w <= 0.0)
    {
        discard;
    }
    bool flake = i.seed.z > 1.5;
    bool mist = i.seed.z > 0.5 && !flake;
    float density;
    if (flake)
    {
        // foam patch: dense when fresh, bubbles burst and it opens into lace as it ages
        float2 nuv = i.uv * 1.8 + i.seed.x * 53.0;
        float n = SprayNoise(nuv) * 0.55 + SprayNoise(nuv * 2.3 + 3.0) * 0.3 + SprayNoise(nuv * 5.1 + 7.0) * 0.15;
        float open = 0.3 + 0.4 * i.seed.w;
        density = saturate((n - open) * 5.0) * saturate((1.0 - r) * 3.0) * 0.9;
    }
    else if (mist)
    {
        // puff broken into wisps (per-particle offset so no two look alike)
        float2 nuv = i.uv * 2.2 + i.seed.x * 37.0;
        float n = SprayNoise(nuv) * 0.6 + SprayNoise(nuv * 2.7 + 5.0) * 0.4;
        density = saturate((1.0 - r * r) * 1.3) * saturate(n * 1.6 - 0.3) * 0.12;
    }
    else
    {
        // clump of drops: a few cells across, more along the streak (the quad is already stretched, so each
        // round drop becomes a motion streak); denser in the middle of the clump
        float2 g = float2(i.uv.x * 3.5, i.uv.y * 3.5) + i.seed.x * 91.0;
        float2 cell = floor(g);
        float2 f = frac(g) - 0.5;
        float h = SprayHash(cell);
        float2 off = (float2(SprayHash(cell + 7.1), SprayHash(cell + 3.7)) - 0.5) * 0.5;
        float drop = saturate(1.0 - length((f - off) * float2(1.0, i.seed.w)) / (0.18 + 0.15 * h));
        drop *= step(0.35, h);
        density = saturate(drop * 1.6) * saturate((1.0 - r) * 2.5) * 0.75 + saturate(1.0 - r) * 0.03;
    }
    // soft particle: fade where the spray meets geometry or the water
    float2 pixel = i.pos.xy - 0.5;
    float2 suv = (pixel + 0.5) * g_renderBuffer.zw;
    float sceneD = g_sprayDepth.SampleLevel(g_samplerPointClamp, suv, 0).x;
    float sceneZ = sceneD > 0.0 ? WViewZFromDepth(sceneD) : 1e6;
    float soft = saturate((sceneZ - i.seed.y) / (mist ? 0.8 : (flake ? 0.15 : 0.25)));
    float alpha = density * i.world.w * soft;
    if (alpha <= 0.002)
    {
        discard;
    }
    // light. Sun: through Fox's shadow map, and Fox's day / night factor (as our ocean). Sky: the same sky
    // estimate as our ocean (Fox's water palette, darker at night through the exposure adaptation) - not a
    // fraction of the sun, which kept spray in shadow and at night nearly as bright as in sunlight.
    // Scattering: 4 pi x Henyey-Greenstein (1 = isotropic): drop clumps scatter many times (g 0.3, fairly
    // even: white-grey from any side), fine mist mostly forward (g 0.7: glows when backlit, faint otherwise).
    float3 L = normalize(g_objLocal[0].xyz);
    float3 V = normalize(g_eyepos.xyz - i.world.xyz);
#if MGSVCS_SPRAY_RIVER
    float3 sunColor = g_exposure.z * g_objLocal[1].xyz;
    float dayNight = 1.0;
    float3 skyLight = g_exposure.z * (g_light[1].xyz + 0.6 * g_light[0].xyz);   // Fox's river ambient for a cloud lit from all sides
#else
    float3 sunColor = g_exposure.z * g_mat[7].xyz;
    float3 sunDirAtm = g_mat[3].xyz;
    float dayNight = saturate((sunDirAtm.y - 0.04) * 14.0 + 1.0) + saturate(1.0 - (sunDirAtm.y + 0.24) * 14.0) * 0.5;
    dayNight *= dayNight;
    float exposureAdapt = max(saturate(0.0001 / max(g_exposure.z, 1e-8)), 0.35);
    float3 sunNorm = normalize(max(sunColor, 1e-6));
    float3 skyLight = (float3(0.06, 0.105, 0.195) * 3.5 + float3(0.135, 0.22, 0.28) * 4.2) * 0.5 * exposureAdapt *
        lerp(0.35, sunNorm, 0.5) * dayNight;
#endif
    float sunVis = WFoxSunShadow(g_sprayShadow, WShadowPosOfWorld(i.world.xyz), i.seed.y) * dayNight;
    float cosT = dot(-V, L);
    float3 col;
    if (flake)
    {
        // foam on the water: a white diffuse surface facing up (albedo ~0.8)
        col = 0.8 * (sunColor * sunVis * saturate(L.y) * 1.1 + skyLight * 1.2);
    }
    else if (mist)
    {
        float f = min(4.0 * 3.14159265 * SprayPhase(cosT, 0.7), 5.0);
        col = 0.85 * (sunColor * sunVis * 0.5 * (0.3 + 0.7 * f) + skyLight * 0.8);
    }
    else
    {
        float f = 4.0 * 3.14159265 * SprayPhase(cosT, 0.3);
        col = 0.85 * (sunColor * sunVis * 0.7 * (0.4 + 0.6 * f) + skyLight);
    }
    // Fox's fog + tonemap + gamma, premultiplied
    float4 fog = WFoxFog(g_sprayFog, pixel, i.seed.y);
    col = fog.rgb + col * fog.a;
#if !MGSVCS_SPRAY_RIVER
    col = WTppTonemap(col, g_mat[4].xyz);
#endif
    col = WFoxGammaEncode(saturate(col));
    return float4(col * alpha, alpha);
}
