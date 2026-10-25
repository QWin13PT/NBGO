# DECISIONS

Architecture Decision Records. Newest first.

---

## ADR-0067 — Ocean v2: the GodotOceanWaves port replaces our FFT ocean (ours archived, ocean_model = 0)

**Status:** ACCEPTED 2026-10-25 (human, after the ocean lab: "That looks much better than what we had and what I wanted!");
in the game 330b319, deployed 2026-10-25, NEEDS TEST at Mother Base. Supersedes ADR-0031's ocean surface (the previous sea stays,
archived: `[water] ocean_model = 0`, Water > Sea > Previous sea). Rivers (ADR-0037) are untouched.

**Context:** human 2026-10-25: our ocean "doesn't look that 3D, even the original water looks more 3D" and "looks or behaves
nothing like Sea of Thieves" -> an ocean lab (`tests/ocean_lab.cpp`, `tests\run_ocean_lab.bat`) running the game's own sea with
every setting a slider; spectrum shape controls (octaves, peak wavelength) and a sea-look pass (crest glow, Stokes crests) did
not get there ("massive teal blobs with no shape"); then "Lets discard our ocean water and try this implementation:
github.com/2Retr0/GodotOceanWaves" (MIT).

**Decision:** port GodotOceanWaves as faithfully as HLSL allows and make it the sea.
- Simulation (`src/shaders/custom/ocean2_waves_cs.hlsl`, driven by `src/plugin/mgsvcs_ocean2.h` like its wave_generator.gd):
  TMA spectrum x Hasselmann / flat spread with swell and detail, per-cascade full spectra (88 / 57 / 16 m from the demo + our
  1 km far swell), Stockham FFT, foam grown / decayed in place. HLSL-only fixes: tanh clamped (overflows to NaN past ~44),
  atan2(0, 0) guarded (NaN at k = 0) - one NaN spreads through the whole FFT.
- Why it looks better (measured in the lab): small overlapping tiles, each a full spectrum with its own wind, give steep
  separate waves (Hs 6-8 m at the demo values vs ~2 m that JONSWAP gives those winds), whitecaps that build and fade.
- Far field (ours; the port flattens the sea past 150 m and hides it in fog at 200-350 m, Mother Base has no such fog):
  mipmapped displacement / normal maps, displacement full to waves_to / 2 then gone at waves_to (4 km), the mip of the grid's
  vertex spacing, normals from the hardware mips with roughness raised by the mip level. waves_to = 0 = the original.
- Lit by the game (`src/shaders/custom/ocean2_ps.hlsl`): the port's surface and Atlas light (GDC 2019) with Fox's sun (Godot's
  energy x pi -> Fox's sun colour x pi), the sun pass's shadow at the wave's rest position, sky light from our sky map, our
  reflection chain (SSR -> voxel world -> sky) x Godot's environment BRDF, contact foam from Fox's depth at the legs, Fox's
  fog / tone curve / soft edge. Geometry: our polar grid (`ocean2_grid_vs.hlsl`, the same draw as before).
- The previous FFT still runs (the leg caustics in the combine and the spray read it); its interaction field does not.

**Verification:** the lab renders the port with Godot's environment (sky panorama, fog, Filmic + BCS) and, model 'v2 with the
game's shaders', the game's VS / PS on the v2 waves under the lab's Fox stand-in; shader compiles timed (PS 2.1 s); the
staged set built alone in a temp worktree. Not yet seen in the game.

**Consequences / next:** in-game test at Mother Base (sun / sky / reflection strengths are the human's to set: Water > Sea);
then tiling (the 88 m tile repeats from the deck), waves reacting to the legs (an interaction sim), the port's sea mist and
spray, cost (wave sim 1-4 ms on the 4060 Laptop: update rate / smaller maps per preset), wave height vs Fox's physics.

## ADR-0065 — Procedural grass of our own, anchored to Fox's grass: blade clumps, true G-buffer values, stepping and water, shadows, motion vectors, cost per preset

**Status:** ARCHIVED 2026-10-25 (human: "Archive this for now, maybe in the future we can continue but not now"): off by default, out of the end-user menu, developer tools > "Archived: grass"; code, offline test and research kept. Was: proposed 2026-10-25. The human: "Should we create new procedural grass as well, so it can be pbr, have the
correct animations when stepping or on water, and all other things?", then "write the design (ADR) for our own procedural
grass anchored to Fox's grass ... Then the offline prototype". G0 (offline prototype) run 2026-10-25: built, Fox-exact
with everything off, cost within the proposed gates, look verdict pending (amendment 1). G1 (amendment 5) BUILT + DEPLOYED 2026-10-25
12:59: `[grass] mode = 0` by default, WORLD > Grass (WIP); NEEDS TEST.
**Date:** 2026-10-25
**Phase:** 8 (world extras). Builds on the grass placement recon and the ground field (`analysis/grass_placement_recon.md`).

### Context

- **Where Fox's grass comes from (VERIFIED, FINDINGS "Grass copies"):**
  - The CPU refills one 1 MiB instance buffer every frame (`Map(WRITE_DISCARD)` at frame start) from fixed positions, in 128 m blocks.
  - Every copy is 64 B: a 3 x 4 world matrix, a sway phase, and a per-copy fade, the alpha-test input written each frame.
  - Copies sit in patches about 1.7 m apart. Each is a flat card of 4-170 triangles, alpha-tested against an 8 x 8 screen dither.
- **What Fox's grass lacks (VERIFIED):**
  - It is not in the sun-shadow pass, the depth pre-pass or the object-velocity pass, so it casts no shadow and gives temporal AA no motion.
  - It writes translucency 0 (RT2.w), although material class 43 has a translucency scale of 0.7, so it never glows backlit.
  - Its normals are the card's.
  - It stands in water: 22.5 % of the copies in africa_water.
- **Ground field + placement rules (built offline 2026-10-25, recon section 5):**
  - Per world metre round the camera, the field says wet / harsh / track / under water.
  - Ports of Fox's grass VS / PS and terrain PS read it, and are exact with the rules off.
- **Stealth (HYPOTHESIS, unverified):** the game decides "hidden in grass" from its own data, not from these GPU copies. That
  data is unknown to us, so grass must stay where Fox has it, or the picture lies to the player.
- **What exists to build on:**
  - the grass VS swap path (ADR-0051: Fox's grass VS replaced at its draws; the swap ran in game);
  - the footprint contact map, including "contact from below": Fox's velocity-pass bodies seen from under the ground, which
    finds boot soles (ADR-0043 amendment 6);
  - the river v3 terrain copy and flow field (ADR-0037);
  - the road mask from above (ADR-0054);
  - our sun-shadow work (ADR-0056 T1, ADR-0061).
- **Reference:** Ghost of Tsushima's procedural grass (GDC 2021, "Procedural Grass in 'Ghost of Tsushima'", Eric Wohllaib).
  - Blades are generated on the GPU in tiles, each blade a curved strip with a few segments.
  - Blades are widened with distance, and clumps share a direction.
  - One wind field moves the blades.
  - Exact numbers are not quoted here (LIKELY, from memory of the talk).

### Decision

1. **Anchor: one clump per Fox copy.**
   - Our grass draws only where Fox drew a copy, inside a disc of about the copy's spacing (0.8 m).
   - Copies the placement rules drop (in water, harsh ground, tracks, dry thinning) get no clump.
   - Fox's buffer stays the truth for "where grass is". Nothing is added outside Fox's patches.
2. **Geometry: blades from the vertex id, no new buffers.**
   - At each Fox grass draw, the plugin issues our draw instead: the same instance stream (Fox's 64 B copies, slot 3, per instance) and no vertex buffer.
   - It draws `DrawInstanced(blades x vertices per blade, copies)`. The VS rebuilds blade b, vertex v from `SV_VertexID`.
   - Each blade is a tapered, curved strip of S segments: 2 triangles per segment, 1 at the tip.
   - Height, width, lean, yaw and curve come from a hash of the copy's root (bit-identical every frame, so nothing flickers).
   - The copy's size comes from the ground-field rules.
   - Blades widen to at least about 1 pixel with distance; the blade count falls with distance.
   - Past a cutoff, Fox's own card is drawn (with the placement rules) instead of blades.
   - Colour: the mean of Fox's card texture (its opaque texels, at a low mip) sets each mesh's base hue, so the game's palette is kept. The ground field (wet / dry) and per-blade variation sit on top.
3. **True G-buffer values (Fox's lighting, our inputs).** Our pixel shader writes Fox's three targets:
   - RT0: albedo with a root-to-tip gradient (root darker, tip bleached by dryness).
   - RT1: a rounded normal across the blade's width (not the flat card), flipped to the viewer's side.
   - RT2: roughness and specular per blade, class 43, and real translucency, highest near the thin tip. Fox's sun term and our Lighting v1 then light it as foliage, backlit glow included.
   - Sky-reflection strength (RT1.w) falls towards the root (occlusion inside the tuft).
   - There is no alpha test, so the dither dots of Fox's cards are gone.
4. **Stepping:** blades bend away from what presses them.
   - The signal is "contact from below": bodies seen from under the ground, a reliable boot / body / hoof footprint. It is not the screen-space trample that failed in ADR-0051 (bushes pressed grass).
   - Pressed cells recover over seconds. The bend is a rotation about the blade root, so blade length is kept.
5. **Water:**
   - Copies under water become reeds only where it is shallow (rules as built).
   - Reeds lean downstream from the river v3 flow field and sway with it.
   - The submerged part is darker and smoother (wet G-buffer values).
6. **Motion vectors:**
   - Our blades also draw into Fox's object-velocity pass: stencil 1 plus the velocity target.
   - Previous positions come from last frame's wind time and bend field, so the anti-aliasing (DLAA) gets real motion and stops smearing swaying grass.
7. **Shadows:**
   - Our blades draw into the near sun-shadow cascades: depth only, the same VS with the cascade's matrix, inserted with Fox's shadow draws.
   - Far grass keeps the contact / screen-space shadows (ADR-0061).
   - The receiver translucency scaling (foliage 0.35, FINDINGS "Bend contact shadows") keeps grass shadows light.
8. **Presets** (one WORLD > Grass row; defaults OFF; the cost gates are measured on the RTX 4060 Laptop, our measuring tool and not the target):

   | preset | what | gate (GPU, grass only) |
   |---|---|---|
   | OFF | Fox's grass | 0 |
   | PLACED | Fox's cards + ground-field rules (built offline) | <= 0.2 ms |
   | BLADES | blades to 20 m, cards beyond, no shadow, motion vectors | <= 1.0 ms |
   | HIGH | blades to 35 m, near-cascade shadows, stepping, water | <= 2.0 ms |
   | ULTRA | blades to 50 m, denser clumps | <= 3.5 ms |

   The gates are proposals until G0 measures the real cost; the human sets them.
9. **One layer at a time:** each stage is its own switch, off by default, A/B'd alone. Fox's grass is one setting away.

### Stages and gates

- **G0 (offline, now):** in the africa_water G-buffer replay, blades replace Fox's grass draws within the cutoff; Fox's cards with the rules show beyond it.
  - Gates: the replay with everything off is still Fox-exact; GPU time of the grass draws is measured (timestamp queries) against Fox's; lit before / after images for the human's verdict.
- **G1 (in game):** the draw swap behind the BLADES switch (off), using the ground field built in the plugin. Human A/B.
- **G2 stepping.** **G3 water.** **G4 motion vectors.** **G5 shadows.** **G6 presets and LOD**, with the measured gates.
- Each in-game stage needs the human's look verdict before the next.

### Consequences and risks

- **Fox stays the truth for where grass is.** Our grass is a better picture of Fox's grass, not more of it. Density can still rise inside Fox's patches (more blades per clump).
- **Pop at the blade / card cutoff** until a cross-fade exists (G6): the cards' dither could fade them in.
- **Cost scales with blades.** The far field stays Fox's cards.
- **Thin blades alias.** The pixel-width clamp and distance LOD handle it; without motion vectors (before G4) the anti-aliasing may smear moving blades, as it does Fox's grass today.
- **Lighting changes for grass** (translucency, rounded normals). Fox's lighting must be A/B'd against Fox's grass in day, dusk and night.
- **Risky unknowns to settle in G1 recon:**
  - whether the swap can skip Fox's draw on its deferred context (the ADR-0051 path suggests yes);
  - the cascade matrices for G5;
  - whether the stealth data really ignores the GPU copies.

### Amendment 1 — G0 offline prototype (2026-10-25, `tests\emu\run_grass_place_emu.bat`, africa_water G-buffer pass)

What was built:
- `src/shaders/custom/grass_blades.hlsl`:
  - `vs_blade`: straight from Fox's stream, the slow baseline;
  - `cs_compact` + `vs_blade_list`: one compaction pass and one indirect draw per frame;
  - `ps_blade`;
  - `cs_mean`: the mean colour of a grass texture's opaque texels.
- `common/grass_place.hlsli` now holds the per-copy rules (`GpCopyScale`) and the grass colour (`GpGrassColour`), shared by the card port and the blades.
- Frame B of the emulator: Fox's cards (with the rules) beyond the cutoff (`gp5.w`), blades nearer.

**Design change — one pass per frame, not one per Fox draw (VERIFIED, timing):**
- Per-draw compaction (67 compute passes, each followed by a dependent indirect draw) cost 2.2 ms for 6 clumps. Nearly all of it was GPU wait between each compute pass and its draw.
- One compaction over every grass copy of the frame, then one indirect draw, costs 0.08 ms. A range table carries each Fox draw's buffer range, mesh colour, card height and wind.
- In game: the plugin collects the grass draws' ranges as Fox records them, and issues the one pass after the last grass draw.
- The blade rules now run once per copy in the compute pass, not once per vertex. The slow baseline that ran every vertex for every copy cost 5-7 ms.

**Timing method (VERIFIED):**
- Each variant is recorded once into a deferred-context command list, and only its execution is timed. Timestamps around single draws in the emulator had counted the emulator's own CPU work: Fox's cards then read 1.5-2 ms instead of 0.6.
- This is the RTX 4060 Laptop, our measuring tool, not the target. The draws run over finished frames, so early depth rejection differs from the real frame.

| blade cutoff | clumps (64 blades) | blade pass | Fox's cards beyond | total | Fox's grass, same run |
|---|---|---|---|---|---|
| 20 m (BLADES) | 6 | 0.09 ms | 0.66 ms | 0.74 ms | 0.67 ms |
| 35 m (HIGH) | 80 | 0.21 ms | 0.43 ms | 0.64 ms | 0.64 ms |
| 50 m (ULTRA) | 125 | 0.26 ms | 0.31 ms | 0.57 ms | 0.52 ms |

- The cards with the rules cost the same as Fox's own cards.
- The blade pass costs about 2 ms per 1000 clumps (0.26 ms / 125). This frame has little grass near the camera (it stands in a channel), so a dense meadow needs its own measurement before the gates are set.

Look (the agent's eye, lit preview: Fox's dominant light, no shadows; the human's verdict pending):
- The first try (32 blades of 2 cm, normals from the blade faces) gave dark, sparse sticks.
- Now: 64 blades of 3 cm in a 0.85 m disc (Fox's copies are about 1.7 m apart); fewer but wider blades with distance; droop 0.6; lean up to 0.35 rad.
- Normals bend 80 % towards the copy's up, a shortcut that lights the grass as a canopy, as Fox's card VS leans its normal up.
- Base colour = the texture mean x 1.2 (chosen from three settings: it matches the brightness of Fox's grass).
- It reads as clumps of drooping wild grass and standing reeds at the water's edge, not flat cards.
- Not checked: the backlit translucency (RT2.w) under Fox's real lighting, which the preview ignores.

Next: the human's verdict on the images. Then G1 (in game, BLADES switch off by default), whose recon settles the deferred-context draw swap.

### Amendment 2 — real species instead of one generic grass (2026-10-25)

**Human verdict on amendment 1:** "Not really - it looks too generic grass and equal all around, with no diversity in size, and shape. Research what type of grass those locations have and do it".

**Research** (`analysis/africa_grass_species.md`, with sources):
- The map is the Angola–Zaire border region (fan sources: modelled on Katanga). Its real belt is the Congolian forest–savanna mosaic.
- **Savanna:** Hyparrhenia (thatching / red grass), Andropogon (*A. schirensis*), Loudetia (*L. simplex*, dominant on wet drainage lines).
- **Disturbed ground:** Imperata (cogon).
- **River swamps (Cuanza, Luando):** papyrus, Phragmites mauritianus, Typha capensis.
- The plants' sizes, leaf widths and head shapes come from the floras (Kew GrassBase, Naturalis Grasses of Africa, SANBI, PROTA).

**Decision:**
- Each Fox copy becomes one species from a table: 7 rows of 11 x float4, data, not code.
- The compute pass picks the species from the ground field: water depth for papyrus / Typha / Phragmites; a liked wetness and its width; tolerance of harsh ground; a liking of tracks. Each species also has its own slow "stand" noise, so stands form (papyrus is near-pure in nature) instead of a salt-and-pepper mix.
- A clump has a budget of 224 elements. Each element is a leaf, a stem or one ray of a stem's head, built in the VS from `SV_VertexID`:
  - leaves rise from 1-4 tuft crowns and arch outwards; a share spread over the stand as short undergrowth; on reeds, a share borne along the canes;
  - stems carry heads of the species' kind: Hyparrhenia's red-brown drooping racemes, Andropogon's V of two racemes, Loudetia's awned panicle, Imperata's white upright plume, Phragmites' drooping plume, papyrus' umbrella of rays, Typha's brown spike.
- Sizes vary per clump (+-25-35 %) and per element.
- Thin elements widen with distance beyond 12 m, at least 1.5 pixels (1-pixel strips broke into dashes).
- Colours: leaf, dry, stem and head colours per species; the ground's dryness moves leaves to the species' own dry colour (Hyparrhenia tawny-red, Loudetia straw).
- The texture-mean colour of amendment 1 is dropped.

**Result (offline, africa_water, plants within 50 m):**
- The frame stands in a flooded channel. The clumps became Loudetia 58, papyrus 41, Phragmites 30, Typha 7, Imperata 4: a papyrus / reed margin at the water, short awned Loudetia tufts and Imperata on the flat.
- With a test switch that takes 0.5 wetness off the land (`drytest`; this frame has no dry ground near), Hyparrhenia takes the land (95 clumps): tall tussocks with red-brown heads.
- A debug switch (`debug`) paints each species a flat colour; it found that the "sparse bank" was reeds and papyrus, not Loudetia.
- Rules off: still Fox-exact (0 px).
- Cost (command-list timing, laptop): plants 0.16 ms for 140 clumps (659 k vertices run), Fox's cards beyond 50 m with the rules 0.10 ms. This run's Fox grass took 0.12 ms: the GPU clocks differ from amendment 1's runs, so compare within a run only.

**Not done / limits:**
- Only Africa has a species table. Afghanistan needs its own (steppe grasses), chosen by the map, as the terrain layer table already does.
- Echinochloa floating mats are not modelled.
- Ground between bunchgrass tufts stays visible. That is realistic for savanna, but less lush than Fox's painted cards.
- The look is pending the human's verdict.

### Amendment 3 — lush: Fox's cards stay as the ground cover under our plants (2026-10-25)

**Human:** "I like the idea, but the goal is to have more lush foliage to create a more realistic look, like mgs delta."

**Measured (grass pixels, G-buffer class 43, in the left-bank box of africa_water):**

| frame | grass cover |
|---|---|
| Fox's cards | 42.2 % |
| Fox's cards + placement rules | 50.6 % |
| our species, amendment 2 | 30.2 % |
| our species, denser (448-element budget, 120-320 leaves, 1 m stands, more undergrowth, few copies dropped) | 36.2 % |
| **our species over Fox's cards (with the rules)** | **52.7 %** |

- The species pass alone was sparser than Fox. The bank here is mostly reeds and papyrus, stemmy by nature.
- Denser plants alone do not close the gap.

**Decision:**
- Two layers, as lush game foliage is built:
  - Fox's cards, with the ground-field placement and colour rules, stay everywhere as the continuous ground cover;
  - our species plants stand in it for height, shape and variety.
- Plants-only stays a switch (`under=0`).
- Placement keeps more copies: dry ground keeps 85 % (was 45 %), harsh ground thins 40 % (was 70 %).

**Cost:**
- In one run, the denser plants took 0.34 ms against Fox's cards at 0.13 ms (Fox's cards beyond 50 m with the rules: 0.11 ms).
- In the under-layer run the GPU clocks were lower: plants 2.07 ms, cards everywhere 0.94 ms, Fox's grass 0.68 ms.
- So the plants are about 2.6-3x Fox's card pass. The gates need a measurement on fixed clocks.

**Next:**
- Near the camera, Fox's flat cards show among our plants. Fading the cards out within ~8 m, where our plants are densest, is the obvious step.
- Things MGS Delta's look leans on that are still missing: broadleaf undergrowth (forbs, ferns, shrubs), shade inside the foliage (AO, contact shadows: the existing passes), and wind gusts.

### Amendment 4 — broadleaf undergrowth, and Fox's cards fade out near the camera (2026-10-25, offline)

**Human:** "add broadleaf undergrowth (forbs, ferns, low shrubs) and fade Fox's flat cards out near the camera where our plants are densest, still offline."

**Research** (`analysis/africa_grass_species.md`, "Broadleaf undergrowth", with sources):
- Aframomum (wild ginger): giant herbs by rivers and streams and in clearings; leafy shoots 1.5–4 m.
- Bracken (*Pteridium aquilinum* subsp. *centrali-africanum*): open, disturbed, burnt ground; fronds about 80 x 45 cm.
- Angola's geoxylic suffrutices (Parinari, Syzygium, Cryptosepalum): low woody shoots, co-dominant with the grasses in the grasslands.
- A swamp fern was not confirmed for the area; forbs such as Commelina were not researched. Neither is modelled.

**Decision (`grass_blades.hlsl`, species table now 13 x float4 per row):**
- Shapes:
  - a leaf or ray can be a broad leaf: a narrow stalk, widest in the middle, a pointed tip;
  - rays can run down the top part of a stem, two-ranked in one plane: ginger leaves, fern pinnae, shrub leaves;
  - stems can arch (fern fronds).
- **Understory companion:**
  - The compaction pass also picks an understory plant per clump, by the same ground scoring, among the understory rows only.
  - A main species' share decides how many of its clumps get one: reeds 0.3, Loudetia 0.45, papyrus 0.
  - The companion draws in its own part of the element budget (112 of 512), with its own random numbers.
  - The near-list rule packs the Fox draw, the main species, the companion and whether there is one.
- **Fox's cards near the camera:**
  - The card port lowers the copy's fade (COLOR0.a) by a 4 → 10 m ramp (`gp6`), so Fox's own 8 x 8 dither dissolves the cards where our plants are densest.
  - It is only for cards under our plants: the cards-only frame (the PLACED preset) has no fade.

**Result (africa_water, plants within 50 m):**
- Companions: wild ginger 39 among the reeds, bracken 6.
- With the drier-land test: bracken 28, low shrubs 22, ginger 1.
- The species debug colours (now one per species) show the ginger mixed into the reed beds.
- Grass cover in the left-bank box: 52.9 % (52.7 % before; the understory stands among taller plants here).
- Rules off: still Fox-exact.
- Cost: plants 2.86 ms against Fox's cards at 0.89 ms in the same run (clocks low again). The plants are about 3.2x Fox's grass; 1.8 M vertices run for 169 clumps.
- **Not testable here:** the near fade. This frame has only 23 Fox copies within 20 m of the camera, all in the water, so the 4–10 m ramp touches almost nothing. It needs a frame with grass at the camera's feet.

### Amendment 5 — G1: in the game behind a switch, off by default (plan 2026-10-25)

**Human:** "Skip the new capture; plan G1 and put it in the game behind a switch, off by default, so I can judge it there."

**Recon (VERIFIED, `tools/rdc_cmdlist_map.py` on africa_water):**
- Fox's grass draws sit in their own command lists: EID 5765 (2 draws) and EID 5830 (65 of 99 draws).
- The terrain colour draws are a separate list (EID 7139, 208 draws).
- Fox may record these lists on parallel threads, so a draw inside the terrain list cannot know that the grass is done.
- On the immediate context, the lists run in order: grass first, then terrain.

**Design:** a new module, `src/plugin/mgsvcs_grass.h` (a new file, for the shared tree).

1. **Captures (its own, not gated by other features):**
   - at terrain depth draws: Fox's tile map, height atlas, cVSObject and cVSMaterial (as river v3 does);
   - at terrain colour draws: the weight / select / class textures and cPSMaterial (as the ground module does).
   - Twice a second at most.
2. **Ground field:**
   - Built on the immediate context: every 0.5 s, or when the camera moved 16 m.
   - Water levels come from river v3's river map (`g_waterRiverFlowSrv`: surface height per 0.5 m cell, tile-stamped) through a small CS. With the water's river features off there is no water information, and every copy is treated as land.
   - Tracks: none in G1.
3. **At each Fox grass draw (deferred context, inside the DLAA jitter scope):**
   - The card shaders (`ground_grass_vs` / `ps` with GRASS_PLACE) replace Fox's, with cGrassPlace, the field and its sampler bound; with plants on, the cards fade near the camera.
   - With plants on, the draw also records, in its own command list:
     - a GPU copy of its slice of Fox's instance buffer into a 4 MiB ring;
     - its wind rows (cVSMaterial rows 2-4) into a range ring;
     - (per list) the G-buffer targets, the viewport and a copy of its cVSScene, jittered when DLAA jitters.
   - The CPU keeps a per-context record: its ranges and where they went.
4. **FinishCommandList:** the record is sealed with the list.
5. **ExecuteCommandList (immediate):**
   - After a list with a record runs, the record is pending.
   - Before the first list without one runs (the terrain list), the plant pass runs: the range table is uploaded and the wind rows copied in, one compaction pass, one indirect draw into the recorded G-buffer targets, then ClearState.
   - The next list sets its own state.
6. **Switch:** `[grass] mode` = 0 OFF / 1 PLACED (Fox's cards with the rules) / 2 PLANTS (cards + our species).
   - WORLD > "Grass (WIP)" row, saved as `[ui] grass`, with `[grass] mode` kept in step.
   - Also `plant_range` (m, default 35) and `debug_species`.
   - Off by default. Plants only on the Africa map: the species table is Africa's, and Afghanistan is excluded by the terrain class table.
7. **Logs every 5 s:** grass draws seen, records, copies, near clumps, field builds, both eye positions (m_eyepos vs the view matrix's), and failures.

**Not in G1:**
- the ground's grass-layer recolour (it would have to be wired into the tessellation / POM paths, and the human runs tessellation);
- tracks;
- motion vectors and shadows (G4 / G5);
- stepping and water flow (G2 / G3).

**Rollback:** `[grass] mode = 0`, which is the default. With mode 0 nothing is hooked beyond a pointer compare per draw.

### Amendment 6 — G1 in-game results, then ARCHIVED (2026-10-25)

- 1st test: the plant draw went to the immediate context (uninitialised indirect arguments with Fox's state), giving device hung `887a0006`. The camera was read from CPU scene copies that exist only while snapshots are armed. Both fixed (FINDINGS "Grass G1 in game").
- 2nd test (15:14): runs clean.
  - A plant pass every frame; the field rebuilds as the camera moves.
  - PLANTS shows a reed bed with cattails on the far bank.
  - Open: near-camera blades too lime-bright, a few long leaves crossing the lens, no shadows, GPU cost not measured in game.
- **ARCHIVED by the human the same day.**
  - The WORLD menu row was removed; the switch is in the developer tools ("Archived: grass (ADR-0065 G1, paused)").
  - `[grass] mode = 0`; deploy no longer keeps the grass keys.
- **To resume:**
  - colour / brightness against Fox's grass near the camera, and fading leaves within ~1 m of the lens;
  - then G5 shadows, G4 motion vectors, G2 stepping, G3 water flow, G6 presets with a measured cost;
  - an Afghanistan species table; the terrain grass-layer recolour on the tessellation path; tracks.

---

## ADR-0062 — Wall relief: parallax on Fox's brick, stone and plaster walls, chosen from the game's own textures

**Status:** ACCEPTED 2026-10-23 (human: "Approve ADR-0062. Start W1 and W2 now"). W1 and W2 built, offline tests PASS, not deployed yet. Asked for: "I want mostly houses that have solid brick walls, and that type of stuff that looks good with POM"; "isn't there a better way, more automatic, that checks MGSV texture data".
**Built (2026-10-23):** W1 `src/plugin/mgsvcs_wall_relief.h` + `src/ini/mgsvcs_wall_relief.txt` (74 fingerprints from `tools/tex_fingerprints.py --allowlist`): recognition in HookCreateTexture2D from the texture's initial data, a table texture object -> list index (`wall_relief_lookup` for W4), log lines per recognised name and the counts of compressed textures created with / without their data (`[wall_relief] enable = 1`, `log = 1`: no visual change). `tests/emu/run_wall_relief_emu.bat`: 3 picked textures recognised (rows padded, 512 x 1024 included), a rock not, a reused address forgotten: PASS. W2 texture mode of the relief build (`relief_create_pool`, `relief_build_texture`; `cs_slopes` samples the texture at the grid's centres, y slopes x height / width): `tests/emu/run_wall_height_emu.bat` GPU vs `tools/relief_reference.py --texture` on wall071 held at 1024 / 512 / 256, wall023_a2 (512 x 1024) and tnwl003: max 0.0035 sigma, PASS; the atlas build unchanged (`run_relief_emu.bat` PASS, 0.0047 sigma).
**Date:** 2026-10-23
**Phase:** follow-up of ADR-0054 (ground relief), same height build and march

**Context.** Recon in `analysis/surface_relief_scan.md`. A read-only scan of the Afghanistan / Africa environment data (967 normal maps, 2,843 models, 6,767 material instances) scored every normal map for POM (repeats, depth, crisp edges, brick grid); the human ticked 74 in a gallery (`analysis/surface_relief/picks_20261023.txt`): brick, coursed and stacked stone, mud plaster, tin, a few floors and roads. All 74 repeat (one height per texture, the ground's periodic integration works unchanged); 61 are 512 x 512. They are used 540 times; three Fox techniques draw 85 % of their triangles: an unresolved Blinn-slot technique (hash `18ecaba1dbcf`, 37 %), `fox3DDF_Blin_SubNorm_LNM` (28 %), `fox3DDF_Blin_LNM` (20 %). VERIFIED (`tools/rdc_tex_fingerprints.py` on `4wd_night`): the game uploads the files' BC blocks unchanged: 51 of 319 textures in the frame match the unpacked files by the FNV-1a 64 of their 16-texel-wide mip, even where the game holds them at half or a quarter of the file size (texture setting / streaming).

**Decision (proposed).** One system, data-driven, off by default:
1. **Allow-list by fingerprint.** `tools/tex_fingerprints.py` turns the picks into a small data file (fingerprint, depth scale): numbers only, no game data. In game, the first time a model draw binds an unknown normal map, its 16-wide mip is copied and read back on the immediate context (the 7b19461 path), hashed and looked up once.
2. **Heights on the GPU** from the bound texture, at the size the game holds: the ADR-0054 build chain generalised from 16 atlas layers to single textures (cached per texture, R16F + mips, ~0.7 MB at 512; evicted when unused).
3. **Our copies of the three Fox pixel shaders** (and their runtime variants: `_nu`, `_nmu`, two-sided), each matched to Fox in an emulator before anything is added, as the terrain PS was; then the march (ADR-0054's, in the material's UV space, per-draw on/off and depth from step 1, faded with distance).
4. WORLD menu row "Wall detail" OFF / ON + intensity; developer tools A/B.

**Steps.** W0 (human): one RenderDoc capture, mods off, close to brick / stone walls in an Afghan village: names the runtime shader of `18ecaba1dbcf` and is the offline test frame. W1 allow-list file + in-game recognition (small). W2 single-texture height build + emulator vs the numpy reference (small, reuses the chain). W3 the three shader ports, matched to Fox (largest; ~6-9 pixel shaders with variants). W4 the march in the ports + offline check of sign and scale (medium). W5 in game: menu, A/B, frame time.
**Later:** shadows inside the relief (horizon from the march: mortar lines in shade, the biggest gain on walls); the layered cliff / rock shaders (`blin_ly_sbl_2snm`, `blin_lym_subnm`); more picks (the scan and gallery rerun in minutes).
**Not covered:** outlines stay flat (POM); Mother Base (its structures use trim sheets and atlases, poor fit).
**Amendment 1 (2026-10-23, human: "isn't there a better way, since you already know the textures to use?"):** W0 dropped:
the existing captures answer it (`analysis/surface_relief_scan.md` "Offline answers"). `18ecaba1dbcf` = `fox3ddf_blin_decal`
(the model decal layers, blended over the wall); the three shaders are `fox3ddf_blin`, `fox3ddf_blin_subnorm`,
`fox3ddf_blin_decal` with their variants, all present in captures already on disk (W3 needs no new frame: a port is
checked against Fox's maths on any draw of that shader). Fox creates compressed textures empty and uploads later (320 of
321), so W1 recognition moves from texture creation to the first draw of those shaders: the bound normal map's 16-wide
mip is copied and read back once (W1b); creation only marks an address as unknown again.
**Amendment 2 (2026-10-23, W3 done differently):** no hand port. Fox's pixel shaders carry their whole HLSL in the SDBG
debug chunk; the plugin takes it from the bytecode at CreatePixelShader (`mgsvcs_fox_source.h`), changes only Fox's own
parallax node `NGetParallaxUV` (every texture read of these shaders goes through it) and the call site's view vector,
and compiles it (~0.04 s a shader). Nothing of Fox's is kept in the repository. VERIFIED (`run_blinn_ps_emu.bat`): the
six shaders compiled again unchanged match Fox bit for bit on the three targets, with Fox's compile-line macros per shader
(none; `_subnorm_nmu` USE_NRMMASKUV; `_decal` USE_DECAL): the plugin rebuilds only hashes in that verified table
(`_nc` not yet). The same patch can later serve every Fox model shader that has the node (rocks, cliffs).
**Amendment 3 (2026-10-23, W4 built; human: "Start W4: patch Fox's parallax node with the march, offline test first"):**
`src/shaders/custom/wall_relief_march.hlsli` is pasted in front of Fox's node by `fox_patch_parallax`
(`mgsvcs_fox_source.h`): the node's body becomes the march, and its two inputs Fox sets to 0 carry the tangent-space
view ray and the distance fade (view ray from VPOS + Fox's projectionParam, as the ground relief). Heights = W2's
texture mode (carved <= 0, grid texels along u, square texels assumed). Fades: distance (20 -> 50 m) and the height mip
(full to lod 2, gone at 4: past that the march would only slide the texture by the mean depth, seen on the far draws of
the test frame). VERIFIED offline (`run_blinn_ps_emu.bat`, 4wd_night, 9 draws, 6 shaders): relief off = Fox to 1/255 on
at most 4 isolated values per draw (fox3ddf_blin: 0), the same in skip-optimisation and O3, so the driver's compile of
a different program, not the patch (the eye-blend node ignores the parallax inputs); the plugin binds the patched
shader only on listed walls with the relief on. Fox's tangent frame (TEXCOORD5-7) is view space with the tangent along
+dP/du and the binormal along -dP/dv (as the terrain's; |cos| 0.90-0.99 against the screen derivatives) on every pixel
except mirrored uv islands (eid 3272: 26 %, both flipped), so the march takes the two signs per pixel from the
derivatives. A test wall (our vertex shader, Fox's patched fox3ddf_blin, cm_afgh_wall071) at 55 and 75 degrees: bricks
stand out and hide the mortar; at grazing angles the mortar smears (the usual parallax stretch: side_max, deepest).
The patched compile is about 35 ms a shader (cached on disk after). Plugin (`mgsvcs_wall_relief.h`, `WallReliefScope`
in the two indexed-draw hooks): at a draw whose t1 is listed, the entry's heights are built on that draw's context
(one pool, a slice per list entry, one build per 50 ms), the patched shader is bound past the PSSetShader hook (the
draw's other hooks still see Fox's), with b11 (the texture's constants), b12 (the frame's, from Fox's VS scene
constants), t13 / s13 (heights); Fox's bindings back after the draw. `[wall_relief] visual = 0` (Developer tools >
Wall relief (testing)); the snapshot's Fox pass turns it off. Not yet seen in game; `_nc` still not patched; scale per
texture (metres per repeat) is the artist's mapping, unknown: depth is in texels of the texture, like the ground.
**Amendment 4 (2026-10-24, in game; human: "It worked", then "Add that to the menu, with a wip tag/note"):** the first
launch with W1b froze on the Konami screen: a deadlock, not the server stall (log silent, no frames; thread dump: two game
workers on the wall relief's SRW lock). `wall_relief_note_draw` held the lock while `wall_relief_request` created the
read-back's staging texture, and that creation came back through our `HookCreateTexture2D` into `wall_relief_on_create`,
which took the lock again. Fixed: the creation is marked (`t_wrCreating`) and `wall_relief_on_create` skips textures a
shader cannot read. `run_wall_relief_emu.bat` now hooks the device's CreateTexture2D as the plugin does, with a 30 s
watchdog (it fails without the fix). VERIFIED in game after the fix (log): 26 listed textures found, heights built for 10,
about 860,000 wall draws with the march, none skipped for want of Fox's projection. W5 (first part): the end-user menu's
WORLD page has "3D Walls (WIP)" (on / off, with a work-in-progress note; Intensity LOW / MEDIUM / HIGH = strength 0.5 / 1
/ 1.6), saved to `[wall_relief] visual` / `strength` (kept by deploys); the developer controls are a collapsed
"WALL RELIEF (WIP, ADR-0062)" header above LIGHTING V1. Still open: the human's verdict on the look and the slider values, the frame time, `_nc`.

---

## ADR-0057 — Reflection strength: one environment-BRDF weight for every reflection, specular occlusion from ray visibility, diffuse energy balance

**Status:** proposed 2026-10-22; amended 2026-10-23 (no rays, ADR-0060: amendment 1; the reflection in the combine, AO-based occlusion, optional own SSR: amendment 2); nothing built. The title predates ADR-0060: occlusion is screen space since amendment 1. Human: "Draft the reflection-strength upgrade (environment BRDF + specular occlusion + diffuse energy) as a proposed ADR, queued after ADR-0056. No code yet." (ADR-0053 stays reserved by the world-state proposal.)
**Date:** 2026-10-22
**Phase:** 5 (lighting & PBR): the "Indirect specular" owner of ADR-0044's light budget; materials thread (`analysis/materials.md` "Fox vs modern PBR").

### Context

- **Fox's reflection weight** (VERIFIED: DXBC of `SunLight_DL_CS_ES_ps` / `SunLight_DL_ES_ps`, our emulator-matched copies in `sun_light_ps.hlsl`; `analysis/rain_combine_distant_sun_recon.md` rows 13-14): `env = skyMap(R, rough) x cPSLight[3] x specColour x specMap x lut1(N.V, max(F0, cPSLight[2].z)) x (1 - r) / 2`, added to the specular light as `max(sunShadow, cPSLight[2].x) x cPSLight[2].y x env`.
- Against a split-sum environment BRDF (Karis 2013) on the same reflected light, that weight keeps **3-44 %** (`tools/env_brdf_vs_fox.py`: terrain 3-13 %, rock 11-41 %, skin 12-34 %, rifle 21-44 %, straight-on to grazing). The `(1 - r) / 2` goes to 0 at r = 1, where a real rough surface still reflects ~2-5 % of a blurred sky. Least is kept on the rough surfaces that fill a field frame (66 % of pixels above r 0.75).
- **Occlusion is the sun shadow:** open shade (sky in view) loses its reflection, a covered spot in sun keeps it. The combine copy (`b94d5406d4afc98b-ps_replace.hlsl`, `hdr = aoUse * spec + ...`) also multiplies all specular by the AO, the sun's highlight included.
- **The same weight is copied in three places:** the sun pass ES (near) and its distant copy (`MGSVCS_SUN_DISTANT`, ADR-0044 S5); R1 `rt_refl_cs.hlsl` (change = reflectance x (L - sky) x hit share; only roughness <= `ray_refl_max_rough` = 0.6, so terrain never gets ray reflections); the archived `voxel_refl_cs.hlsl`. A stronger weight must move them together, or R1's change no longer matches the sky it replaces.
- **Diffuse is not reduced** by what the surface reflects. Raising the reflection without that counts the light twice, most at grazing views.
- **Unknown (blocks the on-screen size):** the absolute scale of Fox's sky map (`x 4`, `cPSLight[3]`) against the drawn sky / the RTGI sky SH; the values of `cPSLight[2]`; how Fox's SSR (`bdfd4a5c326018e2`, after the combine, reads the material target 2183) weights its result. If it adds on top of the sky reflection instead of replacing it, a stronger sky term double counts there.
- **Why after ADR-0056:** occlusion and hit lighting must come from view-independent sources. RTGI's bent normal + sky visibility (v1 ray-output format, `analysis/rtgi_v2.md`) are stable once G1 traces W1 (off-screen occluders kept), and R1's hit light needs V1's sun visibility. Built on today's per-frame scene, this would inherit the view dependence ADR-0056 removes.

### Decision

One reflection weight in a new `src/shaders/common/env_brdf.hlsli`, used by every pass that weights a reflection. Layers behind NOW TESTING switches, default off (= Fox's weight), A/B one at a time; Fox's weight stays selectable in developer tools (keep old work).

- **E0 — measurement (offline, no game change).** Read Fox's SSR PS weight; read `cPSLight[2]` / `[3]` from captures; compare Fox's sky map in the mirror direction with the RTGI sky SH and the drawn sky; with `tools/ref_run.py` on the reference snapshots, predict what E1-E3 change (mean and p95 luminance per material class, sun and shade). **Go / no-go:** continue only if the predicted change is visible (proposal: > 2 % mean on shaded ground or > 5 % on characters). Otherwise this ADR closes as "not worth it" with the numbers recorded.
- **E1 — environment-BRDF weight.** `reflectance = specColour x specMap x (F0 x A + B)`. (A, B) come from a small table over (N.V, alpha), baked offline (32 x 32) or Karis' 2014 analytic fit. Alpha comes from Fox's roughness as in `sun_brdf.hlsli` (alpha^2 = 2 / (n + 2), n = 2 exp(7.6 (1 - r))). Fox's `(1 - r) / 2` is dropped. The spec map stays as the per-pixel multiplier: artists use it to switch reflection off (foliage 0.08-0.15; hair writes its strand term into it). HYPOTHESIS that it should stay; E0 checks per class. A `strength` blend 0..1 from Fox's weight to E1's lets the human stop in between. The same function goes in the near sun pass, the distant copy and `rt_refl_cs` (R1's `L - sky` uses the same reflectance). Hair (aniso >= 0.02) keeps Fox's weight, as the lobe swap does.
- **E2 — specular occlusion.** `max(sunShadow, floor)` is replaced by the sky visibility inside the reflection cone. That is the cone-cone intersection of RTGI's visibility cone (bent normal, aperture from sky visibility) with the specular cone (mirror direction, aperture from alpha) (Jimenez et al. 2016, GTSO). Where R1 traced, R1's own hit share is used, since R1 already swaps the blocked part for the hit's light. On rough surfaces the blocked share is filled with the RTGI bounce / light memory instead of black (HYPOTHESIS: needed against dark crevices; E0 scores both). The AO stops multiplying the sun's direct highlight, which is already shadowed (A/B).
- **E3 — diffuse energy.** In the combine, the non-sun diffuse (Fox ambient + RTGI bounce) is multiplied by `(1 - E_spec)`, with E_spec = the same `F0 x A + B`, so the added reflection comes out of the diffuse at the same pixel. Sun and lamp diffuse stay untouched (their share would be ~1-4 % and belongs with their lobes).
- **Out of scope:** the lobe (`[sun_brdf]`, done); a metallic workflow (the G-buffer has no metalness); rain's wet sheen (Fox's cube-map term in the rain combine; goes with the wet-surface work / world state); water (own Fresnel and reflections, ADR-0037); multi-scatter energy compensation.

### Build order and gates

0. Starts after ADR-0056 V1 + G1 pass their gates. E0 is offline only and may run earlier if the human asks.
1. **E0.** Go / no-go above.
2. **E1.** Emulator: strength 0 = Fox bit for bit (`tests/emu/sun_emu.cpp`, near + distant, the S5 day / night captures). Strength 1: per-material mean change within ±10 % of E0's prediction. `tools/rt_stability.py` unchanged. Human A/B in photo mode: shaded rock, grazing ground, Snake's face; noon and 18:00.
3. **E2.** `tools/rt_stability.py` <= 0.5 % (ADR-0056's gate) with the new occlusion; no dark halos at contacts (reference score). A/B under a roof edge and in open shade.
4. **E3.** Total light per material within ±5 % of the path-traced truth (`tools/ref_run.py`); A/B.

Budgets (proposed, measured into `bench_report.md`, never assumed): E1 arithmetic + one small lookup <= 0.05 ms; E2 reads the RTGI resolve output already in memory <= 0.1 ms; E3 in the combine <= 0.05 ms.

### Alternatives

- **Keep Fox's weight** (today). Consistent with the art, but rough surfaces reflect almost nothing and shade removes reflections, so the RT reflections can never show on most of a frame.
- **Only raise `ray_refl_max_rough`** (rays on terrain). At r 0.8-1, one ray per pixel is noisy and still goes through Fox's <= 4 % weight: cost without a visible gain.
- **Scale Fox's weight by a constant.** Wrong shape: the gap is 3 % on terrain but 44 % on a grazing rifle, so smooth surfaces over-brighten before rough ones change.
- **Local reflection probes** (cube maps captured in the world): what engines use without rays. R1 and the light memory already see the real scene; probes would be a third reflection source to keep consistent. Rejected for now.
- **Build before ADR-0056.** Possible on today's RTGI visibility, but it inherits the view dependence (off-screen occluders missing) that ADR-0056 exists to remove.

### Consequences

- Every reflection (sky map, R1 rays) goes through one weight. Later sources (S1-lit hits, wet surfaces) plug into the same function.
- Expected look (HYPOTHESIS until E0): rough ground in shade and at grazing angles gets a faint sky-tinted sheen; characters and gear reflect more; open shade keeps its reflections.
- It changes Fox's authored balance. Where artists tuned around `(1 - r) / 2`, some materials may read too glossy. The guards are the strength blend, the per-class E0 numbers, and Fox's weight as the default.
- Touches files the lighting session owns (sun pass, combine, `rt_refl_cs`): stage own hunks only (shared tree).

### Amendment 2 (2026-10-23): the reflection moves into the combine; occlusion from the AO we have; optional own SSR

Human: "Write amendment 2 to ADR-0057: environment reflection moved into the combine, E2a Frostbite occlusion from the AO
we have, E2b bitmask cone only if needed, optional E4 own SSR after E0. No code."

**Why amendment 1's E2 source does not hold (VERIFIED, code + game log):**
- Our GTAO makes no bent normal. It writes one occlusion value into the game's SSAO slot, and the game's blur / upsample
  chain carries nothing else (`5d24a5d512d7ed88-ps_replace.hlsl` header).
- Since 2026-10-23 the game has not bound its SSAO PS in any session (FINDINGS "GTAO missing..."). The combine then uses the
  stand-in: the bitmask AO from the screen-space GI pass (ADR-0014 amendment, untested in game).
- The sun pass sums the sun's highlight and the sky reflection into one specular light buffer (o1). The combine cannot tell
  them apart, so today it multiplies both by the AO (`hdr = aoUse * spec + ...`), on top of the sun-shadow scale the sky
  term already carries.

**Decision changes:**

1. **The environment reflection moves into the combine** (`b94d5406d4afc98b-ps_replace.hlsl`, our copy).
   - With the switch on, the sun pass skips its ES term, near and distant. The combine adds the reflection for every
     distance from one formula (E1's `env_brdf.hlsli`). With the switch off, the sun pass keeps Fox's term unchanged:
     Fox bit for bit.
   - The combine then has everything in one place: the AO (GTAO or the stand-in, whichever ran), the screen-space bounce,
     and the sun-split targets the contact-shadow path already gives it (t15 sun-only diffuse, t16 applied darkness).
   - It needs the sky reflection map, the material table and the Fresnel LUT bound at the combine, plus the sun
     `cPSLight` rows 2-3. The archived R1 (`rt_refl_cs`) captured and bound exactly these, so the plumbing exists.
   - **The combine adds the reflection only where the game drew a sun variant with it** (`SunLight_DL_CS_ES_ps`
     `94ebfbaef8847e35`, `SunLight_DL_ES_ps` `ed19abbea3709f3e`). Fox draws versions without it (`88bb7688e2536007`,
     `5be2263f291b5ed3` in rain); the plugin already knows which hash drew.
   - E1's interim occlusion, before E2a: Fox's `max(sun visibility, cPSLight[2].x)`. The sun visibility reaches the combine
     through the sun-split path (a value added there); where there is no split (contact shadows off), visibility = 1.
     The exact channel is a build detail. HYPOTHESIS that it fits the existing R8G8 darkness target or its sibling.
2. **E2a: specular occlusion from the scalar AO** (Lagarde & de Rousiers 2014, "Moving Frostbite to PBR",
   `computeSpecOcclusion`):
   - `SO = saturate(pow(N.V + AO, exp2(-16 alpha - 1)) - 1 + AO)`, with alpha from Fox's roughness as in E1 and AO =
     `aoUse` (GTAO, the bitmask AO, or both, per `[gi] ao_source`).
   - It replaces the sun-shadow scale for the reflection only, and the reflection is no longer multiplied by the AO a
     second time.
   - No bent normal, no new pass, a few instructions.
   - The direct highlights left in the light buffer (sun, lamps) keep today's AO multiply. Dropping it for the sun's
     highlight stays a separate A/B, as in the decision.
3. **E2b: the bitmask cone, only if E2a fails its gate** (A/B or the reference score shows wrong reflections beside walls
   or under overhangs: scalar AO has no direction).
   - Inside `ssilvb_cs.hlsl`, each slice projects the reflection direction and the specular cone (aperture from alpha)
     into its plane, and counts the free sectors of its `globalOccludedBitfield` inside that range. Averaged over the
     slices, written as one extra half-res value, upsampled like the bounce.
   - This is our extension, not part of the SSILVB paper. Its constant thickness should halo less behind a character than a
     horizon method (HYPOTHESIS).
   - It only exists while the GI pass runs (GI SCREEN-SPACE, or the AO stand-in). Otherwise E2a is used.
4. **E4 (optional): our own screen-space reflections, decided after E0.**
   - Built only if E0 shows the game's SSR (`bdfd4a5c326018e2`) is the weak point: it adds on top of the sky reflection,
     its artifacts dominate once E1 is on, or its roughness cutoff hides E1.
   - River v3's verified march (`WSsrTrace`) on solid surfaces, weighted by E1's reflectance, with amendment 1's
     hidden-hit test and the sky map filling misses. In the game's SSR slot; the game's SSR stays selectable.
   - It matters most for wet surfaces (rain, the wet-surface work).

**Order and gates (replacing the amendment 1 queue):** E0 -> E1 -> E2a -> (E2b if needed) -> E3 -> (E4 if E0 says).
Nothing waits on another ADR; it starts when the human picks it.
- E1 with strength 0 in the combine matches the sun-pass term to rounding, offline on captures. Today `sun_emu.cpp`
  covers only the sun pass, so the combine needs an emulator first.
- E2a / E2b: stability as ADR-0061's X0 (`tools/sss_score.py --stability`, a 1-pixel depth move): <= 0.5 % of pixels
  change by more than 0.25. A/B with Snake in front of a wall (halo), under a roof edge and in open shade.
- Ray-based checks (`tools/rt_stability.py`, RTGI comparisons) are dropped.

**Budgets (proposed, measured into `bench_report.md`):**
- E1 in the combine <= 0.1 ms (a sky map, material table and LUT read per full-res pixel).
- E2a ~0.
- E2b <= 0.2 ms.
- E4 <= 1.5 ms (the SSR budget in `.cursor/rules/40-testing.mdc`).

---

## ADR-0055 — Photo mode lens blur: our own depth of field in place of Fox's DOF_0_ImageBlend

Date: 2026-10-21. Status: built, off by default ("Lens blur: GAME'S"), untested in game. Human 2026-10-16: "we can build a specific one just for that, no need to be the same"; 2026-10-21: "yes, build the photo mode dof pass". Design and evidence: `analysis/dof_recon.md` sections 4, 7 and 10.

**Why.** Fox's gameplay DOF is an 8-bit, 1/4 and 1/8-resolution, unweighted gather. In gameplay it has far radius 0 and an 18 % far blend. That gives clipped grey bokeh, haloes around in-focus edges, a grass smear, and almost no background blur whatever the aperture. Those flaws are structural, so tuning Fox's parameters cannot fix them.

**Decision.**
1. **Slot:** Fox's last DOF draw, `DOF_0_ImageBlend` (`223322ed5a0638a2`), recognised at CreatePixelShader. In HookDraw, while photo mode's DOF is on with Lens blur = PHOTO, our passes draw into Fox's target and Fox's draw is skipped. The bloom and grade still follow, so the result is graded like the frame. Fox's other 7 DOF draws still run, unused. Anything missing (depth, lens, compile) = Fox's draw runs.
2. **Lens:** thin lens on a 35 mm frame. Focal length = the view's own 35 mm equivalent (12 mm x `m_projection[1][1]`), so the blur follows the framing. Focus and f-number come from the panel. The CoC is signed and monotonic in depth. The focus overlay's limits use the same model.
3. **Passes** (`src/shaders/custom/photo_dof.hlsl`):
   - prefilter at half res: linear colour, highlights expanded by an inverse Reinhard on luminance ("bokeh brightness"; Fox's image here is 8-bit, so this stands in for HDR);
   - golden-angle scatter-as-gather at half res (after D. Gustafsson 2018): a sample counts where its own blur reaches the pixel; samples behind the centre are capped at twice the centre's blur, so there are no haloes; near blur spreads over sharp pixels; optional 5-9 blades;
   - composite at full res: sharp where in focus, using the full-res CoC.
   Our own slots (b6 / b7, s6 / s7, t0..t2) and every piece of state touched are saved and put back.
4. **Menu** (photo mode > CAMERA SETTINGS, with DOF on): Lens blur GAME'S / PHOTO, Bokeh brightness, Aperture shape (round, 5-9 blades), Blade rotation, Max blur, Quality STANDARD / HIGH.
5. **Gate 1** (which DOF chain runs in photo mode) is closed by the log, not by a capture. Every 5 s in photo mode the plugin logs the ImageBlend and scatter draw counts.

**Amendment 1 (2026-10-21, human: "it changes, but it doesn't work properly"; asked for anamorphic vs spherical and for a proven algorithm).**
- **What went wrong (screenshots + log):**
  - Lamps stayed small, blocky squares instead of large discs. The 8-bit input had too little highlight energy, and the boost was folded back after the upsample, which made the stair steps.
  - Fox's bloom and lens flare are built from the sharp image before the DOF and added after it, so they pasted sharp shapes back on top.
- **Gate 1 is closed:** photo mode runs the gameplay chain (about 130 ImageBlend draws per 5 s, 0 scatter), and v1 ran every frame.
- **v2:** a port of **Otis_Inf's CinematicDOF v1.2.10** (OtisFX, BSD-2, notice kept; scatter-as-gather after Jimenez 2014 / Nilsson 2012, for LDR screenshots), in `src/shaders/custom/photo_cdof.hlsl`: CoC, near tiles, near CoC blur, pre-blur, far and near ring blurs, tent filter, combiner, post smoothing.
  - Adapted: real thin-lens CoC in pixels; procedural N-blade aperture; anamorphic factors from Squeeze / Cat's eye; "Real highlights" = Fox's scene-alpha HDR luminance (sqrt(L / 32)) above white.
- **New slot:** before Fox's bloom extract (`c852433179703ced`, its first full-res draw). The scene is copied, blurred and written back, so the bloom and flare follow the blur and the alpha still has Fox's HDR. ImageBlend becomes a pass-through (`ps_copy`). If the bloom slot is missed, the whole blur runs at ImageBlend instead.
- **Output alpha:** Fox's value where the image is sharp, the blurred luminance where it is blurred.
- **v1** (single pass) is archived: `[photo] dof_v1 = 1`.
- **Offline GPU test** (`tests\emu\run_photo_cdof_emu.bat`, the plugin's own `pd2_run` on the campfire capture), 1080p on an RTX 4060 Laptop:
  - bright, clean round fire bokeh, no stair steps;
  - Squeeze 1.8 gives tall ovals, 6 blades a hexagon;
  - STANDARD about 12 ms, HIGH about 67 ms.

**Checks:** fxc with warnings as errors (gather compiles in 0.12 s). `tests/emu/photo_dof_preview.py` is the same three passes in numpy on the campfire capture, with depth rebuilt from Fox's own DOF ratio. At 135 mm, f/1.4, focus 25 m: a bright fire bokeh, a clean foreground blur, no haloes. A faint dotted texture shows at STANDARD; HIGH uses more samples. **Open:** cost at 1440p (STANDARD / HIGH) and the in-game look.

---

## ADR-0054 — Ground relief: real bumps on the terrain from Fox's own normal maps, carved down on the footprint tessellation path

**Status:** accepted, built 2026-10-20 (human: "This won't impact lighting, we can work on it... let's try it"); off by default (`[ground] relief = 0`), UNVERIFIED in game. (ADR-0053 is reserved by the world-state proposal in `analysis/world_state_research.md`.)
**Date:** 2026-10-20
**Phase:** world extras, beside ADR-0043 (footprints)

### Context

FINDINGS "Ground relief from the terrain textures" (2026-10-19): Fox's terrain has no height texture (the normal atlas uses A and G only; the other channels are constant). A height rebuilt from the normals by FFT integration is physically right on the sand-ripple layers (29 cm apart, 2 cm high); with the slopes clamped at 2 (63 deg: compressed normals lying flat made 1-2 m spikes) every layer comes out between sigma 0.56 cm (sand) and 3.4 cm (rock slabs). One texture repeat is 4 m (Afghanistan, `m_materials[2]` = 2048). Since ADR-0043 amendment 4 every terrain draw near the camera (depth pre-pass, colour pass, sun shadow) already goes through our VS + HS + DS (`[ground] tessellation = 1` by default since 2026-10-17). Fox's road decals (`NewTerrain_Decal`, reversed Z GreaterEqual, depth write on, no bias) sit on the same flat heightmap.

### Decision

1. **Height build on the GPU, in memory only** (`ground_relief_cs.hlsl`, nothing written to disk, no game file touched): when the plugin first sees Fox's normal atlas (terrain PS t1) it rebuilds one layer per frame: slopes (gx = -nx/nz, gy = +ny/nz, |g| <= `relief_slope_max`) -> DFT (exact for the 480-texel period of a tile, no power of two needed) -> integration with a high-pass (wavelengths above `relief_cutoff` x repeat removed: 1 m) -> inverse -> **carve**: h' = smooth-min(h - `relief_top` x sigma, 0). Result: an R16_FLOAT array (one slice per atlas layer) with mips, in texels. A new atlas (other map, texture setting) rebuilds it.
2. **Carve only (h' <= 0).** The ground only goes down: road decals (flat heightmap, GreaterEqual) always draw and keep roads flat in depth; nothing Fox placed on the ground (grass roots, props, feet on the collision ground) is buried. Cost: things can float up to the trough depth (about 1-3 cm on sand and dirt).
3. **Displacement in our domain shader**: Fox's two strongest layers and weights at the vertex (replica of `NSelectMaterials`, as amendment 5's contact pass), heights blended like Fox blends albedo, x per-map per-layer gain (`relief_afgh` / `relief_mafr`, default 1 = the normals' own amplitude) x `relief_strength`, clamped to `relief_max`, faded out between `relief_near` and `relief_far` from the camera, along world up. All three passes use the same code (`precise`), so the colour pass still finds the pre-pass depth (EQUAL).
4. **Tessellation by distance**: edge factor = edge length / max(`relief_edge`, distance x `relief_edge_per_m`) inside `relief_far`, max with the print factor; partitioning changed from integer to fractional_odd (no popping as the camera moves); patches outside the current pass's view (with the carve depth as margin) get factor 0 (culled) - Fox draws the whole 64 m near patch.
5. **Latch**: relief live for a frame only when the tessellation stages are live, the atlas is rebuilt and Fox's terrain tables / constants are captured; latched at the camera-velocity draw like the tessellation switch. Works with footprints switched off (relief-only frame: prints off, same latch). Needs Fox's Motion Blur on (same hook).
6. Toggles: `[ground] relief` (default 0, NOW TESTING row in the developer tools), the parameters above, debug view none (the displaced depth shows in every depth-based effect).

### Verification

Offline: (1) `tests/emu/run_relief_emu.bat` runs the build CS on the exported atlas and compares every layer with the numpy reference (`tools/relief_reference.py`, same maths); (2) `tests/emu/run_terrain_tess_emu.bat` test C on exported terrain patches of `phase2a_field_exhigh`: relief on -> carve only (never nearer than Fox's ground), zero holes for the EQUAL colour pass, relief off = Fox's depth (test A), triangle counts. In game: log line `ground relief built` (layers, ms) and `ground relief live`; human A/B on sand, dirt and rock, roads still drawn, no holes / flicker, frame time.

### Rejected

Parallax occlusion mapping now (needs our own copy of Fox's terrain pixel shader; breaks down at the low grazing view of third person; can come later for pebbles under ~3 cm). Height from albedo brightness (flat on the ripple layers, which have one colour). Mean-centred bumps (hide road decals where the ground rises). A CPU FFT (BC3 read-back and decode, worker thread; the GPU DFT is < 1 ms per layer).

### Amendment 1 (2026-10-20, human after the first test: "works surprisingly well on Afghanistan"; "pushes stuff down: won't that make things float?"; "dark squares with sides and corners in 3D geometry"; "add a POM option so users can choose")

1. **Dark squares = sun shadows (fixed).** Fox draws terrain into the sun-shadow map with front faces culled and no depth bias (EID 9943.., FINDINGS), which only works for ground that is smooth at shadow-texel size. Carved dimples put their sun-away walls into the map and the ground round them tested as shadowed: the finest cascade went dark, its border the straight edge (human screenshots 2026-10-20 13:23). The relief now stays out of the sun-shadow pass (`NewTerrain_Shadow_vs` draws get an all-zero cRelief): the map keeps Fox's ground, and the shadow pass keeps Fox's triangle count. Small-scale shading of the bumps comes from AO / ray-traced light. Correction (same day, measured): Fox's terrain shadow draws write 0 texels (the map holds no ground), so the cause of the squares is not shown; see FINDINGS. The later 3D-only grey ground with dark blobs (Africa) points at the effects that read depth (AO, contact shadows, ray sun shadows over Fox's flat copy); A/B pending. Open: the ray-traced light's own copy of the terrain (vx_after_draw re-issue) is Fox's flat ground, so deep carves may be a little darker in ambient (lighting session's code, untouched).
2. **Centred bumps, roads kept flat.** `relief_balance` (default 1 = centred: lift = balance x top x sigma per layer, read back after the build; 0 = carve only). Things float at most half as much and sink a little into bumps instead. Roads: Fox's road decals (`NewTerrain_Decal`) are drawn again from above into a 1024^2 world mask (5 cm, 51.2 m round the camera) during the G-buffer pass; the next frame's domain shader flattens the relief on it and 15 cm round it. The decal VS's position math is the terrain's (rows 4..7 x m_viewWorld), so rows 4..7 := orthographic x inverse view lands it from above; Fox clips each road segment by four planes in the camera's clip space (VS b7), which a small compute pass moves into the top-down clip space per decal (`relief_roadtop_matrices` in `mgsvcs_ground_relief.h`, `cs_planes`). Verified on `bike_straight` (road under the camera): Fox 599,756 road pixels; carve only 599,756; centred + mask 599,754; centred without mask 426,764 (29 % of the road hidden: the reason for the mask).
3. **Parallax mode** (`[ground] relief = 2`, menu `PARALLAX`): Fox's two terrain pixel shaders ported (`ground_terrain_ps.hlsl`, matches Fox's three G-buffer targets on all 226 colour patches: albedo bit for bit, 1 / 3 px at 1 / 255 in the others) with a parallax occlusion march through the same relief array (carve heights; `relief_pom_steps`, `relief_pom_travel` caps the sideways shift at grazing views). Swapped in at terrain colour draws, with or without our tessellation path; the depth pre-pass and EQUAL test are untouched. Checked against the geometry mode as ground truth: where the carved geometry changes the picture, parallax is closer to it than Fox's flat ground (mean difference 27.6 vs 38.2); flipping either axis or both makes it worse (33.4 / 32.1 / 34.0).
4. Menu: WORLD > Ground relief = OFF / 3D GEOMETRY / PARALLAX (saved as `[ground] relief` 0 / 1 / 2, kept across deploys); developer tools: balance (geometry), steps and sideways limit (parallax).
5. Rocks (human: "could we do the same to some rocks?"): answered, not built. Rocks are models drawn by about a dozen Fox model shaders (mainly `fox3ddf_blin_clone`, 19 instanced draws, ~1 M indices in the field capture), each with its own textures and UV seams (displacement opens cracks along seams); a separate thread, starting with recon and parallax on the rock pixel shader.

### Amendment 2 (2026-10-20, human A/B: "it's only fixed when I press the rtgi"; "Ground Detail an on/off switch; when on, below it the technique (pom or tessellation) and intensity")

1. The 3D-only grey ground with dark blobs comes from Global illumination RAY TRACED: contact shadows off and AO off change nothing; SCREEN-SPACE clears it (screenshots 20261020160313 / 160315). The ray pass keeps Fox's flat terrain, and points the relief puts below it are darkened. Fix on the lighting side: rt_lift (rays start above Fox's flat ground), built by the lighting session, deployed with its next round.
2. Player menu, WORLD: **Ground detail** OFF / ON; when on, **Technique** POM / TESSELLATION and **Intensity** LOW / MEDIUM / HIGH (relief_strength 0.5 / 1.0 / 1.6). Saved as [ui] ground_detail / ground_detail_tech / ground_detail_intensity; [ground] relief and relief_tech (new: the technique kept while off) follow.

### Amendment 3 (2026-10-20, human at an Afghanistan river: "it shows the textures I mentioned")

The river cobbles (under the water and on the bank) are terrain: class 21 in plugin snapshot 20261020_225327, which in Afghanistan is layer 14 alone, but layer 14 in the field capture's atlas is dark soil. So the atlas layers hold other ground at the river, and the log shows no rebuild between the field and the river: LIKELY Fox rewrites the atlas in place. The relief would keep the old area's shapes. Each layer now gets a fingerprint (`cs_probe`: 64 mip-0 texels) when it is built; every 120 footprint frames all layers are probed again, and a layer that changed is rebuilt (one per frame, ~2 ms), then the mips and sigmas are refreshed. This also covers higher mips streaming in after the first build. Log: `ground relief: Fox rewrote atlas layer(s) ... rebuilding` / `rewritten layers rebuilt`. Offline: `run_relief_emu.bat` copies layer 3's tile over layer 14 in a copy of the atlas: only layer 14 is flagged, and its rebuild equals layer 3's slice exactly.

**Read-backs fixed (2026-10-21, 7b19461):** Fox records the footprint frame on a deferred context, where `Map(READ)` always fails. No `ground relief sigma per layer` line was ever logged, so until then the lift stayed 0 (carve only: `relief_balance` had no effect in game) and this amendment's fingerprints never came back. The copies stay on the frame's context; `ground_after_execute` (HookExecuteCommandList) maps them on the immediate context 6 footprint frames later.

### Amendment 4 (2026-10-21, human: "pom seems to be more detailed regarding how the tiny little pebbles are highed, while in tesselation seems more random")

The triangles are never finer than `relief_edge` (3 cm), the GPU splits a patch edge at most 64 times, and the domain shader reads the heights blurred to the triangle size (lod = log2(spacing / texel), 0..4) so they do not flicker: pebbles of 1-3 cm come out as lumps that only roughly follow the painted ones. Denser triangles were rejected: about 0.5-1 cm triangles would be needed (1-3 px each, several times the shading work), and the 64-split limit caps them on Fox's large patches. Decided with the human: **TESSELLATION = real geometry for the big shapes + a parallax march for the finer detail; POM stays its own option.** On the tessellated colour draws our port of Fox's terrain PS is swapped in with `RELIEF_POM_DETAIL`: it marches only the residual depth (the pixel's own lod minus the geometry's lod). Stored heights are <= 0, so the detail can rise above the triangles by at most the blurred depth; the ray starts 1.25 x that far above them and the crossing is refined by 4 halvings. `[ground] relief_tess_detail` (1, developer tools checkbox for A/B). Not covered: the road mask (the geometry is flat under road decals, the march is not; the decal hides the terrain there). Offline (`run_terrain_ps_emu.bat`, phase2a field, 226 colour draws): where today's triangles miss the finest geometry the tessellator gives (87,796 px), the mean albedo difference to it drops from 27.4 (triangles) to 21.7 (triangles + detail; parallax alone 30.1); closer on 56.3 %, clearly worse on 4.6 %. GPU cost not measured yet.

---

## ADR-0052 — Strand hair in game: lit strands written into Fox's light buffers right before its lighting combine

**Status:** archived 2026-10-17 (amendment 2), with ADR-0048 / 0049: [hair] enable = 0, developer tools > Hair (archived) only. Built 2026-10-16 (human: "go, do the in-game version").
**Date:** 2026-10-16
**Phase:** side project "Snake's hair" (analysis/hair_strands_plan.md phase 2), after ADR-0048 / 0049

### Context

Phase 1 (debug lines, passed in game) grows a groom from Snake's hair cards. The lit look was built offline (tests/hair_strands_gpu_check.py: hair_strands.hlsl on captures, calibrated against the game's own hair in real sun). Recon (bike_turn, 2026-10-16): Fox's lighting combine (b94d5406d4afc98b, DR_VolFog_TppTonemap_ps) also fogs and tonemaps (output 8-bit), its inputs are albedo t8, diffuse light t9, specular light t10 (both R16G16B16A16, the sun pass's two targets) and depth t11. The plan's H5 (a hook inside our combine copy, the lighting session's file) would only work while that copy is live.

### Decision

1. Characters, not Snake only: every fox3ddf_hair_ps draw belongs to the character whose hair texture (t0) it reads; its draws are learnt over 3 frames, then streamed out into its own region of one buffer (4 characters x 4096 triangles), read back, baked (hair types from the painted length; Snake's known meshes keep their exact tables). A new draw (another mesh) relearns.
2. In STRANDS mode the cards stay out of the G-buffer (still in the shadow pass) while the strands are drawn.
3. At Fox's first sun draw of a frame: the diffuse light buffer is copied (light before the sun) and cPSScene rows 0-23 / cPSLight rows 0-8 are copied (their bound ranges) for the sun's direction and colour.
4. Right before Fox's combine: per character cs_points, deep opacity map, lit strands into an HDR target, the hair's opacity at the surface; then ps_compose writes into Fox's own light buffers: diffuse = (ambient x occlusion + sun x hair shadow) x uncovered share, specular = specular x hair shadow x uncovered share + the strands' light. Fox's combine (or our copy of it) then fogs, exposes, tonemaps and grades the hair like everything else; no change to the lighting session's shaders.
5. Sculpted hair (ADR-less offline work: hair modelled into a head mesh) stays offline: the texture detector also fires on Snake's stubble and on clothing drawn with the skin shader.

### Consequences

Every effect after the combine sees the hair; fog on the strands is Fox's. Cost ~3 ms per close-up character (no level of detail yet: performance after the look, human 2026-10-12). Strands have no object velocity of their own (the skin under them moves the same way). Card shadows from Fox's shadow map and our hair shadow both darken the scalp (watch for too dark). Verification offline: hair_strands_emu runs the same shaders incl. ps_compose on materials-frame2406.

**Amendment (2026-10-17, first human test: "working, but the colour is wrong, Snake shows as blond; too few lines, parts of scalp without hair", screenshots in the ACC interior):** the log shows everything ran (Snake's known mesh, 59,998 strands baked in 4.5 s, lit pass at 2560x1440, ~1.05 M segments). Cause: with the cards left out, the scalp shows between strands, and strands more than 1.5 cm from the skin took the sun by their own normal (no world shadow: the hull's shade did not reach them) -> golden. Fix (built, deployed when the game is closed): `[hair] strand_undercoat = 1` (default): the game's hair cards stay drawn under the strands - full coverage, and each strand's ambient / sun at its root then come from the lit card (the game's own light and shade); depth tolerance 2 cm (strands under the outer card still show); light-through (TT) also gated by the sun at the root. Offline `--undercoat`: `undercoat_compare.png`. Open: Fox's shadow-map lookup for strands far from any surface (the lighting session's cascade code).

**Amendment 2 (2026-10-17, human after the helicopter retest: "that's not working properly. Let's archive everything hair related and commit for now"):** the second test (helicopter) showed no difference between OFF and STRANDS: the ACC frame has no Fox sun pass and the lit pass waited for one (log: shaders ready, never "lit strands drawn"). A no-sun fallback was added (the combine's own t9 / t10 as the light; `hs_light_at_combine`) but not tested. Archived with soft edges / highlights / glow (ADR-0048 / 0049): the end-user menu's HAIR rows and their saved [ui] keys are gone, `[hair] enable = 0` by default (no hair hook installed), every switch kept in the developer tools section "Hair (archived)" (mgsvcs_hairgroom.h `hair_menu_section`, needs enable = 1 and a restart). Nothing removed: code, shaders, offline tools and the plan stay. Open when it comes back: the look outdoors (blond, scalp), interiors (no-sun path untested), sculpted hair, LOD.

---

## ADR-0051 — Grass that bends and stays flattened: Fox's grass vertex shader ported, bent by the footprint contact map

**Status:** ARCHIVED 2026-10-17 (human: still not working after amendment 1; "remove that functionality for now"): off, menu entry in a collapsed 'Archived' node, code kept. Was: accepted, built + deployed 2026-10-16 (human: "do the 3" = grass from the footprints follow-ups), off by default, untested in game
**Date:** 2026-10-16
**Phase:** 8 (world extras), on the ADR-0043 contact map

### Context

Fox's grass is one instanced vertex shader (`fox3ddf_fast_wave2_clone_vs` 1bd79dceb3e4db32, PS 6910…): a small card mesh drawn up to 264 times per draw from a 3 x 4 instance matrix, with its own wind sway weighted to the blade tip (FINDINGS "Grass vertex shader"). Grass draws only into the G-buffer: no depth pre-pass, no sun-shadow draw, no object velocity. So one VS swap reaches all of it.

### Decision

1. Port the VS exactly (`src/shaders/custom/ground_grass_vs.hlsl`), proven against Fox in `tests\emu\run_grass_vs_emu.bat` (all outputs identical on 4 draws, 8,000+ vertices).
2. GRASS_BEND: after Fox's wind, rotate the whole blade about its root (the instance origin) by up to `grass_angle` (1.2 rad), away from the most pressed side (gradient of the trample field round the root, radius `grass_radius`); on a flat trail a direction hashed from the root. Normals and tangents rotate with it, so lighting follows.
3. Trample field in the footprint compute pass (ground_prints.hlsl): a body part below `block_height` above known ground that moves (object motion > 0.75 px) or stands on ground seen free presses a 30 cm disc; it decays over `grass_recover` (30 s). Wind-swayed trunks barely move at their base and never stand on free ground, so they do not flatten the grass round them.
4. Plugin: Fox's grass VS captured by hash, ours swapped in at its draws inside the DLAA jitter scope (same input / output signature, Fox's input layout and PS stay), switch latched once a frame. `[ground] grass_bend` off by default (one layer at a time).

### Consequences

Grass writes no object velocity, so DLAA has no motion vectors for the bend (same as Fox's own wind): possible slight smear while blades move. Trample needs known ground under the grass: in grass so dense that the terrain is never visible, nothing bends.

---

## ADR-0050 — Cutscene lens test: Fox's own HDR bokeh switched on, and oval (anamorphic) bokeh, both off by default

**Status:** built + deployed 2026-10-16, bit-exact in capture replay (switches off), UNVERIFIED in game (both switches off by default).
**Date:** 2026-10-15
**Phase:** side project "depth of field" (`analysis/dof_recon.md` section 8; FINDINGS "Depth of field")

### Context

Recon of the human's cutscene captures (`captures/inbox/dof_cut_frame*.rdc`, 2560x1440) found that cutscenes do not use
the gameplay DOF. They run a separate sprite-scatter bokeh chain, `DOF_Scatter*`, at half resolution in RGBA16F
(bake `971f77fd83bf5c66` ... final `7e121273c301f9d1`). Two facts make a cheap test possible:

- **HDR bokeh is already in Fox's bake shader, switched off.** `ColorDecode` in `DOF_ScatterBakeFirst` rebuilds HDR from
  the scene alpha (`a^2 * MAX_LUMINANCE`) and rescales the colour when that is >= 1, capped by `localParam[2].y`. The cap
  is 0 in all six analysed shots, so out-of-focus highlights stay LDR (dull grey discs).
- **The bokeh shape is a round quad.** `DOF_ScatterSprite_vs` (`786feb31ca8af0d0`) sizes each sprite as
  `offset * scaleFactor * localParam[2].xy` (per-pixel NDC steps, same in x and y). Its energy is normalised by
  `pi r^2 * 0.93`. The PS maps a round 64x64 aperture texture across the quad, so a taller quad gives an oval disc
  with the same texture.

**Amendment 1 (2026-10-17, human screenshots: grass round every bush turned dark and spiky with the bend on):** wind-swayed bushes and shrubs write object velocity, so the screen trample marked the grass round them. Now foliage pixels (class 43 or RT2 translucency > 0.25) never press grass or ground (they still keep their cells from counting as free), the from-below replay skips the alpha-cut velocity VS (GBufferMaskedVelocity: leaves), and the default bend is 0.9 rad (1.2 laid the blades flat enough to turn dark).

Kojima's cinematic camera work is the motivation for anamorphic. We have not confirmed any statement of his about
anamorphic lenses, so the look is judged by eye, not matched to a reference.

### Decision

Two independent switches, both **off by default** (one layer at a time), in a new `[cutscene_lens]` ini section and the
Image menu ("Cutscene lens"). They only touch the `DOF_Scatter*` shaders, and gameplay never runs those.

1. **Bright bokeh** (`[cutscene_lens] hdr_bokeh = 0`, `hdr_cap = 8`).
   - Our copy of `DOF_ScatterBakeFirst` (`971f77fd83bf5c66-ps_replace.hlsl`, Fox's HLSL from the SDBG chunk, same
     signature and registers) is bound in place of Fox's at bind time (HookPSSetShader, as ADR-0049).
   - The only change: the cap reads `max(localParam[2].y, b12.hdr_cap)`.
   - b12 is bound around the draw. All-zero b12 gives Fox's math.
2. **Oval bokeh** (`[cutscene_lens] anamorphic = 0`, `squeeze = 1.6`, vertical stretch).
   - Our copy of `DOF_ScatterSprite_vs` (`786feb31ca8af0d0-vs_replace.hlsl`) is bound in place of Fox's at bind time,
     through HookVSSetShader (already hooked: `t_lastVs`).
   - It multiplies the quad's y extent by `squeeze`, and `cocAreaSize` by `squeeze` too, so a disc keeps its energy.
   - Same b12 scheme; squeeze 1 gives Fox's math.
   - No new texture: the round aperture texture stretches with the quad.
   - Optional later: an oval texture with a brighter rim (the "anamorphic" edge), only if the plain stretch looks thin.
3. Nothing else changes: the gameplay `DepthOfField*` chain, the cutscene focus / lens data and the composite all stay as
   they are. Stronger blur, horizontal flare streaks and gameplay use are out of scope (see Limits).

### Gate 0 (before building switch 1)

The HDR rebuild only works if the scene alpha still holds the combine's luminance (`sqrt(L/32)`) when the bake reads it.
In gameplay the DOF overwrites it, and in cutscenes transparents may have written to it.

- **Check:** in `dof_cut_frame6131` and `4014`, read the alpha of the bake input (res 2146 at the `DOF_ScatterBakeFirst`
  draw). Compare it to the combine's alpha on the same pixels.
- **If it matches:** build switch 1 as above.
- **If it doesn't:** switch 1 needs our own luminance copy taken at the combine, which ADR-0044's HDR copy may already
  provide. Re-scope switch 1 then. Switch 2 does not depend on this.

**Gate 0 result (2026-10-15, `tools/rdc_dof_alpha.py`, `analysis/frames/rdc_dofalpha_dof_cut_frame6131.txt`): PASSED for
`6131`.**
- **The luminance survives.** Between the combine (EID 21813) and the bake (EID 22807), the sky draw sets alpha to 0
  on the sky (750k px) and glass changes 57k px. Everything else is untouched: 9,433 of the 9,434 HDR pixels reach the
  bake unchanged.
- **Sky gets no expansion.** Its alpha is 0, so the bright bokeh never applies to the sky.
- **The effect is modest in daylight.** The brightest pixel in this frame is a = 62/255, i.e. L = 1.9x white, and only
  0.26% of pixels exceed 1. Bright bokeh shows mostly on small lights at night.
- **4014 doesn't count either way.** It is the dusty ground shot, with no pixel above L = 0.64 at the combine. Its
  later readbacks alternated between two states and are not trusted, so the run was stopped.
- **Remaining check:** a night cutscene capture (already listed under Verification) to see real bright highlights.

### Verification

- **Offline, capture replay** (`tools/rdc_replace_test.py` with the PS / VS swap):
  - With b12 = 0, the DOF composite output is **bit-identical** to Fox on `dof_cut_frame6131` (shallow focus) and
    `4014`.
  - With switch 2 on, discs on blurred areas are `squeeze` times taller than wide (measured on an isolated highlight).
  - Mean brightness of the far image stays within 2% (the energy term).
  - With switch 1 on, pixels with alpha luminance > 1 in out-of-focus areas get brighter. Pixels in focus stay identical.
- **Capture needed (human):** a cutscene with small bright lights out of focus, e.g. a night cutscene or Mother Base
  lights behind a character. None of the current captures has them, so switch 1 cannot be judged by eye offline.
- **In game (human):** play the same cutscene with each switch on alone, then both. Check:
  - discs look oval, not smeared;
  - no flicker or edge seams;
  - no blown-out blobs. If there are, lower `hdr_cap`.
- **Cost:** two shader swaps, no extra passes. Expected cost is within noise; the bigger HDR discs may add fill on the
  160x90-480x270 sprite levels. Measure once with the frame timer (visuals first: report it, do not optimise yet).

### Built (2026-10-16)

- `src/plugin/mgsvcs_dof.h`: captures Fox's `971f77fd83bf5c66` / `786feb31ca8af0d0` at creation and swaps in our copies at bind
  time (HookPSSetShader / HookVSSetShader) only while a switch is on. `DofScope` binds b12 (`cMgsvcsDof`: x = squeeze,
  y = HDR cap) around the bake `Draw` and the sprite `DrawIndexed`, and puts Fox's b12 back afterwards. `[cutscene_lens]`
  in the ini; menu Image > CUTSCENE LENS (Bright bokeh, Oval bokeh; Advanced: Bokeh brightness cap, Oval squeeze).
- **Our copies keep Fox's operation order.** `src/shaders/replacements/971f77fd83bf5c66-ps_replace.hlsl` and
  `786feb31ca8af0d0-vs_replace.hlsl` were written from the DXBC, with every intermediate marked `precise`. Fox compiled
  without optimisation, so plain `/O3` fused multiply-adds and folded pi x 0.93. That gave +-1 level on 20,583 px of
  the final image; `precise` removed it.
- **Approach change from the Decision section.** The sprite VS change was first planned as a cbuffer patch. It became a
  shader copy instead: the replay tool can only swap shaders, so a copy is the only route that can be verified offline.

### Verification results (2026-10-16, `captures/inbox/dof_cut_frame6131.rdc`, final composite EID 23609)

- `tools/rdc_replace_test.py`, both copies, `MGSVCS_DOF_TEST_SQUEEZE=1;MGSVCS_DOF_TEST_CAP=0`: **0 pixels differ** from
  Fox at 2560x1440 (`captures/results/replace_dof_cut_frame6131_23609_{fox,ours}_off2.png`).
- **Squeeze 2** (`_oval2`): 2.4 M px change, max 44 levels. Image mean 131.92 -> 132.17 (+0.2 %): energy kept. The
  blurred background smears vertically, so horizontal edges blur more than vertical ones (vertical ovals).
- **Cap 8** (`_cap8`): 124 k px change, max 33 levels, all on out-of-focus sunlit highlights (stone tops). In-focus
  pixels and the sky are unchanged.
- Sheet: `captures/results/dof_lens_6131_sheet.png`.
- **Not yet checked:**
  - in game (switch each on alone during a close-up cutscene);
  - a night cutscene with small lights (the real test for bright bokeh);
  - clipped discs at large squeeze (Open, below).

### Open

- **Does photo mode use this chain or the gameplay one?** The planned photo-mode capture at f/1.4 answers it. If it is the
  scatter chain, both switches work in photo mode too.
- **Disc-size clamp:** the sprite levels cap `halfCoC` at `localParam[2].z/.w` (20 / 6 half-res px). A taller disc can hit
  the level's quad size limit. Check for clipped discs in the replay.

### Limits

- **Cutscenes only.** Gameplay keeps its gather DOF (halo / grass smear, recon sections 4 and 7) until a separate
  replacement.
- **Fox's per-shot settings stay authoritative.** In wide shots the CoC is under 1 px, so neither switch shows. The
  effect is visible mainly in close-ups (frames 4937, 5215, 6131).
- **No horizontal flare streaks.** They belong to the bloom / lens-flare pass (`SSLensFlarePass*`), and get their own
  ADR if wanted.
- **ADR number:** parallel sessions have collided on numbers before. If another session took 0050, renumber this one.

---

## ADR-0049 — Hair shading: our copy of the hair G-buffer shader (second highlight, backlight glow), no lighting file touched

**Status:** built 2026-10-14, Fox-exact in capture replay, UNVERIFIED in game (both switches off by default).
**Date:** 2026-10-14
**Phase:** side project "Snake's hair" (after ADR-0048)

### Context

`fox3ddf_hair_ps` (`d5e8cbe4ed6207cf`, analysis/materials.md "Hair") bakes ONE Kajiya-Kay highlight for ONE light
(`m_dominantLightDir`) into RT2.y; the sun / lamp passes multiply it by a broad flat lobe. Hair translucency (RT2.w) feeds
only Fox's wrap term `max(t * m.w, N.L + t (1 - N.L^2))`, and the material table's hair translucency scale is 0
(idx 129 row 0 .w), so there is no backlit glow. The lighting session owns the sun / lamp shaders (ADR-0044), so a per-light
strand highlight there is out of reach for now.

### Decision

1. `src/shaders/replacements/d5e8cbe4ed6207cf-ps_replace.hlsl`: Fox's shader rewritten from the DXBC, same signature and
   registers, plus `cMgsvcsHair` at b12. All-zero b12 = Fox's math. Bound in place of Fox's at bind time (HookPSSetShader ->
   `hair_bind_ps`; `t_lastPs` stays Fox's so the draw still knows it is hair), b12 bound around the draw (`HairEdgeScope`).
2. **Highlights** (`[hair] highlights`, menu Image > Hair highlights GAME / IMPROVED): textbook Kajiya-Kay on the strand
   (binormal) shifted along the normal by `g_tex_shift` (Scheuermann 2004) with Fox's exponent, plus a second, wider highlight
   shifted the other way (Marschner TRT), strength 0.35 x the hair's brightness x shift-texture variation. RT2.y is one 8-bit
   number: the second highlight cannot be coloured (said so in the menu help).
3. **Backlight glow** (`[hair] glow_on`, menu Image > Hair backlight glow): translucency = max(texture, 0.8 x
   saturate(-V.L)^4). Fox's wrap term then lights the hair only near the silhouette (N.L ~ 0), with the sun shadow; the
   camera-facing side (N.L ~ -1) gets nothing extra. Also softens lamp terminators on hair and lightens contact shadows there
   (both read RT2.w).
4. Works with any anti-aliasing. Advanced sliders: highlight strength, second highlight, glow strength, glow sharpness.

### Verification

- Capture replay (`tools/rdc_replace_test.py`, `materials-frame2406`, EID 1984, new `MGSVCS_ALL_TARGETS=1`): with b12 = 0, RT0,
  RT1 and RT2 are **bit-identical** to Fox over the whole 1920x1080 frame. With the look on, only RT2.y changes, and only on the
  29,864 hair pixels.
- Light lab (offline-only `MGSVCS_HAIR_FAKE_L`, `captures/results/hair/hair_light_lab.png`): side light: highlight mean on hair
  0.019 (Fox) -> 0.028 (ours), same placement plus a faint second band; backlight: translucency 0.115 -> 0.369.
- `tests\emu\run_hair_emu.bat`: our copy builds through the same compile path; bound only for the hair shader, only while a switch
  is on; b12 holds the settings during the draw and Fox's b12 is restored.
- Not verifiable offline: the lit result. The captures have no sunlit close-up (2406 is indoors, lit from the front; 3483's
  soldier is far). In game: pending.
- **Amendment 2026-10-14 (human: "didn't notice any difference"; hair lab `tests/hair_lab.py`, 2406 relit by a white sun, no
  shadow):** the defaults change the graded image by a mean of 3.4 / 5.0 levels on changed pixels (side / back): invisible, as
  the human saw. Strong settings (highlight x3 + second 1; glow 1, sharpness 1): max 83 / 93, mean 5.4 / 9.5: visible, but as
  whitish streaks and lighter hair, not a Delta-like sheen. Conclusion: changing only what the hair shader stores cannot give
  the look; the lighting passes must shade hair per light, which needs the strand direction there.

### Limits

The highlight is still baked for one light and scaled by Fox's broad lobe: a Delta-like per-light strand highlight needs the
sun / lamp passes (lighting session, later). Hair self-shadowing stays a lighting-roadmap item (ADR-0044 owners).

---

## ADR-0048 — Soft hair edges: a hair-only stochastic cut-out that DLAA averages

**Status:** built 2026-10-14, offline GPU test passes, UNVERIFIED in game (off by default).
**Date:** 2026-10-14
**Phase:** side project "Snake's hair" (human compared MGSV with MGS Delta, asked to improve the hair)

### Context

Recon (FINDINGS "G-buffer", `analysis/materials.md` "Hair"): Snake's hair is alpha-tested cards drawn by `fox3ddf_hair_ps`
(`d5e8cbe4ed6207cf`), which discards when `alpha < t15.w * m_param.w`. t15 is Fox's shared 8x8 `g_tex_mesh` with A = 64 in
every texel and `m_param.w` = 1, so every strand tip is cut hard at alpha 0.25. Only the object fade (t15.x, a Bayer rank) is
dithered. The global "dither rotation" (`[dlaa] dither_rotate`) moves only that fade pattern, for every G-buffer shader, and is
off since 2026-10-11 (suspected of blinking fading objects).

### Decision

1. For draws whose bound PS is Fox's hair shader only (`HairEdgeScope` around DrawIndexed / DrawIndexedInstanced), t15 is
   swapped for our own 8x8 texture and put back after the draw. R = Fox's fade ranks (captured when Fox creates g_tex_mesh,
   fallback = the ranks dumped from the River Africa capture), so fades match the body. A = a cut per pixel:
   `cut + cut * softness * ((rank + 39 n mod 64 + 0.5) / 32 - 1)`, n = DLAA frame. Defaults cut 0.25 (Fox's), softness 1, so
   the cuts spread evenly over 0..0.5 and every pixel visits all 64 in turn. Converged coverage = min(1, alpha / 0.5): the same
   total as Fox's step, with a soft ramp instead of a step.
2. Only while DLAA evaluates (fresh within 300 ms); FXAA / SMAA / F6 / a stall keep Fox's texture. The texture is updated on
   the immediate context after each DLAA evaluation (same point as the dither rotation).
3. Our texture has G = 0 so the create hook never takes it for Fox's g_tex_mesh.
4. Toggles: `[hair] enable` (arms, restart), `soft_edges` (live, default 0), `softness`, `cut`; menu Image > Soft hair edges
   + Advanced "Hair edge softness" / "Hair thickness cut" (saved to [ui]). New file `src/plugin/mgsvcs_hair.h`, one-line hooks.

### Verification

`tests\emu\run_hair_emu.bat` (GPU, the plugin's own header; Fox's cut-out lines copied into a test PS): Fox's step at 64/255;
64-frame coverage identical for every pixel of a column, within 0.008 of the ideal ramp, total coverage 0.750 vs 0.750;
softness 0 = Fox bit for bit; no swap when DLAA is stalled or another shader is bound; Fox's t15 restored after every hair draw.
Preview: `captures/results/hair_soft_edges.png` (synthetic strands). In game: pending (HUMAN ACTION).

### Risks

DLAA keeps a shorter history than 64 frames, so some grain may remain on fine strands (fallback: lower softness). Dithered depth at
hair edges reaches GTAO and velocity (expected to be absorbed by DLAA). Fox's hair shadow-map pass is unchanged (hard edges in
shadows).

---

## ADR-0047 — Film look ("80s movie filter"): 5247-style negative -> measured Kodak 2383 print, as one baked LUT plus halation and grain

**Status:** accepted, done (human 2026-10-14: "Done", feature closed). F4 (damage burnt-film overlay) stays open as a separate item.
**Date:** 2026-10-14
**Phase:** 4 (post / grading, Tier 1)

### Context

Kojima's cut MGSV full-screen effect was the 「80年代映画フィルター」 ("80s movie filter"), also called the "Apocalypse Now
filter" (his JP tweet 433937825684131841, 13 Feb 2014; cut for processing cost; the damage burnt-film overlay is the
leftover). Human 2026-10-14: emulate it precisely, the way film-emulation plugins (Genesis, Filmbox, Dehancer) do,
taking Fox's existing grade into account.

Research (sources in the human report): Apocalypse Now (Storaro, 1976-77 shoot) was on Eastman Color Negative II 100T
**5247** (35 mm, Technovision anamorphic), printed by Technicolor (dye-transfer only for Redux, 2001). 5247 has no data
sheet online (the 1974 / 1980 sheets exist in Brian Pritchard's archive, on request). Documented traits: more contrast
and less latitude than VISION3 (~7-8 stops), shadows that crush, saturated reds, deeper / cooler greens, blues lifting
toward white / magenta, bronzed skin. Kodak's current print stock 2383 (descendant of the 1980s 5384) has a public data
sheet (H-1-2383, 2022): characteristic curves, dye spectra, sensitivities. Genesis models the same stages we do
(negative stock, development / push-pull, interlayer, printer points, print stock, halation, grain); its internals are
not public, and spektrafilm (open spectral simulator) is GPL-3, so neither is copied.

Recon (FINDINGS "Post chain and the film look"): grade `47d41359f6b415ce` -> FXAA `b728ad3b…` -> HUD (Draw2D) ->
GammaControl blit `4ec0a8a7…`; the grade input has no HDR luminance left (alpha 0); Fox's per-scene LUT
(`ColorCorrection_BlndLut_Tex_Tex_ps`, two 16³ LUTs blended) carries a strong S-curve plus colour moves; `inBloom` is
read through an sRGB view.

### Decision

1. **Model** (`tools/film_model.py`, reference): scene light -> negative layer exposure (small spectral overlap) ->
   5247-style negative curves (RECONSTRUCTED from the documented traits; toe -3.5 stops, shoulder +5, gamma
   0.60/0.62/0.66) + inter-image saturation + flash -> printing density -> printer lights timed so grey lands on
   Kodak's LAD and projects visually neutral -> **measured** 2383 curves (digitized, `tools/data/film/`) -> dye
   amounts x **measured** 2383 dye spectra x xenon lamp x CIE 1931 -> D65 display. Display white = the brightest the
   negative + print can project; 0.4 % projection flare.
2. **Fox's grade is kept as a colour grade, not a tone curve:** delta = FoxLUT(v) - grey_curve(v), divided by the grey
   curve's slope, added to the pre-LUT value. The film supplies the contrast. (`fox_contrast` blends back to Fox's LUT.)
3. **Game -> scene light:** brightest channel through the inverse of the game curve, others scaled with it; toward
   white the inverse hands over to the film's own inverse (8-bit near-white cannot say how bright the scene was; the
   sky is drawn after the curve). This removed a hard sky contour seen in the first preview.
4. **Lab timing** (on by default): the print exposure is chosen per frame so the frame's log-average brightness lands
   where the game's curve put it (night stays night). In game: one tiny reduction pass + a smoothed value.
5. **In game** (each step its own toggle, off by default, one at a time):
   - F1 colour: compute pass bakes a **65³** LUT (stored sRGB-encoded: 0.3 mean / 2.8 p99 levels vs the direct model on
     natural colours) whenever Fox's LUT strip or a setting changes; our grade copy samples it after the bloom.
   - F2 halation: scene-light blur at quarter res, red-weighted (1 / 0.35 / 0.05), 1.5 %, ~18 px at 1080p
     (5247 has a rem-jet backing: weak).
   - F3 grain: **after AA, before the HUD** (FXAA / SMAA / DLAA would smear it): negative density noise (RMS 0.0045 at
     48 µm, scaled to the pixel), carried by the film's own slope at that brightness, optional 24 fps cadence.
   - F4: damage burnt-film overlay recon (needs a capture while hurt); gate weave / flicker only if asked.
6. Menu: Image page, "Film print" group: on/off, timing, exposure, printer points (R/G/B, 0.025 log E each), flash,
   interlayer, print contrast, Fox grade kept, halation, grain.

### Consequences

The print side is measured, the negative is a documented reconstruction (HYPOTHESIS until a 5247 sheet is found).
Film contrast is much higher than the game's in the shadows (2 stops under grey -> ~1 % display, the same as the
standard 2383 -> Rec.709 conversion): the MGS4 "Munich filter" lesson (crushed detail) is handled by flash, timing and
the print-contrast control, judged in game. Rollback: the film switch; all steps are separate toggles.

### Amendment 2026-10-14 — F1 built and deployed (human: "keep it, add it to the menu with an explanation")

Look approved from the offline sheet. F1 = colour, contrast and print timing in game, **UNVERIFIED in game**:
- `src/plugin/mgsvcs_film_model.h`: C++ port of the model (LUT + tables); `tests/emu/run_film_emu.bat`: equals
  `tools/film_model.py` within 0.002 / 255 (65³ LUT), inverse table exact.
- `src/plugin/mgsvcs_film.h`: worker-thread bake on any setting / tone-curve change, upload at the next grade bind,
  `film_bind` swaps in the `MGSVCS_FILM` variant of our grade copy (t20 LUT, t21 tables, t22 timing, b12), restores at
  the next PSSetShader and runs `film_meter_cs.hlsl` there (one 16x16 group, 64x48 samples, eased 0.04 / frame).
- `tests/run_film_gpu_test.bat`: the real shaders on a GPU over the four dumped grade inputs vs the Python reference:
  mean 0.26-0.29 / 255, max 3; the GPU meter's timing +0.18 / +0.07 / +1.26 / +1.77 stops vs the preview's
  +0.13 / +0.11 / +1.25 / +1.75.
- Menu Image page: **Film print** (OFF / 80s MOVIE, with the explanation of the stock and why), **Print timing**
  (FIXED / AUTO), Advanced: strength, exposure, shadow flashing, saturation, print contrast, printer lights R/G/B,
  game contrast kept. `[film]` in mgsvcs.ini; menu keys kept by deploy. Off by default; "Original game look" turns it off.
- The Enhanced preset leaves it alone (a style, not an upgrade). Halation and grain stay offline until F2 / F3.

### Amendment 2026-10-14 (2) — F2 halation + F3 grain in game, old colour grade archived (human: "looks great")

Human: halation and grain as their own on/off options; remove the old colour grade that changed saturation.
- **Halation** (Image > Halation, ON by default once Film print is on): `film_hal_cs.hlsl` at the grade bind turns the
  grade's input (remembered at the previous restore; the same texture every frame) into scene light at quarter
  resolution and blurs it (sigma = 18 / 2 px at 1080p); the film path adds 0.015 x (1, 0.35, 0.05) of it before the print.
- **Grain** (Image > Film grain): after AA and before the HUD = at the first `Draw2D_*` / `GammaControl` shader bound after
  a film grade on that context (works with FXAA, SMAA and DLAA, and in scenes without a HUD); the grade's target is
  copied and redrawn by `film_grain_ps.hlsl`: per-layer Gaussian density noise (RMS 0.0045 at 48 µm, scaled to the pixel
  width), 60 % shared between layers, clumped over ~0.5 px, carried by the film's slope (table row 2), 24 patterns a
  second. Sliders: Halation strength, Grain amount.
- Offline GPU test (`tests/run_film_gpu_test.bat`, the game's shaders on the four dumps): halation adds R > G > B
  (mean 0.5-1.4 / 255, up to 90 at the campfire); grain std in mid-tones 1.03-1.07x the model's expectation.
- **Grade v1 archived**: `g_gradeLive = 0` at start, the "Colour grade" row is gone from the end-user menu, `[grade]`
  contrast / saturation defaults 1.0 (developer tools / F10 keep it).

### Amendment 2026-10-14 (3) — meter / halation read the film's own output (bug, fixed)

Human: in game the print looks stronger than the offline sheet. Cause (VERIFIED, FINDINGS "Post chain"): Fox copies the graded image over the grade's input right after the grade draw, and the meter and halation read that slot at the next PSSetShader, i.e. the film's own output, a feedback loop the offline GPU test (which feeds the real input) could not see. Both now run at the grade bind, where the slot holds this frame's input (no frame of lag either). Also: the halation textures failed to create in game (unknown HRESULT); the error is now logged and R32_FLOAT is tried after R16_FLOAT.

### Amendment 2026-10-14 (4) — SUBTLE look is the default (human: "a bit too strong", then "yes")

Offline, the full print changes mean saturation by -36 % (clear day) to +109 % (campfire night) and lifts nights by up to 1.7 stops of print timing. Film print row is now OFF / SUBTLE / STRONG (`film_look_set`): SUBTLE = inter-image 0.12, print contrast 0.85, flash 0.15, timing strength 0.6 (default, [film] in mgsvcs.ini); STRONG = the first shipped values (0.22, 1.0, 0.08, 1.0). Moving a slider shows CUSTOM. The physical reference (film_defaults / tools/film_model.py) is unchanged.

### Amendment 2026-10-15 (5) — Filters: 80s MOVIE and E3 2013, each with an Intensity

Human: separate filters (the 80s one and the E3 2013 demo look), an Intensity option below, indented, hidden when off. Image > FILTERS: **Filter** OFF / 80s MOVIE / E3 2013 (key film_print) and **Intensity** LOW / MEDIUM / HIGH (filter_intensity, listed only while a filter is on); Print timing, Halation and Film grain are listed only with 80s MOVIE. Menu rows gained `shown` + `indent`. 80s MOVIE: LOW = SUBTLE at strength 0.5, MEDIUM = SUBTLE, HIGH = STRONG (intensity also saves the film sliders it moves). E3 2013 (grade copy, `g_film2.y = 1`, `e3_grade`): the game's per-area contrast without its tint, white balance (0.95, 1, 1.06), saturation 1.04, sky "polarizer" (pale bright blue: saturation x2.0, brightness -55 %), S-curve 0.25; strength 0.4 / 0.7 / 1.0. Fitted to the E3 2013 demo frame against a capture of the same spot (FINDINGS); a lower-dE fit that tinted everything teal was rejected by eye. GPU = reference within 1 level. Same day (human: "shadows way too warm"): warm colours (red over blue: the release's yellow sun and bounce) lose 60 % chroma, except near-pure orange (fire, lamps: smoothstep 0.85-0.97 of (r-b)/r) - ground dE vs the demo 12.4 -> 8.2. Then (human: "the floor"): deep shade darker and neutral (x0.3 brightness, red +0.2, blue -0.28 at full weight) below 0.116..0.696 x the frame's average scene light (the film meter now also runs for E3 and passes its average, state z), so nights keep their shadows; floor-shadow dE 13.9 -> 5.6. 2026-10-16 (human: in Africa faces and the jungle went bluish): the warm taming acts only on the hue band 20-65 deg (HSV of linear RGB; sand, dry grass, yellow sunlight ~27-36), so skin (~17), fire and foliage (70+) keep their colour. Film grain: OFF / FINE / FILM (FINE = TLOU2-like: brightness only, pixel-fine, every frame, 0.35 strength). Photo mode: filters VANILLA / B&W / 80s MOVIE / E3 2013 / CODEC + Intensity, starting on the game's filter and restoring it on leaving.

---

## ADR-0046 — Hitmarker: game hit messages via a Lua listener injected at runtime (lua_load call sites)

Date: 2026-10-13. Status: accepted; **VERIFIED in game 2026-10-14** (bridge: 24 messages logged; overlay: human "Works great!"). **Closed 2026-10-22** (human: tested, works well, done).
(Number picked as the next free one on 2026-10-13; parallel sessions also add ADRs, so renumber if it collides.)

**Context.** The human wants a modern crosshair hitmarker (no sound). Recon (`analysis/hitmarker_recon.md`): the
game's Lua receives `GameObject` `Damage` / `HeadShot` / `Dead` / `Unconscious` / `Neutralize` messages with attacker
ids, and every library in `Tpp._requireList` that has an `OnMessage` receives every message
(`TppMain.SetMessageFunction`). Lua C API addresses for 1.0.15.4 are verified (`analysis/frames/lua_api_addresses_1_0_15_4.md`).
`luaL_openlibs` is never called by the game, so the usual "register at start-up" entry point is unavailable. IHHook
already hooks the prologues of `lua_load`, `luaL_loadbuffer`, `lua_pcall`, `lua_cpcall`, `lua_error`, `lua_atpanic`,
`lua_newstate`, `lua_newthread`, `luaL_openlibs` (IHHook `Hooks_Lua.cpp` CreateHooks).
A second hook on a function IHHook already hooks is what crashed on `Present` (ADR-0007/0008).

**Decision.** `src/plugin/mgsvcs_hitlua.h`, `[hitmarker] lua_log`:
1. Re-point the five `call/jmp rel32 lua_load` instructions in the exe (Fox's script loader tail jump exe+bf30e4 and
   four inside the Lua library) at a near stub -> `hl_load`. Prologues are untouched, so IHHook's hook still runs.
2. After each load, under `lua_pcall`: once per Lua state, register `MgsvCsHitLog` and run a small Lua module; then
   `MgsvCsHitEnsure()` appends `"MgsvCsHit"` to `Tpp._requireList` if it is missing (rebuilt lists get it back).
3. `MgsvCsHit.OnMessage` filters the hit messages; all of its work is `pcall`-protected, so it can never break the
   game's message loop. It does nothing in FOB (`TppMission.IsFOBMission`).
No game file changes, no SnakeBite.

**Alternatives.** SnakeBite edit of `Tpp.lua` (`requires`): touches game data, conflicts with Infinite Heaven, and
still needs the native bridge. Hooking `lua_load` / `lua_pcall` prologues: same functions as IHHook. Hooking the
engine's damage code: unknown, hard.

**Verification.** Offline: `tests\emu\run_hitlua_emu.bat <lua-5.1.5\src>` runs the real bridge code on stock Lua
5.1.5 against an imitation of TppMain's plumbing: 24/24 checks pass (2026-10-13). In game: pending (log lines in
`mgsvcs_core.log`).

**In-game run 1 (2026-10-13/14, six launches):** `Lua functions not where expected ... nothing patched`. The
safety check worked: `luaL_loadbuffer` starts with IHHook's jump at runtime (missed in the first hook list). Fix: a
prologue that is a jump (`E9` / `FF 25`) is accepted and logged as "hooked by another mod" (we only call these
functions); a real mismatch now names the function and its bytes.

**In-game run 2 (2026-10-14):** works. 5/5 sites, listener added, 24 hit messages logged, game normal (FINDINGS
"Hit messages ... in game").

**Overlay step (2026-10-14, human: "rather see the marker on screen first"; VERIFIED in game, human: "Works great!"):**
`src/plugin/mgsvcs_hitmarker.h` draws `hitmarker_ps.hlsl` (the approved `hitmarker.hlsli`) right after Fox's final blit
(HUD already in the image), under the menu, scissored to the box around the screen centre, only while a marker is live.
`hm_classify` (mgsvcs_hitlua.h) uses the in-game argument positions: Damage / HeadShot attacker = arg 2, Dead /
Unconscious attacker = arg 1, target must not be the player; messages < 8 ms apart are one shot (Damage + Dead +
HeadShot = one red kill with the gold headshot ring; Damage + Unconscious = blue). INI: `[hitmarker] enable, size,
opacity, lua_log`. Offline: bridge emulator 29/29 (adds the in-game bursts). The tranquilizer case is not yet seen in
data. Needs `[menu] enable = 1` (the blit is only recognised then).

**Menu (2026-10-14, human: "add them to menu under a gameplay section"; UNVERIFIED in game):** end-user menu
(`mgsvcs_ui.h`) page GAMEPLAY, section HITMARKER: on/off row (`[ui] hitmarker`), Advanced: size 0.5-2, opacity
0.2-1 (`[ui] hitmarker_size / hitmarker_opacity`), kept across deploys (deploy.py MENU_SAVED_KEYS). Switching it on
when the bridge was not installed at start-up says "Restart the game"; [ui] is applied before the bridge starts, so a
saved ON starts it on the next launch. `lua_log` now 0 by default.

**Risk / rollback.** A boot-time crash during script loading if an assumption is wrong. Rollback: `lua_log = 0`
(nothing patched). Every function's first bytes and every call site's target are checked before patching; any
mismatch = that part is skipped and logged.

---

## ADR-0044 — One lighting system: one owner per light term, an end-user menu, older layers archived (not removed)

Date: 2026-10-13. Status: accepted (human 2026-10-13: "I don't want a raytraced + classic mode. I want to improve the lighting
system"; on the retired layers: "Hide/archive, do not remove since we can use that info. Start step A").

**Context.** By 2026-10-13 the light in a pixel could come from up to four of our layers per term (sky light: Fox x GTAO, the
voxel AO, the voxel band, the ray sky light with takeover; bounce: SSGI, voxel RTGI, the light cache, ray bounce), each built to
stay close to Fox so it never broke the picture, all in one ~230-control menu. Human test the same day: the ray-traced sun
shadows and the voxel ambient tracing made the image worse.

**Decision.**
1. Five light terms, one owner each: sun (our sun pass: soft shadows, contact shadows, materials, sunlight colour from the
   atmosphere), sky light (Fox's ambient x GTAO for now), bounce (screen-space GI; the voxel RTGI follows its switch), lamps
   (Fox's + our lamp shadows), air (the atmosphere state: sky, fog, clouds). Reflections stay as they are (Fox + voxel
   reflections, which the water also uses).
2. Ray tracing is not a mode. It is evaluated per term against the current owner (offline reference + in-game A/B), sky light
   first (step B), then bounce, then lamp shadows; a winner becomes that term's top quality level with a fallback for GPUs
   without DXR, a loser is archived. Until then it lives only in the developer tools.
3. Archived = off by default, still built, still in the developer tools (never deleted; the whole tree before this change is
   tagged `archive/2026-10-13-before-menu-rework`): the voxel ambient tracing and the voxel band on it (`[voxel_gi] rt_ao = 0`),
   the ray tracing test, the light cache, voxel path tracing, the ambient takeovers, the Unified / Legacy switch. The old
   light shafts stay as the cheap "Sunbeams" level of Fog and sunbeams until the volumetric fog is validated.
4. The menu a player sees is new (`src/plugin/mgsvcs_ui.h`): pages Light, Atmosphere, Water, Image, System in the game's
   pause-menu style (photo panel colours, chromatic title, the game's font), one line of help and a cost per option, a
   GAME / ENHANCED preset per page, an Advanced fold for strengths, Reset per page. Every row reads and writes the same live
   switches as the old menu, which becomes the developer tools (opened from the menu when `[ui] developer_tools = 1`).
   Choices are saved to `[ui]` as they are made and applied after the INI is read; tools/deploy.py keeps them.
5. Two couplings fixed so a switch means what it says: the screen-space GI is capped to the contact band only while the voxel
   band actually runs (`lm_gi_radius`), and Bounce light off also zeroes the voxel RTGI bounce (its gather keeps running for
   the voxel reflections).

**Consequences.** The visible default changes in one way: no voxel ambient tracing (the human's own finding), so the shade
is Fox's ambient x GTAO + SSGI + voxel RTGI bounce, with the GI at its full radius. The ray-traced sky light needs the voxel
band, so it stops too until step B decouples the ray triangle collection from the voxelizer. Water rows beyond the master
switch and the water's own preset are for the water work to add (same table). Verified offline: build with /WX, and
`tests\emu\run_ui_emu.bat` renders every page with the game's font (`captures/results/ui_*.png`). In game: UNVERIFIED.

**Amendment 2026-10-13, step B1 (human: "ok, start B1"): ray-traced GI without the voxels.** Step B tests one physical chain
(sun / moon -> air -> clouds -> fog -> direct sun + GI, GI = sky light + bounce from the same rays). B1, built:
- The ray result no longer needs the voxel band: with the band off, `rt_resolve` runs stand-alone (`rt_resolve_cs.hlsl`
  g_rtP2.x): pixels without a matching ray result are neutral and a hole-filling variant of the band's blur
  (`voxel_nf_blur_cs.hlsl` FILL_HOLES, weights x fade) fills them from valid neighbours; the band's apply pass puts
  Fox's ambient x the ray ratio on the light buffer (mix 0). Bounce of rays that land off screen is estimated from the
  on-screen hits of the same pixel (x (1 - vis) / seen-hit share, at most 4; HYPOTHESIS, checked in B3).
- The ray triangles no longer need the voxel world: when it is off or its buffers are missing, `rt_only_draw` streams each
  G-buffer draw on its own (only the voxel code's vertex-shader sorting, `[voxel_gi] enable = 1`, is still used).
- While the ray GI runs: the screen-space GI keeps only the contact band, GTAO keeps its contact share, the voxel RTGI bounce
  is zeroed (its gather still feeds the voxel reflections).
- The atmosphere's sky model is computed in the ambient pass even with every voxel and ray layer off (before, it silently
  stopped with them, and the sky dome, clouds, fog and sunlight colour with it).
- Menu: Light > Global illumination OFF / SCREEN-SPACE / RAY TRACED (key `bounce_light`, 2 = rays). RAY TRACED turns on the
  ray test, ray light, ray bounce and the persistent ray world; it is offered only with the developer tools on, and the page
  preset never picks it, until the B4 verdict.
Sky colour and brightness: unchanged in B1 (Fox's sky map, or the matched model sky with its own switch); clouds into the sky
light and the sun's real strength are B2 / B3. Built with /WX, shaders checked with fxc, deployed; in game: UNVERIFIED.

B1 human test 2026-10-13 (screenshots: a tarp shelter): darker under roofs as intended, but (1) the effect vanished while the
camera turned or the player ran and came back when still, (2) tilting the camera up turned the tarp's underside nearly black
("like it's screen-spaced"). Causes: (1) the 2-frame-old ray result was searched at the same screen position, so any camera
motion broke the match; (2) the bounce of rays that land off screen was only estimated from on-screen hits, and looking up
took the sunlit ground off screen. Fixes (built, not yet deployed): (1) the resolve reprojects each point with the ray frame's
camera (the positions' extra row) before the 3x3 match; pixels still without a result (moving characters) take a wider,
depth-agnostic average of their surroundings in the FILL_HOLES blur; (2) a world-space light memory in the ray pass
(`rt_vis_cs.hlsl` u2, 16 MB, like NVIDIA's SHaRC): every visible pixel writes the light leaving it into a hashed cell
(0.25 m near, doubling with distance, per facing axis, blended), rays that land off screen read it (30 s lifetime), so bounce
no longer depends on what is on screen as long as the surface was seen recently.

Second test 2026-10-14: turning was fixed except at the screen edges (distracting in dark places), and parts of the image went
black and blinked. Log: the ray factor sometimes 0 over the whole screen. Causes: (a) feedback: the bounce read each surface's
light after our ambient change, so a darker shade made the next frame's bounce darker, down to black in dark places (the
light memory kept the darkened values); (b) the ratio on Fox's ambient darkened shelters twice (Fox's probe ambient is already
darker there); (c) newly visible screen-edge strips had no result and fell back to Fox's brighter ambient. Fixes (deployed
2026-10-14, untested): (a) Fox's ambient is captured right before and after our ambient pass (`rt_rad_cs.hlsl` AMB_CAP) and
the bounce radiance adds our change back (the rays bring the light as the game made it: no feedback); (b) stand-alone mode
always takes over (ambient = the rays' bounce + the sky they see, in Fox's units); (c) the FILL_HOLES blur searches rings
16..128 half-res pixels out for pixels still without a result. RAY TRACED also turns on the denoiser.

B3 first numbers (2026-10-14, plugin snapshots + `tools/snap_import.py`, reference = `tests/ref/ref_trace.cpp`): open field with
trees: Fox's shade 2.4x the reference at 10-40 m, ours 1.5x (0-10 m 1.05, 40 m+ 0.95-0.99); hangar interior: Fox 0.72 / 1.13,
ours 0.05 / 0.04 (near black; the reference lights it mostly by bounce through the door). Cause: the bounce capture was bound by
a "captured this frame" flag, but the game records its command lists on several threads, so the combine was often recorded
before that frame's ambient pass and the bounce fell back into the feedback. Fix: rt_radiance binds the latest capture (the GPU
runs the ambient pass's list first); the RT log line now counts captures and radiance passes with / without it. Snapshots
now record Fox then ours (no Legacy), and "all off" includes the newer layers (rays, weather light, fog, clouds, eye
adaptation, footprints). Caveat: snapshots carry no cut-out flags, so the reference treats leaves and grass as solid.

**B2 (2026-10-14): the volumetric clouds in the lighting, step 1.** `atmo_cloudshadow_cs.hlsl` (mine, reads the clouds' model
read-only via cloud_common.hlsli CloudShadowT; the clouds session's files unchanged) writes a 256 x 256 map, 20 km across around
the camera, of the transmittance toward the sun on the cloud-base plane, every frame at Fox's ambient upsample
(`mgsvcs_cloudlight.h`). The sun pass (`sun_light_ps` t16, b12 g_sunP3.w / g_sunP4) uses it in place of Fox's flat-cloud
shadow texture while the volumetric clouds draw, and the weather's guessed shadow fade / softening is then not applied. Next:
the same map for the fog's sunbeams, and the clouds in the sky light. Built, deployed, UNVERIFIED in game.

**Amendment 2026-10-14 (2): audit before new features (human: "A" before "C").** Review of the whole light + air system: the
parts exist but do not form the chain step B describes. Model sky matched to Fox's brightness at three directions (visible
change = shape only) and not read by the sky light (`g_atmoSkyLight` 0); clouds feed only the sun's shadow; the sky dome keeps
Fox's fog (t12) while the ground gets ours; nights (Fox probes ~1.9x the reference) untouched; no brightness anchor (14 Oct
log: RT GI vs Fox median 0.29-1.70); ~12 layers never judged in game. Options weighed: A connect + calibrate, B RT GI as owner,
C atmosphere drives everything, D structural clean-up. Decision: A first, then C (C's physical sky level needs A's anchor, and
C extends layers without a verdict). A1 guided test (`tests/human/a1_light_air_card.md`), A2 one anchor (Fox's sun, physical to
0.1 % per the reference gate -> model sky via the sun-to-sky balance -> rays) with one correction factor from the reference,
A3 model sky -> sky light, clouds -> sky light + fog, our fog over the sky dome, A4 a frozen "Lighting v1" preset (what passed);
the rest archived per the keep-old-work rule. B's screen-edge strip stays a small separate item.

**Amendment 2026-10-14 (3), A2 step 1: no AO stacked on the rays (human: "fix the AO stacking").** Measured first (11 plugin
snapshot pairs, `tools/ref_run.py --spp 64`, bench_report): outdoors the ray-traced shade alone is 0.98-1.04 of the reference
(84-97 % of pixels within +-25 %), but the shade as shown is 0.90-0.99, 10-40 m down to 0.81, because the combine still
multiplied the rays by the screen-space bitmask AO of a 1 m band (contact share 0.5), although the rays already see every
blocker from 2 cm + 0.2 % of the distance (`rt_vis_cs` tmin). Change: while the rays own the shade (`lm_rays_own`), the
screen-space GI / AO keep only `[lighting] ray_contact_radius` (default 0.1 m) as a hard world-space limit (negative radius
to `ssilvb_cs`, which skips farther samples; its 20-pixel march minimum alone reached metres far away), and the shade's AO is
that band only (AO source forced to the bitmask: GTAO's 2 m reach would stack the same way). 0 = the previous behaviour.
fxc /WX 0.6 s (was 0.35 s), plugin /WX, deployed; effect on the score UNVERIFIED (needs new snapshots: there is no offline
emulator of the screen-space GI pass).
VERIFIED 2026-10-16 (plugin snapshot 20261016_091541, Africa, rays on, 2560x1440): rays alone 1.00 (94.1 % within +-25 %), as shown 0.96 (94.2 %), 10-40 m 1.00 -> 0.95 (before the change 0.98-0.99 -> 0.90-0.93, share 94-97 % -> 75-81 %, 10-40 m down to 0.81); Fox 1.09 (81 %). A rays-off snapshot the same week (20261015_234419, screen-space GI only at strength 6 on Fox's ambient) scored 1.56x the reference (Fox 0.96): the screen-space GI strength is an A2 calibration item.

**Amendment 2026-10-16, interior calibration (human: "Keep today's look").** Enclosed spaces are physically very dark (the
reference puts a one-window hut at 1/16 of ours, 1/33-1/60 of Fox's; daylight factor ~1-2 %), while the human calls ours
realistic. Options weighed: keep today's interior level, physical light + eye adaptation, halfway. Decision: outdoors is
calibrated to the reference (A2); indoors keeps today's look, made a deliberate, tunable lift (driven by how enclosed a point
is, e.g. the rays' sky visibility) instead of the side effect it is now (the bounce reads Fox's probe-lit ambient back
through AMB_CAP). Eye adaptation stays for transitions only.

**Amendment 2026-10-16 (2), A2 step 2: screen-space GI strength 6 -> 1.5 (human: "fix the screen-space GI strength").** With the rays off, the screen-space GI adds its bounce on top of Fox's ambient; the Phase 5 strength 6 (chosen when the bounce first looked too weak) made the shade 1.56x the reference (16 % of pixels within +-25 %; Fox alone 0.96 / 79 %). Rebuilding the shade as shown at other strengths from the same snapshot (20261015_234419, Afghanistan, day; the bounce scales ~linearly with the strength): 0 -> 0.85 (73 %), 1.0 -> 0.97 (86 %), 1.5 -> 1.02 (86 %, lowest mean |log2| 0.213), 2 -> 1.08 (82 %), 6 -> 1.56 (16 %). New default `[gi] intensity = 1.5` (code, INI, menu help). Calibrated on one scene: held-out snapshots with the screen-space GI only are wanted (shade, Mother Base, night). The player's saved value is kept by deploy (menu-saved key), so an existing install changes only via Light > Advanced > Bounce strength.

**Amendment 2026-10-16 (3), A2 step 3: the interior lift made deliberate (human: "make the interior lift deliberate").** Measured first what today's look is (plugin snapshot 20261016_091541, rays on): our ray-traced shade / the reference, by the reference's sky visibility: 1.00 above 70 % sky, 1.11 at 50-70 %, 1.19 at 35-50 %, 1.48 at 20-35 %, 1.97 at 10-20 %, 2.74 at 5-10 %, 3.89 at 2-5 %, 8.5 below 2 % (the day hut, ~0.3 % sky: ~16). That is (0.6 / sky)^0.5 within a few per cent at every bin. Cause of today's lift: AMB_CAP hands the bounce Fox's ambient (its probe light indoors). New (`[lighting] interior_lift`, default 0 = as before, developer tools, A/B first): phase 1 of AMB_CAP hands the bounce the physical shade (Fox's ambient x the blurred ray ratio, lerp(1, R, fade)) and the apply pass (voxel_ao_apply_ps AMB_NF_MUL) multiplies the ratio by min((knee / T)^power, max), T = the rays' blurred sky visibility; knee 0.6, power 0.5, max 16 (`interior_lift_knee/power/max`). The lift is applied once on screen and removed again before the next frame's bounce, so it cannot feed on itself. Only with the rays on their own (no voxel band). fxc /WX all variants <= 0.25 s, plugin /WX; deployed 2026-10-16 13:53 (by another session's deploy); UNVERIFIED in game.

**Amendment 2026-10-16 (4), A3 step 1: the rain sky (human: "fix the rain sky").** A1 snapshot 155423 (rain, Sky PHYSICAL, clouds off): a clear-sky gradient, blue top and a yellow-green band. The model sky (Hillaire) has haze per weather but no cloud layer, and it is matched to Fox's CLEAR scattering. Fix: the sky copy hands the model back to Fox's own overcast sky by ov = max(Fox's flattening cPSObject[10].x, the weather's overcast) (`sky_dome_ps.hlsl`, weight x (1 - ov)); the weather's overcast per id (clear 0, cloudy 0.6, rain 1, sandstorm 0.7, fog 1, developer sliders) travels in g_skyP.w, which carries the cloud brightness only while our volumetric clouds draw (z = 1), and with them ov = 0 (they are the overcast). `[lighting] sky_overcast` (default 1; 0 = as before). Blend 0 stays Fox-exact (the change sits in the model branch). fxc /WX 0.73 s, plugin /WX; not deployed (the hair session has undeployed changes); UNVERIFIED in game. The physical alternative (a CIE overcast sky lit through the cloud layer) waits for the cloud look (A3).

**Amendment 2026-10-17, plan C made concrete: one world state, shared products, no per-effect weather tables (human: "Record the proposed ADR-0044 amendment").** Research and design in `analysis/world_state_research.md` (Part 1 Fox's data, Part 2 our pieces, Part 3 outside research, Part 4 design; every claim tagged with its source). Context: Fox already has a full weather manager (`TppWeather.lua`: per-region odds, durations, a 20 s blend; ids 0-5 incl. POURING = 5 in `TppDefine.lua`; mission priorities and fog arguments; its own cloudy-sky coefficients, fog entities, thunder and wind systems named in the exe), while our layers read its decision through six tables in three files or not at all. Twenty broken links were found; the worst: our combine copy is not used in rain (Fox swaps to `DR_TonemapRainFilter_ps` d7138b85, we hook only b94d5406, `mgsvcs_core.cpp:2484`); the clouds reach only the near sun pass (no fog, rays, water, nor Fox's distant-sun pass ed19abbe); the sky light and the ray sky light read Fox's sky map, not our sky or clouds (`g_atmoSkyLight` 0, which also gates the water's sun colour); the water has its own rain detection, a fixed cloud cover 0.3 and its own wind; the sky dome keeps Fox's fog column, Fox's tone curve and no eye adaptation; weather id 5 is rejected by our reader (`mgsvcs_atmo.h:43`).
Decision:
1. Fox stays the only source of *what* the weather and time are. `AtmoState` grows into one **world state** (CPU, 20 Hz read + per-frame smoothing, one GPU buffer with one documented layout): sun / moon, one weather table (cloud and aerosol separated, id 5 included), wind, precipitation, wetness / puddle integrators, region, the brightness anchor `k_anchor` (Fox's sun, physical to 0.1 %), the art knobs.
2. No consumer keeps a weather table; diffuseness, overcast and the sky hand-back are computed from cloud + aerosol optical depth.
3. Shared products in a fixed order at hooks we already own: atmosphere LUTs -> anchor -> cloud field -> cloud Beer shadow map -> one sky radiance product (panorama + SH, with clouds) -> air / aerial perspective (per frame, no history) -> cloud image -> one exposure.
4. Consumers read only the state and the products: near and distant sun, sky light (our copy of Fox's sky-light pass and the ray resolve), bounce, lamps, sky dome (our aerial perspective, the scene's tone curve and adaptation), fog in both combines (normal and rain), sea / rivers / reflection chain, wet surfaces, film timing.
5. One `look` knob per term blends a GAME anchor (Fox's brightness, fog and art tints) with a PHYSICAL anchor (model x `k_anchor`). **GAME is the default of Lighting v1** (human 2026-10-17); "all effects off" stays the original game.
6. Ray tracing stays a per-term owner candidate (point 2) reading the same products (sky radiance as the miss value, cloud + fog transmittance on shadow rays). Ray sun shadows stay archived; a retry is limited to the far field beyond the cascades, with exact leaf cut-outs and static casters (report Part 3.7).
7. Stages, each default off or behind a preset, with a GAME fallback and an A/B: S0 world state v0 (no visible change) and S1 the anchor, inside A2; then S2 rain combine (Fox-exact copy first, then our layers in it), S3 sky product -> sky light, S4 clouds look, S5 clouds -> sun everywhere, S6 clouds -> sky light, S7 one air / one curve, inside A3; S8 = A4 "Lighting v1"; then C1-C6 (look knob + one exposure owner, water on the state, wet world, transitions, night, lightning).
Human answers 2026-10-17 (multiple choice): default look GAME-anchored; no frame-time cap yet, every layer measured ("visuals first"); **Africa rain + overcast first**; the rain combine (S2) right after the anchor. Consequences: S2 is tested in MAFR rain first, and the captures to ask for first are a still snapshot pair in MAFR rain and an overcast MAFR noon; the water session's weather code is replaced by the state in C1-C2 (coordinated, its files stay its own until then); costs are measured with the profiler before Lighting v1 freezes, without optimisation work. Recon items R1-R9 of the report (id 5 in play, missing sandstorm / fog / heavy-rain frames, rain combine and distant-sun disassembly, wind / thunder objects, sky-before-sea order, the durations clock, Fox's fog rows per weather) come before the stages that rely on them; R3 + R4 started 2026-10-17 in their own session. Verification: reference gates and shade bands as today, plus the report's new scores (one sky, cloud shadows match clouds, sun-to-sky balance, seams, rain parity, exposure) on its scene matrix. Nothing built yet; in game: UNVERIFIED.

**Amendment 2026-10-17 (2), recon R3 + R4 answered: build paths for S2 and S5 (human: "No, you decided on whats best"; the agent chose).** Evidence: `analysis/rain_combine_distant_sun_recon.md`, FINDINGS Lighting > "Rain combine and distant sun in full". What changes the plan: the rain combine is our normal combine plus one rain-sheen term (added before the fog); wetness also has a G-buffer pass of its own (EID 11356); the rain "depth capture" is a shelter map of blocker quads, not scene depth; Fox's near / far sun split is a stencil partition along a cascade box (74-112 m), with no blend band; in rain the sun pair is the non-ES one (`88bb7688` near, `5be2263f` far).
Decision:
1. **S2 = our copy of `d7138b85de8a18b7`** (and `ecc2ed5838132f1a`, `_NoIR`): `src/shaders/replacements/d7138b85de8a18b7-ps_replace.hlsl`, built from our `b94d5406` copy plus Fox's rain term with Fox's slots (t0-t4, b4 as 8 rows), samplers and quirks (half-pixel offset in screen units, cube bias -2). Our layers keep the normal copy's order, with `+ rain` before the shaft / our-fog block (Fox fogs the sheen). The plugin binds every extra slot explicitly (NULL when off), never relying on what Fox left bound (t14, t15, b5 are). Create-time capture, bind-time swap and the draw-time handlers that test `g_toneOrigPs` cover both rain hashes; the water module's rain detector (`mgsvcs_water.h:3454`) keeps firing.
2. **Gate before any deploy:** `tools/rdc_replace_test.py` on `rain_africa.rdc` EID 19400 with every extra off matches Fox to rounding; then the extras one at a time; fxc compile timed before deploy.
3. Fox's wetness pass and shelter map stay Fox's (not copied); the wet-world stage (C3) starts from them.
4. **S5 = our copy of the distant passes** `ed19abbea3709f3e` (ES) and `5be2263f291b5ed3` (rain, non-ES), as a `MGSVCS_SUN_DISTANT` variant of `sun_light_ps.hlsl` (no cascade lookup, no range fade, shadow = 1; the near copy's switches for the cloud map, air colour, BRDF option and ray shadows, each off by default), drawn under Fox's stencil split unchanged. Post-multiplying the light buffers is rejected (they already hold ambient and lamps). Gate: `tests/emu/sun_emu.cpp` against Fox's DXBC with extras off (night 13219, day 19303), then the seam score M5 in game.
5. The rivers' bed and shore height keep the terrain heightmap (ADR-0037); the shelter map is not a height source.
Open, not blocking S2: which rain constants follow rain strength (a second rain frame or the S0 log), when Fox picks `_NoIR`, which matrix builds the cascade box. Nothing built; in game: UNVERIFIED.

**Amendment 2026-10-19 (4), the fog belongs to the game (human: "It doesn't work very well. Let's use vanilla fog instead";
then "make the game's fog plus our sunbeams the default (ENHANCED preset too), and move our volumetric fog to the developer
tools' archive, off by default").** Evidence (`analysis/lighting_v1_progress.md`, "Our fog vs the game's"): the game's fog is
a volume (128 log-depth slices, its weather's, places' and missions' fogs, its sky and far backdrop mountains take the same
fog); measured on two captures ours was 10-20x thinner at 0.3-4 km; with the game's thickness our own light made a white veil
(screenshots 20261019153253 / 153345); the version with the game's light and ours as structure did not satisfy the human
either. Decision: (1) the term "fog / haze" is owned by the game; the player menu's "Fog and sunbeams" is OFF / SUNBEAMS (the
game's fog + our light shafts, ADR-0034), ENHANCED picks SUNBEAMS, a saved VOLUMETRIC loads as SUNBEAMS; (2) ADR-0030 stage 4
(`atmo_fog_cs`, with S7's sky haze, `fog_game_thickness`, `fog_game_light`) is archived: developer tools > ARCHIVED > "Our
volumetric fog", off by default, nothing deleted; (3) S7 keeps only "one curve" in NOW TESTING. Consequence: our clouds' shadows
no longer reach the air, and the sky keeps the game's fog over it (with the S6 clear-weather hold).

**Amendment 2026-10-17 (3), S0 built: world state v0 (human: "continue").** No visible change except one fix. (1) **One weather table** `g_atmoWx[6]` (`mgsvcs_lightmodel.h`): diffuseness, haze, overcast, ground fog + height and the clouds' five values per Fox weather id, replacing six tables in three files (`g_atmoDiffuseOf`, `g_atmoHazeOf`, `g_atmoOvercastOf`, `g_atmoFogGround`, `g_atmoFogHeight`, `g_cloudsWx`); rows 0-4 keep their values exactly; every consumer blends through `atmo_wx_mix` (the same lerp as before); the developer sliders point at the table and gained a "pouring" row. (2) **Id 5 (`POURING`, `TppDefine.lua`) accepted** (`atmo_update` took only 0-4, so a downpour read as "weather unknown" = clear); its row is a heavier rain (HYPOTHESIS until the log shows the game using it). (3) **Log only:** `atmo_sky_cs.hlsl` pass 0 copies Fox's raw light colour + exposure (state [17]) and the scene's fog rows 24-27 (state [18..21]) into spare rows of the state buffer; the menu readback (now all 24 rows) brings them to the CPU; one line "world (change / blending / minute)" with ids, blend, time, our d / haze, Fox's light elevation, raw strength, exposure and fog rows, on every weather change, every 2 s while a change blends and once a minute (recon R1 / R7 / R9 and the S1 anchor's data); `_snprintf_s(_TRUNCATE)`. Day / night still from the time of day: whether Fox's light constant tells sun from moon is read from this log first. Checks: fxc /WX all 5 passes 0.08-0.44 s, passes 1-4 byte-identical to before, pass 0 changed; plugin compile /W3 /WX clean (scratch build, `dist\` untouched). Deployed 2026-10-17 11:53 (human: "Build and deploy S0", the build also carries the motorcycle session's uncommitted changes); in game: UNVERIFIED.

---

## ADR-0043 — Footprints and tracks: a world contact map from Fox's motion pass, pressed into the G-buffer before lighting

**Status:** accepted, step 1 built + deployed (human 2026-10-12: "start with the contact map and footprints"; not lighting work, so it stays clear of the DXR session)
**Date:** 2026-10-12
**Phase:** 8 (world extras), pulled forward by the human

### Context

Fox draws flat footprint decals only (`Primitive_TppFootPrint_ps` in water; none on dry ground in the desert capture). The frame recon (FINDINGS "Ground recon") gives one slot where everything needed exists and no light is computed yet: Fox's camera-velocity draw (`MotionBlurCameraVelocity_ps` 6c37…, EID 11543 in materials-frame3483). There the G-buffer (RT0 albedo, RT1 view normal, RT2 roughness/spec/material index) is complete including Fox's own decals, and the object-velocity pass has written r = 1 on every moving pixel (characters, animals, vehicles, wind-animated trees). The stencil does not mark terrain (0 everywhere at the end of the G-buffer); the material index does (ground 19 / 20 in the desert, 21 in the river captures).

### Decision

One new module (`mgsvcs_ground.h`, `ground_prints.hlsl`), hooked at that draw, before it runs:
1. **Contact map**: a toroidal 2048² grid of 2.5 cm cells (51 m) round the camera. Static ground pixels (material in `[ground] materials`, not moving) record the ground height of their cell; moving pixels within `contact_height` above a known ground press it (print depth, atomic max). Prints recover slowly (`recover_seconds`).
2. **"Seen free" rule** instead of a list of what may press: a cell takes prints only after its ground was seen two frames in a row with nothing moving below `block_height` on it. Wind-animated trees always stand on their cells (no prints round trunks); a step lands on ground the camera saw a moment earlier. A cell never seen free (under Snake at load) takes no print until it is.
3. **Decal into the G-buffer** (RT0 / RT1, from copies): depression + raised rim from a smoothed print field, parallax march (the ground's own texture read where the pressed surface is seen), slopes added to Fox's detail normal, compacted (darker) albedo. Lighting, shadows, GI and the DXR work then light it like any ground. Depth is not changed (shadows inside a print come only from its normals).
4. Toggles: `[ground] enable` (hooks, restart), menu switch + sliders (WORLD > Footprints and tracks), debug views (prints red; contact map; ground test).

Rejected: tessellating Fox's terrain (2 m vertices, ADR-0037 lesson); replacing the terrain pixel shader (two large Fox shaders to port per map style, more fragile than a decal on its output); a CPU hook on character feet (reverse engineering per entity type, misses vehicles and bodies).

### Consequences

**Amendment 1 (2026-10-12, human: "check surface types first"):** the terrain writes the class of its top layer as the G-buffer index (FINDINGS "Terrain layers"), so softness is per class: sand / dusty dirt (20) 1.0, soil / earth (21) 0.8, grass (42) 0.4, rock / stones (19) 0.1, unknown ground (25) 0.5, everything else 0 (concrete, buildings, rock models: no prints). Stored per cell (3 bits) from the ground pixels, scales the press. Step 2 if mud must differ from dry soil: the dominant layer per pixel from Fox's select / weight maps (captured at the terrain draw) and a per-map 16-layer table; wetness from Fox's rain state.

**Amendment 2 (2026-10-12, human: footprints on roads):** roads, paths and pads are Fox terrain decals that leave the ground's class in RT2 (FINDINGS "Road decals"). Each decal draw is replayed into a road mask (alpha written as max, depth writes off); softness there falls to `soft_road` (default 0, menu slider). Cost: one extra small draw per terrain decal (about 200 a frame in the desert).

**Amendment 4 (2026-10-16, human: "yes" to tessellation for real depth):** the terrain grid is 2 m (unlike the river's 441 m polygons), so tessellation factor 64 gives ~3 cm vertices, the contact map's scale. Steps: T0 port Fox's terrain VS exactly (done, emulator PASS, FINDINGS "Terrain vertex shaders ported"); T1 hull + domain stages behind the port for the depth pre-pass, colour pass and sun-shadow pass of patches near the camera with prints (all three displaced identically or the depth test punches holes), domain shader = Fox's flat triangle minus the print depth along world up, factors 1 where no print; T2 contact detection adds the print depth back so ground heights stay undisplaced; normals + parallax decal stays for the detail. Untouched patches keep Fox's own shaders. **T1 built 2026-10-16** (emulator PASS, FINDINGS; works in game, human same day): every terrain draw (depth pre-pass, colour pass, sun shadow; Fox VS d5c4 / 0ea3 / 63e7 / 71a3) goes through our stages while `[ground] tessellation` is live; the switch is latched once a frame at the camera-velocity draw, so a frame's pre-pass and colour pass always take the same path (edge-pixel depth differs from Fox's by up to 6e-5 of the distance, see FINDINGS). Off by default; the decal skips its parallax while live; the contact pass adds the print depth back to recorded ground heights (T2).

**Amendment 5 (2026-10-16, human: build the three follow-ups before testing):** (a) **ground types from the terrain layers**: the contact pass replicates Fox's dominant-layer rule (select map + weight map, FINDINGS "Terrain layers") from copies of the terrain PS tables taken at a terrain draw, and reads a 16-entry softness table per map (Afghanistan / Africa, picked by layer 0's class 20 / 21; +2 = mud: x1.5 deeper, darker). Applied only where Fox's G-buffer class equals the class of that layer, i.e. on terrain: rock and cliff models that share class 19 keep their class softness (this also closes the rock-model gap of the consequences above). Rain (water module's eased rain level) softens ground by up to 40 % and darkens prints. `[ground] terrain_layers` off by default. (b) **crawling / lying bodies**: surfaces facing up (world normal y > 0.5) below `body_height` (0.45 m) on ground seen free press the ground beneath at `body_press` (0.6) of a foot; a standing leg faces sideways and adds nothing. Meta tags shortened to 11 bits per axis to hold the mud flag. (c) grass bend: ADR-0051.

**Amendment 6 (2026-10-16, human: "go ahead" on contact from below instead of screen-space detection):** each Fox object-velocity draw (GBufferVelocity / GBufferMaskedVelocity: every moving animated model with its current bones) is drawn a second time into a 1024 x 1024 D32 map (2.5 cm cells, 25.6 m round the camera) with Fox's own VS and PS, our cVSScene copy whose rows 4..7 = orthographic-from-below x inverse camera view (the VS computes clip = rows 4..7 x m_viewWorld x skinned position, VERIFIED), depth LESS: the lowest moving surface over each cell. A compute pass (`under_main`) presses cells whose lowest surface is within the contact height of the recorded ground, only after the cell was seen from below with nothing low over it (trees never are). Gives true sole / hoof / tyre / body shapes and contact the camera cannot see (grass, behind Snake); the camera matrices for the map come from the CPU copy of Fox's scene upload (load_scene_upload). Screen-space presses stay as the fallback (`[ground] contact_from_below = 0`, the default). Limits: ground heights still come from what the camera has seen; models Fox culls (off-screen) are not drawn.

Needs Fox's Motion Blur on (same as DLAA). Rocks or props that share a ground material index can take prints where something moving stands on them (step 2: compare against Fox's terrain heightmap as river v3 does). Cost: one full-res compute pass, two 4M-cell passes, two G-buffer copies, one fullscreen pass that discards outside active 16x16-cell tiles (to be measured).

---

## ADR-0042 — Stage 1: hardware ray tracing (DXR) beside the game, starting with per-pixel sky light / AO

**Status:** accepted, step 1 (offline prototype) done 2026-10-12 (human: "It still looks bad, nothing like the path tracing version", then "Yes" to starting the DXR test instead of polishing the voxel band)
**Date:** 2026-10-12
**Phase:** 5c (ADR-0040 Stage 1)

### Context

The voxel band is right on average after calibration (ADR-0040 U2c) but cannot look like path tracing where geometry is thin and dense (Mother Base: railings, pipes, grating): 0.25-2 m voxels, 6 cones per half-res pixel, and it reshapes Fox's ambient instead of replacing it. The snapshot system (ADR-0040 U2b) already extracts the frame's triangles (verified against Fox's depth), the main unknown of route 2.

### Step 1 result (offline, `tests/rt/rt_proto.cpp` + `rt_sky_cs.hlsl`, `tools/rt_compare.py`)

D3D12 device on the high-performance adapter (the default adapter on the laptop is the integrated GPU: tier 0), **RTX 4060 Laptop: DXR tier 1.2**. One snapshot (349 k triangles, 1280x720 half-res pixels): BLAS build 2.6 ms (23 MB), TLAS 0.03 ms; inline ray queries in a compute shader, sky light per pixel: 1 ray 0.5 ms, **4 rays 2.0 ms**, 16 rays 8.1 ms. Against the 64-ray reference (same quantity): **no bias (ratio 1.000)**; error after an edge-aware spatial blur (no history) 0.238 / **0.173** / 0.151 for 1 / 4 / 16 rays, vs about 0.25 for the calibrated voxel band on the same frame, with triangle-level detail.

### Next steps

1b. In game: D3D12 device on the game's adapter, a shared texture + shared fence with the game's D3D11 device (`ID3D11Device5::OpenSharedFence`, `OpenSharedResource1`), D3D11 signals after the G-buffer, D3D12 traces, D3D11 waits before the ambient apply. Test: a ray-traced sky-visibility debug view.
1c. Triangles every frame: stream output folded into the voxelizer's single re-issue (one GS with a stream-output declaration and rasterized stream 0) into a buffer shared with D3D12; BLAS rebuilt per frame first (budget check: ~1 M triangles), static caching / refit later.
1d. RT sky light / AO replaces the voxel band's sky term up close (voxel band keeps bounce + far field); scored with snapshots like U2. Then lamp and sun shadow rays, then bounce.

**Amendment 2026-10-19, the RT stage (human: "it doesn't really look like ray tracing"; "Start the RT stage now with R1").**
Today's rays carry only diffuse light (sky visibility + bounce, 8 rays per half-res pixel, denoised): none of what reads as
ray tracing. Stage plan: **R1 ray-traced reflections** (water, wet ground, glass, metal, vehicles), **R2 ray sun shadows
beyond the cascades** (with exact leaf cut-outs: the retry conditions of world_state_research 3.7), **R3 a stronger bounce**
(spatial reuse, no history), **R4 short contact rays**. Each behind a NOW TESTING switch, checked offline first.
R1 built (not deployed): the light pass marks reflective pixels (rt_rad_cs a = roughness), the ray pass traces one ray per
reflective pixel along the mirror direction spread by roughness (shared rt_refl.hlsli), hit light from the frame or the light
memory, into the lamp output's spare zw (no new D3D12 / D3D11 sharing); rt_refl_cs.hlsl turns it into the change to the game's
own reflection (its material factor, as voxel_refl_cs) into the combine's t23, with the position match of rt_resolve and a
roughness blur over neighbours. `[lighting] ray_reflections` (NOW TESTING, on), `ray_refl_strength`, `ray_refl_max_rough`,
`ray_refl_blur`. Offline: tests/rt/run_rt_refl.bat (synthetic scene through the shared ray code).

**Amendment 2026-10-20, RTGI v2 (human: "Can we focus on vastly improving/remaking our rtgi first or maybe rtao if makes
sense?"; then G0 + G2, G1, G3 offline, then "Port RTGI v2 into the game ... behind a NOW TESTING switch with RTGI v1 archived.
Build it, don't deploy yet").** Scored against a path-traced truth on three snapshots (G0, `tools/rtgi_score.py`), the v1
gather had the right brightness but misplaced, blotchy light indoors (shed: 45 % within 25 %) and grey bounce where the truth
is warm, because its hits bring the game's own flat ambient. Decision: the ray-traced GI is gathered by **screen probes** (G2:
one per 8 x 8 half-res tile, 256 rays around the shading normal, shared with same-surface neighbours, adaptive probes, no
placement jitter), fed by the **light memory v2** (G1: cells keep the visible pixels' albedo and direct light and OUR indirect
light, relit by their own short gathers: multi-bounce from our light), with **contact rays** per pixel (G3: far light from the
probes x the pixel's open share, its own near light). A per-probe direction term was tried and dropped (dark outdoors on grass,
kept off in the offline code). In game (`src/plugin/mgsvcs_rtgi2.h`, `rtgi_v2_cs.hlsl`) it writes v1's output format, so the
resolve, sky model, S3 / S6 and the takeover are unchanged; `[lighting] rtgi2 = 1` NOW TESTING, v1 archived (developer tools).
Checked offline with the game's own shaders: shed 96 % (v1 44 %), outdoors 98-100 %, less flicker, 7-9 ms GPU. Deployed 2026-10-20 for the in-game A/B.
Details, scores and what was tried: `analysis/rtgi_v2.md`.

**Amendment 2026-10-21, Lighting v1 frozen (A4; human after the freeze card and its re-tests: "It seems fixed", then "go").**
The look is every switch in the developer tools' LIGHTING V1 block as ticked, with the code defaults equal to `src/ini/mgsvcs.ini`
and to the human's tested install (checked for all ~50 keys on 2026-10-21): S1 anchor + visible sun (4 deg floor), S2 rain combine copy +
fog hand-back, S3 sky light from our sky (night hand-back), S4 clouds (scale v3, formation v2, clear sky behind them, the
game's weather fade), S5 distant sun copy (cloud shadows past ~100 m), S6 shade from our clouds' sky at the game's level (also
without the rays), S7 one curve (the sky takes the land's eye adaptation); RT: RTGI v2 (steady rays, strict hits, lamps for
unseen surfaces, leaf share 0.6, relief lift, turn-edge fill from the same surface), R2a far sun shadows (from 50 m, far leaf
share 0.5 with steady world-keyed rays), R1 reflections; the freeze card fixes: the game's night sky behind our clouds
(`sky_night_game`), our deck at the game's sky level in overcast and at night (`cloud_game_level`, lift up to x16), and the
game's far mountain backdrop darkened with the land (`backdrop_exposure`: our eye adaptation x, at night, the sunbeams' haze
dimming at ~4 km; `mgsvcs_backdrop.h`). Player menu: the ENHANCED preset (Volumetric clouds ON, Sky PHYSICAL, Sunlight colour
PHYSICAL, Fog SUNBEAMS, Eye adaptation NATURAL); Global illumination stays SCREEN-SPACE in ENHANCED, RAY TRACED is the opt-in
for DXR cards until the performance pass. Archived at the freeze (developer tools > ARCHIVED, off): the physical cloud level.
Dropped before shipping: the game's fog volume over our clouds (offline it erased every cloud below ~30 deg). Open after the
freeze: the dawn colour seam (our peach dawn sky behind the game's near-white haze, 06:54), R2b exact leaf cut-outs, casters
behind the camera, the near ray-traced shadow hybrid, reflections from the light memory, the performance pass. Evidence and
measurements: `analysis/lighting_v1_progress.md` (freeze card round and re-tests 1-3), `tests/human/lighting_v1_freeze_card.md`.

---

## ADR-0041 — Sun shadow range and resolution set natively (in memory), not by editing gr_init_dx11.lua

**Status:** accepted, step 1 (log only) built (human 2026-10-11: "yes" to doing natively what Nexus mod 1011 "Beyond Ultra Settings" does)
**Date:** 2026-10-11
**Phase:** 5c

### Context

Beyond Ultra (Nexus 1011, read 2026-10-11) edits the game's `gr_init_dx11.lua` through SnakeBite: an extra shadow "cascade" (shadows further out), shadow resolution up to 16k, longer LOD / draw distance. It targets exactly the gap ADR-0040 measured (no sun shadows beyond ~100 m: 19-35 % of sunward far terrain unshadowed). We do not edit game files (rule 3), and our sun pass copy / shafts assume Fox's 4 cascades in a 2x2 atlas (VERIFIED from the disassembly), so the mod cannot simply be installed.

Recon (static, exe 1.0.15.4, `mgsvtpp.exe` and `mgsvtpp_offline.exe` identical here): strings `DirectionalLightShadowResolution`, `CascadeShadowRangeScale`, `EnableCascadeShadowBlend` are referenced only inside one function at **RVA 0x1f07e0** (refs 0x1f0ad2 / 0x1f0b96 / 0x1f0bd8), whose 14-byte prologue is identical to the lamp-budget preset reader at 0x20bc00 (ADR-0035 B1, detour proven). Separately `shadowRange`, `shadowRangeExtra`, `shadowRangeHi`, `hiResShadowRange`, `isCascadeBlend` are referenced from entity-loading code (0x771506.., 0x1c46fc3..): **LIKELY** per-level sun-light entity properties (fox2), a second layer.

### Decision

Change the values where the game reads them, before the renderer sizes anything (overwriting lamp counts after the fact broke the game, ADR-0035 B1): (1) log-only detour on 0x1f07e0 (`[sun_shadow] preset_log`, `mgsvcs_sunpreset.h`) to find the shipped values and their layout; (2) overrides with menu values, off by default; (3) adapt the sun copy / shafts if the cascade layout changes; (4) measure the far-shadow gap and the frame cost. In memory only, bytes checked first, offline play only (rule 3b).

---

## ADR-0045 — Photo mode / trainer: IGCS-style code hooks in our plugin, menu in the game's own UI style

**Amendment 2026-10-14 (pause, filters, frame).** IGCS's timestop byte bugged the game (removed 2026-10-11). The pause now uses the game's own Lua: `TppPause.RegisterPause / UnregisterPause` + `TppGameStatus.Set / Reset(.., "S_DISABLE_PLAYER_PAD")`, exactly what `TppException.lua` does around its dialogs. A module (`mgsvcs_photolua.h`) rides the hitmarker's Lua bridge (ADR-0046: one forward declaration, one call and the enable condition added to `mgsvcs_hitlua.h`). It wraps `TppMain.SetUpdateFunction` so the mission's update list calls its `OnUpdate` every frame; never in FOB; everything pcall-protected. Offline: `tests\emu\run_photolua_emu.bat` 16/16 on Lua 5.1.5; the hitmarker's test still passes. It is active from the next mission start / checkpoint after launch. Filters: VANILLA, BLACK & WHITE and MGS1 CODEC (`photo_filter.hlsl` over a copy of the swapchain image), 80s MOVIE (switches ADR-0047's film print; the previous state is put back on leaving). Letterbox / crop (10 aspects) and a grid (thirds, golden ratio, centre) are drawn with ImGui; the grid hides with the panel. Roll on Z / C.

Date: 2026-10-11. Status: accepted (human asked for it: photo mode with time of day, weather, DOF, free camera, in a menu styled like the game's).

Options weighed: Infinite Heaven (Lua; not installed, its own menu); Zeta (an IH mod manager, no photo features); Otis_Inf's IGCS MGS5 camera (BSD-2, source public, but its menu uses a Present hook, which crashes with IHHook: ADR-0007/0008); our own.

Decision:
1. **Game controls by in-memory code hooks, the IGCS way, inside `mgsvcs_core`.** Byte-pattern scan (no fixed addresses), each site jumps to a small stub that records the game struct's address and, while ours is active, skips the game's write. Offsets and patterns from IGCS `Cameras/MGS5` (credited, BSD-2 notice kept). Memory only, offline only (rules 1, 3); the game's hook check looks at modules, not code (FINDINGS "Hook check"; the local-lights hook already patches code).
2. **Menu: our ImGui menu, restyled after the game's.** Step 1 (done, untested look): MGSV's own font from the player's files (`mgsvcs_ffnt.h`, FINDINGS "UI files"). Next: colours / bars / layout read from the game's options-menu `.uif` (format per pt-pc, MIT), else measured from screenshots. Fox's own UI system (authoring `.uif` screens) rejected: no tooling, months of work.
3. **Every hook toggleable** (`[photo] enable`), installed only if all its patterns match exactly once; any mismatch = that feature off + a log line, never a guess.

Evidence: `tools/aob_scan.py` on the 1.0.15.4 exe (2026-10-11): all 12 IGCS sites found exactly once. 8 match the 1.0.12 bytes, 2 match once the rip-relative bytes are wildcarded, and 2 (time of day, timestop) differ only in instruction encoding (`48 8B CB` vs `48 89 D9`).

Milestones: P1 game state without a free camera (pause, time of day, weather, Fox DOF, FOV), P2 free camera (keyboard / mouse / pad, cutscenes), P3 menu look (options-menu `.uif`), P4 photo extras on our passes (exposure, grading, letterbox, hide HUD, capture without the menu).

---

## ADR-0040 — Unified lighting: one owner per light term, an offline reference renderer, then a DXR feasibility step

**Status:** accepted, Stage 0 in progress (human 2026-10-10: "yes" to the staged plan; "don't remove the old work, just deactivate it in the menu with a deprecated note, and add the new one, so it's easier to test things out. Also take into account all other effects we built")
**Date:** 2026-10-10
**Phase:** 5c (lighting), supersedes the open-ended additions of ADR-0039

### Context

Human asked what full ray tracing / path tracing / "Lumen" would take: every light casting its own light and shadow, sky light driven by sun and moon, everything dynamic, without bugs, done systematically. Answer recorded (chat 2026-10-10): three routes. (1) The voxel system on a clean base, (2) a hybrid with hardware ray tracing (a D3D12 device beside the game's D3D11 device, shared textures + fences; the game's device answers QueryInterface for `ID3D11Device5`, which has the fence API; triangles from Fox's own vertex shaders by stream output), (3) a full path tracer replacing Fox's lighting (RTX Remix scale: out of reach). Prior art checked: `github.com/LoreanXavier/pt-pc` (MIT, native Vulkan re-implementation of P.T.; ray-traced shadows / AO / floor reflections, not path tracing; its `raytracing.cpp` layout = BLAS per static submesh cached, skinned meshes skinned in compute and rebuilt per frame, TLAS per frame, alpha-tested instances non-opaque) is the blueprint for route 2's data layout, not code we can drop in (it owns its renderer).

Why the last rounds kept producing new bugs (ADR-0039 amendments: black shade, flicker, leaks, hills going black, double darkening), three root causes:
1. **Scene data** is what Fox draws (frustum-culled, no grass, fat coarse voxels, never-seen surfaces have no colour).
2. **No owner per light term.** Fox's ambient (sky SH + probes with baked bounce and artist lift) x GTAO x bitmask AO x voxel AO/near-field + SSILVB + RTGI + path tracing: every fix moved the balance.
3. **No ground truth.** Judged by eye from screenshots.

### Decision

**The light budget.** Every pixel's light is the sum of these terms, each computed by exactly one owner; the screen-space / voxel / Fox estimators split a term by **distance band**, never stack on the same band:

| Term | Owner (unified mode) | Band split |
|---|---|---|
| Sun / moon direct | our sun pass copy (soft shadows, BRDF; ADR-0032, `sun_brdf`) | cascades for everything they resolve; Bend contact shadows only below a shadow texel |
| Lamp / fire direct | Fox lamp shaders; ours (`local_light_ps`) for no-shadow point lamps + flashlight | visibility = min(screen-space contact march <= 1 m, voxel cone) |
| Sky light (ambient diffuse) | one estimator: sky visibility x Fox's live sky map | screen space 0 .. ~0.5 m (contact AO), voxels 0.5 m .. reach, Fox's ambient beyond reach and as fallback |
| Bounce (indirect diffuse) | same estimator as the sky light (the rays that do not see the sky see a lit surface) | same bands; Fox's baked probe bounce only beyond reach |
| Indirect specular | a chain, not a sum: SSR -> voxel cone -> Fox sky / cubemap | first one that hits wins |
| Participating media | Fox fog + our shafts (ADR-0034) | shafts' extinction must not repeat Fox's fog extinction (checked against the reference) |
| Exposure | Fox's meter + our eye adaptation | outside the comparison point: references are compared in light-buffer units before exposure / tonemap |

Concrete double counts this removes in unified mode: GTAO radius 2 m and the bitmask AO's 5 m both overlap the voxel band (both shrink to the contact band), SSILVB's bounce (intensity 6) overlaps the voxel bounce (contact band only), Fox's probe bounce overlaps the traced bounce inside the reach.

**Inventory of every effect and its place** (nothing deleted; "deprecated" = default off, controls moved to a collapsed menu group "Older lighting experiments (deprecated)" with a one-line note naming what replaces it):

| Effect (ADR) | Today | Unified mode |
|---|---|---|
| Sun pass copy + soft shadows (0032), BRDF (materials) | on | kept, sun / moon owner |
| Contact shadows, Bend (0027) | on | kept, below-texel band |
| GTAO (0014) | on, 2 m | kept, radius capped to the contact band |
| SSILVB GI + bitmask AO (0029) | on, intensity 6, 5 m | kept, contact band only |
| Fox ambient (SkyLight_Encode) | base | far band + fallback |
| Ambient takeover (`sky_light_ps`, 0039) | slider 0 | deprecated (the unified estimator replaces it) |
| Voxel AO `rt_ao` (0038) | superseded by near_field | deprecated |
| Near-field traced ambient (0039 "near traced, far Fox") | on, mix 0 | becomes the voxel-band owner; its mix / reach set from reference numbers |
| RTGI gather `rt_gi`, RTGI v2 cones | adds nothing while near_field runs | deprecated (folded into near-field) |
| Lit voxels, lamp memory, path-traced voxels (0039) | on / pt off | kept as the radiance source the near-field reads; path tracing judged against the reference |
| Second bounce pass `multi_bounce` | on | deprecated if path-traced voxels match the reference |
| `pt_ambient` (0039) | off | deprecated |
| Radiance cache / sky occlusion (0036) | off | deprecated (already off) |
| Lamp screen-space + voxel cone shadows (0035 B1, 0039) | on | kept, lamp owner's visibility |
| Voxel reflections `rt_refl` (0039) | on | kept, middle link of the specular chain |
| Water SSR + voxel water reflections, caustics (0031 / 0037, water session) | on | untouched; same specular chain; caustics stay a direct-light modifier |
| Light shafts (0034) | on | kept; extinction checked against Fox fog |
| Eye adaptation `[exposure]` (0039) | on | kept; outside the comparison point |
| Tonemap GT, grade, SMAA / DLAA, bloom | | outside the light budget |

The switch is a new top-level menu combo **"Lighting model: Unified (ADR-0040) / Legacy stack (deprecated)"**; Legacy restores today's behaviour exactly, so every step stays A/B-able in game.

### Stage 0 (now): reference + scoring, then the unified mode

| # | Work | Gate |
|---|---|---|
| R1 | `tools/rdc_export_scene.py` (headless qrenderdoc): world-space triangles of every G-buffer and sun-shadow draw (post-VS positions x inverse of each draw's own cVSScene rows 0..3; shadow draws add geometry behind / beside the camera), the lighting inputs (sun cPSLight, every lamp's cPSLight, Fox's sky map + its cPSObject at SkyLight_Encode), the G-buffer, and Fox's light buffer after ambient / sun / lamps | export loads, triangle count sane, a depth image rendered from the triangles matches Fox's depth |
| R2 | `tests/ref/` CPU path tracer (BVH, multithreaded, minutes per frame): primary surface = Fox's G-buffer (exact), secondary hits = triangles; outputs per term: sun direct (ray shadow), lamps (ray shadow), sky light, bounce (N bounces), in light-buffer units | deterministic, converged (two seeds agree within 2 %) |
| R3 | **Calibration gate**: on open flat ground the reference sky term equals Fox's ambient (Fox: `w = 1` -> ambient = sky(N)); reference sun direct equals Fox's sun pass where both see the sun | within 5 % median |
| R4 | Score vanilla Fox against the reference on the test set (below): per-term error tables + false-colour images in `bench_report.md` | table exists |
| U1 | Unified mode in game (menu combo, band rule, deprecations), defaults from R4; Legacy = today | human A/B |
| U2 | Score our build: the same scenes captured with the mod active (`disable_in_renderdoc = 0`), same export | our error < Fox's in the voxel band, no scene worse |

**Test set v1** (existing captures, vanilla): `sky_sun_clear_day`, `sky_sun_low_day`, `sky_overcast_day`, `sky_twilight_africa`, `phase2a_field_exhigh` (night, moon), `light_campfire_night`, `light_camp_lamps_night`, `materials-frame3483` (Snake in sun). Missing: a daytime shelter (tent / roof at noon, the scene that failed in ADR-0039) and a cave or interior: two captures to ask for.

**Reference limits (recorded up front):** geometry is what the frame drew (G-buffer + shadow cascades): nothing the frame skipped; secondary-hit albedo = Fox's G-buffer where the hit is visible on screen, else the draw's mean visible albedo, else 0.3 grey; diffuse only in v1 (specular reference later); grass / alpha-tested leaves treated as opaque in v1.

### Stage 1: DXR feasibility (after U1)

(a) D3D12 device beside the game's, one shared texture + shared fence, paint a test colour into the game's frame; (b) stream output of world-space triangles at the G-buffer draws we already re-issue for voxelization (ADR-0039 step 2), BLAS cached per static mesh, rebuilt per frame for skinned (pt-pc layout); (c) sun shadow rays for one frame vs Fox's shadow map in the emulator. If (a) fails, route 2 is dropped and the voxel band keeps the job. If it works: DXR takes sun / moon / lamp shadows, AO and sharp reflections; voxels keep multi-bounce.

### Stage 3: sky from sun and moon

ADR-0030's Hillaire sky becomes the single sky source read by the sky light, the voxel lighting and the reflections. Open: whether Fox lights the night through the sun pass with the moon's direction (recon).

### Consequences

- No new visual feature lands until R1-R4 exist; every later change gets a number per scene plus the human's look.
- Denoising stays spatial / world-space only (ADR-0039 constraint); DLSS Ray Reconstruction stays an option the human may choose later (needs the DLAA motion-vector work; pt-pc's `docs/upscaling.md` approach noted).

### Stage 0 progress (2026-10-10): R1-R4 done on 8 vanilla scenes

Built: `tools/rdc_export_scene.py`, `rdc_ps_alpha_flags.py`, `ref_io.py`, `ref_scene_build.py`, `ref_prepare.py`, `ref_compare.py`, `ref_run.py`, `ref_summary.py`, `tests/ref/ref_trace.cpp` + `run_ref.bat` (CPU path tracer, binned-SAH BVH, threads). Gates pass in every scene where they apply: geometry (< 1 % of vertices off Fox's depth), sky 0.969-0.991, sun 0.995-0.999, lamps 1.001 / 1.002, two seeds within 0.01 %. Table in `bench_report.md`, facts in FINDINGS "Light transport vs an offline reference".

Fixed on the way (each would have produced a wrong reference): unflushed scene file read for categories; sRGB albedo view; post-VS vertices parked at w ~ 0 (giant false triangles); ray start offset (geometric normal from depth + 2 cm / 0.2 % minimum hit distance: thin grass and normal-mapped surfaces hit themselves); sky radiance = order-2 SH deconvolution of Fox's irradiance map (map / pi was 9 % low overcast); grass / leaf cards measured per material from Fox's depth (most G-buffer shaders discard, so the discard flag alone is useless); lamps drawn twice (stencil pass) and before the sun pass (terms split per event in draw order).

What the numbers say for U1:
- **Near band is where Fox is wrong**: 0-10 m Fox's ambient is 1.2-2x the reference (characters ~2x, Fox's AO ~1 on them); beyond 40 m in daylight it is within 3-15 %. So the voxel band (0.5 m .. reach) carries the correction and "Fox beyond the reach" is justified **by day**.
- **Nights are not**: under probes Fox is ~1.8-1.9x at every distance (campfire). The far band at night needs Fox's live sky (moon) term instead of the probes, i.e. the measured version of `ambient_takeover`, gated by the sun pass colour (moon = dim blue sun).
- **Characters need occlusion** (skinned meshes: dynamic voxel layer + the contact band).
- Candidates for later stages, now measurable: far-field sun shadows (Fox has none beyond its cascades: 19-35 % of sunward far terrain should be shadowed), lamp shadows for no-shadow lamps (7-16 % of lamp-lit pixels lit through geometry; our `local_light_ps` shadows target exactly this).

Next: U1 (unified mode + deprecated group in the menu), then U2 needs captures with the mod active (`[core] disable_in_renderdoc = 0`); and two new vanilla scenes the set lacks (daytime shelter at noon, a cave / interior).

### U1 built (2026-10-10), deployed, human A/B pending

Checked offline first: a blanket night correction (Fox's probes replaced by its live sky term = `ambient_takeover` 1 at night, night detected from the raw sun constant: day >= 7 773, night <= 21 in the 8 captures) scored campfire 1.80 -> 1.05 but camp lamps 1.21 -> 1.33, night field 1.22 -> 1.20 and every day scene slightly worse: **not adopted**. The campfire's 1.8x is more likely its probes baking the fire's glow on top of Fox's live fire light (HYPOTHESIS).

Built (`src/plugin/mgsvcs_lightmodel.h`, `[lighting] model` / `contact_radius`, menu "Lighting model"): Unified (default) caps the screen-space GI / bitmask AO reach at the contact band (1 m), holds the deprecated paths without dependents off (path-traced pixels, ambient takeover, radiance cache + sky shadowing) and shows the voxel band (near-field) controls first; the voxel-world and light-cache sections sit in a collapsed "Older lighting experiments (deprecated)" group (still the voxel world's own switches). Legacy = the previous behaviour exactly. Everything else unchanged until U2 measures Unified vs Legacy.

**White screen at start-up (human, first U1 launch), fixed:** not U1. `VgFreeLightPos` (ADR-0039 lamp housings, `voxel_trace.hlsli`, 11:19) ran a full 6-level `VgSample` for 5 taps x 7 heights, inlined into `voxel_lamps_cs`'s loops: fxc needed 223 s, the game ~6 min (log: 15:09 "gi compiled" -> 15:15 "light shafts compiled"), the screen white meanwhile. Now one level search at the lamp, then direct reads of that level: 9 s (2 s without the lift). Every custom shader time-compiled: none other above 7 s.

### U2 prepared (2026-10-10)

Human: "couldn't the too-bright-up-close issue be the auto exposure? should we remove it for now, so we have a standard?" Answer recorded: no for the measurement (Fox's sky, sun and lamps all carry the frame's exposure, the reference uses the same values, and near / far differ within one frame: 1.6x vs 1.04x), yes for testing (auto exposure re-adapts and hides an A/B change). Done: our eye adaptation `[exposure] enable` now 0 by default (code + menu kept); new **exposure lock** (`[lighting] exposure_lock`, menu toggle, never saved by the menu, off by default): Fox's exposure row `cPSScene[23]` captured from the first camera upload after locking and written into every later upload (the only place the plugin now edits Fox's uploads; risky kind of hook, ADR-0024 jitter v1).

U2 tooling: the plugin sets RenderDoc markers when a capture tool listens (`lm_marker`: "mgsvcs:combine" after our combine draw, "mgsvcs:ambient" after our ambient passes). `rdc_export_scene.py` finds our copies by their constant buffers (cMgsvcsSun / cMgsvcsSky / cMgsvcsParams / cMgsvcsLocalLight) as well as Fox's hashes, exports `AMB_OURS` (light buffer after our ambient passes) and `MOD_ACTIVE`; `ref_prepare.py` rebuilds what our combine shows as ambient (AO source, contact share, bitmask AO, screen-space GI, ambient level) into `amb_shown.npy`; `ref_compare.py` scores that. Vanilla export re-checked (same draws and data). Protocol: per spot three captures, Fox (End key: all effects off), Legacy, Unified; game INI `[core] disable_in_renderdoc = 0` while capturing.

**Under RenderDoc (human 2026-10-10, offline exe):** no menu, no beeps, no visible effects; two captures taken (`outside.rdc`, `inside.rdc`), not usable for U2 (mod only half active). Log of both RenderDoc sessions: plugin hooked, bind-time swaps active (AO, grade, combine), but every draw-time handler silent (no "menu ready", no GI, no "saw Fox's ambient upsample draw", no voxel world) while Steam sessions show all of them. **HYPOTHESIS:** a game call passes our hooks twice under RenderDoc (its wrapper context, then the real one), with different context / shader pointers, so the "this shader is bound on this context" tests fail. Fix built: re-entrancy guards on PSSetShader / VSSetShader / Draw / DrawIndexed / DrawIndexedInstanced hooks (the inner call goes straight to the original; never nested in normal play) + one log line the first time nesting happens. Capture cycle (`[lighting] capture_cycle`) added because the menu does not work there either: Fox / Legacy / Unified every N s with 1 / 2 / 3 beeps, mode stored as a "mgsvcs:mode=" marker per frame and read by the export.

### U2b: the plugin's own snapshots instead of RenderDoc (2026-10-11)

Second RenderDoc run with the guards: still no beeps and no draw-time effects, and **no nesting logged**: the hypothesis above is wrong (guards kept: harmless, never nested in normal play). Cause still unknown (the game binds far fewer shaders under RenderDoc). Human: "Is there a better way for you to work on this in an auto way?" -> "yes, build the snapshot system". **Decision:** the plugin records what the reference needs itself, during normal Steam play (`src/plugin/mgsvcs_snapshot.h`, `snap_so_gs.hlsl`): one request (menu button, `[lighting] snapshot_hotkey` = Home, or `auto_snapshot_minutes`) runs Fox (all off), Legacy, Unified for `snapshot_frames` (30) each and records the last frame of each into `<game>/mgsvcs_snapshots/<time>_<mode>/` in the RenderDoc export format: sky pass inputs, light buffer after Fox's ambient and after ours, sun / lamp constants, normals, combine inputs (incl. our GI / AO / params), and the frame's triangles by stream output from every depth-writing cVSScene draw (G-buffer + shadow passes; tessellated draws skipped as in the RenderDoc export). Staging copies during the frame, readback at the next combine on the immediate context, files written by a background thread. `tools/snap_import.py` copies them to `captures/emu/ref_snap_*` and runs the reference + summary. Differences from the RenderDoc path: no per-lamp / sun light buffers (sun and lamp gates skipped; lamps deduplicated by identical constants), card opacity pooled per bound pixel shader pointer. UNVERIFIED in game. First run (human, 2 snapshots): every frame recorded, all six dropped: **Fox records the lighting combine on a deferred context** (VERIFIED by the log: "combine never ran on the immediate context"). Readback moved to right after Fox's ExecuteCommandList on the immediate context, two frames after recording.

### U2 results and U2c: voxel band calibrated offline (2026-10-11)

U2 (3 spots x Fox / Legacy / Unified, plugin snapshots): Fox's ambient 1.45-3.74x the reference within 40 m; ours 0.15-0.56 (too dark); beyond 40 m all near 1. Split of ours (spot 1): the screen-space AO / GI on top change it by 5-15 %, the voxel band's factor R was 0.27-0.34 where the reference asks 0.48-0.60. Decision: replay the near-field pass offline. Snapshots now also save the density volume, the lit grid, the pass's parameters / scene constants and outputs; `tests/emu/nf_emu.cpp` replays `voxel_nf_cs.hlsl` on them (VERIFIED: matches the game's own output to 0.05 %); `tools/nf_compare.py` scores R and its parts (sky seen T, bounce H) against the reference. Measured: cones saw ~4x too little sky and up close brought back ~10x too much bounce (self-hits on the dilated voxels around the surface). Knobs added (`NF_START`, `NF_DCUT`, `NF_ABSORB`, `NF_HIT_GAIN`), swept on 2 snapshots, checked on 2 held out: **R error 1.37 -> 0.47 on the held-out pair** (0.59 -> 0.20 on the tuning pair); new defaults start 3 cells out, density < 0.3 empty, absorption 1.0, hit gain 0.75. Open: hit gain is a correction (lit voxels read too bright: find why), one held-out scene still 1.5-1.9 beyond 40 m.

**Soft sun shadow fix (human, snapshot 20261011_215531: tree penumbra "like a negative" over Snake / tripod shadows):** the two-layer path's wide far layer skipped texels whose stored blocker was a near caster, so it read them as open sun and brightened around near shadows. Now the far layer counts every blocker and the layers combine by min. Sun emulator on materials-frame3483 (no near / far overlap): unchanged (0 pixels differ); the bug spot itself needs the in-game check (snapshots do not save the shadow atlas).

---

## ADR-0037 — River v3: a terrain-aware river (Fox heightmap bed, projected flow, wave perturbation) on Fox's own tessellated river meshes

**Status:** proposed (human 2026-10-08: "a new river system like RDR2 / Crimson Desert, water that interacts with shore, rocks, grass, player, waterfall, gunfire; tessellated river or shallow water equation, do what you think is best; flow faster/slower with terrain and obstacles; colour/properties by location, Afghanistan or Africa"); R1 in progress
**Date:** 2026-10-08
**Phase:** 7 (ADR-0035 C3 "Rivers restart" + C4 caustics). Supersedes the river parts of ADR-0031 amendments 2-3 (W9 simulation, field "river mode"); the ocean is untouched.

### Why the previous river failed (evidence, not opinion)

Human verdict on v2: "the foam reacts but there is no 3D deformation and it is not better than Fox". Reading our code and the captures:

1. **Everything was inferred from screen space.** Bed = what the depth buffer happened to see, shore = guessed from depth bands, obstacles = "geometry near the surface". The last in-game river log (2026-10-06) shows `0 over river, 0 obstacle` while the flow map held 21 949 river texels: the chain broke at its first link and nothing downstream could move.
2. **Three overlapping mechanisms** (flow map, interaction field "river mode", W9 shallow-water solver), each with its own guesses; none drove the *visible* geometry strongly: the 3D surface was 0.12 m of noise amplitude plus a field bump, hidden under Fox's uniform normal-map scroll.
3. **The flow itself was never measured.** The flow-map pass assumes "flow = along the mesh u axis, 1 m/s". FINDINGS (River v3 recon): the mesh UVs are not aligned with the channel; Fox's direction is the uv-space scroll vector of `cPSMaterial[0]`.
4. **A full nonlinear shallow-water solve needs a perfect bathymetry** and produced the "foam sheets" (small bed errors become spurious pressure gradients). Rivers here are 0.1-0.4 m deep, so every error is large relative to the depth.

### What we now know (VERIFIED, FINDINGS "River v3 recon")

- **Fox's terrain is a heightmap we can read**: the terrain VS (`NewTerrain_Depth_vs`, hash `d5c49820e663fd0e`, same on Afghanistan and Africa) fetches heights from a 1024x2048 R16 atlas through a 128x128 tile table (2 m grid, 64 m tiles). Our port of its math matches the depth buffer: **82 % of pixels within 10 cm, 99.9 % within 2 m**. The riverbed, banks and valley are all in it.
- `depth - terrain` isolates what the heightmap does not contain: **boulders, Snake and NPCs, tree trunks, grass**. That is exactly the obstacle / body set a river needs, with no heuristic depth bands.
- **The shore is exact**: wet = `river polygon surface - terrain > 0`. Fox's flat polygons extend under the banks (36 % of the area in the measured reach); the heightmap clips them.
- The flat reach is **~0.2 m deep, almost no bed relief**: speed variation must come from the banks, the obstacles and the reach slope (cascades), not from bed relief. Prototype on the real data (numpy; moves to `tests/river_flow_ref.py` in R1): an authored 1.0 m/s flow projected around the real boulders and banks gives speeds from p5 0.17 to p95 1.17 m/s over the fluid cells (slow behind and between the boulders, fast through the neck and along the banks; a minimum depth and a bank taper are still needed, banks reach 7 m/s without them), divergence 0.48 -> 0.02. On a synthetic 5-cell rock in a channel: 1.00 far upstream, 1.16 beside, 0.41 in front, 0.59 behind.

### Decision

**Tessellation or shallow-water equations? Both, with different jobs, and not the full nonlinear solver.**

- *Display* = Fox's own river meshes, tessellated and displaced (hull + domain shader, already working in-game). Coverage, UVs, TBN, fog, refraction stay Fox's; no seams, no guessing where water is.
- *Physics* = two cheap, stable layers on a world-anchored toroidal grid around the camera (256 x 256 at 0.5 m = 128 m; waves 512 x 512 at 0.25 m later):
  1. **Steady flow** (depth-aware continuity): authored discharge `q* = H * u_fox` is projected to be divergence free with solid walls at banks and obstacles (Poisson, warm-started red-black Gauss-Seidel, screened with a small leak so cut-off pockets stay solvable). Speed rises in constrictions and shallows, drops in pools and in the wake behind rocks (wake mask added, potential flow has none), tapers near the banks, scales with the reach slope (Manning-style, from the heightmap). Froude number `Fr = |u|/sqrt(g H)` comes out of it.
  2. **Wave perturbation** (linear shallow water about that flow: `eta'`, `u'`, advected by `u`, wave speed `sqrt(g H)`, damped): wakes, rings, bow waves, shore reflection. Sources below. The linear form has an exact rest state, so bed noise cannot create flow (the failure of the nonlinear solve).
- *Displacement* = Bernoulli surface (`(u0^2 - |u|^2)/2g`, art-scaled: bulge in front of rocks, trough beside them) + wave perturbation + Froude-driven flow-aligned chop (rapids rough, pools glassy). Normals follow (Fox's PS lights through our tilted tangent frame).
- *Shading* beyond Fox's PS is **additive** (an extra pass with our own PS: foam, shore line, contact rings), not a rewrite; a Fox-exact PS copy (verified in the emulator, like the sun pass) comes later only if flow-following normal maps need it.
- *Measured flow*: Fox's scroll rate per material (offset history, as in v1) replaces the "1 m/s along u" guess; it gives direction and speed, mapped to world by the mesh's dP/du, dP/dv.

**Interaction sources** (all feed the wave layer or the flow walls):

| What | Source | Status |
|---|---|---|
| Shore | heightmap shoreline (exact), shallow-water speed-up, shore foam + wet line | R1/R3 |
| Rocks, logs, piers | `depth - terrain` above the surface, persistent (static) | R1 |
| Grass / reeds / thin props | contact rings and foam at depth intersections in the PS (cheap); no flow walls (too thin, too noisy) | R3 |
| Player, NPCs, animals, vehicles | the same mask when moving: change of footprint = displacement source (leading edge pushes, trailing edge pulls) | R2 |
| Waterfall | steep river-mesh triangles (the flow-map pass already drops them) = inflow line at the plunge pool: foam, turbulence, spray | R4 |
| Gunfire, grenades, splashes | **HYPOTHESIS:** Fox's own screen-space ripple texture (t6, 512x288; verified: one ring at Snake's feet) and its `Liquid2Final` splash particles mark the events; tap them as impulse positions. Needs recon with a shot captured | R5 |
| Rain | drop impulses (exists in the ocean code, reuse) | R2 |

**Location look (Afghanistan vs Africa):** a *water profile* (absorption/turbidity/scatter colour, foam amount and whiteness, chop, flow multiplier, algae/sediment tint) applied on top of Fox's own per-river colours, so each river keeps its authored character. Selection: menu override, auto by region. **HYPOTHESIS (unverified):** region from the game's location variable; fallback = a fingerprint of the terrain atlas / map extent measured at runtime (both maps load their own atlas and constants). R6; the terrain constants read in R1 are a free first signal and will be logged for both maps.

### Milestones and gates (each with offline verification first, in-game test last)

| # | Work | Gate |
|---|---|---|
| R0 | Recon: terrain heightmap, river polygons, ripple texture, flow prototype | **done 2026-10-08** (FINDINGS, `tools/terrain_height.py`) |
| R1 | Terrain capture in the plugin + bed pass (HLSL port vs numpy), obstacles from `depth - terrain`, steady flow solver, measured scroll rate, debug views (bed, depth, obstacles, speed, Froude), DS displacement from the solution | HLSL bed == numpy within 1 cm; GPU solver test on the real data reproduces the prototype; in-game log self-check "terrain agrees with depth >= 80 %" on both maps; debug views look right |
| R2 | Wave perturbation + sources (moving bodies, rain), wakes visible | wake behind Snake, rings from rain, stable 10 min, no NaN |
| R3 | Foam / shore / contact pass (additive PS), wet line, caustics hookup | A/B vs Fox: rocks and shore read as interacting |
| R4 | Waterfall inflow + plunge pool, cascade foam, spray from the ocean code | Africa waterfall capture + in-game |
| R5 | Gunfire/splash taps (recon first) | a shot into the river makes rings |
| R6 | Water profiles + region detection + menu | Afghanistan vs Africa visibly different, switchable |
| R7 | Cost, edge cases (pause, cutscene, NVG, night, underwater camera), defaults | `bench_report.md` numbers, budget below |

### Budget (target, to be measured in the profiler, never claimed before)

Rivers only cost when a river is in view. Targets at 1440p: bed 0.02 ms, obstacles 0.05, flow solve (12 iterations/frame, warm start) 0.15, waves 0.15, DS tessellation as today, extra pass 0.2: about 0.6 ms, inside the 0.7 ms water budget (`40-testing.mdc`).

### Risks

- Terrain constants and textures are captured from Fox's bound resources at a terrain draw (copy at draw time, same pattern as the ocean's sea-level copy): if Fox rebinds differently in some mode the bed is empty; fallback = the old depth-observed bed (W9 code stays, off). Runtime self-check against the depth buffer logs the agreement.
- Tile table / atlas stream while moving: we read the live resources every frame (no stale copy), the grid snaps cleanly.
- The authored flow direction depends on the scroll measurement; if a material's offsets wrap or reset the direction drops out for a frame (history validity checks, as v1).
- Obstacle mask includes grass and Snake: grass is filtered by persistence + minimum footprint, Snake is a body (R2), not a wall.
- Concurrent work: another session edits `mgsvcs_core.cpp` / `DECISIONS.md` (lighting). River v3 lives in new files (`mgsvcs_river.h`, `river_*.hlsl`, `tests/river_*`) with minimal call sites in `mgsvcs_water.h`.

### Rejected

Full nonlinear SWE (above); a second top-down terrain render (not needed: the heightmap is a texture); Fox PS copy as step one (large, and the additive pass gets the visible interaction sooner).

### Amendment 2026-10-08 (after the frame-emulator check) — the surface is shown per pixel, not by vertex displacement

The R1 pieces (terrain bed, obstacles, projected flow, Froude / Bernoulli) are verified against an independent numpy reference on the real capture (`tests/run_river_test.bat`) and the domain shader's own lookups are exact (compute probe, 0 errors). But the frame emulator showed that **vertex displacement of Fox's river polygons cannot display any of it**: the flat reach is one 441 x 771 m polygon, tessellation tops out at 32-64 segments per edge, so near-camera vertices are 7-12 m apart on a 30 m channel (FINDINGS "River v3 recon"). Changes to the decision:

- *Display* = a **per-pixel pass with our own pixel shader over Fox's own mesh** (`river3_overlay_ps.hlsl`: same VS, premultiplied blend and depth state as Fox's draw, our PS reads the solution per pixel). Today it carries the debug views (depth, solved flow with moving chevrons, Froude, cell kinds, Bernoulli, Fox's measured flow); foam, the shore line, contact rings and flow-following ripples go in the same pass (R3), and a Fox-exact PS copy stays the route if Fox's own scrolling normal maps have to follow the solved flow.
- The v3 domain shader stays but is **opt-in** (`river3_displacement`, default 0). Real geometric displacement would need adaptive pre-subdivision of Fox's triangles (a compute pass splitting triangles near the camera, then Fox's VS + hull/domain on the small pieces): not built, only worth it if the shaded result lacks silhouette changes.
- v3 is **additive in this first build**: the v2 depth-band field keeps running; v3 changes only what the flow-map pass writes (Fox's measured scroll instead of the guessed axis) and adds the solver + views.
- Verification chain used (keep for later steps): numpy reference -> HLSL on the GPU with the real capture inputs -> domain/pixel shader probes -> frame emulator on Fox's captured draws -> in-game log counters (`river v3` lines: terrain check, cell counts, scroll rates).

### Amendment 2026-10-08 (2) — after the first in-game round: foam look by default, v3 independent of the v2 tessellation, one clear menu

Human, first round: "I don't see Menu (Insert) > Water > Rivers > River v3 view. Also it seems like the river is exactly the same as the Fox one. And there's a mix of rivers techs in there, not sure if outdated or not." Causes (FINDINGS "River v3 foam round"): NUL bytes in the combo strings, nothing drawn with the view Off, and v3 only ran inside the v2 "3D river surface" branch. Changes:

- **Foam** (R3, first half): `river_foam_cs.hlsl` keeps a persistent 256 x 256 foam amount on the solver's world grid. Per frame: semi-Lagrangian advection by the solved flow, decay (`river3_foam_decay` 3 s, 1.8x slower in dead water), sources = obstacle contact (strong), rapids (Froude above 0.75), shore (weight `river3_foam_shore` 0.25: human 2026-10-05, "foam should only appear where water hits a hard surface"). The overlay PS draws it as lace (flow-carried two-phase noise cut at a threshold that falls with the amount), lit like Fox's river (sun, cascade shadow, hemisphere ambient, fog, display gamma), plus streaks along fast water. Fox's own shading stays underneath untouched.
- **Independence:** `water_river3d_draw` now also runs with `river_3d = 0`: Fox's draw exactly as Fox issues it, flow map and solver as before, then the overlay. The v2 tessellated path runs only when its switch is on. `river_3d` default is now 0 (v2 is outdated: Fox's polygons are too coarse for its waves).
- **Menu:** River v3 on top with its own sliders; v1 (our river shading), v2 (3D river surface) and v1b (shallow-water simulation) moved under a collapsed "Old river experiments (outdated)". Debug views are now 0 = the look, 1-7 views (7 = foam amount), 8-12 developer tests.
- **Still open for R3:** the per-pixel shore line from the depth buffer, rings where Snake enters the water (R2), waterfall (R4). Flow-following of Fox's own ripples still needs a copy of Fox's PS (unchanged route).
- **ADR numbering:** another session also wrote an ADR-0037 (voxel GI) in the working tree. This ADR was committed first; the other one should be renumbered.

### Amendment 2026-10-08 (3) — the surface itself reacts: exact port of Fox's river pixel shader, flow-following ripples, deformation, wave field

Human, after the foam-only build: "that's the main part from our initial proposal, the deformation / interaction". Right: foam is garnish. The decision (FINDINGS "River v3 surface round"):

- **Our own pixel shader for Fox's main-view river surface** (`river3_surface_ps.hlsl`), but as a **verified exact port** of Fox's `ac5c`, not our old v1 shader (which was never Fox-faithful). With v3 off it matches Fox's frame within 1/255 (`tests/emu/run_river3_surface.bat`), so "Fox's water + our changes" is true by construction. Other river families stay Fox's. `river3_surface = 0` returns to Fox's shader plus the foam overlay.
- **Changes on top of the port:** (1) the two scrolling normal layers are carried by the SOLVED flow (two-phase flow map, velocity in uv units from the screen derivatives), blended with Fox's drift by `river3_flow_follow`; (2) a macro slope = gradient of (Bernoulli surface + wave field) x `river3_slope` tilts the normal before Fox's distortion / reflection / lighting code uses it (that is where the visible reaction comes from: bed refraction shifts, reflections bend); (3) foam lace composited over the water, lit like it.
- **Wave field** (`river_wave_cs.hlsl`, 256 x 256 on the solver grid, ping-pong RGBA16F): wave equation with c = sqrt(g depth), advected by the flow, reflecting at banks and obstacles, damped and relaxed; driven by bodies entering or leaving cells next to water (only cells observed in both frames count, so a rock the camera sees for the first time makes no wave). `tests/run_wave_test.bat` checks stability and settling.
- **Rejected for now:** real geometry displacement (needs our own mesh from a river attribute map); streaks (off by default); using Fox's ripple texture or splash particles as sources for gunfire / rain (recon first).
- **Next:** in-game test; then rain and gunfire taps, the per-pixel shore line, the waterfall, region profiles.

### Amendment 2026-10-08 (4) — after the Afghanistan test: impact-only foam, waterline contact waves on a fine grid, ghost-proof obstacles, a lighter river

Human: foam too high (only where water impacts something, and carried a bit further), the deformation leaves a trail instead of following the player, the deformation of the player is a square instead of following the legs, performance too heavy, the water shader can be improved. Causes in FINDINGS "River v3 round 3". Changes:

- **Obstacles:** a prop is forgotten after three frames in which the camera sees something that is not a prop there (the ground *or a rock bed*: no longer "within 12 cm of the heightmap"); it becomes an OBSTACLE only after it has reached the water surface in about 2 s of observation (an average, `w > 0.7`; a rock counts at first sight, a wading body never does while it moves) and only up to 0.9 m above the water (legs, not torso). A prop that does not reach the surface no longer counts as there at all (Afghanistan: the bed read as a prop).
- **Waves** run on a **0.25 m grid** (512 x 512) and are driven by the **change of waterline contact** (depth pixels 3-50 cm above the surface, independent of the heightmap): a soft footprint minus its 0.3 s average pushes the water up where a leg arrives and down where it leaves. They drift with only 0.3 x the current and die in about a second: the disturbance moves with the legs. Static rocks make no waves.
- **Foam** only from impacts (authored flow into an obstacle face, head-on weighted) and from the wave field's activity (bodies), carried by the flow with the trail capped at about 3 m (decay 1.2 s). No rapids, no bank, shore off by default.
- **Cost:** the v2 interaction field no longer runs while v3 is active; the scroll bookkeeping moved from every pixel of the flow pass to one compute thread per river draw, log counters to one pixel in 64; the surface pixel shader reads one prepared fine surface map (tilt, water fraction, foam: `river_surf_cs.hlsl`) and the flow with two hardware-filtered fetches instead of about 50 loads; red / black solver sweeps use two prepared constant buffers; 8 solver iterations by default. The plugin now measures its own GPU time (`river v3 gpu` in the log).
- **Defaults:** slope gain 6, wake 0.25, wave damping 1.2, foam lasts 1.2 s, shore foam 0, streaks 0.
- **Not decided:** what "the water shader can be improved" should mean (the exact port of Fox's shader is the safe base for changes; options: clarity / depth colour, reflections and sun glints, wave detail, region colours).

### Amendment 2026-10-09 (5) — the player hits the water like a rock, Fox's splashes everywhere, caustics stay near the water, reflections

Human (after round 3): reducing deformation and foam "looks way better", but: reflected caustics are too strong, badly formed and reach too high (rivers and sea); Fox shows splashes at only some rocks: remove those and splash procedurally at every obstacle; the player should impact the water like rocks do, at once; is the river different between locations; take lighting into account. Changes:

- **Contact acts at once:** the same frame's waterline contact makes a steady bow height (water piles up on the upstream side of a leg, dips downstream: `river_wave_cs.hlsl` u1, summed into the surface map) and an impact activity (the current running into the contact) that feeds the foam. A body standing still becomes a solver obstacle only after ~5 s.
- **Fox's splashes everywhere:** inside the v3 window the surface shader replaces the authored mask of Fox's second material (its whitewater) with river v3's impact foam (`river3_whitewater = 1`): Fox's own texture, colour, transparency and reflection, at every rock and at the legs; the lace is only the fallback. Waterfall sheets (`e6fc`) stay Fox's.
- **Reflected caustics** (`CaReflected` in `water_caustics.hlsli`): capped focusing distance, contrast and intensity fading with height, gone at 3.5 m (river) / 10 m (sea), 0.7 x.
- **Lighting:** screen-space reflections of the lit frame (banks, rocks, Snake, lamps) over Fox's cubemap, smoothed normal, faded at screen edges and beyond 80-120 m (`river3_reflections`, 0.8). Local lights on the water, GI on foam: with the lighting work (other session).
- **Locations:** Fox's per-river materials already differ (Africa brown / slow, Afghanistan green-grey / fast); river v3 itself is the same everywhere. The log now prints Fox's terrain constants of the map (`river v3 terrain map`) to tell the maps apart; region profiles (colour, clarity, foam) wait for the human's choice of what the water look should change.

### Amendment 2026-10-09 (6) — caustics and reflections that show, our spray at every rock, smooth contours, ripples on their own

Human (after round 4): with deformation 0.2, wake 0.2, foam 0.8 it is "much more natural"; caustics and reflections don't work; the splashes meant were Fox's spray droplets, placed at a few rocks only: remove them and throw spray procedurally at every obstacle; the waves contouring a rock could be smoother; how about ripples. Changes:

- **Defaults:** deformation 0.2, foam 0.8 (the human's settings).
- **Caustics** (`water_caustics.hlsli`): narrow-band waves (`CaWaveNet`) instead of broadband ripple noise for rivers, held just short of focus so they stay a net; under water sharp from ~0.3 m of water, above water from ~0.4 m up, softer with height, gone at 5 m (sea: 8 m, the FFT waves, net x 1.5); the reflected net x 3 over physics (at a high sun the physical lines vanish on a lit rock).
- **Reflections** (`river3_surface_ps.hlsl`): march to 80 m in 24 steps with bisection and a "gap closes" hit test; added reflection weight = Fresnel (F0 0.02) minus Fox's own (rate x Fox's Fresnel), x `river3_reflections`; on a miss Fox's sky picture x `river3_reflect_sky` (0.35); none on foam or steep sheets.
- **Spray** (`river_spray_cs.hlsl`, new): one thread per coarse cell; a water cell beside an obstacle throws drops (and mist for hard hits) in proportion to the free stream into that face above 0.6 m/s; bodies by the wave field's activity; into the ocean's spray particles (the two never run at the same place), moved by `water_spray_cs` (dies on falling back to the river level it carries in `info.w`), drawn with `water_spray_ps` `MGSVCS_SPRAY_RIVER` (Fox's river sun / sky / fog / shadow, no tonemap) after the last main-view river piece. Fox's liquid particles are hidden while ours runs (`river3_hide_fox_spray`, default 1): that also hides Fox's waterfall-foot mist (same shaders) until our waterfall step.
- **Contours** (`river_surf_cs.hlsl`, `river3_surface_ps.hlsl`): the Bernoulli field's gradient from a cubic B-spline over 4 x 4 coarse cells, Sobel gradients of the fine wave / bow fields, the surface map read through a B-spline in the pixel shader: no grid facets around rocks and legs.
- **Ripples:** the waves' tilt has its own strength (`river3_ripples`, 1), apart from the macro deformation (rocks, legs). The wave grid is 0.25 m: rings of 0.5 m and longer; centimetre ripples (around a leg standing still, rain, bullets) need a finer grid around the player: proposed next.

### Amendment 2026-10-09 (7) — fine ripples round the player

Human: "follow the next step for ripples". `river_ripple_cs.hlsl` (new), three passes a frame after the coarse flow: `mask_main` (this frame's 4 cm waterline contact from `obs_main` u4, 3 x 3 smoothed), `advect_main` (the ripples carried by the solved current at full speed: semi-Lagrangian with a Catmull-Rom read clamped to the four nearest values, since a bilinear read erases ripples a few cells long within frames), `wave_main` (wave equation, 9-point Laplacian so rings stay round; the source moves the water level by the contact's change against its 0.15 s background plus the current running into the contact; dry cells hold still water). 512 x 512 x 4 cm, toroidal, every texel stamped with its 20.48 m world tile. Drawn by `river3_surface_ps.hlsl` (t21) as normal detail, faded beyond 9 m and where a pixel covers more than ~4 cm. `river3_fine_ripples` (normal gain 1.5, 0 = off), `river3_fine_source` (1). Rain already ripples through Fox's own screen-space ripple texture; bullet hits need recon of Fox's hit effects first.

### Amendment 2026-10-09 (8) — rings that spread and show, our spray drawn with Fox's own look

Human (after round 6): "rings do not spread"; "the spray vfx effect does not match the Fox one". Changes:

- **Ripples, two layers** (`river_ripple_cs.hlsl`): a short slow layer (0.35 m/s) and a longer fast one (0.7 m/s, 60 % of the source): real ripples are dispersive and a wader outruns the slow ones; the source acts in the frame the legs' outline changes (12 mm of level per full change). State (hA, vA, hB, vB) + meta (last mask, stamp).
- **Ripples, visible** (`river3_surface_ps.hlsl`): tilt x `river3_fine_ripples` (6) with a soft cap at 0.4, a little extra refraction and the rings' light on the bed (curvature x sun): on Fox's transparent, weakly reflecting river a physical tilt of a few per cent did not show.
- **Spray with Fox's look:** at one of Fox's own `Liquid2Final` draws (still hidden) river v3 keeps Fox's atlas and cubemap and copies its PS / VS material and object constants; our drops are then drawn with Fox's own pixel shader (`8b4c`) through `water_spray_fox_vs.hlsl` (Fox's VS outputs from our particles: flipbook frame by age, a quaternion facing the camera at a random roll, Fox's grey and alpha, exposure-driven cubemap scales); our mist stays ours. Until Fox has drawn one of its own, our drops keep our look. `river3_spray_fox_look` (1).

### Amendment 2026-10-09 (9) — the fine ripples become Airy waves (after Jeschke & Wojtan 2023)

Human: asked whether the paper applies, then "go ahead". `river_ripple_cs.hlsl` now holds the surface height and its velocity potential, carried by the current and given the legs' sources as before, then FFT (`river_ripple_fft_cs.hlsl`, 512-point, rows / columns, forward / inverse), a rotation by omega dt per wave number with the full dispersion relation (gravity, surface tension, tanh of a 0.3 m depth), damping 0.2 /s + 1.5e-4 k^2, inverse FFT, dry cells still, a 1.3 m sponge at the window's edge (the FFT is periodic like the toroidal window). The two-speed layers of amendment 8 are gone. Not taken from the paper: its bulk shallow-water solver and the decomposition (our current is Fox's flow solved around obstacles; a live solver in a moving window of an open river is a separate project), and its depth sampling (ripples are deep-water waves at river depths).

### Amendment 2026-10-12 (11) — wet banks: ground, rocks and roots dark and glossy above the river

Human 2026-10-12: performance last, visual improvements now (water review item C). River banks and rocks in RDR2-class rivers are soaked for a band above the waterline. Decision: `river_wet_cs.hlsl` turns last frame's river v3 solution (surface = bed + depth, speed, foam, wave activity) into a wet-line map of 256 x 256 cells of 0.25 m round the camera, the addressing of the sea's wet line, so the lighting combine already samples it at t21 (`water_wet_srv` returns it while a river and no sea is in view). Per cell: the highest the water reaches within 1.25 m (7 cm along calm water, + up to 12 cm at fast water, + 45 cm x foam where the current hits a rock, + 30 cm x a wader's wave activity), falling off with the square of the distance from the water; splashes dry at `wet_dry_speed`; the river surface under it is kept so the bed under the water is left to Fox. In the combine (`water_caustics.hlsli` `RiverWetBanks`, called by `WaterlineWeathering` when no sea is in view): soaked up to the wet top (ragged edge, +-2 cm), damp at 45 % for 25 cm above it; soaked = albedo x 0.58 with a 25 % saturation lift, specular x 2.5. `[water] river3_wet` (1, menu "Wet banks and rocks"). The map is 4 channels now (the sea's R32F reads `.x`).

Verified offline: `tests/emu/run_river_wet.bat` (new export `river_africa_walking_combine`: sun pass 14308, combine 14393, river draws; the river solver dump of the same capture): the effect only darkens (99.8 % of changed pixels), 6.4 % of the frame changes with the water hidden (banks, the rock's base, the grass edge), 0.3 % with it drawn (this reach is flat and wide); wet top median 11 cm above the surface. The combine compiles about 2 s slower (same load: 65 vs 67 s; that combine already takes ~40 s alone, lighting-side). UNVERIFIED in game.

### Amendment 2026-10-12 (12) — eddies behind rocks

Water review visual item F. Behind an obstacle the solver gives dead water (its wake term), so the flow-following ripples and the foam simply stopped there; real water swirls. Decision (`river_common.hlsli`): a swirl velocity = the curl of a smooth two-octave noise stream function (divergence free: moves ripples and foam around without piling them up), drifting downstream at half the free stream and slowly evolving, scaled by the wake `(1 - |v| / |authored|)^2` (only where the authored flow exceeds ~0.3 m/s) and by the free-stream speed (up to 0.45 x). It is added to the solved velocity in the surface shader's flow-following ripples (authored flow read from the geometry map, now bound at t18) and in the foam advection, where foam also lingers up to 2.5 x longer in the wake. `[water] river3_eddies` (1, menu "Eddies behind rocks"; r10.w). Debug view `MGSVCS_R3_EDDY_DEBUG` (r = swirl speed, g = wake, b = flow-following weight).

Verified offline: port checks unchanged; on the Africa walking dump the swirl is non-zero on 49 % of the river pixels in view (behind the boulders, the slack water along the banks, behind Snake); the still frame changes on 11.6 % of the pixels (max 59/255), the swirl itself is motion, to be judged in game. The river surface shader compiles in 5 s (was 1 s). UNVERIFIED in game.

### Amendment 2026-10-12 (13) — the foot of a waterfall churns white

Water review visual item D (human 2026-10-12 picked waterfalls). Recon (`captures/emu/water_river_afegan`): the Afghanistan fall is part of a river surface mesh (Fox's `ac5c`, EID 35752, with Fox's whitewater layer `e6fc` on the same mesh, 35816): flat top at 295.6 m, lip 291.3-291.5 m, a vertical section (normal y -0.02) from 291.3 down to 284.6 m, under the pool surface at 287.0 m. The flow-map pass drops steep triangles, so the river map holds the upper river and the pool at their own heights, a cell or two apart; the vertical section projects to slivers of ~1.6 cells from above, too thin to rasterise reliably. Decision: the plunge is found in the river grid itself (`river_common.hlsli` `R3Plunge`): a water cell whose surface (bed + depth) lies more than 0.8 m below another water cell within 1 m is at the foot of a fall (strength 0..1 up to a 4 m drop). The foam pass adds 3 x that as a foam source (Fox's own whitewater material shows it, `river3_whitewater`; the wet banks and the eddies carry it on), the wave pass kicks the pool's vertical speed with evolving ~0.7 m noise blobs (churn, rings running out; also activity for the foam). `[water] river3_plunge` (1, menu "Waterfall foot"; r12.x, the river constants grow to 52 floats). The falling sheet keeps Fox's look (its exact port `river3_whitewater_ps.hlsl` stays unused) and Fox's own mist stays (river spray is off by default).

Verified offline (synthetic weir, no capture of a fall has a river dump): the Africa dump with its bed raised 3 m on one side of a line (`EMU_R3_STEP`, `WAVE_STEP`): foam at the foot 0.8 (0 without the weir), fading over ~6 m downstream, unchanged elsewhere; waves at the foot mean 6 mm, peak 11 cm, zero 8 m away, finite; the wader wave test, the solver test, the ripple test and the three port checks are unchanged. UNVERIFIED in game (Afghanistan falls, Africa waterfall).

### Amendment 2026-10-12 (14) — the river back to its 9 October state

Human 2026-10-12: the water no longer piles up and dips at rocks ("the RDR2 / Crimson Desert behaviour"); asked for the river as on 9 October. Done: the river shaders (`river3_surface_ps.hlsl`, `river_foam_cs.hlsl`, `river_wave_cs.hlsl`, `river_common.hlsli`, `river_constants.hlsli`) are the 9a885f6 versions again (the lighting session's uncommitted voxel-reflection lines in the surface shader are kept in the working tree); today's river features are off and out of the menu / INI / deploy list: the river shadow filter (amendment 10; the sea keeps it), wet banks (11), eddies (12), waterfall foot (13): their code stays in the commits 9266476, 0d85732, 5eb2102 and the wet pass file. Kept: the shader cache, lazy loading, the GPU timing, the deploy fix (river sliders survive deploys), the `river v3 obstacle test` log line. Port checks, solver, wave and ripple tests PASS. Note: the log shows rock detection at zero from the 11 Oct builds, before today's work; if the effect is still missing, that line will say why.

### Amendment 2026-10-12 (15) — standing waves at rocks

Human 2026-10-12, after the restore: river improvements 1 and 2 ("do 1 and 2"); the rule from the regression is kept: one change at a time, each with its own switch, A/B at the same rock. Water running past a rock leaves a pattern that stands still in the world: a V of crests opening downstream and a hump just behind the rock (a crest stands still because it moves upstream through the water as fast as the water carries it down). Decision: `river_stand_cs.hlsl` turns every rock cell (of a rock of at least 3 cells: lone cells are mostly heightmap offsets and cross-hatched the whole river) with water faster than 0.4 m/s beside it into an emitter (at most 1024). Free stream = the authored flow of its fastest water neighbour, Froude number from that cell's depth; wedge = Mach angle above Fr 1.05, else the Kelvin 19.47 degrees; crest spacing 2 pi H (shallow) or 2 pi v^2 sin^2(theta) / g, clamped to 1-4 m (4 fine cells per crest; shorter crests are the fine ripples' job); height 0.35 v^2 / 2g up to 8 cm, times rock size / 8 cells; a train of ~6 crests, 2-8 m (`river_stand.hlsli`). Each emitter lays its pattern on the 0.25 m fine grid; the emitters of one rock are AVERAGED where they overlap (weighted by their envelopes), not summed: coherent copies 0.5 m apart interfere into noise. `river_surf_cs.hlsl` differentiates the result with the waves' Sobel kernel and adds it x r10.w to the surface tilt; the surface shader only reads the tilt map when r10.w > 0 as well. Switch `[water] river3_standing_waves` (0-6, default 2; 0 = the passes do not run), menu Water > Rivers.

Verified offline (Africa walking dump, `EMU_R3_STAND`, emulator dump `emu_<cap>_stand.i32`): 323 rock cells emit; the top view shows the V trains opening downstream; heights -4.7 to +6.0 cm; gain 1 changes 33 k pixels (max 44 / 255), gain 4 makes crest bands read between the far rocks. This river runs at ~1 m/s, where the physics gives ~2 cm waves: faint by design; rapids (Afghanistan, ~4 m/s) reach the 8 cm cap. Off = pixel-identical to the 9 October frame; port checks PASS. Found on the way: `run_river3_surface.bat` drew its v3 frame with the whitewater port left set by the check before it (a black frame); fixed. Not verified in game.

### Amendment 2026-10-12 (16) — ripples stretched along fast water, no river-wide pulse

The flow-following ripples (amendment 2) are Fox's round ripple texture dragged by the current, with one two-phase cycle (2 s) for the whole river. Decision, in `river3_surface_ps.hlsl`, two switches. (a) `river3_flow_stretch` (r12.x, 0-3, default 1): the pattern is stretched along the current by up to 1 + 1.5 r12.x at 2.5 m/s (round below 0.1 m/s) and its slope along the flow divided by the same factor (a stretched bump is less steep). One axis for the whole river would warp the pattern where the river turns (the coordinates run to tens of uv units), so this is directional flow: 3 m world cells, each stretched about its own centre along its own current, the four nearest blended bilinearly; the texture is sampled with gradients stretched the same way (hardware derivatives jump at cell borders and drew thin seams of the wrong mip level). Cost: 16 normal-map fetches instead of 4. (b) `river3_flow_phase` (r12.y, 0-1, default 1): the cycle time is offset by smooth value noise over ~16 m, so each part of the river renews its pattern at its own time. Debug define `MGSVCS_R3_FLOW_DEBUG`: 1 = ripple relief, 2 = solved flow direction. Emulator: `EMU_R3_STRETCH`, `EMU_R3_PHASE` (default 0).

Verified offline: off = pixel-identical to the 9 October frame, port checks PASS; the relief view shows the streaks running along the solved flow (toward the vanishing point on the Africa frame), no seams after the explicit gradients; phase: no seams or warping in a still frame. A measure over one cycle (8 frames 0.25 s apart) shows no global contrast change either way (spread 0.6 vs 0.8 on 27.5): whether the pulse is gone is a matter of motion, to be judged in game. Not verified in game.

### Amendment 2026-10-12 (17) — the river's sun shadow filtered like the ground again

Human 2026-10-12: "fix the shadows on the water". Amendment 10 (the water takes the sun pass's own shadow filter and settings, so a shadow edge continues from the bank onto the water) was removed from the river with the 9 October restore (amendment 14); the plugin still bound the settings at b9 but the restored shader no longer read them. Now back in `river3_surface_ps.hlsl` (the same two hunks as a4330a4), behind its own switch `[water] river3_soft_shadow` (default 1; 0 = nothing at b9 = Fox's single tap), menu Water > Rivers. Verified offline: port checks PASS (b9 unbound = Fox's tap), shadow runs restored in `run_river3_surface.bat` (Afghanistan pool: 0.47 % of river pixels change with the soft filter, penumbra 12.8 % -> 13.0 %, mean unchanged), the v3 frame unchanged. Not verified in game.

### Amendment 2026-10-12 (18) — wakes: the V behind rocks and legs out of a wave simulation

Human 2026-10-12, after amendments 15 and 16 were turned off: likes the idea of the V at Snake and the rocks, but the painted pattern did not look good; the old water looked better because the flow seemed to adapt to the obstacles. Decision: `river_wake_cs.hlsl`, a second wave field on the fine grid (512^2 x 0.25 m, ping-pong R16G16_FLOAT), (a) carried by the FULL solved current (semi-Lagrangian with clamped Catmull-Rom: bilinear blurred the V by ~1.4 m over its length since each frame moves the field ~1/15 of a cell), so it bends round obstacles with the flow; (b) slow waves h_tt = c_w^2 lap(h), c_w = r12.w (0.35 m/s, the speed of the short waves that draw a real river V), reflecting at banks and obstacles, damped over ~5 s; (c) every water cell beside a rock is held at A x facing, A = v^2 / 2g up to 8 cm, facing = cos(current, direction to the rock): raised where the current hits the rock, lowered in its lee (a pressure dipole; a raise-only source built a plateau behind every rock), and every contact cell of a leg (the wave pass's waterline contact map) at max(A, 1 cm), so a walking body in still water leaves a V too. Where the current is faster than c_w the disturbance is swept into two ridges at the Mach angle asin(c_w / v) (~20 degrees at 1 m/s). `river_surf_cs.hlsl` adds its Sobel slope x r12.z. Switches `[water] river3_v_wakes` (gain, default 6, 0 = off and the pass does not run) and `river3_v_wake_speed` (0.1-1.5 m/s), menu Water > Rivers. (`river3_wake` was taken: the solver's dead water.)

Verified offline (Africa walking dump, 600 steps = 10 s, `EMU_R3_WAKE`, dump `emu_<cap>_wake.f16x2`): a thin V opens downstream from every rock, crest and trough, heights -2.6 to +3.3 cm at the rocks, a few mm 2 m out; frame: gain 4 changes 42 k pixels, gain 8 75 k (the near rock's V shows as two diagonal lines); off = pixel-identical, port and shadow checks PASS. Legs are not in the capture (no contact map offline). Not verified in game.

### Amendment 2026-10-16 (19) — the river MODELS: Fox's second river shader ported, river v3 on it too

Human 2026-10-16, captures `africa_water.rdc` / `africa_water_shooting.rdc`: "that water is not being affected by our water system". Confirmed (`analysis/frames/rdc_water_africa_water*.txt`, the session's log): the water there is Fox's river-MODEL shader `Prim_TppRiverModelShHnmRpl` (PS f108564bdf3ece9c; a7f926bb5a2ec8a6 is the same code, other debug line numbers; VS 1873e63ed65651bb / 9883214591bdf719), 35 pieces drawn into the half-resolution targets; river v3, the river map and the caustics only knew the tiled river (VS 92210d17, PS ac5c), so none of them ran there. The model shader is the tiled river's shading without the second material (no second texture or mask; t4 = ripples), material rows [1] transparency / depth blend / reflection / distortion, [2] shadow rate / ripple power / shifts, [3] normal uv scales, cubemap intensity, oil, [4] weather colour; a cubemap intensity branch (> 1.1: the picture as it is) and the oil fringes on the reflection; inputs without the second uv (TBN in TEXCOORD5..7); a second, soft-blend target against the second depth layer. Its vertex format and world-space positions equal the tiled river's (normals / tangents in object space, rotated by cVSObject rows 4..6). Decision: `river3_surface_ps.hlsl` gets `MGSVCS_RIVER_MODEL` (one file: every v3 change applies to both kinds); `water_river_flow_vs/ps.hlsl` and `river_scroll_rec_cs.hlsl` get model variants (rotated normals; scales from row 3 and the material slot hashed from rows that exist); the plugin captures the model VS / PS and routes their pieces through the same path as the tiled river (frame start, river map, our port at the main view; no tessellation, no debug overlay). Switch `[water] river3_model_rivers` (default 1), menu Water > Rivers.

Verified offline (export `captures/emu/africa_water`, EIDs 14580-14878; `run_river3_surface.bat`): the port reproduces Fox's frame within 1/255 on both outputs (the emulator gained `EMU_RT1`: a second target), the in-game build (v3 compiled in, nothing to add) too; the water changes 329 k of 518 k pixels of the target and a 1.3 x reflection fails the check (the check has teeth). Tiled-river port checks and the shadow check unchanged (exports re-made after the temp clean-up). Found on the way: our tiled-river port never wrote Fox's second target (SV_Target1); its check compares the first only. Not verified in game.

### Amendment 2026-10-16 (20) — plants in the water are soft

Human 2026-10-16, after testing amendment 19: "the plants shouldn't produce ripples, and should produce less foam since they are not a hard obstacle". Cause: the obstacle pass (`river_sim_cs.hlsl` obs_main) takes every depth pixel standing out of the terrain near the surface as a prop: grass, reeds and foliage marked the waterline (waves, bow, 4 cm ripples) and, after a few seconds, became OBSTACLE cells (impact foam, spray, the V wake, standing waves, the flow deflected). Decision: obs_main reads Fox's G-buffer material index at the pixel (the "specular" target the sun pass binds at t1, z = index / 255; index 43 = grass / foliage, `analysis/materials.md`); a plant pixel is skipped for the waterline contact, the ripple contact and the obstacle map, and marks a per-frame plant map instead (256^2, cleared each frame); `river_foam_cs.hlsl` adds a weak source where the current runs through plants (saturate(speed / 1.5) x r13.y, a rock face is 0.9 x its impact term). Switches `[water] river3_soft_plants` (1; 0 = plants count as rocks, as before) and `river3_plant_foam` (0.3), menu Water > Rivers. Log line `river v3 plants (5 s)`: plant pixels over the river and those standing in the water (0 / 0 near reeds would mean the G-buffer target no longer holds the index when the water draws). Constants grew to r13 (56 floats). Not testable offline (the emulator has no obstacle pass); river tests unchanged (8 PASS). Not verified in game.

### Amendment 2026-10-16 (21) — bullets, grenades and rain hitting the river

Human 2026-10-16: "Bullets and rain hitting the water". Recon (`africa_water_shooting.rdc`): a bullet's splash is Fox's `Primitive_Liquid2Final` particle (PS e519156fc19a1d55, another build of 8b4c..., 10 quads per volley, one 960 x 540 target, view in cPSScene rows 8..10, cPSSystem row 1 = target size); `LiqSprt2Final` (31f6..., another build of 433e...) is the steady spray at rocks and falls and is left alone. Bullets: right after each Liquid2Final draw over a river, the plugin draws the same particles again with `water_hit_ps.hlsl` (no colour, Fox's depth test): each splash pixel within 1.2 m of the river surface (river map) marks a 0.25 m and a 4 cm hit grid; `river_hits_cs.hlsl` folds them into the next frame's waterline contact maps, which the wave field and the fine ripples already turn into waves, rings and a little foam (a contact that arrives and leaves). Rain: while Fox's rain combine is drawn (level fades over ~3 s) each 4 cm cell of the fine-ripple field draws drops (25 per m^2 per second at strength 1) shaped as a crater with a crown of the same water (a dip alone made the mean level sink); ring at 4 mm. Switches `[water] river3_bullet_hits` (0) and `river3_rain_ripples` (0..4, 0) - new layers, off until tried; log line `river v3 hits (5 s)`. Verified offline: the ripple test's new rain case (finite, RMS 0.6 mm, rings on two thirds of the cells; 3 x 3 / 400 per m^2 looked like noise, 5 x 5 at 15-25 reads as rings); the marker's maths checked against the capture's splash constants (eye from rows 8..10 = m_eyepos). Not verified in game; the sea keeps its own rain ripples and Fox's splashes.

### Amendment 2026-10-16 (22) — region looks: each map's river water

Human 2026-10-16: "region looks". The river shows its bed as it is at any depth; real water absorbs (clear mountain water red first, silty / tannic water blue first) and its silt scatters light back. Decision, in `river3_surface_ps.hlsl` (both kinds): the scene copy seen through the water is attenuated over the view ray's path to the bed (scene depth - water depth, capped at 15 m, x strength) and gains back-scattered light (scatter colour x the light the surface gets x (1 - e^(-turbidity path))): Afghanistan clear and cold (absorption 0.35 / 0.09 / 0.06 per m, scatter (0.03, 0.08, 0.09), turbidity 0.12), Africa silty and warm (0.25 / 0.35 / 0.60, (0.20, 0.15, 0.08), 0.8). The map comes from Fox's terrain height scale (566.6 m Afghanistan, 266.3 m Africa; log `river v3 region`). Switch `[water] river3_region_look` (0, a new layer) and `river3_region_afghanistan` / `_africa` amounts (1). Constants grew to r15 (64 floats). Verified offline: emulator `EMU_R3_REGION` on the Africa frame (browner, the bed fading in silt / cooler, the bed clear), off = pixel-identical. Not verified in game.

### Amendment 2026-10-16 (23) — the water menu: approved core, new layers to try one at a time, an end-user Rivers row

Human 2026-10-16: "fix/improve the menu". Developer tools, Water > Rivers: the core the human approved (flow follow, deformation, ripples, fine ripples, reflections, Fox's whitewater) first; then "New layers: try them one at a time" with every change not yet confirmed in game (shadows like the ground, river models, soft plants, wakes, bullets / rain, region look, the caustics' four sync switches, moved from Water > Caustics) and a button "Turn all new layers off (the last look you approved)" (`water_new_layers_off`: the 9 October river, the caustics' old pattern with the boost; feedback "one layer at a time"); then Tuning and the Archived experiments (standing waves, the flow look), collapsed. Every control kept (120 labels before and after). End-user WATER page: a Rivers row (GAME / IMPROVED = river v3 off / on, saved to `[water] river3_enable`), the part of the river work the human approved; the rest stays in the developer tools until confirmed. Preview: `tests/emu/run_ui_emu.bat` (it currently needs stand-ins for other sessions' hair / depth-of-field names).

### Amendment 2026-10-24 (36) — developer tools > Water: obsolete rows hidden

Human 2026-10-24: "cleanup the dev menu first, there's a lot of older stuff that we no longer need there" (chose: hide behind a switch; the Water section only). The archived group and the rows that no longer apply - the water's RT R1 row (ray tracing archived 2026-10-23, ADR-0060), the Fox's-look extras (region look, reflection chain and its tuning: our look always does both), the parked river spray and vertex displacement - are drawn only while "Show archived water settings" is ticked (off at every launch). Code and INI keys unchanged; 145 water controls before and after (c01d898).

### Amendment 2026-10-25 (40) — the rivers' voxel reflections cut to where they show

In-game cost test (amendment 39), human's run 2026-10-25, two runs agreeing: river surface 5.8-6.0 ms per frame (46 draws); off in turn saves: voxel reflections 2.4-2.7 ms, screen march 1.0-1.7, blocked-ray test 0.7-1.4, soft sun shadow 0.5-0.8, fine ripples / rafts / mud ~0. The voxel march (VxWaterReflect) has no empty-space skipping: every ray took up to 40 small steps (a fraction of a voxel, widening with the cone) through open air. Decision for the rivers (our look; the sea and Fox's look keep 40 steps / 60-120 m): only where the smooth surface mirrors more than ~4 % (faded in to 5 %, `WReflIn.voxScale`), at most 24 steps (`voxSteps`, VxWaterReflect's new maxSteps) out to 40 m, cone 0.10 (was 0.05: longer strides; it is the blurry answer behind the screen's). Not measurable offline (no voxel world in the emulator); the cost test in game gives the new split. Not verified in game.

### Amendment 2026-10-24 (39) — the river surface's cost: measured, two cheap cuts, an in-game cost test

Human 2026-10-24: "the river surface costs ~8 ms, can we optimize it?" (log: "river v3 gpu ... surface draws" 6-11 ms per frame, ~39 draws, our look). Measured first: the frame emulator times our swapped river draws on the GPU (`EMU_GPU_TIME=<repeats>`, with a ~1.5 s warm-up: the laptop GPU idles at 210 MHz and short bursts gave 0.8-5 ms for the same shader) and counts their pixels; `MGSVCS_R3_COST` (bits, emulator only, 0 = nothing changes) compiles one part out at a time. africa_water, our look, soft shadow, mud, rafts, ripples, Africa water: 0.80 ms at 960 x 540 (0.63 of the frame, no overdraw: ~5.7 ms at 2560 x 1440). Each part's share: the reflection chain 46 % (screen-space march 25 %, blocked-ray test 19 %), soft sun shadow 12 %, foam lace + rafts 7 %, in-water shadow taps 4 %, fine ripples 2 %, sky map 1 %; all of them out 0.09 ms. Decisions (no visible change on the capture: 0 px changed, then 2 px of rounding): (1) where the smooth surface mirrors under ~2.5 % (looking down at the water) our look skips the screen march and the blocked-ray test, the march's answer fading in up to 4 % (`WReflIn.ssrScale`); (2) the blocked-ray test runs only where the screen did not fully answer; (3) its walk steps the shadow position linearly (the sun's shadow projection is orthographic, row 3 = (0, 0, 0, 1), VERIFIED in the capture) instead of two full transforms per step: 0.798 -> 0.768 ms on this view (seen at a low angle, where (1) does not apply). The emulator cannot see the voxel reflections (t40 / t41 bound in game: `[voxel_gi] rt_refl`, `water_refl`), the game's real coverage or its shadows, so a developer-tools button (Water: "Measure the river's cost") times the surface draws in game for 2.5 s per phase with one part off each (voxel reflections, blocked-ray test, screen march via r21.z, soft shadow, fine ripples, rafts + mud) and logs the table (`river cost test`). The next cut is chosen from that table. Not verified in game.

### Amendment 2026-10-24 (38) — no bullet marks while it rains (rain was clouding every river with mud)

Human 2026-10-24 (screenshot in rain: the whole river under a light brown cloud, a clear patch round Snake): "could it have to do with rain hitting the river and mud showing up, or is it more complex?". Log: "river v3 hits" jumped from ~100 splash draws per 5 s (shots) to ~4500 (~900 a second) as soon as it rained (VERIFIED). Cause: Fox draws its raindrop splashes with the same Liquid2Final shader as a shot's, so the hit marker (amendment 21) marked every drop as a bullet: contact in the wave field over the whole river, its waves stirred the mud (amendment 34: source = wave activity) everywhere, plus craters. Decision: `river3_hits_after_splash` does nothing while the rain level is above 0.02 (the per-pixel rain rings of amendment 37 dot the water then anyway); the menu help says so. Not verified in game.

### Amendment 2026-10-24 (37) — in-water shadow volume, one ring per shot, per-pixel rain rings, murkier Africa water, mud approved

Human 2026-10-24 (screenshot of a calm Africa lake with our look): "fix double shadow issue"; "when I took a single shot at water, it shows several ripples, instead of just one where the shot hit"; "does water refraction happen?" (yes: our look refracts the bed by the surface tilt x up to 2 m of depth; Fox's look its own screen distortion); "on africa lakes, the still water is mostly transparent, does it make sense?"; "the ripples from rain should be way smaller and can be seen from further away"; "Mud stirred up when wading (make it 0.10)".
- Double shadow (VERIFIED in the frame emulator, africa_water, old shader: a sharp copy of Snake's shadow at the surface over the bed's soft one, strongest in murky water): our look lit the water's in-scattered light with the sun shadow at the SURFACE, so the silt drew a surface shadow on top of the bed's own (seen through the water, shifted along the sun). Now four taps of Fox's map from the surface to the refracted bed point, with Fox's distance correction and the terrain's shadow (ADR-0056 V1): one shadow volume, soft where it reaches down.
- One ring per shot: a splash covered several 1 m buckets and drifted into new ones, each ringing. A bucket rings only if it leads its splash (most pixels within 2 buckets, none of them splashing the frame before), at the centre of the splash's pixels (river_ripple_cs ImpactDip). Ripple test case "splash over 3 buckets": PASS (round 0.91 / 0.85 about the centre), the old code FAILS (0.23 / 0.32).
- Rain rings per pixel (river3_surface_ps R3RainRings, r21; R3_CB_FLOATS 88): 25 cm cells in two layers, at most one drop per cell per 0.5 s period (rate x area x period), a ring running out at 0.26 m/s to ~12 cm in 0.45 s, three crests 1.5 cm apart; where the crests are under the pixels they merge into one ring ~2.5 px wide, fading only once the whole ring is under ~1.5 px. The drops no longer fall into the ripple simulation (their 5 x 5-cell craters were ~40 cm rings, none past ~18 m; `[water] river3_rain_sim = 1` brings that back). Emulator: visible as fine sparkle at 15-60 m in the 960 x 540 capture; the look in game is untested.
- Africa water: 1.4 -> ~3.5 per metre (absorption 0.60 / 0.90 / 1.60, turbidity 2.5; savanna ponds are silty / tannic, seeing 0.3-0.6 m deep); the Africa amount slider scales it.
- Mud approved at 0.10: default and INI, in the approved core (no longer in the new-layers off button).
Compile: river look variant 6.2 -> 7.7 s (the rain and volume loops are not unrolled; unrolled they took 12 s). Not verified in game.

### Amendment 2026-10-19 (35) — ray-traced reflections from the water (RT stage R1 for the sea and the rivers; NOW TESTING)

Human 2026-10-19, relayed by the lighting session: "Apply r1 to the water". The user saw only screen-space reflections on the Mother Base sea with R1 on.

Why the water got nothing: R1's rays (lighting session, ADR-0044 / ADR-0042) start from the depth buffer right after Fox's ambient upsample (`rt_prep_cs.hlsl`), and only G-buffer pixels are marked reflective (`rt_rad_cs.hlsl`). The sea and the rivers are drawn later, so no water pixel was ever a ray origin, and link 2 of `water_reflect.hlsli` ("hardware rays: reserved") stayed empty.

**Decision** (`[water] rt_reflections`, 0 = off; developer tools > Water > "NOW TESTING: ray-traced reflections from the water"; works only while the RT test runs):
1. **Water origins.**
   - The river (chain and look variants) and the sea leave their surface for the NEXT ray pass, from the main view only.
   - The writer is `water_reflect.hlsli WRtWaterWrite`, into UAV u6. Only the half-res cell's sample pixel (2q + 1, as `rt_prep_cs` samples) writes: absolute world position, the octahedral normal that mirrors the view into the reflected ray (12 + 12 bits), roughness 0.12 (7 bits), a water bit.
   - Storage: a private R32G32B32A32_UINT texture per ray slot (`mgsvcs_rt_water.h`). The frame whose prep filled the slot writes it; it is cleared when the slot is reused (`rt_water_prep` from `rt_prep`) and copied into one shared texture at the hand-over (`rt_water_kick` from `rt_kick`, the radiance's frame rule).
   - D3D12 copies it into a buffer (`rt_water_copy12`); the ray pass reads it at t7.
2. **Rays** (`rt_water_refl.hlsli`, included by `rt_vis_cs.hlsl` before main).
   - Where a cell has water, its R1 reflection ray starts from the water point instead of the bed: `ReflRayDir` about the water's normal, the plane y-up as geometric normal. Also over sky pixels (the far sea), before the sky early-out.
   - The answer goes into R1's lamp zw with a negative a: -2 hit (rgb = the light of the surface, on screen or in the light memory), -3 open sky, -1 unknown surface. R1's resolve takes only a > 0.5, so it ignores water rays; the denoiser copies zw through.
   - The bed under the water gives up its own R1 ray.
3. **Reading** (`WRtWaterRead`, link 2 of the chain, after screen space, for both looks and the sea).
   - The water point is projected with the traced frame's camera (the extra row of `g_rtShowPosSrv`, E = `g_rtShowE`). The 3 x 3 half-res cells round it that carry a WATER ray are weighted by distance, so a rock or a leg in front then cannot lend its own reflection.
   - Hits give their light (HDR; the river's soft shoulder, as the voxel link). Open sky gives the caller's sky in full, unblocked. Unanswered rays fall through to voxel world and sky as before.
   - Ray hits count as geometry for the sun-glint test (links.y); their open sky raises the sky visibility.
   - The answer is 2-3 frames old.
4. **Bindings:** t29 lamp output, t30 positions, b10 cRtWater (E, valid, grid size, write flag, roughness). b10 is always bound in the chain variants, zeros when off.
5. **Hooks in the lighting session's files**, announced to it before writing and marked "water session hook":
   - `rt_vis_cs.hlsl`: the include; `RtWaterRefl` before the sky early-out (its zw in that branch); `refl = wRefl` before the lamp write.
   - `mgsvcs_rt.h`: the include; `rt_water_init` in `rt_init`; root parameter 11 = SRV t7; `rt_water_kick`; `rt_water_copy12`; `SetComputeRootShaderResourceView(11)`; `rt_water_prep`.
   - These sit on the lighting session's uncommitted R1 code (the `refl` variable), so they are committed after R1 lands.
6. **Gating** (the lighting session's review, 2026-10-19: without it the water rays would mostly answer "unknown" whenever the G-buffer R1 is off):
   - `rt_radiance` also runs for the water rays (the on-screen hit light, g_rad).
   - Root constant [14] is a bit mask: bit 0 the G-buffer's R1 rays (`g_rtRefl`), bit 1 the water rays. The light-memory write keeps "nonzero"; the G-buffer ray block takes bit 0, `RtWaterRefl` bit 1, so stale water origins are never traced with the switch off.
   - The ray pass runs only while `g_rtLive` (Global illumination: RAY TRACED, or the RT test); the switch's note says so, with the limits: reflected surfaces show their diffuse light only, never-seen surfaces give no answer, the answer is about 2 frames old.

**Verified offline:**
- `tests/rt/run_rt_water_read.bat` (synthetic traced frame built the way `rt_prep_cs` writes one):
  - Water points read their own cell's colour (mean error 0.0001, max 0.0002, 1400 points).
  - The G-buffer's own R1 cells are never read as water (0 of 36).
  - The sky share mixes next to sky columns (140 of 140).
  - The write side round-trips: positions exact, normals within 0.05 degrees, roughness and the water bit right.
- dxc cs_6_5 compiles `rt_vis_cs.hlsl`. fxc /WX compiles all river variants (look up to 6.5 s) and the sea (near 5.5 s, far 2.9 s: +1.3 / +0.8 s from the chain's new link). The plugin builds /W3 /WX.
- `tests/emu/run_river_look.bat`: unchanged with no ray results bound (rings 13.6 %, brightness 113.1, reflection spread 27.7), 0 pixels outside the water.

Not tested offline: the ray pass itself with water origins (no DXR harness of `rt_vis_cs`). Cost: one ray per half-res cell under water while the switch is on (HYPOTHESIS: ~10-20 % of R1's ray time where water fills the view). In game: UNVERIFIED.

**Follow-up 2026-10-20: the water follows R1.** Human, after the deploy: "the reflections still are screenspaced". Cause (the session's log, the deployed INI): the water's own switch was never on. `[water] rt_reflections` was 0, while `[lighting] ray_reflections` (R1) was 1 and the ray pass ran at Mother Base (87k triangles); no `RT water rays (10 s)` line was logged.
- Decision: the water takes part whenever R1 is on. `water_rt_on()` = `rt_reflections && g_rtRefl`, and it gates the origins, the reading, bit 1 of root constant [14] and the log line.
- `rt_reflections` default 1, now an opt-out (untick it to keep the water on screen space only). The menu line shows the state.
- Since the water now needs R1, the extra `rt_radiance` condition (point 6) was redundant and was taken back out of the lighting session's file.
- Water > New layers off still turns it off.
- Plugin /W3 /WX builds. No shader change. Deployed 2026-10-20, and the deployed INI was set by hand to rt_reflections 1, river3_wet 1.0 and river3_v_wakes 0.5. In game: UNVERIFIED.

### Amendment 2026-10-19 (34) — mud stirred up from the bed (a new layer)

Human 2026-10-19: "Also add the mud effect you suggested on calmer water" (item 4 of the list toward RDR2 / Crimson Desert rivers: "walking, a horse or D-Walker crossing shallow water stirs up a brown cloud that drifts downstream and settles").

**Decision** (`river_mud_cs.hlsl`, `river_mud.hlsli`, `river3_surface_ps.hlsl` both looks; `[water] river3_mud` 0 = off, a new layer; `river3_mud_settle` 30 s; developer tools > Water > Rivers > New layers; constants r19-r20, 84 floats):
1. **Where mud comes from:** the wave field's activity (`river_wave_cs.hlsl`: contact arriving and leaving = legs, hooves and wheels moving; the current pushing on what stands in it). It counts only in shallow water (full below 0.7 m, none past 1.6 m, where nothing touches the bed). It comes in puffs (random per cell and frame), scaled by the map's bed: Africa 1 (mud), Afghanistan 0.5 (gravel), unknown 0.75.
2. **How it moves:** a concentration on the wave field's own grid (512 x 512 cells of 0.25 m, toroidal, the same window).
   - Carried by the current with its eddies, using MacCormack advection (a forward step corrected by stepping back, clamped to the cells it came from). It keeps the cloud's shape instead of blurring it the way plain semi-Lagrangian steps do.
   - Mixed: D = 0.004 + 0.02 x speed m^2/s.
   - Settles back to the bed over `mud_settle` in 0.4 m of water (0.5-2.5 x that with depth). Nothing over banks or rocks.
   - Result: in calm water the cloud hangs round the walker and slowly spreads; a current draws it out into a plume that breaks into puffs.
3. **Drawn in the water, under the reflection:**
   - Our look adds the mud to its light under the surface: it absorbs and scatters along the view path (6 per unit of concentration per metre), in-scattering in the map's silt colour, weighted against the water's own scattering. Silt colours: Africa (0.30, 0.24, 0.16), Afghanistan (0.28, 0.27, 0.23), unknown (0.29, 0.25, 0.19). It hides the bed, takes the sun shadow (turbid water shows shadows), and leaves the reflection and the sun highlight above it.
   - Fox's look: the transmitted part (1 - Fresnel) fades into the lit silt colour by the same path rule, under the foam.
   - Billows: the 0.25 m field x swirled, contrasty integer-hashed noise of 10-40 cm (0.2-2.6 x), drifting slowly.
4. **Tuned on images:**
   - First version: orange, too saturated; smooth smudges; too faint in 20-30 cm of water looking down, at strength 2.5.
   - Fixes: greyer silt, swirled contrasty billows, strength 6.
   - On the Africa frame the silt still read milky, so the colours went darker.

**Verified offline:**
- `tests/run_mud_test.bat`: the synthetic channel with swirl, 40 s, one walker pacing in the calm water behind the groyne and one wading back and forth across the current at x = 40 m.
  - The calm cloud peaks at 3.7, with 5.8 m^2 above 0.15.
  - The crossing's plume is carried 25 m downstream (it reaches x = 65 m).
  - 4.4 % of the water is above 0.15; nothing on banks or rocks; the field stays finite.
  - Mud passes 0.02 ms per frame. Images: `captures/results/mud_*_40s.png`.
- `tests/emu/run_river_look.bat` with `EMU_R3_MUD=1` (30 clouds laid on the Africa river-model frame): the mud changes only the water, in both looks. PASS. `captures/results/emu_africa_water_mud_before_after.png`.
- fxc /WX: mud passes 0.2 s; the surface shader's variants 2.7 s / 4.1 s (unchanged by the mud). The plugin builds /WX.

In game: UNVERIFIED. HYPOTHESIS: the wave field marks horses and vehicles as it marks Snake (it reads depth contact, whoever makes it).

### Amendment 2026-10-19 (33) — travelling foam: bubble rafts carried by the current (a new layer)

Human 2026-10-19, after the list of improvements toward RDR2 / Crimson Desert rivers: "do 1 first. but don't make just a white blob for foam, need something realistic".

What was there: foam is born only where water hits something, as the human asked on 8 October (a rock or log face, a leg in a current, plants; `river_foam_cs.hlsl`). It lives on the 0.5 m grid and is capped at about 3 m of trail. A grid can only draw smooth white smudges, and semi-Lagrangian advection blurs whatever travels on it.

**Decision** (`river_foamraft_cs.hlsl`, `river_foamraft.hlsli`, `river3_surface_ps.hlsl` both looks; `[water] river3_foam_rafts` 0 = off, a new layer; `river3_foam_life` 25 s; `river3_foam_size` 1; developer tools > Water > Rivers > New layers):
1. **Same birthplaces.** `river_foam_cs` also writes its source per cell (u1). The churn at the rock stays as it was.
2. **Foam rafts, carried one by one** (GPU, a ring of 131072, the oldest overwritten first):
   - Born in proportion to the source: 10 rafts / s per unit x the amount. Fewer are born where last frame's foam already covers the water, so foam does not pile up for ever.
   - 3.5-21 cm across, most of them small.
   - Carried by the solved current, including the swirl (midpoint rule, so eddies keep their rafts), and spread by a random walk: D = 0.0012 + 0.004 x speed m^2/s. A plume widens behind a rock.
   - Banks and rocks stop them (they slide along or stay), so foam gathers there.
   - They spin with the water (half the curl) and are drawn out along the stretching direction, up to 1.8 x with the area kept.
   - Their foam fades over `foam_life` (exponential; dead below 3 %).
   - Carried one by one, the rafts keep sharp lines: they line up behind rocks, gather on the eddy line and along banks, and spin in eddies.
3. **Drawn as bubbles, per pixel, in each raft's own frame**, so the pattern travels and turns with the raft. Every 10 cm bin of a 51 m window round the camera lists up to 16 rafts. Each raft draws:
   - a ragged, lobed outline (three noise octaves) that frays into islands, with dense and thin parts inside;
   - a web of 3-5 cm holes: the foam fills each cell up to W from its walls, and W grows with the foam left, so fresh foam has small holes and old foam is a thin web;
   - larger 8-12 cm holes as it thins;
   - a mat of 6 mm bubbles;
   - a few big clear bubbles (1.5-3 cm) with a bright rim and a pinpoint of sun.
   Each scale fades to its mean when it is under ~2 pixels.
   Lighting is like the lace: Fox's sun x shadow, wrapped, plus sky light. Albedo goes from white to slightly beige with age. The sun pinpoints show only where the real sun shadow is lit.
   Beyond ~20 m: a 0.25 m coverage map of the same rafts, drawn through the flow-carried lace (`OvFlowLace`).
4. **Look tuned on images** (synthetic channel, from above). The first version gave identical stretched ovals, like rice grains, with a regular honeycomb of bubbles. Then came the lace web, the two scales of holes, rounder lobed outlines and less stretch. Full bins (8 slots) cut straight edges into dense foam, so bins went to 16 slots and crowding was added. The view also had a framing bug: the image height was read from the texture, not the shot.

**Verified offline:**
- `tests/run_foam_test.bat`: the synthetic channel with two boulders, swirl on, 45 s.
  - Foam reaches 51.6 m downstream of the first boulder (the old trail stopped at ~3 m) and covers 1.4 % of the water.
  - Close views: outline / area 0.13-0.27 (a solid disc would be ~0.03), holes present, no bin slot dropped.
  - About 2000 rafts alive; the raft passes take 0.12 ms per frame (RTX 4060 laptop).
  - Images: `captures/results/foam_*_45s.png`.
- `tests/emu/run_river_look.bat` with `EMU_R3_RAFTS=6000` (rafts scattered on the Africa river-model frame): the rafts change 4.5 % of the water in our look and 4.6 % in Fox's, 0 pixels outside the water. PASS. `captures/results/emu_africa_water_foam_side.png`.
- fxc /WX: the surface shader's variants 2.8-3.9 s (1.5-2 s more than before, once per new build: the cache keeps them); raft passes 0.2 s. The plugin builds /WX.

Not measured: the surface shader's cost in game where many rafts overlap. HYPOTHESIS: small, since most water pixels have an empty bin. In game: UNVERIFIED.

### Amendment 2026-10-19 (32) — the flow-following ripples take a new pattern every cycle (no more back and forth)

Human 2026-10-19, in Afghanistan with our look on: "I still see some kind of flicker, like the water is going back and forth at some places, mostly noticeable in reflections".

What was wrong: the ripples that follow the solved current (amendments 2-4, part of the approved river) are a two-phase flow map. Each of two copies of Fox's normal maps is dragged along the current for one 2 s period and cross-faded with the other, half a period apart. Each copy restarted from the same spot every period, so the water was exactly periodic: the emulator frame 2 s later is the same frame, pixel for pixel. Still water swaps between the same two patterns every second; fast water slides downstream and snaps back. Through Fox's light (~5 % reflection, flattened glint normal) this hardly showed; our look reflects 30-60 % at river angles with the full normal, so the reflections showed the loop. HYPOTHESIS that this is what the human saw, until the in-game check: the mechanism is proven, the match is by description.

**Decision** (`river3_surface_ps.hlsl`, both looks; `[water] river3_flow_jump`, default 1; constants grew to r18, 76 floats):
- Each copy jumps to another offset of the normal maps when its own phase wraps, the moment its weight is 0. The jump is 5/16 and 3/32 of the map per cycle, so a pattern returns only after 32 cycles (64 s). The water clock's wrap (4096 s = 2048 cycles) lands on the same step. The stretched flow look (archived) takes the same jumps.
- On by default: it fixes the reported flicker in the approved river rather than adding a layer. Developer tools > Water > Rivers > "The river you approved" has the switch ("New ripple pattern every cycle") to compare against the old loop. "Turn all new layers off" leaves it on.
- The caustics keep their own cycle: their net is procedural with continuously changing terms, so it never repeated the same picture.

**Verified offline** (`tests/emu/run_river_cycle.bat`, our look on the Africa river-model capture with the river test's solved flow):
- Jump off: frames 2 s apart are identical (mean 0.000 / 255). This is the loop.
- Jump on: frames 2 s apart differ by a mean 7.67 / 255.
- A 0.04 s step across either copy's restart changes the water less than the same step mid-cycle (mean 1.16 vs 1.38, 99.9th percentile 51 vs 48 / 255): no pop.
- `tests/emu/run_river_look.bat` PASS. fxc /WX: our look's variants 1.7-2.1 s. The plugin builds /WX.

In game: UNVERIFIED.

### Amendment 2026-10-18 (31) — under water in photo mode (a new layer)

Human 2026-10-18: "on this game we can't go underwater, but the camera on photo mode can. can we add a simple underwater stuff, just for those edge cases?"

**Decision** (`water_underwater_ps.hlsl`, `mgsvcs_underwater.h`; `[water] underwater_photo`, 0 = off, a new layer; developer tools > Water > "Under water view (photo mode)"):
1. **Where:** at Fox's colour grade draw (display space, after every water draw), only while photo mode is on and water was drawn in the last second. The grade's input image is copied and drawn back over itself with one fullscreen triangle; the grade then runs as usual (film filters too).
2. **Under or not, decided on the GPU:** the eye is under water when it is at least 2 cm below the river map's surface height in the eye's 0.5 m cell (a cell some river mesh covered) or below the sea level (Fox's ocean cVSObject, when the sea drew in the last second). Above the water the pass copies the image unchanged.
3. **The look under water:**
   - What the pixel shows fades into the water's colour over its distance (Fox's depth; the sky counts as 400 m): Beer-Lambert absorption plus silt scatter. Each map's numbers from amendment 22 (Afghanistan clear, Africa silty); the sea 0.45 / 0.07 / 0.03 per m with turbidity 0.08. Seen from inside, the coefficients are doubled, because the water around the eye is murkier than the bed looks from above (by eye, not measured).
   - The water's own colour dims with the eye's depth (the light came down through the water above).
   - Looking up, the surface from below: inside Snell's window (48.6 degrees round the vertical, n = 1.333) the world above shows through, with a shimmer; outside it the water's colour stands in for total internal reflection (the real mirrored water is not traced).
   - A faint wobble of the image (0.15 % of the screen).
4. **Inputs:** Fox's scene constants (VS b2, copied into our buffer) and depth (PS t13), taken at the first main-view river draw of each frame (amendment 30's frame clock) or the first main-view ocean draw.

Limits:
- Fox's river surface is not drawn from below, so what the pixel shows above the surface is the world beyond it. HYPOTHESIS: Fox culls its back faces.
- No light shafts, no caustics on the camera, no particles.
- A camera beside a river but over a bank cell counts as dry.

Checks: fxc /WX vs 0.03 s, ps 0.05 s; plugin builds /W3 /WX. No capture with the camera under water exists, so it is UNVERIFIED offline and in game.

### Amendment 2026-10-18 (30) — after the first test of our look and ripples v2: round bullet rings, the sun behind mountains, weaker caustics, the menu, the Afghanistan flicker

Human 2026-10-18 after testing: "bullets make square ripples instead of round, thin ones"; "sometimes there's a mountain between the sun and the water, but it still reflects the sun"; "caustics underwater are too strong"; "the menu is a mess, too much outdated water stuff"; "some stuff at the top of the water is flickering on rivers in Afghanistan".

**Decision:**
1. **Bullets: one round crater per impact.**
   - Before, `water_hit_ps` marked the ripple cells under every splash pixel, frame after frame. The ripples read those marks as a crater, so the crater took the square shape of the splash sprite's pixels.
   - Now `water_hit_ps` sums the splash pixels per 1 m world bucket (u7: a 64 x 64 toroidal table of fixed-point offsets x 4095, pixel count and a stamp that rejects aliases).
   - `river_ripple_cs` stamps ONE round Mexican-hat crater (1.5 cm deep, sigma = max(3.5 cm, 1.25 cells)) at the bucket's centroid. This happens only on the first frame a bucket appears (it was not in the previous frame's copy) and only when at least 8 pixels splashed.
   - The plugin copies the table to "previous" after both grids, then clears it.
   - The dispersion turns the crater into a train of thin rings. On the far grid a sigma of 1 cell drew a cross (roundness 0.21); 1.25 cells is round.
2. **The sun behind mountains (our look only; Fox's look stays an exact port).** The sun highlight is the reflection of the sun, so its reflected ray points at the sun. It is now multiplied by three terms:
   - 1 - the SSR and voxel links' hit coverage: a mountain or bank the reflected ray hits hides the sun, even beyond the shadow map's range;
   - the chain's sky visibility along the reflected ray (`skyVis`: the ray tested against the sun's shadow map, where reflection occlusion is on);
   - the raw sun shadow term, in place of Fox's correction-blended shadow.
3. **Caustics under water:** `caustics_under` default 1.0 -> 0.5, in the INI and the plugin. Deploy keeps menu values (`MENU_SAVED_KEYS`), so the deployed INI is set by hand once.
4. **Menu:** developer tools > Water rebuilt:
   - Rivers: our look first, then "The river you approved", New layers, Tuning;
   - Sea (Mother Base): preset, waves, look, foam / legs / spray, weather;
   - Caustics, including the sync switches;
   - Under water (amendment 31);
   - Debug views;
   - Archived (collapsed): standing waves, flow stretch / phase, the old 3 x caustics boost, rivers v1 / v1b / v2.
   All 121 controls are kept (checked by script).
5. **The Afghanistan flicker.** HYPOTHESIS. The log showed Afghanistan's river with 0 river cells, 0 flow-map draws, about 6 river v3 frames per 5 s, and rain. The river's "new frame" was a 4 ms gap between main river draws, and rain and Afghanistan's other shader builds (amendment 25) draw several river passes. So the per-frame steps (ripple time, the look's state) ran irregularly, or a side pass was taken as the main view.
   - The frame clock is now the lighting combine's counter (`g_waterCombineSerial`, counted at each combine). The 4 ms gap is used only when no combine was seen for 0.5 s.
   - The main-view rule also accepts a river draw into a depth of the main depth's size with a full-width viewport.
   - A log line "river passes (5 s)" counts the main draws by reason, the other draws, combine frames and river frames. The next Afghanistan visit confirms or rejects the cause.

Checks: ripple test PASS on both grids, with the new test "impact" (roundness, weakest / strongest direction: near 0.84, far 0.75). `tests/emu/run_river_look.bat` PASS (rings 13.4 % of the water in our look against 5.6 % through Fox's). All shaders compile with fxc /WX (river look 1.5-1.8 s; the combine's GI variant 4.8 s). The plugin builds /WX. In game: UNVERIFIED.

### Amendment 2026-10-18 (29) — fine ripples: two grids (2 cm near Snake, 8 cm far), reflecting walls, bullet craters

Human 2026-10-18: "do the ripples interact between each ripple or just go through?", the Jeschke & Wojtan paper (NVIDIA PDF, the basis of round 7), then the ripple upgrade as proposed: ripples bounce off rocks, banks and legs, a 2 cm grid near Snake, real bullet craters, longer range.

What was wrong:
- Ripples superpose linearly, which is right for small ripples. But `finalize_main` zeroed h and phi wherever the coarse map was not water, so a ring that reached a rock or the bank disappeared, and legs never blocked anything.
- One 4 cm grid of 20 m round the camera could not hold the 1-3 cm ringlets of a real wade (Nyquist 8 cm) and was drawn only to 9 m.
- Bullets entered as a contact that arrives and leaves.

**Decision:**
1. **Flow-rate form, the paper's (sec. 4.6) walls.**
   - State: h on cell centres, flow rates q on the +x / +z faces, plus a contact coverage.
   - `spectrum_main` computes the dispersive gradient c(k)^2 G h in Fourier space. G is the staggered gradient symbol e^(i k dx/2) i K, with K = (2/dx) sin(k dx/2), the grid's own wave number, and c^2 = omega^2 / K^2. Combined with the finite-volume `h -= dt div q`, the dispersion is exact.
   - Symplectic Euler (q from h, then h from the new q) with omega_e = (2/dt) sin(omega dt / 2): exact at a constant dt and stable at any dt. The paper's exponential q step relies on its bulk shallow-water solver for h; alone it damps (determinant cos(omega dt)).
   - Closed faces (q = 0) at dry cells and, on the near grid, at the waterline contact of what has STOOD in a cell for a while (coverage over ~0.4 s > 0.7): rocks, banks, a standing leg. Walls that moved with a walking leg threw grid-sized stripes into the wake (ripple test images). A walking leg is a source only.
   - Water inside a contact wall settles (0.15 s). Damping is on q (2 x the old amplitude rate; short waves through 4 x the viscosity as diffusion of q). The mean level relaxes at 0.05 /s.
2. **Two grids** (`river_ripple_common.hlsli`, `river_ripple_cs.hlsl` built twice with `MGSVCS_RIP_CASCADE`):
   - NEAR: 2 cm cells, 10.24 m, centred 4 m ahead of the camera on the ground (round Snake in the third-person view). Legs, splash drops, close rain and bullets; contact walls.
   - FAR: 8 cm cells, 40.96 m round the camera, drawn to ~18 m (twice the old range). Bullets and rain far out, the coarse version of everything else.
   - The surface shader draws the near grid where it reaches (faded over its last 0.8 m) and the far grid elsewhere, not both. The caustics read the far grid (8 cm constants).
   - Drops: 5 x 5 cells near (10 cm), 3 x 3 far.
3. **Bullets:** `water_hit_ps` marks both ripple grids (u5 far, u6 near). The ripples read last frame's marks themselves as a crater (3 x 3 smoothed, 4 mm of level per frame of marking; the dispersion turns it into the ring train). The plugin clears them after the ripple passes. `river_hits_cs` keeps the wave field's marks and only counts the ripples'.

**Verified offline** (`tests/run_ripple_test.bat`, both grids):
- Dispersion: 3-32 cells per wavelength match real water within 0.19 % (near) / 0.29 % (far).
- Walls: a drop beside a dry rock keeps 103 % / 101 % of the open-water wave energy (it was lost before), with 0 inside the rock.
- Walk, current and rain: PASS. The images show a clean walking wake, standing legs reflecting rings, a V wake behind a leg in a current, and crisp raindrop rings.
- All shaders compile with fxc /WX (the near advect pass 0.7 s once the drop-shape mean was made a constant; it took 7.5 s before). The combine's GI variant compiles in 6.6 s. The plugin builds /WX.
- `tests/emu/run_river_look.bat` still PASSes; the rings show 2.4 x more in our look than through Fox's light.
- **Cost:** ~1.1 ms per grid per frame (near 1.17, far 1.04 on an RTX 4060 laptop), ~2.2 ms in all, against the 0.7 ms water budget. Performance comes after the visual verdict (human 2026-10-12). The far grid could step every other frame, or stop where the near grid covers the view.

UNVERIFIED in game.

### Amendment 2026-10-18 (28) — our river look: Fox's surface lit like water (a new layer, switchable against Fox's)

Human 2026-10-18, after testing the ripples: "Those ripples do not look good. Should we try replacing the fox system with ours instead of building on top of it?", then "build our own river look (reflections, sun highlights on the ripples, refraction, depth colour) on Fox's meshes, switchable against Fox's, then the ripple upgrade in it".

Why the ripples could not look right in Fox's light (our exact port, FINDINGS "River v3 surface round"): Fox computes its sun glint on a normal flattened 4 x, reflects a static cubemap at its reflection rate (~0.1) x a Fresnel term, and is otherwise see-through water with the bed shifted by a pixel or two. Real ripples show through reflections and sun sparkle, so the rings needed a 6 x tilt gain and painted light bands on the bed to show at all. Those read as a blotchy sandy bed, not as water (emulator side-by-side).

**Decision:** the `MGSVCS_R3_LOOK` variant of `river3_surface_ps.hlsl`, built on the chain variant. It keeps Fox's meshes, coverage, normal layers, flow-following, foam, whitewater (Fox's second material keeps Fox's look), fog, gamma and soft blend. Only the light is replaced, in Fox's display space (after its tone curve, like the chain):
- **Fresnel:** F0 = 0.02 on the full rippled normal.
- **Reflection:** the reflection chain (screen space, then the voxel world, then the real sky over Fox's sky picture; blocked rays mirror the underside). It uses the rippled normal (r17.y of it) and lets the sky answer in full.
- **Sun:** GGX with height-correlated Smith on the full normal, roughness r17.x, plus specular anti-aliasing (alpha^2 += 0.5 x |dN|^2): sharp sparkles on near ripples, a soft glitter path far away. Fox's sun colour is irradiance / pi, hence the pi.
- **Refraction:** the bed point is displaced by 0.25 x the tilt x its depth (Snell, n = 1.33, at most 2 m), projected, and discarded when it lands on something in front of the water.
- **Depth colour:** absorption and silt over the view path with the map's numbers (amendment 22's Afghanistan / Africa values whenever the look is on; an unknown map uses clear water and Fox's own colour).
- **Composition:** (1 - F) x below + F x reflection + sun.
- **Removed in the look:** Fox's screen-space ring texture (the fine ripples replace it) and the painted light bands.
- **Debug view r17.w:** Fresnel, reflection, the water below, sun.

Keys: `[water] river3_look` (0), `river3_look_roughness` (0.06), `river3_look_ripple_reflect` (1), `river3_look_fox_waves` (1), `river3_look_debug`. Menu: Water > Rivers > New layers > "Our river look" (the off button includes it). The constants grow to r17 (72 floats).

**Verified offline:**
- fxc: Fox's port, the v3 default and the chain variants (tiled and model) are byte-identical to HEAD, so with the look off the game draws exactly what it drew. The look variants compile in 2.0 / 1.6 s.
- Plugin builds with /W3 /WX.
- `tests/emu/run_river_look.bat` (frame emulator, africa_water river models, a ripple-test rain field laid on the water through the emulator-only define `MGSVCS_R3_FORCE_WATER`, 2.5 x scale): nothing outside the water changes and no black pixels. The rings change 52 % of the water pixels (Fox's look 58 %, through its painted bands). The reflection view mirrors the scene (spread 29 / 255; it shows the reeds, the sky and Snake's legs). Water brightness is 113 against Fox's 111.
- The sun term is dark in that capture, because the sun is behind the camera (correct, and Fox's glint is absent there too).

The look itself is for the human's eye: `captures/results/emu_africa_water_look_side.png`. UNVERIFIED in game.

### Amendment 2026-10-18 (27) — swirling flow (FluidNinja-style) and the wet banks back, both new layers

Human 2026-10-18, after comparing FluidNinja LIVE-2 (2D Navier-Stokes) and Fluid Flux (full shallow water) with river v3: "Can we try ninjalive swirling flow instead and wetmap?" (the human chose this over the 2026-10-16 focus order, lighting only). Neither tool can be used here (Unreal-only Niagara / Blueprint projects); the ideas can. Why river v3 does not swirl: `vel_main` projects Fox's flow once and the warm start settles it into a steady current, which never changes. Grid fluids carry the velocity along with itself every frame, so shear layers roll up into eddies.

**Decision (`river_swirl_cs.hlsl`, nine passes after `vel_main`, the same toroidal 256 x 0.5 m window):** an unsteady perturbation u' of the steady current U, written back as U + u' into the flow texture that the waves, fine ripples, foam, wakes, surface map, surface shader and wet banks all read. With u' = 0 the result is exactly the steady current, and with the layer off nothing is dispatched. The prototype (`tests/river_swirl_ref.py`, a synthetic curved channel with two boulders and a groyne) fixed each choice:
1. Staggered (MAC) faces: cell-centred velocities gave checkerboard noise.
2. The full current is carried, minus what U alone would do. U is not a solution of the full equations (bank taper, wake term), so carrying it alone pushed it around for ever and hit the 4 m/s cap.
3. Slip walls: no-slip walls made a one-cell shear layer along every bank, which turned into grid noise.
4. The swirl feeds on U smoothed over 3 x 3 cells, because the steady current's bank taper is a one-cell step (0.14 to 1.25 m/s).
5. Vorticity confinement acts on u' only: confining the total spin was a steady push along every bank.
6. Bed friction is tau x depth / 0.3 m, with tau = 20 s.
7. A swirl cap of 0.6 x the local current + 0.15 m/s.
8. **Explicit vortex shedding at rocks.** At 0.5 m cells the semi-Lagrangian step is effectively very viscous (Reynolds number about 6; shedding needs about 50), so rocks do not shed on their own, and more confinement only gave cell-sized noise everywhere. A water cell beside a KIND_OBSTACLE cell, on its left or right along the current, releases eddies of that side's spin in pulses (sin^2 gate). The two sides run half a cycle apart at the Strouhal frequency f = 0.2 |U| / D, where D is the rock width scanned across the current. Each cell keeps its own clock, so the current changing never makes it jump. A stream function at the cell corners, blurred to about 1.5 m, gives divergence-free face velocities.

Then the projection: div(H u') = 0, variable-coefficient red-black SOR, warm-started, `[water] river3_iterations` sweeps. Eddy cores dip the surface: the Q criterion x 1 m^2 / 2g, blurred, x the Bernoulli exaggeration, added to the flow's Bernoulli channel, so `river_surf_cs` tilts it. Froude is recomputed from the new speed. Wrapped-in texels read as still water through a tile stamp in the state. The pass is built lazily the first time it is switched on, and its state is cleared whenever it is switched back on. Keys: `[water] river3_swirl` (shedding strength, 0 = off, 1 = natural, up to 3), `river3_swirl_dip` (1), `river3_swirl_friction` (20 s). Menu: Water > Rivers > New layers > "Swirling flow: eddies behind rocks" (plus dimples and eddy life when on); the new-layers off button includes it. Debug view Speed shows the eddies.

**Verified offline** (`tests/run_swirl_test.bat`): after 60 frames the GPU result equals the numpy mirror within float16 rounding (state 1e-4, flow 1e-3), with the same 40 shedding cells and clocks. A 25 s run gives the same numbers on both (peak 2.680 m/s against 2.43 steady; lateral speed 6 m behind the first boulder oscillates at 0.19 m/s rms, about 0.2 Hz; discharge through the channel unchanged, 3.871 against 3.868; the rest of the river untouched). Stable at 30, 60 and 144 fps and over 90 s (prototype). Cost 0.115 ms per frame with 8 sweeps on an RTX 4060 laptop; fxc for all nine passes takes 1.0 s. UNVERIFIED in game.

**Wet banks back** (amendment 11's pass, unchanged since and still wired: `river3_wet_pass`, the combine's `RiverWetBanks`): `[water] river3_wet` returns to the INI (0 = off, a new layer), the menu ("Wet banks and rocks", in the new layers and their off button), the deploy keep list and the menu's save table. This is the FluidNinja "wet map": soaked where the water reaches (the band at the waterline, fast water, foam, waders), drying slowly. It now also follows the swirl, because it reads the flow. Offline: `river_wet_cs` and the combine's GI variant compile (0.1 s / 6.9 s). Its 12 October emulator check cannot be re-run, because the capture was wiped on 2026-10-17. UNVERIFIED in game.

### Amendment 2026-10-18 (26) — calm water: no foam from wading in still water, crisper ripples, splash droplets

Human 2026-10-18 (screenshots of a calm Africa lake): "on those calm lakes, foam doesn't make sense"; the ripples of Snake walking "look low res and don't look like a water sim ... even Skyrim ripples look better". Causes (code + `tests/run_ripple_test.bat`): (1) `river_foam_cs` turned the wave field's activity of any body into foam whatever the current, so a still pond got a lasting whitewater trail drawn with Fox's whitewater texture (the stamped blobs); (2) the fine ripples' extra short-wave damping was 1.5e-4 m^2/s x k^2 (150 x water's viscosity): every wavelet under ~10 cm died in half a second, leaving only soft rings of the leg's own size; (3) the leg's push only makes waves of its size, while the crisp ringlets of a real wade come from the water thrown up falling back as drops. Decisions: (1) foam from bodies x 0.1 in still water, full from ~1 m/s (`smoothstep(0.15, 1.0, speed)`); (2) damping 2e-5 (`[water] river3_ripple_damping`, the old 0.00015 kept as a value); (3) splash droplets (`river_ripple_cs` `SplashDip`, r16.w, `[water] river3_splash_drops`, a new layer, off; menu "Splash droplets round moving legs", in the new-layers group and its off button): where a leg's outline moved this frame a drop lands with probability r16.w x the change, the raindrop's shape, 1 mm deep (3 mm and 1.5 mm pushed the walking peak past the test's 2 cm bound). Ripple test: PASS at 0, 1 and 2 (2: visibly finer, choppier wake). Not verified in game. The emulator could not show it: `captures/emu` was emptied on 2026-10-17 and `river_africa_walking.rdc` / `water_river_afegan.rdc` are gone from the inbox (africa_water re-exported); the wave test runs but writes nothing.

### Amendment 2026-10-17 (25) — Fox's other shader builds: the rivers of Afghanistan

Human 2026-10-17: "now the rivers don't have any effects". Log: in every Afghanistan session river v3's river map stayed empty (0 river cells, one surface draw a frame of ~17 pixels) while Africa filled it (65 536 cells, ~30 draws); this predates the reflection chain (the same in sessions with the cached older shaders). Cause (VERIFIED, the shader bind census of the log + the disassembly): Fox ships its river shaders in more than one build whose code is identical and only the debug info differs (other `#line` numbers): PS `ac5c` / `5ef3` (TlHnmRpl), `a7f9` / `f108` (river models), `e6fc` / `834442` (OlHnm), the splash `8b4c` / `e519`; even the tiled river's "surface" and "overlay" VS (`92210d` / `7764cb`) are one shader (same code hash). The rivers there were drawn by the `5ef3` build with a VS build we did not know, so they never reached river v3 (routing by file hash). Decision (`mgsvcs_water.h`): `dxbc_code_hash` (FNV-1a of the SHEX / SHDR chunk) recognises other builds: a VS with the river VS's code (`0xcbbb5b0329c299a4`, from the captures) is a river VS whatever its file hash (`g_waterRiverVsOther`), and is the surface when its pixel shader is one of the Tl family's slots; a PS with a water slot's code (`ac5c`'s from the captures, the others learned when the known build is created) is that slot (`g_waterFoxPs2`, `water_fox_ps_slot`). Our port of `ac5c` is exact for `5ef3` (same instructions). Checked: the C function gives the Python values on the captured `92210d`, `7764cb`, `ac5c`. Log lines `water captured ... (Fox's other build ...)`. Not verified in game.

### Amendment 2026-10-16 (24) — the reflection chain: one helper for the sea and the rivers, the real sky, blocked rays

Human 2026-10-16: "do the reflection chain" (water review item R; STATE had it parked until Lighting v1, the human chose to do it now). Before, the sea and the river each built their reflection their own way: the sea had SSR -> voxel world -> its sky (Fox's palette + the real sky map, amendment 7 of ADR-0031) with reflection occlusion; the river had its own march (`R3Ssr`), the voxel world, then Fox's static sky picture x the surface shadow. Decision: one helper, `src/shaders/common/water_reflect.hlsli` (`WaterReflect`, `WSkyPanoOver`, `WReflLinksColour`): links front to back, first answer wins (ADR-0040's specular chain): (1) screen space, the shared march `WSsrTrace` (with the sea's "behind something solid" case: what is in front, x 0.6); (2) reserved for DXR (ADR-0042) reflection rays; (3) the voxel world (`VxWaterReflect`); (4) the caller's sky with the real sky map over it, darkened where the sun's shadow map says the ray is blocked (`WReflectionSkyVisibility`; a blocked ray mirrors the underside in full, not the caller's share of the sky). Colour spaces: the sea before the tone curve (`W_REFL_HDR`), the river after it like Fox's river shader (`W_REFL_DISPLAY`: Fox's decode of its scene copy, a soft shoulder for the HDR voxel light). It returns premultiplied colour + coverage, and how much each link answered (debug view).
- The sea calls it in place of its own code: preview (`tests/water_preview.cpp`, SSR + sky map on) pixel-identical at winds 6.5 and 12, and in debug view 9.
- The river draws it from a new variant of its surface shader, `MGSVCS_R3_CHAIN` (tiled rivers and river models), compiled the first time `[water] river3_reflect_chain` is on (default 0, a new layer in "New layers"; `water_new_layers_off` turns it off). The default river shader is byte-identical to before (fxc, both kinds), so the approved river does not change and pays nothing. The real sky for the rivers: the sky map (`water_skypano_cs.hlsl`) is fed at the first river draw of a frame from that draw's own scene copy (t3) and bound at t27 / t28; VERIFIED in the `africa_water` capture that Fox's sky is already in the river's scene copy (depth 0 pixels, overcast grey ~180). Settings: `river3_real_sky` (share of the real sky where the map has seen it, 1; Fox's picture keeps its r9.y share elsewhere), `river3_reflect_occlusion` (1). Constants grew to r16 (68 floats): x debug view, y real sky share, z occlusion. Debug view: water View 10 "Reflection chain" (sea and rivers): red screen space, green voxel world, blue real sky, grey Fox's sky / a blocked ray.
- Compile time: the occlusion walk is now a loop, not unrolled: the chain variant compiles in 1.8 s (4.0 s unrolled); the sea's near shader went from 8.8 s to 4.8 s.
- Verified offline: `run_river3_surface.bat` part 4 + `tests/emu/chain_check.py` on `africa_water` (model rivers, sky in view): the real sky answers on 63.5 % of the water, the screen space on 6.2 % (tree trunks, Snake's legs), 42 % of the water changes, nothing outside it; the port checks still PASS. Afghanistan canyon: no sky in view (Fox's picture stays), the cliffs mirror as before, occlusion changes 14.5 k pixels, no artefacts. The voxel link is unbound offline (untested here). Not verified in game.

### Amendment 2026-10-11 (10) — the water's sun shadow is filtered like the ground (soft shadows on the river and the sea)

Human (water review 2026-10-11, `~/.claude/plans/do-a-full-analysis-replicated-gosling.md`): "the current shadows are not being rendered correctly in the water", rivers, "edges differ from the ground". Cause (code): the river port takes Fox's river rule, ONE hardware comparison tap in the shadow atlas (`WFoxSunShadow`), and the ocean nine of them, while the ground beside the water is lit by our sun pass copy whose shadow is Fox's 4-tap dithered filter plus the contact-hardening filter (`sun_shadow_soft.hlsli`, ADR-0032). The same caster therefore had a soft edge on the bank and a jagged one on the water. The lighting work does not touch the atlas or `cPSLight`; it is a water-side gap.

Decision: the water calls the sun pass's own filter with the sun pass's own settings, nothing new to tune. `src/shaders/common/water_shadow.hlsli` includes `sun_shadow_soft.hlsli` unchanged and supplies what it expects (the shader's t14 as `g_ShadowTexture`, s9 / s15, a static copy of cPSScene's shadow rows, Fox's 4-tap `FoxShadow` repeated from `sun_light_ps.hlsl` so that file stays untouched, and the settings as `cMgsvcsSunW` at **PS b9**: the plugin binds `sun_settings_cb` there for the river surface draw and the ocean draws; b9 is free at both, VERIFIED on the river_africa_walking_river / water_river_afegan / water_ocean_mb_oceanone exports). `WSunShadowSoft`: b9 unbound (zero blocker taps: emulator port check, `[sun_shadow] enable = 0`, sun pass failed) = Fox's one tap, so the exact port stays exact; Sun shadows "Fox" / "Copy of Fox" = Fox's 4-tap filter (what the ground gets); "Soft" = the contact-hardening filter, receiver plane = the flat water in view space (the ripples' tilt must not bias the depth test), sun disc radius = Fox's 0.0436 as a named constant (the river draw's `cPSLight` holds the hemisphere ambient, not the sun). Then Fox's range fade and offset as before. River: `river3_surface_ps.hlsl` (v3 builds only); ocean: `water_ocean.hlsli`, one filtered lookup at the rest position replaces the nine taps when settings are bound. No menu control: the water follows "Sun shadows".

Verified offline: fxc `/WX` on every variant (river 3.0 s, near ocean 22.3 s, far 5.9 s); `tests/emu/run_river3_surface.bat` port checks unchanged (Africa 0 / 518 400, Afghanistan 0 / 3 686 400 pixels off by more than 1/255); new shadow runs (`MGSVCS_R3_SHADOW_DEBUG=1`, `EMU_SUN`) on the Afghanistan pool, `tests/emu/shadow_diff.py`: the soft filter changes 0.47 % of the river pixels, mean shadow unchanged (shift 0.000), dark area within 1 %: Snake's shadow on the water goes from a stair-stepped edge (1 tap) to a smooth one (4 taps) to a penumbra widening with the distance from his legs (soft), `captures/results/emu_water_river_afegan_ours_shadow{1tap,fox,soft}.png`. UNVERIFIED in game (the ocean's soft path runs only there). Cost not measured yet (`river v3 gpu` before / after; the filter is the sun pass's: 12 blocker + up to 16 filter taps per water pixel).

---

## ADR-0039 — RT-style lighting on the voxel world: nested levels + distance field first, then surface data, RTGI, reflections

**Status:** accepted as a roadmap; step 2 in progress (human 2026-10-09: "start thinking on implementing RTAO, RTGI and RT world-space reflections"; after ADR-0038 step 3 worked: "tons of improvements to make (draw distance, light leaks) but it works")
**Date:** 2026-10-09
**Phase:** 5c

### Constraints (human)

No temporal smear: lighting is never accumulated over frames; only static *surface data* (colour, normal) may persist, and only for surfaces once seen. Every step on its own toggle with a debug view checked in game.

### Steps

| # | Work | Gate |
|---|---|---|
| 1 | ADR-0038 ambient AO confirmed running | done 2026-10-09 |
| 2 | **Nested levels + single-pass voxelization + distance field**: levels 0.25 / 0.5 / 1 / 2 m (128 x 64 x 128 each: 32 m .. 256 m across). Each static draw re-issued ONCE (not 3x): our VS-side matrix makes Fox's VS output world position (relative to the eye), our geometry shader picks the dominant axis per triangle and emits it to every level (viewport array index = level x 3 + axis), the PS writes the voxel. Thin triangles are widened in the GS (conservative raster is not available). Distance field per level by jump flooding; tracing steps by the distance, finest level that contains the point | AO reaches 128 m, fewer leaks indoors, cost <= today's |
| 3 | Albedo + normal from the screen into a persistent world-locked volume (surface data only) | debug view: coloured voxel world, stable while walking |
| 4 | Direct light into the voxels each frame: sun (traced / Fox cascades), lamps (constants captured at each lamp draw), sky visibility | debug view of lit voxels matches the scene |
| 5 | RTGI: cosine rays per half-res pixel through the distance field, hit = lit voxel colour; spatial denoise only | lantern light bounces off walls indoors |
| 6 | Reflections: screen-space first, voxel trace on miss, Fox cubemaps last | puddles / water show off-screen objects |

Budget: 4-7 ms at 1440p for all of it, measured per step.


### Step 2 built (2026-10-09), human test pending

Occupancy = bits, 4 levels x 128x64x128 (0.25 / 0.5 / 1 / 2 m). Voxelizer: one re-issue per draw; private cVSScene makes Fox's VS output (world - E, 1); `voxel_vox_gs.hlsl` (input struct generated per Fox VS from its output signature: register order, types, widths; compiled the first time that VS is seen) picks the dominant axis and emits to every touched level, viewport = level x 3 + axis, triangles widened ~0.75 cell; `voxel_occ_ps.hlsl` sets the bit. Tessellated draws (hull shader bound) keep the orthographic path, 12 re-issues, DS cb2 swapped too. Density volume 128x64x512 (levels stacked); tracing (`voxel_trace.hlsli`) uses the finest level that contains the sample and whose cell >= 0.12 x distance (cone-like), step 0.8 cell, open sky outside 256 m. AO reach default 12 m (max 60). Distance field deferred: level-stepping keeps rays short enough for AO; revisit for reflections. Menu counters: voxelized / instanced / tessellated / no camera copy / no GS. **Risk:** a generated GS input that does not match a VS's packing makes that draw silently produce nothing (shows as holes in the debug view).

### Step 5 (RTGI v1) and lamp shadow fixes built (2026-10-09), human test pending

Human asked for RTGI before testing step 2, and better lamps (screenshot: right shapes, halftone dither at edges, hard edges). **Bug found:** the lamp voxel-shadow amount was written to b12 float 6 (`g_llP1.z`) but read from `.w` (always 0): voxel lamp shadows had never been active. Fixed; `.w` now = flame radius (`light_size`, default 0.15 m) for a **deterministic cone trace** (`VgConeTransmittance`: ever coarser levels as the cone to the light widens; no jitter, so no dither); screen-space lamp march default reach cut from 6 m to 1 m (contact detail only; the game INI was set too). RTGI v1: at the combine, lit screen (diffuse x albedo) -> radiance grid (4 levels x 64x32x64, 2x the voxel cell, atomic average, per frame); 8 cosine rays per half-res pixel through the density, first hit (density > 0.35) reads the radiance cell; mean x intensity; edge-aware 5x5 blur; added to the GI target (works with screen-space GI on or off). Limits: only surfaces visible this frame carry light (off-screen ones block but add nothing until step 4 lights the voxels). INI parser: the voxel / lamp / cache keys moved to `parse_voxel_keys` (MSVC C1061 nesting limit).

### Draw distance (2026-10-09): six levels

Human: "It works very well! I believe the main issue is the draw distance." The coarsest level ended at 128 m (64 m vertically). Now six levels, 0.25 / 0.5 / 1 / 2 / 4 / 8 m (out to 512 m, 512 m up and down at the coarsest); E snapped to 8 m. D3D11 allows only 16 viewports, so the GS now uses viewport = axis (3) and passes the level as a `nointerpolation` attribute (`VXLEVEL`); any level count works. Density 128x64x768, occupancy 6 x 1M bits, radiance grid 6 levels. The tessellated 3-axis path is 18 re-issues per draw. Test pending.

### Steps 3-4 built (2026-10-09): lit voxels, test pending

Human: "start lighting the voxels, we deal with fps after". Radiance grid (6 levels x 64x32x64, 2x voxel cell, `voxel_rad.hlsli`). (1) `voxel_rad_inject_cs.hlsl`: visible pixels add lit radiance, albedo and world normal (fixed point x256, radiance clamped at 8 against overflow in coarse cells). (2) `voxel_light_cs.hlsl`, one thread per cell: cells seen this frame write colour + octahedral normal into a **persistent world-locked surface grid** (toroidal slots, world-lap tag, valid flag; surface data only) and keep Fox's exact light; other cells with a remembered surface are lit now by the sun (direction/colour from the copied sun cPSLight, shadow traced through the voxel density over 150 m), the sky (Fox's sky tint `cPSLight[3]` x upward visibility) and every lamp drawn this frame (`lamp_capture`: at draws of `ba4c81e1f2d4e250` / `226e94c143753ba4` the first 144 bytes of b3 are copied into a 32-slot list, cleared at the ambient upsample draw; spot lamps are not captured yet, their cPSLight layout is unknown). (3) RTGI gather reads this lit grid. Scales per source in the menu. **HYPOTHESES:** CopySubresourceRegion from Fox's constant buffer works (menu counter "Lamps captured"); the lamp list reset at the ambient draw comes before the lamp draws in record order; sky tint units.

### Step 6 built (2026-10-09): reflections, test pending

Human chose reflections over spot lamps / lamp memory / multi-bounce ("visual improvements and features only, performance later"). `voxel_refl_cs.hlsl` (half res, in `vg_run` after the voxel light pass): Fox's own sky-reflection maths from the ES sun pass (material table t10, fresnel LUT t9, G-buffer specular t1, sky map t15, all captured at the sun draw) gives the material factor `specColor x specularMap x fresnel x (1 - roughness)/2` and Fox's sky term (sun-shadow factor envRate estimated by a voxel ray to the sun). A cone along the mirror direction (half-angle lerp(0.02, 0.6, roughness^2) x blur) is traced through the density volume with front-to-back compositing of the lit grid (unseen surfaces: 0.25 x sky); output = signed change `factor x (L_hit - blocked x sky)` + blocked fraction. The combine copy (shared file, small edit: t23 + `refl_upsample`, `g_giP3.w` flag) adds it to the specular light, clamped at 0. Also fixed: the voxel sky term used exposure x sky tint; Fox uses the tint without exposure.

### Spot lamps in the voxel lighting (2026-10-09), test pending

Decoded from the disassembly (`analysis/raw/mgsvcs_asm_fd5e07cb10796392.txt` Lighting_Spot_NA, `9cc3e1a202c8a662` SSLighting2_Spot): cPSLight (176 bytes) [3] position (view), [4] colour (w size), [5] spot direction (view), [6] attenuation, [7] cone = (umbra cos, 1 / penumbra range, exponent), cone = pow(saturate((dot(spotDir, -toLight) - umbra) * invPenumbra), e), [8] rates. Attenuation: SSLighting2 spot `1/len^2 - len^2 x [6].w`; Lighting_*_NA `(1 - (len^2)^8 x [6].z) / len^2`; SSLighting2 point `1/d^2 - d^2 x [6].w`, d = len + [6].x. Lamp shaders are now classified at creation (`lamp_classify`: reflection finds the 176-byte cPSLight, the disassembly's source file name gives the family), so variants never captured (e.g. the spot without shadow map the flashlight may use) are included; three lamp lists of 32. The log names every lamp shader found. Not done: screen-space / voxel shadows on Fox's direct light of spot lamps without a shadow map (needs a port of that shader, its hash will now appear in the log).

### Lamp memory + multi-bounce (2026-10-09), test pending

**Lamp memory** (`voxel_lamps_cs.hlsl`, one thread per frame, before the voxel light pass): this frame's lamp lists (view space) are merged into a 128-entry world-space table (position, type, colour, rate, spot direction, attenuation, cone, last-seen time). Matching: same type, within 2 m, colour within 25 % (a moving flashlight updates one entry, no trail). Entries not drawn this frame are dropped at once when their position is on screen (Fox would have drawn them: switched off / destroyed), otherwise after `lamp_memory` seconds (default 8). Light sources only, never light on surfaces. The voxel light pass now reads this table. **Multi-bounce** (`voxel_bounce_cs.hlsl`, same frame, no history): each remembered surface cell traces 6 cosine rays through the density; the lit-grid light they hit x albedo x `multi_bounce` (default 0.6) is added -> lit2, which RTGI and reflections read.

### RTGI v2: cone tracing (2026-10-09), test pending

Human screenshot: a dark room lit by a small sun patch came out blown-out orange and blotchy ("do we need a better denoiser?"). Causes: 8 random rays per pixel cannot sample a small very bright source (variance far beyond what a 5x5 blur hides), and three bounce sources stacked (Fox ambient + screen-space GI at intensity 6 + voxel RTGI + second bounce). Fix: the gather is now **voxel cone tracing** (6 cones of 60 degrees, VXGI weights, front-to-back compositing, coarser level as the cone widens, light read with `VrLitSmooth`: trilinear over the 8 nearest cells that hold a surface): deterministic, no grain, no history. Reflections and the second bounce read the same smooth lookup. While RTGI runs the screen-space bounce is scaled by `rt_gi_ss_share` (default 0.35) instead of added in full.


### Stability pass (2026-10-09): persistent static voxels, consistent voxel light, test pending

Human: "when it works it works great", but lighting changes rapidly while looking around, the background gets no light, light flickers. The log only showed a clean start (all passes compiled, 32 lamp shader variants classified), so causes came from the code: (1) the voxel world was rebuilt every frame from Fox's draws, and **Fox frustum-culls**: everything behind or beside the camera vanished from occlusion and bounce as the view turned. Now the static layer is **persistent and world-locked** (toroidal slots; PS gets origin cells in b11) and `voxel_carve_cs.hlsl` erases only (a) voxels the camera sees through (centre on screen, in front of the visible depth by > 1.5 cells + 2 %) and (b) slots re-used since the window moved; skinned meshes (BLENDINDICES / BLENDWEIGHT inputs) go to a per-frame dynamic layer. (2) Cells on screen used Fox's light, off-screen ones our computed light: the light jumped whenever a surface crossed the screen edge. Now always computed. (3) The screen-space GI share (0.35) applied at every distance, darkening the background beyond the RTGI reach: it now fades back to 1 beyond half the reach. (4) Lamp memory dropped on-screen lamps after one missed frame: now after 0.5 s. (5) `Lighting_Point_NA*` lamps used the SSLighting2 falloff: own list with the NA falloff.

### Watertight voxels, calmer carving, night limit (2026-10-09), test pending

Human screenshots (debug view in the normal image, then in the F3 view): vertical yellow stripes on a bridge wall and yellow triangles on slopes, flashing, red grass; bright nights "with light from nowhere" (also with all effects off: vanilla exposure). Findings: (1) stripes / triangles = a surface tilted against the grid crosses two voxel layers per pixel and the PS marked only the layer at the pixel-centre depth; now it marks every layer within depth +- half its change across the pixel (ddx/ddy) + 0.25 (max 4): watertight surfaces, fewer leaks. (2) Flashing = carving fought the voxelizer at silhouettes (the voxel centre projected onto the background); carving now needs the nearest of 5 depth taps over the voxel's screen footprint to lie 2.5 cells + 3 % behind it; a menu switch turns carving off (old per-frame layer). (3) Debug view only in the bounce-only view. (4) Red grass = grass is drawn outside the hooked G-buffer draws; not voxelized (harmless). (5) Eye adaptation never brightens (factor capped at 1), plus a night limit: darken once Fox's exposure exceeds `night_allow` (3) x the daytime exposure (lowest seen this session, or `day_exposure`), strength `night_strength` (0.5).

### Consistency pass + water reflections (2026-10-10, overnight, test pending)

Human: "do 1 and 2" (consistency pass, water reflection fallback). (1) **AO overlap:** the combine b12 grew to 144 bytes (`g_vxP0`); while the voxel AO runs, the screen-space AO (GTAO / GI bitmask) is kept at `contact_ao` (0.5): contact detail only, corners no longer darkened two or three times. (2) **Bounce overlap:** with RTGI + voxel lighting on, the ambient apply pass keeps `ambient_keep` (0.85) of Fox's probe ambient (it contains baked bounce). (3) **Surface memory:** the voxel light pass forgets a remembered surface whose cell has no geometry any more (density < 0.05: carved, moved, destroyed) and the inject pass skips pixels that sit in a dynamic voxel with no static one (characters): no more "light from nowhere" from ghosts. (4) **Sky term:** four rays instead of one. (5) **Flashlight:** `SSLighting2_Spot_NoShadow_ps` is recognised by source name at creation and replaced by `local_light_ps.hlsl` with `LL_SPOT` (attenuation `1/len^2 - len^2 x [6].w` clamped to maxAttenuate, cone cut from [5] / [7], from the disassembly of the shadowed twin 9cc3e1a202c8a662), so it gets the screen-space + voxel cone shadows; not verified against Fox's output (no capture of that shader). (6) **Water:** `voxel_water.hlsli` (t40 density, t41 lit grid, s14) traces a cone along the reflected ray; ocean (`water_ocean.hlsli`): the voxel hit is composited in front of the sky before the SSR; river v3 (`river3_surface_ps.hlsl`): same behind its SSR, with a soft shoulder `1 - exp(-x)` because the river works after the tone curve. The plugin binds the data right before our ocean and river surface draws (`vxw_bind`, two call lines in `mgsvcs_water.h`, the water session's file). Not done: bloom vs eye adaptation (bloom and Fox's exposure meter read the same alpha luminance, so darkening it would make Fox push the exposure back up; needs a hook in the bloom extract).

### Bounce restored: remembered ambient per surface (2026-10-10), test pending

Human (Afghanistan): debug view mostly green (watertight voxels worked, scattered yellow specks remain); but RTGI / RTAO looked worse than in the Africa tests: under a bridge in daylight mostly dark, sides of the bridge not lit by bounce. Cause: the stability pass made every voxel use only our computed light (sun + lamps + a rough sky term). Under a bridge every surface around is in shade, where Fox's light is almost all ambient (probes, sky, baked bounce), which our computed light lacks; plus Fox ambient was cut to 85 % and the screen-space bounce to 35 %. Fix: direct light (sun, lamps) is always ours (no switching at the screen edge); the remainder `max(Fox light - our direct, 0)` is measured whenever the surface is on screen and **remembered with the surface** (surface slots now 32 bytes; updated with a 0.25 blend); surfaces never measured use the sky estimate. Defaults back: `ambient_keep` 1.0, `rt_gi_ss_share` 0.6 (game INI set too).

### Over-darkening found (2026-10-10), test pending

Human (Afghanistan, 12 screenshots, day clear / overcast): shadows all the same dark tone, cliffs patchy, distant hills black; asked whether the goal is to remove Fox's ambient. Answer recorded: no; Fox's ambient (sky + probes) stays the base, RTAO only removes it where geometry blocks the sky, RTGI only adds bounce. Causes: (1) the eye-adaptation night limit learned the "daytime exposure" from the brightest sunny moment; overcast or a shaded view raised Fox's exposure past 3x that and the whole image was darkened as if night: `night_strength` now 0 by default (game INI too) until night is detected from the sun's elevation instead of exposure. (2) Voxel AO far away: the 2-8 m voxels are as big as the 8 m reach, every distant surface found its own neighbouring cells as blockers: AO now fades out as the cell exceeds ~1/3 of the reach. (3) The F3 validate view showed NaN / Inf specks on sunlit ground: guards on every voxel output (AO, lit grid, RTGI merge, reflections).
### Ambient takeover (2026-10-10), test pending

Human: "Why do we need fox ambient lighting as a base and not work around it?", then "Yes" to a takeover. Recon (FINDINGS, sky ambient): Fox's half-res ambient is written by `SSLighting2_SH_SkyLight_Encode_ps` (`0e9ee951836c5a19`) as `(1 - shMask) x (w x sky(N) + (1 - w) x probes)`: `sky(N)` = `g_sphericalMaps` (Fox's live sky irradiance for the time of day and weather, looked up by the view-space normal), `probes` = the baked SH probe sum (`inDiffuseAccBuf` rgb), `w` = its alpha (1 = open sky). **Decision:** our copy of that pass (`sky_light_ps.hlsl`, Fox-exact at 0) is swapped in at draw time with a slider `ambient_takeover` (0..1, default 0): the probe part blends toward Fox's sky term. Open sky is unchanged; indoors / sheltered places get the live sky light, darkened by the voxel AO (applied right after, at the upsample) and lit by RTGI, instead of Fox's baked values. Probes stay as they are at 0, so it is fully reversible. **Known risk:** the voxel AO reach (12 m, distance falloff) is now the only thing keeping big interiors and caves dark; if they glow, the next step is a long-range sky-visibility trace inside this pass. Not yet: feeding `g_sphericalMaps` to the voxel lighting (its sky fallback still uses Fox's sky tint).

### Voxel path tracing (2026-10-10), test pending

Human (Afghanistan, sunset, 4 screenshots, takeover about 0.1): sunlit places good, shade and overcast "look awful" (near black), a barrel fire under a tent lit nothing; "I want something like pathtracing". Answer recorded: triangle path tracing needs DXR (D3D12) or a software BVH, and 1-2 rays per pixel need a screen-space temporal denoiser (the smear the human rejects). **Decision:** world-space voxel path tracing (Teardown / Lumen surface-cache style). The human accepted a short catch-up time for bounce light ("its acceptable"). In `voxel_light_cs.hlsl` (`path_traced = 1`):
- every remembered surface shoots 6 cosine rays (new rotation each frame);
- a hit reads LAST frame's lit grid (lit2, looked up with last frame's eye), which already contains the bounce, so the feedback gives unlimited bounces;
- an escape (or 40 m `pt_reach`) reads Fox's live sky irradiance map (`g_sphericalMaps` + its cPSObject, captured at SkyLight_Encode, view-space lookup);
- the incoming light is averaged per surface slot in world space (`pt_blend` 0.15, about 0.1 s; plain average for the first frames), stored where the remembered Fox ambient was (flag 2);
- `lit = albedo x (direct + traced)`; Fox's ambient is no longer read for voxels; the separate bounce pass only copies.
Pixels: Fox's sky x voxel AO (with `ambient_takeover = 1`, set in the game INI) + RTGI gather of the path-traced voxels. **Lamp housings:** shadow rays now aim at `VgFreeLightPos` (light lifted up to 75 cm while inside a filled voxel or walled in on 3+ sides within 40 cm): pixels (`local_light_ps`, screen-space and voxel tests) and voxels (lamp memory +80). **HYPOTHESIS:** the fire's light sits inside its barrel; not verified. Known limits: geometry never seen on screen has no colour (rays hitting it bring back nothing); one frame of lit-grid shift is avoided by the previous-eye lookup.

### Path-traced ambient on screen (2026-10-10), test pending

Human A/B at a desert camp (Fox left, ours right): ours has strong contrast, but the shade under a tent and on the shaded cliff is far too dark (should get a lot of bounce from the bright sand and the sky). Cause (reasoning, not measured): on screen the ambient was still Fox's sky x voxel AO (strength, power 1.5, distance falloff: an artistic darkening, not physics) + the RTGI bounce, so what the AO took away was not given back by the same rays. **Decision (`pt_ambient = 1`):** while the voxel lighting, path tracing and RTGI all ran in the last 0.5 s, our SkyLight pass outputs 0 (Fox's ambient off) and the RTGI cone gather is the whole ambient: each cone composites the lit (path-traced) voxels it hits, and its remaining transmittance sees Fox's sky for its direction (escape or reach = max(rt_gi_reach, pt_reach)). The combine applies the contact AO share to this gi term. Otherwise Fox's ambient stays (no black frames if a pass stalls).

### Near traced, far Fox (2026-10-10), test pending

Human A/B (desert camp noon + sunset, river bridge): with Fox's ambient replaced (pt_ambient) shade was near black under the tent and on the shaded bridge face; Fox's own image is bright and flat (no sky occlusion at all, artist probes). Cause found in `voxel_dens_cs.hlsl` (VERIFIED by reading): every level is filled on/off on its own and spread +0.25 into face neighbours, so a 2 - 8 m cell touching any surface is solid and the cells beside it a quarter solid; long rays switch to those levels and are stopped near the ground or by their own wall ("fat" voxels). Options laid out for the human (A Fox + short RTAO, B near traced + Fox far, B2 Fox x traced ratio, C full takeover, D screen space, E triangle RT); human: "Yes" to B + B2 with a slider. **Decision:**
- `voxel_nf_cs.hlsl` replaces the AO rays at Fox's ambient upsample: 6 cones (VXGI layout), fine levels only (`VgSampleMax`, levels <= 3, cell <= 0.3 x distance so a cone never reads its start surface's cell), up to `near_field_reach` (12 m). Per pixel: H = light of the voxels hit (last frame's lit grid, last frame's eye), T = remaining transmittance, R = (H + sum T_i sky(dir_i)) / sky(N) with Fox's sky map.
- Apply (`voxel_ao_apply_ps` AMB_NF_MUL then AMB_NF_ADD): ambient = Fox x lerp(R, T, mix) + mix x H, faded to Fox 40 - 64 m from the camera. mix 0 = B2 (default), 1 = B. Specular ambient x T (share 0.7).
- While it runs the RTGI gather adds nothing (no double bounce); the screen-space bounce keeps its share. Path-traced pixels stay off.
- Coarse fix: no face spread on levels >= 2 (1 m and up keep the plain on/off cell).
- Defaults: path_traced 0 (its hit light still comes through the coarse levels), pt_ambient 0.

---

## ADR-0038 — Voxel GI from Fox's own geometry draws (feasibility step first)

**Status:** proposed; feasibility step in progress (human 2026-10-08: "I want to still have that ray tracing AO / shadows / GI look, so the illumination is accurate everywhere, including interiors. What's the best approach?" then "start the feasibility step")
**Date:** 2026-10-08
**Phase:** 5c

### Context

Everything built so far (SSILVB, local-light shadows, the ADR-0036 cache) reads the depth buffer, so it cannot see off-screen geometry, the rest of a room, or what hides behind a character. No hardware RT exists in D3D11, and the per-frame screen cache (ADR-0036) was judged not worth it. What is missing is **geometry**, not tracing maths.

### Decision

Build a persistent, world-anchored voxel volume of the **static** world from Fox's own G-buffer draws, light it every frame, and trace it for AO, bounce, sky visibility and lamp shadows (cone tracing: no noise, no history on the *lighting*).

1. **Voxelize:** at each static G-buffer DrawIndexed (main depth bound, VS without `VSBones`), re-issue the draw with Fox's own VS and a private copy of `cVSScene` whose projection rows are replaced by `Ortho_axis x InverseView` (so `clip = Ortho x world`, see `jitter_shadow`: private per-draw copies from the CPU copy of each 480-byte scene upload already exist), our PS (no colour output) writing occupancy (later albedo/normal) into a 3D UAV by `SV_Position`. 3 axes per draw (or conservative raster). Skinned/moving draws are skipped.
2. **Light:** inject the sun (Fox cascades), lanterns/lamps/fires into the volume each frame.
3. **Read back:** cone/ray tracing from every pixel; replaces SSILVB's blind spots, shadows lamps correctly through the volume.

### Feasibility gate (this step, occupancy only)

Re-issue static draws into a 3D occupancy volume and paint it into the GI target (like the ADR-0036 debug view) so the human can SEE the voxelized world: walls and floors solid, no holes or sliding, cost per frame logged. If the projection override or draw re-issue does not work (VS variants using other matrices, instancing, deferred-context recording) the step stops here and the result is recorded. No lighting change in this step.

### Feasibility run 1 (human 2026-10-08, outdoor camp, screenshots)

**VERIFIED:** the world-anchored orthographic override works: terrain/ground is mostly green (visible surface inside a filled voxel) at every distance, matching the depth buffer, so the matrices, the draw re-issue on deferred contexts and the UAV-only output are right. No crash, no load problem. Defects found: (1) props (tent, watchtower, sandbags, cliff, poles) were red above a thin band of ground neighbours = not voxelized: I had excluded every VS with a `VSBones` buffer, but Fox uses it for static props; (2) 8.4M draws voxelized vs 2.7M skipped and flickering ground: my per-upload matrix cache ran out of slots; (3) triangular yellow patterns on terrain = coverage holes of single-voxel rasterization (needs a dilated read or conservative raster); (4) instanced draws are not hooked at all. Fixed in run 2: every VS with `cVSScene` is voxelized (characters too, the grid is rebuilt every frame), matrices cached by camera content, scene-upload lookup falls back across contexts, `DrawIndexedInstanced` hooked.

### Feasibility run 2 (human 2026-10-08, night camp, 5 screenshots): PASSED

**VERIFIED:** with every static VS voxelized, the instanced hook and camera-keyed matrices, the debug view is almost entirely green: terrain, rocks, trees, grass, fences, Snake. The remaining red is geometry thinner than a 0.5 m cell (telephone pole, fence post tops, barbed wire): single-sample rasterization misses it. Yellow triangles on slopes: the surface crosses several voxels per column, only the centre one is written; the other axes and a one-voxel dilation on read cover it. Built: hardware conservative rasterization (D3D11.3) with fallback. Not yet measured: GPU cost of the extra draws (human to report FPS on/off). Next if the cost is acceptable: albedo/normal capture into the volume, direct lighting injection, tracing.

### Step 2 built (2026-10-08): ray-traced AO / sky shadowing against the voxel world

`voxel_ao_cs.hlsl`: half-res, 12 cosine rays per pixel around the world-space normal, 16 steps each (packed near the surface) through the occupancy grid, hit weight 1 - t/reach; per-pixel ray rotation (IGN), the existing depth-aware GI blur/upsample smooths it, no history. Raises the occluded fraction (alpha) of the GI target, which the combine already applies to ambient (sun split by `ao_indirect_only`); works with GI off (same alpha-only path as ADR-0036's sky shadowing). Unlike ADR-0036 it sees off-screen roofs and walls because the occupancy comes from Fox's draws, not the depth buffer. Settings `[voxel_gi] rt_ao, rt_ao_strength, rt_ao_radius`, menu live. Limits: 0.5 m cells (no fine contact detail, SSILVB keeps that), lamps are scaled too (non-sun diffuse), thin geometry relies on conservative raster. Human test pending.

### Step 3 built (2026-10-09): AO quality pass, applied to the ambient light only

Human feedback on step 2 ("doesn't look bad, can be vastly improved"; blocky, noisy, wrong places darkened, too weak; priority: AO quality first). Changes: (1) occupancy -> smooth density volume (`voxel_dens_cs.hlsl`, R8 3D, self + 0.25 per face neighbour) traced with trilinear sampling and transmittance `exp(-k * sum(density * dt * (1 - t/reach)))` instead of binary hits; (2) 16 rays, edge-aware 5x5 blur by depth and normal at half res (`voxel_ao_blur_cs.hlsl`) and an edge-aware 4-tap upsample (still no history); (3) **applied at Fox's ambient upsample draw** (`BilateralUpscale2x2` `21753ba508632260`, FINDINGS "Ambient source"), which writes the whole ambient into both full-res light buffers before any lamp or the sun: a multiply-blend fullscreen pass (`voxel_ao_apply_ps.hlsl`) darkens ambient diffuse and 70 % of that on ambient specular, so lamps and sun are never dimmed and GI on/off is irrelevant; the step-2 combine-stage path was removed; (4) contrast power (default 1.5) and strength/reach sliders. Scene constants come from the upsample pass's own cPSScene when it holds the inverse view (else a CPU-inverted copy); logged which path. **HYPOTHESES to verify in game:** the upsample pass binds a 480-byte cPSScene at b2 and a full-res depth SRV (both found at run time; counters "Ambient passes run / skipped" in the menu). Human test pending.

### Step 3 VERIFIED (human 2026-10-09): ambient AO runs

After the depth fix (Fox binds its depth as R32G8X24 twice, depth view `R32_FLOAT_X8X24_TYPELESS` + stencil view; pick by view format), the log shows `voxel AO uses the upsample pass's own scene constants (inverse view)` and `voxel AO compiled`. Human: "It's working. Tons of improvements to make (like draw distance, some light leaks, etc) but it works." **Finding:** no `conservative rasterization` log line: `CreateRasterizerState2` with conservative raster is not available on the game's device (likely its feature level), so thin geometry relies on plain rasterization. Next: ADR-0039.

### Honest limits

Voxel size 25 cm to 2 m (nested levels) leaks light through thin walls; rooms never seen are empty; extra draws cost GPU time (estimate 1-3 ms for voxelization, spread: static chunks could be cached once voxelized, later); about 3-5 ms total for the full pipeline.

---

## ADR-0036 — "Pseudo-Lumen": a world-space radiance cache for off-screen and far-field indirect light

**Status:** proposed (human 2026-10-08: "continue with the pseudo Lumen"); milestone 1 not started
**Date:** 2026-10-08
**Phase:** 5b/6 (ADR-0033 step 5 "ambient takeover", backlog B4)

### Context

What we have: SSILVB (screen-space bounce + AO, ADR-0029) on top of Fox's ambient (SH probe volumes + sky SH, half res, FINDINGS "Ambient source"). Its limits are the ones every screen-space method has: nothing off screen or behind the camera contributes, light that left the screen vanishes with a camera turn, and Fox's probe ambient is baked/coarse and ignores sun, lanterns and weather. The two blockers named when this was first discussed are now answered: (1) the ambient source is known; (2) a *world-space* cache needs **no motion vectors** (the grid does not move with the camera, only its window does), and the deferred passes hold the inverse view with the eye position (FINDINGS "cPSScene [8..11]"), so world positions are available per pixel.

### Decision (what "pseudo-Lumen" means here)

A camera-centred, toroidally addressed 3D radiance clipmap (not triangle tracing: this is D3D11 with no scene geometry):

1. **Inject** (compute, every frame, ~1/4 of the pixels): world position from depth + inverse view, voxel index; accumulate this frame's *lit* surface radiance (Fox diffuse light x albedo, plus our shadowed sun and lamps) and a surface-presence/opacity weight in a uint fixed-point buffer (InterlockedAdd, D3D11 has no float atomics).
2. **Resolve** (compute): blend the accumulation into a persistent RGBA16F volume (RGB radiance, A opacity) with an exponential history (rate by distance), clear slices that scroll out of the window, build 3-4 mips (clipmap levels: 1 m / 2 m / 4 m / 8 m voxels, ~64 voxels per side each).
3. **Gather** (compute, half res, replaces/extends the SSILVB far term): per pixel 6 cones over the normal hemisphere marched through the mip chain (opacity-weighted, sky fallback = Fox's sky SH where a cone leaves the volume or finds no opacity). Result is added where SSILVB has no hit, and as the fallback for ambient takeover (scale Fox's probe term down by how well the cache covers the pixel).
4. **Lights:** lanterns, lamps and fires already add into Fox's light buffer, so they feed the cache for free: that is the bounce from every light the human asked for. The local-light shadows (ADR-0035 B1) keep them from lighting through walls.

### Milestones and gates

| # | Work | Gate |
|---|---|---|
| M1 | Inject + resolve + a debug slice view (menu), world-position check | The slice shows the lit world where you stand and does not swim when the camera moves/turns (static world = static voxels) |
| M2 | Gather (cones) added as a separate buffer, indirect-only view | Light from behind the camera / off screen visibly bounces onto shade; no flicker on camera turns |
| M3 | Combine integration, ambient takeover scale, sky fallback | A/B vs Fox + SSILVB only; shade no longer flat; no light leaks through thin walls at gate distance |
| M4 | Tuning, cost, per-area (Afghanistan / Africa / MB, day / night / rain) | cost <= 1.5 ms at 1440p; settings in menu with reset |

### Risks (honest)

- Light leaking through thin walls and foliage (voxel size 1 m): mitigated by opacity from depth, larger leak near coarse mips; will never be perfect.
- Surfaces seen only from one side are cached from that side only: backfaces/inside rooms fill in over a few seconds of play, not instantly.
- Cost: inject + resolve + 6-cone gather is the budget item. Fallback levers: half the cones, fewer clip levels, quarter-res gather.
- Moving objects (Snake, enemies) smear into the cache: they are excluded by the object-velocity mask if available, else tolerated (low history rate near the camera).
- Not hardware ray tracing and not Unreal's Lumen: no screen-independent specular reflections, no emissive meshes that never appear on screen.

### Amendment 2026-10-08 — no temporal effects by default (human: "I'm trying to avoid smear/temporal effects")

The cache is **per-frame by default**: the volume is rebuilt from this frame only (no history blend, no ghosting, nothing to smear). Gain: a far-field, noise-free bounce much wider than SSILVB's 5 m. Cost: no light from off screen or behind the camera. **Persistence is an opt-in menu toggle (default off)**: history only for static surfaces (objects excluded from injection), fast rate, and stored voxels are dropped where the new frame disagrees strongly (lamps, time of day, doors). M1 and M2 are built per-frame first; persistence is added at M3 only if the human judges the off-screen light worth any lag.

### Amendment 2026-10-08 (2) — the human's reference is Skylighting (Community Shaders, Nexus SSE 139352)

Human: "I meant something like this". Skylighting = **large-scale sky occlusion** (world-space ambient occlusion from the sky): a camera-centred grid of sky-visibility SH, baked progressively over frames by rasterizing static geometry from many sky directions, read by every lit surface, so ground under roofs, canopies and dense woods gets darker ambient; also used for wetness (no puddles under cover) and sky reflections. Dynamic objects only receive it. It is meant to be combined with SSGI (what we have: SSILVB). Fox's own ambient (baked SH probes) does not follow trees/roofs dynamically, which is why shade looks flat.
Mapping to our plan: the grid built in M1 also stores a surface-presence (opacity) count per voxel; **M2 becomes "sky visibility"**: from each voxel march a set of upward directions through the grid (opacity-weighted) and store the visible fraction (+ dominant direction), then scale Fox's sky/probe ambient by it (M3 = ambient takeover, wetness/reflection occlusion later). Radiance bounce (M2b) is secondary.
Limit of the per-frame mode (no history): only surfaces on screen fill the grid, so a canopy above the top of the screen is unknown when you look down at the ground under it. Skylighting avoids this with temporal accumulation (static geometry only). Honest recommendation: per-frame by default; for sky visibility the opt-in **persistence of static-only occupancy** (no radiance history, so nothing glows or smears, only "a surface was here") is the part worth enabling; to be judged by the human at M2.

### Result 2026-10-08 — M1 passed, M2 not worth it, cache off by default

M1 (human in game): grid lines stay glued to the world, the only magenta is the far background beyond the 9 m level window. M2 sky shadowing (built, per-frame): human judgement "the gains do not make up for the issues" (it fades when the roof is off screen, and it darkens lamp light too). **Decision:** `[radiance_cache] enable = 0` and `sky_occlusion = 0` by default; code stays in the tree (radiance_cache_cs.hlsl, sky_vis_cs.hlsl, radiance_cache.hlsli) for a possible persistent version later. Wide-range bounce from the cache (old M2b/M3) is not pursued: per-frame it sees the same screen as SSILVB, so the gain over SSILVB's 5 m is small for the cost.

### First step proposed

M1 only, with a debug view, so we can SEE whether world positions and the clipmap scroll are right before any lighting changes. No gameplay-visible change until M3.

---

## ADR-0035 — Backlog from the first in-game test of soft shadows and shafts (human 2026-10-08), ordered

**Status:** accepted as an ordering; each item gets its own ADR/gate when its turn comes
**Date:** 2026-10-08

Human: both effects work; list of improvements, bugs and new wishes. Sorted by dependency and risk. "Plan" = decided here, "Research" = needs recon/reading before we promise anything.

### Wave A — make what exists correct, measurable and tidy (next, small steps)

| # | Item | Kind | Notes |
|---|---|---|---|
| A1 | **Toggle independence bug** (GI off kills haze, caustics, waterline weathering) | bug | Cause (read in code): shafts, water caustics, waterline weathering and the GI params all live in the GI variant of our combine copy, which is bound and run only while GI is live (`g_giLive`), and the INI `[gi] enable` is needed to compile it. Fix: one "combine extras" layer: the variant is bound whenever any of GI / shafts / caustics / weathering is live; each part runs on its own flag; the Tonemap toggle only switches the curve, never removes the copy. Sun-pass capture (shadow atlas, light copy) no longer depends on GI |
| A2 | **Master hotkey** for all effects | plan | the menu already has "All effects off"; add `[core] all_effects_hotkey` (default End; F12 is Steam's screenshot key) |
| A3 | **GPU profiler** ("performance impact is significant") | plan | per-pass GPU timestamp queries in the plugin, shown in the menu (sun pass, contact shadows, GI, shafts, water, SMAA, DLAA) and logged: measure before optimising. Offline numbers so far: soft shadows 1.4-1.6 ms worst case, shafts 0.8-1.2 ms, both above target |
| A4 | **Menu redo** | plan | one card per effect: title, one-paragraph "what it is / what it adds to the picture", On switch, Reset, then Basic and Advanced groups; sections ordered Lighting, Shadows, Atmosphere, Water, Image, Interface |
| A5 | **Shadow bug**: where Snake's shadow overlaps a building/tree shadow the join is not blurry | bug | Cause (reading the shader): one nearest-weighted blocker distance per pixel, so the near caster (Snake, 1 m) sets a crisp filter where a far caster's wide penumbra should also act. Fix: two blocker layers (near / far) with their own penumbrae, combined as a product of visibilities |
| A6 | **Shadows look low-res** | research | need the screenshot spot. Facts: cascades are 4096² (3.2 / 7.2 / 13.6 / 23.6 mm per texel, 13 / 29 / 56 / 97 m wide); Fox cuts shadows at about 100 m; far shadows use the "distant sun" pass without shadow maps. Candidates: cascade fit (constants), texel snapping/bias, our filter in far cascades, the 100 m cut (far-field screen-space shadows) |
| A7 | **Haze tied to location, time and weather** | plan | the shaft density is today one constant. Replace by Fox's own fog volume (it is authored per region, time of day and weather): per-step scattering weight = change of Fox's transmittance (`T_i - T_i+1`), times a user multiplier, plus a small clear-air floor. Needs the fog volume (t12, formula in the combine) bound to the shaft pass |
| A8 | **Shafts too weak** | plan | stronger default, a second isotropic phase lobe so beams are visible off-axis, once A7 is in |
| A9 | **Moon shafts** | plan | the moon already goes through the same sun pass (night capture: cPSLight colour is blue and dim), so the shaft pass runs at night but is faint: night gain from the light colour, tested on a night frame |

### Wave B — lights and atmosphere

| # | Item | Kind | Notes |
|---|---|---|---|
| B1 | **Native shadows for local lights** (lanterns, Snake's light, fires) | research | **Recon 2026-10-08: Fox already renders shadow maps for some local lights** (spot 1024², point 2048x1024, 279 / 51 caster draws before the light; others use an unshadowed shader): a per-frame budget, not a missing feature. Options: (a) find and raise the engine's shadow-light budget (unknown where it is set), (b) our screen-space shadows per unshadowed light (Bend per light), (c) replay a recorded caster list for extra lights (superset problem: Fox culls casters per light). The "native way" now means (a) first. Original note: the "native" way = render real shadow maps for the nearest few lights by replaying Fox's own shadow-caster draws with a different view-projection into a spot/cube atlas, then our light pass samples it. Needs recon of the cascade pass (VS, cbuffer layout, draw list on deferred contexts) and a VRAM/cost budget; screen-space (Bend) stays as fallback. High payoff, medium-high effort |
| B2 | **Volumetric light for every light** (sun, moon, lamps, fire) | research | needs B1 (a lamp's cone without shadows is only a halo). Shared design: one froxel/half-res scattering pass that loops over the lights of the frame |
| B3 | **Sky (Phase 6)** | plan | continue ADR-0030: read `Sky_Draw_TppBaked`, day capture, vanilla copy, highlight fix, then model |
| B4 | **Far-field shadows**, ambient takeover | plan | ADR-0033 steps 5-6 |

### Wave C — water v3 (water stays on hold until A is done; ocean items first because they are small)

| # | Item | Kind | Notes |
|---|---|---|---|
| C1 | Ocean weather dropdown + "follow game weather" switch (dropdown disabled when following) | plan | small, menu + params |
| C2 | **Mother Base legs look too short** (no depth gradient below the water) | plan | physically right but reads short: add *optical depth exaggeration* for submerged geometry (path length = k × real depth + offset, k slider) plus a fade of the legs' ends into the deep-water colour; no geometry change |
| C3 | **Rivers restart** | research | the human's verdict: the foam reacts but there is no 3D deformation and it is not better than Fox. New design from what we know (FINDINGS Water: Fox river draws, flow map, obstacle-from-depth, UV-scroll velocity) and the literature (shallow water equations, advected/flow-map textures, Portal 2 flow, RDR2-style rivers): study first, write the design, test in the emulator, then build |
| C4 | **Caustics review** | research | check against geometry, light amount, weather, animation; fold into C3 |
| C5 | "ocean water still doesn't have ..." | question | message cut off, asked back |

### Wave D — upscalers (research ADR)

DLAA is in (human: looks good). Notes for the ADR: DLSS Super Resolution needs the game to render below output resolution (our own resolution scale for Fox's buffers) plus correct jitter/velocity (the same inputs DLAA uses); DLSS frame generation is DX12/Vulkan only (Streamline) so not available to a D3D11 title, driver-level generation (NVIDIA app Smooth Motion, AMD AFMF) or an external tool is the realistic route; FSR upscaling and XeSS share the same inputs as DLSS and are mostly an SDK wrapper once resolution scaling exists (DX11 support of the current FSR SDK to be verified). Verified facts only after reading the SDK docs.

---

## ADR-0034 — Light shafts: half-res march through Fox's sun shadow atlas, added in our combine copy

**Status:** built, offline-checked (pass alone), in-game test pending
**Date:** 2026-10-07
**Phase:** 5b

### Context

Fox's fog is a 512×256 volume (128 slices, about 16×64 texels per slice, `g_tex_fog`): far too coarse for beams, and its in-scatter has no per-pixel sun shadowing we can see (**HYPOTHESIS**: not verified, so we do not modulate it). We hold the sun's shadow atlas and its cascade maths (ADR-0032), the depth buffer and the lighting combine copy (ADR-0025/0029).

### Decision

`src/shaders/custom/sun_shafts_cs.hlsl`, half resolution, dispatched next to SSILVB at the combine draw: for each half-res texel, march the view ray (Fox's view space, `NGetViewPos` maths) from the camera to the surface or `max_distance`, 16 jittered steps; at every step `SunVisibility` = Fox's cascade pick + one comparison tap + Fox's range fade; accumulate `sunColour × π·HG(cos) × σ × Σ exp(−σt)·vis·dt` (sunColour = exposure × `cPSLight[1]`, the product the sun PS uses, so it is in Fox's diffuse-light units). Result t22 (RGBA16F, a = extinction-weighted mean visibility). Our combine copy upsamples it with the same depth-aware 4-tap kernel as GI and adds it to `hdr` before Fox's fog; the haze also dims the scene by `exp(−σ·viewZ)^extinction`. Settings in b12 floats 24..31 (buffer 96 → 128 bytes), INI `[shafts]`, menu "Light shafts". Needs `[gi]` and `[tonemap] probe` (it lives in `gi_draw`).

### Why it behaves as it does

Henyey–Greenstein g = 0.55: looking at the sun the phase is ~2 (π·HG), looking away ~0.05, so beams show toward the sun and stay faint elsewhere, as in real air. The default σ = 0.0025 /m (clear day) gives about 0.35× a lit wall's brightness at the sun direction over 80 m; dusty = 0.006+.

### Offline numbers (RTX 4060, Africa forest frame, sun behind the camera = worst phase)

Pass alone 1.19 ms at 24 steps (≈0.8 ms at 16), mean visibility map shows the right structure (bridge shadow, rock fans, Snake's shadow). Brightness there is ≈ 0.5 % of the lit light (sun behind), i.e. invisible: verifying the beams needs a frame facing the sun (human). Cost is above the 0.7 ms target; levers: quarter-res + temporal (needs reprojection), fewer steps with a blue-noise pattern, early exit for rays fully inside shadow.

### Consequences

Interiors and night: the moon colour is small so shafts are faint by construction; indoor haze dims slightly (extinction fraction). Water caustics, GI and contact shadows are unaffected (separate terms).

---

## ADR-0033 — Phase 5b/6 plan "light and air": soft sun shadows, shafts, ambient takeover, then the sky

**Status:** accepted (human 2026-10-06: "do 1, 3 and 6 first, with the ambient-source recon at the same time"; water and DLAA stay on hold)
**Date:** 2026-10-06
**Phase:** 5b (shadows/volumetrics) + 6 (sky)

### Context

Human asked for a more dramatic lighting change ("ray traced" shadows/GI). A true DXR path is not available (D3D11 title; no scene geometry for a BVH; characters skinned in the VS; ADR-0032 context). Software tracing against data we already hold is: depth, the G-buffer, Fox's own 8192² cascaded sun shadow atlas, and (new) the knowledge of where Fox's ambient comes from.

### Steps

| # | Work | Gate |
|---|---|---|
| 1 | **Sun shadows** (ADR-0032): our copy of the sun pass with contact-hardening shadows on Fox's cascades | Copy identical to Fox (emulator, done); in-game A/B; ≤ 1.5 ms |
| 2 | **Ambient recon** (done, FINDINGS "Ambient source"): Fox ambient = SH probe volumes + sky SH, half-res, upsampled at EID 9221 | Hashes + order recorded |
| 3 | **Light shafts / volumetric sun** (ADR-0034): half-res march of the camera ray through Fox's shadow atlas, in-scatter added before Fox's fog; Fox's coarse fog volume is modulated by the same visibility | Shafts only where geometry shadows the air; ≤ 0.7 ms; no streaks at night |
| 4 | **Sky** (Phase 6, ADR-0030): scan of the sky draws after the combine, highlight fix, Hillaire sky/aerial perspective, clouds | per ADR-0030 gates |
| 5 | **Ambient takeover** (later): scale or replace the 9221 ambient (probe SH) with sky-driven + occlusion-aware ambient once the sky model exists | A/B vs Fox |
| 6 | Far-field sun shadows (screen-space march beyond Fox's ~100 m cascade range) | no popping at the cascade fade |

### Consequences

Each step keeps Fox's pass as the A/B reference (menu radio). Steps 1 and 3 reuse one shadow-atlas library (`PickCascade`, `CascadeAtlasUv`). DLAA/velocity is **not** needed for these (no stochastic temporal accumulation), only for any later world-space GI.

---

## ADR-0032 — Sun pass copy with contact-hardening (PCSS) shadows

**Status:** built and offline-verified 2026-10-06; in-game test pending (HUMAN ACTION in STATE)
**Date:** 2026-10-06
**Phase:** 5b

### Context

Fox filters its cascaded sun shadow with four dithered 2×2 comparison taps (FINDINGS "Ambient source + sun shadow system"): every shadow edge has the same razor width, however far the caster is. The plugin already redirects the sun draw for Bend contact shadows (ADR-0027); a rewrite of the 539-instruction sun PS lets us change the shadow term and, later, specular.

### Decision

1. `src/shaders/custom/sun_light_ps.hlsl` is Fox's `SunLight_DL_CS[_ES]_ps` rewritten from the annotated disassembly (macro `MGSVCS_SUN_ES`); with `g_sunP0.x = 0` it is Fox's maths. Gate **passed**: `tests/emu/sun_emu.cpp` replays the exported draw with Fox's DXBC and ours on the GPU: Africa forest 2560×1440, 83 of 11.06 M geometry channels differ by more than 1 % (cascade-blend noise), mean error 1e-7; Mother Base: 12 of 2.7 M. Our copy is also cheaper than Fox's (0.22 vs 0.33 ms) because it skips the shadow lookups beyond the fade range.
2. Mode 1 (`sun_shadow_soft.hlsli`): blocker search (Vogel disk, centre tap, receiver-plane depth from the G-buffer normal), penumbra = nearest-weighted blocker distance × 2 × (Fox's sun disc radius × softness), then a Vogel-disk comparison filter of that radius. **Fox's own 4-tap filter stays the result wherever the computed penumbra is under ~1.5 texels** (thin leaves, fences keep Fox's detail), blending to the soft filter over the next 3 texels.
3. Plugin: at the sun draw our PS is bound instead of Fox's, inside the contact-shadow redirect (its temporaries then hold our light) or alone when contact shadows are off. Settings in b12 (immutable buffer rebuilt on change). Menu section "Sun shadows (soft)": Soft / Fox / Copy of Fox, softness, widest penumbra, edge contrast, taps, bias. INI `[sun_shadow]`.

### What the offline frames showed (honest)

- A *real* sun disc (softness 0.1) blurs the leaf shadows of tall casters: a palm 25 m up has a 22 cm penumbra, so its fronds (8 cm stripes) become soft blobs. Fox's crisp frond shadows are not physical. Where Fox's look is wanted, softness 0 gives it back. Defaults are near-real (0.12), the human decides.
- First attempts used the mean blocker distance (tall canopy in the same search disk blurred thin low casters) and a "no blocker found → lit" early-out that deleted sparse thin shadows; both fixed (nearest-weighted distance, Fox filter as baseline).
- Cost at 2560×1440 in the emulator (all pixels, worst case): 1.6 ms (12/16 taps) in a forest frame, 1.4 ms at Mother Base; in-game the sky is not shaded. Above the 1.5 ms target in dense scenes; next lever is a half-resolution shadow term with a depth/normal-aware upsample.

### Consequences

The sun pass is now ours: GGX / specular occlusion / sky-visibility can be added in the same shader. A bad compile leaves Fox's pass (`g_sunFailed`).

---

## ADR-0031 — Phase 7 plan: modern water system (FFT ocean, physically based shading, foam, caustics, interaction)

**Status:** proposed (human approval pending)  
**Date:** 2026-10-05  
**Phase:** 7 (pulled forward by human 2026-10-04, after GI)

### Goal

Replace Fox's water look with a modern system: multi-cascade FFT waves with real 3D displacement, physically based reflection/refraction, subsurface scattering, foam, caustics, sun glitter + aureole, and interaction with objects. Keep MGSV's palette and Fox's gameplay water (boats, swimming, buoyancy) consistent.

### What Fox does (evidence: `analysis/frames/rdc_water_water_ocean_mb.txt`, EID 22534–24022)

- Ocean = PS `a0f7776719426909` / VS `84ab40726916e9fe` (shadowed, 210 draws) + PS `30a362a39da5b301` / VS `c0dc4584a21c76fb` (same inputs, no shadow map, 80 draws). **VERIFIED** inputs; split near/far is **HYPOTHESIS**.
- Geometry: 312.5 m tiles, 256 indices each (very coarse). VS displaces with a 64×64 RGBA32F texture uploaded at frame start (EID 18); the PS reads a sibling 64×64 RGBA32F. **HYPOTHESIS:** CPU-side wave sim (so boats/buoyancy match). Sea level −23.4 m at Mother Base (`cVSMaterial[0].z`, object row 5).
- PS reads 4 BC textures (256² ×2, 128², 512²), sky panorama 1710 (512×256 RGBA16), depth, shadow map. **No scene copy, no cubemap → no refraction; reflection = sky panorama only.**
- Drawn **after** Fox's SSR pass (22483) → platforms never reflect in the sea. Writes depth, premultiplied blend.
- Splash around struts: separate particle draws (8b4c…/433e…, scene copy + depth, soft particles). **HYPOTHESIS.**
- Overcast ocean: same hashes (`rdc_water_water2_ocean_mb.txt`) → stable across weather. **VERIFIED.**
- River: different pipeline — PS `ac5ca67fc05aac36` on hand-placed meshes, **already has** refraction (scene copy), depth, cube + sky reflection, no vertex waves, no depth write; plus a second layer PS `e6fc5fe20701a7cc` on the same meshes (whitewater, **HYPOTHESIS**). **VERIFIED** inputs (`rdc_water_water_river_afegan.txt`).

### Architecture

- Hook = existing Draw hooks keyed by VS/PS hash (ADR-0003/0027 pattern). At the **first** ocean draw of a frame we run our passes; later ocean draws are skipped (or shader-swapped in W1).
- All simulation is ours, in compute (`cs_5_0`), world-space, camera-centred → **no motion vectors needed** (foam persistence lives in world-space textures).
- **Fox's 64×64 waves stay as the base swell** (read the same texture), FFT adds detail on top → our big waves move where Fox's physics thinks the water is. Amplitude of our additions capped (`physics_safe`).
- Every step: INI toggle + menu entry + F-key A/B against Fox; default off until human-verified.

### Steps (each gated)

| Step | Work | Gate |
|---|---|---|
| W0 Recon finish | River + overcast scans; decode the two 64×64 textures (heights? normals? foam?) and the 4 BC textures; Fox water constants (wind dir/speed, colours); deferred vs immediate context of the ocean draws; underwater camera capture; wiki FoxKit water entities | FINDINGS § Water table with hashes, inputs, constant meanings |
| W1 Shading on Fox geometry | Replace the ocean PS only (same inputs + our extra SRVs): GGX specular, correct Fresnel, **SSR** on water from a scene copy taken at the first ocean draw, sky fallback (panorama 1710), **refraction** + depth absorption (Beer–Lambert) + in-scatter colour, shore foam from depth difference, **sun glitter + aureole** from slope variance (Bruneton ocean BRDF) | A/B: platforms reflect, shallow water shows the bottom, no edge artefacts |
| W2 FFT simulation | 3 cascades 256² (≈ 250 m / 40 m / 6 m tiles), JONSWAP/Phillips spectrum, wind from Fox constants; IFFT → displacement (xyz) + derivatives + Jacobian; normals into W1 shading (geometry still Fox's) | Stable, no tiling visible at 3 distances; ≤ 0.4 ms |
| W3 3D waves | Our camera-centred grid (clipmap rings, dense near, coarse far) drawn in place of Fox's tiles; displacement = Fox swell + FFT; writes depth (fog/SSR/DOF stay correct); fades to Fox's waves at the horizon | No cracks/popping; Snake/boats not visibly floating or sinking (human) |
| W4 Foam + SSS | Whitecaps from Jacobian with temporal persistence; contact foam from depth intersections; foam texture generated at startup; SSS through wave crests (height × sun-behind term), Fox palette | Foam appears on crests and around struts, fades naturally |
| W5 Caustics | In the sun-pass redirect (ADR-0027): pixels below the water height get a caustic pattern (from last frame's FFT derivatives), depth-faded; optional underwater light shafts | Caustics only underwater, in sun, fade with depth |
| W6 Interaction | Wave-equation ripple sim (≈ 128 m around the camera, compute); impulses where geometry crosses the water surface in the depth buffer (Snake, boats, struts, bullets on screen) | Walking/swimming leaves ripples; off-screen objects don't (documented limit) |
| W7 Rivers | Replace PS `ac5c…` (keep Fox's refraction inputs): GGX + SSR + absorption from W1, flow direction from the two-scale normal sampling (decode `cPSMaterial`), whitewater layer `e6fc…` upgraded with W4 foam, caustics from W5; no FFT/3D waves (meshes are hand-placed) | A/B in ≥ 2 rivers + waterfall pool |
| W8 Edge cases + gate | Underwater camera, rain ripples, night, NVG, cutscenes, iDroid; perf uncapped in `bench_report.md` | AGENTS §8 Phase 7 gate (≥ 4 scenarios) |

### Budget

`40-testing.mdc` says water ≤ 0.7 ms. This scope needs about 1.5 ms on Quality (FFT 0.3, grid + shading 0.6, SSR 0.4, ripples/foam 0.2). Proposal: Performance preset (W1 + W2 normals only) ≤ 0.7 ms; Quality ≤ 1.5 ms. Amend the budget only once measurements exist.

### Risks

- CPU physics stays Fox's: waves larger than Fox's swell → clipping boats/Snake (cap + human check).
- Replacing geometry: other effects (particles, fog, SSR) read our depth — must match.
- If the 64×64 data is not heights, the "Fox swell as base" idea falls back to a matched-amplitude FFT.
- Third-party code: FFT ocean references must be MIT/BSD/Apache (record source in `reference/`), no copied assets.

### Open questions for the human

1. Order: W1 shading first (fastest visible win, low risk) → W2 → W3 (recommended), or FFT/3D waves first?
2. Wave size: Fox-like calm sea (safe for gameplay) or rougher sea with occasional clipping?
3. Rivers in this phase, or ocean first and rivers after?

### Amendment 2026-10-05 — first full build (human asleep; asked for "the most features possible, testable on waking")

Open questions answered by defaults (human can change all of them in the menu): W1 first but everything built; calm sea (wind 6.5 m/s, height 1); rivers included (human asked for RDR2 / Crimson Desert-style rivers that react to rocks and the player).

Built (all toggleable, F2 = ours / Fox, menu "Water", INI `[water]`):
1. **FFT ocean** (W2): 3 cascades 256^2 (250 / 37 / 5.5 m), JONSWAP + cosine-power spread, looping dispersion (256 s), Stockham-style radix-2 IFFT in groupshared, ping-pong (no typed UAV loads); outputs displacement + Jacobian, slopes + squared slopes (mipmapped -> LEAN variance), persistent whitecap foam.
2. **3D waves** (W3): our camera-centred polar grid (200 rings x 192 segments, 0.35 m near -> 25 km) drawn once per frame at the first Fox ocean draw, every Fox tile skipped; FFT displacement filtered by vertex spacing, faded out by `fade_end`. Uses Fox's VS cbuffers (sea level from the tile's world matrix). Off = Fox tiles with our PS.
3. **Ocean shading** (W1/W4): GGX sun with LEAN variance (aureole widens with distance), sun glitter (sparse animated micro-facets), aureole lobe, Fresnel, **SSR** against Fox's depth + a copy of the frame taken before the ocean, sky = Fox's palette blended into Fox's far fog (the sky is not in the frame yet), **refraction + Beer-Lambert absorption**, subsurface glow on crests, foam (Jacobian whitecaps + shore/contact foam on Fox's foam texture), Fox VolFog + TppTonemap + gamma kept exactly.
4. **River shading** (W7): same lighting model in Fox's display space, SSR on Fox's scene copy over Fox's cubemap, refraction + absorption tinted by Fox's per-river base colour, a third flow-scrolled normal layer, Fox's ripple texture kept, white water where rocks/banks/legs break the surface, carried by Fox's UV scroll.
5. **Caustics** (W5, changed): computed in the water shaders on what is seen through the water (ray-convergence Jacobian of the FFT slopes / river normal map, masked by Fox's cascade shadow at the bed point) instead of in the sun pass: no extra hook, and only visible through water anyway.
6. **Interaction** (W6): 64 m toroidal world-space height field (0.25 m cells) around the camera, GPU-centred from Fox's eye position; water PS mark cells where geometry breaks the surface (UAV, atomic max, early depth); damped wave equation with obstacle walls, push from moving bodies (wakes), foam around obstacles; fed back as slopes + foam into both shaders.

Offline verification: `tools/rdc_replace_test.py` replays a capture with our shader swapped in (offline fallback path: analytic waves, no scene copy / FFT) and saves PNGs. In-game behaviour is **UNVERIFIED — needs human test**.

Added later the same night: **river flow** — each river pixel turns the change of Fox's per-material UV scroll since last frame into a world velocity (uv->world from screen derivatives; per-material history in a 64-slot GPU buffer keyed by the material's constants, frame-parity double buffered) and writes it into the field; the field advects heights and foam semi-Lagrangian and bends the flow around obstacles, so foam and wakes trail downstream of rocks and Snake. GPU tests: FFT matches numpy (max rel err 3.5e-5); field stable, foam downstream 43.5 vs upstream 0 (tests/). Spectrum amplitude bug found by the FFT test (Hs 2.5 m -> 1.26 m at 6.5 m/s) fixed; whitecap threshold 0.75.

Not done: underwater camera; rain; night/NVG and cutscene checks; performance not measured.

### Amendment 2026-10-05 (2) — v2 plan after the first in-game run

In-game (log 2026-10-05 11:58, two sessions): water ready, FFT + 3D grid + scene copy run, interaction field ready, no errors. Visual feedback pending. Human asked to continue improving; references discussed: FluidFlux (shallow-water equations), FluidNinja (2D Navier-Stokes), KWS2 (FFT + dynamic flow simulation), three.js demos (height-field waves + ray-traced caustics in controlled scenes). Our v1 ocean is Crest-class; rivers are the weak part.

Order: (1) wind direction from the game [done: cVSMaterial[1].xy, spectrum rebuilt per frame]; (2) **river shallow-water simulation (W9)**; (3) underwater rendering; (4) sky reflection from a later-frame sky copy; (5) wind strength / rain after weather recon (captures needed); (6) shoreline waves, wetness. Also map `fox3dfw_water_cover_ps` (ffb6ee165c26f1ee, seen in the log): a third Fox water type.

W9 design (all GPU, world-space toroidal grid around the camera like the interaction field):
- **Bed cache**: a compute pass projects depth-buffer pixels (half res) to world positions and keeps, per cell, the highest geometry within a band around the river surface (bridges / canopy above are ignored): rocks, banks, Snake's legs. Last observation wins, unseen cells keep their value.
- **Fox surface**: the river PS writes its world height per cell (where the river mesh is), so the solver knows where water is and at what level.
- **Solver**: shallow-water equations, collocated grid, semi-Lagrangian velocity advection, height from the flux divergence (upwind depth), gravity from the free-surface gradient (Chentanez & Mueller 2010 style); dry cells = obstacles; relaxation of the level toward Fox's surface and of the velocity toward Fox's flow (UV scroll) keeps it consistent with the game.
- **Shading**: river normals scrolled by the simulated velocity (two-phase flow map), surface perturbation from the solver for standing waves and wakes, foam generated at obstacles / fast water and advected.
- Toggle + menu; GPU test (rock in a channel: flow splits, speeds up beside it, wake behind) before any in-game build.

### Amendment 2026-10-05 (3) — rivers: augment Fox's shader instead of replacing it

Human (5th river test, Fox vs ours A/B): ours is not better. Reasons found: our shader drops Fox's
authored rapids foam (second base texture t4 through mask t5, which also blends transparency /
reflection); the water body ignores shadow (bright reflection + ambient dominate); SSR with per-pixel
jitter and no temporal filter makes dots; Fox has no SSR on rivers. Process error: for water we wrote a
new shader instead of "Fox-exact copy first, then improve" (the rule used for tonemap / lighting).

Decision: rivers default to Fox's shader (river = 0). River v2 keeps Fox's PS as the source of truth:
- 3D: tessellate Fox's river meshes (triangle lists) and displace in a domain shader that interpolates
  Fox's own VS outputs, so Fox's PS runs unchanged on real geometry;
- extras as separate, switchable passes judged against Fox: water-body shadowing, riverbed caustics,
  impact foam / wakes from the rebuilt simulation, reflected caustics on nearby surfaces, wetness;
- SSR on rivers only if it can be made clean (no per-pixel jitter without a temporal filter).
Validation in the frame emulator against Fox before any in-game build.

### Amendment 2026-10-11 (4) — consolidation step 1 after the water review: nothing deprecated compiles at launch, bytecode cache

Water review (plan file `~/.claude/plans/do-a-full-analysis-replicated-gosling.md`, approved by the human): `water_prepare_locked` compiled and allocated every river generation on the first water draw, with `D3DCompile` and no cache: ~37 compiles (the near ocean shader alone 22 s with fxc), eight 512^2 textures for the shallow-water solver nobody switches on, the v1 river shaders, the v2 hull / domain shaders. Keep-old-work (ADR-0040) says keep them, not pay for them every launch.

Decision: (1) **bytecode cache** (`water_compile_entry`): the compiled blob is stored in `mgsvcs_cache\` in the game folder under a key of the source text, every `.hlsli` in `mgsvcs_shaders\` (includes resolve from there; hashed once per launch), the macros, the entry and the target; a hit skips `D3DCompile`. `[water] shader_cache = 0` compiles every launch. A rollback leaves the folder behind (harmless, not in the deploy manifest). (2) **Lazy preparation**: v1 river shading (`water_prepare_river_v1_locked`, [water] river = 1), the shallow-water solver (`water_prepare_swe_locked`, simulation = 1), the v2 hull / domain shaders (`water_prepare_tess_locked`, river_3d = 1) and river v3's opt-in domain shader (`river3_prepare_ds_locked`, river3_displacement > 0; `river3_surface_ready` no longer needs it) are compiled the first time a river draws with the switch on. (3) Every prepare stage logs `water shaders (<stage>): N compiled in X ms, M from the cache`, and the launch logs what was deferred. Behaviour with everything at its defaults is unchanged; the first river draw after switching a deprecated path on pays its compile once (logged).

Verified: builds; the log lines are the measurement (cold launch: compiled count and ms; warm launch: all from the cache). UNVERIFIED in game until the next launch's log is read. Not done yet (steps 2-3 of the review): the ocean's in-game cost and presets, one SSR helper.

### Amendment 2026-10-11 (5) — consolidation step 2: the ocean measured in game, water in the Performance list, presets

The review found the ocean had never been timed in game (offline 1.7 ms, over the 0.7 ms budget) and the menu's Performance list said "the water is not in this list yet". Decision: the river v3 timestamp profiler (`mgsvcs_river.h`) grows to eight slots and is armed by `river3_profile` or the menu's Measure; the ocean path times its per-frame compute (legs / field / spray + FFT), the 3D grid + spray draw, the scene copy and the caustics surface map at the combine; every slot keeps a smoothed ms value. The Performance menu lists the seven water lines under the lighting passes (river lines at a river, ocean lines at sea), and the ocean's 5 s log line carries `gpu ms per frame: compute, draw, copy, caustics map`. **Presets** (`[water] preset`, menu "Preset"): Performance turns off the ocean SSR, the sun glitter, the spray, the legs' interaction field, the reflection occlusion, the river's 4 cm ripple solver and its scene reflections and halves the flow sweeps; Quality turns them all on at their defaults; Custom (the default) leaves the keys as they are. No cost is claimed for either until the log / menu numbers exist (`bench_report.md` then). UNVERIFIED in game.

### Amendment 2026-10-11 (6) — consolidation step 3: one screen-space reflection march for the ocean and river v3

Three SSR implementations (ocean `TraceSsr`: screen-space steps with a thickness test, which let rays jump through legs and cliffs; river v3 `R3Ssr`: world-space steps, bisected crossing accepted only when the gap closes; the v1 river's `RvSsr`) become one: `WSsrTrace` in `water_common.hlsli` is river v3's march. It fetches the raw scene colour itself, with the ocean's optional roughness blur (five taps) and its "still behind something solid at the end" fallback (what is in front, returned with a negative weight; the ocean dims it and keeps the old 0.8 x 0.6, the river treats it as a miss as before); the callers only decode (river: Fox's cubic, ocean: gamma + tonemap inverse). Why the fetch lives in the helper: fxc raises X4000 ("potentially uninitialized", under `/WX` an error) for a texture fetch in the caller at a uv the helper returned, whatever the helper's shape (out parameters, inout, struct, packed float4, no `break`, no texture parameter: fourteen variants tried); a fetch inside the helper compiles clean. The v1 river keeps its own copy (deprecated, lazily compiled, untouched).

Verified: fxc `/WX` on the three shaders (the near ocean PS now compiles in 5 s instead of 22 s); river v3 bit-identical in the emulator (SSR debug view on both captures and the full v3 frame: 0 pixels differ); ocean preview (`tests/run_water_preview.bat`, synthetic strut): 0.22-0.28 % of the pixels change in the two frames where SSR runs, max 90 / 255, the other four frames identical. UNVERIFIED in game (Mother Base: the struts and the platform in the sea).

---


### Amendment 2026-10-12 (7) — caustics in step with river v3 and our lighting

Human 2026-10-12: the caustics "do not look good, either the movement or the way they are reflected"; asked whether it is a lighting or a water problem. Review (code): mostly water. The caustic surface map (`water_surface_cs.hlsl`) was built from the old river path (Fox's straight authored flow, the v2 procedural waves), so the light net on the bed ignored river v3's solved flow (which bends round rocks), its waves, wakes and 4 cm ripples, and renewed on its own 1.6 s cycle with its own in-place shimmer while the visible ripples renew every 2 s: the bed light pulsed out of step with the surface. The reflected light (rocks, bridges, Snake's legs) used Fox's sun colour, Fox's single shadow tap and a 3 x boost of its net. The lighting coupling was only the sun light the under-water term multiplies (our sun pass's split, already in step). Decision, four switches (`[water]`, menu Water > Caustics; flags on top of g_w13.x = 1, so readers that test > 0.5 are unchanged): `caustics_river_sync` (bit 2: v3's solved flow in the map, the same 2 s two-phase cycle and phase, the net's in-place evolution x 0.3), `caustics_river_waves` (bit 4: v3 waves + wakes instead of the v2 procedural waves in the map, v3's fine ripples' curvature added under water within 9 m), `caustics_reflect_sync` (bit 8: reflected light uses the sun pass's own shadow filter and settings at PS b9, the atmosphere's sun colour (transmittance LUT at t24, the sun pass's maths), and the atmosphere's diffuse-sky fade (g_sunP3.x) on shadows and on both caustics' contrast), `caustics_reflect_boost` (bit 16: keep the old 3 x net; default off). River inputs come only while v3 drew within the last second (`river3_caustic_inputs`); the combine's extra bindings (b9, t24, t25) are set and restored around the combine draw (`water_caustics_bind_extra`). The reflection march now only finds the water point; the light is computed once after it (inside the loop the shadow filter took the combine's compile from 5.5 s to 14.5 s; now 6.4 s).

Verified offline (`river_africa_walking_combine`, EMU_COMBINE with the flow map, `EMU_CA_FLAGS`): all switches off = byte-identical to the previous caustics; caustics on vs off 6.5 k pixels; sync 7.1 k pixels changed, + river waves / wakes 7.2 k, the reflected net without the boost 281 pixels (the visible change is the net on Snake's legs); the lighting sync has no atmosphere or shadowed water point offline, so its colour / fade / filter parts are untested. Motion (the point of the change) only shows in game. Not verified in game.

### Amendment 2026-10-16 (8) — the sea's reflection through the shared chain

The sea's reflection (SSR, voxel world, sky with the real sky map, reflection occlusion) now runs through `water_reflect.hlsli`, the helper the rivers share (ADR-0037 amendment 24). No change in the image (preview pixel-identical); new debug view 10 "Reflection chain" (red SSR, green voxel world, blue real sky, grey Fox's palette or a blocked ray). `TraceSsr` is gone (its body is the chain's first link); `SkyRadiance` reports how much of the sky is the real one.

## ADR-0030 — Phase 6 plan: realistic sky, atmosphere and clouds within Fox's art direction

**Status:** proposed (human approval pending)  
**Date:** 2026-10-04  
**Phase:** 6

### Goal

As realistic as possible while keeping MGSV's look. Fox's own stated aim was photorealism (GDC 2013, "Photorealism Through the Eyes of a FOX"), so realism and the original vision mostly agree; the risk is mood and palette.

### What Fox already does (evidence)

- Sky: approximate Mie + Rayleigh, sun from an earth model; **sunset red boosted by hand, night brighter than reality**; ~5000 stars (mag ≤ 6) from a star chart (CGWorld 2015, `reference/prior_art/cgworld_2015.md`). Bruneton-style precompute shaders `Sky_*` (transmittance, irradiance, single + multiple inscatter) **VERIFIED** dumped.
- Extra High: a **simple raymarched cloud layer** (CGWorld). Cloud **shadows** exist (`g_CloudTexture` in the sun pass, **VERIFIED**).
- The sky is drawn **after** the lighting combine, on far-depth pixels, into the 8-bit buffer (**VERIFIED** human observation); it clips to white near the sun.
- Volumetric fog atlas (128 slices) feeds the combine (**VERIFIED**).

### Guardrails (Kojima vision)

1. Drive everything from Fox's live values (sun colour/direction, fog, cloud coverage, time of day, weather). No fixed presets of ours.
2. Keep the hand-made choices: boosted sunset red, bright nights, heavy haze/dust, per-region FILTERLUT grade last.
3. Copy first (vanilla-identical, hotkey A/B), then improve, as in Phases 4–5.
4. Check cutscenes and every weather state (clear, cloudy, rain, sandstorm, fog) and time (dawn, noon, dusk, night) at each gate.
5. No external copyrighted assets: noise is generated at startup; stars stay Fox's.

### Steps (each gated)

| Step | Work | Gate |
|---|---|---|
| 6.0 Recon | Logging session(s): sky draw(s) after the combine, cloud layer pass, sun disk/moon/stars, VolFog fill pass, which cbuffers carry time of day / weather / cloud coverage. Capture dawn, noon, dusk, night, cloudy, sandstorm. | FINDINGS sky table with hashes, inputs, outputs |
| 6.1 Sky copy | Our copy of the sky PS (redirect or replacement), identical to Fox | F-key A/B identical |
| 6.2 Sky highlights | Give the sky the same tonemap shoulder as the scene (Fox TppTonemap params, ADR-0025) instead of hard clipping, so the sun area keeps its gradient; alpha = scene luminance encoding for bloom/exposure | No white blob near the sun; dusk/night colour unchanged |
| 6.3 Atmosphere quality | Reuse Fox's own scattering tables (higher precision / resolution if needed) for sky and aerial perspective; sun disk limb darkening; keep Fox's sunset boost and night level | Sky and distant haze match each other at all times of day |
| 6.4 Volumetric clouds | Upgrade Fox's simple cloud layer: raymarched (Nubis-style), startup-generated Perlin-Worley noise, coverage from Fox's weather/cloud data so clouds sit where Fox's cloud shadows fall; quarter res + temporal reprojection (a distant layer reprojects from camera rotation alone, which our decoded matrices give); depth-correct compositing with Fox's fog | ≤ 2 ms, no popping through terrain, stable across weather/time |
| 6.5 Light shafts | God rays from sun using depth + cloud transmittance (screen-space first; froxel injection into Fox's VolFog if recon shows it is reachable) | Shafts only where geometry/clouds occlude the sun; no streaks at night |
| 6.6 Phase gate | All weathers × times × cutscenes, budget measured (uncapped FPS) | AGENTS §8 Phase 6 gate |

### Open questions for the human

- Clouds: upgrade Fox's layer in place, or add ours above and fade Fox's out?
- Order: sky highlights → clouds → shafts (recommended) or clouds first?

### Amendment 2026-10-13 — 6.4 clouds: our own volumetric layer (atmosphere stage 5), RDR2 look

**Human (2026-10-13):** "RDR2 look, start C0 recon and the offline preview now." Clouds become stage 5 of the atmosphere system (one weather/air state drives sun, shadows, sky, fog, clouds; memory `project-atmosphere`).

**What we replace (C0, FINDINGS "Clouds"):** Fox's `generativeClouds` is a 4-step march of 3D noise faked from slices of a 2D 512² texture, on a 2 km × 500 m dome around the camera; `constant_sky` is a painted 2048² texture (loaded from disk) on a 3.8 km dome plus a horizon band. Neither has real height, neither is lit by our sky model, and Fox's cloud-shadow texture in the sun pass is a 1×1 white texture in all 7 captures (clear, overcast, rain, twilight, night): Fox draws no cloud shadows.

**Decision (answers the open question):** add ours and fade Fox's out (Fox's draws stay as a deprecated option, per the keep-old-work rule), not an in-place upgrade: Fox's layer has no 3D data to upgrade.

**Model** (`src/shaders/common/cloud_common.hlsli`, `custom/cloud_noise_cs.hlsl`, `custom/cloud_march_cs.hlsl`; written from Schneider 2015/2017 (Nubis), Wrenninge 2013 / Hillaire 2016, no code copied):
- Noise generated at start-up: base 128³ (Perlin-Worley + Worley fbm, stretched to 0..1 after measuring), detail 32³, a 512² weather map (regional coverage / type / wetness / cirrus variation around 0.5, so a weather change only moves thresholds, no map rebuild).
- Shape: the weather map sets *how cloudy a region is*; single clouds come from the 3D noise; coverage is the noise threshold and the threshold rises with height (each puff rounds into a dome); flat bases; type sets thickness (stratus 0.5 km, cumulus 1.6 km, cumulonimbus to the layer top). Rejected along the way (preview): drawing single clouds into the 2D map (extruded walls / spires), multiplying the height profile before the threshold (cones).
- Light: sun through the sky model's transmittance LUT (sunset colour for free) and the earth's shadow; three scattering octaves (a = b = c = 0.5) with a two-lobe phase (g 0.8 / −0.3); a two-stream diffuse floor 1 / (1 + 0.15 τ) (without it rain decks render blue); powder darkening away from the sun; sky light from the sky view LUT (top) and the ground (bottom); rain darkens (albedo, ambient). Air in front of the clouds from the sky model; under an overcast that air turns grey.
- Cirrus: a single-scattering sheet at 9 km from the same noise.
- Fox weather ids → cloud weather (`tests/cloud_preview.cpp` kWx): clear 0.32 cover cumulus + cirrus, cloudy 0.62 towering, rain 0.97 low dark deck, sandstorm 0.35, fog 0.75 low stratus. Starting values, to be tuned in game.

**C1 result (offline, `tests\run_cloud_preview.bat` → `captures/results/clouds/`):** cumulus fields, silver linings toward the sun, orange-lit sunset cumulus, dark grey rain deck, cloud shadows on the ground. Full-resolution march 8-17 ms at 1280×720 on the RTX 4060 laptop, white-noise grain without averaging (the preview averages 8 frames): the in-game path cannot be a full-resolution per-pixel march.

**Next (C2, in game), open for the human:** how to make it affordable without the smear the human dislikes: (a) a world-space sky panorama refreshed a slice per frame (no smear when turning; blurrier near clouds; parallax lag when flying), or (b) quarter-resolution march + reprojection by the clouds' own depth (sharper; the usual game approach, Nubis / RDR2). Composite on far pixels in place of Fox's `generativeClouds` / `constant_sky`, with the sky draw's own tone curve. Then C3 cloud shadows from the same field (sun pass `g_CloudTexture` slot / our sun copy, the fog pass), C4 sky light and reflections.

**C2 (human 2026-10-13: "b, go ahead with the in-game version"), built + deployed 2026-10-13, UNVERIFIED — needs human test.** `src/plugin/mgsvcs_clouds.h` + `cloud_march_cs.hlsl` passes 0-3 (`CLOUD_GAME`):
- At Fox's sky draw (our `sky_dome_ps.hlsl` copy is bound whenever clouds are on, also with the visible-sky blend at 0, where it is Fox-exact): ambient → march one pixel of every 2×2 block of a half-resolution image (rotating over 4 frames) → rebuild the image (last frame's, reprojected through the distance to the cloud base, × (1 − 0.35) + this frame's sample; unmarched pixels drift 6 %/frame toward the quarter image) → store the camera. Camera from that draw's cPSScene on the GPU (rows 8..10 view axes, 20 eye, 21 inverse projection; view +x points left, Fox's negative x scale), sun / moon from the atmosphere state, weather from `g_atmo` (per-weather table, blended).
- The sky copy composites the image (t5) before Fox's tint, height fog, tone curve and sRGB, in Fox's units via the same three-direction match as the model sky (× sun intensity), and writes the cloud opacity to alpha. Fox's `constant_sky` / `generativeClouds` draws are skipped while ours drew within 250 ms ("Game's clouds too" keeps them); Fox's stars get blend INV_DEST_ALPHA (× cloud transmittance).
- Offline check of the game path (`tests\run_cloud_preview.bat temporal`: Fox-style camera rows, 24 frames turning 1.5°/frame): matches the full-resolution reference, mean |Δ| 1.1/255, no misregistration or smear; softer fine detail (half resolution).
- Menu "Volumetric clouds" (off by default, per the one-layer-at-a-time rule), INI `[clouds]`. Needs the physical sky model (atmo pass) running. Cost not measured in game; the march is ~1/4 of the preview's full-resolution cost at the game's half resolution.

---

## ADR-0029 — Screen-space indirect light: visibility bitmask (SSILVB) in our combine copy

**Status:** accepted  
**Date:** 2026-10-04  
**Phase:** 5

### Context

Shaded areas look flat (no bounce). Options: hemisphere sampling (leaky/noisy), stochastic ray-marched SSGI (needs temporal accumulation → motion vectors we lack), horizon-based GI (dark halos behind thin objects, MGSV foliage everywhere), visibility bitmask (horizon walk with sector bitmask and constant thickness; low noise without temporal). Human chose the visibility bitmask.

### Decision

- Algorithm: SSILVB, adapted from SSRT3 (MIT, `reference/ssilvb/`). Half resolution compute, 4 slice rotations x 12 steps, no probe/sky fallback (Fox's own ambient stays), no temporal.
- Inputs, all this frame: depth, Fox diffuse light x albedo (combine t9/t8), G-buffer normal captured from the sun pass (t0). View space built in SSRT3's convention (x/y along screen uv); Fox's normals rotated 180° about z to match (Fox's reconstruction axes point against uv: negative P00 / pp.x, clip y up).
- Depth-aware 5x5 blur (half res), edge-aware 4-tap upsample in our combine copy: `AO * (spec + (diff + gi * intensity) * albedo)`.
- Hotkey **F3**: on → indirect-only view (SMAA's last pass, untinted) → off. Requires our combine copy (F11 "ours").

### Consequences

Cost: two half-res compute passes (≈ 1280×720 at 2560×1440). Risk: double counting with Fox's baked/probe ambient → `intensity` setting. Normal-space convention is reasoned, not yet seen: the indirect-only view is the check (bounce must appear on surfaces facing lit ones).


### Amendment 2026-10-04 — live settings, menu, AO only on indirect light

- All GI settings (strength, radius, thickness, spacing, steps, directions, backface) moved from compile-time macros to a per-frame constant buffer (b12, CS + combine PS), so the in-game menu (ADR-0028) tunes them live; Save writes `[gi]`, deploy keeps them (`MENU_SAVED_KEYS`).
- Human asked to apply our occlusion to Fox's ambient pass. Not done as asked: the combine already multiplies **all** diffuse light (ambient included) by AO, so it would double-darken ambient. The real flaw is the reverse: Fox's AO also darkens **direct sun** (physically wrong; SSRT3's "direct lighting AO" defaults to 0). Done instead: `ao_indirect_only` (default 1). The combine takes the sun out of Fox's diffuse buffer using the contact-shadow redirect's sun-only temporary × (1 − applied darkness), then `AO * spec + (sun + AO * (diff - sun + gi)) * albedo`. Without a fresh sun temporary (contact shadows off) the sun term is 0 → Fox's maths. Specular keeps Fox's AO (sky reflection must stay occluded). Finding Fox's ambient pass is not needed for this and stays open.

### Amendment 2026-10-04 (2) — Community Shaders-style package: bitmask AO, AO on indirect only, multi-bounce

Human compared with Community Shaders' SSGI (ProfJack; XeGTAO + visibility bitmask; source read): its visible impact is mostly **AO from the same pass applied to ambient**, plus multi-bounce (previous-frame radiance) and temporal denoise. Built:
1. `ssilvb_cs` alpha = occluded fraction from the bitmask (blur/upsample now take depth from the depth buffer). Combine `ao_source`: 0 GTAO/Fox input, 1 bitmask (`pow(1 - occ, ao_strength)`), 2 both (default).
2. `ao_indirect_only` default 1 again: AO darkens ambient + lamps (+ sun only without the contact-shadow sun split); bounce is not AO'd (already visibility-weighted): `aoUse * spec + (sun + aoUse * (diff - sun) + gi) * albedo`. "On" = whole package.
3. Multi-bounce: gather adds last frame's blurred bounce (same pixel, no reprojection) × `multibounce / intensity` (gain < 1, no runaway). GI targets cleared on creation.
Views: F3 on → bounce → AO → normal check → off. Temporal denoise and specular GI not done (no motion vectors / scope).

### Amendment 2026-10-04 (3) — ambient level

Human asked whether to reduce/remove ambient. Not removed: screen-space GI cannot provide sky light or off-screen bounce; without Fox's ambient, shade goes black and flickers with camera turns (Community Shaders also keeps the game's ambient). Added `ambient_level` (0..2, default 1): scales the non-sun diffuse (ambient + lamps) in the `ao_indirect_only` path, only on pixels where the redirected sun pass drew (sun split known), to offset double counting with Fox's baked probe bounce. Lamps are scaled too (not separated; would need a point/spot redirect).
---

## ADR-0028 — In-game ImGui menu drawn after Fox's final blit (no Present)

**Status:** accepted (in-game **VERIFIED** human 2026-10-04; corner HUD of ADR-0018 now default off)  
**Date:** 2026-10-04  
**Phase:** 9 work pulled forward (human 2026-10-04: "now, steps 1–3"); supersedes ADR-0020 point 2

### Context

Human wants a Community Shaders / ReShade-style menu: per-feature on/off, sliders, short explanation. Those draw ImGui in `Present`; with IHHook even a no-op Present hook crashes (ADR-0007/0008). IHHook's ImGui menu is Infinite Heaven's and has no plugin API (its loader only `LoadLibrary`s `plugins/`). We already run our own GPU work at the end of the frame without Present: the HUD swaps the final blit PS `4ec0a8a72d2b4f2c` (ADR-0018), DLAA runs NGX after FXAA.

### Decision

1. **Dear ImGui 1.92.9** (MIT), pinned by `tools/fetch_imgui.py` into gitignored `third_party/imgui`. Vendored files unmodified; `mgsvcs_imgui_dx11.cpp` compiles the DX11 backend and adds a setter for its device context.
2. **Draw point:** in our `Draw`/`DrawIndexed` hooks, right after the game's draw with the blit PS bound, render ImGui on **that** (deferred) context into the bound swapchain RTV. Backend saves/restores state. Zero work while hidden.
3. **Input:** subclass the game window (largest visible top-level window of the process). While open: feed ImGui, swallow mouse/keyboard/`WM_INPUT` (DefWindowProc for `WM_INPUT`). ImGui draws its own cursor; keyboard navigation on. HYPOTHESIS: the game reads input through window messages; if not, the game still reacts while the menu is open.
4. **Content (step 3):** one section per feature with explanation; live on/off = the same variables as F4–F11. AO strength/radius recompile on slider release (old shader object leaked on purpose: another render thread may be binding it). Other sliders are marked *(restart)*. **Save** writes values into `mgsvcs.ini` in place.
5. `[menu] enable = 1`, `hotkey = Insert`. `enable = 0` removes every menu path.

### Risks

Deferred-context ImGui draw is new for us (HYPOTHESIS: fine, the backend only uses calls legal on deferred contexts). Window subclass chains with IHHook's. If the blit draw goes through a call we do not hook (e.g. `DrawInstanced`), the menu never appears. Offline only. Rollback: `[menu] enable = 0` or `deploy.py --rollback`.

---

## ADR-0027 — Phase 5 hooks the sun pass: vanilla-exact copy first, then contact shadows

**Status:** accepted  
**Date:** 2026-10-04  
**Phase:** 5

### Context

Recon (FINDINGS, Lighting): the sun is one fullscreen PS per frame (`SunLight_DL_CS_ES_ps` / `SunLight_DL_CS_ps`, shadow code identical) that computes the cascaded shadow factor `outShadow` and writes sun-only diffuse + sun specular (+ sky reflection in ES). Contact shadows must darken **sun light only**, and later specular work (specular occlusion, GGX) also lives here. Post-multiplying the light buffers after the sun draw would need the draw order / blend state (unknown) and would also hit sky reflection.

### Decision

Same pattern as the combine (ADR-0025): one HLSL reimplementing both variants (macro `ES`), swapped at create time by hash, bind-time A/B on a hotkey. Gate: identical to Fox. Then contact shadows: a short screen-space ray march in depth from each pixel toward `cPSLight[0]` (sun direction, view space **HYPOTHESIS** until a debug view confirms), multiplied into `outShadow` before `outShadowRate`, with INI length/thickness/strength. Bend Studio's SSS (Apache-2.0) is the reference for the march; first version is a simple per-pixel PS march, not their wave-optimised CS.

### Consequences

Largest port so far (~540 instructions); a mistake shows as wrong sun lighting, so the A/B gate is essential. Point/spot lights unchanged.


### Amendment 2026-10-04 — redirect instead of port

Re-reading the sun PS: o0 is sun-only diffuse, and Fox already scales the sky-reflection part of o1 by the sun shadow. So we do **not** port the 540-instruction shader. At the sun draw (Draw or DrawIndexed hook, PS = either sun hash) we (1) draw Fox's sun PS unchanged into two temporaries (same size/RTV formats, cleared, blend off), then (2) draw `contact_shadows_ps.hlsl` with Fox's VS, blend and depth-stencil state into Fox's two light buffers: temporaries × contact shadow. Fox's code stays the source of truth (exact by construction, both variants covered). Cost: one extra fullscreen pass, two clears, two full-res temporaries. First redirect logs the sun draw's call type, blend and depth-stencil state (evidence). Hotkey **F4**. A real port stays the route for later specular work (GGX, specular occlusion).

### Amendment 2026-10-04 (2) — Bend Studio SSS replaces our march

Human asked to drop our march and use Bend's (permission to download given; Apache-2.0 confirmed in the file headers, `reference/bend_sss/`). Bend needs the sun projected like a vertex (`proj × (L, 0)`) and works in non-linear depth, so the dispatch list is built **on the GPU** by a 1-thread port of `BuildDispatchList` (`bend_setup_cs.hlsl`, verified against the CPU original: 200,000 random light positions, 0 mismatches, `tests/bend_dispatch_test.cpp`), then up to 8 `DispatchIndirect` of Bend's CS (adapted for SM5) write an R8 mask. The redirect composite multiplies Fox's sun by the mask. Space mismatch between Fox's light and projection would break Bend the same way, so the same build ships an axis diagnostic and an INI `light_axis` sign fix. F4 cycles ours → mask → axis diagnostic → Fox.
---

## ADR-0026 — Phase 4.4 ships SMAA 1x in place of Fox FXAA (DLAA paused)

**Status:** accepted  
**Date:** 2026-10-04  
**Phase:** 4

### Context

DLAA paused (ADR-0024 amendment): without trustworthy sub-pixel object motion, Snake jitters/smears. AGENTS §4.4 fallback is a spatial AA (SMAA/CMAA2). Fox FXAA `b728ad3ba40157d9` is a single fullscreen `Draw(3)` (often on a deferred context), reads t0 (scene BGRA8, display-encoded) and writes rt0 with alpha = 0 (**VERIFIED** disassembly + DLAA observe).

### Decision

SMAA 1x, reference implementation (iryoku/smaa, MIT, downloaded with consent, `reference/smaa/`), preset High, luma edge detection, no predication, no stencil early-out. At Fox's FXAA draw (existing Draw hook) we run three passes with Fox's VS still bound: edges → RG8, blend weights → RGBA8 (AreaTex/SearchTex immutable), neighbourhood blend → FXAA's own rt0 (alpha 0). State we touch (PS t0–t2, s0–s1, b13, blend state, RT/DSV, PS) is saved and restored. `[smaa] enable`, hotkey **F5** (SMAA vs Fox FXAA live), `debug` view.

CMAA2 rejected for now: compute + UAV plumbing for similar quality.

### Consequences

- Edges are found and blended in Fox's display encoding (as FXAA does), not linear light. **HYPOTHESIS:** slightly darker blended edges than ideal; acceptable for a first build.
- If the human turns Fox AA off in the game menu, FXAA does not run and neither does SMAA.
- Cost: three fullscreen passes at native res (budget check pending, AGENTS §11).

---

## ADR-0025 — Tonemap: replace the live combine with a vanilla-exact copy, then edit the shoulder

**Status:** accepted  
**Date:** 2026-10-04  
**Phase:** 4

### Context

Combine census (5 s bind counts): free roam binds **only** `b94d5406d4afc98b` = `DR_VolFog_TppTonemap_ps` once per frame; `9ce87aebefc479b5` and `d7138b85de8a18b7` appear briefly (**VERIFIED** `mgsvcs_core.log`). Its disassembly is 139 instructions: `AO·(spec + diffuse·albedo)`, VolFog atlas, alpha = `sqrt(L709/32)`, then TppTonemap per channel with params `cPSMaterial[0].xyz` (a, T, b). The curve parameters are live cbuffer values we do not know yet.

AGENTS §4.3 options: A edit the curve in the combine (preferred), B undo/redo after it, C 16-bit buffers.

### Decision

Option **A**, in two steps, same pattern as the grade (ADR-0022/0023):

1. Replace `b94d5406d4afc98b` at create time with our HLSL (same maths, same bindings, same output incl. alpha). Bind-time swap on **F11** (`[tonemap] probe`). Gate: F11 A/B shows no difference with `hue = 0`, `debug = 0`.
2. Tonemap options on top, all reading Fox's own (a, T, b) so mid-tones and the grade LUT stay valid:
   - `hue` (0..1): blend to a hue-preserving shoulder (curve on max channel, rgb scaled by one factor).
   - `debug`: magenta = pixel on the shoulder, cyan = channel ≥ 0.99. Shows how much of the frame the curve actually touches and whether the white sky comes from this pass at all (**HYPOTHESIS**: the sky is drawn by a later sky pass, not by the combine).

Only `b94d…` is replaced; other permutations (interiors, rain) stay Fox until the census shows them in use.

### Consequences

Any later curve change is one shader edit. If `debug` shows the sky is not from this pass, sky clipping is a separate item (sky shader), not a tonemap change.


### Amendment 2026-10-04 — measured curve, no curve change shipped yet

Debug readout: T ≈ 0.60, T + b ≈ 1.05, a·b² ≈ 1.0 (FINDINGS). Daylight frames sit almost entirely in the linear part and the sky is drawn after the combine, so reshaping the shoulder has little visible effect. The copy stays (verified identical, `hue = 0`) as the hook for later work (`hue`, exposure, Phase 5 lighting edits). Sky clipping moves to the sky pass (Phase 6).
---

## ADR-0024 — Phase 4.4 targets DLAA by porting the DLAA subset of Nexus 2615

**Status:** accepted (human yes 2026-10-03: "DLAA next")  
**Date:** 2026-10-03  
**Phase:** 4

### Context

ADR-0011 chose SMAA because no velocity or jitter was seen. The Nexus 2615 developer package (0BSD original code, notes `reference/prior_art/mgsv_dlss_2615.md`) uses a Fox velocity pass `6c3754e98c3381c0` that only runs with Motion Blur on, an FXAA insertion point `b728ad3ba40157d9`, and its own Halton jitter in a shadow copy of `cPSScene`. All three hashes are **VERIFIED created** on our exe (FINDINGS, 2026-10-03). Human GPU: RTX 4060 Laptop (DLSS capable). Our plugin hooks only `PSSetShader` (vtable slot patch); DLAA needs draw-after, command-list and constant-buffer hooks plus NGX.

### Decision

1. Phase 4.4 target = **DLAA (native resolution)**. No SR, frame generation or neural pass (needs exe RVA hooks / unclear licenses). SMAA remains the fallback for non-RTX GPUs or if this ADR fails.
2. **Port** from the 0BSD source into `mgsvcs_core`, rewritten to our style, in toggleable steps: (a) observe velocity pass + FXAA binds, (b) velocity debug view, (c) dump `cPSScene`, (d) jitter (shadow cb2), (e) motion build compute pass, (f) NGX DLAA evaluate after FXAA. Each step: INI toggle, offline validation, human check.
3. NVIDIA SDK + runtime DLL fetched by the user from NVIDIA/DLSS (pinned commit) under NVIDIA terms; never committed. MinHook only if vtable patching proves insufficient.
4. Do not run both mods at once (both hook the same context methods).

**Amendment 2026-10-03 (human "A go"):** order changed to (f-lite) DLAA with Fox's 8-bit rt0 motion, no jitter → (d) jitter → (e) float camera motion, so the risky NGX/command-list part is proven first. SDK fetched by `tools/fetch_dlss_sdk.py` (pinned NVIDIA/DLSS commit, SHA-256 checked) into gitignored `third_party/`; runtime `nvngx_dlss.dll` 310.9.1.0 (NVIDIA-signed) copied locally from the Nexus 2615 package. Bridge ported to `src/plugin/mgsvcs_bridge.h` (0BSD). Plugin now builds with `/EHsc /MD`.

**Amendment 2026-10-04 (two load hangs):** jitter v1 patched every main-camera cPSScene upload and was active from game start; float velocity v1 recreated textures at boot (also hit an unrelated 640x360 RT). Both hangs happened with changes active during startup/loading. The Nexus 2615 design avoids exactly this: (a) jitter is a **per-draw private copy** of b2, only for vertex shaders proven to project with cb2 rows 0–7 (and reconstruct PS, row 28 shifted), only into the main depth at full viewport, never the velocity pass; (b) nothing invasive until DLSS is proven live ("StartAfterMenu", `preciseMotionReady`); (c) 8-bit object velocity kept. Decision: jitter v2 ports (a)+(b) (classifier from `scene_shader.hpp`, 0BSD) with a DLAA heartbeat (< 300 ms since last evaluation); float velocity becomes opt-in (`float_velocity = 0`) and is tested alone later. Frame boundary = velocity draw (no Present hook, ADR-0008).

### Consequences

Requires Motion Blur On and Post Processing High+; we must neutralise Fox motion blur's visual effect if unwanted (**HYPOTHESIS**: can skip its composite). Deferred-context NGX evaluation needs the command-list cut technique (`command_bridge.hpp`) — the riskiest step. Grade v1 feedback is still open; finish it first or in parallel only on separate toggles.


### Amendment 2026-10-04 — DLAA paused

Human: Snake still jitters/smears after jitter v2 + float object velocity ("still same issue"); asked to pause DLAA and ship another AA so Phase 4 can close. All `[dlaa]` switches default to 0 (no NGX, no jitter, no float velocity textures, no observe hooks doing work). Code and findings stay; resume needs float object velocity from Fox's t3 writers (parked item). Phase 4.4 continues with a spatial AA (ADR-0026).
---

## ADR-0023 — Grade v1 on the matched pass; tonemap waits for combine asm

**Status:** accepted  
**Date:** 2026-10-03  
**Phase:** 4

### Context

Our `47d41359f6b415ce` copy is **VERIFIED** identical to Fox. Its input is already 8-bit and clipped (bright sky 255/255/255 in human A/B), so a new tonemap here cannot recover highlights (AGENTS §4.3 option B). Real tonemapping is option A: edit the curve in lighting combine `b94d5406d4afc98b`, which we have not read.

### Decision

1. Grade v1 = INI `contrast` / `saturation` (1.0 = vanilla; shipped 1.05 / 1.10) + triangular dither (±1/255) before the 8-bit write. Alpha stays Rec.601 luma, computed before dither.
2. Same build dumps disassembly (`dump_asm`) for the combine and any PS whose debug name contains "tonemap". Tonemap route (A vs C) is decided from that evidence in a later ADR.
3. HDR display output is out of scope (swapchain changes; Present is off-limits with IHHook, ADR-0007/0008).

### Consequences

Dither only removes banding created at this step; banding already baked into the 8-bit input remains (**HYPOTHESIS**: most visible sky banding is upstream).

---

## ADR-0022 — Grade starts with a skip-LUT probe, not a new tonemap

**Status:** accepted (skip-LUT + HUD **VERIFIED**; keep-bloom mix coded, **UNVERIFIED**)  
**Date:** 2026-10-03  
**Phase:** 4

### Context

Bloom quality is parked (ADR-0021). Next Tier 1 item is tonemap/grading. Lighting combine 13288 already writes **LDR** 2146 (**LIKELY** tonemap inside). Grade `47d41359f6b415ce` (EID 15553) then reads `inImage` 2149 + `inColorLUT` 1578 + `inBloom` 2345. We do not have a decompile. A second tonemap on 8-bit colour would be a guess on top of Fox’s curve.

### Decision

1. First probe: bind-time swap on `47d41359f6b415ce` that **copies `inImage` only** (skip LUT and bloom mix). `[grade] probe=1`, **F10**. **VERIFIED:** `GRADE ON` = clipped white sky; `GRADE OFF` = Fox sun/haze. HUD label **VERIFIED**.
2. **VERIFIED:** skip LUT + add `inBloom` → arm glow returns; sky still clipped. Additive bloom mix is **LIKELY**.
3. Next probe: sample Fox FILTERLUT (16³ strip) + add `inBloom`. F10 should nearly match vanilla.
4. Do not replace FILTERLUT pack `2cd8477fb4cf8914` or the 16×16×16 volume.
4. Do not hook Present. Quality curve comes after this A/B.
5. Bloom stays vanilla (`[bloom] enable=0`).

### Risks

Wrong `inImage` slot = black or garbage. Skipping bloom mix also kills the sun orbs (expected for this probe). Offline only. Rollback: F10 or `probe=0`.

---

## ADR-0021 — Quality bloom parked

**Status:** accepted (parked)  
**Date:** 2026-10-03  
**Phase:** 4 (shelved; resume later)

### Context

Human: convolution-only bloom “doesn’t look good”; postpone. Prior A/B: luma cutoff = sky disc (veiling glare); local-peak extract = Fox hexagonal orbs and grass glow gone. Extract is LDR 8-bit; we never beat Fox’s own downsample. Chain and kill probe stay documented (ADR-0016/0017/0019).

### Decision

1. **Stop** quality bloom. `[bloom] enable=0`. Vanilla extract + blur + grade mix stay.
2. Keep the hashes, F9 kill (`probe=1`), and separable HLSL in tree for a later resume.
3. Do not start FFT bloom (still parked in ADR-0019).
4. Next Phase 4 item: grade/tonemap (ADR-0022).

### Risks

A later resume still cannot replace extract until it is decompiled. Offline only.

---

## ADR-0020 — Community Shaders–style menu is Phase 9, not a Present overlay

**Status:** superseded by ADR-0028 (menu built now, drawn at the final blit; still no Present)  
**Date:** 2026-10-03  
**Phase:** 9 (later); Phase 4 stays INI + hotkeys + corner HUD

### Context

Human asked for a menu like Skyrim Community Shaders: per-effect on/off, sliders, short descriptions. That *is* the right UX for a modular package named MGSV-CS.

Community Shaders can do it because **it owns** `IDXGISwapChain::Present` and draws ImGui there. We cannot: with IHHook installed, even a no-op Present hook **crashes** (ADR-0007/0008). IHHook already has its own ImGui. Our corner text is a blit-shader HUD, not a real menu (ADR-0018).

### Decision

1. **Should we?** Yes, as the shipping UI (Phase 9). Not before Tier 1 effects exist to put in it.
2. **Can we clone CS now?** No. Do not hook Present. Do not fight IHHook’s overlay.
3. **Until then:** `mgsvcs.ini` + F8/F9 + corner ON/OFF. Descriptions stay in the INI comments (and later a settings README). Optional later: live-reload INI on a key, or a Win32 window that is *not* D3D Present, or an IHHook ImGui tab **if** their ASI API allows it (untested).
4. Sliders that change shader macros still need a recompile or a constant buffer. A menu without a CB/reload path would only flip enable bits.

### Risks

Building ImGui “anyway” on Present will crash. A second overlay stack on IHHook can crash too. Offline only.

---

## ADR-0018 — Status HUD is a blit-shader overlay, not Present

**Status:** accepted (in-game **VERIFIED** 2026-10-03: corner AO/BLOOM ON|OFF)  
**Date:** 2026-10-03  
**Phase:** 4

### Context

Human asked for corner text showing which features are ON/OFF. Present overlays and even a no-op Present hook **crash** with IHHook (ADR-0007/0008). IHHook already owns Present/ImGui.

The last write to the swapchain is fullscreen blit EID 15989, PS `4ec0a8a72d2b4f2c` (`inImage` 2146 → 2523). That is a Fox pixel shader we can swap like AO.

### Decision

1. Do **not** hook Present. Draw tiny `AO ON|OFF` / `BLOOM ON|OFF` text inside a replacement of the blit PS.
2. `[core] status_hud=1`. Bind-time pick among four compiled variants (AO×BLOOM). F8/F9 update the next frame.
3. Same deploy as the bloom extract kill. Rollback: `status_hud=0`.

### Risks

Wrong blit slot = black screen. Offline only. HUD sits on top of the final picture, including the pistol widget.

---

## ADR-0019 — Convolution bloom is separable Gaussian in Fox’s ping-pong, not FFT

**Status:** accepted (superseded for quality by ADR-0021; convolution-only **UNVERIFIED**, not shipping)  
**Date:** 2026-10-03  
**Phase:** 4

### Context

Human asked for convolution bloom. Unreal-style **FFT / spectral** convolution needs extra full-size buffers and a compute pass we do not own. Fox already has a 480×270 ping-pong (14512 / 14527) after the extract. A separable 1D Gaussian is still a convolution (smear with a kernel, split into H then V). That fits the existing draws.

### Decision

1. **Do** replace 14512 `e0d3afb9baf01d49` with horizontal Gaussian and 14527 `6630cf9525bb2503` with vertical. **Do not** replace extract `c852433179703ced` on the quality path — human 2026-10-03: luma cutoff = sky disc, local-peak = OG orbs/glow gone. Those orbs live in Fox’s extract (LDR 8-bit). `probe=1` may still kill extract. Intensity scales the last convolution pass. Axis assignment is **HYPOTHESIS**; if the glow stretches the wrong way, swap the macros.
2. Keep the bright-pass extract on `c852433179703ced`. Keep Fox’s last blur 14594 and the shared copy 14611.
3. **Park FFT / physical-kernel convolution** until we have spare UAVs or a custom extra pass that does not hook Present.
4. F9 toggles extract + both convolution passes together.

### Risks

Wrong H/V = stretched halo. Shared hash = other blurs change. Offline only. Rollback: F9 or `enable=0`.

---

## ADR-0017 — Quality bloom edits the 480×270 generate, not the grade LUT

**Status:** accepted (generate hashes **VERIFIED**; extract-kill **VERIFIED** 2026-10-03; quality extract coded, in-game **UNVERIFIED**)  
**Date:** 2026-10-03  
**Phase:** 4

### Context

F9 loud probe on grade `47d41359f6b415ce` **VERIFIED** that `inBloom` (texture 2345, 480×270 BGRA8) is the glow the eye sees. HUD still draws on top, so HUD is after grade. Colour Pass #19–#26 → 2402 → 15293 is a **different** pyramid and is not this glow.

Dump `analysis/frames/rdc_dump_bloom.txt` (same night field `.rdc`, no new capture):

| EID | PS hash | IO | Role |
|---|---|---|---|
| 14480 | `c852433179703ced` | 2146 1920×1080 → 2335 | Extract / first downsample |
| 14496 | `c852433179703ced` | 2335 → 2340 | Same shader, second filter |
| 14512 | `e0d3afb9baf01d49` | 2340 → 2335 | Blur ping-pong |
| 14527 | `6630cf9525bb2503` | 2335 → 2340 | Blur ping-pong |
| 14594 | `b800b16deb225457` | 2340 → 2335 | Last blur into 2335 |
| 14611 | `15ec856fdd2eaa32` | 2335 → 2345 | **Shared fullscreen copy** (also 15277 / Pass #10) |

### Decision

1. Keep vanilla colour-grade + FILTERLUT. Do not reimplement the LUT.
2. Do **not** replace `15ec856fdd2eaa32` — it copies other buffers too.
3. First probe: bind-time black on extract `c852433179703ced` (also hits 14496). F9. **VERIFIED (human 2026-10-03):** worked (HUD `BLOOM ON` = ours = halo killed). Quality extract (threshold + 4× downsample) now uses that slot; unique blur hashes stay Fox until needed.
4. No new RenderDoc capture unless in-game hash miss or graphic settings change.

### Risks

If `c852433179703ced` is also a general downsample, F9 may black more than bloom. Offline only. Rollback: F9 or `probe=0`.

---

## ADR-0016 — Bloom starts with a kill-composite probe

**Status:** accepted (15293 kill **VERIFIED** no visual; grade `inBloom` loud probe **VERIFIED** glow map)  
**Date:** 2026-10-03  
**Phase:** 4

### Context

AO v1 works (F8). Next Tier 1 item is bloom. Extra High field frame: Colour Pass #19–#26 build a mip pyramid ending at 2402 (960×540 RGBA16). EID 15293 PS `7e121273c301f9d1` composites `inTexture0` 2402 + `inTexture1` 2259 (LDR copy) → 2146. Grade 15553 samples a separate `inBloom` 2345 (480×270).

### Decision

1. First probe: bind-time swap on 15293 to copy `inTexture1` only. `[bloom] probe=1`, **F9**.
2. **VERIFIED (human 2026-10-03):** looking at the sun did nothing. Log still captured/compiled/swapped 15293. That pass is **not** the visible sun glow (almost certainly overwritten by 15553).
3. Next probe: bind-time swap on grade `47d41359f6b415ce` to draw **only** `inBloom` (loud). Same F9. Do not guess mip hashes.

### Risks

Wrong slot = black or garbage. Offline only. Rollback: `probe=0` or F9 back to original.

---

## ADR-0015 — Screen-space shadows are Phase 5, not inside AO

**Status:** accepted (parked; not started)  
**Date:** 2026-10-03  
**Phase:** 5 (later)

### Context

Human asked if we can add screen-space shadows. GTAO is ambient (all-around hiding). Screen-space shadows march toward the **sun** and fill contact the 8192² shadow maps still miss (feet, small rocks). Combine already has a lighting path; sun direction lives in a constant buffer we have **not** dumped (`cPSScene` 480 bytes — layout unknown).

### Decision

1. **Yes, later.** Do not put sun-ray marches into the SSAO generate slot. That would mix two effects and make F8 A/B meaningless.
2. Wait until **Phase 5** (lighting / shadows), after Phase 4 AO is shipped, shelved, or blocked.
3. Needs: sun vector (dump `cPSScene` or lighting CB), a toggle, and a bind site that is lighting or a small extra pass — not `5d24a5d512d7ed88`.

### Consequences

F8 architecture can host a second hotkey later. No work now.

---

## ADR-0014 — Spatial GTAO, not another SSAO

**Status:** accepted (in-game **VERIFIED** 2026-10-03: F8 A/B shows extra contact; not claimed better than Fox SSAO)  
**Date:** 2026-10-02  
**Phase:** 4

### Context

Fox already ships SSAO that reads the normal map at Extra High (CGWorld 2015, **HYPOTHESIS** for this build; generate PS `5d24a5d512d7ed88` **VERIFIED**). Cloning “better SSAO” is a sidegrade. Combine only samples a scalar `inOcclusion` R8 (**VERIFIED** EID 13288). There is no velocity buffer (**VERIFIED** field frame, ADR-0011), so temporal GTAO cannot accumulate. F8 bind-time swap is **VERIFIED**. Occlusion **0 = fully dark** (**VERIFIED** zero probe).

### Decision

1. **Quality target is spatial GTAO** (horizon search in the generate slot). Keep Fox’s blur H/V + upsample as the denoiser. Do not zero the upsample CS when `enable=1`.
2. **Not** full Jimenez GTAO: no temporal, no multi-bounce, no bent normals. Bent normals would need the combine shader (Phase 5).
3. `[ao] enable=1` arms GTAO generate. `[ao] probe=1` still forces the black-world zeros (debug) and wins over enable. F8 toggles ours vs original.
4. Texture slots come from `D3DReflect` of the original generate bytecode (`inDepthBuffer`, `inNormalBuffer`). FOV 60° and `zNear` 0.1, and D24 reversed-Z, are **HYPOTHESIS** until a capture proves them.

### Consequences

First shippable AO is a horizon pass writing RG16 visibility (1 = open). If it looks wrong, F8 restores vanilla. Next upgrades: radius/intensity from INI without restart, then (only if velocity appears) temporal.

---

## ADR-0013 — Bind-time AO probe + in-game F8 toggle

**Status:** accepted (in-game **VERIFIED** 2026-10-02: black vs vanilla on F8; log bind-time swap + `ao live=`)  
**Date:** 2026-10-02  
**Phase:** 4

### Context

ADR-0012 swapped the SSAO generate pixel shader at `CreatePixelShader`. The log proved the hash match. The picture barely changed: constant RG **1,1** plus live blur/upsample/combine. Create-time replace also **cannot** toggle: the game keeps the probe object forever, and Fox records draws on deferred contexts.

We cannot draw an on-screen ImGui checkbox: Present is banned with IHHook (ADR-0007/0008).

### Decision

1. Keep the original generate PS and upsample CS objects. Compile zero-write replacements (`5d24a5d512d7ed88` PS, `627c7dcb7f702d48` CS).
2. Hook `PSSetShader` / `CSSetShader` on the immediate context **and** every deferred context (`CreateDeferredContext` / `CreateDeferredContext1` / `GetImmediateContext` / `GetImmediateContext1`). When the bound object is ours, choose probe vs original from `g_aoLive`.
3. `[ao] probe=1` arms this. **F8** (INI `hotkey`) flips `g_aoLive` without restart. A beep confirms the key. Restart is still required after changing `probe` or `hotkey`.
4. Same bind-time map is the future path for quality AO / bloom / grade replacements.

### Risks

Context vtable hooks can crash (same class of risk as Present). Offline only. Rollback: `probe=0` and restart, or `python tools/deploy.py --rollback`. Steam exe untouched.

---

## ADR-0012 — SSAO generate probe via CreatePixelShader hash swap

**Status:** superseded for the in-game probe by **ADR-0013** (log still **VERIFIED**; create-time replace kept only as history)  
**Date:** 2026-10-02  
**Phase:** 4

### Context

SSAO generate is PS `5d24a5d512d7ed88` (EID 8657). Present is banned with IHHook. Magenta create-time swap is stable on small shaders (ADR-0009). We do not yet have a decompiled original, so we cannot ship a quality AO.

### Decision

If `[ao] probe = 1`, when `CreatePixelShader` sees that hash, return a tiny constant-RG pixel shader instead (runtime `D3DCompile`, same recursion guard as magenta). Default **0**. Not a visual upgrade — a hook proof. Rollback: `probe = 0` and restart.

### Risks

Signature mismatch can crash or black-screen AO. Offline only. Steam exe untouched.

---

## ADR-0011 — Freeze Phase 2A; TAA uses spatial fallback unless velocity appears

**Status:** accepted (human chose freeze 2026-10-02)  
**Date:** 2026-10-02  
**Phase:** 2A → 3

### Context

One Extra High night field capture (1.0.15.4) named and hashed SSAO, deferred combine, bloom (LIKELY), FILTERLUT + grade, likely SSR, and the swapchain blit. Reversed-Z is VERIFIED. There is **no** 1920×1080 RG16 velocity buffer. Camera CB contents were not dumped (RenderDoc 1.46 API). FXAA was not found on this frame.

Tier 1 still wants TAA (Phase 4.4). TAA needs motion vectors and (usually) projection jitter. We do not have those on this evidence.

### Decision

1. **Freeze Phase 2A.** Do not keep dumping this `.rdc` for new pass names. Open items (camera floats, FXAA hash, day/interior) wait for **Phase 2B** or a later capture.
2. **Enter Phase 3** (shared HLSL + debug views). Then Phase 4 starts with **AO**, then bloom, then grading; TAA last.
3. **TAA fallback:** unless a later capture shows a velocity map or jitter, Phase 4.4 ships **SMAA** (or similar spatial AA), not true TAA. Record a new ADR if velocity appears.
4. Courrèges “FXAA + velocity from depth” stays **HYPOTHESIS** for other scenes.

### Consequences

We can replace SSAO generate `5d24a5d512d7ed88` and upsample CS `627c7dcb7f702d48` without waiting for TAA. We will not claim TAA works.

---

## ADR-0010 — Patched offline copy for RenderDoc (Route D)


**Status:** accepted (human yes 2026-10-02; copy **VERIFIED**)  
**Date:** 2026-10-02  
**Phase:** 2A

### Context

Create-time dumps named buffers (D32, RGBA16F, three UAVs) but cannot bind a shader hash to a pass. Present is banned with IHHook (ADR-0008). Native RenderDoc injects `d3d11.dll` and needs the wiki CheckModuleHook bypass (ADR-0002 still forbids patching the Steam original).

### Decision (if accepted)

1. Leave `mgsvtpp.exe` **untouched**.
2. Copy it to `mgsvtpp_offline.exe` in the same game folder (Fox loads data next to the exe).
3. Apply **only** the wiki English 1.0.15.4 table edit on that copy: file `0x2B90AB`, `75 2D` → `EB 2D`. Never the six-byte JZ at `0x2BA642`.
4. Launch that copy from RenderDoc, Steam **offline**, **no FOB**.
5. For captures, temporarily rename IHHook `dinput8.dll` so RenderDoc is the only injector.
6. Delete `mgsvtpp_offline.exe` when done (`python tools/prepare_offline_copy.py --remove`).

Tool: `tools/prepare_offline_copy.py` (refuses to run without `--i-consent-offline-copy`).

**VERIFIED (2026-10-02):** after `--i-consent-offline-copy`, `mgsvtpp.exe` still `75 2D` at `0x2B90AB`; `mgsvtpp_offline.exe` is `EB 2D` at the same offset. Same file size 166517760.

**VERIFIED (human 2026-10-02):** RenderDoc 1.46 launched the copy and saved `captures/inbox/phase2a_field_exhigh.rdc` (field frame). IHHook was off for that session and restored after.

### Why not patch Steam `mgsvtpp.exe`

Rule 3 / 3b and ADR-0002. Steam verify still has a pristine file. Online/FOB stays on the original.

### Risks

Patched copy may still fail Steam, crash, or fail to start. Rollback is delete the extra exe; original is unchanged.

---

## ADR-0009 — Phase 1 tint without Present (create-time simple PS swap)

**Status:** accepted (visual **VERIFIED** on/off 2026-10-02; default off)  
**Date:** 2026-10-02  
**Phase:** 1

### Context

Present is banned with IHHook (ADR-0007/0008). `CreatePixelShader` dump is stable. Phase 1 still wants a reversible tint.

### Decision

If `mgsvcs.ini` `tint_simple_ps = 1`, after the game creates a pixel shader we D3DReflect it. If it is a pixel shader with **exactly one** `SV_Target` (index 0), no extra color targets, no `SV_Depth` / coverage, and bytecode **under 4096 bytes**, we return our solid magenta PS instead (created via the original `CreatePixelShader`, not the hooked path). Toggle off = pass through.

Does not hook Present. Default **0** until a human opts in.

**Visual VERIFIED (human 2026-10-02):** `tint_simple_ps=1` → overlay pink. `tint_simple_ps=0` → overlay normal (human). Log of the off launch: `CreatePixelShader hook installed` only (no `tint_simple_ps=1`). LIKELY ImGui; Fox world shaders start ~68 KB and were not replaced. Default remains 0.

---

## ADR-0008 — No-op Present hook (crash isolation)

**Status:** rejected (crashed)  
**Date:** 2026-10-02  
**Phase:** 1

### Context

ADR-0007 draw-in-Present crashed after `tint overlay shaders ready`. Dump-only launch then **worked** (human 2026-10-02). We still did not know if the vtable Present hook is lethal by itself.

### Decision (experiment)

Hook Present (same dummy swapchain scrape) but **do not draw**. INI `present_noop = 1`.

**Result (human 2026-10-02):** game **crashes**. Log: `Present no-op hook installed` then `Present no-op called`. The hook ran at least once, then the process died. Forced off (`kPresentHookAllowed = 0`). Dump-only stays.

**VERIFIED:** do **not** patch `IDXGISwapChain::Present` while IHHook already MinHooks it. Phase 1 tint must use another path (`CreatePixelShader` is stable).

Evidence: `analysis/frames/present_noop_crash.md`.

---

## ADR-0007 — Phase 1 tint is an additive Present overlay (not a Fox PS swap)

**Status:** rejected (crashed)  
**Date:** 2026-10-02  
**Phase:** 1

### Context

Dump works (ADR-0006, 720 hashes). Replacing an arbitrary Fox pixel shader with a 1-interpolator magenta program would mismatch vertex signatures and likely black-screen. Spec allows additive full-screen passes.

### Decision (experiment)

Hook `IDXGISwapChain::Present` (vtable slot 8) and draw a fullscreen magenta triangle before the original Present.

**Result (human 2026-10-02):** game **crashes**. Log reached `Present hook installed` and `tint overlay shaders ready`, so the overlay ran at least once, then the process died. Overlay is compile-time disabled (`kTintOverlayAllowed = 0`). Dump-only recovery **VERIFIED** (human 2026-10-02): game runs; `mgsvcs_core.log` ended with `CreatePixelShader hook installed` and no Present line. Next: ADR-0008 no-op Present.

HYPOTHESIS (ranked, **superseded**): no-op Present also crashed (ADR-0008). Do not hook Present with IHHook.

Evidence: `analysis/frames/present_tint_crash.md`.

### Not doing

Re-enabling this overlay until a no-op Present hook is proven stable. Putting `d3d11.dll` in the game root.

---

## ADR-0006 — Pixel-shader dump via dummy-device vtable scrape

**Status:** accepted (dump **VERIFIED** 2026-10-02 — 720 unique PS hashes)  
**Date:** 2026-10-02  
**Phase:** 1

### Context

ADR-0005 load is VERIFIED. Phase 1 still needs unique pixel-shader hashes, then a reversible tint. 3DMigoto-as-ASI is rejected (ADR-0004). MinHook source was not vendored yet (external download blocked in-session).

### Decision

From `mgsvcs_core.asi`, on a worker thread (not `DllMain`): create a throwaway D3D11 device, read `ID3D11Device` vtable slot **15** (`CreatePixelShader`, SDK `d3d11.h`), and swap that pointer for our function. Also QueryInterface Device1–Device5 and patch those vtables. Hash bytecode with **FNV-1a 64-bit**. Log unique hashes only to `mgsvcs_shaders.log`. Toggle: `mgsvcs.ini` `[core] dump_pixel_shaders`.

Does **not** write shader bytecode to disk (that would be a game-asset dump).

**Dump VERIFIED (2026-10-02).** 720 unique hashes. Evidence: `analysis/frames/mgsvcs_ps_dump.md`.

### Fallback (not needed for dump)

Vendor MinHook and hook the function prologue instead of the vtable slot if a later hook misses. Do not put `d3d11.dll` in the game root.

---

## ADR-0005 — First-party IHHook plugin (`mgsvcs_core.asi`) as shader-dump path

**Status:** accepted (load VERIFIED; dump VERIFIED — see ADR-0006)  
**Date:** 2026-10-02  
**Phase:** 1

### Context

ADR-0004: renaming 3DMigoto to `.asi` fails with Win32 1114. ADR-0003: IHHook r25 is the development loader (`dinput8.dll`). We still need a plugin the loader can `LoadLibrary`.

### Decision

Compile our own tiny plugin (`src/plugin/mgsvcs_core.cpp`) as `mgsvcs_core.asi`. First version only writes `mgsvcs_core.log` on `DLL_PROCESS_ATTACH`.

**Load probe VERIFIED (2026-10-02).** `ihhook_log.txt`: `Successfully loaded plugin 'mgsvcs_core.asi'`. `mgsvcs_core.log`: `mgsvcs_core: loaded`. No 1114. Evidence: `analysis/frames/mgsvcs_core_asi_load.md`.

Build: `tools/build_plugin.bat` (VS Build Tools 2026). Deploy: `python tools/deploy.py` → `MGS_TPP\plugins\mgsvcs_core.asi`.

### Not doing

Retrying 3DMigoto as an ASI. Putting `d3d11.dll` in the game root while IHHook is installed.

---

## ADR-0004 — Shader dump experiment: 3DMigoto as IHHook plugin (not `d3d11.dll`)

**Status:** rejected (2026-10-02)  
**Date:** 2026-10-02  
**Phase:** 1

### Context

IHHook r25 already hooks D3D11 Present. Its log shows it searches `MGS_TPP\plugins\` (folder was missing). `CreateD3DHook` **errors if an unknown `d3d11.dll` sits in the game folder**, so Route A wrapper is incompatible with the IHHook host.

3DMigoto 1.3.16 (bo3b, GPLv3 tool) can hunt/dump/replace shaders. Stock `d3dx.ini` comments `hook=recommended` as **“Used in MGSV.”**

### Decision (experiment)

Keep IHHook `dinput8.dll`. Load 3DMigoto’s `d3d11.dll` as `plugins\3dmigoto.asi` (IHHook plugin loader). Put `d3dx.ini` next to the exe **and** next to the ASI. Settings we changed vs stock:

- `hook=recommended` on
- `load_library_redirect=0` (must not force a missing game-folder `d3d11.dll`)
- `hunting=1`, `marking_mode=pink`, `calls=0`

**Result:** IHHook found `3dmigoto.asi` and `LoadLibrary` failed with **Win32 1114** (`ERROR_DLL_INIT_FAILED`). No 3DMigoto overlay, no hunting keys, no `d3d11_log.txt`. 3DMigoto’s wrapper DllMain expects to be `d3d11.dll` (or its own Loader), not an ASI rename.

Files removed from the game folder; IHHook `dinput8.dll` kept.

**Next:** our own `.asi` under `plugins/` (`src/plugin/mgsvcs_core.cpp`). Compiled 2026-10-02 (VS Build Tools 2026); load still **UNVERIFIED**.

### Not doing

Placing `d3d11.dll` in the game root while IHHook is installed.

---

## ADR-0003 — Primary injection host (Phase 1, load proven; shader tint still open)

**Status:** accepted — load, dump, and Phase 1 tint (overlay) **VERIFIED**  
**Date:** 2026-10-02  
**Phase:** 1

### Context

Route A (`d3d11.dll` wrapper) needs the wiki exe patch we declined. IHHook r25 loaded as `dinput8.dll` on unpatched 1.0.15.4: game runs, `Hooked D3D11`, ImGui draws.

### Decision

**Host:** `dinput8.dll` proxy + D3D11 Present (and later device/context) hooks, with runtime anti-hook handling if needed. Ship our graphics as our own plugin (or an `.asi` under `plugins/` once we write it). Do **not** install Infinite Heaven just to silence IHHook’s intro.

IHHook stays as a **development loader** for now (rollback with `deploy.py --rollback`). We still write our own shader/pass code; we do not fork IH as the product.

### Not decided yet

Hash-targeted Fox shader replacement (later). Phase 1 visual uses an additive Present overlay (ADR-0007). RenderDoc on a patched *copy* remains analysis-only, not the Steam exe.

---

## ADR-0002 — Gate P hook-check method

**Status:** accepted  
**Date:** 2026-10-02  
**Phase:** 1

### Context

Wiki: TPP runs `fox::gr::dg::CheckModuleHook` on `d3d11.dll` around D3D11 setup. RenderDoc / ReShade-style wrappers generally fail. Spec prefers a **runtime bypass inside our plugin (Route C)** over a **patched copy** of the exe (needed by Routes A, B, D unless IHHook already handles it).

On this English 1.0.15.4 Steam exe the wiki **CheckModuleHook** signature is unique at file offset `0x2B90AB` with bytes `75 2D …` (`tools/verify_hookcheck.py`, `reference/prior_art/wiki_hook_check.md`). Vanilla install, no IHHook.

### Options (human chooses before any write to an exe)

1. **Runtime bypass / avoid `d3d11.dll` wrapper (preferred for anything we ship).** Load like IHHook (`dinput8` / ASI) and hook Present (and later device/context) without replacing `d3d11.dll`. If the check still trips, patch **in memory** of our process, never on disk. Nothing permanent in the Steam file.
2. **Patched *copy* of `mgsvtpp.exe`** using the wiki table (`75 2D` → `EB 2D` at file `0x2B90AB` only after a second verification). Backup the pristine file first. Offline only. Never patch the only copy. Needed if we want native RenderDoc and a 3DMigoto wrapper (Route A / D) to even start.

### Decision

**Option 1 (runtime / no on-disk exe patch).** Human chose the spec-preferred path (2026-10-02). `mgsvtpp.exe` stays the Steam original. We will not apply the wiki `75 2D` → `EB 2D` edit unless a later ADR re-opens a **copy-only** patch for analysis (native RenderDoc / 3DMigoto wrapper).

Injection follows IHHook’s shape: **`dinput8.dll` (or another non-`d3d11` proxy)** + MinHook on D3D11 Present/device, not a `d3d11.dll` wrapper. If `CheckModuleHook` still trips, we patch **in memory** inside our plugin, never the file on disk. IHHook **r25** changelog lists “Patched dx11 anti-hook measures” while shipping as `dinput8.dll`.

**Load probe (2026-10-02): VERIFIED.** Human: game runs; ImGui overlay. Log: `Hooked D3D11` on exe 1.0.15.4 EN, no `d3d11.dll` wrapper. `IH mod folder not found` is Infinite Heaven missing, not a D3D failure.

### Why this over a patched copy (for now)

- Matches AGENTS.md preference for Route C.
- Vanilla Steam file stays valid for verify / a future FOB copy.
- Human independently found [IHHook on Nexus](https://www.nexusmods.com/metalgearsolidvtpp/mods/1226) — that project is the existence proof that a `dinput8` proxy can load without replacing DirectX. We still write our own graphics code (MIT study + attribution, no asset scrape).

### Still allowed later (not now)

A **backed-up copy** of the exe plus the wiki two-byte edit, offline only, if Route C cannot dump shaders or native RenderDoc is required for Phase 2. That would be a new ADR, never the only Steam file.

### Notes

- Do not apply the six-byte JZ patch at old file `0x2BA642` — bytes do not match this exe.
- 3DMigoto `hook=recommended` (DarkStarSword) is Route A2, untested here.
- IHHook MIT; 3DMigoto GPLv3 if shipped.

---

## ADR-0001 — Phase 0 baseline

**Status:** accepted  
**Date:** 2026-10-01  
**Phase:** 0

### Context

The repository started as `AGENTS.md` only. We need a safe place to work that never edits the Steam install in-place, never commits game assets, and can be rolled back with one command.

### Decision

- All work lives in this git repository.
- `tools/deploy.py` is the only supported way to copy files into the game folder.
- Game path is stored in gitignored `config.local.json` (from `config.local.json.example`), not hard-coded.
- Deploy will **refuse** to copy `mgsvtpp.exe` or anything under `master/`.
- Payload is assembled in `dist/` (gitignored contents).
- Injection route (3DMigoto vs ASI vs custom hook) is **not** chosen yet; that is Phase 1.
- Target build remains Steam exe **1.0.15.4** / title **1.15**. Other copies are out of scope.

### Alternatives considered

- Editing files directly in `steamapps/common/MGS_TPP` — rejected: no rollback, easy to destroy a working install.
- Committing compiled DLLs and dumps — rejected: license, size, and "never commit game assets".

### Consequences

Phase 0 gate is a human-verified deploy + rollback of a harmless text file, plus an unmodified Steam launch. No overlay or shader replacement is expected to work until Phase 1.
