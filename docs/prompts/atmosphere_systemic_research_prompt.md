# Prompt: one physical "world state" for light, sky, air, clouds, weather and water

Paste everything below the line into a fresh session (Claude Code or Cursor) opened at the repo root.

---

You are doing a **research and design task only** for the MGSV: TPP graphics mod in this repo (IHHook plugin
`mgsvcs_core.asi`, D3D11 hooks on Fox Engine 1.0.15.4, our shaders in `src/shaders/`). **Do not edit code, shaders, the INI
or deploy anything.** The output is one report plus a proposed ADR text. Follow `CLAUDE.md` and the rules it imports
(`.cursor/rules/00-core.mdc`, `05-mentor.mdc`; read `20-recon.mdc`, `30-phases.mdc` and `40-testing.mdc` because this task
touches recon, phases and verification).

## Goal

Today the game's look comes from many layers that were built one at a time: Fox's own sun, ambient probes, baked sky,
fog and clouds, plus our sun pass, soft shadows, shafts, atmosphere model sky, volumetric fog, volumetric clouds, cloud
shadows, ray-traced sky light, screen-space GI, water reflections, rain sky and more. They are partly wired together, partly
not, so the picture can disagree with itself (for example overcast weather with clear-day shadows, a rain sky with no
cloud cover, clouds that glow instead of darkening the sun, water reflecting a different sky than the one on screen).

Find the best realistic, modern and **systemic** design for this game: **one world state per frame** (time of day, sun
and moon, weather and its transitions, cloud cover, humidity / haze, wetness, wind) from which every light term and every
consumer is derived, so that **weather, sun light, sky light, sky dome, clouds, fog / aerial perspective, shadows, bounce
light, lamps at night, exposure, water and wet surfaces all stay in sync**. It has to fit inside what a D3D11 hook on Fox
can do, on the human's GPU (RTX 4060 Laptop), and keep Fox's art direction as a reachable look.

## Part 1 — What the game itself has (Fox Engine data)

Collect every fact we already have about how Fox lights the world. Read first, re-capture only if something is missing,
and say which.

- `FINDINGS.md`: sections "Lighting", "Ambient source + sun shadow system", "Local lights already have shadow maps",
  "Lighting model", "Light transport vs an offline reference", "Sky / atmosphere", "Clouds", the water sections (sky and
  sun inputs of the water shaders), and anything on exposure / tonemap / bloom.
- `analysis/passes.md`, `analysis/fox_quality_settings.md`, `analysis/shader_catalog.json`, `analysis/resources_catalog.json`,
  `analysis/materials.md`, and the `analysis/frames/rdc_*` dumps for sky, clouds, ambient, light, rain, water, overcast,
  twilight and night captures (`rdc_clouds_*`, `rdc_ambient_*`, `rdc_*sky*`, `rdc_pixels_rain_africa.txt`, ...), plus
  `analysis/raw/asm_clouds_*`.
- Recon tools and what they found: `tools/rdc_find_sky.py`, `rdc_find_clouds.py`, `rdc_find_ambient.py`.
- `reference/prior_art/` (`cgworld_2015.md` is Kojima Productions' own talk on Fox lighting, `graphics_mods_survey.md`,
  `water_research.md`, `gpu_breakdown_video_*.md`), `PRIOR_ART.md`, `GLOSSARY.md`.

Build a table of **Fox's inputs and outputs**: weather struct (ids clear .. fog, transition and blend), time-of-day clock,
sun / moon direction, colour and intensity, the baked Bruneton inscatter sky (`Sky_Draw_TppBaked_ps`), the painted cloud
disk and the generativeClouds pass, the ambient probes / sky map, Fox's volumetric fog, the 1x1 white cloud texture in the
sun pass, shadow cascades and ranges, exposure / tonemap, rain and wetness, what the water shaders read for sky and sun.
For each: where it lives (shader, constant buffer slot, memory address, Lua), which captures prove it, and what is still
UNKNOWN. Also note gameplay-side weather: how weather is chosen and changes per region and mission (Lua / `gr_init`,
sandstorms, fog, rain, heavy rain), whether there is wind, and whether there is lightning in storms (thunder flashes).

## Part 2 — What we have built so far

Inventory every implementation that touches light, sky, air, clouds, weather or water's sky/sun inputs. Sources:

