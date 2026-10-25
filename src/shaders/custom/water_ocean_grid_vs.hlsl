// Ocean surface geometry for real 3D waves (ADR-0031 W3). Replaces Fox's coarse ocean tiles
// (312.5 m, 256 vertices each) with a camera-centred polar grid generated from SV_VertexID
// (no vertex buffer): dense near the camera (0.35 m), coarse at the horizon (~25 km).
// Displacement = our FFT cascades (choppy xz + height), mip-filtered by vertex spacing and faded out
// with distance. Outputs exactly Fox's ocean VS signature, so our ocean PS (water_ocean.hlsli) runs
// unchanged; TEXCOORD0.xy carries the UNdisplaced position / 32 (where the PS looks up the FFT).
//
// Bound at the first ocean draw of a frame, with Fox's VS cbuffers still bound:
//   b2 cVSScene, b5 cVSObject (tile world matrix -> sea level), b4 cVSMaterial ([1].w = 32 m uv tile)
//   b12 our water settings, t21 FFT displacement (mipmapped), s10 linear wrap.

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

cbuffer cVSMaterial : register(b4)
{
    float4 g_vsMat[8];
};

cbuffer cVSObject : register(b5)
{
    float4 g_viewWorld[4];
    float4 g_world[4];
    float4 g_useWeight;
    float4 g_localParam[4];
};

cbuffer cMgsvcsWater : register(b12)
{
    float4 g_w0;
    float4 g_w1;   // x wave height scale (already in the FFT), w 3D waves on
    float4 g_w2;
    float4 g_w3;
    float4 g_w4;   // xyz cascade tile sizes (m), w displacement fade end (m)
    float4 g_w5;
    float4 g_w6;
    float4 g_w7;   // w sea level override (0 = use Fox tile)
};

Texture2DArray g_fftDisp : register(t21);
Texture2D g_field : register(t24);   // interaction field (water_field_cs): x height, toroidal world / 64 m
SamplerState g_samplerLinearWrap : register(s10);

// sea look (ocean lab only, MGSVCS_SEA_LOOK): crest sharpness reshapes the height (water_sea_look.hlsli)
#ifndef MGSVCS_SEA_LOOK
#define MGSVCS_SEA_LOOK 0
#endif
#if MGSVCS_SEA_LOOK
#include "water_sea_look.hlsli"
#endif

struct VsOut
{
    float4 pos : SV_Position;
    float3 uvz : TEXCOORD0;
    float4 world : TEXCOORD1;
    float4 shadow : TEXCOORD2;
};

static const float kA = 8.75;    // r(i) = kA * (exp(kB * i) - 1): 0.35 m first ring, ~25 km last
static const float kB = 0.04;

float RingRadius(float i)
{
    return kA * (exp(kB * i) - 1.0);
}

VsOut main(uint vid : SV_VertexID)
{
    uint quad = vid / 6u;
    uint corner = vid - quad * 6u;
    uint ring = quad / SEGMENTS;
    uint seg = quad - ring * SEGMENTS;
    // two triangles per quad: (0,0)(1,0)(0,1) (1,0)(1,1)(0,1)
    uint2 offs[6] = { uint2(0, 0), uint2(1, 0), uint2(0, 1), uint2(1, 0), uint2(1, 1), uint2(0, 1) };
    float ri = float(ring + offs[corner].y);
    float sj = float(seg + offs[corner].x);
    float r = RingRadius(ri);
    float ang = sj * (6.28318531 / SEGMENTS);
    float spacing = max(kB * (r + kA), r * (6.28318531 / SEGMENTS));

    float seaLevel = g_w7.w != 0.0 ? g_w7.w : g_world[1].w;
    float2 snap = 0.35 * round(g_eyepos.xz / 0.35);
    float2 xz = snap + r * float2(cos(ang), sin(ang));

    float3 disp = 0.0;
    float fadeEnd = max(g_w4.w, 50.0);
    float fade = saturate(1.0 - (r - fadeEnd * 0.25) / (fadeEnd * 0.75));
    if (g_w0.x > 0.5 && g_w7.z > 0.5 && fade > 0.0)
    {
        [unroll]
        for (int c = 0; c < 3; ++c)
        {
            float tile = max(g_w4[c], 0.1);
            float texel = tile / 256.0;
            float lod = max(log2(spacing / texel), 0.0);
            disp += g_fftDisp.SampleLevel(g_samplerLinearWrap, float3(xz / tile, c), lod).xyz;
        }
#if MGSVCS_SEA_LOOK
        disp.y = SeaSkewHeight(disp.y);
#endif
        disp *= fade;
    }
    // wakes, slaps at the legs, ripples (interaction field, 64 m around the camera)
    if (g_w0.x > 0.5 && g_w5.x > 0.5)
    {
        float valid = saturate((g_w5.w * 0.5 - 2.0 - max(abs(xz.x - g_eyepos.x), abs(xz.y - g_eyepos.z))) / 4.0);
        disp.y += g_field.SampleLevel(g_samplerLinearWrap, xz / g_w5.w, 0).x * valid;
    }
    float3 wp = float3(xz.x + disp.x, seaLevel + disp.y, xz.y + disp.z);

    float4 p = float4(wp, 1.0);
    float4 clip = float4(dot(g_pv[0], p), dot(g_pv[1], p), dot(g_pv[2], p), dot(g_pv[3], p));
    float3 viewPos = float3(dot(g_view[0], p), dot(g_view[1], p), dot(g_view[2], p));
    float4 vp = float4(viewPos, 1.0);
    float4 sp = float4(dot(g_shadowProj[0], vp), dot(g_shadowProj[1], vp), dot(g_shadowProj[2], vp), dot(g_shadowProj[3], vp));

    VsOut o;
    o.pos = clip;
    o.uvz = float3(xz / max(g_vsMat[1].w, 1.0), clip.w);
    o.world = float4(wp, 1.0);
    o.shadow = float4(sp.xyz / sp.w, (clip.w - g_shadowProj2[1].w) * g_shadowProj2[2].w + 1.0);
    return o;
}
