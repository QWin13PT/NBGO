# RTV/DSV dump (2026-10-02, Extra High)

Unpatched 1.0.15.4. `dump_views=1`. No Present. Game ran.

`mgsvcs_core.log` (this launch): `CreateRenderTargetView+CreateDepthStencilView hooks installed`

Raw: `analysis/frames/mgsvcs_views_1.0.15.4.txt` (82 unique views). Matching textures: `analysis/frames/mgsvcs_textures_max_1.0.15.4.txt`.

Human: Graphic Settings maxed. Display resolution menu would not change. Engine still created **1920×1080** gameplay buffers (and a **1024×576** cluster earlier in the same log — LIKELY boot/menu).

**VERIFIED typed views (typeless → real format):**

| Resource | View | Meaning |
|---|---|---|
| `R32G8X24_TYPELESS` | `D32_FLOAT_S8X24_UINT` | 32-bit float depth + stencil |
| `R24G8_TYPELESS` | `D24_UNORM_S8_UINT` | 24-bit depth + stencil (includes 8192²) |
| `R16G16B16A16_TYPELESS` | `R16G16B16A16_FLOAT` | 16-bit float RGBA |
| `R16G16_TYPELESS` | `R16G16_FLOAT` | 16-bit float RG (half-res) |
| `R8_TYPELESS` | `R8_UNORM` | 8-bit unorm (full-res) |
| `B8G8R8A8_TYPELESS` | `B8G8R8A8_UNORM` and `_SRGB` | 8-bit colour, linear + sRGB views |
| `R32_TYPELESS` | `R32_FLOAT` | 32-bit float (small, not screen-sized) |

DSV `flags=1` = `D3D11_DSV_READ_ONLY_DEPTH` (SDK). Same sizes as writable D32 views.

Shadow Extra High vs earlier dump: **8192×8192** `R24G8` DSV (was 2048² at unrecorded settings). 2048² D24 still created as well (cascade or leftover — HYPOTHESIS).

## UAV follow-up (same Extra High, later launch)

`mgsvcs_core.log`: `RTV+DSV+UAV view hooks installed`

**VERIFIED — only three unique UAV views this session:**

| Size | Resource | View |
|---|---|---|
| 1920×1080 | `R16G16B16A16_TYPELESS` | `R16G16B16A16_FLOAT` |
| 1920×1080 | `R8_TYPELESS` | `R8_UNORM` |
| 960×540 | `R16G16_TYPELESS` | `R16G16_FLOAT` |

No UAV on BGRA8, depth, or 8192 shadows. 1024×576 textures were *created* with UAV bind but **no UAV view** was created for that size this session.
