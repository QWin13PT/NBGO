// RTGI denoise + merge (ADR-0039 step 5): edge-aware 5 x 5 blur of the half-res voxel bounce (depth and normal weights, spatial only,
// no history), added to the existing GI target (SSILVB bounce + occlusion, or zeros with GI off). The result goes to the raw GI slot,
// which the combine then reads (gi_draw binds it when this pass ran).
// t0 depth, t1 Fox G-buffer normal, t2 raw voxel bounce (half res), t3 blurred GI target (half res), u0 output; b2 cPSScene, b13 sizes.
cbuffer cPSScene : register(b2)
{
    float4 g_scene[30];
};
cbuffer cMgsvcsVgi : register(b12)
{
    float4 g_vgi;   // w = share of the screen-space GI bounce kept while RTGI runs (avoids counting the same bounce twice)
};
cbuffer cMgsvcsGi : register(b13)
{
    float4 g_size;
};

Texture2D<float> g_depth : register(t0);
Texture2D g_normal : register(t1);
Texture2D g_in : register(t2);
Texture2D g_base : register(t3);
RWTexture2D<float4> g_out : register(u0);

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
    float4 base = g_base.Load(int3(id.xy, 0));
    int2 fmax = int2(g_size.zw) - 1;
    int2 cpx = clamp(int2(id.xy) * 2 + 1, int2(0, 0), fmax);
    float dc = g_depth.Load(int3(cpx, 0));
    float3 bounce = 0.0;
    float share = g_vgi.w;
    if (dc > 0.0)
    {
        float zc = ViewZ(dc);
        // beyond the RTGI reach the voxel bounce does not cover: keep the screen-space bounce in full there
        share = lerp(g_vgi.w, 1.0, saturate((zc - g_vgi.y * 0.5) / max(g_vgi.y * 0.5, 1.0)));
        float3 nc = Nrm(cpx);
        float3 sum = 0.0;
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
                sum += g_in.Load(int3(hp, 0)).rgb * w;
                wsum += w;
            }
        }
        bounce = wsum > 1e-4 ? sum / wsum : g_in.Load(int3(id.xy, 0)).rgb;
    }
    bounce = all(bounce == bounce) && all(abs(bounce) < 1e4) ? bounce : 0.0;   // never NaN / Inf
    g_out[id.xy] = float4(base.rgb * share + bounce, base.a);
}
