# Render-pass list

Phase 2A: hashes tied to named fullscreen passes on one Extra High field frame.

| Cluster | What we know | Confidence |
|---|---|---|
| 1920×1080 | Gameplay colour + D32 + RGBA16F + R8_UNORM | VERIFIED types; pass names HYPOTHESIS |
| 1920×1080 UAV | RGBA16F, R8_UNORM; half-res RG16F | VERIFIED UAV creates |
| Colour Pass #5 / 8657 | `5d24a5d512d7ed88` depth D24 + normals 2180 + 128² → 2503 | VERIFIED SSAO generate |
| Compute Pass #1 | 8674 `5608f1fe758e82ae` / 8679 `5a2bfc0d4b77f337` / 8688 `627c7dcb7f702d48` → R8 `inOcclusion` | VERIFIED SSAO blur+upsample |
| CS 13254/13261 | `3f7a7aeb0804b67b` / `d98bfc6a3d0993b4` light+depth+normals | VERIFIED lighting filter (not bloom) |
| Draw 13240 | `6cb4a4283fde13de` light+materialId → HDR 2483 | VERIFIED names |
| Colour Pass #14 / 13288 | `b94d5406d4afc98b` G-buffer+lights+AO+fog → LDR 2146 | VERIFIED combine; tonemap **LIKELY** inside |
| Colour Pass #10 / 9184 | `15ec856fdd2eaa32` copy 2215 → 2477 | VERIFIED copy (not velocity) |
| Colour Pass #17 / 13719 | `bdfd4a5c326018e2` color+refmap+material → 2146 | LIKELY SSR |
| Draw 15277 | `15ec856fdd2eaa32` 2146 → 2259 | VERIFIED copy |
| Colour Pass #16–#26 | /2 /4 BGRA + RGBA16 pyramid | LIKELY unused-for-sun pyramid (feeds 15293) |
| Draws 14480 / 14496 | `c852433179703ced` 2146 → 2335 → 2340 | VERIFIED bloom extract (same PS twice) |
| Draws 14512 / 14527 / 14594 | `e0d3afb9baf01d49` / `6630cf9525bb2503` / `b800b16deb225457` | VERIFIED 480×270 blur ping-pong |
| Draw 14611 | `15ec856fdd2eaa32` 2335 → 2345 | VERIFIED copy to `inBloom` (shared copy hash) |
| Draw 15293 | `7e121273c301f9d1` 2402 + 2259 → 2146 | Mix onto 2146; **not** visible sun bloom (F9 kill VERIFIED no visual) |
| Colour Pass #31 / 15536 | `2cd8477fb4cf8914` 16³ LUT → 256×16 | VERIFIED FILTERLUT pack |
| Colour Pass #32 / 15553 | `47d41359f6b415ce` image+LUT+bloom → 2146 | VERIFIED grade; `inBloom` **is** the visible glow |
| Draw 15989 → 2523 | `4ec0a8a72d2b4f2c` 2146 → sRGB | VERIFIED blit |
| Deferred contexts | 17 created, 84 execute | VERIFIED 1.0.15.4 |
| 1024×576 | Same raster set, earlier in the log; no UAV view this session | LIKELY boot/menu |
| /2 /4 BGRA8 and RGBA16F | Downsample chain (bloom or SSAO-style) | LIKELY post |
| 8192² `D24_UNORM_S8_UINT` | Shadow maps at Extra High | LIKELY |
| Dual UNORM + SRGB views on BGRA8 | Linear vs sRGB writes on the same texture | VERIFIED views |
| Depth 2162 | Sky pick 0.0; nearer ground ~0.013 | VERIFIED reversed-Z |

Courrèges *pass names* remain hypothesis. Dispatch **Event IDs** for this capture are in FINDINGS.

## Water (2026-10-05, 2560×1440 captures)

| Pass / EID | Hash | Role | Confidence |
|---|---|---|---|
| ocean_mb 22534–22929 | VS `c0dc4584a21c76fb` / PS `30a362a39da5b301` | far ocean tiles (no shadow) | VERIFIED inputs, role LIKELY |
| ocean_mb 22939–23984 | VS `84ab40726916e9fe` / PS `a0f7776719426909` | near ocean tiles, VS displaced by 64×64 RGBA32F | VERIFIED |
| river 35744–35793 | VS `92210d1703fadd70` / PS `ac5ca67fc05aac36` | river surface (refraction from copy 2149) | VERIFIED inputs |
| river 35808–35887 | VS `7764cb7bf24c6b10` / PS `e6fc5fe20701a7cc` | second layer on river meshes (whitewater?) | HYPOTHESIS role |
| ocean/river | PS `8b4c56640bbdec9b`, `433e697ab06b3eaa` | splash / spray particles | HYPOTHESIS |

