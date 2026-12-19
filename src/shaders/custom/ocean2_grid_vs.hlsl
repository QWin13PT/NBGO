// Ocean v2 surface geometry (the GodotOceanWaves port): our camera-centred polar grid (as water_ocean_grid_vs.hlsl,
// same RINGS / SEGMENTS, so the plugin's draw call is the same), displaced by the v2 cascades (ocean2_surface.hlsli
// Ocean2Displacement: Godot's 150 m falloff, or waves to the horizon with mipmapped maps). Drawn once per frame in place
// of Fox's ocean tiles, with Fox's VS cbuffers still bound:
//   b2 cVSScene, b5 cVSObject (tile world matrix -> sea level), b11 ocean v2 settings (ocean2_game.hlsli),
//   t21 the v2 displacement maps (mipmapped), s10 linear wrap.
// Output for ocean2_ps.hlsl: undisplaced xz + view distance, world position, cascade-0 shadow position, rest position +
// wave height (the light through the waves and the shadow lookup).

#include "ocean2_game.hlsli"

#define RINGS 200
#define SEGMENTS 192

cbuffer cVSScene : register(b2)
{
    float4 g_pv[4];
    float4 g_proj[4];
    float4 g_view[4];
    float4 g_shadowProj[4];
    float4 g_shadowProj2[4];
    float4 g_eyepos;
    float4 g_projParam;
    float4 g_viewportSize;
    float4 g_exposure;
    float4 g_fogParam[3];
    float4 g_fogColor;
    float4 g_cameraCenterOffset;
    float4 g_shadowMapRes;
};

cbuffer cVSObject : register(b5)
{
    float4 g_viewWorld[4];
    float4 g_world[4];
    float4 g_useWeight;
    float4 g_localParam[4];
};

Texture2DArray g_o2Disp : register(t21);
SamplerState g_samplerLinearWrap : register(s10);

struct VsOut
{
    float4 pos : SV_Position;
    float3 uvz : TEXCOORD0;     // xy undisplaced world xz, z view distance (clip w)
    float4 world : TEXCOORD1;   // xyz world position
    float4 shadow : TEXCOORD2;  // xyz cascade-0 shadow position, w Fox's shadow fade term
    float4 rest : TEXCOORD3;    // xyz rest position (undisplaced, sea level), w wave height (Godot's wave_height)
};

static const float kA = 8.75;    // r(i) = kA * (exp(kB * i) - 1): 0.35 m first ring, ~25 km last
static const float kB = 0.04;

VsOut main(uint vid : SV_VertexID)
{
    uint quad = vid / 6u;
    uint corner = vid - quad * 6u;
    uint ring = quad / SEGMENTS;
    uint seg = quad - ring * SEGMENTS;
    uint2 offs[6] = { uint2(0, 0), uint2(1, 0), uint2(0, 1), uint2(1, 0), uint2(1, 1), uint2(0, 1) };
    float r = kA * (exp(kB * float(ring + offs[corner].y)) - 1.0);
    float ang = float(seg + offs[corner].x) * (6.28318531 / SEGMENTS);
    float spacing = max(kB * (r + kA), r * (6.28318531 / SEGMENTS));

    float seaLevel = g_o2C.y != 0.0 ? g_o2C.y : g_world[1].w;
    float2 snap = 0.35 * round(g_eyepos.xz / 0.35);
    float2 xz = snap + r * float2(cos(ang), sin(ang));
    float h = 0.0;
    float3 disp = g_o2C.w > 0.5 ? Ocean2Displacement(g_o2Disp, g_samplerLinearWrap, Ocean2GameParams(), xz, g_eyepos.xz, spacing, h) : 0.0;
    if (g_o2I.w > 0.0)
    {
        float4 lw = Ocean2LegWaves(g_samplerLinearWrap, xz + disp.xz);   // the legs' ripples where this vertex lands
        disp += float3(lw.y, lw.x, lw.z) * g_o2J.z;
    }
    float4 p = float4(xz.x + disp.x, seaLevel + disp.y, xz.y + disp.z, 1.0);
    float4 clip = float4(dot(g_pv[0], p), dot(g_pv[1], p), dot(g_pv[2], p), dot(g_pv[3], p));
    float3 viewPos = float3(dot(g_view[0], p), dot(g_view[1], p), dot(g_view[2], p));
    float4 vp = float4(viewPos, 1.0);
    float4 sp = float4(dot(g_shadowProj[0], vp), dot(g_shadowProj[1], vp), dot(g_shadowProj[2], vp), dot(g_shadowProj[3], vp));

    VsOut o;
    o.pos = clip;
    o.uvz = float3(xz, clip.w);
    o.world = float4(p.xyz, 1.0);
    o.shadow = float4(sp.xyz / sp.w, (clip.w - g_shadowProj2[1].w) * g_shadowProj2[2].w + 1.0);
    o.rest = float4(xz.x, seaLevel, xz.y, h);
    return o;
}
