// Hardware ray tracing as light (ADR-0042 step 1d-a): the D3D12 ray pass's sky visibility replaces the sky part of the voxel
// band (near-field ambient, voxel_nf_cs.hlsl). Runs right after the near-field pass and before its blur, half res, same pixel
// grid. For each pixel:
//   S = vis x FoxSky(bent normal)          the sky light that reaches it, through the frame's real triangles
//   R = (H + S) / FoxSky(N)                same ratio as the near field, H = the near field's bounce from lit voxels
//   T = vis                                what the apply pass uses for the specular share and the "mix" slider
// The ray result is a few frames old (the D3D12 pass runs on a submitted frame): it is only used where it belongs to the same
// surface point, found by comparing world positions over a 3x3 neighbourhood (a few cm, scaled with distance) around where
// the point was on screen in the frame the rays were traced for (reprojected with that frame's camera, the extra row of t5;
// ADR-0044 B1 fix: without it every turn moved the points out of the window and the light vanished until the camera
// stopped). Elsewhere (moving things, newly visible surfaces) the near-field values pass through unchanged. No history,
// no smear.
//
// Stand-alone (ADR-0044 B1, g_rtP2.x = 1): the ray-traced GI without the voxel band. There are no near-field inputs: pixels
// without a ray result are neutral (R = 1, fade 0: Fox's ambient), and the blur after this (FILL_HOLES) fills them from valid
// neighbours. Rays that hit surfaces this frame does not see bring no light by themselves, so the bounce of those is estimated
// from the ones it does see: H x (1 - vis) / (share of rays that hit a seen surface), at most x4 (HYPOTHESIS: off-screen
// surfaces are lit about like the on-screen ones the same pixel's rays reach; to be checked against the offline reference, B3).
//
// t0 depth, t1 Fox G-buffer normal, t2 near-field B raw (H, T), t3 near-field R raw (R, fade), t4 ray result (bent normal
// octahedral xy, sky visibility z (-1 = sky), sun visibility w), t5 the ray pass's positions (world - E_rt, distance), t9 Fox's sky map; s0 linear clamp;
// b2 cPSScene, b10 Fox's sky object (sky map rect), b12 (E_rt xyz, w 1 = ray result valid; x reach of the ray light (m),
// y sky map valid, zw unused), b13 sizes (x,y half res, z,w full res). u0 = B out, u1 = R out (the blur reads these);
// u2 = the fill pyramid's mip 0 (g_rtP2.z, rt_fill_pyr_cs.hlsl).

cbuffer cPSScene : register(b2)
{
    float4 g_scene[30];
};
cbuffer cSkyObject : register(b10)
{
    float4 g_skyObj[13];
};
cbuffer cMgsvcsRtResolve : register(b12)
{
    float4 g_rtE;
    float4 g_rtP;   // x reach (m), y sky map valid, z sky light from the model, w physical takeover (0 = Fox's ambient reshaped,
                    // 1 = ambient = our bounce + the physical sky through the rays; Fox's ambient only where there is no data)
    float4 g_rtP2;  // x 1 = stand-alone (no near-field inputs, ADR-0044 B1), y S3: share of Fox's sky map in bad weather (our
                    // sky has no clouds yet: it gives way by the weather's overcast amount, as the visible sky does),
                    // z 1 = hole fill from the nearest rays (u2 = the fill pyramid's mip 0), w 1 = S6: our clouds own the sky
                    // light (t8 the clouds' ambient [3] x the physical sky level, state [28]; no hand-back to Fox's sky map)
    float4 g_rtP3;  // x S3 at night ([lighting] rt_night_sky): Fox's day factor (1 = day or the switch off, 0 = night: Fox's sky map)
                    // y 1 = S6 at the game's sky level ([lighting] cloud_shade_level: the match to Fox's sky map, not physical)
};
cbuffer cMgsvcsGi : register(b13)
{
    float4 g_size;
};

