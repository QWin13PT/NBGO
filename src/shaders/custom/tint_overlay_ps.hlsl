// GAME_BUILD: 1.0.15.4
// Additive magenta wash. Keep in sync with the string in src/plugin/mgsvcs_core.cpp.

cbuffer TintParams : register(b0)
{
    float4 g_Tint; // rgb + alpha
};

float4 main(float4 position : SV_Position) : SV_Target
{
    // position.w is 1 on our triangle; keeps the interpolator "used" for /WX.
    return float4(saturate(g_Tint.rgb), saturate(g_Tint.a) * saturate(position.w));
}
