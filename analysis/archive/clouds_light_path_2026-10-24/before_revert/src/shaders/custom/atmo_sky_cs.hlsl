// Atmosphere sky model (ADR-0030 extended, stage 3): the Hillaire 2020 sky, computed every frame at Fox's ambient upsample (where
// the near-field pass runs), in five small passes chosen by ATMO_PASS:
//   0 SUN    1 thread : the world direction to the sun / moon (the copy of the last sun pass's cPSLight is in that frame's view
//                       space: turned with that frame's camera rows, then this frame's rows are kept) -> state [0]; rows [1..3];
//                       world state S0 (log only): Fox's raw light colour + exposure -> [17], cPSScene fog rows 24..27 -> [18..21]
//   1 TRANS  256 x 64 : transmittance to the top of the atmosphere
//   2 MS     32 x 32  : multiple scattering (paper section 5.5: second order, then the 1 / (1 - f_ms) geometric series)
//   3 VIEW   192 x 108: sky view (single scattering of the sun + multiple scattering), camera ATMO_CAM_H above the ground;
//                       with ATMO_SV_CLOUD_SUN the clouds' own copy, lit by [26] ([clouds] light_path)
//   4 MATCH  128 thr  : the model's sky as order-2 SH, cosine-convolved (/ pi: the same quantity as Fox's sky map) -> state
//                       [8..16]; the per-channel gain that makes it equal to Fox's sky map over the upper hemisphere, smoothed
//                       over frames -> [4]; Fox's and the model's levels -> [5], [6]; S1 brightness anchor -> [22] (held, now,
//                       updated this frame, valid); sky share of the light on open ground (M3) -> [23]; the physical sky's
//                       calibration to Fox's at clear, high sun -> [24] (held, now, correction in use, valid); the anchor
//                       against Fox's light direction and against the visible sky's sun -> [27] (log); the calibration
//                       measured at night -> [35] (log)
// The sun the model is lit by ([25], pass 0): Fox's light direction, or with [lighting] true_sun the visible sky's sun ([26],
// from Fox's sky draw). Fox keeps its light (the shadows) at least ~24 deg up and dims / reddens it by the clock, while its sky's
// sun goes down to the horizon; the sky view, the SH sky light, the anchor and the clouds' light follow [25]; what must agree
// with Fox's shading (M3's sun on the ground, cloud shadows) keeps [0].
// Media (b0): Rayleigh, Mie (haze; the atmosphere state thickens it with the weather), ozone; ground albedo 0.3.
// b0 settings, b2 cPSScene (this frame), b3 copy of the last sun pass's cPSLight, b10 Fox's sky object (sky map rect);
// b4 copy of Fox's sky draw cPSMaterial (its sun: [3]);
// t0 transmittance, t1 multiple scattering, t2 sky view, t9 Fox's sky map; s0 linear clamp; u0 state (structured float4 x 28),
// u1 the LUT this pass writes.
#include "atmo_sky.hlsli"

#ifndef ATMO_PASS
#define ATMO_PASS 0
#endif

cbuffer cAtmo : register(b0)
{
    float4 g_media;   // x Mie scale (haze), y Mie absorption share, z Rayleigh scale, w ozone scale
    float4 g_mieTint; // rgb Mie absorption tint (sand: absorbs blue), w Mie anisotropy g
    float4 g_flags;   // x sun light copy valid, y match blend per frame (0..1), z sky map valid, w physical colour (0 = Fox's
                      // colour per channel, 1 = the model's colour, matched in brightness only)
    float4 g_more;    // x sun-to-sky balance (0 = the sky matched to Fox's sky map, 1 = the model's sky for the sun's real
                      // strength: Fox's sun at the ground / the model's transmittance), y correction factor on that,
                      // z S1 anchor mode (bit 0: this frame may update the held anchor; bit 1: the physical level uses it;
                      // bit 2: the physical level uses the held calibration to Fox's sky),
                      // w the anchor's smoothing share this frame (1 - exp(-dt / 10 s))
    float4 g_sun2;    // x 1 = the model is lit by the visible sky's sun ([lighting] true_sun), y 1 = b4 holds a fresh copy of
                      // Fox's sky constants, z 1 = the weather is steady (no fade), w 1 = steady and clear
    float4 g_sun3;    // x Fox's light is the sun (0 at its night bounds 06:04:33 / 18:14:13 .. 1 a quarter hour inside the day),
                      // y sin of the lowest sun the model is lit by while it is ([lighting] sun_floor, 4 deg); zw unused
};
cbuffer cSkyMat : register(b4)
{
    float4 g_skyMat[8];   // Fox's sky draw cPSMaterial (a frame old): [3].xyz world direction toward its sun, w its intensity
};
cbuffer cPSScene : register(b2)
{
    float4 g_scene[30];
};
cbuffer cPSLight : register(b3)
{
    float4 g_light[9];
};
cbuffer cSkyObject : register(b10)
{
    float4 g_skyObj[13];
};

