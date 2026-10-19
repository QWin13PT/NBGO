// Atmosphere sky model (ADR-0030 extended, stage 3): shared definitions for the Hillaire 2020 sky ("A Scalable and Production
// Ready Sky and Atmosphere Rendering Technique", EGSR 2020; written from the paper, reference implementation sebh/
// UnrealEngineSkyAtmosphere is MIT). Units: km; radiance for a sun of illuminance 1 (the consumers scale it to Fox's level).
// World up is +Y (Fox's world). Look-up tables: transmittance 256 x 64 (height, view zenith), multiple scattering 32 x 32
// (sun zenith, height), sky view 192 x 108 (azimuth from the sun, view zenith; horizon-concentrated) for a camera ATMO_CAM_H
// above the ground.
#ifndef ATMO_SKY_HLSLI
#define ATMO_SKY_HLSLI

static const float kAtmoPi = 3.14159265;
static const float kAtmoRg = 6360.0;   // ground radius (km)
static const float kAtmoRt = 6460.0;   // top of the atmosphere (km)
#define ATMO_CAM_H 0.5                 // camera height above the ground for the sky view (km)

#define ATMO_TRANS_W 256
#define ATMO_TRANS_H 64
#define ATMO_MS_N 32
#define ATMO_SV_W 192
#define ATMO_SV_H 108

// Transmittance LUT parameterisation (Bruneton 2017, as Hillaire): (r, mu) <-> uv
float2 AtmoTransUv(float r, float mu)
{
    float H = sqrt(kAtmoRt * kAtmoRt - kAtmoRg * kAtmoRg);
    float rho = sqrt(max(r * r - kAtmoRg * kAtmoRg, 0.0));
    float disc = r * r * (mu * mu - 1.0) + kAtmoRt * kAtmoRt;
    float d = max(-r * mu + sqrt(max(disc, 0.0)), 0.0);
    float dmin = kAtmoRt - r;
    float dmax = rho + H;
    return float2((d - dmin) / max(dmax - dmin, 1e-4), rho / H);
}

// Sky view LUT: (azimuth from the sun 0..2pi, view zenith angle) <-> uv, finer near the horizon
float2 AtmoSkyViewUv(float azimuth, float viewZenith, float r)
{
    float vHorizon = sqrt(max(r * r - kAtmoRg * kAtmoRg, 0.0));
    float beta = acos(clamp(vHorizon / r, -1.0, 1.0));
    float zha = kAtmoPi - beta;   // zenith angle of the horizon
    float v;
    if (viewZenith < zha)
    {
        float c = saturate(viewZenith / zha);
        c = 1.0 - sqrt(1.0 - c);
        v = c * 0.5;
    }
    else
    {
        float c = saturate((viewZenith - zha) / max(beta, 1e-4));
        v = sqrt(c) * 0.5 + 0.5;
    }
    float u = frac(azimuth / (2.0 * kAtmoPi));
    return float2(u, v);
}

// Radiance of the model sky in world direction d (sun illuminance 1), from the sky view LUT. sunW = world direction to the sun.
float3 AtmoSkyLut(Texture2D<float4> lut, SamplerState s, float3 d, float3 sunW)
{
    d = normalize(d);
    float r = kAtmoRg + ATMO_CAM_H;
    float viewZenith = acos(clamp(d.y, -1.0, 1.0));
    float2 dh = d.xz;
    float2 sh = sunW.xz;
    float az = 0.0;
    if (dot(dh, dh) > 1e-8 && dot(sh, sh) > 1e-8)
    {
        dh = normalize(dh);
        sh = normalize(sh);
        az = atan2(sh.x * dh.y - sh.y * dh.x, dot(sh, dh));
        az = az < 0.0 ? az + 2.0 * kAtmoPi : az;
    }
    return lut.SampleLevel(s, AtmoSkyViewUv(az, viewZenith, r), 0).rgb;
}

// Order-2 real SH basis.
void AtmoSh9(float3 d, out float b[9])
{
    b[0] = 0.282095;
    b[1] = 0.488603 * d.y;
    b[2] = 0.488603 * d.z;
    b[3] = 0.488603 * d.x;
    b[4] = 1.092548 * d.x * d.y;
    b[5] = 1.092548 * d.y * d.z;
    b[6] = 0.315392 * (3.0 * d.z * d.z - 1.0);
    b[7] = 1.092548 * d.x * d.z;
    b[8] = 0.546274 * (d.x * d.x - d.y * d.y);
}

float3 AtmoShEval(float3 c[9], float3 d)
{
    float b[9];
    AtmoSh9(d, b);
    float3 r = 0.0;
    [unroll]
    for (int i = 0; i < 9; ++i)
    {
        r += c[i] * b[i];
    }
    return max(r, 0.0);
}

// Lighting v1 (S6 shade, the haze): the sky light under our clouds for a surface facing d, in the clear SH's units: the clear
// model sky (cosine-convolved SH E0) x the share of it that passes the clouds (cl4.x, one factor for all channels) + the
// clouds' own light (cl3.rgb: its cosine-weighted mean / the clear sky's luminance, cloud_march_cs pass 0) x the clear sky's
// luminance overhead x how much of the upper hemisphere a surface facing d sees ((1 + d.y) / 2 for a uniform dome).
float3 AtmoSkyUnderClouds(float3 E0[9], float3 d, float4 cl3, float4 cl4)
{
    float3 clear = AtmoShEval(E0, d);
    float lumUp = dot(AtmoShEval(E0, float3(0.0, 1.0, 0.0)), float3(0.2126, 0.7152, 0.0722));
    return clear * saturate(cl4.x) + lumUp * max(cl3.rgb, 0.0) * saturate(0.5 + 0.5 * d.y);
}

// The model sky as Fox's sky map holds it (light received by a surface facing world direction d, / pi), at Fox's level: the
// state buffer (atmo_sky_cs.hlsl) holds the cosine-convolved SH ([8..16]) and the per-channel gain ([4], w = 1 valid) that
// matches its upper hemisphere to Fox's sky map.
float3 AtmoSkyMatched(StructuredBuffer<float4> st, float3 d)
{
    float4 g = st[4];
    if (g.w < 0.5)
    {
        return 0.0;
    }
    float3 c[9];
    [unroll]
    for (int i = 0; i < 9; ++i)
    {
        c[i] = st[8 + i].rgb;
    }
    return AtmoShEval(c, normalize(d)) * g.rgb;
}

#endif
