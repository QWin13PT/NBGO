// ADR-0066 S1: screen-space GI v2 (the McFly RTGI family on our visibility-bitmask march), at the lighting combine, half
// resolution, three passes (plugin: mgsvcs_ssgi2.h). Chosen offline in S0 (tools/ssgi_v2_s0.py, amendment 1): the bitmask
// march with cosine-weighted sectors and one mix rule, ambient = Fox x T^(1 + c (1 - T)) + B, c = 3:
//   T = the share of the pixel's hemisphere the screen found open (a ray that leaves the screen or the reach counts as open:
//       the game's ambient stays there), B = the light arriving from what the screen hit (Fox units, the cosine mean).
// SSGI2_GATHER    this frame's T and B from a few slices (a new rotation every frame); light at a hit = albedo x (its diffuse
//                 light, with the game's ambient there replaced by last frame's result: Fox x curve(T) + B, more bounces)
// SSGI2_TEMPORAL  the history, reprojected with the camera (last frame's view and projection), kept where the depth agrees,
//                 blended at max(1 / frames, a floor from a time constant: frame-rate independent); characters and other
//                 moving things fail the depth test and use this frame (no object motion yet)
// SSGI2_FILTER    5 x 5 edge-aware (depth, normal), then the output the combine reads at t14: rgb = B x bounce scale,
//                 a = 1 - curve(T) (the combine's AO source 1: AO = 1 - a)
// Shared: b2 cPSScene (the combine's), b12 below, b13 sizes (x,y half, z,w full).
// Gather: t0 depth, t1 Fox G-buffer normal, t2 diffuse light, t3 albedo, t4 last frame's output (half), t5 the ambient
//   copied at Fox's ambient pass (full; for the bounce: optional, g_s1.w); u0 this frame (half: B, T).
// Temporal: t0 depth, t6 this frame, t7 history (B, T), t8 history depth / frames; u0 new history, u1 its depth / frames.
// Filter: t0 depth, t1 normal, t6 the new history; u0 the output.

cbuffer cPSScene : register(b2)
{
    float4 g_scene[30];
};
cbuffer cSsgi2 : register(b12)
{
    float4 g_s0;        // x reach (m), y steps, z slices per frame, w thickness (m)
    float4 g_s1;        // x frame index, y blend floor (from the time constant), z history cap (frames), w 1 = t5 valid
    float4 g_s2;        // x AO curve c, y bounce scale, z backface mode (0 black), w 1 = history usable (no camera cut)
    float4 g_prev[3];   // last frame's cPSScene rows 8..10 (view -> world)
    float4 g_prevProj;  // last frame's row 21 (projection: x, y scales, z, w depth)
    float4 g_prevJit;   // last frame's row 28 (xy: jitter offset in clip space)
};
cbuffer cMgsvcsGi : register(b13)
{
    float4 g_size;   // x,y = half-res size, z,w = full-res size
};

Texture2D<float> g_depth : register(t0);
Texture2D g_normal : register(t1);
Texture2D g_diffuse : register(t2);
Texture2D g_albedo : register(t3);
Texture2D g_prevOut : register(t4);
Texture2D g_ambCopy : register(t5);
Texture2D g_cur : register(t6);
Texture2D g_hist : register(t7);
Texture2D<float2> g_histZ : register(t8);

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

