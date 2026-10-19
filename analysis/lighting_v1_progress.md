# Lighting v1: progress of stages S1-S3 (2026-10-18)

Plan: `analysis/world_state_research.md` Part 4 (ADR-0044 amendment 2026-10-17). Every stage is off by default (or behind a
switch) and is switched in the developer tools > NOW TESTING block (top of the developer tools). Confidence tags as in the
project rules.

## S1: sun brightness anchor (`k_anchor`) and calibration

What it does: on clear, steady daytime frames (Fox's day 06:04:33-18:14:13 minus 15 min each end, sun above 15 deg, raw sun
light above 100 Fox units) `atmo_sky_cs.hlsl` pass 4 measures Fox's sun above the air (raw light / our air's transmittance),
smooths it over ~10 s and holds it otherwise; on those frames with the sun above 30 deg it also measures how much our physical
sky must be scaled to equal Fox's sky (open ground, M3), and holds that. With `[lighting] sun_anchor_hold = 1` (menu: "S1
anchor") the physical sky level (Sky level > 0) uses the held anchor x this frame's exposure x the held calibration.
Log: `anchor (S1)` every 10 s; state rows [22] anchor, [23] M3, [24] calibration (state buffer now 26 rows).

| Check | Result | Tag |
|---|---|---|
| Anchor stable at clear noon | 26 780, within 0.1 % over 20 game minutes; refuses to measure on the title / ACC (no weather) | VERIFIED (logs 2026-10-18) |
| Held through rain | 26 765 held while Fox's live sun fell 12x (~2 200) | VERIFIED |
| Calibration | x9.17 = 1 / 0.109 as predicted from the uncalibrated run; held through rain | VERIFIED |
| Gate M3 (real clear days 15-35 %) | after calibration physical = Fox-matched = 22.8 % at clear noon; rain 79.6 % vs 79.1 % | VERIFIED |
| Bad first value | a stray 0.1 at load once became the first measurement (40 s to recover): fixed (floor 100, jump when > 4x off) | VERIFIED (fix in the second run) |
| Visible change | none by design until a consumer reads the physical level (S3) | - |

## S2: our copy of Fox's rain combine (our lighting stays on in rain)

`src/shaders/replacements/{d7138b85de8a18b7,ecc2ed5838132f1a}-ps_replace.hlsl` = the normal combine copy with `MGSVCS_RAIN`
(the plugin inlines `b94d5406d4afc98b-ps_replace.hlsl` into them before compiling, so the shader cache key covers it). The copies
always compile when Fox creates its rain shaders; `[tonemap] rain_copy` only picks the start state; the menu switch is live.

| Check | Result | Tag |
|---|---|---|
| Normal combine unchanged | its three variants compile to the same bytes with MGSVCS_RAIN off (hash before / after) | VERIFIED |
| Exactness gate | `tests/emu/run_rain_emu.bat`: Fox's DXBC vs our copy on synthetic inputs, smooth inputs: all cases within 2e-4 | VERIFIED |
| Fox's tone-curve pole | at x = T - b Fox's GPU code cancels (output snaps to 1/512 steps, 0.25 or NaN exactly on it); ours returns x. The rain build picks instead of multiplies (no NaN speck); the normal combine still has Fox's form | VERIFIED (emulator) |
| In game | compiled, captured, bind-time swap active; human: rain "lighter, distant fog bluer" with it on | VERIFIED (log), see fog below |

Why lighter / bluer: with S2 our layers run in rain for the first time (bounce light; our fog, which replaces 65 % of Fox's with
the clear-sky model: no clouds yet). First answer: the fog hand-back below. The bounce's share is still to be seen.

## Fog hand-back (`[lighting] fog_overcast`, default 0)

Our fog gives way to Fox's by the weather's overcast amount (table: clear 0, cloudy 0.6, rain / fog / pouring 1, sandstorm 0.7),
like the visible sky (`sky_overcast`): our fog strength x (1 - ov), Fox's kept share -> 1. Built 2026-10-18. **NEEDS TEST** (the
first rain test ran with S2 off: another session's deploy reset `rain_copy` to 0 a minute after it was set).

## S3 step 1: our sky as the ray-traced sky light

