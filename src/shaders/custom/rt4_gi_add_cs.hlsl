// Ray-traced lighting v4, L4 GI (ADR-0069; mgsvcs_rt4.h): the diffuse light the game's lighting combine reads, with the
// ray-traced light in place of the game's baked probe light. Port of Phantom FX's shaders::AddLight (src/
// indirect_light_shaders.hpp, MIT, github.com/teemupynnonen/mgsv-phantom-fx @ e4af1ef).
// t0 = the game's diffuse light (probe + sky + sun + lamps, as the combine reads it), t1 = the traced light (the game's
// diffuse light units), t2 = the game's probe light alone (drawn aside at the upscale). Out: diffuse - probe + traced.

cbuffer cMgsvcsRt4Gi : register(b0)
{
    uint2 g_size;       // the render size
    float g_strength;   // multiplies the traced light (1 = as traced)
    float g_keepGame;   // 1 = the game's light minus its probes is kept; 0 = the traced light alone (diagnosis)
};

Texture2D<float4> g_diffuse : register(t0);
Texture2D<float4> g_light : register(t1);
Texture2D<float4> g_probe : register(t2);
RWTexture2D<float4> g_out : register(u0);

[numthreads(8, 8, 1)]
void main(uint2 pixel : SV_DispatchThreadID)
{
    if (any(pixel >= g_size))
    {
        return;
    }
    const float4 diffuse = g_diffuse[pixel];
    const float3 direct = max(diffuse.rgb - g_probe[pixel].rgb, 0.0);
    const float3 traced = g_light[pixel].rgb;
    const float3 lit = direct * g_keepGame + max(traced, 0.0) * g_strength;
    g_out[pixel] = float4(all(lit == lit) ? lit : direct, diffuse.a);   // never NaN into the combine
}
