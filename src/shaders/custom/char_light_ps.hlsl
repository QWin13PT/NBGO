// Character light (ADR-0075, 2026-10-29, human: "Should we add a accent/rim/spot light? ... games such as horizon, last of
// us 2 ... add a light on characters during gameplay"): a kicker light on the moving characters (am. 3: directional, with a
// highlight), added to the diffuse and specular light just before the game's lighting combine (mgsvcs_charlight.h
// cl_apply), so the combine's albedo, AO, fog, the eye adaptation and the night darkness all apply to it as to any light.
// Which pixels: where our depth of Fox's solid object-velocity draws (t0, the characters, vehicles and moving props, drawn
// again depth-only into our own target) matches the scene's depth (t1): the visible part of them, walls in front excluded.
// CHAR_LIGHT_VS = 1 builds the fullscreen-triangle vertex shader instead.

#ifndef CHAR_LIGHT_VS
#define CHAR_LIGHT_VS 0
#endif

#if CHAR_LIGHT_VS
float4 main(uint vid : SV_VertexID) : SV_Position
{
    float2 uv = float2((vid << 1) & 2, vid & 2);
    return float4(uv * float2(2.0, -2.0) + float2(-1.0, 1.0), 0.0, 1.0);
}
#else
Texture2D<float> g_charDepth : register(t0);    // our depth of the moving meshes (cleared to "nothing")
Texture2D<float> g_sceneDepth : register(t1);   // the combine's inDepth
Texture2D<float4> g_normals : register(t2);     // Fox's G-buffer normals (view space, encoded), from the sky light pass
Texture2D<float4> g_specGb : register(t3);      // Fox's G-buffer RT2 from the sun pass: x roughness, y specular map

cbuffer cPSScene : register(b2)   // Fox's, as the combine has it bound
{
    float4 g_scene[30];   // [21] projection param, [23].z exposure, [28].xy centre offset
};

cbuffer SunCopy : register(b12)   // Fox's cPSLight rows 0-1 copied at its sun pass (mgsvcs_charlight.h cl_on_bind_ps)
{
    float4 g_sun[2];      // [0].xyz toward the sun (view space, y up), [1].rgb its colour (Fox's units)
};

cbuffer CharLightParams : register(b13)
{
    float4 g_cl0;   // x strength, y rim width, z debug (1 = the mask alone), w 1 / target width
    float4 g_cl1;   // x 1 / target height, y the cleared value of t0 (no mesh), z sun copied (1), w specular G-buffer bound (1)
};

// am. 3 (2026-10-29, human: "Yes, make it directional"): a kicker, as The Last of Us Part II and Horizon light their
// characters in gameplay: one light from behind the character, so one side of the silhouette catches it, with a highlight on
// glossy skin and gear. Its side follows the sun: back-lit (the sun behind the character) it strengthens the sun's own rim on
// the sun's side; front-lit it comes from the far side, against the key, as a film's three-point kicker; between the two it
// passes smoothly through straight behind, so turning the camera never flips it.
// Its level is in the light buffers' own units: they are already exposed (the combine is AO * (specular + diffuse * albedo)
// into the tone curve, b94d5406d4afc98b-ps_replace.hlsl; am. 2).
static const float kKickLevel = 1.5;
static const float kSpecLevel = 0.5;    // the highlight against the diffuse kick
static const float kSpecMax = 3.0;      // a sharp lobe on a grazing edge, capped (no sparkle under the anti-aliasing)
static const float kTintKept = 0.6;     // the sun's colour, part way (a white kicker reads as a studio light)
// Night and dark rooms: a fixed exposed level is as bright on screen at night as by day. It fades with the game's exposure
// above a clear day's (3e-5, the eye adaptation's measured day exposure) to kNightFloor (overcast morning ~1e-4: ~80 %,
// dusk and night ~4e-2: the floor).
static const float kDayExposure = 3.0e-5;
static const float kNightFade = 0.12;    // per stop above the day's exposure
static const float kNightFloor = 0.35;
// The same surface: within 1 % of its distance plus 3 cm (the velocity VS and the G-buffer VS round differently)
static const float kMatchRel = 0.01;
static const float kMatchAbs = 0.03;
static const float kPi = 3.14159265;

