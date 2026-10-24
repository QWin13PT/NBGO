#ifndef MGSVCS_WATER_COMMON_HLSLI
#define MGSVCS_WATER_COMMON_HLSLI

// GAME_BUILD: 1.0.15.4
// Shared code for our water shaders (ADR-0031). Fox layouts and helper maths are rewritten from the
// debug-annotated disassembly of Primitive_TppFourierOceanHQ_{vs,ps} (ocean, a0f7776719426909) and
// the river shader (ac5ca67fc05aac36); see FINDINGS § Water. Nothing here is copied source.

// ---------------------------------------------------------------- Fox constant buffers (PS side)
cbuffer cPSSystem : register(b0)
{
    float4 g_sysParam;
    float4 g_renderInfo;      // xy = render target size
    float4 g_renderBuffer;    // zw = 1 / size (texture coordinate scale)
    float4 g_dominantLightDir;
};

cbuffer cPSScene : register(b2)
{
    float4 g_pv[4];           // m_projectionView rows: clip = (dot(g_pv[0], p), ...)
    float4 g_proj[4];
    float4 g_view[4];         // view (world -> camera) in forward passes (water draws); the deferred lighting passes'
                              // cPSScene has the INVERSE here (camera -> world, w column = eye): use WWorldToView
                              // (VERIFIED 2026-10-06, river capture: the VS cVSScene has the view itself here)
    float4 g_shadowProj[4];
    float4 g_shadowProj2[4];  // cascade transforms (columns x,y,z = cascades 1..3, w = scale)
    float4 g_eyepos;
    float4 g_projParam;       // zw: viewZ = z / (depth - w)
    float4 g_viewportSize;
    float4 g_exposure;        // z = current exposure value
    float4 g_fogParam[3];     // [1].x = 1 / log2(far), [1].y = fog normalise factor
    float4 g_fogColor;
    float4 g_cameraCenterOffset;
    float4 g_shadowMapRes;    // x = shadow atlas resolution
};

cbuffer cPSLight : register(b3)
{
    float4 g_light[11];       // [0],[1] hemisphere ambient factors; [8] sun shadow fade (x inv range, y neg ratio, w offset)
};

cbuffer cPSMaterial : register(b4)
{
    float4 g_mat[8];
};

cbuffer cPSObject : register(b5)
{
    float4 g_objViewWorld[4];
    float4 g_objWorld[4];
    float4 g_objUseWeight;
    float4 g_objLocal[4];     // [0].xyz sun direction (world, towards the sun), [1].xyz sun colour (river)
};

