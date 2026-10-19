// Volumetric clouds (atmosphere stage 5): shared model. Written from the published techniques, no code copied:
//   Schneider & Vos 2015 / Schneider 2017 (Guerrilla, "Nubis"): weather map + height gradient by cloud type, Perlin-Worley base
//   shape eroded by Worley detail, dual-lobe phase, powder term;
//   Wrenninge et al. 2013 / Hillaire 2016 (Frostbite): multiple scattering as octaves (a^i scattering, b^i extinction, c^i
//   anisotropy), energy-conserving integration of each step.
// Look target (human 2026-10-13): Red Dead Redemption 2 - tall cumulus with flat bases, bright sun-lit tops, blue-grey undersides,
// thin cirrus high above, distant clouds fading into the haze.
// Units: metres for the clouds, km for the atmosphere look-ups (atmo_sky.hlsli). World up = +Y (Fox's world, y ~ metres above sea
// level); the planet centre is kAtmoRg km below y = 0. Light: radiance for a sun of illuminance 1 above the air (as the sky model).
#ifndef CLOUD_COMMON_HLSLI
#define CLOUD_COMMON_HLSLI

#include "atmo_sky.hlsli"

cbuffer cClouds : register(b4)
{
    float4 g_cLayer;   // x cloud base altitude (m), y highest cloud top (m), z weather map tile (m), w cirrus altitude (m)
    float4 g_cWind;    // xy wind offset of the weather + shapes (m), zw extra offset of the detail noise (m)
    float4 g_cShape;   // x base noise tile (m), y detail noise tile (m), z detail erosion (0..1), w extinction of full density (1/m)
    float4 g_cWeather; // x coverage (0..1), y type (0 stratus, 0.5 cumulus, 1 cumulonimbus), z wetness (rain: darker, denser), w cirrus
    float4 g_cPhase;   // x forward g, y backward g, z backward weight, w multiple-scattering octave factor (a = b = c, 0..0.9)
    float4 g_cLight;   // x ambient scale, y powder strength, z sun scale, w haze (Mie scale of the air in front of the clouds)
    float4 g_cSun;     // xyz world direction to the sun (or moon; preview), w formation time (s, formation v2: wraps at 10 000)
    float4 g_cCamPos;  // xyz camera world position (m), w frame index (jitter)
    float4 g_cCamR;    // xyz camera right x tan(half horizontal fov), w mid-level sheet amount (formation v2)
    float4 g_cCamU;    // xyz camera up x tan(half vertical fov), w mid-level sheet altitude (m)
    float4 g_cCamF;    // xyz camera forward, w 1 = formation v2 ([clouds] formation, Lighting v1 S4)
    float4 g_cView;    // xy output size (pixels), z longest step (m), w longest march (m)
    float4 g_cGame;    // game only: x sample pattern 0..3 (which pixel of each 2x2 block is marched), y history valid,
                       // z fresh-sample blend, w history fade toward the coarse image (pixels not marched this frame)
    float4 g_cHaze;    // our fog's air on the clouds (0 = the model's air only): x haze extinction near the ground (1/m, x the
                       // fog's strength), y 1 = the haze is ours (its colour from the sky light under the clouds, [3]),
                       // z ground fog extinction (1/m), w its scale height (m)
};

#ifdef CLOUD_GAME
// In the game the camera and the sun come from the GPU: Fox's cPSScene (rows 8..10 view axes in world space with the view
// translation in w, 20 eye position, 21 inverse projection x / y) and the atmosphere state (atmo_sky_cs pass 0: [0] sun / moon).
cbuffer cPSScene : register(b2)
{
    float4 g_scene[30];
};
StructuredBuffer<float4> g_cloudAtmo : register(t26);
#endif
#ifndef CLOUD_SUN_ROW
#define CLOUD_SUN_ROW 25   // the sun the model is lit by (atmo_sky_cs pass 0: the visible sky's sun with [lighting] true_sun)
#endif

