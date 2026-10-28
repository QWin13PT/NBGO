// MGSV-CS water (ADR-0031): FFT ocean, 3D wave surface, our ocean + river shading.
// Included once from mgsvcs_core.cpp (after the GI block, before the menu). Uses core helpers:
// log_core, read_whole_file, fnv1a64, gi_release, g_origPSSet, t_lastPs/t_lastPsCtx, CsDrawFn.
//
// Per frame, at the first Fox ocean draw (Primitive_TppFourierOceanHQ, PS a0f7…/30a3…):
//   1. FFT: spectrum -> 2x IFFT (rows, columns) -> assemble (displacement, slopes, foam) -> slope mips
//   2. copy of the colour target (refraction / SSR source; Fox has no sky in it yet)
//   3. 3D waves on: draw our camera-centred grid (water_ocean_grid_vs + our ocean PS) once and skip
//      every Fox ocean tile this frame. 3D waves off: each Fox tile is drawn with our ocean PS.
// River (PS ac5c…): drawn with our river PS (Fox's inputs + b12).
// F2 toggles ours / Fox. Everything is restored after each of our draws.

static const uint64_t kWaterOceanNearPsHash = 0xa0f7776719426909ULL;
static const uint64_t kWaterOceanFarPsHash = 0x30a362a39da5b301ULL;
static const uint64_t kWaterRiverPsHash = 0xac5ca67fc05aac36ULL;
static const UINT kWaterFftN = 256;
static const UINT kWaterSlot = 20;   // t20.. our SRVs in the water pixel shaders

// River v3 (ADR-0037, mgsvcs_river.h, included at the end of this file)
static void river3_on_create_vs(uint64_t h, ID3D11VertexShader* vs);
static int river3_is_terrain_vs(ID3D11VertexShader* vs);
static void river3_terrain_capture(ID3D11DeviceContext* ctx);
static int river3_frame(ID3D11DeviceContext* ctx, ID3D11Device* dev, ID3D11Buffer* vsScene, ID3D11ShaderResourceView* depth);
static int river3_surface_ready(void);
static int river3_use_ds(void);
static int river3_enabled(void);
static ID3D11DomainShader* river3_ds(void);
static int river3_prepare_ds_locked(ID3D11Device* dev);
static void water_apply_preset(int i);   // mgsvcs_river.h: Performance / Quality / Custom
// River wet banks (river_wet_cs, mgsvcs_river.h): run at the lighting combine, bound there at t21 instead of the sea's wet line
static ID3D11ShaderResourceView* river3_wet_pass(ID3D11DeviceContext* ctx, ID3D11Device* dev, ID3D11Buffer* sceneCb);
// River v3's flow, waves, wakes and fine ripples for the caustics (mgsvcs_river.h): NULLs while v3 has not run recently
static void river3_caustic_inputs(ID3D11ShaderResourceView* out[4]);
// The atmosphere's transmittance LUT, when the atmosphere module is built in: it registers this getter (mgsvcs_core.cpp, after
// mgsvcs_atmo.h). NULL getter or NULL result = no atmosphere: the reflected caustics keep Fox's sun colour.
static ID3D11ShaderResourceView* (*g_waterAtmoTransFn)(void) = NULL;
static ID3D11ShaderResourceView* g_waterRiverWetSrv = NULL;   // this frame's river wet map (NULL: the sea's wet line, if any)
static float g_river3Wet = 1.0f;                              // [water] river3_wet: how high and how dark river banks get wet (0 = off;
                                                              // 1 = the human's value, 2026-10-20)
static int g_waterPreset = 2;            // 0 Performance, 1 Quality, 2 Custom (water_apply_preset, mgsvcs_river.h)
// the water's GPU timestamp profiler (mgsvcs_river.h): smoothed ms and last-sample tick per slot, read by the ocean log and the menu
#define R3_PROF_SLOTS 8
static float g_r3ProfMs[R3_PROF_SLOTS] = {};
static DWORD g_r3ProfLast[R3_PROF_SLOTS] = {};
static int water_prof_armed(void);
static ID3D11Buffer* river3_cb(void);
static ID3D11UnorderedAccessView* river3_scroll_uav(void);
static void river3_ds_srvs(ID3D11ShaderResourceView* out[3]);
static void river3_refresh_cb(ID3D11DeviceContext* ctx);
static void river3_poll(ID3D11DeviceContext* ctx);
static int river3_ini_line(const char* line, const char* val);
static void river3_overlay_draw(ID3D11DeviceContext* ctx, CsDrawFn issue, void* fn, UINT a, UINT b, INT c);
static int river3_surface_active(void);
static int river3_model_active(void);   // river models (ADR-0037 amendment 19): our port of Fox's river-model PS is ready and on
// River hits (ADR-0037 amendment 21, mgsvcs_river.h): after one of Fox's bullet / grenade splash draws (Liquid2Final), draw it again
// with the hit marker so the river gets waves and rings there. Returns 1 when it drew Fox's splash itself (then do not draw again).
static int river3_hits_after_splash(ID3D11DeviceContext* ctx, CsDrawFn issue, void* fn, UINT a, UINT b, INT c);
static void river3_prof_begin(ID3D11DeviceContext* ctx, int slot);
static void river3_prof_end(ID3D11DeviceContext* ctx);
static void river3_record_scroll(ID3D11DeviceContext* ctx, int model);
static void river3_surface_draw(ID3D11DeviceContext* ctx, CsDrawFn issue, void* fn, UINT a, UINT b, INT c, int model);
static int river3_hides_fox_spray(double now);
static void river3_spray_after_piece(ID3D11DeviceContext* ctx);
static void river3_capture_fox_spray(ID3D11DeviceContext* ctx);

// ---- settings (INI [water], menu)
static int g_waterEnable = 1;
static volatile int g_waterLive = 1;   // 0 Fox, 1 ours
static int g_waterHotkey = VK_F2;
static int g_waterDebug = 0;           // 0 off, 1 normals, 2 foam, 3 reflection, 4 transmittance, 5 slope variance, 8 sun shadow, 9 reflection occlusion,
                                       // 10 reflection chain links (sea and rivers: water_reflect.hlsli)
static float g_waterIntensity = 1.0f;
static float g_waterHeight = 1.0f;     // wave height scale
static float g_waterChop = 1.1f;       // horizontal (choppy) displacement
static float g_waterDetail = 0.35f;
static int g_waterSsr = 1;
static float g_waterRefraction = 1.0f;
static float g_waterFoam = 1.0f;
static float g_waterSss = 1.0f;
static float g_waterGlitter = 1.0f;
static float g_waterClarity = 8.0f;    // metres of visibility
static float g_waterShore = 1.5f;      // shore / contact foam width (m)
static float g_waterSpec = 1.0f;
static int g_waterWaves3d = 1;
static float g_waterFadeEnd = 600.0f;  // 3D displacement fades out by this distance (m)
static float g_waterWind = 6.5f;       // m/s
static float g_waterWindDir = 37.0f;   // degrees, used when g_waterFollowWind = 0 (Fox's MB value: (0.8, 0.6))
static int g_waterFollowWind = 1;      // wind direction from Fox's ocean material (cVSMaterial[1].xy)
static float g_waterFetch = 80.0f;     // km
static float g_waterSpread = 6.0f;
static float g_waterSwell = 0.6f;      // distant-storm swell, significant height (m)
static float g_waterSwellPeriod = 11.0f;   // s
static float g_waterSwellDir = 40.0f;      // degrees off the wind
// Ocean presets: real typical conditions + Jerlov water type (absorption a, scattering b at ~650 / 550 / 450 nm,
// 1/m; Morel / Smith-Baker clear-water values plus particles, Jerlov 1976 classes). The colour of deep water
// follows from bb / (a + bb), the clarity from a + b.
struct WaterOceanPreset
{
    const char* name;
    float wind, fetch, swellHs, swellT, swellDir, spread;
    float a[3], b[3];
};
static const WaterOceanPreset kWaterOceans[] = {
    // Mother Base sits off the Seychelles: SE trade winds, clear oligotrophic water (Jerlov IB)
    { "Indian Ocean (Seychelles)", 5.5f, 400.0f, 0.6f, 11.0f, 40.0f, 6.0f, { 0.40f, 0.065f, 0.022f }, { 0.045f, 0.055f, 0.065f } },
    { "Tropical Pacific", 7.0f, 800.0f, 1.2f, 13.0f, 25.0f, 6.0f, { 0.38f, 0.062f, 0.018f }, { 0.035f, 0.040f, 0.050f } },
    { "North Atlantic", 10.0f, 600.0f, 2.0f, 12.0f, 20.0f, 5.0f, { 0.43f, 0.100f, 0.080f }, { 0.160f, 0.190f, 0.210f } },
    { "Mediterranean", 5.0f, 150.0f, 0.3f, 7.0f, 10.0f, 7.0f, { 0.38f, 0.063f, 0.020f }, { 0.030f, 0.035f, 0.045f } },
    { "Caribbean", 4.5f, 300.0f, 0.4f, 9.0f, 30.0f, 7.0f, { 0.38f, 0.062f, 0.018f }, { 0.050f, 0.060f, 0.070f } },
    { "Southern Ocean", 12.0f, 1000.0f, 3.0f, 15.0f, 15.0f, 4.0f, { 0.42f, 0.085f, 0.060f }, { 0.120f, 0.140f, 0.160f } },
    { "Coastal (murky)", 7.0f, 60.0f, 0.5f, 8.0f, 30.0f, 6.0f, { 0.48f, 0.170f, 0.320f }, { 0.550f, 0.600f, 0.650f } },
};
static const int kWaterOceanCount = (int)(sizeof(kWaterOceans) / sizeof(kWaterOceans[0]));
static int g_waterOcean = 0;               // preset index; kWaterOceanCount = custom (sliders)
static float g_waterAbsorb[3] = { 0.40f, 0.065f, 0.022f };
static float g_waterScatter[3] = { 0.045f, 0.055f, 0.065f };
static int g_waterPhysBody = 1;            // physical water colour (Jerlov) instead of Fox's palette
static float g_waterBodyBright = 2.0f;     // compensates single-scattering + sky-irradiance approximations

static void water_apply_ocean_preset(int i)
{
    if (i < 0 || i >= kWaterOceanCount)
    {
        return;
    }
    const WaterOceanPreset* o = &kWaterOceans[i];
    g_waterWind = o->wind;
    g_waterFetch = o->fetch;
    g_waterSwell = o->swellHs;
    g_waterSwellPeriod = o->swellT;
    g_waterSwellDir = o->swellDir;
    g_waterSpread = o->spread;
    for (int c = 0; c < 3; ++c)
    {
        g_waterAbsorb[c] = o->a[c];
        g_waterScatter[c] = o->b[c];
    }
}     // distant-storm swell: 0..1 -> 0..1.2 m significant height (11 s, 30 deg off the wind)
static float g_waterFoamBias = 0.65f;  // whitecap when the squeeze summed over cascades exceeds 1 - this
static float g_waterFoamDecay = 2.5f;  // seconds
static float g_waterFoamSharp = 0.7f;   // 0 = foam over the squeezed area (Jacobian), 1 = thin crest lines (eigenvalue)
static float g_waterFoamPersist = 0.5f; // how much of the remembered foam shows in the live foam (0..1)
static int g_waterRiver = 0;   // human 2026-10-05: our river shading is not better than Fox -> Fox by default (v2 augments Fox instead)
static float g_waterRiverFlow = 1.0f;
static float g_waterRiverFoam = 1.0f;
static float g_waterRiverClarity = 1.0f;
static float g_waterRipple = 1.0f;
static int g_waterInteract = 1;
static float g_waterCaustics = 1.0f;
static int g_waterSwe = 0;             // river shallow-water simulation (W9): EXPERIMENTAL, off (in-game 2026-10-05: foam sheets on real terrain)
static float g_waterSweFlowMap = 0.35f;
static float g_waterSweWaves = 0.6f;
static float g_waterSweFoam = 1.0f;
static const uint64_t kWaterRiverVsHash[2] = { 0x92210d1703fadd70ULL, 0x7764cb7bf24c6b10ULL };   // surface, overlay
static ID3D11VertexShader* g_waterRiverVs[2] = { NULL, NULL };
// Fox ships its river shaders in several builds whose CODE is identical and only the debug info differs (other #line numbers), so
// their file hashes differ: VS 92210d / 7764cb (the surface's and the overlay's VS are one shader), PS ac5c / 5ef3 (TlHnmRpl), a7f9 /
// f108 (river models), e6fc / 834442 (OlHnm). Found 2026-10-17 (human: "the rivers don't have any effects", Afghanistan): the rivers
// there were drawn by the 5ef3 build and a VS build we did not know, so river v3 never saw them. Other builds are recognised by the
// code hash (FNV-1a of the SHEX / SHDR chunk), which every build shares; surface or overlay is then told by the pixel shader.
static const uint64_t kWaterRiverVsCode = 0xcbbb5b0329c299a4ULL;                   // 92210d and 7764cb (computed from the captures)
static const int kWaterRiverVsOther = 16;   // the game has at least 6 other builds (log 2026-10-17)
static ID3D11VertexShader* g_waterRiverVsOther[kWaterRiverVsOther] = {};   // other builds of the river VS
// Fox's river MODELS (Prim_TppRiverModelShHnmRpl, human 2026-10-16: "that water is not affected by our water system"; captures
// africa_water*.rdc): rivers / ponds shipped as model meshes, drawn by their own VS / PS. Same vertex format as the tiled river.
static const uint64_t kWaterRiverModelVsHash[2] = { 0x1873e63ed65651bbULL, 0x9883214591bdf719ULL };
static const uint64_t kWaterRiverModelPsHash[2] = { 0xf108564bdf3ece9cULL, 0xa7f926bb5a2ec8a6ULL };   // the same shader, two builds
static ID3D11VertexShader* g_waterRiverModelVs[2] = { NULL, NULL };
static ID3D11PixelShader* g_waterRiverModelPs[2] = { NULL, NULL };
static int g_waterRiverModels = 1;   // [water] river3_model_rivers: river v3 on the river models too (0 = Fox's own, as before)
static ID3D11VertexShader* g_waterRiverFlowVsModel = NULL;   // the river map's VS for models (normal / tangent rotated to world)
static ID3D11PixelShader* g_waterRiverFlowPsModel = NULL;    // the river map's PS for models (their material rows)
static int g_waterLoggedRiverModel = 0;
static int g_waterRiver3d = 1;
static float g_waterRiverWaveAmp = 0.12f;     // m
static float g_waterRiverWaveScale = 1.0f;    // wavelength multiplier
static float g_waterRiverFlowSpeed = 1.0f;    // m/s, assumed (HYPOTHESIS: Fox's real speed not read yet)
static float g_waterRiverTessPx = 10.0f;      // target triangle edge on screen
static const float kWaterRiverFlowSize = 128.0f;
static ID3D11HullShader* g_waterRiverHs = NULL;
static ID3D11DomainShader* g_waterRiverDs = NULL;
static ID3D11VertexShader* g_waterRiverFlowVs = NULL;
static ID3D11InputLayout* g_waterRiverFlowIl = NULL;   // Fox's river vertex format, for OUR flow VS
static ID3D11PixelShader* g_waterRiverFlowPs = NULL;
static ID3D11Texture2D* g_waterRiverFlowTex = NULL;
static ID3D11RenderTargetView* g_waterRiverFlowRtv = NULL;
static ID3D11ShaderResourceView* g_waterRiverFlowSrv = NULL;
static ID3D11SamplerState* g_waterRiverFlowSmp = NULL;
static ID3D11RasterizerState* g_waterRiverFlowRs = NULL;
static int g_waterRiver3dReady = 0;
static int g_waterRiver3dFailed = 0;
static int g_waterRiverFlowValid = 0;
static double g_waterLastRiver3d = -1.0;
static int g_waterLoggedRiver3d = 0;
// Fox may draw the river in more than one pass per frame (in-game 2026-10-06: the per-frame obstacle pass saw
// a depth with ~13% valid pixels and a near-empty map). Per-frame work starts only at a MAIN-pass river draw
// (viewport as wide as the depth texture, >= 1280 px); counters for the log.
static double g_waterLastRiverMain = -1.0;
static LONG g_waterRiverDrawsMain = 0, g_waterRiverDrawsOther = 0;
static UINT g_waterRiverOtherW = 0, g_waterRiverOtherH = 0, g_waterRiverDepthW = 0, g_waterRiverDepthH = 0;
static int g_waterRiver3dDebug = 0;
static int g_waterRiverInteract = 1;           // obstacles -> interaction field -> 3D river surface
static float g_waterRiverInteractHeight = 1.0f;
static int g_waterFieldRiverMode = 0;          // set while the 3D river runs the field
static int g_waterRiverFieldRan = 0;
static int g_waterOceanObstacles = 0;          // this frame's ocean field is fed by the obstacle pass
static double g_waterLastOceanMain = -1.0;
static double g_waterLastCopyMain = -1.0;
static int g_waterFieldOceanImpact = 0;        // set while running the field for the ocean
static float g_waterImpactFoam = 1.0f;         // waves slamming into the Mother Base legs
static float g_waterWeathering = 1.0f;         // rust / growth / wet splash zone at the sea line (combine)
static int g_waterHideFoxSplash = 1;           // hide Fox's liquid splash particles while at sea (ours replace them)
static int g_waterReflOcclusion = 1;           // ocean: reflected rays blocked by what the sun shadow map holds (platform underside)
// Spray particles (water_spray_*): thrown up by wave impacts, simulated and drawn after our ocean
static float g_waterSpray = 1.0f;
static ID3D11Buffer* g_waterSprayBuf = NULL;
static ID3D11UnorderedAccessView* g_waterSprayUav = NULL;
static ID3D11ShaderResourceView* g_waterSpraySrv = NULL;
static ID3D11Buffer* g_waterSprayCountBuf = NULL;
static ID3D11UnorderedAccessView* g_waterSprayCountUav = NULL;
static ID3D11ComputeShader* g_waterCsSpray = NULL;
static ID3D11ComputeShader* g_waterCsSprayEmit = NULL;   // far emitter (screen space, beyond the field window)
static ID3D11VertexShader* g_waterSprayVs = NULL;
static ID3D11PixelShader* g_waterSprayPs = NULL;
static ID3D11DepthStencilState* g_waterSprayDss = NULL;
static ID3D11BlendState* g_waterSprayBs = NULL;
static int g_waterSprayReady = 0;
static const UINT kWaterSprayN = 16384;
static ID3D11PixelShader* g_waterFoxSplashPs[5] = { NULL, NULL, NULL, NULL, NULL };   // [3] / [4]: other builds of [0] / [1] (2026-10-16)
static ID3D11ComputeShader* g_waterCsRiverObs = NULL;
static ID3D11ComputeShader* g_waterCsRiverCells = NULL;
static ID3D11SamplerState* g_waterRiverFieldSmp = NULL;
// Caustics on everything near water (water_surface_cs + water_caustics.hlsli in the lighting combine)
static int g_waterCausticLight = 1;
// Weather -> water (Fox's ocean ignores weather: its waves and material wind are the same clear / overcast,
// recon 2026-10-06). Rain is detected from Fox's rain lighting combine (DR_TonemapRainFilter d713 / ecc2,
// drawn every frame while it rains); cloud cover from the ocean material (cVSMaterial[6].x 0.61 clear ->
// 0.89 overcast, HYPOTHESIS) on the GPU.
static int g_waterWeather = 1;           // 1 = follow the game's weather; 0 = use the test weather below
static int g_waterWeatherTest = 0;       // test weather when not following: 0 clear, 1 overcast, 2 rain, 3 storm
static float g_waterRainLevel = 0.0f;      // 0..1, eases in over ~15 s, out over ~25 s
static double g_waterRainSeen = -100.0;
static double g_waterWeatherT = -1.0;
static ID3D11PixelShader* g_waterRainPs[2] = { NULL, NULL };
// ADR-0070 (2026-10-28): with Phantom FX the game draws its lighting combine with the volumetric-fog family (DR_VolFog_TppTonemap,
// _MD, DR_TonemapRainFilter, _NoIR) instead of b94d5406 / the rain pair, so the river never saw a combine ("combine frames 0,
// main depth 0x0", human: "water is not working"). Same inputs (t8 albedo, t9 light, t11 depth, t12 fog, t13 occlusion):
// [0] [1] count as the combine, [2] [3] as the rain combine.
static const uint64_t kWaterVolFogPsHash[4] = { 0x37946ec93f3def8full, 0xe0eed987b80fd0b5ull, 0x16e4e3e2a7a9c95aull,
    0x33ffeb716dc7ecd5ull };
static ID3D11PixelShader* g_waterVolFogPs[4] = { NULL, NULL, NULL, NULL };
// ADR-0063 am. 3 (2026-10-28): with the lighting add-on's HDR the game creates each of these twice (two objects, the same
// bytecode) and may bind either; keeping only the last one missed every combine draw (no eye adaptation, "combine frames 0").
// The earlier objects of each kind, kept here; water_is_volfog checks all of them.
static ID3D11PixelShader* g_waterVolFogMore[4][3] = {};

static int water_volfog_hash(uint64_t h)
{
    return h == kWaterVolFogPsHash[0] || h == kWaterVolFogPsHash[1] || h == kWaterVolFogPsHash[2] || h == kWaterVolFogPsHash[3];
}

static int water_is_volfog(ID3D11PixelShader* ps, int first, int count)
{
    if (ps == NULL)
    {
        return 0;
    }
    for (int k = first; k < first + count; ++k)
    {
        if (ps == g_waterVolFogPs[k] || ps == g_waterVolFogMore[k][0] || ps == g_waterVolFogMore[k][1] || ps == g_waterVolFogMore[k][2])
        {
            return 1;
        }
    }
    return 0;
}
static float g_waterRainRipples = 1.0f;    // rain drops on water (interaction field impulses)
static float g_waterCausticUnder = 0.5f;     // refracted sun on what is under water (1.0 until 2026-10-18: too strong once our river
                                              // look shows the bed clearly; human "caustics underwater are too strong")
static float g_waterCausticReflect = 1.0f;   // reflected sun on what is above / beside water
// Caustics in step with river v3 and our lighting (ADR-0031 amendment 7; human 2026-10-12): each its own switch, all 0 = as before
static int g_waterCaRiverSync = 1;     // the bright net moves like the visible ripples (v3's solved flow, the same 2 s cycle)
static int g_waterCaRiverWaves = 1;    // the river's waves, wakes and 4 cm ripples focus the light too
static int g_waterCaReflSync = 1;      // reflected caustics: the sun pass's shadow filter, sun colour and diffuse-sky fade
static int g_waterCaReflBoost = 0;     // keep the old 3 x boost of the reflected net (0 = physical, needs the switch above)
static ID3D11ComputeShader* g_waterCsSurf = NULL;
static ID3D11Texture2D* g_waterSurfTex = NULL;
static ID3D11ShaderResourceView* g_waterSurfSrv = NULL;
static ID3D11UnorderedAccessView* g_waterSurfUav = NULL;
static ID3D11SamplerState* g_waterWrapSmp = NULL;
static ID3D11Buffer* g_waterSeaCb = NULL;    // copy of Fox's ocean cVSObject (m_world row 1 w = sea level)
// Underwater view in photo mode (ADR-0037 amendment 31, mgsvcs_underwater.h, water_underwater_ps.hlsl): drawn at Fox's grade when
// the photo camera is below the river surface or the sea level. These are taken at the last main water draw of the frame.
static int g_waterUnderwater = 0;                    // [water] underwater_photo (a new layer: off until you try it)
static ID3D11Buffer* g_uwSceneCb = NULL;             // copy of Fox's scene constants (b2) of that draw
static ID3D11ShaderResourceView* g_uwDepthSrv = NULL;   // its depth (PS t13)
static double g_uwNoteT = -10.0;                     // when they were taken
static void underwater_at_grade(ID3D11DeviceContext* ctx);
// Water rays (ADR-0037 amendment 35; mgsvcs_rt_water.h, rt_water_refl.hlsli, water_reflect.hlsli link 2): RT stage R1's ray pass also
// traces one reflection ray from the sea / river surface, and the water's reflection chain reads it after screen space. The water
// takes part whenever R1's ray-traced reflections are on ([lighting] ray_reflections) and the ray pass runs; [water] rt_reflections = 0
// leaves it out. (Until 2026-10-20 it was a separate switch, off: the human turned R1 on and saw only screen space on the water.)
static int g_waterRtRefl = 1;                        // [water] rt_reflections: 1 = the water follows R1, 0 = left out
static int water_rt_on(void)
{
    return g_waterRtRefl && g_rtRefl;
}
static ID3D11UnorderedAccessView* rt_water_origin_uav(void);
static int rt_water_result(ID3D11ShaderResourceView** lamp, ID3D11ShaderResourceView** pos, float cb[8], int writing);
static ID3D11Buffer* g_waterRtCb = NULL;             // b10 cRtWater of the water draws
static __declspec(thread) int t_waterRtMain = 0;     // the sea draw on this thread is the main view (its surface goes to the rays)
struct WaterRtBind
{
    ID3D11ShaderResourceView* oldSrv[2];
    ID3D11Buffer* oldCb;
    int bound;
};

// b10 cRtWater and t29 / t30 (the ray results) for a water draw whose shader reads the reflection chain. b10 is always bound (zeros:
// nothing to read, nothing to write), so the shader never reads another pass's b10.
static void water_rt_bind(ID3D11DeviceContext* ctx, WaterRtBind* b, int writing)
{
    b->oldSrv[0] = b->oldSrv[1] = NULL;
    b->oldCb = NULL;
    b->bound = 0;
    if (g_waterRtCb == NULL)
    {
        ID3D11Device* dev = NULL;
        ctx->GetDevice(&dev);
        if (dev != NULL)
        {
            D3D11_BUFFER_DESC bd = {};
            bd.ByteWidth = 32;
            bd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
            dev->CreateBuffer(&bd, NULL, &g_waterRtCb);
            dev->Release();
        }
        if (g_waterRtCb == NULL)
        {
            return;
        }
    }
    ID3D11ShaderResourceView* res[2] = { NULL, NULL };
    float cb[8];
    rt_water_result(&res[0], &res[1], cb, writing);
    ctx->UpdateSubresource(g_waterRtCb, 0, NULL, cb, 0, 0);
    ctx->PSGetConstantBuffers(10, 1, &b->oldCb);
    ctx->PSSetConstantBuffers(10, 1, &g_waterRtCb);
    ctx->PSGetShaderResources(29, 2, b->oldSrv);
    ctx->PSSetShaderResources(29, 2, res);
    b->bound = 1;
}

static void water_rt_unbind(ID3D11DeviceContext* ctx, WaterRtBind* b)
{
    if (!b->bound)
    {
        return;
    }
    ctx->PSSetConstantBuffers(10, 1, &b->oldCb);
    ctx->PSSetShaderResources(29, 2, b->oldSrv);
    gi_release((IUnknown**)&b->oldCb);
    gi_release((IUnknown**)&b->oldSrv[0]);
    gi_release((IUnknown**)&b->oldSrv[1]);
    b->bound = 0;
}
static int g_waterSeaCopied = 0;
static int g_waterSurfRan = 0;
static int g_waterSeaRecent = 0;
static float g_waterDepthScale = 2.0f;   // ocean: light path below the surface x this (Mother Base legs look short)
static int g_waterLoggedCaustics = 0;
// Diagnostics (water_river_obstacle_cs u2): counters + both camera positions, read back every 5 s.
static ID3D11Buffer* g_waterRiverDiagBuf = NULL;
static ID3D11UnorderedAccessView* g_waterRiverDiagUav = NULL;
static ID3D11Buffer* g_waterRiverDiagStaging = NULL;
static volatile LONG g_waterRiverDiagPending = 0;
static double g_waterRiverDiagT = -1.0;
static ID3D11Texture2D* g_waterRiverFlowStaging = NULL;   // flow map copy for the coverage count
static ID3D11Buffer* g_waterFlowDiagBuf = NULL;            // flow PS counters (u1), read back with the diag
static ID3D11UnorderedAccessView* g_waterFlowDiagUav = NULL;
static ID3D11Buffer* g_waterFlowDiagStaging = NULL;
static LONG g_waterRiverFlowDraws5s = 0;
static int g_waterRiverFlowDrawn = 0;                     // meshes drawn into the flow map (last build)
static LONG g_waterRiver3dDraws[2] = { 0, 0 };   // surface, overlay (since last log)
static double g_waterRiver3dLogT = -1.0;

// ---- runtime
static SRWLOCK g_waterLock = SRWLOCK_INIT;
static int g_waterFailed = 0;
static int g_waterReady = 0;
// slots: 0 ocean near, 1 ocean far, 2..5 river Tl family (TlHnmRpl, TlRpl, TlHnm, Tl)
static const int kWaterSlots = 6;
static ID3D11PixelShader* g_waterFoxPs[6] = { NULL, NULL, NULL, NULL, NULL, NULL };   // Fox originals
static ID3D11PixelShader* g_waterFoxPs2[6] = { NULL, NULL, NULL, NULL, NULL, NULL };  // Fox's other build of the same shader (see above)
static ID3D11PixelShader* g_waterFoxPs3[6] = { NULL, NULL, NULL, NULL, NULL, NULL };  // ADR-0070: another permutation (with Phantom FX)
// code hash per slot, learned when the known build is created
static uint64_t g_waterSlotCode[6] = { 0, 0, 0, 0, 0, 0 };
// and fixed ones from the captures (the known build is not always created: in every session of 2026-10-17/18 only Fox's other
// ocean builds were, so the sea was never ours; capture mb_water-frame10106: near fb36ea86 = a0f7's code, 200 draws; far 6ddb5224,
// 80 draws, the role of 30a3 with an OceanLQ VS)
static const uint64_t kWaterSlotCodeFixed[6] = { 0x1a6ab59aa88df949ULL, 0x45cd27e37f441855ULL, 0xc7ce981e2f854615ULL, 0, 0, 0 };
static ID3D11PixelShader* g_waterOurPs[6] = { NULL, NULL, NULL, NULL, NULL, NULL };   // ours for the same slots
static const uint64_t kWaterSlotHash[6] = { 0xa0f7776719426909ULL, 0x30a362a39da5b301ULL, 0xac5ca67fc05aac36ULL,
    0xb1c7dd688928e3c6ULL, 0x14fce022f2506642ULL, 0xf6eec3b1d0aefa41ULL };
