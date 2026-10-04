# SSRT3 / visibility-bitmask indirect lighting (third party)

Technique: O. Therrien, Y. Levesque, G. Gilet, "Screen Space Indirect Lighting with Visibility Bitmask", The Visual Computer 39 (2023) 5925–5936. Preprint: https://arxiv.org/abs/2301.11376
Code: https://github.com/cdrinmatane/SSRT3 (HEAD, downloaded 2026-10-04 with human consent). Licence: **MIT** (`LICENSE`, © 2024 CDRIN).

| File | Use |
|---|---|
| `SSRTCS.compute` | Reference for `src/shaders/custom/ssilvb_cs.hlsl` (HorizonSampling, ComputeOccludedBitfield, CSMain adapted; Unity/HDRP plumbing, fallback probes and temporal offsets removed; Fox inputs) |
| `DiffuseDenoiser.compute` | Read only; replaced by our depth-aware blur (`ssilvb_blur_cs.hlsl`) |
| `SSRT_HDRP.cs` | Default parameters (steps 12, radius 5, thickness 1, exp 1) and `_HalfProjScale` formula |
| `LICENSE` | MIT licence text (keep with any redistribution) |