Texture2D<float4> g_trans : register(t0);
Texture2D<float4> g_ms : register(t1);
Texture2D<float4> g_view : register(t2);
Texture2D<float4> g_skyMap : register(t9);
SamplerState g_lin : register(s0);
RWStructuredBuffer<float4> g_state : register(u0);
RWTexture2D<float4> g_out : register(u1);

// ---- media ----
void Medium(float h, out float3 scatR, out float scatM, out float3 ext)
{
    float dr = exp(-h / 8.0);
    float dm = exp(-h / 1.2);
    float doz = max(0.0, 1.0 - abs(h - 25.0) / 15.0);
    scatR = float3(5.802, 13.558, 33.1) * 1e-3 * g_media.z * dr;
    float mieS = 3.996e-3 * g_media.x * dm;
    float3 mieA = 4.40e-3 * g_media.x * g_media.y * dm * g_mieTint.rgb;
    scatM = mieS;
    ext = scatR + mieS + mieA + float3(0.650, 1.881, 0.085) * 1e-3 * g_media.w * doz;
}

float RayToSphere(float3 o, float3 d, float R)   // distance to the sphere of radius R around the planet centre, -1 = miss
{
    float b = dot(o, d);
    float c = dot(o, o) - R * R;
    float disc = b * b - c;
    if (disc < 0.0)
    {
        return -1.0;
    }
    float s = sqrt(disc);
    float t0 = -b - s;
    float t1 = -b + s;
    return t0 > 0.0 ? t0 : (t1 > 0.0 ? t1 : -1.0);
}

float3 Trans(float r, float mu)
{
    return g_trans.SampleLevel(g_lin, AtmoTransUv(r, mu), 0).rgb;
}

float3 MultiScat(float r, float muS)
{
    float2 uv = float2(saturate(muS * 0.5 + 0.5), saturate((r - kAtmoRg) / (kAtmoRt - kAtmoRg)));
    return g_ms.SampleLevel(g_lin, uv, 0).rgb;
}

float PhaseR(float c)
{
    return 3.0 / (16.0 * kAtmoPi) * (1.0 + c * c);
}

float PhaseM(float c, float g)   // Cornette-Shanks
{
    float g2 = g * g;
    return 3.0 / (8.0 * kAtmoPi) * ((1.0 - g2) * (1.0 + c * c)) / ((2.0 + g2) * pow(max(1.0 + g2 - 2.0 * g * c, 1e-4), 1.5));
}

// Fox's sky map in world direction d (as voxel_nf_cs.hlsl FoxSky, with this frame's camera rows)
float3 FoxSkyW(float3 d)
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

#if ATMO_PASS == 4
groupshared float3 gs_sh[128][9];
groupshared float3 gs_fox[128];
groupshared float3 gs_ours[128];
#endif

