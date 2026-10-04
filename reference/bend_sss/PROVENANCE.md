# Bend Studio Screen Space Shadows (third party)

Source: https://www.bendstudio.com/siggraph → `code_final_candidate.zip` (`bend_sss_cpu.h`, `bend_sss_gpu.h`), downloaded 2026-10-04 with human consent.
Licence: **Apache-2.0** (header of both files), © 2023 Sony Interactive Entertainment. Licence text: https://www.apache.org/licenses/LICENSE-2.0 (include a copy with any redistribution, Phase 9).
Technique: Graham Aldridge, "Screen Space Shadows" (Days Gone), SIGGRAPH 2023.

| File | Use |
|---|---|
| `bend_sss_gpu.h` | Original. Adapted copy `src/shaders/common/bend_sss_gpu.hlsli` (changes listed in its header: FXC/SM5 compatibility, wave-intrinsic early-out removed) |
| `bend_sss_cpu.h` | Original. `BuildDispatchList()` ported to a 1-thread compute shader (`src/shaders/custom/bend_setup_cs.hlsl`) so the dispatch list is built on the GPU from Fox's live constant buffers (no CPU readback) |
