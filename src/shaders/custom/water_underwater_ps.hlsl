// Underwater view (ADR-0037 amendment 31; human 2026-10-18: "on this game we can't go underwater, but the camera on photo mode can.
// can we add a simple underwater stuff, just for those edge cases?"). Drawn by the plugin (mgsvcs_underwater.h), in photo mode only,
// over the image Fox's colour grade is about to read (after the water draws, before the grade: display space, like Fox's river
// shader). When the camera is below the river surface (the river map at the eye) or below the sea level:
//   - what is under water fades into the water's colour over the view distance (absorption + silt, each map's numbers: Afghanistan
//     clear blue-green, Africa silty brown, the sea blue), dimmer the deeper the camera is;
//   - looking up, the surface: inside Snell's window (48.6 degrees round the vertical) the world above shows through, bent and
//     shimmering; outside it the surface mirrors the water below (total internal reflection). Fox's river is not drawn from below,
//     so what the pixel shows above the water is the world beyond the surface;
//   - a faint wobble of the image.
// Above the water the image is copied unchanged.
// Bindings: t0 river map (xy flow, z tile stamp, w surface height), t1 copy of the grade's input image, t2 Fox's depth (two layers,
// .x), b2 Fox's scene constants (a copy taken at the last main water draw), b5 Fox's ocean cVSObject (row 5 w = sea level),
// b10 cUnderwater. s0 linear clamp.
#define RIVER_NO_TERRAIN
#include "river_common.hlsli"

cbuffer cSeaObject : register(b5)
{
    float4 g_seaObj[8];
};

cbuffer cUnderwater : register(b10)
{
    float4 u0;   // x 1 = on, y 1 = the sea was drawn recently (its level counts), z time (s), w light level of the water's colour
    float4 u1;   // xyz absorption (1/m, RGB), w silt turbidity (1/m)
    float4 u2;   // xyz colour of the light the water scatters back, w visibility scale (x the coefficients)
};

Texture2D<float4> g_image : register(t1);
Texture2D<float4> g_depth : register(t2);
SamplerState g_clamp : register(s0);

static const float kSnellCos = 0.6614;   // cos(48.6 deg): the edge of Snell's window (n = 1.333)
static const float kFar = 400.0;          // m: the sky / nothing behind counts as this far

struct VsOut
{
    float4 pos : SV_Position;
    float2 uv : TEXCOORD0;
};

VsOut vs_main(uint id : SV_VertexID)
{
    VsOut o;
    float2 t = float2((id << 1) & 2, id & 2);
    o.uv = t;
    o.pos = float4(t * float2(2.0, -2.0) + float2(-1.0, 1.0), 0.0, 1.0);
    return o;
}

float4 ps_main(VsOut i) : SV_Target
{
    float3 eye = FoxEye();
    float surf = -1e9;
    float4 rm = RiverCell(int2(floor(eye.xz / 0.5)));   // the river map's own 0.5 m cells
    if (rm.z > 0.5)
    {
        surf = rm.w;
    }
    if (u0.y > 0.5)
    {
        surf = max(surf, g_seaObj[5].w);
    }
    float under = surf - eye.y;   // m below the surface
    if (u0.x < 0.5 || under < 0.02)
    {
        return float4(g_image.SampleLevel(g_clamp, i.uv, 0).rgb, 1.0);
    }
    float t = u0.z;
    // a faint wobble: the light reaching the eye has crossed moving water
    float2 uv = i.uv + 0.0015 * float2(sin(i.uv.y * 60.0 + t * 1.7), cos(i.uv.x * 50.0 + t * 1.3));
    float3 col = g_image.SampleLevel(g_clamp, uv, 0).rgb;

    // the view ray and the distance to what the pixel shows
    float2 ndc = float2(i.uv.x * 2.0 - 1.0, 1.0 - i.uv.y * 2.0);
    float3 v = float3(ndc.x / g_proj[0].x, ndc.y / g_proj[1].y, 1.0);
    float3 dir = normalize(g_view[0].xyz * v.x + g_view[1].xyz * v.y + g_view[2].xyz * v.z);
    float d = g_depth.SampleLevel(g_clamp, i.uv, 0).x;
    float dist = (d > 0.0 && d < 1.0) ? min(g_projParam.z / (d - g_projParam.w) * length(v), kFar) : kFar;

    float3 sigA = u1.xyz * u2.w;
    float sigS = u1.w * u2.w;
    // the water's own colour: scattered light, dimmer the deeper the eye (the light came down through the water above)
    float3 W = u2.xyz * u0.w * exp(-sigA * min(under, 20.0) * 0.5);

    if (dir.y > 0.01)
    {
        float tS = under / dir.y;   // along the ray to the surface
        if (tS < dist)
        {
            // the surface from below: the world above through Snell's window, the water mirrored outside it
            float window = smoothstep(kSnellCos - 0.04, kSnellCos + 0.04, dir.y);
            float shimmer = 0.85 + 0.15 * sin(dot(dir.xz, float2(37.0, 53.0)) / max(dir.y, 0.2) + t * 3.0);
            float3 through = col * 1.15 + 0.03;
            float3 s = lerp(W * 0.7, through * shimmer, window);
            float3 Ts = exp(-(sigA + sigS) * tS);
            return float4(s * Ts + W * (1.0 - Ts), 1.0);
        }
    }
    float3 T = exp(-(sigA + sigS) * dist);
    return float4(col * T + W * (1.0 - T), 1.0);
}
