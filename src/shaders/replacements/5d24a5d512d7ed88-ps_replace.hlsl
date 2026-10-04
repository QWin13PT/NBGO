// ORIGINAL_HASH: 5d24a5d512d7ed88
// GAME_BUILD: 1.0.15.4
// Spatial GTAO-lite (horizon search) for the SSAO generate slot.
// Rotates slices with Fox inReflectTex (128²) so the existing blur can denoise.
// .y = raw device depth, like Fox (o0.y = centerDepth): the blur CS and upsample CS 627c
// use it as their bilateral edge key. Sky: depth 0 -> (1, 0), as Fox.
// No temporal (no velocity). No bent normals (combine only reads R8 occlusion).
// Camera + normals exactly as Fox AmbientObscuranceSSAO_ps (asm 5d24, 2026-10-04):
//   screen = TEXCOORD0.xy / TEXCOORD0.w - cPSScene[28].xy   (VS clip pos, camera centre offset)
//   view.z = proj.z / (depth - proj.w), view.xy = screen * proj.xy * view.z   (proj = cPSScene[21])
//   normal: xy = rg*2-1, z = 2*b*b - 1, xy rescaled to unit length (DecodeViewSpaceNormal)
// proj.x is negative on this build (view x mirrored vs screen); normals live in the same space.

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
#ifndef MGSVCS_AO_RADIUS
#define MGSVCS_AO_RADIUS 2.0
#endif

#define MGSVCS_TREG_I(n) t##n
#define MGSVCS_TREG(n) MGSVCS_TREG_I(n)

Texture2D inDepthBuffer : register(MGSVCS_TREG(MGSVCS_DEPTH_SLOT));
Texture2D inNormalBuffer : register(MGSVCS_TREG(MGSVCS_NORMAL_SLOT));
Texture2D inReflectTex : register(MGSVCS_TREG(MGSVCS_REFLECT_SLOT));

cbuffer cPSScene : register(b2)
{
    float4 g_scene[30];
};

static const int kSlices = 4;
static const int kSteps = 4;
static const float kPi = 3.14159265;
static const float kStepPx = 4.0;

// Screen position of a full-res pixel: Fox's value at this half-res pixel centre (= full-res
// coordinate 2i+1) plus a linear step per full-res pixel (fullscreen triangle, so exact).
static float2 g_screen0;
static float2 g_screenStep;
static float2 g_centreFull;

float3 MgsvcsViewPos(int2 px, float depth)
{
    float4 proj = g_scene[21];
    float2 screen = g_screen0 + ((float2(px) + 0.5) - g_centreFull) * g_screenStep;
    float z = proj.z / (depth - proj.w);
    return float3(screen * proj.xy * z, z);
}

float3 MgsvcsDecodeNormal(float3 enc)
{
    float2 nxy = enc.xy * 2.0 - 1.0;
    float nz = enc.z * enc.z * 2.0 - 1.0;
    float s = saturate(1.0 - nz * nz);
    nxy *= sqrt(s) * rsqrt(max(dot(nxy, nxy), 1e-8));
    return float3(nxy, nz);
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
        float3 sample_pos = MgsvcsViewPos(tap, d2);
        float3 omega = sample_pos - pos;
        float dist2 = dot(omega, omega);
        float ndot = dot(normal, omega * rsqrt(dist2 + 1e-6));
        float falloff = saturate(1.0 - dist2 / (MGSVCS_AO_RADIUS * MGSVCS_AO_RADIUS));
        max_cos = max(max_cos, ndot * falloff);
    }
    return saturate(max_cos);
}

float4 main(float4 position : SV_Position, float4 clip : TEXCOORD0) : SV_Target
{
    // Derivatives before any early return (uniform control flow).
    g_screen0 = clip.xy / clip.w - g_scene[28].xy;
    g_screenStep = float2(ddx(g_screen0.x), ddy(g_screen0.y)) * 0.5;
    g_centreFull = position.xy * 2.0;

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

    float3 normal = MgsvcsDecodeNormal(inNormalBuffer.Load(int3(full_px, 0)).xyz);
    float nlen = length(normal);
    if (nlen < 1e-4)
    {
        return float4(1.0, depth, 0.0, saturate(position.w));
    }
    normal = normal / nlen;

    float3 pos = MgsvcsViewPos(full_px, depth);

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
