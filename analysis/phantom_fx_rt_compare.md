# Phantom FX ray-traced lighting vs ours (2026-10-26, desk read, nothing built)

Source: github.com/teemupynnonen/mgsv-phantom-fx @ e4af1ef (2026-10-26, MIT). Read: `docs/DEVELOPMENT.md` sections
"Global illumination", "Ray-traced scene", "Ray-traced shadows", "Ray-traced lights", "Scene objects", "Costs".
Ours: ADR-0042 (RT stage), ADR-0056 (persistent ray world), ADR-0058 (RTGI v3), ADR-0060 (all RT archived 2026-10-23).
Frame generation / upscaling side: `analysis/phantom_fx_recon.md`.

Tags: what they did and found = VERIFIED (their source / notes); how well it looks or performs = their claim, unseen by us.
Their test GPU is an RTX 5080; they publish almost no per-pass costs. Their mod page warns of "performance issues and visual
artifacts", and their notes list open bugs.

## 1. Same base

Both mods: a D3D12 device on the game's adapter beside Fox's D3D11, textures shared through a shared fence, inline ray queries
in compute, the G-buffer depth / normals as ray starts, results handed back to D3D11 before the sun pass / combine. Our
ADR-0042 1b and their `gi_d3d12.hpp` are the same design. Neither depends on the other.

## 2. The decisive difference: where the ray scene comes from

