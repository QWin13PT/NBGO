// Lighting model switch (ADR-0040 U1): Unified = one owner per light term, split by distance band; Legacy = the
// ADR-0029..0039 stack exactly as before (kept for A/B, its extra controls sit in the menu's deprecated group).
//
// Unified, as far as it is measured today (FINDINGS "Light transport vs an offline reference"):
//   contact band (0 .. contact_radius): screen-space GI bounce + bitmask AO (SSILVB), GTAO at its contact share
//   voxel band (contact .. near_field_reach): near-field traced ambient (sky visibility + bounce of the lit voxels)
//   far band: Fox's ambient
// Deprecated paths that have no dependents are held off in Unified: path-traced ambient on screen (pt_ambient), ambient
// takeover (a blanket night takeover was scored offline: campfire 1.80 -> 1.05 but camp lamps 1.21 -> 1.33 and every
// day scene worse, so it is not part of the model), the radiance cache and its sky shadowing.
// Everything else keeps its own switch; U2 scores Unified against Legacy on captures with the mod active.
#pragma once

static void log_core(const char* line);

// Re-entrancy guards for our context hooks (ADR-0040 U2). HYPOTHESIS (RenderDoc sessions 2026-10-10: every draw-time effect
// failed - menu, GI, ambient, voxels - while bind-time swaps worked): under a capture tool one game call reaches our hook twice,
// on the tool's wrapper context and again on the real context it forwards to, with different context / shader pointers, so the
// "shader bound on this context" checks never match. Only the outer call is handled; the inner one goes straight to the
// original. Calls are never nested in normal play, so nothing changes there. The first nesting seen is logged once.
static __declspec(thread) int t_nestPs = 0;
static __declspec(thread) int t_nestVs = 0;
static __declspec(thread) int t_nestDraw = 0;
static volatile LONG g_nestLogged = 0;

struct NestScope
{
    int* depth;
    explicit NestScope(int* d) : depth(d)
    {
        ++*depth;
    }
    ~NestScope()
    {
        --*depth;
    }
};

static void lm_note_nested(const char* which)
{
    if (InterlockedCompareExchange(&g_nestLogged, 1, 0) == 0)
    {
        char line[160];
        sprintf_s(line, sizeof(line), "mgsvcs_core: nested %s hook (a capture tool forwards to a hooked inner context): inner call passed through", which);
        log_core(line);
    }
}

static int g_lightModel = 1;            // [lighting] model: 1 = Unified (ADR-0040), 0 = Legacy stack (deprecated)
static float g_lmContactRadius = 1.0f;  // [lighting] contact_radius (m): reach of the screen-space GI / bitmask AO in Unified
static float g_lmRayContactRadius = 0.1f;   // [lighting] ray_contact_radius (m): the same while the ray-traced GI owns the shade
                                            // (hard world-space limit); 0 = as before (contact_radius, [gi] ao_source)
// ADR-0044 A2 step 3, the interior lift made deliberate (human 2026-10-16: "Keep today's look"). With the ray-traced GI on its
// own, the bounce reads every surface's light with Fox's ambient put back (AMB_CAP), and indoors that is its bright probe light:
// the shade there came out lifted by accident. Measured against the offline reference (snapshot 20261016_091541) the lift
// follows the sky a point sees: ours / physical = 1.00 above 60 % sky, 1.48 at 27 %, 1.97 at 14 %, 3.9 at 3.5 %, 8.5 below 2 %,
// i.e. sqrt(0.6 / sky). Deliberate mode: the bounce reads physical light (Fox's ambient x the rays' ratio) and the shade is
// multiplied by min((knee / sky)^power, max) where the rays see less than knee of the sky. Off = as before.
static int g_lmInteriorLift = 0;        // [lighting] interior_lift: 0 = as before, 1 = deliberate (developer tools, A/B first)
static float g_lmLiftMax = 16.0f;       // [lighting] interior_lift_max: the most the shade is lifted (fully enclosed)
static float g_lmLiftKnee = 0.6f;       // [lighting] interior_lift_knee: sky visibility below which the shade is lifted
static float g_lmLiftPower = 0.5f;      // [lighting] interior_lift_power: 0.5 = today's look
static volatile int g_lmLiftNow = 0;    // the apply pass lifted the shade this frame (the bounce capture undoes the same)

// Hardware ray tracing test (ADR-0042 step 1b, mgsvcs_rt.h): a D3D12 device beside the game's, sharing textures and a fence,
// tracing this frame's triangles. Debug view only; nothing in the lighting reads it yet.
static volatile int g_rtLive = 0;       // [lighting] rt_test (menu, not saved)
static int g_rtSplit = 1;               // debug view on the left half only
static int g_rtRays = 8;                // [lighting] rt_rays: rays per half-res pixel
static int g_rtFastBuild = 0;           // BLAS built for fast building instead of fast tracing
static int g_rtPause = 0;               // cost probe: triangles still collected, no ray pass
static int g_rtLight = 1;               // 1d-a: the rays replace the voxel band's sky part (needs the voxel band running)
static int g_rtView = 0;                // grey test view over the image
static float g_rtReach = 2000.0f;       // metres from the camera the ray light reaches (fades out over the last quarter)
static int g_rtSun = 0;                 // ray-traced sun / moon shadows (static one-sided casters), combined with the maps
static int g_rtSunFar = 1;              // RT stage R2a: ray-traced sun shadows only past the cascades ([lighting] rt_sun_far;
                                        // off 2026-10-22 11:25 ("make it stable now"), back on 12:55: the bisection found the
                                        // flicker in the GI, and without them the land past the game's map (52 m here) had none)
static float g_rtSunFarStart = 30.0f;   // ... sun rays traced from this distance (m; Fox's maps fade from 37 m in some frames, 81 m in
                                        // others: 2026-10-22 from 50, so the rays' frame always has data where this frame fades)
static float g_rtSunFarLeaf = 0.5f;     // ... leaf cards stop this share of them, steady samples (1 = solid; [lighting] rt_sun_far_leaf)
static int g_rtSunFarSkinned = 1;       // ... bone-weighted draws cast them too (trees, props; [lighting] rt_sun_far_skinned)
static int g_rtSunFarLeafFixed = 1;     // ... each leaf card's choice fixed by where it is ([lighting] rt_sun_far_leaf_fixed)
static int g_rtSunCache = 0;           // ADR-0056 S1: far sun shadows from a cached world map ([lighting] rt_sun_cache;
                                        // off since 2026-10-22: re-traced from each frame's draws it still popped; back on W1)
static int g_rtSunCacheOk = 0;         // ... its resources and pipeline exist (mgsvcs_rt_s1.h; menu)
static volatile LONG g_s1Runs = 0;     // ... passes it ran in (menu)
static volatile LONG g_s1Gens = 0;     // ... light directions swapped in (menu)
static volatile LONG g_s1Moves = 0;    // ... window steps (menu)
static volatile LONG g_s1Live = 0;     // ... the last sun draw used it (menu)
static int g_w1Probe = 0;              // ADR-0056 W1 step 1: the object-key probe, log only ([lighting] w1_probe; off for the
                                       // diagnostics build: its windows may hitch)
