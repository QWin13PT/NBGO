// GAME_BUILD: 1.0.15.4
// Ground field input (ground_field_cs.hlsl): Fox's water surfaces drawn from above into the field window, writing the
// surface's world height (R32_FLOAT target cleared to -1e4, MAX blend). Positions are world space: Fox's river / lake
// vertex shaders pass POSITION through as the world position (FINDINGS "River v3 recon").
// Texel (i, j) is the cell at world (x0 + (i + 0.5) cell, z0 + (j + 0.5) cell), row 0 at z0 (as the road mask from above).

cbuffer cField : register(b0)
{
    float4 f0;   // xy window origin (m), z cell size (m), w cells across
};

struct VsOut
{
    float4 pos : SV_Position;
    float y : TEXCOORD0;
};

VsOut vs_water(float3 p : POSITION)
{
    float s = f0.z * f0.w;
    VsOut o;
    o.pos = float4((p.x - f0.x) / s * 2.0 - 1.0, 1.0 - (p.z - f0.y) / s * 2.0, 0.5, 1.0);
    o.y = p.y;
    return o;
}

float ps_water(VsOut i) : SV_Target0
{
    return i.y;
}
