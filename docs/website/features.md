# MGSV-CS: landing page features

The single source of truth for the website's sections and features. The site reads this file at build time.

**How to edit**

- `## ` starts a section and `### ` starts a feature. The first feature in a section is shown as that section's hero.
- Keep the `- **Key:** value` lines exactly as they are. The site parses them.
  - **Status:** `available` or `coming-soon` (shows an IN DEVELOPMENT badge).
  - **Highlights:** chips, separated by ` · `.
  - **Media:** one of `compare`, `compare (toggle)`, `video`, `image`, `gallery`. Paths are under `public/`. Until the
    file exists the site shows a placeholder.
- The paragraph under the key lines is the feature's description.
- `> **Review:**` lines are notes for you (what's confirmed in game). The site ignores them. Delete them once you've
  decided.
- A feature you don't want to show yet: delete it, or set it to `coming-soon`.

---

## 01 // LIGHTING

- **Section id:** lighting
- **Accent:** `#e8a33d`
- **Title:** Light that behaves like light
- **Subtitle:** Hardware ray tracing, soft sun shadows and god rays, rebuilt on top of the Fox Engine.

### Ray-traced global illumination

- **Id:** rt-gi
- **Status:** available
- **Tagline:** Every shadow in the shade is earned.
- **Highlights:** DXR RAY TRACING · SKY LIGHT · BOUNCE LIGHT · NO GHOSTING
- **Media:** compare (toggle): `/media/lighting/rt-gi-before.jpg` → `/media/lighting/rt-gi-after.jpg`
- **Alt text:** Interior of a hut, vanilla vs ray-traced light
- **Note:** Requires a ray-tracing capable GPU (NVIDIA RTX / AMD RX 6000 or newer).

Real hardware ray tracing now decides how much sky reaches every surface. Step under a roof, into a hut or a cave and the light falls off exactly as it should: bright at the doorway, deep and soft inside. Sunlight bounces off sand and walls and fills the shade with warm colour, instead of the flat grey ambient of the original.

> **Review:** you confirmed the ray sky light in game on 12 Oct ("working great the new light") and the ray GI on 14 Oct ("works", but the strip at the screen edge while turning is still visible). Interiors: "look realistic".

### Soft, contact-hardening sun shadows

- **Id:** soft-shadows
- **Status:** available
- **Tagline:** Sharp at the boot, soft at the tip.
- **Highlights:** CONTACT-HARDENING · WEATHER-AWARE · LONGER RANGE · HIGHER RESOLUTION
- **Media:** compare: `/media/lighting/soft-shadows-before.jpg` → `/media/lighting/soft-shadows-after.jpg`
- **Alt text:** Fence shadow on sand, vanilla vs soft shadows

Shadows are crisp where an object meets the ground and soften with distance, like real sunlight. Overcast skies and sandstorms diffuse them naturally, so a cloudy afternoon finally looks cloudy. Draw distance and resolution are pushed far beyond the original, so distant ridges and buildings keep their shadows.

> **Review:** you confirmed weather softening ("keep") on 14 Oct. The contact-hardening filter itself was deployed 7 Oct; you haven't confirmed it in game on its own.

### Volumetric light shafts

- **Id:** light-shafts
- **Status:** available
- **Tagline:** Dust, smoke and sunbeams.
- **Highlights:** VOLUMETRIC · SHADOW-DRIVEN · GOD RAYS
- **Media:** video: `/media/lighting/light-shafts.mp4` (poster `/media/lighting/light-shafts-poster.jpg`)
- **Alt text:** Light shafts through a ruined building

Sunlight cuts through trees, ruined walls and canvas as visible shafts, shaped by the real shadows in the scene. Morning haze over a valley and dust inside a dark barn now glow where the light passes.

> **Review:** deployed 7 Oct, waiting on your in-game A/B since then. Keep "available" only if you like it.

### Grounded detail everywhere

- **Id:** ambient-occlusion
- **Status:** available
- **Tagline:** No more floating crates.
- **Highlights:** GTAO · CONTACT SHADOWS · NO HALOS
- **Media:** compare: `/media/lighting/ambient-occlusion-before.jpg` → `/media/lighting/ambient-occlusion-after.jpg`
- **Alt text:** Sandbags and crates, vanilla vs grounded detail

Fine contact shading and small-scale shadows anchor every rock, crate and soldier to the ground. Creases in uniforms, gaps between sandbags and the space under a vehicle get the depth they were missing, without the grey halos of old-style ambient occlusion.

> **Review:** GTAO + screen-space contact shadows are from the earlier phases and part of the base. Confirm they're still on by default with the new lighting (ray-traced shade replaces part of the AO now).

### Lamps that light the room

- **Id:** lamp-bounce
- **Status:** coming-soon
- **Tagline:** Every lantern fills its space.
- **Highlights:** RAY-TRACED · LOCAL LIGHTS
- **Media:** image: `/media/lighting/lamp-bounce.jpg`
- **Alt text:** Lantern-lit interior at night

Lanterns, floodlights and interior lamps will bounce their light around the room with the same ray-traced system as the sun, so a single bulb in a guard post warms the whole wall.

> **Review:** your 14 Oct test: "lamps aren't bouncing any light". Not ready.

---

## 02 // ATMOSPHERE

- **Section id:** atmosphere
- **Accent:** `#7fb8d6`
- **Title:** Skies worth stopping for
- **Subtitle:** One weather system that ties the sun, shadows, sky and clouds together.

### Weather that changes the light

- **Id:** weather-system
- **Status:** available
- **Tagline:** Overcast finally looks overcast.
- **Highlights:** DYNAMIC WEATHER · DIFFUSE LIGHT · ONE SYSTEM
- **Media:** compare: `/media/atmosphere/weather-system-before.jpg` → `/media/atmosphere/weather-system-after.jpg`
- **Alt text:** Same spot in overcast weather, vanilla vs weather-aware light

Weather now drives the light. When clouds roll in, the sun softens, shadows fade and the whole scene turns diffuse. When a sandstorm hits, the light thickens. When it clears, the hard desert sun comes back. One consistent atmosphere instead of the same sunny shadows in every weather.

> **Review:** weather softening confirmed in game on 14 Oct ("keep"). The rest of the chain (fog, sky light from clouds) is still being wired, so the copy only promises what works now.

### Volumetric clouds

- **Id:** volumetric-clouds
- **Status:** coming-soon
- **Tagline:** Real 3D clouds, lit by the sun from inside.
- **Highlights:** VOLUMETRIC · SUN-LIT · DYNAMIC
- **Media:** video: `/media/atmosphere/volumetric-clouds.mp4` (poster `/media/atmosphere/volumetric-clouds-poster.jpg`)
- **Alt text:** Volumetric clouds over Afghanistan at sunset

Towering, three-dimensional clouds with dark bases and bright, sun-lit edges drift across the sky and change with the weather. Fly in by helicopter at sunset and watch them catch the last light.

> **Review:** your 14 Oct verdict: "glowing white blobs". Not ready until the shading is fixed.

### Cloud shadows

- **Id:** cloud-shadows
- **Status:** coming-soon
- **Tagline:** Shadows sweep across the valleys.
- **Highlights:** MOVING SHADOWS · LARGE SCALE
- **Media:** video: `/media/atmosphere/cloud-shadows.mp4` (poster `/media/atmosphere/cloud-shadows-poster.jpg`)
- **Alt text:** Cloud shadows moving across a valley

Clouds cast moving shadows over the terrain, so a ridge can sit in shade while the next valley glows in sunlight.

> **Review:** built, but the shadow patches don't match visible clouds yet (14 Oct snapshots). Not ready.

### Physically based sky

- **Id:** physical-sky
- **Status:** coming-soon
- **Tagline:** Sunrises the way the air makes them.
- **Highlights:** ATMOSPHERIC SCATTERING · ACCURATE SUNSETS
- **Media:** image: `/media/atmosphere/physical-sky.jpg`
- **Alt text:** Sunset sky over the desert

A sky computed from how sunlight scatters through the atmosphere: deep blue overhead, warm haze at the horizon, and sunsets that move through gold, orange and violet.

> **Review:** your 14 Oct test: the physical sky keeps a clear-sky gradient in rain. Not ready.

---

## 03 // WATER

- **Section id:** water
- **Accent:** `#2fa4a8`
- **Title:** Water that moves
- **Subtitle:** Rivers that follow the terrain and an ocean simulated in real time.

### Living rivers

- **Id:** living-rivers
- **Status:** available
- **Tagline:** Water that knows where the riverbed is.
- **Highlights:** TERRAIN-AWARE FLOW · INTERACTIVE · IMPACT FOAM · REAL RIPPLES
- **Media:** video: `/media/water/living-rivers.mp4` (poster `/media/water/living-rivers-poster.jpg`)
- **Alt text:** Snake wading through an Afghanistan river

Rivers now follow the shape of the land: they speed up in narrows, slow in pools and pile up against rocks. Wade in and the water reacts to you, with foam where it hits something and ripples that spread and fade. Every river crossing feels different.

> **Review:** river as restored to 9 Oct = the version you liked ("looks way better", rounds 4-5). Wakes and the shadow filter were added 12 Oct and you haven't confirmed them in game. Standing waves are off by default (you didn't like them), so they're not mentioned.

