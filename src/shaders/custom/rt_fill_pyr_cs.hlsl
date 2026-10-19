// Hole fill from the nearest rays (Lighting v1 S3 follow-up, ADR-0044 B1): one level of the pull pyramid that lets a pixel
// without a ray result (the strip a fast turn uncovers, a moving thing) take the correction of the nearest pixels that have
// one, at any distance. Mip 0 is written by rt_resolve_cs.hlsl (u2): rgb = C x w, a = w, where C = the ray result / the sky
// model's guess at that pixel (what the rays found that the open sky does not tell: shelter, bounce) and w = 1 where a ray
// result belongs to the pixel. Each level is the 2 x 2 mean of the one below (premultiplied, so empty texels do not count);
// voxel_nf_blur_cs.hlsl FILL_PYRAMID reads it from fine to coarse. No light model in here: it carries whatever the rays
// computed, in every light (day, dusk, night, weather).
// t0 the level below (one mip), u0 this level.
Texture2D<float4> g_in : register(t0);
RWTexture2D<float4> g_out : register(u0);

[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
    uint ow;
    uint oh;
    g_out.GetDimensions(ow, oh);
    if (any(id.xy >= uint2(ow, oh)))
    {
        return;
    }
    uint iw;
    uint ih;
    g_in.GetDimensions(iw, ih);
    float4 s = 0.0;
    [unroll]
    for (uint dy = 0; dy < 2; ++dy)
    {
        [unroll]
        for (uint dx = 0; dx < 2; ++dx)
        {
            uint2 q = min(id.xy * 2 + uint2(dx, dy), uint2(iw - 1, ih - 1));
            s += g_in.Load(int3(q, 0));
        }
    }
    g_out[id.xy] = s * 0.25;
}
