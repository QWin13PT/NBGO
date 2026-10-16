// One reflection chain for every water shader (water review 2026-10-11 item R; ADR-0031 amendment 8, ADR-0037 amendment 24).
// The sea (water_ocean.hlsli) and the rivers (river3_surface_ps.hlsl) ask the same question - what does the water mirror along
// this ray? - and get the answer from the same links, front to back, the first that answers wins (ADR-0040's specular chain):
//   1. screen space   WSsrTrace (water_common.hlsli): the lit frame before the water, where the ray meets something on screen
//                     (banks, rocks, Snake, legs). When the ray ends behind something solid without a clean hit, what is in front
//                     is used, a bit dimmer (the hidden side faces away from the light).
//   2. hardware rays  reserved: the DXR pass (ADR-0042) slots in here once it traces reflection rays.
//   3. voxel world    VxWaterReflect (voxel_water.hlsli): cliffs, platforms, bridges off screen or behind the camera; 0 when
//                     the voxel lighting is off (unbound).
//   4. sky            the caller's sky, already with the real sky map over it (WSkyPanoOver), darkened where the sun's shadow
//                     map says the ray runs into something (WReflectionSkyVisibility: the underside of a platform, a cliff
//                     overhang, a bridge).
// Colour spaces: the sea shades before the tone curve (W_REFL_HDR: the frame copy is decoded through the inverse tone curve);
// the rivers shade after it, like Fox's river shader (W_REFL_DISPLAY: Fox's own decode of its scene copy, and a soft shoulder
// for the HDR voxel light).
#ifndef MGSVCS_WATER_REFLECT_HLSLI
#define MGSVCS_WATER_REFLECT_HLSLI

#include "water_common.hlsli"
#include "voxel_water.hlsli"

static const int W_REFL_HDR = 0;       // light before the tone curve (the sea)
static const int W_REFL_DISPLAY = 1;   // light after the tone curve (Fox's river shader)

// The frame's encoded colour (tone curve + gamma) in the caller's space.
float3 WReflDecode(float3 enc, int space, float3 tm)
{
    if (space == W_REFL_HDR)
    {
        return WTppTonemapInverse(WGammaDecode(enc), tm);
    }
    return enc * 0.015996 + enc * enc * 0.668276 + enc * enc * enc * 0.317465;   // Fox's decode of its scene copy (river PS)
}

// HDR light (the voxel world) in the caller's space.
float3 WReflFromHdr(float3 hdr, int space)
{
    return space == W_REFL_HDR ? hdr : 1.0 - exp(-hdr);
}

// The real sky (water_skypano_cs.hlsl) over the caller's own sky: first the mean of the ray's elevation row, then the ray's own
// direction where the map has seen it. seen = how much of the result is the real sky (0 = all the caller's).
float3 WSkyPanoOver(Texture2D<float4> pano, Texture2D<float4> rows, float3 r, float3 sky, int space, float3 tm, out float seen)
{
    seen = 0.0;
    uint pw, ph;
    pano.GetDimensions(pw, ph);
    if (pw == 0u)
    {
        return sky;
    }
    float2 puv = WSkyPanoUv(normalize(float3(r.x, max(r.y, 0.0), r.z)));
    float4 row = rows.SampleLevel(g_samplerLinearClamp, float2(0.5, puv.y), 0);   // what this elevation looks like
    if (row.a > 0.0)
    {
        sky = lerp(sky, WReflDecode(row.rgb, space, tm), saturate(row.a));
        seen = saturate(row.a);
    }
    float4 p = pano.SampleLevel(g_samplerLinearClamp, puv, 0);                     // this very direction, where seen
    if (p.a > 0.0)
    {
        sky = lerp(sky, WReflDecode(p.rgb, space, tm), saturate(p.a));
        seen = seen + (1.0 - seen) * saturate(p.a);
    }
    return sky;
}

