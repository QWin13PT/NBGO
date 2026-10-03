# STATE

Last updated: 2026-10-03

## Current phase

**Phase 4 — grade/tonemap.** LUT+bloom fidelity **near match** (human 2026-10-03). Residual: bright sky ~+7/255, slightly cool. Grade fidelity **VERIFIED** (human 2026-10-03): our pass = Fox, no visible difference. Next: first real grade upgrade on top.

## Game / environment

Exe 1.0.15.4. IHHook on. **Never FOB.**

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
- [ ] Grade upgrade v1 (dither + INI contrast/saturation)
- [ ] TAA / SMAA fallback

## HUMAN ACTION REQUIRED

None. Waiting on human choice: grade upgrade v1 vs TAA/SMAA.

## Next

Recommended: grade upgrade v1 on the matched pass (blue-noise/triangular dither before 8-bit write, INI contrast + saturation default 1.0 = vanilla, keep alpha = luma). Then 4.4 TAA feasibility (ADR-0011: no velocity → SMAA/CMAA2 fallback likely).

**Parked (Phase 4):** quality bloom (ADR-0021). **Parked (Phase 5):** screen-space sun shadows (ADR-0015). **Parked (Phase 9):** Community Shaders–style menu (ADR-0020).
