// Sun-pass BRDF upgrade (analysis/materials.md). Included by custom/sun_light_ps.hlsl.
//
// Fox's sun specular is  Ks * (lut.x / lut.y) * Fs  where the LUT lobe is a normalized Blinn-like lobe. Measured against the
// exported LUT (tools/material_census.py): its half-width follows a Blinn exponent  n(r) = 2 * exp(7.6 * (1 - r))  (r = G-buffer
// roughness, fits r = 0.2..1.0 within 10 %), and its peak is (n + 2) / (8) = pi * D_ggx * Vis * N.L at normal incidence for
// alpha^2 = 2 / (n + 2) (Walter's Blinn <-> GGX equivalence). So a GGX with that alpha has Fox's core width and energy and only
// differs in the tail (longer, as GGX is) and at grazing angles (Smith visibility). Fresnel stays Fox's Fs (g_lut1).
//
// Dual lobe (skin): two GGX lobes of the same total energy, a sharper one (oily sheen) and a wider one, mixed.

static const float SUN_PI = 3.14159265;

// Material indices read from the material table (stable across scenes; analysis/materials.md).
static const float SUN_MAT_SKIN = 110.0;

float SunFoxExponent(float roughness)
{
    return 2.0 * exp(7.6 * (1.0 - roughness));
}

float SunGGX_D(float HN, float a2)
{
    float d = HN * HN * (a2 - 1.0) + 1.0;
    return a2 / (SUN_PI * d * d);
}

// Heitz's height-correlated Smith visibility V = G / (4 N.L N.V).
float SunGGX_Vis(float NL, float NV, float a2)
{
    float gv = NL * sqrt(NV * NV * (1.0 - a2) + a2);
    float gl = NV * sqrt(NL * NL * (1.0 - a2) + a2);
    return 0.5 / max(gv + gl, 1e-4);
}

// One GGX lobe times Vis * N.L. Fox's lobe has no view or N.L dependence (Vis * N.L = 1/4 at normal incidence), so `grazing`
// blends from that constant (0 = Fox-like, view independent) to the full Smith term (1 = brighter at grazing views).
float SunLobeOne(float HN, float NL, float NV, float a2, float grazing)
{
    return SunGGX_D(HN, a2) * lerp(0.25, SunGGX_Vis(NL, NV, a2) * NL, grazing);
}

// Replacement for Fox's (lut.x / lut.y) factor: pi * D * Vis * N.L (before Fresnel and the specular colour).
// skinDual: 0..1 amount of the dual-lobe treatment applied where the material is skin.
float SunSpecLobe(float HN, float NL, float NV, float roughness, float materialByte, float skinDual, float grazing)
{
    float n = SunFoxExponent(roughness);
    float a2 = max(2.0 / (n + 2.0), 1e-4);
    NL = max(NL, 1e-3);
    NV = max(NV, 1e-3);
    float skin = abs(materialByte - SUN_MAT_SKIN) < 0.5 ? skinDual : 0.0;
    float lobe = SunLobeOne(HN, NL, NV, a2, grazing);
    if (skin > 0.0)
    {
        // Same energy as the single lobe at the original alpha: sharper lobe at 0.55 alpha, wide lobe at 1.6 alpha.
        float a2s = a2 * 0.30;             // (0.55 alpha)^2
        float a2w = min(a2 * 2.56, 1.0);   // (1.6 alpha)^2
        float dual = 0.6 * SunLobeOne(HN, NL, NV, a2s, grazing) + 0.4 * SunLobeOne(HN, NL, NV, a2w, grazing);
        lobe = lerp(lobe, dual, skin);
    }
    return SUN_PI * lobe;
}

// Disney / Burley retro-reflective diffuse as a ratio to Lambert (Fox's diffuse stays the base).
// strength 0 = Lambert (Fox). Roughness is Fox's G-buffer roughness.
float SunBurleyRatio(float NL, float NV, float LH, float roughness, float strength)
{
    float fd90 = 0.5 + 2.0 * roughness * LH * LH;
    float a = 1.0 + (fd90 - 1.0) * pow(1.0 - saturate(NL), 5.0);
    float b = 1.0 + (fd90 - 1.0) * pow(1.0 - saturate(NV), 5.0);
    return lerp(1.0, a * b, strength);
}
