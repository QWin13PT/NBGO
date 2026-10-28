// One reflection chain for every water shader (water review 2026-10-11 item R; ADR-0031 amendment 8, ADR-0037 amendment 24).
// The sea (water_ocean.hlsli) and the rivers (river3_surface_ps.hlsl) ask the same question - what does the water mirror along
// this ray? - and get the answer from the same links, front to back, the first that answers wins (ADR-0040's specular chain):
//   1. screen space   WSsrTrace (water_common.hlsli): the lit frame before the water, where the ray meets something on screen
//                     (banks, rocks, Snake, legs). When the ray ends behind something solid without a clean hit, what is in front
//                     is used, a bit dimmer (the hidden side faces away from the light).
//   2. hardware rays  the water's own reflection rays in RT stage R1's ray pass (ADR-0037 amendment 35, WRtWaterRead): a surface
//                     anywhere in the ray world (off screen, behind the camera), the open sky, or no answer.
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

// ---- link 2: hardware rays (RT stage R1 from the water, ADR-0037 amendment 35; mgsvcs_rt_water.h, rt_water_refl.hlsli) ----
// The ray pass runs before the water is drawn, so the water leaves its surface for the NEXT ray pass (WRtWaterWrite: one full-res
// pixel per half-res cell of the ray grid, the cell's sample pixel 2q + 1) and reads what an earlier pass traced from it
// (WRtWaterRead, ~2-3 frames old: the water point is found again in the traced frame by its camera, and only cells that carry a
// water ray count, so a rock or a leg in front then cannot lend its own reflection).
cbuffer cRtWater : register(b10)
{
    float4 g_rtw0;   // xyz E of the traced pass (its positions are world - E), w 1 = ray results bound (t29, t30)
    float4 g_rtw1;   // xy half-res size of the ray grid, z 1 = leave this pixel's water surface for the ray pass (u6), w its roughness
};
Texture2D<uint4> g_rtLamp : register(t29);     // the ray pass's lamp output: zw = (r, g), (b, a) halves; a < 0 = a water ray
Texture2D<float4> g_rtPosT : register(t30);    // its positions (world - E); extra row (y = the grid's height): the traced camera
RWTexture2D<uint4> g_rtWaterOut : register(u6);
static float2 s_wRtPixel = float2(-1.0, -1.0);   // this pixel, from WRtWaterWrite (the add-on's answers are found by it)

// Leave this pixel's water surface (world wp) and the direction it mirrors along (R, from the eye's direction E = eye -> point)
// for the ray pass. Only the half-res cell's own sample pixel writes.
void WRtWaterWrite(float2 pixel, float3 wp, float3 R, float3 E)
{
    s_wRtPixel = pixel;
    if (g_rtw1.z < 0.5)
    {
        return;
    }
    int2 px = int2(pixel);
    if ((px.x & 1) == 0 || (px.y & 1) == 0)
    {
        return;
    }
    int2 q = (px - 1) >> 1;
    if (any(q < 0) || q.x >= (int)g_rtw1.x || q.y >= (int)g_rtw1.y)
    {
        return;
    }
    float3 n = R - E;   // the normal that mirrors E into R
    float l = length(n);
    n = l > 1e-4 ? n / l : float3(0.0, 1.0, 0.0);
    n /= abs(n.x) + abs(n.y) + abs(n.z);   // octahedral
    float2 o = n.xy;
    if (n.z < 0.0)
    {
        o = (1.0 - abs(n.yx)) * float2(n.x >= 0.0 ? 1.0 : -1.0, n.y >= 0.0 ? 1.0 : -1.0);
    }
    o = saturate(o * 0.5 + 0.5);
    uint w = (uint)round(o.x * 4095.0) | ((uint)round(o.y * 4095.0) << 12) | ((uint)round(saturate(g_rtw1.w) * 127.0) << 24) | 0x80000000u;
    g_rtWaterOut[q] = uint4(asuint(wp), w);
}

float2 WRtUnpack2(uint v)
{
    return float2(f16tof32(v & 0xffffu), f16tof32(v >> 16));
}

