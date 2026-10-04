# Bench report

Measured numbers only (AGENTS §11). GPU: RTX 4060 Laptop, 2560×1440.

## 2026-10-04 — Phase 4 effects (human, Steam FPS counter, Angola free roam)

| Setup | FPS |
|---|---|
| All ours ON (GTAO, grade v1, tonemap copy, SMAA) | 60 (stable, frame-capped) |
| All Fox original (F8, F10, F5, F11→Fox) | 60 (stable, frame-capped) |

Verdict: no visible cost **at a 60 FPS cap**. Per-effect milliseconds are **not measured** (the cap hides headroom), so no budget claim. To measure: uncap FPS (in-game or MGSVFix) or add GPU timestamp queries.

