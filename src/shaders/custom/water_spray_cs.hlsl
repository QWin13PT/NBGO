// Spray particles, simulation (ADR-0031): ballistic droplets with air drag. A droplet of spray (~1-3 mm) has a
// drag time constant of ~0.5-1 s; finer mist much less, so particles slow down as they rise and drift. They
// die when their life ends or when they fall back below the sea surface.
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
    float3 v = p.velMax.xyz;
    v.y -= 9.81 * dt;
    v *= exp(-dt / 0.7);                 // air drag
    float3 pos = p.posLife.xyz + v * dt;
    float life = p.posLife.w - dt;
    float sea = g_seaObj[5].w;
    if (pos.y < sea - 0.3 && v.y < 0.0)
    {
        life = 0.0;                      // back in the sea
    }
    p.posLife = float4(pos, life);
    p.velMax.xyz = v;
    g_spray[id.x] = p;
}