static int g_diagShadowLog = 1;        // diagnostics: log every change of the game's sun shadow set-up ([lighting] diag_shadow_log)
static int g_diagFlicker = 1;          // diagnostics: the photo-mode flicker meter ([lighting] diag_flicker)
static int g_rtLeafFixed = 1;          // the same for the sky, lamp, unseen-light and GI rays ([lighting] rt_leaf_fixed, ADR-0056 G1)
// ADR-0056 T1 (mgsvcs_sunvis.h): terrain sun visibility at every distance, world-anchored and cached
static int g_svtTerrain = 1;             // [lighting] sunvis_terrain
static float g_svtSoft = 1.0f;           // [lighting] sunvis_softness: penumbra = the sun disc (0.53 deg) x this
static float g_svtBias = 0.2f;           // [lighting] sunvis_bias: metres a point may sit below the shadow top and stay lit
static float g_svtBiasPerM = 0.002f;     // [lighting] sunvis_bias_per_m: ... more per metre of view distance (Fox's far terrain LOD)
static int g_svtOk = 0;                  // its resources and shaders exist (menu)
static volatile LONG g_svtBuilds = 0;    // levels of shadow tops swapped in (menu)
static int g_sunSourceView = 0;          // developer test view: where each sun shadow comes from (not saved; sun_light_ps g_sunP1.w = 5)
static int g_rtSunFarSteady = 1;        // ... kept over a few passes (mgsvcs_rt_sunhist.h; [lighting] rt_sun_far_steady)
static float g_rtSunFarSteadyNew = 0.25f;   // ... share of each new pass in that blend ([lighting] rt_sun_far_steady_new)
static int g_rtSunHistOk = 0;           // ... its pipeline exists (mgsvcs_rt_sunhist.h; here for the menu)
static volatile LONG g_rtSunHistRuns = 0;   // ... passes it ran in (menu)
static int g_rtSunRays = 4;             // sun rays per half-res pixel
static float g_rtSunCone = 0.01f;       // half angle of the sun cone (radians): larger = softer edges
static int g_rtViewSun = 0;             // test view: 0 sky visibility, 1 sun visibility, 2 ambient factor (Fox -> ours)
static float g_rtAmbStats[4] = { 0.0f, 0.0f, 0.0f, 0.0f };   // ambient factor p10, median, p90, share of pixels covered
static int g_rtBounce = 0;              // ray bounce light: rays that land on a visible surface bring its light
// RT stage R1 ([lighting] ray_reflections, 2026-10-19): one reflection ray per reflective half-res pixel in the ray pass (the
// lamp output's zw), turned into the change to the game's reflection (rt_refl_cs.hlsl) at the combine (t23)
static int g_rtRefl = 1;
static float g_rtReflStrength = 1.0f;    // 1 = the hit light through the game's own reflectance
static float g_rtReflMaxRough = 0.6f;    // rougher surfaces keep the game's reflection
static float g_rtReflBlur = 1.0f;        // the roughness blur's radius scale
static DWORD g_rtReflTick = 0;           // last combine the reflections went into
// RTGI v2 ([lighting] rtgi2, NOW TESTING, 2026-10-20; mgsvcs_rtgi2.h, analysis/rtgi_v2.md): the ray-traced GI gathered by screen
// probes fed by the light memory v2 (our own multi-bounce light at the hits) with contact rays, in place of the RTGI v1 gather
// (archived: 0 = v1). Runs while Global illumination is RAY TRACED.
static int g_rtgi2 = 1;
static int g_rtgi2Steady = 1;          // RTGI v2: the same ray pattern every frame + a slower light memory (no flicker) ([lighting] rtgi2_steady)
static int g_rtgi2Strict = 1;          // RTGI v2: a hit takes a visible pixel's light only on the same surface (position + facing) ([lighting] rtgi2_strict)
static volatile LONG g_rtWantsLamps = 0;   // the ray pass wants the lamp memory this frame (rt_kick): capture + merge without voxels
static int g_rtgi2Lamps = 1;           // RTGI v2: the light memory's unseen cells get the lamps' light (needs the lamp memory filled) ([lighting] rtgi2_lamps)
static int g_rtgi2ProbeRays = 4;         // [lighting] rtgi2_probe_rays: x 64 rays per probe (4 = 256)
static int g_rtgi2Near = 1;              // [lighting] rtgi2_near: contact rays (G3)
static int g_rtgi2NearRays = 4;          // [lighting] rtgi2_near_rays: contact rays per half-res pixel
static float g_rtgi2NearRadius = 10.0f;  // [lighting] rtgi2_near_radius: contact radius in probe tiles (~0.25 m at 2 m)
static int g_rtgi2CellRays = 4;          // [lighting] rtgi2_cell_rays: light memory relight rays per cell
static int g_rtgi2CellEvery = 2;         // [lighting] rtgi2_cell_every: a used cell is relit every N passes
// Screen-space far sun shadows (ADR-0061 X1, [sun_shadow] screen_far, NOW TESTING 2026-10-23, OFF by default; mgsvcs_ssfar.h):
// the contact shadows' Bend core once more with a longer reach, past 80 m, the darker of it and our sun pass's own shadow
static int g_ssfOn = 0;               // [sun_shadow] screen_far (live)
static int g_ssfSamples = 120;        // [sun_shadow] screen_far_samples (the march's reach in pixels; compiled at the first use)
static float g_ssfStart = 80.0f;      // [sun_shadow] screen_far_start (m): view distance where the far shadows begin to count
static float g_ssfRamp = 40.0f;       // [sun_shadow] screen_far_ramp (m): over which they fade in
static float g_ssfStrength = 1.0f;    // [sun_shadow] screen_far_strength (1 = the mask in full)
// RTGI v3 ([lighting] rtgi3, NOW TESTING 2026-10-22, OFF by default; mgsvcs_rtgi3.h, ADR-0058 V3-2): round 3 of the redesign
// (surface probes fixed in the world, the light volume, the contact pass) at its Balanced preset, in RTGI v2's place while on
static int g_rtgi3 = 0;
static int g_rtgi3Objects = 1;           // [lighting] rtgi3_objects: moving objects (Fox's object velocity) take the volume
static float g_rtBounceGain = 1.0f;     // bounce strength
static int g_rtWorld = 0;               // persistent ray world: static triangles kept while off screen (step 1c)
static float g_rtWorldRadius = 800.0f;  // kept within this distance of the camera (m)
static float g_rtWorldAgeSec = 120.0f;  // an entry not seen for this long is dropped
static int g_rtWorldRebuild = 10;       // its BLAS is rebuilt every N passes
static float g_rtLeaf = 1.0f;           // leaf / grass cards block this share of the rays that cross them
static float g_rtgi2Leaf = 0.6f;        // ... for RTGI v2's rays ([lighting] rtgi2_leaf; 2026-10-21 offline: dusk among trees 64 -> 90 % placed)
static int g_rtSameFrame = 0;           // trace this frame's rays before the shadow passes (no lag; the GPUs take turns: slower)
static int g_rtCharCast = 1;            // with same-frame tracing, characters also cast ray sun / lamp shadows
// The map the player is on (mgsvcs_photolua.h: the game's TppLocation each second): 0 unknown, 1 Afghanistan, 2 Africa,
// 3 Mother Base; the clouds' cover / base / type depend on it (mgsvcs_clouds.h)
static volatile LONG g_skyRegion = 0;
static float g_cloudsCoverTest = -1.0f;   // [clouds] cover_override: >= 0 = this cover everywhere (testing), < 0 = weather x region
static float g_cloudBaseNow = 1500.0f;    // the clouds' base this frame (m, clouds_run), for the shadow map's plane
static float g_cloudCoverShown = 0.0f;    // the clouds' cover and wetness as drawn (clouds_run), for the fog's sky light
// The haze is ours ([clouds] own_haze, on): while our clouds draw, the fog takes its sky light from our clouds over the clear
// physical sky (cloud_march_cs [3] x atmo_sky_cs [28]), the game's own fog is not kept and does not take over in bad weather
// (human 2026-10-19: "the game changes the haze colour based on weather, but our cloud system should dictate that")
static int g_cloudsOwnHaze = 1;
static DWORD g_cloudsHazeTick = 0;                 // last frame our clouds drew with own_haze on
static ID3D11ShaderResourceView* g_cloudAmbShared = NULL;   // the clouds' ambient buffer (mgsvcs_clouds.h), [3] the ratio
// S6 (Lighting v1, [lighting] cloud_shade, on): our clouds own the shade light too: the ray-traced sky light and the far ambient
// take the sky under our clouds (rt_resolve_cs g_rtP2.w), not the game's weather sky map
static int g_cloudShade = 1;
// ... and without the rays (2026-10-20, [lighting] cloud_shade_ss): with Global illumination not RAY TRACED, Fox's ambient
// re-coloured to the sky under our clouds (rt_resolve_cs.hlsl S6_GUESS), as the ray-traced path does past the rays' reach
static int g_cloudShadeSs = 1;
// ... at the game's sky level (2026-10-20, [lighting] cloud_shade_level): the match to Fox's sky map, not the physical level
// (uncalibrated and ~20x darker at dusk: near-black shade under our clouds)
static int g_cloudShadeLevel = 1;
static DWORD g_s6GuessTick = 0;        // last time it was applied (menu status)
// S7 (Lighting v1, "one air, one curve"): the sky dome finished like the land. [lighting] sky_haze: the land's haze (our fog
// carried to the end of the air) on the sky in place of the game's fog over the sky; [lighting] sky_curve: the land's eye
// adaptation and tone curve on the sky
static int g_s7Haze = 1;
static int g_s7Curve = 1;
static DWORD g_s7HazeTick = 0;                     // last frame the fog wrote the sky's haze
// [lighting] fog_game_thickness (2026-10-19): our fog takes how thick it is from the game's own fog volume (per pixel and step;
// its weather, places and mission fogs) and keeps only our lighting of it; the fog strength then scales the game's thickness
static int g_atmoFogFox = 1;
// [lighting] fog_game_light: with it, the fog's light is the game's fog colour and level too; ours only gives it structure
// (sunbeams, cloud shadows, dimming under our clouds) and, by our clouds' cover, our colour; our lamps glow on top
static int g_atmoFogFoxLight = 1;
static DWORD g_atmoFogFoxTick = 0;                 // last frame our fog ran with the game's thickness
static DWORD g_cloudsDrawTick = 0;                 // last frame our clouds drew (clouds_run)
static inline int clouds_drawing(void)
{
    return g_cloudsDrawTick != 0 && GetTickCount() - g_cloudsDrawTick < 1000 && g_cloudAmbShared != NULL;
}
static inline int clouds_own_haze(void)
{
    return g_cloudsOwnHaze && g_cloudsHazeTick != 0 && GetTickCount() - g_cloudsHazeTick < 1000 && g_cloudAmbShared != NULL;
}
static float g_cloudWetShown = 0.0f;
static int g_sunDistantCopy = 1;        // [lighting] distant_sun: our copy of Fox's distant sun too (S5: cloud shadows past the cascades)
static int g_atmoTrueSun = 1;           // [lighting] true_sun: our sky, anchor and clouds use the visible sky's sun (not Fox's clamped light)
static int g_cloudsSunLevel = 0;        // [lighting] cloud_sun_level: clouds lit by the ground's sun (pi x S1 anchor), not matched to Fox's sky
// [lighting] cloud_game_level (2026-10-21): in the game's overcast our deck is lifted to the game's own sky level (never
// lowered), so the game's fog on the far land fits the sky behind it (sky_dome_ps.hlsl CloudGameLift); the largest lift
static int g_cloudGameLevel = 1;
static float g_cloudGameLiftMax = 16.0f;
// [clouds] light_path (ADR-0044 amendments 2026-10-23 / 24, NOW TESTING, off): "daytime stays exactly as now; only add the
// sunset glow and the moonlit clouds". While the sun is 4 deg+ up the clouds are today's (march and match to the game's
// visible sky); below it, and at night, they are lit by the visible sky's sun without the land's 4 deg floor (the moon at
// night) with their own sky view LUT (atmo_sky_cs ATMO_SV_CLOUD_SUN), at the match's level held by cloud_scale_cs.hlsl. The
// anchor, the calibration and the match's ratios last measured per map are kept in mgsvcs_measured.ini, so a session that
// starts at dusk or night has them.
static int g_cloudsLightPath = 0;
static float g_cloudSavedAnchor[4] = { 0.0f, 0.0f, 0.0f, 0.0f };   // per map (1 Afghanistan, 2 Africa, 3 Mother Base; 0 unused)
static float g_cloudSavedCal[4] = { 0.0f, 0.0f, 0.0f, 0.0f };
static float g_cloudSavedRDay[4][3] = {};                           // the match's ratio by day, per map (rgb; 0 = none)
static float g_cloudSavedRNight[4][3] = {};                         // ... at night
static int g_cloudSavedLast = 0;                                    // the map saved most recently (for an unknown map)
// The clouds' image steadier (2026-10-24, review items 5-9; offline gates: tests/cloud_preview.cpp stability), each its own
// [clouds] switch, off by default: cut_reset (the history is dropped when the camera jumps: cuts, loads), own_distance
// (reprojection through each pixel's own cloud distance), blue_noise (0 off, 1 our blue noise shifted at random each frame,
// 2 shifted by the golden ratio: more flicker offline, kept for reference), noise_mips (the noise's mip levels by the
// pixel's footprint far away)
static int g_cloudsCutReset = 0;
static int g_cloudsOwnDistance = 0;
static int g_cloudsBlueNoise = 0;
static int g_cloudsNoiseMips = 0;
static int g_cloudSavedLoaded = 0;
// [lighting] sky_night_game (2026-10-21): the visible sky hands back from the model sky (black at night: lit by the real sun)
// to the game's own night sky by Fox's day factor (sky_dome_ps.hlsl); with it the deck lift above also acts at night
static int g_skyNightGame = 1;
// [lighting] backdrop_exposure (2026-10-21): Fox's far mountain backdrop takes the land's eye adaptation, as the sky dome does
// (mgsvcs_backdrop.h)
static int g_backdropExposure = 1;
// [lighting] cloud_horizon_haze (2026-10-21, after the freeze): the haze's optical depth straight up to our clouds' base in clear
// weather (x the weather's haze; 0 = off): low clouds fade into the game's own sky there (sky_dome_ps.hlsl)
static float g_cloudHorizonHaze = 0.08f;
// [lighting] rt_terrain_shadows / rt_terrain_refl (2026-10-21): the terrain heightfield in the ray pass (mgsvcs_rt_terrain.h):
// casters off screen for the far sun rays, reflections that find the terrain and light what no pixel shows
static int g_rtTerrainShadows = 1;
static int g_rtTerrainRefl = 1;
static int g_rtTerrOk = 0;              // its bake path works (mgsvcs_rt_terrain.h; here for the menu)
static int g_rtTerrBaked = 0;           // ... and the ray pass's grid is valid
static ID3D11Texture2D* g_rtTerrSnapTex = NULL;   // ... its shared texture, for the snapshot (mgsvcs_snapshot.h)
// far sun shadow check (2026-10-21, human: "it should have more distant shadows"): offline the rays shade 7-13 % of the pixels
// past 64 m but the sun pass's output at those pixels is fully lit (15:20 snapshot). What rt_sun_bind hands the sun pass, counted
// in the log once a minute and kept for the snapshot (mgsvcs_snapshot.h RTSUN line)
static volatile LONG g_rtSunBindOn = 0;          // sun draws given the ray result since the last log line
static volatile LONG g_rtSunBindOff = 0;         // ... not given it
static volatile LONG g_rtSunWhyOff = 0;          // the last "not": bits 1 rays off, 2 switches off, 4 failed, 8 not ready, 16 no result, 32 no buffer
static float g_rtSunLastV[8] = {};               // b13 as last bound with the result (origin E, w; on, half-res size, far only)
static ID3D11Texture2D* g_rtSunSnapTex[4] = { NULL, NULL, NULL, NULL };   // what the sun pass reads: t13 the shown ray result, t14
                                                                          // its positions; and what the rays traced: the triangles
                                                                          // (4096 float4 a row, world - E, w = flag), the normals