static ID3D11VertexShader* g_waterGridVs = NULL;
static ID3D11ComputeShader* g_waterCsInit = NULL;
static ID3D11ComputeShader* g_waterCsSpec = NULL;
static ID3D11ComputeShader* g_waterCsFftH = NULL;
static ID3D11ComputeShader* g_waterCsFftV = NULL;
static ID3D11ComputeShader* g_waterCsAssemble = NULL;
static ID3D11RasterizerState* g_waterRs = NULL;
static ID3D11Buffer* g_waterCb = NULL;      // b12 (PS/VS)
static ID3D11Buffer* g_waterFftCb = NULL;   // b13 (CS)
// FFT textures (Texture2DArray, 3 cascades)
static ID3D11Texture2D* g_waterTex[10];      // h0, A0, B0, A1, B1, disp, slope, foam0, foam1, deriv
static ID3D11ShaderResourceView* g_waterSrv[10];
static ID3D11UnorderedAccessView* g_waterUav[10];
enum { kWH0 = 0, kWA0, kWB0, kWA1, kWB1, kWDisp, kWSlope, kWFoam0, kWFoam1, kWDeriv };
static int g_waterFoamPing = 0;
static int g_waterH0Valid = 0;
static float g_waterH0Key[8] = { 0, 0, 0, 0, 0, 0, 0, 0 };
static int g_waterFftValid = 0;
// interaction field (water_field_cs): state ping-pong, shading output, marks, centre
static ID3D11ComputeShader* g_waterCsField = NULL;
static ID3D11ComputeShader* g_waterCsFieldCentre = NULL;
static ID3D11Buffer* g_waterFieldCb = NULL;
// wet line on walls (water_field_cs, ocean): world height the water last reached per field cell, drying
static ID3D11Texture2D* g_waterWetTex = NULL;
static ID3D11UnorderedAccessView* g_waterWetUav = NULL;
static ID3D11ShaderResourceView* g_waterWetSrv = NULL;
static int g_waterWetCleared = 0;
static float g_waterWetDry = 2.0f;   // cm/s in dry weather (none in rain, slower under cloud)
static ID3D11Texture2D* g_waterFieldTex[4] = { NULL, NULL, NULL, NULL };   // state0, state1, out, marks
static ID3D11ShaderResourceView* g_waterFieldSrv[3] = { NULL, NULL, NULL };
static ID3D11UnorderedAccessView* g_waterFieldUav[4] = { NULL, NULL, NULL, NULL };
static ID3D11Buffer* g_waterCentreBuf = NULL;
static ID3D11UnorderedAccessView* g_waterCentreUav = NULL;
static ID3D11Buffer* g_waterFlowStateBuf = NULL;            // river material offsets (u2 in the water PS)
static ID3D11UnorderedAccessView* g_waterFlowStateUav = NULL;
static ID3D11Texture2D* g_waterFlowVelTex = NULL;            // packed world velocity per cell (u3 PS, u4 CS)
static ID3D11UnorderedAccessView* g_waterFlowVelUav = NULL;
static float g_waterFieldDt = 0.016f;
static int g_waterFieldPing = 0;
static int g_waterFieldReady = 0;
static const float kWaterFieldSize = 64.0f;
static double g_waterLastAny = -1.0;
static double g_waterLastField = -1.0;
// river shallow-water simulation (water_swe_cs): terrain ping-pong (RGBA32F), state ping-pong (RGBA16F),
// shading output, observation / surface / flow marks (R32_UINT), centre
static ID3D11ComputeShader* g_waterCsSweObserve = NULL;
static ID3D11ComputeShader* g_waterCsSweMerge = NULL;
static ID3D11ComputeShader* g_waterCsSweSolve = NULL;
static ID3D11ComputeShader* g_waterCsSweCentre = NULL;
static ID3D11Buffer* g_waterSweCb = NULL;
static ID3D11Texture2D* g_waterSweTex[8];   // ter0, ter1, st0, st1, out, obs, surf, flow
static ID3D11ShaderResourceView* g_waterSweSrv[5];
static ID3D11UnorderedAccessView* g_waterSweUav[8];
static ID3D11Buffer* g_waterSweCentreBuf = NULL;
static ID3D11UnorderedAccessView* g_waterSweCentreUav = NULL;
static int g_waterSweTer = 0, g_waterSweSt = 0;
static int g_waterSweReady = 0;
static double g_waterLastRiver = -1.0;
static double g_waterLastSwe = -1.0;
static int g_waterLoggedSwe = 0;
static const float kWaterSweSize = 128.0f, kWaterSweCell = 0.25f;
// In-game dump of the simulation state (End key): copied at the next simulation step, written to the
// game folder from an immediate-context draw ~10 frames later (staging Map on the render thread).
static int g_waterDumpKey = VK_END;
static volatile LONG g_waterDumpState = 0;   // 0 idle, 1 requested, 2 copied (waiting), 3 writing
static float g_waterDumpFrame = 0.0f;
static int g_waterDumpCount = 0;
static ID3D11Texture2D* g_waterDumpStaging[4] = { NULL, NULL, NULL, NULL };   // terrain, state, out, field
static const char* kWaterDumpNames[4] = { "terrain_rgba32f_512", "state_rgba16f_512", "out_rgba16f_512", "field_rgba16f_256" };
// scene copy
static ID3D11Texture2D* g_waterCopyTex = NULL;
static ID3D11ShaderResourceView* g_waterCopySrv = NULL;
static UINT g_waterCopyW = 0, g_waterCopyH = 0;
static DXGI_FORMAT g_waterCopyFmt = DXGI_FORMAT_UNKNOWN;
// remembered from near-ocean draws (the far variant binds neither)
static ID3D11ShaderResourceView* g_waterShadowSrv = NULL;
static ID3D11Buffer* g_waterLightCb = NULL;
// frame tracking
static LARGE_INTEGER g_waterQpcFreq = { 0 };
static LARGE_INTEGER g_waterQpcStart = { 0 };
static double g_waterLastOcean = -1.0;
static double g_waterLastFft = -1.0;
static int g_waterGridDrawnThisFrame = 0;
static long g_waterOceanGridFrames = 0;      // diagnostics (5 s): frames our grid drew the sea
static long g_waterOceanFoxDraws = 0;        // Fox ocean tiles left to Fox (not the main view)
static double g_waterOceanLogT = 0.0;
static int g_waterCopyThisFrame = 0;
static float g_waterFrameIndex = 0.0f;
static int g_waterLoggedRun = 0;
static int g_waterLoggedRiver = 0;
static int g_waterLoggedGrid = 0;
static int g_waterLoggedRiverCall = 0;

static int water_armed(void)
{
    return g_waterEnable;
}

// Caustics and waterline weathering are drawn by our lighting-combine copy: wanted while water is on and either is set.
static int water_combine_wanted(void)
{
    return g_waterEnable && g_waterLive != 0 && !g_waterFailed && (g_waterCausticLight || g_waterWeathering > 0.0f);
}

static double water_now(void)
{
    LARGE_INTEGER t;
    if (g_waterQpcFreq.QuadPart == 0)
    {
        QueryPerformanceFrequency(&g_waterQpcFreq);
        QueryPerformanceCounter(&g_waterQpcStart);
    }
    QueryPerformanceCounter(&t);
    return (double)(t.QuadPart - g_waterQpcStart.QuadPart) / (double)g_waterQpcFreq.QuadPart;
}

// ---- game pause: Fox scrolls its water materials (cPSMaterial row 0 xy: the ocean's scroll moves along the
// wind with game time, VERIFIED 2026-10-06 on two MB captures) and stops when the game pauses. We copy those
// 16 bytes from the water draw each frame into a ring of staging buffers and read them back 4 frames later
// (never waiting on the GPU). A source counts only after it has been seen moving (a material whose row 0 is
// not a scroll can never freeze us); 3 equal readings in a row = paused. While paused the simulation clock
// stops and the per-frame simulations (FFT, field, spray, river SWE) keep their last state.
#define WATER_PAUSE_RING 4
static ID3D11Buffer* g_waterPauseStage[WATER_PAUSE_RING] = {};
static int g_waterPauseSrc[WATER_PAUSE_RING] = {};       // 0 empty, 1 ocean, 2 river
static int g_waterPauseHead = 0;
static float g_waterPauseLast[2] = { 0.0f, 0.0f };
static float g_waterFoxWind[2] = { 0.0f, 0.0f };   // Fox's sea wind direction (ocean material row 1 xy, read with the pause probe)
static int g_waterPauseLastSrc = 0;
static int g_waterPauseStill = 0;
static int g_waterPauseMoved = 0;                         // the current source has been seen moving
static int g_waterPaused = 0;
static int g_waterPauseLogged = -1;
static double g_waterSimTime = 0.0;
static double g_waterSimWall = -1.0;

// Simulation time (s): wall time that stops while the game is paused (and never jumps more than 0.25 s).
static double water_sim_now(void)
{
    double w = water_now();
    if (g_waterSimWall >= 0.0)
    {
        double dt = w - g_waterSimWall;
        if (!g_waterPaused && dt > 0.0)
        {
            g_waterSimTime += dt < 0.25 ? dt : 0.25;
        }
    }
    g_waterSimWall = w;
    return g_waterSimTime;
}

static void water_pause_reading(int src, const float* v)
{
    if (src != g_waterPauseLastSrc)
    {
        g_waterPauseLastSrc = src;
        g_waterPauseStill = 0;
        g_waterPauseMoved = 0;
    }
    else if (v[0] == g_waterPauseLast[0] && v[1] == g_waterPauseLast[1])
    {
        g_waterPauseStill++;
    }
    else
    {
        g_waterPauseStill = 0;
        g_waterPauseMoved = 1;
    }
    g_waterPauseLast[0] = v[0];
    g_waterPauseLast[1] = v[1];
    g_waterPaused = g_waterPauseMoved && g_waterPauseStill >= 3;
    if (g_waterPaused != g_waterPauseLogged)
    {
        g_waterPauseLogged = g_waterPaused;
        log_core(g_waterPaused ? "mgsvcs_core: water paused (Fox's water scroll stopped)" : "mgsvcs_core: water running");
    }
}

// Once per frame from the main water draw (b4 bound = that draw's material).
static void water_pause_probe(ID3D11DeviceContext* ctx, ID3D11Device* dev, int src)
{
    int i = g_waterPauseHead;
    g_waterPauseHead = (g_waterPauseHead + 1) % WATER_PAUSE_RING;
    if (g_waterPauseStage[i] == NULL)
    {
        D3D11_BUFFER_DESC bd = {};
        bd.ByteWidth = 32;   // row 0 (scroll: pause) + row 1 (xy: the wind direction)
        bd.Usage = D3D11_USAGE_STAGING;
        bd.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        if (FAILED(dev->CreateBuffer(&bd, NULL, &g_waterPauseStage[i])))
        {
            return;
        }
    }
    if (g_waterPauseSrc[i] != 0)
    {
        // written WATER_PAUSE_RING frames ago: done on the GPU unless it is far behind (then drop it)
        D3D11_MAPPED_SUBRESOURCE m = {};
        if (SUCCEEDED(ctx->Map(g_waterPauseStage[i], 0, D3D11_MAP_READ, D3D11_MAP_FLAG_DO_NOT_WAIT, &m)))
        {
            float v[8];
            memcpy(v, m.pData, sizeof(v));
            ctx->Unmap(g_waterPauseStage[i], 0);
            water_pause_reading(g_waterPauseSrc[i], v);
            if (g_waterPauseSrc[i] == 1 && v[4] * v[4] + v[5] * v[5] > 0.01f)
            {
                g_waterFoxWind[0] = v[4];   // the sea's material only (src 1)
                g_waterFoxWind[1] = v[5];
            }
        }
        g_waterPauseSrc[i] = 0;
    }
    ID3D11Buffer* mat = NULL;
    ctx->PSGetConstantBuffers(4, 1, &mat);
    if (mat != NULL)
    {
        D3D11_BUFFER_DESC md = {};
        mat->GetDesc(&md);
        if (md.ByteWidth >= 32)
        {
            D3D11_BOX box = { 0, 0, 0, 32, 1, 1 };
            ctx->CopySubresourceRegion(g_waterPauseStage[i], 0, 0, 0, 0, mat, 0, &box);
            g_waterPauseSrc[i] = src;
        }
        mat->Release();
    }
}

// ---- shader bytecode cache (water review 2026-10-11, consolidation step 1). Every launch compiled ~37 water shaders with
// D3DCompile at the first water draw (the near ocean shader alone takes 22 s with fxc). The bytecode is kept in mgsvcs_cache\
// (game folder, created at runtime; a rollback leaves it behind, harmless) under a key of the source text, every .hlsli in
// mgsvcs_shaders\ (includes resolve from there), the macros, the entry and the target: a redeploy or a changed include misses
// once, a warm launch compiles nothing. [water] shader_cache = 0 compiles every launch (as before).
static int g_waterShaderCache = 1;
static uint64_t g_waterIncludeHash = 0;
static int g_waterIncludeHashed = 0;
static int g_waterCompiled = 0;
static int g_waterCached = 0;
static double g_waterCompileMs = 0.0;

static uint64_t water_hash_more(uint64_t h, const void* data, size_t n)
{
    const unsigned char* p = (const unsigned char*)data;
    for (size_t i = 0; i < n; ++i)
    {
        h ^= p[i];
        h *= 1099511628211ULL;
    }
    return h;
}

// Hash of every include file (name + text), computed once per launch: any include change invalidates every cached shader.
static uint64_t water_include_hash(void)
{
    if (!g_waterIncludeHashed)
    {
        uint64_t h = 1469598103934665603ULL;
        WIN32_FIND_DATAA fd;
        HANDLE f = FindFirstFileA("mgsvcs_shaders\\*.hlsli", &fd);
        if (f != INVALID_HANDLE_VALUE)
        {
            do
            {
                char p[200];
                sprintf_s(p, sizeof(p), "mgsvcs_shaders\\%s", fd.cFileName);
                char* s = read_whole_file(p);
                h = water_hash_more(h, fd.cFileName, strlen(fd.cFileName));
                if (s != NULL)
                {
                    h = water_hash_more(h, s, strlen(s));
                    free(s);
                }
            } while (FindNextFileA(f, &fd));
            FindClose(f);
        }
        g_waterIncludeHash = h;
        g_waterIncludeHashed = 1;
    }
    return g_waterIncludeHash;
}

static ID3DBlob* water_cache_load(const char* path)
{
    HANDLE h = CreateFileA(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE)
    {
        return NULL;
    }
    DWORD size = GetFileSize(h, NULL);
    ID3DBlob* blob = NULL;
    if (size != INVALID_FILE_SIZE && size > 0 && size < 8 * 1024 * 1024 && SUCCEEDED(D3DCreateBlob(size, &blob)))
    {
        DWORD nread = 0;
        if (!ReadFile(h, blob->GetBufferPointer(), size, &nread, NULL) || nread != size)
        {
            blob->Release();
            blob = NULL;
        }
    }
    CloseHandle(h);
    return blob;
}

static void water_cache_store(const char* path, ID3DBlob* blob)
{
    CreateDirectoryA("mgsvcs_cache", NULL);
    HANDLE h = CreateFileA(path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE)
    {
        return;
    }
    DWORD nw = 0;
    WriteFile(h, blob->GetBufferPointer(), (DWORD)blob->GetBufferSize(), &nw, NULL);
    CloseHandle(h);
}

// One log line per prepare stage: what was compiled (and how long it took), what came from the cache.
static void water_log_compiles(const char* stage)
{
    char line[200];
    sprintf_s(line, sizeof(line), "mgsvcs_core: water shaders (%s): %d compiled in %.0f ms, %d from the cache", stage,
        g_waterCompiled, g_waterCompileMs, g_waterCached);
    log_core(line);
    g_waterCompiled = 0;
    g_waterCached = 0;
    g_waterCompileMs = 0.0;
}

static ID3DBlob* water_compile_entry(const char* file, const char* target, const D3D_SHADER_MACRO* macros, const char* entry)
{
    char path[160];
    char cpath[200];
    char* src;
    ID3DBlob* blob = NULL;
    ID3DBlob* err = NULL;
    sprintf_s(path, sizeof(path), "mgsvcs_shaders\\%s", file);
    src = read_whole_file(path);
    if (src == NULL)
    {
        char line[200];
        sprintf_s(line, sizeof(line), "mgsvcs_core: water missing %s", path);
        log_core(line);
        return NULL;
    }
    cpath[0] = 0;
    if (g_waterShaderCache)
    {
        uint64_t key = water_include_hash();
        key = water_hash_more(key, path, strlen(path));
        key = water_hash_more(key, src, strlen(src));
        key = water_hash_more(key, entry, strlen(entry));
        key = water_hash_more(key, target, strlen(target));
        for (const D3D_SHADER_MACRO* m = macros; m != NULL && m->Name != NULL; ++m)
        {
            key = water_hash_more(key, m->Name, strlen(m->Name));
            key = water_hash_more(key, "=", 1);
            if (m->Definition != NULL)
            {
                key = water_hash_more(key, m->Definition, strlen(m->Definition));
            }
        }
        sprintf_s(cpath, sizeof(cpath), "mgsvcs_cache\\water_%016llx.cso", (unsigned long long)key);
        blob = water_cache_load(cpath);
        if (blob != NULL)
        {
            g_waterCached++;
            free(src);
            return blob;
        }
    }
    double t0 = water_now();
    if (FAILED(D3DCompile(src, strlen(src), path, macros, D3D_COMPILE_STANDARD_FILE_INCLUDE, entry, target,
            D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &blob, &err)))
    {
        char line[200];
        sprintf_s(line, sizeof(line), "mgsvcs_core: water compile failed: %s", file);
        log_core(line);
        if (err != NULL)
        {
            log_core((const char*)err->GetBufferPointer());
        }
        blob = NULL;
    }
    else if (cpath[0] != 0 && blob != NULL)
    {
        water_cache_store(cpath, blob);
    }
    g_waterCompiled++;
    g_waterCompileMs += (water_now() - t0) * 1000.0;
    if (err != NULL)
    {
        err->Release();
    }
    free(src);
    return blob;
}

static ID3DBlob* water_compile(const char* file, const char* target, const D3D_SHADER_MACRO* macros)
{
    return water_compile_entry(file, target, macros, "main");
}

static ID3D11ComputeShader* water_cs_entry(ID3D11Device* dev, const char* file, const D3D_SHADER_MACRO* macros, const char* entry)
{
    ID3D11ComputeShader* cs = NULL;
    ID3DBlob* b = water_compile_entry(file, "cs_5_0", macros, entry);
    if (b != NULL)
    {
        g_inCreateMagenta = 1;
        if (FAILED(dev->CreateComputeShader(b->GetBufferPointer(), b->GetBufferSize(), NULL, &cs)))
        {
            cs = NULL;
        }
        g_inCreateMagenta = 0;
        b->Release();
    }
    return cs;
}

static ID3D11ComputeShader* water_cs(ID3D11Device* dev, const char* file, const D3D_SHADER_MACRO* macros)
{
    return water_cs_entry(dev, file, macros, "main");
}

static ID3D11PixelShader* water_ps(ID3D11Device* dev, const char* file)
{
    ID3D11PixelShader* ps = NULL;
    ID3DBlob* b = water_compile(file, "ps_5_0", NULL);
    if (b != NULL)
    {
        g_inCreateMagenta = 1;
        if (FAILED(dev->CreatePixelShader(b->GetBufferPointer(), b->GetBufferSize(), NULL, &ps)))
        {
            ps = NULL;
        }
        g_inCreateMagenta = 0;
        b->Release();
    }
    return ps;
}

static int water_make_array(ID3D11Device* dev, int idx, DXGI_FORMAT fmt, int mips)
{
    D3D11_TEXTURE2D_DESC td = {};
    td.Width = kWaterFftN;
    td.Height = kWaterFftN;
    td.MipLevels = mips ? 0 : 1;
    td.ArraySize = 3;
    td.Format = fmt;
    td.SampleDesc.Count = 1;
    td.Usage = D3D11_USAGE_DEFAULT;
    td.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS | (mips ? D3D11_BIND_RENDER_TARGET : 0);
    td.MiscFlags = mips ? D3D11_RESOURCE_MISC_GENERATE_MIPS : 0;
    if (FAILED(dev->CreateTexture2D(&td, NULL, &g_waterTex[idx])))
    {
        return 0;
    }
    D3D11_UNORDERED_ACCESS_VIEW_DESC ud = {};
    ud.Format = fmt;
    ud.ViewDimension = D3D11_UAV_DIMENSION_TEXTURE2DARRAY;
    ud.Texture2DArray.MipSlice = 0;
    ud.Texture2DArray.FirstArraySlice = 0;
    ud.Texture2DArray.ArraySize = 3;
    return SUCCEEDED(dev->CreateShaderResourceView(g_waterTex[idx], NULL, &g_waterSrv[idx])) &&
        SUCCEEDED(dev->CreateUnorderedAccessView(g_waterTex[idx], &ud, &g_waterUav[idx]));
}

static int water_prepare_locked(ID3D11Device* dev)
{
    if (g_waterReady || g_waterFailed)
    {
        return g_waterReady;
    }
    D3D_SHADER_MACRO vert[2] = { { "MGSVCS_FFT_VERTICAL", "1" }, { NULL, NULL } };
    int ok = 1;
    g_waterCsInit = water_cs(dev, "water_fft_init_cs.hlsl", NULL);
    g_waterCsSpec = water_cs(dev, "water_fft_spectrum_cs.hlsl", NULL);
    g_waterCsFftH = water_cs(dev, "water_fft_cs.hlsl", NULL);
    g_waterCsFftV = water_cs(dev, "water_fft_cs.hlsl", vert);
    g_waterCsAssemble = water_cs(dev, "water_fft_assemble_cs.hlsl", NULL);
    ok = g_waterCsInit && g_waterCsSpec && g_waterCsFftH && g_waterCsFftV && g_waterCsAssemble;
    g_waterOurPs[0] = water_ps(dev, "a0f7776719426909-ps_replace.hlsl");
    g_waterOurPs[1] = water_ps(dev, "30a362a39da5b301-ps_replace.hlsl");
    // slots 2..5 (v1 river shading, deprecated) are compiled by water_prepare_river_v1_locked when [water] river = 1
    ok = ok && g_waterOurPs[0] && g_waterOurPs[1];
    {
        ID3DBlob* b = water_compile("water_ocean_grid_vs.hlsl", "vs_5_0", NULL);
        if (b != NULL)
        {
            if (FAILED(dev->CreateVertexShader(b->GetBufferPointer(), b->GetBufferSize(), NULL, &g_waterGridVs)))
            {
                g_waterGridVs = NULL;
            }
            b->Release();
        }
    }
    if (ok)
    {
        ok = water_make_array(dev, kWH0, DXGI_FORMAT_R32G32B32A32_FLOAT, 0) &&
            water_make_array(dev, kWA0, DXGI_FORMAT_R32G32B32A32_FLOAT, 0) &&
            water_make_array(dev, kWB0, DXGI_FORMAT_R32G32B32A32_FLOAT, 0) &&
            water_make_array(dev, kWA1, DXGI_FORMAT_R32G32B32A32_FLOAT, 0) &&
            water_make_array(dev, kWB1, DXGI_FORMAT_R32G32B32A32_FLOAT, 0) &&
            water_make_array(dev, kWDisp, DXGI_FORMAT_R16G16B16A16_FLOAT, 1) &&
            water_make_array(dev, kWSlope, DXGI_FORMAT_R16G16B16A16_FLOAT, 1) &&
            water_make_array(dev, kWFoam0, DXGI_FORMAT_R16G16B16A16_FLOAT, 1) &&
            water_make_array(dev, kWFoam1, DXGI_FORMAT_R16G16B16A16_FLOAT, 1) &&
            water_make_array(dev, kWDeriv, DXGI_FORMAT_R16G16B16A16_FLOAT, 1);
    }
    if (ok)
    {
        D3D11_BUFFER_DESC bd = {};
        bd.ByteWidth = 16 * 16;   // g_waterCb and g_waterFftCb: 64 floats (cb arrays below are 64)
        bd.Usage = D3D11_USAGE_DEFAULT;
        bd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
        ok = SUCCEEDED(dev->CreateBuffer(&bd, NULL, &g_waterCb)) && SUCCEEDED(dev->CreateBuffer(&bd, NULL, &g_waterFftCb));
    }
    if (ok)
    {
        // Interaction field: optional (water works without it).
        int fok = 1;
        D3D11_TEXTURE2D_DESC td = {};
        td.Width = 256;
        td.Height = 256;
        td.MipLevels = 1;
        td.ArraySize = 1;
        td.SampleDesc.Count = 1;
        td.Usage = D3D11_USAGE_DEFAULT;
        td.Format = DXGI_FORMAT_R16G16B16A16_FLOAT;
        td.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS;
        g_waterCsField = water_cs(dev, "water_field_cs.hlsl", NULL);
        g_waterCsFieldCentre = water_cs_entry(dev, "water_field_cs.hlsl", NULL, "centre_main");
        fok = g_waterCsField != NULL && g_waterCsFieldCentre != NULL;
        for (int i = 0; i < 3 && fok; ++i)
        {
            fok = SUCCEEDED(dev->CreateTexture2D(&td, NULL, &g_waterFieldTex[i])) &&
                SUCCEEDED(dev->CreateShaderResourceView(g_waterFieldTex[i], NULL, &g_waterFieldSrv[i])) &&
                SUCCEEDED(dev->CreateUnorderedAccessView(g_waterFieldTex[i], NULL, &g_waterFieldUav[i]));
        }
        if (fok)
        {
            td.Format = DXGI_FORMAT_R32_UINT;
            td.BindFlags = D3D11_BIND_UNORDERED_ACCESS;
            fok = SUCCEEDED(dev->CreateTexture2D(&td, NULL, &g_waterFieldTex[3])) &&
                SUCCEEDED(dev->CreateUnorderedAccessView(g_waterFieldTex[3], NULL, &g_waterFieldUav[3]));
        }
        if (fok)
        {
            D3D11_TEXTURE2D_DESC wd = {};
            wd.Width = wd.Height = 256;
            wd.MipLevels = wd.ArraySize = 1;
            wd.Format = DXGI_FORMAT_R32_FLOAT;
            wd.SampleDesc.Count = 1;
            wd.BindFlags = D3D11_BIND_UNORDERED_ACCESS | D3D11_BIND_SHADER_RESOURCE;
            if (FAILED(dev->CreateTexture2D(&wd, NULL, &g_waterWetTex)) ||
                FAILED(dev->CreateUnorderedAccessView(g_waterWetTex, NULL, &g_waterWetUav)) ||
                FAILED(dev->CreateShaderResourceView(g_waterWetTex, NULL, &g_waterWetSrv)))
            {
                gi_release((IUnknown**)&g_waterWetSrv);   // optional: weathering keeps the fixed splash zone
                gi_release((IUnknown**)&g_waterWetUav);
            }
        }
        if (fok)
        {
            int init[2] = { 0x7fffffff, 0x7fffffff };
            D3D11_BUFFER_DESC bd = {};
            D3D11_SUBRESOURCE_DATA sd = {};
            D3D11_UNORDERED_ACCESS_VIEW_DESC ud = {};
            bd.ByteWidth = sizeof(init);
            bd.Usage = D3D11_USAGE_DEFAULT;
            bd.BindFlags = D3D11_BIND_UNORDERED_ACCESS;
            sd.pSysMem = init;
            ud.Format = DXGI_FORMAT_R32_SINT;
            ud.ViewDimension = D3D11_UAV_DIMENSION_BUFFER;
            ud.Buffer.NumElements = 2;
            fok = SUCCEEDED(dev->CreateBuffer(&bd, &sd, &g_waterCentreBuf)) &&
                SUCCEEDED(dev->CreateUnorderedAccessView(g_waterCentreBuf, &ud, &g_waterCentreUav));
        }
        if (fok)
        {
            D3D11_BUFFER_DESC bd = {};
            D3D11_UNORDERED_ACCESS_VIEW_DESC ud = {};
            bd.ByteWidth = 64 * 2 * 3 * 4;
            bd.Usage = D3D11_USAGE_DEFAULT;
            bd.BindFlags = D3D11_BIND_UNORDERED_ACCESS;
            ud.Format = DXGI_FORMAT_R32_UINT;
            ud.ViewDimension = D3D11_UAV_DIMENSION_BUFFER;
            ud.Buffer.NumElements = 64 * 2 * 3;
            fok = SUCCEEDED(dev->CreateBuffer(&bd, NULL, &g_waterFlowStateBuf)) &&
                SUCCEEDED(dev->CreateUnorderedAccessView(g_waterFlowStateBuf, &ud, &g_waterFlowStateUav));
            td.Format = DXGI_FORMAT_R32_UINT;
            td.BindFlags = D3D11_BIND_UNORDERED_ACCESS;
            fok = fok && SUCCEEDED(dev->CreateTexture2D(&td, NULL, &g_waterFlowVelTex)) &&
                SUCCEEDED(dev->CreateUnorderedAccessView(g_waterFlowVelTex, NULL, &g_waterFlowVelUav));
        }
        if (fok)
        {
            D3D11_BUFFER_DESC bd = {};
            bd.ByteWidth = 6 * 16;
            bd.Usage = D3D11_USAGE_DEFAULT;
            bd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
            fok = SUCCEEDED(dev->CreateBuffer(&bd, NULL, &g_waterFieldCb));
        }
        g_waterFieldReady = fok;
        log_core(fok ? "mgsvcs_core: water interaction field ready" : "mgsvcs_core: water interaction field failed (off)");
    }
    // the shallow-water simulation (v1b, deprecated) is prepared by water_prepare_swe_locked when [water] simulation = 1
    if (ok)
    {
        D3D11_RASTERIZER_DESC rd = {};
        rd.FillMode = D3D11_FILL_SOLID;
        rd.CullMode = D3D11_CULL_NONE;
        rd.DepthClipEnable = TRUE;
        ok = SUCCEEDED(dev->CreateRasterizerState(&rd, &g_waterRs));
    }
    water_log_compiles("FFT, ocean, grid, field");
    if (!ok)
    {
        g_waterFailed = 1;
        log_core("mgsvcs_core: water setup failed (water stays Fox)");
        return 0;
    }
    g_waterReady = 1;
    log_core(g_waterGridVs != NULL ? "mgsvcs_core: water ready (FFT, ocean, grid)" :
                                     "mgsvcs_core: water ready (FFT, ocean; no grid VS -> Fox tiles)");
    log_core("mgsvcs_core: water deferred until switched on: v1 river shading, v2 tessellation, shallow-water simulation");
    return 1;
}

