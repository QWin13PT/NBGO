#ifndef MGSVCS_WATER_SHADOW_HLSLI
#define MGSVCS_WATER_SHADOW_HLSLI

// GAME_BUILD: 1.0.15.4
// The sun pass's shadow filter on the water (ADR-0037 amendment 10). Human 2026-10-11: the shadow of a cliff or a tree has
// a soft edge on the river bank (our sun pass copy, sun_shadow_soft.hlsli: Fox's 4-tap filter, then a contact-hardening
// filter whose penumbra grows with the caster's distance) and a razor edge on the water (Fox's river shader: ONE comparison
// tap, water_common.hlsli WFoxSunShadow; the ocean: nine of them). Here the water calls the SAME filter with the SAME
// settings ([sun_shadow], menu "Sun shadows": Soft / Fox / Copy of Fox), so both edges agree.
//
// sun_shadow_soft.hlsli is included unchanged (it belongs to the lighting work). It expects the sun pass's names, which the
// water provides here:
//   g_ShadowTexture       the water shader's shadow atlas t14: WSHADOW_TEX, defined by the including shader before this include
//   g_samplerPoint_Clamp  g_samplerPointClamp (s9, bound by Fox at the river and ocean draws: FINDINGS "samplers s9 s10 s11 s15")
//   g_samplerShadowCmp    s15, the same name in water_common.hlsli
//   g_scene[12..19]       a static copy of cPSScene's shadow rows (water_common declares the rows by name, not as an array)
//   g_sunP0 / g_sunP1     cMgsvcsSunW at b9: the plugin binds its sun settings buffer (sun_settings_cb, the sun pass's b12) at
//                         b9 for the water draws. b0 b2 b3 b4 b5 are Fox's, b8 cRiverSim, b12 cMgsvcsWater: b9 is free
//                         (VERIFIED on the river_africa_walking_river, water_river_afegan and water_ocean_mb_oceanone exports)
//   FoxShadow             Fox's 4-tap dithered filter, the same code as sun_light_ps.hlsl (repeated here so that file stays
//                         untouched by the water work)
// With b9 unbound (zeros: the emulator's port check, [sun_shadow] enable = 0, or the sun pass failed) g_sunP1.x = 0 blocker
// taps means "no settings": the water keeps Fox's one tap, so the exact port stays exact.

#ifndef WSHADOW_TEX
#error water_shadow.hlsli: define WSHADOW_TEX (the shader's t14 Texture2D) before including it
#endif

cbuffer cMgsvcsSunW : register(b9)
{
    float4 g_sunP0;       // x shadow mode (0 Fox, 1 soft), y softness (x the sun disc radius), z max penumbra (m), w edge contrast
    float4 g_sunP1;       // x blocker taps (0 = buffer not bound), y filter taps, z bias (m), w debug view (unused here)
    float4 g_sunP2;       // BRDF settings of the sun pass, unused by the water
};

// Fox's sun disc radius, cPSLight[1].w at the sun draw (VERIFIED, FINDINGS "Ambient source + sun shadow system": 0.0436, Fox's
// art value). The river draw's cPSLight holds the hemisphere ambient instead, so the value is a named constant here.
static const float kWFoxSunDiscRadius = 0.0436;

// Shim for sun_shadow_soft.hlsli: the rows it reads, copied from the named cPSScene rows of water_common.hlsli.
static float4 g_scene[30];

void WSunSceneInit()
{
    g_scene[12] = g_shadowProj[0];
    g_scene[13] = g_shadowProj[1];
    g_scene[14] = g_shadowProj[2];
    g_scene[15] = g_shadowProj[3];
    g_scene[16] = g_shadowProj2[0];
    g_scene[17] = g_shadowProj2[1];
    g_scene[18] = g_shadowProj2[2];
    g_scene[19] = g_shadowProj2[3];
}

#define g_ShadowTexture WSHADOW_TEX
#define g_samplerPoint_Clamp g_samplerPointClamp

// Fox's filtered shadow: four comparison taps (each a hardware 2x2 PCF) at +-0.375..0.625 px, the offsets alternating per
// pixel (2x2 dither), then (1 - mean)^2. Returns 1 = lit. Same maths as sun_light_ps.hlsl FoxShadow.
float FoxShadow(float2 uv, float z, float2 pxy, float res)
{
    float4 d = step(0.3, frac(pxy.xyxy * 0.5)) * 2.0 - 1.0;
    float4 off = (d * 0.125 + float4(0.5, 0.5, -0.5, -0.5)) * (1.0 / res);
    float s = g_ShadowTexture.SampleCmpLevelZero(g_samplerShadowCmp, uv + off.xy, z);
    s += g_ShadowTexture.SampleCmpLevelZero(g_samplerShadowCmp, uv + off.zy, z);
    s += g_ShadowTexture.SampleCmpLevelZero(g_samplerShadowCmp, uv + off.xw, z);
    s += g_ShadowTexture.SampleCmpLevelZero(g_samplerShadowCmp, uv + off.zw, z);
    s = 1.0 - s * 0.25;
    return s * s;
}

#include "sun_shadow_soft.hlsli"

// A world direction in Fox's view space (rotation only; the per-draw view / inverse-view rule of water_common.hlsli).
float3 WWorldDirToView(float3 d)
{
    if (WViewIsInverse())
    {
        return g_view[0].xyz * d.x + g_view[1].xyz * d.y + g_view[2].xyz * d.z;   // R^T d
    }
    return float3(dot(g_view[0].xyz, d), dot(g_view[1].xyz, d), dot(g_view[2].xyz, d));
}

// Fox's "shadow rate" (1 = lit) for an interpolated cascade-0 shadow position, filtered like the ground:
//   b9 unbound                      Fox's one comparison tap (WFoxSunShadow: the exact river port, Fox's ocean)
//   Sun shadows "Fox" / "Copy"      Fox's 4-tap dithered filter (what Fox's own sun pass gives the ground)
//   Sun shadows "Soft"              the contact-hardening filter of sun_shadow_soft.hlsli, same settings as the ground
// The receiver plane for the soft filter is the flat water (world up in view space): the ripples' tilt must not bias the
// depth comparison. Then Fox's range fade and offset, exactly as WFoxSunShadow.
float WSunShadowSoft(float3 shadowPos, float viewRange, float2 pixel)
{
    float2 uv;
    float z;
    float zScale;
    float level;
    WFoxShadowAtlasLevel(shadowPos, uv, z, zScale, level);
    float zRef = max(z, 1e-6);
    float res = max(g_shadowMapRes.x, 1.0);
    float lit;
    if (g_sunP1.x < 1.0)
    {
        float cmp = g_ShadowTexture.SampleCmpLevelZero(g_samplerShadowCmp, uv, zRef);
        lit = (1.0 - cmp) * (1.0 - cmp);
    }
    else if (g_sunP0.x > 0.5)
    {
        WSunSceneInit();
        float3 nView = WWorldDirToView(float3(0.0, 1.0, 0.0));
        float4 dbg;
        lit = SoftSunShadow(uv, float4(level, 0.0, 0.0, zRef), nView, float3(0.0, 1.0, 0.0), kWFoxSunDiscRadius, pixel, res, dbg);
    }
    else
    {
        lit = FoxShadow(uv, zRef, pixel, res);
    }
    float fade = saturate(g_light[8].x * (viewRange + g_light[8].y));
    float outShadow = fade * (1.0 - lit) + lit;
    return saturate(outShadow - g_light[8].w);
}

#endif
