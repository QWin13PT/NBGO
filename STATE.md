# STATE

Last updated: 2026-10-03

## Current phase

**Phase 4 — grade/tonemap.** LUT+bloom fidelity **near match** (human 2026-10-03). Residual: bright sky ~+7/255, slightly cool. Fox grade order **VERIFIED** from disassembly; probe rewritten to match exactly. Awaiting F10 A/B.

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
- [ ] Grade LUT+bloom fidelity (F10 nearly matches vanilla)
- [ ] TAA / SMAA fallback

## HUMAN ACTION REQUIRED

Deploy, F10 A/B on the cliff spot. `GRADE ON` should be indistinguishable from `GRADE OFF`.

## Next

If identical: fidelity gate passed → small colour tweak on top (contrast/saturation, INI) or TAA/SMAA. If not: compare `m_renderBuffer.zw` vs our GetDimensions pixel size.

**Parked (Phase 4):** quality bloom (ADR-0021). **Parked (Phase 5):** screen-space sun shadows (ADR-0015). **Parked (Phase 9):** Community Shaders–style menu (ADR-0020).
