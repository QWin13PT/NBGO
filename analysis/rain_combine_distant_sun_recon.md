# Rain combine + distant sun: recon R3 and R4 (2026-10-17)

Offline recon for items **R3** and **R4** of `analysis/world_state_research.md` §1.5, so stage **S2** (exact copy of
Fox's rain lighting combine) and **S5** (cloud shadows beyond the sun cascades) can be built. No game run, no code /
shader / INI change, nothing deployed. The results were then recorded (commit 8a7749e): FINDINGS (rain combine, shelter
map, G-buffer wetness pass, near / far sun split), DECISIONS (ADR-0044 amendment 2026-10-17 (2): S2 / S5 build paths) and
STATE.

Confidence tags as in the project rules: **VERIFIED** (evidence named), **LIKELY** (strong indirect), **HYPOTHESIS**.

## Sources

| What | Where (all in `analysis/raw/`, gitignored, never commit) |
|---|---|
| Rain combine DXBC with Fox's debug names, from the plugin's create-time dump (same hash as the capture) | `mgsvcs_asm_d7138b85de8a18b7.txt` (cited as **Lnnn** = line of that file; **srcNNN** = Fox's HLSL `#line`) |
| `_NoIR` variant, same kind of dump | `mgsvcs_asm_ecc2ed5838132f1a.txt` |
| Rain combine at `rain_africa.rdc` EID 19400: hashes, raw DXBC, RenderDoc disassembly, all states, every bound SRV / sampler / cbuffer | `rdc_recon_rain_africa_19400.txt`, `asm_rain_africa_19400_{VS,PS}.txt`, `dxbc_rain_africa_19400_*.bin` |
| Rain shelter map producers / consumers (trace) | `rdc_trace_rain_africa_cap.txt`; EIDs 94 and 11356 in full: `rdc_recon_rain_africa_94_11356.txt`, `asm_rain_africa_{94,11356}_{VS,PS}.txt`; shelter map channels as PNG `rdc_rain_africa_19400_t2_res24261_ch{0..3}.png`, floor map `..._t0_res24767_ch*.png` |
| Distant sun at `phase2a_field_exhigh.rdc` EID 13219 (+ cascaded pass 13203 for comparison) | see Part 2 |
| Scratch scripts (not repo tools) | `rdc_recon_r3r4.py`, `rdc_trace.py` in this session's scratchpad; same API pattern as `tools/rdc_bindings_at.py`. Each replay took ~8 s. `rain2_africa.rdc` was **not** opened (known replay hang). |

---

## Part 1 - R3: Fox's rain lighting combine `DR_TonemapRainFilter_ps` (`d7138b85de8a18b7`)

### 1.1 Result in short

- **VERIFIED:** the rain combine is the normal combine (`DR_VolFog_TppTonemap_ps`, our copy
  `src/shaders/replacements/b94d5406d4afc98b-ps_replace.hlsl`) **plus one added term**: a clamped "rain sheen"
  (reflection cube x Fresnel-like factor x wetness mask) added after the AO multiply and **before** the fog. Everything
  else (uv, depth, AO, fog atlas, alpha = sqrt(L/32), TppTonemap) is instruction-for-instruction the same maths as our
  copy.
- **VERIFIED:** its five extra inputs are `t0..t4`, which our combine copy never uses: **no slot collision** with our
  extras (`t14..t25`, `b5`, `b9`, `b11..b13`, `s12`).
- **VERIFIED (new, corrects two FINDINGS lines, see 1.7):** the "rain depth capture" `inViewportCaptureMap` is **not a
  depth render of the scene**. In this frame it holds one CPU-projected, texture-masked blocker quad (a shelter
  shape), drawn by `TppRainFilterDepthCapture_ps` at EID 94. And wetness is **not only** in the combine: a G-buffer pass
  `TppRainFilterGBufferMaterial_ps` (EID 11356) makes rained-on surfaces glossier before lighting.
- **VERIFIED:** `_NoIR` (`ecc2ed5838132f1a`) = the same shader without the shelter map (`t2` gone, shelter = 1).

### 1.2 Draw setup at EID 19400 (`rdc_recon_rain_africa_19400.txt`)

| Item | Value | Tag |
|---|---|---|
| VS | `ba389b715ce2782a` `DR_TonemapRainFilter_vs`: `POSITION` float2, vertices (0,0) (2,0) (0,2) -> clip = (2x - 1, 1 - 2y, 1, 1); `TEXCOORD0` = the same clip position (`asm_rain_africa_19400_VS.txt` lines 3-8). One fullscreen triangle, `Draw(3)` | VERIFIED |
| PS input signature | `SV_Position` (xy used), `TEXCOORD0` (xy used) = same as the normal combine (FINDINGS census line) | VERIFIED |
| Output | one target, RT0 = res 2146, 2560x1440 `B8G8R8A8`, **view `B8G8R8A8_SRGB`**, write mask RGBA. rgb = tone-mapped colour (hardware sRGB encode), a = sqrt(L/32) (alpha is never sRGB-encoded) | VERIFIED |
| Blend / depth / stencil | blend off on all targets; depth test off; stencil off; cull back; viewport 2560x1440 | VERIFIED |

### 1.3 Bindings (DXBC reflection L58-79 + live resources at EID 19400)

| Slot | DXBC name | Bound at 19400 | Sampler / how read | Channels used | In the normal combine? |
|---|---|---|---|---|---|
| t0 | `inFloorNormalMap` | res 24767, 256x256 `BC1_UNORM`, 7 mips | s10 linear wrap, by world XZ | **.y only** (`rainBlendFactor`, L426-427: `t0.xzwy` into `.w`) | no |
| t1 | `inReflectionCubeMap` | res 25067, 64x64 cube `BC3_UNORM`, 5 mips | s11 linear clamp, `sample_b` bias **-2** (L441) | rgba | no |
| t2 | `inViewportCaptureMap` | res 24261, 512x512 `B8G8R8A8` (UNORM view) | s11 linear clamp (L360, swizzle `.xzyw`) | R, B = heights; G, A = transmittance (two layers) | no |
| t3 | `inSpecular` | res 2183 = G-buffer RT2 | s11 linear clamp (L410) | **.y** = specular map (RT2 = x roughness, y specular, z material index, w translucency, from `sun_light_ps.hlsl:163-168`) | no |
| t4 | `inNormal` | res 2180 = G-buffer RT1 (normal) | s9 point clamp, LOD 0 (L255) | xyz | no |
| t8 | `inAlbedo` | res 2177, `SRGB` view | s10 | rgb | yes |
| t9 | `inLightDiffuse` | res 2192 RGBA16F | s8 point wrap | rgb | yes |
| t10 | `inLightSpecular` | res 2195 RGBA16F | s8 | rgb | yes |
| t11 | `inDepth` | res 2162 `D32S8` | s9, LOD 0 | x | yes |
| t12 | `g_tex_fog` | res 1710, 512x256 RGBA16F (VolFog atlas) | s11 | rgba | yes |
| t13 | `inOcclusion` | res 2497 `R8_UNORM` | s10 | x | yes |
| b0 | `cPSSystem` | `[2].zw` = 1/2560, 1/1440 | | | yes |
| b2 | `cPSScene` | rows 8-10 (view -> world), 20 (eye), 21 (projection param), 25 (fog), 28 (centre offset) | | | rows 21, 25 (our copy ignores 28: it is 0 here) |
| b4 | `cPSMaterial` (128 B, `m_materials[8]`) | rows 0-4 and 7 read (values in 1.5) | | | row 0 only |
| s8..s11 | point wrap / point clamp / trilinear wrap / trilinear clamp (no anisotropy) | live sampler states at 19400 | | | yes, same four |

Also **bound but not read** at 19400 (leftovers from earlier passes): `t5` 2186, `t6` 2183, `t7` 2180, **`t14` 2186**
(full-res BGRA8), **`t15` res 119** (8x8), `b1`, `b3` (a cPSLight), **`b5`** (208 B), `b6`, `b7`, samplers `s0..s7`,
`s12..s15`. **VERIFIED.** This matters for a copy (1.6).

### 1.4 The maths, step by step

`E` = eye position, `N` = world normal, `n.y` its up component, `z` = view depth (m), `w` = world position.

| # | Step | Formula | Lines | Tag |
|---|---|---|---|---|
| 1 | Pixel uv | `uv = (SV_Position.xy - 0.5 + 0.496094) * cb0[2].zw` (same 127/256 as our copy line 224) | L124-135 | VERIFIED |
| 2 | View position | `clip = TEXCOORD0.xy - cb2[28].xy`; `d = t11(uv)`; `z = proj.z / (d - proj.w)`; `view.xy = clip * proj.xy * z`, `proj = cb2[21]` | L155-176 | VERIFIED |
| 3 | World position | `w = view . cb2[8..10]` (rows 8-10 = view -> world; their translation = eye (2439.3, 196.888, -2430.82) = `cb2[20]`) | L205-210 | VERIFIED |
| 4 | Distance fade | `f = z >= c.z ? 1 - r.y (clamp(z, c.z, c.w) - c.z) : r.x (clamp(z, c.x, c.y) - c.x)`, `c = cb4[2] = (0, 5, 30, 170)`, `r = cb4[4].xy = (1/5, 1/140)`: **0 -> 1 over 0-5 m, 1 until 30 m, 1 -> 0 over 30-170 m** | L213-226 | VERIFIED |
| 5 | Floor uv | `uvF = w.xz * cb4[7].zw * cb4[1].w + cb4[7].xy` = `(-0.65 w.x + 0.614, 0.65 w.z + 0.344)`: one 256^2 tile per 1.54 m | L240-242 | VERIFIED |
| 6 | Normal | G-buffer decode `xy = 2 t.xy - 1`, `nz = 2 t.z^2 - 1`, `xy *= sqrt(1 - nz^2) / |xy|`; to world with `cb2[8..10]`, w = 0 | L255-294 | VERIFIED |
| 7 | Shelter (`CalcAlphaFromScreeningTexture`) | `s = (c3.x - w.x, w.z + c3.y, c3.w - w.y)`, `c3 = cb4[3] = (2439.3, 2430.82, -, 231.888)` = (eye.x, -eye.z, -, **eye.y + 35 m**); `uvS = (0.015 s.x + 0.5, -0.015 s.y + 0.5) - 0.5 cb0[2].zw` (a **66.7 m** square around the camera, 0.13 m per texel); `h = 1 - saturate(s.z * cb4[4].z)`, `cb4[4].z = 1/50`; per layer `t = saturate((height + 1e-4 - h) / 1e-4)`, `a = 1 - t + transmittance * t`; `shelter = a0 * a1` | L322-383 | VERIFIED |
| 8 | Facing | `d = clamp(n.y + 1, 0.25, 1)`; if `d < 1`: `d -= 1 - (d - 0.25) * 1.3333`. Result: 1 for `n.y >= 0`; `(7/3) n.y + 1` for `-0.75 <= n.y < 0` (0 at `n.y = -3/7`); -0.75 below (negative, clamped to 0 at step 11) | L389-407 | VERIFIED |
| 9 | Wet mask | `alpha = f * facing * RT2.y * shelter` | L410-416 | VERIFIED |
| 10 | Reflection | `V = normalize(w - E)`; `R = reflect(V, N)`; `ref = cube(R, bias -2)`; `blend = t0.y * saturate(n.y)`; `ref.rgb = lerp(ref.rgb, ref.aaa, blend)`; `ref = ref^2` | L419-452 | VERIFIED |
| 11 | Sheen | `rain = saturate(ref * cb4[1].x * cb4[1].z + cb4[1].y)` = `saturate(ref * 0.65 * 0.164938)`; `rain *= (1 - |V.N|)^2 + 0.25`; `rain *= alpha * AO`; `rain = saturate(rain)` | L455-484 | VERIFIED |
| 12 | Base colour | `hdr = AO * (diff * albedo + spec)` (identical to our line 330) | L493-547 | VERIFIED |
| 13 | Add rain | `hdr += rain` (**before fog**) | L564 | VERIFIED |
| 14 | Fog | VolFog atlas, 32 x 4 layers, 128 log-depth slices, `cb2[25].x / .y`; identical constants to our lines 334-356 | L573-666 | VERIFIED |
| 15 | Alpha | `x = luma709(hdr) / 32`; `a = x * rsqrt(max(x, 1/512))` = sqrt(L/32) for L >= 1/16, linear (x * 22.6) below; **before** the curve | L682-690 | VERIFIED |
| 16 | Tone curve | TppTonemap per channel with `cb4[0] = (a 4.86592, T 0.6, b 0.453333)`: linear to 0.6, hyperbolic shoulder to 1.0533; `a b^2 = 1.000` (smooth join) | L694-714 | VERIFIED |
| 17 | Output | `o0 = (rgb, a)`; 314 instruction slots | L724, L728 | VERIFIED |

In plain words: rain makes **up-facing, specular, unsheltered** surfaces between 5 and 170 m reflect a blurred
environment cube, strongest at grazing angles (`(1 - |V.N|)^2`) with a 0.25 floor, darkened by AO, at most +1.0 in
linear HDR before fog. The floor texture's **green channel** does not bend the reflection (the G-buffer normal is used
as is); it only blends the cube colour toward the cube's alpha (grey), i.e. a world-tiled pattern (ripple / puddle
mask, **HYPOTHESIS** about what it looks like) in the sheen brightness.

