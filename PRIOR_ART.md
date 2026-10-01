# PRIOR_ART

Filled in Phase 1. This stub exists so we do not start from a blank page, and so we remember **license + build + reuse + risk** for every item.

Do not copy code into this repo until the license is recorded as allowing it. When unsure: summarize the idea, write our own code, keep attribution.

| Item | License | Last-tested build | What it does | Reuse? | Risks |
|---|---|---|---|---|---|
| MGSV Modding Wiki (mgsvmoddingwiki.github.io) | *Phase 1* | documents 1.0.15.3 / 1.0.15.4 | Hook-check, file layout, FoxKit, Ghidra notes | Notes + documented patch offsets (never invent offsets) | Offsets are build-specific |
| DarkStarSword 3d-fixes / Helix Mod MGSV_TPP | *Phase 1* | 2016-era — do not trust hashes | 3DMigoto on MGSV, shader-role hints | Ideas; re-verify hashes | Old build |
| IHHook (TinManTex / kapuragu) | *Phase 1* | *Phase 1* | Proxy DLL, D3D11 hooks, ImGui, anti-hook handling | Study runtime bypass (Route C) | Conflicts with other `d3d11.dll` owners |
| MGSVFix (Lyall / Codeberg) | *Phase 1* | *Phase 1* | ASI + safetyhook patches | How to find/patch code | Build-specific |
| Ultimate ASI Loader (ThirteenAG) | *Phase 1* | n/a | Proxy names (`dinput8` / `winmm` / `d3d11`) | Route B chaining | Steam wrapper interaction |
| V Framework (Yazed0071, Nexus 2486) | Nexus: no re-upload / no modification without permission | *Phase 1* | Lua bridge as Infinite Heaven module | Reference only | Nexus permissions |
| MGSV DLSS mod (Nexus, 2026) | closed source | experimental | Native hooks reportedly reach depth/motion | Documentation only — do not decompile | Conflicts; closed source |
| Beyond Ultra / Extra Extra High / ReShade presets | *Phase 1* | *Phase 1* | LOD, extra cascade, post presets | Compatibility list; do not duplicate | ReShade vs `d3d11.dll` ownership |
| Courrèges, "MGSV Graphics Study" (2017-12-15) | article (read, do not scrape assets) | 2017 PC max, one prologue scene | Frame-order hypotheses — see AGENTS.md Appendix A | Hypothesis list only until Phase 2 | Build/settings may differ |
| Courrèges ReShade fork (`acourreges/reshade`, branch `mgsv_tpp`) | *Phase 1 check license* | 2017-era | Custom hooks around anti-tamper | Study approach; rewrite if license unclear | Anti-tamper; license |

Detailed notes go in `reference/prior_art/` during Phase 1.
