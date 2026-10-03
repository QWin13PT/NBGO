# src/shaders/replacements

Hash-named replacement shaders, for example `1234abcd-ps_replace.hlsl`.

Hash-named replacement shaders, for example `1234abcd-ps_replace.hlsl`.

Header every file with `// ORIGINAL_HASH:` and `// GAME_BUILD:`. Preserve the original input/output signature and register bindings; change only the math.

`5d24a5d512d7ed88-ps_replace.hlsl` is spatial **GTAO-lite** for the SSAO generate slot (ADR-0014). `[ao] enable=1` (and `probe=0`). Runtime compile injects the original shader’s texture slots. Keep the HLSL deployable at `mgsvcs_shaders/` next to the exe.

`7e121273c301f9d1-ps_replace.hlsl` is a **bloom apply probe** (scene copy). Human F9 vs sun: swap ran, glow unchanged.

`4ec0a8a72d2b4f2c-ps_replace.hlsl` is the **status HUD** (copy scene + AO/BLOOM/GRADE ON|OFF). `[core] status_hud=1`.

`47d41359f6b415ce-ps_replace.hlsl` is the **grade fidelity probe**: sample Fox FILTERLUT + add `inBloom`. `[grade] probe=1`, F10. Should nearly match vanilla if LUT layout and add are right.

`c852433179703ced-ps_replace.hlsl` is bloom extract kill only (`[bloom] probe=1`, VERIFIED). Quality bloom is parked (ADR-0021).
