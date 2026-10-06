// Spray particles, far emitter (ADR-0031): waves hitting anything beyond the interaction field's window (64 m
// around the camera, where water_field_cs emits). Screen space, one thread per 6x6 pixel block of Fox's scene
// depth (water not in it): where a VERTICAL solid surface (the pixel 6 rows up is above it, not behind it)
// meets the sea surface of this moment (sea level + our FFT height there) and a crest is up, it throws a
// droplet clump + mist pair, like the near emitter. Emission per metre of contact line is the same at any
// distance (the block's footprint grows with distance); far particles are drawn larger (info.y): each stands
// for a cluster of the near field's.
// b2 = the ocean draw's cPSScene (forward pass: rows 8..10 = view), b5 = copy of Fox's ocean cVSObject (sea
// level), b13 = field constants (dt, frame, FFT tiles, wave height scale, spray amount, field cell size),
// t0 = Fox scene depth, t1 = our FFT displacement, s0 = wrap, u0 particles, u1 counter.
#include "water_spray.hlsli"

cbuffer cPSScene : register(b2)
{
    float4 g_pv[4];
    float4 g_proj[4];
    float4 g_view[4];
    float4 g_shadowProj[4];
    float4 g_shadowProj2[4];
    float4 g_eyepos;
    float4 g_projParam;
};

cbuffer cSeaObject : register(b5)
{
    float4 g_seaObj[8];
};

cbuffer cMgsvcsField : register(b13)
{
    float4 g_f0;   // x field cell (m), w dt
    float4 g_f1;
    float4 g_f2;   // w frame index
    float4 g_f3;   // xyz FFT tiles (m)
    float4 g_f4;   // x wave height scale, w spray amount
    float4 g_f5;   // xy wave direction (settings), z follow Fox's wind (then from b4)
};

// Fox's ocean material (cVSMaterial of the ocean draw, bound by the plugin): [1].xy = wind in world xz
cbuffer cVSMaterial : register(b4)
{
    float4 g_foxMat[8];
};

// Direction the waves RUN. MEASURED 2026-10-06 (FFT test, height cross-correlation over 0.5 s): our waves
// travel opposite to the spectrum's wind vector (Tessendorf's h0(k) e^{+i w t} convention), so: Fox's wind as
// is when following the game (the spectrum uses it reversed), else minus the settings' direction.
float2 WaveDir()
{
    float2 fox = g_foxMat[1].xy;
    if (g_f5.z > 0.5 && dot(fox, fox) > 0.01)
    {
        return normalize(fox);
    }
    return -g_f5.xy;
}


Texture2D<float> g_depth : register(t0);
Texture2DArray<float4> g_fft : register(t1);
SamplerState g_wrap : register(s0);
RWStructuredBuffer<SprayParticle> g_spray : register(u0);
RWBuffer<uint> g_sprayCount : register(u1);

#define BLOCK 6

bool ViewIsInverse()
{
    return all(abs(float3(g_view[0].w, g_view[1].w, g_view[2].w) - g_eyepos.xyz) < 0.05);
}

float3 ViewDirToWorld(float3 v)
{
    if (ViewIsInverse())
    {
        return float3(dot(g_view[0].xyz, v), dot(g_view[1].xyz, v), dot(g_view[2].xyz, v));
    }
    return g_view[0].xyz * v.x + g_view[1].xyz * v.y + g_view[2].xyz * v.z;
}

// world position of a depth pixel (Fox reverse depth; viewZ = z / (depth - w)), and its view depth
float3 WorldAt(int2 px, float2 size, out float viewZ)
{
    float d = g_depth[px];
    viewZ = d > 0.0 ? g_projParam.z / (d - g_projParam.w) : 1e6;
    float2 uv = (float2(px) + 0.5) / size;
    float2 ndc = float2(uv.x * 2.0 - 1.0, 1.0 - uv.y * 2.0);
    float3 v = float3(ndc.x * viewZ / g_proj[0].x, ndc.y * viewZ / g_proj[1].y, viewZ);
    return g_eyepos.xyz + ViewDirToWorld(v);
}

float WaveHeight(float2 xz)
{
    return g_fft.SampleLevel(g_wrap, float3(xz / g_f3.x, 0), 0).y + g_fft.SampleLevel(g_wrap, float3(xz / g_f3.y, 1), 0).y +
           g_fft.SampleLevel(g_wrap, float3(xz / g_f3.z, 2), 0).y;   // the FFT already carries the height setting
}