// v1 river shading (deprecated, [water] river = 1; slots 2..5 = Fox's four river families): compiled the first time a river
// draws with it switched on, not at launch (water review 2026-10-11, consolidation step 1).
static int g_waterRiverV1Ready = 0;
static int g_waterRiverV1Failed = 0;

static int water_prepare_river_v1_locked(ID3D11Device* dev)
{
    if (g_waterRiverV1Ready || g_waterRiverV1Failed)
    {
        return g_waterRiverV1Ready;
    }
    g_waterOurPs[2] = water_ps(dev, "ac5ca67fc05aac36-ps_replace.hlsl");
    g_waterOurPs[3] = water_ps(dev, "b1c7dd688928e3c6-ps_replace.hlsl");
    g_waterOurPs[4] = water_ps(dev, "14fce022f2506642-ps_replace.hlsl");
    g_waterOurPs[5] = water_ps(dev, "f6eec3b1d0aefa41-ps_replace.hlsl");
    g_waterRiverV1Ready = g_waterOurPs[2] != NULL;
    g_waterRiverV1Failed = !g_waterRiverV1Ready;
    water_log_compiles("river v1 shading");
    if (!g_waterRiverV1Ready)
    {
        log_core("mgsvcs_core: water river v1 shader missing (river stays Fox)");
    }
    return g_waterRiverV1Ready;
}

// River shallow-water simulation (v1b, deprecated, [water] simulation = 1): four compute shaders and eight 512^2 textures,
// prepared the first time a river draws with it switched on.
static int g_waterSweFailed = 0;

static int water_prepare_swe_locked(ID3D11Device* dev)
{
    if (g_waterSweReady || g_waterSweFailed)
    {
        return g_waterSweReady;
    }
    int sok = 1;
    const DXGI_FORMAT fmts[8] = { DXGI_FORMAT_R32G32B32A32_FLOAT, DXGI_FORMAT_R32G32B32A32_FLOAT,
        DXGI_FORMAT_R16G16B16A16_FLOAT, DXGI_FORMAT_R16G16B16A16_FLOAT, DXGI_FORMAT_R16G16B16A16_FLOAT,
        DXGI_FORMAT_R32_UINT, DXGI_FORMAT_R32_UINT, DXGI_FORMAT_R32_UINT };
    g_waterCsSweObserve = water_cs_entry(dev, "water_swe_cs.hlsl", NULL, "observe_main");
    g_waterCsSweMerge = water_cs_entry(dev, "water_swe_cs.hlsl", NULL, "merge_main");
    g_waterCsSweSolve = water_cs_entry(dev, "water_swe_cs.hlsl", NULL, "main");
    g_waterCsSweCentre = water_cs_entry(dev, "water_swe_cs.hlsl", NULL, "centre_main");
    sok = g_waterCsSweObserve && g_waterCsSweMerge && g_waterCsSweSolve && g_waterCsSweCentre;
    for (int i = 0; i < 8 && sok; ++i)
    {
        D3D11_TEXTURE2D_DESC td = {};
        td.Width = 512;
        td.Height = 512;
        td.MipLevels = 1;
        td.ArraySize = 1;
        td.SampleDesc.Count = 1;
        td.Usage = D3D11_USAGE_DEFAULT;
        td.Format = fmts[i];
        td.BindFlags = D3D11_BIND_UNORDERED_ACCESS | (i < 5 ? D3D11_BIND_SHADER_RESOURCE : 0);
        g_waterSweTex[i] = NULL;
        g_waterSweUav[i] = NULL;
        sok = SUCCEEDED(dev->CreateTexture2D(&td, NULL, &g_waterSweTex[i])) &&
            SUCCEEDED(dev->CreateUnorderedAccessView(g_waterSweTex[i], NULL, &g_waterSweUav[i]));
        if (sok && i < 5)
        {
            sok = SUCCEEDED(dev->CreateShaderResourceView(g_waterSweTex[i], NULL, &g_waterSweSrv[i]));
        }
    }
    if (sok)
    {
        int init[2] = { 0x7fffffff, 0x7fffffff };
        D3D11_BUFFER_DESC bd = {};
        D3D11_SUBRESOURCE_DATA sd = {};
        D3D11_UNORDERED_ACCESS_VIEW_DESC ud = {};
        bd.ByteWidth = sizeof(init);
        bd.Usage = D3D11_USAGE_DEFAULT;
        bd.BindFlags = D3D11_BIND_UNORDERED_ACCESS;
        sd.pSysMem = init;
        ud.Format = DXGI_FORMAT_R32_SINT;
        ud.ViewDimension = D3D11_UAV_DIMENSION_BUFFER;
        ud.Buffer.NumElements = 2;
        sok = SUCCEEDED(dev->CreateBuffer(&bd, &sd, &g_waterSweCentreBuf)) &&
            SUCCEEDED(dev->CreateUnorderedAccessView(g_waterSweCentreBuf, &ud, &g_waterSweCentreUav));
    }
    if (sok)
    {
        D3D11_BUFFER_DESC bd = {};
        bd.ByteWidth = 4 * 16;
        bd.Usage = D3D11_USAGE_DEFAULT;
        bd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
        sok = SUCCEEDED(dev->CreateBuffer(&bd, NULL, &g_waterSweCb));
    }
    g_waterSweReady = sok;
    g_waterSweFailed = !sok;
    water_log_compiles("shallow-water simulation");
    log_core(sok ? "mgsvcs_core: water river simulation ready" : "mgsvcs_core: water river simulation failed (off)");
    return sok;
}

// The code hash of a shader: FNV-1a of its SHEX / SHDR chunk (the same for Fox's builds that differ only in debug info). 0 = none.
static uint64_t dxbc_code_hash(const void* bytecode, size_t length)
{
    const unsigned char* p = (const unsigned char*)bytecode;
    if (p == NULL || length < 32 || memcmp(p, "DXBC", 4) != 0)
    {
        return 0;
    }
    uint32_t n = *(const uint32_t*)(p + 28);
    for (uint32_t i = 0; i < n && 32 + (size_t)i * 4 + 4 <= length; ++i)
    {
        uint32_t off = *(const uint32_t*)(p + 32 + i * 4);
        if ((size_t)off + 8 > length)
        {
            break;
        }
        if (memcmp(p + off, "SHEX", 4) == 0 || memcmp(p + off, "SHDR", 4) == 0)
        {
            uint32_t sz = *(const uint32_t*)(p + off + 4);
            if ((size_t)off + 8 + sz > length)
            {
                break;
            }
            return fnv1a64(p + off + 8, sz);
        }
    }
    return 0;
}

// The water slot of a Fox pixel shader (either build), -1 = none.
static int water_fox_ps_slot(const void* ps)
{
    if (ps == NULL)
    {
        return -1;
    }
    for (int k = 0; k < kWaterSlots; ++k)
    {
        if (ps == g_waterFoxPs[k] || ps == g_waterFoxPs2[k] || ps == g_waterFoxPs3[k])
        {
            return k;
        }
    }
    return -1;
}

// Another build of the river VS (not the two known by their file hash).
static int water_is_river_vs_other(const void* vs)
{
    for (int i = 0; i < kWaterRiverVsOther; ++i)
    {
        if (vs != NULL && vs == g_waterRiverVsOther[i])
        {
            return 1;
        }
    }
    return 0;
}

// Called from HookCreatePixelShader for every Fox pixel shader.
static void water_on_create_ps(const void* bytecode, SIZE_T length, ID3D11PixelShader* ps)
{
    int slot = -1;
    uint64_t h;
    if (!water_armed() || bytecode == NULL || length == 0 || ps == NULL)
    {
        return;
    }
    h = fnv1a64(bytecode, (size_t)length);
    if (h == 0x8b4c56640bbdec9bULL || h == 0x433e697ab06b3eaaULL || h == 0x9bbc91adfb128cf6ULL || h == 0xe519156fc19a1d55ULL ||
        h == 0x31f6efcdbdf8253bULL)
    {
        // Fox liquid splash / spray particles (Liquid2Final, LiqSprt2Final, unnamed mist; recon 2026-10-05); e519 / 31f6 = other
        // builds of Liquid2Final / LiqSprt2Final (africa_water_shooting.rdc, 2026-10-16: the bullet splashes)
        int k = h == 0x8b4c56640bbdec9bULL ? 0 : (h == 0x433e697ab06b3eaaULL ? 1 : (h == 0x9bbc91adfb128cf6ULL ? 2 :
            (h == 0xe519156fc19a1d55ULL ? 3 : 4)));
        AcquireSRWLockExclusive(&g_waterLock);
        if (g_waterFoxSplashPs[k] != ps)
        {
            if (g_waterFoxSplashPs[k] != NULL)
            {
                g_waterFoxSplashPs[k]->Release();
            }
            g_waterFoxSplashPs[k] = ps;
            ps->AddRef();
        }
        ReleaseSRWLockExclusive(&g_waterLock);
        return;
    }
    if (h == kWaterRiverModelPsHash[0] || h == kWaterRiverModelPsHash[1])
    {
        int k = h == kWaterRiverModelPsHash[0] ? 0 : 1;
        AcquireSRWLockExclusive(&g_waterLock);
        if (g_waterRiverModelPs[k] != ps)
        {
            if (g_waterRiverModelPs[k] != NULL)
            {
                g_waterRiverModelPs[k]->Release();
            }
            g_waterRiverModelPs[k] = ps;
            ps->AddRef();
        }
        ReleaseSRWLockExclusive(&g_waterLock);
        log_core("mgsvcs_core: water captured river-model PS");
        return;
    }
    if (h == 0xd7138b85de8a18b7ULL || h == 0xecc2ed5838132f1aULL)
    {
        int r = h == 0xd7138b85de8a18b7ULL ? 0 : 1;
        AcquireSRWLockExclusive(&g_waterLock);
        if (g_waterRainPs[r] != ps)
        {
            if (g_waterRainPs[r] != NULL)
            {
                g_waterRainPs[r]->Release();
            }
            g_waterRainPs[r] = ps;
            ps->AddRef();
        }
        ReleaseSRWLockExclusive(&g_waterLock);
        log_core("mgsvcs_core: water captured Fox rain combine (weather)");
        return;
    }
    for (int k = 0; k < 4; ++k)
    {
        if (h != kWaterVolFogPsHash[k])
        {
            continue;
        }
        AcquireSRWLockExclusive(&g_waterLock);
        if (g_waterVolFogPs[k] != ps && !water_is_volfog(ps, k, 1))
        {
            if (g_waterVolFogPs[k] != NULL)
            {
                // keep the earlier object (the game may bind it); the oldest of three goes
                if (g_waterVolFogMore[k][2] != NULL)
                {
                    g_waterVolFogMore[k][2]->Release();
                }
                g_waterVolFogMore[k][2] = g_waterVolFogMore[k][1];
                g_waterVolFogMore[k][1] = g_waterVolFogMore[k][0];
                g_waterVolFogMore[k][0] = g_waterVolFogPs[k];
            }
            g_waterVolFogPs[k] = ps;
            ps->AddRef();
        }
        ReleaseSRWLockExclusive(&g_waterLock);
        log_core(k < 2 ? "mgsvcs_core: water captured Fox's volumetric-fog combine (ADR-0070)" :
            "mgsvcs_core: water captured Fox's volumetric-fog rain combine (ADR-0070)");
        return;
    }
    slot = -1;
    for (int k = 0; k < kWaterSlots; ++k)
    {
        if (h == kWaterSlotHash[k])
        {
            slot = k;
        }
    }
    if (slot < 0)
    {
        // ADR-0070 (2026-10-28): with Phantom FX the game draws Fox's ocean with another permutation of
        // Primitive_TppFourierOceanHQ (8562c7a855d9a206: other code, the same textures and constants as a0f7776719426909), so
        // the ocean was never ours at Mother Base (human: "Checked ocean mb, still not working"): kept as slot 0's other build
        static const uint64_t kOtherPermutation[][2] = { { 0x8562c7a855d9a206ULL, 0 } };
        for (size_t i = 0; i < sizeof(kOtherPermutation) / sizeof(kOtherPermutation[0]); ++i)
        {
            if (h != kOtherPermutation[i][0])
            {
                continue;
            }
            const int k = (int)kOtherPermutation[i][1];
            AcquireSRWLockExclusive(&g_waterLock);
            if (g_waterFoxPs3[k] != ps)
            {
                if (g_waterFoxPs3[k] != NULL)
                {
                    g_waterFoxPs3[k]->Release();
                }
                g_waterFoxPs3[k] = ps;
                ps->AddRef();
            }
            ReleaseSRWLockExclusive(&g_waterLock);
            char line[128];
            _snprintf_s(line, sizeof(line), _TRUNCATE, "mgsvcs_core: water captured %016llx (another permutation of %016llx, ADR-0070)",
                (unsigned long long)h, (unsigned long long)kWaterSlotHash[k]);
            log_core(line);
            return;
        }
        // Fox's other build of a water shader (same code, other debug info): kept beside the known one
        uint64_t code = dxbc_code_hash(bytecode, (size_t)length);
        for (int k = 0; k < kWaterSlots && code != 0; ++k)
        {
            if (code == g_waterSlotCode[k] || code == kWaterSlotCodeFixed[k])
            {
                AcquireSRWLockExclusive(&g_waterLock);
                if (g_waterFoxPs2[k] != ps)
                {
                    if (g_waterFoxPs2[k] != NULL)
                    {
                        g_waterFoxPs2[k]->Release();
                    }
                    g_waterFoxPs2[k] = ps;
                    ps->AddRef();
                }
                ReleaseSRWLockExclusive(&g_waterLock);
                char line[128];
                _snprintf_s(line, sizeof(line), _TRUNCATE, "mgsvcs_core: water captured %016llx (Fox's other build of %016llx)",
                    (unsigned long long)h, (unsigned long long)kWaterSlotHash[k]);
                log_core(line);
                break;
            }
        }
        return;
    }
    {
        uint64_t code = dxbc_code_hash(bytecode, (size_t)length);
        if (code != 0)
        {
            g_waterSlotCode[slot] = code;   // learned: the other build of this shader is recognised by it
        }
    }
    AcquireSRWLockExclusive(&g_waterLock);
    if (g_waterFoxPs[slot] != ps)
    {
        if (g_waterFoxPs[slot] != NULL)
        {
            g_waterFoxPs[slot]->Release();
        }
        g_waterFoxPs[slot] = ps;
        ps->AddRef();
    }
    ReleaseSRWLockExclusive(&g_waterLock);
    {
        char line[96];
        sprintf_s(line, sizeof(line), "mgsvcs_core: water captured %016llx", (unsigned long long)h);
        log_core(line);
    }
}

static void ocean2_caustic_params(float p[64]);   // mgsvcs_ocean2.h

static void water_fill_params(float p[64], float time)
{
    memset(p, 0, 64 * sizeof(float));
    p[0] = 31.0f;
    p[1] = time;
    p[2] = (float)g_waterDebug;
    p[3] = g_waterIntensity;
    p[4] = g_waterHeight;
    p[5] = g_waterChop;
    p[6] = g_waterDetail;
    p[7] = (float)(g_waterWaves3d && g_waterGridVs != NULL);
    p[8] = (float)g_waterSsr;
    p[9] = g_waterRefraction;
    p[10] = g_waterFoam;
    p[11] = g_waterSss;
    p[12] = g_waterGlitter;
    p[13] = g_waterClarity;
    p[14] = g_waterShore;
    p[15] = g_waterSpec;
    p[16] = 1000.0f;   // cascade 0 tile: long enough for 10-12 s swell (~190 m)
    p[17] = 37.0f;
    p[18] = 5.5f;
    p[19] = g_waterFadeEnd;
    ocean2_caustic_params(p);   // ocean v2: the leg caustics' fine ripples are v2's (tiles 1 and 2, slope scale)
    p[20] = (float)(g_waterInteract && g_waterFieldReady && g_waterLastField >= 0.0);
    p[21] = g_waterCaustics;
    p[22] = g_waterFieldDt;
    p[23] = kWaterFieldSize;
    p[24] = g_waterRiverFlow;
    p[25] = g_waterRiverFoam;
    p[26] = g_waterRiverClarity;
    p[27] = g_waterRipple;
    p[28] = g_waterFrameIndex;
    p[29] = (float)g_waterCopyThisFrame;
    p[30] = (float)g_waterFftValid;
    p[31] = 0.0f;
    p[32] = (float)(g_waterSwe && g_waterSweReady && g_waterLastSwe >= 0.0);
    p[33] = kWaterSweSize;
    p[34] = kWaterSweCell;
    p[35] = g_waterSweFlowMap;
    p[36] = g_waterSweWaves;
    p[37] = g_waterSweFoam;
    // 3D rivers (water_river_tess.hlsli): g_w9.zw, g_w10, g_w11. The hull shader tessellates only when this is > 0:
    // river v3 needs the subdivision even with the v2 noise amplitude at 0.
    p[38] = (river3_surface_ready() && g_waterRiverWaveAmp < 0.001f) ? 0.001f : g_waterRiverWaveAmp;
    p[39] = g_waterRiverTessPx;
    p[40] = (float)g_waterRiver3dDebug;
    p[42] = kWaterRiverFlowSize;
    p[43] = (float)g_waterRiverFlowValid;
    p[44] = g_waterRiverFlowSpeed;
    p[45] = g_waterRiverWaveScale;
    p[46] = (float)g_waterReflOcclusion;   // g_w11.z
    p[47] = g_waterRiverWetSrv != NULL ? g_river3Wet : 0.0f;   // g_w11.w: river wet banks in the combine (strength; 0 = none)
    p[41] = g_waterFoamSharp;              // g_w10.y
    p[48] = g_waterRiverInteractHeight;   // g_w12: interaction field -> 3D river surface
    p[49] = (float)(g_waterRiverInteract && g_waterInteract && g_waterFieldReady && g_waterRiverFieldRan);
    p[50] = g_waterWeathering;
    p[51] = (float)g_waterOceanObstacles;
    // g_w13.x: caustics in the combine (water_caustics.hlsli); readers test > 0.5, the caustics also read bit flags on top
    // (2 river sync, 4 river waves, 8 our lighting for the reflected light, 16 keep the old boost)
    p[52] = (g_waterSurfRan && g_waterCausticLight) ? (float)(1 + (g_waterCaRiverSync ? 2 : 0) + (g_waterCaRiverWaves ? 4 : 0) +
        (g_waterCaReflSync ? 8 : 0) + (g_waterCaReflBoost ? 16 : 0)) : 0.0f;
    p[53] = g_waterSeaRecent ? g_waterDepthScale : 0.0f;   // g_w13.y: ocean present, value = depth scale
    p[54] = g_waterCausticUnder;
    p[55] = g_waterCausticReflect;
    p[56] = g_waterAbsorb[0];                  // g_w14: absorption a (1/m, RGB), w = physical body colour on
    p[57] = g_waterAbsorb[1];
    p[58] = g_waterAbsorb[2];
    p[59] = (float)g_waterPhysBody;
    p[60] = g_waterScatter[0];                 // g_w15: scattering b (1/m, RGB), w = body brightness
    p[61] = g_waterScatter[1];
    p[62] = g_waterScatter[2];
    p[63] = g_waterBodyBright;
    if (g_waterCausticLight && g_waterSurfRan)
    {
        p[21] = 0.0f;   // the in-water caustics of our ocean / river shaders would double them
    }
}

// Rain level eases toward 1 while Fox's rain combine is drawn (storm builds), back to 0 after it stops.
static void water_weather_update(void)
{
    double now = water_now();
    float dt = g_waterWeatherT < 0.0 ? 0.0f : (float)(now - g_waterWeatherT);
    dt = dt < 0.0f ? 0.0f : (dt > 0.5f ? 0.5f : dt);
    g_waterWeatherT = now;
    float target = (now - g_waterRainSeen) < 1.5 ? 1.0f : 0.0f;
    float tau = target > g_waterRainLevel ? 15.0f : 25.0f;
    g_waterRainLevel += (target - g_waterRainLevel) * (dt / tau > 1.0f ? 1.0f : dt / tau);
}

// Weather the water uses: the game's (rain seen from Fox's rain combine) or the test preset chosen in the menu.
static float water_eff_rain(void)
{
    static const float kTest[4] = { 0.0f, 0.1f, 0.7f, 1.0f };
    return g_waterWeather ? g_waterRainLevel : kTest[g_waterWeatherTest & 3];
}

static float water_eff_cloud(void)
{
    static const float kTest[4] = { 0.0f, 0.6f, 0.8f, 1.0f };
    return g_waterWeather ? 0.3f : kTest[g_waterWeatherTest & 3];
}

// Wind speed factor: rain storms blow harder (x1.6 at full rain), plus slow gusts (two incommensurate periods,
// 47 s and 83 s, +-20%). The spectrum is rebuilt every frame and the phases are continuous, so waves grow and
// calm smoothly.
static float water_weather_wind_factor(float time)
{
    if (!g_waterWeather && g_waterWeatherTest == 0)
    {
        return 1.0f;
    }
    water_weather_update();
    float gust = 1.0f + 0.12f * sinf(time * 6.2831853f / 47.0f) + 0.08f * sinf(time * 6.2831853f / 83.0f + 1.3f);
    return (1.0f + 0.6f * water_eff_rain()) * gust;
}

// FFT for this frame, on ctx. Saves and restores every CS binding it touches.
static void water_run_fft(ID3D11DeviceContext* ctx, float time, float dt)
{
    ID3D11Buffer* foxMat = NULL;     // Fox's ocean VS material at this draw (wind direction)
    ID3D11Buffer* oldCb4 = NULL;
    ID3D11ComputeShader* oldCs = NULL;
    ID3D11ClassInstance* oldInst[16];
    UINT oldInstCount = 16;
    ID3D11Buffer* oldCb13 = NULL;
    ID3D11ShaderResourceView* oldSrv[3] = { NULL, NULL, NULL };
    ID3D11UnorderedAccessView* oldUav[3] = { NULL, NULL, NULL };
    ID3D11ShaderResourceView* nullSrv[3] = { NULL, NULL, NULL };
    ID3D11UnorderedAccessView* nullUav[3] = { NULL, NULL, NULL };
    float cb[64];   // whole g_waterFftCb (UpdateSubresource copies its full size)
    float key[8];
    const float pi = 3.14159265f;
    float L0 = 1000.0f, L1 = 37.0f, L2 = 5.5f;   // cascade 0: 1 km (swell, fewer repeats), 3.9 m cells
    float dirRad = g_waterWindDir * pi / 180.0f;

    memset(cb, 0, sizeof(cb));
    cb[0] = L0; cb[1] = L1; cb[2] = L2; cb[3] = 1337.0f;
    cb[4] = cosf(dirRad); cb[5] = sinf(dirRad); cb[6] = g_waterWind * water_weather_wind_factor(time); cb[7] = g_waterFetch;
    // bands: cascade 0 up to k 0.6 (wavelengths > 10.5 m, below its 3.9 m-cell Nyquist), cascade 1 to 2pi/L2*6
    cb[8] = 0.0f; cb[9] = 0.6f; cb[10] = 2.0f * pi / L2 * 6.0f; cb[11] = 1e6f;
    cb[12] = g_waterSpread; cb[13] = g_waterSwell; cb[14] = 0.01f; cb[15] = 1.0f;
    cb[16] = time; cb[17] = 256.0f; cb[18] = dt;
    cb[20] = g_waterHeight; cb[21] = g_waterChop; cb[22] = g_waterFoamBias; cb[23] = g_waterFoamDecay;
    cb[24] = g_waterFoamPersist; cb[25] = g_waterFoam > 0.0f ? 1.0f : 0.0f;
    cb[26] = (float)g_waterFollowWind;
    cb[27] = water_eff_cloud();   // cloud cover -> wind (GPU, from Fox's ocean material)
    cb[28] = g_waterSwellPeriod;
    cb[29] = g_waterSwellDir;
    ctx->UpdateSubresource(g_waterFftCb, 0, NULL, cb, 0, 0);

    ctx->CSGetShader(&oldCs, oldInst, &oldInstCount);
    ctx->CSGetConstantBuffers(13, 1, &oldCb13);
    ctx->CSGetConstantBuffers(4, 1, &oldCb4);
    ctx->VSGetConstantBuffers(4, 1, &foxMat);
    ctx->CSSetConstantBuffers(4, 1, &foxMat);
    ctx->CSGetShaderResources(0, 3, oldSrv);
    ctx->CSGetUnorderedAccessViews(0, 3, oldUav);
    ctx->CSSetConstantBuffers(13, 1, &g_waterFftCb);
    ctx->CSSetShaderResources(0, 3, nullSrv);

    key[0] = g_waterWind; key[1] = g_waterWindDir; key[2] = g_waterFetch; key[3] = g_waterSpread; key[4] = g_waterSwell; key[5] = 1.0f;
    key[6] = g_waterSwellPeriod; key[7] = g_waterSwellDir;
    // Following the game's wind: rebuild every frame (cheap, ~0.02 ms; the CPU cannot see the value).
    if (!g_waterH0Valid || g_waterFollowWind || memcmp(key, g_waterH0Key, sizeof(key)) != 0)
    {
        ctx->CSSetShader(g_waterCsInit, NULL, 0);
        ctx->CSSetUnorderedAccessViews(0, 1, &g_waterUav[kWH0], NULL);
        ctx->Dispatch(kWaterFftN / 8, kWaterFftN / 8, 3);
        ctx->CSSetUnorderedAccessViews(0, 3, nullUav, NULL);
        memcpy(g_waterH0Key, key, sizeof(key));
        g_waterH0Valid = 1;
    }
    {
        ID3D11UnorderedAccessView* u[2] = { g_waterUav[kWA0], g_waterUav[kWB0] };
        ctx->CSSetShader(g_waterCsSpec, NULL, 0);
        ctx->CSSetShaderResources(0, 1, &g_waterSrv[kWH0]);
        ctx->CSSetUnorderedAccessViews(0, 2, u, NULL);
        ctx->Dispatch(kWaterFftN / 8, kWaterFftN / 8, 3);
        ctx->CSSetUnorderedAccessViews(0, 3, nullUav, NULL);
        ctx->CSSetShaderResources(0, 3, nullSrv);
    }
    {
        ID3D11ShaderResourceView* s[2] = { g_waterSrv[kWA0], g_waterSrv[kWB0] };
        ID3D11UnorderedAccessView* u[2] = { g_waterUav[kWA1], g_waterUav[kWB1] };
        ctx->CSSetShader(g_waterCsFftH, NULL, 0);
        ctx->CSSetShaderResources(0, 2, s);
        ctx->CSSetUnorderedAccessViews(0, 2, u, NULL);
        ctx->Dispatch(1, kWaterFftN, 3);
        ctx->CSSetUnorderedAccessViews(0, 3, nullUav, NULL);
        ctx->CSSetShaderResources(0, 3, nullSrv);
    }
    {
        ID3D11ShaderResourceView* s[2] = { g_waterSrv[kWA1], g_waterSrv[kWB1] };
        ID3D11UnorderedAccessView* u[2] = { g_waterUav[kWA0], g_waterUav[kWB0] };
        ctx->CSSetShader(g_waterCsFftV, NULL, 0);
        ctx->CSSetShaderResources(0, 2, s);
        ctx->CSSetUnorderedAccessViews(0, 2, u, NULL);
        ctx->Dispatch(1, kWaterFftN, 3);
        ctx->CSSetUnorderedAccessViews(0, 3, nullUav, NULL);
        ctx->CSSetShaderResources(0, 3, nullSrv);
    }
    {
        int prev = g_waterFoamPing ? kWFoam1 : kWFoam0;
        int next = g_waterFoamPing ? kWFoam0 : kWFoam1;
        static int foamCleared = 0;
        if (!foamCleared)
        {
            // remembered foam starts at "none" (0 would sit right at the threshold: lace everywhere for seconds)
            const FLOAT none[4] = { -1.0f, -1.0f, -1.0f, -1.0f };
            ctx->ClearUnorderedAccessViewFloat(g_waterUav[kWFoam0], none);
            ctx->ClearUnorderedAccessViewFloat(g_waterUav[kWFoam1], none);
            foamCleared = 1;
        }
        ID3D11ShaderResourceView* s[3] = { g_waterSrv[kWA0], g_waterSrv[kWB0], g_waterSrv[prev] };
        ID3D11UnorderedAccessView* u[4] = { g_waterUav[kWDisp], g_waterUav[kWSlope], g_waterUav[next], g_waterUav[kWDeriv] };
        ID3D11UnorderedAccessView* nullUav4[4] = { NULL, NULL, NULL, NULL };
        ctx->CSSetShader(g_waterCsAssemble, NULL, 0);
        ctx->CSSetShaderResources(0, 3, s);
        ctx->CSSetUnorderedAccessViews(0, 4, u, NULL);
        ctx->Dispatch(kWaterFftN / 8, kWaterFftN / 8, 3);
        ctx->CSSetUnorderedAccessViews(0, 4, nullUav4, NULL);
        ctx->CSSetShaderResources(0, 3, nullSrv);
        g_waterFoamPing ^= 1;
        ctx->GenerateMips(g_waterSrv[next]);
    }
    ctx->GenerateMips(g_waterSrv[kWDisp]);
    ctx->GenerateMips(g_waterSrv[kWSlope]);
    ctx->GenerateMips(g_waterSrv[kWDeriv]);

    ctx->CSSetShader(oldCs, oldInst, oldInstCount);
    ctx->CSSetConstantBuffers(13, 1, &oldCb13);
    ctx->CSSetConstantBuffers(4, 1, &oldCb4);
    gi_release((IUnknown**)&oldCb4);
    gi_release((IUnknown**)&foxMat);
    ctx->CSSetShaderResources(0, 3, oldSrv);
    ctx->CSSetUnorderedAccessViews(0, 3, oldUav, NULL);
    if (oldCs != NULL)
    {
        oldCs->Release();
    }
    for (UINT i = 0; i < oldInstCount && i < 16; ++i)
    {
        if (oldInst[i] != NULL)
        {
            oldInst[i]->Release();
        }
    }
    gi_release((IUnknown**)&oldCb13);
    for (int i = 0; i < 3; ++i)
    {
        gi_release((IUnknown**)&oldSrv[i]);
        gi_release((IUnknown**)&oldUav[i]);
    }
    g_waterFftValid = 1;
}