// ---------------------------------------------------------------- our live settings (b12)
// Filled every frame by the plugin (mgsvcs_water.h, WaterParams). All zero when unbound (offline
// RenderDoc replay): g_wVersion == 0 selects built-in defaults.
#ifdef MGSVCS_WATER_EMULATE
// Offline replay only (tools/rdc_replace_test.py, MGSVCS_DEFINES=MGSVCS_WATER_EMULATE=1): the plugin's
// default settings as constants, so a capture replays the in-game (online) path. No scene copy / FFT /
// field / river simulation (those textures do not exist in a capture).
#ifndef MGSVCS_EMU_DEBUG
#define MGSVCS_EMU_DEBUG 0
#endif
static const float4 g_w0 = float4(31.0, 10.0, MGSVCS_EMU_DEBUG, 1.0);
static const float4 g_w1 = float4(1.0, 1.1, 0.35, 1.0);
static const float4 g_w2 = float4(1.0, 1.0, 1.0, 1.0);
static const float4 g_w3 = float4(1.0, 8.0, 1.5, 1.0);
static const float4 g_w4 = float4(250.0, 37.0, 5.5, 600.0);
static const float4 g_w5 = float4(0.0, 1.0, 0.016, 64.0);
static const float4 g_w6 = float4(1.0, 1.0, 1.0, 1.0);
static const float4 g_w7 = float4(5.0, 0.0, 0.0, 0.0);
static const float4 g_w8 = float4(0.0, 128.0, 0.25, 0.35);
static const float4 g_w9 = float4(0.6, 1.0, 0.0, 0.0);
static const float4 g_w10 = float4(0.0, 0.0, 128.0, 0.0);
static const float4 g_w11 = float4(1.0, 1.0, 0.0, 0.0);
static const float4 g_w12 = float4(1.0, 0.0, 0.0, 0.0);
static const float4 g_w13 = float4(0.0, 0.0, 1.0, 1.0);
static const float4 g_w14 = float4(0.40, 0.065, 0.022, 1.0);   // Indian Ocean preset, physical colour on
static const float4 g_w15 = float4(0.045, 0.055, 0.065, 2.0);
#else
cbuffer cMgsvcsWater : register(b12)
{
    float4 g_w0;   // x version (31), y time (s, looped), z debug view, w overall intensity
    float4 g_w1;   // x wave height scale, y choppiness, z detail normal strength, w 3D waves on
    float4 g_w2;   // x SSR on, y refraction strength, z foam amount, w subsurface strength
    float4 g_w3;   // x sun glitter, y water clarity (m), z shore foam width (m), w specular boost
    float4 g_w4;   // cascade tile sizes (m): x, y, z; w = displacement fade end (m)
    float4 g_w5;   // x interaction on, y field origin x, z field origin z, w field size (m)
    float4 g_w6;   // river: x flow detail, y foam amount, z clarity scale, w ripple strength
    float4 g_w7;   // x frame index, y scene copy valid, z FFT valid, w water height (ocean)
    float4 g_w8;   // river simulation: x on, y window size (m), z cell (m), w flow-map strength
    float4 g_w9;   // x standing-wave strength, y simulation foam, z river wave amplitude, w tessellation px
    float4 g_w10;  // 3D river: x debug, z flow map size, w flow map valid; y ocean foam sharpness
    float4 g_w11;  // 3D river: x flow speed, y wave scale; ocean: z reflection occlusion
    float4 g_w12;  // x interaction height, y field valid
    float4 g_w13;  // caustics: x surface map, y ocean present, z under, w reflected
    float4 g_w14;  // ocean water type: absorption a (1/m, RGB at ~650/550/450 nm), w = physical body colour on
    float4 g_w15;  // ocean water type: scattering b (1/m, RGB), w = body brightness
};
#endif
#define W_VERSION        g_w0.x
#define W_TIME           g_w0.y
#define W_DEBUG          ((int)g_w0.z)
#define W_ONLINE         (g_w0.x > 0.5)

// ---------------------------------------------------------------- samplers (Fox's, same slots)
SamplerState g_samplerPointClamp : register(s9);
SamplerState g_samplerLinearWrap : register(s10);
SamplerState g_samplerLinearClamp : register(s11);
SamplerState g_samplerAnisoWrap : register(s12);
SamplerComparisonState g_samplerShadowCmp : register(s15);

static const float W_PI = 3.14159265;

// ---------------------------------------------------------------- tiny helpers
float WSat(float x) { return saturate(x); }

float3 WWorldToClipXYW(float3 p, out float w)
{
    float4 q = float4(p, 1.0);
    float4 c = float4(dot(g_pv[0], q), dot(g_pv[1], q), dot(g_pv[2], q), dot(g_pv[3], q));
    w = c.w;
    return c.xyz;
}

// World point -> texture uv (0..1, y down) and view depth. Returns false when behind the camera.
bool WProjectToUv(float3 p, out float2 uv, out float viewZ)
{
    float4 q = float4(p, 1.0);
    float4 c = float4(dot(g_pv[0], q), dot(g_pv[1], q), dot(g_pv[2], q), dot(g_pv[3], q));
    viewZ = c.w;
    uv = float2(0.5, 0.5);
    if (c.w <= 1e-3)
    {
        return false;
    }
    float2 ndc = c.xy / c.w;
    uv = float2(ndc.x * 0.5 + 0.5, 0.5 - ndc.y * 0.5);
    return true;
}

// Fox ReconstructViewZ: reversed-Z depth -> positive view distance along the view axis.
float WViewZFromDepth(float d)
{
    return g_projParam.z / (d - g_projParam.w);
}