Switch: developer tools > NOW TESTING > "Sky light from our sky" (`g_atmoSkyLight`, existing). `rt_resolve_cs.hlsl` SkyLight:
our matched sky (with S1's level when Sky level > 0), and in bad weather it gives way to Fox's sky map by the same overcast
amount as the visible sky (`sky_overcast`), so the scene is lit by the sky that is drawn. Needs Global illumination = Ray
traced. Built 2026-10-18, **NEEDS TEST**. Not done yet: the non-ray sky light (`sky_light_ps`), the fog's sky term, the sea's
out-of-view sky, caustics colour; gate M1 (one sky) and the reference shade.

### Turn-edge strip: one rule instead of per-light fixes (`[lighting] rt_fill_nearest`, default 0)

Cause: the ray result is a few frames old, so a fast turn uncovers a strip it has not reached (wider than the old fill's
128 px search); with S3 on that strip showed Fox's ambient ("S3 off" border, human 2026-10-18). The first two fixes put a sky
guess there (our sky / Fox's sky at the normal): right at noon and at night, wrong at dusk in Afghanistan, where the bounce
outweighs the sky. Same-frame rays are not the answer: the GI resolve runs in the same command list as the ray inputs, so even
then it reads the previous frame's rays (and it costs frame rate).

The fix: every pixel with a ray result stores C = its result / the guess (what the rays found that the open sky does not tell:
shelter, bounce) in a half-res pyramid (`rt_fill_pyr_cs.hlsl`, each level the 2 x 2 mean, empty texels not counted); a pixel
without one takes guess x the nearest C (`voxel_nf_blur_cs.hlsl` FILL_PYRAMID, fine to coarse), at any distance. No light model:
C is measured in the current light. Only with no rays anywhere on screen (first frames, a cut) is the guess used alone. The old
fill compiles to the same bytes with the switch off. Built 2026-10-18, **NEEDS TEST** (dusk, Afghanistan, fast turns, switch
on / off).

## Visible sun (`[lighting] true_sun`, default 0) - found 2026-10-18 night

Finding (VERIFIED from the plugin log and captures): Fox's light direction (shadows, N.L) never drops below ~24 deg. At
17.7-17.9 h it is still 24-26 deg up while its raw light is 1/12 of noon and deep orange (RGB ratio 1.95 / 0.80 / 0.13). The
sky draw has its own sun (`cPSMaterial[3]`), which goes down: 10.5 deg in the twilight AFR capture. The anchor was computed
against the clamped light, so it drifted with the clock: 26 800 at noon, 18 900 at 8 h, 6 100 at 17.5 h, 2 300 at 17.8 h,
700 at 18.1 h. A held value was then wrong at any other hour (a session held 3 057 from an evening reading and used it in
rain at 15.2 h). The noon-to-17.8 h drop of Fox's sun (x0.084) matches real air at a ~4 deg sun (~x0.076), so Fox's sun
looks physical for the real sun height. Tag: LIKELY until the log's two k values are compared over a clear day.

Change: the plugin copies Fox's sky constants at its sky draw; `atmo_sky_cs` pass 0 writes [26] (the visible sun) and [25]
(the sun the model is lit by: the visible one with the switch, else the light). The sky view, the SH sky light (S3), the anchor
and calibration, the clouds' light, and the sunlight colour through our air (sun pass, fog) use [25]. Cloud shadows, M3's
sun on the ground and every shading direction keep Fox's light. With the switch off nothing changes. The log's
"anchor (S1)" line now ends with both sun heights and the anchor against each ("k vs light", "k vs visible sun"), switch on
or off. Built, compiles; **NEEDS TEST**: over a clear day, "k vs visible sun" should stay roughly constant while "k vs light"
falls toward dusk.

**Test 2026-10-19 (log):** at 16.75-17.09 h Fox's light stayed at ~26 deg while the visible sun went 13.7 -> 9.8 deg; "k vs
light" fell 14 650 -> 12 580, "k vs visible sun" held 18 400-18 800. VERIFIED: the visible sun is the right sun for the model.
It is ~30 % below the noon value (26 800) at ~10-13 deg, so our air dims a low sun less than Fox does (haze / extinction at
low sun): LIKELY, open.

## Cloud bloom: the sky's alpha (fixed 2026-10-19, always on)

Human: "the clouds are producing a bright bloom, and brightness has nothing to do with it". Cause (VERIFIED from the code and
FINDINGS): the image's alpha holds the HDR luminance as sqrt(L / 32), written by the combine and read by the bloom and the DOF
bake, and Fox's sky leaves 0 there. Our sky copy wrote the clouds' opacity, which reads as L = 32 x opacity^2, so every cloud
glowed whatever its brightness. This is likely also the earlier night glow. Fix: our sky writes 0 as Fox's does. The stars still
hide behind the clouds: `cloud_alpha.hlsl` puts the opacity into alpha just before Fox's star draw (sky pixels only, by the
depth test) and writes 0 back right after. **NEEDS TEST**: clouds without a halo; stars hidden by clouds at night.

## Cloudy = overcast (weather table, 2026-10-19)

Fox's "cloudy" weather is an overcast sky (grey sky set, overcast flattening 1), but our table gave it broken cumulus (cover
0.62). With the cloud amount slider at ~0.3 (log: cover 0.29 in rain), most of the sky stayed open and showed Fox's grey-white
overcast sky: "the sky changes colors instead of just being filled with clouds". Our cloudy row is now a deck with breaks (cover
0.90, type 0.45, sheet 0.70). Preview: the cloudy shots are grey decks with a few lit breaks. Set the menu's cloud amount
to 1.0 for the test.

