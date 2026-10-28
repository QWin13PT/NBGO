# GI flicker + Eye adaptation OFF card (~15 minutes)

Build: 2026-10-22 afternoon, after the bisection ("Its the gi that flickers. also now the distant shadows are not working
properly"). What changed since the diagnostics build:

- **Far ray shadows are back on** (they were off for an hour): object shadows past the game's own shadow map (it ended at
  52 m at the outpost) come from the rays again. The cached map (S1) stays off.
- **Eye adaptation has a third choice, OFF**, with an **Exposure** slider (Insert > LIGHT > Advanced > EXPOSURE, in camera
  stops: 0 = a clear day as the game shows it, +1 twice as bright). With OFF the brightness never moves by itself.
- **A new log line in photo mode**: what the ray-traced GI gets as input each second (triangles, adaptive probes, light
  memory cells). With a still camera these should not change; if they do, that is where the GI flicker comes from.
- The shadow set-up logger only follows the player's camera now (it was also logging other views).

| Key | |
|---|---|
| Insert | the menu (LIGHT page) |
| D (menu open) | developer tools (NOW TESTING at the top: the flicker meter line) |
| Delete | photo mode (tick **Hold this time**) |
| End | everything off / on |
| Home | snapshot (wait for the beep) |

Spot: daylight, clear weather, the outpost from this morning (trees, rocks or buildings 30-150 m away).

## Part A: distant shadows (3 min, no photo mode)

1. Look at trees, rocks and buildings 60-150 m away. Do they cast shadows again?
2. Walk slowly toward them. Do those shadows pop, flicker or swap as you get closer (around 50 m, where the game's own map
   takes over)?

## Part B: Eye adaptation OFF (3 min)

1. Insert > LIGHT > Eye adaptation: **OFF**.
2. Look from the sky to the ground and back, and into a shaded doorway. The brightness should not drift at all.
3. Insert > LIGHT > Advanced > **Exposure**: find the value that looks right to you in daylight (write it down).

## Part C: the GI flicker, narrowed down (8 min, photo mode, camera still)

Photo mode (Delete), tick **Hold this time**, point the camera at something in shade near sunlit ground (bounce light
visible), leave it still. Open developer tools (D) and read the **Flicker meter** line after ~3 s for each row. Change ONE
thing, read, put it back.

| # | change | where | meter |
|---|---|---|---|
| 1 | nothing (Eye adaptation as you normally play) | | |
| 2 | Eye adaptation OFF | Insert > LIGHT | |
| 3 | Global illumination OFF | Insert > LIGHT | |
| 4 | Light memory: relight every N frames = **8** (back to 2 after) | D > LIGHTING V1 > RT STAGE: RTGI v2 | |
| 5 | Light memory: rays per cell = **16** (back to 4 after) | same place | |
| 6 | Steady rays OFF (back on after) | same place | |

Then press **Home** once with everything back on.

## What to tell me

Part A: are far shadows there, do they pop as you approach? Part B: does OFF hold still, and the Exposure value you liked.
Part C: the six meter numbers. I read the ray-input lines and the shadow set-up lines from the log.
