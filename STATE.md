# STATE

Last updated: 2026-10-03

## Current phase

**Phase 4 — grade/tonemap.** LUT+bloom fidelity **near match** (human 2026-10-03). Residual: bright sky ~+7/255, slightly cool. Grade fidelity **VERIFIED** (human 2026-10-03): our pass = Fox, no visible difference. Grade v1 **VERIFIED** (subtle). Tonemap curves found in combine permutations; alpha = sqrt(L/32) VERIFIED. Open: which permutation is live in free roam.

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
- [ ] Identify live combine permutation in free roam
- [ ] Tonemap ADR (route A curve edit vs B alpha-luminance recovery)
- [x] DLSS mod source reviewed; velocity/FXAA hashes VERIFIED created (2026-10-03)
- [x] DLAA (a) observe: velocity + FXAA run 1/frame, deferred, 2560×1440 (human 2026-10-03)
- [x] DLAA (b) velocity debug view (F7) — objects light up (human 2026-10-03)
- [x] DLAA (c) cPSScene rows decoded; rt0 = full motion (human 2026-10-03)
- [x] DLAA (f-lite) runs: NGX after FXAA, rt0 motion, no jitter (human 2026-10-03)
- [x] DLAA still-camera trails: dead zone → much better (human 2026-10-04)
- [x] DLAA input = FXAA t0: sharper, now *too* sharp (human 2026-10-04) → needs jitter
- [x] DLAA (d) jitter v1 (global upload patch): hung before menu (human 2026-10-04)
- [x] DLAA (d) jitter v2: loads fine, static world stable; objects vibrate (human 2026-10-04)
- [ ] Jitter v2 + float object velocity #6 — deployed, awaiting test
- [x] DLAA (e) float camera motion runs (log 2026-10-04); Snake still smears slightly
- [x] DLAA object_bias: 1 = shimmer on Snake (human 2026-10-04); stopgap only, default 0.5
- [x] Velocity textures = creation #6 (t3) / #7 (rt0), stable over 2 launches
- [x] Float velocity #6+#7 (all sizes): hung on level load (human 2026-10-04)
- [x] Float velocity #6 only, width ≥ 1024: loads fine (human 2026-10-04); face still jittery
- [ ] Foliage dots under DLAA: read Fox foliage PS, confirm dither (HYPOTHESIS)
- [ ] (parked) float object velocity: re-target Fox's t3 writers

## HUMAN ACTION REQUIRED

Deployed 2026-10-03 (combine census + DLAA observe in one build). Motion Blur On, Post Processing High+. Play ~2 min each: free-roam day, a building interior, (optional) night or Mother Base. Note rough clock time of each change. Copy `mgsvcs_core.log` and new `mgsvcs_asm_*.txt` to `analysis/raw/`.

## Next

Census build ready (`log_combine`, 5 s bind counts per combine hash). Read log → map live hash to curve. Then write the tonemap ADR: replace the live curve (we have its maths) vs recover highlights from alpha. Then 4.4 TAA/SMAA.

**Parked (Phase 4):** quality bloom (ADR-0021). **Parked (Phase 5):** screen-space sun shadows (ADR-0015). **Parked (Phase 9):** Community Shaders–style menu (ADR-0020).