Texture3D<float4> g_cloudBase : register(t20);    // 128^3: r Perlin-Worley, gba Worley fbm at 3 frequencies
Texture3D<float4> g_cloudDetail : register(t21);  // 32^3: rgb Worley fbm at 3 frequencies
Texture2D<float4> g_cloudWeather : register(t22); // r coverage field, g type field, b wetness field, a cirrus field (all 0..1)
Texture2D<float4> g_cloudTrans : register(t23);   // the atmosphere's transmittance LUT (atmo_sky_cs pass 1)
Texture2D<float4> g_cloudSky : register(t24);     // the atmosphere's sky view LUT (atmo_sky_cs pass 3)
StructuredBuffer<float4> g_cloudAmb : register(t25); // cloud_light_cs: [0] sky above, [1] light from below, [2] sun at the base
SamplerState g_cloudWrap : register(s4);
SamplerState g_cloudClamp : register(s5);

static const float kCloudRg = kAtmoRg * 1000.0;   // ground radius (m)
static float3 s_cloudSun = float3(0.0, 1.0, 0.0);   // world direction to the sun (or moon): CloudInit()

void CloudInit()
{
#ifdef CLOUD_GAME
    float4 st = g_cloudAtmo[CLOUD_SUN_ROW];
    s_cloudSun = st.w > 0.5 ? normalize(st.xyz) : float3(0.0, 1.0, 0.0);
#else
    s_cloudSun = normalize(g_cSun.xyz);
#endif
}

// the camera: position and the world vectors that turn a screen position (ndc x right, y UP) into a view ray F + x R + y U
void CloudCamera(out float3 pos, out float3 R, out float3 U, out float3 F)
{
#ifdef CLOUD_GAME
    pos = g_scene[20].xyz;
    R = g_scene[8].xyz * g_scene[21].x;
    U = g_scene[9].xyz * g_scene[21].y;
    F = g_scene[10].xyz;
#else
    pos = g_cCamPos.xyz;
    R = g_cCamR.xyz;
    U = g_cCamU.xyz;
    F = g_cCamF.xyz;
#endif
}

float CloudRemap(float v, float lo, float hi, float nlo, float nhi)
{
    return nlo + (v - lo) / max(hi - lo, 1e-5) * (nhi - nlo);
}

// position relative to the planet centre (m)
float3 CloudPlanet(float3 p)
{
    return float3(p.x, p.y + kCloudRg, p.z);
}

float CloudAltitude(float3 p)
{
    return length(CloudPlanet(p)) - kCloudRg;
}

// both roots of the ray against the sphere of radius R around the planet centre; false = miss
bool CloudSphere(float3 o, float3 d, float R, out float t0, out float t1)
{
    float b = dot(o, d);
    float c = dot(o, o) - R * R;
    float disc = b * b - c;
    t0 = 0.0;
    t1 = -1.0;
    if (disc < 0.0)
    {
        return false;
    }
    float s = sqrt(disc);
    t0 = -b - s;
    t1 = -b + s;
    return true;
}

// first stretch of the ray inside the cloud shell [base, top]; tMax = opaque geometry. false = none
bool CloudSegment(float3 pos, float3 d, float tMax, out float tA, out float tB)
{
    float3 o = CloudPlanet(pos);
    float r = length(o);
    float rB = kCloudRg + g_cLayer.x;
    float rT = kCloudRg + g_cLayer.y;
    float b0, b1, u0, u1, g0, g1;
    bool hitB = CloudSphere(o, d, rB, b0, b1);
    bool hitT = CloudSphere(o, d, rT, u0, u1);
    bool hitG = CloudSphere(o, d, kCloudRg, g0, g1) && g0 > 0.0;
    tA = 0.0;
    tB = -1.0;
    if (r < rB)
    {
        if (hitG)
        {
            return false;
        }
        tA = b1;
        tB = u1;
    }
    else if (r <= rT)
    {
        tA = 0.0;
        tB = (hitB && b0 > 0.0) ? b0 : u1;
    }
    else
    {
        if (!hitT || u0 < 0.0)
        {
            return false;
        }
        tA = u0;
        tB = (hitB && b0 > 0.0) ? b0 : u1;
    }
    tB = min(tB, tMax);
    return tB > tA;
}

