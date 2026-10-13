// Stage 1 prototype (ADR-0042): hardware ray-traced sky light per pixel, inline ray queries (DXR 1.1), against the
// triangles of a plugin snapshot. Same quantity as the offline reference's "sky" term (tests/ref/ref_trace.cpp, bounce 0):
// cosine-weighted rays around the shading normal (mirrored above the geometric normal), each escaped ray adds pi x sky
// radiance (Fox's sky map as order-2 SH, from tools/ref_prepare.py).
// Compiled with dxc (cs_6_5) by tests/rt/run_rt.bat.

RaytracingAccelerationStructure g_scene : register(t0);
StructuredBuffer<float3> g_pos : register(t1);    // pixel position, relative to the eye
StructuredBuffer<float3> g_nrm : register(t2);    // shading normal (Fox's G-buffer)
StructuredBuffer<float3> g_gnrm : register(t3);   // geometric normal (from depth)
RWStructuredBuffer<float4> g_out : register(u0);  // rgb = sky light, a = sky visibility

cbuffer Params : register(b0)
{
    uint g_w;
    uint g_h;
    uint g_rays;
    uint g_seed;
    float4 g_sh[9];   // sky radiance SH (rgb in xyz)
};

static const float kPi = 3.14159265;

uint Hash(uint x)
{
    x ^= x >> 16;
    x *= 0x7feb352d;
    x ^= x >> 15;
    x *= 0x846ca68b;
    x ^= x >> 16;
    return x;
}

float Rand(inout uint s)
{
    s = Hash(s);
    return (s >> 8) * (1.0 / 16777216.0);
}

float3 SkyPiL(float3 d)
{
    float b[9] = { 0.282095, 0.488603 * d.y, 0.488603 * d.z, 0.488603 * d.x, 1.092548 * d.x * d.y, 1.092548 * d.y * d.z,
        0.315392 * (3.0 * d.z * d.z - 1.0), 1.092548 * d.x * d.z, 0.546274 * (d.x * d.x - d.y * d.y) };
    float3 L = 0.0;
    [unroll]
    for (int i = 0; i < 9; ++i)
    {
        L += g_sh[i].xyz * b[i];
    }
    return max(L, 0.0) * kPi;
}

[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
    if (id.x >= g_w || id.y >= g_h)
    {
        return;
    }
    uint i = id.y * g_w + id.x;
    float3 n = g_nrm[i];
    if (dot(n, n) < 0.5)
    {
        g_out[i] = float4(0.0, 0.0, 0.0, 0.0);
        return;
    }
    n = normalize(n);
    float3 gn = normalize(g_gnrm[i]);
    float3 p = g_pos[i];
    float dist = length(p);
    float3 o = p + gn * (0.005 + 0.001 * dist);
    float tmin = 0.02 + 0.002 * dist;
    float3 up = abs(n.y) < 0.95 ? float3(0, 1, 0) : float3(1, 0, 0);
    float3 t = normalize(cross(up, n));
    float3 b = cross(n, t);
    uint s = i * 9781u + g_seed * 6271u + 1u;
    float3 sky = 0.0;
    float vis = 0.0;
    for (uint r = 0; r < g_rays; ++r)
    {
        float u1 = Rand(s), u2 = Rand(s);
        float rr = sqrt(u1), ph = 2.0 * kPi * u2;
        float3 d = normalize(t * (rr * cos(ph)) + b * (rr * sin(ph)) + n * sqrt(max(0.0, 1.0 - u1)));
        if (dot(d, gn) <= 0.0)
        {
            d = normalize(d - gn * (2.0 * dot(d, gn)));
        }
        RayDesc ray;
        ray.Origin = o;
        ray.Direction = d;
        ray.TMin = tmin;
        ray.TMax = 1e5;
        RayQuery<RAY_FLAG_ACCEPT_FIRST_HIT_AND_END_SEARCH | RAY_FLAG_FORCE_OPAQUE> q;
        q.TraceRayInline(g_scene, RAY_FLAG_NONE, 0xFF, ray);
        q.Proceed();
        if (q.CommittedStatus() == COMMITTED_NOTHING)
        {
            sky += SkyPiL(d);
            vis += 1.0;
        }
    }
    g_out[i] = float4(sky / g_rays, vis / g_rays);
}
