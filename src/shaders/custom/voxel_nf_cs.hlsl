// Near-field traced ambient (ADR-0039 "near traced, far Fox"; human 2026-10-10 chose options B + B2 with a slider). PER-FRAME, no
// screen-space history. Half res, one thread per pixel, run right after Fox writes its ambient (BilateralUpscale2x2).
// 6 cones (VXGI layout: one along the normal, five at 60 degrees; weights 1/4 and 3/20) march through the FINE voxel levels only
// (0.25 .. 2 m cells, never the "fat" coarse ones) for up to g_nf.x metres. Along each cone:
//   hits   -> light leaving the voxel surfaces it meets (last frame's lit grid, looked up with last frame's eye), front to back;
//   rest   -> the cone's remaining transmittance T: what goes on beyond the near field.
// Outputs (the apply pass mixes them, voxel_ao_apply_ps.hlsl AMB_NF_*):
//   u0 = (H rgb, T)      option B : ambient = H + T x Fox's ambient   (our bounce up close, Fox's light for the far part)
//   u1 = (R rgb, fade)   option B2: ambient = R x Fox's ambient, R = (H + sum T_i x sky(dir_i)) / sky(N): how much more or less
//                        light reaches this spot than an open-sky spot facing the same way (Fox's own sky map for both).
// fade: 1 near the camera, 0 where the fine levels no longer cover the pixel (Fox's ambient untouched there).
//
// t0 depth, t1 Fox G-buffer normal, t5 density (3D, stacked), t6 lit grid of last frame, t9 Fox's sky map; s0 linear clamp;
// b2 cPSScene (deferred style), b10 Fox's cPSObject at its sky pass, b12 (x reach m, y fade start m, z fade end m, w sky map ok;
// prev eye xyz, w lit grid ok), b13 sizes.
#include "voxel_gi.hlsli"
#include "voxel_trace.hlsli"
#include "voxel_rad.hlsli"

#define NF_MAX_LEVEL 3
// Calibration knobs (ADR-0040 U2c, scored offline with tests/emu/nf_emu.cpp + tools/nf_compare.py against the reference).
// Calibrated 2026-10-11 on 4 snapshots (2 tuning, 2 held out): R error 1.37 -> 0.47 on the held-out pair.
#ifndef NF_ABSORB
#define NF_ABSORB 1.0      // absorption per metre of full density (was 3.0)
#endif
#ifndef NF_START
#define NF_START 3.0       // how many cells of the surface's own level the cone starts away from it (was 1.0)
#endif
#ifndef NF_DCUT
#define NF_DCUT 0.3        // density below this counts as empty (the density volume is dilated around surfaces; was 0)
#endif
#ifndef NF_TILT
#define NF_TILT 0.5        // cos of the side cones' angle from the normal (0.5 = 60 degrees)
#endif
#ifndef NF_CELLK
#define NF_CELLK 0.3       // a cone reads levels whose cell is at most this x the distance travelled
#endif
#ifndef NF_GEO_NORMAL
#define NF_GEO_NORMAL 2    // cone frame: 0 Fox's normal (blotchy: normal-map relief steers the cones), 1 from depth (bad on grass), 2 Fox's normal averaged over 5x5 (default: 3x smoother, same accuracy)
#endif
#ifndef NF_HIT_GAIN
#define NF_HIT_GAIN 0.75   // scale on the light brought back from hit voxels (was 1.0; lit voxels read too bright: open)
#endif

cbuffer cPSScene : register(b2)
{
    float4 g_scene[30];
};
cbuffer cSkyObject : register(b10)
{
    float4 g_skyObj[13];   // [9].zw sky map rect scale
};
cbuffer cMgsvcsNf : register(b12)
{
    float4 g_nf;    // x reach (m), y fade start (m from camera), z fade end, w sky map valid
    float4 g_nf2;   // xyz eye of the lit grid (last frame), w lit grid valid
    float4 g_nf3;   // x = 1: the sky light reads the model sky (atmosphere, t11) instead of Fox's sky map
};
#include "atmo_sky.hlsli"
StructuredBuffer<float4> g_atmo : register(t11);   // atmosphere state (atmo_sky_cs.hlsl)
cbuffer cMgsvcsGi : register(b13)
{
    float4 g_size;   // x,y half-res size, z,w full-res size
};

