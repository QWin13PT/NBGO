# Phantom FX (Nexus 2672) - how it gets frame generation and DLSS SR into MGSV

Desk read 2026-10-26, nothing built. Source: github.com/teemupynnonen/mgsv-phantom-fx (MIT, pushed 2026-10-26),
files read: `src/presenter.cpp/.hpp`, `src/frame_generation.hpp`, `src/render_scale.cpp`, `src/ui_redirect.hpp`,
`docs/DEVELOPMENT.md` (sections "Frame generation", "FSR frame generation", "Frame rate", the DLSS / UI-size
part of the upscaler section). Same exe as ours: Steam 1.0.15.4. They run as a ReShade 6.8 add-on, not under IHHook.
Their route is a port of a Days Gone add-on (1.7.1) they cite.

Tags: VERIFIED (source) = read in their code / their dev notes; their in-game claims stay theirs until we test.

## 1. Frame generation on a D3D11 game: a stand-in swap chain, no Present hook

**VERIFIED (source):** they never hook `IDXGISwapChain::Present`. They detour DXGI's own
`IDXGIFactory::CreateSwapChain` (factory vtable slot 10; the function address is read from `dxgi.dll`'s file and
relocated, because overlays can rewrite the table in memory). When the game makes its D3D11 swap chain they hand it a
**fake `IDXGISwapChain4`** of their own:

- Its back buffer is a plain D3D11 texture created `SHARED | SHARED_NTHANDLE`; `GetBuffer(0)` returns it. The game,
  ReShade and every D3D11 add-on render into it as if it were the real one.
- A native **D3D12 device on the same adapter** opens that texture and makes the **real flip-model swap chain**
  (`FLIP_DISCARD`, sRGB format dropped to UNORM, same bits) through Streamline's proxy factory/queue (DLSS-G) or
  AMD's frame-generation swap chain (FSR FG).
- Each game `Present` on the stand-in: D3D11 signals a shared `ID3D11Fence` + Flush; a D3D12 copy queue waits on it,
  copies the shared back buffer into the real swap chain's current buffer, tags depth / motion / hudless for
  Streamline (`eOnlyValidNow`, copied inside the same list); D3D11 waits on the GPU for the copy before drawing the
  next frame; the present queue waits for the copy; then the real `Present`.
- `ResizeBuffers` waits both devices idle, resizes the real chain, re-creates the shared back buffer. Fullscreen state,
  HDR metadata, colour space, latency calls pass through. Frame statistics report the game's own present count
  (frame generation presents 2-6x per game frame).
- If Streamline / FSR does not start (GPU, missing DLLs) the original `CreateSwapChain` runs: game unchanged.
- Decided at start-up only (`frame_generation` in their INI; restart to turn on); multiplier changes apply live.

**Inputs FG needs** (`frame_generation::Inputs`): render-size depth (`R32_FLOAT`, reversed-Z) and motion
(`R16G16_FLOAT`, render pixels, no jitter) = the same textures their DLSS SR already makes, created shared; a
**hudless colour** at output size; jitter; a reset flag; a Streamline camera (Fox's mirrored-x view converted:
first column of P negated, `clipToPrevClip` from the motion pass). Hudless detail: Fox's `GammaControl` changes every
pixel (brightness), so they record the `GammaControl` draw a second time from a copy taken after DLSS and before the
HUD, into a shared `R8G8B8A8` texture. Frames with no DLSS run (menus, loading) switch FG off until DLSS runs again.

**Reflex:** they detour the main loop's frame start `0x7F840` and frame end `0x7FDB0` (prologue bytes checked) to
place Reflex sleep / simulation / render markers with one frame number on all threads. Required for DLSS-G pacing.

**FSR FG** uses the same stand-in; AMD's swap chain generates on the queue it presents from, so it gets the copy queue.

## 2. Why this beats the wall in our ADR-0059 "Not in this ADR: frame generation"

| Our blocker (ADR-0059, FINDINGS "Upscaling / frame generation feasibility") | Their answer |
|---|---|
| DLSS-G has D3D12 / Vulkan entry points only | Present through a D3D12 swap chain; D3D11 keeps rendering, interop via shared texture + shared fence |
| FG must sit at Present, and hooking Present crashes beside IHHook (ADR-0008) | No Present hook at all: the game calls *their object's* `Present` |
| DX11 FG mods pin old Streamline / DLSSG DLLs | They use Streamline 2.14.1 normally, on a real D3D12 device |

## 3. The new blocker for us: IHHook's Present detour

**VERIFIED (IHHook source, `IHHook/D3D11Hook.cpp`, GitHub TinManTex/IHHook):** IHHook MinHooks DXGI's Present
function and in its detour calls `swap_chain->GetDevice(__uuidof(ID3D11Device), ...)` **without checking the
result**, then runs its ImGui D3D11 overlay.

With a stand-in, under IHHook:

