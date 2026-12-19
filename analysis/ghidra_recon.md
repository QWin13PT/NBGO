# CPU-side recon with Ghidra: weather, clock, wind, thunder, MB sync (2026-10-17)

First static recon of the game's own code (not the GPU side) with a decompiler. It covers R1 and R5 of
`analysis/world_state_research.md` §1.5, the weather / clock structs that photo mode and atmosphere S0 already read, and
the ACC deploy stall (FINDINGS "ACC deploy stall"). No game run, no plugin / shader / INI change, nothing deployed.

Exe: `mgsvtpp.exe` 1.0.15.4, SHA-256 `085c2f82d1c963c40b3d2d55786661dfee2b18cbbf388a710c00fa76c5e9bb45` (Steam copy).
Addresses are written `exe+RVA` (add the module base at run time); `0x14...` VAs in the raw reports = 0x140000000 + RVA.

Confidence tags as in the project rules. **VERIFIED (static)** = read in the decompiled code (what the code does, which
Lua name calls which function, which field it reads / writes). What a field *means* in game, and its unit, stays
**HYPOTHESIS** until a plugin log line confirms it.

## Sources and how to repeat

| What | Where |
|---|---|
| Tool | `tools/ghidra_query.py` + `tools/ghidra/MgsvQuery.java` (Ghidra 12.1.4 headless, read-only; ~20-60 s per run) |
| Ghidra project | `C:\Users\Miguel\GhidraProjects\mgsvtpp_1_0_15_4` (auto-analysis of a checksummed copy of the exe, 2 h 42 min, 1.3 GB; 135,238 functions) |
| Questions | `tools/ghidra/queries/{mb_sync,r5_wind_thunder,weather_clock}.txt` (round 1), `*_2.txt` (round 2), `round3.txt` |
| Answers (decompiled game code, gitignored, never commit) | `analysis/raw/ghidra/<query name>.txt` |

## 0. Method that unlocks the rest: Lua name -> C function

Fox registers every Lua function with its name next to the C function, so one decompiled registration function gives a
whole table (VERIFIED static). Three registration shapes seen:

- `FUN_141a15690(table, "Name", cfunc, 1, 0, 0)` after `FUN_141a158e0(L, "TableName", ...)` (TppMotherBaseManagement,
  WeatherManager, TppCommand.Weather).
- `{ "Name", cfunc }` pairs on the stack, then `FUN_14006b8c0(L, "TableName", pairs)` (TppWeatherEffectManager).
- Chained `FUN_1400f79d0(builder, "Name", cfunc)` on a class's Lua binding (the render-control table in §5, WindGlobalBody).

Lua helpers named from IHHook's table (`analysis/frames/lua_api_addresses_1_0_15_4.md`): exe+1a11f70 = `lua_settop`
(`settop(L, -2)` = pop one), exe+1a11770 = `lua_pushcclosure`, exe+1a116c0 = `lua_pcall`, exe+1a11590 = `lua_newuserdata`.

Fox classes register through `FUN_14007d210(out, "ClassName", &classInfo)`; properties through
`FUN_140077940(&classInfo, type, name)`. Type ids seen: 14 for `velocity`, 8 for the turbulence floats, which matches
FoxKit's property enum (14 = Vector3, 8 = Float) - LIKELY.

## 1. Weather manager and clock (photo mode / atmosphere S0 / R1 / R7 / R9)

