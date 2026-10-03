# Pixel-shader hash dump (2026-10-02)

Unpatched English `mgsvtpp.exe` 1.0.15.4. `mgsvcs_core.asi` dummy-device vtable scrape of `CreatePixelShader` (slot 15). Hash: FNV-1a 64-bit of bytecode. No bytecode stored.

`mgsvcs_core.log`: `mgsvcs_core: CreatePixelShader hook installed`  
Catalog (hashes + sizes only): `analysis/frames/mgsvcs_ps_hashes_1.0.15.4.txt`

**VERIFIED:** 720 unique pixel shaders created this session (`unique=720` on the last log line). Bytecode sizes from 584 bytes to ~708 KB.

LIKELY: the first three (584–1124 bytes) are runtime/ImGui/dummy-device, not Fox world shaders. Not classified yet.
