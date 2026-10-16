// Hardware ray tracing bounce light (ADR-0042): the light leaving every visible surface this frame, half res, for the D3D12 ray
// pass to read where its rays land. Run at Fox's lighting combine (all of this frame's light is in the diffuse buffer then:
// ambient, sun, moon, lamps): radiance = albedo x diffuse light, in Fox's diffuse-light units (the same units as the voxel
// band's lit grid, voxel_light_cs.hlsl). Same pixel grid as rt_prep_cs.hlsl (half-res pixel id reads full-res id * 2 + 1).
// t0 albedo, t1 diffuse light (Fox's combine inputs t8, t9), t2 our ambient change undone (AMB_CAP); b13 sizes (x,y half res,
// z,w full res); u0 radiance.

cbuffer cMgsvcsRt : register(b13)
{
    float4 g_size;
};

#ifdef AMB_CAP
// ADR-0044 B1 fix (black, blinking dark places): Fox's ambient light at the same half-res samples right before our ambient pass
// changes it (phase 0, u0 = before) and the change itself right after (phase 1, t1 = before, u0 = before - after). The radiance
// below adds it back, so the bounce reads every surface's light as the game lit it (sun, lamps, its own ambient) and not our
// darkened shade: without this, each frame's darker shade darkened the next frame's bounce until dark places went black.
// ADR-0044 A2 step 3 (g_cap.y = 1, the deliberate interior lift): phase 1 hands the bounce the PHYSICAL shade instead, Fox's
// ambient x the rays' ratio as the apply pass used it (lerp(1, R, fade)): neither Fox's probe light nor our lift reaches the
// next frame's bounce, so the lift is applied once, on screen, and cannot feed on itself.
// t0 the diffuse light buffer (render target 0 at Fox's ambient upsample), t2 the blurred ray ratio (R, fade) when g_cap.y = 1,
// b12 x = phase, y = deliberate lift.
cbuffer cMgsvcsCap : register(b12)
{
    float4 g_cap;
};
Texture2D<float4> g_light : register(t0);
Texture2D<float4> g_before : register(t1);
Texture2D<float4> g_ratio : register(t2);
RWTexture2D<float4> g_capOut : register(u0);

[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
    if (any(id.xy >= uint2(g_size.xy)))
    {
        return;
    }
    int2 px = clamp(int2(id.xy) * 2 + 1, int2(0, 0), int2(g_size.zw) - 1);
    float3 L = g_light.Load(int3(px, 0)).rgb;
    L = all(L == L) && all(abs(L) < 1e4) ? L : 0.0;
    float3 o = L;
    if (g_cap.x > 0.5)
    {
        float3 before = g_before.Load(int3(id.xy, 0)).rgb;
        float4 r = g_ratio.Load(int3(id.xy, 0));
        float3 target = g_cap.y > 0.5 ? before * lerp(1.0, max(r.rgb, 0.0), saturate(r.a)) : before;
        o = target - L;
    }
    g_capOut[id.xy] = float4(o, 1.0);
}
#else
Texture2D<float4> g_albedo : register(t0);
Texture2D<float4> g_diffuse : register(t1);
Texture2D<float4> g_ambDelta : register(t2);   // AMB_CAP phase 1 of this frame (0 when not captured): our ambient change undone
RWTexture2D<float4> g_out : register(u0);

[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
    if (any(id.xy >= uint2(g_size.xy)))
    {
        return;
    }
    int2 px = clamp(int2(id.xy) * 2 + 1, int2(0, 0), int2(g_size.zw) - 1);
    float3 r = g_albedo.Load(int3(px, 0)).rgb * max(g_diffuse.Load(int3(px, 0)).rgb + g_ambDelta.Load(int3(id.xy, 0)).rgb, 0.0);
    r = all(r == r) && all(abs(r) < 1e4) ? max(r, 0.0) : 0.0;
    g_out[id.xy] = float4(r, 1.0);
}
#endif
