// Ray-traced ambient occlusion / sky visibility against the voxel world (ADR-0038 step 3, ADR-0039 step 2). PER-FRAME, no history.
// Half-res, one thread per pixel: AO_RAYS rays in the cosine hemisphere around the world-space normal are traced through the
// four-level density volume (voxel_trace.hlsli): near the camera at 0.25 m, out to 256 m at 2 m cells, coarser along long rays.
// Visibility = mean transmittance, then strength and contrast power. Output: half-res R16F visibility (1 = open).
//
// Bindings: t0 depth, t1 Fox G-buffer normal, t5 density (3D, levels stacked), s0 linear clamp, u0 half-res visibility,
//           b2 cPSScene (deferred-style: rows 8..10 = inverse view, [20] eye), b12 (x strength, y reach m, z power, w absorption k),
//           b13 sizes.
#include "voxel_gi.hlsli"
#include "voxel_trace.hlsli"

#define AO_RAYS 16

cbuffer cPSScene : register(b2)
{
    float4 g_scene[30];
};
cbuffer cMgsvcsAo : register(b12)
{
    float4 g_ao;   // x strength, y reach (m), z contrast power, w absorption
};
cbuffer cMgsvcsGi : register(b13)
{
    float4 g_size;   // x,y half-res size, z,w full-res size
};

Texture2D<float> g_depth : register(t0);
Texture2D g_normal : register(t1);
Texture3D<float> g_dens : register(t5);
SamplerState g_lin : register(s0);
RWTexture2D<float> g_out : register(u0);

static const float kPi = 3.14159265;

float Ign(float2 p)
{
    return frac(52.9829189 * frac(dot(p, float2(0.06711056, 0.00583715))));
}

[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
    if (any(id.xy >= uint2(g_size.xy)))
    {
        return;
    }
    int2 px = clamp(int2(id.xy) * 2 + 1, int2(0, 0), int2(g_size.zw) - 1);
    float d = g_depth.Load(int3(px, 0));
    float vis = 1.0;
    if (d > 0.0 && g_ao.x > 0.0)
    {
        float4 proj = g_scene[21];
        float vz = proj.z / (d - proj.w);
        float2 clip = float2((px.x + 0.5) / g_size.z * 2.0 - 1.0, 1.0 - (px.y + 0.5) / g_size.w * 2.0);
        float3 v = float3((clip - g_scene[28].xy) * proj.xy * vz, vz);
        float3 world = float3(dot(g_scene[8].xyz, v) + g_scene[8].w, dot(g_scene[9].xyz, v) + g_scene[9].w,
            dot(g_scene[10].xyz, v) + g_scene[10].w);
        float3 enc = g_normal.Load(int3(px, 0)).xyz;
        float2 nxy = enc.xy * 2.0 - 1.0;
        float nz = 2.0 * enc.z * enc.z - 1.0;
        float k = 1.0 - nz * nz;
        float2 n2 = (k * nxy) * rsqrt(max(dot(nxy, nxy) * k, 1e-12));
        float3 nv = float3(n2, nz);
        float3 N = normalize(float3(dot(g_scene[8].xyz, nv), dot(g_scene[9].xyz, nv), dot(g_scene[10].xyz, nv)));
        float3 eye = g_scene[20].xyz;
        float reach = max(g_ao.y, 1.0);
        float3 up = abs(N.y) < 0.95 ? float3(0.0, 1.0, 0.0) : float3(1.0, 0.0, 0.0);
        float3 T = normalize(cross(up, N));
        float3 B = cross(N, T);
        float jitter = Ign(float2(id.xy));
        float3 start = world + N * (VgCellAt(eye, world) * 0.75);   // leave the surface's own voxel
        float sum = 0.0;
        [loop]
        for (int i = 0; i < AO_RAYS; ++i)
        {
            float u1 = (i + 0.5) / AO_RAYS;
            float u2 = frac(i * 0.61803399 + jitter);
            float r = sqrt(u1);
            float3 dir = normalize(T * (r * cos(2.0 * kPi * u2)) + B * (r * sin(2.0 * kPi * u2)) + N * sqrt(1.0 - u1));
            sum += VgTransmittance(g_dens, g_lin, eye, start, dir, reach, frac(jitter * 7.0 + i * 0.37), g_ao.w, true);
        }
        vis = sum / AO_RAYS;
        // far away the voxels (2 .. 8 m) are as big as the reach itself: every surface finds a "blocker" in its own neighbouring
        // cells and distant cliffs went black. Fade the AO out as the cell grows past ~1/3 of the reach.
        float cellHere = VgCellAt(eye, world);
        float fade = saturate((reach * 0.375 - cellHere) / (reach * 0.25));
        vis = lerp(1.0, pow(saturate(vis), g_ao.z), saturate(g_ao.x) * fade);
    }
    g_out[id.xy] = (vis >= 0.0 && vis <= 1.0) ? vis : 1.0;   // never NaN / Inf
}
