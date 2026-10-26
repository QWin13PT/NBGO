#ifndef MGSVCS_OCEAN2_SURFACE_HLSLI
#define MGSVCS_OCEAN2_SURFACE_HLSLI

// Ocean v2 surface shading: an HLSL port of GodotOceanWaves' assets/shaders/spatial/water.gdshader (2Retr0 / Ethan
// Truong, MIT, https://github.com/2Retr0/GodotOceanWaves; see ocean2_waves_cs.hlsl for the licence text). Its lighting
// model follows Mihelich's GDC 2019 talk "Wakes, Explosions and Lighting: Interactive Water Simulation in Atlas" (GGX
// instead of Beckmann). Engine-independent parts only; the caller supplies the light, the sky / ambient and the fog
// (the lab: tests/ocean2_lab.hlsl; the game: later).
//
//   Ocean2Displacement   vertex: sum of the cascades' displacement x their displacement scale, faded after 150 m
//                        (Godot) or, with farEnd > 0, kept to the horizon (ours, below)
//   Ocean2ReadSurface    pixel: gradient + foam from the normal maps (bicubic near / bilinear far), albedo, normal
//
// Far field (ours, human 2026-10-25 "waves to the horizon": Mother Base has no 200 m fog to hide a flat far sea). With
// farEnd > 0 the maps are mipmapped by the caller and: displacement is full to farEnd / 2 then fades out by farEnd, each
// cascade sampled at the mip of the vertex spacing (no aliasing far away); normals and foam come from the hardware mips
// (anisotropic) instead of Godot's fade to a flat normal (0.015) past ~100 m, and the roughness grows with the mip level
// (farRoughness) so the slopes filtered out of the normal keep the far sea from turning into a mirror. farEnd = 0:
// exactly the original.
//   Ocean2DirectLight    the original light(): GGX specular x Fresnel, wave-height subsurface + near subsurface +
//                        half-Lambert, foam colour mixed in

#define OCEAN2_MAX_CASCADES 4
#define OCEAN2_REFLECTANCE 0.02   // air to water (eta 1.33)
#define PI_O2 3.141592653589793

struct Ocean2Params
{
    float4 scales[OCEAN2_MAX_CASCADES];   // x, y 1 / tile length (uv scale), z displacement scale, w normal scale
    uint numCascades;
    float mapSize;
    float roughness;                      // material 'roughness' uniform (0.65 in the demo material)
    float normalStrength;
    float3 waterColor;                    // linear
    float3 foamColor;                     // linear
    float farEnd;                         // 0 = Godot's 150 m falloff; > 0 = waves to this distance (m), mipmapped maps
    float farRoughness;                   // roughness added at the coarsest mips (far mode)
    float antiTile;                       // tiling breakup (ours, 0 = off): a rotated second lookup + wave groups, see below
};

// ---- tiling breakup (ours; human 2026-10-25 at Mother Base: "better tiling"). The port repeats each cascade's tile exactly
// (88 m / 57 m: visible from the deck). Per cascade a second lookup of the same map, rotated (its own angle) and shifted, is
// blended in by smooth world-space noise (cells ~2.7 tiles); the blend keeps the wave height (variance-preserving gain), and
// the rotated lookup's horizontal displacement and slopes are turned back to world axes. A slower noise (~5 tiles) varies
// the height +-30 % x amount: wave groups. Displacement (VS) and normals / foam (PS) use the same weights.
float Ocean2Hash(float2 p)
{
    float3 p3 = frac(float3(p.xyx) * 0.1031);
    p3 += dot(p3, p3.yzx + 33.33);
    return frac((p3.x + p3.y) * p3.z);
}

float Ocean2Noise(float2 p)
{
    float2 i = floor(p), f = frac(p);
    float2 u = f * f * (3.0 - 2.0 * f);
    return lerp(lerp(Ocean2Hash(i), Ocean2Hash(i + float2(1, 0)), u.x), lerp(Ocean2Hash(i + float2(0, 1)), Ocean2Hash(i + float2(1, 1)), u.x), u.y);
}

