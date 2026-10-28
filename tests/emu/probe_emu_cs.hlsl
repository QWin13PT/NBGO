// ADR-0064 P4-0: the probe GI trace on the GPU, run by tests/emu/probe_emu.cpp on the world tests/ref/ref_trace.cpp exports
// (REF_PROBE_EXPORT). A line-by-line port of ref_trace's probe mode with REF_PROBE_VOXEL=2, REF_PROBE_SUNMEM=1 and
// REF_PROBE_BRICKLEVELS (the P4 plan's configuration), so the two fields can be compared and the trace timed:
//   PROBE_TRACE      one thread per (probe, ray): march the occupancy bits (6 levels) and the 4 x 4 x 4 bricks (the finest
//                    levels), light the hit (the side's sun memory on the levels that have it, else the sun traced through the
//                    voxels; lamps with voxel shadows; last pass's probes for the bounce), or the sky where the ray escapes
//   PROBE_INTEGRATE  one group per probe: 8 x 8 octahedral irradiance and 16 x 16 distance moments (cos^30) from its rays;
//                    a probe whose rays meet more than a quarter backs goes off
// Differences from the CPU, by design: the alpha-card coin uses a 32-bit hash (the CPU a 64-bit one), the sky is a 256 x 256
// octahedral table of the CPU's sky (bilinear), surface colours are stored in 8 bits.

#define VC (128u * 64u * 128u)
#define NONE 0xFFFFFFFFu
#define IRR 8
#define DEP 16

cbuffer cProbe : register(b0)
{
    float4 g_org;     // xyz grid origin, w spacing
    uint4 g_dims;     // nx, ny, nz, probe count
    uint4 g_run;      // x rays per probe, y pass, z brick levels, w sun-memory levels
    float4 g_sun;     // xyz direction to the sun, w lamp count
    float4 g_sunCol;  // xyz colour, w probe lookup bias (x spacing)
    float4 g_misc;    // x vpad (cells), y lamp stop (cells), z voxel sun start (cells), w unused
    uint4 g_batch;    // x first probe of this dispatch, y seed
    float4 g_lv[6];   // per level: cell, origin xyz
};

ByteAddressBuffer g_occ : register(t0);      // bits, 6 levels x VC
ByteAddressBuffer g_brick : register(t1);    // brick levels x VC x 2 uints
ByteAddressBuffer g_slotIdx : register(t2);  // 6 x VC uints, NONE = no data
ByteAddressBuffer g_slots : register(t3);    // 52 words per slot: 6 sides x (n.xyz, w, albedo rgb8 + sun memory a8), op, 3 pad,
                                             // 6 sides x the lamp memory rgb (P4-0b)
StructuredBuffer<float4> g_probes : register(t4);   // xyz position (relocated), w = 1 on after relocation
StructuredBuffer<float> g_rot : register(t5);       // passes x probes x 9 (t1, a, t2)
StructuredBuffer<float4> g_fib : register(t6);      // the ray set
Texture2D<float4> g_sky : register(t7);             // the sky's light per direction (octahedral, y up)
StructuredBuffer<float> g_lamps : register(t8);     // 20 floats per lamp
StructuredBuffer<float> g_prevIrr : register(t9);   // last pass: probes x 64 x rgb
StructuredBuffer<float> g_prevDep : register(t10);  // last pass: probes x 256 x (mean, mean^2)
StructuredBuffer<float> g_prevOn : register(t11);   // last pass: 1 = on
ByteAddressBuffer g_alpha : register(t15);   // P4-0b (PROBE_FAST): 1 bit per cell, 1 = see-through (alpha cards, opacity < 0.99)
StructuredBuffer<float4> g_rot4 : register(t16);   // P4-0b (PROBE_FAST): the rotations as 3 float4 per (pass, probe)
ByteAddressBuffer g_brickBox : register(t18);   // P4-0b (PROBE_BRICKBOX): per brick cell the box of its set sub-cells, 2 bits per
                                                 // bound (min x, max x, min y, max y, min z, max z), brick levels x VC uints
ByteAddressBuffer g_bmask : register(t17);  // P4-0b (PROBE_BLOCKS): per level 32 x 16 x 32 blocks x 64 bits, the occupancy of the
                                             // block's 4 x 4 x 4 cells, block by block: one load per block entered
ByteAddressBuffer g_blk : register(t13);     // P4-0b empty-space skipping: per level 32 x 16 x 32 bits, 1 = a cell of that 4 x 4 x 4
                                             // block is occupied (PROBE_SKIP)
SamplerState g_lin : register(s0);

static const float kPi = 3.14159265;

float LvCell(int L) { return g_lv[L].x; }
float3 LvOrg(int L) { return g_lv[L].yzw; }

bool LvInside(int L, float3 p)
{
    float3 g = (p - LvOrg(L)) / LvCell(L);
    return all(g >= 0.0) && g.x < 128.0 && g.y < 64.0 && g.z < 128.0;
}

bool OccBit(int L, uint id)
{
    uint idx = (uint)L * VC + id;
    return ((g_occ.Load((idx >> 5) * 4) >> (idx & 31u)) & 1u) != 0u;
}

