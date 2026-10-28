# One screen-space shadow system: contact, mid, far sun and lamps (ADR-0061, proposed 2026-10-23)

Human, 2026-10-23, after every ray-traced feature was archived (ADR-0060): "let's suggest only other features to improve the
lighting, like improving contact shadows, lights that don't produce shadows, distant shadows if possible with screen space",
then "Do it" to writing this design before any code. Nothing here is built.

## 1. Where shadows come from today (no ray tracing)

| Light | Near (0 - ~50 m) | Mid (~50 - 150 m) | Far (past the game's maps) |
|---|---|---|---|
| Sun, objects | The game's 4 cascades with our soft filter (`sun_light_ps.hlsl` SoftSunShadow); contact shadows (Bend) on top | The game's cascades. They end ~97 m (FINDINGS), ~150 m with `[sun_shadow] range_mult = 1.5` (ADR-0056 N1, on in the human's install since 2026-10-23) | **Nothing.** Fox's distant pass has its shadow fixed at 1 (VERIFIED); R2a's rays are archived |
| Sun, terrain | T1 height-map shadows (ADR-0056, world-anchored, every distance) | T1 | T1 |
| Lamps with a game shadow map (`SSLighting2_Point_ps`, `_Spot_ps`) | The game's own | - | - |
| Lamps without one (`..._NoShadow`, the flashlight) | `local_light_ps.hlsl`: a 32-step march through the depth buffer toward the lamp's centre, at most 1 m (`[local_light_shadows]`), inside the lamp's own draw. On in the human's install since 2026-10-23 | - | - |

Contact shadows today (`bend_setup_cs` + `bend_sss_cs` + `contact_shadows_ps`, ADR-0027; working in game since 2026-10-04,
FINDINGS):

- Bend Studio's screen-space shadow method (Apache-2.0, ported to SM5).
- The sun only; a full-resolution mask from 60 samples along the sun's direction on screen.
- It fades out from 30 to 50 m.
- The mask multiplies the sun light; foliage receives it lighter (translucency).

## 2. The gaps

1. **Distant object shadows:** past the game's maps, no tree, rock or building casts a sun shadow (terrain does, through T1).
2. **Lamp shadows stay short:**
   - The lamps' march reaches 1 m from each surface, with fixed steps.
   - A chair 2 m from a lantern casts nothing on the floor behind it.
3. **Contact shadows have a fixed length on screen:**
   - 60 pixels is metres up close and centimetres at 40 m, so small things at 30-100 m (rocks, fences, crates) lose their
     shadows where the game's map texels are already coarse.
   - The sun only (lamps get the shorter march above).
4. **The masks multiply.** A penumbra of the map times the contact shadow of the same caster is darker than either source;
   the minimum would be right (HYPOTHESIS: small).

## 3. The design: one screen-space shadow core, several jobs

Every screen-space shadow in the mod goes through one core, Bend's wavefront march (`bend_sss_gpu.hlsli`). It is already ported
and verified in game, and it works for any light: the sun, the moon, a lamp in front of or behind the camera. Each job is one
light with its own settings:

| Job | Light | Where it counts | Depth it reads | Reach | Output |
|---|---|---|---|---|---|
| Contact (today's) | sun / moon | 0 - ~50 m | full resolution | 60 px | full-res mask (as today) |
| Mid | sun / moon | ~30 - 150 m, small casters the map is too coarse for | half resolution | 60 samples = 120 px | half-res mask |
| Far | sun / moon | past the game's map fade, and the whole distant pass | quarter resolution | 64-96 samples = 256-384 px | quarter-res mask |
| Lamp | up to 4 lamps without a game shadow map (the nearest / brightest on screen) | inside each lamp's radius | full resolution | 60 px | one channel each of a 4-channel mask |

How the answers combine (one rule for every light):

- **Per light, the darkest wins:** visibility = the minimum of the sources that see the same casters. The map and the
  contact / mid / far masks all see objects, so a tree is never counted twice. T1 sees terrain only, which the maps never hold
  (VERIFIED: the game's terrain shadow draws write 0 texels), so T1 multiplies.
- **Far:** it enters the sun pass through the slot R2a used (`FarSunVis`): where the game fades its maps out, it fades to the
  far mask instead of to lit, in the near pass and the distant pass.
- **Contact and mid** take the minimum with the map instead of multiplying it (gap 4).
- **One lookup:** `sunvis.hlsli` gains the screen term, so the sun pass and the water read the same answer. Lamps read their
  channel in `local_light_ps.hlsl`; the lamps beyond the first four keep today's short march.

Why it should be stable (the lesson of the ray-traced work):

- **The current frame only:** no 2-3 frame lag, no reprojection, no history to smear or ghost.
- **No dice:** the march is deterministic. Its answer depends on the depth buffer alone, not on triangle lists, draw order,
  culling or level of detail, which made the rays flicker.
- **What can still move:**
  - DLAA's sub-pixel jitter shifts the depth by a fraction of a pixel each frame. DLAA's own history averages that, as it
    already does for today's contact shadows.
  - The gate measures it: the jitter slide of the RTGI rounds, and the flicker meter in game.

The honest limits:

- **Only what is on screen can cast:**
  - A tree just outside the picture throws no shadow into it.
  - A shadow can shrink as its caster slides off the screen edge. The far job fades out near the edge the sun direction
    points to, and T1 plus the game's maps keep the important shadows.
- **The depth buffer holds only front surfaces,** so a thin pole and a thick wall look alike:
  - The thickness test grows with distance.
  - It is set per material from the G-buffer's material index (VERIFIED classes: ground 19 / 20, grass 43, soldiers
    100-164).
  - Grass then casts light, soft shade and rocks solid shade.
- **Lamps:** a wall between a lamp and a room, seen only from its back, still leaks; screen space cannot know it is there.
  Shadow maps for the few most important lamps (job L-SM in section 4) fix that, at a cost.

## 4. Steps (each behind NOW TESTING, off by default, A/B one at a time, in the safe-defaults reset)

0. **X0, offline first (no game change):**
   - Run the Bend core on the scored snapshots, on their own depth: the frame's textures are in `ref_snap_*_fox` (LIKELY the
     full-resolution depth among them; X0 checks first).
   - Score the far and mid jobs' sun visibility against the path-traced truth (`ref_out/vis.bin`, `tools/rt_sun_score.py`)
     per distance band. Today, with nothing past the maps, the canyon reads 72 % placed at 100-200 m; R2a's rays read 98 %.
   - Stability: the quarter-pixel jitter slide and the 1-2 cm camera shift of the RTGI rounds.
   - Cost per job, with the laptop as the measuring instrument.
   - **Gates (proposed):**
     - Placed: >= 90 % at 100-200 m on the canyon and the desert.
     - Lit-wrong: <= 3 %.
     - Jitter: <= 0.5 % of the pixels changing by > 0.25.
     - Cost: far + mid <= 0.7 ms.
     - If the far job misses badly, it stops there and the numbers are recorded.
1. **X1: far sun shadows** into `FarSunVis` (near pass fade and distant pass), with the edge fade. Human A/B: canyon walls,
   a forest edge and an outpost at 100-400 m, with turning, aiming and zooming.
2. **X2, lamp shadows by the core:**
   - The 4 lamps without a game map that cover the most screen get Bend jobs at their own draw (the hook already replaces
     their pixel shader).
   - The rest keep today's march.
   - A/B: a campfire at night, a lantern on a table, the flashlight indoors.
3. **X3, contact and mid:**
   - The mid job and the length growing with distance.
   - Thickness by material.
   - The minimum with the map instead of the product.
   - The moon's contact shadows checked at night.
   - A/B in photo mode: grass, rocks and gear at 5, 30 and 80 m.
4. **L-SM, only if X2 is not enough:** real shadow maps for 1-4 lamps (the campfire, the lamp you stand next to, the
   flashlight).
   - The mod already re-issues the game's draws with its own camera (the ray stream-out and the relief road mask use it).
   - Drawn from the lamp into a small cube or spot map, cached while nothing moves.
   - More work and more GPU time; decided after X2's A/B.

Order: X0 before anything in game. X1 next, the biggest visible gap and the human's "distant shadows". Then X2 and X3 by what
the human sees after the two switches turned on today (lamp shadows, the 1.5 x range).

## 5. Cost (to be measured; nothing assumed)

- Today's contact job: one full-res march with 8 indirect dispatches. Bend quotes well under a millisecond at 1080p on
  console hardware (HYPOTHESIS for this game: X0 measures it).
- Mid and far run at a quarter and a sixteenth of the pixels.
- Each lamp job costs about one contact job, which is why there are four of them at most.
- Proposed whole-system budget for the A/B builds: <= 2 ms at 2560 x 1440 on the laptop. The cost gates per preset come
  later (visuals first; the laptop is only the instrument).

## 6. What it does not do

- **Off-screen casters:** they stay the job of the game's maps, T1 and, for lamps, L-SM.
- **Hardware ray tracing:** none (ADR-0060).
- **Shade, bounce and reflections:** none of those. The screen-space GI check against the truth and ADR-0057 are separate
  threads.

## 7. X0 results (offline, 2026-10-23): the far and mid jobs miss their gates

Human: "Approved. Start X0: the offline check of the far and mid shadow jobs against the reference, before anything in game."

### How it was measured

- **The emulator:** `tests/emu/sss_emu.cpp` (built by `tests/emu/run_sss_emu.bat`) runs the plugin's own Bend shaders, from
  `dist/mgsvcs_shaders`, compiled with the plugin's macros.
  - It runs them on each snapshot's own full-resolution depth (`_fox/tex_<n>.bin`, the combine's `inDepth`) and on the sun
    draw's own `cPSScene` / `cPSLight`, dispatched as `cs_run_bend` does.
  - A job may first reduce the depth to half or quarter resolution (point at the block centre, or the nearest surface).
- **The scorer:** `tools/sss_score.py` maps each mask onto the truth's half-res grid (pixel = full-res (2x+1, 2y+1)).
  - The estimate is min(today, mask), the job faded in from its start distance.
  - It is scored against the path-traced sun visibility with `tools/rt_sun_score.py`'s rules (placed = within 0.25,
    lit-wrong, dark-wrong).
  - Stability: each job is rerun with the depth moved by one full-res pixel (x, then y), and the scorer counts the pixels in
    the job's range whose estimate changes by > 0.25.
  - Every mask lives in memory; the emulator's files are removed.
