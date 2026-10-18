# CPU-side recon for Lighting v1: tonemap, sun / atmosphere, dominant light, clouds, colour correction (2026-10-17)

Static recon with the Ghidra query tool; method, exe and confidence tags as in `analysis/ghidra_recon.md` (§0 there).
Exe 1.0.15.4, SHA-256 `085c2f82...e9bb45`. Addresses are `exe+RVA`. No game run, no plugin / shader / INI change,
nothing deployed. Hard rule 1 applies to everything below: every function we met at exe+6000000 or above is scrambled (protected)
code. We may **read data** it writes; we never hook, patch or call into it.

| What | Where |
|---|---|
| Questions (9 rounds) | `tools/ghidra/queries/lighting_v1.txt`, `lighting_v1_2.txt` ... `lighting_v1_9.txt` |
| Answers (decompiled game code, gitignored, never commit) | `analysis/raw/ghidra/lighting_v1*.txt` |

**In plain words.** Fox keeps its lighting settings in *entities*: objects from the level data (`.fox2`) whose named
properties sit at fixed byte offsets (the class's *property table* says, for example, "sunLux is a float at +0x24C").
Every frame, render code copies some of those numbers into *material constants*, the small float4 arrays
(`cPSMaterial[n]`) a shader reads. Some systems keep *priority slots*: several parties can post a value, and the lowest
slot number that is set wins. All terms are in `GLOSSARY.md`.

## 0. Method fact (makes property tables readable)

`FUN_140077940(classInfo, type, name, offset)`: the 4th argument is the property's **byte offset** in the entity
(Ghidra drops it on some calls; it is the `MOV R9D, imm` just before the call). Type ids match FoxKit's property enum:
4 int32, 5 uint32, 8 float, 10 bool, 12 path, 14 Vector3, 15 Vector4, 19 Color, 21 EntityHandle. Bool properties added
through `FUN_1400926f0(10, name, ...)` are bits of a flags word (bit index not decoded). The 2nd argument of
`FUN_140074c90(classInfo, size, ...)` is the instance size (TppDamageFilterExposure: 0x90, last float at +0x8C).
VERIFIED (static) for offsets and sizes; LIKELY for the type names.

## 1. Tonemap: where `cPSMaterial[0] = (a, T, b)` comes from (DECISIONS.md:1735)

| # | Step | Where | Confidence |
|---|---|---|---|
| 1 | **`TppTonemap` entity** (class exe+755630, size 0x88, parent `TppEffect`): `threshold` float **+0x78** (default 0.5), `range` float **+0x7C** (default 10.0), `enable` bool **+0x80** (default 1). Level data overrides the defaults. | ctor exe+755390 | VERIFIED (static) |
| 2 | Entity apply: the entity's runtime *body* (vtable exe+2201200, made through entity vtable slot exe+755440 → protected exe+64d8350) runs exe+755610 → exe+755520 → protected **exe+64e4c10**, which reads the entity's enable / threshold / range. Enabled → writes threshold and range into **slot 3** of the render object; disabled → clears slot 3 | setters exe+62f5140, exe+62f0f40 | VERIFIED (static) code; body vtable holding exe+755610: LIKELY; slot 3 = scrambled constants read from the file: LIKELY |
| 3 | **Tonemap render object `[exe+2be5c10]`** (0x34 bytes, made by exe+70a6d0, getter exe+70a780); layout below | | VERIFIED (static) |
| 4 | Vector maths exe+70a7b0 (formula below) | | VERIFIED (static) |
| 5 | Writer exe+79f2a0: material constant **index 0** of the material at `this+0x08` = the vector. A second material at `this+0x10` gets the same vector at index 0 plus seven float4 (index 1-7) from another object's +0x50..+0xB0 | run by exe+79f110 (per-viewport post-effect update; when its flags change it also calls protected exe+6695530, HYPOTHESIS: shader variant choice), called from exe+6b7000 | VERIFIED (static) code; `this+0x08` = the `DR_VolFog_TppTonemap` combine: LIKELY (index 0 holds exactly what ADR-0025 measured); second material (fog vectors, `_MD` or rain variant): HYPOTHESIS |
| 6 | Material constant setter exe+276b70: copies the float4 to `constant block + (index + 3) * 16` | | VERIFIED (static) |

Render object layout:

| Offset | Type | Meaning | Written by |
|---|---|---|---|
| +0x00..+0x0C | float[4] | threshold per slot | exe+62f5140 (slot, value) |
| +0x10 / +0x14 | uint / uint | slots holding a threshold (bit mask) / active slot = lowest set bit | same; cleared by exe+70a910(slot, off) |
| +0x18..+0x24 | float[4] | range per slot | exe+62f0f40 |
| +0x28 / +0x2C | uint / uint | range mask / active range slot | same |
| +0x30 | byte | master enable (constructor: 1) | Lua `TppTonemap.SetEnable` (exe+755970) |

Slot users seen: the entity → 3; the body's destructor exe+7552d0 → clears 3; exe+7a0160 → touches slot 1, on / off not decoded (the same function resets
the colour-correction controller and other post effects; HYPOTHESIS: a "restore defaults" step). Lower slot = higher
priority (VERIFIED static: exe+70a910 keeps the minimum).

