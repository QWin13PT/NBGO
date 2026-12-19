// River v3 surface (ADR-0037): Fox's river pixel shader, ported line by line from its annotated disassembly
// (analysis/raw/mgsvcs_asm_ac5ca67fc05aac36.txt, Prim_TppPrimRiverTlHnmRpl_ps), with hooks where river v3 changes the water.
//
// Why a port: the surface can only react per pixel if the pixel shader is ours (Fox's polygons are 7-12 m between vertices, so
// the vertex stage cannot show a 30 m channel). With MGSVCS_RIVER_V3 = 0 this shader must reproduce Fox's frame exactly
// (checked against the capture's reference image in the frame emulator); river v3 then changes only
//   - the two scrolling normal layers: carried by the SOLVED flow instead of one uniform scroll (flow around rocks, faster
//     in narrows, dead water behind obstacles),
//   - a macro slope from the wave field + Bernoulli surface (bow waves, wakes, standing waves),
//   - Fox's own authored whitewater (the second material, painted at some rocks by a mask) is replaced by river v3's impact foam:
//     the same texture, lighting and transparency, at every obstacle and the player (r9.x; the lace below is only the fallback),
//   - screen-space reflections of the lit scene (banks, rocks, Snake, lamps at night) over Fox's static cubemap (r9.w).
//
// Variants: MGSVCS_RIVER_RIPPLE 1 = reads Fox's screen-space ripple texture (t6): TlHnmRpl (ac5c) and TlRpl (b1c7).
//           MGSVCS_RIVER_MODEL 1 = Fox's river-MODEL shader instead (Prim_TppRiverModelShHnmRpl_ps, f108564bdf3ece9c and
//           a7f926bb5a2ec8a6; human 2026-10-16: "that water is not affected by our water system", captures africa_water*.rdc):
//           the same shading without the second material (no second texture, no mask: t4 is the ripple texture), material rows
//           [1] transparency / depth blend / reflection / distortion, [2] shadow rate / ripple power / ripple shifts, [3] normal uv
//           scales xy, cubemap intensity z, oil w, [4] weather colour; inputs without the second uv (TBN in TEXCOORD5..7); the
//           cubemap colour has its own intensity branch and the oil fringes; and the soft-blend second target (SV_Target1).
//
// Bindings: Fox's own for this draw (b0 system, b2 scene, b3 light, b4 material, b5 object; t0 base, t1 normal, t2 cube,
// t3 scene copy, t4 second base, t5 mask, t6 ripple, t12 fog, t13 depth, t14 shadow; samplers s9 s10 s11 s15), plus for v3:
// b8 = cRiverSim (r9: x whitewater from v3 foam, z its amount, w reflection amount), t16 flow (xy velocity, z Bernoulli, w Froude, 256^2 at 0.5 m), t20 surface map (xy surface tilt, z water fraction,
// w foam; 512^2 at 0.25 m, river_surf_cs.hlsl). Both are read with ONE hardware-filtered fetch each (toroidal: uv = world xz / 128, wrap).
#ifndef MGSVCS_RIVER_RIPPLE
#define MGSVCS_RIVER_RIPPLE 1
#endif
#ifndef MGSVCS_RIVER_V3
#define MGSVCS_RIVER_V3 0
#endif
#ifndef MGSVCS_RIVER_MODEL
#define MGSVCS_RIVER_MODEL 0
#endif
#ifndef MGSVCS_R3_CHAIN
#define MGSVCS_R3_CHAIN 0   // 1 = the reflection chain shared with the sea (water_reflect.hlsli) instead of the river's own reflection
#endif
// MGSVCS_R3_LOOK 1 = our river look (ADR-0037 amendment 28; human 2026-10-18: "build our own river look ... switchable against Fox's"):
// Fox's surface (its meshes, normal layers, flow, foam, whitewater, fog, blending) lit by our model instead of Fox's: Fresnel
// reflection of the scene through the reflection chain with the rippled normal, a GGX sun highlight on the full normal, the bed
// refracted the way water bends it, absorbed and clouded over the view path by each map's water. Fox's light model flattens the
// normal for its glint and reflects ~10 % of a cubemap, so ripples barely showed in it. Needs MGSVCS_R3_CHAIN.
#ifndef MGSVCS_R3_LOOK
#define MGSVCS_R3_LOOK 0
#endif
#ifndef MGSVCS_R3_COST
#define MGSVCS_R3_COST 0   // cost study (frame emulator only, 0 = nothing changes): each bit compiles one part out - 1 SSR march,
                           // 2 reflection occlusion, 4 the whole reflection chain, 8 fine ripples, 16 the in-water shadow taps,
                           // 64 foam lace + rafts, 128 the soft sun shadow (Fox's one tap), 256 the sky map
#endif
#if MGSVCS_R3_LOOK && !MGSVCS_R3_CHAIN
#error "MGSVCS_R3_LOOK needs MGSVCS_R3_CHAIN"
#endif
// Frame-emulator only (never set by the plugin): water everywhere the river mesh is (the one capture left has no solver data of its
// own) and fine ripples drawn at any distance, so a loaded ripple field shows on the captured water.
#ifndef MGSVCS_R3_FORCE_WATER
#define MGSVCS_R3_FORCE_WATER 0
#endif
#define RIVER_NO_TERRAIN
#define RIVER_NO_MAP
#include "water_common.hlsli"
#include "river_common.hlsli"
#include "river_ripple_common.hlsli"
#include "river_lace.hlsli"
#if MGSVCS_RIVER_V3
#define RAFT_SHADING
#include "river_foamraft.hlsli"   // travelling foam (ADR-0037 amendment 33): t23 rafts, t24 bins, t25 far coverage
#include "river_mud.hlsli"        // river mud (amendment 34): t26 silt stirred up from the bed
#endif
#include "voxel_water.hlsli"   // lighting session (ADR-0039): voxel reflections behind the SSR
#include "water_reflect.hlsli" // the reflection chain shared with the sea (MGSVCS_R3_CHAIN): SSR -> voxel world -> real sky

Texture2D g_fxBase : register(t0);       // inBaseTexture
Texture2D g_fxNormal : register(t1);     // inNormalTexture (wy = normal xy)
TextureCube g_fxCube : register(t2);     // inCubeMap
Texture2D g_fxScene : register(t3);      // inDistortionTexture: Fox's copy of the frame so far
#if MGSVCS_RIVER_MODEL
Texture2D g_fxRipple : register(t4);     // inRippleTexture (screen-space ripples): the model shader has no second material
#else
Texture2D g_fxSecond : register(t4);     // inSecondBaseTexture
Texture2D g_fxMask : register(t5);       // inMaskTexture
Texture2D g_fxRipple : register(t6);     // inRippleTexture (screen-space ripples)
#endif
Texture2D g_fxFog : register(t12);
Texture2D g_fxDepth : register(t13);
Texture2D g_fxShadow : register(t14);
#if MGSVCS_RIVER_V3
Texture2D<float4> g_r3Flow : register(t16);
Texture2D<float4> g_r3Surf : register(t20);
Texture2D<float4> g_r3Rip : register(t21);    // fine ripples, NEAR grid (river_ripple_cs): x height (m), 2 cm texels, round Snake
Texture2D<float4> g_r3RipFar : register(t22); // fine ripples, FAR grid: x height (m), 8 cm texels, round the camera (unbound = none)
Texture2D<float4> g_r3SkyPano : register(t27); // the real sky map (water_skypano_cs.hlsl, fed from this draw's scene copy; unbound = none)
Texture2D<float4> g_r3SkyRows : register(t28); // its mean per elevation row
// The sun pass's shadow filter on the water (b9 = the sun settings; unbound = Fox's one tap, so the port check stays exact).
// ADR-0037 amendment 10, back after the 9 October restore (amendment 17); switch [water] river3_soft_shadow (the plugin binds b9 or not).
#define WSHADOW_TEX g_fxShadow
#include "water_shadow.hlsli"
// ADR-0056 V1 (2026-10-22): the one sun-visibility answer, so the water lies in the same terrain shadow as its banks (Fox's shadow
// map holds no terrain); bound round every river draw by mgsvcs_river.h (sunvis_bind_at, zeros = off). b11: free here (b6 / b7
// river_terrain.hlsli, b8 cRiverSim, b9 the sun copy, b10 the water rays, b12 cMgsvcsWater)
#define SUNVIS_CB b11
#define SUNVIS_TEX t31
#include "sunvis.hlsli"
#endif
#ifndef MGSVCS_R3_SHADOW_DEBUG
#define MGSVCS_R3_SHADOW_DEBUG 0   // 1 = the sun shadow term as grey (emulator shadow runs)
#endif

