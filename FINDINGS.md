# FINDINGS

Verified engine knowledge only. Every claim needs evidence (frame-analysis log line, shader hash, RenderDoc event ID, wiki page + build). Otherwise it stays in `HYPOTHESIS` or out of this file.

Game build this catalog applies to: **1.0.15.4** (title 1.15). Steam `buildid` `24176213`. Evidence: `mgsvtpp.exe` PE FileVersion + `appmanifest_287700.acf`.

**Phase 2A frozen (ADR-0011).** Further pass hunting is Phase 2B. TAA will use spatial AA unless a later capture shows velocity.

## Capture conditions

**Recon preset (human 2026-10-02):** Graphic Settings **maxed** (Extra High / all sliders). Display resolution **could not be changed** in the menu. Same session still created **1920×1080** gameplay buffers (VERIFIED `mgsvcs_views.log`). Freeze Graphic Settings here.

Older unrecorded session used 1280×800 + 1024×576 (kept as `analysis/frames/mgsvcs_textures_1.0.15.4.txt`). Max-settings textures: `analysis/frames/mgsvcs_textures_max_1.0.15.4.txt`.

## G-buffer

**VERIFIED (this field frame):** Colour Pass #2 writes three full-res BGRA8 targets (2177/2180/2183) + depth 2162. Combine 13288 names 2177 `inAlbedo`. 13240 names 2183 `inMaterialIDBuffer`. SSAO 8657 names 2180 `inNormalBuffer`.

**VERIFIED views (2026-10-02 Extra High, `mgsvcs_views.log`):** at **1920×1080**: `R16G16B16A16_TYPELESS` → `R16G16B16A16_FLOAT` RTV; `R8_TYPELESS` → `R8_UNORM` RTV; `B8G8R8A8_TYPELESS` → both `B8G8R8A8_UNORM` and `B8G8R8A8_UNORM_SRGB`. Half-res `R16G16_TYPELESS` → `R16G16_FLOAT` at 960×540. Same types also at **1024×576** (LIKELY boot/menu).

**VERIFIED (draw dump EID 13288 names):** Colour Pass #2’s 2177 is `inAlbedo` (BGRA8). 2192/2195 (Colour Pass #13 RGBA16) are `inLightDiffuse` / `inLightSpecular`, not G-buffer colour. R8 **2497** is `inOcclusion` (SSAO consumer). 1710 (512×256 RGBA16) is `g_tex_fog`.

**VERIFIED:** RG16F 2503 is packed AO (`aoBuffer`). 2183 is material ID (`inMaterialIDBuffer` at 13240).

**VERIFIED (hair, 2026-10-14; DXBC of PS `d5e8cbe4ed6207cf` `fox3ddf_hair_ps` / VS `428cf96d78d52022`, constants at EIDs 1962 (`materials-frame2406`) and 5372 (`materials-frame3483`); details `analysis/materials.md` "Hair"):** Snake's hair is three alpha-tested card draws (no blending). The G-buffer shader computes a one-lobe Kajiya-Kay strand highlight for **one light** (`m_dominantLightDir`, = the sun in the desert frame; a different direction indoors, HYPOTHESIS which light), strand = binormal (texture V axis), per-texel `g_tex_shift`, exponent ≈ 91, and writes that scalar to RT2.y (the specular channel); it also blends up to 20 % white into the albedo at grazing angles. The sun pass multiplies it by Fox's lobe at aniso 0.9, which is a broad flat wash. Hair edges are a **hard cut at alpha 0.25** (`t15.w * m_param.w` = 64/255 × 1); only the object fade is dithered. Diffuse translucency has no view term (no backlit glow), and the material table's hair translucency scale is 0 (idx 129 row 0 .w), so translucency only acts through the wrap term `N.L + t (1 - N.L^2)`. Our rewrite of this shader (`src/shaders/replacements/d5e8cbe4ed6207cf-ps_replace.hlsl`) is bit-identical to Fox on RT0-RT2 in capture replay (EID 1984, ADR-0049).

