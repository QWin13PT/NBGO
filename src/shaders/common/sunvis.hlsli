#ifndef MGSVCS_SUNVIS_HLSLI
#define MGSVCS_SUNVIS_HLSLI

// One sun-visibility system (ADR-0056), the shared lookup every consumer reads (mgsvcs_sunvis.h binds it round their draws):
// layer T1, terrain sun visibility at every distance (sunvis_terrain_cs.hlsl). Per world texel of three nested levels round the
// camera (2 / 8 / 16 m), the height below which the terrain blocks the light ("top") and the penumbra width there; a point at
// any height is in terrain shadow when it lies below the top at its (x, z). No screen sampling and no dice: the same answer from
// any view. Consumers: sun_light_ps.hlsl (b10 / t17), river3_surface_ps.hlsl (b11 / t31). Define SUNVIS_CB / SUNVIS_TEX before
// including to pick the slots.
#ifndef SUNVIS_CB
#define SUNVIS_CB b10
#endif
#ifndef SUNVIS_TEX
#define SUNVIS_TEX t17
#endif

cbuffer cMgsvcsSunVis : register(SUNVIS_CB)
{
    float4 g_svL[3];   // per level: origin x, origin z (world, node (0, 0)), cell (m), slice of its tops (-1 = not ready)
    float4 g_svP;      // x = 1 on, y = nodes per side, z = bias (m), w = bias per metre of view distance
};
Texture2DArray<float2> g_svTop : register(SUNVIS_TEX);

// one level: the light seen past the terrain at world point pW (1 = lit); inside = the point lies on the level, edge = 0 at its
// border .. 1 from 6 % of its width inwards (the caller blends into the next level there)
float SvLevelVis(uint k, float3 pW, float bias, out bool inside, out float edge)
{
    inside = false;
    edge = 0.0;
    if (g_svL[k].w < -0.5)
    {
        return 1.0;
    }
    float n = g_svP.y;
    float2 f = (pW.xz - g_svL[k].xy) / g_svL[k].z;
    if (any(f < 0.0) || any(f > n - 1.001))
    {
        return 1.0;
    }
    inside = true;
    edge = saturate(min(min(f.x, f.y), min(n - 1.0 - f.x, n - 1.0 - f.y)) / (n * 0.06));
    int2 i0 = int2(floor(f));
    float2 t = f - float2(i0);
    int s = (int)g_svL[k].w;
    float2 a = g_svTop.Load(int4(i0, s, 0));
    float2 b = g_svTop.Load(int4(i0 + int2(1, 0), s, 0));
    float2 c = g_svTop.Load(int4(i0 + int2(0, 1), s, 0));
    float2 d = g_svTop.Load(int4(i0 + int2(1, 1), s, 0));
    if (min(min(a.x, b.x), min(c.x, d.x)) < -1e5)
    {
        return 1.0;   // no terrain (or no light) at one of the nodes: no terrain shadow
    }
    float2 v = lerp(lerp(a, b, t.x), lerp(c, d, t.x), t.y);
    return saturate((pW.y + bias - v.x) / max(v.y, 0.05) + 0.5);
}

// the finest level that holds the point, blended into the next one near its border; past the outermost level: lit
float TerrainSunVis(float3 pW, float dist)
{
    if (g_svP.x < 0.5)
    {
        return 1.0;
    }
    float bias = g_svP.z + g_svP.w * dist;
    bool in0, in1, in2;
    float e0, e1, e2;
    float v0 = SvLevelVis(0, pW, bias, in0, e0);
    if (in0 && e0 >= 1.0)
    {
        return v0;
    }
    float v1 = SvLevelVis(1, pW, bias, in1, e1);
    if (in0)
    {
        return in1 ? lerp(v1, v0, e0) : v0;
    }
    if (in1 && e1 >= 1.0)
    {
        return v1;
    }
    float v2 = SvLevelVis(2, pW, bias, in2, e2);
    if (in1)
    {
        return in2 ? lerp(v2, v1, e1) : v1;
    }
    return in2 ? lerp(1.0, v2, e2) : 1.0;
}

#endif
