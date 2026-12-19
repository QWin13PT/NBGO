// MGSV-CS river v3 (ADR-0037): terrain-aware river. Included once, at the end of mgsvcs_water.h (same translation
// unit: uses its statics, g_waterLock, water_cs_entry, water_compile, g_waterRiverFlowSrv, log_core, gi_release).
//
// Per frame, at the first main-pass Fox river draw (river3_frame, called from water_river3d_draw with g_waterLock held):
//   obstacles from the depth buffer above Fox's terrain heightmap -> geometry (bed, depth, kinds, authored flow) ->
//   divergence -> warm-started red-black SOR on the pressure -> velocity / Froude / Bernoulli surface (river_sim_cs.hlsl).
// Fox's river meshes are then tessellated and displaced from that solution by river3_tess_ds.
// The terrain heightmap is Fox's own: at a terrain draw (VS d5c4... / 71a3... / 63e7...) we keep Fox's two vertex-stage
// textures (tile table + height atlas) and copy its cVSObject / cVSMaterial on the GPU (river_terrain.hlsli).
// Everything is optional: any failure leaves the v2 river as it was.

#define R3_N 256
#define R3_F 512   // fine grid (waves, surface map, contact map)

// ---- settings ([water] river3_* keys)
static int g_river3 = 1;
static int g_river3Iter = 8;                // red-black SOR iterations per frame (2 sweeps each), warm-started
static float g_river3Omega = 1.6f;
static float g_river3Kappa = 0.004f;
static float g_river3MinDepth = 0.08f;      // m, depth floor for speeds
static float g_river3ObsMin = 0.30f;        // m above the terrain to count as a prop
static float g_river3ObsTop = 0.9f;         // props only up to this far above the water surface: a wading body counts by its legs, not its torso
static float g_river3Bern = 4.0f;           // Bernoulli surface exaggeration
static float g_river3Bank = 1.0f;           // bank friction taper
static float g_river3Wake = 0.8f;           // dead water behind obstacles
static float g_river3Cap = 4.0f;            // m/s
static float g_river3Persist = 3600.0f;     // frames an unseen prop is remembered
static float g_river3Chop = 0.12f;          // m, rapids chop amplitude
static float g_river3Disp = 0.0f;           // vertex displacement scale (opt-in: Fox's polygons are far too coarse for it, see ADR-0037)
static float g_river3Speed = 1.0f;          // multiplier on Fox's measured flow speed
static int g_river3Layer = 0;               // flow from Fox's normal layer 0 / 1 / mean of both (2)
static int g_river3Scroll = 1;              // 1 = Fox's measured scroll rate, 0 = v2 assumed axis
static float g_river3Smooth = 1.0f;         // s, time constant of the filter on Fox's scroll rate (ticks make single frames useless)
static int g_river3FoxWhitewater = 1;       // foam drawn with Fox's own whitewater material instead of Fox's painted patches (and not the lace)
static float g_river3Reflect = 0.8f;        // reflections of the surroundings by Fresnel's law, over Fox's own weak reflection (0 = Fox's only)
static float g_river3SkyRefl = 0.35f;       // share of Fox's sky picture in that reflection where the screen-space ray finds nothing
static float g_river3Spray = 0.0f;          // spray thrown up where the current hits a rock, a log or a leg (0 = none; off: glows in game 2026-10-09)
static int g_river3HideFoxSpray = 1;        // hide Fox's own liquid particles (painted at a few rocks) while river v3 throws its spray
static int g_river3SprayFoxLook = 1;        // river drops drawn with Fox's own liquid shader and texture (once Fox has drawn one of its own)
static float g_river3Ripples = 1.0f;        // tilt of the waves from bodies and wakes, its own strength (the deformation gain is for rocks / legs)
static float g_river3FineRipples = 6.0f;    // fine ripples (4 cm grid round the camera: rings when wading, the V behind a leg in a current); 0 = off
static float g_river3FineSource = 1.0f;     // how strongly legs make those ripples (x 12 mm of water level per full change of contact)
static float g_river3RippleDamp = 2.0e-5f;  // fine ripples: extra damping of short waves (m^2/s, x k^2); was 1.5e-4 until 2026-10-18 (it
                                            // killed every wavelet under ~10 cm in half a second: soft, low-res rings; water's own is 1e-6)
static float g_river3Splash = 0.0f;        // splash droplets round moving legs (amendment 26; 0 = off, 1 = a drop per full change of contact)
static float g_river3Standing = 0.0f;       // standing waves at rocks: V of crests + hump behind the rock (river_stand_cs.hlsl, ADR-0037
                                            // amendment 15); gain of their tilt, 0 = off (the passes do not run)
static float g_river3FlowStretch = 0.0f;    // flow look (amendment 16): ripples stretched into streaks along fast water, 0 = round (Fox)
static float g_river3VWake = 0.5f;           // wakes: the V behind rocks and legs from the wake simulation (river_wake_cs.hlsl, ADR-0037
                                            // amendment 18); slope gain, 0 = off (the pass does not run); 0.5 = the human's value of
                                            // 2026-10-20 (was 6)
static float g_river3VWakeSpeed = 0.35f;     // wakes: speed of the short waves that draw the V (m/s): the V's half angle = asin(this / current)
static int g_river3SoftPlants = 1;          // plants (G-buffer material 43) are soft: no waves / ripples / wakes / rock foam (amendment 20)
static float g_river3PlantFoam = 0.3f;      // foam where the current runs through plants (0 = none; a rock face is ~0.9 x the speed term)
// Swirling flow (ADR-0037 amendment 27, river_swirl_cs.hlsl): eddies shed by rocks, carried and mixed by the current. Off by default.
static float g_river3Swirl = 0.0f;          // how strongly rocks shed eddies (0 = off: the steady current, untouched; 1 = designed)
static float g_river3SwirlDip = 1.0f;       // how much eddy cores dip the surface (x the Bernoulli exaggeration; 0 = flat)
static float g_river3SwirlFriction = 20.0f; // s an eddy lasts in 0.3 m of water (bed friction; shallower water stops it sooner)
static void river3_swirl_pass(ID3D11DeviceContext* ctx, ID3D11Device* dev);
// Travelling foam (ADR-0037 amendment 33, river_foamraft_cs.hlsl / river_foamraft.hlsli): what breaks off the foam at rocks and legs
// floats away as foam rafts carried by the current (eddies, banks, shear), drawn as bubbles by the surface shader. Off by default (a
// new layer); compiled and allocated the first time it is switched on.
static float g_river3Rafts = 0.0f;          // [water] river3_foam_rafts: how much foam breaks away and travels (0 = off; 1 = designed)
static float g_river3RaftLife = 25.0f;      // [water] river3_foam_life: s for a raft's bubbles to pop (its foam fades over this)
static float g_river3RaftSize = 1.0f;       // [water] river3_foam_size: raft size (1 = 3.5-21 cm across)
static int g_r3RaftWasOn = 0;              // the rafts ran last frame (0: cleared at the next start)
static int g_r3RaftDrawLogged = 0;
// River mud (ADR-0037 amendment 34, river_mud_cs.hlsl / river_mud.hlsli): silt stirred up from the bed where something moves through
// shallow water, carried by the current, settling back; the surface shader clouds the water with it. Off by default (a new layer).
static float g_river3Mud = 0.10f;           // [water] river3_mud: how much mud is stirred up (0 = off; human 2026-10-24: 0.10)
static float g_river3MudSettle = 30.0f;     // [water] river3_mud_settle: s for the silt to settle (in 0.4 m of water; deeper is slower)
static int g_r3MudWasOn = 0;
static int g_r3MudDrawLogged = 0;
static int river3_mud_ready(ID3D11Device* dev);
static int river3_mud_on(void);
static void river3_mud_pass(ID3D11DeviceContext* ctx, ID3D11ShaderResourceView* waves);
static int river3_rafts_ready(ID3D11Device* dev);
static int river3_rafts_on(void);
static void river3_rafts_pass(ID3D11DeviceContext* ctx);
static void river3_rafts_bind_ps(ID3D11DeviceContext* ctx, ID3D11ShaderResourceView** old3);
static void river3_rafts_unbind_ps(ID3D11DeviceContext* ctx, ID3D11ShaderResourceView** old3);
// Our river look (ADR-0037 amendment 28, MGSVCS_R3_LOOK variant of river3_surface_ps.hlsl, built on the reflection chain): Fox's
// surface lit by our model (Fresnel reflection with the rippled normal, GGX sun on the full normal, refraction, depth colour by
// map). Off by default (a new layer): Fox's light model, as approved. Compiled the first time it is switched on.
static int g_river3Look = 0;                // [water] river3_look: 1 = our look, 0 = Fox's
static float g_river3LookRough = 0.06f;     // sun highlight roughness (GGX alpha; small = sharp sparkles on the ripples)
static float g_river3LookRipRefl = 1.0f;    // how much the waves and ripples bend the reflection (0 = a flat mirror)
static float g_river3LookFoxWaves = 1.0f;   // strength of Fox's small-wave normal maps in our look (1 = as Fox draws them)
static int g_river3LookDebug = 0;           // 0 the look, 1 Fresnel, 2 reflection, 3 the water below, 4 sun highlight
static ID3D11PixelShader* g_river3LookPs[2] = { NULL, NULL };   // [0] Fox's tiled river, [1] river models
static int g_river3LookTried = 0;
static int g_river3LookLogged = 0;
// Region looks (ADR-0037 amendment 22): the river water of each map, seen through its depth. Off by default (a new layer).
static int g_river3RegionLook = 0;          // 0 = Fox's look everywhere; 1 = each map's water below
static float g_river3RegionStrength[3] = { 0.0f, 1.0f, 1.0f };   // [1] Afghanistan, [2] Africa: how much of the look (0..2)
static int g_river3Region = 0;              // 0 unknown (Mother Base, no terrain), 1 Afghanistan, 2 Africa: from Fox's terrain constants
// absorption (1/m, RGB) and the colour of the light scattered back + turbidity (1/m), per region
// Africa (amendment 37; human 2026-10-24: "on africa lakes, the still water is mostly transparent, does it make sense?" - no:
// savanna ponds and slow rivers are silty / tannic, seeing 0.3-0.6 m deep): 1.4 -> ~3.5 per metre (0.25 / 0.35 / 0.60 + 0.8 before)
static const float kRiverRegionAbsorb[3][3] = { { 0.0f, 0.0f, 0.0f }, { 0.35f, 0.09f, 0.06f }, { 0.60f, 0.90f, 1.60f } };
static const float kRiverRegionScatter[3][4] = { { 0.0f, 0.0f, 0.0f, 0.0f }, { 0.03f, 0.08f, 0.09f, 0.12f }, { 0.20f, 0.15f, 0.08f, 2.50f } };
// Reflection chain (ADR-0037 amendment 24, water_reflect.hlsli; water review item R): the river reflects through the chain shared
// with the sea - its SSR march, the voxel world, the REAL sky (the sky map, fed from the river's own scene copy) over Fox's sky
// picture, and rays the sun's shadow map says are blocked mirror the shaded underside. Drawn by the MGSVCS_R3_CHAIN variant of the
// surface shader, compiled the first time it is switched on. Off by default (a new layer): the river's own reflection, as approved.
static int g_river3Chain = 0;
static float g_river3RealSky = 1.0f;        // share of the real sky in the added reflection where the sky map has seen it (0..1)
static int g_river3ReflOcclusion = 1;       // rays blocked by what the sun's shadow map holds mirror its underside
static ID3D11PixelShader* g_river3ChainPs[2] = { NULL, NULL };   // [0] Fox's tiled river, [1] river models
// The river in the lighting add-on's rays (ADR-0071 am. 4, human 2026-10-31: "Yes, wire it"): Fox's look keeps its own reflection
// (screen space, then Fox's sky picture) and the add-on's water rays answer between the two, where the screen has nothing. Drawn by
// the chain variant in a "rays only" form (no real sky, no blocked-ray guess: r16.z = -1). Needs Light > Reflections: RAY TRACED.
// Our look and the full chain read the rays already. Off by default (a new layer).
static int g_river3Rays = 0;                 // [water] river3_ray_reflections
static int nbw_on(void);
static int river3_rays_only(void)
{
    return g_river3Rays && !g_river3Chain && !g_river3Look && nbw_on();
}
static int g_river3ChainTried = 0;
static int g_river3ChainLogged = 0;
static int g_river3BulletHits = 0;          // bullets / grenades hitting the river make waves and rings (amendment 21; 0 = off)
static float g_river3RainRipples = 0.0f;    // raindrops ring on the river while it rains (amendment 21; 0 = off, 1 = 25 drops / m^2 / s)
static int g_river3RainSim = 0;             // 1 = the drops also fall into the ripple simulation (the 40 cm rings of before amendment 37)
static int g_r3CostPhase = -1;              // the in-game cost test's phase (amendment 39; -1 = not running)
static float g_river3RainLevel = 0.0f;      // 0..1: follows Fox's rain (its rain lighting combine drawn in the last second), ~3 s fades
static ID3D11PixelShader* g_r3HitPs = NULL;        // water_hit_ps.hlsl: marks splash pixels over the river
static ID3D11ComputeShader* g_r3HitsCs = NULL;     // river_hits_cs.hlsl: folds the marks into the contact maps
static ID3D11BlendState* g_r3NoColourBs = NULL;    // the marker draw writes no colour
static LONG g_r3HitDraws5s = 0;                    // splash draws marked (log)
static int g_river3SoftShadow = 1;          // sun shadow on the river filtered like the ground (water_shadow.hlsli; ADR-0037 amendments 10, 17);
                                            // 0 = Fox's one comparison tap (the exact port)
static float g_river3FlowPhase = 0.0f;      // flow look: each place runs the flow-map cycle at its own time, 0 = one cycle for the river
static int g_river3FlowJump = 1;            // [water] river3_flow_jump: the flow-following ripples take a new pattern every cycle (amendment 32)
static int g_river3Profile = 1;             // GPU timestamps around river v3's own work, in the log (river3_profile)
static int g_river3Debug = 0;               // 0 = the look (foam, streaks), 1 depth, 2 speed, 3 Froude, 4 kind, 5 Bernoulli, 6 authored flow, 12 foam
static float g_river3Foam = 0.8f;           // foam / whitewater drawn (0 = none, 1 = strong)
static float g_river3FoamDecay = 1.2f;      // s, how long foam lasts (the trail is also capped at about 3 m)
static float g_river3FoamSource = 1.0f;     // multiplier on how fast rocks, rapids and shore make foam
static float g_river3FoamShore = 0.0f;      // shore foam weight (0..1): off, banks stay clean; foam is for water that hits something
static float g_river3Streaks = 0.0f;        // streaks along fast water (experimental: thin lines, 0 = none)
static int g_river3Surface = 1;             // 1 = Fox's river pixel shader replaced by our exact port with the v3 changes (river3_surface_ps.hlsl)
static float g_river3FlowFollow = 1.0f;     // ripples carried by the solved flow (0 = Fox's one uniform scroll)
static float g_river3Slope = 0.2f;          // gain on the macro slope (Bernoulli dip at rocks, the bow at the legs); 0 = flat as Fox (human 2026-10-09: 0.2)
static float g_river3WaveSource = 0.2f;    // m/s of water pushed up (down) where a body's waterline contact arrives (leaves)
static float g_river3WaveDamp = 1.2f;       // 1/s, damping of the wave velocity

// ---- terrain capture
static const uint64_t kRiver3TerrainVsHash[3] = { 0xd5c49820e663fd0eULL, 0x71a334cc21c89253ULL, 0x63e7f14d2ee6a980ULL };
static ID3D11VertexShader* g_river3TerrainVs[3] = { NULL, NULL, NULL };
static ID3D11ShaderResourceView* g_river3TileSrv = NULL;    // samplerTileMapTexture (128x128 BGRA8)
static ID3D11ShaderResourceView* g_river3AtlasSrv = NULL;   // samplerHeightMapTexture (1024x2048 R16_UNORM)
static ID3D11Buffer* g_river3ObjCb = NULL;                  // copy of Fox's cVSObject at a terrain draw (b6)
static ID3D11Buffer* g_river3MatCb = NULL;                  // copy of Fox's cVSMaterial (b7)
static ID3D11Buffer* g_r3ObjStage = NULL;                   // staging copy of g_river3ObjCb for the log (which map)
static volatile LONG g_river3TerrainSeen = 0;
static double g_river3TerrainT = -10.0;
static LONG g_river3TerrainDraws = 0;

// ---- simulation resources
struct River3Tex
{
    ID3D11Texture2D* t;
    ID3D11ShaderResourceView* s;
    ID3D11UnorderedAccessView* u;
};
static River3Tex g_r3Bed = {}, g_r3Obs = {}, g_r3Geom = {}, g_r3P = {}, g_r3Rhs = {}, g_r3Flow = {};
static River3Tex g_r3Foam[2] = {};                          // persistent foam amount, ping-pong
static River3Tex g_r3FoamSrc = {};                          // this frame's foam source (river_foam_cs u1): where the travelling
                                                            // foam rafts are born (amendment 33; only while they are on)
static River3Tex g_r3Mud[2] = {};                           // river mud (amendment 34): 512^2 x 0.25 m concentration, ping-pong
static River3Tex g_r3MudHat = {};                           // its forward step (MacCormack)
static int g_r3MudCur = 0;
static int g_r3FoamCur = 0;                                 // index of the texture holding the latest foam
static ID3D11ComputeShader* g_r3FoamCs = NULL;              // river_foam_cs.hlsl (optional)
static River3Tex g_r3Wave[2] = {};                          // wave field, fine grid (512^2, 0.25 m): height, velocity, contact background, activity; ping-pong
static River3Tex g_r3Contact = {};                          // fine waterline contact map (512^2 R32_UINT), cleared every frame
static River3Tex g_r3Bow = {};                              // fine steady bow height around the contact (512^2 R16_FLOAT, river_wave_cs u1)
static River3Tex g_r3Surf = {};                             // fine surface map (512^2): xy tilt, z water fraction, w foam (what the pixel shader reads)
static River3Tex g_r3HitWave = {};          // 512^2 R32_UINT: splash marks on the wave field's grid (0.25 m), cleared after use
static River3Tex g_r3HitRip = {};           // 512^2 R32_UINT: splash marks on the fine ripples' FAR grid (8 cm), cleared after use
static River3Tex g_r3HitRipN = {};          // the same on their NEAR grid (2 cm round Snake)
// splash impact centres (amendment 30): 64 x 64 buckets of 1 m (uint4: x, z sums, pixel count, stamp), [0] written by water_hit_ps
// this frame (u7), [1] the frame before; the ripples stamp a round crater where a bucket is new (river_ripple_cs t15 / t16)
static ID3D11Buffer* g_r3Bucket[2] = { NULL, NULL };
static ID3D11ShaderResourceView* g_r3BucketS[2] = { NULL, NULL };
static ID3D11UnorderedAccessView* g_r3BucketU = NULL;
static River3Tex g_r3Plant = {};            // 256^2 R32_UINT: plants standing in the water this frame (obs_main u3, foam t9), cleared
static ID3D11ComputeShader* g_r3SurfCs = NULL;              // river_surf_cs.hlsl
static ID3D11ComputeShader* g_r3WakeCs = NULL;             // river_wake_cs.hlsl (optional: no wakes)
static River3Tex g_r3Wake[2] = {};                          // wake field, fine grid (512^2 R16G16_FLOAT: height, vertical velocity), ping-pong
static int g_r3WakeCur = 0;
static ID3D11ComputeShader* g_r3StandCs[2] = { NULL, NULL };  // river_stand_cs.hlsl: emit_main, splat_main (optional: no standing waves)
static ID3D11Buffer* g_r3StandEmit = NULL;                  // emitters (1024 x 32 bytes, structured)
static ID3D11UnorderedAccessView* g_r3StandEmitU = NULL;
static ID3D11ShaderResourceView* g_r3StandEmitS = NULL;
static ID3D11Buffer* g_r3StandCount = NULL;                 // emitter counter (raw, byte 0), cleared every frame
static ID3D11UnorderedAccessView* g_r3StandCountU = NULL;
static ID3D11ShaderResourceView* g_r3StandCountS = NULL;
static River3Tex g_r3StandAcc = {};                         // 512 x 1024 R32_SINT: weight x height, weight (river_surf_cs t10)
static ID3D11ComputeShader* g_r3SprayCs = NULL;             // river_spray_cs.hlsl: spray at every impact, into the ocean's spray particles
static ID3D11PixelShader* g_r3SprayPs = NULL;               // water_spray_ps.hlsl with MGSVCS_SPRAY_RIVER (lit like Fox's river)
static ID3D11Buffer* g_r3SprayCb = NULL;                    // b13 for water_spray_cs: [0].w = dt
static ID3D11VertexShader* g_r3SprayFoxVs = NULL;           // water_spray_fox_vs.hlsl: our drops as Fox's Liquid2Final particles
static ID3D11VertexShader* g_r3SprayMistVs = NULL;          // water_spray_vs.hlsl without the river drops (they go through Fox's shader)
static ID3D11ShaderResourceView* g_r3FoxSprayTex[2] = { NULL, NULL };   // Fox's liquid atlas (PS t0) and cubemap (PS t2), kept
static ID3D11Buffer* g_r3FoxSprayCb[4] = { NULL, NULL, NULL, NULL };    // copies of Fox's PS b4, PS b5, VS b4, VS b5 at a Liquid2Final draw
static double g_r3FoxSprayT = -100.0;                       // when they were last taken
// Fine ripples on two grids (river_ripple_common.hlsli, ADR-0037 amendment 29): FAR = 8 cm round the camera (these names, the caustics
// read its state), NEAR = 2 cm, 4 m ahead of the camera (the ...N names). Same passes, river_ripple_cs.hlsl built for each.
static River3Tex g_r3RipContact = {};                       // fine ripple contact (512^2 R32_UINT), cleared every frame (obs_main u5 far, u4 near)
static River3Tex g_r3RipMask = {};                          // smoothed contact (R16_FLOAT)
static River3Tex g_r3RipState = {};                         // ripples: height, flow rates on the +x / +z faces, contact coverage (R32G32B32A32_FLOAT)
static River3Tex g_r3RipZ[2] = {};                          // complex fields for the FFT, ping-pong (R32G32_FLOAT)
static River3Tex g_r3RipMeta = {};                          // last frame's contact mask + tile stamp (R32G32_FLOAT)
static River3Tex g_r3RipQa = {};                            // advected h, q (R32G32B32A32_FLOAT)
static River3Tex g_r3RipContactN = {}, g_r3RipMaskN = {}, g_r3RipStateN = {}, g_r3RipZN[2] = {}, g_r3RipMetaN = {}, g_r3RipQaN = {};
static ID3D11ComputeShader* g_r3RipCs[4] = {};              // river_ripple_cs.hlsl (far): mask_main, advect_main, spectrum_main, finalize_main
static ID3D11ComputeShader* g_r3RipCsN[4] = {};             // the same for the near grid (MGSVCS_RIP_CASCADE 0)
static ID3D11ComputeShader* g_r3RipFftCs[4] = {};           // river_ripple_fft_cs.hlsl: rows / columns, forward / inverse
static int g_r3SprayPieces = 0;                             // main-view river surface pieces drawn this frame / last frame: the spray
static int g_r3SprayPiecesLast = 0;                         // is drawn after the last one (later pieces would cover it)
static double g_r3SprayT = -10.0;                           // when river spray was last thrown (hides Fox's particles while recent)
static ID3D11ComputeShader* g_r3ScrollRecCs = NULL;         // river_scroll_rec_cs.hlsl: one thread per river draw records Fox's material state
static ID3D11Buffer* g_river3CbCol[2] = { NULL, NULL };     // cRiverSim with the red / black sweep flag (set once a frame, not 24 updates)
static int g_r3WaveCur = 0;
static ID3D11ComputeShader* g_r3WaveCs = NULL;              // river_wave_cs.hlsl (optional)
static ID3D11PixelShader* g_river3SurfacePs = NULL;         // river3_surface_ps.hlsl: Fox's TlHnmRpl river shader ported + v3 changes (optional)
static ID3D11PixelShader* g_river3ModelPs = NULL;           // the same file, MGSVCS_RIVER_MODEL: Fox's river-model shader ported + v3 (optional)
static ID3D11ComputeShader* g_r3ScrollRecModelCs = NULL;    // river_scroll_rec_cs.hlsl for river models (their material rows)
static ID3D11Buffer* g_r3ObsState = NULL;
static ID3D11UnorderedAccessView* g_r3ObsStateU = NULL;
static ID3D11Buffer* g_r3Centre = NULL;                     // [0..1] camera cell, [8..16] counters for the log
static ID3D11UnorderedAccessView* g_r3CentreU = NULL;
static ID3D11Buffer* g_r3CentreStage = NULL;
static ID3D11Buffer* g_r3Scroll = NULL;                     // scroll history per river material (water_river_flow_ps)
static ID3D11UnorderedAccessView* g_river3ScrollU = NULL;
static ID3D11Buffer* g_r3ScrollStage = NULL;
static ID3D11Buffer* g_river3Cb = NULL;                     // cRiverSim (b8), shared with the flow pass and the domain shader
static ID3D11SamplerState* g_r3Smp = NULL;
enum { R3_OBS, R3_PREP, R3_CENTRE, R3_DIV, R3_GS, R3_VEL, R3_CHECK, R3_CS_COUNT };
static const char* kRiver3CsEntry[R3_CS_COUNT] = { "obs_main", "prep_main", "centre_main", "div_main", "gs_main", "vel_main", "check_main" };
static ID3D11ComputeShader* g_r3Cs[R3_CS_COUNT] = {};
static ID3D11ComputeShader* g_r3ScrollCs = NULL;            // river_scroll_cs.hlsl: filtered scroll rate per river material
static ID3D11Texture2D* g_r3FlowMapStage = NULL;            // river map copy for the world-flow statistics in the log
#define R3_SCROLL_SLOT 28
#define R3_CB_FLOATS 88
static ID3D11DomainShader* g_river3Ds = NULL;
static ID3D11PixelShader* g_river3OverlayPs = NULL;         // per-pixel pass over Fox's surface (debug views today)
static int g_river3Ready = 0;
static int g_river3Failed = 0;

