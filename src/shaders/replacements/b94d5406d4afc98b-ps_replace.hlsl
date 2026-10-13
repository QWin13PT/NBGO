// ORIGINAL_HASH: b94d5406d4afc98b
// GAME_BUILD: 1.0.15.4
// Deferred lighting combine + tonemap. Fox source name: DR_VolFog_TppTonemap_ps.hlsl
// (VERIFIED, disassembly 2026-10-04). Live in free roam every frame (VERIFIED, combine census).
// Our code, same maths as Fox:
//   hdr  = AO * (specular + diffuse * albedo)
//   hdr  = hdr * fog.a + fog.rgb * normalizeFactor     (VolFog atlas, 128 depth slices)
//   a    = sqrt(luma709(hdr) / 32)                      (HDR luminance for exposure / bright-pass)
//   rgb  = TppTonemap(hdr) per channel: x <= T ? x : T + b - 1 / (a * (x - T + b))
// MGSVCS_TONE_HUE = 0, MGSVCS_TONE_DEBUG = 0 and MGSVCS_TONE_GI = 0 must be identical to vanilla.
// MGSVCS_TONE_GI = 1: add screen-space indirect light (ssilvb_cs.hlsl, half res, t14) to the diffuse
// light before the albedo multiply, with an edge-aware upsample: AO * (spec + (diff + gi) * albedo).
// With "AO only on indirect" (b12 g_p1.w) the sun is taken out of Fox's diffuse buffer first, using
// the contact-shadow redirect's sun-only temporary (t15) and its applied darkness (t16), and AO then
// darkens only ambient + lamps + GI: AO * spec + (sun + AO * (diff - sun + gi)) * albedo.
// t15/t16 unbound (contact shadows off) -> sun = 0 -> Fox's maths.

#ifndef MGSVCS_TONE_HUE
#define MGSVCS_TONE_HUE 0.0
#endif
#ifndef MGSVCS_TONE_DEBUG
#define MGSVCS_TONE_DEBUG 0
#endif
#ifndef MGSVCS_TONE_GI
#define MGSVCS_TONE_GI 0
#endif

cbuffer cPSSystem : register(b0)
{
    float4 g_sys[3];        // [2].zw = pixel size
};
cbuffer cPSScene : register(b2)
{
    float4 g_scene[30];     // [21] = m_projectionParam, [25].x = invLogFarDistance, [25].y = fog normalize
};
cbuffer cPSMaterial : register(b4)
{
    float4 g_mat[1];        // [0].xyz = TppTonemap (a, T, b)
};

SamplerState g_samplerPoint_Wrap : register(s8);
SamplerState g_samplerPoint_Clamp : register(s9);
SamplerState g_samplerLinear_Wrap : register(s10);
SamplerState g_samplerLinear_Clamp : register(s11);

Texture2D inAlbedo : register(t8);
Texture2D inLightDiffuse : register(t9);
Texture2D inLightSpecular : register(t10);
Texture2D inDepth : register(t11);
Texture2D g_tex_fog : register(t12);
Texture2D inOcclusion : register(t13);
#if MGSVCS_TONE_GI
Texture2D g_gi : register(t14);        // half res: rgb = indirect diffuse light, a = occluded fraction
Texture2D g_vxRefl : register(t23);    // half res: rgb = signed change to the specular light from voxel reflections (voxel_refl_cs.hlsl), a = blocked fraction
Texture2D g_shafts : register(t22);    // half res: rgb = sunlight scattered by haze (sun_shafts_cs.hlsl), a = mean sun visibility
Texture2D g_sunDiffuse : register(t15); // contact-shadow redirect: this frame's sun-only diffuse
Texture2D g_csDarkness : register(t16); // r = darkness applied to that sun, g = 1 where the sun pass drew
#include "water_caustics.hlsli"             // caustics near water: t17..t19, s12, b11, b13 (unbound -> off)

