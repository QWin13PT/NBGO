exe: C:\Program Files (x86)\Steam\steamapps\common\MGS_TPP\mgsvtpp.exe (PE timestamp 0x6A4CB898, 141291 .pdata functions)
result: 25 / 25 pass

| kind | what | RVA | pass | detail |
|---|---|---|---|---|
| code | engine_scene visibility test A | `0x22C6F0` | yes | bytes match; function start |
| code | engine_scene visibility test B | `0x22C8B0` | yes | bytes match; function start |
| code | engine_brush brush ctor 1 | `0x483460` | yes | bytes match; function start |
| code | engine_brush brush ctor 2 | `0x483550` | yes | bytes match; function start |
| code | engine_brush brush dtor | `0x483A80` | yes | bytes match; function start |
| code | engine_brush block ctor 1 | `0x483650` | yes | bytes match; function start |
| code | engine_brush block ctor 2 | `0x483730` | yes | bytes match; function start |
| code | engine_brush block ctor 3 | `0x483860` | yes | bytes match; function start |
| code | engine_brush block dtor | `0x483B20` | yes | bytes match; function start |
| code | game_loop frame start | `0x7F840` | yes | bytes match; function start |
| code | game_loop frame end | `0x7FDB0` | yes | bytes match; function start |
| code | render_scale renderer step | `0x24C220` | yes | bytes match; function start |
| code | frame_rate SetGameFrameWaitType | `0x81090` | yes | bytes match; function start |
| vtable | visibility manager | `0x21065C8` | yes | section .edata (read-only); 4/4 first slots point into code |
| vtable | instance group | `0x2106720` | yes | section .edata (read-only); 4/4 first slots point into code |
| vtable | model | `0x20F4D90` | yes | section .edata (read-only); 4/4 first slots point into code |
| vtable | model resource | `0x21027C0` | yes | section .edata (read-only); 4/4 first slots point into code |
| vtable | texture manager | `0x21046E8` | yes | section .edata (read-only); 4/4 first slots point into code |
| vtable | texture handle | `0x2104710` | yes | section .edata (read-only); 4/4 first slots point into code |
| vtable | object registry | `0x20F08C8` | yes | section .edata (read-only); 4/4 first slots point into code |
| vtable | object brush | `0x2165200` | yes | section .edata (read-only); 4/4 first slots point into code |
| vtable | object brush block | `0x2165350` | yes | section .edata (read-only); 4/4 first slots point into code |
| global | texture manager global | `0x2B79B18` | yes | section .data2 (writable) |
| global | object registry global | `0x2BA04A8` | yes | section .data2 (writable) |
| global | model type number | `0x29E51B4` | yes | section .data2 (writable) |
