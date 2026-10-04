# Survey: big graphics mods in other games → what fits MGSV (2026-10-04)

Ideas only unless the licence row says code may be reused. Fit is judged against what we have **VERIFIED** in MGSV (FINDINGS.md), not against marketing.

## Sources and licences

| Mod | Game | How it works | Licence → what we may reuse |
|---|---|---|---|
| Community Shaders (CS) | Skyrim SE/AE/VR | Native SKSE plugin; replaces the game's shaders, ~40 feature modules, own ImGui menu | **GPL-3.0-or-later** with modding/linking exceptions → **ideas only** (copying code would make our plugin GPL) |
| NaturalVision Evolved / Enhanced (Razed) | GTA V Legacy / Enhanced | Mostly **data** (timecycle, weather, light colours, textures, models), plus custom shaders run through a bundled ReShade menu (puddle SSR, rain drops, stars, volumetric clouds); Enhanced builds on GTA V's own ray tracing | Closed source → ideas only |
| GTA IV FusionFix (ThirteenAG) | GTA IV | ASI fix pack: shadow filtering, cascade blending, DoF/bloom resolution fixes | Check repo licence before any reuse → ideas for now |
| ReShade shaders (iMMERSE MXAO, RTGI, RadiantGI) | any | Post-process on colour + depth only, no G-buffer | Mostly closed or mixed → ideas only |
| Bend Studio Screen Space Shadows (Days Gone) | engine sample | Compute ray march in depth toward the light | **Apache-2.0** (per Bend / M. Mittring) → **code reusable with attribution** after we read the actual LICENSE |
| SMAA (already used) | — | — | MIT, vendored (`reference/smaa/`) |

## What MGSV already has (so we do not rebuild it)

Fox is a PBR deferred engine (CGWorld 2015 notes). Already in the frame: SSAO (we replaced it with GTAO), bloom, 3D-LUT grading, FXAA (we replaced it with SMAA), motion blur, DoF, volumetric fog (VolFog atlas, verified in the combine), Bruneton-style precomputed sky (Sky_* shaders), 8192² shadow maps at Extra High, light probes, rain/wet combine permutations, NVG filter.

What we control today: the lighting combine (`b94d…`, sees **diffuse light, specular light, albedo, AO, depth, fog separately**), grade, SMAA, GTAO, bloom chain. The combine is the cheapest place to add lighting features because diffuse and specular are still separate there.

## Feature map

Fit: ✅ good (inputs verified, clear hook) · 🟡 needs recon first · ❌ blocked or not worth it.

| Feature (from) | What it does | MGSV fit | Where it would hook | Phase |
|---|---|---|---|---|
| **Screen-space / contact shadows** (CS, NVE, Bend) | Short shadow rays in depth toward the sun: grass, rocks, feet, wrinkles get crisp contact shadows shadow maps miss | ✅ depth (D32 reversed-Z) verified; sun direction probably `cPSSystem.m_dominantLightDir` (**HYPOTHESIS**). Must darken **sun** light only | Needs the sun-light pass (recon) to avoid darkening ambient; fallback: approximate in combine | **5 (first)** |
| **Subsurface scattering for skin** (CS SSS, RadiantGI) | Soft light bleeding through skin (faces, hands) instead of plastic look | ✅/🟡 combine has diffuse light separate from albedo; needs which material ID is skin (G-buffer 2183 `inMaterialIDBuffer`) | Blur diffuse light on skin pixels in the combine, before × albedo | 5 |
| **Specular occlusion** (CS) | Reflections fade in cavities by roughness, not by plain AO | ✅ combine today does `AO × specular` | Combine; needs roughness from G-buffer (recon) | 5 (small) |
| **SSGI / one-bounce indirect light** (CS SSGI, MXAO IL, RTGI) | Coloured light bouncing off nearby surfaces (red ground tints Snake) | 🟡 all inputs exist in combine; cost and noise are the risk | Combine (diffuse += bounce) | 5 (later) |
| **Better shadow filtering / cascade blending** (FusionFix) | Soft, contact-hardening shadow edges; no seams between cascades | 🟡 shadow shaders not found yet | Sun-light / shadow PS | 5 |
| **Grass lighting** (CS) | Translucency and soft specular on grass | 🟡 foliage shader unread (DLAA notes suspect dithered leaves) | Foliage PS | 5/8 |
| **Skylighting** (CS) | Sky light blocked under roofs/trees | 🟡 Fox ambient path unknown (light probes) | Ambient pass | 5 (later) |
| GGX / "True PBR" (CS TruePBR) | Physically based materials | ❌ low gain: Fox is already PBR; CS needs re-authored textures | — | — |
| Light limit / inverse-square lights (CS) | Skyrim-specific light caps | ❌ not a Fox problem | — | — |
| **Volumetric clouds, cloud shadows** (NVE, CS) | 3D clouds, moving cloud shadows on terrain | 🟡 big; sky is a separate pass after combine (verified) | Sky pass | 6 |
| **Sky / horizon fix, stars, moon** (CS HorizonFix, NVE) | Fix the white clipped sky; night sky detail | 🟡 sky PS not identified; precompute shaders known | Sky pass | 6 |
| Volumetric light / god rays (CS, NVE) | Light shafts | 🟡 Fox VolFog already exists; tuning may be enough | VolFog | 6 |
| **Wetness / puddle reflections, rain on lens** (CS, NVE) | Wet surfaces, puddle SSR, drops on camera | 🟡 Fox has rain permutations (`DR_TonemapRainFilter`) | Rain combine permutation, post | 7/8 |
| **Resolution-dependent bloom/DoF fix** (FusionFix) | Bloom/DoF strength that does not shrink at 1440p/4K | 🟡 our bloom chain is fixed at 480×270 at 2560×1440 — check if strength drops vs 1080p | Bloom chain | 8 |
| Custom LUTs / weather colour data (NVE's core) | New look per time/weather | 🟡 Fox grading is FILTERLUT **data** per location; our grade pass could load our own LUT | Grade pass | 8 |
| HDR display output (CS, NVE) | Real HDR on HDR monitors | ❌ needs swapchain/Present; Present hook crashes with IHHook (ADR-0007/0008) | — | 9+ |
| In-game settings menu (CS) | ImGui menu | ❌ for now, same Present problem (ADR-0020) | — | 9 |
| Upscaling DLSS/FSR (CS) | — | ❌ paused with DLAA (needs object motion) | — | parked |

## Takeaways

1. The most valuable, best-fitting ideas are **lighting-side and screen-space**: contact shadows, skin SSS, specular occlusion, then SSGI. All four can use the combine we already own, which is exactly where CS gets its leverage in Skyrim.
2. NVE's biggest wins are **data** (weather/timecycle, light colours) more than shaders. Our equivalent is custom LUTs in the grade pass, not engine work.
3. Code reuse: Bend's screen-space shadows (Apache-2.0) is a strong base for contact shadows. CS is GPL: read for ideas, write our own.