#define SLOT_WORDS 52u
uint SlotOf(int L, uint id) { return g_slotIdx.Load(((uint)L * VC + id) * 4); }
float3 SideN(uint sl, int f) { return asfloat(g_slots.Load3((sl * SLOT_WORDS + (uint)f * 5u) * 4)); }
float SideW(uint sl, int f) { return asfloat(g_slots.Load((sl * SLOT_WORDS + (uint)f * 5u + 3u) * 4)); }
uint SideAlb(uint sl, int f) { return g_slots.Load((sl * SLOT_WORDS + (uint)f * 5u + 4u) * 4); }
float SlotOp(uint sl) { return asfloat(g_slots.Load((sl * SLOT_WORDS + 30u) * 4)); }
float3 SideLamp(uint sl, int f) { return asfloat(g_slots.Load3((sl * SLOT_WORDS + 34u + (uint)f * 3u) * 4)); }

uint Hash(uint x)
{
    x ^= x >> 16;
    x *= 0x7feb352du;
    x ^= x >> 15;
    x *= 0x846ca68bu;
    x ^= x >> 16;
    return x;
}

int FaceOf(float3 n)
{
    float3 a = abs(n);
    if (a.x >= a.y && a.x >= a.z)
        return n.x >= 0.0 ? 0 : 1;
    if (a.y >= a.z)
        return n.y >= 0.0 ? 2 : 3;
    return n.z >= 0.0 ? 4 : 5;
}

struct VHit
{
    float t;
    float3 p;
    int L;
    uint id;
    uint slot;
    int face;
    bool back;
};

float NextT(float t, float gc, int c, int s, float dc, float cell)
{
    if (abs(dc) < 1e-9)
        return 1e30;
    return t + ((float)(c + (s > 0 ? 1 : 0)) - gc) * cell / dc;
}