| Item | Where | Meaning | Confidence |
|---|---|---|---|
| Weather manager instance | global pointer at **exe+2bd3600** | `TppWeatherManager` (class registered exe+535e50); every `WeatherManager.*` Lua function reads it | VERIFIED (static) |
| State block | manager **+0x80** (getter exe+1bf0a20 is just `return [this+0x80]`) | the struct photo mode's "weather" site captures, and the "clock object" of its ToD site (same block) | VERIFIED (static) |
| Weather ids | state +0x10, +0x14, +0x18 (int) | +0x18 is what a save restore compares the saved weather against (target); layout agrees with photo mode's int[3] | VERIFIED (static) layout, HYPOTHESIS order of the first two |
| Weather intensity | state +0x1C (float) | read as an amount in the sandstorm (3) and fog (4) branches of exe+7bedd0, `1 - x` elsewhere | HYPOTHESIS |
| Rain amount? | state +0xED8 (float) | compared against a per-object threshold in the rain (2) branch of exe+7bedd0 | HYPOTHESIS |
| Clock | state **+0xED0** (float, seconds since midnight) | `GetCurrentClock` returns `(int)` of it; `SetCurrentClock(h, m, s)` writes `(h*60+m)*60+s` | VERIFIED (static) |
| Time scale | state +0xED4 (float) | per-frame update exe+537dd0: `clock += dt * scale`, wraps at 86400 | VERIFIED (static) |
| Clock pause | state +0xEC8 (byte) | non-zero = no advance | VERIFIED (static) |
| Night | `IsNight` exe+5356a0: `clock < 21873 or clock >= 65653` | night = **18:14:13 -> 06:04:33** (same values as `NIGHT_START_CLOCK` / `NIGHT_END_CLOCK`) | VERIFIED (static) |
| Request controller | manager **+0x58** | `RequestWeather{userId, priority, weatherType, interpTime, fogDensity, fogType}` (exe+5361d0) -> exe+551430 (type, interp), exe+551b80 (fog density), exe+551bb0 (fog type) | VERIFIED (static) |
| Durations table | controller +0x7C + id*8, +0x80 + id*8 (two ints per weather id) | written by `SetWeatherDurations` (exe+537620) | VERIFIED (static) write; HYPOTHESIS min / max |

**R1 (weather id 5):** both request paths reject it. Lua `RequestWeather` only acts when `weatherType < 5`, and the save
restore (exe+535380) only when the saved id `< 5`. VERIFIED (static) for those two paths. Not checked: the random weather
change (`SetNewWeatherProbabilities` / exe+534960) and demo / trap requests. So "id 5 never happens" is LIKELY, not proven.

**R7 (interpTime):** a float passed through unchanged. The restore path uses **20.0** (and 0.0 in one sub-case), which
reads like seconds. HYPOTHESIS, still needs the S0 per-frame `blend` log.

**R9 (fog density):** a fog request carries its own `fogDensity`. The restore path uses **0.03** with `FOG_TYPE_NORMAL`
(1). Other constants: `FOG_TYPE_PARASITE` 0, `FOG_TYPE_EERIE` 2; `REQUEST_PRIORITY_NORMAL` 0, `EXTRA` 1, `PLAYER` 2,
`FORCE` 3, `DEMO` 4. How 0.03 maps to `cPSScene[24..26]` is not known yet.

## 2. Wind (R5)

| Item | Where | Meaning | Confidence |
|---|---|---|---|
| Classes | `WindGlobal` (exe+4a5780), `WindGlobalBody` (exe+4a5030), `WindParameter` (exe+4a3220) | Fox entity classes; `WindParameter` declares `speed`, `rotation`, `velocity` (Vector3) and four turbulence floats | VERIFIED (static) |
| Lua methods | on `WindGlobalBody` (exe+4a4d10): `SetSpeed` exe+4a52c0, `SetRotation` exe+4a5170, `ResetWind` exe+4a5120 | what mission / trap scripts call | VERIFIED (static) |
| Chain | body +0x60 -> `WindGlobal`; `WindGlobal` +0x48 -> `WindParameter` (getter exe+49bee0, built on first use from +0x58 -> +0x18) | how to reach the live wind from a body | VERIFIED (static) |
| **Live wind vector** | `WindParameter` **+0x40..+0x4C** (float4) | `SetSpeed(s)` (exe+4a3810) normalises it and scales to `s`; `SetRotation(q)` (exe+4a3710) sets the direction to `q` applied to a base axis, keeping the length | VERIFIED (static) behaviour; HYPOTHESIS m/s |
| Other writers | exe+4a3190 (property load, likely from fox2 data), exe+4a64b0, exe+6a8700 | | VERIFIED (static) callers |
| Trap | `ChangeGlobalWind` trap callback type (StrCode at exe+2beda20, vtable exe+2209548) | level triggers can change the wind | VERIFIED (static) |

**Not found yet:** a global pointer to the active `WindGlobal`. The way to the live value is either (a) one more static
round on its readers (exe+4a64b0, exe+6a8700) or (b) the photo-mode method: a byte-pattern stub in a function that reads
`WindParameter+0x40` each frame and records the pointer.

## 3. Thunder and lightning (R5, L19)

