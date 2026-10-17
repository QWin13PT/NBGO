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
| `rdc_find_clouds.py` | Cloud recon (atmosphere stage 5, C0): every draw whose PS reads a cloud-named texture (`g_CloudTexture`, `inCloudTexture`, `inPotentialTexture`...), bindings + cbuffers, who writes each texture, stats; PNGs + writer disassembly into `analysis/raw/` (gitignored) → `analysis/frames/rdc_clouds_<capture>.txt`. Same headless usage as `rdc_find_water.py`; prints progress to `<out>.progress` |
| `rdc_find_post.py` | Post-chain recon (film look, ADR-0047): finds the grade (PS reads `inColorLUT` + `inBloom`) and FILTERLUT pack, saves their inputs / output (raw + PNG, into gitignored `analysis/raw/`) and lists every draw after the grade (AA, HUD, blit) → `analysis/frames/rdc_post_<capture>.txt`. Same headless usage as `rdc_find_water.py` |
| `rdc_find_dof.py` | DOF recon: whole-frame pass order (runs of the same PS/CS, source names), Fox's 8 DOF draws in detail (inputs, outputs, write mask, `localParam` rows, copies between them), PNG/bin of each DOF output + the blend's sharp input into gitignored `analysis/raw/`, DXBC blobs + disassembly into `analysis/raw/dof_src/` → `analysis/frames/rdc_dof_<capture>.txt`. Same headless usage as `rdc_find_water.py` |
| `dxbc_source.py` | `python tools/dxbc_source.py <blob.dxbc>...` → `<blob>.hlsl`: Fox's HLSL text from the SDBG debug chunk (cp932; RenderDoc's own source accessor fails on the Shift-JIS comments) |
| `film_model.py` | Film look reference (ADR-0047): 5247-style negative → measured Kodak 2383 print → projection, numpy. `build_lut()` makes the 3D LUT the game will bake; run directly for a grey-scale printout. Data: `tools/data/film/` (digitized Kodak H-1-2383) |
| `film_data_to_h.py` | Regenerates `src/plugin/mgsvcs_film_data.h` (the plugin's copy of the Kodak 2383 tables) from `tools/data/film/*.csv` |
| `rdc_find_terrain.py` | Terrain recon (river v3): groups every main-depth draw by VS/PS and prints vertex-stage textures (a height texture shows here), vertex layout and sizes → `analysis/frames/rdc_terrain_<capture>.txt`. Same headless usage as `rdc_find_water.py` |
| `terrain_height.py` | Reference port of Fox's terrain height lookup (`NewTerrain_Depth_vs`: tile table + R16 atlas) from a `rdc_export_draws.py` export of one terrain draw; `--at X Z` prints a height, `--verify` compares with an unprojected depth buffer (FINDINGS "River v3 recon": 82 % within 10 cm) |
| `rdc_dump_dispatches.py` | Smaller dump of the five compute dispatches only |
| `verify_lua_addresses.py` | Static check of a Lua 5.1 C API address table (IHHook's generated header) against `mgsvtpp.exe`: function start in `.pdata`, expected callees / Lua literals / `index2adr` calls / type-tag stores. No disassembler needed. `python -I tools/verify_lua_addresses.py <exe> <addresses.h> [patterns.h] [--md out.md]` → `analysis/frames/lua_api_addresses_1_0_15_4.md` |
| `ghidra_query.py` + `ghidra/MgsvQuery.java` | Ask the Ghidra-analysed `mgsvtpp.exe` questions, headless and read-only: strings and who uses them (code, or `{name, function}` tables), byte patterns, decompiled functions, callers / callees, raw pointer search, memory words. Query files in `ghidra/queries/` (commands listed at the top of the `.java`). Needs the one-time Ghidra 12.1.4 + JDK 21 setup in `C:\Users\Miguel\Tools` and the project `C:\Users\Miguel\GhidraProjects\mgsvtpp_1_0_15_4` (2026-10-17). `python -I tools/ghidra_query.py tools/ghidra/queries/<name>.txt` → `analysis/raw/ghidra/<name>.txt` (gitignored: decompiled game code) |
| `hooks/pre-commit.py` | Block dumps, binaries, and files over 1 MB |
| `hooks/install_hooks.py` | Install the pre-commit hook into `.git/hooks` |

Planned in later phases: `parse_frameanalysis.py`, `decompile_catalog.py`, `hash_index.py`, `bench_report.py`, `diff_captures.py`.
| `rdc_scene_census.py` | Which VS/PS pairs draw into the main depth before the combine, their RT formats and cbuffers; optionally writes VS bytecode to `MGSVCS_VS_DIR` (scratch, never the repo) so the plugin's jitter classifier can be run on it. Headless like `rdc_find_water.py` (~5 min per capture) → `analysis/frames/rdc_scene_census_<capture>.txt` |
| `rdc_dump_shader_bytes.py` | Raw DXBC of every stage bound at `MGSVCS_EIDS` into `MGSVCS_OUT` (scratch). Use when `rdc_dump_shader_asm.py` crashes on non-UTF-8 source comments: disassemble yourself with `D3DDisassemble(..., D3D_DISASM_DISABLE_DEBUG_INFO)`. |
| `dxbc_disasm.py` | That step as a script: `python tools\dxbc_disasm.py <scratch>\ps_<hash>.bin` writes `ps_<hash>.asm` next to it (Windows' `d3dcompiler_47.dll`, debug info off, no RenderDoc). |
| `rdc_find_ps.py` / `rdc_replace_test.py` options (2026-10-14) | `MGSVCS_OUT=<file>` writes the EID list elsewhere (the default `analysis/frames/rdc_ps_<capture>.txt` files are tracked). `MGSVCS_ALL_TARGETS=1` makes the replace test save every bound render target (`_rt<i>.png`, alpha kept), e.g. all three G-buffer targets for a bit-exact check of a G-buffer shader copy. |
| `hang_stacks.py` | Game frozen? Leave it running and run this: dumps `mgsvtpp.exe` with Windows' own `comsvcs.dll MiniDump`, prints every thread's `module+offset` frames (`mgsvcs_core.asi` marked). Also parses an existing `.dmp`. Note: every exit of this exe+IHHook setup writes an `msvcr110.dll+0x740c4` fast-fail dump in `%LOCALAPPDATA%\CrashDumps` (identical in all 10 dumps of 2026-10-06, DLAA off too): that is the normal quit path, not a crash. |

### Offline reference renderer (ADR-0040 Stage 0)

| Script | What it does |
|---|---|
| `rdc_export_scene.py` | Headless: every depth-writing mesh draw before the lighting combine (G-buffer, sun cascades, lamp shadow maps) as raw post-VS data, plus the lighting stages' constants, G-buffer and Fox's light buffer after ambient / sun / lamps → `captures/emu/ref_<capture>/` (gitignored). ~3-5 min per capture |
| `rdc_ps_alpha_flags.py` | Headless: which of those pixel shaders cut out alpha (DXBC `discard`) → `ps_flags.txt` (leaf / grass cards become partly see-through in the reference) |
| `ref_io.py` | Readers for an export (texture formats incl. sRGB views, constant buffers, events) |
| `ref_scene_build.py` | World-space triangles (inverse of each draw's own cVSScene rows 0..3), duplicates removed, w≈0 / exploded vertices dropped; R1 gate = G-buffer vertices vs Fox's depth |
| `ref_prepare.py` | Tracer input: pixels from Fox's depth / normals, Fox's sky irradiance map, sun and lamps from Fox's constants, per-triangle albedo and opacity, Fox's own terms for the comparison |
| `ref_compare.py` | R3 gates (sky, sun, lamps vs Fox) and R4 scores (Fox ambient vs reference per distance band), PNGs incl. a ratio map |
| `ref_run.py` | All of the above + `tests/ref/ref_trace.cpp` (2 seeds) for one or more captures; report in `captures/emu/ref_<capture>/ref_report.txt` |
| `ref_summary.py` | One markdown table (gates + Fox ambient vs reference per distance band) from every `ref_report.txt` → paste into `bench_report.md` |
| `snap_import.py` | The plugin's own snapshots (ADR-0040 U2b, Home key in game): copies `<game>/mgsvcs_snapshots/*` to `captures/emu/ref_snap_*`, runs the reference and the summary table |
