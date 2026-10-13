# Materials recon (BRDF upgrade groundwork), 2026-10-09

Source: exported sun draw EID 19287 of `water_River_africa.rdc` (`captures/emu/water_River_africa_sun`, 2560x1440,
river/forest scene, no characters). Reproduce: `python tools/material_census.py`.

## G-buffer "specular" target (sun PS t1 = 2183, what the combine names `inMaterialIDBuffer`)  VERIFIED
BGRA8, read as `(roughness, specularMap, materialIndex, translucent)` (`sun_light_ps.hlsl`). One target carries both the
BRDF inputs and the material ID, so a lobe swap in the sun/local-light pass already has everything it needs.

## Material table (t10 = 5100, 256x2 BGRA8, indexed by materialIndex)  VERIFIED (data), roles LIKELY
- row 0: `specColor.rgb`, `.w` = translucency scale; row 1: `.x` = F0, `.w` = anisotropic roughness (only 1 entry in this frame).
- 24 indices used in this frame. 93 % of pixels are three: 21 (terrain, rough 0.96, F0 0.03), 19 (rough 0.75), 43 (foliage:
  translucency 0.7, specularMap low 0.15, translucent mean 0.07). F0 is 0.03-0.04 for every dielectric.
- Metals exist: idx 164 = gold/brass specRGB (204,135,40), F0 0.89, 0.1 % of pixels; idx 104 F0 0.73. Coloured specular exists
  on a few cloth/skin-like entries (149, 130: (255,229,216)); idx 129 is the only one with aniso 0.9 and low specMap (hair/fur?).
- Skin, cloth, weapons: see "Character indices" below (second and third captures).
- Roughness is high everywhere in a field scene: 66 % of pixels above 0.75. A lobe change shows on wet rock, metal, skin, leather,
  not on dry terrain.

## Specular LUT (g_lut2, t8 = 139, 64x16x16 = HN x roughness x aniso)  VERIFIED
`specPower = (lut.x² / lut.y²) · Fs`, then `Ks · specPower · saturate(4·N·L)`; no extra N·L, no separate visibility term.
The LUT lobe is **normalized, Blinn-like, ~0.75-0.8x the analytic (n+2)/2π peak**, with a slightly steeper (Gaussian-ish) falloff
than cos^n at mid roughness. Equivalent Blinn exponent: roughness 1.0 → n≈2, 0.9 → 4, 0.8 → 9, 0.7 → 20, 0.6 → 43, 0.5 → 95,
0.4 → 400, ≤0.3 → > 1000 (peak value 50..540). Fresnel: `g_lut1(LH, F0)` (Schlick-like table), applied to the sun only.

## Consequences for a BRDF upgrade
1. Inputs for GGX / dual lobe all exist in the pass: roughness (t1.x), F0 + specColor (table), N, V, L. Map `alpha = f(roughness)`
   by matching the LUT's peak (energy) per roughness so the unmodified look is the baseline, then widen the tail.
2. A GGX tail is much longer than this lobe at roughness 0.5-0.8 (wet rock, skin); that is where the visible gain is.
3. Dry terrain/foliage (>90 % of a field frame): near-invisible change. Do not promise a global look change.
4. Diffuse is plain Lambert (+ a translucency term, `LNtrans`); a Burley/wrap-style change is a separate, smaller question.
5. Open: skin/leather index values, the local-light and ambient-specular BRDF (not read), whether combine adds a Fresnel on the
   ambient/IBL specular. Need a capture with a character in sun, and a lamp pass read.

## Character indices (captures `materials-frame2406` = Snake indoors, `materials-frame3483` = soldier in a desert field)
Sun draws EID 9790 / 16989, exported to `captures/emu/materials-frame*_sun`. The material table (t10) is **byte-identical in all three
captures**, so indices are stable across scenes. False-colour maps: `analysis/frames/materials_idx_frame2406.png`, `..._frame3483.png`.
Surface names come from overlaying the index map on the frame (LIKELY, not confirmed by the human):

