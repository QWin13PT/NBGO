// Probe GI (ADR-0064) in game: the probe field's layout, shared by probe_update_cs.hlsl (trace + blend, at the lighting combine)
// and probe_apply_cs.hlsl (the light per pixel, at Fox's ambient pass). Needs voxel_gi.hlsli. Plugin side: mgsvcs_probe_light.h.
//
// Three cascades of 32 x 16 x 32 probes, 1 / 2 / 4 m apart (32 / 64 / 128 m wide, half as tall), fixed to the world: probe
// (i, j, k) of a cascade sits at ((i, j, k) + 0.5) x spacing plus its relocation offset. The window follows the camera by whole
// probes; a probe's data lives in a toroidal slot (world index & (dims - 1)) tagged with its world index, so moving never copies
// and a slot taken over by a new probe is recognised. Global probe id = cascade x PG_PER + slot.
//   meta (16 bytes per probe): x tag (world index & 1023 per axis, 10 bits each, bit 30 = written), y bit 0 on, bits 8-15
//        rounds blended so far (capped), z relocation offset (3 signed bytes, x spacing / 127), w unused
//   irradiance: 8 x 8 octahedral texels per probe (y up), 8 bytes each (f16 r, g, b), in Fox's diffuse-light units (the cosine
//        mean of the incoming radiance: what Fox's light buffer holds before the albedo multiply)
//   distance: 16 x 16 octahedral texels per probe, 4 bytes each (f16 mean, f16 mean^2), metres, capped at 4 x spacing
#ifndef PROBE_GI_HLSLI
#define PROBE_GI_HLSLI

#define PG_DX 32
#define PG_DY 16
#define PG_DZ 32
#define PG_PER (PG_DX * PG_DY * PG_DZ)
#define PG_CASCADES 3
#define PG_TOTAL (PG_PER * PG_CASCADES)
#define PG_IRR 8
#define PG_DEP 16
#define PG_RAYS 128

cbuffer cProbeGi : register(b12)
{
    int4 g_pgOrg[PG_CASCADES];   // xyz world probe index of window cell 0, per cascade
    float4 g_pgSp;               // xyz spacing per cascade (m), w lookup bias (x spacing)
    uint4 g_pgRun;               // x first probe of this dispatch, y probes in it, z frame counter
    float4 g_pgK;                // x blend of a settled probe per round (from tau), y sky scale, z grey of unseen surfaces, w strength
    float4 g_pgLitEye;           // xyz eye the voxel lighting's lit grid is laid out around
};

// PG_WRITE (the update pass): the probe buffers as UAVs (read and written); else read-only (the apply pass)
#ifdef PG_WRITE
RWByteAddressBuffer g_pgMeta : register(u0);
RWByteAddressBuffer g_pgIrrB : register(u1);
RWByteAddressBuffer g_pgDepB : register(u2);
#else
ByteAddressBuffer g_pgMeta : register(t2);
ByteAddressBuffer g_pgIrrB : register(t3);
ByteAddressBuffer g_pgDepB : register(t4);
#endif

float PgSpacing(int c)
{
    return c == 0 ? g_pgSp.x : (c == 1 ? g_pgSp.y : g_pgSp.z);
}

uint PgSlot(int3 wi)
{
    int3 s = wi & int3(PG_DX - 1, PG_DY - 1, PG_DZ - 1);
    return (uint)((s.z * PG_DY + s.y) * PG_DX + s.x);
}

uint PgTag(int3 wi)
{
    uint3 t = (uint3)(wi & 1023);
    return t.x | (t.y << 10) | (t.z << 20) | (1u << 30);
}

float3 PgOffset(uint packed, float sp)
{
    int3 b = int3((int)(packed << 24) >> 24, (int)(packed << 16) >> 24, (int)(packed << 8) >> 24);
    return float3(b) * (sp / 127.0);
}

uint PgPackOffset(float3 o, float sp)
{
    int3 b = clamp(int3(round(o * (127.0 / sp))), int3(-127, -127, -127), int3(127, 127, 127));
    return (uint)(b.x & 255) | ((uint)(b.y & 255) << 8) | ((uint)(b.z & 255) << 16);
}

// octahedral map with y up (as the offline prototype, tests/emu/probe_emu_cs.hlsl)
float2 PgOctEnc(float3 d)
{
    float sum = abs(d.x) + abs(d.y) + abs(d.z);
    float px = d.x / sum;
    float pz = d.z / sum;
    if (d.y < 0.0)
    {
        float tx = (1.0 - abs(pz)) * (px >= 0.0 ? 1.0 : -1.0);
        float tz = (1.0 - abs(px)) * (pz >= 0.0 ? 1.0 : -1.0);
        px = tx;
        pz = tz;
    }
    return float2(px * 0.5 + 0.5, pz * 0.5 + 0.5);
}

float3 PgOctDec(float2 uv)
{
    float px = uv.x * 2.0 - 1.0;
    float pz = uv.y * 2.0 - 1.0;
    float y = 1.0 - abs(px) - abs(pz);
    if (y < 0.0)
    {
        float tx = (1.0 - abs(pz)) * (px >= 0.0 ? 1.0 : -1.0);
        float tz = (1.0 - abs(px)) * (pz >= 0.0 ? 1.0 : -1.0);
        px = tx;
        pz = tz;
    }
    return normalize(float3(px, y, pz));
}

float3 PgIrrTexel(uint p, int x, int y)
{
    uint2 h = g_pgIrrB.Load2((p * (PG_IRR * PG_IRR) + (uint)(y * PG_IRR + x)) * 8u);
    return f16tof32(uint3(h.x & 65535u, h.x >> 16, h.y & 65535u));
}

