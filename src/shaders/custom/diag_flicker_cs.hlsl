// Diagnostics (2026-10-22, analysis/lighting_stability_review.md): the flicker meter. In photo mode with the camera still,
// whatever changes in the lit image from one frame to the next is flicker: shadows, GI, contact shadows, AO, anything. Runs on a
// copy of the combine's output (tone-mapped, before the sky, post effects, film grain and anti-aliasing), at half resolution
// (2 x 2 mean luminance). The value it is compared with is the one stored 16 frames ago for the same DLAA jitter phase (the
// camera jitter cycles through 16 positions), or last frame's when there is no jitter, so the jitter itself does not count.
// mgsvcs_diag.h dispatches it; counts accumulate (read back as differences on the CPU).

Texture2D<float4> g_img : register(t0);            // the combine's output (copy), full resolution
RWTexture2DArray<float> g_ring : register(u0);     // half-res luminance, one slice per jitter phase
RWByteAddressBuffer g_count : register(u1);        // [0] compared, [1] changed > 3 %, [2] changed > 10 %, [3] sum |dY| x 1024

cbuffer cDiagFlicker : register(b0)
{
    uint2 g_half;    // half-res size
    uint g_slice;    // this frame's jitter phase (0 without jitter)
    uint g_valid;    // 1: the slice holds a still frame of the same phase (compare), 0: only store
};

groupshared uint gs_n[4];

[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID, uint gi : SV_GroupIndex)
{
    if (gi < 4)
    {
        gs_n[gi] = 0;
    }
    GroupMemoryBarrierWithGroupSync();
    if (all(id.xy < g_half))
    {
        const int2 p = int2(id.xy) * 2;
        const float3 w = float3(0.2126, 0.7152, 0.0722);
        float y = dot(g_img.Load(int3(p, 0)).rgb, w) + dot(g_img.Load(int3(p + int2(1, 0), 0)).rgb, w) +
            dot(g_img.Load(int3(p + int2(0, 1), 0)).rgb, w) + dot(g_img.Load(int3(p + int2(1, 1), 0)).rgb, w);
        y *= 0.25;
        const uint3 at = uint3(id.xy, g_slice);
        const float prev = g_ring[at];
        g_ring[at] = y;
        if (g_valid != 0u)
        {
            const float d = abs(y - prev);
            uint dummy;
            InterlockedAdd(gs_n[0], 1u, dummy);
            InterlockedAdd(gs_n[1], d > 0.03 ? 1u : 0u, dummy);
            InterlockedAdd(gs_n[2], d > 0.10 ? 1u : 0u, dummy);
            InterlockedAdd(gs_n[3], (uint)(d * 1024.0 + 0.5), dummy);
        }
    }
    GroupMemoryBarrierWithGroupSync();
    if (gi < 4 && gs_n[gi] != 0u)
    {
        uint dummy;
        g_count.InterlockedAdd(gi * 4u, gs_n[gi], dummy);
    }
}
