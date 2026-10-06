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
    float4 g_f2;   // x river mode (marks from water_river_obstacle_cs: byte 0 obstacle, bit 8 open water seen),
                   // y bow-wave strength (flow against obstacles), z rain (0..3, drops on the water), w frame index
    float4 g_f3;   // ocean impacts: xyz FFT cascade tiles (m), w on (FFT bound at t1)
    float4 g_f4;   // x wave height scale, y impact foam, z impact push, w spray amount
    float4 g_f5;   // xy wave direction (settings), z follow Fox's wind (then from b4), w wet walls dry speed (m/s)
};

// Fox's ocean material (cVSMaterial of the ocean draw, bound by the plugin): [1].xy = wind in world xz
cbuffer cVSMaterial : register(b4)
{
    float4 g_foxMat[8];
};

// Direction the waves RUN. MEASURED 2026-10-06 (FFT test, height cross-correlation over 0.5 s): our waves
// travel opposite to the spectrum's wind vector (Tessendorf's h0(k) e^{+i w t} convention), so: Fox's wind as
// is when following the game (the spectrum uses it reversed), else minus the settings' direction.
float2 WaveDir()
{
    float2 fox = g_foxMat[1].xy;
    if (g_f5.z > 0.5 && dot(fox, fox) > 0.01)
    {
        return normalize(fox);
    }
    return -g_f5.xy;
}
Texture2DArray<float4> g_fft : register(t1);   // our FFT displacement (ocean impacts)
#ifndef MGSVCS_WATER_SPRAY_HLSLI   // same as water_spray.hlsli (inline: the GPU test compiles this file alone)
#define MGSVCS_WATER_SPRAY_HLSLI
struct SprayParticle
{
    float4 posLife;
    float4 velMax;
    float4 info;
};
#define SPRAY_N 16384
#endif
RWStructuredBuffer<SprayParticle> g_spray : register(u5);   // spray thrown up by impacts (bound with ocean impacts)
RWBuffer<uint> g_sprayCount : register(u6);
cbuffer cSeaObject : register(b5)
{
    float4 g_seaObj[8];
};
SamplerState g_fftWrap : register(s0);

float OceanWaveHeight(float2 xz)
{
    // the FFT already carries the wave height setting (assemble CS), as the ocean grid samples it
    return g_fft.SampleLevel(g_fftWrap, float3(xz / g_f3.x, 0), 0).y + g_fft.SampleLevel(g_fftWrap, float3(xz / g_f3.y, 1), 0).y +
           g_fft.SampleLevel(g_fftWrap, float3(xz / g_f3.z, 2), 0).y;
}

// full displacement (x, height, z) of the water whose rest position is xz
float3 OceanDisp(float2 xz)
{
    return g_fft.SampleLevel(g_fftWrap, float3(xz / g_f3.x, 0), 0).xyz + g_fft.SampleLevel(g_fftWrap, float3(xz / g_f3.y, 1), 0).xyz +
           g_fft.SampleLevel(g_fftWrap, float3(xz / g_f3.z, 2), 0).xyz;
}

RWTexture2D<float> g_wet : register(u7);   // wet line on walls (world height, m), toroidal like the field

Texture2D<float4> g_prev : register(t0);
RWTexture2D<float4> g_state : register(u0);   // x h, y h previous, z foam, w obstacle
RWTexture2D<float4> g_out : register(u1);     // x h, y dh/dx, z dh/dz, w foam
RWTexture2D<uint> g_marks : register(u2);
RWBuffer<int> g_centre : register(u3);
RWTexture2D<uint> g_flowVel : register(u4);   // packed half2 world velocity (m/s) from the river PS, 0 = none