// ---------------------------------------------------------------- Fox volumetric fog (VolFog atlas t12)
// 128 depth slices of 32x? cells packed 32 across x 4 down, log2 depth encoding.
float4 WFoxFog(Texture2D fogTex, float2 pixel, float viewZ)
{
    float2 clip = (pixel / g_renderInfo.xy) * float2(2.0, -2.0) + float2(-1.0, 1.0);
    float z = saturate(log2(max(viewZ, 1e-4)) * g_fogParam[1].x) * 127.0;
    float2 uvBase = clip * float2(0.014648, 0.123047) + float2(0.015625, 0.125);
    float z0 = floor(z);
    float z1 = floor(min(z + 1.0, 127.0));
    float2 off0 = float2(frac(z0 / 32.0) * 32.0, floor(z0 / 32.0)) * float2(0.03125, 0.25);
    float2 off1 = float2(frac(z1 / 32.0) * 32.0, floor(z1 / 32.0)) * float2(0.03125, 0.25);
    float4 c0 = fogTex.SampleLevel(g_samplerLinearClamp, uvBase + off0, 0);
    float4 c1 = fogTex.SampleLevel(g_samplerLinearClamp, uvBase + off1, 0);
    float4 fog = lerp(c0, c1, frac(z));
    fog.rgb *= g_fogParam[1].y;
    return fog;   // colour = fog.rgb + colour * fog.a
}

// ---------------------------------------------------------------- Fox cascaded sun shadow (t14)
// Fox's cascade pick for a cascade-0 shadow position: atlas uv (4 cascades in 2x2), compare depth, and
// d(depth) / d(cascade-0 z) of the chosen cascade, plus the cascade level (0..3, for water_shadow.hlsli).
// False when outside all four cascades.
bool WFoxShadowAtlasLevel(float3 shadowPos, out float2 uv, out float z, out float zScale, out float level)
{
    float res = max(g_shadowMapRes.x, 1.0);
    float2 halfPix = 0.5 / res;
    float scale = g_shadowProj2[0].w;
    float area = (1.0 - 4.0 / res);
    area *= area;
    float4 c0 = float4(shadowPos, 0.0);
    float4 cx = float4(g_shadowProj2[0].x, g_shadowProj2[1].x, g_shadowProj2[2].x, g_shadowProj2[3].x);
    float4 cy = float4(g_shadowProj2[0].y, g_shadowProj2[1].y, g_shadowProj2[2].y, g_shadowProj2[3].y);
    float4 cz = float4(g_shadowProj2[0].z, g_shadowProj2[1].z, g_shadowProj2[2].z, g_shadowProj2[3].z);
    float4 c1 = float4(cx.xyz + shadowPos * cx.w, 1.0);
    float4 c2 = float4(cy.xyz + shadowPos * cy.w, 2.0);
    float4 c3 = float4(cz.xyz + shadowPos * cz.w, 3.0);
    c0.z = scale * (c0.z + 1.0);
    c1.z = scale * (c1.z + 1.0);
    c2.z = scale * (c2.z + 1.0);
    c3.z = scale * (c3.z + 1.0);
    float in0 = (all(c0.xy * c0.xy <= area) && c0.z >= 0.0) ? 1.0 : 0.0;
    float in1 = (all(c1.xy * c1.xy <= area) && c1.z >= 0.0) ? 1.0 : 0.0;
    float in2 = (all(c2.xy * c2.xy <= area) && c2.z >= 0.0) ? 1.0 : 0.0;
    float in3 = (all(c3.xy * c3.xy <= area) && c3.z >= 0.0) ? 1.0 : 0.0;
    float4 r = c3;
    float w = cz.w;
    r = in2 > 0.5 ? c2 : r;
    w = in2 > 0.5 ? cy.w : w;
    r = in1 > 0.5 ? c1 : r;
    w = in1 > 0.5 ? cx.w : w;
    r = in0 > 0.5 ? c0 : r;
    w = in0 > 0.5 ? 1.0 : w;
    level = r.w;
    uv = r.xy * 0.5 + 0.5;
    uv.y = 1.0 - uv.y;
    uv *= 0.5;
    uv = min(uv, 1.0 - halfPix * 2.0);
    float oy = saturate(level - 1.0);
    float2 offs = float2(level * 0.5 - oy, oy * 0.5);
    uv += offs + halfPix;
    z = r.z;
    zScale = scale * w;
    return in0 + in1 + in2 + in3 > 0.5;
}