**Formula (exe+70a7b0).** T = active threshold, R = active range. Used only if the enable byte is set, both masks hold
the active bit and T <= 0.999:

    f      = (R - 1) / ((R - T) * (1 - T))
    vector = (a, T, b, 0) = (f*f, T, 1/f, 0)        so a * b * b = 1 by construction

Otherwise the vector is the start-up fallback at exe+2be5c20 = **(1000, 999, 1/sqrt(1000) = 0.0316, 0)** (built by
exe+1ff1cd0 from the constants 1000.0, 999.0, 1.0): the shoulder starts at 999, so in effect **no tonemap**. VERIFIED
(static).

**What `range` means.** Our copy of the combine (`src/shaders/replacements/b94d5406d4afc98b-ps_replace.hlsl`:
`x <= T ? x : T + b - 1 / (a (x - T + b))`) with this vector gives exactly y(R) = 1. So **range is the white point**,
the linear value that reaches display white. VERIFIED (static: algebra on two verified pieces). With the measured
T ~ 0.60, T + b ~ 1.05 (ADR-0025 amendment) the live range is **~4.2**: HYPOTHESIS until log line 1 reads it. The
entity defaults (0.5, 10.0) would give a ~ 3.59, b ~ 0.53.

**One curve, many passes.** Eight more functions call the getter and put the same vector (or the fallback) into their
own materials: ocean exe+6fd540 (materials +0x320 / +0x328 / +0x330, **index 4**; our `water_ocean.hlsli` reads
`cPSMaterial[4].xyz` as the tonemap: VERIFIED on both sides), TppSkyClouds3 exe+732c30 (index 5), exe+6f8650
(index 2), exe+6c3b10 (index 5), exe+73a1b0 (6460 bytes, sky code area: HYPOTHESIS sky), exe+7968f0, exe+7b8950,
exe+7cb350 (not read). exe+79ee90 returns bit 0 = "tonemap active" for variant choice. Consequence for Lighting v1:
a curve change made only in the combine leaves water and clouds (drawn later) on Fox's curve; the source of truth is
the render object.

**Not found.** No daytime exposure / auto-exposure stage: `exposure*` strings lead only to `TppDamageFilterExposure`
(damage effect) and `TppNightVisionParam` (class exe+782570, size 0x98: `colorCorrectionLUT` +0x40,
`exposureCompensation` +0x50, `enable` +0x6C, plus `tonemapThreshold` / `tonemapRange` at offsets not decoded; LIKELY
it posts its own slot while the goggles are on). `GrFilmicTonemapParameter` (Fox's generic filmic curve with
`whitePointValue`) exists; nothing here shows TPP using it.

## 2. Lighting setters of the render-control table (ghidra_recon.md §5)

