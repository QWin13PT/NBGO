// ADR-0066 S0 (offline): screen-space GI v2 candidates, run by tests/emu/ssgi_v2_emu.cpp on a plugin snapshot's inputs and
// scored against the path tracer by tools/ssgi_v2_s0.py. Half resolution, one thread per pixel. Both variants give the same
// two numbers, physically normalised, so the one mix rule applies to either:
//   a   T = the cosine-weighted share of the pixel's hemisphere the screen found OPEN (nothing hit within the reach, or the ray
//         left the screen): the game's ambient stays for that share
//   rgb B = the cosine-weighted light arriving from what was hit (Fox units: the cosine mean, as the light buffer holds it)
//   ambient = Fox's ambient x T + B
// SSGI_MODE 0  visibility bitmask (the 2023 method our SSILVB ports, SSRT3 sampling), sectors weighted by cos x |sin| (the
//              hemisphere's cosine measure in slice coordinates, as GTAO's integral), each newly occluded sector carrying the
//              radiance of the sample that occluded it; no emitter-cosine factor (Lambertian radiance is the same every way)
// SSGI_MODE 1  rays (the RTGI family): cosine-distributed directions, marched in view space over the depth buffer with a
//              thickness test; first hit = its radiance, a ray that leaves the screen or the reach is open
// Light at a hit: albedo x (the hit pixel's diffuse light - our ambient there + the new ambient there from the last pass:
// Fox x T + B), i.e. more bounces each pass. Backfaces (a hit surface facing away from the pixel): black (mode p1.z 0) or its
// visible side's light (1).
// t0 depth (full, reversed-Z), t1 Fox G-buffer normal, t2 diffuse light at the combine, t3 albedo, t4 Fox's ambient (UPSAMPLE),
// t5 last pass (half: rgb B, a T), t6 the ambient in the diffuse buffer (AMB_OURS); b2 cPSScene, b12 below, b13 sizes; u0 out.

cbuffer cPSScene : register(b2)
{
    float4 g_scene[30];
};
cbuffer cS0 : register(b12)
{
    float4 g_p0;   // x reach (m), y steps per direction, z directions (slices / rays), w thickness (m)
    float4 g_p1;   // x thickness per m of depth, y multi-bounce (1 = on), z backface mode, w seed
    float4 g_p2;   // x step exponent (mode 0), y ray start (m), z pass index (> 0: t5 holds the last pass)
};
cbuffer cSizes : register(b13)
{
    float4 g_size;   // x,y half-res size, z,w full-res size
};

Texture2D<float> g_depth : register(t0);
Texture2D g_normal : register(t1);
Texture2D g_diffuse : register(t2);
Texture2D g_albedo : register(t3);
Texture2D g_foxAmb : register(t4);
Texture2D g_prev : register(t5);
Texture2D g_ambOurs : register(t6);
RWTexture2D<float4> g_out : register(u0);

static const float PI = 3.14159265;
static const float HALF_PI = 1.57079633;
#define SECTORS 32

float view_z(float d)
{
    return g_scene[21].z / (d - g_scene[21].w);
}

int2 full_px(float2 uv)
{
    return clamp(int2(uv * g_size.zw), int2(0, 0), int2(g_size.zw) - 1);
}

float2 inv_scale()
{
    return float2(1.0 / abs(g_scene[4].x), 1.0 / abs(g_scene[5].y));
}

// SSRT3 view space (x with uv.x, y with uv.y, z forward), as ssilvb_cs.hlsl
float3 pos_vs(float2 uv)
{
    float z = view_z(g_depth.Load(int3(full_px(uv), 0)));
    return float3((uv * 2.0 - 1.0) * inv_scale() * z, z);
}

float2 uv_of(float3 p)
{
    return (p.xy / (inv_scale() * p.z)) * 0.5 + 0.5;
}

float3 fox_normal_gi(int2 px)
{
    float3 enc = g_normal.Load(int3(px, 0)).xyz;
    float2 xy = enc.xy * 2.0 - 1.0;
    float z = enc.z * enc.z * 2.0 - 1.0;
    float k = 1.0 - z * z;
    xy *= k * rsqrt(max(dot(xy, xy) * k, 1e-12));
    return normalize(float3(-xy, z));
}