bool WFoxShadowAtlas(float3 shadowPos, out float2 uv, out float z, out float zScale)
{
    float level;
    return WFoxShadowAtlasLevel(shadowPos, uv, z, zScale, level);
}

// Returns Fox's "shadow rate" (1 = lit) for an interpolated cascade-0 shadow position.
float WFoxSunShadow(Texture2D shadowTex, float3 shadowPos, float viewRange)
{
    float2 uv;
    float z;
    float zScale;
    WFoxShadowAtlas(shadowPos, uv, z, zScale);
    float4 r = float4(0.0, 0.0, z, 0.0);
    float cmp = shadowTex.SampleCmpLevelZero(g_samplerShadowCmp, uv, max(r.z, 1e-6));
    float sh = (1.0 - cmp);
    sh *= sh;
    float fade = saturate(g_light[8].x * (viewRange + g_light[8].y));
    float outShadow = fade * (1.0 - sh) + sh;
    return saturate(outShadow - g_light[8].w);
}

// Fox's cPSScene rows 8..10 hold the VIEW in forward passes (the water draws: VERIFIED 2026-10-06 on the MB
// ocean draw, PS = VS) but the INVERSE view in the deferred lighting passes (the combine). An inverse view
// has the eye position in its translation column; a view almost never does. Decide per draw.
bool WViewIsInverse()
{
    return all(abs(float3(g_view[0].w, g_view[1].w, g_view[2].w) - g_eyepos.xyz) < 0.05);
}

float3 WWorldToView(float3 p)
{
    if (WViewIsInverse())
    {
        float3 d = p - g_eyepos.xyz;
        return g_view[0].xyz * d.x + g_view[1].xyz * d.y + g_view[2].xyz * d.z;   // R^T (p - eye)
    }
    float4 q = float4(p, 1.0);
    return float3(dot(g_view[0], q), dot(g_view[1], q), dot(g_view[2], q));
}

float3 WViewDirToWorld(float3 v)
{
    if (WViewIsInverse())
    {
        return float3(dot(g_view[0].xyz, v), dot(g_view[1].xyz, v), dot(g_view[2].xyz, v));
    }
    return g_view[0].xyz * v.x + g_view[1].xyz * v.y + g_view[2].xyz * v.z;   // R^T v
}

// Cascade-0 shadow position of any world point (same transform Fox's ocean VS uses).
float3 WShadowPosOfWorld(float3 p)
{
    float4 v = float4(WWorldToView(p), 1.0);
    float4 sp = float4(dot(g_shadowProj[0], v), dot(g_shadowProj[1], v), dot(g_shadowProj[2], v), dot(g_shadowProj[3], v));
    return sp.xyz / sp.w;
}

// Distance from world point q towards the sun to the first surface Fox's shadow map holds on that sun ray
// (> 0: q lies behind it, i.e. in its shadow or inside it; <= 0: q is in front of it). False outside the
// cascades. Metres come from projecting q and q + L (orthographic sun: linear in depth).
bool WShadowSurfaceToSun(Texture2D shadowTex, float3 q, float3 L, out float m)
{
    m = 0.0;
    float2 uv;
    float z;
    float zScale;
    float3 sp = WShadowPosOfWorld(q);
    if (!WFoxShadowAtlas(sp, uv, z, zScale))
    {
        return false;
    }
    float zToward = (WShadowPosOfWorld(q + L).z - sp.z) * zScale;   // atlas depth per metre towards the sun
    if (abs(zToward) < 1e-9)
    {
        return false;
    }
    float mapZ = shadowTex.SampleLevel(g_samplerPointClamp, uv, 0).r;
    // cleared texels (nothing drawn there): no surface on this sun ray
    m = (mapZ <= 0.0 || mapZ >= 1.0) ? -1e4 : (mapZ - z) / zToward;
    return true;
}

