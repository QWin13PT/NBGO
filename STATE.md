# STATE

Last updated: 2026-10-03

## Current phase

**Phase 4 — grade/tonemap.** Keep-bloom mix **VERIFIED** (arm glow back; sky still clipped). Next: Fox LUT + bloom add — F10 should nearly match vanilla.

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

Deploy the LUT+bloom fidelity probe. F10 A/B: `GRADE ON` should look **almost like** `GRADE OFF` (Fox). If they match, we can start a real colour upgrade on top.

## Next

If fidelity matches: ship a small contrast/saturation tweak, or move to TAA/SMAA. If not: LUT layout or bloom mix is wrong — check log for grade bind slots.

**Parked (Phase 4):** quality bloom (ADR-0021). **Parked (Phase 5):** screen-space sun shadows (ADR-0015). **Parked (Phase 9):** Community Shaders–style menu (ADR-0020).