| Lua name | C entry | What it writes | Confidence |
|---|---|---|---|
| `SetDominantLightDirection(x, y, z)` | exe+6ae930 → exe+79af00 | global float4 **exe+2beef80** (w = 0) | VERIFIED (static) |
| `SetEnebleDominantLightSearch(b)` | exe+6aead0 → exe+79af10 | global byte **exe+2a39048** (default 1) | VERIFIED (static) |
| `SetThreasholdDominantLightAngleForFadeInterpolation(deg)` | exe+6b0590 → exe+79af30 | float exe+2a39054 = deg x pi/180 (exe+2a3906c); default 0.785 (45 deg) | VERIFIED (static) |
| `SetThreasholdDominantLightAngleForRotateInterpolation(deg)` | exe+6b05c0 → exe+79af50 | float exe+2a39058; default 0.393 (22.5 deg) | VERIFIED (static) |
| `SetScaleForDominantLightInterpolationTime(s)` | exe+6b0560 → exe+79af20 | float exe+2a39050; default 4.0 (progress per second, so a change takes 0.25 s) | VERIFIED (static); unit HYPOTHESIS |
| `SetTppAtmosphereShadowEnable(b)` | exe+6b06f0 → exe+6b3e40 | atmosphere entries (§2.2): bit 1 of `+0xCC` | VERIFIED (static) |
| `SetTppAtmosphereSunLightEnable(b)` | exe+6b0770 → exe+6b4c10 | same, bit 0 | VERIFIED (static) |
| `SetTppAtmosphereInfluenceOfFog(f)` | exe+6b0670 → exe+6b36d0 | float `[entry+0x320]+0x48` | VERIFIED (static) |
| `SetEnableTppSkyClouds3(b)` | exe+6aea40 → exe+732b30 | clouds object `[exe+2be8628]` bytes +0xD8 / +0xD9 (both 1 on enable; off also calls exe+731750) | VERIFIED (static) |
| `SetLuminanceScaleTppSkyClouds3(f)` | exe+6aec90 → exe+732bc0 | same object, float **+0xB8** | VERIFIED (static) |
| `SetColorCorrectionLut(path)` | exe+6ae5d0 | loads the texture, stores it in colour-correction **slots 2 and 6** (§2.4) | VERIFIED (static) |
| `SetColorCorrectionParameter(f1, f2, vec3)` | exe+6ae6c0 | three protected setters, slots 2 and 6 | VERIFIED (static) calls; offsets partly decoded |
| `RemoveColorCorrectionLut` / `RemoveColorCorrectionParameter` | exe+6ae170 / exe+6ae210 | jump straight into protected code (exe+6019590 / exe+60267d0) | not decoded |
| `EnableColorCorrectionLutControl` | exe+1c658e0 | `return 0`: does nothing on PC | VERIFIED (static) |

The two dominant-light Lua setters only act when a named object exists (name hash at exe+2be12f0, not decoded).

### 2.1 Dominant light

One reader of those globals: exe+79a5c0, a per-frame job with the profiler label "FxTpp / DominantLightSearch"
(exe+1ff48d0). What it does (VERIFIED static):

1. Finds the viewport by name: `EdCameraSyncViewport` (editor) else `MainViewport`. `[exe+2be1280]` (getter exe+6ad870)
   is LIKELY that same main viewport (exe+79f110 uses it as a shortcut for one name hash).
2. Search off: viewport **+0x4B0..+0x4BC** = the Lua direction, w = 1. Done.
3. Search on: camera matrix (viewport +0x570, rows +0x30..+0x6C); asks the scene light query (viewport +0x270 → +0x98,
   exe+2271e0) for lights in a small box round the camera and keeps the strongest. Direction = from that light to the
   camera, else the directional (sun / moon) light's direction, else (0, -1, 0).
4. Smoothing: angle to the last direction above 45 deg → fade (weight 1 → 0 → 1, the direction swaps half way);
   22.5-45 deg → rotate (slerp); below 22.5 deg → follow at once (unless a transition is running).
   Progress += 4.0 x frame time (LIKELY seconds).
5. Writes viewport +0x4B0..+0x4BC = direction xyz + w (blend weight).

Meaning: HYPOTHESIS: the single light direction effects (particles, smoke, sprites) shade with. It is not the sun
shadow direction. For Lighting v1 it is a term with its own owner (Fox FX); outdoors our sun should agree with it.

### 2.2 TppAtmosphere: the sun, moon and sky light entity