### 1.5 Constants at EID 19400 (one Africa rain frame)

| `cPSMaterial` row | Value | Meaning (from the asm use) | Tag |
|---|---|---|---|
| [0] | 4.86592, 0.6, 0.453333, 0 | TppTonemap a, T, b (same curve as clear weather, FINDINGS "T 0.60, max 1.05") | VERIFIED |
| [1] | 0.65, 0, 0.164938, 0.65 | sheen scale, bias, second scale, floor-map tiling | VERIFIED (use); which of these follow rain strength: unknown |
| [2] | 0, 5, 30, 170 | fade-in start / end, fade-out start / end (m, view depth) | VERIFIED |
| [3] | 2439.3, 2430.82, 0.047102, 231.888 | shelter-map centre x, -z, (unused here), capture plane height (eye + 35 m) | VERIFIED (use, match with eye) |
| [4] | 0.2, 0.00714286, 0.02, 0.296677 | 1/5, 1/140, 1/50 (height range 50 m), .w unused here | VERIFIED |
| [5] | 2439.3, 196.888, -2430.82, 0 | eye position (not read by this PS) | VERIFIED |
| [7] | 0.614451, 0.343707, -1, 1 | floor uv offset, axis signs | VERIFIED (use); animated per frame: HYPOTHESIS |

