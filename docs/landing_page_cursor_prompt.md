# Cursor prompt: MGSV-CS landing page

Paste everything below the line into Cursor (Agent mode). Before pasting, fill in the `{{...}}` placeholders and
delete or move any feature you don't want to show yet. Copy is drafted for you, so edit it to taste.

---

## Role and goal

You are a senior front-end developer and visual designer. Build a **marketing landing page** for my graphics and
gameplay overhaul mod for *Metal Gear Solid V: The Phantom Pain* (PC). The mod's name is **{{MOD_NAME}}** (working name
"MGSV-CS").

The page's job is to **sell the mod**: a player lands on it and within 10 seconds thinks "I need this." It should feel
like a game trailer you can scroll through. It is **not** documentation. Technical terms are welcome when they sound
impressive and mean something to players ("ray-traced global illumination", "FFT ocean", "Kodak 2383 film print"), but
never explain *how* it was programmed (no hooks, shader hashes, G-buffers, Lua, DX11 internals).

Style references (dark, modern, image-heavy, section-by-section feature showcase with before/after comparisons):
- https://github.fusionfix.io/iv
- https://kyposmods.com/
- https://razedmods.com/gtavenhanced

Match their quality and structure, not their branding.

## Tech stack

- **Next.js (App Router) + TypeScript (strict) + Tailwind CSS + Motion** (`motion` package, import from
  `motion/react`). No other UI or animation libraries.
- Static export (`output: "export"` in `next.config.ts`) so it deploys to GitHub Pages / Netlify / Cloudflare Pages /
  Vercel. Put it in a new top-level folder `website/`.
- Server Components by default; `"use client"` only on the interactive leaves (slider, video, lightbox, nav, animated
  wrappers).
- **Follow `.cursor/rules/50-website.mdc`** (component structure, reuse, Motion, styling, accessibility). Read it before
  writing any code.