struct WReflIn
{
    float3 wp;          // the water point (world)
    float3 R;           // the reflected ray
    int space;          // W_REFL_HDR / W_REFL_DISPLAY
    float3 tm;          // tone curve parameters (W_REFL_HDR)
    // 1. screen space
    bool ssrOn;
    float2 texScale;    // viewport uv -> texture uv
    float jitter;
    int ssrSteps;
    float ssrMax;       // m
    float ssrBlur;      // uv half-width of the blur at the hit (wave roughness; 0 = sharp)
    // 3. voxel world
    float voxCone;      // tan of the cone half-angle
    float voxMax;       // m
    // 4. sky
    float3 sky;         // the caller's sky in its space (with the real sky map over it, WSkyPanoOver)
    float skyShare;     // how much of the sky the caller adds (1 = all of it; the river's share of Fox's sky picture)
    float skySeen;      // how much of the sky is the real sky (debug view only)
    bool occlusion;     // test the ray against the sun's shadow map
    float3 occP;        // from where (the sea: its rest position, steadier than the moving wave)
    float3 occR;        // along which ray (a flatter one: occlusion is large-scale, a per-wave ray flickers)
    float3 L;           // sun direction
    float3 blocked;     // what a blocked ray sees (the shaded underside), in the caller's space
};

// Returns premultiplied colour (rgb) and coverage (a): the caller adds rgb over (1 - a) of its own reflection, i.e.
// col = col * (1 - w a) + w rgb for a reflection weight w. links = how much each link answered: x screen space, y voxel world,
// z real sky, w the caller's own sky (or a blocked ray); they sum to a. skyVis = the sky visibility along the ray (1 = open).
float4 WaterReflect(Texture2D depthTex, Texture2D sceneTex, Texture2D shadowTex, WReflIn r, out float4 links, out float skyVis)
{
    links = 0.0;
    // 1. screen space
    float4 s = 0.0;
    if (r.ssrOn)
    {
        float4 t = WSsrTrace(depthTex, sceneTex, r.texScale, r.wp, r.R, r.jitter, r.ssrMax, r.ssrSteps, r.ssrBlur);
        if (t.w > 0.0)
        {
            s = float4(WReflDecode(t.rgb, r.space, r.tm), t.w);
        }
        else if (t.w < 0.0)
        {
            s = float4(WReflDecode(t.rgb, r.space, r.tm) * 0.6, -t.w * 0.8);   // behind something solid to the end: what is in front
        }
    }
    float As = saturate(s.a);
    // 2. hardware rays: reserved (ADR-0042)
    // 3. voxel world (only where the screen did not answer)
    float4 v = 0.0;
    if (As < 0.99)
    {
        v = VxWaterReflect(r.wp, r.R, g_eyepos.xyz, r.voxCone, r.voxMax);
        v.rgb = WReflFromHdr(v.rgb, r.space);
    }
    float Av = saturate(v.a);
    // 4. sky, darkened where the ray is blocked
    float vis = 1.0;
    if (r.occlusion)
    {
        vis = WReflectionSkyVisibility(shadowTex, r.occP, r.occR, r.L);
    }
    float3 sky = lerp(r.blocked, r.sky, vis);
    float Ak = lerp(1.0, saturate(r.skyShare), vis);   // a blocked ray mirrors the rock in full, not the caller's share of the sky
    float3 C = s.rgb * As + (1.0 - As) * (v.rgb + (1.0 - Av) * sky * Ak);
    float A = As + (1.0 - As) * (Av + (1.0 - Av) * Ak);
    float rest = (1.0 - As) * (1.0 - Av) * Ak;
    float real = saturate(r.skySeen) * vis;
    links = float4(As, (1.0 - As) * Av, rest * real, rest * (1.0 - real));
    skyVis = vis;
    return float4(C, A);
}

// Debug view colour of the links: red = screen space, green = voxel world, blue = real sky, grey = the caller's own sky (Fox's
// picture or palette) or a blocked ray; black = the water adds no reflection there.
float3 WReflLinksColour(float4 links)
{
    return float3(links.x, links.y, links.z) + links.w * 0.5;
}

#endif
