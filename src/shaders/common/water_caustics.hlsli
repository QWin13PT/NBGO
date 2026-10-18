#ifndef MGSVCS_WATER_CAUSTICS_HLSLI
#define MGSVCS_WATER_CAUSTICS_HLSLI

// GAME_BUILD: 1.0.15.4
// Caustics on everything near water, in the lighting combine (our b94d copy, GI variant), so they land on
// real geometry before Fox draws the water (the water then refracts / reflects a scene that has them).
// Physical model, no texture tricks:
//   under water: sun light is refracted at the wavy surface; the light reaching a point P on the bed comes
//     through the surface point Q where the refracted sun ray through P enters. Neighbouring rays converge
//     or spread with the surface curvature at Q: irradiance x 1 / |det(I + d k H)| (H = Hessian of the
//     surface height, d = water depth above P, k = 1 - 1/1.33 for near-vertical rays). Applied to Fox's
//     own sun-only light at P (contact-shadow redirect), so shadows, N.L and albedo are Fox's.
//   above water: the sun mirrored by the surface. Going back along the mirrored ray from P finds the water
//     point W that sends sun light to P; it arrives with Fresnel reflectance F(sun angle) x the focusing of
//     the reflected ray map, 1 / |det(I - 2 t H)| (t = height of P above W), x max(0, N . incoming), and
//     only if W itself is in sunlight (Fox's shadow map). This is the light play under bridges, on rocks
//     and ship hulls. It stays close to the water (CaReflected): past the focal distance of the waves the rays
//     cross and the net washes out, so it loses its contrast with height and the term is gone a few metres up
//     (human 2026-10-09: "too strong, not well formed, reaching much higher than it should"; then, at 0.3 x that
//     and capped: "caustics do not work now").
//   The bright net itself (rivers, CaWaveNet): a NARROW band of gentle waves in seven directions. Broadband noise
//     has focal lines at every distance at once and only speckles; a narrow band forms the cells of bright lines
//     real caustics show (a band of 0.7-1.4 x, on bent coordinates: a perfectly narrow band reads as a regular fishnet).
//     Its curvature is set from where the net should form: in the first ~0.3 m of water on a bed, from ~0.4 m up on
//     walls for the reflected net (0.6 m waves: the long, low undulations make the light play on walls; the 5-20 cm
//     ripples focus within centimetres). Past that the map is held just short of focus (sSat (1 - e^(-s / sSat)))
//     and the contrast fades instead, so it stays a net.
// Needs (bound by the plugin around the combine draw):
//   t17 water surface map (water_surface_cs: x wave height, y rest height or -1e9, zw river flow, z=1e6 ocean),
//       toroidal 64 m / 512 cells: the broad waves + interaction field. The ripples that actually make bright
//       caustics (5-20 cm, a few mm high: curvature ~10 /m, focal length ~ water depth) are finer than its cells,
//       so they are evaluated here: two flow-carried ripple octaves on rivers, the finest FFT cascades on the ocean
//   t20 our FFT slopes (3 cascades, ocean)
//   t18 Fox G-buffer normal (sun pass t0, Fox view space), t19 Fox shadow map, s12 its comparison sampler
//   b13 copy of Fox's sun cPSLight ([0] direction (view space), [1] colour, [8] shadow fade)
//   b11 our water constants (g_cw13 = caustics flags / strengths), g_scene = Fox cPSScene (b2)

Texture2D<float4> g_waterSurf : register(t17);
Texture2DArray<float4> g_caFftSlope : register(t20);
Texture2D g_gbufNormal : register(t18);
Texture2D g_foxShadowMap : register(t19);
SamplerComparisonState g_shadowCmp : register(s12);

// copy of Fox's ocean tile cVSObject (m_world row 1 w = sea level), bound when the sea was drawn recently
cbuffer cSeaObject : register(b5)
{
    float4 g_seaObj[8];
};

cbuffer cSunLightCopy : register(b13)
{
    float4 g_sunLight[9];
};

cbuffer cMgsvcsWaterC : register(b11)
{
    float4 g_cw[14];   // same layout as water_river_tess.hlsli: [0].y time, [13] caustics
};

// River v3 sync (ADR-0031 amendment 7, human 2026-10-12: "caustics do not look good, the movement or the reflection"). g_cw[13].x
// carries bit flags on top of "on" (1): 2 = the net moves like the visible ripples (river v3's solved flow in the surface map, the
// same 2 s two-phase cycle), 4 = the river's waves, wakes and 4 cm ripples focus the light too, 8 = the reflected light follows our
// lighting (the sun pass's shadow filter and settings at b9, the atmosphere's sun colour and diffuse-sky fade), 16 = keep the old
// 3 x boost of the reflected net. All 0 = the caustics as before.
uint CaFlags()
{
    return (uint)(g_cw[13].x + 0.5);
}

// the sun pass's settings (sun_settings_cb, bound at b9 by the plugin; unbound = zeros = "no settings")
cbuffer cMgsvcsSunC : register(b9)
{
    float4 g_sunP0;   // x shadow mode (0 Fox, 1 soft), y softness, z max penumbra (m), w edge contrast
    float4 g_sunP1;   // x blocker taps (0 = not bound), y filter taps, z bias (m), w debug view
    float4 g_sunP2;   // BRDF, unused here
    float4 g_sunP3;   // atmosphere: x shadow fade (diffuse sky), y sun colour through the model's air, z haze (1 = clear)
};
Texture2D<float4> g_caAtmoTrans : register(t24);   // the atmosphere's transmittance (atmo_sky_cs.hlsl), for the sun colour
Texture2D<float4> g_caRip : register(t25);         // river v3 fine ripples, far grid (river_ripple_cs): x height (m), 8 cm texels, 40.96 m toroidal

// Fox's 4-tap dithered filter, as sun_light_ps.hlsl FoxShadow (sun_shadow_soft.hlsli needs it under this name)
#define g_ShadowTexture g_foxShadowMap
#define g_samplerShadowCmp g_shadowCmp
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
#include "atmo_sky.hlsli"

#define CA_SURF_SIZE 64.0
#define CA_SURF_CELL (CA_SURF_SIZE / 512.0)

// The combine's cPSScene rows 8..10 are the INVERSE view (camera -> world, w column = eye: VERIFIED
// 2026-10-06 on the river capture); forward passes hold the view. Decided per draw, as water_common.hlsli.
bool CaViewIsInverse()
{
    return all(abs(float3(g_scene[8].w, g_scene[9].w, g_scene[10].w) - g_scene[20].xyz) < 0.05);
}

float3 CaViewToWorldDir(float3 v)
{
    if (CaViewIsInverse())
    {
        return float3(dot(g_scene[8].xyz, v), dot(g_scene[9].xyz, v), dot(g_scene[10].xyz, v));
    }
    return g_scene[8].xyz * v.x + g_scene[9].xyz * v.y + g_scene[10].xyz * v.z;
}

