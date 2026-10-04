# STATE

Last updated: 2026-10-04

## Current phase

**Phase 5 — lighting recon** (Phase 4 gate check folded into the same launch). Survey of other mods: `reference/prior_art/graphics_mods_survey.md`. Plan: recon → contact shadows (Bend SSS, Apache-2.0) → skin SSS + specular occlusion in combine → SSGI.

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
- [x] Tonemap debug view: shoulder only on small highlights; sky drawn after combine (human 2026-10-04)
- [ ] Phase 4 gate: toggles/UI/cutscene check, frame-time budget, LEARNING.md (in recon launch)
- [ ] Phase 5 recon: G-buffer / shadow / light-buffer shaders dumped + census; BRDF, sun light, tiled vs per-light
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

Deploy recon build. Free roam day ~2 min, interior ~1 min, one cutscene, iDroid/pause. FPS all-on vs all-off (F8, F10, F11×?, F5). Copy new `mgsvcs_asm_*.txt` to `analysis/raw/`.

## Next

Read lighting dumps: BRDF, sun/shadow pass, roughness/material-ID layout, sun direction source. ADR for contact-shadow hook point. Close Phase 4 gate with human FPS/cutscene result + LEARNING.md.

**Parked (Phase 4.4):** DLAA (ADR-0024 amendment 2026-10-04). **Parked (Phase 4):** quality bloom (ADR-0021). **Parked (Phase 5):** screen-space sun shadows (ADR-0015). **Parked (Phase 9):** Community Shaders–style menu (ADR-0020).
