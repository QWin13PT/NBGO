// SMAA 1x in place of Fox FXAA (b728ad3ba40157d9). ADR-0026.
// Wraps the reference SMAA.hlsl (Jimenez et al. 2013, MIT, reference/smaa/LICENSE.txt).
// One file, three pixel shaders picked by MGSVCS_SMAA_PASS:
//   0 = luma edge detection      t0 colour          → edges (RG8)
//   1 = blending weights         t0 edges, t1 area, t2 search → blend (RGBA8)
//   2 = neighbourhood blending   t0 colour, t1 blend → Fox FXAA's render target (alpha 0, like FXAA)
// Runs with Fox's fullscreen VS bound, so only SV_Position is used; SMAA's VS maths runs here.
// Colour is Fox's 8-bit display-encoded image (what FXAA reads), so edges are found in gamma space.

#ifndef MGSVCS_SMAA_PASS
#define MGSVCS_SMAA_PASS 0
#endif
#ifndef MGSVCS_SMAA_DEBUG
#define MGSVCS_SMAA_DEBUG 0
#endif

cbuffer cMgsvcsSmaa : register(b13)
{
    float4 g_smaaMetrics;   // (1/w, 1/h, w, h)
};

SamplerState g_smaaLinear : register(s0);
SamplerState g_smaaPoint : register(s1);

#define SMAA_RT_METRICS g_smaaMetrics
#define SMAA_PRESET_HIGH
#define SMAA_CUSTOM_SL 1
#define SMAATexture2D(tex) Texture2D tex
#define SMAATexturePass2D(tex) tex
#define SMAASampleLevelZero(tex, coord) tex.SampleLevel(g_smaaLinear, coord, 0)
#define SMAASampleLevelZeroPoint(tex, coord) tex.SampleLevel(g_smaaPoint, coord, 0)
#define SMAASampleLevelZeroOffset(tex, coord, offset) tex.SampleLevel(g_smaaLinear, coord, 0, offset)
#define SMAASample(tex, coord) tex.Sample(g_smaaLinear, coord)
#define SMAASamplePoint(tex, coord) tex.Sample(g_smaaPoint, coord)
#define SMAASampleOffset(tex, coord, offset) tex.Sample(g_smaaLinear, coord, offset)
#define SMAA_FLATTEN [flatten]
#define SMAA_BRANCH [branch]
#define SMAAGather(tex, coord) tex.Gather(g_smaaLinear, coord, 0)

#include "SMAA.hlsli"

Texture2D g_tex0 : register(t0);
Texture2D g_tex1 : register(t1);
Texture2D g_tex2 : register(t2);

float4 main(float4 position : SV_Position) : SV_Target
{
    float2 texcoord = position.xy * SMAA_RT_METRICS.xy;

#if MGSVCS_SMAA_PASS == 0
    float4 offset[3];
    SMAAEdgeDetectionVS(texcoord, offset);
    return float4(SMAALumaEdgeDetectionPS(texcoord, offset, g_tex0), 0.0, 0.0);
#elif MGSVCS_SMAA_PASS == 1
    float2 pixcoord;
    float4 offset[3];
    SMAABlendingWeightCalculationVS(texcoord, pixcoord, offset);
    return SMAABlendingWeightCalculationPS(texcoord, pixcoord, offset, g_tex0, g_tex1, g_tex2, float4(0.0, 0.0, 0.0, 0.0));
#elif MGSVCS_SMAA_PASS == 3
    // Contact-shadow debug (not SMAA): the darkness our sun composite applied this frame, t2.r
    // (1 - shadow, after foliage/strength/fade), shown as grey (white = lit, black = fully darkened).
    // t2.g = 1 where the redirected sun pass drew; pixels it never covers (sky, or terrain lit by
    // another pass) are tinted blue: contact shadows cannot reach them.
    // Drawn at the very end so nothing tints it.
    float2 d = g_tex2.Load(int3(position.xy, 0)).rg;
    float m = 1.0 - d.r;
    return d.g > 0.5 ? float4(m, m, m, 0.0) : float4(0.35, 0.45, 0.9, 0.0) * (0.5 + 0.5 * m);
#elif MGSVCS_SMAA_PASS == 4
    // GI debug (not SMAA): this frame's screen-space indirect light only (half res, t2), in Fox's
    // diffuse-light units, amplified x8 and compressed x / (1 + x) so weak bounce is visible and
    // bright bounce does not clip. Black = no bounce. Display only: the effect itself is unscaled.
    float3 g = g_tex2.SampleLevel(g_smaaLinear, texcoord, 0).rgb * 8.0;
    return float4(g / (1.0 + g), 0.0);
#else
    float4 offset;
    SMAANeighborhoodBlendingVS(texcoord, offset);
#if MGSVCS_SMAA_DEBUG
    // Debug: show detected edges and blend weights over the picture.
    float4 w = g_tex1.SampleLevel(g_smaaPoint, texcoord, 0);
    float3 base = g_tex0.SampleLevel(g_smaaPoint, texcoord, 0).rgb * 0.5;
    return float4(base + float3(w.r + w.g, w.b + w.a, 0.0), 0.0);
#else
    return float4(SMAANeighborhoodBlendingPS(texcoord, offset, g_tex0, g_tex1).rgb, 0.0);
#endif
#endif
}
