// Fox's visible sky (Sky_Draw_TppBaked_ps), shared by our sky copy (sky_dome_ps.hlsl) and the clouds' scale pass
// (cloud_scale_cs.hlsl, [clouds] light_path), so both compute the same match of the model sky to Fox's sky.
// mat0 / mat2 / mat3: Fox's sky draw cPSMaterial[0] (xyz Rayleigh beta), [2] (x Mie g), [3] (xyz direction toward its sun or
// moon, w intensity). smp: linear clamp.
#ifndef FOX_SKY_HLSLI
#define FOX_SKY_HLSLI

#include "atmo_sky.hlsli"

// How the table is read: Sample in the sky copy (as Fox's shader); a compute shader has no derivatives, so cloud_scale_cs.hlsl
// defines SampleLevel 0 (the same while the table has one mip level: Fox's is a 512 x 288 BGRA8 render target, the plugin
// logs its mip count once)
#ifndef FOX_SKY_SAMPLE
#define FOX_SKY_SAMPLE(t, s, uv) t.Sample(s, uv)
#endif

// Fox's clear-sky scattering (Rayleigh + Mie, before the sun's intensity) for view direction v' (y clamped >= 0) with
// mu = max(view y, 0); exactly instructions 74..183. tab: the table; clearT: it is our copy of the clear weather's (below).
void FoxScatterTab(Texture2D tab, SamplerState smp, float4 mat0, float4 mat2, float4 mat3, bool clearT, float3 v, float muV,
    out float3 ray, out float3 mie, out float3 glow)
{
    float3 sunDir = mat3.xyz;
    float nu = dot(v, sunDir);
    float phR = (nu * nu + 1.0) * 0.059683;
    // with our clouds over a non-clear weather the sky behind them is the clear one (human 2026-10-19: "shouldn't the sky be
    // exactly the same as clear, but with our clouds covering all of it?"): Fox re-bakes its table with grey constants in
    // overcast (sky draw cPSMaterial: Rayleigh 0.04 grey, Mie g 0.077 vs 0.0058 / 0.0135 / 0.0331 and 0.873, VERIFIED in the
    // clear and overcast captures), so t3 is then our copy of its clear table and these are the clear constants
    float g = clearT ? 0.87308 : mat2.x;
    float phM = (1.0 - g * g) * 0.079577 / ((1.0 - nu * g) * (1.0 - nu * g));
    float rmu = muV * 6360.009766;
    float d = -rmu + sqrt(rmu * rmu - 40449728.0 + 40449600.0 + 766800.0);
    float vMu = d / 886.949463 * 0.492188 + 0.503906;
    float muS = max(mat3.y, -0.1975) * 5.349624;
    float a = abs(muS);
    float t = min(a, 1.0) / max(a, 1.0);
    float t2 = t * t;
    float p = ((((0.020835 * t2 - 0.085133) * t2 + 0.180141) * t2 - 0.330299) * t2 + 0.999866) * t;
    p = a > 1.0 ? p + (1.570796 - 2.0 * p) : p;   // atan for |x| > 1
    p = min(muS, 1.0) < -min(muS, 1.0) ? -p : p;   // sign (as instructions 137..142)
    float uMuS = ((p / 1.1 + 0.74) * 0.5) * 0.96875 + 0.015625;
    float nuF = (nu + 1.0) / 2.0 * 7.0;
    float nuI = floor(nuF);
    float fr = nuF - nuI;
    float4 s0 = FOX_SKY_SAMPLE(tab, smp, float2((uMuS + nuI) / 8.0, vMu));
    float4 s1 = FOX_SKY_SAMPLE(tab, smp, float2((uMuS + nuI + 1.0) / 8.0, vMu));
    float4 ins = max(s0 * (1.0 - fr) + s1 * fr, 0.0);
    float3 mieRaw = ins.rgb * ins.w / max(ins.r, 0.0001);
    float3 betaR = clearT ? float3(0.0058, 0.0135, 0.0331) : mat0.xyz;
    float3 mieC = (betaR.xxx / betaR) * mieRaw;
    float l = length(ins.rgb) * 0.8;
    mie = phM * mieC;
    glow = (l + mie * 0.2) * 0.1;
    ray = phR * ins.rgb;
}

// The model sky matched to Fox's at three reference directions (zenith, horizon toward and away from the sun): the per-channel
// gain, or the luminance one by physColour (0 = Fox's colour .. 1 = the model's). modelLut: the sky view LUT (atmo_sky_cs).
float3 FoxModelGain(Texture2D tab, Texture2D<float4> modelLut, SamplerState smp, float4 mat0, float4 mat2, float4 mat3,
    bool clearT, float physColour)
{
    float3 sunW = mat3.xyz;
    float2 sh = sunW.xz;
    sh = dot(sh, sh) > 1e-8 ? normalize(sh) : float2(1.0, 0.0);
    float3 refD[3] = { float3(0.0, 1.0, 0.0), normalize(float3(sh.x, 0.08, sh.y)), normalize(float3(-sh.x, 0.08, -sh.y)) };
    float3 foxSum = 0.0;
    float3 modelSum = 0.0;
    [unroll]
    for (int k = 0; k < 3; ++k)
    {
        float3 r2, m2, g2;
        FoxScatterTab(tab, smp, mat0, mat2, mat3, clearT, refD[k], refD[k].y, r2, m2, g2);
        foxSum += r2 + m2;
        modelSum += AtmoSkyLut(modelLut, smp, refD[k], sunW);
    }
    const float3 kL = float3(0.2126, 0.7152, 0.0722);
    float3 kRgb = foxSum / max(modelSum, 1e-6);
    float kLum = dot(foxSum, kL) / max(dot(modelSum, kL), 1e-6);
    float3 kk = lerp(kRgb, kLum.xxx, saturate(physColour));
    return all(kk == kk) ? kk : 1.0;
}

#endif