| Item | Where | Meaning | Confidence |
|---|---|---|---|
| Weather effect manager | global pointer at **exe+2be5470** | `TppWeatherEffectManager`; effects in a 10-slot array at +0x18 (slot getter exe+702bc0; a slot with byte +0x34 set counts as absent) | VERIFIED (static) |
| Auto lightning | `TppWeatherEffectManager.SetWeatherThunderAutoGeneration(b)` (exe+703270) sets byte **+0xC5** of effect **slot 9** | slot 9 = the thunder effect | VERIFIED (static) write; LIKELY slot 9 = `TppWeatherThunderEffect` |
| Trap lightning | `ThunderLightning` trap callback type (StrCode at exe+2bedcc8, vtable exe+2209ef8: exe+77e2c0 / +77e490 / +77e520) | level triggers fire lightning too | VERIFIED (static) |
| Flash light flags | `SetThunderSpotLightShadowEnable` -> global byte exe+2be1278; `...SpecularEnable` -> exe+2a35543 | the flash is a spot light that can cast shadows | VERIFIED (static) |
| Same Lua table | `SetWeatherThunderAutoGeneration` sits next to `SetCloudShadowVisibility`, `SetSunMoonDecorationVisible`, `SetSunMoonDecorationDistance` | | VERIFIED (static) |

**Not found yet:** the field that holds the flash's brightness while it lights. The next step is the thunder effect's
update function (vtable of `TppWeatherThunderEffect`, class info exe+2be8230).

## 4. Sea wind (L3)

| Item | Where | Confidence |
|---|---|---|
| Ocean instance | global pointer at **exe+2be4dc0** (getter exe+6fb110) | VERIFIED (static) |
| Wind direction | ocean **+0xD2C8, +0xD2CC** (two floats, Lua args 1 and 2 of `SetOceanWindDirection`) | VERIFIED (static) write; HYPOTHESIS x / z |
| Wind speed | ocean **+0xD2D4** (float, `SetOceanWindSpeed`) | VERIFIED (static) write; HYPOTHESIS m/s |

Both setters then call exe+6fb450 (probably "parameters changed"). These are plain reads from a global pointer, no code
hook, so the plugin can read the sea's own wind directly instead of from the ocean material constants.

## 5. A Lua table of render controls (for Lighting v1)

One class binding (exe+6acf00; table name LIKELY `TppEffectUtility`) registers about 55 render controls, each a direct C
entry point. The lighting-relevant ones: `SetDominantLightDirection`, `SetEnebleDominantLightSearch` (sic), the dominant
light interpolation thresholds, `SetTppAtmosphereSunLightEnable`, `SetTppAtmosphereShadowEnable`,
`SetTppAtmosphereInfluenceOfFog`, `SetEnableTppSkyClouds3`, `SetLuminanceScaleTppSkyClouds3`, `SetColorCorrectionLut` /
`Parameter` (+ `Remove...`), `SetCameraRainDropRate`, and eleven `SetOcean*` setters. The C functions are listed in
`analysis/raw/ghidra/r5_wind_thunder.txt`. They are the CPU side of several terms ADR-0044 wants one owner for.
Decompiled 2026-10-17 (with the tonemap constant chain): see `analysis/ghidra_lighting_recon.md`.

## 6. ACC deploy stall: `IsEndedSyncControl`

| Item | Where | Confidence |
|---|---|---|
| Lua -> C | `TppMotherBaseManagement` (registration exe+a9b3e0): `StartSyncControl` exe+ab0ff0, `IsEndedSyncControl` exe+a958d0, `IsResultSuccessedSyncControl` exe+a96c90, `IsActiveSync` exe+a95570, `SetActiveSync` exe+aacad0, `IsSynchronizeBusy` exe+a96cf0 | VERIFIED (static) |
| Sync control object | `ctx = [exe+bfefa0() + 8]` (singleton at exe+2c3a8a0); object = `[[[ctx+0x98]+0x110]+0xAF8]` | VERIFIED (static) |
| Its virtual functions | slot 0 = start(pause), slot 1 = start read-only, **slot 2 = is ended**, slot 3 = did it succeed; byte +8 = "active" | VERIFIED (static) |
| `IsSynchronizeBusy` | `[[ctx+0x98]+0x60]`, virtual slot 0x350 | VERIFIED (static) |