// ref_trace.cpp vtrace: march from o along d through the levels (finest first, the next coarser one where a level ends)
bool VTrace(float3 o, float3 d, float tmax, uint seed, bool skipStart, out VHit h)
{
    h = (VHit)0;
    float t = 0.0;
    int L = 0;
    [loop]
    while (L < 6 && !LvInside(L, o))
        ++L;
    bool first = true;
    [loop]
    while (L < 6)
    {
        const float cell = LvCell(L);
        const float3 org = LvOrg(L);
        float3 p = o + d * t;
        float3 g = (p - org) / cell;
        int3 c = clamp(int3(floor(g)), int3(0, 0, 0), int3(127, 63, 127));
        int3 s = int3(d.x >= 0.0 ? 1 : -1, d.y >= 0.0 ? 1 : -1, d.z >= 0.0 ? 1 : -1);
        float tx = NextT(t, g.x, c.x, s.x, d.x, cell), ty = NextT(t, g.y, c.y, s.y, d.y, cell), tz = NextT(t, g.z, c.z, s.z, d.z, cell);
        float dtx = abs(d.x) > 1e-9 ? cell / abs(d.x) : 1e30, dty = abs(d.y) > 1e-9 ? cell / abs(d.y) : 1e30;
        float dtz = abs(d.z) > 1e-9 ? cell / abs(d.z) : 1e30;
        int lastAxis = -1;
        bool leave = false;
#ifdef PROBE_BLOCKS
        int3 curB = int3(-1, -1, -1);
        uint2 bm = uint2(0u, 0u);
#endif
        [loop]
        for (int step = 0; step < 1024 && !leave; ++step)
        {
#ifdef PROBE_BLOCKS
            const int3 bcB = c >> 2;
            if (any(bcB != curB))
            {
                curB = bcB;
                bm = g_bmask.Load2(((uint)L * 16384u + (uint)((bcB.z * 16 + bcB.y) * 32 + bcB.x)) * 8u);
            }
            const bool blockEmpty = (bm.x | bm.y) == 0u;
#endif
#if defined(PROBE_SKIP) || defined(PROBE_BLOCKS)
            {
                // a 4 x 4 x 4 block with nothing in it: straight to where the ray leaves it (the same hits as cell by cell)
                const int3 bc = c >> 2;
#ifdef PROBE_BLOCKS
                if (blockEmpty)
#else
                const uint bidx = (uint)L * 16384u + (uint)((bc.z * 16 + bc.y) * 32 + bc.x);
                if (((g_blk.Load((bidx >> 5) * 4) >> (bidx & 31u)) & 1u) == 0u)
#endif
                {
                    const float3 bmin = org + float3(bc * 4) * cell;
                    const float3 face = bmin + float3(s.x > 0 ? 4.0 : 0.0, s.y > 0 ? 4.0 : 0.0, s.z > 0 ? 4.0 : 0.0) * cell;
                    const float ex = abs(d.x) > 1e-9 ? (face.x - o.x) / d.x : 1e30, ey = abs(d.y) > 1e-9 ? (face.y - o.y) / d.y : 1e30;
                    const float ez = abs(d.z) > 1e-9 ? (face.z - o.z) / d.z : 1e30;
                    const float te = min(ex, min(ey, ez));
                    const int axis = (ex <= ey && ex <= ez) ? 0 : (ey <= ez ? 1 : 2);
                    if (te > tmax)
                    {
                        h.L = -2;   // stopped at tmax (P4-0b short rays)
                        return false;
                    }
                    t = max(te, t);
                    const float3 g2 = (o + d * t - org) / cell;
                    int3 c2 = clamp(int3(floor(g2)), int3(0, 0, 0), int3(127, 63, 127));
                    if (axis == 0)
                        c2.x = s.x > 0 ? bc.x * 4 + 4 : bc.x * 4 - 1;
                    else if (axis == 1)
                        c2.y = s.y > 0 ? bc.y * 4 + 4 : bc.y * 4 - 1;
                    else
                        c2.z = s.z > 0 ? bc.z * 4 + 4 : bc.z * 4 - 1;
                    c = c2;
                    tx = NextT(t, g2.x, c.x, s.x, d.x, cell);
                    ty = NextT(t, g2.y, c.y, s.y, d.y, cell);
                    tz = NextT(t, g2.z, c.z, s.z, d.z, cell);
                    lastAxis = axis;
                    first = false;
                    leave = c.x < 0 || c.x >= 128 || c.y < 0 || c.y >= 64 || c.z < 0 || c.z >= 128;
                    continue;
                }
            }
#endif
            uint id = (uint)((c.z * 64 + c.y) * 128 + c.x);
#ifdef PROBE_BLOCKS
            const uint cbit = (uint)(((c.z & 3) * 4 + (c.y & 3)) * 4 + (c.x & 3));
            const bool occHere = (((cbit < 32u ? bm.x : bm.y) >> (cbit & 31u)) & 1u) != 0u;
#else
            const bool occHere = OccBit(L, id);
#endif
            if (occHere && !(first && skipStart && lastAxis < 0))
            {
#ifdef PROBE_FAST
                // every occupied cell has its record; it is read only for a see-through cell (the coin) or at the hit
                const uint aidx = (uint)L * VC + id;
                const bool alphaCell = ((g_alpha.Load((aidx >> 5) * 4) >> (aidx & 31u)) & 1u) != 0u;
                uint sl = alphaCell ? SlotOf(L, id) : 0u;
#else
                uint sl = SlotOf(L, id);
#endif
                bool goesOn = false;
                float hitT = t;
                int hitAxis = lastAxis;
#ifdef PROBE_FAST
                if ((uint)L < g_run.z)
#else
                if ((uint)L < g_run.z && sl != NONE)
#endif
                {
                    // the cell's 4 x 4 x 4 brick from where the ray entered to where it leaves
                    float sc = 0.25 * cell, texit = min(tx, min(ty, tz));
                    float3 co = org + float3(c) * cell;
                    float t0 = t;
                    int ax = lastAxis;
                    bool boxMiss = false;
#ifdef PROBE_BRICKBOX
                    {
                        // the ray against the box of the brick's set sub-cells: past it untouched, else its walk starts there
                        const uint bx = g_brickBox.Load(((uint)L * VC + id) * 4);
                        const float3 bmin = co + float3(bx & 3u, (bx >> 4) & 3u, (bx >> 8) & 3u) * sc;
                        const float3 bmax = co + (float3((bx >> 2) & 3u, (bx >> 6) & 3u, (bx >> 10) & 3u) + 1.0) * sc;
                        const float3 inv = float3(abs(d.x) > 1e-9 ? 1.0 / d.x : 1e30, abs(d.y) > 1e-9 ? 1.0 / d.y : 1e30,
                                                  abs(d.z) > 1e-9 ? 1.0 / d.z : 1e30);
                        const float3 ta = (bmin - o) * inv, tb = (bmax - o) * inv;
                        const float3 tn = min(ta, tb), tf = max(ta, tb);
                        const float tEnter = max(tn.x, max(tn.y, tn.z)), tLeave = min(tf.x, min(tf.y, tf.z));
                        if (tLeave < max(t, tEnter) || tEnter > texit)
                            boxMiss = true;
                        else if (tEnter > t)
                        {
                            t0 = tEnter;
                            ax = (tn.x >= tn.y && tn.x >= tn.z) ? 0 : (tn.y >= tn.z ? 1 : 2);
                        }
                    }
#endif
                    uint2 sb = boxMiss ? uint2(0u, 0u) : g_brick.Load2(((uint)L * VC + id) * 8);
                    float3 sv = (o + d * t0 - co) / sc;
                    int3 b = clamp(int3(floor(sv)), int3(0, 0, 0), int3(3, 3, 3));
                    float ux = NextT(t0, sv.x, b.x, s.x, d.x, sc), uy = NextT(t0, sv.y, b.y, s.y, d.y, sc), uz = NextT(t0, sv.z, b.z, s.z, d.z, sc);
                    float dux = abs(d.x) > 1e-9 ? sc / abs(d.x) : 1e30, duy = abs(d.y) > 1e-9 ? sc / abs(d.y) : 1e30;
                    float duz = abs(d.z) > 1e-9 ? sc / abs(d.z) : 1e30;
                    float tc = t0;
                    goesOn = true;
                    [loop]
                    for (int k = 0; k < 16 && !boxMiss; ++k)
                    {
                        uint bit = (uint)((b.z * 4 + b.y) * 4 + b.x);
                        uint word = bit < 32u ? sb.x : sb.y;
                        if (((word >> (bit & 31u)) & 1u) != 0u)
                        {
                            goesOn = false;
                            hitT = tc;
                            hitAxis = ax;
                            break;
                        }
                        if (ux < uy && ux < uz)
                        {
                            tc = ux;
                            ux += dux;
                            b.x += s.x;
                            ax = 0;
                        }
                        else if (uy < uz)
                        {
                            tc = uy;
                            uy += duy;
                            b.y += s.y;
                            ax = 1;
                        }
                        else
                        {
                            tc = uz;
                            uz += duz;
                            b.z += s.z;
                            ax = 2;
                        }
                        if (any(b < 0) || any(b > 3) || tc > texit + 1e-6)
                            break;
                    }
                }
#ifdef PROBE_FAST
                if (!goesOn && alphaCell && SlotOp(sl) < 0.99)
#else
                if (!goesOn && sl != NONE && SlotOp(sl) < 0.99)
#endif
                {
                    uint hh = Hash(seed ^ (id * 0x9E3779B9u) ^ ((uint)L << 28));
                    goesOn = (hh >> 8) * (1.0 / 16777216.0) >= SlotOp(sl);
                }
                if (!goesOn)
                {
#ifdef PROBE_FAST
                    if (!alphaCell)
                        sl = SlotOf(L, id);
#endif
                    h.t = hitT;
                    h.p = o + d * hitT;
                    h.L = L;
                    h.id = id;
                    h.slot = sl;
                    int f = hitAxis == 0 ? (s.x > 0 ? 1 : 0) : hitAxis == 1 ? (s.y > 0 ? 3 : 2) : hitAxis == 2 ? (s.z > 0 ? 5 : 4) : FaceOf(-d);
                    h.face = f;
                    h.back = false;
                    if (sl != NONE && SideW(sl, f) <= 0.0)
                    {
                        // no surface on that side: the best side facing the ray, else the heaviest (a back when it clearly faces away)
                        int best = -1;
                        float bw = 0.0;
                        [unroll]
                        for (int k2 = 0; k2 < 6; ++k2)
                        {
                            float wk = SideW(sl, k2);
                            if (wk > 0.0 && dot(SideN(sl, k2), d) < 0.0 && wk > bw)
                            {
                                bw = wk;
                                best = k2;
                            }
                        }
                        if (best >= 0)
                            h.face = best;
                        else
                        {
                            [unroll]
                            for (int k3 = 0; k3 < 6; ++k3)
                            {
                                float wk = SideW(sl, k3);
                                if (wk > bw)
                                {
                                    bw = wk;
                                    h.face = k3;
                                }
                            }
                            h.back = dot(SideN(sl, h.face), d) > 0.5;
                        }
                    }
                    return true;
                }
            }
            first = false;
            if (tx < ty && tx < tz)
            {
                t = tx;
                tx += dtx;
                c.x += s.x;
                lastAxis = 0;
                leave = c.x < 0 || c.x >= 128;
            }
            else if (ty < tz)
            {
                t = ty;
                ty += dty;
                c.y += s.y;
                lastAxis = 1;
                leave = c.y < 0 || c.y >= 64;
            }
            else
            {
                t = tz;
                tz += dtz;
                c.z += s.z;
                lastAxis = 2;
                leave = c.z < 0 || c.z >= 128;
            }
            if (!leave && t > tmax)
            {
                h.L = -2;   // stopped at tmax (P4-0b short rays)
                return false;
            }
        }
        ++L;
        first = false;
    }
    h.L = -1;   // left every level: the sky
    return false;
}

