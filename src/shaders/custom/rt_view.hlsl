// Hardware ray tracing test (ADR-0042 step 1b): debug view drawn over the final image right after Fox's last blit.
// Grey = sky visibility traced by the D3D12 ray pass (white = open sky, black = fully covered); blue = sky pixels (no surface).
// RT_VS = 1: the vertex shader (fullscreen triangle), otherwise the pixel shader. t0 the ray pass output (shared texture),
// b0 (x = width, y = height of the valid region, z = 1 for split view: left half only,
// w = 1 shows the sun visibility instead of the sky's).

cbuffer cMgsvcsRtView : register(b0)
{
    float4 g_view;
};

Texture2D<uint4> g_rt : register(t0);   // packed ray result (rt_vis_cs.hlsl)
Texture2D<float4> g_res : register(t1);  // the resolve's output (rt_resolve_cs.hlsl): rgb = ambient factor, a = how much applies

float2 Unpack2(uint v)
{
    return float2(f16tof32(v & 0xffffu), f16tof32(v >> 16));
}


struct VsOut
{
    float4 pos : SV_Position;
    float2 uv : TEXCOORD0;
};

#ifdef RT_VS
VsOut main(uint id : SV_VertexID)
{
    VsOut o;
    o.uv = float2((id << 1) & 2, id & 2);
    o.pos = float4(o.uv * float2(2.0, -2.0) + float2(-1.0, 1.0), 0.0, 1.0);
    return o;
}
#else
float4 main(VsOut i) : SV_Target
{
    if (g_view.z > 0.5 && i.uv.x > 0.5)
    {
        discard;
    }
    int2 q = clamp(int2(i.uv * g_view.xy), int2(0, 0), int2(g_view.xy) - 1);
    float2 vs = Unpack2(g_rt.Load(int3(q, 0)).y);   // (sky visibility, sun visibility)
    float4 r = float4(0.0, 0.0, vs.x, vs.y);
    if (r.z < -0.5)
    {
        return float4(0.25, 0.45, 0.85, 1.0);
    }
    // w = 2: the ambient factor (Fox's ambient x this): grey 1, blue darker (deep = 1/4), red brighter (deep = 4x)
    if (g_view.w > 1.5)
    {
        float4 f = g_res.Load(int3(q, 0));
        float k = lerp(1.0, dot(f.rgb, float3(0.2126, 0.7152, 0.0722)), saturate(f.a));
        float e = clamp(log2(max(k, 1e-3)) / 2.0, -1.0, 1.0);
        float3 grey = float3(0.5, 0.5, 0.5);
        return float4(e < 0.0 ? lerp(grey, float3(0.05, 0.15, 0.9), -e) : lerp(grey, float3(0.95, 0.1, 0.05), e), 1.0);
    }
    // w = 1: sun visibility (yellow-tinted grey), otherwise sky visibility
    if (g_view.w > 0.5)
    {
        float s = max(r.w, 0.0);
        return float4(s, s, s * 0.8, 1.0);
    }
    return float4(r.zzz, 1.0);
}
#endif