float3 CaEye()
{
    return g_scene[20].xyz;
}

float3 CaWorldToView(float3 p)
{
    if (CaViewIsInverse())
    {
        float3 d = p - CaEye();
        return g_scene[8].xyz * d.x + g_scene[9].xyz * d.y + g_scene[10].xyz * d.z;   // R^T (p - eye)
    }
    float4 q = float4(p, 1.0);
    return float3(dot(g_scene[8], q), dot(g_scene[9], q), dot(g_scene[10], q));
}

// World position from screen uv and view depth: Fox's projection has no offsets (x scale [4].x, y scale
// [5].y, w = view z), and view = R world + t.
float3 CaWorldPos(float2 uv, float viewZ)
{
    float2 ndc = float2(uv.x * 2.0 - 1.0, 1.0 - uv.y * 2.0);
    float3 v = float3(ndc.x * viewZ / g_scene[4].x, ndc.y * viewZ / g_scene[5].y, viewZ);
    return CaEye() + CaViewToWorldDir(v);
}

// Fox's G-buffer normal (DecodeViewSpaceNormal), in Fox's view space (the space of m_view).
float3 CaWorldNormal(int2 px)
{
    float3 enc = g_gbufNormal.Load(int3(px, 0)).xyz;
    float2 xy = enc.xy * 2.0 - 1.0;
    float z = enc.z * enc.z * 2.0 - 1.0;
    float k = 1.0 - z * z;
    xy *= k * rsqrt(max(dot(xy, xy) * k, 1e-12));
    return normalize(CaViewToWorldDir(float3(xy, z)));
}

float4 CaSurf(float2 xz)
{
    return g_waterSurf.SampleLevel(g_samplerLinear_Wrap, xz / CA_SURF_SIZE, 0);
}

// ---- fine ripples (rivers): smooth gradient noise, carried by the flow (two staggered phases, as the 3D river)
// Lattice gradient from an integer hash (PCG3D, Jarzynski & Olano 2020): exact at any coordinate. The float
// "hash without sine" breaks into stripes once inputs reach ~1e4, which 9 cm ripples at world coordinates
// ~1500 m do (seen in the emulator 2026-10-06 as straight streaks instead of a caustic network).
float3 CaHash33(float3 p)
{
    uint3 v = asuint(int3(p)) * 1664525u + 1013904223u;
    v.x += v.y * v.z;
    v.y += v.z * v.x;
    v.z += v.x * v.y;
    v ^= v >> 16u;
    v.x += v.y * v.z;
    v.y += v.z * v.x;
    v.z += v.x * v.y;
    return float3(v) * (2.0 / 4294967295.0) - 1.0;
}

float CaNoise(float3 p)
{
    float3 i = floor(p);
    float3 f = frac(p);
    float3 u = f * f * f * (f * (f * 6.0 - 15.0) + 10.0);
    float n000 = dot(CaHash33(i), f);
    float n100 = dot(CaHash33(i + float3(1, 0, 0)), f - float3(1, 0, 0));
    float n010 = dot(CaHash33(i + float3(0, 1, 0)), f - float3(0, 1, 0));
    float n110 = dot(CaHash33(i + float3(1, 1, 0)), f - float3(1, 1, 0));
    float n001 = dot(CaHash33(i + float3(0, 0, 1)), f - float3(0, 0, 1));
    float n101 = dot(CaHash33(i + float3(1, 0, 1)), f - float3(1, 0, 1));
    float n011 = dot(CaHash33(i + float3(0, 1, 1)), f - float3(0, 1, 1));
    float n111 = dot(CaHash33(i + float3(1, 1, 1)), f - float3(1, 1, 1));
    return lerp(lerp(lerp(n000, n100, u.x), lerp(n010, n110, u.x), u.y),
                lerp(lerp(n001, n101, u.x), lerp(n011, n111, u.x), u.y), u.z);
}

// Ripple height (m) at world xz: 18 cm and 9 cm wavelengths, ~5 mm and ~2.5 mm high (CaNoise spans about
// +-0.5, so the factors are doubled): slopes ~0.17, as wind / current ripples on a shallow river.
// w = per-octave weights (footprint filter, see CaOctaveWeights).
float CaRipple(float2 xz, float t, float2 flow, float2 w)
{
    // carried by the flow-map offset only (no rotation into the flow frame: that shears the pattern, see
    // RiverFlowHeight in water_river_tess.hlsli)
    const float P = (CaFlags() & 2u) ? 2.0 : 1.6;   // 2 s: the visible ripples' cycle (river3_surface_ps.hlsl)
    float ph0 = frac(t / P);
    float ph1 = frac(t / P + 0.5);
    float wA = 1.0 - abs(1.0 - 2.0 * ph0);
    float2 qa = xz - flow * (ph0 * P);
    float2 qb = xz - flow * (ph1 * P) + 5.3;
    float hA = CaNoise(float3(qa / 0.18, t * 1.1)) * 0.010 * w.x + CaNoise(float3(qa / 0.09, t * 1.7 + 3.0)) * 0.005 * w.y;
    float hB = CaNoise(float3(qb / 0.18, t * 1.1 + 7.0)) * 0.010 * w.x + CaNoise(float3(qb / 0.09, t * 1.7 + 9.0)) * 0.005 * w.y;
    return (hA * wA + hB * (1.0 - wA)) * rsqrt(max(wA * wA + (1.0 - wA) * (1.0 - wA), 1e-4));
}

// Footprint filter: a pixel averages the light over its patch of surface; ripples smaller than about two
// pixel footprints average out (the camera cannot resolve them; point-sampling them aliases into streaks).
// footprint = size of one pixel on the lit surface (m), from distance and grazing angle.
float2 CaOctaveWeights(float footprint)
{
    return float2(saturate(2.0 - footprint / 0.045), saturate(2.0 - footprint / 0.0225));
}

