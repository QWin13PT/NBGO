// Contact-hardening sun shadow (PCSS) on Fox's cascaded shadow atlas (ADR-0032).
// Included by sun_light_ps.hlsl after its resources are declared (g_scene, g_ShadowTexture, g_samplerShadowCmp,
// g_samplerPoint_Clamp, g_sunP0 / g_sunP1).
//
// The sun is an orthographic light, so a blocker at distance d above the receiver (along the sun) casts a
// penumbra of width d * 2 * tan(angle). Steps per pixel:
//   1. blocker search: a rotated Vogel disk of point reads around the receiver in the atlas, each compared with
//      the receiver's depth on its own tangent plane (receiver-plane depth bias from the G-buffer normal, exact
//      for flat receivers, so wide filters do not self-shadow slopes);
//   2. no blocker -> fully lit (early out, the common case in the open);
//   3. penumbra from the mean blocker distance, then a Vogel-disk PCF of that radius (every tap is also a
//      hardware 2x2 comparison, so the minimum blur is about one texel).
// Shadow-space facts (VERIFIED, FINDINGS Lighting 2026-10-06): cPSScene rows 12..14 are an orthonormal basis
// scaled by one factor, cascade k is cascade 0 scaled by w_k (rows 16..18 / 19), depth = shadowDepth * (z + 1),
// larger stored depth = nearer the sun (a texel is a blocker when stored > receiver).

static const float kGoldenAngle = 2.39996323;

float SunIgn(float2 p)
{
    return frac(52.9829189 * frac(dot(p, float2(0.06711056, 0.00583715))));
}

// Receiver-plane depth change (stored-depth units) for a move of (du, dv) in atlas uv, given the surface
// normal in shadow space n = (N.ex, N.ey, N.ez). Atlas uv.x = 0.25 * clip x, uv.y = -0.25 * clip y.
float SunPlaneDepth(float2 duv, float3 n, float shadowDepth)
{
    float nz = n.z;
    nz = abs(nz) < 0.1 ? (nz < 0.0 ? -0.1 : 0.1) : nz;
    float dz = -(n.x * (duv.x * 4.0) + n.y * (-duv.y * 4.0)) / nz;
    return clamp(dz, -4.0, 4.0) * shadowDepth;
}

// Fraction of the sun still visible through blockers whose distance above the receiver lies in [dLo, dHi) metres:
// a disc of point reads (rotated per pixel). Used per blocker layer so a near caster (Snake, 1 m) and a far one
// (a building, 20 m) each get their own penumbra where their shadows overlap.
float LayerLit(float2 atlasUv, float zRef, float biasDepth, float3 nS, float shadowDepth, float depthPerMetre, float2 radUv,
    float dLo, float dHi, int n, float rot, float2 lo, float2 hi, float planeSign)
{
    float blocked = 0.0;
    [loop]
    for (int j = 0; j < n; ++j)
    {
        float r = sqrt((j + 0.5) / n);
        float a = j * kGoldenAngle + rot;
        float2 uvT = clamp(atlasUv + float2(cos(a), sin(a)) * r * radUv, lo, hi);
        float stored = g_ShadowTexture.SampleLevel(g_samplerPoint_Clamp, uvT, 0).x;
        float d = stored - (zRef + biasDepth + planeSign * SunPlaneDepth(uvT - atlasUv, nS, shadowDepth));
        float dm = d / depthPerMetre;
        blocked += (d > 0.0 && dm >= dLo && dm < dHi) ? 1.0 : 0.0;
    }
    return 1.0 - blocked / n;
}

