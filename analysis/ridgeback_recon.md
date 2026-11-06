# Ridgeback buddy recon (side project, 2026-10-14)

Goal (human 2026-10-14): add the Ground Zeroes guard dog (Rhodesian Ridgeback, cut from TPP) as a NEW buddy, in the
spirit of the motorcycle: an addition, not a replacement of D-Dog. Same rules as the bike: SnakeBite with backup,
offline only, no Blender, never commit game assets. Kept out of the graphics ADR flow.

Reference mod: Nexus TPP mod 472 "GZ Guard Dog Buddy" (RLC, ear physics by Evan2337), read 2026-10-14. It is a
REPLACER: the GZ dog model placed over D-Dog (naked + Zeta variants), one SnakeBite package `gz dog b1.mgsv` (2.2 MB).
So "GZ dog model on the D-Dog skeleton + D-Dog animations" is proven to work in game by that mod.

## What TPP has — VERIFIED (archive scan + file reads)

- D-Dog buddy packs: `chunk1.dat` -> `/Assets/tpp/pack/buddy/dog/buddy_dog2_{00..04,common,sub0,sub1}.fpk/.fpkd`.
  - `buddy_dog2_00`: `ddg0_main0_def.fmdl/.fcnp/.frdv`, rig `tpp_ddog.frig`, ear/tail sim `ddg0_main0_def_s00.sim`,
    `buddy_dog2_00.fox2` = GameObject `TppBuddyDog2` (totalCount 1) + `TppBuddyDog2Parameter { partsFile
    ddg0_main0_def_v00.parts }` (no fovaFiles field on this type).
  - `buddy_dog2_common`: `BuddyDog2_layers.mog/.mtar` (motion), harness items `pra0_dhns0/shns0`, knife `bl11`.
  - Look variants: `/Assets/tpp/pack/fova/chara/ddg/ddg0_v0{0,1,2}_c0{0..4}.fpk` (one `.fv2` + textures each).
- Puppy D-Dog: `chunk3.dat` -> `/Assets/tpp/pack/mission2/quest/mtbs/Command/quest_child_dog.fpk/.fpkd`. A quest pack
  with its own Lua (`quest_child_dog.lua`) and a SEPARATE game object type `TppBuddyPuppy` (`ddg1_main0_def.parts`,
  `BuddyPuppy_layers.mog/.mtar`, fovaFiles `ddg1_v01_c00/v02_c00.fv2`, same rig `tpp_ddog.frig`). Lua drives it with
  `GameObject.SendCommand({type="TppBuddyPuppy", index=0}, {id="SetFova", fv2Index=n})` and `SetFultonEnabled`.
  The same pack carries `/Assets/tpp/parts/chara/dog/WatchDog{Defense,PushDefense}Target.tgt` = GZ guard-dog leftovers.
- GZ leftovers in name lists only: `/Assets/tpp/chara/dog/...` textures and `dog0_main0_def.fmdl` exist in the GzsTool
  dictionaries; `CharaTppWatchDog` / `BodyTppWatchDog` script names too. Not found as loose files in any TPP .dat
  (scan with all texture archives, 2026-10-14). Full scan inside every .fpk/.fpkd/.pftxs (2026-10-14): the only
  `chara/dog/` references are the two WatchDog `.tgt` hit-target files, reused by wild-dog animal packs
  (`anml_enemyBase_S_01`, `anml_field_N_01`, `anml_ruins_N_01`), MB `f30050_d070/71/73` and `quest_child_dog`. No GZ dog
  model or texture in TPP.
- Buddy pack choice is in the EXE, not Lua: no Lua references `buddy_dog2`, and the exe holds no path strings
  (Fox stores path hashes). Exe type names: `TppBuddyDog2`, `TppBuddyPuppy`, `TppBuddy2BlockController`, `TppBuddyService`.
- Ground Zeroes is not installed (Steam library has only TPP).

## Routes

