# ADR-0056 T1 card: terrain shadows at every distance, about 15 minutes

Build: the overnight build of 2026-10-21/22 (not deployed yet: I deploy with `tools/deploy.py` once you say the game is
closed). What changed: `analysis/adr0056_progress.md`.

The fix for "terrain shadows seen from afar flicker / vanish when aiming or zooming". The game's own shadow map has no
terrain at all, so until now hills only shaded the land through the per-frame rays, which moved with the view. Now the
terrain shades itself from a world-anchored map round you (built in the background, about 1 s after a load). It's on by
default in **NOW TESTING**.

| Key | |
|---|---|
| D (menu open) | developer tools (the switches below are in **NOW TESTING**) |
| Delete | photo mode: time of day (tick **Hold this time**) |
| Home | snapshot: stand still, wait for the beep |

## Where and when

Afghanistan or Africa, a spot with a **valley or slope that a ridge shades**, seen from 200 m to 1 km+ away. Late
afternoon (**16:30-17:30**) is best: long hill shadows. Clear weather. Water must be on (it is by default: the terrain is
read through the river code).

## 1. Is it running? (1 min)

Developer tools > NOW TESTING > under *"Terrain shadows at every distance (ADR-0056 T1)"*, the grey line should read
**"Terrain shadows: in the light, N level builds, N height bakes, N resets"** with the numbers going up now and then.

## 2. The flicker (5 min)

- Look at the far hill shadows. **Aim down the sights, zoom, move the camera, walk closer and farther** (the same things
  that made them flicker before).
- Expected: hill shadows stay where they are, with a soft edge. They don't blink, crawl or pop when you aim or zoom.
- Then flip *"Terrain shadows at every distance"* **off and on** 2-3 times. Off = how it was yesterday.
- Press **Home** once with the hill shadows in view (I check the shadow map it used).
- Where it still flickers: tick *"Test view: where each sun shadow comes from"* (just below), walk toward the flicker and
  take an **F12** screenshot when it happens. Red = far rays, green = the game's shadow map, blue = terrain (T1), white =
  no answer from the rays (shows lit).

## 3. Close up (3 min)

- Walk into a hill's shadow and out of it. The edge should be where the sun goes behind the ridge, and not on every bump
  of the ground (no dark speckles or stripes on sunlit slopes).
- If you see speckles, try the *softness* slider at 2: tell me if that hides them.

## 4. Water (2 min, if a river is near)

- A river in a hill's shadow should be shaded too, including its sun glints (none in the shade).

## 5. Time slider (2 min)

- Photo mode, drag the time from 16:00 to 18:30. The terrain shadows follow the sun about a second late. When the
  moon takes over (around 18:14), they are briefly off and then come back for the moon.

## 6. Optional: a load (2 min)

- Go to the ACC (helicopter) or Mother Base and back. The grey line should read "no terrain here" while you're there.
  After the load, "resets" goes up by 1 and the shadows are back within about a second. No hills from the last map
  should show up anywhere.

## S1: far shadows from a cached world map (2026-10-22, needs GI RAY TRACED)

- Developer tools > NOW TESTING, first row: *"Far shadows from a cached world map (ADR-0056 S1)"*, on. Its grey line should
  say **"in use"** about a second after loading (or after the sun moved: the time slider).
- Same test as before: far trees and props in clear light, **aim down the sights, zoom, move, walk closer and farther**.
  Their far shadows should no longer flicker or crawl. Flip the switch off and on to compare (off = the per-pixel rays).
- Snake walking in front of far shadows should leave no trail.
- Expected: when a tree's shadow first appears or changes, it does so once (the map refreshes about once a second), not
  every frame.
- Press **Home** once with far shadows in view.

## If something looks broken

Untick *"Terrain shadows at every distance"* (or press End for the game as Fox renders it) and tell me what you saw.
Expected once after this deploy: a freeze of a few seconds when the water starts (at load, or at the first river), while
the river shaders rebuild for the new terrain shadow. After that they come from the cache.

## What to tell me

Only what looked wrong: flicker, speckles, shadows in the wrong place, a stutter, or a moment where shadows vanished.
Off looking better than on is worth a line too.