// Hessian (hxx, hzz, hxz) of the fine ripples at xz: rivers from CaRipple, ocean from the FFT slopes.
float3 CaFineHessian(float2 xz, float4 surf, float t, float footprint)
{
    if (surf.z > 1e5)
    {
        if (g_cw[7].z < 0.5)
        {
            return 0.0;
        }
        float3 hs = 0.0;
        [unroll]
        for (int c = 1; c < 3; ++c)
        {
            float tile = c == 1 ? g_cw[4].y : g_cw[4].z;
            // waves shorter than the blur (pixel footprint, or sun-disc blur of reflected light) average out
            float wc = saturate(1.5 - footprint * 20.0 / tile);
            if (wc <= 0.0)
            {
                continue;
            }
            float e = tile / 256.0;
            float3 u0 = float3(xz / tile, c);
            float2 s0 = g_caFftSlope.SampleLevel(g_samplerLinear_Wrap, u0, 0).xy;
            float2 sx = g_caFftSlope.SampleLevel(g_samplerLinear_Wrap, u0 + float3(e / tile, 0, 0), 0).xy;
            float2 sz = g_caFftSlope.SampleLevel(g_samplerLinear_Wrap, u0 + float3(0, e / tile, 0), 0).xy;
            hs += float3(sx.x - s0.x, sz.y - s0.y, sz.x - s0.x) / e * wc;
        }
        return hs * g_cw[1].x;
    }
    float2 flow = surf.zw;
    float2 w = CaOctaveWeights(footprint);
    if (all(w <= 0.0))
    {
        return 0.0;
    }
    float e = 0.02;
    float h0 = CaRipple(xz, t, flow, w);
    float hpx = CaRipple(xz + float2(e, 0), t, flow, w);
    float hmx = CaRipple(xz - float2(e, 0), t, flow, w);
    float hpz = CaRipple(xz + float2(0, e), t, flow, w);
    float hmz = CaRipple(xz - float2(0, e), t, flow, w);
    float hpp = CaRipple(xz + float2(e, e), t, flow, w);
    float hmm = CaRipple(xz - float2(e, e), t, flow, w);
    float hpm = CaRipple(xz + float2(e, -e), t, flow, w);
    float hmp = CaRipple(xz + float2(-e, e), t, flow, w);
    return float3((hpx - 2.0 * h0 + hmx) / (e * e), (hpz - 2.0 * h0 + hmz) / (e * e), (hpp + hmm - hpm - hmp) / (4.0 * e * e));
}

// Hessian of the wave height at xz (central differences, 2 cells): (hxx, hzz, hxz).
float3 CaHessian(float2 xz)
{
    float e = CA_SURF_CELL * 2.0;
    float h0 = CaSurf(xz).x;
    float hpx = CaSurf(xz + float2(e, 0)).x;
    float hmx = CaSurf(xz - float2(e, 0)).x;
    float hpz = CaSurf(xz + float2(0, e)).x;
    float hmz = CaSurf(xz - float2(0, e)).x;
    float hpp = CaSurf(xz + float2(e, e)).x;
    float hmm = CaSurf(xz - float2(e, e)).x;
    float hpm = CaSurf(xz + float2(e, -e)).x;
    float hmp = CaSurf(xz + float2(-e, e)).x;
    return float3((hpx - 2.0 * h0 + hmx) / (e * e), (hpz - 2.0 * h0 + hmz) / (e * e), (hpp + hmm - hpm - hmp) / (4.0 * e * e));
}

// 1 / |det(I + s H)|: how much a ray map with displacement s * grad(h) concentrates light.
float CaFocus(float3 H, float s)
{
    float a = 1.0 + s * H.x;
    float d = 1.0 + s * H.y;
    float b = s * H.z;
    return clamp(1.0 / max(abs(a * d - b * b), 0.12), 0.0, 6.0);
}

// Narrow-band caustic waves (see the header): nine directions (golden angle), wavelengths lambda x 0.7-1.4 (amplitude in
// proportion: the same steepness), on coordinates bent by two slow long waves so the cells are irregular, carried by the
// current like the flow-mapped normals (two phases 1.6 s apart, cross-faded). Hessian (hxx, hzz, hxz) of the height, scaled
// so its curvature is ~1 / sF: the net is sharpest sF metres of ray map from the surface.
float3 CaWaveNet(float2 xz, float t, float2 flow, float lambda, float sF)
{
    const bool sync = (CaFlags() & 2u) != 0u;
    const float P = sync ? 2.0 : 1.6;   // 2 s: the visible ripples' cycle, the same phase (both clocks are the water time)
    float ph0 = frac(t / P);
    float ph1 = frac(t / P + 0.5);
    float wA = 1.0 - abs(1.0 - 2.0 * ph0);
    float wB = 1.0 - wA;
    // the visible ripples are carried, not reshaped in place: the net only drifts with them (a slow shimmer is kept)
    const float omScale = sync ? 0.3 : 1.0;
    float2 warp = lambda * 0.45 * float2(sin(dot(xz, float2(0.83, 0.56)) * (1.3 / lambda) + t * 0.37),
                                         sin(dot(xz, float2(-0.47, 0.88)) * (1.1 / lambda) - t * 0.29));
    float2 qa = xz + warp - flow * (ph0 * P);
    float2 qb = xz + warp - flow * (ph1 * P);
    float3 h = 0.0;
    [unroll]
    for (int i = 0; i < 9; ++i)
    {
        float fi = (float)i;
        float ang = fi * 2.39996 + 0.6;
        float2 d = float2(cos(ang), sin(ang));
        float lf = exp2(-0.5 + frac(fi * 0.618 + 0.13));   // 0.7 .. 1.4
        float k = 6.2831853 / (lambda * lf);
        float om = sqrt(9.81 * k + 7.3e-5 * k * k * k) * 0.6 * omScale;   // capillary-gravity waves, slowed to a calm shimmer
        float ph = fi * 1.71 + 0.3;
        float sa = sin(k * dot(d, qa) - om * t + ph);
        float sb = sin(k * dot(d, qb) - om * t + ph + 2.1 + fi);
        h += (k * k * lf * (sa * wA + sb * wB)) * float3(d.x * d.x, d.y * d.y, d.x * d.y);
    }
    float k0 = 6.2831853 / lambda;
    return -h * (rsqrt(wA * wA + wB * wB) / (sF * k0 * k0 * 2.12));   // 2.12 = sqrt(9 / 2): the sum's typical curvature
}

// Pixel footprint vs the net's line width (~lambda / 8): finer than the camera resolves, the net averages out.
float CaNetDetail(float footprint, float lambda)
{
    return saturate(2.0 - footprint * 8.0 / lambda);
}

// Reflected sunlight on something tDrop metres above the water (tRay along the ray), as a fraction of the sun's light:
//   Fresnel F of the sun on the water x (the even reflected light + the net, whose contrast fades with height, hContrast)
//   x a fade to nothing at hMax. The ray map of Hnet saturates at sF (1.15 x its focal distance: the net stays sharp instead of
//   folding into speckle), Hbroad (the surface map's waves) is not held.
float CaReflected(float3 Hnet, float3 Hbroad, float tRay, float tDrop, float F, float facing, float vis, float hMax, float hContrast, float sF,
                  float gain)
{
    float sr = 2.0 * tRay;
    float sEff = sF * (1.0 - exp(-sr / sF));
    float focus = CaFocus(-(Hbroad * sr + Hnet * sEff), 1.0);
    float pattern = focus - 1.0;
    float contrast = exp(-tDrop / hContrast);
    float fade = 1.0 - smoothstep(0.0, hMax, tDrop);
    // gain on the net only (rivers 3): at a high sun F is ~0.02 and the physical lines (6 F) vanish; the even part stays physical.
    // Reflected light arrives from below at the sun's elevation, so only walls and undersides facing the water get it (facing).
    return F * facing * vis * fade * max(1.0 + gain * contrast * pattern, 0.0);
}

