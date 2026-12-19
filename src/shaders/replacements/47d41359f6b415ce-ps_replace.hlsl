// ORIGINAL_HASH: 47d41359f6b415ce
// GAME_BUILD: 1.0.15.4
// Colour-grade pass (EID 15553): inImage + inColorLUT + inBloom → 2146.
// Fox source name: Tonemap_ps.hlsl (VERIFIED, disassembly 2026-10-03).
// Fidelity probe, re-written to Fox's order (our code, same maths):
//   c0 = image^2 ; c1 = min(bloom, 0.5) ; screen(c0, c1) ; sqrt ; FILTERLUT ; alpha = luma.
// Fidelity VERIFIED identical to vanilla (human 2026-10-03).
// Grade v1 on top: INI contrast/saturation (1.0 = vanilla) + dither before the 8-bit write.
// MGSVCS_FILM = 1 (ADR-0047, the "80s movie print"): Fox's LUT kept as a colour grade only, the game's tone curve undone,
// print timing, then the film LUT (5247-style negative -> Kodak 2383 print, baked by mgsvcs_film.h). Same maths as
// tests/film_preview.py film_grade (offline reference).
// MGSVCS_EYE = 1 (ADR-0070 amendment 5, only with the NBGO Lighting add-on, which draws the game's own lighting combine): the
// eye adaptation factor, applied here instead of in our combine copy: the combine's tone curve undone on the image, the
// factor, the curve again (t24, eye_curve_cs.hlsl). Factor 0 or 1, or no curve yet: the image as it is.
// MGSVCS_HDR = 1 (ADR-0070 amendment 6, human 2026-10-28: "Adapt the filters for hdr too, so they can work simultaneously"):
// the form the lighting add-on draws in place of its own HDR grade (hdr_shaders.hpp Grade) while this copy is bound. Its
// scene is linear light (sRGB-encoded, above 1 where brighter than white). As its grade does: the game's tone curve (t8,
// captured by the add-on) gives the image the game would have graded, the grade and our filter run on that as above, and
// the light the curve took is given back as RenoDX's UpgradeToneMap does (MIT, RenoDX-LICENSE.txt in NBGO-Lighting): added
// to the graded luminance, the graded colour scaled to it. The eye factor scales the scene light itself (no clipped
// highlights in HDR). No dither (a float target).

#ifndef MGSVCS_IMAGE_SLOT
#define MGSVCS_IMAGE_SLOT 0
#endif
#ifndef MGSVCS_BLOOM_SLOT
#define MGSVCS_BLOOM_SLOT 7
#endif
#ifndef MGSVCS_LUT_SLOT
#define MGSVCS_LUT_SLOT 6
#endif
#ifndef MGSVCS_SAMPLER_SLOT
#define MGSVCS_SAMPLER_SLOT 11
#endif

#ifndef MGSVCS_GRADE_CONTRAST
#define MGSVCS_GRADE_CONTRAST 1.0
#endif
#ifndef MGSVCS_GRADE_SATURATION
#define MGSVCS_GRADE_SATURATION 1.0
#endif
#ifndef MGSVCS_GRADE_DITHER
#define MGSVCS_GRADE_DITHER 1
#endif
#ifndef MGSVCS_FILM
#define MGSVCS_FILM 0
#endif
#ifndef MGSVCS_EYE
#define MGSVCS_EYE 0
#endif
#ifndef MGSVCS_HDR
#define MGSVCS_HDR 0
#endif

#define MGSVCS_TREG_I(n) t##n
#define MGSVCS_TREG(n) MGSVCS_TREG_I(n)
#define MGSVCS_SREG_I(n) s##n
#define MGSVCS_SREG(n) MGSVCS_SREG_I(n)

Texture2D inImage : register(MGSVCS_TREG(MGSVCS_IMAGE_SLOT));
Texture2D inColorLUT : register(MGSVCS_TREG(MGSVCS_LUT_SLOT));
Texture2D inBloom : register(MGSVCS_TREG(MGSVCS_BLOOM_SLOT));
// Fox binds g_samplerLinear_Clamp here; used for both bloom and LUT.
SamplerState inLinearClamp : register(MGSVCS_SREG(MGSVCS_SAMPLER_SLOT));