float SoftSunShadow(float2 atlasUv, float4 cas, float3 N, float3 L, float discRadius, float2 pxy, float res, out float4 dbg)
{
    dbg = float4(0, 0, 0, 0);
    float level = cas.x;
    float zRef = cas.w;
    float shadowDepth = g_scene[16].w;
    float wk = level < 0.5 ? 1.0 : (level < 1.5 ? g_scene[19].x : (level < 2.5 ? g_scene[19].y : g_scene[19].z));

    // Fox's own filter first: it is the baseline wherever the penumbra is no wider than about a texel, so thin
    // casters (leaves, wire, fences) keep Fox's crisp detail instead of dropping out of a sparse search.
    float foxLit = FoxShadow(atlasUv, zRef, pxy, res);

    // shadow-space axes in view space and the metres <-> shadow units scale
    float3 rx = g_scene[12].xyz;
    float3 ry = g_scene[13].xyz;
    float3 rz = g_scene[14].xyz;
    float sx = length(rx);
    float sy = length(ry);
    float sz = length(rz);
    float3 nS = float3(dot(N, rx) / sx, dot(N, ry) / sy, dot(N, rz) / sz);

    float depthPerMetre = shadowDepth * wk * sz;      // stored depth per metre along the sun
    float uvPerMetreX = 0.25 * sx * wk;               // atlas uv per metre across the sun
    float uvPerMetreY = 0.25 * sy * wk;
    float texel = 1.0 / res;

    // cascade quadrant bounds in the atlas (taps are clamped inside it)
    float oy = saturate(level - 1.0);
    float2 quadMin = float2(level * 0.5 - oy, oy * 0.5);
    float2 lo = quadMin + 2.0 * texel;
    float2 hi = quadMin + 0.5 - 2.0 * texel;

    float biasDepth = g_sunP1.z * depthPerMetre;
    float maxPen = max(g_sunP0.z, 0.001);
    float tanA = discRadius * g_sunP0.y;
    float rot = SunIgn(pxy) * 6.2831853;
    float planeSign = g_sunP1.w >= 5.5 ? -1.0 : (g_sunP1.w >= 4.5 ? 0.0 : 1.0);   // emulator experiments

    // ---- 1. blocker search (the centre tap is always included)
    float searchM = 0.5 * maxPen;
    float2 searchUv = float2(searchM * uvPerMetreX, searchM * uvPerMetreY);
    searchUv = max(searchUv, 3.0 * texel);
    int nb = clamp((int)g_sunP1.x, 2, 32);
    float blockSum = 0.0;
    float blockWeight = 0.0;
    float blockCount = 0.0;
    float dmv[32];
    float dmMin = 1e9;
    float dmMax = 0.0;
    [loop]
    for (int i = 0; i < nb; ++i)
    {
        float r = i == 0 ? 0.0 : sqrt(max(i - 0.5, 0.0) / (nb - 1));
        float a = i * kGoldenAngle + rot;
        float2 off = float2(cos(a), sin(a)) * r * searchUv;
        float2 uvT = clamp(atlasUv + off, lo, hi);
        float stored = g_ShadowTexture.SampleLevel(g_samplerPoint_Clamp, uvT, 0).x;
        float refT = zRef + biasDepth + planeSign * SunPlaneDepth(uvT - atlasUv, nS, shadowDepth);
        float d = stored - refT;
        dmv[i] = -1.0;
        if (d > 0.0)
        {
            // weight 1 / d^2 (d in metres): the nearest caster sets the blur, so a thin leaf 3 m up keeps its
            // own small penumbra even when canopy 25 m up also reaches into the same search disk
            float dm = d / depthPerMetre;
            dmv[i] = dm;
            dmMin = min(dmMin, dm);
            dmMax = max(dmMax, dm);
            float wgt = 1.0 / (dm * dm + 0.01);
            blockSum += dm * wgt;
            blockWeight += wgt;
            blockCount += 1.0;
        }
    }
    if (blockCount < 0.5)
    {
        return foxLit;
    }
    dbg.x = blockCount;

    // ---- 1b. two blocker layers (a far caster much higher than the nearest one): each its own penumbra, the
    // visibilities multiply (independent occluders)
    float split = dmMin * 2.0 + 1.0;
    if (dmMax > split)
    {
        float nearSum = 0.0;
        float nearN = 0.0;
        float farSum = 0.0;
        float farN = 0.0;
        for (int k = 0; k < nb; ++k)
        {
            if (dmv[k] >= 0.0)
            {
                if (dmv[k] < split)
                {
                    nearSum += dmv[k];
                    nearN += 1.0;
                }
                else
                {
                    farSum += dmv[k];
                    farN += 1.0;
                }
            }
        }
        float penN = clamp((nearSum / max(nearN, 1.0)) * 2.0 * tanA, 0.0, maxPen);
        float penF = clamp((farSum / max(farN, 1.0)) * 2.0 * tanA, 0.0, maxPen);
        float2 radN = max(float2(0.5 * penN * uvPerMetreX, 0.5 * penN * uvPerMetreY), float2(texel, texel));
        float2 radF = max(float2(0.5 * penF * uvPerMetreX, 0.5 * penF * uvPerMetreY), float2(texel, texel));
        int nfl = clamp((int)g_sunP1.y, 4, 48);
        float litN = LayerLit(atlasUv, zRef, biasDepth, nS, shadowDepth, depthPerMetre, radN, 0.0, split, max(nfl >> 1, 4), rot,
            lo, hi, planeSign);
        // The wide far layer counts EVERY blocker (from 0 m): texels where a near caster is the stored depth must not read as
        // open sun for it, or the far penumbra brightens around near shadows (human 2026-10-11: tree penumbra "like a negative"
        // where it overlaps Snake's / the tripod's shadow; snapshot 20261011_215531). The two layers then combine by min: the
        // near layer keeps its sharp core, nothing around it gets lighter.
        float litF = LayerLit(atlasUv, zRef, biasDepth, nS, shadowDepth, depthPerMetre, radF, 0.0, 1e9, nfl, rot * 1.7, lo,
            hi, planeSign);
        dbg.yzw = float3(nearSum / max(nearN, 1.0), penF, max(radF.x, radF.y) * res);
        float mixW = saturate((max(radF.x, radF.y) * res - 1.5) / 3.0);
        return lerp(foxLit, pow(max(min(litN, litF), 0.0), g_sunP0.w), mixW);
    }

    // ---- 2. penumbra (diameter, metres) and its width in texels
    float blockM = blockSum / blockWeight;
    float penM = clamp(blockM * 2.0 * tanA, 0.0, maxPen);
    float2 radUv = float2(0.5 * penM * uvPerMetreX, 0.5 * penM * uvPerMetreY);
    float radTexels = max(radUv.x, radUv.y) * res;
    dbg.yzw = float3(blockM, penM, radTexels);
    float soft = saturate((radTexels - 1.5) / 3.0);       // 0 = Fox's filter, 1 = full soft filter
    if (soft <= 0.0)
    {
        return foxLit;
    }

    // ---- 3. PCF over the penumbra (more taps when it is wider)
    int nf = clamp((int)g_sunP1.y, 4, 48);
    nf = clamp((int)(radTexels * 2.0), 4, nf);
    float blocked = 0.0;
    [loop]
    for (int j = 0; j < nf; ++j)
    {
        float r = sqrt((j + 0.5) / nf);
        float a = j * kGoldenAngle + rot * 1.7;
        float2 off = float2(cos(a), sin(a)) * r * radUv;
        float2 uvT = clamp(atlasUv + off, lo, hi);
        float refT = zRef + biasDepth + planeSign * SunPlaneDepth(uvT - atlasUv, nS, shadowDepth);
        blocked += g_ShadowTexture.SampleCmpLevelZero(g_samplerShadowCmp, uvT, max(refT, 0.000001));
    }
    float s = 1.0 - blocked / nf;   // the comparison returns 1 where the receiver is behind the stored depth (blocked)
    float softLit = pow(max(s, 0.0), g_sunP0.w);
    return lerp(foxLit, softLit, soft);
}