#if MGSVCS_RIVER_MODEL
// Fox's river-model PS input signature exactly (v0..v9), so it links with the model's own vertex shader
struct RiverIn
{
    float4 color : COLOR0;
    float4 pos : SV_Position;
    float2 uv0 : TEXCOORD0;
    float3 t1 : TEXCOORD1;      // z = view distance
    float4 shadow : TEXCOORD2;  // xyz cascade-0 shadow position
    float4 t3 : TEXCOORD3;
    float3 world : TEXCOORD4;
    float3 tbn0 : TEXCOORD5;
    float3 tbn1 : TEXCOORD6;
    float3 tbn2 : TEXCOORD7;
};
#define R3M_SCALE0 g_mat[3].x       // outNormalUvScale0
#define R3M_SCALE1 g_mat[3].y       // outNormalUvScale1
#define R3M_OIL g_mat[3].w          // outOilIntensity
#define R3M_WEATHER g_mat[4].xyz    // outWeatherColor
#else
struct RiverIn
{
    float4 color : COLOR0;
    float4 pos : SV_Position;
    float2 uv0 : TEXCOORD0;
    float2 uv1 : TEXCOORD5;
    float3 t1 : TEXCOORD1;      // z = view distance
    float4 shadow : TEXCOORD2;  // xyz cascade-0 shadow position
    float4 t3 : TEXCOORD3;
    float3 world : TEXCOORD4;
    float3 tbn0 : TEXCOORD6;
    float3 tbn1 : TEXCOORD7;
    float3 tbn2 : TEXCOORD8;
};
#define R3M_SCALE0 g_mat[6].x
#define R3M_SCALE1 g_mat[6].y
#define R3M_OIL g_mat[5].z
#define R3M_WEATHER g_mat[7].xyz
#endif

// GammaDecodeIshiyama: Fox's cheap sRGB -> linear
float3 FxDecode(float3 c)
{
    return c * 0.015996 + c * c * 0.668276 + c * c * c * 0.317465;
}

// Normal map sample: xy from the w and y channels, z rebuilt (DecodeNormalTexture)
float3 FxNormalSample(float2 uv)
{
    float2 t = g_fxNormal.Sample(g_samplerLinearWrap, uv).wy * 2.0 - 1.0;
    float z = saturate(1.0 - t.x * t.x - t.y * t.y) + 0.0001;
    return float3(t, z * rsqrt(z));
}

float FxPow5(float x)   // (1 - x)^5 the way Fox writes it
{
    float y = 1.0 - x;
    float w = y;
    y = y * y;
    y = y * y;
    return y * w;
}

#if MGSVCS_R3_LOOK
// ---- our river look's constants (physical values; the tunables are r17)
static const float kR3F0 = 0.02;                              // water's reflectance looking straight down (n = 1.33)
static const float kR3Snell = 0.25;                           // the view ray under water turns by ~1/4 of the surface tilt (n = 1.33)
static const float kR3SpecAA = 0.5;                           // GGX roughness added per unit of normal change between pixels
static const float kR3SunMax = 64.0;                          // cap on the highlight's BRDF x pi (no infinities at a = 0)
static const float3 kR3ClearAbsorb = float3(0.45, 0.07, 0.04);   // 1/m where no map is known (Mother Base): clear water, red first
static const float kR3ClearTurbidity = 0.15;                  // 1/m of silt there; scatters Fox's own water colour back
#endif

#if MGSVCS_RIVER_V3
// ---- river v3 helpers
// Screen-space reflection against Fox's depth (the scene copy t3 is the lit frame before the water). The ray steps grow
// quadratically to 80 m; when it passes behind the depth surface the crossing is bisected, and it counts as a hit only if
// the crossing closes up (a real surface: banks, rocks, cliffs, Snake). A large gap left after the bisection means the ray
// went behind a thin object in front, and the march goes on. Returns the reflected colour (decoded like Fox's distortion)
// and a confidence that fades at the screen edges and at the end of the march.
float4 R3Ssr(float3 wp, float3 r, float jitter)
{
    const int kSteps = 24;
    const float maxDist = 80.0;
    float2 texScale = g_renderInfo.xy * g_renderBuffer.zw;   // viewport uv -> texture uv (the buffers can be larger than the view)
    float tPrev = 0.05;
    [loop]
    for (int k = 1; k <= kSteps; ++k)
    {
        float f = (float(k) - jitter) / float(kSteps);
        float t = maxDist * f * f + 0.1;
        float2 uv;
        float rz;
        if (!WProjectToUv(wp + r * t, uv, rz) || any(uv < 0.0) || any(uv > 1.0))
        {
            break;
        }
        float d = g_fxDepth.SampleLevel(g_samplerPointClamp, uv * texScale, 0).x;
        float gap = d > 0.0 ? rz - WViewZFromDepth(d) : -1.0;   // d = 0: sky, nothing to hit
        if (gap > 0.02)
        {
            float a = tPrev, b = t;
            float2 uvh = uv;
            [unroll]
            for (int j = 0; j < 5; ++j)
            {
                float m = 0.5 * (a + b);
                float2 uvm;
                float rzm;
                WProjectToUv(wp + r * m, uvm, rzm);
                float szm = WViewZFromDepth(max(g_fxDepth.SampleLevel(g_samplerPointClamp, uvm * texScale, 0).x, 1e-6));
                if (rzm > szm)
                {
                    b = m;
                    uvh = uvm;
                    gap = rzm - szm;
                }
                else
                {
                    a = m;
                }
            }
            if (gap < max(0.15, b * 0.03) + (b - a) * 2.0)
            {
                float2 e = saturate(min(uvh, 1.0 - uvh) * 10.0);
                float3 c = FxDecode(g_fxScene.SampleLevel(g_samplerLinearClamp, uvh * texScale, 0).rgb);
                return float4(c, e.x * e.y * saturate((1.0 - f) * 4.0));
            }
        }
        tPrev = t;
    }
    return float4(0.0, 0.0, 0.0, 0.0);
}

// Rain rings (ADR-0037 amendment 37; human 2026-10-24: "the ripples from rain should be way smaller and can be seen from further
// away"). The ripple grids made every drop a 5 x 5-cell crater: ~40 cm rings on the 8 cm far grid and none past ~18 m. They are drawn
// here per pixel instead, at any distance. The water is cut into 25 cm cells (two layers half a cell apart); in each 0.5 s period a
// cell holds a drop with probability rate x area x period (per layer: half), at a random spot and moment; its ring runs out at
// 0.26 m/s to ~12 cm in 0.45 s, three crests 1.5 cm apart, fading as it widens. Where a pixel covers more than ~6 mm the crests
// merge into one ring as wide as ~2.5 pixels (thin rings still read far away) until the whole ring is under ~1.5 pixels, where it
// fades out. Returns the tilt of the surface (x slope r21.y).
float2 R3RainRings(float2 xz, float t, float rate, float px)
{
    const float C = 0.25;
    const float P = 0.5;
    const float life = 0.45;
    const float speed = 0.26;
    const float lam = 0.015;
    float far = saturate(0.12 / max(1.5 * px, 1e-5) - 1.0);   // the whole ring under ~1.5 px: gone
    if (far <= 0.0)
    {
        return 0.0;
    }
    float lamE = max(lam, 2.5 * px);              // crest width the pixels can draw
    float crests = lamE > lam * 1.5 ? 0.0 : 1.0;  // 1: three crests, 0: one ring
    float amp = sqrt(sqrt(lam / lamE)) * far;   // a wider ring is drawn a little fainter (it still has to read far away)
    float p = saturate(rate * C * C * P * 0.5);
    float2 tilt = 0.0;
    [loop]
    for (int layer = 0; layer < 2; ++layer)
    {
        float off = layer == 1 ? 0.5 : 0.0;
        float2 q = xz / C + off;
        int2 c0 = int2(floor(q));
        [loop]
        for (int j = -1; j <= 1; ++j)
        {
            [loop]
            for (int i = -1; i <= 1; ++i)
            {
                float2 cf = float2(c0 + int2(i, j));
                float tt = t / P + WHash12(cf * 0.7311 + float(layer) * 17.13);
                float n = floor(tt);
                float age = (tt - n) * P;
                if (age > life || WHash12(cf * 2.173 + n * 1.131 + float(layer) * 7.7) > p)
                {
                    continue;
                }
                float2 hs = float2(WHash12(cf + n * 0.371 + float(layer) * 3.1), WHash12(cf.yx * 1.37 + n * 0.713 + float(layer) * 5.3));
                float2 d = q - (cf + hs);
                float r = length(d) * C;
                float x = (r - (0.005 + speed * age)) / lamE;
                if (abs(x) > 3.0)
                {
                    continue;
                }
                float fade = 1.0 - age / life;
                float env = exp(-x * x * lerp(1.2, 0.35, crests)) * fade * fade;
                float s = lerp(-x * 1.6, cos(6.2832 * x), crests) * env;   // one ring: the slope of a Gaussian bump; three: a wave
                tilt += d / max(length(d), 1e-4) * s;
            }
        }
    }
    return tilt * (r21.y * amp);
}

