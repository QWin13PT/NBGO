# A1 test card: light and air layers, one at a time

Goal: a verdict on every lighting / atmosphere layer that was built but never judged in game, plus snapshots the offline
reference can score. About 30 minutes. Build: the one deployed 2026-10-14 15:11 (already in the game folder).

## Keys

| Key | What it does |
|---|---|
| Insert | settings menu. Q / E change page, Up / Down pick a row, Left / Right change the value |
| D | developer tools (only needed in step 1e) |
| Delete | photo mode: time of day slider, weather list (do NOT tick "Pause the game", it is untested) |
| Home | snapshot: stand still, camera still; beep, a few seconds of flicker, done |
| End | everything off / back on. Use it if anything breaks the picture |
| F12 | Steam screenshot (only where something looks wrong) |

## Rules

- Change **one row at a time**. Flip it back and forth 2-3 times, then put it back to how you found it.
- For each row write Keep / Fix (what looks wrong) / Remove in the table at the end. One line is enough.
- Start through Steam as usual, offline, free roam.

## Step 1: open field with trees, clear day, sun in front of you (about 8 min)

Afghanistan or Africa, 10:00-15:00, trees or rocks between you and the sun, Snake standing in the open.

0. Press **Home** once (snapshot with your normal settings).
1. **Light > Sun shadows** SOFT / GAME. Look where Snake's shadow meets a tree or rock shadow: the join should be soft, with no bright ring around Snake's shadow (the "negative" bug, fixed 11 Oct).
2. **Light > Surface highlights** IMPROVED / GAME. Look at sunlit rock, metal, Snake's face and gear: highlights a bit tighter and brighter. Nothing should look like plastic or sparkle.
3. **Atmosphere > Sky** PHYSICAL / GAME. Look at the sky: brighter toward the sun, glow at the horizon. Look at where far mountains meet the sky: is there a visible seam or colour jump?
4. **Atmosphere > Fog and sunbeams** VOLUMETRIC / SUNBEAMS / OFF. Face the sun through trees: beams. Look at far mountains: haze.
5. **Atmosphere > Volumetric clouds** ON. First open Advanced on that page and set **Cloud brightness** back to 1.0 (yours is at the minimum, 0.2). Tell me what looks wrong: too bright, wrong colour, blocky, flickering, too few / too many? Watch the ground for a minute: cloud shadows should drift over it. Then press **D** > Weather and atmosphere > untick / tick **Cloud shadows from the volumetric clouds**. Afterwards set clouds back to how you want them.

## Step 2: sunset and weather (about 7 min)

Same place. **Delete** > Time of day about **18:00**, tick **Hold this time**. (If the time does not change, smoke a Phantom Cigar instead and tell me.)

1. **Atmosphere > Sunlight colour** PHYSICAL / GAME. Sunlight on the ground and on Snake should turn orange-red. Not purple, grey or much darker.
2. **Atmosphere > Sky** PHYSICAL / GAME again, now at sunset.
3. Set the time back to about 12:00. **Delete** > Weather **Cloudy**, then **Rain**. With each: **Atmosphere > Weather shapes the light** ON / OFF. With ON, shadows should get softer and fainter under cloud and rain; back on Clear they are crisp again.
4. Still in Rain (or Fog): **Fog and sunbeams** VOLUMETRIC / SUNBEAMS. Ground fog should appear in bad weather.
5. Weather back to **Clear**, untick **Hold this time**.

## Step 3: under a roof or tarp, daytime (about 5 min)

An outpost tent, tarp or open shed. Snake in the shade, sunlit ground visible beyond it.

1. With **Light > Global illumination** on RAY TRACED, press **Home**.
2. Set it to SCREEN-SPACE, wait 2 s, press **Home** again (I compare both against the reference).
3. Flip RAY TRACED / SCREEN-SPACE and look: under the roof darker than in the open, but not black. The shade picks up some colour from the sunlit ground.
4. On RAY TRACED: turn the camera left and right. Rate the strip at the screen edge from 1 (fine) to 5 (unplayable). Then tilt the camera up at the underside of the roof: it must not go black.

## Step 4: inside a building with one door, daytime (about 5 min)

Any building you can walk into where daylight comes in through a doorway (an outpost shed or house; the hangar from your
14 Oct snapshot if you remember where it was).

1. RAY TRACED, **Home**. Then SCREEN-SPACE, wait 2 s, **Home**.
2. RAY TRACED: the room should not be near black (it was before the 14 Oct fix). Light should fade with distance from the door.

## Step 5: night camp with lamps (about 7 min)

**Delete** > Time of day about **23:00**, tick **Hold this time**. An outpost with lanterns or a fire.

1. Press **Home**.
2. **Light > Lamp shadows** ON / OFF. Lamps should no longer shine through walls and crates, and objects near a lamp cast a shadow.
3. **Fog and sunbeams** VOLUMETRIC / SUNBEAMS. Mist should glow around lamps.
4. **Light > Eye adaptation** NATURAL / GAME. Walk from a lit spot into the dark: NATURAL adjusts slowly, like eyes. Is the night too dark or too bright overall? (The game lifts nights a lot.)
5. Untick **Hold this time**, close photo mode.

## Verdicts (fill in)

| # | Row | Keep / Fix / Remove | What you saw |
|---|---|---|---|
| 1.1 | Sun shadows (shadow join) | | |
| 1.2 | Surface highlights | | |
| 1.3 | Sky, daytime | | |
| 1.4 | Fog and sunbeams, daytime | | |
| 1.5 | Volumetric clouds (what was wrong?) | | |
| 1.5b | Cloud shadows | | |
| 2.1 | Sunlight colour at sunset | | |
| 2.2 | Sky at sunset | | |
| 2.3 | Weather shapes the light | | |
| 2.4 | Fog in bad weather | | |
| 3 | Ray-traced GI under a roof (edge strip 1-5: _) | | |
| 4 | Ray-traced GI indoors | | |
| 5.2 | Lamp shadows | | |
| 5.3 | Fog around lamps | | |
| 5.4 | Eye adaptation, night level | | |

## Send me

The table (paste it in chat), plus screenshots only where you wrote Fix or Remove. I read the log and the snapshots from the game folder myself.

## If it goes wrong

- The picture breaks after a switch: press **End**, write down which row you had just changed, carry on with the next one.
- A red **RAY TRACING FAILED** line in the menu: tell me and skip steps 3-4.
- The game crashes or freezes: tell me the step. The log keeps the last lines.