// ---- weather ----
struct CloudWx
{
    float cover;  // local coverage 0..1
    float type;   // local type 0..1
    float wet;    // local wetness 0..1
    float cirrus; // local cirrus density 0..1
};

// formation v2 ([clouds] formation): g_cCamF.w = 1
bool CloudV2()
{
    return g_cCamF.w > 0.5;
}

CloudWx CloudWeatherAt(float2 xz)
{
    float4 w = g_cloudWeather.SampleLevel(g_cloudWrap, (xz - g_cWind.xy) / g_cLayer.z, 0);
    float cov = g_cWeather.x;
    CloudWx o;
    // the map holds variation around 0.5; the weather's coverage moves the threshold, so weather changes need no new map
    // regional variation (cloudier and clearer areas); an overcast sky closes up, so the variation fades out toward full cover
    float spread = lerp(0.9, 0.1, smoothstep(0.75, 1.0, cov));
    float field = w.r;
    float typeVar = (w.g - 0.5) * 0.35;   // one family per weather (0.6 mixed flat and towering clouds: human 2026-10-19)
    if (CloudV2())
    {
        // (1) a second copy of the field, smaller, turned and drifting across the wind (1.44 m/s each way: a whole tile in the
        // 10 000 s the time wraps at): where the two meet, clouds form; where they part, they dissolve, so cells grow and fade
        // over minutes instead of sliding past unchanged. (2) a field 4x larger: banks and clear stretches tens of km wide,
        // so the sky differs by direction; it fades out toward overcast
        float tm = g_cSun.w;
        float2 x2 = float2(0.8 * xz.x - 0.6 * xz.y, 0.6 * xz.x + 0.8 * xz.y) - g_cWind.xy * 0.7 + float2(1.44, -1.44) * tm;
        float4 w2 = g_cloudWeather.SampleLevel(g_cloudWrap, x2 / (g_cLayer.z * 0.45), 0);
        float macro = g_cloudWeather.SampleLevel(g_cloudWrap, (xz - g_cWind.xy * 0.35) / (g_cLayer.z * 4.0) + 0.37, 0).r;
        field = 0.5 + (lerp(w.r, w2.r, 0.45) - 0.5) * 1.35;   // two fields average toward 0.5: back to one field's spread
        field += (macro - 0.5) * lerp(0.35, 0.1, smoothstep(0.7, 1.0, cov));   // 0.7 drew long dense bands
        typeVar = (lerp(w.g, w2.g, 0.5) - 0.5) * 0.35;
        // an overcast deck (rain, fog) stays closed: the extra variation fades out toward full cover (it opened sunlit gaps
        // in the rain deck, preview 2026-10-18)
        field = lerp(field, w.r, smoothstep(0.8, 0.95, cov));
    }
    o.cover = saturate(cov + (field - 0.5) * spread) * saturate(cov * 6.0);
    o.type = saturate(g_cWeather.y + typeVar);
    if (CloudV2())
    {
        // convective weathers (cumulus types): the densest parts of a field grow into towers (congestus), its edges stay low
        // (humilis); stratus decks and storms keep their type
        float conv = smoothstep(0.35, 0.5, g_cWeather.y) * (1.0 - smoothstep(0.85, 0.95, g_cWeather.y)) *
            (1.0 - smoothstep(0.6, 0.85, cov));   // not inside a deck
        o.type = saturate(o.type + conv * 0.2 * (o.cover - 0.45));
        // a deck (rain, fog: near-full cover) keeps its weather's coverage everywhere: with the boil a thin spot opened into a
        // sunlit hole in the rain deck (preview 2026-10-18); real nimbostratus has none
        o.cover = lerp(o.cover, max(o.cover, cov), smoothstep(0.85, 0.97, cov));
    }
    o.wet = saturate(g_cWeather.z + (w.b - 0.5) * 0.5) * o.cover;
    o.cirrus = g_cWeather.w * saturate((w.a - 0.35) * 2.2);
    return o;
}