// ---- per-frame state
static int g_river3SurfaceValid = 0;     // the flow textures hold a solution the domain shader may use
static double g_river3LastSim = -1.0;
static double g_river3Time = 0.0;
static float g_river3Dt = 0.016f;
static LONG g_river3FrameNo = 0;
static double g_river3DiagT = -10.0;
static volatile LONG g_river3DiagPending = 0;
static double g_river3WaitLogT = -100.0;
static LONG g_river3Frames5s = 0;

// Rivers can use v3 now (domain shader + solution)?
static int river3_surface_ready(void)
{
    return g_river3 && g_river3Ready && g_river3SurfaceValid;
}

// The v3 domain shader (vertex displacement, opt-in) is compiled the first time a river draws with river3_displacement > 0
// (water review 2026-10-11, consolidation step 1: nothing deprecated or opt-in compiles at launch).
static int g_river3DsFailed = 0;

static int river3_prepare_ds_locked(ID3D11Device* dev)
{
    if (g_river3Ds != NULL || g_river3DsFailed)
    {
        return g_river3Ds != NULL;
    }
    g_inCreateMagenta = 1;
    ID3DBlob* b = water_compile("river3_tess_ds.hlsl", "ds_5_0", NULL);
    if (b != NULL)
    {
        if (FAILED(dev->CreateDomainShader(b->GetBufferPointer(), b->GetBufferSize(), NULL, &g_river3Ds)))
        {
            g_river3Ds = NULL;
        }
        b->Release();
    }
    g_inCreateMagenta = 0;
    g_river3DsFailed = g_river3Ds == NULL;
    water_log_compiles("river v3 displacement");
    if (g_river3DsFailed)
    {
        log_core("mgsvcs_core: river v3 domain shader missing (no vertex displacement)");
    }
    return g_river3Ds != NULL;
}

// The v3 domain shader (vertex displacement) is used only when asked for: Fox's river polygons can be 400 m wide while
// tessellation stops at 32-64 segments per edge, so near the camera the vertices are 7-12 m apart and the displacement
// cannot follow a 30 m channel (FINDINGS "River v3 recon"). The solution is shown per pixel by the overlay pass instead.
static int river3_use_ds(void)
{
    return river3_surface_ready() && g_river3Disp > 0.0f;
}

static int river3_enabled(void)
{
    return g_river3 && !g_river3Failed;
}

static ID3D11DomainShader* river3_ds(void)
{
    return g_river3Ds;
}

// Called from water_on_create_vs for every Fox vertex shader.
static void river3_on_create_vs(uint64_t h, ID3D11VertexShader* vs)
{
    for (int k = 0; k < 3; ++k)
    {
        if (h == kRiver3TerrainVsHash[k])
        {
            AcquireSRWLockExclusive(&g_waterLock);
            if (g_river3TerrainVs[k] != vs)
            {
                if (g_river3TerrainVs[k] != NULL)
                {
                    g_river3TerrainVs[k]->Release();
                }
                g_river3TerrainVs[k] = vs;
                vs->AddRef();
            }
            ReleaseSRWLockExclusive(&g_waterLock);
            char line[96];
            sprintf_s(line, sizeof(line), "mgsvcs_core: river v3 captured terrain VS %016llx", (unsigned long long)h);
            log_core(line);
        }
    }
}

static int river3_is_terrain_vs(ID3D11VertexShader* vs)
{
    return vs != NULL && (vs == g_river3TerrainVs[0] || vs == g_river3TerrainVs[1] || vs == g_river3TerrainVs[2]);
}

static const char* river3_fmt_name(DXGI_FORMAT f)
{
    switch (f)
    {
    case DXGI_FORMAT_R16_UNORM: return "R16_UNORM";
    case DXGI_FORMAT_R16_TYPELESS: return "R16_TYPELESS";
    case DXGI_FORMAT_B8G8R8A8_UNORM: return "B8G8R8A8_UNORM";
    case DXGI_FORMAT_B8G8R8A8_TYPELESS: return "B8G8R8A8_TYPELESS";
    case DXGI_FORMAT_R8G8B8A8_UNORM: return "R8G8B8A8_UNORM";
    default: return "other";
    }
}

// At a terrain draw (deferred or immediate context): keep Fox's tile table + height atlas and copy its constants on
// the GPU (cVSObject = map size / height scale / offset, cVSMaterial = atlas tile geometry), at most twice a second.
static void river3_terrain_capture(ID3D11DeviceContext* ctx)
{
    double now = water_now();
    if ((now - g_river3TerrainT) < 0.5 || !g_river3)
    {
        return;
    }
    g_river3TerrainT = now;
    InterlockedIncrement(&g_river3TerrainDraws);
    ID3D11ShaderResourceView* srv[2] = { NULL, NULL };
    ID3D11Buffer* obj = NULL;
    ID3D11Buffer* mat = NULL;
    UINT objFirst = 0, matFirst = 0, objNum = 0, matNum = 0;
    ID3D11DeviceContext1* c1 = NULL;
    ctx->VSGetShaderResources(0, 2, srv);
    if (SUCCEEDED(ctx->QueryInterface(__uuidof(ID3D11DeviceContext1), (void**)&c1)) && c1 != NULL)
    {
        c1->VSGetConstantBuffers1(5, 1, &obj, &objFirst, &objNum);
        c1->VSGetConstantBuffers1(4, 1, &mat, &matFirst, &matNum);
        c1->Release();
    }
    else
    {
        ctx->VSGetConstantBuffers(5, 1, &obj);
        ctx->VSGetConstantBuffers(4, 1, &mat);
    }
    ID3D11Device* dev = NULL;
    ctx->GetDevice(&dev);
    if (srv[0] != NULL && srv[1] != NULL && obj != NULL && mat != NULL && dev != NULL)
    {
        D3D11_BUFFER_DESC od = {}, md = {};
        obj->GetDesc(&od);
        mat->GetDesc(&md);
        if ((od.BindFlags & D3D11_BIND_CONSTANT_BUFFER) && (md.BindFlags & D3D11_BIND_CONSTANT_BUFFER) &&
            od.ByteWidth >= objFirst * 16 + 208 && md.ByteWidth >= matFirst * 16 + 128)
        {
            AcquireSRWLockExclusive(&g_waterLock);
            if (g_river3ObjCb == NULL)
            {
                D3D11_BUFFER_DESC cd = {};
                cd.ByteWidth = 208;
                cd.Usage = D3D11_USAGE_DEFAULT;
                cd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
                dev->CreateBuffer(&cd, NULL, &g_river3ObjCb);
                cd.ByteWidth = 128;
                dev->CreateBuffer(&cd, NULL, &g_river3MatCb);
            }
            if (g_river3ObjCb != NULL && g_river3MatCb != NULL)
            {
                if (srv[0] != g_river3TileSrv)
                {
                    if (g_river3TileSrv != NULL)
                    {
                        g_river3TileSrv->Release();
                    }
                    g_river3TileSrv = srv[0];
                    srv[0] = NULL;   // reference moves to the global
                }
                if (srv[1] != g_river3AtlasSrv)
                {
                    if (g_river3AtlasSrv != NULL)
                    {
                        g_river3AtlasSrv->Release();
                    }
                    g_river3AtlasSrv = srv[1];
                    srv[1] = NULL;
                }
                D3D11_BOX bo = { objFirst * 16, 0, 0, objFirst * 16 + 208, 1, 1 };
                D3D11_BOX bm = { matFirst * 16, 0, 0, matFirst * 16 + 128, 1, 1 };
                ctx->CopySubresourceRegion(g_river3ObjCb, 0, 0, 0, 0, obj, 0, &bo);
                ctx->CopySubresourceRegion(g_river3MatCb, 0, 0, 0, 0, mat, 0, &bm);
                if (!g_river3TerrainSeen)
                {
                    D3D11_SHADER_RESOURCE_VIEW_DESC sd0 = {}, sd1 = {};
                    g_river3TileSrv->GetDesc(&sd0);
                    g_river3AtlasSrv->GetDesc(&sd1);
                    char line[300];
                    sprintf_s(line, sizeof(line), "mgsvcs_core: river v3 terrain captured: tile view %s, atlas view %s, cVSObject %u B (first %u), "
                        "cVSMaterial %u B (first %u), %s", river3_fmt_name(sd0.Format), river3_fmt_name(sd1.Format), od.ByteWidth, objFirst,
                        md.ByteWidth, matFirst, c1 != NULL || objFirst != 0 ? "offsets via ctx1" : "legacy binding");
                    log_core(line);
                }
                InterlockedExchange(&g_river3TerrainSeen, 1);
            }
            ReleaseSRWLockExclusive(&g_waterLock);
        }
    }
    for (int i = 0; i < 2; ++i)
    {
        if (srv[i] != NULL)
        {
            srv[i]->Release();
        }
    }
    if (obj != NULL)
    {
        obj->Release();
    }
    if (mat != NULL)
    {
        mat->Release();
    }
    if (dev != NULL)
    {
        dev->Release();
    }
}

// ---- resources
static int river3_make_tex(ID3D11Device* dev, River3Tex* t, DXGI_FORMAT f, int srv, int uav, const void* init = NULL, UINT rowBytes = 0, int n = R3_N)
{
    D3D11_TEXTURE2D_DESC td = {};
    td.Width = n;
    td.Height = n;
    td.MipLevels = 1;
    td.ArraySize = 1;
    td.Format = f;
    td.SampleDesc.Count = 1;
    td.BindFlags = (srv ? D3D11_BIND_SHADER_RESOURCE : 0) | (uav ? D3D11_BIND_UNORDERED_ACCESS : 0);
    D3D11_SUBRESOURCE_DATA sd = { init, rowBytes, 0 };
    if (FAILED(dev->CreateTexture2D(&td, init != NULL ? &sd : NULL, &t->t)))
    {
        return 0;
    }
    if (srv && FAILED(dev->CreateShaderResourceView(t->t, NULL, &t->s)))
    {
        return 0;
    }
    if (uav && FAILED(dev->CreateUnorderedAccessView(t->t, NULL, &t->u)))
    {
        return 0;
    }
    return 1;
}