// SSRT3 view space (x with uv.x, y with uv.y, z forward), as ssilvb_cs.hlsl
float3 pos_vs(float2 uv)
{
    float z = view_z(g_depth.Load(int3(full_px(uv), 0)));
    float2 inv = float2(1.0 / abs(g_scene[4].x), 1.0 / abs(g_scene[5].y));
    return float3((uv * 2.0 - 1.0) * inv * z, z);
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

float ao_curve(float T)
{
    T = saturate(T);
    return pow(max(T, 1e-4), 1.0 + g_s2.x * (1.0 - T));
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

#ifdef SSGI2_GATHER
RWTexture2D<float4> g_outCur : register(u0);

// light leaving the surface at uv toward the pixel (dir: pixel -> hit, view space)
float3 hit_light(float2 uv, float3 dir)
{
    int2 px = full_px(uv);
    float3 lightBuf = g_diffuse.Load(int3(px, 0)).rgb;
    if (g_s1.w > 0.5)
    {
        int2 hpx = clamp(int2(uv * g_size.xy), int2(0, 0), int2(g_size.xy) - 1);
        float4 pr = g_prevOut.Load(int3(hpx, 0));   // rgb B x scale, a = 1 - curve(T)
        float3 amb = g_ambCopy.Load(int3(px, 0)).rgb;
        lightBuf = max(lightBuf - amb, 0.0) + amb * (1.0 - pr.a) + min(pr.rgb, 64.0);
    }
    float3 L = lightBuf * g_albedo.Load(int3(px, 0)).rgb;
    if (g_s2.z < 0.5 && dot(fox_normal_gi(px), -dir) < 0.0)
    {
        L = 0.0;   // the back of the hit surface faces the pixel: its light is unknown
    }
    return L;
}

float GTAOFastAcos(float x)
{
    float o = -0.156583 * abs(x) + HALF_PI;
    o *= sqrt(1.0 - abs(x));
    return x >= 0 ? o : PI - o;
}

// the hemisphere's cosine measure between two sector angles (from the projected normal) in one slice: the integral of
// cos(a) |sin(a + n)| (GTAO's slice integral, its antiderivative -cos(2a + n) / 4 + a sin(n) / 2, split where sin changes sign)
float SliceF(float a, float n)
{
    return -0.25 * cos(2.0 * a + n) + 0.5 * a * sin(n);
}

float SliceMeasure(float a0, float a1, float n)
{
    const float az = -n;   // sin(a + n) = 0
    if (az > a0 && az < a1)
    {
        return abs(SliceF(az, n) - SliceF(a0, n)) + abs(SliceF(a1, n) - SliceF(az, n));
    }
    return abs(SliceF(a1, n) - SliceF(a0, n));
}

float BitsMeasure(uint bits, float n)
{
    // sum of the measure over the runs of set bits
    float m = 0.0;
    [loop]
    for (int guard = 0; guard < 16 && bits != 0u; ++guard)
    {
        const uint lo = firstbitlow(bits);
        const uint rest = ~(bits >> lo);
        const uint len = rest == 0u ? 32u - lo : firstbitlow(rest);
        const float a0 = -HALF_PI + lo * (PI / SECTORS);
        const float a1 = -HALF_PI + (lo + len) * (PI / SECTORS);
        m += SliceMeasure(a0, a1, n);
        const uint run = len >= 32u ? 0xFFFFFFFFu : (((1u << len) - 1u) << lo);
        bits &= ~run;
    }
    return m;
}

[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
    if (any(id.xy >= (uint2)g_size.xy))
    {
        return;
    }
    const float2 uv = (float2(id.xy) + 0.5) / g_size.xy;
    const int2 fpx = full_px(uv);
    if (g_depth.Load(int3(fpx, 0)) <= 1e-7)
    {
        g_outCur[id.xy] = float4(0, 0, 0, 1);   // sky
        return;
    }
    const float3 P = pos_vs(uv);
    const float3 N = fox_normal_gi(fpx);
    const float3 V = normalize(-P);
    const float reach = g_s0.x;
    const uint steps = (uint)g_s0.y;
    const uint slices = (uint)g_s0.z;
    const float halfProjScale = 0.5 * g_size.y * abs(g_scene[5].y);
    // a new rotation every frame (golden ratio), per-pixel offsets (interleaved gradient noise)
    const float ign = frac(52.9829189 * frac(dot(float2(id.xy), float2(0.06711056, 0.00583715))));
    const float jitter = frac(ign + g_s1.x * 0.61803399);
    const float stepJit = frac(0.25 * (float)((id.y - id.x) & 3) + g_s1.x * 0.7548777);
    float3 B = 0.0;
    float T = 0.0;
    float W = 0.0;
    [loop]
    for (uint i = 0; i < slices; ++i)
    {
        const float ang = (i + jitter) * (PI / (float)slices);
        const float3 sliceDir = float3(cos(ang), sin(ang), 0.0);
        const float3 planeNormal = normalize(cross(sliceDir, V));
        const float3 tangent = cross(V, planeNormal);
        const float3 projN = N - planeNormal * dot(N, planeNormal);
        const float projLen = length(projN);
        const float3 projNn = projN / max(projLen, 1e-6);
        const float n = -sign(dot(projN, tangent)) * acos(clamp(dot(projNn, V), -1.0, 1.0));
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
                const float off = ((stepRadius * (j + stepJit)) / radiusVS) * radiusVS;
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
                const float3 dFront = normalize(toS);
                const float3 dBack = normalize(S - V * g_s0.w - P);
                float2 hz = float2(GTAOFastAcos(clamp(dot(dFront, V), -1.0, 1.0)), GTAOFastAcos(clamp(dot(dBack, V), -1.0, 1.0)));
                hz = saturate(((sdir * -hz) - n + HALF_PI) / PI);
                hz = side == 0 ? hz.yx : hz.xy;
                const uint s0 = min((uint)(hz.x * SECTORS), 31u);
                const uint cnt = (uint)ceil(saturate(hz.y - hz.x) * SECTORS);
                const uint bits = cnt > 0u ? ((0xFFFFFFFFu >> (32u - min(cnt, 32u))) << s0) : 0u;
                const uint newBits = bits & ~occ;
                if (newBits != 0u)
                {
                    occ |= newBits;
                    bSlice += hit_light(suv, dFront) * BitsMeasure(newBits, n);
                }
            }
        }
        const float total = SliceMeasure(-HALF_PI, HALF_PI, n);
        B += bSlice * projLen;
        T += (total - BitsMeasure(occ, n)) * projLen;
        W += total * projLen;
    }
    float4 o = W > 1e-6 ? float4(B / W, saturate(T / W)) : float4(0, 0, 0, 1);
    g_outCur[id.xy] = all(o == o) ? float4(min(o.rgb, 64.0), o.a) : float4(0, 0, 0, 1);
}
#endif

