## Phase 1

- The game checks `d3d11.dll`. We did **not** patch the Steam exe. IHHook as `dinput8.dll` plus our `mgsvcs_core.asi` is the injection route.
- Renaming 3DMigoto to `.asi` fails (error 1114). Hooking Present while IHHook is installed **crashes**, even with no draw.
- CreatePixelShader dump worked: **720 unique** hashes (FNV-1a 64-bit of bytecode, no programs stored).
- Magenta swap at create time turned the IHHook overlay pink; turning `tint_simple_ps` off restored it. Fox world shaders were not in that small-size filter.
## Phase 2 (in progress)

- Next: log texture sizes and formats as the game creates them, so we can guess which buffers are depth vs colour. A hash is only a name until we know what pass it belongs to.
- Texture log: **32-bit depth+stencil** targets exist (and 24-bit ones too). Colour still unlabeled. We have not proven reversed-Z.
- Video settings matter: they change buffer sizes and can turn whole effects (SSAO, shadows) off. Freeze them once we write them down.
- Extra High turned 2048 shadow maps into **8192**. Views named the types: depth is **D32 float**, colour RGBA16 is **float**, R8 is **unorm**. The resolution menu can stay grey; the log still showed 1920×1080 in the field.
- Only **three** UAV views in the field: full-screen float RGBA, full-screen R8, half-res float RG. Those are the compute/post write targets. Dump-only recon cannot name which shader is SSAO yet.
- Next tool is **RenderDoc** (records one frame’s draw list). That needs a patched *copy* of the exe, never the Steam file, and your OK first.
- You said yes. Steam exe still unpatched. Extra file `mgsvtpp_offline.exe` has the two-byte jump. Delete that file to undo. Never FOB on it.
- IHHook is off for the RenderDoc session (`dinput8.dll` renamed). Steam TPP will not load our plugin until we put that file back.
- RenderDoc capture worked: night Afghanistan field. The game really does record work on side lists and play them later (**deferred contexts**). This frame had **five** compute dispatches — likely the post/AO writes. IHHook is back on for normal Steam play.
- Those five writes: two on half-res RG16 (a blur-shaped pair), one full-screen R8 (AO-shaped), two on HDR colour later in the frame (another blur-shaped pair). Names still guesses; the buffers are proven.
- EID 8688’s shader literally names `aoBuffer`, `depthBuffer`, and `resultBuffer`. Half-res RG16 is AO; the R8 pass is the depth-aware full-res result. That is the pass we would replace first for an AO upgrade.
- 8674 and 8679 bounce AO between two 960×540 textures (ping-pong blur). That chain is proven.
- The big RenderDoc export **did run** even when the Python window looked empty (it writes a file). Raw AO is a **draw** (Colour Pass #5), then compute blurs and upsamples it. Bloom-like mips are later colour passes, not those five computes.
- Tonemap is the HDR-to-monitor squeeze. Late frame: HDR filter → first BGRA write (13288) → bloom mips → one-draw apply (15277) → 256×16 strip (LUT-shaped) → HUD → blit to the sRGB swapchain (15989). Hashes still needed.
- Those five draws are all a 3-triangle fullscreen pass. Hashes match the 720 we logged at create time. 13288 is the big “put the scene together” shader (albedo + lights + fog + AO → 8-bit colour). Bloom is a later mix. The last draw is just a copy to the screen. There is no extra tonemap shader in that set.
- SSAO *starts* as a huge pixel shader (depth + normals + a 128×128 noise/reflect texture) writing half-res. Compute only blurs and upsamples. Colour grading is real: a 16×16×16 cube is flattened to a 256×16 strip, then a later pass samples it as `inColorLUT` together with bloom.
- The five computes are now hashed. Three are tiny SSAO blur/upsample programs. The other two filter the *lighting* buffer using depth and normals — not bloom. We are still in “map the frame,” not “change how it looks.”
- This capture has no extra full-screen RG16 “motion” buffer. The only unused full-screen colour texture (2149) is probably last frame’s picture. TAA may not exist as a named pass; FXAA-at-the-end is still the Courrèges story until we prove it.
- 2149 is just a copy of the scene colour (2146), three times a frame. Pass 10 is another copy, not motion. A later fullscreen pass names a reflection map — that is probably SSR, not TAA. Depth sampling needs one more script run (API fix).
- Reversed-Z is real on this build: the sky’s depth is 0, closer ground is a little bigger. Far = 0. That matches what Courrèges described. Camera numbers can wait until we need TAA.
## Phase 2A frozen / Phase 3

- We stopped mapping this capture. TAA will probably be a sharpening/SMAA-style filter, not true TAA, unless a later capture shows motion vectors.
- Shared shader helpers now compile (colour, reversed-Z depth, heatmap). Nothing new is drawn in-game yet.
## Phase 4 (started)

- We can swap one Fox pixel shader by its hash at create time (same door as the magenta test). The first AO “upgrade” is a probe: a constant, not better shading. `probe=0` until you turn it on.
- The swap **did run** (log said so). The picture barely changed because we only stubbed the first AO step; blur, upsample, and lighting still drew real-looking dirt. Your eyes were right to be unsure.
- Next probe writes **zeros** and also stubs the upsample compute. F8 flips that live (we keep both shaders and swap at bind time, including Fox’s side command lists). A beep means the key was heard. We cannot put a checkbox on screen: Present still crashes with IHHook.
- F8 A/B is proven: zeros → almost-black ground (occlusion 0 means “fully in shadow”); F8 off → normal night. Sky stays lit. The first 1,1 probe looked like vanilla because 1 means “not occluded.”
- We will not clone Fox SSAO. The upgrade is **spatial GTAO** (horizon search) in the generate pass; blur/upsample stay. No temporal GTAO until we have motion vectors. Bent-normal GTAO would need the lighting combine, later.
- First GTAO look: extra dark in rock cracks (the right kind of shadow) but speckled. Four fixed search directions make a grid the Fox blur cannot fully hide. Next: spin those directions with the game’s 128×128 noise texture.
- After that spin: GTAO is clearly on. Cracks and bushes pick up volume; the sun blob on the ground does not move. Working ≠ prettier than Fox yet.
- Bloom is the glow around bright things, built from blurry downsized copies then added back. First test: turn that add-back off (F9) and see if the sun bloom shrinks.
- Looking at the sun after F9 did nothing. The log still swapped that first composite, so we killed a pass the screen does not show. Next test draws only the later grade’s bloom texture (a loud, ugly glow map on purpose).
- That glow map is real: F9 on = blurry dark picture of the cliffs/sky; F9 off = normal. The HUD stays sharp, so it is drawn after bloom. Quality bloom must change how that small texture is *built*, not the colour-grade look-up table.
- No new capture needed: the old Extra High night file still named those shaders. The last copy into bloom is a *shared* copy program, so we must not replace it. We will black the first downsample instead (F9) and see if only the sun halo dies.
- Present cannot show a menu (it crashes next to IHHook). The ON/OFF labels are drawn in the last copy-to-the-monitor shader instead.
- Those labels mean **ours vs vanilla**, not “is the picture pretty.” `BLOOM ON` during the kill test meant our black extract was running (halo gone). Next was a bright-pass; then a separable Gaussian convolution in Fox’s own blur passes (not FFT).
- First convolution look was too hot. We raised the brightness cutoff, lowered intensity, and used a narrower blur.
- A Community Shaders–style menu (toggles, sliders, descriptions) is the right *later* UI. We cannot draw it in Present next to IHHook. For now: INI + F8/F9 + the corner labels.
- Bloom is not the same as lens flare. Bloom = glow around bright bits. Flare = streaks from the lens. Our milky disc was the *sky* being smeared (veiling glare) because the extract buffer is 8-bit and the sky is already white.
- The hexagonal sun orbs *are* Fox’s bloom. Replacing the first downsample killed them. Quality bloom now keeps that downsample and only changes the blur.
- Quality bloom did not beat Fox (sky disc, or killed orbs, then a blur that still looked wrong). It is parked. Next is the colour LUT: F10 copies the picture with no grade, so we can see what that pass is doing.
- F10 skip-LUT is *not* “better grade.” `GRADE ON` = white clipped sky (raw 8-bit). `GRADE OFF` = Fox LUT + bloom. Keep-bloom test: arm glow came back; LUT is what fixes the sky.



## Phase 4 (summary)

- Copy first, change second: grade, lighting combine and FXAA→SMAA were each matched to Fox before any "upgrade". Identical A/B is the proof the copy is right.
- A test can lie: the first tonemap A/B looked identical because our shader never loaded (a `\b` path typo). Always check the log line that says our code ran.
- Fox's own curve leaves daylight almost linear; the white sky is a separate, later pass. Measuring (the bar readout) beat guessing.
- DLAA needs trustworthy motion for every object; without it Snake jitters. SMAA needs only the picture, so it shipped.
- Big mods (Community Shaders, NaturalVision) win mostly in lighting and data; their ideas map onto the passes we now own.
- Cost: nothing dropped below the 60 FPS cap; exact milliseconds still unmeasured.

## Phase 5 (summary)

- Lighting is per-light deferred: one fullscreen sun pass (with Fox's cascaded + cloud shadows), then lamps; our lighting-pass copy combines them.
- Redirecting a pass (draw it into our own buffers, then write the result back) beats copying a 540-instruction shader: Fox's code stays the source of truth.
- Fox's sun pass *writes* stencil while it tests it. Drawing it twice silently threw our result away; the stencil log line proved it.
- Debug views must be drawn after lighting and grading. Two wrong conclusions came from views tinted by surface colour.
- Contact shadows: Bend Studio's algorithm (Apache-2.0); foliage lightened via Fox's own translucency value.
- GI: visibility bitmask (SSRT3, MIT) gives bounce + AO in one pass. AO now darkens ambient, not sunlight; multi-bounce reuses last frame.
- Impact comes as much from AO on ambient light as from bounce light, which is how Community Shaders' SSGI looks so strong.

## Phase 7 water (started 2026-10-05)

- Fox's ocean is already an FFT ocean, just tiny (64x64) on very coarse 312 m tiles; the shader's debug names told us everything it reads.
- Fox draws the sky after the ocean, so water can't reflect the real sky from the current frame: we blend Fox's own sky colours into Fox's far fog instead.
- Rivers are a different shader that already gets a copy of the scene: refraction there was "free".
- RenderDoc can replay a capture with our shader swapped in and save a picture: we could tune the river without the game running.
- Distant detail must be smoothed on purpose, or it turns into speckle (river normals, ocean sun reflection via LEAN).


## Film look / "80s movie filter" (ADR-0047, 2026-10-14)

- Kojima's cut filter was an "80s *movie* filter": a film print look, not VHS. Apocalypse Now was shot on Kodak 5247.
- Film = negative (low contrast, colour character) x print (high contrast); the print's measured curves come from Kodak.
- A game image is already tone-mapped: undo the game's curve only where the 8-bit value still knows the brightness.
- Fox's per-area LUT = a tone curve + colour moves; keep the colours, let the film make the contrast.
- Grain goes after anti-aliasing, or AA smears it; the HUD comes after that, so grain sits between the two.
- Verify each layer against a reference: Python model -> C++ port -> real shaders on captured frames.
