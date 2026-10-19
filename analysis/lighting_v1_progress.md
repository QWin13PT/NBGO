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

## S6 step 1: our clouds light the shade (`[lighting] cloud_shade = 1`, 2026-10-19)

Before: the shade (ray-traced GI, stand-alone) took its sky light from our sky matched per channel to Fox's weather sky map,
handing back to Fox's sky map by the weather's overcast amount; beyond the rays' reach Fox's own (weather) ambient stayed.
Now, while our clouds draw (`clouds_drawing()`): `SkyLight(d)` in rt_resolve_cs = the clear model sky SH at the physical level
(state [28]) x the sky light under our clouds / clear's (the clouds' ambient [3], t8), the same sky as the haze; no hand-back.
Where the rays fade out with distance, and in holes, the rest is Fox's ambient re-coloured to that sky (the guess Rm = our
sky / Fox's sky at the normal, Fox's own shadowing kept) at full weight instead of Fox's own ambient. Built, compiles (/WX);
NEEDS TEST (clear / cloudy / rain: the shade's colour and level should follow the clouds, and near / far shade match).
## S6 step 2: the visible sky keeps its clear-weather level (part of `[clouds] clear_sky`, 2026-10-19)

Fox scales its sky by weather (sky draw cPSMaterial: [3].w sun intensity 1.57e5 clear / 2.36e5 overcast, [0/4/6].w tint 1.25
1.12 1.10 / 1 1 1, [5].w fog over the sky 0.3 / 1, [7].x night glow 15 706 / 23 560) and by the clock (twilight 79), so one
held clear value would be wrong an hour later. atmo_sky_cs pass 4 (state [29..34]) measures Fox's own ratio clear / weather
while a weather fades in, against its values just before the fade, and holds it until the next change; in bad weather the sky
dome (and our clouds' level, which uses the same sun intensity) takes Fox's values now x the held ratio (t7 = the state).
The "steady" flag is current == next (state weather[0] == weather[2]). Offline replay of the logic (clear -> fade -> overcast
while the clock dims Fox's values -> fade back): the held sky stays at the clear level, follows the clock, and lands on 1.0x
in clear without a jump. Built, NEEDS TEST.

Next S6 steps: the non-ray ambient (GI off) and the voxel band; Fox's fog colour over the sky (its fog texture) still follows
the weather.

## Test round 2026-10-19 (5): red light at dawn / dusk, bright band on the horizon (screenshots 20261019130045..130625)

| Human | Cause (from the log and the code) | Fix | Tag |
|---|---|---|---|
| "the lighting becomes red when the sun goes down and up" (18:21: red land, dark blue sky) | Fox's light pass draws the moon from 18:14:13 (its IsNight bound; log: raw light ~340 at 18.20 h, ~8 at 18.24 h), but our day factor ramped 18:15 -> 18:45 around a guessed 18:30: the moon's light got the sun's colour through our air from a sun 4.5 deg below the horizon, (4.7, 0, 0) | the day factor from Fox's night bounds 06:04:33 / 18:14:13: 0 there, 1 a quarter hour inside the day (sun colour, fog, clouds) | VERIFIED (log) cause, NEEDS TEST |
| same (06:17: everything red, clouds dark) | Fox keeps its day light from 06:04 (until 18:14) with the visible sun still below the horizon (-1.6 deg at 06:17). With `true_sun` the sunlight colour came from our air at -1.6 deg: (4.47, 0.07, 0) at Fox's brightness; the model sky was a dark twilight sky (physical sky light 0.17x Fox's) | while Fox's light is the sun, the sun our model is lit by (state [25]) stays at least 4 deg up (`[lighting] sun_floor`, NOW TESTING S1 slider): our air at 4 deg gives 1.93 / 0.81 / 0.18, Fox's own dusk light is 1.95 / 0.80 / 0.13; the clear-weather log has physical / Fox sky 0.9-1.1 from 2 deg up. The held anchor now covers Fox's whole day. [28].w = the day factor: S6's shade and the clouds' haze blend back to their old paths at night (the model sky is black there; this was only right before S6) | NEEDS TEST |
| "the fog over the horizon still is not fixed" (rain: a bright band on the far mountains; cover 1.0: a sunlit snowy peak) | the clouds' shadow map covers 20 km around the camera (origin snapped to 2.5 km: 7.5-17.5 km each way); past it the sun pass and the fog took no cloud shadow at all, so far land and the haze in front of it stayed sunlit under a rain deck | the map has a mip chain (GenerateMips after the shadow pass); past it the sun pass and the fog take its mean (1 x 1 mip), faded in over the map's outer 10 %. Offline check: the texture builds with 9 mips, mip 8 = the mean (0.3997 vs 0.4000) | LIKELY cause, NEEDS TEST |

Title helicopter (screenshot 20261019134005, human: "does it make sense how the clouds are positioned?"): the camera sits at
(0, 1198, 0) for the whole title (log; the ACC is the same scene), the clouds ~1 km above (clear row, base 1600 + 600 m), lit
by the game's sun: the heights fit. But with no weather the region is the save's (`vars.locationCode` 10 -> Afghanistan: dry,
x0.6, higher) over open sea. Now, while the game has no weather (title, ACC), the clouds take the sea's row (Mother Base:
x1.1, type -0.05) with the base kept at least 1600 m (400 m above that camera; the row's -400 m would put the helicopter in the
cloud bases); the menu's region line says so. Built (dist AF060159), NEEDS TEST. Not changed: the helicopter does not move in
the world, so our clouds pass the window only with the 8 m/s wind.

Replay of the screenshot times (sun colour / weight, before -> now): 06:17 (4.47, 0.07, 0) x 1.0 -> (1.93, 0.81, 0.18) x 0.83;
18:10 (4.67, 0.01, 0) x 1.0 -> (1.93, 0.81, 0.18) x 0.27; 18:21 (4.70, 0, 0) x 0.80 -> Fox's own (moon) x 1. Shaders compile
(atmo_sky_cs pass 4 0.5 s, atmo_fog_cs 0.5 s, the rest < 0.3 s); plugin builds (/WX); cloud preview runs (atmo buffer 96 bytes).

## S7: one air, one curve (`[lighting] sky_haze`, `sky_curve`, NOW TESTING, on; 2026-10-19)

Why (world_state_research L7, L8, L9; the recurring "fog over the horizon"): the land was finished by our fog, our eye
adaptation and our curve, the sky dome by the game's weather fog column (`g_tex_fog`, base amount 0.3 in clear), no adaptation
and Fox's TppTonemap. Where far land meets the sky two different airs touched: the seam.

One air: the fog pass (atmo_fog_cs) also writes u1 = the haze along every view ray to the end of the air: the same march as
the land (Fox's shadows, lamps, the clouds' shadow, our sky light), then the haze and ground-fog layers to infinity in closed
form. Air mass on the sphere: mu_eff = (mu + sqrt(mu^2 + 4c^2)) / 2, c = sqrt(2H / (pi R)); checked against a numeric
integration: within 6 % at every height for H = 1.2 km and 100 m (the plain sqrt(mu^2 + c^2) was 22 % off at 0.5 deg). Land
texels get it too (as if the surface were not there), so the dome's bilinear fetch is smooth at the skyline; the combine still
gets (0, 0, 0, 1) on sky texels. The sky dome (t6) applies sky x a + rgb after Fox's tint, in place of Fox's fog column; the
clouds stop applying the land's haze themselves while it runs (it covers them; else it would count twice).
Level check (estimate, clear noon): the haze's far colour ~0.65 (sky light: SH/pi ~0.04 x level ~20.6 x 0.785) + ~0.15 (sun
side-on) vs Fox's horizon sky ~0.75 (in-scatter ~0.05 x sunI 12.5 x tint 1.2), so the same order: the far haze should
meet the horizon, not glow over it. LIKELY, NEEDS TEST.
Expected visible change: the upper sky loses Fox's 30 % base fog, so it is a deeper blue; the band over the horizon becomes
the land's haze (grey-blue in clear, grey under our clouds).