// x: weight of the rotated lookup, y: variance-preserving gain x wave-group factor, zw: (cos, sin) of its rotation
float4 Ocean2Breakup(float2 xz, float4 sc, uint i, float amount)
{
    if (amount <= 0.0)
    {
        return float4(0.0, 1.0, 1.0, 0.0);
    }
    float tile = 1.0 / max(sc.x, 1e-5);
    float w = smoothstep(0.25, 0.75, Ocean2Noise(xz / (tile * 2.7) + float(i) * 17.13)) * saturate(amount);
    float gain = rsqrt((1.0 - w) * (1.0 - w) + w * w);
    float groups = lerp(1.0 - 0.3 * amount, 1.0 + 0.3 * amount, Ocean2Noise(xz / (tile * 5.3) + float(i) * 41.7 + 7.0));
    float a = 2.39996 * float(i + 1);
    return float4(w, gain * groups, cos(a), sin(a));
}

float2 Ocean2RotatedUv(float2 uv, float4 b, uint i)
{
    return float2(b.z * uv.x - b.w * uv.y, b.w * uv.x + b.z * uv.y) + float2(0.37, 0.71) * float(i + 1);
}

// a vector of the rotated lookup (texture axes) back to world axes: R^T v
float2 Ocean2Unrotate(float2 v, float4 b)
{
    return float2(b.z * v.x + b.w * v.y, -b.w * v.x + b.z * v.y);
}

// spacing: the grid's vertex spacing there (m), for the far mode's mip choice
float3 Ocean2Displacement(Texture2DArray disp, SamplerState smp, Ocean2Params p, float2 worldXZ, float2 cameraXZ, float spacing, out float waveHeight)
{
    float dist = length(worldXZ - cameraXZ);
    // displacement falls off after 150 m (Godot), or holds to farEnd / 2 and is gone by farEnd (far mode)
    float distanceFactor = p.farEnd > 0.0 ? saturate(2.0 - 2.0 * dist / p.farEnd) : min(exp(-(dist - 150.0) * 0.007), 1.0);
    float3 displacement = 0.0;
    [loop]
    for (uint i = 0; i < p.numCascades; ++i)
    {
        float4 s = p.scales[i];
        float lod = p.farEnd > 0.0 ? max(log2(spacing * s.x * p.mapSize), 0.0) : 0.0;   // texels per vertex step
        float2 uv = worldXZ * s.xy;
        float3 d = disp.SampleLevel(smp, float3(uv, float(i)), lod).xyz;
        float4 b = Ocean2Breakup(worldXZ, s, i, p.antiTile);
        if (b.x > 0.0)
        {
            float3 d2 = disp.SampleLevel(smp, float3(Ocean2RotatedUv(uv, b, i), float(i)), lod).xyz;
            d2.xz = Ocean2Unrotate(d2.xz, b);
            d = lerp(d, d2, b.x);
        }
        displacement += d * b.y * s.z;
    }
    waveHeight = displacement.y;
    return displacement * distanceFactor;
}

// filter weights of a cubic B-spline
float4 Ocean2CubicWeights(float a)
{
    float a2 = a * a;
    float a3 = a2 * a;
    float w0 = -a3 + a2 * 3.0 - a * 3.0 + 1.0;
    float w1 = a3 * 3.0 - a2 * 6.0 + 4.0;
    float w2 = -a3 * 3.0 + a2 * 3.0 + a * 3.0 + 1.0;
    float w3 = a3;
    return float4(w0, w1, w2, w3) / 6.0;
}

// bicubic B-spline filtering with 4 bilinear taps (GPU Gems 2, ch. 20)
float4 Ocean2TextureBicubic(Texture2DArray tex, SamplerState smp, float3 uvw, float mapSize)
{
    float2 dims = float2(mapSize, mapSize);
    float2 dimsInv = 1.0 / dims;
    uvw.xy = uvw.xy * dims + 0.5;
    float2 fuv = frac(uvw.xy);
    float4 wx = Ocean2CubicWeights(fuv.x);
    float4 wy = Ocean2CubicWeights(fuv.y);
    float4 g = float4(wx.xz + wx.yw, wy.xz + wy.yw);
    float4 h = (float4(wx.yw, wy.yw) / g + float2(-1.5, 0.5).xyxy + floor(uvw.xy).xxyy) * dimsInv.xxyy;
    float2 w = g.xz / (g.xz + g.yw);
    return lerp(
        lerp(tex.SampleLevel(smp, float3(h.yw, uvw.z), 0), tex.SampleLevel(smp, float3(h.xw, uvw.z), 0), w.x),
        lerp(tex.SampleLevel(smp, float3(h.yz, uvw.z), 0), tex.SampleLevel(smp, float3(h.xz, uvw.z), 0), w.x), w.y);
}

