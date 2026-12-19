# GLOSSARY

Plain-language definitions. Add a term the first time it is used.

## RenderDoc

A free graphics debugger. It records one frame as a list of draw calls and the textures each one wrote. We need it to see *order* (which shader is SSAO), not just *names* of buffers.

## Frame

One still picture of the game, built 30–60+ times per second. Everything you see on screen in a given moment is one frame.

## Draw call

One "please draw this mesh with this shader" request from the game to the graphics card. A frame is thousands of draw calls stacked in order.

## Shader

A small program that runs on the GPU. The game already has hundreds of them; we will replace some, and add a few of our own.

## Vertex shader (VS)

The shader that runs once per vertex (corner of a triangle). It places geometry on screen.

## Pixel shader (PS)

The shader that runs once per pixel (roughly) and decides the colour that gets written. Most visual upgrades live here.

## Compute shader (CS)

A shader that is not tied to drawing triangles. Useful for blurs, AO, and other full-screen work.

## HLSL

High Level Shading Language. The language we write shaders in on DirectX. Files end in `.hlsl` or `.hlsli` (headers).

## DirectX 11 (DX11) / D3D11

The graphics API MGSV uses on PC. Our tools talk to it by sitting in front of `d3d11.dll`.

## Render target

A texture the GPU is currently drawing *into* (the output), as opposed to a texture it is *reading*.

## Render-target view (RTV)

The typed "window" onto a texture that says "draw colour here." A typeless texture (for example `R16G16B16A16_TYPELESS`) becomes useful once an RTV names the real type (`R16G16B16A16_FLOAT`).

## Depth-stencil view (DSV)

Same idea as an RTV, but for depth (and optional stencil). `R32G8X24_TYPELESS` plus a DSV of `D32_FLOAT_S8X24_UINT` means "this is 32-bit depth + stencil."

## Typeless format

A DirectX texture type that can be used as depth *or* as colour later, depending on the view. The create log often shows these (for example `R32G8X24_TYPELESS`) instead of `D32_FLOAT`.

## UAV

Unordered Access View — a texture the GPU can read and write in any order (common for compute-style post passes).

## G-buffer

In a deferred renderer, the scene is first drawn into several render targets that store facts (colour, normals, roughness) instead of the final lit image. Lighting happens in a later pass that reads those buffers.

## Deferred rendering

Draw "what is this surface?" first (the G-buffer), then light it in screen space. Opposite of forward rendering, which lights as you draw each object.

## Shader hash

A fingerprint of a compiled shader. Tools like 3DMigoto identify "replace this exact shader" by hash. Hashes change if the game build changes.

## DLL

A library file (`.dll`) the game loads. DirectX lives in `d3d11.dll`.

## Proxy DLL

A replacement DLL with the same name as a real one. The game loads *us*, we forward most calls to the real library, and we intercept the ones we care about.

## Hooking

Intercepting a function so our code runs first. How graphics mods see the frame. The game also checks for some hooks — that is the Phase 1 "hook check".

## Constant buffer

A small block of numbers the CPU sends to a shader each draw (camera matrices, sun colour, time, and so on).

## sRGB

A colour space that matches how ordinary 8-bit images are stored (darker mid-tones than linear). An `UNORM_SRGB` view means the GPU converts to/from that curve when you write or sample.

## Read-only depth view

A depth-stencil view created with `D3D11_DSV_READ_ONLY_DEPTH`. The GPU can still *test* against depth, but not *write* it — so another view can sample that depth texture in the same pass.

## Debug view

A false-colour picture of one buffer (depth, AO, luma, …) instead of the final shot. Used to check we hooked the right pass. Not on-screen yet in Phase 3.

## Reversed-Z

A way of storing depth where "far" is 0 and "near" is 1 (the opposite of the old 0=near convention). Better precision at long range. **VERIFIED** on this 1.0.15.4 field frame (sky depth 0, nearer ground larger).

## SSR

Screen-space reflections: fake mirrors from what’s already on screen (and a small reflection buffer), not a real ray-traced world. EID 13719 names `inRefMapImage` — **LIKELY** this.

## TAA

Temporal anti-aliasing: blend this frame with last frame, using motion vectors, to smooth jagged edges. Harder than it sounds. Phase 4.

## SMAA

A spatial anti-aliasing filter (smooths jagged edges using only this frame). ADR-0011: this is the TAA fallback if we never find motion vectors.

## DLSS / DLAA

NVIDIA-only anti-aliasing. **DLSS** draws the world smaller, then a neural network rebuilds a sharp full-size image. **DLAA** runs that same network at full size, so it smooths edges without a speed boost. Both need depth, per-pixel motion, and usually a sub-pixel camera wobble (jitter). RTX GPU. Not the same as frame generation.

## Render resolution (upscaling)

The size the game actually draws the world at, before the final picture is made. Upscaling (DLSS Super Resolution,
FSR, XeSS) draws at e.g. 67 % of the screen size and rebuilds the full size, so every pass before it gets cheaper.

## Frame generation

Makes an extra in-between picture from two real frames (using depth and motion), shown between them: the frame rate
on screen doubles, but the game still reacts at the real rate, and adds a little delay (latency). In-game: DLSS Frame
Generation (officially DirectX 12 only). Driver-level, no game code: NVIDIA Smooth Motion (NVIDIA app, RTX 40/50), AMD AFMF.

## Velocity map

A texture of per-pixel motion (how far this pixel moved since last frame). TAA uses it to line up last frame with this one. Can be a dedicated RG16 buffer, or rebuilt from depth and the camera.

## SSAO / GTAO / HBAO

Screen-space ambient occlusion: darken cracks and contact points using the depth (and often normals) already on screen. **SSAO** is the classic random-sample version (what Fox already ships). **HBAO** / **GTAO** walk the horizon around each pixel instead — usually better contact, less “dirt fog.” We replace Fox SSAO generate with **spatial GTAO-lite** (ADR-0014). Temporal GTAO needs motion vectors we do not have.

## Screen-space shadows

A different trick: march toward the **sun** (or a lamp) in the depth buffer and ask “does nearby geometry block this light?” That adds extra contact on the sunny side. It is not AO. Our pass does not use a light direction, so it is not screen-space shadows. Fox already has real shadow maps for the sun.

## 3DMigoto

An open-source DX11 wrapper used to hunt, dump, and replace shaders by hash. One of the injection routes we will test in Phase 1.

## ASI / ASI loader

A plugin (`.asi`) loaded by a small loader DLL. Common in GTA-style mods. MGSVFix and some MGSV tools use this shape.

## FOB

Forward Operating Base — MGSV's online mode. **Do not use this mod while playing FOB.**

## Hook check (`CheckModuleHook`)

A function in the game that looks at `d3d11.dll` and asks “has something intercepted DirectX?” If it thinks yes, graphics mods and debuggers usually fail to start. Documented on the MGSV Modding Wiki; we verified the wiki’s byte signature on our 1.0.15.4 exe.

## Wrapper vs hooking mode

A **wrapper** (proxy DLL) replaces `d3d11.dll` in the game folder: the game loads us first. **Hooking mode** leaves the real `d3d11.dll` and intercepts selected D3D11 objects later (what 3DMigoto’s `hook=` setting does). The hook check is aimed at the wrapper shape; whether hooking mode still trips it is a HYPOTHESIS we must test.

## Deferred context / command list

DirectX lets the game record drawing commands on a side context and play them later. **VERIFIED** on 1.0.15.4 (RenderDoc field capture: 17 deferred contexts, 84 `ExecuteCommandList`). “What is bound right now?” on the main context is then untrustworthy.