One curve: the sky gets the combine's eye-adaptation factor and its curve (GT when the land uses GT; Fox's curve with the sky's
own constants otherwise) and the hue-preserving shoulder. With the human's settings (Fox's curve, adaptation off) it changes
almost nothing.

Built (dist 4779D0C3), shaders compile (atmo_fog_cs 0.6 s, sky_dome_ps 0.2 s). Cost: sky texels now run the fog march too
(not measured). Not done: the water (the sea's own horizon) and the rain combine path.

## Our fog vs the game's: thickness measured (2026-10-19)

Human: "when I replace vanilla fog with our own, things far away seem much crisper". Measured on two captures by exporting
the game's combine draw (`captures/emu/<capture>_fogcmp`, script in the session scratchpad `fog_compare.py`): the game's fog
transmittance from its 128-slice volume at every pixel's depth, as DR_VolFog_TppTonemap samples it, against our haze at the
same pixels (clear-weather density 3e-5 / m x the human's strength 1.31, scale height 1.2 km):

| Capture | 100-300 m | 300-1000 m | 1-2 km | 2-4 km |
|---|---|---|---|---|
| `phase2a_field_exhigh` (Afghanistan, night), game / ours | 0.87 / 0.99 | 0.73 / 0.99 | 0.40 / 0.96 | 0.10 / 0.88 |
| `africa_water` EID 14192 (Africa, day), game / ours | 0.86 / 0.99 | 0.65 / 0.98 | 0.54 / 0.96 | - |

The game's fog is ~10-20x thicker near the ground (extinction ~4-8e-4 / m, visibility ~5-10 km) than ours (~4e-5 / m,
visibility ~100 km); real clear air is ~1-2e-4 / m (20-40 km). So with ours in place of the game's (its share is 0 while our
clouds own the haze) the distance loses most of its haze. VERIFIED (two captures). Ours was never calibrated against the game's
fog (world_state_research L14: the game's fog density is not read). Fix proposed: the thickness from the game's own fog volume
per pixel (its weather, place, time and mission fogs), the light from ours (sun and shafts, cloud shadows, our sky).

**Built 2026-10-19 (`[lighting] fog_game_thickness = 1`, NOW TESTING S7, dist BA330FAF, not deployed).** The fog pass reads
the game's fog volume (the combine's t12, bound at t7) as its combine does (`FoxFogT`: zEnc = saturate(log2(vz) x
cPSScene[25].x) x 127). Each march step's optical depth = the drop of the game's transmittance over it (never rising again) x
the fog strength (1.0 = the game's own); the light per step stays ours; the albedo is our haze / ground-fog mix at that
height. The rest to the surface the same way. The game's own fog share is 0 while it runs (no double fog). Replay on both
captures (`fog_thick_check.py`): the result equals the game's own transmittance within 0.006 at every distance, and the game's
transmittance never rose along a ray.
Sky (S7): the game's volume is opaque at its far end (transmittance ~4e-4 in both captures; far end 12 km at night in
Afghanistan, 37 km in the Africa day frame), so the sky haze goes on by the game's own sky-fog amount and formula
(`fogAmt = [1].w + [5].w x hf`, this weather's, no clear-weather hold), with our haze (u1) in place of its fog colour. The
upper sky gets the game's base fog (0.3 in clear) back, in our colour. NEEDS TEST.

**Test 2026-10-19 (screenshots 20261019153253 game fog / 153343 ours thin / 153345 ours with the game's thickness, one
spot):** the thickness was right, the light was not: our own in-scatter is white and about twice the game's fog colour, so
with the game's thickness it became a white veil (far valley 214 / 206 / 206 vs the game's 143 / 145 / 142; horizon sky 251
white, almost no detail), and the game's exposure then darkened the near ground (road 166 vs 197). The game's far backdrop
mountains carry its own teal fog in vanilla too: they match only a sky and haze of the game's colour.
Fix (`[lighting] fog_game_light = 1`, NOW TESTING S7, dist 0C615FBE): `FogLightGame` in atmo_fog_cs: the game's own
in-scatter (its volume's rgb at our opacity) x m, m = our march's light / the same march in clear, unshadowed light
(luminance, so the hue stays the game's): sunbeams through the game's shadows, cloud shadows, the sky dimmed under our
clouds; toward our own light at the game's level by our clouds' cover ((cover - 0.3) / 0.6); our lamps' glow on top. The
sky (S7) the same from the volume's far end, taken by the game's sky-fog amount. In clear, unshadowed, at strength 1.0 it
is the game's fog exactly (the thickness telescopes to the game's, checked on two captures). NEEDS TEST. atmo_fog_cs
compiles in 1.6 s (was 0.7).

**Outcome 2026-10-19: archived.** Human after testing the game-light version: "It doesn't work very well. Let's use vanilla
fog instead." Our volumetric fog (with S7's sky haze, the game-thickness and game-light switches) is in developer tools >
ARCHIVED > "Our volumetric fog", off by default. The player menu offers OFF / SUNBEAMS (the game's fog + our light shafts),
ENHANCED picks SUNBEAMS, a saved VOLUMETRIC loads as SUNBEAMS; the fog sliders left the player menu. ADR-0044 amendment
2026-10-19 (4). Built (dist 5460B3B0), not deployed.

## Green light under broken cloud (fixed 2026-10-19, screenshots 20261019142657 / 142701 / 142703)

Human: "when sunlight and lots of clouds, the lighting looks a bit greenish". The three shots are one spot at cover override
0.00 / 0.39 / 0.64, clear weather, sun unblocked: green chromaticity (linear) 0.33 -> 0.37-0.39 on every patch, sun and shade;
the light added between 0 and 0.64 on the sunlit rock was ~(0.04, 0.14, 0.04) (green ~3x red and blue). Cause: the sky light
under our clouds (S6 shade, the haze) was the clear model sky x ONE RATIO PER CHANNEL (sky through the clouds / clear), clamped
at 4. The clear sky has little red, so under broken cloud the red ratio hit the clamp while green did not: the light lost red
and came out green. Fix: two terms, no per-channel division: the clear sky x the luminance share of it that passes the clouds
(clouds' ambient [4].x) + the clouds' own light ([3].rgb: its cosine-weighted mean / the clear sky's luminance) x the clear
sky's luminance overhead x (1 + n.y) / 2 (atmo_sky.hlsli `AtmoSkyUnderClouds`; rt_resolve S6 and the fog's own haze, so the
S7 sky haze too). Preview: the clouds' own light is neutral to warm in every shot (cloudy 0.94 / 0.86 / 0.78, rain 0.34 / 0.31
/ 0.29, sunset 0.70 / 0.41 / 0.22), the clear sky passing 0.94-0.96 in clear, 0 under decks. VERIFIED (cause from the images
and the code; fix offline), NEEDS TEST. Built (dist 4F948963).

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
