// 512-point FFT of one complex field (float2), one row (or column) per thread group, for the fine ripples' Airy wave step
// (river_ripple_cs.hlsl, after Jeschke & Wojtan 2023 / Tessendorf's eWave). Radix-2 decimation in time in groupshared memory:
// bit-reversed load, 9 butterfly stages, ping-pong. Unnormalised both ways (the ripple finalize pass divides by 512^2).
// MGSVCS_FFT_VERTICAL = 1 transforms columns, MGSVCS_FFT_INVERSE = 1 uses e^(+i...).
// Dispatch(1, 512, 1): group y = row / column index. t0 in, u0 out.

#define N 512
#define LOG2N 9

#ifndef MGSVCS_FFT_VERTICAL
#define MGSVCS_FFT_VERTICAL 0
#endif
#ifndef MGSVCS_FFT_INVERSE
#define MGSVCS_FFT_INVERSE 0
#endif

Texture2D<float2> g_in : register(t0);
RWTexture2D<float2> g_out : register(u0);

groupshared float2 s_v[2][N];

static const float PI = 3.14159265;

float2 CMul(float2 a, float2 b)
{
    return float2(a.x * b.x - a.y * b.y, a.x * b.y + a.y * b.x);
}

[numthreads(N, 1, 1)]
void main(uint3 gid : SV_GroupID, uint3 tid : SV_GroupThreadID)
{
    uint t = tid.x;
    uint row = gid.y;
    uint src = reversebits(t) >> (32 - LOG2N);
#if MGSVCS_FFT_VERTICAL
    uint2 load = uint2(row, src);
    uint2 store = uint2(row, t);
#else
    uint2 load = uint2(src, row);
    uint2 store = uint2(t, row);
#endif
    s_v[0][t] = g_in[load];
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
#if MGSVCS_FFT_INVERSE
        float ang = 2.0 * PI * float(j) / float(size);
#else
        float ang = -2.0 * PI * float(j) / float(size);
#endif
        float2 w = float2(cos(ang), sin(ang));
        float2 even = s_v[ping][base + j];
        float2 odd = CMul(s_v[ping][base + j + hsz], w);
        s_v[1 - ping][t] = pos >= hsz ? even - odd : even + odd;
        ping = 1 - ping;
        GroupMemoryBarrierWithGroupSync();
    }
    g_out[store] = s_v[ping][t];
}
