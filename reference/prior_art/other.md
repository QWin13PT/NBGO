# Other prior art (reference only)

## V Framework (Yazed0071)

- GitHub: https://github.com/Yazed0071/V_Framework
- Wiki: https://mgsvmoddingwiki.github.io/V_Framework/
- Nexus 2486: **no re-upload, no modification of assets without permission** — **reference only**
- DLL + Infinite Heaven Lua module; MinHook into Fox Engine; `version_info.txt` picks address set
- Not graphics. Useful as a pattern for **build-specific address maintenance**

## MGSV DLSS (Nexus, experimental, closed source)

- Do **not** decompile or redistribute
- Docs (as summarized in AGENTS.md): native hooks can see depth/motion; conflicts exist
- Our Extra High field capture found **no** full-res velocity buffer (ADR-0011). Their “motion” claim is unverified here. DLSS/DLAA need that same motion (and usually jitter) that blocked TAA. SMAA remains the planned AA until a capture shows velocity.

## Beyond Ultra Settings (Nexus 1011; TheSleepwalker / frofoo)

- SnakeBite data mod: extra LOD, extra shadow cascade, Extra High replacements
- Does **not** replace D3D11 shaders. Compatible in principle with a shader overlay; Zeta “Advanced Graphics Options” is a known conflict among graphics packs
- We should not duplicate LOD/cascade data work in shaders without measuring

## Northstar shader guide (Titanfall 2 — technique only)

https://docs.northstar.tf/Modding/guides/tools/ShaderModding/

- **Keep:** decompile DXBC with HLSLDecompiler (`cmd_Decompiler.exe -D`), recompile with `fxc /T ps_5_0` (or `vs_5_0`) `/Fo`. Same bytecode DirectX 11 games use. Our compile side is already `tools/validate_hlsl.py`.
- **Ignore:** RSX, repak, MSWUnpacker, shadersets, `.rpak`. That is Titanfall’s asset container. MGSV replacements go through `CreatePixelShader` (hash / swap), not by repacking Fox archives.
- We currently hash bytecode and discard it (`FINDINGS.md`). Decompiling starts only after a local, gitignored bytecode dump exists.

## Extra Extra High / ReShade presets

- Settings or post presets. ReShade vs `d3d11.dll` / DXVK ownership is the conflict, not the look

## Wiki pages to re-open in Phase 2 (not copied here)

- File Structure / File Formats, Hash Wrangling, Export Symbols, Memory Tags
- Ghidra tips / version tracking
- FILTERLUT Texture Guide — 16-tile 3D LUTs, BC7 / A8R8G8B8, stacked per location; grading is **data** as well as a shader
- NVG Filter
- FoxKit: TppLightProbe / PointLight / Spotlight; TppPrimRiverModel / TppWaterBounding / TppTextureLoader
- Unsolved problems: mostly missions/nav/anim — graphics-relevant leftover: how mesh LOD faces trigger
- Links to Useful Github Repos