[numthreads(ATMO_PASS == 0 ? 1 : (ATMO_PASS == 4 ? 128 : 8), ATMO_PASS == 0 || ATMO_PASS == 4 ? 1 : 8, 1)]
void main(uint3 id : SV_DispatchThreadID, uint gi : SV_GroupIndex)
{
#if ATMO_PASS == 0
    float4 s = float4(0.0, 1.0, 0.0, 0.0);
    if (g_flags.x > 0.5 && g_state[7].x > 0.5)
    {
        float3 Lv = g_light[0].xyz;
        float3 Lw = float3(dot(g_state[1].xyz, Lv), dot(g_state[2].xyz, Lv), dot(g_state[3].xyz, Lv));
        float l = length(Lw);
        s = l > 1e-4 ? float4(Lw / l, 1.0) : s;
    }
    g_state[0] = s;
    // the visible sky's sun ([26], always: the log compares both) and the sun the model is lit by ([25]: that one with
    // g_sun2.x, w = 2; else the light's, so with the switch off nothing changes). Log 2026-10-18: at 17.8 h Fox's light is still
    // 25 deg up with 1/12 of its noon light, deep orange; capture twilight AFR: the sky's sun at 10.5 deg.
    float4 skySun = float4(0.0, 0.0, 0.0, 0.0);
    if (g_sun2.y > 0.5)
    {
        float ls = length(g_skyMat[3].xyz);
        skySun = ls > 1e-4 ? float4(g_skyMat[3].xyz / ls, 1.0) : skySun;
    }
    g_state[26] = skySun;
    // While Fox's light is the sun the model's sun stays at least g_sun3.y high (4 deg): Fox keeps its day light until 18:14 with
    // the visible sun already ~3.5 deg down, and that light (its colour 1.95 / 0.80 / 0.13 at 17.8 h, its strength) is our air's
    // at a ~4 deg sun; below it our air turns the light red (-1.6 deg: 4.5 / 0.07 / 0, test 2026-10-19) and the model sky goes
    // dark under Fox's still-lit day. The azimuth stays the visible sun's; at night (g_sun3.x = 0) no floor. The floor is full a
    // few minutes inside Fox's day (x4), so the colour ramp (day factor, 15 min) fades to Fox's own colour, never to a red one.
    float4 useSun = s;
    if (g_sun2.x > 0.5 && skySun.w > 0.5)
    {
        float3 v = skySun.xyz;
        float y = lerp(v.y, max(v.y, g_sun3.y), saturate(g_sun3.x * 4.0));
        if (y > v.y)
        {
            float2 h = v.xz;
            float hl = length(h);
            h = hl > 1e-5 ? h / hl : float2(1.0, 0.0);
            float c = sqrt(saturate(1.0 - y * y));
            v = float3(h.x * c, y, h.y * c);
        }
        useSun = float4(v, 2.0);
    }
    g_state[25] = useSun;
    g_state[1] = g_scene[8];
    g_state[2] = g_scene[9];
    g_state[3] = g_scene[10];
    g_state[7] = float4(1.0, 0.0, 0.0, 0.0);
    // world state S0 (ADR-0044 amendment 2026-10-17), read back for the log only: Fox's raw light colour (cPSLight[1], before
    // exposure) + exposure (cPSScene[23].z), and the scene's fog rows [24..27] (fogParam x3, fog colour)
    g_state[17] = g_flags.x > 0.5 ? float4(g_light[1].xyz, g_scene[23].z) : float4(0.0, 0.0, 0.0, g_scene[23].z);
    g_state[18] = g_scene[24];
    g_state[19] = g_scene[25];
    g_state[20] = g_scene[26];
    g_state[21] = g_scene[27];
#elif ATMO_PASS == 1
    if (id.x >= ATMO_TRANS_W || id.y >= ATMO_TRANS_H)
    {
        return;
    }
    float2 uv = (float2(id.xy) + 0.5) / float2(ATMO_TRANS_W, ATMO_TRANS_H);
    float H = sqrt(kAtmoRt * kAtmoRt - kAtmoRg * kAtmoRg);
    float rho = H * uv.y;
    float r = sqrt(rho * rho + kAtmoRg * kAtmoRg);
    float dmin = kAtmoRt - r;
    float dmax = rho + H;
    float d = dmin + uv.x * (dmax - dmin);
    float mu = d < 1e-4 ? 1.0 : clamp((H * H - rho * rho - d * d) / (2.0 * r * d), -1.0, 1.0);
    float3 o = float3(0.0, r, 0.0);
    float3 dir = float3(sqrt(max(1.0 - mu * mu, 0.0)), mu, 0.0);
    float len = RayToSphere(o, dir, kAtmoRt);
    float3 depth = 0.0;
    const int N = 40;
    float dt = max(len, 0.0) / N;
    for (int i = 0; i < N; ++i)
    {
        float3 p = o + dir * ((i + 0.5) * dt);
        float3 sr, ext;
        float sm;
        Medium(length(p) - kAtmoRg, sr, sm, ext);
        depth += ext * dt;
    }
    g_out[id.xy] = float4(exp(-depth), 1.0);
#elif ATMO_PASS == 2
    if (id.x >= ATMO_MS_N || id.y >= ATMO_MS_N)
    {
        return;
    }
    float2 uv = (float2(id.xy) + 0.5) / ATMO_MS_N;
    float muS = uv.x * 2.0 - 1.0;
    float r = kAtmoRg + uv.y * (kAtmoRt - kAtmoRg);
    float3 o = float3(0.0, r, 0.0);
    float3 sunDir = float3(sqrt(max(1.0 - muS * muS, 0.0)), muS, 0.0);
    float3 L2 = 0.0;
    float3 Fms = 0.0;
    const int ND = 8;
    for (int a = 0; a < ND; ++a)
    {
        for (int b = 0; b < ND; ++b)
        {
            // uniform directions over the sphere
            float cz = 1.0 - 2.0 * (a + 0.5) / ND;
            float ph = 2.0 * kAtmoPi * (b + 0.5) / ND;
            float sz = sqrt(max(1.0 - cz * cz, 0.0));
            float3 dir = float3(sz * cos(ph), cz, sz * sin(ph));
            float tTop = RayToSphere(o, dir, kAtmoRt);
            float tGround = RayToSphere(o, dir, kAtmoRg);
            float len = tGround > 0.0 ? tGround : max(tTop, 0.0);
            const int N = 20;
            float dt = len / N;
            float3 T = 1.0;
            float3 Ls = 0.0;
            float3 fs = 0.0;
            for (int i = 0; i < N; ++i)
            {
                float3 p = o + dir * ((i + 0.5) * dt);
                float h = length(p);
                float3 up = p / h;
                float3 sr, ext;
                float sm;
                Medium(h - kAtmoRg, sr, sm, ext);
                float3 scat = sr + sm;
                float3 Tstep = exp(-ext * dt);
                float3 Tsun = Trans(h, dot(up, sunDir));
                float earthShadow = RayToSphere(p, sunDir, kAtmoRg) > 0.0 ? 0.0 : 1.0;
                float3 S = scat * Tsun * earthShadow / (4.0 * kAtmoPi);   // isotropic phase
                float3 Sint = (S - S * Tstep) / max(ext, 1e-6);
                Ls += T * Sint;
                float3 fint = (scat - scat * Tstep) / max(ext, 1e-6);
                fs += T * fint;
                T *= Tstep;
            }
            if (tGround > 0.0)
            {
                float3 pg = o + dir * tGround;
                float3 ng = normalize(pg);
                Ls += T * Trans(kAtmoRg + 1e-3, dot(ng, sunDir)) * saturate(dot(ng, sunDir)) * 0.3 / kAtmoPi;
            }
            L2 += Ls;
            Fms += fs;
        }
    }
    L2 /= (ND * ND);
    Fms /= (ND * ND);
    g_out[id.xy] = float4(L2 / max(1.0 - Fms, 1e-3), 1.0);
#elif ATMO_PASS == 3
    if (id.x >= ATMO_SV_W || id.y >= ATMO_SV_H)
    {
        return;
    }
    float2 uv = (float2(id.xy) + 0.5) / float2(ATMO_SV_W, ATMO_SV_H);
    float r = kAtmoRg + ATMO_CAM_H;
    float vHorizon = sqrt(max(r * r - kAtmoRg * kAtmoRg, 0.0));
    float beta = acos(clamp(vHorizon / r, -1.0, 1.0));
    float zha = kAtmoPi - beta;
    float vz;
    if (uv.y < 0.5)
    {
        float c = 1.0 - 2.0 * uv.y;
        c = 1.0 - c * c;
        vz = zha * c;
    }
    else
    {
        float c = uv.y * 2.0 - 1.0;
        vz = zha + beta * c * c;
    }
    float az = uv.x * 2.0 * kAtmoPi;
#ifdef ATMO_SV_CLOUD_SUN
    // the clouds' own sky view ([clouds] light_path, ADR-0044 amendment 2026-10-23; written to its own target): lit by the
    // visible sky's sun [26] without the land's 4 deg floor (the moon at night), [25] while Fox's sky constants are missing
    float4 sunS = g_state[26].w > 0.5 ? g_state[26] : g_state[25];
#else
    float4 sunS = g_state[25];   // the sun the model is lit by (pass 0)
#endif
    float3 sunW = normalize(sunS.xyz);
    // local frame: y up; the sun's azimuth is +x, the view direction is rotated by az from it
    float sunEl = asin(clamp(sunW.y, -1.0, 1.0));
    float3 sunDir = float3(cos(sunEl), sin(sunEl), 0.0);
    float3 dir = float3(sin(vz) * cos(az), cos(vz), sin(vz) * sin(az));
    float3 o = float3(0.0, r, 0.0);
    float tTop = RayToSphere(o, dir, kAtmoRt);
    float tGround = RayToSphere(o, dir, kAtmoRg);
    float len = tGround > 0.0 ? tGround : max(tTop, 0.0);
    len = min(len, 400.0);
    const int N = 32;
    float3 T = 1.0;
    float3 L = 0.0;
    float cosT = dot(dir, sunDir);
    float pr = PhaseR(cosT);
    float pm = PhaseM(cosT, g_mieTint.w);
    float tPrev = 0.0;
    for (int i = 0; i < N; ++i)
    {
        float t1 = len * ((i + 1.0) / N) * ((i + 1.0) / N);   // denser near the camera
        float dt = t1 - tPrev;
        float3 p = o + dir * (tPrev + 0.5 * dt);
        tPrev = t1;
        float h = length(p);
        float3 up = p / h;
        float3 sr, ext;
        float sm;
        Medium(h - kAtmoRg, sr, sm, ext);
        float muS = dot(up, sunDir);
        float3 Tsun = Trans(h, muS);
        float earthShadow = RayToSphere(p, sunDir, kAtmoRg) > 0.0 ? 0.0 : 1.0;
        float3 S = (sr * pr + sm * pm) * Tsun * earthShadow + (sr + sm) * MultiScat(h, muS);
        float3 Tstep = exp(-ext * dt);
        L += T * (S - S * Tstep) / max(ext, 1e-6);
        T *= Tstep;
    }
    g_out[id.xy] = float4(L, 1.0);
#elif ATMO_PASS == 4
    // 128 directions over the sphere (Fibonacci): project the model's radiance onto order-2 SH, convolve with the cosine lobe
    // (bands x pi, 2pi/3, pi/4) and divide by pi: the light a surface facing d receives / pi, the same quantity as Fox's sky map.
    // Below the horizon: the sky mirrored x the ground albedo (0.3), a stand-in for light bounced off the ground.
    float k = gi + 0.5;
    float cz = 1.0 - 2.0 * k / 128.0;
    float ph = k * 2.39996323;
    float sz = sqrt(max(1.0 - cz * cz, 0.0));
    float3 d = float3(sz * cos(ph), cz, sz * sin(ph));
    float3 sunW = g_state[25].xyz;   // as pass 3 (the sky view is built around it)
    float3 L = d.y >= 0.0 ? AtmoSkyLut(g_view, g_lin, d, sunW) : 0.3 * AtmoSkyLut(g_view, g_lin, float3(d.x, -d.y, d.z), sunW);
    float b9[9];
    AtmoSh9(d, b9);
    [unroll]
    for (int c = 0; c < 9; ++c)
    {
        gs_sh[gi][c] = L * b9[c] * (4.0 * kAtmoPi / 128.0);
    }
    GroupMemoryBarrierWithGroupSync();
    for (uint stride = 64; stride > 0; stride >>= 1)
    {
        if (gi < stride)
        {
            [unroll]
            for (int c2 = 0; c2 < 9; ++c2)
            {
                gs_sh[gi][c2] += gs_sh[gi + stride][c2];
            }
        }
        GroupMemoryBarrierWithGroupSync();
    }
    // cosine convolution / pi
    float3 E[9];
    [unroll]
    for (int c3 = 0; c3 < 9; ++c3)
    {
        float band = c3 == 0 ? 1.0 : (c3 < 4 ? 2.0 / 3.0 : 0.25);
        E[c3] = gs_sh[0][c3] * band;
    }
    // match against Fox's sky map over the upper hemisphere (cosine weighted)
    float3 ours = AtmoShEval(E, d);
    float3 fox = (g_flags.z > 0.5 && d.y > 0.0) ? FoxSkyW(d) : 0.0;
    float w = max(d.y, 0.0);
    GroupMemoryBarrierWithGroupSync();
    gs_fox[gi] = fox * w;
    gs_ours[gi] = ours * w;
    GroupMemoryBarrierWithGroupSync();
    for (uint stride2 = 64; stride2 > 0; stride2 >>= 1)
    {
        if (gi < stride2)
        {
            gs_fox[gi] += gs_fox[gi + stride2];
            gs_ours[gi] += gs_ours[gi + stride2];
        }
        GroupMemoryBarrierWithGroupSync();
    }
    if (gi == 0)
    {
        float3 f = gs_fox[0];
        float3 o2 = gs_ours[0];
        float3 gainRgb = (g_flags.z > 0.5 && all(o2 > 1e-8)) ? f / o2 : 0.0;
        float lumO = dot(o2, float3(0.2126, 0.7152, 0.0722));
        float gainLum = (g_flags.z > 0.5 && lumO > 1e-8) ? dot(f, float3(0.2126, 0.7152, 0.0722)) / lumO : 0.0;
        float3 gain = lerp(gainRgb, gainLum.xxx, saturate(g_flags.w));
        const float3 kLum = float3(0.2126, 0.7152, 0.0722);
        // S1 brightness anchor (ADR-0044; world_state_research 4.2 k_anchor): Fox's sun above the air = its raw light (before
        // exposure) / the model's transmittance toward it. Updated on clear, steady daytime frames with the sun above 15 deg
        // (bit 0 of g_more.z from the CPU, plus the elevation here), smoothed (g_more.w), held otherwise: Fox dims its own sun
        // ~10x in rain (probe run 2026-10-18), and our clouds will dim it physically (S4-S6), so a live value would dim twice.
        uint aMode = (uint)(g_more.z + 0.5);
        // the transmittance toward the sun the model is lit by: with the visible sun the anchor no longer drifts with the clock
        // (against Fox's clamped light it fell 26 800 -> 2 300 from noon to 17.8 h, log 2026-10-18)
        float muS = max(g_state[25].y, 0.02);
        float3 Ts = Trans(kAtmoRg + ATMO_CAM_H, muS);
        float lumRaw = g_flags.x > 0.5 ? dot(g_light[1].xyz, kLum) : 0.0;
        float kNow = lumRaw / max(dot(Ts, kLum), 0.01);
        float4 anc = g_state[22];
        // Only the sun is taken: its raw light is ~1e4 (clear noon ~2.7e4 above the air), the moon ~5, and right after a level
        // load one stray value of ~0.1 was once taken as the first measurement (test 2026-10-18: 40 s to recover). A value more
        // than 4x off the held one replaces it at once (a bad first value, or a new level), smaller differences are smoothed.
        bool upd = (aMode & 1u) != 0u && lumRaw > 100.0 && kNow == kNow && kNow > 0.0 && kNow < 1e12 && g_state[25].y > 0.26;
        if (upd)
        {
            float r = anc.w > 0.5 ? kNow / max(anc.x, 1e-12) : 0.0;
            anc.x = (r > 0.25 && r < 4.0) ? lerp(anc.x, kNow, saturate(g_more.w)) : kNow;
            anc.w = 1.0;
        }
        anc.y = kNow;
        anc.z = upd ? 1.0 : 0.0;
        g_state[22] = anc;
        // [27], log: the anchor against Fox's light direction and against the visible sky's sun, with both heights (sin); the one
        // that stays constant over a clear day is the right sun for the model
        float kLight = lumRaw / max(dot(Trans(kAtmoRg + ATMO_CAM_H, max(g_state[0].y, 0.02)), kLum), 0.01);
        float4 sky26 = g_state[26];
        float kSky = sky26.w > 0.5 ? lumRaw / max(dot(Trans(kAtmoRg + ATMO_CAM_H, max(sky26.y, 0.02)), kLum), 0.01) : 0.0;
        g_state[27] = float4(kLight, kSky, g_state[0].y, sky26.w > 0.5 ? sky26.y : -2.0);
        // physical balance: the model's sky per unit sunlight above the air x the sun's strength above the air in Fox's units
        // (Fox's sun at the ground / the model's transmittance, x exposure); with the S1 hold on (bit 1, Fox's day only) the
        // held anchor x this frame's exposure; at night the moon plays that role, live
        float eTop = (((aMode & 2u) != 0u && anc.w > 0.5) ? anc.x : kNow) * g_scene[23].z;
        // Calibration (S1 step 2, the GAME anchor of world_state_research 4.6: "equals Fox at clear noon by construction"): on
        // the frames the anchor updates with the sun above 30 deg, c = Fox-matched sky / physical sky at correction 1, both on
        // open level ground; held otherwise and used by day and night while the S1 switch is on (bit 2). The menu's correction
        // slider multiplies on top (1 = exactly Fox at clear high sun). Test 2026-10-18 without it: physical = 0.109x Fox.
        float3 evalUp = AtmoShEval(E, float3(0.0, 1.0, 0.0));
        float skyM = dot(evalUp * gain, kLum);
        float pUnitNow = dot(evalUp, kLum) * kNow * g_scene[23].z;
        float4 cal = g_state[24];
        bool calUpd = upd && g_state[25].y > 0.5 && g_flags.z > 0.5 && skyM > 0.0 && pUnitNow > 0.0;
        float cNow = calUpd ? skyM / pUnitNow : cal.y;
        if (calUpd)
        {
            float r2 = cal.w > 0.5 ? cNow / max(cal.x, 1e-12) : 0.0;
            cal.x = (r2 > 0.25 && r2 < 4.0) ? lerp(cal.x, cNow, saturate(g_more.w)) : cNow;
            cal.w = 1.0;
        }
        cal.y = cNow;
        float corr = max(g_more.y, 0.0) * (((aMode & 4u) != 0u && cal.w > 0.5) ? cal.x : 1.0);
        cal.z = corr;
        g_state[24] = cal;
        float gPhys = eTop * corr;
        // [28] the physical sky level (S1: the anchor x exposure x the calibration to Fox at clear high sun): the weather does not
        // move it, so the haze under our clouds uses it instead of the match to Fox's (weather) sky map
        // w = the weight of its users (S6 shade, the clouds' haze): Fox's day factor, so at night (the model sky is black there)
        // they hand back to the paths they replaced, as before S6
        g_state[28] = float4(gPhys.xxx, (g_flags.x > 0.5 && gPhys == gPhys && gPhys > 0.0) ? saturate(g_sun3.x) : 0.0);
        // [35] log only (ADR-0044 amendment 2026-10-23, the clouds' one light path, step 0 of the moon): the calibration above
        // measured at night (Fox's sky map against our sky lit by the moon at the live moon's level, moon above ~6 deg), to
        // read whether the day's held [24] also holds at night. x the last night value, y 1 = measured this frame, z the
        // moon's height (sin), w 1 = measured at least once
        {
            float4 nc = g_state[35];
            const bool ncUpd = g_sun3.x <= 0.0 && g_flags.x > 0.5 && g_flags.z > 0.5 && skyM > 0.0 && pUnitNow > 0.0 &&
                lumRaw > 0.0 && g_state[25].y > 0.1;
            nc = ncUpd ? float4(skyM / pUnitNow, 1.0, g_state[25].y, 1.0) : float4(nc.x, 0.0, nc.z, nc.w > 0.5 ? 1.0 : 0.0);
            g_state[35] = all(nc == nc) ? nc : float4(0.0, 0.0, 0.0, 0.0);
        }
        // [29..34] S6: the visible sky's clear-weather level through bad weather. Fox scales its sky by weather (cPSMaterial:
        // [3].w sun intensity, [0/4/6].w tint, [1].w + [5].w the fog over the sky, [7].x night glow; clear vs overcast day
        // 1.57e5 / 2.36e5, 1.25 1.12 1.10 / 1, 0.3 / 1, 15 706 / 23 560) and by the clock (twilight 79). So the ratio clear /
        // weather is measured as a weather fades in, against Fox's values just before the fade, and held until the next change:
        // in bad weather the sky uses Fox's values now x the held ratio (sky_dome_ps.hlsl). [29] ratio sunI, tint rgb; [30]
        // ratio fog base, fog height term, night glow, w 1 = last frame steady; [31], [32] Fox's values at the last steady
        // frame; [33], [34] the ratios then.
        if (g_sun2.y > 0.5)
        {
            const float4 nowA = float4(g_skyMat[3].w, g_skyMat[0].w, g_skyMat[4].w, g_skyMat[6].w);
            const float4 nowB = float4(g_skyMat[1].w, g_skyMat[5].w, g_skyMat[7].x, 0.0);
            float4 rA = g_state[29];
            float4 rB = g_state[30];
            float4 refA = g_state[31];
            float4 refB = g_state[32];
            float4 rsA = g_state[33];
            float4 rsB = g_state[34];
            if (rA.x <= 0.0 || rA.x != rA.x)
            {
                rA = 1.0;
                rB = float4(1.0, 1.0, 1.0, 0.0);
                rsA = 1.0;
                rsB = 1.0;
                refA = nowA;
                refB = nowB;
            }
            if (g_sun2.z > 0.5)
            {
                if (g_sun2.w > 0.5)
                {
                    rA = 1.0;
                    rB.xyz = 1.0;
                }
                refA = nowA;
                refB = nowB;
                rsA = rA;
                rsB = rB;
                rB.w = 1.0;
            }
            else
            {
                // a fade runs: the ratio at its start x how far Fox's values moved since (0 / 0 = 1: a term neither weather has)
                float4 qA = (abs(nowA) > 1e-9) ? refA / nowA : ((abs(refA) > 1e-9) ? 20.0 : 1.0);
                float4 qB = (abs(nowB) > 1e-9) ? refB / nowB : ((abs(refB) > 1e-9) ? 20.0 : 1.0);
                rA = clamp(rsA * qA, 0.0, 20.0);
                rB = float4(clamp(rsB.xyz * qB.xyz, 0.0, 20.0), 0.0);
            }
            g_state[29] = rA;
            g_state[30] = rB;
            g_state[31] = refA;
            g_state[32] = refB;
            g_state[33] = rsA;
            g_state[34] = rsB;
        }
        bool physOk = g_flags.x > 0.5 && gPhys == gPhys && gPhys > 0.0;
        // M3, the sun-to-sky balance gate (world_state_research 4.8; real clear days 15-35 %): the sky's share of the light on
        // open level ground, sky / (sky + sun x sin(elevation)). Fox's sun constant and its sky map are both "light received /
        // pi" (FINDINGS: o0 = N.L x colour, x albedo in the combine), so pi cancels. [23] = (with the sky matched to Fox's,
        // with the physical level, physical / matched sky level, valid)
        float skyP = physOk ? dot(evalUp, kLum) * gPhys : 0.0;
        float sunH = lumRaw * g_scene[23].z * max(g_state[0].y, 0.0);
        g_state[23] = float4(skyM / max(skyM + sunH, 1e-12), skyP / max(skyP + sunH, 1e-12), skyP / max(skyM, 1e-12),
            (g_flags.x > 0.5 && g_flags.z > 0.5) ? 1.0 : 0.0);
        if (g_more.x > 0.0 && physOk)
        {
            gain = lerp(gain, gPhys.xxx, saturate(g_more.x));
        }
        gain = all(gain == gain) ? clamp(gain, 0.0, 1e6) : 0.0;
        float4 old = g_state[4];
        float blend = old.w > 0.5 ? g_flags.y : 1.0;
        g_state[4] = float4(lerp(old.rgb, gain, blend), dot(gain, 1.0) > 0.0 ? 1.0 : old.w);
        g_state[5] = float4(f / 64.0, 1.0);
        g_state[6] = float4(o2 / 64.0, 1.0);
        [unroll]
        for (int c4 = 0; c4 < 9; ++c4)
        {
            g_state[8 + c4] = float4(E[c4], 0.0);
        }
    }
#endif
}