static int river3_prepare_locked(ID3D11Device* dev)
{
    if (g_river3Ready || g_river3Failed)
    {
        return g_river3Ready;
    }
    int ok = 1;
    g_inCreateMagenta = 1;
    for (int i = 0; i < R3_CS_COUNT; ++i)
    {
        g_r3Cs[i] = water_cs_entry(dev, "river_sim_cs.hlsl", NULL, kRiver3CsEntry[i]);
        ok = ok && g_r3Cs[i] != NULL;
    }
    // river3_tess_ds.hlsl (opt-in vertex displacement) is compiled by river3_prepare_ds_locked when asked for
    g_r3ScrollCs = water_cs_entry(dev, "river_scroll_cs.hlsl", NULL, "main");
    ok = ok && g_r3ScrollCs != NULL;
    g_river3OverlayPs = water_ps(dev, "river3_overlay_ps.hlsl");   // optional: without it the foam and the debug views are lost
    if (g_river3OverlayPs == NULL)
    {
        log_core("mgsvcs_core: river v3 overlay shader missing (no foam, no debug views)");
    }
    g_r3FoamCs = water_cs_entry(dev, "river_foam_cs.hlsl", NULL, "main");   // optional too
    if (g_r3FoamCs == NULL)
    {
        log_core("mgsvcs_core: river v3 foam shader missing (no foam)");
    }
    g_r3WaveCs = water_cs_entry(dev, "river_wave_cs.hlsl", NULL, "main");
    if (g_r3WaveCs == NULL)
    {
        log_core("mgsvcs_core: river v3 wave shader missing (no waves)");
    }
    g_r3SurfCs = water_cs_entry(dev, "river_surf_cs.hlsl", NULL, "main");
    if (g_r3SurfCs == NULL)
    {
        log_core("mgsvcs_core: river v3 surface map shader missing (Fox's river shader stays)");
    }
    g_r3WakeCs = water_cs_entry(dev, "river_wake_cs.hlsl", NULL, "main");   // optional: no wakes without it
    if (g_r3WakeCs == NULL)
    {
        log_core("mgsvcs_core: river v3 wake shader missing (no V behind rocks and legs)");
    }
    g_r3StandCs[0] = water_cs_entry(dev, "river_stand_cs.hlsl", NULL, "emit_main");   // optional: no standing waves without them
    g_r3StandCs[1] = water_cs_entry(dev, "river_stand_cs.hlsl", NULL, "splat_main");
    if (g_r3StandCs[0] == NULL || g_r3StandCs[1] == NULL)
    {
        g_r3StandCs[0] = NULL;
        log_core("mgsvcs_core: river v3 standing-wave shader missing (no standing waves at rocks)");
    }
    g_r3ScrollRecCs = water_cs_entry(dev, "river_scroll_rec_cs.hlsl", NULL, "main");
    ok = ok && g_r3ScrollRecCs != NULL;
    g_r3SprayCs = water_cs_entry(dev, "river_spray_cs.hlsl", NULL, "main");   // optional: no river spray without it
    {
        const char* ripEntry[4] = { "mask_main", "advect_main", "spectrum_main", "finalize_main" };
        const D3D_SHADER_MACRO farM[] = { { "MGSVCS_RIP_CASCADE", "1" }, { NULL, NULL } };
        const D3D_SHADER_MACRO nearM[] = { { "MGSVCS_RIP_CASCADE", "0" }, { NULL, NULL } };
        for (int i = 0; i < 4; ++i)
        {
            g_r3RipCs[i] = water_cs_entry(dev, "river_ripple_cs.hlsl", farM, ripEntry[i]);    // optional: no fine ripples without them
            g_r3RipCsN[i] = water_cs_entry(dev, "river_ripple_cs.hlsl", nearM, ripEntry[i]);
            if (g_r3RipCsN[i] == NULL)
            {
                g_r3RipCs[0] = NULL;
            }
        }
        for (int i = 0; i < 4; ++i)
        {
            const D3D_SHADER_MACRO fm[] = { { "MGSVCS_FFT_VERTICAL", (i & 1) ? "1" : "0" }, { "MGSVCS_FFT_INVERSE", (i & 2) ? "1" : "0" },
                { NULL, NULL } };
            g_r3RipFftCs[i] = water_cs_entry(dev, "river_ripple_fft_cs.hlsl", fm, "main");   // 0 rows fwd, 1 cols fwd, 2 rows inv, 3 cols inv
            if (g_r3RipFftCs[i] == NULL)
            {
                g_r3RipCs[0] = NULL;
            }
        }
        if (g_r3RipCs[0] == NULL || g_r3RipCs[1] == NULL || g_r3RipCs[2] == NULL || g_r3RipCs[3] == NULL)
        {
            log_core("mgsvcs_core: river v3 ripple shaders missing (no fine ripples)");
        }
    }
    {
        const D3D_SHADER_MACRO sprayMacros[] = { { "MGSVCS_SPRAY_RIVER", "1" }, { NULL, NULL } };
        ID3DBlob* pb = water_compile("water_spray_ps.hlsl", "ps_5_0", sprayMacros);
        if (pb != NULL)
        {
            if (FAILED(dev->CreatePixelShader(pb->GetBufferPointer(), pb->GetBufferSize(), NULL, &g_r3SprayPs)))
            {
                g_r3SprayPs = NULL;
            }
            pb->Release();
        }
        D3D11_BUFFER_DESC cbd = {};
        cbd.ByteWidth = 80;
        cbd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
        if (FAILED(dev->CreateBuffer(&cbd, NULL, &g_r3SprayCb)))
        {
            g_r3SprayCb = NULL;
        }
        if (g_r3SprayCs == NULL || g_r3SprayPs == NULL || g_r3SprayCb == NULL)
        {
            log_core("mgsvcs_core: river v3 spray shaders missing (no river spray; Fox's spray stays)");
        }
        ID3DBlob* fb = water_compile("water_spray_fox_vs.hlsl", "vs_5_0", NULL);
        if (fb != NULL)
        {
            if (FAILED(dev->CreateVertexShader(fb->GetBufferPointer(), fb->GetBufferSize(), NULL, &g_r3SprayFoxVs)))
            {
                g_r3SprayFoxVs = NULL;
            }
            fb->Release();
        }
        const D3D_SHADER_MACRO mistMacros[] = { { "MGSVCS_SPRAY_SKIP_RIVER_DROPS", "1" }, { NULL, NULL } };
        ID3DBlob* mb = water_compile("water_spray_vs.hlsl", "vs_5_0", mistMacros);
        if (mb != NULL)
        {
            if (FAILED(dev->CreateVertexShader(mb->GetBufferPointer(), mb->GetBufferSize(), NULL, &g_r3SprayMistVs)))
            {
                g_r3SprayMistVs = NULL;
            }
            mb->Release();
        }
        if (g_r3SprayFoxVs == NULL || g_r3SprayMistVs == NULL)
        {
            log_core("mgsvcs_core: river v3 Fox-look spray shaders missing (river drops keep our look)");
        }
    }
    {
        const D3D_SHADER_MACRO surfMacros[] = { { "MGSVCS_RIVER_RIPPLE", "1" }, { "MGSVCS_RIVER_V3", "1" }, { NULL, NULL } };
        ID3DBlob* sb = water_compile("river3_surface_ps.hlsl", "ps_5_0", surfMacros);
        if (sb != NULL)
        {
            if (FAILED(dev->CreatePixelShader(sb->GetBufferPointer(), sb->GetBufferSize(), NULL, &g_river3SurfacePs)))
            {
                g_river3SurfacePs = NULL;
            }
            sb->Release();
        }
        if (g_river3SurfacePs == NULL)
        {
            log_core("mgsvcs_core: river v3 surface shader missing (Fox's river shader stays)");
        }
        // Fox's river MODELS (ponds / rivers shipped as model meshes): the same port, model variant (ADR-0037 amendment 19)
        const D3D_SHADER_MACRO modelMacros[] = { { "MGSVCS_RIVER_RIPPLE", "1" }, { "MGSVCS_RIVER_V3", "1" }, { "MGSVCS_RIVER_MODEL", "1" },
            { NULL, NULL } };
        ID3DBlob* mb = water_compile("river3_surface_ps.hlsl", "ps_5_0", modelMacros);
        if (mb != NULL)
        {
            if (FAILED(dev->CreatePixelShader(mb->GetBufferPointer(), mb->GetBufferSize(), NULL, &g_river3ModelPs)))
            {
                g_river3ModelPs = NULL;
            }
            mb->Release();
        }
        const D3D_SHADER_MACRO recMacros[] = { { "MGSVCS_RIVER_MODEL", "1" }, { NULL, NULL } };
        g_r3ScrollRecModelCs = water_cs_entry(dev, "river_scroll_rec_cs.hlsl", recMacros, "main");
        if (g_river3ModelPs == NULL || g_r3ScrollRecModelCs == NULL)
        {
            g_river3ModelPs = NULL;
            log_core("mgsvcs_core: river v3 river-model shaders missing (river models stay Fox's)");
        }
    }
    g_inCreateMagenta = 0;
    ok = ok && river3_make_tex(dev, &g_r3Bed, DXGI_FORMAT_R32_FLOAT, 1, 1);
    ok = ok && river3_make_tex(dev, &g_r3Obs, DXGI_FORMAT_R32_UINT, 0, 1);
    ok = ok && river3_make_tex(dev, &g_r3Geom, DXGI_FORMAT_R16G16B16A16_FLOAT, 1, 1);
    ok = ok && river3_make_tex(dev, &g_r3P, DXGI_FORMAT_R32_FLOAT, 1, 1);
    ok = ok && river3_make_tex(dev, &g_r3Rhs, DXGI_FORMAT_R32G32B32A32_FLOAT, 1, 1);
    ok = ok && river3_make_tex(dev, &g_r3Flow, DXGI_FORMAT_R16G16B16A16_FLOAT, 1, 1);
    if (!river3_make_tex(dev, &g_r3Foam[0], DXGI_FORMAT_R32_FLOAT, 1, 1) || !river3_make_tex(dev, &g_r3Foam[1], DXGI_FORMAT_R32_FLOAT, 1, 1))
    {
        g_r3FoamCs = NULL;   // no foam textures: the rest of v3 still works
    }
    if (!river3_make_tex(dev, &g_r3Wave[0], DXGI_FORMAT_R16G16B16A16_FLOAT, 1, 1, NULL, 0, R3_F) ||
        !river3_make_tex(dev, &g_r3Wave[1], DXGI_FORMAT_R16G16B16A16_FLOAT, 1, 1, NULL, 0, R3_F) ||
        !river3_make_tex(dev, &g_r3Contact, DXGI_FORMAT_R32_UINT, 1, 1, NULL, 0, R3_F) ||
        !river3_make_tex(dev, &g_r3Bow, DXGI_FORMAT_R16_FLOAT, 1, 1, NULL, 0, R3_F))
    {
        g_r3WaveCs = NULL;   // no waves: the rest of v3 still works
    }
    if (!river3_make_tex(dev, &g_r3Surf, DXGI_FORMAT_R16G16B16A16_FLOAT, 1, 1, NULL, 0, R3_F))
    {
        g_r3SurfCs = NULL;
    }
    {
        // river hits (amendment 21): the marker PS, the merge CS, the two mark grids and a blend state that writes no colour
        ID3DBlob* hb = water_compile("water_hit_ps.hlsl", "ps_5_0", NULL);
        if (hb == NULL || FAILED(dev->CreatePixelShader(hb->GetBufferPointer(), hb->GetBufferSize(), NULL, &g_r3HitPs)))
        {
            g_r3HitPs = NULL;
        }
        if (hb != NULL) hb->Release();
        g_r3HitsCs = water_cs_entry(dev, "river_hits_cs.hlsl", NULL, "main");
        D3D11_BLEND_DESC bd = {};
        bd.IndependentBlendEnable = FALSE;
        bd.RenderTarget[0].RenderTargetWriteMask = 0;
        if (FAILED(dev->CreateBlendState(&bd, &g_r3NoColourBs)))
        {
            g_r3NoColourBs = NULL;
        }
        if (g_r3HitPs == NULL || g_r3HitsCs == NULL || g_r3NoColourBs == NULL ||
            !river3_make_tex(dev, &g_r3HitWave, DXGI_FORMAT_R32_UINT, 0, 1, NULL, 0, R3_F) ||
            !river3_make_tex(dev, &g_r3HitRip, DXGI_FORMAT_R32_UINT, 1, 1, NULL, 0, R3_F) ||
            !river3_make_tex(dev, &g_r3HitRipN, DXGI_FORMAT_R32_UINT, 1, 1, NULL, 0, R3_F))
        {
            g_r3HitPs = NULL;
            log_core("mgsvcs_core: river v3 hit shaders missing (no waves from bullets)");
        }
        if (g_r3HitPs != NULL)
        {
            for (int k = 0; k < 2; ++k)
            {
                D3D11_BUFFER_DESC bd = {};
                bd.ByteWidth = 64 * 64 * 16;
                bd.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS;
                bd.MiscFlags = D3D11_RESOURCE_MISC_BUFFER_STRUCTURED;
                bd.StructureByteStride = 16;
                if (FAILED(dev->CreateBuffer(&bd, NULL, &g_r3Bucket[k])) ||
                    FAILED(dev->CreateShaderResourceView(g_r3Bucket[k], NULL, &g_r3BucketS[k])))
                {
                    g_r3HitPs = NULL;
                }
            }
            if (g_r3HitPs != NULL && FAILED(dev->CreateUnorderedAccessView(g_r3Bucket[0], NULL, &g_r3BucketU)))
            {
                g_r3HitPs = NULL;
            }
            if (g_r3HitPs == NULL)
            {
                log_core("mgsvcs_core: river v3 impact buckets failed (no waves from bullets)");
            }
        }
    }
    if (!river3_make_tex(dev, &g_r3Plant, DXGI_FORMAT_R32_UINT, 1, 1))
    {
        g_r3Plant.u = NULL;   // no plant map: plants keep counting as rocks
        g_r3Plant.s = NULL;
    }
    if (g_r3WakeCs != NULL &&
        (!river3_make_tex(dev, &g_r3Wake[0], DXGI_FORMAT_R16G16_FLOAT, 1, 1, NULL, 0, R3_F) ||
         !river3_make_tex(dev, &g_r3Wake[1], DXGI_FORMAT_R16G16_FLOAT, 1, 1, NULL, 0, R3_F)))
    {
        g_r3WakeCs = NULL;   // no wake textures: the rest of v3 still works
    }
    if (g_r3StandCs[0] != NULL)
    {
        // standing waves: emitter list + counter + the fine accumulation (two 512^2 layers stacked: weight x height, weight)
        D3D11_BUFFER_DESC bd = {};
        bd.ByteWidth = 1024 * 32;
        bd.StructureByteStride = 32;
        bd.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS;
        bd.MiscFlags = D3D11_RESOURCE_MISC_BUFFER_STRUCTURED;
        int sok = SUCCEEDED(dev->CreateBuffer(&bd, NULL, &g_r3StandEmit)) &&
            SUCCEEDED(dev->CreateUnorderedAccessView(g_r3StandEmit, NULL, &g_r3StandEmitU)) &&
            SUCCEEDED(dev->CreateShaderResourceView(g_r3StandEmit, NULL, &g_r3StandEmitS));
        D3D11_BUFFER_DESC cd = {};
        cd.ByteWidth = 16;
        cd.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS;
        cd.MiscFlags = D3D11_RESOURCE_MISC_BUFFER_ALLOW_RAW_VIEWS;
        D3D11_UNORDERED_ACCESS_VIEW_DESC cu = {};
        cu.Format = DXGI_FORMAT_R32_TYPELESS;
        cu.ViewDimension = D3D11_UAV_DIMENSION_BUFFER;
        cu.Buffer.NumElements = 4;
        cu.Buffer.Flags = D3D11_BUFFER_UAV_FLAG_RAW;
        D3D11_SHADER_RESOURCE_VIEW_DESC cs = {};
        cs.Format = DXGI_FORMAT_R32_TYPELESS;
        cs.ViewDimension = D3D11_SRV_DIMENSION_BUFFEREX;
        cs.BufferEx.NumElements = 4;
        cs.BufferEx.Flags = D3D11_BUFFEREX_SRV_FLAG_RAW;
        sok = sok && SUCCEEDED(dev->CreateBuffer(&cd, NULL, &g_r3StandCount)) &&
            SUCCEEDED(dev->CreateUnorderedAccessView(g_r3StandCount, &cu, &g_r3StandCountU)) &&
            SUCCEEDED(dev->CreateShaderResourceView(g_r3StandCount, &cs, &g_r3StandCountS));
        D3D11_TEXTURE2D_DESC td = {};
        td.Width = R3_F;
        td.Height = 2 * R3_F;
        td.MipLevels = 1;
        td.ArraySize = 1;
        td.Format = DXGI_FORMAT_R32_SINT;
        td.SampleDesc.Count = 1;
        td.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS;
        sok = sok && SUCCEEDED(dev->CreateTexture2D(&td, NULL, &g_r3StandAcc.t)) &&
            SUCCEEDED(dev->CreateShaderResourceView(g_r3StandAcc.t, NULL, &g_r3StandAcc.s)) &&
            SUCCEEDED(dev->CreateUnorderedAccessView(g_r3StandAcc.t, NULL, &g_r3StandAcc.u));
        if (!sok)
        {
            g_r3StandCs[0] = NULL;   // no standing waves: the rest of v3 still works
        }
    }
    if (!river3_make_tex(dev, &g_r3RipContact, DXGI_FORMAT_R32_UINT, 1, 1, NULL, 0, R3_F) ||
        !river3_make_tex(dev, &g_r3RipMask, DXGI_FORMAT_R16_FLOAT, 1, 1, NULL, 0, R3_F) ||
        !river3_make_tex(dev, &g_r3RipState, DXGI_FORMAT_R32G32B32A32_FLOAT, 1, 1, NULL, 0, R3_F) ||
        !river3_make_tex(dev, &g_r3RipZ[0], DXGI_FORMAT_R32G32_FLOAT, 1, 1, NULL, 0, R3_F) ||
        !river3_make_tex(dev, &g_r3RipZ[1], DXGI_FORMAT_R32G32_FLOAT, 1, 1, NULL, 0, R3_F) ||
        !river3_make_tex(dev, &g_r3RipMeta, DXGI_FORMAT_R32G32_FLOAT, 1, 1, NULL, 0, R3_F) ||
        !river3_make_tex(dev, &g_r3RipQa, DXGI_FORMAT_R32G32B32A32_FLOAT, 1, 1, NULL, 0, R3_F) ||
        !river3_make_tex(dev, &g_r3RipContactN, DXGI_FORMAT_R32_UINT, 1, 1, NULL, 0, R3_F) ||
        !river3_make_tex(dev, &g_r3RipMaskN, DXGI_FORMAT_R16_FLOAT, 1, 1, NULL, 0, R3_F) ||
        !river3_make_tex(dev, &g_r3RipStateN, DXGI_FORMAT_R32G32B32A32_FLOAT, 1, 1, NULL, 0, R3_F) ||
        !river3_make_tex(dev, &g_r3RipZN[0], DXGI_FORMAT_R32G32_FLOAT, 1, 1, NULL, 0, R3_F) ||
        !river3_make_tex(dev, &g_r3RipZN[1], DXGI_FORMAT_R32G32_FLOAT, 1, 1, NULL, 0, R3_F) ||
        !river3_make_tex(dev, &g_r3RipMetaN, DXGI_FORMAT_R32G32_FLOAT, 1, 1, NULL, 0, R3_F) ||
        !river3_make_tex(dev, &g_r3RipQaN, DXGI_FORMAT_R32G32B32A32_FLOAT, 1, 1, NULL, 0, R3_F))
    {
        g_r3RipCs[0] = NULL;   // no ripple textures: the rest of v3 still works
    }
    if (ok)
    {
        D3D11_BUFFER_DESC bd = {};
        D3D11_UNORDERED_ACCESS_VIEW_DESC ud = {};
        bd.ByteWidth = R3_N * R3_N * 16;
        bd.StructureByteStride = 16;
        bd.BindFlags = D3D11_BIND_UNORDERED_ACCESS;
        bd.MiscFlags = D3D11_RESOURCE_MISC_BUFFER_STRUCTURED;
        ud.Format = DXGI_FORMAT_UNKNOWN;
        ud.ViewDimension = D3D11_UAV_DIMENSION_BUFFER;
        ud.Buffer.NumElements = R3_N * R3_N;
        ok = SUCCEEDED(dev->CreateBuffer(&bd, NULL, &g_r3ObsState)) &&
            SUCCEEDED(dev->CreateUnorderedAccessView(g_r3ObsState, &ud, &g_r3ObsStateU));
    }
    if (ok)
    {
        int init[64] = { 0x7fffffff, 0x7fffffff };   // no previous camera cell yet: every cell counts as wrapped
        D3D11_BUFFER_DESC bd = {};
        D3D11_SUBRESOURCE_DATA sd = { init, 0, 0 };
        D3D11_UNORDERED_ACCESS_VIEW_DESC ud = {};
        bd.ByteWidth = sizeof(init);
        bd.BindFlags = D3D11_BIND_UNORDERED_ACCESS;
        ud.Format = DXGI_FORMAT_R32_SINT;
        ud.ViewDimension = D3D11_UAV_DIMENSION_BUFFER;
        ud.Buffer.NumElements = 64;
        ok = SUCCEEDED(dev->CreateBuffer(&bd, &sd, &g_r3Centre)) &&
            SUCCEEDED(dev->CreateUnorderedAccessView(g_r3Centre, &ud, &g_r3CentreU));
        D3D11_BUFFER_DESC st = {};
        st.ByteWidth = sizeof(init);
        st.Usage = D3D11_USAGE_STAGING;
        st.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        ok = ok && SUCCEEDED(dev->CreateBuffer(&st, NULL, &g_r3CentreStage));
    }
    if (ok)
    {
        D3D11_BUFFER_DESC bd = {};
        D3D11_UNORDERED_ACCESS_VIEW_DESC ud = {};
        bd.ByteWidth = 64 * R3_SCROLL_SLOT * 4;
        bd.BindFlags = D3D11_BIND_UNORDERED_ACCESS;
        ud.Format = DXGI_FORMAT_R32_UINT;
        ud.ViewDimension = D3D11_UAV_DIMENSION_BUFFER;
        ud.Buffer.NumElements = 64 * R3_SCROLL_SLOT;
        ok = SUCCEEDED(dev->CreateBuffer(&bd, NULL, &g_r3Scroll)) &&
            SUCCEEDED(dev->CreateUnorderedAccessView(g_r3Scroll, &ud, &g_river3ScrollU));
        D3D11_BUFFER_DESC st = {};
        st.ByteWidth = 64 * R3_SCROLL_SLOT * 4;
        st.Usage = D3D11_USAGE_STAGING;
        st.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        ok = ok && SUCCEEDED(dev->CreateBuffer(&st, NULL, &g_r3ScrollStage));
        if (ok && g_waterRiverFlowTex != NULL)
        {
            D3D11_TEXTURE2D_DESC fd = {};
            g_waterRiverFlowTex->GetDesc(&fd);
            fd.Usage = D3D11_USAGE_STAGING;
            fd.BindFlags = 0;
            fd.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
            dev->CreateTexture2D(&fd, NULL, &g_r3FlowMapStage);   // optional: only the statistics line needs it
        }
    }
    if (ok)
    {
        D3D11_BUFFER_DESC cd = {};
        cd.ByteWidth = R3_CB_FLOATS * 4;
        cd.Usage = D3D11_USAGE_DEFAULT;
        cd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
        D3D11_SAMPLER_DESC sm = {};
        sm.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
        sm.AddressU = sm.AddressV = sm.AddressW = D3D11_TEXTURE_ADDRESS_WRAP;
        sm.MaxLOD = D3D11_FLOAT32_MAX;
        ok = SUCCEEDED(dev->CreateBuffer(&cd, NULL, &g_river3Cb)) && SUCCEEDED(dev->CreateSamplerState(&sm, &g_r3Smp)) &&
            SUCCEEDED(dev->CreateBuffer(&cd, NULL, &g_river3CbCol[0])) && SUCCEEDED(dev->CreateBuffer(&cd, NULL, &g_river3CbCol[1]));
    }
    if (ok)
    {
        // typed UAV loads of R32_FLOAT (the pressure) are required by D3D11 hardware; check anyway
        D3D11_FEATURE_DATA_FORMAT_SUPPORT2 fs = { DXGI_FORMAT_R32_FLOAT, 0 };
        if (FAILED(dev->CheckFeatureSupport(D3D11_FEATURE_FORMAT_SUPPORT2, &fs, sizeof(fs))) ||
            !(fs.OutFormatSupport2 & D3D11_FORMAT_SUPPORT2_UAV_TYPED_LOAD))
        {
            log_core("mgsvcs_core: river v3 needs typed UAV loads of R32_FLOAT (not supported)");
            ok = 0;
        }
    }
    if (!ok)
    {
        g_river3Failed = 1;
        log_core("mgsvcs_core: river v3 setup failed (rivers stay as v2)");
        return 0;
    }
    water_log_compiles("river v3");
    g_river3Ready = 1;
    log_core("mgsvcs_core: river v3 ready (terrain bed, flow solver, domain shader)");
    return 1;
}

static int river3_ripples_on(void);
static int river3_look_active(void);

// Standing waves at rocks: need their shaders and buffers, and the surface map that carries their tilt to the surface shader
// For the caustics (mgsvcs_water.h water_caustics_prepare / bind_extra): last frame's solved flow, waves, wakes and fine ripples,
// only while v3 drew a river surface within the last second (stale textures would put old water under new places)
static void river3_caustic_inputs(ID3D11ShaderResourceView* out[4])
{
    out[0] = out[1] = out[2] = out[3] = NULL;
    if (!g_river3SurfaceValid || g_river3LastSim < 0.0 || water_sim_now() - g_river3LastSim > 1.0)
    {
        return;
    }
    out[0] = g_r3Flow.s;
    out[1] = (g_r3WaveCs != NULL && g_river3WaveSource > 0.0f) ? g_r3Wave[g_r3WaveCur].s : NULL;
    out[2] = (g_r3WakeCs != NULL && g_river3VWake > 0.0f) ? g_r3Wake[g_r3WakeCur].s : NULL;
    out[3] = river3_ripples_on() ? g_r3RipState.s : NULL;
}

static int river3_wake_on(void)
{
    return g_river3VWake > 0.0f && g_r3WakeCs != NULL && g_r3SurfCs != NULL && g_river3Surface;
}

static int river3_standing_on(void)
{
    return g_river3Standing > 0.0f && g_r3StandCs[0] != NULL && g_r3SurfCs != NULL && g_river3Surface;
}

static void river3_fill_constants(float c[R3_CB_FLOATS], int gsColour, int diag)
{
    memset(c, 0, R3_CB_FLOATS * sizeof(float));
    c[0] = 0.5f;
    c[1] = 9.81f;
    c[2] = g_river3MinDepth;
    c[3] = (float)gsColour;
    c[4] = g_river3Omega;
    c[5] = g_river3Kappa;
    c[6] = (float)g_river3Layer;
    c[7] = (float)g_river3Scroll;
    c[8] = g_river3ObsMin;
    c[9] = g_river3ObsTop;
    c[10] = g_river3Bern;
    c[11] = g_river3Bank;
    c[12] = g_river3Wake;
    c[13] = g_river3Cap;
    c[14] = g_river3Persist;
    c[15] = (float)diag;
    c[16] = (float)g_river3SurfaceValid;
    c[17] = g_river3Chop;
    c[18] = (float)g_river3Debug;
    c[19] = (float)fmod(g_river3Time, 4096.0);   // the scroll filter timestamps with it (wraps at 4096)
    c[20] = (float)(g_river3FrameNo & 0xffffff);
    c[21] = g_river3Dt;
    c[22] = g_river3Disp;
    c[23] = g_river3Speed;
    c[24] = g_river3Smooth;
    c[25] = g_river3FoamDecay;
    c[26] = g_river3FoamSource;
    c[27] = g_r3FoamCs != NULL ? g_river3Foam : 0.0f;   // 0 = the overlay draws no foam
    c[28] = g_river3FoamShore;
    c[29] = g_river3Streaks;
    c[30] = g_river3FlowFollow;
    c[31] = g_river3Slope;
    c[32] = (g_r3WaveCs != NULL && g_river3Surface) ? g_river3WaveSource : 0.0f;   // 0: obs_main marks no contact
    c[33] = g_river3WaveDamp;
    c[34] = 0.3f;       // waves drift with 0.3 x the flow (a wake spreads round the body instead of streaming away)
    c[35] = 0.8f;       // height relaxation (1/s)
    c[36] = (float)g_river3FoxWhitewater;
    c[37] = g_river3SkyRefl;
    c[38] = g_river3Foam;
    c[39] = g_river3Reflect;
    c[40] = g_river3Spray;
    c[41] = g_river3Ripples;
    c[42] = g_river3RippleDamp;         // fine ripples: extra damping of short waves (m^2/s, like a viscosity): x k^2
    c[43] = river3_standing_on() ? g_river3Standing : 0.0f;   // r10.w: standing waves at rocks (river_stand_cs, river_surf_cs)
    c[44] = river3_ripples_on() && g_r3CostPhase != 5 ? g_river3FineRipples : 0.0f;   // 0: obs_main marks no ripple contact, the surface shader reads none
    c[45] = 0.3f;                       // water depth for the dispersion (m): ripples are deep-water waves at river depths anyway
    c[46] = 0.2f;                       // damping (1/s): rings last a few seconds in calm water
    c[47] = 0.012f * g_river3FineSource;   // water level moved per full change of contact (m)
    c[48] = g_river3FlowStretch;        // r12.x: flow look, ripples stretched along fast water (river3_surface_ps)
    c[49] = g_river3FlowPhase;          // r12.y: flow look, flow-map cycle offset by place
    c[50] = river3_wake_on() ? g_river3VWake : 0.0f;   // r12.z: wakes, slope gain (river_wake_cs, river_surf_cs)
    c[51] = g_river3VWakeSpeed;          // r12.w: wakes, speed of the short waves (m/s)
    c[52] = (g_river3SoftPlants && g_r3Plant.u != NULL && g_sunMatSrv[0] != NULL) ? 1.0f : 0.0f;   // r13.x: plants are soft
    c[53] = c[52] > 0.5f ? g_river3PlantFoam : 0.0f;   // r13.y: foam where the current runs through plants
    c[54] = g_river3RainSim ? 25.0f * g_river3RainRipples * g_river3RainLevel : 0.0f;   // r13.z: drops into the ripple simulation
    c[55] = 0.004f;                     // r13.w: the dip one drop makes (m)
    {
        // r14 / r15: region look (amendment 22): this map's water absorption x strength, its scatter colour and turbidity. Our look
        // (amendment 28) always colours the water by depth with the map's numbers (unknown map: the shader's clear-water default)
        int rg = ((g_river3RegionLook || river3_look_active()) && g_river3Region >= 1 && g_river3Region <= 2) ? g_river3Region : 0;
        float st = rg != 0 ? g_river3RegionStrength[rg] : 0.0f;
        c[56] = kRiverRegionAbsorb[rg][0];
        c[57] = kRiverRegionAbsorb[rg][1];
        c[58] = kRiverRegionAbsorb[rg][2];
        c[59] = st;
        c[60] = kRiverRegionScatter[rg][0];
        c[61] = kRiverRegionScatter[rg][1];
        c[62] = kRiverRegionScatter[rg][2];
        c[63] = kRiverRegionScatter[rg][3];
    }
    c[64] = g_waterDebug == 10 ? 1.0f : 0.0f;   // r16.x: the reflection chain's debug view (water View "Reflection chain")
    c[65] = g_river3RealSky;                    // r16.y: share of the real sky
    c[66] = river3_rays_only() ? -1.0f : (g_r3CostPhase == 2 ? 0.0f : (float)g_river3ReflOcclusion);   // r16.z: blocked rays mirror the underside (-1: rays only, am. 4)
    c[67] = river3_ripples_on() ? g_river3Splash : 0.0f;   // r16.w: splash droplets round moving legs (river_ripple_cs)
    c[68] = g_river3LookRough;                  // r17: our river look (MGSVCS_R3_LOOK): sun roughness,
    c[69] = g_river3LookRipRefl;                //      how much the ripples bend the reflection,
    c[70] = g_river3LookFoxWaves;               //      Fox's small-wave maps,
    c[71] = (float)g_river3LookDebug;           //      debug view
    c[72] = g_river3FlowJump ? 1.0f : 0.0f;     // r18.x: a new ripple pattern every flow-map cycle (0 = it repeats every 2 s)
    c[73] = river3_rafts_on() && g_r3CostPhase != 6 ? g_river3Rafts : 0.0f;   // r18.y: travelling foam amount (0 = off: the passes do not run)
    c[74] = g_river3RaftLife;                   // r18.z: s for a raft's bubbles to pop
    c[75] = g_river3RaftSize;                   // r18.w: raft size
    {
        // r19 / r20: river mud (amendment 34): each map's silt (Afghanistan grey-tan on gravel, Africa brown on mud)
        const int mrg = (g_river3Region >= 1 && g_river3Region <= 2) ? g_river3Region : 0;
        static const float kMudColour[3][4] = { { 0.29f, 0.25f, 0.19f, 0.75f }, { 0.28f, 0.27f, 0.23f, 0.5f }, { 0.30f, 0.24f, 0.16f, 1.0f } };
        const int mudOn = river3_mud_on();
        c[76] = kMudColour[mrg][0];
        c[77] = kMudColour[mrg][1];
        c[78] = kMudColour[mrg][2];
        c[79] = mudOn && g_r3CostPhase != 6 ? 6.0f : 0.0f;            // r19.w: how strongly it clouds the water (per unit and metre of view path)
        c[80] = mudOn ? g_river3Mud : 0.0f;     // r20.x: how much is stirred up
        c[81] = g_river3MudSettle;              // r20.y: settling time (s)
        c[82] = 1.0f;                           // r20.z: mixing
        c[83] = kMudColour[mrg][3];             // r20.w: this map's bed (1 mud, 0.5 gravel)
    }
    {
        c[84] = 25.0f * g_river3RainRipples * g_river3RainLevel;   // r21.x: rain rings per m^2 per second now (river3_surface_ps)
        c[85] = 0.35f;                          // r21.y: their slope
        c[86] = g_r3CostPhase == 3 ? 1.0f : 0.0f;   // r21.z: 1 = no screen-space reflection march (cost test)
    }
}

// Fine ripples (river_ripple_cs): need their shaders and textures and the surface shader (they are drawn as its normal detail)
static int river3_ripples_on(void)
{
    return g_river3FineRipples > 0.0f && g_r3RipCs[0] != NULL && g_r3RipCs[1] != NULL && g_r3RipCs[2] != NULL && g_r3RipCs[3] != NULL &&
        g_r3RipCsN[0] != NULL && g_r3RipCsN[1] != NULL && g_r3RipCsN[2] != NULL && g_r3RipCsN[3] != NULL &&
        g_river3Surface && g_river3SurfacePs != NULL;
}

// River spray (river_spray_cs): thrown into the spray particles of the ocean (the two never run in the same place)
static int river3_spray_on(void)
{
    return g_river3Spray > 0.0f && g_waterSprayReady && g_r3SprayCs != NULL && g_r3SprayPs != NULL && g_r3SprayCb != NULL &&
        g_waterCsSpray != NULL;
}

// Fox's liquid particles (8b4c / 433e / 9bbc: the spray its artists placed at some rocks, the splashes at the legs, the mist at a
// waterfall's foot) are hidden while river v3 throws its own spray here (it does so at every rock and leg).
static int river3_hides_fox_spray(double now)
{
    return g_river3HideFoxSpray && river3_spray_on() && (now - g_r3SprayT) < 1.0;
}