int FinestLevel(float3 p)
{
    int L = 0;
    [loop]
    while (L < 5 && !LvInside(L, p))
        ++L;
    return L;
}

float LampAtten(uint k, float3 p, float3 n, out float3 toL)
{
    uint b = k * 20u;
    int family = (int)g_lamps[b];
    float3 pos = float3(g_lamps[b + 1], g_lamps[b + 2], g_lamps[b + 3]);
    float3 dd = pos - p;
    float len = length(dd);
    toL = dd / max(len, 1e-4);
    float ndl = dot(n, toL);
    if (ndl <= 0.0)
        return 0.0;
    float a;
    if (family == 0)
    {
        float x = max(g_lamps[b + 11], len) + g_lamps[b + 7];
        a = max(1.0 / (x * x) - x * x * g_lamps[b + 10], 0.0);
    }
    else if (family == 1)
    {
        float l2 = len * len;
        a = min(max(1.0 / l2 - l2 * g_lamps[b + 10], 0.0), g_lamps[b + 12] > 0.0 ? g_lamps[b + 12] : 1e30);
    }
    else
    {
        float l2 = max(len * len, 1e-4);
        a = max((1.0 - pow(l2, 8.0) * g_lamps[b + 9]) / l2, 0.0);
    }
    if (family == 1 || family == 3)
    {
        float c = dot(float3(g_lamps[b + 13], g_lamps[b + 14], g_lamps[b + 15]), -toL);
        a *= pow(saturate((c - g_lamps[b + 16]) * g_lamps[b + 17]), g_lamps[b + 18]);
    }
    return a * ndl;
}

// ref_trace.cpp directVoxel with the sun memory: memory on the levels that have it, the sun through the voxels beyond
float3 Direct(float3 p, float3 n, uint seed, VHit hv)
{
#ifdef PROBE_MEMONLY
    // P4-0b: the sun and lamp memories alone (every level has them): no march in the shading
    float memS = (float)(SideAlb(hv.slot, hv.face) >> 24) / 255.0;
    float3 oS = dot(n, g_sun.xyz) > 0.0 ? g_sunCol.xyz * (dot(n, g_sun.xyz) * memS) : 0.0;
    return oS + SideLamp(hv.slot, hv.face);
#endif
    float3 o = 0.0;
    bool sunDone = false;
    if ((uint)hv.L < g_run.w)
    {
        float mem = (float)(SideAlb(hv.slot, hv.face) >> 24) / 255.0;
        if (dot(n, g_sun.xyz) > 0.0)
            o = g_sunCol.xyz * (dot(n, g_sun.xyz) * mem);
        sunDone = true;
    }
    if (g_batch.z != 0u && (uint)hv.L < g_run.w)
        return o + SideLamp(hv.slot, hv.face);   // P4-0b: the side's lamp memory instead of a march to every lamp
    int lv = FinestLevel(p);
    p += n * g_misc.z * LvCell(lv);
    float ndl = dot(n, g_sun.xyz);
    VHit h;
    if (!sunDone && ndl > 0.0 && !VTrace(p, g_sun.xyz, 1e4, seed ^ 0x51u, false, h))
        o = g_sunCol.xyz * ndl;
    [loop]
    for (uint k = 0; k < (uint)g_sun.w; ++k)
    {
        float3 toL;
        float a = LampAtten(k, p, n, toL);
        if (a <= 0.0)
            continue;
        float3 pos = float3(g_lamps[k * 20u + 1], g_lamps[k * 20u + 2], g_lamps[k * 20u + 3]);
        float dist = length(pos - p);
        int ll = FinestLevel(pos);
        float stop = max(0.25, g_misc.y * LvCell(ll));
        if (!VTrace(p, toL, max(dist - stop, 0.0), seed ^ 0x77u, true, h))
            o += float3(g_lamps[k * 20u + 4], g_lamps[k * 20u + 5], g_lamps[k * 20u + 6]) * a;
    }
    return o;
}

