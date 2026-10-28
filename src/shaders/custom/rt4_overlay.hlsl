// Ray-traced lighting v4 (ADR-0069): Phantom FX's shadow debug view over the final image (mgsvcs_rt4.h). RT4_VS = 1: the
// vertex shader (fullscreen triangle), otherwise the pixel shader. t0 = their DebugShadows output at the render size,
// RGBA8: what blocks each pixel's sun ray (lavender models / characters, yellow cut-outs, brown terrain), alpha 0 where
// the sun reaches. Blended by its alpha (SrcAlpha / InvSrcAlpha).

Texture2D<float4> g_debug : register(t0);

#ifdef RT4_VS
float4 main(uint id : SV_VertexID) : SV_Position
{
    const float2 uv = float2((id << 1) & 2, id & 2);
    return float4(uv * float2(2.0, -2.0) + float2(-1.0, 1.0), 0.0, 1.0);
}
#else
float4 main(float4 pos : SV_Position) : SV_Target
{
    return g_debug.Load(int3(pos.xy, 0));
}
#endif
