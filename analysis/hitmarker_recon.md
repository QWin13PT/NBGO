# Hitmarker recon (side project, 2026-10-13)

Goal: a modern crosshair hitmarker (hit / headshot / kill / non-lethal), drawn by our plugin. **No sound** (human, 2026-10-13).
Source read: the game's own Lua, unpacked with GzsTool into `game_dumps/qar/` (plain-text, minified; `data1_dat` holds the later copies of the libs, `00_dat` the older ones). Static reading only, nothing run.

## 1. The game already reports every hit to Lua — VERIFIED (code)

Every lib in `Tpp.requires` (`Tpp.lua:27`) that defines `OnMessage` gets every engine message: `TppMain.SetMessageFunction` walks `Tpp._requireList` and collects each `_G[name].OnMessage` (`data1_dat/.../TppMain.lua:374-387`). Handlers are written as `GameObject={{msg="Damage",func=...}}` tables (`Tpp.StrCode32Table` + `Tpp.MakeMessageExecTable`).

Messages and arguments, as the shipped scripts use them:

| Message (class `GameObject`) | Args (as used) | Evidence | Hitmarker use |
|---|---|---|---|
| `Damage` | `(gameId, attackId, attackerId)` | `TppMission.lua:1155` checks `Tpp.IsPlayer(attackerId)` and `TppDamage.IsActiveByAttackId(attackId)`; `TppRevenge.lua:976`, `TppEnemy.lua:3208` | **every hit** (white tick) |
| `HeadShot` | `(gameId, ?, attackerId, flags)` | `TppResult.lua:821` checks `Tpp.IsPlayer(arg3)`; flags `HeadshotMessageFlag.IS_JUST_UNCONSCIOUS`, `.IS_TRANQ_HANDGUN`, `.NEUTRALIZE_DONE` (`TppRevenge.lua:922`) | headshot variant |
| `Dead` | `(gameId, attackerId, ?, flags)` | `TppHero.lua:165` checks `Tpp.IsLocalPlayer(arg2)`; flags `DeadMessageFlag.FIRE`, `.FIRE_OR_DYING` | kill (red) |
| `Unconscious` | `(gameId, attackerId?, ?)` | `TppRevenge.lua` `_OnUnconscious(e,t,n)`; `TppFreeHeliRadio.lua:23` | non-lethal neutralize (blue) |
| `Neutralize` | `(gameId, sourceId, neutralizeType, neutralizeCause)` | `TppResult.lua:803` / `GetPlayStyleSaveIndex`; `TppRanking.lua:117` | cause by weapon (see below) |
| `Dying` | `(gameId, ?)` | `TppHero.lua:221` | optional |

Filters for "only my shots": `Tpp.IsPlayer(attackerId)` / `Tpp.IsLocalPlayer(attackerId)`, and `GameObject.GetTypeIndex(gameId)` (e.g. `TppGameObject.GAME_OBJECT_TYPE_SOLDIER2`, `_HELI2`; `Tpp.IsSoldier`, `Tpp.IsHostage`, `Tpp.IsVehicle` exist).

`NeutralizeCause.*`: ASSAULT_RIFLE ASSIST CQC CQC_KNIFE D_DOG D_HORSE D_WALKER_GEAR GRENADE HANDGUN MACHINE_GUN MINE MISSILE NO_KILL NO_KILL_BULLET QUIET SHOTGUN SNIPER_RIFLE SUBMACHINE_GUN SUPPORT_HELI VEHICLE. `NeutralizeType.HOLDUP`, `.INVALID`.

**LIKELY:** lethal vs non-lethal per hit comes from `attackId`. `DamageParameterTables.lua` (`00_dat/Assets/tpp/level_asset/damage/ParameterTables/`) has one row per `TppDamage.ATK_*` with separate life and stun/sleep columns plus a `DAM_SOURCE_*`. Column meanings are not confirmed.

**HYPOTHESIS (needs an in-game log):**
- `Damage` fires once per bullet that connects, also on non-soldiers (animals, vehicles, the support heli).
- It fires in the same frame as the impact, or one frame later.
- The second `HeadShot` argument is the `attackId`.
- `Unconscious`'s second argument is the attacker.

## 2. Getting the event from Lua to our plugin

Lua can't call our DLL by itself. What exists:

- **IHHook r25 (installed)** already has the full Lua 5.1 C API resolved for exe 1.0.15.4 and hooks `luaL_openlibs`, `lua_newstate`, `lua_newthread`, `lua_load`, `luaL_loadbuffer`, `lua_pcall`, `lua_cpcall`, `lua_error`, `lua_atpanic` (its `Hooks_Lua.cpp`; the first list here came from DLL strings and missed three). It only exposes `_IHHook.TestCallToIHHook` to Lua. It has no plugin API we can call (strings show none). The source is MIT (TinManTex/IHHook, kapuragu fork), so its 1.0.15.4 address table can be reused **with attribution**.
- We have found Lua bindings in the exe before (`GrTools.SetEnableShadowedLightLimit`, RVA 0xa23b10, FINDINGS). So the bindings table can be found.