// The fine surface map (0.25 m texels) through a cubic B-spline (four bilinear fetches): the tilt changes smoothly across texels
// instead of in bilinear facets, so the outline of the water around a rock or a leg is round, not drawn by the grid.
float4 R3SurfSmooth(float2 xz)
{
    float2 p = xz / 0.25 - 0.5;
    float2 i = floor(p);
    float2 f = p - i;
    float2 g = 1.0 - f;
    float2 w0 = g * g * g / 6.0;
    float2 w1 = (3.0 * f * f * f - 6.0 * f * f + 4.0) / 6.0;
    float2 w3 = f * f * f / 6.0;
    float2 w2 = 1.0 - w0 - w1 - w3;
    float2 s0 = w0 + w1;
    float2 s1 = w2 + w3;
    float2 o0 = i - 1.0 + w1 / s0 + 0.5;   // texel centres (+0.5) of the two bilinear taps per axis
    float2 o1 = i + 1.0 + w3 / s1 + 0.5;
    const float inv = 1.0 / 512.0;
    return (g_r3Surf.SampleLevel(g_samplerLinearWrap, float2(o0.x, o0.y) * inv, 0) * s0.x +
            g_r3Surf.SampleLevel(g_samplerLinearWrap, float2(o1.x, o0.y) * inv, 0) * s1.x) * s0.y +
           (g_r3Surf.SampleLevel(g_samplerLinearWrap, float2(o0.x, o1.y) * inv, 0) * s0.x +
            g_r3Surf.SampleLevel(g_samplerLinearWrap, float2(o1.x, o1.y) * inv, 0) * s1.x) * s1.y;
}

// Two-phase flow-mapped normal sample (see GLOSSARY): the pattern is dragged along by the flow for half a period and cross-faded
// with a copy half a period apart, with the cross-fade weights normalised so the ripple strength does not pulse.
float3 R3FlowNormal(float2 base, float scale, float2 uvDelta0, float2 uvDelta1, float w0, float w1, float2 shiftB)
{
    float3 a = FxNormalSample(base + scale * uvDelta0);
    float3 b = FxNormalSample(base + shiftB + scale * uvDelta1);
    float2 xy = (a.xy * w0 + b.xy * w1) * rsqrt(w0 * w0 + w1 * w1);
    float z = saturate(1.0 - dot(xy, xy)) + 0.0001;
    return float3(xy, z * rsqrt(z));
}

// the same with explicit uv gradients (gx, gy of uvDelta): the stretched flow look samples per 3 m cell, and the hardware
// derivatives jump where neighbouring pixels of a quad belong to different cells (thin seams of the wrong mip level)
float3 R3FlowNormalGrad(float2 base, float scale, float2 uvDelta0, float2 uvDelta1, float w0, float w1, float2 shiftB, float2 gx, float2 gy)
{
    float2 ta = g_fxNormal.SampleGrad(g_samplerLinearWrap, base + scale * uvDelta0, scale * gx, scale * gy).wy * 2.0 - 1.0;
    float2 tb = g_fxNormal.SampleGrad(g_samplerLinearWrap, base + shiftB + scale * uvDelta1, scale * gx, scale * gy).wy * 2.0 - 1.0;
    float2 xy = (ta * w0 + tb * w1) * rsqrt(w0 * w0 + w1 * w1);
    float z = saturate(1.0 - dot(xy, xy)) + 0.0001;
    return float3(xy, z * rsqrt(z));
}
#endif

