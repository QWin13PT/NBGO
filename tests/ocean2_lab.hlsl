// Ocean lab, ocean v2 (the GodotOceanWaves port): the draw shaders around src/shaders/common/ocean2_surface.hlsli, with
// Godot's environment as the GodotOceanWaves demo scene sets it up (main.tscn): panorama sky (assets/skybox.png),
// ambient + reflections from that sky, depth fog 200-350 m (curve 0.25) with aerial perspective 0.626 and sun scatter,
// Filmic tone mapping (white 1), then brightness 0.85 / contrast 1.07 / saturation 1.5 in sRGB (Godot's apply_bcs).
// Entry points: grid_vs (camera-centred polar grid, our own), water_ps, sky_vs / sky_ps (fullscreen).

#include "ocean2_surface.hlsli"

cbuffer cOcean2Lab : register(b0)
{
    float4 g_pv[4];        // view-projection (rows)
    float4 g_view[4];      // view (rows; Godot-like: x right, y up, z backward)
    float4 g_eye;          // xyz camera, w time
    float4 g_sun;          // xyz toward the sun, w energy (Godot: x pi)
    float4 g_sunColor;     // rgb, w ambient (sky) energy
    float4 g_water;        // rgb linear water colour, w roughness
    float4 g_foam;         // rgb linear foam colour, w normal strength
    float4 g_fog;          // x begin, y end, z curve, w density (0 = off)
    float4 g_fogColor;     // rgb linear, w aerial perspective
    float4 g_tone;         // x exposure, y brightness, z contrast, w saturation
    float4 g_misc;         // x cascades, y map size, z sky rotation (rad), w fog sun scatter
    float4 g_scales[4];    // per cascade: 1 / tile, 1 / tile, displacement scale, normal scale
    float4 g_camRight;     // xyz, w 1 / fx
    float4 g_camUp;        // xyz, w 1 / fy
    float4 g_camFwd;       // xyz (view direction), w debug view
    float4 g_scene;        // x platform on, y contact foam width (m), z contact foam strength, w near plane (reversed Z)
    float4 g_far;          // x waves to (m, 0 = Godot's 150 m falloff), y far roughness, z tiling breakup
};

Texture2DArray g_displacements : register(t0);
Texture2DArray g_normals : register(t1);
Texture2D g_sky : register(t2);
Texture2D<float> g_sceneZ : register(t3);   // view depth of the platform drawn before the water (0 = none)
SamplerState g_linearWrap : register(s0);
SamplerState g_skySampler : register(s1);   // linear, wrap u, clamp v

Ocean2Params LabParams()
{
    Ocean2Params p;
    [unroll]
    for (int i = 0; i < OCEAN2_MAX_CASCADES; ++i) p.scales[i] = g_scales[i];
    p.numCascades = (uint)g_misc.x;
    p.mapSize = g_misc.y;
    p.roughness = g_water.w;
    p.normalStrength = g_foam.w;
    p.waterColor = g_water.rgb;
    p.foamColor = g_foam.rgb;
    p.farEnd = g_far.x;
    p.farRoughness = g_far.y;
    p.antiTile = g_far.z;
    return p;
}

// Godot's panorama mapping (sky.glsl): u = atan(x, -z) / 2pi (wrapped to 0..1), v = acos(y) / pi
float3 Sky(float3 d, float lod)
{
    float u = atan2(d.x, -d.z);
    u = (u < 0.0 ? u + 6.28318531 : u) / 6.28318531 + g_misc.z / 6.28318531;
    float v = acos(clamp(d.y, -1.0, 1.0)) / 3.14159265;
    return g_sky.SampleLevel(g_skySampler, float2(u, v), lod).rgb;   // sRGB texture: linear here
}

// GGX lobe width of a roughness -> panorama mip (4096 wide)
float SkyLod(float roughness)
{
    float alpha = roughness * roughness;
    return clamp(log2(max(alpha * 4096.0 / 3.14159265, 1.0)), 0.0, 11.0);
}

float3 Filmic(float3 color, float white)
{
    const float exposureBias = 2.0;
    const float A = 0.22 * exposureBias * exposureBias;
    const float B = 0.30 * exposureBias;
    const float C = 0.10;
    const float D = 0.20;
    const float E = 0.01;
    const float F = 0.30;
    float3 ct = ((color * (A * color + C * B) + D * E) / (color * (A * color + B) + D * F)) - E / F;
    float wt = ((white * (A * white + C * B) + D * E) / (white * (A * white + B) + D * F)) - E / F;
    return ct / wt;
}

float3 LinearToSrgb(float3 c)
{
    c = saturate(c);
    return lerp(1.055 * pow(c, 1.0 / 2.4) - 0.055, 12.92 * c, c < 0.0031308);
}

float3 GodotPost(float3 col)
{
    col = Filmic(max(col * g_tone.x, 0.0), 1.0);
    col = LinearToSrgb(col);
    col = lerp(0.0, col, g_tone.y);
    col = lerp(0.5, col, g_tone.z);
    col = lerp(dot(1.0, col) * 0.33333, col, g_tone.w);
    return col;
}

