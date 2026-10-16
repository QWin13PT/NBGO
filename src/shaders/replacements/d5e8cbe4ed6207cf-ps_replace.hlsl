// ORIGINAL_HASH: d5e8cbe4ed6207cf (fox3ddf_hair_ps, G-buffer pass)
// GAME_BUILD: 1.0.15.4
// Our copy of Fox's hair G-buffer shader (side project "Snake's hair"; analysis/materials.md "Hair"). Same inputs,
// registers and outputs as Fox's; with g_hairL0.x = 0 it is Fox's math line for line.
//
// Fox: one Kajiya-Kay strand highlight for one light (cPSSystem m_dominantLightDir), strand = binormal (texture V axis),
// computed here and stored as a number in RT2.y (the specular channel); the lighting passes multiply their own (very broad)
// lobe by it. Our look changes only what this shader stores (highlights: g_hairL0.x = 1; glow: g_hairL1.y > 0):
//   - primary highlight: textbook Kajiya-Kay on the strand shifted along the normal by g_tex_shift (Scheuermann 2004),
//     Fox's exponent, plus a constant shift (L0.y)
//   - secondary highlight: the light that enters the strand, reflects off its back and leaves again (Marschner's TRT):
//     shifted the other way (L0.z), wider (exponent x L1.x), strength L0.w, broken up by the shift texture. RT2.y is one
//     number, so it cannot carry the hair colour; it is scaled by the hair's brightness instead
//   - backlight glow (Marschner's TT, light passing through): RT2.w (translucency) is raised when the eye looks toward
//     the light (L1.y strength, L1.z sharpness). Fox's sun / lamp pass turns that into wrap lighting near the silhouette,
//     its shadow included, tinted by the albedo
// Outputs: RT0 = (albedo, 1), RT1 = (view normal xy, z, cube-map intensity), RT2 = (roughness, highlight, material
// index, translucency).

cbuffer cPSSystem : register(b0)
{
    float4 m_param;            // .w scales the cut-out (1 in both captures)
    float4 m_renderInfo;
    float4 m_renderBuffer;
    float4 m_dominantLightDir; // view space, light -> scene; .w = on (1)
};

cbuffer cPSMaterial : register(b4)
{
    float4 m_materials[8];     // [0].x material index (129 / 255); [2].x exponent scale (30), [2].y shift scale (1);
                               // [3].x sheen power (5); [4] sheen colour (1, 1, 1) and amount (0.2); [5].xy shift tiling
};

#ifdef MGSVCS_HAIR_L0
static const float4 g_hairL0 = MGSVCS_HAIR_L0;   // offline replay (tools/rdc_replace_test.py MGSVCS_DEFINES)
static const float4 g_hairL1 = MGSVCS_HAIR_L1;
#else
cbuffer cMgsvcsHair : register(b12)
{
    float4 g_hairL0;           // x our highlights on, y primary shift, z secondary shift, w secondary strength
    float4 g_hairL1;           // x secondary exponent (fraction of the primary's), y glow strength (0 = off),
                               // z glow sharpness, w primary strength (with our highlights)
};
#endif

Texture2D g_tex_diffuse : register(t0);
Texture2D g_tex_srm_hair : register(t1);      // x specular mask, y roughness, z cube-map intensity
Texture2D g_tex_translucent : register(t2);   // y translucency
Texture2D g_tex_shift : register(t3);         // x strand shift (0.5 = none)
Texture2D g_MaterialTexture : register(t10);  // 256 x 2; row 1 .w = anisotropy (0.90 for hair)
Texture2D g_tex_mesh : register(t15);         // 8 x 8: x fade rank, w cut-out (ours under soft hair edges, ADR-0048)
SamplerState g_sampler_diffuse : register(s0);
SamplerState g_sampler_srm_hair : register(s1);
SamplerState g_sampler_translucent : register(s2);
SamplerState g_sampler_shift : register(s3);
SamplerState g_samplerPoint_Wrap : register(s8);

struct PSIn
{
    float4 pos : SV_Position;
    float4 color : COLOR0;     // .w object fade
    float2 uv : TEXCOORD0;
    float3 unused3 : TEXCOORD3;
    float3 toEye : TEXCOORD4;  // view space, surface -> eye
    float3 tangent : TEXCOORD5;
    float3 binormal : TEXCOORD6;   // the strand direction
    float3 normal : TEXCOORD7;
};

struct PSOut
{
    float4 rt0 : SV_Target0;
    float4 rt1 : SV_Target1;
    float4 rt2 : SV_Target2;
};

// pow as Fox's compiler wrote it (log2 / exp2), so pow(0, p) = 0 as in the original
float FoxPow(float x, float p)
{
    return exp2(log2(x) * p);
}

