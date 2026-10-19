// Edge-aware 5 x 5 blur of the two half-res near-field results (voxel_nf_cs.hlsl): depth and normal weights so light does not
// bleed across silhouettes. Spatial only (no history).
// FILL_HOLES (ADR-0044 B1, the ray-traced GI on its own, rt_resolve_cs.hlsl): every sample is also weighted by its R.a (fade =
// "a ray result belongs to this pixel"), so pixels without one (fast turns, moving things) take their valid neighbours' light
// instead of passing Fox's ambient through; with no valid neighbour they stay neutral (Fox's ambient).
// FILL_PYRAMID (with FILL_HOLES; rt_resolve_cs.hlsl g_rtP2.z): the resolve marks a pixel without a ray result with a negative
// fade and its sky model's guess Rm in rgb. With no valid neighbour in the 5 x 5 it takes Rm x the nearest pixels' C (ray
// result / their guess) from the fill pyramid (t4, rt_fill_pyr_cs.hlsl; s0 linear), read from fine to coarse, so any hole,
// however wide (the strip of a fast turn), gets what the rays found nearby in this light; no rays anywhere: the guess alone.
// t0 depth, t1 Fox G-buffer normal, t2 raw B (H, T), t3 raw R (ratio, fade); u0 blurred B, u1 blurred R; b2 cPSScene, b13 sizes.
cbuffer cPSScene : register(b2)
{
    float4 g_scene[30];
};
cbuffer cMgsvcsGi : register(b13)
{
    float4 g_size;   // x,y half-res size, z,w full-res size
};

Texture2D<float> g_depth : register(t0);
Texture2D g_normal : register(t1);
Texture2D g_inB : register(t2);
Texture2D g_inR : register(t3);
RWTexture2D<float4> g_outB : register(u0);
RWTexture2D<float4> g_outR : register(u1);
#ifdef FILL_PYRAMID
Texture2D<float4> g_pyr : register(t4);
SamplerState g_lin : register(s0);

// the nearest rays' C at this pixel: each level's mean C (premultiplied by coverage) composited front to back, finest first
float3 PyrC(int2 hp, int2 hs)
{
    uint w;
    uint h;
    uint levels;
    g_pyr.GetDimensions(0, w, h, levels);
    float2 uv = (float2(hp) + 0.5) / float2(hs);
    float3 c = 0.0;
    float a = 0.0;
    [loop]
    for (uint l = 1; l < levels && a < 0.99; ++l)
    {
        float4 v = g_pyr.SampleLevel(g_lin, uv, (float)l);
        if (v.a > 1e-5)
        {
            float k = (1.0 - a) * saturate(v.a * 4.0);
            c += k * v.rgb / v.a;
            a += k;
        }
    }
    return a > 1e-4 ? c / a : float3(1.0, 1.0, 1.0);
}
#endif

float ViewZ(float d)
{
    return g_scene[21].z / (d - g_scene[21].w);
}

float3 Nrm(int2 fpx)
{
    float3 enc = g_normal.Load(int3(fpx, 0)).xyz;
    float2 nxy = enc.xy * 2.0 - 1.0;
    float nz = 2.0 * enc.z * enc.z - 1.0;
    float k = 1.0 - nz * nz;
    float2 n2 = (k * nxy) * rsqrt(max(dot(nxy, nxy) * k, 1e-12));
    return normalize(float3(n2, nz));
}

[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
    int2 hs = int2(g_size.xy);
    if (any(id.xy >= uint2(hs)))
    {
        return;
    }
    int2 fmax = int2(g_size.zw) - 1;
    int2 cpx = clamp(int2(id.xy) * 2 + 1, int2(0, 0), fmax);
    float dc = g_depth.Load(int3(cpx, 0));
    float4 b = g_inB.Load(int3(id.xy, 0));
    float4 r = g_inR.Load(int3(id.xy, 0));
    if (dc > 0.0)
    {
        float zc = ViewZ(dc);
        float3 nc = Nrm(cpx);
        float4 sb = 0.0;
        float4 sr = 0.0;
        float wsum = 0.0;
        [loop]
        for (int dy = -2; dy <= 2; ++dy)
        {
            for (int dx = -2; dx <= 2; ++dx)
            {
                int2 hp = clamp(int2(id.xy) + int2(dx, dy), int2(0, 0), hs - 1);
                int2 fp = clamp(hp * 2 + 1, int2(0, 0), fmax);
                float d = g_depth.Load(int3(fp, 0));
                if (d <= 0.0)
                {
                    continue;
                }
                float wz = exp(-abs(ViewZ(d) - zc) / (0.03 * zc + 0.05));
                float wn = pow(saturate(dot(Nrm(fp), nc)), 8.0);
                float w = wz * wn * exp(-0.18 * float(dx * dx + dy * dy));
                float4 rs = g_inR.Load(int3(hp, 0));
#ifdef FILL_HOLES
                w *= saturate(rs.a);
#endif
                sb += g_inB.Load(int3(hp, 0)) * w;
                sr += rs * w;
                wsum += w;
            }
        }
#ifdef FILL_PYRAMID
        if (wsum <= 1e-4 && r.a < 0.0)
        {
            r = float4(clamp(r.rgb * PyrC(int2(id.xy), hs), 0.0, 8.0), -r.a);   // 8: the resolve's own limit
        }
#elif defined(FILL_HOLES)
        if (wsum <= 1e-4 && saturate(r.a) <= 0.0)
        {
            // no valid neighbour on the same surface (a moving character, the edge of a fast turn): the light ratio of what is
            // around it, wider and regardless of depth, so it is not left with the game's flat ambient (13 x 13, every 2nd)
            [loop]
            for (int ey = -6; ey <= 6; ey += 2)
            {
                for (int ex = -6; ex <= 6; ex += 2)
                {
                    int2 hp = clamp(int2(id.xy) + int2(ex, ey), int2(0, 0), hs - 1);
                    float4 rs = g_inR.Load(int3(hp, 0));
                    float w = saturate(rs.a) * exp(-0.04 * float(ex * ex + ey * ey));
                    sb += g_inB.Load(int3(hp, 0)) * w;
                    sr += rs * w;
                    wsum += w;
                }
            }
            // still nothing (a strip at the screen edge that turned into view since the rays were traced): the nearest ring,
            // 16 .. 128 half-res pixels out, that holds valid results, so the edge of a dark place stays dark instead of
            // flashing to the game's brighter ambient for the frames the rays need to catch up
            [loop]
            for (int ring = 16; ring <= 128 && wsum <= 1e-4; ring *= 2)
            {
                for (int k = 0; k < 8; ++k)
                {
                    float a = 0.7853982 * float(k);
                    int2 hp = clamp(int2(id.xy) + int2(round(float2(cos(a), sin(a)) * float(ring))), int2(0, 0), hs - 1);
                    float4 rs = g_inR.Load(int3(hp, 0));
                    float w = saturate(rs.a);
                    sb += g_inB.Load(int3(hp, 0)) * w;
                    sr += rs * w;
                    wsum += w;
                }
            }
        }
#endif
        if (wsum > 1e-4)
        {
            b = sb / wsum;
            r = sr / wsum;
        }
    }
#ifdef FILL_PYRAMID
    r.a = abs(r.a);   // a hole marker that got no fill (no depth) leaves as its plain fade
#endif
    g_outB[id.xy] = b;
    g_outR[id.xy] = r;
}
