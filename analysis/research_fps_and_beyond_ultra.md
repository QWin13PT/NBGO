# Research: uncapped FPS + "Beyond Ultra Settings" (Nexus 1011)

Date: 2026-10-05. Sources are web summaries (Nexus pages return 403 to our fetcher), so everything below is **LIKELY** or **HYPOTHESIS** until tested.

## What Nexus 1011 is

"Beyond Ultra Settings" (TheSleepwalker, frofoo): a **data mod**, installed with SnakeBite. It pushes pseudo-terrain LOD planes further out, adds more distant props, and adds one or two extra sun shadow cascades. Versions: Recommended, Alternative (2 cascades), Extreme (16k shadows). Cost: sun shadows get less defined, a slight hitch when crossing sectors. Not a code mod.

- Relevant to us: it changes the same things our plugin reads (shadow cascades, 8192 atlas, LOD fade). An extra cascade changes the sun shadow layout, which could break our sun-pass hooks (ADR-0027) and contact shadows (Bend). **HYPOTHESIS**, test only after the water test.
- Cannot be "implemented" in our plugin. Our rules forbid shipping/modifying game files (rules 2, 3). Best answer: users install it themselves with SnakeBite. We only need to verify it stays compatible.

## Uncapped FPS: three known routes

| Route | How | Touches exe? | Fit for us |
|---|---|---|---|
| A. Config edit | `TPP_GRAPHICS_CONFIG`: `framerate_control` "Auto" -> "Variable", `vsync` -> "Disable" (Steam guides, Nexus 1485). Reports: game resets it when graphics settings are changed in-game. Reports also say a hard cap near 90-110 fps remains. | No | **Best first step.** Zero code. Your file currently has `Auto` + vsync `Enable` |
| B. MGSVFix (Lyall, ASI, safetyhook, Codeberg) | Pattern-scans and patches in memory; also resolution, LOD distance | In-memory only (no file edit) | Good reference. Same ASI mechanism as our plugin under IHHook. Licence listed in PRIOR_ART as MIT, **confirm in the repo before copying any code** |
| C. PhysFix (Nexus 2635) | Data mod that makes Fox physics run at 120 Hz at any fps | No | The answer if physics breaks above 60. Needs SnakeBite |

Physics: sources conflict. Early reports say no breakage; PhysFix exists because some people see it. **UNVERIFIED** on 1.0.15.4.

Why not our own hook: the swap-chain Present is banned with IHHook (ADR-0007/0008, verified crashes), so sync-interval tricks are out. Frame limiter patching goes through memory patching like MGSVFix, which is allowed under rule 3 only as in-memory, offline.

## Recommendation

1. **Do route A first**, as a test (your file, your call; I did not edit it): set `Variable` and vsync `Disable`, restart. This also unlocks the uncapped measurement our budget gate needs (bench_report.md: ms unmeasured because of the 60 cap; Phase 6.6 gate says "uncapped FPS").
2. If a cap remains or settings reset: read MGSVFix source for how it finds the limiter, port the approach (check licence) as an `[fixes] fps_unlock` toggle in `mgsvcs_core`, ADR first.
3. If physics breaks (ragdolls, vehicles, cutscenes): PhysFix, or add a cap in our own limiter.
4. Add GPU timestamp queries for per-effect ms regardless: more reliable than whole-frame fps.
5. Beyond Ultra: later, A/B with our sun/contact shadows. Add to Phase 5 open items.

## Risks

- Water FFT, field and shallow-water solver use measured dt (clamped to 0.1 / 0.05 s) in `mgsvcs_water.h` (~L1182-1219), not a fixed 1/60. **VERIFIED by code read.** Behaviour at 120+ fps (very small dt in the solver) is untested.
- DLAA is paused; unlocking fps interacts with TAA history length. Low priority.
