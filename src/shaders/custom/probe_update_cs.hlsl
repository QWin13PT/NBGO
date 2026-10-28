// ADR-0064 (probe GI, in game, first visible version): the probes' update at the lighting combine, after the voxel lighting.
// One group per probe, one thread per ray (PG_RAYS); the plugin picks the probes round-robin, a budget per frame
// (mgsvcs_probe_light.h). Layout: probe_gi.hlsli. Port of the offline trace (tests/emu/probe_emu_cs.hlsl) to the game's voxel
// world, with these first-version stand-ins (the plan's P4-2 memories come later):
//  1. placement, from the voxel world only (it stays put while the world does): the probe's lattice point when its 6 cm piece
//     is free, else the first free of 26 fixed points around it (at most 0.45 x spacing); none free: the probe is off this round
//  2. trace: each ray marches the occupancy bits (6 levels, this frame's toroidal slots) and on levels 0-1 the 6 cm bricks (an
//     occupied cell without brick bits counts as solid), jumping empty 4 x 4 x 4 blocks (probe_blocks_cs.hlsl). The per-frame
//     layer (characters) is not in the rays.
//  3. light at a hit: the voxel lighting's lit grid (voxel_light_cs.hlsl: sun with voxel shadows, lamps, plus the light measured
//     on screen), only from cells whose remembered surface faces the ray; a hit where the remembered surfaces all face away is a
//     back (no light; counts toward "inside geometry"); a surface never seen: grey (g_pgK.z) x the probes' own light there
//     (their last values: the bounce). A ray that leaves the voxel world: the sky's light from that direction, Fox's sky map
//     turned back into radiance (SkyRadiance: the map is the cosine mean for a surface facing each way, an order-2 SH fit,
//     FINDINGS 2026-10-23; read as radiance it gave up-facing surfaces 0.79x and down-facing 2.4x of Fox's open-sky ambient).
//  4. integrate (group-shared): 8 x 8 irradiance and 16 x 16 distance moments (cos^30), blended into the probe's history at
//     g_pgK.x per round (tau ~1.7 s, frame-rate independent); a new probe averages its first rounds evenly. More than a quarter
//     of the rays on backs: off (on again under 15 %), history kept.
// b2 cPSScene (the combine's), b10 Fox's cPSObject at its sky pass, b12 cProbeGi; t0 occupancy (static), t1 bricks, t5 block
// bits, t6 lit grid (this frame), t7 surface grid, t9 Fox's sky map; s0 linear clamp; u0..u2 probe meta / irradiance / distance.
#define PG_WRITE 1
#include "voxel_gi.hlsli"
#include "voxel_rad.hlsli"
#include "probe_gi.hlsli"

cbuffer cPSScene : register(b2)
{
    float4 g_scene[30];
};
cbuffer cSkyObject : register(b10)
{
    float4 g_skyObj[13];   // [9].zw sky map rect scale
};

ByteAddressBuffer g_occ : register(t0);
ByteAddressBuffer g_brick : register(t1);
ByteAddressBuffer g_blk : register(t5);
ByteAddressBuffer g_lit : register(t6);
ByteAddressBuffer g_surf : register(t7);
Texture2D g_skyMap : register(t9);
SamplerState g_lin : register(s0);

#define PG_MAX_STEPS 768

// Fox's sky light for world direction d (voxel_light_cs.hlsl FoxSky)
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

// The sky's radiance toward direction d, from Fox's irradiance map E (order-2 SH, Fox units: the cosine mean). Per band the
// cosine mean is 1, 2/3, 1/4 x the radiance, so radiance = E0 + 1.5 x odd part + 4 x (even part - E0), with E0 (band 0) = the
// map's mean over the 6 axis directions (band 2 cancels there) and the odd / even parts from E(d) and E(-d). Under open sky
// the probes then give back Fox's own ambient (scratchpad check: 1.00 up, 1.02 sideways; 1.34 facing straight down, from the
// clamp at 0). e0: E0 of this frame's map.
float3 SkyRadiance(float3 d, float3 e0)
{
    const float3 a = FoxSky(d);
    const float3 b = FoxSky(-d);
    return max(2.0 * (a + b) + 0.75 * (a - b) - 3.0 * e0, 0.0);
}

