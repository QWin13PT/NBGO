// GAME_BUILD: 1.0.15.4
// ORIGINAL_HASH: 6910aa19d4de79af (fox3ddf_fast_wave2_clone_ps: Fox's instanced grass)
// Fox's grass pixel shader rewritten from its disassembly (scratch only; nothing pasted), so the grass placement test
// (ground_grass_vs.hlsl GRASS_PLACE) can dry the grass per patch and shade each blade from root to tip: Fox's shader
// reads only COLOR0.a, so COLOR0.rgb is free.
// Without GRASS_PLACE it must reproduce Fox's three G-buffer outputs (tests/emu/run_grass_place_emu.bat, frame P).
//
// Fox's maths: albedo = g_tex_diffuse.rgb; two alpha tests against the screen-fixed 8 x 8 dither g_tex_mesh (t15,
// sampled at (SV_Position.xy - 0.5) / 8): the texture alpha against mesh.w x m_param.w, and the per-copy fade
// (COLOR0.a = TEXCOORD5.y, written by the CPU every frame) against mesh.x. Outputs: RT0 (albedo, 1); RT1 the view
// normal as (xy * 0.5 + 0.5, sqrt(z * 0.5 + 0.5), 0); RT2 (material[1].y, material[1].x, material[0].x / 255, 0).

cbuffer cPSSystem : register(b0)
{
    float4 m_param;   // w alpha-test threshold
    float4 m_renderInfo;
    float4 m_renderBuffer;
    float4 m_dominantLightDir;
};

cbuffer cPSMaterial : register(b4)
{
    float4 m_materials[8];   // [0].x material index (x 255), [1].xy specular / roughness
};

#ifdef GRASS_PLACE
#include "grass_place.hlsli"   // cGrassPlace b13 (the PS reads gp2.zw)
#endif

Texture2D g_tex_diffuse : register(t0);
Texture2D g_tex_mesh : register(t15);
SamplerState g_sampler_diffuse : register(s0);
SamplerState g_samplerPoint_Wrap : register(s8);

struct PsIn
{
    float4 pos : SV_Position;
    float4 color : COLOR0;
    float2 uv : TEXCOORD0;
    float3 tangent : TEXCOORD5;
    float3 binormal : TEXCOORD6;
    float3 normal : TEXCOORD7;
};

struct PsOut
{
    float4 c0 : SV_Target0;
    float4 c1 : SV_Target1;
    float4 c2 : SV_Target2;
};

PsOut ps_main(PsIn i)
{
    float4 albedo = g_tex_diffuse.Sample(g_sampler_diffuse, i.uv);
    float4 mesh = g_tex_mesh.Sample(g_samplerPoint_Wrap, (i.pos.xy - 0.5) * 0.125);
    if (albedo.a - m_param.w * mesh.w < 0.0 || i.color.a - mesh.x < 0.0)
    {
        discard;
    }
    float3 rgb = albedo.rgb;
#ifdef GRASS_PLACE
    // COLOR0 from ground_grass_vs.hlsl: r = dryness, g = height up the blade (0 root, 1 tip), b = moisture
    rgb = GpGrassColour(rgb, i.color.r, i.color.g, i.color.b);
#endif
    float3 n = normalize(i.normal);
    PsOut o;
    o.c0 = float4(rgb, 1.0);
    o.c1 = float4(n.xy * 0.5 + 0.5, sqrt(n.z * 0.5 + 0.5), 0.0);
    o.c2 = float4(m_materials[1].y, m_materials[1].x, m_materials[0].x / 255.0, 0.0);
    return o;
}
