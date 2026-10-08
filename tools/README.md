# tools

| Script | What it does |
|---|---|
| `deploy.py` | Copy `dist/` into the game folder. `--rollback`, `--dry-run`, `--prepare-test`, `--init-config`, `--status` |
| `validate_hlsl.py` | Compile every `src/shaders/**/*.hlsl` with `fxc` (SM 5.0, `/WX`) |
| `build_plugin.bat` | Compile `src/plugin/mgsvcs_core.cpp` to `dist/plugins/mgsvcs_core.asi` (needs MSVC) |
| `rdc_export_frame.py` | Run in RenderDoc Python Scripting: dump action tree + textures + all Dispatch bindings to `analysis/frames/rdc_frame_export.txt` |
| `rdc_dump_draws.py` | Same UI: dump listed draws (vertex count, PS hash, SRV names). Tonemap dump: `rdc_draw_dump.txt`. AO/LUT dump: `rdc_draw_dump_ao_lut.txt`. |
| `rdc_dump_bloom.py` | Same UI or headless: 480×270 `inBloom` chain (14480–14611) → `analysis/frames/rdc_dump_bloom.txt` |
| `rdc_dump_taa_depth.py` | Same UI: Colour Pass #10 + copies + depth min/max/pixels + first cPSScene floats → `analysis/frames/rdc_taa_depth.txt` |
| `rdc_resource_usage.py` | Every event that writes / reads one texture (id from `TEX <id>` in an export's scene.txt), e.g. who renders into the sun shadow atlas and when. Headless like `rdc_find_water.py`, with `MGSVCS_RES=<id>` → `analysis/frames/rdc_usage_<capture>.txt` |
| `rdc_find_water.py` | Water recon: lists every full-res draw after the combine (VS/PS hash, textures, score) + cbuffer floats for top candidates → `analysis/frames/rdc_water_<capture>.txt`. Headless: `set MGSVCS_RDC=captures\inbox\<file>.rdc` and `set MGSVCS_RDC_QUIT=1`, then `qrenderdoc.exe --py tools\rdc_find_water.py` |
| `rdc_find_sky.py` | Sky recon (Phase 6.0): same scan as the water one, but scores far-plane depth tests (reversed-Z sky = depth 0), quads/domes and noise-size textures → `analysis/frames/rdc_sky_<capture>.txt`. Same headless usage. |
| `rdc_find_terrain.py` | Terrain recon (river v3): groups every main-depth draw by VS/PS and prints vertex-stage textures (a height texture shows here), vertex layout and sizes → `analysis/frames/rdc_terrain_<capture>.txt`. Same headless usage as `rdc_find_water.py` |
| `terrain_height.py` | Reference port of Fox's terrain height lookup (`NewTerrain_Depth_vs`: tile table + R16 atlas) from a `rdc_export_draws.py` export of one terrain draw; `--at X Z` prints a height, `--verify` compares with an unprojected depth buffer (FINDINGS "River v3 recon": 82 % within 10 cm) |
| `rdc_dump_dispatches.py` | Smaller dump of the five compute dispatches only |
| `hooks/pre-commit.py` | Block dumps, binaries, and files over 1 MB |
| `hooks/install_hooks.py` | Install the pre-commit hook into `.git/hooks` |

Planned in later phases: `parse_frameanalysis.py`, `decompile_catalog.py`, `hash_index.py`, `bench_report.py`, `diff_captures.py`.
| `rdc_scene_census.py` | Which VS/PS pairs draw into the main depth before the combine, their RT formats and cbuffers; optionally writes VS bytecode to `MGSVCS_VS_DIR` (scratch, never the repo) so the plugin's jitter classifier can be run on it. Headless like `rdc_find_water.py` (~5 min per capture) → `analysis/frames/rdc_scene_census_<capture>.txt` |
| `rdc_dump_shader_bytes.py` | Raw DXBC of every stage bound at `MGSVCS_EIDS` into `MGSVCS_OUT` (scratch). Use when `rdc_dump_shader_asm.py` crashes on non-UTF-8 source comments: disassemble yourself with `D3DDisassemble(..., D3D_DISASM_DISABLE_DEBUG_INFO)`. |
| `hang_stacks.py` | Game frozen? Leave it running and run this: dumps `mgsvtpp.exe` with Windows' own `comsvcs.dll MiniDump`, prints every thread's `module+offset` frames (`mgsvcs_core.asi` marked). Also parses an existing `.dmp`. Note: every exit of this exe+IHHook setup writes an `msvcr110.dll+0x740c4` fast-fail dump in `%LOCALAPPDATA%\CrashDumps` (identical in all 10 dumps of 2026-10-06, DLAA off too): that is the normal quit path, not a crash. |
