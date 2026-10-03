# MGSV DLSS (Nexus 2615) — developer package notes

Source: "MGSV DLSS Developer package" 0.78 (= 0.7.0-preview.6 / RC5, packaged 2026-09-29), downloaded by human 2026-10-03.
Runtime package seen alongside: 0.82 (source is **older** than the runtime).

## License

- Original integration code, tools, docs: **0BSD** (`LICENSE`, `LICENSING.md`). Copy/modify allowed, no attribution needed.
- Excluded: NVIDIA DLSS SDK (NVIDIA/DLSS commit `374959484e79a640feaba44c93ac8cfb0a03f5b5`, own LICENSE.txt), NVIDIA SR/FG runtime DLLs, MinHook/HDE (v1.3.4), community neural runtime (no redistribution permission).

## Engine facts claimed by this source (third-party, exe 1.0.15.4) — LIKELY until we reproduce

Hashes use the same 64-bit scheme as ours: their final gamma/display PS `4ec0a8a72d2b4f2c` = our status-HUD blit shader.

| PS hash | Role (their name) | Bindings they rely on |
|---|---|---|
| `6c3754e98c3381c0` | `MotionBlurCameraVelocity` ("camera pass") | PS cb0 64 B (system), cb2 480 B (scene = `cPSScene`), cb5 208 B (object); PS t3 = per-object velocity, BGRA8, 1 mip, no MSAA |
| `b728ad3ba40157d9` | FXAA output — "scene complete" insertion point | deferred context |
| `4ec0a8a72d2b4f2c` | final gamma/display blit | redirected for SR output |

- Camera pass **only runs with in-game Motion Blur on**. FXAA pass needs Post Processing High/Extra High. Explains ADR-0011 "no velocity" (HYPOTHESIS: our recon frame lacked motion blur or we missed BGRA8 velocity).
- `cPSScene`/`cVSScene` layout: 30 float4. Regs 0..3 `m_projectionView`, 4..7 `m_projection` (row-major, `dp4(v, cb2[row])`), reg 22.xy = viewport width/height, reg 28 also read as projection-related.
- Jitter: Halton(2,3) − 0.5 px, applied as clip offset by patching rows 0..3 and 4..7 of a **shadow copy** of cb2 for draws whose VS provably derives SV_Position from cb2 rows 0..7 (classified via D3DReflect + disassembly provenance, `scene_shader.hpp`).
- Motion for DLSS: compute pass combines BGRA8 object velocity (decoded ×64 scale) + camera reprojection from copied cb0/cb2/cb5 → RG16F; depth → R32F.
- SR also hooks 4 exe RVAs (scene alloc `0x24b2a0`, gfx apply `0x2496a0`, gfx task `0x24ce80`, window task `0x24ce60`) — **not needed for DLAA** (native res).
- Deferred contexts: they cut the command list after FXAA (`command_bridge.hpp`) and run DLSS in between.

Key files: `mod-source/diagnostic.cpp` (hooks, ~2100 lines), `playtest_runtime.hpp` (NGX), `motion_frame.hpp`, `projection_jitter.*`, `scene_shader.hpp`, `command_bridge.hpp`, `DEVELOPER-HANDOVER.md`.
