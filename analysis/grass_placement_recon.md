# Grass placement recon (2026-10-25, offline)

Question from the human: can we place grass (and trees) more believably, especially in Africa, procedurally?
This file answers the first half: where Fox's grass copies come from and where we could change them safely.

Captures: `captures/inbox/africa_water.rdc` (A) and `africa_water_shooting.rdc` (B), two frames from the same Africa river spot.
Tools: `tools/rdc_grass_origin.py` (draws, buffer, events, instance CSV), `tools/grass_layout_stats.py` (layout statistics).
Outputs: `analysis/frames/rdc_grass_origin_africa_water*.txt`. The instance CSVs (~1 MB each) stay in the scratchpad.

## 1. Where the copies come from

- **VERIFIED (A and B):** all instanced foliage and scatter draws read one vertex buffer, **resource 2209, 1 MiB**.
  - The draws in this buffer: grass `fox3ddf_fast_wave2_clone`, 67 / 64 draws; bushes `fox3ddf_normal_wave_clone`, 7; leaf cards `fox3ddf_translucent_clone`, 18-21; instanced rocks `fox3ddf_blin_clone`, 3-4; `fox3ddf_fast_wave_diralp_clone`, 3.
  - Every copy is 64 bytes: TEXCOORD2..4 hold the 3 x 4 world matrix, TEXCOORD5 holds the sway values.
- **VERIFIED (structured file of A):** the only write to that buffer in the frame is EID 1-2: `ID3D11DeviceContext::Map(D3D11_MAP_WRITE_DISCARD)` then `Unmap`.
  - It happens on the immediate context, before the first `ExecuteCommandList` (EID 5).
  - No compute shader, copy or stream-out touches it. The grass VS reads no textures.
  - So **the CPU refills the whole buffer every frame**: WRITE_DISCARD throws the old contents away, so the CPU has to write everything again.
- **VERIFIED (A vs B):** 6168 (position, mesh) copies appear in both frames. For each of them, the matrix and the sway phase are **bit-identical**.
  - Only TEXCOORD5.y (the value the VS outputs as COLOR0.a) differs, on 21 % of the copies, by up to 0.96.
  - 883 / 731 copies appear in only one of the two frames, and the 128 m blocks are split into batches differently.
  - So the positions are fixed data, either stored or generated the same way every time. The per-frame work is choosing which copies to upload and that one value.
  - **HYPOTHESIS:** TEXCOORD5.y is a per-copy fade (distance / LOD) or a push factor. The data does not separate the two yet.
- **VERIFIED:** the draws follow a fixed **128 m block grid** (x -512..-384, -384..-256; z -128..0, 0..128, 128..256).
  - Each block splits into batches of up to 400 copies.
  - Two-part meshes (idx 78 + 144) draw the same instance range twice.