uint Hash(uint x)
{
    x ^= x >> 16;
    x *= 0x7feb352du;
    x ^= x >> 15;
    x *= 0x846ca68bu;
    x ^= x >> 16;
    return x;
}

// a uniformly random rotation (Shoemake's quaternion) from a hash
float3x3 PgRotation(uint h)
{
    const uint h2 = Hash(h + 1u);
    const uint h3 = Hash(h + 2u);
    const float u1 = (float)(h >> 8) * (1.0 / 16777216.0);
    const float u2 = (float)(h2 >> 8) * (1.0 / 16777216.0);
    const float u3 = (float)(h3 >> 8) * (1.0 / 16777216.0);
    const float s1 = sqrt(1.0 - u1);
    const float s2 = sqrt(u1);
    const float x = s1 * sin(6.2831853 * u2);
    const float y = s1 * cos(6.2831853 * u2);
    const float z = s2 * sin(6.2831853 * u3);
    const float w = s2 * cos(6.2831853 * u3);
    return float3x3(1.0 - 2.0 * (y * y + z * z), 2.0 * (x * y - z * w), 2.0 * (x * z + y * w),
        2.0 * (x * y + z * w), 1.0 - 2.0 * (x * x + z * z), 2.0 * (y * z - x * w),
        2.0 * (x * z - y * w), 2.0 * (y * z + x * w), 1.0 - 2.0 * (x * x + y * y));
}

// ray i of the spherical Fibonacci set
float3 PgFib(uint i)
{
    const float z = 1.0 - (2.0 * (float)i + 1.0) / PG_RAYS;
    const float rr = sqrt(saturate(1.0 - z * z));
    const float phi = (float)i * 2.39996323;
    return float3(rr * cos(phi), z, rr * sin(phi));
}

// the voxel world at a point: solid when its cell is occupied on the finest level holding it and, on levels 0-1, its 6 cm piece
// is set (or the cell has no brick bits)
bool PgSolidAt(float3 p)
{
    const float3 eye = g_scene[20].xyz;
    [loop]
    for (int L = 0; L < VG_LEVELS; ++L)
    {
        const float3 gv = (p - VgOrigin(eye, L)) / kVgCell[L];
        if (any(gv < 0.0) || any(gv >= VgDims()))
        {
            continue;
        }
        const int3 c = int3(floor(gv));
        const uint idx = VgSlotIndex(c, L, VgOriginCell(eye, L));
        if (((g_occ.Load((idx >> 5) * 4u) >> (idx & 31u)) & 1u) == 0u)
        {
            return false;
        }
        if (L >= 2)
        {
            return true;
        }
        const uint2 b = g_brick.Load2(idx * 8u);
        if ((b.x | b.y) == 0u)
        {
            return true;
        }
        const int3 sb = clamp(int3(floor((gv - float3(c)) * 4.0)), int3(0, 0, 0), int3(3, 3, 3));
        const uint bit = (uint)((sb.z * 4 + sb.y) * 4 + sb.x);
        return (((bit < 32u ? b.x : b.y) >> (bit & 31u)) & 1u) != 0u;
    }
    return false;
}

float NextT(float t, float gc, int c, int s, float dc, float cell)
{
    if (abs(dc) < 1e-9)
    {
        return 1e30;
    }
    return t + ((float)(c + (s > 0 ? 1 : 0)) - gc) * cell / dc;
}