- **LIKELY:** the real D3D12 swap chain's presents (Streamline's, 2-6 per frame) run through the same DXGI code, so
  IHHook's detour sees a D3D12 swap chain; `GetDevice(ID3D11Device)` fails and its overlay uses a null / stale
  device -> crash. (Whether DXGI's flip-model D3D12 `Present` shares the function IHHook detoured: HYPOTHESIS; test =
  log line in IHHook's `on_present` or a 1-frame run.)
- **LIKELY:** the game no longer calls DXGI's Present with a D3D11 swap chain, so IHHook's ImGui overlay (Infinite
  Heaven's menu) would stop drawing.
- **HYPOTHESIS:** load order. They load inside `D3D11CreateDevice` (ReShade), before the game's swap chain (made on
  the render thread at 1024x576, then resized). Our `.asi` is loaded by IHHook (`dinput8.dll`) from a thread; we do
  not know yet if that is before the game's `CreateSwapChain`. Test: log the time of our init vs the first
  `CreateSwapChain` (a detour that only logs).

Ways round it (ranked, none tried):
1. **Tell IHHook's detour apart:** before handing out the real D3D12 chain, mark it (private data GUID) and make the
   D3D12-side presents go through a path IHHook does not hook: e.g. call the trampoline-free original bytes read from
   `dxgi.dll`'s file, as they do for `CreateSwapChain`. Only works for *our* calls, not Streamline's internal ones.
2. **Drive IHHook's overlay ourselves** from the stand-in's `Present` (its `m_on_present` with our D3D11 device and
   the shared back buffer) and disable its DXGI detour. Needs IHHook to expose that (it has no plugin API: FINDINGS
   hitmarker recon). IHHook is MIT: a small patch upstream or a fork we ship.
3. **Load like they do** (ReShade add-on or our own `dxgi.dll` proxy) and keep IHHook only for Lua: doesn't remove
   IHHook's Present detour, so 1 or 2 is still needed.
4. **No-code fallback** stays: NVIDIA Smooth Motion (driver, RTX 40+).

## 4. Free answers to our ADR-0059 U0 open questions (DLSS SR)

- **Q2 live or boot only - VERIFIED (source), their in-game claim:** live. One detour on the renderer's per-frame
  step `0x24C220` (prologue `40 53 48 83 EC 20 48 8B D9 8B 89 98 01 00 00`). Renderer object: display size `+0x180`,
  wanted size `+0x188`, current size `+0x190`, flags `+0x198` (2 = Rebuild, 4 = FollowDisplay). Write the wanted size
  + set flag 2 and Fox rebuilds every size-dependent target itself (`0x24B2A0` = the "scene alloc" Nexus 2615 hooked)
  between frames. One hook instead of 2615's four. Leave it alone while flag 4 is set; restore the engine's own wanted
  size when no scale is requested.
- **Q1 HUD - VERIFIED (source):** the HUD target does shrink with the scene. Their fix (`ui_redirect`): an
  output-size copy of the scene target (+ copy target + D24S8); DLSS composites into it; the grading (`Tonemap`)
  and every `Draw2D` draw into the scene target are re-issued on it at output size with scaled viewports and patched
  `cPSSystem` (b0) / `cPSScene.m_viewportSize` (b2) copies; `GammaControl` reads its sRGB view. DOF's
  `CopyRenderBuffer` stays at render size. Lens-flare composite goes to output size. Big but complete.
- **Q4 jitter / mip bias:** phases `ceil(8 x (output/render)^2)`; LOD bias `log2(render/output)` (+ user offset) on
  biased copies of Fox's mipmapped wrap/mirror samplers only (16 samplers total; clamp / point ones are screen-space
  passes and must not be biased), not on the 2D pass. No `CreateSamplerState` hook needed: they re-bind copies.
- **Q3 half / quarter chains:** not stated directly; their UI notes imply Fox's chains follow the scene size
  (shaders address by texture coordinate). Still ours to verify from a capture.
- Their 60 fps unlock (separate, cheap): detour `SetGameFrameWaitType` `0x81090`, swap the `Auto` wait hash for
  `Variable`; game time already steps by measured frame time. Applies live.

## 5. What this means for ADR-0059

- SR (U0-U3) gets much cheaper: U0 (a) / (b) are largely answered by their notes; the Nexus 2615 package is no longer
  needed. Our U1 (one draw size owner) stays the right first step: 17 of our files still guess "the screen".
- FG moves from "not possible" to "possible, blocked on IHHook's Present detour". A new step U4 would be: (a) the two
  HYPOTHESIS tests in section 3 (load order, which presents IHHook's detour sees), (b) a stand-in swap chain with no
  FG (copy only) as a gate: pixel-identical image, IH menu still drawn, 3 loads, alt-tab, resize; (c) Streamline.
- Reusing their code: MIT, attribution in our licence file. They depend on ReShade's add-on API in places
  (`push_descriptors`, `bind_pipeline` events, unwrapping ReShade proxies); our hooks would replace those.