- **Not answered here:** whether the CPU reads the positions from a file or makes them from a seed (offline captures can't tell those apart; Ghidra could).

## 2. How Fox lays them out (A, 7207 copies, `grass_layout_stats.py`)

| | grass (idx 12, 72 % of copies) | bushes (idx 222) |
|---|---|---|
| scale | 0.70-1.00, uniform per copy | 0.80-1.20 |
| yaw | uniform over 360 deg | uniform |
| tilt | median 4.5 deg, up to 36 deg (follows the slope, LIKELY) | upright (97 %) |
| spacing | nearest neighbour median 1.6-1.8 m in every draw | 1.6-2.9 m |

- **Spacing is locally even, globally patchy.** The median nearest-neighbour distance stays at about 1.7 m whether a draw's density is 0.015 or 0.145 copies per m².
  - The Clark-Evans ratio has a median of 0.73 over the draws (below 1 = clumped).
  - So Fox already places copies in patches, at a fixed spacing inside each patch.
- **No grid:** the share of copies within 5 % of a 0.5-8 m grid line is 9.4-10.7 %, the same as random (10 %).
- **Sparse:** each grass copy is a 4-triangle card. At 1.7 m spacing, "a meadow" is a few big cards per 10 m², which is where the flat look comes from.

## 3. Where we could change them

The GPU never sends this buffer back, and the CPU can't read a WRITE_DISCARD buffer back either. So nothing we change here can reach gameplay logic: the change is visual only.
The risk is a mismatch: stealth is decided by the game's own grass data (HYPOTHESIS: by the terrain / grass areas, not by these copies). If we draw grass far outside Fox's patches, or remove it inside them, the picture no longer matches what the guards see.

| Route | How | Can do | Can't do / risk |
|---|---|---|---|
| **A. Vertex shader** (recommended first) | our port `ground_grass_vs.hlsl` already replaces Fox's grass VS at its draws (ADR-0051 swap path; it ran in game: the bend was visible, so its failure was the trample logic, not the swap) | per copy: thin out (collapse to zero size), scale by noise, jitter inside the patch, colour / dryness per patch, river-side lushness (terrain height + river data we already have) | cannot add copies; edits redone every frame on the GPU (cheap: 7k copies) |
| **B. Unmap hook** | `HookUnmap` before Fox's `Unmap` (same as the bike bone palette) | rewrite the copies in the buffer | the buffer mixes grass, bushes, leaves and rocks, and the draw ranges are recorded on deferred contexts, so which bytes are grass is unknown at Unmap time; risky, not needed |
| **C. Extra draws** | at each grass draw, draw the same range again with our VS and a hashed offset per copy | more density, kept inside Fox's patches | GPU cost (grass is not in the shadow or velocity passes, so only the G-buffer cost); one layer at a time, off by default |

Trees are not in this buffer. They are single draws with their own object constants, and they have collision.
More trees means editing the game's map data (out of scope here).

## 4. Offline test of route A (2026-10-25, `tests\emu\run_grass_place_emu.bat`)

Export: the whole G-buffer pass of A (EID 222-8740: 1066 draws, 474 textures, ~170 MB, `captures/emu/africa_water_gbuf`, gitignored).
The emulator replays every draw (its own layout, buffers, constants, textures, samplers, states) three times:

- **F**, Fox's shaders everywhere: 2.47 % of pixels differ from RenderDoc's RT0 by more than 2 / 255 (mean 0.81). LIKELY cause: decals use different write masks per target, and the export keeps only target 0's blend state.
- **P**, our grass VS + PS ports at the 67 grass draws: **0 px differ from F.**
- **Q**, GRASS_PLACE: 12.5 % of the frame changes, all of it grass.

**VERIFIED (disassembly of `fox3ddf_fast_wave2_clone_ps` 6910aa19d4de79af):** the grass PS reads only COLOR0.a, as `NAlphaTest2_alphaTest_inVertexAlpha`. The copy is discarded where `COLOR0.a < g_tex_mesh.x` (the 8 x 8 dither).
- So **TEXCOORD5.y is the per-copy fade**, and the CPU sets it every frame (copies dissolve in and out by distance). It also scales the copy's sway in the VS.
- COLOR0.rgb is unused, so tinting needs our PS port: `src/shaders/custom/ground_grass_ps.hlsl`. With no defines it is bit-identical to Fox's.

Rules (v2, the defaults in the emulator):
- A world noise splits Fox's copies into lush and bare patches: 9 m patches, 2.5 m detail, threshold 0.5 +- 0.12.
- Bare ground keeps 50 % of the copies, at 0.75 size, drained to pale straw (PS: luminance x (1.30, 1.12, 0.78), weight 0.85).
- Lush ground keeps every copy at 1.35 size and 25 % taller, in Fox's own colour.
- Every copy also gets +-20 % size jitter.
- Each copy's hash comes from its root position bits, so nothing flickers.

v1 (dropped):
- It kept 30 % of the bare-ground copies at 0.6 size, which emptied the meadow.
- Its colour multiply (straw x green) gave orange flecks, and the green tint for lush ground over-saturated Fox's olive grass.

Look (agent's eye on albedo only, unlit; images in the session scratchpad):
- v2 reads as savanna: straw tufts on bare ground, taller green clumps, gaps between them.
- **Problem:** the terrain's own grass layer stays painted green under the dry tufts. The terrain PS port (ADR-0054) could take the same noise.

## 5. Grass from the real ground + blade colour (steps 1 + 2, 2026-10-25, same emulator)

**Discovery (africa_water, the water pass of the same frame, `captures/emu/africa_water` ref_after):** the large flat brown
area in the G-buffer images is **shallow water**. Fox draws the water after the G-buffer, so the v1 / v2 albedo images never
showed it.
- The water draws are flat 128 m tiles at one level each (-3.89 m, -7.23 m). The shore is where the terrain rises above that level.
- **22.5 % of Fox's grass copies have their root below the water level** (the terrain height at the roots: 94.1 % within 10 cm, `tools/terrain_height.py`).

Architecture (one ground field, read by all three shaders):
- `ground_field_cs.hlsl`: 512 x 512 cells of 1 m round the camera. It writes RGBA8: r = wet, g = harsh, b = track, a = under water.
  - Inputs: Fox's terrain height (`river_terrain.hlsli`) and its dominant layer -> class (19 rock / pebbles, 20 sand).
  - Water levels: `ground_field_draw.hlsl` draws Fox's water surfaces from above (`tools/water_tris_export.py`).
  - Track mask: Fox's 55 terrain decals drawn from above with `relief_roadtop_matrices`.
  - Two box blurs, near 6 m and far 24 m:
    - wet = water share near / far, faded out 2.5 m above the local water level, plus hollows (1 m below the 24 m mean);
    - harsh = slope over the smoothed heights (0.4 = full) or rock / sand.
- `common/grass_place.hlsli`: the shared rules (cGrassPlace, patch noise, moisture = wet + noise, dryness).
- Grass VS: under water, 30 % kept as tall reeds where it is shallower than 25 cm, the rest dropped. Otherwise:
  - keep share and size from the moisture (dry: 45 % at 0.7; wet: 100 % at 1.35, 30 % taller);
  - harsh ground thins by 70 %, tracks by 90 %.
- Grass PS:
  - dry copies are drained to straw;
  - sun-bleached tips (tip^2 x 0.55, weighted 0.25-1.0 by dryness);
  - roots 35 % darker (shade inside the tuft);
  - wet grass shifted half-way towards green (Fox's grass texture is pale olive even on the riverbank: checked with every colour rule off).
- Terrain PS port (GRASS_PLACE): its grass layer (class 42) goes straw by the same dryness; soil next to water darkens 25 %.

Numbers:
- Ports with rules off vs Fox: 0 px differ on RT0. The grass VS / PS and the terrain PS (Near + Far, 208 draws) were all swapped.
- Rules on: 14.7 % of the frame changes.
- Field: 41 % of the window wet, 6 % harsh, 1 % track.

Lit preview: `tests/emu/grass_place_preview.py`. It shades the replayed G-buffer with Fox's dominant light direction and a sky / ground hemisphere; there are no shadows and no AO. It puts Fox's water back from the field's levels. The unprojected ground at the bottom of the frame is -4.06 m (below the -3.89 m water: Snake wades).
- Look (the agent's eye; the human's verdict is pending):
  - the grass standing in the channel is gone;
  - the banks carry a fuller, taller, greener strip;
  - away from the water the grass is shorter, sparser and straw-tipped.
- Remaining:
  - flat green patches on the water appear in Fox's frame too (terrain grass texture or decals just above the level; the real water may hide them);
  - the preview's light is not Fox's.

## 6. Next steps (if the human wants to go on)

1. The human judges the lit before / after; tune.
2. In game: wire the field (from the river v3 terrain copy, the river draws and the relief road mask) and the three ports into the existing swap paths. Off by default, behind one WORLD menu row.
3. Later: density (route C), then wind gusts.