// Reflection occlusion from the sun's shadow map (works for things that are not on screen, e.g. the underside
// of the Mother Base platform seen from above). Walks the reflected ray: when consecutive steps lie on either
// side of the SAME surface (the surface's position along the sun direction stays put), the ray went through
// it: occluded. A jump of that surface means the ray only crossed a shadow boundary in open air (e.g. leaving
// the space under a platform sideways), which is not an occlusion. Returns sky visibility 0..1.
float WReflectionSkyVisibility(Texture2D shadowTex, float3 p, float3 r, float3 L)
{
    // steps by height gained (a shallow ray must travel far to reach a platform 20+ m up)
    const float h[12] = { 0.5, 1.5, 3.0, 5.0, 8.0, 12.0, 17.0, 23.0, 30.0, 40.0, 52.0, 66.0 };
    float invUp = 1.0 / max(r.y, 0.05);
    float prevM = 0.0;
    float prevD = 0.0;
    float3 prevQ = p;
    bool havePrev = false;
    // The sun's shadow projection is orthographic (cPSScene shadowProj row 3 = (0, 0, 0, 1), VERIFIED in the africa_water capture), so a
    // point's shadow position is affine in the world: the ray's and the sun's steps are taken once, then added - not two full
    // transforms per step (river cost, amendment 39; the same result up to rounding).
    float3 sp0 = WShadowPosOfWorld(p);
    float3 spR = WShadowPosOfWorld(p + r) - sp0;
    float spLz = WShadowPosOfWorld(p + L).z - sp0.z;
    [loop]   // not unrolled: 12 x two shadow-space transforms unrolled doubled the river shader's compile time (reflection chain)
    for (int k = 0; k < 12; ++k)
    {
        float tq = min(h[k] * invUp, 400.0);
        float3 q = p + r * tq;
        float m = 0.0;
        float2 uvS;
        float zS;
        float zScale;
        float3 sp = sp0 + spR * tq;
        if (!WFoxShadowAtlas(sp, uvS, zS, zScale))
        {
            havePrev = false;
            continue;
        }
        float zToward = spLz * zScale;   // atlas depth per metre towards the sun
        if (abs(zToward) < 1e-9)
        {
            havePrev = false;
            continue;
        }
        float mapZ = shadowTex.SampleLevel(g_samplerPointClamp, uvS, 0).r;
        m = (mapZ <= 0.0 || mapZ >= 1.0) ? -1e4 : (mapZ - zS) / zToward;   // cleared texels: no surface on this sun ray
        float d = dot(q, L) + m;   // where that surface is along the sun direction
        if (havePrev && (prevM > 0.0) != (m > 0.0))
        {
            float3 dq = q - prevQ;
            float lateral = length(dq - L * dot(dq, L));
            if (abs(d - prevD) < lateral * 1.5 + 1.5)
            {
                return 0.0;
            }
        }
        prevM = m;
        prevD = d;
        prevQ = q;
        havePrev = true;
    }
    return 1.0;
}