float2 OctEnc(float3 d)
{
    float sum = abs(d.x) + abs(d.y) + abs(d.z);
    float px = d.x / sum, pz = d.z / sum;
    if (d.y < 0.0)
    {
        float tx = (1.0 - abs(pz)) * (px >= 0.0 ? 1.0 : -1.0), tz = (1.0 - abs(px)) * (pz >= 0.0 ? 1.0 : -1.0);
        px = tx;
        pz = tz;
    }
    return float2(px * 0.5 + 0.5, pz * 0.5 + 0.5);
}

float3 OctDec(float u, float v)
{
    float px = u * 2.0 - 1.0, pz = v * 2.0 - 1.0;
    float y = 1.0 - abs(px) - abs(pz);
    if (y < 0.0)
    {
        float tx = (1.0 - abs(pz)) * (px >= 0.0 ? 1.0 : -1.0), tz = (1.0 - abs(px)) * (pz >= 0.0 ? 1.0 : -1.0);
        px = tx;
        pz = tz;
    }
    return normalize(float3(px, y, pz));
}

float3 IrrAt(uint p, float3 n)
{
    float2 uv = OctEnc(n);
    float fx = clamp(uv.x * IRR - 0.5, 0.0, IRR - 1.0), fy = clamp(uv.y * IRR - 0.5, 0.0, IRR - 1.0);
    int x0 = (int)fx, y0 = (int)fy, x1 = min(x0 + 1, IRR - 1), y1 = min(y0 + 1, IRR - 1);
    float ax = fx - x0, ay = fy - y0;
    uint b = p * IRR * IRR * 3u;
    float3 a00 = float3(g_prevIrr[b + (y0 * IRR + x0) * 3], g_prevIrr[b + (y0 * IRR + x0) * 3 + 1], g_prevIrr[b + (y0 * IRR + x0) * 3 + 2]);
    float3 a10 = float3(g_prevIrr[b + (y0 * IRR + x1) * 3], g_prevIrr[b + (y0 * IRR + x1) * 3 + 1], g_prevIrr[b + (y0 * IRR + x1) * 3 + 2]);
    float3 a01 = float3(g_prevIrr[b + (y1 * IRR + x0) * 3], g_prevIrr[b + (y1 * IRR + x0) * 3 + 1], g_prevIrr[b + (y1 * IRR + x0) * 3 + 2]);
    float3 a11 = float3(g_prevIrr[b + (y1 * IRR + x1) * 3], g_prevIrr[b + (y1 * IRR + x1) * 3 + 1], g_prevIrr[b + (y1 * IRR + x1) * 3 + 2]);
    return a00 * ((1 - ax) * (1 - ay)) + a10 * (ax * (1 - ay)) + a01 * ((1 - ax) * ay) + a11 * (ax * ay);
}

void DepAt(uint p, float3 d, out float mu, out float mu2)
{
    float2 uv = OctEnc(d);
    int x = min((int)(uv.x * DEP), DEP - 1), y = min((int)(uv.y * DEP), DEP - 1);
    uint i = (p * DEP * DEP + (uint)(y * DEP + x)) * 2u;
    mu = g_prevDep[i];
    mu2 = g_prevDep[i + 1];
}

// ref_trace.cpp ProbeField::sample: DDGI's blend of the 8 probes round the point, last pass's field
float3 SampleField(float3 pnt, float3 n, float3 toEye, out float wsum)
{
    const float sp = g_org.w;
    float3 pb = pnt + (n * 0.2 + toEye * 0.8) * (g_sunCol.w * sp);
    float3 g = (pb - g_org.xyz) / sp;
    int3 b0 = int3(floor(g));
    float3 a = g - float3(b0);
    float3 sum = 0.0;
    float ws = 0.0;
    [loop]
    for (int c = 0; c < 8; ++c)
    {
        int3 o = int3(c & 1, (c >> 1) & 1, (c >> 2) & 1);
        int3 x = b0 + o;
        if (any(x < 0) || x.x >= (int)g_dims.x || x.y >= (int)g_dims.y || x.z >= (int)g_dims.z)
            continue;
        uint p = (uint)((x.z * (int)g_dims.y + x.y) * (int)g_dims.x + x.x);
        if (g_prevOn[p] < 0.5)
            continue;
        float3 q = g_probes[p].xyz;
        float3 toP = q - pb;
        float dist = length(toP);
        float3 dir = dist > 1e-5 ? toP / dist : n;
        float tri = (o.x ? a.x : 1 - a.x) * (o.y ? a.y : 1 - a.y) * (o.z ? a.z : 1 - a.z);
        float wb = (dot(dir, n) + 1.0) * 0.5;
        float w = wb * wb + 0.2;
        float mu, mu2;
        DepAt(p, -dir, mu, mu2);
        if (dist > mu)
        {
            float var = abs(mu2 - mu * mu), dd = dist - mu;
            float ch = var / (var + dd * dd);
            w *= max(0.05, ch * ch * ch);
        }
        const float crush = 0.2;
        if (w < crush)
            w *= w * w / (crush * crush);
        w *= tri;
        sum += IrrAt(p, n) * w;
        ws += w;
    }
    wsum = ws;
    return ws > 1e-6 ? sum / ws : 0.0;
}