## Bind-time swap

We keep the game’s original shader object and our replacement, then choose which one to bind when the game says “use this shader.” That lets a hotkey flip back to vanilla without restarting. Opposite of replacing the object at create time (which is permanent until restart).

## Hotkey

A keyboard shortcut while the game is running. F8 here flips the AO probe on/off. A Windows beep confirms the key was seen even if the picture change is small.

## Bloom

A glow around bright bits (sun, lamps, specular). Built from a pyramid of blurry copies of the picture, then added back. Not the same as AO (cracks) or tonemap (HDR squeeze).

## Standard bloom

The common game recipe: **bright-pass** (keep only bright pixels) → shrink → blur (Gaussian/Kawase, often a mip pyramid) → add back onto the picture. Cheap. That is what Fox already does, and what our first extract replacement is.

## Convolution bloom

A different recipe: smear the bright image with a **large kernel** (a 2D pattern, sometimes an FFT so a wide kernel is affordable). Can look more like a camera glare. Heavier.

**What we ship now (ADR-0019):** a **separable Gaussian convolution** (horizontal pass, then vertical) in Fox’s existing 480×270 blur draws. That *is* convolution, just not FFT.

**Parked:** Unreal-style FFT / spectral kernel. Needs extra buffers we do not have a free slot for.

## inBloom

The texture named `inBloom` on the colour-grade pixel shader (`47d41359f6b415ce`). Extra High field: 480×270 resource 2345. **VERIFIED** (F9 glow-map A/B 2026-10-03): this is the glow around the sun/sky, not the earlier 15293 composite.

## Status HUD

Tiny on-screen text (top-left) showing whether AO, bloom, and grade replacements are ON or OFF. Drawn in the last copy-to-screen shader, **not** during Present (that crash is proven with IHHook). ON = ours, OFF = vanilla.

## Community Shaders menu

Skyrim Community Shaders’ in-game panel: checkboxes, sliders, and a blurb per effect. We want that later (Phase 9). We cannot copy how they draw it (ImGui in Present) while IHHook owns Present. Today we use the INI file, F8/F9, and the status HUD.

## Swapchain blit

The last fullscreen copy that puts the finished picture onto the monitor (here: draw 15989, hash `4ec0a8a72d2b4f2c`). After this, the game presents the frame.

## Bloom extract

The first downsample that fills the bloom chain: full picture 2146 → 480×270 buffer 2335, shader `c852433179703ced` (EID 14480). Same program also runs 2335 → 2340 (14496). Later unique blurs, then a shared copy into `inBloom`. Source 2146 here is **LDR 8-bit**, so the sky is already white.

## Bright-pass

Keep only pixels brighter than a cutoff, then blur those. That is how many HDR blooms avoid turning the whole sky into fog. On Fox’s 8-bit extract that cutoff cannot tell the sun from the sky (both are 1). We use a **local peak** instead: brighter than the neighbors.

## Lens flare

Streaks, rings, or ghosts from the camera lens pointing at a bright light. Not the same as bloom. Our milky disc on Snake was **veiling glare**: the whole sky smeared into a foggy oval.

## Veiling glare

A washed, foggy disc over the picture when a large bright region (the sky) is blurred and added back. Looks like a cheap lens flare. Vanilla MGSV does not do this.

## FILTERLUT

A 3D colour-lookup texture the game uses for grading (16×16 tiles packed from a 16×16×16 volume). Changing look can mean editing this **data**, not only a shader.

## Colour grade

The late pass that restyles the already-tonemapped picture (LUT) and mixes in bloom. Extra High: shader `47d41359f6b415ce` (EID 15553). Not the same as tonemap (the earlier squeeze to 8-bit in the lighting combine).

## Tonemap

The squeeze from bright lighting values into 0–1 the monitor can show. On this build that **LIKELY** happens in the lighting combine (13288 → 8-bit 2146), *before* the colour-grade LUT. Not the same as bloom (glow) or TAA (stabilize edges).

## Signature (byte pattern)

A short unique sequence of bytes used to find a function in the exe even if we also have a numeric offset. We search first, then trust an offset only if it matches.

## ImGui

A small in-game menu library (windows and buttons drawn on top of the game). IHHook uses it for the overlay you saw.

## Present

The DirectX call that shows the finished frame on screen (`IDXGISwapChain::Present`). Overlay tints draw just before this.

## Dispatch

A compute-shader run: “process this grid of tiles,” not “draw these triangles.” RenderDoc lists them as `Dispatch`. The grid size plus the UAV size tells us how the pass covers the screen.

## Event ID (EID)

RenderDoc’s serial number for one call in the captured frame. EID 8688 is “this exact Dispatch in this `.rdc`,” not a shader hash.

## Vtable

The list of function pointers inside a DirectX/COM object. Changing one slot means: when the game calls that DirectX function, our code runs first. That is how this dump intercepts `CreatePixelShader` without replacing `d3d11.dll`.

## Blinn-Phong

An older formula for the bright spot on a surface. “Normalized” means that spot cannot reflect more light than arrived. The 2015 Fox interview describes MGSV’s specular this way. VERIFIED 2026-10-09: the sun pass's lookup table is a normalized Blinn-like lobe (`analysis/materials.md`). GGX is the newer shape; ours is the `[sun_brdf] ggx` switch.

## BRDF

The rule a lighting shader uses to decide how much light a surface sends toward your eye, given where the light comes from and where you look from. It has a matte part (diffuse) and a shiny part (specular, the highlight and the reflections).

## PBR (physically based rendering)

Shading that follows real light rules: a surface never sends out more light than it receives, everything mirrors more at grazing angles (Fresnel), and a rough surface spreads the same highlight wider and dimmer. The point is that one set of materials looks right under any light. MGSV (2015) is an early PBR engine.

## GGX

The highlight shape most engines use today. Same bright centre as Blinn-Phong, but a longer soft tail around it, which reads as a glow on wet, oily or polished surfaces. Also called Trowbridge-Reitz (the same formula, found twice).

## Lambert diffuse

The simplest matte rule: a surface is as bright as the cosine of the angle between its normal and the light, the same from every viewing angle. Newer diffuse models (Burley / Disney, Callisto) add small effects on top: rough surfaces glow a bit toward the light at grazing angles (retro-reflection), smooth ones darken there.

## Dual-lobe specular