// Edge-aware upsample: the 4 nearest half-res texels, bilinear weights x view-depth similarity
// (each texel's depth read from the full-res depth at its centre). rgb = bounce, a = occlusion.
float4 gi_upsample(float2 uv, float viewZ)
{
    uint dw;
    uint dh;
    inDepth.GetDimensions(dw, dh);
    uint w;
    uint h;
    g_gi.GetDimensions(w, h);
    if (w == 0 || h == 0)
    {
        return 0;   // t14 not bound (combine drawn without GI data): no bounce, never NaN
    }
    float2 pos = uv * float2(w, h) - 0.5;
    int2 base = int2(floor(pos));
    float2 f = pos - base;
    float4 sum = 0;
    float wsum = 0;
    [unroll]
    for (int i = 0; i < 4; ++i)
    {
        int2 o = int2(i & 1, i >> 1);
        int2 p = clamp(base + o, int2(0, 0), int2(w, h) - 1);
        float4 s = g_gi.Load(int3(p, 0));
        float2 suv = (float2(p) + 0.5) / float2(w, h);
        int2 dp = clamp(int2(suv * float2(dw, dh)), int2(0, 0), int2(dw, dh) - 1);
        float sd = inDepth.Load(int3(dp, 0)).x;
        float sz = sd > 0.0 ? g_scene[21].z / (sd - g_scene[21].w) : 1e6;
        float bw = (o.x ? f.x : 1.0 - f.x) * (o.y ? f.y : 1.0 - f.y);
        float dz = abs(sz - viewZ) / max(viewZ, 1e-3);
        float wgt = bw * exp2(-dz / 0.03) + 1e-5;
        sum += s * wgt;
        wsum += wgt;
    }
    return sum / wsum;
}

// The same edge-aware upsample for the light-shaft term (t22).
float4 shaft_upsample(float2 uv, float viewZ)
{
    uint dw;
    uint dh;
    inDepth.GetDimensions(dw, dh);
    uint w;
    uint h;
    g_shafts.GetDimensions(w, h);
    if (w == 0 || h == 0)
    {
        return 0;
    }
    float2 pos = uv * float2(w, h) - 0.5;
    int2 base = int2(floor(pos));
    float2 f = pos - base;
    float4 sum = 0;
    float wsum = 0;
    [unroll]
    for (int i = 0; i < 4; ++i)
    {
        int2 o = int2(i & 1, i >> 1);
        int2 p = clamp(base + o, int2(0, 0), int2(w, h) - 1);
        float4 s = g_shafts.Load(int3(p, 0));
        float2 suv = (float2(p) + 0.5) / float2(w, h);
        int2 dp = clamp(int2(suv * float2(dw, dh)), int2(0, 0), int2(dw, dh) - 1);
        float sd = inDepth.Load(int3(dp, 0)).x;
        float sz = sd > 0.0 ? g_scene[21].z / (sd - g_scene[21].w) : 1e6;
        float bw = (o.x ? f.x : 1.0 - f.x) * (o.y ? f.y : 1.0 - f.y);
        float dz = abs(sz - viewZ) / max(viewZ, 1e-3);
        float wgt = bw * exp2(-dz / 0.03) + 1e-5;
        sum += s * wgt;
        wsum += wgt;
    }
    return sum / wsum;
}

// Voxel reflections (t23, ADR-0039 step 6): the same edge-aware upsample. Unbound -> 0.
float4 refl_upsample(float2 uv, float viewZ)
{
    uint dw;
    uint dh;
    inDepth.GetDimensions(dw, dh);
    uint w;
    uint h;
    g_vxRefl.GetDimensions(w, h);
    if (w == 0 || h == 0)
    {
        return 0;
    }
    float2 pos = uv * float2(w, h) - 0.5;
    int2 base = int2(floor(pos));
    float2 f = pos - base;
    float4 sum = 0;
    float wsum = 0;
    [unroll]
    for (int i = 0; i < 4; ++i)
    {
        int2 o = int2(i & 1, i >> 1);
        int2 p = clamp(base + o, int2(0, 0), int2(w, h) - 1);
        float4 s = g_vxRefl.Load(int3(p, 0));
        float2 suv = (float2(p) + 0.5) / float2(w, h);
        int2 dp = clamp(int2(suv * float2(dw, dh)), int2(0, 0), int2(dw, dh) - 1);
        float sd = inDepth.Load(int3(dp, 0)).x;
        float sz = sd > 0.0 ? g_scene[21].z / (sd - g_scene[21].w) : 1e6;
        float bw = (o.x ? f.x : 1.0 - f.x) * (o.y ? f.y : 1.0 - f.y);
        float dz = abs(sz - viewZ) / max(viewZ, 1e-3);
        float wgt = bw * exp2(-dz / 0.03) + 1e-5;
        sum += s * wgt;
        wsum += wgt;
    }
    return sum / wsum;
}
#endif

