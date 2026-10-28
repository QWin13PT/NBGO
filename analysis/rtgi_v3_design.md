# RTGI v3: audit of the ray-traced GI and a redesign (ADR-0058, proposed 2026-10-22)

Human, 2026-10-22: a full redesign of the RTGI and ray-traced system, "substantially better, not incremental patches", in
phases: audit, comparison of approaches, edge cases, architecture and code, validation. **This file covers phases 1-3, the
architecture and the validation plan. The code follows in the next message, after the questions below are answered (the
human allowed this split).** Nothing in the game changes. The only new tool is `tools/rtgi_flicker_meter.py` (offline
measurement, section 1.1).

Confidence marks as everywhere: VERIFIED (evidence linked), LIKELY, HYPOTHESIS, ESTIMATE (a number not measured yet).

## In plain words

**What is wrong today.** The ray-traced GI measures light at points ("probes") placed on a grid fixed to the **screen**.
Every frame those points land on slightly different spots of the world: the camera moves, and DLAA shifts the camera by part
of a pixel every frame. Each probe's answer carries a little noise, so the light shimmers when you stand still and swims
when you move. Under the probes, the light memory re-measures each cell with only 4 random rays and blends the result in,
so it never settles. The finished light arrives 2-3 frames late, as a picture of an older frame that has to be pushed into
place. Anything the old frame did not see is guessed: edge strips when you turn, trails behind moving things. It costs
15-21 ms in game.

**What I propose.** Measure the light on a 3D grid of points fixed to the **world** (a "light volume": nested boxes round
the camera, points every 0.5 m near you and every 13.5 m far away). The same hardware rays trace it. Each point is updated
a little every frame and blended over time. In the current frame, every pixel reads the volume at its own position.

- No point moves when the camera moves, so nothing swims.
- Nothing is pushed into place, so there are no trails and no edge strips.
- Small detail in corners and under objects comes from a short-range "near field": screen-space GTAO by default, short rays
  at High.

**What you would see.** The light level and colour stay as today, because the volume is scored against the same
path-traced truth. The light holds still whether you stand or move, with no edge strip and no trails. At Balanced, corners
are a little softer than today's best. A lamp switching on or off settles in about 0.2-0.3 s instead of at once.

**What it costs.** About 2-3 ms at Balanced (ESTIMATE), against 15-21 ms today.

## Questions that change the recommendation

I continued with the assumption in the last column. If an answer differs, the affected sections change before the code.

| # | Question | What it changes | Assumption used |
|---|---|---|---|
| Q1 | Is temporal accumulation **on the screen** still a "no"? This design uses history **in world space** only: each probe blends its new rays into its old value, so light changes take ~0.2-0.5 s, and nothing smears geometry. | If screen history is acceptable, a ReSTIR-style per-pixel path (2.2 #5) becomes a candidate for the High preset's near field. | No screen history by default; world history yes. |
| Q2 | Budget: GI <= 4 ms at Balanced on the RTX 4060 Laptop at 2560 x 1440? The testing rules give the whole mod 5-6 ms on a 3060. You said visuals first, but today's 15-21 ms is also why the result is 2-3 frames late, so here cost is a quality problem too. | Cascade sizes and probe budget per frame (4.4). | Balanced 4 ms, High 6 ms. **Answered 2026-10-22:** the laptop is not the reference (the mod runs on other PCs too), and DLSS and Smooth Motion may come later. Cost is now set per preset (5.1); the laptop is only the measuring instrument. |
| Q3 | Interiors: keep the deliberate interior lift (you chose "keep today's look" on 2026-10-16)? | Whether the lift stays as a tunable. | Kept, now driven by the volume's sky visibility instead of the per-pixel rays'. |
| Q4 | Order against ADR-0056 W1: build the volume on today's ray scene first, then move it onto W1? Or W1 first? | Build order (section 6). | Volume first: its time blending turns scene churn into slow, small changes. W1 then removes leaks from walls the game culled. |
| Q5 | Near field at Balanced: GTAO (screen space, current frame, no lag, blind off screen) or short rays (accurate, but 2-3 frames late and holes to fill)? | Balanced cost and look in corners. | GTAO at Balanced, rays at High. |

## 0. The system today

```
D3D11 (the game, frame N)                                  D3D12 side (runs during frame N+2 .. N+3)
G-buffer draws --stream-out--> triangles, slot N % 3 -----> BLAS of this frame (up to 700 k triangles, rebuilt every pass)
                                                             + persistent table BLAS (1 M slots, rebuilt every few passes)
ambient upsample: rt_prep (half-res positions, normals) -->  rt_vis_cs: sun / lamp shadows, R1 mirror rays, water rays
combine: rt_rad (albedo, direct = light - our ambient) --->  RTGI v2: G1 light memory (hash cells, 4-ray relight, blended)
                                                                      G2 screen probes (8 x 8 half-res tiles, 256 rays)
                                                                      G3 contact rays (4 per pixel) -> packed GI per pixel
frame N+2 / N+3: rt_resolve (reproject with the ray frame's camera, 3 x 3 position match, R = ours / Fox's ambient)
               -> hole fill (same surface, then pyramid) -> depth-aware upsample -> apply: Fox's ambient x R (takeover)
```

## 1. Audit

### 1.1 New measurement: the flicker the meter sees, reproduced offline

`tools/rtgi_flicker_meter.py` runs the game's own RTGI v2 shaders (`rtgi2_ingame.exe`, game settings: leaf 0.6, steady,
strict, fixed leaves). It scores the ambient the resolve would make (`rtgi2_ingame_score.py`) at the in-game meter's
thresholds, not only at the ADR-0056 gate's 25 %. Each row is the share of traced pixels whose ambient changes by more
than the threshold.

The rows:

- **Still view:** nothing changes at all. Only the light memory's relight runs on.
- **Keys:** every world-position key moved by 1-2 cm.
- **Jitter:** every traced point slid a quarter of a half-res pixel in x and y along its own surface. That is about DLAA's
  largest offset. Silhouettes were left unmoved, so this is a lower bound.

| snapshot | perturbation | > 3 % | > 10 % | > 25 % (the gate) |
|---|---|---|---|---|
| shed 20261019_230110 | still view | 0.41 | 0.24 | 0.09 |
| | keys 1-2 cm | 8.16 | 1.24 | 0.51 |
| | jitter | 6.12 | 1.64 | 0.64 |
| river canyon 20261018_215005 | still view | **1.88** | 0.13 | 0.01 |
| | keys 1-2 cm | 2.96 | 0.30 | 0.03 |
| | jitter | **4.27** | 0.67 | 0.11 |

By distance in the canyon, the still view gives 3.74 / 0.57 / 1.81 / 0.99 % > 3 % at 0-10 / 10-50 / 50-200 / 200+ m, and
jitter gives 4.94 / 1.52 / 6.87 / 2.26 %.

In game, the photo-mode meter (2026-10-22, still camera) read 1.2-1.5 % of pixels changing > 3 % and 0.2-0.3 % > 10 % with
everything on, and 0.3-0.5 % with End.

What this says:

1. **With nothing changing at all, the light memory alone moves 1.9 % of the canyon's pixels by more than 3 % between two
   frames.** That is the size of the excess the meter measures. It is the relight's noise floor (1.2 (a)).
2. **Half a pixel of camera jitter moves 4-6 %.** The probes' answers depend on exactly which points the pixels sample
   (1.2 (d)). In motion it is larger still.
3. **The ADR-0056 gate (25 %) passed all of this** (0.01-0.64 %). It was too loose for what the eye sees. Section 5 moves
   the gates to 3 % and 10 %.

### 1.2 Each reported flaw and its root cause

"Fundamental" means it comes with the algorithm (screen-anchored sampling without history, or an async screen-space
output). "Fixable" means a bug or a design detail.

| Flaw | Root cause in our code | Evidence | Kind |
|---|---|---|---|
| **Noise / boiling, flicker while still** | (a) The relight traces 4 fresh random rays per cell every 2nd pass and blends them in at >= 1/12. That leaves a permanent noise floor of ~10 % per cell when one ray's light varies by +-100 % (EMA noise = sqrt(a / (2 - a)) x sigma / sqrt(4)). Contact rays and adaptive probes read single cells. | 1.1 still view; `rtgi_v2_cs.hlsl:1304-1354` (seed `g_seed`, `al`) | fixable |
| | (b) The relight reads (`CacheLight`, parity 0) and writes (parity 0) the same indirect light in one dispatch, so the result depends on the order threads run in. RGB is written in two separate stores, so a reader can see a torn colour. | `rtgi_v2_cs.hlsl:564, 1351-1353`; `rtgi_cache.hlsli:131-136` | bug |
| | (c) A cell's direct light is this pass's visible pixels, half-blended each pass. It carries Fox's screen-fixed 2 x 2 shadow dither, its cascade-blend dither and our PCSS IGN rotation, all of which slide against the world under DLAA jitter. Cells with few pixels (far, thin) flicker, and so does their bounce. | `rtgi_v2_cs.hlsl:737-739`; `lighting_stability_review.md` | fixable |
| | (d) Probes sit on the screen grid. Placement ("valid pixel nearest the tile centre"), the adaptive coverage test and the resolve's 3 x 3 position match all run on points that DLAA moves every frame (row 28 shifted, positions rebuilt at the jittered sample). At silhouettes a probe jumps between surfaces. Adaptive probes come and go with the camera still (log: 1217 -> 1298). | 1.1 jitter; `RtgiProbePlace :770-803`, `RtgiProbeCover :887-937`, `rt_resolve_cs.hlsl:247-270`; `mgsvcs_core.cpp:5461-5471` | fundamental (screen probes, no history) |
| | (e) "Steady rays" fix the sample pattern to screen tiles and pixels. A still view keeps its noise frozen, and a moving view drags it along: temporal noise turned into swimming. | `PatSeed :132-142` | fundamental (same) |
| | (f) The ray scene is this frame's draws (culling, level of detail). HYPOTHESIS: wind-swayed leaf cards cross the 25 cm cells that decide whether they block, every frame, even in photo mode. | ADR-0056 context; `CardBlocksFixed :186-195` | W1 / fixable |
| **Ghosting, lag** | The result is >= 2 frames old (3-slot ring) and the GI pass costs 15-21 ms, so it is often 3 frames old. The screen-space output must be reprojected; moving objects never match and get filled from neighbours. Light lag is uneven: seen cells blend over ~0.4-0.8 s, unseen cells take a new sun ray at once. | `mgsvcs_rt.h:7-13`; `rtgi_v2.md` in-game test 1 | latency: fundamental (async screen output); light lag: tunable |
| **Light leaking** | (a) Occluders are missing: walls and roofs Fox culled this frame do not exist for the rays, so sky rays escape indoors. (b) Ray offsets grow with distance (TMin 2 cm + 0.2 % of d: 12 cm at 50 m, 42 cm at 200 m), so thin walls and wall-floor joints are skipped. (c) Light memory cells grow with camera distance: 1 m at 32 m, 4 m at 128 m, up to 128 m. Seen from afar, inside and outside share a cell. | `RtgiProbeTrace :961-962`, `RtgiNear :1104-1105`, `rtgi_cache.hlsli:46-57` | (a) W1; (b), (c) fixable |
| **Thin geometry, foliage** | No alpha cut-outs in D3D12 (cards block 60 % of rays, decided per 25 cm cell). Positions are point-sampled at half resolution (one of 4 pixels). The geometric normal rebuilt from depth fails on 1-2 px wide objects. Probe tiles are 16 x 16 screen pixels. Where no probe fits, pixels trace 8 rays of their own (noisy). | `rt_prep_cs.hlsl:113, 133-146`; `RtgiInterp :1239-1270` | partly fundamental (no textures); the rest fixable |
| **Disocclusion at screen edges** | The output is a picture of an older frame. The only world data, the light memory, lives on the D3D12 side, where D3D11 cannot read it. | `rtgi_v2.md` ("the strip a turn brings in has no data") | fundamental (output format) |
| **Sky / background contamination** | (a) Missing geometry reads as open sky (interiors, canyons). (b) The sky light switches between 5 owners: the model sky, Fox's sky map, the S3 weather share, S6 clouds and the night hand-back. Each hand-off is a possible seam (the open "dawn colour seam"). | `rt_resolve_cs.hlsl:104-164` | (a) W1; (b) design debt |
| **Banding** | (a) The memory's direct light is summed in fixed point x 64, so it steps in 1/64 of a light-buffer unit and anything below 1/128 vanishes (night, dim lamps: part of "looks bad when there is little light"). (b) The median albedo is quantized to 64 bins. (c) Cell sizes double at 8 / 16 / 32 / 64 m from the camera: rings that move with it. | `RtgiCacheWrite :657-659`, `RtgiCacheResolve :673-704`, `RtgiCacheKey` | fixable |
| **Flicker on camera cuts** | The old picture belongs to the old camera, so every match fails for 2-3 frames (guess, then pop), and every probe is new. | design | fundamental (screen output) |
| **Energy gain / loss** | (a) HYPOTHESIS: Fox's indoor fill lights count as "direct" at hits and get bounced again (a double count). (b) Unseen surfaces take the frame's median albedo, which changes as the view does. (c) Fresh cells start with 0 indirect, so corners stay dark for ~1 s after entering a room. (d) Leaves pass 60 % of the light, untinted. Albedo itself is fine: we read Fox's own albedo view, as its combine does (`hdr = AO x (spec + diff x albedo)`). | `b94d5406d4afc98b-ps_replace.hlsl:6`; `CacheLight :542-556` | (a) verify; (b), (c) fixable |
| **Acne / contact detachment (GI)** | Contact darkening starts only beyond TMin (4 cm at 10 m). Positions are rebuilt from half-res depth. Fox's tessellated relief is not in the BVH (`rt_lift` patches it). | as above | partly fixable |
| **Fast camera, aiming** | Latency plus screen probes. Also, the contact radius and the probe footprint follow the pixel angle, so zooming or aiming changes the GI itself (the GI part of "aim -> flicker"). | `RtgiContactRadius(dist, PxAngle(), ...)` at `:960, :1103` | fundamental (screen-based sizes) |
| **Interiors vs exteriors** | In the shed, 78 % of the rays land off screen, so everything depends on the light memory, which is noisy, starts black and misses culled walls. | `rtgi_v2.md` G1 | fixable / W1 |
| **Performance spikes** | Every pass rebuilds the whole BLAS of this frame (up to 700 k triangles). The table BLAS (all 1 M slots) is rebuilt every few passes. Relight cost follows the live cell count (18.7-114 k). Adaptive probes and fallback pixels vary. `LampsAt` loops over 128 lamps for each new cell. Leaves use the non-opaque traversal. In game: BLAS + TLAS + world 4.9 ms, rays + denoise 26 ms, peaks 48 ms. | `mgsvcs_rt.h:1546-1633`; ADR-0056 context | fixable (fixed budgets, W1 instancing) |

### 1.3 What is physically or mathematically wrong (or questionable)

1. **The relight is a non-converging estimator.** For a static scene a running mean should converge: alpha = 1 / n, with
   change detection to restart. A fixed alpha >= 1/12 with fresh random rays keeps the variance of a ~23-sample average
   forever (1.1).
2. **A read/write race in one dispatch, plus torn RGB writes.** The result is not deterministic.
3. **Fixed-point direct light with an absolute step of 1/64.** It is biased toward 0 for dim light. It needs a scale that
   follows the frame's light level, plus stochastic rounding.
4. **Cell size depends on camera distance**, so the same world point changes cell as you walk, and its light is learnt
   again (a pop) at each power of two.
5. **The guessed albedo is the frame's global median**: view-dependent, in 1/64 steps.
6. **Ray offsets scale with distance**, not with the actual position error. That costs contact darkening and lets light
   through thin walls at range.
7. **Sizes depend on the field of view.** The contact radius and the probe footprint are measured in pixels, so the light
   changes with zoom.
8. **Two different "direct light" sources at hits.** On screen, a hit takes that pixel's own light (dithered). Off screen,
   it takes a cell average or one shadow ray. A hit crossing the screen border, or the strict test, jumps between them.
9. **Units are tied to the exposure.** Everything is stored in exposure-scaled light-buffer units. If the exposure moves
   (eye adaptation), the stored light is wrong until learnt again, and the GI and the exposure feed each other. This is
   what the "Eye adaptation OFF" card tests. Fix by construction: store exposure-free values (4.2).
10. **The ray rule is biased on purpose.** Probe rays are cosine-distributed round the shading normal and mirrored above the
    geometric one, but weighted as if unmirrored. It matches Fox's up-facing grass normals and scored better (`rtgi_v2.md`);
    keep it and document it.
11. **The sky is approximated with the bent normal** (visibility x sky(bent direction)). That is fine for diffuse light, and
    its exactness depends on whether Fox's sky map holds radiance or is pre-blurred (1.5 #4).

