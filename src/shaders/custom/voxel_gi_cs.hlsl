// RTGI gather (ADR-0039 step 5), CONE TRACING version (human 2026-10-09: random rays left grain and blotches when a small bright
// patch lights a dark room). Half res, one thread per pixel, deterministic: 6 cones of 60 degrees around the world-space normal
// (VXGI layout: one along the normal, five tilted 60 degrees, weights pi/4 and 3pi/20). Each cone marches through the voxel
// density (coarser levels as it widens) and composites front to back the light of the lit grid (voxel_light_cs.hlsl /
// voxel_bounce_cs.hlsl), read smoothly from the 8 nearest cells. The levels are the prefiltered pyramid, so no noise and no history.
// Result = incoming light in Fox's diffuse-light units (E / pi) x intensity.
//
// t0 depth, t1 Fox G-buffer normal, t5 density (3D, stacked), t6 lit grid (raw), s0 linear clamp, u0 half-res RGBA16F,
// b2 cPSScene (deferred style), b12 (x intensity, y reach m, z path-traced ambient flag, w screen-space GI share used by the merge), b13 sizes.
// PATH-TRACED AMBIENT (g_vgi.z > 0.5, ADR-0039 voxel path tracing): Fox's ambient is switched off at its sky light pass and this gather
// is the whole ambient: what a cone does not hit (escape, or the reach) is Fox's sky light for that direction (t9 sky map, b10 its
// cPSObject), weighted by the cone's remaining transmittance.
#include "voxel_gi.hlsli"
#include "voxel_trace.hlsli"
#include "voxel_rad.hlsli"

cbuffer cPSScene : register(b2)
{
    float4 g_scene[30];
};
cbuffer cMgsvcsVgi : register(b12)
{
    float4 g_vgi;   // x intensity, y reach (m), w screen-space GI share
};
cbuffer cSkyObject : register(b10)
{
    float4 g_skyObj[13];   // Fox's cPSObject at SkyLight_Encode: [9].zw sky map rect scale
};
Texture2D g_skyMap : register(t9);
cbuffer cMgsvcsGi : register(b13)
{
    float4 g_size;   // x,y half-res size, z,w full-res size
};

Texture2D<float> g_depth : register(t0);
Texture2D g_normal : register(t1);
Texture3D<float> g_dens : register(t5);
ByteAddressBuffer g_lit : register(t6);
SamplerState g_lin : register(s0);
RWTexture2D<float4> g_out : register(u0);

static const float kPi = 3.14159265;
static const float kConeTan = 0.577;   // tan(30 deg): 60 degree cones

// Fox's sky light for a surface facing world direction d (its SkyLight_Encode lookup takes a view-space normal)
float3 FoxSky(float3 d)
{
    float3 v = float3(g_scene[8].x * d.x + g_scene[9].x * d.y + g_scene[10].x * d.z,
        g_scene[8].y * d.x + g_scene[9].y * d.y + g_scene[10].y * d.z,
        g_scene[8].z * d.x + g_scene[9].z * d.y + g_scene[10].z * d.z);
    float r = sqrt(saturate(0.5 * v.z + 0.5));
    float l = length(v.xy);
    float2 dir = l > 1e-6 ? v.xy / l : float2(1.0, 0.0);
    float2 uv = (-dir * r * 0.40625 + 0.5) * g_skyObj[9].zw;
    return g_skyMap.SampleLevel(g_lin, uv, 0).xyz;
}

float3 TraceCone(float3 eye, float3 p0, float3 dir, float reach, float startCell)
{
    float T = 1.0;
    float3 L = 0.0;
    float t = startCell;
    [loop]
    for (int s = 0; s < 40 && t < reach && T > 0.03; ++s)
    {
        float r = max(startCell * 0.5, t * kConeTan);
        float stepLen;
        bool inside;
        int lv;
        float3 p = p0 + dir * t;
        float d = VgSample(g_dens, g_lin, eye, p, r, stepLen, inside, lv);
        if (!inside)
        {
            break;   // open sky: Fox's own ambient already has it
        }
        float ds = max(stepLen, r);
        float a = 1.0 - exp(-3.0 * d * ds);
        if (a > 1e-3)
        {
            float4 Lc = VrLitSmooth(g_lit, eye, p, lv);
            L += T * a * Lc.rgb;
            T *= 1.0 - a;
        }
        t += ds;
    }
    if (g_vgi.z > 0.5)
    {
        L += T * FoxSky(dir);   // the rest of the cone sees the sky
    }
    return L;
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
    float3 sum = 0.0;
    if (d > 0.0 && g_vgi.x > 0.0)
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
        float reach = max(g_vgi.y, 1.0);
        float3 up = abs(N.y) < 0.95 ? float3(0.0, 1.0, 0.0) : float3(1.0, 0.0, 0.0);
        float3 T = normalize(cross(up, N));
        float3 B = cross(N, T);
        float cell = VgCellAt(eye, world);
        float3 p0 = world + N * cell;
        // cone along the normal (weight pi/4) + five at 60 degrees (weight 3pi/20 each); weights sum to pi -> divide by pi
        sum = TraceCone(eye, p0, N, reach, cell) * 0.25;
        [unroll]
        for (int i = 0; i < 5; ++i)
        {
            float phi = i * (2.0 * kPi / 5.0);
            float3 dir = normalize(N * 0.5 + (T * cos(phi) + B * sin(phi)) * 0.866);
            sum += TraceCone(eye, p0, dir, reach, cell) * 0.15;
        }
        sum *= g_vgi.x;
    }
    g_out[id.xy] = float4(sum, 0.0);
}
