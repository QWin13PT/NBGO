// Applies the half-res voxel AO to Fox's AMBIENT light only (ADR-0038 step 3). Drawn right after Fox's BilateralUpscale2x2 draw, which
// writes the whole ambient (probes + sky) into both full-res light buffers before any lamp or the sun is added; multiply blending
// (dest * src) then darkens ambient diffuse (SV_Target0) and, less, ambient specular (SV_Target1). Edge-aware 4-tap upsample.
// t0 half-res visibility, t1 full-res depth, b12 camera/blend params, b13 sizes; compile with AMB_VS (fullscreen triangle from SV_VertexID) or AMB_PS.
cbuffer cMgsvcsGi : register(b13)
{
    float4 g_size;   // x,y half-res size, z,w full-res size
};
cbuffer cMgsvcsApply : register(b12)
{
    float4 g_cam;    // x, y = projection param z, w (view z = x / (depth - y)), z = specular share (0..1)
};

Texture2D<float> g_vis : register(t0);
Texture2D<float> g_depth : register(t1);

#ifdef AMB_VS
float4 main(uint id : SV_VertexID) : SV_Position
{
    float2 uv = float2((id << 1) & 2, id & 2);
    return float4(uv * float2(2.0, -2.0) + float2(-1.0, 1.0), 0.0, 1.0);
}
#endif

struct Out
{
    float4 diffuse : SV_Target0;
    float4 specular : SV_Target1;
};

float ViewZ(float d)
{
    return g_cam.x / (d - g_cam.y);
}

#ifdef AMB_PS
Out main(float4 pos : SV_Position)
{
    Out o;
    int2 fpx = int2(pos.xy);
    float d = g_depth.Load(int3(fpx, 0));
    float vis = 1.0;
    if (d > 0.0)
    {
        float zc = ViewZ(d);
        int2 hs = int2(g_size.xy);
        float2 hp = (float2(fpx) + 0.5) * 0.5 - 0.5;
        int2 h0 = int2(floor(hp));
        float2 f = hp - float2(h0);
        float sum = 0.0;
        float wsum = 0.0;
        [unroll]
        for (int i = 0; i < 4; ++i)
        {
            int2 h = clamp(h0 + int2(i & 1, i >> 1), int2(0, 0), hs - 1);
            int2 fp = clamp(h * 2 + 1, int2(0, 0), int2(g_size.zw) - 1);
            float dd = g_depth.Load(int3(fp, 0));
            float wb = ((i & 1) ? f.x : 1.0 - f.x) * ((i >> 1) ? f.y : 1.0 - f.y);
            float wz = dd > 0.0 ? exp(-abs(ViewZ(dd) - zc) / (0.03 * zc + 0.05)) : 0.0;
            float w = wb * wz + 1e-4 * wb;
            sum += g_vis.Load(int3(h, 0)) * w;
            wsum += w;
        }
        vis = sum / wsum;
    }
    o.diffuse = float4(vis, vis, vis, 1.0);
    float s = lerp(1.0, vis, saturate(g_cam.z));
    o.specular = float4(s, s, s, 1.0);
    return o;
}
#endif