Texture2D<float> g_depth : register(t0);
Texture2D<float4> g_normal : register(t1);
Texture2D<float4> g_nfB : register(t2);
Texture2D<float4> g_nfR : register(t3);
Texture2D<uint4> g_rt : register(t4);   // packed ray result (rt_vis_cs.hlsl)
Texture2D<float4> g_rtPos : register(t5);
Texture2D<float4> g_skyMap : register(t9);
StructuredBuffer<float4> g_atmo : register(t11);
StructuredBuffer<float4> g_cloudAmb : register(t8);   // S6: the clouds' ambient (cloud_march_cs pass 0), [3] + [4] the sky
                                                       // light under them (AtmoSkyUnderClouds)
Texture2D<float4> g_foxAmb : register(t6);   // Fox's ambient light (the light buffer right after its ambient upsample)   // atmosphere state (atmo_sky_cs.hlsl): the matched model sky
SamplerState g_lin : register(s0);
RWTexture2D<float4> g_outB : register(u0);
RWTexture2D<float4> g_outR : register(u1);
RWTexture2D<float4> g_outPyr : register(u2);   // g_rtP2.z: the fill pyramid's mip 0 (C x w, w)

float2 Unpack2(uint v)
{
    return float2(f16tof32(v & 0xffffu), f16tof32(v >> 16));
}

#include "atmo_sky.hlsli"

float3 OctDecode(float2 e)
{
    float3 n = float3(e, 1.0 - abs(e.x) - abs(e.y));
    if (n.z < 0.0)
    {
        n.xy = (1.0 - abs(n.yx)) * float2(n.x >= 0.0 ? 1.0 : -1.0, n.y >= 0.0 ? 1.0 : -1.0);
    }
    return normalize(n);
}

float3 ToWorldDir(float3 v)
{
    return float3(dot(g_scene[8].xyz, v), dot(g_scene[9].xyz, v), dot(g_scene[10].xyz, v));
}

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

// The sky light for world direction d: the matched model sky (ADR-0030 extended, g_rtP.z; S3 of Lighting v1) or Fox's sky map.
// S3: in bad weather the model (clear air only, until the clouds reach the sky light in S6) blends toward Fox's sky map, which
// carries Fox's overcast, by g_rtP2.y; the sky the scene is lit by stays the sky that is drawn.
float3 SkyLight(float3 d)
{
    float3 sky = 0.0;
    const float4 phys = g_atmo[28];
    const float4 rc = g_cloudAmb[3];
    const float4 rc4 = g_cloudAmb[4];
    // S6's weight: Fox's day factor ([28].w; 0 at night, where the model sky is black, so the night stays as before S6)
    const float w6 = (g_rtP2.w > 0.5 && g_rtP.z > 0.5 && rc.w > 0.5 && rc4.w > 0.5) ? saturate(phys.w) : 0.0;
    if (w6 < 1.0)
    {
        if (g_rtP.z > 0.5)
        {
            float3 ours = AtmoSkyMatched(g_atmo, d);
            // S3 at night (2026-10-20, [lighting] rt_night_sky; human: "when little to no light ... looks bad at shadow"): our model
            // sky follows the sun below the horizon and goes black (the match to Fox's sky map then has nothing to scale), while
            // Fox's sky map, which Fox's own ambient is built from, holds the night sky. The rays' sky light gave way to nothing:
            // snapshot 20261020_211436 (no direct light), Fox's ambient 0.288 -> 0.013 after ours. Now it hands back to Fox's
            // sky map by Fox's day factor (g_rtP3.x), and wherever the match is not valid ([4].w).
            const float dayW = g_atmo[4].w > 0.5 ? saturate(g_rtP3.x) : 0.0;
            if (g_rtP.y > 0.5 && dayW < 1.0)
            {
                ours = lerp(FoxSky(d), ours, dayW);
            }
            sky = (g_rtP.y > 0.5 && g_rtP2.y > 0.0) ? lerp(ours, FoxSky(d), saturate(g_rtP2.y)) : ours;
        }
        else
        {
            sky = FoxSky(d);
        }
    }
    if (w6 > 0.0)
    {
        // S6 (Lighting v1): our clouds own the sky light: the clear model sky at its physical level (S1: the anchor x exposure x
        // the calibration to Fox at clear high sun; the weather does not move it), dimmed by our clouds plus their own light
        // (traced from the camera through them each frame, cloud_march_cs pass 0), as the haze does. No hand-back to Fox's
        // weather sky map.
        float3 E0[9];
        [unroll]
        for (int c = 0; c < 9; ++c)
        {
            E0[c] = g_atmo[8 + c].rgb;
        }
        // The level: physical ([28].x: S1 anchor x calibration; 2026-10-20 snapshot 20261020_211436, 17:58 cloudy, our clouds on:
        // 0.044x the matched level - calibration never measured that session, and Fox keeps its light >= 24 deg up while the
        // visible sun had set - so the near shade came out 0.046x Fox's ambient), or with g_rtP3.y (Lighting v1 is GAME-anchored)
        // the GAME level: the sky under our clouds scaled so that, straight up, it equals the match to Fox's sky map (Fox's
        // brightness in this weather and at this hour); our clouds keep its colour and its shape over the sky. Not the match's
        // gain alone: Fox's cloudy sky map is already the weather's sky, and our deck dimmed it a second time (snapshot
        // 20261020_225120, 17:58 cloudy, deck: the shade 0.015x Fox's ambient = 0.044 physical x ~0.4 the deck).
        float lvl = phys.x;
        if (g_rtP3.y > 0.5 && g_atmo[4].w > 0.5)
        {
            const float3 kL = float3(0.2126, 0.7152, 0.0722);
            const float upClouds = dot(AtmoSkyUnderClouds(E0, float3(0.0, 1.0, 0.0), rc, rc4), kL);
            const float upGame = dot(AtmoSkyMatched(g_atmo, float3(0.0, 1.0, 0.0)), kL);
            lvl = upClouds > 1e-12 && upGame > 0.0 ? upGame / upClouds : phys.x;
        }
        sky = lerp(sky, AtmoSkyUnderClouds(E0, d, rc, rc4) * lvl, w6);
    }
    return sky;
}

