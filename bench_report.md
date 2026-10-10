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