// Textbook Kajiya-Kay on strand S, with the usual fade on the far side of the strand
float StrandHighlight(float3 S, float3 H, float n)
{
    float sh = dot(S, H);
    return smoothstep(-1.0, 0.0, sh) * FoxPow(sqrt(saturate(1.0 - sh * sh)), n);
}

PSOut main(PSIn i)
{
    PSOut o;
#ifdef MGSVCS_HAIR_HIDE
    discard;   // offline strand lab only: the frame without Fox's hair cards (tests/hair_strands.py background)
#endif
    float matIndex = m_materials[0].x;
    float3 N = normalize(i.normal);
    float3 srm = g_tex_srm_hair.Sample(g_sampler_srm_hair, i.uv).xyz;
    float aniso = g_MaterialTexture.SampleLevel(g_samplerPoint_Wrap, float2(matIndex, 0.75), 0.0).w;
    float n = m_materials[2].x * exp2(7.0 - 6.0 * aniso);
    float shift = g_tex_shift.Sample(g_sampler_shift, i.uv * m_materials[5].xy).x * 2.0 - 1.0;
    float3 V = normalize(i.toEye);
#ifdef MGSVCS_HAIR_FAKE_L
    float3 L = normalize(MGSVCS_HAIR_FAKE_L);   // offline light lab only: a chosen direction toward the light, view space
#else
    float3 L = -normalize(m_dominantLightDir.xyz);
#endif

    // ---- Fox: L and V in the frame (tangent + shift * binormal, binormal, normal), H.y = along the strand
    float3 X = normalize(i.tangent + shift * i.binormal * m_materials[2].y);
    float3 Vl = normalize(float3(dot(V, X), dot(V, i.binormal), dot(V, i.normal)));
    float3 Ll = normalize(float3(dot(L, X), dot(L, i.binormal), dot(L, i.normal)));
    float3 Hs = Ll + Vl;
    float h2 = dot(Hs, Hs);
    float hy = Hs.y * rsqrt(h2);
    float kk = FoxPow(sqrt(1.0 - hy * hy), n);
    float facing = saturate(sqrt(h2) * 10.0);   // off when looking straight into the light (L = -V)
    facing *= facing;
    facing *= facing;
    float gate = srm.x * facing * m_dominantLightDir.w;
    float highlight = gate * kk;

    float4 diffuse = g_tex_diffuse.Sample(g_sampler_diffuse, i.uv);
    float translucent = g_tex_translucent.Sample(g_sampler_translucent, i.uv).y;

    if (g_hairL0.x > 0.5)
    {
        // ---- ours: two shifted strand highlights in view space
        float3 S = normalize(i.binormal);
        float3 H = normalize(L + V);
        float3 S1 = normalize(S + (shift * m_materials[2].y + g_hairL0.y) * N);
        float3 S2 = normalize(S + (shift * m_materials[2].y + g_hairL0.z) * N);
        float primary = StrandHighlight(S1, H, n);
        float bright = dot(diffuse.rgb, float3(0.299, 0.587, 0.114));
        float sparkle = 0.5 + 0.5 * abs(shift);
        float secondary = g_hairL0.w * StrandHighlight(S2, H, max(n * g_hairL1.x, 1.0)) * sparkle * saturate(bright * 2.0);
        highlight = saturate(gate * (g_hairL1.w * primary + secondary));
    }
    if (g_hairL1.y > 0.0)
    {
        // ---- backlight glow (its own switch): more translucency when the eye looks toward the light
        float back = saturate(-dot(V, L));
        float glow = g_hairL1.y * FoxPow(back, max(g_hairL1.z, 1.0)) * m_dominantLightDir.w;
        translucent = max(translucent, saturate(glow));
    }

    // ---- Fox: a little of the sheen colour blended into the albedo at grazing angles, then the cut-out
    float sheen = highlight * m_materials[4].w * FoxPow(saturate(1.0 - dot(N, V)), m_materials[3].x);
    float3 albedo = lerp(diffuse.rgb, m_materials[4].xyz, sheen);

    float4 mesh = g_tex_mesh.Sample(g_samplerPoint_Wrap, (i.pos.xy - 0.5) * 0.125);
    if (diffuse.a - m_param.w * mesh.w < 0.0 || i.color.w - mesh.x < 0.0)
    {
        discard;
    }

    o.rt0 = float4(albedo, 1.0);
    o.rt1 = float4(N.xy * 0.5 + 0.5, sqrt(N.z * 0.5 + 0.5), srm.z);
    o.rt2 = float4(srm.y, highlight, matIndex, translucent);
    return o;
}
