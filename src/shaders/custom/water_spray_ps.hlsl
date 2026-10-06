// Spray particles, pixel shader (ADR-0031): a soft, broken-up puff of droplets. Drawn inside Fox's ocean draw
// state (same cbuffers as our ocean PS): sun direction / colour, VolFog, TppTonemap + gamma, scene depth.
// Light: droplets scatter strongly forward (Henyey-Greenstein g = 0.8: spray glows when backlit by the sun)
// plus skylight; soft-particle fade against the scene depth. Premultiplied alpha (Fox's water blend).
#include "water_common.hlsli"

Texture2D g_sprayFog : register(t12);     // Fox VolFog atlas (as the ocean PS)
Texture2D g_sprayDepth : register(t13);   // Fox scene depth

struct SprayVsOut
{
    float4 pos : SV_Position;
    float2 uv : TEXCOORD0;
    float4 world : TEXCOORD1;
    float2 seed : TEXCOORD2;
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

float4 main(SprayVsOut i) : SV_Target
{
    float r = length(i.uv);
    if (r >= 1.0 || i.world.w <= 0.0)
    {
        discard;
    }
    // puff shape broken into droplet clusters (per-particle offset so no two look alike)
    float2 nuv = i.uv * 2.2 + i.seed.x * 37.0;
    float n = SprayNoise(nuv) * 0.6 + SprayNoise(nuv * 2.7 + 5.0) * 0.4;
    float density = saturate((1.0 - r * r) * 1.4) * saturate(n * 1.8 - 0.35);
    // soft particle: fade where the puff meets geometry or the water
    float2 pixel = i.pos.xy - 0.5;
    float2 suv = (pixel + 0.5) * g_renderBuffer.zw;
    float sceneD = g_sprayDepth.SampleLevel(g_samplerPointClamp, suv, 0).x;
    float sceneZ = sceneD > 0.0 ? WViewZFromDepth(sceneD) : 1e6;
    float soft = saturate((sceneZ - i.seed.y) / 0.6);
    float alpha = density * i.world.w * soft * 0.55;
    if (alpha <= 0.002)
    {
        discard;
    }
    // light: sun (forward-scattering droplets) + sky
    float3 L = normalize(g_objLocal[0].xyz);
    float3 V = normalize(g_eyepos.xyz - i.world.xyz);
    float3 sunColor = g_exposure.z * g_mat[7].xyz;
    float g = 0.8;
    float cosT = dot(-V, L);
    float hg = (1.0 - g * g) / pow(max(1.0 + g * g - 2.0 * g * cosT, 1e-4), 1.5) / (4.0 * 3.14159265);
    float3 col = sunColor * (0.35 + hg * 2.5) + sunColor * 0.35 * float3(0.75, 0.9, 1.15);
    // Fox's fog + tonemap + gamma, premultiplied
    float4 fog = WFoxFog(g_sprayFog, pixel, i.seed.y);
    col = fog.rgb + col * fog.a;
    col = WTppTonemap(col, g_mat[4].xyz);
    col = WFoxGammaEncode(saturate(col));
    return float4(col * alpha, alpha);
}
