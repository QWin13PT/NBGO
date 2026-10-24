#ifndef MGSVCS_RIVER_CONSTANTS_HLSLI
#define MGSVCS_RIVER_CONSTANTS_HLSLI

// GAME_BUILD: 1.0.15.4
// River v3 (ADR-0037): our constants, one buffer shared by the river compute passes, the flow-map pixel shader and
// the tessellated surface (b8). The old water buffer (b12) has no room left.
cbuffer cRiverSim : register(b8)
{
    float4 r0;   // x cell size (m), y gravity, z minimum depth used for speeds (m), w red-black colour (0 / 1)
    float4 r1;   // x SOR omega, y leak kappa, z flow layer (0 first normal map, 1 second, 2 mean), w 1 = flow from Fox's
                 // measured scroll rate, 0 = assumed axis (v2 behaviour)
    float4 r2;   // x obstacle minimum height above the terrain (m), y obstacle top at most this far above the surface (m),
                 // z Bernoulli exaggeration, w bank taper strength (0..1)
    float4 r3;   // x wake strength (0..1), y speed cap (m/s), z obstacle persistence (frames), w 1 = count cells for the log
    float4 r4;   // x v3 flow textures valid (surface), y chop amplitude (m), z debug view, w time (s)
    float4 r5;   // x frame index, y dt (s), z displacement scale, w authored speed multiplier
    float4 r6;   // x smoothing time of Fox's measured scroll rate (s), y foam decay time (s), z foam source scale,
                 // w foam amount drawn (0 = no foam)
    float4 r7;   // x shore foam weight (0..1), y streak amount (fast water), z flow-following ripples (0 = Fox's scroll, 1 = solved
                 // flow), w macro slope gain (bow waves, wakes, Bernoulli dip tilt the surface)
    float4 r8;   // x wave source per changed obstacle cell (m), y wave damping (1/s), z wave speed scale, w height relaxation (1/s)
    float4 r9;   // x 1 = Fox's authored whitewater mask replaced by our impact foam, y share of Fox's sky picture in the added
                 // reflection where the screen-space ray finds nothing, z whitewater amount, w reflection amount
    float4 r10;  // x spray amount (droplets / mist thrown up at impacts), y ripples (wave-field tilt gain), z fine ripples: extra
                 // damping of short waves (m^2/s, x k^2), w standing waves at rocks (gain, 0 = off; river_stand_cs.hlsl)
    float4 r11;  // fine ripples (river_ripple_cs, 4 cm cells): x normal gain (0 = off), y water depth for the dispersion (m), z damping (1/s),
                 // w source strength (m of water level per unit of contact change)
    float4 r12;  // flow look (river3_surface_ps.hlsl): x ripples stretched into streaks along fast water (0 = round, as Fox),
                 // y each place runs the flow-map cycle at its own time (0 = one cycle for the whole river),
                 // z wakes: V behind rocks and legs from the wake simulation (river_wake_cs.hlsl), slope gain (0 = off),
                 // w wakes: speed of the short waves that draw the V (m/s; the V's half angle is asin(w / current speed))
    float4 r13;  // plants in the water (ADR-0037 amendment 20): x 1 = plants (Fox's G-buffer material 43: grass, reeds, foliage) are
                 // soft: no waves, ripples, wakes, spray or rock foam from them, the water flows through; 0 = they count as rocks
                 // (as before); y foam where the current runs through plants (river_foam_cs; 0 = none),
                 // z raindrops on the river (ADR-0037 amendment 21): drops per m^2 per second now (0 = off or not raining),
                 // w the dip one drop makes in the water level (m)
    float4 r14;  // region look (ADR-0037 amendment 22): xyz absorption of the water (1/m, RGB), w strength (0 = off: Fox's look)
    float4 r15;  // region look: xyz colour of the light the water scatters back (silt, tannin), w turbidity (1/m)
    float4 r16;  // reflection chain (ADR-0037 amendment 24, water_reflect.hlsli; drawn by the MGSVCS_R3_CHAIN variant of the river
                 // surface shader): x 1 = debug view of the links, y share of the real sky where the sky map has seen it,
                 // z 1 = rays blocked by what the sun's shadow map holds mirror its underside (reflection occlusion),
                 // w splash droplets round moving legs (river_ripple_cs; drops per unit change of contact, 0 = off; amendment 26)
    float4 r17;  // our river look (ADR-0037 amendment 28; drawn by the MGSVCS_R3_LOOK variant of the river surface shader): x sun highlight
                 // roughness (GGX alpha), y how much the waves and ripples bend the reflection (1 = fully, 0 = a flat mirror),
                 // z strength of Fox's small-wave normal maps (1 = as Fox draws them), w debug view (0 = the look, 1 Fresnel,
                 // 2 reflection, 3 the water below the surface, 4 sun highlight)
    float4 r18;  // x 1 = the flow-following ripples take a new pattern every cycle (ADR-0037 amendment 32; 0 = the pattern repeats
                 // every 2 s, as before); travelling foam (amendment 33, river_foamraft_cs.hlsl): y amount (0 = off), z fade time (s),
                 // w raft size
    float4 r19;  // river mud (amendment 34, river_mud_cs.hlsl): xyz the mud's colour (this map's silt), w how strongly it clouds the
                 // water (per unit of concentration and metre of view path; 0 = off)
    float4 r20;  // river mud: x how much is stirred up (0 = off), y settling time (s, in 0.4 m of water), z mixing, w this map's bed
                 // (1 mud, 0.5 gravel)
    float4 r21;  // rain rings drawn per pixel (ADR-0037 amendment 37, river3_surface_ps.hlsl R3RainRings): x drops per m^2 per second
                 // now (0 = off: dry, or the layer off), y ring slope (strength), z 1 = no screen-space reflection march
                 // (the in-game cost test, amendment 39), w unused
};

#endif
