// Contact shadows for Fox's sun pass (SunLight_DL_CS[_ES]_ps). ADR-0027 (amended: redirect, no port).
// Fox's sun PS draws unchanged into two temporaries (t5 = sun diffuse, t6 = sun specular + sky
// reflection). This pass, drawn with Fox's VS, blend and depth-stencil state, writes them into Fox's
// light buffers multiplied by a short screen-space shadow ray marched toward the sun.
// Reference idea: Bend Studio screen-space shadows (Days Gone, SIGGRAPH 2023); this is a plain
// per-pixel march, not their wave-optimised compute shader.
//
// Fox bindings reused as bound for the sun draw (VERIFIED, disassembly 94ebfbaef8847e35):
//   t2 g_DepthTexture (D32 reversed-Z), b2 cPSScene ([21] projectionParam, [28] cameraCenterOffset),
//   b3 cPSLight ([0].xyz = direction toward the sun, view space; same vector Fox dots with N).

#ifndef MGSVCS_CS_STEPS
#define MGSVCS_CS_STEPS 16
#endif
#ifndef MGSVCS_CS_LENGTH
#define MGSVCS_CS_LENGTH 0.30
#endif
#ifndef MGSVCS_CS_THICKNESS
#define MGSVCS_CS_THICKNESS 0.30
#endif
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
cbuffer cPSLight : register(b3)
{
    float4 g_light[11];
};

Texture2D g_DepthTexture : register(t2);
Texture2D g_sunDiffuse : register(t5);
Texture2D g_sunSpecular : register(t6);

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

// Inverse of view_pos for xy: view-space point -> clip-space xy.
float2 view_to_clip(float3 p)
{
    float4 pp = g_scene[21];
    return p.xy / (pp.xy * p.z) + g_scene[28].xy;
}

float ign(float2 p)
{
    return frac(52.9829189 * frac(dot(p, float2(0.06711056, 0.00583715))));
}

// Same inputs as Fox's sun PS: TEXCOORD0 = clip-space position (Fox divides xy by w for
// NGetViewPos), TEXCOORD1 = back-buffer sampling position (xy / w = texture coordinate).
// Taking both from Fox's VS avoids guessing which way "up" is in Fox's clip space.
Output main(float4 position : SV_Position, float4 clipPos : TEXCOORD0, float4 samplePos : TEXCOORD1)
{
    Output o;
    uint w;
    uint h;
    g_sunDiffuse.GetDimensions(w, h);
    float2 size = float2((float)w, (float)h);
    int3 px = int3(position.xy, 0);
    float4 diffuse = g_sunDiffuse.Load(px);
    float4 specular = g_sunSpecular.Load(px);

    float2 clip = clipPos.xy / clipPos.w;
    float2 tc = samplePos.xy / samplePos.w;
    // clip -> texcoord is affine across a fullscreen draw; measure its scale from derivatives
    // (computed before any branch so the quad derivatives are valid).
    float2 dClip = float2(ddx(clip.x), ddy(clip.y));
    float2 dTc = float2(ddx(tc.x), ddy(tc.y));
    float2 clipToTc = float2(abs(dClip.x) > 1e-8 ? dTc.x / dClip.x : 0.5,
        abs(dClip.y) > 1e-8 ? dTc.y / dClip.y : -0.5);

    float depth = g_DepthTexture.Load(px).x;
    float shadow = 1.0;
    // Reversed-Z: 0 = sky. Only geometry that actually receives sun light needs the march.
    if (depth > 0.0 && max(max(diffuse.r, diffuse.g), diffuse.b) + max(max(specular.r, specular.g), specular.b) > 0.0)
    {
        float3 p = view_pos(clip, depth);
        float dist = abs(p.z);
        float fade = saturate(1.0 - (dist - MGSVCS_CS_FADE_START) / MGSVCS_CS_FADE_RANGE);
        if (fade > 0.0)
        {
            float3 l = normalize(g_light[0].xyz);
            float stepLen = MGSVCS_CS_LENGTH / (float)MGSVCS_CS_STEPS;
            float bias = 0.01 + 0.002 * dist;
            float t = stepLen * (0.5 + ign(position.xy));
            float occluded = 0.0;
            [loop]
            for (int i = 0; i < MGSVCS_CS_STEPS; ++i)
            {
                float3 q = p + l * t;
                float2 qc = view_to_clip(q);
                float2 quv = tc + (qc - clip) * clipToTc;
                if (any(quv < 0.0) || any(quv > 1.0))
                {
                    break;
                }
                float sceneDepth = g_DepthTexture.Load(int3(quv * size, 0)).x;
                float sceneDist = abs(view_pos(qc, sceneDepth).z);
                // Occluder: the visible surface at q's pixel is nearer the camera than q,
                // but not so much nearer that it is a separate object far in front.
                float delta = abs(q.z) - sceneDist;
                if (sceneDepth > 0.0 && delta > bias && delta < MGSVCS_CS_THICKNESS)
                {
                    occluded = 1.0;
                    break;
                }
                t += stepLen;
            }
            shadow = 1.0 - occluded * MGSVCS_CS_STRENGTH * fade;
        }
    }

    o.diffuse = float4(diffuse.rgb * shadow, diffuse.a);
    o.specular = float4(specular.rgb * shadow, specular.a);
#if MGSVCS_CS_DEBUG
    // Debug: red where the contact shadow darkened sun light (shows after albedo in the combine).
    o.diffuse.r += (1.0 - shadow) * 4.0;
#endif
    return o;
}
