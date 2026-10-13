// Hardware ray tracing (ADR-0042): edge-aware a-trous denoiser for the ray pass's results, in the same D3D12 submission, PER FRAME
// (no history, no smear). One pass = a 5x5 B3-spline kernel spread by g_step (1, 2, 4 half-res pixels over three passes); a
// neighbour counts only when it lies on the same surface: close to the centre's tangent plane (scaled with distance) and facing
// the same way (geometric normals). Sky light and bounce are filtered in every pass; sun and lamp shadows only in the passes
// with g_flags bit 1 (the short ones), so their edges stay sharp. Lamp visibility is averaged per lamp-memory slot: a neighbour
// contributes to the centre's lamp k only if it traced the same lamp.
// Compiled with dxc (cs_6_5) by tools/build_plugin.bat into mgsvcs_shaders/rt_denoise_cs.cso. Root signature (mgsvcs_rt.h):
// t0 positions, t1 normals, t2 result in (uint4), t3 lamp result in (uint2), u0 result out, u1 lamp result out, b0 constants.

StructuredBuffer<float4> g_pos : register(t0);
StructuredBuffer<float4> g_nrm : register(t1);
StructuredBuffer<uint4> g_in : register(t2);
StructuredBuffer<uint4> g_inL : register(t3);
RWStructuredBuffer<uint4> g_out : register(u0);
RWStructuredBuffer<uint4> g_outL : register(u1);

cbuffer Params : register(b0)
{
    uint g_pitch;
    uint g_w;
    uint g_h;
    uint g_step;
    uint g_flags;   // bit 0: sky + bounce, bit 1: sun + lamps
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

float3 OctDecode(float2 e)
{
    float3 n = float3(e, 1.0 - abs(e.x) - abs(e.y));
    if (n.z < 0.0)
    {
        n.xy = (1.0 - abs(n.yx)) * float2(n.x >= 0.0 ? 1.0 : -1.0, n.y >= 0.0 ? 1.0 : -1.0);
    }
    return normalize(n);
}

float2 OctEncode(float3 n)
{
    n /= abs(n.x) + abs(n.y) + abs(n.z);
    float2 e = n.xy;
    if (n.z < 0.0)
    {
        e = (1.0 - abs(n.yx)) * float2(n.x >= 0.0 ? 1.0 : -1.0, n.y >= 0.0 ? 1.0 : -1.0);
    }
    return e;
}

[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
    if (id.x >= g_w || id.y >= g_h)
    {
        return;
    }
    uint i = id.y * g_pitch + id.x;
    uint4 c = g_in[i];
    uint4 cl = g_inL[i];
    float4 P = g_pos[i];
    float2 vsC = Unpack2(c.y);
    if (P.w <= 0.0 || vsC.x < 0.0)
    {
        g_out[i] = c;
        g_outL[i] = cl;
        return;
    }
    float3 gn = OctDecode(g_nrm[i].zw);
    float planeTol = 0.02 + 0.004 * P.w * g_step;
    const float k[5] = { 1.0 / 16.0, 1.0 / 4.0, 3.0 / 8.0, 1.0 / 4.0, 1.0 / 16.0 };
    bool doSky = (g_flags & 1u) != 0;
    bool doShadow = (g_flags & 2u) != 0;

    float wSky = 0.0;
    float vis = 0.0;
    float3 bent = 0.0;
    float3 H = 0.0;
    float unseen = 0.0;
    float wSun = 0.0;
    float sun = 0.0;
    float wl[4] = { 0.0, 0.0, 0.0, 0.0 };
    float lv[4] = { 0.0, 0.0, 0.0, 0.0 };
    [unroll]
    for (int dy = -2; dy <= 2; ++dy)
    {
        [unroll]
        for (int dx = -2; dx <= 2; ++dx)
        {
            int2 q = int2(id.xy) + int2(dx, dy) * (int)g_step;
            if (any(q < 0) || q.x >= (int)g_w || q.y >= (int)g_h)
            {
                continue;
            }
            uint j = q.y * g_pitch + q.x;
            float4 Pq = g_pos[j];
            if (Pq.w <= 0.0)
            {
                continue;
            }
            float3 gnq = OctDecode(g_nrm[j].zw);
            float wGeo = exp(-abs(dot(Pq.xyz - P.xyz, gn)) / planeTol) * pow(saturate(dot(gnq, gn)), 8.0);
            float w = k[dx + 2] * k[dy + 2] * wGeo;
            if (w < 1e-5)
            {
                continue;
            }
            uint4 o = g_in[j];
            float2 vs = Unpack2(o.y);
            if (vs.x < 0.0)
            {
                continue;
            }
            if (doSky)
            {
                float2 hrg = Unpack2(o.z);
                float2 hbu = Unpack2(o.w);
                wSky += w;
                vis += w * vs.x;
                bent += w * OctDecode(Unpack2(o.x)) * max(vs.x, 0.05);
                H += w * float3(hrg, hbu.x);
                unseen += w * hbu.y;
            }
            if (doShadow)
            {
                if (vs.y >= 0.0)
                {
                    wSun += w;
                    sun += w * vs.y;
                }
                uint4 e = g_inL[j];
                [unroll]
                for (int a = 0; a < 4; ++a)
                {
                    uint idA = (cl.x >> (8 * a)) & 255u;
                    if (idA == 255u)
                    {
                        continue;
                    }
                    [unroll]
                    for (int b = 0; b < 4; ++b)
                    {
                        uint idB = (e.x >> (8 * b)) & 255u;
                        uint v8 = (e.y >> (8 * b)) & 255u;
                        if (idB == idA && v8 != 255u)
                        {
                            wl[a] += w;
                            lv[a] += w * (v8 / 254.0);
                        }
                    }
                }
            }
        }
    }
    uint4 r = c;
    uint4 rl = cl;
    if (doSky && wSky > 0.0)
    {
        float bl = length(bent);
        float2 oct = bl > 1e-4 ? OctEncode(bent / bl) : Unpack2(c.x);
        float3 Hm = H / wSky;
        r.x = Pack2(oct.x, oct.y);
        r.z = Pack2(Hm.r, Hm.g);
        r.w = Pack2(Hm.b, unseen / wSky);
        vsC.x = vis / wSky;
    }
    if (doShadow && wSun > 0.0 && vsC.y >= 0.0)
    {
        vsC.y = sun / wSun;
    }
    r.y = Pack2(vsC.x, vsC.y);
    if (doShadow)
    {
        uint lvOut = 0;
        [unroll]
        for (int a = 0; a < 4; ++a)
        {
            uint v8 = (cl.y >> (8 * a)) & 255u;
            if (v8 != 255u && wl[a] > 0.0)
            {
                v8 = (uint)round(saturate(lv[a] / wl[a]) * 254.0);
            }
            lvOut |= v8 << (8 * a);
        }
        rl.y = lvOut;
    }
    g_out[i] = r;
    g_outL[i] = rl;
}