// 16³ LUT packed as a 256×16 strip; blue picks the slice. Matches Fox indexing.
float3 sample_filterlut(float3 rgb)
{
    float3 uvw = saturate(rgb) * (15.0 / 16.0);
    float slice = floor(uvw.b * 16.0) / 16.0;
    float t = (uvw.b - slice) * 16.0;
    float2 uv0 = float2(uvw.r / 16.0 + slice + 0.5 / 256.0, uvw.g + 0.5 / 16.0);
    float2 uv1 = uv0 + float2(1.0 / 16.0, 0.0);
    float3 a = inColorLUT.SampleLevel(inLinearClamp, uv0, 0).rgb;
    float3 b = inColorLUT.SampleLevel(inLinearClamp, uv1, 0).rgb;
    return lerp(a, b, t);
}

static const float3 kLumaWeights = float3(0.299, 0.587, 0.114);

#if MGSVCS_FILM
// Bound by mgsvcs_film.h film_bind while this shader is in use (Fox's own slots stay untouched).
Texture3D<float4> g_filmLut : register(t20);     // n^3, x = red, y = green, z = blue on log2 exposure; output sRGB-encoded
Texture2D<float> g_filmTables : register(t21);   // 3 rows; row 0: log2 scene light for the brightest display-linear channel
Texture2D<float4> g_filmState : register(t22);   // x = print timing in stops (film_meter_cs.hlsl, smoothed)
Texture2D<float> g_filmHal : register(t23);      // halation: blurred scene light, quarter res (film_hal_cs.hlsl)
cbuffer FilmParams : register(b12)
{
    float4 g_film0;   // x strength (0..1), y exposure (stops), z Fox LUT contrast kept (0..1), w LUT size n
    float4 g_film1;   // x LUT min stops, y LUT range in stops, z table size, w timing on (0 / 1)
    float4 g_film2;   // x halation strength (0 = off), y filter: 0 = 80s movie print, 1 = E3 2013 grade (archived),
                      // 2 = the filter system (ADR-0073); z display (system): 0 game, 2 UE5 Filmic; w unused
    float4 g_film3;   // system: x k (1 = the look judged relative to the frame average), y exposure bias (stops),
                      // z table min stops, w table range in stops
};

// Halation colour: light bounced off the film base comes back through the bottom, red-sensitive layer first.
static const float3 kFilmHalRgb = float3(1.0, 0.35, 0.05);

static const float kFilmGrey = 0.18;

float3 film_srgb_decode(float3 v)
{
    v = saturate(v);
    return v <= 0.04045 ? v / 12.92 : pow((v + 0.055) / 1.055, 2.4);
}

// Fox's per-scene LUT = its tone curve (the grey axis) + colour moves. Keep the colour moves only: the difference to the
// grey curve, scaled back by the grey curve's slope, added to the LUT's input. Grey stays grey; where Fox's curve clips
// (slope 0) the input keeps its gradation.
float3 film_fox_colour(float3 c, float3 fox)
{
    const float h = 1.0 / 30.0;
    float3 n, k;
    [unroll]
    for (int ch = 0; ch < 3; ++ch)
    {
        float x = c[ch];
        float lo = max(x - h, 0.0);
        float hi = min(x + h, 1.0);
        n[ch] = sample_filterlut(x.xxx)[ch];
        k[ch] = (sample_filterlut(hi.xxx)[ch] - sample_filterlut(lo.xxx)[ch]) / max(hi - lo, 1e-4);
    }
    return saturate(c + (fox - n) / max(k, 0.5));
}

// E3 2013 filter: the June 2013 demo's grade, fitted to the demo frame against a capture of the same spot in the game
// (dof_cut_frame6242, 2026-10-15: mean CIELAB dE over sky / hills / canyon / cliff / path 18.5 -> 13.6; tests/e3_preview.py,
// same maths): the game's per-area contrast without its colour tint, a cooler white balance, a "polarizer" on bright
// pale blue (sky), warm colours pulled toward neutral (2026-10-15, human: shadows too warm; ground dE 12.4 -> 8.2), deep
// shade darker and neutral (human: the floor; floor-shadow dE 13.9 -> 5.6),
// a gentle S-curve. Weather and haze differences are not a grade and stay.
static const float3 kE3Wb = float3(0.95, 1.0, 1.06);
static const float kE3SCurve = 0.25;
static const float kE3Sat = 1.04;
static const float kE3PolSat = 2.0;
static const float kE3PolDark = 0.55;
static const float kE3WarmDesat = 0.6;   // warm (red over blue) colours lose this much chroma: the release's yellow light
// Hue band of the warm taming (degrees, HSV hue of linear RGB): rises 20-27, falls 50-65. Sand, dry grass and the yellow
// sunlight (~27-36) are tamed; skin (~17), fire (~15) and foliage (70+) keep their colour (2026-10-16, human: E3 2013 made
// faces and the Africa jungle bluish).
static const float4 kE3WarmHue = float4(20.0, 27.0, 50.0, 65.0);