static const float3 kLuma709 = float3(0.2125, 0.7154, 0.0721);

// Live settings from the plugin (menu / INI). Unbound -> all zero -> Fox's curve, no GI options.
cbuffer cMgsvcsParams : register(b12)
{
    float4 g_giP0;
    float4 g_giP1;   // w > 0.5: AO only on indirect light
    float4 g_giP2;   // x view (1 bounce only, 2 AO only, 3 validate), y bounce saturation, z AO strength, w AO source
    float4 g_giP3;   // x multi-bounce (used by ssilvb_cs), y ambient level (non-sun diffuse scale), w > 0.5: voxel reflections (t23)
    float4 g_toneP0; // GT curve: x max brightness P, y contrast a, z linear start m, w linear length l
    float4 g_toneP1; // GT curve: x black tightness c, y pedestal b; z eye-adaptation factor (0 = off); w curve (0 = Fox TppTonemap, 1 = GT)
    float4 g_shaftP0; // light shafts: x intensity (0 = off / pass did not run), y haze extinction sigma (1/m)
    float4 g_shaftP1; // light shafts: x steps (CS), y fraction of the haze's own extinction applied to the scene
    float4 g_vxP0;    // voxel lighting: x screen-space AO kept while the voxel AO runs (0 = not running: all of it), y 1 = path-traced ambient (gi holds the ambient)
                      // z 1 = t22 holds the atmosphere's fog (atmo_fog_cs.hlsl: hdr x a + rgb), w how much of Fox's own fog stays then
};

// Gran Turismo tone curve, H. Uchimura (Polyphony Digital), "HDR Theory and Practice", CEDEC 2017.
// Toe (power) -> linear section -> exponential shoulder to P. Our code from the published formula.
float3 gt_tonemap(float3 x)
{
    float P = g_toneP0.x;
    float a = g_toneP0.y;
    float m = g_toneP0.z;
    float l = g_toneP0.w;
    float c = g_toneP1.x;
    float b = g_toneP1.y;
    float l0 = ((P - m) * l) / a;
    float S0 = m + l0;
    float S1 = m + a * l0;
    float C2 = (a * P) / max(P - S1, 1e-5);
    float CP = -C2 / P;
    float3 w0 = 1.0 - smoothstep(0.0, m, x);
    float3 w2 = step(m + l0, x);
    float3 w1 = 1.0 - w0 - w2;
    float3 T = m * pow(abs(max(x, 0.0) / m), c) + b;   // m > 0 (caller checks)
    float3 S = P - (P - S1) * exp(CP * (x - S0));
    float3 L = m + a * (x - m);
    return T * w0 + L * w1 + S * w2;
}

// Fox TppTonemap, written in the same multiply-by-mask form so edge cases match.
float3 tpp_tonemap(float3 x, float3 p)
{
    float3 lin = (x <= p.y) ? 1.0 : 0.0;
    float3 shoulder = (p.z + p.y) + (-1.0 / ((x + p.z - p.y) * p.x));
    return shoulder * (1.0 - lin) + x * lin;
}