// light leaving the surface at uv toward the pixel (dir: pixel -> hit, view space)
float3 hit_light(float2 uv, float3 dir)
{
    int2 px = full_px(uv);
    float3 lightBuf = g_diffuse.Load(int3(px, 0)).rgb;
    if (g_p1.y > 0.5 && g_p2.z > 0.5)
    {
        int2 hpx = clamp(int2(uv * g_size.xy), int2(0, 0), int2(g_size.xy) - 1);
        float4 pr = g_prev.Load(int3(hpx, 0));
        float3 ambNew = g_foxAmb.Load(int3(px, 0)).rgb * pr.a + pr.rgb;
        lightBuf = max(lightBuf - g_ambOurs.Load(int3(px, 0)).rgb, 0.0) + ambNew;
    }
    float3 L = lightBuf * g_albedo.Load(int3(px, 0)).rgb;
    if (g_p1.z < 0.5 && dot(fox_normal_gi(px), -dir) < 0.0)
    {
        L = 0.0;   // the back of the hit surface faces the pixel: its light is unknown
    }
    return L;
}

uint hash(uint x)
{
    x ^= x >> 16;
    x *= 0x7feb352du;
    x ^= x >> 15;
    x *= 0x846ca68bu;
    x ^= x >> 16;
    return x;
}

float GTAOFastAcos(float x)
{
    float o = -0.156583 * abs(x) + HALF_PI;
    o *= sqrt(1.0 - abs(x));
    return x >= 0 ? o : PI - o;
}

