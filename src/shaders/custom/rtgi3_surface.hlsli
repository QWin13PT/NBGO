// RTGI v3 surface memory (ADR-0058, 2026-10-22; analysis/rtgi_v3_design.md 4.2): what a surface looks like and how the direct
// light falls on it, learnt from the pixels the camera has shown, so a ray that lands there later (off screen too) knows the
// light it sends on. Successor of RTGI v2's light memory (rtgi_cache.hlsli) with the faults found in the audit removed:
//   - fixed 0.5 m cells (one per facing axis) whatever the camera distance: a point never changes cell as you walk, and the
//     inside and outside of a hut never share one far away (v2: 0.25 m doubling with the distance, up to 128 m);
//   - values exposure-free (x g_expo), so eye adaptation never sits in the memory;
//   - the per-pass sums in fixed point scaled by the frame's own light level (4095 = the last pass's brightest direct light)
//     with stochastic rounding: unbiased for dim light (v2: an absolute 1/64 step, dim lamps rounded to 0);
//   - one running mean per cell (albedo slow, direct light fast); no relight rays, so nothing in here re-rolls from frame to
//     frame. The indirect light a cell sends on (round 2) is the GI its own pixels got last frame (Rtgi3SurfGI), the light
//     volume's only for surfaces no pixel has shown;
//   - a coarse 4 m layer of the albedo seen, the guess for a surface no pixel has shown (v2: the frame's median, which jumped
//     with the view).
// Layout of RTGI3_SURF (RWStructuredBuffer<uint>): fine cells [0, kS3Cap x kS3Stride), coarse cells after them
// (kS3CoarseCap x kS3CStride), then the list of the cells pixels touched this pass (kS3TouchCap entries).
// Fine cell: [0] key (0 empty), [1] flags (bit 0 seen by pixels, 1 made by a ray, 2 ready), [2] seen updates, [3] the pass pixels
// last touched it, [4] albedo rg, [5] albedo b | direct r, [6] direct gb (halves), [7] the pass it was last used, [8] this pass's
// pixel count (reused by the GI write after the resolve), [9..11] albedo sums (x 255), [12..14] direct sums (x the pass's
// scale), [15] GI sum r, [16] the pixels' GI rg (halves), [17] its b (half) | GI updates (high 16 bits), [18] GI sum g, [19] GI
// sum b (GI sums x the pass's GI scale). The GI is exposure-free like the direct light. (Round 1 tried caching the volume's own
// light here: the shed 83 -> 73 % placed and slower; removed.)
// Coarse cell: [0] key, [1] count, [2..4] albedo sums (x 255), [5..7] spare.

#ifndef RTGI3_SURFACE_HLSLI
#define RTGI3_SURFACE_HLSLI

static const uint kS3Cap = 1u << 19;
static const uint kS3Stride = 20u;
static const uint kS3CoarseCap = 1u << 16;
static const uint kS3CStride = 8u;
static const uint kS3TouchCap = 1u << 20;
static const uint kS3Probe = 16u;
static const float kS3Cell = 0.5;
static const float kS3CoarseCell = 4.0;

uint S3CoarseBase()
{
    return kS3Cap * kS3Stride;
}

uint S3TouchBase()
{
    return S3CoarseBase() + kS3CoarseCap * kS3CStride;
}

uint S3Hash(uint x)
{
    x ^= x >> 16;
    x *= 0x7feb352d;
    x ^= x >> 15;
    x *= 0x846ca68b;
    x ^= x >> 16;
    return x;
}

uint S3Key(float3 pw, float3 n)
{
    int3 c = int3(floor(pw / kS3Cell));
    float3 an = abs(n);
    uint axis = an.x >= an.y && an.x >= an.z ? 0u : (an.y >= an.z ? 1u : 2u);
    float comp = axis == 0u ? n.x : (axis == 1u ? n.y : n.z);
    uint face = axis * 2u + (comp < 0.0 ? 1u : 0u);
    // g_epoch (rtgi3_cs.hlsl; 0 offline): a new one in game leaves the old entries unfound
    return S3Hash((uint)c.x * 73856093u ^ S3Hash((uint)c.y * 19349663u ^ S3Hash((uint)c.z * 83492791u ^ face ^ g_epoch * 0x9e3779b9u))) | 1u;
}

// The slot of key, or -1. insert: claim an empty slot, or one unused for more than maxAge passes along the probe sequence
// (created = the caller claimed it and fills it; taken = it held another cell and must be reset first).
int S3Find(uint key, bool insert, uint pass, uint maxAge, out bool created, out bool taken)
{
    created = false;
    taken = false;
    uint oldest = 0xffffffffu;
    uint oldAge = 0u;
    [loop]
    for (uint i = 0u; i < kS3Probe; ++i)
    {
        uint slot = (key + i * 2654435761u) & (kS3Cap - 1u);
        uint base = slot * kS3Stride;
        uint cur = RTGI3_SURF[base];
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
            InterlockedCompareExchange(RTGI3_SURF[base], 0u, key, prev);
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
        uint age = pass - RTGI3_SURF[base + 7u];
        if (age > oldAge)
        {
            oldAge = age;
            oldest = slot;
        }
    }
    if (insert && oldest != 0xffffffffu && oldAge > maxAge)
    {
        uint base = oldest * kS3Stride;
        uint was = RTGI3_SURF[base];
        uint prev;
        InterlockedCompareExchange(RTGI3_SURF[base], was, key, prev);
        if (prev == was)
        {
            created = true;
            taken = true;
            return (int)oldest;
        }
    }
    return -1;
}