## Test round 2026-10-19 (bloom fixed; five issues) and fixes

| Human | Cause | Fix | Tag |
|---|---|---|---|
| "S4 cloud lighting looks way dark, especially from distance" | the physical level (pi x anchor x exposure) is right for the sun, but Fox's sky is brighter than physical (the S1 calibration is x9.5), so the clouds' sky light and their aerial perspective come out far too dark next to Fox's sky | S4a renamed "experimental" (off); the default match to Fox's sky is made weather-proof instead (next row) | LIKELY |
| "overcast and rain still have a gray sky" | Fox re-bakes its sky table (t3) with grey constants in overcast (sky draw cPSMaterial: Rayleigh 0.04 grey and Mie g 0.077, vs 0.0058 / 0.0135 / 0.0331 and 0.873; VERIFIED in the clear and overcast captures) | `[clouds] clear_sky = 1`: a copy of Fox's clear table, taken every 2 s while clear and steady, plus the clear constants, for the sky draw in other weathers (the table covers every sun height). The clouds' brightness match (kk) then uses the clear sky in every weather too | NEEDS TEST |
| "too many clouds by default; clear should have 0 to small clouds" | clear row cover 0.32, cumulus 0.55, cirrus 0.70 | clear 0.12 / 0.45 / cirrus 0.15 (sandstorm 0.10); the cover rises in ~15 s and falls over ~4 min (a clearing), jumping after a load. Preview: a few small cumulus | VERIFIED (offline) |
| "a mix of types: big lines with dense big clouds" | cirrus streaks (0.7) + type spread +-0.3 (v2 +-0.45, banks x0.7, towers inside decks) | type spread +-0.175; v2 banks x0.35, no towers inside a deck | VERIFIED (offline) |
| "the cloud shadow follows the player" | Fox's sun is two passes: the cascaded one within a box 74-112 m around the camera, the distant one beyond it with no shadows. Ours cast cloud shadows only in the first: a shadowed circle around the player | S5: our copy of the distant pass (`MGSVCS_SUN_DISTANT`, both ES ed19abbe and rain 5be2263f), with the cloud map and the air colour; `[lighting] distant_sun = 1`. Emulator (`run_sun_emu.bat phase2a_field_exhigh_distant`, EID 13219 exported): ground pixels exact (12 of 3.9 M diffuse channels > 1 %, mean 2e-7); sky pixels differ (degenerate normal), which Fox's stencil never draws | VERIFIED (emulator), NEEDS TEST in game |

## Test round 2026-10-19 (2): screenshots 20261019101027 / 101918 / 102310

| Human | Cause | Fix | Tag |
|---|---|---|---|
| "when clouds are 0 it still shows some weird clouds" | the amount slider scaled only the volumetric cover; the cirrus sheet (a bright streak near the sun) and the mid-level sheet kept the weather's amount | amount (0..1) scales cirrus and the sheet too; 0 = no clouds of any kind | NEEDS TEST |
| "the amount of clouds should be based on weather and location, with an option to change it for testing" | cover was weather only | region from the game's Lua (`TppLocation.IsAfghan` / `IsMiddleAfrica` / `IsMotherBase`, asked once a second by the photo-mode Lua module; logged "region for the clouds"): Afghanistan x0.6 / base +600 m / flatter, Africa x1.35 / -200 m / more convective, Mother Base x1.1 / -400 m; decks unchanged. NOW TESTING "Override the cloud cover (testing)" (`[clouds] cover_override`, absolute, at once). Clearing ~1 min (was ~4 min: "clear" with big clouds in screenshot 102310 was the slow clearing) | NEEDS TEST (the TppLocation names are LIKELY) |
| "the brightness of the sky changes based on weather. Is it normal?" | partly: the exposure adapts (normal); Fox's per-weather sky intensity and tint (art) also apply to our clear sky behind the clouds | not built: hold the clear-weather sky level through bad weather (the ratio at the weather change) | open |
| "the fog at distance doesn't match the lighting or the clouds" (102310: bright blue haze on the far mountains under dark clouds) | our fog's sun term knew only Fox's near shadow maps, and the haze beyond its 1 km march was "lit and unshadowed" | the clouds' shadow map in the fog (t2, `g_f4` / `g_f5`): each march sample, and three points on the far stretch | NEEDS TEST |

