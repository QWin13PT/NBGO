# Screen-space GI v2 (ADR-0066): plan for approval

Status: PROPOSED 2026-10-25. S0 done 2026-10-25, PARTLY PASSED (ADR-0066 amendment 1): bitmask + adaptive AO
Fox x T^(1 + 3 (1 - T)) + bounce = main median 38 % placed at level 1.13x vs today's 25 %, 1.59x; better outdoors, equal in
the rooms, worse in the Mother Base alley. Human, after the probe GI's Mother Base / Africa test: "Is nto working propelrly (check last
captures). Lets instead just have a screenspace solution like mcflypg and in the future we work on a path tracing version. For
off screen we rely on vanilla." No game code yet.

## In plain words

One screen-space pass gives the bounce light and the shading of corners and gaps, in the style of Pascal Gilcher's (Marty
McFly's) RTGI: rays from each pixel over the picture's depth, light taken from the picture itself, many rays gathered over a few
frames so it stays clean. Whatever the screen cannot know (off screen, behind things, beyond the reach) keeps the game's own
ambient light. The probe GI is archived (kept, off). A path-traced version is a later, separate step.

McFly's RTGI is closed source, so this is our own build from published methods. Much of it already exists in the plugin: our
screen GI (SSILVB, `ssilvb_cs.hlsl`) is a port of SSRT3 (MIT) of the 2023 "visibility bitmask" method, the same family. What it
lacks is what makes RTGI look rich: gathering over frames with motion vectors, a longer reach, a stronger bounce, and one clean
way of mixing with the game's ambient.

## What exists today (VERIFIED)

- **SSILVB** (`[gi]`, on in your install, intensity 1.5, 5 m, 20 steps, 4 slice rotations, multi-bounce 0.5): half res, this
  frame's light buffers; no temporal gathering ("no reliable motion vectors" when written); multi-bounce reads last frame's
  result at the same screen spot (no reprojection). Output t14 rgb (bounce), a (occluded share: the bitmask AO).
- **The GI target t14** = 0.6 x SSILVB + the voxel GI (`[voxel_gi] rt_gi`, 0.3); SSILVB is only 1.4-3.1 % of it (FINDINGS
  2026-10-23): today's visible bounce is mostly the voxel GI.
- **AO**: the combine multiplies the ambient by the game's AO slot x the bitmask AO (source 2). In the Mother Base alley that
  is x 0.36 (0.82 x 0.42) and it, not the bounce, makes "the previous GI" darker than vanilla (FINDINGS 2026-10-25).
- **Truth in that alley** (path tracer): vanilla 1.89x, today's mix 1.38x, the offline probes 1.01x.
- **Screen-only, measured offline 2026-10-24** (`tools/gi_screen_only.py`, rooms): best 33-36 % of the pixels within 25 % of
  the truth; turning a third of the room off screen changes the light by > 3 % on 27-31 % of the rest. This is the price of
  "off screen = vanilla", accepted by you.
- **Motion vectors exist now**: Fox's object-velocity pass (used by DLAA) and Fox's previous-frame matrices in the scene
  constants (FINDINGS: the velocity VS reads them), so history can follow the camera and moving objects (LIKELY usable; S1
  checks it).

## Design

1. **Rays**: keep the visibility-bitmask march (deterministic per frame, stable) and turn its slice rotation per frame; history
   gathered over frames adds directions without noise. Reach up to ~15 m (distance-scaled steps). S0 also scores a stochastic
   ray-march variant (McFly-style rays) on the same scenes; the better one is built.
2. **Light at a hit**: this frame's diffuse light x albedo at the hit pixel (sun, lamps, the game's ambient), plus the bounce of
   last frame's result there, reprojected (more bounces over time).
3. **Mix with vanilla, one rule**: ambient = Fox's ambient x T + B. T = the share of each pixel's hemisphere the screen found
   open (cosine-weighted; this is the AO, replacing today's two stacked AOs), B = the bounce. Off screen and beyond the reach the
   rays count as open, so the game's ambient stays there.
4. **Time**: reproject history (camera from Fox's matrices, characters / vehicles from its velocity target), reject it on depth /
   normal changes (disocclusion), clamp it to the neighbourhood, blend ~0.3 s whatever the frame rate.
5. **Clean-up**: an edge-aware spatial filter (depth / normal guided, 2-3 passes), then today's edge-aware upsample.
6. **What else turns off in this mode**: the voxel GI and near-field bounce (the screen pass owns the bounce here, no double
   counting); probe GI archived. Today's GI stays selectable as it is (keep old work).
7. **Menu**: Developer tools > NOW TESTING "Screen-space GI v2", off by default; once you approve the look it becomes the
   Global Illumination choice in the Light menu.

## Steps and gates

| step | what | in game? | gate |
|---|---|---|---|
| **S0** offline | in `tests/emu/gi_emu.cpp` (the plugin's own shaders on snapshot inputs): the new mix rule, many rotations gathered (stands in for time), the stochastic variant; scored against the path tracer on the 7 traced snapshots (Mother Base alley, 2 rooms, tent, 3 outdoor), plus the off-screen (a third blanked) and noise tests | no | beats today's mix on level and placed in most scenes; off-screen change no worse than today's |
| **S1** in game | the pass with history + motion vectors + filter + the mix, NOW TESTING, off by default | **yes** | in-game flicker meter (photo mode, still): at most +0.5 % of pixels > 3 % vs off; GPU cost logged (target <= ~1.5 ms at 1440p on the laptop) |
| **S2** tuning | your A/B in rooms, alleys, open ground; strength / reach / AO share | yes | your verdict |

## What can go wrong (said plainly)

- **Turning changes the light**: anything that leaves the screen falls back to the game's ambient (measured above). Accepted.
- **Thin things** (poles, fences, leaves): the depth buffer has no thickness; light can leak behind them or be blocked wrongly.
- **Ghosting** where motion vectors are missing or wrong (fast characters, particles); the history rejection limits it.
- **Indoors** the game's fill is ~3.8x the true bounce (2026-10-24 rooms): the screen pass only darkens it where it sees
  walls; rooms will stay brighter than the truth where the walls are off screen.

## What I need from you

Approval to run S0 offline (no game code), and of the mix rule (Fox x T + bounce, one AO) as the starting point.