static volatile LONG g_rtSnapTris = 0;           // ... triangles in the last pass handed to the rays
static float g_rtSnapE[4] = {};                  // ... their origin E (w = 1 valid)
// ... this frame's sunbeam-haze dimming at the backdrop's distance as our combine applies it to the land (1 = none), and the
// frame sequence: the combine bumps it, the sky dome copies it, so the backdrop knows both ran this frame (a time window failed
// on slow snapshot frames)
static float g_backdropShaftDim = 1.0f;
static LONG g_backdropCombineSeq = 0;
static LONG g_backdropDomeSeq = -1;
static int g_rtFillNearest = 1;         // pixels without a ray result (turn edges) take the nearest rays' correction ([lighting] rt_fill_nearest)
static int g_rtFillSurface = 1;         // ... from the same surface first (no trail behind moving edges) ([lighting] rt_fill_surface)
static int g_rtNightSky = 1;            // S3 at night: the rays' sky light hands back to Fox's sky map by its day factor ([lighting] rt_night_sky)
static int g_rtReliefLift = 1;          // ray origins above Fox's flat ground under 3D ground relief ([lighting] rt_relief_lift)
static int g_rtLiftOk = 0;              // its pass built (mgsvcs_rt_lift.h; here for the menu)
static int g_rtDenoise = 0;

