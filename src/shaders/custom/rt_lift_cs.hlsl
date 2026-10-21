// Ray origins above Fox's flat ground where 3D ground relief carved the visible ground below it (2026-10-20, ADR-0042 RT
// stage x ADR-0054). The ray pass traces Fox's own triangles (the stream-out of its draws: the terrain flat at its own
// triangle scale), but with [ground] relief = 1 (3D GEOMETRY) the visible ground is reshaped up to relief_max around that.
// A ray from a pixel carved below started under the flat copy, hit it from below at once and saw no sky: dark blotches
// in the shape of the relief's dips (human 2026-10-20: "weird shadows" with 3D GEOMETRY, fine with PARALLAX).
//
// Runs before every ray pass of the frame (rt_vis_cs and the RTGI v2 passes read g_pos / g_nrm after it), only while the
// relief is live as geometry (mgsvcs_rt_lift.h): one short ray up the SHADING normal (Fox's normal map on the flat patch
// frame: the relief does not tilt it; the geometric normal comes from the bumpy depth and leans up to ~60 deg on a dip's
// wall) from each pixel within the relief's reach; when it crosses a static one-sided triangle lying across it (the
// ground, not a wall beside it) within g_len, the pixel's ray origin moves to just above that triangle and its geometric
// normal becomes the triangle's (facing the pixel's side): from there the rays see what the flat ground sees. Pixels on
// bumps (above the flat copy) and on flat ground find nothing and keep their point. The D3D11 copies (the resolve's
// position match) keep the true point.
//
// t0 TLAS, t1 this frame's triangles, t2 the persistent world's (TLAS instance 1); u0 the positions (world - E, w =
// distance, 0 = sky; the extra row past g_h is not touched), u1 the normals (octahedral shading xy, geometric zw).

RaytracingAccelerationStructure g_scene : register(t0);
StructuredBuffer<float4> g_vb : register(t1);    // xyz world - E, w flag: 1 one-sided static, 1.25 Fox's terrain, 2 two-sided (leaves), 3 skinned
StructuredBuffer<float4> g_tab : register(t2);
RWStructuredBuffer<float4> g_pos : register(u0);
RWStructuredBuffer<float4> g_nrm : register(u1);

cbuffer Params : register(b0)
{
    uint g_pitch;
    uint g_w;
    uint g_h;
    float g_len;    // longest lift (m): the relief's deepest carve below Fox's ground, plus a margin
    float g_far;    // the relief's reach from the camera (m): no lift beyond
    uint g_pad0;
    uint g_pad1;
    uint g_pad2;
};

float3 OctDecode(float2 e)
{
    float3 n = float3(e, 1.0 - abs(e.x) - abs(e.y));
    if (n.z < 0.0)
    {
        n.xy = (1.0 - abs(n.yx)) * float2(n.x >= 0.0 ? 1.0 : -1.0, n.y >= 0.0 ? 1.0 : -1.0);
    }
    return normalize(n);
}

float2 OctEncode(float3 n)
{
    n /= abs(n.x) + abs(n.y) + abs(n.z);
    float2 e = n.xy;
    if (n.z < 0.0)
    {
        e = (1.0 - abs(n.yx)) * float2(n.x >= 0.0 ? 1.0 : -1.0, n.y >= 0.0 ? 1.0 : -1.0);
    }
    return e;
}

// The lid over P along d within g_len: a static one-sided triangle lying across d. Returns its distance (-1 = none) and
// its normal facing back along d.
float Lid(float3 P, float3 d, float dist, out float3 nLid)
{
    nLid = -d;
    RayDesc ray;
    ray.Origin = P;
    ray.Direction = d;
    ray.TMin = 0.004 + 0.0005 * dist;   // the pixel's own triangle (depth precision) is not a lid
    ray.TMax = g_len;
    RayQuery<RAY_FLAG_FORCE_OPAQUE> q;
    q.TraceRayInline(g_scene, RAY_FLAG_NONE, 0xFF, ray);
    q.Proceed();
    if (q.CommittedStatus() == COMMITTED_NOTHING)
    {
        return -1.0;
    }
    uint inst = q.CommittedInstanceIndex();
    uint prim = q.CommittedPrimitiveIndex();
    float4 a = inst == 0u ? g_vb[prim * 3u] : g_tab[prim * 3u];
    float3 b = inst == 0u ? g_vb[prim * 3u + 1u].xyz : g_tab[prim * 3u + 1u].xyz;
    float3 c = inst == 0u ? g_vb[prim * 3u + 2u].xyz : g_tab[prim * 3u + 2u].xyz;
    if (abs(a.w - 1.25) > 0.1)
    {
        return -1.0;   // only Fox's terrain (flag 1.25): a sandbag, a crate lid or a rock over the pixel is not the flat copy of
                       // the relief's ground (2026-10-20: lifting under those lost 10-12 % of the light placed in two night snapshots)
    }
    float3 nt = cross(b - a.xyz, c - a.xyz);
    float l = length(nt);
    if (l < 1e-12)
    {
        return -1.0;
    }
    nt /= l;
    if (abs(dot(nt, d)) < 0.5)
    {
        return -1.0;   // a wall or a rock face beside the pixel, not a surface over it
    }
    nLid = dot(nt, d) > 0.0 ? nt : -nt;   // the lid's top side (the side d leaves through)
    return q.CommittedRayT();
}

[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
    if (id.x >= g_w || id.y >= g_h)
    {
        return;
    }
    uint i = id.y * g_pitch + id.x;
    float4 P = g_pos[i];
    if (P.w <= 0.0 || P.w > g_far)
    {
        return;
    }
    float4 nn = g_nrm[i];
    float3 n = OctDecode(nn.xy);
    float3 nTop;
    float t = Lid(P.xyz, n, P.w, nTop);
    if (t < 0.0)
    {
        float3 gn = OctDecode(nn.zw);   // a shading normal bent hard by Fox's normal map: try the surface's own
        t = Lid(P.xyz, gn, P.w, nTop);
        n = gn;
    }
    if (t < 0.0)
    {
        return;
    }
    g_pos[i] = float4(P.xyz + n * t + nTop * 0.005, P.w);
    g_nrm[i] = float4(nn.xy, OctEncode(nTop));
}
