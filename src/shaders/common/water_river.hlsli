#ifndef MGSVCS_WATER_RIVER_HLSLI
#define MGSVCS_WATER_RIVER_HLSLI

// GAME_BUILD: 1.0.15.4
// Our river pixel shader (ADR-0031 W7). Same input/output signature and Fox bindings as Fox's river
// shader (ac5ca67fc05aac36, decoded from its annotated disassembly), plus b12 (live settings) and
// t24 (interaction field). Fox's river works in display space (no tonemap): scene copy t3 is decoded
// from gamma, lit, fogged, encoded again; output is premultiplied with a soft depth edge. Kept.
//
// What changes vs Fox: GGX sun + glitter, screen-space reflections (t3 + depth) over Fox's cubemap,
// real refraction with depth absorption tinted by Fox's per-river colour (t0 x vertex colour),
// a third, faster flow-scrolled normal layer, and foam where rocks, banks or Snake break the surface
// (depth difference), carried downstream by Fox's own UV scrolling.

#include "water_common.hlsli"

// Fox's TppPrimRiverTl family: TlHnmRpl (ac5c), TlRpl (b1c7), TlHnm (14fc), Tl (f6ee) share inputs, textures
// and material constants; only the Rpl variants bind the screen-space ripple texture (t6, cb4[2].yzw).
#ifndef MGSVCS_RIVER_RIPPLE
#define MGSVCS_RIVER_RIPPLE 1
#endif

Texture2D g_rvBase : register(t0);
Texture2D g_rvNormal : register(t1);
TextureCube g_rvCube : register(t2);
Texture2D g_rvScene : register(t3);       // Fox's copy of the frame so far (LDR, gamma)
Texture2D g_rvSecond : register(t4);
Texture2D g_rvMask : register(t5);
Texture2D g_rvRipple : register(t6);      // Fox screen-space ripple height (512x288)
Texture2D g_rvFog : register(t12);
Texture2D g_rvDepth : register(t13);
Texture2D g_rvShadow : register(t14);
Texture2D g_rvField : register(t24);
Texture2D g_rvSwe : register(t25);        // river simulation: x surface perturbation, yz velocity, w foam

struct RiverIn
{
    float4 color : COLOR0;
    float4 pos : SV_Position;
    float2 uv0 : TEXCOORD0;
    float2 uv1 : TEXCOORD5;
    float3 t1 : TEXCOORD1;      // z = view distance
    float4 shadow : TEXCOORD2;  // xyz cascade-0 shadow position
    float4 t3 : TEXCOORD3;
    float3 world : TEXCOORD4;   // world position
    float3 tbn0 : TEXCOORD6;    // world direction of local x (tangent)
    float3 tbn1 : TEXCOORD7;    // local y (bitangent)
    float3 tbn2 : TEXCOORD8;    // local z (normal)
};

struct RiverOut
{
    float4 c0 : SV_Target0;   // Fox also writes SV_Target1 (unbound); slot 1 is our marks UAV
};

float3 RvDecodeNormal(float2 wy)
{
    float2 n = wy * 2.0 - 1.0;
    return float3(n, sqrt(saturate(1.0 - dot(n, n)) + 1e-4));
}

float3 RvScene(float2 uv)
{
    return WGammaDecode(g_rvScene.SampleLevel(g_samplerLinearClamp, uv, 0).rgb);
}

// Screen-space reflection against Fox's depth (rivers are small: short, cheap march).
float4 RvSsr(float3 wp, float3 r, float jitter)
{
    const int kSteps = 16;
    float maxDist = 60.0;
    float tPrev = 0.0;
    [loop]
    for (int i = 1; i <= kSteps; ++i)
    {
        float f = (float(i) - jitter) / float(kSteps);
        float t = maxDist * f * f + 0.15;
        float2 uv;
        float rz;
        if (!WProjectToUv(wp + r * t, uv, rz) || any(uv < 0.0) || any(uv > 1.0))
        {
            break;
        }
        float d = g_rvDepth.SampleLevel(g_samplerPointClamp, uv, 0).x;
        if (d > 0.0)
        {
            float sz = WViewZFromDepth(d);
            if (rz > sz + 0.03 && rz - sz < max(0.6, t * 0.1))
            {
                float a = tPrev, b = t;
                float2 uvh = uv;
                [unroll]
                for (int j = 0; j < 4; ++j)
                {
                    float m = 0.5 * (a + b);
                    float2 uvm;
                    float rzm;
                    WProjectToUv(wp + r * m, uvm, rzm);
                    float szm = WViewZFromDepth(max(g_rvDepth.SampleLevel(g_samplerPointClamp, uvm, 0).x, 1e-6));
                    if (rzm > szm) { b = m; uvh = uvm; } else { a = m; }
                }
                float2 e = saturate(min(uvh, 1.0 - uvh) * 12.0);
                return float4(RvScene(uvh), e.x * e.y * saturate(1.0 - f * f));
            }
        }
        tPrev = t;
    }
    return 0.0;
}