float e3_hue_band(float3 c)
{
    float mx = max(max(c.r, c.g), c.b);
    float mn = min(min(c.r, c.g), c.b);
    float d = max(mx - mn, 1e-6);
    float h = mx == c.r ? 60.0 * (c.g - c.b) / d : (mx == c.g ? 60.0 * ((c.b - c.r) / d + 2.0) : 60.0 * ((c.r - c.g) / d + 4.0));
    h = h < 0.0 ? h + 360.0 : h;
    return smoothstep(kE3WarmHue.x, kE3WarmHue.y, h) * (1.0 - smoothstep(kE3WarmHue.z, kE3WarmHue.w, h));
}
static const float kE3ShadeDark = 0.7;    // deep shade darker and neutral (the demo's floor shadows: less sky fill / haze)
static const float2 kE3ShadeRb = float2(0.2, 0.28);   // deep shade: red gain, blue cut
static const float2 kE3ShadeBand = float2(0.116, 0.696);   // "deep shade" = below this x the frame's average scene light
static const float3 kFilmLuma709 = float3(0.2126, 0.7152, 0.0722);

float3 film_srgb_encode(float3 x)
{
    x = saturate(x);
    return x <= 0.0031308 ? x * 12.92 : 1.055 * pow(x, 1.0 / 2.4) - 0.055;
}

float3 e3_grade(float3 c)
{
    float3 n;
    [unroll]
    for (int ch = 0; ch < 3; ++ch)
    {
        n[ch] = dot(sample_filterlut(c[ch].xxx), kLumaWeights);
    }
    float3 lin = film_srgb_decode(n) * kE3Wb;
    float lum = dot(lin, kFilmLuma709);
    float w = saturate((lin.b - lin.r) / max(lin.b, 1e-4) * 3.0) * saturate(lum * 2.5 - 0.25);
    float ratio = (lin.r - lin.b) / max(lin.r, 1e-4);
    float warm = saturate(ratio * 2.0) * (1.0 - smoothstep(0.85, 0.97, ratio));   // near-pure orange (fire, lamps) keeps its colour
    warm *= e3_hue_band(lin);
    float sat = (kE3Sat + (kE3PolSat - 1.0) * w) * (1.0 - min(kE3WarmDesat * warm, 0.95));
    lin = saturate((lum + (lin - lum) * sat) * (1.0 - kE3PolDark * w));
    // deep shade, relative to the frame's average scene light (film_meter_cs.hlsl state z), so nights keep their shadows
    float4 st = g_filmState.Load(int3(0, 0, 0));
    float avgL = st.y > 0.5 ? exp2(st.z) : 0.259;
    float sh = 1.0 - smoothstep(kE3ShadeBand.x, kE3ShadeBand.y, lum / max(avgL, 1e-5));
    lin *= (1.0 - kE3ShadeDark * sh) * float3(1.0 + kE3ShadeRb.x * sh, 1.0, 1.0 - kE3ShadeRb.y * sh);
    lin = saturate(lin);
    float3 v = film_srgb_encode(lin);
    return saturate(v + kE3SCurve * (v * v * (3.0 - 2.0 * v) - v));
}

float3 film_print(float3 c, float3 fox, float2 uv)
{
    float3 v = lerp(film_fox_colour(c, fox), fox, g_film0.z);
    float3 lin = film_srgb_decode(v);
    // Brightness back to scene light on the brightest channel; the others keep their ratio to it.
    float m = max(max(lin.r, lin.g), lin.b);
    float tn = g_film1.z;
    float l2 = g_filmTables.SampleLevel(inLinearClamp, float2((saturate(m) * (tn - 1.0) + 0.5) / tn, 0.5 / 3.0), 0);
    float3 scene = lin * (exp2(l2) / max(m, 1e-6));
    if (g_film2.x > 0.0)
    {
        scene += g_film2.x * g_filmHal.SampleLevel(inLinearClamp, uv, 0) * kFilmHalRgb;
    }
    float timing = g_film1.w > 0.5 ? g_filmState.Load(int3(0, 0, 0)).x : 0.0;
    scene *= exp2(g_film0.y + timing);
    float3 st = log2(max(scene, 1e-12) / kFilmGrey);
    float n = g_film0.w;
    float3 uvw = (saturate((st - g_film1.x) / g_film1.y) * (n - 1.0) + 0.5) / n;
    return g_filmLut.SampleLevel(inLinearClamp, uvw, 0).rgb;
}