### A real ocean

- **Id:** fft-ocean
- **Status:** available
- **Tagline:** Waves simulated, not scrolled.
- **Highlights:** FFT WAVE SIMULATION · WHITECAPS · FOAM TRAILS · PBR SHADING
- **Media:** video: `/media/water/fft-ocean.mp4` (poster `/media/water/fft-ocean-poster.jpg`)
- **Alt text:** Ocean waves around Mother Base

The sea around Mother Base is now simulated in real time: rolling swells, choppy crests and whitecaps that break and trail foam. Physically based shading gives it the right reflections, depth and colour from the platforms to the horizon.

> **Review:** ported from your reference (Ocean-URP), timed in game, but you haven't given a look verdict. Check it before launch.

### Shadows on the water

- **Id:** water-shadows
- **Status:** available
- **Tagline:** The same soft shadows as the ground.
- **Highlights:** SOFT SHADOWS · MATCHES THE GROUND
- **Media:** compare: `/media/water/water-shadows-before.jpg` → `/media/water/water-shadows-after.jpg`
- **Alt text:** Tree shadows on a river, vanilla vs matched shadows

Trees, rocks and bridges cast the same soft, accurate shadows on water as on land, so the riverbank and the river finally match.

> **Review:** river shadow filter (round 8) restored 12 Oct, you haven't confirmed it in game.

