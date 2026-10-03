# TOOLING_TODO

Tools expected by `AGENTS.md` §4. Update this when something is installed. Do not block offline work on missing optional tools.

| Tool | Why we need it | Official source to search | Status |
|---|---|---|---|
| Python 3.11+ | `deploy.py`, tests, later parsers | `python.org downloads windows` | **Installed** — 3.14.8 |
| Windows SDK (`fxc.exe`) | Compile HLSL SM 5.0 | `Windows SDK microsoft download` | **Installed** — kits `10.0.28000.0` x64 |
| Git | version control | already installed | Installed (2.42.0.windows.2) |
| 3DMigoto x64 | Shader hunt (not as IHHook ASI) | GitHub `bo3b/3Dmigoto` 1.3.16 downloaded to `game_dumps/` | ASI rename **failed** (1114). Do not put `d3d11.dll` in the game root while IHHook is installed |
| Visual Studio 2022 Build Tools | Compile `src/plugin/*.cpp` | search `Visual Studio Build Tools microsoft` — workload **Desktop development with C++** | **Installed** — VS Build Tools **2026** (`Microsoft Visual Studio\18\BuildTools`) |
| RenderDoc | Phase 2A captures (Route D) | search `RenderDoc graphics debugger` | **Not installed.** Native attach needs a patched *copy* of the exe (new ADR, never the Steam file). |
| PIX | optional extra debugger | search `PIX on Windows` | Optional |
| Hex / PE viewer | verify exe version + Gate P signature | Windows Properties → Details was enough for File version; HxD still useful in Phase 1 | File version done; hex viewer later |
| ReShade | optional visual comparison | search `ReShade` official site | Optional; conflicts with `d3d11.dll` ownership |
| HLSLDecompiler (`cmd_Decompiler.exe`) | Decompile a dumped DXBC blob when we edit a real Fox shader | search `HLSLDecompiler cmd_Decompiler` (named by the Northstar shader guide) | **Not installed.** Not needed until we keep bytecode. Use `-D` to decompile; lowercase `-d` only disassembles. Do **not** download their rehosted `fxc` — Windows SDK `fxc.exe` is already installed. Skip every rpak / `.msw` / shaderset section. |

## Verify commands

```
python --version
git --version
python tools/validate_hlsl.py
python tools/deploy.py --status
```

`fxc.exe` lives at `C:\Program Files (x86)\Windows Kits\10\bin\10.0.28000.0\x64\fxc.exe`. `tools/validate_hlsl.py` finds it.
