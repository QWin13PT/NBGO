// Screen-space indirect lighting with a visibility bitmask (SSILVB), half resolution.
// Technique: Therrien, Levesque, Gilet, "Screen Space Indirect Lighting with Visibility Bitmask" (2023).
// Code adapted from SSRT3 (MIT, (c) 2024 CDRIN; reference/ssilvb/), HorizonSampling() /
// ComputeOccludedBitfield() / CSMain(), with these MGSV-CS changes:
//   - inputs are Fox's G-buffer and light buffers (this frame), not Unity pyramids; no mips;
//   - no probe/sky fallback (Fox's own ambient already lights the scene);
//   - no temporal offsets (no reliable motion vectors), so 4 slice rotations by default;
//   - view space built in SSRT3's convention (x right, y down, z forward, aligned with screen uv);
//     Fox's normals are converted into it (see fox_normal_gi).
//   - output alpha = linear view depth for the edge-aware blur/upsample.
//
// Inputs (bound by the plugin at Fox's lighting-combine draw):
//   t0 depth (D32 reversed-Z, full res)   t1 Fox G-buffer normal (from the sun pass, full res)
//   t2 Fox diffuse light (RGBA16F)        t3 Fox albedo (BGRA8)
//   b2 cPSScene (projection rows 4..7, projectionParam [21])   b12 ours: live settings   b13 ours: sizes
// Output: u0 half-res RGBA16F: rgb = indirect diffuse light (same units as Fox's diffuse buffer),
//         a = occluded fraction of the hemisphere from the visibility bitmask (AO = 1 - a).
// t4 = last frame's blurred result (multi-bounce feedback; same screen position, no reprojection).

#define MAX_RAY 32
#define TILE_SIZE 8

// Live settings (menu / INI), updated every frame by the plugin. b12 is unused by Fox here.
cbuffer cMgsvcsGiParams : register(b12)
{
    float4 g_p0;   // x intensity, y radius (m), z thickness (m), w sample spacing exponent
    float4 g_p1;   // x backface, y steps, z directions, w AO-on-indirect-only (combine)
    float4 g_p2;   // combine only: x view, y bounce saturation, z AO strength, w AO source
    float4 g_p3;   // x multi-bounce (0..1)
};
#define MGSVCS_GI_INTENSITY g_p0.x
// radius < 0 (ADR-0044 A2): the ray-traced GI owns the shade beyond |radius|, so it is a hard world-space limit: samples
// farther than that from the pixel neither occlude nor bounce (the march's 20-pixel minimum alone reaches metres far away)
#define MGSVCS_GI_RADIUS abs(g_p0.y)
#define MGSVCS_GI_HARD_LIMIT (g_p0.y < 0.0)
#define MGSVCS_GI_THICKNESS g_p0.z
#define MGSVCS_GI_EXP g_p0.w
#define MGSVCS_GI_BACKFACE g_p1.x
#define MGSVCS_GI_STEPS ((uint)g_p1.y)
#define MGSVCS_GI_ROTATIONS ((int)g_p1.z)

#ifndef MGSVCS_GI_DEBUG_NORMALS
#define MGSVCS_GI_DEBUG_NORMALS 0
#endif

static const float PI = 3.14159265;
static const float HALF_PI = 1.57079633;

cbuffer cPSScene : register(b2)
{
    float4 g_scene[30];
};
cbuffer cMgsvcsGi : register(b13)
{
    float4 g_size;   // x,y = half-res size, z,w = full-res size
};

Texture2D<float> g_depth : register(t0);
Texture2D g_normal : register(t1);
Texture2D g_diffuse : register(t2);
Texture2D g_albedo : register(t3);
Texture2D g_prevGi : register(t4);   // half res, last frame (intensity applied)
RWTexture2D<float4> g_out : register(u0);

// Fox view depth from raw reversed-Z depth (NGetViewPos: z = pp.z / (d - pp.w)).
float view_z(float d)
{
    return g_scene[21].z / (d - g_scene[21].w);
}

int2 full_px(float2 uv)
{
    return clamp(int2(uv * g_size.zw), int2(0, 0), int2(g_size.zw) - 1);
}

// SSRT3-style view position from screen uv: x grows with uv.x, y grows with uv.y, z = depth.
// Scale from Fox's projection: |P00| = row 4 x, |P11| = row 5 y (VERIFIED decode).
float3 pos_vs(float2 uv)
{
    float z = view_z(g_depth.Load(int3(full_px(uv), 0)));
    float2 inv = float2(1.0 / abs(g_scene[4].x), 1.0 / abs(g_scene[5].y));
    return float3((uv * 2.0 - 1.0) * inv * z, z);
}

// Fox's G-buffer normal (DecodeViewSpaceNormal in the sun PS) lives in Fox's reconstruction space,
// whose x and y point against screen uv (projection x scale and pp.x are negative; clip y is up).
// SSRT3's space is that space rotated 180 degrees about z, so negate x and y.
float3 fox_normal_gi(int2 px)
{
    float3 enc = g_normal.Load(int3(px, 0)).xyz;
    float2 xy = enc.xy * 2.0 - 1.0;
    float z = enc.z * enc.z * 2.0 - 1.0;
    float k = 1.0 - z * z;
    xy *= k * rsqrt(max(dot(xy, xy) * k, 1e-12));
    return normalize(float3(-xy, z));
}