float3 RayDir(uint p, uint r)
{
#ifdef PROBE_FAST
    const uint b4 = ((uint)g_run.y * g_dims.w + p) * 3u;
    const float4 r0 = g_rot4[b4], r1 = g_rot4[b4 + 1], r2 = g_rot4[b4 + 2];
    const float3 f4 = g_fib[r].xyz;
    return normalize(r0.xyz * f4.x + float3(r0.w, r1.x, r1.y) * f4.y + float3(r1.z, r1.w, r2.x) * f4.z);
#endif
    uint b = ((uint)g_run.y * g_dims.w + p) * 9u;
    float3 t1 = float3(g_rot[b], g_rot[b + 1], g_rot[b + 2]);
    float3 a = float3(g_rot[b + 3], g_rot[b + 4], g_rot[b + 5]);
    float3 t2 = float3(g_rot[b + 6], g_rot[b + 7], g_rot[b + 8]);
    float3 f = g_fib[r].xyz;
    return normalize(t1 * f.x + a * f.y + t2 * f.z);
}

#if defined(PROBE_MARCH) || defined(PROBE_SHADE)
// P4-0b split: a lean march writes what each ray hit (one march in the kernel: few registers, many rays at once), then the
// shading pass lights the hits (sun memory, lamps with their own shadow march, the bounce, the short rays' continuation).
// Same results as PROBE_TRACE.
struct HitRec
{
    float t;
    uint flags;   // bits 0-2 level, 3-5 side, 6 back, 7 hit, 8 cut at the short-ray limit
    uint slot;
    uint id;
};
#endif

#ifdef PROBE_MARCH
RWStructuredBuffer<HitRec> g_hitsOut : register(u0);

[numthreads(64, 1, 1)]
void main(uint3 gid : SV_GroupID, uint3 tid : SV_GroupThreadID)
{
    const uint p = g_batch.x + gid.y;
    const uint r = gid.x * 64u + tid.x;
    if (p >= g_dims.w || r >= g_run.x)
        return;
    const float3 q = g_probes[p].xyz;
    const float3 d = RayDir(p, r);
    const uint seed = Hash(p * 1000003u + r) ^ Hash(g_batch.y * 31u + g_run.y);
#ifdef PROBE_SHORT
    const bool cut = g_run.y > 0u && g_misc.w > 0.0;
#else
    const bool cut = false;
#endif
    VHit h;
    const bool hit = VTrace(q, d, cut ? g_misc.w : 1e5, seed, false, h);
    HitRec o;
    o.t = h.t;
    o.flags = hit ? ((uint)h.L | ((uint)h.face << 3) | (h.back ? 64u : 0u) | 128u) : (h.L == -2 ? 256u : 0u);
    o.slot = h.slot;
    o.id = h.id;
    g_hitsOut[(p - g_batch.x) * g_run.x + r] = o;
}
#endif

#ifdef PROBE_SHADE
StructuredBuffer<HitRec> g_hitsIn : register(t14);
RWStructuredBuffer<float4> g_rays : register(u0);

[numthreads(64, 1, 1)]
void main(uint3 gid : SV_GroupID, uint3 tid : SV_GroupThreadID)
{
    const uint p = g_batch.x + gid.y;
    const uint r = gid.x * 64u + tid.x;
    if (p >= g_dims.w || r >= g_run.x)
        return;
    const float3 q = g_probes[p].xyz;
    const float3 d = RayDir(p, r);
    const uint seed = Hash(p * 1000003u + r) ^ Hash(g_batch.y * 31u + g_run.y);
    const HitRec hr = g_hitsIn[(p - g_batch.x) * g_run.x + r];
    VHit h = (VHit)0;
    bool hit = (hr.flags & 128u) != 0u;
    h.t = hr.t;
    h.L = (int)(hr.flags & 7u);
    h.face = (int)((hr.flags >> 3) & 7u);
    h.back = (hr.flags & 64u) != 0u;
    h.slot = hr.slot;
    h.id = hr.id;
    h.p = q + d * hr.t;
    float4 o;
    bool contOk = false;
    float3 cont = 0.0;
#ifdef PROBE_SHORT
    if (!hit && (hr.flags & 256u) != 0u)
    {
        float ws;
        cont = SampleField(q + d * g_misc.w, d, -d, ws);
        contOk = ws > 1e-3;
        if (!contOk)
            hit = VTrace(q, d, 1e5, seed, false, h);   // no probe out there: the full ray after all
    }
#endif
    if (!hit && contOk)
        o = float4(cont / kPi, 20.0);
    else if (!hit)
        o = float4(g_sky.SampleLevel(g_lin, OctEnc(d), 0).rgb / kPi, 20.0);
    else
    {
        uint ab = SideAlb(h.slot, h.face);
        float3 alb = float3(ab & 255u, (ab >> 8) & 255u, (ab >> 16) & 255u) / 255.0;
        float3 n = SideN(h.slot, h.face);
        if (dot(n, d) > 0.0)
            n = -n;
        const float cell = LvCell(h.L);
        const float3 ph = h.p - d * (0.01 * cell);
#ifdef PROBE_NO_DIRECT
        float3 E = 1.0;   // the cost check: no light at the hit at all
#else
        float3 E = Direct(ph, n, seed, h);
#endif
        float wsUnused;
#ifndef PROBE_NO_BOUNCE
        if (g_run.y > 0u)
            E += SampleField(ph, n, -d, wsUnused);
#endif
        const float T = min(h.t + g_misc.x * cell, 20.0);
        o = float4(alb * E / kPi, h.back ? -(T + 1.0) : T);
    }
    g_rays[(p - g_batch.x) * g_run.x + r] = o;
}
#endif

