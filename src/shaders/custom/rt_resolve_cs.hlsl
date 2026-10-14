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
// y sky map valid, zw unused), b13 sizes (x,y half res, z,w full res). u0 = B out, u1 = R out (the blur reads these).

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
    float4 g_rtP2;  // x 1 = stand-alone (no near-field inputs, ADR-0044 B1), yzw unused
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
Texture2D<float4> g_foxAmb : register(t6);   // Fox's ambient light (the light buffer right after its ambient upsample)   // atmosphere state (atmo_sky_cs.hlsl): the matched model sky
SamplerState g_lin : register(s0);
RWTexture2D<float4> g_outB : register(u0);
RWTexture2D<float4> g_outR : register(u1);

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

// The sky light for world direction d: the matched model sky (ADR-0030 extended, g_rtP.z) or Fox's sky map.
float3 SkyLight(float3 d)
{
    return g_rtP.z > 0.5 ? AtmoSkyMatched(g_atmo, d) : FoxSky(d);
}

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
    }
    B = all(B == B) && all(abs(B) < 1e4) ? B : float4(0.0, 0.0, 0.0, 1.0);
    R = all(R == R) && all(abs(R) < 1e4) ? R : float4(1.0, 1.0, 1.0, 0.0);
    g_outB[id.xy] = B;
    g_outR[id.xy] = R;
}