// ---------------------------------------------------------------- screen-space reflection march (ocean + river v3)
// One march for every water shader (water review 2026-10-11, consolidation step 3; the maths is river v3's, ADR-0037
// amendment 6, which found banks and cliffs where the ocean's thickness test let the ray jump through them). The ray steps
// grow quadratically to maxDist; when it passes behind Fox's depth the crossing is bisected five times and counts as a hit
// only if the gap closes up (a real surface). A large gap left after the bisection means the ray went behind a thin object
// in front, and the march goes on. depthTex = Fox's depth (t13), sceneTex = the frame before the water, texScale = viewport
// uv -> texture uv, blur = half-width (uv) of a five-tap blur at the hit (0 = none; the ocean's wave roughness).
// Returns the scene copy's RAW colour (the caller decodes it its own way) and a weight: > 0 = a hit (confidence fading at
// the screen edges and at the end of the march); < 0 = no hit, but the ray stayed behind something solid to the end
// (a platform's underside, a leg: the colour is what is in front at the first point behind, |weight| = its edge fade); 0 = miss.
// The helper samples the scene itself because fxc (X4000) refuses a texture fetch in the caller at a uv the helper returned.
float4 WSsrTrace(Texture2D depthTex, Texture2D sceneTex, float2 texScale, float3 wp, float3 r, float jitter, float maxDist,
    int steps, float blur)
{
    float2 behind = -1.0;
    bool behindNow = false;
    float tPrev = 0.05;
    [loop]
    for (int k = 1; k <= steps; ++k)
    {
        float f = (float(k) - jitter) / float(steps);
        float t = maxDist * f * f + 0.1;
        float2 uv;
        float rz;
        if (!WProjectToUv(wp + r * t, uv, rz) || any(uv < 0.0) || any(uv > 1.0))
        {
            break;
        }
        float d = depthTex.SampleLevel(g_samplerPointClamp, uv * texScale, 0).x;
        float gap = d > 0.0 ? rz - WViewZFromDepth(d) : -1.0;   // d = 0: sky, nothing to hit
        behindNow = gap > 0.02;
        if (gap > 0.02)
        {
            if (behind.x < 0.0)
            {
                behind = uv;
            }
            float a = tPrev, b = t;
            float2 uvh = uv;
            [unroll]
            for (int j = 0; j < 5; ++j)
            {
                float m = 0.5 * (a + b);
                float2 uvm;
                float rzm;
                WProjectToUv(wp + r * m, uvm, rzm);
                float szm = WViewZFromDepth(max(depthTex.SampleLevel(g_samplerPointClamp, uvm * texScale, 0).x, 1e-6));
                if (rzm > szm)
                {
                    b = m;
                    uvh = uvm;
                    gap = rzm - szm;
                }
                else
                {
                    a = m;
                }
            }
            if (gap < max(0.15, b * 0.03) + (b - a) * 2.0)
            {
                float2 e = saturate(min(uvh, 1.0 - uvh) * 10.0);
                float3 c = sceneTex.SampleLevel(g_samplerLinearClamp, uvh * texScale, 0).rgb;
                if (blur > 0.0005)
                {
                    c = (c * 2.0 + sceneTex.SampleLevel(g_samplerLinearClamp, (uvh + float2(blur, 0.0)) * texScale, 0).rgb +
                         sceneTex.SampleLevel(g_samplerLinearClamp, (uvh - float2(blur, 0.0)) * texScale, 0).rgb +
                         sceneTex.SampleLevel(g_samplerLinearClamp, (uvh + float2(0.0, blur)) * texScale, 0).rgb +
                         sceneTex.SampleLevel(g_samplerLinearClamp, (uvh - float2(0.0, blur)) * texScale, 0).rgb) / 6.0;
                }
                return float4(c, e.x * e.y * saturate((1.0 - f) * 4.0));
            }
        }
        tPrev = t;
    }
    if (behindNow && behind.x >= 0.0)
    {
        float2 e = saturate(min(behind, 1.0 - behind) * 10.0);
        float3 c = sceneTex.SampleLevel(g_samplerLinearClamp, behind * texScale, 0).rgb;
        return float4(c, -(e.x * e.y));
    }
    return float4(0.0, 0.0, 0.0, 0.0);
}

// ---------------------------------------------------------------- the sky as the water sees it (water review item A)
// A persistent map of the upper hemisphere (512 x 128, water_skypano_cs.hlsl) filled from the sky pixels of the frame copy the
// sea takes before it draws (Fox draws its sky and clouds right after the lighting combine, before the sea: FINDINGS "Real sky in
// the reflections"). Azimuth along u, elevation along v with more texels near the horizon (where a calm sea reflects):
// v = 1 - sqrt(elevation / 90 deg), v = 0 zenith, v = 1 horizon. rgb = the frame's encoded colour (tonemap + gamma, decode like the
// scene copy), a = how recently / how surely this direction was seen (0 = never: the caller keeps its own sky).
static const float W_SKYPANO_W = 512.0;
static const float W_SKYPANO_H = 128.0;

float3 WSkyPanoDir(float2 uv)
{
    float az = (uv.x - 0.5) * 2.0 * W_PI;
    float t = saturate(1.0 - uv.y);
    float el = t * t * 0.5 * W_PI;
    float ce = cos(el);
    return float3(ce * cos(az), sin(el), ce * sin(az));
}

float2 WSkyPanoUv(float3 d)
{
    float el = asin(saturate(d.y));
    float az = atan2(d.z, d.x);
    return float2(az / (2.0 * W_PI) + 0.5, 1.0 - sqrt(el / (0.5 * W_PI)));
}