#ifdef SSGI2_TEMPORAL
RWTexture2D<float4> g_outHist : register(u0);
RWTexture2D<float2> g_outHistZ : register(u1);

[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
    if (any(id.xy >= (uint2)g_size.xy))
    {
        return;
    }
    const float2 uv = (float2(id.xy) + 0.5) / g_size.xy;
    const int2 fpx = full_px(uv);
    const float d = g_depth.Load(int3(fpx, 0));
    const float4 cur = g_cur.Load(int3(id.xy, 0));
    if (d <= 1e-7)
    {
        g_outHist[id.xy] = float4(0, 0, 0, 1);
        g_outHistZ[id.xy] = float2(0.0, 0.0);
        return;
    }
    // this pixel in the world (as voxel_nf_cs.hlsl), then where it was on last frame's screen
    const float4 proj = g_scene[21];
    const float vz = proj.z / (d - proj.w);
    const float2 clip = float2((fpx.x + 0.5) / g_size.z * 2.0 - 1.0, 1.0 - (fpx.y + 0.5) / g_size.w * 2.0);
    const float3 v = float3((clip - g_scene[28].xy) * proj.xy * vz, vz);
    const float3 world = float3(dot(g_scene[8].xyz, v) + g_scene[8].w, dot(g_scene[9].xyz, v) + g_scene[9].w,
        dot(g_scene[10].xyz, v) + g_scene[10].w);
    const float3 rel = world - float3(g_prev[0].w, g_prev[1].w, g_prev[2].w);
    // last frame's view space: the transpose of its (orthonormal) view -> world rotation
    const float3 vp = float3(g_prev[0].x * rel.x + g_prev[1].x * rel.y + g_prev[2].x * rel.z,
        g_prev[0].y * rel.x + g_prev[1].y * rel.y + g_prev[2].y * rel.z,
        g_prev[0].z * rel.x + g_prev[1].z * rel.y + g_prev[2].z * rel.z);
    float4 hist = cur;
    float frames = 1.0;
    if (g_s2.w > 0.5 && vp.z > 0.05)
    {
        const float2 cp = vp.xy / (g_prevProj.xy * vp.z) + g_prevJit.xy;
        const float2 puv = float2(cp.x * 0.5 + 0.5, 0.5 - cp.y * 0.5);
        if (all(puv > 0.0) && all(puv < 1.0))
        {
            // bilinear over the 4 nearest history texels, each kept only where its depth matches
            const float2 hp = puv * g_size.xy - 0.5;
            const int2 b0 = int2(floor(hp));
            const float2 f = hp - float2(b0);
            float4 sum = 0.0;
            float ws = 0.0;
            float fr = 0.0;
            [unroll]
            for (int k = 0; k < 4; ++k)
            {
                const int2 o = int2(k & 1, k >> 1);
                const int2 q = clamp(b0 + o, int2(0, 0), int2(g_size.xy) - 1);
                const float2 hz = g_histZ.Load(int3(q, 0));
                const float bw = (o.x ? f.x : 1.0 - f.x) * (o.y ? f.y : 1.0 - f.y);
                if (hz.y > 0.5 && abs(hz.x - vp.z) < 0.03 * vp.z + 0.05)
                {
                    sum += g_hist.Load(int3(q, 0)) * bw;
                    fr += hz.y * bw;
                    ws += bw;
                }
            }
            if (ws > 0.3)
            {
                const float4 h = sum / ws;
                frames = min(fr / ws + 1.0, g_s1.z);
                const float alpha = max(1.0 / frames, g_s1.y);
                hist = lerp(h, cur, alpha);
            }
        }
    }
    g_outHist[id.xy] = all(hist == hist) ? hist : cur;
    g_outHistZ[id.xy] = float2(vz, frames);
}
#endif

