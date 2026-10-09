// Spray particles, simulation (ADR-0031): ballistic droplet clumps with air drag (a 1-3 mm droplet has a drag
// time constant of ~0.5-1 s) and mist that the burst's air carries (strong drag, weak net fall). They die when
// their life ends or when they fall back below the sea surface - or, for river spray (river_spray_cs: info.w = the
// level of the river water they were thrown from), below that level.
// b13 = field constants (g_f0.w = dt), b5 = copy of Fox's ocean cVSObject (sea level), u0 = particles.
#include "water_spray.hlsli"

cbuffer cMgsvcsField : register(b13)
{
    float4 g_f0;   // w dt
    float4 g_f1;
    float4 g_f2;
    float4 g_f3;
    float4 g_f4;
};

cbuffer cSeaObject : register(b5)
{
    float4 g_seaObj[8];
};

RWStructuredBuffer<SprayParticle> g_spray : register(u0);
Texture2DArray<float4> g_fft : register(t0);   // our FFT displacement (foam flakes ride the waves)
SamplerState g_wrap : register(s0);

float3 OceanDisp(float2 xz)
{
    return g_fft.SampleLevel(g_wrap, float3(xz / g_f3.x, 0), 0).xyz + g_fft.SampleLevel(g_wrap, float3(xz / g_f3.y, 1), 0).xyz +
           g_fft.SampleLevel(g_wrap, float3(xz / g_f3.z, 2), 0).xyz;
}

[numthreads(64, 1, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
    if (id.x >= SPRAY_N)
    {
        return;
    }
    SprayParticle p = g_spray[id.x];
    if (p.posLife.w <= 0.0)
    {
        return;
    }
    float dt = g_f0.w;
    if (p.info.x > 1.5)
    {
        // foam flake: sits on the water whose rest position is info.zw, so it moves exactly as the surface does
        // (x0 + D(x0, t): up and down, and the back-and-forth of the choppy waves), plus a slow drift away from
        // the wall that dies out (the push of the hit) and the waves' own slow forward creep
        float2 x0 = p.info.zw + p.velMax.xz * dt;
        p.velMax.xz *= exp(-dt / 2.5);
        float3 D = OceanDisp(x0);
        p.info.zw = x0;
        p.posLife = float4(x0.x + D.x, g_seaObj[5].w + D.y + 0.02, x0.y + D.z, p.posLife.w - dt);
        g_spray[id.x] = p;
        return;
    }
    float3 v = p.velMax.xyz;
    bool mist = p.info.x > 0.5;
    // droplets (1-3 mm): ballistic with a drag time of ~0.7 s; mist (fine droplets, entrained air): strong drag,
    // and the air the burst pushes up carries it (weaker net fall), so it hangs and drifts
    v.y -= (mist ? 2.5 : 9.81) * dt;
    v *= exp(-dt / (mist ? 0.35 : 0.7));
    float3 pos = p.posLife.xyz + v * dt;
    float life = p.posLife.w - dt;
    bool river = p.info.w != 0.0;
    float sea = river ? p.info.w : g_seaObj[5].w;
    if (pos.y < sea - (river ? 0.02 : 0.3) && v.y < 0.0)
    {
        life = 0.0;                      // back in the sea / the river
    }
    p.posLife = float4(pos, life);
    p.velMax.xyz = v;
    g_spray[id.x] = p;
}
