# One world state for light, sky, air, clouds, weather and water (research + design)

Date: 2026-10-17. Exe 1.0.15.4. Status: **research and design only** (no code, shader, INI, DECISIONS, STATE or FINDINGS
change; nothing deployed). Brief: `docs/prompts/atmosphere_systemic_research_prompt.md`. Plan context: ADR-0044 (plan A, then
plan C), memory `project-atmosphere`, `project-one-lighting-system`, `project-focus-order`.

**Tags.** VERIFIED = evidence in a file / capture / log / opened source. LIKELY = strong indirect evidence. HYPOTHESIS = needs a
test. UNKNOWN = nobody has looked yet. **Source keys.** `F:n` = FINDINGS.md line n, `D:n` = DECISIONS.md line n, `path:n` = code,
`cap:<name> EID n` = RenderDoc capture, `[Sx]` = web source (list at the end, with "opened" or "search only"). Game Lua and exe
strings come from the local, gitignored `game_dumps/` and the installed `mgsvtpp.exe`: cited as facts, nothing copied.

## In plain words

The game decides the weather and the time of day. Today each of our effects (shadows, sky, fog, clouds, water, exposure) reads
that decision on its own, through its own little table, or not at all. So they can disagree: clouds that do not dim the sky
light, cloud shadows that stop 100 m away, a sky with a different fog than the ground, water with its own idea of rain and wind,
and in rain most of our lighting switches off without anyone noticing. The proposal: one "world state" per frame, filled once
from the game, with every effect reading it, plus a short list of shared products (sky colour, cloud shadow, air) computed once
and used by everyone.

## Summary

**Five biggest broken links today** (detail in 2.4):

1. **In rain our lighting combine is not used** (L1, VERIFIED): Fox switches to `DR_TonemapRainFilter_ps` (`d7138b85…`), we only
   swap `b94d5406…` (`mgsvcs_core.cpp:2484`, ADR-0025 "other permutations stay Fox", D:1726). Everything living in our combine
   (GT tone curve, screen-space GI, AO split, volumetric fog / shafts, caustics, eye adaptation, waterline weathering) stops while
   it rains, and the image changes look when the rain starts.
2. **Clouds only touch the near sun pass** (L5, VERIFIED): the cloud shadow map is read by `sun_light_ps` alone; not by the fog,
   shafts, ray sun shadows, water, nor Fox's distant-sun pass (`ed19abbe…`, never hooked). Cloud shadows end at the cascade range
   (~100-150 m), and the air under a cloud stays sunlit.
3. **The sky light ignores our sky and our clouds** (L4 + L6, VERIFIED): `g_atmoSkyLight = 0` (`mgsvcs_lightmodel.h:114`); the
   ambient and the ray sky light read Fox's own sky map (Fox's weather sky, not the model sky or the clouds on screen); our clouds
   never darken or tint the shade; the water's atmosphere sun colour is gated by the same flag (`mgsvcs_core.cpp:9318`).
