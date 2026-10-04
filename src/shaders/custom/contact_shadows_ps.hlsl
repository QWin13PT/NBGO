// Contact shadows for Fox's sun pass (SunLight_DL_CS[_ES]_ps). ADR-0027 (redirect + Bend SSS).
// Fox's sun PS draws unchanged into two temporaries (t5 = sun diffuse, t6 = sun specular + sky
// reflection). Bend Studio's screen-space shadow compute pass (bend_sss_cs.hlsl) has written a
// shadow mask (t7, 1 = lit). This pass, drawn with Fox's VS, blend and depth-stencil state, writes
// the temporaries into Fox's light buffers multiplied by that mask.
//
// Fox bindings reused as bound for the sun draw (VERIFIED, disassembly 94ebfbaef8847e35):
//   t0 g_NormalTexture (view-space normal, encoded), t2 g_DepthTexture (D32 reversed-Z),
//   b2 cPSScene ([21] projectionParam, [28] cameraCenterOffset).
//
// MGSVCS_CS_DEBUG: 0 = normal, 1 = Bend mask (red = shadowed), 2 = axis diagnostic:
//   compares Fox's G-buffer normal (the space the sun direction lives in) with a normal rebuilt
//   from depth (the space the shadow pass projects in). Per axis: red = x agrees, green = y agrees,
//   blue = z agrees. White everywhere = same space; a missing colour = that axis is flipped.

#ifndef MGSVCS_CS_STRENGTH
#define MGSVCS_CS_STRENGTH 1.0
#endif
#ifndef MGSVCS_CS_FADE_START
#define MGSVCS_CS_FADE_START 30.0
#endif
#ifndef MGSVCS_CS_FADE_RANGE
#define MGSVCS_CS_FADE_RANGE 20.0
#endif
#ifndef MGSVCS_CS_DEBUG
#define MGSVCS_CS_DEBUG 0
#endif

cbuffer cPSScene : register(b2)
{
    float4 g_scene[30];
};

Texture2D g_NormalTexture : register(t0);
Texture2D g_DepthTexture : register(t2);
Texture2D g_sunDiffuse : register(t5);
Texture2D g_sunSpecular : register(t6);
Texture2D<float> g_bendMask : register(t7);

struct Output
{
    float4 diffuse : SV_Target0;
    float4 specular : SV_Target1;
};

// Fox's view-space reconstruction (NGetViewPos in the sun PS), from clip-space xy and raw depth.
float3 view_pos(float2 clip, float depth)
{
    float4 pp = g_scene[21];
    float z = pp.z / (depth - pp.w);
    float2 xy = (clip - g_scene[28].xy) * pp.xy * z;
    return float3(xy, z);
}

// Fox's G-buffer normal decode (DecodeViewSpaceNormal in the sun PS).
float3 fox_normal(float3 enc)
{
    float2 xy = enc.xy * 2.0 - 1.0;
    float z = enc.z * enc.z * 2.0 - 1.0;
    float k = 1.0 - z * z;
    xy *= k * rsqrt(max(dot(xy, xy) * k, 1e-12));
    return float3(xy, z);
}

// Same inputs as Fox's sun PS: TEXCOORD0 = clip-space position (xy / w), TEXCOORD1 = sampling position.
Output main(float4 position : SV_Position, float4 clipPos : TEXCOORD0, float4 samplePos : TEXCOORD1)
{
    Output o;
    int3 px = int3(position.xy, 0);
    float4 diffuse = g_sunDiffuse.Load(px);
    float4 specular = g_sunSpecular.Load(px);
    float depth = g_DepthTexture.Load(px).x;
    float3 p = view_pos(clipPos.xy / clipPos.w, depth);

#if MGSVCS_CS_DEBUG == 2
    // Derivatives first, in uniform control flow.
    float3 nd = cross(ddx(p), ddy(p));
    nd *= rsqrt(max(dot(nd, nd), 1e-20));
    if (dot(nd, -p) < 0.0)
    {
        nd = -nd;   // face the camera
    }
    float3 ng = fox_normal(g_NormalTexture.Load(px).xyz);
    float3 agree = step(0.0, nd * ng);
    o.diffuse = float4(agree * 2.0, diffuse.a);
    o.specular = float4(0.0, 0.0, 0.0, specular.a);
    return o;
#else
    float fade = saturate(1.0 - (abs(p.z) - MGSVCS_CS_FADE_START) / MGSVCS_CS_FADE_RANGE);
    float mask = g_bendMask.Load(px);
    float shadow = depth > 0.0 ? lerp(1.0, mask, MGSVCS_CS_STRENGTH * fade) : 1.0;

    o.diffuse = float4(diffuse.rgb * shadow, diffuse.a);
    o.specular = float4(specular.rgb * shadow, specular.a);
#if MGSVCS_CS_DEBUG == 1
    // Bend mask view: red where shadowed (shows after albedo in the combine), sun light kept.
    o.diffuse.r += (1.0 - mask) * 4.0;
#endif
    return o;
#endif
}