- **Which snapshots count:**
  - Only the canyon (sun 29 deg, behind the camera) and the desert (sun 49 deg) can be scored for sun shadows, as for R2a.
  - At dusk, in overcast and at night the "today" baseline (direct light / N.L) does not hold.
  - The shed has nothing past 3 m.
- **Terrain:** in these frames the far shadows are cast by rock models, not terrain (the R2a terrain test). T1 would add
  nothing, so "today" is the fair baseline.

### Results (placed / lit-wrong / dark-wrong %, 100-200 m | 200 m +; GPU ms on the RTX 4060 Laptop, 2560 x 1440)

| Estimate | Canyon | Desert | GPU | 1-px move (x / y), canyon; desert |
|---|---|---|---|---|
| today | 72 / 27.6 / 0.0 \| 84 / 16.1 / 0.0 | 94 / 3.6 / 0.1 \| 96 / 3.6 / 0.0 | - | - |
| far, quarter res, 64 | 80 / 11.0 / 3.1 \| 91 / 3.1 / 2.5 | 95 / 1.4 / 1.1 \| 97 / 1.2 / 0.5 | 0.05 | 6.78 / 6.86 %; 2.52 / 2.40 % |
| far, half res, 120, nearest | 82 / 9.5 / 4.0 \| 92 / 2.3 / 3.3 | 95 / 1.1 / 1.5 \| 98 / 0.8 / 0.6 | 0.22 | 4.32 / 3.91 %; 1.85 / 1.73 % |
| far, full res, 60 | 80 / 12.8 / 3.6 \| 89 / 6.1 / 2.9 | 95 / 1.1 / 1.5 \| 98 / 0.6 / 0.8 | 0.40 | 1.04 / 0.05 %; 0.00 / 0.36 % |
| **far, full res, 120** | **82 / 10.2 / 3.8 \| 91 / 3.2 / 3.5** | 95 / 0.7 / 1.6 \| 98 / 0.5 / 0.8 | **0.73** | **1.09 / 0.06 %**; 0.00 / 0.37 % |
| far, full res, 240 | 83 / 8.5 / 4.1 \| 92 / 2.0 / 3.5 | 95 / 0.7 / 1.6 \| 98 / 0.5 / 0.8 | 1.38 | 1.11 / 0.05 %; 0.00 / 0.37 % |
| far, full res, 120, thickness 2 % | 80 / 9.1 / 4.9 \| 90 / 3.4 / 3.2 | 94 / 1.2 / 2.0 \| 98 / 0.4 / 1.0 | 0.72 | 0.58 / 0.03 %; 0.00 / 0.21 % |
| for scale: R2a's rays (archived) | 98 / 0.1 / 0.6 \| 99 / 0.1 / 0.2 | 98 / 0.1 / 0.5 \| 100 / 0.0 / 0.1 | - | - |