// March from o along d (finest level first; where a level's window ends, on through the next coarser one). True at the first
// solid cell, with its distance and level; false when the ray leaves the voxel world (or runs out of steps: also the sky).
bool PgTrace(float3 o, float3 d, out float tHit, out int lHit)
{
    const float3 eye = g_scene[20].xyz;
    const int3 dims = int3(VG_DIMX, VG_DIMY, VG_DIMZ);
    const int3 s = int3(d.x >= 0.0 ? 1 : -1, d.y >= 0.0 ? 1 : -1, d.z >= 0.0 ? 1 : -1);
    const float3 ad = abs(d);
    tHit = 1e5;
    lHit = -1;
    float t = 0.0;
    int L = 0;
    [loop]
    while (L < VG_LEVELS)
    {
        const float3 g0 = (o - VgOrigin(eye, L)) / kVgCell[L];
        if (all(g0 >= 0.0) && all(g0 < VgDims()))
        {
            break;
        }
        ++L;
    }
    int steps = 0;
    [loop]
    while (L < VG_LEVELS && steps < PG_MAX_STEPS)
    {
        const float cell = kVgCell[L];
        const float3 org = VgOrigin(eye, L);
        const int3 oc = VgOriginCell(eye, L);
        const float3 dt = float3(ad.x > 1e-9 ? cell / ad.x : 1e30, ad.y > 1e-9 ? cell / ad.y : 1e30, ad.z > 1e-9 ? cell / ad.z : 1e30);
        float3 g = (o + d * t - org) / cell;
        int3 c = clamp(int3(floor(g)), int3(0, 0, 0), dims - 1);
        float tx = NextT(t, g.x, c.x, s.x, d.x, cell);
        float ty = NextT(t, g.y, c.y, s.y, d.y, cell);
        float tz = NextT(t, g.z, c.z, s.z, d.z, cell);
        bool leave = false;
        [loop]
        for (; steps < PG_MAX_STEPS && !leave; ++steps)
        {
            // an empty world-aligned 4 x 4 x 4 block: straight to where the ray leaves it
            const int3 bw = (oc + c) >> 2;
            const int3 sb = bw & int3(VG_DIMX / 4 - 1, VG_DIMY / 4 - 1, VG_DIMZ / 4 - 1);
            const uint bidx = (uint)L * 16384u + (uint)((sb.z * (VG_DIMY / 4) + sb.y) * (VG_DIMX / 4) + sb.x);
            if (((g_blk.Load((bidx >> 5) * 4u) >> (bidx & 31u)) & 1u) == 0u)
            {
                const int3 bmin = bw * 4 - oc;
                const float3 face = org + float3(bmin + int3(s.x > 0 ? 4 : 0, s.y > 0 ? 4 : 0, s.z > 0 ? 4 : 0)) * cell;
                const float ex = ad.x > 1e-9 ? (face.x - o.x) / d.x : 1e30;
                const float ey = ad.y > 1e-9 ? (face.y - o.y) / d.y : 1e30;
                const float ez = ad.z > 1e-9 ? (face.z - o.z) / d.z : 1e30;
                const float te = min(ex, min(ey, ez));
                const int axis = (ex <= ey && ex <= ez) ? 0 : (ey <= ez ? 1 : 2);
                t = max(te, t);
                const float3 g2 = (o + d * t - org) / cell;
                int3 c2 = clamp(int3(floor(g2)), int3(0, 0, 0), dims - 1);
                if (axis == 0)
                {
                    c2.x = s.x > 0 ? bmin.x + 4 : bmin.x - 1;
                }
                else if (axis == 1)
                {
                    c2.y = s.y > 0 ? bmin.y + 4 : bmin.y - 1;
                }
                else
                {
                    c2.z = s.z > 0 ? bmin.z + 4 : bmin.z - 1;
                }
                c = c2;
                tx = NextT(t, g2.x, c.x, s.x, d.x, cell);
                ty = NextT(t, g2.y, c.y, s.y, d.y, cell);
                tz = NextT(t, g2.z, c.z, s.z, d.z, cell);
                leave = any(c < 0) || any(c >= dims);
                continue;
            }
            const uint idx = VgSlotIndex(c, L, oc);
            if (((g_occ.Load((idx >> 5) * 4u) >> (idx & 31u)) & 1u) != 0u)
            {
                bool solid = true;
                float hitT = t;
                if (L < 2)
                {
                    const uint2 sbits = g_brick.Load2(idx * 8u);
                    if ((sbits.x | sbits.y) != 0u)
                    {
                        // the cell's 6 cm pieces from where the ray entered to where it leaves
                        const float sc = 0.25 * cell;
                        const float texit = min(tx, min(ty, tz));
                        const float3 sv = (o + d * t - (org + float3(c) * cell)) / sc;
                        int3 b = clamp(int3(floor(sv)), int3(0, 0, 0), int3(3, 3, 3));
                        float ux = NextT(t, sv.x, b.x, s.x, d.x, sc);
                        float uy = NextT(t, sv.y, b.y, s.y, d.y, sc);
                        float uz = NextT(t, sv.z, b.z, s.z, d.z, sc);
                        const float3 du = dt * 0.25;
                        float tc = t;
                        solid = false;
                        [loop]
                        for (int k = 0; k < 10; ++k)
                        {
                            const uint bit = (uint)((b.z * 4 + b.y) * 4 + b.x);
                            if ((((bit < 32u ? sbits.x : sbits.y) >> (bit & 31u)) & 1u) != 0u)
                            {
                                solid = true;
                                hitT = tc;
                                break;
                            }
                            if (ux < uy && ux < uz)
                            {
                                tc = ux;
                                ux += du.x;
                                b.x += s.x;
                            }
                            else if (uy < uz)
                            {
                                tc = uy;
                                uy += du.y;
                                b.y += s.y;
                            }
                            else
                            {
                                tc = uz;
                                uz += du.z;
                                b.z += s.z;
                            }
                            if (any(b < 0) || any(b > 3) || tc > texit + 1e-6)
                            {
                                break;
                            }
                        }
                    }
                }
                if (solid)
                {
                    tHit = hitT;
                    lHit = L;
                    return true;
                }
            }
            if (tx < ty && tx < tz)
            {
                t = tx;
                tx += dt.x;
                c.x += s.x;
                leave = c.x < 0 || c.x >= VG_DIMX;
            }
            else if (ty < tz)
            {
                t = ty;
                ty += dt.y;
                c.y += s.y;
                leave = c.y < 0 || c.y >= VG_DIMY;
            }
            else
            {
                t = tz;
                tz += dt.z;
                c.z += s.z;
                leave = c.z < 0 || c.z >= VG_DIMZ;
            }
        }
        ++L;
    }
    return false;
}

