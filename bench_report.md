# Bench report

Measured numbers only (AGENTS §11). GPU: RTX 4060 Laptop, 2560×1440.

## 2026-10-04 — Phase 4 effects (human, Steam FPS counter, Angola free roam)

| Setup | FPS |
|---|---|
| All ours ON (GTAO, grade v1, tonemap copy, SMAA) | 60 (stable, frame-capped) |
| All Fox original (F8, F10, F5, F11→Fox) | 60 (stable, frame-capped) |

Verdict: no visible cost **at a 60 FPS cap**. Per-effect milliseconds are **not measured** (the cap hides headroom), so no budget claim. To measure: uncap FPS (in-game or MGSVFix) or add GPU timestamp queries.

## Water v1 — offline GPU timing (2026-10-05)

Not in-game: `tests/run_water_preview.bat` (our FFT + grid VS + ocean PS on the real device, synthetic scene, 2560x1440, sea covers ~65 % of the screen, GPU warmed with 150 draws, mean of 50). Adapter: **NVIDIA GeForce RTX 4060 Laptop GPU** (dedicated; the default adapter of a test exe was the integrated GPU and gave 10x slower numbers — ignore those).

| Part | ms |
|---|---|
| FFT frame (spectrum, 2x IFFT, assemble, mips; 3 cascades 256^2) | 0.17 |
| Ocean draw, all features (SSR, refraction, caustics, glitter) | 1.70 |
| Ocean draw, SSR off | 0.92 |
| Ocean draw, SSR + refraction + caustics + glitter off | 0.61 |

SSR is gated by Fresnel (F > 0.05) and uses 12 steps + 4 refinements. Budget (40-testing.mdc): water <= 0.7 ms; ADR-0031 proposes Performance <= 0.7 / Quality <= 1.5. Current Quality ~1.9 ms total: **over**, SSR is the lever. In-game numbers still needed (river, interaction field, real scene).

## 2026-10-10 — ADR-0040 R4: Fox's lighting vs the offline reference (8 vanilla captures)

Light-buffer units, before albedo / exposure. Gates: reference vs Fox where both model the same thing (sky = clear-hemisphere sky light, sun, lamps; 0.95-1.05). Bands: Fox's ambient as shown (x Fox AO) / reference (traced sky + bounce), median and share of pixels within +-25 %. `python tools/ref_run.py <capture>` then `python tools/ref_summary.py`. 128 rays per pixel, 3 bounces, 960x540; two seeds agree to 0.01 % (median). ~1-5 min per scene on the CPU.

| Scene | sky gate | sun gate | sun shadow agree | lamp gate | 0-10 m | 10-40 m | 40-150 m | 150 m+ | all |
|---|---|---|---|---|---|---|---|---|---|
| light_camp_lamps_night | - | 0.999 | 97 % | 1.00 | 1.54 (32 %) | 1.03 (62 %) | 0.99 (71 %) | - | 1.20 (48 %) |
| light_campfire_night | - | 0.995 | 96 % | 1.00 | 1.90 (3 %) | 1.53 (12 %) | 2.06 (0 %) | - | 1.80 (7 %) |
| materials-frame3483 | 0.989 | 0.999 | 86 % | - | 1.05 (65 %) | 0.98 (80 %) | 1.05 (73 %) | 1.03 (82 %) | 1.04 (73 %) |
| phase2a_field_exhigh | 0.988 | 0.999 | 75 % | - | 1.34 (41 %) | 1.92 (30 %) | 1.11 (68 %) | 1.12 (63 %) | 1.22 (52 %) |
| sky_overcast_day | 0.982 | 0.999 | 81 % | - | 1.17 (58 %) | - | - | 1.03 (80 %) | 1.05 (75 %) |
| sky_sun_clear_day | 0.969 | 0.999 | 69 % | - | 1.59 (32 %) | - | - | 1.04 (87 %) | 1.09 (64 %) |
| sky_sun_low_day | - | 0.999 | 64 % | - | 1.18 (52 %) | 1.34 (35 %) | 1.25 (48 %) | 1.18 (62 %) | 1.27 (46 %) |
| sky_twilight_africa | 0.991 | 0.999 | 47 % | - | 1.16 (51 %) | 1.05 (71 %) | 1.15 (63 %) | 1.07 (77 %) | 1.11 (64 %) |

