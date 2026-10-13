// Voxel lighting (ADR-0039 steps 3 + 4): one thread per radiance-grid cell (6 levels x 64 x 32 x 64). PER-FRAME light, no history.
//  1. Surface memory: where visible pixels fell this frame, store the cell's average colour and direction in the persistent
//     surface grid (toroidal slot + world tag, voxel_rad.hlsli). Surface data only, never light.
//  2. Light: every cell with a known surface (seen now or before) is lit this frame by the sun (direction and colour from Fox's sun
//     light constants, shadow traced through the voxel world), the sky (Fox's sky tint, sky visibility traced upward) and every lamp
//     in the lamp memory (drawn this frame or in the last seconds, shadow cone-traced). lit = albedo x incoming light,
//     in Fox's diffuse-light units, stored as f16 for voxel_gi_cs.hlsl. Every cell is lit the same way, on screen or not.
//
// t5 density (3D, stacked), s0 linear clamp, t6 accumulation (this frame), t7 lamp memory (128 x 96 bytes, world space, voxel_lamps_cs.hlsl),
// u0 surface grid (persistent, 32 bytes per slot), u1 lit grid; b2 cPSScene (deferred style), b11 sun cPSLight copy, b12 (x sky, y lamps,
// z sun scale, w ambient scale; path tracing below), b10 copy of Fox's cPSObject at its sky light pass, t8 last frame's lit grid
// (after the bounce pass), t9 Fox's sky irradiance map (g_sphericalMaps).
//
// PATH-TRACED mode (g_pt.w > 0, ADR-0039 "voxel path tracing", human 2026-10-10: "I want something like pathtracing"; a short
// catch-up time for bounce light accepted): Fox's ambient is not used at all. Each surface cell shoots PT_RAYS cosine rays (a new
// rotation every frame); a ray that hits the voxel world brings back the light leaving the surface it hit LAST frame (which already
// holds its own bounce: unlimited bounces through the feedback), a ray that escapes brings Fox's live sky light for that direction.
// The incoming light is averaged in WORLD space per surface slot (blend g_pt.w, about 0.1 s), never on screen: no ghosting.
// lit = albedo x (direct + traced incoming).
#include "voxel_gi.hlsli"
#include "voxel_rad.hlsli"
#include "voxel_trace.hlsli"

#define LAMP_TABLE 128
#define LAMP_ENTRY 96

cbuffer cPSScene : register(b2)
{
    float4 g_scene[30];
};
cbuffer cSunLight : register(b11)
{
    float4 g_sun[9];   // [0] direction to the sun (view space), [1] colour, [3] sky tint
};
cbuffer cMgsvcsVoxLight : register(b12)
{
    float4 g_lp;    // x sky scale, y lamp scale, z sun scale
    float4 g_pt;    // xyz last frame's eye (the lit grid of t8 is laid out around it), w path tracing blend (0 = off)
    float4 g_pt2;   // x frame counter, y ray reach (m), z sky map valid
};
cbuffer cSkyObject : register(b10)
{
    float4 g_skyObj[13];   // Fox's cPSObject at SkyLight_Encode: [9].zw sky map rect scale
};
ByteAddressBuffer g_prevLit : register(t8);
Texture2D g_skyMap : register(t9);

Texture3D<float> g_dens : register(t5);
SamplerState g_lin : register(s0);
ByteAddressBuffer g_acc : register(t6);
ByteAddressBuffer g_lamps : register(t7);
RWByteAddressBuffer g_surf : register(u0);
RWByteAddressBuffer g_lit : register(u1);

float3 ToWorldDir(float3 v)
{
    return float3(dot(g_scene[8].xyz, v), dot(g_scene[9].xyz, v), dot(g_scene[10].xyz, v));
}

float3 ToWorldPos(float3 v)
{
    return ToWorldDir(v) + float3(g_scene[8].w, g_scene[9].w, g_scene[10].w);
}

uint PackRgb8(float3 c)
{
    uint3 q = (uint3)(saturate(c) * 255.0 + 0.5);
    return q.x | (q.y << 8) | (q.z << 16);
}

float3 UnpackRgb8(uint v)
{
    return float3(v & 255u, (v >> 8) & 255u, (v >> 16) & 255u) / 255.0;
}

#define PT_RAYS 6

float Hash(uint3 v)
{
    uint h = v.x * 73856093u ^ v.y * 19349663u ^ v.z * 83492791u;
    h ^= h >> 13;
    h *= 0x5bd1e995u;
    h ^= h >> 15;
    return (h & 0xffffffu) / 16777216.0;
}

