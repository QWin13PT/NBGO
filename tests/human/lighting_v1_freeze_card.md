# Lighting v1 freeze card: one route, one spot, about 40 minutes

**DONE 2026-10-21: Lighting v1 frozen** (ADR-0044 amendment). Findings and fixes: `analysis/lighting_v1_progress.md`
(freeze card round, re-tests 1-3).

Goal: decide what becomes the frozen "Lighting v1" preset (ADR-0044 S8 / A4). Everything in the developer tools'
**NOW TESTING** block is my recommendation and is already ticked. **You only report what looked worse with a switch ON.**
Silence = keep. Build: the deploy of 2026-10-21 (RTGI v2, R2a far shadows, overnight night / dusk / lamp / flicker fixes,
every Lighting v1 stage S1-S7).

## Where

Africa, one outpost you like that has: a tent or shed you can step into, a lantern or fire barrel, crates or sandbags, a
couple of trees, and a view of cliffs or ridges 100+ m away. Stay there for the whole card: photo mode changes the hour and
the weather, so you never travel.

## Once, before you start

- Insert > ATMOSPHERE > **Clouds: ON** (the cloud stages only act while our clouds draw).
- Insert > LIGHT > **Global illumination: RAY TRACED**.
- D opens the developer tools: the switches below are in **NOW TESTING** unless it says otherwise.

| Key | |
|---|---|
| Delete | photo mode: time of day, weather (tick **Hold this time**) |
| D (menu open) | developer tools |
| Home | snapshot: stand still, wait for the beep (I measure the light from it) |
| End | everything off / on (the game as Fox renders it) |

How to judge a switch: same spot, flip it off and on 2-3 times, leave it on. Only note it if OFF looked better.

## The route

### 1. Clear, 12:00 (10 min) - press Home once, outside, half the view in shade

- Sky for 30 s: *Cloud scale v3*, *Cloud formation v2*.
- The shade's colour: *Sky light from our sky* (S3), *S6: the shade is lit by our clouds' sky*.
- Then LIGHT > Global illumination **SCREEN-SPACE** and *"... also without the rays"*; set it back to RAY TRACED after.
- Step into the tent / shed: *RTGI v2* (off = the old v1). Warm bounce, no blotches?
- Strafe past a pole or the doorway: *"... from the same surface first"* - no trail behind edges.
- Stand still in the darkest corner for 10 s: *Steady rays* - no flicker.
- Under a tree: *Leaves stop this share of RTGI v2's rays* at 0.6 vs 1.0.
- Water, a puddle or a vehicle if there is one: *Ray-traced reflections*.

### 2. Clear, 16:30 (5 min)

- Look at the far cliffs: *RT STAGE R2a: ray-traced sun shadows where the game has none* - their shadows continue past ~100 m.
- WORLD > Ground detail ON, TESSELLATION, and developer tools > RT > *Ray-traced sun shadows* ticked: no dark blobs on the
  ground. Untick *Ray-traced sun shadows* when done.

### 3. Cloudy 12:00, then switch to Clear and back (5 min)

- *Clouds come and go with the game's weather fade*: our clouds clear together with the game's fog.
- In Cloudy: *Clear sky behind our clouds in every weather*.

### 4. Rain, 12:00 (5 min) - press Home once

- *Our copy of Fox's rain combine* (S2), *Fog: give way to the game's fog in bad weather*.
- *The haze is ours*, *Cloud shadows past ~100 m*: far land under the deck is dark, not sunlit.
- The horizon: no bright band, no blue under the deck.

### 5. Cloudy, 17:50 (3 min) - press Home once

- *S6 ... at the game's sky level*: the shade was near-black here before; it should look like the game's now.

### 6. Clear, 18:10 (3 min)

- *Our sky follows the visible sun*: no pure-red light, no black sky over a lit land.
- Turn fast in place: *Fill the turn edges* - the screen-edge strip does not flash.

### 7. Night, 23:00 (5 min) - press Home once, near the lantern / fire

- *At night the rays see the game's night sky*: the shade is not black.
- *Lamps light the surfaces the camera does not see* and *Strict hits*: warm bounce round the lamp, no orange glow or
  smudges where there is no lamp light.
- *Steady rays* again in the dark: no flicker.

### 8. Optional: 06:30

- *Our sky follows the visible sun* at dawn.

## Re-test after the 2026-10-21 fix build (about 10 minutes, same spot, facing the far ridge)

The three new switches are at the top of NOW TESTING ("FREEZE CARD FIXES"). At each stop flip the one named, then End once
to compare with the game alone. Press Home once at each stop, standing still (I measure our sky against the game's from it).

- Cloudy 17:50: *Our cloud deck at the game's sky level*: the deck about as bright as the game's grey sky, the ridge no longer
  pale against it. Then the trees 50-200 m away: *Leaves stop this share of the far sun rays* at 0.5 vs 1.0 (lit canopies,
  no shimmer when standing still).
- Cloudy 20:00, then Clear 22:00: *At night the sky is the game's night sky*, then the deck switch again.
- Cloudy 12:00: the deck switch on / off. It only ever brightens, so if our noon deck is already as bright as the game's sky
  nothing changes; tell me if noon looks worse with it on.

## Skip

- *The sky gets the land's eye adaptation and tone curve* (S7): does nothing in your install ([tonemap] curve = 0).
- *Physical cloud level*: experimental, known too dark; leave it off.

## After

Tell me "done", plus anything that looked worse with a switch on (the stop number is enough). I read the log and the
snapshots myself. Then I freeze the rest as Lighting v1, archive what you parked, and commit.
