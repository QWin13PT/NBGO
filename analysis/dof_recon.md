# Fox depth of field: frame recon (2026-10-15)

GAME_BUILD 1.0.15.4, 1920x1080, Extra High. Recon only, nothing built.

Tools: `tools/rdc_find_dof.py` (pass order, DOF draws, cbuffers, per-draw I/O, PNG/bin dumps) and
`tools/dxbc_source.py` (gets Fox's HLSL out of the SDBG debug chunk; Fox ships it with Shift-JIS comments).
Logs: `analysis/frames/rdc_dof_{sky_sun_clear_day,materials-frame2406,light_campfire_night}.txt`.
Shader source and images: `analysis/raw/dof_src/`, `analysis/raw/dof_*` (gitignored game data).

## 0. No photo-mode capture was needed

Fox runs its DOF chain in **every** captured frame, including ordinary gameplay, so the existing captures were
enough to find it. Three captures were read:

| Capture | Scene | Focus (cb) | Far blur | Far blend cap |
|---|---|---|---|---|
| `sky_sun_clear_day` | gameplay, day | 8.75 m | off (radius 0) | 0.18 |
| `light_campfire_night` | gameplay, night | 8.75 m | off (radius 0) | 0.18 |
| `materials-frame2406` | helicopter interior close-up | 0.90 m | on, max 9.3 px @1080p | 1.0 |

Photo mode overriding the lens is still unrecorded. The capture recipe in section 6 closes that gap.

## 1. The chain (VERIFIED: hashes, EIDs from `sky_sun_clear_day`; same hashes in all three)

| # | EID | PS hash | Fox source | In | Out | Size |
|---|---|---|---|---|---|---|
| 1 | 8051 | `a4cc73f29a69b274` | `DepthOfFieldBlurRatio` | depth 2237 (D32S8) | scene 2221 **alpha only** (writeMask 0x8) | 1920x1080 |
| - | +1 | | `CopyResource` 2221 -> 2224 | | | (verified on campfire, EID 14381) |
| 2 | 8070 | `bed4b174bcaf26a3` | `DepthOfFieldBlurRatio_Downsample` | scene 2224 | 2353 rgb = colour, a = near CoC | 960x540 |
| 3 | 8083 | `5153e7fdb7a8f13a` | `DOF_0_BlurRatio_Downsample` | 2353 | 2415 | 480x270 |
| 4 | 8095 | same | same | 2415 | 2441 | 240x135 |
| 5 | 8112, 8124 | `6e9478cc40a8a66b` | `DOF_0_BlurLensFarMultiPass` x2 (ping-pong) | 2415 + full-res scene alpha | 2432 -> 2415 | 480x270 |
| 6 | 8141, 8153 | `4f2ac8991644324c` | `DOF_0_BlurLensNearMultiPass` x2 (ping-pong) | 2441 | 2444 -> 2441 | 240x135 |
| 7 | 8166 | `6dcb18aac1280972` | `DOF_0_UpSample` | 2441 | 2432 | 480x270 |
| 8 | 8182 | `223322ed5a0638a2` | `DOF_0_ImageBlend` | sharp 2224, near 2432, far 2415 | scene 2221, a = 1 | 1920x1080 |

All targets are `B8G8R8A8` (8-bit LDR). Fullscreen triangles, no blending, no compute. Viewports for the low-res
passes are 1.1x the target (1056x594 on 960x540, Fox's "flexible viewport"; the shaders clamp UVs to
`localParam[2].zw` = 0.9995).

**Pass order (VERIFIED, all three captures):** combine + tonemap (`DR_VolFog_TppTonemap`, LDR from here) -> sky ->
full-res glass -> half-res transparents/particles (`Prim_Poly_*`, `NearFarUpScale2x2`) -> **bloom** (brightpass,
`SSLensFlare`, 4x Kawase at 480x270) -> **DOF** -> lens-flare sprites (`Draw2D_TppLensFlare`) -> motion blur
(tile / neighbour / McGuire) -> FILTERLUT pack -> grade (`Tonemap_ps`: adds bloom, applies the LUT) -> FXAA -> HUD.
So DOF runs after the transparents and after the bloom is **built**, but before the bloom is **added** and before
the LUT. No SSR-named pass appears in the post chain. If SSR exists, it runs before the combine: **HYPOTHESIS**.

## 2. What the shaders do (VERIFIED: Fox's own HLSL from the SDBG chunk)

**CoC ("blur ratio"), pass 1.** `z` = view distance from depth. `p = g_psObject.m_localParam[0]`:

```
r = (z - p.x) / z            // p.x = focus distance, metres
if (r < 0) r *= p.z          // near side scaled separately (0.036 gameplay, 0.31 helicopter)
coc = clamp(p.w * r, -1, 1)  // p.w = 1 in every capture
alpha = coc * 0.5 + 0.5      // stored in the scene's alpha, 8 bits
```

`p.y` (= 30) belongs to an older `#if 0` linear near/far-plane model that is compiled out. The live form is the
**thin-lens shape** `(z - S) / z`, normalised, with an extra near-side gain that a real lens does not have.

The scene alpha held the combine's HDR luminance (`sqrt(L/32)`). Pass 1 overwrites it with the CoC, and the blend
writes 1. That is why FINDINGS ("Post chain") saw no luminance left at the grade.

**Downsamples, passes 2-4.** The colour gets a 2x2 box per level. The alpha gets the near CoC only
(`2 * saturate(0.5 - a)`, far discarded), **max-dilated** over the footprint: Gather of 4 texels on the first level,
16 texels on the next two.

**Blur, passes 5-6.** The same `NBlur2D` runs twice per field: centre x 0.25 plus 6 taps on a hexagon x 0.125
(a 7-tap gather, bilinear). The radius per pass is `saturate((v - t) / (1 - t)) * x` low-res pixels, with
`localParam[1] = (x, t, 1/(1-t))`:
- far: `v` = the **full-res** CoC, point-sampled at the low-res texel centre. Taps are **not** weighted by their own
  CoC or depth.
- near: `v = saturate((nearCoC - 0.5) * 2)` (the PS4 path differs). Below a dilated near CoC of 0.5 the near
  field gets no blur radius at all, only the blend.

The cbuffer values match `t = 1/M` and `x = (M - 1)/2` exactly, where M is the maximum CoC in low-res pixels and
the /2 spreads it over the two passes:

| Field | Capture | x | t | M | M at 1080p |
|---|---|---|---|---|---|
| far (480x270) | helicopter | 0.662 | 0.430 | 2.32 | 9.3 px |
| far | gameplay (both) | 0 | 1 | 1 | 4 px, radius 0 = no blur |
| near (240x135) | all three | 1.375 | 0.267 | 3.75 | 30 px |

**LIKELY:** the CPU computes M and t per frame. Both fit exactly, but only in three frames.

**Upsample, pass 7.** 5-tap box: the near field goes 240 -> 480.

**Blend, pass 8.** `farBlend = saturate(toFar / t_far) * farScale` and `nearBlend = saturate(nearA / t_near) * nearScale`,
then `out = lerp(lerp(sharp, far, farBlend), near, nearBlend)`. Here `nearA` is the near image's **blurred,
dilated** alpha, and `localParam[0] = (t_far, t_near, farScale, nearScale)`: gameplay (1, 0.267, **0.18**, 1),
helicopter (0.43, 0.267, 1, 1).

**So the AGENTS.md:510 "sprite scattering at several resolutions" is wrong for this build.** It is a gather DOF:
a 7-tap hexagon, two passes, over a 1/4- and 1/8-resolution pyramid, all in 8-bit after the tonemap. CGWorld's
"aperture-shaped" fits the hexagonal tap pattern, not a bokeh sprite.

## 3. How the lens values reach the cbuffer

- **VERIFIED:** `localParam[0].x` of `DepthOfFieldBlurRatio` is a focus distance in metres: 8.75 m in gameplay,
  0.90 m in the helicopter.
- **HYPOTHESIS:** this is the photo-mode struct's `+0x108` focus. The gameplay default of 8.75 m was never read
  from the struct.
- **OPEN:** how focal length `+0x110` and f-number `+0x124` map onto `localParam[0].z` (near gain), `.w` (max CoC,
  1 in every capture), and the far/near M and t of the blur and blend passes.
  - If Fox is a true thin lens: `M ∝ f² / (N (S - f))`.
  - The CoC clamp of ±1 then caps how far a low f-number can go.
  - The section-6 capture pair decides this.

## 4. Weaknesses, with evidence

1. **Clipped LDR bokeh (VERIFIED by format and pixels).** Every DOF buffer is BGRA8, fed with the tonemapped
   image, and the HDR luminance in alpha is overwritten before the blur. In `light_campfire_night`, 1,804 pixels
   reach the DOF with a channel at 255. A blurred highlight spreads clipped 1.0 values, so out-of-focus lights
   come out as dim grey-ish discs, never bright bokeh. In gameplay the far radius is 0, so there are no far discs
   at all.
2. **Foreground bleed / background smear (VERIFIED, `sky_sun_clear_day` grass crop).**
   - The near CoC is max-dilated twice, and then its blurred alpha drives the blend. Sharp background next to
     near blades is replaced by the 1/8-res near image (blend about 0.9).
   - Over the rock ridge behind the grass, the output is 1.5/255 from the near image and 7.7/255 from the sharp
     input, so the ridge goes soft and blocky with a bright rim.
   - Image: `analysis/raw/dof_sky_sun_clear_day_*` (crops made from `blend_inImage` vs `eid8182`).
3. **Haloes around in-focus edges (VERIFIED, same frame, Snake against the sky).**
   - The far image is a 1/4-res box of everything, in-focus objects included, and the taps have no CoC or depth
     weight.
   - So the 18% far blend puts Snake-coloured light into the sky around his silhouette: a visible rim, 1-3 px
     wide at 1080p.
   - The helicopter frame shows the same rim around the window frame and the rifle.
4. **Resolution dependence and blur cap (LIKELY).**
   - Radii are in 1/4- and 1/8-res pixels, and the CoC clamps at ±1.
   - The biggest blur seen is a 9 px far radius and a 30 px near radius at 1080p, and the near image's own
     resolution (240x135) shows as blockiness at 1080p.
   - With M fixed per lens, the screen-fraction blur stays the same at 4K, but the 1/8 image stays just as blocky
     relative to the 4K detail.
   - Untested at other resolutions: only 1080p captures exist.
5. **8-bit CoC.** 7 bits per side. Only seen as banding risk on slow depth ramps, not measured.
6. **The far CoC is point-sampled from full res at the low-res texel centre.** 1 of 16 pixels decides the radius,
   so thin geometry can flicker. **HYPOTHESIS:** no motion capture to check.
7. **The bloom is built before the DOF** but added after it, so the bloom of an out-of-focus light keeps its
   sharp-image shape. Minor: the bloom is already a wide blur.

## 5. Does the photo-mode overlay (`photo_focus.hlsl`, `ph_focus_limits`) match Fox?

The overlay assumes a thin lens on a 35 mm frame with CoC 0.03 mm, which is 1/800 of the frame height, or
1.35 px at 1080p.
- **Far side.** Fox's form `(z - S)/z` is the thin-lens form. Its blend starts at any CoC and is full at 1 px of
  the 480 buffer (4 px at 1080p), so "visibly soft" begins at roughly 1-2 px, close to the overlay's threshold.
  It matches **only if** M follows `f²/(N(S - f))`, which is unverified (section 3).
- **Near side: does not match (VERIFIED by structure).**
  - Fox scales the near CoC by `localParam[0].z` (0.036-0.31, far below 1), and gives near pixels no blur radius
    until the dilated near CoC passes 0.5.
  - So Fox stays sharp much closer to the camera than the overlay's near limit says.
- Keep the HYPOTHESIS label. Change the near limit only after the section-6 captures give `.z` as a function of
  the lens.

## 6. Capture recipe for the human (to close section 3)

1. Load a free-roam spot with a bright light behind Snake: the campfire at night is ideal, or a lamp.
2. Open photo mode, tick **Depth of field**, then set **focus 2.00 m**, **focal 50 mm**, **f/1.4**. Frame Snake at
   about 2 m with the light behind him.
3. RenderDoc capture: `captures/inbox/dof_photo_f14.rdc`.
4. Without moving anything, set **f/2.8**, then capture `dof_photo_f28.rdc`.
5. Set **focal 100 mm** (f/2.8), then capture `dof_photo_f28_100mm.rdc`.
6. Then run (one at a time, as in `tools/README.md`):
   `set MGSVCS_RDC=captures\inbox\dof_photo_f14.rdc` and `qrenderdoc.exe --py tools\rdc_find_dof.py`.

Expected if Fox is a thin lens:
- `localParam[0].x` = 2.0 in all three;
- far M halves from f/1.4 to f/2.8;
- M is about 4x larger at 100 mm than at 50 mm.

Any other result gives the real mapping, and the overlay can then be made exact.

### 6b. Situation captures (added 2026-10-15, human asked: cutscenes, aiming, other key moments)

Goal: learn whether Fox ever drives the DOF harder than the fixed gameplay values (focus 8.75 m, far radius 0,
far blend 0.18), who sets focus in each case, and whether lens flares are anamorphic. Captures so far are all
1080p and only three show the DOF, so each case below needs its own frame. Save to `captures/inbox/` under the
name given, then run `tools/rdc_find_dof.py` on each, one at a time.

| # | File | Situation | What it answers |
|---|---|---|---|
| 1 | `dof_cut_close.rdc` | Real-time cutscene, a face close-up (e.g. a Mother Base or mission-start demo) | Cutscene lens: does the demo camera set focus / f-number per shot, and does the far radius go above 0? |
| 2 | `dof_cut_wide.rdc` | Same cutscene, a wide or two-shot | Same, for a second shot: per-shot or per-cutscene values |
| 3 | `dof_ads_rifle.rdc` | First-person aim down the sights, assault rifle, target 20-50 m away | Does aiming move focus to the target or blur the weapon/edges? |
| 4 | `dof_aim_shoulder.rdc` | Third-person over-the-shoulder aim, same target | Same, third-person aim |
| 5 | `dof_scope.rdc` | Sniper scope aimed at something far | Is the blur around the scope ring this DOF chain or a separate pass? |
| 6 | `dof_binoculars.rdc` | Analyzer binoculars, zoomed in | Same question for binoculars; focus at the zoom target? |
| 7 | `dof_reflex.rdc` | Reflex mode (slow motion after being spotted) | Does reflex mode drive the DOF or use its own blur? |
| 8 | `dof_idroid.rdc` | iDroid open over the game | Is the background behind the iDroid blurred by this chain? |
| 9 | `dof_cqc_interrogate.rdc` | CQC hold / interrogation close camera | Close gameplay camera: near/far values at about 1 m |
| 10 | `dof_prone_grass.rdc` | Prone in tall grass looking at a ridge or a guard | The near-field smear (4.2) at its worst; does the guard stay readable? |
| 11 | `dof_flares_lights.rdc` | Night, looking toward bright lamps or a searchlight (or day toward the sun) | Are Fox's lens flares anamorphic (horizontal streaks)? Bloom/flare pass, not DOF |
| 12 | `dof_native_res.rdc` | Any gameplay frame at the human's normal resolution, if it is not 1920x1080 | Weakness 4.4: do radii and buffer sizes scale with resolution? |
| 13 | `dof_walk_a.rdc`, `dof_walk_b.rdc` | Two captures a moment apart, walking past thin geometry (fence, branches) against the sky | Weakness 4.6: does the point-sampled far CoC flicker? |

Notes:
- 1-2 and 5-8 matter most: they show whether Fox already has a "cinematic" DOF that gameplay never uses.
- If a case shows no `DepthOfField*` draws at all, `rdc_find_dof.py` will list the pass order anyway. Note that
  as a result too (it means that situation has no DOF).
- Grab a plain screenshot with each capture if possible; it makes the visual weaknesses easy to confirm.

## 7. Recommendation: replace it, as a later, separate, opt-in layer. Leave Fox's DOF alone in gameplay.

- **Leave gameplay alone.** Gameplay DOF is a mild far softening: radius 0, an 18% blend of a 1/4-res image. It
  costs little and is part of the look. Its one real defect there is the halo (4.3).
- **Replace it for photo mode.** That is where DOF matters, and three of the four weaknesses are structural to
  the LDR, low-res, unweighted gather, so tuning Fox's parameters cannot fix them. Bokeh needs scene-linear HDR,
  which Fox discards at the combine.
- Shape of a replacement (its own ADR, off by default, behind a photo-mode toggle, per one-layer-at-a-time):
  - run at the same slot, before the grade, reading our HDR copy of the combine if available (the unified-lighting
    work has one);
  - a scatter-as-gather or sprite bokeh with CoC-weighted taps and separate near/far layers;
  - CoC from the thin lens with the struct's focal length and f-number (once section 6 confirms the mapping);
  - write only to the scene colour and skip Fox's 8 draws while active, by hash
    `a4cc73f29a69b274` ... `223322ed5a0638a2`.
- **Cheap interim tune (optional, gameplay):** none worth doing. Removing the halo needs a weighted far blur,
  which is a shader replacement anyway.

## 8. Cutscenes use a different DOF: sprite-scatter bokeh (added 2026-10-15, human's cutscene captures)

Captures: `captures/inbox/dof_cut_frame{4014,4508,4555,4937,5010,5123,5215,5317,6131,6242}.rdc`, 2560x1440, the
Ocelot ride into the Afghan ruins. Analysed one per shot: 4014, 4508, 4555, 4937, 5215, 6131 (`rdc_dof_dof_cut_frame*.txt`;
5010 was cut short and is incomplete). Aperture + sprite VS: `tools/rdc_dof_sprite.py` -> `rdc_dofsprite_dof_cut_frame4014.txt`.

**The chain (VERIFIED, frame 4014; same shaders in all six).** None of the gameplay `DepthOfField*` draws run.
Instead, between the bloom build and motion blur, at the same slot:

| PS hash | Fox source | Out |
|---|---|---|
| `971f77fd83bf5c66` | `DOF_ScatterBakeFirst` (MRT: near colour+CoC, far colour+CoC, masks) | 1280x720 RGBA16F |
| `37300a69322ca4fa` | `DOF_ScatterBakeSecond` x3 (pyramid) | 640x360 ... RGBA16F |
| `9b1b6badce717641` | `DOF_ScatterSprite` (VS `DOF_ScatterSprite_vs`, additive, 41 draws near + 41 far) | 160x90 ... RGBA16F |
| `14e4d2dad36cdcf4` | `DOF_ScatterGather1` x3 | 320x180 RGBA16F |
| `1195ae967e2dff6c` / `ac02eb0e69b5c8b9` | `DOF_ScatterCompositeNear` / `Far` | 1280x720 RGBA16F |
| `7e121273c301f9d1` | `DOF_ScatterCompositeFinal` | scene 2560x1440 BGRA8 |

So AGENTS.md:510 ("sprite scattering at several resolutions") is right **for cutscenes**; gameplay uses the gather
chain of sections 1-2. Buffers are 16-bit float, the input is still the 8-bit post-tonemap scene.

**CoC (VERIFIED, HLSL).** `halfCoC_px = localParam[3].z * (z - localParam[3].w) / z`, clamped to
`[-localParam[2].w, localParam[2].z]` = [-6, 20] half-res px; `localParam[3].w` = focus in metres. Sprites below
`localParam[3].x` (1.13 px) are skipped, sizes up to `localParam[3].y` (4) per pyramid level.

**One lens per cutscene, focus pulled per shot (LIKELY: 5 of 6 shots fit two parameters to 3 digits).**

| Frame | Shot | Focus `.w` (m) | Scale `.z` | `.z * (focus - 0.0295)` |
|---|---|---|---|---|
| 4014 | ground, horse legs | 4.0 | 1.027 | 4.08 |
| 4508 | two riders, wide | 9.34 | 0.438 | 4.08 |
| 4555 | hand-over, medium | 5.0 | 0.821 | 4.08 |
| 4937 | close | 0.9 | 4.684 | 4.08 |
| 5215 | Snake close-up | 1.0 | 4.202 | 4.08 |
| 6131 | Miller close-up | 0.7 | 11.01 | **7.38** |

`scale = A / (focus - f)` with f = 0.0295 m and A = 4.08 is the thin-lens CoC with a fixed focal length and
f-number; only the focus changes per shot. 6131 has A = 7.38, about 1.8x: a wider aperture or longer lens for
that one close-up, and it is the only shot with obviously cinematic background blur. In the wide and medium
shots the far CoC tops out at 0.4-0.8 half-res px: almost no visible blur.

**HDR bokeh exists but is switched off (VERIFIED, HLSL + cbuffer).** `ColorDecode` in the bake rebuilds HDR from
the scene alpha (`a^2 * MAX_LUMINANCE`) and rescales the colour when that is >= 1, capped by `localParam[2].y`.
That cap is **0 in all six shots**, so out-of-focus highlights stay LDR. Open: whether the scene alpha still holds
the combine's luminance at this point in cutscenes (transparents may overwrite it); check the bake input alpha.

**Aperture shape (VERIFIED).** PS t0 = res 1537, 64x64 BGRA8 with mips: a plain soft-edged **circle**
(`analysis/raw/dof_dof_cut_frame4014_aperture_rgb.png`). No blades, no cat's eye.

**Sprite aspect (VERIFIED, VS HLSL).** Each sprite is a quad of +-1.5 x `scaleFactor`, scaled to NDC by
`localParam[2].xy` (2/1280, 2/720 style per-pixel constants), so discs are round in pixels. Its energy is
normalised by `pi * r^2 * 0.93`.

**What this means for improvements:**
- **Anamorphic bokeh is cheap here.** A VS replacement (or the cbuffer) that scales `localParam[2].y` by the
  squeeze (e.g. 1.5-2x taller) plus a matching oval aperture texture gives oval discs; the energy term needs the
  same factor. Only in cutscenes, since gameplay does not use this chain.
- **Bright bokeh may be a constant.** Setting the HDR cap `localParam[2].y` above 0 (e.g. 4-16) re-enables Fox's
  own highlight expansion, if the alpha still holds luminance (open item above).
- **Stronger cinematic blur** = a larger A. That is per-cutscene data, so it would be a global multiplier, an
  option, not a fix.
- Gameplay (sections 1-7) is unchanged by this: there the improvement is still the halo / grass smear.

Next step: ADR-0050 (cutscene lens test: HDR cap on + oval bokeh, both off by default), with gate 0 = the bake-input alpha check above.

**Gate 0 (2026-10-15, `tools/rdc_dof_alpha.py`): PASSED on 6131.** At the bake, the scene alpha still holds the combine's `sqrt(L/32)` everywhere except the sky (set to 0 by `Sky_Draw_TppBaked`) and glass. 9,433 of 9,434 HDR pixels survive. Daylight highlights are modest: max L = 1.9, 0.26% of pixels above 1. 4014 has no HDR pixels, so it is not a test. Details: DECISIONS ADR-0050.

Built 2026-10-16 (ADR-0050): `mgsvcs_dof.h` + two shader copies, bit-exact when off; oval / bright verified in replay on 6131.

## 9. Photo mode lens: what the game does with focus / focal / aperture (2026-10-16, static read of mgsvtpp.exe 1.0.15.4)

Human: photo-mode DOF "not working correctly regarding aperture / distance to subject / focal length". Read-only
disassembly (capstone, code is in section `.xtext`):

- **exe+437ced..437d66 (VERIFIED)** fills the render camera's lens block (`rdi = [rsi+0x570]`) every frame from the game
  camera `r14`:
  - `+0x108 = cam[+0x38]` (focus distance m);
  - `+0x10c, +0x110, +0x114` = outputs of exe+44dcc0 (below);
  - `+0x124 = cam[+0x44]` (f-number);
  - `+0x128 = cam[+0x50]`; `+0x168 / +0x16c = cam[+0x48] / [+0x4c]` = near / far clip (class defaults 0.05 / 4000,
    exe+1b3a03).
  - Photo mode's "DOF focus" and "DOF lens" hooks skip these writes and write +0x108 / +0x110 / +0x124 themselves.
- **exe+44dcc0 (VERIFIED):** one focal length `f` (`cam[+0x3c]`, or computed by exe+44db00 when `cam[+0xe3]` is set)
  gives all three:
  - `+0x10c = f / 12`;
  - `+0x110 = f` (mm);
  - `+0x114 = 2 * atan2(13.768, f)`, i.e. the field of view of a 27.5 mm-tall frame.
- **Consequence (VERIFIED by structure): photo mode moves only one of three coupled values.** Its Focal length slider
  writes +0x110 alone; +0x10c and +0x114 keep the values from the game's focal length at the moment DOF was ticked.
  The FOV slider (exe+1118b8c, `kPhFov`) is a separate path. So focal length does not zoom, and zooming does not
  change the DOF.
- **exe+1b87b0 (LIKELY not DOF):** uses +0x10c x screen height to write per-level pixel sizes at +0x608..+0x614,
  without focus or aperture.
- **Not found statically:** the code that turns +0x108 / +0x110 / +0x124 into the gameplay DOF cbuffer (focus,
  near gain, far M / t, far blend scale).
- **HYPOTHESIS:** the gameplay chain caps the far blend at 0.18 and the far radius at whatever M allows, whatever the
  aperture. If so, photo mode can never blur a background much. That matches "aperture does not work".
- **Settles it:** the section 6 captures (f/1.4, f/2.8, 100 mm), plus one at f/32. They show which cbuffer values
  each slider moves.

## 10. Photo mode gets its own DOF (human 2026-10-16: "we can build a specific one just for that, no need to be the same")

**Decision.** Photo mode does not have to reproduce or drive Fox's lens. It gets its own DOF pass, used only while
photo mode's DOF is on. Gameplay keeps Fox's gather chain (sections 1-2), and cutscenes keep the scatter chain with
the ADR-0050 options (section 8). This needs its own ADR (next free number), off by default.

**What this removes from the to-do list:**
- The struct-to-cbuffer mapping (sections 3, 6, 9) no longer blocks photo mode. We compute the CoC ourselves from
  the sliders, so the coupled +0x10c / +0x110 / +0x114 problem of section 9 goes away. Section 6 stays only as
  optional gameplay recon.
- The focus overlay becomes exact by construction: it uses the same CoC function as the pass.

**Design sketch (for the ADR):**
- **Slot.** Same as Fox's DOF: replace `DOF_0_ImageBlend` (`223322ed5a0638a2`). It still reads the sharp scene
  (2224) after the transparents and particles. The bloom is added and the LUT applied after it (at the grade), so the
  result is graded like the rest of the frame. Fox's other 7 DOF draws can run unchanged: they cost little, and their
  output is simply unused.
- **CoC.** A thin lens from the panel values: `c = f² / (N (S - f)) * |z - S| / z`, converted to pixels with the
  sensor height and the render height.
  - Take f from the camera's real vertical FOV (`f = h_s / (2 tan(fov/2))`), so the Focal length slider zooms
    and the blur follows the framing. Today they are two disconnected values (section 9).
  - Depth comes from the same source the overlay already reads (combine t11 + `cPSScene[21]`).
- **Blur.**
  - Photo mode is for stills, so quality wins over cost (visuals-first).
  - Half- or full-res gather with CoC-weighted taps: many samples on a golden-angle disc, with separate near and far
    layers and near-over-far compositing. That fixes the halo (4.3) and the grass smear (4.2).
  - Aperture options: round, or N blades with rotation. Oval and anamorphic can share the ADR-0050 squeeze idea.
- **Bright bokeh: the HDR source is the open problem.**
  - Fox's scene alpha cannot be relied on. In `light_campfire_night`, the combine alpha has **no HDR pixels at all**
    (max L ≈ 0.4; `rdc_dofalpha_light_campfire_night.txt`). The fire, lamps and particles are drawn later, in
    8-bit, so they never get a luminance.
  - Practical source: a highlight boost on the 8-bit colour (expand values near white with a gain and threshold,
    as photo-mode bokeh filters do), plus Fox's alpha luminance where it exists.
  - Better, later: the R16G16B16A16 lighting buffer (2267, before the combine), which is HDR for lit opaque surfaces
    but has no particles. That is an option for a second step, not the first build.
- **Menu.** In the photo-mode LENS group: "Our lens" on/off (off = Fox's DOF, as today), focus, f-number, blades,
  bokeh brightness, quality. The overlay keeps working with both.

**Gates before building:**
1. Confirm the replacement slot in a photo-mode frame: Fox's gameplay chain or the scatter chain? (The ADR-0050 open
   question: one RenderDoc capture with photo-mode DOF on.)
2. Measure the cost of the gather at 1440p in replay before choosing the default quality.
