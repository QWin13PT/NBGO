// Contact shadows for Fox's sun pass (SunLight_DL_CS[_ES]_ps). ADR-0027 (redirect + Bend SSS).
// Fox's sun PS draws unchanged into two temporaries (t5 = sun diffuse, t6 = sun specular + sky
// reflection). Bend Studio's screen-space shadow compute pass (bend_sss_cs.hlsl) has written a
// shadow mask (t7, 1 = lit). This pass, drawn with Fox's VS, depth-stencil state and (for targets
// 0/1) blend, writes the temporaries into Fox's light buffers multiplied by that mask.
//
// Thin foliage lets light through, so a contact shadow received by a translucent pixel is lighter:
// Fox's G-buffer stores translucency in g_SpecularTexture.w (VERIFIED: the sun PS reads t1.yxzw and
// names .w 'outTranslucent').
//
// Target 2 receives the applied darkness (1 - shadow) in R and 1 in G (= pixel covered by this sun pass)
// for the mask view in SMAA's last pass.

#ifndef MGSVCS_CS_STRENGTH
#define MGSVCS_CS_STRENGTH 1.0
#endif
#ifndef MGSVCS_CS_FOLIAGE
#define MGSVCS_CS_FOLIAGE 0.35
#endif
#ifndef MGSVCS_CS_FADE_START
#define MGSVCS_CS_FADE_START 30.0
#endif
#ifndef MGSVCS_CS_FADE_RANGE
#define MGSVCS_CS_FADE_RANGE 20.0
#endif

cbuffer cPSScene : register(b2)
{
    float4 g_scene[30];
};

Texture2D g_SpecularTexture : register(t1);
Texture2D g_DepthTexture : register(t2);
Texture2D g_sunDiffuse : register(t5);
Texture2D g_sunSpecular : register(t6);
Texture2D<float> g_bendMask : register(t7);

struct Output
{
    float4 diffuse : SV_Target0;
    float4 specular : SV_Target1;
    float4 darkness : SV_Target2;
};

// Same inputs as Fox's sun PS: TEXCOORD0 = clip-space position (xy / w), TEXCOORD1 = sampling position.
Output main(float4 position : SV_Position, float4 clipPos : TEXCOORD0, float4 samplePos : TEXCOORD1)
{
    Output o;
    int3 px = int3(position.xy, 0);
    float4 diffuse = g_sunDiffuse.Load(px);
    float4 specular = g_sunSpecular.Load(px);
    float depth = g_DepthTexture.Load(px).x;

    float shadow = 1.0;
    if (depth > 0.0)
    {
        // Fox's view depth (NGetViewPos): z = projectionParam.z / (depth - projectionParam.w).
        float viewZ = g_scene[21].z / (depth - g_scene[21].w);
        float fade = saturate(1.0 - (abs(viewZ) - MGSVCS_CS_FADE_START) / MGSVCS_CS_FADE_RANGE);
        float translucent = saturate(g_SpecularTexture.Load(px).w);
        float strength = MGSVCS_CS_STRENGTH * lerp(1.0, MGSVCS_CS_FOLIAGE, translucent) * fade;
        shadow = lerp(1.0, g_bendMask.Load(px), strength);
    }

    o.diffuse = float4(diffuse.rgb * shadow, diffuse.a);
    o.specular = float4(specular.rgb * shadow, specular.a);
    o.darkness = float4(1.0 - shadow, 1.0, 0.0, 0.0);
    return o;
}