#ifdef PROBE_TRACE
RWStructuredBuffer<float4> g_rays : register(u0);   // (probe - first) x rays: radiance rgb, w = distance (-(d + 1): a back)

[numthreads(64, 1, 1)]
void main(uint3 gid : SV_GroupID, uint3 tid : SV_GroupThreadID)
{
    const uint p = g_batch.x + gid.y;
    const uint r = gid.x * 64u + tid.x;
    if (p >= g_dims.w || r >= g_run.x)
        return;
    const float3 q = g_probes[p].xyz;
    const float3 d = RayDir(p, r);
    const uint seed = Hash(p * 1000003u + r) ^ Hash(g_batch.y * 31u + g_run.y);
    VHit h;
    float4 o;
#ifdef PROBE_SHORT
    // P4-0b short rays: from the second pass on, a ray stops after g_misc.w metres; what lies beyond comes from the field's
    // own light there (the hemisphere facing on along the ray), as the next cascade would give it in game; where no probe
    // reaches that point the ray is traced on to the end
    const bool cut = g_run.y > 0u && g_misc.w > 0.0;
    bool hit = VTrace(q, d, cut ? g_misc.w : 1e5, seed, false, h);
    float3 cont = 0.0;
    bool contOk = false;
    if (!hit && cut && h.L == -2)
    {
        float ws;
        cont = SampleField(q + d * g_misc.w, d, -d, ws);
        contOk = ws > 1e-3;
        if (!contOk)
            hit = VTrace(q, d, 1e5, seed, false, h);
    }
    if (!hit && contOk)
    {
        o = float4(cont / kPi, 20.0);
    }
    else if (!hit)
#else
    if (!VTrace(q, d, 1e5, seed, false, h))
#endif
    {
        o = float4(g_sky.SampleLevel(g_lin, OctEnc(d), 0).rgb / kPi, 20.0);
    }
    else
    {
        uint ab = SideAlb(h.slot, h.face);
        float3 alb = float3(ab & 255u, (ab >> 8) & 255u, (ab >> 16) & 255u) / 255.0;
        float3 n = SideN(h.slot, h.face);
        if (dot(n, d) > 0.0)
            n = -n;   // lit on the ray's side
        const float cell = LvCell(h.L);
        const float3 ph = h.p - d * (0.01 * cell);
#ifdef PROBE_NO_DIRECT
        float3 E = 0.0;   // the cost check: the march alone
#else
        float3 E = Direct(ph, n, seed, h);
        float wsUnused;
#ifndef PROBE_NO_BOUNCE
        if (g_run.y > 0u)
            E += SampleField(ph, n, -d, wsUnused);
#endif
#endif
        const float T = min(h.t + g_misc.x * cell, 20.0);
        o = float4(alb * E / kPi, h.back ? -(T + 1.0) : T);
    }
    g_rays[(p - g_batch.x) * g_run.x + r] = o;
}
#endif

#if defined(PROBE_INTEGRATE) && !defined(PROBE_INTEGRATE_NAIVE)
// P4-0b: the rays go through group-shared memory in chunks of 256 (radiance, distance, direction built once per ray), each
// thread accumulating its own texels (1 irradiance + 4 distance texels): the same sums as the first version, in the same order
StructuredBuffer<float4> g_raysIn : register(t12);
RWStructuredBuffer<float> g_irr : register(u0);
RWStructuredBuffer<float> g_dep : register(u1);
RWStructuredBuffer<float> g_on : register(u2);
#define CHUNK 256
groupshared float4 gs_L[CHUNK];
groupshared float3 gs_D[CHUNK];
groupshared uint gs_back;

