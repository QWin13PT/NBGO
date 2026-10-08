// River v3 overlay pixel shader (ADR-0037): drawn over Fox's river surface (same mesh, Fox's vertex shader, premultiplied
// blend like Fox's own river pass), reading the steady-flow solution PER PIXEL. Fox's river polygons are huge (one is
// 441 x 771 m), so hardware tessellation cannot resolve a 30 m channel; fine detail has to come from per-pixel lookups.
//   river3_debug = 0: the look. Foam lace where the water hits rocks, logs, legs and shore and in rapids (the persistent foam
//                     field of river_foam_cs.hlsl, drawn as lace that is carried by the solved flow), plus streaks in fast water.
//                     Lit like Fox's own river (sun + shadow + hemisphere ambient, fog, display-space gamma).
//   river3_debug 1-7: views of the solution with animated flow chevrons (depth, speed, Froude, kinds, Bernoulli, authored
//                     flow, foam amount); 8-12 developer tests.
//
// Bindings (set by river3_overlay_draw in mgsvcs_river.h): Fox's own PS bindings of the river draw (b0, b2, b3, b5, t12 fog,
// t13 depth, t14 shadow, samplers) plus b8 = cRiverSim, t16 = flow (xy velocity, z Bernoulli, w Froude), t17 = bed,
// t18 = geometry (x depth, y kind, zw authored flow), t19 = foam amount.
#include "water_common.hlsli"
#include "river_common.hlsli"

Texture2D g_ovFog : register(t12);
Texture2D g_ovDepth : register(t13);
Texture2D g_ovShadow : register(t14);
Texture2D<float4> g_ovFlow : register(t16);
Texture2D<float> g_ovBed : register(t17);
Texture2D<float4> g_ovGeom : register(t18);
Texture2D<float> g_ovFoam : register(t19);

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

float OvFoamAt(int2 c, int2 lo)
{
    return InWindow(c, lo) ? g_ovFoam.Load(int3(TexelOf(c), 0)) : 0.0;
}

float OvFoamBilinear(float2 xz, int2 lo)
{
    float2 p = xz / r0.x - 0.5;
    int2 i = int2(floor(p));
    float2 f = p - float2(i);
    return lerp(lerp(OvFoamAt(i, lo), OvFoamAt(i + int2(1, 0), lo), f.x),
                lerp(OvFoamAt(i + int2(0, 1), lo), OvFoamAt(i + int2(1, 1), lo), f.x), f.y);
}

// Lace pattern: four octaves of value noise; the fine ones fade out where a pixel covers more than their period (distance),
// so the lace does not shimmer into moire.
float OvLace(float2 q, float fw)
{
    float n1 = WValueNoise(q * 1.7);
    float n2 = WValueNoise(q * 4.1 + 3.1);
    float n3 = WValueNoise(q * 9.3 + 9.7);
    float n4 = WValueNoise(q * 19.0 + 1.3);
    float w2 = saturate(1.0 - fw * 4.1 * 1.5);
    float w3 = saturate(1.0 - fw * 9.3 * 1.5);
    float w4 = saturate(1.0 - fw * 19.0 * 1.5);
    return 0.5 + (n1 - 0.5) * 0.40 + (n2 - 0.5) * 0.32 * w2 + (n3 - 0.5) * 0.22 * w3 + (n4 - 0.5) * 0.12 * w4;
}

// Two-phase flow map: the pattern is carried by the velocity for half a period and blended with a copy shifted by half a
// period, so it follows the flow without stretching forever.
float OvFlowLace(float2 xz, float2 v, float t, float fw)
{
    const float period = 1.6;
    float ph0 = frac(t / period);
    float ph1 = frac(t / period + 0.5);
    float w0 = 1.0 - abs(2.0 * ph0 - 1.0);
    float a = OvLace(xz - v * ph0 * period, fw);
    float b = OvLace(xz - v * ph1 * period + 7.3, fw);
    return lerp(b, a, w0);
}

// Streaks along the flow in fast water: stretched along the direction, thin across.
float OvStreaks(float2 xz, float2 v, float t, float fw)
{
    float speed = length(v);
    if (speed < 0.3)
    {
        return 0.0;
    }
    float2 dir = v / speed;
    float2 side = float2(-dir.y, dir.x);
    const float period = 1.6;
    float ph0 = frac(t / period);
    float ph1 = frac(t / period + 0.5);
    float w0 = 1.0 - abs(2.0 * ph0 - 1.0);
    float2 qa = xz - v * ph0 * period;
    float2 qb = xz - v * ph1 * period + 5.7;
    float na = WValueNoise(float2(dot(qa, dir) * 0.35, dot(qa, side) * 2.6));
    float nb = WValueNoise(float2(dot(qb, dir) * 0.35, dot(qb, side) * 2.6));
    float n = lerp(nb, na, w0);
    float aa = saturate(1.0 - fw * 2.6 * 1.5);
    return smoothstep(0.6, 0.85, n) * aa * smoothstep(0.3, 1.2, speed);
}

