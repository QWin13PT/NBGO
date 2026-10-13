// Hardware ray tracing (ADR-0042 step 1c): the persistent ray world. A GPU hash table of static triangles around the camera, so
// rays also meet geometry the camera does not see this frame (a building behind you shadows the ground in front of you).
//   mode 0 clear   : every slot empty (vertices NaN = inactive triangles for the BLAS).
//   mode 1 insert  : every static triangle drawn this frame (stream-out, flag w = 1 one-sided / 2 two-sided; 3 = skinned, never
//                    kept) goes in under a key of its vertices quantised to 1 cm (world - E0, E0 fixed until the camera has moved
//                    1.5 km); an existing entry is only refreshed (last seen = this pass).
//   mode 2 carve   : an entry not refreshed this pass is deleted when the place it occupies is in view and the camera sees that
//                    place or past it (something else is drawn there: the object moved, broke, changed detail level), when it is
//                    farther than the radius, or older than the age limit. Entries behind the camera or behind other surfaces stay.
// Deleting by emptying the slot (no tombstones) can hide an entry further along its probe chain: it is then inserted again as
// a duplicate and its stale twin is carved like any stale entry.
// Compiled with dxc (cs_6_5) into mgsvcs_shaders/rt_world_cs.cso. Root signature (mgsvcs_rt.h): t0 this frame's vertices, t1 this
// frame's positions (with the camera row), u0 table vertices (3 x float4 per slot: world - E0, w = flag), u1 table meta (key A,
// key B, last seen, 0), b0 constants.

StructuredBuffer<float4> g_vb : register(t0);
StructuredBuffer<float4> g_pos : register(t1);
RWStructuredBuffer<float4> g_tabV : register(u0);
RWStructuredBuffer<uint4> g_tabM : register(u1);

cbuffer Params : register(b0)
{
    uint g_mode;
    uint g_count;      // mode 1: triangles this frame; modes 0 / 2: table slots
    uint g_pass;       // pass number (last seen)
    uint g_cap;        // table slots
    float3 g_dE;       // E_pass - E0 (this pass's positions + g_dE = world - E0)
    float g_radius;    // keep entries within this distance of the camera (m)
    uint g_maxAge;     // passes an unseen entry is kept
    uint g_pitch;
    uint g_w;
    uint g_h;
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

static const float kNaN = asfloat(0x7fc00000);

void Empty(uint s)
{
    g_tabM[s] = uint4(0, 0, 0, 0);
    g_tabV[s * 3] = float4(kNaN, kNaN, kNaN, 0.0);
    g_tabV[s * 3 + 1] = float4(kNaN, kNaN, kNaN, 0.0);
    g_tabV[s * 3 + 2] = float4(kNaN, kNaN, kNaN, 0.0);
}

[numthreads(256, 1, 1)]
void main(uint3 tid : SV_DispatchThreadID)
{
    uint i = tid.x + tid.y * 65535u * 256u;
    if (i >= g_count)
    {
        return;
    }
    if (g_mode == 0)
    {
        Empty(i);
        return;
    }
    if (g_mode == 1)
    {
        float4 a = g_vb[i * 3];
        float4 b = g_vb[i * 3 + 1];
        float4 c = g_vb[i * 3 + 2];
        if (a.w < 0.5 || a.w > 2.5 || any(!(abs(a.xyz) < 1e6)) || any(!(abs(b.xyz) < 1e6)) || any(!(abs(c.xyz) < 1e6)))
        {
            return;   // skinned (never kept) or broken
        }
        float3 wa = a.xyz + g_dE, wb = b.xyz + g_dE, wc = c.xyz + g_dE;
        int3 qa = int3(round(wa * 100.0)), qb = int3(round(wb * 100.0)), qc = int3(round(wc * 100.0));
        uint kA = HashU(asuint(qa.x) ^ HashU(asuint(qa.y) ^ HashU(asuint(qa.z) ^ HashU(asuint(qb.x) ^ HashU(asuint(qb.y) ^
            HashU(asuint(qb.z) ^ HashU(asuint(qc.x) ^ HashU(asuint(qc.y) ^ HashU(asuint(qc.z))))))))));
        uint kB = HashU(kA ^ 0x9e3779b9u ^ asuint(qc.x * 73856093 + qb.y * 19349663 + qa.z * 83492791));
        kA = kA < 2u ? kA + 2u : kA;
        uint h = kA % g_cap;
        [loop]
        for (int p = 0; p < 32; ++p)
        {
            uint s = (h + (uint)p) % g_cap;
            uint4 m = g_tabM[s];
            if (m.x == kA && m.y == kB)
            {
                g_tabM[s].z = g_pass;   // already known: refresh
                return;
            }
            if (m.x == 0u)
            {
                uint orig;
                InterlockedCompareExchange(g_tabM[s].x, 0u, kA, orig);
                if (orig == 0u)
                {
                    g_tabM[s] = uint4(kA, kB, g_pass, 0u);
                    g_tabV[s * 3] = float4(wa, a.w);
                    g_tabV[s * 3 + 1] = float4(wb, b.w);
                    g_tabV[s * 3 + 2] = float4(wc, c.w);
                    return;
                }
                if (orig == kA)
                {
                    return;   // the same triangle twice in one frame: the other thread stores it
                }
            }
        }
        return;   // probe chain full: dropped this frame (it is still in this frame's own BLAS)
    }
    // mode 2: carve / age
    uint4 m = g_tabM[i];
    if (m.x == 0u || m.z == g_pass)
    {
        return;
    }
    uint er = g_h * g_pitch;
    float3 rows0 = g_pos[er + 1].xyz, rows1 = g_pos[er + 2].xyz, rows2 = g_pos[er + 3].xyz;
    float4 proj = g_pos[er + 4];
    float4 c28fs = g_pos[er + 5];
    float4 camE = g_pos[er + 6];
    float3 cen = (g_tabV[i * 3].xyz + g_tabV[i * 3 + 1].xyz + g_tabV[i * 3 + 2].xyz) / 3.0 - g_dE;   // world - E_pass
    float3 d = cen - camE.xyz;
    float dist = length(d);
    if (dist > g_radius || g_pass - m.z > g_maxAge)
    {
        Empty(i);
        return;
    }
    if (camE.w < 0.5)
    {
        return;
    }
    float3 v = d.x * rows0 + d.y * rows1 + d.z * rows2;
    if (v.z <= 0.05)
    {
        return;   // behind the camera
    }
    float2 clip = v.xy / (proj.xy * v.z) + c28fs.xy;
    if (any(abs(clip) >= 0.98))
    {
        return;   // outside the view
    }
    float2 pxf = float2((clip.x * 0.5 + 0.5) * c28fs.z, (0.5 - clip.y * 0.5) * c28fs.w);
    int2 q = clamp(int2((pxf - 1.0) * 0.5), int2(0, 0), int2(g_w, g_h) - 1);
    float4 P = g_pos[q.y * g_pitch + q.x];
    float tol = 0.1 + 0.01 * dist;
    if (P.w <= 0.0 || P.w > dist - tol)
    {
        Empty(i);   // the camera sees this place (sky, the surface there, or past it) and this triangle was not drawn: gone
    }
}
