// Bend Studio screen-space shadows: main compute shader (one per DispatchIndirect, up to 8 per frame).
// Uses WriteScreenSpaceShadow() from bend_sss_gpu.hlsli (Apache-2.0, (c) 2023 Sony Interactive
// Entertainment; adapted for SM5, see reference/bend_sss/PROVENANCE.md).
// Writes a full-res shadow mask (1 = lit, 0 = shadowed); the plugin clears it to 1 first, and our
// sun composite multiplies Fox's sun light by it.

#define WAVE_SIZE 64
#ifndef SAMPLE_COUNT
#define SAMPLE_COUNT 60
#endif
#ifndef HARD_SHADOW_SAMPLES
#define HARD_SHADOW_SAMPLES 4
#endif
#ifndef FADE_OUT_SAMPLES
#define FADE_OUT_SAMPLES 8
#endif
// FXC (SM5) has no __HLSL_VERSION, so set the HLSL sampling options Bend enables for DXC.
#define USE_HALF_PIXEL_OFFSET 1
#define USE_UV_PIXEL_BIAS 1

#ifndef MGSVCS_BEND_THICKNESS
#define MGSVCS_BEND_THICKNESS 0.005
#endif
#ifndef MGSVCS_BEND_BILINEAR
#define MGSVCS_BEND_BILINEAR 0.02
#endif
#ifndef MGSVCS_BEND_CONTRAST
#define MGSVCS_BEND_CONTRAST 4.0
#endif
#ifndef MGSVCS_BEND_DEBUG_WAVES
#define MGSVCS_BEND_DEBUG_WAVES 0
#endif

#include "bend_sss_gpu.hlsli"

cbuffer cMgsvcsBendDispatch : register(b12)
{
    int4 g_dispatch;   // x = dispatch index 0..7
};

Texture2D<float> g_depth : register(t0);            // Fox's depth (D32, reversed-Z: far = 0, near = 1)
StructuredBuffer<float4> g_data : register(t1);      // from bend_setup_cs: [0..7] wave offsets, [8] light coord
RWTexture2D<float> g_mask : register(u0);
SamplerState g_pointBorder : register(s0);           // point, clamp-to-border, border = 0 (far)

[numthreads(WAVE_SIZE, 1, 1)]
void main(int3 groupId : SV_GroupID, int groupThreadId : SV_GroupThreadID)
{
    DispatchParameters p;
    p.SetDefaults();
    p.SurfaceThickness = MGSVCS_BEND_THICKNESS;
    p.BilinearThreshold = MGSVCS_BEND_BILINEAR;
    p.ShadowContrast = MGSVCS_BEND_CONTRAST;
    p.DebugOutputWaveIndex = MGSVCS_BEND_DEBUG_WAVES != 0;
    p.LightCoordinate = g_data[8];
    p.WaveOffset = int2(g_data[g_dispatch.x].xy);
    p.FarDepthValue = 0.0;
    p.NearDepthValue = 1.0;
    uint w;
    uint h;
    g_depth.GetDimensions(w, h);
    p.InvDepthTextureSize = float2(1.0 / (float)w, 1.0 / (float)h);
    p.DepthTexture = g_depth;
    p.OutputTexture = g_mask;
    p.PointBorderSampler = g_pointBorder;
    WriteScreenSpaceShadow(p, groupId, groupThreadId);
}
