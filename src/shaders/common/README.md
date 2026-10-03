# src/shaders/common

Shared HLSL headers (`.hlsli`), included via `fxc /I src/shaders/common`.

| File | Use |
|---|---|
| `color.hlsli` | Saturate, Rec.709 luma, sRGB ↔ linear |
| `depth.hlsli` | Reversed-Z (far = 0) helpers for this build |
| `debug.hlsli` | Heatmap for debug views |

Do not put game bytecode or decompiled dumps here.
