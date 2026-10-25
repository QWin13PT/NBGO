// Voxel reflections for the water shaders (ADR-0039, item "SSR -> voxel trace -> sky"). Included by water_ocean.hlsli and
// river3_surface_ps.hlsl. The plugin binds this frame's voxel density (t40) and lit voxel grid (t41) right before our water draws
// (both were computed earlier in the frame, before the water); when they are not bound, VxWaterReflect returns 0 and the water
// keeps its sky / cubemap fallback.
//
// A cone along the reflected ray is traced through the voxel world (front-to-back compositing of the lit grid, coarser levels as
// the cone widens). Returns rgb = light reflected from the voxel world (pre-tonemap HDR, the units of the scene) and a = the blocked
// fraction: the caller puts it IN FRONT of its sky: refl = rgb + (1 - a) x sky.
#ifndef MGSVCS_VOXEL_WATER_HLSLI
#define MGSVCS_VOXEL_WATER_HLSLI

#include "voxel_gi.hlsli"
#include "voxel_rad.hlsli"
#include "voxel_trace.hlsli"

Texture3D<float> g_vxwDens : register(t40);
ByteAddressBuffer g_vxwLit : register(t41);
SamplerState g_vxwSmp : register(s14);

// roughTan = tan of the cone half-angle (wave roughness); maxDist in metres.
// maxSteps: the march's step limit (the rivers use fewer: ADR-0037 amendment 40, their cost)
float4 VxWaterReflect(float3 wp, float3 R, float3 eye, float roughTan, float maxDist, int maxSteps = 40)
{
    uint w;
    uint h;
    uint d;
    g_vxwDens.GetDimensions(w, h, d);
    uint litBytes;
    g_vxwLit.GetDimensions(litBytes);
    if (w == 0u || litBytes == 0u || R.y < -0.2)
    {
        return 0.0;
    }
    float3 p0 = wp + R * 0.25 + float3(0.0, 0.05, 0.0);   // just above the water
    float T = 1.0;
    float3 L = 0.0;
    float t = kVgCell[0] * 0.75;
    [loop]
    for (int s = 0; s < maxSteps && t < maxDist && T > 0.03; ++s)
    {
        float r = max(kVgCell[0] * 0.5, t * roughTan);
        float stepLen;
        bool inside;
        int lv;
        float3 p = p0 + R * t;
        float dens = VgSample(g_vxwDens, g_vxwSmp, eye, p, r, stepLen, inside, lv);
        if (!inside)
        {
            break;
        }
        float ds = max(stepLen, r);
        float a = 1.0 - exp(-3.0 * dens * ds);
        if (a > 1e-3)
        {
            float4 Lc = VrLitSmooth(g_vxwLit, eye, p, lv);
            L += T * a * Lc.rgb;
            T *= 1.0 - a;
        }
        t += ds;
    }
    return float4(L, 1.0 - T);
}

#endif
