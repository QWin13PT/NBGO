// 256-point inverse FFT, one row (or column) per thread group, both packed spectra, all cascades
// (ADR-0031 W2). Radix-2 decimation in time in groupshared memory: bit-reversed load, 8 butterfly
// stages, ping-pong buffers. MGSVCS_FFT_VERTICAL = 1 transforms columns.
// Dispatch(1, 256, 3): group y = row/column index, group z = cascade.

#define N 256
#define LOG2N 8

#ifndef MGSVCS_FFT_VERTICAL
#define MGSVCS_FFT_VERTICAL 0
#endif

// Ping-pong: read t0/t1, write u0/u1 (no typed UAV loads of RGBA32F, which D3D11.0 does not guarantee).
Texture2DArray<float4> g_inA : register(t0);
Texture2DArray<float4> g_inB : register(t1);
RWTexture2DArray<float4> g_a : register(u0);
RWTexture2DArray<float4> g_b : register(u1);

groupshared float4 s_a[2][N];
groupshared float4 s_b[2][N];

static const float PI = 3.14159265;

float2 CMul(float2 a, float2 b) { return float2(a.x * b.x - a.y * b.y, a.x * b.y + a.y * b.x); }

float4 Butterfly(float4 even, float4 odd, float2 w, bool upper)
{
    float2 o0 = CMul(odd.xy, w);
    float2 o1 = CMul(odd.zw, w);
    return upper ? float4(even.xy - o0, even.zw - o1) : float4(even.xy + o0, even.zw + o1);
}

[numthreads(N, 1, 1)]
void main(uint3 gid : SV_GroupID, uint3 tid : SV_GroupThreadID)
{
    uint t = tid.x;
    uint row = gid.y;
    uint c = gid.z;
    uint src = reversebits(t) >> (32 - LOG2N);
#if MGSVCS_FFT_VERTICAL
    uint3 load = uint3(row, src, c);
    uint3 store = uint3(row, t, c);
#else
    uint3 load = uint3(src, row, c);
    uint3 store = uint3(t, row, c);
#endif
    s_a[0][t] = g_inA[load];
    s_b[0][t] = g_inB[load];
    GroupMemoryBarrierWithGroupSync();

    uint ping = 0;
    [unroll]
    for (uint stage = 0; stage < LOG2N; ++stage)
    {
        uint size = 2u << stage;
        uint hsz = size >> 1;
        uint pos = t & (size - 1);
        uint base = t - pos;
        uint j = pos & (hsz - 1);
        float ang = 2.0 * PI * float(j) / float(size);   // inverse transform: +i
        float2 w = float2(cos(ang), sin(ang));
        bool upper = pos >= hsz;
        float4 ea = s_a[ping][base + j];
        float4 oa = s_a[ping][base + j + hsz];
        float4 eb = s_b[ping][base + j];
        float4 ob = s_b[ping][base + j + hsz];
        s_a[ping ^ 1][t] = Butterfly(ea, oa, w, upper);
        s_b[ping ^ 1][t] = Butterfly(eb, ob, w, upper);
        ping ^= 1;
        GroupMemoryBarrierWithGroupSync();
    }
    g_a[store] = s_a[ping][t];
    g_b[store] = s_b[ping][t];
}
