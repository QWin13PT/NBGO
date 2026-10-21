// RTGI v2, G1 (light memory v2; ADR-0042 RT stage, 2026-10-20): a world-space hash grid of OUR light, shared by the offline
// harness (tests/rt/rtgi_v2.cpp) and, later, the game's ray pass. The v1 memory (rt_vis_cs.hlsl CacheWrite) keeps the light
// each visible pixel shows (albedo x Fox's diffuse light, Fox's own ambient in it); rays that land off screen bring that back,
// which indoors is Fox's flat bluish ambient (tools/rtgi_score.py: the shed stays grey whatever the gather). v2 keeps, per cell,
// what a cell needs to be lit by us instead:
//   albedo and direct light (sun, lamps: the light buffer minus the ambient) of the visible pixels in it, averaged per frame;
//   our indirect light at the cell, re-traced from the cell (relight: cosine rays, the sky where they escape, other cells'
//     light where they land: albedo x (direct + indirect)), so each update adds a bounce and the colour of the surfaces
//     compounds the way it does in the reference;
//   a cell first met by a ray (never seen on screen) takes the triangle's albedo guess and its sun through one shadow ray.
// The light a ray brings from a cell: albedo x (direct + indirect). World space, so turning the camera never smears it; it
// follows a change of light over a few updates (relight blend).
//
// Include after defining RTGI_CACHE (a RWStructuredBuffer<uint>) and kRtgiCacheCap (slots, power of two). Slot layout
// (kRtgiCacheStride uints): [0] key (0 empty), [1] flags (bit 0 seen on screen, 1 made by a ray hit, 2 ready), [2] normal
// (octahedral, two halves), [3] update count, [4..6] position (float bits), [7] pixel writes this frame, [8..10] albedo sums
// (x 1024), [11..13] direct sums (x 64), [14..16] albedo + direct (six halves), [17..18] indirect A, [19..20] indirect B
// (rgb halves + samples), [21..23] spare.

#ifndef RTGI_CACHE_HLSLI
#define RTGI_CACHE_HLSLI

static const uint kRtgiCacheStride = 24u;
static const uint kRtgiCacheProbe = 16u;

uint RtgiHash(uint x)
{
    x ^= x >> 16;
    x *= 0x7feb352d;
    x ^= x >> 15;
    x *= 0x846ca68b;
    x ^= x >> 16;
    return x;
}

uint RtgiPack2(float a, float b)
{
    return f32tof16(a) | (f32tof16(b) << 16);
}
float2 RtgiUnpack2(uint v)
{
    return float2(f16tof32(v & 0xffffu), f16tof32(v >> 16));
}

// the v1 memory's cells: 0.25 m up to 8 m from the camera, doubling with distance; one per facing axis
uint RtgiCacheKey(float3 p, float3 n, float dist)
{
    uint level = (uint)clamp(ceil(log2(max(dist / 8.0, 1.0))), 0.0, 9.0);
    float size = 0.25 * exp2((float)level);
    int3 c = int3(floor(p / size));
    float3 an = abs(n);
    uint axis = an.x >= an.y && an.x >= an.z ? 0u : (an.y >= an.z ? 1u : 2u);
    float comp = axis == 0u ? n.x : (axis == 1u ? n.y : n.z);
    uint face = axis * 2u + (comp < 0.0 ? 1u : 0u);
    uint k = RtgiHash((uint)c.x * 73856093u ^ RtgiHash((uint)c.y * 19349663u ^ RtgiHash((uint)c.z * 83492791u ^ (level * 8u + face))));
    return k | 1u;
}

// The slot of key, or -1. insert: claim an empty slot (created = the caller claimed it and must fill it).
int RtgiCacheFind(uint key, bool insert, out bool created)
{
    created = false;
    for (uint p = 0u; p < kRtgiCacheProbe; ++p)
    {
        uint slot = (key + p * 2654435761u) & (kRtgiCacheCap - 1u);
        uint base = slot * kRtgiCacheStride;
        uint cur = RTGI_CACHE[base];
        if (cur == key)
        {
            return (int)slot;
        }
        if (cur == 0u)
        {
            if (!insert)
            {
                return -1;
            }
            uint prev;
            InterlockedCompareExchange(RTGI_CACHE[base], 0u, key, prev);
            if (prev == 0u)
            {
                created = true;
                return (int)slot;
            }
            if (prev == key)
            {
                return (int)slot;
            }
        }
    }
    return -1;
}

void RtgiCacheSetGeometry(uint slot, float3 p, float2 octN, uint flags)
{
    uint b = slot * kRtgiCacheStride;
    RTGI_CACHE[b + 2] = RtgiPack2(octN.x, octN.y);
    RTGI_CACHE[b + 4] = asuint(p.x);
    RTGI_CACHE[b + 5] = asuint(p.y);
    RTGI_CACHE[b + 6] = asuint(p.z);
    InterlockedOr(RTGI_CACHE[b + 1], flags);
}

