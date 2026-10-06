// Spray particles, vertex shader (ADR-0031): 6 vertices per particle (two triangles), no vertex buffer
// (SV_VertexID). Dead particles collapse to nothing.
//   droplets (kind 0): a clump of drops, the quad stretched along its motion on screen (what the eye / a camera
//                      sees of fast drops in 1/30 s), small and opaque-ish
//   mist (kind 1):     a camera-facing puff that grows as it spreads, faint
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
    float4 seed : TEXCOORD2;    // x particle hash, y view depth, z kind, w stretch (length / width)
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
    float kind = p.info.x;
    float scale = max(p.info.y, 1.0);
    float rnd = frac(float(i) * 0.618034);
    // camera axes in world: rows of the view rotation (VS cVSScene holds the view)
    float3 right = g_view[0].xyz;
    float3 up = g_view[1].xyz;
    float3 fwd = g_view[2].xyz;
    float3 axisA = right;
    float3 axisB = up;
    float halfA, halfB;
    float alpha;
    if (kind < 0.5)
    {
        // droplet clump: stretched along the velocity seen across the view (motion over ~1/30 s)
        float3 v = p.velMax.xyz;
        float3 vs = v - fwd * dot(v, fwd);
        float vl = length(vs);
        float3 along = vl > 1e-3 ? vs / vl : up;
        axisB = along;
        axisA = normalize(cross(fwd, along));
        float w = (0.07 + 0.06 * rnd) * scale * (1.0 + age * 0.6);
        halfA = w;
        halfB = w + vl * 0.035;
        alpha = saturate(age * 12.0) * saturate((1.0 - age) * 3.0);
    }
    else
    {
        // mist: grows from the burst to about a metre while it thins out
        float s = (0.25 + 1.0 * sqrt(age)) * (0.7 + 0.6 * rnd) * min(scale, 2.0);
        halfA = s;
        halfB = s;
        alpha = saturate(age * 6.0) * saturate((1.0 - age) * 1.6) * 0.5;
    }
    float3 wp = p.posLife.xyz + axisA * (k.x * halfA) + axisB * (k.y * halfB);
    float4 q = float4(wp, 1.0);
    o.pos = life > 0.0 ? float4(dot(g_pv[0], q), dot(g_pv[1], q), dot(g_pv[2], q), dot(g_pv[3], q)) : float4(0, 0, -1, 1);
    o.uv = k;
    o.world = float4(wp, alpha);
    o.seed = float4(frac(float(i) * 0.7548777 + p.info.z), o.pos.w, kind, halfB / max(halfA, 1e-3));
    return o;
}
