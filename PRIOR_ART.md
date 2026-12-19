# PRIOR_ART

License + build + reuse + risk. Ideas we rewrite ourselves unless the license clearly allows copying. No game assets in git.

Wiki index: [mgsvmoddingwiki.github.io](https://mgsvmoddingwiki.github.io/). Notes: `reference/prior_art/`.

| Item | License | Last-tested build | What it does | Reuse? | Risks |
|---|---|---|---|---|---|
| MGSV Modding Wiki — [Attaching graphics debuggers](https://mgsvmoddingwiki.github.io/Attaching_graphics_debuggers/) | wiki text | documents 1.0.15.3 / 1.0.15.4 EN+JP | `CheckModuleHook` on `d3d11.dll`; signatures + jump patch | **Follow the page.** Offsets copied into `reference/prior_art/wiki_hook_check.md`. Our English 1.0.15.4 exe **matches** table file `0x2B90AB` / `75 2D` | Wiki page mixes a 2-byte and a 6-byte recipe. Old file `0x2BA642` does **not** match this exe |
| Wiki — [IHHook](https://mgsvmoddingwiki.github.io/IHHook/), Ghidra, File Formats, FILTERLUT, FoxKit lights/water, Unsolved problems, useful repos | wiki | mixed | Data layout, LUT grading, probes, water entities | Notes only; open in Phase 2 | — |
| DarkStarSword `3d-fixes` / Helix MGSV_TPP | 3DMigoto **GPLv3**; fix shaders are **not** 3DMigoto-licensed | 2016-era + 3DMigoto 1.2.50 | `hook=recommended`, stereo fixes (shadows, specular, haze, heat) | Ideas + INI knobs. **Do not copy ShaderFixes.** Re-hash on 1.0.15.4 | Wrapper vs check; old hashes; GPL if we ship 3DMigoto |
| 3DMigoto (bo3b) | GPLv3 | current releases untested here | Hash hunt, dump, replace, frame analysis | Test tool for Route A/A2/B | Owns `d3d11.dll` unless hooking mode works |
| IHHook TinManTex / kapuragu | **MIT** | wiki lists exe 1.0.15.3 | `dinput8.dll` proxy, MinHook Present, ImGui | Study runtime D3D hook (Route C). Rewrite graphics | Fights `d3d11.dll` in folder; our exe is 1.0.15.4 |
| MGSVFix (Lyall / Codeberg) | MIT (confirm LICENSE before copy) | TPP + GZ | ASI: FPS, resolution, ultrawide, LOD | safetyhook + ASI pattern | `winmm`/`dinput8` ownership |
| Ultimate ASI Loader (ThirteenAG) | (see repo LICENSE) | n/a | Proxy names load `*.asi` | Route B chaining | One owner per DLL name; Steam overlay |
| V Framework (Yazed0071, Nexus 2486) | Nexus: no re-upload / no asset reuse without permission | IH + version_info.txt | Lua↔exe MinHook bridge | Reference only | Nexus permissions |
| MGSV DLSS (Nexus 2615, brianjohnotten, v0.8 2026-10-01) | Author's own integration code **0BSD** (page, checked 2026-10-03), full source in the separate **Developer package** (0.78; notes `reference/prior_art/mgsv_dlss_2615.md`). NVIDIA SR/FG runtimes 310.9.1.0 under NVIDIA terms. Neural DLL is a separate community download with unclear redistribution rights. MinHook/HDE notices | tested on exe 1.0.15.4, RTX 4070 SUPER; 1080p/1440p/4K SDR | ASI via Ultimate ASI Loader 9.7.0 (`winmm.dll`), native hooks. DLSS SR/DLAA, 2x FG (VSync path), neural pass before upscale, F10 menu | Original code may be copied (0BSD); NVIDIA SDK/MinHook keep their own terms. Use the source; **do not decompile** the binaries | Owns `winmm.dll`; may conflict with our IHHook plugin hooks; RTX only |
| Beyond Ultra Settings (Nexus 1011) | author assets; SnakeBite | Extra High data | LOD, extra shadow cascade | Compatibility; do not duplicate blindly | Zeta graphics options conflict |
| IGCS MGS5 camera (Otis_Inf / Frans Bouma, [GitHub](https://github.com/FransBouma/InjectableGenericCameraSystem) `Cameras/MGS5`) | **BSD-2** (keep notice) | 1.0.12+; patterns re-checked on 1.0.15.4 (`tools/aob_scan.py`: 12/12 unique, 4 adjusted) | Injected camera: byte-pattern hooks for camera, FOV, pause, game speed, Fox DOF, weather, time of day | **Ported** (ADR-0045, `src/plugin/mgsvcs_photo.h`): patterns, struct offsets, stub logic; our own emitter and menu. Not its Present-hook overlay | Its overlay uses a Present hook: crashes with IHHook (ADR-0007/0008) |
| CinematicDOF (Otis_Inf / Frans Bouma, [OtisFX](https://github.com/FransBouma/OtisFX) `Shaders/CinematicDOF.fx` v1.2.10) | **BSD-2** in the file header (repo LICENSE says MIT; keep the file notice) | ReShade 3+, any game (LDR backbuffer) | Scatter-as-gather DOF for screenshots: thin lens, near / far planes with tiles, LDR <-> HDR highlights, anamorphic bokeh, shapes | **Ported** (ADR-0055 am. 1, `src/shaders/custom/photo_cdof.hlsl`) with notice; depth, CoC units, shapes and HDR source adapted | — |
| pt-pc (LoreanXavier, [GitHub](https://github.com/LoreanXavier/pt-pc)) | **MIT** (port code only) | P.T. PS4 files | Native P.T. port; documents Fox UI formats (FFNT, UIF, UILB, UIA, UIGB) in `docs/formats/ui.md`; photo mode | **Format notes used** for `mgsvcs_ffnt.h` (MGSV FFNT identical; UIF version 0x0202 vs 0x0102). Photo panel = feature list | — |
| TPP first-person mods: mxmstr Custom Camera Script (Nexus 237) -> guibillyboy / Real_Mindmaster -> LilTOJustice Immersive First Person (Nexus 1939, 2024) | Nexus: modify / reuse with credit (1939: open, credit the chain) | IH module; Lua only | Around camera in manual mode (`Player.SetAroundCameraManualModeParams`), distance ~0, hand-tuned per stance | **Reference only** (ADR-0076): their open problems (dithered arms / weapon, CQC lag, no heli flag) = our checklist. Nothing copied | Not a head camera; no aim integration |
| V_Framework (Yazed0071) source + IHHook (kapuragu) address tables | **MIT** both | V_Framework day3900 / IHHook 1.0.15.4 EN (spot-checked on our exe) | Named exe functions; model bone layout + bone-world function (V_Framework HeadMotion.cpp) | **Names / offsets used** in recon (`analysis/fps_recon.md` §8), credit kept; no code copied yet | Their tables may lag game patches: verify each address in Ghidra |
| ReShade presets / DXVK+ReShade recipes | ReShade license; DXVK MIT-like | mixed; often not 1.0.15.4 | Post FX | Comparison only | `d3d11`/`dxgi` vs hook check |
| Courrèges 2017 study | article (do not scrape assets) | 2017 PC max, prologue | Frame-order hypotheses — Appendix A | Hypothesis list until Phase 2 | Build/settings differ |
| CGWORLD 2015-10 MGSV special (Chinese translation on cnblogs) | magazine; do not copy the text | 2015, all platforms; PC Extra High described | Fox shading intent: Blinn-Phong specular, material ID, probes, exposure, water, Extra High | Notes in `reference/prior_art/cgworld_2015.md`. HYPOTHESIS until a dump | Translation; not our 1.0.15.4 capture |
| Dear ImGui (ocornut/imgui) v1.92.9, commit `01380c57` | **MIT** | n/a (library) | Immediate-mode menu UI; Win32 + DX11 backends | **Linked into our plugin** (ADR-0028), fetched by `tools/fetch_imgui.py`, unmodified; keep LICENSE with any release | Second ImGui next to IHHook's (separate DLL, separate context) |
| YouTube MGSV GPU frame breakdown (`aB5qxp6SPPQ`, transcript 2026-10-04) | video; notes only | PC, build/settings unknown | Frame walk-through: Bayer 8×8 dither, two AO passes (LIAO + AO), probe→SH-occlusion→sky indirect with depth-only upsample, front-face-culled shadows, skin SSS blurs, stencil motion bits | `reference/prior_art/gpu_breakdown_video_aB5qxp6SPPQ.md`. LIKELY where it matches our logs, else HYPOTHESIS | Opinionated commentary; unknown build |
| Courrèges `acourreges/reshade` `mgsv_tpp` | **BSD-3-Clause** | recommended **1.10**, `dxgi.dll` | RT/shader dump, deferred-context tracking | Study approach; rewrite | Wrong game version |

## Injection map (for Gate P / 1B)

```text
Steam overlay
    -> mgsvtpp.exe
        -> CheckModuleHook on d3d11.dll   (wiki; signature VERIFIED on this exe)
        -> D3D11 device / deferred contexts / command lists  (Courrèges fork README)

Route A:  3DMigoto as d3d11.dll          needs check bypass (patched copy unless A2 works)
Route A2: 3DMigoto hook=recommended      HYPOTHESIS; DarkStarSword used this
Route B:  ASI loader proxy + chained DLL one name per proxy; ReShade/IHHook/3DMigoto fight
Route C:  our ASI/dinput8 + MinHook      preferred for shipping; runtime bypass if check still trips
Route D:  RenderDoc (analysis only)      wiki: native needs the check ignored; DXVK+RenderDoc is fallback
```

Vanilla install on this machine: **no** IH, IHHook, ReShade, or 3DMigoto (human 2026-10-02).