- **Thickness** (0.5-5 %), **reach** (60-240 samples) and **depth reduction** (point or nearest) all land at 79-83 % on the
  canyon at 100-200 m.
- **Mid job** (half res from 30 m): worse than today at 50-100 m on both (canyon 89 -> 87 %, dark-wrong 0.6 -> 4.8 %;
  desert dark-wrong 0.2 -> 4.9 %). False shadows where the game's maps are already right.
- **Today's contact job under the same 1-pixel move:** 0.0-0.6 % of the pixels as shown, 0.0-2.2 % in the raw mask. The
  full-resolution core is stable; the flicker of the cheap jobs comes from reading a reduced depth.

### Why the canyon stops at ~82 % (VERIFIED with the ray harness as a measuring tool)

The archived ray pass (`tests/rt/rtgi2_ingame.exe`, 4 sun rays) was traced against three caster sets:

- every triangle of the frame: 98 %;
- only those in front of the camera: 98 %;
- only those inside the picture: still 98 % at 100-200 m.

So the missing far shadows are cast by things in the picture. The depth image holds only their front surface, and the march
cannot see the rest: the hidden parts of rocks and ledges, and what lies past the screen edge along the line to the sun. No
setting of the method closes that.

Images (gitignored): `captures/results/sss/x0_{canyon,desert}_far.png`: the frame, the truth, today, today + the full-res far
job, plus `_far_errors.png` (past 100 m: red = lit where the truth is dark, blue = the reverse).

