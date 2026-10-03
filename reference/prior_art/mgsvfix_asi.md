# MGSVFix (Lyall) and Ultimate ASI Loader

## MGSVFix

- Active: https://codeberg.org/Lyall/MGSVFix (GitHub mirror archived)
- License (GitHub copy): **MIT** (ShizCalev mirror listed MIT; confirm LICENSE file before copying code)
- ASI plugin: skip logos, unlock FPS/resolution, ultrawide HUD/effects, LOD tweaks
- Hooks via **safetyhook**. Loaded by **Ultimate ASI Loader** (credits). Linux/Proton hint uses `winmm=n,b` — the loader is often named `winmm.dll` in that zip, not `d3d11.dll`

Reuse: how an ASI finds and patches code with signatures/safetyhook. Not a graphics overhaul. Do not duplicate ultrawide work unless we need it in Phase 8.

## Ultimate ASI Loader (ThirteenAG)

- https://github.com/ThirteenAG/Ultimate-ASI-Loader
- Proxy DLL that loads `*.asi` from the game folder (and often `scripts/` / `plugins/`).
- Common export names: `dinput8`, `winmm`, `dsound`, `version`, `d3d11`, … Only **one** tool can own a given proxy filename.
- Steam’s own overlay/`gameoverlayrenderer` plus a `d3d11` proxy is a known conflict class. Prefer `dinput8` or `winmm` for Route B unless a test says otherwise.

## Route B sketch

Chain: ASI loader (`dinput8` or `winmm`) → our ASI and/or 3DMigoto renamed. 3DMigoto still needs a D3D11 hook somehow; chaining is messy. Record conflicts instead of guessing.