// ------------------------------------------------------------------ grid (our camera-centred polar grid)
#define RINGS 220
#define SEGMENTS 256
static const float kA = 6.0;     // r(i) = kA (exp(kB i) - 1): 0.2 m first ring, ~20 km last
static const float kB = 0.0365;

struct VsOut
{
    float4 pos : SV_Position;
    float3 world : TEXCOORD0;
    float2 uv : TEXCOORD1;     // undisplaced world xz (Godot's UV)
    float waveHeight : TEXCOORD2;
};

VsOut grid_vs(uint vid : SV_VertexID)
{
    uint quad = vid / 6u;
    uint corner = vid - quad * 6u;
    uint ring = quad / SEGMENTS;
    uint seg = quad - ring * SEGMENTS;
    uint2 offs[6] = { uint2(0, 0), uint2(1, 0), uint2(0, 1), uint2(1, 0), uint2(1, 1), uint2(0, 1) };
    float r = kA * (exp(kB * float(ring + offs[corner].y)) - 1.0);
    float ang = float(seg + offs[corner].x) * (6.28318531 / SEGMENTS);
    float2 snap = 0.25 * round(g_eye.xz / 0.25);
    float2 xz = snap + r * float2(cos(ang), sin(ang));
    float spacing = max(kB * (r + kA), r * (6.28318531 / SEGMENTS));
    float h;
    float3 d = Ocean2Displacement(g_displacements, g_linearWrap, LabParams(), xz, g_eye.xz, spacing, h);
    float4 wp = float4(xz.x + d.x, d.y, xz.y + d.z, 1.0);
    VsOut o;
    o.pos = float4(dot(g_pv[0], wp), dot(g_pv[1], wp), dot(g_pv[2], wp), dot(g_pv[3], wp));
    o.world = wp.xyz;
    o.uv = xz;
    o.waveHeight = h;
    return o;
}

float4 water_ps(VsOut i) : SV_Target
{
    Ocean2Params p = LabParams();
    float3 toEye = g_eye.xyz - i.world;
    float dist = length(toEye);
    float3 V = toEye / max(dist, 1e-4);
    float4 w = float4(i.world, 1.0);
    float3 viewPos = float3(dot(g_view[0], w), dot(g_view[1], w), dot(g_view[2], w));
    Ocean2Surface s = Ocean2ReadSurface(g_normals, g_linearWrap, p, i.uv, length(viewPos.xz), V);

    // contact foam where the water meets something solid (the platform legs): the gap between the water and what is
    // behind it in view depth, as the game would get it from its depth buffer. The surface moves, so the band rises and
    // falls with every wave that hits the leg; broken up by the finest cascade's slopes.
    float contact = 0.0;
    float sceneZ = g_sceneZ.Load(int3(i.pos.xy, 0));
    if (g_scene.z > 0.0 && sceneZ > 0.0)
    {
        float waterZ = dot(g_camFwd.xyz, i.world - g_eye.xyz);
        float gap = max(sceneZ - waterZ, 0.0);
        float band = saturate(1.0 - gap / max(g_scene.y, 0.05));
        float2 fine = g_normals.SampleLevel(g_linearWrap, float3(i.uv * g_scales[p.numCascades - 1].xy * 2.7, float(p.numCascades - 1)), 0).xy;
        float breakup = saturate(0.45 + length(fine) * 2.0);
        contact = saturate(band * band * (0.55 + 0.9 * breakup) * g_scene.z);
        s.foamFactor = max(s.foamFactor, contact);
        s.albedo = lerp(p.waterColor, p.foamColor, s.foamFactor);
    }

    float3 L = normalize(g_sun.xyz);
    float3 diffuse = 0.0, specular = 0.0;
    Ocean2DirectLight(s, p, i.waveHeight, L, V, g_sunColor.rgb * g_sun.w, 1.0, diffuse, specular);
    // Godot's ambient (sky, most blurred radiance) and sky reflection (radiance at the roughness x environment BRDF)
    float3 N = s.normal;
    float3 ambient = Sky(N, 11.0) * g_sunColor.w;
    float3 R = reflect(-V, N);
    float3 reflection = Sky(R, SkyLod(s.roughness)) * g_sunColor.w * Ocean2EnvBrdf(0.04, s.roughness, dot(N, V));
    float3 col = (diffuse + ambient) * s.albedo + specular + reflection;

    // Godot depth fog: pow(smoothstep(begin, end, distance), curve) x density; colour toward the sky (aerial perspective)
    // plus sun scatter
    if (g_fog.w > 0.0)
    {
        float fogAmount = pow(smoothstep(g_fog.x, g_fog.y, length(viewPos)), g_fog.z) * g_fog.w;
        float3 fogColor = lerp(g_fogColor.rgb, Sky(-V, 4.0) * g_sunColor.w, g_fogColor.w);
        fogColor += g_sunColor.rgb * g_sun.w * pow(max(dot(-V, L), 0.0), 8.0) * g_misc.w;
        col = lerp(col, fogColor, saturate(fogAmount));
    }

    int dbg = (int)g_camFwd.w;
    if (dbg == 1) return float4(N * 0.5 + 0.5, 1.0);
    if (dbg == 2) return float4(s.foamFactor.xxx, 1.0);
    if (dbg == 3) return float4(saturate(i.waveHeight * 0.25 + 0.5).xxx, 1.0);
    return float4(GodotPost(col), 1.0);
}

