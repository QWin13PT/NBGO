// Edge-aware 5 x 5 blur of the two half-res near-field results (voxel_nf_cs.hlsl): depth and normal weights so light does not
// bleed across silhouettes. Spatial only (no history).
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
                sb += g_inB.Load(int3(hp, 0)) * w;
                sr += g_inR.Load(int3(hp, 0)) * w;
                wsum += w;
            }
        }
        if (wsum > 1e-4)
        {
            b = sb / wsum;
            r = sr / wsum;
        }
    }
    g_outB[id.xy] = b;
    g_outR[id.xy] = r;
}
