// ORIGINAL: Sky_Draw_TppBaked_ps.hlsl (found at run time by its inInscattering texture; disassembly:
// analysis/raw/asm_phase2a_field_exhigh_13329.txt, 331 instructions). GAME_BUILD: 1.0.15.4
// Our copy of Fox's visible sky (ADR-0030 extended, stage 3 "C"), line for line from the disassembly, with ONE change: the sky's
// scattered light (Fox: a Bruneton 2008 inscatter table, Rayleigh + Mie, x the sun's intensity) blends toward the Hillaire model
// sky (atmo_sky_cs.hlsl sky-view LUT) by g_skyP.x. Moon, stars, Fox's night-sky term, overcast flattening, tint, height fog,
// dither, tone curve and sRGB stay Fox's. With g_skyP.x = 0 the output is Fox's own.
// The model sky is matched to Fox's per pixel: both are evaluated at three reference directions (zenith, horizon toward and away
// from the sun) and the model is scaled so their sums agree, per channel or by luminance only (g_skyP.y = physical colour,
// 0 = Fox's colour, 1 = the model's colour). So the overall brightness never jumps; the shape (and, if asked, the colour) changes.
//
// Bindings (Fox's): t0 moon, t3 inscatter, t8 dither, t12 fog; s0 moon sampler, s8 point wrap, s11 linear clamp; cb0 cPSSystem,
// cb2 cPSScene, cb4 cPSMaterial, cb5 cPSObject. Ours: t4 model sky view LUT, b13 (x blend, y physical colour, z clouds on,
// w cloud brightness), t5 the cloud image (mgsvcs_clouds.h: premultiplied light in the model's units, a = transmittance).
// Clouds (atmosphere stage 5): composited over the sky, moon and stars' background, under Fox's tint, fog, tone curve and sRGB;
// their light is put in Fox's units the same way as the model sky (x the three-direction match, x the sun's intensity), and
// the output alpha is 0, as Fox's sky writes it: the image's alpha holds the HDR luminance (sqrt(L / 32)) that the bloom and
// the DOF bake read, and the clouds' opacity there glowed as L = 32 (fix 2026-10-19; mgsvcs_clouds.h puts the opacity in alpha
// only around the star draw, cloud_alpha.hlsl).
#include "atmo_sky.hlsli"

cbuffer cPSSystem : register(b0)
{
    float4 g_sys[4];        // [1] m_renderInfo (xy target size)
};
cbuffer cPSScene : register(b2)
{
    float4 g_scene[26];     // [20] m_eyepos, [23] m_exposure, [24..26] m_fogParam
};
cbuffer cPSMaterial : register(b4)
{
    float4 g_mat[8];        // [0].xyz Rayleigh beta, [2] (x Mie g, y height scale, w eye scale), [3] sun dir + intensity, ...
};
cbuffer cPSObject : register(b5)
{
    float4 g_obj[11];       // [10] m_localParam[1] (x overcast flattening)
};
cbuffer cMgsvcsSkyDome : register(b13)
{
    float4 g_skyP;          // x blend to the model sky, y physical colour, z clouds on, w cloud brightness (z = 1) or the
                            // weather's overcast (z = 0, ADR-0044 A3)
    float4 g_skyP2;         // x 1 = t3 is our copy of Fox's clear-weather table (our clouds over another weather,
                            // mgsvcs_clouds.h): the clear weather's constants with it; y 1 = the clear-weather level held
                            // through bad weather (t7 the atmosphere state [29], [30]: Fox's values now x clear / weather); zw unused
    float4 g_skyP3;         // S7 (Lighting v1): x 1 = one air (t6 = the land's haze to the end of the air, atmo_fog_cs u1, in place
                            // of Fox's fog column), y 1 = one curve (the land's eye adaptation and tone curve), z eye-adaptation
                            // factor (0 = off), w hue-preserving shoulder amount (as the combine's MGSVCS_TONE_HUE)
    float4 g_skyP4;         // S7 one curve, GT (the combine's g_toneP0): x max brightness P, y contrast a, z linear start m, w length l
    float4 g_skyP5;         // x black tightness c, y pedestal b, z 1 = the land uses the GT curve (0 = Fox's TppTonemap), w 1 = the
                            // haze (t6) carries the game's own fog thickness ([lighting] fog_game_thickness): it goes on the sky
                            // by the game's own sky-fog amount, as its fog column does
};