// Our lighting's sun: Fox's colour, or (atmosphere on) the colour that reaches the ground through the model's air at this sun
// elevation and haze, with Fox's brightness: the same maths as sun_light_ps.hlsl, so reflected caustics match the lit ground.
float3 CaSunColour(float3 foxColour, float3 Lw)
{
    if (!(CaFlags() & 8u) || g_sunP3.y <= 0.0)
    {
        return foxColour;
    }
    float muS = Lw.y;
    float3 T = g_caAtmoTrans.SampleLevel(g_samplerLinear_Clamp, AtmoTransUv(kAtmoRg + ATMO_CAM_H, muS), 0).rgb;
    float lumT = dot(T, float3(0.2126, 0.7152, 0.0722));
    float lumF = dot(foxColour, float3(0.2126, 0.7152, 0.0722));
    float elevDeg = degrees(asin(clamp(muS, -1.0, 1.0)));
    float airMass = 1.0 / (max(muS, 0.0) + 0.50572 * pow(max(elevDeg + 6.07995, 0.01), -1.6364));
    float dim = exp(-(max(g_sunP3.z, 1.0) - 1.0) * 0.0106 * min(airMass, 40.0));
    float3 phys = lumT > 1e-6 ? T * (lumF / lumT) * dim : foxColour;
    return lerp(foxColour, all(phys == phys) ? phys : foxColour, saturate(g_sunP3.y));
}

// Under a diffuse sky (cloud, rain, fog) the sun's light comes from everywhere and the bright net washes out: the pattern's
// contrast follows the shadow fade of our lighting (1 = clear sky).
float CaSkyContrast()
{
    return (CaFlags() & 8u) ? 1.0 - saturate(g_sunP3.x) : 1.0;
}

// Curvature (hxx, hzz, hxz) of river v3's fine ripples at xz (rings round the legs, the V behind a leg, raindrops, bullets): the
// ripples' FAR grid (8 cm cells round the camera, river_ripple_common.hlsli; amendment 29, 4 cm and 9 m before), faded out near its
// edge and where a pixel covers more than ~8 cm (they would only sparkle).
static const float kCaRipCell = 0.08;   // = kRipCellFar
float3 CaRippleHessian(float2 xz, float3 eye, float footprint)
{
    if (!(CaFlags() & 4u))
    {
        return 0.0;
    }
    uint rw, rh;
    g_caRip.GetDimensions(rw, rh);
    const float reach = (256.0 - 32.0) * kCaRipCell;
    float near = saturate((reach - max(abs(xz.x - eye.x), abs(xz.y - eye.z))) / 2.0) * saturate(2.0 - footprint / kCaRipCell);
    if (rw == 0u || near <= 0.0)
    {
        return 0.0;
    }
    const float e = kCaRipCell;
    float2 u = xz / (512.0 * kCaRipCell);
    float d = e / (512.0 * kCaRipCell);
    float h0 = g_caRip.SampleLevel(g_samplerLinear_Wrap, u, 0).x;
    float hpx = g_caRip.SampleLevel(g_samplerLinear_Wrap, u + float2(d, 0), 0).x;
    float hmx = g_caRip.SampleLevel(g_samplerLinear_Wrap, u - float2(d, 0), 0).x;
    float hpz = g_caRip.SampleLevel(g_samplerLinear_Wrap, u + float2(0, d), 0).x;
    float hmz = g_caRip.SampleLevel(g_samplerLinear_Wrap, u - float2(0, d), 0).x;
    float hpp = g_caRip.SampleLevel(g_samplerLinear_Wrap, u + float2(d, d), 0).x;
    float hmm = g_caRip.SampleLevel(g_samplerLinear_Wrap, u - float2(d, d), 0).x;
    float hpm = g_caRip.SampleLevel(g_samplerLinear_Wrap, u + float2(d, -d), 0).x;
    float hmp = g_caRip.SampleLevel(g_samplerLinear_Wrap, u + float2(-d, d), 0).x;
    return float3((hpx - 2.0 * h0 + hmx) / (e * e), (hpz - 2.0 * h0 + hmz) / (e * e), (hpp + hmm - hpm - hmp) / (4.0 * e * e)) * near;
}

// Fox's sun shadow (4 cascades in one map), as Fox's water / sun shaders (water_common.hlsli WFoxSunShadow).
float CaSunShadow(float3 wp, float viewRange)
{
    float4 v = float4(CaWorldToView(wp), 1.0);
    float4 sp4 = float4(dot(g_scene[12], v), dot(g_scene[13], v), dot(g_scene[14], v), dot(g_scene[15], v));
    float3 shadowPos = sp4.xyz / sp4.w;
    float res = max(g_scene[29].x, 1.0);
    float2 halfPix = 0.5 / res;
    float scale = g_scene[16].w;
    float area = (1.0 - 4.0 / res);
    area *= area;
    float4 cx = float4(g_scene[16].x, g_scene[17].x, g_scene[18].x, g_scene[19].x);
    float4 cy = float4(g_scene[16].y, g_scene[17].y, g_scene[18].y, g_scene[19].y);
    float4 cz = float4(g_scene[16].z, g_scene[17].z, g_scene[18].z, g_scene[19].z);
    float4 c0 = float4(shadowPos, 0.0);
    float4 c1 = float4(cx.xyz + shadowPos * cx.w, 1.0);
    float4 c2 = float4(cy.xyz + shadowPos * cy.w, 2.0);
    float4 c3 = float4(cz.xyz + shadowPos * cz.w, 3.0);
    c0.z = scale * (c0.z + 1.0);
    c1.z = scale * (c1.z + 1.0);
    c2.z = scale * (c2.z + 1.0);
    c3.z = scale * (c3.z + 1.0);
    float in0 = (all(c0.xy * c0.xy <= area) && c0.z >= 0.0) ? 1.0 : 0.0;
    float in1 = (all(c1.xy * c1.xy <= area) && c1.z >= 0.0) ? 1.0 : 0.0;
    float in2 = (all(c2.xy * c2.xy <= area) && c2.z >= 0.0) ? 1.0 : 0.0;
    float4 r = c3;
    r = in2 > 0.5 ? c2 : r;
    r = in1 > 0.5 ? c1 : r;
    r = in0 > 0.5 ? c0 : r;
    float level = r.w;
    float2 suv = r.xy * 0.5 + 0.5;
    suv.y = 1.0 - suv.y;
    suv *= 0.5;
    suv = min(suv, 1.0 - halfPix * 2.0);
    float oy = saturate(level - 1.0);
    suv += float2(level * 0.5 - oy, oy * 0.5) + halfPix;
    float zRef = max(r.z, 1e-6);
    float sh;
    if ((CaFlags() & 8u) && g_sunP1.x >= 1.0)
    {
        // our lighting's filter (the ground beside the water): soft contact-hardening or Fox's 4 taps, the sun pass's settings
        float2 pxy = float2(wp.x * 37.0, wp.z * 37.0);   // a stable dither per world point (no pixel of its own)
        if (g_sunP0.x > 0.5)
        {
            float3 nView = CaWorldToView(wp + float3(0.0, 1.0, 0.0)) - CaWorldToView(wp);
            float4 dbg;
            sh = SoftSunShadow(suv, float4(level, 0.0, 0.0, zRef), nView, g_sunLight[0].xyz, g_sunLight[1].w, pxy, res, dbg);
        }
        else
        {
            sh = FoxShadow(suv, zRef, pxy, res);
        }
    }
    else
    {
        float cmp = g_foxShadowMap.SampleCmpLevelZero(g_shadowCmp, suv, zRef);
        sh = (1.0 - cmp);
        sh *= sh;
    }
    float fade = saturate(g_sunLight[8].x * (viewRange + g_sunLight[8].y));
    float lit = saturate(fade * (1.0 - sh) + sh - g_sunLight[8].w);
    // atmosphere: under a diffuse sky the sun's shadows weaken toward lit, as on the ground (sun_light_ps.hlsl g_sunP3.x)
    return (CaFlags() & 8u) ? lerp(lit, 1.0, saturate(g_sunP3.x)) : lit;
}