// Lit colour leaving a surface toward the shading point: Fox's diffuse light x albedo.
float3 light_color(float2 uv)
{
    int2 px = full_px(uv);
    float3 diffuseLight = g_diffuse.Load(int3(px, 0)).rgb;
    // Multi-bounce: last frame's bounce at this spot, with the artistic intensity divided back out so
    // the feedback gain stays below 1 (albedo x occluded fraction < 1) and cannot run away.
    if (g_p3.x > 0.0 && MGSVCS_GI_INTENSITY > 0.0)
    {
        int2 hpx = clamp(int2(uv * g_size.xy), int2(0, 0), int2(g_size.xy) - 1);
        diffuseLight += min(g_prevGi.Load(int3(hpx, 0)).rgb, 64.0) * (g_p3.x / MGSVCS_GI_INTENSITY);
    }
    return diffuseLight * g_albedo.Load(int3(px, 0)).rgb;
}

float SpatialOffsets(int2 position)
{
    return 0.25 * (float)((position.y - position.x) & 3);
}

float GradientNoise(float2 position)
{
    return frac(52.9829189 * frac(dot(position, float2(0.06711056, 0.00583715))));
}

float2 GTAOFastAcos(float2 x)
{
    float2 outVal = -0.156583 * abs(x) + HALF_PI;
    outVal *= sqrt(1.0 - abs(x));
    return x >= 0 ? outVal : PI - outVal;
}

uint ComputeOccludedBitfield(float minHorizon, float maxHorizon, inout uint globalOccludedBitfield,
    out uint numOccludedZones)
{
    uint startHorizonInt = (uint)(minHorizon * MAX_RAY);
    uint angleHorizonInt = (uint)ceil(saturate(maxHorizon - minHorizon) * MAX_RAY);
    uint angleHorizonBitfield = angleHorizonInt > 0 ? (0xFFFFFFFF >> ((32 - MAX_RAY) + (MAX_RAY - angleHorizonInt))) : 0;
    uint currentOccludedBitfield = angleHorizonBitfield << startHorizonInt;
    currentOccludedBitfield = currentOccludedBitfield & (~globalOccludedBitfield);
    globalOccludedBitfield = globalOccludedBitfield | currentOccludedBitfield;
    numOccludedZones = countbits(currentOccludedBitfield);
    return currentOccludedBitfield;
}

float3 HorizonSampling(bool directionIsRight, float3 posVS, float2 slideDir_TexelSize, float initialRayStep,
    float2 uv, float3 viewDir, float3 normalVS, float n, inout uint globalOccludedBitfield, float halfProjScale)
{
    float stepRadius = max((MGSVCS_GI_RADIUS * halfProjScale) / posVS.z, (float)MGSVCS_GI_STEPS);
    stepRadius /= ((float)MGSVCS_GI_STEPS + 1);
    float radiusVS = max(1, float(MGSVCS_GI_STEPS - 1)) * stepRadius;
    float samplingDirection = directionIsRight ? 1 : -1;
    float3 col = 0;

    [loop]
    for (uint j = 0; j < MGSVCS_GI_STEPS; j++)
    {
        float offset = pow(abs((stepRadius * (j + initialRayStep)) / radiusVS), MGSVCS_GI_EXP) * radiusVS;
        float2 uvOffset = slideDir_TexelSize * max(offset, 1 + j);
        float2 sampleUV = uv + uvOffset * samplingDirection;

        if (sampleUV.x <= 0 || sampleUV.y <= 0 || sampleUV.x >= 1 || sampleUV.y >= 1)
        {
            break;
        }

        float3 samplePosVS = pos_vs(sampleUV);
        float3 toSample = samplePosVS - posVS;
        if (MGSVCS_GI_HARD_LIMIT && dot(toSample, toSample) > MGSVCS_GI_RADIUS * MGSVCS_GI_RADIUS)
        {
            continue;   // nearer samples further along can still be in reach (a thin object in front)
        }
        float3 pixelToSample = normalize(toSample);
        float3 pixelToSampleBackface = normalize((samplePosVS - (viewDir * MGSVCS_GI_THICKNESS)) - posVS);

        float2 frontBackHorizon = float2(dot(pixelToSample, viewDir), dot(pixelToSampleBackface, viewDir));
        frontBackHorizon = GTAOFastAcos(clamp(frontBackHorizon, -1, 1));
        frontBackHorizon = saturate(((samplingDirection * -frontBackHorizon) - n + HALF_PI) / PI);
        frontBackHorizon = directionIsRight ? frontBackHorizon.yx : frontBackHorizon.xy;

        uint numOccludedZones;
        ComputeOccludedBitfield(frontBackHorizon.x, frontBackHorizon.y, globalOccludedBitfield, numOccludedZones);

        if (numOccludedZones > 0)
        {
            float3 lightColor = light_color(sampleUV);
            if (dot(lightColor, float3(0.2126, 0.7152, 0.0722)) > 0.001)
            {
                float3 lightDirectionVS = pixelToSample;
                float normalDotLightDirection = saturate(dot(normalVS, lightDirectionVS));
                if (normalDotLightDirection > 0.001)
                {
                    float3 lightNormalVS = fox_normal_gi(full_px(sampleUV));
                    float lightNormalDotLightDirection = dot(lightNormalVS, -lightDirectionVS);
                    lightNormalDotLightDirection = MGSVCS_GI_BACKFACE > 0 && dot(lightNormalVS, viewDir) > 0
                        ? (sign(lightNormalDotLightDirection) < 0 ? abs(lightNormalDotLightDirection) * MGSVCS_GI_BACKFACE
                                                                    : abs(lightNormalDotLightDirection))
                        : saturate(lightNormalDotLightDirection);
                    col += (float(numOccludedZones) / float(MAX_RAY)) * lightColor * normalDotLightDirection *
                        lightNormalDotLightDirection;
                }
            }
        }
    }
    return col;
}