Texture2D<float> g_depth : register(t0);
Texture2D g_normal : register(t1);
Texture3D<float> g_dens : register(t5);
ByteAddressBuffer g_lit : register(t6);
Texture2D g_skyMap : register(t9);
SamplerState g_lin : register(s0);
RWTexture2D<float4> g_outB : register(u0);
RWTexture2D<float4> g_outR : register(u1);

static const float kPi = 3.14159265;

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

// The sky light for world direction d: the matched model sky (ADR-0030 extended) or Fox's sky map.
float3 SkyLight(float3 d)
{
    return g_nf3.x > 0.5 ? AtmoSkyMatched(g_atmo, d) : FoxSky(d);
}

// One cone: returns hits (rgb) and the remaining transmittance (a).
float4 Cone(float3 eye, float3 p0, float3 dir, float reach, float startT)
{
    float T = 1.0;
    float3 L = 0.0;
    float t = startT;   // one cell of the finest level at the surface: far pixels (1 - 2 m cells) do not hit their own voxel
    [loop]
    for (int s = 0; s < 32 && t < reach && T > 0.03; ++s)
    {
        float stepLen;
        bool inside;
        int lv;
        // cells no wider than ~0.3 x the distance travelled: the sample never reaches back into the start surface's own cell
        float d = VgSampleMax(g_dens, g_lin, eye, p0 + dir * t, t * NF_CELLK, NF_MAX_LEVEL, stepLen, inside, lv);
        if (!inside)
        {
            break;   // beyond the fine levels: the far field (Fox) takes over
        }
        d = saturate((d - NF_DCUT) / max(1.0 - NF_DCUT, 1e-3));
        float a = 1.0 - exp(-NF_ABSORB * d * stepLen);
        if (a > 1e-3)
        {
            if (g_nf2.w > 0.5)
            {
                L += NF_HIT_GAIN * T * a * VrLitSmooth(g_lit, g_nf2.xyz, p0 + dir * t, lv).rgb;
            }
            T *= 1.0 - a;
        }
        t += stepLen;
    }
    return float4(L, T);
}

float3 NfViewPos(int2 q)
{
    q = clamp(q, int2(0, 0), int2(g_size.zw) - 1);
    float dq = g_depth.Load(int3(q, 0));
    float4 proj = g_scene[21];
    float vzq = proj.z / (max(dq, 1e-9) - proj.w);
    float2 cq = float2((q.x + 0.5) / g_size.z * 2.0 - 1.0, 1.0 - (q.y + 0.5) / g_size.w * 2.0);
    return float3((cq - g_scene[28].xy) * proj.xy * vzq, vzq);
}

