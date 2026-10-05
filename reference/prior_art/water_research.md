# Water: review of everything so far + research on the best approach (2026-10-05)

Context: ADR-0031 (water). Human asked (2026-10-05, after the 3rd river test) for a full review and
research before testing again. This note is the basis for the next ADR amendment.

## 1. What we know (evidence)

| Topic | Fact | Evidence |
|---|---|---|
| Fox ocean | `Primitive_TppFourierOceanHQ` — a 64x64 FFT ocean on 312.5 m tiles, VS displaced; PS hand-tuned colours, Fox fog + TppTonemap + gamma in-shader | asm debug names, `rdc_water_water_ocean_mb.txt` |
| Sky | not in the frame when the ocean draws | pre-ocean replay frame (`replace_water2_ocean_mb_41099_pre.png`) |
| Our ocean | runs in-game (2 sessions, no errors), 3D grid replaces Fox tiles; human: "replaced, can be improved" | log 2026-10-05 11:58, human |
| Ocean cost | FFT 0.17 ms, ocean draw 1.7 ms (0.9 without SSR), RTX 4060 1440p | `tests/run_water_preview.bat`, bench_report.md |
| Fox river shaders | **13 variants** from one generator: `TppPrimRiverTl` (+Hnm, +Rpl, +HnmRpl), `Ol`/`OlHnm` (overlay = whitewater layer), `ModelSh`/`ModelShd`/`ModelShHnm` (+Rpl), `Downwash`/`DownwHnm` (waterfalls), plus `fox3dfw_water_cover` | plugin asm dump `src=` names (table below) |
| River draws | `DrawIndexed`, **triangle lists**, 30-255 indices per mesh, VS outputs world position (TEXCOORD4) + TBN (TEXCOORD6-8) | RenderDoc EID 35744-35808 |
| River base shading (ours, sim off) | renders cleanly when replayed with the in-game settings; in-game "not sure it is better than Fox" | `replace_water_river_afegan_35887_ours_emu.png`, human image 11 |
| River simulation (W9) | in-game: large foam sheets (white in sun, dark in shadow) | human images 5-10 |

River shader variants (hash -> Fox source):

| Hash | Fox shader | Replaced |
|---|---|---|
| ac5ca67fc05aac36 | PrimRiverTlHnmRpl (near: high-quality normal map + ripples) | yes |
| b1c7dd688928e3c6 | PrimRiverTlRpl | no |
| 14fce022f2506642 | PrimRiverTlHnm | no |
| f6eec3b1d0aefa41 | PrimRiverTl | no |
| e6fc5fe20701a7cc / 88af33e9d8d49984 | PrimRiverOlHnm / Ol (overlay, whitewater) | no |
| 3f1382f695e69a73 / d0439147d2444e49 / 063aedda718a9b49 / a7f926bb5a2ec8a6 | RiverModelShd / ModelShHnm / ModelShdRpl / ModelShHnmRpl | no |
| 442ec0183fbaa93f / 4405c4f6df517ae9 | PrimRiverDownwash / DownwHnm (waterfalls) | no |
| ffb6ee165c26f1ee | fox3dfw_water_cover | no |

The four `Tl` variants bind the same inputs (t0-t5, t12-t14; the `Rpl` ones add t6 ripple) and have the
same 10-element input signature: one shader with `HAS_RIPPLE` / `HAS_HNM` switches covers them.

## 2. What went wrong, and why

1. **"Draw distance is bad" (rivers)** — we replace only `TlHnmRpl`. Fox switches river sections to other
   variants (very likely `TlRpl` / `Tl` at distance, `ModelSh*` for small streams), which stay Fox:
   our near water meets Fox's far water. (VERIFIED: hash table; LIKELY: which variant is used where.)