// Constants for the flow-map pass and the domain shader (outside river3_frame): same layout, refreshed per river frame.
static ID3D11Buffer* river3_cb(void)
{
    return g_river3Ready ? g_river3Cb : NULL;
}

static ID3D11UnorderedAccessView* river3_scroll_uav(void)
{
    return (g_river3Ready && g_river3 && g_river3Scroll) ? g_river3ScrollU : NULL;
}

// SRVs the domain shader reads (t0 river map is bound by the caller): flow, bed, geometry.
static void river3_ds_srvs(ID3D11ShaderResourceView* out[3])
{
    out[0] = g_r3Flow.s;
    out[1] = g_r3Bed.s;
    out[2] = g_r3Geom.s;
}

// ---- GPU timestamps around the water's own work. River v3 (log line "river v3 gpu (5 s)"): slot 0 the per-frame compute, 1 the
// surface draws, 2 the flow-map draws. Ocean (water review 2026-10-11, step 2; log line "water ocean last 5 s", menu Performance):
// 3 the per-frame compute (FFT, legs / field, spray), 4 the 3D grid + spray draw, 5 the scene copy, 6 the caustics surface map at
// the combine. One query open at a time (everything runs under g_waterLock). Armed by river3_profile or the menu's Measure.
static const char* const kWaterProfNames[R3_PROF_SLOTS] = { "Water: river v3 compute", "Water: river surface draws",
    "Water: river flow-map draws", "Water: ocean compute (FFT, field)", "Water: ocean draw (grid + spray)",
    "Water: ocean scene copy", "Water: caustics surface map", "Water: (unused)" };
struct River3Query
{
    ID3D11Query* dj;
    ID3D11Query* t0;
    ID3D11Query* t1;
    int slot;
    DWORD born;
};
static River3Query g_r3QFree[192];
static int g_r3QFreeN = 0;
static River3Query g_r3QPend[192];
static int g_r3QPendN = 0;
static int g_r3QCreated = 0;
static River3Query g_r3QOpen = {};
static int g_r3QIsOpen = 0;
static SRWLOCK g_r3QLock = SRWLOCK_INIT;
static double g_r3ProfSum[R3_PROF_SLOTS] = {};
static LONG g_r3ProfCnt[R3_PROF_SLOTS] = {};
// g_r3ProfMs / g_r3ProfLast (smoothed ms per sample, tick of the last sample) are declared in mgsvcs_water.h

// River cost test (ADR-0037 amendment 39; human 2026-10-24: "the river surface costs ~8 ms, can we optimize it?"). The frame emulator
// cannot see everything the game runs (the voxel reflections, the game's own shadows, the real coverage), so the plugin measures
// itself: the menu button runs phases of 2.5 s each; in each one costly part of the river surface is off, its first 0.5 s is let
// settle and the rest is timed (the surface draws' GPU time per frame, the profiler's slot 1). The table goes to the log and the menu.
static const int kR3CostPhases = 8;
static const char* const kR3CostNames[kR3CostPhases] = { "everything", "no voxel reflections", "no blocked-ray test",
    "no screen-space reflection march", "Fox's one-tap sun shadow (no soft filter)", "no fine ripples", "no foam rafts or mud",
    "everything (again)" };
static DWORD g_r3CostT0 = 0;
static double g_r3CostSum = 0.0;            // surface ms timed in this phase
static LONG g_r3CostFrames = 0;             // frames timed in this phase (profiler slot 0 samples)
static float g_r3CostMs[kR3CostPhases] = {};
static int g_r3CostDone = 0;

static void river3_cost_start(void)
{
    g_r3CostPhase = 0;
    g_r3CostT0 = GetTickCount();
    g_r3CostSum = 0.0;
    g_r3CostFrames = 0;
    g_r3CostDone = 0;
}

// called per timed sample from river3_prof_poll (slot 0 = one per river frame, slot 1 = the surface draws)
static void river3_cost_sample(int slot, double ms, DWORD now)
{
    if (g_r3CostPhase < 0 || now - g_r3CostT0 < 500)
    {
        return;
    }
    if (slot == 1)
    {
        g_r3CostSum += ms;
    }
    else if (slot == 0)
    {
        ++g_r3CostFrames;
    }
}

static void river3_cost_advance(DWORD now)
{
    if (g_r3CostPhase < 0 || now - g_r3CostT0 < 2500)
    {
        return;
    }
    g_r3CostMs[g_r3CostPhase] = g_r3CostFrames > 0 ? (float)(g_r3CostSum / (double)g_r3CostFrames) : -1.0f;
    ++g_r3CostPhase;
    g_r3CostT0 = now;
    g_r3CostSum = 0.0;
    g_r3CostFrames = 0;
    if (g_r3CostPhase >= kR3CostPhases)
    {
        g_r3CostPhase = -1;
        g_r3CostDone = 1;
        char line[512];
        int n = _snprintf_s(line, sizeof(line), _TRUNCATE, "mgsvcs_core: river cost test (surface draws, GPU ms per frame):");
        for (int k = 0; k < kR3CostPhases && n > 0 && n < (int)sizeof(line) - 64; ++k)
        {
            int m = _snprintf_s(line + n, sizeof(line) - n, _TRUNCATE, " %s %.2f;", kR3CostNames[k], g_r3CostMs[k]);
            n = m > 0 ? n + m : (int)sizeof(line);
        }
        log_core(line);
    }
}

static int water_prof_armed(void)
{
    return g_river3Profile || g_profOn || g_r3CostPhase >= 0;
}

static void river3_prof_begin(ID3D11DeviceContext* ctx, int slot)
{
    if (!water_prof_armed() || ctx == NULL || g_r3QIsOpen || slot < 0 || slot >= R3_PROF_SLOTS)
    {
        return;
    }
    River3Query q = {};
    int create = 0;
    AcquireSRWLockExclusive(&g_r3QLock);
    if (g_r3QFreeN > 0)
    {
        q = g_r3QFree[--g_r3QFreeN];
    }
    else if (g_r3QCreated < 192)
    {
        ++g_r3QCreated;
        create = 1;
    }
    ReleaseSRWLockExclusive(&g_r3QLock);
    if (create)
    {
        ID3D11Device* dev = NULL;
        ctx->GetDevice(&dev);
        if (dev != NULL)
        {
            D3D11_QUERY_DESC qd = {};
            qd.Query = D3D11_QUERY_TIMESTAMP_DISJOINT;
            dev->CreateQuery(&qd, &q.dj);
            qd.Query = D3D11_QUERY_TIMESTAMP;
            dev->CreateQuery(&qd, &q.t0);
            dev->CreateQuery(&qd, &q.t1);
            dev->Release();
        }
        if (q.dj == NULL || q.t0 == NULL || q.t1 == NULL)
        {
            if (q.dj != NULL) q.dj->Release();
            if (q.t0 != NULL) q.t0->Release();
            if (q.t1 != NULL) q.t1->Release();
            AcquireSRWLockExclusive(&g_r3QLock);
            --g_r3QCreated;
            ReleaseSRWLockExclusive(&g_r3QLock);
            return;
        }
    }
    if (q.dj == NULL)
    {
        return;
    }
    q.slot = slot;
    q.born = GetTickCount();
    ctx->Begin(q.dj);
    ctx->End(q.t0);
    g_r3QOpen = q;
    g_r3QIsOpen = 1;
}

static void river3_prof_end(ID3D11DeviceContext* ctx)
{
    if (!g_r3QIsOpen)
    {
        return;
    }
    g_r3QIsOpen = 0;
    ctx->End(g_r3QOpen.t1);
    ctx->End(g_r3QOpen.dj);
    AcquireSRWLockExclusive(&g_r3QLock);
    g_r3QPend[g_r3QPendN++] = g_r3QOpen;
    ReleaseSRWLockExclusive(&g_r3QLock);
}

// immediate context only: collect finished timings
static void river3_prof_poll(ID3D11DeviceContext* ic)
{
    if (!water_prof_armed() || ic == NULL || ic->GetType() != D3D11_DEVICE_CONTEXT_IMMEDIATE)
    {
        return;
    }
    DWORD now = GetTickCount();
    AcquireSRWLockExclusive(&g_r3QLock);
    for (int i = 0; i < g_r3QPendN;)
    {
        River3Query q = g_r3QPend[i];
        D3D11_QUERY_DATA_TIMESTAMP_DISJOINT dd = {};
        UINT64 a = 0, b = 0;
        int done = 0, drop = 0;
        if (ic->GetData(q.dj, &dd, sizeof(dd), D3D11_ASYNC_GETDATA_DONOTFLUSH) == S_OK &&
            ic->GetData(q.t0, &a, sizeof(a), D3D11_ASYNC_GETDATA_DONOTFLUSH) == S_OK &&
            ic->GetData(q.t1, &b, sizeof(b), D3D11_ASYNC_GETDATA_DONOTFLUSH) == S_OK)
        {
            done = 1;
            if (!dd.Disjoint && dd.Frequency != 0 && b >= a)
            {
                double ms = (double)(b - a) / (double)dd.Frequency * 1000.0;
                g_r3ProfSum[q.slot] += ms;
                ++g_r3ProfCnt[q.slot];
                river3_cost_sample(q.slot, ms, now);
                g_r3ProfMs[q.slot] = g_r3ProfLast[q.slot] == 0 ? (float)ms : g_r3ProfMs[q.slot] * 0.9f + (float)ms * 0.1f;
                g_r3ProfLast[q.slot] = now;
            }
        }
        else if (now - q.born > 4000)
        {
            drop = 1;
        }
        if (done)
        {
            g_r3QFree[g_r3QFreeN++] = q;
        }
        if (drop)
        {
            q.dj->Release();
            q.t0->Release();
            q.t1->Release();
            --g_r3QCreated;
        }
        if (done || drop)
        {
            g_r3QPend[i] = g_r3QPend[--g_r3QPendN];
        }
        else
        {
            ++i;
        }
    }
    ReleaseSRWLockExclusive(&g_r3QLock);
}

// One frame of the steady flow. Called with g_waterLock held, at the first main-pass river draw, before Fox's river
// meshes. vsScene = Fox's cVSScene (b2) of that draw, depth = its PS t13. Returns 1 when the solution is usable.
static int river3_frame(ID3D11DeviceContext* ctx, ID3D11Device* dev, ID3D11Buffer* vsScene, ID3D11ShaderResourceView* depth)
{
    double now = water_now();
    g_r3SprayPiecesLast = g_r3SprayPieces;   // a new frame: the spray goes after as many river pieces as the last one had
    g_r3SprayPieces = 0;
    if (!g_river3 || g_river3Failed || vsScene == NULL || depth == NULL || g_waterRiverFlowSrv == NULL)
    {
        g_river3SurfaceValid = 0;
        return 0;
    }
    if (!g_river3TerrainSeen)
    {
        if ((now - g_river3WaitLogT) > 10.0)
        {
            g_river3WaitLogT = now;
            log_core("mgsvcs_core: river v3 waiting for a terrain draw (VS d5c4/71a3/63e7 not seen yet)");
        }
        g_river3SurfaceValid = 0;
        return 0;
    }
    if (!river3_prepare_locked(dev))
    {
        g_river3SurfaceValid = 0;
        return 0;
    }
    double sim = water_sim_now();
    if (g_waterPaused)
    {
        return g_river3SurfaceValid;   // frozen game: keep the last solution
    }
    float dt = g_river3LastSim < 0.0 ? 0.016f : (float)(sim - g_river3LastSim);
    dt = dt < 0.0f ? 0.0f : (dt > 0.1f ? 0.1f : dt);
    g_river3LastSim = sim;
    g_river3Dt = dt;
    g_river3Time = sim;
    g_river3FrameNo++;
    InterlockedIncrement(&g_river3Frames5s);
    int diag = g_river3DiagPending == 0 && (now - g_river3DiagT) > 5.0;

    D3D11_TEXTURE2D_DESC dd = {};
    {
        ID3D11Resource* r = NULL;
        depth->GetResource(&r);
        if (r != NULL)
        {
            static_cast<ID3D11Texture2D*>(r)->GetDesc(&dd);
            r->Release();
        }
    }
    if (dd.Width == 0 || dd.Height == 0)
    {
        return g_river3SurfaceValid;
    }

    // save what we touch
    ID3D11ComputeShader* oCs = NULL;
    ID3D11Buffer* oCb[6] = { NULL, NULL, NULL, NULL, NULL, NULL };   // b2, b6, b7, b8, b5, b13
    ID3D11ShaderResourceView* oSrv[6] = {};
    ID3D11SamplerState* oSmp = NULL;
    ID3D11SamplerState* oSmp0 = NULL;
    ID3D11UnorderedAccessView* oUav[8] = {};
    ctx->CSGetShader(&oCs, NULL, NULL);
    ctx->CSGetConstantBuffers(2, 1, &oCb[0]);
    ctx->CSGetConstantBuffers(6, 1, &oCb[1]);
    ctx->CSGetConstantBuffers(7, 1, &oCb[2]);
    ctx->CSGetConstantBuffers(8, 1, &oCb[3]);
    ctx->CSGetConstantBuffers(5, 1, &oCb[4]);
    ctx->CSGetConstantBuffers(13, 1, &oCb[5]);
    ctx->CSGetSamplers(0, 1, &oSmp0);
    ctx->CSGetShaderResources(0, 6, oSrv);
    ctx->CSGetSamplers(4, 1, &oSmp);
    ctx->CSGetUnorderedAccessViews(0, 8, oUav);

    float c[R3_CB_FLOATS];
    river3_fill_constants(c, 0, diag);
    ctx->UpdateSubresource(g_river3Cb, 0, NULL, c, 0, 0);
    ctx->CSSetConstantBuffers(2, 1, &vsScene);
    ctx->CSSetConstantBuffers(6, 1, &g_river3ObjCb);
    ctx->CSSetConstantBuffers(7, 1, &g_river3MatCb);
    ctx->CSSetConstantBuffers(8, 1, &g_river3Cb);
    ctx->CSSetSamplers(4, 1, &g_r3Smp);
    if (diag)
    {
        // zero the log counters (elements 8..63) before this frame accumulates them
        int zero[56] = {};
        D3D11_BOX box = { 8 * 4, 0, 0, 64 * 4, 1, 1 };
        ctx->UpdateSubresource(g_r3Centre, 0, &box, zero, 0, 0);
    }
    ID3D11ShaderResourceView* nullSrv[6] = {};
    ID3D11UnorderedAccessView* nullUav[8] = {};
    auto setSrv = [&](ID3D11ShaderResourceView* t0, ID3D11ShaderResourceView* t1, ID3D11ShaderResourceView* t2,
        ID3D11ShaderResourceView* t3, int terrain)
    {
        ID3D11ShaderResourceView* s[6] = { t0, t1, t2, t3, terrain ? g_river3TileSrv : NULL, terrain ? g_river3AtlasSrv : NULL };
        ctx->CSSetShaderResources(0, 6, s);
    };
    auto setUav = [&](ID3D11UnorderedAccessView* u0, ID3D11UnorderedAccessView* u1, ID3D11UnorderedAccessView* u2,
        ID3D11UnorderedAccessView* u3, ID3D11UnorderedAccessView* u4, ID3D11UnorderedAccessView* u5,
        ID3D11UnorderedAccessView* u6, ID3D11UnorderedAccessView* u7)
    {
        ID3D11UnorderedAccessView* u[8] = { u0, u1, u2, u3, u4, u5, u6, u7 };
        ctx->CSSetUnorderedAccessViews(0, 8, u, NULL);
    };
    auto clear = [&]()
    {
        ctx->CSSetUnorderedAccessViews(0, 8, nullUav, NULL);
        ctx->CSSetShaderResources(0, 6, nullSrv);
    };
    const UINT g256 = R3_N / 8;
    river3_prof_begin(ctx, 0);
    // 0) Fox's scroll rate per material: fold last frame's observations of the flow pass into the filtered velocity
    if (g_river3Scroll)
    {
        setUav(g_river3ScrollU, NULL, NULL, NULL, NULL, NULL, NULL, NULL);
        ctx->CSSetShader(g_r3ScrollCs, NULL, 0);
        ctx->Dispatch(1, 1, 1);
        clear();
    }
    // waterline contact (waves) is only gathered when something draws it
    const int wavesOn = g_r3WaveCs != NULL && g_river3Surface && g_river3WaveSource > 0.0f && dt > 0.0f;
    const int ripOn = river3_ripples_on() && dt > 0.0f;
    if (ripOn)
    {
        const UINT zeroR[4] = { 0, 0, 0, 0 };
        ctx->ClearUnorderedAccessViewUint(g_r3RipContact.u, zeroR);
        ctx->ClearUnorderedAccessViewUint(g_r3RipContactN.u, zeroR);
    }
    if (wavesOn)
    {
        const UINT zero4[4] = { 0, 0, 0, 0 };
        ctx->ClearUnorderedAccessViewUint(g_r3Contact.u, zero4);
    }
    auto clearAll = [&]()
    {
        ID3D11ShaderResourceView* n13[13] = {};
        ctx->CSSetUnorderedAccessViews(0, 8, nullUav, NULL);
        ctx->CSSetShaderResources(0, 13, n13);
    };
    // 1) obstacles: Fox's depth above the terrain heightmap, near the river surface (+ the waterline contact map for the waves)
    setSrv(g_waterRiverFlowSrv, depth, NULL, NULL, 1);
    const int plantsOn = g_river3SoftPlants && g_r3Plant.u != NULL && g_sunMatSrv[0] != NULL;
    if (g_r3Plant.u != NULL)
    {
        const UINT zero4p[4] = { 0, 0, 0, 0 };
        ctx->ClearUnorderedAccessViewUint(g_r3Plant.u, zero4p);
    }
    ID3D11ShaderResourceView* matIn = plantsOn ? g_sunMatSrv[0] : NULL;   // Fox's G-buffer material index (this frame's sun draw)
    ctx->CSSetShaderResources(9, 1, &matIn);
    setUav(NULL, g_r3Obs.u, NULL, plantsOn ? g_r3Plant.u : NULL, ripOn ? g_r3RipContactN.u : NULL, ripOn ? g_r3RipContact.u : NULL, g_r3CentreU,
        wavesOn ? g_r3Contact.u : NULL);   // u4 near ripple contact, u5 far
    ctx->CSSetShader(g_r3Cs[R3_OBS], NULL, 0);
    ctx->Dispatch((dd.Width / 2 + 7) / 8, (dd.Height / 2 + 7) / 8, 1);
    if (diag)
    {
        ctx->CSSetShader(g_r3Cs[R3_CHECK], NULL, 0);
        ctx->Dispatch((dd.Width / 4 + 7) / 8, (dd.Height / 4 + 7) / 8, 1);
    }
    clear();
    {
        ID3D11ShaderResourceView* noMat = NULL;
        ctx->CSSetShaderResources(9, 1, &noMat);
    }
    // 1b) river hits (amendment 21): last frame's splash marks into this frame's contact maps (the waves / ripples read them next)
    if (g_r3HitPs != NULL && g_r3HitWave.u != NULL && (wavesOn || ripOn))
    {
        setUav(g_r3HitWave.u, g_r3HitRip.u, wavesOn ? g_r3Contact.u : NULL, NULL, NULL, NULL, g_r3CentreU, NULL);
        ctx->CSSetShader(g_r3HitsCs, NULL, 0);
        ctx->Dispatch(R3_F / 8, R3_F / 8, 1);
        clear();
    }
    {
        // rain on the river (amendment 21): fades in / out over ~3 s with Fox's rain (its rain lighting combine)
        float target = (g_waterRainSeen > 0.0 && (water_now() - g_waterRainSeen) < 1.0) ? 1.0f : 0.0f;
        g_river3RainLevel += (target - g_river3RainLevel) * (1.0f - expf(-dt / 3.0f));
    }
    // 2) geometry: bed, persistent obstacles, depth, kinds, authored flow
    setSrv(g_waterRiverFlowSrv, NULL, NULL, NULL, 1);
    setUav(g_r3Bed.u, g_r3Obs.u, g_r3Geom.u, g_r3P.u, NULL, g_r3ObsStateU, g_r3CentreU, NULL);
    ctx->CSSetShader(g_r3Cs[R3_PREP], NULL, 0);
    ctx->Dispatch(g256, g256, 1);
    clear();
    setUav(NULL, NULL, NULL, NULL, NULL, NULL, g_r3CentreU, NULL);
    ctx->CSSetShader(g_r3Cs[R3_CENTRE], NULL, 0);
    ctx->Dispatch(1, 1, 1);
    clear();
    // 3) divergence of the authored discharge
    setSrv(NULL, NULL, g_r3Geom.s, NULL, 0);
    setUav(NULL, NULL, NULL, NULL, g_r3Rhs.u, NULL, NULL, NULL);
    ctx->CSSetShader(g_r3Cs[R3_DIV], NULL, 0);
    ctx->Dispatch(g256, g256, 1);
    clear();
    // 4) red-black SOR sweeps on the pressure (warm start: p persists). Two constant buffers carry the sweep colour, set once.
    setSrv(NULL, NULL, NULL, g_r3Rhs.s, 0);
    setUav(NULL, NULL, NULL, g_r3P.u, NULL, NULL, NULL, NULL);
    ctx->CSSetShader(g_r3Cs[R3_GS], NULL, 0);
    for (int col = 0; col < 2; ++col)
    {
        river3_fill_constants(c, col, 0);
        ctx->UpdateSubresource(g_river3CbCol[col], 0, NULL, c, 0, 0);
    }
    for (int it = 0; it < g_river3Iter; ++it)
    {
        for (int col = 0; col < 2; ++col)
        {
            ctx->CSSetConstantBuffers(8, 1, &g_river3CbCol[col]);
            ctx->Dispatch(g256, g256, 1);
        }
    }
    clear();
    // 5) velocity, Froude, Bernoulli
    g_river3SurfaceValid = 1;
    river3_fill_constants(c, 0, 0);
    ctx->UpdateSubresource(g_river3Cb, 0, NULL, c, 0, 0);
    ctx->CSSetConstantBuffers(8, 1, &g_river3Cb);
    setSrv(NULL, NULL, g_r3Geom.s, NULL, 0);
    setUav(NULL, NULL, NULL, g_r3P.u, NULL, NULL, NULL, g_r3Flow.u);
    ctx->CSSetShader(g_r3Cs[R3_VEL], NULL, 0);
    ctx->Dispatch(g256, g256, 1);
    clear();
    // 5b) swirling flow (amendment 27): eddies shed by rocks, carried by the current, written over the steady flow (off: untouched)
    river3_swirl_pass(ctx, dev);
    // 6) waves on the fine grid: last frame's field carried a little by the flow, damped, driven by the change of waterline contact
    if (wavesOn)
    {
        int prev = g_r3WaveCur, next = 1 - g_r3WaveCur;
        ID3D11ShaderResourceView* in[8] = { NULL, g_r3Bed.s, g_r3Geom.s, NULL, NULL, NULL, g_r3Flow.s, g_r3Wave[prev].s };   // t1 bed (plunge), t2 geom, t6 flow, t7 previous waves
        ctx->CSSetShaderResources(0, 8, in);
        ctx->CSSetShaderResources(8, 1, &g_r3Contact.s);                                                                  // t8 contact
        ID3D11UnorderedAccessView* wu[2] = { g_r3Wave[next].u, g_r3Bow.u };   // u0 waves, u1 bow height at the contact
        ctx->CSSetUnorderedAccessViews(0, 2, wu, NULL);
        ctx->CSSetShader(g_r3WaveCs, NULL, 0);
        ctx->Dispatch(R3_F / 8, R3_F / 8, 1);
        clearAll();
        g_r3WaveCur = next;
    }
    // 6b) fine ripples on their two grids (amendment 29: near 2 cm round Snake, far 8 cm round the camera): contact -> smoothed mask,
    // the ripples carried by the current + sources, the dispersive gradient in Fourier space, the step on the grid with walls
    if (ripOn)
    {
        const UINT gR = R3_F / 8;
        auto ripGrid = [&](ID3D11ComputeShader* const* rcs, River3Tex& contact, River3Tex& mask, River3Tex& state, River3Tex* z,
                           River3Tex& meta, River3Tex& qa)
        {
            ctx->CSSetShaderResources(8, 1, &contact.s);                                                                   // t8 contact
            ctx->CSSetUnorderedAccessViews(0, 1, &mask.u, NULL);
            ctx->CSSetShader(rcs[0], NULL, 0);
            ctx->Dispatch(gR, gR, 1);
            clearAll();
            // carried by the current + the sources (legs, rain, splash drops, bullets) -> z = h (u2), qa = (h, q) (u3)
            ID3D11ShaderResourceView* in[17] = { NULL, NULL, g_r3Geom.s, NULL, NULL, NULL, g_r3Flow.s, NULL, contact.s, mask.s, state.s,
                meta.s, NULL, NULL, NULL, g_r3BucketS[0], g_r3BucketS[1] };
            ctx->CSSetShaderResources(0, 17, in);                                                                          // t2 t6 t8-t11, t15 t16 impacts
            ID3D11UnorderedAccessView* zu[4] = { NULL, NULL, z[0].u, qa.u };
            ctx->CSSetUnorderedAccessViews(0, 4, zu, NULL);
            ctx->CSSetShader(rcs[1], NULL, 0);
            ctx->Dispatch(gR, gR, 1);
            clearAll();
            // forward FFT (rows, columns), the gradient per wave number, inverse FFT: Z0 -> Z1 -> Z0 -> Z1 -> Z0 -> Z1
            auto fft = [&](int which, int from)
            {
                ctx->CSSetShaderResources(0, 1, &z[from].s);
                ctx->CSSetUnorderedAccessViews(0, 1, &z[1 - from].u, NULL);
                ctx->CSSetShader(g_r3RipFftCs[which], NULL, 0);
                ctx->Dispatch(1, R3_F, 1);
                clearAll();
            };
            fft(0, 0);
            fft(1, 1);
            ctx->CSSetShaderResources(12, 1, &z[0].s);
            ID3D11UnorderedAccessView* su[3] = { NULL, NULL, z[1].u };
            ctx->CSSetUnorderedAccessViews(0, 3, su, NULL);
            ctx->CSSetShader(rcs[2], NULL, 0);
            ctx->Dispatch(gR, gR, 1);
            clearAll();
            fft(2, 1);
            fft(3, 0);
            // back on the grid: the flow rates, walls, the height, the edge sponge, stamps, this frame's mask
            ID3D11ShaderResourceView* fin[15] = { NULL, NULL, g_r3Geom.s, NULL, NULL, NULL, g_r3Flow.s, NULL, contact.s, mask.s, NULL, NULL,
                z[1].s, qa.s, NULL };
            ctx->CSSetShaderResources(0, 15, fin);
            ID3D11UnorderedAccessView* ru[2] = { state.u, meta.u };
            ctx->CSSetUnorderedAccessViews(0, 2, ru, NULL);
            ctx->CSSetShader(rcs[3], NULL, 0);
            ctx->Dispatch(gR, gR, 1);
            ID3D11ShaderResourceView* n17[17] = {};
            ctx->CSSetShaderResources(0, 17, n17);
            clearAll();
        };
        ripGrid(g_r3RipCsN, g_r3RipContactN, g_r3RipMaskN, g_r3RipStateN, g_r3RipZN, g_r3RipMetaN, g_r3RipQaN);
        ripGrid(g_r3RipCs, g_r3RipContact, g_r3RipMask, g_r3RipState, g_r3RipZ, g_r3RipMeta, g_r3RipQa);
        const UINT zeroH[4] = { 0, 0, 0, 0 };
        if (g_r3HitRip.u != NULL && g_r3HitRipN.u != NULL)
        {
            // last frame's splash marks (counted for the log): cleared for this frame's splashes
            ctx->ClearUnorderedAccessViewUint(g_r3HitRip.u, zeroH);
            ctx->ClearUnorderedAccessViewUint(g_r3HitRipN.u, zeroH);
        }
        if (g_r3BucketU != NULL)
        {
            // the impact buckets roll over: this frame's become "the frame before", then the next splashes start from empty
            ctx->CopyResource(g_r3Bucket[1], g_r3Bucket[0]);
            ctx->ClearUnorderedAccessViewUint(g_r3BucketU, zeroH);
        }
    }
    // 7) foam: last frame's foam carried by the new flow, decayed, plus this frame's sources (impacts on obstacles, bodies in the water)
    if (g_r3FoamCs != NULL && g_river3Foam > 0.0f)
    {
        const int raftsOn = river3_rafts_ready(dev);
        int prev = g_r3FoamCur, next = 1 - g_r3FoamCur;
        ID3D11ShaderResourceView* in[8] = { NULL, g_r3Bed.s, g_r3Geom.s, NULL, NULL, NULL, g_r3Flow.s, g_r3Foam[prev].s };   // t1 bed (plunge), t2 geom, t6 flow, t7 previous foam
        ctx->CSSetShaderResources(0, 8, in);
        ctx->CSSetShaderResources(8, 1, &g_r3Wave[g_r3WaveCur].s);                                                        // t8 wave field (activity)
        ID3D11ShaderResourceView* plantIn = plantsOn ? g_r3Plant.s : NULL;
        ctx->CSSetShaderResources(9, 1, &plantIn);                                                                         // t9 plants in the water
        ID3D11UnorderedAccessView* fu[2] = { g_r3Foam[next].u, raftsOn ? g_r3FoamSrc.u : NULL };   // u1: where foam is born (rafts)
        ctx->CSSetUnorderedAccessViews(0, 2, fu, NULL);
        ctx->CSSetShader(g_r3FoamCs, NULL, 0);
        ctx->Dispatch(g256, g256, 1);
        clearAll();
        g_r3FoamCur = next;
        if (raftsOn && dt > 0.0f)
        {
            river3_rafts_pass(ctx);   // 7a) travelling foam: emit, move, bins (amendment 33)
        }
        else if (!raftsOn)
        {
            g_r3RaftWasOn = 0;
        }
    }
    // 7a') mud stirred up by bodies moving in shallow water (the wave field's activity), carried, settling (amendment 34)
    if (river3_mud_ready(dev) && wavesOn)
    {
        river3_mud_pass(ctx, g_r3Wave[g_r3WaveCur].s);
    }
    else if (g_river3Mud <= 0.0f)
    {
        g_r3MudWasOn = 0;
    }
    // 7b) spray: thrown at every impact on a rock / log / leg (river_spray_cs), then all spray particles moved (water_spray_cs)
    if (river3_spray_on() && dt > 0.0f)
    {
        ID3D11ShaderResourceView* in[9] = { g_waterRiverFlowSrv, NULL, g_r3Geom.s, NULL, NULL, NULL, NULL, NULL,
            wavesOn ? g_r3Wave[g_r3WaveCur].s : NULL };                                                                  // t0 river map, t2 geom, t8 waves
        ctx->CSSetShaderResources(0, 9, in);
        ID3D11UnorderedAccessView* su[2] = { g_waterSprayUav, g_waterSprayCountUav };
        ctx->CSSetUnorderedAccessViews(0, 2, su, NULL);
        ctx->CSSetShader(g_r3SprayCs, NULL, 0);
        ctx->Dispatch(g256, g256, 1);
        clearAll();
        float sc[20] = {};
        sc[3] = dt;
        ctx->UpdateSubresource(g_r3SprayCb, 0, NULL, sc, 0, 0);
        ctx->CSSetShader(g_waterCsSpray, NULL, 0);
        ctx->CSSetConstantBuffers(13, 1, &g_r3SprayCb);
        ctx->CSSetConstantBuffers(5, 1, &g_waterSeaCb);
        ctx->CSSetSamplers(0, 1, &g_waterWrapSmp);
        ctx->CSSetUnorderedAccessViews(0, 1, &g_waterSprayUav, NULL);
        ctx->Dispatch(kWaterSprayN / 64, 1, 1);
        clearAll();
        g_r3SprayT = now;
    }
    // 7a) wakes: a slow-wave field carried by the full current, held up at rocks and legs: the V comes out of the simulation
    const int wakeOn = river3_wake_on() && dt > 0.0f;
    if (wakeOn)
    {
        int prev = g_r3WakeCur, next = 1 - g_r3WakeCur;
        ID3D11ShaderResourceView* in[9] = { NULL, NULL, g_r3Geom.s, NULL, NULL, NULL, g_r3Flow.s, g_r3Wake[prev].s,
            wavesOn ? g_r3Contact.s : NULL };                                                                              // t2 geom, t6 flow, t7 previous wake, t8 legs
        ctx->CSSetShaderResources(0, 9, in);
        ctx->CSSetUnorderedAccessViews(0, 1, &g_r3Wake[next].u, NULL);
        ctx->CSSetShader(g_r3WakeCs, NULL, 0);
        ctx->Dispatch(R3_F / 8, R3_F / 8, 1);
        clearAll();
        g_r3WakeCur = next;
    }
    // 7b) standing waves at rocks: rock cells in fast water become emitters, their V patterns are laid on the fine grid
    const int standOn = river3_standing_on();
    if (standOn)
    {
        const UINT zero4[4] = { 0, 0, 0, 0 };
        ctx->ClearUnorderedAccessViewUint(g_r3StandCountU, zero4);
        ctx->ClearUnorderedAccessViewUint(g_r3StandAcc.u, zero4);
        ctx->CSSetShaderResources(2, 1, &g_r3Geom.s);                                                                     // t2 geom
        ID3D11UnorderedAccessView* eu[3] = { g_r3StandEmitU, g_r3StandCountU, g_r3StandAcc.u };
        ctx->CSSetUnorderedAccessViews(0, 3, eu, NULL);
        ctx->CSSetShader(g_r3StandCs[0], NULL, 0);
        ctx->Dispatch(R3_N / 8, R3_N / 8, 1);
        clearAll();
        ID3D11ShaderResourceView* es[2] = { g_r3StandEmitS, g_r3StandCountS };                                             // t9 emitters, t10 count
        ctx->CSSetShaderResources(9, 2, es);
        ID3D11UnorderedAccessView* au[3] = { NULL, NULL, g_r3StandAcc.u };
        ctx->CSSetUnorderedAccessViews(0, 3, au, NULL);
        ctx->CSSetShader(g_r3StandCs[1], NULL, 0);
        ctx->Dispatch(1024, 1, 1);   // one group per possible emitter; groups past the count return at once
        clearAll();
    }
    // 8) surface map for the pixel shader: tilt (Bernoulli + waves + standing waves), water fraction, foam, on the fine grid
    if (g_r3SurfCs != NULL && g_river3Surface)
    {
        ID3D11ShaderResourceView* in[8] = { NULL, NULL, g_r3Geom.s, NULL, NULL, NULL, g_r3Flow.s, g_r3Wave[g_r3WaveCur].s };   // t2 geom, t6 flow, t7 waves
        ctx->CSSetShaderResources(0, 8, in);
        ID3D11ShaderResourceView* in811[4] = { g_r3Foam[g_r3FoamCur].s, wavesOn ? g_r3Bow.s : NULL, standOn ? g_r3StandAcc.s : NULL,
            wakeOn ? g_r3Wake[g_r3WakeCur].s : NULL };                                                                     // t8 foam, t9 bow, t10 standing, t11 wakes
        ctx->CSSetShaderResources(8, 4, in811);
        ctx->CSSetUnorderedAccessViews(0, 1, &g_r3Surf.u, NULL);
        ctx->CSSetShader(g_r3SurfCs, NULL, 0);
        ctx->Dispatch(R3_F / 8, R3_F / 8, 1);
        clearAll();
    }
    river3_prof_end(ctx);
    if (diag)
    {
        ctx->CopyResource(g_r3CentreStage, g_r3Centre);
        ctx->CopyResource(g_r3ScrollStage, g_r3Scroll);
        if (g_r3ObjStage == NULL && g_river3ObjCb != NULL)
        {
            D3D11_BUFFER_DESC sd = {};
            sd.ByteWidth = 208;
            sd.Usage = D3D11_USAGE_STAGING;
            sd.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
            dev->CreateBuffer(&sd, NULL, &g_r3ObjStage);
        }
        if (g_r3ObjStage != NULL && g_river3ObjCb != NULL)
        {
            ctx->CopyResource(g_r3ObjStage, g_river3ObjCb);
        }
        if (g_r3FlowMapStage != NULL && g_waterRiverFlowTex != NULL)
        {
            ctx->CopyResource(g_r3FlowMapStage, g_waterRiverFlowTex);
        }
        g_river3DiagT = now;
        InterlockedExchange(&g_river3DiagPending, 1);
    }

    // restore
    ctx->CSSetShader(oCs, NULL, 0);
    ctx->CSSetConstantBuffers(2, 1, &oCb[0]);
    ctx->CSSetConstantBuffers(6, 1, &oCb[1]);
    ctx->CSSetConstantBuffers(7, 1, &oCb[2]);
    ctx->CSSetConstantBuffers(8, 1, &oCb[3]);
    ctx->CSSetConstantBuffers(5, 1, &oCb[4]);
    ctx->CSSetConstantBuffers(13, 1, &oCb[5]);
    ctx->CSSetShaderResources(0, 6, oSrv);
    ctx->CSSetSamplers(4, 1, &oSmp);
    ctx->CSSetSamplers(0, 1, &oSmp0);
    ctx->CSSetUnorderedAccessViews(0, 8, oUav, NULL);
    gi_release((IUnknown**)&oCs);
    gi_release((IUnknown**)&oSmp);
    gi_release((IUnknown**)&oSmp0);
    for (int i = 0; i < 6; ++i)
    {
        gi_release((IUnknown**)&oCb[i]);
    }
    for (int i = 0; i < 6; ++i)
    {
        gi_release((IUnknown**)&oSrv[i]);
    }
    for (int i = 0; i < 8; ++i)
    {
        gi_release((IUnknown**)&oUav[i]);
    }
    return 1;
}