[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
    if (any(id.xy >= uint2(g_size.xy)))
    {
        return;
    }
    int2 px = clamp(int2(id.xy) * 2 + 1, int2(0, 0), int2(g_size.zw) - 1);
    float d = g_depth.Load(int3(px, 0));
    float4 outB = float4(0.0, 0.0, 0.0, 1.0);
    float4 outR = float4(1.0, 1.0, 1.0, 0.0);
    if (d > 0.0)
    {
        float4 proj = g_scene[21];
        float vz = proj.z / (d - proj.w);
        float2 clip = float2((px.x + 0.5) / g_size.z * 2.0 - 1.0, 1.0 - (px.y + 0.5) / g_size.w * 2.0);
        float3 v = float3((clip - g_scene[28].xy) * proj.xy * vz, vz);
        float3 world = float3(dot(g_scene[8].xyz, v) + g_scene[8].w, dot(g_scene[9].xyz, v) + g_scene[9].w,
            dot(g_scene[10].xyz, v) + g_scene[10].w);
        float3 eye = g_scene[20].xyz;
        float dist = length(v);
        float fade = saturate((g_nf.z - dist) / max(g_nf.z - g_nf.y, 1.0));
        if (fade > 0.0)
        {
            float3 enc = g_normal.Load(int3(px, 0)).xyz;
            float2 nxy = enc.xy * 2.0 - 1.0;
            float nz = 2.0 * enc.z * enc.z - 1.0;
            float k = 1.0 - nz * nz;
            float2 n2 = (k * nxy) * rsqrt(max(dot(nxy, nxy) * k, 1e-12));
            float3 nv = float3(n2, nz);
            float3 N = normalize(float3(dot(g_scene[8].xyz, nv), dot(g_scene[9].xyz, nv), dot(g_scene[10].xyz, nv)));
            float3 Nc = N;   // cone frame
#if NF_GEO_NORMAL == 2
            {
                // Fox's normal averaged over 5x5 full-res pixels of the same surface (depth within 2 %): keeps each object's
                // orientation (grass up, walls sideways) but drops the normal-map relief that made the cones blotchy
                float3 acc = 0.0;
                [unroll]
                for (int oy = -2; oy <= 2; ++oy)
                {
                    [unroll]
                    for (int ox = -2; ox <= 2; ++ox)
                    {
                        int2 q = clamp(px + int2(ox, oy) * 2, int2(0, 0), int2(g_size.zw) - 1);
                        float dq = g_depth.Load(int3(q, 0));
                        if (abs(dq - d) <= d * 0.02)
                        {
                            float3 e = g_normal.Load(int3(q, 0)).xyz;
                            float2 qxy = e.xy * 2.0 - 1.0;
                            float qz = 2.0 * e.z * e.z - 1.0;
                            float qk = 1.0 - qz * qz;
                            acc += float3((qk * qxy) * rsqrt(max(dot(qxy, qxy) * qk, 1e-12)), qz);
                        }
                    }
                }
                float al = length(acc);
                float3 sv = al > 1e-6 ? acc / al : nv;
                Nc = normalize(float3(dot(g_scene[8].xyz, sv), dot(g_scene[9].xyz, sv), dot(g_scene[10].xyz, sv)));
            }
#elif NF_GEO_NORMAL
            {
                // the side with the smaller depth step, so silhouettes do not bend it (as tools/ref_prepare.py)
                float3 c0 = v;
                float3 dxp = NfViewPos(px + int2(1, 0)) - c0, dxm = c0 - NfViewPos(px - int2(1, 0));
                float3 dyp = NfViewPos(px + int2(0, 1)) - c0, dym = c0 - NfViewPos(px - int2(0, 1));
                float3 ddx = abs(dxp.z) < abs(dxm.z) ? dxp : dxm;
                float3 ddy = abs(dyp.z) < abs(dym.z) ? dyp : dym;
                float3 gv = cross(ddx, ddy);
                float gl = length(gv);
                if (gl > 1e-12)
                {
                    gv /= gl;
                    gv = dot(gv, nv) < 0.0 ? -gv : gv;   // same side as the shading normal
                    Nc = normalize(float3(dot(g_scene[8].xyz, gv), dot(g_scene[9].xyz, gv), dot(g_scene[10].xyz, gv)));
                }
            }
#endif
            float3 up = abs(Nc.y) < 0.95 ? float3(0.0, 1.0, 0.0) : float3(1.0, 0.0, 0.0);
            float3 Tg = normalize(cross(up, Nc));
            float3 Bg = cross(Nc, Tg);
            float cellHere = VgCellAt(eye, world);
            float3 p0 = world + Nc * (cellHere * 0.75 * NF_START);   // leave the surface's own voxel
            float reach = max(g_nf.x, 1.0);
            bool sky = g_nf.w > 0.5;
            float3 H = 0.0;
            float T = 0.0;
            float3 S = 0.0;
            [unroll]
            for (int i = 0; i < 6; ++i)
            {
                float phi = (i - 1) * (2.0 * kPi / 5.0);
                float3 dir = i == 0 ? Nc : normalize(Nc * NF_TILT + (Tg * cos(phi) + Bg * sin(phi)) * sqrt(1.0 - NF_TILT * NF_TILT));
                float w = i == 0 ? 0.25 : 0.15;
                float4 c = Cone(eye, p0, dir, reach, cellHere * NF_START);
                H += w * c.rgb;
                T += w * c.a;
                if (sky)
                {
                    S += w * c.a * SkyLight(dir);
                }
            }
            outB = float4(H, T);
            // the reference stays Fox's own sky: Fox's ambient is built from it, so the ratio carries the new sky's shape
            float3 open = sky ? FoxSky(Nc) : 0.0;   // same frame as the cones (Fox's own ambient keeps the normal-map detail)
            // ratio per channel where the open-sky light is measurable; otherwise plain visibility
            float3 R = sky ? (H + S) / max(open, 1e-4) : T.xxx;
            R = (sky && dot(open, 1.0) < 1e-3) ? T.xxx : R;
            outR = float4(clamp(R, 0.0, 3.0), fade);
        }
    }
    outB = all(outB == outB) && all(abs(outB) < 1e4) ? outB : float4(0.0, 0.0, 0.0, 1.0);   // never NaN / Inf
    outR = all(outR == outR) && all(abs(outR) < 1e4) ? outR : float4(1.0, 1.0, 1.0, 0.0);
    g_outB[id.xy] = outB;
    g_outR[id.xy] = outR;
}
