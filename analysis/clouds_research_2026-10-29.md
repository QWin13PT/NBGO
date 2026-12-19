# NBGO volumetric clouds: research and ranked improvements (2026-10-29)

Human: "make the NBGO volumetric clouds look better, without touching anything that already works. Research on web papers
and open source on volumetric clouds, and what works best for this game. Give me suggestions based on visual impact."
Nothing built. Every item below would be its own switch, off by default, A/B'd one at a time
([[feedback-one-layer-at-a-time]]), offline first (`tests/cloud_preview.cpp`), in the shared cloud shaders gated so the
non-companion path compiles to the same code (the add-on embeds them through `tools/gen_addon_cloud_shaders.py`).

## Our clouds today (VERIFIED in code, 2026-10-29)

- Marched inside NBGO Lighting at its sky draw (`third_party/phantom_fx_addon/src/nbgo_clouds.cpp`): half-size image, one
  pixel of each 2x2 marched per frame (1/16 of the screen's pixels fresh each frame), lit by the add-on's transmittance,
  sky-view and sky-parameter tables (ADR-0070 am. 3-4).
- Lighting (`cloud_march_cs.hlsl` CloudMarch, `cloud_common.hlsli`): dual Henyey-Greenstein phase (forward g 0.8, back
  -0.3, back weight 0.25: `mgsvcs_clouds.h:575`), evaluated once per ray; 3 multiple-scattering octaves (Wrenninge 2013,
  factor 0.5); a two-stream floor for decks; powder `1 - exp(-sigma x 400)` (local density only); ambient = sky above x
  `lerp(0.12, 1, hf^2)` (height in the layer only) + ground bounce x (1 - hf).
- Sun-ray (light) march: 6 steps doubling from 30 m, ~1.9 km in all; detail noise on the first 3.
- History (pass 2): reprojected at the cloud base's (or top's) distance, not each pixel's own; no wind compensation; no
  neighbourhood clamp; white-noise start offset.
- Shape: Perlin-Worley 128^3 + Worley 32^3 detail, weather map, formation v2, scale v3 (cumulus as per-cell distance
  fields); no curl-noise distortion.
- Open from ADR-0070 am. 3/4: the game's stars are not dimmed by our clouds (S1); night level; region ground albedo.

## What the sources say (VERIFIED from the source texts unless marked)

- **Nubis, Evolved (Schneider, SIGGRAPH 2022, slide text):**
  - "Light Energy = Direct Scattering + Ambient Scattering";
    "Direct Scattering = (Transmittance x Primary Scattering Phase) + (Multiple Scattering x Secondary Scattering Phase)".
  - Multiple scattering is weighted by how deep the sample is inside the cloud (the "dimensional profile", a 0-1 depth
    measure): `ms_volume = Remap(dimensional_profile x step_size, 0.1, 1.0, 0, 1) x pow(coverage x type, 0.25)
    x pow(attenuated_light, depthPower) x pow(height_fraction, heightPower)`. That gives dark edges and a glowing inside.
  - Ambient: `pow(1 - dimensional_profile, 0.5)` (vertical-profile skies); for the envelope model
    `pow(1 - saturate(coarse_density), 0.25) x height_fraction` (darker bottoms and insides).
  - Long distance: `direct = transmittance x SampleLongDistanceShadowMap(position)`: a shadow map carries the cloud shadow
    beyond the short light march.
  - Reprojection through each pixel's own cloud distance (a stored buffer) plus the clouds' own motion (`+ scroll x dt`).
  - Step size grows with distance: `3 m + 60 m x distance / 16 384 m`.
- **Nubis Cubed (Schneider, SIGGRAPH 2023, slide text):** adds a third term, "Secondary Scattering"; ambient
  `pow(1 - dimensional_profile, 0.5) x exp(-summed_ambient_density)`; multiple scattering scaled by
  `exp(-sunDensity x Remap(sun_dot, 0, 0.9, 0.25, ...))`; lightning glow at near-zero cost:
  `pow(1 - d / radius, 12) x (1 - saturate(density x 5))`; amortised light voxels (0.1-0.2 ms every 8 frames, -40 % time).