// the top of the cloud at this type: stratus 0.5 km thick, cumulus 1.6 km, cumulonimbus up to the layer top; x coverage (domes)
float CloudTopOf(float type, float cover)
{
    float thick = type < 0.5 ? lerp(500.0, 1600.0, type * 2.0) : lerp(1600.0, g_cLayer.y - g_cLayer.x, (type - 0.5) * 2.0);
    return g_cLayer.x + thick * lerp(0.6, 1.0, saturate(cover));
}

// vertical profile 0..1 at height fraction h within the cloud's own thickness: a quick fade-in at the flat base, full through the
// body, a rounded (circular) fall-off at the top; stratus fades over more of its thickness
float CloudProfile(float h, float type)
{
    float fadeIn = lerp(0.2, 0.1, saturate(type * 2.0));
    float topStart = lerp(0.35, 0.65, saturate(type * 2.0));
    float x = saturate((h - topStart) / (1.0 - topStart));
    float top = sqrt(saturate(1.0 - x * x));
    if (CloudV2())
    {
        // an anvil (cumulonimbus) ends in a flat top under the tropopause: full almost to the top, then a short fall-off
        float anvil = smoothstep(0.82, 0.97, type);
        float x8 = x * x;
        x8 *= x8;
        top = lerp(top, saturate(1.0 - x8 * x8), anvil);
    }
    return saturate(h / fadeIn) * top;
}

// density 0..1 (x g_cShape.w = extinction). detail = 0 skips the erosion (light rays far from the sample, shadows)
float CloudDensity(float3 p, float alt, CloudWx wx, float detail)
{
    if (wx.cover <= 0.001)
    {
        return 0.0;
    }
    // each cloud is as tall as its coverage allows: thin coverage at a cell's edge = a low cloud, so cells grow into domes
    float top = CloudTopOf(wx.type, wx.cover);
    float h = (alt - g_cLayer.x) / max(top - g_cLayer.x, 1.0);
    if (h <= 0.0 || h >= 1.0)
    {
        return 0.0;
    }
    float3 q = p;
    q.xz -= g_cWind.xy + (alt - g_cLayer.x) * 0.15 * normalize(g_cWind.xy + 1e-3);   // tops lean downwind
    const bool v2 = CloudV2();
    if (v2)
    {
        // boil (formation v2): the shape noise rises through the cloud at 0.7 m/s (a whole 7 km tile in the 10 000 s the time
        // wraps at): puffs grow from the base and round off into the narrowing tops, so cumulus changes as you watch
        q.y -= g_cSun.w * 0.7;
    }
    // turned 23 degrees off the world axes and stretched slightly: the noise tile's repeats do not line up in rows far away
    q.xz = float2(0.9205 * q.x - 0.3907 * q.z, 0.3907 * q.x + 0.9205 * q.z) * float2(1.0, 0.83);
    float4 n = g_cloudBase.SampleLevel(g_cloudWrap, q / g_cShape.x, 0);
    float wfbm = n.g * 0.625 + n.b * 0.25 + n.a * 0.125;
    // shape noise (stretched 0..1 at generation), its Worley fbm adds the billows
    float shape = n.r * lerp(0.7, 1.0, wfbm);
    // coverage = the share of the noise that becomes cloud: the threshold. It rises with height, so higher up only the noise's
    // densest cores remain: each puff narrows into a rounded dome
    float thr = 1.0 - wx.cover * (1.0 - 0.55 * h * h);
    if (v2)
    {
        // an anvil spreads out again under its flat top (cumulonimbus): wider than the tower below it
        thr -= wx.cover * 0.75 * smoothstep(0.82, 0.97, wx.type) * smoothstep(0.7, 0.92, h);
    }
    float base = saturate(CloudRemap(shape, thr, min(thr + 0.35, 1.0), 0.0, 1.0)) * CloudProfile(h, wx.type);
    if (v2)
    {
        // a deck (rain, fog: the weather near full cover) is continuous: a density floor through its whole depth, the noise
        // only textures it (thin spots opened sunlit holes in the rain deck, preview 2026-10-18)
        base = max(base, 0.3 * smoothstep(0.85, 0.97, g_cWeather.x) * CloudProfile(h, wx.type));
    }
    if (base <= 0.0)
    {
        return 0.0;
    }
    if (detail > 0.0)
    {
        float3 dq = p;
        dq.xz -= g_cWind.xy + g_cWind.zw;
        dq.y -= v2 ? g_cSun.w * 1.4 : 0.0;   // the billows rise too (28 detail tiles per wrap)
        float3 dn = g_cloudDetail.SampleLevel(g_cloudWrap, dq / g_cShape.y, 0).rgb;
        float dfbm = dn.r * 0.625 + dn.g * 0.25 + dn.b * 0.125;
        // wispy (inverted) near the base, billowy near the top
        float dmod = lerp(dfbm, 1.0 - dfbm, saturate(h * 6.0));
        base = saturate(CloudRemap(base, dmod * g_cShape.z * detail, 1.0, 0.0, 1.0));
    }
    // rain clouds are denser
    return base * (1.0 + wx.wet * 1.5);
}

