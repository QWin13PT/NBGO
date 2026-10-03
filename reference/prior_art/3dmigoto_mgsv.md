# DarkStarSword / Helix Mod — MGSV_TPP 3DMigoto fix

- Repo: https://github.com/DarkStarSword/3d-fixes (MGSV_TPP folder)
- Write-up: https://helixmod.blogspot.com/2016/01/metal-gear-solid-v-phantom-pain.html
- Tool: 3DMigoto (https://github.com/bo3b/3Dmigoto) — **GPLv3** for the tool source. Game-fix shaders are **not** covered by that license (COPYING.txt); they are modified game shaders. **Do not copy those shaders into this repo.**

## What it proved (2016)

- 3DMigoto can run on MGSV.
- `d3dx.ini` in that fix sets `hook=recommended` with the comment **“Used in MGSV”** — hooking mode instead of (or in addition to) wrapping `d3d11.dll`. This is our Route **A2** HYPOTHESIS: hooking mode might dodge the wrapper-shaped hook check. Test; do not assume.
- Also sets `load_library_redirect=2`.
- Visual work was stereo-3D: shadows, specular, reflections, haze, heat distortion, red-dot sight, throw arc. Shader **hashes are from a 2016-era build — do not trust on 1.0.15.4.**

## Reuse

- Ideas and pass names only. Re-dump hashes on our exe.
- INI knobs (`hook=`, hunting, frame analysis) — consult 3DMigoto’s own `d3dx.ini` in `/reference` later; do not invent directives.

## Risks

- GPLv3 if we **ship** 3DMigoto as our product (copyleft). Using it as a Phase 1 test tool is fine.
- Replacing `d3d11.dll` is exactly what `CheckModuleHook` is written to notice (wiki).
- Old 3DMigoto 1.2.x vs current releases: behaviour may differ.
- Helix notes exclusive fullscreen; Steam overlay / windowed may differ.