// Interaction field step (previous frame's marks -> waves, foam). sceneCb = Fox cPSScene (eye position).
static void water_run_field(ID3D11DeviceContext* ctx, ID3D11Buffer* sceneCb, float dt)
{
    ID3D11ComputeShader* oldCs = NULL;
    ID3D11ClassInstance* oldInst[16];
    UINT oldInstCount = 16;
    ID3D11Buffer* oldCb[2] = { NULL, NULL };   // b2, b13
    ID3D11ShaderResourceView* oldSrv = NULL;
    ID3D11ShaderResourceView* oldSrv1 = NULL;
    ID3D11SamplerState* oldSmp0 = NULL;
    ID3D11UnorderedAccessView* oldUav[5] = { NULL, NULL, NULL, NULL, NULL };
    ID3D11UnorderedAccessView* nullUav[5] = { NULL, NULL, NULL, NULL, NULL };
    ID3D11ShaderResourceView* nullSrv = NULL;
    float cb[24];
    int prev = g_waterFieldPing;
    int next = prev ^ 1;
    cb[0] = kWaterFieldSize / 256.0f;
    cb[1] = 0.12f;          // wave speed^2 (cells per step, < 0.5 for stability)
    cb[2] = 0.985f;         // damping per step
    cb[3] = dt;
    cb[4] = 0.25f;          // obstacle push
    cb[5] = 1.0f;           // foam from obstacles
    cb[6] = 3.0f;           // foam decay (s)
    cb[7] = g_waterRipple;  // ripple slope scale
    cb[8] = (float)g_waterFieldRiverMode;   // marks from water_river_obstacle_cs (3D rivers)
    cb[9] = 0.15f;          // bow wave: current piling up against rocks / legs
    cb[10] = water_eff_rain() * g_waterRainRipples;   // rain drops on the water
    cb[11] = g_waterFrameIndex;
    cb[12] = 1000.0f; cb[13] = 37.0f; cb[14] = 5.5f;   // FFT cascades (water_run_fft)
    cb[15] = (g_waterFieldOceanImpact && g_waterFftValid) ? 1.0f : 0.0f;
    cb[16] = g_waterHeight;
    cb[17] = g_waterImpactFoam;
    cb[18] = 0.08f;   // impact push (m/s per crest)
    cb[19] = (g_waterFieldOceanImpact && g_waterSprayReady) ? g_waterSpray : 0.0f;
    cb[20] = cosf(g_waterWindDir * 3.14159265f / 180.0f);   // wave direction (as water_run_fft), for impacts
    cb[21] = sinf(g_waterWindDir * 3.14159265f / 180.0f);
    cb[22] = (float)g_waterFollowWind;   // then Fox's wind from its ocean material (b4)
    cb[23] = g_waterWetDry * 0.01f * (1.0f - water_eff_rain());   // wet walls dry (m/s): not in rain
    ctx->UpdateSubresource(g_waterFieldCb, 0, NULL, cb, 0, 0);
    ID3D11Buffer* oldCb4 = NULL;
    ID3D11Buffer* foxMat = NULL;
    ctx->CSGetConstantBuffers(4, 1, &oldCb4);
    ctx->VSGetConstantBuffers(4, 1, &foxMat);   // at the ocean draw: Fox's ocean material (wind)
    ctx->CSSetConstantBuffers(4, 1, &foxMat);

    ctx->CSGetShader(&oldCs, oldInst, &oldInstCount);
    ctx->CSGetConstantBuffers(2, 1, &oldCb[0]);
    ctx->CSGetConstantBuffers(13, 1, &oldCb[1]);
    ctx->CSGetShaderResources(0, 1, &oldSrv);
    ctx->CSGetShaderResources(1, 1, &oldSrv1);
    ctx->CSGetSamplers(0, 1, &oldSmp0);
    ctx->CSGetUnorderedAccessViews(0, 5, oldUav);

    {
        ID3D11UnorderedAccessView* u[5] = { g_waterFieldUav[next], g_waterFieldUav[2], g_waterFieldUav[3], g_waterCentreUav,
            g_waterFlowVelUav };
        ctx->CSSetConstantBuffers(2, 1, &sceneCb);
        ctx->CSSetConstantBuffers(13, 1, &g_waterFieldCb);
        ctx->CSSetShaderResources(0, 1, &g_waterFieldSrv[prev]);
        ID3D11ShaderResourceView* fft = g_waterFftValid ? g_waterSrv[kWDisp] : NULL;
        ctx->CSSetShaderResources(1, 1, &fft);
        if (g_waterFieldOceanImpact && g_waterWetUav != NULL)
        {
            if (!g_waterWetCleared)
            {
                const FLOAT dry[4] = { -1e4f, -1e4f, -1e4f, -1e4f };
                ctx->ClearUnorderedAccessViewFloat(g_waterWetUav, dry);
                g_waterWetCleared = 1;
            }
            ctx->CSSetUnorderedAccessViews(7, 1, &g_waterWetUav, NULL);
        }
        if (g_waterFieldOceanImpact && g_waterSprayReady)
        {
            ID3D11UnorderedAccessView* su[2] = { g_waterSprayUav, g_waterSprayCountUav };
            ctx->CSSetUnorderedAccessViews(5, 2, su, NULL);
            ID3D11Buffer* sea = g_waterSeaCb;
            ctx->CSSetConstantBuffers(5, 1, &sea);
        }
        ctx->CSSetSamplers(0, 1, &g_waterWrapSmp);
        ctx->CSSetUnorderedAccessViews(0, 5, u, NULL);
        ctx->CSSetShader(g_waterCsField, NULL, 0);
        ctx->Dispatch(256 / 8, 256 / 8, 1);
        ctx->CSSetShader(g_waterCsFieldCentre, NULL, 0);
        ctx->Dispatch(1, 1, 1);
    }
    ctx->CSSetUnorderedAccessViews(0, 5, nullUav, NULL);
    {
        ID3D11UnorderedAccessView* nu[3] = { NULL, NULL, NULL };
        ctx->CSSetUnorderedAccessViews(5, 3, nu, NULL);
    }
    ctx->CSSetShaderResources(0, 1, &nullSrv);
    ctx->CSSetConstantBuffers(4, 1, &oldCb4);
    gi_release((IUnknown**)&oldCb4);
    gi_release((IUnknown**)&foxMat);
    g_waterFieldPing = next;

    ctx->CSSetShader(oldCs, oldInst, oldInstCount);
    ctx->CSSetConstantBuffers(2, 1, &oldCb[0]);
    ctx->CSSetConstantBuffers(13, 1, &oldCb[1]);
    ctx->CSSetShaderResources(0, 1, &oldSrv);
    ctx->CSSetShaderResources(1, 1, &oldSrv1);
    ctx->CSSetSamplers(0, 1, &oldSmp0);
    gi_release((IUnknown**)&oldSrv1);
    gi_release((IUnknown**)&oldSmp0);
    ctx->CSSetUnorderedAccessViews(0, 5, oldUav, NULL);
    if (oldCs != NULL)
    {
        oldCs->Release();
    }
    for (UINT i = 0; i < oldInstCount && i < 16; ++i)
    {
        if (oldInst[i] != NULL)
        {
            oldInst[i]->Release();
        }
    }
    gi_release((IUnknown**)&oldCb[0]);
    gi_release((IUnknown**)&oldCb[1]);
    gi_release((IUnknown**)&oldSrv);
    for (int i = 0; i < 5; ++i)
    {
        gi_release((IUnknown**)&oldUav[i]);
    }
}

// River simulation step for this frame (W9). depth = Fox's scene depth bound to the river PS (t13).
static void water_run_swe(ID3D11DeviceContext* ctx, ID3D11Buffer* sceneCb, ID3D11ShaderResourceView* depth, float dt)
{
    ID3D11ComputeShader* oldCs = NULL;
    ID3D11ClassInstance* oldInst[16];
    UINT oldInstCount = 16;
    ID3D11Buffer* oldCb[2] = { NULL, NULL };
    ID3D11ShaderResourceView* oldSrv[3] = { NULL, NULL, NULL };
    ID3D11UnorderedAccessView* oldUav[7] = { NULL, NULL, NULL, NULL, NULL, NULL, NULL };
    ID3D11UnorderedAccessView* nu[7] = { NULL, NULL, NULL, NULL, NULL, NULL, NULL };
    ID3D11ShaderResourceView* ns[3] = { NULL, NULL, NULL };
    UINT dw = 2560, dh = 1440;
    {
        ID3D11Resource* r = NULL;
        ID3D11Texture2D* t = NULL;
        depth->GetResource(&r);
        if (r != NULL && SUCCEEDED(r->QueryInterface(__uuidof(ID3D11Texture2D), (void**)&t)) && t != NULL)
        {
            D3D11_TEXTURE2D_DESC d;
            t->GetDesc(&d);
            dw = d.Width;
            dh = d.Height;
            t->Release();
        }
        if (r != NULL)
        {
            r->Release();
        }
    }
    float cb[16] = { kWaterSweCell, dt * 0.5f, 9.81f, (float)dw, (float)dh, 1.5f, 0.6f, 0.05f,
        1.0f, 0.6f, 4.0f, 1.5f, 2.5f, 1.8f, g_waterFrameIndex, 1.0f };
    ctx->UpdateSubresource(g_waterSweCb, 0, NULL, cb, 0, 0);

    ctx->CSGetShader(&oldCs, oldInst, &oldInstCount);
    ctx->CSGetConstantBuffers(2, 1, &oldCb[0]);
    ctx->CSGetConstantBuffers(13, 1, &oldCb[1]);
    ctx->CSGetShaderResources(0, 3, oldSrv);
    ctx->CSGetUnorderedAccessViews(0, 7, oldUav);
    ctx->CSSetConstantBuffers(2, 1, &sceneCb);
    ctx->CSSetConstantBuffers(13, 1, &g_waterSweCb);
    ctx->CSSetShaderResources(0, 3, ns);

    int ter = g_waterSweTer;
    int st = g_waterSweSt;
    {   // observe: depth -> bed marks (band around the known surface from terrain[ter])
        ID3D11ShaderResourceView* s[3] = { g_waterSweSrv[ter], NULL, depth };
        ID3D11UnorderedAccessView* u[7] = { NULL, NULL, g_waterSweUav[5], NULL, NULL, NULL, NULL };
        ctx->CSSetShaderResources(0, 3, s);
        ctx->CSSetUnorderedAccessViews(0, 7, u, NULL);
        ctx->CSSetShader(g_waterCsSweObserve, NULL, 0);
        ctx->Dispatch((dw / 2 + 7) / 8, (dh / 2 + 7) / 8, 1);
        ctx->CSSetUnorderedAccessViews(0, 7, nu, NULL);
        ctx->CSSetShaderResources(0, 3, ns);
    }
    {   // merge: terrain[ter] -> terrain[ter^1], clears marks, resets wrapped state[st]
        ID3D11UnorderedAccessView* u[7] = { g_waterSweUav[ter ^ 1], g_waterSweUav[2 + st], g_waterSweUav[5], g_waterSweUav[6],
            g_waterSweUav[7], NULL, g_waterSweCentreUav };
        ctx->CSSetShaderResources(0, 1, &g_waterSweSrv[ter]);
        ctx->CSSetUnorderedAccessViews(0, 7, u, NULL);
        ctx->CSSetShader(g_waterCsSweMerge, NULL, 0);
        ctx->Dispatch(512 / 8, 512 / 8, 1);
        ctx->CSSetUnorderedAccessViews(0, 7, nu, NULL);
        ctx->CSSetShaderResources(0, 3, ns);
        ter ^= 1;
    }
    for (int k = 0; k < 2; ++k)
    {   // two solver steps: state[st] -> state[st^1], shading output
        ID3D11ShaderResourceView* s[2] = { g_waterSweSrv[ter], g_waterSweSrv[2 + st] };
        ID3D11UnorderedAccessView* u[7] = { NULL, g_waterSweUav[2 + (st ^ 1)], NULL, NULL, NULL, g_waterSweUav[4], NULL };
        ctx->CSSetShaderResources(0, 2, s);
        ctx->CSSetUnorderedAccessViews(0, 7, u, NULL);
        ctx->CSSetShader(g_waterCsSweSolve, NULL, 0);
        ctx->Dispatch(512 / 8, 512 / 8, 1);
        ctx->CSSetUnorderedAccessViews(0, 7, nu, NULL);
        ctx->CSSetShaderResources(0, 3, ns);
        st ^= 1;
    }
    {
        ID3D11UnorderedAccessView* u[7] = { NULL, NULL, NULL, NULL, NULL, NULL, g_waterSweCentreUav };
        ctx->CSSetUnorderedAccessViews(0, 7, u, NULL);
        ctx->CSSetShader(g_waterCsSweCentre, NULL, 0);
        ctx->Dispatch(1, 1, 1);
        ctx->CSSetUnorderedAccessViews(0, 7, nu, NULL);
    }
    g_waterSweTer = ter;
    g_waterSweSt = st;
    if (g_waterDumpState == 1)
    {
        ID3D11Texture2D* src[4] = { g_waterSweTex[ter], g_waterSweTex[2 + st], g_waterSweTex[4],
            g_waterFieldReady ? g_waterFieldTex[2] : NULL };
        ID3D11Device* dev = NULL;
        ctx->GetDevice(&dev);
        for (int i = 0; i < 4 && dev != NULL; ++i)
        {
            if (src[i] == NULL)
            {
                continue;
            }
            if (g_waterDumpStaging[i] == NULL)
            {
                D3D11_TEXTURE2D_DESC d;
                src[i]->GetDesc(&d);
                d.BindFlags = 0;
                d.Usage = D3D11_USAGE_STAGING;
                d.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
                d.MiscFlags = 0;
                dev->CreateTexture2D(&d, NULL, &g_waterDumpStaging[i]);
            }
            if (g_waterDumpStaging[i] != NULL)
            {
                ctx->CopyResource(g_waterDumpStaging[i], src[i]);
            }
        }
        if (dev != NULL)
        {
            dev->Release();
        }
        g_waterDumpFrame = g_waterFrameIndex;
        g_waterDumpState = 2;
        log_core("mgsvcs_core: water dump copied (writing in ~10 frames)");
    }

    ctx->CSSetShader(oldCs, oldInst, oldInstCount);
    ctx->CSSetConstantBuffers(2, 1, &oldCb[0]);
    ctx->CSSetConstantBuffers(13, 1, &oldCb[1]);
    ctx->CSSetShaderResources(0, 3, oldSrv);
    ctx->CSSetUnorderedAccessViews(0, 7, oldUav, NULL);
    if (oldCs != NULL)
    {
        oldCs->Release();
    }
    for (UINT i = 0; i < oldInstCount && i < 16; ++i)
    {
        if (oldInst[i] != NULL)
        {
            oldInst[i]->Release();
        }
    }
    gi_release((IUnknown**)&oldCb[0]);
    gi_release((IUnknown**)&oldCb[1]);
    for (int i = 0; i < 3; ++i)
    {
        gi_release((IUnknown**)&oldSrv[i]);
    }
    for (int i = 0; i < 7; ++i)
    {
        gi_release((IUnknown**)&oldUav[i]);
    }
}

// Copy of the current colour target 0 (the frame so far, without water) for refraction / SSR.
static int water_copy_scene(ID3D11DeviceContext* ctx, ID3D11Device* dev)
{
    ID3D11RenderTargetView* rtv = NULL;
    ID3D11Resource* res = NULL;
    ID3D11Texture2D* tex = NULL;
    D3D11_TEXTURE2D_DESC td = {};
    D3D11_RENDER_TARGET_VIEW_DESC rd = {};
    int ok = 0;
    ctx->OMGetRenderTargets(1, &rtv, NULL);
    if (rtv == NULL)
    {
        return 0;
    }
    rtv->GetDesc(&rd);
    rtv->GetResource(&res);
    if (res != NULL && SUCCEEDED(res->QueryInterface(__uuidof(ID3D11Texture2D), (void**)&tex)) && tex != NULL)
    {
        tex->GetDesc(&td);
        if (td.SampleDesc.Count == 1 && td.ArraySize == 1)
        {
            if (g_waterCopyTex == NULL || td.Width != g_waterCopyW || td.Height != g_waterCopyH || td.Format != g_waterCopyFmt)
            {
                D3D11_TEXTURE2D_DESC cd = td;
                D3D11_SHADER_RESOURCE_VIEW_DESC sd = {};
                gi_release((IUnknown**)&g_waterCopySrv);
                gi_release((IUnknown**)&g_waterCopyTex);
                cd.MipLevels = 1;
                cd.BindFlags = D3D11_BIND_SHADER_RESOURCE;
                cd.Usage = D3D11_USAGE_DEFAULT;
                cd.CPUAccessFlags = 0;
                cd.MiscFlags = 0;
                sd.Format = rd.Format;
                sd.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
                sd.Texture2D.MipLevels = 1;
                if (SUCCEEDED(dev->CreateTexture2D(&cd, NULL, &g_waterCopyTex)) &&
                    SUCCEEDED(dev->CreateShaderResourceView(g_waterCopyTex, &sd, &g_waterCopySrv)))
                {
                    g_waterCopyW = td.Width;
                    g_waterCopyH = td.Height;
                    g_waterCopyFmt = td.Format;
                }
                else
                {
                    gi_release((IUnknown**)&g_waterCopySrv);
                    gi_release((IUnknown**)&g_waterCopyTex);
                }
            }
            if (g_waterCopyTex != NULL && td.MipLevels == 1)
            {
                ctx->CopyResource(g_waterCopyTex, tex);
                ok = 1;
            }
            else if (g_waterCopyTex != NULL)
            {
                ctx->CopySubresourceRegion(g_waterCopyTex, 0, 0, 0, 0, tex, 0, NULL);
                ok = 1;
            }
        }
        tex->Release();
    }
    if (res != NULL)
    {
        res->Release();
    }
    rtv->Release();
    return ok;
}

// ---- the sky as the water sees it (water review 2026-10-12, visual item A; ADR-0031 amendment 7). Fox's sky, clouds and sun are in
// the frame copy the sea takes before it draws; water_skypano_cs.hlsl folds those sky pixels into a persistent upper-hemisphere map
// (512 x 128) that the ocean shader reflects (t27). [water] sky_reflection = 0: Fox's palette sky as before.
static int g_waterSkyRefl = 1;
static ID3D11ComputeShader* g_waterSkyPanoCs = NULL;
static int g_waterSkyPanoFailed = 0;
static ID3D11Texture2D* g_waterSkyPanoTex[2] = { NULL, NULL };
static ID3D11ShaderResourceView* g_waterSkyPanoSrv[2] = { NULL, NULL };
static ID3D11UnorderedAccessView* g_waterSkyPanoUav[2] = { NULL, NULL };
static ID3D11Buffer* g_waterSkyPanoCb = NULL;
static ID3D11SamplerState* g_waterSkyPanoSmp = NULL;
static int g_waterSkyPanoCur = 0;
static int g_waterSkyPanoValid = 0;
static double g_waterSkyPanoT = -1.0;                              // last update (once a frame: the sea and the rivers both feed it)
static ID3D11ComputeShader* g_waterSkyRowsCs = NULL;              // rows_main: mean per elevation row, unseen rows filled
static ID3D11Texture2D* g_waterSkyRowsTex = NULL;                 // 1 x 128 RGBA16F
static ID3D11ShaderResourceView* g_waterSkyRowsSrv = NULL;
static ID3D11UnorderedAccessView* g_waterSkyRowsUav = NULL;

// At the first main-view ocean draw of a frame, right after water_copy_scene, from that copy; or at a river surface draw with the
// reflection chain on (forRiver), from Fox's own scene copy of that draw (t3). Fox's PS bindings of the draw are live: b0, b2, t13.
// Once a frame at most.
static void water_sky_pano(ID3D11DeviceContext* ctx, ID3D11Device* dev, ID3D11ShaderResourceView* frame, int forRiver)
{
    if ((!g_waterSkyRefl && !forRiver) || g_waterSkyPanoFailed || frame == NULL)
    {
        return;
    }
    double now = water_now();
    if (g_waterSkyPanoT >= 0.0 && (now - g_waterSkyPanoT) < 0.004)
    {
        return;
    }
    g_waterSkyPanoT = now;
    if (g_waterSkyPanoCs == NULL)
    {
        g_inCreateMagenta = 1;
        g_waterSkyPanoCs = water_cs(dev, "water_skypano_cs.hlsl", NULL);
        g_waterSkyRowsCs = water_cs_entry(dev, "water_skypano_cs.hlsl", NULL, "rows_main");
        g_inCreateMagenta = 0;
        water_log_compiles("sky in the reflections");
        int ok = g_waterSkyPanoCs != NULL && g_waterSkyRowsCs != NULL;
        if (ok)
        {
            D3D11_TEXTURE2D_DESC rd = {};
            rd.Width = 1;
            rd.Height = 128;
            rd.MipLevels = rd.ArraySize = 1;
            rd.Format = DXGI_FORMAT_R16G16B16A16_FLOAT;
            rd.SampleDesc.Count = 1;
            rd.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS;
            ok = SUCCEEDED(dev->CreateTexture2D(&rd, NULL, &g_waterSkyRowsTex)) &&
                SUCCEEDED(dev->CreateShaderResourceView(g_waterSkyRowsTex, NULL, &g_waterSkyRowsSrv)) &&
                SUCCEEDED(dev->CreateUnorderedAccessView(g_waterSkyRowsTex, NULL, &g_waterSkyRowsUav));
        }
        for (int i = 0; i < 2 && ok; ++i)
        {
            D3D11_TEXTURE2D_DESC td = {};
            td.Width = 512;
            td.Height = 128;
            td.MipLevels = td.ArraySize = 1;
            td.Format = DXGI_FORMAT_R16G16B16A16_FLOAT;
            td.SampleDesc.Count = 1;
            td.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS;
            ok = SUCCEEDED(dev->CreateTexture2D(&td, NULL, &g_waterSkyPanoTex[i])) &&
                SUCCEEDED(dev->CreateShaderResourceView(g_waterSkyPanoTex[i], NULL, &g_waterSkyPanoSrv[i])) &&
                SUCCEEDED(dev->CreateUnorderedAccessView(g_waterSkyPanoTex[i], NULL, &g_waterSkyPanoUav[i]));
        }
        if (ok)
        {
            D3D11_BUFFER_DESC bd = {};
            bd.ByteWidth = 16;
            bd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
            D3D11_SAMPLER_DESC sd = {};
            sd.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
            sd.AddressU = sd.AddressV = sd.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
            sd.MaxLOD = D3D11_FLOAT32_MAX;
            ok = SUCCEEDED(dev->CreateBuffer(&bd, NULL, &g_waterSkyPanoCb)) && SUCCEEDED(dev->CreateSamplerState(&sd, &g_waterSkyPanoSmp));
        }
        if (!ok)
        {
            g_waterSkyPanoFailed = 1;
            log_core("mgsvcs_core: water sky in the reflections failed (Fox's palette sky stays)");
            return;
        }
        log_core("mgsvcs_core: water sky in the reflections ready");
    }
    ID3D11Buffer* sys = NULL;
    ID3D11Buffer* scene = NULL;
    ID3D11ShaderResourceView* depth = NULL;
    ctx->PSGetConstantBuffers(0, 1, &sys);
    ctx->PSGetConstantBuffers(2, 1, &scene);
    ctx->PSGetShaderResources(13, 1, &depth);
    if (sys != NULL && scene != NULL && depth != NULL)
    {
        // blend toward the new sky per frame, confidence lost per frame out of view (~60 s at 60 fps), reset on the first run
        float c[4] = { 0.25f, 1.0f / 3600.0f, g_waterSkyPanoValid ? 0.0f : 1.0f, 0.0f };
        ctx->UpdateSubresource(g_waterSkyPanoCb, 0, NULL, c, 0, 0);
        ID3D11ComputeShader* oCs = NULL;
        ID3D11Buffer* oCb[3] = { NULL, NULL, NULL };
        ID3D11ShaderResourceView* oSrv[3] = { NULL, NULL, NULL };
        ID3D11SamplerState* oSmp = NULL;
        ID3D11UnorderedAccessView* oUav = NULL;
        ctx->CSGetShader(&oCs, NULL, NULL);
        ctx->CSGetConstantBuffers(0, 1, &oCb[0]);
        ctx->CSGetConstantBuffers(2, 1, &oCb[1]);
        ctx->CSGetConstantBuffers(10, 1, &oCb[2]);
        ctx->CSGetShaderResources(0, 3, oSrv);
        ctx->CSGetSamplers(0, 1, &oSmp);
        ctx->CSGetUnorderedAccessViews(0, 1, &oUav);
        int prev = g_waterSkyPanoCur, next = 1 - g_waterSkyPanoCur;
        ID3D11ShaderResourceView* in[3] = { frame, depth, g_waterSkyPanoSrv[prev] };
        ctx->CSSetShader(g_waterSkyPanoCs, NULL, 0);
        ctx->CSSetConstantBuffers(0, 1, &sys);
        ctx->CSSetConstantBuffers(2, 1, &scene);
        ctx->CSSetConstantBuffers(10, 1, &g_waterSkyPanoCb);
        ctx->CSSetShaderResources(0, 3, in);
        ctx->CSSetSamplers(0, 1, &g_waterSkyPanoSmp);
        ctx->CSSetUnorderedAccessViews(0, 1, &g_waterSkyPanoUav[next], NULL);
        ctx->Dispatch(512 / 8, 128 / 8, 1);
        ID3D11UnorderedAccessView* nu = NULL;
        ID3D11ShaderResourceView* ns[3] = { NULL, NULL, NULL };
        ctx->CSSetUnorderedAccessViews(0, 1, &nu, NULL);
        ctx->CSSetShaderResources(0, 3, ns);
        // per elevation row: the mean of what was seen, unseen rows from the nearest seen one (no seam where the map's coverage ends)
        ctx->CSSetShader(g_waterSkyRowsCs, NULL, 0);
        ctx->CSSetShaderResources(0, 1, &g_waterSkyPanoSrv[next]);
        ctx->CSSetUnorderedAccessViews(0, 1, &g_waterSkyRowsUav, NULL);
        ctx->Dispatch(1, 1, 1);
        ctx->CSSetUnorderedAccessViews(0, 1, &nu, NULL);
        ctx->CSSetShaderResources(0, 3, ns);
        g_waterSkyPanoCur = next;
        g_waterSkyPanoValid = 1;
        ctx->CSSetShader(oCs, NULL, 0);
        ctx->CSSetConstantBuffers(0, 1, &oCb[0]);
        ctx->CSSetConstantBuffers(2, 1, &oCb[1]);
        ctx->CSSetConstantBuffers(10, 1, &oCb[2]);
        ctx->CSSetShaderResources(0, 3, oSrv);
        ctx->CSSetSamplers(0, 1, &oSmp);
        ctx->CSSetUnorderedAccessViews(0, 1, &oUav, NULL);
        gi_release((IUnknown**)&oCs);
        for (int i = 0; i < 3; ++i)
        {
            gi_release((IUnknown**)&oCb[i]);
            gi_release((IUnknown**)&oSrv[i]);
        }
        gi_release((IUnknown**)&oSmp);
        gi_release((IUnknown**)&oUav);
    }
    gi_release((IUnknown**)&sys);
    gi_release((IUnknown**)&scene);
    gi_release((IUnknown**)&depth);
}