// Ocean: sea level is a plane and the FFT waves exist everywhere, so no surface map / window is needed:
// caustics on struts under the waterline and on platform undersides out to ~400 m.
float3 CaOcean(float3 P, float3 eye, float3 L, float3 sunColor, float3 sunLight, int2 px, float footprint, float time)
{
    float sea = g_cw[7].w != 0.0 ? g_cw[7].w : g_seaObj[5].w;
    float fadeD = saturate(1.0 - (length(P - eye) - 300.0) / 100.0);
    if (fadeD <= 0.0)
    {
        return 0.0;
    }
    float4 oc = float4(0.0, sea, 1e6, 0.0);
    if (P.y < sea - 0.05 && g_cw[13].z > 0.0)
    {
        float depth = sea - P.y;
        float3 Lr = -refract(-L, float3(0.0, 1.0, 0.0), 1.0 / 1.333);
        float2 Q = P.xz + Lr.xz / max(Lr.y, 0.2) * depth;
        float focus = CaFocus(CaFineHessian(Q, oc, time, footprint), depth * (1.0 - 1.0 / 1.333));
        float fade = saturate(depth * 4.0) * exp(-depth * 0.06);
        return sunLight * (focus - 1.0) * fade * g_cw[13].z * fadeD;
    }
    if (P.y > sea + 0.05 && P.y - sea < 8.0 && g_cw[13].w > 0.0)
    {
        float3 N = CaWorldNormal(px);
        float3 r = float3(-L.x, L.y, -L.z);
        float facing = saturate(dot(N, -r));
        if (facing <= 0.0)
        {
            return 0.0;
        }
        float tDrop = P.y - sea;
        float2 W = P.xz + L.xz / L.y * tDrop;
        float tRay = tDrop / L.y;
        float F = 0.02 + 0.98 * pow(1.0 - L.y, 5.0);
        float blur = max(footprint, tRay * 0.037);   // 0.53 deg sun disc x 4
        float3 Wp = float3(W.x, sea, W.y);
        float vis = CaSunShadow(Wp, length(Wp - eye));
        // sea: longer waves, so the net reaches further up than on a river (gone at 8 m)
        float refl = CaReflected(CaFineHessian(W, oc, time, blur), 0.0, tRay, tDrop, F, facing, vis, 8.0, 3.0, 1.0, 1.5);
        return sunColor * (refl * g_cw[13].w * fadeD);
    }
    return 0.0;
}

// ---- barnacles: procedural shells, relit (no POM: the lighting combine cannot move pixels, but it can light
// a bent normal again). Jittered grid of 3.5 cm cells on two world planes (x and z projections, blended by the
// surface normal: no shearing on curved legs). Each occupied cell holds a shell: a cone (height ~0.55 x radius)
// with six wall plates and a diamond-shaped opening. All 9 neighbouring shells are evaluated and the highest
// wins, so shells overlap into clusters instead of being clipped at cell borders. Shells shrink (rather than
// switch off) where the density falls, so patch edges never cut a shell in half.
struct BarnacleSample
{
    float2 grad;    // d height / d (u, v), m/m
    float cover;    // 1 on a shell
    float wall;     // 0 at the base .. 1 at the top of the wall (base grime)
    float opening;  // 1 in the shell's opening
    float occl;     // ambient occlusion 0..1
    float tint;     // 0 clean .. 1 dirty shell
    float shade;    // per-shell brightness
};

BarnacleSample CaBarnacles(float2 q, float density)
{
    const float cell = 0.035;
    const float op = 0.30;
    float2 p = q / cell;
    float2 ip = floor(p);
    BarnacleSample o;
    o.grad = 0.0;
    o.cover = 0.0;
    o.wall = 0.0;
    o.opening = 0.0;
    o.tint = 0.0;
    o.shade = 1.0;
    float best = -1.0;
    float edge = 9.0;
    [unroll]
    for (int j = -1; j <= 1; ++j)
    {
        [unroll]
        for (int i = -1; i <= 1; ++i)
        {
            float2 id = ip + float2(i, j);
            float4 hh = float4(CaHash33(float3(id, 17.0)), CaHash33(float3(id, 53.0)).x) * 0.5 + 0.5;
            float w = saturate((density - hh.z) / 0.15);
            if (w <= 0.0)
            {
                continue;
            }
            float r = (0.22 + 0.36 * hh.w) * sqrt(w);   // radius in cells
            float2 dv = p - (id + 0.15 + hh.xy * 0.7);
            float d = length(dv);
            edge = min(edge, d - r);
            float x = d / r;
            if (x >= 1.0)
            {
                continue;
            }
            float2 dir = dv / max(d, 1e-4);
            float th = atan2(dv.y, dv.x);
            float phi = hh.x * 6.2831853;
            float H = 0.55 * r * cell;   // shell height, m
            float sp, cp;
            sincos(phi, sp, cp);
            float xo = (abs(dv.x * cp + dv.y * sp) + abs(dv.y * cp - dv.x * sp) * 1.8) / r;
            float hm;
            float2 g;
            float f;
            if (xo < op)
            {
                // opening: slopes down into the shell
                f = 0.55 + 0.45 * xo / op;
                hm = H * f;
                g = dir * (H * 0.45 / op / (r * cell));
            }
            else
            {
                // outer wall with six plates
                f = (1.0 - x) / (1.0 - op);
                float rs = sin(6.0 * th + phi);
                float ridge = 1.0 + 0.07 * cos(6.0 * th + phi);
                hm = H * f * ridge;
                float gr = -H / (1.0 - op) / (r * cell) * ridge;
                float gt = H * f * (-0.42 * rs) / max(d * cell, 1e-5);
                g = dir * gr + float2(-dir.y, dir.x) * gt;
            }
            if (hm > best)
            {
                best = hm;
                o.grad = g;
                o.cover = 1.0;
                o.wall = xo < op ? 0.5 : f;
                o.opening = saturate((op - xo) / op * 3.0);
                o.tint = hh.w * 0.5 + frac(hh.z * 7.13) * 0.5;
                o.shade = 0.85 + 0.3 * frac(hh.z * 3.7);
            }
        }
    }
    // occlusion: shell bases, and the steel next to a shell
    o.occl = o.cover > 0.0 ? 0.7 + 0.3 * saturate(o.wall * 2.0) : 0.55 + 0.45 * saturate(edge / 0.25);
    return o;
}