int2 CentreCell()
{
    if (g_f2.x > 0.5)
    {
        // river mode: b2 is Fox's VS scene (m_view at [8..10]); camera = -R^T t, as water_river_obstacle_cs
        float3 t = float3(g_scene[8].w, g_scene[9].w, g_scene[10].w);
        float3 eye = -(g_scene[8].xyz * t.x + g_scene[9].xyz * t.y + g_scene[10].xyz * t.z);
        return int2(floor(eye.xz / g_f0.x));
    }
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

// Bilinear read of the previous state at a fractional cell position (wraps).
float4 PrevBilinear(float2 p)
{
    float2 f = frac(p);
    int2 i = int2(floor(p));
    float4 a = Prev(i);
    float4 b = Prev(i + int2(1, 0));
    float4 c = Prev(i + int2(0, 1));
    float4 d = Prev(i + int2(1, 1));
    return lerp(lerp(a, b, f.x), lerp(c, d, f.x), f.y);
}

[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
    int2 t = int2(id.xy);
    int2 cNow = CentreCell();
    int2 cPrev = int2(g_centre[0], g_centre[1]);
    bool wrapped = any(WorldCell(t, cNow) != WorldCell(t, cPrev)) || (cPrev.x == int(0x7fffffff));

    uint mk = g_marks[id.xy];
    bool riverMode = g_f2.x > 0.5;
    float obs = riverMode ? (mk & 255u) / 255.0 : mk / 255.0;
    bool seenOpen = riverMode && (mk & 256u) != 0u;
    // River flow: velocity from the river PS (cells it covered last frame), bent around obstacles.
    uint pv = g_flowVel[id.xy];
    float2 vel = pv != 0u ? float2(f16tof32(pv & 0xffffu), f16tof32(pv >> 16)) : 0.0;
    g_flowVel[id.xy] = 0u;
    float2 back = 0.0;
    if (!wrapped && any(vel != 0.0))
    {
        float2 gObs = float2(Prev(t + int2(1, 0)).w - Prev(t - int2(1, 0)).w, Prev(t + int2(0, 1)).w - Prev(t - int2(0, 1)).w);
        float gl = length(gObs);
        if (gl > 1e-3)
        {
            float2 n = gObs / gl;                       // points into the obstacle
            float into = max(dot(vel, n), 0.0);
            vel = vel - n * into * saturate(gl * 2.0) + float2(-n.y, n.x) * into * 0.3;   // slide around it
        }
        back = vel * g_f0.w / g_f0.x;                   // cells travelled this step
    }
    float2 src = float2(t) - back;
    float4 s = wrapped ? float4(0.0, 0.0, 0.0, riverMode ? -1.0 : 0.0) :
        (any(back != 0.0) ? PrevBilinear(src) : Prev(t));
    if (riverMode && !wrapped)
    {
        s.w = Prev(t).w;   // obstacle memory is about this cell, not carried by the flow
    }
    float h = s.x;
    float hp = s.y;
    float lap = 0.0;
    if (!wrapped)
    {
        if (any(back != 0.0))
        {
            lap = PrevBilinear(src + float2(1, 0)).x + PrevBilinear(src - float2(1, 0)).x +
                PrevBilinear(src + float2(0, 1)).x + PrevBilinear(src - float2(0, 1)).x - 4.0 * h;
        }
        else
        {
            lap = Prev(t + int2(1, 0)).x + Prev(t - int2(1, 0)).x + Prev(t + int2(0, 1)).x + Prev(t - int2(0, 1)).x - 4.0 * h;
        }
    }
    float push;
    float wall;
    float obsKeep;
    if (riverMode)
    {
        // w: -1 never seen, 0 open water, >0 obstacle. Waves only from a seen change: a leg stepping into
        // open water pushes water up, open water where a leg was fills in (trough: the wake behind it).
        // Cells not seen this frame (off screen, behind Snake) keep what they were.
        // Hysteresis: cells at a bank edge flip between "bank" and "bed" as the camera moves (sampling), so
        // only a cell that was really open water splashes when something enters it, and an obstacle that is
        // gone fades out over ~10 frames (a gentle trough behind a leg, no noise at banks).
        float was = s.w;
        float now;
        if (obs > 0.0)
        {
            now = obs;
        }
        else if (seenOpen)
        {
            now = was > 0.0 ? was * 0.8 : 0.0;
            now = now < 0.05 ? 0.0 : now;
        }
        else
        {
            now = was > 0.0 ? was * 0.97 : was;
        }
        push = 0.0;
        if (now > was && was >= 0.0 && was < 0.1)
        {
            push = (now - was) * g_f1.x;          // stepped into open water
        }
        else if (now < was && was > 0.0 && seenOpen)
        {
            push = (now - was) * g_f1.x * 0.6;    // water filling in where it was
        }
        wall = max(now, 0.0);
        obsKeep = now;
        // Bow wave: the current piles up against the upstream face of rocks / legs and dips behind them.
        float gx = max(Prev(t + int2(1, 0)).w, 0.0) - max(Prev(t - int2(1, 0)).w, 0.0);
        float gz = max(Prev(t + int2(0, 1)).w, 0.0) - max(Prev(t - int2(0, 1)).w, 0.0);
        push += dot(vel, float2(gx, gz)) * g_f2.y * g_f0.w;
    }
    else
    {
        push = max(obs - s.w, 0.0) * g_f1.x;             // body entering a cell displaces water up
        wall = obs;
        obsKeep = max(obs, s.w * 0.7);                   // remember for the push term (no strobing)
    }
    // Rain: each cell is hit by a drop with probability ~ rain rate x dt (heavy rain ~ 30 drops / m^2 / s on
    // the 0.25 m cells here); a drop pushes the surface down (crater), the wave equation turns it into a ring.
    if (g_f2.z > 0.0 && !wrapped)
    {
        int2 wc = WorldCell(t, cNow);
        uint hsh = (uint(wc.x) * 73856093u) ^ (uint(wc.y) * 19349663u) ^ (uint(g_f2.w) * 83492791u);
        hsh ^= hsh >> 13;
        hsh *= 0x5bd1e995u;
        hsh ^= hsh >> 15;
        float rnd = (hsh & 0xffffu) / 65535.0;
        if (rnd < g_f2.z * 1.9 * g_f0.w && obs <= 0.0)
        {
            push -= 0.03 * (0.5 + ((hsh >> 16) & 0xffu) / 255.0);
        }
    }
    // Ocean impacts (Mother Base legs): when a wave crest reaches an obstacle the water slams into it: white
    // water at the leg, and a slap that sends ripples out from the open cells beside it. Synced with the waves
    // because it reads the same FFT the surface is built from.
    float impactFoam = 0.0;
    float wetLevel = -1e4;   // highest the water reaches on a wall here this frame (world m)
    if (riverMode && g_f3.w > 0.5 && !wrapped)
    {
        float2 cxz = (float2(WorldCell(t, cNow)) + 0.5) * g_f0.x;
        float crest = OceanWaveHeight(cxz);
        float wallHere = max(obs, 0.0);
        float wallNear = max(max(Prev(t + int2(1, 0)).w, Prev(t - int2(1, 0)).w), max(Prev(t + int2(0, 1)).w, Prev(t - int2(0, 1)).w));
        float rise = saturate(crest * 1.5);   // crest above mean level, ~0.7 m -> full
        // the side of the wall facing the oncoming waves takes the hit (outward normal against the wave
        // direction); waves wrapping round a leg still foam a little on the other sides
        float gxw = max(Prev(t + int2(1, 0)).w, 0.0) - max(Prev(t - int2(1, 0)).w, 0.0);
        float gzw = max(Prev(t + int2(0, 1)).w, 0.0) - max(Prev(t - int2(0, 1)).w, 0.0);
        float2 outward = -float2(gxw, gzw);
        outward = dot(outward, outward) > 1e-4 ? normalize(outward) : float2(0.0, 0.0);
        float facing = saturate(dot(outward, -WaveDir()));
        impactFoam = max(wallHere, wallNear * 0.8) * rise * g_f4.y * g_f0.w * 4.0 * (0.3 + 0.7 * facing);
        // spray: the crest hitting the leg throws droplets up and away from it (open cells beside the leg)
        if (g_f4.w > 0.0 && wallHere <= 0.0 && wallNear > 0.0 && rise > 0.15 && facing > 0.05)
        {
            uint hs = (uint(t.x) * 73856093u) ^ (uint(t.y) * 19349663u) ^ (uint(g_f2.w) * 83492791u);
            hs ^= hs >> 13;
            hs *= 0x5bd1e995u;
            hs ^= hs >> 15;
            float rnd = (hs & 0xffffu) / 65535.0;
            // bursts when a big crest slams in (rise^3), ~6 per second per metre of wall at a full crest square on
            if (rnd < rise * rise * rise * facing * g_f4.w * 6.0 * g_f0.x * g_f0.w)
            {
                uint idx;
                InterlockedAdd(g_sprayCount[0], 2u, idx);   // a droplet clump + a mist puff
                idx &= (SPRAY_N - 2u);
                float gx = max(Prev(t + int2(1, 0)).w, 0.0) - max(Prev(t - int2(1, 0)).w, 0.0);
                float gz = max(Prev(t + int2(0, 1)).w, 0.0) - max(Prev(t - int2(0, 1)).w, 0.0);
                float2 away = -float2(gx, gz);
                away = dot(away, away) > 1e-4 ? normalize(away) : float2(0.0, 0.0);
                float r1 = ((hs >> 16) & 0xffu) / 255.0;
                float r2 = ((hs >> 24) & 0xffu) / 255.0;
                float up = (1.5 + 4.0 * rise) * (0.6 + 0.8 * r1);
                float3 vel = float3(away * (0.8 + 1.5 * r2) + (float2(r1, r2) - 0.5) * 0.8, up).xzy;
                float life = 0.7 + 0.7 * r2;
                SprayParticle sp;
                sp.posLife = float4(cxz.x, g_seaObj[5].w + crest + 0.1, cxz.y, life);
                sp.velMax = float4(vel, life);
                sp.info = float4(0.0, 1.0, r1, 0.0);
                g_spray[idx] = sp;
                // mist: slower, rises less, lingers and grows (the fine part of the burst); every other burst
                float mlife = r2 < 0.5 ? 1.0 + 1.0 * r1 : 0.0;
                sp.posLife = float4(cxz.x, g_seaObj[5].w + crest + 0.3, cxz.y, mlife);
                sp.velMax = float4(vel * float3(0.5, 0.55, 0.5), mlife);
                sp.info = float4(1.0, 1.0, r2, 0.0);
                g_spray[idx + 1u] = sp;
            }
        }
        // Wet line: water climbs a wall above the crest (run-up: the wave's momentum, most on the side it hits;
        // big crests throw a sheet higher still).
        if (wallHere > 0.0 || wallNear > 0.0)
        {
            float runup = max(crest, 0.0) * (0.5 + 1.0 * facing) + rise * rise * rise * facing * 1.2;
            wetLevel = g_seaObj[5].w + crest + runup;
        }
        // Foam flakes: white water from the hit, carried by the waves (water_spray_cs moves them with the
        // FFT displacement of the water they sit on) and pushed off the wall, breaking up as it ages.
        if (g_f4.y > 0.0 && wallHere <= 0.0 && wallNear > 0.0 && rise > 0.1 && facing > 0.05)
        {
            uint hf = (uint(t.x) * 19349663u) ^ (uint(t.y) * 83492791u) ^ (uint(g_f2.w) * 73856093u) ^ 0x9e3779b9u;
            hf ^= hf >> 13;
            hf *= 0x5bd1e995u;
            hf ^= hf >> 15;
            float rf = (hf & 0xffffu) / 65535.0;
            if (rf < rise * rise * facing * g_f4.y * 14.0 * g_f0.x * g_f0.w)
            {
                uint idx;
                InterlockedAdd(g_sprayCount[0], 2u, idx);
                idx &= (SPRAY_N - 2u);
                float r1 = ((hf >> 16) & 0xffu) / 255.0;
                float r2 = ((hf >> 24) & 0xffu) / 255.0;
                // rest position of the water at this cell (x = x0 + D(x0), two fixed-point steps)
                float2 x0 = cxz - OceanDisp(cxz).xz;
                x0 = cxz - OceanDisp(x0).xz;
                float life = 5.0 + 4.0 * r1;
                for (uint k = 0u; k < 2u; ++k)
                {
                    float a = (r2 + k * 0.5) * 6.2831853;
                    float2 jitter = float2(cos(a), sin(a)) * 0.15 * (k + 1);
                    float2 drift = outward * (0.4 + 0.6 * r1) + float2(-outward.y, outward.x) * (r2 - 0.5) * 0.6;
                    SprayParticle sp;
                    sp.posLife = float4(cxz.x, g_seaObj[5].w + crest, cxz.y, life - k * 1.5);
                    sp.velMax = float4(drift.x, 0.0, drift.y, life - k * 1.5);
                    sp.info = float4(2.0, 1.0, x0 + jitter);
                    g_spray[idx + k] = sp;
                }
            }
        }
        if (wallHere <= 0.0 && wallNear > 0.0)
        {
            push += rise * g_f4.z * g_f0.w * (0.3 + 0.7 * facing);
        }
    }
    float hn = (2.0 * h - hp + g_f0.y * lap) * g_f0.z + push;
    hn *= (1.0 - wall * 0.85);                           // obstacles are (soft) walls
    hn = clamp(hn, -0.6, 0.6);

    // Wet line memory (ocean): rises at once to where the water reached, recedes as the wall dries - g_f5.w
    // m/s (settings x no rain, from the plugin), slower under cloud (Fox's ocean material, as the spectrum).
    if (g_f3.w > 0.5)
    {
        float cloud = saturate((g_foxMat[6].x - 0.61) / 0.28);
        float prevWet = wrapped ? -1e4 : g_wet[id.xy];
        g_wet[id.xy] = max(prevWet - g_f5.w * lerp(1.0, 0.35, cloud) * g_f0.w, wetLevel);
    }
    float decay = exp(-g_f0.w / max(g_f1.z, 0.05));
    // Foam: made at obstacles (more where water is fast: rocks in a current), on breaking ripples; carried
    // by the advection above, so it trails downstream of rocks and legs.
    float speed = length(vel);
    float foam = s.z * decay + wall * g_f1.y * g_f0.w * (6.0 + speed * 6.0) * (g_f3.w > 0.5 ? 0.0 : 1.0) +
        saturate(abs(hn) * 4.0 - 0.4) * g_f0.w * 3.0 * (g_f3.w > 0.5 ? 0.0 : 1.0) + impactFoam;
    // (ripple foam only where the field water breaks: > 10 cm, and not at sea, where foam comes from the
    // impacts at the legs. At 2.5 cm, rain drops - 3-4.5 cm craters everywhere - whitened the whole 64 m window.)
    foam = saturate(foam);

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
