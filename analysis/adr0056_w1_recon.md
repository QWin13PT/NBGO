# ADR-0056 W1 recon: one key per object for the persistent ray world

2026-10-22 night, read-only (no game run). Question: what can the plugin see at a draw that names the object, frame after
frame, so the persistent ray world v2 can keep **objects** (a tree that sways keeps one entry, a soldier who walks never leaves
a copy, a rock that changes detail is never kept twice), instead of today's triangles keyed by their vertices to 1 cm?

Tool: `tools/rdc_object_identity.py` (RenderDoc, headless; per G-buffer draw: VS, buffers + index range, instancing, input
layout, cull mode, cVSObject rows, the bone palette, per-instance world rows). Output `analysis/frames/rdc_objid_<capture>.txt`.

## Today (ADR-0042 step 1c, `rt_world_cs.hlsl`)

- Every static triangle of the frame's G-buffer draws (stream-out, flag 1 / 2) goes into a 1M-slot GPU hash table under a key
  of its three vertices quantised to 1 cm (world - E0). Refreshed when drawn again, carved when its place is seen and not
  redrawn, or past the radius / age.
- Flag 3 / 3.5 (any VS whose layout has bone weights) is never kept: **69 % of the ray triangles** (2026-10-21), trees and most
  props among them, so they cast nothing once off screen.
- A triangle that moves at all (wind sway, an animated part) gets a new key every frame; a detail-level change leaves the old
  level's triangles wherever their place is not seen (behind the camera: both levels shadow).

## Facts (africa_water.rdc, 1066 G-buffer draws)

| kind (by draw) | draws | objects | triangles |
|---|---|---|---|
| single, static layout | 471 | 471 | 88 k |
| single, bone-weight layout | 423 | 423 | 74 k |
| single, bone-weight layout, two-sided | 102 | 102 | 26 k |
| instanced, two-sided (grass `1bd79dce`, bushes `542615b3`) | 70 | 7 201 | 116 k |

1. **The bone-weight layout says nothing about motion.** It is Fox's shared vertex format: the VS with the most draws besides
   the terrain (`137b180ce1d232e3`, 138 draws, one-sided) is a prop family drawn object by object with a `VSBones` buffer, the
   same mesh (index buffer + range) at many places (e.g. 174 indices from 1410 at (-350.6, -3.3, 161.7), (-310.2, -2.6, 119.8),
   (-320.2, -3.6, 89.1) ...).
2. **Every non-instanced object draw has its world matrix in `cVSObject`** (b5, 208 B): rows 4-7 = world 3x4, translation in
   column 3 (VERIFIED for skinned draws by the motorcycle recon, here for the prop family too); row 9 = eye. The terrain VS
   (`d5c49820e663fd0e`, `63e7f14d2ee6a980`) has identity rows 4-7 (its tiles are placed by rows 9-11): terrain is T1's.
3. **(mesh, world translation to 10 cm) is unique per object**: 3 263 objects keyed, the only repeated keys are the terrain's
   identity-matrix tiles. 339 meshes for 1 066 draws: 120 meshes are drawn more than once (847 draws) at different places.
4. **Instanced vegetation carries its world rows per instance** (TEXCOORD2..4, slot 3, as FINDINGS "grass"): `542615b3` draws
   14-60 bushes a draw; `889002aa` draws single instances that way (instance streams, 1 instance, no `cVSObject` position).
5. Positions holding more than one mesh: 173 of 2 830 = multi-part objects (a building's pieces, a tree's trunk + crown) or
   two detail levels.
6. **The plugin already sees both uploads on the CPU** at `Unmap`, on the recording thread, just before the draw:
   `mgsvcs_bike.h` `bike_on_unmap` reads every 208-byte `cVSObject` (world rows 4-6) and the 3072-byte `VSBones` palette (32
   bones 3x4 model space at 0, previous frame at 1536). So the object's world matrix and its pose are known **at the draw,
   on the CPU**, with no GPU read-back.

7. **The bone palette cannot say "static".** No palette is at identity (props keep their parts' rest pose in the bones: entries
   up to 1.9 off identity), and in the G-buffer pass the "previous frame" block at +1536 differs from the current one for
   every draw (max 1.79), props included: that block is only meaningful in the velocity pass, and slots past the mesh's own
   bones hold whatever the buffer held before (some read 1e22). Hashing the palette per object would be noise.
