// GAME_BUILD: 1.0.15.4
// Fullscreen triangle (SV_VertexID). Used by the mgsvcs_core Present overlay.

float4 main(uint vid : SV_VertexID) : SV_Position
{
    float2 uv = float2((vid << 1) & 2, vid & 2);
    return float4(uv * float2(2.0, -2.0) + float2(-1.0, 1.0), 0.0, 1.0);
}