struct Ocean2Surface
{
    float3 albedo;
    float3 normal;      // world
    float foamFactor;
    float fresnel;
    float roughness;    // ROUGHNESS output (for the sky reflection)
    float foamRaw;      // the summed foam maps before the transfer (callers add their own foam into the same signal)
    float foamFade;     // the transfer's distance fade
};

// uvWorld: the UNdisplaced world xz (Godot's UV = VERTEX.xz before displacement); viewDist: length of the view-space
// position's xz (Godot's fragment VERTEX is view space); V: surface -> eye
Ocean2Surface Ocean2ReadSurface(Texture2DArray normals, SamplerState smp, Ocean2Params p, float2 uvWorld, float viewDist, float3 V)
{
    float3 gradient = 0.0;
    float mipMax = 0.0;
    bool far = p.farEnd > 0.0;
    [loop]
    for (uint i = 0; i < p.numCascades; ++i)
    {
        float4 s = p.scales[i];
        float3 coords = float3(uvWorld * s.xy, float(i));
        float ppm = p.mapSize * min(s.x, s.y);   // pixels per metre
        // bicubic when the map is magnified, bilinear when it is not (far mode: the hardware mips + anisotropy)
        float4 flat = far ? normals.Sample(smp, coords) : normals.SampleLevel(smp, coords, 0);
        float4 n = lerp(Ocean2TextureBicubic(normals, smp, coords, p.mapSize), flat, min(1.0, ppm * 0.1));
        float4 b = Ocean2Breakup(uvWorld, s, i, p.antiTile);
        if (b.x > 0.0)
        {
            float3 c2 = float3(Ocean2RotatedUv(coords.xy, b, i), coords.z);
            float4 flat2 = far ? normals.Sample(smp, c2) : normals.SampleLevel(smp, c2, 0);
            float4 n2 = lerp(Ocean2TextureBicubic(normals, smp, c2, p.mapSize), flat2, min(1.0, ppm * 0.1));
            n2.xy = Ocean2Unrotate(n2.xy, b);
            n = lerp(n, n2, b.x);
        }
        n.xy *= b.y;
        gradient += n.xyw * float3(s.ww, 1.0);
        if (far)
        {
            // how much of this cascade's slope the filtering removed: its mip level, weighted by its normal scale
            mipMax = max(mipMax, normals.CalculateLevelOfDetail(smp, coords.xy) * saturate(s.w));
        }
    }
    Ocean2Surface o;
    o.foamRaw = gradient.z;
    o.foamFade = far ? exp(-viewDist * 0.002) : exp(-viewDist * 0.0075);
    o.foamFactor = smoothstep(0.0, 1.0, gradient.z * 0.75) * o.foamFade;
    o.albedo = lerp(p.waterColor, p.foamColor, o.foamFactor);
    // blend toward the flat normal with distance (far mode: the mips already average the slopes)
    gradient *= far ? p.normalStrength : lerp(0.015, p.normalStrength, exp(-viewDist * 0.0175));
    o.normal = normalize(float3(-gradient.x, 1.0, -gradient.y));
    float roughness = p.roughness + (far ? p.farRoughness * saturate(mipMax / 8.0) : 0.0);
    o.fresnel = lerp(pow(saturate(1.0 - dot(V, o.normal)), 5.0 * exp(-2.69 * roughness)) / (1.0 + 22.7 * pow(roughness, 1.5)), 1.0, OCEAN2_REFLECTANCE);
    o.roughness = (1.0 - o.fresnel) * o.foamFactor + 0.4 + (roughness - p.roughness);
    return o;
}

// (the original passes (roughness, cos) into (cos_theta, alpha): kept as written)
float Ocean2SmithMaskingShadowing(float cosTheta, float alpha)
{
    float a = cosTheta / (alpha * sqrt(1.0 - cosTheta * cosTheta));
    float aSq = a * a;
    return a < 1.6 ? (1.0 - 1.259 * a + 0.396 * aSq) / (3.535 * a + 2.181 * aSq) : 0.0;
}

float Ocean2GgxDistribution(float cosTheta, float alpha)
{
    float aSq = alpha * alpha;
    float d = 1.0 + (aSq - 1.0) * cosTheta * cosTheta;
    return aSq / (PI_O2 * d * d);
}