// Caustic focusing from the convergence of refracted sun rays (Jacobian of the ray map):
// a ray through a surface with slope s lands displaced by depth * k * s (k ~ 1 - 1/1.33), so light
// is concentrated by 1 / det(I + depth * k * dS/dx). dsdx = (dsx/dx, dsz/dz, dsx/dz).
float WCausticFromSlopeDerivs(float3 dsdx, float depth)
{
    float k = depth * 0.25;
    float a = 1.0 + k * dsdx.x;
    float d = 1.0 + k * dsdx.y;
    float b = k * dsdx.z;
    float det = a * d - b * b;
    return clamp(1.0 / max(abs(det), 0.15), 0.0, 4.0);
}

// ---------------------------------------------------------------- Fox tonemap + gamma (post-combine targets)
// TppTonemap: linear below a, rational shoulder above. p = (k, a, c), with k * c^2 = 1 (C1 continuous).
float3 WTppTonemap(float3 x, float3 p)
{
    float k = max(p.x, 1e-4);
    float a = p.y;
    float c = max(p.z, 1e-4);
    float3 hi = a + c - 1.0 / (k * (x + c - a));
    return x <= a ? x : hi;
}

float3 WTppTonemapInverse(float3 y, float3 p)
{
    float k = max(p.x, 1e-4);
    float a = p.y;
    float c = max(p.z, 1e-4);
    float3 ycl = min(y, a + c - 1e-3);
    float3 hi = 1.0 / (k * (a + c - ycl)) - c + a;
    return y <= a ? y : hi;
}

float3 WFoxGammaEncode(float3 c)
{
    c = max(c, 0.0);
    float3 lo = c * 12.92;
    float3 hi = 1.055 * exp2(log2(max(c, 1e-5)) * 0.416667) - 0.055;
    return c <= 0.003131 ? lo : hi;
}

float3 WGammaDecode(float3 s)
{
    s = saturate(s);
    float3 lo = s / 12.92;
    float3 hi = pow((s + 0.055) / 1.055, 2.4);
    return s <= 0.04045 ? lo : hi;
}

// ---------------------------------------------------------------- hashing / noise
float WHash12(float2 p)
{
    float3 p3 = frac(float3(p.xyx) * 0.1031);
    p3 += dot(p3, p3.yzx + 33.33);
    return frac((p3.x + p3.y) * p3.z);
}

float WIgn(float2 pixel)   // interleaved gradient noise (Jimenez 2014)
{
    return frac(52.9829189 * frac(dot(pixel, float2(0.06711056, 0.00583715))));
}

float WValueNoise(float2 p)
{
    float2 i = floor(p);
    float2 f = frac(p);
    f = f * f * (3.0 - 2.0 * f);
    float a = WHash12(i);
    float b = WHash12(i + float2(1, 0));
    float c = WHash12(i + float2(0, 1));
    float d = WHash12(i + float2(1, 1));
    return lerp(lerp(a, b, f.x), lerp(c, d, f.x), f.y);
}

// ---------------------------------------------------------------- interaction marks (water_field_cs)
// Geometry just under the surface at this pixel (rocks, banks, struts, legs) marks its world cell.
// UAV u1 (bound by the plugin with the colour target in slot 0; our shaders write SV_Target0 only).
RWTexture2D<uint> g_marks : register(u1);

void WMarkContact(float3 wp, float behind)
{
    if (W_ONLINE && g_w5.x > 0.5 && g_w12.w < 0.5 && behind >= 0.0 && behind < 0.35)   // g_w12.w: obstacle pass feeds the field
    {
        float cell = g_w5.w / 256.0;
        int2 c = int2(floor(wp.xz / cell));
        uint2 t = uint2(c & 255);
        uint v = uint(saturate(1.0 - behind / 0.35) * 255.0);
        InterlockedMax(g_marks[t], v);
    }
}

// River flow (water_river.hlsli -> water_field_cs). Fox scrolls river normal maps with a per-material
// offset (cPSMaterial[0]); the change of that offset since last frame, mapped from uv to world with
// screen derivatives, is the water's world velocity at this pixel.
//   u2 RWBuffer<uint>: 64 material slots x 2 frame parities x 3 (offset x, offset y, frame stamp)
//   u3 RWTexture2D<uint>: per field cell, world velocity xz packed as two halves (0 = none)
RWBuffer<uint> g_flowState : register(u2);
RWTexture2D<uint> g_flowVel : register(u3);

