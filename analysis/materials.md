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

## Hair (`fox3ddf_hair_ps`, 2026-10-14)
Sources: `materials-frame2406` (Snake indoors) EIDs 1962/1973/1984 and `materials-frame3483` (desert) EIDs 5372/5383/5394
(`analysis/frames/rdc_hair_ps_materials-frame*.txt`). VS `428cf96d78d52022` `fox3ddf_hair_vs`, PS `d5e8cbe4ed6207cf` `fox3ddf_hair_ps`,
three draws per Snake (585 / 1605 / 1248 indices), no blending, depth write on. Bytecode via `tools/rdc_dump_shader_bytes.py` +
`tools/dxbc_disasm.py` (the asm tool crashes on this shader's source comments). Constants via a one-off RenderDoc read (values below).

### What the hair shader computes  VERIFIED (DXBC), roles LIKELY where marked
Inputs (all view space, from the VS): `N` (TEXCOORD7), tangent `T` (TEXCOORD5), binormal `B = cross(N, T) * T.w` (TEXCOORD6),
`V` = surface-to-eye (TEXCOORD4), UV, object fade (COLOR.w). Textures: t0 diffuse (rgb + alpha), t1 `g_tex_srm_hair`
(x = specular mask, y = roughness, z = cube-map intensity), t2 `g_tex_translucent`, t3 `g_tex_shift`, t10 material table, t15 `g_tex_mesh`.

1. **Strand highlight, one lobe, for one light only.** `L = -normalize(m_dominantLightDir.xyz)` (cPSSystem b0 row 3). Exponent
   `n = cb4[2].x * 2^(7 - 6 * aniso)` with `aniso` = table row 1 `.w` (0.90 for idx 129) and `cb4[2].x = 30` → **n ≈ 91**.
   Shift: `s = 2 * t3.x - 1`, frame axis `X' = normalize(T + s * cb4[2].y * B)` (`cb4[2].y = 1`, tiling `cb4[5].xy = 1,1`). L and V are
   expressed in the (X', B, N) frame, `H = L' + V'`, and the highlight is `sqrt(1 - (H.y / |H|)^2)^n` = Kajiya-Kay `sin(B, H)^n`
   with the strand along **B** (texture V axis, matches CGWorld's "vertical axis"). It is multiplied by `saturate(10 |H|)^4`
   (off when looking straight into the light), the srm specular mask and `m_dominantLightDir.w` (1 in both captures).
   The shift is not the textbook form (Scheuermann moves the strand toward N; here it skews the other axis along the strand): LIKELY effect =
   per-strand variation in where the band sits.
2. **Where it goes:** that scalar is written to **RT2.y** (the "specularMap" channel). RT2 = (roughness = srm.y, KK term, material index
   0.50588 = idx 129, translucent = t2). RT1 = (normal xy, normal z, srm.z). So the lighting passes never see the strand direction;
   they multiply their own lobe by this pre-computed number.
3. **Albedo sheen:** `albedo = lerp(diffuse, cb4[4].rgb, KK * cb4[4].w * saturate(1 - N.V)^cb4[3].x)` with `cb4[4] = (1, 1, 1, 0.2)`,
   `cb4[3].x = 5`: up to 20 % white at grazing angles, baked into the albedo (so ambient and lamps light it too).
4. **Cut-out:** `discard if alpha < t15.w * m_param.w or fade < t15.x`. `m_param.w = 1`, t15.w = 64/255 → **hair edges are a hard
   cut at alpha 0.25**; only the object fade is dithered (Bayer rank in t15.x). Same 8x8 texture (res 121) as the other G-buffer shaders.

### What the sun pass does with it  VERIFIED (our `sun_light_ps.hlsl` = Fox's formula; LUT read from `materials-frame2406_sun` tex 139)
`specular = sun * Ks * lobe(HN, roughness, aniso) * Fresnel`, `Ks = RT2.y * specColor`. At aniso 0.9 Fox's LUT lobe is a **broad, flat
wash** (roughness 0.5: peak 2.7 and still 1.7 at N.H 0.9, against 11.4 / 0.001 at aniso 0), so the visible highlight shape is the
pre-computed Kajiya-Kay band. Sun shadow applies normally (in the sun pass). Diffuse translucency is Fox's wrap term
`max(t * m.w, N.L + t (1 - N.L^2))`: no view dependence, so **no backlit glow** when the sun is behind the hair.

### The dominant light
Desert (3483): `m_dominantLightDir` = exactly minus the sun pass's `g_light[0]` (0.6432, 0.7488, -0.1601) → **the sun**. VERIFIED.
Indoors (2406): (-0.724, 0.079, 0.686) ≠ the sun vector (-0.899, 0.437, -0.040) → some other light, HYPOTHESIS (a key lamp or a fixed
direction). Lamps and the sky reflection reuse RT2.y, so their hair highlight has the sun's band position, not their own.

### Consequences for the hair options (see the 2026-10-14 conversation)
- **Soft edges:** confirmed feasible: a hair-only t15 whose `.w` varies per pixel (and per frame under DLAA) turns the 0.25 hard cut
  into stochastic transparency. Keep the mean threshold 0.25 so card coverage stays as authored. Side effects to check: depth and
  normals become dithered at hair edges (GTAO, velocity, our ray-traced triangles do not care, they ignore cut-outs).
- **Better highlights:** Fox already has strand direction + shift map, so a copy of this one PS (hash `d5e8cbe4ed6207cf`) can add a
  second, shifted lobe and better widths without touching any lighting file. Limit: RT2.y is one 8-bit number, so a **coloured**
  secondary highlight cannot travel through it; the albedo-sheen path (point 3) is the only colour carrier, and it is lit like diffuse.
- **Backlight glow:** missing in Fox. Two homes: the hair PS (raise RT2.w translucency when V faces L, then Fox's wrap term lights it,
  shadowed) or the sun pass (lighting session's file).

### Hair material table entry and our shader copy (2026-10-14, ADR-0049)
Material table (exported t10 of `materials-frame2406_sun`, VERIFIED): idx 129 row 0 = specColor (1, 1, 1), **translucency scale
.w = 0**; row 1 = F0 0.161, .y 0.498, aniso .w 0.898. So in the sun / lamp passes hair translucency only works through the wrap
term `N.L + t (1 - N.L^2)`: it lights the band near the shadow line, which under a backlight is the silhouette.
Our copy (`src/shaders/replacements/d5e8cbe4ed6207cf-ps_replace.hlsl`) is bit-identical to Fox on RT0-RT2 in replay (EID 1984).
Light lab on Snake's real hair (offline light direction, RT2 only): side light, highlight mean 0.019 -> 0.028 with a faint second
band; backlight, translucency 0.115 -> 0.369. The 2406 frame itself cannot show the lit result (indoors, front light, sun pass
mostly shadowed: our look changes the final image by at most 5/255).

### Hair asset budget (VERIFIED, `materials-frame2406` EIDs 1962/1973/1984, RenderDoc texture list)
Snake's hair + beard = 3 draws, 585 + 1605 + 1248 indices = **1,146 triangles**. (Not the only mesh: `bike_turn` EIDs
3042/3053/3064, 2026-10-14, draws 621 + 1677 + 2016 = 1,438 triangles with the same, bit-identical texture; all via DrawIndexed.
analysis/hair_strands_plan.md.) All three share one texture set: diffuse + alpha
512x1024 BC3, srm 512x1024 BC1, translucency 128x256 BC1, shift 256x512 BC1. In the close-up the hair covers a few hundred
pixels across at 1080p, so the texture is already near 1:1; there is no finer strand detail to bring out by shading. The hair
lab (ADR-0049 amendment) shows shading changes stay subtle on this content.

## Fox vs modern PBR: gap analysis (2026-10-22)
Fox is an early PBR engine (normalized specular, Fresnel, per-pixel roughness, deferred). Sources: our copies of Fox's passes
(`sun_light_ps.hlsl`, `local_light_ps.hlsl`, emulator-verified = Fox's formulas), the sections above, `reference/prior_art/cgworld_2015.md`.

| Part | Fox | Modern (UE5 / Frostbite / Decima style) | Where it shows |
|---|---|---|---|
| Inputs | albedo + roughness + spec map + 1 material byte -> 256-entry table (spec colour, F0, translucency, aniso) | per pixel base colour, metalness, roughness (+ AO, cavity) | metals are table entries (164 gold arm), not per pixel; cannot change without assets |
| Specular lobe | normalized Blinn LUT, no visibility term | GGX + height-correlated Smith | small: tail on wet rock, skin, leather, metal. **Ours on by default** (`[sun_brdf] ggx = 1`, skin dual lobe 1) |
| Fresnel | Schlick-like LUT, scalar F0, x spec colour | Schlick, RGB F0 (metals go white at grazing) | tiny |
| Diffuse | Lambert + wrap translucency; not reduced by the specular | Lambert or Burley, x (1 - F) | tiny (Burley knob exists, 0) |
| Reflections (indirect specular) | sky map only (2 blur levels), weight `specMap * F(N.V) * (1 - r) / 2`, then x `max(sunShadow, cPSLight[2].x)`; SSR on top | prefiltered probes + **environment BRDF** (split sum) + specular occlusion + SSR / RT | **largest gap**, see below |
| Special | skin SSS (`SubSurfaceScattering_ps`, never seen bound in our captures), hair Kajiya-Kay, wet mask (darker albedo, more spec) | multi-lobe skin, cloth sheen, clearcoat, porosity wetness, puddles | characters (1-3 % of a frame); rain |

### Reflection strength: Fox's weight vs a split-sum environment BRDF  VERIFIED (arithmetic, `python tools/env_brdf_vs_fox.py`)
Same reflected light, F0 0.04, alpha from Fox's roughness through the lobe match in `sun_brdf.hlsli`:

| Surface (r, spec map) | N.V 1.0 | N.V 0.5 | N.V 0.2 (grazing) |
|---|---|---|---|
| terrain (0.96, 0.9) | 0.03 x | 0.04 x | 0.13 x |
| rock (0.82, 0.9) | 0.11 x | 0.14 x | 0.41 x |
| skin (0.66, 0.66) | 0.12 x | 0.15 x | 0.34 x |
| rifle (0.55, 0.9) | 0.21 x | 0.22 x | 0.44 x |

Fox keeps 3-44 % of a modern reflection, least on the rough surfaces that fill a field frame, and it scales the rest down
again in shade (sun shadow) where the sky is still visible. Our RT R1 reflections (`rt_refl_cs`) reuse Fox's weight, so they
inherit it. Unchecked: the absolute scale of Fox's sky map (`x 4`, `cPSLight[3]`) against a physical sky, so the on-screen
size is a HYPOTHESIS (estimate: shaded rough ground +5-15 %, sky-tinted, more toward the horizon; measure with `tools/ref_run.py`
before promising it).

### Options, by visual gain per effort (impact HYPOTHESIS until A/B)
1. A/B the lobe layer already on (developer tools "Sun materials (BRDF)", Snake's face + wet rock in sun): never judged on its own.
2. Reflection weights: environment BRDF + diffuse x (1 - F) + specular occlusion from our ray visibility instead of the sun
   shadow, in the sun pass ES, the distant copy and `rt_refl_cs` together (one formula, `common/` include). Needs ADR-0056's
   visibility; after it. **Proposed as ADR-0057** (2026-10-22): layers E0 (offline go / no-go) .. E3.
3. Wet surfaces (rain): porosity darkening + roughness drop on Fox's wet mask, puddles; ties to the world state (rain).
4. Our own per-index parameter table (sheen for cloth 109 / 140, aniso 155, skin lobes) read by every pass: characters only.
5. Not worth it: a metallic workflow (G-buffer has no metalness), Burley diffuse, multi-scatter energy compensation (rough metals are rare).