- `DECISIONS.md`: ADR-0030 (sky / atmosphere / clouds, with its amendments), 0031 (water), 0032 (PCSS sun shadows),
  0033 (light and air plan), 0034 (shafts), 0036 (radiance cache), 0037 (river v3, reflection chain amendments),
  0038 / 0039 (voxel GI, archived), 0040 (unified lighting + offline reference), 0041 (shadow range), 0042 (in-game DXR),
  **0044 (one lighting system, plan A then C — the current plan)**, plus 0025 / 0047 (tonemap, film look) for exposure.
- `STATE.md` (one line per thread) and `docs/state_history/STATE_2026-10-16.md` for the detail.
- Code: `src/plugin/mgsvcs_atmo.h`, `mgsvcs_lightmodel.h`, `mgsvcs_sunpreset.h`, `mgsvcs_clouds.h`, `mgsvcs_cloudlight.h`,
  `mgsvcs_water.h`, the atmosphere / light parts of `mgsvcs_core.cpp`, the Atmosphere and Light pages of `mgsvcs_ui.h`,
  and `src/ini/mgsvcs.ini`.
- Shaders: `atmo_sky_cs`, `atmo_fog_cs`, `atmo_cloudshadow_cs`, `atmo_view`, `sky_dome_ps`, `sky_light_ps`, `sky_vis_cs`,
  `sun_light_ps`, `sun_shafts_cs`, `contact_shadows_ps`, `cloud_noise_cs`, `cloud_march_cs`, `local_light_ps`,
  `ssilvb_*`, `rt_*`, `water_skypano_cs`, `water_*` reflection code; common `atmo_sky.hlsli`, `cloud_common.hlsli`,
  `sun_brdf.hlsli`, `sun_shadow_soft.hlsli`, `water_reflect.hlsli`.
- Tests and verdicts: `tests/human/a1_light_air_card.md`, `tests/human/step2_checkpoint_card.md`, `bench_report.md`,
  the offline reference renderer (`tools/ref_*.py`) and the cloud / UI previews in `tests/`.