// Both of Fox's river shaders write a second, soft-blend target (outColorSub). The tiled port wrote only the first until
// 2026-10-16 (human: "fix the tiled river second output too"); both kinds write it now.
float4 main(RiverIn i, out float4 oSub : SV_Target1) : SV_Target0
{
    oSub = 0.0;                                          // the soft-blend second target, set with the final colour below
    float2 pixel = i.pos.xy - 0.5;                       // inVPos
    float viewZ = i.t1.z;
    float2 uv0 = i.uv0;
#if !MGSVCS_RIVER_MODEL
    float2 uv1 = i.uv1;
#endif
    float4 off = g_mat[0];                               // scroll offsets: layer 0 xy, layer 1 zw
    float oil = R3M_OIL;

    // ---- normal: two scrolling layers
    float3 n0 = FxNormalSample(off.xy + R3M_SCALE0 * uv0);
    float3 n1 = FxNormalSample(off.zw + R3M_SCALE1 * uv0 * 0.97);
    float3 ln = normalize(n0 + n1);
#if MGSVCS_RIVER_V3
    // derivatives first, outside any branch
    float3 dPdx = ddx(i.world);
    float3 dPdy = ddy(i.world);
    float2 dUdx = ddx(uv0);
    float2 dUdy = ddy(uv0);
    float2 xzw = i.world.xz;
    float fwR = max(fwidth(xzw.x), fwidth(xzw.y));                           // pixel footprint on the water (m)
    float3 eyeW = FoxEye();
    float winFade = saturate((60.0 - max(abs(xzw.x - eyeW.x), abs(xzw.y - eyeW.z))) / 8.0);
    float2 wuv = xzw / (RN * r0.x);                                          // toroidal world uv (128 m)
    float4 solved = g_r3Flow.SampleLevel(g_samplerLinearWrap, wuv, 0);       // xy velocity (m/s), z Bernoulli, w Froude
    float4 surf = R3SurfSmooth(xzw);                                       // xy tilt (scaled), z water fraction, w foam
    float waterFrac = surf.z * winFade;
#if MGSVCS_R3_FORCE_WATER
    waterFrac = 1.0;
#endif
    float flowFollow = saturate(r7.z * waterFrac * 1.5);
    float det = dPdx.x * dPdy.z - dPdy.x * dPdx.z;
    flowFollow *= abs(det) > 1e-9 ? 1.0 : 0.0;
    if (flowFollow > 0.0)
    {
        // the solved velocity in uv units: pattern coordinates move by J^-1 v, J = d world / d uv from the screen derivatives
        float2 ab = float2(solved.x * dPdy.z - dPdy.x * solved.y, dPdx.x * solved.y - dPdx.z * solved.x) / det;
        float2 uvVel = clamp(dUdx * ab.x + dUdy * ab.y, -4.0, 4.0);   // uv units per second (the clamp only guards degenerate derivatives)
        const float period = 2.0;
        float tph = r4.w / period;
        if (r12.y > 0.0)
        {
            // flow look (ADR-0037 amendment 16): each place runs the cycle at its own time (smooth noise over ~16 m), so the
            // ripples do not all fade and jump together every second
            tph += r12.y * WValueNoise(xzw * 0.06 + 17.0);
        }
        float ph0 = frac(tph);
        float ph1 = frac(tph + 0.5);
        float w0 = 1.0 - abs(2.0 * ph0 - 1.0);
        float w1 = 1.0 - w0;
        float2 d0 = uv0 - uvVel * (ph0 * period);
        float2 d1 = uv0 - uvVel * (ph1 * period);
        // a new pattern every cycle (r18.x; human 2026-10-19: "the water is going back and forth at some places, mostly in the
        // reflections"): without it each copy restarts from the same spot, so the pattern repeats exactly every period - still water
        // swaps between the same two patterns, fast water slides and snaps back. Each copy jumps to another offset of the normal
        // map at the moment its weight is 0 (its phase wraps), so the jump is never seen: 5/16 and 3/32 of the map per cycle, a
        // pattern returns after 32 cycles (64 s), and the clock's wrap (4096 s = 2048 cycles) lands on the same step.
        float2 jump0 = 0.0;
        float2 jump1 = 0.0;
        if (r18.x > 0.0)
        {
            const float2 kJump = float2(0.3125, 0.09375);
            jump0 = frac(kJump * fmod(floor(tph), 32.0));
            jump1 = frac(kJump * fmod(floor(tph + 0.5), 32.0));
        }
        float3 flowN;
        if (r12.x > 0.0)
        {
            // flow look: the ripples stretch into streaks along fast water (up to 1 + 1.5 r12.x times longer at 2.5 m/s), round
            // in slow water. Directional flow: 3 m cells, each stretches the pattern about its own centre along its own current
            // (one axis for the whole river would warp the pattern where the river turns), the four nearest cells blended.
            float2 gp = xzw / 3.0 - 0.5;
            float2 gi = floor(gp);
            float2 gf = gp - gi;
            float3 acc = 0.0;
            [unroll]
            for (int cc = 0; cc < 4; ++cc)
            {
                float2 cw = (gi + float2(cc & 1, cc >> 1) + 0.5) * 3.0;
                float2 cv = g_r3Flow.SampleLevel(g_samplerLinearWrap, cw / (RN * r0.x), 0).xy;
                float sp = length(cv);
                float sh = 1.0 - 1.0 / (1.0 + r12.x * 1.5 * saturate((sp - 0.1) / 2.4));   // share of the length removed along the flow
                float2 fdir = cv * rsqrt(max(sp * sp, 1e-8));
                // world xz vector to uv vector (the same map as the velocity above)
                float2 rel = cw - xzw;
                float2 abD = float2(fdir.x * dPdy.z - dPdy.x * fdir.y, dPdx.x * fdir.y - dPdx.z * fdir.x) / det;
                float2 abC = float2(rel.x * dPdy.z - dPdy.x * rel.y, dPdx.x * rel.y - dPdx.z * rel.x) / det;
                float2 uvDir = dUdx * abD.x + dUdy * abD.y;
                uvDir *= rsqrt(max(dot(uvDir, uvDir), 1e-12));
                float2 uvC = uv0 + dUdx * abC.x + dUdy * abC.y;   // uv at the cell centre
                float2 e0 = d0 - uvDir * (dot(d0 - uvC, uvDir) * sh);
                float2 e1 = d1 - uvDir * (dot(d1 - uvC, uvDir) * sh);
                float2 gx = dUdx - uvDir * (dot(dUdx, uvDir) * sh);   // uv gradients stretched like the coordinates
                float2 gy = dUdy - uvDir * (dot(dUdy, uvDir) * sh);
                float3 g0 = R3FlowNormalGrad(float2(0.13, 0.71) + jump0, R3M_SCALE0, e0, e1, w0, w1, float2(0.37, 0.19) + jump1 - jump0, gx, gy);
                float3 g1 = R3FlowNormalGrad(float2(0.43, 0.29) + jump0, R3M_SCALE1 * 0.97, e0, e1, w0, w1, float2(0.23, 0.41) + jump1 - jump0, gx, gy);
                float3 g = normalize(g0 + g1);
                // a stretched bump is that much less steep along the flow (direction in the normal map frame from the tangents)
                float2 un = float2(dot(i.tbn0.xz, fdir), dot(i.tbn1.xz, fdir));
                un *= rsqrt(max(dot(un, un), 1e-12));
                g.xy -= un * (dot(g.xy, un) * sh);
                float wgt = ((cc & 1) ? gf.x : 1.0 - gf.x) * ((cc >> 1) ? gf.y : 1.0 - gf.y);
                acc += normalize(g) * wgt;
            }
            flowN = normalize(acc);
        }
        else
        {
            float3 f0 = R3FlowNormal(float2(0.13, 0.71) + jump0, R3M_SCALE0, d0, d1, w0, w1, float2(0.37, 0.19) + jump1 - jump0);
            float3 f1 = R3FlowNormal(float2(0.43, 0.29) + jump0, R3M_SCALE1 * 0.97, d0, d1, w0, w1, float2(0.23, 0.41) + jump1 - jump0);
            flowN = normalize(f0 + f1);
        }
        ln = normalize(lerp(ln, flowN, flowFollow));
    }
#endif
#if MGSVCS_R3_LOOK
    // our look reflects 30-60 % at river viewing angles instead of Fox's ~5 %, so Fox's small-wave maps show far more: their own
    // strength (r17.z)
    ln = normalize(float3(ln.xy * r17.z, ln.z));
#endif
    float3 Npre = ln.x * i.tbn0 + ln.y * i.tbn1 + ln.z * i.tbn2;   // world normal before the ripple
    float3 N = Npre;
#if MGSVCS_RIVER_V3 && MGSVCS_R3_FLOW_DEBUG
    // debug (emulator): 1 = relief of the flow-following ripples lit from one side, 2 = solved flow direction (r = +x, g = +z)
    return MGSVCS_R3_FLOW_DEBUG == 1 ? float4(saturate(0.5 + 3.0 * dot(Npre.xz, float2(0.7071, 0.7071))).xxx, 1.0)
                                     : float4(saturate(0.5 + 0.5 * solved.xy / max(length(solved.xy), 0.05)), saturate(length(solved.xy) / 3.0), 1.0);
#endif
#if MGSVCS_RIVER_RIPPLE && !MGSVCS_R3_LOOK
    {
        // (our look leaves out Fox's faint screen-space ring: the fine ripple simulation draws the water round the legs)
        float2 sUV = pixel / g_renderInfo.xy;
        float base = g_fxRipple.Sample(g_samplerLinearWrap, sUV).x;
        float right = g_fxRipple.Sample(g_samplerLinearWrap, sUV + float2(g_mat[2].z, 0.0)).x;
        float bottom = g_fxRipple.Sample(g_samplerLinearWrap, sUV + float2(0.0, g_mat[2].w)).x;
        float3 rl = float3(base - right, 0.0, base - bottom);
        rl.y = 2.0 - max(abs(rl.x), abs(rl.z));
        rl = normalize(rl);
        // camera axes the way Fox derives them from the first column of the view matrix
        float3 colX = float3(g_view[0].x, g_view[1].x, g_view[2].x);
        float3 camZ = normalize(float3(colX.z, 0.0, -colX.x));
        float3 camX = float3(-camZ.z, 0.0, camZ.x);
        float2 rn = float2(dot(camX, rl), dot(camZ, rl));
        N.xz += g_mat[2].y * rn;
        N = normalize(N);
    }
#endif
#if MGSVCS_RIVER_V3
    if ((r7.w > 0.0 || r10.y > 0.0 || r10.w > 0.0 || r12.z > 0.0) && waterFrac > 0.0)
    {
        // the Bernoulli dip / bulge beside rocks, the bow at the legs (x r7.w) and the waves (x r10.y) tilt the surface; the tilt map
        // is prepared on the fine grid with both strengths applied
        N.xz -= surf.xy * waterFrac;
        N = normalize(N);
    }
    float2 ripTilt = 0.0;   // fine ripples: tilt drawn (also bends the refraction below) and light of their curvature
    float ripLight = 0.0;
    if (r11.x > 0.0 && waterFrac > 0.0 && !(MGSVCS_R3_COST & 8))
    {
        // fine ripples round the legs, the rings when wading, splash drops, raindrops, bullets, the V of small waves behind a leg in
        // a current, on the ripples' two grids (river_ripple_common.hlsli, amendment 29): NEAR (2 cm) round Snake where it reaches,
        // FAR (8 cm, ~18 m round the camera) elsewhere - not both, they hold the same waves at two resolutions. Each faded where a
        // pixel covers more than ~2 of its cells (they would only sparkle).
        float fwr = max(length(dPdx.xz), length(dPdy.xz));
        float wN = saturate(RipInside(xzw, RipCentreNear(eyeW, g_view[2].xyz), kRipCellNear) / 0.8);
        float detN = saturate(2.0 - fwr / kRipCellNear) * wN;
        float detF = saturate(2.0 - fwr / kRipCellFar) * saturate(RipInside(xzw, eyeW.xz, kRipCellFar) / 2.0) * (1.0 - wN);
        float scaleN = 1.0;
#if MGSVCS_R3_FORCE_WATER
        // emulator: the field loaded into the near grid is laid everywhere, 5 x larger (same slopes): the capture's water is
        // 15-60 m away
        scaleN = 5.0;
        detN = saturate(2.0 - fwr / (kRipCellNear * scaleN));
        detF = 0.0;
#endif
        float2 tilt = 0.0;
        float lapR = 0.0;
        float slopeDbg = 0.0;
        float heightDbg = 0.0;
        [unroll]
        for (int g = 0; g < 2; ++g)
        {
            float det = g == 0 ? detN : detF;
            if (det <= 0.0)
            {
                continue;
            }
            float cell = g == 0 ? kRipCellNear * scaleN : kRipCellFar;
            float2 ruv = xzw / (512.0 * cell);
            const float e = 1.0 / 512.0;
            float hC, hL, hR, hD, hU;
            if (g == 0)
            {
                hC = g_r3Rip.SampleLevel(g_samplerLinearWrap, ruv, 0).x;
                hL = g_r3Rip.SampleLevel(g_samplerLinearWrap, ruv - float2(e, 0.0), 0).x;
                hR = g_r3Rip.SampleLevel(g_samplerLinearWrap, ruv + float2(e, 0.0), 0).x;
                hD = g_r3Rip.SampleLevel(g_samplerLinearWrap, ruv - float2(0.0, e), 0).x;
                hU = g_r3Rip.SampleLevel(g_samplerLinearWrap, ruv + float2(0.0, e), 0).x;
            }
            else
            {
                hC = g_r3RipFar.SampleLevel(g_samplerLinearWrap, ruv, 0).x;
                hL = g_r3RipFar.SampleLevel(g_samplerLinearWrap, ruv - float2(e, 0.0), 0).x;
                hR = g_r3RipFar.SampleLevel(g_samplerLinearWrap, ruv + float2(e, 0.0), 0).x;
                hD = g_r3RipFar.SampleLevel(g_samplerLinearWrap, ruv - float2(0.0, e), 0).x;
                hU = g_r3RipFar.SampleLevel(g_samplerLinearWrap, ruv + float2(0.0, e), 0).x;
            }
            // Rings a few mm high tilt the water by only a few per cent; real ripples are steeper (their finest waves are below
            // the grid), so the tilt is scaled up (r11.x) and then softly capped at ~0.4: rings 1 m out read clearly while the
            // water right at a leg does not fold over.
            float2 t = float2(hR - hL, hU - hD) * (r11.x / (2.0 * cell));
            t *= 0.4 / (0.4 + length(t));
            tilt += t * det;
            lapR += (hL + hR + hD + hU - 4.0 * hC) / (cell * cell) * det;
            slopeDbg = max(slopeDbg, length(float2(hR - hL, hU - hD)) / (2.0 * cell) * 10.0 * det);
            heightDbg = max(heightDbg, abs(hC) * 300.0 * det);
        }
        float detail = saturate(detN + detF) * waterFrac;
        if (detail > 0.0)
        {
            ripTilt = tilt * waterFrac;
            N.xz -= ripTilt;
            N = normalize(N);
            // Seen from above, shallow clear water shows ripples mostly by what they do to the light under them: a crest is a
            // small lens (brighter band), a trough spreads the light (darker band) - the moving rings on the bed. Fox's river
            // reflects little at these angles and bends the view of the bed by only a pixel or two, so without this the rings
            // were there but invisible (emulator, Africa capture: 0.8 % of the pixels changed at 4 x the tilt).
#if !MGSVCS_R3_LOOK
            ripLight = clamp(-lapR * waterFrac * 0.06 * r11.x, -0.45, 0.45);   // (our look shows the rings by reflection and refraction)
#endif
#if MGSVCS_R3_RIP_DEBUG
            // debug: r = ripple slope, g = ripple height (|h| x 300), b = how much of it is drawn here (near grid: full blue)
            return float4(saturate(slopeDbg), saturate(heightDbg), saturate(detN + 0.5 * detF), 1.0);
#endif
        }
    }
    if (r21.x > 0.0 && waterFrac > 0.0)
    {
        // rain rings, per pixel at any distance (amendment 37); they bend the refraction too
        float2 rt = R3RainRings(xzw, r4.w, r21.x, max(length(dPdx.xz), length(dPdy.xz))) * waterFrac;
        ripTilt += rt;
        N.xz -= rt;
        N = normalize(N);
    }
#endif

#if MGSVCS_RIVER_MODEL
    // ---- the model shader has one material: its rows directly
    const float mr = 0.0;
    float transparency = g_mat[1].x;
    float transparencyDepthBlend = g_mat[1].y;
    float reflectionRate = g_mat[1].z;
    float distortionPower = g_mat[1].w;
    float shadowRate = g_mat[2].x;
    float3 weatherColor = R3M_WEATHER;
#else
    // ---- second texture mask: where the second material (oil / whitewater look) replaces the first
    float2 pickUV = uv1 + Npre.xz * 0.04 * g_mat[5].y;
    float2 bUV = uv0 + g_mat[3].w * 4.0 * N.xz;
    float s0 = g_fxSecond.Sample(g_samplerLinearWrap, g_mat[4].xy + g_mat[6].z * bUV).w;
    float s1 = g_fxSecond.Sample(g_samplerLinearWrap, g_mat[4].zw + g_mat[6].w * bUV).w;
    float maskTex = g_fxMask.Sample(g_samplerLinearWrap, pickUV).y;
#if MGSVCS_RIVER_V3
    if (r9.x > 0.5)
    {
        // Fox paints its whitewater at some rocks only (this mask); inside the v3 window it goes where the current really hits
        // something: river v3's impact foam (rocks, logs, Snake's legs), with Fox's own whitewater texture, colour and transparency
        maskTex = lerp(maskTex, smoothstep(0.03, 0.45, surf.w) * r9.z, winFade);
    }
#endif
    float mr = saturate(s0 + s1) * maskTex;
    float inv = 1.0 - mr;
    float transparency = inv * g_mat[1].x + mr * g_mat[3].x;
    float transparencyDepthBlend = inv * g_mat[1].y + mr * g_mat[3].y;
    float reflectionRate = inv * g_mat[1].z + mr * g_mat[3].z;
    float distortionPower = inv * g_mat[1].w + mr * g_mat[3].w;
    float shadowRate = inv * g_mat[2].x + mr * g_mat[5].x;
    float3 weatherColor = R3M_WEATHER;
#endif

    // ---- sun shadow with Fox's distance correction
#if MGSVCS_RIVER_V3
    // filtered like the ground beside it (water_shadow.hlsli: soft / Fox's 4 taps / Fox's one tap when no settings are bound)
#if MGSVCS_R3_COST & 128
    float shadowTerm = WFoxSunShadow(g_fxShadow, i.shadow.xyz, viewZ);
#else
    float shadowTerm = WSunShadowSoft(i.shadow.xyz, viewZ, pixel);
#endif
#if MGSVCS_R3_SHADOW_DEBUG
    return float4(shadowTerm, shadowTerm, shadowTerm, 1.0);
#endif
#else
    float shadowTerm = WFoxSunShadow(g_fxShadow, i.shadow.xyz, viewZ);
#endif
    float correction = saturate(1.0 - shadowRate + (viewZ - 30.0) / 40.0);
    float shadow = correction + shadowTerm * (1.0 - correction);
    // ADR-0056 V1: the terrain's own shadow, after Fox's distance correction (that fades its map's shadows, not the terrain's);
    // the raw term too, so our look's sun glint and the foam's sparks stay out of a hill's shade
#if MGSVCS_RIVER_V3
    const float terrainVis = TerrainSunVis(i.world, length(i.world - FoxEye()));
#else
    const float terrainVis = 1.0;   // the exact port of Fox's shader (port check): no terrain shadow, sunvis.hlsli not included
#endif
    shadow *= terrainVis;
    shadowTerm *= terrainVis;

    // ---- scene depth (two layers) and the transparency depth blend
    float2 suvRaw = (pixel + 0.496094) * g_renderBuffer.zw;
    float2 dRaw = g_fxDepth.SampleLevel(g_samplerPointClamp, suvRaw, 0).xy;
    float2 sceneZ = float2(g_projParam.z / (dRaw.x - g_projParam.w), g_projParam.z / (dRaw.y - g_projParam.w));
    float zBlendFactor = saturate(transparencyDepthBlend * (sceneZ.x - viewZ));

    // ---- distortion: the scene copy, shifted by the normal, folded back into the valid screen area
    float2 shifted = suvRaw + N.xz * distortionPower;
#if MGSVCS_RIVER_V3
    shifted -= ripTilt * 0.035;   // the bed seen through the rings wobbles (Fox's distortion rate alone moves it by a pixel or two)
#endif
    float2 repeatStart = (g_renderInfo.xy / g_renderBuffer.xy) * 0.995;
    if (shifted.x >= repeatStart.x)
    {
        shifted.x = repeatStart.x * (1.0 - frac(shifted.x / repeatStart.x));
    }
    if (shifted.y >= repeatStart.y)
    {
        shifted.y = repeatStart.y * (1.0 - frac(shifted.y / repeatStart.y));
    }
    float3 distortion = FxDecode(g_fxScene.Sample(g_samplerLinearWrap, abs(shifted)).rgb);

    // ---- light, reflection
    float3 L = g_objLocal[0].xyz;
    float3 sunColor = g_exposure.z * g_objLocal[1].xyz;
    float3 E = normalize(i.world - g_eyepos.xyz);        // from the eye to the point
    float EN = saturate(dot(-E, N));
    float fresnel = 0.05 + 0.95 * FxPow5(EN);
    float3 R = E - 2.0 * dot(E, N) * N;
    float3 cube = FxDecode(g_fxCube.Sample(g_samplerLinearWrap, R).rgb);
#if MGSVCS_RIVER_MODEL
    // the model shader: a cubemap intensity above 1.1 takes the picture as it is; else Fox's exposure / sun tint / weather colour,
    // plus the oil fringes on the reflection too
    float cubeIntensity = g_mat[3].z;
    if (cubeIntensity > 1.1)
    {
        cube = cubeIntensity * cube;
    }
    else
    {
        cube *= max(saturate(1.0 / (g_exposure.z * 10000.0)), 0.45);
        float3 sunTint;
        sunTint.x = sunColor.x + (sunColor.z - sunColor.x) * 0.6;
        sunTint.y = sunColor.y + (sunColor.z - sunColor.y) * 0.8;
        sunTint.z = sunColor.z;
        sunTint = saturate(max(sunTint, float3(0.2, 0.2, 0.3)));
        cube = weatherColor * (cube * sunTint);
        float3 frC;
        frC.x = frac(abs(N.x * 31.0 + N.z * 7.0));
        frC.y = frac(abs(N.x * 22.0 + N.z * 19.0));
        frC.z = frac(abs(N.x * 10.0 + N.z * 24.0));
        cube += cube * frC * oil;
    }
#else
    cube *= max(saturate(1.0 / (g_exposure.z * 10000.0)), 0.45);
    float3 sunTint;
    sunTint.x = sunColor.x + (sunColor.z - sunColor.x) * 0.6;
    sunTint.y = sunColor.y + (sunColor.z - sunColor.y) * 0.8;
    sunTint.z = sunColor.z;
    sunTint = saturate(max(sunTint, float3(0.2, 0.2, 0.3)));
    cube = weatherColor * (cube * sunTint);
#endif

    float NL = saturate(dot(N, L));
    float fresnelD = 0.3 + 0.7 * FxPow5(NL);
    float3 diffuse = shadow * (NL * sunColor) * (1.0 - fresnelD);
    float3 Ns = normalize(N * float3(4.0, 1.0, 4.0));    // flattened normal for the sun's glint
    float NLs = saturate(dot(Ns, L));
    float fresnelS = 0.3 + 0.7 * FxPow5(NLs);
    float3 H = normalize(L - E);
    float NH = max(dot(Ns, H), 0.0);
    float3 sunSpec = fresnelS * (shadow * (exp2(log2(NH) * 512.0) * sunColor));
    float3 ambient = g_exposure.z * (g_light[1].xyz + N.y * g_light[0].xyz);

    // ---- base colour: Fox's per-river texture (shifted by the normal) mixed with the second material
    float2 uvB = uv0 + N.xz * (distortionPower * 4.0);
    float4 baseTex = g_fxBase.Sample(g_samplerLinearWrap, uvB);
#if MGSVCS_RIVER_MODEL
    float3 waterColor = FxDecode(baseTex.rgb);
#else
    float3 sec0 = g_fxSecond.Sample(g_samplerLinearWrap, g_mat[4].xy + g_mat[6].z * uvB).rgb;
    float4 sec1 = g_fxSecond.Sample(g_samplerLinearWrap, g_mat[4].zw + g_mat[6].w * uvB);
    float3 second = (1.0 - sec1.a) * sec0 + sec1.a * sec1.rgb;
    float3 waterColor = mr * FxDecode(second) + inv * FxDecode(baseTex.rgb);
#endif
    float4 tinted = i.color * float4(waterColor, baseTex.a);

    // ---- compose
    float T = 1.0 - zBlendFactor * (1.0 - transparency);
    float shadowFactor = saturate(1.0 - fresnel + shadow);
    float3 lit = (ambient + shadowFactor * diffuse) * tinted.rgb;
#if MGSVCS_RIVER_V3
    if (r14.w > 0.0)
    {
        // region look (amendment 22): the river bed is seen through a column of water as long as the view ray's path to it. Fox's
        // river shows the bed as it is, whatever the depth; real water absorbs (red first in clear mountain water, blue first in
        // silty, tannic water) and its silt scatters light back. Afghanistan clear and cold, Africa silty and warm (r14 / r15 per
        // region, chosen by the plugin from the terrain map). Path in metres, capped at 15 m, scaled by the strength.
        float path = clamp(sceneZ.x - viewZ, 0.0, 15.0) * r14.w;
        float3 tr = exp(-(r14.xyz + r15.w) * path);
        float3 inLight = ambient + shadowFactor * diffuse;   // the light in the water: sky and sun as the surface gets them
        distortion = distortion * tr + r15.xyz * inLight * (1.0 - exp(-r15.w * path));
    }
#endif
    float3 baseLight = lerp(lit, distortion, T);
#if MGSVCS_RIVER_V3
    baseLight *= 1.0 + ripLight * shadow;   // the rings' light bands on the bed need the sun (Fox's shadow term)
#endif
    float3 specular = reflectionRate * (shadowFactor * (fresnel * cube)) + sunSpec;
    // colour fringes ("oil")
    float3 fr;
    fr.x = frac(abs(N.x * 31.0 + N.z * 7.0));
    fr.y = frac(abs(N.x * 22.0 + N.z * 19.0));
    fr.z = frac(abs(N.x * 10.0 + N.z * 24.0));
    baseLight += baseLight * fr * oil * 0.2;
    specular += specular * fr * oil;
    float3 col = baseLight + specular;
#if MGSVCS_RIVER_V3
#if MGSVCS_R3_SSR_DEBUG
    float3 ssrDbg = float3(0.0, 0.0, saturate(reflectionRate));
#endif
    float3 Ng = normalize(i.tbn2);
#if MGSVCS_R3_CHAIN
    float3 chainDbg = 0.0;
#endif
#if MGSVCS_R3_LOOK
    {
        // ---- our river look (ADR-0037 amendment 28). The same quantities as Fox (its sun, sky light, shadow, frame copy, fog, all
        // after its tone curve), lit the way water is: what is below the surface seen through (1 - F), the surroundings mirrored with
        // F, and the sun's highlight, all on the rippled normal so every ring and small wave shows in the reflection and the glint.
        float3 V = -E;
        float NV = max(dot(N, V), 1e-3);
        float F = kR3F0 + (1.0 - kR3F0) * FxPow5(NV);

        // the water below: the bed in Fox's frame copy, displaced as water refracts it (the view ray turns by kR3Snell x the tilt,
        // so the bed shifts by that x its depth below the surface, at most 2 m deep), unless that lands on something in front of
        // the water; then absorbed and clouded over the view path through the water
        float path = clamp(sceneZ.x - viewZ, 0.0, 15.0);
        float2 texScale = g_renderInfo.xy * g_renderBuffer.zw;   // viewport uv -> texture uv
        float3 bed = g_eyepos.xyz + (i.world - g_eyepos.xyz) * (sceneZ.x / max(viewZ, 1e-3));
        float2 tiltW = N.xz - Ng.xz;
        float3 bedR = bed - float3(tiltW.x, 0.0, tiltW.y) * (kR3Snell * min(path, 2.0));
        float2 uvR;
        float rzR;
        float2 uvT = suvRaw;
        if (WProjectToUv(bedR, uvR, rzR) && all(uvR > 0.0) && all(uvR < 0.999))
        {
            float dR = g_fxDepth.SampleLevel(g_samplerPointClamp, uvR * texScale, 0).x;
            if (dR > 0.0 && WViewZFromDepth(dR) > viewZ)
            {
                uvT = uvR * texScale;
            }
        }
        float3 refr = FxDecode(g_fxScene.SampleLevel(g_samplerLinearClamp, uvT, 0).rgb);
        float3 sigA;
        float sigS;
        float3 scatC;
        if (r14.w > 0.0)
        {
            sigA = r14.xyz * r14.w;   // this map's water (the region look's numbers, chosen by the plugin)
            sigS = r15.w * r14.w;
            scatC = r15.xyz;
        }
        else
        {
            sigA = kR3ClearAbsorb;
            sigS = kR3ClearTurbidity;
            scatC = tinted.rgb;       // Fox's own colour for this water
        }
        // the light in the water: sky, and the sun through the surface, shadowed along the view path and not only at the surface.
        // A body's shadow is a volume between the surface and the bed: taken at the surface alone it drew a sharp copy of the
        // shadow on top of the bed's own (seen through the water, shifted along the sun) - a double shadow (human 2026-10-24).
        // Four taps of Fox's map from the surface to the bed, with Fox's distance correction and the terrain's shadow as at the
        // surface (amendment 37).
        float shVol = 0.0;
        [loop]
        for (int k = 0; k < ((MGSVCS_R3_COST & 16) ? 0 : 4); ++k)
        {
            shVol += WFoxSunShadow(g_fxShadow, WShadowPosOfWorld(lerp(i.world, bedR, (float(k) + 0.5) * 0.25)), viewZ);
        }
        float shIn = (correction + 0.25 * shVol * (1.0 - correction)) * terrainVis;
        float3 inLight = ambient + shIn * saturate(L.y) * sunColor;
        // the mud stirred up from the bed (amendment 34) scatters too, in its own colour: it clouds the bed under the reflection
        float sigM = r19.w > 0.0 ? r19.w * R3MudAt(xzw, eyeW.xz, r4.w) * winFade : 0.0;
        float3 below = refr * exp(-(sigA + sigS + sigM) * path) +
            (scatC * sigS + r19.xyz * sigM) / max(sigS + sigM, 1e-4) * inLight * (1.0 - exp(-(sigS + sigM) * path));

        // the surroundings: the reflection chain (screen space -> voxel world -> real sky over Fox's sky picture, blocked rays mirror
        // the underside), with the rippled normal (r17.y of it) so the rings break up the mirrored banks and sky
        float3 Nr = normalize(lerp(Ng, N, r17.y));
        float3 Rr = E - 2.0 * dot(E, Nr) * Nr;
        Rr = normalize(float3(Rr.x, max(Rr.y, 0.02), Rr.z));   // a ripple facing away must not mirror the water itself
        WRtWaterWrite(pixel, i.world, Rr, E);   // this water surface for the next ray pass (amendment 35; only with water rays on)
        float seen;
#if MGSVCS_R3_COST & 256
        float3 skyPic = cube;
        seen = 0.0;
#else
        float3 skyPic = WSkyPanoOver(g_r3SkyPano, g_r3SkyRows, Rr, cube, W_REFL_DISPLAY, 0.0, seen);
#endif
        WReflIn ri;
        ri.wp = i.world;
        ri.R = Rr;
        ri.space = W_REFL_DISPLAY;
        ri.tm = 0.0;
        // Where the water mirrors almost nothing (looking down at it: Fresnel under ~2.5 % on the smooth surface, so the choice does
        // not flicker with the ripples) the reflection is the sky: the screen march and the blocked-ray test, almost half the
        // river's cost, are skipped; the march's answer fades in up to 4 % (no edge). Human 2026-10-24: "the river surface costs
        // ~8 ms, can we optimize it?" (amendment 39)
        float Fg = kR3F0 + (1.0 - kR3F0) * FxPow5(saturate(dot(V, Ng)));
        ri.ssrOn = viewZ < 150.0 && Fg > 0.025 && r21.z < 0.5 && !(MGSVCS_R3_COST & 1);   // r21.z: the in-game cost test
        ri.ssrScale = smoothstep(0.025, 0.04, Fg);
        ri.texScale = texScale;
        ri.jitter = 0.5 + 0.35 * (WIgn(pixel) - 0.5);
        ri.ssrSteps = 24;
        ri.ssrMax = 80.0;
        ri.ssrBlur = 0.0;
        ri.rtOn = true;               // the water's own rays where they have answered (amendment 35; cRtWater says)
        // The voxel world (the blurry answer behind the screen's) was 45 % of the river's cost (in-game cost test 2026-10-25: 2.4-2.7
        // of 5.9 ms): every ray marched up to 40 small steps through empty air. Now only where the water mirrors more than ~4 % (faded
        // in up to 5 %), at most 24 steps out to 40 m, in a wider cone (longer strides; it is the blurry fallback) - amendment 40.
        ri.voxCone = 0.10;
        ri.voxMax = 40.0;
        ri.voxSteps = Fg > 0.035 ? 24 : 0;
        ri.voxScale = smoothstep(0.035, 0.05, Fg);
        ri.sky = skyPic;
        ri.skyShare = 1.0;            // nothing of Fox's reflection is kept here: the sky answers in full
        ri.skySeen = seen;
        ri.occlusion = r16.z > 0.5 && Fg > 0.025 && !(MGSVCS_R3_COST & 2);
        ri.occP = i.world;
        ri.occR = normalize(lerp(normalize(float3(E.x, abs(E.y), E.z)), Rr, 0.25));
        ri.L = L;
        ri.blocked = ambient * 0.3;
        float4 links;
        float skyVis;
#if MGSVCS_R3_COST & 4
        float4 rc = 0.0;
        links = 0.0;
        skyVis = 1.0;
#else
        float4 rc = WaterReflect(g_fxDepth, g_fxScene, g_fxShadow, ri, links, skyVis);
#endif
        float3 refl = rc.rgb + (1.0 - rc.a) * skyPic;
        chainDbg = WReflLinksColour(links);

        // the sun: GGX (Trowbridge-Reitz, height-correlated Smith) on the full normal, roughness widened where the normal changes
        // faster than the pixels (specular anti-aliasing): sharp sparkles on near ripples, a soft glitter path in the distance
        float3 dNx = ddx(N);
        float3 dNy = ddy(N);
        float a2 = r17.x * r17.x + min(kR3SpecAA * (dot(dNx, dNx) + dot(dNy, dNy)), 0.25);
        float3 H = normalize(L + V);
        float NH = saturate(dot(N, H));
        float NLs = saturate(dot(N, L));
        float VH = saturate(dot(V, H));
        float dd = NH * NH * (a2 - 1.0) + 1.0;
        float D = a2 / (3.14159265 * dd * dd);
        float vis = 0.5 / (NLs * sqrt(NV * NV * (1.0 - a2) + a2) + NV * sqrt(NLs * NLs * (1.0 - a2) + a2) + 1e-5);
        float Fs = kR3F0 + (1.0 - kR3F0) * FxPow5(VH);
        // Fox's sun colour is irradiance / pi (its diffuse is albedo x colour x N.L), hence the pi.
        // The glint is the sun seen IN the reflection, so it shows only where the reflection reaches the sky: not where the
        // mirrored ray runs into a mountain, a cliff or a bank (screen space or voxel world: links.x + links.y), nor where the sun's
        // shadow map says the ray is blocked (skyVis); and it takes the real sun shadow at the water (shadowTerm), not Fox's
        // "shadow" blended with its distance / material correction (Fox forces that to lit beyond ~70 m). Human 2026-10-18:
        // "sometimes there's a mountain between the sun and the water, but it still reflects the sun".
        float sunVis = saturate(1.0 - links.x - links.y) * skyVis * shadowTerm;
        float3 sun = min(3.14159265 * D * vis * Fs * NLs, kR3SunMax) * sunVis * sunColor;

        float3 ours = below * (1.0 - F) + refl * F + sun;
        if (r17.w > 0.5)
        {
            // debug view: 1 Fresnel, 2 reflection, 3 the water below, 4 sun highlight
            float3 dbg = r17.w < 1.5 ? F.xxx : (r17.w < 2.5 ? refl : (r17.w < 3.5 ? below : sun));
            oSub = 0.0;
            return float4(WFoxGammaEncode(saturate(dbg)), 1.0);
        }
        col = lerp(ours, col, saturate(mr * 1.5));   // Fox's whitewater (its second material) keeps Fox's look
    }
#else
    if (r9.w > 0.0 && viewZ < 150.0 && Ng.y > 0.85)
    {
        // Water mirrors its surroundings by Fresnel's law (F0 = 0.02: 2 % looking straight down, 30-60 % at the low angles a
        // river is seen at). Fox's river reflects only (reflection rate ~0.1) x that, so the banks never showed in it. Added
        // here: what Fox's reflection lacks, from the lit scene (screen-space) where the ray finds something, else from Fox's
        // sky picture (r9.y of it); foam (Fox's whitewater) mirrors nothing. Smoothed normal: a reflection is a band blurred by the ripples, not the ripples' noise.
        float3 Nr = normalize(lerp(N, Ng, 0.5));
        float Fp = 0.02 + 0.98 * FxPow5(saturate(dot(-E, Nr)));
        float wRef = saturate(Fp - reflectionRate * fresnel) * saturate(1.0 - mr * 2.5) * r9.w * saturate((150.0 - viewZ) / 50.0) * saturate((Ng.y - 0.85) * 10.0);
        float3 Rr = E - 2.0 * dot(E, Nr) * Nr;
#if MGSVCS_R3_CHAIN
        WRtWaterWrite(pixel, i.world, normalize(float3(Rr.x, max(Rr.y, 0.02), Rr.z)), E);   // for the next ray pass (amendment 35)
        if (wRef > 0.01)
        {
            // The reflection chain shared with the sea (water_reflect.hlsli; water review item R, ADR-0037 amendment 24): the same
            // march (with the sea's "behind something solid" case), the voxel world behind it, then the REAL sky (the sky map, fed
            // from this draw's own scene copy) over Fox's sky picture, and rays the sun's shadow map says are blocked (a cliff
            // overhang, a bridge, a tree above the water) mirror the shaded underside instead of the sky. Fox's picture keeps its
            // share (r9.y); the real sky takes r16.y where the map has seen it.
            float seen;
            // r16.z = -1: rays only (ADR-0071 am. 4): no sky map is bound, the sky is Fox's look's own (its shadow factor on the
            // picture), no blocked-ray guess
            float3 skyPic = WSkyPanoOver(g_r3SkyPano, g_r3SkyRows, Rr, r16.z < -0.5 ? shadowFactor * cube : cube, W_REFL_DISPLAY, 0.0, seen);
            WReflIn ri;
            ri.wp = i.world;
            ri.R = Rr;
            ri.space = W_REFL_DISPLAY;
            ri.tm = 0.0;
            ri.ssrOn = true;
            ri.texScale = g_renderInfo.xy * g_renderBuffer.zw;   // viewport uv -> texture uv
            ri.jitter = 0.5 + 0.35 * (WIgn(pixel) - 0.5);
            ri.ssrSteps = 24;
            ri.ssrMax = 80.0;
            ri.ssrBlur = 0.0;
            ri.ssrScale = 1.0;
            ri.rtOn = true;   // the water's own rays (amendment 35)
            ri.voxCone = 0.05;
            ri.voxMax = 60.0;
            ri.voxSteps = 40;
            ri.voxScale = 1.0;
            ri.sky = skyPic;
            ri.skyShare = lerp(r9.y, r16.y, seen);
            ri.skySeen = seen;
            ri.occlusion = r16.z > 0.5 && !(MGSVCS_R3_COST & 2);
            ri.occP = i.world;
            ri.occR = normalize(lerp(normalize(float3(E.x, abs(E.y), E.z)), Rr, 0.25));   // mostly the flat mirror ray: steady
            ri.L = L;
            ri.blocked = ambient * 0.3;   // the underside of what blocks the ray: lit by the sky only
            float4 links;
            float skyVis;
            float4 rc = WaterReflect(g_fxDepth, g_fxScene, g_fxShadow, ri, links, skyVis);
            col = col * (1.0 - wRef * rc.a) + wRef * rc.rgb + sunSpec * wRef * rc.a;   // the sun's glint stays whole
            chainDbg = WReflLinksColour(links);
#if MGSVCS_R3_SSR_DEBUG
            ssrDbg.xy = float2(links.x, wRef);
#endif
        }
#else
        if (wRef > 0.01)
        {
            float4 ssr = R3Ssr(i.world, Rr, 0.5 + 0.35 * (WIgn(pixel) - 0.5));
            // voxel world behind the SSR (lighting session, ADR-0039): banks and bridges off screen. The river works after
            // the tone curve, the voxel light is HDR: a soft shoulder brings it close (0 when the voxel lighting is off).
            float4 vr = ssr.a < 0.99 ? VxWaterReflect(i.world, Rr, g_eyepos.xyz, 0.05, 60.0) : float4(0.0, 0.0, 0.0, 0.0);
            float3 behind = (1.0 - exp(-vr.rgb)) + (1.0 - vr.a) * shadowFactor * cube;
            float w = wRef * (ssr.a + (1.0 - ssr.a) * (vr.a + (1.0 - vr.a) * r9.y));
            float3 refl = lerp(behind, ssr.rgb, ssr.a);
            col = lerp(col, refl, w) + sunSpec * w;   // the sun's glint stays whole
#if MGSVCS_R3_SSR_DEBUG
            ssrDbg.xy = float2(ssr.a, wRef);
#endif
        }
#endif
    }
#endif
#if MGSVCS_R3_CHAIN
    if (r16.x > 0.5)
    {
        // debug view: which link of the reflection chain answered (red screen space, green voxel world, blue real sky, grey Fox's
        // sky picture or a blocked ray; black: no added reflection here, or the chain is off)
        oSub = 0.0;
        return float4(WFoxGammaEncode(chainDbg), 1.0);
    }
#endif
#endif

    // ---- fog, gamma, soft depth blend
    float4 fog = WFoxFog(g_fxFog, pixel, viewZ);
    float blendMask = g_objLocal[3].y < 0.0 ? 1.0 : 0.0;
    float fogAlpha = 1.0 - (1.0 - fog.a) * blendMask;
    float3 fogged = fog.rgb + fog.a * col;
    fogged += blendMask * (col - fogged);
    float alpha = fogAlpha * tinted.a;
    fogged = WFoxGammaEncode(fogged);

    float db = g_objLocal[2].x;
    float zb0 = saturate(db * (sceneZ.x - viewZ));
    float b0 = 1.0 - pow(1.0 - zb0, 3.0);
    float a0 = b0 * alpha;
    // the soft-blend second target: blended against the second depth layer (x 1.05, never behind the first)
    float zb1 = saturate(db * (min(sceneZ.y * 1.05, sceneZ.x) - viewZ));
    float b1 = 1.0 - pow(1.0 - zb1, 3.0);
    oSub = float4(fogged * (b1 * alpha), b1 * alpha);
    float4 outC = float4(fogged * a0, a0);
#if MGSVCS_RIVER_V3
    float edgeC = saturate(max(sceneZ.x - viewZ, 0.0) * 25.0);   // foam fades in the last few cm before what stands in the water
#if !MGSVCS_R3_LOOK
    if (r19.w > 0.0 && winFade > 0.0)
    {
        // the mud stirred up from the bed (amendment 34) in Fox's look: what the water lets through fades into the mud's colour along
        // the view path (our look does this in its light under the surface)
        float mudPath = clamp(sceneZ.x - viewZ, 0.0, 15.0);
        float mA = (1.0 - exp(-r19.w * R3MudAt(xzw, eyeW.xz, r4.w) * mudPath)) * (1.0 - fresnel) * winFade * edgeC;
        if (mA > 0.003)
        {
            float3 mudCol = r19.xyz * (ambient + shadow * saturate(L.y) * sunColor);
            float3 mudEnc = WFoxGammaEncode(saturate(fog.rgb + fog.a * mudCol));
            outC = float4(mudEnc * mA + outC.rgb * (1.0 - mA), mA + outC.a * (1.0 - mA));
        }
    }
#endif
    if (r6.w > 0.0 && (r9.x < 0.5 || MGSVCS_RIVER_MODEL) && !(MGSVCS_R3_COST & 64))   // the model shader has no whitewater material: always the drawn foam
    {
        // fallback when Fox's whitewater is not used: foam lace and streaks over the water, lit like the water; foam sits right at the contact line, so only a few cm of fade
        float Fa = surf.w * winFade;
        float fw = max(fwidth(xzw.x), fwidth(xzw.y));
        float foamMask = 0.0;
        if (Fa > 0.02)
        {
            float lace = 0.5 + (OvFlowLace(xzw, solved.xy, r4.w, fw) - 0.5) * 2.0;
            foamMask = OvFoamMask(Fa, lace);
        }
        float streak = 0.0;
        if (r7.y > 0.0)
        {
            streak = OvStreaks(xzw, solved.xy, r4.w, fw) * r7.y * waterFrac;
        }
        float edge = saturate(max(sceneZ.x - viewZ, 0.0) * 25.0);
        float fa = saturate(foamMask * r6.w + streak * 0.35) * edge;
        if (fa > 0.004)
        {
            float3 Nf = normalize(i.tbn2);
            float3 foamCol = (ambient + shadow * saturate(dot(Nf, L)) * sunColor) * 0.85;
            float3 foamEnc = WFoxGammaEncode(saturate(fog.rgb + fog.a * foamCol));
            outC = float4(foamEnc * fa + outC.rgb * (1.0 - fa), fa + outC.a * (1.0 - fa));
        }
    }
    if (r18.y > 0.0 && winFade > 0.0 && !(MGSVCS_R3_COST & 64))
    {
        // the travelling foam (ADR-0037 amendment 33): bubble rafts carried by the current, over the water and the churn at the rocks;
        // lit like the lace (Fox's sun x its shadow, sky light), wrapped (foam scatters light through itself), the bubbles' pinpoints of
        // sun only where the real sun shadow is lit
        float3 Hs = normalize(L - E);
        float farLace = max(abs(xzw.x - eyeW.x), abs(xzw.y - eyeW.z)) > 17.0 ? OvFlowLace(xzw, solved.xy, r4.w, fwR) : 0.5;
        RaftFoam rf = RaftFoamAt(xzw, fwR, eyeW.xz, Hs, r18.z, farLace);
        float ra = rf.a * edgeC * winFade;
        if (ra > 0.003)
        {
            float wrapNL = saturate((dot(rf.n, L) + 0.3) / 1.3);
            float3 rc = rf.albedo * (ambient + shadow * wrapNL * sunColor) * 0.85 + rf.spark * shadowTerm * sunColor;
            float3 enc = WFoxGammaEncode(saturate(fog.rgb + fog.a * rc));
            outC = float4(enc * ra + outC.rgb * (1.0 - ra), ra + outC.a * (1.0 - ra));
        }
    }
#endif
#if MGSVCS_R3_SSR_DEBUG
    return float4(ssrDbg, 1.0);   // r: screen-space reflection found something, g: weight of the added reflection, b: Fox's reflection rate
#endif
    return outC;
}
