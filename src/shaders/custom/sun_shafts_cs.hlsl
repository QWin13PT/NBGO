// Volumetric sun: light shafts through haze, half resolution (ADR-0034).
// For every half-res texel the camera ray is marched to the surface (or MGSVCS max distance) through a thin
// homogeneous haze (extinction sigma, Henyey-Greenstein phase), and at each step Fox's own cascaded sun shadow
// atlas says whether the air there is sunlit. Result: the sunlight scattered toward the camera,
//   L = sunColour * pi * phaseHG(cos) * sigma * sum( exp(-sigma t) * visibility(t) * dt ),
// in the units of Fox's diffuse light (sunColour = cPSScene exposure x cPSLight colour, the same product the sun PS uses),
// so the combine can add it before Fox's fog. a = extinction-weighted mean visibility (diagnostic / later fog use).
//
// Inputs (bound by the plugin at the lighting-combine draw):
//   t0 depth (D32 reversed-Z, full res)   t1 Fox's sun shadow atlas (8192^2, 4 cascades)   s0 its comparison sampler
//   b2 cPSScene   b11 copy of the sun's cPSLight   b12 ours: live settings   b13 ours: sizes
// Shadow-space facts: FINDINGS "Ambient source + sun shadow system" (VERIFIED, annotated disassembly of the sun PS).

cbuffer cPSScene : register(b2)
{
    float4 g_scene[30];   // [12..14] shadow projection, [16..19] cascades, [21] projection param, [23].z exposure,
                          // [28].xy centre offset, [29].x atlas resolution
};
cbuffer cMgsvcsParams : register(b12)
{
    float4 g_p[8];        // [6]: x intensity, y sigma (1/m), z anisotropy g, w max distance (m); [7]: x steps
};
cbuffer cMgsvcsSize : register(b13)
{
    float4 g_size;        // x,y half-res size, z,w full-res size
};
cbuffer cSunLight : register(b11)
{
    float4 g_light[9];    // sun cPSLight copy: [0] direction (to the sun), [1] colour, [6] fade, [8] range
};

Texture2D<float> g_depth : register(t0);
Texture2D g_shadow : register(t1);
SamplerComparisonState g_cmp : register(s0);
RWTexture2D<float4> g_out : register(u0);

static const float kPi = 3.14159265;

float IgnNoise(float2 p)
{
    return frac(52.9829189 * frac(dot(p, float2(0.06711056, 0.00583715))));
}

// Fox's cascade pick without the random cascade-edge blend: (level, clip x, clip y, comparison depth).
float4 PickCascade(float3 shadowPos, float res)
{
    float uvArea = 1.0 - 8.0 / res;
    float area = uvArea * uvArea;
    float shadowDepth = g_scene[16].w;
    float4 lv1 = float4(g_scene[16].x, g_scene[17].x, g_scene[18].x, g_scene[19].x);
    float4 lv2 = float4(g_scene[16].y, g_scene[17].y, g_scene[18].y, g_scene[19].y);
    float4 lv3 = float4(g_scene[16].z, g_scene[17].z, g_scene[18].z, g_scene[19].z);
    float4 p0 = float4(shadowPos, 0.0);
    float4 p1 = float4(lv1.xyz + shadowPos * lv1.w, 1.0);
    float4 p2 = float4(lv2.xyz + shadowPos * lv2.w, 2.0);
    float4 p3 = float4(lv3.xyz + shadowPos * lv3.w, 3.0);
    p0.z = shadowDepth * (p0.z + 1.0);
    p1.z = shadowDepth * (p1.z + 1.0);
    p2.z = shadowDepth * (p2.z + 1.0);
    p3.z = shadowDepth * (p3.z + 1.0);
    float in0 = (area >= p0.x * p0.x && area >= p0.y * p0.y && p0.z >= 0.0) ? 1.0 : 0.0;
    float in1 = (area >= p1.x * p1.x && area >= p1.y * p1.y && p1.z >= 0.0) ? 1.0 : 0.0;
    float in2 = (area >= p2.x * p2.x && area >= p2.y * p2.y && p2.z >= 0.0) ? 1.0 : 0.0;
    float mask0 = in0;
    float hit0 = 1.0 - mask0;
    float mask1 = in1 * hit0;
    float hit1 = (1.0 - mask1) * hit0;
    float mask2 = hit1 * in2;
    float hit2 = hit1 * (1.0 - mask2);
    float4 r = p0 * mask0 + p1 * mask1 + p2 * mask2 + p3 * hit2;
    return float4(r.w, r.x, r.y, max(r.z, 0.000001));
}