### Against the gates of section 4

| Gate | Far, full res 120 | Far, reduced depth | Mid |
|---|---|---|---|
| >= 90 % placed at 100-200 m (canyon, desert) | **misses** on the canyon (82); desert passes (95, but today has 94) | misses (80-82) | misses (worse than today at 50-100 m) |
| lit-wrong <= 3 % | **misses** on the canyon (10.2); desert 0.7 | misses (9.5-11) | - |
| 1-px move <= 0.5 % | misses narrowly on the canyon (1.09 %; 0.58 % with 2 % thickness); desert passes | **fails** (1.7-6.9 %) | fails (3.3-5.4 %) |
| far + mid <= 0.7 ms | at the limit (0.73) | passes (0.05-0.22) | 0.13 |

**Verdict:** by the rule of section 4 ("if the far job misses badly, it stops there"), the far and mid jobs stop here.

- What the far job would still give: on the canyon, most of the missing far shadows appear (lit-wrong 27.6 -> 10 % at
  100-200 m, 16 -> 3 % past 200 m). That comes at ~4 % new false shadows, about 1 % of the far pixels flickering in the
  strict test, and 0.73 ms.
- That is a judgement for the human, not a gate pass.

### What this means for distant shadows without rays

- **The game's own maps, farther:** `[sun_shadow] range_mult` 1.5, on in the human's install since 2026-10-23, carries real
  shadows (off-screen casters, leaf cut-outs, characters) to ~150 m, stable. Past that, ADR-0041 / ADR-0056 N1's other half,
  a higher map resolution, could take 2x the range without softer near shadows. Not built.
