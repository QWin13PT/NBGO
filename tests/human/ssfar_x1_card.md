# Screen-space far sun shadows card (ADR-0061 X1, ~10 minutes)

Build: 2026-10-23. What is new: one switch, **off by default**, at the top of Developer tools > NOW TESTING: **"Far sun shadows
from the screen (ADR-0061 X1)"**.

What it does: past the game's own shadow maps (~100-150 m) nothing but the terrain casts a sun shadow. With the switch on, the
contact shadows' screen-space search runs again with a longer reach. From 80 m on, buildings, rocks and trees that are on
screen shade the land behind them.

What the offline test said: on the canyon snapshot at 100-200 m, 72 -> 82 % of the far shade is right. Its gate was 90 %, so it
was built only so you can judge it. Most missing far shadows appear, with about 4 % new false ones. It costs ~0.7 ms on this
laptop. Its built-in limits:

- Only things on screen cast. A rock leaving the edge of the picture takes its shadow with it.
- The hidden back of a rock does not count, so some shadows come out shorter than they should.

Your install also has, since this morning: lamp shadows ON (3 m reach), and the game's own sun shadows 1.5x farther
(`range_mult = 1.5`, which a deploy had reset to 0; it is back and now survives deploys).

| Key | |
|---|---|
| Insert, then D | developer tools (NOW TESTING at the top) |
| Delete | photo mode |
| End | everything off / on |
| Home | snapshot |

Needs Light > Sun shadows: **SOFT** (your setting).

## Part A: does it work (2 min)

1. Daylight, a sunny spot with cliffs, rocks, buildings or trees 100-300 m away (the river canyon, an outpost from a hill).
2. Tick the switch. The line under it should say **running**. The first tick compiles it, so expect one short hitch.
3. Tick it off and on and look at the far land. Do new shadows appear behind things past ~100 m?

## Part B: is it right and steady (5 min)

1. Standing still: do the new far shadows look plausible (falling away from the sun, attached to their casters), or are there dark
   patches that belong to nothing?
2. Turn slowly, then quickly; walk; aim down the sights. Do far shadows flicker, crawl, or pop as things enter or leave the edge
   of the screen?
3. Try the **Far shadow strength** slider (0.5 = half dark) and **Far shadows start at** (e.g. 120 m, to leave the game's own maps
   alone longer).

## Part C: cost (1 min)

Developer tools > Performance (GPU time per pass): note the frame rate with the switch off and on, at the same spot.

## What to tell me

- Part A: running? shadows appear?
- Part B: plausible or false patches? Flicker or popping, and when?
- Part C: the frame rate off / on.
- Overall: keep it on, tune it, or drop it?

The game must be closed for any new build to deploy. To undo everything: untick the switch (it is off at every start), or
`python tools\deploy.py --rollback`.
