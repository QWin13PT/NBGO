# RTGI v3 A/B card (V3-2, ~20 minutes)

Build: 2026-10-23, ADR-0058 step V3-2. The redesigned ray-traced GI (round 3, Balanced preset) is in the game for the first
time, **off by default**, so you can switch between it and RTGI v2 (today's GI) at the same spot and compare.

What it is: RTGI v2 puts its light probes on a grid fixed to the screen and starts them from zero every frame, so the light
can swim or crawl when the view moves. v3 keeps its probes on the surfaces in the world; each one gathers its light a few
rays at a time and keeps it. Offline (six snapshots, against a path-traced truth) it was as accurate as v2 or better
everywhere, 10-100x steadier standing still and walking, and cheaper. Nobody has seen it in the game yet: this card is that
test.

Known limits of this first version:

- Everything still runs 2-3 frames behind the screen, like v2 (the next step moves part of it onto the current frame).
- Moving characters use a coarser light (the light volume + the contact pass). Offline that path alone was 9-10 % too bright
  and less exact than the probes. Part E checks how it looks on Snake.
- The game's velocity map also marks trees swaying in the wind, so those trees take the coarser light too.
- The first switch-on makes ~300 MB of video-memory buffers: expect **one short hitch**.

| Key | |
|---|---|
| Insert | the menu |
| D (menu open) | developer tools: **NOW TESTING** at the top |
| Delete | photo mode (tick **Hold this time**) |
| End | everything off / on |
| Home | snapshot (wait for the beep) |

**The switch:** Developer tools > NOW TESTING > first line, **"RTGI v3: surface probes fixed in the world, in place of RTGI
v2"**. Under it: the **characters** switch and the **RTGI v3:** status line. Global illumination must be RAY TRACED (as you
normally play).

## Part A: does it start (2 min)

1. Daylight, anywhere outdoors. Tick the RTGI v3 switch.
2. Read the **RTGI v3:** line. It should say **running: X ms on the GPU | surface probes ... | ... pixels on moving objects**.
   Write down X.
3. Look around for 10 s. Anything black, white, flat grey or blinking?
4. Untick, tick again a few times. Any hitch after the first one?

## Part B: standing still (4 min, photo mode)

Photo mode (Delete), tick **Hold this time**, an open field or the outpost at midday, something in shade near sunlit ground.
Keep the camera still and read the **Flicker meter** (NOW TESTING, under the v3 lines) after ~3 s each time:

| # | state | flicker meter (> 3 %, > 10 %) |
|---|---|---|
| 1 | v3 OFF (RTGI v2) | |
| 2 | v3 ON | |
| 3 | End (everything off) | |

## Part C: moving (5 min, no photo mode)

At the outpost (buildings, rocks, trees within ~30 m), do each with v3 OFF, then ON:

1. A slow turn on the spot (5 s for 90 deg).
2. Walk slowly past a wall or a rock.
3. A fast 180 deg turn.
4. Aim down the sights, then the binoculars.

Look for: light that swims, crawls or boils on walls and the ground; a bright or dark strip at the screen edge after the fast
turn; the shade changing when you aim or zoom.

## Part D: inside (4 min)

A shed, hut or room with a door (Afghanistan) or a building at the outpost:

1. Stand inside, v3 OFF / ON: the colour of the light in the room, the corners, anything glowing that should not.
2. Walk in and out through the door with v3 ON: does the room light come in slowly, pop, or look right at once?

## Part E: characters (3 min)

Snake next to a sunlit coloured wall, or soldiers walking past:

1. v3 OFF / ON: does Snake (or a soldier) look too bright, too dark, or blotchy compared with v2 and with the ground next to
   him?
2. With v3 ON, untick and tick **"RTGI v3: moving characters take the light volume"**. Which looks better on Snake, and does a
   trail or a dark patch stay behind where he walked with it off?

## Part F (optional, 2 min): night

A campfire or a lamp at night: v3 OFF / ON, the warm light on the ground and walls round it.

Then press **Home** once with v3 ON (and once with it OFF, at the same spot) wherever something looked wrong.

## What to tell me

- Part A: the **X ms**, and whether it started cleanly (any black / white / blinking, how long the first hitch was).
- Part B: the three meter numbers.
- Part C: per test, better / same / worse than v2, and what you saw.
- Part D and E: better / same / worse, what you saw; for E, which characters setting you prefer.
- Overall: keep v3 on for your normal play, or not yet?

I read the `RTGI v3` lines in the log (every ~10 s: probe counts, GPU time) and the snapshots.

**Rollback** if anything goes badly wrong: untick the v3 switch (it is off at every start unless you set `rtgi3 = 1`). The
whole build: `python tools\deploy.py --rollback`.
