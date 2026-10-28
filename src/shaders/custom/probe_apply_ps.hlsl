// ADR-0064 (probe GI, in game, first visible version): puts the probes' light (probe_apply_cs.hlsl) into Fox's diffuse light
// buffer, right after Fox wrote its ambient there and before any lamp or the sun. Blend (plugin): ONE, INV_SRC_ALPHA on target 0,
// so ambient = Fox's x (1 - coverage) + probes x coverage; target 1 (ambient specular) is masked off and stays Fox's.
// Drawn with the voxel AO's fullscreen triangle (voxel_ao_apply_ps.hlsl AMB_VS). t0 the probes' light (rgb, a coverage).
Texture2D g_pg : register(t0);

struct Out
{
    float4 diffuse : SV_Target0;
    float4 specular : SV_Target1;
};

Out main(float4 pos : SV_Position)
{
    const float4 s = g_pg.Load(int3(int2(pos.xy), 0));
    Out o;
    o.diffuse = float4(s.rgb * s.a, s.a);
    o.specular = float4(0.0, 0.0, 0.0, 0.0);
    return o;
}
