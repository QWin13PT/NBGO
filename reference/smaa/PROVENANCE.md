# SMAA reference (third party)

Source: https://github.com/iryoku/smaa (branch `master`), downloaded 2026-10-04 with human consent.
Licence: MIT (`LICENSE.txt`), © 2013 Jorge Jimenez, Jose I. Echevarria, Belen Masia, Fernando Navarro, Diego Gutierrez.

| File | Use |
|---|---|
| `SMAA.hlsl` | Copied unchanged to `src/shaders/common/SMAA.hlsli`, included by `src/shaders/custom/smaa_ps.hlsl` |
| `AreaTex.h` | Precomputed area lookup table. **Not committed** (1.17 MB > hook limit, gitignored). Its 179,200 bytes are re-encoded unchanged in `src/plugin/smaa_areatex.h` (verified byte-identical at generation). Re-download from upstream to regenerate. |
| `SearchTex.h` | Precomputed search lookup table, `#include`d by `src/plugin/mgsvcs_core.cpp` |
| `README.md`, `LICENSE.txt` | Upstream docs and licence (keep with any redistribution) |