#ifdef SSGI2_FILTER
RWTexture2D<float4> g_outFinal : register(u0);

[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
    if (any(id.xy >= (uint2)g_size.xy))
    {
        return;
    }
    const float2 uv = (float2(id.xy) + 0.5) / g_size.xy;
    const int2 fpx = full_px(uv);
    const float d = g_depth.Load(int3(fpx, 0));
    if (d <= 1e-7)
    {
        g_outFinal[id.xy] = float4(0, 0, 0, 0);   // sky: no bounce, no occlusion
        return;
    }
    const float z = view_z(d);
    const float3 N = fox_normal_gi(fpx);
    float4 sum = 0.0;
    float ws = 0.0;
    [unroll]
    for (int dy = -2; dy <= 2; ++dy)
    {
        [unroll]
        for (int dx = -2; dx <= 2; ++dx)
        {
            const int2 q = clamp(int2(id.xy) + int2(dx, dy), int2(0, 0), int2(g_size.xy) - 1);
            const float2 quv = (float2(q) + 0.5) / g_size.xy;
            const int2 qf = full_px(quv);
            const float qd = g_depth.Load(int3(qf, 0));
            if (qd <= 1e-7)
            {
                continue;
            }
            const float qz = view_z(qd);
            const float wz = exp2(-abs(qz - z) / max(0.02 * z, 1e-3));
            const float wn = pow(saturate(dot(fox_normal_gi(qf), N)), 8.0);
            const float wk = (dx == 0 && dy == 0) ? 1.0 : (abs(dx) + abs(dy) <= 2 ? 0.6 : 0.35);
            const float w = wz * wn * wk;
            sum += g_cur.Load(int3(q, 0)) * w;
            ws += w;
        }
    }
    const float4 c = ws > 1e-6 ? sum / ws : g_cur.Load(int3(id.xy, 0));
    g_outFinal[id.xy] = float4(max(c.rgb, 0.0) * g_s2.y, 1.0 - ao_curve(c.a));
}
#endif