RiverOut RiverMain(RiverIn i)
{
    bool online = W_ONLINE;
    float flowDetail = online ? g_w6.x : 1.0;
    float foamAmt = online ? g_w6.y : 1.0;
    float clarityScale = online ? g_w6.z : 1.0;
    float rippleAmt = online ? g_w6.w : 1.0;
    float glitter = online ? g_w3.x : 1.0;
    float specBoost = online ? g_w3.w : 1.0;
    bool ssrOn = online ? (g_w2.x > 0.5) : true;
    float refrStrength = online ? g_w2.y : 1.0;
    float shoreWidth = online ? max(g_w3.z, 0.05) : 1.5;
    float time = online ? W_TIME : g_mat[0].x * 30.0;
    int debugView = online ? W_DEBUG : 0;

    float2 pixel = i.pos.xy - 0.5;
    float viewZ = i.t1.z;
    float3 wp = i.world;
    float3 toEye = g_eyepos.xyz - wp;
    float dist = max(length(toEye), 1e-3);
    float3 V = toEye / dist;
    float2 suv = (pixel + 0.496094) * g_renderBuffer.zw;

    // ---- normals: Fox's two scrolling layers + our faster third layer + Fox's ripple texture
    float4 off = g_mat[0];
    float2 sc = g_mat[6].xy;
    float3 n0 = RvDecodeNormal(g_rvNormal.Sample(g_samplerLinearWrap, off.xy + sc.x * i.uv0).wy);
    float3 n1 = RvDecodeNormal(g_rvNormal.Sample(g_samplerLinearWrap, off.zw + sc.y * 0.97 * i.uv0).wy);
    float3 n2 = RvDecodeNormal(g_rvNormal.Sample(g_samplerLinearWrap, off.xy * 1.7 + sc.x * 3.3 * i.uv0 + 0.37).wy);
    // Fine normals alias into speckle at distance (no mip variance here): flatten them with distance.
    float distFlat = lerp(1.0, 0.3, saturate(viewZ / 35.0));
    float3 nl = normalize(float3((n0.xy + n1.xy + n2.xy * 0.25 * flowDetail * saturate(1.0 - viewZ / 25.0)) * distFlat,
        n0.z * n1.z));
    float3 N = normalize(nl.x * i.tbn0 + nl.y * i.tbn1 + nl.z * i.tbn2);
#if MGSVCS_RIVER_RIPPLE
    {
        float2 rippleUv = pixel / g_renderInfo.xy;
        float base = g_rvRipple.Sample(g_samplerLinearWrap, rippleUv).x;
        float right = g_rvRipple.Sample(g_samplerLinearWrap, rippleUv + float2(g_mat[2].z, 0.0)).x;
        float bottom = g_rvRipple.Sample(g_samplerLinearWrap, rippleUv + float2(0.0, g_mat[2].w)).x;
        // camera axes in world (either layout of Fox's view rows, see WViewIsInverse)
        float3 cx = WViewDirToWorld(float3(1.0, 0.0, 0.0));
        float3 cz = WViewDirToWorld(float3(0.0, 0.0, 1.0));
        float3 camX = normalize(float3(cx.x, 0.0, cx.z));
        float3 camZ = normalize(float3(cz.x, 0.0, cz.z));
        float2 g = float2(base - right, base - bottom);
        float3 rippleN = normalize(float3(g.x, 2.0 - max(abs(g.x), abs(g.y)), g.y));
        float2 add = float2(dot(camX, rippleN), dot(camZ, rippleN)) * g_mat[2].y * rippleAmt;
        N = normalize(N + float3(add.x, 0.0, add.y));
    }
#endif
    float fieldFoam = 0.0;
    if (online && g_w5.x > 0.5)
    {
        float valid = saturate((g_w5.w * 0.5 - 2.0 - max(abs(wp.x - g_eyepos.x), abs(wp.z - g_eyepos.z))) / 4.0);
        if (valid > 0.0)
        {
            float4 f = g_rvField.SampleLevel(g_samplerLinearWrap, wp.xz / g_w5.w, 0) * valid;
            // bounded: a misbehaving simulation must never tip the surface sideways (in-game 2026-10-05)
            float2 fs = clamp(float2(-f.y, -f.z), -0.25, 0.25);
            N = normalize(N + float3(fs.x, 0.0, fs.y));
            fieldFoam = min(f.w, 0.5);
        }
    }
    // Waterfall sheets are drawn with this shader too: contact foam / caustics only on flat water.
    float flat = saturate((normalize(i.tbn2).y - 0.6) * 5.0);
    // ---- river simulation: flow around rocks (velocity-scrolled ripples), standing waves, white water
    float2 sweVel = 0.0;
    float sweFoam = 0.0;
    float sweValid = 0.0;
    if (online && g_w8.x > 0.5)
    {
        float halfSize = g_w8.y * 0.5;
        sweValid = saturate((halfSize - 4.0 - max(abs(wp.x - g_eyepos.x), abs(wp.z - g_eyepos.z))) / 6.0) * flat;
        if (sweValid > 0.0)
        {
            float2 suvw = wp.xz / g_w8.y;
            float e = g_w8.z / g_w8.y;
            float4 o = g_rvSwe.SampleLevel(g_samplerLinearWrap, suvw, 0);
            // NaN guard: min(NaN, 1) returns 1 on GPUs (IEEE minNum) -> a NaN would render as solid foam
            o = (o == o) ? o : 0.0;
            float px = g_rvSwe.SampleLevel(g_samplerLinearWrap, suvw + float2(e, 0), 0).x -
                g_rvSwe.SampleLevel(g_samplerLinearWrap, suvw - float2(e, 0), 0).x;
            float pz = g_rvSwe.SampleLevel(g_samplerLinearWrap, suvw + float2(0, e), 0).x -
                g_rvSwe.SampleLevel(g_samplerLinearWrap, suvw - float2(0, e), 0).x;
            sweVel = o.yz;
            sweFoam = o.w * g_w9.y;
            float2 grad = float2(px, pz) / (2.0 * g_w8.z);
            // two-phase flow map: detail ripples carried by the simulated velocity
            const float period = 1.6;
            float ph0 = frac(time / period);
            float ph1 = frac(time / period + 0.5);
            float w0 = 1.0 - abs(2.0 * ph0 - 1.0);
            float2 baseUv = wp.xz / 1.6;
            float2 uvA = baseUv - sweVel * ph0 * period / 1.6;
            float2 uvB = baseUv - sweVel * ph1 * period / 1.6 + 0.5;
            float2 nA = g_rvNormal.Sample(g_samplerLinearWrap, uvA).wy * 2.0 - 1.0;
            float2 nB = g_rvNormal.Sample(g_samplerLinearWrap, uvB).wy * 2.0 - 1.0;
            float2 nf = nA * w0 + nB * (1.0 - w0);
            float speedLook = saturate(length(sweVel) * 0.8 + 0.25);
            float2 add = nf * g_w8.w * speedLook * distFlat - clamp(grad * g_w9.x, -0.2, 0.2);
            add = clamp(add, -0.35, 0.35);
            N = normalize(N + float3(add.x, 0.0, add.y) * sweValid);
        }
    }
    float nv = saturate(dot(N, V));
    // Reflections use a smoother normal further away (a distant reflection is a blurred band).
    float3 Nr = normalize(lerp(N, normalize(i.tbn2), saturate(viewZ / 30.0) * 0.6));
    float3 R = reflect(-V, Nr);
    float F = WFresnelSchlick(saturate(dot(Nr, V)), 0.02);

    // ---- light (Fox inputs, display-space units like Fox)
    float3 L = normalize(g_objLocal[0].xyz);
    float3 sunColor = g_exposure.z * g_objLocal[1].xyz;
    float shadow = WFoxSunShadow(g_rvShadow, i.shadow.xyz, viewZ);
    // Fox's CalculateHemisphereAmbinetLight exactly: c1 + N.y * c0 (river asm), times exposure.
    float3 amb = g_exposure.z * (g_light[1].xyz + N.y * g_light[0].xyz);
    float3 weather = g_mat[7].xyz;

    // ---- water colour: Fox's per-river base texture x vertex colour
    float3 baseTex = WGammaDecode(g_rvBase.Sample(g_samplerLinearWrap, i.uv0).rgb) * i.color.rgb;
    float3 waterTint = max(baseTex, 0.02);

    // ---- depth under the surface
    float rawDepth = g_rvDepth.SampleLevel(g_samplerPointClamp, suv, 0).x;
    float sceneZ = rawDepth > 0.0 ? WViewZFromDepth(rawDepth) : 1e6;
    float waterDepth = max(sceneZ - viewZ, 0.0);
    float thickness = waterDepth * dist / max(viewZ, 1e-3);

    // ---- refraction + absorption (tint from the river's own colour: murky rivers stay murky)
    float clarity = 1.15 * clarityScale;
    float3 sigma = (3.0 / clarity) * ((1.15 - normalize(waterTint + 0.05)) * 1.4 + 0.25);
    float3 transmit = exp(-sigma * thickness);
    float2 ruv = suv + N.xz * refrStrength * 0.035 * saturate(thickness) / max(sqrt(viewZ), 1.0);
    float rd = g_rvDepth.SampleLevel(g_samplerPointClamp, ruv, 0).x;
    float rz = rd > 0.0 ? WViewZFromDepth(rd) : 1e6;
    ruv = rz > viewZ ? ruv : suv;
    float3 bg = RvScene(ruv);
    // caustics on the riverbed, from the convergence of Fox's flowing normal map (same scroll)
    float causticAmt = online ? g_w5.y : 1.0;
    if (causticAmt > 0.0 && thickness > 0.03)
    {
        float3 bed = wp - V * thickness;
        float bedLit = WFoxSunShadow(g_rvShadow, WShadowPosOfWorld(bed), viewZ + thickness);
        float2 cuv = off.xy + sc.x * i.uv0;
        float e = 1.0 / 256.0;
        float2 c0 = g_rvNormal.SampleLevel(g_samplerLinearWrap, cuv, 1).wy * 2.0 - 1.0;
        float2 cx = g_rvNormal.SampleLevel(g_samplerLinearWrap, cuv + float2(e, 0), 1).wy * 2.0 - 1.0;
        float2 cz = g_rvNormal.SampleLevel(g_samplerLinearWrap, cuv + float2(0, e), 1).wy * 2.0 - 1.0;
        float3 dsdx = float3(cx.x - c0.x, cz.y - c0.y, cz.x - c0.x) * (256.0 / max(sc.x, 0.1)) * 0.5;
        float caustic = WCausticFromSlopeDerivs(dsdx, min(waterDepth, 3.0) + 0.2);
        float fadeDepth = saturate(thickness * 3.0) * exp(-thickness * 0.4);
        fadeDepth *= flat * saturate(1.0 - viewZ / 30.0);
        bg *= 1.0 + (caustic - 1.0) * causticAmt * 0.7 * fadeDepth * bedLit * saturate(L.y * 3.0);
    }
    float3 inscatter = waterTint * (amb + sunColor * saturate(L.y) * shadow * 0.5) * 0.9;
    float3 under = bg * transmit + inscatter * (1.0 - transmit);

    // ---- reflection: SSR, then Fox's cubemap (as Fox scales it)
    float3 cube = WGammaDecode(g_rvCube.SampleLevel(g_samplerLinearClamp, R, 0).rgb);
    float3 refl = cube * max(sunColor * 0.6 + amb, float3(0.2, 0.2, 0.3)) * lerp(1.0, weather, 0.5);
    float ssrHit = 0.0;
    if (ssrOn)
    {
        float4 ssr = RvSsr(wp, R, WIgn(pixel));
        // fade screen-space reflections where the surface is rough (they scatter into noise) and far away
        float calm = saturate(1.0 - length(N.xz - normalize(i.tbn2).xz) * 4.0) * saturate(1.0 - viewZ / 80.0);
        ssr.a *= calm;
        refl = lerp(refl, ssr.rgb, ssr.a);
        ssrHit = ssr.a;
    }

    // ---- sun specular + glitter
    float3 spec = WSunSpecular(N, V, L, 0.006, 0.02, sunColor) * specBoost;
    // Calm river (human 2026-10-05: "too much noise / distracting reflections"): no glitter sparkles on rivers.
    if (false && glitter > 0.0)
    {
        float2 cell = floor(wp.xz * 14.0);
        float flick = floor(time * 8.0);
        float2 jit = float2(WHash12(cell + flick * 0.37), WHash12(cell.yx + flick * 1.13)) * 2.0 - 1.0;
        float3 Ng = normalize(N + float3(jit.x, 0.0, jit.y) * 0.18);
        float mask = step(0.8, WHash12(cell * 1.7 + flick));
        spec += WSunSpecular(Ng, V, L, 0.0008, 0.02, sunColor) * mask * glitter * 0.5 * saturate(1.0 - viewZ / 120.0);
    }
    spec *= shadow;

    // ---- white water: where rocks, banks or legs break the surface, carried by Fox's flow scroll
    float contact = saturate(1.0 - waterDepth / (shoreWidth * 0.2)) * flat;
    float2 flowUv = off.xy + sc.x * i.uv0;
    float streak = WValueNoise(flowUv * float2(9.0, 3.0) * 2.0) * 0.6 + WValueNoise(flowUv * 23.0 + 5.1) * 0.4;
    float rough = saturate(length(nl.xy) * 1.6 - 0.25);
    float ring = contact * contact * smoothstep(0.4, 0.8, streak + contact * 0.25);
    float whitewater = saturate(rough * streak - 0.45) * lerp(1.2, 0.5, flat);
    // Human 2026-10-05: banks all white; foam should only appear where water hits a hard surface.
    // Shallow-based (ring) and noise-based (whitewater) foam are off; Fox's own overlay layer (Ol)
    // still draws its authored whitewater. Impact foam comes with the river v2 simulation.
    float foam = 0.0 * (ring + whitewater);
    if (sweValid > 0.0)
    {
        float2 fuvA = wp.xz * 0.9 - sweVel * frac(time / 1.6) * 1.6 * 0.9;
        float2 fuvB = wp.xz * 0.9 - sweVel * frac(time / 1.6 + 0.5) * 1.6 * 0.9 + 7.3;
        float fw = 1.0 - abs(2.0 * frac(time / 1.6) - 1.0);
        float lace = WValueNoise(fuvA * 2.3) * fw + WValueNoise(fuvB * 2.3) * (1.0 - fw);
        foam += saturate((min(sweFoam, 1.0) * 1.2 - (1.0 - lace) * 0.7) * 2.0) * sweValid * 0.8;
    }
    foam = saturate(foam * foamAmt + fieldFoam * streak * 1.5);
    float3 foamColor = (sunColor * saturate(dot(N, L)) * shadow + amb) * 0.85;

    // ---- compose
    float3 col = lerp(under, refl, F);
    col = lerp(col, foamColor, foam);
    col += spec * (1.0 - foam);

    if (debugView == 1) col = N * 0.5 + 0.5;
    else if (debugView == 2) col = float3(foam, contact, rough);
    else if (debugView == 3) col = float3(ssrHit, 0.0, 0.0) + refl * 0.5;
    else if (debugView == 4) col = transmit;
    else if (debugView == 6) col = float3(sweFoam, length(sweVel) * 0.25, sweValid);   // river simulation
    else if (debugView == 7) col = float3(fieldFoam, 0.0, 0.0) + abs(N.xzy - float3(0, 0, 1)) * 0.0;

    float4 fog = WFoxFog(g_rvFog, pixel, viewZ);
    if (debugView == 0)
    {
        col = fog.rgb + col * fog.a;
    }
    col = WFoxGammaEncode(saturate(col));
    float edge = saturate(waterDepth * 6.0);
    RiverOut o;
    o.c0 = float4(col * edge, edge);
    // No contact marks from rivers: a shallow riverbed is within the mark range almost everywhere, which
    // turned whole shallow areas into flickering obstacles (white foam sheets, navy over-tilted normals,
    // in-game 2026-10-05). The river simulation finds rocks and Snake from its own bed cache instead.
    float2 reportedFlow = 0.0;
    bool hasFlow = false;
    if (online && g_w5.x > 0.5 && flat > 0.5)
    {
        // world velocity: pattern moves by -d(offset)/scale in uv; uv -> world from screen derivatives
        float2 offVel;
        if (WMaterialOffsetVelocity(off.xy, offVel))
        {
            float3 dPdx = ddx(wp);
            float3 dPdy = ddy(wp);
            float2 dUdx = ddx(i.uv0);
            float2 dUdy = ddy(i.uv0);
            float det = dUdx.x * dUdy.y - dUdx.y * dUdy.x;
            if (abs(det) > 1e-12)
            {
                float3 dPdu = (dUdy.y * dPdx - dUdx.y * dPdy) / det;
                float3 dPdv = (-dUdy.x * dPdx + dUdx.x * dPdy) / det;
                float2 uvVel = -offVel / max(sc.x, 1e-3);
                float3 v = dPdu * uvVel.x + dPdv * uvVel.y;
                WWriteFlowVelocity(wp, v.xz);
                reportedFlow = v.xz;
                hasFlow = true;
            }
        }
    }
    if (flat > 0.5)
    {
        WSweReport(wp, reportedFlow, hasFlow);
    }
    return o;
}

#endif
