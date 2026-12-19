# MGSV-CS — Metal Gear Solid V graphics overhaul (working name)

A modular, toggleable graphics and gameplay package for **Metal Gear Solid V: The Phantom Pain** (Steam, DirectX 11). Inspired by Skyrim Community Shaders and GTA IV Fusion Fix.

This is unfinished work, published as-is. Many options are in the in-game menu; some are still marked WIP. Press **Insert** in game to open the menu. Press **End** to turn every effect off and compare with the original game.

## Safety (read this first)

- **Single-player / offline only.** Do not use this mod with online modes (FOB / MGO). A hooked or patched setup can look like cheating to the game's own checks.
- **Steam copy only**, pinned to exe version **1.0.15.4** (title screen **1.15**). Repacks and modified executables are out of scope.
- **We never edit original game files in-place.** Work happens in this repository. `tools/deploy.py` copies a payload into the game folder and can roll it back in one command.
- **Never go online with a patched executable.** Keep an untouched copy of the install for FOB. We do not distribute patched executables.
- **Back up first.** The deploy script backs up only the files it replaces. It is not a full install backup. Steam's "Verify integrity of game files" is the last-resort restore.
- **Saves.** This project does not touch save files. Still: keep Steam Cloud on, and copy `My Games` / TPP save folders if you are unsure.

## Features

These are the options in the player menu, grouped the same way as the menu pages.

### Lighting

- **Sun shadows:** Game, Soft, PCSS, or Ray traced
- **Screen-space shadows:** contact shadows, distant shadows, and shadows from lamps, fires, and the flashlight
- **Lamp lighting:** Game, or Ray traced
- **GTAO ambient occlusion**
- **Global illumination:** Off, Voxel, Screen, Voxel 2, or Ray traced
- **PBR specular (GGX)** for skin, leather, metal, and wet surfaces
- **Eye adaptation:** Game, Natural, Off, or Human, with exposure and night-darkness controls
- **Ray tracing** master switch (needs an RTX / DXR graphics card) and **Smooth Sun**

### Atmosphere

- **Weather-driven lighting**
- **Physical sky**
- **Atmospheric sunlight** (sunset colour and haze)
- **Fog and god rays**
- **Volumetric fog:** Game, Volumetric, or Physical
- **Volumetric clouds**, with cloud amount and brightness

### Water

- **Water overhaul** for rivers and the ocean: waves, reflections, shallows, foam, sun glitter
- **Dynamic river flow** around rocks and legs
- **Water quality:** Performance or Quality

### World

- **Footprints** on sand and mud, with optional real depth
- **3D Terrain:** ground ripples, ruts, stones, and road detail (POM or tessellation)
- **3D Walls (WIP)**
- **3D Rocks (WIP)**, Afghanistan first

### Image

- **Tonemapping:** Game or Filmic
- **Anti-aliasing:** Game (FXAA), SMAA, or DLAA
- **Filters:** Kojima 80s movie, E3 2013 reveal, or MGS Delta, with intensity
- **80s movie extras:** print timing, halation, film grain
- **Cutscene lens:** HDR bokeh and anamorphic bokeh

### Gameplay and tools

- **Hitmarker** (hit, kill, knockout, headshot)
- **Buddy dog:** D-Dog or Ridgeback (needs the Ridgeback pack)
- **Photo mode:** free camera, time of day, weather, and lens controls
- **Original game look** compare switch
- **Developer tools** for every extra switch and debug view

### Also in the repo, not all finished

- **Motorcycle** side project (needs the bike pack): lean, passenger lean, spinning front wheel, feet on the pegs
- **First-person camera** (WIP, off by default)
- **NBGO Lighting** companion add-on, built on Phantom FX (MIT), with DLSS / FSR options

Ray-traced options need a compatible NVIDIA RTX or other DXR card. DLAA needs an NVIDIA RTX card.

## What this repo contains

| Path | Purpose |
|---|---|
| `src/plugin/` | Native plugin (`mgsvcs_core.asi`), loaded by IHHook |
| `src/shaders/` | Our HLSL (replacements and extra passes) |
| `src/ini/` | Toggleable settings |
| `src/addon/` | NBGO Lighting add-on sources and patch |
| `tools/deploy.py` | Copy the build into the game folder, with backup |
| `tools/validate_hlsl.py` | Compile shaders offline (needs Windows SDK `fxc.exe`) |
| `STATE.md` | Current status and unfinished work |
| `GLOSSARY.md` | Plain-language definitions |
| `FINDINGS.md` | Verified notes about the game's renderer |
| `AGENTS.md` | Engineering spec used while the project was active |

## Requirements

- Windows 10/11 x64
- A legitimate Steam install of MGSV TPP at version 1.0.15.4
- IHHook, so the plugin can load (`dinput8.dll` + `plugins\*.asi`)
- Python 3.11 or newer (tick **Add python.exe to PATH** on install)
- Git
- Windows SDK (the Desktop C++ x86/x64 component, which includes `fxc.exe`) to compile shaders
- Visual Studio Build Tools with **Desktop development with C++** to build the plugin

Search for these official sources (do not download random mirrors):

- Python: search `python.org downloads windows`
- Windows SDK: search `Windows SDK microsoft download`
- IHHook: search `IHHook MGSV` (TinManTex; a later fork also exists)

## One-time local config

Copy the example and set your game folder. This file is gitignored.

```
copy config.local.json.example config.local.json
```

Edit `game_dir` to the folder that contains `mgsvtpp.exe`. It should look like:

`C:\Program Files (x86)\Steam\steamapps\common\MGS_TPP`

(or another Steam library path ending in `steamapps\common\MGS_TPP`)

## Build, deploy, and rollback

From this repository's root:

```
tools\build_plugin.bat
python tools/deploy.py --dry-run
python tools/deploy.py
python tools/deploy.py --rollback
```

`--rollback` deletes files we added and restores files we replaced.

If you ever need a full restore of the game itself: Steam → MGSV → Properties → Installed Files → Verify integrity of game files.

## Credits

- Phantom FX by Bustanity (MIT): ray-traced lighting path used by NBGO Lighting
- IHHook: plugin loader
- SMAA, Dear ImGui, MinHook, NVIDIA DLSS / NRD, AMD FSR, Bend Studio screen-space shadows
- Photo-mode camera patterns from IGCS (BSD-2)

See `PRIOR_ART.md` and the licence files under `src/addon/licenses/` and `src/plugin/pfx/licenses/`.

## Status

The project is paused. See `STATE.md` for what was tested, what is still WIP, and what was archived.