// Atmosphere state (ADR-0030 extended, mgsvcs_atmo.h): one description of the air per frame from the game's weather.
struct AtmoState
{
    int known;          // the weather struct was readable this frame
    int weather[3];     // from, requested, to (0 clear, 1 cloudy, 2 rain, 3 sandstorm, 4 fog, 5 pouring): Fox's current (+0x10),
                        // requested (+0x18, asked for but not fading yet; log only) and next (+0x14, the one being faded to)
    float blend;        // 0..1 from weather[0] to weather[2] (Fox's fade, +0x1C)
    float todHours;     // time of day, hours (-1 unknown)
    float diffuse;      // d: 0 clear .. 1 fully diffuse
    float cone;         // ray sun cone half angle (radians)
    float softMul;      // shadow-map softness multiplier
    float fade;         // shadow strength reduction (0 = full shadows)
    float haze;         // haze (Mie) multiplier of the air now (1 = clear)
    float day;          // 1 = the light pass draws the sun, 0 = the moon (from the time of day, 30-minute ramps)
};

static AtmoState g_atmo = { 0, { 0, 0, 0 }, 0.0f, -1.0f, 0.0f, 0.01f, 1.0f, 0.0f, 1.0f, 1.0f };
static int g_atmoOn = 0;                                                   // weather-aware shadows
// One weather table (ADR-0044 amendment 2026-10-17, world state S0; analysis/world_state_research.md 4.3): every per-weather
// quantity in one place, indexed by Fox's weather id (TppDefine.WEATHER: 0 SUNNY, 1 CLOUDY, 2 RAINY, 3 SANDSTORM, 4 FOGGY,
// 5 POURING). Rows 0..4 hold exactly the values of the separate tables before S0 (no visible change). Row 5 is new
// (HYPOTHESIS: a heavier rain); before S0 the id was rejected, so a downpour read as "weather unknown" = clear. Sandstorm and
// fog mix cloud and aerosol optical depth in d / haze / overcast; plan C derives those from the two instead.
static const int kAtmoWxCount = 6;
struct AtmoWx
{
    float diffuse;     // d: 0 = the sun is a sharp disc .. 1 = its light spread over the whole sky (shadows soften and fade)
    float haze;        // haze (Mie) multiplier of the model air (1 = clear)
    float overcast;    // how much the sky copy hands back to Fox's own overcast sky (ADR-0044 A3)
    float fogGround;   // ground fog of the volumetric fog (x 1e-3 / m)
    float fogHeight;   // its height (m)
    // Fox's "cloudy" weather is an overcast sky (its sky switches to the grey set, overcast flattening 1: world_state_research 1.3),
    // so our cloudy row is a deck with breaks, not broken cumulus (human 2026-10-19: "the sky changes colors instead of just
    // being filled with clouds"). Clear = a few small fair-weather cumulus and little cirrus (human 2026-10-19: "clear sky has
    // 0 to small clouds", the cirrus streaks read as "big lines"); the cover then rises through cloudy (deck) to rain.
    float cloud[7];    // volumetric clouds: coverage, type (0 stratus .. 1 cumulonimbus), wetness (rain darkness), cirrus, base (m),
                       // mid-level sheet amount and altitude (m) ([clouds] formation)
};
static AtmoWx g_atmoWx[kAtmoWxCount] = {
    //  d      haze   overc  fog    fog h     cover  type   wet    cirrus base     sheet  sheet alt
    { 0.0f,  1.0f,  0.0f,  0.0f,  50.0f, { 0.12f, 0.45f, 0.00f, 0.15f, 1600.0f, 0.05f, 6000.0f } },   // 0 clear
    { 0.55f, 2.0f,  0.6f,  0.3f,  60.0f, { 0.90f, 0.45f, 0.35f, 0.10f, 1100.0f, 0.70f, 4800.0f } },   // 1 cloudy
    { 0.85f, 3.0f,  1.0f,  2.0f,  40.0f, { 0.97f, 0.40f, 0.90f, 0.00f, 900.0f, 0.45f, 4200.0f } },    // 2 rain
    { 0.9f,  8.0f,  0.7f,  10.0f, 80.0f, { 0.10f, 0.40f, 0.00f, 0.20f, 1800.0f, 0.05f, 6000.0f } },   // 3 sandstorm
    { 0.8f,  12.0f, 1.0f,  20.0f, 40.0f, { 0.75f, 0.15f, 0.30f, 0.00f, 500.0f, 0.00f, 5000.0f } },    // 4 fog
    { 0.9f,  4.0f,  1.0f,  3.0f,  40.0f, { 1.00f, 0.60f, 1.00f, 0.00f, 700.0f, 0.45f, 4200.0f } },    // 5 pouring (new)
};

static inline int atmo_wx_ok(int id)
{
    return id >= 0 && id < kAtmoWxCount;
}

// One field of the table for a state: from -> to by Fox's blend (as every consumer blended its own table before S0)
static inline float atmo_wx_mix(const AtmoState& s, float AtmoWx::*field)
{
    const int a = atmo_wx_ok(s.weather[0]) ? s.weather[0] : 0;
    const int b = atmo_wx_ok(s.weather[2]) ? s.weather[2] : a;
    return g_atmoWx[a].*field + (g_atmoWx[b].*field - g_atmoWx[a].*field) * s.blend;
}