uint Hash(uint3 v)
{
    uint h = (v.x * 73856093u) ^ (v.y * 19349663u) ^ (v.z * 83492791u);
    h ^= h >> 13;
    h *= 0x5bd1e995u;
    h ^= h >> 15;
    return h;
}

[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
    if (g_f4.w <= 0.0)
    {
        return;
    }
    float2 size;
    g_depth.GetDimensions(size.x, size.y);
    uint h = Hash(uint3(id.xy, uint(g_f2.w)));
    // a random pixel inside the block each frame: over a few frames the whole contact line is covered
    int2 px = int2(id.xy) * BLOCK + int2(h % BLOCK, (h >> 8) % BLOCK);
    if (px.x >= int(size.x) || px.y < BLOCK || px.y >= int(size.y))
    {
        return;
    }
    float viewZ;
    float3 P = WorldAt(px, size, viewZ);
    if (viewZ > 800.0)
    {
        return;
    }
    // the near field (64 m window) has its own emitter
    float halfWin = g_f0.x * 128.0 - 2.0;
    if (max(abs(P.x - g_eyepos.x), abs(P.z - g_eyepos.z)) < halfWin)
    {
        return;
    }
    // at the sea surface of this moment?
    float sea = g_seaObj[5].w;
    float wave = WaveHeight(P.xz);
    float tol = 0.4 + viewZ * 0.004;
    if (abs(P.y - (sea + wave)) > tol)
    {
        return;
    }
    // vertical solid: the point BLOCK rows up rises above it, nearly straight (not a slope / something behind)
    float vz2;
    float3 Pu = WorldAt(px - int2(0, BLOCK), size, vz2);
    float dy = Pu.y - P.y;
    if (dy <= 0.05 || length(Pu.xz - P.xz) > 0.6 * dy || vz2 > viewZ * 1.2)
    {
        return;
    }
    float rise = saturate(wave * 1.5);   // crest above mean level, ~0.7 m -> full
    if (rise < 0.15)
    {
        return;
    }
    // wall normal from its neighbours left / right (horizontal), turned to face us (that face is visible);
    // the side facing the oncoming waves takes the hit
    float vzl, vzr;
    float3 Pl = WorldAt(px - int2(BLOCK, 0), size, vzl);
    float3 Pr = WorldAt(px + int2(BLOCK, 0), size, vzr);
    float2 along = Pr.xz - Pl.xz;
    float2 nrm = dot(along, along) > 1e-6 ? normalize(float2(-along.y, along.x)) : normalize(g_eyepos.xz - P.xz + 1e-4);
    nrm = dot(nrm, g_eyepos.xz - P.xz) < 0.0 ? -nrm : nrm;
    float facing = saturate(dot(nrm, -WaveDir()));
    if (facing < 0.05)
    {
        return;
    }
    float footprint = viewZ * 2.0 / (abs(g_proj[0].x) * size.x) * BLOCK;   // metres of wall across the block
    float scale = clamp(viewZ / 80.0, 1.0, 3.0);
    float rate = 6.0;                                                        // per second per metre, square on, full crest
    float rnd = (h >> 16) / 65535.0;
    if (rnd > rise * rise * rise * facing * g_f4.w * rate * footprint * g_f0.w / scale)
    {
        return;
    }
    uint idx;
    InterlockedAdd(g_sprayCount[0], 2u, idx);
    idx &= (SPRAY_N - 2u);
    uint h2 = Hash(uint3(px, uint(g_f2.w) + 17u));
    float r1 = (h2 & 0xffu) / 255.0;
    float r2 = ((h2 >> 8) & 0xffu) / 255.0;
    float2 away = nrm;   // thrown off the wall into the open water
    float up = (1.5 + 4.0 * rise) * (0.6 + 0.8 * r1);
    float3 vel = float3(away * (0.8 + 1.5 * r2) + (float2(r1, r2) - 0.5) * 0.8, up).xzy;
    float3 at = float3(P.x + away.x * 0.3 * scale, sea + wave + 0.1, P.z + away.y * 0.3 * scale);
    float life = 0.7 + 0.7 * r2;
    SprayParticle sp;
    sp.posLife = float4(at, life);
    sp.velMax = float4(vel, life);
    sp.info = float4(0.0, scale, r1, 0.0);
    g_spray[idx] = sp;
    float mlife = r2 < 0.5 ? 1.0 + 1.0 * r1 : 0.0;
    sp.posLife = float4(at + float3(0.0, 0.2, 0.0), mlife);
    sp.velMax = float4(vel * float3(0.5, 0.55, 0.5), mlife);
    sp.info = float4(1.0, scale, r2, 0.0);
    g_spray[idx + 1u] = sp;
}