| | Ours (ADR-0042 1c, ADR-0056 context) | Phantom FX ("Ray-traced scene", "Scene objects") |
|---|---|---|
| Source | Stream-out of what Fox **drew this frame** (G-buffer + shadow passes) | Fox's **own engine data**: the objects it has loaded, read from memory |
| Off screen | Does not exist (only our terrain grid) | Every loaded model, on screen or not |
| Rebuilt | Every frame; changes with culling, LOD, FOV, draw order | BLAS per model **cached + compacted** (34-40 %), budget per frame; characters / terrain refitted |
| Trees, bone-weighted props | 69 % of triangles carry bone weights: filed as characters, skipped by sun rays (ADR-0056 #1) | Rigid models vs skinned read from the FMDL itself (does the file have bones) |
| Characters | Captured per frame with the rest | Skinned in compute from the palettes, bones taken at each main-view draw (`b6`) so they match the frame |
| Leaves / cut-outs | No textures: a probabilistic "leaf share" dice (0.5-0.6) | **The real texture**: `Base_Tex_SRGB` found through the FMDL material, copied from Fox's texture manager, alpha-tested at a ray-cone LOD |
| Vegetation | Whatever was drawn | Object brush placements (grass, bushes, props) read from its blocks (5 x 5 around the camera) |
| Terrain | Our height bake (`mgsvcs_rt_terrain.h`) | Four 256 x 256 rings (1 / 4 / 16 / 64 m, to 16 km) from Fox's virtual heightmap |
| Which meshes cast | Whatever went into the depth passes | FMDL alpha / shadow bits per mesh (stand-ins, glass, decals sorted by measured rules) |

They started where we were: per-draw capture (stream-out into a ring). They removed it on 2026-10-23, because the engine read
covered every rigid draw they saw except the sky dome. Every one of the five far-shadow faults of 2026-10-21 (ADR-0056 context)
and the "empty voxel world" at Mother Base (ADR-0064 am. 15) comes from our scene being **what Fox drew for this view**. The
persistent ray world, ADR-0056 **W1**, is the step we planned to fix that. Its recon was never done. Phantom FX built W1
on the same exe, with the addresses written down:

- Visibility manager (vtable `0x21065C8`, cap 6144), chunk table `+0x88`, 0x30-byte records, instance groups (`0x2106720`:
  model `+0x40`, count `+0x4C`, matrices via `+0x60`).
- Model object (vtable `0x20F4D90`): world matrix `+0x40`, box `+0x80`, resource `+0x118` -> FMDL in memory `+0x60` / size
  `+0x68`; hidden-pass mask `+0x1A4` (294 of 882 hidden in Afghanistan: copies of rocks that would fill hollows).
- Object registry (global RVA `0x2BA04A8`), type-3 list = every model incl. characters; skinning palette at `[+0x188] + 0x78`.
- Object brush (vtable `0x2165200`) and its blocks (`0x2165350`): 128 m blocks from (-4096, -4096), 24-byte records, 255 / m.
- Texture manager (global `0x2B79B18`): records -> `ID3D11Texture2D`; FMDL block-21 path hashes = StrCode64 (CityHash64 1.0.3).
- Draw packet replay `0x2D6310` (used to measure each mesh's pass membership).

## 3. GI

| | Ours | Phantom FX (rebuilt 2026-10-24) |
|---|---|---|
| Last version | RTGI v2: screen probes (8 x 8 tiles, 256 rays) + light memory; v3: world probe clipmap + near field | Rays **per pixel** of a half-res grid, 1 / 2 / 4 (2 default), cosine-weighted |
| Hit light | From the light memory (v2), probe volume (v3) | **Lit afresh every frame**: a shadow ray to the sun disc + one to a lamp chosen by WRS (reservoir sampling), x the hit's albedo |
| Cache | Light memory = the main signal | SHaRC-style hash grid (AMD GI-1.2's) **only at the end of the path**, after a bounce and an albedo |
| Denoiser | Our own history / blur | NVIDIA **NRD 4.18 RELAX_DIFFUSE_SH**, without jitter, game velocity for moving meshes, foliage as strands |
| Foliage | Leaf share | Leaves transmit (diffuse, x0.5 albedo from the far side); foliage light kept per world cell (2^19 hash) |
| What it replaces | Reshapes / takes over Fox's ambient | **Replaces Fox's baked probe light** (indoor bounce from lamps comes from the rays) |
| Failures recorded | v2 swims, flicker under jitter (4.3-6.1 % px), v3 19-28 ms + slot overflow | GI-1.2 screen probes: 3 slow histories in a row (1.5-3 s lag), blotches from distance-sized cells |
| Tried and dropped | Per-probe direction term | ReSTIR GI spatial reuse (noise in clumps, "far less stable"); guided rays (no steadier, darker); REBLUR (blurrier) |

Their GI-1.2 review lists the **same root causes** as our RTGI v2 / v3 reviews (ADR-0058 context): cells sized by camera
distance, light read from a slow cache instead of lit fresh, several histories in series. The two projects got there on
their own and agree on the fix: light the first hit fresh each frame, and keep any cache past one bounce.

## 4. Sun shadows

- Theirs: **replace** the shadow map by default. 1 ray / pixel at render size to a point on the sun disc, up to 5 km. AMD
  FidelityFX Shadow Denoiser (tile classification + 3 a-trous passes), game velocity for movers. Optional: the darker of PCSS and
  the rays inside the map's range.
- Ours (archived): R2a rays only **past** the cascades (from Fox's fade), per-frame scene, leaf dice. Then S1 (sun-space cached
  map) was planned to replace it.
- Their ray-start work fits our own problems: they find the start on the scene's real triangle near the depth point, lift it by
  16 float steps of the largest coordinate (Wächter-Binder's offset failed at 1,200 m from the origin: shadow strips on Snake's
  suit, flicker in the helicopter), and fall back to depth + normal offset with "skip copies of the surface".
- Their open bugs: the terrain blocks a ray for one refresh (about 2 s) from streaming; a tarp's stand-in mesh leaves patches.

## 5. Lamps

- Theirs: up to 128 point / spot lights (flashlights too) **re-drawn with Fox's own light shaders** after D3D12 traced their shadows.
  One shadow value per pixel for all lights together: the ratio estimator of Heitz et al. 2018. 1-8 rays per pixel spread over
  the lights, an edge-aware a-trous blur gated by the penumbra, **no history**. They also clip to Fox's light volumes (Fox only
  lights inside a box / cone, 96 % of a lamp's sphere can be outside). Flashlights cost 0.18 ms of rays at 1440p.
- Ours: screen-space lamp shadows (ADR-0061, march 3 m), off in your INI. No RT lamp shadows were ever shipped.

## 6. How they debug

A **shadow probe** on the centre pixel (what blocks it: model, mesh, flags; where the ray started; the lift), a "shadow ray
starts" view coloured by distance to the game's surface, and logs on change. These found most of their scene bugs (bald heads,
stand-in outfits, helicopter glass). Ours is closer to offline measuring: stability gates on snapshots, path-traced truth,
placed %. Theirs is in-game diagnosis. The two complement each other.

## 7. What this means for us

1. **RT stays archived** (ADR-0060) until you bring it back. This is not a reason to un-archive by itself.
2. **If RT comes back:** the plan would be to port their engine scene (their `engine_scene`, `engine_brush`, `gi_scene`,
   `gi_textures`, MIT) as our W1, before any new GI or shadow design. That removes the view-dependence and leaf-dice problems
   at the source. Their GI recipe (fresh hit lighting, cache at the end, NRD RELAX) is the second step. Gate it with our
   stability harness (`tools/rt_stability.py`), which they do not have.
3. **Useful without RT, today:**
   - **Voxel GI v2 (ADR-0068)**: its stated limit is "the game's voxel world only 44 % complete", because it is filled from
     draws too. Filling it from the engine scene (models + brush + terrain, off screen included) would answer that without
     any rays. HYPOTHESIS until a coverage measure.
   - **Indoor light** (project-ssgi-strength: "the game's flat grey fill replaces warm bounce"): they found the same thing and
     replaced Fox's baked probe light.
   - **Screen-space lamp shadows**: Fox's light volumes (box / cone, not the falloff sphere) and the light list order (by screen
     coverage, stable frame to frame) are free corrections.
4. Cost is unknown for our target: their numbers are from an RTX 5080 and few. Any port gets measured on the 4060 Laptop
   per preset (feedback-perf-reference).