`cPSScene` at 19400: `[20]` eye, `[21]` = (-0.571429, 0.321429, 0.0690012, -1.72503e-05), `[23]` exposure
(0.0176, 1.8, 0.0317), `[25]` = (0.0844, 0.1171) fog, `[28]` = 0. **VERIFIED** (`rdc_recon_rain_africa_19400.txt`).

### 1.6 What an exact copy (S2) needs

1. **Same bindings as Fox**: `t0..t4`, `t8..t13`, `s8..s11`, `b0`, `b2` (30 rows), `b4` declared as **8 rows**
   (our normal copy declares `g_mat[1]`). Same input signature (`SV_Position`, `TEXCOORD0`), one RGBA output. **VERIFIED.**
2. **Same samplers per texture** (1.3), including `sample_b` bias -2 on the cube, `SampleLevel(0)` on depth and normal,
   and the screen-size half-pixel offset on the 512^2 shelter map (a Fox quirk: `0.5 / (2560, 1440)`, not `0.5 / 512`;
   copy it as is). **VERIFIED.**
3. **Same order**: base `AO * (diff * albedo + spec)` -> `+ rain` -> fog -> alpha -> curve. Our extras then slot in as in
   the normal copy: GI / caustics / ambient split change `hdr` before the rain add; the shaft / our-fog block
   (`b94d...-ps_replace.hlsl:311-320`) should come **after** `+ rain`, because Fox's fog also dims the rain sheen.
   **LIKELY** (keeps Fox's rain-then-fog order; not tested).
4. **Eye adaptation and GT curve**: same as the normal copy (after alpha, line 363; curve select line 369). **LIKELY.**
5. **Bind every extra slot explicitly.** At the rain draw Fox leaves `t14` = res 2186 and `t15` = res 119 bound
   (VERIFIED, 1.3). Our GI upsample treats "unbound" as `width == 0` (`b94d...-ps_replace.hlsl:70`), so a leftover texture
   would be read as GI or as the sun-only buffer. The plugin's combine path already binds `t14..t16` with NULLs when
   unused (`mgsvcs_core.cpp:9205-9210`); the rain path must do the same for `t14..t25`, `b5`, `b9`, `b11..b13`, `s12`.
6. **Plugin hooks to extend** (code reading, not run): capture of the PS at create time keys on `kLightCombinePsHash`
   only (`mgsvcs_core.cpp:2484`); the bind-time swap (`mgsvcs_core.cpp:2875-2882`) and the draw-time handlers
   (`tone_params_draw` 8898-8905, the GI draw 8978-8983, `snap_combine` 9414) all test `t_lastPs == g_toneOrigPs`.
   All need the rain PS (`d7138b85de8a18b7`, and `ecc2ed5838132f1a` for the `_NoIR` copy). **VERIFIED** (grep).
7. **Keep the water module's rain detector working**: it tests `t_lastPs == g_waterRainPs[...]`
   (`mgsvcs_water.h:3454`), and `t_lastPs` is set to the shader Fox asked for (`mgsvcs_core.cpp:2816`) **before** the
   swap code runs (2875), so a bind-time swap does not blind it. **LIKELY** (code order; not run).
8. **Offline check before any game run**: `tools/rdc_replace_test.py` on `rain_africa.rdc`, replace
   `d7138b85de8a18b7` with the copy, view EID 19400, compare with Fox (the copy with all extras off must match Fox to
   rounding). The capture has none of our runtime resources, so every extra must fall back to "off" when unbound.
9. **Does not need copying**: the G-buffer wetness pass (EID 11356) runs before lighting and stays Fox's; our sun copy
   already reads the wet roughness it writes. **VERIFIED** (EID order in `rain_africa`: wetness 11356 < sun pass
   19315 < rain combine 19400, `rdc_ps_rain_africa_r3r4.txt`).

### 1.7 The shelter map and the other rain passes (trace, `rdc_trace_rain_africa_cap.txt`)

| EID | Shader | What it does | Tag |
|---|---|---|---|
| 67, 74 | `Draw2D_ps` `194a8c02df0ee052` | fills a 512x512 corner of the scene buffer 2146 with white (1x1 texture res 101) = "nothing blocks the rain" | VERIFIED |
| **94** | `TppRainFilterDepthCapture_vs/_ps` `3dd157b1c5df4e6f` / `0793e7bd735f7a03` | one 4-vertex quad, clip xy **pre-projected on the CPU** (VS passes them through), stored value `1 - v0.z` (= 0.368 here, a blocker ~200.3 m high = 3.4 m above the eye); PS: transmittance = `lerp(1, mask.a, colour.y) * colour.z + colour.w / 254.5`, `inMaskTex` 128x128 BC3; **write mask = B + A** (layer 2 only); depth AlwaysTrue, stencil EQUAL ref 1 | VERIFIED |
| 147 | `CopyRenderBuffer_ps` `15ec856fdd2eaa32` | copies that corner into res 24261 = `inViewportCaptureMap` | VERIFIED |
| 173 | `VolFog_TppVolFog_ps` `55224d23bf5545d7` | Fox's fog atlas (res 1710) reads it as `inInterruptTexture` | VERIFIED (binding); what the fog does with it: not read |
| **11356** | `TppRainFilterGBufferMaterial_vs/_ps` `14fbdd1dd79ffb98` / `aab6c6a9484922f0` | G-buffer wetness, rewrites albedo 2177 and RT2 2183 (see below) | VERIFIED |
| 19400 | rain combine | this report | VERIFIED |
| 20598.. | `Primitive_TppFxRain_Boost_ps` `5554d5158161b1fe` | rain streaks read it at `t4` `inInterruptTexture` | VERIFIED |

Contents at 19400 (`rdc_recon_rain_africa_19400.txt`, channel stats): R = 1 and G = 1 on every texel (layer 1 empty); B < 1 on
1.4 % (min 0.3686), A = 0 on 0.5 %. **VERIFIED.** "IR" in `_NoIR` is then **LIKELY** "interrupt (rain)" = this map.

The wetness pass at EID 11356 (`asm_rain_africa_11356_PS.txt`, instruction numbers):

- same shelter lookup, softer step 0.04 instead of 1e-4, positions through a view -> capture matrix that the CPU puts in
  `cb2` rows 8, 9, 11 for this pass (row 11 .w = 35.0001) (39-70); fade-in only, `saturate(z / 5)`, no far fade (32-36);
  `wet = fade * shelter` (72). **VERIFIED.**
- roughness (RT2.x): for x >= `m[0].z` = 0.2, `x -> lerp(x, 0.2 + 0.4375 (x - 0.2), wet)` = wet surfaces get glossier
  (85-97). **VERIFIED** (maths); "x = roughness" from our sun copy's names (`sun_light_ps.hlsl:165`).
- albedo: `albedo * lerp(1, m[0].x, wet)` with `m[0].x = 1` in this frame (no darkening), re-encoded to sRGB by hand
  because the target view is UNORM (105-129). **VERIFIED.** Whether `m[0].x` drops in heavier rain: unknown.

Two FINDINGS statements this contradicts (for the human to decide):
- FINDINGS "Wet ground: No extra pass writes the wet path after the G-buffer" -> there is one, EID 11356.
- FINDINGS "HYPOTHESIS (to verify, high value): the rain depth capture is a top-down depth/height map of the scene"
  -> in this frame it holds one authored blocker quad, not the scene; it is **not** a terrain / riverbed height source.

### 1.8 Slot conflicts (rain combine vs our combine copy)

| Our extra (normal copy + `water_caustics.hlsli`) | Rain combine uses it? |
|---|---|
| t14 GI, t15 sun-only diffuse, t16 contact-shadow darkness, t22 shafts / our fog, t23 voxel reflections | no (but Fox leaves t14 / t15 bound: bind them) |
| t17 water surface, t18 G-buffer normal, t19 sun shadow map, t20 FFT slopes, t21 wet line, t24 atmosphere transmittance, t25 river ripples | no (t18 = the same G-buffer normal as Fox's t4, res 2180: could share) |
| b5 sea object copy, b9 sun settings, b11 water, b12 params, b13 sun-light copy, s12 shadow comparison | no (Fox leaves a 208 B buffer at b5: the existing save / restore around the caustics, `mgsvcs_core.cpp:9240, 9261`, covers it) |

**VERIFIED: no collision.** The only shared slot with a different shape is `b4` (8 rows vs our 1).

### 1.9 Open questions (R3)

1. Which `cPSMaterial` rows follow rain strength (`[1].z` 0.165? the wetness pass's `m[0].x` 1.0 / `.y` 0.55?) and the
   weather blend? One frame only; `rain2_africa` hangs. Needs a second rain capture, or logging these rows at the rain
   draw through a weather change (fits the S0 log run, R7 / R9).
2. Is `cb4[7].xy` (floor-map offset) animated per frame (ripple scroll / flipbook)? Needs two frames.
3. What is in the floor map's green channel (PNG saved, not looked at) and which cube is `t1` (64^2 BC3: local probe or
   sky)? Look at the PNGs / RenderDoc texture viewer.
4. When does Fox pick `_NoIR`? (indoors? cutscenes? capture disabled?) Not seen in a capture yet.
5. Who writes layer 1 (R, G) of the shelter map? Empty in this frame.
6. The 0-5 m fade-in means no sheen and no wet gloss right in front of the camera: is that visible in game (dry ring
   around Snake)? **HYPOTHESIS** that it hides close-up artefacts.
7. Is the shelter quad redrawn every frame (it is recorded on a deferred context, EID 95 `FinishCommandlist`)?

---

## Part 2 - R4: Fox's distant sun `SunLight_DL_ES_ps` (`ed19abbea3709f3e`)

Sources (all `analysis/raw/`): `asm_phase2a_field_exhigh_13219_PS_fxc.txt` (fxc `/dumpbin` of the PS bytecode saved from
the capture, with Fox's debug names; RenderDoc's own disassembler fails on this shader with a UnicodeDecodeError, which is
also why the old `asm_phase2a_field_exhigh_13219.txt` stops at the PS). **Lnnn** = line of that file.
States, constants, vertices and stencil histograms: `rdc_recon_phase2a_field_exhigh.txt` (EIDs 13203, 13219) and
`rdc_recon_phase2a_field_exhigh_stencil.txt` (13193-13219) = **night** field frame, 1920x1080 (the "sun" is the moon);
`rdc_recon_water_River_africa.txt` (19278-19303) = **day**, Africa river, 2560x1440; `rdc_recon_rain_africa_sun.txt`
(19305-19340) = **rain**. Rain distant variant: `asm_rain_africa_5be2263f291b5ed3_fxc.txt`. Hash searches:
`rdc_ps_phase2a_field_exhigh_r3r4.txt`, `rdc_ps_rain_africa_r3r4.txt`.

### 2.1 Result in short

- **VERIFIED:** the distant pass is **Fox's sun BRDF with the shadow fixed at 1**: the same LUT specular, sun-disc
  "representative point", translucency wrap and sky-reflection term as the cascaded pass, but **no shadow map, no cloud
  texture, no random texture, no `cPSObject`, no distance fade** (it declares `cPSLight` rows 0-3 only, L4 of the dump:
  `dcl_constantbuffer CB3[4]`). It adds into the same two light buffers (One / One).
- **VERIFIED (new): the near / far split is a stencil partition, not a depth test and not a fade.** A CPU-built
  **cascade volume box** (EID 13194) marks pixels in front of its back faces; the cascaded pass lights those; a
  far-plane triangle (13211) marks every other non-sky pixel; the distant pass lights those. No overlap, no gap, no blend
  band: the boundary is a hard pixel edge along the box's far faces, **74-112 m** away in the three frames measured.
  (This replaces the FINDINGS line 241 HYPOTHESIS "split from the near pass by Fox's depth test (GREATER_EQUAL on the fullscreen
  triangle)": both sun triangles sit at z = 1 and pass the depth test on every pixel.)
- **VERIFIED:** in rain Fox uses the non-ES pair: cascaded `SunLight_DL_CS_ps` `88bb7688e2536007` (EID 19315) and
  distant **`SunLight_DL_ps` `5be2263f291b5ed3`** (no sky-reflection term, `cPSLight` rows 0-1 only). `ed19abbe...` is not
  drawn in `rain_africa`. S5 has to handle **two** distant shaders.
- **VERIFIED (FINDINGS line 408 and these frames):** Fox's `g_CloudTexture` is the 1x1 white (res 101) at every sun
  draw, so Fox itself draws no cloud shadows anywhere; ours come only from `sun_light_ps.hlsl:286-315` (t16 map, ADR-0044
  B2), in the near pass.

### 2.2 The four draws that make Fox's sun (night frame EIDs; day 19278 / 19287 / 19295 / 19303; rain 19306 / 19315 / 19323 / ~19328)

| | Cascade volume (13194) | Cascaded sun (13203) | Far marking (13211) | Distant sun (13219) |
|---|---|---|---|---|
| Shaders | `SSLighting2_Stencil_vs/_ps` `fcae793172e8d21e` / `23acf2fe6df577f3` | `SunLight_DL_CS_ES_vs/_ps` `57ca6a0836f099f6` / `94ebfbaef8847e35` | as 13194 | `SunLight_DL_ES_vs/_ps` `a1e8910183c6a4c7` / `ed19abbea3709f3e` |
| Geometry | 8 corners already in **clip space from the CPU** (VS passes `POSITION` through), 36 indices = a box; corner w (= view depth) 2.1 ... 126.6 m, one corner behind the camera | fullscreen triangle at **z = 1** | fullscreen triangle at **z = 0** | fullscreen triangle at **z = 1** |
| Depth (DSV 2162 read-only) | GREATER_EQUAL, no write | GREATER_EQUAL: passes everywhere | GREATER_EQUAL: fails on all geometry, passes on sky | GREATER_EQUAL: passes everywhere |
| Stencil | NOT_EQUAL ref 10, read 0x02, write 0x0a; **depth-fail = REPLACE**, pass / fail = KEEP | EQUAL ref 10, read 0x0a, write 0x08; **pass / fail / depth-fail = ZERO** | as 13194 | as 13203 |
| Colour | write mask 0 | One / One add into RT0 2192 (diffuse), RT1 2195 (specular) | write mask 0 | One / One add, same targets |
| Stencil after (night) | bits 1 + 3 set on **39.54 %** of pixels | bit 3 cleared everywhere | bits 1 + 3 set on **23.92 %** (all non-sky pixels the box missed) | bit 3 cleared everywhere |

All **VERIFIED** (states and stencil histograms in the files above). In plain words: the box draw marks "inside the
shadow cascades" with a depth-fail trick (a scene point in front of the box's back face fails the depth test there and
gets marked); the cascaded pass runs only on marked pixels and then wipes the mark; the far triangle marks "everything
that is not sky and was not inside"; the distant pass runs only there. This is also why a second draw with the sun
pass's state fails everywhere (FINDINGS 2026-10-04 contact-shadow bug): every sun draw zeroes bit 3 on every pixel.

Measured split (view depth from `cPSScene[21]`):

| Frame | Cascaded pass pixels | Farthest cascaded pixel | Distant pass pixels | Nearest / farthest distant pixel | Sky |
|---|---|---|---|---|---|
| Night field 13194-13219 | 39.54 % | 111.7 m | 23.92 % | 77.0 m / 3588 m | 36.54 % |
| Day river 19278-19303 | 99.18 % | 108.4 m | 0.81 % | 100.6 m / 187.7 m | 0.01 % |
| Rain 19306-19323 | 97.72 % | 106.1 m | 1.67 % | 73.9 m / 176.2 m | ~0.6 % |

The boundary is the box's far faces, not a view-depth plane, so near and far overlap in distance (77-112 m at night).
The box's shape follows the cascade fit (camera direction vs sun); which matrix builds it is not read (**HYPOTHESIS**:
the last cascade's light-space bounds).

### 2.3 Bindings of the distant pass (DXBC reflection + live resources at 13219)

| Slot | Name | Bound | Sampler | Used for |
|---|---|---|---|---|
| t0 | `g_NormalTexture` | 2180 G-buffer normal | s8 point wrap | view-space normal (same decode as the combine) |
| t1 | `g_SpecularTexture` | 2183 G-buffer RT2 | s8 | x roughness, y specular map, z material index, w translucency (L124 swizzle `.yxzw`, L164-173) |
| t2 | `g_DepthTexture` | 2162 `D32S8` | s8 | depth |
| t8 | `g_lut2` | res 139, 64x16x16 BGRA8 (3D) | s11 linear clamp | specular power LUT (L415) |
| t9 | `g_lut1` | res 137, 64x64 BGRA8 | s11 | Fresnel LUT (L371, L474) |
| t10 | `g_MaterialTexture` | res 5088, 256x2 | s9 point clamp | material table row 0.25 (specular colour, translucency scale), row 0.75 (F0, aniso roughness) (L346-363) |
| t15 | `g_SkyReflectTexture` | res 155, 128x256 RGBA16F | s11 | sky reflection sphere map, two roughness levels (L504) |
| b2 | `cPSScene` | full 480 B | | `[21]` projection, `[23].z` exposure, `[28]` centre offset |
| b3 | `cPSLight` | rows 0-3 read | | `[0]` light dir (view space), `[1]` colour, `.w` disc radius, `[2]` sky-reflection rate / F0 floor, `[3]` sky tint |

Input signature: `SV_Position` (not used), `TEXCOORD0` (clip, divided by .w), `TEXCOORD1` (texcoord, divided by .w)
from the pass-through VS (`asm_phase2a_field_exhigh_13219.txt` VS lines 0-21). Outputs `SV_Target0` = (sun diffuse, 1),
`SV_Target1` = (sun specular + sky reflection, 1). **VERIFIED.**

Bound but **not read** (left over from the cascaded draw): t3 shadow atlas 2105, **t4 = res 101 (1x1 white cloud
texture)**, t5, t11 (cube 54908), t12 (random 127), t13 (cube 3482), t14 (2186), `b5` cPSObject (208 B), s15
(comparison). **VERIFIED** at 13219 and 19303.

`cPSLight` values (night 13219 / day 19303): `[0]` (-0.179, 0.446, -0.877) / (0.813, 0.341, -0.471);
`[1]` (5.28, 7.50, 10.67, **0.0436**) / (18.78, 26.71, 37.98, **0.0436**) (w = sin 2.5 deg: disc radius, **LIKELY**);
`[2]` (1, 0.22, 0.21) and `[3]` (0.6, 0.75, 1) in both; exposure `cPSScene[23].z` 0.00745 / 0.00630.
Rows `[6]` (1/15, -20, 1.274) and `[8]` (54.88, 33.33) are in the buffer but only the cascaded pass reads them.

### 2.4 The maths (L = line of `asm_phase2a_field_exhigh_13219_PS_fxc.txt`)

| # | Step | Formula | Lines | Tag |
|---|---|---|---|---|
| 1 | uv | `uv = TEXCOORD1.xy / TEXCOORD1.w` | L100-107 | VERIFIED |
| 2 | G-buffer | normal, RT2 (swizzled), depth, all point wrap | L120-127 | VERIFIED |
| 3 | Normal | `xy = 2t.xy - 1`, `nz = 2t.z^2 - 1`, `xy *= sqrt(1 - nz^2)/|xy|` | L135-154 | VERIFIED |
| 4 | View position | `clip = TEXCOORD0.xy / .w - cb2[28].xy`; `z = proj.z / (d - proj.w)`; `xy = clip * proj.xy * z`; `E = normalize(view)` | L187-223 | VERIFIED |
| 5 | Light | `L = cPSLight[0].xyz`; `colour = cPSLight[1].rgb * cPSScene[23].z` | L232-236 | VERIFIED |
| 6 | N.L | `LN = L . N` | L294 | VERIFIED |
| 7 | Sun disc | `R = reflect(E, N)`; `Ln2 = normalize(L + (R - L) * saturate(r / |R - L|))`, `r = cPSLight[1].w` (closest point of the sun disc to the mirror ray) | L297-325 | VERIFIED |
| 8 | Half vector | `H = normalize(-E + Ln2)`, `HN = saturate(H.N)`, `LH = H.L` | L328-339 | VERIFIED |
| 9 | Material + Fresnel | table by material index; `F = lut1(LH, F0).x` | L345-371 | VERIFIED |
| 10 | Diffuse wrap | `LNt = saturate(max(t * T, LN + t (1 - LN^2)))` (t = G-buffer translucency, T = table scale) | L378-386 | VERIFIED |
| 11 | Specular power | `v = lut2((HN^2, rough^2, aniso^2) * (0.984, 0.9375, 0.9375) + (0.0078, 0.03125, 0.03125)).xy`; `p = v.x^2 / v.y^2 * F * saturate(4 LN)` | L397-435 | VERIFIED |
| 12 | Direct light | `spec = colour * specMap * specColour * p`; `diff = colour * LNt` (**no shadow factor**) | L438-444 | VERIFIED |
| 13 | Sky reflection | sphere-map uv from `-R.xy` (x 0.96875, half by sign of R.z) into t15; `sky = lerp(lo, hi, saturate(1.428 rough - 0.3)) * cPSLight[3]`; `env = sky * specMap * lut1(N.V, max(F0, cPSLight[2].z)).x * (1 - rough) / 2 * specColour` | L459-530 | VERIFIED |
| 14 | Composite | `o1 = spec + max(cPSLight[2].x, 1) * cPSLight[2].y * env`; `o0 = diff` | L579-587 | VERIFIED |
| 15 | Output | `o0 = (diff, 1)`, `o1 = (spec, 1)`; 275 instruction slots | L634, L637, L641 | VERIFIED |

Against the cascaded pass (FINDINGS line 232, our instruction-matched copy `sun_light_ps.hlsl`): the same steps, plus there
the shadow: `outShadow = shadow + (1 - shadow) * range`, `range = saturate((|view - (0, 0, [8].x)| - [8].y) * [6].x)^2`
(`sun_light_ps.hlsl:208-243`), i.e. Fox's shadow fades out over 15 m beyond a 33.3 m sphere centred 54.9 m ahead, fully
gone ~103 m straight ahead; then `x cloudMask` (`:315`), diffuse `x outShadow`, sky part `x max(outShadow, [2].x)`
(`:382`). With shadow = 1 that is exactly step 14 here (`max(1, [2].x)`). **So for Fox's own maths the seam is invisible
on lit ground** (the shadow has already faded to 1 before the box edge, at least straight ahead). **LIKELY** (values +
code; sideways the box edge may come before the fade ends, not measured).

`5be2263f291b5ed3` (`SunLight_DL_ps`, rain): same variable set minus `Reflect`, `skyRefUv`, `skyRefRate`, `skyRefColor`,
`fresnel`, `spcRate`, `outEnvSpecular`; no t15; `cPSLight` rows 0-1; 222 slots. **VERIFIED** (debug names, both dumps).

### 2.5 What S5 (cloud shadows beyond the cascades) needs

1. **Why a seam exists today** (VERIFIED by code reading): beyond the box edge, nothing of ours runs. Our near-pass
   additions stop at a hard pixel edge 74-112 m away: the cloud-shadow multiply (`sun_light_ps.hlsl:286-315`), the sun
   colour through the model's air (`g_sunP3.y`, `:188-202`, research L20), the BRDF option `g_sunP2` and the ray sun
   shadows (ADR-0042). The far land gets Fox's plain colour, unshadowed.
2. **A post-multiply cannot do it**: the light buffers already hold the ambient (EID 9221) and lamps before the sun adds,
   so darkening them afterwards would also darken the ambient. The change has to happen **inside** the distant draw.
   **VERIFIED** (pass order, FINDINGS lines 285-295).
3. **Recommended: our copy of the distant pass(es)**, as a variant of `sun_light_ps.hlsl` (for example a
   `MGSVCS_SUN_DISTANT` define: skip the cascade lookup and the range fade, shadow = 1, keep the cloud map, the air
   colour, the BRDF option and the ray shadows), for `ed19abbea3709f3e` (ES) and `5be2263f291b5ed3` (non-ES, rain).
   Then both sides of the box edge run the same code and only the shadow maps end there. **HYPOTHESIS** (design, not built).
4. **Bindings for that copy**: Fox's t0, t1, t2, t8, t9, t10, (t15), s8, s9, s11, b2, b3 (Fox's distant draw does not
   bind b5 for its own use, but the cascaded `cPSObject` is still at b5; the cloud-map path needs only our `b12`
   `g_sunP4` and t16). Our near copy also uses t11 (atmosphere transmittance), t13 / t14 (ray result), b12, b13. At
   the distant draw Fox leaves **t11 = a cube (res 54908), t13 = a cube (res 3482), t14 = res 2186** bound: the copy
   must bind those slots explicitly (NULL when off), never rely on what is left there. **VERIFIED** (leftovers at
   13219 and 19303).