// Binds our SRVs/cbuffer on the pixel stage, draws with ps, restores Fox's bindings.
// Sun shadow settings for the water shaders (water_shadow.hlsli, PS b9): the sun pass's own buffer (sun_settings_cb in
// mgsvcs_core.cpp, immutable, rebuilt when a value changes), so the water filters Fox's shadow atlas exactly as the ground
// does (ADR-0037 amendment 10: the shadow edge on the river differed from the bank). NULL when the sun pass is off or failed:
// the shaders then keep Fox's one tap. Returns the bound buffer (AddRef'd); water_sun_cb_restore releases it.
static ID3D11Buffer* water_sun_cb_bind(ID3D11DeviceContext* ctx, ID3D11Buffer** old)
{
    ID3D11Buffer* cb = NULL;
    *old = NULL;
    ctx->PSGetConstantBuffers(9, 1, old);
    if (sun_armed() && !g_sunFailed)
    {
        ID3D11Device* dev = NULL;
        ctx->GetDevice(&dev);
        if (dev != NULL)
        {
            cb = sun_settings_cb(dev);
            dev->Release();
        }
    }
    ctx->PSSetConstantBuffers(9, 1, &cb);
    return cb;
}

static void water_sun_cb_restore(ID3D11DeviceContext* ctx, ID3D11Buffer* cb, ID3D11Buffer* old)
{
    ctx->PSSetConstantBuffers(9, 1, &old);
    gi_release((IUnknown**)&old);
    gi_release((IUnknown**)&cb);
}

static void water_draw_with_ps(ID3D11DeviceContext* ctx, ID3D11PixelShader* ps, ID3D11PixelShader* foxPs,
    CsDrawFn issue, void* fn, UINT a, UINT b, INT c)
{
    ID3D11ShaderResourceView* oldSrv[7] = { NULL, NULL, NULL, NULL, NULL, NULL, NULL };
    ID3D11Buffer* oldCb = NULL;
    ID3D11Buffer* oldSunCb = NULL;
    ID3D11Buffer* sunCb = NULL;
    ID3D11ShaderResourceView* oldPano[2] = { NULL, NULL };
    ID3D11ShaderResourceView* pano[2] = { (g_waterSkyRefl && g_waterSkyPanoValid) ? g_waterSkyPanoSrv[g_waterSkyPanoCur] : NULL,
        (g_waterSkyRefl && g_waterSkyPanoValid) ? g_waterSkyRowsSrv : NULL };
    ID3D11ShaderResourceView* srv[7];
    srv[0] = g_waterCopyThisFrame ? g_waterCopySrv : NULL;
    srv[1] = g_waterFftValid ? g_waterSrv[kWDisp] : NULL;
    srv[2] = g_waterFftValid ? g_waterSrv[kWSlope] : NULL;
    srv[3] = g_waterFftValid ? g_waterSrv[g_waterFoamPing ? kWFoam1 : kWFoam0] : NULL;
    srv[4] = (g_waterFieldReady && g_waterInteract) ? g_waterFieldSrv[2] : NULL;
    srv[5] = (g_waterSweReady && g_waterSwe) ? g_waterSweSrv[4] : NULL;
    srv[6] = g_waterFftValid ? g_waterSrv[kWDeriv] : NULL;   // t26: FFT derivatives (ocean normals)
    ID3D11UnorderedAccessView* oldOmUav[6] = { NULL, NULL, NULL, NULL, NULL, NULL };
    ID3D11RenderTargetView* rtv2[2] = { NULL, NULL };
    int marks = 0;
    ctx->PSGetShaderResources(kWaterSlot, 7, oldSrv);
    ctx->PSGetConstantBuffers(12, 1, &oldCb);
    ctx->PSSetShaderResources(kWaterSlot, 7, srv);
    ctx->PSSetConstantBuffers(12, 1, &g_waterCb);
    // the sea's surface for the next ray pass (amendment 35; main view only): UAV u6 next to the marks
    ID3D11UnorderedAccessView* rtU = t_waterRtMain ? rt_water_origin_uav() : NULL;
    WaterRtBind rtb;
    water_rt_bind(ctx, &rtb, rtU != NULL);
    if (srv[4] != NULL || srv[5] != NULL || rtU != NULL)
    {
        // Marks UAV in output slot 1 (our shaders write SV_Target0 only). Only with one colour target.
        ctx->OMGetRenderTargets(2, rtv2, NULL);
        if (rtv2[0] != NULL && rtv2[1] == NULL)
        {
            int f = srv[4] != NULL;
            int sw = srv[5] != NULL;
            ID3D11UnorderedAccessView* u[6] = { f ? g_waterFieldUav[3] : NULL, (f || sw) ? g_waterFlowStateUav : NULL,
                f ? g_waterFlowVelUav : NULL, sw ? g_waterSweUav[6] : NULL, sw ? g_waterSweUav[7] : NULL, rtU };
            ctx->OMGetRenderTargetsAndUnorderedAccessViews(0, NULL, NULL, 1, 6, oldOmUav);
            ctx->OMSetRenderTargetsAndUnorderedAccessViews(D3D11_KEEP_RENDER_TARGETS_AND_DEPTH_STENCIL, NULL, NULL,
                1, 6, u, NULL);
            marks = 1;
        }
        gi_release((IUnknown**)&rtv2[0]);
        gi_release((IUnknown**)&rtv2[1]);
    }
    vxw_bind(ctx);   // lighting session (ADR-0039): voxel reflections behind the ocean SSR
    sunCb = water_sun_cb_bind(ctx, &oldSunCb);   // b9: the sun pass's shadow settings (water_shadow.hlsli)
    ctx->PSGetShaderResources(kWaterSlot + 7, 2, oldPano);
    ctx->PSSetShaderResources(kWaterSlot + 7, 2, pano);   // t27, t28: the real sky and its mean per elevation (water_skypano_cs.hlsl)
    g_origPSSet(ctx, ps, NULL, 0);
    issue(ctx, fn, a, b, c);
    g_origPSSet(ctx, foxPs, NULL, 0);
    ctx->PSSetShaderResources(kWaterSlot + 7, 2, oldPano);
    gi_release((IUnknown**)&oldPano[0]);
    gi_release((IUnknown**)&oldPano[1]);
    water_sun_cb_restore(ctx, sunCb, oldSunCb);
    if (marks)
    {
        ctx->OMSetRenderTargetsAndUnorderedAccessViews(D3D11_KEEP_RENDER_TARGETS_AND_DEPTH_STENCIL, NULL, NULL,
            1, 6, oldOmUav, NULL);
        for (int i = 0; i < 6; ++i)
        {
            gi_release((IUnknown**)&oldOmUav[i]);
        }
    }
    water_rt_unbind(ctx, &rtb);
    ctx->PSSetShaderResources(kWaterSlot, 7, oldSrv);
    ctx->PSSetConstantBuffers(12, 1, &oldCb);
    for (int i = 0; i < 7; ++i)
    {
        gi_release((IUnknown**)&oldSrv[i]);
    }
    gi_release((IUnknown**)&oldCb);
}

static void water_issue_grid(ID3D11DeviceContext* ctx, void* fn, UINT a, UINT b, INT c)
{
    (void)a;
    (void)b;
    (void)c;
    // Rings x segments quads, 6 vertices each (water_ocean_grid_vs.hlsl RINGS / SEGMENTS).
    reinterpret_cast<DrawFn>(fn)(ctx, (200u - 1u) * 192u * 6u, 0);
}

// Our 3D wave surface, drawn once per frame in place of every Fox ocean tile.
// Spray: move the particles (gravity, drag), then draw them after our ocean (main view), inside Fox's ocean
// draw state (its PS cbuffers: sun, tonemap; fog t12, depth t13). Saves / restores what it changes.
static void water_spray_simulate(ID3D11DeviceContext* ctx)
{
    if (!g_waterSprayReady || g_waterSpray <= 0.0f)
    {
        return;
    }
    ID3D11ComputeShader* oCs = NULL;
    ID3D11Buffer* oCb[2] = { NULL, NULL };
    ID3D11UnorderedAccessView* oUav = NULL;
    ID3D11UnorderedAccessView* nullUav = NULL;
    ctx->CSGetShader(&oCs, NULL, NULL);
    ctx->CSGetConstantBuffers(13, 1, &oCb[0]);
    ctx->CSGetConstantBuffers(5, 1, &oCb[1]);
    ctx->CSGetUnorderedAccessViews(0, 1, &oUav);
    ID3D11ShaderResourceView* oSrv0 = NULL;
    ID3D11SamplerState* oSmp0 = NULL;
    ctx->CSGetShaderResources(0, 1, &oSrv0);
    ctx->CSGetSamplers(0, 1, &oSmp0);
    ctx->CSSetShader(g_waterCsSpray, NULL, 0);
    ctx->CSSetConstantBuffers(13, 1, &g_waterFieldCb);
    ctx->CSSetConstantBuffers(5, 1, &g_waterSeaCb);
    ID3D11ShaderResourceView* fft = g_waterFftValid ? g_waterSrv[kWDisp] : NULL;
    ctx->CSSetShaderResources(0, 1, &fft);
    ctx->CSSetSamplers(0, 1, &g_waterWrapSmp);
    ctx->CSSetUnorderedAccessViews(0, 1, &g_waterSprayUav, NULL);
    ctx->Dispatch(kWaterSprayN / 64, 1, 1);
    ctx->CSSetUnorderedAccessViews(0, 1, &nullUav, NULL);
    ctx->CSSetShaderResources(0, 1, &oSrv0);
    ctx->CSSetSamplers(0, 1, &oSmp0);
    gi_release((IUnknown**)&oSrv0);
    gi_release((IUnknown**)&oSmp0);
    ctx->CSSetShader(oCs, NULL, 0);
    ctx->CSSetConstantBuffers(13, 1, &oCb[0]);
    ctx->CSSetConstantBuffers(5, 1, &oCb[1]);
    ctx->CSSetUnorderedAccessViews(0, 1, &oUav, NULL);
    gi_release((IUnknown**)&oCs);
    gi_release((IUnknown**)&oCb[0]);
    gi_release((IUnknown**)&oCb[1]);
    gi_release((IUnknown**)&oUav);
}

// Far emitter: waves hitting walls beyond the field window, found in the scene depth (water_spray_emit_cs).
// Runs after the field (same field constants: dt, frame, FFT tiles, spray amount).
static void water_spray_emit(ID3D11DeviceContext* ctx, ID3D11Buffer* sceneCb, ID3D11ShaderResourceView* depth)
{
    if (!g_waterSprayReady || g_waterSpray <= 0.0f || g_waterCsSprayEmit == NULL || !g_waterFftValid ||
        sceneCb == NULL || depth == NULL)
    {
        return;
    }
    D3D11_TEXTURE2D_DESC dd = {};
    ID3D11Resource* r = NULL;
    depth->GetResource(&r);
    if (r == NULL)
    {
        return;
    }
    ID3D11Texture2D* t2 = NULL;
    if (SUCCEEDED(r->QueryInterface(__uuidof(ID3D11Texture2D), (void**)&t2)) && t2 != NULL)
    {
        t2->GetDesc(&dd);
        t2->Release();
    }
    r->Release();
    if (dd.Width == 0)
    {
        return;
    }
    ID3D11ComputeShader* oCs = NULL;
    ID3D11Buffer* oCb[3] = { NULL, NULL, NULL };   // b2, b5, b13
    ID3D11ShaderResourceView* oSrv[2] = { NULL, NULL };
    ID3D11SamplerState* oSmp = NULL;
    ID3D11UnorderedAccessView* oUav[2] = { NULL, NULL };
    ctx->CSGetShader(&oCs, NULL, NULL);
    ctx->CSGetConstantBuffers(2, 1, &oCb[0]);
    ctx->CSGetConstantBuffers(5, 1, &oCb[1]);
    ctx->CSGetConstantBuffers(13, 1, &oCb[2]);
    ctx->CSGetShaderResources(0, 2, oSrv);
    ctx->CSGetSamplers(0, 1, &oSmp);
    ctx->CSGetUnorderedAccessViews(0, 2, oUav);
    ID3D11ShaderResourceView* srv[2] = { depth, g_waterSrv[kWDisp] };
    ID3D11UnorderedAccessView* uav[2] = { g_waterSprayUav, g_waterSprayCountUav };
    ID3D11Buffer* oCb4 = NULL;
    ID3D11Buffer* foxMat = NULL;
    ctx->CSGetConstantBuffers(4, 1, &oCb4);
    ctx->VSGetConstantBuffers(4, 1, &foxMat);   // Fox's ocean material (wind -> wave direction)
    ctx->CSSetConstantBuffers(4, 1, &foxMat);
    ctx->CSSetShader(g_waterCsSprayEmit, NULL, 0);
    ctx->CSSetConstantBuffers(2, 1, &sceneCb);
    ctx->CSSetConstantBuffers(5, 1, &g_waterSeaCb);
    ctx->CSSetConstantBuffers(13, 1, &g_waterFieldCb);
    ctx->CSSetShaderResources(0, 2, srv);
    ctx->CSSetSamplers(0, 1, &g_waterWrapSmp);
    ctx->CSSetUnorderedAccessViews(0, 2, uav, NULL);
    ctx->Dispatch((dd.Width / 6 + 7) / 8, (dd.Height / 6 + 7) / 8, 1);
    ID3D11UnorderedAccessView* nu[2] = { NULL, NULL };
    ID3D11ShaderResourceView* ns[2] = { NULL, NULL };
    ctx->CSSetUnorderedAccessViews(0, 2, nu, NULL);
    ctx->CSSetShaderResources(0, 2, ns);
    ctx->CSSetShader(oCs, NULL, 0);
    ctx->CSSetConstantBuffers(2, 1, &oCb[0]);
    ctx->CSSetConstantBuffers(5, 1, &oCb[1]);
    ctx->CSSetConstantBuffers(13, 1, &oCb[2]);
    ctx->CSSetShaderResources(0, 2, oSrv);
    ctx->CSSetSamplers(0, 1, &oSmp);
    ctx->CSSetUnorderedAccessViews(0, 2, oUav, NULL);
    ctx->CSSetConstantBuffers(4, 1, &oCb4);
    gi_release((IUnknown**)&oCb4);
    gi_release((IUnknown**)&foxMat);
    gi_release((IUnknown**)&oCs);
    for (int i = 0; i < 3; ++i)
    {
        gi_release((IUnknown**)&oCb[i]);
    }
    for (int i = 0; i < 2; ++i)
    {
        gi_release((IUnknown**)&oSrv[i]);
        gi_release((IUnknown**)&oUav[i]);
    }
    gi_release((IUnknown**)&oSmp);
}

static void water_spray_draw_vsps(ID3D11DeviceContext* ctx, DrawFn drawFn, ID3D11VertexShader* sprayVs, ID3D11PixelShader* sprayPs)
{
    if (!g_waterSprayReady || drawFn == NULL || sprayVs == NULL || sprayPs == NULL)
    {
        return;
    }
    ID3D11VertexShader* oVs = NULL;
    ID3D11PixelShader* oPs = NULL;
    ID3D11InputLayout* oIl = NULL;
    D3D11_PRIMITIVE_TOPOLOGY oTopo;
    ID3D11ShaderResourceView* oSrv = NULL;
    ID3D11Buffer* oCb12 = NULL;
    ID3D11DepthStencilState* oDss = NULL;
    UINT oRef = 0;
    ID3D11BlendState* oBs = NULL;
    float oBf[4];
    UINT oMask = 0;
    ID3D11RasterizerState* oRs = NULL;
    ctx->VSGetShader(&oVs, NULL, NULL);
    ctx->PSGetShader(&oPs, NULL, NULL);
    ctx->IAGetInputLayout(&oIl);
    ctx->IAGetPrimitiveTopology(&oTopo);
    ctx->VSGetShaderResources(0, 1, &oSrv);
    ctx->PSGetConstantBuffers(12, 1, &oCb12);
    ctx->OMGetDepthStencilState(&oDss, &oRef);
    ctx->OMGetBlendState(&oBs, oBf, &oMask);
    ctx->RSGetState(&oRs);
    float bf[4] = { 0, 0, 0, 0 };
    ctx->VSSetShader(sprayVs, NULL, 0);
    g_origPSSet(ctx, sprayPs, NULL, 0);
    ctx->IASetInputLayout(NULL);
    ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    ctx->VSSetShaderResources(0, 1, &g_waterSpraySrv);
    ctx->PSSetConstantBuffers(12, 1, &g_waterCb);
    ctx->OMSetDepthStencilState(g_waterSprayDss, oRef);
    ctx->OMSetBlendState(g_waterSprayBs, bf, 0xffffffff);
    ctx->RSSetState(g_waterRs);   // no culling
    drawFn(ctx, kWaterSprayN * 6, 0);
    ID3D11ShaderResourceView* nullSrv = NULL;
    ctx->VSSetShaderResources(0, 1, &nullSrv);
    ctx->VSSetShader(oVs, NULL, 0);
    g_origPSSet(ctx, oPs, NULL, 0);
    ctx->IASetInputLayout(oIl);
    ctx->IASetPrimitiveTopology(oTopo);
    ctx->VSSetShaderResources(0, 1, &oSrv);
    ctx->PSSetConstantBuffers(12, 1, &oCb12);
    ctx->OMSetDepthStencilState(oDss, oRef);
    ctx->OMSetBlendState(oBs, oBf, oMask);
    ctx->RSSetState(oRs);
    gi_release((IUnknown**)&oVs);
    gi_release((IUnknown**)&oPs);
    gi_release((IUnknown**)&oIl);
    gi_release((IUnknown**)&oSrv);
    gi_release((IUnknown**)&oCb12);
    gi_release((IUnknown**)&oDss);
    gi_release((IUnknown**)&oBs);
    gi_release((IUnknown**)&oRs);
}

static void water_spray_draw_ps(ID3D11DeviceContext* ctx, DrawFn drawFn, ID3D11PixelShader* sprayPs)
{
    water_spray_draw_vsps(ctx, drawFn, g_waterSprayVs, sprayPs);
}

// the ocean's spray, in Fox's ocean draw state
static void water_spray_draw(ID3D11DeviceContext* ctx, DrawFn drawFn)
{
    if (g_waterSpray > 0.0f)
    {
        water_spray_draw_ps(ctx, drawFn, g_waterSprayPs);
    }
}

#include "mgsvcs_ocean2.h"   // ocean v2: the GodotOceanWaves port (simulation, settings; drawn by water_draw_grid)

static void water_draw_grid(ID3D11DeviceContext* ctx, int nearPs, DrawFn drawFn)
{
    ID3D11VertexShader* oldVs = NULL;
    ID3D11ClassInstance* oldInst[16];
    UINT oldInstCount = 16;
    ID3D11InputLayout* oldIl = NULL;
    D3D11_PRIMITIVE_TOPOLOGY oldTopo = D3D11_PRIMITIVE_TOPOLOGY_UNDEFINED;
    ID3D11RasterizerState* oldRs = NULL;
    ID3D11ShaderResourceView* oldVsSrv = NULL;
    ID3D11Buffer* oldVsCb = NULL;
    ID3D11ShaderResourceView* oldShadow = NULL;
    ID3D11Buffer* oldLight = NULL;
    ID3D11PixelShader* foxPs = t_lastPs;
    ID3D11PixelShader* ps = g_waterOurPs[1];
    int bindShadow = 0;
    int v2 = ocean2_ready();   // ocean v2: its grid VS / sea PS, t21 = its displacement, t31 = its normals, b11 = its settings
    ID3D11Buffer* oldVsCb11 = NULL;
    ID3D11Buffer* oldPsCb11 = NULL;
    ID3D11ShaderResourceView* oldPsT31 = NULL;
    ID3D11ShaderResourceView* oldPsT32 = NULL;

    if (nearPs)
    {
        ps = g_waterOurPs[0];
    }
    else if (g_waterShadowSrv != NULL && g_waterLightCb != NULL)
    {
        ps = g_waterOurPs[0];   // far tile first: borrow the shadow map + light cb seen on near tiles
        bindShadow = 1;
    }
    ctx->VSGetShader(&oldVs, oldInst, &oldInstCount);
    ctx->IAGetInputLayout(&oldIl);
    ctx->IAGetPrimitiveTopology(&oldTopo);
    ctx->RSGetState(&oldRs);
    ctx->VSGetShaderResources(21, 1, &oldVsSrv);
    ID3D11ShaderResourceView* oldVsField = NULL;
    ctx->VSGetShaderResources(24, 1, &oldVsField);
    ctx->VSGetConstantBuffers(12, 1, &oldVsCb);
    if (bindShadow)
    {
        ctx->PSGetShaderResources(14, 1, &oldShadow);
        ctx->PSGetConstantBuffers(3, 1, &oldLight);
        ctx->PSSetShaderResources(14, 1, &g_waterShadowSrv);
        ctx->PSSetConstantBuffers(3, 1, &g_waterLightCb);
    }
    ctx->VSSetShader(v2 ? g_o2Vs : g_waterGridVs, NULL, 0);
    ctx->IASetInputLayout(NULL);
    ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    ctx->RSSetState(g_waterRs);
    ctx->VSSetShaderResources(21, 1, v2 ? &g_o2DispSrv : &g_waterSrv[kWDisp]);
    ID3D11ShaderResourceView* fieldSrv = (!v2 && g_waterFieldReady && g_waterInteract) ? g_waterFieldSrv[2] : NULL;
    ctx->VSSetShaderResources(24, 1, &fieldSrv);
    ctx->VSSetConstantBuffers(12, 1, &g_waterCb);
    if (v2)
    {
        ocean2_fill_cb(ctx);
        ctx->VSGetConstantBuffers(11, 1, &oldVsCb11);
        ctx->PSGetConstantBuffers(11, 1, &oldPsCb11);
        ctx->PSGetShaderResources(31, 1, &oldPsT31);
        ctx->PSGetShaderResources(32, 1, &oldPsT32);
        ctx->VSSetConstantBuffers(11, 1, &g_o2Cb);
        ctx->PSSetConstantBuffers(11, 1, &g_o2Cb);
        ctx->PSSetShaderResources(31, 1, &g_o2NormSrv);
        ctx->PSSetShaderResources(32, 1, &g_o2DispSrv);   // the water light's march walks the wave heights
        ps = g_o2Ps;
    }

    water_draw_with_ps(ctx, ps, foxPs, water_issue_grid, reinterpret_cast<void*>(drawFn), 0, 0, 0);

    if (v2)
    {
        ctx->VSSetConstantBuffers(11, 1, &oldVsCb11);
        ctx->PSSetConstantBuffers(11, 1, &oldPsCb11);
        ctx->PSSetShaderResources(31, 1, &oldPsT31);
        ctx->PSSetShaderResources(32, 1, &oldPsT32);
        gi_release((IUnknown**)&oldPsT32);
        gi_release((IUnknown**)&oldVsCb11);
        gi_release((IUnknown**)&oldPsCb11);
        gi_release((IUnknown**)&oldPsT31);
    }

    ctx->VSSetShader(oldVs, oldInst, oldInstCount);
    ctx->IASetInputLayout(oldIl);
    ctx->IASetPrimitiveTopology(oldTopo);
    ctx->RSSetState(oldRs);
    ctx->VSSetShaderResources(21, 1, &oldVsSrv);
    ctx->VSSetShaderResources(24, 1, &oldVsField);
    gi_release((IUnknown**)&oldVsField);
    ctx->VSSetConstantBuffers(12, 1, &oldVsCb);
    if (bindShadow)
    {
        ctx->PSSetShaderResources(14, 1, &oldShadow);
        ctx->PSSetConstantBuffers(3, 1, &oldLight);
    }
    if (oldVs != NULL)
    {
        oldVs->Release();
    }
    for (UINT i = 0; i < oldInstCount && i < 16; ++i)
    {
        if (oldInst[i] != NULL)
        {
            oldInst[i]->Release();
        }
    }
    gi_release((IUnknown**)&oldIl);
    gi_release((IUnknown**)&oldRs);
    gi_release((IUnknown**)&oldVsSrv);
    gi_release((IUnknown**)&oldVsCb);
    gi_release((IUnknown**)&oldShadow);
    gi_release((IUnknown**)&oldLight);
}

static void water_remember_near_bindings(ID3D11DeviceContext* ctx)
{
    ID3D11ShaderResourceView* sh = NULL;
    ID3D11Buffer* lc = NULL;
    ctx->PSGetShaderResources(14, 1, &sh);
    ctx->PSGetConstantBuffers(3, 1, &lc);
    if (sh != NULL && sh != g_waterShadowSrv)
    {
        gi_release((IUnknown**)&g_waterShadowSrv);
        g_waterShadowSrv = sh;
        sh = NULL;
    }
    if (lc != NULL && lc != g_waterLightCb)
    {
        gi_release((IUnknown**)&g_waterLightCb);
        g_waterLightCb = lc;
        lc = NULL;
    }
    gi_release((IUnknown**)&sh);
    gi_release((IUnknown**)&lc);
}

// Returns 1 when the draw was handled (drawn by us, or skipped because our grid replaced it).
// ---- 3D rivers (ADR-0031 amendment 3): Fox's river meshes are tessellated and displaced (hull + domain
// shader); Fox's own vertex and pixel shaders stay. Waves follow a flow map drawn from last frame's river
// meshes. Validated in the frame emulator (tests/emu) before this build.

static int g_waterRiverFlowCleared = 0;

// Called from HookCreateVertexShader for every Fox vertex shader.
static void water_on_create_vs(const void* bytecode, SIZE_T length, ID3D11VertexShader* vs)
{
    uint64_t h;
    if (!water_armed() || bytecode == NULL || length == 0 || vs == NULL || g_inCreateMagenta)
    {
        return;
    }
    h = fnv1a64(bytecode, (size_t)length);
    river3_on_create_vs(h, vs);   // terrain VS (heightmap for the river bed)
    for (int k = 0; k < 2; ++k)
    {
        if (h == kWaterRiverModelVsHash[k])
        {
            AcquireSRWLockExclusive(&g_waterLock);
            if (g_waterRiverModelVs[k] != vs)
            {
                if (g_waterRiverModelVs[k] != NULL)
                {
                    g_waterRiverModelVs[k]->Release();
                }
                g_waterRiverModelVs[k] = vs;
                vs->AddRef();
            }
            ReleaseSRWLockExclusive(&g_waterLock);
            log_core("mgsvcs_core: water captured river-model VS");
        }
    }
    for (int k = 0; k < 2; ++k)
    {
        if (h == kWaterRiverVsHash[k])
        {
            AcquireSRWLockExclusive(&g_waterLock);
            if (g_waterRiverVs[k] != vs)
            {
                if (g_waterRiverVs[k] != NULL)
                {
                    g_waterRiverVs[k]->Release();
                }
                g_waterRiverVs[k] = vs;
                vs->AddRef();
            }
            ReleaseSRWLockExclusive(&g_waterLock);
            char line[96];
            sprintf_s(line, sizeof(line), "mgsvcs_core: water captured river VS %016llx", (unsigned long long)h);
            log_core(line);
            return;
        }
    }
    for (int k = 0; k < 2; ++k)
    {
        if (h == kWaterRiverModelVsHash[k])
        {
            return;
        }
    }
    if (dxbc_code_hash(bytecode, (size_t)length) == kWaterRiverVsCode)
    {
        // another build of the river VS (same code, other debug info): a river draw whatever its file hash
        AcquireSRWLockExclusive(&g_waterLock);
        int stored = 0;
        for (int i = 0; i < kWaterRiverVsOther && !stored; ++i)
        {
            if (g_waterRiverVsOther[i] == vs)
            {
                stored = 1;
            }
            else if (g_waterRiverVsOther[i] == NULL)
            {
                g_waterRiverVsOther[i] = vs;
                vs->AddRef();
                stored = 1;
            }
        }
        ReleaseSRWLockExclusive(&g_waterLock);
        char line[128];
        _snprintf_s(line, sizeof(line), _TRUNCATE, "mgsvcs_core: water captured river VS %016llx (Fox's other build)%s",
            (unsigned long long)h, stored ? "" : " - no room, not used");
        log_core(line);
    }
}


