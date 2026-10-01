# tools

| Script | What it does |
|---|---|
| `deploy.py` | Copy `dist/` into the game folder. `--rollback`, `--dry-run`, `--prepare-test`, `--init-config`, `--status` |
| `validate_hlsl.py` | Compile every `src/shaders/**/*.hlsl` with `fxc` (SM 5.0, `/WX`) |
| `hooks/pre-commit.py` | Block dumps, binaries, and files over 1 MB |
| `hooks/install_hooks.py` | Install the pre-commit hook into `.git/hooks` |

Planned in later phases: `parse_frameanalysis.py`, `decompile_catalog.py`, `hash_index.py`, `bench_report.py`, `diff_captures.py`.