// Light leaving the surface a ray hit (a = weight; rgb already weighted): the lit grid's cells around the hit point (trilinear)
// whose remembered surface faces the ray. backW: the weight of remembered surfaces facing away (the ray hit a surface's back).
float4 PgHitLight(float3 ph, float3 d, int L, out float backW)
{
    const float3 eye = g_pgLitEye.xyz;
    const float3 gq = (ph - VrOrigin(eye, L)) / VrCell(L) - 0.5;
    const int3 c0 = int3(floor(gq));
    const float3 f = gq - float3(c0);
    float3 sum = 0.0;
    float ws = 0.0;
    backW = 0.0;
    [loop]
    for (int i = 0; i < 8; ++i)
    {
        const int3 o = int3(i & 1, (i >> 1) & 1, i >> 2);
        const int3 cc = c0 + o;
        if (!VrInside(cc))
        {
            continue;
        }
        const float w = (o.x ? f.x : 1.0 - f.x) * (o.y ? f.y : 1.0 - f.y) * (o.z ? f.z : 1.0 - f.z);
        const int3 wc = VrWorldCell(eye, cc, L);
        const uint4 s0 = g_surf.Load4(VrIndex(VrWrap(wc), L) * 32u);
        if (s0.w != 1u || s0.z != VrTag(wc))
        {
            continue;
        }
        const float3 n = OctDecode(float2(s0.y & 65535u, s0.y >> 16) / 65535.0);
        const float facing = -dot(n, d);
        if (facing > 0.05)
        {
            const uint2 h = g_lit.Load2(VrIndex(cc, L) * 8u);
            sum += f16tof32(uint3(h.x & 65535u, h.x >> 16, h.y & 65535u)) * w;
            ws += w;
        }
        else if (facing < -0.5)
        {
            backW += w;
        }
    }
    return float4(sum, ws);
}