### Caustics and true reflections

- **Id:** caustics-reflections
- **Status:** coming-soon
- **Tagline:** Light dancing on the riverbed.
- **Highlights:** CAUSTICS · RAY-TRACED REFLECTIONS
- **Media:** image: `/media/water/caustics-reflections.jpg`
- **Alt text:** Caustics on a shallow riverbed

Shimmering light patterns on shallow riverbeds, and reflections of cliffs, trees and sky that stay correct even when they're off screen.

> **Review:** caustics and reflections were nearly invisible in earlier tests; reflection chain is on the roadmap.

---

## 04 // CHARACTERS

- **Section id:** characters
- **Accent:** `#c9a227`
- **Title:** Closer than ever
- **Subtitle:** Detail built for close-ups and photo mode.

### Next-generation hair

- **Id:** hair
- **Status:** coming-soon
- **Tagline:** Strands, not cards.
- **Highlights:** STRAND HAIR · DUAL HIGHLIGHT · BACKLIGHT GLOW
- **Media:** compare: `/media/characters/hair-before.jpg` → `/media/characters/hair-after.jpg`
- **Alt text:** Snake's hair close-up, vanilla vs strand hair

Hair rebuilt as individual strands that catch the light with a soft backlit glow and a second, coloured highlight, the way real hair does. Made for close-ups, cutscenes and photo mode.