// ------------------------------------------------------------------ the platform (Mother-Base-like, raytraced, fullscreen)
// Four 8 x 8 m legs from 40 m down to the deck, a 60 x 60 m deck 22-24 m up, 40-90 m ahead of the demo camera. Lit like
// a Godot standard material (Lambert x pi-energy sun + sky ambient), fogged and tone mapped like the water. Writes its
// view depth (t3 for the water's contact foam) and the depth buffer (the water is hidden behind it).
float PlatformBox(float3 o, float3 d, float3 lo, float3 hi, out float3 n)
{
    float3 inv = 1.0 / d;
    float3 t0 = (lo - o) * inv, t1 = (hi - o) * inv;
    float3 tmin = min(t0, t1), tmax = max(t0, t1);
    float tn = max(max(tmin.x, tmin.y), tmin.z), tf = min(min(tmax.x, tmax.y), tmax.z);
    n = 0.0;
    if (tn > tf || tn < 0.0) return -1.0;
    n = tn == tmin.x ? float3(-sign(d.x), 0, 0) : (tn == tmin.y ? float3(0, -sign(d.y), 0) : float3(0, 0, -sign(d.z)));
    return tn;
}

struct PlatformOut
{
    float4 c : SV_Target0;
    float z : SV_Target1;
    float depth : SV_Depth;
};

PlatformOut platform_ps(float4 pos : SV_Position, float2 ndc : TEXCOORD0)
{
    float3 d = normalize(g_camFwd.xyz + g_camRight.xyz * (ndc.x * g_camRight.w) + g_camUp.xyz * (ndc.y * g_camUp.w));
    float3 o = g_eye.xyz;
    const float2 legs[4] = { float2(-20, 40), float2(20, 40), float2(-20, 80), float2(20, 80) };
    float tBest = 1e9;
    float3 n = 0.0, alb = 0.0;
    [unroll]
    for (int k = 0; k < 4; ++k)
    {
        float3 nb;
        float t = PlatformBox(o, d, float3(legs[k].x - 4, -40, legs[k].y - 4), float3(legs[k].x + 4, 22, legs[k].y + 4), nb);
        if (t > 0.0 && t < tBest) { tBest = t; n = nb; alb = float3(0.55, 0.16, 0.04); }   // rust orange (linear)
    }
    {
        float3 nb;
        float t = PlatformBox(o, d, float3(-30, 22, 30), float3(30, 24, 90), nb);
        if (t > 0.0 && t < tBest) { tBest = t; n = nb; alb = float3(0.25, 0.25, 0.25); }
    }
    if (tBest > 1e8) discard;
    float3 p = o + d * tBest;
    // wet below the highest crests (darker, more so lower down where it never dries)
    if (alb.r > 0.5) alb *= lerp(0.45, 1.0, smoothstep(-2.0, 4.0, p.y));
    float3 L = normalize(g_sun.xyz);
    float3 col = alb * (g_sunColor.rgb * g_sun.w * saturate(dot(n, L)) / 3.14159265 + Sky(n, 11.0) * g_sunColor.w);
    float dist = tBest;
    if (g_fog.w > 0.0)
    {
        float fogAmount = pow(smoothstep(g_fog.x, g_fog.y, dist), g_fog.z) * g_fog.w;
        float3 fogColor = lerp(g_fogColor.rgb, Sky(d, 4.0) * g_sunColor.w, g_fogColor.w);
        fogColor += g_sunColor.rgb * g_sun.w * pow(max(dot(d, L), 0.0), 8.0) * g_misc.w;
        col = lerp(col, fogColor, saturate(fogAmount));
    }
    PlatformOut r;
    r.c = float4(GodotPost(col), 1.0);
    float viewZ = dot(d * tBest, g_camFwd.xyz);
    r.z = viewZ;
    r.depth = g_scene.w / viewZ;
    return r;
}

// ------------------------------------------------------------------ sky (fullscreen, behind the water)
struct SkyOut
{
    float4 pos : SV_Position;
    float2 ndc : TEXCOORD0;
};

SkyOut sky_vs(uint id : SV_VertexID)
{
    SkyOut o;
    float2 uv = float2((id << 1) & 2, id & 2);
    o.pos = float4(uv * float2(2.0, -2.0) + float2(-1.0, 1.0), 0.0, 1.0);
    o.ndc = o.pos.xy;
    return o;
}

float4 sky_ps(SkyOut i) : SV_Target
{
    float3 d = normalize(g_camFwd.xyz + g_camRight.xyz * (i.ndc.x * g_camRight.w) + g_camUp.xyz * (i.ndc.y * g_camUp.w));
    return float4(GodotPost(Sky(d, 0.0) * g_sunColor.w), 1.0);
}
