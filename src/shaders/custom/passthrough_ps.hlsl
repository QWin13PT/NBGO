// Compile-only smoke test for tools/validate_hlsl.py.
// Not deployed to the game. Outputs the sampled input colour unchanged.
// GAME_BUILD: 1.0.15.4 (unverified until Phase 0 gate)

Texture2D ColorTex : register(t0);
SamplerState LinearSampler : register(s0);

struct PSInput
{
    float4 position : SV_Position;
    float2 uv : TEXCOORD0;
};

float4 main(PSInput input) : SV_Target
{
    return ColorTex.Sample(LinearSampler, input.uv);
}
