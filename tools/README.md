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
| `rdc_find_water.py` | Water recon: lists every full-res draw after the combine (VS/PS hash, textures, score) + cbuffer floats for top candidates → `analysis/frames/rdc_water_<capture>.txt`. Headless: `set MGSVCS_RDC=captures\inbox\<file>.rdc` and `set MGSVCS_RDC_QUIT=1`, then `qrenderdoc.exe --py toolsdc_find_water.py` |
| `rdc_dump_dispatches.py` | Smaller dump of the five compute dispatches only |
| `hooks/pre-commit.py` | Block dumps, binaries, and files over 1 MB |
| `hooks/install_hooks.py` | Install the pre-commit hook into `.git/hooks` |

Planned in later phases: `parse_frameanalysis.py`, `decompile_catalog.py`, `hash_index.py`, `bench_report.py`, `diff_captures.py`.