Class exe+770b90, size 0x2B0, parent class **`Light`**; create exe+76efc0 → constructor exe+76d5c0 (defaults below),
vtable exe+2207330. A physically based sky: the default scattering constants are the Bruneton 2008 sea-level values.
Level data overrides every default. VERIFIED (static) for offsets and defaults; units HYPOTHESIS.

| Offset | Property | Type | Default |
|---|---|---|---|
| +0x80 / +0x90 | rayleighScatteringCoefficient / ...OfCloudySky | Vector3 | (0.0058, 0.0135, 0.0331) both |
| +0xA0 / +0xB0 | mieScatteringCoefficient / ...OfCloudySky | Vector3 | (0.004, 0.004, 0.004) / (0.05, 0.05, 0.03) |
| +0xC0..+0x130 | fixedLightDirSunRise, ...SunSet, ...MoonRise, ...MoonSet, fixedRising/FallingSunDir, fixedRising/FallingMoonDir | Vector3 x8 | (0, -1, 0) |
| +0x140 | groundColor | Color | (0.5, 0.5, 0.5, 1) |
| +0x150 | moonColor | Color | static exe+2bed610 |
| +0x160 | sunColorExtinctionOfClearSky | Color | (1, 1, 1, 1) |
| +0x170 | sunColorOfCloudySky | Color | (0.5, 0.5, 0.5, 1) |
| +0x190 / +0x198 | sunTexture / moonTexture | Path | |
| +0x1A0 / +0x1A8, +0x1B0 / +0x1C8 | atshFilePath / pcspFilePath, atshFilePtr / pcspFilePtr | Path, FilePtr | |
| +0x1E8 | capturePosition | EntityHandle | |
| +0x1F0 / +0x1F4 | rayleighHeightScale / mieHeightScale | float | 8.0 / 1200 (HYPOTHESIS km / m) |
| +0x1F8 / +0x1FC / +0x200 | mieAbsorptionRate / mieAnisotropy / mieAnisotropyOfCloudySky | float | 0.1 / 0.8 / 0.2 |
| +0x204 / +0x208 / +0x20C | northAngle / latitude / longitude | float | 0 / 35.67 / 139.73 (Tokyo) |
| +0x210 | influenceOfFog | float | 1.0 |
| +0x21C..+0x230 | shadowRange, shadowRangeExtra, hiResShadowRange, shadowProjectionRange, shadowFadeRange, selfShadowBias | float | 50, 0, 2, 30, 1, 0 |
| +0x238 | shadowMaskSpecular | float | 0 |
| +0x23C / +0x240 | dirLightFadeStart / dirLightFadeLength | float | 0 / 0 |
| +0x244 / +0x248 | sunMoonSize / sunMoonIntensity | float | 1 / 1 |
| **+0x24C** | **sunLux** | float | **150000** (lux, HYPOTHESIS) |
| +0x250 / +0x254 | moonLux / starLight | float | 1 / 1 |
| +0x258 / +0x25C / +0x260 | skyLightSunScale / skyColorSunScale / daySkyAmbientScale | float | 1 / 1 / 1 |
| +0x264 / +0x268 | dirLightSunLimitAngle / dirLightMoonLimitAngle | float | 0 / 0 |
| +0x26C / +0x270 | dirLightAttenuStart / dirLightAttenuEnd | float | 1 / 0 |
| +0x274 / +0x278 | cloudiness / skyLightLuminanceScale | float | 0 / 1 |
| +0x27C | interpolateTimeInSecondOfDirLightSteppedMove | float | 3.0 |
| +0x280 / +0x284 | gmtTimeDifference (int32) / multiScatteringOrder | | 9 / 3 |
| +0x288 / +0x28C / +0x290 | (name not printed, LIKELY year) / month / (LIKELY day) | uint | 2010 / 12 / 20 |
| +0x294 / +0x298 / +0x29C / +0x2A0 | numBands (sky light SH) / localFlags / priority / divisonNumOfDirLightSteppedMove | uint | 3 / 0xC3E / 100 / 175 |