void RtgiCacheSetLight(uint slot, float3 albedo, float3 direct)
{
    uint b = slot * kRtgiCacheStride;
    RTGI_CACHE[b + 14] = RtgiPack2(albedo.r, albedo.g);
    RTGI_CACHE[b + 15] = RtgiPack2(albedo.b, direct.r);
    RTGI_CACHE[b + 16] = RtgiPack2(direct.g, direct.b);
}

void RtgiCacheGetLight(uint slot, out float3 albedo, out float3 direct)
{
    uint b = slot * kRtgiCacheStride;
    float2 a = RtgiUnpack2(RTGI_CACHE[b + 14]);
    float2 c = RtgiUnpack2(RTGI_CACHE[b + 15]);
    float2 d = RtgiUnpack2(RTGI_CACHE[b + 16]);
    albedo = float3(a, c.x);
    direct = float3(c.y, d);
}

// indirect light (irradiance) in buffer parity par (0 = A, 1 = B)
float3 RtgiCacheGetIndirect(uint slot, uint par)
{
    uint b = slot * kRtgiCacheStride + 17u + 2u * par;
    float2 rg = RtgiUnpack2(RTGI_CACHE[b]);
    float2 bs = RtgiUnpack2(RTGI_CACHE[b + 1]);
    return float3(rg, bs.x);
}

void RtgiCacheSetIndirect(uint slot, uint par, float3 E)
{
    uint b = slot * kRtgiCacheStride + 17u + 2u * par;
    RTGI_CACHE[b] = RtgiPack2(E.r, E.g);
    RTGI_CACHE[b + 1] = RtgiPack2(E.b, 0.0);
}

bool RtgiCacheReady(uint slot)
{
    return (RTGI_CACHE[slot * kRtgiCacheStride + 1] & 4u) != 0u;
}

// the light a ray brings from cell slot (pi x radiance leaving it, the units of the gather): albedo x (direct + indirect)
float3 RtgiCacheOutgoing(uint slot, uint par)
{
    float3 alb;
    float3 dir;
    RtgiCacheGetLight(slot, alb, dir);
    return alb * (dir + RtgiCacheGetIndirect(slot, par));
}

// ---- in game (the memory lives for the whole session): [21] = the frame the cell was last used ----
// Find with ageing: a new cell may take the slot of one unused for more than maxAge frames along its probe sequence (cells are
// never removed, so the probe sequences of the others stay whole). created: the caller claimed the slot (empty or taken over)
// and must fill it (RtgiCacheReset first when it was taken over).
int RtgiCacheFindAged(uint key, bool insert, uint frame, uint maxAge, out bool created, out bool takenOver)
{
    created = false;
    takenOver = false;
    uint oldest = 0xffffffffu;
    uint oldAge = 0u;
    for (uint p = 0u; p < kRtgiCacheProbe; ++p)
    {
        uint slot = (key + p * 2654435761u) & (kRtgiCacheCap - 1u);
        uint base = slot * kRtgiCacheStride;
        uint cur = RTGI_CACHE[base];
        if (cur == key)
        {
            return (int)slot;
        }
        if (cur == 0u)
        {
            if (!insert)
            {
                return -1;
            }
            uint prev;
            InterlockedCompareExchange(RTGI_CACHE[base], 0u, key, prev);
            if (prev == 0u)
            {
                created = true;
                return (int)slot;
            }
            if (prev == key)
            {
                return (int)slot;
            }
            continue;
        }
        uint age = frame - RTGI_CACHE[base + 21u];
        if (age > oldAge)
        {
            oldAge = age;
            oldest = slot;
        }
    }
    if (insert && oldest != 0xffffffffu && oldAge > maxAge)
    {
        uint base = oldest * kRtgiCacheStride;
        uint was = RTGI_CACHE[base];
        uint prev;
        InterlockedCompareExchange(RTGI_CACHE[base], was, key, prev);
        if (prev == was)
        {
            created = true;
            takenOver = true;
            return (int)oldest;
        }
    }
    return -1;
}

// a taken-over slot back to empty (all but its key)
void RtgiCacheReset(uint slot)
{
    uint b = slot * kRtgiCacheStride;
    [unroll]
    for (uint k = 1u; k < kRtgiCacheStride; ++k)
    {
        RTGI_CACHE[b + k] = 0u;
    }
}

void RtgiCacheTouch(uint slot, uint frame)
{
    RTGI_CACHE[slot * kRtgiCacheStride + 21u] = frame;
}

#endif
