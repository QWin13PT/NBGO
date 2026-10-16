// Photo mode focus overlay (ADR-0045): shows where Fox's depth of field is sharp while the user drags the focus.
// Drawn by mgsvcs_photo.h through an ImGui draw callback over the final image (ImGui's alpha blend state).
// GAME_BUILD: 1.0.15.4
// Inputs: Fox's scene depth (combine t11, reversed Z, 0 = sky) and a copy of cPSScene taken at the combine;
// view distance = scene[21].z / (depth - scene[21].w), as in the combine (b94d5406d4afc98b-ps_replace.hlsl).

cbuffer FocusParams : register(b0)
{
    float g_focus;      // metres: the focus plane (bright line)
    float g_near;       // metres: near edge of the sharp zone
    float g_far;        // metres: far edge (very large = to infinity)
    float g_strength;   // 0..1: fade in / out
    float4 g_tint;      // rgb = zone colour, a = zone opacity
    float4 g_line;      // rgb = focus line colour, a = line opacity
    float2 g_outSize;   // render target pixels
    float2 g_pad;
};

cbuffer SceneCopy : register(b1)
{
    float4 g_scene[30];  // cPSScene (480 bytes)
};

Texture2D<float> inDepth : register(t0);

static const float kLineWidthPx = 1.5;   // focus line half width, in pixels of depth change
static const float kSkyDepth = 1e-7;

void vs_main(uint id : SV_VertexID, out float4 pos : SV_Position, out float2 uv : TEXCOORD0)
{
    uv = float2((id << 1) & 2, id & 2);
    pos = float4(uv * float2(2.0, -2.0) + float2(-1.0, 1.0), 0.0, 1.0);
}

float4 ps_main(float4 pos : SV_Position, float2 uv : TEXCOORD0) : SV_Target
{
    uint dw, dh;
    inDepth.GetDimensions(dw, dh);
    const int2 p = int2(saturate(pos.xy / g_outSize) * float2(dw - 1, dh - 1));
    const float d = inDepth.Load(int3(p, 0));
    // no early return before fwidth (derivatives need the whole 2x2 quad)
    const float viewZ = min(g_scene[21].z / max(d - g_scene[21].w, 1e-9), 1e6);
    const float valid = (d > kSkyDepth && viewZ > 0.0) ? 1.0 : 0.0;   // sky is never in the focus range
    // focus line: where the distance crosses the focus plane, about kLineWidthPx wide on screen
    const float dz = max(fwidth(viewZ), 1e-4);
    const float onLine = saturate(1.0 - abs(viewZ - g_focus) / (dz * kLineWidthPx));
    const float inZone = (viewZ >= g_near && viewZ <= g_far) ? 1.0 : 0.0;
    const float a = max(onLine * g_line.a, inZone * g_tint.a) * saturate(g_strength) * valid;
    const float3 rgb = lerp(g_tint.rgb, g_line.rgb, onLine);
    return float4(rgb, saturate(a));
}