Read: distant open daylight terrain is close to physical (1.03-1.04); near geometry and characters are too bright (1.2-1.6, Snake ~2.0); nights under probes ~1.8-1.9 (campfire); sun-shadow agreement is low only where Fox has no shadow (beyond its cascades, grass at low sun). Details in FINDINGS "Light transport vs an offline reference".

## 2026-10-14 — ADR-0044 B1/B3: ray-traced GI vs the offline reference (9 plugin snapshot pairs, 10:50-13:22)

`python tools/snap_import.py` (128 spp, 960x540). Value = ambient as shown (x AO) / reference (sky + bounce), median, share within +-25 % in brackets. Fox = all effects off, ours = the human's settings (Global illumination RAY TRACED). Snapshots carry no cut-out flags (card opacity measured per material instead) and no sun gate.

| Snapshot | where | Fox all | ours all | Fox 10-40 m | ours 10-40 m |
|---|---|---|---|---|---|
| 105016 | open, day | 0.92 (70 %) | 0.81 (50 %) | 0.88 | 0.78 |
| 112249 | open, day | 1.08 (78 %) | 0.85 (62 %) | 1.08 | 0.82 |
| 112309 | open, day | 1.10 (96 %) | 0.89 (80 %) | 1.11 | 0.90 |
| 112323 | open, day | 1.10 (87 %) | 0.89 (85 %) | 1.12 | 0.86 |
| 114700 | interior (no sky in view) | 0.90 (84 %) | **1.01 (97 %)** | 0.87 | 0.99 |
| 114809 | open, day | 1.09 (75 %) | 0.93 (82 %) | 1.17 | 0.97 |
| 114824 | open, near structure | 1.13 (66 %) | 0.91 (76 %) | 4.25 | 1.42 |
| 132207 | Mother Base | 1.33 (33 %) | 1.19 (58 %) | 1.25 | 1.04 |
| 132241 | Mother Base helipad | 1.32 (38 %) | 1.25 (49 %) | 2.65 | 2.41 |

Read: indoors the rays now match the reference (the near-black hangar of the 09:30 snapshots is gone); where Fox is far off (114824 near band, Mother Base) ours is closer; in open daylight ours is 7-19 % darker than the reference (Fox 8-10 % brighter), and by the +-25 % share ours is worse than Fox in 3 of 5 open spots. Not trusted: 132241, the reference sees the open helipad deck as covered (sky visibility near 0, `ref_png/ref_sky_visibility.png`): phantom occluders from the "other" draws at Mother Base (HYPOTHESIS), to fix before Mother Base is used for calibration (A2).

## 2026-10-14 (2) — A1 snapshots 15:52-15:57 vs the reference (64 spp; lantern room 16 spp)

Ratio = shade / reference, median over all distances (share within +-25 %). "Rays only" = the light buffer after our ambient pass; "as shown" = x the combine's AO. Fox = all effects off.

| Snapshot | scene | Fox as shown | ours rays only | ours as shown |
|---|---|---|---|---|
| 155211 | hut interior, day (128 spp) | 59.7 (2 %) | 16.0 | 15.3 |
| 155239 | hut interior, dusk, lantern (16 spp) | 32.9 (5 %) | 16.0 | 15.7 |
| 155247 | night, truck + floodlight | 0.98 (75 %) | 1.00 (72 %) | 0.98 (65 %) |
| 155331 / 339 / 347 | open field, hazy / clear / overcast | 1.13-1.16 (55 %), 0-10 m 1.67-1.69 | 1.03-1.04 (84 %) | 0.98-0.99 (82-83 %) |
| 155624 / 645 / 649 | open field, volumetric clouds on | 0.95 (80 %) | 0.98-0.99 (94-97 %) | 0.90-0.93 (75-81 %), 10-40 m 0.81-0.84 |
| 155657 | overcast | 0.97 (81 %) | 0.99 (96 %) | 0.92 (80 %) |
| 155423 | rain (camera moved between Fox and ours) | 0.97 (81 %) | 0.98 (91 %) | 0.96 (90 %) |