- A "second dog": our own quest-style pack with a `TppBuddyPuppy` object using the Ridgeback model, loaded by a script
  block next to the normal buddy (any buddy, incl. D-Dog). Pure data + Lua, no exe work. Unknown (HYPOTHESIS): puppy
  behaviour outside Mother Base (follow? navigation? quest-only?), puppy animations on an adult-size dog.
- B "Ridgeback in the dog slot": full D-Dog AI (spot, attack, commands). The mod proves the model works on D-Dog.
  Switchable without replacing D-Dog needs the plugin to redirect the exe's load of `buddy_dog2_00` to our pack
  (path-hash redirect, needs exe recon) when the menu says Ridgeback. D-Dog stays default.
- A 5th entry in the sortie buddy list (HORSE/DOG/QUIET/WALKER) is exe-hardcoded: out of scope.

## Asset source — Ground Zeroes (human installed GZ 2026-10-14, Steam app 311340, ver 1.005)

- GZ PC archives `data_01.g0s` / `data_02.g0s` = QAR version 1 (`data_00.g0s` starts with an ASF header, not a QAR;
  skipped). Read with emoose's GzsTool fork v0.4.1b (MIT, `game_dumps/tools/GzsTool_gz/`, used as a library so nothing
  is written into the GZ folder; script was scratch `gz_pick.ps1`, same shape as `tools/qar_pick.ps1`).
- Textures: `data_01.g0s` -> `/Assets/tpp/chara/dog/Pictures/dog0_{main0_def_{bsm,nrm,srm,trm,dtm,aa0_nrm},
  main0_eye_{bsm,srm},teeth_{bsm,nrm,srm},item2_def_{bsm,nrm,srm,mtm}}` (.ftex + .N.ftexs). FTEX version 2.03 = the
  same as TPP's (checked on `ddg0_body0_def_c00_bsm.ftex`).
- Model: only in `data_02.g0s` -> `/Assets/tpp/pack/mission/extra/e20010/e20010_e01.fpk` (main mission, opening
  demo `p11_010100`): `dog0_main0_def.fmdl/.frdv` and `dog0_lead2_dmo.fmdl` (= the 5.9 m leash, 11 bones; not needed).
  No .fcnp, .sim, .parts or game object: in GZ the dog is cutscene-only (`HM_dog0_main0_def1..3` in the demo data).
  `CharaTppWatchDog.lua` etc. in `data_02.g0s` = leftover guard-dog AI scripts.
- Local copy: `game_dumps/ridgeback/gz/` (model + 65 texture files, 11 MB). Never commit.

## GZ dog vs D-Dog — VERIFIED (file compare, 2026-10-14)

- FMDL 2.03 (GZ: names as strings, block 12 -> sec1 block 3) vs 2.04 (TPP: names as hashes, block 22). Same blocks
  otherwise; `tools/fmdl_tool.py` reads both now.
- Skeleton: GZ 69 bones, D-Dog 94. All 64 GZ body / face / helper bones exist in D-Dog with the SAME index, SAME
  parent and the same position (median 0 cm; max 7 cm on mouth bones SKL_413/414). Rig `.frdv` byte-identical.
  -> D-Dog's animations drive the Ridgeback with no retargeting.
- Differences = simulated bones only: GZ has SKL_610/611_LEAR0{1,2}_SIM, SKL_620/621_REAR0{1,2}_SIM (ears),
  SKL_630_BREATH_SIM; D-Dog has 28 fur bones SKL_6xx_{L,R,T,B}HIR_SIM + 2 unnamed (#96be03c8927a, #2980225b0375,
  parent HEAD-root, x +-0.066, y 0.332 = ear area). D-Dog's `ddg0_main0_def_s00.sim` drives fur, not GZ ears -> ears
  need a sim of their own (the Nexus mod made one) or stay stiff in a first test.
