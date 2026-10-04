# MGSV GPU frame breakdown (YouTube `aB5qxp6SPPQ`)

Source: https://www.youtube.com/watch?v=aB5qxp6SPPQ (transcript pasted by human 2026-10-04). Channel name not in the transcript; the commentary is opinionated (Unreal/TAA criticism, Patreon), but the frame walk-through is a capture of PC Extra High. Build and settings are unknown. No assets copied, notes only.

Confidence: every claim below is **LIKELY** when it matches our own evidence, otherwise **HYPOTHESIS**. Nothing here goes into `FINDINGS.md` without our own log/dump.

## Claims that match what we already have (raises confidence)

| Video claim | Our evidence |
|---|---|
| Light buffers: diffuse + specular, two RGBA16F, additive per light; combine multiplies albedo in only at the end | `inLightDiffuse`/`inLightSpecular` 2192/2195; sun draw ONE+ONE (FINDINGS Lighting) |
| Sun: 4 cascades in an 8K depth atlas, white-noise texture for cascade transitions, cloud shadow, "sun reflection" cube atlas in the specular output | `areaJudg1..3`, `g_RandomTexture` t12, `g_CloudTexture`, `g_SkyReflectTexture` t15 → o1; 8192² / 8192×4096 D24 DSVs |
| Sun lit only where CSM is relevant (stencil) | stencil ref 10 on the sun draw |
| Local shadowed lights reuse one 4096² D24S8 shadow map, cleared per light | 4096² D24 DSV in views log |
| Material ID → small LUT with per-ID specular parameters (incl. coloured specular for metals) | sun PS `g_MaterialTexture` t10 + `g_lut1`/`g_lut2` + `lookupSpecularPower` |
| Combine skips sky, blends fog LUT + AO, RGB tonemapped, **alpha = luminance for bloom/exposure** | our `b94d…` copy: `a = sqrt(luma/32)`, fog atlas; sky drawn after combine (STATE) |
| SSR: stencil mask, half-res trace, blur + mips, resolved with roughness | LIKELY SSR EID 13719, `inRefMapImage` 2332 at 960×540 |
| Velocity BGRA8, motion in b/a; motion blur mips it, half-res BGRA8 | velocity `6c37…`, F7 views |
| Blinn-Phong ("normalized Blinn-Phong") + Lambert | CGWORLD 2015 notes, sun PS half-vector terms |

## New information (fills gaps in our notes)

1. **8×8 Bayer dither texture (BGRA8)** sampled by nearly every material, used for LOD fades, hair fades and alpha-tested edges *instead of alpha-to-coverage* (relies on FXAA to blur it). We have exactly **4 unique 8×8 BGRA8 SRVs** (`mgsvcs_textures_max`, rdc tex 119/121/123/125). → Probably the cause of **"foliage dots under DLAA"**: a static screen-space dither that FXAA blurs and DLAA (no matching temporal variation) keeps.
2. **Two AO passes.** First a noisy **line-integral SSAO** at half-res, packed with linear depth (RGB = depth, A = AO) so its blur needs one input; then the normal-aware "ambient obscurance" SSAO (the one our GTAO replaces); a CS upscales to native. → Explains `liaoBuffer` (LIAO = line-integral AO) and half-res BGRA 2269 (FINDINGS Post/UAV HYPOTHESIS).
3. **Ambient diffuse source** (sun pass doesn't have it, per FINDINGS): a small RGBA16 **probe atlas** drawn with single-triangle draws → box volumes shade indirect into **half-res RGBA16** → **SH occlusion boxes** into half-res BGRA8 → global **sky light** added → **upsampled to native using depth only** (4×4) into the diffuse light buffer, *before* direct lights. Video: the depth-only upsample makes dark, indirect-lit areas look blocky/pixelated.
4. **Shadow passes use front-face culling** (cull FRONT). This hides acne and keeps floors/terrain from casting, but thin features (lips, nose, face) don't cast onto themselves, so faces look "glowy".
5. **Local lights**: stencil volume first, then lighting draw; the light draw restores the stencil. Some stencil bits carry **motion-vector state** that every light pass keeps.
6. **Skin SSS**: from the material ID, a native-res copy of the diffuse buffer with an SSS mask in alpha, then **two blur draws**. (We saw `SubSurfaceScattering_ps` never bound in our day/interior run, so it may only run when a face is large on screen, e.g. cutscenes/close-ups.)
7. **G-buffer details**: RT0 alpha = decal-block mask; albedo has a cube-map reflection term baked in for some very reflective materials; RT1 alpha = cube-map intensity (no visible effect in dry scenes); RT2 = roughness + an 8-bit **specular intensity ("specular albedo")** carrying cavity/specular occlusion + material ID. No metallic and no AO channels. On hair-ID pixels the specular channel means anisotropy instead.
8. **Rain** makes combine read a specific cube map (combine cost goes up).
9. **Auto-exposure**: the diffuse buffer is reduced to a **32×32 RGBA16**, likely read back by the CPU.
10. **Tonemap** is said to be very similar to the **GT (Uchimura) tonemapper**.
11. **Order**: 12 RT clears + volumetric fog LUT → terrain depth prepass (shaded last in the base pass) → base pass → decals → velocity → AO → indirect → unshadowed lights → shadowed lights → sun/moon → SSS → combine → sky/emissive → SSR → horizon mesh → exposure → bloom/lens → motion blur → bloom + grade LUT → FXAA → UI → gamma copy. ~11 ms total on their hardware.

## What it means for our plan

| # | Action | Module | Why |
|---|---|---|---|
| A | Find the material PS that reads an 8×8 texture; confirm Bayer values; then **offset the dither per frame** (Halton index with the DLAA jitter) or swap to a blue-noise pattern under DLAA/SMAA | post / DLAA | Probably fixes foliage dots; turns a static dither into one the temporal AA can resolve |
| B | Check whether LIAO + Fox AO + our GTAO **stack** in combine (double darkening). If so, turn LIAO off or fold it in when GTAO is on | lighting (AO) | GTAO A/B may be partly measuring two AO terms |
| C | Replace the depth-only indirect **upsample** with a depth+normal (joint bilateral) one | lighting | Cheap, low-risk visible gain in shade/interiors; good first SSGI groundwork |
| D | Contact shadows / redirect must **leave stencil bits unchanged** (motion state per item 5) | lighting | Avoids breaking later light passes and motion blur |
| E | Option: **back-face** culling for character shadow casters (+ slope bias), or rely on our contact shadows for faces | lighting/shadows | "Glowy" faces |
| F | Look for skin SSS in a **cutscene/close-up** capture before writing our own | lighting (SSS) | Next STATE item; avoid duplicating a pass that does exist |
| G | Specular occlusion step: Fox already puts cavity/spec occlusion into the specular-intensity channel, so **don't double-apply** it; check it against GTAO-based spec occlusion | pbr | Prevents over-darkened speculars |
| H | Compare TppTonemap curve vs Uchimura (fit on our debug view) | post (tonemap) | Documentation only, ADR-0025 stays vanilla-exact |
