// Spray particles, vertex shader (ADR-0031): 6 vertices per particle (two triangles), camera-facing quad that
// grows as the spray spreads. No vertex buffer (SV_VertexID). Dead particles collapse to nothing.
// b2 = Fox cVSScene (VS: rows 8..10 = view, world -> camera), t0 = particles.
#include "water_spray.hlsli"

cbuffer cVSScene : register(b2)
{
    float4 g_pv[4];
    float4 g_proj[4];
    float4 g_view[4];
    float4 g_shadowProj[4];
    float4 g_shadowProj2[4];
    float4 g_eyepos;
};

StructuredBuffer<SprayParticle> g_spray : register(t0);

struct SprayVsOut
{
    float4 pos : SV_Position;
    float2 uv : TEXCOORD0;
    float4 world : TEXCOORD1;   // xyz world, w alpha (life fade)
    float2 seed : TEXCOORD2;    // x particle id hash, y view depth
};

SprayVsOut main(uint vid : SV_VertexID)
{
    SprayVsOut o;
    uint i = vid / 6u;
    uint c = vid % 6u;
    SprayParticle p = g_spray[i];
    const float2 corners[6] = { float2(-1, -1), float2(1, -1), float2(1, 1), float2(-1, -1), float2(1, 1), float2(-1, 1) };
    float2 k = corners[c];
    float life = p.posLife.w;
    float maxLife = max(p.velMax.w, 0.01);
    float age = saturate(1.0 - life / maxLife);
    // camera axes in world: rows of the view rotation (VS cVSScene holds the view)
    float3 right = g_view[0].xyz;
    float3 up = g_view[1].xyz;
    float size = (0.18 + age * 0.9) * (0.7 + 0.6 * frac(float(i) * 0.618));
    float3 wp = p.posLife.xyz + (right * k.x + up * k.y) * size;
    float4 q = float4(wp, 1.0);
    o.pos = life > 0.0 ? float4(dot(g_pv[0], q), dot(g_pv[1], q), dot(g_pv[2], q), dot(g_pv[3], q)) : float4(0, 0, -1, 1);
    o.uv = k;
    // fade in fast (thrown up), out slowly (thinning mist)
    float alpha = saturate(age * 8.0) * saturate((1.0 - age) * 2.5);
    o.world = float4(wp, alpha);
    o.seed = float2(frac(float(i) * 0.7548777), o.pos.w);
    return o;
}