// River v3 changes the water itself (flow-following ripples, deformation, foam) through our port of Fox's river pixel shader
static int river3_surface_active(void)
{
    return g_river3Surface && g_river3SurfacePs != NULL && g_r3SurfCs != NULL && river3_surface_ready();
}

// After Fox's splash draw (Liquid2Final) over a river: draw it, then the same particles again with the hit marker (no colour, Fox's
// depth test: a splash hidden behind a rock marks nothing). Returns 0 (Fox draws as usual) when hits are off or no river is near.
static int river3_hits_after_splash(ID3D11DeviceContext* ctx, CsDrawFn issue, void* fn, UINT a, UINT b, INT c)
{
    // Not while it rains (ADR-0037 amendment 38; human 2026-10-24, screenshot: the whole river clouded brown in rain): Fox draws
    // its raindrop splashes with the same Liquid2Final shader as a shot's, so every drop was marked as a bullet (log: ~900 splash
    // draws a second in rain, ~20 from shooting): waves and craters everywhere, and the waves stirred the mud up over the whole
    // river. The rain rings dot the water then anyway.
    if (!g_river3BulletHits || g_r3HitPs == NULL || g_r3NoColourBs == NULL || g_r3HitWave.u == NULL || !g_river3Ready ||
        g_waterRiverFlowSrv == NULL || g_waterLastRiver3d < 0.0 || (water_now() - g_waterLastRiver3d) > 1.0 ||
        g_river3RainLevel > 0.02f)
    {
        return 0;
    }
    issue(ctx, fn, a, b, c);   // Fox's splash, unchanged
    ID3D11PixelShader* oPs = NULL;
    ID3D11ShaderResourceView* oT0 = NULL;
    ID3D11Buffer* oB8 = NULL;
    ID3D11BlendState* oBs = NULL;
    float oBf[4];
    UINT oMask = 0;
    ctx->PSGetShader(&oPs, NULL, NULL);
    ctx->PSGetShaderResources(0, 1, &oT0);
    ctx->PSGetConstantBuffers(8, 1, &oB8);
    ctx->OMGetBlendState(&oBs, oBf, &oMask);
    g_origPSSet(ctx, g_r3HitPs, NULL, 0);
    ctx->PSSetShaderResources(0, 1, &g_waterRiverFlowSrv);   // the river map (coverage + surface height)
    ctx->PSSetConstantBuffers(8, 1, &g_river3Cb);
    float bf[4] = { 0.0f, 0.0f, 0.0f, 0.0f };
    ctx->OMSetBlendState(g_r3NoColourBs, bf, 0xffffffff);
    ID3D11UnorderedAccessView* hu[4] = { g_r3HitWave.u, g_r3HitRip.u, g_r3HitRipN.u, g_r3BucketU };   // u4 waves, u5 / u6 ripples, u7 impacts
    UINT keep[4] = { (UINT)-1, (UINT)-1, (UINT)-1, (UINT)-1 };
    ctx->OMSetRenderTargetsAndUnorderedAccessViews(D3D11_KEEP_RENDER_TARGETS_AND_DEPTH_STENCIL, NULL, NULL, 4, 4, hu, keep);
    issue(ctx, fn, a, b, c);
    ID3D11UnorderedAccessView* nu[4] = { NULL, NULL, NULL, NULL };
    ctx->OMSetRenderTargetsAndUnorderedAccessViews(D3D11_KEEP_RENDER_TARGETS_AND_DEPTH_STENCIL, NULL, NULL, 4, 4, nu, keep);
    g_origPSSet(ctx, oPs, NULL, 0);
    ctx->PSSetShaderResources(0, 1, &oT0);
    ctx->PSSetConstantBuffers(8, 1, &oB8);
    ctx->OMSetBlendState(oBs, oBf, oMask);
    gi_release((IUnknown**)&oPs);
    gi_release((IUnknown**)&oT0);
    gi_release((IUnknown**)&oB8);
    gi_release((IUnknown**)&oBs);
    InterlockedIncrement(&g_r3HitDraws5s);
    return 1;
}

static int river3_model_active(void)
{
    return g_river3Surface && g_river3ModelPs != NULL && g_r3SurfCs != NULL && river3_surface_ready();
}

// The reflection chain's surface shaders (MGSVCS_R3_CHAIN), compiled the first time the chain is on (~2 s each; then the shader
// cache). Returns 1 when the variant for this kind of river is ready.
static int river3_chain_ready(ID3D11DeviceContext* ctx, int model)
{
    if (!g_river3Chain && !river3_rays_only())
    {
        return 0;
    }
    if (!g_river3ChainTried)
    {
        g_river3ChainTried = 1;
        ID3D11Device* dev = NULL;
        ctx->GetDevice(&dev);
        if (dev != NULL)
        {
            const D3D_SHADER_MACRO m0[] = { { "MGSVCS_RIVER_RIPPLE", "1" }, { "MGSVCS_RIVER_V3", "1" }, { "MGSVCS_R3_CHAIN", "1" }, { NULL, NULL } };
            const D3D_SHADER_MACRO m1[] = { { "MGSVCS_RIVER_RIPPLE", "1" }, { "MGSVCS_RIVER_V3", "1" }, { "MGSVCS_RIVER_MODEL", "1" },
                { "MGSVCS_R3_CHAIN", "1" }, { NULL, NULL } };
            const D3D_SHADER_MACRO* mm[2] = { m0, m1 };
            g_inCreateMagenta = 1;
            for (int k = 0; k < 2; ++k)
            {
                ID3DBlob* sb = water_compile("river3_surface_ps.hlsl", "ps_5_0", mm[k]);
                if (sb != NULL)
                {
                    if (FAILED(dev->CreatePixelShader(sb->GetBufferPointer(), sb->GetBufferSize(), NULL, &g_river3ChainPs[k])))
                    {
                        g_river3ChainPs[k] = NULL;
                    }
                    sb->Release();
                }
            }
            g_inCreateMagenta = 0;
            water_log_compiles("river reflection chain");
            dev->Release();
        }
        log_core(g_river3ChainPs[0] != NULL && g_river3ChainPs[1] != NULL ? "mgsvcs_core: river reflection chain ready" :
            "mgsvcs_core: river reflection chain shaders missing (the river keeps its own reflection)");
    }
    return g_river3ChainPs[model ? 1 : 0] != NULL;
}

// Our river look's surface shaders (MGSVCS_R3_LOOK on top of MGSVCS_R3_CHAIN), compiled the first time the look is on (~2 s each;
// then the shader cache). Returns 1 when the variant for this kind of river is ready.
static int river3_look_ready(ID3D11DeviceContext* ctx, int model)
{
    if (!g_river3Look)
    {
        return 0;
    }
    if (!g_river3LookTried)
    {
        g_river3LookTried = 1;
        ID3D11Device* dev = NULL;
        ctx->GetDevice(&dev);
        if (dev != NULL)
        {
            const D3D_SHADER_MACRO m0[] = { { "MGSVCS_RIVER_RIPPLE", "1" }, { "MGSVCS_RIVER_V3", "1" }, { "MGSVCS_R3_CHAIN", "1" },
                { "MGSVCS_R3_LOOK", "1" }, { NULL, NULL } };
            const D3D_SHADER_MACRO m1[] = { { "MGSVCS_RIVER_RIPPLE", "1" }, { "MGSVCS_RIVER_V3", "1" }, { "MGSVCS_RIVER_MODEL", "1" },
                { "MGSVCS_R3_CHAIN", "1" }, { "MGSVCS_R3_LOOK", "1" }, { NULL, NULL } };
            const D3D_SHADER_MACRO* mm[2] = { m0, m1 };
            g_inCreateMagenta = 1;
            for (int k = 0; k < 2; ++k)
            {
                ID3DBlob* sb = water_compile("river3_surface_ps.hlsl", "ps_5_0", mm[k]);
                if (sb != NULL)
                {
                    if (FAILED(dev->CreatePixelShader(sb->GetBufferPointer(), sb->GetBufferSize(), NULL, &g_river3LookPs[k])))
                    {
                        g_river3LookPs[k] = NULL;
                    }
                    sb->Release();
                }
            }
            g_inCreateMagenta = 0;
            water_log_compiles("river look");
            dev->Release();
        }
        log_core(g_river3LookPs[0] != NULL && g_river3LookPs[1] != NULL ? "mgsvcs_core: river look (ours) ready" :
            "mgsvcs_core: river look shaders missing (the river keeps Fox's look)");
    }
    return g_river3LookPs[model ? 1 : 0] != NULL;
}

// our look is drawn somewhere (the constants then carry the map's water colours for it)
static int river3_look_active(void)
{
    return g_river3Look && (g_river3LookPs[0] != NULL || g_river3LookPs[1] != NULL);
}