void S3Reset(uint slot)
{
    uint b = slot * kS3Stride;
    [unroll]
    for (uint k = 1u; k < kS3Stride; ++k)
    {
        RTGI3_SURF[b + k] = 0u;
    }
}

bool S3Ready(uint slot)
{
    return (RTGI3_SURF[slot * kS3Stride + 1u] & 4u) != 0u;
}

void S3GetLight(uint slot, out float3 albedo, out float3 direct)
{
    uint b = slot * kS3Stride;
    float2 a = float2(f16tof32(RTGI3_SURF[b + 4u] & 0xffffu), f16tof32(RTGI3_SURF[b + 4u] >> 16));
    float2 c = float2(f16tof32(RTGI3_SURF[b + 5u] & 0xffffu), f16tof32(RTGI3_SURF[b + 5u] >> 16));
    float2 d = float2(f16tof32(RTGI3_SURF[b + 6u] & 0xffffu), f16tof32(RTGI3_SURF[b + 6u] >> 16));
    albedo = float3(a, c.x);
    direct = float3(c.y, d);
}

void S3SetLight(uint slot, float3 albedo, float3 direct)
{
    uint b = slot * kS3Stride;
    RTGI3_SURF[b + 4u] = f32tof16(albedo.r) | (f32tof16(albedo.g) << 16);
    RTGI3_SURF[b + 5u] = f32tof16(albedo.b) | (f32tof16(direct.r) << 16);
    RTGI3_SURF[b + 6u] = f32tof16(direct.g) | (f32tof16(direct.b) << 16);
}

void S3Use(uint slot, uint pass)
{
    RTGI3_SURF[slot * kS3Stride + 7u] = pass;
}

// the GI the cell's pixels got (running mean), if any pixel has written it yet
bool S3GetGI(uint slot, out float3 E)
{
    uint b = slot * kS3Stride;
    uint w17 = RTGI3_SURF[b + 17u];
    E = float3(f16tof32(RTGI3_SURF[b + 16u] & 0xffffu), f16tof32(RTGI3_SURF[b + 16u] >> 16), f16tof32(w17 & 0xffffu));
    return (w17 >> 16) != 0u;
}

// ---- coarse layer: the albedo seen per 4 m, the guess for surfaces no pixel has shown ----
int S3CoarseFind(float3 pw, bool insert)
{
    int3 c = int3(floor(pw / kS3CoarseCell));
    uint key = S3Hash((uint)c.x * 2654435761u ^ S3Hash((uint)c.y * 40503u ^ S3Hash((uint)c.z * 2246822519u))) | 1u;
    [loop]
    for (uint i = 0u; i < 8u; ++i)
    {
        uint slot = (key + i * 2654435761u) & (kS3CoarseCap - 1u);
        uint base = S3CoarseBase() + slot * kS3CStride;
        uint cur = RTGI3_SURF[base];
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
            InterlockedCompareExchange(RTGI3_SURF[base], 0u, key, prev);
            if (prev == 0u || prev == key)
            {
                return (int)slot;
            }
        }
    }
    return -1;
}

void S3CoarseAdd(float3 pw, float3 albedo)
{
    int slot = S3CoarseFind(pw, true);
    if (slot < 0)
    {
        return;
    }
    uint base = S3CoarseBase() + (uint)slot * kS3CStride;
    uint prev;
    InterlockedAdd(RTGI3_SURF[base + 1u], 1u, prev);
    if (prev > (1u << 20))
    {
        return;   // plenty: keep the sums from overflowing
    }
    InterlockedAdd(RTGI3_SURF[base + 2u], (uint)(saturate(albedo.r) * 255.0 + 0.5));
    InterlockedAdd(RTGI3_SURF[base + 3u], (uint)(saturate(albedo.g) * 255.0 + 0.5));
    InterlockedAdd(RTGI3_SURF[base + 4u], (uint)(saturate(albedo.b) * 255.0 + 0.5));
}

bool S3CoarseAlbedo(float3 pw, out float3 albedo)
{
    albedo = 0.0;
    int slot = S3CoarseFind(pw, false);
    if (slot < 0)
    {
        return false;
    }
    uint base = S3CoarseBase() + (uint)slot * kS3CStride;
    uint n = min(RTGI3_SURF[base + 1u], (1u << 20) + 1u);
    if (n == 0u)
    {
        return false;
    }
    albedo = float3(RTGI3_SURF[base + 2u], RTGI3_SURF[base + 3u], RTGI3_SURF[base + 4u]) / (255.0 * n);
    return true;
}

#endif
