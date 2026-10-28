# Lighting and atmosphere: why shadows and GI pop and flicker (review, 2026-10-22)

Human, after the "stable set" (far ray shadows and S1 off, the game's shadow range x1.5): "Now its even worse. Before going
for it again, lets analyse our entire lightning/Athmospher implementation again, compare it with how fox engine works, and
came up with possible explanations based on whats most likely".

## What the human has reported (in order)

| when | report |
|---|---|
| 10-20 evening | RTGI v2: "light sometimes flickers" |
| 10-21 | far shadows "disappear and appear again" when moving the camera or getting near / far; "terrain shadows, seen from afar" flicker; "I aim down the sights, and the shadows flicker right away" |
| 10-22 morning | T1 deployed (live 100 % of frames): "still flickers ... a ray tracing issue overall, global illumination also does it" |
| 10-22 | S1: "worse", then "still works bad", "rtgi and far shadows having popin / flickering / not being stable" |
| 10-22 11:30 | stable set (far rays off, S1 off, range x1.5): "even worse" |

Each fix aimed at one layer (far rays, then terrain, then a cached map) and none changed the complaint. That points away from
any single ray layer and toward something every layer sits on.

## How Fox lights a frame (FINDINGS: Lighting, Sky, Velocity / DLAA)

1. G-buffer. Fading and alpha-cut edges (LOD cross-fades, leaves) are a screen-fixed 8 x 8 Bayer dither (`g_tex_mesh`).
2. Ambient: baked spherical-harmonic probe volumes + a sky SH term, half resolution, upsampled. Static data: no temporal
   behaviour.
3. Local lights: per light volume; a few have shadow maps (one spot, one point slot per frame).
4. Sun: a cascade volume (stencil) for the near pass with 4 cascades in one 8192 atlas, then a distant pass with no shadow.
   Shadow taps use a screen-fixed 2 x 2 dither and a random-texture dither between cascades. The cascades are fitted to the
   view each frame; the map fades out over a sphere ahead of the camera (cPSLight[8], [6]). **The map holds no terrain.**
5. SSAO, combine (fog, tone map), then sky (baked in-scatter texture, cloud layers), FXAA.
6. No temporal accumulation anywhere, no camera jitter (cPSScene row 28 = 0), no ray tracing.

Fox is stable because every input is deterministic per frame and smooth in time. Its weak points are: the shadow map ends
somewhere in the middle distance, and (measured below) **where it ends is not fixed**.

## New measurement: the game's shadow range jumps between whole set-ups

From the sun-pass constants of every snapshot we have (cPSLight[8] = fade sphere centre ahead / radius, [6].x = 1 / fade
length; cPSScene rows 12-19 = cascade 0 and the scales of cascades 1-3; row 4 = projection):

| snapshots | fade sphere (centre / radius) | shadows start fading / gone | cascade 0 spans | horizontal FOV |
|---|---|---|---|---|
| 10-21 15:20, 17:14; 10-22 10:24 | 33.5 / 15.7 | 37 / 52 m | 6.6 m | 59.5 deg |
| 10-20 21:09 | 54.9 / 33.3 | 64 / 79 m | 13.2 m | 59.5 deg |
| 10-18 16:28, 21:50; 10-20 21:14, 22:51; 10-21 18:06 | 67.0 / 46.4 | 81 / 97 m | 13.2 m | 59.5 deg |
| 10-19 23:01; 10-20 22:53 | 148.6 / 121.8 | 192 / 216 m | 39.5 m | 59.5 deg |
| 10-22 11:32 (our range x1.5) | 50.2 / 31.1 | 59 / 74 m | 9.9 m | 59.5 deg |

Same field of view in all of them, yet the reach of the game's sun shadows varies from ~50 m to ~215 m and the resolution of
the nearest cascade by 6 x; two snapshots two minutes apart (22:51, 22:53) use different set-ups. The level data names several
ranges per sun (`shadowRange`, `shadowRangeExtra`, `shadowRangeHi`, `hiResShadowRange`; FINDINGS, fox_quality_settings.md):
**LIKELY** the game swaps between them with its state (position, camera mode, aiming, vehicle, time). Not yet known what
triggers it. Our range multiplier (N1) scales whichever is active (the 11:32 capture: the 37 m set-up x1.5).

## What we layer on it (deployed now) and how each behaves over time

| layer | anchored to | changes when |
|---|---|---|
| T1 terrain shadows | the world (terrain heights, sun) | the sun moves; rebuilt in the background; deterministic |
| Sky / atmosphere model, fog, tone curve, film | the sun / weather state | time of day, weather (smooth) |
| Our sun filter (soft shadows, PCSS) | Fox's cascades; taps rotated by a screen-fixed noise (IGN of the pixel) | any change of Fox's cascades; every frame under DLAA jitter (the pattern slides against the world) |
| Contact shadows (screen space, 60 steps, fade 80-120 m) | the depth buffer | camera moves, zooms, aims (occluders leave the screen, far pixels cover metres) |
| GTAO, screen-space GI (`[gi]`), light shafts (to 80 m), local-light screen shadows | the screen | same |
| RTGI v2, ray reflections, ray sky light | this frame's draws (stream-out) + screen probes + light memory | culling and detail levels each frame; 2 passes late (12-17 ms rays); bounce reads the lit image |
| DLAA + camera jitter (Halton x16) | history + motion vectors | every frame (by design); history resets on cuts; object motion 8-bit / float |
| Clouds and their shadows | the cloud state | wind, time |
| N1 range x1.5 | Fox's cascades | as Fox's set-ups switch, now 1.5 x coarser |
| W1 probe (log only) | - | 0.5 s every 30 s: thousands of extra per-draw queries and a lock (possible hitch) |

## Most likely explanations, in order

**1. The game's own shadow set-up switches, and everything we built inherits the jump (LIKELY).**
Evidence: the table above (reach 50-215 m, cascade 0 6.6-39.5 m, same FOV); the reports "aim -> flicker right away", "closer /
farther -> appear / disappear" are what a state switch does (all shadows re-rasterised at another resolution, the fade edge
moving tens of metres at once). It explains why fixes to the far rays, terrain and S1 did not change the complaint (T1 was
live 100 % and the complaint stayed), and why the stable set was "even worse": with the far rays off, the moving fade edge is
now where all object shadows end, and x1.5 made every cascade coarser. Our layers amplify it: the far-ray hand-over follows the
fade edge, our soft filter's penumbra scales with the cascade's texel size, RTGI's bounce reads the sunlit image (a shadow jump
is a GI jump two passes later), contact shadows end at 80-120 m. Test: log every change of the fade sphere and cascade scales
with a time stamp, play, and note when it jumps (aiming, entering a base, a vehicle, sprinting...). Also: vanilla (End, with
`range_mult = 0`) does the same jump; whether the human notices it there tells how much our layers amplify it.

