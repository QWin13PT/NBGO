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
//     and ship hulls.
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
    float ph0 = frac(t / 1.6);
    float ph1 = frac(t / 1.6 + 0.5);
    float wA = 1.0 - abs(1.0 - 2.0 * ph0);
    float2 qa = xz - flow * (ph0 * 1.6);
    float2 qb = xz - flow * (ph1 * 1.6) + 5.3;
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
    float cmp = g_foxShadowMap.SampleCmpLevelZero(g_shadowCmp, suv, max(r.z, 1e-6));
    float sh = (1.0 - cmp);
    sh *= sh;
    float fade = saturate(g_sunLight[8].x * (viewRange + g_sunLight[8].y));
    return saturate(fade * (1.0 - sh) + sh - g_sunLight[8].w);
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
    if (P.y > sea + 0.05 && P.y - sea < 40.0 && g_cw[13].w > 0.0)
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
        float focus = CaFocus(CaFineHessian(W, oc, time, blur), -2.0 * tRay);
        float3 Wp = float3(W.x, sea, W.y);
        float vis = CaSunShadow(Wp, length(Wp - eye));
        float fade = saturate(1.0 - tDrop / 40.0);
        return sunColor * (F * focus * facing * vis * fade * g_cw[13].w * fadeD);
    }
    return 0.0;
}

// Waterline weathering on anything standing in the sea (Mother Base legs, hulls): steel in seawater has growth
// below the surface (algae, barnacles), a wet dark splash zone that follows the waves, barnacle specks in it,
// and rust streaks running down from it. From world position, sea level and the G-buffer normal; only on
// steep surfaces (no decks). Returns the albedo to light with. g_cw[12].z = strength (0 = off).
float3 WaterlineWeathering(float2 uv, int2 px, float viewZ, float3 albedo)
{
    if (g_cw[12].z <= 0.0 || g_cw[13].y < 0.5)
    {
        return albedo;
    }
    float3 P = CaWorldPos(uv, viewZ);
    float sea = g_cw[7].w != 0.0 ? g_cw[7].w : g_seaObj[5].w;
    float z = P.y - sea;
    if (z < -6.0 || z > 6.0 || length(P - CaEye()) > 400.0)
    {
        return albedo;
    }
    float3 N = CaWorldNormal(px);
    float steep = saturate((0.75 - abs(N.y)) * 4.0);
    if (steep <= 0.0)
    {
        return albedo;
    }
    float amt = g_cw[12].z * steep;
    // the splash line rides the actual wave height here (surface map, ocean mode: x = FFT height), so the wet
    // zone rises and falls with the waves near the camera
    float waveH = 0.0;
    if (all(abs(P.xz - CaEye().xz) <= CA_SURF_SIZE * 0.5 - 2.0))
    {
        float4 sf = CaSurf(P.xz);
        waveH = sf.z > 1e5 ? clamp(sf.x, -2.0, 2.0) : 0.0;
    }
    float zl = z - waveH;
    float n1 = CaNoise(float3(P.xz * 1.7, P.y * 1.7)) + 0.5;                     // blotches
    float n2 = CaNoise(float3(P.x * 6.0 + P.z * 6.0, P.y * 0.25, 3.7)) + 0.5;   // vertical streaks (stretched in y)
    float n3 = CaNoise(float3(P.xz * 23.0, P.y * 23.0)) + 0.5;                  // barnacle specks
    float3 a = albedo;
    // below the surface: green-brown growth, thinning with depth
    float growth = saturate(-zl * 1.5 + 0.3) * saturate(1.0 + zl / 6.0) * saturate(n1 * 1.6 - 0.2);
    a = lerp(a, float3(0.11, 0.13, 0.07) * (0.7 + 0.6 * n1), growth * 0.85 * amt);
    // splash zone (-0.3 .. +2.5 m above the waves): wet, darker, with barnacles near the bottom
    float splash = saturate((zl + 0.3) * 3.0) * saturate((2.5 - zl) * 0.8);
    a *= lerp(1.0, 0.55 + 0.15 * n1, splash * amt);
    float barn = saturate((0.8 - zl) * 1.5) * splash * step(0.72, n3);
    a = lerp(a, float3(0.42, 0.40, 0.36), barn * 0.7 * amt);
    // rust streaks running down from the splash zone, fading with height
    float rust = saturate(1.0 - (zl - 0.5) / 4.5) * saturate(zl + 0.5) * saturate(n2 * 2.2 - 0.9);
    a = lerp(a, float3(0.30, 0.13, 0.05) * (0.7 + 0.5 * n1), rust * 0.75 * amt);
    return a;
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
        float3 Hmap = CaHessian(Qxz);
        float3 Hfine = CaFineHessian(Qxz, CaSurf(Qxz), time, footprint);
        // debug 5 / 6: broad waves only / fine ripples only
        float3 H = abs(g_cw[10].x - 5.0) < 0.5 ? Hmap : (abs(g_cw[10].x - 6.0) < 0.5 ? Hfine : Hmap + Hfine);
        float focus = CaFocus(H, depth * (1.0 - 1.0 / 1.333));
        float fade = saturate(depth * 8.0) * exp(-depth * 0.25);
        extra += sunLight * (focus - 1.0) * fade * g_cw[13].z;
    }
    else if (g_cw[13].w > 0.0)
    {
        // above water: march back along the mirrored sun ray, r = (-L.x, L.y, -L.z), to the surface
        float3 N = CaWorldNormal(px);
        float3 r = float3(-L.x, L.y, -L.z);
        float facing = saturate(dot(N, -r));
        if (facing > 0.0)
        {
            bool havePrev = false;
            float prevGap = 0.0;
            float prevDrop = 0.0;
            [loop]
            for (int i = 1; i <= 10; ++i)
            {
                float drop = i * i * 0.08;   // 0.08 .. 8 m below P
                float2 Wxz = P.xz + L.xz / L.y * drop;
                float4 w = CaSurf(Wxz);
                if (w.y < -1e8)
                {
                    havePrev = false;   // no water under this step
                    continue;
                }
                float gap = (P.y - drop) - (w.y + w.x);
                if (gap <= 0.0)
                {
                    // crossed the surface: refine linearly between the last two steps, then light from W
                    float tDrop = havePrev ? lerp(prevDrop, drop, prevGap / max(prevGap - gap, 1e-4)) : drop;
                    float2 W = P.xz + L.xz / L.y * tDrop;
                    float3 Wp = float3(W.x, P.y - tDrop, W.y);
                    float tRay = tDrop / L.y;                                  // distance W -> P
                    float c = L.y;                                             // cos of the sun angle on water
                    float F = 0.02 + 0.98 * pow(1.0 - c, 5.0);                 // Schlick, water
                    // the sun is a 0.53 deg disc: ripples finer than ~ tRay * 0.0093 * 4 blur out with distance
                    float3 H = CaHessian(W) + CaFineHessian(W, w, time, footprint) * saturate(1.0 - tRay / 4.0);
                    float focus = CaFocus(H, -2.0 * tRay);
                    float vis = CaSunShadow(Wp, length(Wp - eye));
                    float fade = saturate(1.0 - tDrop / 8.0);
                    extra += sunColor * (F * focus * facing * vis * fade * g_cw[13].w);
                    break;
                }
                havePrev = true;
                prevGap = gap;
                prevDrop = drop;
            }
        }
    }
    return extra * edge;
}

#endif
