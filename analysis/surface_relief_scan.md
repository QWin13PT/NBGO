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

## Offline answers instead of the village capture (2026-10-23, `tools/rdc_draws_using.py` on `4wd_night`)

- VERIFIED: technique `18ecaba1dbcf` = Fox's model decal shader `fox3ddf_blin_decal_ps` (PS f35dbee02ba20683, VS
  b1e09acf1af0d60e; slots g_tex_diffuse, g_tex_normal, g_tex_srm, g_tex_mesh): every draw that binds
  `cm_afgh_grnd002_d1_nrm` (resource 111013, only 18ecaba1dbcf materials name it) runs it. The `_d1` / `_d5` / `_d7` picks
  are such decal layers (blended over the wall). The three shaders behind 85 % of the picks: `fox3ddf_blin`
  (216ecb4da0982682; `_clone` 221ccccf39f95d84, two-sided `_nc` dcf053eddda7772b), `fox3ddf_blin_subnorm` (3e68e4739c410e76;
  `_nu` 47a3710029508468, `_nmu` 25d6456f87b7799f), `fox3ddf_blin_decal` (f35dbee02ba20683).
- VERIFIED (capture creation records): Fox creates block-compressed textures EMPTY (D3D11_USAGE_DEFAULT, no initial
  data: 320 of 321) and uploads the pixels later. W1's recognition at creation therefore misses them: recognition has to
  read the texture once it is filled (the 16-wide mip copied and read back, the ground relief's read-back path).

## W3: Fox's wall shaders rebuilt from their own source (2026-10-23)

- Fox ships every pixel shader with SDBG debug info holding its whole preprocessed HLSL (`tools/dxbc_source.py`;
  `src/plugin/mgsvcs_fox_source.h` takes it out of the bytecode the game hands to CreatePixelShader). All texture reads of
  the Blinn families go through Fox's own parallax node `NGetParallaxUV` (an identity here): the march goes there.
- VERIFIED (`tests/emu/run_blinn_ps_emu.bat 4wd_night_blinn`, 9 exported draws, three G-buffer targets): every one of
  the six shaders compiled again from its own source matches Fox's bytecode output bit for bit, with the macros Fox
  passed on its compile line (found by trying every subset of the USE_* macros the source tests but never defines):
  `fox3ddf_blin` 216ecb4da0982682 none; `_clone` 221ccccf39f95d84 none; `_subnorm` 3e68e4739c410e76 none; `_subnorm_nu`
  47a3710029508468 none; `_subnorm_nmu` 25d6456f87b7799f USE_NRMMASKUV; `_decal` f35dbee02ba20683 USE_DECAL. Compile
  mode does not matter (skip optimisation, IEEE strict and O3 all exact); one shader compiles in ~0.04 s.
- `_nc` dcf053eddda7772b (two-sided) not verified: the Mother Base export draws 0 pixels in the emulator (to look at).

## Second picker (2026-10-29)

- Human: "there are still several textures and decals that arent 3d ... build the html page again". `tools/relief_gallery.py`
  over the same scan: all 967 normal maps (the 10-23 page showed tiling ones of three groups), the 74 picks shown as done,
  groups walls 300 / decals (main technique `18ecaba1dbcf`) 81 / rock 195 / ground models 50 / other 267, plus the
  terrain's own decals (roads, tracks: not in the scan) as one choice. Per card: the share of its material uses drawn by
  a shader 3D Walls patches (Blinn, two-sided, subnorm, decal): 644 of 893 at least partly. Page in scratch (game data).
