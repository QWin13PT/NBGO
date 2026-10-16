// GAME_BUILD: 1.0.15.4
// Crosshair hitmarker overlay (ADR-0046, analysis/hitmarker_recon.md), drawn by src/plugin/mgsvcs_hitmarker.h right
// after Fox's final blit (the HUD is already in that image), under our menu. Full-screen triangle with a scissor rect
// around hmCenter; blend ONE / INV_SRC_ALPHA (output is premultiplied). The look is hitmarker.hlsli, the same file
// the offline preview runs (tests\run_hitmarker_preview.bat).
//   HITMARKER_VS defined: the full-screen triangle vertex shader (SV_VertexID), as tint_overlay_vs.hlsl.
#include "hitmarker.hlsli"

#ifdef HITMARKER_VS
float4 main(uint vid : SV_VertexID) : SV_Position
{
    float2 uv = float2((vid << 1) & 2, vid & 2);
    return float4(uv * float2(2.0, -2.0) + float2(-1.0, 1.0), 0.0, 1.0);
}
#else
float4 main(float4 position : SV_Position) : SV_Target
{
    return HitmarkerShade(position.xy);
}
#endif