Two highlights of different sharpness mixed into one, with the same total energy: a tight one (the oily sheen on skin) and a wide one (the skin's general glow). One lobe cannot show both.

## Environment BRDF (split sum)

How strongly a surface mirrors its surroundings (sky, other objects) for its roughness and viewing angle, precomputed into a small table. Modern engines weight every reflection with it. Fox uses a simpler hand-made weight, `(1 - roughness) / 2 x Fresnel`, which keeps only 3-44 % of it (`analysis/materials.md`).

## Specular occlusion

Dimming reflections where something blocks the surroundings (under a roof, in a crevice). Fox approximates it with the sun shadow, which also dims reflections in open shade where the sky is still in view.

## Metallic workflow

The modern material inputs: per pixel a base colour, "is this metal?" and roughness; a metal takes its reflection colour from its base colour. Fox instead looks the reflection colour and strength up in a 256-entry material table by the material ID, so which surfaces are metal is fixed per material, not per pixel.

## Bent normal / visibility cone

For a point on a surface: the average direction in which it can still see the sky (the bent normal), and how wide that open patch of sky is (the cone). A spot at the foot of a wall sees sky only away from the wall, so its bent normal leans away and its cone is narrow. The archived RTGI rays measured both; our GTAO does not. ADR-0057 E2b would get the same answer from the visibility bitmask, by checking how open the directions a reflection looks along are.

## Lighting combine

The game pass that turns the lighting into a picture: per pixel it adds the specular light, multiplies the diffuse light by the surface colour, and applies the AO. We draw our own copy of it (`b94d5406d4afc98b`). It is the one place where the AO, the screen-space bounce and the sun's own share are all available, which is why ADR-0057 computes the sky reflection there.

## Visibility bitmask (SSILVB)

Our screen-space GI pass splits the half circle around each pixel into 32 slots, along a few directions, and marks each slot that nearby geometry blocks. Counting the free slots gives the AO; the slots that are open toward a lit surface give its bounce light. Because each blocker is given a thickness, a thin object in front of a wall does not darken everything behind it.

## Material ID

A per-pixel number meaning “this surface is skin / metal / cloth / …”. Fox writes it while drawing, then the lighting pass (and the skin blur) branch on it.

## Light probe

A baked sample of bounce light at a point in the map. Fox stores these as 2nd-order spherical harmonics (a compact blur of the surrounding light), per time of day and weather.

## Subsurface scattering (SSS)

Light that enters a surface, scatters inside, and comes back out — why ears and skin look soft. Fox’s version is a screen-space blur of the diffuse light, only where the material ID says skin.

## Shader bytecode

The compiled GPU program the driver actually runs (not the HLSL text). We fingerprint it; we do not commit the bytes.

## DXBC

The file format of that compiled bytecode. `CreatePixelShader` receives DXBC. A decompiler turns it back into rough HLSL.

## fxc

Microsoft’s shader compiler (`fxc.exe`, from the Windows SDK). Turns our HLSL into DXBC for shader model 5.0. `tools/validate_hlsl.py` already calls it.

## Shader decompiler

A tool that turns DXBC back into readable HLSL. The usual one for this workflow is HLSLDecompiler (`cmd_Decompiler.exe -D`). Its output is a reference to rewrite, not a file we commit whole.

## FNV-1a

A simple hash. We use the 64-bit version on pixel-shader bytecode so each unique shader gets a stable hex name for this build.

## Steam verify

Steam → game → Properties → Installed Files → "Verify integrity of game files". Redownloads any file that does not match the official copy. Last-resort rollback.

## Disassembly

Turning compiled shader bytecode back into readable GPU instructions (not the original source code). It shows what the shader actually does, step by step.

## Screen blend

Mixing two images as `a + b − a·b`. Like stacking two projector beams: it always brightens, but never goes past white. Fox uses it to add bloom.

## Gamma encoding

Storing colours bent (here: square-rooted) so dark tones get more precision in 8 bits. Square the value to undo it before doing light maths.

## Jitter

Moving the camera by a tiny, different sub-pixel amount every frame. Each frame then samples slightly different points inside each pixel; TAA/DLAA combines them into a smoother, sharper image.

## FXAA

Fast Approximate Anti-Aliasing. One full-screen pass that finds high-contrast edges and blurs across them. Cheap, but softens texture detail too. Fox's game uses it.

## SMAA

Subpixel Morphological Anti-Aliasing. Three passes: find edges, work out each edge's shape (using precomputed lookup tables), then blend only along that shape. Sharper than FXAA because it leaves non-edge detail alone.

## Contact shadows

Short shadows found by stepping from each pixel toward the sun through the depth buffer: if something on screen is in the way, the pixel is shadowed. They catch small details (grass blades, pebbles, folds) that shadow maps are too coarse to see.

## Bilateral (edge-aware) blur / upsample

A blur that only mixes neighbours that look like the same surface, usually judged by depth: a pixel on a rock ignores a neighbour on the far hill. Stops AO or lighting from bleeding across object edges. Fox stores depth next to AO (`aoBuffer.y`) so its AO blur can do this.

## Dear ImGui

A small open-source (MIT) library for drawing tool menus inside a game: windows, checkboxes, sliders. Community Shaders, ReShade and IHHook all use it. Our menu draws it right after the game's last copy to the screen.

## Window procedure (WndProc) / subclassing

The function Windows calls for every mouse move, key press and other message sent to a window. "Subclassing" puts our function in front of the game's so the menu can see input first, and keep it from the game while the menu is open.

## FFT ocean (Tessendorf waves)

Ocean waves made by adding up thousands of simple waves of different sizes and directions. A "spectrum" (here JONSWAP, measured from real seas) says how tall waves of each size are for a given wind; a Fast Fourier Transform (FFT) turns that list into a height map in one go, every frame. Fox's own ocean already did this at 64x64; ours uses three 256x256 maps (250 m, 37 m and 5.5 m tiles) so both big swells and small chop exist.

## Cascade (waves)

One of several wave maps that each cover a different size range, layered on top of each other so the sea doesn't visibly repeat.

## Choppiness / Jacobian

Real wave crests are sharp because water moves sideways too. "Choppiness" adds that sideways push. The Jacobian measures how much the surface gets squeezed; where it folds over (Jacobian below about 0.5) a real wave would break, so that is where whitecap foam is spawned.

## Screen-space reflections (SSR)

Reflections found by stepping along the mirrored view ray through the depth buffer until it hits something already on screen, then reusing that pixel's colour. Cheap and exact for visible objects; anything off screen falls back to a sky colour.

## Refraction / absorption (Beer-Lambert)

Seeing through water: the image underneath is bent slightly by the waves (refraction), and dimmed and tinted the deeper the light travels through water, red first, then green (absorption, Beer-Lambert law: light falls off exponentially with distance).

## Caustics

The moving bright lines on a pool floor: waves act like many small lenses, focusing sunlight in some spots and spreading it in others.

## Sun glitter / aureole

Glitter: the sparkles where individual wave facets point the sun straight at you. Aureole: the wide, softer halo of reflected sunlight around the sun's reflection, made by the many tilted facets further away.

## LEAN mapping

Storing both the average slope and the average squared slope of a surface in a mip-mapped texture, so distant pixels know how "rough" the sub-pixel waves are. Gives distant water the right wide, soft sun reflection instead of flickering.

## Unordered access view (UAV)

A way for a shader to write to arbitrary places in a texture (not just its own pixel). Our water shaders use one to mark where objects break the surface, for the ripple simulation.

## Wave equation (ripples)

A tiny physics simulation on a grid: each cell's height is pulled toward its neighbours', so a disturbance spreads out as rings. Obstacles act as walls (waves bounce), moving bodies push water up (wakes).

## Heightmap (terrain)

A picture where brightness is the ground height. Fox's terrain is one: a flat grid of vertices whose height is read from a 16-bit texture, so the ground is the same function of position everywhere. We read that same texture to know exactly where the riverbed, banks and shore are, instead of guessing from what the camera sees.

## Terrain blending

Making an object look set into the ground instead of placed on it: near the line where a rock or wall meets the terrain, its own colour, bumps and shine fade into the ground's, as if sand had drifted against it. Done after the scene's surfaces are drawn and before they are lit, using the height of each pixel above the terrain heightmap (ADR-0072).

## Tile table / atlas

How big heightmaps are stored: the world is cut into 64 m tiles; a small table says which piece of one big texture (the atlas) holds each tile's heights and at what detail level. Looking up a height means "table first, atlas second".

## Hull / domain shader (tessellation)

Two optional GPU stages that cut each triangle into many smaller ones on the fly. The hull shader says how many pieces, the domain shader places each new vertex. Limit: at most 64 pieces per edge, so a 400 m wide triangle can never get finer than about 7 m, which is why river detail has to be done per pixel instead.

## Froude number

Flow speed divided by the speed a wave can travel in that depth (sqrt of gravity times depth). Below 1 the water is calm and glassy; around and above 1 it breaks into standing waves, chop and white water. We use it to decide where a river is rough.

## Bernoulli surface

Fast water has lower pressure, so the surface dips where the flow speeds up (beside a rock) and bulges where it stalls (in front of it). The height difference is (speed squared before minus after) divided by twice gravity; real values are centimetres, so we exaggerate them.

## Pressure projection (Poisson solve)

The trick that makes simulated water go around obstacles instead of through them: take the flow you wanted, measure how much water would pile up or vanish in each cell (the divergence), and compute the smooth push (pressure) that removes exactly that. Solving for the pressure means repeatedly averaging each cell with its neighbours (Gauss-Seidel); starting from last frame's answer, a few rounds per frame keep it up to date.

## Red-black Gauss-Seidel (SOR)

A way to do those averaging rounds on a GPU: colour the cells like a chessboard and update all red cells at once, then all black cells, so no two cells that depend on each other change in the same step. "SOR" over-shoots each update slightly (factor 1.6) to converge faster.

## Advection (semi-Lagrangian)

Carrying something along with the flow. The cheap, stable way on a GPU: for each cell, ask "where was the water that is here now, one moment ago?" (step backwards along the velocity) and copy what was there. Foam, dye and smoke are all moved like this; it blurs a little, which suits foam.

## Foam field and lace

Two layers of the white water. The *field* is a coarse map (one number per 0.5 m cell) of how much foam there should be: rocks, rapids and shore add to it, the flow carries it downstream, it fades over a few seconds. The *lace* is the fine pattern drawn per pixel: moving noise that is cut off at a threshold which falls as the field rises, so a little foam is a few patches and a lot is an almost closed sheet with holes.

## Two-phase flow map

How to make a pattern follow a flow without stretching into streaks forever: draw it twice, one copy being dragged along for half a period and one for the other half, and cross-fade between them so each copy is reset while it is invisible.

## Overlay pass

A second draw of the same river mesh, with our pixel shader, on top of Fox's finished water. Fox's colours stay underneath; we only add (foam, streaks) or tint. Cheap to turn off and impossible to break Fox's own look with.

## Shader port (exact copy)

Rewriting someone else's shader by hand from its disassembly (the machine instructions) so that it produces the same pixels, then changing only what we want. We prove it by drawing the same captured frame with Fox's shader and with ours and comparing: here no pixel differs by more than 1 out of 255. Without that proof, "our version" is just a different water that happens to look similar.

## Wave field (height field)

A grid where each cell stores how high the water surface is and how fast it is moving up or down. Each cell is pulled toward the average of its neighbours, so a disturbance spreads out as rings; the current carries the rings downstream; walls (banks, rocks) reflect them. Here something that steps into or out of a cell pushes the water around it up or down, which is what makes the bow wave in front of a wading body and the wake behind it.

## Macro slope (surface tilt)

The slow tilt of the water surface over a metre or so (the dip beside a rock, a wave front), as opposed to the small ripples of the normal map. Fox's shader already bends reflections and the view of the riverbed by how tilted the water is at each pixel, so tilting the surface a little makes the water visibly react without moving any vertex.

## Waterline contact

What a depth camera sees of something standing in the water: the depth buffer pixels that lie 3 to 50 cm above the river surface. For a wading body that is its boots and calves, for a rock the rim where it meets the water. It does not depend on the terrain heightmap, so it works where the heightmap is off, and it is thin enough to follow the legs instead of the whole body.

## Moving average as a background

A number that follows another one slowly (here over about 0.3 s). Subtracting it from the current value leaves only what changed recently: a leg that has just arrived in a spot is "new" for a third of a second, then becomes background; a rock never is. That difference is what pushes the water, so a still body or a rock makes no waves.

## Impact foam

White water made where the current runs INTO something, in proportion to how head-on it hits (flow along a wall makes none), plus where a body moves through the water. It is carried a little downstream and fades in about a second. It is not made by speed alone: a fast, smooth river is not foamy.

## Screen-space reflection (SSR)

Finding what the water mirrors by following the reflected view ray through the depth buffer of the frame already drawn, and taking the colour there. It shows the real, lit surroundings (banks, rocks, Snake, a lamp at night) instead of a fixed picture of the sky; it cannot show what is off screen or hidden, so it fades out at the screen edges and falls back to the sky picture.

## Second material (Fox's river shader)

Fox's river shader can blend in a second look (here a whitewater texture with its own transparency and reflection) where a painted mask says. That mask is why only some rocks get splashes in Fox's game: someone painted them there. River v3 keeps the look and replaces the mask with its own impact foam.

## Fresnel reflectance

How much light a surface mirrors, depending on the angle you look at it. Water mirrors about 2 % looking straight down and 30-60 % at the low angles you usually see a river or lake from; at the horizon it is almost a perfect mirror. That is why distant water shows the banks and the sky, and the water at your feet shows the bed.

## Narrow-band waves (caustics)

A set of gentle waves that all have about the same length, running in several directions. Their curved surfaces focus sunlight into the net of bright lines you see on a sunny riverbed or on a wall above water. Random noise of all sizes focuses at every distance at once and only gives speckle; waves of one size form a clean net.

## Spray particles

Small camera-facing pictures (droplet clumps, mist puffs) thrown up, moved by gravity and air drag and drawn over the scene. Ours are thrown wherever the current hits a rock or a leg; Fox's are thrown only where an artist placed an emitter.

## B-spline (smooth interpolation)

A way to read a value between grid points that bends smoothly, with no corners at the grid lines. Straight-line (bilinear) reading makes slopes jump at every cell edge, which drew the grid's outline into the water around rocks.

## Ripple V (wake behind a leg in a current)

When water runs past a leg or a stick faster than small ripples can travel (about 0.4 m/s for ripples 10-15 cm long), the ripples cannot get upstream: they are swept back into a V that opens downstream. The faster the current, the narrower the V. Boats and ducks make the same shape on still water.

## Dispersion (waves)

Water waves of different lengths travel at different speeds: half-metre waves run at about 0.7-1 m/s, ripples of 10-15 cm at about 0.35 m/s. So a splash sends out fast long rings first and slow short ones behind them. A simulation with only one speed cannot do this; river v3's fine ripples use two layers for it.

## Flipbook (texture atlas animation)

One texture holding many frames of an animation in a grid (Fox's water splash: 8 x 8 frames, from a dense blob to scattered drops). A particle shows one frame after the other as it ages, blending neighbouring frames, like the pages of a flipbook.

## Airy waves (surface waves in Fourier space)

Linear water-wave theory: a small wave of any length k travels at its own speed, set by omega^2 = (g k + surface tension x k^3) tanh(k x depth). Splitting the water surface into its wavelengths (an FFT), each one can be advanced exactly by its own frequency and the result put back together. River v3's fine ripples do this (after Jeschke & Wojtan 2023), so rings and wakes disperse as in real water.

## Penumbra

The soft edge of a shadow: the band where only part of the sun is hidden by the caster. It is wider the farther the caster is from the surface the shadow falls on (a leaf 20 m up makes a blurry shadow, a boot on the ground a crisp one).

## Contact-hardening shadow (PCSS)

A shadow filter that measures, in the shadow map, how far the caster is above each pixel and blurs the shadow edge by that distance: sharp where things touch, soft far from them. Our sun pass does this for the ground; since 2026-10-11 the water uses the same filter, so a shadow edge looks the same on the bank and on the river.

## Decal (deferred decal)

A picture pressed onto surfaces that are already drawn, by changing the G-buffer (colour, normal) of the pixels under it instead of drawing new geometry. Fox draws its road marks and dirt this way; our footprints (ADR-0043) are a decal written into the G-buffer before any light is computed, so every lighting effect treats them as ground.

## Stencil

A small number (8 bits) stored per pixel next to the depth. Passes can write it and later passes can test it, to tag pixels ("this one moved"). In MGSV the motion pass sets it to 1 on moving pixels; it does not tag terrain.

## Contact map

Our world-anchored grid round the camera (2.5 cm cells) that remembers where the ground is and where something moving pressed it. It moves with you like a window over the world; what leaves the window is forgotten.

## Parallax (occlusion) mapping

Faking depth on a flat surface per pixel: walk the view ray into a height field until it hits it, then show the texture from that spot. A 3 cm footprint seen at a low angle then hides its far wall and shows its near one, without new geometry.


## Ray marching

Walking along a ray in small steps and adding up what you pass through (fog, cloud density) at each step. It is how volumetric effects are drawn: the cloud is not a surface, so there is nothing to "hit"; you sample it many times along the way.

## Phase function

How much light a particle of cloud or fog scatters in each direction. Cloud droplets throw most light forwards, which is why a cloud edge glows when the sun is behind it ("silver lining"). Henyey-Greenstein is the usual formula; two lobes (one forward, one backward) look more real than one.

## Perlin-Worley noise

A 3D pattern made by mixing smooth noise (Perlin) with cell-shaped noise (Worley). It gives billowy, cauliflower-like shapes, so it is the standard "material" volumetric clouds are carved from. We generate it at startup, no game asset needed.

## Weather map

A 2D top-down texture over the world that says, per place, how much cloud there is, what type (flat stratus or tall cumulus) and whether it rains. The 3D cloud shape is built from it, and it is also what makes cloud shadows on the ground match the clouds in the sky.

## Distance field (SDF)

For each pixel, the distance to the edge of a shape, negative inside it. Drawing a shape this way (instead of from a texture) gives smooth anti-aliased edges at any resolution and makes outlines easy: an outline is just "distance < a few pixels". The hitmarker strokes are drawn like this.

## Premultiplied alpha

A colour stored already multiplied by its opacity (a half-transparent white is `0.5, 0.5, 0.5, 0.5`). Layers combine as `new + old * (1 - new alpha)`, blend state ONE / INV_SRC_ALPHA. It avoids dark fringes at soft edges. Our hitmarker shader outputs it.

## Characteristic curve (H&D curve)

A film's response graph: how dark the developed film gets (density) for each amount of light (log exposure). Flat "toe" at the dark-exposure end, straight middle, flat "shoulder" at the top. Its slope is the film's contrast (gamma).

## Density (film)

How much light a piece of developed film blocks, on a log scale: density 1 lets 1/10 of the light through, density 2 lets 1/100 through. A film negative is light where the scene was dark and dense where it was bright; the print reverses it again.

## Negative and print

Movies were shot on a low-contrast **negative**, then copied by light onto a high-contrast **print** that was projected. The look of a film comes from both stocks together. Apocalypse Now: Kodak 5247 negative; our measured print data is Kodak 2383.

## Printer lights / printer points

When a lab copies a negative onto a print, it sets the red, green and blue light strength. One "point" changes one colour by 0.025 log exposure. This is how film was colour-corrected before digital grading ("timing" a print).

## LAD (Laboratory Aim Density)

Kodak's target density for a grey card on the print (2383: 1.09 / 1.06 / 1.03 for red / green / blue). Labs time prints so grey lands there; our model does the same.

## Halation

A soft reddish glow around bright lights on film: light passes through the emulsion, bounces off the film base and exposes the bottom (red-sensitive) layer again. Old camera stocks like 5247 had a black backing (rem-jet) that kept it weak.

## Film grain

The random speckle of film: the image is made of tiny dye clouds, so even a flat grey has density noise. It shows most in the mid-tones and is part of each frame, so it moves every frame.

## Flashing (film)

Giving the negative a small, even exposure before or after shooting. It lifts the darkest shadows and lowers contrast there; 1970s cinematographers used it to soften the look.

## Hair cards

How most games draw hair: flat strips of polygons, each with a texture of many painted strands and a transparency mask. MGSV's Snake is built this way. The alternative, "strands", draws every hair as its own thin curve.

## Alpha test (cut-out)

A shader throws away a pixel when its transparency is below a fixed threshold, so an edge is either fully there or fully gone. Cheap, but hair and leaves get hard, crunchy outlines.

## Stochastic (dithered) transparency

Instead of one fixed threshold, each pixel gets a different one from a small noise pattern. A temporal AA (DLAA, TAA) that sees the pattern change every frame averages it into soft, partly see-through edges.

## Anisotropic highlight

A shine stretched in one direction instead of a round spot. Hair, brushed metal and vinyl records do this because their surface is made of long parallel grooves or fibres. To draw it the shader needs the fibre direction, not just the surface normal.

## Kajiya-Kay / Marschner hair shading

The two classic hair lighting models. Kajiya-Kay (1989) makes a stretched highlight from the strand direction. Marschner (2003) treats a hair as a tinted glass tube: a white highlight from the surface, a coloured one from light bouncing inside, and a glow from light passing through. Most modern engines, Unreal's included, use a Marschner-style model.

## Tangent / binormal

Two arrows lying flat on a surface, following the texture's horizontal (tangent) and vertical (binormal) directions. Together with the normal they form a small local frame. MGSV's hair shader uses the binormal as the direction the strands run.

## Baked (pre-computed) lighting term

A value worked out early, here in the G-buffer pass, and stored for later passes instead of being recomputed per light. Fox works out the hair highlight once, for one light, and every later light reuses that stored number.

## Decompiler

A tool that turns a program's machine code (here `mgsvtpp.exe`) back into C-like pseudocode. Easier to read than raw CPU instructions, but it is a guess at the logic: no original names or comments. Ghidra (free, from the NSA) and IDA (paid) are the common ones.

## MCP (Model Context Protocol)

A standard way to plug a tool into an AI agent so the agent can call it directly, for example asking a decompiler "who uses this address?" instead of a human copying the answer back.

## exe+RVA (address in the game exe)

A place in `mgsvtpp.exe` written as an offset from where Windows loaded it ("relative virtual address"). The plugin adds
the module base at run time. Ghidra prints full addresses (`0x14...`); subtract 0x140000000 to get the RVA.

## Fox entity / property table

An object from Fox's level data (`.fox2`), for example `TppAtmosphere` (sun and sky) or `TppTonemap`. Each class has a
property table: name, type and byte offset of every setting, so "sunLux" is always the float at +0x24C of the object.
Reading that offset in game gives the live value.

## Material constant (`cPSMaterial[n]`)

The small array of float4 values a Fox material hands to its shader, filled by the game's CPU code before the draw.
Example: the combine's `cPSMaterial[0].xyz` is the tonemap curve (a, T, b).

## Priority slot (override stack)

Several parts of the game may want to set the same thing (level data, night-vision goggles, a cutscene). Fox gives each
a numbered slot; the lowest slot number that holds a value wins, and clearing it falls back to the next one.

## White point (tonemap)

The brightest scene value the tone curve still maps to full display white. In Fox's TppTonemap it is the `range`
setting: anything brighter is clipped.

## Lux

Unit of light falling on a surface. Direct midday sun is roughly 100,000 lux, a full moon about 0.1 lux. Fox's
`TppAtmosphere.sunLux` defaults to 150,000.

## Dominant light

Fox picks one "strongest light near the camera" each frame and smooths its direction; effects such as particles are
lit from that one direction. Not the same as the sun's shadow direction.

## Protected (scrambled) code

Part of the exe (every function we met at exe+6000000 or above) is deliberately scrambled by an anti-tamper tool, so it decompiles to odd
arithmetic. We may read the data it writes; we never hook, patch or call it (hard rule 1).

## Pointer / null check

A pointer is a number that holds the memory address of something else, like a note saying "the tonemap settings are
over there". Before the game has made that thing the note holds 0 ("null"); reading through a null pointer crashes, so
the plugin checks for null (and that the memory is readable) before every read.

## Bit mask

A whole number used as a row of on/off switches, one per bit: 0x8 = binary 1000 = only switch 3 is on. Fox's tonemap
uses one to say which priority slots currently hold a value.

## Probe build

A plugin build with extra log lines that only read the game's memory and write what they find to `mgsvcs_core.log`.
It changes nothing on screen. It turns a "the code says so" finding from the decompiler into "the game showed it".

## Weather fade (blend)

How Fox changes the weather without a jump. Its weather block holds three ids, the *current* weather, the *next* one
and the *requested* one, plus a number from 0 to 1 at byte +0x1C of the block: how far the picture has faded from
current to next. A natural change takes about 20 s of real time; when it reaches 1, current becomes next. Our
atmosphere layers (sun cone, shadow softness, haze, clouds) mix their per-weather settings with the same number, so
they fade together with Fox.

## Navier-Stokes (2D grid fluid)

The equations for how a fluid moves. The usual real-time version, used for smoke and by tools like FluidNinja, keeps a
grid of cells, each holding a velocity. Every step it carries the velocity along with itself (advection), then removes
any piling up with a pressure projection. Because the flow keeps its own memory from frame to frame, it swirls and sheds
eddies. Our river v3 projects Fox's flow map once and lets it settle into a steady current, which is why it does not
swirl on its own.

## Niagara (Unreal Engine)

Unreal Engine's built-in effects system for particles and GPU simulations. Its "simulation stages" run compute passes
over grids, and FluidNinja LIVE-2 is built from them. It only runs inside Unreal, so a Niagara effect cannot be moved
into another engine such as Fox: only the ideas behind it can.

## Shallow water equations (SWE)

A cheaper set of fluid equations for water that is wide compared with its depth (rivers, lakes, floods). Each grid cell
stores a water height and a flat velocity. Gravity pushes water down any slope of the water surface, so it runs
downhill, fills hollows and sends out waves that travel at sqrt(gravity x depth). Fluid Flux uses the full (nonlinear)
version. Our old v1b river used it too and was dropped, because small errors in the riverbed made fake currents in
water only 0.1-0.4 m deep. River v3 keeps only the linear version, small waves on top of a known flow, which has an
exact calm state.

## Vortex shedding (Strouhal number)

Water flowing past a rock peels off a swirl from one side, then from the other, again and again: a trail of alternating
eddies drifting downstream (a "Karman street"). How often they leave is set by the Strouhal number St = f x D / U (about 0.2
for a rock): a 1.6 m rock in 1.2 m/s water sheds one pair every ~7 s. Our swirl layer releases them on that clock, because its
0.5 m grid is too coarse to make them by itself.

## Staggered (MAC) grid

A way to store a flow on a grid: instead of one velocity in the middle of each cell, the sideways speed lives on the cell's
left / right walls and the forward speed on its front / back walls. The "water piling up" test then fits each cell exactly,
which removes the checkerboard pattern a centred grid lets through.

## Vorticity confinement

A small push that spins a swirl back up after the grid's blurring has slowed it down (Fedkiw, Stam and Jensen, 2001). Too much
of it turns every tiny ripple in the numbers into noise, so it is kept gentle.

## Visible sun (true sun)

The sun as the game's sky draws it. Fox lights the world from a separate light direction that never drops below about
24 degrees above the horizon (shadows stay short) and only dims and reddens that light toward dusk, while the sun in its
sky goes down to the horizon. With `[lighting] true_sun` our sky model, the S1 anchor and the clouds' light follow the
visible sun, so dusk gets a dusk sky; shadow directions stay Fox's.

## Fill pyramid

A stack of ever smaller copies of an image, each the average of the one below, in which empty pixels do not count. A pixel
without data reads the smallest copy that has data around it, so a hole of any size gets the nearest real values. Used for
the strip of the screen that the ray-traced light has not reached yet after a fast turn (`[lighting] rt_fill_nearest`).

## Cloud formation v2

`[clouds] formation`: the clouds' shapes from more than one moving field, so cells form and dissolve; cumulus that rises
("boils"); cloud banks tens of km wide; towers in the densest parts; a mid-level sheet (altocumulus / altostratus) set per
weather; cumulus that builds through the afternoon; clouds that arrive before rain and leave after it; rain and fog decks
without holes.

## Aerial perspective

Far things look paler and bluer (or greyer in bad weather) because the air between you and them scatters light toward you
and dims what is behind. A sky model that knows the air can paint this on every distance, so mountains fade into the sky
the way they do in real photos. It is a big part of why Death Stranding's landscapes read as huge.

## Level of detail (LOD)

Simpler copies of a model swapped in as it gets farther away, to save GPU time. "Higher LOD distance" means the detailed
copy is kept on screen for longer. It is chosen by the engine from the game's own model files, not by a lighting shader.

## Bokeh

The shape out-of-focus lights take in a photo: discs, or ovals with an anamorphic lens. Fox's cutscenes draw real bokeh
sprites; its gameplay depth of field is a plain blur without them.

## Per-object motion blur

Blur along the direction each thing moves on screen. Camera-only motion blur blurs the world when the camera turns but not
a running horse or a swinging arm; per-object blur needs a speed for every pixel, including moving models. Fox keeps such
a per-pixel speed image (FINDINGS "Velocity / FXAA passes", t3); whether its own blur uses it for moving models is not
checked yet.

## Height from normals (normal integration, Frankot-Chellappa)

Rebuilding a bump map from a normal map. Each normal says how steep the surface is at that texel; adding the slopes up gives the height. An FFT does it for a whole repeating texture at once. Normals that no real surface could have (painted or noisy ones) leave a "residual": how much of the slopes no height explains, 0 = a perfect height, about 0.7 = noise.

## Ground relief (carve-only displacement)

Moving the ground's own triangles (after tessellation splits them small) by a height read from a texture, so bumps are real geometry: they hide what is behind them, cast contact shadows and change the outline against the sky. "Carve only" means the ground is only pushed down, never up: things Fox placed on the flat ground (roads painted on top of it, grass roots, feet) are never buried, at the price of floating a centimetre or two over a dip.

## Fractional tessellation (fractional_odd)

A way of splitting triangles where the number of pieces can be 3.4 instead of only 3 or 4: the new points slide smoothly as the camera moves instead of jumping in when a whole step is reached. Used where the split depends on distance, so walking forward does not make the ground "pop".

## View culling (of patches)

Skipping geometry that cannot be on screen. Fox draws whole 64 m terrain patches, including the parts behind the camera; our hull shader checks each triangle against the edges of the view and gives the ones fully outside zero pieces, so the extra relief triangles are only made where they can be seen.

## Front-face-culled shadow map

A way to draw the sun's shadow map using only the surfaces facing away from the sun (the "back" faces). It avoids the speckled self-shadowing ("acne") that flat ground would otherwise give, without a depth bias. Fox's terrain uses it; it breaks when the ground gets small bumps, because every little wall facing away from the sun then counts as a shadow caster.

## Clip planes (decal segments)

Invisible flat cuts a shader uses to trim a drawing: whatever lies on the wrong side of a plane is thrown away. Fox cuts each road decal into a segment with four of them (two ends, two sides), written for the camera's view; drawing the decal from above needs the planes moved into the new view first.

## Debug symbols / .map file

Symbols are the human names of a program's functions and global variables (for example `fox::gr::...::Render`). Shipped games strip them, so Ghidra only shows `FUN_1402a3b40`. A `.map` file is a text list the compiler writes: every name with its address in that one exe. It gives names and addresses, not struct layouts (that would be a `.pdb`).

## Version Tracking (Ghidra)

A Ghidra tool that compares two builds of the same program and pairs up functions that match (same bytes, same strings, same call pattern). Once paired, names from the build that has them can be copied onto the build that does not.

## Lumen (Unreal Engine 5)

UE5's global illumination and reflection system. It keeps a simplified copy of the whole level (distance fields plus a "surface cache" of lit cards), so its rays can hit things that are off screen, and it averages results over many frames. The default "software" Lumen traces that simplified copy; "hardware" Lumen traces the real triangles with the GPU's ray-tracing units.

## Nanite (Unreal Engine 5)

UE5's geometry system that draws film-level triangle counts by streaming only the detail a pixel can see. More real geometry means more small shapes that cast and receive shadows and bounce light, instead of detail painted into a normal map.

## Virtual shadow maps (Unreal Engine 5)

UE5's sun shadow method: one huge (16k x 16k) shadow map split into tiles, only the tiles the camera needs are rendered. Shadows stay sharp from the player's feet to the distance, unlike a few cascades whose resolution drops with distance.

## Shadow map

A picture of the scene taken from the sun, storing only how far each point is from the sun. When lighting a pixel, the game checks whether something nearer the sun covers it: if so, it is in shadow. Its resolution decides how sharp and how detailed shadows are; Fox uses a few of them ("cascades"), each covering a bigger area with less detail, and stops at a fixed range.

## Porosity (wet surfaces)

How much water a material soaks up. Porous surfaces (soil, wood, cloth, rough stone) get darker when wet because water fills the pores; smooth ones (metal, glazed tile) mostly just get shinier. Puddles form where water collects in dips and act like small mirrors.

## Terrain sun visibility (ADR-0056 T1, "shadow top")

The mod's own map of where hills block the sun. For every spot on a grid round the camera it stores one height: anything
below it is in a hill's shadow, anything above it sees the sun. Built from the game's terrain in the background and only
rebuilt when the sun moves, so the shadows do not change when the camera turns, zooms or aims. Needed because the game's own
shadow map holds no terrain at all.

## Persistent ray world (ADR-0056 W1)

The copy of the level the ray-traced light uses. Today it is rebuilt from what the camera drew this frame, so anything off
screen (a tree behind you) casts no shadow and gives no bounce. The persistent version keeps each object after it leaves the
screen, one copy per object, until its place is seen empty.
## Light volume (irradiance probes, DDGI-style; RTGI v3)

A 3D grid of measuring points ("probes") fixed in the world round the camera, in nested boxes: close together near you, far
apart in the distance. Each probe sends rays in all directions every so often and remembers how much light arrives from each
direction, plus how far the nearest surface is in each direction. A pixel then asks the 8 probes around it, skipping any
probe that is behind a wall. Because the probes do not move with the camera, the light does not shimmer or swim when you move.
(DDGI = "dynamic diffuse global illumination", the published method this follows.)

## Occupancy brick (voxel world, ADR-0064 amendment 3)

Each 25 cm cube of the voxel world split into 4 x 4 x 4 small cubes of about 6 cm, one yes/no bit each (64 bits per cube):
"is there a surface here?". A ray that enters the big cube steps through the small ones, so window bars, a fence or a gap
narrower than 25 cm no longer block the whole cube, and the ray stops where the surface is, not at the edge of the cube.

## Sun memory (probe hits, ADR-0064 amendment 3)

The plan for lighting the surfaces the probes' rays hit: each one remembers whether the sun reached it, read from the game's
own sun shadow map while that map covers it, and keeps that answer when the camera turns away (until the sun moves). The
shadow map sees narrow openings the voxels cannot, and the memory keeps the answer from changing with the view.

## Hysteresis (probe blending)

How much of its old value a probe keeps at each update, for example 0.97 = keep 97 %, take 3 % of the new rays. High values
are steady but slow to follow a change of light; "change detection" lowers it for one update when the light clearly changed
(a lamp switched on).

## Clipmap / scrolling boxes

Nested boxes of data centred on the camera, each twice or three times the size of the one inside it. When the camera moves,
a box shifts by whole cells: only the new slice at the leading edge is filled, the rest stays where it was in the world.

## Surface memory (RTGI v3)

The mod's record, per small world cell (0.5 m), of a surface's colour (albedo) and the direct light on it, learnt from the
pixels the camera has shown. A ray that hits that spot later, even off screen, reads it to know how much light the surface
sends on. Successor of the "light memory".

## Near field / far field

Splitting indirect light by distance: the "near field" is what lies within a short radius of a point (the darkening in a
corner, under a crate, the colour of the wall right beside it), the "far field" everything beyond. The light volume covers the
far field; GTAO or short rays cover the near field.

## Light leaking

Light appearing where it cannot reach: sunlight on the inside of a closed hut, a bright line where a wall meets the floor.
It happens when a method blends light from points on the other side of a wall.

## ReSTIR

A family of methods that trace very few rays per pixel and then reuse the best rays found by neighbouring pixels and by the
same pixel last frame. Very detailed results, but they depend on keeping a per-pixel history on the screen.

## Screen probes (RTGI v2)

Measuring points placed on a grid fixed to the screen: one every 8 x 8 half-resolution pixels, on the surface that pixel
shows. Each sends 256 rays every frame and the pixels around it share its answer. Detailed, because they measure at the
surface itself, but they move over the world whenever the camera moves, and with no memory their answer changes with them.

## Screen history (temporal accumulation for GI)

Keeping each pixel's light from earlier frames and blending a little of each new frame in. "World-position history" finds
where the pixel's world point was last frame and keeps the old light only if it is the same surface. It removes most of the
grain and shimmer, at the price of a short delay when the light changes and possible faint trails behind moving things.

## Surface probes (surfels)

Small measuring points that lie on the surfaces themselves and stay fixed in the world (here: stored in the surface memory's
0.5 m cells). Like the light volume they are blended over time, but they sit on the wall or floor instead of in the air.

## Contact pass (screen-space, RTGI v3 round 3)

A cheap measurement made from the current frame's depth buffer: for each pixel, how much of the space right around it (a few
centimetres to a few decimetres) is blocked by nearby surfaces, and how much light those surfaces send back. It adds the small
shading of creases and the shadow under things standing on the ground, which the surface probes are too far apart to see. In
round 3 its search directions are fixed in the world, not turned with the camera, so walking does not change its answer.

## Horizon (in ambient occlusion)

In one direction along a surface, the highest point that blocks the view of the sky, seen from the pixel. The higher the
horizon, the less sky and bounce light reach the pixel from that side.

## Buried pixels (the truth's blind spot)

Pixels whose visible surface lies just behind a surface the rays see but the screen does not: ground the mod's relief
(tessellation) draws a few cm lower than the triangles the rays see, or the shadow pass's own copy of an object that differs
from the drawn one (a drawer drawn open, closed in its shadow copy; a character a little off). A ray that starts at such a pixel
hits that surface from behind at once, so the old path-traced truth read it dark. Since round 4 the truth's rays, like the
surface probes' rays, carry on past such a surface (`tools/ref_unbury.py`).

## Moving-object pixels (RTGI v3 in game)

The pixels that the game's own object velocity map marks as belonging to something that moves by itself: Snake, soldiers, D-Dog,
and also trees swaying in the wind (the same map DLAA reads). Probes fixed in the world cannot follow them, so in RTGI v3 these
pixels make no probe and take the coarser light volume instead (with the contact pass for their creases).

## Packed ray output (RTGI v2 layout)

The ray pass's result per half-res pixel as four 32-bit numbers: the bent normal (the average open direction), the sky
visibility, the bounce light, and the sun visibility. The game's resolve turns it into ambient light (bounce + visibility x
the sky light in the bent direction). RTGI v3 writes the same layout, so nothing after the ray pass has to change.

