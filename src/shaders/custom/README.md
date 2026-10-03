# src/shaders/custom

New full-screen and compute passes we add (not hash-replacements of existing game shaders).

`passthrough_ps.hlsl` is a compile-only smoke test for `tools/validate_hlsl.py`. It is not deployed.

`debug_views_ps.hlsl` is the Phase 3 debug-view stub (heatmap depth / luma). Compile-only until a safe bind exists (not Present).

`bloom_separable_ps.hlsl` is the bloom H/V Gaussian convolution (ADR-0019). Quality bloom keeps Fox’s extract. Deployed as `mgsvcs_shaders\bloom_separable_ps.hlsl` and compiled twice (AXIS 0/1).
