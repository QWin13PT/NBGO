// ORIGINAL_HASH: 5d24a5d512d7ed88
// GAME_BUILD: 1.0.15.4
// Spatial GTAO-lite (horizon search) for the SSAO generate slot.
// Rotates slices with Fox inReflectTex (128²) so the existing blur can denoise.
// .y = raw device depth, like Fox (o0.y = centerDepth): the blur CS and upsample CS 627c
// use it as their bilateral edge key. Sky: depth 0 -> (1, 0), as Fox.
// No temporal (no velocity). No bent normals (combine only reads R8 occlusion).
// HYPOTHESIS: D24 inDepthBuffer is reversed-Z like scene D32; RGB normals are view-space.

#ifndef MGSVCS_DEPTH_SLOT
#define MGSVCS_DEPTH_SLOT 0
#endif
#ifndef MGSVCS_NORMAL_SLOT
#define MGSVCS_NORMAL_SLOT 1
#endif
#ifndef MGSVCS_REFLECT_SLOT
#define MGSVCS_REFLECT_SLOT 2
#endif
#ifndef MGSVCS_AO_INTENSITY
#define MGSVCS_AO_INTENSITY 1.0
#endif
#ifndef MGSVCS_ZNEAR
#define MGSVCS_ZNEAR 0.1
#endif
#ifndef MGSVCS_FOV_DEG
#define MGSVCS_FOV_DEG 60.0
#endif

#define MGSVCS_TREG_I(n) t##n
#define MGSVCS_TREG(n) MGSVCS_TREG_I(n)

Texture2D inDepthBuffer : register(MGSVCS_TREG(MGSVCS_DEPTH_SLOT));
Texture2D inNormalBuffer : register(MGSVCS_TREG(MGSVCS_NORMAL_SLOT));
Texture2D inReflectTex : register(MGSVCS_TREG(MGSVCS_REFLECT_SLOT));

static const int kSlices = 4;
static const int kSteps = 4;
static const float kPi = 3.14159265;
static const float kStepPx = 4.0;

float3 MgsvcsViewPos(float2 uv, float depth, uint width, uint height)
{
    float z = MGSVCS_ZNEAR / max(depth, 1e-6);
    float2 ndc = uv * float2(2.0, -2.0) + float2(-1.0, 1.0);
    float aspect = (float)width / max((float)height, 1.0);
    float tanHalf = tan(MGSVCS_FOV_DEG * (kPi / 180.0) * 0.5);
    return float3(ndc.x * tanHalf * aspect * z, ndc.y * tanHalf * z, z);
}

float HorizonCos(
    int2 full_px,
    float2 dir,
    float3 pos,
    float3 normal,
    uint width,
    uint height)
{
    float max_cos = 0.0;
    [unroll]
    for (int step = 1; step <= kSteps; step++)
    {
        int2 tap = full_px + int2(dir * (kStepPx * (float)step));
        tap = clamp(tap, int2(0, 0), int2((int)width - 1, (int)height - 1));
        float d2 = inDepthBuffer.Load(int3(tap, 0)).r;
        if (d2 < 1e-5 || d2 > 0.999)
        {
            continue;
        }
        float2 uv2 = (float2(tap) + 0.5) / float2(width, height);
        float3 sample_pos = MgsvcsViewPos(uv2, d2, width, height);
        float3 omega = sample_pos - pos;
        float dist2 = dot(omega, omega);
        float ndot = dot(normal, omega * rsqrt(dist2 + 1e-6));
        float falloff = saturate(1.0 - dist2 / 9.0);
        max_cos = max(max_cos, ndot * falloff);
    }
    return saturate(max_cos);
}

float4 main(float4 position : SV_Position) : SV_Target
{
    uint width = 1;
    uint height = 1;
    inDepthBuffer.GetDimensions(width, height);

    int2 full_px = int2(position.xy) * 2;
    full_px = clamp(full_px, int2(0, 0), int2((int)width - 1, (int)height - 1));

    float depth = inDepthBuffer.Load(int3(full_px, 0)).r;
    if (depth < 1e-5 || depth > 0.999)
    {
        return float4(1.0, depth, 0.0, saturate(position.w));
    }

    float3 normal = inNormalBuffer.Load(int3(full_px, 0)).xyz * 2.0 - 1.0;
    float nlen = length(normal);
    if (nlen < 1e-4)
    {
        return float4(1.0, depth, 0.0, saturate(position.w));
    }
    normal = normal / nlen;

    float2 uv = (float2(full_px) + 0.5) / float2(width, height);
    float3 pos = MgsvcsViewPos(uv, depth, width, height);

    float noise = inReflectTex.Load(int3(full_px.x & 127, full_px.y & 127, 0)).r;
    float rot = noise * (2.0 * kPi);

    float vis = 0.0;
    [unroll]
    for (int slice = 0; slice < kSlices; slice++)
    {
        float ang = rot + (slice * kPi / (float)kSlices);
        float2 dir = float2(cos(ang), sin(ang));
        float h_pos = HorizonCos(full_px, dir, pos, normal, width, height);
        float h_neg = HorizonCos(full_px, -dir, pos, normal, width, height);
        vis += 1.0 - 0.5 * (h_pos + h_neg);
    }
    vis /= (float)kSlices;
    vis = pow(saturate(vis), max((float)MGSVCS_AO_INTENSITY, 0.01));
    return float4(vis, depth, 0.0, saturate(position.w));
}