// The diffuse light deep in a thick cloud (or under a deck), as a phase-like factor on the sunlight above the air: the two-stream
// estimate of the downward diffuse flux at vertical optical depth tauV, 1 / (1 + 0.75 (1 - g) tauV) with g = 0.85, of the flux
// mu_s x E entering the top, seen as an isotropic radiance (/ pi). tauL = the depth along the sun ray (x mu_s = vertical).
// Before (2026-10-13): 0.5 x 1/(4 pi) / (1 + 0.15 tauL), ~8x darker at a deck's base: a deck's underside came out ~0.13 of
// the clear sky's light where real overcast is about as bright (preview 2026-10-19).
float CloudDiffuseFloor(float tauL)
{
    float mu = max(s_cloudSun.y, 0.05);
    return mu / kAtmoPi / (1.0 + 0.1125 * tauL * mu);
}

float CloudHG(float c, float g)
{
    float g2 = g * g;
    return (1.0 - g2) / (4.0 * kAtmoPi * pow(max(1.0 + g2 - 2.0 * g * c, 1e-4), 1.5));
}

float CloudPhase(float c, float k)   // dual lobe; k shrinks the anisotropy for the higher scattering octaves
{
    return lerp(CloudHG(c, g_cPhase.x * k), CloudHG(c, g_cPhase.y * k), g_cPhase.z);
}

// sunlight above the air -> at altitude alt (m), through the sky model's air (km LUT); 0 in the earth's shadow
float3 CloudSunAt(float3 p)
{
    float3 o = CloudPlanet(p);
    float r = length(o);
    float mu = dot(o / r, s_cloudSun);
    float g0, g1;
    if (CloudSphere(o, s_cloudSun, kCloudRg, g0, g1) && g0 > 0.0)
    {
        return 0.0;
    }
    return g_cloudTrans.SampleLevel(g_cloudClamp, AtmoTransUv(r * 0.001, mu), 0).rgb * g_cLight.z;
}

// optical depth toward the sun from p: 6 steps growing x2 (30 m .. 1.9 km), the last 3 without detail
float CloudSunDepth(float3 p)
{
    float tau = 0.0;
    float t = 0.0;
    float ds = 30.0;
    [loop]
    for (int i = 0; i < 6; ++i)
    {
        float3 q = p + s_cloudSun * (t + 0.5 * ds);
        float alt = CloudAltitude(q);
        if (alt > g_cLayer.y)
        {
            break;
        }
        CloudWx wx = CloudWeatherAt(q.xz);
        tau += CloudDensity(q, alt, wx, i < 3 ? 1.0 : 0.0) * ds;
        t += ds;
        ds *= 2.0;
    }
    return tau * g_cShape.w;
}