// What the water rays of the traced pass saw round water point wp (world): the 3 x 3 cells round where the traced camera saw wp,
// weighted by their distance from it, only cells that traced from water. hit = share that landed on a known surface (L = their mean
// light, HDR), sky = share that reached the open sky; the rest had no answer. False when nothing could be read.
// ADR-0071 amendment 1: the lighting add-on's rays (g_rtw0.w = 2): t29 its answer per cell of this grid (the layout above: zw
// halves, -2 a hit with its light, -3 the open sky), t30 the water point each was traced from. Asked a frame ago: the cells round
// this pixel's, weighted by how near the point they traced from is to this one (the camera's motion moves the cells).
bool WNbWaterRead(float3 wp, out float3 L, out float hit, out float sky)
{
    L = 0.0;
    hit = 0.0;
    sky = 0.0;
    if (s_wRtPixel.x < 0.0)
    {
        return false;
    }
    // one rolled loop (the sea inlines this per reflection: unrolled it added ~5 s to its compile); points within ~2 m count,
    // half a metre apart weighs e^-1
    int2 c0 = int2(floor((s_wRtPixel - 1.0) * 0.5 + 0.5));
    float wAll = 0.0, wHit = 0.0, wSky = 0.0;
    float3 Ls = 0.0;
    [loop]
    for (int k = 0; k < 9; ++k)
    {
        int2 q = c0 + int2(k % 3 - 1, k / 3 - 1);
        if (any(q < 0) || q.x >= (int)g_rtw1.x || q.y >= (int)g_rtw1.y)
        {
            continue;
        }
        float4 p = g_rtPosT.Load(int3(q, 0));
        float3 dp = p.xyz - wp;
        float d2 = dot(dp, dp);
        if (p.w < 0.5 || d2 > 4.0)
        {
            continue;
        }
        uint4 o = g_rtLamp.Load(int3(q, 0));
        float2 ba = WRtUnpack2(o.w);
        if (!(ba.y < -0.5))
        {
            continue;
        }
        float w = exp(-d2 * 4.0);
        wAll += w;
        if (ba.y < -2.5)
        {
            wSky += w;
        }
        else
        {
            float3 c = float3(WRtUnpack2(o.z), ba.x);
            if (all(c == c) && all(c < 6e4))
            {
                Ls += w * c;
                wHit += w;
            }
        }
    }
    if (wAll < 1e-4)
    {
        return false;   // nothing traced near this point (a fast turn, or new water)
    }
    hit = wHit / wAll;
    sky = wSky / wAll;
    L = wHit > 1e-6 ? Ls / wHit : 0.0;
    return true;
}