For each piece give: what it does, which light term or consumer it owns (ADR-0044's five terms: sun, sky light, bounce,
lamps, air; plus water and exposure), what it reads from the shared state and what it ignores, its status (DONE /
PROVISIONAL / NEEDS TEST / WIP / PARKED / ARCHIVED with the human's verdict quoted), its cost if measured, and its known
problems. Then draw the **current data-flow graph** (state -> producers -> consumers) and mark every **broken or missing
link** — places where one system does not know what another decided (e.g. clouds -> sun / sky light / fog, weather ->
water roughness and wetness, model sky -> water reflections, sun colour -> lamps' exposure balance at dusk).

## Part 3 — What the best modern solution is (outside research)

Search the web and primary sources (papers, GDC / SIGGRAPH talks, engine docs, open source code with licences). Cover at least:

- Sky and atmosphere: Hillaire 2020 (UE SkyAtmosphere: transmittance, multi-scattering, sky-view and aerial-perspective
  LUTs), Bruneton 2008 / 2017, Frostbite PBR sky (Hillaire 2016), moon and night sky, twilight.
- Clouds: Schneider / Guerrilla Nubis (2015, 2017, Nubis cubed 2022-2023), RDR2 (Bauer, SIGGRAPH 2019), Hillaire's
  cloud and energy-conserving integration, cloud shadows and cloud -> sky light / fog coupling, temporal reprojection
  without smear.
- Volumetric fog / air: froxel fog (Wronski 2014, Frostbite 2015, UE5 volumetric fog), height fog, aerial perspective,
  god rays as a by-product, local lights in fog.
- Weather as a system: how Decima (Horizon), RAGE (RDR2), Ghost of Tsushima, Forza Horizon, MSFS, The Witcher 3 / REDengine,
  Far Cry, Death Stranding (also Decima, also Kojima) drive one weather state into sky, clouds, fog, wetness, puddles,
  wind, water and lighting, including weather transitions and storm lightning.
- Wet world: Lagarde's wet surfaces / rain, puddles, ripples, darkening and roughness, and how water bodies change with
  weather (wind waves, rain rings, reflection of the overcast sky).
- Light coupling: sun / sky energy balance, sky light from the live sky (SH or a cubemap refreshed from the model),
  cloud-occluded sun, physical units and exposure (EV100, auto exposure from scene luminance, day / night range), and how
  ray-traced or screen-space GI picks up all of the above.
- Ray tracing per light term (ADR-0042 interop, ADR-0044 rule: ray tracing is never a mode, it is judged per term
  against the current owner — sky light first, then bounce, then lamp shadows, sun shadows last). Research how rays should
  read the world state: sky light rays that hit the live model sky and clouds instead of Fox's sky map; sun shadow rays
  that pass through cloud and fog density (soft, weather-aware shadows); reflection rays for water and wet ground that see
  the same sky and clouds as the screen (the water reflection chain keeps a DXR link reserved, ADR-0037 am. 24); bounce
  that follows the weather. Cover ReSTIR (DI / GI), NVIDIA SHaRC and the neural radiance cache (we already have a
  SHaRC-like light memory in `rt_vis_cs`), DLSS Ray Reconstruction vs our spatial / world-space denoise (no temporal
  smear), and the non-DXR fallback for each term. Give the cost per term on the RTX 4060 Laptop (today's ray pass is
  14-17 ms at 8 rays) and respect the human's verdict that ray-traced sun shadows and the voxel ambient tracing made the
  image worse (2026-10-13): say what would have to be different before trying either again.
- Mods and ports that did similar things in DX11 hooks (ENB / ReShade-era sky replacements, Community Shaders for Skyrim,
  the P.T. PC port in `reference/`), to learn what is realistic in a hook.

For each technique: what it gives, cost on a 4060 Laptop at 1080p, what Fox inputs it needs (from Part 1), whether we
already have a piece of it (from Part 2), licence, and risk inside a D3D11 hook.

## Part 4 — Design and recommendation

Propose **one systemic architecture**:

1. The **world state** struct: every field, its unit, who writes it (Fox reads, our model, the human's menu), how it
   blends during weather transitions, and update rate.
2. The **producers** derived from it in order (atmosphere LUTs -> sun / moon colour -> clouds -> cloud shadow map -> sky
   radiance (SH / cube) -> fog / aerial perspective -> exposure), and the **consumers** (sun pass, sky light, bounce / rays,
   lamps, sky dome, fog in the combine, water surfaces and reflections, wet materials, hair, film look).
3. For every existing piece from Part 2: **keep, absorb, replace or archive** (archive = off by default, developer tools
   only, never deleted, as ADR-0044 point 3 does it), with the reason.
4. A **ray tracing table**, one row per term (sky light, bounce, lamp shadows, sun shadows, reflections, water
   reflections): the current owner, the ray-traced candidate and what it reads from the world state, the fallback
   without DXR, the cost, the A/B test that decides it, and your recommendation (adopt, test next, wait, or leave
   archived).
5. How it stays measurable: what the offline reference (`tools/ref_run.py`) and snapshots must score, and per-weather /
   per-time test scenes (clear noon, golden hour, overcast, rain, fog, sandstorm, night with lamps, Mother Base ocean,
   Afghanistan and Africa rivers).
6. A **staged roadmap** that respects the current focus order: plan A (ADR-0044 A2 anchor -> A3 wiring -> A4 frozen
   "Lighting v1" preset) comes first, then plan C (atmosphere drives everything). Show which of your stages fit inside A3,
   which belong to C, and which wait until later. One new visual layer at a time, default off or behind a preset, each
   with a GAME-look fallback and an A/B test. Visual quality first, performance work last.
7. The top risks and open questions only the human can answer (art direction vs realism, cost budget, which regions /
   weathers matter most) — phrase them as a few multiple-choice questions.

## Output

- Write the report to `analysis/world_state_research.md` (sections = Parts 1-4, tables over prose, every claim tagged
  VERIFIED / LIKELY / HYPOTHESIS / UNKNOWN with its source: file, capture, or URL).
- Put the proposed ADR text (as an amendment to ADR-0044 / ADR-0030, or a new ADR if the numbering allows — check the
  highest number in `DECISIONS.md` first, numbers collide between sessions) at the end of the report. **Do not edit
  `DECISIONS.md`, `STATE.md` or `FINDINGS.md`**; the human decides.
- In chat, give a short summary: the 5 biggest broken links today, the recommended architecture in one paragraph, and
  the first three stages, then ask the human's questions.