#ifdef S6_GUESS
// S6 without the rays (Lighting v1, 2026-10-20; [lighting] cloud_shade_ss, Global illumination not RAY TRACED): while our
// clouds draw, Fox's ambient (built from Fox's weather sky map) is re-coloured to the sky under our clouds. Per pixel the
// guess the ray-traced path uses beyond the rays' reach and in its holes, Rm = SkyLight(N) / FoxSky(N), so both GI modes light
// the shade from the same sky. Written straight into the band's blurred targets (u0 B = (0, 0, 0, 1): no bounce, sky seen
// 1; u1 R = (Rm, 1)), which the apply pass (voxel_ao_apply_ps.hlsl AMB_NF_MUL, mix 0) multiplies Fox's ambient by.
// b12: g_rtP = (0, 1, 1, 0), g_rtP2 = (1, 0, 0, 1); t0 depth, t1 Fox's G-buffer normal, t8 the clouds' ambient, t9 Fox's sky
// map, t11 the atmosphere state. UNVERIFIED-GPU (compiled; no offline runner for this pass).
[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
    if (any(id.xy >= uint2(g_size.xy)))
    {
        return;
    }
    float4 R = float4(1.0, 1.0, 1.0, 0.0);
    int2 px = clamp(int2(id.xy) * 2 + 1, int2(0, 0), int2(g_size.zw) - 1);
    if (g_depth.Load(int3(px, 0)) > 0.0)
    {
        float3 enc = g_normal.Load(int3(px, 0)).xyz;
        float2 nxy = enc.xy * 2.0 - 1.0;
        float nz = 2.0 * enc.z * enc.z - 1.0;
        float kk = 1.0 - nz * nz;
        float2 n2 = (kk * nxy) * rsqrt(max(dot(nxy, nxy) * kk, 1e-12));
        float3 N = normalize(ToWorldDir(float3(n2, nz)));
        float3 open = FoxSky(N);
        if (dot(open, 1.0) > 1e-9)
        {
            R = float4(clamp(SkyLight(N) / max(open, 1e-9), 0.1, 10.0), 1.0);
        }
    }
    g_outB[id.xy] = float4(0.0, 0.0, 0.0, 1.0);
    g_outR[id.xy] = all(R == R) ? R : float4(1.0, 1.0, 1.0, 0.0);
}
#endif