5. **World position** for the cloud map: `cPSScene` is fully bound (480 B), so the view -> world rows used by the near
   copy are available. **VERIFIED** (bound size).
6. **Hook points**: create-time capture of both hashes, bind-time swap, same as the near pass (`mgsvcs_core.cpp`
   6065-6072 handles only `94ebfbae...` / `88bb7688...`). The stencil partition stays Fox's: the copy writes exactly
   Fox's distant pixels.
7. **Offline check**: `tests/emu/sun_emu.cpp` already compares our near copy with Fox's DXBC pixel for pixel; the
   distant variant with all extras off must match `ed19abbe...` / `5be2263f...` the same way (night frame 13219, day
   19303). Cost should be small: 0.8-24 % of the pixels in these frames, no shadow taps.

### 2.6 Open questions (R4)

1. Which matrix builds the cascade box (13194 vertices are CPU clip-space corners), and does its far edge move with the
   shadow quality setting? Only Extra High captures exist.
2. Does the shadow fade (centre 54.9 m ahead, radius 33.3 m, 15 m) always end before the box edge, also sideways? If not,
   Fox already has a small shadow pop there. Measurable offline from the 13203 constants plus the box corners.
3. Exact draw EID of `5be2263f...` in `rain_africa` (bound from 19328; not pinned, the hash search did not include it).
4. Stencil bit 0 (values 0x01 / 0x0b, 0.2-8 % of pixels): meaning unknown (characters? decals?). It does not take part
   in the sun split (read masks 0x02 / 0x0a).
