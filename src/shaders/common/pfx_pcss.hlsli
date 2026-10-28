// Phantom FX's contact-hardening soft sun shadows (PCSS), ported for a side-by-side with ours (ADR-0069 amendment 12;
// sun_light_ps.hlsl shadow mode 2, Light > PCSS Soft Shadows = PHANTOM FX). From Phantom FX's shadows_shaders.hpp
// (SoftShadow, SunShadow's soft branch, Tangent; MIT, github.com/teemupynnonen/mgsv-phantom-fx @ e4af1ef), after Randima
// Fernando, "Percentage-Closer Soft Shadows" (2005). Only the names change to our cPSScene rows: m_shadowProjection =
// g_scene[12..14], m_cascades = g_scene[16..19], m_shadowMapResolutions = g_scene[29]. Their constants and maths are kept.
// Included by sun_light_ps.hlsl after its resources (g_scene, g_ShadowTexture, g_DepthTexture, g_samplerPoint_Clamp,
// g_samplerShadowCmp = s15 as theirs).

static const int kPfxBlockerSamples = 16;     // Gathers of four texels each
static const int kPfxFilterSamples = 24;      // Bilinear comparisons
static const float kPfxOccluderReach = 20.0;  // Metres: occluders this far towards the sun widen the penumbra
static const float kPfxMaxRadiusTexels = 128.0;
static const float kPfxMaxSlope = 4.0;        // The receiver's steepest rise towards the sun, per unit across
static const float kPfxBiasTexels = 1.0;      // Depth bias in texels of height, besides the slope across a bilinear footprint
static const float kPfxBiasPerOffset = 0.1;   // Depth bias per unit of offset, for curved receivers

// Point `index` of a Vogel disc of `count` points with radius 1, turned by `turn` radians.
float2 PfxVogelDisc(int index, int count, float turn)
{
    float s, c;
    sincos(index * 2.39996323 + turn, s, c);   // the golden angle
    return sqrt((index + 0.5) / count) * float2(c, s);
}

// Jorge Jimenez's interleaved gradient noise, in [0, 1).
float PfxInterleavedGradientNoise(float2 pixel)
{
    return frac(52.9829189 * frac(dot(pixel, float2(0.06711056, 0.00583715))));
}

// The surface's tangent along a screen axis, towards the neighbour nearer in depth.
float3 PfxTangent(float3 center, float3 before, float3 after)
{
    return abs(after.z - center.z) < abs(center.z - before.z) ? after - center : center - before;
}

float3 PfxViewPosition(float2 screenPosition, float depth)
{
    const float viewZ = g_scene[21].z / (depth - g_scene[21].w);
    return float3(screenPosition * g_scene[21].xy * viewZ, viewZ);
}

// Their SoftShadow: `uv` the atlas position, `receiverDepth` the cascade depth to compare, `tileMin` / `tileMax` the cascade's
// quarter of the atlas, `slope` the receiver's rise towards the sun per unit across. Returns the share of the sun reaching it.
float PfxSoftShadow(float2 uv, float receiverDepth, float2 tileMin, float2 tileMax, float2 slope, float unitsPerMetre, float turn,
    float sunTangent)
{
    const float shadowDepth = g_scene[16].w;
    const float texel = 4.0 / g_scene[29].x;
    const float searchRadius = clamp(kPfxOccluderReach * unitsPerMetre * sunTangent, texel, kPfxMaxRadiusTexels * texel);
    const float bias = (kPfxBiasTexels + abs(slope.x) + abs(slope.y)) * texel;

    float blockerHeight = 0.0;
    float blockers = 0.0;
    [unroll] for (int i = 0; i < kPfxBlockerSamples; ++i)
    {
        const float2 offset = PfxVogelDisc(i, kPfxBlockerSamples, turn) * searchRadius;
        const float plane = receiverDepth + shadowDepth * (dot(slope, offset) + bias + kPfxBiasPerOffset * length(offset));
        const float4 depths = g_ShadowTexture.Gather(g_samplerPoint_Clamp, clamp(uv + float2(offset.x, -offset.y) * 0.25, tileMin, tileMax));
        const float4 blocking = depths > plane ? 1.0 : 0.0;
        blockerHeight += dot(blocking, depths - plane);
        blockers += dot(blocking, 1.0);
    }
    if (blockers == 0.0)
    {
        return 1.0;
    }
    if (blockers == kPfxBlockerSamples * 4)
    {
        return 0.0;
    }
    const float radius = clamp(blockerHeight / (blockers * shadowDepth) * sunTangent, texel, searchRadius);
    float blocked = 0.0;
    [unroll] for (int j = 0; j < kPfxFilterSamples; ++j)
    {
        const float2 offset = PfxVogelDisc(j, kPfxFilterSamples, turn) * radius;
        const float plane = receiverDepth + shadowDepth * (dot(slope, offset) + bias + kPfxBiasPerOffset * length(offset));
        const float2 sampleUv = clamp(uv + float2(offset.x, -offset.y) * 0.25, tileMin, tileMax);
        blocked += g_ShadowTexture.SampleCmpLevelZero(g_samplerShadowCmp, sampleUv, plane);
    }
    return 1.0 - blocked / kPfxFilterSamples;
}

