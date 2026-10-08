// River v3: Fox's scroll rate per river material, filtered (ADR-0037). One thread per material slot, once per river frame,
// before the flow-map pass of that frame.
//
// Why: Fox advances the offsets of its river normal maps (cPSMaterial[0]) in game ticks, not per rendered frame, so the change
// seen between two rendered frames is 0, 1 or 2 ticks' worth. Dividing it by the frame time gave a velocity that jumped between
// zero and twice the real value (in-game log 2026-10-08), and everything carried by that flow (the caustic ripples) jittered.
// Here every observation of a slot is turned into a velocity with its own timestamps and folded into an exponential average
// (time constant r6.x), which converges to the true rate and keeps its value while a material is not drawn.
//
// Slot layout in g_scroll (SCROLL_SLOT uints per slot), written by water_river_flow_ps (PS) and this shader (CS):
//   [0..5]   parity 0 (frame & 1): offsets (layer 0 xy, layer 1 xy), frame + 1, observation time (float bits)  - PS
//   [6..11]  parity 1: same
//   [12..15] filtered velocity of the pattern in mesh-uv units per second: layer 0 xy, layer 1 xy                - CS
//   [16..17] uv scales of the two normal layers (cPSMaterial[6].xy)                                              - PS
//   [18]     number of observations folded in                                                                    - CS
//   [19]     pixel hits of the flow pass (log only)                                                              - PS
//   [20..24] last consumed observation: offsets (4), time                                                        - CS
//   [25]     frame stamp of that observation                                                                     - CS
//   [26..27] last raw velocity of layer 0 (log only: shows the tick noise)                                       - CS
#include "river_constants.hlsli"

RWBuffer<uint> g_scroll : register(u0);
#define SCROLL_SLOT 28

float F(uint i) { return asfloat(g_scroll[i]); }
void S(uint i, float v) { g_scroll[i] = asuint(v); }

[numthreads(64, 1, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
    uint slot = id.x;
    if (slot >= 64u)
    {
        return;
    }
    uint b = slot * SCROLL_SLOT;
    uint frame = (uint)r5.x;
    // the flow pass of the previous river frame (frame - 1) wrote its observation with stamp = frame
    uint prv = b + ((frame + 1u) & 1u) * 6u;
    uint stamp = g_scroll[prv + 4u];
    if (stamp != frame || g_scroll[b + 25u] == stamp)
    {
        return;   // not drawn last frame, or already folded in
    }
    float4 off = float4(F(prv), F(prv + 1u), F(prv + 2u), F(prv + 3u));
    float tobs = F(prv + 5u);
    uint count = g_scroll[b + 18u];
    float dt = tobs - F(b + 24u);
    dt = dt < 0.0 ? dt + 4096.0 : dt;   // r4.w wraps at 4096 s
    float s0 = max(F(b + 16u), 1e-3);
    float s1 = max(F(b + 17u), 1e-3);
    if (count > 0u && dt > 1e-3 && dt < 2.0)
    {
        float4 d = off - float4(F(b + 20u), F(b + 21u), F(b + 22u), F(b + 23u));
        d -= round(d);   // offsets wrap at 1
        if (all(abs(d) < 0.1))
        {
            float2 m0 = -d.xy / dt / s0;
            float2 m1 = -d.zw / dt / s1;
            float a = 1.0 - exp(-dt / max(r6.x, 0.05));
            float2 e0 = float2(F(b + 12u), F(b + 13u));
            float2 e1 = float2(F(b + 14u), F(b + 15u));
            if (count == 1u)
            {
                e0 = m0;   // first measurement: start from it instead of from zero
                e1 = m1;
            }
            else
            {
                e0 += (m0 - e0) * a;
                e1 += (m1 - e1) * a;
            }
            S(b + 12u, e0.x);
            S(b + 13u, e0.y);
            S(b + 14u, e1.x);
            S(b + 15u, e1.y);
            S(b + 26u, m0.x);
            S(b + 27u, m0.y);
            g_scroll[b + 18u] = min(count + 1u, 1000000u);
        }
    }
    else if (count == 0u)
    {
        g_scroll[b + 18u] = 1u;   // first observation: only the baseline is stored
    }
    S(b + 20u, off.x);
    S(b + 21u, off.y);
    S(b + 22u, off.z);
    S(b + 23u, off.w);
    S(b + 24u, tobs);
    g_scroll[b + 25u] = stamp;
}
