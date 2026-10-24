# ADR-0056 W1: the persistent ray world, build plan

2026-10-22. Human, after S1 still popped and RTGI flickered: "Make it stable now: S1 and the far ray shadows off by default,
the game's own shadow map extended (N1, try 1.5x), T1 stays. Then start W1 (the persistent ray world) for RTGI and far shadows."

## Why W1 is the foundation

Every ray effect so far traces **this frame's draws**: what the camera sees, at the detail level and culling of this frame
(stream-out of the G-buffer draws; the old persistent table keeps only static one-sided triangles keyed by their vertices, so
no trees). A tree culled for a frame vanishes from every ray; a detail-level switch changes every shadow and bounce it takes
part in; anything behind the camera does not exist. The far rays (R2a), the cached map (S1, re-traced from this scene as the
sun moves) and RTGI v2 all inherit that: pop-in and flicker that no filter on top removes. W1 keeps one copy of every static
object, whatever this frame drew, so the rays see the same world from one frame to the next.

## What the recon settled (`analysis/adr0056_w1_recon.md`)

- Object key = (index buffer + range, world translation from `cVSObject` rows 4-7, to 10 cm): unique per object on two
  captures; the CPU sees the translation at `Unmap` before the draw (the motorcycle layer's hook).
- Static or moving = Fox's own object-velocity pass (only moving objects are drawn there); bone palettes are useless.
- Fox's sun-shadow pass draws 40-60 casters near the player that the G-buffer does not (off screen): free off-screen casters.
- Instanced vegetation / scatter carry world rows per instance (later step).

## Steps (each behind a switch, offline-tested, A/B in game)

1. **W1a, key probe in game (built, log only, `[lighting] w1_probe`)**: every 30 s, 0.5 s of G-buffer, velocity and shadow
   draws keyed; logged: objects, places, places with 2+ meshes (detail levels), share drawn every frame, velocity objects in
   the G-buffer set, shadow-pass objects not in it. Gate: >= 95 % of objects with a position drawn every frame while in view;
   velocity objects = the moving ones (characters, vehicles); detail-level switches visible as 2+ meshes at one place.
2. **W1b, object registry (CPU)**: per draw that the ray capture streams (G-buffer, and the sun-shadow pass), the object key,
   static / dynamic (in last frame's velocity set = dynamic), and its range in the stream-out buffer; a per-pass list of draw
   records (key, first triangle, triangle count, flags) uploaded with the triangles.
3. **W1c, the world (GPU)**: an object table (key -> arena range, flags, last pass seen, place) and a triangle arena (world -
   E0). A static object drawn this pass: inserted, or its range rewritten (wind sway kept current); one mesh per place (a new
   mesh at a place replaces the other: one detail level at a time). Not drawn: kept. Removed when its place is seen and it is not
   drawn there (the old carve rule, per object), past the radius, or after a long age. Dynamic objects never enter it.
4. **W1d, the scene**: TLAS instance 0 = this frame's dynamic objects and draws without a key; instance 1 = the W1 arena (BLAS
   rebuilt every few passes, as the old table's). The old per-triangle table archived (developer tools only).
5. **W1e, off-screen casters**: the sun-shadow pass's draws streamed too (casters only, no G-buffer material).
6. Then **S1 on W1** (its refresh stops flipping: the casters do not come and go) and **G1: RTGI v2 on W1** (rays hit the same
   world every frame; leaves already keyed by position).

## Gates

- Stability harness (`tools/rt_stability.py`, extended): two frames with different culling / detail levels give the same W1
  world (object count and triangle hash); RTGI and S1 change <= 0.5 % of pixels on churn and camera moves.
- Off-screen: a building behind the camera keeps shading the ground in front (the camera turned 180 deg).
- A soldier who walks off leaves nothing behind (dynamic objects never kept).
- Cost recorded per step (memory: the arena sized from the probe's object / triangle counts).