// placement candidates around the lattice point (x spacing): first free one wins (fixed order: the same answer every round)
static const float3 kPlace[27] = {
    float3(0.0, 0.0, 0.0),
    float3(0.0, 0.15, 0.0), float3(0.15, 0.0, 0.0), float3(-0.15, 0.0, 0.0), float3(0.0, 0.0, 0.15), float3(0.0, 0.0, -0.15),
    float3(0.0, -0.15, 0.0),
    float3(0.0, 0.3, 0.0), float3(0.3, 0.0, 0.0), float3(-0.3, 0.0, 0.0), float3(0.0, 0.0, 0.3), float3(0.0, 0.0, -0.3),
    float3(0.0, -0.3, 0.0),
    float3(0.17, 0.17, 0.17), float3(-0.17, 0.17, 0.17), float3(0.17, 0.17, -0.17), float3(-0.17, 0.17, -0.17),
    float3(0.17, -0.17, 0.17), float3(-0.17, -0.17, 0.17), float3(0.17, -0.17, -0.17), float3(-0.17, -0.17, -0.17),
    float3(0.0, 0.45, 0.0), float3(0.45, 0.0, 0.0), float3(-0.45, 0.0, 0.0), float3(0.0, 0.0, 0.45), float3(0.0, 0.0, -0.45),
    float3(0.0, -0.45, 0.0)
};

groupshared float4 gs_L[PG_RAYS];   // radiance rgb, distance (negative - 1: a back)
groupshared float3 gs_D[PG_RAYS];
groupshared uint gs_back;
groupshared uint gs_free;
groupshared float3 gs_axis[6];