// World state S0, log only (no consumer reads these yet): what Fox's own frame says, copied by atmo_sky_cs.hlsl pass 0 into
// spare rows of the state buffer and read back with the menu's gain (mgsvcs_atmo.h atmo_readback). The day / night signal, the
// brightness anchor (S1) and the per-weather fog calibration (recon R9) start from these numbers.
struct AtmoFox
{
    float lightDir[4];    // state [0]: world direction of the light the sun pass draws (sun by day, moon by night), w = valid
    float lightRaw[4];    // state [17]: cPSLight[1].rgb (Fox light units, before exposure), w = cPSScene[23].z (exposure)
    float fog[16];        // state [18..21]: cPSScene[24..27] (fogParam x3, fog colour) of the ambient pass's scene constants
    float anchor[4];      // state [22]: S1 brightness anchor (held, now, updated this frame, valid)
    float m3[4];          // state [23]: sky share of the light on open ground (Fox-matched sky, physical sky, ratio, valid)
    float cal[4];         // state [24]: physical sky calibration to Fox's at clear high sun (held, now, correction in use, valid)
    float useSun[4];      // state [25]: the sun the model is lit by (w 2 = the visible sky's sun, 1 = Fox's light)
    float skySun[4];      // state [26]: the visible sky's sun (Fox's sky draw), w = valid
    float kPair[4];       // state [27]: anchor against Fox's light / against the visible sun, light height, sky sun height (sin)
    float nightCal[4];    // state [35]: the calibration measured at night (last value, this frame, moon height (sin), ever)
    float rDay[4];        // state [36] ([clouds] light_path, cloud_scale_cs): today's match / the physical level, by day (w valid)
    float rNight[4];      // state [37]: ... at night, the moon 20 deg+ up
    float scaleNow[4];    // state [38]: the held scale (rgb), w the mode (2 day match, 1 night match, 0 held, -1 none)
    float scaleLog[4];    // state [39]: the match's luminance, the physical level, the sky's sun height (sin), w ratio valid
    DWORD tick;           // last readback that carried them (0 = never)
};
static AtmoFox g_atmoFox = {};
static float g_atmoConeMax = 0.25f;                                        // ray sun cone at d = 1 (radians, ~14 degrees)
static float g_atmoSoftMax = 6.0f;                                         // shadow-map softness multiplier at d = 1
static float g_atmoFadeMax = 0.6f;                                         // shadow strength lost at d = 1
// stage 3: the Hillaire sky model (atmo_sky_cs.hlsl), matched to Fox's sky map level
static int g_atmoSkyOn = 1;                                                // compute the model sky every frame
static int g_atmoSkyLight = 1;                                             // sky light (voxel band, rays) reads the model sky
static int g_atmoSkyView = 0;                                              // comparison discs (model | Fox) over the image
// (haze per weather: g_atmoWx[].haze)
// ADR-0044 A3 (human 2026-10-16: "fix the rain sky"): the model sky has no clouds, so under overcast the physical sky drew a
// clear-sky gradient (A1 snapshot 155423, rain: blue top, a yellow-green band). The sky copy hands back to the game's own
// overcast sky by how overcast it is: the larger of the game's flattening (cPSObject[10].x) and this per weather, unless our
// volumetric clouds draw (they are the overcast then).
static int g_atmoSkyOvercast = 1;                                          // [lighting] sky_overcast (0 = as before)
// (the amount per weather: g_atmoWx[].overcast)
static float g_atmoMatchRate = 0.05f;                                      // share of the new match taken per frame
static float g_atmoDome = 0.0f;                                            // visible sky: 0 Fox's, 1 the model's scattering
static float g_atmoColour = 0.5f;                                          // 0 Fox's sky colour .. 1 the model's (sky + sky light)
static float g_atmoSun = 0.0f;                                             // sunlight colour: 0 Fox's .. 1 through the model's air
// Fox's night (IsNight, exe+5356a0: 18:14:13 -> 06:04:33, analysis/ghidra_recon.md): the light pass draws the moon outside
// these (log 2026-10-19: its raw light falls from ~340 at 18.20 h to ~8 at 18.24 h)
static float g_atmoSunrise = 6.07583f;                                     // 06:04:33 moon -> sun (h)
static float g_atmoSunset = 18.23694f;                                     // 18:14:13 sun -> moon (h)
// Lighting v1 (test 2026-10-19): while Fox's light is the sun, the sun our model is lit by ([lighting] true_sun) stays at least
// this high (deg). Fox keeps its day light until 18:14 with the visible sun already ~3.5 deg below the horizon; its dusk light
// (1.95 / 0.80 / 0.13) is our air's colour at a ~4 deg sun, while ours at -1.6 deg is 4.5 / 0.07 / 0 (red). [lighting] sun_floor
static float g_atmoSunFloor = 4.0f;
// stage 4: volumetric fog + distance haze (atmo_fog_cs.hlsl) from the same air
static int g_atmoFogOn = 0;                                                // our fog in the combine (replaces the light shafts)
static float g_atmoFogHaze = 3.0f;                                         // clear haze near the ground (x 1e-5 / m)
// (ground fog and its height per weather: g_atmoWx[].fogGround / .fogHeight)
static float g_atmoFogDist = 1000.0f;                                      // marched distance (m; steps widen with distance)
static int g_atmoFogSteps = 24;
static float g_atmoFogLamps = 1.0f;                                        // lamps light the fog
static float g_atmoFogSky = 1.0f;                                          // the sky lights the fog
static float g_atmoFogStrength = 1.0f;                                     // overall
static float g_atmoFoxFogKeep = 0.2f;                                      // how much of Fox's own fog stays (1 = all of it)
// Fog hand-back (Lighting v1, after S2 put our fog into rain): our fog's air has no clouds yet (S3-S6), so in bad weather it
// stays clear-sky blue and bright where Fox's is grey (S2 test 2026-10-18). Like the sky (sky_overcast), it gives way to Fox's
// own fog by the weather's overcast amount: ours x (1 - overcast), Fox's kept share -> 1. Clear weather: unchanged.
static int g_atmoFogOvercast = 1;                                          // [lighting] fog_overcast
static inline int clouds_own_haze(void);
static inline float atmo_fog_overcast(void)
{
    if (!g_atmoFogOvercast || !g_atmo.known || clouds_own_haze())   // our clouds own the haze: no hand-back to Fox's fog
    {
        return 0.0f;
    }
    const float ov = atmo_wx_mix(g_atmo, &AtmoWx::overcast);
    return ov < 0.0f ? 0.0f : (ov > 1.0f ? 1.0f : ov);
}
static float g_atmoFogEye = 1.7f;                                          // eye height above the ground (m)
static float g_atmoFogG = 0.7f;                                            // forward scattering of the haze (glow toward the sun)
static DWORD g_atmoFogTick = 0;
// physical mode: the light itself, not a reshaping of Fox's
static float g_atmoTakeover = 0.0f;     // ambient: 0 = Fox's ambient reshaped by the rays, 1 = ours (ray bounce + physical sky)
static float g_atmoBalance = 0.0f;      // sky level: 0 = matched to Fox's sky, 1 = from the sun's real strength (physical)
static float g_atmoPhysMul = 1.0f;      // correction on the physical sky level (calibration)
// S1 brightness anchor (ADR-0044 A2): the physical sky level from Fox's sun as measured on clear days and held through other
// weather (Fox dims its own sun ~10x in rain), instead of this frame's sun, and calibrated so the physical sky equals Fox's at
// clear high sun (held, day and night). Developer tools; off = the live value and correction 1 (as before).
static int g_atmoAnchorHold = 1;        // [lighting] sun_anchor_hold
static DWORD g_atmoDomeTick = 0;                                           // last time our sky dome was drawn
static DWORD g_atmoSkyTick = 0;                                            // last frame the model sky was computed
static float g_atmoGain[4] = { 0.0f, 0.0f, 0.0f, 0.0f };                   // read back for the menu (not needed by the GPU)
// ADR-0044 B2: the volumetric clouds' shadow map (mgsvcs_cloudlight.h, atmo_cloudshadow_cs.hlsl): transmittance toward the sun
// through the cloud layer on the cloud-base plane, read by the sun pass (sun_light_ps t16) in place of Fox's flat-cloud shadow
// texture while the volumetric clouds draw
static ID3D11ShaderResourceView* g_cloudShadowSrv = NULL;
static float g_cloudShadowMap[4] = { 0.0f, 0.0f, 0.0f, 0.0f };   // x, z origin (m), size (m), cloud base plane y (m)
static volatile DWORD g_cloudShadowTick = 0;                     // last update
static int g_cloudShadowOn = 1;                                  // developer tools switch (on: the clouds cast the sun's shadows)
static int g_cloudShadowDebug = 0;                               // developer debug: the sun pass writes the lookup (u, v, mask)

static inline int cloud_shadow_valid(void)
{
    return g_cloudShadowOn && g_cloudShadowSrv != NULL && GetTickCount() - g_cloudShadowTick < 500;
}

static const char* atmo_weather_name(int id)
{
    static const char* names[kAtmoWxCount] = { "clear", "cloudy", "rain", "sandstorm", "fog", "pouring" };
    return atmo_wx_ok(id) ? names[id] : "?";
}
             // edge-aware denoiser on the ray results (per frame, no history)