// Waterline weathering on anything standing in the sea (Mother Base legs, hulls): steel in seawater has growth
// below the surface (algae), barnacles in the intertidal band, a wet dark splash zone that follows the waves,
// and rust streaks running down from it. From world position, sea level and the G-buffer normal; only on steep
// surfaces (no decks). g_cw[12].z = strength (0 = off).
//   albedo:   in / out
//   sunScale: multiply Fox's sun-only diffuse (relit with the barnacle normals)
//   ambScale: multiply the rest of the diffuse light (cavity occlusion)
// Wet line (t21), toroidal 64 m window of 0.25 m cells. Sea: R32F, x = how high the waves last reached on a wall (water_field_cs).
// Rivers (river_wet_cs): x = wet top (world height, -1e9 dry), y = river surface under it, z = window stamp.
Texture2D<float4> g_wetLine : register(t21);

// River banks and rocks (river_wet_cs, g_cw[11].w = strength while its map is bound): dark and glossy up to where the water
// reaches, a damp band along calm water, higher at rapids, splashed rocks and where a wader went, drying afterwards; the bed
// under the water is left alone (it is seen through Fox's water).
void RiverWetBanks(float2 uv, float viewZ, inout float3 albedo, inout float specScale)
{
    float3 P = CaWorldPos(uv, viewZ);
    float3 eye = CaEye();
    float halfWin = g_cw[5].w * 0.5 - 2.0;
    float dWin = max(abs(P.x - eye.x), abs(P.z - eye.z));
    if (dWin >= halfWin || g_cw[5].w < 1.0)
    {
        return;
    }
    float cell = g_cw[5].w / 256.0;
    float2 f = P.xz / cell - 0.5;
    int2 c0 = int2(floor(f));
    float2 w = f - float2(c0);
    float n = CaNoise(float3(P.xz * 3.1, P.y * 2.3));   // ragged edge, about +-2 cm
    float wet = 0.0;
    [unroll]
    for (int k = 0; k < 4; ++k)
    {
        int2 o = int2(k & 1, k >> 1);
        float4 m = g_wetLine.Load(int3((c0 + o) & 255, 0));
        float wk = 0.0;
        if (m.x > -1e8 && P.y > m.y - 0.03)
        {
            // soaked up to the wet top (ragged edge), then damp for another ~25 cm as the water wicks up into soil and rock
            float top = m.x + 0.04 * n;
            wk = max(saturate((top - P.y) / 0.05), 0.45 * saturate((top + 0.25 - P.y) / 0.25));
        }
        wet += wk * (o.x ? w.x : 1.0 - w.x) * (o.y ? w.y : 1.0 - w.y);
    }
    wet *= saturate((halfWin - dWin) / 4.0) * saturate(g_cw[11].w);
    if (wet <= 0.0)
    {
        return;
    }
    // wet ground and rock: darker (water fills the pores: less light scattered back), a little more saturated, glossy
    float lum = dot(albedo, float3(0.2126, 0.7152, 0.0722));
    float3 a = max(lerp(lum.xxx, albedo, 1.25), 0.0) * 0.58;
    albedo = lerp(albedo, a, wet);
    specScale = lerp(specScale, 2.5, wet);
}

