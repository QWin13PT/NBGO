# CGWORLD 2015-10 — MGSV production special (Chinese translation)

Source: https://www.cnblogs.com/TracePlus/p/4874217.html  
Translator’s note on the page: Japanese *CG World*, October 2015. Posted 2015-10-13.

**HYPOTHESIS** for exe **1.0.15.4**. This is a magazine interview about how the game was built, not a capture of our PC build. Do not paste the article into the repo. Re-check every shading claim against a dumped shader or a RenderDoc pass.

## Shading facts that change our plan

- **Specular is normalized Blinn-Phong**, with a slightly improved normalization (background team, via this translation). Diffuse is not named. A GGX / dual-lobe upgrade is a change from this model, pending the lighting shader on our build.
- **Roughness varies with view direction** as an engine shader feature. Courrèges also reported view-dependent roughness in the G-buffer. The lighting pass may already be reading a view-adjusted roughness. Do not add a second view term until the shader shows where that adjustment happens.
- **Deferred.** Debug views named in the article: albedo, specular, normal, Fresnel. Lighting is a later pass over those buffers.
- **Material ID** is written to a buffer at draw time. Lighting picks a custom shader from it. Weapon roughness can be overridden. **FOVA** is their variation database (colors, camo), not a GPU technique we reimplement.
- **Skin:** screen-space subsurface scattering on the **diffuse** lighting result, only where Material ID is skin. A specular upgrade and that blur are separate. Replacing the lighting shader must leave the ID the skin pass reads intact.
- **Hair:** anisotropic specular along the texture’s vertical axis, plus a translucency map for a simple backlight. Its own shader.
- **Wet / dirt:** a mask (blood / soot / wet) plus vertex color. Wet darkens albedo and raises specular. Rain occlusion is artist-placed cards, applied in screen space, and it shows up in the roughness view.
- **Indirect light:** 2nd-order spherical-harmonic light probes, baked per place, time, and weather. Open world mostly auto-placed. A destroyed lamp is a separate stored term. This is the GI.
- **Local lights:** intensity in lumens, color as Kelvin (or raw RGB). Shadow and specular can be turned off per light. Old platforms sometimes used a texture for the light’s shape.
- **Exposure:** applied to the lighting, with artist EV corrections for day, interior, and night, so auto-exposure does not turn night into noon. A display curve (GT-style) has to sit beside this, or night and interiors flatten.
- **Sky:** approximate Mie + Rayleigh, sun from a simple earth model, sunset red boosted by hand, night brighter than reality. Current-gen stars: about 5000, magnitude 6 and brighter, placed from a star chart.
- **Time:** 14 zones, denser at dawn and dusk, linearly blended. On the order of 200 environment parameters; the sheet including post toggles is about 1400 rows. Indoor / forest are tags.
- **Post they already shipped (current-gen / PC):** bloom with screen-space lens flare; screen-space reflections with a max ray distance and a roughness cutoff; aperture-shaped depth of field; SSAO. Transparents on every platform go into a smaller buffer in **LDR**.
- **PC Extra High** (same article): more distant lights, higher-resolution shadows with smoother filtering, higher-precision SSAO that reads the normal map, plus a simple raymarched cloud layer. Materials were not a separate renderer. Do not re-do that pack blindly (see Beyond Ultra Settings).
- **Water:** ocean waves from FFT slope/height textures (geometry only up close); foam in one texture’s RGB; sun glint can be pushed by art. Rivers reuse the deferred image but only ambient + the sun, and reflect a clear-day cubemap recolored for time and weather. Wading ripples are a screen-space bump blended into the normals.
- **Distance:** past the active area (article: about 320 m) terrain uses a cheaper shader on a unique “world texture,” not the tiling material. A near-only BRDF swap can seam there.
- **Normal bake:** their tool writes flat normals as **127, 127, 255**. Relevant when we decode a normal map.
- **Load:** in combat the engine lowers expensive features by a priority list to hold frame rate. Extra GPU cost competes with that.

## Cuts named in the interview

**Extra High already turns these up** (same art, heavier settings): distant lights stay active, higher-resolution shadows with smoother filtering, sharper SSAO that reads the normal map, and an extra simple raymarched cloud layer. Old-gen also had fewer particles, simpler light shapes, and could leave demo effects off. Skin SSS is described as current-gen and PC.

**Still simplified on that top PC mode** (fair mod targets):

- Specular is normalized Blinn-Phong.
- Screen-space reflections have a ray-length limit and a roughness cutoff that disables them to save cost.
- Transparents on every platform, including PC, go into a smaller LDR buffer. The effects team called full-quality transparency incompatible with 60 fps.
- Rivers are lit by ambient + the sun only. Reflections are a clear-day cubemap, recolored for time and weather.
- Ocean displacement is near-only; far water is a cheaper shader.
- Past ~320 m, terrain uses a unique world texture and a simple shader.
- Hair SSS is a translucency map, not the skin blur.
- During combat the engine lowers expensive features by a priority list to hold frame rate. Added GPU cost competes with that.

**Gameplay choices, not missing features:** night is brighter than reality; sunset red is boosted; they chose not to draw full detail past ~100 m because stealth does not need it and draw calls would not allow it.

## Ignore for this project

PhotoScan, World Machine, Maya/Mudbox bake tools, Face Robot, Marvelous Designer, motion graphs, the demo sequencer, asset databases. That is how they authored content. We do not replace those files.