Read: outdoors the rays are within 1-4 % of the reference; the AO multiplied on top cost 2-10 % (up to 19 % at 10-40 m): the stacking fixed in ADR-0044 amendment (3). The hut interior: reference sky 0.035 + bounce 0.013, physically plausible for a one-window room (daylight factor ~1-2 %); Fox lifts it ~60x, ours ~16x. Lantern room: lamp light is under-counted by the reference here: its shadow rays stopped 5 cm short of the lamp, so the lantern's own housing blocked its light (wall patch 0.27 vs Fox 6.25; fixed 2026-10-16 to stop 0.25 m short: 6.38, FINDINGS); re-scored with the fixed tracer afterwards.

## 2026-10-15 — Strand hair: offline GPU timing (plan `analysis/hair_strands_plan.md`)

Not in-game: `tests\emu\run_hair_strand_bench.bat` (D3D11, adapter picked by most dedicated memory: **NVIDIA GeForce RTX 4060 Laptop GPU**; the default adapter was the Intel Iris Xe and gave ~7x slower numbers, ignore those). Strands = the strand prototype's polished set (`tests/hair_strands.py --export`, Snake close-up of `materials-frame2406`, 1920x1080), depth-tested against that frame's real depth (reversed-Z). Per frame: place (strand points from their card triangles, compute), shadow (deep opacity splat 512x512x8, compute), draw (1-px ribbons, hair shading with the real one's texture / shadow-tap / deep-opacity / ambient costs, alpha blend into RGBA16F). Median of 100 frames, GPU timestamp queries.

| Variant | Strands | Segments | Place | Shadow | Draw | Total ms |
|---|---|---|---|---|---|---|
| Close-up, all points as traced | 74,868 | 1,788,714 | 1.05 | 0.74 | 1.70 | 3.49 |
| Close-up, 16 points per strand | 74,868 | 1,123,020 | 0.61 | 0.43 | 0.98 | 2.02 |
| Close-up, 16 points, half the strands | 37,434 | 561,510 | 0.29 | 0.21 | 0.46 | 0.95 |
| Close-up, 12 points, a third of the strands | 24,956 | 274,516 | 0.13 | 0.10 | 0.23 | 0.46 |
| Head 2.5 m away (normal play), 16 points, all | 74,868 | 1,123,020 | 0.61 | 0.43 | 0.78 | 1.82 |
| Head 6 m away, 8 points, a quarter | 18,717 | 131,019 | 0.07 | 0.05 | 0.08 | 0.20 |

Cost scales with the number of points, not the pixels: a level-of-detail by the head's screen size is required (target <= 1 ms close-up, <= 0.3 ms in play). Not included: stream-out of the hair cards, order-independent transparency, the combine blend, DLAA. In-game numbers still needed.

## 2026-10-16 — AO stacking fix checked (ADR-0044 amendment 3), plugin snapshots, 64 spp

| Snapshot | scene | Fox as shown | ours rays only | ours as shown |
|---|---|---|---|---|
| 20261016_091541 | Africa grass, bike, rays on, fix live | 1.09 (81 %) | 1.00 (94.1 %) | 0.96 (94.2 %); 10-40 m 0.95 |
| 20261015_234419 | Afghanistan, horse, rays OFF (screen-space GI only) | 0.96 (79 %) | (no ray pass: = Fox) | 1.56 (16 %) |

Read: with the rays the AO now costs 4 % and no accuracy (before: 5-15 % and 15-20 points of the +-25 % share). Without the rays the screen-space GI (strength 6) on top of Fox's ambient overshoots by half.

## 2026-10-16 (2) — today's interior lift, by sky visibility (ADR-0044 A2 step 3)

Plugin snapshot 20261016_091541_ours (rays on, AO fix live). Ratio = our shade after our ambient pass (before AO) / reference (sky + bounce), median, binned by the reference's sky visibility; share of pixels in each bin in brackets.

| sky seen | 70-100 % | 50-70 % | 35-50 % | 20-35 % | 10-20 % | 5-10 % | 2-5 % | < 2 % |
|---|---|---|---|---|---|---|---|---|
| ours / reference | 1.00 (89 %) | 1.11 (5 %) | 1.19 (2 %) | 1.48 (1 %) | 1.97 | 2.74 | 3.89 | 8.50 |
| (0.6 / sky)^0.5 | 1 | 1.02 | 1.20 | 1.49 | 2.07 | 2.93 | 4.14 | 7.7 (at 1 %) |

Read: today's interiors are physical light x about sqrt(0.6 / sky seen); the one-window hut (~0.3 % sky) at ~16x fits the same law. Only one snapshot still has its reference sky visibility (the others' ref_out folders were removed to free disk space on 2026-10-16).