// ---- ADR-0073: the filter system. Scene light -> exposure -> the look's baked table (t20: n^3 RGBA16F, [b][g][r] =
// z y x, log2(light / 0.18) in the display's working space; tools/filter_system.py bake) -> a shared display step ->
// Oklab intensity mix with the game's picture. Same maths as tools/filter_system.py grade (the offline reference).

float3 fs_tpp(float3 x, float3 k)
{
    return x <= k.y ? x : k.y + k.z - 1.0 / (k.x * (max(x, k.y) - k.y + k.z));
}

float3 fs_tpp_inv(float3 y, float3 k)
{
    y = min(y, k.y + k.z - 1e-3 * k.z);
    return y <= k.y ? y : (k.y - k.z) + 1.0 / (k.x * (k.y + k.z - y));
}

// Light from the game's tone curve undone on the brightest channel (the others keep their ratio to it)
float3 fs_untone(float3 lin, float3 k)
{
    float m = max(max(lin.r, lin.g), lin.b);
    return lin * (fs_tpp_inv(m.xxx, k).x / max(m, 1e-6));
}

// UE5 Filmic (TonemapCommon.ush FilmToneMap, defaults slope 0.88, toe 0.55, shoulder 0.26, black clip 0, white clip 0.04)
static const float kUeSlope = 0.88;
static const float kUeToe = 0.55;
static const float kUeShoulder = 0.26;
static const float kUeWhite = 0.04;

float3 fs_ue_curve(float3 x)
{
    const float toeScale = 1.0 - kUeToe;
    const float shScale = 1.0 + kUeWhite - kUeShoulder;
    const float bt = 0.18 / toeScale - 1.0;
    const float toeM = log10(0.18) - 0.5 * log((1.0 + bt) / (1.0 - bt)) * (toeScale / kUeSlope);
    const float straightM = (1.0 - kUeToe) / kUeSlope - toeM;
    const float shM = kUeShoulder / kUeSlope - straightM;
    float3 lc = log10(max(x, 1e-10));
    float3 straight = kUeSlope * (lc + straightM);
    float3 toe = (2.0 * toeScale) / (1.0 + exp((-2.0 * kUeSlope / toeScale) * (lc - toeM)));
    float3 sh = (1.0 + kUeWhite) - (2.0 * shScale) / (1.0 + exp((2.0 * kUeSlope / shScale) * (lc - shM)));
    toe = lc < toeM ? toe : straight;
    sh = lc > shM ? sh : straight;
    float3 t = saturate((lc - toeM) / (shM - toeM));
    // UE: t = ShoulderMatch < ToeMatch ? 1 - t : t. With the defaults the shoulder match IS below the toe match (-0.61 vs
    // -0.39): without the flip the blend runs backwards and everything under the frame average went black (in game
    // 2026-10-29 09:42, MGS DELTA)
    t = shM < toeM ? 1.0 - t : t;
    t = (3.0 - 2.0 * t) * t * t;
    return lerp(toe, sh, t);
}

static const float3x3 kSrgbToAp1 = float3x3(0.6130974024, 0.3395231462, 0.0473794514, 0.0701937225, 0.9163538791, 0.0134523985,
    0.0206155929, 0.1095697729, 0.8698146342);
static const float3x3 kAp1ToSrgb = float3x3(1.7050509927, -0.6217921207, -0.0832588720, -0.1302564175, 1.1408047366, -0.0105483191,
    -0.0240033568, -0.1289689761, 1.1529723329);
// UE's blue correction (0.6) undone after the curve, in AP1 (PostProcessCombineLUTs)
static const float3x3 kUeBlueInvAp1 = float3x3(1.0653718815, 0.0, -0.0653718814, 0.0, 1.2036676240, -0.2036676240, 0.0, 0.0, 1.0);
static const float3 kAp1Y = float3(0.27222872, 0.67408177, 0.05368952);
// HDR: the curve's own slope (log2 / log2) continued from where it gives half paper white, rolled off into the peak
static const float kUeKneeStops = 1.39654;
static const float kUeKneeSlope = 0.69078;