| idx | surface | rough | specMap | F0 | other |
|---|---|---|---|---|---|
| 110 | **skin** (face, hands, both frames) | 0.66 | 0.66 | 0.035 | translucent 0.16 |
| 129 | **hair / beard** | 0.77 | 0.00 (spec map ~off) | 0.16 | **aniso 0.90**, translucent 0.11 |
| 109 | **cloth and leather jacket** (Snake's quilted leather jacket in 3483, jacket in 2406) | 0.68 | 0.83 | 0.063 | none |
| 100 | generic hard surface (walls, floor, straps); also big in interiors | 0.63 | 0.90 | 0.04 | |
| 140 | headband cloth | 0.68 | 0.74 | 0.012 | |
| 107, 135, 114, 134, 118 | **rifle parts** (receiver, grip, barrel; 134 = pinkish metal) | 0.51-0.64 | 0.9 | 0.04-0.18 | |
| 164 | **gold prosthetic arm** (specRGB 204,135,40, **F0 0.89**; seen on the arm in the frame 3483 render) | 0.65 | 0.65 | 0.89 | the only coloured-metal entry in these frames |
| 155 | probably brushed metal (ceiling pipes) | 0.70 | 0.94 | 0.016 | **aniso 0.85** |
| 19, 20, 21, 25, 42 | ground / rock | 0.82-1.0 | 0.9-1 | 0.03-0.04 | |
| 43 | grass / foliage | 0.82 | 0.08 | 0.035 | translucency scale 0.7 |
| 0 | no geometry (sky) | | | | |

### What this says about the BRDF upgrade
- **Fox differentiates materials almost only through per-pixel roughness and the spec map.** The table is nearly flat: skin F0 0.035
  vs cloth 0.063; same roughness band (0.63-0.68) for skin, cloth, hard surfaces. That is exactly the "more variability" the suggestion wants.
  Skin and leather will not look different from cloth in the sun pass until we add per-index lobe parameters (a second, tighter lobe for skin oil /
  leather sheen, hair uses the aniso slot that already exists).
- Characters are 1-3 % of a frame in the sun pass, so any gain concentrates on faces, hands, weapons, wet surfaces. Cheap to afford.
- Metal is rare and fixed in the table (164 etc.); real metallic response (coloured F0 from albedo) is not available in this G-buffer.

## Prototype: sun-pass BRDF (2026-10-09)
Files: `src/shaders/common/sun_brdf.hlsli` (new), hooks in `src/shaders/custom/sun_light_ps.hlsl` (b12 `g_sunP2`), emulator
`tests/emu/sun_emu.cpp` (`EMU_BRDF`, `EMU_SKIN`, `EMU_BURLEY`, `EMU_GRAZE`), `tests/emu/sun_spec_png.py` (per-material Fox vs ours),
plugin settings `[sun_brdf]` (menu "Sun materials (BRDF)").
- **Derivation (VERIFIED against the LUT):** Fox's lobe has Blinn exponent `n(r) = 2 exp(7.6 (1 - r))` and equals `pi * D_ggx * Vis * N.L`
  at normal incidence for `alpha^2 = 2/(n+2)` (ratio 1.00 for r 0.5..1). So GGX with that alpha keeps Fox's core width and energy.
- **Emulator, mode 0 vs Fox:** unchanged (mean abs error 2e-5). GGX with `grazing = 0`: mean specular per material within +-3 % of Fox for
  cloth/ground/foliage in the outdoor frame (ground at r 0.97 +11 %), skin peak x2 (dual lobe), hair untouched.
- **Grazing (Smith visibility)** is the only big deviation: Fox has no view dependence, GGX brightens grazing views; at 0.5 rough ground reads
  up to 1.5x. Default 0 (Fox-like); the knob exists so the human can judge.
- **Burley diffuse** is Disney's retro-reflection ratio against Lambert, default 0. Not Callisto's formula (unknown); a wrap or sheen term for
  cloth/leather is not done.
- **Lamps (ported 2026-10-09):** Fox's local-light PS uses the same G-buffer, material table, LUTs and formula. Our unshadowed point-light copy
  (`local_light_ps.hlsl`, b12 `g_llP2`, same `[sun_brdf]` settings) now uses the same BRDF. Emulator (`light_lantern_table_night_light`):
  BRDF off = Fox (25 of 6.2 M channels > 1 %, as before); on: mean specular per material 0.83-1.22x Fox, mostly within +-10 %.
  Only lights we draw get it: Fox's shadowed spot/point shaders (fd5e07cb, 226e94c1) are still Fox's lobe.
- Not done: the ambient/sky specular (still Fox's), a leather index (jacket shares 109 with cloth), in-game judgement.
