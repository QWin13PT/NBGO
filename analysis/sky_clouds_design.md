# Our sky: the physical sky of NBGO Lighting, with our volumetric clouds in it (ADR-0070 amendment 3, proposed)

Human, 2026-10-28: "analyse their physical sky and turn it ours (make it better) and implement our volumetric clouds in that
system". Sources read: `third_party/phantom_fx_addon/src/atmosphere.cpp`, `atmosphere_shaders.hpp`, their
`docs/DEVELOPMENT.md` ("Volumetric fog", "Physical look"); ours: `src/plugin/mgsvcs_clouds.h`,
`src/shaders/common/cloud_common.hlsli`, `custom/cloud_noise_cs.hlsl`, `cloud_march_cs.hlsl`, `sky_dome_ps.hlsl`,
`atmo_cloudshadow_cs.hlsl`, memory `project-clouds.md` (the 10-23 review).

## 1. Their physical sky, as built (VERIFIED in code and docs)

- **Model:** Hillaire 2020 (Epic, MIT; Unreal's sky atmosphere). Transmittance 256x64 and multiple scattering 32x32 once;
  per fill a sky-parameter row, a 192x108 sky-view table and the sky's mean light (64 directions). Earth's Rayleigh,
  Mie and ozone. Planet frame z up, km.
- **One light level:** the sunlight above the air is the game's own sky sun (`cPSMaterial c3.w x m_exposure.z`, at most
  1000), copied from the last sky draw on the GPU. Sky, air, fog and the ground's ambient all use it, so they agree. With
  HDR the levels are in nits that hold up (paper white 203).
- **Fog:** froxel volume (240x136x128 over the game's enlarged fog atlas). Air at each froxel's height plus a height fog
  sized from the game's own fog density, lit by the sun through the air, sun shadow from the shadow map, Frostbite-style
  temporal (Halton, 95 % history, neighbourhood clamp). The last slice holds the height fog alone for the sky and clouds.
- **Weather:** a flat "cloud deck". The game's own overcast share (`cPSObject c10.x`: 0 clear, 1 rain) dims the sun in
  the sky, air and fog, replaces that share of the sky's light with the game's fog light, and fades the moon.
- **Sky draw:** their pixel shader in place of `Sky_Draw_TppBaked / _Tpp / _TppNoSky`: sky-view x sunlight + deck, the
  game's sun / moon sprite, the fog's last slice in front, dither, TppTonemap + sRGB (or encode only with HDR).
- **What stays the game's:** its 2D cloud layers (`generativeClouds`, the painted `constant_sky`), drawn after the sky
  and reading the fog. Its stars. Indoors (no sun pass) the game's look stays.

## 2. Where it falls short (what "ours and better" means)

| # | Gap | Effect in game |
|---|-----|----------------|
| G1 | No volumetric clouds: the game's flat 2D layers over a physical sky | painted clouds that ignore the physical light; flat at sunset |
| G2 | Weather = a uniform deck (one share for the whole sky) | overcast is a grey wash, no breaks, no shape, no sun through gaps |
| G3 | No cloud shadows | the ground under a cloud is as lit as the open ground; no shafts through cloud gaps |
| G4 | Night: the sky is lit by the game's sky sun (by night the moon's place), stars are the game's, nothing dims them behind clouds | night sky level and moonlit clouds are guesses |
| G5 | Sun disc = the game's sprite | no limb darkening; not tinted by the air the way the sky is |
| G6 | Ground albedo fixed 0.3 for every region | sky and fog light from below the same in Afghan rock, African green and at sea |
| G7 | Weather input = the overcast share alone, a frame late | no knowledge of which weather or region it is |

## 3. What our clouds bring, and the flaw they lose here

Ours (`mgsvcs_clouds.h`): an RDR2-look volumetric layer. Weather table per Fox weather id (cover, type, wetness, cirrus,
base). Formation v2 (cells that form and dissolve, banks, towers, a mid-level sheet, afternoon build-up). Scale v3
(cumulus at real size per region, bases at the condensation level). Cover synced to the game's weather fade.
Quarter-resolution march + reprojection (Schneider / Nubis). Earth-shadow test, stars faded by cloud transmittance, a
cloud shadow map (`atmo_cloudshadow_cs`).

