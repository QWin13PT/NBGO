# CreateTexture2D dump (2026-10-02)

Unpatched 1.0.15.4. `dump_textures=1`. No Present hook. Game ran.

`mgsvcs_core.log`: `CreateTexture2D hook installed`  
Raw unique lines: `analysis/frames/mgsvcs_textures_1.0.15.4.txt` (170 unique descs; no pixel data).

Numeric DXGI formats decoded from SDK `dxgiformat.h` 10.0.28000.0:

| id | name |
|---|---|
| 9 | `R16G16B16A16_TYPELESS` |
| 33 | `R16G16_TYPELESS` |
| 56 | `R16_UNORM` |
| 60 | `R8_TYPELESS` |
| 65 | `A8_UNORM` |
| 71 | `BC1_UNORM` |
| 72 | `BC1_UNORM_SRGB` |
| 77 | `BC3_UNORM` |
| 90 | `B8G8R8A8_TYPELESS` |
| 91 | `B8G8R8A8_UNORM_SRGB` |

Two screen-sized clusters: **1280×800** and **1024×576** (plus /2, /4 chains). Square **2048² / 1024²** depth is separate.

**VERIFIED:** hook is stable (same session as a normal launch).
