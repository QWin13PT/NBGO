// ORIGINAL_HASH: 786feb31ca8af0d0 (DOF_ScatterSprite_vs, cutscene depth of field: one bokeh quad per texel)
// GAME_BUILD: 1.0.15.4
// Our copy of Fox's cutscene bokeh sprite VS (ADR-0050, analysis/dof_recon.md section 8). Same inputs, registers and outputs as
// Fox's, written from its DXBC; with g_dof.x = 0 (b12 unbound) it is Fox's math line for line.
//
// Fox: the vertex id picks a texel of the half-res bake (32 x 16 texels per patch, 4 corners each). Its CoC radius sizes a
// +-1.5 quad (scaleFactor, localParam[2].xy = one unit in clip space), and the PS spreads the texel's colour over the round
// aperture texture mapped across that quad, scaled by 1 / disc area (occlusionFactor) so a disc keeps the texel's energy.
// Ours (oval / anamorphic bokeh): the quad is g_dof.x times taller and the energy term divided by the same factor, so the
// round aperture texture stretches into an oval of the same brightness.
//
// Outputs: o0 position, o1 (texel colour rgb, mask factor), o2 (quad offset xy, occlusion factor, fade factor).

cbuffer cVSSystem : register(b0)
{
    float4 m_param;
    float4 m_renderInfo;     // xy: used part of the bake buffer (flexible viewport)
    float4 m_renderBuffer;   // zw: 1 / bake buffer size
};

cbuffer cVSObject : register(b5)
{
    float4 m_viewWorld[4];
    float4 m_world[4];
    float4 m_useWeightCount;
    float4 m_localParam[4];  // [0] texel -> uv scale / offset; [1] (select near/far xy, CoC min, CoC max);
                             // [2] (clip units per CoC unit xy, buffer pixel size, buffer scale); [3] (min size, max size, ..)
};

// ADR-0050 settings (mgsvcs_dof.h). Zero = Fox's sprite.
cbuffer cMgsvcsDof : register(b12)
{
    float4 g_dof;            // x: vertical squeeze (oval height / width; 0 or 1 = round), y: HDR cap (bake PS only)
};

SamplerState g_samplerPoint_Clamp : register(s9);
Texture2D inColorTexture : register(t0);   // bake level: rgb colour, a = half CoC
Texture2D inMaskTexture : register(t1);    // bake masks: zw = far / near weights

#ifdef MGSVCS_DOF_TEST_SQUEEZE
#define DOF_SQUEEZE (MGSVCS_DOF_TEST_SQUEEZE)   // offline replay: no b12 in the capture
#else
#define DOF_SQUEEZE (g_dof.x > 0.0 ? g_dof.x : 1.0)
#endif

void main(uint inVertexId : SV_VertexID,
    out float4 outPosition : SV_Position,
    out float4 outColor : TEXCOORD0,
    out float4 outParam : TEXCOORD1)
{
    const uint corner = inVertexId % 4;
    const uint xPosition = (inVertexId / 4) % 32;
    const uint yPosition = (inVertexId / 128) % 16;
    const uint patchId = inVertexId / 2048;
    precise float2 pos = float2((float)xPosition / 32.0 + (float)patchId, (float)yPosition / 16.0);
    precise const float2 offset = float2((corner & 1) ? 1.5 : -1.5, (corner & 2) ? -1.5 : 1.5);

    precise const float2 baseUv = pos * m_localParam[0].xy + m_localParam[0].zw;
    precise const float2 textureUv = baseUv * m_renderInfo.xy * m_renderBuffer.zw;
    precise const float4 color = inColorTexture.SampleLevel(g_samplerPoint_Clamp, textureUv, 0);
    precise const float4 mask = inMaskTexture.SampleLevel(g_samplerPoint_Clamp, textureUv, 0);

    precise float halfCocPixelSize = max(color.a, m_localParam[1].z);
    halfCocPixelSize = min(halfCocPixelSize, m_localParam[1].w);
    precise const float2 selectMask = m_localParam[1].xy;
    precise float scaleFactor = dot(float2(halfCocPixelSize, -halfCocPixelSize), selectMask);
    precise const float maskFactor = dot(mask.zw, selectMask);
    precise float isClip = scaleFactor <= 0 ? 1 : 0;
    scaleFactor = max(m_localParam[3].x, scaleFactor);
    precise const float bufferScale = m_localParam[2].w;
    precise float scaleFactorByPixel = scaleFactor * bufferScale;
    precise const float fadeFactor = saturate(scaleFactorByPixel - 0.5);
    scaleFactorByPixel = max(scaleFactorByPixel, 1.5);
    scaleFactor = scaleFactorByPixel / bufferScale;
    precise float cocAreaSize = scaleFactor * scaleFactor * 3.14159265 * 0.93;
    cocAreaSize = cocAreaSize * DOF_SQUEEZE;   // ours: the oval covers squeeze x the round disc's area
    precise const float occlusionFactor = maskFactor * (m_localParam[2].z * (1.0 / cocAreaSize));
    if (maskFactor == 0)
    {
        isClip = 1;
    }
    if (baseUv.x > 1 || baseUv.y > 1)
    {
        isClip = 1;
    }

    precise float2 quad = offset * scaleFactor * m_localParam[2].xy;
    quad.y = quad.y * DOF_SQUEEZE;             // ours: taller quad = vertical oval
    precise const float2 ndc = baseUv * float2(2.0, -2.0) + float2(-1.0, 1.0);
    precise const float2 positionXy = ndc + quad;
    outPosition.xy = positionXy;
    outPosition.z = 1.0 - isClip * 2.0;
    outPosition.w = 1.0;
    outColor = float4(color.rgb, maskFactor);
    outParam = float4(offset, occlusionFactor, fadeFactor);
}
