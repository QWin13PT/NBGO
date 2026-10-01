# MGSV-CS — Metal Gear Solid V graphics overhaul (working name)

A modular, toggleable graphics package for **Metal Gear Solid V: The Phantom Pain** (Steam, DirectX 11). Inspired by Skyrim Community Shaders and GTA IV Fusion Fix.

This is an early project. Phase 0 is bootstrap and safety. Nothing is injected into the game yet.

## Safety (read this first)

- **Single-player / offline only.** Do not use this mod with online modes (FOB / MGO). A hooked or patched setup can look like cheating to the game's own checks.
- **Steam copy only**, pinned to exe version **1.0.15.4** (title screen **1.15**). Repacks and modified executables are out of scope.
- **We never edit original game files in-place.** Work happens in this repository. `tools/deploy.py` copies a payload into the game folder and can roll it back in one command.
- **Never go online with a patched executable.** Keep an untouched copy of the install for FOB. We do not distribute patched executables.
- **Back up first.** The deploy script backs up only the files it replaces. It is not a full install backup. Steam's "Verify integrity of game files" is the last-resort restore.
- **Saves.** This project does not touch save files. Still: keep Steam Cloud on, and copy `My Games` / TPP save folders if you are unsure.

## What this repo contains

| Path | Purpose |
|---|---|
| `src/shaders/` | Our HLSL (replacements and extra passes) |
| `src/ini/` | Toggleable settings fragments |
| `tools/deploy.py` | Copy `dist/` into the game folder, with backup |
| `tools/validate_hlsl.py` | Compile every shader offline (needs Windows SDK `fxc.exe`) |
| `STATE.md` | Current phase, checklist, blockers |
| `GLOSSARY.md` | Plain-language definitions |
| `AGENTS.md` | Full engineering spec |

## Requirements

- Windows 10/11 x64
- A legitimate Steam install of MGSV TPP at version 1.0.15.4
- Python 3.11 or newer (tick **Add python.exe to PATH** on install)
- Git
- Windows SDK (the Desktop C++ x86/x64 component, which includes `fxc.exe`) — needed to compile shaders, not for the Phase 0 deploy test

Search for these official sources (do not download random mirrors):

- Python: search `python.org downloads windows`
- Windows SDK: search `Windows SDK microsoft download`

## One-time local config

Copy the example and set your game folder. This file is gitignored.

```
copy config.local.json.example config.local.json
```

Edit `game_dir` to the folder that contains `mgsvtpp.exe`. It should look like:

`C:\Program Files (x86)\Steam\steamapps\common\MGS_TPP`

(or another Steam library path ending in `steamapps\common\MGS_TPP`)

## Deploy and rollback

From this repository's root:

```
python tools/deploy.py --prepare-test
python tools/deploy.py --dry-run
python tools/deploy.py
python tools/deploy.py --rollback
```

`--prepare-test` writes a **harmless text file** into `dist/`. Deploy copies it into the game folder and backs up anything it would overwrite (it will not overwrite `mgsvtpp.exe` or anything under `master/`). `--rollback` deletes files we added and restores files we replaced.

If you ever need a full restore of the game itself: Steam → MGSV → Properties → Installed Files → Verify integrity of game files.

## Status

See `STATE.md`. Injection (3DMigoto / ASI / etc.) is **Phase 1**. Do not drop random DLLs into the game folder until that phase says so.
