# src/plugin

Our native plugin, loaded by IHHook from `MGS_TPP\plugins\*.asi`.

`mgsvcs_core.cpp` is an IHHook plugin. It can:

- log unique pixel-shader hashes (`mgsvcs_shaders.log`)
- log unique 2D texture creates (`mgsvcs_textures.log`) when `dump_textures=1`
- log unique render-target, depth, and UAV views (`mgsvcs_views.log`) when `dump_views=1`
- optional `[ao] enable=1` compiles spatial GTAO into SSAO generate `5d24a5d512d7ed88` (bind-time, F8 A/B). Needs `mgsvcs_shaders\5d24a5d512d7ed88-ps_replace.hlsl` next to the exe.
- optional `[ao] probe=1` zeros generate + upsample instead (debug). Overrides enable.
- optional `[core] status_hud=1` draws AO / BLOOM ON|OFF on blit `4ec0a8a72d2b4f2c` (not Present).
- optional `[bloom] enable=1` bright-pass extract + separable Gaussian convolution (F9). `probe=1` blacks extract. Do not hook shared copy `15ec856fdd2eaa32`. FFT convolution is parked (ADR-0019).



It does not replace `d3d11.dll`. Do not rename 3DMigoto’s `d3d11.dll` to `.asi` — that failed with Win32 1114 (`analysis/frames/3dmigoto_asi_1114.md`).

Build (VS Build Tools 2026 with **Desktop development with C++** is installed):

```
tools\build_plugin.bat
python tools/deploy.py
```

