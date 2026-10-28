# Cloud light path card, rework (ADR-0044 amendments 2026-10-23 / 24, ~10 minutes)

**OBSOLETE (2026-10-25): this work was reverted (human: "Revert the clouds/sky before all those new changes"). The switches below no longer exist; the code is in `analysis/archive/clouds_light_path_2026-10-24/`. Do not run this card.**

Build: 2026-10-24 (asi md5 b54c1762). One switch, **off by default**, at the bottom of Developer tools > NOW TESTING:
**"Clouds: one light path (the sky's level, their own sun, the moon at night)"**. It is a test switch: tick it again each
session.

What changed since your noon test ("way brighter with bloom"): with the switch on, **daytime is now exactly today's**
(offline: the sky shader and the cloud march give bit-identical pictures with the sun 4 degrees or more up). Only two
things are new:

- **Dusk** (the sun below 4 degrees, about the last 35 game minutes before 18:14): the clouds keep the brightness they had at
  4 degrees and are lit by the real sun down to the horizon and below it, until the earth's shadow reaches them: orange, then
  pink, after the land is already dark. Today they fade out by the clock instead.
- **Night**: the clouds are lit by the moon, at the game's own moonlit-sky level (measured while the moon is 20 degrees or
  more up, held below that). Today they are a flat grey.

Keep your cloud brightness (0.49): it now means the same thing with the switch on or off.

| Key | |
|---|---|
| Insert, then D | developer tools (NOW TESTING at the top; the switch is at its bottom) |
| Delete | photo mode (TIME AND WEATHER: the clock and the weather) |
| F12 | screenshot |

## Part A: daytime is unchanged (1 min)

Clear day, any time with the sun high. Tick and untick the switch: **nothing should change**. The grey line under it says
"on: daytime, today's clouds". If anything changes, stop and tell me.

## Part B: dusk (4 min)

Stay a moment in daylight with the switch on (it measures today's level there), then photo mode > TIME AND WEATHER: clear,
look west toward the sun. Screenshots (F12) with the switch **on** and **off** at **17:50, 18:00, 18:08, 18:13, 18:16**.

- On: the cloud edges and bases go orange, then red to pink, after the land is in shadow, then fade to dark; no jump at 18:14.
- Off: they turn grey and fade out earlier.
- The status line says "on: dusk / low moon, the level held".

## Part C: night (3 min)

Photo mode: clear, **21:30** (the moon up). Screenshots on / off, toward the moon and away from it.

- On: moonlit clouds, brighter toward the moon. Off: flat grey shapes.
- The status line says "on: night, the moon's light at the game's moonlit-sky level".

## What to send me

One line each: daytime (same?), dusk (better / worse / same), night (better / worse / same). Screenshot names if something
looks wrong. I read the log myself (one "clouds: drawing ... light path" line per minute and at every change of mode).

If it goes wrong: untick the switch and tell me the time of day and the status line. White screen at start-up:
`python tools\deploy.py --rollback`.
