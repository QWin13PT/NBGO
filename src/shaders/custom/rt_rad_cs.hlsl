// Hardware ray tracing bounce light (ADR-0042): the light leaving every visible surface this frame, half res, for the D3D12 ray
// pass to read where its rays land. Run at Fox's lighting combine (all of this frame's light is in the diffuse buffer then:
// ambient, sun, moon, lamps): radiance = albedo x diffuse light, in Fox's diffuse-light units (the same units as the voxel
// band's lit grid, voxel_light_cs.hlsl). Same pixel grid as rt_prep_cs.hlsl (half-res pixel id reads full-res id * 2 + 1).
// t0 albedo, t1 diffuse light (Fox's combine inputs t8, t9); b13 sizes (x,y half res, z,w full res); u0 radiance.

cbuffer cMgsvcsRt : register(b13)
{
    float4 g_size;
};

Texture2D<float4> g_albedo : register(t0);
Texture2D<float4> g_diffuse : register(t1);
RWTexture2D<float4> g_out : register(u0);

[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
    if (any(id.xy >= uint2(g_size.xy)))
    {
        return;
    }
    int2 px = clamp(int2(id.xy) * 2 + 1, int2(0, 0), int2(g_size.zw) - 1);
    float3 r = g_albedo.Load(int3(px, 0)).rgb * g_diffuse.Load(int3(px, 0)).rgb;
    r = all(r == r) && all(abs(r) < 1e4) ? max(r, 0.0) : 0.0;
    g_out[id.xy] = float4(r, 1.0);
}
