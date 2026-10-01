# TOOLING_TODO

Tools expected by `AGENTS.md` §4. Update this when something is installed. Do not block offline work on missing optional tools.

| Tool | Why we need it | Official source to search | Status |
|---|---|---|---|
| Python 3.11+ | `deploy.py`, tests, later parsers | `python.org downloads windows` (tick "Add python.exe to PATH") | **Missing** — Store alias only, not a real install |
| Windows SDK (`fxc.exe`) | Compile HLSL SM 5.0 | `Windows SDK microsoft download` — install "Windows SDK for Desktop C++ x86/x64 Apps" | **Missing** |
| Git | version control | already installed | Installed |
| 3DMigoto x64 + `d3dcompiler_47.dll` | Phase 1 injection Route A/B | search `3DMigoto github releases` | Not yet (Phase 1) |
| RenderDoc | Phase 1 Route D / Phase 2 captures | search `RenderDoc graphics debugger` | Not yet (Phase 1) |
| PIX | optional extra debugger | search `PIX on Windows` | Optional |
| Hex / PE viewer | verify exe version + Gate P signature | search `HxD` or use Windows Properties → Details | Not yet |
| ReShade | optional visual comparison | search `ReShade` official site | Optional; conflicts with `d3d11.dll` ownership |

## Verify commands (once installed)

```
python --version
where fxc
git --version
```

`fxc.exe` usually lives under `C:\Program Files (x86)\Windows Kits\10\bin\<version>\x64\fxc.exe`. `tools/validate_hlsl.py` searches that tree.