static int water_river3d_prepare_locked(ID3D11Device* dev)
{
    if (g_waterRiver3dReady || g_waterRiver3dFailed)
    {
        return g_waterRiver3dReady;
    }
    int ok = 1;
    g_inCreateMagenta = 1;
    {
        // the v2 hull / domain shaders are compiled by water_prepare_tess_locked when river_3d (or v3 displacement) is switched on
        ID3DBlob* b = water_compile("water_river_flow_vs.hlsl", "vs_5_0", NULL);
        ok = ok && b != NULL && SUCCEEDED(dev->CreateVertexShader(b->GetBufferPointer(), b->GetBufferSize(), NULL, &g_waterRiverFlowVs));
        if (ok)
        {
            // Our own input layout, built against OUR VS signature. Fox's layout object cannot be reused: it was
            // built for Fox's VS (COLOR at v1), so with our VS every input register was shifted and the flow PS
            // discarded every pixel (in-game 2026-10-05: flow map always empty; the emulator built its own and
            // worked). Fox's river vertex format (captures/emu/water_river_afegan/scene.txt, stride 40):
            D3D11_INPUT_ELEMENT_DESC el[5] = {
                { "POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 0, D3D11_INPUT_PER_VERTEX_DATA, 0 },
                { "COLOR", 0, DXGI_FORMAT_R8G8B8A8_UNORM, 0, 12, D3D11_INPUT_PER_VERTEX_DATA, 0 },
                { "TEXCOORD", 0, DXGI_FORMAT_R32G32_FLOAT, 0, 16, D3D11_INPUT_PER_VERTEX_DATA, 0 },
                { "TEXCOORD", 1, DXGI_FORMAT_R16G16B16A16_FLOAT, 0, 24, D3D11_INPUT_PER_VERTEX_DATA, 0 },
                { "TEXCOORD", 2, DXGI_FORMAT_R16G16B16A16_FLOAT, 0, 32, D3D11_INPUT_PER_VERTEX_DATA, 0 },
            };
            ok = SUCCEEDED(dev->CreateInputLayout(el, 5, b->GetBufferPointer(), b->GetBufferSize(), &g_waterRiverFlowIl));
        }
        if (b != NULL) b->Release();
        b = water_compile("water_river_flow_ps.hlsl", "ps_5_0", NULL);
        ok = ok && b != NULL && SUCCEEDED(dev->CreatePixelShader(b->GetBufferPointer(), b->GetBufferSize(), NULL, &g_waterRiverFlowPs));
        if (b != NULL) b->Release();
        if (ok)
        {
            // river models: same input layout (same vertex format and VS input signature), own VS / PS variants (optional)
            const D3D_SHADER_MACRO mm[] = { { "MGSVCS_RIVER_MODEL", "1" }, { NULL, NULL } };
            ID3DBlob* mb = water_compile("water_river_flow_vs.hlsl", "vs_5_0", mm);
            if (mb == NULL || FAILED(dev->CreateVertexShader(mb->GetBufferPointer(), mb->GetBufferSize(), NULL, &g_waterRiverFlowVsModel)))
            {
                g_waterRiverFlowVsModel = NULL;
            }
            if (mb != NULL) mb->Release();
            mb = water_compile("water_river_flow_ps.hlsl", "ps_5_0", mm);
            if (mb == NULL || FAILED(dev->CreatePixelShader(mb->GetBufferPointer(), mb->GetBufferSize(), NULL, &g_waterRiverFlowPsModel)))
            {
                g_waterRiverFlowPsModel = NULL;
            }
            if (mb != NULL) mb->Release();
            if (g_waterRiverFlowVsModel == NULL || g_waterRiverFlowPsModel == NULL)
            {
                log_core("mgsvcs_core: river-model map shaders missing (river models stay Fox's)");
            }
        }
    }
    g_inCreateMagenta = 0;
    if (ok)
    {
        D3D11_TEXTURE2D_DESC td = {};
        td.Width = td.Height = 256;
        td.MipLevels = td.ArraySize = 1;
        td.Format = DXGI_FORMAT_R32G32B32A32_FLOAT;   // a = river surface height (needs float precision)
        td.SampleDesc.Count = 1;
        td.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
        ok = SUCCEEDED(dev->CreateTexture2D(&td, NULL, &g_waterRiverFlowTex)) &&
            SUCCEEDED(dev->CreateRenderTargetView(g_waterRiverFlowTex, NULL, &g_waterRiverFlowRtv)) &&
            SUCCEEDED(dev->CreateShaderResourceView(g_waterRiverFlowTex, NULL, &g_waterRiverFlowSrv));
    }
    if (ok)
    {
        D3D11_SAMPLER_DESC sd = {};
        sd.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
        sd.AddressU = sd.AddressV = sd.AddressW = D3D11_TEXTURE_ADDRESS_BORDER;   // border = no flow
        sd.MaxLOD = D3D11_FLOAT32_MAX;
        D3D11_RASTERIZER_DESC rd = {};
        rd.FillMode = D3D11_FILL_SOLID;
        rd.CullMode = D3D11_CULL_NONE;
        D3D11_SAMPLER_DESC wd = sd;
        wd.AddressU = wd.AddressV = wd.AddressW = D3D11_TEXTURE_ADDRESS_WRAP;   // interaction field is toroidal
        ok = SUCCEEDED(dev->CreateSamplerState(&wd, &g_waterRiverFieldSmp)) &&
            SUCCEEDED(dev->CreateSamplerState(&sd, &g_waterRiverFlowSmp)) &&
            SUCCEEDED(dev->CreateRasterizerState(&rd, &g_waterRiverFlowRs));
    }
    if (ok)
    {
        // optional: without it the river is 3D but does not react
        g_waterCsRiverObs = water_cs(dev, "water_river_obstacle_cs.hlsl", NULL);
        g_waterCsRiverCells = water_cs_entry(dev, "water_river_obstacle_cs.hlsl", NULL, "cells_main");
        {
            D3D11_BUFFER_DESC bd = {};
            bd.ByteWidth = 16 * 4;
            bd.Usage = D3D11_USAGE_DEFAULT;
            bd.BindFlags = D3D11_BIND_UNORDERED_ACCESS;
            D3D11_UNORDERED_ACCESS_VIEW_DESC ud = {};
            ud.Format = DXGI_FORMAT_R32_UINT;
            ud.ViewDimension = D3D11_UAV_DIMENSION_BUFFER;
            ud.Buffer.NumElements = 16;
            D3D11_BUFFER_DESC sd2 = bd;
            sd2.Usage = D3D11_USAGE_STAGING;
            sd2.BindFlags = 0;
            sd2.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
            D3D11_TEXTURE2D_DESC fs = {};
            g_waterRiverFlowTex->GetDesc(&fs);
            fs.BindFlags = 0;
            fs.Usage = D3D11_USAGE_STAGING;
            fs.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
            dev->CreateTexture2D(&fs, NULL, &g_waterRiverFlowStaging);
            dev->CreateBuffer(&bd, NULL, &g_waterFlowDiagBuf);
            if (g_waterFlowDiagBuf != NULL)
            {
                dev->CreateUnorderedAccessView(g_waterFlowDiagBuf, &ud, &g_waterFlowDiagUav);
            }
            dev->CreateBuffer(&sd2, NULL, &g_waterFlowDiagStaging);
            if (FAILED(dev->CreateBuffer(&bd, NULL, &g_waterRiverDiagBuf)) ||
                FAILED(dev->CreateUnorderedAccessView(g_waterRiverDiagBuf, &ud, &g_waterRiverDiagUav)) ||
                FAILED(dev->CreateBuffer(&sd2, NULL, &g_waterRiverDiagStaging)))
            {
                gi_release((IUnknown**)&g_waterRiverDiagUav);
            }
        }
        if (g_waterCsRiverObs == NULL || g_waterCsRiverCells == NULL)
        {
            log_core("mgsvcs_core: water river obstacles failed (3D river without interaction)");
        }
        // spray particles (optional)
        {
            int sok = 1;
            g_waterCsSpray = water_cs(dev, "water_spray_cs.hlsl", NULL);
            g_waterCsSprayEmit = water_cs(dev, "water_spray_emit_cs.hlsl", NULL);   // optional (far legs)
            g_inCreateMagenta = 1;
            ID3DBlob* vb = water_compile("water_spray_vs.hlsl", "vs_5_0", NULL);
            ID3DBlob* pb = water_compile("water_spray_ps.hlsl", "ps_5_0", NULL);
            sok = g_waterCsSpray != NULL && vb != NULL && pb != NULL &&
                SUCCEEDED(dev->CreateVertexShader(vb->GetBufferPointer(), vb->GetBufferSize(), NULL, &g_waterSprayVs)) &&
                SUCCEEDED(dev->CreatePixelShader(pb->GetBufferPointer(), pb->GetBufferSize(), NULL, &g_waterSprayPs));
            g_inCreateMagenta = 0;
            if (vb != NULL) vb->Release();
            if (pb != NULL) pb->Release();
            if (sok)
            {
                D3D11_BUFFER_DESC bd = {};
                bd.ByteWidth = kWaterSprayN * 48;   // SprayParticle (water_spray.hlsli): 3 x float4
                bd.Usage = D3D11_USAGE_DEFAULT;
                bd.BindFlags = D3D11_BIND_UNORDERED_ACCESS | D3D11_BIND_SHADER_RESOURCE;
                bd.MiscFlags = D3D11_RESOURCE_MISC_BUFFER_STRUCTURED;
                bd.StructureByteStride = 48;
                float* zero = (float*)calloc(kWaterSprayN * 12, sizeof(float));   // all dead
                D3D11_SUBRESOURCE_DATA init = { zero, 0, 0 };
                sok = zero != NULL && SUCCEEDED(dev->CreateBuffer(&bd, &init, &g_waterSprayBuf)) &&
                    SUCCEEDED(dev->CreateUnorderedAccessView(g_waterSprayBuf, NULL, &g_waterSprayUav)) &&
                    SUCCEEDED(dev->CreateShaderResourceView(g_waterSprayBuf, NULL, &g_waterSpraySrv));
                free(zero);
            }
            if (sok)
            {
                D3D11_BUFFER_DESC bd = {};
                bd.ByteWidth = 16;
                bd.Usage = D3D11_USAGE_DEFAULT;
                bd.BindFlags = D3D11_BIND_UNORDERED_ACCESS;
                D3D11_UNORDERED_ACCESS_VIEW_DESC ud = {};
                ud.Format = DXGI_FORMAT_R32_UINT;
                ud.ViewDimension = D3D11_UAV_DIMENSION_BUFFER;
                ud.Buffer.NumElements = 4;
                sok = SUCCEEDED(dev->CreateBuffer(&bd, NULL, &g_waterSprayCountBuf)) &&
                    SUCCEEDED(dev->CreateUnorderedAccessView(g_waterSprayCountBuf, &ud, &g_waterSprayCountUav));
            }
            if (sok)
            {
                D3D11_DEPTH_STENCIL_DESC dd = {};
                dd.DepthEnable = TRUE;
                dd.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ZERO;
                dd.DepthFunc = D3D11_COMPARISON_GREATER_EQUAL;   // Fox's reversed depth
                dd.FrontFace.StencilFunc = dd.BackFace.StencilFunc = D3D11_COMPARISON_ALWAYS;
                dd.FrontFace.StencilPassOp = dd.FrontFace.StencilFailOp = dd.FrontFace.StencilDepthFailOp = D3D11_STENCIL_OP_KEEP;
                dd.BackFace = dd.FrontFace;
                D3D11_BLEND_DESC bl = {};
                bl.RenderTarget[0].BlendEnable = TRUE;
                bl.RenderTarget[0].SrcBlend = D3D11_BLEND_ONE;               // premultiplied, as Fox's water
                bl.RenderTarget[0].DestBlend = D3D11_BLEND_INV_SRC_ALPHA;
                bl.RenderTarget[0].BlendOp = D3D11_BLEND_OP_ADD;
                bl.RenderTarget[0].SrcBlendAlpha = D3D11_BLEND_ONE;
                bl.RenderTarget[0].DestBlendAlpha = D3D11_BLEND_INV_SRC_ALPHA;
                bl.RenderTarget[0].BlendOpAlpha = D3D11_BLEND_OP_ADD;
                bl.RenderTarget[0].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
                sok = SUCCEEDED(dev->CreateDepthStencilState(&dd, &g_waterSprayDss)) &&
                    SUCCEEDED(dev->CreateBlendState(&bl, &g_waterSprayBs));
            }
            g_waterSprayReady = sok;
            log_core(sok ? "mgsvcs_core: water spray particles ready" : "mgsvcs_core: water spray particles failed (off)");
        }
        // caustics: surface map (optional)
        g_waterCsSurf = water_cs(dev, "water_surface_cs.hlsl", NULL);
        {
            D3D11_TEXTURE2D_DESC td = {};
            td.Width = td.Height = 512;
            td.MipLevels = td.ArraySize = 1;
            td.Format = DXGI_FORMAT_R32G32B32A32_FLOAT;
            td.SampleDesc.Count = 1;
            td.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS;
            D3D11_SAMPLER_DESC sd = {};
            sd.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
            sd.AddressU = sd.AddressV = sd.AddressW = D3D11_TEXTURE_ADDRESS_WRAP;
            sd.MaxLOD = D3D11_FLOAT32_MAX;
            if (g_waterCsSurf == NULL || FAILED(dev->CreateTexture2D(&td, NULL, &g_waterSurfTex)) ||
                FAILED(dev->CreateShaderResourceView(g_waterSurfTex, NULL, &g_waterSurfSrv)) ||
                FAILED(dev->CreateUnorderedAccessView(g_waterSurfTex, NULL, &g_waterSurfUav)) ||
                FAILED(dev->CreateSamplerState(&sd, &g_waterWrapSmp)))
            {
                gi_release((IUnknown**)&g_waterSurfUav);
                log_core("mgsvcs_core: water caustics failed (off)");
            }
        }
    }
    water_log_compiles("river map, obstacles, spray, caustics");
    if (!ok)
    {
        g_waterRiver3dFailed = 1;
        log_core("mgsvcs_core: water 3D river setup failed (rivers stay flat)");
        return 0;
    }
    g_waterRiver3dReady = 1;
    log_core("mgsvcs_core: water river map ready (flow map, obstacles, spray, caustics)");
    return 1;
}

// v2 tessellated river (deprecated, [water] river_3d = 1) and river v3's opt-in vertex displacement (river3_displacement > 0):
// the hull and domain shaders are compiled the first time a river draws with either switched on.
static int g_waterTessReady = 0;
static int g_waterTessFailed = 0;

static int water_prepare_tess_locked(ID3D11Device* dev)
{
    if (g_waterTessReady || g_waterTessFailed)
    {
        return g_waterTessReady;
    }
    int ok = 1;
    g_inCreateMagenta = 1;
    ID3DBlob* b = water_compile("water_river_tess_hs.hlsl", "hs_5_0", NULL);
    ok = ok && b != NULL && SUCCEEDED(dev->CreateHullShader(b->GetBufferPointer(), b->GetBufferSize(), NULL, &g_waterRiverHs));
    if (b != NULL) b->Release();
    b = water_compile("water_river_tess_ds.hlsl", "ds_5_0", NULL);
    ok = ok && b != NULL && SUCCEEDED(dev->CreateDomainShader(b->GetBufferPointer(), b->GetBufferSize(), NULL, &g_waterRiverDs));
    if (b != NULL) b->Release();
    g_inCreateMagenta = 0;
    g_waterTessReady = ok;
    g_waterTessFailed = !ok;
    water_log_compiles("river v2 tessellation");
    log_core(ok ? "mgsvcs_core: water river tessellation ready (v2 / v3 displacement)" :
                  "mgsvcs_core: water river tessellation failed (rivers stay flat)");
    return ok;
}

// Draws the river surface Fox is drawing right now (its vertex / index buffers are bound and valid) top-down
// into the world-anchored flow map, 4 instances for the 2x2 world tiles around the camera. Saves and
// restores everything it touches except the input assembler buffers, which it only reads.
static void water_river_draw_flow(ID3D11DeviceContext* ctx, UINT count, UINT start, INT base, int model)
{
    if (!g_waterRiverFlowCleared)
    {
        float zero[4] = { 0.0f, 0.0f, 0.0f, 0.0f };
        ctx->ClearRenderTargetView(g_waterRiverFlowRtv, zero);
        g_waterRiverFlowCleared = 1;
    }
    river3_record_scroll(ctx, model);   // Fox's material state (one thread; the flow pass pixels no longer write it)
    D3D11_PRIMITIVE_TOPOLOGY oTopo;
    ID3D11InputLayout* oIl = NULL;
    ID3D11VertexShader* oVs = NULL;
    ID3D11PixelShader* oPs = NULL;
    ID3D11GeometryShader* oGs = NULL;
    ID3D11HullShader* oHs = NULL;
    ID3D11DomainShader* oDs = NULL;
    ID3D11Buffer* oVsCb = NULL;
    ID3D11Buffer* oPsCb = NULL;
    ID3D11RasterizerState* oRs = NULL;
    D3D11_VIEWPORT oVp[D3D11_VIEWPORT_AND_SCISSORRECT_OBJECT_COUNT_PER_PIPELINE];
    UINT oVpN = D3D11_VIEWPORT_AND_SCISSORRECT_OBJECT_COUNT_PER_PIPELINE;
    ID3D11RenderTargetView* oRtv[D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT] = {};
    ID3D11DepthStencilView* oDsv = NULL;
    ID3D11DepthStencilState* oDss = NULL;
    UINT oRef = 0;
    ID3D11BlendState* oBs = NULL;
    float oBf[4];
    UINT oMask = 0;
    ctx->IAGetPrimitiveTopology(&oTopo);
    ctx->IAGetInputLayout(&oIl);
    ctx->VSGetShader(&oVs, NULL, NULL);
    ctx->PSGetShader(&oPs, NULL, NULL);
    ctx->GSGetShader(&oGs, NULL, NULL);
    ctx->HSGetShader(&oHs, NULL, NULL);
    ctx->DSGetShader(&oDs, NULL, NULL);
    ctx->VSGetConstantBuffers(12, 1, &oVsCb);
    ctx->PSGetConstantBuffers(12, 1, &oPsCb);
    ID3D11Buffer* oPsCb8 = NULL;   // river v3 constants (flow pass: scroll measurement)
    ctx->PSGetConstantBuffers(8, 1, &oPsCb8);
    ctx->RSGetState(&oRs);
    ctx->RSGetViewports(&oVpN, oVp);
    ctx->OMGetRenderTargets(D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT, oRtv, &oDsv);
    ctx->OMGetDepthStencilState(&oDss, &oRef);
    ctx->OMGetBlendState(&oBs, oBf, &oMask);

    D3D11_VIEWPORT vp = { 0.0f, 0.0f, 256.0f, 256.0f, 0.0f, 1.0f };
    float bf[4] = { 0.0f, 0.0f, 0.0f, 0.0f };
    ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    ctx->IASetInputLayout(g_waterRiverFlowIl);
    ctx->VSSetShader(model ? g_waterRiverFlowVsModel : g_waterRiverFlowVs, NULL, 0);
    ctx->GSSetShader(NULL, NULL, 0);
    ctx->HSSetShader(NULL, NULL, 0);
    ctx->DSSetShader(NULL, NULL, 0);
    g_origPSSet(ctx, model ? g_waterRiverFlowPsModel : g_waterRiverFlowPs, NULL, 0);
    ctx->VSSetConstantBuffers(12, 1, &g_waterCb);
    ctx->PSSetConstantBuffers(12, 1, &g_waterCb);
    ID3D11Buffer* r3cb = river3_cb();
    ctx->PSSetConstantBuffers(8, 1, &r3cb);   // NULL until v3 is ready: the flow PS then keeps the v2 behaviour
    ctx->RSSetState(g_waterRiverFlowRs);
    ctx->RSSetViewports(1, &vp);
    ID3D11UnorderedAccessView* flowUavs[2] = { g_waterFlowDiagUav, river3_scroll_uav() };
    if (flowUavs[0] != NULL || flowUavs[1] != NULL)
    {
        UINT keep[2] = { (UINT)-1, (UINT)-1 };
        ctx->OMSetRenderTargetsAndUnorderedAccessViews(1, &g_waterRiverFlowRtv, NULL, 1, 2, flowUavs, keep);
    }
    else
    {
        ctx->OMSetRenderTargets(1, &g_waterRiverFlowRtv, NULL);
    }
    InterlockedIncrement(&g_waterRiverFlowDraws5s);
    ctx->OMSetDepthStencilState(NULL, 0);   // defaults: no DSV bound; blend off, all channels written
    ctx->OMSetBlendState(NULL, bf, 0xffffffff);
    river3_prof_begin(ctx, 2);
    ctx->DrawIndexedInstanced(count, 4, start, base, 0);
    river3_prof_end(ctx);
    g_waterRiverFlowDrawn++;

    ctx->IASetPrimitiveTopology(oTopo);
    ctx->IASetInputLayout(oIl);
    ctx->VSSetShader(oVs, NULL, 0);
    g_origPSSet(ctx, oPs, NULL, 0);
    ctx->GSSetShader(oGs, NULL, 0);
    ctx->HSSetShader(oHs, NULL, 0);
    ctx->DSSetShader(oDs, NULL, 0);
    ctx->VSSetConstantBuffers(12, 1, &oVsCb);
    ctx->PSSetConstantBuffers(12, 1, &oPsCb);
    ctx->PSSetConstantBuffers(8, 1, &oPsCb8);
    gi_release((IUnknown**)&oPsCb8);
    ctx->RSSetState(oRs);
    ctx->RSSetViewports(oVpN, oVp);
    ctx->OMSetRenderTargets(D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT, oRtv, oDsv);
    ctx->OMSetDepthStencilState(oDss, oRef);
    ctx->OMSetBlendState(oBs, oBf, oMask);
    gi_release((IUnknown**)&oIl);
    gi_release((IUnknown**)&oVs);
    gi_release((IUnknown**)&oPs);
    gi_release((IUnknown**)&oGs);
    gi_release((IUnknown**)&oHs);
    gi_release((IUnknown**)&oDs);
    gi_release((IUnknown**)&oVsCb);
    gi_release((IUnknown**)&oPsCb);
    gi_release((IUnknown**)&oRs);
    for (int i = 0; i < D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT; ++i)
    {
        gi_release((IUnknown**)&oRtv[i]);
    }
    gi_release((IUnknown**)&oDsv);
    gi_release((IUnknown**)&oDss);
    gi_release((IUnknown**)&oBs);
}

// Obstacles from Fox's depth (PS t13 at a river draw) into the interaction field marks, river flow into
// its velocity cells (water_river_obstacle_cs). Saves and restores the CS bindings it touches.
static void water_river_obstacles(ID3D11DeviceContext* ctx, ID3D11Buffer* vsScene, ID3D11ShaderResourceView* depth)
{
    ID3D11ComputeShader* oCs = NULL;
    ID3D11Buffer* oCb[2] = { NULL, NULL };
    ID3D11ShaderResourceView* oSrv[2] = { NULL, NULL };
    ID3D11ShaderResourceView* oSrv2 = NULL;
    ID3D11Buffer* oCb5 = NULL;
    ID3D11SamplerState* oSmp2 = NULL;
    ID3D11UnorderedAccessView* oUav[3] = { NULL, NULL, NULL };
    ID3D11ShaderResourceView* nullSrv[2] = { NULL, NULL };
    ID3D11UnorderedAccessView* nullUav[3] = { NULL, NULL, NULL };
    double now = water_now();
    int diag = g_waterRiverDiagUav != NULL && g_waterRiverDiagPending == 0 && (now - g_waterRiverDiagT) > 5.0;
    if (diag)
    {
        UINT zero[4] = { 0, 0, 0, 0 };
        ctx->ClearUnorderedAccessViewUint(g_waterRiverDiagUav, zero);
    }
    ctx->CSGetShader(&oCs, NULL, NULL);
    ctx->CSGetConstantBuffers(2, 1, &oCb[0]);
    ctx->CSGetConstantBuffers(12, 1, &oCb[1]);
    ctx->CSGetShaderResources(0, 2, oSrv);
    ctx->CSGetShaderResources(2, 1, &oSrv2);
    ctx->CSGetConstantBuffers(5, 1, &oCb5);
    ctx->CSGetSamplers(2, 1, &oSmp2);
    ctx->CSGetUnorderedAccessViews(0, 3, oUav);
    {
        ID3D11ShaderResourceView* srv[2] = { g_waterRiverFlowSrv, depth };
        ID3D11UnorderedAccessView* uav[3] = { g_waterFieldUav[3], g_waterFlowVelUav, diag ? g_waterRiverDiagUav : NULL };
        D3D11_TEXTURE2D_DESC dd = {};
        ID3D11Resource* r = NULL;
        depth->GetResource(&r);
        if (r != NULL)
        {
            static_cast<ID3D11Texture2D*>(r)->GetDesc(&dd);
            r->Release();
        }
        ctx->CSSetConstantBuffers(2, 1, &vsScene);
        ctx->CSSetConstantBuffers(12, 1, &g_waterCb);
        ctx->CSSetShaderResources(0, 2, srv);
        ID3D11ShaderResourceView* fft = (g_waterFftValid && g_waterSeaRecent) ? g_waterSrv[kWDisp] : NULL;
        ctx->CSSetShaderResources(2, 1, &fft);
        ID3D11Buffer* sea = g_waterSeaRecent ? g_waterSeaCb : NULL;
        ctx->CSSetConstantBuffers(5, 1, &sea);
        ctx->CSSetSamplers(2, 1, &g_waterWrapSmp);
        ctx->CSSetUnorderedAccessViews(0, 3, uav, NULL);
        ctx->CSSetShader(g_waterCsRiverObs, NULL, 0);
        ctx->Dispatch((dd.Width / 2 + 7) / 8, (dd.Height / 2 + 7) / 8, 1);
        ctx->CSSetShader(g_waterCsRiverCells, NULL, 0);
        ctx->Dispatch(256 / 8, 256 / 8, 1);
    }
    ctx->CSSetUnorderedAccessViews(0, 3, nullUav, NULL);
    ctx->CSSetShaderResources(0, 2, nullSrv);
    if (diag)
    {
        ctx->CopyResource(g_waterRiverDiagStaging, g_waterRiverDiagBuf);
        if (g_waterRiverFlowStaging != NULL)
        {
            ctx->CopyResource(g_waterRiverFlowStaging, g_waterRiverFlowTex);
        }
        if (g_waterFlowDiagBuf != NULL && g_waterFlowDiagStaging != NULL)
        {
            ctx->CopyResource(g_waterFlowDiagStaging, g_waterFlowDiagBuf);
            UINT zero4[4] = { 0, 0, 0, 0 };
            ctx->ClearUnorderedAccessViewUint(g_waterFlowDiagUav, zero4);
        }
        g_waterRiverDiagT = now;
        InterlockedExchange(&g_waterRiverDiagPending, 1);
    }
    ctx->CSSetShader(oCs, NULL, 0);
    ctx->CSSetConstantBuffers(2, 1, &oCb[0]);
    ctx->CSSetConstantBuffers(12, 1, &oCb[1]);
    ctx->CSSetShaderResources(0, 2, oSrv);
    ctx->CSSetShaderResources(2, 1, &oSrv2);
    ctx->CSSetConstantBuffers(5, 1, &oCb5);
    ctx->CSSetSamplers(2, 1, &oSmp2);
    gi_release((IUnknown**)&oSrv2);
    gi_release((IUnknown**)&oCb5);
    gi_release((IUnknown**)&oSmp2);
    ctx->CSSetUnorderedAccessViews(0, 3, oUav, NULL);
    gi_release((IUnknown**)&oCs);
    for (int i = 0; i < 2; ++i)
    {
        gi_release((IUnknown**)&oCb[i]);
        gi_release((IUnknown**)&oSrv[i]);
    }
    for (int i = 0; i < 3; ++i)
    {
        gi_release((IUnknown**)&oUav[i]);
    }
}


// Main view or a side pass? Fox draws water in other passes too (in-game 2026-10-06: an ocean pass from a camera
// at (0, 1198, 0) ran the per-frame obstacle work; at 1080p rivers drew at 960x540). The main view reads the
// main depth buffer (the one Fox's lighting combine reads, noted below) or, for half-resolution water, a
// depth half its width with a matching viewport. Counts per kind for the log.
static ID3D11Resource* g_waterMainDepth = NULL;   // not referenced (pointer identity only)
static UINT g_waterMainDepthW = 0, g_waterMainDepthH = 0;
// The lighting combine is drawn once per frame, before the rivers (normal or rain combine): its count is the rivers' frame clock
// (2026-10-18: "first main river draw after a 4 ms gap" fired ~21 times a second in Africa and ~once a second in Afghanistan in
// rain, so the river's solve, time and flow pattern jumped - the flicker on Afghanistan's rivers, HYPOTHESIS until the log line
// "river passes (5 s)" confirms it).
static volatile LONG g_waterCombineSerial = 0;
static double g_waterCombineT = -10.0;
static LONG g_waterRiverFrameSerial = -1;
static LONG g_waterRiverMainById = 0, g_waterRiverMainByHalf = 0, g_waterRiverMainBySize = 0, g_waterRiverFrames5s = 0;
static double g_waterRiverPassLogT = -10.0;
static LONG g_waterCombineSerialLog = 0;
static LONG g_waterPassMain = 0, g_waterPassOther = 0;
static UINT g_waterPassOtherVpW = 0, g_waterPassOtherDepthW = 0;

static void water_note_main_depth(ID3D11DeviceContext* ctx)
{
    ID3D11ShaderResourceView* dsrv = NULL;
    ctx->PSGetShaderResources(11, 1, &dsrv);   // combine t11 = depth
    if (dsrv != NULL)
    {
        ID3D11Resource* r = NULL;
        dsrv->GetResource(&r);
        if (r != NULL)
        {
            ID3D11Texture2D* t2 = NULL;
            D3D11_TEXTURE2D_DESC dd = {};
            if (SUCCEEDED(r->QueryInterface(__uuidof(ID3D11Texture2D), (void**)&t2)) && t2 != NULL)
            {
                t2->GetDesc(&dd);
                t2->Release();
            }
            g_waterMainDepth = r;
            g_waterMainDepthW = dd.Width;
            g_waterMainDepthH = dd.Height;
            r->Release();
            InterlockedIncrement(&g_waterCombineSerial);
            g_waterCombineT = water_now();
        }
        dsrv->Release();
    }
}

// The underwater view's inputs from a main water draw: Fox's scene constants (b2 VS, copied into our buffer) and its depth (PS t13)
static void water_uw_note(ID3D11DeviceContext* ctx, ID3D11Device* dev)
{
    if (!g_waterUnderwater || dev == NULL)
    {
        return;
    }
    ID3D11Buffer* sc = NULL;
    ctx->VSGetConstantBuffers(2, 1, &sc);
    if (sc != NULL)
    {
        D3D11_BUFFER_DESC bd = {};
        sc->GetDesc(&bd);
        if (g_uwSceneCb != NULL)
        {
            D3D11_BUFFER_DESC od = {};
            g_uwSceneCb->GetDesc(&od);
            if (od.ByteWidth != bd.ByteWidth)
            {
                gi_release((IUnknown**)&g_uwSceneCb);
            }
        }
        if (g_uwSceneCb == NULL)
        {
            D3D11_BUFFER_DESC nd = {};
            nd.ByteWidth = bd.ByteWidth;
            nd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
            nd.Usage = D3D11_USAGE_DEFAULT;
            dev->CreateBuffer(&nd, NULL, &g_uwSceneCb);
        }
        if (g_uwSceneCb != NULL)
        {
            ctx->CopyResource(g_uwSceneCb, sc);
        }
        sc->Release();
    }
    ID3D11ShaderResourceView* d = NULL;
    ctx->PSGetShaderResources(13, 1, &d);
    if (d != NULL)
    {
        gi_release((IUnknown**)&g_uwDepthSrv);
        g_uwDepthSrv = d;   // keeps the reference
    }
    g_uwNoteT = water_now();
}

static int water_is_main_pass(ID3D11DeviceContext* ctx, int river)
{
    D3D11_VIEWPORT vp[1] = {};
    UINT nvp = 1;
    ctx->RSGetViewports(&nvp, vp);
    ID3D11ShaderResourceView* dsrv = NULL;
    ctx->PSGetShaderResources(13, 1, &dsrv);
    D3D11_TEXTURE2D_DESC dd = {};
    ID3D11Resource* r = NULL;
    if (dsrv != NULL)
    {
        dsrv->GetResource(&r);
        if (r != NULL)
        {
            ID3D11Texture2D* t2 = NULL;
            if (SUCCEEDED(r->QueryInterface(__uuidof(ID3D11Texture2D), (void**)&t2)) && t2 != NULL)
            {
                t2->GetDesc(&dd);
                t2->Release();
            }
            r->Release();   // identity only
        }
        dsrv->Release();
    }
    int main;
    if (g_waterMainDepth != NULL)
    {
        int byId = r == g_waterMainDepth;
        int byHalf = nvp > 0 && dd.Width * 2 == g_waterMainDepthW && (UINT)vp[0].Width == dd.Width;
        // rivers: a full-resolution pass whose depth is another texture of the main depth's size (a copy) is the main view too
        int bySize = river && nvp > 0 && dd.Width == g_waterMainDepthW && dd.Height == g_waterMainDepthH && (UINT)vp[0].Width == dd.Width;
        main = byId || byHalf || bySize;
        if (river)
        {
            if (byId)
            {
                InterlockedIncrement(&g_waterRiverMainById);
            }
            else if (byHalf)
            {
                InterlockedIncrement(&g_waterRiverMainByHalf);
            }
            else if (bySize)
            {
                InterlockedIncrement(&g_waterRiverMainBySize);
            }
        }
    }
    else
    {
        main = nvp > 0 && vp[0].Width >= 320.0f && dd.Width == (UINT)vp[0].Width;
    }
    if (main)
    {
        InterlockedIncrement(&g_waterPassMain);
        if (river)
        {
            InterlockedIncrement(&g_waterRiverDrawsMain);
            g_waterRiverDepthW = dd.Width;
            g_waterRiverDepthH = dd.Height;
        }
    }
    else
    {
        InterlockedIncrement(&g_waterPassOther);
        g_waterPassOtherVpW = nvp > 0 ? (UINT)vp[0].Width : 0;
        g_waterPassOtherDepthW = dd.Width;
        if (river)
        {
            InterlockedIncrement(&g_waterRiverDrawsOther);
            g_waterRiverOtherW = nvp > 0 ? (UINT)vp[0].Width : 0;
            g_waterRiverOtherH = nvp > 0 ? (UINT)vp[0].Height : 0;
        }
    }
    return main;
}

// Fox river surface / overlay draw (indexed triangle list) -> tessellated and displaced. Returns 1 if drawn.
// model = 1: a Fox river MODEL piece (VS 1873e63e / 98832145): into the river map and through river v3 like a tiled river surface,
// drawn with our port of its own pixel shader (no tessellation, no debug overlay: those are built for the tiled river's inputs)
static int water_river3d_draw(ID3D11DeviceContext* ctx, ID3D11Device* dev, CsDrawFn issue, void* fn, UINT a, UINT b, INT c, int model)
{
    D3D11_PRIMITIVE_TOPOLOGY topo;
    ctx->IAGetPrimitiveTopology(&topo);
    if (topo != D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST)
    {
        return 0;
    }
    // the river surface: the known surface VS build, or another build of the river VS under one of the Tl family's pixel shaders
    // (the overlay layers - OlHnm whitewater, downwash - share the VS code)
    int surface = model || t_lastVs == g_waterRiverVs[0] || (water_is_river_vs_other(t_lastVs) && water_fox_ps_slot(t_lastPs) >= 2);
    int handled = 0;
    int mainPass = water_is_main_pass(ctx, 1);
    AcquireSRWLockExclusive(&g_waterLock);
    if (water_prepare_locked(dev) && water_river3d_prepare_locked(dev))
    {
        double now = water_now();
        // a new frame: this frame's lighting combine has been drawn since the river's last frame (the old 4 ms gap only when no
        // combine was seen for half a second)
        int combineLive = (now - g_waterCombineT) < 0.5;
        int newFrame = mainPass && (combineLive ? (g_waterCombineSerial != g_waterRiverFrameSerial) : (now - g_waterLastRiverMain) > 0.004);
        if (newFrame)
        {
            g_waterRiverFrameSerial = g_waterCombineSerial;
            InterlockedIncrement(&g_waterRiverFrames5s);
            water_uw_note(ctx, dev);
        }
        if (now - g_waterRiverPassLogT > 5.0)
        {
            // which river draws count as the main view, and why (log "river passes (5 s)"; see water_is_main_pass)
            char line[256];
            _snprintf_s(line, sizeof(line), _TRUNCATE, "mgsvcs_core: river passes (5 s): main %ld (same depth %ld, half %ld, same size %ld), "
                "other %ld (last: viewport %ux%u, depth %u); main depth %ux%u; combine frames %ld, river frames %ld",
                g_waterRiverDrawsMain, g_waterRiverMainById, g_waterRiverMainByHalf, g_waterRiverMainBySize, g_waterRiverDrawsOther,
                g_waterRiverOtherW, g_waterRiverOtherH, g_waterPassOtherDepthW, g_waterMainDepthW, g_waterMainDepthH,
                g_waterCombineSerial - g_waterCombineSerialLog, g_waterRiverFrames5s);
            log_core(line);
            g_waterRiverDrawsMain = g_waterRiverDrawsOther = 0;
            g_waterRiverMainById = g_waterRiverMainByHalf = g_waterRiverMainBySize = g_waterRiverFrames5s = 0;
            g_waterRiverPassLogT = now;
            g_waterCombineSerialLog = g_waterCombineSerial;
        }
        if (newFrame)
        {
            // new frame: flow map from last frame's river surfaces, then start a fresh list
            float params[64];
            if (g_waterLastOcean < 0.0 || (now - g_waterLastOcean) > 1.0)
            {
                water_pause_probe(ctx, dev, 2);   // no sea in view: the river's material tells us about pause
            }
            double sim = water_sim_now();
            water_fill_params(params, (float)fmod(sim, 256.0));
            ctx->UpdateSubresource(g_waterCb, 0, NULL, params, 0, 0);
            g_waterRiverFlowDrawn = 0;
            g_waterRiverFlowValid = g_waterRiverFlowCleared;   // the map persists; filled by earlier frames
            g_waterRiverFieldRan = 0;
            {
                // river v3: terrain-aware steady flow from the river map of the previous frames. Additive for now (it is
                // shown through the river3 views): the v2 depth-band field below keeps running until v3 has its own foam
                ID3D11Buffer* r3Scene = NULL;
                ID3D11ShaderResourceView* r3Depth = NULL;
                ctx->VSGetConstantBuffers(2, 1, &r3Scene);
                ctx->PSGetShaderResources(13, 1, &r3Depth);
                river3_frame(ctx, dev, r3Scene, r3Depth);
                gi_release((IUnknown**)&r3Scene);
                gi_release((IUnknown**)&r3Depth);
            }
            if (g_waterRiverInteract && g_waterInteract && g_waterFieldReady && g_waterRiverFlowValid &&
                g_waterCsRiverObs != NULL && g_waterCsRiverCells != NULL && !g_waterPaused && !river3_surface_ready())
            {
                ID3D11Buffer* vsScene = NULL;
                ID3D11Buffer* psScene = NULL;
                ID3D11ShaderResourceView* depth = NULL;
                ctx->VSGetConstantBuffers(2, 1, &vsScene);
                ctx->PSGetConstantBuffers(2, 1, &psScene);
                ctx->PSGetShaderResources(13, 1, &depth);
                if (vsScene != NULL && psScene != NULL && depth != NULL)
                {
                    float fdt = g_waterLastField < 0.0 ? 0.016f : (float)(sim - g_waterLastField);
                    fdt = fdt < 0.0f ? 0.0f : (fdt > 0.05f ? 0.05f : fdt);
                    water_river_obstacles(ctx, vsScene, depth);
                    g_waterFieldRiverMode = 1;
                    water_run_field(ctx, vsScene, fdt);   // river mode: camera from Fox's VS view matrix
                    g_waterFieldRiverMode = 0;
                    g_waterFieldDt = fdt;
                    g_waterLastField = sim;
                    g_waterRiverFieldRan = 1;
                }
                gi_release((IUnknown**)&vsScene);
                gi_release((IUnknown**)&psScene);
                gi_release((IUnknown**)&depth);
            }
            water_fill_params(params, (float)fmod(sim, 256.0));   // now with the flow map valid flag
            ctx->UpdateSubresource(g_waterCb, 0, NULL, params, 0, 0);
        }
        g_waterLastRiver3d = now;
        if (mainPass)
        {
            g_waterLastRiverMain = now;
        }
        if (surface && mainPass)
        {
            if (!model || (g_waterRiverFlowVsModel != NULL && g_waterRiverFlowPsModel != NULL))
            {
                water_river_draw_flow(ctx, a, b, c, model);   // this river piece into the map, while its buffers are valid
            }
            g_waterRiverFlowValid = 1;
        }
        int tessellate = !model && g_waterRiver3d && water_prepare_tess_locked(dev);   // the older tessellated river (v2); river v3 runs without it
        if (!tessellate)
        {
            // Fox's surface, then river v3's per-pixel pass (debug views, or the foam look when the surface shader is off) over it.
            // The main view's surface draws (Fox's TlHnmRpl pixel shader, slot 2) use our port of that shader with the v3 changes.
            if (model && mainPass && river3_model_active() && t_lastPs != NULL &&
                (t_lastPs == g_waterRiverModelPs[0] || t_lastPs == g_waterRiverModelPs[1]))
            {
                vxw_bind(ctx);   // lighting session (ADR-0039): voxel reflections behind the river SSR
                river3_surface_draw(ctx, issue, fn, a, b, c, 1);
                if (!g_waterLoggedRiverModel)
                {
                    g_waterLoggedRiverModel = 1;
                    log_core("mgsvcs_core: river model drawn with river v3 (our port of Fox's river-model shader)");
                }
            }
            else if (!model && surface && mainPass && river3_surface_active() && t_lastPs != NULL && water_fox_ps_slot(t_lastPs) == 2)
            {
                vxw_bind(ctx);   // lighting session (ADR-0039): voxel reflections behind the river SSR
                river3_surface_draw(ctx, issue, fn, a, b, c, 0);
            }
            else
            {
                issue(ctx, fn, a, b, c);
            }
            if (surface && mainPass)
            {
                if (!model)
                {
                    river3_overlay_draw(ctx, issue, fn, a, b, c);
                }
                river3_spray_after_piece(ctx);
            }
            handled = 1;
            if (!g_waterLoggedRiver3d)
            {
                g_waterLoggedRiver3d = 1;
                log_core("mgsvcs_core: water river drawn (first time, river v3 without tessellation)");
            }
        }
        ID3D11HullShader* oHs = NULL;
        ID3D11DomainShader* oDs = NULL;
        ID3D11Buffer* oCb[4] = { NULL, NULL, NULL, NULL };   // HS b2, HS b12, DS b2, DS b12
        ID3D11ShaderResourceView* oSrv[2] = { NULL, NULL };
        ID3D11SamplerState* oSmp[2] = { NULL, NULL };
        ID3D11Buffer* scene = NULL;
        int r3 = river3_use_ds() && tessellate && river3_prepare_ds_locked(dev);   // v3 domain shader + its textures (opt-in: river3_displacement > 0)
        ID3D11ShaderResourceView* oSrvX[2] = { NULL, NULL };   // DS t2..t3 (v3 only)
        ID3D11Buffer* oDsCb8 = NULL;
        ctx->HSGetShader(&oHs, NULL, NULL);
        ctx->DSGetShader(&oDs, NULL, NULL);
        ctx->HSGetConstantBuffers(2, 1, &oCb[0]);
        ctx->HSGetConstantBuffers(12, 1, &oCb[1]);
        ctx->DSGetConstantBuffers(2, 1, &oCb[2]);
        ctx->DSGetConstantBuffers(12, 1, &oCb[3]);
        ctx->DSGetShaderResources(0, 2, oSrv);
        ctx->DSGetSamplers(0, 2, oSmp);
        if (r3)
        {
            ctx->DSGetShaderResources(2, 2, oSrvX);
            ctx->DSGetConstantBuffers(8, 1, &oDsCb8);
        }
        ctx->VSGetConstantBuffers(2, 1, &scene);
        if (scene != NULL && tessellate)
        {
            ctx->HSSetShader(g_waterRiverHs, NULL, 0);
            ctx->DSSetShader(r3 ? river3_ds() : g_waterRiverDs, NULL, 0);
            ctx->HSSetConstantBuffers(2, 1, &scene);
            ctx->HSSetConstantBuffers(12, 1, &g_waterCb);
            ctx->DSSetConstantBuffers(2, 1, &scene);
            ctx->DSSetConstantBuffers(12, 1, &g_waterCb);
            if (r3)
            {
                ID3D11ShaderResourceView* r3s[3];
                river3_ds_srvs(r3s);
                ID3D11ShaderResourceView* dsSrv4[4] = { g_waterRiverFlowSrv, r3s[0], r3s[1], r3s[2] };
                ID3D11Buffer* cb8 = river3_cb();
                ctx->DSSetConstantBuffers(8, 1, &cb8);
                ctx->DSSetShaderResources(0, 4, dsSrv4);
            }
            else
            {
                ID3D11ShaderResourceView* dsSrv[2] = { g_waterRiverFlowSrv, g_waterRiverFieldRan ? g_waterFieldSrv[2] : NULL };
                ID3D11SamplerState* dsSmp[2] = { g_waterRiverFlowSmp, g_waterRiverFieldSmp };
                ctx->DSSetShaderResources(0, 2, dsSrv);
                ctx->DSSetSamplers(0, 2, dsSmp);
            }
            ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_3_CONTROL_POINT_PATCHLIST);
            issue(ctx, fn, a, b, c);
            ctx->IASetPrimitiveTopology(topo);
            ctx->HSSetShader(oHs, NULL, 0);
            ctx->DSSetShader(oDs, NULL, 0);
            ctx->HSSetConstantBuffers(2, 1, &oCb[0]);
            ctx->HSSetConstantBuffers(12, 1, &oCb[1]);
            ctx->DSSetConstantBuffers(2, 1, &oCb[2]);
            ctx->DSSetConstantBuffers(12, 1, &oCb[3]);
            ctx->DSSetShaderResources(0, 2, oSrv);
            ctx->DSSetSamplers(0, 2, oSmp);
            if (r3)
            {
                ctx->DSSetShaderResources(2, 2, oSrvX);
                ctx->DSSetConstantBuffers(8, 1, &oDsCb8);
            }
            if (surface && mainPass)
            {
                river3_overlay_draw(ctx, issue, fn, a, b, c);   // per-pixel pass over Fox's surface (debug views today)
            }
            handled = 1;
            g_waterRiver3dDraws[surface ? 0 : 1]++;
            if (!g_waterLoggedRiver3d)
            {
                g_waterLoggedRiver3d = 1;
                log_core("mgsvcs_core: water 3D river drawn (first time)");
            }
            if (now - g_waterRiver3dLogT > 5.0)
            {
                char line[200];
                sprintf_s(line, sizeof(line), "mgsvcs_core: water 3D river last 5 s: %ld surface, %ld overlay draws; main pass %ld "
                    "(depth %ux%u), other passes %ld (last %ux%u); amp %.2f debug %d", g_waterRiver3dDraws[0], g_waterRiver3dDraws[1],
                    g_waterRiverDrawsMain, g_waterRiverDepthW, g_waterRiverDepthH, g_waterRiverDrawsOther, g_waterRiverOtherW,
                    g_waterRiverOtherH, g_waterRiverWaveAmp, g_waterRiver3dDebug);
                g_waterRiverDrawsMain = g_waterRiverDrawsOther = 0;
                sprintf_s(line, sizeof(line), "mgsvcs_core: water passes (5 s): main %ld, other %ld (last other: viewport %u, depth %u; main depth %u)",
                    g_waterPassMain, g_waterPassOther, g_waterPassOtherVpW, g_waterPassOtherDepthW, g_waterMainDepthW);
                log_core(line);
                g_waterPassMain = g_waterPassOther = 0;
                log_core(line);
                g_waterRiver3dDraws[0] = g_waterRiver3dDraws[1] = 0;
                g_waterRiver3dLogT = now;
            }
        }
        gi_release((IUnknown**)&scene);
        gi_release((IUnknown**)&oHs);
        gi_release((IUnknown**)&oDs);
        for (int i = 0; i < 4; ++i)
        {
            gi_release((IUnknown**)&oCb[i]);
        }
        for (int i = 0; i < 2; ++i)
        {
            gi_release((IUnknown**)&oSrv[i]);
            gi_release((IUnknown**)&oSmp[i]);
            gi_release((IUnknown**)&oSrvX[i]);
        }
        gi_release((IUnknown**)&oDsCb8);
    }
    ReleaseSRWLockExclusive(&g_waterLock);
    return handled;
}

