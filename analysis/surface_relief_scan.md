# Surface relief scan: walls, bricks, stone (2026-10-23)

Question (human): POM for houses with solid brick / stone walls, chosen from the game's own data rather than by hunting
captures. Names and numbers only here; the textures and previews stay in scratch (game data).

## Method (all read-only, offline)

1. `tools/qar_pick.ps1 -Textures` pulled every `_nrm` / `_bsm` texture under `/Assets/tpp/common_source/environ/{afghanistan,
   middle_africa}` and `/Assets/tpp/environ/object/{afghanistan,middle_africa}/*` (trees, grass, cloth, lights, signs left
   out): 967 normal maps, 1.1 GB, 92 s.
2. `tools/fpk_pick.ps1` read all 10,210 `/Assets/tpp/pack/location/{afgh,mafr}` packs in memory: 2,843 `.fmdl` (31 s).
3. `tools/fmdl_materials.py`: 6,767 material instances (blocks 4 / 6 / 7 / 8 / 21 / 22 of FMDL 2.04, every index in
   range). `tools/fmdl_hashes.ps1`: texture path codes are `HashFileNameWithExtension("<path>.ftex")` (VERIFIED: 5,070 of
   7,073 resolve from qar_dictionary.txt); names are `HashFileNameLegacy`. Material block 8 = {u16 ?, u16 technique}:
   techniques resolved `fox3DDF_Blin_LNM`, `_NC_LNM`, `_SubNorm_LNM`, `_SubNorm_NC_LNM`, `_2MT/_3MT/_4MT_LNM`,
   `_Translucent(_NC)_LNM`, `fox3DDF_Incidence_LNM`, `fox3DDF_Eye_LNM`, `fox3DDF_Skin_Dirty_LNM`; slots `Base_Tex_SRGB`,
   `NormalMap_Tex_NRM`, `SpecularMap_Tex_LIN`, `SubNormalMap_Tex_NRM`, `Layer_Tex_SRGB`, `LayerMask_Tex_LIN`, ...
   The first field of block 8 (61 values) is not resolved.
4. `tools/surface_scan.py` per normal map (mip <= 512): repeats (wrap step / inside step < 2 both ways, content at the
   edges), height by periodic FFT integration (the ground relief's slope convention), depth (texels of a 512 version),
   crisp (share of slopes > 0.8), grid (autocorrelation peak), lines (row / column variance share). Score 0..1.
5. `tools/surface_gallery.py`: approval page (scratch).

## Results

- 967 normal maps; 433 repeat; 924 are named by a scanned model's material.
- Walls and buildings (wall, buld, cncr, blck, crnr, msnr, tnwl, hutt, gate, fndt, pllr, brdg, mudd, roof, flor, ...):
  206 repeat, 54 score >= 0.40 (pre-ticked). Mostly 512 x 512. The shared `cm_afgh_wall0xx` set holds brick
  (`wall071`, `wall033`), stacked / coursed stone (`wall002`, `wall023_a2`, `wall032`, `wall049`), mud plaster
  (`wall036_*`, `buld006_*`), corrugated tin (`mafr_tnwl003`).
- Techniques drawing the 54 strong wall maps (by triangles): unresolved Blinn-slot technique `18ecaba1dbcf` 42 %,
  `fox3DDF_Blin_SubNorm_LNM` 34 %, `fox3DDF_Blin_LNM` 14 %: three shaders cover ~90 %. All 206: Blin 37 %, `18ecaba1dbcf`
  23 %, SubNorm 17 %.
- Captures (`tools/rdc_find_surfaces.py`, owned share of the frame): Mother Base structures = `fox3ddf_blin` 37 % (+ `_nc`
  6 %), their normal maps trim sheets / atlases (POM poor fit); Afghan hills = `fox3ddf_blin_ly_sbl_2snm_nu` 26 % with
  repeating textures (UVs 0..20); field rocks = `fox3ddf_blin_lym_subnm_nu` 11 %. No capture holds a village yet.
- Runtime PS names carry suffixes the techniques do not (`_nu`, `_mu`, `_nmu`, `_clone`): each technique compiles to a
  few pixel shader variants.

## Open

- `18ecaba1dbcf`'s name and runtime pixel shader: one RenderDoc capture in a village (mods off) settles it.
- Some trims tiling one way pass the repeat test (e.g. `afgh_fndt001`, `mafr_hutt007_pt`): the human's ticks decide.

## Human picks and recognition (2026-10-23)

- 74 picks (`analysis/surface_relief/picks_20261023.txt`): all repeat; 69 used as the main normal map, 6 as a detail map;
  512 x 512 for 61; 540 model uses. Techniques by triangles: `18ecaba1dbcf` 37 %, `fox3DDF_Blin_SubNorm_LNM` 28 %,
  `fox3DDF_Blin_LNM` 20 % (85 %), then layered techniques 1-3 % each. Height spread 0.5-11.4 texels (median 4.3).
- VERIFIED: the FNV-1a 64 of a texture's 16-texel-wide mip is the same in the unpacked file and on the GPU
  (`tools/tex_fingerprints.py` vs `tools/rdc_tex_fingerprints.py`, `4wd_night`: 51 of 319 frame textures matched,
  e.g. `cm_afgh_rock001_nrm`, `afgh_clff007_nrm`); 1,943 unpacked textures give 1,940 distinct fingerprints. The frame
  held them at 512 where the files are 1024 (and 256 for one 1024 file): heights must be built from the GPU copy.
- Plan: ADR-0062 (PROPOSED).
