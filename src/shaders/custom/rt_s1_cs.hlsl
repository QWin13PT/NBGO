// ADR-0056 S1: the cached far sun map (analysis/adr0056_s1.md). One thread per texel of a sun-space level: a ray from high above
// down along the light through the texel's centre line finds the first caster (the far sun rays' rules: bone-weighted draws
// cast, leaf cards by where they are, the terrain skipped: ADR-0056 T1 owns it) and stores its height along the light. Texels are
// fixed lines through the world (the grid is snapped in sun space and stored toroidally), so the answer does not depend on the
// view. Refresh mode keeps a caster for one more refresh after the scene lost it (a culled tree does not blink its shadow away).
// D3D12, dxc cs_6_5 (tools/build_plugin.bat). Root signature (mgsvcs_rt_s1.h): t0 TLAS, t1 this frame's triangles, t2 the
// persistent world's, u0 the map buffer (4 slots of n x n uint), b0 constants.

RaytracingAccelerationStructure g_scene : register(t0);
StructuredBuffer<float4> g_vb : register(t1);    // triangle vertices (xyz world - E, w = flag)
StructuredBuffer<float4> g_tab : register(t2);   // persistent ray world vertices (TLAS instance 1)
RWStructuredBuffer<uint> g_s1 : register(u0);    // per texel: bits 0-29 the caster's height code (0 = none), 30-31 refreshes missed

cbuffer S1Params : register(b0)
{
    float3 g_X;       // sun-space axes (world): X, Y across the light, L toward it
    float g_cell;     // texel size (m)
    float3 g_Y;
    float g_dref;     // height along the light of code 0x20000000 (m, world)
    float3 g_L;
    float g_top;      // the rays start this far above g_dref along the light (and run twice as far)
    float3 g_E;       // origin of the ray space (world = ray space + E)
    float g_leaf;     // leaf cards block this share (by where they are)
    int g_i0;         // this job's first texel (world texel index along X)
    int g_j0;         // ... along Y
    uint g_w;         // texels along X
    uint g_rows;      // rows processed
    uint g_stride;    // row j = g_j0 + g_phase + y * g_stride
    uint g_phase;
    uint g_mode;      // 0 fresh, 1 refresh (sticky)
    uint g_slotBase;  // the slot's first texel in the buffer
    uint g_n;         // texels per side
    uint g_flags;     // bit 0: bone-weighted draws cast; bit 1: terrain skipped
};

uint HashU(uint x)
{
    x ^= x >> 16;
    x *= 0x7feb352d;
    x ^= x >> 15;
    x *= 0x846ca68b;
    x ^= x >> 16;
    return x;
}

// ---- the far sun rays' caster rules (rt_vis_cs.hlsl Flag / CardBlocksFixed / CasterL with SunCasterFixed) ----
float Flag(uint inst, uint prim)
{
    return inst == 0 ? g_vb[prim * 3].w : g_tab[prim * 3].w;
}

bool CardBlocksFixed(uint inst, uint prim, float3x4 otw, float leaf)
{
    float3 a = inst == 0u ? g_vb[prim * 3u].xyz : g_tab[prim * 3u].xyz;
    float3 b = inst == 0u ? g_vb[prim * 3u + 1u].xyz : g_tab[prim * 3u + 1u].xyz;
    float3 c = inst == 0u ? g_vb[prim * 3u + 2u].xyz : g_tab[prim * 3u + 2u].xyz;
    float3 wp = mul(otw, float4((a + b + c) * (1.0 / 3.0), 1.0)) + g_E;
    int3 cc = (int3)floor(wp * 4.0);
    uint k = HashU((uint)cc.x * 73856093u ^ HashU((uint)cc.y * 19349663u ^ HashU((uint)cc.z * 83492791u)));
    return (k >> 8) * (1.0 / 16777216.0) < leaf;
}

bool S1Caster(uint inst, uint prim, float3x4 otw)
{
    float w = Flag(inst, prim);
    if (w < 1.5)
    {
        if ((g_flags & 2u) != 0u && abs(w - 1.25) < 0.1)
        {
            return false;   // Fox's terrain: its shadow is ADR-0056 T1's
        }
        return w > 0.5;
    }
    if (w < 2.5)
    {
        return CardBlocksFixed(inst, prim, otw, g_leaf);
    }
    if ((g_flags & 1u) == 0u)
    {
        return false;
    }
    return w < 3.25 ? true : CardBlocksFixed(inst, prim, otw, g_leaf);
}

int PosMod(int a, int n)
{
    int r = a % n;
    return r < 0 ? r + n : r;
}

[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
    if (id.x >= g_w || id.y >= g_rows)
    {
        return;
    }
    const int iu = g_i0 + (int)id.x;
    const int iv = g_j0 + (int)(g_phase + id.y * g_stride);
    const float u = (iu + 0.5) * g_cell;
    const float v = (iv + 0.5) * g_cell;
    RayDesc ray;
    ray.Origin = g_X * u + g_Y * v + g_L * (g_dref + g_top) - g_E;
    ray.Direction = -g_L;
    ray.TMin = 0.0;
    ray.TMax = 2.0 * g_top;
    RayQuery<RAY_FLAG_FORCE_NON_OPAQUE> q;
    q.TraceRayInline(g_scene, RAY_FLAG_NONE, 0xFF, ray);
    while (q.Proceed())
    {
        if (q.CandidateType() == CANDIDATE_NON_OPAQUE_TRIANGLE &&
            S1Caster(q.CandidateInstanceIndex(), q.CandidatePrimitiveIndex(), q.CandidateObjectToWorld3x4()))
        {
            q.CommitNonOpaqueTriangleHit();   // the nearest caster from above wins (later candidates must be nearer)
        }
    }
    uint code = 0u;
    if (q.CommittedStatus() == COMMITTED_TRIANGLE_HIT)
    {
        const float rel = (g_top - q.CommittedRayT()) * 64.0;   // the caster's height above g_dref, 1/64 m
        code = (uint)clamp((int)round(rel) + 0x20000000, 1, 0x3fffffff);
    }
    const uint idx = g_slotBase + (uint)PosMod(iv, (int)g_n) * g_n + (uint)PosMod(iu, (int)g_n);
    if (g_mode == 1u && code == 0u)
    {
        // nothing found this time: keep the caster one more refresh (bits 30-31 count the misses)
        const uint old = g_s1[idx];
        const uint oldCode = old & 0x3fffffffu;
        const uint miss = old >> 30;
        if (oldCode != 0u && miss == 0u)
        {
            code = oldCode | (1u << 30);
        }
    }
    g_s1[idx] = code;
}