5. Cutscenes and photo mode: is the same four-draw sequence used? (`rdc_dof_*` files show `ed19abbe...` in cutscene
   frames, so LIKELY yes.)

---

## Part 3 - Short answers to the brief

| Brief item | Answer | Where |
|---|---|---|
| R3 bindings (SRVs, cbuffers, samplers) | t0-t4 rain inputs + t8-t13 as normal; b0, b2, b4 (8 rows); s8-s11 | 1.3 |
| R3 input signature | SV_Position + TEXCOORD0 (clip xy), as the normal combine | 1.2 |
| R3 output, alpha = sqrt(L/32)? | yes: `x * rsqrt(max(x, 1/512))`, x = L/32, before the curve, linear below L = 1/16; RT0 sRGB view | 1.4 #15 |
| R3 tone curve | TppTonemap, same constants as clear weather (a 4.866, T 0.6, b 0.4533) | 1.4 #16, 1.5 |
| R3 rain logic | sheen = cube reflection x Fresnel-like x wet mask (fade, facing, specular map, shelter, AO), added before fog | 1.4 #4-13 |
| R3 floor ripple normals by world XZ | the "floor normal map" is sampled by world XZ (1.54 m tiles) but only its green channel is used, as a sheen blend factor; it does not perturb the normal | 1.4 #5, #10 |
| R3 reflection cube | t1, 64^2 BC3 cube, bias -2, squared | 1.4 #10 |
| R3 `inViewportCaptureMap` | a 66.7 m top-down **shelter map of authored blocker quads** (height + transmittance, 2 layers), not a scene depth capture | 1.4 #7, 1.7 |
| R3 slot collisions | none; b4 size differs; Fox leaves t14 / t15 / b5 bound | 1.6, 1.8 |
| R4 what it computes | sun diffuse (wrap N.L) + LUT specular + sky reflection, shadow = 1 | 2.4 |
| R4 cloud mask t4 / g_CloudTexture | not declared, not read (and Fox's cloud texture is 1x1 white anyway) | 2.1, 2.3 |
| R4 fade | none in the distant pass; the cascaded pass fades its shadow out by ~103 m ahead | 2.4 |
| R4 which pixels | all non-sky pixels outside the cascade volume box, by stencil (74-112 m boundary) | 2.2 |
| R4 blend, depth / stencil | One / One into 2192 + 2195; depth GE (passes everywhere), stencil EQUAL 10 mask 0x0a, ops ZERO bit 3 | 2.2 |
| Captures that hang | `rain2_africa.rdc` not opened (known hang); every other replay took ~8 s | Sources |
