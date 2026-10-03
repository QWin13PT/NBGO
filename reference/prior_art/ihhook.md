# IHHook (TinManTex, kapuragu fork)

- Wiki: https://mgsvmoddingwiki.github.io/IHHook/
- Source (upstream): https://github.com/TinManTex/IHHook — **MIT**
- Fork (addresses, 2026): https://github.com/kapuragu/IHHook (r22 noted 2026-06-14)
- Nexus: metalgearsolidvtpp/mods/1226
- Loads as: **`dinput8.dll` proxy** (not `d3d11.dll`)
- Wiki requirements (page as fetched): older text listed 1.0.15.3. **IHHook r25 Readme: title 1.15, exe 1.0.15.4**, Infinite Heaven r265, VC++ x64 redist.

## What it does (from README + IHHook.cpp)

- ImGui menu for Infinite Heaven.
- Lua C API into the game’s embedded Lua.
- spdlog, named pipes, hash logging, some input hooks.
- `CreateD3DHook()`: MinHook on D3D11 **Present / ResizeBuffers** (dummy-device vtable scrape). MessageBox if hook fails; specially warns about an unknown `d3d11.dll` in the game folder.

## Reuse

- Pattern: `dinput8` proxy + MinHook Present hook + ImGui. License allows study and (with attribution) reuse of MIT code. We still write our own graphics layer.
- Ghidra address-export scripts: useful later for Route C, not for shaders.

## Risks

- Owns `dinput8.dll`. MGSVFix / Ultimate ASI Loader may want the same proxy name.
- Conflicts with any tool that drops `d3d11.dll` next to the exe.
- Wiki listed exe 1.0.15.3; we are 1.0.15.4.
- Does not, in the sources reviewed, patch `CheckModuleHook`. HYPOTHESIS: Present-only hooks can work without the wiki exe patch; replacing `d3d11.dll` cannot.

## This machine

Vanilla Steam at Gate P. Human downloaded Nexus 1226 **IHHook r25** (2026-09-21). Package is SnakeBite `.mgsv` containing `GameDir/dinput8.dll` only (no `d3d11.dll`). Readme targets **exe 1.0.15.4** and lists **“Patched dx11 anti-hook measures”** (runtime, not an exe hex edit). Deployed via `deploy.py` 2026-10-02.

**Load VERIFIED** on unpatched 1.0.15.4: `Hooked D3D11`, ImGui, and later `Successfully loaded plugin 'mgsvcs_core.asi'` (`analysis/frames/ihhook_r25_probe.md`, `analysis/frames/mgsvcs_core_asi_load.md`). Do not install Infinite Heaven; do not put `d3d11.dll` in the game root.
