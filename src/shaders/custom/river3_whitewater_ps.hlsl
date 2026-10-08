// River v3 whitewater layer (ADR-0037): Fox's river overlay pixel shader (Prim_TppPrimRiverOlHnm_ps, e6fc5fe20701a7cc), ported line
// by line from its annotated disassembly (analysis/raw/mgsvcs_asm_e6fc5fe20701a7cc.txt). Fox draws it on the same meshes as the river
// surface (VS 7764cb7bf24c6b10): its own whitewater texture (t0) where an authored mask (t5) says, and on the waterfall sheets.
// With MGSVCS_RIVER_V3 = 0 it must reproduce Fox's frame exactly (tests/emu/run_river3_surface.bat). With MGSVCS_RIVER_V3 = 1 the
// authored patches on FLAT water fade out inside the river v3 window (human 2026-10-09: "only some rocks show splashes: remove them
// from Fox and do the same splashes procedurally at every obstacle"): river3_surface_ps.hlsl draws Fox's whitewater texture there
// wherever river v3's impact foam is. Steep sheets (waterfalls) and water beyond the window stay exactly Fox's.
#ifndef MGSVCS_RIVER_V3
#define MGSVCS_RIVER_V3 0
#endif
#define RIVER_NO_TERRAIN
#define RIVER_NO_MAP
#include "water_common.hlsli"
#include "river_common.hlsli"

Texture2D g_olBase : register(t0);       // inBaseTexture: whitewater colour + alpha
Texture2D g_olNormal : register(t1);     // inNormalTexture (wy = normal xy)
TextureCube g_olCube : register(t2);     // inCubeMap
Texture2D g_olMask : register(t5);       // inMaskTexture (g = where the whitewater goes)
Texture2D g_olFog : register(t12);
Texture2D g_olDepth : register(t13);
Texture2D g_olShadow : register(t14);

struct RiverIn
{
    float4 color : COLOR0;
    float4 pos : SV_Position;
    float2 uv0 : TEXCOORD0;
    float2 uv1 : TEXCOORD5;
    float3 t1 : TEXCOORD1;
    float4 shadow : TEXCOORD2;
    float4 t3 : TEXCOORD3;
    float3 world : TEXCOORD4;
    float3 tbn0 : TEXCOORD6;
    float3 tbn1 : TEXCOORD7;
    float3 tbn2 : TEXCOORD8;
};

float3 OlDecode(float3 c)   // GammaDecodeIshiyama
{
    return c * 0.015996 + c * c * 0.668276 + c * c * c * 0.317465;
}

float3 OlNormalSample(float2 uv)
{
    float2 t = g_olNormal.Sample(g_samplerLinearWrap, uv).wy * 2.0 - 1.0;
    float z = saturate(1.0 - t.x * t.x - t.y * t.y) + 0.0001;
    return float3(t, z * rsqrt(z));
}

float OlPow5(float x)   // (1 - x)^5 the way Fox writes it
{
    float y = 1.0 - x;
    float w = y;
    y = y * y;
    y = y * y;
    return y * w;
}