// UE Filmic display: graded light in AP1 -> display light (sRGB, 1 = paper white); HDR continued past the knee
float3 fs_ue_display(float3 y, bool hdr, float peak)
{
    float3 d = fs_ue_curve(y);
    if (hdr)
    {
        float3 u = log2(max(y, 1e-12) / 0.18);
        float3 lin = log2(0.5) + kUeKneeSlope * (u - kUeKneeStops);
        float k = log2(peak) - log2(0.5);
        float3 roll = log2(0.5) + k * tanh(max(lin - log2(0.5), 0.0) / k);
        d = u > kUeKneeStops ? exp2(roll) : d;
    }
    float lum = dot(d, kAp1Y);
    d = max(lum + (d - lum) * 0.93, 0.0);                       // UE's post-desaturation
    d = lerp(d, mul(kUeBlueInvAp1, d), 0.6);
    return max(mul(kAp1ToSrgb, d), 0.0);
}

// Stops that give the frame average the brightness the game's curve gives it, under UE Filmic (bisection on the grey axis)
float fs_ue_keep_avg(float avg, float3 k)
{
    float target = fs_tpp(avg.xxx, k).x;
    float lo = -12.0;
    float hi = 8.0;
    [unroll]
    for (int i = 0; i < 16; ++i)
    {
        float mid = 0.5 * (lo + hi);
        bool below = fs_ue_curve((0.18 * exp2(mid)).xxx).x < target;
        lo = below ? mid : lo;
        hi = below ? hi : mid;
    }
    return clamp(0.5 * (lo + hi) - log2(avg / 0.18), -3.0, 3.0);
}

// The game's display: TppTonemap, then Fox's per-scene LUT grey axis per channel (contrast, no tint); sRGB-encoded out
float3 fs_game_display(float3 y, float3 k)
{
    float3 v = film_srgb_encode(saturate(fs_tpp(y, k)));
    float3 o;
    [unroll]
    for (int ch = 0; ch < 3; ++ch)
    {
        o[ch] = dot(sample_filterlut(v[ch].xxx), kLumaWeights);
    }
    return o;
}

float3 fs_oklab(float3 c)
{
    float3 lms = mul(float3x3(0.4122214708, 0.5363325363, 0.0514459929, 0.2119034982, 0.6806995451, 0.1073969566,
        0.0883024619, 0.2817188376, 0.6299787005), max(c, 0.0));
    lms = pow(lms, 1.0 / 3.0);
    return mul(float3x3(0.2104542553, 0.7936177850, -0.0040720468, 1.9779984951, -2.4285922050, 0.4505937099,
        0.0259040371, 0.7827717662, -0.8086757660), lms);
}

float3 fs_oklab_inv(float3 lab)
{
    float3 lms = mul(float3x3(1.0, 0.3963377774, 0.2158037573, 1.0, -0.1055613458, -0.0638541728, 1.0, -0.0894841775,
        -1.2914855480), lab);
    lms = lms * lms * lms;
    return max(mul(float3x3(4.0767416621, -3.3077115913, 0.2309699292, -1.2684380046, 2.6097574011, -0.3413193965,
        -0.0041960863, -0.7034186147, 1.7076147010), lms), 0.0);
}

// The look applied to scene light L. Returns display light (linear sRGB, 1 = paper white); `hdr`: continued past
// paper white (UE Filmic) or the game's HDR form (the light its curve took, given back).
float3 fs_filter(float3 L, float3 k, bool hdr, float peak)
{
    float4 st = g_filmState.Load(int3(0, 0, 0));
    float avg = st.y > 0.5 ? exp2(st.z) : 0.18;
    float stops = g_film3.y + (g_film2.z > 1.5 ? fs_ue_keep_avg(avg, k) : 0.0);
    float norm = pow(max(avg, 1e-6) / 0.18, g_film3.x);
    float3 x = L * exp2(stops) / norm;
    float n = g_film0.w;
    float3 uvw = (saturate((log2(max(x, 1e-12) / 0.18) - g_film3.z) / g_film3.w) * (n - 1.0) + 0.5) / n;
    float4 t = g_filmLut.SampleLevel(inLinearClamp, uvw, 0);
    // alpha: the stops of the look that are a daylight move (E3's darker cast shadows, am. 3), taken back out as the
    // frame average falls to night (filter_system.py day_weight)
    float day = smoothstep(-5.5, -3.0, log2(max(avg, 1e-6)));
    float3 y = 0.18 * exp2(t.rgb - t.a * (1.0 - day)) * norm;
    float3 d;
    if (g_film2.z > 1.5)
    {
        d = fs_ue_display(y, hdr, peak);
    }
    else
    {
        d = film_srgb_decode(fs_game_display(y, k));
        float taken = hdr ? max(dot(y, kFilmLuma709) - dot(saturate(fs_tpp(y, k)), kFilmLuma709), 0.0) : 0.0;
        float gl = dot(d, kFilmLuma709);
        d = gl > 0.0 ? d * ((gl + taken) / gl) : d;
    }
    return d;
}

