// ORIGINAL_HASH: 971f77fd83bf5c66 (DOF_ScatterBakeFirst_ps, cutscene depth of field: first bake, full res -> half res)
// GAME_BUILD: 1.0.15.4
// Our copy of Fox's cutscene DOF bake (ADR-0050, analysis/dof_recon.md section 8). Same inputs, registers and outputs as
// Fox's, written from its DXBC; with g_dof.y = 0 (b12 unbound) it is Fox's math line for line.
//
// Fox: 2x2 scene texels -> one half-res texel for the near layer (plain average) and the far layer (average of the texels
// behind the depth split), each with its CoC radius in half-res pixels from a thin-lens curve, plus the masks the later
// levels use. The scene is the 8-bit post-tonemap image; its alpha still holds the combine's luminance sqrt(L / 32), and
// ColorDecode expands a texel back to that luminance when it is >= 1, up to a cap (localParam[2].y). Fox ships the cap at 0
// in every cutscene we captured, so out-of-focus highlights stay LDR. Ours (bright bokeh): the cap is
// max(Fox's, g_dof.y) (gate 0 in ADR-0050: the alpha survives to this draw everywhere except the sky).
//
// Outputs: o0 (near colour, near CoC), o1 (far colour, far CoC), o2 (prev mask far, prev mask near, mask far, mask near).

cbuffer cPSSystem : register(b0)
{
    float4 m_param;
    float4 m_renderInfo;     // xy: used part of the target (flexible viewport)
    float4 m_renderBuffer;   // zw: 1 / scene size
};

cbuffer cPSScene : register(b2)
{
    float4 m_scene[22];      // [21] = m_projectionParam: view z = .z / (depth - .w)
};

cbuffer cPSObject : register(b5)
{
    float4 m_viewWorld[4];
    float4 m_world[4];
    float4 m_useWeightCount;
    float4 m_localParam[4];  // [2] (depth split, HDR cap, far CoC limit, near CoC limit);
                             // [3] (min sprite size, max sprite size, CoC scale, focus distance m)
};

// ADR-0050 settings (mgsvcs_dof.h). Zero = Fox's bake.
cbuffer cMgsvcsDof : register(b12)
{
    float4 g_dof;            // x: vertical squeeze (sprite VS only), y: HDR cap (0 = Fox's)
};

SamplerState g_samplerPoint_Clamp : register(s9);
Texture2D inTexture : register(t0);   // scene, BGRA8 sRGB-encoded, a = sqrt(L / 32)
Texture2D inDepth : register(t1);     // reversed Z

#ifdef MGSVCS_DOF_TEST_CAP
#define DOF_CAP max(m_localParam[2].y, MGSVCS_DOF_TEST_CAP)   // offline replay: no b12 in the capture
#else
#define DOF_CAP max(m_localParam[2].y, g_dof.y)
#endif

float3 GammaDecode(float3 c)
{
    precise const float3 low = c <= 0.03928 ? 1.0 : 0.0;
    precise const float3 linearPart = low * (c / 12.92);
    precise const float3 powerPart = pow(max((c + 0.055) / 1.055, 0.00001), 2.4);
    return powerPart * (1.0 - low) + linearPart;
}

float3 ColorDecode(float4 c)
{
    precise float3 baseColor = GammaDecode(c.rgb);
    precise const float orgLuminance = dot(baseColor, float3(0.2125, 0.7154, 0.0721));
    precise float hdrLuminance = c.a * c.a * 32.0;
    hdrLuminance = min(hdrLuminance, DOF_CAP);
    if (hdrLuminance >= 1.0)
    {
        baseColor = baseColor * hdrLuminance / orgLuminance;
    }
    return baseColor;
}

float ReconstructViewZ(float depth, float4 proj)
{
    return proj.z / (depth - proj.w);
}

void main(float4 inVPos : SV_Position, float2 inTexcoord : TEXCOORD0,
    out float4 outColor : SV_Target0, out float4 outColor2 : SV_Target1, out float4 outParam : SV_Target2)
{
    precise const float2 uv = inTexcoord * m_renderInfo.xy * m_renderBuffer.zw;
    precise const float3 c0 = ColorDecode(inTexture.Sample(g_samplerPoint_Clamp, uv + float2(-0.25, 0.25) * m_renderBuffer.zw));
    precise const float3 c1 = ColorDecode(inTexture.Sample(g_samplerPoint_Clamp, uv + float2(0.25, 0.25) * m_renderBuffer.zw));
    precise const float3 c2 = ColorDecode(inTexture.Sample(g_samplerPoint_Clamp, uv + float2(0.25, -0.25) * m_renderBuffer.zw));
    precise const float3 c3 = ColorDecode(inTexture.Sample(g_samplerPoint_Clamp, uv + float2(-0.25, -0.25) * m_renderBuffer.zw));
    precise const float4 depths = inDepth.Gather(g_samplerPoint_Clamp, uv);

    // far layer: texels behind the depth split (all four when none is)
    precise float4 farMask = 1.0 - (depths >= m_localParam[2].x ? 1.0 : 0.0);
    if (dot(farMask, farMask) == 0)
    {
        farMask = 1.0;
    }
    precise const float farTotalWeight = dot(farMask, farMask);
    precise const float3 nearColor = (c0 + c1 + c2 + c3) / 4.0;   // Fox forces the near mask to 1: a plain average
    precise const float3 farColor = (c0 * farMask.x + c1 * farMask.y + c2 * farMask.z + c3 * farMask.w) / farTotalWeight;
    precise const float nearDepth = max(max(depths.x, depths.y), max(depths.z, depths.w));
    precise const float farDepth = min(min(depths.x, depths.y), min(depths.z, depths.w));
    precise const float nearDistance = ReconstructViewZ(nearDepth, m_scene[21]);
    precise const float farDistance = ReconstructViewZ(farDepth, m_scene[21]);

    precise float nearHalfCoc = m_localParam[3].z * (nearDistance - m_localParam[3].w) / nearDistance;
    precise float farHalfCoc = m_localParam[3].z * (farDistance - m_localParam[3].w) / farDistance;
    nearHalfCoc = min(m_localParam[2].z, max(-m_localParam[2].w, nearHalfCoc));
    farHalfCoc = min(m_localParam[2].z, max(-m_localParam[2].w, farHalfCoc));

    precise const float minimumSize = m_localParam[3].x;
    precise const float maximumSize = m_localParam[3].y;
    precise const float diffCocSize = maximumSize - minimumSize;
    precise const float farCocRate = 1.0 - saturate((farHalfCoc - minimumSize) / diffCocSize * 4 - 3);
    precise const float nearCocRate = 1.0 - saturate((-nearHalfCoc - minimumSize) / diffCocSize * 4 - 3);
    precise const float prevMaskFar = 1.0 - saturate((farHalfCoc - 1.0) / 0.5);
    precise const float prevMaskNear = 1.0 - saturate((-nearHalfCoc - 1.0) / 0.5);
    precise const float maskFar = (farHalfCoc <= maximumSize) ? (1 - prevMaskFar) * farCocRate : 0;
    precise const float maskNear = (-nearHalfCoc <= maximumSize) ? (1 - prevMaskNear) * nearCocRate : 0;

    outColor = float4(nearColor, nearHalfCoc);
    outColor2 = float4(farColor, farHalfCoc);
    outParam = float4(prevMaskFar, prevMaskNear, maskFar, maskNear);
}