// transmittance of the cloud layer toward the sun from a point below or inside it (cloud shadows on the ground and in the air)
float CloudShadowT(float3 p)
{
    float3 o = CloudPlanet(p);
    float b0, b1, u0, u1;
    // up to the tallest cloud this weather makes (type + its spread and towers), not the 9 km layer top: 16 even steps over
    // ~10 km were 650 m apart, so small fair-weather clouds fell between them and cast almost no shadow (human 2026-10-19:
    // "if a cloud passes the sun it doesn't cast a shadow, only when the sky is covered")
    const float topMax = min(CloudTopOf(saturate(g_cWeather.y + 0.3), 1.0) + 200.0, g_cLayer.y);
    CloudSphere(o, s_cloudSun, kCloudRg + g_cLayer.x, b0, b1);
    CloudSphere(o, s_cloudSun, kCloudRg + topMax, u0, u1);
    float tA = max(b1, 0.0);
    float tB = u1;
    if (CloudAltitude(p) >= g_cLayer.x)
    {
        tA = 0.0;
    }
    if (tB <= tA)
    {
        return 1.0;
    }
    // 24 steps spaced t = L u^2: a few metres apart at the base, where the clouds are, wider toward the top
    const int N = 24;
    float len = min(tB - tA, 12000.0);
    float tau = 0.0;
    float tPrev = 0.0;
    [loop]
    for (int i = 0; i < N; ++i)
    {
        float u1s = (i + 1.0) / N;
        float t1 = len * u1s * u1s;
        float ds = t1 - tPrev;
        float3 q = p + s_cloudSun * (tA + tPrev + 0.5 * ds);
        tPrev = t1;
        tau += CloudDensity(q, CloudAltitude(q), CloudWeatherAt(q.xz), 0.0) * ds;
    }
    return exp(-tau * g_cShape.w);
}

// transmittance of the air over a ray stretch of length t (m) from pos along d: Rayleigh 8 km + Mie 1.2 km scale heights,
// the sky model's coefficients (atmo_sky_cs Medium) with the haze scale
float3 CloudAirT(float3 pos, float3 d, float t)
{
    const int N = 8;
    float ds = t / N * 0.001;   // km
    float3 tau = 0.0;
    [unroll]
    for (int i = 0; i < N; ++i)
    {
        float h = max(CloudAltitude(pos + d * (t * (i + 0.5) / N)), 0.0) * 0.001;
        float3 ray = float3(5.802, 13.558, 33.1) * 1e-3 * exp(-h / 8.0);
        float mie = (3.996e-3 + 4.40e-3 * 1.1) * g_cLight.w * exp(-h / 1.2);
        tau += (ray + mie) * ds;
    }
    return exp(-tau);
}

// The air between the camera and a point t metres along d. With our fog running (g_cHaze.x > 0) it is the land's own haze: the
// model's Rayleigh + our fog's haze (scale height 1.2 km) and ground fog, integrated in closed form along the ray (heights from
// the camera), in place of the model's Mie, so distant clouds fade as the distant land does (human 2026-10-19: "shouldn't the
// haze apply to clouds too, so they become more faded as distance goes by?"). Without it: CloudAirT.
float3 CloudAirHazeT(float3 pos, float3 d, float t)
{
    if (g_cHaze.x <= 0.0 && g_cHaze.z <= 0.0)
    {
        return CloudAirT(pos, d, t);
    }
    const int N = 8;
    float ds = t / N * 0.001;   // km
    float3 tauR = 0.0;
    [unroll]
    for (int i = 0; i < N; ++i)
    {
        float h = max(CloudAltitude(pos + d * (t * (i + 0.5) / N)), 0.0) * 0.001;
        tauR += float3(5.802, 13.558, 33.1) * 1e-3 * exp(-h / 8.0) * ds;
    }
    float mu = d.y;
    float tm = min(t, 200000.0);
    float hazeH = 1200.0;
    float fogH = max(g_cHaze.w, 1.0);
    float tauH = abs(mu) * tm > 1.0 ? g_cHaze.x * hazeH / mu * (1.0 - exp(-tm * mu / hazeH)) : g_cHaze.x * tm;
    float tauF = abs(mu) * tm > 1.0 ? g_cHaze.z * fogH / mu * (1.0 - exp(-tm * mu / fogH)) : g_cHaze.z * tm;
    return exp(-tauR - max(tauH, 0.0) - max(tauF, 0.0));
}

float3 CloudSkyDir(float3 d)
{
    return AtmoSkyLut(g_cloudSky, g_cloudClamp, d, s_cloudSun) * g_cLight.z;
}

#endif