**2. RTGI and the ray reflections trace this frame's draws (LIKELY for the GI part of the complaint).**
Culling and detail levels change the ray scene every frame; the result is two passes late and reads the lit image (so (1)
feeds it). The step-0 harness passes it on synthetic changes (<= 0.43 %), but in game the scene changes far more than 2 %
(the W1 probe's first windows: most objects not drawn in every frame). Test: GI SCREEN-SPACE vs RAY TRACED at one spot.

**3. Screen-space effects at distance (LIKELY contributor).** Contact shadows to 120 m with 60 steps, GTAO, the screen-space
GI and shafts all depend on what the screen holds: at 80-120 m a pixel is metres wide, so zooming / aiming changes what they
find. Test: F4 (contact shadows), F8 (AO), shafts off, one at a time while aiming.

**4. DLAA's jitter against screen-fixed patterns (POSSIBLE).** Fox's 2 x 2 shadow dither, its cascade-blend dither, the 8 x 8
LOD / leaf dither and our IGN tap rotation are fixed to the screen while the jitter moves the world under them each frame; DLAA
must average that out, and any history reset (cuts) shows it raw for a moment. Earlier DLAA logs had resets every ~2 s (fixed
10-11, not re-checked since). Test: F6 (DLAA off) at the same spot.

**5. Fox's own LOD pop-in (POSSIBLE, vanilla).** Objects and their shadow-pass versions change detail with distance; our GI
and reflections react to it as well. Test: vanilla (End).

**6. The probe hitch (POSSIBLE, new today).** The W1 probe's 0.5 s windows run per-draw queries under a lock every 30 s.
Test: `w1_probe = 0`.

**Less likely:** atmosphere / exposure (smooth by construction; the exposure system is off), T1 (deterministic, measured
stable), clouds (slow).

## What to do before building anything else

1. A diagnostics build, changing nothing on screen except turning the probe off:
   - log every change of Fox's shadow set-up (fade sphere, cascade 0 size, cascade scales, FOV) with the time;
   - a flicker meter: in photo mode with the camera still, the share of screen pixels whose brightness changes by more than a
     few percent from one frame to the next, logged every second (a still camera should give ~0: whatever changes is
     flicker, measured, not judged by eye);
   - `w1_probe = 0`, `range_mult = 0` (the game's own range, so the logger sees the original set-ups).
2. One short bisection session at one spot (a card): flicker meter readings with everything on; then F6, F4, F8, shafts,
   GI SCREEN-SPACE, End, one at a time; then walk / aim / enter a base and note when the range logger fires.
3. Decide from the numbers. If (1) leads: pin the game's shadow set-up to one range (find where it picks
   `shadowRange` / `Hi` / `hiResShadowRange`, Ghidra), so near and mid shadows stop jumping; the far distance then comes from
   one stable source. If (2) leads: W1 then G1 as planned. If (3) or (4): limit those effects' distance / make their noise
   temporal-aware.

## Diagnostics build (built 2026-10-22 ~12:00, not deployed)

`src/plugin/mgsvcs_diag.h` + `src/shaders/custom/diag_flicker_cs.hlsl`: the game's sun shadow set-up logger (`[lighting]
diag_shadow_log`; every change of the fade sphere, nearest cascade, cascade scales, FOV, with the time; read back from the
sun's cPSLight copy and the scene upload at Fox's sun draw) and the photo-mode flicker meter (`[lighting] diag_flicker`; after
the combine, half-res luminance compared with the same DLAA jitter phase 16 frames earlier, or last frame without jitter; one
log line a second; menu read-out). GPU test `tests/diag/flicker_test.cpp`: 5 / 5 PASS. Defaults for it: `range_mult = 0`,
`w1_probe = 0`, far rays and S1 off. Card: `tests/human/stability_bisection_card.md`.

## Bisection result (2026-10-22 ~12:50) and the next build

Human, after the card: "Its the gi that flickers. also now the distant shadows are not working properly". Meter (photo mode,
still camera): everything on 1.2-1.5 % of pixels changing > 3 % (0.2-0.3 % > 10 %), steady over minutes, alternating
1.22 / 1.50 from one second to the next; everything off (End) 0.3-0.5 %. The game's shadow set-up stayed at fade 37 -> 52 m,
nearest cascade 6.6 m the whole session (explanation 1 did not fire there; the other views' sun draws, FOV 100 / 172.9 with
no cascades, made the logger's only "changes"). RTGI v2 stats while still: adaptive probes 1217 -> 1298, light memory cells
relit ~18,700 a pass.

So: explanation 2 (the ray-traced GI) leads. The far ray shadows were not the flicker, and with them off nothing shadowed the
land past 52 m (T1 shades terrain only), hence "not working properly".

Build of 13:10 (not deployed): far ray shadows back on by default (`rt_sun_far = 1`, S1 stays off); Eye adaptation OFF + an
Exposure slider (`[exposure] fixed`, `fixed_ev`; LIGHT page, the human's request "to manage better the lighting"); a photo-mode
log line of the ray pass's inputs a second (triangles, adaptive probes, light memory cells, min .. max; `diag_rt_pass`); the
shadow set-up logger follows the player's camera only. Card: `tests/human/gi_flicker_exposure_card.md` (meter with Eye
adaptation OFF, GI OFF, light memory relight every 8 frames, 16 rays per cell, steady rays off).

What the card decides: if the inputs (triangles / probes) change with a still camera, the GI's ray world is the cause -> W1
(persistent ray world) first; if they hold still but the light memory settings move the meter, the light memory's relight
noise is -> more rays per cell / a slower blend; if Eye adaptation OFF drops the meter, Fox's exposure and the GI feed each
other (the bounce reads the lit image).