SamplerState inMoonSampler : register(s0);
SamplerState g_samplerPoint_Wrap : register(s8);
SamplerState g_samplerLinear_Clamp : register(s11);
Texture2D inMoonTexture : register(t0);
Texture2D inInscattering : register(t3);
Texture2D<float4> g_modelSky : register(t4);
Texture2D<float4> g_clouds : register(t5);
StructuredBuffer<float4> g_atmoSt : register(t7);   // g_skyP2.y: the atmosphere state (atmo_sky_cs pass 4 [29], [30])
Texture2D<float4> g_skyHaze : register(t6);         // S7 g_skyP3.x: the land's haze to the end of the air (half res)
Texture2D inMesh : register(t8);
Texture2D g_tex_fog : register(t12);

// Fox's clear-sky scattering (Rayleigh + Mie, before the sun's intensity) for view direction v' (y clamped >= 0) with
// mu = max(view y, 0); exactly instructions 74..183.
void FoxScatter(float3 v, float muV, out float3 ray, out float3 mie, out float3 glow)
{
    float3 sunDir = g_mat[3].xyz;
    float nu = dot(v, sunDir);
    float phR = (nu * nu + 1.0) * 0.059683;
    // with our clouds over a non-clear weather the sky behind them is the clear one (human 2026-10-19: "shouldn't the sky be
    // exactly the same as clear, but with our clouds covering all of it?"): Fox re-bakes its table with grey constants in
    // overcast (sky draw cPSMaterial: Rayleigh 0.04 grey, Mie g 0.077 vs 0.0058 / 0.0135 / 0.0331 and 0.873, VERIFIED in the
    // clear and overcast captures), so t3 is then our copy of its clear table and these are the clear constants
    const bool clearT = g_skyP2.x > 0.5;
    float g = clearT ? 0.87308 : g_mat[2].x;
    float phM = (1.0 - g * g) * 0.079577 / ((1.0 - nu * g) * (1.0 - nu * g));
    float rmu = muV * 6360.009766;
    float d = -rmu + sqrt(rmu * rmu - 40449728.0 + 40449600.0 + 766800.0);
    float vMu = d / 886.949463 * 0.492188 + 0.503906;
    float muS = max(g_mat[3].y, -0.1975) * 5.349624;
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
    float4 s0 = inInscattering.Sample(g_samplerLinear_Clamp, float2((uMuS + nuI) / 8.0, vMu));
    float4 s1 = inInscattering.Sample(g_samplerLinear_Clamp, float2((uMuS + nuI + 1.0) / 8.0, vMu));
    float4 ins = max(s0 * (1.0 - fr) + s1 * fr, 0.0);
    float3 mieRaw = ins.rgb * ins.w / max(ins.r, 0.0001);
    float3 betaR = clearT ? float3(0.0058, 0.0135, 0.0331) : g_mat[0].xyz;
    float3 mieC = (betaR.xxx / betaR) * mieRaw;
    float l = length(ins.rgb) * 0.8;
    mie = phM * mieC;
    glow = (l + mie * 0.2) * 0.1;
    ray = phR * ins.rgb;
}

float Lum(float3 c)
{
    return dot(c, float3(0.2126, 0.7152, 0.0722));
}