void WaterlineWeathering(float2 uv, int2 px, float viewZ, inout float3 albedo, out float sunScale, out float ambScale,
    out float specScale)
{
    sunScale = 1.0;
    ambScale = 1.0;
    specScale = 1.0;
    if (g_cw[13].y < 0.5)
    {
        if (g_cw[11].w > 0.0)
        {
            RiverWetBanks(uv, viewZ, albedo, specScale);   // no sea in view: the river's wet banks
        }
        return;
    }
    if (g_cw[12].z <= 0.0)
    {
        return;
    }
    float3 P = CaWorldPos(uv, viewZ);
    float sea = g_cw[7].w != 0.0 ? g_cw[7].w : g_seaObj[5].w;
    float z = P.y - sea;
    float3 eye = CaEye();
    if (z < -6.0 || z > 6.0 || length(P - eye) > 400.0)
    {
        return;
    }
    float3 N = CaWorldNormal(px);
    float steep = saturate((0.75 - abs(N.y)) * 4.0);
    if (steep <= 0.0)
    {
        return;
    }
    float amt = saturate(g_cw[12].z) * steep;
    // the splash line rides the actual wave height here (surface map, ocean mode: x = FFT height)
    float waveH = 0.0;
    if (all(abs(P.xz - eye.xz) <= CA_SURF_SIZE * 0.5 - 2.0))
    {
        float4 sf = CaSurf(P.xz);
        waveH = sf.z > 1e5 ? clamp(sf.x, -2.0, 2.0) : 0.0;
    }
    float zl = z - waveH;
    float n1 = CaNoise(float3(P.xz * 1.7, P.y * 1.7)) + 0.5;                     // blotches
    float n2 = CaNoise(float3(P.x * 6.0 + P.z * 6.0, P.y * 0.25, 3.7)) + 0.5;   // vertical streaks (stretched in y)
    float3 a = albedo;
    // below the surface: green-brown growth, thinning with depth
    float growth = saturate(-zl * 1.5 + 0.3) * saturate(1.0 + zl / 6.0) * saturate(n1 * 1.6 - 0.2);
    a = lerp(a, float3(0.11, 0.13, 0.07) * (0.7 + 0.6 * n1), growth * 0.85 * amt);
    // wet: near the camera (the interaction field's 64 m window) the wall is wet up to where the water last
    // reached - crests, run-up, sheets thrown up by hits - receding as it dries (water_field_cs, weather);
    // farther away a fixed splash zone (-0.3 .. +2.5 m above the waves). Wet: darker, glossier.
    float splash = saturate((zl + 0.3) * 3.0) * saturate((2.5 - zl) * 0.8);
    float wet = splash;
    float halfWin = g_cw[5].w * 0.5 - 2.0;
    float dWin = max(abs(P.x - eye.x), abs(P.z - eye.z));
    if (g_cw[12].w > 0.5 && g_cw[5].w > 1.0 && dWin < halfWin)
    {
        float cell = g_cw[5].w / 256.0;
        int2 c = int2(floor(P.xz / cell)) & 255;
        float wetTop = max(max(g_wetLine.Load(int3(c, 0)).x, g_wetLine.Load(int3((c + int2(1, 0)) & 255, 0)).x),
                         max(g_wetLine.Load(int3((c + int2(0, 1)) & 255, 0)).x, g_wetLine.Load(int3((c - int2(1, 0)) & 255, 0)).x));
        wetTop = max(wetTop, g_wetLine.Load(int3((c - int2(0, 1)) & 255, 0)).x);
        float wetDyn = z < 0.0 ? 1.0 : saturate((wetTop - P.y) / 0.25);
        wet = lerp(splash, wetDyn, saturate((halfWin - dWin) / 6.0));
    }
    a *= lerp(1.0, 0.55 + 0.15 * n1, wet * amt);
    specScale = lerp(1.0, 2.0, wet * amt);
    // rust streaks running down from the splash zone, fading with height
    float rust = saturate(1.0 - (zl - 0.5) / 4.5) * saturate(zl + 0.5) * saturate(n2 * 2.2 - 0.9);
    a = lerp(a, float3(0.30, 0.13, 0.05) * (0.7 + 0.5 * n1), rust * 0.75 * amt);

    // barnacles: densest in the intertidal band (-1 .. +0.8 m around the waves), in patches
    float band = saturate((0.8 - zl) * 2.0) * saturate((zl + 2.5) * 0.8);
    float density = band * saturate(n1 * 1.8 - 0.3) * 0.85;
    if (density > 0.01)
    {
        // detail fades out once a pixel covers more than ~1.5 cm of surface (no shimmer); far away only the
        // average tint of a barnacle bed remains
        float3 V = normalize(eye - P);
        float footprint = viewZ * 2.0 / (abs(g_scene[5].y) * max(g_scene[22].y, 1.0)) / max(abs(dot(N, V)), 0.15);
        float detail = saturate(2.0 - footprint / 0.012);
        float3 shellCol = float3(0.50, 0.48, 0.43);
        if (detail > 0.0)
        {
            // two planar projections (x: (z, y), z: (x, y)), weights from the normal
            float wx = pow(abs(N.x), 4.0);
            float wz = pow(abs(N.z), 4.0);
            float ws = max(wx + wz, 1e-4);
            wx /= ws;
            wz /= ws;
            BarnacleSample bx = CaBarnacles(float2(P.z, P.y), density);
            BarnacleSample bz = CaBarnacles(float2(P.x, P.y) + 7.31, density);
            float cover = bx.cover * wx + bz.cover * wz;
            float opening = bx.opening * wx + bz.opening * wz;
            float occl = bx.occl * wx + bz.occl * wz;
            float tint = bx.tint * wx + bz.tint * wz;
            float shade = bx.shade * wx + bz.shade * wz;
            float wall = bx.wall * wx + bz.wall * wz;
            // bent normal: grad along the projection plane axes (x plane: u = +z, v = +y; z plane: u = +x, v = +y)
            float3 g3 = float3(0.0, bx.grad.y, bx.grad.x) * wx + float3(bz.grad.x, bz.grad.y, 0.0) * wz;
            float3 Nb = normalize(N - (g3 - N * dot(g3, N)));
            float3 L = normalize(CaViewToWorldDir(g_sunLight[0].xyz));
            L = L.y < 0.0 ? -L : L;
            float ndl = max(dot(N, L), 0.0);
            float ndlB = max(dot(Nb, L), 0.0);
            float relit = ndl > 0.05 ? clamp(ndlB / ndl, 0.0, 3.0) : 1.0;
            float k = detail * amt;
            // shells: off-white calcite, some dirty / algae-stained, grime at the base
            float3 shell = lerp(shellCol, float3(0.30, 0.29, 0.22), tint * 0.6) * shade * (0.72 + 0.28 * saturate(wall * 3.0));
            a = lerp(a, shell, cover * k);
            a = lerp(a, float3(0.05, 0.05, 0.04), opening * k);
            sunScale = lerp(1.0, relit * lerp(1.0, occl, 0.5), k);
            ambScale = lerp(1.0, occl, k);
        }
        // the far field: average colour of a barnacle bed (shells over darker crevices)
        a = lerp(a, shellCol * 0.75, density * 0.55 * (1.0 - detail) * amt);
    }
    albedo = a;
}

