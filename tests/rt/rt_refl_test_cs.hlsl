// RT stage R1 offline test: the reflection ray direction the game uses (src/shaders/custom/rt_refl.hlsli, shared with
// rt_vis_cs.hlsl) traced on a synthetic scene (tests/rt/rt_refl_scene.py: a floor, coloured blocks, a tower above the view).
// The floor's roughness rises across the screen in five bands (0, 0.1, 0.2, 0.35, 0.5); g_rays rays per pixel (1 = the game).
// Output per pixel: a block shows its own colour (a primary ray), the floor shows dark water + what the reflection ray sees
// (a block's colour by object, the sky gradient on a miss) by a fresnel-like weight; a = hit share.
// Same bindings as rt_sky_cs.hlsl, so tests/rt/rt_proto.cpp runs it (tests/rt/run_rt_refl.bat). Compiled with dxc cs_6_5.
#include "../../src/shaders/custom/rt_refl.hlsli"

RaytracingAccelerationStructure g_scene : register(t0);
StructuredBuffer<float3> g_pos : register(t1);    // pixel position, relative to the eye (0 = sky)
StructuredBuffer<float3> g_nrm : register(t2);    // shading normal
StructuredBuffer<float3> g_gnrm : register(t3);   // geometric normal
RWStructuredBuffer<float4> g_out : register(u0);

cbuffer Params : register(b0)
{
    uint g_w;
    uint g_h;
    uint g_rays;
    uint g_seed;
    float4 g_sh[9];
};

float IGN(float2 p)
{
    return frac(52.9829189 * frac(dot(p, float2(0.06711056, 0.00583715))));
}

float3 SkyColour(float3 d)
{
    return lerp(float3(0.78, 0.84, 0.92), float3(0.25, 0.45, 0.85), saturate(d.y * 2.5));
}

[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
    if (id.x >= g_w || id.y >= g_h)
    {
        return;
    }
    uint i = id.y * g_w + id.x;
    float3 P = g_pos[i];
    float dist = length(P);
    if (dist <= 0.0)
    {
        g_out[i] = float4(SkyColour(normalize(float3(0.0, 0.3, 1.0))), -1.0);   // a sky pixel of the view itself
        return;
    }
    float3 n = g_nrm[i];
    float3 gn = g_gnrm[i];
    // what the pixel itself is (a primary ray): a block shows its own colour, only the floor (the "water") shows its reflection
    {
        RayDesc pr;
        pr.Origin = 0.0;
        pr.Direction = P / dist;
        pr.TMin = 0.01;
        pr.TMax = dist + 0.05;
        RayQuery<RAY_FLAG_FORCE_OPAQUE> qp;
        qp.TraceRayInline(g_scene, RAY_FLAG_NONE, 0xFF, pr);
        qp.Proceed();
        if (qp.CommittedStatus() == COMMITTED_TRIANGLE_HIT && qp.CommittedPrimitiveIndex() >= 2u)
        {
            uint prim = qp.CommittedPrimitiveIndex();
            uint obj = (prim - 2u) / 12u;
            uint face = ((prim - 2u) % 12u) / 2u;
            g_out[i] = float4(frac(float3(obj * 0.618 + 0.1, obj * 0.317 + 0.2, obj * 0.71 + 0.5)) * (0.65 + 0.07 * face), -1.0);
            return;
        }
    }
    const float bands[5] = { 0.0, 0.1, 0.2, 0.35, 0.5 };
    float rough = bands[min(id.x * 5u / g_w, 4u)];
    float3 V = P / dist;
    float3 sum = 0.0;
    float hits = 0.0;
    for (uint r = 0; r < max(g_rays, 1u); ++r)
    {
        float2 u = float2(IGN(float2(id.xy) + r * 17.0), IGN(float2(id.xy) + float2(23.0, 71.0) + r * 29.0));
        float3 d = ReflRayDir(V, n, gn, rough, u);
        RayDesc ray;
        ray.Origin = P + gn * (0.005 + 0.001 * dist);
        ray.Direction = d;
        ray.TMin = 0.02 + 0.002 * dist;
        ray.TMax = 1e5;
        RayQuery<RAY_FLAG_FORCE_OPAQUE> q;
        q.TraceRayInline(g_scene, RAY_FLAG_NONE, 0xFF, ray);
        q.Proceed();
        if (q.CommittedStatus() == COMMITTED_TRIANGLE_HIT)
        {
            uint prim = q.CommittedPrimitiveIndex();
            uint obj = prim < 2u ? 99u : (prim - 2u) / 12u;   // 0, 1 = the floor; then 12 triangles per block
            float3 col = obj == 99u ? float3(0.4, 0.4, 0.4) : frac(float3(obj * 0.618 + 0.1, obj * 0.317 + 0.2, obj * 0.71 + 0.5));
            uint face = ((prim - 2u) % 12u) / 2u;   // a little shading per face so the blocks read as solids
            sum += col * (0.65 + 0.07 * face);
            hits += 1.0;
        }
        else
        {
            sum += SkyColour(d);
        }
    }
    // the floor: dark water with the reflection through a fresnel-like weight (more at grazing angles)
    float fr = 0.25 + 0.75 * pow(1.0 - saturate(dot(-V, n)), 3.0);
    g_out[i] = float4(lerp(float3(0.05, 0.08, 0.10), sum / max(g_rays, 1u), fr), hits / max(g_rays, 1u));
}
