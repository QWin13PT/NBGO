# Step 2 test card: everything built but not yet judged

Goal: a Keep / Fix / Park verdict on each layer that is in the game but nobody has looked at yet, so STATE.md can be
closed out and the work can move to lighting only. Build: deployed 2026-10-16 from commit b74b2db (tag
`checkpoint/2026-10-16-before-cleanup` + the state file). Parts A and B matter most. Do C and D if you have time.
Anything you don't reach stays off by default and gets parked, which is fine.

About 45 minutes for A–C. Start through Steam as usual, offline, free roam.

## Keys

| Key | What it does |
|---|---|
| Insert | settings menu. Q / E change page, Up / Down pick a row, Left / Right change the value |
| D (menu open) | developer tools window: the rows marked *dev* below live there |
| Delete | photo mode: time of day, weather, free camera |
| Home | snapshot: stand still, camera still; beep, a few seconds of flicker, done |
| End | everything off / back on. Use it if anything breaks the picture |
| F12 | Steam screenshot, only where something looks wrong |

## Rules

- **One row at a time.** Flip it 2–3 times in the same spot, then put it back how you found it.
- Write one word per row in the table at the end: **Keep** / **Fix** (and what looks wrong) / **Park**.
- If the start screen is white for more than a minute, or a load never finishes: tell me. Don't wait it out.
  (A long wait right after "deploy" in the ACC is usually Konami's server, not the mod.)

## Part A: lighting (about 15 min, most important)

**A1. Lamp shadow of its own housing (night, camp with hanging lanterns).** Night camp, stand next to a wall with a
lantern on it. Before this build the lantern threw a lantern-sized dark patch onto the wall behind it. Look at that
wall: the patch should be gone, and the light round the lantern should be smooth. Press **Home** once there.

**A2. Interior lift (same camp, inside a lit room or tent).** *dev* > Lighting model > **Deliberate interior lift**
on / off. On lifts the dark parts of rooms while keeping lamps brighter than the walls. Watch the wall right next to
the lamp: does it go too bright (washed out) with the lift on? Press **Home** once with it on.

**A3. Rain sky.** Daytime, open area. **Delete** > Weather **Rain** (then close photo mode).
*dev* > Weather and atmosphere > **Overcast hands the sky back to the game's** on / off. On: the sky should look grey
and rainy. Off: the old odd clear-sky gradient (blue top, yellow-green band) in the rain. Then set the weather back to
**Clear**.

**A4. Volumetric clouds, one look only.** Clear day. Insert > **Atmosphere** > **Volumetric clouds** on / off. Last
verdict was "glowing white blobs". Has anything changed? One line is enough: the cloud fix comes in the lighting work.
Set it back to how you want it afterwards.

## Part B: water (about 15 min)

Afghanistan or Africa, a river with rocks, daytime. All rows: *dev* > Water > Rivers > **New layers: try them one at
a time**. Start by pressing **Turn all new layers off (the last look you approved)**, then turn **one** on, look, and
turn it off again before the next.

| Row | What to look at |
|---|---|
| Shadows on the water like on the ground | A tree / rock shadow crossing from the bank onto the water: the edge stays as soft as on the bank |
| Also the rivers and ponds built as models | **Africa** ponds and slow stretches: they now get the same ripples, foam and wakes as the river |
| Plants in the water are soft | Reeds / grass in the river: no rings or wakes round them, only a little foam |
| Wakes: V behind rocks and legs | A V of small waves downstream of rocks and your legs, bending with the current |
| Bullets and grenades make waves and rings | Shoot into the river: rings spread out from the hit |
| Raindrops ring on the river | Photo mode weather **Rain**, stand by the river: drops ring near you |
| Region look: each map's own water | Afghanistan clear and blue-green, Africa brown and murky |

Also, once: Insert > **Water** > **Rivers** GAME / IMPROVED should switch the whole river look on and off.

## Part C: side projects (about 15 min)

**C1. Cutscene lens.** Any cutscene with a close-up and lights in the background (the Mother Base intro and Ocelot
talks work well). Insert > **Image** > CUTSCENE LENS: **Bright bokeh** on / off (blurred lights keep their glow),
**Oval bokeh** on / off (blurred lights become tall ovals). Hard to do mid-cutscene: one replay per switch is fine.

**C2. Footprints and grass.** *dev* > Footprints and tracks, one at a time:
- **Grass bends and stays flattened**: walk, crawl and ride through tall grass, then look back. You should see a
  flattened trail that slowly stands up again.
- **Ground types from the terrain layers (sand, mud, rock)**: walk from sand onto mud and onto rock. Mud: deeper,
  darker prints. Rock: none.
- **Contact from below (3D)**: lie down, then crawl. Your body should press a trough into soft ground.

**C3. Motorcycle icon and Afghanistan.** In **Afghanistan**, *dev* > Motorcycle > **Spawn the motorcycle next to
Snake**. Walk up to it: the HUD prompt icon should be a motorcycle, not the 4WD. Ride a bit.

**C4. Photo mode.** Start a mission or load a checkpoint, then press **Delete**. The game should pause (through the
game itself this time). Try the filters (VANILLA / B&W / 80s MOVIE / MGS1 CODEC), the aspect crop, the grid and roll
(Z / C). Exit with Delete: Snake's camera must come back normally.

**C5. Menu font.** Does the Insert menu text use the game's own typeface? (Yes / No is enough.)

## Part D (optional): Ridgeback ears and names

Needs a SnakeBite swap: uninstall the Ridgeback **B1** pack, install **B2** from `game_dumps\ridgeback_build\B2_mod`.
Then Insert > GAMEPLAY > Buddy dog = **RIDGEBACK**, take him on a mission: the ears should flop when he runs, and his
name in menus should be the Ridgeback's. Tell me which portrait you want him to use.

## Verdicts

| # | Row | Keep / Fix / Park | Notes |
|---|---|---|---|
| A1 | Lamp housing shadow gone | | |
| A2 | Interior lift | | |
| A3 | Rain sky | | |
| A4 | Volumetric clouds (one line) | | |
| B | Shadows on the water | | |
| B | Model rivers / ponds (Africa) | | |
| B | Soft plants | | |
| B | Wakes V | | |
| B | Bullet rings | | |
| B | Rain rings | | |
| B | Region look | | |
| B | End-user Rivers GAME / IMPROVED | | |
| C1 | Bright bokeh / Oval bokeh | | |
| C2 | Grass bend / Ground types / Contact from below | | |
| C3 | Bike icon + Afghanistan | | |
| C4 | Photo mode pause + filters | | |
| C5 | Menu font | | |
| D | Ridgeback ears / names / portrait | | |

When you're done, paste the table into chat (or just say what you noticed). I read `mgsvcs_core.log` and the Home
snapshots myself.
