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