- **Terrain at every distance:** T1, live.
- **The screen-space core stays the right tool near the camera:** lamps (X2) and contact (X3). There the casters are big on
  screen, and the full-res job is stable.

## 8. X2 offline (2026-10-23): the Bend core loses to the existing lamp march; nothing built

Human: "Go with X2: lamp shadows from the Bend core for the 4 most visible lamps without a game shadow map. Offline check first
where possible, then build it off by default." The offline check failed, so nothing was built.

### How it was measured

- **The truth per lamp:** `tests/ref/ref_trace.cpp` gained `REF_LAMP=i` (only lamp i of `params.txt`) and
  `REF_LAMP_NOSHADOW=1` (its light without shadow rays).
  - At spp 1 and 0 bounces, a point lamp's shadow is exact in 3-5 s.
  - Shadowed / unshadowed = that lamp's visibility per pixel.
- **Bend for a lamp:** `bend_setup_cs.hlsl` gained `BEND_POINT_LIGHT`, which projects `cPSLight[3]` (the lamp's view-space
  position) as a point. The game's build does not define it, so the game is unchanged.
  - `tests/emu/sss_emu.cpp` takes the lamp draw's `cPSLight` as its 14th argument. The light coordinate lands where the
    game's own depth decode puts the lamp: the fire at pixel (1218, 955), checked.
- **The march the game runs today** (Lamp shadows ON): `local_light_ps.hlsl` `LocalLightVisibility`, ported to numpy in
  `tools/sss_lamp_score.py` (`lls_vis`). Same steps, jitter, body radius, bias and thickness, on Fox's full-res depth and the
  shading normals.
- **The scorers:**
  - `tools/sss_lamp_score.py <snapshot> <lamp> <draw>`: one lamp, by distance from it.
  - `tools/sss_lamp_batch.py`: every lamp, weighted by its light; pixels 0.5 m or more from the lamp, since closer ones see
    the lamp's own housing, which the truth's shadow ray skips by 25 cm and the march by its body radius.
- **Data:**
  - Only the fire-and-lamp night snapshot has lamps the reference traced: a fire barrel 5.3 m away, a soldier's hand lamp at
    17 m, a floodlight at 26 m.
  - The dusk snapshot's 36 lamp draws are an outpost ~570 m away, and the reference kept only nearby lamps. The cloudy
    snapshot's do not match its lamp list.

### Results (share of each lamp's light: placed within 0.25 / shadowed by mistake / lit by mistake)

| Method | Hand lamp, 17 m (64 % truly shadowed) | Fire barrel, 5.3 m (37 %) | Floodlight, 26 m (5 %) | All three, by light |
|---|---|---|---|---|
| No shadow (Lamp shadows OFF) | 43 / 0.0 / 57.0 | 57 / 0.0 / 43.3 | 97 / 0.0 / 3.2 | 63 / 0.0 / 37.3 |
| Lamp march 1 m / 0.35 m / 32 steps (today, ON) | 50 / 11.1 / 37.0 | 53 / 7.7 / 36.6 | 84 / 11.5 / 2.8 | 58 / 8.5 / 31.1 |
| Lamp march 3 m / 0.35 m / 48 | 59 / 13.6 / 22.2 | 56 / 7.6 / 33.0 | 84 / 11.7 / 2.8 | 61 / 8.6 / 27.6 |
| **Lamp march 3 m / 0.6 m / 48** | **66 / 14.5 / 15.6** | 57 / 9.2 / 30.3 | 83 / 13.0 / 2.6 | **62 / 10.0 / 25.1** |
| Lamp march 6 m / 0.6 m / 48 | 67 / 14.7 / 14.5 | 57 / 9.2 / 30.3 | 83 / 12.7 / 2.7 | 62 / 10.0 / 25.1 |
| Bend core, 60 samples | 48 / 12.4 / 37.9 | 53 / 6.4 / 37.4 | 79 / 15.1 / 2.7 | 57 / 8.1 / 31.7 |
| Bend core, 120 samples | 51 / 12.8 / 33.7 | 52 / 7.6 / 37.1 | 79 / 15.5 / 2.7 | 56 / 9.1 / 31.3 |