// Caustics, at the lighting combine (called from gi_draw before Fox's combine draw): fills the water surface
// map around the camera (water_surface_cs) from last frame's river map / field / FFT and sea level. Returns 1
// with the map and our constants to bind (t17, b11), 0 when there is no water near or caustics are off.
static ID3D11ShaderResourceView* water_wet_srv(void)
{
    return g_waterRiverWetSrv != NULL ? g_waterRiverWetSrv : g_waterWetSrv;
}

// The combine's extra caustics inputs (water_caustics.hlsli): b9 the sun pass's settings, t24 the atmosphere's transmittance,
// t25 river v3's fine ripples. Bound around the combine draw by gi_draw (mgsvcs_core.cpp), the old bindings put back after.
static ID3D11Buffer* g_waCaOldB9 = NULL;
static ID3D11Buffer* g_waCaSunCb = NULL;
static ID3D11ShaderResourceView* g_waCaOldT[2] = { NULL, NULL };
static int g_waCaBound = 0;

static void water_caustics_bind_extra(ID3D11DeviceContext* ctx)
{
    g_waCaBound = 1;
    g_waCaSunCb = NULL;
    g_waCaOldB9 = NULL;
    if (g_waterCaReflSync)
    {
        g_waCaSunCb = water_sun_cb_bind(ctx, &g_waCaOldB9);   // PS b9 (NULL when the sun pass is off: the shader keeps Fox's tap)
    }
    else
    {
        ctx->PSGetConstantBuffers(9, 1, &g_waCaOldB9);
        ID3D11Buffer* none = NULL;
        ctx->PSSetConstantBuffers(9, 1, &none);
    }
    ID3D11ShaderResourceView* v3in[4] = { NULL, NULL, NULL, NULL };
    if (g_waterCaRiverWaves)
    {
        river3_caustic_inputs(v3in);
    }
    ID3D11ShaderResourceView* t[2] = { (g_waterCaReflSync && g_waterAtmoTransFn != NULL) ? g_waterAtmoTransFn() : NULL, v3in[3] };
    ctx->PSGetShaderResources(24, 2, g_waCaOldT);
    ctx->PSSetShaderResources(24, 2, t);
}

static void water_caustics_unbind_extra(ID3D11DeviceContext* ctx)
{
    if (!g_waCaBound)
    {
        return;
    }
    g_waCaBound = 0;
    water_sun_cb_restore(ctx, g_waCaSunCb, g_waCaOldB9);   // puts the old b9 back, releases both
    g_waCaSunCb = NULL;
    g_waCaOldB9 = NULL;
    ctx->PSSetShaderResources(24, 2, g_waCaOldT);
    gi_release((IUnknown**)&g_waCaOldT[0]);
    gi_release((IUnknown**)&g_waCaOldT[1]);
}

static int water_caustics_prepare(ID3D11DeviceContext* ctx, ID3D11Buffer* sceneCb, ID3D11ShaderResourceView** surf,
    ID3D11ShaderResourceView** fftSlope, ID3D11Buffer** waterCb, ID3D11Buffer** seaCb)
{
    // also feeds the waterline weathering (sea level, wave height at the legs): runs for either
    if (!g_waterEnable || g_waterLive == 0 || !(g_waterCausticLight || g_waterWeathering > 0.0f) || g_waterFailed ||
        sceneCb == NULL)
    {
        return 0;
    }
    ID3D11Device* dev = NULL;
    ctx->GetDevice(&dev);
    if (dev == NULL)
    {
        return 0;
    }
    int ok = 0;
    AcquireSRWLockExclusive(&g_waterLock);
    g_waterRiverWetSrv = NULL;
    if (water_prepare_locked(dev) && water_river3d_prepare_locked(dev) && g_waterSurfUav != NULL)
    {
        double now = water_now();
        int river = g_waterRiverFlowValid && g_waterLastRiver3d >= 0.0 && (now - g_waterLastRiver3d) < 2.0;
        g_waterSeaRecent = g_waterSeaCopied && g_waterLastOcean >= 0.0 && (now - g_waterLastOcean) < 2.0;
        if (river || g_waterSeaRecent)
        {
            float params[64];
            g_waterSurfRan = 1;
            if (river && !g_waterSeaRecent)
            {
                g_waterRiverWetSrv = river3_wet_pass(ctx, dev, sceneCb);   // before the constants: p[47] says whether it ran
            }
            water_fill_params(params, (float)fmod(water_sim_now(), 256.0));
            ctx->UpdateSubresource(g_waterCb, 0, NULL, params, 0, 0);

            ID3D11ComputeShader* oCs = NULL;
            ID3D11Buffer* oCb[3] = { NULL, NULL, NULL };   // b2, b5, b12
            ID3D11ShaderResourceView* oSrv[6] = { NULL, NULL, NULL, NULL, NULL, NULL };
            ID3D11SamplerState* oSmp[3] = { NULL, NULL, NULL };
            ID3D11UnorderedAccessView* oUav = NULL;
            ID3D11ShaderResourceView* nullSrv[6] = { NULL, NULL, NULL, NULL, NULL, NULL };
            ID3D11ShaderResourceView* v3in[4] = { NULL, NULL, NULL, NULL };
            if (g_waterCaRiverSync || g_waterCaRiverWaves)
            {
                river3_caustic_inputs(v3in);   // t3 flow, t4 waves, t5 wakes (water_surface_cs.hlsl)
            }
            ID3D11UnorderedAccessView* nullUav = NULL;
            ctx->CSGetShader(&oCs, NULL, NULL);
            ctx->CSGetConstantBuffers(2, 1, &oCb[0]);
            ctx->CSGetConstantBuffers(5, 1, &oCb[1]);
            ctx->CSGetConstantBuffers(12, 1, &oCb[2]);
            ctx->CSGetShaderResources(0, 6, oSrv);
            ctx->CSGetSamplers(0, 3, oSmp);
            ctx->CSGetUnorderedAccessViews(0, 1, &oUav);
            ID3D11ShaderResourceView* srv[6] = { g_waterRiverFlowSrv, g_waterRiverFieldRan ? g_waterFieldSrv[2] : NULL,
                g_waterFftValid ? g_waterSrv[kWDisp] : NULL, v3in[0], v3in[1], v3in[2] };
            ID3D11SamplerState* smp[3] = { g_waterRiverFlowSmp, g_waterRiverFieldSmp, g_waterWrapSmp };
            river3_prof_begin(ctx, 6);   // caustics surface map (menu Performance)
            ctx->CSSetShader(g_waterCsSurf, NULL, 0);
            ctx->CSSetConstantBuffers(2, 1, &sceneCb);
            ctx->CSSetConstantBuffers(5, 1, &g_waterSeaCb);
            ctx->CSSetConstantBuffers(12, 1, &g_waterCb);
            ctx->CSSetShaderResources(0, 6, srv);
            ctx->CSSetSamplers(0, 3, smp);
            ctx->CSSetUnorderedAccessViews(0, 1, &g_waterSurfUav, NULL);
            // ocean v2: its waves into the map (b11 settings, t6 displacement); none = the previous sea's FFT as before
            ID3D11Buffer* oCb11 = NULL;
            ID3D11ShaderResourceView* oT6 = NULL;
            ctx->CSGetConstantBuffers(11, 1, &oCb11);
            ctx->CSGetShaderResources(6, 1, &oT6);
            ID3D11Buffer* o2cb = ocean2_ready() && g_o2Valid ? g_o2Cb : NULL;
            ID3D11ShaderResourceView* o2d = o2cb != NULL ? g_o2DispSrv : NULL;
            ctx->CSSetConstantBuffers(11, 1, &o2cb);
            ctx->CSSetShaderResources(6, 1, &o2d);
            ctx->Dispatch(512 / 8, 512 / 8, 1);
            ctx->CSSetUnorderedAccessViews(0, 1, &nullUav, NULL);
            ctx->CSSetConstantBuffers(11, 1, &oCb11);
            ctx->CSSetShaderResources(6, 1, &oT6);
            gi_release((IUnknown**)&oCb11);
            gi_release((IUnknown**)&oT6);
            river3_prof_end(ctx);
            ctx->CSSetShaderResources(0, 6, nullSrv);
            ctx->CSSetShader(oCs, NULL, 0);
            ctx->CSSetConstantBuffers(2, 1, &oCb[0]);
            ctx->CSSetConstantBuffers(5, 1, &oCb[1]);
            ctx->CSSetConstantBuffers(12, 1, &oCb[2]);
            ctx->CSSetShaderResources(0, 6, oSrv);
            ctx->CSSetSamplers(0, 3, oSmp);
            ctx->CSSetUnorderedAccessViews(0, 1, &oUav, NULL);
            gi_release((IUnknown**)&oCs);
            for (int i = 0; i < 3; ++i)
            {
                gi_release((IUnknown**)&oCb[i]);
                gi_release((IUnknown**)&oSmp[i]);
            }
            for (int i = 0; i < 6; ++i)
            {
                gi_release((IUnknown**)&oSrv[i]);
            }
            gi_release((IUnknown**)&oUav);
            *surf = g_waterSurfSrv;
            *fftSlope = (g_waterSeaRecent && g_waterFftValid) ? (ocean2_ready() && g_o2Valid ? g_o2NormSrv : g_waterSrv[kWSlope]) : NULL;
            *waterCb = g_waterCb;
            *seaCb = g_waterSeaRecent ? g_waterSeaCb : NULL;
            ok = 1;
            if (!g_waterLoggedCaustics)
            {
                g_waterLoggedCaustics = 1;
                log_core(river ? "mgsvcs_core: water caustics ran at the combine (river)" :
                                 "mgsvcs_core: water caustics ran at the combine (ocean)");
            }
        }
        else
        {
            g_waterSurfRan = 0;
        }
    }
    ReleaseSRWLockExclusive(&g_waterLock);
    dev->Release();
    return ok;
}

