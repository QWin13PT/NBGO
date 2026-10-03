# Courrèges graphics study and ReShade fork

## Article (hypothesis list until Phase 2)

https://www.adriancourreges.com/blog/2017/12/15/mgs-v-graphics-study/

PC, max settings, **one prologue hospital frame**, 2017. Also based on GDC 2013 “Photorealism Through the Eyes of a FOX”. Condensed in `AGENTS.md` Appendix A. **Re-verify on 1.0.15.4.**

Extra technical note from the ReShade fork README (not in Appendix A): the game records with **D3D11 command lists / deferred contexts**, so `OMGetRenderTargets()` on the immediate context is not trustworthy. State must be tracked. This matters for any custom hook (Route C) and for 3DMigoto.

## ReShade fork `acourreges/reshade` branch `mgsv_tpp`

- https://github.com/acourreges/reshade (default branch `mgsv_tpp`)
- License: **BSD 3-clause** (README)
- Based on ReShade **0.10.0** hooking that the author says was compatible then
- Installs as **`dxgi.dll`**, recommended game **1.10**, 1280×720 windowed — **not our 1.0.15.4**
- Dumps RTs, DXBC, toggles draws. Analysis tool, not a shippable base
- Reuse: study how it attached; rewrite if we need dump helpers. Do not drop this 2017 `dxgi.dll` on the 1.15 exe and expect it to work

Modern ReShade-on-MGSV community recipe (Nexus comments / Reddit, unverified here): **DXVK 1.8.1 in the game folder + ReShade 4.9.1 Vulkan-global**, not a `d3d11.dll` in the game dir. That is also Route D’s DXVK fallback. HYPOTHESIS until we try it.