static int g_rtLamp = 0;                // ray-traced lamp shadows (lamps Fox draws without a shadow map: our lamp PS)
static int g_rtLampRays = 2;            // shadow rays per lamp, for the 4 strongest lamps of each pixel
static float g_rtSkyHandBack = 0.0f;   // S3: last share of Fox's sky map in the ray sky light (menu readout)
static DWORD g_rtResolveTick = 0;      // last time the ray light was applied (menu status)
static int g_rtFailed = 0;
static int g_rtPyrLevels = 0;          // levels of the ray hole-fill pyramid (mgsvcs_rt.h; 0 = not built: menu status)
static char g_rtStatus[256] = "off";
// RTGI v2 (mgsvcs_rtgi2.h) status for the menu
static int g_rtgi2Ok = 0;                 // everything made: v2 can run (else RTGI v1 does)
static volatile DWORD g_rtgi2Tick = 0;    // the last pass v2 ran in
static char g_rtgi2Status[200] = "not started";
// RTGI v3 (mgsvcs_rtgi3.h) status for the menu
static int g_rtgi3Ok = 0;                 // buffers and pipelines made (the first pass with the switch on)
static volatile DWORD g_rtgi3Tick = 0;    // the last pass v3 ran in
static char g_rtgi3Status[320] = "not started (made the first time it is switched on)";

static inline int lm_unified(void)
{
    return g_lightModel == 1;
}

// The ray-traced GI owns the shade (its light was applied recently). ADR-0044 A2: its rays see every blocker and lit surface
// from 2 cm + 0.2 % of the distance out (rt_vis_cs tmin), so the screen-space AO / bounce keep only the ray contact band,
// as a hard world-space limit, and the AO comes from that band alone (GTAO's own 2 m reach would stack on the rays again).
// Measured on the 14 Oct snapshots before this: rays alone 0.98-1.04 of the reference outdoors, x the 1 m bitmask AO
// 0.90-0.99 (10-40 m down to 0.81).
static inline int lm_rays_own(void)
{
    return lm_unified() && g_lmRayContactRadius > 0.0f && GetTickCount() - g_rtResolveTick < 500;
}

// Screen-space GI gather radius actually used: capped to the contact band in Unified while the voxel band runs (it owns the
// rest), or to the ray contact band while the rays own the shade. ADR-0044: the voxel band is archived (off by default), and
// without it the screen-space GI keeps its full radius, so switching the band off never leaves shade with bounce only within
// the contact band.
static inline float lm_gi_radius(float userRadius, int bandRunning)
{
    if (lm_rays_own())
    {
        return userRadius > g_lmRayContactRadius ? g_lmRayContactRadius : userRadius;
    }
    return (lm_unified() && bandRunning && userRadius > g_lmContactRadius) ? g_lmContactRadius : userRadius;
}

// Deprecated paths (no dependents) run only in Legacy.
static inline int lm_deprecated_allowed(void)
{
    return !lm_unified();
}

// Exposure lock (ADR-0040 A/B baseline, live toggle, default off): Fox's exposure row cPSScene[23] is captured from the first
// camera upload after locking and written into every later cPSScene upload, so all exposure-scaled light (sun, lamps, sky)
// keeps one scale while comparing lighting models; Fox's meter still runs, its result just never reaches the shaders.
// Off: uploads are never touched. (Editing uploads is the risky kind of hook: jitter v1 hung a level load, ADR-0024.)
static int g_expLock = 0;                // [lighting] exposure_lock
static float g_expLockRow[4] = { 0.0f, 0.0f, 0.0f, 0.0f };
static volatile LONG g_expLockHave = 0;
static float g_expLiveZ = 0.0f;          // Fox's own exposure (row 23 z) of the latest upload, before any lock

// RenderDoc capture cycle (ADR-0040 U2): our menu / hotkeys do not reach the game under RenderDoc, so while a capture tool is
// attached the plugin itself cycles Fox (all effects off) -> Legacy -> Unified, capture_cycle seconds each, beeping 1 / 2 / 3
// times at each switch; a "mgsvcs:mode=..." marker in every frame tells the scene export which mode a capture holds.
static int g_capCycle = 0;               // [lighting] capture_cycle (seconds per mode; 0 = off)
static volatile LONG g_rdAttached = 0;   // a capture tool listens (seen at the last marker)

// Plugin snapshots for the offline reference (ADR-0040 U2b, mgsvcs_snapshot.h): settings + state the menu shows.
static int g_snapHotkey = VK_HOME;     // [lighting] snapshot_hotkey
static int g_snapAutoMin = 0;          // [lighting] auto_snapshot_minutes (0 = off)
static int g_snapFrames = 30;          // [lighting] snapshot_frames: frames each mode runs before it is recorded
static volatile LONG g_snapRequest = 0;
static volatile LONG g_snapBusy = 0;   // a Fox / Legacy / Unified sequence is running
static char g_snapStatus[200] = "none yet";

// data = a 480-byte cPSScene upload about to reach the GPU; patched in place while locked.
static void lm_exposure_patch(void* data)
{
    float* row = static_cast<float*>(data) + 23 * 4;
    if (row[2] > 0.0f)
    {
        g_expLiveZ = row[2];
    }
    if (!g_expLock)
    {
        InterlockedExchange(&g_expLockHave, 0);
        return;
    }
    if (!g_expLockHave)
    {
        if (!(row[2] > 0.0f))
        {
            return;   // not the camera's upload: wait for one that carries an exposure
        }
        memcpy(g_expLockRow, row, sizeof(g_expLockRow));
        InterlockedExchange(&g_expLockHave, 1);
        return;
    }
    memcpy(row, g_expLockRow, sizeof(g_expLockRow));
}

// Named marker in the frame for RenderDoc (ADR-0040 U2: the scene export finds our passes by name). Emitted only while a
// capture tool listens (GetStatus), so normal play pays one QueryInterface at two places per frame.
static void lm_marker(ID3D11DeviceContext* ctx, const wchar_t* name)
{
    ID3DUserDefinedAnnotation* a = NULL;
    if (ctx != NULL && SUCCEEDED(ctx->QueryInterface(__uuidof(ID3DUserDefinedAnnotation), reinterpret_cast<void**>(&a))) &&
        a != NULL)
    {
        int on = a->GetStatus() ? 1 : 0;
        InterlockedExchange(&g_rdAttached, on);
        if (on)
        {
            a->SetMarker(name);
        }
        a->Release();
    }
}

