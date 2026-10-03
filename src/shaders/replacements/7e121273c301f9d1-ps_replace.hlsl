// ORIGINAL_HASH: 7e121273c301f9d1
// GAME_BUILD: 1.0.15.4
// Bloom-apply probe (EID 15293, LIKELY). Copy scene (inTexture1), drop inTexture0.
// Proves the hash. Not a quality bloom. Keep inTexture1 slot in sync with D3DReflect.

#ifndef MGSVCS_SCENE_SLOT
#define MGSVCS_SCENE_SLOT 1
#endif

#define MGSVCS_TREG_I(n) t##n
#define MGSVCS_TREG(n) MGSVCS_TREG_I(n)

Texture2D inTexture1 : register(MGSVCS_TREG(MGSVCS_SCENE_SLOT));

float4 main(float4 position : SV_Position) : SV_Target
{
    return inTexture1.Load(int3(int2(position.xy), 0));
}