[numthreads(TILE_SIZE, TILE_SIZE, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
    if (any(id.xy >= (uint2)g_size.xy))
    {
        return;
    }
    float2 uv = (float2(id.xy) + 0.5) / g_size.xy;
    int2 fpx = full_px(uv);
    float deviceDepth = g_depth.Load(int3(fpx, 0));
    if (deviceDepth <= 1e-7)
    {
        g_out[id.xy] = float4(0, 0, 0, 0);   // sky (reversed-Z far = 0): no bounce, no occlusion
        return;
    }

    float3 posVS = pos_vs(uv);
    float3 normalVS = fox_normal_gi(fpx);
    float3 viewDir = normalize(-posVS);

#if MGSVCS_GI_DEBUG_NORMALS
    // Check of fox_normal_gi: compare with a normal rebuilt from depth in the same (GI) space.
    // Per axis: 1 = signs agree, 0 = disagree, 0.06 = undecided (component small). The SMAA view
    // (x4, x / (1 + x)) shows 1 -> ~white, 0.06 -> grey, 0 -> black: white = conversion correct.
    {
        float2 texel = 1.0 / g_size.xy;
        float3 px1 = pos_vs(uv + float2(texel.x, 0.0)) - posVS;
        float3 py1 = pos_vs(uv + float2(0.0, texel.y)) - posVS;
        float3 nd = normalize(cross(px1, py1));
        if (dot(nd, viewDir) < 0.0)
        {
            nd = -nd;   // face the camera
        }
        float3 agree = (nd * normalVS > 0.0) ? 1.0 : 0.0;
        agree = (abs(nd) < 0.3 || abs(normalVS) < 0.3) ? 0.06 : agree;
        g_out[id.xy] = float4(agree, 0.0);
        return;
    }
#endif
    // Pixels per view unit at depth 1 for this half-res target: 0.5 * height * |P11|.
    float halfProjScale = 0.5 * g_size.y * abs(g_scene[5].y);

    float noiseOffset = SpatialOffsets((int2)id.xy);
    float noiseDirection = GradientNoise((float2)id.xy);
    float initialRayStep = frac(noiseOffset);

    float3 col = 0;
    float occluded = 0;
    [loop]
    for (int i = 0; i < MGSVCS_GI_ROTATIONS; i++)
    {
        float rotationAngle = (i + noiseDirection) * (PI / (float)MGSVCS_GI_ROTATIONS);
        float3 sliceDir = float3(float2(cos(rotationAngle), sin(rotationAngle)), 0);
        float2 slideDir_TexelSize = sliceDir.xy / g_size.xy;
        uint globalOccludedBitfield = 0;

        float3 planeNormal = normalize(cross(sliceDir, viewDir));
        float3 tangent = cross(viewDir, planeNormal);
        float3 projectedNormal = normalVS - planeNormal * dot(normalVS, planeNormal);
        float3 projectedNormalNormalized = normalize(projectedNormal);

        float cos_n = clamp(dot(projectedNormalNormalized, viewDir), -1, 1);
        float n = -sign(dot(projectedNormal, tangent)) * acos(cos_n);

        col += HorizonSampling(true, posVS, slideDir_TexelSize, initialRayStep, uv, viewDir, normalVS, n,
            globalOccludedBitfield, halfProjScale);
        col += HorizonSampling(false, posVS, slideDir_TexelSize, initialRayStep, uv, viewDir, normalVS, n,
            globalOccludedBitfield, halfProjScale);
        occluded += float(countbits(globalOccludedBitfield)) / float(MAX_RAY);
    }
    col /= (float)MGSVCS_GI_ROTATIONS;
    occluded /= (float)MGSVCS_GI_ROTATIONS;
    col *= MGSVCS_GI_INTENSITY;
    g_out[id.xy] = float4(min(col, 64.0), saturate(occluded));
}