- **Jendersie and d'Eon 2023 (NVIDIA, SIGGRAPH talk), approximate Mie phase:** `(1 - wD) x HG(gHG) + wD x Draine(gD,
  alpha)`, fitted to water droplets 5-50 um; `gHG = exp(-0.0990567 / (d - 1.67154))`,
  `gD = exp(-2.20679 / (d + 3.91029) - 0.428934)`, `alpha = exp(3.62489 - 8.29288 / (d + 5.52825))`,
  `wD = exp(-0.599085 / (d - 0.641583) - 0.665888)`. At d = 20 um: gHG 0.995, gD 0.594, alpha 27.1, wD 0.498. Reference
  HLSL `draine.hlsl` is MIT (NVIDIA). Matches the forward half of Mie closely (95 % of the scattered light); CORRECTED 2026-10-30: the paper says the fit does NOT produce the weak back peaks (fogbow, glory). HYPOTHESIS: gHG
  0.995 is a needle narrower than the sun disc (0.53 deg); at our resolution it needs widening, checked offline.
- **Horizon Zero Dawn (Schneider and Vos 2015):** curl-noise distortion of the detail noise for wispy bases; a long cone
  sample for distant self-shadow; ~2 ms on PS4.
- **Frostbite (Hillaire 2016):** energy-conserving step integration and octave multiple scattering (we have both);
  temporal reprojection with history clamping.
- **RDR2 (Bauer, SIGGRAPH 2019):** one integrated sky / cloud / fog pipeline with cloud shadows into the volumetrics,
  storms with lightning (slides not read here; summary sources only).
- **Open source (MIT):** NVIDIA `draine.hlsl`; `evroon/bevy-volumetric-clouds` (HZD method); `Bonkahe/SunshineClouds2`
  (Godot 4); `sebh/TileableVolumeNoise` and `sebh/UnrealEngineSkyAtmosphere`. CIS 565 "Frostnova" re-implements Nubis
  Cubed (licence not checked).

## Ranked by visual impact (our judgement; nothing measured yet)

| # | Change | What you'd see | Cost | Notes |
|---|--------|----------------|------|-------|
| 1 | **BUILT 2026-10-30, ON by default after the human's A/B (ADR-0070 am. 14, `[clouds] shape_light`).** Shape lighting from depth inside the cloud (Nubis 2022/23 ambient + multiple-scattering weights; v3 cells give the depth for cumulus, coarse density for the rest) | Sculpted cumulus: dark rims, bright cores, darker undersides and insides instead of evenly lit "white blobs" | ~0 (values already computed) | Replaces nothing: weights on today's terms |
| 2 | **BUILT 2026-10-30 (ADR-0070 am. 15, `[clouds] mie_phase`, off, deployed, untested in game; cap 0.95, 20 um).** Approximate Mie phase (HG + Draine, d ~ 15-20 um, larger in rain) | Silver lining toward the sun, a bright halo where thin cloud crosses the sun (no glory: corrected 2026-10-30) | ~0 (once per ray) | Widen the needle; offline sweep first |
| 3 | Dusk glow check (clouds lit after the ground's sunset, the earth's shadow rising) | Pink and orange tops after sunset | check first | The add-on's sun may already go below the horizon; autotest frames 17:45-18:30 decide |
| 4 | Night: game stars hidden behind our clouds; moonlit clouds' level | No stars through overcast; readable night clouds | small | ADR-0070 S1 |
| 5 | Long-distance sun shadow (one far sun-ray sample, or the C2 shadow map) | Towers shading their neighbours at low sun; deeper, moodier storm bases | one fetch per sample | Light march ends at ~1.9 km today |
| 6 | Steadier history: own distance + wind in the reprojection, reset on cuts, neighbourhood clamp | Less smear when riding or flying, no ghost after cutscene cuts | small | Own distance and cut reset passed offline 10-24 (-30 %, -47 %); blue noise did not (skip) |
| 7 | Curl-noise wisps at the base | Torn, wind-blown bases up close | small | HZD 2015 |
| 8 | More fresh pixels per frame (1/2 of the half-size image instead of 1/4) | Crisper edges, less shimmer | GPU time, unmeasured | Measure first |
| 9 | Rain curtains under storm cells | Grey shafts of rain hanging from the deck | medium | Rain only |
| 10 | Lightning glow inside storm clouds (Nubis Cubed formula) | Flashes inside the deck | ~0 | Only if MGSV's storms have lightning: not checked |

## Sources

- Nubis, Evolved: https://www.guerrilla-games.com/read/nubis-evolved (PDF linked there)
- Nubis Cubed: https://www.guerrilla-games.com/read/nubis-cubed ;
  https://advances.realtimerendering.com/s2023/Nubis%20Cubed%20(Advances%202023).pdf
- HZD 2015: https://www.guerrilla-games.com/read/the-real-time-volumetric-cloudscapes-of-horizon-zero-dawn
- Approximate Mie: https://research.nvidia.com/labs/rtr/approximate-mie (paper, supplement, draine.hlsl)
- Frostbite 2016: https://media.contentapi.ea.com/content/dam/eacom/frostbite/files/s2016-pbs-frostbite-sky-clouds-new.pdf
- RDR2 2019: https://advances.realtimerendering.com/s2019/index.htm
- bevy-volumetric-clouds: https://github.com/evroon/bevy-volumetric-clouds ; SunshineClouds2:
  https://github.com/Bonkahe/SunshineClouds2 ; Frostnova: https://github.com/YueZhang1027/CIS5650-Final-Project-Frostnova