bool WRtWaterRead(float3 wp, out float3 L, out float hit, out float sky)
{
    if (g_rtw0.w > 1.5)
    {
        return WNbWaterRead(wp, L, hit, sky);
    }
    L = 0.0;
    hit = 0.0;
    sky = 0.0;
    if (g_rtw0.w < 0.5)
    {
        return false;
    }
    uint hr = (uint)g_rtw1.y;
    float4 r8 = g_rtPosT.Load(int3(1, hr, 0));
    float4 r9 = g_rtPosT.Load(int3(2, hr, 0));
    float4 r10 = g_rtPosT.Load(int3(3, hr, 0));
    float4 pj = g_rtPosT.Load(int3(4, hr, 0));
    float4 c28 = g_rtPosT.Load(int3(5, hr, 0));
    float4 ce = g_rtPosT.Load(int3(6, hr, 0));
    if (ce.w < 0.5 || c28.z <= 0.0)
    {
        return false;
    }
    float3 dd = (wp - g_rtw0.xyz) - ce.xyz;
    float3 vv = dd.x * r8.xyz + dd.y * r9.xyz + dd.z * r10.xyz;
    if (vv.z <= 0.01)
    {
        return false;
    }
    float2 cl = vv.xy / (pj.xy * vv.z) + c28.xy;
    float2 pf = float2((cl.x * 0.5 + 0.5) * c28.z, (0.5 - cl.y * 0.5) * c28.w);
    float2 hc = (pf - 1.5) * 0.5;   // the ray grid's cell q samples full-res pixel 2q + 1 (centre 2q + 1.5)
    int2 c0 = int2(round(hc));
    float wAll = 0.0, wHit = 0.0, wSky = 0.0;
    float3 Ls = 0.0;
    [unroll]
    for (int k = 0; k < 9; ++k)
    {
        int2 q = c0 + int2(k % 3 - 1, k / 3 - 1);
        if (any(q < 0) || q.x >= (int)g_rtw1.x || q.y >= (int)hr)
        {
            continue;
        }
        uint4 o = g_rtLamp.Load(int3(q, 0));
        float2 ba = WRtUnpack2(o.w);
        if (!(ba.y < -0.5))
        {
            continue;   // no water ray here (the G-buffer's own R1 ray, or nothing)
        }
        float2 dq = float2(q) - hc;
        float w = exp(-dot(dq, dq) * 0.8);
        wAll += w;
        if (ba.y < -2.5)
        {
            wSky += w;
        }
        else if (ba.y < -1.5)
        {
            float3 c = float3(WRtUnpack2(o.z), ba.x);
            if (all(c == c) && all(c < 6e4))
            {
                Ls += w * c;
                wHit += w;
            }
        }
    }
    if (wAll < 1e-4)
    {
        return false;
    }
    hit = wHit / wAll;
    sky = wSky / wAll;
    L = wHit > 1e-6 ? Ls / wHit : 0.0;
    return true;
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
    float ssrScale;     // how much of the screen's answer is taken (1; the river fades it out where it mirrors almost nothing)
    // 2. hardware rays (amendment 35): read the water rays where cRtWater has results
    bool rtOn;
    // 3. voxel world
    float voxCone;      // tan of the cone half-angle
    float voxMax;       // m
    int voxSteps;       // the march's step limit (0 = no voxel world here)
    float voxScale;     // how much of the voxel world's answer is taken (1; the river fades it out where it mirrors little)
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
    float As = saturate(s.a * r.ssrScale);
    // 2. hardware rays (amendment 35): where the screen did not answer, the water's own rays: a known surface (its light), the open
    // sky (the sky link in full, no voxel world, no occlusion guess), or no answer (the links below as before)
    float Ah = 0.0;
    float Ar = 0.0;
    float3 Lr = 0.0;
    if (r.rtOn && As < 0.99)
    {
        float hitR, skyR;
        float3 Lh;
        if (WRtWaterRead(r.wp, Lh, hitR, skyR))
        {
            Ah = hitR;
            Ar = skyR;
            Lr = WReflFromHdr(Lh, r.space);
        }
    }
    float Ag = saturate(1.0 - Ah - Ar);   // the rays' share without an answer
    // 3. voxel world (only where neither the screen nor the rays answered)
    float4 v = 0.0;
    if (As < 0.99 && Ag > 0.0 && r.voxSteps > 0)
    {
        v = VxWaterReflect(r.wp, r.R, g_eyepos.xyz, r.voxCone, r.voxMax, r.voxSteps);
        v *= r.voxScale;
        v.rgb = WReflFromHdr(v.rgb, r.space);
    }
    float Av = saturate(v.a);
    // 4. sky, darkened where the ray is blocked
    float vis = 1.0;
    if (r.occlusion && As < 0.99)   // only the sky behind what the screen did not answer can be blocked (river cost, 2026-10-24)
    {
        vis = WReflectionSkyVisibility(shadowTex, r.occP, r.occR, r.L);
    }
    float3 sky = lerp(r.blocked, r.sky, vis);
    float Ak = lerp(1.0, saturate(r.skyShare), vis);   // a blocked ray mirrors the rock in full, not the caller's share of the sky
    float Aks = saturate(r.skyShare);   // the open sky the rays saw: the caller's share of it, unblocked
    float3 C = s.rgb * As + (1.0 - As) * (Lr * Ah + r.sky * Aks * Ar + Ag * (v.rgb + (1.0 - Av) * sky * Ak));
    float A = As + (1.0 - As) * (Ah + Aks * Ar + Ag * (Av + (1.0 - Av) * Ak));
    float rest = (1.0 - As) * Ag * (1.0 - Av) * Ak;
    float real = saturate(r.skySeen) * vis;
    float skyR = (1.0 - As) * Aks * Ar;
    // a ray that landed on a surface counts as a hit like the voxel world (the sun's glint hides behind it); the open sky it saw
    // counts as sky
    links = float4(As, (1.0 - As) * (Ah + Ag * Av), rest * real + skyR * saturate(r.skySeen), rest * (1.0 - real) + skyR * (1.0 - saturate(r.skySeen)));
    skyVis = (Ar + Ag) > 1e-4 ? (Ar + Ag * vis) / (Ar + Ag) : vis;   // the rays' open sky is unblocked; the rest as the shadow map says
    return float4(C, A);
}

// Debug view colour of the links: red = screen space, green = voxel world, blue = real sky, grey = the caller's own sky (Fox's
// picture or palette) or a blocked ray; black = the water adds no reflection there.
float3 WReflLinksColour(float4 links)
{
    return float3(links.x, links.y, links.z) + links.w * 0.5;
}

#endif