`StartSyncControl{readOnly, pause}` picks slot 1 when `readOnly` is true, else slot 0 with `pause`. The real "is it done"
logic sits behind slot 2. A byte-pattern search for writers of +0xAF8 hits 22 unrelated structs, so static search is the
wrong tool here. **Next:** a read-only plugin log line that follows the chain once and prints the object's vtable and
slot-2 address. Ghidra then decompiles that one function, and a second log line can report the wait ("sync not ended,
n s") during a stall. Hard rule 1 still applies: never force or skip the sync.

## 7. Next steps (each one: read-only log line first, feature default off, one at a time)

1. **Weather / clock log (S0 extension):** state +0x10/+0x14/+0x18/+0x1C/+0x20/+0xED0/+0xED4/+0xED8 every second through
   one photo-mode weather change and one rain spell. Settles the HYPOTHESIS rows of §1 and R7.
2. **Sea wind read:** log ocean +0xD2C8/+0xD2CC/+0xD2D4 next to what the water currently uses (L3).
3. **Wind:** one more static round (readers of `WindParameter+0x40`) to find a stable pointer, then log the live vector.
4. **Thunder:** decompile `TppWeatherThunderEffect`'s update; log the flash value in a storm (L19).
5. **ACC:** the vtable log line in §6.
6. **Lighting v1:** a question file for the §5 setters and for the CPU code that fills the combine / tonemap constants
   (`DECISIONS.md:1735`: the TppTonemap a, T, b "live cbuffer values we do not know yet"). DONE (static) 2026-10-17:
   `analysis/ghidra_lighting_recon.md` (questions `tools/ghidra/queries/lighting_v1*.txt`); its §3 lists the log lines.

## 8. Probe build (2026-10-17, not run in game yet)

`src/plugin/mgsvcs_probe.h`, switched by `[probe] enable` (default 0; it also turns on `[tonemap] source_log`). Every
line starts `mgsvcs_core: probe `: `wx` (§1 state block + durations, once a second), `sea` (§4), `acc` (§6 vtable and
slots as exe+RVA), `domlight`, `atmo`, `clouds`, `cc` (lighting recon §3 items 2-5). Written on change (at most once a
second) and every 10 s. Read only, every pointer checked with `ll_readable`; off on any exe whose PE timestamp is not
1.0.15.4's (0x6a4cb898). Checked offline: compiles with the plugin flags, stays off on another exe, prints
"not found" lines on null pointers and exe+RVA text on a fake sync chain.

## 9. In-game check of the probe (2026-10-18)

One free-roam session with `[probe] enable = 1`: daylight, photo-mode weather clear -> rain -> fog, night, goggles; one
natural weather change (clear -> cloudy). Evidence: the session's `probe` / `world` lines, saved to
`analysis/raw/probe_run_2026-10-18.txt` (gitignored). The probe recognised the exe (`timestamp 6a4cb898`) and every
line type appeared; no errors.

| Item (section) | What the game showed | Verdict |
|---|---|---|
| Weather ids (§1) | +0x10 = **current**, +0x14 = **next** (the one being faded to), +0x18 = **requested**. Natural change: +0x18 became 1 first, about 30 s later +0x14 became 1 and the fade ran, then +0x10 became 1. Photo mode writes all three at once (instant switch) | VERIFIED |
| Weather blend (§1) | **+0x1C** is the fade: 0.03 -> 0.99 in steps of 0.05 per second, so **about 20 s of real time** (400 game s at scale 20), then 1. **+0x20 stayed at -1 all session** | VERIFIED: +0x1C; photo mode's `kPhWeatherBlend = 0x20` (IGCS) is wrong |
| Our atmosphere state | logged `clear -> cloudy blend 0.000` through Fox's whole fade, then jumped to cloudy (haze 1.00 -> 2.00 in one step). It reads +0x20, which is always -1 (clamped to 0) | **BUG** (VERIFIED): our layers snap at the end of a weather change. Fix: blend from +0x1C, fade current (+0x10) -> next (+0x14) |
| +0xED8 (§1) | 1 exactly while the weather is rain (id 2), else 0 (photo-mode switches, so no ramp seen) | LIKELY rain amount; VERIFIED rain flag |
| Clock (§1) | +0xED0 in seconds, wraps at 86400; time scale +0xED4 = **20** in play (0 while loading) | VERIFIED |
| Durations (§1) | game seconds, min / max per id: clear 18000/28800 (5-8 h), cloudy 10800/18000 (3-5 h), rain 3600/7200 (1-2 h), sandstorm and fog 780/1200 (13-20 min) | VERIFIED |
| R7 interpTime | the natural fade took ~20 s real time, the same as the restore path's `interpTime` 20.0 | LIKELY real seconds |
| R1 id 5 | ids 0-4 only, all session | consistent with §1 (not proven) |
| Sea wind (§4) | ocean object only in sea levels; direction **(0.8, 0.6)** = the 37 deg our water already uses (atan2(0.6, 0.8) = 36.9 deg); +0xD2D4 = **600** all session | VERIFIED direction; speed unit HYPOTHESIS (cm/s = 6 m/s?) |
| ACC chain (§6) | resolves all session: vtable exe+23a08a0, start exe+f9e130, start read-only exe+f9e1b0, is-ended **exe+f9df30**, result exe+f9e020, active byte 1, busy check exe+1e0ce50 | VERIFIED |
| ACC logic (static, from those addresses) | is-ended = state byte **+0xA88** is 0 (idle) or 0x0F (finished) **and** bits 0-1 of **+0x1CBC** are clear; result = int **+0x1CB8** == 1; start sets +0x1CBC bit 0 and +0x1CC4 = pause, and resets a finished state (0x0F -> 0, +0x1CB4 = 0) | VERIFIED (static) |

**Next for the ACC stall:** log +0xA88, +0x1CBC, +0x1CB8, +0x1CB4 of the sync object once a second during a deploy.
A stall then shows which state the sync waits in. Still read only; never force or skip it.

## 10. Snake's blood, mud and the demon blood (2026-10-30, photo mode SNAKE)

Human: CLEAN (the shower's `Player.ResetDirtyEffect`) did nothing on a Demon Snake. Queries `tools/ghidra/queries/snake_blood_1..12.txt`.

- **`Player.ResetDirtyEffect` = `FUN_1409dc400`:** it only zeroes the saved blood spots in `vars` (base `[0x142c16920]`): `dirtyEffectCount` +0x6BC (2 bytes, one count per slot), `dirtyEffectBoneIndex` +0x6BE (64 bytes). It never touches the model, so what is already painted stays until the spots are re-painted at a load. Also in `vars`: `dirtyEffectPosition` +0x700 (64 x xyz), `dirtyEffectRadius` +0xA00 (64), `playerOgrePointOnStartMission` +0x150.
- **The paint:** blood and mud are painted into a per-model dirt texture by `TppDirtyModelController` (instance pointer `[0x142be1d30]`; 0xA0-byte entries, model id at +0x74, the dirt model at +8). Its calls:
  - `FUN_1406cf1b0(ctrl, id)`: full clear (`FUN_1407a6240` queues a type-0 command into the dirt model's 3-entry ring at +0xA8);
  - `FUN_1406cf2f0(ctrl, id, float4 mask, flag)`: a masked clear (`FUN_1407a6400`, type 1 / 2);
  - `FUN_1406cfa20(ctrl, id, r, g, b)`: the tint bytes (+0x20 of the entry, +0xA0 of the dirt model);
  - `FUN_1406ce940` / `FUN_1406ce8b0`: lookups.
- **Player side:** the player is `*(0x142a82c30)` (`FUN_140aec8d0` returns 0x142a82c28; callers read +8). Its dirt plugin is player +0x58 (plugin +0x138 = the player); the player's index is player +0x218; the model id is `plugin[+0x5F0][index - plugin[+0xC]]`. Plugin methods (table at 0x1422952a8.., slot of `FUN_1409c96a0` at 0x1422952d8):
  - `FUN_1409c9f80`: records a hit into the saved spots (max 32 per slot);
  - `FUN_1409cad60`: re-paints the saved spots (two layers, masks (0,1,0,1) and (1,0,0,1)) through method +0xB0;
  - **`FUN_1409c96a0(plugin, index, resetVars)` = the model clean:** if player method **+0x288** says no, it does the full clear; if yes, only the masked clear (1,0,0,1);
  - `FUN_1409c2e90`: the tint, (4,4,4) or (0,4,4) by the same +0x288.
  - `SetWetEffect` (`FUN_1409e0150`) branches on +0x288 too.
- **Reading:** player +0x288 is most likely "is Demon Snake". The demon blood is a dirt-texture channel the game's own clean keeps on purpose; the full clear `FUN_1406cf1b0` would take it off too. VERIFIED 2026-10-30: on the human's Demon Snake +0x288 answered 1, and the full clear took the blood off (human: "It worked, the blood is gone").
- `Player.SetBloodToModel` = `FUN_1409dd4e0` (Lua table: position, `radius` default 0.3): paints one spot at a bone-relative point; the base for "add blood" later. "blood" / "AddBlood" strings are the footprints' (`TppFootPrint`), not the body.