Bool flags (bit positions not decoded): `enable`, `skyEnable`, `sunLightEnable`, `isCascadeBlend`, `castShadow`,
`dirLightFade`, `disableSkyCapture`, `skyLightEnable`, `usePrecomputedAmbient`, `fogEnable`,
`expandHorizontalLineColor`, `isSteppedMoveOfDirectionalLight`. Also `coefficients` (SH data, offset not shown).
HYPOTHESIS: `isSteppedMoveOfDirectionalLight` + 175 steps + 3 s interpolation = Fox moves the sun in steps through the
day to stop shadows from crawling.

**Runtime path (what the Lua setters walk).** Manager `[exe+2be14a0]` (0x100 bytes, made by exe+6b0da0, handle copy
exe+6b1c40): lock +0x88; active list count +0xD8, array +0xE0; remove list +0xE8 / +0xF0. Per entry: +0x1B0 = 48-bit
path code of its `.atsh` (the C setters take a path; the Lua functions always pass the empty one, which means "the
current one", exe+1b5950);
`(entry+0x10)->vfunc[1]()` returns an object whose +0xCC bit 0 = sun light on, bit 1 = shadow on;
`[entry+0x320]+0x48` = influence of fog; `entry+0x3E0 |= 2` = "changed". Entries reach past +0x3E0, so they are a
render-side object, not the 0x2B0-byte entity (VERIFIED static); their class and the way to the live entity are not
known yet (log line 3).

**`TppAtmosphereBody`** (class exe+773300, size 0xD0): uint at +0xBC (name at exe+21aad7c, LIKELY `hour`), minute
+0xC0, second +0xC4, daySkyLightScale +0xA8, nightSkyLightScale +0xAC, mieHeightScale +0xB0, mieAnisotropy +0xB4,
cloudiness +0xB8. HYPOTHESIS: the runtime state (time of day, cloudiness) the atmosphere is evaluated at.

**Time-of-day key driver `[exe+2bed420]`.** exe+76baf0 sets a requested time (+0x60; +0x68 bit 0 = changed);
exe+76be80 walks key lists (seconds since midnight, wrap at 86400) and interpolates between keys. Fed by exe+603ac20
from `[entry+0x198]+0x1E0`. LIKELY the system that animates light / sky parameters over the 24 h clock.

### 2.3 TppSkyClouds3

`[exe+2be8628]` is a clouds manager, not the 0x80-byte `TppSkyClouds3` entity (whose only property is `param`, a
`TppSkyClouds3Param` struct at +0x78). Luminance scale +0xB8 is copied into clouds material constant 0.x by exe+732c30
(LIKELY the same object); the clouds also get the tonemap vector at index 5. Lock +0x100.

### 2.4 Colour correction

Controller `[exe+2be1540]` (getter exe+6b5820), lock +0x190. 0x20-byte record per slot: float3 at `slot*0x20 + 0x00`
(w kept), LUT texture handle at `slot*0x20 + 0x10`; the two float parameters are written by scrambled setters whose
offsets are not decoded. Base 0x10 and stride 0x20 come from scrambled constants read from the file: LIKELY (the
protector could change them at run time). Lua uses slots 2 and 6; exe+7a0160 calls exe+6b58a0(controller, 4).
HYPOTHESIS: same priority rule as the tonemap (lowest set slot wins).

## 3. Read-only log lines that would confirm this in game

Each one: default off, one at a time, read only, `_snprintf_s(_TRUNCATE)`, null-check every pointer, never call or
hook protected code.

1. **Tonemap source** (most useful): every 2 s read `[exe+2be5c10]` +0x30, +0x10 / +0x14 / +0x28 / +0x2C, threshold[4],
   range[4]; compute (a, T, b) with §1's formula and print it next to the F11 debug readout of `cPSMaterial[0]`.
   Confirms the chain, the slots and the live white point (expect ~4.2 in daylight). Then night, rain, goggles on.
   **Built 2026-10-17** (`tone_source_log` in `mgsvcs_core.cpp`, `[tonemap] source_log`, default 0; UNVERIFIED, needs a
   human run). Slot reader exe+70a750 decoded: a slot's value counts only if the mask has the active slot's bit
   (`BT mask, active`), value = float at `base + active * 4`; the range reader passes `base + 0x18`. VERIFIED (static).
2. **Dominant light**: `[exe+2be1280]` +0x4B0..+0x4BC and globals exe+2a39048..+2a39058, once a second near a lamp at
   night. Confirms the viewport and the fade weight.
3. **Atmosphere entries**: `[exe+2be14a0]` +0xD8, then per entry: pointer, vtable as exe+RVA, +0x1B0, `[+0x320]+0x48`.
   Gives the vtable for the next Ghidra round and the way to the live entity (sunLux, colours, shadow ranges).
4. **Clouds**: `[exe+2be8628]` +0xB8, +0xD8, +0xD9 (compare with the clouds material constant 0.x).
5. **Colour correction**: `[exe+2be1540]` slots 0-7: handle at +0x10 + i*0x20 (null or not), float3 at i*0x20.

## 4. Next static rounds

- TppAtmosphere entity vtable exe+2207330 (update / apply): where sunLux, sun colour and skyLightSunScale go each frame.
- The atmosphere entry class (vtable from log line 3).
- exe+73a1b0 (uses the tonemap vector; sky?), `TppNightVisionParam` remaining offsets and its tonemap slot.

## 5. What Lighting v1 can now read from Fox instead of guessing

1. Tonemap: Fox's own threshold and white point per priority slot at `[exe+2be5c10]`, and the exact maths to (a, T, b);
   the same vector also drives ocean, clouds and about six other passes.
2. Sun / moon / sky: the full TppAtmosphere property layout (sunLux +0x24C, moonLux, sky light scales, sun colour terms,
   shadow ranges, lat / long / date); one log line away from the live entity.
3. Dominant light: the FX light direction + blend weight at viewport +0x4B0, and its tuning globals (45 / 22.5 deg, 4/s).
4. Clouds: luminance scale +0xB8 and enable +0xD8 / +0xD9 at `[exe+2be8628]`.
5. Colour correction: the LUT / parameter slots at `[exe+2be1540]` (Lua uses 2 and 6).

## 6. In-game check (2026-10-18, probe session; evidence `analysis/raw/probe_run_2026-10-18.txt`)

| Item | What the game showed | Verdict |
|---|---|---|
| Tonemap fallback (§1) | read from exe+2be5c20 as (1000, 999, 0.03162): the addresses fit this exe | VERIFIED |
| Tonemap curve (§1) | slot 3 (the level's `TppTonemap` entity): **T 0.6, R 4.0** -> (a, T, b) = (4.8659, 0.6000, 0.4533), T + b = 1.053, a*b*b = 1, the values ADR-0025 measured on the GPU. Unchanged by weather and time of day all session | VERIFIED; white point **4.0** (the recon guessed ~4.2) |
| Tonemap slot 1 | twice (about 8 s and 2 s) slot 1 took over with T 1, R 16: T > 0.999, so the fallback, i.e. **no curve** while it is active | VERIFIED behaviour; LIKELY night-vision goggles (the test turned them on once) |
| Dominant light (§2.1) | search on, tuning at the defaults (0.785 / 0.393 rad, 4 /s); weight 1 except short fades (0.33-0.74); outdoors the direction's y = **minus Fox's directional light y** in 7 of 8 samples (sun by day, moon at night) | VERIFIED |
| Atmosphere entries (§2.2) | 1 entry all session: vtable exe+220fcc8, an embedded vtable exe+220fcd8 at +0x10 (so `entry+0x10` is an object, not a pointer), path code d8fd1368c292, influence of fog 0.3 (briefly 0 and 0.32-0.6), +0x3E0 flags toggling 0 / 0x100000 | VERIFIED layout; vtable slots 0-1 are clean-up code, live sun values still open |
| Clouds (§2.3) | `[exe+2be8628]` was **null all session**; its code checks for null before use | the TppSkyClouds3 manager is not created in this free roam: HYPOTHESIS (level without that entity) |
| Colour correction (§2.4) | controller found; slots 0, 1 and 5 hold a LUT, 2 / 3 / 4 / 6 / 7 are empty with float3 = -FLT_MAX (the "unset" marker); slot 1 and 5 float3 move between (1, 1.1, 1.1), (1, 1.11, 1.05), (1, 1.05, 1.14) | VERIFIED layout (base 0x10, stride 0x20); what slots 0 / 1 / 5 are: open (the Lua slots 2 and 6 were unused) |
