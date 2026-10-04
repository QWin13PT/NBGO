// Edge-aware blur for the half-res indirect light (ssilvb_cs.hlsl output). Our code.
// 5x5 taps weighted by view-depth similarity, so light does not bleed across silhouettes. Replaces
// SSRT3's temporal + spatial denoiser (we have no reliable motion vectors).
// t0 = noisy GI (rgb = bounce, a = occluded fraction), t1 = full-res depth, u0 = blurred (same layout).
// b2 = cPSScene (view depth), b13 = sizes (x,y = half res, z,w = full res).

#ifndef MGSVCS_GI_BLUR_DEPTH
#define MGSVCS_GI_BLUR_DEPTH 0.05   // relative depth difference that halves a tap's weight
#endif

cbuffer cPSScene : register(b2)
{
    float4 g_scene[30];
};
cbuffer cMgsvcsGi : register(b13)
{
    float4 g_size;
};

Texture2D g_in : register(t0);
Texture2D<float> g_depth : register(t1);

// View depth at a half-res texel (its centre, sampled from full-res depth); 0 for sky.
float half_view_z(int2 p)
{
    float2 uv = (float2(p) + 0.5) / g_size.xy;
    int2 fp = clamp(int2(uv * g_size.zw), int2(0, 0), int2(g_size.zw) - 1);
    float d = g_depth.Load(int3(fp, 0));
    return d > 0.0 ? g_scene[21].z / (d - g_scene[21].w) : 0.0;
}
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
    float cz = half_view_z((int2)id.xy);
    if (cz <= 0.0)
    {
        g_out[id.xy] = c;   // sky
        return;
    }
    float4 sum = 0;
    float wsum = 0;
    [unroll]
    for (int y = -2; y <= 2; ++y)
    {
        [unroll]
        for (int x = -2; x <= 2; ++x)
        {
            int2 p = clamp((int2)id.xy + int2(x, y) * 2, int2(0, 0), size - 1);
            float4 s = g_in.Load(int3(p, 0));
            float dz = abs(half_view_z(p) - cz) / max(cz, 1e-3);
            float w = exp2(-dz / MGSVCS_GI_BLUR_DEPTH) * (1.0 / (1.0 + 0.25 * (x * x + y * y)));
            sum += s * w;
            wsum += w;
        }
    }
    g_out[id.xy] = sum / max(wsum, 1e-6);
}