8. **Fox's shadow pass draws casters the camera does not see.** africa_water (2048 atlas, 269 shadow draws): 108 caster
   objects, 43 of them not in the G-buffer at all (off screen): 8 / 9 / 20 / 3 / 3 within 0-25 / 25-50 / 50-100 / 100-200 /
   200+ m. The same (index buffer, range, world position) key matches across the two passes (65 of 108), so W1 can also be
   filled from the shadow pass: behind-the-camera casters near the player, for free. phase2a_field_exhigh (8192 atlas, 359
   shadow draws): 184 caster objects, 57 off screen (5 / 19 / 28 / 5 / 0 by the same distance bins).
9. **Fox's object-velocity pass is Fox's own "this one moves" list.** It draws only moving objects: in both captures none of the
   static prop families (`137b180c`, `8a36e7a1`, `a51efa9c`, `2a104f77`, `3e210277`, `7bb2fe7d`, `8563cee2`, `1cbc193d` ...,
   hundreds of objects, most with bone-weight layouts) is in it; the character / vehicle families are (`18d0a0d7` 12 of 12 and
   24 of 24, `2c3c90fe`, `4a96768b`, `624a2857`, `428cf96d`, `403727cb` all moving). A family used by both (`a2e70cc2`: 69 static
   + 6 moving, 53 + 5) is split correctly per object. Matching key = (index buffer + range, world position to 10 cm): 64 of
   111 (Africa) and 62 of 168 (field) velocity draws match a G-buffer object; the rest sit 190-360 m or ~1.8 km away (moving
   things outside the G-buffer's view or another level of detail), 60-65 within 10 m (Snake, the horse or the bike).
10. Field capture: Fox's scattered rocks / stones are instanced one-sided (`f04c2b66`, 18 draws, 1 711 instances, **328 k
   triangles**: the largest single source); grass `1bd79dce` 9 834 instances. Instance world rows read as in fact 4.

## Design that follows (W1, for the build step)

- **Object key, CPU, per draw** (`vx_after_draw` / `rt_stream_draw`): hash(index buffer, its offset, vertex buffer 0, its
  offset, first index, base vertex, index count) = the mesh; + the world translation from this thread's last `cVSObject`
  upload, quantised to 10 cm (+ the rotation's first row, so two props at one spot differ). Instanced draws: the instance's
  world rows (copied from Fox's instance buffer range into a per-draw record on the GPU; the instance = triangle ordinal / its
  triangles, the stream-out writes them in order) - later; first single draws.
- **Static or not = Fox's own answer**: an object key drawn in Fox's object-velocity pass in the last ~2 s is dynamic (kept
  only in the per-frame scene, as today); every other object is static and kept, bone-weighted props and trees included. The
  velocity pass comes after the G-buffer, so the G-buffer draw reads last frame's set (a moving object changes its key as it
  moves anyway). The palette is not used (fact 7). A tree that sways keeps one entry whose triangles are rewritten when drawn.
- **Off-screen casters**: also insert Fox's shadow-pass draws (fact 8) with the same key; they carry no G-buffer material, so
  they are casters for sun / sky / bounce occlusion only until seen.
- **One detail level per object**: per position (10 cm) keep the mesh drawn last; a different mesh at the same position
  replaces it (no two levels at once); multi-part objects keep every part drawn in the same frame.
- **Storage**: objects, not triangles: an object table (key -> triangle range in a persistent arena, its flag, last frame
  seen, its world matrix) + the arena (world - E0). Refresh = rewrite its range when drawn (sway included), carve as today
  (place seen and not redrawn), radius and age as today. Triangles get their object's id in a second stream-out buffer (the
  ray triangles' 16-byte layout stays), so leaves' choices can be keyed by object + triangle, never by this frame's list.
- **Leaves / cards**: per-card opacity keyed by world position (as `SunCasterFixed`), until UVs + textures exist.
- **Gate (ADR-0056)**: off-screen occlusion kept when the camera turns 180 deg; coverage vs the snapshot geometry; the stability
  gate on the sun and RTGI results; the moving-draw test (a soldier walking behind the camera leaves nothing).

## Still to check (in game, a log-only probe)

- Do index / vertex buffer pointers and offsets stay the same frame to frame for a static object (streaming may move meshes
  in a shared buffer)? Probe: log (mesh key, translation) for 120 frames standing still and while walking; count keys that
  change, and the velocity set's size.
- The velocity-pass rule on a soldier who stands still for a minute, then walks off behind the camera (must leave nothing).
- Memory and insert cost with the shadow-pass casters added (africa: +43 objects / ~11 k triangles; field: +57 / ~12 k).

## Next

W1 build, behind a NOW TESTING switch (off at first), as `rt_world` v2 beside today's table: the CPU object key + velocity
set first (log-only probe in game), then the object table and arena, then the shadow-pass casters; gates as above. S1 (cached
far sun map from W1) after it.
