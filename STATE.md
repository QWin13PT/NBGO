# STATE

Last updated: 2026-10-04

## Current phase

**Phase 4.** DLAA **paused** (ADR-0024 amendment). Tonemap combine copy merged (ADR-0025, F11), awaiting fidelity test. SMAA 1x **VERIFIED** (F5). Tonemap copy fidelity **VERIFIED**. Debug view now also draws Fox's curve params (T, T+b, a·b²) as bars top-right. Awaiting debug screenshot.

## Game / environment

Exe 1.0.15.4. IHHook on. **Never FOB.** GPU: **RTX 4060 Laptop** (human 2026-10-03) — DLSS SR/DLAA capable.

## Checklist

- [x] GTAO v1 working (human 2026-10-03)
- [x] Bloom composite probe (F9) — swap ran, sun unchanged
- [x] Bloom grade `inBloom` probe (F9, loud glow map)
- [x] Bloom generate dump (14480/14611)
- [x] Status HUD (blit corner text)
- [x] Bloom extract kill (F9)
- [x] Quality bloom — **shelved** ADR-0021 (did not beat Fox)
- [x] Grade skip-LUT probe (F10)
- [x] Grade HUD label (human 2026-10-03)
- [x] Grade skip-LUT + keep bloom mix (F10)
- [x] Grade LUT+bloom fidelity (human 2026-10-03: identical)
- [x] Grade upgrade v1 (human 2026-10-03: subtle, looks good)
- [x] Tonemap recon: combine permutations + curves (Hable, TppTonemap, none)
- [x] Identify live combine permutation in free roam (`b94d…` DR_VolFog_TppTonemap)
- [x] Tonemap ADR-0025 (route A, vanilla-exact copy first)
- [x] Tonemap fidelity: F11 A/B identical (human 2026-10-04, log confirms ours loaded)
- [ ] Tonemap debug view: where the shoulder applies, is the sky from the combine?
- [x] SMAA 1x built (ADR-0026, F5)
- [x] SMAA in-game A/B vs Fox FXAA (human 2026-10-04: works)
- [x] DLSS mod source reviewed; velocity/FXAA hashes VERIFIED created (2026-10-03)
- [x] DLAA (a) observe: velocity + FXAA run 1/frame, deferred, 2560×1440 (human 2026-10-03)
- [x] DLAA (b) velocity debug view (F7) — objects light up (human 2026-10-03)
- [x] DLAA (c) cPSScene rows decoded; rt0 = full motion (human 2026-10-03)
- [x] DLAA (f-lite) runs: NGX after FXAA, rt0 motion, no jitter (human 2026-10-03)
- [x] DLAA still-camera trails: dead zone → much better (human 2026-10-04)
- [x] DLAA input = FXAA t0: sharper, now *too* sharp (human 2026-10-04) → needs jitter
- [x] DLAA (d) jitter v1 (global upload patch): hung before menu (human 2026-10-04)
- [x] DLAA (d) jitter v2: loads fine, static world stable; objects vibrate (human 2026-10-04)
- [x] Jitter v2 + float object velocity #6: Snake still jitters (human 2026-10-04) → **DLAA paused**
- [x] DLAA (e) float camera motion runs (log 2026-10-04); Snake still smears slightly
- [x] DLAA object_bias: 1 = shimmer on Snake (human 2026-10-04); stopgap only, default 0.5
- [x] Velocity textures = creation #6 (t3) / #7 (rt0), stable over 2 launches
- [x] Float velocity #6+#7 (all sizes): hung on level load (human 2026-10-04)
- [x] Float velocity #6 only, width ≥ 1024: loads fine (human 2026-10-04); face still jittery
- [ ] Foliage dots under DLAA: read Fox foliage PS, confirm dither (HYPOTHESIS)
- [ ] (parked) float object velocity: re-target Fox's t3 writers

## HUMAN ACTION REQUIRED

Deploy. Sunny cliff with sky: F11 to debug view (alert beep), one screenshot (bars top-right must be visible). Optional second: a shaded/indoor spot.

## Next

If SMAA good: Phase 4 gate review (toggles, budgets, LEARNING.md). Tonemap options (hue, debug) once F11 fidelity passes.

**Parked (Phase 4.4):** DLAA (ADR-0024 amendment 2026-10-04). **Parked (Phase 4):** quality bloom (ADR-0021). **Parked (Phase 5):** screen-space sun shadows (ADR-0015). **Parked (Phase 9):** Community Shaders–style menu (ADR-0020).