## 2026-10-16 — Strand hair phase 2: the plugin's lit-strand shaders, offline GPU timing

Not in-game: `python tests/hair_strands_gpu_check.py` (runs `tests/emu/hair_strands_emu.cpp`; RTX 4060 Laptop GPU, picked by most dedicated memory). The real phase 2 shaders (`src/shaders/custom/hair_strands.hlsl`) on the plugin's own groom (C++ bake: 60,000 strands, 907,154 points, 847,154 segments, every strand drawn) for Snake's close-up in `materials-frame2406`, 1920x1080, lab sun. GPU timestamp queries, second of two runs (the first includes the driver finishing each shader at its first use: 128 ms in the bounds pass).

| Light | Points | Bounds | Deep opacity (512², 8 slabs) | Strands (lit ribbons) | Skin opacity | Total ms |
|---|---|---|---|---|---|---|
| side | 0.155 | 0.080 | 0.780 | 1.961 | 0.087 | 3.06 |
| back | 0.154 | 0.079 | 0.719 | 1.960 | 0.086 | 3.00 |

Read: 3 ms for the full groom at full-screen close-up; the strand pass is two thirds of it. Not included: the cards' stream-out, the blend into the combine, DLAA. A level of detail by the head's screen size is still needed before the game (target <= 1 ms close-up, <= 0.3 ms in play); performance work comes after the look (human, 2026-10-12).


## 2026-10-16 (3) — lamp bounce in the lantern room (snapshot 20261014_155239_ours, fixed reference, 16 spp)

With the reference's lamp fix (FINDINGS 2026-10-16) the reference sees the lantern (lamp term 0.123) and its bounce (0.013 -> 0.032 mean). Ours / reference overall 16x -> 9.5x. By distance from the lantern (eye-relative [4.57, -0.52, -0.23]):

| from the lantern | reference bounce | ours / reference |
|---|---|---|
| 0-0.5 m | 0.240 | 1.30 |
| 0.5-1 m | 0.028 | 3.50 |
| 1-1.5 m | 0.012 | 6.79 |
| 1.5-2 m | 0.006 | 12.70 |
| 2-5 m | 0.004 | 15.9-16.9 |
| beyond | 0.006 | 12.67 |

Read: our ray bounce of the lantern is near physical next to it; the rest of the room is lifted 13-17x by Fox's probe light carried through AMB_CAP, so the lantern's glow is ~4x the far room where physically it is ~40x (human: "the lamps aren't bouncing any light"). The deliberate interior lift (ADR-0044 A2 step 3) multiplies physical light instead and keeps that contrast; it also multiplies the lamp bounce next to a lamp (to ~3.8 here, above its direct light 2.5): watch for that in the A/B.