// [lighting] keys; returns 1 when the line was one of them.
static int lm_parse_key(const char* section, const char* line, const char* eq)
{
    if (_stricmp(section, "lighting") != 0)
    {
        return 0;
    }
    // RTGI v3 and v2 first, the longer keys before the shorter ones (no v3 key holds "rtgi2")
    if (strstr(line, "rtgi3_objects"))
    {
        g_rtgi3Objects = atoi(eq + 1) != 0 ? 1 : 0;
    }
    else if (strstr(line, "rtgi3"))
    {
        g_rtgi3 = atoi(eq + 1) != 0 ? 1 : 0;
    }
    else if (strstr(line, "rtgi2_leaf"))
    {
        g_rtgi2Leaf = (float)atof(eq + 1);
        g_rtgi2Leaf = g_rtgi2Leaf < 0.0f ? 0.0f : (g_rtgi2Leaf > 1.0f ? 1.0f : g_rtgi2Leaf);
    }
    else if (strstr(line, "rtgi2_lamps"))
    {
        g_rtgi2Lamps = atoi(eq + 1) != 0 ? 1 : 0;
    }
    else if (strstr(line, "rtgi2_strict"))
    {
        g_rtgi2Strict = atoi(eq + 1) != 0 ? 1 : 0;
    }
    else if (strstr(line, "rtgi2_steady"))
    {
        g_rtgi2Steady = atoi(eq + 1) != 0 ? 1 : 0;
    }
    else if (strstr(line, "rtgi2_probe_rays"))
    {
        g_rtgi2ProbeRays = atoi(eq + 1);
        g_rtgi2ProbeRays = g_rtgi2ProbeRays < 1 ? 1 : (g_rtgi2ProbeRays > 8 ? 8 : g_rtgi2ProbeRays);
    }
    else if (strstr(line, "rtgi2_near_rays"))
    {
        g_rtgi2NearRays = atoi(eq + 1);
        g_rtgi2NearRays = g_rtgi2NearRays < 1 ? 1 : (g_rtgi2NearRays > 16 ? 16 : g_rtgi2NearRays);
    }
    else if (strstr(line, "rtgi2_near_radius"))
    {
        g_rtgi2NearRadius = (float)atof(eq + 1);
        g_rtgi2NearRadius = g_rtgi2NearRadius < 1.0f ? 1.0f : (g_rtgi2NearRadius > 40.0f ? 40.0f : g_rtgi2NearRadius);
    }
    else if (strstr(line, "rtgi2_near"))
    {
        g_rtgi2Near = atoi(eq + 1) != 0 ? 1 : 0;
    }
    else if (strstr(line, "rtgi2_cell_rays"))
    {
        g_rtgi2CellRays = atoi(eq + 1);
        g_rtgi2CellRays = g_rtgi2CellRays < 1 ? 1 : (g_rtgi2CellRays > 16 ? 16 : g_rtgi2CellRays);
    }
    else if (strstr(line, "rtgi2_cell_every"))
    {
        g_rtgi2CellEvery = atoi(eq + 1);
        g_rtgi2CellEvery = g_rtgi2CellEvery < 1 ? 1 : (g_rtgi2CellEvery > 8 ? 8 : g_rtgi2CellEvery);
    }
    else if (strstr(line, "rtgi2"))
    {
        g_rtgi2 = atoi(eq + 1) != 0 ? 1 : 0;
    }
    else if (strstr(line, "capture_cycle"))
    {
        g_capCycle = atoi(eq + 1);
        g_capCycle = g_capCycle < 0 ? 0 : (g_capCycle > 120 ? 120 : g_capCycle);
    }
    else if (strstr(line, "exposure_lock"))
    {
        g_expLock = atoi(eq + 1) != 0 ? 1 : 0;
    }
    else if (strstr(line, "rt_test"))
    {
        g_rtLive = atoi(eq + 1) != 0 ? 1 : 0;
    }
    else if (strstr(line, "rt_rays"))
    {
        g_rtRays = atoi(eq + 1);
        g_rtRays = g_rtRays < 1 ? 1 : (g_rtRays > 64 ? 64 : g_rtRays);
    }
    else if (strstr(line, "model"))
    {
        g_lightModel = atoi(eq + 1) != 0 ? 1 : 0;
    }
    else if (strstr(line, "sky_overcast"))
    {
        g_atmoSkyOvercast = atoi(eq + 1) != 0 ? 1 : 0;
    }
    else if (strstr(line, "sun_anchor_hold"))
    {
        g_atmoAnchorHold = atoi(eq + 1) != 0 ? 1 : 0;
    }
    else if (strstr(line, "fog_overcast"))
    {
        g_atmoFogOvercast = atoi(eq + 1) != 0 ? 1 : 0;
    }
    else if (strstr(line, "distant_sun"))
    {
        g_sunDistantCopy = atoi(eq + 1) != 0 ? 1 : 0;
    }
    else if (strstr(line, "true_sun"))
    {
        g_atmoTrueSun = atoi(eq + 1) != 0 ? 1 : 0;
    }
    else if (strstr(line, "sun_floor"))
    {
        float v = (float)atof(eq + 1);
        g_atmoSunFloor = v < 0.0f ? 0.0f : (v > 10.0f ? 10.0f : v);
    }
    else if (strstr(line, "cloud_sun_level"))
    {
        g_cloudsSunLevel = atoi(eq + 1) != 0 ? 1 : 0;
    }
    else if (strstr(line, "cloud_game_lift_max"))
    {
        float v = (float)atof(eq + 1);
        g_cloudGameLiftMax = v < 1.0f ? 1.0f : (v > 32.0f ? 32.0f : v);
    }
    else if (strstr(line, "cloud_game_level"))
    {
        g_cloudGameLevel = atoi(eq + 1) != 0 ? 1 : 0;
    }
    else if (strstr(line, "rt_terrain_shadows"))
    {
        g_rtTerrainShadows = atoi(eq + 1) != 0 ? 1 : 0;
    }
    else if (strstr(line, "rt_terrain_refl"))
    {
        g_rtTerrainRefl = atoi(eq + 1) != 0 ? 1 : 0;
    }
    else if (strstr(line, "cloud_horizon_haze"))
    {
        float v = (float)atof(eq + 1);
        g_cloudHorizonHaze = v < 0.0f ? 0.0f : (v > 1.0f ? 1.0f : v);
    }
    else if (strstr(line, "backdrop_exposure"))
    {
        g_backdropExposure = atoi(eq + 1) != 0 ? 1 : 0;
    }
    else if (strstr(line, "sky_night_game"))
    {
        g_skyNightGame = atoi(eq + 1) != 0 ? 1 : 0;
    }
    else if (strstr(line, "cloud_shade_level"))   // before cloud_shade (its prefix)
    {
        g_cloudShadeLevel = atoi(eq + 1) != 0 ? 1 : 0;
    }
    else if (strstr(line, "cloud_shade_ss"))   // before cloud_shade (its prefix)
    {
        g_cloudShadeSs = atoi(eq + 1) != 0 ? 1 : 0;   // S6 without the rays
    }
    else if (strstr(line, "cloud_shade"))
    {
        g_cloudShade = atoi(eq + 1) != 0 ? 1 : 0;   // S6
    }
    else if (strstr(line, "fog_game_thickness"))
    {
        g_atmoFogFox = atoi(eq + 1) != 0 ? 1 : 0;
    }
    else if (strstr(line, "fog_game_light"))
    {
        g_atmoFogFoxLight = atoi(eq + 1) != 0 ? 1 : 0;
    }
    else if (strstr(line, "ray_refl_strength"))
    {
        g_rtReflStrength = (float)atof(eq + 1);
    }
    else if (strstr(line, "ray_refl_max_rough"))
    {
        g_rtReflMaxRough = (float)atof(eq + 1);
    }
    else if (strstr(line, "ray_refl_blur"))
    {
        g_rtReflBlur = (float)atof(eq + 1);
    }
    else if (strstr(line, "ray_reflections"))
    {
        g_rtRefl = atoi(eq + 1) != 0 ? 1 : 0;   // RT stage R1
    }
    else if (strstr(line, "sky_haze"))
    {
        g_s7Haze = atoi(eq + 1) != 0 ? 1 : 0;   // S7
    }
    else if (strstr(line, "sky_curve"))
    {
        g_s7Curve = atoi(eq + 1) != 0 ? 1 : 0;   // S7
    }
    else if (strstr(line, "sky_light"))
    {
        g_atmoSkyLight = atoi(eq + 1) != 0 ? 1 : 0;   // S3
    }
    else if (strstr(line, "rt_fill_nearest"))
    {
        g_rtFillNearest = atoi(eq + 1) != 0 ? 1 : 0;
    }
    else if (strstr(line, "rt_sun_far_start"))   // before rt_sun_far (its prefix)
    {
        g_rtSunFarStart = (float)atof(eq + 1);
        g_rtSunFarStart = g_rtSunFarStart < 0.0f ? 0.0f : (g_rtSunFarStart > 500.0f ? 500.0f : g_rtSunFarStart);
    }
    else if (strstr(line, "sunvis_terrain"))
    {
        g_svtTerrain = atoi(eq + 1) != 0 ? 1 : 0;
    }
    else if (strstr(line, "sunvis_softness"))
    {
        const float v = (float)atof(eq + 1);
        g_svtSoft = v < 0.1f ? 0.1f : (v > 10.0f ? 10.0f : v);
    }
    else if (strstr(line, "sunvis_bias_per_m"))   // before sunvis_bias (its prefix)
    {
        const float v = (float)atof(eq + 1);
        g_svtBiasPerM = v < 0.0f ? 0.0f : (v > 0.05f ? 0.05f : v);
    }
    else if (strstr(line, "sunvis_bias"))
    {
        const float v = (float)atof(eq + 1);
        g_svtBias = v < 0.0f ? 0.0f : (v > 5.0f ? 5.0f : v);
    }
    else if (strstr(line, "rt_sun_cache"))
    {
        g_rtSunCache = atoi(eq + 1) != 0 ? 1 : 0;
    }
    else if (strstr(line, "diag_shadow_log"))
    {
        g_diagShadowLog = atoi(eq + 1) != 0 ? 1 : 0;
    }
    else if (strstr(line, "diag_flicker"))
    {
        g_diagFlicker = atoi(eq + 1) != 0 ? 1 : 0;
    }
    else if (strstr(line, "w1_probe"))
    {
        g_w1Probe = atoi(eq + 1) != 0 ? 1 : 0;
    }
    else if (strstr(line, "rt_leaf_fixed"))
    {
        g_rtLeafFixed = atoi(eq + 1) != 0 ? 1 : 0;
    }
    else if (strstr(line, "rt_sun_far_leaf_fixed"))   // before rt_sun_far_leaf (its prefix)
    {
        g_rtSunFarLeafFixed = atoi(eq + 1) != 0 ? 1 : 0;
    }
    else if (strstr(line, "rt_sun_far_leaf"))   // before rt_sun_far (its prefix)
    {
        float v = (float)atof(eq + 1);
        g_rtSunFarLeaf = v < 0.0f ? 0.0f : (v > 1.0f ? 1.0f : v);
    }
    else if (strstr(line, "rt_sun_far_skinned"))   // before rt_sun_far (its prefix)
    {
        g_rtSunFarSkinned = atoi(eq + 1) != 0 ? 1 : 0;
    }
    else if (strstr(line, "rt_sun_far_steady_new"))   // before rt_sun_far_steady (its prefix)
    {
        float v = (float)atof(eq + 1);
        g_rtSunFarSteadyNew = v < 0.05f ? 0.05f : (v > 1.0f ? 1.0f : v);
    }
    else if (strstr(line, "rt_sun_far_steady"))   // before rt_sun_far (its prefix)
    {
        g_rtSunFarSteady = atoi(eq + 1) != 0 ? 1 : 0;
    }
    else if (strstr(line, "rt_sun_far"))
    {
        g_rtSunFar = atoi(eq + 1) != 0 ? 1 : 0;
    }
    else if (strstr(line, "rt_night_sky"))
    {
        g_rtNightSky = atoi(eq + 1) != 0 ? 1 : 0;
    }
    else if (strstr(line, "rt_fill_surface"))
    {
        g_rtFillSurface = atoi(eq + 1) != 0 ? 1 : 0;
    }
    else if (strstr(line, "rt_relief_lift"))
    {
        g_rtReliefLift = atoi(eq + 1) != 0 ? 1 : 0;
    }
    else if (strstr(line, "interior_lift_max"))   // the longer interior_lift_* keys before interior_lift
    {
        g_lmLiftMax = (float)atof(eq + 1);
        g_lmLiftMax = g_lmLiftMax < 1.0f ? 1.0f : (g_lmLiftMax > 64.0f ? 64.0f : g_lmLiftMax);
    }
    else if (strstr(line, "interior_lift_knee"))
    {
        g_lmLiftKnee = (float)atof(eq + 1);
        g_lmLiftKnee = g_lmLiftKnee < 0.01f ? 0.01f : (g_lmLiftKnee > 1.0f ? 1.0f : g_lmLiftKnee);
    }
    else if (strstr(line, "interior_lift_power"))
    {
        g_lmLiftPower = (float)atof(eq + 1);
        g_lmLiftPower = g_lmLiftPower < 0.0f ? 0.0f : (g_lmLiftPower > 2.0f ? 2.0f : g_lmLiftPower);
    }
    else if (strstr(line, "interior_lift"))
    {
        g_lmInteriorLift = atoi(eq + 1) != 0 ? 1 : 0;
    }
    else if (strstr(line, "ray_contact_radius"))   // before contact_radius: that key is a substring of this one
    {
        g_lmRayContactRadius = (float)atof(eq + 1);
        g_lmRayContactRadius = g_lmRayContactRadius < 0.0f ? 0.0f : (g_lmRayContactRadius > 1.0f ? 1.0f : g_lmRayContactRadius);
    }
    else if (strstr(line, "contact_radius"))
    {
        g_lmContactRadius = (float)atof(eq + 1);
        g_lmContactRadius = g_lmContactRadius < 0.25f ? 0.25f : (g_lmContactRadius > 5.0f ? 5.0f : g_lmContactRadius);
    }
    else if (strstr(line, "auto_snapshot_minutes"))
    {
        g_snapAutoMin = atoi(eq + 1);
        g_snapAutoMin = g_snapAutoMin < 0 ? 0 : g_snapAutoMin;
    }
    else if (strstr(line, "snapshot_frames"))
    {
        g_snapFrames = atoi(eq + 1);
        g_snapFrames = g_snapFrames < 4 ? 4 : (g_snapFrames > 600 ? 600 : g_snapFrames);
    }
    else
    {
        return 0;   // e.g. snapshot_hotkey: parsed by snap_parse_key (needs parse_hotkey)
    }
    return 1;
}

