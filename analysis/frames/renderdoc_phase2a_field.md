# RenderDoc field capture (2026-10-02)

Route D, ADR-0010. `mgsvtpp_offline.exe` from RenderDoc. IHHook off during capture, restored after.

File: `captures/inbox/phase2a_field_exhigh.rdc` (~242 MB, gitignored).  
Thumb: `captures/inbox/phase2a_field_exhigh.png` — Afghanistan night, Snake from behind, HUD (412 m, pistol). **Night exterior field frame.**

Profiler export (API names only): `captures/inbox/phase2a_field_exhigh.chrome.json` (gitignored). RenderDoc 1.46.

**VERIFIED this frame (chrome.json counts):**

| Call | Count |
|---|---|
| `DrawIndexed` | 1496 |
| `Draw` | 116 |
| `DrawIndexedInstanced` | 112 |
| `Dispatch` (compute) | 5 |
| `OMSetRenderTargets` | 181 |
| `ExecuteCommandList` | 84 |
| `FinishCommandlist` | 42 |
| `CreateDeferredContext` | 17 |
| `CSSetUnorderedAccessViews` | 7 |
| `CreateUnorderedAccessView` | 5 |
| `CreateComputeShader` | 5 |
| `Present` | 1 |

**VERIFIED:** Fox uses deferred contexts / command lists on 1.0.15.4 (Courrèges README was hypothesis; this capture is evidence).

Shader *hashes* are not in the chrome export.

**VERIFIED UAV targets per Dispatch** (`analysis/frames/rdc_dispatches.txt`): half-res RG16 pair (EID 8674, 8679), full-res R8 (8688), full-res RGBA16F pair (13254, 13261). See FINDINGS.
