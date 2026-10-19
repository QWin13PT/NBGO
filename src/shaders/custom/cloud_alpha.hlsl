// The sky's alpha around Fox's star draw (mgsvcs_clouds.h, Lighting v1 S4 fix 2026-10-19). Fox's image keeps the scene's HDR
// luminance in alpha as sqrt(L / 32) (FINDINGS: the combine writes it; the bloom and the DOF bake read it) and Fox's sky leaves
// 0 on sky pixels. Our sky wrote the clouds' opacity there, which those passes read as L = 32 x opacity^2: every cloud glowed,
// whatever its brightness (human: "the clouds are producing a bright bloom, and brightness has nothing to do with it"). Our
// sky now writes 0 as Fox's does; the stars still need the clouds' opacity to hide behind them (blend INV_DEST_ALPHA), so
// CLOUD_ALPHA_SET puts it there right before the star draw and the plain pass puts the 0 back right after.
// VS (CLOUD_ALPHA_VS): a full-screen triangle at the far plane (reversed Z: 0), so the depth test (GREATER_EQUAL, no write)
// keeps both passes to sky pixels. PS: t0 our cloud image (a = transmittance), s0 linear clamp, b0 xy the target size. The
// blend state writes alpha only.
cbuffer cCloudAlpha : register(b0)
{
    float4 g_size;
};

Texture2D<float4> g_cloud : register(t0);
SamplerState g_lin : register(s0);

#ifdef CLOUD_ALPHA_VS
float4 main(uint id : SV_VertexID) : SV_Position
{
    float2 uv = float2((id << 1) & 2, id & 2);
    return float4(uv * float2(2.0, -2.0) + float2(-1.0, 1.0), 0.0, 1.0);
}
#else
float4 main(float4 pos : SV_Position) : SV_Target
{
#ifdef CLOUD_ALPHA_SET
    float T = saturate(g_cloud.SampleLevel(g_lin, pos.xy / max(g_size.xy, 1.0), 0).a);
    return float4(0.0, 0.0, 0.0, 1.0 - T);
#else
    return float4(0.0, 0.0, 0.0, 0.0);
#endif
}
#endif
