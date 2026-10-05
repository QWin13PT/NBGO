// Interaction field (ADR-0031 W6): a 64 m x 64 m world-space height field around the camera
// (256^2 cells of 0.25 m), toroidally addressed (cell = world position mod 256) so it follows the
// camera without copying. Our water pixel shaders mark cells where geometry breaks the surface
// (rocks, banks, struts, Snake's legs) into u2 (atomic max, 0..255). Each frame this pass:
//   - resets cells that wrapped in since last frame (camera moved),
//   - treats obstacle growth as displaced water (a moving body pushes a wave out: wakes/ripples),
//   - runs a damped wave equation (obstacles act as walls, so waves reflect off rocks/struts),
//   - accumulates foam around obstacles and on steep ripples, which decays over time,
//   - writes the shading texture (height, slope x/z, foam) and clears the marks.
// Inputs: b2 = Fox cPSScene (eye position), b13 settings, t0 previous state, u0 new state,
//         u1 shading output, u2 marks (R32_UINT), u3 centre (RWBuffer<int>, 2 cells: previous centre).

#define FN 256

cbuffer cPSScene : register(b2)
{
    float4 g_scene[30];   // [20] eye position
};

cbuffer cMgsvcsField : register(b13)
{
    float4 g_f0;   // x cell size (m), y wave speed^2 (cells), z damping, w dt
    float4 g_f1;   // x obstacle push, y foam from obstacles, z foam decay (s), w ripple slope scale
};

Texture2D<float4> g_prev : register(t0);
RWTexture2D<float4> g_state : register(u0);   // x h, y h previous, z foam, w obstacle
RWTexture2D<float4> g_out : register(u1);     // x h, y dh/dx, z dh/dz, w foam
RWTexture2D<uint> g_marks : register(u2);
RWBuffer<int> g_centre : register(u3);

int2 CentreCell()
{
    return int2(floor(g_scene[20].xz / g_f0.x));
}

// World cell represented by texel t for a window centred on cell c.
int2 WorldCell(int2 t, int2 c)
{
    int2 lo = c - FN / 2;
    int2 m = lo & (FN - 1);   // two's complement: positive modulo
    int2 d = (t - m) & (FN - 1);
    return lo + d;
}

float4 Prev(int2 t)
{
    return g_prev[uint2(t & (FN - 1))];
}

[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
    int2 t = int2(id.xy);
    int2 cNow = CentreCell();
    int2 cPrev = int2(g_centre[0], g_centre[1]);
    bool wrapped = any(WorldCell(t, cNow) != WorldCell(t, cPrev)) || (cPrev.x == int(0x7fffffff));

    float4 s = wrapped ? 0.0 : Prev(t);
    float obs = g_marks[id.xy] / 255.0;
    float h = s.x;
    float hp = s.y;
    float lap = 0.0;
    if (!wrapped)
    {
        lap = Prev(t + int2(1, 0)).x + Prev(t - int2(1, 0)).x + Prev(t + int2(0, 1)).x + Prev(t - int2(0, 1)).x - 4.0 * h;
    }
    float push = max(obs - s.w, 0.0) * g_f1.x;          // body entering a cell displaces water up
    float hn = (2.0 * h - hp + g_f0.y * lap) * g_f0.z + push;
    hn *= (1.0 - obs * 0.85);                            // obstacles are (soft) walls
    hn = clamp(hn, -0.6, 0.6);

    float decay = exp(-g_f0.w / max(g_f1.z, 0.05));
    float foam = s.z * decay + obs * g_f1.y * g_f0.w * 6.0 + saturate(abs(hn) * 2.0 - 0.05) * g_f0.w * 3.0;
    foam = saturate(foam);
    float obsKeep = max(obs, s.w * 0.7);                 // remember for the push term (no strobing)

    g_state[id.xy] = float4(hn, h, foam, obsKeep);

    float hx = wrapped ? 0.0 : (Prev(t + int2(1, 0)).x - Prev(t - int2(1, 0)).x) * 0.5;
    float hz = wrapped ? 0.0 : (Prev(t + int2(0, 1)).x - Prev(t - int2(0, 1)).x) * 0.5;
    float2 slope = float2(hx, hz) / g_f0.x * g_f1.w;
    g_out[id.xy] = float4(hn, slope, foam);
    g_marks[id.xy] = 0;
}

// MGSVCS_FIELD_CENTRE: one thread, run after the main pass, stores this frame's centre.
[numthreads(1, 1, 1)]
void centre_main(uint3 id : SV_DispatchThreadID)
{
    int2 c = CentreCell();
    g_centre[0] = c.x;
    g_centre[1] = c.y;
}