### 1.4 What is sound and stays

- **The D3D12 side-device with shared textures and fences** (VERIFIED 2026-10-12). DXR in this D3D11 game is solved; the
  template's "is DXR realistic" question is answered here.
- **The measurement set-up**: the path-traced truth (`tests/ref/ref_trace.cpp`), scores (`tools/rtgi_score.py`), the
  stability tool, snapshots, the in-game harness and the flicker meter. Every decision below is gated on it.
- **A world-anchored surface memory** (albedo and direct light learnt from the screen). Its key and units change; its idea
  stays.
- **The strict screen-hit test, leaf decisions by world position** (until W1 gives cards an identity), **one sky owner**
  (the resolve's `SkyLight` as SH), **T1 / V1 sun visibility**, **the lamp memory**, **`AMB_CAP`** (the bounce reads
  physical light, never our lift).
- **The B / R interface** into the existing upsample and apply chain. v3 writes it the way v2 wrote v1's format, so the
  apply pass does not change.
- **No screen-space history by default** (the human's preference, 2026-10-09).

### 1.5 Fox Engine facts this relies on, and how to verify each

| # | Fact or assumption | Status | How to verify |
|---|---|---|---|
| 1 | Light buffers are RGBA16F at the screen size; the combine is `AO x (specular + diffuse x albedo)` | VERIFIED (FINDINGS: sun draw ONE+ONE into RGBA16F; our matched combine `b94d5406d4afc98b-ps_replace.hlsl:6`) | done |
| 2 | Fox's ambient = baked SH probe volumes + a sky SH, half res, upsampled by `BilateralUpscale2x2` (`21753ba508632260`) **before** the sun and local lights | VERIFIED (FINDINGS "Fox's GI is baked SH") | done |
| 3 | Our albedo matches the combine's (same SRV). Whether that view is `_SRGB` is unknown, but we match Fox either way | LIKELY | RenderDoc, combine EID: the t8 SRV format; record it in FINDINGS |
| 4 | Fox's sky map (t9 of the ambient, `FoxSky`) holds radiance (sharp) vs pre-blurred (irradiance-like) | UNKNOWN | Dump the texture from a snapshot. A sun glow or sharp horizon means radiance. Also compare its cosine-convolved SH with Fox's ambient sky SH term |
| 5 | Exposure `cPSScene[23].z` is fixed per scene / time of day vs changing per frame (eye adaptation) | UNKNOWN (eye adaptation exists in Fox) | Log `[23].z` every frame for 60 s while walking from a dark hut into the sun. v3 stores exposure-free values either way |
| 6 | DLAA jitter shifts row 28; positions are rebuilt correctly, at the jittered sample point | VERIFIED (`mgsvcs_core.cpp:5461-5471`; `rt_prep_cs.hlsl:52-53`) | done |
| 7 | Wind animates vegetation in the vertex shader, so stream-out triangles move in a still photo-mode view | HYPOTHESIS (FINDINGS: wind-animated trees write object velocity r = 1) | Two snapshots with `RTGEOM` 1 s apart in photo mode; diff the leaf-card centroids |
| 8 | Interiors carry artist fill lights (fake bounce) that our bounce counts again | HYPOTHESIS | The lantern-room capture: list the local lights (radius, shadow flag, colour, placement). Score the truth with and without them |
| 9 | Fox's object velocity covers moving objects (characters, vehicles, wind trees); grass writes none | VERIFIED (FINDINGS "F7 velocity view") | done |
| 10 | Fox's shadow set-up switches range with game state (37-192 m) | LIKELY (`lighting_stability_review.md`) | The `diag_shadow_log` while aiming, entering a base, riding |
| 11 | G-buffer normal decode (`xy = rg x 2 - 1`, `z = 2b^2 - 1`); depth `z = row21.z / (d - row21.w)`, sky d = 0 | VERIFIED (FINDINGS SSAO asm) | done |
| 12 | Fox's terrain is in the ray capture (kind 4); Fox's own tessellated draws are not | LIKELY (capture census log) | The census line at a vista |
| 13 | Forward surfaces (water, glass, particles, hair) are not in the G-buffer, so not in the surface memory | LIKELY | Pass order in a RenderDoc capture |
| 14 | Fox culls geometry behind the camera and occluded geometry, so the per-frame ray scene misses it | LIKELY (W1a probe: most objects not drawn every frame) | W1a log; 180 deg turn in the harness with two snapshots |
| 15 | Emissive surfaces (bulbs, screens, fire) write into the diffuse light buffer before the combine | HYPOTHESIS | RenderDoc: draws writing 2192 that are not light volumes |
| 16 | Typed UAV loads of RGBA16F / RG16F work on a D3D11-created shared texture opened in D3D12 | LIKELY (RTX supports the additional typed-UAV-load formats) | `CheckFeatureSupport(D3D12_FEATURE_D3D12_OPTIONS).TypedUAVLoadAdditionalFormats` at init, logged; fall back to a structured buffer + copy |

## 2. Approaches compared

### 2.1 Inputs we have

| Input | Have it? | Where |
|---|---|---|
| Hardware rays (DXR 1.1 inline queries), triangles of this frame's G-buffer draws + a static table | yes | `mgsvcs_rt.h`, `rt_so_gs.hlsl` |
| Depth, G-buffer normal, albedo, material / roughness, full res | yes | Fox's targets (FINDINGS) |
| Lit diffuse light (sun, lamps, Fox ambient) at the combine; our ambient change | yes | `rt_rad_cs`, `AMB_CAP` |
| Motion: float camera reprojection + Fox's object velocity (float) | yes | `[dlaa]` path (FINDINGS 2026-10-04) |
| Sun / moon direction and colour, exposure, lamp constants (128), sky SH, terrain heights (8 km), T1 | yes | `rt_prep_cs` extra row, lamp memory, `mgsvcs_rt_terrain.h`, `mgsvcs_sunvis.h` |
| Material textures and UVs in D3D12 (alpha cut-outs, albedo off screen) | **no** | parked (needs a descriptor heap of Fox's textures) |
| Stable object identity across frames | **not yet** | W1 recon: key = index buffer + range + world translation |
| Off-screen geometry | partial | static table; W1 + Fox's shadow-pass casters |
| Emissive as its own buffer | no (HYPOTHESIS: it is in the light buffer) | 1.5 #15 |

### 2.2 GI approaches

Each entry gives how it works, what it needs, its quality and cost, how it behaves over time, how it fails in MGSV, its
risk here, and the verdict.

**1. Screen-space ray-marched GI (SSGI), importance-sampled.** Each pixel marches a few rays through the depth buffer and
takes the lit colour where they hit. *Needs:* depth, normals, last frame's lit image; we have them. *Good at:* cheap
on-screen colour bleeding. *Cannot:* see anything off screen or behind a surface, and needs a thickness guess, so thin
objects leak and occlude wrongly. *Cost:* 1-2 ms at half res with 1-2 rays; needs temporal and spatial denoising. *MGSV:*
the shed is 78 % off-screen hits; jungle canopies over the camera; Mother Base corridors; cutscene cuts lose the history.
*Risk:* low (we have `[gi]` SCREEN-SPACE). **Verdict: reject as the ray-traced path; keep as the non-RT mode** (today's GI
SCREEN-SPACE) for cards without DXR.

**2. Horizon-based indirect (HBIL / GTAO with bounce / visibility-bitmask SSIL).** The hemisphere is found by slicing the
depth buffer (horizon angles or a bitmask with a thickness guess), which gives occlusion and a near bounce from the lit
image. *Needs:* what we have (`ssilvb_cs.hlsl` and GTAO exist). *Good at:* clean, stable, cheap contact occlusion at the
current frame, with no lag and no holes. *Cannot:* off screen, long range, or multi-bounce. *Cost:* 0.5-1 ms. *Stability:*
good with a small spatial filter. *MGSV:* thin wires and grass over-occlude, and halos appear at depth edges against the
sky. *Risk:* very low. **Verdict: use partially, as the near field at Balanced and as the hole fill at High** (radius in
world metres, not pixels).

**3. Screen-space probes / screen radiance cache (today's G2; Lumen's screen probes).** Probes on a screen grid gather many
rays each, and pixels interpolate their neighbours. *Needs:* rays (we have them). *Good at:* detail at the tile scale,
offline accuracy (shed 96 % placed). *Cannot:* stay still without history, because the probes re-place every frame (1.1:
4-6 % of pixels on half a pixel of jitter). Lumen solves that with jittered placement plus temporal filtering, i.e. screen
history. *Cost:* today ~4 ms for probes alone (offline), 15-21 ms for the whole pass in game. *MGSV:* swims during camera
pans, flips at silhouettes, the edge strip on turns, the 2-3 frame lag. *Risk:* exists. **Verdict: reject as the final
gather; keep the code as the archived v2.** With screen history (Q1 = yes) it would become the fallback F-B (2.6).

**4. Radiance cascades (screen-space or hybrid).** Probes at several resolutions, where finer cascades hold near,
low-angular-resolution light and coarser ones far, high-angular light, merged cascade to cascade. *Needs:* depth (screen
variant) or a 3D scene (world variant). *Good at:* noise-free results by construction in 2D. *Cannot:* the screen variant
is screen-blind like SSGI, and a 3D world variant costs memory as cascades x directions and is still research (no shipped
3D game at this scale). *Cost:* a 3D world version for a 300 m range does not fit 4 ms on a laptop GPU (ESTIMATE).
*Stability:* good. *MGSV:* open terrain to 4 km is the worst case for its memory. *Risk:* high (new, no reference to
compare against). **Verdict: reject** for now.

**5. ReSTIR GI on screen samples.** Each pixel traces one path sample, and reservoirs reuse the best samples from last frame
and from neighbours, re-checked with visibility rays, followed by a denoiser such as ReLAX. *Needs:* rays, motion vectors
(we have them), per-pixel history buffers, a denoiser. *Good at:* the best per-pixel detail and contact colour bleeding.
*Cannot:* avoid screen history (temporal reuse is the method). The output is still a screen picture 2-3 frames late, so it
keeps the edge strip and reprojection problems. *Cost:* ~2-4 ms + ~1.5-2 ms denoise at half res (ESTIMATE). *Stability:*
boiling from correlated reuse and ghosting on disocclusion unless tuned carefully. *MGSV:* foliage (reuse across leaves),
cuts, aiming. *Risk:* high (big integration, the human's no-history rule). **Verdict: reject as the base; revisit for
specular (R1) or a High-preset near field if Q1 = yes.**

**6. World-space probe grid (DDGI-style), traced with hardware rays.** A 3D grid of probes round the camera, in nested boxes
that scroll with it. Each probe traces 64-256 rays a few times a second and stores irradiance and a distance map in small
octahedral textures. A pixel blends its 8 surrounding probes, weighted by a visibility test against the distance map, which
stops light from crossing walls. *Needs:* rays (yes), hit lighting (surface memory + sun visibility + lamps: yes), a way for
D3D11 to read the probes (shared textures: the VERIFIED pattern). *Good at:* fully world-anchored, so camera motion, cuts,
zoom and jitter do not change it. Any point can read it in the current frame: pixels, characters, water, fog later, off
screen. Multi-bounce comes for free. Cost is fixed. *Cannot:* resolve detail below the probe spacing (needs a near field),
and walls thinner than ~a tenth of the spacing can leak where probes sit close to them. *Cost:* ~1.5-2.5 ms at Balanced
(ESTIMATE, 4.3). *Stability:* blended in probe space; lag on light changes (change detection cuts it to ~0.2 s).
*MGSV:* single-plank huts and tent cloth (leaks), moving vehicle interiors (probes cannot follow), probes inside the ground
on slopes (relocation and classification). *Risk:* medium (well documented: Majercik et al. 2019 / 2021, the RTXGI SDK).
**Verdict: use, as the backbone.**

**7. Voxel / SDF / depth-reconstructed volume tracing in compute (incl. multi-layer depth, depth peeling).** A coarse 3D copy
of the scene, traced with cones or marched. *Needs:* a voxelizer (we have the archived ADR-0038/0039 one). *Good at:* no
DXR needed. *Cannot:* match triangle rays for accuracy; 0.5 m voxels are rough ("rough at Mother Base"). Depth peeling
fixes thickness for SSGI but still sees nothing off screen. *Cost:* similar to rays, worse quality. **Verdict: reject**
(archived already; hardware rays supersede it).

**8. Hybrid: screen-space / ray near field + world-space far field + the game's baked ambient beyond.** Short-range detail
per pixel, the probe volume for everything at probe scale, and Fox's baked SH ambient (recoloured by our sky, today's `Rm`)
past the last cascade, cross-faded with no hard edge. **Verdict: use. This is the recommendation (2.6)**, with #6 as the
far field and #2 or short rays as the near field.

**9. Hardware RT (DXR) in a DX11 game.** Realistic, and **already working here**: a D3D12 device on the game's adapter,
D3D11-created NT-handle textures opened in D3D12, a shared fence, triangles by stream-out of the game's own G-buffer draws
(VERIFIED 2026-10-12). What it costs: 2-3 frames of latency unless same-frame mode works (it cannot for the GI, because the
resolve shares the ray-input command list), plus geometry limited to what the game draws (W1). **Verdict: keep. The design
works around its latency by putting the output in world space.**

**10. Surfels (EA SEED's GIBS).** Small surface discs are spawned from the G-buffer where coverage is low, kept in world
space, each integrating its own rays over time, and pixels gather nearby surfels. *Good at:* surface-attached, so no
in-wall probes; adapts its resolution to the screen. *Cannot:* easily light characters or moving objects (surfels must
follow skinned meshes), and its spawning and recycling are complex. *Risk:* high. **Verdict: use partially.** The surface
memory (albedo + direct per cell) is a surfel-like cache for hit lighting, but not for the final apply.

**11. Neural options (DLSS Ray Reconstruction, neural radiance cache).** RR replaces the denoiser and upscaler of a D3D12 /
Vulkan path-traced frame and needs its guide buffers. The game is D3D11 and our rays are on a side device, so it is
**not possible** without moving the whole post chain to D3D12. A neural radiance cache needs training per frame (a CUDA
framework, not HLSL). **Verdict: reject.**

### 2.3 Shadow approaches (ADR-0056 owns them; the GI only reads its answer)

| Approach | How | Verdict for MGSV |
|---|---|---|
| Screen-space contact shadows (thickness guess) | march the depth toward the sun, today 60 steps to 120 m | **Keep, shorten to <= 20 m**: at 80-120 m a pixel is metres wide, so aiming changes what it finds (stability review #3) |
| Fox's cascades, range extended (N1) + our PCSS filter | the game's own map, real leaf cut-outs and characters | **Keep near and mid.** Key the filter's noise to shadow-map texels, not screen pixels (removes the slide under DLAA) |
| Ray-marched against a reconstructed heightfield / volume / SDF | T1 = the terrain's "shadow top" heightfield | **T1: keep (live).** Object SDF or voxels: reject, hardware rays are better |
| PCSS / variable penumbra | blocker distance from the map, penumbra from the sun's angle (0.53 deg x the atmosphere's cone) | **Keep** (ADR-0032). Far penumbra from S1 / T1 blocker distance |
| Ray-traced far shadows per pixel (R2a) | rays from the screen's points | **Archive once S1 runs on W1** (fails stability past 200 m on a key shift) |
| Cached world-space sun map (S1) on W1 | sun-space caster map traced from W1, refreshed in the background | **Do after W1.** Then V1 gives the GI's hits sun visibility without a shadow ray |

### 2.4 Denoising and reuse over time

| Method | Needs | Fit here | Verdict |
|---|---|---|---|
| Probe-space blending (hysteresis) with change detection | per-probe history | world-anchored: no smear of geometry, lag only on light changes | **Use** (the volume) |
| Probe interpolation (8 probes, bilinear octahedral texels) | the volume | free spatial smoothing in world space | **Use** |
| Bilateral a-trous (plane + normal weights, today's `rt_denoise_cs` / `RtgiNearFilter`) | depth, normals | spatial only, no history | **Use** (near field at High) |
| SVGF | per-pixel history + variance + motion | screen history; output still late | Reject for diffuse (Q1); possible High near field |
| A-SVGF | SVGF + temporal gradients (detects light changes) | same | same |
| ReBLUR / ReLAX (NRD) | D3D12 library (fits the side device), motion, history | best for per-pixel ray noise; screen output, so latency issues stay | Reject now; candidate for R1 reflections |
| Temporal accumulation with rebuilt reprojection | motion vectors | **we have motion** (float camera reprojection + Fox's float object velocity), so the template's "no motion vectors" does not apply here | Only for an opt-in High near field |
| Neural (DLSS RR) | D3D12 game frame | not possible (D3D11) | Reject |

**Without engine motion vectors** a design would have to rebuild camera motion from two cameras and give up on moving
objects. Here it does not matter for the volume: it is looked up per pixel in the current frame, so there is nothing to
disocclude. The near field at High still has holes (moving objects, new pixels); they take the current frame's GTAO.

### 2.5 Decision matrix

Scores are 1-5 (5 = best; for "risk", 5 = lowest risk). Weights: stability x2 (the measured and reported problem),
performance x1.5 and robustness x1.5 (today's 15-21 ms causes the lag; interiors, foliage and cuts must hold), the rest x1.
Maximum 40.

| Approach | Quality | Stability | Perf | Robustness | Risk | Constraints | Weighted |
|---|---|---|---|---|---|---|---|
| 1 SSGI | 2 | 2 | 4 | 2 | 4 | 3 | 22.0 |
| 2 HBIL / GTAO bounce / SSIL bitmask (as a near field) | 2 | 4 | 5 | 3 | 5 | 5 | 32.0 |
| 3 Screen probes, no history (today) | 4 | 2 | 2 | 3 | 5 | 4 | 24.5 |
| 3b Screen probes + screen history (Lumen-like) | 4 | 3 | 3 | 3 | 3 | 2 | 24.0 |
| 4 Radiance cascades | 3 | 3 | 3 | 2 | 1 | 2 | 19.5 |
| 5 ReSTIR GI + ReLAX | 5 | 3 | 3 | 3 | 2 | 1 | 23.0 |
| 6 DDGI world probes (hardware rays) | 3 | 5 | 4 | 4 | 3 | 5 | 33.0 |
| 7 Voxel / SDF / depth peeling | 2 | 4 | 3 | 3 | 3 | 3 | 25.0 |
| 10 Surfels (GIBS) | 4 | 4 | 3 | 3 | 2 | 3 | 26.0 |
| **8 Hybrid: 6 + near field (2 or short rays) + Fox's baked ambient beyond** | **4** | **5** | **4** | **4** | **3** | **5** | **34.0** |
| 11 DLSS RR | - | - | - | - | - | 0 | not possible |

Row 2 scores high only because it is cheap and stable. As a whole GI it is screen-blind, and its quality would be 2.

Shadows, same columns and weights:

| Approach | Quality | Stability | Perf | Robustness | Risk | Constraints | Weighted |
|---|---|---|---|---|---|---|---|
| T1 terrain heightfield (live) | 3 | 5 | 5 | 5 | 5 | 5 | 38.0 |
| S1 cached world map on W1 | 4 | 5 | 5 | 4 | 2 | 4 | 33.5 |
| Fox's cascades + N1 + PCSS (Fox's set-up switches cost stability) | 4 | 3 | 4 | 4 | 4 | 5 | 31.0 |
| Contact shadows capped at 20 m | 3 | 3 | 5 | 2 | 5 | 5 | 29.5 |
| Per-pixel far rays (R2a) | 4 | 2 | 3 | 3 | 4 | 4 | 25.0 |
| Voxel / SDF objects | 2 | 4 | 3 | 3 | 2 | 3 | 24.0 |

These confirm ADR-0056's order. Nothing changes there.

### 2.6 Recommendation and fallbacks

**Recommended: RTGI v3 = a world light volume (DDGI-style probe clipmap) traced with the hardware rays, plus a near field,
plus Fox's baked ambient beyond its range.**

- **Light volume.** 3-4 nested boxes round the camera (0.5 / 1.5 / 4.5 / 13.5 m between probes at Balanced). The boxes
  scroll in whole probe steps, so every probe stays fixed in the world. Each probe keeps irradiance (6 x 6 octahedral
  texels) with sky visibility in alpha, and a distance map (14 x 14) for the visibility test. Probes are updated under a
  fixed budget per pass, with rays rotated randomly at each update, so the blend over time is a real Monte Carlo average.
  Change detection makes lamps and the moon switch settle in ~0.2 s.
- **Hit lighting.** Surface memory v3 provides albedo and direct light learnt from the screen. Keys are fixed in world size,
  values exposure-free, quantization adaptive and unbiased, and there is no relight. Indirect light at a hit comes from the
  volume itself (infinite bounce). Never-seen surfaces get the sun through T1 and one shadow ray (V1 later), plus a lamp
  shortlist.
- **Near field.** `E = E_volume x V_near + L_near`: the G3 split without the per-probe ratio. Balanced takes V_near from
  GTAO at the current frame, with a world radius equal to the probe spacing. High uses 4 short rays per half-res pixel,
  seeded by world position, with GTAO in their holes.
- **Apply.** A new resolve variant in D3D11, in the **current frame**, at the existing injection point. It writes today's
  B / R targets, so the upsample, apply, takeover, interior lift and specular share stay as they are. No reprojection and
  no hole fill for the GI.
- **Beyond the last box.** Fox's ambient x `Rm` (today's far guess), cross-faded over the outer 20 % of the last box.

Why this and not a better-scoring option: the volume removes every class in 1.2 marked "fundamental", and the bugs marked
"fixable" are fixed in the surface memory rewrite. The rest of the stack stays: the RT side device, shadows, R1, water and
the apply chain.

**Fallbacks if it fails on this setup:**

- **F-A, D3D11 cannot read the shared volume reliably or cheaply** (format or sync problems, 1.5 #16). Look the volume up
  on the D3D12 side per half-res pixel at the ray slot and hand over today's packed output. The world-anchored stability is
  kept; the 2-3 frame reprojection and the edge strip come back.
- **F-B, interiors score worse than v2 beyond the gate** (leaks or softness, 5.1). Keep the volume for the far field, off
  screen, screen edges and characters. Bring G2's screen probes back only for the near field on static surfaces, with their
  rays ending in the volume beyond 2 m and the surface memory fixes (no relight noise). If Q1 = yes, add Lumen-style screen
  history to those probes.
- **F-C, too slow.** The Low preset (2 boxes, 64 rays, GTAO near field), ~1.2 ms (ESTIMATE).
- **No DXR at all.** Today's GI SCREEN-SPACE and Fox's ambient, unchanged.

## 3. Edge cases and what remains

| Case | How v3 handles it | What remains |
|---|---|---|
| Off-screen and behind-object light (screen blindness) | Probes trace the ray world in every direction, and pixels read world probes. Nothing depends on what the screen showed except the surface memory's albedo. | Until W1, walls Fox culled this frame are missing for that frame. The blend turns that into a slow, small drift instead of flicker. Never-seen surfaces use a local albedo guess (the coarse layer) |
| Thin geometry, foliage, alpha-tested | Leaf and fence cards keep blocking a share of rays, decided by world position. Rays rotate per update, so over time the share acts like a semi-transparent medium. Wires and poles are below the probe scale, which is right for GI. Near field: GTAO or short rays. | No texture cut-outs in D3D12 (parked). A fence is a uniform screen of 60 % |
| Transparent and forward surfaces (water, glass, particles, hair) | Excluded from probe rays (instance mask). The water surface reads the volume later for its rough reflections | They do not bounce light (glass, water caustics) |
| Sky, far plane, horizon | Rays that miss march the terrain grid (t8, 8 km), then take the sky's radiance in their own direction (the same SH owner as today). Sky pixels (depth 0) are untouched. Past the last box: Fox's ambient x `Rm`, cross-faded | The far land keeps Fox's baked bounce (no new bounce past ~160 m at Balanced, ~215 m at High) |
| HUD, UI, letterbox | The apply runs at the ambient draw, before any UI; only depth decides | none |
| Day / night, the moon switch at 18:14:13, very bright sun, HDR | Values stored exposure-free (EV-free units, 4.2) in FP16. Change detection catches the moon switch (~0.2 s). Per-ray radiance clamp against fireflies from bright hits | The moon switch is a 0.2 s fade instead of Fox's single-frame cut |
| Weather (rain, overcast, sandstorm), cloud shadows | The sky SH follows the weather as today (S3 / S6). Cloud shadows reach hits through V1 | Fast cloud shadows show in the bounce ~0.3 s late |
| Dust, fog, volumetrics | Fox's fog stays the fog owner (fog decision 2026-10-19). The volume does not attenuate between surfaces | Fog is not lit by the GI yet (roadmap: sunbeams / fog read the volume) |
| Interiors vs exteriors, leaking through walls and floors | The distance-map visibility test, probe relocation out of walls, "inside" probes switched off, the near field at contact. Surface memory cells have a fixed 0.5 m size, so inside and outside never share a cell. The interior lift (Q3) is driven by the volume's sky visibility | Single planks and tent cloth thinner than ~5 cm can leak at wall-floor joints by up to ~a probe spacing. Measured by the leak gate (5.1) |
| Camera cuts, cutscenes | World-space: a cut changes nothing in the volume. A jump > 20 m or > 60 deg counts as a cut: the update budget doubles for 10 passes, new boxes are seeded from the coarser box, change detection is on | A new area after a cut takes ~0.3 s to settle from the coarse seed. Cutscene-only lights bounce once seen |
| Fast camera motion, vehicles, horse | Boxes scroll in whole steps. New planes are seeded from the next box and updated first | At jeep speed (20 m/s) the 0.5 m box scrolls 40 planes a second. Budget: the scrolled planes come first, so the finest detail may lag by a few passes at speed |
| Aiming, zoom, binoculars, scope (FOV) | Nothing depends on the FOV: box sizes and the near radius are in metres | none for the GI (Fox's shadow set-up switch, if real, is ADR-0056's) |
| Close-up and first-person-like views (photo mode, the helicopter menu) | The near field covers sub-probe detail; the volume is valid at any distance | At Balanced, a 0.5 m spacing is soft on a face filling the screen (GTAO adds the contact) |
| Reflections, mirrors, scopes | GI is diffuse. R1 keeps its rays; its hits may read the volume later (roadmap) | none new |
| Characters, equipment, skinned meshes, D-Dog, the horse | They read the volume like any pixel, so they get directional bounce from walls and ground (today: Fox's ambient x ratio). They are left out of probe rays (instance mask) so they never darken themselves; near field only | No large-scale indirect shadow from characters (a soldier does not darken a room's bounce) |
| The helicopter, vehicles and other moving enclosures | Excluded from probe rays. Inside a moving vehicle (camera speed > 8 m/s and low sky visibility in the near field), the GI blends to Fox's ambient x `Rm` | Vehicle interiors keep the game's lighting. A probe set that moves with the vehicle is on the roadmap |
| Fox's AO, ambient, tone map, DLAA | Within range, v3 replaces Fox's ambient (takeover, as today). The combine's AO stays neutral there (the near field is ours; the "no AO stacked on the rays" rule), and the sun is never darkened by AO. Specular ambient x the volume's sky visibility (towards ADR-0057 E2). Tone map and DLAA untouched; the GI is smooth in world space, so jitter does not change it | Fox's artist fill lights may double count (1.5 #8: verify, then decide) |
| Resolution scaling, ultrawide, aspect ratios, upscalers | The volume does not depend on resolution. The apply runs at half res plus the existing depth-aware upsample. Nothing uses the aspect ratio or the FOV | none |
| Energy, albedo, specular vs diffuse, colour bleeding | Hits: albedo x (direct + E_volume), albedo clamped to 0.9 (a convergent bounce series). Albedo from Fox's own view. `bleed` blends the hit colour toward its luminance (chroma only, energy kept). Diffuse only; specular stays Fox's and R1's | Never-seen surfaces use the coarse-layer albedo guess |
| Performance degradation, presets | A fixed probe budget per pass. If the D3D12 timestamps exceed the budget for 30 passes, probes per pass drop by 25 % (slower convergence instead of dropped frames). Presets in 4.4 | Convergence slows under load (light changes take longer) |
| Precision, NaN / Inf, FP16 vs FP32 | Positions FP32 relative to E (the eye snapped to 8 m), as today. Box origins are integer probe indices (no drift). Atlases FP16 with exposure-free scaling (values of order 0.01-1000). Every write passes `isfinite` and a clamp; bad texels keep their old value; octahedral encoding guarded at 0 | FP16 stores ~0.1 % steps: fine for light, not used for positions |

## 4. Architecture (the code follows in the next message)

### 4.1 Passes and data flow

```
CPU, immediate context, at the hand-over of slot k (mgsvcs_rtgi3.h)
  schedule  per box: snap the origin to whole probe steps round the slot's camera (toroidal scroll); the update list:
            scrolled-in probes first, then box 0 by age, then the outer boxes, inactive probes 1 pass in 16; budget B probes.
            Write the volume header (origins, scroll offsets, pass number, exposure) for this pass.

D3D12 queue, ray pass k (after today's BVH build; rt_vis_cs sun / lamp shadows, R1 and water rays unchanged)
  V1 Seed         scrolled-in probes: irradiance from the next coarser box at their position; distance "unknown"
  V2 SurfWrite    a rotating quarter of the half-res pixels: albedo + direct (exposure-free) into surface memory cells
                  (fixed point, per-pass scale, stochastic rounding); first touch appends the cell to a list
  V3 SurfResolve  only the touched cells: running mean (a = max(1/n, 1/32)); the coarse 4 m layer from the fine cells
  V4 ProbeTrace   listed probes x R rays (spherical Fibonacci, a random rotation per update), characters / water masked out.
                  hit: surface memory (albedo, direct) + E_volume(hit, n_hit) from the last pass's atlas; direct unknown ->
                  sun via T1 + 1 shadow ray, + the lamp shortlist. back face: flagged. miss: terrain march (t8) -> sky.
                  Out: radiance (exposure-free) + distance per ray
  V5 BlendE       per probe, 6 x 6 irradiance texels: cosine-weighted mean, alpha = sky visibility; blend with change detection
  V6 BlendD       per probe, 14 x 14 distance texels: mean and mean^2, clamped to 1.5 x the spacing; blend
  V7 Borders      the 1-texel borders of both atlases (bilinear at tile edges)
  V8 Relocate     every 8th update of a probe: offset out of geometry (<= 0.45 x spacing); class active / inactive / inside
  V9 NearField    (High) half res: 4 rays to r_near, seeds from world position -> V_near, L_near; 2 a-trous; packed output
  Signal

D3D11, right after the existing GPU-side wait for pass k
  A0 Copy         shared atlases + probe data + header -> private copies in one batch, so every reader sees one pass
D3D11, at Fox's ambient upsample, every frame (current camera)
  A1 GTAO         (existing) near-field visibility, radius = r_near (Balanced; hole fill at High)
  A2 Resolve v3   half res: this frame's world position and normal -> finest box(es) -> E_volume, sky visibility;
                  E = E_volume x V_near + L_near; x this frame's exposure; past the boxes: Fox's ambient x Rm;
                  writes B / R as rt_resolve_cs does (takeover R = E / Fox's ambient); no hole fill
  (existing)      depth-aware upsample -> AMB_NF_MUL apply (takeover, interior lift, specular share) -> AMB_CAP for the bounce
  A3 Debug        views drawn after lighting (4.5)
```

Why the header lives in GPU memory, copied with the atlases: a box origin uploaded as CPU constants could reach a deferred
context's frame one pass apart from the atlas it reads. The whole box would then shift by one probe step for a frame, a pop
of the same kind as the 2026-10-12 "E passed per slot" black flashes. Reading the origins from the copied header makes
every frame consistent with its atlas.

### 4.2 Resources

Balanced sizes: 4 boxes of 24 x 12 x 24 probes = 6,912 each, 27,648 in all. High: 32 x 16 x 32 = 16,384 each.

| Resource | Owner / API | Format | Size (Balanced) | Written by | Read by |
|---|---|---|---|---|---|
| Irradiance atlas | D3D11-created, shared (NT handle), D3D12 UAV | RGBA16F: rgb = irradiance / pi (exposure-free), a = sky visibility | 2304 x 768 (8 x 8 tiles incl. border; 288 x 24 tiles per box, 4 boxes) = 14.2 MB | V1, V5, V7 | V4 (bounce at hits), A0 |
| Distance atlas | same | RG16F: mean, mean^2 of distance / max distance | 4608 x 1536 (16 x 16 tiles) = 28.3 MB | V1, V6, V7 | A0, V4 |
| Probe data | same | RGBA16F: relocation offset xyz, class w | 288 x 96 = 0.2 MB | V8 | V4, A0 |
| Volume header | same | RGBA32F, 16 x 1: per box origin (int, as float), scroll, spacing; pass number, exposure | 256 B | CPU upload -> D3D12 copy | A0 |
| Private copies (D3D11) | D3D11 | same formats | 42.7 MB | A0 | A2, debug |
| Ray results | D3D12 | uint2: radiance rgb f16 x 3 + distance f16 (negative = back face) | B x R x 8 B = 6,144 x 128 x 8 = 6.3 MB | V4 | V5, V6, V8 |
| Update list | D3D12 upload | uint probe ids | <= 16 k x 4 B | CPU | V1, V4-V8 |
| Surface memory v3, fine | D3D12 | 6 uint per cell: key, albedo rgb8 + count, direct rg f16, direct b f16 + flags, last pass, accumulators | 1 M cells x 24 B = 24 MB | V2, V3 | V4, V9 |
| Surface memory, coarse (4 m) | D3D12 | same | 64 k x 24 B = 1.5 MB | V3 | V4 (albedo guess) |
| Touched list | D3D12 | uint | 256 k x 4 B = 1 MB | V2 | V3 |
| Lamp shortlist | D3D12 | uint4 lamp ids per 4 x 4 x 4 probe block | 432 blocks x 16 B per box | a small pass before V4 | V4 |
| Near field (High) | D3D12 | RGBA16F ping-pong at half res: V_near, L_near rgb | 2 x 7.4 MB | V9 | packed output -> A2 |

Exposure-free units: value / exposure x 1e-4, where exposure is `cPSScene[23].z`, about 7.9e-5 at a clear day. Stored
values then sit at roughly 0.01-1000, inside FP16 with ~0.1 % steps. Daylight values come out near the light buffer's own.
The apply multiplies back by this frame's exposure, so eye adaptation can never feed back into stored light.

Memory: ~120 MB at Balanced (atlases twice, surface memory, ray results), ~260 MB at High (use Balanced on 6 GB cards), against today's 48 MB light memory
plus probe buffers.

### 4.3 Cost per pass (Balanced, RTX 4060 Laptop, 2560 x 1440)

(The laptop is the measuring instrument, not the target hardware: Q2, 5.1.)

**Measured since (section 7): 12-21 ms offline as built, 4-7x these estimates and above RTGI v2's 7-9 ms.** The estimates
below are kept as written; the near field and the hit shading cost far more than assumed.

The estimates come from today's measured ray rates. 8 opaque sky rays at 960 x 540 took 1.3-2 ms (~2-3 G rays/s). RTGI v2
offline was 7-9 ms for ~7.6 M rays with hit shading (~1 G rays/s). Every number must be replaced by GPU timestamps in
`bench_report.md` before any budget is called met.

| Pass | Work | ESTIMATE |
|---|---|---|
| V1 seed | <= 2 planes per box per pass when walking | < 0.05 ms |
| V2 + V3 surface memory | 230 k pixel writes, <= 100 k touched cells | 0.2-0.4 ms |
| V4 probe trace | 6,144 probes x 128 rays = 0.79 M rays + <= 0.4 M shadow rays, with hit shading | 1.0-1.4 ms |
| V5 + V6 + V7 blend | 6,144 x (36 + 196 texels) x 128 rays | 0.3-0.5 ms |
| V8 relocate / classify | 1/8 of updated probes | < 0.05 ms |
| A0 copy | 42.7 MB | 0.2-0.35 ms |
| A2 resolve v3 | 0.92 M half-res pixels x 8-16 probes | 0.3-0.5 ms |
| A1 GTAO | existing (it replaces Fox's SSAO) | already paid |
| **New total, Balanced** | | **~2.1-3.2 ms** |
| High | 16 k probes per box, 10 k probes per pass x 192 rays, near field (3.7 M short rays + 2 filters) | ~5-6 ms |
| Removed | RTGI v2's 11 passes and the relight (6.9-8.8 ms offline; most of the 15-21 ms ray pass in game) | |

The BVH stays until W1: 1.5-1.8 ms, shared with the shadows, R1 and water. With W1's per-mesh BLAS and instancing it
should fall to ~0.5 ms (ESTIMATE).

### 4.4 Parameters and defaults

| Key (`[lighting]`) | Default | What it does |
|---|---|---|
| `rtgi3` | 0 | v3 on (NOW TESTING once built; safe defaults = 0, v2 stays the default until the A/B) |
| `rtgi3_preset` | 1 | 0 Low, 1 Balanced, 2 High (sets the keys below unless they are given) |
| `rtgi3_boxes` | 4 | number of nested boxes (Low 2) |
| `rtgi3_spacing` | 0.5 | probe spacing of box 0 (m); each next box x `rtgi3_spacing_mult` (3) |
| `rtgi3_probes` | 24 12 24 | probes per box x y z (High 32 16 32) |
| `rtgi3_rays` | 128 | rays per probe update (Low 64, High 192) |
| `rtgi3_budget` | 6144 | probes updated per pass (High 10240); auto-lowered under the timestamp budget |
| `rtgi3_hysteresis` | 0.97 | how much of the old irradiance a probe keeps per update (higher = steadier, slower) |
| `rtgi3_dist_hysteresis` | 0.95 | same for the distance map |
| `rtgi3_change` | 0.25 | relative change that counts as "the light changed" -> that texel blends at `rtgi3_change_h` |
| `rtgi3_change_h` | 0.5 | hysteresis for a changed texel (lamp on / off settles in ~3 updates) |
| `rtgi3_normal_bias` | 0.10 | lookup point pushed along the normal, x spacing (against self-occlusion) |
| `rtgi3_view_bias` | 0.30 | lookup point pulled toward the camera, x spacing (against leaks at grazing views) |
| `rtgi3_near` | 1 | near field: 0 off, 1 GTAO, 2 short rays (+ GTAO holes) |
| `rtgi3_near_radius` | 0.5 | near-field radius (m); keep <= box 0's spacing |
| `rtgi3_near_rays` | 4 | rays per half-res pixel (mode 2) |
| `rtgi3_near_strength` | 1.0 | 0 = volume only, 1 = full contact occlusion |
| `rtgi3_bounce` | 1.0 | bounce strength (1 = physical) |
| `rtgi3_bleed` | 1.0 | colour of the bounce: 1 = the surfaces' colour, 0 = grey (energy kept) |
| `rtgi3_albedo_max` | 0.9 | albedo clamp at hits (keeps the bounce series convergent) |
| `rtgi3_ray_clamp` | 8.0 | per-ray radiance clamp, x the frame's largest direct light (fireflies) |
| `rtgi3_far_blend` | 0.2 | the share of the last box over which the GI fades to Fox's ambient x `Rm` |
| `rtgi3_vehicle_speed` | 8.0 | camera speed (m/s) above which an enclosed view hands back to Fox's ambient |
| `rtgi3_debug` | 0 | debug view (4.5) |

### 4.5 Debug views and log lines

Debug views are drawn after lighting and grading, the FINDINGS lesson of 2026-10-04: a view written into the light buffer
is multiplied by albedo and misread.

1. Our diffuse ambient (final).
2. Volume irradiance alone (E_volume).
3. Near field V_near (white = open).
4. Near-field bounce L_near (High).
5. Sky visibility from the volume.
6. Box index and cross-fade bands (colours).
7. Weight sum and visibility (a leak detector: dark = every probe rejected).
8. Probes as dots, coloured by state: active, inactive, inside, relocated, fresh, fast blend.
9. Surface memory at the pixels: seen, coarse guess, global guess.
10. Change from the last frame |dE| / E: the flicker meter's view, per pixel.
11. NaN / Inf mask.
12. RTGI v2 (the A/B, when both are built).

Log every 5 s: probes updated per pass, rays, active / inactive / inside / relocated, fresh, fast-blend texels, surface cells
(fine / coarse / touched), box scrolls, per-pass GPU ms from timestamps, and the auto-budget state.

### 4.6 Migration from today's code

- **Stays:** the D3D12 side device and sharing; stream-out and the table (then W1); `rt_vis_cs` (sun and lamp shadows, R1,
  water); T1 / V1; the resolve's `SkyLight` and its S3 / S6 rules (one sky owner); the lamp memory; `rt_rad_cs` albedo /
  direct; `AMB_CAP`; the upsample and apply chain; every offline tool.
- **Replaced, archived** (developer tools only; `[lighting] rtgi2 = 1` still runs it): G2 screen probes (`RtgiProbePlace`,
  `RtgiProbeCover`, `RtgiProbeTrace`, `RtgiProbeFilter`, `RtgiInterp`), the G1 relight and its stored indirect light, and the
  GI half of the packed ray output with its reprojection. The hole fill (`FILL_SURFACE` / pyramid) stays for what still
  uses it.
- **Rewritten:** light memory v2 -> surface memory v3. Fixed 0.5 m cells plus a coarse 4 m layer, no camera-distance
  levels, exposure-free values, per-pass scale with stochastic rounding, one running mean, no relight, a local albedo guess
  instead of the frame median.
- **Rewritten:** G3 contact rays -> near-field rays (High). Radius in metres (no FOV), seeds from world position, and
  `E = E_volume x V_near + L_near`.
- **New:** the volume passes V1-V8, resolve v3, the shared atlases with private copies, debug views, log lines, INI keys
  and NOW TESTING menu entries; `lm_safe_defaults()` sets `rtgi3 = 0`.
- **Why:** each replaced piece is the source of a "fundamental" row in 1.2. Each rewritten piece fixes a "bug" or "fixable"
  row.

### 4.7 Files the code message will add

| File | What |
|---|---|
| `src/shaders/common/rtgi3_volume.hlsli` | box addressing, octahedral maps, the probe lookup with weights. Compiles for D3D11 (fxc cs_5_0) and D3D12 (dxc cs_6_5) |
| `src/shaders/custom/rtgi3_surface.hlsli` | surface memory v3 (keys, write, resolve, read) |
| `src/shaders/custom/rtgi3_volume_cs.hlsl` | D3D12 passes V1-V9, one entry point each (`rtgi3_<Pass>.cso`) |
| `src/shaders/custom/rtgi3_resolve_cs.hlsl` | D3D11 resolve v3 (A2), same B / R outputs as `rt_resolve_cs` |
| `src/plugin/mgsvcs_rtgi3.h` | resources and sharing, the scheduler and scroll, dispatches, copies, INI, menu, log lines, budget |
| `tests/rt/rtgi3_volume.cpp` + `tests/rt/run_rtgi3.bat` | offline harness on the snapshots (K frames, camera paths, cuts) |
| `tools/rtgi3_score.py` | accuracy against the truth + the 3 % / 10 % stability gates + the leak and lag tests |

Hooks in `mgsvcs_rt.h` and `mgsvcs_core.cpp` will be marked "RTGI v3 hook", as v2's were.

## 5. Validation plan

### 5.1 Offline gates (before anything goes in game)

On the scored snapshots (shed, canyon, desert, fire + lamp, dusk, cloudy 17:58), with the game's shaders, against the
path-traced truth:

| Gate | Measure | Pass |
|---|---|---|
| Accuracy | level, placed, crease placed (`tools/rtgi_score.py`) | level 0.95-1.05; placed >= v2 - 3 points (shed >= 93 %, outdoors >= 96 %); creases >= v2 - 5 |
| Still | `tools/rtgi_flicker_meter.py` still view | <= 0.3 % of pixels > 3 % (v2: 0.4-1.9 %) |
| Jitter | quarter-pixel slide | <= 0.5 % > 3 % (v2: 4.3-6.1 %) |
| Keys / churn | 1-2 cm key shift; 2 % of triangles removed | <= 0.5 % > 3 %; <= 0.3 % > 10 % |
| Camera path | new harness mode: 60 frames walking 3 m and turning 30 deg (boxes scroll) | after frame 10, <= 0.5 % > 10 % per frame; no frame-to-frame jump at a scroll |
| Cut | camera jump of 50 m | 90 % of pixels within 10 % of the settled value by pass 10 |
| Leak | the shed with its door closed vs open (truth for both); a sunlit wall's back | interior level <= 1.2 x the truth's |
| Lag | lamp on / off, moon switch (emulated light change) | 90 % settled by pass 10 (~0.3 s) |
| Cost | GPU timestamps per pass, 1,000 passes, measured on the laptop; ray and probe counts per frame (these do not depend on the GPU) | **Per preset, not one fixed number** (human 2026-10-22: the laptop is not the reference). Balanced fits the testing rules' target (RTX 3060-class, 1440p, whole mod 5-6 ms), at DLSS's internal resolution once ADR-0059 lands. High and above scale up with no fixed cap. No single pass > 2x its mean (spikes). Cost scales a method; it does not rule out a better-looking one |

### 5.2 In-game test scenes (the human card, one layer at a time)

1. Photo mode, still camera, open field at noon: the flicker meter, v2 vs v3 vs End. Target: v3 <= End + 0.2 %.
2. A wooden hut or shed interior with a door (Afghanistan): colour bleeding, leaks through planks, entering and leaving.
3. A Soviet base with stone buildings (Da Wialo Kallai, Afghanistan): rooms with windows, walking in and out (scrolling,
   interior / exterior transition).
4. A large hangar (Nova Braga Airport, Africa): a big interior with large openings.
5. Mother Base: platform corridors, under the decks, metal walls, the sea.
6. Dense jungle in Africa (Bwala ya Masa swamp, Kiziba Camp surroundings): foliage, wind, leaf share.
7. Lufwa Valley river canyon: cliffs, sky occlusion, water (the canyon snapshot's area).
8. Desert / open ground at dusk and night: the moon switch at 18:14:13, a campfire and a lamp.
9. Africa rain and overcast; an Afghanistan sandstorm: weather transitions.
10. Driving the jeep / galloping on D-Horse at full speed: scrolling under speed. Then the helicopter ride and the ACC
    (vehicle interiors, the hand-back).
11. Aiming down the sights, binoculars, a sniper scope: the GI must not change.
12. A cutscene with hard cuts (Mother Base): cuts.
13. Snake next to a sunlit coloured wall, D-Dog, soldiers walking past lamps: bounce on characters.
14. A fast 180 deg turn indoors: the edge strip must be gone.
15. A checkpoint reload and a map change: the volume resets cleanly.

### 5.3 Before / after and regressions

- Home snapshots at each scene with v2 and v3 (the same spot and time), scored offline against the truth (the shed,
  canyon, desert and night sets gain new members from these).
- The flicker meter in photo mode, logged per second (`diag_flicker`), and `tools/rtgi_flicker_meter.py` offline, both at
  3 % and 10 %.
- `bench_report.md`: per-pass timestamps for Balanced and High at the same spots.
- Regression rule: any later change to the RT stage re-runs 5.1 on all six snapshots. A gate failure blocks the deploy,
  the ADR-0056 step 0 rule with the new thresholds.

### 5.4 Remaining limits, by severity

1. **High:** moving enclosures (the helicopter cabin, vehicle interiors) hand back to the game's lighting.
2. **High until W1:** walls Fox culled this frame are missing for that pass. Indoors this is a slow drift toward too bright
   (smoothed, not flicker).
3. **Medium:** light changes take 0.1-0.5 s. Explosions bounce late; muzzle flashes never bounce.
4. **Medium:** walls thinner than ~5 cm (single planks, tents, metal sheets) can leak slightly along wall-floor joints.
5. **Medium:** at Balanced, colour bleeding below the probe spacing (a red wall onto the floor right beside it) is missing.
   High's near-field rays carry it.
6. **Medium:** leaves and fences are a share, not their real cut-outs.
7. **Low:** past ~160 m (Balanced) / ~215 m (High) the land keeps Fox's baked ambient, recoloured.
8. **Low:** characters do not occlude the volume (no room-scale shadow from a person).
9. **Low:** never-seen surfaces use a guessed albedo (local first, then global).
10. **Low:** 120-260 MB of GPU memory.

### 5.5 Roadmap after the rewrite

1. **W1** (ADR-0056) under the volume, with per-mesh BLAS and instancing: removes the per-frame BLAS cost and spikes, and
   the culled-wall leaks.
2. **S1 on W1, then V1 at hits:** no shadow ray per hit; the sun answer is the same as the sun pass's.
3. **Per-triangle albedo:** a short "snap" ray per pixel finds its W1 triangle, so hits get the exact albedo of anything
   once seen, plus exact ray origins (fixes 1.3 #6).
4. **Fog and sunbeams lit by the volume;** water and R1's rough reflections read it; ADR-0057 E2 specular occlusion from its
   sky visibility.
5. **Vehicle-local probe sets** (helicopter cabin).
6. **Leaf textures in D3D12** (real cut-outs) for both shadows and GI.
7. **ReSTIR / ReLAX for specular (R1)**, if screen history becomes acceptable there.

## 6. Build order (one layer at a time, each behind NOW TESTING, safe defaults off)

| Step | What | Gate |
|---|---|---|
| V3-0 | Harness extension: camera paths, cuts, leak and lag tests; v2 baselines at 3 % / 10 % (started today, 1.1) | baselines recorded |
| V3-1 | Surface memory v3 + the volume (Balanced, GTAO near field), offline in `tests/rt/rtgi3_volume.cpp` | 5.1 all gates |
| V3-2 | In game: `rtgi3 = 1` replaces v2's GI half; resolve v3; debug views; human card (scenes 1, 2, 3, 11, 14 first) | meter <= End + 0.2 %; human A/B |
| V3-3 | Near-field rays (High) | creases >= v2; stability gates |
| V3-4 | Onto W1 when it lands; then the cost pass with timestamps | leak gate tightened to 1.1 x |
| V3-5 | Archive v2 (developer tools only) once the human picks v3 | human verdict |

## 7. V3-1 offline results (2026-10-22)

Human: "build v3 offline with short rays as the default near field and their reach tied to the box spacing, then show me
shed, canyon and night snapshots side by side (truth / v2 / v3) plus a camera-move test."

**In short:** v3 does what the light volume was for: the light holds still, and moving the camera changes it 3-8x less
than v2. But as built it is less accurate than v2, has less fine shading detail indoors and in the fire scene, and costs
more. It does not pass its own gates and is not ready for the game. (The first scores of this section said "much less
detail" everywhere; outdoors that was a scoring bug, corrected below.)

### What was built (offline only; nothing in the game changed)

| File | What |
|---|---|
| `src/shaders/common/rtgi3_volume.hlsli` | box addressing, octahedral texels (borders folded at the lookup), the probe lookup (trilinear, wrap, Chebyshev, crush, fade-in of new probes). Builds with fxc cs_5_0 /WX for the game's D3D11 side (`tests/rt/rtgi3_fxc_check_cs.hlsl`) and with dxc cs_6_5 |
| `src/shaders/custom/rtgi3_surface.hlsli` | surface memory v3: fixed 0.5 m cells, exposure-free, per-pass fixed-point scale with stochastic rounding, coarse 4 m layer, touched list |
| `src/shaders/custom/rtgi3_cs.hlsl` | the passes: Clear, SurfWrite, SurfResolve, ProbeTrace, ProbeBlend, Near, NearFilter, Resolve, FrontTest |
| `tests/rt/rtgi3_offline.cpp` + `tests/rt/build_rtgi3.bat` | the harness: runs v3 or the game's own v2 passes, standing still or along a camera walk made in memory (`MGSVCS_G3_WALK`) that measures its own frame-to-frame change |
| `tools/rtgi3_compare.py` | runs both on the scored snapshots, scores them against the path-traced truth, runs the stability tests and the walk, writes images and GIFs, and removes its 14.7 MB outputs afterwards |

Final settings:

- 5 boxes of 24 x 12 x 24 probes, spaced 0.25 / 0.75 / 2.25 / 6.75 / 20.25 m (the last box reaches +-243 m).
- 128 rays per update. The finest box updates every 2nd pass, the others every 4 / 6 / 8 / 12.
- Hysteresis 0.97.
- Near field: 4 rays per half-res pixel, reaching 1 x the box spacing (and the next box's spacing across the border band).
  Ray patterns are per pixel.

### What the build changed in the design (each one measured)

| Change | Why (measurement) |
|---|---|
| The game's front faces are DXR's back faces (inverted winding) | Front-face test: 94-100 % of camera rays to visible pixels hit DXR's back on five snapshots. With the wrong winding, the night snapshot classed 40 % of its probes as "inside a wall" and 31 % of its pixels had no probe (level 0.45). Inverted is now the default; the test overrides it only when 1000+ rays say otherwise (on the night snapshot it found none) |
| Finest box 0.25 m (was 0.5 m), 5 boxes | Shed 63 -> 83 % placed; outdoors unchanged; 5 boxes keep the far land covered |
| Near-field ratio floor 1e-3 (was RTGI v2's 0.05) | A probe that sees open sky in only 1 % of its rays still carries that light; the 0.05 floor cut it 5x |
| Surfaces no pixel has shown: the sun through a shadow ray at each hit point; lamps kept per cell | The exact rule (no change in the scores) |
| Light-change detector: must exceed 4x the update's own noise and 0.4 relative, twice in a row, after 8 updates | The plain relative test fired on noise every 8-14 frames in a world that did not change (worst walk frame: 17.6 % of pixels > 3 %) |
| New probes fade in over their first 4 updates | Their first estimates are their noisiest |
| Per-pixel near-field patterns (kept), not world-cell ones (`MGSVCS_G3_WSEED`) | World cells: the walk is better (canyon 12.1 -> 3.4 % > 3 %), jitter is worse (shed 1.1 -> 5.2 %). Jitter happens every frame, so per-pixel won; either way the real problem is the near field's own noise |
| Tried, kept off: visibility rays from each pixel to its 8 probes | No gain on the shed (its excess is not light through walls), +1.5 ms |
| Tried, kept off: the volume's light cached per surface cell | Shed 83 -> 73 % placed, and slower |
| Tried, no gain: 8 or 16 near rays; near reach 2x the spacing | Canyon detail 0.32 -> 0.33; shed and night within 4 points |
| Camera walk generated in memory | The first version wrote 55 MB of inputs per frame and filled the game drive to 0 bytes free; 8.3 GB of this session's own outputs were removed |

### Accuracy against the path-traced truth (64 frames standing still)

| Snapshot | v2 level / placed / detail / creases | v3 level / placed / detail / creases | colour r/g (truth / v2 / v3) |
|---|---|---|---|
| shed (interior, night) | 1.00 / 96 % / 0.95 / 80 % | 1.10 / 87 % / 0.77 / 70 % | 1.30 / 1.38 / 1.04 |
| river canyon (day) | 1.02 / 98 % / 0.95 / 98 % | 1.12 / 91 % / 0.95 (first scored 0.31) / 92 % | 0.74 / 0.79 / 0.73 |
| fire + lamp (night) | 0.98 / 81 % / 0.69 / 80 % | 0.97 / 70 % / 0.51 / 74 % | 2.09 / 2.29 / 2.08 |
| desert (day) | 1.00 / 99 % / 0.98 / 99 % | 1.00 / 99 % / 0.98 (first scored 0.20) / 99 % | 0.79 / 0.82 / 0.78 |
| dusk, cloudy | 0.93 / 74 % / 0.83 / 77 % | 0.94 / 59 % / 0.75 (first scored 0.30) / 63 % | 0.99 / 0.98 / 0.99 |
| cloudy 17:58 | 0.96 / 93 % / 0.66 / 93 % | 0.97 / 89 % / 0.68 (first scored 0.44) / 88 % | 1.00 / 1.01 / 0.99 |

An earlier message to the human said v3 beat v2 on dusk and cloudy. That compared against older v2 scores; the fresh runs
above are the real comparison.

**Correction (found during round 2, VERIFIED):** the first v3 detail scores were wrong outdoors. `tools/rtgi3_compare.py`
filled the pixels v3 does not light with Fox's ambient, and that included the sky pixels. The detail score correlates the
5-31 px band over the frame, so Fox's sky values next to v3's ground pulled it down wherever sky shows. Sky pixels are now 0,
as in the truth and v2. The corrected values above come from the round-1 re-run in section 8 (same code, same settings).
Level, placed and creases moved by at most 2 points (run-to-run). The "tried, no gain" canyon numbers (0.32 -> 0.33) above
were scored with the bug.

### Stability (% of traced pixels whose ambient changes by > 3 / 10 %)

| Snapshot | still: v2 | still: v3 | jitter (1/4 px): v2 | jitter: v3 |
|---|---|---|---|---|
| shed | 0.35 / 0.21 | 0.86 / 0.00 | 9.55 / 1.04 | 1.06 / 0.17 |
| river canyon | 1.79 / 0.12 | 0.00 / 0.00 | 4.31 / 0.67 | 2.09 / 0.48 |
| fire + lamp | 1.86 / 0.79 | 0.05 / 0.00 | 24.73 / 4.62 | 11.16 / 2.30 |
| desert | 0.33 / 0.02 | 0.00 / 0.00 | 2.41 / 0.35 | 1.43 / 0.27 |
| dusk, cloudy | 7.03 / 2.29 | 0.90 / 0.37 | 21.19 / 6.99 | 10.14 / 1.60 |
| cloudy 17:58 | 1.75 / 0.24 | 0.00 / 0.00 | 11.66 / 3.68 | 8.21 / 1.49 |

The jitter test compares two separate 64-frame runs, so it carries run-to-run differences from the order in which atomic
writes land in the memories: v2's shed figure was 5.9 % in one run and 9.6 % in another.

The "keys" test (the world grid shifted 1-2 cm against the scene) is in the log. It is worse for v3 on the shed and the fire
scene, but the game cannot produce that condition for v3: its grid never moves against the world.

### Camera walk (after 64 still frames; % of pixels whose ambient changes at the same world point between frames)

| Snapshot, walk | v2: > 3 / 10 / 25 % | v3 (final): > 3 / 10 / 25 % | v3 with world-cell near patterns |
|---|---|---|---|
| shed, 0.51 m + 10 deg | 54.7 / 8.3 / 0.89 | 6.7 / 1.6 / 0.32 | 5.7 / 1.3 / 0.29 |
| river canyon, 1.5 m + 10 deg | 31.2 / 4.3 / 0.61 | 12.1 / 2.4 / 0.53 | 3.4 / 0.50 / 0.06 |
| fire + lamp, 1.5 m + 10 deg | 50.7 / 15.0 / 2.7 | 18.2 / 3.0 / 0.48 | 6.2 / 0.75 / 0.06 |

The walk splats the snapshot's own points into each new view, so it leaves out two things that would count against v2 in
game: newly uncovered surfaces, and v2's real 2-3 frame lag.

### Cost (offline, RTX 4060 Laptop, GPU timestamps, ms per frame)

| Snapshot | surface | probe trace | blend | near field | resolve | total |
|---|---|---|---|---|---|---|
| shed | 1.16 | 3.06 | 1.65 | 4.73 | 1.44 | 12.0 |
| river canyon | 0.82 | 2.94 | 1.61 | 7.10 | 2.98 | 15.5 |
| fire + lamp | 0.78 | 6.40 | 1.46 | 9.72 | 2.28 | 20.6 |
| desert | 0.80 | 2.22 | 1.42 | 5.37 | 1.93 | 11.7 |
| dusk, cloudy | 0.95 | 3.29 | 1.58 | 7.94 | 2.49 | 16.2 |
| cloudy 17:58 | 1.13 | 2.98 | 1.56 | 8.30 | 3.06 | 17.0 |

RTGI v2's passes offline: 6.9-8.8 ms. Timings vary about 15 % between runs on this laptop.

### Against the gates of 5.1

| Gate | Result |
|---|---|
| Accuracy (placed >= v2 - 3 points, level 0.95-1.05) | **Fails:** -4 to -15 points everywhere except the desert (tie); level +10-12 % in the shed and the canyon |
| Still (<= 0.3 % > 3 %) | Passes on four snapshots; shed 0.86 %, dusk 0.90 % |
| Jitter (<= 0.5 % > 3 %) | **Fails:** 1.1-11 %, though 1.4-9x better than v2 |
| Camera walk (<= 0.5 % > 10 %) | **Fails:** 1.6-3.0 %, though 3-5x better than v2 at 10 % and 2.6-8x better at 3 % |
| Cost (Balanced <= 4 ms; gate since made per preset, 5.1) | **Fails** the old gate: 12-21 ms |

### What it means

- **The world volume works for stability.** Still-camera changes above 10 % are gone (0-0.37 %, against v2's up to 2.3 %).
  Jitter and camera motion change the light several times less.
- **The price in looks is the fine shading, indoors and by the fire.**
  - v3's light is flatter there: detail 0.77 against 0.96 in the shed, 0.51 against 0.68 by the fire. Outdoors it is level
    with v2 (canyon 0.95, desert 0.98; corrected, see above). Contact shading and crevices come out weaker.
  - The shed is greyer than the truth's warm wood: r/g 1.04 against 1.30.
  - The shed and the canyon are 10-12 % too bright.
  - More near rays did not bring the detail back, so this is not noise. The split itself loses it: far light comes from
    probes 0.25-20 m apart, and everything finer comes from 4 short rays. v2 gathers at the surface itself, with a 256-ray
    probe every 16 screen pixels.
- **The near field is now the weak part.** It causes most of the remaining change under motion and most of the cost
  (4.7-9.7 ms).
- **Visible in the images:**
  - Shed: greyer and flatter than v2.
  - Fire scene: a smoother, stronger orange patch at the barrel's base (+19 % in that region). Part of this is the input:
    Fox draws that lamp without shadows, and both versions read it.
  - Canyon: close to v2, a little flatter.

Images (gitignored game frames) in `captures/results/rt/`:

- `rtgi3_<snapshot>_lit.jpg` and `rtgi3_<snapshot>_light.jpg` for the six snapshots: truth / v2 / v3. "Lit" is ambient x
  albedo; "light" is the ambient alone.
- `rtgi3_<snapshot>_walk.gif` (v2 | v3 along the walk) for the shed, the canyon and the fire scene.

### Next (the human decides)

1. **v3 round 2, a hybrid.** Keep the volume as the stable base and the far field. Bring RTGI v2's screen probes back for
   the near and mid field, with their rays ending in the volume beyond a few metres instead of in v2's noisy light memory.
   Same gates. The aim is v2's detail and accuracy with v3's still and jitter numbers, at no more than v2's cost.
2. **Fix v2's measured bugs first:**
   - the relight that never converges;
   - the read/write race;
   - dark-scene rounding;
   - exposure-dependent storage;
   - the contact radius that changes with zoom.

   These are cheap and could be deployed soon. They should cure most of the still-camera flicker, but not the swimming
   while moving.

## 8. V3 round 2 offline results (2026-10-22)

Human: "Do v3 round 2 offline: keep the light volume as the stable base and far field, bring v2's screen probes back for the
near and mid field with their rays ending in the volume. Same gates, same comparison."

**In short:** round 2 gets RTGI v2's accuracy back (equal or better on four of the six scenes), but it also brings back v2's
swimming when the camera moves, and it costs about three times as much as v2. The screen probes are what makes v2 detailed
and also what makes it swim; the stable volume under them does not calm them. It fails the still, jitter, walk and cost
gates and is not ready for the game.

### What was built (offline only; nothing in the game changed)

- **Screen probes as in v2.** One per 8 x 8 half-res tile, at the valid pixel nearest the tile centre (no jitter), 256 rays.
  Neighbours on the same surface share them. Adaptive probes (one per 4 x 4 sub-tile, 64 rays) fill in where a pixel has no
  probe on its own surface. No screen history: every frame's probes start from zero.
- **Contact rays per pixel** (v2's G3), with a radius of 0.0715 x the distance, so zooming no longer changes it.
- **The light volume of round 1**, unchanged, still traced and blended every pass.
- New passes in `src/shaders/custom/rtgi3_cs.hlsl`: `Rtgi3SpClear`, `Rtgi3SpPlace`, `Rtgi3SpCover`, `Rtgi3SpTrace`,
  `Rtgi3SpFilter`, `Rtgi3Resolve2`, `Rtgi3SurfGI`, `Rtgi3SurfGIResolve`. Round 2 is the harness default; `MGSVCS_G3_ROUND=1`
  runs round 1.

### What the build changed (each one measured)

| Change | Why (measurement) |
|---|---|
| Probe rays stop at the volume's split radius, and the volume brings the light from beyond (the request as written; kept as `MGSVCS_G3_TOSKY=0`) | Only a small gain over round 1. The light from beyond still comes from probes 0.25-20 m apart, and most of the missing shading lies there |
| **Default:** probe rays go on to the sky (v2's gather). A ray that escapes brings the sky seen along it. Hits are lit from the surface memory, and the volume supplies only the indirect light at the hits (no relight noise) | Accuracy back to v2's: canyon 98 % placed, shed 94 %, dusk 78 % |
| **GI feedback (default):** each pixel's final GI goes into its surface cell (a running mean, at least 1/8 new per pass); rays that hit a surface the camera has shown take that GI instead of the volume's | Raised the shed's detail to 0.95 |
| Scoring fix: sky pixels are 0 in v3's estimate | The correction in section 7 |

### Accuracy against the path-traced truth (64 frames standing still)

| Snapshot | v2: level / placed / detail / creases | round 1 | round 2 | colour r/g: truth / v2 / round 2 |
|---|---|---|---|---|
| shed (interior, night) | 0.99 / 96 % / 0.96 / 81 % | 1.10 / 87 % / 0.77 / 70 % | 1.08 / 94 % / 0.95 / 74 % | 1.30 / 1.38 / 1.00 |
| river canyon (day) | 1.02 / 98 % / 0.95 / 98 % | 1.12 / 91 % / 0.95 / 93 % | 1.05 / 98 % / 0.95 / 97 % | 0.74 / 0.79 / 0.72 |
| fire + lamp (night) | 0.98 / 81 % / 0.68 / 80 % | 0.97 / 71 % / 0.51 / 75 % | 0.98 / 73 % / 0.56 / 75 % | 2.09 / 2.29 / 2.16 |
| desert (day) | 1.00 / 99 % / 0.98 / 99 % | 1.00 / 100 % / 0.98 / 99 % | 0.99 / 100 % / 0.98 / 100 % | 0.79 / 0.82 / 0.76 |
| dusk, cloudy | 0.93 / 74 % / 0.82 / 77 % | 0.94 / 60 % / 0.75 / 65 % | 1.00 / 78 % / 0.82 / 83 % | 0.99 / 0.98 / 0.97 |
| cloudy 17:58 | 0.96 / 93 % / 0.67 / 93 % | 0.97 / 89 % / 0.68 / 88 % | 1.00 / 94 % / 0.73 / 93 % | 1.00 / 1.01 / 0.98 |

### Stability (% of traced pixels whose ambient changes by > 3 / 10 %)

| Snapshot | still: v2 / round 1 / round 2 | jitter (1/4 px): v2 / round 1 / round 2 |
|---|---|---|
| shed | 0.41 / 0.25, 0.86 / 0.00, 0.32 / 0.17 | 7.15 / 1.81, 1.06 / 0.17, 2.37 / 0.92 |
| river canyon | 1.85 / 0.13, 0.00 / 0.00, 1.98 / 0.15 | 4.40 / 0.71, 2.09 / 0.48, 4.17 / 0.71 |
| fire + lamp | 1.81 / 0.78, 0.05 / 0.00, 1.76 / 0.74 | 24.74 / 5.11, 11.16 / 2.30, 16.11 / 3.22 |
| desert | 0.31 / 0.03, 0.00 / 0.00, 0.37 / 0.02 | 2.40 / 0.33, 1.43 / 0.27, 1.83 / 0.32 |
| dusk, cloudy | 6.92 / 2.26, 0.90 / 0.37, 6.55 / 1.94 | 21.43 / 7.14, 10.14 / 1.60, 17.77 / 4.30 |
| cloudy 17:58 | 1.78 / 0.24, 0.00 / 0.00, 1.69 / 0.20 | 11.63 / 3.59, 8.21 / 1.49, 11.18 / 2.20 |

Round 1's figures are from the section 7 run. The jitter test differs between runs (v2's shed: 9.55 % there, 7.15 % here).

### Camera walk (after 64 still frames; % of pixels whose ambient changes at the same world point between frames)

| Snapshot, walk | v2: > 3 / 10 / 25 % | round 1 | round 2 |
|---|---|---|---|
| shed, 0.51 m + 10 deg | 54.6 / 8.2 / 0.88 | 6.7 / 1.6 / 0.32 | 54.5 / 8.0 / 0.64 |
| river canyon, 1.5 m + 10 deg | 31.2 / 4.3 / 0.61 | 12.1 / 2.4 / 0.53 | 29.6 / 4.3 / 0.71 |
| fire + lamp, 1.5 m + 10 deg | 50.8 / 15.0 / 2.71 | 18.2 / 3.0 / 0.48 | 44.1 / 11.1 / 2.13 |

### Cost (offline, RTX 4060 Laptop, GPU timestamps, ms per frame)

| Snapshot | surface | probe trace | blend | screen probes | contact rays | resolve | total | round 1 |
|---|---|---|---|---|---|---|---|---|
| shed | 1.06 | 2.78 | 1.44 | 11.86 | 3.75 | 0.56 | 21.5 | 10.5 |
| river canyon | 0.59 | 2.52 | 1.37 | 15.62 | 4.86 | 0.61 | 25.6 | 13.2 |
| fire + lamp | 0.54 | 5.78 | 1.32 | 18.90 | 7.78 | 0.52 | 34.8 | 19.1 |
| desert | 0.59 | 2.06 | 1.35 | 9.25 | 4.15 | 0.52 | 17.9 | 11.4 |
| dusk, cloudy | 0.72 | 2.95 | 1.41 | 12.81 | 6.09 | 0.58 | 24.6 | 14.5 |
| cloudy 17:58 | 0.86 | 2.61 | 1.37 | 12.99 | 6.16 | 0.57 | 24.6 | 14.8 |

The screen probes alone cost more than all of v2's passes (6.9-8.8 ms). LIKELY why: v2 lights a hit with one light-memory
read. Round 2 lights a hit on a surface no pixel has shown with an extra shadow ray toward the sun and 8-16 probe reads
from the volume. Not verified yet: time the pass with the sun ray at hits switched off.

### Against the gates of 5.1

| Gate | Result |
|---|---|
| Accuracy (placed >= v2 - 3 points, level 0.95-1.05, creases >= v2 - 5) | Passes on four of six: canyon, desert, dusk (+4 points placed, +6 creases over v2), cloudy. **Fails** on the shed (level 1.08, creases -7) and by the fire (placed -8) |
| Still (<= 0.3 % > 3 %) | **Fails** on five of six (0.32-6.55 %). That is v2's level (0.31-6.92 %): round 1's calm is gone (canyon 0.00 -> 1.98 %) |
| Jitter (<= 0.5 % > 3 %) | **Fails:** 1.8-17.8 %, between v2 (2.4-24.7 %) and round 1 |
| Camera walk (<= 0.5 % > 10 %) | **Fails:** 4.3-11.1 %, v2's level (4.3-15.0 %); only the fire scene is clearly better |
| Cost (Balanced <= 4 ms; gate since made per preset, 5.1) | **Fails** the old gate: 18-35 ms, 2.5-4x v2. Under the per-preset gate it is still too heavy for Balanced, a High-only cost |

### What it means

- **The screen probes carry v2's accuracy and its instability together.**
  - The accuracy comes from gathering at the surface itself, one probe every 16 screen pixels.
  - The instability comes from where they sit and what they remember. They sit on a grid fixed to the screen, and they
    re-roll their 256 rays every frame with no memory. So their answer changes whenever the camera moves, by any amount.
  - The volume under them is stable, but each pixel mostly sees the probes' light, so that stability never reaches the
    image.
- **Rounds 1 and 2 bracket the choice.** Light measured at points fixed in the world, with a memory, is stable but flatter
  indoors. Light measured at points fixed to the screen, with no memory, is detailed but swims. The gates ask for both, and
  neither round has both.
- **The shed is wrong the same way in both rounds.**
  - It is 8-10 % too bright and grey: r/g 1.00-1.04 against the truth's 1.30 (v2: 1.38).
  - The sky light reaching it matches the truth. Its bounce light is about 14 % high and not warm enough.
  - Both rounds light ray hits with the same code (`HitLight`), so the fault is LIKELY there (the colour assumed for the
    surfaces the rays hit, or the light on them), not in the probes.
  - Next check: count how many hits use a seen cell's colour and how many use a guess, then compare the colour at the hits
    with the path tracer's.
- **The fire scene is the hardest for every version.** The lamp is drawn by Fox without shadows, and the light is short-range
  at night.

Images (gitignored game frames) in `captures/results/rt/`:

- `rtgi3_<snapshot>_lit.jpg` and `rtgi3_<snapshot>_light.jpg`, now four tiles each: truth / v2 / round 1 / round 2.
- `rtgi3_<snapshot>_walk.gif` (v2 | round 2 along the walk) for the shed, the canyon and the fire scene.

### Next (the human decides)

**Revised the same day, after the human asked whether this is really the best approach.** The first version of this list
recommended a per-pixel history. That was judged on offline numbers that leave out the in-game lag: the rays run on the
D3D12 side and finish 2-3 frames late (2.2 #9). Anything stored per screen pixel therefore reaches the game as an old picture
that must be pushed into place, which brings back v2's edge strip on turns and its trails (flaws on the original list).
Anything stored in the world can be read by D3D11 at the pixel's own position in the current frame: a value 2-3 frames old
at the same world point is still right. The offline walk does not model the lag yet, which flatters round 2.

1. **Round 3: surface probes (recommended).**
   - Points fixed on the surfaces in the world, spawned from the G-buffer where coverage is low, so they are densest where
     the screen needs detail (EA SEED's GIBS, not fixed 0.5 m cells). Each blends its own rays over time.
   - Read per pixel in D3D11, in the current frame, through a world hash grid in shared textures.
   - The volume stays the far field, and the fallback for surfaces with no probe yet and for characters.
   - The finest creases come from a current-frame D3D11 contact pass (GTAO / visibility bitmask with a world radius).
   - HYPOTHESIS: round 1's stability with most of round 2's detail. ESTIMATE 4-8 ms. The hardest of the three to build
     (spawning, recycling, the D3D11 lookup).
   - With it, the harness walk gains the 2-3 frame lag for screen-space outputs (v2, round 2), so every version is judged as
     it would look in game.
2. **Round 3 with a world-position history** (Lumen's screen-probe gather). The fallback if surface probes miss the detail
   gate and the lag test shows that round 2's reprojection holds up. This is screen history (Q1).
3. **Fix v2's measured bugs** (the list in section 7 "Next"). Cheap, can go in game soon, does not cure the swimming.

Other methods weighed again at the human's request:

- **Full path tracing:** reference only (it is the offline truth). Fox's own lights and materials stay in D3D11, the ray scene
  has no textures, Ray Reconstruction does not exist for D3D11, and per-pixel paths arrive 2-3 frames late like any screen
  method. (Cost was a reason here at first; the human then said the laptop is not the reference. The other reasons hold on
  any GPU.)
- **ReSTIR GI:** screen history and a denoiser, with the same lag. A candidate for R1 reflections.
- **DDGI:** this is round 1, kept as the base.
- **Screen-space radiance caching with SDF** (Lumen's software mode): its cache is round 2's screen probes, and the SDFs only
  stand in for the hardware triangle rays we already have.

**Performance reference and DLSS / Smooth Motion (human, 2026-10-22):** "this game wont be used just on my laptop, so this
isnt a point of reference. also we can use dlss and smooth motion in the future."

- The cost gate is now per preset (5.1). The laptop stays the measuring instrument. Ray and probe counts per frame are logged
  with the timings, because they mean the same on any GPU.
- **DLSS Super Resolution (ADR-0059):** the screen-sized parts (screen probes, contact rays, the resolve) run at the internal
  resolution, which has 44 % of the pixels at Quality and 34 % at Balanced, so they cost about 2-3x less (ESTIMATE). The
  world parts (volume, surface probes) cost the same. DLSS moves the camera by sub-pixel offsets that are larger in the
  world than DLAA's, so screen-pinned probes would shift more (1.1). That is one more point for world-fixed light. DLSS is
  not a GI denoiser: noise in the GI reaches it as picture content.
- **Smooth Motion** (driver frame generation, the user's option): it adds shown frames between rendered ones. The GI's cost
  per rendered frame and its stability needs do not change. A flicker between two rendered frames is interpolated, not
  removed.
- **Unchanged:** the round-3 recommendation (surface probes). It rests on the 2-3 frame lag and on stability, and faster
  GPUs remove neither.

## 9. V3 round 3 offline results: surface probes + the in-game lag in the walk (2026-10-22)

Human: "Build round 3 offline with surface probes (volume far field, current-frame contact pass), and add the 2-3 frame lag to
the walk test for every version. Same gates, cost per preset."

### What was built (offline only; nothing in the game changed)

- **Surface probes** (`src/shaders/custom/rtgi3_sprobe.hlsli`; passes `Rtgi3PTouch`, `Rtgi3PNorm`, `Rtgi3PTrace`,
  `Rtgi3PFilter`, `Rtgi3PBlend` in `rtgi3_cs.hlsl`). These are points fixed on the surfaces in the world, found by their
  world cell.
  - **Levels:** a point at camera distance d reads the two levels round log2(0.0143 x d / s0), with s0 = 1/128 m and the
    spacing of level l = s0 x 2^l. That is about 16 half-res pixels at the snapshots' field of view, but the rule is a world
    constant, so zooming changes nothing.
  - **Keys:** a probe is keyed by level, cell and the face of its geometric normal, so the two sides of a wall never share
    one.
  - **Placement:** the pixels of the ray frame make and touch the probes. A probe's position and normals are the mean of its
    pixels' over its first 8 updates, then fixed.
  - **Rays:** each touched probe traces 16 rays per pass, up to 32,768 probes per pass (more are spread over passes). The rays
    are cosine-weighted, stratified, and turned by a rotation keyed by the probe and its update count; they go to the sky.
  - **Under-surface rule:** a back face within 25 cm + 2 % of the distance means the probe sits just under a surface the rays
    see. The ray then carries on from that surface (twice at most).
  - **Hit lighting:** hits are lit as in round 2, back faces two-sided as in the truth. Their indirect light is the surface
    probes' at the hit, or the volume's where none is ready.
  - **Sharing and blending:** the new estimate is shared with the traced probes of the 26 cells round it on the same surface,
    then blended in at n / (n + 1), up to a hysteresis of 0.98.
  - **What a probe keeps:** E beyond its contact radius r_c = 2 x spacing, a direction term (applied at half strength), its
    open share V_c and the light within r_c.
- **The contact pass** (`Rtgi3ContactW`, current frame; in game a D3D11 pass like today's GTAO).
  - It searches 8 azimuths (High; 4 at Balanced) fixed in the world, in each pixel's tangent plane, with 6 steps out to r_c.
    It reads the depth buffer of the current frame only.
  - The highest elevation seen sets each azimuth's horizon. The open share per azimuth is cos^2 of that elevation, and the
    light of what stands at the horizon fills the rest.
  - It runs at both of the pixel's levels. Its result is smoothed by two a-trous steps (1, 2), and its local mean by two more
    (4, 8).
  - The SSILVB-style screen slices (`Rtgi3Contact`, `ssilvb_cs.hlsl`'s method) are kept as an option (`MGSVCS_G3_CWORLD=0`).
- **The resolve** (`Rtgi3Resolve3`, current frame): for each of the pixel's two levels,
  E = E_beyond x clamp(V_c,px / V_c,local mean, 0, 2) + max(L_c,probe + L_c,px - L_c,local mean, 0). The probes are read at
  the pixel's own world position, so the screen pass only says how this pixel differs from its own surroundings. Where no probe
  is ready (a surface just come into view, a probe's first updates), round 1's light volume fills in.
- **The in-game lag in the walk** (`tests/rt/rtgi3_offline.cpp`, `MGSVCS_G3_LAG`, default 2).
  - Each frame's rays run on the inputs of the frame 2 before it, as the D3D12 side does in game.
  - What a version keeps per screen pixel is pushed into the frame shown as `rt_resolve` does it: a 3 x 3 position match,
    with holes filled from a pyramid of the ratio to Fox's ambient. This covers RTGI v2's output, round 2's output and round
    1's near field.
  - What a version keeps in the world is read at the frame shown: the volume, and the surface probes.
  - Round 3's contact pass runs on the frame shown.
  - The walk reports the share of the view the lag left as holes.
- **New measures in `tools/rtgi3_compare.py`:**
  - `--versions` runs v2 and rounds 1-3; `--preset high|balanced` sets round 3's cost preset.
  - **Jitter in a run:** the quarter-pixel slide inside one run, every other frame, as DLAA does it. It is measured on the
    pixels that stay on their surface; 0.66 % of the shed's pixels move to another surface at edges, a change no GI can avoid.
    The old two-run test also counts where each run happened to place its probes.
  - **The truth's blind spot:** a second score on the pixels the truth can be trusted on (next subsection).

### A flaw in the truth, found on the way (VERIFIED)

`ref_in/buried.npy`, from the new debug pass `Rtgi3DbgDepth` (`MGSVCS_G3_DBGDEPTH=1`), marks the pixels with a solid
(non-card) surface of the ray scene 1-100 cm in front of them along the camera ray. The visible ground of the mod's relief lies
under the triangles the rays see.

(Round 4 refined the cause; see section 10. The covers are drawn triangles over the relief ground on the fire scene (97 %), and
the shadow pass's own copies of things in the shed (99 %: a drawer drawn open, closed in its shadow copy) and at dusk (100 %).
Snake is 93 % covered by the rays' copy of him.)

| Snapshot | buried pixels |
|---|---|
| fire + lamp | 28.3 % |
| cloudy 17:58 | 31.1 % |
| dusk, cloudy | 15.0 % |
| shed | 6.0 % |
| river canyon | 1.2 % |
| desert | 0.5 % |

- On the fire scene the median depth under the triangles is 16 cm along the view ray. The truth's sky visibility there is
  0.13, against 0.59 elsewhere: its rays start under the ground and read those pixels dark. RTGI v2 and rounds 1-2 trace from
  the same pixel positions and do the same.
- Round 3's probes carry on past that ceiling (the under-surface rule), so on those pixels the truth marks them wrong. Both
  scores are given below.
- In game the same thing LIKELY darkens relief-mapped ground under RTGI v2 today (not checked in game).

### What the build changed (each one measured)

| Change | Why (measurement) |
|---|---|
| Hysteresis 0.93 -> 0.98 | Shed, still view: 16.9 -> 3.2 % of pixels > 3 % (a 16-ray update moved the mean too much) |
| Spacing 8 -> 16 half-res pixels (g_pK 0.00714 -> 0.0143) | Shed: probes 62 k -> ~15 k, all updated every pass; probe passes 4.1 -> 2.0 ms; placed 94-95 % either way |
| A probe's position and normals = the mean of its pixels' (first 8 updates), not the first pixel's | Two runs on the same snapshot differed by > 3 % in 30 % of the pixels (which pixel made a probe was the GPU's order); two-run jitter 42 -> 18 % |
| Each new estimate shared with its neighbours on the same surface | Shed: still 2.5 -> 0.31 %, two-run jitter 18 -> 8.1 % > 3 % |
| The contact pass against its own local mean, not against the probes' rays | Canyon 72 -> 97 % placed, fire 38 -> 48 %: screen space counts grass cards as solid, the rays let a leaf share through, so their ratio read 8-12 % dark |
| Probe rays start past 2 cm + 0.2 % of the distance; a near back face is passed through | Fire: probes ready on 77 -> 98 % of the pixels (the relief-mapped ground) |
| Back faces lit two-sided (as the truth) instead of dark or left out | Canyon level 1.08 -> 1.00 with "left out"; fire 56 -> 60 % placed |
| No "inside a wall" test for surface probes | Dusk: probes ready on 69 -> 77 % of the pixels, placed 64 -> 74 % (the trees: the rays' trees differ from the drawn ones) |
| Direction term at half strength | Full: fire 7 points less placed (trusted pixels 73 % against 80 % without); off: canyon 6 % bright; half: fire 77 %, canyon 1.03 |
| Contact directions fixed in the world (`Rtgi3ContactW`) instead of SSILVB's screen slices | Canyon walk 11.6 -> 1.8 % of pixels > 3 % per frame (0.02 % with no contact pass at all: the probes themselves do not move); accuracy the same |
| That contact pass keeps the a-trous smoothing (steps 1, 2), although it has no random noise | It flickers by the pixel (it reads the depth buffer at the nearest pixel). Without the smoothing (-2 ms): canyon walk 1.9 -> 6.3 % > 3 %, jitter in a run 1.3 -> 5.7 %; with one step 2.6 / 2.1 % |
| Tried and kept off: 32 rays per update; 8 SSIL slices | 32 rays: two-run jitter 8.2 -> 4.8 %, the same as 256 frames of 16 rays (the rest is placement, not noise). 8 slices: twice the cost, the walk 11.6 -> 10.6 % |

### Accuracy against the path-traced truth (64 frames standing still; High preset)

Placed: all pixels / the pixels the truth can be trusted on (not buried).

| Snapshot | v2 | round 1 | round 2 | round 3 | round 3 level / creases (trusted) | v2 creases (trusted) |
|---|---|---|---|---|---|---|
| shed (interior, night) | 96 / 98 % | 87 / 88 % | 94 / 97 % | **97 / 99 %** | 1.06 / 91 % | 88 % |
| river canyon (day) | 98 / 99 % | 91 / 92 % | 98 / 98 % | **98 / 99 %** | 1.03 / 98 % | 98 % |
| fire + lamp (night) | 81 / 86 % | 71 / 78 % | 73 / 80 % | **65 / 77 %** | 0.94 / 80 % | 86 % |
| desert (day) | 99 / 100 % | 100 / 100 % | 100 / 100 % | **99 / 100 %** | 0.97 / 99 % | 99 % |
| dusk, cloudy | 74 / 76 % | 60 / 62 % | 78 / 80 % | **74 / 77 %** | 0.99 / 83 % | 80 % |
| cloudy 17:58 | 93 / 98 % | 89 / 92 % | 94 / 98 % | **82 / 98 %** | 1.00 / 97 % | 98 % |

- The shed stays grey in round 3: r/g 1.05 against the truth's 1.30 (v2 1.37), as in rounds 1 and 2.
- **Snake** in the cloudy snapshot is much brighter than in the truth, which shows his lower body dark.
  - HYPOTHESIS: the rays' Snake does not sit exactly where the drawn one is, and the under-surface rule lets probe rays pass
    through him.
  - The truth, tracing from inside that mismatch, reads him dark.
- **The fire scene's ground** has no dark patches in round 3 (they are the truth's buried pixels) and less of the lamp's orange
  near the barrel than v2.

### Stability (% of traced pixels whose ambient changes by > 3 / 10 %)

| Snapshot | still: v2 / round 2 / round 3 | jitter, two runs: v2 / round 2 / round 3 | jitter in a run: v2 / round 2 / round 3 | pixels the slide moves to another surface |
|---|---|---|---|---|
| shed | 0.34 / 0.20, 0.31 / 0.18, **0.24 / 0.01** | 6.68 / 1.61, 2.32 / 0.89, 7.80 / 0.40 | 1.83 / 0.60, 1.52 / 0.48, **1.07 / 0.02** | 0.66 % |
| river canyon | 1.88 / 0.14, 1.92 / 0.15, **0.00 / 0.00** | 4.32 / 0.67, 4.20 / 0.71, 4.71 / 0.64 | 3.46 / 0.38, 3.79 / 0.48, **1.34 / 0.07** | 10.94 % |
| fire + lamp | 1.81 / 0.80, 1.70 / 0.64, **0.25 / 0.03** | 24.46 / 5.11, 16.81 / 3.47, 30.94 / 6.68 | 14.35 / 2.88, 11.59 / 2.54, **2.06 / 0.12** | 5.99 % |
| desert | 0.34 / 0.02, 0.39 / 0.02, **0.00 / 0.00** | 2.48 / 0.33, 1.88 / 0.32, 3.56 / 0.38 | 1.42 / 0.15, 1.52 / 0.19, **1.45 / 0.08** | 10.13 % |
| dusk, cloudy | 6.94 / 2.31, 6.59 / 1.85, **0.09 / 0.01** | 21.05 / 6.79, 17.85 / 4.35, 15.74 / 3.05 | 17.51 / 4.58, 16.75 / 3.63, **4.72 / 0.25** | 6.94 % |
| cloudy 17:58 | 1.80 / 0.25, 1.66 / 0.20, **0.08 / 0.01** | 11.60 / 3.60, 11.16 / 2.19, 7.04 / 1.45 | 8.39 / 1.39, 9.81 / 1.51, **2.23 / 0.15** | 6.46 % |

- "Jitter in a run" counts only the pixels the quarter-pixel slide keeps on their own surface (last column: the share it moves
  to another surface, at edges and in grass).
- The keys test (the world grid shifted 1-2 cm) is in the log. Round 3 reads it far worse, because every probe changes cell.
  The game cannot shift the grid against the world.

### Camera walk with the in-game lag (rays 2 frames behind; after 64 still frames; % of pixels whose ambient changes at the same world point between frames, > 3 / 10 / 25 %)

| Snapshot, walk | v2 | round 1 | round 2 | round 3 | holes the lag left (v2, rounds 1-2) |
|---|---|---|---|---|---|
| shed, 0.51 m + 10 deg | 52.5 / 7.9 / 0.85 | 6.5 / 1.5 / 0.31 | 52.4 / 7.7 / 0.62 | **0.47 / 0.02 / 0.00** | 0.03 % of the view |
| river canyon, 1.5 m + 10 deg | 31.2 / 4.7 / 0.68 | 12.0 / 2.6 / 0.62 | 29.7 / 4.6 / 0.76 | **1.91 / 0.10 / 0.00** | 2.47 % |
| fire + lamp, 1.5 m + 10 deg | 48.8 / 14.5 / 2.68 | 17.7 / 3.1 / 0.57 | 42.7 / 10.8 / 2.13 | **3.29 / 0.19 / 0.01** | 0.71 % |

- With the lag, the screen-space versions' walk numbers are close to those measured without it (shed v2 52.5 against 54.6 %).
  On this slow walk the lag leaves only 0.03-2.5 % of the view as holes per frame. Their swimming comes from the screen-fixed
  probes, not from the lag.
- The walk turns 0.2 deg per frame and can only show the snapshot's own points. A fast turn (90 deg/s) would leave a strip
  of ~3 deg = ~5 % of the width per frame, and moving characters would leave trails; the synthetic walk can make neither.
  The lag's in-game cost is therefore larger than this test shows (ESTIMATE).

### Cost per preset (offline, RTX 4060 Laptop as the measuring instrument, GPU timestamps, ms per frame)

| Snapshot | round 3 High | round 3 Balanced | round 1 | round 2 |
|---|---|---|---|---|
| shed | 16.3 | 11.6 | 10.9 | 22.1 |
| river canyon | 20.0 | 14.5 | 13.5 | 26.1 |
| fire + lamp | 25.1 | 15.8 | 20.1 | 38.3 |
| desert | 17.7 | 12.4 | 12.2 | 19.2 |
| dusk, cloudy | 22.4 | 15.2 | 15.7 | 25.8 |
| cloudy 17:58 | 21.5 | 15.0 | 15.5 | 25.3 |

- RTGI v2's passes offline: 6.9-8.8 ms. Balanced = the volume at half the rays and half the updates, half the probe updates,
  4 contact directions. Its accuracy is the same as High's within 1-2 points (canyon 99 %, fire 63 / 75 %).
- Balanced, canyon, per pass:

  | Pass | ms |
  |---|---|
  | surface memory | 0.76 |
  | volume | 1.54 |
  | surface probes (touch, settle, trace, share, blend) | 4.84 |
  | contact pass + 4 smoothing steps | 5.52 |
  | resolve | 1.79 |

- With DLSS at Quality (44 % of the pixels), the per-pixel passes (surface writes, probe touch, contact, resolve) would cost
  about half. ESTIMATE: Balanced at 8-10 ms.
- Not yet tried:
  - the probe touch on a quarter of the pixels per pass;
  - the contact pass at a lower resolution or with fewer steps;
  - one gather per pixel shared by the resolve and the contact means;
  - fewer volume boxes.

### Against the gates of 5.1

| Gate | Round 3 |
|---|---|
| Accuracy (placed >= v2 - 3, creases >= v2 - 5, level 0.95-1.05) | **Passes on four of six** on the pixels the truth can be trusted on (canyon, desert, dusk, cloudy). The shed is 0.01 over in level (1.06) but places more pixels than v2 (99 against 98 %). **Fails by the fire** (77 against 86 % placed, creases 80 against 86 %, level 0.94). On all pixels the cloudy and fire scenes fail too, because of the truth's buried pixels |
| Still (<= 0.3 % > 3 %) | **Passes on all six** (0.00-0.25 %), the first version that does; v2 0.34-6.94 % |
| Jitter, two runs (<= 0.5 % > 3 %) | **Fails** (3.6-31 %), like v2 (2.5-24 %). For a world-fixed memory this test mostly measures where each run happened to place its probes |
| Jitter in a run (the in-game case) | **Fails at 3 %** (1.1-4.7 %, against v2's 1.4-17.5 %); at 10 %: 0.02-0.25 % (v2 0.15-4.6 %). The shed's floor is 0.66 % (pixels that change surface) |
| Camera walk with the lag (<= 0.5 % > 10 %) | **Passes on all three:** 0.02 / 0.10 / 0.19 % (v2 7.9 / 4.7 / 14.5 %) |
| Cost (Balanced fits the RTX 3060-class target, whole mod 5-6 ms) | **Fails:** Balanced 11.6-15.8 ms on the laptop, 1.5-2x v2's offline cost |
| Cut, leak, light-change lag | Still not in the harness (as for rounds 1 and 2) |

### What it means

- **Round 3 is the first version that holds still in every test of motion that matters in game.**
  - It changes nothing standing still, on all six scenes.
  - During the camera walk it changes 15-110x fewer pixels than v2 at 3 %.
  - Under DLAA-style jitter within one run it changes 1.5-7x fewer.
  - The surface probes themselves do not move at all. With the contact pass off, the canyon walk changes 0.02 % of the
    pixels; what is left comes from the current-frame contact pass.
- **Its accuracy matches v2 and round 2 on four scenes and the shed.** It is weaker at night by the lamp. There it lacks part
  of the lamp's warm bounce near the barrel, and it is smoother than the truth.
- **The truth needs fixing before the scores can be fully trusted.** On the scenes with the mod's ground relief, 12-30 % of
  the pixels start under the ray scene, and the truth reads them dark.
- **The cost is 1.5-2x v2's at Balanced.**
- **Still open:**
  - the fire scene;
  - the shed's colour (grey, every round: LIKELY the hit lighting, not the probes);
  - characters (HYPOTHESIS above);
  - the cost;
  - the cut, leak and light-change tests.

Images (gitignored game frames) in `captures/results/rt/`:

- `rtgi3_<snapshot>_lit.jpg` and `rtgi3_<snapshot>_light.jpg`, five tiles each: truth / v2 / round 1 / round 2 / round 3.
- `rtgi3_<snapshot>_walk.gif` for the shed, the canyon and the fire scene: v2 | round 2 | round 3 along the walk, with the lag.

### Next (the human decides)

1. **Round 4 offline: polish (recommended).**
   - Fix the truth first: start the reference tracer's rays on the ray scene's surface for buried pixels, or capture snapshots
     with the ground relief off. Then rescore.
   - Then the fire scene (the lamp's bounce near the barrel), the shed's grey, characters.
   - Then the cost: Balanced down to v2's offline cost or below.
   - Then the cut, leak and light-change tests.
2. **In game now (step V3-2, behind NOW TESTING, off by default).**
   - The contact pass and the resolve go to the D3D11 side (current frame); the probes stay on the D3D12 side.
   - It needs the D3D11 resolve to read the probe store, about 45 MB. Shared buffers between the devices are LIKELY possible
     (shared textures are VERIFIED); a copy per frame avoids reading while D3D12 writes.
   - The human A/B would show the stability in real motion (fast turns, characters) that the synthetic walk cannot.

## 10. V3 round 4 offline: the truth fixed, the shed's colour, characters, the cost (2026-10-22)

Human: "Do round 4 offline: fix the truth's buried pixels and rescore, then the fire scene, the shed's grey, characters, and
bring Balanced down to v2's cost. Same gates."

### What changed (offline only; nothing in the game changed)

**The truth** (`tests/ref/ref_trace.cpp` REF_UNBURY / REF_MASK / REF_POS, `tools/ref_unbury.py`):

- **The fix:** a pixel's first ray segment carries on past a back face it meets within 25 cm + 2 % of the distance, at most
  twice. This is the rule round 3's probe rays use.
  - Which side is the front: camera rays to visible pixels decide (the majority sign of d . (e1 x e2)).
  - Only the buried pixels are re-traced, with both seeds and the original 256 samples and 3 bounces. The result goes to
    `ref_out_unburied` / `_s2`; the original `ref_out` is kept. `tools/rtgi3_compare.py` scores against the corrected truth
    and prints the original's table too.
- **Moving the buried pixels onto the surface in front, tried first, was wrong.** The shed's "buried" pixels look into a drawer
  that is drawn open but closed in its shadow-pass copy. Moved onto that copy, the truth lit the inside of the open drawer.
  With the pass-through rule the drawer stays dark.
- **What covers the buried pixels** (the draw category of the triangle a camera ray meets first):

  | Snapshot | covered by |
  |---|---|
  | fire scene | drawn triangles over the relief ground (97 %) |
  | shed | the shadow pass's copies (99 %) |
  | dusk | the shadow pass's copies (100 %) |
  | cloudy | drawn 70 %, shadow copies 30 % |

  A rule limited to the terrain draw (flag 1.25) found none of them.

**The shed's grey** (`HitLight`, every round since round 1; VERIFIED).

- **The bug:** a surface cell made by a ray (a surface no pixel has shown) stored the albedo guess of the moment it was made.
  Made in the first pass, before the guess was ready, that was a flat 0.3 grey, kept for good.
- **How it was found:** with the reference's own per-triangle albedo on those hits (debug `MGSVCS_G3_TRIALB=2`), the shed went
  from r/g 1.05 to 1.19.
- **The fix:** such cells take the current guess every time, while keeping the lamp light they found. The shed is now r/g
  1.29-1.31 against the truth's 1.30.
- The global median guess now follows the view at 1/64 per pass, not 1/8. This changed nothing measurable, but it can no longer
  turn the bounce with the view.

**The fire scene:** against the corrected truth it is no longer weak (results below). The direction term stays at half strength:
off is 2 points better by the fire and in the desert level, half is 1-4 points better on the shed and the canyon.

**Characters:**
- 93 % of Snake's pixels in the cloudy snapshot lie under the rays' copy of him. Against the corrected truth, round 3 reads him
  4 % dark and v2 10 % bright (53 % against 43 % of his pixels within 25 %).
- What this snapshot cannot test is a moving character: probes fixed in the world do not follow him. In game, character pixels
  (Fox's skinned draws: the ray scene's flag 3, or a stencil bit) should take the volume and the contact pass, not the surface
  probes. The snapshots carry no character flag, so this is not tested offline.

**The cost** (round 3's passes timed one by one, `MGSVCS_G3_PROFILE=1`):

| Change | Measured |
|---|---|
| The contact pass's smoothing and local means (four 5 x 5 a-trous passes) | 4.2 of its 5.2 ms (the contact pass itself: 1.1 ms) |
| Local means with 3 x 3 kernels (`_CGRID 2`) | -1 ms; canyon walk 1.91 -> 1.42 % > 3 % with the 5 x 5 smoothing kept (High) |
| Smoothing with 3 x 3 kernels (`_CSMALL 1`, Balanced) | -0.9 ms; canyon walk 1.42 -> 2.05 % |
| Tried, dropped: local means on a 4 x 4 grid | Canyon walk 1.9 -> 5.6 %: the grid is fixed to the screen, its cell centres land on other surfaces as the view moves |
| A ray hit's indirect light from the one probe cell it lies in (`_HITONE 1`) | Probe rays 3.55 -> 2.73 ms (canyon); walk unchanged (1.93 against 1.91) |
| Balanced: the volume at a quarter of the rays and updates (32 rays, intervals 8-64) | 1.5 -> 0.5 ms. It is only the fallback now |
| Balanced: the surface memory fed by a quarter of the pixels a pass, the probe touch by half | -0.8 ms and -0.3 ms |
| Balanced: up to 20,480 probe updates a pass and 3 contact directions (16,384 tried first; 24,576 / 4 left the desert 0.5 ms over v2) | With 16,384 the shed's 17 k probes updated every other pass: still view 0.26 -> 1.3 % > 3 % |
| RTGI v2's passes timed in the same harness, same timestamps | 10.9 ms (shed), 11.5 ms (canyon), 21.4 ms (fire). The 6.9-8.8 ms quoted in sections 7-9 came from another measurement; these are like for like |

### Accuracy against the corrected truth (64 frames standing still; High)

Placed / creases placed / level. The original truth's table is in the log (`tools/rtgi3_compare.py` prints both).

| Snapshot | v2 | round 1 | round 2 | round 3 |
|---|---|---|---|---|
| shed (interior, night) | 96 / 82 % / 1.00 | 84 / 71 % / 1.12 | 92 / 73 % / 1.12 | **97 / 82 % / 1.08** |
| river canyon (day) | 98 / 98 % / 1.02 | 94 / 96 % / 1.08 | 99 / 99 % / 1.00 | **99 / 99 % / 0.99** |
| fire + lamp (night) | 70 / 73 % / 0.92 | 65 / 71 % / 0.90 | 66 / 71 % / 0.91 | **83 / 84 % / 0.94** |
| desert (day) | 100 / 99 % / 1.00 | 100 / 99 % / 1.00 | 100 / 100 % / 1.00 | **99 / 99 % / 0.97** |
| dusk, cloudy | 72 / 75 % / 0.92 | 61 / 66 % / 0.92 | 78 / 82 % / 0.99 | **76 / 81 % / 0.98** |
| cloudy 17:58 | 81 / 88 % / 0.93 | 75 / 82 % / 0.96 | 82 / 88 % / 0.99 | **96 / 95 % / 1.00** |

- Colour, shed (r/g): truth 1.30, v2 1.38, round 1 1.28, round 2 1.33, round 3 1.29. Rounds 1 and 2 got the grey fix too
  (they share `HitLight`).
- Colour, fire scene (r/g): truth 2.17, v2 2.29, round 3 2.09.
- Against the original truth, v2's numbers barely change, while round 3's buried-pixel scenes read as in section 9 (fire 64 %,
  cloudy 82 %). The corrected truth moves v2 down on those scenes, because it traces from under the same surfaces.

### Stability (High; % of traced pixels whose ambient changes by > 3 / 10 %)

| Snapshot | still: v2 / round 2 / round 3 | jitter in a run: v2 / round 2 / round 3 | jitter, two runs: v2 / round 3 |
|---|---|---|---|
| shed | 0.42 / 0.25, 0.36 / 0.19, **0.23 / 0.01** | 1.87 / 0.63, 1.49 / 0.47, **1.00 / 0.02** | 4.58, 7.48 |
| river canyon | 1.91 / 0.12, 1.91 / 0.16, **0.00 / 0.00** | 3.44 / 0.39, 3.74 / 0.49, **0.93 / 0.05** | 4.16, 4.26 |
| fire + lamp | 1.82 / 0.80, 1.72 / 0.68, **0.28 / 0.02** | 14.28 / 2.90, 11.65 / 2.55, **1.59 / 0.09** | 25.69, 28.66 |
| desert | 0.32 / 0.02, 0.36 / 0.03, **0.00 / 0.00** | 1.43 / 0.16, 1.54 / 0.19, **0.98 / 0.05** | 2.42, 3.02 |
| dusk, cloudy | 6.96 / 2.30, 6.78 / 2.00, **0.11 / 0.01** | 17.60 / 4.61, 16.90 / 3.74, **4.29 / 0.24** | 21.10, 15.83 |
| cloudy 17:58 | 1.81 / 0.27, 1.74 / 0.21, **0.07 / 0.00** | 8.36 / 1.36, 9.81 / 1.51, **1.69 / 0.14** | 11.73, 6.74 |

### Camera walk with the in-game lag (High; > 3 / 10 / 25 %)

| Snapshot, walk | v2 | round 1 | round 2 | round 3 |
|---|---|---|---|---|
| shed, 0.51 m + 10 deg | 52.6 / 8.0 / 0.88 | 6.1 / 1.4 / 0.30 | 51.8 / 7.4 / 0.59 | **0.41 / 0.02 / 0.00** |
| river canyon, 1.5 m + 10 deg | 31.2 / 4.7 / 0.69 | 12.1 / 2.6 / 0.62 | 31.5 / 5.1 / 0.79 | **1.42 / 0.06 / 0.00** |
| fire + lamp, 1.5 m + 10 deg | 49.1 / 14.8 / 2.71 | 17.6 / 3.1 / 0.60 | 42.7 / 10.8 / 2.14 | **2.51 / 0.12 / 0.01** |

### Cost per preset (ms per frame; RTX 4060 Laptop as the measuring instrument; the same timestamps for every version)

| Snapshot | RTGI v2 | round 3 High | round 3 Balanced |
|---|---|---|---|
| shed | 11.0-11.7 | 14.1-14.6 | **6.8** |
| river canyon | 11.8 | 16.8-17.2 | **8.9** |
| fire + lamp | 21.2-21.9 | 21.2-21.9 | **9.9** |
| desert | 8.1-8.2 | 14.8-15.1 | **7.9** |
| dusk, cloudy | 11.7-12.0 | 18.9-19.3 | **10.0** |
| cloudy 17:58 | 10.6-11.1 | 18.4-18.7 | **9.4** |

- v2 and High: two runs each, with nothing else on the GPU. One run of the full comparison was taken while something else
  slowed the GPU (fire: v2 84 ms, round 3 400 ms); those timings are not used.
- **Balanced** = the volume at 32 rays with update intervals 8-64; up to 20,480 probe updates a pass; 3 contact directions;
  3 x 3 smoothing; the surface memory fed by a quarter of the pixels a pass; the probe touch on half of them. Per pass, on the
  canyon:

  | Pass | ms |
  |---|---|
  | surface memory | 0.38 |
  | volume | 0.51 |
  | surface probes | 3.36 |
  | contact pass + smoothing + means | 2.83 |
  | resolve | 1.82 |

### Balanced's own quality (corrected truth)

| Snapshot | placed / creases / level | still > 3 % | jitter in a run > 3 / 10 % | walk > 3 / 10 % |
|---|---|---|---|---|
| shed | 97 / 84 % / 1.04 (r/g 1.22) | 0.26 | 1.24 / 0.03 | 0.81 / 0.03 |
| river canyon | 99 / 99 % / 0.99 | 0.13 | 2.10 / 0.15 | 3.23 / 0.29 |
| fire + lamp | 81 / 82 % / 0.93 | **0.37** | 3.20 / 0.20 | 5.29 / 0.49 |
| desert | 99 / 99 % / 0.97 | 0.01 | 2.31 / 0.15 | - |
| dusk, cloudy | 75 / 80 % / 0.99 | **0.31** | 6.19 / 0.39 | - |
| cloudy 17:58 | 96 / 94 % / 1.00 | 0.28 | 3.12 / 0.24 | - |

### Against the gates of 5.1

| Gate | High | Balanced |
|---|---|---|
| Accuracy (placed >= v2 - 3, creases >= v2 - 5) | **Passes on all six** (corrected truth) | **Passes on all six** |
| Level 0.95-1.05 | Shed 1.08 and fire 0.94 miss (v2: fire 0.92, dusk 0.92, cloudy 0.93 miss) | Fire 0.93 misses |
| Still (<= 0.3 % > 3 %) | **Passes on all six** (0.00-0.28 %) | Fire 0.37 % and dusk 0.31 % miss |
| Jitter in a run (<= 0.5 % > 3 %) | Fails (0.93-4.29 %; v2 1.43-17.6 %); at 10 %: 0.02-0.24 % (v2 0.16-4.61 %) | Fails (1.24-6.19 %); at 10 %: 0.03-0.39 % |
| Jitter, two runs | Fails, like v2: this test also measures where each run placed its probes | Fails |
| Camera walk with the lag (<= 0.5 % > 10 %) | **Passes on all three** (0.02-0.12 %) | **Passes on all three** (0.03-0.49 %) |
| Cost: Balanced <= v2 (this round's target) | - | **Met on all six** (6.8-10.0 ms against 8.1-21.9) |
| Cost: Balanced fits the 3060-class target (whole mod 5-6 ms) | - | Fails: 6.8-10 ms for the GI alone. ESTIMATE with DLSS Quality: about 5-7 ms |
| Cut, leak, light-change lag | Still not in the harness | Still not in the harness |

### What it means

- **Round 3 now does what the redesign set out to do on every scene:**
  - accuracy at or above v2's everywhere: the night fire scene 83 against 70 %, cloudy 96 against 81 %;
  - the shed's colour right (r/g 1.29 against 1.30);
  - standing still and walking 10-100x steadier than v2;
  - at Balanced, cheaper than v2 on all six scenes.
- **What was wrong in rounds 1-3 was partly the yardstick and partly one bug.**
  - The yardstick: the truth read 6-30 % of the pixels dark where they sit under a surface the rays see.
  - The bug: a grey 0.3 albedo frozen into ray-made surface cells.
- **Left:**
  - DLAA-style jitter is still above its 0.5 % gate at 3 % (1-4 %), though far below v2. What remains is the contact pass on
    pixels whose depth neighbours change under the slide.
  - The level gate misses by 0.03-0.06 on two scenes.
  - Balanced at night stands still at 0.31-0.37 %.
  - The whole-mod budget needs DLSS or more cuts.
  - Characters must take the volume in game (not testable offline).
  - The cut, leak and light-change tests are still missing.

Images (gitignored game frames) in `captures/results/rt/`:

- `rtgi3_<snapshot>_lit.jpg` / `_light.jpg`: truth (corrected) / v2 / round 1 / round 2 / round 3.
- `rtgi3_<snapshot>_walk.gif`: v2 | round 2 | round 3 with the lag, for the shed, the canyon and the fire scene.

### Next (the human decides)

1. **In game, step V3-2 (recommended now).**
   - Round 3 at Balanced, behind NOW TESTING, off by default.
   - The contact pass and the resolve go to D3D11 (current frame); the probes and the volume stay on the D3D12 side.
   - Character pixels take the volume and the contact pass.
   - The human A/B in the scenes of 5.2 is the test the offline walk cannot do: fast turns, moving characters, cuts,
     interiors.
2. **One more offline round first:** the cut, leak and light-change tests in the harness; the jitter left in the contact pass;
   the level on the shed and the fire scene.

## 11. V3-2 in game: round 3 at Balanced, off by default (2026-10-23)

Human: "Build the in-game prototype of round 3 (V3-2) at Balanced: behind NOW TESTING, off by default, character pixels on the
volume + contact pass, so I can A/B it against v2." Built and deployed; nobody has seen it in game yet. ADR-0058 amendment 6;
test card `tests/human/rtgi3_v3_2_ab_card.md`.

### What runs where (V3-2a)

| Part | Where | Notes |
|---|---|---|
| Surface memory, light volume, surface probes | D3D12, the ray pass (`src/plugin/mgsvcs_rtgi3.h`), right after rt_vis_cs | The harness's passes, order and Balanced constants; the volume's CPU schedule ported as is |
| Contact pass, its smoothing and local means, the resolve | D3D12, same submission, on the ray frame (2-3 frames late) | The design put these on the current frame in D3D11: that is step V3-2b |
| The result into the screen | Unchanged: rt_resolve reprojects the ray output (3 x 3 position match) as it does v2's | Rtgi3Resolve3 (g_flags bit 26) writes the GI half of the ray output in v2's layout |
| Inputs | RTGI v2's: the albedo / direct texture (rt_rad_cs u1), the sky SH (extra row 8-17) | They run while either version is on (`rtgi_gi_live` in `mgsvcs_rtgi2.h`); v2's own passes skip themselves while v3 runs |

The packed layout: bent normal = the shading normal; visibility = the rays' sky share (probes: record [4].w; volume: E_full.w),
times the contact pass's open ratio, and lowered where needed so that visibility x the sky SH at that normal stays within E;
bounce H = E minus that; rt_vis_cs's sun visibility kept; visibility -1 where nothing holds the pixel (the resolve's hole fill
takes it). The D3D11 resolve computes H + vis x its own sky at the bent normal, which is E again: the sky SH is the resolve's
own sky projected one frame earlier.

### What is new in the shaders

- `rtgi3_cs.hlsl`:
  - The exposure-free scale comes from Fox's exposure (extra row 18) when the parameter is 0 (`Rtgi3Expo`): 8e-5 / exposure.
    Offline it stays 1.
  - u13: the ray output.
  - g_flags bit 26 (game output), bit 27 (moving objects on the volume).
  - `PObject` (t4 w).
  - A count of object pixels (stats [26]).
  - b1 `g_epoch`, mixed into `S3Key` and `PKey`.
- `rt_rad_cs.hlsl`: t5 = Fox's object velocity (DLAA's velocity map, `g_dlaaVelSrv`); w = 1 where any of the 2 x 2 full-res
  pixels has r > 0.5 (cb b12.w).
- `rtgi3_sprobe.hlsli`: `PSample.sky`, the probes' sky share.
- The harness: root signature u13; `MGSVCS_G3_GAMEOUT` (writes the packed output as `ig_<tag>_{a,b}.bin`) and
  `MGSVCS_G3_OBJTEST` (every pixel marked as a moving object). `tools/rtgi3_compare.py` versions r3g and r3o.

### Checked offline (Balanced, corrected truth)

| Snapshot | round 3 | round 3, in-game output (v2's layout, v2's conversion) | every pixel on the moving-object path |
|---|---|---|---|
| shed | 97 / 84 % / 1.04, 6.9 ms | **97 / 84 % / 1.04**, 7.1 ms | 59 / 46 % / 1.10, 5.5 ms |
| river canyon | 99 / 99 % / 0.99, 9.6 ms | **99 / 99 % / 0.99**, 9.6 ms | 88 / 87 % / 1.09, 6.3 ms |

(placed / creases placed / level)

- Before the change, the same shed run read 97 / 84 % / 1.04, 6.94 ms: nothing changed offline.
- The game's output path scores as round 3 does (VERIFIED offline).
- The moving-object path (the Balanced volume + the contact pass's local detail) is much coarser than the probes and about
  10 % bright. In game it is meant for characters only, a few % of the pixels, but the velocity map also marks wind-swayed
  trees (HYPOTHESIS: those then read a little bright too). If it shows on Snake, the candidate is round 1's per-pixel near rays
  (Rtgi3Near, round 1's resolve) on those pixels only.

### Other in-game details

- **Buffers:** ~300 MB of video memory at 2560 x 1440. They are made the first time the switch is on (one hitch: buffers
  plus 13 pipelines), then kept.
- **Box centres:** the volume's boxes follow the camera of the last pass read back (extra row 6 + E). Until then they use E,
  the eye snapped to 8 m.
- **Back on after a long time off:** after more than 600 passes off, the epoch changes, so the surface memory and the probes
  start empty. The volume keeps its probes and corrects them through its change detection.
- **Shadow casters:** the same rules as v2: no character shadows in the rays, leaf share `rtgi2_leaf`, `rt_leaf_fixed`,
  `rtgi2_strict`, and `rtgi2_lamps` for unseen surfaces.
- **GPU time:** v3 has its own timestamps, shown in the status line. The ray pass's total is in "Ray tracing: ... rays+denoise"
  (Developer tools > Lighting model) for the like-for-like comparison with v2.

### Next

1. The human A/B (the card).
2. Then, by what it shows:
   - V3-2b: the contact pass and the resolve on the current frame in D3D11. The probes must then be readable from D3D11: a
     shared heap, or a per-frame copy of the probes the screen needs.
   - A better path for moving characters.
   - Or Balanced's still-view misses at night (offline 0.31-0.37 %).
