// Applies the half-res voxel AO to Fox's AMBIENT light only (ADR-0038 step 3). Drawn right after Fox's BilateralUpscale2x2 draw, which
// writes the whole ambient (probes + sky) into both full-res light buffers before any lamp or the sun is added; multiply blending
// (dest * src) then darkens ambient diffuse (SV_Target0) and, less, ambient specular (SV_Target1). Edge-aware 4-tap upsample.
// t0 half-res visibility, t1 full-res depth, b12 camera/blend params, b13 sizes; compile with AMB_VS (fullscreen triangle from SV_VertexID) or AMB_PS.
//
// Near-field traced ambient (voxel_nf_cs.hlsl, ADR-0039 "near traced, far Fox"): two draws instead of the AO multiply.
//   AMB_NF_MUL (multiply blend): diffuse x lerp(1, lerp(R, T, mix), fade), specular x lerp(1, T, share x fade)
//   AMB_NF_ADD (additive blend): diffuse + fade x mix x H
// so ambient = Fox x lerp(R, T, mix) + mix x H: mix 0 = B2 (Fox's ambient shaped by the traced ratio), mix 1 = B (our light up close,
// Fox's ambient for what lies beyond). t0 = (H, T), t2 = (R, fade), both half res; b12 adds g_nfa (x mix, y strength) and g_lift
// (the deliberate interior lift, AMB_NF_MUL: the ratio x min((knee / T)^power, max), T = the rays' sky visibility).
cbuffer cMgsvcsGi : register(b13)
{
    float4 g_size;   // x,y half-res size, z,w full-res size
};
cbuffer cMgsvcsApply : register(b12)
{
    float4 g_cam;    // x, y = projection param z, w (view z = x / (depth - y)), z = specular share (0..1), w = ambient kept (0 = 1)
#if defined(AMB_NF_MUL) || defined(AMB_NF_ADD)
    float4 g_nfa;    // x mix (0 = B2 ratio, 1 = B near light), y strength
    float4 g_lift;   // ADR-0044 A2 step 3, the deliberate interior lift: x most lift (0 = off), y knee (sky seen), z power
#endif
};

#if defined(AMB_NF_MUL) || defined(AMB_NF_ADD)
Texture2D g_nfB : register(t0);
Texture2D g_nfR : register(t2);
#else
Texture2D<float> g_vis : register(t0);
#endif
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
    // RTGI on: part of Fox's baked probe ambient (which contains baked bounce) is handed over to the traced bounce
    float keep = g_cam.w > 0.0 ? g_cam.w : 1.0;
    o.diffuse = float4(vis * keep, vis * keep, vis * keep, 1.0);
    float s = lerp(1.0, vis, saturate(g_cam.z));
    o.specular = float4(s, s, s, 1.0);
    return o;
}
#endif

#if defined(AMB_NF_MUL) || defined(AMB_NF_ADD)
// depth-aware 4-tap upsample of both half-res results
void NfFetch(int2 fpx, out float4 b, out float4 r)
{
    b = float4(0.0, 0.0, 0.0, 1.0);
    r = float4(1.0, 1.0, 1.0, 0.0);
    float d = g_depth.Load(int3(fpx, 0));
    if (d <= 0.0)
    {
        return;
    }
    float zc = ViewZ(d);
    int2 hs = int2(g_size.xy);
    float2 hp = (float2(fpx) + 0.5) * 0.5 - 0.5;
    int2 h0 = int2(floor(hp));
    float2 f = hp - float2(h0);
    float4 sb = 0.0;
    float4 sr = 0.0;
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
        sb += g_nfB.Load(int3(h, 0)) * w;
        sr += g_nfR.Load(int3(h, 0)) * w;
        wsum += w;
    }
    b = sb / wsum;
    r = sr / wsum;
}
#endif

#ifdef AMB_NF_MUL
Out main(float4 pos : SV_Position)
{
    Out o;
    float4 b;
    float4 r;
    NfFetch(int2(pos.xy), b, r);
    float f = saturate(r.a) * saturate(g_nfa.y);
    float m = saturate(g_nfa.x);
    float3 a = lerp(r.rgb, b.aaa, m);
    // the shade where the rays see little sky is lifted on purpose (today's look, measured: (knee / sky)^power); the bounce
    // capture (rt_rad_cs AMB_CAP) takes it back out, so the next frame's bounce reads physical light and never this lift
    a *= g_lift.x > 0.0 ? clamp(pow(max(g_lift.y / max(b.a, 1e-3), 1e-6), g_lift.z), 1.0, g_lift.x) : 1.0;
    o.diffuse = float4(lerp(float3(1.0, 1.0, 1.0), a, f), 1.0);
    float s = lerp(1.0, saturate(b.a), saturate(g_cam.z) * f);
    o.specular = float4(s, s, s, 1.0);
    return o;
}
#endif

#ifdef AMB_NF_ADD
Out main(float4 pos : SV_Position)
{
    Out o;
    float4 b;
    float4 r;
    NfFetch(int2(pos.xy), b, r);
    float f = saturate(r.a) * saturate(g_nfa.y);
    o.diffuse = float4(max(b.rgb, 0.0) * f * saturate(g_nfa.x), 0.0);
    o.specular = float4(0.0, 0.0, 0.0, 0.0);
    return o;
}
#endif