Their root flaw (10-23 review, item 1): the **light level was a stack of matches** to the game's painted sky (kk x sunI,
CloudGameLift up to x16, a night glow factor). That's why they read as "glowing white blobs" at times and why the
light-path rework had to be reverted. In their physical sky that stack has nothing to match: the clouds take the same
sunlight, the same transmittance table (sun colour at the cloud's height) and the same sky-view table (ambient) as the
sky, air and fog. **Moving the clouds in removes their biggest problem.**

## 4. Design

**One owner.** The sky, air, fog and clouds are rendered in one place: the add-on's atmosphere module (our build, so it
lives in `src/addon/nbgo-lighting.patch`). The plugin keeps what only it knows: the game's weather id, the region, the
weather fade, time and the menu. It sends these to the add-on (a new export, `NbgoSetSky`, once a frame from our hooks).
Our old sky dome copy (`sky_dome_ps`) and the plugin's cloud renderer are archived (developer tools), not deleted.

**Clouds inside their pipeline** (ported, not rewritten: `cloud_common.hlsli` and `cloud_march_cs.hlsl` passes move into
`atmosphere_shaders.hpp` as new compute kernels):

1. Noise volumes (our `cloud_noise_cs`), made once.
2. At the fill (where their sky tables are made, before the first resolve):
   - Ambient (our pass 0), reading **their** sky-view table instead of ours.
   - March (pass 1): one pixel of each 2x2 at half resolution per frame, lit by their transmittance table
     (sun at the cloud) and their sunlight level.
   - Rebuild (pass 2), camera store (pass 3).
3. Sky draw (their `SkyDraw` pixel shader): `color = sky x T + L` between the sky and the fog's last slice, moon x T.
   The game's cloud layers and stars are skipped while ours draw (identified as ours did: `inPotentialTexture`,
   `inCylCloudTexture`, the star hash), stars blended by T.
4. **Deck from the clouds (G2):** the overcast share and the sun's share in the sky, air and fog come from our
   clouds' measured transmittance (our ambient pass's [3] / [4]: the sky light under the clouds, the clear share
   passing). The flat deck stays as the fallback with clouds off.
5. **Cloud shadows (G3):** our top-down shadow map, multiplied into the fog fill's sun share (shafts through gaps) and
   into the sun's visibility on the ground (shadow-map path and the ray-traced sun mask).

**Better sky (beyond the clouds):**
- G4: moon as a light source for the sky tables by night (its own direction and level), a starfield behind the
  clouds, the sky level by night measured, not matched.
- G5: a physical sun disc (limb darkening, coloured by the transmittance table) in place of the sprite.
- G6: ground albedo per region (from the plugin's region: rock, green, sea).
- G7: weather id, region and fade from the plugin (`NbgoSetSky`), not the overcast share alone.

**Settings (our menu, Atmosphere page; new keys in the add-on's settings file):** Volumetric Clouds (OFF / ON, physical
look only), Cloud Amount, Cloud Brightness (kept, but 1.0 = physical), later Cloud Shadows. Rows follow the
`mgsvcs_nblight.h` pattern.

## 5. Steps and gates

| Step | What | Gate before the next |
|------|------|----------------------|
| C0 | `NbgoSetSky` export + plugin feed (weather, region, fade); noise + march + composite in their sky; game cloud layers skipped; menu row | In game, physical look: clouds visible and steady, no glow, same sky with clouds off (A/B), cost logged |
| C1 | Deck from the clouds (sun share, sky / air / fog light under them) | Overcast and rain look as the game's weather intends, breaks show sun; A/B with the deck |
| C2 | Cloud shadows into fog fill and ground sun | Shadows match visible clouds (the 10-14 "dark patch without a cloud" fault must not return) |
| S1 | Night: moon light, starfield, measured night level | Moonlit clouds and night sky in game |
| S2 | Sun disc, region albedo | A/B |

Each step: off by default behind its own setting, A/B one at a time ([[feedback-one-layer-at-a-time]]); stability first
([[feedback-stable-no-artifacts]]): the cloud image's flicker measured with the autotest before a step is called done.

## 6. Risks

- **Temporal stability:** our reprojection's known issues (history not reset on cuts, white-noise jitter) come along. The
  offline winners from 10-24 (`cut_reset`, `own_distance`, in `analysis/archive/clouds_light_path_2026-10-24/`) are the
  first fixes to carry over.
- **Alpha:** the image's alpha is HDR luminance for the game's bloom / DOF (the 10-19 glow root cause); their sky writes
  0. Ours must too.
- **Their updates:** a bigger patch is harder to rebase onto new releases. The clouds stay in new files and kernels;
  the edits to their files are small hooks.
- **Cost:** our march was unmeasured in game; their fill adds to the same frame. Measured at C0 with their performance
  timers.