## Test round 2026-10-19 (3): screenshot 20261019104324

| Human | Cause | Fix | Tag |
|---|---|---|---|
| "the issue with the clouds and the bluish fog/haze" | our fog's sky light is the clear model sky (bright blue) however many clouds there are | the fog's sky light goes toward grey by the clouds' cover, darker in rain (`g_f5.y / .z`) | NEEDS TEST |
| "for location take into account Mother Base too" | it was in the table, but the region never arrived: the photo-mode Lua update only runs from the next mission start / checkpoint load (log), so the session stayed "unknown" | also asked after every script load (`MgsvCsRegionPoll` from `photo_lua_after_load`); names checked in the game's own scripts (`game_dumps`: IsAfghan 62x, IsMiddleAfrica 64x, IsMotherBase 54x, IsMBQF 22x) | NEEDS TEST |
| "place all important settings at the top, ticked where best" | - | NOW TESTING regrouped (clouds first: on, amount, brightness, cloud shadows past ~100 m, clear sky, cover override, formation); recommended on by default: S3 sky light (new key `[lighting] sky_light`), turn-edge fill, visible sun, anchor hold, fog hand-back, S2 rain copy, formation v2, distant sun, clouds | - |
| "if a cloud passes the sun it doesn't cast a shadow, only when the sky is covered" | the shadow map marched to the 9 km layer top in 16 even steps (~650 m apart at a 45 deg sun): small low clouds fell between the steps | march to the weather's tallest cloud (+200 m), 24 steps spaced t = L u^2 (dense at the base). Preview `clear_from_above`: small clouds cast dark shadows | VERIFIED (offline) |

Note: the end-user menu saved cloud amount 2.0 and brightness 0.49 (from before the bloom fix); with the automatic cover,
1.0 / 1.0 is the intended setting (button "1 / 1" in NOW TESTING).

## Test round 2026-10-19 (4): screenshot 20261019110656, "the haze should follow our clouds, not the weather"

Cause: three weather inputs coloured the haze. (1) The fog hand-back gives our fog's share to Fox's fog in bad weather. (2) Fox's own
fog is kept at 35%, coloured by Fox's weather sky. (3) Our fog's sky light is the model sky x the per-channel match to Fox's
(weather) sky map. Round 4's cover-based greying only touched part of (3).