float3 fs_mix(float3 game, float3 filt, float a)
{
    return fs_oklab_inv(lerp(fs_oklab(game), fs_oklab(filt), saturate(a)));
}
#endif

#if MGSVCS_EYE
StructuredBuffer<float4> g_eyeCurve : register(t24);   // [0] = TppTonemap (a, T, b) of this frame's combine, the eye factor

float3 eye_srgb_decode(float3 v)
{
    v = saturate(v);
    return v <= 0.04045 ? v / 12.92 : pow((v + 0.055) / 1.055, 2.4);
}

float3 eye_srgb_encode(float3 x)
{
    x = saturate(x);
    return x <= 0.0031308 ? x * 12.92 : 1.055 * pow(x, 1.0 / 2.4) - 0.055;
}

// The combine wrote TppTonemap(light) through an sRGB view of its 8-bit target: up to T the light itself, then
// T + b - 1 / (a (x - T + b)), which approaches T + b. Undone (x = T - b + 1 / (a (T + b - y))), scaled, done again. The
// 8-bit target clipped at 1 (light 4 with the usual curve), so a clipped highlight comes back as that light.
float3 eye_apply(float3 image)
{
    float4 e = g_eyeCurve[0];
    if (!(e.x > 0.0 && e.z > 0.0 && e.w > 0.0) || abs(e.w - 1.0) < 1e-4)
    {
        return image;
    }
    float top = e.y + e.z;
    float3 y = min(eye_srgb_decode(image), top - 1e-3 * e.z);
    float3 x = y <= e.y ? y : (e.y - e.z) + 1.0 / (e.x * (top - y));
    x *= e.w;
    float3 t = x <= e.y ? x : top - 1.0 / (e.x * (x - e.y + e.z));
    return eye_srgb_encode(t);
}
#endif

#if MGSVCS_HDR
StructuredBuffer<float4> g_hdrCurve : register(t8);   // the add-on's capture of the combine's TppTonemap (a, T, b)
static const float3 kHdrLuma709 = float3(0.2126, 0.7152, 0.0722);

float3 hdr_srgb_decode(float3 c)
{
    c = max(c, 0.0);
    return c <= 0.04045 ? c / 12.92 : pow((c + 0.055) / 1.055, 2.4);
}

float3 hdr_srgb_encode(float3 c)
{
    c = max(c, 0.0);
    return c <= 0.0031308 ? c * 12.92 : 1.055 * pow(c, 1.0 / 2.4) - 0.055;
}

float3 hdr_tonemap(float3 x)
{
    float4 k = g_hdrCurve[0];
    if (!(k.x > 0.0 && k.z > 0.0))
    {
        return x;
    }
    return x <= k.y ? x : k.y + k.z - 1.0 / (k.x * (max(x, k.y) - k.y + k.z));
}

#if MGSVCS_EYE
float hdr_eye_factor()
{
    float k = g_eyeCurve[0].w;
    return k > 0.0 ? k : 1.0;
}
#endif
#endif

// Interleaved gradient noise (Jimenez 2014): cheap, evenly spread per pixel.
float ign(float2 p)
{
    return frac(52.9829189 * frac(dot(p, float2(0.06711056, 0.00583715))));
}