4. **Water and wind live outside the atmosphere state** (L3 + L2, VERIFIED): water detects rain from Fox's rain-combine bind and
   uses a fixed cloud cover of 0.3 (`mgsvcs_water.h:1285-1295`); clouds blow at 8 m/s / 60 deg, the sea at 6.5 m/s / 37 deg (or
   Fox's ocean material); Fox's own `WindGlobal` is not read. Fox's heavy-rain id 5 (`POURING`) is rejected by our reader
   (`mgsvcs_atmo.h:43`), so a downpour (if the game uses it) reads as "weather unknown" = clear.
5. **The sky dome and the ground are finished differently** (L7 + L8 + L9, VERIFIED): the sky keeps Fox's fog column, Fox's
   TppTonemap curve and no eye adaptation (`sky_dome_ps.hlsl:166-182`), while the ground gets our fog, the GT curve and our
   adaptation: a horizon seam and a sky that does not dim with the eye.

**Recommended architecture (one paragraph).** Keep Fox as the only source of *what* the weather and time are (weather ids +
blend, clock, sun / moon constants, its fog and sky coefficients), and extend our existing `AtmoState` into one **world state**
(CPU, 20 Hz read + per-frame smoothing, uploaded as one GPU buffer) that holds every derived quantity in physical units: sun and
moon, one weather table (cloud and aerosol separated, id 5 included), wind, precipitation and slow accumulators (wetness,
puddles), region, and a single brightness anchor tied to Fox's sun. From it a fixed chain of **producers** runs at hooks we
already own (Fox's ambient upsample, sun pass, combine, sky draw): atmosphere LUTs -> sun / moon colour -> cloud field -> cloud
shadow map (Beer shadow map) -> one **sky radiance product** (panorama + SH, with clouds) -> air / aerial perspective -> exposure.
Every **consumer** (sun passes near and far, sky light by screen-space or rays, bounce, lamps, sky dome, fog, sea and rivers,
wet surfaces, film look) reads only the state and these products, never its own table. A single `look` knob blends each term
between a GAME anchor (Fox's brightness and art tints) and a PHYSICAL anchor, so Fox's art direction stays reachable without
per-layer matching. Ray tracing stays a per-term owner candidate that reads the same products (sky radiance as the miss value,
cloud + fog transmittance on shadow rays).

**First three stages** (roadmap 4.10):

1. **S0 + S1 (inside A2): world state v0 and the anchor.** One header with one weather table (merging the six tables in three
   files), accept id 5, day / night from the sun's elevation, a full state log line; then the A2 brightness anchor already planned
   (Fox's sun -> model sky level -> rays). No visible change from S0; S1 is calibrated with the reference.
2. **S2 (A3): our combine also in rain.** A Fox-exact copy of `DR_TonemapRainFilter_ps` (emulator gate on `rain_africa`), then
   the existing layers run in it. Largest consistency fix for its size.
3. **S3 (A3): one sky radiance product feeds the sky light.** SH + panorama of the model sky (matched to Fox in GAME), read by
   our copy of Fox's sky-light pass, the ray resolve, the fog's sky term and the water's out-of-view sky. Off by default, scored
   against the reference. Clouds join this product in S6.

**Questions for the human** (asked in chat as multiple choice; 4.11): default look of Lighting v1; frame-time budget; which
region / weather to perfect first; rain fix before or after the sky light.

---

## Part 1 - What the game itself has (Fox Engine data)

### 1.1 Where Fox's light comes from in one frame

Order from `cap:phase2a_field_exhigh` (Angola night, 1920x1080) unless noted; all VERIFIED at the cited lines.

| # | Pass (Fox source name, PS hash) | EID | What it adds | Source |
|---|---|---|---|---|
| 1 | Light buffers cleared | 8693 / 8696 | two RGBA16F buffers (diffuse, specular) | F:288 |
| 2 | `SSLighting2_SH_MultiBlend_ps` `fae7df54…` (8 box volumes) | 8941-9123 | baked SH probes, half res | F:289 |
| 3 | `SSLighting2_SH_SkyLight_Encode_ps` `0e9ee951…` | 9201 | sky irradiance map `g_sphericalMaps` fills where probes do not | F:290, F:299 |
| 4 | `BilateralUpscale2x2_ps` `21753ba5…` | 9221 | ambient to full res (our producers hook here today) | F:291 |
| 5 | Local lights (stencil + light per lamp) | 13194..; lantern capture 4011-12538 | lamps, drawn **before** the sun | F:307, F:380 |
| 6 | `SunLight_DL_CS_ES_ps` `94ebfbae…` (or `88bb7688…` in rain) | 13203 | sun / moon + 4 cascades + cloud mask + sky reflection | F:224, F:232 |
| 7 | `SunLight_DL_ES_ps` `ed19abbe…` | 13219 | distant sun beyond the cascades, no shadow map (LIKELY) | F:294 |
| 8 | `DR_VolFog_TppTonemap_ps` `b94d5406…` (rain: `d7138b85…`) | 13288 | combine: albedo x light, AO, VolFog atlas, tone curve, alpha = sqrt(L/32) | F:184-198, F:481 |
| 9 | `Sky_Draw_TppBaked_ps` `050f9005…` | 13329 | sky dome + moon from a baked in-scatter table, own tone curve | F:396 |
| 10 | `tpp3dfw_star_ps`, `tpp3dfw_constant_sky` `7e8e97ce…`, `tpp3dfw_generativeClouds` `2d68d478…` | 13384-13424 | stars, painted clouds, noise clouds (LDR, after the curve) | F:397-399, F:409-411 |
| 11 | SSR `bdfd4a5c…` | 13719 | screen-space reflections | F:43 |
| 12 | Forward water / river (`ac5ca67f…`, `a7f926bb…`, ocean `a0f77767…`) | 13842.. (MB 22534-23984) | translucent water after the sky | F:417-446 |
| 13 | Bloom 480x270, DOF, FILTERLUT `be568009…`, grade `47d41359…`, FXAA, HUD, blit | 14480-15989 | post chain | F:139-167, F:825 |

### 1.2 Fox inputs and outputs

| Item | Where it lives | What we know | Proof | Tag | Still UNKNOWN |
|---|---|---|---|---|---|
| Weather ids + blend | Weather struct found by the photo-mode site: `int[3]` at +0x10 (current, transition, target), `float` blend at +0x20 | ids `SUNNY 0, CLOUDY 1, RAINY 2, SANDSTORM 3, FOGGY 4, POURING 5` | `mgsvcs_photo.h:19-20`, `TppDefine.lua` WEATHER table, log lines "atmosphere: weather clear -> cloudy" (game log 2026-10-17) | VERIFIED | whether id 5 is ever used (no shipped Lua in our dump references it; mission scripts not extracted); what the struct shows during a FORCE request |
| Weather scheduler | `TppWeather.lua` -> `WeatherManager` | per-region odds AFGH sunny 80 / cloudy 20, MAFR 70 / 30, MTBS 80 / 20; durations sunny 5-8 h, cloudy 3-5 h, rain 1-2 h, sandstorm / fog 13-20 min; "extra" weathers AFGH sandstorm, MAFR rain, MTBS rain 50 / fog 50, extra interval 5-8 h; helicopter: AFGH none, MAFR / MTBS rain; default blend `interpTime` 20 | script read | VERIFIED (script); LIKELY in play (missions can override) | the clock the durations use (game seconds at x20, or real); unit of `interpTime` (LIKELY s) |
| Requests by missions | `WeatherManager.RequestWeather{priority, userId, weatherType, interpTime, fogDensity, fogType}`, priorities NORMAL / EXTRA / FORCE, `RequestTag`, trap `TppRequestWeatherTagTrapExec` | missions and traps can force weather and pass their own fog density / type; sandstorm and fog are never saved as the mission-start weather (reset to sunny on restore) | `TppWeather.lua` lines 5-24, 61-94; exe strings | VERIFIED | which missions force what |
| Time of day | clock object float seconds at +0xED0, int copy at +0x4C; `TppClock.SetClockTimeScale(20)` | 14 ToD zones blended linearly, ~200 environment parameters (CGWorld) | `mgsvcs_photo.h:14-15`, `TppClock.lua`, `reference/prior_art/cgworld_2015.md` | VERIFIED (clock); HYPOTHESIS (zones on this build) | where the zone parameters live in memory |
| Sun direction + colour | `cPSLight` b3 `[0].xyz` (view space), colour `[1].rgb x cPSScene[23].z` | fits Fox's light buffer to 0.9992-0.9998 in 8 scenes; sun disc radius `cb3[1].w` 0.0436 (~9x real) used for specular | F:232, F:378, F:301 | VERIFIED | - |
| Moon | the same sun pass at night: dim blue (0.039 / 0.056 / 0.080), 26 deg up | moonlight is the sun pass | F:379 | VERIFIED | moon phase source; `dirLightMoonLimitAngle`, `fixedLightDirMoonRise/Set` (exe strings) |
| Sky dome | `Sky_Draw_TppBaked_ps` `050f9005…`: t0 moon, t3 `inInscattering` (512x288 table), t8 dither, t12 `g_tex_fog`; `cPSMaterial` b4, `cPSObject[10].x` | Bruneton-2008-style table lookup x sun intensity, overcast flattening, per-channel tint, Fox's fog column, own TppTonemap + sRGB; values per weather in 1.3 | F:396, our line-for-line copy `sky_dome_ps.hlsl:1-188` | VERIFIED | who writes `inInscattering` and when |
| Sky precompute | `Sky_*` shaders (transmittance, irradiance, single + multiple in-scatter) | refill the baked table when ToD / weather change (LIKELY); exe strings `PrecomputeSky`, `PrecomputeSkyFile`, `GrSkyParameter`, `rayleighScatteringCoefficientOfCloudySky`, `mieScatteringCoefficientOfCloudySky`, `mieAnisotropyOfCloudySky`, `sunColorOfCloudySky`, `sunColorExtinctionOfClearSky` | F:180, D:1532, exe strings | VERIFIED (shaders, strings); LIKELY (role) | update rate; whether files are baked per weather |
| Painted cloud dome | `tpp3dfw_constant_sky` `7e8e97ce…`: `inCloudTexture` 2048² + `inCylCloudTexture` 2048x512 (CPU-uploaded assets), 3.8 km dome | in all 7 captures; drawn after the curve into LDR | F:398, F:407, F:410-411 | VERIFIED | - |
| Generated clouds | `tpp3dfw_generativeClouds` `2d68d478…`: 4-step march of 2D 512² noise slices, 2 km x 500 m dome | in 3 of 7 captures (MB day, Angola night, rain) | F:409, F:411 | VERIFIED | what switches it on (weather / region / time) |
| Cloud shadows | sun PS t4 `g_CloudTexture` + `cb5[9..12]` projection / threshold | the texture is a **1x1 white** in all 7 captures: no Fox cloud shadows on PC; exe has `TppWeatherCloudShadow(Settings)`, `SetCloudShadowTexture`, `SetCloudShadowVisibility` | F:408, exe strings | VERIFIED (data neutral); LIKELY (system exists, unused) | - |
| Ambient probes | `SSLighting2_SH_MultiBlend` volumes, half res | baked per place, time **and weather** (CGWorld); exe `enableWeatherSH`; measured: night under probes ~1.9x the reference, near band 1.2-2x, characters ~2x | F:289, F:381, bench_report R4 | VERIFIED (pass, numbers); HYPOTHESIS (per-weather baking on PC) | whether probes switch with weather in play |
| Sky irradiance map | `g_sphericalMaps` 128x512 RGBA16F, equal-area by normal; `SkyCapture`, `StartSkyCapture`, `SkyAndSHStrech` strings | open-sky ambient = this map (0.996-0.999); far daylight within 0-4 % of the reference (physical) | F:299, F:377, F:381 | VERIFIED | refresh rate; whether it sees clouds |
| Volumetric fog | `g_tex_fog` 1710, 512x256 RGBA16 (128 slices); `cPSScene[24..26]` fogParam + fogColor; entities `GlobalVolumetricFog`, `TppAreaVolumetricFog(Param)`, traps `ChangeTppVolumetricFog`, `OnOffTppVolumetricFog`, `Sahelan_RedFog` | applied in the combine and on the sky (last atlas column) | F:21, F:464, F:198, `sky_dome_ps.hlsl:167-175`, exe strings | VERIFIED | per-pixel sun shadowing of Fox's fog (ADR-0034: unknown) |
| Sun shadows | 8192² atlas, 4 cascades 2x2 (night: 13 / 29.5 / 55.6 / 96.7 m), range sphere 54.9 m ahead r 33.3 m + 15 m fade, `CascadeShadowRangeScale` 2; per-level `shadowRange`, `shadowRangeExtra`, `hiResShadowRange`, `isCascadeBlend` | no sun shadow beyond ~150 m (19-35 % of far sunward terrain should be shadowed); casters front-face culled (video) | F:301, F:381, `analysis/fox_quality_settings.md`, D:650, `reference/prior_art/gpu_breakdown_video_aB5qxp6SPPQ.md` | VERIFIED (atlas, gap); LIKELY (culling) | - |
| Distant sun | `SunLight_DL_ES_ps` `ed19abbe…` after the cascaded pass | lights every non-sky pixel outside the cascade box (stencil split, 74-112 m), shadow = 1, no cloud texture; rain uses `SunLight_DL_ps` `5be2263f…` | F:294, R4 (`analysis/rain_combine_distant_sun_recon.md`) | VERIFIED (2026-10-17) | which matrix builds the cascade box |
| Local lights | `SSLighting2_Point/Spot` (+ NoShadow), 1 spot 1024² + 1 point 2048x1024 shadow slot per frame; lumens + Kelvin per light | falloffs ported, median 1.001-1.002; 7-16 % of lamp-lit pixels lit through geometry | F:309-327, F:380-381, CGWorld | VERIFIED | per-light shadow flag location |
| Exposure | `cPSScene[23].z` (e.g. 7.94e-5 clear day; 9.48e-5 overcast sky draw; 0.0618 lantern room at dusk); meter `Tonemap_Lum_Lacc` (sky masked); 32x32 reduction; strings `minExposure`, `maxExposure`, `useDefaultExposureValue`, `SetLightAdaptationFromLACC`, `beatExposureCompensation` | Fox spans ~9-10 stops between a sunny exterior and a lantern room (log2(0.0618 / 7.94e-5)); artists add EV corrections for day / interior / night (CGWorld) | F:174, F:378, F:387, `cap:sky_overcast_day` sky draw cb2[23], video notes, exe strings | VERIFIED (values); HYPOTHESIS (EV correction tables) | where min / max exposure are set |
| Tone curve + grade + bloom | TppTonemap in the combine (T 0.60, b 0.45, a ~4.9) and in the sky (`cPSMaterial[1]` 4.866 / 0.6 / 0.453); FILTERLUT two 16³ LUTs blended per area (S-curve, clips the top eighth); bloom 480x270 | the grade input has no HDR luminance left (alpha 0) | F:192, F:206-214, F:829-831, 1.3 | VERIFIED | - |
| Rain + wetness | rain combine `DR_TonemapRainFilter[_NoIR]_ps` (`d7138b85…`, `ecc2ed58…`): world-XZ floor ripple normals, reflection cube, `inViewportCaptureMap` = rain depth capture (shelter); rain streak particles `5554d515…`; `TppFloorRainSplash`, `SetWetEffect`, `SetCameraRainDropRate`, `TppRainFilter*` strings; materials have a wet mask + vertex colour (CGWorld) | wetness = a G-buffer pass (EID 11356, gloss) + the combine's sheen; `inViewportCaptureMap` is a shelter map of blocker quads, not scene depth (R3, 2026-10-17) | F:481-486, R3 (`analysis/rain_combine_distant_sun_recon.md`), CGWorld, exe strings | VERIFIED (passes, R3) | does wetness persist after rain stops; does POURING use another permutation |
| Wind | per-level `WindGlobal` entity with `WindParameter {velocity, decayRate, influenceOfGlobal, rotTurbulentCycle/Rate, speedTurbulentCycle/Rate}` (Ground Zeroes data file `ombs_common_weather.fox2`); exe: `WindManager`, `WindArea`, `ChangeGlobalWind`, `SimWindControl`, `SetOceanWindSpeed/Direction`, cloud `domeWindInfluence` / `cylWindInfluence` | the ocean material carries a wind vector (our water reads `[1].xy`) | `game_dumps/gz/...ombs_common_weather.fox2` strings, exe strings, F:515-517 | VERIFIED (names, ocean wind); LIKELY (TPP uses the same entity) | the live global wind in memory |
| Thunder / lightning | exe: `TppWeatherThunder(Body/Effect)`, `ThunderLightning`, `SetWeatherThunderAutoGeneration`, `SetThunderSpotLight{Default,ShadowEnable,SpecularEnable}`, `TppTrapExecThunderLightningCallbackDataElement` | Fox has a thunder system with a flash light that can cast shadows | string scan of `mgsvtpp.exe` 2026-10-17 | VERIFIED (names); HYPOTHESIS (used in TPP storms) | whether any TPP weather or mission triggers it |
| Sandstorm | `TppWeatherSandStormData`, `WeatherSandStorm(Effect)`, `Primitive_TppFxSmoke_Sandstorm`, `TppSandWind`, `SetSandWindEnable` | particles + sand wind; sky / fog parameters per weather | exe strings | VERIFIED (names) | the GPU side (no sandstorm capture) |
| Water: sky + sun inputs | ocean `TppFourierOceanHQ`: hand-tuned ambient / sky colours (no sky input), VolFog, own TppTonemap, sun dir `cb5[9]`; river `ac5c…`: scene copy, cube, hemisphere ambient `cb3[0..1]`, Fox screen ripples; river models `a7f9…` / `f108…` | rivers "reflect a clear-day cubemap recoloured for time and weather" (CGWorld) | F:456-469, CGWorld | VERIFIED | - |
| Helicopter sky | `TppEffectWeatherParameterMediator.SetParameters{addTppSkyOffsetY = 1320, setTppSkyScale = 0.1, setTppSkyScrollSpeedRate = -20}` in helicopter space | the ACC sky is moved and scaled | `TppWeather.lua` line 96-98 | VERIFIED | effect on `Sky_Draw_TppBaked` constants |

**Draw-order conflict found.** `cap:water_ocean_mb` draws the sky at EID 22046, before the ocean (22534+)
(`analysis/frames/rdc_sky_water_ocean_mb.txt:9`), while F:463 says the sky is not in the frame when the ocean draws
(`water2_ocean_mb`). `water_skypano_cs.hlsl:2` cites a FINDINGS section "Real sky in the reflections" that does not exist. LIKELY
the sky is drawn first in the day capture; recon item R6 below.

### 1.3 Fox's sky constants by weather and time (sky draw, PS b4 `cPSMaterial`, b5 `cPSObject`)

Raw values VERIFIED from `analysis/frames/rdc_sky_*.txt`; the meaning column is LIKELY (matches `sky_dome_ps.hlsl` and the exe's
parameter names).

| Constant (meaning) | clear day | twilight AFR | night AFGH | overcast day | MB "day" (`water_ocean_mb`) |
|---|---|---|---|---|---|
| `[0].xyz` Rayleigh beta (1/km) | 0.0058 / 0.0135 / 0.0331 | same | same | **0.04 grey** | **0.04 grey** |
| `[2].x` Mie g | 0.873 | 0.873 | 0.873 | 0.077 | 0.077 |
| `[3].w` sun intensity in the sky | 1.57e5 | 79.4 | 31.4 (moon) | 2.36e5 | 6.28e4 |
| `[4].xyz` sun colour | 2.9e6 / 2.52e6 / 1.86e6 | 341 / 275 / 242 | 338 / 283 / 237 | 1.95e6 grey | 4.56e5 grey |
| `[0].w, [4].w, [6].w` sky tint R / G / B | 1.25 / 1.12 / 1.10 | 1.62 / 2.66 / 3.24 | 2.0 / 3.5 / 4.0 | 1 / 1 / 1 | 1 / 1 / 1 |
| `[7].x` night sky glow | 15706 | 1409 | 104 | 23560 | 6283 |
| `[1].xyz` sky tone curve (a, T, b) | 4.866 / 0.6 / 0.453 | same | same | same | same |
| `cPSObject[10].x` overcast flattening | 0 | 0 | 0 | **1** | **1** |

Read: Fox's weather sky is one atmosphere whose coefficients switch to a grey "cloudy sky" set, plus a hand tint that lifts and
blues twilight and night (CGWorld: "night brighter than reality", "sunset red boosted"). `cPSObject[10].x` is a direct,
per-frame Fox signal of overcast (whether it blends during a transition: UNKNOWN).

### 1.4 What Fox's light measures against reality (from our reference, F:372-387, bench_report)

| Term | Fox vs offline reference | Tag |
|---|---|---|
| Sun direct | equal (gate 0.995-0.999) | VERIFIED |
| Open-sky daylight ambient (far, >40 m) | within 0-4 % | VERIFIED |
| Near band 0-10 m, characters | 1.2-2x too bright (no self-occlusion) | VERIFIED |
| Night under probes | ~1.8-1.9x (campfire); camp lamps 1.20 overall | VERIFIED |
| Interiors (one-window hut) | Fox ~60x physical, ours ~16x (human: "keep today's look") | VERIFIED |
| Far sun shadows | none beyond ~150 m (19-35 % should be shadowed) | VERIFIED |
| Lamps without shadow maps | light 7-16 % of pixels through geometry | VERIFIED |

So Fox's **sun** is the trustworthy absolute anchor, its **daylight sky** is a good GAME anchor, and its **nights and near
shade** are art lifts, not physics.

### 1.5 Gaps and recon items (no new capture was made for this report)

| # | Gap | Why it matters | How to answer | Needs the human |
|---|---|---|---|---|
| R1 | Does the game use weather id 5 (POURING)? | our state treats it as unknown | photo-mode weather list sweep with the log line of S0; grep mission Lua once packs are extracted | yes (one run); **PARTLY ANSWERED 2026-10-17 (static)**: Lua `RequestWeather` and the save restore both reject ids >= 5; random change not checked (`analysis/ghidra_recon.md` §1) |
| R2 | Sandstorm, fog, heavy rain GPU frames | no capture exists for 3 of the 5 weathers | RenderDoc capture or plugin snapshot in AFGH sandstorm, MB fog, MAFR rain at noon | yes |
| R3 | `DR_TonemapRainFilter_ps` in full | S2 ports it | `tools/rdc_dump_shader_asm.py` on `rain_africa.rdc` EID 19400 (offline) | no; **ANSWERED 2026-10-17**: `analysis/rain_combine_distant_sun_recon.md` |
| R4 | Distant sun `ed19abbe…` | S5 needs cloud shadows beyond the cascades | asm dump from `phase2a_field_exhigh.rdc` EID 13219 (offline) | no; **ANSWERED 2026-10-17**: `analysis/rain_combine_distant_sun_recon.md` |
| R5 | Wind and thunder live values | one wind; lightning | find `WindGlobal` / `TppWeatherThunder` objects by the photo-mode method (pattern scan near their string references) or through the Lua bridge (ADR-0046) | maybe (a storm); **PARTLY ANSWERED 2026-10-17 (static)**: live wind vector = `WindParameter`+0x40, sea wind at ocean global +0xD2C8..D2D4, thunder auto flag = effect slot 9 +0xC5; stable wind pointer and flash value still open (`analysis/ghidra_recon.md` §2-4) |
| R6 | Sky before / after the sea | the sea's sky panorama assumes "after" | re-run `tools/rdc_find_sky.py` on `water2_ocean_mb.rdc` and compare EIDs with the ocean draws | no |
| R7 | Durations clock, `interpTime` unit | transition shaping | log `blend` per frame through one photo-mode weather change (S0 log) | yes (one run) |
| R8 | `generativeClouds` switch | only matters for GAME look of clouds | compare cbuffers of the 3 captures with it vs 4 without | no |
| R9 | Fox's per-weather fog density in `cPSScene[24..26]` | GAME anchor for our fog | log the rows in S0 across a weather sweep | yes (same run as R1) |

---

## Part 2 - What we have built so far

### 2.1 Inventory

Term = ADR-0044's five (sun, sky light, bounce, lamps, air) plus water and exposure. Status and verdicts from STATE.md (2026-10-16),
`docs/state_history/STATE_2026-10-16.md`, DECISIONS. Costs only where measured.

| Piece (files) | Term | Reads from the shared state | Ignores | Status (human verdict) | Cost | Known problems |
|---|---|---|---|---|---|---|
| Atmosphere state `atmo_update` (`mgsvcs_atmo.h:22-90`, `AtmoState` `mgsvcs_lightmodel.h:92-104`) | all | Fox weather ids + blend, clock, 20 Hz | id 5, Fox fog rows, Fox overcast signal, wind, region | WIP (stage 1-2 built 10-12) | CPU, negligible | tables spread over 3 files; day from fixed hours 6.0 / 18.5 (`mgsvcs_lightmodel.h:127-128`) |
| Weather shapes the light: diffuseness d -> PCSS softness x softMul, shadow fade, ray sun cone (`mgsvcs_atmo.h:57-66`, `mgsvcs_core.cpp:6666-6682`) | sun | d per weather id | clouds' real optical depth (off when clouds draw) | A1: **KEEP** (human 10-14) | 0 | d is a table, not physics |
| Hillaire sky model, 5 passes (`atmo_sky_cs.hlsl`, `atmo_sky.hlsli`) | air | haze per weather, sand tint, Fox sun copy, Fox sky map (match) | clouds, Fox's cloudy-sky coefficients | PROVISIONAL (always computed, `g_atmoSkyOn = 1`) | not measured | matched to Fox's clear sky at 3 directions; SH (pass 4) unused by the sky light |
| Visible sky copy (`sky_dome_ps.hlsl`, `skydome_bind` `mgsvcs_atmo.h:538-595`) | air (sky dome) | model LUT, overcast per weather, clouds image | our fog, GT curve, eye adaptation | Sky row PHYSICAL: NEEDS TEST; rain sky hand-back (ADR-0044 am. 4): NEEDS TEST, card A3 | not measured | Fox fog column + Fox curve on the sky (L7, L8) |
| Sunlight colour through the model air (`sun_light_ps` `g_sunP3.y`) | sun | model transmittance, day | the distant sun pass | NEEDS TEST (A1 2.1 not reached) | ~0 | colour seam at the cascade boundary (L20) |
| Soft sun shadows PCSS (ADR-0032, `sun_light_ps.hlsl`, `sun_shadow_soft.hlsli`) | sun | softMul, fade | - | PROVISIONAL ("work", "more or less", 10-08) | 1.4-1.6 ms worst, offline 1440p | far field none (Fox gap) |
| Contact shadows, Bend (ADR-0027) | sun | - | - | DONE ("Looks much better", 10-04) | not measured | - |
| Cloud shadow map (ADR-0044 B2: `atmo_cloudshadow_cs.hlsl`, `mgsvcs_cloudlight.h`) | sun | cloud model, weather base height | - | NEEDS TEST (snapshots 155624 / 155649: dark patch with no matching visible cloud) | not measured | only the near sun pass reads it (L5) |
| Volumetric clouds C2 (`cloud_march_cs.hlsl`, `cloud_common.hlsli`, `mgsvcs_clouds.h`) | air | weather table (own), haze, day, LUTs | wind of the state (own 8 m/s), sky light products | WIP: "glowing white blobs" (10-14) | in game not measured; offline full-res 8-17 ms @720p | look; ENHANCED preset turns it on (`mgsvcs_ui.h:247`) |
| Volumetric fog + distance haze, stage 4 (`atmo_fog_cs.hlsl`, `atmo_fog_run`) | air | haze, ground fog per weather, sun shadow atlas, sky SH, 4 lamps, sun colour | cloud shadows, Fox's fog density | NEEDS TEST (A1 steps 1.4 / 2.4 / 5.3 not reached); ENHANCED preset picks it (`mgsvcs_ui.h:233`) | not measured | sky dome not covered (L7); off in rain (L1) |
| Light shafts (ADR-0034, `sun_shafts_cs.hlsl`) | air (cheap "Sunbeams") | Fox fog transmittance (ADR-0035 A7) | the state | PROVISIONAL (works, 10-08) | 0.8-1.2 ms offline 1440p | redundant once the fog is validated |
| Fox fog kept (`[lighting]` / combine param 35 = 0.2, `mgsvcs_core.cpp:9060`) | air | - | - | default | - | double fog risk when both run |
| GTAO (ADR-0014) | sky light (contact) | - | - | DONE | - | - |
| Screen-space GI + bitmask AO (ADR-0029, `ssilvb_cs.hlsl`) | bounce | the lit frame | - | DONE; strength 6 -> 1.5 (A2 step 2, one scene) | not measured | in rain off (L1) |
| Ray sky light (ADR-0042, `rt_vis_cs`, `rt_resolve_cs`, `mgsvcs_rt.h`) | sky light | Fox sky map at the bent normal (model only if `g_atmoSkyLight`) | clouds, model sky | DONE for sky light ("working great", 10-12); stand-alone B1: verdict pending (edge strip) | rays 1.3-2 ms + BLAS / TLAS 1.5-1.8 ms; all layers 14-17 ms at 8 rays | reads Fox's clear sky map (L15) |
| Ray bounce + light memory (`rt_rad_cs`, `rt_vis_cs` u2, AMB_CAP) | bounce | the lit frame | - | WIP (B4 verdict pending) | in the 14-17 ms | memory lifetime 30 s across ToD jumps |
| Ray sun shadows | sun | d -> cone | - | off ("made the image worse", 10-13) | part of the ray pass | leaf cards stochastic, 2-frame lag |
| Ray lamp shadows | lamps | - | - | off, untested | part of the ray pass | - |
| Interior lift (ADR-0044 A2 step 3) | sky light (art) | rays' sky visibility | - | NEEDS TEST (off) | ~0 | also lifts lamp bounce next to lamps |
| Lamp shadows (`local_light_ps.hlsl`, ADR-0035 B1) + housing fix | lamps | - | - | NEEDS TEST | not measured | - |
| Eye adaptation `[exposure]` (`exposure_update`, `mgsvcs_core.cpp:8818-8860`) | exposure | Fox exposure `[23].z` | the sky dome, water, rain combine (k goes to our combine only, `:8892`) | off by default (`mgsvcs.ini:593`); menu NATURAL | 0 | one of 3 exposure controllers (L10) |
| Exposure lock | exposure (tool) | - | - | developer tool | 0 | - |
| GT tone curve (`[tonemap] curve = 1`) | exposure / display | - | - | DONE ("a big improvement", 10-05) | 0 | sky and rain keep Fox's curve (L8, L1) |
| Film print + FILTERS (ADR-0047) | post | its own per-frame print timing | the state's exposure | DONE | not measured | a 3rd brightness controller (lab timing) |
| Sea sky panorama (`water_skypano_cs.hlsl`) | water | the frame copy's sky pixels | model sky for directions out of view (Fox palette instead) | NEEDS TEST (never verified visually) | not measured | L16 |
| Water reflection chain (`water_reflect.hlsli`, ADR-0037 am. 24) | water | SSR -> [DXR reserved] -> voxel -> sky | - | NEEDS TEST (rivers off by default, sea on) | not measured | - |
| Water weather (`mgsvcs_water.h:234-309`) | water | rain = Fox rain-combine bind (eases 15 s in / 25 s out), cloud = **0.3 fixed**, wind x1.6 in rain + gusts | the atmosphere state | NEEDS TEST | ~0 | L3 |
| Caustics in step with the atmosphere (`reflect_sync`) | water | model transmittance only if `g_atmoSkyLight` (`mgsvcs_core.cpp:9318`) | - | NEEDS TEST | - | silently off by default (L4) |
| Wet banks (ADR-0037 am. 11), waterline weathering, rain rings (`river3_rain_ripples` 0, `rain_ripples` 1) | water / wet | river surface, rain level of the water | precipitation of the state | NEEDS TEST | - | not tied to rain wetness |
| Strand hair (ADR-0048/49/52) | consumer | sun | - | ARCHIVED 10-17 | - | - |
| Footprints / mud (ADR-0043) | consumer | - | rain state | PARKED | - | "mud and rain still darken" comes from Fox |
| Voxel AO / band / RTGI / path tracing (ADR-0038/0039), ambient takeover `sky_light_ps` (Legacy) | sky light / bounce | - | - | ARCHIVED (voxel ambient tracing "made the image worse", 10-13) | - | kept in developer tools |
| Radiance cache + sky occlusion (ADR-0036, `sky_vis_cs.hlsl`) | sky light | - | - | ARCHIVED ("the gains do not make up for the issues") | - | - |

### 2.2 The weather tables we have today (all copies)

| Quantity | Where | clear | cloudy | rain | sandstorm | fog | POURING (5) |
|---|---|---|---|---|---|---|---|
| diffuseness d | `mgsvcs_lightmodel.h:108` | 0 | 0.55 | 0.85 | 0.9 | 0.8 | rejected -> 0 |
| haze (Mie x) | `:116` | 1 | 2 | 3 | 8 | 12 | -> 1 |
| overcast (sky hand-back) | `:122` | 0 | 0.6 | 1.0 | 0.7 | 1.0 | -> 0 |
| ground fog (x1e-3 /m) | `:132` | 0 | 0.3 | 2 | 10 | 20 | -> 0 |
| ground fog height (m) | `:133` | 50 | 60 | 40 | 80 | 40 | -> 50 |
| cloud cover / type / wetness / cirrus / base (m) | `mgsvcs_clouds.h:31-35` | 0.32 / 0.55 / 0 / 0.7 / 1500 | 0.62 / 0.65 / 0.25 / 0.4 / 1400 | 0.97 / 0.4 / 0.9 / 0 / 900 | 0.35 / 0.45 / 0 / 0.3 / 1800 | 0.75 / 0.15 / 0.3 / 0 / 500 | -> clear |
| water rain / cloud | `mgsvcs_water.h:1285-1295` | from Fox's rain combine / 0.3 | | | | | |
| wind | clouds `mgsvcs.ini:129-130` 8 m/s 60 deg; sea `:787-790` 6.5 m/s 37 deg or Fox ocean material | | | | | | |
| Fox's own overcast signal | sky `cPSObject[10].x` | 0 | ? | ? | ? | ? | ? |

Read (VERIFIED values, LIKELY reading): cloudy agrees across tables (0.55 / 0.6 / 0.62). Sandstorm and fog look inconsistent
(cover 0.35 but overcast 0.7 and d 0.9) because one number mixes two physical things: **cloud** optical depth and **aerosol**
(dust, fog droplets) optical depth. Both diffuse the sun; only clouds belong in the cloud field. The new table splits them (4.3).

### 2.3 Current data flow (state -> producers -> consumers), broken links marked `x Ln`

```
FOX (read-only)                  OUR STATE (AtmoState)           PRODUCERS                         CONSUMERS
weather ids 0..4 + blend --20Hz--> ids, blend --- x L2 (id 5) 
clock (+0xED0) ------------------> todHours -> day (fixed 6.0 / 18.5 h) x L12
                                     |-- d table --------------------------------------------> PCSS softness, shadow fade, ray sun cone
                                     |-- haze, sand ----> atmo_sky_cs LUTs (match Fox clear sky)
                                     |                      |-> sky_dome_ps (shape; Fox fog, Fox curve)      x L7 x L8 x L9
                                     |                      |-> sun colour --------------------------------> near sun pass only     x L20
                                     |                      |-> sky SH ---- x L4 (flag 0) ----------------> sky light (ambient, rays)
                                     |                      |-> clouds lighting, fog sky term, water transmittance (x L4: gated)
                                     |-- cloud table ---> clouds C2 ----> sky_dome composite                x L6 (no sky light / exposure)
                                     |                      |-> cloud shadow map ---> near sun pass only     x L5 (fog, far, rays, water)
                                     |-- fog tables ----> atmo_fog_cs ----> our combine (x L1 in rain) ----> ground only (x L7 sky)
Fox sky map g_sphericalMaps -------------------------------> Fox ambient, rt_resolve (bent normal)          x L15 (no clouds, no model)
Fox rain combine bind -----------> water rain level (own) --> waves x1.6, rings                             x L3 (own weather, cloud 0.3)
Fox ocean material wind ---------> sea wind; clouds own wind; Fox WindGlobal unread                         x L3 (three winds)
Fox exposure [23].z -------------> eye adaptation k -------> our combine only                               x L9; film timing separate x L10
Fox fog rows [24..26], cPSObject[10].x overcast ------------> (sky dome only)                               x L13 x L14
Fox thunder light ------------------------------------------> nothing                                       x L19
```

### 2.4 Broken or missing links

| # | Link | Evidence | Tag | What it does to the picture |
|---|---|---|---|---|
| L1 | Our combine is not used in rain | `mgsvcs_core.cpp:2482-2498` (only `b94d…`), F:481, D:1726 | VERIFIED | GT curve -> Fox curve, no screen GI / AO split / our fog / shafts / caustics / weathering / eye adaptation while it rains |
| L2 | Weather id 5 rejected | `mgsvcs_atmo.h:43` (`< 5`), `TppDefine.lua` POURING = 5 | VERIFIED (code); UNKNOWN (use) | a downpour would read as unknown -> clear defaults |
| L3 | Water weather + wind outside the state | `mgsvcs_water.h:234-309`, `mgsvcs_clouds.h:20-21`, `mgsvcs.ini:787-790` | VERIFIED | sea / rivers react to rain only through Fox's rain combine; fixed cloud 0.3; clouds and waves blow different ways |
| L4 | Model sky not used as sky light | `mgsvcs_lightmodel.h:114`, `atmo_sky_for_light` `mgsvcs_atmo.h:267-270`, `mgsvcs_core.cpp:9318` | VERIFIED | sky light = Fox's map; the water's sun-colour sync is off too |
| L5 | Clouds feed only the near sun pass | grep: cloud shadow only in `sun_light_ps.hlsl:286-315`; no hook on `ed19abbe…` (`mgsvcs_core.cpp:6065-6072`) | VERIFIED | shadows end at the cascades; air, water, far land and rays ignore clouds |
| L6 | Clouds not in the sky light, sky brightness or exposure | sky SH has no clouds (`atmo_sky_cs.hlsl` pass 4); cloud image only in `sky_dome_ps.hlsl:155-165` | VERIFIED | the shade follows Fox's weather sky, not the clouds you see (a dark cloud deck over a "clear" Fox sky map, or the reverse) |
| L7 | Sky dome fog != ground fog | `sky_dome_ps.hlsl:167-175` (Fox's fog column) vs `atmo_fog_cs` in the combine | VERIFIED | horizon seam where mountains meet the sky (A1 card step 1.3) |
| L8 | Two tone curves | GT in our combine (`mgsvcs.ini:423`), Fox TppTonemap in the sky (`sky_dome_ps.hlsl:178-182`) and the rain combine | VERIFIED | sky highlights and ground highlights roll off differently |
| L9 | Eye adaptation on the ground only | `mgsvcs_core.cpp:8892` (combine params only) | VERIFIED | with NATURAL the sky does not dim with the eye |
| L10 | Three brightness controllers | Fox meter; our eye adaptation; film lab timing (ADR-0047 point 4); plus the interior lift | VERIFIED | they can fight (night lift vs adaptation vs print timing) |
| L11 | Six weather tables, mixed meanings | 2.2 | VERIFIED | inconsistent sandstorm / fog; every new layer adds a table |
| L12 | Day / night from fixed hours | `mgsvcs_lightmodel.h:127-128`, `mgsvcs_atmo.h:73-81` | VERIFIED (code); HYPOTHESIS (visible error) | sun / moon switch at the wrong time if Fox's sun differs |
| L13 | Fox's overcast signal unused outside the sky dome | `cPSObject[10].x`, `cPSMaterial[0]` cloudy coefficients (1.3) | VERIFIED | our clouds / fog / sun do not calibrate to what Fox's weather sky says |
| L14 | Fox's fog density unread by our fog | `atmo_fog_cs` cb has no Fox fog (`mgsvcs_atmo.h:683-686`) | VERIFIED | GAME-look fog cannot be matched per weather / region; `RequestWeather` fog args lost |
| L15 | Rays see Fox's sky map | `rt_resolve_cs.hlsl` header, `mgsvcs_rt.h:1989` | VERIFIED | ray sky light = Fox's weather sky, blind to our clouds and model sky |
| L16 | Sea's out-of-view sky = Fox palette | `water_skypano_cs.hlsl:1-9` | VERIFIED | reflections of the sky behind you disagree with the screen |
| L17 | No wetness of ours from rain | grep: no precipitation input outside water; footprints have no rain input | VERIFIED | wet look exists only inside Fox's rain combine and our river banks |
| L18 | Lamps vs sun balance has no rule | lamps are Fox lumens x exposure; interior lift multiplies lamp bounce (bench_report 2026-10-16 (3)) | LIKELY | dusk: lamps may read too weak or too strong once sky / exposure change |
| L19 | Thunder flash reaches none of our layers | exe strings (1.2); no code | HYPOTHESIS (if Fox flashes) | clouds and fog would not light up with lightning |
| L20 | Distant sun ignores our sun colour, fade and clouds | not hooked (L5) | LIKELY | near / far colour step with Sunlight colour PHYSICAL |

---

## Part 3 - What the best modern solution is (outside research)

Cost column: our own measurements first (RTX 4060 Laptop; the human plays at 2560x1440, ~1.8x the pixels of 1080p), published
numbers second (tagged with their hardware). "Have" = what of it exists in Part 2.

### 3.1 Sky and atmosphere

| Technique | What it gives | Cost | Fox inputs | Have | Licence | Hook risk | Tag / source |
|---|---|---|---|---|---|---|---|
| Hillaire 2020 LUTs: transmittance, multiple-scattering LUT, sky-view LUT (lat-long, non-linear latitude for the horizon), aerial-perspective froxel volume (RGB in-scatter + grey transmittance, for opaque **and** translucent) | physical sky from ground to space, any number of suns, media changeable at runtime (weather) | slide 22 (NVIDIA 1080, 720p): sky + atmosphere 0.14 ms, total 0.31 ms (LIKELY reading: the extracted slide text mixes the PC and mobile columns); ours unmeasured | sun / moon dir + intensity, weather -> media | passes 0-4 (no AP volume) | paper; reference code **MIT** | low (own compute) | VERIFIED [S1][S2][S3] |
| Bruneton 2008 / 2017 precomputed scattering | 4D tables; 2017 adds solar spectrum, ozone, custom density profiles, light-shaft equations | precompute heavy, lookup cheap | same | Fox's own sky is this family (`inInscattering`) | **BSD-3** | none (it is the GAME look) | VERIFIED [S4] |
| Frostbite 2016 (Hillaire): sky + atmosphere + clouds as one physically based system for ToD and weather at 60 fps | the unified model this design follows | - | - | - | talk | - | LIKELY [S5] (search only) |
| Night sky (Jensen 2001) | moon lit by the sun, stars by magnitude / temperature, airglow, zodiacal light, coupled with the atmosphere | low | moon dir, ToD | Fox's stars (keep), Fox's night tint | paper | low | VERIFIED (abstract) [S9] |
| Twilight / earth shadow | comes out of the LUTs with the sun below the horizon; our clouds already use the earth's shadow | 0 | sun elevation | yes | - | - | VERIFIED D:1573 |

### 3.2 Clouds

| Technique | What it gives | Cost | Fox inputs | Have | Licence | Hook risk | Tag / source |
|---|---|---|---|---|---|---|---|
| Nubis 2015/2017 (Horizon): 2.5D layer, weather map (~100 km², R / G coverage noise, B cloud type), coverage applied as erosion so clouds inflate during transitions, 54-96 steps, 5-tap light cone, adaptive LOD | art-directable cloudscapes that change with weather | **22 ms -> 1.2 ms** on PS4 with reprojection + LOD + "light only in cloud" + horizon / depth culling | weather + ToD | C2 is this family | talk | low | VERIFIED [S6] |
| Nubis atmosphere coupling | cloud buffer = direct light, atmospheric blend factor (AP sampled at the depth where alpha reaches 0.5), ambient, alpha; crepuscular rays used as a **mask on the Mie in-scatter**, not added on top | small | - | partly (AP over clouds in `sky_dome_ps`) | talk | low | VERIFIED [S6] |
| Nubis Evolved / Cubed (2022-23) | voxel clouds you fly through, SDF-accelerated march, superstorms with internal lightning | high | - | no | talk | high (not needed: Snake stays on the ground, helicopter rides are cutscene-like) | LIKELY [S7] (search only) |
| RDR2 (Bauer 2019) | one voxelized raymarch of scattering / transmittance used for **the main view, reflection maps and a sky irradiance probe grid** | console-budget (not public here) | - | no (our pieces are separate) | talk | medium | VERIFIED (abstract) [S8] |
| Hillaire 2020 clouds (UE) | quarter res + TAA upsampling ("instant but blurrier"); cloud occlusion for sun shafts and sky top / down AO; **Beer shadow map** (front depth, mean extinction, max optical depth, R11G11B10) instead of ESM; per-step atmospheric transmittance for sunsets | small (one 2D map) | sun dir | R16 transmittance map (B2) | MIT ref code | low | VERIFIED [S2] |
| Reprojection without smear | Nubis 1/16-pixel reprojection; ours: quarter-pixel march reprojected by the cloud's own distance, offline mean error 1.1/255 vs full res while turning | - | camera rows | yes (C2) | - | low | VERIFIED [S6], D:1584 |

### 3.3 Volumetric fog and air

| Technique | What it gives | Cost | Fox inputs | Have | Licence | Hook risk | Tag / source |
|---|---|---|---|---|---|---|---|
| Froxel volumetric fog (Wronski 2014, Hillaire 2015) | camera-aligned 3D grid; lights and media injected, integrated front to back; any number of lamps | UE: ~1 ms PS4 (High), ~3 ms GTX 970 (Epic); shadowed local lights ~3x each | sun shadow atlas, lamps, sky light | no froxels: per-pixel half-res march (`atmo_fog_cs`) | talks | medium (cost) | VERIFIED (UE doc) [S10]; LIKELY [S11][S12] (search only) |
| Temporal reprojection of the fog grid | stability at low resolution, but **trails behind fast lights** (UE doc) | - | motion | no (human: no smear) | - | - | VERIFIED [S10] |
| Height fog + analytic far tail | cheap distance haze | ~0 | haze, fog height | yes (analytic tail) | - | - | VERIFIED `atmo_fog_cs.hlsl:1-10` |
| God rays as a by-product | a shadowed march gives shafts for free; Nubis masks Mie with the shaft term | 0 extra | shadow atlas, cloud shadow | yes (fog march sees the atlas); clouds missing | - | - | VERIFIED [S6] |
| Fog fades with cloud cover (Far Cry 6) | avoids washed-out overcast | 0 | cloud cover | no | - | - | VERIFIED [S13] |

### 3.4 Weather as a system (how others drive one state)

| Engine / game | State and transitions | What the state drives | Tag / source |
|---|---|---|---|
| Decima, Horizon (Nubis 2017) | weather states per zone (10 regional zones + 70 small ones such as bandit camps), a chance-based scheduler limited by time of day, encounter overrides; "a simple lerp" between states over **10-30 s** | cloud coverage / type maps, lighting | VERIFIED [S6] |
| Fox (MGSV) | per-region probabilities, durations, extra weathers, priorities and tags; blend `interpTime` 20 | sky coefficients, fog, rain combine, particles, probes (per weather, CGWorld) | VERIFIED (1.2) |
| Far Cry 6 (Dunia) | a weather manager with presets ("Broken Clouds", "Thunderstorm"), hourly forecasts per region (up to 5 day cycles), per-region min / max curves, mission overrides | clouds blend between states and feed **cubemap relighting** (reflections follow weather); fog fades with cloud cover; cloud cover capped in storms; Bruneton sky + Preetham sun with humidity / turbidity LUTs; probes store ToD only, so **indirect light fades with cloud cover**; wetness: static (wetness shadow map) + dynamic (ray casts), puddle decals writing porosity, rain impacts + wind ripples | VERIFIED [S13] |
| RAGE, RDR2 | one integrated atmosphere / cloud / fog system, artist controls on top | view, reflection maps, sky irradiance grid | VERIFIED (abstract) [S8] |
| Ghost of Tsushima | wind as one vector (hero -> goal) favouring "volume over accuracy" | grass, trees, cloth, particles | LIKELY [S14] (search only) |
| Forza Horizon 5 | regional + seasonal weather, storms visible from afar; skies from captured 12K timelapses | sky, VFX, volumetric lighting | LIKELY [S15] (search only) |
| The Witcher 3 | region-weighted random weather (swamps foggy / rainy, coasts stormy) | clouds, fog, particles, gameplay | VERIFIED (no tech detail) [S16] |
| MSFS 2020 | live gridded weather data -> volumetric clouds | clouds, wind | LIKELY [S17] (search only) |
| Death Stranding (Decima, Kojima Productions) | no public talk on timefall rendering found | - | UNKNOWN [S18] |

Pattern (LIKELY, from all rows): **one weather manager, presets per region, a blend in seconds, and every renderer reads
derived parameters from it.** Fox already has the manager; what MGSV lacks is the derived-parameter layer for modern effects.

### 3.5 Wet world

| Technique | What it gives | Cost | Fox inputs | Have | Licence | Hook risk | Tag / source |
|---|---|---|---|---|---|---|---|
| Lagarde wet surfaces (Water drop 3a/3b) | `factor = lerp(1, 0.2, (1 - metal) x porosity)`; `diffuse *= lerp(1, factor, wet)`; gloss toward smooth with half that weight; F0 change ignored; porosity from gloss when no map; thin layer flattens normals slightly, puddles flatten fully and blend to water; drying: about a minute, puddles slower, specular dries before diffuse | ~0.1-0.3 ms in a full-screen pass (HYPOTHESIS) | G-buffer albedo, spec / roughness, material id | river wet banks (river-driven) | blog (ideas) | medium: combine or G-buffer edit (footprints already edit the G-buffer) | VERIFIED [S19] |
| Rain splashes from a top-down depth map (Water drop 2a) | splashes / wetness only where rain reaches | small | Fox's rain depth capture (`inViewportCaptureMap`) | no | blog | low | VERIFIED [S19]; F:482 |
| Wetness shadow map (Far Cry 6), Skylighting-masked wetness (Community Shaders) | no wet floors under roofs | small | depth from above / sky visibility | rays' sky visibility (B1) | - | low | VERIFIED [S13]; D:1241 |
| Weather on water bodies | wind waves, rain rings, overcast reflections | built | wind, rain, sky | ocean FFT reads wind; rain rings; sky panorama | - | - | VERIFIED (Part 2) |

### 3.6 Light coupling, physical units and exposure

| Fact / technique | Value | Use here | Tag / source |
|---|---|---|---|
| Sun illuminance at the ground (theory) | 105 000-114 000 lux perpendicular | absolute anchor of the PHYSICAL look | VERIFIED [S20] |
| Measured clear day (Stockholm, July) | sun 60-116 klux, sky 14-36 klux (sky ~15-35 % of the total) | sun-to-sky balance check (A2) | VERIFIED [S20] |
| Sky luminance | clear ~8000 cd/m², overcast ~2000, moon ~2500 cd/m² | sky radiance sanity per weather | VERIFIED [S20] |
| EV100 | EV100 = log2(L_avg x S / K), K = 12.5; exposure = 1 / (1.2 x 2^EV100); EV 15 <-> 4096 cd/m² | one exposure owner from the state | VERIFIED [S20] |
| Sky light from the live sky (UE "real time capture") | captures atmosphere, volumetric clouds and height fog into a cubemap, time-sliced (PS4: 128² full capture ~1.47 ms, 0.20 ms per frame over 9 frames), convolved into diffuse irradiance and specular | the "sky radiance product" (P6) | VERIFIED [S21] |
| Probes without weather (Far Cry 6) | indirect fades with cloud cover | Fox probes: scale with the state's cloud cover in PHYSICAL | VERIFIED [S13] |
| Fox's own day sky light | physical within 0-4 % far away | GAME anchor for clear days | VERIFIED F:381 |

### 3.7 Ray tracing per light term

Our facts (VERIFIED): D3D12 beside the game's D3D11 device on the RTX 4060 Laptop (DXR tier 1.2), D3D11-created NT-handle textures +
a shared fence work, D3D12-created shared textures do not (memory `project-dxr-ingame`); triangles from stream-out of Fox's draws;
BLAS + TLAS 1.5-1.8 ms for ~230-300 k triangles; 8 sky rays per half-res pixel 1.3-2 ms; all layers on 14-17 ms; offline 4 rays
2.0 ms at 1280x720 half res with no bias vs 64 rays (D:630).

| Technique | What it gives | Cost | Fits here? | Licence | Tag / source |
|---|---|---|---|---|---|
| Rays reading the world state | sky rays: miss value = the sky radiance product (model sky + clouds), not Fox's map; shadow rays: x cloud transmittance (Beer shadow map lookup at the ray's sun-side exit) x analytic height-fog transmittance; reflection rays: hit -> lit frame / light memory, miss -> sky product; bounce rays read the lit frame, so they follow weather by themselves | lookups only | yes: the products are 2D textures shareable as D3D11 NT-handle textures (the direction that works) | ours | LIKELY (design) |
| ReSTIR DI (Bitterli 2020) | thousands of lights with reservoir reuse across pixels and frames | moderate | MGSV views have few lamps (2-10); top-N shadow rays (ours) suffice; temporal reuse conflicts with "no smear" | paper | LIKELY [S22] (search only) |
| ReSTIR GI (Ouyang 2021) | 9.3-166x lower error at 1 spp for indirect light | moderate | spatial-only reuse could help the 8-ray bounce (HYPOTHESIS) | paper | LIKELY [S22] (search only) |
| NVIDIA SHaRC | world-space hashed radiance cache, shader-only sources | small | ours already does this (`rt_vis_cs` u2); NVIDIA RTX SDKs licence (proprietary) -> keep ours | proprietary | VERIFIED [S23] |
| Neural radiance cache (RTXGI 2.0) | learned cache | high | no: licence + integration weight | proprietary | LIKELY [S23] (search only) |
| DLSS Ray Reconstruction | denoise + upscale in one network | NVIDIA's table (performance mode, 1080p output): about 4.4 ms on an RTX 2080 Ti and 5.8 ms on an RTX 3060 (LIKELY: rows realigned from the extracted PDF text); 4060 Laptop not listed, HYPOTHESIS 4-6 ms | D3D11 entry points exist (`NGX_D3D11_CREATE_DLSSD_EXT`), but it is temporal (motion vectors, >= 32 jitter phases, decorrelated inputs): conflicts with "no smear", needs the upscaler path, cost ~ our whole ray budget | NVIDIA RTX SDKs licence | VERIFIED [S24] |
| Our spatial / world-space denoise | per-frame a-trous, no history | part of the ray pass | yes (human's constraint) | ours | VERIFIED (memory `project-dxr-ingame`) |

**What must be different before trying again** (human 2026-10-13: ray-traced sun shadows and voxel ambient tracing made the image
worse; D:458):

| Layer | Why it failed (recorded) | Conditions for a retry |
|---|---|---|
| Ray sun shadows | switched on with every other new layer at once; leaf cards as a stochastic share (no texture cut-outs); results two frames old (lag on moving things); min-combined with the shadow maps (double darkening); 17 ms | (1) exact alpha cut-outs (Fox foliage textures + UVs in D3D12); (2) only where Fox has nothing: **beyond the cascades** (far field 150 m+), never stacked on PCSS near; (3) static casters only far away, so the lag cannot show; (4) cone from the state's sun diffuseness, x cloud + fog transmittance; (5) gate: reference sun-shadow agreement up from Fox's 47-69 % in the day scenes (whole frame, bench_report R4; the gap is the far field and low-sun grass), with no near-band regression |
| Voxel ambient tracing | 0.25-2 m voxels, screen-seen surfaces only, reshaping Fox's ambient, over-darkening and leaks | none planned: the DXR sky light replaced it (archive stays) |

### 3.8 Mods and ports in hooks (what is realistic)

| Project | How it works | Lesson | Licence | Tag / source |
|---|---|---|---|---|
| Community Shaders (Skyrim) | native plugin replacing shaders; Skylighting (sky occlusion grid), Wetness Effects (covered areas stay dry), Dynamic Cubemaps (occluded reflections), cloud shadows | the winning hook pattern: own the passes, read the game's weather, add **world-space occlusion** shared by sky light, wetness and reflections | **GPL-3.0** (ideas only) | VERIFIED (licence) [S25]; LIKELY (features, search) |
| ENB (Skyrim) | per-weather INI sets selected by weather id, time-of-day keys (dawn / sunrise / day / sunset / dusk / night) | per-weather art tables are the old way; keep them only as the GAME fallback | closed | LIKELY [S26] (search only) |
| NaturalVision (GTA V) | mostly data (timecycle per weather) + ReShade extras | data beats shaders when the engine already has a weather system | closed | LIKELY (`reference/prior_art/graphics_mods_survey.md`) |
| P.T. PC port (pt-pc) | own Vulkan renderer: RT shadows / AO / floor reflections, BLAS per static submesh, skinned rebuilt per frame | data layout for our D3D12 sidecar, not a hook | MIT (memory) | VERIFIED (memory `reference-pt-pc-port`, D:685) |
| Our own track record | create / bind-time shader swaps, compute at known draws, D3D12 sidecar, code hooks found by patterns (photo mode), Lua bridge (hitmarker / photo mode) | everything the design needs already exists as a technique in this plugin | - | VERIFIED (Part 2) |

### 3.9 What this research changes

1. **Separate cloud from aerosol** (Nubis coverage vs haze; our sandstorm / fog inconsistency): both diffuse the sun, only one is drawn as clouds.
2. **One sky product feeds sky light, reflections and fog** (RDR2's probe grid, UE's real-time capture, Far Cry 6's cubemap relighting): our missing L4 / L6 / L15 / L16 are one product.
3. **Cloud shadows as a Beer shadow map** shared by surfaces, fog and shadow rays (Hillaire 2020); ours is already a 2D map on the cloud base.
4. **Fog fades with cloud cover; probes fade with cloud cover** (Far Cry 6): cheap rules that stop overcast from washing out.
5. **Transitions are short linear blends** (Decima 10-30 s, Fox 20); slow quantities (wetness, puddles) integrate instead.
6. **Per-frame, no-history designs are viable** (our C2 reprojection by cloud depth is not smear-prone; fog march is per frame): DLSS RR and froxel temporal filters are the opposite trade.
7. **Units**: Fox's sun is physical to 0.1 %, so a lux-based PHYSICAL look needs only one scale factor from Fox's light-buffer units.

---

## Part 4 - Design and recommendation

### 4.1 Architecture

```
                 FOX (truth for WHAT)                         OUR WORLD STATE (truth for HOW MUCH)
 weather ids 0..5 + blend, clock, sun/moon consts,   --20 Hz-->  WorldState (CPU)  --per frame-->  world buffer (GPU, one slot)
 fog rows, sky coefficients, overcast flag, rain combine,          one weather table, accumulators, region, anchor, look
 rain depth capture, (wind, thunder: recon)                                 |
                                                                            v
 PRODUCERS (fixed order, hooks we own)
  at Fox's ambient upsample:  P1 sun/moon dir -> P2 LUTs -> P3 anchor -> P4 cloud field -> P5 cloud BSM -> P6 sky radiance (pano + SH)
  at the combine:             P7 air / aerial perspective (half-res march, per frame)
  at the sky draw:            P8 cloud image (C2)
  after the combine:          P9 exposure (EV)
                                                                            |
                                                                            v
 CONSUMERS (read world buffer + products only)
  sun pass (near) + distant sun | sky light (sky_light_ps at SkyLight_Encode, rays) | bounce (SSGI, rays) | lamps
  sky dome | fog in the combine (normal AND rain) | sea + rivers + reflection chain | wet surfaces | film look | hair (archived)
```

Rules: (1) no consumer keeps a weather table; (2) every product has a GAME value (Fox-anchored) and a PHYSICAL value, blended
per term by `look`; (3) every new consumer link is its own switch, default off, A/B one at a time (memory
`feedback-one-layer-at-a-time`); (4) archived layers stay built, off, developer tools only (ADR-0044 point 3).

### 4.2 The world state struct

Rate: Fox values are read at 20 Hz (as today), smoothed every frame (exponential, tau 0.25 s) so nothing steps; GPU products are
rebuilt every frame unless noted. Units: SI unless stated; light in Fox's light-buffer units x `k_anchor` for PHYSICAL.

| Field | Unit | Written by | Blend during a weather change | Rate |
|---|---|---|---|---|
| `tod_h` | h | Fox clock (+0xED0) | continuous (photo-mode jumps: reset accumulators that depend on time) | 20 Hz |
| `sun_dir`, `moon_dir` | world unit vector | Fox `cPSLight[0]` at the sun pass -> world (P1, existing pass 0) | continuous | frame |
| `sun_elev`, `day` | sin, 0..1 | ours: smoothstep of elevation -6 deg .. +6 deg (replaces the fixed 6.0 / 18.5 h) | continuous | frame |
| `E_sun_fox` | light-buffer units | Fox `cPSLight[1] x cPSScene[23].z` | - | frame |
| `exposure_fox` | Fox scale | Fox `cPSScene[23].z` | - | frame |
| `E_sun_model` | relative lux | model: top-of-atmosphere x transmittance at the camera | follows media | frame |
| `k_anchor` | ratio | ours: `E_sun_fox / E_sun_model` on clear noon frames, held otherwise (A2) | slow (tau ~10 s) | frame |
| `wx_cur`, `wx_next`, `wx_blend` | id 0..5, 0..1 | Fox weather struct | step / continuous | 20 Hz |
| `fox_overcast` | 0..1 | Fox `cPSObject[10].x` at the sky draw | as Fox | frame |
| `fox_rain` | bool | Fox rain combine bound this frame (as the water does today) | - | frame |
| `fox_fog` | Fox fog rows | Fox `cPSScene[24..26]` + fogColor | as Fox | frame |
| `cloud_cover`, `cloud_type`, `cloud_base_m`, `cloud_dark`, `cirrus` | 0..1, m | weather table (4.3) | shaped curve: clouds **lead** (cover reaches 80 % of its change by blend 0.5) | 20 Hz + smoothing |
| `aerosol_tau`, `aerosol_tint_rgb` | optical depth x, colour | weather table (sand absorbs blue) | linear | same |
| `ground_fog_density`, `ground_fog_height` | 1/m, m | weather table; GAME: scaled to Fox's fog rows | linear | same |
| `precip` | 0..1 (light .. downpour) | weather table (rain 0.6, POURING 1.0) and `fox_rain` as confirmation | shaped: rain **lags** (starts at blend 0.4) | same |
| `wind_speed`, `wind_dir`, `gust` | m/s, deg, 0..1 | table default; Fox ocean material / `WindGlobal` when found (R5); slow gusts (as the water's 47 s / 83 s) | linear | same |
| `sun_diffuse` (d) | 0..1 | derived: `1 - exp(-(tau_cloud_at_sun + tau_aerosol))`; tau from P5 when clouds run, else table | follows inputs | frame |
| `wetness` | 0..1 | ours: rises with `precip` (tau ~60 s), dries without (tau 5-10 min, faster in sun / wind) | integrator | frame |
| `puddle` | 0..1 | ours: slower (fill ~5 min, dry ~20 min) | integrator | frame |
| `thunder_flash` | 0..1 | Fox thunder light if found (R5), else off | event | frame |
| `region` | AFGH / MAFR / MTBS / heli / other | terrain constants (log tells maps apart: height scale 566.569 vs 266.263) or Lua `TppLocation` | step | on change |
| `ground_albedo` | 0..1 | region table (HYPOTHESIS: AFGH 0.30, MAFR 0.15, sea 0.06) | step | on change |
| `heli_space` | bool | Lua `TppMission.IsHelicopterSpace` / sky mediator values | step | on change |
| `look` | 0 GAME .. 1 PHYSICAL | menu | - | live |
| `night_lift`, `sunset_boost`, `interior_lift`, `cloud_amount`, `fog_strength`, `clear_haze` | art multipliers | menu (Fox's own tint kept by `sunset_boost` / `night_lift` = 1) | - | live |

GPU: today's state buffer (`g_atmoStateBuf`, 24 float4: sun dir, rows, gain, levels, SH) grows into one documented layout in one
header (`world_state.hlsli`, proposed), bound at one register in every consumer. The register must come from a slot census of the
Fox shaders we replace (water already takes combine b9 / t24 / t25; memory `project-atmosphere`): HYPOTHESIS until the census.

### 4.3 Weather table v1 (one table, starting values merged from 2.2)

| id | cover | type | base m | dark | cirrus | aerosol tau x | tint | ground fog 1/m | fog h m | precip | wind m/s |
|---|---|---|---|---|---|---|---|---|---|---|---|
| 0 clear | 0.32 | 0.55 | 1500 | 0 | 0.7 | 1 | neutral | 0 | 50 | 0 | 4 |
| 1 cloudy | 0.62 | 0.65 | 1400 | 0.25 | 0.4 | 2 | neutral | 0.0003 | 60 | 0 | 6 |
| 2 rain | 0.97 | 0.40 | 900 | 0.9 | 0 | 3 | neutral | 0.002 | 40 | 0.6 | 10 |
| 3 sandstorm | 0.35 | 0.45 | 1800 | 0 | 0.3 | **8** | **sand** | 0.010 | 80 | 0 | 15 |
| 4 fog | **0.75 -> stratus** | 0.15 | 500 | 0.3 | 0 | **12** | neutral | 0.020 | 40 | 0 | 2 |
| 5 POURING | 1.0 | 0.6 | 700 | 1.0 | 0 | 4 | neutral | 0.003 | 40 | 1.0 | 14 |

Values are today's (HYPOTHESIS as tuning), except id 5 (new, HYPOTHESIS) and wind (new, HYPOTHESIS; replaces 8 m/s and 6.5 m/s).
`d`, `overcast` and the sky hand-back stop being tables: they are computed from cloud + aerosol optical depth (4.2). GAME mode
scales fog and cloud darkness so the frame matches Fox's own fog rows and `fox_overcast` (calibration per weather, logged in S0).

### 4.4 Producers, in order

| # | Producer | Inputs | Outputs | Where / rate | Exists? |
|---|---|---|---|---|---|
| P0 | World state update | Fox reads, menu, accumulators | `WorldState`, world buffer | immediate context after ExecuteCommandList, 20 Hz + frame | `atmo_update` (extend) |
| P1 | Sun / moon direction | last sun pass `cPSLight`, camera rows | world dirs | ambient upsample, frame | atmo pass 0 |
| P2 | Atmosphere LUTs | media from P0 | transmittance 256x64, MS 32x32, sky view 192x108 | ambient upsample, frame (or on change) | atmo passes 1-3 |
| P3 | Anchor | Fox sun, Fox sky map, P2 | `k_anchor`, GAME match gains | ambient upsample, frame | atmo pass 4 (gain + balance) |
| P4 | Cloud field | weather map (generated once), P0 | density for P5, P6, P8 | on demand | `cloud_noise_cs`, `cloud_common.hlsli` |
| P5 | Cloud shadow (Beer shadow map) | P4, sun dir | 256² x 20 km: front depth, mean extinction, max optical depth; `tau_cloud_at_sun` at the camera | ambient upsample, frame | R16 transmittance map (upgrade) |
| P6 | **Sky radiance product** | P2 sky view, P4 / P5 (clouds), ground albedo | low-res panorama (e.g. 128x64 upper + ground term) with mips + SH9 (diffuse, cosine-convolved) | ambient upsample, frame (time-sliced if needed) | SH of the clear model only (pass 4): extend |
| P7 | Air / aerial perspective | P0 fog + aerosol, sun shadow atlas, P5, P6 SH, lamps | half-res in-scatter + transmittance; the same function evaluated for far / sky pixels | combine (normal and rain), frame, no history | `atmo_fog_cs` (extend) |
| P8 | Cloud image | P4, P2, P6 | half-res cloud image + opacity | sky draw, frame, reprojection by cloud depth | C2 (fix look) |
| P9 | Exposure | Fox meter or scene luminance, P0 | one EV + adaptation | after the combine, frame | eye adaptation (consolidate) |

Order is set by Fox's frame (1.1): P1-P6 at the ambient upsample (before lamps and sun, so the sun pass can read P5), P7 at the
combine, P8 at the sky draw. Every hook already exists (`mgsvcs_atmo.h:176`, `mgsvcs_cloudlight.h:57`, `mgsvcs_clouds.h:344`).

### 4.5 Consumers

| Consumer | Reads (new) | Instead of (today) |
|---|---|---|
| Sun pass, near (`sun_light_ps`) | `sun_diffuse`, P2 colour, P5 BSM | d table, R16 cloud map |
| Distant sun (Fox `ed19abbe…`) | P2 colour, P5 BSM, fade | nothing (new: copy or post-multiply beyond the cascade range) |
| Sky light, no rays (`sky_light_ps` = our copy of `SkyLight_Encode`, today the archived takeover) | P6 SH (with clouds), Fox's probe term kept for interiors, interior lift | Fox `g_sphericalMaps` |
| Sky light, rays (`rt_resolve_cs`) | P6 at the bent normal | Fox sky map |
| Bounce (SSGI, rays) | the lit frame (already weather-correct once sun / sky are); light memory flushed on ToD / weather jumps | - |
| Lamps | `look` + P9 (balance rule scored at dusk) | Fox units x Fox exposure |
| Sky dome (`sky_dome_ps`) | P2 + P6 + P8 + **P7 aerial perspective**, the scene's tone curve, P9 adaptation | Fox fog column, Fox curve, no adaptation |
| Fog in the combine | P7 in **both** combines (normal + rain) | normal combine only |
| Sea + rivers + reflection chain | P6 panorama for out-of-view sky, P0 wind / precip / cloud cover, P2 colour for caustics | Fox palette, own rain level, cloud 0.3, own wind, gated transmittance |
| Wet surfaces (new) | `wetness`, `puddle`, shelter (Fox rain depth capture or ray sky visibility) | Fox rain combine only |
| Film look | P9 EV for its lab timing | its own meter |
| Hair (archived) | P2 colour, P6 SH | sun only |

### 4.6 Keeping Fox's look reachable: one `look` knob

| Term | GAME (`look` = 0) | PHYSICAL (`look` = 1) |
|---|---|---|
| Sun | Fox's colour and level; our shadows | model transmittance x `k_anchor` (equals Fox at clear noon by construction) |
| Sky radiance | model shape matched to Fox's sky map level at 3 directions (today's match); Fox's tint (sunset boost, night lift) applied | model sky + clouds, level from the sun-to-sky balance; Fox's tint x `sunset_boost` / `night_lift` (default 0) |
| Ambient | Fox probes + sky term from P6 at Fox's level | P6 x rays; probes x (1 - cloud cover x c) as in Far Cry 6; interior lift (human's choice) |
| Air | Fox fog rows reproduced per weather | model haze + table fog |
| Exposure | Fox's meter | EV from the state, eye adaptation for transitions only (ADR-0044 am. 2026-10-16) |

Each producer computes both values and blends; the menu's existing "Sky colour" / "Sunlight colour" sliders become this one knob
per page (GAME / ENHANCED presets keep working). "End" (all effects off) remains the original game.

### 4.7 Keep, absorb, replace or archive

| Piece | Verdict | Reason |
|---|---|---|
| `AtmoState` / `atmo_update` | **Keep -> grows into WorldState** | the right place; extend instead of new per-effect hacks (memory `project-atmosphere`) |
| d table, softMul, fade (Weather shapes the light) | **Absorb** | human KEEP; d becomes derived from optical depth, table only when clouds are off |
| Hillaire LUTs (`atmo_sky_cs`) | **Keep** | core producer P2 |
| Pass 4 match + balance | **Keep** | becomes P3 (GAME gains + `k_anchor`) |
| `sky_dome_ps` | **Keep** | consumer; take P7 aerial perspective and the scene curve |
| `sky_overcast` hand-back | **Keep as fallback** | GAME / clouds-off path; replaced by the cloud-lit sky when clouds run |
| Volumetric clouds C2 | **Keep, fix look** | the source of overcast once it looks right (A3) |
| Cloud shadow map (B2) | **Keep -> Beer shadow map** | P5, many consumers |
| `atmo_fog_cs` | **Keep** | P7, the air owner |
| Light shafts | **Archive after the fog's verdict** | redundant with P7 (ADR-0044 point 3 already says so) |
| Fox fog kept 0.2 | **Absorb** | GAME reproduces Fox's fog; PHYSICAL keeps 0 |
| PCSS, contact shadows | **Keep** | sun owner |
| `sky_light_ps` (archived takeover) | **Revive as the sky-light injection point** | it is our copy of the exact pass where Fox's sky term enters (F:299) |
| `sky_vis_cs`, radiance cache, voxel AO / band / RTGI / path tracing | **Leave archived** | human verdicts |
| Ray sky light | **Keep (top level)** | verified; switch its sky to P6 |
| Ray bounce + light memory | **Keep, verdict B4** | flush memory on ToD / weather jumps |
| Ray sun shadows | **Leave archived** | retry only far field under 3.7 conditions |
| Ray lamp shadows | **Test next** | after the lamp shadow card |
| SSGI, GTAO | **Keep** | bounce fallback, contact band |
| Interior lift | **Keep (A/B)** | the human's chosen interior look |
| Eye adaptation, exposure lock | **Absorb** into P9 / keep tool | one exposure owner |
| GT tone curve | **Keep, extend** | to the sky dome and the rain combine |
| Film / filters | **Keep** | read P9 for timing |
| Sea sky panorama | **Absorb** | P6 fills out-of-view directions |
| Water reflection chain | **Keep** | sky link = P6; DXR link stays reserved |
| Water weather (own rain, cloud 0.3, own wind) | **Replace** by the state | one weather, one wind |
| Caustics sun-colour sync | **Keep, rewire** | read P2 directly, not through the sky-light flag |
| Rain combine (Fox `d713…`) | **Replace by a Fox-exact copy + our layers** | L1 |

### 4.8 Ray tracing table (one row per term)

| Term | Current owner | Ray candidate and what it reads | Fallback without DXR | Cost (4060 Laptop) | A/B that decides | Recommendation |
|---|---|---|---|---|---|---|
| Sky light | Fox ambient x GTAO (default); rays in developer tools | `rt_vis` visibility + bent normal; miss = P6 sky radiance (model + clouds) | P6 SH in `sky_light_ps` x GTAO | 1.3-2 ms (8 rays) + 1.5-1.8 ms BLAS / TLAS | reference shade outdoors (>= 94 % within +-25 %, already 1.00 on 091541) + overcast + under-roof snapshots; human A/B | **Adopt** as top level once P6 exists (S3 / S6) |
| Bounce | SSGI 1.5 | ray bounce + light memory (reads the lit frame) | SSGI | inside the 14-17 ms "all on" pass | B4 verdict: screen-edge strip, dark places, lantern room bounce (bench_report (3)) | **Test next** (after the anchor) |
| Lamp shadows | Fox maps (1 spot + 1 point) + `local_light_ps` screen-space | 2 rays x 4 strongest lamps | `local_light_ps` | small (not measured alone) | night camp + lantern snapshots: light through walls 7-16 % -> ~0 | **Test next** (after sky light) |
| Sun shadows | Fox cascades + PCSS + Bend | far field only (150 m+), static casters, cone from `sun_diffuse`, x P5 and fog transmittance | none (Fox has no far shadows) | ~1 ms at 1-2 rays half res (HYPOTHESIS) | reference far-band sun-shadow agreement; human: no near-band change | **Wait / leave archived** (C, after Lighting v1) |
| Reflections (wet ground, glossy) | Fox SSR + cubemap | 1 ray half res on wet / glossy pixels; miss = P6 | SSR -> P6 panorama | 1-2 ms (HYPOTHESIS) | wet ground after rain, puddles | **Wait** (needs the wet world, C3) |
| Water reflections | chain SSR -> [DXR] -> voxel -> sky | DXR link: 1 ray per half-res water pixel; miss = P6 | chain without the DXR link | 1-2 ms (HYPOTHESIS) | water View 10: river under a cliff / bridge, MB legs | **Test after** the chain's own verdict and P6 |

### 4.9 How it stays measurable

| Check | What | Tool | Exists? |
|---|---|---|---|
| Reference gates | sun 0.995-0.999, sky 0.97-0.99, lamps 1.00 | `tools/ref_run.py`, `tools/snap_import.py` | yes |
| Shade bands | ambient as shown / reference per distance band, share within +-25 %, sky-visibility bins | same | yes |
| M1 One sky | P6 panorama vs the sky dome's own pixels in the same directions, mean abs difference | plugin debug view + snapshot | new |
| M2 Cloud shadows match clouds | share of cloud-shadowed ground points whose sun ray crosses a visible cloud in the frame | snapshot (adds the cloud image + BSM) | new |
| M3 Sun-to-sky balance | sky illuminance / total on clear-day open ground in 15-35 % ([S20]) | snapshot (P6 SH vs `E_sun`) | new |
| M4 Air | reference with homogeneous height fog + sky light (atmosphere stage 6, memory `project-atmosphere`) | `tests/ref/ref_trace.cpp` extension | planned |
| M5 Seams | luminance step across the cascade boundary (near vs distant sun) and at the horizon (ground vs sky) | snapshot script | new |
| M6 Rain parity | every metric above in rain, after S2 | same | needs S2 |
| M7 Exposure | EV per scene vs expectation (clear noon ~15, overcast ~13, golden hour ~12; night per `night_lift`) ([S20], HYPOTHESIS targets) | log | new |

Scene matrix (captures in `captures/inbox/`, snapshots in the game folder):

| Scene | Have | Missing / to ask |
|---|---|---|
| Clear noon | `sky_sun_clear_day.rdc`; snapshots 155331-155347 | - |
| Golden hour / low sun | `sky_sun_low_day.rdc`, `sky_twilight_africa.rdc` | a snapshot with our layers |
| Overcast | `sky_overcast_day(2).rdc`; snapshot 155657 | - |
| Rain | `rain_africa.rdc` (`rain2_africa` hangs the replay); snapshot 155423 (camera moved) | a still snapshot pair in MAFR rain |
| Heavy rain (POURING) | none | after R1 says whether it exists |
| Fog | none | MB fog (extra weather of MTBS) |
| Sandstorm | none | AFGH sandstorm |
| Night with lamps | `light_camp_lamps_night`, `light_campfire_night`, `light_lantern_table_night`; snapshots 155239, 155247 | - |
| Night, moon, open | `phase2a_field_exhigh.rdc` | - |
| Mother Base ocean | `water_ocean_mb.rdc` (cloudy sky set), `water2_ocean_mb.rdc` | a clear-sky MB capture |
| Afghanistan river | `water_river_afegan.rdc` | - |
| Africa river | `water_River_africa.rdc`, `river_africa_walking.rdc`, `africa_water.rdc` | - |
| Interior, day | snapshots 155211 (hut), 114700 (hangar) | - |
| Weather transition | none | photo-mode clear -> rain with the S0 log running (R7) |
| Thunderstorm | none | only if R5 finds Fox thunder in TPP |

Per the region odds (1.2): rain is MAFR / MTBS only, sandstorm AFGH only, fog MTBS only (default scripts). Test where each
weather actually happens.

### 4.10 Staged roadmap

One new visual layer at a time, default off or behind a preset, each with a GAME fallback and an A/B. Visuals first, performance
last (memory `feedback-visuals-first`).

| Stage | Content | Fits | Default | A/B and gate | GAME fallback |
|---|---|---|---|---|---|
| **S0** | World state v0: one header + one weather table (2.2 merged, cloud vs aerosol split), id 5 accepted, day from sun elevation, Fox fog rows + `fox_overcast` read, one log line per weather change and every 2 s while blending | **A2** (groundwork) | no visible change | snapshot diff = 0 vs before; log covers all ids in a photo-mode sweep (R1, R7, R9) | is the default |
| **S1** | Brightness anchor `k_anchor` (Fox sun -> model sky level -> rays), already planned as A2 | **A2** | developer tools | reference sky gate; M3 in range | GAME level |
| **S2** | Our combine in rain: Fox-exact copy of `DR_TonemapRainFilter_ps` (+ `_NoIR`), then the existing layers in it | **A3** | on (copy is exact), layers keep their own switches | emulator: copy == Fox on `rain_africa` EID 19400; in game: no look change when rain starts (human) | Fox's rain combine (switch) |
| **S3** | Sky radiance product P6 (clear model, no clouds yet) -> `sky_light_ps`, `rt_resolve`, fog sky term, sea out-of-view sky, caustics colour | **A3** | off (`sky_light_source` = Fox) | reference shade clear / overcast; M1 | Fox sky map |
| **S4** | Clouds look fix: dark bases, energy-conserving multi-scatter, ambient from P2 / P6, level through `k_anchor` | **A3** | off (clouds row) | human: no "glowing blobs" at clear / cloudy / rain; snapshot vs Fox's painted sky | Fox's cloud layers |
| **S5** | Clouds -> sun everywhere: BSM consumed by P7 fog, distant sun, water sun shadow, ray sun cone | **A3** | follows the clouds row | M2, M5 | no cloud shadows |
| **S6** | Clouds -> sky light: P6 with cloud transmittance + in-scatter; sky dome and water see the same clouds | **A3** | follows the clouds row | M1; overcast shade vs reference | P6 without clouds |
| **S7** | One air, one curve: P7 aerial perspective on the sky dome and water; scene tone curve and eye adaptation in the sky dome | **A3** | off | no horizon seam (A1 1.3); M5 | Fox fog column + Fox curve |
| **S8** | Freeze "Lighting v1" = every stage that passed | **A4** | preset | human sign-off | GAME preset |
| C1 | World buffer in every consumer; `look` knob per term; P9 one exposure owner (film timing reads it) | **C** | GAME | M7; human A/B GAME vs PHYSICAL | GAME |
| C2 | Water reads the state (wind, precip, cloud, P6, P2) | **C** | follows water switch | rain on MB sea + MAFR river | today's water weather |
| C3 | Wet world: wetness / puddle integrators + Lagarde 3b, shelter from Fox's rain depth capture or ray sky visibility; wet banks unified; footprint mud from wetness | **C** | off | human A/B after rain; no wet under roofs | Fox rain combine only |
| C4 | Transitions: shaped curves (clouds lead, rain lags, wetness integrates), checkpoint resets (sand / fog never saved), helicopter sky mediator | **C** | on with C1 | photo-mode clear -> rain -> clear sequence | linear Fox blend |
| C5 | Night: moon illuminance + night sky floor vs Fox's lift (`night_lift`), lamp balance re-scored | **C** | GAME keeps Fox's lift | night snapshots vs reference | Fox night |
| C6 | Lightning: Fox thunder light (R5) drives clouds / sky / fog flashes | **C** | off | storm capture | none |
| Later | RT far-field sun shadows, RT reflections (wet, water DXR link), ReSTIR spatial for lamps, sandstorm dust in the air march, DLSS RR as an option, performance (time-slicing P2 / P6, half-rate producers, budget table) | later | off | per 4.8 | - |

### 4.11 Top risks and the human's questions

| Risk | Why | Mitigation |
|---|---|---|
| Rain combine port (S2) | Fox's normal combine is 173 KB of bytecode (F:119; the rain one is unmeasured); our GI combine already compiles in ~65 s (F:736); a second big variant at start-up = white screen (memory `feedback-time-shader-compiles`) | bytecode cache (the water has one), compile lazily at the first rain combine bind, fxc-time before deploy |
| Matching vs physical | everything matched to Fox looked "no different from vanilla" (10-12), everything physical at once was "awful" (10-13) | the `look` knob per term + one layer at a time |
| Exposure owner (C1) | changes every scene, lamps and the film timing | GAME keeps Fox's meter; PHYSICAL only after M7 |
| Unmeasured costs | clouds, fog, sky model never timed in game | the GPU profiler of ADR-0035 A3 before Lighting v1 freezes (numbers only, no optimisation yet) |
| Register slots | new SRV / CB slots in Fox shaders collide (water uses combine b9 / t24 / t25) | slot census before S3 |
| Shared tree | water and lighting sessions edit the same files (memory `feedback-parallel-sessions-shared-tree`) | C2 coordinated with the water session; stage only own hunks |
| Unknown Fox sources | id 5, thunder, wind, fog rows per weather | recon R1-R9 before any stage relies on them |

Questions (multiple choice; asked in chat):

1. **Default look of Lighting v1:** (a) GAME brightness and Fox's art tints, physical shapes and couplings *(recommended)*;
   (b) halfway (physical colour and sun-to-sky balance, Fox's night lift kept); (c) PHYSICAL (real balance, darker nights with
   eye adaptation).
2. **Frame-time budget for light + air at 1440p:** (a) no cap until the look is right, but every layer gets measured
   *(recommended, matches "visuals first")*; (b) <= 12 ms with the ray sky light on; (c) <= 6 ms, rays optional.
3. **Region / weather to perfect first:** (a) Africa rain + overcast; (b) Afghanistan clear + sandstorm; (c) Mother Base ocean +
   fog; (d) nights with lamps.
4. **Order after the anchor:** (a) rain combine first (S2), then the sky light (S3) *(recommended)*; (b) sky light first;
   (c) clouds look first (S4).

**Answers (human, 2026-10-17, in chat):** 1 = (a) GAME-anchored brightness and art tints, physical shapes and couplings;
2 = (a) no cap yet, every layer measured; 3 = (a) **Africa rain + overcast first**; 4 = (a) rain combine (S2) right after the
anchor. Consequences for the roadmap: S2 is tested in MAFR rain first, and the missing captures to ask for first are a still
snapshot pair in MAFR rain and an overcast MAFR noon (scene matrix 4.9); the `look` knob ships with GAME as the default.
Recorded 2026-10-17 (human: "Record the proposed ADR-0044 amendment") as DECISIONS.md ADR-0044 "Amendment 2026-10-17, plan C
made concrete", with these answers; STATE.md has one line for it. The text below is the proposal as it was first written.

---

## Proposed ADR text

Highest number in DECISIONS.md on master and the three worktrees is ADR-0052 (checked 2026-10-17). Proposed as an **amendment to
ADR-0044** (it makes plan C concrete and keeps plan A first); if the human prefers a separate record, the same text becomes
**ADR-0053** (re-check the number before writing it: sessions collide).

> **Amendment 2026-10-17 (5) - Plan C made concrete: one world state, shared products, no per-effect weather tables (proposed).**
>
> **Context.** Research `analysis/world_state_research.md` (Parts 1-3): Fox already has a full weather manager (per-region odds,
> durations, a 20 s blend, ids 0-5 incl. POURING, priorities, its own cloudy-sky coefficients, fog entities, thunder and wind
> systems); our layers read its decision through six separate tables in three files or not at all. Twenty broken links were
> found, the worst: our combine is not used in rain (L1); clouds reach only the near sun pass (L5); the sky light reads Fox's
> clear sky map, not our sky or clouds (L4, L6, L15); water has its own rain detection, cloud cover and wind (L3); the sky dome
> keeps Fox's fog and tone curve (L7, L8).
>
> **Decision.**
> 1. Fox stays the only source of *what* the weather and time are. `AtmoState` grows into one **world state** (CPU, 20 Hz read,
>    per-frame smoothing; one GPU buffer, one documented layout) holding every derived quantity: sun / moon, one weather table
>    (cloud and aerosol separated, id 5 included), wind, precipitation, wetness / puddle integrators, region, the brightness anchor
>    `k_anchor` (Fox's sun), and the art knobs.
> 2. No consumer keeps a weather table. Diffuseness, overcast and the sky hand-back are computed from cloud + aerosol optical depth.
> 3. Shared products in a fixed order at hooks we own: atmosphere LUTs -> anchor -> cloud field -> cloud Beer shadow map -> one sky
>    radiance product (panorama + SH, with clouds) -> air / aerial perspective (per frame, no history) -> cloud image -> one exposure.
> 4. Consumers read only the state and the products: near and distant sun, sky light (our copy of Fox's sky-light pass and the ray
>    resolve), bounce, lamps, sky dome (with our aerial perspective, the scene's tone curve and adaptation), fog in both combines
>    (normal and rain), sea / rivers / reflection chain, wet surfaces, film timing.
> 5. One `look` knob per term blends a GAME anchor (Fox's brightness, fog and tints) with a PHYSICAL anchor (model + `k_anchor`);
>    GAME is the default until the human chooses otherwise; "all effects off" stays the original game.
> 6. Ray tracing stays a per-term owner candidate (ADR-0044 point 2) and reads the same products (sky radiance as the miss value,
>    cloud + fog transmittance on shadow rays). Ray sun shadows stay archived; a retry is limited to the far field under the
>    conditions in Part 3.7.
> 7. Stages: S0 world state v0 and S1 anchor inside A2; S2 rain combine, S3 sky product -> sky light, S4 clouds look, S5 clouds ->
>    sun everywhere, S6 clouds -> sky light, S7 one air / one curve inside A3; S8 = A4 "Lighting v1"; then C1-C6 (look knob +
>    exposure owner, water on the state, wet world, transitions, night, lightning). Each stage default off or behind a preset,
>    with its GAME fallback and an A/B; archived = off, developer tools only, never deleted.
>
> **Consequences.** New consumer links are switches, so every step stays A/B-able. The water session's weather code is replaced
> by the state in C2 (coordinated). Costs get measured (profiler) before Lighting v1 freezes, without optimisation work. Recon
> items R1-R9 (id 5, missing weathers, rain combine and distant sun disassembly, wind / thunder objects, sky-before-sea order,
> durations clock, Fox fog rows) come before the stages that rely on them.
>
> **Verification.** Reference gates and shade bands as today, plus M1 one sky, M2 cloud shadows match clouds, M3 sun-to-sky
> balance, M5 seams, M6 rain parity, M7 exposure; scene matrix of `analysis/world_state_research.md` 4.9. In game: UNVERIFIED
> until each stage's A/B.

---

## Sources (web)

| Key | Source | Opened |
|---|---|---|
| S1 | Hillaire, "A Scalable and Production Ready Sky and Atmosphere Rendering Technique", EGSR 2020, CGF 39(4): https://diglib.eg.org/handle/10.1111/cgf14050 | search (PDF 403) |
| S2 | Hillaire, SIGGRAPH 2020 PBS course slides: https://blog.selfshadow.com/publications/s2020-shading-course/hillaire/s2020_pbs_hillaire_slides.pdf | yes (text extracted) |
| S3 | sebh/UnrealEngineSkyAtmosphere (MIT): https://github.com/sebh/UnrealEngineSkyAtmosphere | yes (+ GitHub licence API) |
| S4 | Bruneton, Precomputed Atmospheric Scattering 2017 (BSD-3-Clause): https://github.com/ebruneton/precomputed_atmospheric_scattering, https://ebruneton.github.io/precomputed_atmospheric_scattering/ | yes |
| S5 | Hillaire, Physically Based Sky, Atmosphere and Cloud Rendering in Frostbite (2016): https://www.ea.com/frostbite/news/physically-based-sky-atmosphere-and-cloud-rendering | search only |
| S6 | Schneider, Nubis: Authoring Real-Time Volumetric Cloudscapes with the Decima Engine (SIGGRAPH 2017): https://www.guerrilla-games.com/read/nubis-authoring-real-time-volumetric-cloudscapes-with-the-decima-engine, slides https://d3d3g8mu99pzk9.cloudfront.net/AndrewSchneider/Nubis-Authoring-Realtime-Volumetric-Cloudscapes-with-the-Decima-Engine-Final.pdf | yes (text extracted) |
| S7 | Nubis Evolved (2022): https://advances.realtimerendering.com/s2022/SIGGRAPH2022-Advances-NubisEvolved-NoVideos.pdf; Nubis Cubed (2023): https://advances.realtimerendering.com/s2023/ | search only |
| S8 | Bauer, Creating the Atmospheric World of Red Dead Redemption 2 (SIGGRAPH 2019 Advances): https://advances.realtimerendering.com/s2019/index.htm | yes (abstract) |
| S9 | Jensen et al., A Physically-Based Night Sky Model (SIGGRAPH 2001): https://graphics.ucsd.edu/~henrik/papers/nightsky/ | search only (abstract in results) |
| S10 | Unreal Engine, Volumetric Fog: https://dev.epicgames.com/documentation/en-us/unreal-engine/volumetric-fog-in-unreal-engine | yes |
| S11 | Wronski, Volumetric Fog (SIGGRAPH 2014 talks), cited by https://godotengine.org/article/fog-volumes-arrive-in-godot-4 | search only |
| S12 | Hillaire, Physically Based and Unified Volumetric Rendering in Frostbite (SIGGRAPH 2015): https://www.ea.com/news/physically-based-unified-volumetric-rendering-in-frostbite | search only |
| S13 | Ubisoft, Simulating Tropical Weather in Far Cry 6: https://ubisoft.com/en-us/company/how-we-make-games/technology/articles/simulating-tropical-weather-in-far-cry-6 | yes |
| S14 | Rockenbeck, Blowing from the West: Simulating Wind in Ghost of Tsushima (GDC 2021): https://gdcvault.com/play/1027124/Blowing-from-the-West-Simulating | search only |
| S15 | Forza Horizon 5 skies / weather: https://www.videogameschronicle.com/news/forza-horizon-5s-art-team-explains-how-it-got-the-skies-to-look-so-realistic | search only |
| S16 | Game Informer, The Witcher 3's ever-changing weather (2015): https://www.gameinformer.com/b/features/archive/2015/05/12/cd-projekt-explains-the-witcher-3s-ever-changing-weather-with-exclusive-screenshots.aspx | yes |
| S17 | MSFS 2020 weather (Meteoblue): https://www.pcgamer.com/uk/heres-how-microsoft-flight-simulator-creates-its-realistic-weather | failed (page truncated) |
| S18 | Decima Engine: Advances in Lighting and AA (SIGGRAPH 2017), reported by https://www.metalgearinformer.com/decima-engine-rendering-techniques-shown-off-during-siggraph-2017/ | search only |
| S19 | Lagarde, Water drop series: https://seblagarde.wordpress.com/tag/wet-surfaces/, 3b https://seblagarde.wordpress.com/2013/04/14/water-drop-3b-physically-based-wet-surfaces/, 2a https://seblagarde.wordpress.com/2012/12/27/water-drop-2a-dynamic-rain-and-its-effects/ | yes (3b, tag page); 2a search |
| S20 | Lagarde & de Rousiers, Moving Frostbite to PBR, course notes v3.2: https://seblagarde.wordpress.com/wp-content/uploads/2015/07/course_notes_moving_frostbite_to_pbr_v32.pdf | yes (text extracted) |
| S21 | Unreal Engine, Sky Lights (Real Time Capture): https://dev.epicgames.com/documentation/en-us/unreal-engine/sky-lights-in-unreal-engine | yes |
| S22 | Ouyang et al., ReSTIR GI (HPG 2021): https://research.nvidia.com/publication/2021-06_restir-gi-path-resampling-real-time-path-tracing; Bitterli et al. 2020 via https://en.wikipedia.org/wiki/Spatiotemporal_reservoir_resampling | search only |
| S23 | NVIDIA SHaRC: https://github.com/NVIDIAGameWorks/Spatial-Hash-Radiance-Cache (License.md = NVIDIA RTX SDKs licence); RTXGI 2.0: https://developer.nvidia.com/rtxgi | yes (README, licence header) |
| S24 | NVIDIA DLSS-RR Integration Guide: https://github.com/NVIDIA/DLSS (doc/DLSS-RR Integration Guide.pdf) | yes (text extracted) |
| S25 | Community Shaders (GPL-3.0): https://github.com/community-shaders/skyrim-community-shaders | GitHub licence API; features search only |
| S26 | Step wiki, ENBSeries INI Weather / Timeofday: https://stepmodifications.org/wiki/SkyrimSE:ENBSeries_INI_Reference/Weather | search only |

## Terms (for GLOSSARY.md if this is accepted)

- **World state**: one record per frame of everything the weather and time decide, read by every effect.
- **LUT (look-up table)**: a small texture of precomputed answers, read instead of recomputing (sky colour per direction).
- **SH (spherical harmonics)**: nine numbers per colour that store light from all directions in a blurred form; used for sky light.
- **Aerial perspective**: how air between the eye and a far object dims it and adds haze colour.
- **Beer shadow map**: a shadow map for clouds that stores where the cloud starts and how dense it is, so the shadow gets darker
  gradually instead of on / off.
- **Froxel**: a cell of a 3D grid stretched over the camera's view (frustum + voxel), used for fog.
- **Optical depth**: how much a medium (cloud, dust, fog) blocks light along a path; transmittance = exp(-optical depth).
- **EV100**: exposure value at ISO 100, the photographer's brightness scale (one EV = twice the light).