// Fox's river surface draw (the main view, PS ac5c) with our port of its pixel shader: same mesh, same state, v3 textures + b8 added.
static void river3_surface_draw(ID3D11DeviceContext* ctx, CsDrawFn issue, void* fn, UINT a, UINT b, INT c, int model)
{
    ID3D11PixelShader* oPs = NULL;
    ID3D11ShaderResourceView* oSrv[7] = { NULL, NULL, NULL, NULL, NULL, NULL, NULL };
    ID3D11ShaderResourceView* oSky[2] = { NULL, NULL };
    ID3D11Buffer* oCb8 = NULL;
    ctx->PSGetShader(&oPs, NULL, NULL);
    ctx->PSGetShaderResources(16, 7, oSrv);
    ctx->PSGetConstantBuffers(8, 1, &oCb8);
    const int rip = river3_ripples_on();
    ID3D11ShaderResourceView* srv[7] = { g_r3Flow.s, g_r3Bed.s, g_r3Geom.s, g_r3Foam[g_r3FoamCur].s, g_r3Surf.s,
        rip ? g_r3RipStateN.s : NULL, rip ? g_r3RipState.s : NULL };                                                     // t21 / t22 fine ripples, near / far
    ID3D11Buffer* oldSunCb = NULL;
    int look = river3_look_ready(ctx, model);
    int chain = look || river3_chain_ready(ctx, model);   // our look reflects through the chain too (its sky map below)
    const int raysOnly = chain && !look && river3_rays_only();   // ADR-0071 am. 4: the chain with the add-on's rays only
    if (raysOnly)
    {
        // no sky map: the chain's sky is Fox's picture, as in Fox's look
        ctx->PSGetShaderResources(27, 2, oSky);
        ID3D11ShaderResourceView* none[2] = { NULL, NULL };
        ctx->PSSetShaderResources(27, 2, none);
        static int raysLogged = 0;
        if (!raysLogged)
        {
            raysLogged = 1;
            log_core("mgsvcs_core: river drawn with the lighting add-on's reflection rays (Fox's look, ADR-0071 am. 4)");
        }
    }
    else if (chain)
    {
        // the real sky for the chain: the sky pixels of this draw's own scene copy (t3; Fox drew its sky before the river) folded
        // into the sky map, once a frame (the sea does the same from its copy where both are in view)
        ID3D11ShaderResourceView* frame = NULL;
        ctx->PSGetShaderResources(3, 1, &frame);
        ID3D11Device* dev = NULL;
        ctx->GetDevice(&dev);
        if (dev != NULL && frame != NULL)
        {
            water_sky_pano(ctx, dev, frame, 1);
        }
        gi_release((IUnknown**)&dev);
        gi_release((IUnknown**)&frame);
        ctx->PSGetShaderResources(27, 2, oSky);
        ID3D11ShaderResourceView* sky[2] = { g_waterSkyPanoValid ? g_waterSkyPanoSrv[g_waterSkyPanoCur] : NULL,
            g_waterSkyPanoValid ? g_waterSkyRowsSrv : NULL };
        ctx->PSSetShaderResources(27, 2, sky);   // t27, t28 (river3_surface_ps.hlsl)
        if (!g_river3ChainLogged)
        {
            g_river3ChainLogged = 1;
            char line[160];
            _snprintf_s(line, sizeof(line), _TRUNCATE, "mgsvcs_core: river drawn through the reflection chain (real sky %.2f, occlusion %s, sky map %s)",
                g_river3RealSky, g_river3ReflOcclusion ? "on" : "off", g_waterSkyPanoValid ? "filled" : "empty");
            log_core(line);
        }
    }
    if (look && !g_river3LookLogged)
    {
        g_river3LookLogged = 1;
        char line[160];
        _snprintf_s(line, sizeof(line), _TRUNCATE, "mgsvcs_core: river drawn with our look (roughness %.3f, ripples in the reflection %.2f, "
            "Fox's small waves %.2f, map %d)", g_river3LookRough, g_river3LookRipRefl, g_river3LookFoxWaves, g_river3Region);
        log_core(line);
    }
    g_origPSSet(ctx, look ? g_river3LookPs[model ? 1 : 0] :
        (chain ? g_river3ChainPs[model ? 1 : 0] : (model ? g_river3ModelPs : g_river3SurfacePs)), NULL, 0);
    ctx->PSSetShaderResources(16, 7, srv);
    // ADR-0056 V1 (2026-10-22): the one sun-visibility answer at b11 / t31, so the water lies in the same terrain shadow as its
    // banks (river3_surface_ps.hlsl; every variant reads it, zeros = off)
    ID3D11Buffer* svOldCb = NULL;
    ID3D11ShaderResourceView* svOldSrv = NULL;
    sunvis_bind_at(ctx, 11, 31, &svOldCb, &svOldSrv);
    // water rays (amendment 35): the chain variants read the ray results (t29, t30, b10) and leave their surface for the next ray
    // pass (u6; this draw is the main view)
    WaterRtBind rtb = {};
    ID3D11UnorderedAccessView* rtU = chain ? rt_water_origin_uav() : NULL;
    ID3D11UnorderedAccessView* oRtU = NULL;
    const UINT keepCount = (UINT)-1;
    if (chain)
    {
        water_rt_bind(ctx, &rtb, rtU != NULL);
        if (rtU != NULL)
        {
            ctx->OMGetRenderTargetsAndUnorderedAccessViews(0, NULL, NULL, 6, 1, &oRtU);
            ctx->OMSetRenderTargetsAndUnorderedAccessViews(D3D11_KEEP_RENDER_TARGETS_AND_DEPTH_STENCIL, NULL, NULL, 6, 1, &rtU, &keepCount);
        }
    }
    ID3D11ShaderResourceView* oRaft[3] = { NULL, NULL, NULL };
    ID3D11ShaderResourceView* oMud = NULL;
    const int mudDraw = river3_mud_on();
    if (mudDraw)
    {
        ctx->PSGetShaderResources(26, 1, &oMud);
        ctx->PSSetShaderResources(26, 1, &g_r3Mud[g_r3MudCur].s);   // t26: the mud (amendment 34)
        if (!g_r3MudDrawLogged)
        {
            g_r3MudDrawLogged = 1;
            log_core("mgsvcs_core: river drawn with mud stirred up from the bed");
        }
    }
    const int rafts = river3_rafts_on();
    if (rafts)
    {
        river3_rafts_bind_ps(ctx, oRaft);   // t23-t25: the travelling foam (amendment 33)
        if (!g_r3RaftDrawLogged)
        {
            g_r3RaftDrawLogged = 1;
            log_core("mgsvcs_core: river drawn with travelling foam (bubble rafts)");
        }
    }
    ctx->PSSetConstantBuffers(8, 1, &g_river3Cb);
    if (g_r3CostPhase == 1)
    {
        ID3D11ShaderResourceView* noVx[2] = { NULL, NULL };
        ctx->PSSetShaderResources(40, 2, noVx);   // cost test: no voxel reflections
    }
    ID3D11Buffer* sunCb = NULL;
    if (g_river3SoftShadow && g_r3CostPhase != 4)
    {
        sunCb = water_sun_cb_bind(ctx, &oldSunCb);   // b9: the sun pass's shadow settings (water_shadow.hlsli)
    }
    else
    {
        ctx->PSGetConstantBuffers(9, 1, &oldSunCb);   // nothing at b9 = Fox's one tap
        ctx->PSSetConstantBuffers(9, 1, &sunCb);
    }
    river3_prof_begin(ctx, 1);
    issue(ctx, fn, a, b, c);
    river3_prof_end(ctx);
    water_sun_cb_restore(ctx, sunCb, oldSunCb);
    g_origPSSet(ctx, oPs, NULL, 0);
    ctx->PSSetShaderResources(16, 7, oSrv);
    if (rafts)
    {
        river3_rafts_unbind_ps(ctx, oRaft);
    }
    if (mudDraw)
    {
        ctx->PSSetShaderResources(26, 1, &oMud);
        gi_release((IUnknown**)&oMud);
    }
    if (chain)
    {
        if (rtU != NULL)
        {
            ctx->OMSetRenderTargetsAndUnorderedAccessViews(D3D11_KEEP_RENDER_TARGETS_AND_DEPTH_STENCIL, NULL, NULL, 6, 1, &oRtU, &keepCount);
            gi_release((IUnknown**)&oRtU);
        }
        water_rt_unbind(ctx, &rtb);
    }
    ctx->PSSetConstantBuffers(8, 1, &oCb8);
    sunvis_unbind_at(ctx, 11, 31, &svOldCb, &svOldSrv);
    if (chain)
    {
        ctx->PSSetShaderResources(27, 2, oSky);
    }
    gi_release((IUnknown**)&oPs);
    gi_release((IUnknown**)&oCb8);
    for (int i = 0; i < 7; ++i)
    {
        gi_release((IUnknown**)&oSrv[i]);
    }
    gi_release((IUnknown**)&oSky[0]);
    gi_release((IUnknown**)&oSky[1]);
}

// At one of Fox's own Liquid2Final draws (PS 8b4c, hidden or not): keep its liquid atlas and cubemap and copy its material / object
// constants (PS and VS), so our river drops can be drawn with Fox's own shader and look. Refreshed every 2 s at most (Fox draws
// liquid particles of several emitters; the look stays steady between refreshes).
static void river3_capture_fox_spray(ID3D11DeviceContext* ctx)
{
    if (!g_river3SprayFoxLook || g_r3SprayFoxVs == NULL)
    {
        return;
    }
    double now = water_now();
    if (g_r3FoxSprayTex[0] != NULL && (now - g_r3FoxSprayT) < 2.0)
    {
        return;
    }
    ID3D11ShaderResourceView* tex[3] = { NULL, NULL, NULL };
    ctx->PSGetShaderResources(0, 3, tex);
    ID3D11Buffer* src[4] = { NULL, NULL, NULL, NULL };
    ctx->PSGetConstantBuffers(4, 1, &src[0]);
    ctx->PSGetConstantBuffers(5, 1, &src[1]);
    ctx->VSGetConstantBuffers(4, 1, &src[2]);
    ctx->VSGetConstantBuffers(5, 1, &src[3]);
    int ok = tex[0] != NULL && tex[2] != NULL;
    ID3D11Device* dev = NULL;
    ctx->GetDevice(&dev);
    for (int i = 0; i < 4 && ok; ++i)
    {
        if (src[i] == NULL || dev == NULL)
        {
            ok = 0;
            break;
        }
        D3D11_BUFFER_DESC sd = {};
        src[i]->GetDesc(&sd);
        D3D11_BUFFER_DESC dd = {};
        if (g_r3FoxSprayCb[i] != NULL)
        {
            g_r3FoxSprayCb[i]->GetDesc(&dd);
        }
        if (g_r3FoxSprayCb[i] == NULL || dd.ByteWidth != sd.ByteWidth)
        {
            gi_release((IUnknown**)&g_r3FoxSprayCb[i]);
            D3D11_BUFFER_DESC nd = {};
            nd.ByteWidth = sd.ByteWidth;
            nd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
            if (FAILED(dev->CreateBuffer(&nd, NULL, &g_r3FoxSprayCb[i])))
            {
                g_r3FoxSprayCb[i] = NULL;
                ok = 0;
                break;
            }
        }
        ctx->CopyResource(g_r3FoxSprayCb[i], src[i]);
    }
    if (ok)
    {
        for (int k = 0; k < 2; ++k)
        {
            ID3D11ShaderResourceView* t = tex[k == 0 ? 0 : 2];
            if (g_r3FoxSprayTex[k] != t)
            {
                gi_release((IUnknown**)&g_r3FoxSprayTex[k]);
                g_r3FoxSprayTex[k] = t;
                t->AddRef();
            }
        }
        if (g_r3FoxSprayT < 0.0)
        {
            log_core("mgsvcs_core: river v3 took Fox's liquid particle look (atlas, cubemap, constants): river drops drawn with it");
        }
        g_r3FoxSprayT = now;
    }
    for (int i = 0; i < 3; ++i)
    {
        gi_release((IUnknown**)&tex[i]);
    }
    for (int i = 0; i < 4; ++i)
    {
        gi_release((IUnknown**)&src[i]);
    }
    gi_release((IUnknown**)&dev);
}

static int river3_fox_spray_ready(void)
{
    return g_river3SprayFoxLook && g_r3SprayFoxVs != NULL && g_r3SprayMistVs != NULL && g_waterFoxSplashPs[0] != NULL &&
        g_r3FoxSprayTex[0] != NULL && g_r3FoxSprayTex[1] != NULL && g_r3FoxSprayCb[0] != NULL && g_r3FoxSprayCb[3] != NULL;
}

// Our drops through Fox's Liquid2Final pixel shader: its atlas (t0), the scene copy the river draw has (its t3, Fox's "screen
// texture" t1), its cubemap (t2) and its PS / VS material and object constants (b4 / b5); the river draw state gives the rest
// (scene, light, system constants, fog t12, depth t13, shadow map t14, samplers).
static void river3_spray_draw_fox(ID3D11DeviceContext* ctx, DrawFn rawDraw)
{
    ID3D11ShaderResourceView* oPsT[3] = { NULL, NULL, NULL };
    ID3D11Buffer* oPsB[2] = { NULL, NULL };
    ID3D11Buffer* oVsB[2] = { NULL, NULL };
    ID3D11ShaderResourceView* sceneCopy = NULL;
    ctx->PSGetShaderResources(0, 3, oPsT);
    ctx->PSGetShaderResources(3, 1, &sceneCopy);
    ctx->PSGetConstantBuffers(4, 2, oPsB);
    ctx->VSGetConstantBuffers(4, 2, oVsB);
    ID3D11ShaderResourceView* t[3] = { g_r3FoxSprayTex[0], sceneCopy, g_r3FoxSprayTex[1] };
    ctx->PSSetShaderResources(0, 3, t);
    ctx->PSSetConstantBuffers(4, 2, &g_r3FoxSprayCb[0]);
    ctx->VSSetConstantBuffers(4, 2, &g_r3FoxSprayCb[2]);
    water_spray_draw_vsps(ctx, rawDraw, g_r3SprayFoxVs, g_waterFoxSplashPs[0]);
    ctx->PSSetShaderResources(0, 3, oPsT);
    ctx->PSSetConstantBuffers(4, 2, oPsB);
    ctx->VSSetConstantBuffers(4, 2, oVsB);
    for (int i = 0; i < 3; ++i)
    {
        gi_release((IUnknown**)&oPsT[i]);
    }
    for (int i = 0; i < 2; ++i)
    {
        gi_release((IUnknown**)&oPsB[i]);
        gi_release((IUnknown**)&oVsB[i]);
    }
    gi_release((IUnknown**)&sceneCopy);
}

// River spray is drawn once a frame, in Fox's river draw state (its sun, sky, fog, shadow map, depth), after the last main-view
// river piece: drawn earlier, the pieces after it would paint over the drops. The count of pieces is last frame's.
static void river3_spray_after_piece(ID3D11DeviceContext* ctx)
{
    g_r3SprayPieces++;
    if (g_r3SprayPieces != g_r3SprayPiecesLast || !river3_spray_on() || (water_now() - g_r3SprayT) > 1.0)
    {
        return;
    }
    DrawFn rawDraw = reinterpret_cast<DrawFn>(find_vtable_orig(g_drawOrig, ctx));
    if (river3_fox_spray_ready())
    {
        river3_spray_draw_fox(ctx, rawDraw);                                // the drops: Fox's own liquid look
        water_spray_draw_vsps(ctx, rawDraw, g_r3SprayMistVs, g_r3SprayPs);  // the mist: ours
    }
    else
    {
        water_spray_draw_ps(ctx, rawDraw, g_r3SprayPs);
    }
}

// Second pass over Fox's river surface with our pixel shader (river3_overlay_ps.hlsl): the debug views of the solution, or the
// foam look when the surface shader is off. The same mesh, drawn untessellated after Fox's own draw (blend and depth state are
// Fox's: premultiplied, depth tested, no depth write). The caller has already restored the hull / domain stage.
static void river3_overlay_draw(ID3D11DeviceContext* ctx, CsDrawFn issue, void* fn, UINT a, UINT b, INT c)
{
    // the foam / streak look: drawn by the surface shader when that is active, otherwise by this second pass
    int look = g_river3Debug == 0 && g_river3Foam > 0.0f && g_r3FoamCs != NULL && !river3_surface_active();
    if ((g_river3Debug <= 0 && !look) || g_river3OverlayPs == NULL || !river3_surface_ready() || g_origPSSet == NULL)
    {
        return;
    }
    ID3D11PixelShader* oPs = NULL;
    ID3D11ShaderResourceView* oSrv[4] = { NULL, NULL, NULL, NULL };
    ID3D11Buffer* oCb8 = NULL;
    ctx->PSGetShader(&oPs, NULL, NULL);
    ctx->PSGetShaderResources(16, 4, oSrv);
    ctx->PSGetConstantBuffers(8, 1, &oCb8);
    ID3D11ShaderResourceView* srv[4] = { g_r3Flow.s, g_r3Bed.s, g_r3Geom.s, g_r3Foam[g_r3FoamCur].s };
    g_origPSSet(ctx, g_river3OverlayPs, NULL, 0);
    ctx->PSSetShaderResources(16, 4, srv);
    ctx->PSSetConstantBuffers(8, 1, &g_river3Cb);
    issue(ctx, fn, a, b, c);
    g_origPSSet(ctx, oPs, NULL, 0);
    ctx->PSSetShaderResources(16, 4, oSrv);
    ctx->PSSetConstantBuffers(8, 1, &oCb8);
    gi_release((IUnknown**)&oPs);
    gi_release((IUnknown**)&oCb8);
    for (int i = 0; i < 4; ++i)
    {
        gi_release((IUnknown**)&oSrv[i]);
    }
}

// Records Fox's river material state (scroll offsets, scales, a stamp) for the scroll filter: ONE compute thread, dispatched at a
// river draw while Fox's cPSMaterial is still bound at PS b4 (the flow pass used to write it from every pixel).
static void river3_record_scroll(ID3D11DeviceContext* ctx, int model)
{
    ID3D11ComputeShader* rec = model ? g_r3ScrollRecModelCs : g_r3ScrollRecCs;
    if (rec == NULL || river3_scroll_uav() == NULL)
    {
        return;
    }
    ID3D11Buffer* mat = NULL;
    ctx->PSGetConstantBuffers(4, 1, &mat);
    if (mat == NULL)
    {
        return;
    }
    ID3D11ComputeShader* oCs = NULL;
    ID3D11Buffer* oCb4 = NULL;
    ID3D11Buffer* oCb8 = NULL;
    ID3D11UnorderedAccessView* oUav = NULL;
    ctx->CSGetShader(&oCs, NULL, NULL);
    ctx->CSGetConstantBuffers(4, 1, &oCb4);
    ctx->CSGetConstantBuffers(8, 1, &oCb8);
    ctx->CSGetUnorderedAccessViews(0, 1, &oUav);
    ID3D11UnorderedAccessView* su = river3_scroll_uav();
    ctx->CSSetShader(rec, NULL, 0);
    ctx->CSSetConstantBuffers(4, 1, &mat);
    ctx->CSSetConstantBuffers(8, 1, &g_river3Cb);
    ctx->CSSetUnorderedAccessViews(0, 1, &su, NULL);
    ctx->Dispatch(1, 1, 1);
    ctx->CSSetShader(oCs, NULL, 0);
    ctx->CSSetConstantBuffers(4, 1, &oCb4);
    ctx->CSSetConstantBuffers(8, 1, &oCb8);
    ctx->CSSetUnorderedAccessViews(0, 1, &oUav, NULL);
    gi_release((IUnknown**)&mat);
    gi_release((IUnknown**)&oCs);
    gi_release((IUnknown**)&oCb4);
    gi_release((IUnknown**)&oCb8);
    gi_release((IUnknown**)&oUav);
}

// Constants for the domain shader / flow pass between frames (same buffer, flags current).
static void river3_refresh_cb(ID3D11DeviceContext* ctx)
{
    if (!g_river3Ready)
    {
        return;
    }
    float c[R3_CB_FLOATS];
    river3_fill_constants(c, 0, 0);
    ctx->UpdateSubresource(g_river3Cb, 0, NULL, c, 0, 0);
}

// Reads the log counters and the scroll history copied by river3_frame (immediate context only, > 0.5 s later so
// the GPU is done); called from water_try_dump_after_execute.
static void river3_poll(ID3D11DeviceContext* ctx)
{
    river3_prof_poll(ctx);
    river3_cost_advance(GetTickCount());
    if (g_river3DiagPending == 0 || ctx == NULL || ctx->GetType() != D3D11_DEVICE_CONTEXT_IMMEDIATE ||
        (water_now() - g_river3DiagT) < 0.5)
    {
        return;
    }
    if (InterlockedCompareExchange(&g_river3DiagPending, 2, 1) != 1)
    {
        return;
    }
    D3D11_MAPPED_SUBRESOURCE m = {};
    char line[400];
    if (SUCCEEDED(ctx->Map(g_r3CentreStage, 0, D3D11_MAP_READ, 0, &m)))
    {
        const int* v = (const int*)m.pData;
        double tested = v[8] > 0 ? (double)v[8] : 1.0;
        sprintf_s(line, sizeof(line), "mgsvcs_core: river v3 (5 s): %ld frames; terrain check %d depth px: %.1f %% within 10 cm, %.1f %% within 50 cm "
            "(expect >= 80 / 90); cells: river %d, water %d, obstacle %d, bank %d; depth px: props %d, terrain %d",
            g_river3Frames5s, v[8], 100.0 * v[9] / tested, 100.0 * v[10] / tested, v[16], v[13], v[14], v[15], v[11], v[12]);
        log_core(line);
        // why rocks are (not) found: depth pixels over the river, those standing out of the terrain, and their height above the river
        // surface (a rock counts only below river3_obstacle_top above it: a wrong surface height would reject every rock)
        sprintf_s(line, sizeof(line), "mgsvcs_core: river v3 obstacle test (5 s): %d depth px over the river; %d stand > %.2f m out of the terrain, "
            "by height above the river surface: <-0.5 m %d, -0.5..0 %d, 0..0.3 %d, 0.3..0.6 %d, 0.6..0.9 %d, 0.9..1.5 %d, 1.5..3 %d, 3..6 %d, "
            "6..12 %d, >12 %d; rejected as higher than %.2f m: %d",
            v[18], v[20] + v[21] + v[22] + v[23] + v[24] + v[25] + v[26] + v[27] + v[28] + v[29], g_river3ObsMin, v[20], v[21], v[22], v[23],
            v[24], v[25], v[26], v[27], v[28], v[29], g_river3ObsTop, v[17]);
        log_core(line);
        // river hits / rain (amendment 21)
        _snprintf_s(line, sizeof(line), _TRUNCATE, "mgsvcs_core: river v3 hits (5 s): %ld splash draws marked, %d wave cells and %d ripple cells hit; "
            "rain level %.2f (raindrops %s)", g_r3HitDraws5s, v[62], v[63], g_river3RainLevel, g_river3RainRipples > 0.0f ? "on" : "off");
        log_core(line);
        g_r3HitDraws5s = 0;
        // plants (amendment 20): depth pixels Fox's G-buffer marks as grass / foliage (material 43); soft = not rocks, no ripples
        _snprintf_s(line, sizeof(line), _TRUNCATE, "mgsvcs_core: river v3 plants (5 s): %d plant px over the river, %d standing in the water (soft plants %s)",
            v[30], v[31], (g_river3SoftPlants && g_sunMatSrv[0] != NULL) ? "on" : (g_river3SoftPlants ? "on, but no G-buffer material yet" : "off"));
        log_core(line);
        {
            // how far the visible river bed is from Fox's terrain heightmap (depth pixels under the river surface, 10 cm bins from -1.5 m)
            int total = 0;
            for (int k = 0; k < 30; ++k)
            {
                total += v[32 + k];
            }
            if (total > 50)
            {
                int acc = 0, p10 = -1, p50 = -1, p90 = -1;
                for (int k = 0; k < 30; ++k)
                {
                    acc += v[32 + k];
                    if (p10 < 0 && acc * 10 >= total) p10 = k;
                    if (p50 < 0 && acc * 2 >= total) p50 = k;
                    if (p90 < 0 && acc * 10 >= total * 9) p90 = k;
                }
                sprintf_s(line, sizeof(line), "mgsvcs_core: river v3 bed vs heightmap: %d depth px under the river surface, median %+.2f m (p10 %+.2f, p90 %+.2f); "
                    "0 = the map is exact there", total, (p50 - 15 + 0.5) * 0.1, (p10 - 15 + 0.5) * 0.1, (p90 - 15 + 0.5) * 0.1);
                log_core(line);
            }
        }
        if (g_river3Profile && g_r3ProfCnt[0] > 0)
        {
            double f = (double)g_r3ProfCnt[0];
            sprintf_s(line, sizeof(line), "mgsvcs_core: river v3 gpu (5 s, ms per frame): compute %.3f, surface draws %.3f (%.1f draws), flow-map draws %.3f (%.1f draws), "
                "frames timed %ld", g_r3ProfSum[0] / f, g_r3ProfSum[1] / f, g_r3ProfCnt[1] / f, g_r3ProfSum[2] / f, g_r3ProfCnt[2] / f, g_r3ProfCnt[0]);
            log_core(line);
        }
        for (int k = 0; k < 3; ++k)   // the river's slots; the ocean's (3..6) are reported by the ocean's own 5 s log line
        {
            g_r3ProfSum[k] = 0.0;
            g_r3ProfCnt[k] = 0;
        }
        g_river3Frames5s = 0;
        ctx->Unmap(g_r3CentreStage, 0);
    }
    if (g_r3ObjStage != NULL && SUCCEEDED(ctx->Map(g_r3ObjStage, 0, D3D11_MAP_READ, 0, &m)))
    {
        // Fox's terrain constants of the map being played: localParam[1] = (map size x, height scale, map size z), [2] = offsets
        const float* f = (const float*)m.pData;
        static float lastScale = -1.0f;
        {
            // which map (region looks, amendment 22): Fox's terrain height scale is 566.6 m in Afghanistan, 266.3 m in Africa
            float hs = f[10 * 4 + 1];
            g_river3Region = (hs > 400.0f && hs < 700.0f) ? 1 : ((hs > 150.0f && hs < 400.0f) ? 2 : g_river3Region);
        }
        if (f[10 * 4 + 1] != lastScale)
        {
            lastScale = f[10 * 4 + 1];
            sprintf_s(line, sizeof(line), "mgsvcs_core: river v3 terrain map: size %.0f x %.0f m, height scale %.3f m, offset %.3f m (Africa capture: 8192, 266.263, -32.023)",
                f[10 * 4 + 0], f[10 * 4 + 2], f[10 * 4 + 1], f[11 * 4 + 1]);
            log_core(line);
            _snprintf_s(line, sizeof(line), _TRUNCATE, "mgsvcs_core: river v3 region: %s (region look %s)",
                g_river3Region == 1 ? "Afghanistan" : (g_river3Region == 2 ? "Africa" : "unknown"), g_river3RegionLook ? "on" : "off");
            log_core(line);
        }
        ctx->Unmap(g_r3ObjStage, 0);
    }
    if (SUCCEEDED(ctx->Map(g_r3ScrollStage, 0, D3D11_MAP_READ, 0, &m)))
    {
        const unsigned* u = (const unsigned*)m.pData;
        for (int s = 0; s < 64; ++s)
        {
            const unsigned* r = u + s * R3_SCROLL_SLOT;
            if (r[19] == 0)
            {
                continue;
            }
            float f[8];
            memcpy(f, r + 12, 6 * sizeof(float));
            memcpy(f + 6, r + 26, 2 * sizeof(float));
            sprintf_s(line, sizeof(line), "mgsvcs_core: river v3 scroll slot %d: filtered uv velocity layer0 (%.5f, %.5f) layer1 (%.5f, %.5f) per s, "
                "uv scales (%.3f, %.3f), %u observations, last raw layer0 (%.5f, %.5f) (tick noise), %u pixel hits", s, f[0], f[1], f[2], f[3],
                f[4], f[5], r[18], f[6], f[7], r[19]);
            log_core(line);
        }
        ctx->Unmap(g_r3ScrollStage, 0);
    }
    if (g_r3FlowMapStage != NULL && SUCCEEDED(ctx->Map(g_r3FlowMapStage, 0, D3D11_MAP_READ, 0, &m)))
    {
        // world flow in the river map (what the solver, the caustics and the v2 field read): speed statistics
        static float sp[256 * 256];
        int n = 0, still = 0;
        double sx = 0.0, sz = 0.0, sum = 0.0;
        float mx = 0.0f;
        for (int y = 0; y < 256; ++y)
        {
            const float* row = (const float*)((const char*)m.pData + (size_t)y * m.RowPitch);
            for (int x = 0; x < 256; ++x)
            {
                const float* t = row + x * 4;
                if (t[2] == 0.0f)
                {
                    continue;
                }
                float v = sqrtf(t[0] * t[0] + t[1] * t[1]);
                sp[n++] = v;
                sx += t[0];
                sz += t[1];
                sum += v;
                still += v < 0.02f;
                mx = v > mx ? v : mx;
            }
        }
        ctx->Unmap(g_r3FlowMapStage, 0);
        if (n > 0)
        {
            // p50 / p95 by partial selection: a histogram is enough for a log line
            int hist[64] = {};
            for (int i = 0; i < n; ++i)
            {
                int bin = (int)(sp[i] / 0.05f);
                hist[bin > 63 ? 63 : bin]++;
            }
            int acc = 0;
            float p50 = 0.0f, p95 = 0.0f;
            for (int bin = 0; bin < 64; ++bin)
            {
                acc += hist[bin];
                if (p50 == 0.0f && acc * 2 >= n) p50 = (bin + 1) * 0.05f;
                if (p95 == 0.0f && acc * 20 >= n * 19) p95 = (bin + 1) * 0.05f;
            }
            sprintf_s(line, sizeof(line), "mgsvcs_core: river v3 flow map: %d river texels, speed mean %.3f m/s (p50 <= %.2f, p95 <= %.2f, max %.2f), "
                "%d%% nearly still, mean direction (%.3f, %.3f) m/s", n, sum / n, p50, p95, mx, still * 100 / n, sx / n, sz / n);
            log_core(line);
        }
    }
    InterlockedExchange(&g_river3DiagPending, 0);
}