[numthreads(64, 1, 1)]
void main(uint3 gid : SV_GroupID, uint3 tid : SV_GroupThreadID)
{
    const uint p = g_batch.x + gid.x;
    if (p >= g_dims.w)
        return;
    const uint rays = g_run.x;
    if (tid.x == 0)
        gs_back = 0;
    const uint k = tid.x;
    const float3 dk = OctDec(((k % IRR) + 0.5) / IRR, ((k / IRR) + 0.5) / IRR);
    float3 dd[4];
    [unroll]
    for (uint m = 0; m < 4u; ++m)
    {
        const uint kd = tid.x + 64u * m;
        dd[m] = OctDec(((kd % DEP) + 0.5) / DEP, ((kd / DEP) + 0.5) / DEP);
    }
    float3 s = 0.0;
    float ws[4] = { 0.0, 0.0, 0.0, 0.0 }, m1[4] = { 0.0, 0.0, 0.0, 0.0 }, m2[4] = { 0.0, 0.0, 0.0, 0.0 };
    GroupMemoryBarrierWithGroupSync();
    for (uint base = 0; base < rays; base += CHUNK)
    {
        uint mine = 0;
        for (uint i = tid.x; i < CHUNK; i += 64u)
        {
            const uint r = base + i;
            if (r < rays)
            {
                float4 L = g_raysIn[gid.x * rays + r];
                mine += L.w < 0.0 ? 1u : 0u;
                L.w = L.w < 0.0 ? -L.w - 1.0 : L.w;
                gs_L[i] = L;
                gs_D[i] = RayDir(p, r);
            }
        }
        InterlockedAdd(gs_back, mine);
        GroupMemoryBarrierWithGroupSync();
        const uint n = min(CHUNK, rays - base);
        for (uint j = 0; j < n; ++j)
        {
            const float4 L = gs_L[j];
            const float3 D = gs_D[j];
            const float c = dot(dk, D);
            if (c > 0.0)
                s += L.rgb * c;
            [unroll]
            for (uint m2i = 0; m2i < 4u; ++m2i)
            {
                const float c2 = dot(dd[m2i], D);
                if (c2 > 0.0)
                {
                    // c^30 by squaring (c^2, c^4, c^8, c^16): five multiplications instead of a log and an exp
                    const float q2 = c2 * c2, q4 = q2 * q2, q8 = q4 * q4, q16 = q8 * q8;
                    const float w = q16 * q8 * q4 * q2;
                    ws[m2i] += w;
                    m1[m2i] += w * L.w;
                    m2[m2i] += w * L.w * L.w;
                }
            }
        }
        GroupMemoryBarrierWithGroupSync();
    }
    if (gs_back > rays / 4u)
    {
        // inside geometry this pass: off, the field keeps its last values (as the CPU's continue)
        if (tid.x == 0)
            g_on[p] = 0.0;
        return;
    }
    s *= 4.0 * kPi / rays;
    const uint b = (p * IRR * IRR + k) * 3u;
    g_irr[b] = s.x;
    g_irr[b + 1] = s.y;
    g_irr[b + 2] = s.z;
    [unroll]
    for (uint m3 = 0; m3 < 4u; ++m3)
    {
        const uint bd = (p * DEP * DEP + tid.x + 64u * m3) * 2u;
        g_dep[bd] = ws[m3] > 0.0 ? m1[m3] / ws[m3] : 20.0;
        g_dep[bd + 1] = ws[m3] > 0.0 ? m2[m3] / ws[m3] : 400.0;
    }
}
#endif

#if defined(PROBE_INTEGRATE) && defined(PROBE_INTEGRATE_NAIVE)
// the first version (P4-0): every texel thread reads every ray from memory and rebuilds its direction
StructuredBuffer<float4> g_raysIn : register(t12);
RWStructuredBuffer<float> g_irr : register(u0);
RWStructuredBuffer<float> g_dep : register(u1);
RWStructuredBuffer<float> g_on : register(u2);
groupshared uint gs_back;

[numthreads(64, 1, 1)]
void main(uint3 gid : SV_GroupID, uint3 tid : SV_GroupThreadID)
{
    const uint p = g_batch.x + gid.x;
    if (p >= g_dims.w)
        return;
    const uint rays = g_run.x;
    if (tid.x == 0)
        gs_back = 0;
    GroupMemoryBarrierWithGroupSync();
    uint mine = 0;
    for (uint r = tid.x; r < rays; r += 64u)
        mine += g_raysIn[gid.x * rays + r].w < 0.0 ? 1u : 0u;
    InterlockedAdd(gs_back, mine);
    GroupMemoryBarrierWithGroupSync();
    if (gs_back > rays / 4u)
    {
        // inside geometry this pass: off, the field keeps its last values (as the CPU's continue)
        if (tid.x == 0)
            g_on[p] = 0.0;
        return;
    }
    {
        const uint k = tid.x;   // one irradiance texel per thread
        const float3 dk = OctDec(((k % IRR) + 0.5) / IRR, ((k / IRR) + 0.5) / IRR);
        float3 s = 0.0;
        for (uint r = 0; r < rays; ++r)
        {
            float c = dot(dk, RayDir(p, r));
            if (c > 0.0)
                s += g_raysIn[gid.x * rays + r].rgb * c;
        }
        s *= 4.0 * kPi / rays;
        uint b = (p * IRR * IRR + k) * 3u;
        g_irr[b] = s.x;
        g_irr[b + 1] = s.y;
        g_irr[b + 2] = s.z;
    }
    [loop]
    for (uint m = 0; m < 4u; ++m)
    {
        const uint k = tid.x + 64u * m;   // four distance texels per thread
        const float3 dk = OctDec(((k % DEP) + 0.5) / DEP, ((k / DEP) + 0.5) / DEP);
        float ws = 0.0, m1 = 0.0, m2 = 0.0;
        for (uint r = 0; r < rays; ++r)
        {
            float c = dot(dk, RayDir(p, r));
            if (c <= 0.0)
                continue;
            float T = g_raysIn[gid.x * rays + r].w;
            T = T < 0.0 ? -T - 1.0 : T;
            float w = pow(c, 30.0);
            ws += w;
            m1 += w * T;
            m2 += w * T * T;
        }
        uint b = (p * DEP * DEP + k) * 2u;
        g_dep[b] = ws > 0.0 ? m1 / ws : 20.0;
        g_dep[b + 1] = ws > 0.0 ? m2 / ws : 400.0;
    }
}
#endif