// Light (HDR, before the albedo multiply is applied by the caller) that caustics add at this pixel.
//   sunLight: Fox's sun-only diffuse light at the pixel (0 when unknown); returns extra diffuse light.
float3 WaterCausticLight(float2 uv, int2 px, float viewZ, float3 sunLight)
{
    if (g_cw[13].x < 0.5)
    {
        return 0.0;
    }
    float3 P = CaWorldPos(uv, viewZ);
    float3 eye = CaEye();
    float3 L = normalize(CaViewToWorldDir(g_sunLight[0].xyz));
    L = L.y < 0.0 ? -L : L;   // towards the sun
    if (L.y < 0.05)
    {
        return 0.0;
    }
    float3 sunColor = g_sunLight[1].rgb * g_scene[23].x;   // Fox light units x exposure = light-buffer units (sunlit ~1)
    float3 V = normalize(P - eye);
    float footprint = viewZ * 2.0 / (abs(g_scene[5].y) * max(g_scene[22].y, 1.0)) / max(abs(V.y), 0.12);
    float time = g_cw[0].y;
    float3 extra = 0.0;
    bool inWindow = all(abs(P.xz - eye.xz) <= CA_SURF_SIZE * 0.5 - 2.0);
    float4 here = inWindow ? CaSurf(P.xz) : float4(0.0, -1e9, 0.0, 0.0);
    if (!(here.y > -1e8 && here.z < 1e5) && g_cw[13].y > 0.5)
    {
        return CaOcean(P, eye, L, sunColor, sunLight, px, footprint, time);   // no river water here: the sea
    }
    if (!inWindow)
    {
        return 0.0;   // rivers: outside the surface map
    }
    float edge = saturate((CA_SURF_SIZE * 0.5 - 2.0 - max(abs(P.x - eye.x), abs(P.z - eye.z))) / 6.0);
    if (abs(g_cw[10].x - 4.0) < 0.5)
    {
        // debug view 4: r = water above in the surface map, g = point under that water, b = sun-only light
        return float3(here.y > -1e8 ? 4.0 : 0.0, (here.y > -1e8 && P.y < here.y - 0.02) ? 4.0 : 0.0,
                      dot(sunLight, 1.0 / 3.0) * 4.0) - 0.0;
    }
    if (here.y > -1e8 && P.y < here.y - 0.02 && g_cw[13].z > 0.0)
    {
        // under water: follow the refracted sun ray up to the surface
        float depth = here.y - P.y;
        float3 Lr = -refract(-L, float3(0.0, 1.0, 0.0), 1.0 / 1.333);
        float2 Qxz = P.xz + Lr.xz / max(Lr.y, 0.2) * depth;
        if (abs(g_cw[10].x - 9.0) < 0.5)
        {
            return (CaNoise(float3(P.xz / 0.09, 11.0)) + 0.5).xxx;   // debug 9: raw noise at the bed point
        }
        if (abs(g_cw[10].x - 7.0) < 0.5)
        {
            return float3(frac(Qxz), 0.0) * 2.0;   // debug 7: entry point grid (1 m)
        }
        if (abs(g_cw[10].x - 8.0) < 0.5)
        {
            float4 sq = CaSurf(Qxz);
            return (CaRipple(Qxz, time, sq.zw, float2(1.0, 1.0)) * 100.0 + 0.5).xxx * float3(1.0, 1.0, 0.0) + float3(0, 0, saturate(length(sq.zw)));
        }
        // ray map distance s = depth (1 - 1 / 1.333): the net forms in the first ~0.3 m of water and is held there (s saturates
        // at 0.75 x its focal distance of 0.06 m: bright lines over cells that keep some light, not a black fishnet), the broad
        // waves are not held
        float sU = depth * (1.0 - 1.0 / 1.333);
        float sEff = 0.045 * (1.0 - exp(-sU / 0.045));
        float3 Hmap = CaHessian(Qxz) * sU;
        float3 Hnet = CaWaveNet(Qxz, time, CaSurf(Qxz).zw, 0.18, 0.06) * (sEff * CaNetDetail(footprint, 0.18));
        // debug 5 / 6: broad waves only / the net only
        float3 H = abs(g_cw[10].x - 5.0) < 0.5 ? Hmap : (abs(g_cw[10].x - 6.0) < 0.5 ? Hnet : Hmap + Hnet);
        H += CaRippleHessian(Qxz, eye, footprint) * sU;   // river v3's 4 cm ripples (flag 4)
        float focus = CaFocus(H, 1.0);
        float fade = saturate(depth * 8.0) * exp(-depth * 0.35) * CaSkyContrast();
        extra += sunLight * (focus - 1.0) * fade * g_cw[13].z;
    }
    else if (g_cw[13].w > 0.0)
    {
        // above water: march back along the mirrored sun ray, r = (-L.x, L.y, -L.z), to the surface
        float3 N = CaWorldNormal(px);
        float3 r = float3(-L.x, L.y, -L.z);
        float facing = saturate(dot(N, -r));
        if (abs(g_cw[10].x - 16.0) < 0.5)
        {
            return (N * 0.5 + 0.5) * 2.0;   // debug 16 (above water): world normal
        }
        if (facing > 0.0)
        {
            bool havePrev = false;
            float prevGap = 0.0;
            float prevDrop = 0.0;
            float tDrop = -1.0;      // where the mirrored ray meets the water (-1 = nowhere within 5 m)
            float4 w = 0.0;
            // the march only finds the water point; the light is worked out once after it (the shadow filter inside the loop
            // tripled the combine's compile time)
            [loop]
            for (int i = 1; i <= 10; ++i)
            {
                float drop = i * i * 0.05;   // 0.05 .. 5 m below P: nothing is reflected higher (CaReflected)
                float2 Wxz = P.xz + L.xz / L.y * drop;
                w = CaSurf(Wxz);
                if (w.y < -1e8)
                {
                    havePrev = false;   // no water under this step
                    continue;
                }
                float gap = (P.y - drop) - (w.y + w.x);
                if (gap <= 0.0)
                {
                    // crossed the surface: refine linearly between the last two steps
                    tDrop = havePrev ? lerp(prevDrop, drop, prevGap / max(prevGap - gap, 1e-4)) : drop;
                    break;
                }
                havePrev = true;
                prevGap = gap;
                prevDrop = drop;
            }
            [branch]
            if (tDrop >= 0.0)
            {
                {
                    // light from W
                    float2 W = P.xz + L.xz / L.y * tDrop;
                    float3 Wp = float3(W.x, P.y - tDrop, W.y);
                    float tRay = tDrop / L.y;                                  // distance W -> P
                    float c = L.y;                                             // cos of the sun angle on water
                    float F = 0.02 + 0.98 * pow(1.0 - c, 5.0);                 // Schlick, water
                    // the net of the long, low undulations (0.6 m): sharp from ~0.4 m up, softer with height (half its contrast at
                    // ~1.4 m: a bridge or an overhang 3-4 m up still gets a faint play of light), all of it gone at 5 m
                    float3 Hnet = CaWaveNet(W, time, w.zw, 0.6, 0.4) * CaNetDetail(footprint, 0.6);
                    float vis = CaSunShadow(Wp, length(Wp - eye));
                    // the net's gain: 3 was an old boost (at a high sun the physical lines vanish); with flag 8 and not 16, physical
                    float netGain = ((CaFlags() & 8u) && !(CaFlags() & 16u)) ? 1.0 : 3.0;
                    float refl = CaReflected(Hnet * CaSkyContrast(), CaHessian(W), tRay, tDrop, F, facing, vis, 5.0, 2.0, 0.457, netGain);
                    if (abs(g_cw[10].x - 14.0) < 0.5)
                    {
                        return float3(F * 20.0, facing, vis) * 2.0;   // debug 14 (above water): Fresnel x 20, facing, sun at W
                    }
                    if (abs(g_cw[10].x - 15.0) < 0.5)
                    {
                        float fc = CaFocus(-(CaHessian(W) * 2.0 * tRay + Hnet * 0.457 * (1.0 - exp(-2.0 * tRay / 0.457))), 1.0);
                        return float3(1.0 - smoothstep(0.0, 5.0, tDrop), exp(-tDrop / 2.0), fc * 0.25) * 2.0;   // debug 15 (above water): fade, contrast, net / 4
                    }
                    extra += CaSunColour(sunColor, L) * (refl * g_cw[13].w);
                }
            }
        }
    }
    return extra * edge;
}

#endif
