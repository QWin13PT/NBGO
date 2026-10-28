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
Texture2D<float4> g_specGb : register(t3);     // RT stage R1: Fox's specular G-buffer (x roughness, y specular map)
cbuffer cMgsvcsRefl : register(b12)
{
    float4 g_refl;   // RT stage R1: x 1 = mark the reflective pixels (a = roughness, else -1), y the highest roughness reflected;
                     // RTGI v2: z 1 = write u1 (this frame's ambient capture is there); RTGI v3: w 1 = t5 is bound
};
RWTexture2D<float4> g_out : register(u0);
// RTGI v2 (mgsvcs_rtgi2.h): albedo and direct light (sun, lamps: the diffuse light minus our ambient, the light buffer right
// after our ambient pass = Fox's ambient before it (t4, AMB_CAP phase 0) minus our change (t2)) for the light memory v2,
// halves: x albedo rg, y albedo b + direct r, z direct gb. (With the deliberate interior lift on, t2 holds the lift instead of
// our change and the direct light is off by it: that switch is a developer test, off by default.)
Texture2D<float4> g_ambBefore : register(t4);
RWTexture2D<uint4> g_outAD : register(u1);
// RTGI v3 (mgsvcs_rtgi3.h, 2026-10-22): Fox's object velocity (the DLAA velocity map, full res; r = 1 on Snake, the soldiers
// and wind-swayed trees, 0 on terrain, buildings and grass, FINDINGS): u1's w = 1 where any of the 2 x 2 pixels is on one, so
// the moving characters take the light volume instead of surface probes fixed in the world
Texture2D<float4> g_objVel : register(t5);

uint Pack2(float a, float b)
{
    return f32tof16(a) | (f32tof16(b) << 16);
}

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
    // a: the roughness of a reflective pixel for the ray pass's reflection ray (RT stage R1), -1 = none (no specular map,
    // rougher than the limit, or reflections off)
    float a = -1.0;
    if (g_refl.x > 0.5)
    {
        float4 st = g_specGb.Load(int3(px, 0));
        a = (st.y > 0.0 && st.x <= g_refl.y && st.x == st.x) ? st.x : -1.0;
    }
    g_out[id.xy] = float4(r, a);
    if (g_refl.z > 0.5)
    {
        float3 alb = saturate(g_albedo.Load(int3(px, 0)).rgb);
        float3 after = g_ambBefore.Load(int3(id.xy, 0)).rgb - g_ambDelta.Load(int3(id.xy, 0)).rgb;
        float3 dir = max(g_diffuse.Load(int3(px, 0)).rgb - after, 0.0);
        alb = all(alb == alb) ? alb : 0.0;
        dir = all(dir == dir) && all(dir < 6e4) ? dir : 0.0;
        uint obj = 0u;
        if (g_refl.w > 0.5)
        {
            uint vw, vh;
            g_objVel.GetDimensions(vw, vh);
            float2 sc = float2(vw, vh) / max(g_size.zw, 1.0);
            float m = 0.0;
            [unroll]
            for (int k = 0; k < 4; ++k)
            {
                float2 f = (float2(int2(id.xy) * 2 + int2(k & 1, k >> 1)) + 0.5) * sc;
                int2 q = clamp(int2(f), int2(0, 0), int2(vw, vh) - 1);
                m = max(m, g_objVel.Load(int3(q, 0)).r);
            }
            obj = m > 0.5 ? 1u : 0u;
        }
        g_outAD[id.xy] = uint4(Pack2(alb.r, alb.g), Pack2(alb.b, dir.r), Pack2(dir.g, dir.b), obj);
    }
}
#endif