// [water] river3_* keys (called first from water_ini_line: "enable" etc. would otherwise be matched by the older keys).
static int river3_ini_line(const char* line, const char* val)
{
    if (strstr(line, "river3_") == NULL)
    {
        return 0;
    }
    if (strstr(line, "river3_enable")) g_river3 = atoi(val) != 0;
    else if (strstr(line, "river3_iterations")) { int n = atoi(val); g_river3Iter = n < 1 ? 1 : (n > 64 ? 64 : n); }
    else if (strstr(line, "river3_omega")) g_river3Omega = water_clampf(val, 1.0f, 1.95f);
    else if (strstr(line, "river3_leak")) g_river3Kappa = water_clampf(val, 0.0005f, 0.1f);
    else if (strstr(line, "river3_min_depth")) g_river3MinDepth = water_clampf(val, 0.03f, 0.5f);
    else if (strstr(line, "river3_obstacle_min")) g_river3ObsMin = water_clampf(val, 0.1f, 2.0f);
    else if (strstr(line, "river3_obstacle_top")) g_river3ObsTop = water_clampf(val, 0.5f, 6.0f);
    else if (strstr(line, "river3_bernoulli")) g_river3Bern = water_clampf(val, 0.0f, 20.0f);
    else if (strstr(line, "river3_bank_taper")) g_river3Bank = water_clampf(val, 0.0f, 1.0f);
    else if (strstr(line, "river3_wake")) g_river3Wake = water_clampf(val, 0.0f, 1.0f);
    else if (strstr(line, "river3_speed_cap")) g_river3Cap = water_clampf(val, 0.5f, 10.0f);
    else if (strstr(line, "river3_persistence")) g_river3Persist = water_clampf(val, 60.0f, 100000.0f);
    else if (strstr(line, "river3_chop")) g_river3Chop = water_clampf(val, 0.0f, 0.6f);
    else if (strstr(line, "river3_displacement")) g_river3Disp = water_clampf(val, 0.0f, 3.0f);
    else if (strstr(line, "river3_flow_speed")) g_river3Speed = water_clampf(val, 0.0f, 4.0f);
    else if (strstr(line, "river3_flow_layer")) { int n = atoi(val); g_river3Layer = n < 0 ? 0 : (n > 2 ? 2 : n); }
    else if (strstr(line, "river3_scroll")) g_river3Scroll = atoi(val) != 0;
    else if (strstr(line, "river3_flow_smooth")) g_river3Smooth = water_clampf(val, 0.1f, 10.0f);
    else if (strstr(line, "river3_mud_settle")) g_river3MudSettle = water_clampf(val, 5.0f, 120.0f);
    else if (strstr(line, "river3_mud")) g_river3Mud = water_clampf(val, 0.0f, 3.0f);
    else if (strstr(line, "river3_foam_rafts")) g_river3Rafts = water_clampf(val, 0.0f, 3.0f);
    else if (strstr(line, "river3_foam_life")) g_river3RaftLife = water_clampf(val, 3.0f, 120.0f);
    else if (strstr(line, "river3_foam_size")) g_river3RaftSize = water_clampf(val, 0.3f, 3.0f);
    else if (strstr(line, "river3_foam_decay")) g_river3FoamDecay = water_clampf(val, 0.3f, 8.0f);
    else if (strstr(line, "river3_foam_source")) g_river3FoamSource = water_clampf(val, 0.0f, 4.0f);
    else if (strstr(line, "river3_foam_shore")) g_river3FoamShore = water_clampf(val, 0.0f, 1.0f);
    else if (strstr(line, "river3_foam")) g_river3Foam = water_clampf(val, 0.0f, 1.0f);
    else if (strstr(line, "river3_streaks")) g_river3Streaks = water_clampf(val, 0.0f, 1.0f);
    else if (strstr(line, "river3_profile")) g_river3Profile = atoi(val) != 0;
    else if (strstr(line, "river3_whitewater")) g_river3FoxWhitewater = atoi(val) != 0;
    else if (strstr(line, "river3_reflect_chain")) g_river3Chain = atoi(val) != 0;
    else if (strstr(line, "river3_ray_reflections")) g_river3Rays = atoi(val) != 0;
    else if (strstr(line, "river3_look_roughness")) g_river3LookRough = water_clampf(val, 0.01f, 0.4f);
    else if (strstr(line, "river3_look_ripple_reflect")) g_river3LookRipRefl = water_clampf(val, 0.0f, 1.0f);
    else if (strstr(line, "river3_look_fox_waves")) g_river3LookFoxWaves = water_clampf(val, 0.0f, 2.0f);
    else if (strstr(line, "river3_look_debug")) { int n = atoi(val); g_river3LookDebug = n < 0 ? 0 : (n > 4 ? 4 : n); }
    else if (strstr(line, "river3_look")) g_river3Look = atoi(val) != 0;
    else if (strstr(line, "river3_reflect_occlusion")) g_river3ReflOcclusion = atoi(val) != 0;
    else if (strstr(line, "river3_real_sky")) g_river3RealSky = water_clampf(val, 0.0f, 1.0f);
    else if (strstr(line, "river3_reflections")) g_river3Reflect = water_clampf(val, 0.0f, 1.0f);
    else if (strstr(line, "river3_reflect_sky")) g_river3SkyRefl = water_clampf(val, 0.0f, 1.0f);
    else if (strstr(line, "river3_hide_fox_spray")) g_river3HideFoxSpray = atoi(val) != 0;
    else if (strstr(line, "river3_spray_fox_look")) g_river3SprayFoxLook = atoi(val) != 0;
    else if (strstr(line, "river3_spray")) g_river3Spray = water_clampf(val, 0.0f, 3.0f);
    else if (strstr(line, "river3_ripples")) g_river3Ripples = water_clampf(val, 0.0f, 4.0f);
    else if (strstr(line, "river3_fine_ripples")) g_river3FineRipples = water_clampf(val, 0.0f, 16.0f);
    else if (strstr(line, "river3_fine_source")) g_river3FineSource = water_clampf(val, 0.0f, 4.0f);
    else if (strstr(line, "river3_ripple_damping")) g_river3RippleDamp = water_clampf(val, 0.0f, 1.0e-3f);
    else if (strstr(line, "river3_splash_drops")) g_river3Splash = water_clampf(val, 0.0f, 4.0f);
    else if (strstr(line, "river3_surface")) g_river3Surface = atoi(val) != 0;
    else if (strstr(line, "river3_flow_follow")) g_river3FlowFollow = water_clampf(val, 0.0f, 1.0f);
    else if (strstr(line, "river3_slope")) g_river3Slope = water_clampf(val, 0.0f, 12.0f);
    else if (strstr(line, "river3_wave_source")) g_river3WaveSource = water_clampf(val, 0.0f, 0.6f);
    else if (strstr(line, "river3_wave_damp")) g_river3WaveDamp = water_clampf(val, 0.3f, 4.0f);
    else if (strstr(line, "river3_swirl_dip")) g_river3SwirlDip = water_clampf(val, 0.0f, 4.0f);
    else if (strstr(line, "river3_swirl_friction")) g_river3SwirlFriction = water_clampf(val, 2.0f, 120.0f);
    else if (strstr(line, "river3_swirl")) g_river3Swirl = water_clampf(val, 0.0f, 3.0f);
    else if (strstr(line, "river3_wet")) g_river3Wet = water_clampf(val, 0.0f, 2.0f);
    else if (strstr(line, "river3_v_wake_speed")) g_river3VWakeSpeed = water_clampf(val, 0.1f, 1.5f);
    else if (strstr(line, "river3_v_wakes")) g_river3VWake = water_clampf(val, 0.0f, 16.0f);
    else if (strstr(line, "river3_region_look")) g_river3RegionLook = atoi(val) != 0;
    else if (strstr(line, "river3_region_afghanistan")) g_river3RegionStrength[1] = water_clampf(val, 0.0f, 2.0f);
    else if (strstr(line, "river3_region_africa")) g_river3RegionStrength[2] = water_clampf(val, 0.0f, 2.0f);
    else if (strstr(line, "river3_bullet_hits")) g_river3BulletHits = atoi(val) != 0;
    else if (strstr(line, "river3_rain_ripples")) g_river3RainRipples = water_clampf(val, 0.0f, 4.0f);
    else if (strstr(line, "river3_rain_sim")) g_river3RainSim = atoi(val) != 0;
    else if (strstr(line, "river3_soft_plants")) g_river3SoftPlants = atoi(val) != 0;
    else if (strstr(line, "river3_plant_foam")) g_river3PlantFoam = water_clampf(val, 0.0f, 1.0f);
    else if (strstr(line, "river3_model_rivers")) g_waterRiverModels = atoi(val) != 0;
    else if (strstr(line, "river3_soft_shadow")) g_river3SoftShadow = atoi(val) != 0;
    else if (strstr(line, "river3_standing_waves")) g_river3Standing = water_clampf(val, 0.0f, 6.0f);
    else if (strstr(line, "river3_flow_stretch")) g_river3FlowStretch = water_clampf(val, 0.0f, 3.0f);
    else if (strstr(line, "river3_flow_phase")) g_river3FlowPhase = water_clampf(val, 0.0f, 1.0f);
    else if (strstr(line, "river3_flow_jump")) g_river3FlowJump = atoi(val) != 0;
    else if (strstr(line, "river3_debug")) { int n = atoi(val); g_river3Debug = n < 0 ? 0 : (n > 12 ? 12 : n); }   // 1-6 and 12 views, 7-11 developer tests
    return 1;
}

// ---- water presets (water review 2026-10-11, step 2). The heavy, optional parts in one switch: Performance turns off the ocean's
// screen-space reflections, the sun glitter (17 facet evaluations per pixel), the spray particles, the legs' interaction field,
// the reflection occlusion, the river's 4 cm ripple solver (six FFT passes a frame) and its scene reflections, and halves the flow
// solver's sweeps; Quality turns them all on at their defaults. Custom = the sliders as they are (the menu saves them).
// Costs are what the Performance menu / the log measure, never claimed in advance. g_waterPreset lives in mgsvcs_water.h.
static void water_apply_preset(int i)
{
    if (i == 0)
    {
        g_waterSsr = 0;
        g_waterGlitter = 0.0f;
        g_waterSpray = 0.0f;
        g_waterInteract = 0;
        g_waterReflOcclusion = 0;
        g_river3FineRipples = 0.0f;
        g_river3Reflect = 0.0f;
        g_river3Iter = 4;
    }
    else if (i == 1)
    {
        g_waterSsr = 1;
        g_waterGlitter = 1.0f;
        g_waterSpray = 1.0f;
        g_waterInteract = 1;
        g_waterReflOcclusion = 1;
        g_river3FineRipples = 6.0f;
        g_river3Reflect = 0.8f;
        g_river3Iter = 8;
    }
}

// ---- river wet banks (water review 2026-10-11, visual item C; ADR-0037 amendment 11). river_wet_cs.hlsl turns last frame's river
// (surface, speed, foam, waves) into a wet line map of 256 x 256 cells of 0.25 m round the camera, which the lighting combine reads at
// t21 (water_caustics.hlsli RiverWetBanks) in place of the sea's wet line. Ping-pong: splashes dry at [water] wet_dry_speed.
// Called from water_caustics_prepare with g_waterLock held. Returns the map to bind, or NULL (no river solution, or off).
static ID3D11ComputeShader* g_r3WetCs = NULL;
static int g_r3WetFailed = 0;
static River3Tex g_r3Wet[2] = {};
static int g_r3WetCur = 0;
static ID3D11Buffer* g_r3WetCb = NULL;
static double g_r3WetLastT = -1.0;

static ID3D11ShaderResourceView* river3_wet_pass(ID3D11DeviceContext* ctx, ID3D11Device* dev, ID3D11Buffer* sceneCb)
{
    if (g_river3Wet <= 0.0f || !g_river3 || !g_river3Ready || !g_river3SurfaceValid || g_r3WetFailed || sceneCb == NULL)
    {
        return NULL;
    }
    if (g_r3WetCs == NULL)
    {
        g_inCreateMagenta = 1;
        g_r3WetCs = water_cs_entry(dev, "river_wet_cs.hlsl", NULL, "main");
        g_inCreateMagenta = 0;
        D3D11_BUFFER_DESC bd = {};
        bd.ByteWidth = 32;
        bd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
        int ok = g_r3WetCs != NULL && SUCCEEDED(dev->CreateBuffer(&bd, NULL, &g_r3WetCb)) &&
            river3_make_tex(dev, &g_r3Wet[0], DXGI_FORMAT_R32G32B32A32_FLOAT, 1, 1) &&
            river3_make_tex(dev, &g_r3Wet[1], DXGI_FORMAT_R32G32B32A32_FLOAT, 1, 1);
        water_log_compiles("river wet banks");
        if (!ok)
        {
            g_r3WetFailed = 1;
            log_core("mgsvcs_core: river wet banks failed (off)");
            return NULL;
        }
        log_core("mgsvcs_core: river wet banks ready");
    }
    double now = water_sim_now();
    float dt = g_r3WetLastT < 0.0 ? 0.0f : (float)(now - g_r3WetLastT);
    dt = dt < 0.0f ? 0.0f : (dt > 0.1f ? 0.1f : dt);
    g_r3WetLastT = now;
    const int wavesOn = g_r3WaveCs != NULL && g_river3Surface && g_river3WaveSource > 0.0f;
    float wc[8] = { dt, g_waterWetDry * 0.01f, g_river3Wet, kWaterFieldSize, wavesOn ? 1.0f : 0.0f, 0, 0, 0 };
    ctx->UpdateSubresource(g_r3WetCb, 0, NULL, wc, 0, 0);

    ID3D11ComputeShader* oCs = NULL;
    ID3D11Buffer* oCb[3] = { NULL, NULL, NULL };   // b2, b8, b10
    ID3D11ShaderResourceView* oSrv[10] = {};
    ID3D11UnorderedAccessView* oUav = NULL;
    ctx->CSGetShader(&oCs, NULL, NULL);
    ctx->CSGetConstantBuffers(2, 1, &oCb[0]);
    ctx->CSGetConstantBuffers(8, 1, &oCb[1]);
    ctx->CSGetConstantBuffers(10, 1, &oCb[2]);
    ctx->CSGetShaderResources(0, 10, oSrv);
    ctx->CSGetUnorderedAccessViews(0, 1, &oUav);

    int prev = g_r3WetCur, next = 1 - g_r3WetCur;
    ID3D11ShaderResourceView* in[10] = { NULL, g_r3Bed.s, g_r3Geom.s, NULL, NULL, NULL, g_r3Flow.s, g_r3Foam[g_r3FoamCur].s,
        wavesOn ? g_r3Wave[g_r3WaveCur].s : NULL, g_r3Wet[prev].s };
    ID3D11UnorderedAccessView* nullUav = NULL;
    ID3D11ShaderResourceView* nullSrv[10] = {};
    ctx->CSSetShader(g_r3WetCs, NULL, 0);
    ctx->CSSetConstantBuffers(2, 1, &sceneCb);
    ctx->CSSetConstantBuffers(8, 1, &g_river3Cb);
    ctx->CSSetConstantBuffers(10, 1, &g_r3WetCb);
    ctx->CSSetShaderResources(0, 10, in);
    ctx->CSSetUnorderedAccessViews(0, 1, &g_r3Wet[next].u, NULL);
    ctx->Dispatch(R3_N / 8, R3_N / 8, 1);
    ctx->CSSetUnorderedAccessViews(0, 1, &nullUav, NULL);
    ctx->CSSetShaderResources(0, 10, nullSrv);
    g_r3WetCur = next;

    ctx->CSSetShader(oCs, NULL, 0);
    ctx->CSSetConstantBuffers(2, 1, &oCb[0]);
    ctx->CSSetConstantBuffers(8, 1, &oCb[1]);
    ctx->CSSetConstantBuffers(10, 1, &oCb[2]);
    ctx->CSSetShaderResources(0, 10, oSrv);
    ctx->CSSetUnorderedAccessViews(0, 1, &oUav, NULL);
    gi_release((IUnknown**)&oCs);
    for (int i = 0; i < 3; ++i)
    {
        gi_release((IUnknown**)&oCb[i]);
    }
    for (int i = 0; i < 10; ++i)
    {
        gi_release((IUnknown**)&oSrv[i]);
    }
    gi_release((IUnknown**)&oUav);
    return g_r3Wet[g_r3WetCur].s;
}

// ---- river swirling flow (human 2026-10-18: "try ninjalive swirling flow"; ADR-0037 amendment 27). river_swirl_cs.hlsl carries a
// perturbation of the steady current along with the current every frame (staggered grid, the same 256 x 0.5 m window), with eddies
// shed by rocks, and writes current + perturbation over vel_main's flow: the waves, ripples, foam, wakes, surface map and the surface
// shader all follow the swirl. Lazy: compiled and allocated the first time it is turned on. Called from river3_frame right after
// vel_main (b2 = Fox's VS scene constants, b8 = cRiverSim bound). Off = no dispatch: the flow stays vel_main's.
// Verified offline: tests/run_swirl_test.bat (GPU = numpy reference within float16 rounding; 0.115 ms / frame on an RTX 4060 laptop).
enum { R3S_BASE, R3S_FACE, R3S_ADV, R3S_CURL, R3S_CONF, R3S_DIV, R3S_GS, R3S_FIN, R3S_OUT, R3S_COUNT };
static const char* kRiver3SwirlEntry[R3S_COUNT] = { "base_main", "face_main", "adv_main", "curl_main", "conf_main", "div_main",
    "gs_main", "fin_main", "out_main" };
static ID3D11ComputeShader* g_r3SwCs[R3S_COUNT] = {};
static int g_r3SwFailed = 0;
static int g_r3SwWasOn = 0;
static int g_r3SwCur = 0;
static River3Tex g_r3SwState[2] = {};   // x u'_x on the +x face, y u'_z on the +z face, z shedding clock, w tile stamp (ping-pong)
static River3Tex g_r3SwBase = {}, g_r3SwFace = {}, g_r3SwMid[2] = {}, g_r3SwVort = {}, g_r3SwRhs = {}, g_r3SwP = {}, g_r3SwVel = {};
static River3Tex g_r3SwSteady = {};     // copy of vel_main's flow (the passes read it while out_main writes the flow texture)
static ID3D11Buffer* g_r3SwCb = NULL;   // cRiverSwirl (b10)

