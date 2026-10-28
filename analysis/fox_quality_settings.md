# Fox quality settings: what the PC presets set, and where there is headroom

Date: 2026-10-16. Exe 1.0.15.4. Sources: `game_dumps/qar/data1_dat/Fox/Scripts/Gr/gr_init_dx11.lua` (same file in `00_dat`), the player's `Steam/userdata/<id>/287700/local/TPP_GRAPHICS_CONFIG`, string scan of `mgsvtpp.exe`.

## How it works (VERIFIED, script read)

`gr_init_dx11.lua` calls `GrGraphicsSettingManager.SetPluginSettingSelection{allSettings=...}` once at start-up. Each setting has a list of named presets (`G7` = last-gen console, `G8E` = PS4/XB1, `Default`, `Low`, `Medium`, `High`, `ExtraHigh`); the PC menu picks one by name. The player's config is already **ExtraHigh on everything**, so there is no hidden "better than ExtraHigh" preset: the gain is in pushing the numbers past the ExtraHigh values.

## ExtraHigh values (the ceiling Konami shipped)

| Setting | Field | Low | High | ExtraHigh | What raising it does |
|---|---|---|---|---|---|
| PluginShadow | DirectionalLightShadowResolution | 1024 | 4096 | 8192 | sun shadow sharpness (Beyond Ultra: 16384) |
| | CascadeShadowRangeScale | 1 | 1 | 2 | how far sun shadows reach (ADR-0040: none past ~100 m) |
| | EnableCascadeShadowBlend | 0 | 0 | 1 | already on |
| | Spot / PointLightLightShadowResolution | 512 / 1024 | 2048 / 4096 | 4096 / 8192 | lamp shadow sharpness |
| PluginSphericalHarmonics | DrawSphericalHarmonicsMaxCount / RejectionLengthBias | 64 / 0 | 96 / 0 | 255 / 80 | ambient light probes kept further out |
| PluginLocalLight | static / dynamic shadowed max, draw max, LOD bias, RejectionLengthBias | 2,2,64,0,0 | 4,2,64,0,0 | 12,4,512,-0.5,200 | matches the six nodes logged in FINDINGS (ADR-0035 B1); counts proven NOT the limit |
| PluginModel | RejectionLengthBias | 0 | 32 | 128 | **draw distance of models / props** |
| PluginClone | RejectionLengthBias | 0 | 64 | 250 | **draw distance of instanced clones** (LIKELY rocks, debris, grass clumps) |
| TextureQualitySettings | VramMBSize / ReduceMipmap | 700 / 1 | 1800 / 0 | 3200 / 0 | texture streaming budget (2015 GPUs); less blur / pop-in |
| PluginDof | QualityType | 0 | 0 | 1 | |
| PluginSao | EnableFilter | 0 | 0 | 1 | second AO, ExtraHigh only |
| PluginLocalReflection | FadeOffset | 0 | 0 | 0.9 | screen-space reflections |

Not exposed in the menu but in the script: `GrPluginFxaa` added with `isActive=false`.

## Knobs outside the preset table (exe strings, HYPOTHESIS until tested)

- `GrTools.SetLodScale`, `SetVertexLodScale`, `SetModelLodScale`, `SetModelVertexLodScale`: Lua bindings listed next to the `GrTools` calls `gr_init` uses, never called by the shipped scripts we have. A global LOD distance multiplier. Check the bytes first: `GrTools.SetEnableShadowedLightLimit` is a `mov eax,1; ret` stub on PC (FINDINGS).
- More unused `GrTools` bindings in the same list: `SetEnableNoRejectOnShadow`, `SetCSMLodParameterReductionScale` / `...Offset` (LOD of sun shadow casters), `SetOccluderLimit`, `SetOccluderEffectiveRange`. Same stub check needed.
- Lamp shadows: the preset counts are not the limit (ADR-0035 B1 test). Per frame Fox has one spot shadow map and one point shadow map (FINDINGS lantern capture). Strings `shadowEnable`, `shadowBias`, `LocalLightWithShadow`, `LocalLightShadowSelectJob`: LIKELY a per-light flag in level data plus the slot pick. More Fox lamp shadows = more slots (pool sizes, not found) and a full caster pass per lamp.
- Terrain: `materialLodScale`, `materialLodNearOffset`, `materialLodFarOffset`, `materialLodHeightOffset` (terrain material LOD).
- Per asset (fox2 data, not global): `drawRejectionLevel`, `lodFarSize`, `lodNearSize`, `rejectFarRangeShadowCast` (distant objects stop casting shadows), `*_DrawRejectionLevel` for static models, decals, light probes.
- Per level sun entity: `shadowRange`, `shadowRangeExtra`, `shadowRangeHi`, `hiResShadowRange`, `isCascadeBlend` (ADR-0041).
- Grass: `TppObjectBrushPluginFlutteringGrass`, `ObjectBrushPluginClone_ModelRejectionLevel`.

## Route (no game-file edits, rule 3)

ADR-0041 already chose the route for the shadow table: detour the preset reader (RVA 0x1f07e0) and change values as they are read, before the renderer sizes its buffers. Step 1 (`[sun_shadow] preset_log`) HAS run (found 2026-10-21: six sessions in the game's mgsvcs_core.log, hook installed, the game ran normally): the presets are a linked list from this+0x38, one node per quality level, dwords [4..8] = sun resolution, spot resolution, point resolution, CascadeShadowRangeScale (float), EnableCascadeShadowBlend (float). Node 0 = Extra High (8192, 4096, 8192, 2.0, 1), node 1 = High (4096, 2048, 4096, 1.0, 0), nodes 2-3 = 2048 / 1024 (1.0, 0); nodes 4-6 = other combinations (not identified). The human plays on shadow = ExtraHigh (TPP_GRAPHICS_CONFIG), so range scale 2 is already in use and shadows still end at ~100 m. The same pattern covers every table above. Lesson from ADR-0035 B1: change values at read time, never after start-up.
