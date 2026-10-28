// ADR-0070 amendment 5 (2026-10-28): eye adaptation with the NBGO Lighting add-on. The add-on draws the game's own lighting
// combine, so our combine copy (where the eye factor used to go, b94d5406 g_toneP1.z) does not run. At the combine draw this
// pass keeps what our grade copy needs to apply the factor instead (47d41359f6b415ce-ps_replace.hlsl, MGSVCS_EYE): the
// combine's TppTonemap (cPSMaterial c0 = a, T, b, the slot the add-on's HDR capture reads too) and this frame's factor.

cbuffer GameMaterial : register(b4)
{
    float4 g_gameMat0;   // TppTonemap (a, T, b)
};

cbuffer EyeCurveParams : register(b12)
{
    float4 g_eyeK;       // x = the eye factor (0 = off)
};

RWStructuredBuffer<float4> g_out : register(u0);   // [0] = a, T, b, factor

[numthreads(1, 1, 1)]
void main()
{
    g_out[0] = float4(g_gameMat0.xyz, g_eyeK.x);
}