// S7 one curve: the Gran Turismo curve (H. Uchimura, CEDEC 2017) with the combine's settings, as its gt_tonemap
float3 SkyGt(float3 x)
{
    float P = g_skyP4.x;
    float a = g_skyP4.y;
    float m = g_skyP4.z;
    float l = g_skyP4.w;
    float c = g_skyP5.x;
    float b = g_skyP5.y;
    float l0 = ((P - m) * l) / a;
    float S0 = m + l0;
    float S1 = m + a * l0;
    float C2 = (a * P) / max(P - S1, 1e-5);
    float CP = -C2 / P;
    float3 w0 = 1.0 - smoothstep(0.0, m, x);
    float3 w2 = step(m + l0, x);
    float3 w1 = 1.0 - w0 - w2;
    float3 T = m * pow(abs(max(x, 0.0) / m), c) + b;
    float3 S = P - (P - S1) * exp(CP * (x - S0));
    float3 L = m + a * (x - m);
    return T * w0 + L * w1 + S * w2;
}

// Fox's TppTonemap (the sky's own constants), as below
float3 SkyFoxCurve(float3 c, float3 m)
{
    float3 below = m.yyy >= c ? 1.0 : 0.0;
    float3 above = m.z - 1.0 / ((c + m.z - m.y) * m.x) + m.y;
    return above * (1.0 - below) + c * below;
}

// Fox's input semantics for registers 1..3, read from its pixel shader at capture time (mgsvcs_atmo.h skydome_classify)
#ifndef SKY_S1
#define SKY_S1 TEXCOORD0
#define SKY_S2 TEXCOORD1
#define SKY_S3 TEXCOORD2
#endif

