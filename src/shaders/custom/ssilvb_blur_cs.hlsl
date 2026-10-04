// Edge-aware blur for the half-res indirect light (ssilvb_cs.hlsl output). Our code.
// 5x5 taps weighted by view-depth similarity (alpha = view z), so light does not bleed across
// silhouettes. Replaces SSRT3's temporal + spatial denoiser (we have no reliable motion vectors).
// t0 = noisy GI (rgb, a = view z), u0 = blurred GI (same layout). b13 = sizes (x,y = half-res).

#ifndef MGSVCS_GI_BLUR_DEPTH
#define MGSVCS_GI_BLUR_DEPTH 0.05   // relative depth difference that halves a tap's weight
#endif

cbuffer cMgsvcsGi : register(b13)
{
    float4 g_size;
};

Texture2D g_in : register(t0);
RWTexture2D<float4> g_out : register(u0);

[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
    int2 size = int2(g_size.xy);
    if (any((int2)id.xy >= size))
    {
        return;
    }
    float4 c = g_in.Load(int3(id.xy, 0));
    if (c.a >= 1e5)
    {
        g_out[id.xy] = c;   // sky
        return;
    }
    float3 sum = 0;
    float wsum = 0;
    [unroll]
    for (int y = -2; y <= 2; ++y)
    {
        [unroll]
        for (int x = -2; x <= 2; ++x)
        {
            int2 p = clamp((int2)id.xy + int2(x, y) * 2, int2(0, 0), size - 1);
            float4 s = g_in.Load(int3(p, 0));
            float dz = abs(s.a - c.a) / max(c.a, 1e-3);
            float w = exp2(-dz / MGSVCS_GI_BLUR_DEPTH) * (1.0 / (1.0 + 0.25 * (x * x + y * y)));
            sum += s.rgb * w;
            wsum += w;
        }
    }
    g_out[id.xy] = float4(sum / max(wsum, 1e-6), c.a);
}