float2 CascadeAtlasUv(float level, float2 clipXY, float halfPix)
{
    float2 uv = clipXY * 0.5 + 0.5;
    uv.y = 1.0 - uv.y;
    uv *= 0.5;
    uv = min(uv, 1.0 - halfPix * 2.0);
    float oy = saturate(level - 1.0);
    return uv + float2(level * 0.5 - oy, oy * 0.5) + halfPix;
}

// Sunlit fraction of the air at a view-space point (1 = lit). Beyond Fox's shadow range the sun is unshadowed
// (the same distance fade as the sun PS).
float SunVisibility(float3 p, float res)
{
    float3 baseV = p - float3(0.0, 0.0, g_light[8].x);
    float lenStart = max(length(baseV) - g_light[8].y, 0.0);
    float range = saturate(lenStart * g_light[6].x) * (baseV.z >= 0.0 ? 1.0 : 0.0);
    range *= range;
    if (range >= 0.999)
    {
        return 1.0;
    }
    float4 vp4 = float4(p, 1.0);
    float3 sp = float3(dot(vp4, g_scene[12]), dot(vp4, g_scene[13]), dot(vp4, g_scene[14]));
    float4 cas = PickCascade(sp, res);
    float2 uv = CascadeAtlasUv(cas.x, cas.yz, 0.5 / res);
    float lit = 1.0 - g_shadow.SampleCmpLevelZero(g_cmp, uv, cas.w);   // comparison = 1 where blocked
    return lit + (1.0 - lit) * range;
}

[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
    if (id.x >= (uint)g_size.x || id.y >= (uint)g_size.y)
    {
        return;
    }
    int2 fullPx = min(int2(id.xy) * 2 + 1, int2(g_size.zw) - 1);
    float depth = g_depth.Load(int3(fullPx, 0));
    float intensity = g_p[6].x;
    float sigma = max(g_p[6].y, 1e-6);
    float g = g_p[6].z;
    float maxDist = g_p[6].w;
    int steps = clamp((int)g_p[7].x, 4, 64);

    // Fox's view space (NGetViewPos): x left, y up, z forward.
    float2 ndc = (float2(fullPx) + 0.5) / g_size.zw * 2.0 - 1.0;
    ndc.y = -ndc.y;
    float2 screen = ndc - g_scene[28].xy;
    float4 proj = g_scene[21];
    float3 dir = float3(screen * proj.xy, 1.0);      // view ray with unit z
    float dirLen = length(dir);
    float surfaceZ = depth > 0.0 ? proj.z / (depth - proj.w) : 1e6;
    float surfaceDist = surfaceZ * dirLen;
    float dist = min(surfaceDist, maxDist);
    if (depth <= 0.0 || intensity <= 0.0)
    {
        g_out[id.xy] = float4(0.0, 0.0, 0.0, 1.0);
        return;
    }

    float3 E = dir / dirLen;
    float res = g_scene[29].x;
    float jitter = IgnNoise(float2(id.xy));
    float dt = dist / steps;
    float sumVis = 0.0;
    float sumW = 0.0;
    [loop]
    for (int i = 0; i < steps; ++i)
    {
        float t = (i + jitter) * dt;
        float3 p = E * t;
        float w = exp(-sigma * t) * dt;
        sumVis += SunVisibility(p, res) * w;
        sumW += w;
    }
    float cosT = dot(E, g_light[0].xyz);      // view ray vs direction to the sun: forward scattering looking toward it
    float g2 = g * g;
    float phasePi = (1.0 - g2) / (4.0 * pow(max(1.0 + g2 - 2.0 * g * cosT, 1e-4), 1.5));   // pi x HG phase
    float3 sunColour = g_scene[23].z * g_light[1].xyz;
    float3 L = sunColour * phasePi * sigma * sumVis * intensity;
    g_out[id.xy] = float4(L, sumW > 0.0 ? sumVis / sumW : 1.0);
}