float4 main(float4 pos : SV_Position, float3 v1 : SKY_S1, float4 v2 : SKY_S2, float4 v3 : SKY_S3) : SV_Target
{
    float2 pp = pos.xy - 0.5;
    float2 dith = frac(pp * 0.125);
    float2 ndc = pp / g_sys[1].xy * float2(2.0, -2.0) + float2(-1.0, 1.0);
    float3 n = normalize(v1);
    float invH = 1.0 / g_mat[2].y;
    float eyeTerm = g_mat[2].w * g_scene[20].y - g_mat[6].z;
    n = normalize(n + float3(0.0, eyeTerm, 0.0) * invH);
    float muV = max(n.y, 0.0);
    // moon / stars
    float4 moon = v3 * inMoonTexture.Sample(inMoonSampler, v2.zw);
    float inside = all(v2.zw <= 1.0) && all(v2.zw >= 0.0) && muV >= 0.0001 ? 1.0 : 0.0;
    float4 mo = float4(min(max(moon.w * moon.xyz, 0.0), 1.0), moon.w) * inside;
    // S6: with our clouds over a clear sky, the clear weather's level in every weather (Fox's per-weather sky intensity, tint,
    // fog over the sky and night glow x the held ratio clear / weather; 1 in clear weather or without it)
    float4 holdA = g_skyP2.y > 0.5 ? g_atmoSt[29] : float4(1.0, 1.0, 1.0, 1.0);
    float4 holdB = g_skyP2.y > 0.5 ? g_atmoSt[30] : float4(1.0, 1.0, 1.0, 1.0);
    holdA = all(holdA == holdA) && holdA.x > 0.0 ? holdA : float4(1.0, 1.0, 1.0, 1.0);
    holdB = all(holdB == holdB) ? holdB : float4(1.0, 1.0, 1.0, 1.0);
    float sunI = min(g_mat[3].w * holdA.x * g_scene[23].z, 1000.0);
    float3 night = g_scene[23].z * (g_mat[7].x * holdB.z * float3(0.003284, 0.004110, 0.006240));
    float3 v = float3(n.x, muV, n.z);
    float3 ray, mie, glow;
    FoxScatter(v, muV, ray, mie, glow);
    // ADR-0044 B2: with our clouds the sky behind them is the clear sky; the game's overcast flattening (its weather's grey sky)
    // would show under and between our clouds as a second, flat cloud layer (human: "the fox weather overlapping")
    float cl = g_skyP.z > 0.5 ? 0.0 : g_obj[10].x;
    float3 S = ray * (1.0 - cl) + cl * glow + mie;   // Fox's
    float3 kk = 1.0;
    if (g_skyP.x > 0.0 || g_skyP.z > 0.5)
    {
        // the model sky, matched to Fox's clear sky at three reference directions
        float3 sunW = g_mat[3].xyz;
        float2 sh = sunW.xz;
        sh = dot(sh, sh) > 1e-8 ? normalize(sh) : float2(1.0, 0.0);
        float3 refD[3] = { float3(0.0, 1.0, 0.0), normalize(float3(sh.x, 0.08, sh.y)), normalize(float3(-sh.x, 0.08, -sh.y)) };
        float3 foxSum = 0.0;
        float3 modelSum = 0.0;
        [unroll]
        for (int k = 0; k < 3; ++k)
        {
            float3 r2, m2, g2;
            FoxScatter(refD[k], refD[k].y, r2, m2, g2);
            foxSum += r2 + m2;
            modelSum += AtmoSkyLut(g_modelSky, g_samplerLinear_Clamp, refD[k], sunW);
        }
        float3 kRgb = foxSum / max(modelSum, 1e-6);
        float kLum = Lum(foxSum) / max(Lum(modelSum), 1e-6);
        kk = lerp(kRgb, kLum.xxx, saturate(g_skyP.y));
        kk = all(kk == kk) ? kk : 1.0;
        float3 model = AtmoSkyLut(g_modelSky, g_samplerLinear_Clamp, normalize(float3(n.x, max(n.y, 0.0), n.z)), sunW) * kk;
        model = all(model == model) ? max(model, 0.0) : ray + mie;
        float3 Sm = model * (1.0 - cl) + cl * glow;
        // below the horizon the model sky is near black and its match to Fox's sky meaningless: Fox's own night sky.
        // ADR-0044 A3: the model has no clouds, so under overcast it hands back to Fox's own overcast sky, by the larger of
        // Fox's flattening and the weather's overcast (g_skyP.w while our clouds do not draw; with them it is 0)
        float ov = g_skyP.z > 0.5 ? 0.0 : max(saturate(cl), saturate(g_skyP.w));
        S = lerp(S, Sm, saturate(g_skyP.x) * saturate((g_mat[3].y + 0.05) / 0.1) * (1.0 - ov));
    }
    float3 c = max(S, 0.0) * sunI;
    c += night;
    c = c * (1.0 - mo.w) + mo.xyz;
    float cloudA = 0.0;
    if (g_skyP.z > 0.5)
    {
        float4 cld = g_clouds.SampleLevel(g_samplerLinear_Clamp, pos.xy / g_sys[1].xy, 0);
        float T = saturate(cld.a);
        // in front of the sky, moon and night glow; a little of the night glow lights them (they are not black at night)
        // the clouds' sunlight fades out as the sun sets (its brightness match to Fox's sky is meaningless once the model's sun
        // is below the horizon); g_skyP.w also carries the day factor (mgsvcs_clouds.h)
        float sunUp = saturate((g_mat[3].y + 0.05) / 0.1);
        // z = 2 ([lighting] cloud_sun_level, Lighting v1 S4): the clouds in the ground's units: their light per unit sun above
        // the air x pi x the S1 anchor (Fox's sun above the air; its units are light / pi) x brightness x day (all in w) x this
        // frame's exposure, so a sunlit cloud is as bright as a white thing in the same sun. z = 1: matched to Fox's sky like
        // the model sky (kk x Fox's sun in the sky): in game "glowing white blobs" (human 2026-10-14).
        float3 cloudK = g_skyP.z > 1.5 ? (g_skyP.w * g_scene[23].z).xxx : kk * sunI * g_skyP.w;
        c = c * T + max(cld.rgb, 0.0) * cloudK * sunUp + night * (1.0 - T) * 0.5;
        cloudA = 1.0 - T;
    }
    c *= float3(g_mat[0].w, g_mat[4].w, g_mat[6].w) * holdA.yzw;
    // S7 (Lighting v1, one air): the land's haze carried on to the end of the air (atmo_fog_cs u1) in place of the game's fog
    // column, so the far land and the sky behind it end in the same haze (the horizon seam, world_state_research L7)
    const bool s7Haze = g_skyP3.x > 0.5;
    // with the game's thickness its volume is opaque at its far end (transmittance ~4e-4 in two captures, 2026-10-19): laid on
    // as it is it would bury the sky; the game puts only its sky-fog amount of it over the sky (below), so ours does the same
    const bool s7Fox = s7Haze && g_skyP5.w > 0.5;
    float4 hz = float4(0.0, 0.0, 0.0, 1.0);
    if (s7Haze)
    {
        hz = g_skyHaze.SampleLevel(g_samplerLinear_Clamp, pos.xy / g_sys[1].xy, 0);
        hz = all(hz == hz) ? float4(max(hz.rgb, 0.0), saturate(hz.a)) : float4(0.0, 0.0, 0.0, 1.0);
    }
    if (s7Haze && !s7Fox)
    {
        c = c * hz.a + hz.rgb;
    }
    // height fog over the sky (Fox's fog texture, its last column)
    float4 fog = g_tex_fog.Sample(g_samplerLinear_Clamp, ndc * float2(0.014648, 0.123047) + float2(0.015625, 0.125) +
        float2(0.96875, 0.75));
    fog.rgb *= g_scene[25].y;
    float h = saturate((muV - 1.0) * g_mat[6].y);
    float hx = h * g_mat[6].x;
    float hf = (h + hx) / (hx + 1.0);
    float fogAmt = s7Haze ? 0.0 : g_mat[1].w * holdB.x + g_mat[5].w * holdB.y * hf;
    if (s7Fox)
    {
        // S7 with the game's thickness: the game's own sky-fog formula and amount (this weather's: the land's fog is this
        // weather's too), with our haze (lit by our sun, clouds and sky) in place of its fog colour and far-end thickness
        fogAmt = g_mat[1].w + g_mat[5].w * hf;
        fog = hz;
    }
    c = c * (1.0 - fogAmt * (1.0 - fog.w)) + fog.rgb * fogAmt;
    // dither
    c += (inMesh.Sample(g_samplerPoint_Wrap, dith).x - 0.5) / 128.0;
    // Fox's tone curve: linear below T, then T + z - 1 / ((x - T + z) * s)
    float3 m = g_mat[1].xyz;
    if (g_skyP3.y > 0.5)
    {
        // S7 (one curve): finished like the land (our combine): its eye adaptation, then its curve (GT when the land uses it,
        // else Fox's), with its hue-preserving shoulder (world_state_research L8 / L9)
        c *= g_skyP3.z > 0.0 ? g_skyP3.z : 1.0;
        const bool gt = g_skyP5.z > 0.5 && g_skyP4.x > 0.0 && g_skyP4.z > 0.0;
        float3 tc = gt ? SkyGt(c) : SkyFoxCurve(c, m);
        float mx = max(max(c.r, c.g), c.b);
        if (g_skyP3.w > 0.0 && mx > m.y)
        {
            float3 hp = c * ((gt ? SkyGt(mx.xxx) : SkyFoxCurve(mx.xxx, m)).x / mx);
            tc = lerp(tc, hp, g_skyP3.w);
        }
        c = saturate(tc);
    }
    else
    {
        float3 below = m.yyy >= c ? 1.0 : 0.0;
        float3 above = m.z - 1.0 / ((c + m.z - m.y) * m.x) + m.y;
        c = saturate(above * (1.0 - below) + c * below);
    }
    // sRGB
    float3 lo = c * 12.92;
    float3 hi = exp(log(max(c, 0.00001)) * 0.416667) * 1.055 - 0.055;
    c = c <= 0.003131 ? lo : hi;
    return float4(c, 0.0 * cloudA);   // 0: no HDR luminance on the sky, as Fox's (cloudA stays for a debug view)
}