[numthreads(PG_RAYS, 1, 1)]
void main(uint3 gid : SV_GroupID, uint3 tid : SV_GroupThreadID)
{
    const uint g = (g_pgRun.x + gid.x) % (uint)PG_TOTAL;
    const int c = (int)(g / PG_PER);
    const uint slot = g % PG_PER;
    const int3 sxyz = int3(slot % PG_DX, (slot / PG_DX) % PG_DY, slot / (PG_DX * PG_DY));
    const int3 org = g_pgOrg[c].xyz;
    const int3 wi = org + ((sxyz - org) & int3(PG_DX - 1, PG_DY - 1, PG_DZ - 1));
    const float sp = PgSpacing(c);
    const float3 lattice = (float3(wi) + 0.5) * sp;
    const uint4 meta = g_pgMeta.Load4(g * 16u);
    const uint tag = PgTag(wi);
    const bool fresh = meta.x != tag;
    const uint r = tid.x;
    if (r == 0u)
    {
        gs_back = 0u;
        gs_free = 0u;
    }
    GroupMemoryBarrierWithGroupSync();
    if (r < 27u && !PgSolidAt(lattice + kPlace[r] * sp))
    {
        InterlockedOr(gs_free, 1u << r);
    }
    if (r >= 32u && r < 38u)
    {
        const uint k = r - 32u;   // the sky map along the 6 axes: its band 0 for SkyRadiance
        gs_axis[k] = FoxSky(float3(k == 0u ? 1.0 : (k == 1u ? -1.0 : 0.0), k == 2u ? 1.0 : (k == 3u ? -1.0 : 0.0),
            k == 4u ? 1.0 : (k == 5u ? -1.0 : 0.0)));
    }
    GroupMemoryBarrierWithGroupSync();
    const float3 e0 = (gs_axis[0] + gs_axis[1] + gs_axis[2] + gs_axis[3] + gs_axis[4] + gs_axis[5]) * (1.0 / 6.0);
    const uint freeMask = gs_free;
    const bool placed = freeMask != 0u;
    const float3 off = placed ? kPlace[firstbitlow(freeMask)] * sp : float3(0.0, 0.0, 0.0);
    const float3 q = lattice + off;
    const float cap = 4.0 * sp;

    // this round's ray: the Fibonacci set under a random rotation, new every round
    const float3x3 R = PgRotation(Hash(g * 0x9E3779B9u ^ Hash(g_pgRun.z + 17u)));
    const float3 d = normalize(mul(R, PgFib(r)));
    float4 Lr = float4(0.0, 0.0, 0.0, cap);
    if (placed)
    {
        float tH;
        int lH;
        if (!PgTrace(q, d, tH, lH))
        {
            Lr = float4(SkyRadiance(d, e0) * g_pgK.y, cap);
        }
        else
        {
            const float3 ph = q + d * max(tH - 0.01 * kVgCell[lH], 0.0);
            const float T = min(tH, cap);
            float backW;
            const float4 hl = PgHitLight(ph, d, lH, backW);
            if (hl.a > 0.02)
            {
                Lr = float4(hl.rgb / hl.a, T);
            }
            else if (backW > 0.0)
            {
                Lr = float4(0.0, 0.0, 0.0, -(T + 1.0));
                InterlockedAdd(gs_back, 1u);
            }
            else
            {
                float cov;
                Lr = float4(g_pgK.z * PgField(ph, -d, -d, cov), T);
            }
        }
    }
    Lr = all(Lr == Lr) && all(abs(Lr) < 6e4) ? Lr : float4(0.0, 0.0, 0.0, cap);   // never NaN / Inf
    gs_L[r] = Lr;
    gs_D[r] = d;
    GroupMemoryBarrierWithGroupSync();

    const float bf = (float)gs_back / PG_RAYS;
    const bool wasOn = !fresh && (meta.y & 1u) != 0u;
    const bool on = placed && ((wasOn || fresh) ? bf <= 0.25 : bf < 0.15);
    const uint count = fresh ? 0u : ((meta.y >> 8) & 255u);
    const float alpha = count == 0u ? 1.0 : max(1.0 / (float)(count + 1u), g_pgK.x);
    if (on)
    {
        if (r < (uint)(PG_IRR * PG_IRR))
        {
            const float3 dk = PgOctDec((float2(r % PG_IRR, r / PG_IRR) + 0.5) / PG_IRR);
            float3 sum = 0.0;
            [loop]
            for (uint j = 0; j < (uint)PG_RAYS; ++j)
            {
                const float cs = dot(dk, gs_D[j]);
                if (cs > 0.0)
                {
                    sum += gs_L[j].rgb * cs;
                }
            }
            sum *= 4.0 / PG_RAYS;   // the cosine mean of the radiance (Fox's diffuse-light units)
            const uint a = (g * (PG_IRR * PG_IRR) + r) * 8u;
            float3 old = sum;
            if (count > 0u)
            {
                const uint2 h = g_pgIrrB.Load2(a);
                old = f16tof32(uint3(h.x & 65535u, h.x >> 16, h.y & 65535u));
            }
            const float3 nw = max(lerp(old, sum, alpha), 0.0);
            const uint3 hq = f32tof16(min(nw, 60000.0));
            g_pgIrrB.Store2(a, uint2(hq.x | (hq.y << 16), hq.z));
        }
        [unroll]
        for (uint m = 0; m < 2u; ++m)
        {
            const uint k = r + m * (uint)PG_RAYS;
            const float3 dk = PgOctDec((float2(k % PG_DEP, k / PG_DEP) + 0.5) / PG_DEP);
            float ws = 0.0;
            float m1 = 0.0;
            float m2 = 0.0;
            [loop]
            for (uint j = 0; j < (uint)PG_RAYS; ++j)
            {
                const float c2 = dot(dk, gs_D[j]);
                if (c2 > 0.0)
                {
                    // c^30 by squaring (c^2, c^4, c^8, c^16)
                    const float q2 = c2 * c2;
                    const float q4 = q2 * q2;
                    const float q8 = q4 * q4;
                    const float q16 = q8 * q8;
                    const float w = q16 * q8 * q4 * q2;
                    const float T = gs_L[j].w < 0.0 ? -gs_L[j].w - 1.0 : gs_L[j].w;
                    ws += w;
                    m1 += w * T;
                    m2 += w * T * T;
                }
            }
            const uint a = (g * (PG_DEP * PG_DEP) + k) * 4u;
            float2 old = float2(cap, cap * cap);
            if (count > 0u)
            {
                const uint h = g_pgDepB.Load(a);
                old = f16tof32(uint2(h & 65535u, h >> 16));
            }
            // few rays fall in a narrow lobe each round: their weight sets how far this round moves it
            const float2 mu = ws > 1e-6 ? float2(m1, m2) / ws : old;
            const float2 nw = lerp(old, mu, alpha * saturate(ws / 0.3));
            const uint2 hq = f32tof16(clamp(nw, 0.0, 60000.0));
            g_pgDepB.Store(a, hq.x | (hq.y << 16));
        }
    }
    if (r == 0u)
    {
        const uint nc = on ? min(count + 1u, 255u) : count;
        g_pgMeta.Store4(g * 16u, uint4(tag, (on ? 1u : 0u) | (nc << 8), PgPackOffset(off, sp), 0u));
    }
}