**VERIFIED (two kinds of character hair, 2026-10-16; RenderDoc pixel history of the G-buffer albedo, `dof_cut_frame6131`, Ocelot cutscene close-up, 2560x1440):** Snake's hair and beard are hair cards only (hiding `fox3ddf_hair_ps` leaves him bald; two meshes seen: 585/1605/1248 and 621/1677/2016 indices, one 512x1024 BC3 texture). **Ocelot's hairstyle is mostly part of his head mesh**, drawn with the skin shader `fox3ddf_skin_tension_dirty_ps` (PS `383dea6b53d9bf9b`, VS `18d0a0d76dc5b137`, EIDs 1921 (768 indices) and 1951 (2379 indices), hair painted into the head's 1024x1024 textures); `fox3ddf_hair_ps` (same VS `428cf96d78d52022`) draws only his loose strands: **two** card draws (EIDs 5348 / 5378, 999 / 1572 indices, own 1024x1024 BC3 texture). Hiding the hair shader leaves his sculpted hair in place. Consequence for strand hair: a groom grown from the hair cards replaces all of Snake's hair but only Ocelot's loose strands; characters with sculpted hair need the head mesh's hair region as well (analysis/hair_strands_plan.md).

**VERIFIED (the sun at the sun pass, 2026-10-16; `sun_light_ps.hlsl` reads, constants at EID 21728 of `dof_cut_frame6131` and 9790 of `materials-frame2406`):** direction toward the sun = cPSLight (b3) `g_light[0].xyz`, view space (x mirrored like m_projection row 0); colour in light-buffer units = cPSScene (b2) `g_scene[23].z` x `g_light[1].xyz` (6131: (-0.043, 0.594, 0.803), (2.43, 2.10, 1.55): sun high behind Ocelot; 2406: (-0.899, 0.437, -0.040), (0.0104, 0.0038, 0.0004): Snake's dim interior, which is why the hair lab used a sun x250).

## Post / UAV

**VERIFIED (2026-10-02 Extra High):** three unique `CreateUnorderedAccessView` lines — 1920×1080 `R16G16B16A16_FLOAT`, 1920×1080 `R8_UNORM`, 960×540 `R16G16_FLOAT`. No UAV on BGRA8, depth, or shadow maps.

**VERIFIED (asm dumps, game run 2026-10-04 18:35, `mgsvcs_asm_5c6a1e771eacf073` / `627c7dcb7f702d48` / `5608f1fe758e82ae`):** Fox has two AO terms.
- `liaoBuffer` 2491 = `SSAOAlphaToRGB_ps` (`5c6a…`, EID 8616): reads **alpha** of half-res 2269, outputs `1 + (saturate(cb5[10].x + cb5[10].y·a) − 1)·cb5[10].w` (threshold, range, strength). Line-integral AO in 2269.a matches video `aB5qxp6SPPQ`.
- Upsample CS `627c…`: per full-res pixel, 4 half-res `aoBuffer` taps, weights `(9,3,3,1)/16 × (1 − saturate|depthFull − aoBuffer.y|)`, then **`result = min(ao, liao.r)`** → `inOcclusion` 2497. No multiply: GTAO and LIAO do not stack, but LIAO wins wherever it is darker.
- **`aoBuffer.y` = raw device depth** (Fox generate `o0.y = centerDepth`). Blur CS `5608…`/`5a2b…` weight = `max(1 − cb0[1].x·|y_c − y_t|, 0)` and pass `.y` through. Our GTAO wrote `.y = vis` until 2026-10-04 (wrong edge key for blur + upsample; fixed, test pending).
- **VERIFIED (asm `5d24…` = `AmbientObscuranceSSAO_ps`):** binds `cPSScene` b2 (full struct: `m_projectionParam` = row 21, `m_viewportSize` 22, `m_exposure` 23, `m_cameraCenterOffset` 28). View position: `screen = TEXCOORD0.xy/TEXCOORD0.w − row28.xy`; `z = row21.z / (depth − row21.w)`; `xy = screen · row21.xy · z`. Normal decode: `xy = rg·2−1`, `z = 2b²−1`, xy rescaled to `sqrt(1−z²)`. Fox params in cb5[9..11]: normalScale, radius, bias, intensityScale, contrast, numSampleTaps, min/max cutoff depth. Our GTAO used a 60° vertical FOV, near 0.1 and `rgb·2−1` normals until 2026-10-04 (camera ~1.8× too wide, x mirrored vs normals); now uses Fox's math, test pending.

**VERIFIED (Copies 13428, 13790, 15554):** 2149 is filled by `Copy` **2146 → 2149** (the action tree left Copy `outs=[]`, which is why it looked unwritten). Mid-frame that is this frame’s LDR working copy, not a dedicated velocity map. 15554 at the end may leave 2149 for the next frame (**LIKELY** history; not TAA by itself).

**LIKELY SSR (EID 13719, `bdfd4a5c326018e2`):** fullscreen triangle, `inColorImage` 2149 + `inRefMapImage` 2332 (960×540 sRGB) + `inMaterialImage` 2183 → 2146. Colour Pass #10 (9184) is the same copy shader as 15277 (`15ec856fdd2eaa32`): `inImage` 2215 → 2477 half-res RGBA16 — not velocity.

**Reversed-Z:** dump failed (`rd.ResourceId(int)` invalid in 1.46). Retry with texture `.resourceId`. Camera CB dump also failed (no `constantBuffers` on D3D11Shader).

**VERIFIED (2026-10-15, `materials-frame2406`: cVSScene m_projection at the hair draws + the D32 depth at the combine, `tools/rdc_export_hair.py`):** reversed-Z with an infinite far plane. m_projection row 2 = (0, 0, -1e-4, 0.069), row 3 = (0, 0, 1, 0): device depth = 0.069 / z - 1e-4 (near plane 6.9 cm); the far wall reads 0.0, Snake's cheek (pixel 1420, 250) reads 0.0879, i.e. 0.069 / (0.0879 + 1e-4) = 0.78 m; hair vertices' clip z / w match the buffer (median 1.5 mm). Depth tests for our own geometry: GREATER_EQUAL. m_projection row 0 x scale is negative (-1.225) in this frame.

## RenderDoc (Route D)

**VERIFIED (human 2026-10-02):** native RenderDoc 1.46 captured a night Afghanistan field frame via `mgsvtpp_offline.exe` (ADR-0010). Thumbnail shows Snake, HUD, terrain. Evidence: `analysis/frames/renderdoc_phase2a_field.md`.

This frame: **1496** `DrawIndexed`, **5** `Dispatch`, **84** `ExecuteCommandList`, **17** `CreateDeferredContext`, **1** `Present`. Deferred contexts on 1.0.15.4 are **VERIFIED**.

**VERIFIED (script `rdc_dump_dispatches.py`, same capture):**

| EID | Dispatch groups | UAV | CS ResourceId |
|---|---|---|---|
| 8674 | 15×540×1 | 960×540 `R16G16_TYPELESS` | 1689 |
| 8679 | 9×960×1 | 960×540 `R16G16_TYPELESS` | 1690 |
| 8688 | 120×68×1 | 1920×1080 `R8_TYPELESS` | 1691 |
| 13254 | 15×1080×1 | 1920×1080 `R16G16B16A16_TYPELESS` | 1669 |
| 13261 | 9×1920×1 | 1920×1080 `R16G16B16A16_TYPELESS` | 1670 |

**LIKELY:** 8674+8679 are a separable two-pass filter on half-res RG16 (64-wide then 64-tall groups). 8688 is a 16×16 tiled full-screen write to R8 (1920/120=16, ceil(1080/16)=68). 13254+13261 are the same separable pattern on full-res HDR, **later** in the frame (after a large EID gap).

**VERIFIED (human Pipeline State, EID 8688, CS 1691):** shader resource names and views:

| Slot | Shader name | Size | Viewed as |
|---|---|---|---|
| t0 | `aoBuffer` | 960×540 | `R16G16_FLOAT` |
| t1 | `depthBuffer` | 1920×1080 | `D32S8` |
| t2 | `liaoBuffer` | 1920×1080 | `B8G8R8A8` (truncated in UI) |
| u0 | `resultBuffer` | 1920×1080 | `R8_UNORM` |

Event Browser marker: **Compute Pass #1**. Constant buffer `Constants` (8 variables, 32 bytes).

**VERIFIED (human Pipeline State, EID 8674, CS 1689):**

| Slot | Shader name | Resource | Size | Viewed as |
|---|---|---|---|---|
| t0 | `aoBuffer` | RT 2503 | 960×540 | `R16G16_FLOAT` |
| u0 | `resultBuffer` | RT 2506 | 960×540 | `R16G16_FLOAT` |

Same `Constants` buffer 1692 (32 bytes). Sampler `SamplerLinearClamp`. Texture 2503 is the **same** `aoBuffer` 8688 reads. 8674 writes **2506**, not the R8.

**VERIFIED (human Pipeline State, EID 8679, CS 1690, Dispatch(9, 960, 1)):**

| Slot | Shader name | Resource | Size | Viewed as |
|---|---|---|---|---|
| t0 | `aoBuffer` | RT **2506** | 960×540 | `R16G16_FLOAT` |
| u0 | `resultBuffer` | RT **2503** | 960×540 | `R16G16_FLOAT` |

**VERIFIED ping-pong:** 8674 reads 2503 writes 2506; 8679 reads 2506 writes 2503. 8688 then reads 2503. Slot names `aoBuffer`/`resultBuffer` swap which texture they mean.

**VERIFIED (export):** **Colour Pass #5** fills 2503: clears 8637/8639 then **draw 8657**. Raw half-res AO is a **pixel shader**, then Compute Pass #1 blurs and upsamples it.

**VERIFIED (export `rdc_frame_export.txt`):** Fox **pass markers** on this frame include Colour Pass #1–#32, Copy/Clear, Depth-only, Compute Pass #1, then Present to 2523 (`R8G8B8A8_SRGB`).

**VERIFIED (CS dump `rdc_cs_dump.txt`):**

| EID | CS hash | Bytes | Names | Role |
|---|---|---|---|---|
| 8674 | `5608f1fe758e82ae` | 2948 | `aoBuffer` → `resultBuffer` | SSAO blur H |
| 8679 | `5a2bfc0d4b77f337` | 2948 | same, ping-pong | SSAO blur V |
| 8688 | `627c7dcb7f702d48` | 4132 | ao + depth + liao → R8 | SSAO upsample |
| 13254 | `3f7a7aeb0804b67b` | 5868 | `lightBuffer` + depth + `normalBuffer` → 2486 | Lighting filter H |
| 13261 | `d98bfc6a3d0993b4` | 6344 | plus `lightBufferOriginal` 2192 → 2483 | Lighting filter V |

The late pair is **not** bloom. Shader names are lighting. Bloom stays the raster mip chain. Exact lighting-filter job (blur / SSDO / bent normals) is **HYPOTHESIS**.

**VERIFIED (export, swapchain):** texture **2523** is `R8G8B8A8_SRGB` 1920×1080. Colour Pass #1 only **clears** it (EID 11). The only later write is **Drawcall 15989**, then Present. That draw is the final blit to the screen.

**VERIFIED (draw dump, all five are 3-vertex fullscreen triangles; FNV matches `CreatePixelShader` catalog):**

| EID | PS hash | Bytes | Shader names / IO | Role |
|---|---|---|---|---|
| 13240 | `6cb4a4283fde13de` | 61050 | `inLightBuffer` + `inMaterialIDBuffer` → 2483 RGBA16 | Lighting resolve to HDR |
| 13288 | `b94d5406d4afc98b` | 173354 | albedo + light diff/spec + depth + fog + **occlusion 2497** → 2146 BGRA8 | Deferred combine to LDR |
| 15277 | `15ec856fdd2eaa32` | 65905 | `inImage` 2146 → 2259 | Fullscreen copy |
| 15293 | `7e121273c301f9d1` | 80517 | half-res 2402 + 2259 → 2146 | Mix onto 2146 (**not** visible sun bloom; see below) |
| 15989 | `4ec0a8a72d2b4f2c` | 70403 | `inImage` 2146 → 2523 sRGB | Swapchain blit |

13288 already writes 8-bit BGRA (HDR squeeze **LIKELY** inside the combine). Grading is a later pass:

**VERIFIED (draw dump `rdc_draw_dump_ao_lut.txt`, 3-vertex triangles, FNV matches catalog):**

| EID | PS hash | Bytes | Names / IO | Role |
|---|---|---|---|---|
| 8657 | `5d24a5d512d7ed88` | 502820 | `inDepthBuffer` D24 2500 + `inNormalBuffer` 2180 + `inReflectTex` 128² → 2503 RG16 | **SSAO generate** |
| 8616 | `5c6a1e771eacf073` | 70886 | `inSourceBuffer` 2269 960×540 BGRA → 2491 | `liaoBuffer` upsample |
| 15536 | `2cd8477fb4cf8914` | 122325 | `inBaseLut0` **16×16×16** 3381 → 1578 256×16 | FILTERLUT pack |
| 15553 | `47d41359f6b415ce` | 104770 | `inImage` 2149 + `inColorLUT` 1578 + `inBloom` 2345 → 2146 | Colour grade + **visible bloom** |

**VERIFIED (human 2026-10-03, F9 vs sun):** `[bloom] probe=1` scene-copy on `7e121273c301f9d1` ran (`bloom apply captured`, kill compiled, `bloom live=`). Looking at the sun did **not** change glow. 15293 is not the visible bloom path.

**VERIFIED (human 2026-10-03, F9 grade `inBloom` only):** same cliff, two shots ~6 s apart. Probe **on** = full-screen smeared glow map (tree/cliff silhouettes, bright sky wedge, very dark ground); HUD pistol widget still sharp. Probe **off** = normal graded field. So `inBloom` **is** the visible bloom/flare. HUD is drawn **after** grade. 2345 is 480×270 BGRA8 (export); the map looks quarter-res, which matches.

**VERIFIED (dump `rdc_dump_bloom.txt`, same Extra High night `.rdc`, no new capture):** 480×270 `inBloom` chain:

| EID | PS hash | Bytes | IO | Role |
|---|---|---|---|---|
| 14480 | `c852433179703ced` | 70029 | `inImage` 2146 1920×1080 → 2335 | Bloom extract |
| 14496 | `c852433179703ced` | 70029 | 2335 → 2340 | Same shader |
| 14512 | `e0d3afb9baf01d49` | 70479 | 2340 → 2335 | Blur |
| 14527 | `6630cf9525bb2503` | 86421 | 2335 → 2340 | Blur |
| 14594 | `b800b16deb225457` | 68102 | 2340 → 2335 | Last blur |
| 14611 | `15ec856fdd2eaa32` | 65905 | 2335 → 2345 | Copy (shared hash; do not hook) |

**VERIFIED (human 2026-10-03):** status HUD on blit `4ec0a8a72d2b4f2c` — top-left `AO` / `BLOOM` ON|OFF. ON = our replacement, OFF = vanilla.

**VERIFIED (human 2026-10-03):** extract kill on `c852433179703ced` (`BLOOM ON`) worked. Chain is the visible bloom path. Grade+LUT stay.

**VERIFIED (human 2026-10-03, quieter luma-threshold convolution):** `BLOOM OFF` = vanilla, no disc on Snake. `BLOOM ON` = large milky oval over Snake/path, dark corners. Looks like a lens flare / veiling glare, not a tight glow. Extract source is **LDR 8-bit** (`B8G8R8A8` 2146 at 14480). Sky and sun both clip to 1, so threshold 0.85 still takes the whole sky; blur + upsample makes the disc. Next extract is local-peak (high-pass), not a luma cutoff.

**VERIFIED (human 2026-10-03, local-peak extract):** `BLOOM ON` dimmed Fox’s hexagonal sun orbs and grass glow vs `BLOOM OFF`. Peak extract starved LDR 2335 (sky plateau has no local contrast, so the buffer went near-black). Those orbs **are** the original bloom/flare in the extract, not a separate pass. Quality path must **not** replace `c852433179703ced` until that shader is decompiled.

**VERIFIED (human 2026-10-03, F10 skip-LUT + add inBloom):** horse A/B. `GRADE ON` still a bit more white in the sky; glow on Snake’s arm is **back** (was gone when bloom was skipped). Additive mix **LIKELY**. Remaining delta is the colour LUT. Next: sample FILTERLUT + add bloom (fidelity; F10 should nearly vanish).

**VERIFIED (human 2026-10-03, F10 LUT+bloom fidelity, `captures` horse+cliff A/B):** near match. Cliff pair (same framing) region means, ON−OFF in 0–255: mid sky +1.3/+1.4/+1.9, rock ±0.5, ground ≤0.6, **bright sky near sun +6.3/+6.7/+8.1**. So LUT sampling is right; the residual is in bloom-heavy areas, slightly too strong and cool (blue gains most). Horse pair differs in framing, so not used.
**HYPOTHESIS:** Fox puts bloom through the LUT (or scales/tints it with `cPSSystem`) instead of adding raw bloom after the LUT. Fox PS is 104770 bytes, far more than LUT+add. Next: read disassembly (one-time dump `mgsvcs_grade_47d41359.asm.txt`, local only → `analysis/raw/`).

**VERIFIED (disassembly `analysis/raw/mgsvcs_grade_47d41359.asm.txt`, local only):** `47d41359f6b415ce` is Fox `Tonemap_ps.hlsl` (debug info explains 104 KB; 76 instructions). Binds: `inImage` t0 (point wrap s8), `inColorLUT` t6, `inBloom` t7 (linear clamp s11), `cPSSystem` b0 (`m_renderBuffer.zw` = pixel size). Order:
1. `c0 = image²` (image is gamma-2 encoded). 2. `c1 = min(bloom, 0.5)`, bilinear, UV + 2 full-res pixels. 3. **Screen blend** `saturate(c0 + c1 − c0·c1)`. 4. `c·rsqrt(max(c, 1/512))` (≈ sqrt). 5. FILTERLUT: `saturate·15/16`, slice = floor(b·16)/16, +0.5 texel offsets, lerp. 6. **alpha = Rec.601 luma** (0.299, 0.587, 0.114).
Our previous probe added raw bloom after the LUT with alpha=1 → explains the brighter, cooler sky. Probe rewritten to this order.

**VERIFIED (human 2026-10-03, F10 cliff A/B):** rewritten grade (Fox `Tonemap_ps` order) is **indistinguishable** from vanilla. Fidelity baseline for all colour work on `47d41359f6b415ce`.

**VERIFIED (disassembly, `analysis/raw/mgsvcs_asm_*.txt`, local only): Fox post family names.**

| PS hash | Fox source | Inputs | What it does |
|---|---|---|---|
| `b15e58ec5fa56a43` | `Tonemap_Lum_ps` | inImage | `lum = max(a²·32, dot(rgb, Rec.709))`, floor 0.001 |
| `5d21d2f1771b061c` | `Tonemap_Lum_Lacc_ps` | inImage, inDepth | Rec.709 luma; depth == 0 (sky, reversed-Z) → constant `cb5[11].x`, so sky is masked out of the exposure average |
| `e0d3afb9baf01d49` | `TonemapBrightpass_ps` | inImage | `L = max(a²·32, luma)`; weight = `dot(cb5[9], (L, L², L³, L⁴))` (each capped at 32) × rgb: bloom threshold curve |
| `d7b5cd79981997b1` | `Tonemap_1DLUT_ps` | inImage, inColorLUT, inBloom | Grade variant with a 1D LUT (not read yet) |
| `b728ad3ba40157d9` | `Fxaa.hlsl` | g_Image | FXAA (the reason grade writes alpha = luma) |

**LIKELY:** the lit scene image's **alpha stores HDR luminance**, encoded `alpha = sqrt(L / 32)` (range 0..32, 8-bit). Fox's exposure and bright-pass read it back as `a²·32`. Which texture they read (2146 vs 2149) is not yet tied to an EID. If true, highlights clipped to 255 in RGB still carry their real brightness in alpha → partial highlight recovery is possible after the combine (AGENTS §4.3 option B, with ~4 % luminance steps near L=1 and ~1 % near L=16).
The 10 other dumps are `Sky_*` atmosphere precompute (Bruneton-style transmittance/inscatter), caught by an over-broad name scan; the dumper now matches combine permutations by `inAlbedo` + `inLightDiffuse` bindings instead. `b94d5406d4afc98b` was not dumped (cap hit).

**VERIFIED (human 2026-10-03, F10 valley A/B):** grade v1 (contrast 1.05, saturation 1.10, dither) "looks good, very subtle differences." No artefacts reported.

**VERIFIED (disassembly, 9 lighting-combine permutations, matched by `inAlbedo` + `inLightDiffuse`):** the tonemap lives at the end of the combine, and the curve depends on the permutation.

| PS hash | Fox source | Tail of shader |
|---|---|---|
| `0c1f34f2e5bc32bd` | `DeferredRenderingTone_ps` | **no curve**: writes linear rgb |
| `9ce87aebefc479b5` | `DeferredRendering_ps` | (not read; same size as Tone) |
| `5a478190c272f1f5` / `e7ca08e6325673d2` | `…Tone_GVFog` / `…_VolFog` | fog variants |
| `16808f7ca014e722` / `4d43dad1ae9cbf68` | `DeferredRenderingFilmic[_VolFog]_ps` | **Hable / Uncharted 2 filmic**: `F(x) = ((x(ax+cb)+de)/(x(ax+b)+df)) − e/f`, out = `F(x)/F(W)`; a–f, W from `cb5[10..11]` |
| `76a4e45a9da774f9` | `DR_VolFog_TppTonemap_MD_ps` | **TppTonemap**: per channel, `x ≤ T → x`; else `T + b − 1/(a·(x − T + b))` (linear then hyperbolic shoulder; continuous when a = 1/b²; asymptote T + b). Params `cb4[0].xyz` = (a, T, b). Adds `inMesh` 8×8 noise (±0.5/128): Fox already dithers here. |
| `d7138b85de8a18b7` / `ecc2ed5838132f1a` | `DR_TonemapRainFilter[_NoIR]_ps` | rain/wet variants: TppTonemap + a rain sheen term (read 2026-10-17, Lighting > "Rain combine and distant sun in full") |

All read variants write **alpha = sqrt(L / 32)**, L = Rec.709 luminance **before** the curve. This confirms the alpha-HDR-luminance encoding at the source (previously LIKELY). The combine writes no gamma on rgb; the grade's `image²` is then **LIKELY** an approximate decode of an sRGB-view write (2146 has dual UNORM/SRGB views).
**Open:** field-frame combine `b94d5406d4afc98b` was not created in this session, so which curve runs in normal free-roam is **unknown**. Curve constants are cbuffer values, not baked in.

**VERIFIED (combine census, `mgsvcs_core.log`, free roam):** `b94d5406d4afc98b` (`DR_VolFog_TppTonemap_ps`) is bound once per frame (≈300 per 5 s at 60 fps) in all 140 windows; `9ce87aebefc479b5` and `d7138b85de8a18b7` in 5 windows each. Bindings: albedo t8, diffuse t9, specular t10, depth t11 (point clamp), fog atlas t12 (linear clamp), AO t13; cbuffers b0 cPSSystem, b2 cPSScene (`[21]` projectionParam, `[25].xy` fog), b4 cPSMaterial (`[0].xyz` = TppTonemap a, T, b). Input signature SV_Position + TEXCOORD0 (clip xy). No dither noise in this permutation (unlike `_MD`).

**VERIFIED (human 2026-10-04, F5 A/B; log `smaa compiled (3 passes)`, `smaa targets 2560x1440`, `smaa replaced fxaa draw`):** SMAA 1x in place of Fox FXAA works ("It worked"); F5 toggled 14×, no crash.

**Bug (log 2026-10-04):** first tonemap build never loaded our shader: `tonemap hlsl missing (mgsvcs_shaders<BS>94d5…)`. The C path had a single backslash before b, which C reads as the backspace escape, instead of a double backslash. So F11 switched Fox ↔ Fox and the "no difference" result says nothing about fidelity. Fixed; tonemap fidelity is still **untested**.

**VERIFIED (human 2026-10-04 + log `tonemap combine compiled (+debug view)`, `tonemap bind-time swap active`, F11 cycled 0/1/2):** our `b94d5406d4afc98b` copy with `hue = 0` looks identical to Fox. Fidelity gate for ADR-0025 step 1 passed.

**VERIFIED (human 2026-10-04, tonemap debug view, Angola field, 3 screenshots 2000×1125 = 0.78× of 2560×1440):** Fox TppTonemap params, measured from the bar readout (tick at 1.0 = 199 px, ±1 px ≈ ±0.01):

| Param | Bar | Value |
|---|---|---|
| T (end of linear part) | white 119 px | **≈ 0.60** |
| T + b (asymptote) | yellow 210 px | **≈ 1.05** → b ≈ 0.45 |
| a·b² (smooth join) | green 198 px | **≈ 1.0** → shoulder joins the line smoothly (a ≈ 4.9) |

Output reaches 1.0 only for HDR input x ≈ 4.2 (`T + b − b²/(x − T + b) = 1`). In daylight free roam almost the whole frame stays in the linear part: magenta (on shoulder) only on small highlights (launcher top, specular spots), no cyan seen. So a different shoulder changes little on screen.

**VERIFIED (human observation, same session):** the readout panel survives on ground and trees but is overwritten wherever sky is behind it, including around tree silhouettes. **The sky is drawn by a later pass, after the combine**, only on far-depth pixels. The white/clipped sky is therefore not caused by TppTonemap (previously HYPOTHESIS). Sky shader not identified yet.

## Lighting (Phase 5 recon, human run 2026-10-04, `mgsvcs_core.log` + 98 dumps in `analysis/raw/`)

**VERIFIED (watch census, 59 × 5 s windows, Angola day + interior):** lighting is classic per-light deferred, not tiled compute.

| PS | Fox source | Runs | Role |
|---|---|---|---|
| `94ebfbaef8847e35` | `SunLight_DL_CS_ES_ps` | 1/frame in 39 windows | Sun + cascaded shadow + cloud shadow + sky reflection (ES = env specular) |
| `88bb7688e2536007` | `SunLight_DL_CS_ps` | 1/frame in 21 windows | Same without sky reflection (env specular code absent; shadow code identical) |
| `226e94c143753ba4` / `9cc3e1a202c8a662` | `SSLighting2_Point_ps` / `SSLighting2_Spot_ps` | per light, interiors/night | Local lights (light volumes) |
| `5d24a5d512d7ed88` | `AmbientObscuranceSSAO_ps` | 1/frame | SSAO (our GTAO replaces it) |
| `b94d5406d4afc98b` | `DR_VolFog_TppTonemap_ps` | 1/frame | Combine (ours) |

`SubSurfaceScattering_ps` exists (G-buffer reader) but was **never bound** in this run (day, interior, one cutscene per human plan). No compute shader matched any lighting role.

**VERIFIED (disassembly `SunLight_DL_CS_ES_ps`, 539 instr, debug names):** inputs t0 `g_NormalTexture` (view-space normal), t1 `g_SpecularTexture`, t2 depth, t3 `g_ShadowTexture` (comparison sampler s15), t4 `g_CloudTexture`, t8 `g_lut2` (3D), t9 `g_lut1` (2D), t10 `g_MaterialTexture`, t12 `g_RandomTexture`, t15 `g_SkyReflectTexture`; cbuffers cPSScene b2, cPSLight b3 (176 B), cPSObject b5. Sun direction = `cPSLight[0].xyz` (`outLightDir`), colour = `cPSLight[1] × cPSScene[23].z` (exposure). Shadow: 4-way cascade pick (`areaJudg1..3`), 2×2 dithered comparison taps (`ditherOffset2x2`, `TFetch2DProjCmp`), distance fade → `outShadow`, × `cloudMask` (cloud shadows already exist), → `outShadowRate = max(shadow, cPSLight[7].x)`. Specular: LUT-driven power (`lookupSpecularPower`), half-vector terms (LN, HN, LH), Fresnel with `F0 = max(spec, cPSLight[2].z)`. Outputs: **o0 = sun diffuse only** (`shadowRate × N·L × colour`), **o1 = sun specular + sky reflection** (sky part scaled by `max(shadow, cPSLight[2].x) × cPSLight[2].y`). Ambient diffuse is **not** in this pass (source still unknown).

**VERIFIED (log 2026-10-04, first contact-shadow run):** Fox draws the sun as `Draw(3)` (fullscreen triangle), **additive** blend on both light buffers (ONE + ONE, ADD), depth test on (GREATER_EQUAL, no write), **stencil on, ref 10**. Light buffers are `R16G16B16A16_FLOAT` (fmt 10) at 2560×1440. Redirect itself works: beyond the 50 m fade the sun was unchanged.

**Bug (human 2026-10-04, F4 A/B):** with ours on, all sun light within ~50 m vanished (ray reported "blocked" everywhere). Fox's code confirms `L` points toward the sun (`H = normalize(V + L)`) and the decoded projection gives positive forward view depth, so the suspect is our clip-space y convention vs Fox's (we rebuilt clip from SV_Position). **Fix (HYPOTHESIS until tested):** take clip and texcoord from Fox's own VS outputs (TEXCOORD0/1, as the sun PS does) and map clip→texcoord with screen derivatives.

**Human 2026-10-04 (contact shadows v2, Fox VS clip/texcoord):** same failure: all sun light gone within the 50 m fade, distant sun normal. So the clip-y convention was **not** the cause. Remaining suspect (HYPOTHESIS): Fox's light/normal view space differs from the space its projection matrix consumes by an axis flip. Evidence for a non-standard space: decoded projection has **negative x scale** (−1.75) and w = +z (FINDINGS camera rows). A y flip would send every ray into the ground, matching the screenshots. Test built: axis diagnostic (G-buffer normal vs depth-rebuilt normal, per axis).

**Human 2026-10-04 (Bend build):** ours, mask view and axis diagnostic all looked **identical** (near sun light gone), only Fox looked right. The mask (red) and axis (bright colours) views draw regardless of any shadow maths, so **our composite draw never reached the light buffers** in any build; the shadow maths was never visible. Earlier axis-flip theory: withdrawn (untested, irrelevant to this failure).
**HYPOTHESIS (root cause, fix built):** Fox's sun depth-stencil state tests **and writes** stencil (ref 10). The redirect drew the sun twice with Fox's DSV bound; the first draw (into our temporaries) changed stencil, so the second (ours, into Fox's buffers) failed the stencil test everywhere. The distant sun survived because it is drawn by another pass (`SSLighting2_Sun_LargestCascade_ps`, **LIKELY**), split from the near pass by Fox's depth test (GREATER_EQUAL on the fullscreen triangle) — the ~50 m boundary was that split, not our fade. SMAA uses the same redirect idea without a DSV, which is why it worked. Fix: first draw has no DSV bound; Fox's depth/stencil applies once, on our draw. Log now records stencil ops to confirm.

**CORRECTED 2026-10-17 (recon R4, "Rain combine and distant sun in full" below):** the distant sun is `SunLight_DL_ES_ps` `ed19abbea3709f3e` (rain: `SunLight_DL_ps` `5be2263f291b5ed3`), not `SSLighting2_Sun_LargestCascade_ps`, and the near / far split is a stencil partition set by a cascade volume box, not the depth test (both sun triangles are at z = 1 and pass it everywhere). The stencil root cause above still holds.

**VERIFIED (log 2026-10-04, `sun draw` line):** Fox's sun depth-stencil state: stencil func **EQUAL**, ref 10, read mask 0x0a, write mask 0x08, pass/fail/depth-fail ops all **ZERO**. Each sun draw clears bit 3 on every tested pixel, so a second draw with the same state fails everywhere. Root cause of contact-shadow builds v1–v3 confirmed; fix (first draw without DSV) **VERIFIED** by human: our composite now draws (mask/axis views visible).

**WITHDRAWN (human 2026-10-04):** the "x and z negated" reading of the axis diagnostic was wrong. The diagnostic wrote its colours into the diffuse light buffer, which the combine multiplies by albedo (and fog), so "white" showed as orange/beige and was misread. `light_axis = -1 1 -1` made it worse (looking down: everything shadowed; shadows on the wrong side). **LIKELY instead:** Fox's sun PS forms `H = normalize(-E + L)` with `E` from the same depth reconstruction we use, so the light direction and the reconstructed position share one space → `light_axis = 1 1 1`. Lesson: debug views must be drawn after lighting/grading (now: raw mask in SMAA's last pass).

**VERIFIED (human 2026-10-04, raw-mask view in SMAA's last pass, Angola, `light_axis 1 1 1`):** Bend contact shadows work: shadows fall away from the sun (same direction as Snake's shadow-map shadow), dark at contact points, bush interiors, under gear; open ground white. Human: "Looks much better", but grass shadows should be lighter (thin, translucent). Minor: small black wedges behind pebbles and at rock/tree silhouettes in the mask (barely visible in the lit image).
Change: receiver translucency from Fox's G-buffer (`g_SpecularTexture.w`, `outTranslucent` in the sun PS) scales shadow strength (`foliage = 0.35`). The mask view now shows the **applied** darkness (composite writes 1 − shadow to a third target with a plain-write blend for that slot).

**VERIFIED (human 2026-10-04):** foliage translucency scaling (`foliage = 0.35`) "works great". Next question from human: draw distance. Our fade was 30→50 m; raised to 80→120 m. Unknown: how far Fox's redirected sun pass reaches (far terrain stays sunlit through another path); mask view now tints uncovered pixels blue.

**VERIFIED (human 2026-10-04, GI v1, Angola bridge + canyon; log `gi compiled`, `gi targets 1280x720`, `gi ran`):** GI runs every frame but adds almost nothing at `intensity = 1` (indirect-only view near black even at x8 display gain; faint orange near sunlit rocks).
**VERIFIED (same session, F3 normal-check view in SMAA's last pass, untinted):** converted G-buffer normals agree with depth-rebuilt normals in GI space: ground green (y agrees, x/z undecided grey), camera-facing walls magenta/white (z agrees), side-facing rock red (x agrees); no channel at black on large surfaces. So the 180°-about-z conversion is right; the problem was magnitude, not orientation.
Change: intensity applied inside `ssilvb_cs` (indirect view = light actually added), default 1 → 6 (SSRT3 default 10).

**VERIFIED (human 2026-10-04, GI live in menu, Angola outpost, strength 6, radius 5, steps 20, 4 directions, ao_indirect_only 1; screenshot diff off→on):** GI works including colour bleed (bounce view: red on the crate face and Snake's left side next to the red barrel). But the on/off difference was dominated by `ao_indirect_only`: mean +13 levels on **sunlit** ground/pebbles/bushes vs less in shade (chair/table/Snake shadows) = Fox's AO removed from direct sun, not bounce. Human read it as "GI not working, shadows gone". Warm sand bounce is broad and masks the barrel's local red at strength 6. Change: `ao_indirect_only` default 0 so GI on/off is a clean A/B; the AO option is judged separately.

**Human 2026-10-04:** red bleed clear in the bounce-only view but not in the normal image. Cause: the view was misleading (our bug): raw bounce irradiance x4 display gain in SMAA's last pass, without albedo, AO, fog, tonemap or grade. Fixed: the bounce-only view is now rendered by the combine copy itself (`AO * gi * albedo`, fog attenuation, Fox tonemap, grade) = exactly what GI adds. Added `saturation` (bounce colour at equal luminance, 1 = physical) for visible colour bleed as an art choice. Normal check stays in SMAA's last pass.

**Phase 5 gate (human 2026-10-04: "works, not perfect, move on"; log of that session):** ~11 min, 130 census windows, every GI state used incl. Validate (3×), **0** `failed`/`disabled` lines. Lighting combine `b94d5406d4afc98b` (ours) bound in **all 130** windows; `DeferredRendering_ps` and `DR_TonemapRainFilter_ps` once each (loading). No NaN/Inf reported. Night/interior coverage is the human's report only (not separately evidenced in the log); if a night/indoor scene ever shows no GI/contact-shadow change, suspect another combine permutation first.

**Computed (offline, 2026-10-04):** GT/Uchimura curve with published defaults (P 1, a 1, m 0.22, l 0.4, c 1.33, b 0) vs Fox TppTonemap (T 0.60, max 1.05): equal in mid-tones (0.18→0.179/0.180, 0.5→0.500/0.500, 0.8→0.736/0.738); toe darker (0.05→0.033 vs 0.050); upper highlights brighter (1.5→0.941 vs 0.900, 2.0→0.980 vs 0.941); monotonic. Built as a live option (`[tonemap] curve`), default Fox. Scene only: Fox's sky pass is drawn later (Phase 6.2).

**VERIFIED (human 2026-10-05):** GT tone curve "was a big improvement" over Fox's. Made the default (`curve = 1`, published parameters).

**Parked (human 2026-10-03):** quality bloom (convolution-only) “doesn’t look good.” ADR-0021. Vanilla bloom stays. Next is grade skip-LUT on `47d41359f6b415ce`.

**VERIFIED (human 2026-10-02, `mgsvcs_core.log`):** `[ao] probe=1` ran. Lines `ao probe=1 (replace 5d24a5d512d7ed88)` and `ao probe replaced 5d24a5d512d7ed88`. Hash match at CreatePixelShader works on the field shader.

**VERIFIED (human 2026-10-02, first create-time probe):** constant RG **1,1** on generate only was too subtle to see. Log still proved the hash match (`ao probe replaced 5d24a5d512d7ed88`).

**VERIFIED (human 2026-10-02, louder bind-time probe + F8):** zeros on generate PS `5d24a5d512d7ed88` **and** upsample CS `627c7dcb7f702d48`. Field screenshots: probe **on** = terrain/Snake/horse nearly black, sky + HUD still lit; probe **off** = normal night. Log (`mgsvcs_core.log` lines 68–75): `ao generate captured`, `ao upsample captured`, `ao ps bind-time swap active`, `ao cs bind-time swap active`, then `ao live=0/1` four times.

**Occlusion polarity (VERIFIED by that A/B):** writing **0** into AO/occlusion is treated as fully occluded (lighting gated off). The old **1,1** generate probe was close to “fully lit / no extra dirt,” which is why it looked like vanilla. Sky does not use the same multiply (stays visible).

**AO algorithm (ADR-0014):** spatial GTAO in generate `5d24a5d512d7ed88`; Fox blur+upsample kept.

**VERIFIED (human 2026-10-03, day field, F8):** GTAO generate compiled. Reflection: `inDepthBuffer` t0, `inNormalBuffer` t1, `inReflectTex` t2. Live toggle works. First look: extra contact in rock joints vs vanilla, grainy. Evidence: `mgsvcs_core.log` lines 78–95; shots 10:33:30 vs 10:33:33.

**VERIFIED (human 2026-10-03, after noise-rotate deploy):** second session `ao gtao generate compiled` (log ~249). Pair 10:44:06 vs 10:44:16, same pose: GTAO darkens cliff strata and bush volume vs flatter vanilla; sun shadow and sky unchanged. Human: “I think GTAO is working.” Not claimed better than Extra High SSAO — only that the pass is live and A/B-able.

### Ambient source + sun shadow system (Phase 5b recon, 2026-10-06, `tools/rdc_find_ambient.py`, captures `phase2a_field_exhigh` night + `water_River_africa` day)

**VERIFIED (`analysis/frames/rdc_ambient_*.txt`, asm dumps `analysis/raw/asm_phase2a_field_exhigh_<eid>.txt`):** everything the combine reads as `inLightDiffuse` / `inLightSpecular` (res 2192 / 2195, RGBA16F) is written in this order each frame:

| Step | EID (night field) | Shader (Fox source name) | What it does |
|---|---|---|---|
| clear | 8693, 8696 | – | both light buffers cleared |
| ambient probes | 8941…9123 (8 pairs) | `Stencil_Dummy_ps` `27d495d68ff52a38` + **`SSLighting2_SH_MultiBlend_ps` `fae7df54884b6754`** | one box volume per pair (36 indices, VS `SSLighting2_SH_MultiBlend_vs`), additive (SrcAlpha = DstAlpha), into the **half-res** buffer 2215 (960×540 RGBA16F). Reads normal, depth, `g_sphericalMaps` (res 1624, 128×512 RGBA16F = spherical-harmonic probe atlas), 4×4 RG16F table, cPSScene/cPSObject/cPSMaterial/PsWork. The Africa day capture has one pair only |
| sky ambient | 9201 | **`SSLighting2_SH_SkyLight_Encode_ps` `0e9ee951836c5a19`** (fullscreen) | reads normal, `g_shMaskTex` (2210, 960×540), `g_sphericalMaps`, `inDiffuseAccBuf` (2477 = copy of the probe sum made at 9184) → 2215 |
| upsample | 9221 | **`BilateralUpscale2x2_ps` `21753ba508632260`** (fullscreen, blend off) | 2215 (+ full-res depth, weight table) → **both** full-res light buffers (overwrites the clear) |
| local light stencil | 13194, 13211 | `SSLighting2_Stencil_ps` `23acf2fe6df577f3` | writes 0 (stencil marking only) |
| **sun** | 13203 | `SunLight_DL_CS_ES_ps` `94ebfbaef8847e35` | additive into both buffers |
| distant sun | 13219 | `SunLight_DL_ES_ps` `ed19abbea3709f3e` (VS `SunLight_DL_ES_vs`) | additive, same buffers; every non-sky pixel outside the cascade volume box (**VERIFIED** 2026-10-17 by stencil, see "Rain combine and distant sun in full") |
| combine | 13288 | `DR_VolFog_TppTonemap_ps` | reads the two buffers |

So Fox's "GI" is **baked spherical-harmonic light probes** (authored volumes blended at half resolution) plus a sky SH term, upsampled bilaterally. It has no dynamic occlusion and no bounce from what is on screen, which is why our screen-space GI adds something. Interception points for a replacement: the 9221 upsample draw (writes the whole ambient into the light buffers before the sun) or post-processing 2215. **HYPOTHESIS:** the SkyLight_Encode term can be re-driven from our own sky model (Phase 6). Not yet read in full: the SH evaluation in `fae7df…` / `0e9ee9…` (asm dumped).

**VERIFIED (disassembly, 2026-10-10):** `0e9ee951836c5a19` in full (`analysis/raw/asm_phase2a_field_exhigh_9201.txt`). Input signature TEXCOORD0, TEXCOORD1, SV_Position; only TEXCOORD1.xyw used: `uv = v1.xy / v1.w`. Normal sampled (point wrap) at `uv + m_localParam[1].xy` (cPSObject b5, +144 = m_localParam[0]), decoded like the G-buffer (`nz = 2z² - 1`), then an equal-area map: `r = sqrt(0.5 + 0.5 nz)`, `d = normalize(n.xy)` (or (1,0)), `uvSph = (-d r 0.40625 + 0.5) x m_localParam[0].zw`, `sky = g_sphericalMaps(uvSph)` (linear wrap). `acc = inDiffuseAccBuf(uv)`, `w = saturate(acc.a)`, `mask = 1 - g_shMaskTex(uv).x`. Output `mask x (sky + (1 - w)(acc.rgb - sky))`, alpha 1. So the sky term is a live irradiance map, not SH coefficients; the probes only fill the `(1 - w)` part.

**VERIFIED (cPSScene bound at the sun draw, both captures; `water_ocean_mb_combine` exported draw):** the sun PS shadow code decoded line by line from the 539-instruction disassembly. cPSScene rows 12..14 = `m_shadowProjection` (view-space position → cascade-0 clip xyz; the three rows are an orthogonal basis scaled by one factor, |row| = 0.152 in the night capture, i.e. cascade 0 spans 13.2 m); rows 16..19: cascade k (1..3) = cascade 0 × scale `w_k` + offset, offset/scale in columns x/y/z of rows 16..18 / row 19 (night: w = 0.446 / 0.237 / 0.136, i.e. 29.5 / 55.6 / 96.7 m across), `[16].w` = shadow depth scale, `[19].w` = cascade-blend flag (1: the cascade-edge test is randomised with the 32×32 noise `t12`), `[29].x` = atlas resolution 8192 (`[29].y` 4096 per cascade). Stored depth = `shadowDepth × (z + 1)`; **larger stored depth = nearer the sun** (a texel blocks when stored > receiver). Atlas: 2×2 quadrants, level 0 top-left, 1 top-right, 2 bottom-left, 3 bottom-right; uv = (0.5 + 0.5·clip.x, 1 − (0.5 + 0.5·clip.y)) × 0.5 + quadrant. Filter: four comparison taps (each a hardware 2×2 PCF) at ±0.375..0.625 texel, the sign pattern alternating per pixel (2×2 dither), lit = (1 − mean)². Range fade: sphere centred 54.9 m ahead (`cb3[8].x`), radius 33.3 m (`[8].y`), fading out over 15 m (`cb3[6].x`); then `× cloudMask` (cloud texture `cb5[9..10]` projection, `[12].zw` threshold / density) and `× fadePower²` (`cb5[11]`). Sun disc radius `cb3[1].w = 0.0436` (Fox's art value, about 9× a real sun) is what Fox uses for specular.

**VERIFIED (tests/emu/sun_emu.cpp, `water_ocean_mb_combine`, 2560×1440, RTX 4060):** `src/shaders/custom/sun_light_ps.hlsl` (our copy of the ES variant, mode 0) vs Fox's own DXBC on the same exported draw: on the 2.70 M geometry channels the mean absolute difference is 1.4e-6, 12 channels differ by more than 1 % (the cascade-blend noise), 0 non-finite. Sky pixels differ only because the replay has no depth test (never drawn in-game). Cost on the same frame: Fox 0.33 ms, ours in soft mode 1.4 ms for all 3.7 M pixels (in-game the sky is culled).

### Local lights already have shadow maps for some lights (Phase 5b recon 2026-10-08, captures `light_lantern_table_night`, `light_campfire_night`, tool `rdc_find_ambient.py` + asm dumps)

**VERIFIED (lantern-table night capture, 1920x1080, EIDs in `analysis/frames/rdc_ambient_light_lantern_table_night.txt`, `rdc_usage_lantern_res254/2229.txt`):** after the ambient (EID 4011) and before the sun (12538) Fox draws its local lights additively into the same two light buffers, one volume mesh per light (stencil pre-pass + light draw per light, two draws per light):

| PS | Fox source | Volume | `t3 g_ShadowTexture` |
|---|---|---|---|
| `ba4c81e1f2d4e250` (VS `124e29ce…`) | point/spot without shadow | 36-index box | **none**: a 4x4 dummy texture. Drawn twice = 2 lights in this frame |
| `fd5e07cb10796392` (VS `e0349b83…`) | `Lighting_Spot_NA_ps` (spot with shadow) | 90-index cone | **1024x1024 D24S8** shadow map (res 254), cleared at EID 4087 and filled by **279 DrawIndexed** (the caster pass) just before the light |
| `226e94c143753ba4` (VS `fa1ba70c…`) | `SSLighting2_Point_ps` (point with shadow) | 36-index box | **2048x1024 D24S8** shadow map (res 2229), cleared at EID 6946, **51 DrawIndexed** casters |

So Fox *does* render per-light shadow maps (spot 1024², point 2048x1024 atlas), but only for some lights per frame (1 spot + 1 point here, the other two lights used the unshadowed variant): a per-frame shadow budget, chosen by the engine, not a missing feature. The campfire capture shows the same shader set (`fd5e07…`, `226e94…`, no `ba4c81…`). **HYPOTHESIS:** the choice is a per-light "casts shadow" flag plus a count limit set by game data / settings; not yet found where.

**Where the local-shadow budget lives (route 1 recon 2026-10-08, static reading of `mgsvtpp_offline.exe` 1.0.15.4, strings + rip-relative references, no disassembler):**
- The engine has the budget by name: plugin `GrPluginLocalLight` with `ShadowCastingStaticLocalLightMaxCount`, `ShadowCastingDynamicLocalLightMaxCount`, `DrawLocalLightMaxCount`, `LocalLightLodLevelBias`, `LocalLightLodMinLevel` (strings at file 0x20ffd20..), the job `LocalLightShadowSelectJob`, buckets `SHADOW_POINT_LIGHTS` / `SHADOW_SPOT_LIGHTS` / `NOSHADOW_POINT_LIGHTS` / `NOSHADOW_SPOT_LIGHTS` and shader names `SSLighting2_{Point,Spot}_NoShadow`, shadow map targets `POINT_LIGHT_SHADOWMAP` / `SPOT_LIGHT_SHADOWMAP`, and `DirectionalLightShadowResolution` / `SpotLightLightShadowResolution` / `PointLightLightShadowResolution`.
- **VERIFIED (bytes at RVA 0xa23b10):** the Lua binding `GrTools.SetEnableShadowedLightLimit` is a stub (`mov eax,1; ret`) on PC: calling it from Lua changes nothing.
- **VERIFIED (code at RVA 0x20bc00, entered with this = rcx, lua_State = rdx):** the budget is read from a Lua **array of tables** (loop with an index counter), each table holding the five numbers above; each entry is six consecutive floats `{static, dynamic, draw, lodBias, lodMin, ?}` (loaded and stored with `movss [entry+0..0x14]`). So the budget is data (a list of presets, probably one per graphics level), parsed once from the game's Lua at start-up.
- **HYPOTHESIS:** raising the budget = overwrite the first two floats (static / dynamic max counts) of the preset the game selects, after this parse. Needs the entry array's address: hook the parser (14-byte position-independent prologue, so a clean detour is possible) and log `this` once to find the array and the shipped values before changing anything.

**VERIFIED (log of 2026-10-08, parser call at start-up; `this` = fixed object at exe base + 0x2B78570):** the presets are a doubly linked list whose sentinel is `this+0x38`; each node (0x40 apart, heap) holds at +0x10 the ints `{static max, dynamic max, draw count}` then floats `{lod bias, lod min, ?}`. Six nodes: `{12, 4, 512, -0.5, 0, 200.0}` (the highest, **LIKELY** the active one at max settings) and five with `{4 or 2, 2, 64, 0, 0, 0}`. Active node not yet identified. The lantern frame had only 2 shadowed lights, below even the lowest static (2) / dynamic (2) numbers, so **the unshadowed lights are most likely excluded by a per-light flag, not by the count** (HYPOTHESIS; the test build raises the counts to find out).

**CORRECTION (same day):** the CrashDumps of the black-screen and stuck sessions are `mgsvtpp.exe` (the Steam exe, launched because the instructions said 'through Steam'), the working ones `mgsvtpp_offline.exe`. The black screen is therefore **not shown to come from the override**; it must be retested in the offline exe. Original note: with `static_max = 24`, `dynamic_max = 12` the game went black after the initial loads (effects on or off). The log shows the override applied to all six presets and 60 FPS draws continuing, so the engine itself broke: **LIKELY** its shadow-map pools and job arrays are sized from the shipped counts at start-up, so raising only the count writes past them. Raising the budget by overwriting the counts is therefore not safe; budget raising would also need the pool sizes (not found).

**Budget test result (human 2026-10-08, offline of RenderDoc, normal launch, static 16 / dynamic 6 applied to all six presets, log `local lights budget set on 6 preset(s)`):** no extra light cast a shadow (only the campfire, which already did). The per-frame draw counts confirm it: the shadowed spot shader (`fd5e07cb…`) and point shader (`226e94c1…`) each ran once per frame (300 per 5 s at 60 FPS) with the raised counts. **VERIFIED:** the preset counts are not what limits shadowed local lights; the limit is the number of shadow-map slots (one 1024x1024 spot map, one 2048x1024 point map in the lantern capture) or a per-light flag. Raising the counts is a dead end; the override stays in the plugin but off (`[local_lights] static_max/dynamic_max = 0`).

**VERIFIED (sky scans `sky_sun_clear_day`, `sky_twilight_africa`, `sky_overcast_day`):** the sky draw list is the same in clear, twilight and overcast frames: `Sky_Draw_TppBaked` `050f9005…` first after the combine, then the cloud layers (`7e8e97ce…` constant sky clouds in day / overcast; stars only at night), so the sky model is one pipeline for all weather and the weather lives in the textures and constants it reads.

### Rain combine and distant sun in full (recon R3 / R4, 2026-10-17; details `analysis/rain_combine_distant_sun_recon.md`)

Captures `rain_africa` (EIDs 67-147, 11356, 19306-19323, 19400), `phase2a_field_exhigh` (night, 13194-13219), `water_River_africa` (day, 19278-19303). Dumps in `analysis/raw/` (`mgsvcs_asm_d7138b85de8a18b7.txt`, `asm_*_fxc.txt`, `rdc_recon_*.txt`, `rdc_trace_rain_africa_cap.txt`).

- **VERIFIED (disassembly with Fox's debug names + live state at 19400):** `DR_TonemapRainFilter_ps` `d7138b85de8a18b7` = the normal combine (same uv, depth, AO, VolFog atlas, alpha = sqrt(L/32), TppTonemap with the clear-weather constants a 4.866 / T 0.6 / b 0.4533) **plus one term, added after the AO multiply and before the fog**: `rain = saturate(saturate(ref² × 0.65 × 0.1649) × ((1 - |V·N|)² + 0.25) × wet × AO)`. `ref` = cube `t1` at `reflect(V, N)`, bias -2, blended toward the cube's alpha by `t0.y × saturate(N.y)`; `t0` "inFloorNormalMap" is tiled by world XZ (1.54 m) and **only its green channel is read** (the normal is not perturbed). `wet` = distance fade (0 → 1 over 0-5 m, 1 → 0 over 30-170 m) × facing (1 for N.y ≥ 0, 0 below N.y = -3/7) × RT2.y (specular map) × shelter. Extra inputs t0 (256² BC1), t1 (64² cube BC3), t2 shelter map, t3 G-buffer RT2, t4 G-buffer normal; b4 `cPSMaterial` 8 rows. RT0 = 2146 with an sRGB view; blend, depth and stencil off. `_NoIR` `ecc2ed5838132f1a` = the same without t2 (shelter = 1).
- **VERIFIED:** no slot collision with our combine extras (t14-t25, b5, b9, b11-b13, s12). Fox leaves t14 (res 2186), t15 (res 119) and b5 bound at the rain draw.
- **VERIFIED (trace):** `inViewportCaptureMap` (res 24261, 512² BGRA8) is a **shelter map, not a scene depth capture**. The scene buffer's 512² corner is filled white (EIDs 67, 74, `Draw2D_ps`), CPU-projected blocker quads are drawn into it (EID 94, `TppRainFilterDepthCapture_ps` `0793e7bd735f7a03`: one textured quad in this frame, write mask B + A), and it is copied out (EID 147, `CopyRenderBuffer_ps`). Encoding: a 66.7 m square around the camera; height `1 - (eye.y + 35 - y) / 50` in R / B, rain transmittance in G / A (two layers). Readers: the rain combine, Fox's fog atlas pass (`VolFog_TppVolFog_ps`, `inInterruptTexture`), the rain streaks (`Primitive_TppFxRain_Boost_ps` t4) and the wetness pass below.
- **VERIFIED:** a **G-buffer wetness pass** runs in rain before lighting: EID 11356, `TppRainFilterGBufferMaterial_ps` `aab6c6a9484922f0`, rewrites albedo 2177 and RT2 2183. With `wet = saturate(z / 5) × shelter`, roughness above 0.2 is pulled toward `0.2 + 0.4375 (x - 0.2)` and albedo is multiplied by `lerp(1, m[0].x, wet)` (m[0].x = 1 in this frame: no darkening).
- **VERIFIED (states + stencil histograms, night / day / rain):** Fox's sun is four draws. A **cascade volume box** with CPU clip-space corners (`SSLighting2_Stencil_ps` `23acf2fe6df577f3`, 36 indices; depth GREATER_EQUAL, stencil depth-fail REPLACE bits 1 + 3) marks pixels in front of its back faces; the cascaded pass (`94ebfbae…`, rain `88bb7688…`) runs there (stencil EQUAL 10, mask 0x0a) and zeroes bit 3 everywhere; a far-plane triangle (same stencil PS) marks every other non-sky pixel; the distant pass runs there. Both sun triangles sit at z = 1, so the depth test passes everywhere. Hard edge, no blend band: cascaded pixels reach 111.7 / 108.4 / 106.1 m, distant pixels start at 77.0 / 100.6 / 73.9 m (night / day / rain; the box is not a view-depth plane).
- **VERIFIED (fxc disassembly of the capture's bytecode, debug names):** `SunLight_DL_ES_ps` `ed19abbea3709f3e` = the cascaded pass's BRDF (wrap N·L, LUT specular, sun-disc representative point, sky reflection from t15) with **shadow = 1**: no shadow map, no cloud texture, no random texture, no cPSObject, no fade; it reads cPSLight rows 0-3 only. In rain the distant pass is **`SunLight_DL_ps` `5be2263f291b5ed3`** (the same without the sky reflection; cPSLight rows 0-1); `ed19abbe…` is not drawn in `rain_africa`.

## Depth

**VERIFIED (2026-10-02 Extra High):** DSVs:

| Size | Resource | View |
|---|---|---|
| 1920×1080, 1024×576, and /2 /4 | `R32G8X24_TYPELESS` | `D32_FLOAT_S8X24_UINT` (also `flags=1` read-only depth) |
| 1920×1080, 1024×576 | `R24G8_TYPELESS` | `D24_UNORM_S8_UINT` |
| 8192×8192, 4096×4096, 8192×4096 | `R24G8_TYPELESS` | `D24_UNORM_S8_UINT` |
| 2048×2048 and smaller squares | `R24G8_TYPELESS` | `D24_UNORM_S8_UINT` |

**32-bit float depth exists** (not only a typeless name). 8192² D24 is **LIKELY** Extra High shadow maps (was 2048² before maxing shadows).

**VERIFIED reversed-Z (PickPixel on D32 2162 at EID 13288, `rdc_taa_depth.txt`):** sky/corners depth **0.0**; screen center **0.00024**; lower ground **0.0127**. Far is 0, nearer is larger (still ≪ 1 on this landscape). Conventional Z would put sky near 1. Stencil channel ~2/255 on geometry, 0 on sky.

GetMinMax needs a 3rd argument in RenderDoc 1.46 (not retried). Picks are enough.

Evidence: `analysis/frames/mgsvcs_views_dump.md`.

## Camera matrices

**VERIFIED (our `[dlaa] camera_log`, human 2026-10-03, Angola, 2560×1440):** `cPSScene` (cb2, 480 B) at velocity pass `6c3754e98c3381c0` is uploaded by CPU Map/Unmap and read by our hook. Rows (float4, row-major):

| Row | Value | Meaning |
|---|---|---|
| 0–3 | changes with camera; translation column ~±400 | projection × view (`m_projectionView`) |
| 4–7 | `-1.75 0 0 0 / 0 3.111 0 0 / 0 0 -1.725e-5 0.069 / 0 0 1 0` | projection: x scale 1.75 (sign **negative**), y 3.111 (= 1.75·16/9 → ≈ 60° horizontal FOV), **reversed-Z** depth = 0.069/z − 1.7e-5 |
| 21 | `-0.5714 0.3214 0.069 -1.725e-5` | inverse projection params (1/x scale, 1/y scale, depth decode) |
| 22 | `2560 1440 0.069 4000` | viewport size, near, far (near varied 0.05 → 0.069 between frames) |
| 28 | `0 0 0 0` | offset Nexus 2615 subtracts in reconstruction → Fox applies **no jitter** |

Standing still: rows 0–3 differ only by ~0.3 (idle camera sway). Turning: rows 0–3 change completely. First dump of the session was identity (menu frame).

**LIKELY:** `cPSScene` (480 bytes) on SSAO generate and deferred combine. Contents not dumped (RenderDoc `PipeState.GetConstantBuffer` missing in 1.46). Needed when we implement TAA jitter; not blocking AO/bloom/grade.

**LIKELY (third-party source, Nexus 2615 dev package, `reference/prior_art/mgsv_dlss_2615.md`):** `cPSScene`/`cVSScene` = 30 float4. Regs 0..3 `m_projectionView`, 4..7 `m_projection` (row-major, `dp4(v, cb2[row])`), reg 22.xy = viewport size. Bound at PS/VS **b2**. Not yet read by our own tools.

## Lighting model

**VERIFIED (EID 13288):** deferred combine reads albedo (BGRA 2177), light diffuse + specular (RGBA16 2192/2195), depth, fog atlas, and SSAO, writes LDR 2146. Formula (Blinn-Phong vs GGX) not read yet.

## Light transport vs an offline reference (ADR-0040 Stage 0, 2026-10-10)

Tools: `tools/rdc_export_scene.py` → `ref_scene_build.py` → `ref_prepare.py` → `tests/ref/ref_trace.cpp` → `ref_compare.py` (`ref_run.py` does all; `ref_summary.py` makes the table in `bench_report.md`). Eight vanilla captures (`captures/inbox/`: sky_sun_clear_day, sky_sun_low_day, sky_overcast_day, sky_twilight_africa, materials-frame3483, light_campfire_night, light_camp_lamps_night, phase2a_field_exhigh). The reference traces the frame's own triangles (G-buffer + sun / lamp shadow casters, post-VS, inverse of each draw's cVSScene rows 0..3) with Fox's own G-buffer, sky map, sun and lamp constants. Everything below is in light-buffer units, before albedo / exposure / tonemap.

- **VERIFIED (geometry):** post-VS clip positions x inverse(cVSScene rows 0..3) give world space for G-buffer and shadow draws alike: 0.22 / 0.87 % of on-screen G-buffer vertices lie in front of Fox's depth (3x3 tolerance; the rest are alpha-cut card corners). Some vertex shaders park vertices at clip w ~ 0 (4 grass draws in sky_sun_low_day): unprojected they land at ~1e11 m; must be dropped.
- **VERIFIED (open-sky ambient):** where no probe covers the pixel (`inDiffuseAccBuf.a` = 1, no SH mask), Fox's ambient = its sky irradiance map at the normal: ratio 0.996-0.999 in every scene with open sky. The reference's traced sky over a clear hemisphere matches it to 0.969-0.991 (gate 0.95-1.05) once the map is deconvolved to radiance (order-2 SH; using map / pi as radiance came out 9 % low under overcast).
- **VERIFIED (sun):** sun diffuse = `cPSLight[1].rgb x cPSScene[23].z x N.L x shadow` (`sun_light_ps.hlsl` lightColor); fitting Fox's light buffer gives the same colour to 0.9992-0.9998 in all 8 scenes. `[23].z` is the exposure (7.94e-5 in sky_sun_clear_day; it printed as 1e-4 when rounded).
- **VERIFIED (night = moon through the sun pass):** in the night captures the sun pass runs with a dim blue colour (phase2a_field_exhigh 0.039 / 0.056 / 0.080, light_camp_lamps_night 0.048 / 0.069 / 0.098) and a direction 26 deg up: moonlight is drawn by the sun pass (answers ADR-0040 Stage 3's open question).
- **VERIFIED (lamps):** our ports of the lamp falloffs (SSLighting2 point incl. NoShadow / NoSpec_NoShadow: `d = max(cPSMaterial[7].x, len) + [6].x`, `1/d^2 - d^2 x [6].w`; Lighting_Spot_NA) x `[4].rgb x [23].z x [8].y` x N.L reproduce Fox's lamp light: median 1.001 (camp lamps, 118 k pixels) and 1.002 (campfire, 444 k pixels). Every lamp is drawn twice with identical constants; the first draw adds no light (stencil marking), the second lights. In both night captures the lamps are drawn **before** the sun pass.
- **VERIFIED (Fox gaps, measured):** (1) no sun shadow beyond the shadow cascades: Fox's sun shadow factor is 1.0 on every sunward pixel beyond 150 m (sky_sun_clear_day) while the reference finds 19-35 % of that far terrain shadowed by other terrain; (2) Fox's no-shadow lamps light 7-16 % of the lamp-lit pixels that the reference finds blocked (light through walls / props); (3) ambient on characters and nearby geometry is 1.2-2x the reference (no self-occlusion: Fox's AO is ~1.0 on Snake, median 1.0 within 10 m in sky_sun_clear_day; Snake 2.0x, ground beside him 1.1x); (4) night ambient under probes is ~1.9x the reference (light_campfire_night: open ground red in the ratio map although the reference sees almost the whole sky): Fox's probes lift nights; (5) distant open terrain in daylight is within 0-4 % (clear, overcast, Snake-in-sun): Fox's daytime sky light is physical there.
- **LIKELY:** most Fox G-buffer pixel shaders contain a `discard` (30-45 of 36-51 per capture), so "has discard" does not mean "alpha card" (LOD dither is the HYPOTHESIS). Measured coverage separates them: solid materials 0.87-0.99 of sample points on Fox's depth, grass / leaf cards 0.45-0.76 (e.g. PS `6910aa19d4de79af`, the meadow grass, 0.55).
- **HYPOTHESIS:** Fox's sun shadow map leaves most grass out (low sun over a meadow: the reference shades grass by grass, Fox lights it: sun-shadow agreement 47-64 % in sky_twilight_africa / sky_sun_low_day vs 95-97 % in the night camp scenes).

Reference limits (recorded so numbers are read right): geometry = what the frame drew (no off-frame geometry outside the shadow cascades); albedo of off-screen hits = that draw's mean on-screen albedo or the screen median; diffuse only; card opacity is one measured coverage per material; rays leaving a screen pixel ignore hits within 2 cm + 0.2 % of the distance (sub-2 cm contact = the screen-space band).

**VERIFIED (2026-10-16, plugin snapshot 20261014_155239_ours, a lantern on a table 0.2-0.3 m from a hut wall):** the reference's lamp shadow rays stopped 5 cm short of the lamp, so a lantern's own frame and cap blocked its light: on the wall patch it lights (top 0.5 % of Fox's direct light, 2586 trace pixels) Fox's direct light is 6.25 and the reference's lamp term was 0.27. The snapshot's lamp record was right (position 0.22 m from the patch centroid; colour 0.47 = raw 7.67 x exposure 0.0618, small because the wall is that close). `tests/ref/ref_trace.cpp` now stops 0.25 m short, as the game's ray pass does (`rt_vis_cs`): reference 6.38 on the same patch (1.02 x Fox). Reference lamp terms and the bounce of lamp light from before this fix are too low wherever a lamp body sits within 5 cm of its light (lanterns, bulbs in housings); the vanilla lamp gates (camp scenes 1.00 / 1.002) were unaffected there.

## Sky / atmosphere

**VERIFIED (Phase 6.0 recon 2026-10-07: `tools/rdc_find_sky.py` + `rdc_dump_shader_asm.py` on `phase2a_field_exhigh.rdc` = Angola night, 1920×1080; shader source names from the debug info, dumps `analysis/raw/asm_phase2a_field_exhigh_<eid>.txt`):** after the lighting combine (EID 13288) and SSR (13719) Fox draws the sky layer into the LDR buffer 2146 in this order, all with depth test GreaterEqual / no write (they only land on far-plane pixels, reversed-Z sky = 0):

| EID | PS (hash) | Fox source | Role and inputs |
|---|---|---|---|
| 13302 | `0ed0c26e2772f89f` | `CopyDepthBuffer_ps` | fullscreen copy of the depth buffer before the sky |
| 13329 | `050f90052bbd59ea` (VS `9ad3706965b0a01f`) | **`Sky_Draw_TppBaked_ps`** | sky dome + moon: `inMoonTexture` t0, **`inInscattering` t3 (a pre-baked 512×288 BGRA8 texture, res 54984)**, `inMesh` t8, `g_tex_fog` t12; cb cPSScene/cPSObject/cPSMaterial/cPSSystem. The sky colour is a texture lookup into baked in-scatter, **not** a per-pixel atmosphere integral |
| 13384 | `e1fc2619bbe0f39b` (VS `4b4b5bf623442d0f`) | `tpp3dfw_star_ps` | stars: 14973 indices, `inDiffuseTexture` t0, fog t12 |
| 13404 | `7e8e97ceb177a44a` (VS `74534ceb6bebf428`) | `tpp3dfw_constant_sky` | cloud layer: `inCloudTexture` t0, `inCylCloudTexture` t1 (cylindrical), `inMesh` t15, fog; 1632 indices |
| 13424 | `2d68d4789ea6e1d9` (VS `67c8aecda7f7894b`) | `tpp3dfw_generativeClouds_ps` | generated clouds: `inLowEnergyTexture` t0, `inPotentialTexture` t2 (a 438 KB shader); 1632 indices |

All read `g_tex_fog` (res 1710) so the sky takes Fox's aerial haze. Consequences: the Bruneton `Sky_*` precompute shaders (FINDINGS earlier, ADR-0030) fill the baked in-scatter texture when the time of day changes, and the visible sky is that table sampled; a better atmosphere means either replacing `Sky_Draw_TppBaked_ps` (same bindings, our model for the colour) or regenerating the baked texture. Not yet read: the 293 KB `Sky_Draw_TppBaked` disassembly (sun disc / highlight clipping), the day captures (Africa/Mother Base) for the same draw list, and what writes `inInscattering`.

### Clouds (C0 recon, 2026-10-13)

Tools: `tools/rdc_find_clouds.py` (draws whose PS reads a cloud-named texture, their bindings + cbuffers, who writes each texture; texture PNGs and writer disassembly into `analysis/raw/`, gitignored). Output `analysis/frames/rdc_clouds_<capture>.txt`.

- **VERIFIED (water_ocean_mb, Mother Base day, EIDs 21920 / 22101 / 22121):** three draws read cloud textures: the sun pass `SunLight_DL_CS_ES_ps` (`94ebfbae…`, `g_CloudTexture` t4), `tpp3dfw_constant_sky` (`7e8e97ce…`) and `tpp3dfw_generativeClouds` (`2d68d478…`). Every cloud texture is **uploaded by the CPU** (no GPU writer in the frame): `inCloudTexture` 2048² BC3 and `inCylCloudTexture` 2048×512 BC3 (painted sky dome + horizon band, game assets), `inPotentialTexture` / `inLowEnergyTexture` 512² A8 (tileable fractal noise, a sharp and a blurred version, values 8..245 / 50..238). Nothing is simulated per frame: "generative" means procedural shading of fixed noise.
- **VERIFIED (all 7 captures: water_ocean_mb, phase2a_field_exhigh, sky_overcast_day, sky_overcast_day2, rain_africa, sky_sun_clear_day, sky_twilight_africa):** the sun pass's `g_CloudTexture` is always the same **1×1 white texture** (res 101, mean 1.0): **Fox draws no cloud shadows** in clear, overcast, rain, twilight or night frames (the shader supports them; the data is neutral). Cloud shadows are therefore new for C3, not a replacement. rain_africa runs the non-ES sun permutation `SunLight_DL_CS_ps` (`88bb7688…`), same slot.
- **VERIFIED (disassembly `asm_phase2a_field_exhigh_13424.txt`, cbuffers from water_ocean_mb):** `generativeClouds` marches **`cPSMaterial[5].y` = 4 steps** along the view ray, then a second 4-step loop (**LIKELY** toward the sun: same structure, re-uses the step). 3D noise is faked from the 2D potential texture: integer slice = floor(y), slice offsets (1.0905, 1.2228) × slice, ×0.1 scale, linear blend between two slices, then the curve 0.016 x + 0.668 x² + 0.317 x³. Phase: two lobes from g = `cPSMaterial[0].w` (0.5): (1 − g²)/(4π(1 − g cos)²) + a second lobe on a remapped cosine, × 0.8 + 0.2. Colours: `cPSMaterial[2].xyz` × exposure (1308 / 1370 / 1452) + `cPSObject[1]` × `[2].w` (40) × 2.5e-4. Sun direction `cPSMaterial[0].xyz`. Output premultiplied, sRGB-encoded, dithered by the 8×8 `inMesh` pattern.
- **VERIFIED (VS cbuffers, same capture):** both cloud layers are camera-centred meshes (1632 indices): `generativeClouds` scaled 2000 × 500 × 2000 m, `constant_sky` 3800 × 1520 × 3800 m. Depth test GreaterEqual, no depth write, blend One / InvSrcAlpha into the LDR buffer 2146: clouds only ever land on sky pixels, after the tone map.
- **VERIFIED (cloud scan, 7 captures):** `generativeClouds` is drawn in water_ocean_mb (Mother Base day), phase2a_field_exhigh (Angola night) and rain_africa; **not** in sky_sun_clear_day, sky_overcast_day, sky_overcast_day2, sky_twilight_africa (only `constant_sky` there). `constant_sky` is drawn in all 7. What switches the generated layer on (weather table, region, time): **HYPOTHESIS**, open; irrelevant once ours replaces both.

### Cloud light at dusk and night (plugin log + offline preview, 2026-10-23; ADR-0044 amendment "one light path")

- **VERIFIED (plugin log, `anchor (S1)` lines):** at night the visible sky's sun (state [26], Fox's sky draw `cPSMaterial[3]`) is the moon, and Fox's light direction matches it (28.5 / 42.2 / 51.6 deg against 28.9 / 42.2 / 51.6 deg at 20.3 / 21.5 / 22.5 h); with `true_sun` the model is then lit by it ([25] = [26], no floor at night). Just after Fox's dawn switch (06:04:33) the visible sun is -4.0 deg (6.08 h) and -2.5 deg (6.20 h).
- **VERIFIED (plugin log, `world` lines, clear):** Fox's moonlight is steady: raw 7.26 (5.28 / 7.50 / 10.67) at 20.9 and 21.8 h with the moon at 35 and 44 deg, against 2.26e4 at clear noon; exposure 0.0106-0.0121 at night, 8.4e-5 at noon, 3e-4 to 7e-4 at 18.0-18.14 h. The S1 anchor's live value at night (the moon above the air) is 9.0-9.2.
- **VERIFIED (plugin log, `clouds: drawing ... night calibration`, four sessions 2026-10-23 after 14:50):** Fox's sky map at night against our sky lit by the moon at the live moon's level (state [35]): x16.75-16.9 with the moon at 34-40 deg (clear), x36-155 at 9-11 deg (clear), x888 at 11 deg (cloudy), against the day's calibration x9.4-10.3. So at a high moon Fox's night sky is ~1.7x brighter, relative to its moonlight, than its day sky is relative to the sun, and it does not dim with the moon's height as a physical sky does. Right after Fox's switch [26] still holds the sun for some frames (-4.0 deg) while the light is the moon, so the live "moon above the air" reads 151.7 there (the transmittance of a -4 deg sun).
- **VERIFIED (offline, `tests/cloud_preview.cpp lightpath`):** with the clouds lit by the real sun (no floor), the direct sunlight on fair-weather cumulus ends (< 1 % of their light) at -2.25 deg (1.6 km base, looking toward the sun), -1.5 deg (looking away), -3.25 deg (2.6 km base); cirrus at 9 km toward the sun still has 0.26-0.7 % of its +10 deg light at -3.5 to -4 deg (the farther along the earth's curve, the higher its sun).

## Water

Recon 2026-10-04/05 (`tools/rdc_find_water.py`), captures `water_ocean_mb`, `water2_ocean_mb`, `water_river_afegan` (RenderDoc, offline exe, IHHook off).

**VERIFIED (baseline, `phase2a_field_exhigh.rdc`, night field, no visible water; `analysis/frames/rdc_water_phase2a_field_exhigh.txt`):** Fox has a **forward transparent path after the combine**. EIDs 13842–13906: 9 small draws, VS `9883214591bdf719` / PS `a7f926bb5a2ec8a6`, write LDR 2146, depth test GE (reversed-Z) **no depth write**, blend One / InvSrcAlpha (premultiplied). PS reads: BC1 256² (t0), BC3 256² (t1), 64² cubemap (t2), scene copy 2149 (t3, refreshed by Copy at EID 13790 just before), 512×288 BGRA8 (t4), 1710 512×256 RGBA16 (t5), depth 2162 (t6), 8192² shadow map 2105 (t7). CBs `cPSScene` / `cPSObject` / `cPSLight` / `cPSMaterial` / `cPSSystem`.

### Ocean (Mother Base) — `rdc_water_water_ocean_mb.txt` (day) + `rdc_water_water2_ocean_mb.txt` (overcast)

**VERIFIED (both captures, same hashes):**

| Item | Value |
|---|---|
| Near ocean | VS `84ab40726916e9fe` / PS `a0f7776719426909`, 210 / 200 draws (EID 22939–23984 day) |
| Far/unshadowed ocean | VS `c0dc4584a21c76fb` / PS `30a362a39da5b301`, 80 draws; same inputs minus shadow map |
| Mesh | 312.5 m tiles (`cVSObject` scale), 256 indices each; 21 extra 24-index draws |
| Vertex texture | VS t0 = 64×64 RGBA32F (res 201831); PS t0 = sibling 64×64 RGBA32F (201834, Copy dst at EID 18 = start of frame) |
| PS textures | BC1 256² ×2, BC3 128², BC1 512², sky panorama 1710 (512×256 RGBA16), depth 2162, shadow 2105 (near only) |
| Missing | **no scene copy, no cubemap** → no refraction; reflection = sky panorama only |
| Order | after SSR (`bdfd…` at 22483) → no SSR on the sea |
| State | depth test GE, **depth write on**, blend One / InvSrcAlpha |
| Water height | −23.4 m (`cVSMaterial[0].z` = `cVSObject` row 5 w) |

**HYPOTHESIS:** 64×64 RGBA32F = CPU wave sim (displacement / normals) shared with buoyancy. Splash around struts = particle draws `8b4c56640bbdec9b` / `433e697ab06b3eaa` (scene copy + depth, no depth write).

### River (Afghanistan, waterfall pool) — `rdc_water_water_river_afegan.txt`

**VERIFIED:**

| Item | Value |
|---|---|
| River surface | VS `92210d1703fadd70` / PS `ac5ca67fc05aac36`, 6 draws (EID 35744–35793), 30–255 indices each — hand-placed meshes, no vertex texture |
| PS inputs | BC1 256² (t0, **same texture again at t4** = two-scale/two-phase normals), BC3 512², 64² cubemap, **scene copy 2149** (Copy at 35692), 512×288 BGRA8 (t6), sky panorama 1710, depth 2162, shadow 2105 |
| Second layer | VS `7764cb7bf24c6b10` / PS `e6fc5fe20701a7cc`, 9 draws on the **same meshes** (index counts 171/255/48 match); BC3 512² ×2, cube, BC1 256×128, sky, depth, shadow; no scene copy → **HYPOTHESIS:** whitewater/foam layer |
| State | depth test GE, **no depth write**, blend One / InvSrcAlpha |

River = translucent with refraction + depth (absorption) + cube/sky reflection; ocean = opaque-ish displaced grid with sky-only reflection. Different pipelines → different upgrade tracks (ADR-0031 W1 ocean, W7 river).

### Fox water shaders decoded (2026-10-05, annotated disassembly; `tools/rdc_dump_shader_asm.py`, plugin asm dumps)

**VERIFIED (debug names in the DXBC):**

| Item | Value |
|---|---|
| Ocean source | `Primitive_TppFourierOceanHQ_vs/ps.hlsl` — Fox's ocean **is** an FFT ocean, 64x64 (`inDisplacementTexture2`, `inGradientTexture`, RGBA32F) |
| Ocean VS | displacement sampled at world xz / `m_materials[1].w` (32 m) plus a 0.2x far copy, blended by distance; world from `m_world` (row 1 w = sea level); outputs o1 = (xz / 32, clip w), o2 = (displaced world, wind attenuation), o3 = cascade-0 shadow position |
| Ocean PS textures | t1 gradient, t2 whitecap, t3 foam noise, t4 normal detail, t5 foam (3 masks), **t12 `g_tex_fog` = 1710 is the VolFog atlas (not a sky panorama)**, t13 depth, t14 shadow |
| Ocean PS lighting | hand-tuned colours (no sky input): ambient (0.135,0.195,0.255)x exposure adaptation x sun factor x (0.096,0.2,0.38); sky reflection (0.06..0.135, 0.105..0.22, 0.195..0.28); pow fresnel; sun disk pow(LdotR, 5000); SSS; foam from textures; fake "distortion" darkening (no refraction) |
| Ocean PS output | VolFog applied, then **TppTonemap(`cPSMaterial[4].xyz`) + gamma in-shader**; alpha = saturate((sceneZ - waterZ) / 2), premultiplied; writes SV_Target0/1 |
| Sun | direction `cPSObject.m_localParam[0]` (cb5[9]); ocean colour exposure.z x `cPSMaterial[7]`; river colour exposure.z x cb5[10] |
| River PS | two scrolling normal layers (`cPSMaterial[0]` offsets, `[6]` scales), **t6 `inRippleTexture` = Fox screen-space ripples (512x288)**, cubemap t2, scene copy t3 decoded from gamma, hemisphere ambient cb3[0..1], TBN in TEXCOORD6..8, world position TEXCOORD4; **no tonemap**; fog + gamma; soft depth blend |
| Draw order | **the sky is not in the frame when the ocean draws** (pre-ocean frame of `water2_ocean_mb` is flat grey behind the water) |
| Fox cbuffer layout | cPSScene: projectionView, projection, view, shadowProjection, shadowProjection2, eyepos [20], projectionParam [21] (viewZ = z / (d - w)), viewport, exposure [23], fogParam[3] [24..26], fogColor, cameraCenterOffset, shadowMapResolutions [29] |
| **cPSScene [8..11]: view in forward passes, INVERSE view in the deferred lighting passes** (VERIFIED 2026-10-06: combine PS cb2 of the river capture = inverse; MB ocean draw PS cb2 = view, identical to its VS cb2) | Deferred lighting (combine, likely the sun / light passes) holds camera → world (rotation rows, **w column = eye position**); forward draws (water) hold the view (world → camera), as the VS `cVSScene`. Detect per draw: inverse ⇔ (row8.w, row9.w, row10.w) ≈ eyepos [20] (`WViewIsInverse`, `CaViewIsInverse`). Assuming "PS = inverse" everywhere broke the water shadows (they slid with the camera, in-game 2026-10-06). All other rows (0..7, 12..29) are identical. World from view in a PS: `world = (dot(row8.xyz, v), dot(row9.xyz, v), dot(row10.xyz, v)) + (row8.w, row9.w, row10.w)`; shadowProjection [12..15] applies to **view-space** positions. Sun light `cPSLight[1]` is in Fox light units: × exposure `cPSScene[23].x` = light-buffer units (sunlit ≈ 1) |

~~HYPOTHESIS: `a7f926bb5a2ec8a6` is glass~~ **Corrected 2026-10-05:** the plugin's asm dump names it `Prim_TppRiverModelShHnmRpl_ps` (river-model water), VS `9883214591bdf719`; 2 draws of 48 indices beside the river in the Africa captures. Same scaffolding as the river (scene copy t3, cube t2, ripple **t4**, depth, shadow).

**River models (2026-10-16, VERIFIED, `rdc_water_africa_water*.txt`):** PS `f108564bdf3ece9c` = the same shader as `a7f926bb5a2ec8a6` (identical code, other debug line numbers), VS `1873e63ed65651bb`; in `africa_water.rdc` it draws ALL the water (35 pieces of 96 indices, half-resolution targets; reads the scene copy, a cubemap, Fox's screen ripples, fog, depth, shadow); vertex format = the tiled river's (stride 40), POSITION is world space (VS: outWorldPos = v0), normals rotated by cVSObject rows 4..6. Ported (ADR-0037 amendment 19). Same scaffolding as the river (scene copy t3, cube t2, ripple **t4**, depth, shadow).

### Recon round 2 (2026-10-05): Africa river, waterfall, rain — `rdc_water_{water_River_africa,water_waterfall_africa,rain_africa}.txt`, `rdc_pixels_*.txt`

New tool: `tools/rdc_pixel_history.py` (which draws changed given pixels; per-draw PickPixel because RenderDoc PixelHistory crashed on these deferred-context captures). Note: PickPixel alternates between two values on consecutive draws in these frames (artefact); read changes across the sequence, not between neighbours.

**VERIFIED:**

| Item | Value |
|---|---|
| Africa river | Same shaders as Afghanistan: river `ac5c` (VS `9221…`, 10 draws), overlay `e6fc` (VS `7764…`, 10), model water `a7f9` (VS `9883…`, 2), liquid particles `8b4c` / `433e`. No other river variants seen yet (Tl / TlRpl / TlHnm / Ol / Downwash still never drawn in a capture) |
| Waterfall (Africa) | The falling sheet is the **river overlay `e6fc` on a vertical mesh** (pixel at the fall: 0.05 → 0.26 at the overlay draw). Base mist / splash: particles `433e` (LiqSprt2Final), `8b4c` (Liquid2Final) and unnamed PS `9bbc91adfb128cf6` (VS `eac18913fd2d3b6d`, 12-index quads). **Downwash shaders are not used** for this waterfall |
| Rain combine | In rain the lighting combine is **`d7138b85de8a18b7` `DR_TonemapRainFilter_ps`** (EID 19400 in `rain_africa`), replacing `b94d…`: everything hooked on `b94d` (our GI, AO split, tonemap copy) is inactive in rain |
| Rain combine logic (asm names) | `calcRainColor` per pixel: world position from depth; **floor normal map t0 sampled by world XZ** (`GetTexCoordFromWorldPosXZ`, tiled ripple normals on up-facing surfaces); floor vs wall from the normal (`dirRate`, `dirFlag`, `wallFactor`); **reflection cube t1** along the reflected eye vector (bias −2) mixed by `rainBlendFactor` → `rainColor` (`cPSMaterial[1]`: colour scale/bias); **t2 `inViewportCaptureMap` = a rain depth capture** (`GetRainFilterDepthCapturePixelOffset`, `CalcAlphaFromScreeningTexture`): sheltered points get no rain (matches CGWORLD's rain occlusion) |
| Rain particles | PS **`5554d5158161b1fe`** (VS `dc5a6086674ecdb1`), 4 draws of 144–384 indices, **additive** (One/One), t0/t1 128² BC3, t2 64² cube, **t3 512² BGRA8** (likely the same rain depth capture), t4 depth: rain streaks. PS `61a1d56467583849` (VS `a777447104d74f62`), one 6-index quad: probably a screen-space rain effect |
| Wet ground | No extra pass writes the wet path after the G-buffer: wetness is applied in the rain combine (above), not by a separate decal |

**HYPOTHESIS (to verify, high value):** the rain depth capture is a top-down depth/height map of the scene around the player (512²). If it also exists outside rain, it is the missing **terrain / riverbed height source** for water (bathymetry, shorelines, rain shelter for our wetness).

**CORRECTED 2026-10-17 (recon R3, Lighting > "Rain combine and distant sun in full"):** (1) the rain "depth capture" `inViewportCaptureMap` is a shelter map of CPU-projected blocker quads, not a depth render of the scene, so it is **not** a terrain / riverbed height source (the HYPOTHESIS above is withdrawn); (2) wet ground does have its own pass before lighting (EID 11356 `TppRainFilterGBufferMaterial_ps`), so the "Wet ground" row above is wrong.

`rain2_africa` scan timed out (RenderDoc replay hang); not needed for the above.


### River v3 recon (2026-10-08): terrain heightmap, river polygons, ripple texture — `rdc_terrain_*.txt`, `tools/rdc_find_terrain.py`, `tools/terrain_height.py`, captures `river_africa_walking` (Snake walking in the Africa river, 1920x1080)

**VERIFIED — Fox's terrain is a heightmap we can read.** Terrain draws into the main depth use VS `d5c49820e663fd0e` (depth pre-pass, 10 draws of 6144 indices; PS `f8cd8ae4c72bd212` writes nothing) and the base-pass variants `71a334cc21c89253`, `63e7f14d2ee6a980`. Source name in the DXBC: `NewTerrain_Depth_vs.hlsl`. Input = **one `R16G16_FLOAT` per vertex** (a flat 32x32-cell grid, stride 4, shared index buffer); the VS reads two textures: **t0 `samplerTileMapTexture` 128x128 BGRA8** (point) and **t1 `samplerHeightMapTexture` 1024x2048 R16_UNORM** (linear, wrap). Math (asm lines 3-30, dump in `analysis/raw/`, not committed): `p = grid*localParam[0].xy + localParam[0].zw; p = min(p, 0.999756); tile = round(tileMap(p).rgb*255.4) (atlas tile x, y, lod); a = frac(p*materials[0].xy*2^-lod) + tile.xy; h = height((a*materials[0].zw + materials[1].xy)).r; world = (p.x, h, p.y)*localParam[1].xyz + localParam[2].xyz`; `m_world` is the identity. Constants of this capture: map 8192 x 8192 m centred on the origin (`localParam[1].xz` = 8192, `localParam[2].xz` = -4096), height = `h*266.263 - 32.023` m, 128 tiles of 64 m across (`localParam[0].xy` = 1/128 per patch), `materials[0]` = (128, 128, 1/32, 1/64) so every atlas tile is 32x32 texels (**2 m per texel / per vertex**), `materials[1].xy` = half a texel. The tile table holds 400 tiles at lod 0 (the 20x20 tiles = 1280 m around the player) and 15984 at lod 4 (far).
**VERIFIED (numbers):** our numpy port of that VS (`tools/terrain_height.py`) against the depth buffer of the same capture (960x540 half-res depth unprojected with the river draw's cPSScene, 518400 pixels): **82.2 % within 10 cm of the heightmap, 86.7 % within 25 cm, 92.4 % within 50 cm, 99.9 % within 2 m, median +7 cm**; height at the camera 69.015 m vs the river surface 69.2 m. The error map (`depth y - terrain y`) is zero everywhere on the ground (valley floor, banks, **riverbed**) and large only for **Snake, boulders, tree trunks and grass**: so `depth - terrain` is a clean detector of props and bodies standing in the water (no depth bands needed).
**VERIFIED:** the scene census of the 2026-10-05 Africa capture (`rdc_scene_census_water_River_africa.txt`) lists the same terrain VS group (`d5c4…` / PS `f8cd…`, 276 draws into the main depth). **VERIFIED (Afghanistan, `rdc_terrain_water_river_afegan.txt`, 2560x1440, waterfall pool capture):** the same terrain group: VS `d5c4…` (133 draws, up to 6144 indices, smaller 1536-index LOD patches too) with the same VS inputs (**t0 128x128 BGRA8 + t1 1024x2048 R16_UNORM**) and the same `R16G16_FLOAT` stride-4 layout, plus the base-pass variants `63e7…` (125 draws) and `71a3…` (8 draws). Same engine path on both maps; the per-map constants (map size, height range) must still be read at runtime, they were only measured on the Africa map (8192 m, 266.26 m).
**VERIFIED (flat reach, this capture):** the river is ONE flat polygon (`ac5c`, EID 14773: 36 vertices, 441 x 771 m, y 69.16..69.50) over a heightmap bed at 69.0 m: in the 200 x 200 m window around the camera **62 % of the polygon is wet (depth > 3 cm): median depth 21 cm, p5 8 cm, p95 26 cm, max 39 cm** (Snake walks across it), and **36 % of the polygon lies under the banks** (bed above the surface). The real shore line is where `surface - terrain` crosses 0, **exactly known from the heightmap**. Consequence: this river has almost no depth variation (flat bed, ~0.2 m), so flow speed variation here comes from the banks, from obstacles (boulders = depth minus terrain) and from the reach slope (cascades), not from bed relief. The cascade upstream (EID 14784-14816, `ac5c`) is sloped geometry (y 105..178 m over 600 m); the waterfall pool meshes `a7f9` (model water) sit at y 112-114 m.
**VERIFIED:** the river mesh's UV axes are NOT aligned with the channel (dP/du = (8.4, -9.0) m per uv unit, dP/dv = (4.2, 1.5) for the flat polygon, channel runs along z): Fox's flow direction is the **uv-space scroll vector** (rate of change of `cPSMaterial[0]`, applied as `uv = offset + scale*uv0`, asm `Prim_TppPrimRiverTlHnmRpl_ps`), not "along +u". The flow-map pass's "downstream = decreasing u, 1 m/s" is an unverified guess (ADR-0037 replaces it by the measured scroll rate).
**VERIFIED:** a new river-surface variant draws in this capture: VS `aab4dd6a4a3316e8` / PS `eb99c64dcc8765b4` (7 draws of 255 indices, reads a **960x540 half-res depth** `D32S8` and a 960x540 R16G16, plus scene copy + 1710): not in the 13-variant table of `water_research.md`; to identify before covering "all river variants".
**VERIFIED:** Fox's `inRippleTexture` (PS t6 / t4, 512x288 BGRA8) with Snake walking holds ONE faint elliptical ring at his feet (grey 0..19 of 255, alpha 0): screen-space, aligned with the screen, low amplitude. In the Afghanistan capture (nobody in the water) it is all zeros. So it is a weak but real event source (footsteps; gunfire unknown).
**VERIFIED:** many `Liquid2Final` splash particle draws (VS `a1c82a34057dbbbe` / PS `8b4c56640bbdec9b`, 36-102 indices each, ~45 in this frame) draw around Snake while he walks: Fox's own splash effect (candidate interaction tap for gunfire/footsteps later).
**VERIFIED (frame emulator, `tests/emu/run_river3_emu.bat`, 2026-10-08) — what this means for how rivers can be drawn:**
- **Vertex displacement of Fox's river polygons cannot show fine flow detail.** The flat Africa reach is one 441 x 771 m polygon (36 vertices); hardware tessellation caps at 32 (our hull shader) / 64 (D3D11) segments per edge, so near the camera the vertices are 7-12 m apart on a 30 m wide channel and most of them lie outside the water (under the banks). The river v3 domain shader (`river3_tess_ds.hlsl`) reads exactly the right data (compute probe in `tests/river_gpu_test.cpp`: 729 lookups, 0 errors) but its effect is invisible at that vertex spacing; it stays opt-in (`river3_displacement`). The same limit explains why the v2 3D river showed "no 3D deformation". Fine detail has to be per pixel.
- **A pixel shader that replaces Fox's river PS (or draws over it) must declare Fox's VS output signature completely and in order** (COLOR0, SV_Position, TEXCOORD0, 5, 1, 2, 3, 4, 6, 7, 8): with only the fields it used, the interpolators shifted and `TEXCOORD4` (world position) arrived as garbage (emulator: window test failed on every pixel until the full struct was declared).
- The river VS passes `POSITION` straight through as `TEXCOORD4` (world position) and builds clip space from `m_view` / `m_projection` (disassembly `Prim_TppPrimRiverTlHnmRpl_vs.hlsl`); `TEXCOORD1` / `TEXCOORD2` carry normal / tangent with the mesh uv in their `w`.
- With 1080p output this capture draws the river into a **960 x 540** target with a 960 x 540 depth (`D32S8`): half-resolution water; the plugin's main-pass test already accepts that (depth half the main depth, viewport equal to it).
- Two river-surface PS families draw in this frame: `ac5c` (`PrimRiverTlHnmRpl`, VS `9221…`) and `eb99c64dcc8765b4` (VS `aab4dd6a4a3316e8`, unidentified). The flow map is only fed by the `9221…` VS; coverage of the other is unknown.
- Fox's `cPSMaterial` for the two materials in this view: flat reach `cb4[0]` = (0.156, 0.601, 0.000, 0.561), scales `cb4[6]` = (0.5, 0.455, 0.667, 2.0); cascades `cb4[0]` = (0.00195, 0.611, 0.998, 0.611), `cb4[6]` = (0.667, 0.769, 2.5, 1.0). The cascade offsets look like the two normal layers scrolling in opposite directions along u (0.002 and 0.998 are the same wrapped value mirrored): which layer is "the flow" needs the measured scroll rates (log lines `river v3 scroll slot`, `river3_flow_layer`).

**VERIFIED IN-GAME (human 2026-10-08, Africa, log `mgsvcs_core.log` 18:53-19:46, build of 18:50):**
- The terrain capture works in the real game: the self-check line (`river v3 (5 s)`) reads **82.1 % of depth pixels within 10 cm and 96.1 % within 50 cm** once the camera stood still (the offline number was 82.2 / 92.6), `river v3 terrain captured: tile B8G8R8A8_UNORM, atlas R16_UNORM, cVSObject 208 B, cVSMaterial 128 B, offsets via ctx1`. While walking the numbers dip (9-70 %) because trees, buildings and cliffs in view are not heightmap; they are not a capture fault. Solver: 140-300 frames per 5 s, cells river 63 684 / water 20 419 / obstacle 2 752 in the standing view.
- **Fox's scroll rate is useless frame to frame.** The measured velocity of the first normal layer jumped between 0.0000 and 0.0005 uv/s from one log sample to the next (`river v3 scroll slot 13`, uv scales (66.667, 55.556), a different material than the 2026-10-08 capture's (0.5, 0.45)): Fox advances the offsets in game ticks, so two rendered frames differ by 0, 1 or 2 ticks (GPU simulation of 60 Hz ticks with +-30 % frame jitter: 37 % noise per frame, the same as the log). The river map's flow came from that quotient, and the caustic ripples (`CaRipple`: position = xz - flow * phase * 1.6 s) moved with it: **the "buggy" caustics the human saw** (the only visible change of that build, the new views were not used: `river3_debug` stayed 0). Fix: `river_scroll_cs.hlsl` filters the rate over `river3_flow_smooth` seconds (1.0): simulated result within 0.3 % of the truth.
- Both normal layers move the same way along +v (layer 0 about (0.0001, 0.0004), layer 1 about (-0.0003, 0.0003) uv/s): they are not opposite.

### Our ocean: facts measured offline (2026-10-06)
- **Wave travel direction = minus the spectrum's wind vector** (FFT test at t and t + 0.5 s, height cross-correlation:
  wind 37 deg -> waves run at -140 / -143 deg in cascades 1 / 2). Tessendorf's h0(k) e^{+i w t} convention. With
  "follow game wind" the spectrum uses -fox, so the waves run along Fox's ocean-material wind ([1].xy) as is.
  Anything that needs the direction of travel (impacts, spray) must use that, not the spectrum's vector.
- **Shadow atlas (t14, 8192^2 D24S8) is written only before the sun pass** (last write EID 21815, MB capture;
  `tools/rdc_resource_usage.py`); at Fox's far ocean tile (where our grid draws) Fox already binds the atlas, the
  comparison sampler (s15) and cPSLight with the same fade values as the near tiles (`tools/rdc_bindings_at.py`).
- **Shadow atlas clears to 0** (= no occluder); depth grows towards the sun.

## Hook check

**VERIFIED** on English Steam `mgsvtpp.exe` 1.0.15.4 (size 166517760), 2026-10-02.

Wiki page: https://mgsvmoddingwiki.github.io/Attaching_graphics_debuggers/  
Function name (wiki): `fox::gr::dg::CheckModuleHook`. Wiki: likely MGO anti-cheat; side effect blocks graphics debuggers and ReShade-style `d3d11` wrappers.

| Evidence | Detail |
|---|---|
| Signature (wiki) | `75 2D FF 15 ?? ?? ?? ?? 49 8B 14 FF` |
| Unique file hit | `0x2B90AB` |
| Bytes there | `75 2D FF 15 05 37 DD 01 49 8B 14 FF` |
| Wiki EN 1.0.15.4 table | file `0x2B90AB`, original `75 2D`, replace `EB 2D` (not applied) |
| Initialize JZ signature (wiki) | unique at file `0x2B9A12`; **not** at old prose `0x2BA642` |

Tool: `python tools/verify_hookcheck.py`. No exe patch applied to Steam `mgsvtpp.exe` (re-checked 2026-10-02 after IHHook deploy and after ADR-0010 copy). Gate P ship path = runtime (`ADR-0002`). Analysis copy = `mgsvtpp_offline.exe` (`EB 2D` at `0x2B90AB`, ADR-0010).

**VERIFIED (human launch 2026-10-02):** IHHook r25 as `dinput8.dll` on this unpatched exe. Game runs. Log `ihhook_log.txt`: `detected mgsvtpp.exe version 1.0.15.4 (EN)`, `Hooked D3D11`, `Initializing ImGui D3D11`. Also `ERROR: IH mod folder not found` (Infinite Heaven not installed — expected). Overlay text matches that error and stays until Escape. See `analysis/frames/ihhook_r25_probe.md`.

**VERIFIED (human launch 2026-10-02):** IHHook loaded our `plugins\mgsvcs_core.asi`. `ihhook_log.txt`: `Found plugin and loading: mgsvcs_core.asi`, `Successfully loaded plugin 'mgsvcs_core.asi'.`, `Plugin loading complete. 1 plugin(s) loaded.` `mgsvcs_core.log`: `mgsvcs_core: loaded`. No 1114. See `analysis/frames/mgsvcs_core_asi_load.md`.

Replacing `d3d11.dll` is still expected to trip the wiki check; that path was not tested.

**VERIFIED (human 2026-10-02):** patching `IDXGISwapChain::Present` while IHHook is installed **crashes**, even as a no-op (`Present no-op called` then die). Draw overlay also crashed. Dump-only `CreatePixelShader` hook is stable. See ADR-0007, ADR-0008.

## Pixel shaders (create-time hashes)

**VERIFIED (human launch 2026-10-02):** dummy-device vtable scrape of `ID3D11Device::CreatePixelShader` (slot 15) from `mgsvcs_core.asi`. FNV-1a 64-bit of bytecode only (no dumps of the programs). `mgsvcs_core.log`: `CreatePixelShader hook installed`. **720 unique** pixel shaders this session. Catalog: `analysis/frames/mgsvcs_ps_hashes_1.0.15.4.txt`. Notes: `analysis/frames/mgsvcs_ps_dump.md`.

LIKELY: hashes with bytecode under ~2 KB are runtime/ImGui/helper shaders, not Fox world lighting. Unclassified.

**VERIFIED (human 2026-10-02):** `tint_simple_ps=1` replaced some of those small single-target PS with magenta. Overlay (IHHook ImGui) appeared pink. Game did not crash. Fox passes were not obviously tinted (filter is &lt; 4 KB). Evidence: `mgsvcs_core.log` `replacing simple pixel shaders with magenta`. ADR-0009.

**VERIFIED create (human launch 2026-10-03, Motion Blur On, Post Processing High+, `analysis/raw/mgsvcs_shaders.log`):** `6c3754e98c3381c0` (third-party name `MotionBlurCameraVelocity`), `b728ad3ba40157d9` (FXAA), `4ec0a8a72d2b4f2c` (our blit) are all created on our exe. **Create ≠ execute:** that they draw each frame, and the BGRA8 velocity on PS t3, are still **LIKELY** (Nexus 2615 source) until our plugin sees them bound.

## Velocity / FXAA passes (DLAA inputs)

**VERIFIED execute (our `[dlaa] observe` probe, human run 2026-10-03, Angola free roam, 2560×1440, Motion Blur On, `analysis/raw/mgsvcs_core.log`):**

| PS | Runs | Call | Inputs | Output |
|---|---|---|---|---|
| `6c3754e98c3381c0` velocity | 1/frame (≈300 per 5 s at 60 fps), deferred context | `Draw(3)` fullscreen, viewport 2560×1440 | t0 + t2 `R32G8X24` (D32S8 depth), **t3 2560×1440 `B8G8R8A8_TYPELESS`** (object velocity); cb0 64 B, cb2 480 B, cb5 208 B (+ cb1 16, cb3 176, cb4 128, cb6 3072, cb7 576) | rt0 2560×1440 BGRA8, ds D32S8 |
| `b728ad3ba40157d9` FXAA | 1/frame in gameplay, same counts as velocity; 0 for first ~30 s (menu/loading, **HYPOTHESIS**) | `Draw(3)` fullscreen, deferred | t0 2560×1440 BGRA8 (scene), t1 1×1, t2 2560×1440 BGRA8, t3 D32S8, t4 80×45, t5 1280×720, t6 256×16, t7 640×360 | rt0 2560×1440 BGRA8 |

Constant-buffer sizes cb0/cb2/cb5 match the Nexus 2615 source exactly. Render size follows the display (this run 2560×1440; earlier captures 1920×1080).

**LIKELY (Nexus 2615 motion compute shader):** t3 encoding: `r` = moving-object weight, `b/a` = screen motion, 0.5 = still, scaled by viewport/128 (±64 px). Static world motion is **not** in t3; it is rebuilt from depth + current/previous camera matrices.

**Probe bug (fixed same day):** with a 16-entry per-vtable table the plugin logged "table full" every frame (~56k lines). Either MGSV has >16 context vtables or the slot gets rewritten; next run logs which.

**VERIFIED (F7 velocity view, human 2026-10-03, 3 screenshots in `analysis/raw/`, local only):** t3 is a per-object velocity map. Snake and wind-animated trees have `r` = 1 (red); terrain, sky and **grass** are 0 (black). Standing still = flat red (motion ≈ 0); walking adds green/blue on limbs and weapon (`b/a` ≠ 0.5). Grass in front of Snake shows black, so grass writes no object velocity (DLAA may ghost on swaying grass — **HYPOTHESIS**). Static world needs camera reprojection (step e).

**VERIFIED (same run):** 20 distinct context vtables hooked for Draw/DrawIndexed; one slot later found reset (now re-hooked when it equals the stored original). Log 274 lines vs 56k before.

**VERIFIED full motion (F7 view 2, human 2026-10-03, screenshots 23.41.02/23.41.09):** the velocity pass output **rt0** (2560×1440 BGRA8, shader-readable) holds camera **and** object motion. Standing still: black. Turning: whole world lit, sky saturated (largest motion), Snake dark (moves with the camera), grass included. Decode `-(ba - 0.5) * 128` px (Nexus 2615, LIKELY) gives ~0.5 px steps: usable but coarse for DLAA, hence their float "precise" camera path.

## DLAA (ADR-0024)

**VERIFIED runs (human 2026-10-03, Angola, 2560×1440, RTX 4060 Laptop, nvngx_dlss 310.9.1.0):** command-list cut after FXAA `b728ad3ba40157d9` + NGX on the immediate context works: log `dlaa NGX initialised`, `textures 2560x1440`, `feature created`, `evaluations=1`; F6 on/off toggled repeatedly without crash.

**Human report:** standing still shows subtle crawling trails; less visible when moving. **HYPOTHESIS:** UNORM8 cannot store 0.5, so still pixels decode to ±0.25 px constant motion and DLAA drifts its history. Fix: `[dlaa] motion_deadzone = 1` (bytes 127/128 → 0). Awaiting test.

**Human 2026-10-04 (dead-zone build):** trails "much better"; still a very subtle trail on Snake when standing still, and DLAA not as sharp as expected. **HYPOTHESIS:** (1) input was FXAA's already-blurred output and there is no jitter; (2) idle camera sway (~0.3 in cPSScene rows when still) and Snake's idle animation are < 0.5 px, so 8-bit motion + dead zone records them as zero → slight ghosting. Next build feeds FXAA's input t0 (`[dlaa] input = 1`); (2) needs float camera motion (step e).

**Human 2026-10-04 (input = FXAA t0 build):** now "too sharp"; slight trail on Snake remains. **HYPOTHESIS:** no jitter → no sub-pixel samples, so still edges stay aliased (reads as over-sharp). Human asked for real velocity instead of 8-bit. Next build: float camera motion from cPSScene rows 0–3 (`reproj = Aprev · Acur⁻¹`, double on CPU) + Fox object velocity where t3.r > 0 (`[dlaa] camera_motion = 1`). Float **object** velocity would need Fox's object-velocity writers re-targeted to a float format — parked, not yet researched.

**VERIFIED (game-folder log 2026-10-04 00:19):** float camera path ran (`dlaa motion = float camera + Fox objects`), >3600 evaluations, no failure. **Human:** image sharp; small smear on Snake when still (also in the helicopter main menu); some tree leaves show small dots under DLAA but not FXAA. **HYPOTHESIS (dots):** Fox draws soft leaf edges with a fixed screen-space dither ("screen-door") that FXAA blurs away; DLAA without jitter and a static pattern keeps it. Unverified: foliage shader not read yet. Smear mitigation built: DLSS bias-current-colour mask on t3.r > 0 pixels (`[dlaa] object_bias = 0.5`).

**Human 2026-10-04 (`object_bias = 1`):** Snake "still a bit jittery" — expected: full current-frame bias removes temporal AA on object pixels. Bias only trades smear for shimmer. Root cause stays the 8-bit object velocity. **Plan (HYPOTHESIS):** Fox's writers output float; precision is lost only in the BGRA8 target. Creating that texture as RGBA16F (and fixing the views made on it) would give ~1/16 px precision without shader edits. First: log the creation number of the t3 / rt0 textures to see if it is stable across launches.

**VERIFIED (two launches 2026-10-04, game log):** with screen-size BGRA8 render targets numbered in creation order (numbering restarts when the size changes), the velocity pass reads object motion from **#6** (t3) and writes full motion to **#7** (rt0) at 2560×1440, identical both launches. Built: `[dlaa] float_velocity = 1` creates #6/#7 as RGBA16F and remaps Fox's B8G8R8A8 RTV/SRV requests on them to R16G16B16A16_FLOAT. Risk (HYPOTHESIS): a CopyResource between these and a BGRA8 texture would silently fail; other resolutions may number differently.

**Float velocity run 1 (human 2026-10-04): game hung on a level load.** Before that it worked (`velocity textures are float (exact decode)`, DLAA live at the menu). Log: because numbering restarts per size, the build also upgraded #6/#7 at 1024×576 (boot) and an unrelated **#6 at 640×360**. **HYPOTHESIS:** the 640×360 texture (or #7 via motion blur) is used in a way that breaks as float. Fix built: upgrade only width ≥ 1024 and only #6 (object velocity); #7 stays 8-bit (our float camera motion covers the static world).

**VERIFIED (game log 2026-10-04 00:44):** float #6 only, width ≥ 1024: game loaded normally; `texture #6 (2560x1440) created as RGBA16F`, `object velocity is float (exact decode, no bias)`. **Human:** face of Snake in the helicopter menu still "jittery". SDK note: DLSS 310 default DLAA preset is already K (transformer), so model choice is not the cause. **HYPOTHESIS:** missing camera jitter (detail aliasing as he breathes). Built step (d): Halton(2,3)×16 jitter written into main-camera cPSScene uploads (viewport = screen, perspective row 7), unjittered copy kept for our reprojection, offset passed to DLAA and added back to Fox object motion (`jitter_object_fix`, sign = HYPOTHESIS).

**Hang 2 (jitter v1, human 2026-10-04 00:49):** stuck before the main menu: FXAA never ran, DLAA never evaluated, velocity pass kept drawing (scene rendering continued; loading logic waited). Jitter v1 was active anyway (it gated on switches, not on DLAA running). Cause not proven; common factor of both hangs = invasive change active during startup/loading. Fixed design: ADR-0024 amendment 2026-10-04.

**Nexus 2615 notes (dev package):** `SceneJitterDraw` gates on `playtestEnabled && preciseMotionReady && mainSceneDepth learned`, skips PS `6c3754e98c3381c0`, binds private b2 only when viewport = scene size and DSV = main depth (VS projector) or the PS reads main depth (reconstruct PS, row 28 += offset); frame = Present count + 1; Halton(2,3) over 32 phases. Object motion gets `+ jitter_px · mask` (same sign as ours). Release notes: "StartAfterMenu defaults on"; Motion Blur + FXAA remain requirements; open issues include startup crashes and multi-minute freezes.

**VERIFIED (jitter v2, human 2026-10-04 11:12):** game loads normally; `main depth learned`; jitter active with `misses=0`; spontaneous on/off only around load transitions. **Human:** small vibration on Snake and some trees when idle; static world fine. **HYPOTHESIS:** object pixels (t3.r > 0) carry the sub-pixel jitter in Fox's object velocity; 8-bit + dead zone rounds it to 0, then `+jitter` fix adds a per-frame error of the jitter size → vibration only on objects. Same class as Nexus 2615's open "first-person gun instability". Next: float object velocity (#6) + jitter.

### DLAA resume 2026-10-06 — velocity shader read from a capture (`water_River_africa.rdc`, EID 10541)

**VERIFIED (disassembly `GBufferVelocity_vs` VS `e2ecdca3ad9fbcda` / PS `2816917a8a906472`; bytes dumped with `tools/rdc_dump_shader_bytes.py`, disassembled with debug info off because the source comments are Shift-JIS):**
- Object velocity is a **separate pass** (1 BGRA8 output, depth = main depth, VS reads `cVSScene` b2 + `cVSObject` b5 + `VSBones` b6 with a previous-bone block at +1536). Two VS variants in this capture (`e2ecdca3…` 65 draws, `54e130fd…` 20 draws).
- VS: current clip = `m_projection` (cb2 rows 4–7) × `m_viewWorld` × skinned pos → **jittered by our patch**. Previous clip = `m_shadowProjection2` (cb2 rows 16–19, cols x,y,w) × `m_shadowProjection` (rows 12–15) × previous-bone position → **never patched** (engine's own previous-frame data, unjittered).
- PS: `ndc = clip.xy / w` for both; `d = (cur − prev) · (renderInfo.xy · 0.5 / 64)`; length clamped to 1 (= 64 px) keeping direction; output `(1, 0, 0.5 + 0.5·dx, 0.5 − 0.5·dy_ndc)`. So **`ba = 0.5 + (cur − prev)_px / 128`, screen-down y** and our `decode = −(ba − 0.5)·128` = prev − cur in pixels, y down = exactly the DLSS convention. Sign and scale of the decode are right.
- Therefore, with our jitter, Fox's object motion = `true + j_n`, and `+ j_n` (jitter_object_fix) is the correct cancel **only if the velocity draws used the same jitter index `n` that DLAA is told**.

**VERIFIED (scene census, `tools/rdc_scene_census.py`, River Africa, 62 VS blobs classified with our own `mgsvcs_scene_shader.h`):** every VS that draws into the main depth before the combine and reads the 480-byte scene cb is a class-1 scene projector (jittered). The 6 that are not have no scene cb at all (`cVSSystem` only; 2 draws each, 16-bit targets). So "Snake's shader is not jittered" is **ruled out**.

**HYPOTHESIS (next test, `[dlaa] probe = 1`):** the jitter index is advanced at the camera-velocity draw in *record* order, but Fox records passes on several deferred contexts/threads; the object-velocity draws can carry a different index than the one DLAA gets (and the G-buffer one). Static world stays fine, moving objects get an error of `j_other − j_n` every frame = vibration. Probe logs per-label draw counts and the real mean object motion read back from the GPU.

**2026-10-06 probe run 1 (human: "stuck on loading"):** no DLAA evaluation (`[smaa] enable = 1` made `smaa_draw` swallow Fox's FXAA draw, so the post-FXAA DLAA hook never ran — my config error; fixed: DLAA wins when both are on). Render logging stopped at 20:49:40 while the process stayed alive (real hang, ~4 min into the session, right after Snake's parts/fova load and two IHHook `OnReset`s; boot RT `#6 1024x576` and `2560x1440` made float as before). **Not** a crash signature: all 10 `mgsvtpp` dumps of that day (DLAA off ones too) show the same `msvcr110.dll+0x740c4` fast-fail from `mgsvtpp.exe+0x1a0634f` = the game's normal quit path in this exe+IHHook setup. Cause of the hang unproven; next time run `tools/hang_stacks.py` while it is frozen.

**VERIFIED (probe run 2, human 2026-10-06, `[dlaa] probe = 1`, game log; DLAA ran: 21307 evaluations, `misses=0`):** with DLAA working the human reports "removes aliasing, looks a bit blurrier". The object-velocity texture read back from the GPU (float, r > 0.5 pixels, mean decoded motion) tracks **minus the jitter of label+1** (e.g. label 2319: mean (0.470, -0.096) vs -j[2320] = (0.469, -0.093)); best-fit offset over 188 lines with objects: +1 in 119, 0 in 4 (rest = real motion). Sign/scale of the decode confirmed in practice. **LIKELY (explains blur and vibration):** Fox records a frame's geometry after that frame's camera-velocity draw (record-order label close), so geometry (and therefore the picture DLAA sees) carries jitter label+1 while DLAA was told label. A one-phase mismatch = softness + object shimmer. Fix built: `[dlaa] jitter_offset = 1` (job jitter = label + 1; also used for the object-motion fix and the camera unjitter). Needs human A/B (0 vs 1).

### River v3 foam round (2026-10-08, night): what the first in-game round and the frame emulator showed

**VERIFIED (human 2026-10-08, menu screenshots):** the "River v3 view" selector was invisible and the river looked identical to Fox's. Causes found in the code: (1) the combo item lists contained raw NUL bytes, which the compiler drops, so all items ran together into one entry; (2) with the view on Off v3 drew nothing (it only changed the flow map the caustics read), and (3) v3 ran only inside the v2 "3D river surface" branch (`g_waterRiver3d`), which the human had switched off.

**VERIFIED (frame emulator, real Africa capture, foam run to steady state on the real solver dump):** the foam field puts white water on the rocks and on Snake's footprint, leaves a trail downstream, keeps plain banks clean (shore weight 0.25), and the lace reads as foam clumps once the lace octaves are 1.7 / 4.1 / 9.3 / 19 cycles per metre (first try with 1.1 / 2.9 / 7.3 was large smooth blobs). A foam amount of 0 draws nothing. The solver GPU test still passes with the 32-float constants (`tests/run_river_test.bat`: RESULT PASS, 0.37 ms per 12-iteration frame).

**HYPOTHESIS (to check in-game):** at 0.5 m cells, foam trails and the halo around Snake may look too wide or too bright in motion; the knobs are `river3_foam`, `river3_foam_decay`, `river3_foam_shore`, `river3_streaks`. The streaks (thin lines along fast water) look like contour lines in the emulator; if they read as noise, set `river3_streaks = 0`.

**Not done:** Fox's own normal-map ripples still scroll at one speed over the whole polygon (that is Fox's pixel shader); making them follow the solved flow needs a copy of Fox's PS, the route recorded in ADR-0037.

### River v3 surface round (2026-10-08, night): Fox's river pixel shader ported exactly; the old v1 shader was never Fox-faithful

**VERIFIED (frame emulator, `tests/emu/run_river3_surface.bat`):** `river3_surface_ps.hlsl` with v3 off draws the captured Africa frame within 1/255 of Fox's own `ac5c` shader (max channel difference 1, mean 0.00008, 0 of 518400 pixels differ by more than 1). It is a line by line port of the annotated disassembly (`analysis/raw/mgsvcs_asm_ac5ca67fc05aac36.txt`): two scrolling normal layers summed and normalised; screen-space ripple texture (t6) tilting the normal along the camera's ground axes; a second-material mask (`t4` alpha twice plus `t5` green) blending transparency, depth-blend, reflection rate, distortion power and shadow rate; distortion = the scene copy shifted by N.xz and folded back into the valid screen area, gamma-decoded with Fox's cheap cubic; cube reflection with fresnel `0.05 + 0.95 (1-N.V)^5`; sun diffuse and a 512-power glint on a flattened normal; hemisphere ambient; colour "oil" fringes; fog volume; sRGB encode; soft depth blend `cPSObject[11].x`.

**VERIFIED (same tool):** our older `water_river.hlsli` (river v1) drawn instead of Fox's shader gives a visibly different water (bluer, sparkling, mean 10 levels off Fox's frame): it replaced Fox's lighting with our own refraction / absorption / SSR. That is why the human found "ours is not better than Fox" on 2026-10-05; the port removes the cause.

**VERIFIED:** `eb99c64dcc8765b4` (VS `aab4dd6a...`) is `Primitive_TppFootPrint_ps`, not water. The Africa frame's river surface is `ac5c` only (6 draws), whitewater layer `e6fc`, model water `a7f9`. The other river families (`b1c7` TlRpl, `14fc` TlHnm, `f6ee` Tl) have the same function tags but are 64-100 lines shorter (no ripple / no second material); they have never been seen in a capture, so they stay Fox's.

**VERIFIED (GPU test `tests/run_wave_test.bat`, real solver dump, synthetic body wading at 1.5 m/s):** the wave field (`river_wave_cs.hlsl`) stays finite and bounded (max 0.056 m), makes a bow wave in front of the body, a trough behind it and a wake swept downstream by the current, and settles to 0.001 m about 5 s after the body stops. Without the height relaxation term and with an uninitialised state it left a permanent 7 cm bulge (the first frames saw every obstacle as "new").

**VERIFIED (emulator, v3 on, slope gain 3 / 10):** open-water colour stays within 1 level of Fox's (mean RGB 83.6 / 82.7 / 79.7 vs 84.1 / 83.3 / 80.6) while the ripple pattern differs (mean pixel difference 4.3 / 255): the flow-following normal layers replace Fox's uniform drift without changing the look. Near rocks the tilt shifts the bed pattern and the reflection (bed refraction offsets are Fox's own `N.xz * distortionPower`, now driven by the tilted normal).

**LIMITS:** the deformation is a surface tilt (normals), not moved geometry: from above or at grazing angles a wake reads as a change in reflections and refraction, not as a bump in the silhouette. Real geometry would need our own river mesh (a per-cell attribute map of Fox's uv / colour / tangent frame, rasterised from Fox's polygons) and Fox's pixel shader on top: not built. Streaks along fast water looked like thin contour lines (aliased dots) in the emulator and are off by default.

### River v3 round 3 (2026-10-08, night): the first test of the surface build, in Afghanistan (log read; human: foam too high, deformation leaves a trail, deformation of the player is a square, too heavy)

**VERIFIED (game log, build 20:50):** the test was in Afghanistan (camera about (-1300, 289, 1280)). `river v3 (5 s)` lines show 120-221 river frames per 5 s (24-44 fps), terrain check 0.0-2 % within 10 cm and 0.9-92 % within 50 cm, and "depth px: props 400 000-490 000, terrain 0-20 000" out of about 500 000: the visible ground there is rock meshes, 0.1-0.5 m off Fox's terrain heightmap, so most of the bed reads as a "prop" 0.3 m above the terrain. The flow map reports 4.3 m/s mean (p95 at the top bin): fast water (cascades).

**VERIFIED (code, causes):**
- *Trail:* a remembered prop was only forgotten when a depth pixel lay within 12 cm of the heightmap there; with the map off by more than that it was never forgotten (kept up to 3600 frames), so Snake left a line of ghost obstacles (foam, tilt, wave sources).
- *Foam everywhere:* the foam field had a rapids source (Froude > 0.75) that fires on every fast shallow cell, plus shore and bank sources.
- *Square:* a prop counted with its whole silhouette up to 3 m above the water (shoulders, rifle, backpack) on 0.5 m cells.
- *Cost:* the old v2 interaction field still ran next to v3 (a full-resolution obstacle pass and a field pass every frame); every pixel of the flow-map pass did eight global stores and an atomic on the same addresses (scroll bookkeeping) plus five atomics for log counters; the surface pixel shader did about 50 manual texture loads per pixel; the solver updated its constant buffer 24 times a frame.

**VERIFIED (new tests, `tests/run_wave_test.bat`, `tests/run_river_test.bat`, `tests/emu/run_river3_surface.bat`):** (1) the fine wave field with a striding two-leg wader (25 x 50 cm of contact each, 1.5 m/s): peak 3.9 cm, the disturbance reaches 1.5 m behind and is 1.75 m wide at the end of the walk, 7 % of the peak 1.5 s after stopping, 0.7 % after 3 s; (2) the solver still agrees with the numpy reference (obstacle rule: the first sight of a prop counts at once, so the reference frame is unchanged); (3) the exact port of Fox's river shader also reproduces the Afghanistan capture (2560 x 1440, 3.7 million pixels, none off by more than 1/255). Fox's own frame there shows what Fox already does at Snake's legs: its whitewater layer (`e6fc`) draws splash foam, so ours must not add sheets of it.

**NOT verified:** the real cost in game (the plugin now logs `river v3 gpu (5 s, ms per frame)`), a real wake from real legs, and whether the heightmap offset also moves the shore line (the new log line `river v3 bed vs heightmap` gives the median offset of the visible bed).

### River v3 round 4 (2026-10-09): what Fox's splashes are, reflected caustics, cost in game

**VERIFIED (human 2026-10-09, after the round 3 build):** with "Surface deformation" and "Foam" turned down it "looks way better" (defaults lowered: slope 6 -> 3.5, foam 1 -> 0.7, wake 0.25 -> 0.2).

**VERIFIED (game log, round 3 build):** river v3 costs 0.29-0.51 ms of compute and 0.43-0.59 ms for the 7 surface draws per frame (the draws include Fox's own shading, which Fox pays anyway); the flow-map draws 0.03-0.04 ms. Bed vs heightmap at that spot: median +0.05 m.

**VERIFIED (frame emulator, both captures):** the white splash patches Fox shows at some rocks and around the legs are NOT the whitewater layer `e6fc`: in the Afghanistan capture `e6fc` covers only the waterfall sheet (magenta test: 342 000 pixels, all on the fall). The patches are the river shader's own **second material** (`t4` whitewater texture where the authored mask `t5` says, with its own transparency / reflection / distortion / shadow rates `g_mat[3]`, `g_mat[5]`). `e6fc` (`Prim_TppPrimRiverOlHnm_ps`) is ported too (`river3_whitewater_ps.hlsl`, exact on Afghanistan: 0 of 3.7 million pixels off by more than 1/255); unused for now, kept for the waterfall step.

**VERIFIED (code + Afghanistan combine capture):** reflected caustics were added up to 8 m above a river and 40 m above the sea with a linear fade, and the focusing term was evaluated at the full height (the rays cross long before: speckle). Now (`CaReflected`): the net is evaluated at a capped distance (0.3 m river, 0.8 m sea), its contrast falls with height (0.8 m / 2 m), the term fades out (1.2 m / 3 m, gone at 3.5 m / 10 m) and is 0.7 x weaker. In the capture the brightening high on the cliffs is gone.

**HYPOTHESIS (to check in game):** the splashes the human meant are the second-material patches (white foam on the water), not Fox's spray particles (`8b4c` Liquid2Final / `433e` LiqSprt2Final), which are emitted at authored spots (waterfalls, perhaps rapids). If particles were meant, the procedural version is the spray system of the ocean (R4).

### River v3 round 5 (2026-10-09): caustics and reflections that were not there, Fox's spray, contours

**VERIFIED (human 2026-10-09, round 4 build, Afghanistan):** the menu settings Surface deformation 0.2 (was 3.5), wake 0.2, Foam 0.8, reflections 0.81 "make it much more natural" (now the defaults). "Caustics don't work now", "reflections don't either", the splashes meant were Fox's flying spray droplets at some rocks, waves contouring a rock could be smoother; and "how about water ripples?".

**VERIFIED (game log, round 4 build):** Afghanistan's terrain constants: size 8192 m, height scale 566.569 m, offset 188.444 m (Africa: 266.263 / -32.023): the log tells the maps apart. Cost: compute 0.19-0.43 ms, surface draws 0.08-0.80 ms (6 draws).

**VERIFIED (frame emulator, Afghanistan combine capture, water draws skipped):** round 4's reflected caustics changed no pixel by more than 2/255 (0.00 %): F (2 % at a high sun) x a pattern faded and capped near the water left nothing. Under water they ran (25 % of the bed changed) but the broadband ripple noise gave a faint speckle. Both now come from narrow-band waves (CaWaveNet: nine directions, 0.7-1.4 x one wavelength, bent coordinates, carried by the flow): an irregular net of bright lines on the bed (35 % of the bed changed, mean 28/255 there); above water the net of 0.6 m waves, sharp from ~0.4 m up, half contrast at ~1.4 m, gone at 5 m, its lines x 3. Reflected light comes up at the sun's elevation, so only walls, undersides and Snake's legs receive it (debug views 14-16 show Fresnel / facing / sun, fade / contrast / net, normals).

**VERIFIED (frame emulator, Afghanistan, SSR debug view):** round 4's reflections hit only Snake's legs and the nearest banks: the march's thickness test (0.5 m or 10 % of the distance) let 2-4 m steps jump through cliffs and the dam. And Fox's river reflection rate here is 0.1, so even a hit changed the colour by at most ~5 %. Now: crossing found, bisected, accepted when the gap closes (a real surface); Fresnel weight (F0 = 0.02) for what Fox's reflection lacks; the dam and the cliffs show in the far water, Snake above his legs. Vertical river sheets (the dam's face, Ng.y < 0.85) get none.

**VERIFIED (code, FINDINGS round 2):** Fox's liquid particles `8b4c` (Liquid2Final), `433e` (LiqSprt2Final), `9bbc` are the same shaders for the spray placed at some rocks, the splashes at Snake's legs and the mist at a waterfall's foot: hiding them by shader hides all three. **HYPOTHESIS:** telling them apart needs their emitter positions (vertex data), not done.

### River v3 round 6 (2026-10-09): fine ripples

**VERIFIED (tests/run_ripple_test.bat, synthetic water):** the 4 cm ripple field (`river_ripple_cs.hlsl`, 512 x 512 round the camera, speed 0.4 m/s, damping 0.5 /s, 6 mm of level per full change of contact) stays bounded (peak 4.5 mm at the legs); two legs striding at 1.2 m/s through still water leave expanding rings (0.2 mm 0.25 m beside the path), no raised trail, 12 % of the peak 3 s after stopping; one leg in a 1 m/s current sheds a steady V (1.1 mm on its arms 1 m downstream, nothing 0.4 m upstream). A first version pushed the water's vertical SPEED from the contact change: arriving (up) then leaving (down) left the level raised along the whole path; the source now moves the LEVEL itself. With 0.3 m/s and 1.5 /s damping the rings died within 0.5 m.

**HYPOTHESIS (to check in game):** contact comes from the depth buffer (2-30 cm above the water), i.e. from the side of a leg the camera sees: a camera moving round a still rock changes that outline slowly; the 0.15 s background and a 0.08 dead zone should keep that from making ripples.

### River v3 round 6b (2026-10-09): rings that spread and show, spray with Fox's own look

**VERIFIED (human, round 6 build):** "rings do not spread"; "the spray vfx effect does not match the Fox one".

**VERIFIED (tests/run_ripple_test.bat):** with one wave speed (0.4 m/s) legs walking at 1.2 m/s outran their ripples: the waves stayed in a wedge ~0.3 m either side of the path. Two layers (A 0.35 m/s short ripples, B 0.7 m/s longer waves that take 60 % of the push) and a source applied in the frame the legs' outline changes (not smoothed over 0.15 s) spread rings past 0.8 m beside the path, still 1.8 mm 0.6 m away 1 s after stopping; in a current a wide (B) and a narrow (A) V.

**VERIFIED (frame emulator, Africa walking capture, `EMU_R3_RIP` = the test's field placed under Snake):** the ripple field reached the shader (fixed-texel and pixel debug reads) but changed 0.8 % of the pixels at 4 x the tilt: Fox's river here reflects little (rate 0.1) and bends the view of the bed by a pixel or two, so a few-per-cent tilt is invisible. Now the tilt is scaled (default 6) with a soft cap at 0.4, the rings bend the refraction a little more (0.035 x tilt in screen uv) and their curvature lights the bed (crest = brighter band, trough = darker, x Fox's sun shadow): rings read at Snake's feet.

**VERIFIED (RenderDoc export of 2 of the 34 `Liquid2Final` draws of `river_africa_walking.rdc`, EIDs 14918 / 14928; disassembly of VS `a1c82a34057dbbbe` / PS `8b4c56640bbdec9b`):**
- Fox's liquid particles are camera-facing quads built on the CPU (vertex: POSITION float3, COLOR rgba8, TEXCOORD0 float2 = the uv of the flipbook frame (Fox picks the frame), TEXCOORD1 half4 = quaternion, TEXCOORD2 half4 = particle time / destroy time / random), drawn with premultiplied alpha, depth tested, no depth write, into the SAME target as the river surface (RTV 2298, B8G8R8A8).
- Their atlas (t0, 1024 x 1024 BC3) is an 8 x 8 flipbook of a splash breaking apart: rgb = normal, a = shape. The pixel shader turns that normal to the world with the particle's quaternion as q^-1 n q: the rows of R(q) are the quad's +u axis, its up axis (-v) and the direction it faces (Fox's own vertices: R^T columns (0.898, -0.007, 0.44) vs +u (0.874, 0, 0.487), (0.105, 0.974, -0.2) vs up (0.1, 0.979, -0.179)). It refracts the screen copy (t1) through that normal, reflects the cubemap (t2, scaled by exposure: material rows 4 / 5), fogs, soft-blends against the depth (two layers) and outputs gamma-encoded premultiplied colour.
- The VS outputs (TEXCOORD0 uv / next uv, 1 = luminance, EV, view depth, frame blend, 2 = quaternion, 3 = world position, 4 = colour, 5 = shadow position (unused by the PS), 6 = cubemap scales) are what `water_spray_fox_vs.hlsl` produces from our particles; signatures checked register by register with fxc.
- The two exported draws were ~360 m away (y 140: a waterfall's spray), quads 4 x 5 m, colour (227, 227, 227, 216).

**HYPOTHESIS:** Fox's other liquid emitters (leg splashes, rock spray) use the same shader with other atlases / materials; river v3 keeps whichever it saw last (refreshed every 2 s).

### River v3 round 7 (2026-10-09): Airy ripples (Jeschke & Wojtan 2023)

**VERIFIED (paper, full text read):** "Generalizing Shallow Water Simulations with Dispersive Surface Waves" (Jeschke, Wojtan, SIGGRAPH 2023) splits the water each step into bulk flow (shallow water equations) and surface waves (Airy theory, solved with eWave's exponential integrator over an FFT of the whole domain, 4 depth samples), transports the surface waves through the bulk velocity by Semi-Lagrangian advection with cubic interpolation clamped to the four neighbours (what river v3's ripples already did), and recombines. 512^2 at 1 m, RTX 2080 Max-Q ~100 fps; 87 % of the time is the bulk / surface decomposition (128 diffusion sub-steps). Limits: no breaking, waves can pass through thin boundaries (FFT), linear surface waves only. River v3 needs no decomposition (its steady flow and its waves are separate already): only the surface-wave half is taken.

**VERIFIED (tests/run_ripple_test.bat, new dispersion check):** standing waves of 0.16 / 0.32 / 0.64 / 1.28 m keep the period of real water at 0.3 m depth (0.318 / 0.452 / 0.642 / 0.954 s) to 0.0 % (spectral step, no numerical dispersion). Walking leaves a dispersive train of crests; a leg in a 1 m/s current sheds nested V crests (1.1 -> 4.5 mm on the arms 1 m downstream vs the two-speed version); bounded, settles.

**VERIFIED (human screenshots 2026-10-09, round 7 build):** white soft glows 1-2 m wide over the river at rocks, banks and legs: river v3's mist puffs (our spray PS), many faint ones piling up at every impact (brightest against the light). River hits now throw no mist (river_spray_cs); the drops (Fox's own Liquid2Final look) stay.

### River v3 round 8 (2026-10-11): sun shadows on the water (human: "edges differ from the ground")

**VERIFIED (code):** Fox's river shader (and our exact port) takes ONE hardware 2x2 comparison tap in the shadow atlas at the interpolated cascade-0 position, lit = (1 - tap)^2, then its range fade and the material's shadow rate with a 30-70 m distance correction (`water_common.hlsli` `WFoxSunShadow`, `river3_surface_ps.hlsl`); our ocean took nine such taps at the rest position. The ground is lit by our sun pass copy with Fox's 4-tap dithered filter plus the contact-hardening filter (`sun_shadow_soft.hlsli`). The lighting work never modifies the atlas or `cPSLight` (`g_sunShadowSrv` is only a captured reference), so the mismatch is in the water shaders. At Fox's river and ocean draws the pixel stage binds only b0 b2 b3 b4 b5 (exports `river_africa_walking_river` EID 14773, `water_river_afegan` 35744+, `water_ocean_mb_oceanone`); our b8 (cRiverSim) and b12 (cMgsvcsWater) leave **b9 free** for the sun settings.

**VERIFIED (fxc, /WX):** the river surface with the filter compiles in 3.0 s (v3) / 0.2 s (port), the near ocean PS in 22.3 s, the far one in 5.9 s, the v1 river in 0.9 s: no compile-time trap.

**VERIFIED (emulator, `tests/emu/run_river3_surface.bat` + `shadow_diff.py`, Afghanistan pool 2560x1440):** port checks unchanged (0 of 518 400 and 0 of 3 686 400 pixels off by more than 1/255; the whitewater port too). Shadow term alone on 2 159 916 river pixels: 1-tap mean 0.963 (1.0 % in shadow: that spot has little shadow on the water, the cliff shadow lies on the rocks); Fox's 4 taps change 0.35 % of the pixels, the soft filter 0.47 %, both with a mean shift of 0.000 and the dark area within 1 % (70 484 -> 70 913 dark pixels in the 600x340 window round Snake): the shadow stays where it was, only its edge changes. Side by side (`captures/results/emu_water_river_afegan_ours_shadow{1tap,fox,soft}.png`): 1 tap = stair-stepped outline of Snake's shadow on the water, 4 taps = smooth outline, soft = a penumbra that widens with the distance from his boots, as on the ground.

**NOT verified:** in game (the ocean path only runs there), the cost (`river v3 gpu` before / after), and whether Fox's low river shadow rate (the port keeps it) still makes the shadow too faint to judge; the shadow debug view is emulator-only.

### Water consolidation (2026-10-11): one reflection march, what fxc refuses

**VERIFIED (fxc 10.0.28000, `/O3 /WX`):** a helper that marches Fox's depth and returns the hit uv compiles, but any `Texture2D.SampleLevel` in the CALLER at that uv raises X4000 "use of potentially uninitialized variable (<caller name>)", with the helper written as out parameters, inout parameters, a struct return, a packed float4 return, with or without `break`, with or without a texture parameter, with the loop bound as a literal, and with `#pragma warning(disable: 4000)` at the call (ignored). Reading the uv or confidence without sampling compiles; sampling inside the helper compiles. So shared fetch-at-hit helpers must fetch the colour themselves (`WSsrTrace`).

**VERIFIED (emulator, `EMU_PS_DEFS=...;MGSVCS_R3_SSR_DEBUG=1`, both captures):** river v3 with `WSsrTrace` renders the SSR debug view and the full v3 frame bit-identical to the inline march (0 of 518 400 and 0 of 3 686 400 pixels differ). **VERIFIED (ocean preview, 2560x1440 synthetic strut):** the ocean's old screen-space march vs `WSsrTrace`: 0.22 % (wind 12) and 0.28 % (wind 6.5) of the pixels change by more than 2/255 in the frames with SSR on, max 90, identical elsewhere; the strut's reflection stays in place (before / after strip checked). The near ocean PS compiles in 4.9 s with the shared march, 22 s with its own.

### River wet banks (2026-10-12)

**VERIFIED (headless listing, `river_africa_walking.rdc`):** the sun pass is EID 14308 (`94ebfb...`), the lighting combine EID 14393 (`b94d...`); exported with the river draws as `captures/emu/river_africa_walking_combine` (MGSVCS_EIDS=14308,14393,14686-14863), so the combine can be replayed against the river solver dump of the same frame.

**VERIFIED (emulator, `tests/emu/run_river_wet.bat`):** with the wet map from the dump, our combine changes 6.4 % of the frame with the water hidden and 0.3 % with it drawn, 99.8 % of the changes darker (max 30/255): the waterline band along the banks, the base of the boulder, the grass edge; the river bed and far ground unchanged. 43.6 % of the 64 m window has river water within 1.25 m; wet top 11 cm (median) above the surface on this calm, flat reach (no foam, no waders in the dump).

**VERIFIED (fxc, same load):** the GI combine compiles in 65 s without the wet branch and 67 s with it; alone it takes ~40 s (the combine is already the slowest shader the plugin compiles at start).

### River eddies (2026-10-12)

**VERIFIED (river dump of the Africa walking capture):** authored speed on the water cells p50 1.0 m/s (p95 1.5), solved speed p50 0.94 (p5 0.08); the wake indicator `(1 - |v|/|a|)^2` is above 0.2 on 1 862 of 12 094 water cells: behind the boulders, along the banks (bank taper) and behind Snake (counted as an obstacle in the dump).

**VERIFIED (emulator):** the frame emulator builds river v3's surface map (water fraction, tilt, foam) only with `EMU_R3_OVERLAY` set; without it the surface shader's flow-following, deformation and foam are all off (`surf.z` = 0). `EMU_R3_FOAM` is not a switch (the foam runs with the overlay unless `EMU_R3_NOFOAM`). With it: eddies change 11.6 % of the still frame. The wet-bank test (`tests/emu/run_river_wet.bat`) had run without foam for this reason; rerun with it: 8.7 % of the frame changes with the water hidden (was 6.4 %), wet top median 11 cm, p95 15 cm, max 52 cm (the boulders the current throws foam at).

### Waterfalls (2026-10-12): what Fox draws, the plunge

**VERIFIED (`captures/emu/water_river_afegan`, vertex buffers):** the Afghanistan waterfall is the river surface mesh EID 35752 (`ac5c`, VS `9221`, 85 triangles: flat top 295.6 m, lip 291.27-291.50 m at normal y -0.59, a vertical section at normal y -0.02 from 291.27 down to 284.56 m) with Fox's whitewater layer `e6fc` drawn on the same mesh (EID 35816); the pool is a flat `ac5c` mesh at 287.01 m (35763), so the sheet reaches 2.4 m under the pool surface. An upper cascade (35744) has a vertical section 293.3-300.0 m. The other `e6fc` draws in this frame are seven flat 16-triangle patches at 286.95-287.19 m on the pool. Seen from above a vertical triangle covers 0.39 m2 (~1.6 cells of 0.5 m): too thin to rasterise into the river map reliably, hence the plunge test on the river grid (a drop to a water cell within 1 m).

**VERIFIED (synthetic weir on the Africa dump):** foam at the foot 0.81 (no weir 0.00) over 120 cells, 0.73 / 0.70 / 0.35 / 0.18 / 0.09 / 0.05 / 0.02 at 0-6 m downstream; elsewhere 0.0117 vs 0.0113. Waves (`tests/run_wave_test.bat`, `WAVE_STEP=8,3`, no wader): finite, peak 0.113 m, mean |h| 6.2 mm at the foot, 0 at 8 m and beyond.


## UI files (photo-mode menu recon, 2026-10-11)

Unpacked with GzsTool v0.6.0 (Atvaark, MIT) from copies in `game_dumps/qar/` (game folder untouched).

**VERIFIED:** MGSV has the same Fox UI file family as P.T. (pt-pc `docs/formats/ui.md`): `LayoutAsset/*.uilb`, `ModelAsset/<name>/Scenes/*.uif` + `*.uia`, `GraphAsset/*.uigb`, all inside `.fpk` packs. `master/0/00.dat` alone holds 614 `.uif` (e.g. `mb_common/UI_mb_cmn_menutitle.uif`, `UI_mb_cmn_pop_*`, in `Assets/tpp/pack/mbdvc/mb_dvc_top.fpk`).

**VERIFIED:** fonts are loose in `master/data1.dat` under `/Assets/tpp/font/` (`font_def_ltn/jp/rus`, `LatinFont`, `KanjiFont`, `russian` `.ffnt`). `font_def_ltn.ffnt` matches pt-pc's FFNT layout exactly: `FXFT` v1, `GLYP` + `FTDT` entries, em 60, pad 0, 186 glyphs, all on bit plane 0, 512 x 512 x 8-plane texture. `tools/ffnt_preview.py` renders correct text with it.

**VERIFIED (header only):** MGSV `.uif` has magic `UIF ` but version u16 `0x0202` (P.T. `0x0102`); the header field layout still needs checking against pt-pc's table before parsing nodes.

**VERIFIED (2026-10-11, `tools/uif_dump.py`):** MGSV `.uif` header fields sit where pt-pc documents them (node count 0x0A, node table 0x10 of {u16 id, u16 type, u32 offset}), but a node record is **76 bytes** (P.T. 80): u16 parent, u16, u16 flags, u16 flags2, f32[2] size, f32[2] scale, f32[4] rotation, f32[4] translation, **f32[4] colour at +0x38** (no draw-order float), i32 at +0x48 (-1, or a value that looks like a palette reference: not decoded). Extra parameter tables between the nodes and the data block are not decoded.

**VERIFIED (pause menu, `chunk0.dat` > `/Assets/tpp/pack/ui/ui_default_data2.fpk`, `ModelAsset/sys_pause`):** `UI_sys_pus_mnu_bg` = two full-screen meshes, black a 0.64 and grey 0.15 a 0.64; `UI_sys_pus_slct_body` = cursor bar mesh white a 0.65, row text 630 x 22 white a 0.90, second mesh white a 0.70; `UI_sys_pus_ttle` = title text plus red / green / blue copies offset by ~0.001-0.002 (the chromatic title).

**VERIFIED (palette, `chunk0.dat` > `ui_resident_data.fpkd` > `GraphAsset/Common/data/common_art.fox2`, `tools/fox2_dump.py`, fox2 layout per pt-pc):** `common_col_palette` has 70 named colours (full list via the tool). System menus: `cmn-sys-txt-base` 1 1 1, `cmn-sys-frame-base` 0 0 0, `cmn-sys-cursor-frame-base` 1 1 1, `cmn-sys-txt-dropshadow` 0 0 0; iDroid: `cmn-mb-bg-base` 0.05 0.25 0.35, `cmn-mb-txt-base` 0.95 1 1; `cmn-col-new` 1 0.9 0.2. `common_fnt_palette`: `cmn-hud-sys-S/M/L` 16 / 20 / 24 px, textSpace 0 / -1 / -1.

**VERIFIED (photo mode log 2026-10-21, two sessions):** the camera struct's zoom value (+0x0C, IGCS "FOV") **is a focal length in mm on a smaller frame**. The view's 35 mm-equivalent focal length (12 mm x `m_projection[1][1]`, cPSScene row 5) is 1.777 x that value (21.0 -> 37.3 mm, 23.1 -> 41.1 mm, vertical FOV 35.6 / 32.6 deg). That puts Fox's frame about 13.5 mm tall (24 / 1.777). Fox's DOF struct focal length (+0x110) held the same value as the zoom in both sessions, so the DOF uses the same units.

### DLAA 2026-10-11 — lessons from pt-pc (P.T. port, MIT, `docs/upscaling.md`) applied

**VERIFIED (River Africa capture; `tools/rdc_dump_small_texture.py` EID 1568 t15; RDEF names of 62 G-buffer PS dumped with `tools/rdc_dump_shader_bytes.py`):** MGSV has P.T.'s `g_tex_mesh`: 52 of 62 G-buffer pixel shaders bind it (t15, `g_samplerPoint_Wrap` s8) and sample it at `SV_Position.xy * 0.125`; the shader discards when `fade < tex.x` or `alpha < tex.w * cb0[0].w`. Texture: 8x8 `B8G8R8A8_UNORM`, every texel B = G = 1, A = 64, R = 4 * Bayer rank + 1 (all 64 ranks once). So the dithered fade/alpha edges are a screen-fixed 8x8 pattern: FXAA hides it, a temporal AA keeps it (our "foliage dots under DLAA"). Lighting PS also use a screen-fixed `ditherOffset2x2` (shadow taps; P.T. has the same and cycles it per frame) — not touched yet (would need our own sun/light PS copies).

**Built (untested):** `[dlaa] dither_rotate = 1` makes that one texture updatable at creation (identified by content, Usage IMMUTABLE -> DEFAULT) and rewrites R each DLAA frame with rank + 39*n mod 64 (pt-pc's step); Fox's pattern is restored when DLAA stops (F6/stall). `[dlaa] preset = default|k|l|m` (NGX DLAA render-preset hint; SDK + runtime 310.9.1 have L/M). `[dlaa] cut_reset = 1`: history reset when the eye moves > 3 m or a view axis turns > 45 degrees in one frame (pt-pc rule).

**pt-pc facts that confirm ours (LIKELY, third-party measured):** jitter sign `InJitterOffset = +jitter` with content moving by +jitter (ours); MV = previous - current, scale in render pixels/UV (ours, pixels, scale 1); DLSS 4 models ignore the bias-current-colour mask (NVIDIA guide 3.15) -> `object_bias` is a no-op with preset K (it is already off with float velocity). Real SR upscaling needs the scene rendered smaller (they own the renderer; for us = Nexus 2615's exe RVA hooks) - not in scope.

**VERIFIED (game log, three DLAA sessions 2026-10-11; human: "very small jitter on still objects, parts blink blank", later "geometry turns black, jittery bark"):** DLAA's history was being reset about every 2 s: session A 11 `camera cut` + 21 `jitter off` resets in 3581 DLAA frames, session C 9 + 2 in 1154 frames. Velocity draws : FXAA draws : DLAA runs = 1 : 1 : 1 (no second view), so the "cuts" came from the camera block captured at the velocity draw jumping > 3 m and back (two consecutive cuts logged twice). Each reset = one raw jittered frame (the blink) then seconds of rebuilding history (shimmer on fine detail such as bark). The jitter-index fix of 2026-10-06 holds: object velocity matched DLAA's jitter in 127/205 probe lines (was 4/188). Built: no reset on a jitter on/off flip, cut must hold for two frames, heartbeat window 1000 ms; `dither_rotate` off by default (added 2026-10-11, the only other new feature when the blinking started; HYPOTHESIS for "geometry turns black": fading/LOD objects flip between object and background each frame). Diagnostics: nested scene-cb Maps are now tracked (one slot lost the second of back-to-back Maps), and a `dlaa health` line every 5 s (cuts / bounces / stale uploads / untracked maps / main-view draws the jitter cannot reach, by VS hash). Also fixed: with DLAA jitter on, the voxel world's DrawIndexedInstanced hook was skipped (instanced geometry missing from AO/GI since 2026-10-09); it now jitters inside its own hook.

**2026-10-11 21:30 — black screen at start (human):** both sessions of the 20:07 build never reached FXAA (260 s and 40 s; Fox's sun / AO / combine drew 60 FPS), while the two sessions of the previous build played (9080 and 5689 FXAA frames). Of the three changes in that build, the exposure value read from both back-to-back scene Maps only feeds a menu readout, and the census only logs; the behaviour change was installing the voxel world's DrawIndexedInstanced hook under DLAA jitter. **LIKELY cause, reverted** (21:30 build): the voxel hook stays off while DLAA jitter is on, as before 10-11. Not proven; if black persists with this build, set `[dlaa] enable = 0` to clear DLAA entirely.

### Upscaling / frame generation feasibility (2026-10-22, desk check, nothing built)

- **VERIFIED (header read, pinned SDK `third_party/dlss-sdk`):** the DLSS frame-generation helpers (`nvsdk_ngx_helpers_dlssg_d3d.h`) only have D3D12 entry points (`NGX_D3D12_CREATE_DLSSG` / `EVALUATE`) plus Vulkan; no D3D11. DLSS SR on D3D11 is the call DLAA already makes (`NGX_D3D11_CREATE_DLSS_EXT`, `mgsvcs_dlaa.h` sets `InWidth = InTargetWidth`; SR = a smaller `InWidth`).
- **LIKELY (web, NVIDIA Streamline page + Skyrim Community Shaders FG mod):** DLSS-G officially needs DX12; the DX11 mods pin an older Streamline + older DLSSG DLL. NVIDIA Smooth Motion (driver-level, NVIDIA app) reached RTX 40 in Aug 2025 and covers DX11 games.
- In-plugin FG would also need the Present hook, which crashes beside IHHook (ADR-0008). SR needs Fox to allocate its scene targets smaller (Nexus 2615: 4 exe RVA hooks, `reference/prior_art/mgsv_dlss_2615.md`); 17 plugin files match Fox buffers by width / viewport today. The Nexus 2615 developer package is no longer on disk.
- **2026-10-26: partly superseded** by "Phantom FX (Nexus 2672)" below: FG without a Present hook.

### Phantom FX (Nexus 2672): frame generation and DLSS SR on this exe (2026-10-26, desk read, nothing built)

Full notes: `analysis/phantom_fx_recon.md`. Source: github.com/teemupynnonen/mgsv-phantom-fx (MIT), a ReShade add-on for Steam 1.0.15.4. ADR-0059 amendment 1.

- **VERIFIED (their source):** FG with no Present hook. A detour on DXGI's `IDXGIFactory::CreateSwapChain` (slot 10, address read from `dxgi.dll`'s file) gives the game a stand-in `IDXGISwapChain4`. Its back buffer is a shared D3D11 texture. A D3D12 device copies it into a real flip-model swap chain made through Streamline (or AMD's FG swap chain), under a shared `ID3D11Fence`. Reflex markers sit on the main loop's frame start `0x7F840` / end `0x7FDB0`.
- **VERIFIED (their source):** render size changes live through one detour on the renderer's per-frame step `0x24C220`: wanted size `+0x188`, flags `+0x198` (2 = rebuild, 4 = follow display). Fox rebuilds its targets via `0x24B2A0`. The HUD target shrinks with the scene: they redraw `Tonemap` + `Draw2D` + `GammaControl` on an output-size copy. 60 fps cap: `SetGameFrameWaitType` `0x81090`, `Auto` wait hash swapped for `Variable`.
- **VERIFIED (IHHook source `D3D11Hook.cpp`):** IHHook's Present detour calls `GetDevice(ID3D11Device)` unchecked, then its D3D11 ImGui.
- **LIKELY:** under a stand-in, the D3D12 presents reach that detour and crash it, and IHHook's overlay stops drawing. **HYPOTHESIS:** whether our `.asi` loads before the game's `CreateSwapChain`. Tests: ADR-0059 U4a.
- **VERIFIED (static, 2026-10-26, `tools/verify_pfx_addresses.py` on our Steam `mgsvtpp.exe`, PE timestamp 0x6A4CB898; report `analysis/pfx_address_check.md`):** 25 / 25 of Phantom FX's scene / loop addresses match. 13 code prologues byte for byte, each a .pdata function start: visibility tests `0x22C6F0` / `0x22C8B0`, object brush ctors / dtors `0x483460`..`0x483B20`, loop frame start / end `0x7F840` / `0x7FDB0`, renderer step `0x24C220`, `SetGameFrameWaitType` `0x81090`. 9 vtables in read-only data whose first four slots point into code (manager, group, model, resource, texture manager / handle, registry, brush, block). 3 writable globals (texture manager, registry, model type). Their in-memory layouts (offsets) are not checked statically: ADR-0069 L1a's census tests them in game.

## Ground recon (footprints, ADR-0043, 2026-10-12)

**VERIFIED (`tools/rdc_find_ground.py` on materials-frame3483, desert soldier; shader names read from the DXBC):** the G-buffer pass (EID 127-10406, RT0 2268 / RT1 2271 / RT2 2274, all viewed `B8G8R8A8_UNORM`, depth 2253 D32S8) draws `NewTerrain_Depth` (pre-pass), the models (`fox3ddf_*`: blin, skin, hair, eye, grass `fox3ddf_fast_wave2_clone` 6910…, leaves, translucent), then the terrain `NewTerrain_PackedMaterial[_Near]_ps` (4ee9adc038d68116 / b712a123bdfffa62), then four decal families blended (SrcAlpha / InvSrcAlpha, write masks rgb, rgb, rg) into the same three targets: `fox3ddf_blin_decal` (f35d…, 42), `NewTerrain_Decal` (c008…, 169), `NewTerrain_DecalOrthogonal` (3756…, 7), `DecalOnModel` (b604…, 8). No footprint decal on dry ground in this frame. Then `DownSampleDepth`, the object-velocity pass (`GBufferVelocity` 2816… / `GBufferMaskedVelocity` af58…, EID 10518-11490, target 2277, stencil Replace ref 1), `MotionBlurCameraVelocity` (6c37…, EID 11543), SSAO (`SSAOLineIntegrals`), SH ambient, shadow maps, sun (16989), combine (17074).

**VERIFIED (stencil probe, 247 pixels):** at the end of the G-buffer the stencil is 0 on terrain, models and sky alike (models write 0 with Replace, terrain leaves the cleared 0); after the velocity pass it is 1 exactly on moving pixels. The stencil cannot tell terrain from models. The material index can: ground 19 / 20 (117 of 152 ground samples), grass 43, soldier 100 / 107 / 109 / 118 / 129 / 164.

**VERIFIED (cPSScene at the camera-velocity draw vs the sun draw, same frame):** rows 8..11 at the camera-velocity draw hold the *previous* projection-view (they equal rows 0..3 to 4 digits), and the inverse view (camera to world, translation = `m_eyepos`) sits in rows 16..18; in the sun pass the inverse view is rows 8..10. `projParam` (21) and the centre offset (28 = 0) are the same.

**VERIFIED (`tests/ground_check.py` on the dumped inputs of EID 11543, `tools/rdc_dump_ground_inputs.py`):** with the inverse view from rows 16..18, Fox's deferred position formula puts the eye 1.55 m above flat ground (y 301.84 to 302.16 m within 20 m); materials {19, 20, 21, 25, 42} and not moving select the terrain round the soldier (bushes, far cliffs excluded); moving pixels are 0.04 to 1.54 m above the local ground; the 10 cm contact band selects exactly the two boots (2761 pixels). A wind-animated tree is "moving" down to its trunk base (handled by the "seen free" rule, ADR-0043).

## Terrain layers (footprint surface types, ADR-0043, 2026-10-12)

**VERIFIED (disassembly of `NewTerrain_PackedMaterial_ps` 4ee9adc038d68116; `tools/rdc_dump_terrain_layers.py`):** the terrain pixel shader reads a tile map (t4 128x128), a material weight map (t6, 1024x2048 BGRA8) and a material select map (t7, 128x128 BGRA8: 4 layer ids per texel), keeps the two strongest of the four layers, and blends their tiles from 4x4-layer atlases (t0 albedo BC1 2048^2, t1 normal BC3, t2 SRM BC1; layer L at tile column L % 4, row L / 4). The material index it writes to RT2 (`o2.z`) is `inMaterialIndicesTexture` (t8, 16x1, R channel = stored byte 2) at the **dominant** layer: the G-buffer index of a terrain pixel is the class of its top layer.

**VERIFIED (layer tables + atlas tiles, labelled by eye from the atlas images, scratch only):**

| index | Afghanistan (materials-frame3483, water_river_afegan: identical tables) | Africa (water_River_africa, rain_africa: identical) |
|---|---|---|
| 20 | layers 0 1 2 4 5 9 10 12 13: sand, dusty dirt, sandy gravel | not used |
| 21 | layer 14: dark soil | layers 0 1 3 4 5 6 7 9 11 13 14: red earth, dark wet soil, dry grass litter, grassy red earth |
| 19 | layers 3 6 11: bare rock, rock slab, stones | layers 2 12: pebbles, rocky gravel |
| 42 | layers 7 8: grass | layers 8 10: grass |

So the G-buffer index separates sand / soil / rock / grass on both maps, but not mud from dry soil (Africa's dark wet soil and red earth are both 21). Finer classes need the dominant layer itself (select / weight maps + a per-map layer table).

## Road decals (footprints on roads, ADR-0043 amendment 2, 2026-10-12)

**VERIFIED (`tools/rdc_decal_coverage.py`, materials-frame3483: G-buffer RT0 / RT2 dumped before the first decal and after each decal run, diffed):** the dirt road is painted by `NewTerrain_Decal` (c008…, 117 + 38 + 14 draws in three runs) and its road edges by `NewTerrain_DecalOrthogonal` (3756…); `fox3ddf_blin_decal` (f35d…, 42 draws) paints rock strata on the cliffs; `DecalOnModel` changed no pixel here. Under the road decals the material index stays the terrain's (27810 of 27814 pixels = 20, sand), because the decals' RT2 write mask is rg only. Human report 2026-10-12: footprints on roads. Fix built: each Fox terrain decal draw is replayed into a road mask (alpha = max decal opacity, o0.a: LIKELY the blend alpha, Fox blends RT0 with SrcAlpha), and softness under it drops to `soft_road` (0).


## Hit messages in game Lua (hitmarker recon, 2026-10-13)

**VERIFIED (static read of the shipped Lua, `game_dumps/qar/data1_dat/Assets/tpp/script/lib/`):** every lib in `Tpp.requires` with an `OnMessage` receives all engine messages (`TppMain.SetMessageFunction` over `Tpp._requireList`). `GameObject` messages `Damage (gameId, attackId, attackerId)`, `HeadShot (gameId, ?, attackerId, HeadshotMessageFlag)`, `Dead (gameId, attackerId, ?, DeadMessageFlag)`, `Unconscious`, `Neutralize (gameId, sourceId, NeutralizeType, NeutralizeCause)` exist; the shipped code filters the player's own hits with `Tpp.IsPlayer` / `Tpp.IsLocalPlayer`. IHHook r25 resolves the Lua 5.1 C API for 1.0.15.4 (hooks `luaL_openlibs`, `lua_load`, `lua_pcall`) but exposes no plugin API. Per-message timing/frequency: **HYPOTHESIS**. Details and route choice: `analysis/hitmarker_recon.md`.

**VERIFIED (static, 2026-10-13, `tools/verify_lua_addresses.py`):** IHHook's (MIT) Lua 5.1 C API address table for 1.0.15.4 EN matches `mgsvtpp.exe` (59/60 semantic checks + 11 confirmed via callers; Steam and offline exe identical). The code section is named `.xtext`; internal `index2adr` = 0x141a136a0. The exception is IHHook's `lua_newstate` (0x141a16510), which is the inner 3-argument function; the real `lua_newstate` is 0x141a16500. Table: `analysis/frames/lua_api_addresses_1_0_15_4.md`.

**VERIFIED (IHHook source `Hooks_Lua.cpp` CreateHooks + in-game run 2026-10-14):** at runtime IHHook r25 has MinHook jumps on the prologues of `luaL_openlibs`, `lua_newstate`, `lua_newthread`, `lua_load`, `luaL_loadbuffer`, `lua_atpanic`, `lua_error`, `lua_pcall`, `lua_cpcall`. Our hitmarker bridge's prologue check refused because of `luaL_loadbuffer` (nothing patched, game fine); the bridge now accepts a jump there (ADR-0046).

**VERIFIED (in game 2026-10-14, hitmarker bridge ADR-0046, `mgsvcs_core.log` lines 246304-247854):** bridge patched 5/5 `lua_load` sites, added `MgsvCsHit` to `Tpp._requireList`, and logged 24 GameObject messages over three soldiers (game normal; all on one script thread).
- `Damage(target, attackId, attacker, ?)`: one per bullet that connects (140-300 ms apart = rate of fire); attackId 366 for the human's gun, attacker 0 = player, a3 = 4.
- A kill is one burst < 1 ms apart (same frame): last `Damage` -> `Dead(target, attacker, ?, flags)` -> `HeadShot(target, attackId, attacker, flags=4)` only for a headshot kill, else `Neutralize(target, source, type, cause)`.
- Knock-down by lethal fire: `Damage` -> `Unconscious(target, attacker, ?)` -> `Neutralize`; no `HeadShot` for those hits.
- `Tpp.IsPlayer` is true for 0, 4 and 366 (non-gameId values): only meaningful on the attacker argument. **LIKELY:** gameId type = id >> 9 (soldiers 1087/1093/1223 -> 2, matching `GameObject.GetTypeIndex`).

## Post chain and the film look (ADR-0047 recon, 2026-10-14, `tools/rdc_find_post.py`, 4 captures)

**VERIFIED (all four: sky_sun_clear_day, sky_sun_low_day, sky_twilight_africa, light_campfire_night; `analysis/frames/rdc_post_*.txt`):** order after lighting is FILTERLUT pack `be56800959ea9697` (`ColorCorrection_BlndLut_Tex_Tex_ps`: blends `inBaseLut0` + `inBaseLut1`, both 16³ BGRA8; `cPSMaterial[0]` = 1, 1.11, 1.05, 1 in all four) -> grade `47d41359f6b415ce` (`Tonemap_ps`) -> FXAA `b728ad3ba40157d9` -> HUD (`Draw2D_ps` `194a8c02df0ee052`, `Draw2D_Ui2_BL_ps` `d7f0ff9cec9920e1`, `Draw2D_Border_ps` `d3703b2da5510576`, alpha / additive blends, same target) -> `GammaControl_ps` `4ec0a8a72d2b4f2c` (our "blit") -> R8G8B8A8_SRGB swapchain. So anything that must not be smeared by AA and must not touch the HUD goes between FXAA (our SMAA / DLAA slot) and the first Draw2D.

**VERIFIED (offline re-run of Fox's grade from the dumped inputs vs the dumped output, `tests/film_preview.py`):** `inBloom` is read through an **sRGB view** (hardware decode on sampling): with the decode the re-run matches the game within 0.3-0.7 / 255 mean on all four; without it, 14-17 / 255 on the sunny frames. (Our grade copy samples Fox's own SRV, so it was always right in game.)

**VERIFIED (dumped `inImage`):** the grade input's alpha is **0** everywhere on the day capture: the HDR luminance the combine writes (`sqrt(L/32)`) does not survive to the grade. Highlight brightness at the grade is only what the 8-bit display value says.

**VERIFIED (dumped strip, both day captures identical):** Fox's blended LUT is not neutral: grey axis 0.13 -> 0.075, 0.40 -> 0.36, 0.53 -> 0.55, 0.80 -> 0.95, 0.87+ -> 1.0 (a strong S-curve that clips the top eighth), plus colour moves (a saturated blue 0.2/0.2/0.8 -> 0.15/0.23/0.64; slight green in dark greys). Mean |LUT - identity| 0.058.

**VERIFIED (sky_sun_clear_day capture, API order around the grade):** Fox binds the grade's SRVs (EID 8552) before its shader (8556), draws (8561), then **copies the graded target over the grade's input** (`CopyResource` 2221 -> 2224, 8562) and binds FXAA (8567), which reads 2224. So the grade's input is only "the game's image" up to the grade draw; anything that reads the input slot after the draw gets the graded (film) image. The film meter and halation first read it at the next PSSetShader (= after the copy): a feedback loop, the in-game print looked stronger than the reference. Fixed 2026-10-14: both read it at the grade bind.

**MEASURED (2026-10-15, E3 2013 demo frame vs `dof_cut_frame6242`, the same spot in today's game, film off; mean sRGB per area):** sky 46/131/178 vs 166/205/217; distant hills 70/123/143 vs 126/158/163; canyon shade 65/72/70 vs 105/105/98; sunlit cliff 174/171/156 vs 233/211/176; sunlit path 120/116/108 vs 117/114/99. Direct sun on the path is nearly the same; the release differs mostly in sky, distance and shade (haze / ambient lifting them toward pale blue-white) plus a warmer tint. A grade gets the sky and hills close (E3 2013 filter, dE 18.5 -> 13.6); shade and distance stay brighter (needs less haze, Atmosphere page).

**Film model data (not game data):** Kodak 2383 characteristic curves and dye spectra digitized from Kodak H-1-2383 (2022) into `tools/data/film/` (threshold trace above D 0.75, sub-pixel ink centroids in the toe; D-min R/G/B 0.05/0.05/0.10). Check: the three dye curves x 1.1 reproduce Kodak's printed visual-neutral curve within 0.03 D from 400 to 720 nm.

**VERIFIED (human 2026-10-14, "Works great!"; log `hitmarker: overlay ready` + 51 hit messages):** the hitmarker overlay (ADR-0046) shows in game at the reticle, drawn after Fox's final blit (on top of the HUD). The screen centre is where the reticle is (no offset reported).

## Depth of field (recon 2026-10-15, `tools/rdc_find_dof.py`, 3 captures; details `analysis/dof_recon.md`)

**VERIFIED (Fox HLSL from the shaders' SDBG chunk + `rdc_dof_{sky_sun_clear_day,light_campfire_night,materials-frame2406}.txt`):** Fox runs DOF in every frame, gameplay included, as 8 fullscreen PS draws between the bloom build and motion blur. The draws: `DepthOfFieldBlurRatio` `a4cc73f29a69b274` (CoC into scene alpha, writeMask 0x8, then `CopyResource` to the SRV copy) -> `DepthOfFieldBlurRatio_Downsample` `bed4b174bcaf26a3` (960x540) -> `DOF_0_BlurRatio_Downsample` `5153e7fdb7a8f13a` x2 (480x270, 240x135; near CoC max-dilated) -> `DOF_0_BlurLensFarMultiPass` `6e9478cc40a8a66b` x2 (480x270) -> `DOF_0_BlurLensNearMultiPass` `4f2ac8991644324c` x2 (240x135) -> `DOF_0_UpSample` `6dcb18aac1280972` -> `DOF_0_ImageBlend` `223322ed5a0638a2` (full res, alpha := 1). All BGRA8 LDR. It is a **gather** (centre + 6-tap hexagon, two passes), not sprite scattering (AGENTS.md:510 is wrong for this build).

**VERIFIED:** CoC = `clamp(w * (z - focus)/z, -1, 1)`, near side multiplied by `localParam[0].z`, where `localParam[0]` = (focus m, unused 30, near gain, w). Gameplay = (8.75, 30, 0.036, 1) with the far blur radius 0 and the far blend capped at 0.18. Helicopter close-up = (0.9, 30, 0.31, 1), far max radius 9.3 px @1080p. **LIKELY:** the blur radius params are `t = 1/M`, `x = (M-1)/2` (M = max CoC in low-res px; exact fit on far and near). **OPEN:** how photo-mode focal (+0x110) and f-number (+0x124) map to these values; capture recipe in `analysis/dof_recon.md` §6.

**VERIFIED weaknesses:** the CoC overwrites the HDR luminance in alpha, so highlights (1,804 px at 255 in the campfire frame) blur as clipped LDR. Unweighted far taps put a halo around in-focus silhouettes (Snake vs sky). The dilated near CoC replaces sharp background next to foreground blades with the 1/8-res image. The photo-mode overlay's near limit (`photo_focus.hlsl`, thin lens 0.03 mm) does not match Fox's near gain; far side unverified. Recommendation: leave gameplay DOF; replace it for photo mode as an opt-in HDR layer with its own ADR.

**Cutscenes (VERIFIED, 6 shots of `dof_cut_frame*.rdc`, `analysis/dof_recon.md` section 8):** a separate chain, `DOF_Scatter*` (bake `971f77fd83bf5c66` ... final `7e121273c301f9d1`): real sprite-scatter bokeh in RGBA16F at half res, round 64x64 aperture texture, CoC = `localParam[3].z * (z - focus)/z`. Fox's HDR highlight expansion is in the shader but its cap `localParam[2].y` is 0 in every shot. LIKELY: one fixed lens per cutscene with focus pulled per shot (5 shots fit `scale = 4.08/(focus - 0.0295)`), one close-up uses ~1.8x. Sprite aspect comes from `localParam[2].xy`, so oval (anamorphic) bokeh is a VS/cbuffer change.

## Terrain vertex shaders ported (footprint tessellation, ADR-0043 amendment 4 step T0, 2026-10-16)

**VERIFIED (disassembly of the four terrain VS, `tests/emu/run_terrain_vs_emu.bat` on materials-frame3483 EIDs 127 / 7530 / 7569 / 12997, exported with `tools/rdc_export_draws.py`):** `NewTerrain_PackedMaterial_vs` (63e7…) and `_Near_vs` (71a3…) are the same code, as are `NewTerrain_Depth_vs` (d5c4…) and `NewTerrain_Shadow_vs` (0ea3…). Colour pass outputs: TEXCOORD0 = map uv twice, TEXCOORD1.x = distance fade `pow(saturate((|eye - world| (y scaled by localParam[3].z) - [3].x) * [3].y), [3].w)`, TEXCOORD2.yzw = height-atlas uv + tile lod, TEXCOORD5 / 6 / 7 = view-space tangent x, negated tangent z, normal (finite differences one atlas texel either side, `step = 2^lod / 32 / materials[0].xy`), SV_Position = projection x viewWorld x local. Depth / shadow outputs: COLOR0 = (1, 0, 0, 1), TEXCOORD0.x = clip z / w, SV_Position. Our port `src/shaders/custom/ground_terrain_vs.hlsl` (`vs_base`, `vs_depth`) has the same output signature register for register; stream-out comparison of every output on 96 + 96 + 6144 + 384 vertices: all non-position outputs bit-identical, SV_Position within 1.1e-6 of w. RESULT PASS. The near patch (`_Near`, EID 7569) is the full 32 x 32-cell grid (6144 indices); farther patches are LOD pieces (96, 384 indices).

**VERIFIED (T1, `tests\emu\run_terrain_tess_emu.bat`, same export, 2026-10-16):** our VS + HS + DS (`ground_terrain_vs.hlsl` with TERRAIN_TESS) on the near patch (EID 7569): (A) tessellation on, no prints: the same 138847 pixels as Fox's depth VS (winding and culling right); 4048 edge pixels differ by at most 877 ulp = 9 mm at about 157 m (5.8e-5 of the distance): the tessellator emits each triangle's corners in another order, so the fill rule hands some shared-edge pixels to the neighbouring triangle (the `precise` keyword made no difference). Consequence: the depth pre-pass and Fox's colour pass (depth test EQUAL) must both take our path in a frame, never one alone. (B) a synthetic 0.3 m, 5 cm print in the patch: the pre-pass is dented (up to 0.216 m along the view ray at that distance) and our colour variant drawn with EQUAL over it leaves 0 holes. The two small far patches (EID 127, 7530): identical. The shadow-pass draw in the export (EID 12997) lies outside its cascade (Fox's own shader covers no pixel): not testable from this capture. **VERIFIED in game (human 2026-10-16):** real-depth prints work with the switch on.

## Grass vertex shader (grass bend, ADR-0051, 2026-10-16)

**VERIFIED (materials-frame3483; `tools/rdc_list_draws_by_vs.py`, disassembly, export of EIDs 6013 / 6068 / 6221 / 6245):** Fox's grass is `fox3ddf_fast_wave2_clone_vs` (1bd79dceb3e4db32) with PS 6910aa19d4de79af: 81 DrawIndexedInstanced draws in this frame, 12 to 84 indices x 1 to 264 instances. Inputs: POSITION (float3 in slot 0), NORMAL / TANGENT (half4, slot 1), TEXCOORD0 (half2 uv), per-instance TEXCOORD2..4 = 3 x 4 world rows and TEXCOORD5.xy = sway phase / strength (slot 3, 64 B per instance, one shared buffer with a per-draw offset). Wind: tip weight `saturate(pow(saturate(1 - v) + 1e-5, m[3].z) + m[3].w) * saturate(pow(|u| + 1e-5, m[1].z) + m[1].w)`; offset `normalize(m[2].xyz) * (strength * m[3].y * sin(phase + m[3].x) + m[2].w) * weight + weight * m[4].xyz * m[3].y`; normal leans up by `weight * m[3].y`, blended by `|sin| * m[5].w`. Projection camera-relative: `projection . (view rotation . (p - eye), 1)`. Outputs: SV_Position, COLOR0 = (1, 1, 1, strength), TEXCOORD0 uv, TEXCOORD5..7 view tangent, binormal (cross(n, t) * tangent.w), normal. No grass draw in the depth pre-pass, the sun-shadow pass or the object-velocity pass. Port `ground_grass_vs.hlsl`: identical outputs on all four draws (positions within 6e-7 of w), also with the bend compiled in and an empty trample field (`tests\emu\run_grass_vs_emu.bat` PASS).

**VERIFIED (dominant-layer replica, `tests/terrain_layer_check.py` on the terrain export + the EID 11543 ground dump of materials-frame3483, 2026-10-16):** with the select map read point-wrapped at the map uv, the weight map linear at the tile-mapped uv, and `key = floor(weight * 256) + id / 256` maximised, `layer table[layer]` equals Fox's G-buffer class on 99.978 % of terrain pixels where Fox's class is not 19 (539,133 pixels within 60 m; layers 0, 3, 5, 8 present). The 19 disagreements (38,461 px) are rock and cliff models standing on sand (the mound and the scattered stones, `layer_check.png`, scratch): models share class 19, the terrain under them is sand. So "class == table[our layer]" separates terrain from models.

## Contact from below (footprints amendment 6, 2026-10-16)

**VERIFIED (disassembly of GBufferVelocity_vs e2ecdca3ad9fbcda and GBufferMaskedVelocity_vs 54e130fd55ad719f, same position code):** SV_Position = cVSScene rows 4..7 x (cVSObject m_viewWorld rows 0..3 x skinned position); rows 12..19 serve the previous-frame position only. In this pass cVSScene rows 8..10 are the camera's world-to-view matrix (-R^T t = m_eyepos within 1 mm, materials-frame3483 EID 10518). The 67 velocity draws of that frame are plain DrawIndexed.

**VERIFIED (`tests\emu\run_under_emu.bat`, all 67 draws replayed with Fox's own bytecode and rows 4..7 = orthographic-from-below x inverse view, 1024^2 x 2.5 cm round the eye):** 605 cells covered (the soldier from below), lowest point 8 mm from the static ground (y 301.89), 86 cells within 10 cm = two elongated boot soles, toe to heel, at stance width (0.70 x 0.38 m), as seen in the depth map (scratch image).

## Ground relief from the terrain textures (POM / displacement question, recon 2026-10-19, `phase2a_field_exhigh.rdc`)

**VERIFIED (SDBG source of `NewTerrain_PackedMaterial_Near_ps`, EID 6243; `NewTerrain_PackedMaterial_ps` EID 5864 binds the same atlases):** the terrain has **no height texture**. `DecodeNormalTexture` builds the normal from `color.agb` and then recomputes z, so the normal atlas (t1, 2048^2 BC3) carries x in A and y in G; R and B are unused. SRM (t2, BC1) is read `.xy` only; albedo (t0, BC1) alpha is dropped (`outColor0 = (albedo.rgb, 1)`). Two layers blend linearly by weight (no height blend). Atlas: 4 x 4 tiles of 512, each one 480-texel period with a 16-texel wrapped border; the bottom-right tile holds the packed low mips (`AVAILABLE_MIP_LEVEL_FOR_SIMPLE_MIPMAP` 5).

**VERIFIED (mip 0 of the three atlases, per-tile stats):** the unused channels are constant on every layer: normal R = B = 0.518, SRM B ~0 (layer 11: 0.04), albedo A = 1. Nothing is hidden in them.

**VERIFIED (cPSMaterial at EID 6243):** `m_materials[2].xy` = 2048: material uv = map uv x 2048, so one texture repeat is 8192 / 2048 = **4 m** (Afghanistan), about **8 mm per texel** at this texture setting (the shader's `MATERIAL_TEXTURE_RESOLUTION` 960 assumes a 1024 tile, i.e. 4 mm at full size).

**MEASURED (height rebuilt from the normals by FFT integration (Frankot-Chellappa) per 480^2 period, scratch only):** sign convention x = A, y = -G (the swapped or flipped fields are not curl-free: residual 0.94 vs 0.10 on the ripple layers). Residual (the part of the slopes no height can make; white noise = 0.71): sand-ripple layers 1 / 9 **0.10** (ripples about 29 cm apart, 2 cm high: physically right), soft dirt layers 2 / 4 0.16-0.22 in the coarse band (wavelengths > 16 texels), rock slabs / stones / gravel / grass 0.5-0.66. So a height rebuilt from Fox's normals is good for ripples and soft dirt, plausible faceted plates for rock, and noisy spikes round pebbles; layer amplitudes need a per-layer scale and a high-pass (rock layers drift to 0.4-0.8 m peak to peak otherwise).

## Ground relief build and full-frame check (ADR-0054, 2026-10-20, offline)

**VERIFIED (`tests/emu/run_relief_emu.bat` on `phase2a_field_exhigh_terrain`, RTX 4060 Laptop):** the plugin's build chain (`mgsvcs_ground_relief.h` + `ground_relief_cs.hlsl`) on Fox's exported normal atlas matches the numpy reference (`tools/relief_reference.py`, same decoded input) within 0.005 sigma on all 15 layers (R16 rounding); carve only (0 texels above 0), no NaN. Sigma per layer 0.56 cm (ripple sand) .. 3.4 cm (rock slabs); deepest carve 1.9 cm (ripples) .. 22.6 cm (rock). GPU: about 2 ms per layer (30 ms for 15 layers; the integrated GPU, the laptop's default adapter, needs 164 ms), run one layer per frame. The relief texel is 0.833 cm (4 m repeat / 480).

**VERIFIED (draw listing by VS name, `phase2a_field_exhigh`):** the near patches are 8 draws of 32 x 32 cells (6144 indices), the frame has 226 pre-pass and 226 colour terrain draws (+10 shadow), all 1920 x 1080 except the 4096^2 shadow atlas.

**VERIFIED (`tests/emu/run_terrain_tess_emu.bat phase2a_field_exhigh_terrainall full`, every terrain draw of the frame):** our stages with relief off give Fox's frame bit for bit (0 px differ, 0 colour-pass holes: the fractional_odd change keeps untouched ground exact). Relief on (near 10 m, far 25 m, edge 3 cm + 0.6 %/m): 0 px nearer than Fox's ground, 0 colour-pass (EQUAL) holes, 0 px of Fox's coverage lost, 435,663 px carved by more than 5 mm (up to 78 m along the view ray at grazing crests, where a few cm lower reveals ground behind). Pre-pass triangles 64,424 (Fox) -> 400,928 (relief on, after culling triangles outside the view: e.g. near patch 6243, beyond the relief range, 2048 -> 512).

**Single-patch artefact (not a bug):** drawn alone, a patch can show relief up to 42 m nearer than Fox where the ray reaches under it through a neighbouring patch that is not drawn (a carved dimple wall then faces the ray); with the whole frame drawn (above) there are none. Test C reports it, test D decides.

## Ground relief amendment 1: shadows, road decals, parallax port (ADR-0054, 2026-10-20)

**VERIFIED (raster state, `phase2a_field_exhigh` EIDs 9943 / 9948 / 10834 / 11871 / 13084 `NewTerrain_Shadow`, and 9281 `ModelForward_ShadowOpaque`):** sun-shadow draws cull FRONT faces, depth bias 0, slope bias 0, GreaterEqual + write. **VERIFIED (human screenshots 2026-10-20 13:23:12 ON / 13:23:17 OFF):** with geometry relief live in the shadow pass, a large ground area near the camera lost its sun with a straight border and a corner (a cascade's footprint); with relief OFF it is lit. Cause (LIKELY, matches both): carved dimples' sun-away walls enter the front-culled map and the unbiased test shadows the ground round them. Relief is now kept out of the shadow pass (NEEDS TEST).

**VERIFIED (debug source of `NewTerrain_Decal_vs` / `_ps`, `phase2a_field_exhigh` EID 7178):** position = TransformPosition (rows 4..7 m_projection x m_viewWorld x position), the decal grid from the terrain's tile / height maps; `SHADER_CLIP_PLANE_EMULATE`: outClip = dot(g_clipPlaneList[i] (VS b7 `VsUserWork`, 4 planes), clip-space position), PS `clip(min(outClip))`; PS alpha = albedo.a x vertex colour (VS localParam[3]) x a fade from `g_psLight.m_lightParams[6]`, and an 8 x 8 dither test (`g_tex_mesh` t15) against `m_lightParams[2].x`. Decal depth state GreaterEqual + write, no bias. The planes of the `bike_straight` road decals are real segment bounds (two ends, two sides) in camera clip space.

**VERIFIED (`tests\emu\run_terrain_tess_emu.bat bike_straight_terrainroads full`, 193 + 193 terrain + 32 road decal draws):** relief off = Fox's frame (0 px), carve: 0 px nearer, 0 holes; road pixels Fox 599,756 / carve 599,756 / centred + top-down mask 599,754 / centred without mask 426,764. Without moving the clip planes into the top-down view, decal 6244 (212,634 px in the camera) drew nothing from above and the mask covered 64 % of the road (93 % kept). In `phase2a_field_exhigh` the 34 decals are 370-490 m behind the visible ground (no road in view). `bike_straight` near patches mix 6144 / 1536 / 384-index pieces.

**VERIFIED (`tests\emu\run_terrain_ps_emu.bat`, 226 colour draws of `phase2a_field_exhigh`):** `ground_terrain_ps.hlsl` (Near + TERRAIN_FAR) vs Fox's compiled shaders: RT0 0 px differ, RT1 1 px, RT2 3 px (1 / 255). Fox's terrain PS: 3-target G-buffer profile, DX11 gradient path (sample_d on t0 / t1 with s13), SRM sample_l on s10 / s11, inputs v0 (uv), v1.x (far fade), v2..v4 (view frame); view space looks down +z, `projectionParam.xy` = (-1 / P00, 1 / P11) turns clip xy into view xy / z. Parallax (16 steps): changes 28.6 % of the albedo pixels; vs the geometry render as truth, mean difference 27.6 (Fox 38.2), closer on 63.6 % of pixels; u flipped 33.4, v flipped 32.1, both 34.0.

**VERIFIED (2026-10-20, `phase2a_field_exhigh`, the 8192^2 D24S8 shadow atlas read before and after each draw, every 4th texel):** the terrain shadow draws 9943 / 9948 / 10834 / 11871 / 13084 write **0 texels**. Fox's sun-shadow map holds no terrain at all: CULL_FRONT removes the light-facing ground. So amendment 1's explanation of the dark squares (carved walls written into Fox's map) is a HYPOTHESIS, not shown. Relief stays out of that pass anyway, which costs nothing.

**Human report 2026-10-20 15:16 (Africa, through the lighting session; screenshots 20261020151600 = 3D GEOMETRY, 151610 = PARALLAX; crops captures/results/relief_3d_vs_parallax_*.png):** in 3D GEOMETRY the ground inside the relief range turns grey-blue with dark soft blobs 0.5-1.5 m across that follow the dips; PARALLAX at the same spot is clean. Shading normals are the same in both modes (3D: Fox's terrain PS with the undisplaced patch frame; parallax: the bit-identical port with a uv shift), so the difference is the depth buffer. Candidates, all depth readers: AO (user [ao] intensity 1.97, radius 2 m), contact shadows (strength 0.45), and ray sun shadows if the developer checkbox was ticked (`rt_vis_cs` sun rays start 0.5 cm + 0.1 % x distance above the pixel, TMin 2 cm + 0.2 %, no culling, Fox's flat terrain triangles are casters; dips 3-10 cm below that copy would lose the sun). The lighting session's carve test (`tests/rt/rt_lift_carve.py`) does not trace sun rays. Africa atlas: sigma 0.6-2.6 cm per layer. A/B in game pending.

**VERIFIED (human A/B 2026-10-20 16:03, Steam screenshots 20261020160313 = Global illumination RAY TRACED, 160315 = SCREEN-SPACE, same photo-mode view, Sun shadows SOFT, Contact shadows ON, AO IMPROVED):** the 3D GEOMETRY dark blobs appear only with RAY TRACED GI. Contact shadows OFF and AO OFF leave them. The ray pass (rt_vis_cs: Fox's flat terrain triangles, sun rays starting 0.5 cm up with TMin 2 cm) darkens points the relief puts below that copy.

**VERIFIED (plugin snapshot 20261020_211519_fox, Afghanistan near a river, G-buffer RT2 class per pixel):** the rocky ground there is terrain: 77 % of the screen is class 19 (Afghanistan's rock / stones layers 3, 6, 11), one continuous surface, with bushes (43) and characters as the only models. Ground relief applies to it; the log shows relief live (geometry) at HIGH, built from a **4096^2** normal atlas (user texture setting: period 480 after 2 x 2 averaging). The `_ours` half and 20261020_211554 were written short (final.bmp 4 KB) with drive C at 3.5 GB free: LIKELY out of space; the writer logs "written" regardless.

**VERIFIED (plugin snapshot 20261020_225327_fox, an Afghanistan river, G-buffer RT2 class):** the rounded river cobbles under the water and on the bank are one continuous class-21 surface (80 % of the screen); the boulders and the scattered bank stones are class-19 models. In Afghanistan, class 21 is layer 14 only, and layer 14 of the `phase2a_field_exhigh` atlas is a dark soil texture, not cobbles. **LIKELY:** Fox fills the terrain atlas layers with each area's ground and rewrites them in place: the log of that session shows one relief build at load and none while moving to the river. Relief now fingerprints the layers and rebuilds those that change (ADR-0054 amendment 3); the in-game log will show whether and when Fox rewrites them.

## Ground relief read-backs, road mask and snapshots (ADR-0054, 2026-10-21)

**VERIFIED (game log, before / after 7b19461):** the footprint frame (`ground_draw`, at Fox's camera-velocity draw) runs on a deferred context, where every `Map(D3D11_MAP_READ)` failed: no `ground relief sigma per layer` line appears in any log before 7b19461, so the lift stayed 0 (carve only), and the amendment 3 fingerprints and the road-mask log never came back. Mapped on the immediate context after Fox's ExecuteCommandList (6 footprint frames after the copy) they arrive. Sigma per layer on the Afghanistan 4096 atlas (texels of 480 per 4 m repeat): 1.32 1.37 1.87 3.10 1.48 2.80 2.80 1.08 0.77 2.13 1.56 1.09 1.88 2.92 0.77. No `Fox rewrote atlas layer(s)` line in that session.

**VERIFIED (road-mask log, same session, LIKELY at the Afghanistan river where the human tested):** 49-153 `NewTerrain_Decal` draws per frame, 0 `_DecalOrthogonal`; the ground within 6 m of the camera flattened by decals: 0 % in every sample. The pebbles' missing relief was not the road mask; with the lift live and the detail march (amendment 4) the human reports TESSELLATION "looks better".

**Plugin snapshots and the relief:** the snapshot's Fox frame switches the relief off (4afa85e) and the ground goes idle, so the relief rebuilds (~0.4 s); the ours frame now waits until the relief has been live 3 footprint frames (ab94f4d). Before that the ours half had Fox's flat ground (09:45:40: depth bit-identical to Fox on 97 % of the bank). Snapshot `GEOM` records carry shader object pointers, not hashes, and no terrain draw matched them (only meshes): the terrain and its decals are not in `geom.bin`.

## Object identity for the persistent ray world (ADR-0056 W1 recon, 2026-10-22, `tools/rdc_object_identity.py`, africa_water + phase2a_field_exhigh)

**VERIFIED (both captures):** every non-instanced G-buffer object has its world matrix in `cVSObject` rows 4-7 (3x4,
translation in column 3), props drawn through the bone-weight layout included; (index buffer + index range, world translation to
10 cm) is unique per object (3 263 / 4 029 objects; the only repeats are the terrain's identity-matrix tiles). The bone palette
says nothing about motion: never at identity (rest poses in the bones), and its +1536 "previous" block is stale outside the
velocity pass. **Fox's object-velocity pass draws only moving objects** (characters, vehicles, the horse; none of the static prop
families, which are hundreds of objects): Fox's own static / dynamic label, per object. **Fox's sun-shadow pass draws casters
the G-buffer does not** (off screen): 43 of 108 (2048 atlas) and 57 of 184 (8192 atlas) caster objects, mostly 25-100 m away;
same key in both passes. Instanced vegetation and scatter carry world rows per instance (TEXCOORD2..4); the field's instanced
rocks (`f04c2b66`) are its largest triangle source (328 k). Details: `analysis/adr0056_w1_recon.md`.

## GTAO missing and the screen-space GI washed out (2026-10-23, game log + INI, the human's report)

Human 2026-10-23: "the gtao is not working right now (it worked in the past) and ssgi is not working properly (too light, no
colour bleeding that I notice)".

- **VERIFIED (game log, "watch binds" counts):** in every session since the morning of 2026-10-23 (3 sessions, 293 five-second
  lines, several places) the game never binds its SSAO generate shader `5d24a5d512d7ed88`. The session before bound it in all
  170 lines (once per frame). Our GTAO replaces that shader at bind time, so it never ran ("ao ps bind-time swap active"
  missing). The game's own graphics config still says SSAO ExtraHigh (`TPP_GRAPHICS_CONFIG`, unchanged since 10-09).
- **VERIFIED (same sessions):**
  - The game renders at 1920 x 1080, while its config says 2560 x 1440. The window mode is FullScreenWindowed, and the
    desktop is now the laptop panel, 1920 x 1080 at 144 Hz; before, it was 2560 x 1440.
  - `[sun_shadow] range_mult` was 1.5 in all three sessions, and 0 in the last good one.
  - Which of the two stops the game's SSAO pass is NOT isolated yet (HYPOTHESIS: range_mult, the only systematic setting).
  - Test: range_mult back to 0, set 2026-10-23; the next session's watch-binds lines show it.
  - **Result (VERIFIED, session 577853, 6 min):** with range_mult 0 the game still never binds its SSAO shader, so
    **range_mult is not the cause**.
  - The last good session (567614) ran at 2560 x 1440 throughout; every session at 1920 x 1080 since lacks the pass.
  - HYPOTHESIS: the game skips its SSAO when it renders at the desktop's 1920 x 1080 while its config says 2560 x 1440
    (SSAO ran in the 1080p captures of early October). The ray-traced GI being off since 2026-10-23 is the other, weaker
    candidate.
  - Next test: the game's own resolution set to 1920 x 1080 to match the screen.
  - **Fix built 2026-10-23 (ADR-0014 amendment):** when the game draws no AO pass, the GI pass's own bitmask AO stands in, so
    the AO no longer depends on the game's pass or the resolution. The cause of the game skipping its pass stays open.
  - **VERIFIED (log, first in-game session with it, 2026-10-23 ~12:40):** the game again never bound its SSAO PS 5d24 (absent
    from every 'watch binds' line); the stand-in came on at the first lit frame and stayed on. Each 'AO pass is back' line in
    that log follows the human switching our AO off (hotkey once, the menu switch in photo mode), not the game drawing its
    pass. That line's wording was wrong for this case; fixed (built, not yet deployed): 'our AO switched off'.
- **VERIFIED (INI):** the human's install had `[ui] bounce_strength = 18.7` (the screen-space GI's strength; the menu note: 1.5
  matches real light, fitted offline 2026-10-16), `[gi] ao_source = 1` and `ao_strength = 0.5`.
  - `ao_source = 1` makes the combine use only the GI pass's bitmask AO: GTAO's result was ignored even when it ran
    (`b94d5406d4afc98b-ps_replace.hlsl`, aoUse).
  - The bounce re-adds the light of the surfaces round each pixel, mostly the game's own grey-blue ambient. At 12x the
    physical strength it washes the shade out, and the colour of the sunlit surfaces is lost in it.
  - Set to the repo defaults (1.5, 2, 1.0) on 2026-10-23.
- **The screen-space GI keeps its colour** (saturation 1.0 = physical). Its radius is the full 5 m since the ray-traced GI was
  archived: the contact-band cap applies only while a traced ambient ran in the last 0.5 s (`lm_gi_radius`).

## Fox's sky reflection and SSR weights (ADR-0057 E0, 2026-10-23, offline, `tools/env_e0_predict.py`)

- **VERIFIED (cb data, 24 captures: 23 plugin snapshots (13 ours, 10 Fox) 2026-10-18..23 + the field export):** `cPSLight[2]` = (1.0,
  0.22..0.8, 0.21, 0); `cPSLight[3]` = (0.6, 0.75, 1.0) or (0.7, 0.7, 0.7). In the sun pass ES term `x` is the shadow floor,
  so the sun shadow never dims the sky reflection; `z` floors the Fresnel LUT's F0; `y` scales the term per frame
  (meaning open: today under a tent 0.32, open ground 0.60-0.80).
- **VERIFIED (rebuild vs emulator, field frame):** the per-pixel rebuild of the ES term in `tools/env_e0_predict.py` matches
  Fox's DXBC in `tests/emu/sun_emu.cpp`: correlation 1.0000, median error 0.04 %. Fox's term = 6.4 % of the frame's light
  before the tone curve (p95 25 %); characters 20-25 %.
- **VERIFIED (data, field frame):** on rough open ground the reflected sky (map .xy x 4 x `cPSLight[3]`) is 12.8x the
  ambient light buffer, which for an open surface equals the sky radiance. Sun x exposure 0.054, ambient 0.043 (ambient /
  sun 0.80), exposure `cPSScene[23].z` 0.00745; the sky term carries no exposure factor in the shader.
- **VERIFIED (DXBC, `analysis/raw/asm_phase2a_field_exhigh_13719.txt`):** Fox's SSR add pass
  `LocalReflectionAddBuffer_ps` (`bdfd4a5c326018e2`): t0 colour (LDR, after the tone curve), t1 the reflection map (5 mips),
  t2 the G-buffer spec target; blur mip = saturate(roughness + localParam[3].y) x 5; w = specMap x ref.a x localParam[3].x
  (0.63 here); out = colour x (1 - w) + w x specMap x 0.63 x ref.rgb, sRGB-encoded. No Fresnel or N.V term.
- **VERIFIED (cb data, 2026-10-23, ADR-0057 amendment 4):** the field frame above is a **night** frame (moon through the sun
  pass: light 5.3 / 7.5 / 10.7, exposure 0.00745), as are `mb_water-frame10106` (0.0065) and `4wd_night` (0.0193);
  `africa_water` is day (light 8069, exposure 0.000125).
- **VERIFIED (data, 4 exports, `tools/env_ra_predict.py`):** the sky map against the ambient on rough open ground: 12.8x
  (field, night), 10.3x (4wd, night), 0.7x (Africa, day); with `cPSLight[2].y` Fox shows the sky at 2.8x / 2.3x / 0.48x of
  the level its own ambient implies. Fox's sky reflection is too bright for the ambient at night and too dim in the day frame.
- **VERIFIED (data, same):** in `africa_water` and `4wd_night` the combine's AO slot (t13) holds a BGRA8 target (mean 0.99 /
  0.95), not the R8 SSAO chain of the other two.
- **VERIFIED (data, 2026-10-23, ADR-0057 amendment 5, sky-light draw exported):** Fox's sky irradiance map (order-2 SH, fit
  1.1-1.4 %, deconvolved to radiance) predicts the sky reflection's consistent level: its radiance / the sky map in the
  mirror direction on rough open ground = 0.85x / 0.90x / 1.25x the measured k (field night, Africa day, 4wd night). The
  open-sky ambient = that map at the normal there too (0.999 / 0.999 / 0.927).
- **LIKELY (same, chosen on these three frames):** one constant per frame, SH radiance / sky map averaged over the 0-45 deg
  elevation band, lands at 0.91x / 0.78x / 1.10x of the measured k; the whole upper hemisphere gives 0.80 / 0.67 / 0.90.

## The combine's GI target is mostly the voxel GI; the screen-space GI is resolution independent (2026-10-23, offline)

- **VERIFIED (log + code + emulator, the human's three snapshots `20261023_131609/_131632/_131724`):** with `[voxel_gi] rt_gi
  = 1` the session logs "RTGI ran at the lighting combine" and t14 = share x SSILVB + the voxel bounce (`voxel_gi_blur_cs`,
  share 0.6 within 10 m -> 1 at 20 m). The SSILVB part, emulated (`tests/emu/gi_emu.cpp`, the plugin's own gather + blur on
  the snapshot's inputs, 8 frames), is 3.1 / 1.4 / 1.9 % of t14's bounce. Its AO matches t14's alpha to 1-2 %.
- **VERIFIED (emulator, `tools/gi_res_check.py`):** the SSILVB bounce at 1280 x 720 and 960 x 540 is 1.00-1.04x the 1080p one
  (AO 1.00-1.02x); past 40 m 1.03-1.14x (the 20-pixel march minimum).
- **VERIFIED (truth, ref_run 128 spp x 2 seeds):** the shade as shown is 1.75x the path-traced ambient (median of the 3
  scenes, 25 % within 25 %); with the voxel bounce x 0.2 it is 1.06x (64 %).

## Mission-start stall twice in a row, 2026-10-23 16:13 and 16:43 (game log, thread dumps, netstat)

- **VERIFIED (log):** both launches stopped after the free-roam load began (bike pack added to 30010; IHHook: the f30010
  scripts and `quest_q52035.lua` loaded, then nothing). Frames kept being drawn the whole time (the atmosphere 'anchor (S1)'
  line, written only from a drawn frame, every 10 s). A normal load of the same mission that day took ~15 s.
- **VERIFIED (two thread dumps 20 s apart, `tools/hang_threads.py` from branch claude/nifty-meninsky-3801ae):** no blocked
  thread. The main thread (284 s CPU) sits in its frame loop's Sleep(1); the workers are idle. Same picture as the
  2026-10-15 ACC stall: the mission's script is waiting on a condition, nothing is deadlocked.
- **VERIFIED (netstat -ano, twice):** the game had no TCP or UDP endpoint open during the stall. A server request still
  in flight would show one, so the earlier HYPOTHESIS (a pending Mother Base sync request) is weaker: if the sync is what it
  waits on, its request has already ended without the game moving on.
- **VERIFIED (git diff):** nothing that runs at a mission start changed that day (the Lua bridges `mgsvcs_photolua.h`,
  `mgsvcs_hitlua.h`, `mgsvcs_dog.h` unchanged since 10-16..10-21; `mgsvcs_bike.h` since 10-22, which loaded fine at 12:4x).
- Next: `[hitmarker] sync_probe = 1` set in the human's INI (read-only status line once a second while a mission waits).
- **VERIFIED (third launch, 16:49, probe on):** stuck earlier, at the title, before any mission load (IHHook:
  `init_sequence.lua`, the title's UI scripts; no free-roam load, no bike pack line) at a steady 60 fps for 3+ min, the
  combine drawn: the 2026-10-19 title stall. The probe read the title's own prepare once: `seq=Seq_Mission_Prepare
  prepare=6(END_SAVING_FILE) reserved=0 ended=1 success=1 session=1 can_start=1`, then it moved on to
  `Seq_Demo_WaitCopyRightLogo`. netstat: still no endpoint of the game's process while the PC had 32 established
  connections. ~~LIKELY external (the game's online service)~~: corrected below, Steam was offline all day.
- **Timeline (VERIFIED: log ticks mapped to the clock, Steam content_log):** 2026-10-23 launches that reached gameplay: 11:23,
  11:58, 12:33, 12:49, 13:10, 14:36. Stuck: 11:14 (free-roam load, ~3 min, the morning build), then EVERY launch after the
  ~14:50 / 14:54 deploys: 15:07 (title), 15:10, 15:37, 15:57, 16:12, 16:30 (helicopter -> free roam), 15:19 (in the
  helicopter), 16:48 (title). The 14:36 launch still ran the earlier build (the deploy came after it closed at 14:49:59).
- **Ruled out (VERIFIED):** Steam (logged off 2026-10-22 21:51, offline all day, good and bad launches alike); the game's
  files (Steam: no update or validation; `master/*.dat` unchanged since 10-18); the save (`TPP_GAME_DATA1` last written
  13:14:24, loaded fine at 14:36, never written since); the new wall-relief code (ADR-0062, `mgsvcs_wall_relief.h`): absent
  from the deployed 14:54 plugin (no string of it in the asi); cloud code (does not run: clouds off). Left: the plugin build
  (menu rows + other sessions' edits up to 14:54) and INI values.
- **Where it waits (VERIFIED):** always a mission transition (title -> helicopter -> mission), never inside our draw code.
  HYPOTHESIS under test: texture streaming starved (video memory), which the mission start waits for (the probe prints
  `GetTextureLoadedRate`; nvidia-smi logged every 2 s during the next launch).
- **Ruled out (VERIFIED, nvidia-smi every 2 s, 17:15 launch, title stall):** video memory. 736 MB of 8188 at most.
- **What the mission start can wait on forever (VERIFIED, game Lua `TppSequence.lua` Seq_Mission_Prepare.OnUpdate):**
  `if not TppMotherBaseManagement.IsEndedSyncControl() then return end`, and `TppMission.CanStart()` false (the start is
  only released inside `if u then`). The texture wait cannot: it proceeds after 30 s or at a loaded rate > 0.35. The same
  step starts the mission-start save (`TppSave.DoReservedSaveOnMissionStart()`).
- **Title stalls (VERIFIED, `init_sequence.lua` from the init pack via tools/fpk_pick.ps1 into game_dumps/init):**
  `Seq_Demo_WaitCopyRightLogo` only waits for the 'cesa' splash and moves on; the steps after it loop on
  `TppScriptVars.IsSavingOrLoading()` (config and save data) with no timeout. The probe reads neither.
- **Save (VERIFIED, Steam remotecache.vdf):** `TPP_GAME_DATA` last written 2026-10-23 13:14:24 (syncstate 3 = changed
  locally, Steam offline). The good 14:36 launch reached free roam without writing one. HYPOTHESIS: the game's save /
  load never finishing would explain both stall kinds; not shown.
- **Proposed next test (reversible, needs the human's OK):** one launch with `plugins/mgsvcs_core.asi` moved out (the whole
  mod off). Loads = our plugin; stalls = state outside the plugin (save, game).
- **A good start-up traced by the probe (VERIFIED, 19:28 launch, same 14:54 plugin):** title prepare passes at once; the
  helicopter's `Seq_Mission_Prepare` sits in `WAIT_INITALIZE` with `can_start=0` for ~13 s (texture rate 0..0.28), then
  `can_start=1` -> `END_SAVING_FILE` -> on; the free-roam deploy waits `can_start=0` ~2 s, then the camera cuts in. The
  server sync reads `ended=1 success=1` throughout (Steam offline). So the gate is `TppMission.CanStart()`; a stall
  should show `can_start=0` that never turns 1 (not yet caught). The save is not the gate: END_SAVING_FILE passes and
  `TPP_GAME_DATA` is not rewritten (still 13:14:24).
- **Display (VERIFIED, log + WMI):** every launch 11:07-17:15, good and stuck, rendered 1920 x 1080 (the laptop panel
  AUO2992, Intel-driven, 144 Hz); the 19:28 launch rendered 2560 x 1440 (the external ASUS AUS32E0) and the game drew its
  own SSAO pass again (5d24 bound 300 / 5 s; 'the game's AO pass is back'). So the missing AO pass belongs to the laptop
  panel (TPP_GRAPHICS_CONFIG asks 2560 x 1440). Whether the panel also makes stalls likely: open (one 1440p launch, it
  loaded; the 1080p morning launches loaded too).
- `[hitmarker] sync_probe = 1` stays on in the human's INI to catch the next stall (read-only).

## Interior light vs the path tracer, and the eye meter (2026-10-24, two room snapshots + three outdoor, offline)

- **VERIFIED:** with no GI of ours, the room's ambient (the game's x our AO) is 0.97-1.01x the truth's; ours as captured
  1.48-1.73x. The game's ambient indoors: mean 3.8x the true bounce, flat (p95/p50 2.0), neutral (r/g 1.04 b/g 0.99); the
  truth's room light is 50-62 % bounce, warm (r/g 1.25-1.41). Our voxel GI: 60 % of the true bounce, lopsided (p95/p50 10.7
  vs 5.4), orange (r/g 1.51 b/g 0.59). No mix of the existing parts places more than 33 % within 25 % (`tools/gi_interior*.py`).
- **VERIFIED:** the rebuilt scene lets in about half of the game's interior sun (1.3 % vs 0.6 % of the room lit, a subset).
- **VERIFIED (corrected same day):** the combine's light buffer t9 holds the sun: on sunlit pixels t9 = the ambient after
  our passes + the sun-only t15 (median ratio 1.000, room snapshot 103702), so our GI passes read the sun. `ref_prepare.py`'s
  `fox_sun` is all zero ('corr(N.L, Fox sun) 0.000' in every 2026-10-23/24 report) only because the snapshot records the sun
  event's target before the contact-shadow redirect composites into it. `tools/eye_h0.py` takes the sun from t15.
- **LIKELY:** 1.30 cd/m^2 per Fox unit before exposure (sun at 35-43 deg vs a clear-sky direct sun). The game's sun at 26 deg
  is 1/3 of its sun at 43 deg (art); real sunlight drops ~15 %.
- **VERIFIED (meter, `tools/eye_h0.py`):** outdoors 600-4000 cd/m^2 (game) / 330-2700 (truth); the room 20 / 8 and, 23 s
  later with the sun 15x dimmer, 2 / 1. Fox's exposure 0.000828 -> 0.00302 between the two room captures. The room shows
  ~6.8 EV below outdoors with a fixed exposure, 3.7 EV below with the game's.

## Probe GI prototype vs the path tracer (ADR-0064 P0, 2026-10-24, offline, two room snapshots)

- **VERIFIED (`tests/ref/ref_trace.cpp` REF_PROBES, `tools/gi_probe_score.py`):** DDGI-style probes (1 m, relocation, 4096
  rays, 4 passes) on the same scene as the truth: 64.5 / 65.1 % of the room within 25 % (today 21.7 / 24.7 %), mean |log2|
  0.36 (today 0.89-1.09), level 0.93-0.94, colour and falloff as the truth's, corners 60-61 % (today 19-23 %). The truth's
  two seeds agree on 94-95 %.
- **VERIFIED:** rays per probe is the main lever (512: 52-56 %, 1024: 59-64 %, 4096: 64-65 %); 0.5 m spacing is no better
  than 1 m; relocation +-3 points; a strict behind-the-surface cut costs corners (44-45 %).
- **VERIFIED:** probes x today's AO (GTAO x the GI pass's bitmask, mean 0.43 in the room) = level 0.33-0.38: the AO counts
  room-scale occlusion the probes already hold. Its fine part alone (AO / its 31 px blur) changes nothing.
- **VERIFIED:** the snapshot geometry's winding: a ray from a visible pixel into its own surface hits the front with
  d . (e1 x e2) > 0 (99 % of 39650 pixels); the camera-ray vote finds no ray landing on its pixel in these frames.
- **VERIFIED (probe mode, two ray seeds):** probes refreshed from fresh rays every frame flicker (4096 rays: 59 % of the
  room's pixels > 3 %); with DDGI's blending at 64 rays a frame the frame-to-frame change is 28 % / 10.8 % / 3.4 % of pixels
  > 3 % at h 0.95 / 0.97 / 0.98 (0-1.1 % > 10 %). ADR-0064 amendment 1 sets the gate at <= 1 %.
- **VERIFIED (`tools/gi_screen_only.py`, the two room snapshots):** screen-space GI as the only GI (our SSILVB at any
  strength 2.1-30, the game's fill x 0.1-1): at best 36.3 / 32.6 % of the room within 25 % of the truth, |log2| 0.73-0.77
  (probes P0: 64-65 %, 0.36). With the left third of the screen blanked (turned away), the shown ambient on the right two
  thirds changes > 3 % on 27-31 % of the pixels (> 10 % on 7-10 %); the screen GI there changes > 10 % on 39-41 %.
- **VERIFIED (`tools/gi_skylighting_test.py`, the two rooms):** Community Shaders' Skylighting + Screen Space GI recipe with
  a perfect sky occlusion (the truth's): 24-27 % (game fill x sky visibility + screen GI) / 29-30 % (true sky + screen GI) of
  the room within 25 %; ~0 % without the screen GI (the room's light is 50-62 % bounce). Probes: 64-65 %.
- **VERIFIED (Community Shaders source, GPL-3.0, read 2026-10-24):** Skylighting = `features/Skylighting/Shaders/Skylighting/
  UpdateProbesCS.hlsl`: per probe, the visibility toward this frame's jittered sky direction from the re-rendered
  precipitation-occlusion depth map, accumulated into L1 SH with a 15-frame confidence fade-in; grid 256 x 256 x 128 over
  10000 x 10000 x 5000 game units, scrolled toroidally with the camera; applied as a cosine-lobe visibility on the ambient.
- **VERIFIED (probe mode noise, scaled):** with a 1.66 s blend and 128 / 256 rays per probe per frame, 0 % of the room's
  pixels change > 3 % between frames and 3.9 / 0.6 % change > 1 % (mean 0.32 / 0.22 %); 3.32 s and 128 rays: 0 % > 1 %.

## Probe GI through the game's voxel world (ADR-0064 P1, 2026-10-24, offline, two rooms + the tent)

- **VERIFIED (`tests/ref/ref_trace.cpp` REF_PROBE_VOXEL, `tools/gi_probe_score.py --subs`):** probe rays marched through the
  snapshot's scene voxelised like the game's voxel world (0.25 .. 8 m levels of 128 x 64 x 128, whole cells) instead of the
  triangles. Room `20261024_103702`, 1 m probes, 1024 rays: level 0.13, 2.5 % of the room placed (exact rays 0.98, 64 %).
  The room's light is a small sun patch (0.1 % of its pixels) and its bounce (its probes see no sky in the median); whole
  0.25 m cells close the window bars and the gap the sun comes through, so the patch is never lit; sky openness at the
  room's pixels drops to 0.69x.
- **VERIFIED (room 103702, 1024 rays):** the sun at each hit from the triangles (the stand-in for the game's sun shadow map)
  = 0.56 / 13 %; + per-axis 4 x 4 coverage masks = 0.94 / 48 %; + a 4 x 4 x 4 occupancy brick per cell marched by the ray
  instead (6 cm detail, the ray stops where the surface is) = 0.93 / 54 %. The per-axis masks leak: tested only where the
  ray's middle crosses the cell, a ray crossing a wall at > 45 deg from its normal mostly misses the wall's line (8 x 8 masks:
  level 1.83).
- **VERIFIED (4096 rays, the converged field), bricks + shadow-map sun:** placed 58.9 / 54.7 % in the two rooms (exact rays
  64.5 / 65.1 %, today 21.7 / 24.7 %), level 0.90 / 0.91; the tent `20261023_131609` (thin cloth) 77.3 % (exact 80.6 %),
  level 0.94. Level-matched: 66.0 / 61.8 / 77.0 %.
- **VERIFIED (sun through the voxels, bricks, room 103702, 1024 rays):** level 0.75-0.78, 34-39 % placed (shadow-map sun
  54 %); level-matched the same shape (54.3-54.5 vs 57.6 %). Of the 655 sunlit pixels on screen the voxel sun lights 295; the
  rest are blocked a median 1.5 m toward the sun, at the opening the beam comes through (narrowed by 6 cm bricks).
- **VERIFIED (diagnosis, room 103702, 1024 rays):** not the cause: lighting the hit exactly (the triangle under the voxel
  stop), the lamp shadow stopping 2 cells short, the stored depth padding, a larger lookup bias (0.4 x spacing: +1.7 points).
  Worse: lighting a hit at its cell side's mean surface point (on bumpy and convex surfaces it lies in their own shade).
  Fixed on the way: a ray grazing into a floor cell from its side counted as hitting a back (17 % backs vs the exact 8.7 %,
  400 probes switched off vs 190; with bricks 8.1 %, 236).
- **VERIFIED (`tools/gi_probe_stability.py leak`):** room pixels over 2x the truth after 9 x 9 boxes, bricks vs exact rays:
  4.3 / 4.6 / 3.8 % vs 3.0 / 2.9 / 3.4 % (creases 7.9 / 8.2 / 4.7 vs 6.2 / 5.9 / 4.3 %).
- **VERIFIED (`gi_probe_stability.py noise`, two seeds at 128 rays, bricks):** a 1.66 s blend, standing still: 0 % of the
  pixels change > 3 % per frame in all three; > 1 %: 1.6 / 1.5 / 0 % at 128 rays a frame, 0 / 0 / 0 % at 256. The exact-ray
  version measured the same way reproduces ADR-0064 amendment 2's table (64 rays: 10.6 % > 1 %, mean 0.45 %).
- **VERIFIED (`gi_probe_stability.py jitter`, bricks):** every pixel's point moved a quarter of the way to its right
  neighbour: 0.46 / 0.46 / 0.70 % of the pixels > 3 %. The tent with exact rays: 0.64 %: its excess comes from the probe
  lookup on the thin cloth, not from the voxels.
- **VERIFIED (`gi_probe_stability.py view`, room 103702, bricks, 1024 rays):** a voxel world from the camera's own draws
  only (what the game voxelises on a first look): placed 48.1 vs 54.3 %, level 0.87, mean pixel change 27 %. The walls behind
  the camera are in the sun's shadow-cascade draws (23685 of the triangles within 8 m of the eye vs 4111 from the camera's
  draws); their shapes + the screen's mean colour (0.38, 0.30, 0.19) for surfaces never drawn by the camera: 46.7 %, level
  0.86, mean pixel change 10 %. The two room snapshots share one camera direction, so "after looking around once" is
  untested.
- **VERIFIED (`gi_probe_stability.py walk`, room 103702, bricks, 4096 rays):** the probe grid moved by half a cell: mean
  pixel change 14.5 % (83 % of pixels > 3 %); the same grid with another ray seed: 6.3 % (68 %). Where the probes sit
  matters by about 13 % per pixel, so they must stay at fixed world positions (ADR-0064 amendment 1, rule 2).

## Probe GI outdoors (ADR-0064 P2, 2026-10-24, offline, the three 2026-10-23 outdoor snapshots)

- **VERIFIED (`tools/gi_probe_outdoor.py`; today rebuilt as `tools/gi_split.py` does, screen GI 1.5):** today with the voxel
  GI x 0.2 (the 2026-10-23 fit) = level 1.08, 64.6 % of the valid pixels within 25 % of the truth (median of the three,
  as recorded then: 1.06x, 64 %); x 0.3 (the human's install now) = 1.18, 57.7 %.
- **VERIFIED (1 m probes, 4096 rays, 4 passes; the probes reach 82 / 48 / 73 % of the valid pixels, the 25 m box):** brick
  probes (voxel world + shadow-map sun) where they reach, today (x 0.2) elsewhere: 83.8 / 81.1 / 79.4 % placed (today 42.5 /
  64.6 / 67.8 %), level 0.95 / 0.96 / 1.06. Where they reach: open ground 95.7 / 96.7 / 92.4 % (today 67.3 / 66.5 / 78.3 %),
  covered 76.6 / 53.7 / 67.9 % (today 28.0 / 27.4 / 59.1 %). Exact rays: 86.4 / 80.5 / 82.7 % overall.
- **VERIFIED:** the probes keep the sky's colour (b/g where they reach 1.04 / 1.59 / 1.31, truth 1.04 / 1.63 / 1.32; today
  0.97 / 1.30 / 1.15).
- **VERIFIED:** probes x the AO stand-in (bitmask AO, as today's fill uses it) = level 0.62-0.71, 12-32 % placed: the same
  double counting as indoors (P0); the probes already hold the occlusion down to their 1 m scale.
- **VERIFIED (look, `probe_gi_outdoor.jpg`):** the probes lack the small contact darkening the truth has under crates and table
  legs (below their 1 m scale: P3's short-range AO).
- **Caveat (LIKELY):** the truth and the probes trace the same rebuilt scene (the snapshot's triangles and sky), while
  today's fill is the game's own baked ambient: shared gaps in the rebuilt scene favour the probes.
- **VERIFIED (`tools/gi_probe_stability.py --all`, bricks, the three scenes):** standing still with a 1.66 s blend, 0 % of
  the pixels change > 1 % per frame even at 128 rays (single-run noise median 1.0-2.4 %, rooms 22-27 %). Jitter: 0.65 / 0.73
  / 0.59 % of the pixels > 3 %; with the neighbour on the same surface only (normals within ~25 deg, gap under max(5 cm, 1 %
  of the depth); at an edge the moved point can lie in the air between two surfaces) 0.56 / 0.46 / 0.42 % (rooms 0.38 /
  0.39 %): only the tent scene stays over 0.5 %.

## Contact AO on top of the probe GI (ADR-0064 P3, 2026-10-24, offline, two rooms + three outdoor scenes)

- **VERIFIED (`tools/gi_probe_ao.py`, brick probes 4096 rays; medians, rooms 103702 / 103725, outdoors 131609 / 131632 /
  131724):** probes alone: rooms 56.8 % placed, corners 55 %, level 0.90; outdoors 80.1 %, corners 74 %, level 0.97.
- **VERIFIED (the ceiling, `tests/ref/ref_trace.cpp` REF_AO: the path tracer's unblocked fraction within r, 128 rays per
  pixel):** the best contact AO is short and weak: x AO(0.1 m)^0.5 = rooms 58.4 % / corners 60 % (the gate, +5, just met),
  outdoors 80.7 % / 75 %; x AO(0.25 m)^0.5 = 58.2 / 59 % and 81.2 / 76 %. Full strength or longer reach lowers placed
  (AO 0.5 m: rooms 50.5 %, AO 1 m: 38.8 %). With the level set to the truth's, AO(0.25-0.5 m) lifts the rooms from 63.9 to
  70-71 % and corners from 54 to 64-65 %: the shape gains are real, but the probes are already ~10 % dark indoors.
- **VERIFIED:** relief-mapped ground needs REF_UNBURY's rule in the AO too: its pixels lie just under the rebuilt ground, and
  without it the AO read black blotches over the outdoor ground (outdoor placed 71 % instead of 80 %).
- **VERIFIED (our bitmask AO pass, `ssilvb_cs.hlsl` through `tests/emu/gi_emu.cpp`, hard radius 0.25 / 0.5 / 1 m):** it does
  not follow contact occlusion (correlation with the exact AO 0.56-0.75 in the rooms, 0.01-0.48 outdoors; mean 0.69-0.83 vs
  the exact 0.90-0.95 at 0.25 m) and lowers every score: x AO = rooms 27-31 %, outdoors 35-40 %; ^0.5 = 45-47 % / 61-65 %;
  ^0.1-0.2 = 54-55 % / 76-79 %.
- **VERIFIED:** the strict lookup (no probe behind the surface) with bricks does not lift the indoor level (0.903 vs 0.902)
  and costs corners (rooms 54.7 %, corners 50 %).

## Probe GI P4-0: the trace on the GPU and the sun memory (ADR-0064 P4-0, 2026-10-24, offline, RTX 4060 Laptop)

- **VERIFIED (`tests/emu/probe_emu.cpp` + `tests/emu/probe_emu_cs.hlsl`, the world `tests/ref/ref_trace.cpp` exports with
  REF_PROBE_EXPORT):** the probe trace ported to HLSL (bit + brick DDA, sun memory, voxel sun beyond, lamps, bounce from the
  last pass) gives the CPU prototype's field: room `20261024_103702` mean pixel difference 0.1 %, 0 % of pixels > 3 % (two CPU
  seeds: 5.7 %, 63.5 % > 3 %), placed 59.5 vs 59.4 %; scene `20261023_131724` 0.1 % / 0.1 % > 3 %, placed 77.4 vs 77.4 %, 1 of
  3762 probes off where the CPU has it on (the alpha coin's 32-bit hash).
- **VERIFIED (timestamps, 256 probes x 4096 rays = 1.05 M rays a dispatch):** the full trace runs 110-152 k rays per ms
  (about 8 ms per million rays, 9-11 ms for the slowest dispatch) indoors and outdoors alike; the march alone (no light at the
  hit) 174-244 k rays per ms (about 4-5 ms per million); without the lamps no change (3 dim lamps, out of reach early). The
  integration as written (each texel loops over every ray) takes 35 ms per 7.25 M rays.
- **VERIFIED (CPU prototype, 4096 rays):** the sun memory (each voxel side's sun visibility from 4 of its surface points,
  8 bits, levels 0-1; the sun traced through the voxels beyond) with each point lifted 15 cm along its normal: rooms 59.4 /
  51.9 %, outdoors 81.1 % (median), vs the exact sun per hit 58.3 / 51.8 / 81.1 %. Lifted 2-10 cm, rough ground shades itself
  (room 1 at 1024 rays: level 0.77, 36 %; room 2 at 10 cm: 45.3 % at 4096); 30 cm lifts the level past the exact one. Per-point
  or per-side normals: no difference.
- **VERIFIED:** bricks on levels 0-1 only (the plan) vs on every level: rooms 58.3 / 51.8 vs 58.9 / 54.7 %, outdoors 81.1 vs
  81.1 %.

## Probe GI P4-0b: making the GPU trace cheaper (ADR-0064 P4-0b, 2026-10-25, offline, RTX 4060 Laptop, in progress)

All times from `tests/emu/probe_emu.cpp` (PROBE_EMU_OPT / PROBE_EMU_COST switches), one pass of room `20261024_103702`
(1771 probes x 4096 rays = 7.25 M rays) / scene `20261023_131724` (3762 x 4096 = 15.4 M); every step's field checked against
the CPU prototype's (REF_PROBE_IMPORT): mean pixel difference 0.1 % and the same score wherever the result is meant to be equal.
- **VERIFIED:** the integration through group-shared memory: 35 -> 7 ms (about 1 ms per million rays), bit-identical field.
- **VERIFIED:** empty-space skipping (one bit per 4 x 4 x 4 cells per level): room trace 59 -> 48 ms, the same field (mean
  relative texel difference 2e-4).
- **VERIFIED:** the sun memory on every level (no sun ray at coarse hits): CPU scores room 59.9 % (memory on levels 0-1: 59.4),
  scene 131724 79.5 % (79.5); GPU equal to the CPU; outdoor trace 118-125 -> 92-108 ms, room unchanged (its hits are on levels
  0-1).
- **VERIFIED:** short rays (cut after R from the second pass on, continued with the field's own light there; a stand-in for the
  next cascade, which would be 2 m apart in game, so optimistic): R = 2 m room 38.5 % / outdoors 69.0 % (from 59.9 / 77.4);
  R = 4 m 63.8 % (level-matched 63.8 vs 66.0) / 74.8 %, outdoor trace 60-74 ms; R = 8 m 69.8 % / 76.1 %, no speed gain.
- **VERIFIED:** split into a march pass and a shading pass: room 25 + 23.5 ms, outdoors 65-69 + 36-38 ms (the same total).
  Room shading with parts switched off: nothing but read and write 0.7 ms; + the 8-probe bounce 3.5 ms; the lighting function
  (which holds the lamp and fallback-sun marches) 18-23 ms even with the lamps switched off at run time (0.7-2 ms less) and the
  sun memory on every level (no sun march runs). LIKELY: the march code inside the shading pass makes it run slowly whether
  or not it is used (the compiled sizes are alike, 37-41 temporaries, so not proven). A bit per see-through cell and packed
  rotations: no change.
- **VERIFIED, where it stands:** about 6.5 ms per million rays indoors (48 ms per 7.25 M), 6-7 ms outdoors; the march alone
  3.3-3.5 ms per million indoors, 3.7-4.6 outdoors.
- **VERIFIED (2026-10-25, continued):** the lamp memory (each voxel side keeps the light of every lamp reaching its 4 surface
  points, shadows marched through the voxels, REF_PROBE_LAMPMEM): CPU scores unchanged (rooms 59.9 / 53.1 %, scene 131724
  79.5 %; the snapshots' lamps are dim: ~4600 sides lit indoors, none at the watchtower by day). With it and the sun memory
  on every level the shading pass has no march: 23.5 -> 3.8 ms (room), 37 -> 7 ms (outdoors), the GPU field still the CPU's
  (mean pixel difference 0.1 %, placed 60.0 vs 59.9 %, 77.4 vs 77.4 %).
- **VERIFIED:** the march itself: the occupancy as 64-bit block masks held in registers (one load per 4 x 4 x 4 block): no gain;
  a box of each brick's set sub-cells (rays that miss it skip the brick, the others start there): room 25.5 -> 24 ms, outdoors
  60 -> 57 ms, the same field. Without bricks the march would take 16.8 / 46 ms: the 6 cm bricks are about a third of it. c^30
  by squaring in the integration: no change (7 ms per 7.25 M rays, about 1 ms per million: the loop, not the maths).
- **VERIFIED, where it stands (RTX 4060 Laptop):** the trace 3.8 ms per million rays indoors (27.8 ms per 7.25 M), 4.1-4.8
  outdoors (63.8-73.2 ms per 15.4 M); the march alone 3.3 / 3.7-4.2; the integration about 1 ms per million. P4-0 started at
  ~8 and ~4.8.

## Grass copies: where they come from (procedural vegetation recon, 2026-10-25, africa_water + africa_water_shooting)

Details: `analysis/grass_placement_recon.md`. Tools: `tools/rdc_grass_origin.py`, `tools/grass_layout_stats.py`.
- **VERIFIED:** all instanced foliage and scatter draws (grass `fast_wave2`, bushes `normal_wave`, leaf cards `translucent`, instanced rocks `blin_clone`, `fast_wave_diralp`) read one 1 MiB vertex buffer (64 B per copy).
  - Its only write is `Map(WRITE_DISCARD)` + `Unmap` on the immediate context at EID 1-2, before the first ExecuteCommandList. So the CPU refills it every frame; no GPU stage writes it.
- **VERIFIED:** between the two frames, 6168 shared copies have bit-identical matrices and sway phase. Only TEXCOORD5.y differs (21 % of copies; HYPOTHESIS: a fade or push value).
  - The positions are fixed data; per frame the CPU only picks which copies to upload.
  - Draws follow a 128 m block grid, in batches of up to 400.
- **MEASURED (7207 copies):** random yaw, scale 0.7-1.0, grass tilted with the slope (median 4.5 deg), no grid. Nearest neighbour about 1.7 m inside each patch at any density; Clark-Evans R median 0.73, so the copies are patchy.
- **Consequence:** this buffer is visual-only (the game cannot read it back). The safe edit point is our grass VS port (the ADR-0051 swap path) or extra draws of the same ranges. Trees are not in this buffer.

## Grass placement offline test (route A, 2026-10-25, `tests\emu\run_grass_place_emu.bat`, africa_water G-buffer pass)

- **VERIFIED (disassembly of the grass PS 6910aa19d4de79af):** Fox's grass PS reads only COLOR0.a, as the alpha-test "vertex alpha". The copy is discarded where `COLOR0.a < g_tex_mesh.x` (8 x 8 dither). So TEXCOORD5.y is the per-copy fade the CPU writes every frame. COLOR0.rgb is unused.
- **VERIFIED (emulator, whole pass EID 222-8740, 1066 draws):**
  - Replay vs RenderDoc RT0: 2.47 % of pixels off by more than 2 / 255.
  - Our grass VS + new PS port (`ground_grass_ps.hlsl`) vs Fox: 0 px differ.
  - GRASS_PLACE (lush / bare patches from a world noise; bare: 50 % kept, 0.75 size, straw; lush: 1.35 size, 25 % taller) changes 12.5 % of the frame, grass only.
  - Look not judged by the human yet. The terrain grass layer stays green under dry tufts. Details: `analysis/grass_placement_recon.md` section 4.

## Grass from the real ground (steps 1 + 2, 2026-10-25, `tests\emu\run_grass_place_emu.bat` + `grass_place_preview.py`)

- **VERIFIED (africa_water water pass, `captures/emu/africa_water` ref_after):** the flat brown area of the G-buffer images is shallow water.
  - Fox's water here is flat 128 m tiles at one level each (-3.89 / -7.23 m).
  - 22.5 % of Fox's grass copies root below that level (terrain height at the roots: 94.1 % within 10 cm).
- **VERIFIED (emulator):** a ground field feeds GRASS_PLACE in the grass VS / PS and the terrain PS port (Near + Far):
  - the field: `ground_field_cs.hlsl`, 512 m round the camera; wet / harsh / track / under water from Fox's terrain height and layer class, its water surfaces and its terrain decals drawn from above;
  - all ports with rules off vs Fox: 0 px on RT0; rules on change 14.7 % of the frame.
- Lit preview (no shadows, Fox's water re-added from the field): grass removed from the channel, a fuller, greener bank strip, drier grass away from the water. The human's look verdict is pending. Details: `analysis/grass_placement_recon.md` section 5.

## Procedural grass G0 (ADR-0065 amendment 1, 2026-10-25, africa_water G-buffer replay)

- **VERIFIED (emulator timing, RTX 4060 Laptop):** command lists recorded once on a deferred context, only their execution timed.
  - Blade clumps from one compaction pass and one indirect draw per frame: 0.09 / 0.21 / 0.26 ms for 6 / 80 / 125 clumps (20 / 35 / 50 m cutoff, 64 blades x 4 segments).
  - One compaction per Fox draw (67): 2.2 ms for the same 6 clumps, nearly all of it waits between dependent compute and draw.
  - Fox's cards with the placement rules cost the same as Fox's (0.6 ms). Blades built from every copy straight from Fox's stream: 5-7 ms.
- **VERIFIED (method):** timestamps around single draws in the emulator counted its own CPU work (cards read 1.5-2 ms); command-list timing gives 0.6 ms.
- The look is pending the human's verdict. Details: DECISIONS ADR-0065 amendment 1.

## Grass species of the Africa map (ADR-0065 amendment 2, 2026-10-25)

- Research with sources: `analysis/africa_grass_species.md`.
  - Savanna: Hyparrhenia, Andropogon, Loudetia (wet drainage lines).
  - Disturbed ground: Imperata.
  - River swamps: papyrus, Phragmites, Typha.
- **VERIFIED (emulator, africa_water, 50 m):** the species table picks Loudetia 58 / papyrus 41 / Phragmites 30 / Typha 7 / Imperata 4 clumps in this flooded channel.
  - With 0.5 wetness taken off for the pick (test), Hyparrhenia 95.
  - Rules off: Fox-exact. Plants 0.16 ms for 140 clumps.
  - The look is pending the human's verdict.

## Probe GI in game: the sky map is not radiance (ADR-0064 amendment 12, 2026-10-25)

- **VERIFIED (computation, `tools/probe_sky_check.py`, order-2 SH sky):** a probe that reads Fox's sky irradiance map as the
  sky's radiance gives, under open sky, 0.79x (up), 0.98x (sideways), 0.83x (tilted 37 deg), 2.40x (down) of the map at the
  normal, i.e. of Fox's own open-sky ambient. With the map turned back into radiance (4 x even part + 1.5 x odd part - 3 x the
  6-axis mean, clamped at 0): 1.00 / 1.02 / 1.00 / 1.34; the exact SH radiance: 1.00 / 1.00 / 1.00 / 0.99.


## Fox's grass and terrain command lists (ADR-0065 G1 recon, 2026-10-25, `tools/rdc_cmdlist_map.py`, africa_water)

- **VERIFIED:** Fox's grass draws are recorded in their own command lists:
  - EID 5765 (2 grass draws);
  - EID 5830 (65 of its 99 draws are grass).
- **VERIFIED:** the terrain colour draws are a separate list (EID 7139, 208 draws), executed after the grass lists on the immediate context.
- **Consequence:** the plugin cannot draw "after the last grass draw" from inside the terrain list (Fox may record lists on parallel threads). G1 runs its plant pass on the immediate context before the first list without grass after lists with grass.
- In this capture `m_eyepos` equals the eye from the view matrix (-R^T t) within 0.1 mm. The river code had seen them differ in game; the grass log prints both.

## The voxel world at Mother Base (ADR-0064 amendment 13, 2026-10-25, snapshots 20261025_124851 / _124907)

- **VERIFIED (snapshot `pg_occ.bin`):** the persistent voxel layer at Mother Base holds 0 cells on levels 0-1 and 27-128 on
  levels 2-5; in Africa (20261025_011432 / _011443) 23-29 thousand per level. `vx_classify_vs` puts every vertex shader with
  BLENDINDICES / BLENDWEIGHT inputs in the per-frame (character) layer, and Fox's main mesh shaders at Mother Base
  (`fox3ddf_blin`, `_nc`, `_subnorm`, `_decal`, `rdc_family_mb_water-frame10247.txt`) all have those inputs.
- **VERIFIED (path tracer, container alley, 128 spp, sky gate 0.94 / 0.99):** Fox's ambient 1.89x the truth (4.2x on the
  alley floor); Fox's ambient x our AOs (as shown, the previous GI) 1.38x (1.58x); the offline probe prototype 1.01x (exact) /
  1.02x (bricks), 84-85 % within 25 %. Sky 78 %, bounce 22 % of the true ambient there.
- **VERIFIED (snapshot):** in that alley the combine's AO multiplies the ambient by 0.36 (Fox's AO 0.82 x the bitmask AO
  0.42); the GI target adds 0.010 against an ambient of 0.667.


## Grass G1 in game (ADR-0065, 2026-10-25, human tests 14:2x and 15:14, Africa riverbank)

- **VERIFIED (log, 1st test):** with plants first switched on, the plugin issued its indirect plant draw on the immediate context (not its own deferred list): uninitialised arguments with Fox's state, then `887a0006` (device hung). The camera came from the CPU scene copies, which exist only while the snapshot / scene capture hooks are armed: eye (0, 0, 0) until a snapshot. Both are fixed: the draw goes into our list, the arguments start at zero, the near list is bounded, and the camera comes from a GPU copy read back on the immediate context.
- **VERIFIED (log, 2nd test, 15:1x):** no device error.
  - The field rebuilds about 2x per second while moving.
  - m_eyepos equals the view-matrix eye.
  - PLANTS runs one plant pass per frame (100-135 per 5 s), copying about 11k Fox copies per frame.
  - Fox's card draws are swapped about 10k per 5 s.
- **Human screenshots 20261025151450 (OFF) / 151452 (PLACED) / 151454 (PLANTS), same spot:**
  - PLANTS: a reed bed with brown cattail spikes on the far bank, tall leaves and stems at the near water's edge.
  - PLACED: subtly drier and sparser than OFF.
  - Seen by the agent: near the camera our blades are lime-bright against Fox's olive grass, and a few very long dark leaves cross the frame close to the lens. The plants have no shadows yet.

## Screen-space GI v2, S0 offline (ADR-0066 amendment 1, 2026-10-25, 12 traced snapshots)

- **VERIFIED (`tools/ssgi_v2_s0.py`, path tracer):** with "off screen = the game's ambient", the screen's open share is about
  twice the true sky visibility in covered places (Mother Base alley 0.80 vs 0.37; alley centre 0.44 vs 0.21), so the plain
  rule (Fox x T + bounce) stays 1.7-2.7x too bright in the alley and the two rooms (8-17 % placed) while it wins outdoors
  (44-67 % vs today's 2-35 %). An adaptive AO, Fox x T^(1 + 3 (1 - T)) + bounce, gives a median of 38.4 % placed at level
  1.13x over the main six (today 24.7 %, 1.59x; vanilla 23.5 %, 1.65x).
- **VERIFIED:** the bitmask march has 2-3x less per-frame noise than cosine rays at the same budget (4 directions, no history:
  13-56 % vs 50-78 % of the pixels change > 3 %) and is at least as accurate; a 15 m reach did not beat 5 m.
- **VERIFIED:** blanking the left third changes > 3 % of the remaining pixels' light on 35 % (rooms), 29 % (alley), 2-22 %
  (outdoors).

## The game's exposure meter input in the dark (ADR-0063 amendment 2, 2026-10-25, H0 snapshots)

- **VERIFIED (`tools/eye_h1_check.py`):** the combine target's alpha (sqrt(L / 32), 8-bit, what Fox's own auto exposure
  reads) has almost no precision in a dark room before Fox's exposure has caught up: in `20261024_103725` (Fox's exposure
  still rising) the room's points sat at 1-2 of 255 levels, and a meter that put alpha 0 at its darkest bin read 0.78 stop
  low. Counting alpha 0 as 0.2 of a step put the meter within 0.004 stop of the exact one there. On the outdoor frames and the
  settled room, the 8-bit path is within 0.016 stop of the exact meter.

## Voxel GI v2, V0 offline and the game's voxel world (ADR-0068 amendments 1-2, 2026-10-26)

- **VERIFIED (`tools/vgi_v0.py`, 12 traced snapshots):** per-pixel rays through a game-like voxel world (6 cm bricks on levels
  0-1, the sun from the triangles as the shadow map's stand-in, the sky's radiance, light stored per cell side) put a median of
  84.6 % of the main six within 25 % of the path tracer (today's GI 24.7 %); a surface cache (each side's own light read at the
  pixel) 74.4 %. Cone gathers (6 x 60 deg) fail both ways: rooms 7-9x too bright, the Mother Base alley 4x too dark.
- **VERIFIED:** light stored per 0.5 m cell (one colour, the game's radiance grid) makes the rooms 3-4x too bright: a wall's
  sunlit outside and shaded inside share a value. Per side of 0.5 m blocks still loses half the rooms' accuracy (cache 57 ->
  25-27 %); per side at 25 cm keeps it.
- **VERIFIED (`tools/vgi_v0_noise.py`):** per-pixel voxel rays at 4-16 rays a pixel change > 3 % between frames on 85-98 % of
  the pixels (60-95 % after a 5 x 5 box): not usable without a screen-space history.
- **VERIFIED (snapshot `20261025_151836`, its `pg_occ.bin`):** the game's persistent voxel world held the surfaces of only 44 %
  of the visible pixels (own cell or a neighbour occupied): 33 % within 8 m, 42 % at 8-25 m, 81 % beyond 25 m; the house in
  front of the camera was absent while the ground was there. The window origin matched the snapshot's PGVOX record (the slot
  mapping is right).

## Terrain blending B0: height above the ground in the finished G-buffer (ADR-0072, 2026-10-28, `phase2a_field_exhigh`, `4wd_night`)

`tools/rdc_terrain_blend_b0.py` (export, `captures/emu/<capture>_tblend/`) + `tools/terrain_blend_b0.py` (numpy).
- **VERIFIED (both captures):** the order is terrain depth pre-pass (field EID 127-1047, night 127-1121), then models (first
  1101 / 1176), terrain colour (5864 / 6150), camera velocity (8545 / 9406); no terrain depth draw after the first model.
  So the depth after the last pre-pass draw is the terrain alone, and `final depth == terrain-only depth` marks the
  terrain pixels exactly; nearer = a model in front.
- **VERIFIED:** the camera-velocity draw's `cPSScene` (PS b2, 480 B) holds camera -> world in rows 16..18 (last column = the
  eye, row 20), projection rows 4..7 (x scale negative, -1.75 / 3.111 at 1920x1080), view z = [21].z / (depth - [21].w)
  (0.069 / depth). Rows 8..10 are NOT the view here (river v3's forward-pass layout differs).
- **VERIFIED:** terrain pixels against the heightmap (`terrain_height.py`, Afghanistan constants 8192 m, 566.57 m from
  188.44): 99.9 % (field) / 100 % (night) within 10 cm, median 0.000 m. Height above the ground is exact to a few cm.
- **VERIFIED:** G-buffer RT2 first byte (memory order B) is the material class: 19 rocks, cliffs and flat stones (the
  terrain's rock layer has the same 19), 43 grass and bushes, 25 tree trunks, 140 / 116 / 129 / 110 / 107 Snake (clothes,
  gloves, hair, skin), 118 / 100 the jeep; terrain pixels 19 / 20 / 42.
- **VERIFIED:** stencil bit 0 after the object-velocity pass = moving: all of Snake, the jeep, grass in the wind (field:
  77,786 grass px), ~1 % of the rock pixels round Snake; terrain pixels 0 (983 field px next to Snake); the terrain-only
  depth's stencil is all 0.
- **VERIFIED:** still model pixels within -0.25..0.5 m of the ground, grass (43) left out: field 32,473 px (3.2 % of the
  screen, 100 % rocks), night 34,695 px (1.9 %, 96 % rocks, 4 % trunks). The band follows the cliff and boulder bases and
  the cliff tops where the plateau's ground meets them; nothing on Snake or the jeep. Flat stones lying on the ground are
  inside the band entirely (a full blend would turn them into ground). Walls / buildings: not in these captures (untested).

## Terrain blending B1: the blend offline (ADR-0072 amendment 2, 2026-10-28, `tests\emu\run_terrain_blend_emu.bat`)

`src/shaders/custom/terrain_blend_ps.hlsl` (+ `src/shaders/custom/terrain_material.hlsli`) drawn full screen over the B0
G-buffers with Fox's terrain colour draw's own bindings (`captures/emu/<capture>_tblend_tex`).
- **VERIFIED (GROUND, both captures):** the ground's material evaluated at a pixel's world xz (mips from the pixel's size
  on the ground, not screen derivatives) reproduces what Fox's terrain shader wrote on its own pixels nearer than 100 m:
  albedo error median 0.0-0.3 / 255 (p90 1.7-2.7), class 100 % equal, normal angle median 4.2-4.5 deg (p90 8.2-9.4)
  with the heightmap slope over +-2 m (+-1 m: 5.3 deg). The far terrain shader's world-texture fade starts at 230 m
  (VS localParam[3] = 230, 1/26): irrelevant inside the 140 m blend range.
- **VERIFIED (KEEP):** with discard on sky, terrain (depth <= terrain-only depth), moving (stencil bit 0) and grass (class
  43), 0 of 1.48-1.70 million such pixels differ from Fox's on all three targets.
- **VERIFIED (images, stand-in lighting):** a 0.5 m band with full weight dissolved the flat stones lying in the grass
  (25,601 changed px in the field frame, mostly stones). Requiring the screen points 0.6 m and 1.2 m straight above the
  pixel to show the same still, non-grass model within 1 m of depth ("stands up") keeps the stones bit for bit and the
  skirts on the cliff and hill bases (field 6,600 px changed, night 31,158 with the band x1.6 on up-facing surfaces and
  0.15 m edge noise). The night rock hill's hard grey-on-sand line becomes a sand skirt with a ragged top; a ~1 m boulder
  gets half the weight (one probe of two).