float4 FoamLook(OvIn i)
{
    float2 xz = i.world.xz;
    int2 lo = WinLo();
    int2 c = int2(floor(xz / r0.x));
    if (r6.w <= 0.0 || !InWindow(c, lo))
    {
        discard;
    }
    float4 f = OvBilinear(g_ovFlow, xz, lo);
    float F = OvFoamBilinear(xz, lo);
    float fw = max(fwidth(xz.x), fwidth(xz.y));
    float t = r4.w;
    // lace: foam where the pattern is above a threshold that falls as the foam amount rises, so a little foam is a few
    // patches and a lot of foam is an almost closed sheet with holes in it
    float foamMask = 0.0;
    if (F > 0.02)
    {
        float lace = 0.5 + (OvFlowLace(xz, f.xy, t, fw) - 0.5) * 2.0;
        float thr = 0.78 - 0.45 * F;
        foamMask = smoothstep(thr - 0.07, thr + 0.07, lace) * smoothstep(0.0, 0.2, F);
    }
    float streak = 0.0;
    if (r7.y > 0.0 && OvLoad(g_ovGeom, c, lo).y == KIND_WATER)
    {
        streak = OvStreaks(xz, f.xy, t, fw) * r7.y;
    }

    float2 pixel = i.pos.xy - 0.5;
    float viewZ = i.t1.z;
    float2 suv = (pixel + 0.496094) * g_renderBuffer.zw;
    float rawDepth = g_ovDepth.SampleLevel(g_samplerPointClamp, suv, 0).x;
    float sceneZ = rawDepth > 0.0 ? WViewZFromDepth(rawDepth) : 1e6;
    float waterDepth = max(sceneZ - viewZ, 0.0);
    // Fox hides the water at the shoreline; foam sits right at the contact line, so only a few cm of fade
    float edge = saturate(waterDepth * 25.0);

    float alpha = saturate(foamMask * r6.w + streak * 0.35) * edge;
    if (alpha < 0.004)
    {
        discard;
    }
    // light: Fox's river recipe (display-space units)
    float3 N = normalize(i.tbn2);
    float3 L = normalize(g_objLocal[0].xyz);
    float3 sunColor = g_exposure.z * g_objLocal[1].xyz;
    float shadow = WFoxSunShadow(g_ovShadow, i.t2.xyz, viewZ);
    float3 amb = g_exposure.z * (g_light[1].xyz + N.y * g_light[0].xyz);
    float3 col = (sunColor * saturate(dot(N, L)) * shadow + amb) * 0.85;
    float4 fog = WFoxFog(g_ovFog, pixel, viewZ);
    col = fog.rgb + col * fog.a;
    col = WFoxGammaEncode(saturate(col));
    return float4(col * alpha, alpha);
}

float4 main(OvIn i) : SV_Target
{
    int mode = (int)r4.z;
    if (mode == 0)
    {
        return FoamLook(i);
    }
    float2 xz = i.world.xz;
    int2 lo = WinLo();
    int2 c = int2(floor(xz / r0.x));
    if (mode == 8)
    {
        return float4(1.0, 0.0, 1.0, 1.0);   // coverage test: everywhere this pass draws
    }
    if (mode == 11)
    {
        // window-relative cell: red = x, green = z (0.5 each when the pixel is under the camera), blue = 1 if world.y looks like river height
        float2 w = float2(c - lo) / 256.0;
        return float4(saturate(w.x), saturate(w.y), abs(i.world.y - 69.3) < 2.0 ? 1.0 : 0.0, 1.0);
    }
    if (mode == 12)
    {
        // eye from this stage's cb2, 0.5 = the capture camera: red x, green z (each scaled so 1 = 1 km off)
        float3 e = FoxEye();
        return float4(saturate(0.5 + (e.x - 2687.38) / 2000.0), saturate(0.5 + (e.z + 1843.26) / 2000.0), saturate(0.5 + (e.y - 72.26) / 200.0), 1.0);
    }
    if (mode == 9)
    {
        return InWindow(c, lo) ? float4(0.0, 1.0, 0.0, 1.0) : float4(1.0, 0.0, 0.0, 1.0);   // window test
    }
    if (mode == 10)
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
    else if (mode == 7)
    {
        col = OvRamp(OvFoamBilinear(xz, lo));
        alpha = 0.65;
    }
    else
    {
        col = OvRamp(0.5 + f.z * 3.0);   // 5: Bernoulli surface offset
        alpha = 0.6;
    }
    return float4(col * alpha, alpha);
}