struct Output
{
    float4 diffuse : SV_Target0;    // added to the combine's diffuse light (t9)
    float4 specular : SV_Target1;   // added to its specular light (t10); unbound when it can't be drawn into
};

float viewZ(float d)
{
    float4 proj = g_scene[21];
    return proj.z / (d - proj.w);
}

// The kicker's direction (view space, toward the light) from the sun's
float3 KickerDir(out float3 tint)
{
    if (g_cl1.z < 0.5 || dot(g_sun[0].xyz, g_sun[0].xyz) < 1e-6)
    {
        tint = float3(0.92, 0.96, 1.0);   // no sun pass seen (indoors, loading): a cool light from behind, right and above
        return normalize(float3(0.5, 0.45, 0.8));
    }
    float3 L = normalize(g_sun[0].xyz);
    float3 c = max(g_sun[1].rgb, 0.0);
    float m = max(max(c.r, c.g), max(c.b, 1e-6));
    tint = lerp(float3(1.0, 1.0, 1.0), c / m, kTintKept);
    // back-lit (L.z > 0, the sun beyond the character): the sun's side; front-lit: the other side; across L.z = 0: behind
    float side = L.x * lerp(-1.0, 1.0, saturate(0.5 + 2.5 * L.z));
    return normalize(float3(clamp(1.5 * side, -0.9, 0.9), 0.3 + 0.3 * saturate(L.y), 0.8));
}

Output main(float4 position : SV_Position)
{
    Output o;
    o.diffuse = 0;
    o.specular = 0;
    int3 p = int3(position.xy, 0);
    float dChar = g_charDepth.Load(p);
    float dScene = g_sceneDepth.Load(p);
    if (abs(dChar - g_cl1.y) < 1e-7 || dScene <= 0.0)
    {
        return o;
    }
    float zc = viewZ(dChar), zs = viewZ(dScene);
    if (!(abs(zc - zs) < kMatchRel * abs(zs) + kMatchAbs))
    {
        return o;   // something else is in front at this pixel
    }
    if (g_cl0.z > 0.5)
    {
        o.diffuse = float4(0.0, 2.0, 0.0, 0.0);   // debug: the mask, bright green
        return o;
    }

    // Fox's view-space normal decode (sun_light_ps.hlsl)
    float3 enc = g_normals.Load(p).xyz;
    float2 nxy = enc.xy * 2.0 - 1.0;
    float nz = 2.0 * enc.z * enc.z - 1.0;
    float om = 1.0 - nz * nz;
    float3 N = float3(om * nxy * rsqrt(max(dot(nxy, nxy) * om, 1e-12)), nz);

    float2 ndc = float2((position.x * g_cl0.w) * 2.0 - 1.0, 1.0 - (position.y * g_cl1.x) * 2.0) - g_scene[28].xy;
    float3 P = float3(ndc * g_scene[21].xy * zs, zs);
    float3 E = P * rsqrt(max(dot(P, P), 1e-12));   // camera to surface
    float3 V = -E;
    float nv = saturate(dot(N, V));

    float3 tint;
    float3 K = KickerDir(tint);
    float ndl = saturate(dot(N, K));
    float edge = pow(1.0 - nv, 0.5 * g_cl0.y);   // the width slider: higher keeps it nearer the silhouette

    float exposure = max(g_scene[23].z, 1e-8);
    float night = clamp(1.0 - kNightFade * max(0.0, log2(exposure / kDayExposure)), kNightFloor, 1.0);
    float level = g_cl0.x * kKickLevel * night;
    o.diffuse = float4(tint * (level * ndl * edge), 0.0);

    if (g_cl1.w > 0.5 && ndl > 0.0)
    {
        float4 sg = g_specGb.Load(p);
        float a = max(sg.x * sg.x, 0.03);
        float3 H = normalize(K + V);
        float nh = saturate(dot(N, H));
        float vh = saturate(dot(V, H));
        float a2 = a * a;
        float dd = nh * nh * (a2 - 1.0) + 1.0;
        float D = a2 / (kPi * dd * dd);
        float F = 0.04 + 0.96 * pow(1.0 - vh, 5.0);
        float vis = 0.25 / max(vh * vh, 0.1);   // Kelemen
        float s = min(D * F * vis * ndl * saturate(sg.y), kSpecMax);
        o.specular = float4(tint * (level * kSpecLevel * s), 0.0);
    }
    return o;
}
#endif