// a probe's irradiance for normal n (bilinear, clamped at the map's border)
float3 PgIrr(uint p, float3 n)
{
    float2 uv = PgOctEnc(n);
    float fx = clamp(uv.x * PG_IRR - 0.5, 0.0, PG_IRR - 1.0);
    float fy = clamp(uv.y * PG_IRR - 0.5, 0.0, PG_IRR - 1.0);
    int x0 = (int)fx;
    int y0 = (int)fy;
    int x1 = min(x0 + 1, PG_IRR - 1);
    int y1 = min(y0 + 1, PG_IRR - 1);
    float ax = fx - x0;
    float ay = fy - y0;
    return PgIrrTexel(p, x0, y0) * ((1.0 - ax) * (1.0 - ay)) + PgIrrTexel(p, x1, y0) * (ax * (1.0 - ay)) +
        PgIrrTexel(p, x0, y1) * ((1.0 - ax) * ay) + PgIrrTexel(p, x1, y1) * (ax * ay);
}

// a probe's distance moments toward direction d (nearest texel)
float2 PgDep(uint p, float3 d)
{
    float2 uv = PgOctEnc(d);
    int x = min((int)(uv.x * PG_DEP), PG_DEP - 1);
    int y = min((int)(uv.y * PG_DEP), PG_DEP - 1);
    uint h = g_pgDepB.Load((p * (PG_DEP * PG_DEP) + (uint)(y * PG_DEP + x)) * 4u);
    return f16tof32(uint2(h & 65535u, h >> 16));
}

// Cascade c's light at world point pnt with normal n: DDGI's blend of the 8 probes around it (trilinear x wrap (wb^2 + 0.2) x
// Chebyshev visibility, weights under 0.2 crushed; the ADR-0064 P1 profile). Returns irradiance and the weight sum (0: no probe).
float3 PgSampleCascade(int c, float3 pnt, float3 n, float3 toEye, out float wsum)
{
    const float sp = PgSpacing(c);
    float3 pb = pnt + (n * 0.2 + toEye * 0.8) * (g_pgSp.w * sp);
    float3 g = pb / sp - 0.5 - float3(g_pgOrg[c].xyz);
    int3 b0 = int3(floor(g));
    float3 a = g - float3(b0);
    float3 sum = 0.0;
    float ws = 0.0;
    [loop]
    for (int k = 0; k < 8; ++k)
    {
        int3 o = int3(k & 1, (k >> 1) & 1, (k >> 2) & 1);
        int3 x = b0 + o;
        if (any(x < 0) || x.x >= PG_DX || x.y >= PG_DY || x.z >= PG_DZ)
        {
            continue;
        }
        int3 wi = g_pgOrg[c].xyz + x;
        uint p = (uint)c * PG_PER + PgSlot(wi);
        uint4 m = g_pgMeta.Load4(p * 16u);
        if (m.x != PgTag(wi) || (m.y & 1u) == 0u)
        {
            continue;   // not traced yet since it entered the window, or off (inside geometry)
        }
        float3 q = (float3(wi) + 0.5) * sp + PgOffset(m.z, sp);
        float3 toP = q - pb;
        float dist = length(toP);
        float3 dir = dist > 1e-5 ? toP / dist : n;
        float tri = (o.x ? a.x : 1.0 - a.x) * (o.y ? a.y : 1.0 - a.y) * (o.z ? a.z : 1.0 - a.z);
        float wb = (dot(dir, n) + 1.0) * 0.5;
        float w = wb * wb + 0.2;
        float2 mu = PgDep(p, -dir);
        if (dist > mu.x)
        {
            float var = abs(mu.y - mu.x * mu.x);
            float dd = dist - mu.x;
            float ch = var / (var + dd * dd);
            w *= max(0.05, ch * ch * ch);
        }
        const float crush = 0.2;
        if (w < crush)
        {
            w *= w * w / (crush * crush);
        }
        w *= tri;
        sum += PgIrr(p, n) * w;
        ws += w;
    }
    wsum = ws;
    return ws > 1e-6 ? sum / ws : 0.0;
}

// The probes' light at a world point, finest cascade first: each cascade fades out over its last probes (0 within one probe of
// its edge, 1 from three in) into the next coarser one, the coarsest into nothing. coverage: how much of the result the probes
// hold (0 = no probe reaches: the caller keeps the game's light).
float3 PgField(float3 p, float3 n, float3 toEye, out float coverage)
{
    float3 sum = 0.0;
    float remain = 1.0;
    [loop]
    for (int c = 0; c < PG_CASCADES && remain > 1e-3; ++c)
    {
        float sp = PgSpacing(c);
        float3 g = p / sp - 0.5 - float3(g_pgOrg[c].xyz);
        float3 e3 = min(g, float3(PG_DX - 1, PG_DY - 1, PG_DZ - 1) - g);
        float fc = saturate((min(e3.x, min(e3.y, e3.z)) - 1.0) * 0.5);
        if (fc <= 0.0)
        {
            continue;
        }
        float ws;
        float3 E = PgSampleCascade(c, p, n, toEye, ws);
        fc *= saturate(ws * 20.0);   // most probes off or hidden: partly the next cascade (or the game) instead
        float wc = fc * remain;
        sum += E * wc;
        remain -= wc;
    }
    coverage = 1.0 - remain;
    return coverage > 1e-4 ? sum / coverage : 0.0;
}

#endif