> **Review:** you saw no difference in game with the hair shading (14 Oct); the strand groom is in phase 1 (debug lines). Everything here is coming soon. Consider leaving this section out until there's something to show.

---

## 05 // CAMERA AND IMAGE

- **Section id:** image
- **Accent:** `#d23a3a`
- **Title:** Shot on film
- **Subtitle:** A cinema-grade image and a photo mode to show it off.

### The 80s movie filter

- **Id:** film-print
- **Status:** available
- **Tagline:** The look Kojima wanted, finally in the game.
- **Highlights:** KODAK 2383 PRINT · HALATION · FILM GRAIN · PRINT TIMING
- **Media:** compare: `/media/image/film-print-before.jpg` → `/media/image/film-print-after.jpg`
- **Alt text:** Same scene, vanilla vs film print

During development, Kojima showed an "80s movie filter" for The Phantom Pain that never shipped. This is our take on it: a full film emulation, from a 1970s-style colour negative printed onto Kodak 2383 cinema stock. You get rich blacks, warm highlights, a soft halation glow around bright lights and real film grain. Print timing and every film setting are yours to adjust, or it can stay subtle.

> **Review:** done and approved by you on 14 Oct (SUBTLE look by default after the "a bit too strong" fix).

### Clean, stable edges

- **Id:** anti-aliasing
- **Status:** available
- **Tagline:** Goodbye blurry FXAA.
- **Highlights:** DLAA · SMAA · SHARPER IMAGE
- **Media:** compare: `/media/image/anti-aliasing-before.jpg` → `/media/image/anti-aliasing-after.jpg`
- **Alt text:** Fence and power lines, FXAA vs DLAA

Modern anti-aliasing replaces the game's soft FXAA. Fences, power lines and distant trees stay sharp and steady instead of shimmering and smearing. DLAA on NVIDIA RTX cards, SMAA everywhere else.

> **Review:** DLAA confirmed in game on 11 Oct ("worked well"). SMAA is the fallback for GPUs without it.

### Photo mode

- **Id:** photo-mode
- **Status:** available
- **Tagline:** Take the shot you always wanted.
- **Highlights:** FREE CAMERA · DEPTH OF FIELD · WEATHER + TIME · NATIVE UI
- **Media:** gallery: `/media/image/photo-mode-1.jpg`, `/media/image/photo-mode-2.jpg`, `/media/image/photo-mode-3.jpg`
- **Alt text:** Photo mode panel in game | Portrait of Snake with shallow depth of field | Wide landscape shot taken in photo mode
- **Note:** Pause, photo filters and framing guides are coming in the next update.

Free the camera anywhere, set field of view and depth of field like a real lens, and change the weather and time of day for the perfect frame. All in a panel that looks like it shipped with the game.

> **Review:** free cam, FOV, depth of field and weather confirmed in game (11-12 Oct). Pause and photo filters were rebuilt on 14 Oct and you haven't confirmed them in game, so they're in the note as "coming".

---

## 06 // GAMEPLAY AND WORLD

- **Section id:** gameplay
- **Accent:** `#8da05a`
- **Title:** A world that reacts
- **Subtitle:** Small touches that make every infiltration feel more physical.

### Hitmarker

- **Id:** hitmarker
- **Status:** available
- **Tagline:** Know when you hit.
- **Highlights:** HUD-STYLED · SILENT · ADJUSTABLE
- **Media:** video: `/media/gameplay/hitmarker.mp4` (poster `/media/gameplay/hitmarker-poster.jpg`)
- **Alt text:** Hitmarker appearing on hits

A clean crosshair confirm on every hit, styled to fit the game's HUD. Silent, subtle, and you can turn it off or resize it in the menu.