#if !defined(RTGI_SKY_SH) && !defined(S6_GUESS)
[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
    if (any(id.xy >= uint2(g_size.xy)))
    {
        return;
    }
    const bool alone = g_rtP2.x > 0.5;
    float4 B = alone ? float4(0.0, 0.0, 0.0, 1.0) : g_nfB[id.xy];
    float4 R = alone ? float4(1.0, 1.0, 1.0, 0.0) : g_nfR[id.xy];
    float4 pyr0 = float4(0.0, 0.0, 0.0, 0.0);   // the fill pyramid's mip 0: empty unless a ray result belongs here
    int2 px = clamp(int2(id.xy) * 2 + 1, int2(0, 0), int2(g_size.zw) - 1);
    float d = g_depth.Load(int3(px, 0));
    if (d > 0.0 && g_rtE.w > 0.5)
    {
        float4 proj = g_scene[21];
        float vz = proj.z / (d - proj.w);
        float2 clip = float2((px.x + 0.5) / g_size.z * 2.0 - 1.0, 1.0 - (px.y + 0.5) / g_size.w * 2.0);
        float3 v = float3((clip - g_scene[28].xy) * proj.xy * vz, vz);
        float dist = length(v);
        float3 pnow = ToWorldDir(v) + (float3(g_scene[8].w, g_scene[9].w, g_scene[10].w) - g_rtE.xyz);
        // where this point was in the frame the rays were traced for: its camera is the extra row of the positions (rt_prep_cs)
        int2 c0 = int2(id.xy);
        {
            uint hr = (uint)g_size.y;
            float4 r8 = g_rtPos[uint2(1, hr)];
            float4 r9 = g_rtPos[uint2(2, hr)];
            float4 r10 = g_rtPos[uint2(3, hr)];
            float4 pj = g_rtPos[uint2(4, hr)];
            float4 c28 = g_rtPos[uint2(5, hr)];
            float4 ce = g_rtPos[uint2(6, hr)];
            if (ce.w > 0.5 && c28.z > 0.0)
            {
                float3 dd = pnow - ce.xyz;
                float3 vv = dd.x * r8.xyz + dd.y * r9.xyz + dd.z * r10.xyz;   // world -> that frame's view (orthonormal rows)
                if (vv.z > 0.01)
                {
                    float2 cl = vv.xy / (pj.xy * vv.z) + c28.xy;
                    float2 pf = float2((cl.x * 0.5 + 0.5) * c28.z, (0.5 - cl.y * 0.5) * c28.w);
                    float2 hq = (pf - 1.0) * 0.5 + 0.5;
                    c0 = all(abs(hq) < 1e6) ? int2(floor(hq)) : c0;
                }
            }
        }
        // the same surface point in the (older) ray result: nearest stored position in a 3x3 window around it
        float tol = 0.03 + 0.01 * dist;
        float best = tol;
        int2 bq = int2(-1, -1);
        [unroll]
        for (int oy = -1; oy <= 1; ++oy)
        {
            [unroll]
            for (int ox = -1; ox <= 1; ++ox)
            {
                int2 q = c0 + int2(ox, oy);
                if (any(q < 0) || any(q >= int2(g_size.xy)))
                {
                    continue;
                }
                float4 P = g_rtPos[q];
                float e = P.w > 0.0 ? length(P.xyz - pnow) : 1e9;
                if (e < best)
                {
                    best = e;
                    bq = q;
                }
            }
        }
        float3 enc = g_normal.Load(int3(px, 0)).xyz;
        float2 nxy = enc.xy * 2.0 - 1.0;
        float nz = 2.0 * enc.z * enc.z - 1.0;
        float kk = 1.0 - nz * nz;
        float2 n2 = (kk * nxy) * rsqrt(max(dot(nxy, nxy) * kk, 1e-12));
        float3 N = normalize(ToWorldDir(float3(n2, nz)));
        bool sky = g_rtP.y > 0.5;
        float3 open = sky ? FoxSky(N) : 0.0;   // reference = Fox's own sky (its ambient is built from it)
        float3 fox = max(g_foxAmb.Load(int3(px, 0)).rgb, 0.0);
        float foxLevel = max(dot(fox, float3(0.2126, 0.7152, 0.0722)), 1e-5);
        float tk = saturate(g_rtP.w);
        bool rayDone = false;
        if (bq.x >= 0)
        {
            uint4 o = g_rt[bq];
            float2 vs = Unpack2(o.y);
            if (vs.x >= 0.0)
            {
                float vis = vs.x;
                // bounce: rays that landed on a surface this frame sees bring its light (H_rt); the share that landed out of
                // view (u) takes the voxel band's mean hit light, H_nf / (1 - T_nf)
                float2 hrg = Unpack2(o.z);
                float2 hbu = Unpack2(o.w);
                float3 Hb = float3(hrg, hbu.x) + hbu.y * B.rgb / max(1.0 - B.a, 0.1);
                if (alone)
                {
                    float seenHit = max(1.0 - vis - hbu.y, 0.0);
                    Hb = float3(hrg, hbu.x) * (seenHit > 0.06 ? min((1.0 - vis) / seenHit, 4.0) : 1.0);
                }
                Hb = all(Hb == Hb) ? max(Hb, 0.0) : B.rgb;
                float3 S = sky ? vis * SkyLight(OctDecode(Unpack2(o.x))) : 0.0;
                float3 Rn = sky ? (Hb + S) / max(open, 1e-4) : vis.xxx;
                Rn = (sky && dot(open, 1.0) < 1e-3) ? vis.xxx : Rn;
                // takeover: the factor that turns Fox's ambient here into ours (bounce + sky light through the rays)
                float3 Rt = (Hb + S) / max(fox, foxLevel * 0.02);
                Rn = (sky && tk > 0.0) ? lerp(Rn, Rt, tk) : Rn;
                float fade = max(R.a, saturate((g_rtP.x - dist) / max(g_rtP.x * 0.25, 1.0)));
                B = float4(Hb, vis);
                R = float4(clamp(Rn, 0.0, 8.0), fade);
                rayDone = true;
            }
        }
        if (!rayDone && sky && tk > 0.0 && R.a > 0.0)
        {
            // no ray result here (fast turn, moving thing): the voxel band's light (R x its reference) in the same terms
            float3 Rt = R.rgb * open / max(fox, foxLevel * 0.02);
            R.rgb = clamp(lerp(R.rgb, Rt, tk), 0.0, 8.0);
        }
        // The sky model's guess for this pixel: our sky / Fox's sky at the normal (Fox's ambient re-coloured to our sky, Fox's own
        // shadowing kept); 1 with S3 off. Relative, not an absolute floor: at night Fox's sky map is below the 1e-3 the day used,
        // which left the night edge on Fox's ambient again (human 2026-10-18); only a truly black sky (moonless, or no map) keeps
        // Fox's.
        float3 Rm = float3(1.0, 1.0, 1.0);
        if (alone && sky && g_rtP.z > 0.5 && dot(open, 1.0) > 1e-9)
        {
            Rm = clamp(SkyLight(N) / max(open, 1e-9), 0.1, 10.0);
        }
        const float fadeHere = saturate((g_rtP.x - dist) / max(g_rtP.x * 0.25, 1.0));
        // S6: where the rays fade out with distance, the rest is no longer Fox's own (weather) ambient but Fox's ambient
        // re-coloured to our clouds' sky (the guess Rm), so the far land is lit by the same sky as the near; holes likewise
        const bool s6 = alone && g_rtP2.w > 0.5;
        if (s6 && rayDone)
        {
            R = float4(lerp(Rm, R.rgb, saturate(R.a)), 1.0);
        }
        if (g_rtP2.z > 0.5)
        {
            // Hole fill from the nearest rays (one rule for every light): a pixel with a ray result stores what the rays found
            // beyond the guess, C = R / Rm (shelter, bounce), in the fill pyramid; a pixel without one is marked with a negative
            // fade and gets Rm x the nearest pixels' C in the blur (voxel_nf_blur_cs.hlsl FILL_PYRAMID), at any distance. The
            // guess alone (below) held at noon and at night but not at dusk, where the bounce outweighs the sky (human
            // 2026-10-18): what it lacks is in C, which the rays measured in this very light.
            if (rayDone)
            {
                pyr0 = float4(clamp(R.rgb / Rm, 0.0, 16.0), 1.0);
            }
            else if (alone)
            {
                R = float4(Rm, s6 ? -1.0 : -fadeHere);
            }
        }
        else
        {
            // (the switch off) S3 (our sky as the sky light): a pixel that comes from outside the last ray frame (the strip a fast
            // turn uncovers) has no ray result and no neighbour with one for the hole fill, so it showed Fox's ambient = an "S3
            // off" border while turning (human 2026-10-18). There, the guess, with the ray light's distance fade, so it lands
            // where the rays' result is. Holes inside the frame keep the neighbour fill; S3 off: unchanged.
            const bool offWindow = any(c0 < int2(-1, -1)) || any(c0 > int2(g_size.xy));
            if (!rayDone && alone && sky && g_rtP.z > 0.5 && offWindow)
            {
                R = float4(Rm, s6 ? 1.0 : fadeHere);
            }
        }
    }
    B = all(B == B) && all(abs(B) < 1e4) ? B : float4(0.0, 0.0, 0.0, 1.0);
    R = all(R == R) && all(abs(R) < 1e4) ? R : float4(1.0, 1.0, 1.0, 0.0);
    g_outB[id.xy] = B;
    g_outR[id.xy] = R;
    if (g_rtP2.z > 0.5)
    {
        g_outPyr[id.xy] = all(pyr0 == pyr0) ? pyr0 : float4(0.0, 0.0, 0.0, 0.0);
    }
}
#endif

