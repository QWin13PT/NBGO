# In-game strand hair: plan (proposed 2026-10-15, not approved yet)

Side project "Snake's hair". Why strands: Snake's hair + beard are 1,146 triangles with one 512x1024 texture
(`analysis/materials.md` "Hair asset budget"); shading changes on that content stay subtle (ADR-0049 amendment, hair lab).
The offline strand prototype (`tests/hair_strands.py`, images in `captures/results/hair_lab/strands_polished.png`) rebuilds
the hair as ~75k real strands from the game's own cards and texture and is clearly better in both a side and a back light
(fine strands, strand-level shine, a glowing outline when backlit, a smooth beard instead of dotted edges).

## Update 2026-10-15: groom instead of strands copied from the cards

Human: strands from the cards still look hard ("shell"), asked for UE5-style grooms. `tests/hair_groom.py` grows the hair
instead: roots on the skin, strands along a 3D flow field taken from the cards and texture, inside a volume round them, outside
the head, per hair type (scalp long and tousled, beard short and stiff), clumped. Images `captures/results/hair_lab/
compare_side_groom2.png`, `compare_back_groom2.png`. For the game version this changes only H0 (the bake): it grows the groom
once at load instead of lifting painted strands, and it needs a per-asset hair-type map (scalp / beard / sideburn) drawn once
as our own data (the prototype reads the types from this frame's pixel regions). ~29k strands, mean 28 mm: cheaper than the
benchmarked 75k-strand set. Binding: roots to the card / head triangles as in H1.

## In game (2026-10-16, human: "go, do the in-game version"): ADR-0052, deployed ~18:35, untested

Recon (bike_turn): the combine (b94d5406d4afc98b) also fogs and tonemaps (8-bit out); its inputs t8 albedo, t9 diffuse light,
t10 specular light (= the sun pass's RT0 / RT1, R16G16B16A16), t11 depth. So the strands go INTO Fox's light buffers right
before the combine (ps_compose) - no change to the lighting session's combine copy. `mgsvcs_hairgroom.h` rewritten:
characters keyed by their hair texture (t0), draws learnt over 3 frames, own stream-out region (4 x 4096 triangles), bake per
character (painted-length types; Snake's known meshes keep their tables), relearn on a new draw; LINES / LINES ONLY at the
blit as before; STRANDS (mode 3): cards out of the G-buffer, `hair_strands_before_draw` (core HookDraw, after
gi_note_sun_draw) copies the light before the sun + the sun's cb ranges at Fox's first sun draw, and at the combine runs
points / deep opacity / strands / skin opacity per character, then ps_compose into Fox's Ld / Ls. Shader changes: SO region
base (g_n.w / g_hg.z), sun from the copies (b10 / b11, g_k4.w), cs_skin adds up, vs_full + ps_compose, point word masked in
cs_place. Offline: `hair_strands_emu` runs ps_compose on materials-frame2406 (`_compose.png`; the difference to the lab
composite is the fitted tone curve's baseline, not the compose). Not in game yet: sculpted hair (detector also fires on
Snake's stubble and on clothes drawn with the skin shader: bike_turn textures, `skin_hair_maps_bike.png`), LOD.

Human tests 2026-10-17: (1) outdoors (Afghanistan): strands drawn, but the hair read blond and the scalp showed ->
`[hair] strand_undercoat = 1` (the game's cards stay drawn under the strands; depth tolerance 2 cm; TT gated by the root's
sun). (2) in the helicopter: OFF and STRANDS looked the same. Log: "lit strand shaders ready" but never "lit strands
drawn", status "in view" - the ACC frame has **no Fox sun pass**, and the strands waited for it (with the undercoat the
cards stay, so it looked exactly like OFF). Fix: in a frame without a sun pass the combine's own t9 / t10 are the light
inputs and targets (`hs_light_at_combine`), all of t9 is the strands' ambient (lamps included), g_k4.w = 0 = no sun.
Log line "a frame without Fox's sun pass". Deployed 2026-10-17, untested.

**ARCHIVED 2026-10-17** (human: "that's not working properly. Let's archive everything hair related and commit for now"; ADR-0052 amendment 2): `[hair] enable = 0`, end-user HAIR rows gone, everything in developer tools > Hair (archived). To pick it up again: set enable = 1, restart, test outdoors in sun first (the no-sun fallback is untested), then the open list above (colour, scalp, sculpted hair, LOD).

## Sculpted hair (2026-10-16, human: "go, do the sculpted hair next")

Ocelot's hairstyle is part of his head mesh (skin shader, FINDINGS). Offline, character-independent:
- **Where the hair is:** `hg_surface_hair_map` (bake header) on the head's colour texture: fine detail (luminance minus a
  2-texel blur), its structure-tensor coherence (sigma 5) x detail energy x colour distance from the skin's (the median
  colour of detailed but not stroke-like texels), blurred, > 0.18; at quarter resolution: opening (thin outlines go),
  connected areas larger than 0.4 % of the texture and 15 % of the largest, closing. Ocelot: 21.7 % of the texture (crown +
  both sides; face, lips, ears, island borders out). Prototype: scratchpad `hair_mask_proto2.py`.
- **Strands:** `hg_bake(..., strokes)` with HgParams surface = 1 on the head mesh (export kind `_head`, any post-VS layout:
  the emulator reads it from the export's description): roots on the surface well inside the hair (blurred mask >= 0.95),
  every strand traces the painted strokes across the surface at its own height (0 .. 2.5 mm) and ends at 55-100 % of
  where they end; locks / bundles as on cards; no root-plane clamp (a head curves away). The game's hair shell stays drawn
  under the strands. Ocelot: 1049 head triangles, ~40k surface strands + 60k from his loose-strand cards, bake 3 s.
- **Shader:** g_strand.w bit 2 = sculpted (colour from the head texture at mip 3: its painted shading / grooves averaged
  out; no shift / shine maps), lock bits 3-31. Surface strands add only 10 % to the deep opacity map (the game already
  shadows the shell; their dense 2.5 mm layer otherwise blacked everything out). **All strands now take their ambient and
  "sun on the skin" from the pixel under their root** (vs_strand, frame without the cards), not from the pixel behind
  them: strands past the head's outline were lit by the sky's empty light buffer (dark outlines; also in the lab).
- Diagnostics: shader debug terms 6 (strand colour), 7 (self-shadow), 8 (macro gate / root sun); scratchpad
  `debug_inputs.py` renders them.
- Result `strands_dof_cut_frame6131_game_gpu_surf3.png`: swept-back strands with locks over his whole hair, hair-area
  luminance game 0.516 / ours 0.494. Open: the crown reads a little flat and bright (backlit glow on the weakly shadowed
  surface layer), the top outline sits a little high (2.5 mm lift + lock tips). Cost at 2560x1440, ~100k strands: 9.5 ms
  (GPU) - LOD needed before the game.

## Brightness calibration (2026-10-16, human: "yes")

`hair_strands_gpu_check.py --terms` renders each light term alone (`hair_strands.hlsl` g_k4.y) and compares its mean
lit luminance over the head with the game's own lighting at the same pixels (albedo x diffuse light + specular light);
`_terms.png` = heat maps. Ocelot, real sun high behind him, before: game 0.306 (diffuse 0.296 + specular 0.010); strands
0.522 = ambient 0.168 + sun diffuse 0.037 + shine 0.010 + **light through (TT) 0.263** + multiple scattering 0.044.
Fixes, all character-independent:
1. **TT** = Marschner's lobe (longitudinal Gaussian about the mirrored cone, shift +0.04 rad, width 0.12 rad; azimuthal
   Gaussian about straight ahead, 0.45 rad) instead of the lab's back^6: 0.263 -> 0.152, now on the crown and the outline
   (the backlit rim) instead of the whole head. Snake back light (lab): hair-area luminance 0.159 -> 0.132 (game 0.107).
2. **Shine mask** relative to the character's own texture mean (measured: Snake 0.12, Ocelot 0.649) instead of Snake's
   constant (Ocelot's shine would have been doubled and clamped).
3. **Test tool:** the light -> screen curve is fitted on lit surfaces only (`tone_curve_surfaces`): sky and unlit pixels
   (bright on screen, ~no light in the buffers) made the first Ocelot runs map the strands to white.
Result: Ocelot hair-area luminance game 0.516 / strands 0.516 (`strands_dof_cut_frame6131_game_gpu_cal1.png`), Snake side
0.234 / 0.234. Strands remain ~35 % above the game in light units on Ocelot (TT rim + ambient), visually in range.

## Groom v3 (2026-10-16): guides trace the painted strokes; Ocelot (other characters)

Human: "go" (step 1) + "check the Ocelot cutscene capture (hair in sunlight)".
- **Traced guides** (HgParams traceGuides = 1, default): each lock guide follows the painted stroke under its root across its
  own card (cards = triangles joined by shared corners; uv -> triangle lookup per card, half-texel steps, stops where the paint
  fades or the stroke leaves the card), at its own height over the card (lockLiftMin..Max, -1..+3 mm, reached within 6 mm
  of the root), then grows on along the flow; followers inherit the curve through the lock pull. Sine waves now off by
  default (waveAmp = 0). Snake: median strand bend 2.7 -> 3.5 mm; behind the ear the locks now curve out and kink like
  the game's (`geom_back_locks2_trace.png`), top keeps the locks. Nothing Snake-specific in it.
- **Tools generalised:** `hair_strands_emu` takes any frame size (`size`), any number of hair draws, and uses Snake's
  texture type map only on request (`typemap`; otherwise unknown meshes get types from painted length);
  `hair_strands_gpu_check.py --capture --eids --crop --zoom --light game --sun dx,dy,dz,r,g,b`.
- **Ocelot (`dof_cut_frame6131`, real sun):** exports `hair_dof_cut_frame6131_fox` / `_bald` (hair EIDs 5348,5378, sun 21728,
  combine 21813, final 24173). Run: `--capture dof_cut_frame6131 --eids 5348,5378 --light game
  --sun=-0.04254,0.594141,0.803235,2.426974,2.104624,1.549403 --crop 640,30,1480,760 --zoom 120,30,660,300 --zoom-scale 2`.
  Result: strands grow from his loose-strand cards only and read as white streaks over his hair (hair-area luminance game
  0.52, ours 0.74: the lab's backlight terms overshoot in a real sun). **His hairstyle is sculpted into the head mesh
  (skin shader, FINDINGS)**: hiding the hair shader leaves it. Next decisions: (a) characters with sculpted hair need the
  head mesh's hair region as a root surface (and its painted direction), or the strands stay an overlay of loose strands
  there; (b) calibrate the strand shading to the game's own hair brightness under the real sun (energy of R / TRT / TT).

## Groom v2 (2026-10-16): locks; next = take the hairstyle from the game's own data

Human on the phase 2 images: "lighting looks better, but the hair lines / geometry doesn't". Close-ups: the first groom is
an even fuzz of thin crossing lines (no locks: its "clumps" only copied a guide's shape; every strand wandered on its own),
straight where the game paints waves, beard OK. Built in `mgsvcs_hairgroom_bake.h` (HgParams lockRadius > 0; the first
groom stays behind lockRadius = 0): lock guides picked by dart throwing over the roots (5 mm), bundles inside them (1.5 mm),
only guides wander (guideTousle 0.12, may run 3 mm past the volume), followers follow their guide's path (85 %) and close in
toward the tip, end within 75-100 % of the guide (no spikes past a guide that stopped early), points stored 2 mm apart
(up to 32); shader: per-lock shade / shine tilt, strands taper to 35 % at the tip. Result (`strands_side_gpu_locks2.png`):
real locks with shine bands on top; behind the ear still thinner and straighter than the game's wavy locks.
Waves: a common sine per lock is in the data (measured: median bend 2.9 -> 5.5 mm at 6 mm) but reads as frizz, not as the
game's clean waves; neighbouring locks with random phases blur out. Dead end for an artist's hairstyle.
**Human, 2026-10-16:** the same hair shaders should later go to other characters, so the groom must adapt to the hairstyles
that already exist (procedural from each character's own cards and texture), not Snake-specific tuning. Consequences:
waves and locks from the painted texture (guides that keep tracking the painted strand in texture space while they grow,
lock membership from the painted lock regions), hair types without per-mesh tables (painted length + distance to the
skin), any character's hair draws found by the hair shader and baked once per mesh signature.

## Phase 2 status (2026-10-16): shaders built, verified offline (not in the plugin yet)

Human: "do it offline". `src/shaders/custom/hair_strands.hlsl` (new, all entries compile in ~0.5 s): `cs_points` (strand
points + parameter, from the streamed-out cards), `cs_bounds` / `cs_bounds_final` (the groom's extent across the sun, atomic
min / max: pixel and vertex entries in the same file cannot use groupshared), `vs_dom` + `ps_dom_first` (MIN blend) /
`ps_dom_acc` (8 slabs 1.5 ... 36 mm in two RGBA16F targets, ADD blend) = deep opacity map 512², `vs_strand` + `ps_strand`
(camera-facing ribbons >= 1.5 px with a tent profile whose integral = the hair's width, 0.18 mm default; the lab's hair
model ported line by line; premultiplied "over" blending into an HDR target; depth test against the frame without the cards,
4 mm tolerance), `cs_skin` (hair opacity toward the sun at every pixel's surface). The skin's sun term (the post-sun light
buffer minus the pre-sun one, with Fox's own shadows) stands in for an atlas lookup: the head's and the world's shadows come
for free; hair hanging free uses its card normal (as the lab).
Offline check `python tests/hair_strands_gpu_check.py [--light side|back]` (emulator `tests/emu/hair_strands_emu.cpp`):
GPU points within 2.4e-7 m of the CPU placement, no NaN / negative values, 39k px covered; hair-area luminance game 0.234 /
GPU 0.243 (side), 0.107 / 0.159 (back: the rim glow); `captures/results/hair_lab/strands_side_gpu.png`, `_zoom`,
`strands_back_gpu.png`. Look vs the lab: smooth anti-aliased strands (cleaner than the lab's stochastic render), backlit rim;
beard and the front of the hair a little thinner than the lab (alpha blending saturates more slowly than the lab's
per-sub-pixel coverage). Cost 3.0 ms close-up for the full groom (bench_report.md). Next: human verdict on the look
(density), then the plugin side (H1 cards out of the G-buffer, buffers before / after the sun pass, H5 blend in the
combine copy = lighting session), LOD.
Note: the lab exports `_bald`, `_fox_back`, `_bald_back` were deleted by another session's disk clean-up on 2026-10-16 and
regenerated with the same recipe (tests/hair_lab.py sun shader from %TEMP%, MGSVCS_LAB_SUN=250, white, no shadow).

## Phase 1 status (2026-10-16): PASSED in game

Human test 2026-10-16 (two sessions): "yellow/cyan lines" covered his hair and beard (the debug colours); log: mesh 2
found, groom baked (60,000 strands, 4.4 s and 7 s in game vs ~2 s offline: the bake thread competes with the game),
108k line segments drawn with depth. Offline the same pass was re-run on the GPU with the plugin's exact states against
the bike frame's real depth (`hair_groom_gpu_emu` check 3): 2,202 px coloured with the cards in the depth (LINES),
2,615 px without (LINES ONLY), `captures/results/hair_lab/strand_view_bike_gpu.png`. The human's verdict "no visible
improvement" is expected: phase 1 only proves the groom attaches; the look needs phase 2 (shaded strands).

### First human test (2026-10-15): a second hair mesh (fixed)

First human test (deployed ~11:45): no lines, "LINES ONLY" only made Snake bald, and only up close. The log had no
"strand hair test" line at all: nothing matched. The materials captures (2026-10-09) draw his hair as 585 / 1605 / 1248 indices,
the bike captures (2026-10-14, the player's current Snake) as **621 / 1677 / 2016** (1,438 triangles; same 512x1024 texture,
bit-identical; draws 1-2 are mostly the same cards, draw 3 - mostly scalp - is new). Fix (redeployed ~12:50):
- `kHgMeshes` in `_types.h`: every known mesh (index counts + its own exact type table; `tools/hair_type_map.py` labels the
  new mesh by transfer: same texture coordinates -> same label, the rest by their 5 nearest matched neighbours). Offline:
  bake + GPU check pass on both meshes (`hair_groom_*_emu ... 3042,3053,3064` on the bike_turn export).
- Mesh change in game (another outfit's head) -> bake again; hair-shader draws of no known mesh are logged with their index
  counts ("waiting for Snake's hair up close ... index counts: ...") so a new mesh can be added.
- LINES ONLY now leaves out only Snake's three draws (was: every hair-shader draw, soldiers too) and only while the lines
  are drawn (no more bald Snake when nothing is drawn).
- deploy.py dropped the menu's hair keys (they were missing from the [ui] template of `src/ini/mgsvcs.ini`): added.
Human observation, not captured: further away the game draws his hair without fox3ddf_hair_ps (LINES ONLY hid it only up
close), so the strands are an up-close feature unless the far hair model is handled too.

`src/plugin/mgsvcs_hairgroom.h` (+ `_bake.h`, `_types.h`), `src/shaders/custom/hair_groom.hlsl`; menu Image > Strand hair (test)
OFF / LINES / LINES ONLY, `[hair] strands`. At Snake's three hair draws (index counts of a known mesh, above) the draw is issued once
more with `gs_so` streaming his cards out (view space) into a fixed slot; the first time the test is on, the cards and the hair
texture's mip 0 (BC3 alpha decoded on the CPU) are read back and the groom is baked on a worker thread (view-independent: roots
on the cards 2 mm in, types from a per-triangle label table, never deeper than the root instead of the hairless frame); at the
final blit `cs_place` rebuilds every point from this frame's cards and every 8th strand is drawn as a line (reversed-Z depth
test against Fox's main depth when it matches the target). Offline: bake check + GPU check pass (tests/README.md). Unknowns for
the human test: hair draws via DrawIndexed (only that hook streams out), main depth still valid at the blit, LOD / cutscene
models (lines simply stop when the three draws are missing), cost.

## What the prototype does (and the game version must keep)

1. **Strand paths from the texture.** The painted strands' directions (structure tensor of the hair texture's alpha) are
   traced as evenly spaced curves in texture space (rounds of seeding on uncovered paint; a curve stops where it meets
   one already kept). Without this, converging traces pile up ~13 copies of the same strand into thick bright bundles.
2. **Lift onto the cards.** Every texture-space curve point inside a card triangle's UVs becomes a 3D point on that card
   (barycentric). Card layers that reuse the same texture patch give twins: one kept per 1.5 mm.
3. **Density and volume.** 5 copies per strand, lifted 0-2 mm off the card (mostly outward) and moved sideways
   0.6 mm; a quarter of the copies drift up to 2 mm at the tips (stray hairs).
4. **Hair lighting** (per strand, not per card): Kajiya diffuse, R (white, shifted, sharp), TRT (hair-coloured, wider,
   per-strand sparkle), TT (light through the hair from behind, blocked by the head where the strand lies on skin facing
   away), multiple scattering, ambient from the frame, self-shadow from a deep opacity map toward the sun.
5. **Sub-pixel strands** (1/4 px at 4x4 samples) resolved into soft coverage. In game, DLAA's jitter over frames plays
   the part of the 4x4 samples.

## Measured cost (RTX 4060 Laptop, `bench_report.md` 2026-10-15)

Close-up: all 75k strands 2.0 ms (16 points each); half 0.95 ms; a third 0.46 ms. Normal play (2.5 m): 1.8 ms without
reduction. 6 m, a quarter at 8 points: 0.2 ms. Cost follows the number of points, so a **level of detail by the head's
size on screen** is required. Targets: <= 1 ms in close-ups and photo mode, <= 0.3 ms in play.

## Game version (new files: `src/plugin/mgsvcs_hairstrands.h`, `src/shaders/custom/hair_strands_*.hlsl`)

| Step | When in Fox's frame | What | Owner / touches |
|---|---|---|---|
| H0 bake | once, first time Fox's hair shader draws | Copy the bound hair texture (t0) to the CPU, trace strands (C++ port of steps 1-3), bake each strand point as (card triangle, barycentrics, lift, side offset). Derived at run time from the game's own data: nothing extracted is stored or shipped. ~1 s on the CPU, on a worker thread. | new file |
| H1 cards | Fox's hair draws (G-buffer pass) | Stream out the skinned card triangles (view space) with the existing stream-out path (`mgsvcs_rt.h` / snapshot GS). Our hair shader copy discards (cards leave the G-buffer); the cards stay in the shadow and velocity passes, so the hair still shadows the face and DLAA still gets motion. | hair (ours) + RT stream-out (read) |
| H2 place + LOD | after the G-buffer | Compute: strand points from the card triangles; strand count and points per strand from the head's screen size. | new |
| H3 self-shadow | after the sun direction is known | Compute: deep opacity map (512x512x8) in the sun's light space. | new |
| H4 draw | after Fox's lighting, before the combine | Strands as 1-px ribbons into our own HDR hair target (premultiplied colour + coverage), depth-tested GREATER_EQUAL against Fox's depth (reversed-Z, FINDINGS), with the hair lighting: Fox's sun direction / colour (cPSLight), Fox's cascaded shadow atlas (the lookup code of `sun_light_ps.hlsl`, read only), the deep opacity map, the ambient light buffer; lamps later. Jittered projection = Fox's cVSScene, so DLAA treats the strands like the rest of the frame. Weighted blended order-independent transparency (McGuire 2013) if plain blending shows crossing artefacts. | new; reads the lighting session's data |
| H5 blend | the lighting combine | One hook in our combine copy (`b94d5406d4afc98b-ps_replace.hlsl`): lit = lerp(lit, hair, coverage) before fog and tone, so fog, exposure, tone curve, grade and the film print apply to the hair like to everything else. | **lighting / tone session's file: one hook, coordinated** |
| H6 menu | | Image > HAIR: "Strand hair" OFF / ON (default OFF), "Strand detail" (LOD scale). The card-based switches stay; with strands on, soft edges and card highlights are moot. | menu (shared file) |

## Phases, each tested before the next

1. **H0 + H1 + H2 + debug view:** strands drawn as plain coloured lines over the frame (no lighting). Human check in game:
   do they sit on Snake's head and follow it when he moves (running, crawling, cutscene)? Log: bake time, strand count.
2. **H3 + H4 + H5:** lit strands in the frame. Human A/B in photo mode (sun from the side, sun behind) against the hair-lab
   images; DLAA on.
3. **LOD + in-game timing** (GPU timestamps in the plugin log); targets above.
4. **Polish:** order-independent transparency if needed, lamps, other characters (Quiet, soldiers use the same shader?
   unknown: Snake only at first, by mesh signature).

## Risks and open questions

- **Ordering:** unsorted alpha blending of crossing strands may flicker; weighted blended OIT costs one extra target.
- **Stability:** strands are rebuilt from the cards every frame (same bake) so they cannot swim, but DLAA must resolve
  1-px ribbons without shimmer; tested in phase 2.
- **Combine ownership:** H5 needs one agreed hook in the combine copy (lighting / tone session).
- **Shadow atlas lookup** duplicates the sun pass's cascade code: keep one copy in a shared `.hlsli` with the lighting
  session.
- **Fox's feature throttling in combat** (CGWorld) and other effects compete for the same budget.
- **Asset rules:** the bake runs at run time from the game's own texture; nothing derived from game files is written
  to the repo or shipped (AGENTS hard rule 2).

Effort: large (several sessions). Phase 1 alone answers "does it stay on the head in motion" cheaply.