2. **Navy patches + white sheets, 1st/2nd test** — contact marks counted shallow riverbeds as obstacles
   (fixed); foam in shadow lit by a wrong ambient (fixed: Fox's `c1 + N.y * c0`).
3. **Foam sheets with the river simulation (3rd test)** — root cause **not confirmed**. GPU experiments
   (tests/water_swe_gpu_test.cpp) rule out two suspects on a synthetic river:
   - spin-up (cells start dry): foam stays at 0.4 % mean;
   - noisy Fox flow targets (up to 200 % noise): foam 3 % mean, no sheets, no NaN
     (an earlier NaN came from the test's own float-to-half converter).
   Remaining suspects, all specific to real terrain: (a) the bed cache keeps the *highest* geometry in a
   band around the surface, so reeds / grass / Snake / bank overhangs become obstacles; (b) a wrong Fox
   surface height (overlapping meshes, waterfall tops); (c) a NaN from real data: on GPUs `min(NaN, 1)`
   returns 1, which renders as solid foam (shader guard added). **The End-key dump answers this.**
4. **"No real geometry change, interaction hard to see"** — correct by design: we only re-shade Fox's
   flat, coarse river meshes. Everything "3D" so far was normals and foam.

## 3. How the reference systems do it (research)

| System | Water model | Ground / bathymetry | Flow | Interaction | Foam | Surface |
|---|---|---|---|---|---|---|
| **Fluid Flux** (UE) | 2D shallow-water equations on render targets (128-1024^2), velocity RG, depth B, foam A | **top-down scene capture** into a heightmap; tags hide actors (e.g. foliage) | **emerges from the simulation** (ground + fluid slope -> pressure -> velocity); no authored flowmap; meshes can be baked with flow in vertex colour | modifiers (add / adjust / set water, velocity) attached to characters, boats | turbulence, advected by velocity, dissipates | dense grid / baked mesh with **vertex displacement** from the height target |
| **Crest** (Unity) | FFT/Gerstner + multi-resolution **dynamic waves** (wave equation), damping 0.05, Courant 0.7, 60 Hz | **top-down depth cache** | separate flow sim; transports waves/foam, not wave direction | sphere-water interactions | wave pinch + **shoreline only below a max depth** + fade rate, 30 Hz | LOD geometry, displaced |
| **Chentanez & Mueller 2010** (NVIDIA) | SWE, any terrain slope/depth, valley river with rocks, cliffs, waterfalls; + particles for spray/foam | heightfield terrain | from the solver | rigid/soft bodies | particles where the surface breaks | heightfield mesh |
| **KWS2** (Unity) | FFT ocean + dynamic flow simulation around the player (feature list; code not read) | probably depth capture | simulation | dynamic | flow-advected | tessellated / LOD |
| **Valve flow maps** (Vlachos 2010) | none (artist flow map) | - | flow texture | - | - | normal maps scrolled by flow, **two phases half a period apart** to hide resets |

Common pattern: (1) a **complete ground heightmap** from a top-down capture, (2) **flow comes out of the
simulation**, not from an authored scroll, (3) interaction through **explicit sources** at known object
positions, (4) foam from turbulence / obstacles / breaking, *not* from shallowness (Crest's shoreline
foam has a small max depth), (5) the surface is **real displaced geometry**, (6) fixed simulation rate
with damping / Courant limits.

## 4. What MGSV lets us do (constraints)

- No second scene render -> **no top-down capture**. Options: the depth buffer (only what is on screen,
  learned over time) and possibly **Fox's terrain heightmap** (recon: a first search of the river capture for draws with
  `NewTerrain_SelfShadow(_ln)` found none — those are shadow-pass shaders; the main terrain shader is still
  to be identified before we know whether a height texture is reachable).
- No object positions (Snake, boats) on the CPU -> interaction must come from the depth buffer, Fox's
  own screen-space **ripple texture** (river `Rpl` variants, t6, 512x288; human image 10 shows its rings
  around Snake), or the bed cache seeing a moving obstacle.
- Fox river meshes are **triangle lists** -> **hardware tessellation is possible**: subdivide Fox's own
  river meshes near the camera and displace them. Coverage, UVs, TBN and Fox's flow direction stay exactly
  Fox's; no seams, no holes, no separate grid that must guess where water is.
- Fox's physics never sees our water (visual only).

## 5. Recommended approach (rivers)

In this order, each step validated offline before an in-game build:

1. **Cover every river variant** (`Tl` family first, then `Ol`, then `ModelSh*`; `Downwash` keeps a
   waterfall look). Fixes the near/far mismatch. Small.
2. **Diagnose the simulation on real data** — End-key dump -> `tools/water_dump_view.py` -> replay the
   real bed / surface / flow through the solver offline until foam and flow look right.
3. **Simulation rework, per the reference pattern:**
   - flow from the solver: drop Fox velocity *targets*; pin only the water *level* softly to Fox's surface
     (its downhill slope drives the flow, as in Fluid Flux);
   - obstacles only where geometry rises clearly above the surface (bed > surface + 0.1 m) and persists
     (rejects thin foliage blades and one-frame noise);
   - positivity-preserving fluxes (scale a cell's outflow so it can never drain below zero), velocity
     clamped to a Courant limit, fixed 60 Hz sub-steps, damping;
   - foam only from: water hitting an obstacle (flux into a wall), turbulence (velocity curl / gradient),
     hydraulic jumps (steep surface gradient), waterfall impact, and a *thin* shoreline (< 5 cm);
     dissipation like Crest's fade rate;
   - NaN-proof everywhere.
4. **3D surface: tessellate Fox's river meshes** within ~40 m (hull/domain shaders, factor by distance),
   displace by the simulated surface perturbation + flow-advected small waves (Vlachos two-phase) + Fox's
   ripple texture; fade to flat with distance so far meshes match. This is the "Crimson Desert / Fluid
   Flux" look within our constraints.
5. **Interaction:** wakes from moving obstacles in the bed cache + Fox's ripple texture as displacement.
6. **Ocean** (human: "can be improved" — needs specifics): sky reflection from the previous frame's sky,
   strut/shore interaction from the same obstacle logic, wind strength / rain from weather recon.

Effort: step 1 one session; 2-3 one or two sessions (needs one dump run by the human); 4 two sessions;
5-6 later. Risks: tessellation state on Fox's draws (must restore HS/DS/topology exactly), terrain
heightmap may not be reachable (then depth-only bed), foliage still fooling the bed cache.

## Sources

- Fluid Flux documentation: https://imaginaryblend.com/2025/01/10/fluid-flux-documentation/
- Crest ocean simulation docs: https://crest.readthedocs.io/en/4.15.1/user/ocean-simulation.html
- Chentanez & Mueller, Real-time Simulation of Large Bodies of Water with Small Scale Details (SCA 2010):
  https://matthias-research.github.io/pages/publications/hfFluid.pdf (PDF not parsed here; summary from
  the abstract / Eurographics listing)
- Vlachos, Water Flow in Portal 2 (SIGGRAPH 2010):
  https://cdn.akamai.steamstatic.com/apps/valve/2010/siggraph2010_vlachos_waterflow.pdf