static int water_draw(ID3D11DeviceContext* ctx, CsDrawFn issue, void* fn, UINT a, UINT b, INT c, int indexed)
{
    ID3D11PixelShader* ps;
    int slot;
    ID3D11Device* dev = NULL;
    int handled = 0;
    if (!g_waterEnable || g_waterLive == 0 || g_waterFailed || fn == NULL || g_origPSSet == NULL ||
        t_lastPsCtx != ctx || t_lastPs == NULL)
    {
        return 0;
    }
    if (indexed && t_lastVsCtx == ctx && river3_enabled() && river3_is_terrain_vs(t_lastVs))
    {
        river3_terrain_capture(ctx);   // Fox's terrain heightmap + constants (throttled), the draw itself is untouched
        return 0;
    }
    if ((t_lastPs == g_toneOrigPs && g_toneOrigPs != NULL) ||
        water_is_volfog(t_lastPs, 0, 2))
    {
        water_note_main_depth(ctx);
        return 0;
    }
    if (g_bloomGradeOrigPs != NULL && t_lastPs == g_bloomGradeOrigPs)
    {
        underwater_at_grade(ctx);   // Fox's colour grade: the photo camera under water (amendment 31); the grade itself draws as usual
        return 0;
    }
    if (t_lastPs != NULL && (t_lastPs == g_waterFoxSplashPs[0] || t_lastPs == g_waterFoxSplashPs[1] || t_lastPs == g_waterFoxSplashPs[2] ||
        t_lastPs == g_waterFoxSplashPs[3] || t_lastPs == g_waterFoxSplashPs[4]))
    {
        // at sea (our ocean drawn this second, no river recently): our wave impacts replace Fox's leg splashes
        double now = water_now();
        if (t_lastPs == g_waterFoxSplashPs[0])
        {
            river3_capture_fox_spray(ctx);   // Fox's liquid texture / constants, so river spray can be drawn with Fox's own look
        }
        if (g_waterHideFoxSplash && g_waterLastOceanMain >= 0.0 && (now - g_waterLastOceanMain) < 1.0 &&
            (g_waterLastRiver3d < 0.0 || (now - g_waterLastRiver3d) > 2.0))
        {
            return 1;   // handled = not drawn
        }
        // at a river: river v3 throws spray at every rock and leg, so Fox's (placed at a few rocks only) goes
        if (river3_hides_fox_spray(now))
        {
            return 1;
        }
        // a bullet / grenade splash on a river: Fox's splash as it is, then the hit marker (waves and rings at that spot)
        if ((t_lastPs == g_waterFoxSplashPs[0] || t_lastPs == g_waterFoxSplashPs[3]) && river3_hits_after_splash(ctx, issue, fn, a, b, c))
        {
            return 1;
        }
        return 0;
    }
    if (t_lastPs == g_waterRainPs[0] || (g_waterRainPs[1] != NULL && t_lastPs == g_waterRainPs[1]) ||
        water_is_volfog(t_lastPs, 2, 2))
    {
        water_note_main_depth(ctx);
        g_waterRainSeen = water_now();   // it is raining (Fox's rain lighting combine is being drawn)
        if (!g_waterRiver3d && !g_waterRiver)
        {
            water_weather_update();
        }
        return 0;
    }
    if (indexed && (g_waterRiver3d || river3_enabled()) && !g_waterRiver && t_lastVsCtx == ctx && t_lastVs != NULL &&
        (t_lastVs == g_waterRiverVs[0] || t_lastVs == g_waterRiverVs[1] || water_is_river_vs_other(t_lastVs)))
    {
        ctx->GetDevice(&dev);
        if (dev == NULL)
        {
            return 0;
        }
        handled = water_river3d_draw(ctx, dev, issue, fn, a, b, c, 0);
        dev->Release();
        return handled;
    }
    if (indexed && g_waterRiverModels && river3_enabled() && !g_waterRiver && t_lastVsCtx == ctx && t_lastVs != NULL &&
        (t_lastVs == g_waterRiverModelVs[0] || t_lastVs == g_waterRiverModelVs[1]))
    {
        // a Fox river MODEL piece: river v3 like the tiled river (ADR-0037 amendment 19)
        ctx->GetDevice(&dev);
        if (dev == NULL)
        {
            return 0;
        }
        handled = water_river3d_draw(ctx, dev, issue, fn, a, b, c, 1);
        dev->Release();
        return handled;
    }
    ps = t_lastPs;
    slot = water_fox_ps_slot(ps);
    if (slot < 0)
    {
        return 0;
    }
    if (slot >= 2 && !g_waterRiver)
    {
        return 0;
    }
    if (slot >= 2 && !g_waterLoggedRiverCall)
    {
        g_waterLoggedRiverCall = 1;
        log_core("mgsvcs_core: water river draw seen");
    }
    ctx->GetDevice(&dev);
    if (dev == NULL)
    {
        return 0;
    }
    AcquireSRWLockExclusive(&g_waterLock);
    // Setup runs on the first water draw of any kind (ocean or river): a river-only map never draws the
    // ocean (in-game 2026-10-05: Afghanistan river stayed Fox because setup only ran from the ocean).
    if (water_prepare_locked(dev) && (slot < 2 || (water_prepare_river_v1_locked(dev) && g_waterOurPs[slot] != NULL)))
    {
        double now = water_now();
        double sim = water_sim_now();
        int newFrame = (now - g_waterLastOcean) > 0.004;
        float params[64];
        if (slot == 0)
        {
            water_remember_near_bindings(ctx);
        }
        if (slot < 2)
        {
            // sea level for caustics: Fox's tile cVSObject (m_world row 1 w), copied while bound
            ID3D11Buffer* obj = NULL;
            ctx->VSGetConstantBuffers(5, 1, &obj);
            if (obj != NULL)
            {
                D3D11_BUFFER_DESC od = {};
                obj->GetDesc(&od);
                if (g_waterSeaCb == NULL)
                {
                    D3D11_BUFFER_DESC cd = {};
                    cd.ByteWidth = od.ByteWidth;
                    cd.Usage = D3D11_USAGE_DEFAULT;
                    cd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
                    dev->CreateBuffer(&cd, NULL, &g_waterSeaCb);
                }
                D3D11_BUFFER_DESC cd = {};
                if (g_waterSeaCb != NULL)
                {
                    g_waterSeaCb->GetDesc(&cd);
                }
                if (g_waterSeaCb != NULL && cd.ByteWidth == od.ByteWidth)
                {
                    ctx->CopyResource(g_waterSeaCb, obj);
                    g_waterSeaCopied = 1;
                }
                obj->Release();
            }
        }
        int v2 = slot < 2 && ocean2_prepare_locked(dev);   // ocean v2 (the GodotOceanWaves port) replaces the previous sea's surface
        int oceanObs = !v2 && slot < 2 && g_waterFieldReady && g_waterInteract && g_waterCsRiverObs != NULL &&
            water_river3d_prepare_locked(dev);
        int oceanMain = slot < 2 ? water_is_main_pass(ctx, 0) : 0;
        t_waterRtMain = oceanMain;   // the main view's sea leaves its surface for the ray pass (amendment 35)
        if (oceanMain && (now - g_uwNoteT) > 0.004)
        {
            water_uw_note(ctx, dev);   // the underwater view's scene constants and depth (amendment 31), once a frame
        }
        int oceanFirst = slot < 2 && oceanMain && (now - g_waterLastOceanMain) > 0.004;   // first main-view ocean draw of the frame
        if (oceanFirst)
        {
            water_pause_probe(ctx, dev, 1);   // once per main-view frame: Fox's ocean scroll (pause detection)
            river3_prof_begin(ctx, 3);        // ocean compute: legs / field / spray + FFT (menu Performance, ocean log)
        }
        if (oceanObs && oceanMain && (now - g_waterLastOceanMain) > 0.004)
        {
            g_waterLastOceanMain = now;
            // Ocean (Mother Base): obstacles from depth against sea level + FFT waves (legs, hulls, Snake
            // swimming), field in river mode with wave impacts at the legs (foam + slaps synced with the crests)
            ID3D11Buffer* vsScene = NULL;
            ID3D11ShaderResourceView* depth = NULL;
            ctx->VSGetConstantBuffers(2, 1, &vsScene);
            ctx->PSGetShaderResources(13, 1, &depth);
            if (vsScene != NULL && depth != NULL && !g_waterPaused)
            {
                float fdt = g_waterLastField < 0.0 ? 0.016f : (float)(sim - g_waterLastField);
                fdt = fdt < 0.0f ? 0.0f : (fdt > 0.05f ? 0.05f : fdt);
                g_waterSeaRecent = g_waterSeaCopied;
                water_river_obstacles(ctx, vsScene, depth);
                g_waterFieldRiverMode = 1;
                g_waterFieldOceanImpact = 1;
                water_run_field(ctx, vsScene, fdt);
                g_waterFieldRiverMode = 0;
                g_waterFieldOceanImpact = 0;
                water_spray_emit(ctx, vsScene, depth);   // waves hitting walls beyond the field window
                water_spray_simulate(ctx);
                g_waterFieldDt = fdt;
                g_waterLastField = sim;
                g_waterOceanObstacles = 1;
            }
            gi_release((IUnknown**)&vsScene);
            gi_release((IUnknown**)&depth);
        }
        else if (!oceanObs && !v2 && (now - g_waterLastAny) > 0.004 && g_waterFieldReady && g_waterInteract && !g_waterPaused)
        {
            ID3D11Buffer* sceneCb = NULL;
            ctx->PSGetConstantBuffers(2, 1, &sceneCb);
            g_waterOceanObstacles = 0;
            if (sceneCb != NULL)
            {
                float fdt = g_waterLastField < 0.0 ? 0.016f : (float)(sim - g_waterLastField);
                fdt = fdt < 0.0f ? 0.0f : (fdt > 0.1f ? 0.1f : fdt);
                water_run_field(ctx, sceneCb, fdt);
                g_waterFieldDt = fdt;
                g_waterLastField = sim;
                sceneCb->Release();
            }
        }
        if ((now - g_waterLastAny) > 0.004)
        {
            g_waterFrameIndex += 1.0f;   // one per water frame (ocean or river): river flow stamps
        }
        g_waterLastAny = now;
        if (slot < 2 && newFrame && (!g_waterPaused || g_waterLastFft < 0.0))
        {
            float dt = g_waterLastFft < 0.0 ? 0.016f : (float)(sim - g_waterLastFft);
            dt = dt < 0.0f ? 0.0f : (dt > 0.1f ? 0.1f : dt);
            g_waterLastFft = sim;
            water_run_fft(ctx, (float)fmod(sim, 256.0), dt);   // camera-independent: any pass may run it
            if (v2)
            {
                ocean2_run(ctx, dt);   // still the previous sea's FFT above: the caustics on the legs and the spray read it
            }
        }
        river3_prof_end(ctx);   // closes the ocean compute query (no-op when none is open)
        if (slot < 2 && oceanMain && (now - g_waterLastCopyMain) > 0.004)
        {
            // main view only: the refraction / SSR scene copy and our 3D grid (side passes keep Fox's tiles)
            g_waterLastCopyMain = now;
            g_waterGridDrawnThisFrame = 0;
            river3_prof_begin(ctx, 5);
            g_waterCopyThisFrame = water_copy_scene(ctx, dev);
            river3_prof_end(ctx);
            if (g_waterCopyThisFrame)
            {
                water_sky_pano(ctx, dev, g_waterCopySrv, 0);   // the real sky for the reflections, from that copy (Fox drew its sky before the sea)
            }
        }
        if (slot < 2)
        {
            g_waterLastOcean = now;
        }
        water_fill_params(params, (float)fmod(sim, 256.0));
        ctx->UpdateSubresource(g_waterCb, 0, NULL, params, 0, 0);
        if (slot >= 2 && (now - g_waterLastRiver) > 0.004 && g_waterSwe && water_prepare_swe_locked(dev) && !g_waterPaused)
        {
            ID3D11Buffer* sceneCb = NULL;
            ID3D11ShaderResourceView* depth = NULL;
            ctx->PSGetConstantBuffers(2, 1, &sceneCb);
            ctx->PSGetShaderResources(13, 1, &depth);
            if (sceneCb != NULL && depth != NULL)
            {
                float sdt = g_waterLastSwe < 0.0 ? 0.016f : (float)(sim - g_waterLastSwe);
                sdt = sdt < 0.0f ? 0.0f : (sdt > 0.05f ? 0.05f : sdt);
                water_run_swe(ctx, sceneCb, depth, sdt);
                g_waterLastSwe = sim;
                water_fill_params(params, (float)fmod(sim, 256.0));
                ctx->UpdateSubresource(g_waterCb, 0, NULL, params, 0, 0);
                if (!g_waterLoggedSwe)
                {
                    g_waterLoggedSwe = 1;
                    log_core("mgsvcs_core: water river simulation ran (first frame)");
                }
            }
            gi_release((IUnknown**)&sceneCb);
            gi_release((IUnknown**)&depth);
        }
        if (slot >= 2)
        {
            g_waterLastRiver = now;
        }
        if (slot >= 2)
        {
            water_draw_with_ps(ctx, g_waterOurPs[slot], ps, issue, fn, a, b, c);
            handled = 1;
            if (!g_waterLoggedRiver)
            {
                g_waterLoggedRiver = 1;
                log_core("mgsvcs_core: water river drawn with ours (first time)");
            }
        }
        else if (!oceanMain)
        {
            handled = 0;   // side pass (map / reflection camera): Fox draws its own sea there
            g_waterOceanFoxDraws++;
        }
        else if (((g_waterWaves3d && g_waterGridVs != NULL) || v2) && !indexed)
        {
            if (!g_waterGridDrawnThisFrame)
            {
                g_waterGridDrawnThisFrame = 1;
                river3_prof_begin(ctx, 4);
                water_draw_grid(ctx, slot == 0, reinterpret_cast<DrawFn>(fn));
                g_waterOceanGridFrames++;
                water_spray_draw(ctx, reinterpret_cast<DrawFn>(fn));
                river3_prof_end(ctx);
                if (!g_waterLoggedGrid)
                {
                    g_waterLoggedGrid = 1;
                    log_core("mgsvcs_core: water 3D grid drawn (first time); Fox ocean tiles skipped");
                }
            }
            handled = 1;   // Fox tile skipped: our grid covers the sea
        }
        else
        {
            water_draw_with_ps(ctx, g_waterOurPs[slot], ps, issue, fn, a, b, c);
            handled = 1;
        }
        if (slot < 2 && now - g_waterOceanLogT > 5.0)
        {
            // a frame where the sea falls back to Fox's tiles in the main view would show as a one-frame
            // change of look (flicker): main-view frames should match the frame rate, Fox tiles only side passes
            char line[360];
            DWORD tick = GetTickCount();
            int fresh = g_r3ProfLast[3] != 0 && tick - g_r3ProfLast[3] < 2000;
            sprintf_s(line, sizeof(line), "mgsvcs_core: water ocean last 5 s: our grid %ld frames, Fox tiles %ld draws (last other pass: "
                "viewport %u, depth %u; main depth %u); gpu ms per frame: compute %.2f, draw %.2f, copy %.2f, caustics map %.2f%s",
                g_waterOceanGridFrames, g_waterOceanFoxDraws, g_waterPassOtherVpW, g_waterPassOtherDepthW, g_waterMainDepthW,
                fresh ? (double)g_r3ProfMs[3] : 0.0, fresh ? (double)g_r3ProfMs[4] : 0.0, fresh ? (double)g_r3ProfMs[5] : 0.0,
                (g_r3ProfLast[6] != 0 && tick - g_r3ProfLast[6] < 2000) ? (double)g_r3ProfMs[6] : 0.0,
                water_prof_armed() ? "" : " (not measured: river3_profile = 0 and Measure off)");
            log_core(line);
            g_waterOceanGridFrames = g_waterOceanFoxDraws = 0;
            g_waterOceanLogT = now;
        }
        if (!g_waterLoggedRun && slot < 2)
        {
            g_waterLoggedRun = 1;
            char line[160];
            sprintf_s(line, sizeof(line), "mgsvcs_core: water ocean ran (first frame): fft=%d copy=%d %ux%u",
                g_waterFftValid, g_waterCopyThisFrame, g_waterCopyW, g_waterCopyH);
            log_core(line);
        }
    }
    ReleaseSRWLockExclusive(&g_waterLock);
    dev->Release();
    return handled;
}

static void water_hotkey(int* prev)
{
    int down;
    static int prevDump = 0;
    if (!water_armed() || g_waterDumpKey == 0)
    {
        return;
    }
    down = (GetAsyncKeyState(g_waterDumpKey) & 0x8000) != 0;
    if (down && !prevDump && g_waterDumpState == 0)
    {
        g_waterDumpState = 1;
        log_core(g_waterSwe ? "mgsvcs_core: water dump requested (next river frame)" :
                              "mgsvcs_core: water dump requested, but River simulation is off (turn it on)");
        MessageBeep(MB_ICONASTERISK);
    }
    prevDump = down ? 1 : 0;
    down = (GetAsyncKeyState(g_waterHotkey) & 0x8000) != 0;
    if (down && !*prev)
    {
        char line[96];
        g_waterLive = g_waterLive ? 0 : 1;
        sprintf_s(line, sizeof(line), "mgsvcs_core: water live=%d (hotkey; 0 Fox, 1 ours)", g_waterLive);
        log_core(line);
        MessageBeep(g_waterLive ? MB_ICONASTERISK : MB_OK);
    }
    *prev = down ? 1 : 0;
}

static float water_clampf(const char* s, float lo, float hi)
{
    float v = (float)atof(s);
    return v < lo ? lo : (v > hi ? hi : v);
}

// [water] keys. Called from read_ini for lines in the [water] section.
static void water_ini_line(const char* line, const char* val)
{
    if (ocean2_ini_line(line, val))
    {
        return;   // ocean_model, ocean2_* (exact keys: "ocean2_wave_height" must not reach "wave_height" below)
    }
    if (river3_ini_line(line, val))
    {
        return;   // river3_* keys (must come first: "enable", "debug_view" ... would match inside them)
    }
    if (strstr(line, "shader_cache")) g_waterShaderCache = atoi(val) != 0;
    else if (strstr(line, "underwater_photo")) g_waterUnderwater = atoi(val) != 0;
    else if (strstr(line, "rt_reflections")) g_waterRtRefl = atoi(val) != 0;
    else if (strstr(line, "sky_reflection")) g_waterSkyRefl = atoi(val) != 0;
    else if (strstr(line, "preset")) { int n = atoi(val); g_waterPreset = n < 0 ? 0 : (n > 2 ? 2 : n); water_apply_preset(g_waterPreset); }
    else if (strstr(line, "river_3d")) g_waterRiver3d = atoi(val) != 0;
    else if (strstr(line, "waterline_weathering")) g_waterWeathering = water_clampf(val, 0.0f, 2.0f);
    else if (strstr(line, "wet_dry_speed")) g_waterWetDry = water_clampf(val, 0.0f, 20.0f);
    else if (strstr(line, "hide_fox_splash")) g_waterHideFoxSplash = atoi(val) != 0;
    else if (strstr(line, "reflection_occlusion")) g_waterReflOcclusion = atoi(val) != 0;
    else if (strstr(line, "impact_foam")) g_waterImpactFoam = water_clampf(val, 0.0f, 3.0f);
    else if (strstr(line, "spray")) g_waterSpray = water_clampf(val, 0.0f, 3.0f);
    else if (strstr(line, "ocean_type")) { g_waterOcean = atoi(val); if (g_waterOcean < kWaterOceanCount) water_apply_ocean_preset(g_waterOcean); }
    else if (strstr(line, "swell_height")) g_waterSwell = water_clampf(val, 0.0f, 5.0f);
    else if (strstr(line, "swell_period")) g_waterSwellPeriod = water_clampf(val, 5.0f, 20.0f);
    else if (strstr(line, "swell_dir")) g_waterSwellDir = water_clampf(val, -180.0f, 180.0f);
    else if (strstr(line, "body_physical")) g_waterPhysBody = atoi(val) != 0;
    else if (strstr(line, "body_brightness")) g_waterBodyBright = water_clampf(val, 0.2f, 5.0f);
    else if (strstr(line, "weather_waves")) g_waterWeather = atoi(val) != 0;
    else if (strstr(line, "weather_test")) g_waterWeatherTest = atoi(val) < 0 ? 0 : (atoi(val) > 3 ? 3 : atoi(val));
    else if (strstr(line, "rain_ripples")) g_waterRainRipples = water_clampf(val, 0.0f, 3.0f);
    else if (strstr(line, "caustics_light")) g_waterCausticLight = atoi(val) != 0;
    else if (strstr(line, "caustics_river_sync")) g_waterCaRiverSync = atoi(val) != 0;
    else if (strstr(line, "caustics_river_waves")) g_waterCaRiverWaves = atoi(val) != 0;
    else if (strstr(line, "caustics_reflect_sync")) g_waterCaReflSync = atoi(val) != 0;
    else if (strstr(line, "caustics_reflect_boost")) g_waterCaReflBoost = atoi(val) != 0;
    else if (strstr(line, "caustics_under")) g_waterCausticUnder = water_clampf(val, 0.0f, 3.0f);
    else if (strstr(line, "caustics_reflect")) g_waterCausticReflect = water_clampf(val, 0.0f, 3.0f);
    else if (strstr(line, "river_interact_height")) g_waterRiverInteractHeight = water_clampf(val, 0.0f, 3.0f);
    else if (strstr(line, "river_interact")) g_waterRiverInteract = atoi(val) != 0;
    else if (strstr(line, "river_wave_height")) g_waterRiverWaveAmp = water_clampf(val, 0.0f, 0.6f);
    else if (strstr(line, "river_wave_scale")) g_waterRiverWaveScale = water_clampf(val, 0.25f, 4.0f);
    else if (strstr(line, "river_flow_speed")) g_waterRiverFlowSpeed = water_clampf(val, 0.0f, 4.0f);
    else if (strstr(line, "river_tess_px")) g_waterRiverTessPx = water_clampf(val, 4.0f, 40.0f);
    else if (strstr(line, "sim_foam")) g_waterSweFoam = water_clampf(val, 0.0f, 3.0f);
    else if (strstr(line, "river_flow")) g_waterRiverFlow = water_clampf(val, 0.0f, 3.0f);
    else if (strstr(line, "river_foam")) g_waterRiverFoam = water_clampf(val, 0.0f, 3.0f);
    else if (strstr(line, "river_clarity")) g_waterRiverClarity = water_clampf(val, 0.2f, 4.0f);
    else if (strstr(line, "hotkey")) g_waterHotkey = parse_hotkey(val);
    else if (strstr(line, "debug_view")) g_waterDebug = atoi(val);
    else if (strstr(line, "enable")) g_waterEnable = atoi(val) != 0;
    else if (strstr(line, "waves_3d")) g_waterWaves3d = atoi(val) != 0;
    else if (strstr(line, "intensity")) g_waterIntensity = water_clampf(val, 0.2f, 2.0f);
    else if (strstr(line, "wave_height")) g_waterHeight = water_clampf(val, 0.0f, 3.0f);
    else if (strstr(line, "choppiness")) g_waterChop = water_clampf(val, 0.0f, 2.0f);
    else if (strstr(line, "detail")) g_waterDetail = water_clampf(val, 0.0f, 2.0f);
    else if (strstr(line, "ssr")) g_waterSsr = atoi(val) != 0;
    else if (strstr(line, "refraction")) g_waterRefraction = water_clampf(val, 0.0f, 3.0f);
    else if (strstr(line, "whitecap_threshold")) g_waterFoamBias = water_clampf(val, 0.0f, 1.2f);
    else if (strstr(line, "foam_decay")) g_waterFoamDecay = water_clampf(val, 0.1f, 10.0f);
    else if (strstr(line, "foam_sharpness")) g_waterFoamSharp = water_clampf(val, 0.0f, 1.0f);
    else if (strstr(line, "foam_persistence")) g_waterFoamPersist = water_clampf(val, 0.0f, 1.0f);
    else if (strstr(line, "foam")) g_waterFoam = water_clampf(val, 0.0f, 3.0f);
    else if (strstr(line, "subsurface")) g_waterSss = water_clampf(val, 0.0f, 4.0f);
    else if (strstr(line, "glitter")) g_waterGlitter = water_clampf(val, 0.0f, 4.0f);
    else if (strstr(line, "depth_scale")) g_waterDepthScale = water_clampf(val, 1.0f, 6.0f);
    else if (strstr(line, "clarity")) g_waterClarity = water_clampf(val, 0.5f, 40.0f);
    else if (strstr(line, "shore_width")) g_waterShore = water_clampf(val, 0.05f, 6.0f);
    else if (strstr(line, "specular")) g_waterSpec = water_clampf(val, 0.0f, 4.0f);
    else if (strstr(line, "fade_end")) g_waterFadeEnd = water_clampf(val, 50.0f, 3000.0f);
    else if (strstr(line, "wind_speed")) g_waterWind = water_clampf(val, 0.5f, 25.0f);
    else if (strstr(line, "follow_game_wind")) g_waterFollowWind = atoi(val) != 0;
    else if (strstr(line, "wind_dir")) g_waterWindDir = water_clampf(val, -360.0f, 360.0f);
    else if (strstr(line, "fetch")) g_waterFetch = water_clampf(val, 1.0f, 1000.0f);
    else if (strstr(line, "spread")) g_waterSpread = water_clampf(val, 1.0f, 30.0f);
    else if (strstr(line, "river")) g_waterRiver = atoi(val) != 0;
    else if (strstr(line, "ripples")) g_waterRipple = water_clampf(val, 0.0f, 3.0f);
    else if (strstr(line, "interaction")) g_waterInteract = atoi(val) != 0;
    else if (strstr(line, "caustics")) g_waterCaustics = water_clampf(val, 0.0f, 3.0f);
    else if (strstr(line, "sim_flowmap")) g_waterSweFlowMap = water_clampf(val, 0.0f, 2.0f);
    else if (strstr(line, "sim_waves")) g_waterSweWaves = water_clampf(val, 0.0f, 3.0f);
    else if (strstr(line, "dump_key")) g_waterDumpKey = parse_hotkey(val);
    else if (strstr(line, "simulation")) g_waterSwe = atoi(val) != 0;
}


// Writes a pending dump from an immediate-context draw (render thread), once the copies are old enough.
static void water_try_dump(ID3D11DeviceContext* ctx)
{
    if (g_waterDumpState != 2 || ctx == NULL || ctx->GetType() != D3D11_DEVICE_CONTEXT_IMMEDIATE ||
        g_waterFrameIndex < g_waterDumpFrame + 10.0f)
    {
        return;
    }
    if (InterlockedCompareExchange(&g_waterDumpState, 3, 2) != 2)
    {
        return;
    }
    char line[200];
    int n = ++g_waterDumpCount;
    for (int i = 0; i < 4; ++i)
    {
        D3D11_MAPPED_SUBRESOURCE m;
        D3D11_TEXTURE2D_DESC d;
        char path[96];
        FILE* f = NULL;
        if (g_waterDumpStaging[i] == NULL)
        {
            continue;
        }
        g_waterDumpStaging[i]->GetDesc(&d);
        if (FAILED(ctx->Map(g_waterDumpStaging[i], 0, D3D11_MAP_READ, 0, &m)))
        {
            continue;
        }
        UINT bpp = d.Format == DXGI_FORMAT_R32G32B32A32_FLOAT ? 16u : 8u;
        sprintf_s(path, sizeof(path), "mgsvcs_water_dump%d_%s.bin", n, kWaterDumpNames[i]);
        if (fopen_s(&f, path, "wb") == 0 && f != NULL)
        {
            for (UINT y = 0; y < d.Height; ++y)
            {
                fwrite((const char*)m.pData + y * m.RowPitch, bpp, d.Width, f);
            }
            fclose(f);
        }
        ctx->Unmap(g_waterDumpStaging[i], 0);
    }
    sprintf_s(line, sizeof(line), "mgsvcs_core: water dump %d written (mgsvcs_water_dump%d_*.bin in the game folder)", n, n);
    log_core(line);
    MessageBeep(MB_OK);
    g_waterDumpState = 0;
}

// Reads the obstacle diagnostics copied by water_river_obstacles (immediate context, >0.5 s later so the
// GPU is done; never waits).
static void water_river_diag_poll(ID3D11DeviceContext* ctx)
{
    if (g_waterRiverDiagPending == 0 || ctx->GetType() != D3D11_DEVICE_CONTEXT_IMMEDIATE ||
        (water_now() - g_waterRiverDiagT) < 0.5)
    {
        return;
    }
    D3D11_MAPPED_SUBRESOURCE m;
    if (FAILED(ctx->Map(g_waterRiverDiagStaging, 0, D3D11_MAP_READ, D3D11_MAP_FLAG_DO_NOT_WAIT, &m)))
    {
        return;
    }
    const UINT* u = (const UINT*)m.pData;
    float f[6];
    memcpy(f, u + 8, sizeof(f));
    char line[400];
    sprintf_s(line, sizeof(line), "mgsvcs_core: water river obstacles: %u px with depth, %u in field window, %u over river, "
        "%u obstacle, %u open water; flow map cover at eye %u; eye(view) %.1f %.1f %.1f  m_eyepos %.1f %.1f %.1f; field ran %d",
        u[0], u[1], u[2], u[3], u[4], u[5], f[0], f[1], f[2], f[3], f[4], f[5], g_waterRiverFieldRan);
    ctx->Unmap(g_waterRiverDiagStaging, 0);
    log_core(line);
    if (g_waterRiverFlowStaging != NULL && SUCCEEDED(ctx->Map(g_waterRiverFlowStaging, 0, D3D11_MAP_READ, D3D11_MAP_FLAG_DO_NOT_WAIT, &m)))
    {
        int cover = 0;
        float hmin = 1e9f, hmax = -1e9f;
        for (int y = 0; y < 256; ++y)
        {
            const float* row = (const float*)((const char*)m.pData + y * m.RowPitch);
            for (int x = 0; x < 256; ++x)
            {
                if (row[x * 4 + 2] > 0.5f)
                {
                    ++cover;
                    hmin = row[x * 4 + 3] < hmin ? row[x * 4 + 3] : hmin;
                    hmax = row[x * 4 + 3] > hmax ? row[x * 4 + 3] : hmax;
                }
            }
        }
        ctx->Unmap(g_waterRiverFlowStaging, 0);
        sprintf_s(line, sizeof(line), "mgsvcs_core: water river flow map: %d of 65536 texels hold river, surface %.1f..%.1f; "
            "flow draws in last 5 s %ld", cover, hmin, hmax, g_waterRiverFlowDraws5s);
        log_core(line);
        g_waterRiverFlowDraws5s = 0;
        D3D11_MAPPED_SUBRESOURCE fm;
        if (g_waterFlowDiagStaging != NULL && SUCCEEDED(ctx->Map(g_waterFlowDiagStaging, 0, D3D11_MAP_READ, D3D11_MAP_FLAG_DO_NOT_WAIT, &fm)))
        {
            const UINT* q = (const UINT*)fm.pData;
            sprintf_s(line, sizeof(line), "mgsvcs_core: water river flow PS (5 s): %u pixels, dropped %u outside window, %u steep, "
                "%u no uv gradient; %u written", q[0], q[1], q[2], q[3], q[4]);
            ctx->Unmap(g_waterFlowDiagStaging, 0);
            log_core(line);
        }
    }
    InterlockedExchange(&g_waterRiverDiagPending, 0);
}

static void water_try_dump_after_execute(ID3D11DeviceContext* ctx)
{
    water_river_diag_poll(ctx);
    river3_poll(ctx);
    if (g_waterDumpState == 2)
    {
        water_try_dump(ctx);
    }
}

// River v3 (ADR-0037): terrain capture, steady flow, domain shader.
#include "mgsvcs_river.h"