static void river3_swirl_pass(ID3D11DeviceContext* ctx, ID3D11Device* dev)
{
    if (g_river3Swirl <= 0.0f || g_r3SwFailed || g_river3Dt <= 0.0f)
    {
        g_r3SwWasOn = 0;
        return;
    }
    if (g_r3SwCs[0] == NULL)
    {
        int ok = 1;
        g_inCreateMagenta = 1;
        for (int i = 0; i < R3S_COUNT && ok; ++i)
        {
            g_r3SwCs[i] = water_cs_entry(dev, "river_swirl_cs.hlsl", NULL, kRiver3SwirlEntry[i]);
            ok = g_r3SwCs[i] != NULL;
        }
        g_inCreateMagenta = 0;
        D3D11_BUFFER_DESC bd = {};
        bd.ByteWidth = 32;
        bd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
        const DXGI_FORMAT f4 = DXGI_FORMAT_R32G32B32A32_FLOAT, f2 = DXGI_FORMAT_R32G32_FLOAT, f1 = DXGI_FORMAT_R32_FLOAT;
        ok = ok && SUCCEEDED(dev->CreateBuffer(&bd, NULL, &g_r3SwCb)) &&
            river3_make_tex(dev, &g_r3SwState[0], f4, 1, 1) && river3_make_tex(dev, &g_r3SwState[1], f4, 1, 1) &&
            river3_make_tex(dev, &g_r3SwBase, f4, 1, 1) && river3_make_tex(dev, &g_r3SwFace, f4, 1, 1) &&
            river3_make_tex(dev, &g_r3SwMid[0], f2, 1, 1) && river3_make_tex(dev, &g_r3SwMid[1], f2, 1, 1) &&
            river3_make_tex(dev, &g_r3SwVort, f1, 1, 1) && river3_make_tex(dev, &g_r3SwRhs, f1, 1, 1) &&
            river3_make_tex(dev, &g_r3SwP, f1, 1, 1) && river3_make_tex(dev, &g_r3SwVel, f4, 1, 1) &&
            river3_make_tex(dev, &g_r3SwSteady, DXGI_FORMAT_R16G16B16A16_FLOAT, 1, 0);   // the flow texture's format (CopyResource)
        water_log_compiles("river swirl");
        if (!ok)
        {
            g_r3SwFailed = 1;
            for (int i = 0; i < R3S_COUNT; ++i)
            {
                gi_release((IUnknown**)&g_r3SwCs[i]);
            }
            log_core("mgsvcs_core: river swirl failed (off)");
            return;
        }
        log_core("mgsvcs_core: river swirl ready");
    }
    if (!g_r3SwWasOn)
    {
        // (re)started: no eddies, no pressure, every clock restarts from its rock's phase
        const float zero4[4] = { 0, 0, 0, 0 };
        ctx->ClearUnorderedAccessViewFloat(g_r3SwState[0].u, zero4);
        ctx->ClearUnorderedAccessViewFloat(g_r3SwState[1].u, zero4);
        ctx->ClearUnorderedAccessViewFloat(g_r3SwP.u, zero4);
        g_r3SwWasOn = 1;
    }
    // s0: shedding strength, friction time, vorticity confinement, viscosity; s1: swirl cap, dip gain, Strouhal number, eddy size
    float sc[8] = { g_river3Swirl, g_river3SwirlFriction, 0.3f, 0.005f, 0.6f, g_river3SwirlDip, 0.2f, 2.0f };
    ctx->UpdateSubresource(g_r3SwCb, 0, NULL, sc, 0, 0);
    ID3D11Buffer* oCb10 = NULL;
    ctx->CSGetConstantBuffers(10, 1, &oCb10);
    ctx->CSSetConstantBuffers(10, 1, &g_r3SwCb);
    ctx->CopyResource(g_r3SwSteady.t, g_r3Flow.t);

    ID3D11ShaderResourceView* nullS[14] = {};
    ID3D11UnorderedAccessView* nullU[3] = {};
    auto run = [&](int which, int n, const int* slots, ID3D11ShaderResourceView* const* srvs, ID3D11UnorderedAccessView* u0,
                   ID3D11UnorderedAccessView* u1, ID3D11UnorderedAccessView* u2)
    {
        for (int i = 0; i < n; ++i)
        {
            ctx->CSSetShaderResources(slots[i], 1, &srvs[i]);
        }
        ID3D11UnorderedAccessView* u[3] = { u0, u1, u2 };
        ctx->CSSetUnorderedAccessViews(0, 3, u, NULL);
        ctx->CSSetShader(g_r3SwCs[which], NULL, 0);
        ctx->Dispatch(R3_N / 8, R3_N / 8, 1);
        ctx->CSSetShaderResources(0, 14, nullS);
        ctx->CSSetUnorderedAccessViews(0, 3, nullU, NULL);
    };
    const int prev = g_r3SwCur, next = 1 - g_r3SwCur;
    {
        const int sl[3] = { 2, 6, 7 };
        ID3D11ShaderResourceView* sv[3] = { g_r3Geom.s, g_r3SwSteady.s, g_r3SwState[prev].s };
        run(R3S_BASE, 3, sl, sv, g_r3SwBase.u, NULL, NULL);
    }
    {
        const int sl[3] = { 2, 7, 8 };
        ID3D11ShaderResourceView* sv[3] = { g_r3Geom.s, g_r3SwState[prev].s, g_r3SwBase.s };
        run(R3S_FACE, 3, sl, sv, g_r3SwFace.u, NULL, NULL);
    }
    {
        const int sl[3] = { 2, 8, 9 };
        ID3D11ShaderResourceView* sv[3] = { g_r3Geom.s, g_r3SwBase.s, g_r3SwFace.s };
        run(R3S_ADV, 3, sl, sv, g_r3SwMid[0].u, NULL, NULL);
    }
    {
        const int sl[2] = { 2, 10 };
        ID3D11ShaderResourceView* sv[2] = { g_r3Geom.s, g_r3SwMid[0].s };
        run(R3S_CURL, 2, sl, sv, g_r3SwVort.u, NULL, NULL);
    }
    {
        const int sl[4] = { 2, 8, 10, 11 };
        ID3D11ShaderResourceView* sv[4] = { g_r3Geom.s, g_r3SwBase.s, g_r3SwMid[0].s, g_r3SwVort.s };
        run(R3S_CONF, 4, sl, sv, g_r3SwMid[1].u, NULL, NULL);
    }
    {
        const int sl[3] = { 2, 7, 10 };
        ID3D11ShaderResourceView* sv[3] = { g_r3Geom.s, g_r3SwState[prev].s, g_r3SwMid[1].s };
        run(R3S_DIV, 3, sl, sv, g_r3SwRhs.u, g_r3SwP.u, NULL);
    }
    {
        // red-black sweeps: the two colour buffers river3_frame filled for its own sweeps this frame
        const int sl[2] = { 2, 12 };
        ID3D11ShaderResourceView* sv[2] = { g_r3Geom.s, g_r3SwRhs.s };
        for (int it = 0; it < g_river3Iter; ++it)
        {
            for (int col = 0; col < 2; ++col)
            {
                ctx->CSSetConstantBuffers(8, 1, &g_river3CbCol[col]);
                run(R3S_GS, 2, sl, sv, NULL, g_r3SwP.u, NULL);
            }
        }
        ctx->CSSetConstantBuffers(8, 1, &g_river3Cb);
    }
    {
        const int sl[4] = { 2, 6, 8, 10 };
        ID3D11ShaderResourceView* sv[4] = { g_r3Geom.s, g_r3SwSteady.s, g_r3SwBase.s, g_r3SwMid[1].s };
        run(R3S_FIN, 4, sl, sv, g_r3SwVel.u, g_r3SwP.u, g_r3SwState[next].u);
    }
    {
        const int sl[3] = { 2, 6, 13 };
        ID3D11ShaderResourceView* sv[3] = { g_r3Geom.s, g_r3SwSteady.s, g_r3SwVel.s };
        run(R3S_OUT, 3, sl, sv, g_r3Flow.u, NULL, NULL);
    }
    g_r3SwCur = next;
    ctx->CSSetConstantBuffers(10, 1, &oCb10);
    gi_release((IUnknown**)&oCb10);
}

// ---- travelling foam (human 2026-10-19: "do 1 first. but don't make just a white blob for foam, need something realistic"; ADR-0037
// amendment 33). river_foamraft_cs.hlsl after the foam pass: emit (new rafts where river_foam_cs made foam this frame, its u1 source
// map), move (carried by the current, spun and stretched, stopped by banks and rocks, bubbles popping over g_river3RaftLife), bins (10 cm
// bins round the camera + a 0.25 m far coverage map). The surface shader (river3_surface_ps.hlsl, RaftFoamAt) reads them at t23-t25.
#define R3_RAFT_N 131072u
#define R3_RAFT_BIN_N 512u
#define R3_RAFT_BIN_K 16u
static const char* const kRiver3RaftEntry[3] = { "emit_main", "move_main", "bin_main" };
static ID3D11ComputeShader* g_r3RaftCs[3] = { NULL, NULL, NULL };
static ID3D11Buffer* g_r3Raft = NULL;              // 2 float4 per raft
static ID3D11ShaderResourceView* g_r3RaftS = NULL;
static ID3D11UnorderedAccessView* g_r3RaftU = NULL;
static ID3D11Buffer* g_r3RaftHead = NULL;          // [0] ring head (rafts born so far)
static ID3D11UnorderedAccessView* g_r3RaftHeadU = NULL;
static ID3D11Buffer* g_r3RaftStats = NULL;         // per frame: born, alive, bin slots dropped, fullest bin
static ID3D11UnorderedAccessView* g_r3RaftStatsU = NULL;
static ID3D11Buffer* g_r3RaftStatsRead = NULL;     // staging copy for the log
static ID3D11Buffer* g_r3RaftBins = NULL;          // [0..1] window origin, counts, slots
static ID3D11ShaderResourceView* g_r3RaftBinsS = NULL;
static ID3D11UnorderedAccessView* g_r3RaftBinsU = NULL;
static River3Tex g_r3RaftFar = {};                 // 512^2 R32_UINT far coverage (fixed point)
static int g_r3RaftReady = 0;
static int g_r3RaftFailed = 0;
static int g_r3RaftReadPending = 0;
static double g_r3RaftLogT = -10.0;
static double g_r3RaftReadT = -10.0;

static int river3_make_sbuf(ID3D11Device* dev, UINT count, UINT stride, ID3D11Buffer** b, ID3D11ShaderResourceView** s,
                            ID3D11UnorderedAccessView** u)
{
    D3D11_BUFFER_DESC bd = {};
    bd.ByteWidth = count * stride;
    bd.BindFlags = D3D11_BIND_UNORDERED_ACCESS | (s != NULL ? D3D11_BIND_SHADER_RESOURCE : 0);
    bd.MiscFlags = D3D11_RESOURCE_MISC_BUFFER_STRUCTURED;
    bd.StructureByteStride = stride;
    if (FAILED(dev->CreateBuffer(&bd, NULL, b)))
    {
        return 0;
    }
    return (s == NULL || SUCCEEDED(dev->CreateShaderResourceView(*b, NULL, s))) && SUCCEEDED(dev->CreateUnorderedAccessView(*b, NULL, u));
}

static void river3_rafts_free(void)
{
    for (int i = 0; i < 3; ++i)
    {
        gi_release((IUnknown**)&g_r3RaftCs[i]);
    }
    gi_release((IUnknown**)&g_r3RaftS);
    gi_release((IUnknown**)&g_r3RaftU);
    gi_release((IUnknown**)&g_r3Raft);
    gi_release((IUnknown**)&g_r3RaftHeadU);
    gi_release((IUnknown**)&g_r3RaftHead);
    gi_release((IUnknown**)&g_r3RaftStatsU);
    gi_release((IUnknown**)&g_r3RaftStats);
    gi_release((IUnknown**)&g_r3RaftStatsRead);
    gi_release((IUnknown**)&g_r3RaftBinsS);
    gi_release((IUnknown**)&g_r3RaftBinsU);
    gi_release((IUnknown**)&g_r3RaftBins);
    gi_release((IUnknown**)&g_r3RaftFar.s);
    gi_release((IUnknown**)&g_r3RaftFar.u);
    gi_release((IUnknown**)&g_r3RaftFar.t);
    gi_release((IUnknown**)&g_r3FoamSrc.s);
    gi_release((IUnknown**)&g_r3FoamSrc.u);
    gi_release((IUnknown**)&g_r3FoamSrc.t);
}

static int river3_rafts_on(void)
{
    return g_river3Rafts > 0.0f && g_r3RaftReady;
}

static int river3_rafts_ready(ID3D11Device* dev)
{
    if (g_river3Rafts <= 0.0f || g_r3RaftFailed || dev == NULL)
    {
        return 0;
    }
    if (g_r3RaftReady)
    {
        return 1;
    }
    int ok = 1;
    for (int i = 0; i < 3 && ok; ++i)
    {
        g_r3RaftCs[i] = water_cs_entry(dev, "river_foamraft_cs.hlsl", NULL, kRiver3RaftEntry[i]);
        ok = g_r3RaftCs[i] != NULL;
    }
    water_log_compiles("foam rafts");
    ok = ok && river3_make_sbuf(dev, R3_RAFT_N * 2u, 16, &g_r3Raft, &g_r3RaftS, &g_r3RaftU) &&
        river3_make_sbuf(dev, 4, 4, &g_r3RaftHead, NULL, &g_r3RaftHeadU) &&
        river3_make_sbuf(dev, 4, 4, &g_r3RaftStats, NULL, &g_r3RaftStatsU) &&
        river3_make_sbuf(dev, 2u + R3_RAFT_BIN_N * R3_RAFT_BIN_N * (1u + R3_RAFT_BIN_K), 4, &g_r3RaftBins, &g_r3RaftBinsS, &g_r3RaftBinsU) &&
        river3_make_tex(dev, &g_r3RaftFar, DXGI_FORMAT_R32_UINT, 1, 1, NULL, 0, 512) &&
        river3_make_tex(dev, &g_r3FoamSrc, DXGI_FORMAT_R32_FLOAT, 1, 1);
    if (ok)
    {
        D3D11_BUFFER_DESC sd = {};
        sd.ByteWidth = 16;
        sd.Usage = D3D11_USAGE_STAGING;
        sd.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        ok = SUCCEEDED(dev->CreateBuffer(&sd, NULL, &g_r3RaftStatsRead));
    }
    if (!ok)
    {
        g_r3RaftFailed = 1;
        river3_rafts_free();
        log_core("mgsvcs_core: river foam rafts failed (off)");
        return 0;
    }
    g_r3RaftReady = 1;
    g_r3RaftWasOn = 0;
    log_core("mgsvcs_core: river foam rafts ready (131072 rafts, 512 x 512 bins of 10 cm, far map 512 x 512 x 0.25 m)");
    return 1;
}

// After the foam pass of a river frame (b2 the scene, b8 cRiverSim bound by river3_frame): emit, move, bins + far map.
static void river3_rafts_pass(ID3D11DeviceContext* ctx)
{
    const UINT zeroU[4] = { 0, 0, 0, 0 };
    if (!g_r3RaftWasOn)
    {
        // (re)started: no rafts, the ring from slot 0, no coverage
        ctx->ClearUnorderedAccessViewUint(g_r3RaftU, zeroU);
        ctx->ClearUnorderedAccessViewUint(g_r3RaftHeadU, zeroU);
        ctx->ClearUnorderedAccessViewUint(g_r3RaftFar.u, zeroU);
        g_r3RaftWasOn = 1;
    }
    double now = water_now();
    if (g_r3RaftReadPending && (now - g_r3RaftReadT) > 0.3)
    {
        D3D11_MAPPED_SUBRESOURCE m = {};
        if (SUCCEEDED(ctx->Map(g_r3RaftStatsRead, 0, D3D11_MAP_READ, D3D11_MAP_FLAG_DO_NOT_WAIT, &m)))
        {
            const UINT* v = (const UINT*)m.pData;
            char line[200];
            _snprintf_s(line, sizeof(line), _TRUNCATE, "mgsvcs_core: river foam rafts (5 s): alive %u, born this frame %u, bin slots dropped %u, "
                "fullest bin %u (amount %.2f, fade %.0f s, size %.2f)", v[1], v[0], v[2], v[3], g_river3Rafts, g_river3RaftLife, g_river3RaftSize);
            ctx->Unmap(g_r3RaftStatsRead, 0);
            log_core(line);
            g_r3RaftReadPending = 0;
        }
    }
    ctx->ClearUnorderedAccessViewUint(g_r3RaftStatsU, zeroU);
    ID3D11ShaderResourceView* n13[13] = {};
    ID3D11UnorderedAccessView* n5[5] = {};
    {
        // emit: t2 geom, t6 flow, t10 foam source, t12 last frame's coverage; u0 rafts, u1 head, u2 stats
        ID3D11ShaderResourceView* in[13] = { NULL, NULL, g_r3Geom.s, NULL, NULL, NULL, g_r3Flow.s, NULL, NULL, NULL, g_r3FoamSrc.s, NULL,
            g_r3RaftFar.s };
        ctx->CSSetShaderResources(0, 13, in);
        ID3D11UnorderedAccessView* u[3] = { g_r3RaftU, g_r3RaftHeadU, g_r3RaftStatsU };
        ctx->CSSetUnorderedAccessViews(0, 3, u, NULL);
        ctx->CSSetShader(g_r3RaftCs[0], NULL, 0);
        ctx->Dispatch(R3_N / 8, R3_N / 8, 1);
        ctx->CSSetShaderResources(0, 13, n13);
        ctx->CSSetUnorderedAccessViews(0, 5, n5, NULL);
    }
    {
        // move: t2 geom, t6 flow; u0 rafts, u2 stats
        ID3D11ShaderResourceView* in[7] = { NULL, NULL, g_r3Geom.s, NULL, NULL, NULL, g_r3Flow.s };
        ctx->CSSetShaderResources(0, 7, in);
        ID3D11UnorderedAccessView* u[3] = { g_r3RaftU, NULL, g_r3RaftStatsU };
        ctx->CSSetUnorderedAccessViews(0, 3, u, NULL);
        ctx->CSSetShader(g_r3RaftCs[1], NULL, 0);
        ctx->Dispatch(R3_RAFT_N / 64u, 1, 1);
        ctx->CSSetShaderResources(0, 13, n13);
        ctx->CSSetUnorderedAccessViews(0, 5, n5, NULL);
    }
    ctx->ClearUnorderedAccessViewUint(g_r3RaftBinsU, zeroU);
    ctx->ClearUnorderedAccessViewUint(g_r3RaftFar.u, zeroU);
    {
        // bins + far: t11 rafts; u2 stats, u3 bins, u4 far coverage
        ctx->CSSetShaderResources(11, 1, &g_r3RaftS);
        ID3D11UnorderedAccessView* u[5] = { NULL, NULL, g_r3RaftStatsU, g_r3RaftBinsU, g_r3RaftFar.u };
        ctx->CSSetUnorderedAccessViews(0, 5, u, NULL);
        ctx->CSSetShader(g_r3RaftCs[2], NULL, 0);
        ctx->Dispatch(R3_RAFT_N / 64u, 1, 1);
        ctx->CSSetShaderResources(0, 13, n13);
        ctx->CSSetUnorderedAccessViews(0, 5, n5, NULL);
    }
    if (!g_r3RaftReadPending && (now - g_r3RaftLogT) > 5.0)
    {
        ctx->CopyResource(g_r3RaftStatsRead, g_r3RaftStats);
        g_r3RaftReadPending = 1;
        g_r3RaftReadT = now;
        g_r3RaftLogT = now;
    }
}

static void river3_rafts_bind_ps(ID3D11DeviceContext* ctx, ID3D11ShaderResourceView** old3)
{
    ctx->PSGetShaderResources(23, 3, old3);
    ID3D11ShaderResourceView* s[3] = { g_r3RaftS, g_r3RaftBinsS, g_r3RaftFar.s };   // t23 rafts, t24 bins, t25 far coverage
    ctx->PSSetShaderResources(23, 3, s);
}

static void river3_rafts_unbind_ps(ID3D11DeviceContext* ctx, ID3D11ShaderResourceView** old3)
{
    ctx->PSSetShaderResources(23, 3, old3);
    for (int i = 0; i < 3; ++i)
    {
        gi_release((IUnknown**)&old3[i]);
    }
}

// ---- river mud (human 2026-10-19: "Also add the mud effect you suggested on calmer water"; ADR-0037 amendment 34). river_mud_cs.hlsl
// after the foam: adv_main (last frame's mud carried one step -> the temp), fin_main (MacCormack correction, mixing, settling, new mud
// where the wave field's activity shows bodies moving in shallow water). 512 x 512 x 0.25 m, the wave field's window. The surface
// shader reads it at t26 (river_mud.hlsli).
static ID3D11ComputeShader* g_r3MudCs[2] = { NULL, NULL };   // adv_main, fin_main
static int g_r3MudReady = 0;
static int g_r3MudFailed = 0;

static int river3_mud_on(void)
{
    return g_river3Mud > 0.0f && g_r3MudReady;
}

static int river3_mud_ready(ID3D11Device* dev)
{
    if (g_river3Mud <= 0.0f || g_r3MudFailed || dev == NULL)
    {
        return 0;
    }
    if (g_r3MudReady)
    {
        return 1;
    }
    g_r3MudCs[0] = water_cs_entry(dev, "river_mud_cs.hlsl", NULL, "adv_main");
    g_r3MudCs[1] = water_cs_entry(dev, "river_mud_cs.hlsl", NULL, "fin_main");
    water_log_compiles("river mud");
    int ok = g_r3MudCs[0] != NULL && g_r3MudCs[1] != NULL &&
        river3_make_tex(dev, &g_r3Mud[0], DXGI_FORMAT_R32_FLOAT, 1, 1, NULL, 0, 512) &&
        river3_make_tex(dev, &g_r3Mud[1], DXGI_FORMAT_R32_FLOAT, 1, 1, NULL, 0, 512) &&
        river3_make_tex(dev, &g_r3MudHat, DXGI_FORMAT_R32_FLOAT, 1, 1, NULL, 0, 512);
    if (!ok)
    {
        g_r3MudFailed = 1;
        for (int i = 0; i < 2; ++i)
        {
            gi_release((IUnknown**)&g_r3MudCs[i]);
        }
        River3Tex* ts[3] = { &g_r3Mud[0], &g_r3Mud[1], &g_r3MudHat };
        for (int i = 0; i < 3; ++i)
        {
            gi_release((IUnknown**)&ts[i]->s);
            gi_release((IUnknown**)&ts[i]->u);
            gi_release((IUnknown**)&ts[i]->t);
        }
        log_core("mgsvcs_core: river mud failed (off)");
        return 0;
    }
    g_r3MudReady = 1;
    g_r3MudWasOn = 0;
    log_core("mgsvcs_core: river mud ready (512 x 512 x 0.25 m)");
    return 1;
}

// After the foam of a river frame (b2 the scene, b8 cRiverSim bound by river3_frame). waves: this frame's wave field (w = activity).
static void river3_mud_pass(ID3D11DeviceContext* ctx, ID3D11ShaderResourceView* waves)
{
    if (!g_r3MudWasOn)
    {
        const float zero4[4] = { 0, 0, 0, 0 };
        ctx->ClearUnorderedAccessViewFloat(g_r3Mud[0].u, zero4);
        ctx->ClearUnorderedAccessViewFloat(g_r3Mud[1].u, zero4);
        g_r3MudWasOn = 1;
    }
    ID3D11ShaderResourceView* n11[11] = {};
    ID3D11UnorderedAccessView* n1 = NULL;
    const int prev = g_r3MudCur, next = 1 - g_r3MudCur;
    {
        // adv: t2 geom, t6 flow, t7 last frame's mud; u0 the temp
        ID3D11ShaderResourceView* in[8] = { NULL, NULL, g_r3Geom.s, NULL, NULL, NULL, g_r3Flow.s, g_r3Mud[prev].s };
        ctx->CSSetShaderResources(0, 8, in);
        ctx->CSSetUnorderedAccessViews(0, 1, &g_r3MudHat.u, NULL);
        ctx->CSSetShader(g_r3MudCs[0], NULL, 0);
        ctx->Dispatch(512 / 8, 512 / 8, 1);
        ctx->CSSetShaderResources(0, 11, n11);
        ctx->CSSetUnorderedAccessViews(0, 1, &n1, NULL);
    }
    {
        // fin: t2 geom, t6 flow, t7 last frame's mud, t8 waves (activity), t10 the temp; u0 this frame's mud
        ID3D11ShaderResourceView* in[11] = { NULL, NULL, g_r3Geom.s, NULL, NULL, NULL, g_r3Flow.s, g_r3Mud[prev].s, waves, NULL, g_r3MudHat.s };
        ctx->CSSetShaderResources(0, 11, in);
        ctx->CSSetUnorderedAccessViews(0, 1, &g_r3Mud[next].u, NULL);
        ctx->CSSetShader(g_r3MudCs[1], NULL, 0);
        ctx->Dispatch(512 / 8, 512 / 8, 1);
        ctx->CSSetShaderResources(0, 11, n11);
        ctx->CSSetUnorderedAccessViews(0, 1, &n1, NULL);
    }
    g_r3MudCur = next;
}