float4 main(float4 position : SV_Position, float2 clipPos : TEXCOORD0) : SV_Target
{
    float2 uv = (position.xy - 0.5 + (127.0 / 256.0)) * g_sys[2].zw;

    float depth = inDepth.Sample(g_samplerPoint_Clamp, uv).x;
    float viewZ = g_scene[21].z / (depth - g_scene[21].w);

    float3 spec = inLightSpecular.Sample(g_samplerPoint_Wrap, uv).xyz;
    float3 diff = inLightDiffuse.Sample(g_samplerPoint_Wrap, uv).xyz;
    float3 albedo = inAlbedo.Sample(g_samplerLinear_Wrap, uv).xyz;
    float ao = inOcclusion.Sample(g_samplerLinear_Wrap, uv).x;
#if MGSVCS_TONE_GI
    if (g_giP3.w > 0.5 && depth > 0.0)
    {
        // voxel reflections: off-screen / hidden geometry replaces the sky in Fox's reflection (signed change, never below 0)
        spec = max(spec + refl_upsample(uv, viewZ).rgb, 0.0);
    }
#endif
#if MGSVCS_TONE_GI
    if (depth > 0.0 && g_giP2.x < 0.5)
    {
        // rust / growth / barnacles at the sea line: albedo, and the diffuse light relit with the barnacle
        // normals (sun part) and occluded in the crevices (the rest)
        float wSun, wAmb, wSpec;
        WaterlineWeathering(uv, int2(position.xy), viewZ, albedo, wSun, wAmb, wSpec);
        spec *= wSpec;   // a wet film is glossier
        if (wSun != 1.0 || wAmb != 1.0)
        {
            int2 wpx = int2(position.xy);
            float2 wd = g_csDarkness.Load(int3(wpx, 0)).rg;
            float3 wsun = wd.g > 0.5 ? min(g_sunDiffuse.Load(int3(wpx, 0)).rgb * (1.0 - wd.r), diff) : 0.0;
            diff = (diff - wsun) * wAmb + wsun * wSun;
        }
    }
    float4 giAo = depth > 0.0 ? gi_upsample(uv, viewZ) : 0.0;   // intensity already applied in ssilvb_cs
    float3 gi = giAo.rgb;
    // Bounce saturation: artistic boost of the bounce colour at the same brightness (1 = physical).
    float giLum = dot(gi, float3(0.2125, 0.7154, 0.0721));
    gi = max(lerp(giLum.xxx, gi, g_giP2.y), 0.0);

    // AO source: 0 = Fox's/our GTAO input, 1 = visibility bitmask from the GI pass, 2 = both.
    float aoBit = pow(saturate(1.0 - giAo.a), g_giP2.z);
    float aoUse = g_giP2.w < 0.5 ? ao : (g_giP2.w < 1.5 ? aoBit : ao * aoBit);
    // the voxel AO already darkened the ambient (large scale): keep only part of the screen-space AO (contact detail), so
    // corners are not darkened two or three times over
    aoUse = lerp(1.0, aoUse, g_vxP0.x > 0.0 ? g_vxP0.x : 1.0);
    if (g_vxP0.y > 0.5)
    {
        gi *= aoUse;   // path-traced ambient: the voxel gather replaced Fox's ambient, so the contact AO darkens it instead
    }

    // The bounce is already visibility-weighted by the bitmask, so AO does not darken it again
    // (as in Community Shaders' SSGI); AO darkens ambient + lamps (+ sun only if not split off).
    float3 hdr;
    if (g_giP2.x > 1.5 && g_giP2.x < 2.5)
    {
        // AO-only view: the AO that is applied, on a neutral grey surface lit by unit light.
        hdr = aoUse.xxx * 0.5;
    }
    else if (g_giP2.x > 0.5 && g_giP2.x < 1.5)
    {
        // Bounce-only view: exactly the light GI adds to the final image (albedo, fog attenuation,
        // tonemap and grade as in the normal path), with no direct light.
        hdr = gi * albedo;
    }
    else if (g_giP1.w > 0.5)
    {
        int2 spx = int2(position.xy);
        float2 dark = g_csDarkness.Load(int3(spx, 0)).rg;
        float3 sun = dark.g > 0.5 ? g_sunDiffuse.Load(int3(spx, 0)).rgb * (1.0 - dark.r) : 0.0;
        sun = min(sun, diff);
        // Ambient level scales the non-sun diffuse (ambient + lamps) only where the sun split is
        // known (pixel drawn by the redirected sun pass); elsewhere it stays 1 so the sun is never scaled.
        float ambientLevel = dark.g > 0.5 ? g_giP3.y : 1.0;
        hdr = aoUse * spec + (sun + aoUse * (diff - sun) * ambientLevel + gi) * albedo;
    }
    else
    {
        hdr = aoUse * (spec + diff * albedo) + gi * albedo;
    }
    if (g_giP2.x < 0.5 && depth > 0.0)
    {
        // Caustics near rivers and the ocean (water_caustics.hlsli): refracted sun under water modulates
        // Fox's own sun-only light; reflected sun from the waves lights what is above and beside the water.
        int2 cpx = int2(position.xy);
        float2 cdark = g_csDarkness.Load(int3(cpx, 0)).rg;
        float3 csun = cdark.g > 0.5 ? min(g_sunDiffuse.Load(int3(cpx, 0)).rgb * (1.0 - cdark.r), diff) : 0.0;
        hdr += WaterCausticLight(uv, cpx, viewZ, csun) * albedo;
    }
    if (g_shaftP0.x > 0.0 && g_giP2.x < 0.5 && depth > 0.0)
    {
        // Light shafts (sun_shafts_cs.hlsl): sunlight scattered toward the camera by thin haze, added before
        // Fox's fog; the haze also dims what is behind it by a fraction of its own extinction.
        float4 shaft = shaft_upsample(uv, viewZ);
        // g_vxP0.z = 1: t22 is the atmosphere's fog (ADR-0030 extended stage 4: a = transmittance), else the light shafts.
        // One blend, no branch (a branch here doubled this shader's compile time)
        float fogMode = step(0.5, g_vxP0.z);
        hdr = hdr * lerp(lerp(1.0, exp(-g_shaftP0.y * viewZ), g_shaftP1.y), shaft.a, fogMode) + shaft.rgb;
    }
    if (g_giP2.x > 2.5)
    {
        // Validate view (Phase 5 gate): bright magenta where any lighting input or the result is
        // NaN/Inf (exponent bits all set; immune to compiler fast-math), else the image dimmed.
        uint3 e = (asuint(hdr) | asuint(diff) | asuint(spec) | asuint(gi)) & 0x7f800000;
        bool bad = any(e == 0x7f800000);
        hdr = bad ? float3(8.0, 0.0, 8.0) : hdr * 0.35;
    }
#else
    float3 hdr = ao * (spec + diff * albedo);
#endif

    // Volumetric fog: 128 depth slices packed 32 x 4 in one atlas, log-depth indexed.
    float zEnc = saturate(log2(viewZ) * g_scene[25].x) * 127.0;
    float4 fuv = clipPos.xyxy * float4(15.0 / 1024.0, 63.0 / 512.0, 15.0 / 1024.0, 63.0 / 512.0)
        + float4(1.0 / 64.0, 1.0 / 8.0, 1.0 / 64.0, 1.0 / 8.0);
    float2 zInt = floor(float2(zEnc, min(max(zEnc + 1.0, 0.0), 127.0)));
    float2 zSlice = zInt / 32.0;
    float4 layer = float4(frac(zSlice.x) * 32.0, floor(zSlice.x), frac(zSlice.y) * 32.0, floor(zSlice.y));
    fuv += layer * float4(1.0 / 32.0, 0.25, 1.0 / 32.0, 0.25);
    float zBlend = frac(zEnc);
    float4 f0 = g_tex_fog.Sample(g_samplerLinear_Clamp, fuv.xy);
    float4 f1 = g_tex_fog.Sample(g_samplerLinear_Clamp, fuv.zw);
    float4 fog = f0 * (1.0 - zBlend) + f1 * zBlend;
    fog.rgb *= g_scene[25].y;
#if MGSVCS_TONE_GI
    {
        float keep = lerp(1.0, saturate(g_vxP0.w), step(0.5, g_vxP0.z));   // our fog replaces part of Fox's
        fog.a = lerp(1.0, fog.a, keep);
        fog.rgb *= keep;
    }
#endif
#if MGSVCS_TONE_GI
    hdr = g_giP2.x > 0.5 ? hdr * fog.a : hdr * fog.a + fog.rgb;   // view: no fog in-scatter
#else
    hdr = hdr * fog.a + fog.rgb;
#endif

    float lum = dot(hdr, kLuma709) * (1.0 / 32.0);
    float alpha = lum * rsqrt(max(lum, 1.0 / 512.0));
    // Slower eye adaptation (plugin, [exposure]): darken by how far Fox's exposure rose above its slow average. AFTER alpha, so
    // Fox's exposure meter (alpha = HDR luminance) still sees the vanilla image and does not push the exposure back up.
    if (g_toneP1.z > 0.0)
    {
        hdr *= g_toneP1.z;
    }

    float3 p = g_mat[0].xyz;
    bool gt = g_toneP1.w > 0.5 && g_toneP0.x > 0.0 && g_toneP0.z > 0.0;
    float3 rgb = gt ? gt_tonemap(hdr) : tpp_tonemap(hdr, p);

    if (MGSVCS_TONE_HUE > 0.0)
    {
        // Hue-preserving shoulder: run the same curve on the brightest channel and scale
        // all three by the same factor, so a bright orange stays orange instead of
        // sliding toward yellow/white. Mid-tones below T are untouched either way.
        float m = max(max(hdr.r, hdr.g), hdr.b);
        if (m > p.y)
        {
            float3 huePreserved = hdr * ((gt ? gt_tonemap(m.xxx) : tpp_tonemap(m.xxx, p)).x / m);
            rgb = lerp(rgb, huePreserved, MGSVCS_TONE_HUE);
        }
    }

#if MGSVCS_TONE_DEBUG
    // Debug: magenta = pixel reached Fox's shoulder (max channel above T);
    // cyan = an output channel is within 1% of white (would clip in 8-bit).
    float mx = max(max(hdr.r, hdr.g), hdr.b);
    if (max(max(rgb.r, rgb.g), rgb.b) >= 0.99)
    {
        rgb = lerp(rgb, float3(0.0, 1.0, 1.0), 0.6);
    }
    else if (mx > p.y)
    {
        rgb = lerp(rgb, float3(1.0, 0.0, 1.0), 0.5);
    }

    // Parameter readout as bars in the top-right corner, measurable from a screenshot.
    // Black panel; each row has a red tick at value 1.0 (256 px from the left edge), so
    // value = bar length / tick distance, whatever the screenshot scale.
    //   row 0 white  = T (end of the linear part)
    //   row 1 yellow = T + b (asymptote: brightest value the curve can output)
    //   row 2 green  = a * b * b (1.0 means the shoulder joins the line smoothly)
    float2 screen = 1.0 / g_sys[2].zw;
    float2 q = position.xy - float2(screen.x - 560.0, 24.0);
    if (q.x >= 0.0 && q.x < 540.0 && q.y >= 0.0 && q.y < 84.0)
    {
        float row = floor(q.y / 28.0);
        float inRow = q.y - row * 28.0;
        float x = q.x - 10.0;
        float values[3] = { p.y, p.y + p.z, p.x * p.z * p.z };
        float3 colours[3] = { float3(1.0, 1.0, 1.0), float3(1.0, 1.0, 0.0), float3(0.0, 1.0, 0.0) };
        float v = values[(int)row];
        rgb = float3(0.0, 0.0, 0.0);
        if (inRow >= 6.0 && inRow < 22.0 && x >= 0.0 && x < min(v, 2.0) * 256.0)
        {
            rgb = colours[(int)row];
        }
        if (abs(x - 256.0) < 1.5)
        {
            rgb = float3(1.0, 0.0, 0.0);
        }
    }
#endif

    return float4(rgb, alpha);
}