Fix (`[clouds] own_haze = 1`, NOW TESTING "The haze is ours"): while our clouds draw, (1) and (2) are off, and our fog's
sky light = the clear model sky at the S1 physical level (atmo_sky_cs [28]: anchor x exposure x calibration, weather-independent) x
the sky light under our clouds / the clear sky's, traced each frame from the camera through the cloud layer over 64 directions
(cloud_march_cs pass 0 -> the clouds' ambient [3]). Preview (`cloud_preview.exe` now prints it): clear ~1.0-1.3, cloudy deck
1.72 / 0.84 / 0.37 (luminance ~1.0, grey), rain 0.60 / 0.31 / 0.14 (luminance ~0.36).

Clouds' diffuse floor: the light deep in thick cloud / under a deck now follows the two-stream estimate at the vertical depth,
mu / pi / (1 + 0.1125 tauL mu) (was 0.5 / 4pi / (1 + 0.15 tauL), ~8x darker at a deck's base, so a deck's underside gave ~0.13
of the clear sky's light where real overcast is about as bright). Preview: rain deck medium grey with texture instead of near
black; overcast deck with light and dark patches. VERIFIED (offline), NEEDS TEST.

Region: still "unknown" in this session although the bridge ran. Now the first answer is logged whatever it is, with
`vars.locationCode`, plus a second path (`vars.locationCode` against `TppDefine.LOCATION_ID`). NEEDS the next log.

## The land's haze on the clouds (2026-10-19)

Human: "working better. Shouldn't the haze apply to clouds too, so they become more faded as distance goes by?" Before, the
clouds faded only through the model's air (Rayleigh + Mie x the weather's haze, toward the clear sky's in-scatter). The land's haze
is our fog: 3e-5 / m near the ground x the weather's haze x the fog's strength (1.31 in the human's menu), ~4x the model's Mie,
and the fog skips sky pixels. Now `CloudAirHazeT` (cloud_common.hlsli): the model's Rayleigh + our fog's haze (scale height
1.2 km) and ground fog, in closed form along the camera -> cloud ray, x the fog's strength (cClouds row 13 `g_cHaze`, set from
the fog's own settings while it runs). The fade colour (own haze): the open sky's in-scatter along the view x the open share
of the sky + the clouds' mean underside light for the rest (cloud pass 0 -> the clouds' ambient [2]). A ratio on the horizon
colour tinted an overcast horizon tan; this does not. Preview (`cloud_preview.exe <out> _ 1 600 <haze 0/1>`): distant clear-sky
clouds fade into the horizon, and an overcast or rain horizon is grey like the deck instead of a bright blue band. VERIFIED
(offline), NEEDS TEST. Cost: cloud_march_cs compiles in ~1 s.

## S4a: clouds lit by the ground's sun (`[lighting] cloud_sun_level`, default 0)

In game the clouds were "glowing white blobs" (snapshots 20261014_155624 / 155649: clipped white with a bloom halo). Their
level was matched to Fox's painted sky (`kk x sunI`), which can inflate. With the switch: pi x the S1 anchor x brightness x
day x this frame's exposure, the same sun as the ground (Fox's sun units are light / pi). Without a measured anchor, the old
match is used. Best with `true_sun` (the anchor is then right at every hour). Built; **NEEDS TEST** (clouds on, clear
afternoon: shaded bases, no halo).

## S4b: cloud formation v2 (`[clouds] formation`, default 0; `evolve` = speed, default 2x real time)

A second, smaller coverage field drifts across the wind, so cells form and dissolve. The shape noise rises 0.7 m/s ("boil").
A field 4x larger makes banks and clear stretches. Towers (congestus) grow in the densest parts of convective fields. Anvil
tops are in the code for storm types. A mid-level sheet (altocumulus / altostratus) has its amount and height per weather in
the one weather table (cloud[5], cloud[6]). Cumulus builds into the afternoon (Fox's clock). In transitions, clouds lead a
turn for the worse and lag a clearing, and rain darkness follows. Rain / fog decks stay closed (coverage and density floor).

| Check | Result | Tag |
|---|---|---|
| Off = before | `tests\run_cloud_preview.bat` vs the earlier images: worst pixel 1/255 | VERIFIED |
| Evolution | preview at t = 0 / 600 / 1800 s: cells re-form, not just slide | VERIFIED (offline) |
| Mid-level sheet | looking up: cellular altocumulus patches; at sunset: present at the edges | VERIFIED (offline) |
| Rain deck | first a sunlit hole opened at 600 s; fixed with the deck floor, closed at 600 / 1800 s | VERIFIED (offline) |
| Anvils | not visible in the storm preview shots (the cells form a wall or leave the frame) | UNVERIFIED |
| In game | quarter-res march + reprojection, cost, weather transitions, time of day | NEEDS TEST |

Preview: `cloud_preview.exe <out> _ <formation 0/1> <time s>` (the exe from `tests\run_cloud_preview.bat`), new shots
`storm_anvils`, `storm_from_above`, `cloudy_sheet_sunset`. Comparison image: `captures/results/clouds_v2_compare.png`.

## Pending human tests (one session)

1. Rain, Africa noon: S2 on, then the fog box on / off (grey vs blue), then Bounce light on / off (is it too light?).
2. Clear noon and dusk, ray-traced GI: S3 on / off (shade colour and direction; dusk differences), Sky level 0 / 1.
3. Turn-edge fill: dusk, Afghanistan, fast turns with "Fill the turn edges from the nearest rays" on / off.
4. Visible sun: a clear session from morning to dusk with the switch on; the log line's two k values (and dusk sky colour).
5. Clouds on: "Clouds lit by the ground's sun" on / off (glow gone?), then "Cloud formation v2" on / off in clear, cloudy and
   rain, watching a minute (cells forming / dissolving) and a weather change.
