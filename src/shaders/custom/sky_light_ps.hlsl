// ORIGINAL_HASH: 0e9ee951836c5a19 (Fox: SSLighting2_SH_SkyLight_Encode_ps)
// GAME_BUILD: 1.0.15.4
// Our copy of Fox's sky-light pass (ADR-0039 ambient takeover), written from the disassembly (analysis/raw/
// asm_phase2a_field_exhigh_9201.txt). Fox's ambient for a pixel, before the bilateral upsample into the light buffers:
//     ambient = (1 - shMask) x ( w x sky(N) + (1 - w) x probes )
// sky(N)  = g_sphericalMaps: a sky irradiance map indexed by the (view-space) normal, rebuilt by Fox for the time of day and weather;
//           equal-area mapping r = sqrt(0.5 + 0.5 n.z), direction -normalize(n.xy), scaled 0.40625 into the atlas rect m_localParam[0].zw
// probes  = inDiffuseAccBuf rgb (the baked probe volumes summed by SSLighting2_SH_MultiBlend), w = its alpha (1 = fully outdoors)
// With g_skyP.x = 0 this is Fox's pass. With takeover t = g_skyP.x > 0 the baked probe part blends toward the sky term:
//     ambient = (1 - shMask) x ( w x sky + (1 - w) x lerp(probes, sky, t) )
// so outdoors nothing changes and indoors Fox's baked bounce is handed to the traced voxel bounce, while the voxel AO (applied after
// the upsample) decides how much of the sky really reaches each place.
//
// Bindings (same as Fox's): t0 normal, t1 shMask, t3 sphericalMaps, t4 inDiffuseAccBuf; s8 point wrap, s10 linear wrap; b5 cPSObject.
// Ours: b12 (x takeover 0..1).

cbuffer cPSObject : register(b5)
{
    float4 g_obj[13];   // [9] m_localParam[0] (zw = sky map rect scale), [10] m_localParam[1] (xy = normal uv offset)
};
cbuffer cMgsvcsSky : register(b12)
{
    float4 g_skyP;      // x takeover (0 = Fox), y 1 = path-traced ambient: the voxel gather (voxel_gi_cs.hlsl) is the whole ambient
};

SamplerState g_samplerPoint_Wrap : register(s8);
SamplerState g_samplerLinear_Wrap : register(s10);
Texture2D g_NormalTexture : register(t0);
Texture2D g_shMaskTex : register(t1);
Texture2D g_sphericalMaps : register(t3);
Texture2D inDiffuseAccBuf : register(t4);

// input order matches Fox's signature (TEXCOORD0, TEXCOORD1, SV_Position) so its VS links unchanged
float4 main(float4 t0 : TEXCOORD0, float4 t1 : TEXCOORD1, float4 pos : SV_Position) : SV_Target
{
    float2 uv = t1.xy / t1.w;
    float2 uvN = uv + g_obj[10].xy;
    float3 enc = g_NormalTexture.Sample(g_samplerPoint_Wrap, uvN).xyz;
    float2 nxy = enc.xy * 2.0 - 1.0;
    float nz = enc.z * enc.z * 2.0 - 1.0;
    float k = 1.0 - nz * nz;
    float2 n2 = (nxy * k) * rsqrt(dot(nxy, nxy) * k + 0.0);
    float r = 0.5 * nz + 0.5;
    r = r == 0.0 ? 0.0 : sqrt(r);
    float l = sqrt(dot(n2, n2));
    float2 d = l == 0.0 ? float2(1.0, 0.0) : n2 / l;
    float2 mapUv = ((-d) * r * 0.40625 + 0.5) * g_obj[9].zw;
    float3 sky = g_sphericalMaps.Sample(g_samplerLinear_Wrap, mapUv).xyz;
    float4 acc = inDiffuseAccBuf.Sample(g_samplerLinear_Wrap, uv);
    float mask = 1.0 - g_shMaskTex.Sample(g_samplerLinear_Wrap, uv).x;
    float w = saturate(acc.w);
    float3 probes = lerp(acc.xyz, sky, saturate(g_skyP.x));
    float3 res = sky + (1.0 - w) * (probes - sky);
    res *= saturate(1.0 - g_skyP.y);
    return float4(mask * res, 1.0);
}