[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
    if (any(id.xy >= (uint2)g_size.xy))
    {
        return;
    }
    float2 uv = (float2(id.xy) + 0.5) / g_size.xy;
    int2 fpx = full_px(uv);
    if (g_depth.Load(int3(fpx, 0)) <= 1e-7)
    {
        g_out[id.xy] = float4(0, 0, 0, 1);   // sky
        return;
    }
    const float3 P = pos_vs(uv);
    const float3 N = fox_normal_gi(fpx);
    const float3 V = normalize(-P);
    const uint seed = hash(id.x * 1973u + id.y * 9277u + (uint)g_p1.w * 26699u);
    const float reach = g_p0.x;
    const uint steps = (uint)g_p0.y;
    const uint dirs = (uint)g_p0.z;
    float3 B = 0.0;
    float T = 0.0;
    float W = 0.0;
#if SSGI_MODE == 0
    // pixels per view unit at depth 1 for this half-res target
    const float halfProjScale = 0.5 * g_size.y * abs(g_scene[5].y);
    const float jitter = (hash(seed) & 0xffffu) / 65536.0;
    const float stepJit = (hash(seed + 7u) & 0xffffu) / 65536.0;
    [loop]
    for (uint i = 0; i < dirs; ++i)
    {
        const float ang = (i + jitter) * (PI / (float)dirs);
        const float3 sliceDir = float3(cos(ang), sin(ang), 0.0);
        const float3 planeNormal = normalize(cross(sliceDir, V));
        const float3 tangent = cross(V, planeNormal);
        const float3 projN = N - planeNormal * dot(N, planeNormal);
        const float projLen = length(projN);
        const float3 projNn = projN / max(projLen, 1e-6);
        const float n = -sign(dot(projN, tangent)) * acos(clamp(dot(projNn, V), -1.0, 1.0));
        // sector weights: cos(angle from the normal) x |sin(angle from the view)| x projected normal length
        float wk[SECTORS];
        float wsum = 0.0;
        [unroll]
        for (uint k = 0; k < SECTORS; ++k)
        {
            const float a = -HALF_PI + (k + 0.5) * (PI / SECTORS);
            wk[k] = projLen * cos(a) * abs(sin(a + n));
            wsum += wk[k];
        }
        uint occ = 0u;
        float3 bSlice = 0.0;
        [unroll]
        for (int side = 0; side < 2; ++side)
        {
            const float sdir = side == 0 ? 1.0 : -1.0;
            const float stepRadius = max((reach * halfProjScale) / P.z, (float)steps) / ((float)steps + 1.0);
            const float radiusVS = max(1.0, (float)steps - 1.0) * stepRadius;
            [loop]
            for (uint j = 0; j < steps; ++j)
            {
                const float off = pow(abs((stepRadius * (j + stepJit)) / radiusVS), g_p2.x) * radiusVS;
                const float2 suv = uv + (sliceDir.xy / g_size.xy) * max(off, 1.0 + j) * sdir;
                if (any(suv <= 0.0) || any(suv >= 1.0))
                {
                    break;
                }
                const float3 S = pos_vs(suv);
                const float3 toS = S - P;
                if (dot(toS, toS) > reach * reach)
                {
                    continue;
                }
                const float thick = g_p0.w + g_p1.x * S.z;
                const float3 dFront = normalize(toS);
                const float3 dBack = normalize(S - V * thick - P);
                float2 hz = float2(GTAOFastAcos(clamp(dot(dFront, V), -1.0, 1.0)), GTAOFastAcos(clamp(dot(dBack, V), -1.0, 1.0)));
                hz = saturate(((sdir * -hz) - n + HALF_PI) / PI);
                hz = side == 0 ? hz.yx : hz.xy;
                const uint s0 = (uint)(hz.x * SECTORS);
                const uint cnt = (uint)ceil(saturate(hz.y - hz.x) * SECTORS);
                const uint bits = cnt > 0u ? ((0xFFFFFFFFu >> (32u - min(cnt, 32u))) << min(s0, 31u)) : 0u;
                const uint newBits = bits & ~occ;
                if (newBits != 0u)
                {
                    occ |= newBits;
                    const float3 L = hit_light(suv, dFront);
                    float wNew = 0.0;
                    [unroll]
                    for (uint k2 = 0; k2 < SECTORS; ++k2)
                    {
                        wNew += ((newBits >> k2) & 1u) != 0u ? wk[k2] : 0.0;
                    }
                    bSlice += L * wNew;
                }
            }
        }
        float open = 0.0;
        [unroll]
        for (uint k3 = 0; k3 < SECTORS; ++k3)
        {
            open += ((occ >> k3) & 1u) == 0u ? wk[k3] : 0.0;
        }
        B += bSlice;
        T += open;
        W += wsum;
    }
#else
    // cosine-distributed rays around N
    const float3 up = abs(N.y) < 0.95 ? float3(0, 1, 0) : float3(1, 0, 0);
    const float3 tx = normalize(cross(up, N));
    const float3 ty = cross(N, tx);
    const float rot = (hash(seed) & 0xffffu) / 65536.0;
    [loop]
    for (uint i = 0; i < dirs; ++i)
    {
        const float u1 = frac((i + 0.5) / dirs + (hash(seed + 3u) & 0xffffu) / 65536.0 / dirs);
        const float u2 = frac(i * 0.61803399 + rot);
        const float r = sqrt(u1);
        const float3 d = normalize(tx * (r * cos(6.2831853 * u2)) + ty * (r * sin(6.2831853 * u2)) + N * sqrt(1.0 - u1));
        float t = g_p2.y + 0.01 * P.z;
        const float tEnd = reach;
        const float grow = pow(max(tEnd / max(t, 1e-3), 1.0001), 1.0 / max((float)steps, 1.0));
        const float tj = (hash(seed + 11u + i * 131u) & 0xffffu) / 65536.0;
        t *= pow(grow, tj);
        bool hit = false;
        [loop]
        for (uint j = 0; j < steps && t < tEnd; ++j)
        {
            const float3 Q = P + d * t;
            if (Q.z <= 0.05)
            {
                break;   // behind the camera
            }
            const float2 quv = uv_of(Q);
            if (any(quv <= 0.0) || any(quv >= 1.0))
            {
                break;   // left the screen: open (the game's ambient)
            }
            const float zs = view_z(g_depth.Load(int3(full_px(quv), 0)));
            const float thick = g_p0.w + g_p1.x * zs;
            if (Q.z > zs && Q.z - zs < thick)
            {
                B += hit_light(quv, d);
                hit = true;
                break;
            }
            t *= grow;
        }
        T += hit ? 0.0 : 1.0;
        W += 1.0;
    }
#endif
    g_out[id.xy] = W > 0.0 ? float4(B / W, T / W) : float4(0, 0, 0, 1);
}
