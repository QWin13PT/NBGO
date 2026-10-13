// The sky as the water sees it (water review 2026-10-12, visual item A; ADR-0031 amendment 7). Fox draws its sky dome, clouds, sun
// and moon right after the lighting combine and before the sea (FINDINGS "Real sky in the reflections"), so the copy of the frame
// the sea takes at its first draw already holds the real sky. Each frame this pass folds the sky pixels of that copy into a
// persistent map of the upper hemisphere (water_common.hlsli WSkyPanoDir / WSkyPanoUv): every texel whose direction is on screen
// and lands on a far-plane pixel (depth 0, reversed Z) moves toward that colour; texels out of view keep what they last saw and
// slowly lose confidence (a), so a sky that changed while the camera looked elsewhere fades back to the sea's own sky colours.
// One thread per texel (512 x 128). Inputs: b0 Fox's cPSSystem, b2 cPSScene of the sea's draw (projection, eye), b10 settings,
// t0 the frame copy (encoded colour), t1 Fox's depth, t2 last frame's map, s0 linear clamp. Output u0 (RGBA16F).
#include "water_common.hlsli"

cbuffer cSkyPano : register(b10)
{
    float4 g_sp0;   // x blend toward the new sky per frame (0..1), y confidence lost per frame for directions out of view, z 1 = reset
};

Texture2D g_frame : register(t0);
Texture2D g_depthT : register(t1);
Texture2D<float4> g_panoPrev : register(t2);
SamplerState g_linClamp : register(s0);
RWTexture2D<float4> g_panoOut : register(u0);

[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
    float2 uvP = (float2(id.xy) + 0.5) / float2(W_SKYPANO_W, W_SKYPANO_H);
    float3 d = WSkyPanoDir(uvP);
    float4 prev = g_sp0.z > 0.5 ? float4(0.0, 0.0, 0.0, 0.0) : g_panoPrev.Load(int3(id.xy, 0));
    float4 outv = float4(prev.rgb, prev.a * (1.0 - g_sp0.y));
    float2 suv;
    float vz;
    if (WProjectToUv(g_eyepos.xyz + d * 20000.0, suv, vz) && all(suv > 0.002) && all(suv < 0.998))
    {
        float2 texScale = g_renderInfo.xy * g_renderBuffer.zw;   // viewport uv -> texture uv (buffers can be larger than the view)
        float2 tuv = suv * texScale;
        float2 dsz;
        g_depthT.GetDimensions(dsz.x, dsz.y);
        float depth = g_depthT.Load(int3(int2(tuv * dsz), 0)).x;
        if (depth <= 0.0)
        {
            float3 c = g_frame.SampleLevel(g_linClamp, tuv, 0).rgb;
            float k = prev.a > 0.01 ? g_sp0.x : 1.0;   // first sight: take it at once
            outv = float4(lerp(prev.rgb, c, k), 1.0);
        }
    }
    g_panoOut[id.xy] = outv;
}

// Second pass, one group of 128 threads (one per elevation row): the mean of the directions seen in each row, and for rows never seen
// the nearest seen row with a confidence that falls off over 16 rows. The sky changes mostly with elevation, so this fills the
// directions just outside the view (no seam where the map's coverage ends) and the elevations above it (the reflection of steep
// views: looking down at the sea mirrors the sky high above the screen). Input t0 = this frame's map, output u0 = 1 x 128 RGBA16F.
Texture2D<float4> g_panoIn : register(t0);
RWTexture2D<float4> g_rowsOut : register(u0);
groupshared float4 gs_row[128];

[numthreads(1, 128, 1)]
void rows_main(uint3 id : SV_DispatchThreadID)
{
    uint y = id.y;
    float3 sum = 0.0;
    float wsum = 0.0;
    for (uint x = 0; x < 512; ++x)
    {
        float4 p = g_panoIn.Load(int3(x, y, 0));
        sum += p.rgb * p.a;
        wsum += p.a;
    }
    gs_row[y] = wsum > 1.0 ? float4(sum / wsum, 1.0) : float4(0.0, 0.0, 0.0, 0.0);
    GroupMemoryBarrierWithGroupSync();
    float4 r = gs_row[y];
    if (r.a <= 0.0)
    {
        for (int k = 1; k < 128; ++k)
        {
            int a = int(y) - k, b = int(y) + k;
            float4 q = a >= 0 && gs_row[a].a > 0.0 ? gs_row[a] : (b < 128 && gs_row[b].a > 0.0 ? gs_row[b] : float4(0.0, 0.0, 0.0, 0.0));
            if (q.a > 0.0)
            {
                r = float4(q.rgb, exp(-float(k) / 16.0));
                break;
            }
        }
    }
    g_rowsOut[uint2(0, y)] = r;
}
