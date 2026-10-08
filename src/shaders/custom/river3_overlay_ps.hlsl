// River v3 overlay pixel shader (ADR-0037): drawn over Fox's river surface (same mesh, Fox's vertex shader, premultiplied
// blend like Fox's own river pass), reading the steady-flow solution PER PIXEL. Fox's river polygons are huge (one is
// 441 x 771 m), so hardware tessellation cannot resolve a 30 m channel; fine detail has to come from per-pixel lookups.
// Today: the debug views (river3_debug), with animated flow chevrons that show the direction and speed of the solved flow
// and of Fox's measured scroll. Foam, shore line and flow-following ripples are added here later (ADR-0037 R3).
//
// Bindings (set by river3_overlay_draw in mgsvcs_river.h): b2 = Fox's scene constants (same buffer as the VS), b8 = cRiverSim,
// t16 = flow (xy velocity, z Bernoulli, w Froude), t17 = bed, t18 = geometry (x depth, y kind, zw authored flow).
#include "river_common.hlsli"

Texture2D<float4> g_ovFlow : register(t16);
Texture2D<float> g_ovBed : register(t17);
Texture2D<float4> g_ovGeom : register(t18);

// Fox's river VS output, complete and in its order (the pixel shader input must line up with it exactly: declaring only
// the fields we use shifted the interpolators and `world` came out as garbage in the emulator).
struct OvIn
{
    float4 color : COLOR0;
    float4 pos : SV_Position;
    float2 uv0 : TEXCOORD0;
    float2 uv1 : TEXCOORD5;
    float3 t1 : TEXCOORD1;
    float4 t2 : TEXCOORD2;
    float4 t3 : TEXCOORD3;
    float3 world : TEXCOORD4;
    float3 tbn0 : TEXCOORD6;
    float3 tbn1 : TEXCOORD7;
    float3 tbn2 : TEXCOORD8;
};

float4 OvLoad(Texture2D<float4> tex, int2 c, int2 lo)
{
    return InWindow(c, lo) ? tex.Load(int3(TexelOf(c), 0)) : float4(0.0, 0.0, 0.0, 0.0);
}

float4 OvBilinear(Texture2D<float4> tex, float2 xz, int2 lo)
{
    float2 p = xz / r0.x - 0.5;
    int2 i = int2(floor(p));
    float2 f = p - float2(i);
    float4 a = OvLoad(tex, i, lo);
    float4 b = OvLoad(tex, i + int2(1, 0), lo);
    float4 c = OvLoad(tex, i + int2(0, 1), lo);
    float4 d = OvLoad(tex, i + int2(1, 1), lo);
    return lerp(lerp(a, b, f.x), lerp(c, d, f.x), f.y);
}

float3 OvRamp(float v)
{
    v = saturate(v);
    return float3(saturate(2.0 * v - 0.4), saturate(1.6 - abs(2.0 * v - 1.0) * 2.2) * 0.9, saturate(1.2 - 2.2 * v));
}

// Chevrons moving along a flow vector: bright V-shaped bands travelling downstream at the flow's speed, 2 m apart, with
// a derivative-based fade so they do not alias into moire in the distance.
float OvChevron(float2 xz, float2 flow, float t)
{
    float sp = length(flow);
    if (sp < 0.05)
    {
        return 0.0;
    }
    float2 dir = flow / sp;
    float2 side = float2(-dir.y, dir.x);
    float along = dot(xz, dir) * 0.5;          // 2 m period
    float across = dot(xz, side) * 0.25;       // V width 4 m
    float phase = along - t * sp * 0.5 + 0.5 * abs(frac(across) - 0.5);
    float aa = saturate(1.0 - 3.0 * max(fwidth(phase), fwidth(across)));
    float f = abs(frac(phase) - 0.5);
    return smoothstep(0.32, 0.20, f) * aa;
}

float4 main(OvIn i) : SV_Target
{
    int mode = (int)r4.z;
    float2 xz = i.world.xz;
    int2 lo = WinLo();
    int2 c = int2(floor(xz / r0.x));
    if (mode == 7)
    {
        return float4(1.0, 0.0, 1.0, 1.0);   // coverage test: everywhere this pass draws
    }
    if (mode == 10)
    {
        // window-relative cell: red = x, green = z (0.5 each when the pixel is under the camera), blue = 1 if world.y looks like river height
        float2 w = float2(c - lo) / 256.0;
        return float4(saturate(w.x), saturate(w.y), abs(i.world.y - 69.3) < 2.0 ? 1.0 : 0.0, 1.0);
    }
    if (mode == 11)
    {
        // eye from this stage's cb2, 0.5 = the capture camera: red x, green z (each scaled so 1 = 1 km off)
        float3 e = FoxEye();
        return float4(saturate(0.5 + (e.x - 2687.38) / 2000.0), saturate(0.5 + (e.z + 1843.26) / 2000.0), saturate(0.5 + (e.y - 72.26) / 200.0), 1.0);
    }
    if (mode == 8)
    {
        return InWindow(c, lo) ? float4(0.0, 1.0, 0.0, 1.0) : float4(1.0, 0.0, 0.0, 1.0);   // window test
    }
    if (mode == 9)
    {
        // kind test: blue none, green water, yellow bank, red obstacle (solid)
        float k = OvLoad(g_ovGeom, c, lo).y;
        return k == KIND_WATER ? float4(0.0, 1.0, 0.0, 1.0) : (k == KIND_BANK ? float4(1.0, 1.0, 0.0, 1.0) :
            (k == KIND_OBSTACLE ? float4(1.0, 0.0, 0.0, 1.0) : float4(0.0, 0.0, 1.0, 1.0)));
    }
    if (mode < 1 || !InWindow(c, lo))
    {
        discard;
    }
    float4 g = OvLoad(g_ovGeom, c, lo);
    float4 f = OvBilinear(g_ovFlow, xz, lo);
    float t = r4.w;
    float3 col = float3(0.0, 0.0, 0.0);
    float alpha = 0.0;
    if (g.y == KIND_NONE)
    {
        discard;   // no river data here (e.g. a different mesh, or beyond the solved area)
    }
    if (g.y == KIND_BANK)
    {
        discard;   // dry: the terrain is above the water here, Fox hides it anyway
    }
    if (g.y == KIND_OBSTACLE)
    {
        col = float3(1.0, 0.15, 0.15);
        alpha = 0.55;
    }
    else if (mode == 1)
    {
        col = OvRamp(g.x / 0.6);
        alpha = 0.6;
    }
    else if (mode == 2 || mode == 6)
    {
        float2 v = mode == 2 ? f.xy : g.zw;     // 2: solved flow, 6: authored flow (Fox's measured scroll)
        col = OvRamp(length(v) / 2.0);
        float ch = OvChevron(xz, v, t);
        col = lerp(col * 0.55, float3(1.0, 1.0, 1.0), ch);
        alpha = 0.7;
    }
    else if (mode == 3)
    {
        col = OvRamp(f.w / 1.5);
        alpha = 0.6;
    }
    else if (mode == 4)
    {
        col = float3(0.2, 0.9, 0.3);
        alpha = 0.45;
    }
    else
    {
        col = OvRamp(0.5 + f.z * 3.0);   // 5: Bernoulli surface offset
        alpha = 0.6;
    }
    return float4(col * alpha, alpha);
}