#ifdef RTGI_SKY_SH
// RTGI v2 (mgsvcs_rtgi2.h): this resolve's own sky light (SkyLight above: the model sky, S3, S6) projected on order-2 SH, so
// the D3D12 light memory's relight lights its cells with the same sky as the shade (via rt_prep_cs.hlsl's extra row, a frame
// later). 256 directions on a Fibonacci sphere; one group. u3: [0..8] rgb, [9].x = 1 valid.
RWStructuredBuffer<float4> g_shOut : register(u3);
groupshared float3 gs_sh[64][9];

[numthreads(64, 1, 1)]
void main(uint3 id : SV_DispatchThreadID, uint gi : SV_GroupIndex)
{
    float3 acc[9];
    [unroll]
    for (int j = 0; j < 9; ++j)
    {
        acc[j] = 0.0;
    }
    const bool on = g_rtP.y > 0.5 || g_rtP.z > 0.5;
    for (uint k = 0; k < 4; ++k)
    {
        float idx = gi * 4 + k + 0.5;
        float z = 1.0 - idx * (2.0 / 256.0);
        float r = sqrt(saturate(1.0 - z * z));
        float ph = idx * 2.39996323;
        float3 d = float3(r * cos(ph), z, r * sin(ph));
        float3 E = on ? SkyLight(d) : 0.0;
        E = all(E == E) && all(abs(E) < 1e5) ? max(E, 0.0) : 0.0;
        float b[9] = { 0.282095, 0.488603 * d.y, 0.488603 * d.z, 0.488603 * d.x, 1.092548 * d.x * d.y, 1.092548 * d.y * d.z,
            0.315392 * (3.0 * d.z * d.z - 1.0), 1.092548 * d.x * d.z, 0.546274 * (d.x * d.x - d.y * d.y) };
        [unroll]
        for (int j2 = 0; j2 < 9; ++j2)
        {
            acc[j2] += E * b[j2];
        }
    }
    [unroll]
    for (int j3 = 0; j3 < 9; ++j3)
    {
        gs_sh[gi][j3] = acc[j3];
    }
    GroupMemoryBarrierWithGroupSync();
    if (gi < 9)
    {
        float3 t = 0.0;
        for (uint q = 0; q < 64; ++q)
        {
            t += gs_sh[q][gi];
        }
        g_shOut[gi] = float4(t * (4.0 * 3.14159265 / 256.0), 0.0);
    }
    if (gi == 9)
    {
        g_shOut[9] = float4(on ? 1.0 : 0.0, 0.0, 0.0, 0.0);
    }
}
#endif
