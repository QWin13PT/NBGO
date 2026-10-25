#ifndef MGSVCS_GRASS_PLACE_HLSLI
#define MGSVCS_GRASS_PLACE_HLSLI

// GAME_BUILD: 1.0.15.4
// Grass placement from the real ground (analysis/grass_placement_recon.md): the rules the grass vertex / pixel shaders
// and the terrain pixel shader share, so the grass copies and the ground's own grass layer follow the same patches.
//
// Inputs: cGrassPlace (below) and the ground field (ground_field_cs.hlsl): one RGBA8 texel per world cell round the
// camera, r = wet (near water, low ground, hollows), g = harsh (slope, rock, sand), b = track (Fox's road / path decals),
// a = under water (depth / 1 m). Outside the field window the ground reads as "unknown" (moderately wet, nothing else).
// A world noise adds patchiness on top, so even uniform ground is not uniform grass.
//
// Registers differ per shader (the terrain PS already uses b13 for its relief copy): define GRASS_PLACE_CB / _FIELD_T /
// _FIELD_S before including (defaults b13 / t6 / s1, the grass shaders' free slots).

#ifndef GRASS_PLACE_CB
#define GRASS_PLACE_CB b13
#endif
#ifndef GRASS_PLACE_FIELD_T
#define GRASS_PLACE_FIELD_T t6
#endif
#ifndef GRASS_PLACE_FIELD_S
#define GRASS_PLACE_FIELD_S s1
#endif

cbuffer cGrassPlace : register(GRASS_PLACE_CB)
{
    float4 gp0;   // x on, y patch size (m), z detail size (m), w noise amplitude (how far the noise moves the wetness)
    float4 gp1;   // x copies kept on dry ground, y scale dry, z scale wet, w per-copy scale jitter (+-)
    float4 gp2;   // x height extra when wet (x scale), y dryness amount, z blade tip bleach, w blade base darkening
    float4 gp3;   // x thinning on harsh ground, y thinning on tracks, z copies kept in water (reeds), w deepest reeds (m)
    float4 gp4;   // field window: xy origin (m, world x / z), z size (m), w field live
    float4 gp5;   // x terrain: dry grass ground, y terrain: damp soil darkening, z wet grass greener (grass PS),
                  // w Fox's cards only beyond this distance (m; 0 = everywhere): our blades draw nearer (ADR-0065)
    float4 gp6;   // x Fox's cards start fading in at (m), y fully there at (m) (0 = no fade): dissolved through Fox's own 8 x 8
                  // dither by lowering the copy's fade (COLOR0.a), where our plants are densest (ADR-0065 amendment 4), zw -
};

Texture2D<float4> t_groundField : register(GRASS_PLACE_FIELD_T);
SamplerState s_groundField : register(GRASS_PLACE_FIELD_S);

uint GpHash2(uint2 v)
{
    v = v * 1664525u + 1013904223u;
    v.x += v.y * 1664525u;
    v.y += v.x * 1664525u;
    v ^= v >> 16u;
    v.x += v.y * 1664525u;
    v.y += v.x * 1664525u;
    v ^= v >> 16u;
    return v.x ^ v.y;
}

float GpHash01(uint2 v)
{
    return (GpHash2(v) & 0xffffffu) / 16777216.0;
}

// Smooth value noise on a 1-unit lattice, 0..1.
float GpValueNoise(float2 x)
{
    float2 c = floor(x);
    float2 f = x - c;
    f = f * f * (3.0 - 2.0 * f);
    int2 ic = int2(c);
    float a = GpHash01(uint2(ic));
    float b = GpHash01(uint2(ic + int2(1, 0)));
    float d = GpHash01(uint2(ic + int2(0, 1)));
    float e = GpHash01(uint2(ic + int2(1, 1)));
    return lerp(lerp(a, b, f.x), lerp(d, e, f.x), f.y);
}

// Patch noise, 0..1: two octaves at the patch size + a finer detail.
float GpPatchNoise(float2 xz)
{
    return GpValueNoise(xz / gp0.y) * 0.6 + GpValueNoise(xz / (gp0.y * 0.5) + 17.3) * 0.25 + GpValueNoise(xz / gp0.z + 41.7) * 0.15;
}

// The ground field at a world point (r wet, g harsh, b track, a under water).
float4 GpField(float2 xz)
{
    float2 uv = (xz - gp4.xy) / gp4.z;
    if (gp4.w < 0.5 || any(uv < 0.0) || any(uv > 1.0))
    {
        return float4(0.35, 0.0, 0.0, 0.0);
    }
    return t_groundField.SampleLevel(s_groundField, uv, 0);
}

// Moisture 0..1 the grass sees: the field's wetness moved by the patch noise.
float GpMoisture(float2 xz, float4 field)
{
    return saturate(field.r + (GpPatchNoise(xz) - 0.5) * gp0.w);
}

// How dry the grass looks, 0..1.
float GpDryness(float moisture)
{
    return saturate((1.0 - moisture * 1.6) * gp2.y);
}

// Per Fox copy (root o): size factor (0 = dropped), dryness and the moisture it grows in. Under water: a few reeds where
// it is shallow, nothing deeper. Otherwise the keep share and size follow the moisture, thinned on harsh ground and tracks.
float GpCopyScale(float3 o, out float dryness, out float moisture)
{
    moisture = 1.0;
    uint2 key = uint2(asuint(o.x), asuint(o.z));
    float pick = GpHash01(key);
    float jitter = 1.0 + gp1.w * (GpHash01(key ^ 0x9e3779b9u) * 2.0 - 1.0);
    float4 f = GpField(o.xz);
    if (f.a > 0.02)
    {
        dryness = 0.0;
        bool reed = f.a < gp3.w && pick < gp3.z;
        return reed ? gp1.z * 1.15 * jitter : 0.0;
    }
    float m = GpMoisture(o.xz, f);
    moisture = m;
    dryness = GpDryness(m);
    float keep = lerp(gp1.x, 1.0, m) * (1.0 - gp3.x * f.g) * (1.0 - gp3.y * f.b);
    float size = lerp(gp1.y, gp1.z, m) * (1.0 - 0.4 * f.g) * (1.0 - 0.5 * f.b);
    return pick < keep ? size * jitter : 0.0;
}

// Grass colour from the rules: greener where wet, straw where dry, sun-bleached tips (mostly on dry grass), shade near
// the root. up = height up the blade (0 root, 1 tip).
float3 GpGrassColour(float3 rgb, float dryness, float up, float moisture)
{
    rgb *= lerp(1.0, float3(0.86, 1.0, 0.80), saturate((moisture - 0.55) / 0.45) * gp5.z);
    float lum = dot(rgb, float3(0.299, 0.587, 0.114));
    float3 straw = saturate(lum * float3(1.30, 1.12, 0.78));
    float bleach = gp2.z * up * up * (0.25 + 0.75 * dryness);
    rgb = lerp(rgb, straw, saturate(dryness + bleach));
    return rgb * lerp(1.0 - gp2.w, 1.0, smoothstep(0.0, 0.45, up));
}

#endif