- **All sections and features come from one Markdown file, `website/content/features.md`** (I'll provide it). Write
  a small typed parser in `src/lib/content.ts` that reads it at build time (no runtime fetch) and returns
  `Section[]`: `## ` = section, `### ` = feature, `- **Key:** value` lines = fields, the paragraph after them =
  description, blockquotes (`> **Review:** …`) are ignored. Fail the build with a clear message (file, heading, missing
  key) if a required key is missing or a value is invalid. Adding a feature or swapping an image must never require
  touching components.
- Images in `website/public/media/<section-id>/`. Naming: `<feature-id>-before.jpg`, `<feature-id>-after.jpg`,
  `<feature-id>.mp4`, `<feature-id>-poster.jpg`. Until real media exists, render a **styled placeholder** (dark panel,
  section accent border, the feature name, and the expected file name in monospace), so the site builds and looks
  intentional with zero images.
- Images through `next/image`. Static export has no image server, so pre-generate AVIF/WebP sizes with a small `sharp`
  script (`npm run media`) and use a custom loader, or set `images.unoptimized` and serve the pre-generated files with
  `srcset`. Pick one and document it.

## Visual design

**Overall mood:** the iDroid / Mother Base UI meets a modern AAA trailer site. Near-black background, lots of negative
space, full-bleed screenshots, thin hairline rules, small monospace "tactical" labels, subtle scanline/grain texture on
headers (very low opacity), restrained motion.

**Base palette (CSS variables in `:root`):**
- `--bg: #0a0b0c` (page), `--bg-raised: #121416` (cards), `--line: #24282c` (hairlines)
- `--text: #e8e6e1` (body, warm off-white), `--text-dim: #8b8f93`
- `--brand: #c8102e` (Diamond Dogs red, used sparingly: logo, primary CTA)

**Each section has its own accent colour, inspired by MGSV.** It's used for the section's code label, title underline,
slider handle, chips, focus rings, and a faint radial glow behind the section header. Set it via a `--accent` CSS variable
on each section wrapper:

| Section | Accent | Inspiration |
|---|---|---|
| Lighting | `#e8a33d` | Afghan dawn / the sun over the desert |
| Atmosphere and sky | `#7fb8d6` | dusty Afghanistan sky |
| Water | `#2fa4a8` | Mother Base sea, iDroid cyan |
| Characters | `#c9a227` | Venom Snake's gold / XOF |
| Camera and image | `#d23a3a` | Diamond Dogs red, film burn |
| Gameplay and world | `#8da05a` | Fulton / olive drab fatigues |
| Control | `#b9bec4` | iDroid grey UI |

**Typography (Google Fonts):**
- Headings: `Barlow Condensed` (600–700, uppercase, slightly wide letter-spacing), giving a military / MGSV title feel.
- Body: `Inter`.
- Tactical labels, codes, chips: `JetBrains Mono` or `Share Tech Mono`, uppercase, small.

**Section header pattern** (every section uses it):
```
[ 01 // LIGHTING ]                          ← mono label in accent colour
LIGHT THAT BEHAVES LIKE LIGHT               ← big condensed title
Ray-traced bounce, soft sun shadows and…    ← one-line subtitle, dim
────────── (accent hairline, animates in)
```

**Do not** use Konami/MGSV logos, official key art, or the game's fonts. Use only my screenshots. Footer must carry
the disclaimer (see below).

## Page structure

1. **Top nav** (sticky, blurred translucent): mod name/logo on the left, section links (each link's hover/active colour =
   that section's accent), a "Download" CTA on the right. On mobile it collapses to a menu. Scroll-spy highlights the
   current section, and a thin progress bar under the nav takes the current section's accent.
2. **Hero:** full-screen muted, looping, autoplaying background video (`/media/hero/hero.mp4` with poster), dark
   gradient at the bottom. Big title, tagline, two CTAs ("Download", "See the features ↓"), and a row of 3–4 headline
   stats/chips (e.g. "RAY-TRACED LIGHTING", "VOLUMETRIC CLOUDS", "FFT OCEAN", "FULLY TOGGLEABLE"). Tagline draft:
   *"The Phantom Pain, re-lit. Ray-traced light, living skies, real water and a film-grade image, all inside the game you
   already own."*
3. **Showcase strip:** one huge before/after slider right under the hero, using the single most impressive comparison
   ("Vanilla" vs "{{MOD_NAME}}").
4. **Feature sections** (below), each with the header pattern and its features.
5. **In-game menu section** ("Control"): screenshot of the menu + the "everything is toggleable" message.
6. **Gallery:** masonry grid of screenshots with a lightbox (keyboard + swipe navigation, captions).
7. **Install:** 3–4 numbered steps, requirements, and a clear safety box (see below).
8. **FAQ:** accordion.
9. **Footer:** credits, links ({{NEXUS_URL}}, {{GITHUB_URL}}, {{DISCORD_URL}}), disclaimer.

## Feature layout and components

Each feature has: `id`, `title`, `tagline` (one punchy line), `description` (2–4 sentences of selling copy),
`highlights` (2–4 short bullet chips), `status` (`"available" | "coming-soon"`), and one `media` entry of type:

- `compare`: **before/after slider** (drag handle, also click-to-jump, keyboard arrows, touch; labels "VANILLA" /
  "{{MOD_NAME}}" in the corners; handle in section accent). Also support an optional `mode: "toggle"` that shows an A/B
  button pair instead of a slider (good for lighting changes where a slider confuses).
- `video`: muted loop, autoplay only when in viewport (Motion `useInView`), paused otherwise, poster frame, play/pause
  button.
- `image`: single full-bleed screenshot.
- `gallery`: 2–4 images in a small grid opening the lightbox.

Layout: alternate features left/right (media 60 %, text 40 %) on desktop, stacked on mobile. The first feature of each
section is a **hero feature**: full-width media with the text overlaid or below. `coming-soon` features get a small
"IN DEVELOPMENT" mono badge and slightly reduced media opacity.

Motion (via the shared `Reveal` / `Stagger` wrappers from the rules file): fade/slide-in on scroll (short, 300–500 ms, once), accent hairline draws in (`scaleX`), section glow fades in. Nav progress bar uses `useScroll` + `useSpring`. Shared element transition (`layoutId`) from gallery thumbnail to lightbox. Respect
`prefers-reduced-motion` (no autoplay, no animations).

## Content

The sections, features and copy are in `website/content/features.md`. Use it as written: don't rewrite the copy,
reorder features or invent new ones. If something in it doesn't fit the design, tell me instead of changing it.

Tone for any copy you do write (hero, install, FAQ, alt text): confident, cinematic, player-focused. Short sentences.
Benefits first, tech term second. Right: *"Sunlight now bounces. Step into a hut and the doorway spills warm light
across the floor, traced by real rays, not painted on."* Wrong: *"We hook the combine pass and replace the GTAO shader
with…"*

### Install / safety box (must be visible, not hidden in FAQ)
- Steam version of MGSV: TPP, game version **1.0.15.4** (title screen "1.15").
- **Single-player only.** Do not use with FOB or MGO online modes.
- Requirements: Windows 10/11, DirectX 11 GPU; ray-traced features need a DXR-capable GPU ({{GPU_REQUIREMENTS}}).

### FAQ drafts
Does it work online? (No, single-player only.) · Will it hurt performance? ({{PERF_ANSWER}}) · Can I turn effects off? (Yes,
every one, in game.) · Does it change my saves? (No.) · Do I need an RTX card? (Only for ray-traced lighting; the rest
runs on any DX11 GPU.)

### Footer disclaimer
"{{MOD_NAME}} is a fan-made modification. Not affiliated with or endorsed by KONAMI. METAL GEAR SOLID V: THE PHANTOM PAIN
is a trademark of KONAMI DIGITAL ENTERTAINMENT. All screenshots taken in game with the mod."

## Quality bar / acceptance criteria

- Lighthouse: Performance ≥ 90, Accessibility ≥ 95 on desktop. Lazy-load everything below the hero; videos `preload="none"`
  except the hero.
- Fully responsive from 360 px to 2560 px; no horizontal scroll; the comparison slider works with touch.
- Keyboard accessible: slider (arrow keys, `role="slider"`, `aria-valuenow`), lightbox (Esc, arrows), accordion, nav.
- Visible focus rings in the section accent. Text contrast ≥ 4.5:1 on the dark background.
- SEO/social: title, description, Open Graph + Twitter card image (`/media/og.jpg`), favicon.
- Builds with zero real media (placeholders), and with `npm run build` producing a static `out/`; `npm run lint` and `tsc --noEmit` pass with zero errors.
- Include `website/README.md` explaining: how to run it, how to add or edit a section/feature in `content/features.md`, the media naming
  convention, and recommended capture specs (16:9, 2560×1440, same camera position and time of day for before/after,
  videos H.264/MP4 ≤ 15 s, ≤ 8 MB, plus a poster frame).

Work in this order: scaffold + design tokens → section header + feature layout with placeholders → compare slider →
video + lightbox → hero/nav/scroll-spy → install/FAQ/footer → responsive and accessibility pass. Show me the page after
the slider works before polishing the rest.