// "Reset to safe defaults" (menu): every layer added after the ray sky light of 2026-10-12 off, so it looks like that version
// again; switch the new layers back on one at a time to compare (feedback: one layer at a time).
static void lm_safe_defaults(void)
{
    g_rtgi2 = 0;   // RTGI v2 off: the RTGI v1 gather
    g_rtgi3 = 0;   // RTGI v3 off (NOW TESTING)
    g_ssfOn = 0;   // screen-space far sun shadows off (NOW TESTING)
    g_rtgi2Steady = 0;
    g_rtgi2Strict = 0;
    g_rtgi2Lamps = 0;
    g_rtgi2Leaf = 1.0f;
    g_rtSun = 0;
    g_rtSunFar = 0;
    g_rtSunFarLeaf = 1.0f;
    g_rtSunFarSkinned = 0;
    g_rtSunFarSteady = 0;
    g_rtSunFarLeafFixed = 0;
    g_rtLeafFixed = 0;
    g_rtSunCache = 0;
    g_svtTerrain = 0;
    g_sunSourceView = 0;
    g_rtBounce = 0;
    g_rtRefl = 0;
    g_rtLamp = 0;
    g_rtWorld = 0;
    g_rtDenoise = 0;
    g_rtLeaf = 1.0f;
    g_rtSameFrame = 0;
    g_rtFillNearest = 0;
    g_rtFillSurface = 0;
    g_rtNightSky = 0;
    g_rtReliefLift = 0;
    g_atmoTrueSun = 0;
    g_cloudsSunLevel = 0;
    g_cloudsLightPath = 0;
    g_cloudsCutReset = 0;
    g_cloudsOwnDistance = 0;
    g_cloudsBlueNoise = 0;
    g_cloudsNoiseMips = 0;
    g_cloudGameLevel = 0;
    g_skyNightGame = 0;
    g_backdropExposure = 0;
    g_cloudHorizonHaze = 0.0f;
    g_rtTerrainShadows = 0;
    g_rtTerrainRefl = 0;
    g_cloudShade = 0;
    g_cloudShadeSs = 0;
    g_cloudShadeLevel = 0;
    g_s7Haze = 0;
    g_s7Curve = 0;
    g_atmoFogFox = 0;
    g_atmoFogFoxLight = 0;
    g_rtRays = 8;
    g_rtLight = 1;
    g_atmoOn = 0;
    g_atmoSkyLight = 0;
    g_atmoDome = 0.0f;
    g_atmoColour = 0.5f;
    g_atmoSun = 0.0f;
    g_atmoFogOn = 0;
    g_atmoTakeover = 0.0f;
    g_atmoBalance = 0.0f;
    g_atmoPhysMul = 1.0f;
    g_atmoAnchorHold = 0;
    g_atmoFogOvercast = 0;
    g_lmInteriorLift = 0;   // ADR-0044 A2 step 3: until its A/B verdict
}
