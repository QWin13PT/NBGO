// Film print timing meter (ADR-0047 decision 4). One group, once per frame, after Fox's grade draw.
// Reads the grade's input image on a 64 x 48 grid, undoes the game's tone curve like the film path of the grade copy
// (47d41359f6b415ce-ps_replace.hlsl film_print), takes the log-average scene brightness, looks up the print timing that
// shows such a frame as bright as the game's curve would (table row 1, baked by mgsvcs_film_model.h film_build_tables)
// and eases toward it. g_state: x = timing in stops (used by the grade), y = 1 once valid, z = log2 average, w = target.

Texture2D<float4> g_image : register(t0);
Texture2D<float> g_tables : register(t1);   // 1024 x 2: row 0 inverse curve, row 1 timing
RWTexture2D<float4> g_state : register(u0);

cbuffer MeterParams : register(b0)
{
    float4 g_m0;   // x timing strength (0..1), y ease per frame (0..1), z table size, w LUT min stops
    float4 g_m1;   // x LUT range in stops, y image width, z image height, w 1 = reset (jump to the target)
    float4 g_m2;   // x 1 = the input already holds scene light (a float image: the lighting add-on's HDR form, ADR-0073);
                   // read as it is, not through the game's curve undone (which took every highlight as a clipped one)
};

static const float3 kLuma = float3(0.2126, 0.7152, 0.0722);

float table(int row, float u)
{
    float n = g_m0.z;
    float x = saturate(u) * (n - 1.0);
    int i0 = (int)floor(x);
    int i1 = min(i0 + 1, (int)n - 1);
    return lerp(g_tables.Load(int3(i0, row, 0)), g_tables.Load(int3(i1, row, 0)), x - (float)i0);
}

float3 srgb_decode(float3 v)
{
    v = saturate(v);
    return v <= 0.04045 ? v / 12.92 : pow((v + 0.055) / 1.055, 2.4);
}

groupshared float s_sum[256];

[numthreads(16, 16, 1)]
void main(uint3 gt : SV_GroupThreadID, uint gi : SV_GroupIndex)
{
    float acc = 0.0;
    [unroll]
    for (int j = 0; j < 3; ++j)
    {
        [unroll]
        for (int i = 0; i < 4; ++i)
        {
            float2 uv = (float2(gt.x * 4 + i, gt.y * 3 + j) + 0.5) / float2(64.0, 48.0);
            int2 px = min(int2(uv * g_m1.yz), int2(g_m1.yz) - 1);
            float3 v = g_image.Load(int3(px, 0)).rgb;
            float y;
            if (g_m2.x > 0.5)
            {
                float3 e = max(v, 0.0);
                y = dot(e <= 0.04045 ? e / 12.92 : pow((e + 0.055) / 1.055, 2.4), kLuma);
            }
            else
            {
                float3 lin = srgb_decode(v);
                float m = max(max(lin.r, lin.g), lin.b);
                y = dot(lin, kLuma) * exp2(table(0, m)) / max(m, 1e-6);
            }
            acc += clamp(log2(max(y, 1e-5)), -16.0, 6.0);
        }
    }
    s_sum[gi] = acc;
    GroupMemoryBarrierWithGroupSync();
    [unroll]
    for (uint s = 128; s > 0; s >>= 1)
    {
        if (gi < s)
        {
            s_sum[gi] += s_sum[gi + s];
        }
        GroupMemoryBarrierWithGroupSync();
    }
    if (gi == 0)
    {
        float avg = s_sum[0] / (256.0 * 12.0);                 // log2 of the frame's typical scene light
        float stops = avg - log2(0.18);
        float target = table(1, (stops - g_m0.w) / g_m1.x) * g_m0.x;
        float4 prev = g_state[uint2(0, 0)];
        float t = (prev.y > 0.5 && g_m1.w < 0.5) ? lerp(prev.x, target, g_m0.y) : target;
        g_state[uint2(0, 0)] = float4(t, 1.0, avg, target);
    }
}