// The original light(): returns DIFFUSE_LIGHT (multiplied by albedo later, as Godot does) and SPECULAR_LIGHT for one
// light. L: surface -> light, V: surface -> eye, lightColor: colour x energy (Godot: x pi for a directional light),
// attenuation: shadow.
void Ocean2DirectLight(Ocean2Surface s, Ocean2Params p, float waveHeight, float3 L, float3 V, float3 lightColor, float attenuation,
                       inout float3 diffuseLight, inout float3 specularLight)
{
    float3 N = s.normal;
    float3 halfway = normalize(L + V);
    float dotNl = max(dot(N, L), 2e-5);
    float dotNv = max(dot(N, V), 2e-5);

    // specular
    float lightMask = Ocean2SmithMaskingShadowing(p.roughness, dotNv);
    float viewMask = Ocean2SmithMaskingShadowing(p.roughness, dotNl);
    float microfacetDistribution = Ocean2GgxDistribution(dot(N, halfway), p.roughness);
    float geometricAttenuation = 1.0 / (1.0 + lightMask + viewMask);
    specularLight += s.fresnel * microfacetDistribution * geometricAttenuation / (4.0 * dotNv + 0.1) * attenuation;

    // diffuse: subsurface scattering makes the water greener
    const float3 sssModifier = float3(0.9, 1.15, 0.85);
    float sssHeight = 1.0 * max(0.0, waveHeight + 2.5) * pow(max(dot(L, -V), 0.0), 4.0) * pow(0.5 - 0.5 * dot(L, N), 3.0);
    float sssNear = 0.5 * pow(dotNv, 2.0);
    float lambertian = 0.5 * dotNl;
    diffuseLight += lerp((sssHeight + sssNear) * sssModifier / (1.0 + lightMask) + lambertian, p.foamColor, s.foamFactor) *
                    (1.0 - s.fresnel) * attenuation * lightColor;
}

// ---- single scattering of sunlight inside the water (ours; human 2026-10-26: "the most accurate physical way" for the
// translucency). Light that reaches the eye from inside the water: sunlight refracted in through the surface, attenuated on its
// way down (absorption a + scattering b, Beer-Lambert), scattered toward the eye (phase function), attenuated on its way back
// up, refracted out. Integrated along the refracted view ray through the real wave heightfield:
//   - a thin crest: the ray leaves the water through the crest's back (exited = 1) and both paths are short: bright, blue-green
//     (red is absorbed first); a trough: long paths, dark; the colour follows the thickness the light crossed
//   - looking toward the sun the forward-peaked phase function (Henyey-Greenstein g ~ 0.9: ocean particles scatter forward,
//     Petzold) makes the backlit crests glow; across or away from the sun almost nothing
//   - each step takes the sun's shadow at its own point (OCEAN2_SUN_SHADOW, the includer's): shadows fall through the water
// The surface above a point is the vertical displacement at that xz (the waves' sideways motion is ignored: <~10 % error at
// these steepnesses). Past the march a closed-form tail adds the deep water below (flat surface, same coefficients).
// Two ways in for the sunlight at each point, the brighter one counts: through the surface above (refracted as by a flat sea:
// steeply down, so it never lines up with a view ray that came in through the front - the deep water's light), and straight
// through the back face of the crest (a face turned toward the sun barely bends it: traced along the sun's own direction until
// it leaves the wave) - the light that makes a crest glow when you look toward the sun.
// Returns in-scattered radiance per unit sun irradiance; viewTrans = the view ray's transmittance where it ended.
#ifndef OCEAN2_SUN_SHADOW
#define OCEAN2_SUN_SHADOW(x) 1.0
#endif

// height of the water surface above sea level at xz (all cascades, the same tiling breakup as the geometry), at the mip of lodM metres
float Ocean2Height(Texture2DArray disp, SamplerState smp, Ocean2Params p, float2 xz, float lodM)
{
    float h = 0.0;
    [loop]
    for (uint i = 0; i < p.numCascades; ++i)
    {
        float4 s = p.scales[i];
        if (s.z <= 0.0)
        {
            continue;   // a cascade with no displacement (the demo's 16 m one: normals only)
        }
        float lod = max(log2(lodM * s.x * p.mapSize), 0.0);
        float2 uv = xz * s.xy;
        float d = disp.SampleLevel(smp, float3(uv, float(i)), lod).y;
        float4 b = Ocean2Breakup(xz, s, i, p.antiTile);
        if (b.x > 0.0)
        {
            d = lerp(d, disp.SampleLevel(smp, float3(Ocean2RotatedUv(uv, b, i), float(i)), lod).y, b.x);
        }
        h += d * b.y * s.z;
    }
    return h;
}