- **Bend is behind the march the game already has, on every lamp.**
  - Its thickness is relative to the distance (0.5 % = 2.5 cm at 5 m), so the barrel's rim, the crate and the stones
    look paper-thin and rays pass behind them.
  - Its lamp has no body, so the lamp's own housing shadows the pixels round it. Within 1 m of the hand lamp both methods
    darken 64 % of the pixels the truth has lit; the march too (HYPOTHESIS: the hand lamp's housing is bigger than its
    0.3 m body).
  - 1-pixel move: 0.5 / 0.2 % (stable, as for the sun). Cost: 0.42 ms per lamp at 2560 x 1440 for the full screen.
- **The march with a longer reach and a thicker blocker** is the best of all on the one lamp with real shadows to find (the
  hand lamp: 43 -> 66 % of its light placed, lit-by-mistake 57 -> 16 %).
  - Every method adds 11-15 % false shadows on the floodlight (5 % truly shadowed), so overall the methods trade wrong light
    for wrong shade (62 % against no shadow's 63 %).
- **The fire barrel:** no method helps. Its truth is also doubtful: the light sits inside the barrel, so the barrel's walls
  shade the ground round it, while the game's flames rise above the rim. The march's voxel "lift" of the light was made for
  exactly this case.

Images (gitignored): `captures/results/sss/x2_hand_lamp.png`, `x2_fire_barrel_lamp.png` (the frame, the lamp's light, the
truth, the long march, Bend, no shadow).

### Verdict

- **X2 as specified stops:** the Bend core is not a better lamp shadow than the existing march. Its only advantage is cost
  (shared samples between pixels), and with at most 4 lamps that is not the problem.
- **What the numbers support instead:** the existing march with a longer reach and a thicker blocker.
  - Today's menu sliders already allow it (Developer tools > Lantern and lamp shadows > Advanced: Longest shadow 3 m,
    Thickest blocker 0.6 m, Steps 48). It needs no code, only a test in game.
  - Caveats: three lamps, one of them with real shadows to find; the false shadows on the floodlight; the GPU cost of 48
    steps over a 3 m reach is unmeasured.

## 9. X1 in game anyway (2026-10-23): off by default, for the human's judgement

Human: "Yes, build the screen-space far sun shadows (full res, 120 samples, from 80 m) as an off-by-default NOW TESTING switch
so I can judge them in game." Built and deployed (ADR-0061 amendment 3, card `tests/human/ssfar_x1_card.md`).

- **How it runs:** `src/plugin/mgsvcs_ssfar.h` runs the Bend pass at 120 samples once per near sun draw into its own mask.
  `sun_light_ps.hlsl` `SsFarVis` takes min(shadow, lerp(1, mask, saturate((distance - 80) / 40))) in the near and the distant
  copy, before the weather fade, the X0 estimate exactly.
- **Settings:** `[sun_shadow] screen_far*`; menu: NOW TESTING, first item.
- **Expect what X0 measured:**
  - Most missing far shadows appear (canyon lit-wrong at 100-200 m 27.6 -> 10 %).
  - About 4 % new false shadows; ~1 % of the far pixels changing in the strict 1-pixel test.
  - Casters lost at the screen edge; ~0.7 ms.