float4 main(RiverIn i) : SV_Target0
{
    float2 pixel = i.pos.xy - 0.5;
    float viewZ = i.t1.z;
    float2 uv0 = i.uv0;
    float2 uv1 = i.uv1;
    float4 off = g_mat[0];
    float transparency = g_mat[1].x;
    float reflectionRate = g_mat[1].z;
    float shadowRate = g_mat[2].x;
    float3 weatherColor = g_mat[7].xyz;

    // ---- sun shadow with Fox's distance correction
    float shadowTerm = WFoxSunShadow(g_olShadow, i.shadow.xyz, viewZ);
    float correction = saturate(1.0 - shadowRate + (viewZ - 30.0) / 40.0);
    float shadow = correction + shadowTerm * (1.0 - correction);

    float3 L = g_objLocal[0].xyz;
    float3 sunColor = g_exposure.z * g_objLocal[1].xyz;

    // ---- normal: two scrolling layers (no ripple texture in this variant)
    float3 n0 = OlNormalSample(off.xy + g_mat[6].x * uv0);
    float3 n1 = OlNormalSample(off.zw + g_mat[6].y * uv0 * 0.97);
    float3 ln = normalize(n0 + n1);
    float3 N = ln.x * i.tbn0 + ln.y * i.tbn1 + ln.z * i.tbn2;

    // ---- reflection, sun
    float3 E = normalize(i.world - g_eyepos.xyz);
    float EN = saturate(dot(-E, N));
    float fresnel = 0.05 + 0.95 * OlPow5(EN);
    float3 R = E - 2.0 * dot(E, N) * N;
    float3 cube = OlDecode(g_olCube.Sample(g_samplerLinearWrap, R).rgb);
    cube *= max(saturate(1.0 / (g_exposure.z * 10000.0)), 0.45);
    float3 sunTint;
    sunTint.x = sunColor.x + (sunColor.z - sunColor.x) * 0.6;
    sunTint.y = sunColor.y + (sunColor.z - sunColor.y) * 0.8;
    sunTint.z = sunColor.z;
    sunTint = saturate(max(sunTint, float3(0.2, 0.2, 0.3)));
    cube = weatherColor * (cube * sunTint);

    float NL = saturate(dot(N, L));
    float fresnelD = 0.3 + 0.7 * OlPow5(NL);
    float3 diffuse = shadow * (NL * sunColor) * (1.0 - fresnelD);
    float3 Ns = normalize(N * float3(4.0, 1.0, 4.0));
    float NLs = saturate(dot(Ns, L));
    float fresnelS = 0.3 + 0.7 * OlPow5(NLs);
    float3 H = normalize(L - E);
    float NH = max(dot(Ns, H), 0.0);
    float3 sunSpec = fresnelS * (shadow * (exp2(log2(NH) * 512.0) * sunColor));
    float3 ambient = (g_exposure.z * (g_light[1].xyz + N.y * g_light[0].xyz)) * g_mat[4].xyz;

    // ---- whitewater texture where the authored mask says
    float2 pickUV = uv1 + (g_mat[5].y * 0.04) * float2(ln.x, ln.z);
    float2 bUV = uv0 + (g_mat[1].w * 4.0) * float2(ln.x, ln.z);
    float4 tc0 = g_olBase.Sample(g_samplerLinearWrap, off.xy + g_mat[6].x * bUV);
    float4 tc1 = g_olBase.Sample(g_samplerLinearWrap, off.zw + g_mat[6].y * bUV);
    float mask = g_olMask.Sample(g_samplerLinearWrap, pickUV).y;
    float maskRate = saturate(tc1.a + tc0.a) * mask;
    float3 colour = OlDecode((1.0 - tc1.a) * tc0.rgb + tc1.a * tc1.rgb);
    float4 tinted = i.color * float4(colour, maskRate);

    // ---- compose
    float shadowFactor = saturate(1.0 - fresnel + shadow);
    float3 lit = (ambient + shadowFactor * diffuse) * tinted.rgb;
    float3 baseLight = lit + transparency * (0.0 - lit);
    float3 specular = reflectionRate * (shadowFactor * (fresnel * cube)) + sunSpec;
    float3 col = baseLight + specular;

    // ---- fog, gamma, soft depth blend
    float4 fog = WFoxFog(g_olFog, pixel, viewZ);
    float blendMask = g_objLocal[3].y < 0.0 ? 1.0 : 0.0;
    float fogAlpha = 1.0 - (1.0 - fog.a) * blendMask;
    float3 fogged = fog.rgb + fog.a * col;
    fogged += blendMask * (col - fogged);
    float alpha = fogAlpha * tinted.a;
    fogged = WFoxGammaEncode(fogged);

    float2 suvRaw = (pixel + 0.496094) * g_renderBuffer.zw;
    float2 dRaw = g_olDepth.SampleLevel(g_samplerPointClamp, suvRaw, 0).xy;
    float sceneZ = g_projParam.z / (dRaw.x - g_projParam.w);
    float db = g_objLocal[2].x;
    float zb0 = saturate(db * (sceneZ - viewZ));
    float b0 = 1.0 - pow(1.0 - zb0, 3.0);
    float a0 = b0 * alpha;
#if MGSVCS_RIVER_V3
    {
        // authored whitewater on flat water is replaced by river v3's own (at every obstacle) inside its window
        float3 eyeW = FoxEye();
        float win = saturate((60.0 - max(abs(i.world.x - eyeW.x), abs(i.world.z - eyeW.z))) / 8.0);
        float flat = smoothstep(0.55, 0.75, normalize(i.tbn2).y);
        a0 *= 1.0 - flat * win * r9.x;
    }
#endif
    return float4(fogged * a0, a0);
}