float Ocean2Hg(float mu, float g)
{
    float g2 = g * g;
    return (1.0 - g2) / (4.0 * PI_O2 * pow(max(1.0 + g2 - 2.0 * g * mu, 1e-4), 1.5));
}

float3 Ocean2SingleScatter(Texture2DArray disp, SamplerState smp, Ocean2Params p, float seaLevel, float3 wp, float3 V, float3 N, float3 L,
    float3 sigA, float3 sigS, float g, int steps, float maxDist, out float3 viewTrans, out float exited)
{
    viewTrans = 1.0;
    exited = 0.0;
    float3 T = refract(-V, N, 1.0 / 1.333);                   // the view ray inside the water
    float3 Lw = -refract(-L, float3(0.0, 1.0, 0.0), 1.0 / 1.333);   // toward the sun, inside the water
    float lwy = max(Lw.y, 0.15);
    float3 sigT = sigA + sigS;
    float phase = Ocean2Hg(dot(Lw, T), g);
    float phaseBack = Ocean2Hg(dot(L, T), g);
    bool back = phaseBack > phase * 1.5 && L.y > 0.0;   // the back-face path only where it can win
    const float sStep = 0.6;
    float3 S = 0.0;
    float dt = maxDist / float(max(steps, 1));
    float t = 0.0;
    [loop]
    for (int k = 0; k < steps; ++k)
    {
        t = (float(k) + 0.5) * dt;
        float3 x = wp + T * t;
        float depth = seaLevel + Ocean2Height(disp, smp, p, x.xz, dt) - x.y;
        if (depth < 0.0)
        {
            exited = 1.0;   // out through the back of a crest
            t -= 0.5 * dt;
            break;
        }
        // the sun's path up to the surface: along Lw, the height where it comes out (one refinement)
        float2 xs = x.xz + Lw.xz * (depth / lwy);
        float ds = max(seaLevel + Ocean2Height(disp, smp, p, xs, max(dt, 0.25)) - x.y, 0.0) / lwy;
        float3 contrib = exp(-sigT * (ds + t)) * phase;
        if (back)
        {
            // along the sun until out of the wave (4 steps of 0.6 m, the crossing interpolated); still inside: no back path
            float dPrev = depth;
            float db = -1.0;
            [loop]
            for (int j = 1; j <= 4; ++j)
            {
                float3 y = x + L * (sStep * float(j));
                float dj = seaLevel + Ocean2Height(disp, smp, p, y.xz, 0.25) - y.y;
                if (dj < 0.0)
                {
                    db = sStep * (float(j) - 1.0 + dPrev / max(dPrev - dj, 1e-4));
                    break;
                }
                dPrev = dj;
            }
            if (db >= 0.0)
            {
                contrib = max(contrib, exp(-sigT * (db + t)) * phaseBack * 0.97);   // 0.97: Fresnel at a face turned to the sun
            }
        }
        S += contrib * OCEAN2_SUN_SHADOW(x) * dt;
    }
    if (exited < 0.5)
    {
        t = maxDist;
        // the deep water below the march (a flat surface over it: closed form of the same integral)
        float k = 1.0 + abs(T.y) / lwy;
        S += exp(-sigT * maxDist * k) / (sigT * k) * phase * OCEAN2_SUN_SHADOW(wp + T * maxDist);
    }
    viewTrans = exp(-sigT * t);
    return S * sigS;
}

// Godot's environment BRDF approximation (Karis 2014, as scene_forward_clustered.glsl) for the sky reflection
float Ocean2EnvBrdf(float f0, float roughness, float nv)
{
    const float4 c0 = float4(-1.0, -0.0275, -0.572, 0.022);
    const float4 c1 = float4(1.0, 0.0425, 1.04, -0.04);
    float4 r = roughness * c0 + c1;
    float a004 = min(r.x * r.x, exp2(-9.28 * saturate(nv))) * r.x + r.y;
    float2 env = float2(-1.04, 1.04) * a004 + r.zw;
    return env.x * f0 + env.y;
}

#endif