Routes, best first:

| Route | Lua side | Native side | Game files touched | Risk |
|---|---|---|---|---|
| **N (all native)** | Our listener is a Lua chunk the plugin runs once. It adds a module `MgsvCsHit` to `_G` and to `Tpp._requireList`, so `SetMessageFunction` picks it up at the next mission load. | Get `lua_State*` and the API addresses (IHHook's table); register a C function `MgsvCsHit.Fire(kind)` that writes into a lock-free ring buffer read by the renderer. | **none** | Running Lua at the right moment. IHHook already hooks the same `lua_*` functions; MinHook on top of MinHook is untested here (recall ADR-0007: a double `Present` hook crashed). |
| S (SnakeBite Lua mod) | Patch `Tpp.lua`'s `requires` to load our `MgsvCsHit.lua` (the way Infinite Heaven does). | Still needs a registered C function, the same as N. | `Tpp.lua` via SnakeBite (conflicts with IH, which isn't installed) | Packaging; doesn't remove the native half. |
| C (hook the engine's damage code) | none | Reverse engineering of the damage path | none | Hard, no prior notes. |

**Address table — VERIFIED (static, 2026-10-13):** IHHook's 1.0.15.4 EN table checks out against our exe (Steam and offline copy identical). 59 of 60 semantic checks pass, and 11 more functions are confirmed as callees of checked functions. The one failure is a naming slip: IHHook's `lua_newstate` is the inner function, the real one is 0x141a16500. Full table: `analysis/frames/lua_api_addresses_1_0_15_4.md`.

Bridge needs, all confirmed: `luaL_openlibs` 0x141a16980, `lua_pushcclosure` 0x141a11770, `lua_setfield` 0x141a11e00, `lua_getfield` 0x141a111e0, `lua_pushstring` 0x141a11970, `lua_pushinteger` 0x141a11880, `lua_tointeger` 0x141a12120, `lua_tonumber` 0x141a121f0, `lua_type` 0x141a12300, `lua_settop` 0x141a11f70, `lua_createtable` 0x141a10e80, `lua_rawgeti` 0x141a11ae0, `lua_rawseti` 0x141a11ba0, `lua_objlen` 0x141a11640, `lua_pcall` 0x141a116c0, `luaL_loadbuffer` 0x141a178e0. `lua_gettop` is inlined in the game: `(L->top - L->base) >> 4` with top at +0x10 and base at +0x18, as in Lua 5.1.

Since S still needs N's native bridge, **N is the plan**. S only stays as a fallback if injecting the Lua chunk at runtime turns out to be fragile.

Thread note: Lua runs on the game's script thread and we draw on the render thread. The C function must only push an event (an atomic ring buffer). It must never touch D3D.

## 3. Drawing (no recon needed)

The overlay goes after the HUD the same way the status HUD (ADR-0018) / our menu do; the reticle is at screen centre when aiming. To show only while aiming, recognise the reticle's HUD draw by hash (RenderDoc) — later.

## Next steps (proposed)

1. ~~Lua address table~~ done 2026-10-13 (above).
2. ~~Shader + offline preview~~ built 2026-10-13: `src/shaders/common/hitmarker.hlsli` (the look), `src/shaders/custom/hitmarker_ps.hlsl` (in-game PS, not wired yet), `tests
un_hitmarker_preview.bat <screenshot.jpg>...` → `captures/results/hitmarker/` (sheet + 60 fps GIF per screenshot). Defaults: X of four diagonal strokes, 2.2 px wide, gap 9, length 9 (1080p px, scales with height), dark rim 1 px at 55 %, 4 px outward pop settling in 80 ms; hit white 80 ms hold + 170 ms fade, headshot gold + an outward echo, kill red 1.25x for 180 + 320 ms, non-lethal blue. The newest event replaces older ones at once (a crossfade showed two-tone arms when a kill landed on hits). Waiting for the human's verdict on the look.
3. Native bridge, log-only — built 2026-10-13 (ADR-0046, `src/plugin/mgsvcs_hitlua.h`, `[hitmarker] lua_log`); offline test 24/24 (`tests\emu\run_hitlua_emu.bat`). **In game 2026-10-14: works** (24 messages, see FINDINGS). Settled: one `Damage` per connecting bullet; kill = `Damage` -> `Dead` (-> `HeadShot` for a headshot kill) in the same frame; attacker is arg 2 of `Damage` / `HeadShot` and arg 1 of `Dead` / `Unconscious` / `Neutralize`; `Tpp.IsPlayer` only meaningful on the attacker argument. Open: a tranquilizer hit (log the attack name from `TppDamage` next).
4. Bridge -> overlay built and deployed 2026-10-14 (ADR-0046 overlay step, `mgsvcs_hitmarker.h`), shipped `enable = 1` for the test; in-game look pending. Menu toggle not added yet (INI only).

**Closed 2026-10-22** (human: "tested hitmarker, it works well, call it done"). Not pursued: a logged tranquilizer hit.
