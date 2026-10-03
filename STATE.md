# STATE

Last updated: 2026-10-01

## Current phase

**Phase 0 — Bootstrap & Safety** (in progress)

Do not start Phase 1 until the Phase 0 gate is human-verified.

## Game / environment

| Field | Value | Confidence |
|---|---|---|
| Store | Steam (human stated they installed the Steam version) | LIKELY — path and file version not yet checked |
| Install path | *unknown — waiting on human* | |
| `mgsvtpp.exe` File version | *unconfirmed — expect 1.0.15.4* | |
| Title-screen version | *unconfirmed — expect 1.15* | |
| GPU | *unknown* | |
| GPU driver | *unknown* | |
| OS | Windows 10/11 x64 (human_info: win32 10.0.26300) | LIKELY |
| Python | not installed / not on PATH | |
| Windows SDK / `fxc.exe` | not installed | |
| Git | installed | VERIFIED (human) |
| 3DMigoto | not installed | |
| RenderDoc | not installed | |
| Other MGSV mods (IH / IHHook) | unknown | |

Pinned target: **exe 1.0.15.4 / title 1.15**. If the human's build differs, halt and do not invent hashes or patches.

## Phase 0 checklist

- [x] Confirm Steam copy (human stated Steam install; path still needed)
- [x] Create repository layout (§6)
- [x] `.gitignore` (dumps, binaries, `config.local.json`, captures)
- [x] `STATE.md` / `FINDINGS.md` / `DECISIONS.md` / `README.md` / `GLOSSARY.md` / `LEARNING.md` / `PRIOR_ART.md` stub / `TOOLING_TODO.md`
- [x] Cursor rules split (`.cursor/rules/*.mdc`)
- [x] `tools/deploy.py` (backup + rollback + dry-run)
- [x] `tools/validate_hlsl.py` + passthrough shader
- [x] `tests/test_deploy.py` + pre-commit hook (installer: `tools/hooks/install_hooks.py`)
- [x] `git init` (initial commit in this session)
- [ ] Human: install Python 3.11+ (tests and hook are **UNVERIFIED** until then)
- [ ] Human: install Windows SDK (`fxc.exe`)
- [ ] Human: send game folder path (folder that contains `mgsvtpp.exe`)
- [ ] Human: confirm exe 1.0.15.4 and title screen 1.15
- [ ] Human: GPU model + driver version
- [ ] Human: `deploy.py --dry-run` then deploy then `--rollback` restores the folder
- [ ] Human: game still launches unmodified through Steam

## Blockers

1. Game install path not recorded.
2. Python 3.11+ missing — `tests/test_deploy.py` and `validate_hlsl.py` are written but **UNVERIFIED**. The Windows `python` command currently opens the Microsoft Store alias, not a real interpreter.
3. Windows SDK / `fxc.exe` missing — shader compile is `UNVERIFIED`.
4. Exe/title version not human-confirmed.

## HUMAN ACTION REQUIRED

Goal: finish the Phase 0 gate (Python + SDK + confirm Steam path/version + deploy/rollback of a harmless text file).
Why it matters: later tools and the rollback safety net cannot run until Python exists; shader compile needs `fxc.exe`; hashes and patches are wrong if the exe is not 1.0.15.4.
Steps: see the session message (max 5). Do not drop any DLLs into the game folder yet.
Expected artifacts: game path, File version screenshot or text, title-screen version, GPU/driver, deploy/rollback confirmation.
What I will do once received: record them in this file, run `tests/test_deploy.py`, attempt `validate_hlsl.py`, then open Phase 1.

## Next (after gate)

Phase 1 — Prior art review + injection feasibility spike (Gate P hook-check decision).
