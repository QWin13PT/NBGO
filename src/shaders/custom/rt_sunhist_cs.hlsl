// Steady far sun shadows (RT stage R2a, 2026-10-21; human: far terrain shadows "flicker" as the camera moves or zooms, then "build
// the few-frame smoothing for far shadows as a NOW TESTING switch"). The ray pass starts every frame fresh at half resolution
// with 4 sun rays per point; seen from afar one ray pixel covers metres of ground, so while the view moves the points slide over
// the land and a shadow edge flips between shade and sun, and the game's terrain detail changes under them. This pass keeps a
// history of the sun visibility per traced point: each point is found in the previous pass (that pass's camera from its
// positions' extra row, as sun_light_ps.hlsl RaySunVis and rt_resolve_cs.hlsl reproject), checked to be the same surface point
// (the resolve's tolerance), and blended in by g_alpha; no match (newly seen, moved, not traced before) or the sun moved more
// than g_sunCos allows starts afresh, so still land never smears. Runs after the denoiser, in the same D3D12 submission, and
// writes the smoothed value back into the result (y high half), so everything after it (sun pass, test view) reads it.
// Compiled with dxc (cs_6_5) by tools/build_plugin.bat into mgsvcs_shaders/rt_sunhist_cs.cso. Root signature
// (mgsvcs_rt_sunhist.h): t0 positions, t1 the previous pass's positions, t2 its history, u0 result (in place), u1 history, b0.

StructuredBuffer<float4> g_pos : register(t0);       // this pass: world - E (w = distance; 0 = sky) + the extra row
StructuredBuffer<float4> g_posPrev : register(t1);   // the previous pass's, + its extra row (1..3 camera rows, 4 projection,
                                                     // 5 centre offset + full-res size, 6 camera - E; 0 sun direction)
StructuredBuffer<float> g_histPrev : register(t2);   // the previous pass's smoothed sun visibility (-1 = none)
RWStructuredBuffer<uint4> g_out : register(u0);      // the ray result (rt_vis_cs.hlsl format), sun half replaced
RWStructuredBuffer<float> g_hist : register(u1);     // this pass's smoothed sun visibility (-1 = none)

cbuffer Params : register(b0)
{
    uint g_pitch;
    uint g_w;
    uint g_h;
    uint g_flags;    // bit 0: the previous pass's buffers are valid
    float g_alpha;   // share of this pass in the blend (1 = no history)
    float3 g_dE;     // this pass's origin E minus the previous pass's (world - E_prev = position + g_dE)
    float g_sunCos;  // the history counts while the sun moved less than this (cosine of the angle)
    uint3 g_pad;
};

float2 Unpack2(uint v)
{
    return float2(f16tof32(v & 0xffffu), f16tof32(v >> 16));
}

uint Pack2(float a, float b)
{
    return f32tof16(a) | (f32tof16(b) << 16);
}

[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
    if (id.x >= g_w || id.y >= g_h)
    {
        return;
    }
    uint i = id.y * g_pitch + id.x;
    uint4 c = g_out[i];
    float2 vs = Unpack2(c.y);
    float4 P = g_pos[i];
    if (P.w <= 0.0 || !(vs.y >= 0.0))
    {
        g_hist[i] = -1.0;   // sky, or not traced (nearer than the rays' start, facing away): nothing to keep
        return;
    }
    float v = vs.y;
    if ((g_flags & 1u) != 0u)
    {
        uint er = g_h * g_pitch;
        float4 sunNow = g_pos[er];
        float4 sunPrev = g_posPrev[er];
        bool sunOk = sunNow.w > 0.5 && sunPrev.w > 0.5 &&
            dot(normalize(sunNow.xyz), normalize(sunPrev.xyz)) >= g_sunCos;
        float4 r8 = g_posPrev[er + 1];
        float4 r9 = g_posPrev[er + 2];
        float4 r10 = g_posPrev[er + 3];
        float4 pj = g_posPrev[er + 4];
        float4 c28 = g_posPrev[er + 5];
        float4 ce = g_posPrev[er + 6];
        if (sunOk && ce.w > 0.5 && c28.z > 0.0)
        {
            float3 pPrev = P.xyz + g_dE;
            float3 dd = pPrev - ce.xyz;
            float3 vv = dd.x * r8.xyz + dd.y * r9.xyz + dd.z * r10.xyz;   // world -> that pass's view (orthonormal rows)
            if (vv.z > 0.01)
            {
                float2 cl = vv.xy / (pj.xy * vv.z) + c28.xy;
                float2 pf = float2((cl.x * 0.5 + 0.5) * c28.z, (0.5 - cl.y * 0.5) * c28.w);
                float2 hq = (pf - 1.0) * 0.5 + 0.5;
                if (all(abs(hq) < 1e6))
                {
                    int2 q0 = int2(floor(hq));
                    float best = 0.03 + 0.01 * P.w;   // the resolve's tolerance
                    float h = -1.0;
                    [unroll]
                    for (int oy = -1; oy <= 1; ++oy)
                    {
                        [unroll]
                        for (int ox = -1; ox <= 1; ++ox)
                        {
                            int2 q = q0 + int2(ox, oy);
                            if (any(q < 0) || q.x >= (int)g_w || q.y >= (int)g_h)
                            {
                                continue;
                            }
                            uint j = (uint)q.y * g_pitch + (uint)q.x;
                            float4 Pq = g_posPrev[j];
                            float e = Pq.w > 0.0 ? length(Pq.xyz - pPrev) : 1e9;
                            if (e < best)
                            {
                                float hj = g_histPrev[j];
                                if (hj >= 0.0)
                                {
                                    best = e;
                                    h = hj;
                                }
                            }
                        }
                    }
                    if (h >= 0.0)
                    {
                        v = lerp(h, vs.y, g_alpha);
                    }
                }
            }
        }
    }
    g_hist[i] = v;
    c.y = Pack2(vs.x, v);
    g_out[i] = c;
}