uint WMaterialSlot()
{
    uint h = asuint(g_mat[6].x) * 73856093u ^ asuint(g_mat[6].y) * 19349663u ^ asuint(g_mat[1].x) * 83492791u ^
        asuint(g_mat[1].z) * 2654435761u ^ asuint(g_mat[2].y) * 40503u;
    return (h ^ (h >> 13)) & 63u;
}

// Returns the material's offset velocity (uv units / s) and whether it is valid this frame.
bool WMaterialOffsetVelocity(float2 offNow, out float2 vel)
{
    vel = 0.0;
    uint frame = (uint)g_w7.x;
    float dt = g_w5.z;
    uint slot = WMaterialSlot();
    uint cur = (slot * 2u + (frame & 1u)) * 3u;
    uint prv = (slot * 2u + ((frame + 1u) & 1u)) * 3u;
    float2 offPrev = float2(asfloat(g_flowState[prv]), asfloat(g_flowState[prv + 1u]));
    uint stamp = g_flowState[prv + 2u];
    g_flowState[cur] = asuint(offNow.x);
    g_flowState[cur + 1u] = asuint(offNow.y);
    g_flowState[cur + 2u] = frame;
    if (stamp + 1u != frame || dt <= 1e-4)
    {
        return false;
    }
    float2 d = offNow - offPrev;
    d -= round(d);   // offsets wrap at 1
    vel = d / dt;
    return all(abs(d) < 0.08);
}

// River shallow-water simulation (water_swe_cs): the river PS reports its surface height and Fox's
// flow per simulation cell (u4, u5); the solver runs at the next frame's first river draw.
RWTexture2D<uint> g_sweSurf : register(u4);
RWTexture2D<uint> g_sweFlow : register(u5);

void WSweReport(float3 wp, float2 flowXZ, bool hasFlow)
{
    if (!(W_ONLINE && g_w8.x > 0.5))
    {
        return;
    }
    int2 c = int2(floor(wp.xz / g_w8.z));
    uint2 t = uint2(c & 511);
    InterlockedMax(g_sweSurf[t], (uint)clamp((wp.y + 3000.0) * 256.0, 1.0, 4294967040.0));
    if (hasFlow)
    {
        float2 v = clamp(flowXZ, -6.0, 6.0);
        uint packed = f32tof16(v.x) | (f32tof16(v.y) << 16);
        g_sweFlow[t] = packed == 0u ? 1u : packed;
    }
}

void WWriteFlowVelocity(float3 wp, float2 velXZ)
{
    float cell = g_w5.w / 256.0;
    int2 c = int2(floor(wp.xz / cell));
    uint2 t = uint2(c & 255);
    float2 v = clamp(velXZ, -6.0, 6.0);
    uint packed = f32tof16(v.x) | (f32tof16(v.y) << 16);
    g_flowVel[t] = packed == 0u ? 1u : packed;
}

// ---------------------------------------------------------------- lighting
float WFresnelSchlick(float cosTheta, float f0)
{
    float m = saturate(1.0 - cosTheta);
    float m2 = m * m;
    return f0 + (1.0 - f0) * m2 * m2 * m;
}

// GGX distribution with alpha^2 = a2.
float WGgxD(float nh, float a2)
{
    float d = nh * nh * (a2 - 1.0) + 1.0;
    return a2 / max(W_PI * d * d, 1e-7);
}

float WSmithG1(float nx, float a2)
{
    return 2.0 * nx / max(nx + sqrt(a2 + (1.0 - a2) * nx * nx), 1e-5);
}

// Sun specular (radiance) for a directional light of irradiance sunColor, with the sun's angular radius
// folded into the roughness so the disk does not alias to a single pixel.
float3 WSunSpecular(float3 n, float3 v, float3 l, float a2, float f0, float3 sunColor)
{
    float3 h = normalize(v + l);
    float nl = saturate(dot(n, l));
    float nv = saturate(dot(n, v)) + 1e-4;
    float nh = saturate(dot(n, h));
    float vh = saturate(dot(v, h));
    float D = WGgxD(nh, a2);
    float G = WSmithG1(nl, a2) * WSmithG1(nv, a2);
    float F = WFresnelSchlick(vh, f0);
    return sunColor * (D * G * F / (4.0 * nv)) * nl;
}

#endif
