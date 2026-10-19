#ifndef MGSVCS_RIVER_MUD_HLSLI
#define MGSVCS_RIVER_MUD_HLSLI

// River mud (ADR-0037 amendment 34): the silt concentration of river_mud_cs.hlsl as the surface shader (and the offline view) read it.
// 512 x 512 cells of 0.25 m, toroidal with the river window (texel = world cell & 511, so uv = world xz / 128, wrapped). A cloud of
// stirred-up silt is lumpy: swirled billows of 10-40 cm that drift and turn over slowly, laid on the 0.25 m field.
// Needs g_samplerLinearWrap (water_common.hlsli). The noise is the integer-hashed one of river_foamraft.hlsli: exact at any world
// coordinate (a sine hash smears at thousands of metres).
#include "river_foamraft.hlsli"
Texture2D<float> g_r3Mud : register(t26);

float R3MudAt(float2 xz, float2 eyeXZ, float t)
{
    float2 dE = abs(xz - eyeXZ);
    if (max(dE.x, dE.y) > 62.0)
    {
        return 0.0;   // outside the window: the texel holds another place's mud
    }
    float m = g_r3Mud.SampleLevel(g_samplerLinearWrap, xz / 128.0, 0);
    if (m <= 1e-3)
    {
        return 0.0;
    }
    // billows: swirled (the noise's own coordinates bent by a slower noise) and contrasty, so the cloud has puffs and clear gaps
    float2 wv = float2(RaftNoise(xz * 1.3 + t * 0.03, 93u), RaftNoise(xz * 1.3 - t * 0.03 + 17.0, 94u)) - 0.5;
    float2 q = xz + wv * 0.6;
    float b = RaftNoise(q * 2.6 + float2(t * 0.06, -t * 0.04), 91u) * 0.6 + RaftNoise(q * 6.5 - float2(t * 0.09, t * 0.03), 92u) * 0.4;
    return m * (0.2 + 2.4 * b * b);
}

#endif
