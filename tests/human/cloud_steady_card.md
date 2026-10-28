# Steadier clouds card (ADR-0030 amendment 2026-10-24, ~10 minutes)

**OBSOLETE (2026-10-25): this work was reverted (human: "Revert the clouds/sky before all those new changes"). The switches below no longer exist; the code is in `analysis/archive/clouds_light_path_2026-10-24/`. Do not run this card.**

Build: 2026-10-24 16:34 (asi md5 7466f9ac). Four switches, **off by default**, in Developer tools > NOW TESTING under
"Clouds: steadier image". They are test switches: tick them again each session. None of them changes how a still picture
looks; they change what happens when the camera moves or cuts.

| Switch | What it fixes | Offline result |
|---|---|---|
| **Fresh start after a camera cut** (recommended) | after a cutscene cut, last shot's clouds no longer slide over the new shot | -47 % leftover error after a cut |
| **Follow each cloud's own distance** (recommended) | tall towers, anvils, the high sheet and cirrus no longer smear when you move fast | -30 % after a cut, -6.5 % driving |
| Blue-noise steps | grain | only 2-4 % less flicker |
| Smoother far detail | shimmer on far clouds | 5-7 % less flicker, far detail slightly softer |

Before you start: player menu > ATMOSPHERE > **Volumetric clouds ON** (your install has them off at the moment).

| Key | |
|---|---|
| Insert, then D | developer tools |
| Delete | photo mode (its flicker meter: keep the camera still) |
| F12 | screenshot |

## Part A: cutscenes (4 min)

Tick the first two switches. Watch a cutscene with sky in view (or load a checkpoint outdoors). At each cut: do the clouds
appear at once in their new place, without a brief smear of the old shot's clouds? Untick both and watch the same cut.

## Part B: moving fast (3 min)

A vehicle or the helicopter, clouds in view, turning. With the two switches on and off: do tall clouds and the high thin ones
stay crisp while you move?

## Part C: still and far (3 min)

Photo mode, camera still, a sky with clouds near the horizon. Note the flicker meter's two numbers with all four switches
off, then with "Blue-noise steps" and "Smoother far detail" on. Lower is steadier.

## What to send me

One line per part (better / worse / same) and the flicker meter's numbers from Part C. I read the log myself.

If it goes wrong: untick the switch and tell me which one. White screen at start-up: `python tools\deploy.py --rollback`.