## Denoiser (a-trous, SVGF)

A filter that removes the grain from ray-traced results. "A-trous" averages a pixel with neighbours on the same surface, at
growing distances; SVGF also averages over past frames and adjusts the strength by how noisy each pixel is.

## Key light

The one strong light a scene is lit by: the sun by day, the moon at night. Our clouds have one key light at a time; the sky's
own glow is the soft "fill" on top.

## Earth's shadow / dip angle

After sunset on the ground, things higher up still see the sun for a while, because the horizon is lower from up there. The
dip angle is how far below the horizon the sun can go before a point at height h is in the earth's shadow: about
sqrt(2h / R) (R = the earth's radius): 1.3 deg at 1.6 km, 1.6 deg at 2.6 km, 3 deg at 9 km. That is why cloud bases glow
pink after the land is already dark.

## Instancing / instance buffer

Drawing one mesh many times in one draw call. Each copy gets its own position, rotation and scale from a separate buffer
(the instance buffer), one record per copy. Fox's grass, bushes and some rocks are drawn this way.

## Map(WRITE_DISCARD)

How the CPU fills a GPU buffer in D3D11: Map gives the CPU a pointer, Unmap hands the data back to the GPU. WRITE_DISCARD
means "throw away the old contents", so whatever uses it rewrites the whole buffer each time. The CPU can only write such
a buffer, never read it back.

## Clark-Evans ratio

A number for how points are spread: the mean distance to the nearest neighbour divided by what random points would give.
About 1 = random, above 1.3 = evenly spaced, below 1 = in clumps.

## Probe cascade (probe GI, ADR-0064 amendment 11)

One grid of light probes. The game uses three, nested and centred on the camera: probes 1 m apart up close (a box 32 m wide),
2 m apart around that (64 m), 4 m apart farther out (128 m). Each grid follows the camera in whole probe steps, so a probe never
moves with the camera, it is only replaced when it falls off one side and a new one appears on the other. A pixel takes its
light from the finest grid that reaches it; near a grid's edge it blends into the next coarser one, and past the last one the
game's own ambient light is used.

## Partial eye adaptation (Eye adaptation HUMAN, ADR-0063 H1)

How much of a change in light the eye makes up. A camera's auto exposure makes up all of it: a room ends as bright as
outdoors. A human eye makes up only part: with c = 0.7, a room 7 stops darker than daylight still looks about 2 stops darker
once your eyes have adjusted. The eye also adjusts at different speeds: to bright light in about half a second (the glare
when you step outside), to the dark slowly (most of it in a few seconds, the last stop over about a minute).

## Surface cache (voxel GI v2, ADR-0068)

A memory of how much light reaches every small piece of surface the camera has seen: each 25 cm voxel keeps, for each of its
six sides, the light arriving there from the sky and bounced off everything around it (worked out by rays through our copy of
the world, a few each frame, averaged over about a second and a half). A pixel then just reads the pieces around it. Because
the memory lives on the surfaces, not on the screen, turning the camera does not change it and nothing smears.


## Engine scene (ray world v4, ADR-0069)

The list of everything the game has loaded into the level (buildings, rocks, props, trees, grass, characters, the
terrain), read straight from the game's memory, whether the camera sees it or not. Rays need the whole world: a tree
behind the camera still casts a shadow in front of you. Our first ray tracing copied only what was drawn this frame, so
things vanished from the ray world whenever they left the screen.

## Detour (in-memory hook)

A way to run our code when the game calls one of its own functions. We overwrite the function's first few bytes, in memory
only and never on disk, with a jump to our code. Our code then runs the original first bytes (kept in a small
"trampoline") and jumps back. We check the bytes first, so on a different game version nothing is changed.

## BLAS / TLAS

How ray tracing hardware finds what a ray hits quickly. A BLAS (bottom-level structure) is one model's triangles sorted
into nested boxes, built once and reused. A TLAS (top-level structure) is the list of where each model is placed this
frame: a thousand copies of one rock are one BLAS and a thousand TLAS entries.

## Multiple scattering (clouds)

Light that bounces many times inside a cloud before it leaves. It is why a thick cloud's inside glows softly instead of being black where the sun cannot reach directly. Games approximate it with a few cheap "octaves" instead of tracing every bounce.

## Dimensional profile (clouds)

Guerrilla's name (Nubis) for a 0-1 measure of how deep a point is inside a cloud: 0 at the edge, 1 at the core. Lighting uses it to make edges darker and the inside glow, and to darken the ambient sky light deep inside.

## Draine phase function

A phase function shape (from astronomy) that, blended with Henyey-Greenstein, matches real water-droplet (Mie) scattering closely (NVIDIA 2023): a very strong forward peak (silver lining) plus the faint backward glow (glory) that a double HG misses.

## Field of view (FOV)

How wide the camera sees, as an angle. Wider = more of the scene on screen, things look smaller and stretched at the edges.

## Weapon FOV (viewmodel FOV)

In first-person games, the gun and hands are drawn with their own, narrower field of view than the world, so they neither stretch nor poke into walls.

## ADS (aim down sights)

Aiming by looking through the weapon's own sights (iron sights or scope) instead of shooting from the hip.

## Aim assist

The game nudging your aim toward a target (slowing the camera near an enemy, or snapping onto one). Common for controllers; usually unwanted with a mouse.

## Near clip plane

The closest distance a camera draws. Anything nearer is cut away, which is why a camera inside a head can show the inside of the face.

## Inverse kinematics (IK)

Working out how to bend a chain of bones (hip, knee, ankle) so its end (the foot) reaches a chosen point. The motorcycle's feet-on-pegs uses it.

## Bone palette

The list of bone matrices the game uploads for one skinned draw (here 32 per draw). Each vertex is moved by a few of them. Reading it gives where each bone is this frame.

## Correlation (r)

A number from -1 to 1 for how closely two series move together: 1 = always together, -1 = always opposite, 0 = unrelated. The FPS probe uses it to find which value in the game's memory is the camera's angle.

## Courant number

In a grid simulation of waves: how many cells a wave may travel in one time step. Above 1, the numbers blow up (the screen fills with spikes or NaN). Crest keeps it at 0.7 by capping the wave speed, which is why its leg ripples stay stable (ADR-0077).

## Jacobian (foam)

A measure of how much a small patch of water is stretched or squeezed by the waves: above 1 = stretched, below 1 = squeezed, below 0 = the wave has folded over itself (a breaking crest). Ocean foam is drawn where it is low (ADR-0077).