> **Review:** confirmed in game on 14 Oct ("Works great!"). No sound by design.

### Footprints and tracks

- **Id:** footprints
- **Status:** coming-soon
- **Tagline:** Leave a trail.
- **Highlights:** PERSISTENT TRACKS · PER-SURFACE
- **Media:** compare: `/media/gameplay/footprints-before.jpg` → `/media/gameplay/footprints-after.jpg`
- **Alt text:** Boot prints in sand, vanilla vs footprints

Boots, wheels and hooves press into sand and soil, and the trail stays behind you. Softer ground takes deeper prints, and rock takes none.

> **Review:** built and deployed, you haven't confirmed it in game (runs from the developer tools, needs Motion Blur on). Flip to "available" after a good test.

### A second dog: the Ridgeback

- **Id:** ridgeback
- **Status:** coming-soon
- **Tagline:** Cut content, restored.
- **Highlights:** RESTORED CONTENT · NEW BUDDY · D-DOG KEPT
- **Media:** image: `/media/gameplay/ridgeback.jpg`
- **Alt text:** The Ridgeback guard dog beside Snake
- **Note:** Requires your own copy of Ground Zeroes.

Bring the guard dog from Ground Zeroes into the field as an alternative buddy dog, picked from the menu. D-Dog stays, along with all his gear.

> **Review:** B1 built 14 Oct, waiting on install + test. Ears don't move yet.

### Motorcycle

- **Id:** motorcycle
- **Status:** coming-soon
- **Tagline:** Ride across Afghanistan.
- **Highlights:** NEW VEHICLE · OWN PHYSICS · RIDER ANIMATION
- **Media:** video: `/media/gameplay/motorcycle.mp4` (poster `/media/gameplay/motorcycle-poster.jpg`)
- **Alt text:** Snake riding a motorcycle on a dirt road

A classic motorcycle with its own riding physics: lean into turns, lose grip on loose sand, and feel the weight of the bike. Call it in from the menu alongside your other vehicles.

> **Review:** the model is in game; riding physics + leg IK built 15 Oct, off by default, you haven't tried them in game yet.

---

## 07 // CONTROL

- **Section id:** control
- **Accent:** `#b9bec4`
- **Title:** Every effect, your call
- **Subtitle:** An in-game menu that looks like it shipped with the game.

### Native-style menu

- **Id:** menu
- **Status:** available
- **Tagline:** Press Insert. Tune everything.
- **Highlights:** IN-GAME · LIVE PREVIEW · SAVED SETTINGS
- **Media:** image: `/media/control/menu.jpg`
- **Alt text:** The mod's in-game menu

Light, Atmosphere, Water, Image and System pages, styled like the game's own pause menu. Every change shows up live and is saved for next time.

> **Review:** you've used the menu and your choices save. Confirm they survive a game restart before promising it.

### Fully modular

- **Id:** modular
- **Status:** available
- **Tagline:** Keep what you love, skip the rest.
- **Highlights:** PER-EFFECT TOGGLES · SAFE DEFAULTS
- **Media:** image: `/media/control/modular.jpg`
- **Alt text:** Menu page with effect toggles

Every effect has its own switch. Run the full overhaul on a high-end PC, or pick just the film look and anti-aliasing on a laptop. One button resets everything to safe defaults.

> **Review:** true by design (every layer is its own toggle, safe-defaults button).

### Non-destructive

- **Id:** non-destructive
- **Status:** available
- **Tagline:** Your game files stay untouched.
- **Highlights:** NO FILE EDITS · ONE-STEP UNINSTALL · SAVES UNTOUCHED
- **Media:** image: `/media/control/non-destructive.jpg`
- **Alt text:** Install folder overview

Original game files are never edited. Install in minutes, uninstall in one step, and your saves are never touched.

> **Review:** true by design: deploy only adds files, backs up what it replaces and rolls back in one command.

---