// Their SunShadow's soft branch for our pass: `cas` = PickCascade's (level, x, y, compare depth), `atlasUv` = CascadeAtlasUv's
// (their uv), `screen` = the pixel's screen position (clip / w - centre offset), `pixelStep` = its ddx / ddy (taken outside any
// branch by the caller), `pixel` = SV_Position.xy - 0.5. `sunTangent` = tan(their sun size / 2); `frame` turns the discs.
float PfxSunPcss(float4 cas, float2 atlasUv, float3 viewPos, float2 screen, float2 pixelStep, float2 pixel, float sunTangent, float frame)
{
    const float res = g_scene[29].x;
    const float texel = 1.0 / res;
    const float level = cas.x;
    const float row = saturate(level - 1.0);
    const float2 tileMin = float2(level / 2.0 - row, row * 0.5) + texel;
    const float2 tileMax = tileMin + 0.5 - texel * 2.0;
    // cascade 0 is the shadow projection's own scale; cascades 1-3 scale it by m_cascades[3].xyz
    const float scale = level < 0.5 ? 1.0 : (level < 1.5 ? g_scene[19].x : (level < 2.5 ? g_scene[19].y : g_scene[19].z));
    const float unitsPerMetre = length(g_scene[12].xyz) * scale;
    // the receiver's tangents from its neighbours' depth, then its plane in cascade units
    const int2 p = int2(pixel + 0.5);
    const float3 left = PfxViewPosition(screen - float2(pixelStep.x, 0.0), g_DepthTexture.Load(int3(p - int2(1, 0), 0)).x);
    const float3 right = PfxViewPosition(screen + float2(pixelStep.x, 0.0), g_DepthTexture.Load(int3(p + int2(1, 0), 0)).x);
    const float3 above = PfxViewPosition(screen - float2(0.0, pixelStep.y), g_DepthTexture.Load(int3(p - int2(0, 1), 0)).x);
    const float3 below = PfxViewPosition(screen + float2(0.0, pixelStep.y), g_DepthTexture.Load(int3(p + int2(0, 1), 0)).x);
    const float3 tangentX = PfxTangent(viewPos, left, right);
    const float3 tangentY = PfxTangent(viewPos, above, below);
    const float3x3 toCascade = float3x3(g_scene[12].xyz, g_scene[13].xyz, g_scene[14].xyz);
    const float3 normal = cross(mul(toCascade, tangentX), mul(toCascade, tangentY));
    const float2 slope = clamp(-normal.xy * normal.z / max(normal.z * normal.z, 1e-12), -kPfxMaxSlope, kPfxMaxSlope);
    const float turn = 6.2831853 * PfxInterleavedGradientNoise(pixel + 5.588238 * frame);
    return PfxSoftShadow(atlasUv, cas.w, tileMin, tileMax, slope, unitsPerMetre, turn, sunTangent);
}