// Fox's sky light for a surface facing world direction d (its SkyLight_Encode lookup, which takes a view-space normal)
float3 FoxSky(float3 d)
{
    float3 v = float3(g_scene[8].x * d.x + g_scene[9].x * d.y + g_scene[10].x * d.z,
        g_scene[8].y * d.x + g_scene[9].y * d.y + g_scene[10].y * d.z,
        g_scene[8].z * d.x + g_scene[9].z * d.y + g_scene[10].z * d.z);
    float r = sqrt(saturate(0.5 * v.z + 0.5));
    float l = length(v.xy);
    float2 dir = l > 1e-6 ? v.xy / l : float2(1.0, 0.0);
    float2 uv = (-dir * r * 0.40625 + 0.5) * g_skyObj[9].zw;
    return g_skyMap.SampleLevel(g_lin, uv, 0).xyz;
}

// incoming light from the hemisphere around n (world), traced through the voxel world: hits read last frame's lit grid,
// escapes read Fox's sky. Returns irradiance in Fox's light-buffer units (open sky: about Fox's sky light for n).
float3 TraceIncoming(float3 eye, float3 p0, float3 n, float cell, uint3 seed)
{
    float3 up = abs(n.y) < 0.95 ? float3(0.0, 1.0, 0.0) : float3(1.0, 0.0, 0.0);
    float3 T = normalize(cross(up, n));
    float3 B = cross(n, T);
    float spin = frac(Hash(seed) + g_pt2.x * 0.61803399);
    float reach = max(g_pt2.y, 4.0);
    float3 sum = 0.0;
    [loop]
    for (int i = 0; i < PT_RAYS; ++i)
    {
        float u1 = frac((i + 0.5) / PT_RAYS + g_pt2.x * 0.7548777);
        float u2 = frac(i * 0.61803399 + spin);
        float r = sqrt(u1);
        float3 dir = normalize(T * (r * cos(6.2831853 * u2)) + B * (r * sin(6.2831853 * u2)) + n * sqrt(1.0 - u1));
        float t = cell * 0.5;
        bool hit = false;
        float3 L = 0.0;
        [loop]
        for (int k = 0; k < 40 && t < reach; ++k)
        {
            float stepLen;
            bool inside;
            int lv;
            float3 p = p0 + dir * t;
            float d = VgSample(g_dens, g_lin, eye, p, max(t * kVgConeSlope, cell * 0.5), stepLen, inside, lv);
            if (!inside)
            {
                break;
            }
            if (d > 0.35)
            {
                hit = true;
                L = VrLitSmooth(g_prevLit, g_pt.xyz, p, lv).rgb;
                break;
            }
            t += stepLen;
        }
        if (!hit)
        {
            L = FoxSky(dir) * g_lp.x;
        }
        sum += L;
    }
    return sum / PT_RAYS;
}