- Size: GZ 0.44 x 1.07 x 1.59 m, 6 meshes, 6.7k tris; D-Dog 0.38 x 1.13 x 1.71 m, 17 meshes, 11.8k tris. Feet at the
  same height. Short coat, thin tail (preview `game_dumps/ridgeback/compare_side.png`).
- Materials use GZ shader names (`fox3DDF_Blin_LNM`, `fox3DDF_Skin_Tension_Dirty_LNM`, `fox3DDF_Incidence_LNM`);
  whether TPP accepts them as-is = first in-game test (the Nexus mod notes it adjusted the "shiny" textures).

## GZ -> TPP model conversion (2026-10-14) — VERIFIED offline

- `tools/fmdl_gz2tpp.py` writes FMDL 2.04 from 2.03: names -> block 22 (`HashFileNameLegacy(string)`), texture
  paths -> block 21 (`HashFileNameWithExtension(dir + stem + '.ftex')`), block 6 path index -> texture index, sec1
  block 3 dropped, flags 0x177fff/0xd -> 0x776fff/0x5 (= D-Dog's). Hash rules checked against D-Dog's own tables
  (bones, shader / param names, '*.psd' texture names, texture paths incl. cm_flat_nrm).
- Output `game_dumps/ridgeback/tpp/dog0_main0_def.fmdl`: meshes, skin, bones and every other block byte-identical to
  the GZ file; bone hashes 0-63 equal D-Dog's. D-Dog uses the same shaders (Skin_Tension_Dirty, Incidence).

## Route A findings (2026-10-14)

- `TppBuddyPuppy` is an ANIMAL type: `TppAnimalBlock.lua` lists BuddyPuppy {type TppBuddyPuppy, locator
  anml_BuddyPuppy_%02d, routes rt_anml_BuddyPuppy_%02d} next to MotherDog {TppJackal, isDead} = the field puppy of the
  D-Dog story. Animals are driven by baked routes (`SetRoute`, `SetHerdEnabledCommand`, `SetNoticeEnabled`,
  `SetIgnoreNotice`, `SetEnabled`, `SetKind fv2Index`); no follow-the-player command seen in Lua.
- Adult dog animals `TppWolf` (Afghan wolves) / `TppJackal` (African wild dogs) are hostile herd animals.
- Puppy model is ~1/3 scale (0.14 x 0.40 x 0.61 m vs 0.38 x 1.13 x 1.71). Its 38 clips (`wolfppy_*`, units 56,
  channels 76, same layout as D-Dog's 155 `wolf_*` clips) store the hip height (ch3 y = 0.222 m in `wolfppy_s_idl`);
  on an adult model the legs would sink ~0.43 m -> position channels must be scaled ~2.9x for an adult body.
- Mission packs: the engine asks Lua for each mission's pack list (`Mission.SetMissionPackagePathFunc(
  TppMissionList.GetMissionPackagePath)`, `TppPackList.AddMissionPack(path)`), so a Lua module (ADR-0046 bridge, like
  photo mode's `mgsvcs_photolua.h`) can add our pack to a mission without editing game files.
- Puppy quest `Mtbs_child_dog` only opens before D-Dog can deploy (`TppQuest.lua`), so it cannot host a test late game.

## T0 — stock puppy in free roam (built + deployed 2026-10-14, UNVERIFIED — needs human test)

Question: what does `TppBuddyPuppy` do outside its quest (follow Snake / wander / flee)? Human chose this test first.
- Pack `tools/ridgeback_build.py` -> `game_dumps/ridgeback_build/T0_mod/Assets/tpp/pack/mgsvcs/ridgeback/
  rdg_t0.fpk/.fpkd/.pftxs` = quest_child_dog's files at a NEW path, `ScriptBlockScript` entity + quest .lua removed
  (dataset: BuddyPuppy GameObject, its locator, TexturePackLoadConditioner). Every file round-trips through GzsTool.
- Plugin `src/plugin/mgsvcs_dog.h` ([ridgeback] enable, default 0; pack = path): rides the ADR-0046 bridge through a
  new hook pointer `g_hlAfterLoadExtra` (keeps the hitlua / photolua emulators unchanged). Lua: wraps
  `TppMissionList.GetMissionPackagePath` + re-registers it with `Mission.SetMissionPackagePathFunc` (30010 / 30020
  only), wraps `TppMain.SetUpdateFunction`; at frame 360 sends SetFultonEnabled false, Warp (2 m from Snake), else
  SetPosition, then logs the distance every 300 frames (120 lines max). Log prefix `ridgeback lua`.
- Offline: `tests\emu\run_doglua_emu.bat <lua-5.1.5\src>` = 26/26 PASS (2026-10-14; built from the hitlua emulator's
  Lua 5.1.5 objects): pack only in free roam, never in story / MB / FOB, Warp -> SetPosition fallback, missing
  GetPosition reported, errors caught, log cap.
- Unknowns the log answers: pack loads (no hang), puppy id / GetPosition work on this type, which move command
  works, distance over time while Snake walks away (follows or not).

## Route B chosen (human 2026-10-14): "another D-Dog with this dog model, two companions to choose from", menu switch

T0 (puppy) dropped before it ran; its code stays archived ([ridgeback] puppy_test = 0, `ridgeback_build.py --t0`).

### D-Dog pack table — VERIFIED (exe file read, 1.0.15.4)
- D-Dog has five looks = five packs: `buddy_dog2_00` = bare dog (`ddg0_main0`), `_01` `ddg0_main4`, `_02` `ddg0_main1`,
  `_03` `ddg0_main3`, `_04` `ddg0_main2` (the suits; renders `game_dumps/ridgeback/ddog_suits.png`).
- `mgsvtpp.exe` file offset 0x2a73220 = `.data2` (R/W data) RVA 0x2a73e20: 8 x u64 = GzsTool
  `HashFileNameWithExtension` of `buddy_dog2_00/01/02/03/04/00/00/00.fpk`, then `buddy_dog2_common`, `sub0`, `sub1`, the
  Quiet packs (`bq_wp_*`, `buddy_quiet2_00..05`); horse packs at 0x2a73d60. The `.fpkd` hash = same low bits, other
  extension bits, so the loader derives it. SnakeBite's `snakebite.xml` QarEntry hashes use the same scheme
  (veh_rl_west_lv.fpk 0x522861b16a068961 checked).
- Our pack `/Assets/tpp/pack/buddy/dog/buddy_rdg2_00.fpk` = 0x522ab1d69b7945d6.

### B1 (built 2026-10-14; plugin built, deploy pending: the game was running) — UNVERIFIED in game
- Pack (`python tools/ridgeback_build.py` -> `game_dumps/ridgeback_build/B1_mod`): copy of `buddy_dog2_00` with the
  GZ model (`fmdl_gz2tpp.py`), GZ frdv (= D-Dog's, checked), D-Dog's fcnp renamed `dog0_main0_def.fcnp`, parts
  `/Assets/tpp/parts/chara/dog/dog0_main0_def_v00.parts` (model / cnp / frdv paths; fur "hair" SimDescription and its
  .sim removed), dataset `buddy_rdg2_00.fox2` (TppBuddyDog2, partsFile -> ours). `.pftxs` = stock buddy_dog2_00 entries
  (effects' textures) + 15 GZ dog textures {.ftex, .1.ftexs}; all 65 GZ texture files also loose. Every file
  round-trips through GzsTool.
- Plugin `src/plugin/mgsvcs_dog.h`: checks the 8 stock values (else nothing written), reads `snakebite.xml` for the
  pack; GAMEPLAY > BUDDY > Buddy dog = RIDGEBACK writes 0x522ab1d69b7945d6 into all 8 slots (any suit -> Ridgeback),
  D-DOG writes the stock values back. Saved as [ui] buddy_dog (kept by deploy.py). Menu preview
  `tests\emu\run_ui_emu.bat` OK (`captures/results/ui_page4.png`; also fixed its missing hitmarker stand-ins).
- Expected unknowns: the table is read at load time (not copied at start-up), GZ materials in TPP, the Ridgeback
  with D-Dog's knife / marking attach points, ears stiff (no sim yet).

### B1 in game (human 2026-10-16): no Ridgeback ("never saw it")
- Log: every launch found the 8 stock slots, saw the pack in snakebite.xml and wrote RIDGEBACK at start-up
  ([ui] buddy_dog = 1), before any mission. So the write happened; the game's dog came from somewhere else.
- Reader (exe file, capstone): `0xa46870` = buddy type -> pack path (rcx this, rdx path out, r8d type: 1 horse table
  0x2a74960 by state+0x2e61 (<7), 2 dog table 0x2a73e20 by state+0x2e49 (<8, no existence check), 3 Quiet 0x2a73e90
  by +0x2e46 (<6, existence check 0x1400cce00 + fallback), 4 one fixed hash). Buddy state = `*(exe+0x2c16920)` (getter
  0x9aa930). Path object: first u64 = the hash (0x85700 stores it). Only caller: `0xa4426b`, a state machine
  (state byte +0x17f -> 0xb loading, path kept at +0x38, type at +0x174) = buddy block loading (LIKELY).
- Next: log-only probe (detour on 0xa46870, 19-byte prologue, `[ridgeback] path_log = 1`): logs type, returned
  hash, caller, suit byte, table[0] per call. Built 2026-10-16; deploy waits for the game to be closed.

### B1 WORKS (human 2026-10-16, second run): "only the Ridgeback dog showed, it also showed on [the sortie] menu"
- VERIFIED: with Buddy dog = RIDGEBACK the deployed dog is the Ridgeback (screenshot `Steam .../screenshots/
  20261016142910_1.jpg`: short coat, collar, GZ textures, running beside the bike in Africa). The sortie preview uses
  the same table, so it shows the Ridgeback too (expected). First run's miss is unexplained (LIKELY the dog was not
  re-deployed after the switch; the log showed the table written both times).
- The probe never installed ("expected bytes not found"): the code at 0xa46870 differs in memory from the file
  (another hook or the exe's protection; nothing of ours touches it). Switched off (`path_log = 0`).
- Open: ear physics (no sim), the sortie name / portrait still say D-Dog, GZ materials under TPP light (look OK in
  the screenshot), A/B the look against D-Dog.

### Polish round (human 2026-10-16: "both" ears + name/portrait; goal = two dogs in the buddy list, not a swap)
- Human choice: polish the D-Dog slot first, then a research spike on the cut BATTLE_GEAR buddy slot
  (BuddyType enum: HORSE, DOG, QUIET, WALKER_GEAR, BATTLE_GEAR, VEHICLE, BUDDY; iDroid menus MSN_BUDDY_BATTLE*,
  SetMissionPrepBuddyBattleGearPreview*, CanSortieBuddyType(BATTLE_GEAR) exist; no TppBuddyBattleGear object class).
- D-Dog items (`EquipDevelopConstSetting.lua` RegCstDev 24001-24007, names from tpp_item.eng.lng2): NAKED (210000,
  icon m0), SNEAKING KNIFE (210102, m2), SNEAKING STUN (210113, m1), BATTLE DRESS (210123, m3), TACTICAL FULTON
  (210214, m4), MILLER costume (210301, m0), OCELOT costume (210401, m0). Pack table slots 5/6 = the costumes
  (bare body), slot 7 unused; no equip ID for it, so a native "RIDGEBACK" item would have to take over an existing
  one (not done: rule "never replace").
- B2 pack = B1 + ear physics (`tools/ridgeback_ears.py`): D-Dog's fur sim cut to the SKL_006_HEAD root + its four
  head pieces relinked as two-link ears (610->611, 620->621), joints at the GZ ear bones, refA along the ear,
  limit 25 deg, spring 0.5, mass 0.05; 31 of 199 entities; round-trips. UNVERIFIED in game.
- Names: `.lng2` = "LANG" v3 "BE", BE count / values off 0x18 / keys off; key {StrCode32 (= low 32 bits of
  HashFileNameLegacy), offset}; value = u16 colour + UTF-8. D-Dog texts: tpp_menu 8f4f6a2d / f5da44d7 'D-DOG',
  tpp_common 3da3ed0c 'D-Dog', 5796273d 'D-Dog Equipment', tpp_mb 90c0ad39 'D-Dog', 11 iDroid logs in
  tpp_announce_log, menu / record lines. Plugin (`[ridgeback] names = 1`): background scan of committed RW memory
  for loaded "LANG..BE" tables ~20 s after start, copies every D-Dog text with Ridgeback into a block above the
  table (u32 offsets), swaps the key offsets atomically with the choice. UNVERIFIED (the game may copy texts
  elsewhere). Portrait: which picture the human means is still to be asked.

### 2026-10-17: B2 ears "still look bad" -> B3 = the ears as modelled
- Cause: in the GZ model the ear vertices hang on SKL_610/611/620/621 (+ SKL_630_BREATH under the throat), bones only
  GZ's cutscene animated. D-Dog's animations never move them (B1: undriven; B2: driven by our makeshift sim -> floppy).
- B3 (`python tools/ridgeback_build.py`, default now; `--ear-physics` = archived B2): the 398 + 4 vertices on those
  bones rebound to SKL_006_HEAD / SKL_005_THROAT (both in the meshes' bone group; in place, size unchanged, geometry
  byte-identical). No sim. Ears keep their modelled shape and turn with the head. UNVERIFIED in game.
- Names: the plugin's scan found no "LANG..BE" tables in RW memory in two sessions ("no loaded text tables with
  D-Dog found") -> the game keeps text elsewhere / in another form. Parked (focus order: side projects finish tests
  only until Lighting v1). Battle Gear slot spike parked for the same reason.

### HUD icon (2026-10-18, human: "the D-Dog icon doesn't match, make a new one like the motorcycle's")
- The "pet the dog" prompt icon = top-right cell of `/Assets/tpp/ui/texture/ActionIcon/hud_acticon_icon_13_alp`
  (texture0.dat; 256 x 256 BC3, 7 mips, 2 x 2 cells: ammo box | wolf + heart / locker | fulton hand). Found by decoding
  all 14 ActionIcon sheets from the game files (`tools/ftex_tool.py`, new: FTEX 2.03 reader + BC1/BC3 decoder);
  icon_05 = the bike's vehicle sheet (horse, truck, APC, 4WD), which confirms the decoder. No capture needed.
- Wolf in cell units (128): x 11-118, y 29-115, head left; heart x 74-108, y 15-44; white (255,250,255), shadow RGB 26
  alpha ~50 down-right.
- Art: `tools/ridgeback_icon.py` (B3 model side silhouette, head left, fitted to the wolf's box, tail hung -40 deg
  from SKL_050 for the icon only, 1 px bolder, the game's heart kept). Preview `game_dumps/ridgeback/icon_sheet_mock.png`.
  `--emit-header` writes `src/plugin/mgsvcs_dog_icon_data.h` (our cell 128 + 64 px, the stock sheet's coarse alpha).
- Next (after the look is approved): plugin `mgsvcs_dog_icon.h` like the bike's icon swap (find the sheet at draw time
  by its signature, read back, build our copy; while Buddy dog = RIDGEBACK the sheet's draws get our copy).
- Look round 2 (human: "close the mouth, cut the legs like the D-Dog icon"): jaw (SKL_410_CHIN + lower lips + tongue)
  turned up 36 deg about the chin hinge; below the front ankles (model y -0.54) each leg goes straight down at the
  ankle's width, cut flat (no paws); the kept heart no longer carries the wolf's shadow.
- Plugin `src/plugin/mgsvcs_dog_icon.h` (+ pure `mgsvcs_dog_icon_match.h`, data `mgsvcs_dog_icon_data.h`), on the bike
  icon's pattern: only while the table says RIDGEBACK, 6-index HUD draws with a 128 / 256 BC3 at t0 are queued, read
  back after ExecuteCommandList (immediate), decoded (bike_bc3_block) and compared with the sheet's coarse alpha; on a
  match our RGBA8 copy (same size, our cell, mips) is bound for those draws. `[ridgeback] icon = 1`.
  Offline `tests\emu\run_dog_icon_emu.bat`: 30/30 PASS (sheet 13 worst 1 at 256 / 3 at 128; the 13 others 247-255;
  copy changes only the dog cell). Built 2026-10-18; deploy waits for the game to be closed. UNVERIFIED in game.

### B4 ears (2026-10-18, human: B3 ears "don't flicker, but sit in an awkward position", unlike Nexus mod 472)
- In game (screenshot 20261018151241) the B3 ears stood straight out sideways: that is the GZ model's rest pose
  (SKL_610 -> 611 / 620 -> 621 along +-x at y 0.35); GZ's cutscene folded them, D-Dog's animations never do. The mod's
  screenshots show drop ears hanging beside the head.
- `tools/ridgeback_ears_pose.py`: every ear-weighted vertex turns about the ear root on the skull edge (x +-0.088,
  y 0.347) by 78 deg x its ear weight about z (normals / tangents too, half floats); 362 vertices in mesh 3, size
  unchanged; then the B3 rebind. B4 = default build. Icon data regenerated from B4 (30/30 offline). UNVERIFIED in game.

### VERIFIED 2026-10-18 (human: "It works!") - PARKED
- B4 hanging ears + the own prompt icon work in game. Log: "dog icon sheet found (256 x 256, worst cell difference 1,
  9 mips)" after 3 other HUD sheets were checked and rejected; SnakeBite lists "Ridgeback B4".
- Parked per the focus order (memory project-focus-order). Open for later: names (no text tables found in memory),
  a true second buddy entry via the cut BATTLE_GEAR slot (research spike), D-Dog's other UI pictures if any.

### v1 (human 2026-10-18: "no need to change names, a solid v1 version of this mod")
- v1 = Buddy dog switch + B4 pack (hanging ears) + own prompt icon. Name switch archived: `[ridgeback] names = 0`
  (its memory scan never found the text tables and cost up to 20 background passes per start).
- Possible later (not planned): the cut BATTLE_GEAR slot for a true second buddy entry.

### HUD icon: the wolf in some runs (2026-11-06)
- Human: the wolf still shows sometimes, after the address fix 0dd10ee. Log: no "dog icon sheet found" in about 20 runs since.
- The game file streams the sheet in stages: 64 px and below in `.1.ftexs`, 128 in `.2`, 256 in `.3`. The log's HUD quads near
  the bike include 64 x 64 BC3 textures. The search looked at 128 / 256 only, read the top level only (an unloaded level
  reads as a non-match, same as any other texture) and read each texture once. NOT PROVEN which of these hit in game: the
  old log stopped after 20 misses. The new 30 s log line says (textures seen by size, read-backs, closest, kept, swaps).
- Worst cell against the signature, by level: wolf sheet 0 / 3 / 9 / 17 / 31 at 256 / 128 / 64 / 32 / 16 px; the 13 other
  sheets 248+ at 256 - 64 px.
- `mgsvcs_dog_icon.h` rebuilt: 64 px level recognises (limit 24), read-backs never wait for the GPU, every texture drawn is
  read again (5 x 1 s, then every 15 s), a kept sheet that changed is dropped, our 256 px copy comes from the sharpest level
  really there and is made again when a sharper one arrives. Offline: `tests\emu\run_dog_icon_search_emu.bat` 35/35, stable
  over 6 runs (real header on WARP + real sheets). In game: pending. The bike's search still has the old limits.