float4 main(float4 position : SV_Position) : SV_Target
{
    uint w = 1;
    uint h = 1;
    inImage.GetDimensions(w, h);
    float2 size = float2((float)max(w, 1u), (float)max(h, 1u));
    int2 px = clamp(int2(position.xy), int2(0, 0), int2(size) - 1);

    // Image is gamma-2 encoded; square to get (approximately) linear.
#if MGSVCS_HDR
    float3 light = min(hdr_srgb_decode(inImage.Load(int3(px, 0)).rgb), 65504.0);
#if MGSVCS_EYE
    light *= hdr_eye_factor();
#endif
    float3 toned = saturate(hdr_tonemap(light));
    float3 c0 = hdr_srgb_encode(toned);   // the image the game would have graded
#else
    float3 c0 = inImage.Load(int3(px, 0)).rgb;
#if MGSVCS_EYE
    c0 = eye_apply(c0);
#endif
#endif
    float3 c0enc = c0;   // the image before the bloom (the filter system takes the bloom's light from the difference)
    c0 *= c0;

    // Bloom: bilinear, offset by 2 full-res pixels (Fox: pixelSize * 4 * 0.5), capped at 0.5.
    float2 uv = position.xy / size + 2.0 / size;
    float3 c1 = min(inBloom.SampleLevel(inLinearClamp, uv, 0).rgb, 0.5);

    // Screen blend: bright areas cannot exceed 1, so bloom softens instead of clipping.
    float3 c = saturate(c0 + c1 - c0 * c1);

    // Back to gamma-2 (Fox: c * rsqrt(max(c, 1/512))).
    c = c * rsqrt(max(c, 1.0 / 512.0));

    float3 rgb = sample_filterlut(c);
#if MGSVCS_FILM
    if (g_film2.y > 1.5)
    {
        // ADR-0073 filter system: scene light, the look, the shared display, Oklab mix with the game's own picture
#if MGSVCS_HDR
        float4 fk = g_hdrCurve[0];
        float3 k = (fk.x > 0.0 && fk.z > 0.0) ? fk.xyz : float3(4.9, 0.6, 0.45);
        float3 L = light + max(fs_untone(hdr_srgb_decode(c), k) - fs_untone(hdr_srgb_decode(c0enc), k), 0.0);
        float3 gameD = hdr_srgb_decode(rgb);
        float gTaken = max(dot(light, kHdrLuma709) - dot(toned, kHdrLuma709), 0.0);
        float gl = dot(gameD, kHdrLuma709);
        gameD = gl > 0.0 ? gameD * ((gl + gTaken) / gl) : gameD;
        float3 outD = fs_mix(gameD, fs_filter(L, k, true, max(g_film2.w, 1.0)), g_film0.x);
        return float4(hdr_srgb_encode(outD), dot(rgb, kLumaWeights));
#else
        float3 k = float3(4.9, 0.6, 0.45);
#if MGSVCS_EYE
        float4 ek = g_eyeCurve[0];
        k = (ek.x > 0.0 && ek.z > 0.0) ? ek.xyz : k;
#endif
        float3 L = fs_untone(film_srgb_decode(c), k);
        rgb = film_srgb_encode(fs_mix(film_srgb_decode(rgb), fs_filter(L, k, false, 1.0), g_film0.x));
#endif
    }
    else
    {
        rgb = lerp(rgb, g_film2.y > 0.5 ? e3_grade(c) : film_print(c, rgb, position.xy / size), saturate(g_film0.x));
    }
#endif

#if !MGSVCS_FILM
    // Saturation around Fox's own luma weights, then contrast around mid-grey (output encoding).
    float grey = dot(rgb, kLumaWeights);
    rgb = lerp(grey.xxx, rgb, MGSVCS_GRADE_SATURATION);
    rgb = saturate((rgb - 0.5) * MGSVCS_GRADE_CONTRAST + 0.5);
#endif

    // Fox writes alpha = luma; later passes may read it. Keep it before dither.
    float lum = dot(rgb, kLumaWeights);

#if MGSVCS_HDR
    // the light the curve took, given back on top of the grade (the add-on's HDR grade does the same)
    float3 graded = hdr_srgb_decode(rgb);
    float taken = max(dot(light, kHdrLuma709) - dot(toned, kHdrLuma709), 0.0);
    float gradedLum = dot(graded, kHdrLuma709);
    float scale = gradedLum > 0.0 ? (gradedLum + taken) / gradedLum : 0.0;
    return float4(hdr_srgb_encode(graded * scale), lum);
#endif

#if MGSVCS_GRADE_DITHER
    // Triangular noise of ±1 step of 8-bit (1/255) so LUT gradients do not band.
    float n = ign(position.xy) + ign(position.xy + float2(47.0, 17.0)) - 1.0;
    rgb = saturate(rgb + n / 255.0);
#endif
    return float4(rgb, lum);
}