[numthreads(4, 4, 4)]
void main(uint3 id : SV_DispatchThreadID)
{
    int level = (int)(id.z >> 6);   // VR_DZ = 64
    int3 c = int3(id.x, id.y, (int)(id.z & 63u));
    if (id.x >= VR_DX || id.y >= VR_DY || level >= VG_LEVELS)
    {
        return;
    }
    float3 eye = g_scene[20].xyz;
    uint idx = VrIndex(c, level);
    int3 w = VrWorldCell(eye, c, level);
    int3 sc = VrWrap(w);
    uint sAddr = VrIndex(sc, level) * 32u;   // 32 bytes per slot: surface (16) + remembered ambient (16)
    uint tag = VrTag(w);
    uint aAddr = idx * VR_ACC_STRIDE;
    uint count = g_acc.Load(aAddr + 12);
    float3 albedo;
    float3 n;
    // remembered ambient of this surface: Fox's light on it minus our direct part, measured while it is on screen
    uint4 s0 = g_surf.Load4(sAddr);
    uint4 s1 = g_surf.Load4(sAddr + 16u);
    bool pt = g_pt.w > 0.0 && g_pt2.z > 0.0;
    bool ambKnown = s0.w == 1u && s0.z == tag && s1.w == (pt ? 2u : 1u);
    float3 ambOld = ambKnown ? f16tof32(uint3(s1.x & 65535u, s1.x >> 16, s1.y & 65535u)) : 0.0;
    if (count > 0u)
    {
        float inv = 1.0 / (VR_FIXED * (float)count);
        albedo = float3(g_acc.Load3(aAddr + 16)) * inv;
        n = normalize(float3(g_acc.Load3(aAddr + 28)) * inv - 1.0 + 1e-5);
        float2 o = OctEncode(n);
        uint2 qo = (uint2)(saturate(o) * 65535.0 + 0.5);
        g_surf.Store4(sAddr, uint4(PackRgb8(albedo), qo.x | (qo.y << 16), tag, 1u));
        if (!(s0.w == 1u && s0.z == tag))
        {
            g_surf.Store4(sAddr + 16u, uint4(0u, 0u, 0u, 0u));   // slot re-used by another cell: its ambient is not ours
        }
        // Lit the same way as unseen cells: using Fox's own light for cells on screen made the light jump whenever a
        // surface crossed the screen edge (human 2026-10-09: "lighting changing rapidly while looking at something").
    }
    else
    {
        if (s0.w != 1u || s0.z != tag)
        {
            g_lit.Store2(idx * 8u, uint2(0u, 0u));
            return;
        }
        albedo = UnpackRgb8(s0.x);
        n = OctDecode(float2(s0.y & 65535u, s0.y >> 16) / 65535.0);
    }
    float cell = VrCell(level);
    float3 center = VrOrigin(eye, level) + (float3(c) + 0.5) * cell;
    // the remembered surface must still have geometry: carving (moved / destroyed objects, characters that walked on) or the
    // dynamic layer emptying leaves colour and direction behind, which lit up as "light from nowhere"
    {
        float3 gv = (center - VgOrigin(eye, level)) / kVgCell[level];
        float occ = all(gv >= 0.5) && all(gv <= VgDims() - 0.5) ? g_dens.SampleLevel(g_lin, VgDensUvw(gv, level), 0) : 0.0;
        if (occ < 0.05)
        {
            if (count == 0u)
            {
                g_surf.Store4(sAddr, uint4(0u, 0u, 0u, 0u));
                g_surf.Store4(sAddr + 16u, uint4(0u, 0u, 0u, 0u));
            }
            g_lit.Store2(idx * 8u, uint2(0u, 0u));
            return;
        }
    }
    float3 p0 = center + n * (cell * 0.6);
    float exposure = g_scene[23].z;
    float3 E = 0.0;
    // sun (or moon)
    float3 Ls = normalize(ToWorldDir(g_sun[0].xyz));
    float ndl = saturate(dot(n, Ls));
    if (ndl > 0.0 && g_lp.z > 0.0)
    {
        float vis = VgTransmittance(g_dens, g_lin, eye, p0, Ls, 150.0, 0.5, 3.0, false);
        E += exposure * g_sun[1].xyz * ndl * vis * g_lp.z;
    }
    // sky (only used for surfaces whose ambient was never measured on screen)
    float3 Esky = 0.0;
    if (g_lp.x > 0.0 && !pt && !(ambKnown || count > 0u))
    {
        // sky visibility from four rays around the surface's upward-facing half (one ray was blocky and on / off)
        float3 up = normalize(n + float3(0.0, 1.0, 0.0) + 1e-4);
        float3 ta = normalize(cross(abs(up.y) < 0.95 ? float3(0.0, 1.0, 0.0) : float3(1.0, 0.0, 0.0), up));
        float3 tb = cross(up, ta);
        float vis = 0.0;
        [unroll]
        for (int r = 0; r < 4; ++r)
        {
            float a = r * 1.5707963 + 0.4;
            float3 d = normalize(up + (ta * cos(a) + tb * sin(a)) * 0.6);
            vis += VgTransmittance(g_dens, g_lin, eye, p0, d, 60.0, 0.5, 3.0, false);
        }
        vis *= 0.25;
        Esky = g_sun[3].xyz * vis * (0.5 + 0.5 * n.y) * g_lp.x;   // Fox uses the sky tint without exposure (its sky reflection)
    }
    // lamps from the lamp memory (voxel_lamps_cs.hlsl): world space, drawn this frame or remembered for a few seconds.
    // Entry: +0 position, type (0 SS point, 1 SS spot, 2 NA spot); +16 colour, diffuse rate; +32 spot direction; +48 attenuation
    // (x add distance, z NA falloff, w SS falloff); +64 cone (x umbra cos, y 1 / penumbra range, z exponent).
    if (g_lp.y > 0.0)
    {
        [loop]
        for (int i = 0; i < LAMP_TABLE; ++i)
        {
            uint b = (uint)i * LAMP_ENTRY;
            float4 cr = asfloat(g_lamps.Load4(b + 16));
            if (dot(cr.xyz, 1.0) <= 0.0)
            {
                continue;
            }
            float4 pt = asfloat(g_lamps.Load4(b));
            int type = (int)pt.w;
            float4 p6 = asfloat(g_lamps.Load4(b + 48));
            float4 p7 = asfloat(g_lamps.Load4(b + 64));
            float3 toL = pt.xyz - center;
            float len = length(toL);
            float3 Ld = toL / max(len, 1e-4);
            float l2 = max(len * len, 1e-4);
            float att;
            if (type == 0)
            {
                float dist = len + p6.x;
                float d2 = dist * dist;
                att = 1.0 / d2 - d2 * p6.w;
            }
            else if (type == 1)
            {
                att = 1.0 / l2 - l2 * p6.w;
            }
            else   // 2 NA spot, 3 NA point: (1 - (len^2)^8 x falloff) / len^2
            {
                float q = l2 * l2;
                q = q * q;
                q = q * q;   // (len^2)^8, as Lighting_Spot_NA
                att = (1.0 - q * p6.z) / l2;
            }
            att = clamp(att, 0.0, 100.0);
            if (type == 1 || type == 2)
            {
                float3 sd = normalize(asfloat(g_lamps.Load3(b + 32)) + 1e-6);
                float cosa = dot(sd, -Ld);
                att *= pow(saturate((cosa - p7.x) * p7.y), max(p7.z, 1e-3));
            }
            float nl = saturate(dot(n, Ld));
            if (att * nl * dot(cr.xyz, 1.0) < 1e-5)
            {
                continue;
            }
            float4 sp = asfloat(g_lamps.Load4(b + 80));   // shadow target lifted out of the lamp's housing (voxel_lamps_cs.hlsl)
            float3 toS = sp.w > 0.0 ? sp.xyz - p0 : toL;
            float lenS = length(toS);
            float vis = VgConeTransmittance(g_dens, g_lin, eye, p0, toS / max(lenS, 1e-4), max(lenS - 0.5, 0.0), 0.15, 3.0);
            E += exposure * cr.xyz * att * nl * vis * cr.w * g_lp.y;
        }
    }
    // direct light (sun, lamps) is always ours, on screen or not, so nothing switches at the screen edge. The rest of Fox's light
    // (ambient: sky, probes, baked bounce) is measured whenever the surface is on screen and remembered with it (gently smoothed);
    // a surface never measured falls back to our sky estimate.
    float3 direct = albedo * E;
    float3 amb;
    if (pt)
    {
        // path traced incoming light, averaged per surface in world space (first frames: plain average, then blend g_pt.w)
        float3 inc = TraceIncoming(eye, p0, n, cell, uint3(w + 4096));
        uint n0 = ambKnown ? s1.z : 0u;
        float a = max(1.0 / (float)(n0 + 1u), saturate(g_pt.w));
        float3 acc = ambKnown ? lerp(ambOld, inc, a) : inc;
        acc = all(acc == acc) && all(acc < 1e4) ? max(acc, 0.0) : 0.0;
        uint3 ha = f32tof16(min(acc, 60000.0));
        g_surf.Store4(sAddr + 16u, uint4(ha.x | (ha.y << 16), ha.z, min(n0 + 1u, 255u), 2u));
        amb = albedo * acc;
    }
    else if (count > 0u)
    {
        float3 lfox = float3(g_acc.Load3(aAddr)) / (VR_FIXED * (float)count);
        float3 meas = max(lfox - direct, 0.0);
        amb = ambKnown ? lerp(ambOld, meas, 0.25) : meas;
        uint3 ha = f32tof16(min(amb, 60000.0));
        g_surf.Store4(sAddr + 16u, uint4(ha.x | (ha.y << 16), ha.z, 0u, 1u));
    }
    else
    {
        amb = ambKnown ? ambOld : albedo * Esky;
    }
    float3 lit = direct + amb * (g_lp.w > 0.0 ? g_lp.w : 1.0);
    lit = all(lit == lit) && all(lit < 1e4) ? max(lit, 0.0) : 0.0;   // never NaN / Inf
    uint3 h = f32tof16(min(lit, 60000.0));
    g_lit.Store2(idx * 8u, uint2(h.x | (h.y << 16), h.z));
}
