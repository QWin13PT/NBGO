# STATE

Last updated: 2026-10-03

## Current phase

**Phase 4 — grade/tonemap.** LUT+bloom fidelity **near match** (human 2026-10-03). Residual: bright sky ~+7/255, slightly cool. Grade fidelity **VERIFIED** (human 2026-10-03): our pass = Fox, no visible difference. Grade v1 built (ADR-0023): contrast 1.05, saturation 1.10, dither. Combine/tonemap asm dump armed.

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

(1) Grade v1 opinion + F10 pair (not received yet). (2) Deploy the rebuilt dumper, launch to free roam, copy new `mgsvcs_asm_*.txt` (combine permutations) to `analysis/raw/`.

## Next

Tune grade v1 from human feedback. Read combine asm: find the tonemap curve and the alpha = sqrt(L/32) write (LIKELY), count Tonemap permutations, decide route A (edit curve) vs C (16-bit buffers) in an ADR. Then 4.4 TAA/SMAA.

**Parked (Phase 4):** quality bloom (ADR-0021). **Parked (Phase 5):** screen-space sun shadows (ADR-0015). **Parked (Phase 9):** Community Shaders–style menu (ADR-0020).
