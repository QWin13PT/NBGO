# Stability bisection card: what makes shadows and GI pop and flicker (~20 minutes)

Build: the diagnostics build of 2026-10-22 (`analysis/lighting_stability_review.md`). It changes nothing on screen compared with
this morning, except: the game's own shadow range is back to the game's (x1), the far ray shadows and the cached map stay off,
the W1 probe is off. It adds two read-outs at the top of developer tools > NOW TESTING:

- **"Game's sun shadow set-up: fade A -> B m, nearest cascade C m ... (changed N times)"**: where the game's own sun shadows end.
  Every change is also written to the log with the time.
- **"Flicker meter: X % of the picture changes per frame"**: in photo mode with the camera still, how much of the lit image
  changes from one frame to the next (shadows, GI, contact shadows, AO; not the sky, not film grain). A perfectly stable image
  reads 0.

| Key | |
|---|---|
| D (menu open) | developer tools |
| Delete | photo mode (tick **Hold this time**) |
| Insert | the menu (LIGHT page: Sun shadows, Contact shadows, Ambient occlusion, Global illumination) |
| F6 | DLAA on / off (high beep = on) |
| End | everything off / on (the game as Fox renders it) |
| Home | snapshot (wait for the beep) |

Spot: daylight, clear weather, somewhere with trees, rocks or buildings 30-150 m away (the outpost from this morning is
fine). GI on RAY TRACED as usual.

## Part A: when does the game's shadow set-up change? (5 min, no photo mode)

Play normally and watch the "Game's sun shadow set-up" line now and then. Do each of these for a few seconds and note
whether the numbers jump and whether the shadows pop at that moment:

1. stand still, then walk, then sprint
2. aim down the sights (and back), then use the binoculars / scope zoom
3. crouch, go prone
4. walk into an outpost and out again (between buildings)
5. call the horse or a vehicle and ride a bit (if handy)

Tell me which of these changed the numbers (the log has the exact times).

## Part B: the flicker meter (10 min, photo mode)

1. Photo mode (Delete), tick **Hold this time**, point the camera at the far shadows / trees and **leave it still**.
2. Open developer tools (D). After ~2 s the flicker line shows a number. Write it down: **baseline**.
3. Change ONE thing, wait ~3 s (keep the camera still), write the number, then put it back:

| # | change | where | number |
|---|---|---|---|
| 1 | nothing (baseline) | | |
| 2 | DLAA off | F6 (F6 again after) | |
| 3 | Contact shadows OFF | Insert > LIGHT | |
| 4 | Ambient occlusion GAME | Insert > LIGHT | |
| 5 | Global illumination SCREEN-SPACE | Insert > LIGHT | |
| 6 | Global illumination OFF | Insert > LIGHT | |
| 7 | Sun shadows GAME | Insert > LIGHT | |
| 8 | Fog and sunbeams: game's fog only | Insert > ATMOSPHERE | |
| 9 | everything off | End (End again after) | |

4. Press **Home** once with everything back on (baseline state).

The meter needs the camera to stay still (moving it restarts the measurement). If a number keeps jumping, note the range.

## What to tell me

The table of numbers, and from Part A which actions made the shadow set-up jump. I read the log for the rest.
