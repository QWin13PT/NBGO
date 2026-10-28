// ADR-0064 (probe GI, in game, first visible version): the probes' light for every pixel, at Fox's ambient pass (right after its
// BilateralUpscale2x2, before any lamp or the sun). Full resolution, one thread per pixel: the pixel's world position and Fox's
// G-buffer normal, then the probe field (probe_gi.hlsli PgField: 8 probes per cascade, Chebyshev visibility, cascades faded
// into each other). Output rgb = irradiance (Fox's diffuse-light units) x strength, a = coverage (0 where no probe reaches).
// The plugin then draws it over Fox's ambient (probe_apply_ps.hlsl: Fox x (1 - a) + rgb x a) and the combine reads a (no
// screen-space AO and no screen-space / voxel bounce where the probes hold the light).
// b2 cPSScene (Fox's, at that pass), b12 cProbeGi, b13 sizes (z, w full res); t0 depth, t1 Fox G-buffer normal, t2..t4 probes.
#include "voxel_gi.hlsli"
#include "probe_gi.hlsli"

cbuffer cPSScene : register(b2)
{
    float4 g_scene[30];
};
cbuffer cMgsvcsGi : register(b13)
{
    float4 g_size;   // x,y half-res size, z,w full-res size
};
Texture2D<float> g_depth : register(t0);
Texture2D g_normal : register(t1);
RWTexture2D<float4> g_out : register(u0);

[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
    if (any(id.xy >= uint2(g_size.zw)))
    {
        return;
    }
    const int2 px = int2(id.xy);
    const float d = g_depth.Load(int3(px, 0));
    float4 o = float4(0.0, 0.0, 0.0, 0.0);
    if (d > 0.0)
    {
        const float4 proj = g_scene[21];
        const float vz = proj.z / (d - proj.w);
        const float2 clip = float2((px.x + 0.5) / g_size.z * 2.0 - 1.0, 1.0 - (px.y + 0.5) / g_size.w * 2.0);
        const float3 v = float3((clip - g_scene[28].xy) * proj.xy * vz, vz);
        const float3 world = float3(dot(g_scene[8].xyz, v) + g_scene[8].w, dot(g_scene[9].xyz, v) + g_scene[9].w,
            dot(g_scene[10].xyz, v) + g_scene[10].w);
        // Fox's normal encoding (as voxel_nf_cs.hlsl)
        const float3 enc = g_normal.Load(int3(px, 0)).xyz;
        const float2 nxy = enc.xy * 2.0 - 1.0;
        const float nz = 2.0 * enc.z * enc.z - 1.0;
        const float k = 1.0 - nz * nz;
        const float2 n2 = (k * nxy) * rsqrt(max(dot(nxy, nxy) * k, 1e-12));
        const float3 nv = float3(n2, nz);
        const float3 N = normalize(float3(dot(g_scene[8].xyz, nv), dot(g_scene[9].xyz, nv), dot(g_scene[10].xyz, nv)) + 1e-6);
        const float3 toEye = normalize(g_scene[20].xyz - world + 1e-6);
        float cov;
        const float3 E = PgField(world, N, toEye, cov);
        o = all(E == E) ? float4(max(E, 0.0) * g_pgK.w, cov) : float4(0.0, 0.0, 0.0, 0.0);
    }
    g_out[px] = o;
}
