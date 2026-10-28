// MGSV-CS footprints and tracks (ADR-0043). Included once in mgsvcs_core.cpp right after mgsvcs_water.h (same
// translation unit: uses log_core, water_now, water_compile_entry (bytecode cache), g_inCreateMagenta, t_lastPs*).
//
// Per frame, at Fox's camera-velocity draw (MotionBlurCameraVelocity_ps, the G-buffer is complete and every moving
// pixel is marked, nothing is lit yet; FINDINGS "Ground recon"):
//   reset (texels that left the window) -> contact (ground heights + presses) -> cell bookkeeping -> decal into
//   G-buffer RT0 / RT1 (copies taken first). Fox's draw then runs with its own state restored.
// The G-buffer render targets are picked up at Fox's terrain draws (NewTerrain_PackedMaterial[_Near]_ps).
// Everything is optional: any failure leaves Fox's frame untouched and is logged once.

#define GROUND_GN 2048

// menu helpers (mgsvcs_menu.h, included after this file)
static void menu_reset_button(const char* section);
static void menu_about(const char* what, const char* gain);
static void menu_off_note(const char* ini_line);
static void menu_help(const char* text);
#define GROUND_TN (GROUND_GN / 16)

template <typename T>
static void ground_rel(T*& p)
{
    if (p != NULL)
    {
        p->Release();
        p = NULL;
    }
}

#include "mgsvcs_ground_relief.h"   // ADR-0054: the relief build chain (shared with tests/emu/relief_emu.cpp)


// ---- settings ([ground])
static int g_groundEnable = 1;        // arms the hooks (restart); the menu switch below turns the effect on / off live
static int g_groundOn = 1;            // footprints drawn and recorded
static float g_gCell = 0.025f;        // m per contact cell (2048 cells: 51 m window round the camera)
static float g_gRange = 20.0f;        // m from the camera where contacts are recorded and prints drawn
static float g_gContactH = 0.10f;     // m: moving surfaces this close above the ground press it
static float g_gBelow = 0.10f;        // m: and down to this far below it (feet slightly in the ground)
static float g_gDepth = 0.03f;        // m: depth of a full print
static float g_gFade = 240.0f;        // s: prints recover with this time constant
static float g_gRim = 0.6f;           // raised rim of pushed-out material (0 = none)
static float g_gBump = 1.0f;          // gain on the print slopes in the normal
static float g_gCompact = 1.0f;       // albedo multiplier at the bottom of a print (1 = the ground's own colour; human
                                      // 2026-10-16: sand prints should keep the sand colour. Mud and rain still darken.)
static int g_gSteps = 6;              // parallax steps (0 = normals only)
static int g_gDebug = 0;              // 0 look, 1 prints red, 2 contact map (blue free, green moving), 3 ground test
static int g_gTest = 0;               // deformable ground: 0 softness per G-buffer material index, 1 any static surface
static float g_gBlockH = 0.6f;        // m: moving things below this height keep a cell from counting as "seen free"
// [ground] softness = index:value,... (g_gTest 0). Terrain writes the index of its dominant layer (FINDINGS "Terrain
// layers", Afghanistan + Africa atlases): 20 sand / dusty dirt, 21 soil / earth (Africa: nearly every soil, mud too),
// 19 bare rock / stones / gravel, 42 grass; 25 seen on ground, role unknown. Every other index: no prints.
static float g_gSoftSand = 1.0f;      // 20
static float g_gSoftSoil = 0.8f;      // 21
static float g_gSoftRock = 0.1f;      // 19
static float g_gSoftGrass = 0.4f;     // 42
static float g_gSoftOther = 0.5f;     // 25
static float g_gSoftExtra[256] = {};  // further indices from the INI list (0 = none)
static float g_gSoftRoad = 0.0f;      // softness where Fox painted a terrain decal (roads, paths, pads: amendment 2)
// Real depth (amendment 4): Fox's terrain patches near the camera tessellated where they hold a print. Off by default
// (one new layer at a time); the decal keeps the normals, its parallax steps are skipped while this is live.
static int g_gTess = 1;               // [ground] tessellation (on by default since 2026-10-17, human; verified in game)
static float g_gTessEdge = 0.04f;     // [ground] tess_edge: target edge length of the split triangles (m)
// Grass that bends and stays flattened (ADR-0051): Fox's grass VS swapped for our port + a bend from the trample field
// of the contact map. Off by default (one new layer at a time).
static int g_gGrass = 0;              // [ground] grass_bend
static float g_gGrassAngle = 0.9f;    // [ground] grass_angle: radians at full trample (~50 degrees; 1.2 lay too flat, dark)
static float g_gGrassRadius = 0.3f;   // [ground] grass_radius: m round a blade's root read for the push direction
static float g_gGrassRecover = 30.0f; // [ground] grass_recover: s for flattened grass to rise again
// Ground types from Fox's terrain layers (amendment 5): softness per layer of each map's atlas instead of the coarse
// G-buffer class; +2 marks mud (deeper, darker prints). Labels from the atlas tiles (FINDINGS "Terrain layers").
// Off by default (one layer at a time); rock models keep their class either way (the shader checks the class).
static int g_gLayers = 1;             // [ground] terrain_layers (on by default since 2026-10-17, human)
static float g_gLayerAfgh[16] = { 0.9f, 1.0f, 0.9f, 0.05f, 1.0f, 0.8f, 0.0f, 0.4f, 0.4f, 1.0f, 0.8f, 0.15f, 0.8f, 0.7f, 0.9f, 0.0f };
//   0 sandy gravel, 1 sand, 2 sand + pebbles, 3 bare rock, 4 rippled sand, 5 gravelly sand, 6 rock slab, 7-8 grass,
//   9 plain sand, 10 dusty dirt, 11 stones, 12 dusty dirt, 13 dark dirt + stones, 14 dark soil
static float g_gLayerMafr[16] = { 0.8f, 3.0f, 0.15f, 0.8f, 0.9f, 0.8f, 3.0f, 0.5f, 0.4f, 0.5f, 0.35f, 0.8f, 0.1f, 3.0f, 0.6f, 0.0f };
//   0 red earth, 1 dark wet soil (mud), 2 pebbles, 3 red earth patches, 4 dark brown soil, 5 brown dirt, 6 dark mud
//   with twigs (mud), 7 dry grass litter, 8 grass, 9 gravel dirt, 10 grass on gravel, 11 light dirt, 12 rocky gravel,
//   13 dark wet soil (mud), 14 red earth with grass
// Crawling and lying bodies (amendment 5): surfaces facing up below this height press the ground beneath them.
static float g_gLieHeight = 0.45f;    // [ground] body_height (m)
static float g_gLiePress = 0.6f;      // [ground] body_press: fraction of a foot's print depth (0 = off)
// Contact from below (amendment 6): Fox's object-velocity draws replayed with an orthographic camera under the ground;
// true soles / hooves / tyres / bodies, independent of what the camera sees. Off by default; off = screen detection.
static int g_gUnder = 0;              // [ground] contact_from_below
#define GROUND_UNDER_N 1024           // texels per side (one contact cell each: 25.6 m round the camera)
#define GROUND_UNDER_RANGE 60.0f      // m of height covered, centred on the eye (ground_prints.hlsl kUnderRange)
// Ground relief (ADR-0054): real bumps carved into the terrain near the camera, from a height rebuilt from Fox's own
// normal atlas (mgsvcs_ground_relief.h, one layer per frame when an atlas is first seen), on the tessellation path of
// amendment 4. Works with footprints switched off. Off by default (one new layer at a time).
static int g_gRelief = 0;                 // [ground] relief: 0 off, 1 real geometry (tessellation), 2 parallax (amendment 1)
static int g_gReliefTech = 1;             // [ground] relief_tech: the technique Ground detail ON uses (1 / 2; kept while off)
static float g_gReliefStrength = 1.0f;    // relief_strength: 1 = the amplitude Fox's normals describe
static float g_gReliefNear = 10.0f;       // relief_near (m): full depth up to here
static float g_gReliefFar = 25.0f;        // relief_far (m): gone (Fox's flat triangles) from here
static float g_gReliefEdge = 0.03f;       // relief_edge (m): finest triangle edge, near the camera
static float g_gReliefEdgePerM = 0.006f;  // relief_edge_per_m: edge length per metre of distance farther out
static float g_gReliefMax = 0.10f;        // relief_max (m): deepest carve
static float g_gReliefSlope = 2.0f;       // relief_slope_max: steepest normal slope kept (compressed normals lying flat spike)
static float g_gReliefCutoff = 0.25f;     // relief_cutoff: wavelengths above this x the 4 m repeat are removed (drift)
static float g_gReliefTop = 2.0f;         // relief_top: heights above top x sigma are the flat top (carve only)
static float g_gReliefSoft = 0.5f;        // relief_soft: rounding of that top (sigma)
static float g_gReliefAfgh[16] = { 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 0 };   // gain per atlas layer
static float g_gReliefMafr[16] = { 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 0 };   // (labels: g_gLayerAfgh / Mafr)
static int g_gReliefDebug = 0;            // relief_debug: 1 = no view culling of patches (diagnosis)
// Amendment 1 (2026-10-20, human: "pushes stuff down: won't that make things float?" / "add a POM option"):
static float g_gReliefBalance = 1.0f;     // relief_balance: 0 = only down, 1 = centred (half up, half down); roads stay
                                          // flat either way (Fox's road decals drawn from above into a mask)
static float g_gReliefPomSteps = 16.0f;   // relief_pom_steps: parallax march steps (more at grazing angles, up to 1.5 x)
static float g_gReliefPomTravel = 4.0f;   // relief_pom_travel: largest sideways shift per metre of depth (grazing rays)
static int g_gReliefTessDetail = 1;       // relief_tess_detail: the geometry mode adds parallax for the detail finer than
                                          // its triangles (amendment 4); 0 = triangles only (A/B, developer tools)

// ---- Fox shaders we key on
static const uint64_t kGroundCamVelPs = 0x6c3754e98c3381c0ull;               // MotionBlurCameraVelocity_ps
static const uint64_t kGroundTerrainPs[2] = { 0x4ee9adc038d68116ull, 0xb712a123bdfffa62ull };   // NewTerrain_PackedMaterial[_Near]_ps
static ID3D11PixelShader* g_gCamVelPs = NULL;
// Fox's terrain decal families (roads, paths, rock strata; FINDINGS "Road decals"): replayed into the road mask
static const uint64_t kGroundDecalPs[3] = { 0xc0083949156c6f00ull, 0x375663097f33f17bull, 0xf35dbee02ba20683ull };
#define GROUND_DECAL_SLOTS 12
static ID3D11PixelShader* g_gDecalPs[GROUND_DECAL_SLOTS] = {};
static int g_gDecalRoad[GROUND_DECAL_SLOTS] = {};   // NewTerrain_Decal / _DecalOrthogonal (roads), not the model decals
static int g_gDecalFam[GROUND_DECAL_SLOTS] = {};    // index into kGroundDecalPs (road mask log)
#define GROUND_TERRAIN_SLOTS 8
#define GROUND_TVS_SLOTS_EARLY 8
static ID3D11PixelShader* g_gTerrainPs[GROUND_TERRAIN_SLOTS] = {};   // every instance Fox creates of the two terrain PS
static volatile LONG g_gGbufDraws = 0;                               // terrain draws seen (log)

// ---- state
static SRWLOCK g_groundLock = SRWLOCK_INIT;
static ID3D11RenderTargetView* g_gRtv[3] = { NULL, NULL, NULL };   // Fox's G-buffer RT0..2, refreshed at terrain draws
struct GroundTex
{
    ID3D11Texture2D* t;
    ID3D11ShaderResourceView* s;
    ID3D11UnorderedAccessView* u;
};
static GroundTex g_gGround = {}, g_gPrint = {}, g_gMeta = {}, g_gPrintF = {}, g_gTiles = {};
static GroundTex g_gTrample = {}, g_gTrampleF = {};   // grass bend: pressed amount (R32_UINT, atomic) + filterable copy
static ID3D11Texture2D* g_gAlbCopy = NULL;
static ID3D11ShaderResourceView* g_gAlbCopyS = NULL;
static ID3D11Texture2D* g_gNrmCopy = NULL;
static ID3D11ShaderResourceView* g_gNrmCopyS = NULL;
static ID3D11ShaderResourceView* g_gMatS = NULL;        // SRV on Fox's RT2 (material index), ground test 1
static ID3D11Resource* g_gMatRes = NULL;
static ID3D11Resource* g_gDepthRes = NULL;             // the depth the two views below were made on
static ID3D11ShaderResourceView* g_gDepthS = NULL;
static ID3D11ShaderResourceView* g_gStencilS = NULL;
static ID3D11Buffer* g_gScene = NULL;                  // copy of Fox's cPSScene (480 B)
static ID3D11Buffer* g_gCb = NULL;                     // cGround (b12)
static ID3D11ComputeShader* g_gCs[4] = { NULL, NULL, NULL, NULL };   // reset, contact, cell, under (contact from below)
// contact from below: Fox's two object-velocity VS (FINDINGS "DLAA resume": GBufferVelocity / GBufferMaskedVelocity)
static const uint64_t kGroundVelVs[2] = { 0xe2ecdca3ad9fbcdaull, 0x54e130fd55ad719full };
static ID3D11VertexShader* g_gVelVs[GROUND_TVS_SLOTS_EARLY] = {};
static int g_gVelVsMasked[GROUND_TVS_SLOTS_EARLY] = {};   // 1 = GBufferMaskedVelocity (alpha-cut: foliage)
static ID3D11Texture2D* g_gUnderTex = NULL;            // R32 typeless: D32 depth from below, read as R32_FLOAT
static ID3D11DepthStencilView* g_gUnderDsv = NULL;
static ID3D11ShaderResourceView* g_gUnderSrv = NULL;
static ID3D11Buffer* g_gUnderCb = NULL;                // Fox's cVSScene with rows 4..7 = from below x inverse view
static ID3D11DepthStencilState* g_gUnderDss = NULL;
static volatile LONG g_gUnderLive = 0;                 // latched once a frame at the camera-velocity draw
static volatile LONG g_gUnderDraws = 0;                // replays since the last footprint frame
static volatile LONG g_gUnderPrepFrame = -1;           // footprint frame number the map was cleared for
static float g_gUnderOrigin[3] = { 0.0f, 0.0f, 0.0f }; // origin cell x, z and lowest height of this frame's map
static volatile LONG g_gUnderTotal = 0;
static LONG g_gUnderUsed = 0, g_gUnderUnused = 0;   // footprint frames with / without this frame's map (per log window)
static double g_gUnderLogT = -100.0;
static ID3D11VertexShader* g_gVs = NULL;
static ID3D11PixelShader* g_gPs = NULL;
static ID3D11SamplerState* g_gSmp[3] = { NULL, NULL, NULL };   // linear wrap, point clamp, point wrap
// Fox's terrain tables, taken at a terrain colour draw (amendment 5): PS t4 tile map, t6 weight map, t7 select map,
// t8 layer -> class; copies of its cPSMaterial (b4) and cVSObject (b5)
static ID3D11ShaderResourceView* g_gTerrSrv[4] = { NULL, NULL, NULL, NULL };
static ID3D11Buffer* g_gTerrPsCb = NULL;   // 64 B
static ID3D11Buffer* g_gTerrVsCb = NULL;   // 208 B
static volatile LONG g_gTerrSeen = 0;
static ID3D11RasterizerState* g_gRs = NULL;
// road mask: alpha = max over Fox's terrain decals of their opacity this frame (RGBA8, screen size)
static ID3D11Texture2D* g_gRoadTex = NULL;
static ID3D11RenderTargetView* g_gRoadRtv = NULL;
static ID3D11ShaderResourceView* g_gRoadSrv = NULL;
static ID3D11BlendState* g_gRoadBlend = NULL;
static volatile LONG g_gRoadDraws = 0;       // decal replays since the last footprint frame
static volatile LONG g_gRoadNeedClear = 1;   // the mask holds stale content
struct GroundDssClone
{
    ID3D11DepthStencilState* fox;
    ID3D11DepthStencilState* ours;
};
static GroundDssClone g_gDss[16] = {};
// Fox's terrain vertex shaders (FINDINGS "Terrain vertex shaders ported"): colour pass (PackedMaterial, _Near) and
// depth pre-pass / sun shadow (Depth, Shadow). Every instance Fox creates is kept.
static const uint64_t kGroundTerrainVsBase[2] = { 0x63e7f14d2ee6a980ull, 0x71a334cc21c89253ull };
static const uint64_t kGroundTerrainVsDepth[2] = { 0xd5c49820e663fd0eull, 0x0ea35b0afe76650bull };
#define GROUND_TVS_SLOTS 8
static ID3D11VertexShader* g_gTerrainVsBase[GROUND_TVS_SLOTS] = {};
static ID3D11VertexShader* g_gTerrainVsDepth[GROUND_TVS_SLOTS] = {};
static int g_gTerrainVsShadow[GROUND_TVS_SLOTS] = {};   // the depth-variant slot is NewTerrain_Shadow_vs (sun shadow)
// our stages (ground_terrain_vs.hlsl with TERRAIN_TESS): [0] colour variant, [1] depth variant
static ID3D11VertexShader* g_gTessVs[2] = { NULL, NULL };
static ID3D11HullShader* g_gTessHs[2] = { NULL, NULL };
static ID3D11DomainShader* g_gTessDs[2] = { NULL, NULL };
static int g_gTessReady = 0;
static int g_gTessFailed = 0;
static volatile LONG g_gTessLive = 0;      // latched once a frame at the camera-velocity draw: the next frame's depth
                                          // pre-pass and colour pass must both take our path or both Fox's (EQUAL test)
static volatile LONG g_gTessDraws = 0;     // terrain draws routed through our stages (log)
// ground relief (ADR-0054)
struct GroundReliefParams   // cRelief (b11) in ground_terrain_vs.hlsl and ground_terrain_ps.hlsl: keep in step
{
    float rl0[4];        // eye xyz, geometry live
    float rl1[4];        // near, far, finest edge, edge per metre
    float rl2[4];        // strength, relief texels per period, deepest carve / highest bump, debug
    float afgh[16], mafr[16];
    float rl3[4];        // parallax: Fox's projectionParam.xy, 1 / viewport size
    float rl4[4];        // parallax live, steps, sideways travel cap; balance
    float rl5[4];        // road mask: window origin x, z (m), window size (m), live
    float lift[16];      // per layer: balance x top x sigma (texels)
    float rl6[4];        // geometry + parallax detail (amendment 4): live
};
static ID3D11ShaderResourceView* g_gReliefAtlas = NULL;   // Fox's terrain normal atlas (PS t1), refreshed at terrain draws
static ID3D11ShaderResourceView* g_gReliefFrom = NULL;    // the atlas the relief array holds (compare only: the reference
                                                         // above keeps it alive while it is the current one)
static ReliefGpu g_gReliefGpu = {};
static ID3D11Buffer* g_gReliefCb = NULL;
static ID3D11Buffer* g_gReliefCbOff = NULL;   // all zero: relief off (the sun-shadow pass)
static UINT g_gReliefLayer = 0;            // next layer to build; RELIEF_BUILT_LAYERS + 1 = built
static float g_gReliefBuiltWith[4] = {};   // slope max, cutoff, top, soft of the array (a change rebuilds it)
static int g_gReliefReady = 0;             // shaders + constant buffer
static int g_gReliefFailed = 0;
static double g_gReliefT0 = 0.0;
// Read-backs (2026-10-21). Fox records the footprint frame on a deferred context, where Map(READ) always fails: no
// "sigma per layer" line ever reached the log, so the lift stayed 0 (carve only) and the fingerprints never came back.
// The copy into a staging resource is recorded there; ground_after_execute maps it on the immediate context once the
// frame's command lists have surely run (GROUND_RB_FRAMES footprint frames later); the data then waits in `cpu`.
#define GROUND_RB_FRAMES 6
struct GroundReadback
{
    ID3D11Resource* st;      // staging buffer or 2D texture
    UINT rowBytes, rows;     // bytes kept per row (a buffer: one row)
    LONG frame;              // footprint frame of the copy
    volatile LONG state;     // 0 free, 1 copy recorded, 2 due (mapped on the immediate context), 3 data in cpu
    unsigned char* cpu;
};
static GroundReadback g_gRbStats = {};      // the sigmas of a build (log + lift)
static int g_gReliefGen = 0;                // build number: a late read of an older build is dropped
static int g_gRbStatsGen = -1;
static int g_gReliefStatsAgain = 0;         // a finished build waits for the stats slot
static volatile LONG g_gReliefLive = 0;      // the relief was live in the last latched frame (log / menu): 1 geometry, 2 parallax
static volatile LONG g_gReliefLiveFrames = 0;   // footprint frames in a row with the relief live (snapshot hold); 0 when idle
static float g_gReliefSigma[16] = {};        // per layer (texels), read back after a build (0 until then: carve only)
// Amendment 3 (2026-10-20, human at an Afghanistan river: its cobbles are terrain layer 14, which in the field capture's
// atlas is dark soil): Fox can rewrite atlas layers in place, so each layer's fingerprint (cs_probe) is kept from its
// build and compared every 120 footprint frames; a layer that changed is rebuilt (one per frame).
static float g_gReliefRef[RELIEF_LAYERS] = {};
static UINT g_gReliefRefOk = 0;      // bit per layer: fingerprint known
static UINT g_gReliefDirty = 0;      // bit per layer: changed since its build
static UINT g_gReliefRebuilt = 0;    // layers rebuilt in the current round (mips + sigmas once it ends)
struct GroundProbeSlot
{
    GroundReadback rb;  // the fingerprints of every layer
    int kind;           // 0 none (or dropped by a new build), 1 = reference for `layer`, 2 = check against the references
    int layer;
};
static GroundProbeSlot g_gReliefProbe[4] = {};
static int g_gReliefSigmaOk = 0;
// parallax (amendment 1): our port of Fox's two terrain pixel shaders with the march (ground_terrain_ps.hlsl)
// [0] Near (b712...), [1] far (4ee9...); [2] [3] the same with RELIEF_POM_DETAIL (amendment 4: the geometry mode's PS)
static ID3D11PixelShader* g_gPomPs[4] = { NULL, NULL, NULL, NULL };
static int g_gPomReady = 0;
static int g_gPomFailed = 0;
static int g_gPomDetailReady = 0;
static int g_gPomDetailFailed = 0;
static volatile LONG g_gPomLive = 0;          // latched once a frame with the tessellation switch
static volatile LONG g_gPomDetailLive = 0;    // the same for the detail shaders on the tessellated ground
static volatile LONG g_gPomDraws = 0;
static int g_gTerrainPsFar[GROUND_TERRAIN_SLOTS] = {};   // which captured terrain PS is the far one
// road mask from above (amendment 1): Fox's road decals drawn again with an orthographic camera over a world window
#define GROUND_ROADTOP_N 1024
#define GROUND_ROADTOP_CELL 0.05f             // m per texel: 51.2 m window round the camera
static ID3D11Texture2D* g_gRoadTopTex = NULL;
static ID3D11RenderTargetView* g_gRoadTopRtv = NULL;
static ID3D11ShaderResourceView* g_gRoadTopSrv = NULL;
static ID3D11Buffer* g_gRoadTopCb = NULL;     // Fox's cVSScene with rows 4..7 = from above x inverse view
static ID3D11RasterizerState* g_gRoadTopRs = NULL;
static ID3D11DepthStencilState* g_gRoadTopDss = NULL;
static ID3D11BlendState* g_gRoadTopBlend = NULL;
// each decal's clip planes (VS b7, camera clip space) moved into the top-down view on the GPU (cs_planes)
static ID3D11ComputeShader* g_gRoadPlanesCs = NULL;
static ID3D11Buffer* g_gRoadXfCb = NULL;          // the plane matrix of this frame (64 B)
static ID3D11Buffer* g_gRoadPlanesIn = NULL;      // copy of Fox's planes (raw, SRV)
static ID3D11ShaderResourceView* g_gRoadPlanesInS = NULL;
static ID3D11Buffer* g_gRoadPlanesOut = NULL;     // moved planes (raw, UAV)
static ID3D11UnorderedAccessView* g_gRoadPlanesOutU = NULL;
static ID3D11Buffer* g_gRoadPlanesCb = NULL;      // bound as VS b7 for the replay
static volatile LONG g_gRoadTopPrep = -1;     // footprint frame the mask was cleared for
static volatile LONG g_gRoadTopDraws = 0;     // decal replays since the last footprint frame
static float g_gRoadTopOrigin[2] = { 0.0f, 0.0f };
// road mask log (2026-10-21: the Afghanistan river pebbles get no relief, the rest of the ground does): every 5 s the
// mask round the camera is read back; which share of the near ground it flattens, and the decal draws by family
#define GROUND_ROADDIAG_R 120                   // texels: 6 m round the camera
static GroundReadback g_gRbRoad = {};
static double g_gRoadDiagT = 0.0;
static volatile LONG g_gRoadTopFam[2] = {};     // replays since the mask was cleared: NewTerrain_Decal, _DecalOrthogonal
static LONG g_gRoadDiagFam[2] = {};
static const uint64_t kGroundGrassVs = 0x1bd79dceb3e4db32ull;   // fox3ddf_fast_wave2_clone_vs (instanced grass)
static ID3D11VertexShader* g_gFoxGrassVs[GROUND_TVS_SLOTS] = {};
static ID3D11VertexShader* g_gGrassVs = NULL;   // ground_grass_vs.hlsl with GRASS_BEND
static int g_gGrassFailed = 0;
static volatile LONG g_gGrassLive = 0;      // latched once a frame like the tessellation switch
static volatile LONG g_gGrassDraws = 0;
static int g_gReady = 0;
static int g_gFailed = 0;
static double g_gLastT = -1.0;
static LONG g_gFrames = 0;
static double g_gLogT = -100.0;
static int g_gLoggedFirst = 0;
static int g_gWarnedNoRtv = 0;
// Idle above this camera height (amendment 3, 2026-10-13): the ACC sits at eye y ~1198 m, where there is no ground to
// print; with footprints running there the deploy never finished (0 of 6, STATE "Footprints"). Idle = no passes and
// no references held on Fox's G-buffer / depth, so Fox can tear its targets down for the mission load.
static float g_gIdleAbove = 1150.0f;   // m (0 = never idle)
static int g_gIdle = 0;

struct GroundParams
{
    float g0[4], g1[4], g2[4], g3[4], g4[4], g5[4], g6[4], g7[4], g8[4];
    float layAfgh[16], layMafr[16];
    float soft[256];
};

static void ground_ini_line(const char* line, const char* val)
{
    float f = (float)atof(val);
    int i = atoi(val);
    if (strstr(line, "relief"))   // ADR-0054 (first: the generic keys below would match parts of these)
    {
        if (strstr(line, "relief_strength")) g_gReliefStrength = f;
        else if (strstr(line, "relief_near")) g_gReliefNear = f;
        else if (strstr(line, "relief_far")) g_gReliefFar = f;
        else if (strstr(line, "relief_edge_per_m")) g_gReliefEdgePerM = f;
        else if (strstr(line, "relief_edge")) g_gReliefEdge = f;
        else if (strstr(line, "relief_max")) g_gReliefMax = f;
        else if (strstr(line, "relief_slope_max")) g_gReliefSlope = f;
        else if (strstr(line, "relief_cutoff")) g_gReliefCutoff = f;
        else if (strstr(line, "relief_top")) g_gReliefTop = f;
        else if (strstr(line, "relief_soft")) g_gReliefSoft = f;
        else if (strstr(line, "relief_debug")) g_gReliefDebug = i;
        else if (strstr(line, "relief_balance")) g_gReliefBalance = f;
        else if (strstr(line, "relief_pom_steps")) g_gReliefPomSteps = f;
        else if (strstr(line, "relief_pom_travel")) g_gReliefPomTravel = f;
        else if (strstr(line, "relief_tess_detail")) g_gReliefTessDetail = i != 0;
        else if (strstr(line, "relief_tech"))
        {
            g_gReliefTech = i == 2 ? 2 : 1;
            if (g_gRelief) g_gReliefTech = g_gRelief;   // the mode that is on wins, whichever line comes first
        }
        else if (strstr(line, "relief_afgh") || strstr(line, "relief_mafr"))
        {
            float* dst = strstr(line, "relief_afgh") ? g_gReliefAfgh : g_gReliefMafr;
            const char* q = val;
            for (int k = 0; k < 16 && *q; ++k)
            {
                while (*q == ' ' || *q == ',' || *q == '\t') ++q;
                if (*q == 0 || *q == '\n' || *q == '\r') break;
                dst[k] = (float)atof(q);
                while (*q && *q != ',') ++q;
            }
        }
        else
        {
            g_gRelief = i < 0 ? 0 : (i > 2 ? 2 : i);
            if (g_gRelief) g_gReliefTech = g_gRelief;
        }
        return;
    }
    if (strstr(line, "enable")) g_groundEnable = i != 0;
    else if (strstr(line, "footprints")) g_groundOn = i != 0;
    else if (strstr(line, "cell_size")) g_gCell = f;
    else if (strstr(line, "range")) g_gRange = f;
    else if (strstr(line, "contact_height")) g_gContactH = f;
    else if (strstr(line, "below_ground")) g_gBelow = f;
    else if (strstr(line, "print_depth")) g_gDepth = f;
    else if (strstr(line, "recover_seconds")) g_gFade = f;
    else if (strstr(line, "rim")) g_gRim = f;
    else if (strstr(line, "bump")) g_gBump = f;
    else if (strstr(line, "compact")) g_gCompact = f;
    else if (strstr(line, "parallax_steps")) g_gSteps = i;
    else if (strstr(line, "debug")) g_gDebug = i;
    else if (strstr(line, "ground_test")) g_gTest = i;
    else if (strstr(line, "block_height")) g_gBlockH = f;
    else if (strstr(line, "idle_above")) g_gIdleAbove = f;
    else if (strstr(line, "softness"))
    {
        // index:value pairs; the five known indices go to their sliders, the rest to the extra table
        const char* p = val;
        while (*p)
        {
            while (*p == ' ' || *p == ',' || *p == '	') ++p;
            if (*p < '0' || *p > '9') break;
            int m = atoi(p);
            while (*p >= '0' && *p <= '9') ++p;
            if (*p != ':') break;
            float v = (float)atof(++p);
            while (*p && *p != ',') ++p;
            if (m == 20) g_gSoftSand = v;
            else if (m == 21) g_gSoftSoil = v;
            else if (m == 19) g_gSoftRock = v;
            else if (m == 42) g_gSoftGrass = v;
            else if (m == 25) g_gSoftOther = v;
            else if (m >= 0 && m < 256) g_gSoftExtra[m] = v;
        }
    }
    else if (strstr(line, "soft_sand")) g_gSoftSand = f;
    else if (strstr(line, "soft_soil")) g_gSoftSoil = f;
    else if (strstr(line, "soft_rock")) g_gSoftRock = f;
    else if (strstr(line, "soft_grass")) g_gSoftGrass = f;
    else if (strstr(line, "soft_other")) g_gSoftOther = f;
    else if (strstr(line, "soft_road")) g_gSoftRoad = f;
    else if (strstr(line, "tess_edge")) g_gTessEdge = f;
    else if (strstr(line, "tessellation")) g_gTess = i != 0;
    else if (strstr(line, "grass_bend")) g_gGrass = i != 0;
    else if (strstr(line, "grass_angle")) g_gGrassAngle = f;
    else if (strstr(line, "grass_radius")) g_gGrassRadius = f;
    else if (strstr(line, "grass_recover")) g_gGrassRecover = f;
    else if (strstr(line, "terrain_layers")) g_gLayers = i != 0;
    else if (strstr(line, "layers_afgh") || strstr(line, "layers_mafr"))
    {
        float* dst = strstr(line, "layers_afgh") ? g_gLayerAfgh : g_gLayerMafr;
        const char* q = val;
        for (int k = 0; k < 16 && *q; ++k)
        {
            while (*q == ' ' || *q == ',' || *q == '\t') ++q;
            if (*q == 0 || *q == '\n' || *q == '\r') break;
            dst[k] = (float)atof(q);
            while (*q && *q != ',') ++q;
        }
    }
    else if (strstr(line, "body_height")) g_gLieHeight = f;
    else if (strstr(line, "body_press")) g_gLiePress = f;
    else if (strstr(line, "contact_from_below")) g_gUnder = i != 0;
}

static int ground_armed(void)
{
    return g_groundEnable;
}

// From HookCreatePixelShader (every Fox pixel shader).
static void ground_on_create_ps(ID3D11PixelShader* ps, uint64_t h)
{
    if (!ground_armed() || ps == NULL || g_inCreateMagenta)
    {
        return;
    }
    ID3D11PixelShader** slot = NULL;
    if (h == kGroundCamVelPs)
    {
        slot = g_gCamVelPs == NULL ? &g_gCamVelPs : NULL;
    }
    else if (h == kGroundDecalPs[0] || h == kGroundDecalPs[1] || h == kGroundDecalPs[2])
    {
        for (int i = 0; i < GROUND_DECAL_SLOTS && slot == NULL; ++i)
        {
            if (g_gDecalPs[i] == ps) return;
            if (g_gDecalPs[i] == NULL) slot = &g_gDecalPs[i];
        }
    }
    else if (h == kGroundTerrainPs[0] || h == kGroundTerrainPs[1])
    {
        // Fox may create the same shader more than once (one object per material / device state): keep them all
        for (int i = 0; i < GROUND_TERRAIN_SLOTS && slot == NULL; ++i)
        {
            if (g_gTerrainPs[i] == ps) return;
            if (g_gTerrainPs[i] == NULL) slot = &g_gTerrainPs[i];
        }
    }
    if (slot == NULL)
    {
        return;
    }
    ps->AddRef();
    *slot = ps;
    if (slot >= g_gDecalPs && slot < g_gDecalPs + GROUND_DECAL_SLOTS)
    {
        g_gDecalRoad[slot - g_gDecalPs] = h != kGroundDecalPs[2];
        g_gDecalFam[slot - g_gDecalPs] = h == kGroundDecalPs[0] ? 0 : (h == kGroundDecalPs[1] ? 1 : 2);
    }
    if (slot >= g_gTerrainPs && slot < g_gTerrainPs + GROUND_TERRAIN_SLOTS)
    {
        g_gTerrainPsFar[slot - g_gTerrainPs] = h == kGroundTerrainPs[0];
    }
    char line[96];
    sprintf_s(line, sizeof(line), "mgsvcs_core: ground captured PS %016llx", (unsigned long long)h);
    log_core(line);
}

// From the DrawIndexed hook: at Fox's terrain draws the three G-buffer targets are bound; keep them.
static void ground_note_gbuffer(ID3D11DeviceContext* ctx)
{
    if (!ground_armed() || g_gIdle || t_lastPsCtx != ctx || t_lastPs == NULL)
    {
        return;
    }
    int terrain = 0;
    for (int i = 0; i < GROUND_TERRAIN_SLOTS && g_gTerrainPs[i] != NULL; ++i)
    {
        terrain |= t_lastPs == g_gTerrainPs[i];
    }
    if (!terrain)
    {
        return;
    }
    InterlockedIncrement(&g_gGbufDraws);
    // relief (ADR-0054): Fox's terrain normal atlas (PS t1), the source of the height build
    if (g_gRelief)
    {
        ID3D11ShaderResourceView* nrm = NULL;
        ctx->PSGetShaderResources(1, 1, &nrm);
        if (nrm != NULL && nrm != g_gReliefAtlas)
        {
            AcquireSRWLockExclusive(&g_groundLock);
            ground_rel(g_gReliefAtlas);
            g_gReliefAtlas = nrm;
            nrm = NULL;   // reference moves to the global
            ReleaseSRWLockExclusive(&g_groundLock);
        }
        ground_rel(nrm);
    }
    // terrain tables for the layer lookup (amendment 5) and the relief's layer blend: the four PS textures, refreshed
    // when they change; the constants copied on the GPU (identical for every patch of a map, FINDINGS "Terrain layers")
    if ((g_gLayers || g_gRelief) && g_gTerrPsCb != NULL && g_gTerrVsCb != NULL)
    {
        ID3D11ShaderResourceView* t[5] = {};
        ctx->PSGetShaderResources(4, 5, t);   // t4 .. t8
        ID3D11ShaderResourceView* want[4] = { t[0], t[2], t[3], t[4] };
        if (want[0] != NULL && want[1] != NULL && want[2] != NULL && want[3] != NULL &&
            (want[0] != g_gTerrSrv[0] || want[1] != g_gTerrSrv[1] || want[2] != g_gTerrSrv[2] || want[3] != g_gTerrSrv[3]))
        {
            AcquireSRWLockExclusive(&g_groundLock);
            for (int i = 0; i < 4; ++i)
            {
                ground_rel(g_gTerrSrv[i]);
                g_gTerrSrv[i] = want[i];
                want[i]->AddRef();
            }
            ReleaseSRWLockExclusive(&g_groundLock);
        }
        for (int i = 0; i < 5; ++i) ground_rel(t[i]);
        ID3D11Buffer* pcb = NULL;
        ID3D11Buffer* vcb = NULL;
        UINT pF = 0, pN = 0, vF = 0, vN = 0;
        ID3D11DeviceContext1* c1 = NULL;
        if (SUCCEEDED(ctx->QueryInterface(__uuidof(ID3D11DeviceContext1), (void**)&c1)) && c1 != NULL)
        {
            c1->PSGetConstantBuffers1(4, 1, &pcb, &pF, &pN);
            c1->VSGetConstantBuffers1(5, 1, &vcb, &vF, &vN);
            c1->Release();
        }
        if (pcb != NULL && vcb != NULL)
        {
            D3D11_BUFFER_DESC pd = {}, vd = {};
            pcb->GetDesc(&pd);
            vcb->GetDesc(&vd);
            if (pd.ByteWidth >= pF * 16 + 64 && vd.ByteWidth >= vF * 16 + 208)
            {
                D3D11_BOX bp = { pF * 16, 0, 0, pF * 16 + 64, 1, 1 };
                D3D11_BOX bv = { vF * 16, 0, 0, vF * 16 + 208, 1, 1 };
                ctx->CopySubresourceRegion(g_gTerrPsCb, 0, 0, 0, 0, pcb, 0, &bp);
                ctx->CopySubresourceRegion(g_gTerrVsCb, 0, 0, 0, 0, vcb, 0, &bv);
                InterlockedExchange(&g_gTerrSeen, 1);
            }
        }
        ground_rel(pcb);
        ground_rel(vcb);
    }
    ID3D11RenderTargetView* rtv[3] = { NULL, NULL, NULL };
    ctx->OMGetRenderTargets(3, rtv, NULL);
    if (rtv[0] != NULL && rtv[1] != NULL && rtv[2] != NULL &&
        (rtv[0] != g_gRtv[0] || rtv[1] != g_gRtv[1] || rtv[2] != g_gRtv[2]))
    {
        AcquireSRWLockExclusive(&g_groundLock);
        for (int i = 0; i < 3; ++i)
        {
            if (g_gRtv[i] != NULL) g_gRtv[i]->Release();
            g_gRtv[i] = rtv[i];
            rtv[i] = NULL;   // reference moves to the global
        }
        ReleaseSRWLockExclusive(&g_groundLock);
    }
    for (int i = 0; i < 3; ++i)
    {
        if (rtv[i] != NULL) rtv[i]->Release();
    }
}

// Road mask (amendment 2): Fox paints roads, paths and pads as terrain decals that keep the terrain's material index
// (their RT2 write mask is rg), so the ground test alone calls a road "sand". After each Fox decal draw we draw it once
// more, same state, into our mask with only alpha written as max(mask, decal opacity o0.a). Depth writes are off for
// the replay (a clone of Fox's depth state); everything else is Fox's.
static int ground_is_decal(ID3D11PixelShader* ps)
{
    for (int i = 0; i < GROUND_DECAL_SLOTS && g_gDecalPs[i] != NULL; ++i)
    {
        if (g_gDecalPs[i] == ps) return 1;
    }
    return 0;
}

static ID3D11DepthStencilState* ground_dss_nowrite(ID3D11Device* dev, ID3D11DepthStencilState* fox)
{
    if (fox == NULL)
    {
        return NULL;
    }
    AcquireSRWLockExclusive(&g_groundLock);
    ID3D11DepthStencilState* out = NULL;
    int freeSlot = -1;
    for (int i = 0; i < 16; ++i)
    {
        if (g_gDss[i].fox == fox) { out = g_gDss[i].ours; break; }
        if (g_gDss[i].fox == NULL && freeSlot < 0) freeSlot = i;
    }
    if (out == NULL && freeSlot >= 0)
    {
        D3D11_DEPTH_STENCIL_DESC d = {};
        fox->GetDesc(&d);
        d.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ZERO;
        d.StencilWriteMask = 0;
        if (SUCCEEDED(dev->CreateDepthStencilState(&d, &out)))
        {
            fox->AddRef();
            g_gDss[freeSlot].fox = fox;
            g_gDss[freeSlot].ours = out;
        }
    }
    ReleaseSRWLockExclusive(&g_groundLock);
    return out;
}

// Mask sized like Fox's RT0 (made at the first decal draw, while the decal's targets are bound).
static int ground_road_mask(ID3D11Device* dev, ID3D11RenderTargetView* rt0)
{
    ID3D11Resource* r = NULL;
    rt0->GetResource(&r);
    if (r == NULL)
    {
        return 0;
    }
    D3D11_TEXTURE2D_DESC fd = {};
    static_cast<ID3D11Texture2D*>(r)->GetDesc(&fd);
    r->Release();
    AcquireSRWLockExclusive(&g_groundLock);
    if (g_gRoadTex != NULL)
    {
        D3D11_TEXTURE2D_DESC md = {};
        g_gRoadTex->GetDesc(&md);
        if (md.Width != fd.Width || md.Height != fd.Height)
        {
            ground_rel(g_gRoadSrv);
            ground_rel(g_gRoadRtv);
            ground_rel(g_gRoadTex);
        }
    }
    if (g_gRoadTex == NULL)
    {
        D3D11_TEXTURE2D_DESC d = {};
        d.Width = fd.Width;
        d.Height = fd.Height;
        d.MipLevels = 1;
        d.ArraySize = 1;
        d.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
        d.SampleDesc.Count = 1;
        d.Usage = D3D11_USAGE_DEFAULT;
        d.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
        if (FAILED(dev->CreateTexture2D(&d, NULL, &g_gRoadTex)) || FAILED(dev->CreateRenderTargetView(g_gRoadTex, NULL, &g_gRoadRtv)) ||
            FAILED(dev->CreateShaderResourceView(g_gRoadTex, NULL, &g_gRoadSrv)))
        {
            ground_rel(g_gRoadSrv);
            ground_rel(g_gRoadRtv);
            ground_rel(g_gRoadTex);
        }
        InterlockedExchange(&g_gRoadNeedClear, 1);
    }
    if (g_gRoadBlend == NULL)
    {
        D3D11_BLEND_DESC b = {};
        b.RenderTarget[0].BlendEnable = TRUE;
        b.RenderTarget[0].SrcBlend = D3D11_BLEND_ONE;
        b.RenderTarget[0].DestBlend = D3D11_BLEND_ONE;
        b.RenderTarget[0].BlendOp = D3D11_BLEND_OP_MAX;
        b.RenderTarget[0].SrcBlendAlpha = D3D11_BLEND_ONE;
        b.RenderTarget[0].DestBlendAlpha = D3D11_BLEND_ONE;
        b.RenderTarget[0].BlendOpAlpha = D3D11_BLEND_OP_MAX;
        b.RenderTarget[0].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALPHA;
        dev->CreateBlendState(&b, &g_gRoadBlend);
    }
    int ok = g_gRoadRtv != NULL && g_gRoadBlend != NULL;
    ReleaseSRWLockExclusive(&g_groundLock);
    return ok;
}

// Relief road mask (ADR-0054 amendment 1): after Fox's road decal draw, the same draw from above into the mask (Fox's
// VS and PS; our scene constants, target, viewport, rasterizer, no depth; alpha = max opacity). The first one of a
// frame clears the mask and builds the constants from the CPU copy of Fox's scene upload (load_scene_upload).
static void ground_decal_top(ID3D11DeviceContext* ctx, void* fn, int instanced, UINT count, UINT instances, UINT start,
    INT base, UINT startInstance)
{
    if (g_gRelief != 1 || g_gReliefBalance <= 0.0f || g_gRoadTopRtv == NULL || g_gIdle || fn == NULL)
    {
        return;
    }
    int road = 0, fam = 0;
    for (int i = 0; i < GROUND_DECAL_SLOTS && g_gDecalPs[i] != NULL; ++i)
    {
        if (g_gDecalPs[i] == t_lastPs && g_gDecalRoad[i])
        {
            road = 1;
            fam = g_gDecalFam[i] == 1 ? 1 : 0;
        }
    }
    if (!road)
    {
        return;
    }
    ID3D11DeviceContext1* c1 = NULL;
    if (FAILED(ctx->QueryInterface(__uuidof(ID3D11DeviceContext1), (void**)&c1)) || c1 == NULL)
    {
        return;
    }
    ID3D11Buffer* scene = NULL;
    UINT sF = 0, sN = 0;
    c1->VSGetConstantBuffers1(2, 1, &scene, &sF, &sN);
    LONG frame = g_gFrames;   // footprint frames are counted at the camera-velocity draw, after the decals
    if (g_gRoadTopPrep != frame)
    {
        float r[kSceneCbBytes / 4];
        int got = scene != NULL && sF == 0 && (load_scene_upload(ctx, scene, r) || load_scene_upload_any(scene, r));
        if (!got)
        {
            ground_rel(scene);
            c1->Release();
            return;
        }
        float x0 = (floorf(r[80] / GROUND_ROADTOP_CELL) - GROUND_ROADTOP_N / 2) * GROUND_ROADTOP_CELL;
        float z0 = (floorf(r[82] / GROUND_ROADTOP_CELL) - GROUND_ROADTOP_N / 2) * GROUND_ROADTOP_CELL;
        float rows[16], xf[16];
        if (!relief_roadtop_matrices(r, x0, z0, GROUND_ROADTOP_N * GROUND_ROADTOP_CELL, rows, xf))
        {
            ground_rel(scene);
            c1->Release();
            return;
        }
        memcpy(r + 16, rows, sizeof(rows));   // rows 4..7
        ctx->UpdateSubresource(g_gRoadTopCb, 0, NULL, r, 0, 0);
        ctx->UpdateSubresource(g_gRoadXfCb, 0, NULL, xf, 0, 0);
        const float zero[4] = { 0.0f, 0.0f, 0.0f, 0.0f };
        ctx->ClearRenderTargetView(g_gRoadTopRtv, zero);
        g_gRoadTopOrigin[0] = x0;
        g_gRoadTopOrigin[1] = z0;
        InterlockedExchange(&g_gRoadTopDraws, 0);
        InterlockedExchange(&g_gRoadTopFam[0], 0);
        InterlockedExchange(&g_gRoadTopFam[1], 0);
        InterlockedExchange(&g_gRoadTopPrep, frame);
    }
    ID3D11RenderTargetView* rtv[8] = {};
    ID3D11DepthStencilView* dsv = NULL;
    ctx->OMGetRenderTargets(8, rtv, &dsv);
    D3D11_VIEWPORT vp[D3D11_VIEWPORT_AND_SCISSORRECT_OBJECT_COUNT_PER_PIPELINE];
    UINT nvp = D3D11_VIEWPORT_AND_SCISSORRECT_OBJECT_COUNT_PER_PIPELINE;
    ctx->RSGetViewports(&nvp, vp);
    ID3D11RasterizerState* rs = NULL;
    ctx->RSGetState(&rs);
    ID3D11DepthStencilState* dss = NULL;
    UINT sref = 0;
    ctx->OMGetDepthStencilState(&dss, &sref);
    ID3D11BlendState* bs = NULL;
    float bf[4] = { 0.0f, 0.0f, 0.0f, 0.0f };
    UINT sm = 0;
    ctx->OMGetBlendState(&bs, bf, &sm);

    // Fox's clip planes of this decal (VS b7, a range of a larger buffer) -> our top-down clip space (cs_planes)
    ID3D11Buffer* b7 = NULL;
    UINT b7F = 0, b7N = 0;
    c1->VSGetConstantBuffers1(7, 1, &b7, &b7F, &b7N);
    if (b7 != NULL)
    {
        D3D11_BOX box = { b7F * 16, 0, 0, b7F * 16 + 64, 1, 1 };
        ctx->CopySubresourceRegion(g_gRoadPlanesIn, 0, 0, 0, 0, b7, 0, &box);
        ID3D11ComputeShader* oCs = NULL;
        ID3D11Buffer* oCb = NULL;
        ID3D11ShaderResourceView* oSrv = NULL;
        ID3D11UnorderedAccessView* oUav = NULL;
        ctx->CSGetShader(&oCs, NULL, NULL);
        ctx->CSGetConstantBuffers(1, 1, &oCb);
        ctx->CSGetShaderResources(2, 1, &oSrv);
        ctx->CSGetUnorderedAccessViews(3, 1, &oUav);
        ctx->CSSetShader(g_gRoadPlanesCs, NULL, 0);
        ctx->CSSetConstantBuffers(1, 1, &g_gRoadXfCb);
        ctx->CSSetShaderResources(2, 1, &g_gRoadPlanesInS);
        ctx->CSSetUnorderedAccessViews(3, 1, &g_gRoadPlanesOutU, NULL);
        ctx->Dispatch(1, 1, 1);
        ID3D11UnorderedAccessView* noU = NULL;
        ctx->CSSetUnorderedAccessViews(3, 1, &noU, NULL);
        ctx->CSSetShader(oCs, NULL, 0);
        ctx->CSSetConstantBuffers(1, 1, &oCb);
        ctx->CSSetShaderResources(2, 1, &oSrv);
        UINT keep = (UINT)-1;
        ctx->CSSetUnorderedAccessViews(3, 1, &oUav, &keep);
        ground_rel(oCs);
        ground_rel(oCb);
        ground_rel(oSrv);
        ground_rel(oUav);
        ctx->CopyResource(g_gRoadPlanesCb, g_gRoadPlanesOut);
        ctx->VSSetConstantBuffers(7, 1, &g_gRoadPlanesCb);
    }
    ctx->OMSetRenderTargets(1, &g_gRoadTopRtv, NULL);
    D3D11_VIEWPORT tv = { 0.0f, 0.0f, (float)GROUND_ROADTOP_N, (float)GROUND_ROADTOP_N, 0.0f, 1.0f };
    ctx->RSSetViewports(1, &tv);
    ctx->RSSetState(g_gRoadTopRs);
    ctx->OMSetDepthStencilState(g_gRoadTopDss, 0);
    ctx->OMSetBlendState(g_gRoadTopBlend, NULL, 0xffffffff);
    ctx->VSSetConstantBuffers(2, 1, &g_gRoadTopCb);
    if (instanced)
    {
        reinterpret_cast<DrawIndexedInstancedFn>(fn)(ctx, count, instances, start, base, startInstance);
    }
    else
    {
        reinterpret_cast<DrawIndexedFn>(fn)(ctx, count, start, base);
    }
    InterlockedIncrement(&g_gRoadTopDraws);
    InterlockedIncrement(&g_gRoadTopFam[fam]);

    if (scene != NULL) c1->VSSetConstantBuffers1(2, 1, &scene, &sF, &sN);
    else ctx->VSSetConstantBuffers(2, 1, &scene);
    if (b7 != NULL)
    {
        c1->VSSetConstantBuffers1(7, 1, &b7, &b7F, &b7N);
        ground_rel(b7);
    }
    ctx->OMSetRenderTargets(8, rtv, dsv);
    ctx->RSSetViewports(nvp, vp);
    ctx->RSSetState(rs);
    ctx->OMSetDepthStencilState(dss, sref);
    ctx->OMSetBlendState(bs, bf, sm);
    for (int i = 0; i < 8; ++i) ground_rel(rtv[i]);
    ground_rel(dsv);
    ground_rel(rs);
    ground_rel(dss);
    ground_rel(bs);
    ground_rel(scene);
    c1->Release();
}

// After Fox's own decal draw (DrawIndexed or DrawIndexedInstanced): the same draw into the road mask.
static void ground_decal_replay(ID3D11DeviceContext* ctx, void* fn, int instanced, UINT count, UINT instances, UINT start,
    INT base, UINT startInstance)
{
    if (!ground_armed() || g_gIdle || fn == NULL || t_lastPsCtx != ctx || t_lastPs == NULL || !ground_is_decal(t_lastPs))
    {
        return;
    }
    ground_decal_top(ctx, fn, instanced, count, instances, start, base, startInstance);   // relief (amendment 1)
    if (!g_groundOn)
    {
        return;
    }
    ID3D11RenderTargetView* rtv[8] = {};
    ID3D11DepthStencilView* dsv = NULL;
    ctx->OMGetRenderTargets(8, rtv, &dsv);
    ID3D11Device* dev = NULL;
    ctx->GetDevice(&dev);
    ID3D11BlendState* bs = NULL;
    float bf[4] = { 0.0f, 0.0f, 0.0f, 0.0f };
    UINT sm = 0;
    ID3D11DepthStencilState* dss = NULL;
    UINT sref = 0;
    ctx->OMGetBlendState(&bs, bf, &sm);
    ctx->OMGetDepthStencilState(&dss, &sref);
    if (dev != NULL && rtv[0] != NULL && ground_road_mask(dev, rtv[0]))
    {
        if (InterlockedExchange(&g_gRoadNeedClear, 0) != 0)
        {
            const float zero[4] = { 0.0f, 0.0f, 0.0f, 0.0f };
            ctx->ClearRenderTargetView(g_gRoadRtv, zero);
        }
        ID3D11DepthStencilState* ours = ground_dss_nowrite(dev, dss);
        ctx->OMSetRenderTargets(1, &g_gRoadRtv, dsv);
        ctx->OMSetBlendState(g_gRoadBlend, NULL, 0xffffffff);
        if (ours != NULL) ctx->OMSetDepthStencilState(ours, sref);
        {
            JitterScope jitter(ctx);
            if (instanced)
            {
                reinterpret_cast<DrawIndexedInstancedFn>(fn)(ctx, count, instances, start, base, startInstance);
            }
            else
            {
                reinterpret_cast<DrawIndexedFn>(fn)(ctx, count, start, base);
            }
        }
        InterlockedIncrement(&g_gRoadDraws);
        ctx->OMSetRenderTargets(8, rtv, dsv);
        ctx->OMSetBlendState(bs, bf, sm);
        ctx->OMSetDepthStencilState(dss, sref);
    }
    for (int i = 0; i < 8; ++i) ground_rel(rtv[i]);
    ground_rel(dsv);
    ground_rel(bs);
    ground_rel(dss);
    ground_rel(dev);
}

// From HookCreateVertexShader (every Fox vertex shader): keep the four terrain vertex shaders.
static void ground_on_create_vs(const void* bytecode, SIZE_T length, ID3D11VertexShader* vs)
{
    if (!ground_armed() || vs == NULL || bytecode == NULL || length == 0 || g_inCreateMagenta)
    {
        return;
    }
    uint64_t h = fnv1a64(bytecode, (size_t)length);
    ID3D11VertexShader** set = NULL;
    if (h == kGroundTerrainVsBase[0] || h == kGroundTerrainVsBase[1]) set = g_gTerrainVsBase;
    else if (h == kGroundGrassVs) set = g_gFoxGrassVs;
    else if (h == kGroundVelVs[0] || h == kGroundVelVs[1]) set = g_gVelVs;
    else if (h == kGroundTerrainVsDepth[0] || h == kGroundTerrainVsDepth[1]) set = g_gTerrainVsDepth;
    if (set == NULL)
    {
        return;
    }
    AcquireSRWLockExclusive(&g_groundLock);
    for (int i = 0; i < GROUND_TVS_SLOTS; ++i)
    {
        if (set[i] == vs) break;
        if (set[i] == NULL)
        {
            vs->AddRef();
            set[i] = vs;
            if (set == g_gVelVs) g_gVelVsMasked[i] = h == kGroundVelVs[1];
            if (set == g_gTerrainVsDepth) g_gTerrainVsShadow[i] = h == kGroundTerrainVsDepth[1];
            break;
        }
    }
    ReleaseSRWLockExclusive(&g_groundLock);
    char line[120];
    _snprintf_s(line, sizeof(line), _TRUNCATE, "mgsvcs_core: ground captured terrain VS %016llx", (unsigned long long)h);
    log_core(line);
}

// 0 = not a terrain VS, 1 = colour variant, 2 = depth pre-pass, 3 = sun shadow (both use the depth variant)
static int ground_terrain_kind(ID3D11VertexShader* vs)
{
    if (vs == NULL)
    {
        return 0;
    }
    for (int i = 0; i < GROUND_TVS_SLOTS && g_gTerrainVsBase[i] != NULL; ++i)
    {
        if (g_gTerrainVsBase[i] == vs) return 1;
    }
    for (int i = 0; i < GROUND_TVS_SLOTS && g_gTerrainVsDepth[i] != NULL; ++i)
    {
        if (g_gTerrainVsDepth[i] == vs) return g_gTerrainVsShadow[i] ? 3 : 2;
    }
    return 0;
}

// Our tessellation stages (both variants). Compiled at the first footprint frame after the switch is turned on.
static int ground_tess_prepare(ID3D11Device* dev)
{
    if (g_gTessReady || g_gTessFailed)
    {
        return g_gTessReady;
    }
    double t0 = water_now();
    int ok = 1;
    for (int v = 0; v < 2 && ok; ++v)
    {
        D3D_SHADER_MACRO m[3] = { { "TERRAIN_TESS", "1" }, { v ? "TERRAIN_DEPTH" : "TERRAIN_BASE", "1" }, { NULL, NULL } };
        ID3DBlob* vb = water_compile_entry("ground_terrain_vs.hlsl", "vs_5_0", m, "vs_cp");
        ID3DBlob* hb = water_compile_entry("ground_terrain_vs.hlsl", "hs_5_0", m, "hs_main");
        ID3DBlob* db = water_compile_entry("ground_terrain_vs.hlsl", "ds_5_0", m, "ds_main");
        g_inCreateMagenta = 1;
        if (vb != NULL) dev->CreateVertexShader(vb->GetBufferPointer(), vb->GetBufferSize(), NULL, &g_gTessVs[v]);
        if (hb != NULL) dev->CreateHullShader(hb->GetBufferPointer(), hb->GetBufferSize(), NULL, &g_gTessHs[v]);
        if (db != NULL) dev->CreateDomainShader(db->GetBufferPointer(), db->GetBufferSize(), NULL, &g_gTessDs[v]);
        g_inCreateMagenta = 0;
        if (vb != NULL) vb->Release();
        if (hb != NULL) hb->Release();
        if (db != NULL) db->Release();
        ok = g_gTessVs[v] != NULL && g_gTessHs[v] != NULL && g_gTessDs[v] != NULL;
    }
    char line[200];
    _snprintf_s(line, sizeof(line), _TRUNCATE, "mgsvcs_core: ground tessellation %s in %.0f ms",
        ok ? "ready" : "FAILED, prints stay flat (normals only)", (water_now() - t0) * 1000.0);
    log_core(line);
    water_log_compiles("ground tessellation");
    if (ok) g_gTessReady = 1;
    else g_gTessFailed = 1;
    return g_gTessReady;
}

// ---------------------------------------------------------------- ground relief (ADR-0054)
// The five build shaders and the relief constant buffer, at the first frame the switch is on.
static int ground_relief_prepare(ID3D11Device* dev)
{
    if (g_gReliefReady || g_gReliefFailed)
    {
        return g_gReliefReady;
    }
    double t0 = water_now();
    int ok = 1;
    for (int i = 0; i < RELIEF_CS_COUNT && ok; ++i)
    {
        ID3DBlob* b = water_compile_entry("ground_relief_cs.hlsl", "cs_5_0", NULL, kReliefEntries[i]);
        g_inCreateMagenta = 1;
        if (b != NULL) dev->CreateComputeShader(b->GetBufferPointer(), b->GetBufferSize(), NULL, &g_gReliefGpu.cs[i]);
        g_inCreateMagenta = 0;
        if (b != NULL) b->Release();
        ok = g_gReliefGpu.cs[i] != NULL;
    }
    if (ok)
    {
        D3D11_BUFFER_DESC bd = {};
        bd.ByteWidth = sizeof(GroundReliefParams);
        bd.Usage = D3D11_USAGE_DEFAULT;
        bd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
        ok = SUCCEEDED(dev->CreateBuffer(&bd, NULL, &g_gReliefCb));
        static GroundReliefParams zero = {};
        D3D11_SUBRESOURCE_DATA z = { &zero, 0, 0 };
        ok = ok && SUCCEEDED(dev->CreateBuffer(&bd, &z, &g_gReliefCbOff));
    }
    if (ok)   // road mask from above (amendment 1); without it the balance stays at carve only
    {
        D3D11_TEXTURE2D_DESC d = {};
        d.Width = GROUND_ROADTOP_N;
        d.Height = GROUND_ROADTOP_N;
        d.MipLevels = 1;
        d.ArraySize = 1;
        d.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
        d.SampleDesc.Count = 1;
        d.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
        D3D11_BUFFER_DESC bd = {};
        bd.ByteWidth = kSceneCbBytes;
        bd.Usage = D3D11_USAGE_DEFAULT;
        bd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
        D3D11_RASTERIZER_DESC rd = {};
        rd.FillMode = D3D11_FILL_SOLID;
        rd.CullMode = D3D11_CULL_NONE;   // seen from above the winding may flip; decals are one-sided sheets
        rd.DepthClipEnable = FALSE;
        D3D11_DEPTH_STENCIL_DESC dd = {};
        dd.DepthEnable = FALSE;
        dd.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ZERO;
        dd.DepthFunc = D3D11_COMPARISON_ALWAYS;
        D3D11_BLEND_DESC b = {};
        b.RenderTarget[0].BlendEnable = TRUE;
        b.RenderTarget[0].SrcBlend = D3D11_BLEND_ONE;
        b.RenderTarget[0].DestBlend = D3D11_BLEND_ONE;
        b.RenderTarget[0].BlendOp = D3D11_BLEND_OP_MAX;
        b.RenderTarget[0].SrcBlendAlpha = D3D11_BLEND_ONE;
        b.RenderTarget[0].DestBlendAlpha = D3D11_BLEND_ONE;
        b.RenderTarget[0].BlendOpAlpha = D3D11_BLEND_OP_MAX;
        b.RenderTarget[0].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALPHA;
        ID3DBlob* pb = water_compile_entry("ground_relief_cs.hlsl", "cs_5_0", NULL, "cs_planes");
        g_inCreateMagenta = 1;
        if (pb != NULL) dev->CreateComputeShader(pb->GetBufferPointer(), pb->GetBufferSize(), NULL, &g_gRoadPlanesCs);
        g_inCreateMagenta = 0;
        if (pb != NULL) pb->Release();
        D3D11_BUFFER_DESC c64 = {};
        c64.ByteWidth = 64;
        c64.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
        D3D11_BUFFER_DESC raw = {};
        raw.ByteWidth = 64;
        raw.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS;
        raw.MiscFlags = D3D11_RESOURCE_MISC_BUFFER_ALLOW_RAW_VIEWS;
        D3D11_SHADER_RESOURCE_VIEW_DESC rs = {};
        rs.Format = DXGI_FORMAT_R32_TYPELESS;
        rs.ViewDimension = D3D11_SRV_DIMENSION_BUFFEREX;
        rs.BufferEx.NumElements = 16;
        rs.BufferEx.Flags = D3D11_BUFFEREX_SRV_FLAG_RAW;
        D3D11_UNORDERED_ACCESS_VIEW_DESC ru = {};
        ru.Format = DXGI_FORMAT_R32_TYPELESS;
        ru.ViewDimension = D3D11_UAV_DIMENSION_BUFFER;
        ru.Buffer.NumElements = 16;
        ru.Buffer.Flags = D3D11_BUFFER_UAV_FLAG_RAW;
        int planes = g_gRoadPlanesCs != NULL && SUCCEEDED(dev->CreateBuffer(&c64, NULL, &g_gRoadXfCb)) &&
            SUCCEEDED(dev->CreateBuffer(&c64, NULL, &g_gRoadPlanesCb)) && SUCCEEDED(dev->CreateBuffer(&raw, NULL, &g_gRoadPlanesIn)) &&
            SUCCEEDED(dev->CreateBuffer(&raw, NULL, &g_gRoadPlanesOut)) &&
            SUCCEEDED(dev->CreateShaderResourceView(g_gRoadPlanesIn, &rs, &g_gRoadPlanesInS)) &&
            SUCCEEDED(dev->CreateUnorderedAccessView(g_gRoadPlanesOut, &ru, &g_gRoadPlanesOutU));
        int road = planes && SUCCEEDED(dev->CreateTexture2D(&d, NULL, &g_gRoadTopTex)) &&
            SUCCEEDED(dev->CreateRenderTargetView(g_gRoadTopTex, NULL, &g_gRoadTopRtv)) &&
            SUCCEEDED(dev->CreateShaderResourceView(g_gRoadTopTex, NULL, &g_gRoadTopSrv)) &&
            SUCCEEDED(dev->CreateBuffer(&bd, NULL, &g_gRoadTopCb)) && SUCCEEDED(dev->CreateRasterizerState(&rd, &g_gRoadTopRs)) &&
            SUCCEEDED(dev->CreateDepthStencilState(&dd, &g_gRoadTopDss)) && SUCCEEDED(dev->CreateBlendState(&b, &g_gRoadTopBlend));
        if (!road)
        {
            log_core("mgsvcs_core: ground relief road mask FAILED: bumps stay carve only (roads safe)");
            ground_rel(g_gRoadTopRtv);
            ground_rel(g_gRoadTopSrv);
            ground_rel(g_gRoadTopTex);
        }
    }
    char line[160];
    _snprintf_s(line, sizeof(line), _TRUNCATE, "mgsvcs_core: ground relief shaders %s in %.0f ms", ok ? "ready" : "FAILED (relief stays off)",
        (water_now() - t0) * 1000.0);
    log_core(line);
    water_log_compiles("ground relief");
    if (ok) g_gReliefReady = 1;
    else g_gReliefFailed = 1;
    return g_gReliefReady;
}

// Our two terrain pixel shaders with the march, at the first frame they are needed: detail 0 = the parallax mode,
// 1 = the geometry mode's detail march (amendment 4).
static int ground_pom_prepare(ID3D11Device* dev, int detail)
{
    int& ready = detail ? g_gPomDetailReady : g_gPomReady;
    int& failed = detail ? g_gPomDetailFailed : g_gPomFailed;
    if (ready || failed)
    {
        return ready;
    }
    double t0 = water_now();
    static const D3D_SHADER_MACRO mNear[] = { { "RELIEF_POM", "1" }, { NULL, NULL } };
    static const D3D_SHADER_MACRO mFar[] = { { "RELIEF_POM", "1" }, { "TERRAIN_FAR", "1" }, { NULL, NULL } };
    static const D3D_SHADER_MACRO mNearD[] = { { "RELIEF_POM", "1" }, { "RELIEF_POM_DETAIL", "1" }, { NULL, NULL } };
    static const D3D_SHADER_MACRO mFarD[] = { { "RELIEF_POM", "1" }, { "RELIEF_POM_DETAIL", "1" }, { "TERRAIN_FAR", "1" },
        { NULL, NULL } };
    for (int v = 0; v < 2; ++v)
    {
        const D3D_SHADER_MACRO* m = detail ? (v ? mFarD : mNearD) : (v ? mFar : mNear);
        ID3DBlob* b = water_compile_entry("ground_terrain_ps.hlsl", "ps_5_0", m, "ps_main");
        g_inCreateMagenta = 1;
        if (b != NULL) dev->CreatePixelShader(b->GetBufferPointer(), b->GetBufferSize(), NULL, &g_gPomPs[2 * detail + v]);
        g_inCreateMagenta = 0;
        if (b != NULL) b->Release();
    }
    int ok = g_gPomPs[2 * detail] != NULL && g_gPomPs[2 * detail + 1] != NULL;
    char line[160];
    _snprintf_s(line, sizeof(line), _TRUNCATE, "mgsvcs_core: ground relief %s shaders %s in %.0f ms", detail ? "detail" : "parallax",
        ok ? "ready" : (detail ? "FAILED (the geometry stays without detail)" : "FAILED (parallax stays off)"),
        (water_now() - t0) * 1000.0);
    log_core(line);
    water_log_compiles(detail ? "ground relief detail" : "ground relief parallax");
    if (ok) ready = 1;
    else failed = 1;
    return ready;
}

// Snapshot hold (mgsvcs_snapshot.h): the Fox frame switches the relief off, the ground goes idle and the build restarts
// (~0.4 s, longer than the 30 frames each mode runs: the 2026-10-21 09:45:40 ours frame still had Fox's flat ground,
// depth bit-identical on 97 % of the bank). With the relief on, the ours frame waits until it has been drawn a few frames.
static int ground_relief_settling(void)
{
    return g_gRelief != 0 && !g_gReliefFailed && g_gReliefLiveFrames < 3;
}

static int ground_relief_built(void)
{
    return g_gReliefReady && g_gReliefFrom != NULL && g_gReliefFrom == g_gReliefAtlas && g_gReliefLayer > RELIEF_BUILT_LAYERS;
}

// Read-back slots (see GroundReadback): staging made on first use, the copy recorded on the footprint frame's context,
// the Map on the immediate context (ground_after_execute), the data used on a later footprint frame.
static int ground_rb_buffer(ID3D11Device* dev, GroundReadback& r, UINT bytes)
{
    if (r.st != NULL) return 1;
    D3D11_BUFFER_DESC bd = {};
    bd.ByteWidth = bytes;
    bd.Usage = D3D11_USAGE_STAGING;
    bd.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    ID3D11Buffer* b = NULL;
    if (FAILED(dev->CreateBuffer(&bd, NULL, &b))) return 0;
    r.rowBytes = bytes;
    r.rows = 1;
    r.st = b;
    return 1;
}

static int ground_rb_texture(ID3D11Device* dev, GroundReadback& r, UINT w, UINT h, DXGI_FORMAT fmt, UINT texelBytes)
{
    if (r.st != NULL) return 1;
    D3D11_TEXTURE2D_DESC sd = {};
    sd.Width = w;
    sd.Height = h;
    sd.MipLevels = sd.ArraySize = 1;
    sd.Format = fmt;
    sd.SampleDesc.Count = 1;
    sd.Usage = D3D11_USAGE_STAGING;
    sd.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    ID3D11Texture2D* t = NULL;
    if (FAILED(dev->CreateTexture2D(&sd, NULL, &t))) return 0;
    r.rowBytes = w * texelBytes;
    r.rows = h;
    r.st = t;
    return 1;
}

static void ground_rb_copied(GroundReadback& r)
{
    r.frame = g_gFrames;
    InterlockedExchange(&r.state, 1);
}

static void ground_rb_tick(GroundReadback& r)
{
    if (r.state == 1 && g_gFrames - r.frame >= GROUND_RB_FRAMES)
    {
        InterlockedExchange(&r.state, 2);
    }
}

static const unsigned char* ground_rb_data(const GroundReadback& r)
{
    return r.state == 3 ? r.cpu : NULL;
}

static void ground_rb_release(GroundReadback& r)
{
    InterlockedExchange(&r.state, 0);
}

static void ground_rb_map(ID3D11DeviceContext* imm, GroundReadback& r)
{
    if (r.state != 2 || r.st == NULL)
    {
        return;
    }
    if (r.cpu == NULL)
    {
        r.cpu = (unsigned char*)malloc((size_t)r.rowBytes * r.rows);
        if (r.cpu == NULL) return;
    }
    D3D11_MAPPED_SUBRESOURCE m = {};
    if (FAILED(imm->Map(r.st, 0, D3D11_MAP_READ, D3D11_MAP_FLAG_DO_NOT_WAIT, &m)))
    {
        return;   // still drawing: the next ExecuteCommandList tries again
    }
    for (UINT y = 0; y < r.rows; ++y)
    {
        memcpy(r.cpu + (size_t)y * r.rowBytes, (const unsigned char*)m.pData + (size_t)y * m.RowPitch, r.rowBytes);
    }
    imm->Unmap(r.st, 0);
    InterlockedExchange(&r.state, 3);
}

// From HookExecuteCommandList: the due read-backs, on the immediate context only.
static void ground_after_execute(ID3D11DeviceContext* ctx)
{
    if (ctx == NULL || ctx->GetType() != D3D11_DEVICE_CONTEXT_IMMEDIATE)
    {
        return;
    }
    ground_rb_map(ctx, g_gRbStats);
    for (int k = 0; k < 4; ++k) ground_rb_map(ctx, g_gReliefProbe[k].rb);
    ground_rb_map(ctx, g_gRbRoad);
}

// One step of the build per footprint frame (inside ground_save / ground_restore: CS slots 0..2 are the saved ones; b0
// is put back by relief_build_layer): a new atlas (map, texture setting) or new build parameters start over; then one
// layer per frame (~2 ms on an RTX 4060 Laptop, tests/emu/run_relief_emu.bat), then the mips; the sigmas go to the log.
static void ground_relief_step(ID3D11DeviceContext* ctx, ID3D11Device* dev)
{
    AcquireSRWLockShared(&g_groundLock);
    ID3D11ShaderResourceView* atlas = g_gReliefAtlas;
    if (atlas != NULL) atlas->AddRef();
    ReleaseSRWLockShared(&g_groundLock);
    if (atlas == NULL)
    {
        return;
    }
    const float with[4] = { g_gReliefSlope, g_gReliefCutoff, g_gReliefTop, g_gReliefSoft };
    if (atlas != g_gReliefFrom || memcmp(with, g_gReliefBuiltWith, sizeof(with)) != 0)
    {
        ID3D11Resource* res = NULL;
        atlas->GetResource(&res);
        D3D11_TEXTURE2D_DESC td = {};
        if (res != NULL) static_cast<ID3D11Texture2D*>(res)->GetDesc(&td);
        ground_rel(res);
        int ok = 1;
        if (g_gReliefGpu.atlasW != td.Width || g_gReliefGpu.tex == NULL)
        {
            ok = relief_create(dev, g_gReliefGpu, td.Width, td.Height);
        }
        char line[200];
        if (ok)
        {
            relief_clear(ctx, g_gReliefGpu);
            _snprintf_s(line, sizeof(line), _TRUNCATE, "mgsvcs_core: ground relief building from Fox's normal atlas %ux%u (period %u "
                "texels, decim %u)", td.Width, td.Height, g_gReliefGpu.n, g_gReliefGpu.decim);
        }
        else
        {
            _snprintf_s(line, sizeof(line), _TRUNCATE, "mgsvcs_core: ground relief: atlas %ux%u (format %d) not the 4 x 4 layout, "
                "relief stays off", td.Width, td.Height, (int)td.Format);
        }
        log_core(line);
        g_gReliefFrom = atlas;
        memcpy(g_gReliefBuiltWith, with, sizeof(with));
        g_gReliefSigmaOk = 0;   // carve only until this build's sigmas are read back
        g_gReliefRefOk = 0;
        g_gReliefDirty = 0;
        g_gReliefRebuilt = 0;
        for (int k = 0; k < 4; ++k) g_gReliefProbe[k].kind = 0;   // reads in flight land and are dropped
        ++g_gReliefGen;
        g_gReliefLayer = ok ? 0 : RELIEF_BUILT_LAYERS + 1000;   // a bad atlas: never built (live stays off)
        g_gReliefT0 = water_now();
    }
    // fingerprints read back (GROUND_RB_FRAMES after their probe, mapped on the immediate context)
    for (int k = 0; k < 4; ++k)
    {
        GroundProbeSlot& sl = g_gReliefProbe[k];
        ground_rb_tick(sl.rb);
        const float* v = (const float*)ground_rb_data(sl.rb);
        if (v == NULL)
        {
            continue;
        }
        if (sl.kind == 1)
        {
            g_gReliefRef[sl.layer] = v[sl.layer];
            g_gReliefRefOk |= 1u << sl.layer;
        }
        else if (sl.kind == 2)
        {
            UINT changed = 0;
            for (int L = 0; L < RELIEF_BUILT_LAYERS; ++L)
            {
                const float ref = g_gReliefRef[L];
                if ((g_gReliefRefOk >> L & 1u) && fabsf(v[L] - ref) > 1e-3f * (fabsf(ref) > 1.0f ? fabsf(ref) : 1.0f))
                {
                    changed |= 1u << L;
                }
            }
            changed &= ~g_gReliefDirty;
            if (changed)
            {
                g_gReliefDirty |= changed;
                g_gReliefRefOk &= ~changed;
                char line[200];
                int n = _snprintf_s(line, sizeof(line), _TRUNCATE, "mgsvcs_core: ground relief: Fox rewrote atlas layer(s)");
                for (int L = 0; L < RELIEF_BUILT_LAYERS && n > 0 && n < (int)sizeof(line) - 6; ++L)
                {
                    if (changed >> L & 1u) n += _snprintf_s(line + n, sizeof(line) - n, _TRUNCATE, " %d", L);
                }
                if (n > 0 && n < (int)sizeof(line) - 16) _snprintf_s(line + n, sizeof(line) - n, _TRUNCATE, ", rebuilding");
                log_core(line);
            }
        }
        sl.kind = 0;
        ground_rb_release(sl.rb);
    }
    // a probe now, its fingerprints read later (kind 1 = the reference of a layer just built, 2 = a check)
    auto probe = [&](int kind, int layer) {
        int k = 0;
        while (k < 4 && g_gReliefProbe[k].rb.state != 0) ++k;
        if (k == 4 || g_gReliefGpu.probe == NULL) return;
        GroundProbeSlot& sl = g_gReliefProbe[k];
        if (!ground_rb_buffer(dev, sl.rb, RELIEF_LAYERS * 4)) return;
        relief_probe(ctx, g_gReliefGpu, atlas);
        ctx->CopyResource(sl.rb.st, g_gReliefGpu.probe);
        sl.kind = kind;
        sl.layer = layer;
        ground_rb_copied(sl.rb);
    };
    ReliefParams rp = { g_gReliefSlope, g_gReliefCutoff, g_gReliefTop, g_gReliefSoft };
    int finishNow = 0;
    if (g_gReliefLayer < RELIEF_BUILT_LAYERS)
    {
        relief_build_layer(ctx, g_gReliefGpu, atlas, g_gReliefLayer, rp);
        probe(1, (int)g_gReliefLayer);
        ++g_gReliefLayer;
    }
    else if (g_gReliefLayer == RELIEF_BUILT_LAYERS)
    {
        finishNow = 1;
        ++g_gReliefLayer;
        g_gReliefDirty = 0;
        char line[160];
        _snprintf_s(line, sizeof(line), _TRUNCATE, "mgsvcs_core: ground relief built (%d layers over %.2f s)", RELIEF_BUILT_LAYERS,
            water_now() - g_gReliefT0);
        log_core(line);
    }
    else if (g_gReliefLayer == RELIEF_BUILT_LAYERS + 1 && g_gReliefDirty != 0)
    {
        int L = 0;
        while (!(g_gReliefDirty >> L & 1u)) ++L;
        relief_build_layer(ctx, g_gReliefGpu, atlas, (UINT)L, rp);
        probe(1, L);
        g_gReliefDirty &= ~(1u << L);
        g_gReliefRebuilt |= 1u << L;
        if (g_gReliefDirty == 0)
        {
            finishNow = 1;
            char line[160];
            _snprintf_s(line, sizeof(line), _TRUNCATE, "mgsvcs_core: ground relief: rewritten layers rebuilt (mask 0x%04x)", g_gReliefRebuilt);
            log_core(line);
            g_gReliefRebuilt = 0;
        }
    }
    else if (g_gReliefLayer == RELIEF_BUILT_LAYERS + 1 && (g_gFrames % 120) == 0)
    {
        probe(2, 0);
    }
    if (finishNow)
    {
        relief_finish(ctx, g_gReliefGpu);
        g_gReliefStatsAgain = 1;
    }
    // the sigmas (lift + log): used once read back, if they belong to the current build
    ground_rb_tick(g_gRbStats);
    if (const unsigned char* sd = ground_rb_data(g_gRbStats))
    {
        if (g_gRbStatsGen == g_gReliefGen)
        {
            const float* s = (const float*)sd + RELIEF_MAXN;
            for (int k = 0; k < RELIEF_LAYERS; ++k) g_gReliefSigma[k] = k < RELIEF_BUILT_LAYERS ? s[k] : 0.0f;
            g_gReliefSigmaOk = 1;
            char line[400];
            int n = _snprintf_s(line, sizeof(line), _TRUNCATE, "mgsvcs_core: ground relief sigma per layer (texels of %u per repeat):",
                g_gReliefGpu.n);
            for (int k = 0; k < RELIEF_BUILT_LAYERS && n > 0 && n < (int)sizeof(line) - 8; ++k)
            {
                n += _snprintf_s(line + n, sizeof(line) - n, _TRUNCATE, " %.2f", s[k]);
            }
            log_core(line);
        }
        ground_rb_release(g_gRbStats);
    }
    // a copy not yet due is recorded again (the later copy wins); a slot being mapped waits a frame
    if (g_gReliefStatsAgain && g_gRbStats.state != 2 && ground_rb_buffer(dev, g_gRbStats, (RELIEF_MAXN + RELIEF_LAYERS) * 4))
    {
        ctx->CopyResource(g_gRbStats.st, g_gReliefGpu.part);
        g_gRbStatsGen = g_gReliefGen;
        ground_rb_copied(g_gRbStats);
        g_gReliefStatsAgain = 0;
    }
    atlas->Release();
}

// After Fox's references were dropped (ACC idle): the array stays, but the atlas must be seen again before it is used.
static void ground_relief_forget_atlas(void)
{
    AcquireSRWLockExclusive(&g_groundLock);
    ground_rel(g_gReliefAtlas);
    ReleaseSRWLockExclusive(&g_groundLock);
    g_gReliefFrom = NULL;
}

static int ground_is_grass(ID3D11VertexShader* vs)
{
    for (int i = 0; vs != NULL && i < GROUND_TVS_SLOTS && g_gFoxGrassVs[i] != NULL; ++i)
    {
        if (g_gFoxGrassVs[i] == vs) return 1;
    }
    return 0;
}

// A grass draw with our VS (Fox's port + the bend; same input and output signature, so Fox's input layout and pixel
// shader stay), our b12 / t5 / s0 on the VS stage, put back afterwards.
static int ground_grass_draw(ID3D11DeviceContext* ctx, void* fn, int instanced, UINT count, UINT instances, UINT start,
    INT base, UINT startInstance)
{
    ID3D11VertexShader* foxVs = t_lastVs;
    foxVs->AddRef();
    ID3D11Buffer* oCb = NULL;
    UINT oF = 0, oN = 0;
    ID3D11DeviceContext1* c1 = NULL;
    if (SUCCEEDED(ctx->QueryInterface(__uuidof(ID3D11DeviceContext1), (void**)&c1)) && c1 != NULL)
    {
        c1->VSGetConstantBuffers1(12, 1, &oCb, &oF, &oN);
    }
    else
    {
        ctx->VSGetConstantBuffers(12, 1, &oCb);
    }
    ID3D11ShaderResourceView* oSrv = NULL;
    ID3D11SamplerState* oSmp = NULL;
    ctx->VSGetShaderResources(5, 1, &oSrv);
    ctx->VSGetSamplers(0, 1, &oSmp);
    ctx->VSSetConstantBuffers(12, 1, &g_gCb);
    ctx->VSSetShaderResources(5, 1, &g_gTrampleF.s);
    ctx->VSSetSamplers(0, 1, &g_gSmp[0]);
    companion_alias(g_gGrassVs, foxVs);   // ADR-0070 am. 5: the add-on's ray-traced scene knows models by their VS
    ctx->VSSetShader(g_gGrassVs, NULL, 0);
    if (instanced)
    {
        reinterpret_cast<DrawIndexedInstancedFn>(fn)(ctx, count, instances, start, base, startInstance);
    }
    else
    {
        reinterpret_cast<DrawIndexedFn>(fn)(ctx, count, start, base);
    }
    InterlockedIncrement(&g_gGrassDraws);
    ctx->VSSetShader(foxVs, NULL, 0);
    if (oCb != NULL && c1 != NULL) c1->VSSetConstantBuffers1(12, 1, &oCb, &oF, &oN);
    else ctx->VSSetConstantBuffers(12, 1, &oCb);
    ctx->VSSetShaderResources(5, 1, &oSrv);
    ctx->VSSetSamplers(0, 1, &oSmp);
    ground_rel(oCb);
    ground_rel(oSrv);
    ground_rel(oSmp);
    ground_rel(foxVs);
    if (c1 != NULL) c1->Release();
    return 1;
}

// Parallax mode (amendment 1): at a terrain colour draw, Fox's terrain pixel shader -> our port with the march (same
// signature and Fox's own bindings), plus b11 cRelief, b13 the terrain VS object constants copy, t12 the relief array.
struct GroundPomSaved
{
    ID3D11PixelShader* ps;
    ID3D11Buffer* cb[2];
    UINT first[2], num[2];
    ID3D11ShaderResourceView* srv;
    int on;
};

static void ground_pom_bind(ID3D11DeviceContext* ctx, ID3D11DeviceContext1* c1, int v, GroundPomSaved& s)
{
    memset(&s, 0, sizeof(s));
    if (v < 0)
    {
        return;
    }
    s.on = 1;
    ctx->PSGetShader(&s.ps, NULL, NULL);
    static const UINT kSlots[2] = { 11, 13 };
    for (int k = 0; k < 2; ++k)
    {
        if (c1 != NULL) c1->PSGetConstantBuffers1(kSlots[k], 1, &s.cb[k], &s.first[k], &s.num[k]);
        else ctx->PSGetConstantBuffers(kSlots[k], 1, &s.cb[k]);
    }
    ctx->PSGetShaderResources(12, 1, &s.srv);
    ctx->PSSetShader(g_gPomPs[v], NULL, 0);
    ctx->PSSetConstantBuffers(11, 1, &g_gReliefCb);
    ctx->PSSetConstantBuffers(13, 1, &g_gTerrVsCb);
    ctx->PSSetShaderResources(12, 1, &g_gReliefGpu.texS);
}

static void ground_pom_restore(ID3D11DeviceContext* ctx, ID3D11DeviceContext1* c1, GroundPomSaved& s)
{
    if (!s.on)
    {
        return;
    }
    ctx->PSSetShader(s.ps, NULL, 0);
    static const UINT kSlots[2] = { 11, 13 };
    for (int k = 0; k < 2; ++k)
    {
        // a NULL buffer comes back with count 0, which SetConstantBuffers1 rejects: plain NULL then
        if (s.cb[k] != NULL && c1 != NULL) c1->PSSetConstantBuffers1(kSlots[k], 1, &s.cb[k], &s.first[k], &s.num[k]);
        else ctx->PSSetConstantBuffers(kSlots[k], 1, &s.cb[k]);
        ground_rel(s.cb[k]);
    }
    ctx->PSSetShaderResources(12, 1, &s.srv);
    ground_rel(s.srv);
    ground_rel(s.ps);
    InterlockedIncrement(&g_gPomDraws);
}

// Which of our parallax shaders replaces the bound Fox terrain PS (0 Near, 1 far; 2 / 3 the detail march on the
// tessellated ground), or -1.
static int ground_pom_variant(ID3D11DeviceContext* ctx)
{
    const int pom = g_gPomLive && g_gPomReady;
    const int detail = !pom && g_gPomDetailLive && g_gPomDetailReady && g_gTessLive;
    if ((!pom && !detail) || g_gReliefGpu.texS == NULL || g_gReliefCb == NULL || g_gTerrVsCb == NULL ||
        t_lastPsCtx != ctx || t_lastPs == NULL)
    {
        return -1;
    }
    for (int i = 0; i < GROUND_TERRAIN_SLOTS && g_gTerrainPs[i] != NULL; ++i)
    {
        if (g_gTerrainPs[i] == t_lastPs) return (detail ? 2 : 0) + (g_gTerrainPsFar[i] ? 1 : 0);
    }
    return -1;
}

// Inside the draw hook's JitterScope, in place of Fox's own call: a terrain draw (depth pre-pass, colour pass or sun
// shadow) goes through our VS + HS + DS with Fox's constants (the jittered ones when DLAA is on) and Fox's pixel
// shader (ours in parallax mode). Returns 1 when it drew. Everything it touches is put back, Fox's VS first.
static int ground_terrain_draw(ID3D11DeviceContext* ctx, void* fn, int instanced, UINT count, UINT instances, UINT start,
    INT base, UINT startInstance)
{
    if ((!g_gTessLive && !g_gGrassLive && !g_gPomLive) || fn == NULL || t_lastVsCtx != ctx || t_lastVs == NULL)
    {
        return 0;
    }
    if (g_gGrassLive && g_gGrassVs != NULL && ground_is_grass(t_lastVs))
    {
        return ground_grass_draw(ctx, fn, instanced, count, instances, start, base, startInstance);
    }
    if (!g_gTessLive && !g_gPomLive)
    {
        return 0;
    }
    int kind = ground_terrain_kind(t_lastVs);
    if (kind == 0)
    {
        return 0;
    }
    const int pomV = kind == 1 ? ground_pom_variant(ctx) : -1;
    if (!g_gTessLive)
    {
        // parallax without our stages: Fox's VS, our pixel shader
        if (pomV < 0)
        {
            return 0;
        }
        ID3D11DeviceContext1* p1 = NULL;
        if (FAILED(ctx->QueryInterface(__uuidof(ID3D11DeviceContext1), (void**)&p1))) p1 = NULL;
        GroundPomSaved ps;
        ground_pom_bind(ctx, p1, pomV, ps);
        if (instanced)
        {
            reinterpret_cast<DrawIndexedInstancedFn>(fn)(ctx, count, instances, start, base, startInstance);
        }
        else
        {
            reinterpret_cast<DrawIndexedFn>(fn)(ctx, count, start, base);
        }
        ground_pom_restore(ctx, p1, ps);
        if (p1 != NULL) p1->Release();
        return 1;
    }
    D3D11_PRIMITIVE_TOPOLOGY topo = D3D11_PRIMITIVE_TOPOLOGY_UNDEFINED;
    ctx->IAGetPrimitiveTopology(&topo);
    ID3D11HullShader* oHs = NULL;
    ID3D11DomainShader* oDs = NULL;
    ID3D11GeometryShader* oGs = NULL;
    ctx->HSGetShader(&oHs, NULL, NULL);
    ctx->DSGetShader(&oDs, NULL, NULL);
    ctx->GSGetShader(&oGs, NULL, NULL);
    int free = topo == D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST && oHs == NULL && oDs == NULL && oGs == NULL;
    ground_rel(oHs);
    ground_rel(oDs);
    ground_rel(oGs);
    ID3D11DeviceContext1* c1 = NULL;
    if (!free || FAILED(ctx->QueryInterface(__uuidof(ID3D11DeviceContext1), (void**)&c1)) || c1 == NULL)
    {
        return 0;
    }
    const int v = kind >= 2 ? 1 : 0;
    ID3D11VertexShader* foxVs = t_lastVs;
    foxVs->AddRef();
    // Fox's VS constants (b2 scene, b4 material, b5 object; bound as ranges) go to HS and DS as they are
    static const UINT kSlots[3] = { 2, 4, 5 };
    ID3D11Buffer* vcb[3] = {};
    UINT vFirst[3] = {}, vNum[3] = {};
    ID3D11Buffer* oHsCb[4] = {};
    ID3D11Buffer* oDsCb[4] = {};
    UINT hF[4] = {}, hN[4] = {}, dF[4] = {}, dN[4] = {};
    for (int k = 0; k < 3; ++k)
    {
        c1->VSGetConstantBuffers1(kSlots[k], 1, &vcb[k], &vFirst[k], &vNum[k]);
        c1->HSGetConstantBuffers1(kSlots[k], 1, &oHsCb[k], &hF[k], &hN[k]);
        c1->DSGetConstantBuffers1(kSlots[k], 1, &oDsCb[k], &dF[k], &dN[k]);
    }
    c1->HSGetConstantBuffers1(12, 1, &oHsCb[3], &hF[3], &hN[3]);
    c1->DSGetConstantBuffers1(12, 1, &oDsCb[3], &dF[3], &dN[3]);
    ID3D11ShaderResourceView* oHsSrv = NULL;
    ID3D11ShaderResourceView* oDsSrv[8] = {};
    ID3D11SamplerState* oDsSmp[2] = {};
    ctx->HSGetShaderResources(6, 1, &oHsSrv);
    ctx->DSGetShaderResources(5, 8, oDsSrv);   // t5 t6 prints, t7..t11 relief, t12 road mask (ADR-0054)
    ctx->DSGetSamplers(0, 2, oDsSmp);
    // relief: cRelief b11 on HS + DS, the terrain PS constants copy b3 on DS (plain buffers of ours: no ranges)
    ID3D11Buffer* oRl[3] = {};
    ctx->HSGetConstantBuffers(11, 1, &oRl[0]);
    ctx->DSGetConstantBuffers(11, 1, &oRl[1]);
    ctx->DSGetConstantBuffers(3, 1, &oRl[2]);

    for (int k = 0; k < 3; ++k)
    {
        if (vcb[k] != NULL)
        {
            c1->HSSetConstantBuffers1(kSlots[k], 1, &vcb[k], &vFirst[k], &vNum[k]);
            c1->DSSetConstantBuffers1(kSlots[k], 1, &vcb[k], &vFirst[k], &vNum[k]);
        }
    }
    ctx->HSSetConstantBuffers(12, 1, &g_gCb);
    ctx->DSSetConstantBuffers(12, 1, &g_gCb);
    ctx->HSSetShaderResources(6, 1, &g_gTiles.s);
    // relief (ADR-0054): its constants carry the live flag (0 = the stages ignore everything below)
    ID3D11ShaderResourceView* dsSrv[8] = { g_gPrintF.s, g_gTiles.s, NULL, NULL, NULL, NULL, NULL, NULL };
    AcquireSRWLockShared(&g_groundLock);
    for (int k = 0; k < 4; ++k)
    {
        dsSrv[2 + k] = g_gTerrSrv[k];
        if (dsSrv[2 + k] != NULL) dsSrv[2 + k]->AddRef();
    }
    ReleaseSRWLockShared(&g_groundLock);
    dsSrv[6] = g_gReliefGpu.texS;
    dsSrv[7] = g_gRoadTopSrv;
    ctx->DSSetShaderResources(5, 8, dsSrv);
    for (int k = 2; k < 6; ++k) ground_rel(dsSrv[k]);
    ID3D11SamplerState* dsSmp[2] = { g_gSmp[0], g_gSmp[2] };   // linear wrap, point wrap
    ctx->DSSetSamplers(0, 2, dsSmp);
    // relief stays out of the sun-shadow pass (amendment 1, human 2026-10-20: dark squares): Fox draws the terrain
    // there with front faces culled and no bias, which only works for ground that is smooth at shadow-texel size;
    // carved dimples put their sun-facing-away walls into the map and the ground round them tests as shadowed (the
    // finest cascade went dark, its border the straight edge). A zero cRelief = relief off for that draw.
    ID3D11Buffer* rcb = kind == 3 ? g_gReliefCbOff : g_gReliefCb;
    ctx->HSSetConstantBuffers(11, 1, &rcb);
    ctx->DSSetConstantBuffers(11, 1, &rcb);
    ctx->DSSetConstantBuffers(3, 1, &g_gTerrPsCb);
    companion_alias(g_gTessVs[v], foxVs);   // ADR-0070 am. 5: the lighting add-on's ray-traced scene knows the terrain by its VS
    ctx->VSSetShader(g_gTessVs[v], NULL, 0);
    ctx->HSSetShader(g_gTessHs[v], NULL, 0);
    ctx->DSSetShader(g_gTessDs[v], NULL, 0);
    ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_3_CONTROL_POINT_PATCHLIST);
    GroundPomSaved pomSaved;
    ground_pom_bind(ctx, c1, pomV, pomSaved);
    if (instanced)
    {
        reinterpret_cast<DrawIndexedInstancedFn>(fn)(ctx, count, instances, start, base, startInstance);
    }
    else
    {
        reinterpret_cast<DrawIndexedFn>(fn)(ctx, count, start, base);
    }
    tblend_mask_replay(ctx, fn, instanced, count, instances, start, base, startInstance, 0);   // ADR-0072: the terrain mask on these stages
    ground_pom_restore(ctx, c1, pomSaved);
    InterlockedIncrement(&g_gTessDraws);

    ctx->IASetPrimitiveTopology(topo);
    ctx->HSSetShader(NULL, NULL, 0);
    ctx->DSSetShader(NULL, NULL, 0);
    ctx->VSSetShader(foxVs, NULL, 0);
    ID3D11Buffer* none = NULL;
    for (int k = 0; k < 4; ++k)
    {
        UINT slot = k < 3 ? kSlots[k] : 12;
        // a NULL buffer comes back with count 0, which SetConstantBuffers1 rejects: plain NULL then
        if (oHsCb[k] != NULL) c1->HSSetConstantBuffers1(slot, 1, &oHsCb[k], &hF[k], &hN[k]);
        else ctx->HSSetConstantBuffers(slot, 1, &none);
        if (oDsCb[k] != NULL) c1->DSSetConstantBuffers1(slot, 1, &oDsCb[k], &dF[k], &dN[k]);
        else ctx->DSSetConstantBuffers(slot, 1, &none);
        ground_rel(oHsCb[k]);
        ground_rel(oDsCb[k]);
    }
    ctx->HSSetShaderResources(6, 1, &oHsSrv);
    ctx->DSSetShaderResources(5, 8, oDsSrv);
    ctx->DSSetSamplers(0, 2, oDsSmp);
    ctx->HSSetConstantBuffers(11, 1, &oRl[0]);
    ctx->DSSetConstantBuffers(11, 1, &oRl[1]);
    ctx->DSSetConstantBuffers(3, 1, &oRl[2]);
    ground_rel(oHsSrv);
    for (int k = 0; k < 8; ++k) ground_rel(oDsSrv[k]);
    ground_rel(oDsSmp[0]);
    ground_rel(oDsSmp[1]);
    for (int k = 0; k < 3; ++k) ground_rel(oRl[k]);
    for (int k = 0; k < 3; ++k) ground_rel(vcb[k]);
    ground_rel(foxVs);
    c1->Release();
    return 1;
}

// Rows 4..7 of cVSScene for the from-below map (GBufferVelocity_vs: clip = rows 4..7 x m_viewWorld x skinned position;
// VERIFIED in the disassembly): orthographic from below x inverse camera view. View = rows 8..10 (world -> view in this
// pass, VERIFIED: -R^T t = m_eyepos). Map texel (u, v) = cell (x0 + u, z0 + v); depth = (y - yMin) / range.
// tests/emu/run_under_emu.bat: the soldier's two soles, 8 mm from the ground, on the desert capture.
static void ground_under_projection(const float* sc, float x0, float z0, float yMin, float out[16])
{
    const float* R = sc + 8 * 4;
    double inv[4][4] = {
        { R[0], R[4], R[8], sc[80] },
        { R[1], R[5], R[9], sc[81] },
        { R[2], R[6], R[10], sc[82] },
        { 0.0, 0.0, 0.0, 1.0 } };
    double W = GROUND_UNDER_N * (double)g_gCell;
    double O[4][4] = {
        { 2.0 / W, 0.0, 0.0, -2.0 * x0 / W - 1.0 },
        { 0.0, 0.0, -2.0 / W, 2.0 * z0 / W + 1.0 },
        { 0.0, 1.0 / GROUND_UNDER_RANGE, 0.0, -yMin / GROUND_UNDER_RANGE },
        { 0.0, 0.0, 0.0, 1.0 } };
    for (int r = 0; r < 4; ++r)
    {
        for (int c = 0; c < 4; ++c)
        {
            double v = 0.0;
            for (int k = 0; k < 4; ++k) v += O[r][k] * inv[k][c];
            out[r * 4 + c] = (float)v;
        }
    }
}

static int ground_is_vel(ID3D11VertexShader* vs)
{
    for (int i = 0; vs != NULL && i < GROUND_TVS_SLOTS_EARLY && g_gVelVs[i] != NULL; ++i)
    {
        if (g_gVelVs[i] == vs) return 1;
    }
    return 0;
}

// After Fox's own object-velocity draw: the same draw into the from-below map (Fox's VS, bones, PS; our scene
// constants, depth target, viewport, rasterizer and depth state; no colour target). The first one of a frame clears
// the map and builds the constants from the CPU copy of Fox's scene upload (load_scene_upload).
static void ground_under_replay(ID3D11DeviceContext* ctx, void* fn, int instanced, UINT count, UINT instances, UINT start,
    INT base, UINT startInstance)
{
    if (!g_gUnderLive || fn == NULL || t_lastVsCtx != ctx || !ground_is_vel(t_lastVs) || g_gUnderDsv == NULL)
    {
        return;
    }
    // only the plain velocity VS: the alpha-cut one (GBufferMaskedVelocity) draws leaves and grass cards swaying in
    // the wind, which must not press (human 2026-10-17)
    {
        ID3D11VertexShader* v = t_lastVs;
        int masked = 0;
        for (int i = 0; i < GROUND_TVS_SLOTS_EARLY && g_gVelVs[i] != NULL; ++i)
        {
            if (g_gVelVs[i] == v) masked = g_gVelVsMasked[i];
        }
        if (masked)
        {
            return;
        }
    }
    ID3D11Buffer* scene = NULL;
    UINT sF = 0, sN = 0;
    ID3D11DeviceContext1* c1 = NULL;
    if (FAILED(ctx->QueryInterface(__uuidof(ID3D11DeviceContext1), (void**)&c1)) || c1 == NULL)
    {
        return;
    }
    c1->VSGetConstantBuffers1(2, 1, &scene, &sF, &sN);
    // g_gFrames counts footprint frames (camera-velocity draws); the motion pass of this frame comes before that draw
    LONG frame = g_gFrames;
    if (g_gUnderPrepFrame != frame)
    {
        float r[kSceneCbBytes / 4];
        int got = scene != NULL && sF == 0 && (load_scene_upload(ctx, scene, r) || load_scene_upload_any(scene, r));
        if (!got)
        {
            ground_rel(scene);
            c1->Release();
            return;   // no CPU copy of this frame's camera: no map this frame
        }
        float cell = g_gCell;
        float x0c = floorf(r[80] / cell) - GROUND_UNDER_N / 2, z0c = floorf(r[82] / cell) - GROUND_UNDER_N / 2;
        float yMin = r[81] - GROUND_UNDER_RANGE * 0.5f;
        ground_under_projection(r, x0c * cell, z0c * cell, yMin, r + 16);   // rows 4..7
        ctx->UpdateSubresource(g_gUnderCb, 0, NULL, r, 0, 0);
        ctx->ClearDepthStencilView(g_gUnderDsv, D3D11_CLEAR_DEPTH, 1.0f, 0);
        g_gUnderOrigin[0] = x0c;
        g_gUnderOrigin[1] = z0c;
        g_gUnderOrigin[2] = yMin;
        InterlockedExchange(&g_gUnderPrepFrame, frame);
    }
    ID3D11RenderTargetView* rtv[8] = {};
    ID3D11DepthStencilView* dsv = NULL;
    ctx->OMGetRenderTargets(8, rtv, &dsv);
    D3D11_VIEWPORT vp[D3D11_VIEWPORT_AND_SCISSORRECT_OBJECT_COUNT_PER_PIPELINE];
    UINT nvp = D3D11_VIEWPORT_AND_SCISSORRECT_OBJECT_COUNT_PER_PIPELINE;
    ctx->RSGetViewports(&nvp, vp);
    ID3D11RasterizerState* rs = NULL;
    ctx->RSGetState(&rs);
    ID3D11DepthStencilState* dss = NULL;
    UINT sref = 0;
    ctx->OMGetDepthStencilState(&dss, &sref);

    ctx->OMSetRenderTargets(0, NULL, g_gUnderDsv);
    D3D11_VIEWPORT uv = { 0.0f, 0.0f, (float)GROUND_UNDER_N, (float)GROUND_UNDER_N, 0.0f, 1.0f };
    ctx->RSSetViewports(1, &uv);
    ctx->RSSetState(g_gRs);
    ctx->OMSetDepthStencilState(g_gUnderDss, 0);
    ctx->VSSetConstantBuffers(2, 1, &g_gUnderCb);
    if (instanced)
    {
        reinterpret_cast<DrawIndexedInstancedFn>(fn)(ctx, count, instances, start, base, startInstance);
    }
    else
    {
        reinterpret_cast<DrawIndexedFn>(fn)(ctx, count, start, base);
    }
    InterlockedIncrement(&g_gUnderDraws);
    InterlockedIncrement(&g_gUnderTotal);

    if (scene != NULL) c1->VSSetConstantBuffers1(2, 1, &scene, &sF, &sN);
    else ctx->VSSetConstantBuffers(2, 1, &scene);
    ctx->OMSetRenderTargets(8, rtv, dsv);
    ctx->RSSetViewports(nvp, vp);
    ctx->RSSetState(rs);
    ctx->OMSetDepthStencilState(dss, sref);
    for (int i = 0; i < 8; ++i) ground_rel(rtv[i]);
    ground_rel(dsv);
    ground_rel(rs);
    ground_rel(dss);
    ground_rel(scene);
    c1->Release();
}

static void ground_tex_release(GroundTex* g)
{
    if (g->u) g->u->Release();
    if (g->s) g->s->Release();
    if (g->t) g->t->Release();
    *g = GroundTex();
}

static int ground_tex(ID3D11Device* dev, GroundTex* g, UINT w, UINT h, DXGI_FORMAT fmt, int srv)
{
    D3D11_TEXTURE2D_DESC d = {};
    d.Width = w;
    d.Height = h;
    d.MipLevels = 1;
    d.ArraySize = 1;
    d.Format = fmt;
    d.SampleDesc.Count = 1;
    d.Usage = D3D11_USAGE_DEFAULT;
    d.BindFlags = D3D11_BIND_UNORDERED_ACCESS | (srv ? D3D11_BIND_SHADER_RESOURCE : 0);
    if (FAILED(dev->CreateTexture2D(&d, NULL, &g->t)) || FAILED(dev->CreateUnorderedAccessView(g->t, NULL, &g->u)) ||
        (srv && FAILED(dev->CreateShaderResourceView(g->t, NULL, &g->s))))
    {
        ground_tex_release(g);
        return 0;
    }
    return 1;
}

static ID3D11ComputeShader* ground_cs(ID3D11Device* dev, const char* entry)
{
    static const D3D_SHADER_MACRO m[] = { { "GROUND_CS", "1" }, { NULL, NULL } };
    return water_cs_entry(dev, "ground_prints.hlsl", m, entry);
}

// Shaders, grid, constants, samplers (once). The per-size copies are made in ground_frame.
static int ground_prepare(ID3D11Device* dev)
{
    if (g_gReady || g_gFailed)
    {
        return g_gReady;
    }
    double t0 = water_now();
    static const D3D_SHADER_MACRO mps[] = { { "GROUND_PS", "1" }, { NULL, NULL } };
    g_gCs[0] = ground_cs(dev, "reset_main");
    g_gCs[1] = ground_cs(dev, "contact_main");
    g_gCs[2] = ground_cs(dev, "cell_main");
    g_gCs[3] = ground_cs(dev, "under_main");
    ID3DBlob* vb = water_compile_entry("ground_prints.hlsl", "vs_5_0", mps, "vs_main");
    ID3DBlob* pb = water_compile_entry("ground_prints.hlsl", "ps_5_0", mps, "ps_main");
    g_inCreateMagenta = 1;
    if (vb != NULL) dev->CreateVertexShader(vb->GetBufferPointer(), vb->GetBufferSize(), NULL, &g_gVs);
    if (pb != NULL) dev->CreatePixelShader(pb->GetBufferPointer(), pb->GetBufferSize(), NULL, &g_gPs);
    g_inCreateMagenta = 0;
    if (vb != NULL) vb->Release();
    if (pb != NULL) pb->Release();
    int ok = g_gCs[0] && g_gCs[1] && g_gCs[2] && g_gCs[3] && g_gVs && g_gPs;
    ok = ok && ground_tex(dev, &g_gGround, GROUND_GN, GROUND_GN, DXGI_FORMAT_R32_FLOAT, 0);
    ok = ok && ground_tex(dev, &g_gPrint, GROUND_GN, GROUND_GN, DXGI_FORMAT_R32_UINT, 0);
    ok = ok && ground_tex(dev, &g_gMeta, GROUND_GN, GROUND_GN, DXGI_FORMAT_R32_UINT, 1);
    ok = ok && ground_tex(dev, &g_gPrintF, GROUND_GN, GROUND_GN, DXGI_FORMAT_R16_FLOAT, 1);
    ok = ok && ground_tex(dev, &g_gTiles, GROUND_TN, GROUND_TN, DXGI_FORMAT_R32_UINT, 1);
    ok = ok && ground_tex(dev, &g_gTrample, GROUND_GN, GROUND_GN, DXGI_FORMAT_R32_UINT, 0);
    ok = ok && ground_tex(dev, &g_gTrampleF, GROUND_GN, GROUND_GN, DXGI_FORMAT_R16_FLOAT, 1);
    if (ok)
    {
        D3D11_BUFFER_DESC bd = {};
        bd.Usage = D3D11_USAGE_DEFAULT;
        bd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
        bd.ByteWidth = 480;
        ok = SUCCEEDED(dev->CreateBuffer(&bd, NULL, &g_gScene));
        bd.ByteWidth = (sizeof(GroundParams) + 15) & ~15u;
        ok = ok && SUCCEEDED(dev->CreateBuffer(&bd, NULL, &g_gCb));
        D3D11_SAMPLER_DESC sd = {};
        sd.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
        sd.AddressU = sd.AddressV = sd.AddressW = D3D11_TEXTURE_ADDRESS_WRAP;
        sd.MaxLOD = D3D11_FLOAT32_MAX;
        ok = ok && SUCCEEDED(dev->CreateSamplerState(&sd, &g_gSmp[0]));
        sd.Filter = D3D11_FILTER_MIN_MAG_MIP_POINT;
        sd.AddressU = sd.AddressV = sd.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
        ok = ok && SUCCEEDED(dev->CreateSamplerState(&sd, &g_gSmp[1]));
        sd.AddressU = sd.AddressV = sd.AddressW = D3D11_TEXTURE_ADDRESS_WRAP;
        ok = ok && SUCCEEDED(dev->CreateSamplerState(&sd, &g_gSmp[2]));
        D3D11_BUFFER_DESC tb = {};
        tb.Usage = D3D11_USAGE_DEFAULT;
        tb.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
        tb.ByteWidth = 64;
        ok = ok && SUCCEEDED(dev->CreateBuffer(&tb, NULL, &g_gTerrPsCb));
        tb.ByteWidth = 208;
        ok = ok && SUCCEEDED(dev->CreateBuffer(&tb, NULL, &g_gTerrVsCb));
        // contact from below: the map (D32 written, R32_FLOAT read), its scene constants and depth state
        tb.ByteWidth = 480;
        ok = ok && SUCCEEDED(dev->CreateBuffer(&tb, NULL, &g_gUnderCb));
        D3D11_TEXTURE2D_DESC ud = {};
        ud.Width = ud.Height = GROUND_UNDER_N;
        ud.MipLevels = ud.ArraySize = 1;
        ud.Format = DXGI_FORMAT_R32_TYPELESS;
        ud.SampleDesc.Count = 1;
        ud.BindFlags = D3D11_BIND_DEPTH_STENCIL | D3D11_BIND_SHADER_RESOURCE;
        ok = ok && SUCCEEDED(dev->CreateTexture2D(&ud, NULL, &g_gUnderTex));
        if (ok)
        {
            D3D11_DEPTH_STENCIL_VIEW_DESC dv = {};
            dv.Format = DXGI_FORMAT_D32_FLOAT;
            dv.ViewDimension = D3D11_DSV_DIMENSION_TEXTURE2D;
            D3D11_SHADER_RESOURCE_VIEW_DESC sv = {};
            sv.Format = DXGI_FORMAT_R32_FLOAT;
            sv.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
            sv.Texture2D.MipLevels = 1;
            ok = SUCCEEDED(dev->CreateDepthStencilView(g_gUnderTex, &dv, &g_gUnderDsv)) &&
                 SUCCEEDED(dev->CreateShaderResourceView(g_gUnderTex, &sv, &g_gUnderSrv));
        }
        D3D11_DEPTH_STENCIL_DESC ds = {};
        ds.DepthEnable = TRUE;
        ds.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ALL;
        ds.DepthFunc = D3D11_COMPARISON_LESS;   // the lowest surface over each cell wins
        ok = ok && SUCCEEDED(dev->CreateDepthStencilState(&ds, &g_gUnderDss));
        D3D11_RASTERIZER_DESC rd = {};
        rd.FillMode = D3D11_FILL_SOLID;
        rd.CullMode = D3D11_CULL_NONE;
        rd.DepthClipEnable = TRUE;
        ok = ok && SUCCEEDED(dev->CreateRasterizerState(&rd, &g_gRs));
    }
    char line[200];
    sprintf_s(line, sizeof(line), "mgsvcs_core: ground (footprints) %s in %.0f ms (grid %d^2 x %.3f m)",
        ok ? "ready" : "FAILED, Fox's ground stays as it is", (water_now() - t0) * 1000.0, GROUND_GN, g_gCell);
    log_core(line);
    water_log_compiles("ground");
    if (ok)
    {
        g_gReady = 1;
    }
    else
    {
        g_gFailed = 1;
    }
    return g_gReady;
}

// Copy texture with the same size / format as Fox's target, readable through the target's own view format.
static int ground_copy_for(ID3D11Device* dev, ID3D11RenderTargetView* rtv, ID3D11Texture2D** tex, ID3D11ShaderResourceView** srv)
{
    ID3D11Resource* r = NULL;
    rtv->GetResource(&r);
    if (r == NULL)
    {
        return 0;
    }
    D3D11_TEXTURE2D_DESC fd = {};
    static_cast<ID3D11Texture2D*>(r)->GetDesc(&fd);
    r->Release();
    if (*tex != NULL)
    {
        D3D11_TEXTURE2D_DESC cd = {};
        (*tex)->GetDesc(&cd);
        if (cd.Width == fd.Width && cd.Height == fd.Height && cd.Format == fd.Format)
        {
            return 1;
        }
        (*srv)->Release();
        (*tex)->Release();
        *srv = NULL;
        *tex = NULL;
    }
    D3D11_RENDER_TARGET_VIEW_DESC vd = {};
    rtv->GetDesc(&vd);
    D3D11_TEXTURE2D_DESC cd = fd;
    cd.MipLevels = 1;
    cd.ArraySize = 1;
    cd.SampleDesc.Count = 1;
    cd.SampleDesc.Quality = 0;
    cd.Usage = D3D11_USAGE_DEFAULT;
    cd.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    cd.CPUAccessFlags = 0;
    cd.MiscFlags = 0;
    D3D11_SHADER_RESOURCE_VIEW_DESC sd = {};
    sd.Format = vd.Format;
    sd.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
    sd.Texture2D.MipLevels = 1;
    if (fd.MipLevels != 1 || fd.ArraySize != 1 || fd.SampleDesc.Count != 1 ||
        FAILED(dev->CreateTexture2D(&cd, NULL, tex)) || FAILED(dev->CreateShaderResourceView(*tex, &sd, srv)))
    {
        if (*tex != NULL) (*tex)->Release();
        *tex = NULL;
        *srv = NULL;
        return 0;
    }
    return 1;
}

// Depth + stencil views on Fox's main depth (D32S8 or D24S8, typeless).
static int ground_depth_views(ID3D11Device* dev, ID3D11Resource* depth)
{
    if (depth == g_gDepthRes && g_gDepthS != NULL && g_gStencilS != NULL)
    {
        return 1;
    }
    if (g_gDepthS) g_gDepthS->Release();
    if (g_gStencilS) g_gStencilS->Release();
    if (g_gDepthRes) g_gDepthRes->Release();
    g_gDepthS = NULL;
    g_gStencilS = NULL;
    g_gDepthRes = NULL;
    D3D11_TEXTURE2D_DESC dd = {};
    static_cast<ID3D11Texture2D*>(depth)->GetDesc(&dd);
    DXGI_FORMAT df, sf;
    if (dd.Format == DXGI_FORMAT_R32G8X24_TYPELESS || dd.Format == DXGI_FORMAT_D32_FLOAT_S8X24_UINT)
    {
        df = DXGI_FORMAT_R32_FLOAT_X8X24_TYPELESS;
        sf = DXGI_FORMAT_X32_TYPELESS_G8X24_UINT;
    }
    else if (dd.Format == DXGI_FORMAT_R24G8_TYPELESS || dd.Format == DXGI_FORMAT_D24_UNORM_S8_UINT)
    {
        df = DXGI_FORMAT_R24_UNORM_X8_TYPELESS;
        sf = DXGI_FORMAT_X24_TYPELESS_G8_UINT;
    }
    else
    {
        return 0;
    }
    D3D11_SHADER_RESOURCE_VIEW_DESC sd = {};
    sd.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
    sd.Texture2D.MipLevels = 1;
    sd.Format = df;
    HRESULT h1 = dev->CreateShaderResourceView(depth, &sd, &g_gDepthS);
    sd.Format = sf;
    HRESULT h2 = dev->CreateShaderResourceView(depth, &sd, &g_gStencilS);
    if (FAILED(h1) || FAILED(h2))
    {
        if (g_gDepthS) g_gDepthS->Release();
        if (g_gStencilS) g_gStencilS->Release();
        g_gDepthS = NULL;
        g_gStencilS = NULL;
        return 0;
    }
    depth->AddRef();
    g_gDepthRes = depth;
    return 1;
}

// Saved pipeline state around our passes (everything ground_frame touches).
struct GroundSaved
{
    ID3D11ComputeShader* cs;
    ID3D11Buffer* csCb[2];
    ID3D11ShaderResourceView* csSrv[10];
    ID3D11UnorderedAccessView* csUav[7];
    ID3D11SamplerState* csSmp[3];
    ID3D11Buffer* csCbT[2];   // CS b3 / b5 (terrain tables)
    ID3D11RenderTargetView* rtv[8];
    ID3D11DepthStencilView* dsv;
    ID3D11VertexShader* vs;
    ID3D11PixelShader* ps;
    ID3D11GeometryShader* gs;
    ID3D11HullShader* hs;
    ID3D11DomainShader* ds;
    ID3D11Buffer* psCb[2];
    ID3D11ShaderResourceView* psSrv[9];
    ID3D11SamplerState* psSmp[2];
    ID3D11InputLayout* il;
    D3D11_PRIMITIVE_TOPOLOGY topo;
    ID3D11RasterizerState* rs;
    D3D11_VIEWPORT vp[D3D11_VIEWPORT_AND_SCISSORRECT_OBJECT_COUNT_PER_PIPELINE];
    UINT nvp;
    ID3D11BlendState* bs;
    float bf[4];
    UINT sm;
    ID3D11DepthStencilState* dss;
    UINT sref;
    // Fox binds b2 (cPSScene) as a range of a larger buffer (PSSetConstantBuffers1): keep first / count so the
    // restore binds the same range, not the buffer's start (amendment 3)
    ID3D11DeviceContext1* c1;
    UINT csFirst[2], csNum[2], psFirst[2], psNum[2];
};

static void ground_save(ID3D11DeviceContext* c, GroundSaved& s)
{
    memset(&s, 0, sizeof(s));
    if (FAILED(c->QueryInterface(__uuidof(ID3D11DeviceContext1), (void**)&s.c1)))
    {
        s.c1 = NULL;
    }
    c->CSGetShader(&s.cs, NULL, NULL);
    if (s.c1 != NULL)
    {
        s.c1->CSGetConstantBuffers1(2, 1, &s.csCb[0], &s.csFirst[0], &s.csNum[0]);
        s.c1->CSGetConstantBuffers1(12, 1, &s.csCb[1], &s.csFirst[1], &s.csNum[1]);
        s.c1->PSGetConstantBuffers1(2, 1, &s.psCb[0], &s.psFirst[0], &s.psNum[0]);
        s.c1->PSGetConstantBuffers1(12, 1, &s.psCb[1], &s.psFirst[1], &s.psNum[1]);
    }
    else
    {
        c->CSGetConstantBuffers(2, 1, &s.csCb[0]);
        c->CSGetConstantBuffers(12, 1, &s.csCb[1]);
        c->PSGetConstantBuffers(2, 1, &s.psCb[0]);
        c->PSGetConstantBuffers(12, 1, &s.psCb[1]);
    }
    c->CSGetShaderResources(0, 10, s.csSrv);
    c->CSGetUnorderedAccessViews(0, 7, s.csUav);
    c->CSGetSamplers(0, 3, s.csSmp);
    c->CSGetConstantBuffers(3, 1, &s.csCbT[0]);
    c->CSGetConstantBuffers(5, 1, &s.csCbT[1]);
    c->OMGetRenderTargets(8, s.rtv, &s.dsv);
    c->VSGetShader(&s.vs, NULL, NULL);
    c->PSGetShader(&s.ps, NULL, NULL);
    c->GSGetShader(&s.gs, NULL, NULL);
    c->HSGetShader(&s.hs, NULL, NULL);
    c->DSGetShader(&s.ds, NULL, NULL);
    c->PSGetShaderResources(0, 9, s.psSrv);
    c->PSGetSamplers(0, 2, s.psSmp);
    c->IAGetInputLayout(&s.il);
    c->IAGetPrimitiveTopology(&s.topo);
    c->RSGetState(&s.rs);
    s.nvp = D3D11_VIEWPORT_AND_SCISSORRECT_OBJECT_COUNT_PER_PIPELINE;
    c->RSGetViewports(&s.nvp, s.vp);
    c->OMGetBlendState(&s.bs, s.bf, &s.sm);
    c->OMGetDepthStencilState(&s.dss, &s.sref);
}

static void ground_restore(ID3D11DeviceContext* c, GroundSaved& s)
{
    ID3D11UnorderedAccessView* nu[7] = {};
    c->CSSetUnorderedAccessViews(0, 7, nu, NULL);
    c->CSSetShader(s.cs, NULL, 0);
    if (s.c1 != NULL)
    {
        // a NULL buffer comes back with count 0, which SetConstantBuffers1 rejects: pass plain NULL ranges then
        for (int i = 0; i < 2; ++i)
        {
            UINT slot = i == 0 ? 2 : 12;
            if (s.csCb[i] != NULL) s.c1->CSSetConstantBuffers1(slot, 1, &s.csCb[i], &s.csFirst[i], &s.csNum[i]);
            else c->CSSetConstantBuffers(slot, 1, &s.csCb[i]);
            if (s.psCb[i] != NULL) s.c1->PSSetConstantBuffers1(slot, 1, &s.psCb[i], &s.psFirst[i], &s.psNum[i]);
            else c->PSSetConstantBuffers(slot, 1, &s.psCb[i]);
        }
    }
    else
    {
        c->CSSetConstantBuffers(2, 1, &s.csCb[0]);
        c->CSSetConstantBuffers(12, 1, &s.csCb[1]);
        c->PSSetConstantBuffers(2, 1, &s.psCb[0]);
        c->PSSetConstantBuffers(12, 1, &s.psCb[1]);
    }
    c->CSSetShaderResources(0, 10, s.csSrv);
    UINT keep[7] = { (UINT)-1, (UINT)-1, (UINT)-1, (UINT)-1, (UINT)-1, (UINT)-1, (UINT)-1 };
    c->CSSetUnorderedAccessViews(0, 7, s.csUav, keep);
    c->CSSetSamplers(0, 3, s.csSmp);
    c->CSSetConstantBuffers(3, 1, &s.csCbT[0]);
    c->CSSetConstantBuffers(5, 1, &s.csCbT[1]);
    c->OMSetRenderTargets(8, s.rtv, s.dsv);
    c->VSSetShader(s.vs, NULL, 0);
    c->PSSetShader(s.ps, NULL, 0);
    c->GSSetShader(s.gs, NULL, 0);
    c->HSSetShader(s.hs, NULL, 0);
    c->DSSetShader(s.ds, NULL, 0);
    c->PSSetShaderResources(0, 9, s.psSrv);
    c->PSSetSamplers(0, 2, s.psSmp);
    c->IASetInputLayout(s.il);
    c->IASetPrimitiveTopology(s.topo);
    c->RSSetState(s.rs);
    c->RSSetViewports(s.nvp, s.vp);
    c->OMSetBlendState(s.bs, s.bf, s.sm);
    c->OMSetDepthStencilState(s.dss, s.sref);
    ground_rel(s.cs);
    for (int i = 0; i < 2; ++i) { ground_rel(s.csCb[i]); ground_rel(s.psCb[i]); ground_rel(s.csSmp[i]); ground_rel(s.psSmp[i]); ground_rel(s.csCbT[i]); }
    ground_rel(s.csSmp[2]);
    for (int i = 0; i < 9; ++i) { ground_rel(s.csSrv[i]); ground_rel(s.psSrv[i]); }
    ground_rel(s.csSrv[9]);
    for (int i = 0; i < 7; ++i) ground_rel(s.csUav[i]);
    for (int i = 0; i < 8; ++i) ground_rel(s.rtv[i]);
    ground_rel(s.dsv);
    ground_rel(s.vs);
    ground_rel(s.ps);
    ground_rel(s.gs);
    ground_rel(s.hs);
    ground_rel(s.ds);
    ground_rel(s.il);
    ground_rel(s.rs);
    ground_rel(s.bs);
    ground_rel(s.dss);
    ground_rel(s.c1);
}

// Drop every reference we hold on Fox's own resources (G-buffer views, main depth, material target). Our own
// textures stay. Called when going idle.
static void ground_release_fox_refs(void)
{
    AcquireSRWLockExclusive(&g_groundLock);
    for (int i = 0; i < 3; ++i) ground_rel(g_gRtv[i]);
    for (int i = 0; i < 4; ++i) ground_rel(g_gTerrSrv[i]);
    ReleaseSRWLockExclusive(&g_groundLock);
    ground_relief_forget_atlas();
    InterlockedExchange(&g_gTerrSeen, 0);
    ground_rel(g_gDepthS);
    ground_rel(g_gStencilS);
    ground_rel(g_gDepthRes);
    ground_rel(g_gMatS);
    ground_rel(g_gMatRes);
}

// From HookDraw, before Fox's draw: at the camera-velocity draw, run the whole footprint frame.
static void ground_draw(ID3D11DeviceContext* ctx, DrawFn orig)
{
    if (!ground_armed() || g_gFailed || orig == NULL || g_gCamVelPs == NULL || t_lastPsCtx != ctx ||
        t_lastPs != g_gCamVelPs)
    {
        return;
    }
    // Fox's scene constants at this draw: PS b2 = cPSScene (a range of a larger buffer)
    ID3D11Buffer* scene = NULL;
    UINT sFirst = 0, sNum = 0;
    ID3D11DeviceContext1* c1 = NULL;
    if (SUCCEEDED(ctx->QueryInterface(__uuidof(ID3D11DeviceContext1), (void**)&c1)) && c1 != NULL)
    {
        c1->PSGetConstantBuffers1(2, 1, &scene, &sFirst, &sNum);
        c1->Release();
    }
    else
    {
        ctx->PSGetConstantBuffers(2, 1, &scene);
    }
    // idle: switched off in the menu, or the camera is up in the ACC (amendment 3). Eye = cPSScene r[80..82], the
    // same source the DLAA camera-cut check uses; unknown eye = not idle.
    // Relief (ADR-0054) keeps the frame running with footprints switched off (prints off, relief only).
    int idle = !g_groundOn && !g_gRelief;
    float eyeY = 0.0f;
    float eye[3] = { 0.0f, 0.0f, 0.0f };
    float proj[4] = { 0.0f, 0.0f, 0.0f, 0.0f };   // projectionParam.xy, viewport size (parallax view rays)
    int eyeOk = 0;
    if (scene != NULL && sFirst == 0)
    {
        float r[kSceneCbBytes / 4];
        if (load_scene_upload(ctx, scene, r) || load_scene_upload_any(scene, r))
        {
            eye[0] = r[80];
            eye[1] = r[81];
            eye[2] = r[82];
            proj[0] = r[84];
            proj[1] = r[85];
            proj[2] = r[88];
            proj[3] = r[89];
            eyeOk = 1;
            eyeY = r[81];
            if (!idle && g_gIdleAbove > 0.0f)
            {
                idle = eyeY > g_gIdleAbove;
            }
        }
    }
    if (idle != g_gIdle)
    {
        if (idle)
        {
            ground_release_fox_refs();
        }
        g_gIdle = idle;
        char line[160];
        sprintf_s(line, sizeof(line), idle ? "mgsvcs_core: ground idle (%s, eye y %.0f m): Fox's targets released"
            : "mgsvcs_core: ground active again (%s, eye y %.0f m)", (g_groundOn || g_gRelief) ? "camera height" : "switched off", eyeY);
        log_core(line);
    }
    if (idle)
    {
        ground_rel(scene);
        InterlockedExchange(&g_gReliefLiveFrames, 0);
        InterlockedExchange(&g_gTessLive, 0);
        InterlockedExchange(&g_gPomLive, 0);
        InterlockedExchange(&g_gPomDetailLive, 0);
        InterlockedExchange(&g_gGrassLive, 0);
        InterlockedExchange(&g_gUnderLive, 0);
        return;
    }
    ID3D11Device* dev = NULL;
    ctx->GetDevice(&dev);
    if (dev == NULL)
    {
        ground_rel(scene);
        InterlockedExchange(&g_gTessLive, 0);
        InterlockedExchange(&g_gPomLive, 0);
        InterlockedExchange(&g_gPomDetailLive, 0);
        InterlockedExchange(&g_gGrassLive, 0);
        InterlockedExchange(&g_gUnderLive, 0);
        return;
    }
    if (!ground_prepare(dev))
    {
        ground_rel(scene);
        dev->Release();
        InterlockedExchange(&g_gTessLive, 0);
        InterlockedExchange(&g_gPomLive, 0);
        InterlockedExchange(&g_gPomDetailLive, 0);
        InterlockedExchange(&g_gGrassLive, 0);
        InterlockedExchange(&g_gUnderLive, 0);
        return;
    }
    LONG nextLive = 0;
    LONG nextGrass = 0;
    LONG nextPom = 0;
    LONG nextDetail = 0;
    // Fox's other inputs at this draw: DSV = main depth, PS t3 = object velocity
    ID3D11RenderTargetView* curRtv = NULL;
    ID3D11DepthStencilView* dsv = NULL;
    ID3D11ShaderResourceView* objVel = NULL;
    ctx->OMGetRenderTargets(1, &curRtv, &dsv);
    ctx->PSGetShaderResources(3, 1, &objVel);
    ID3D11RenderTargetView* gb[3] = { NULL, NULL, NULL };
    AcquireSRWLockShared(&g_groundLock);
    for (int i = 0; i < 3; ++i)
    {
        gb[i] = g_gRtv[i];
        if (gb[i] != NULL) gb[i]->AddRef();
    }
    ReleaseSRWLockShared(&g_groundLock);

    ID3D11Resource* depthRes = NULL;
    if (dsv != NULL) dsv->GetResource(&depthRes);
    D3D11_TEXTURE2D_DESC dd = {};
    if (depthRes != NULL) static_cast<ID3D11Texture2D*>(depthRes)->GetDesc(&dd);
    int ok = depthRes != NULL && objVel != NULL && scene != NULL && gb[0] != NULL && gb[1] != NULL && gb[2] != NULL;
    if (ok)
    {
        D3D11_BUFFER_DESC sb = {};
        scene->GetDesc(&sb);
        ok = sb.ByteWidth >= sFirst * 16 + 480;
    }
    ok = ok && ground_depth_views(dev, depthRes);
    ok = ok && ground_copy_for(dev, gb[0], &g_gAlbCopy, &g_gAlbCopyS) && ground_copy_for(dev, gb[1], &g_gNrmCopy, &g_gNrmCopyS);
    if (ok)
    {
        D3D11_TEXTURE2D_DESC ad = {};
        g_gAlbCopy->GetDesc(&ad);
        ok = ad.Width == dd.Width && ad.Height == dd.Height;   // the G-buffer we hold belongs to this view
    }
    if (ok)   // the material target: ground classes and the foliage test of the contact pass
    {
        ID3D11Resource* mr = NULL;
        gb[2]->GetResource(&mr);
        if (mr != g_gMatRes)
        {
            ground_rel(g_gMatS);
            ground_rel(g_gMatRes);
            D3D11_RENDER_TARGET_VIEW_DESC vd = {};
            gb[2]->GetDesc(&vd);
            D3D11_SHADER_RESOURCE_VIEW_DESC sd = {};
            sd.Format = vd.Format;
            sd.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
            sd.Texture2D.MipLevels = 1;
            if (mr != NULL && SUCCEEDED(dev->CreateShaderResourceView(mr, &sd, &g_gMatS)))
            {
                g_gMatRes = mr;
                mr = NULL;
            }
        }
        ground_rel(mr);
    }
    if (!ok)
    {
        double now = water_now();
        if (!g_gWarnedNoRtv || (now - g_gLogT) > 30.0)
        {
            g_gWarnedNoRtv = 1;
            g_gLogT = now;
            char line[240];
            sprintf_s(line, sizeof(line), "mgsvcs_core: ground skipped a frame: depth %d, object velocity %d, scene %d, "
                "G-buffer %d (%ld terrain draws seen), copies %d", depthRes != NULL, objVel != NULL, scene != NULL,
                gb[0] != NULL && gb[1] != NULL && gb[2] != NULL, (long)g_gGbufDraws, g_gAlbCopy != NULL && g_gNrmCopy != NULL);
            log_core(line);
        }
    }
    else
    {
        double now = water_now();
        float dt = g_gLastT < 0.0 ? 0.016f : (float)(now - g_gLastT);
        dt = dt < 0.0f ? 0.0f : (dt > 0.1f ? 0.1f : dt);
        g_gLastT = now;
        LONG frame = InterlockedIncrement(&g_gFrames);

        GroundSaved saved;
        ground_save(ctx, saved);
        ctx->OMSetRenderTargets(0, NULL, NULL);   // the depth is read below
        const int prints = g_groundOn;             // footprints on; else this frame only serves the relief (ADR-0054)

        GroundParams p = {};
        p.g0[0] = g_gCell; p.g0[1] = g_gRange; p.g0[2] = dt; p.g0[3] = (float)frame;
        p.g1[0] = g_gContactH; p.g1[1] = g_gBelow; p.g1[2] = g_gDepth; p.g1[3] = g_gFade;
        p.g2[0] = g_gRim; p.g2[1] = g_gBump; p.g2[2] = g_gCompact; p.g2[3] = (float)g_gSteps;
        p.g3[0] = (float)g_gDebug; p.g3[1] = (float)g_gTest; p.g3[2] = g_gBlockH; p.g3[3] = 1.0f;
        LONG roads = InterlockedExchange(&g_gRoadDraws, 0);
        p.g5[0] = g_gSoftRoad;
        p.g5[1] = (roads > 0 && g_gRoadSrv != NULL) ? 1.0f : 0.0f;   // the road mask was drawn this frame
        // real depth (amendment 4): stages ready + the switch on -> the next frame's terrain goes through them
        if (prints && g_gTess && ground_tess_prepare(dev) && g_gPrintF.s != NULL && g_gTiles.s != NULL)
        {
            nextLive = 1;
            p.g2[3] = 0.0f;   // the geometry has the depth now: no parallax march in the decal
        }
        p.g5[2] = nextLive ? 1.0f : 0.0f;   // prints in the domain shader
        p.g5[3] = g_gTessEdge;
        // ground relief (ADR-0054): one build step per frame, then live: 1 = geometry on the same stages (also without
        // prints), 2 = parallax (our terrain pixel shader, amendment 1)
        int reliefLive = 0;
        if (g_gRelief && eyeOk && ground_tess_prepare(dev) && ground_relief_prepare(dev) && g_gPrintF.s != NULL &&
            g_gTiles.s != NULL)
        {
            ground_relief_step(ctx, dev);
            AcquireSRWLockShared(&g_groundLock);
            int tables = g_gTerrSeen && g_gTerrSrv[0] != NULL && g_gTerrSrv[1] != NULL && g_gTerrSrv[2] != NULL &&
                g_gTerrSrv[3] != NULL;
            ReleaseSRWLockShared(&g_groundLock);
            if (tables && ground_relief_built())
            {
                reliefLive = g_gRelief == 2 ? (ground_pom_prepare(dev, 0) ? 2 : 0) : 1;
            }
        }
        // amendment 4: on the tessellated ground our pixel shader marches the detail finer than the triangles
        const int detailLive = reliefLive == 1 && g_gReliefTessDetail && ground_pom_prepare(dev, 1);
        // the road mask drawn from above during this frame's G-buffer pass (frame - 1: counted before this draw). The decals
        // that draw it are recorded on another thread, so in 10-20 % of frames this check ran before they were counted and
        // the roads lost their "keep flat" mask for one frame: the carved road jumped against the sun's shadow map and the
        // whole ground flashed dark (ADR-0069 am. 6, measured: "roads" flipped 6-37 times in 5 s). Held for 30 frames once
        // seen; the mask itself is complete every frame (the terrain reads the last frame's, before this frame's clear).
        static int s_roadsHold = 0;
        const int roadsSeen = g_gRoadTopRtv != NULL && g_gRoadTopPrep >= frame - 2 && g_gRoadTopPrep <= frame && g_gRoadTopDraws > 0;
        s_roadsHold = roadsSeen ? 30 : (s_roadsHold > 0 ? s_roadsHold - 1 : 0);
        int roadsNow = g_gRoadTopRtv != NULL && s_roadsHold > 0;
        float balance = (g_gRoadTopRtv != NULL && reliefLive == 1) ? (g_gReliefBalance < 0.0f ? 0.0f :
            (g_gReliefBalance > 1.0f ? 1.0f : g_gReliefBalance)) : 0.0f;
        if (g_gReliefCb != NULL)
        {
            GroundReliefParams rp = {};
            rp.rl0[0] = eye[0]; rp.rl0[1] = eye[1]; rp.rl0[2] = eye[2]; rp.rl0[3] = reliefLive == 1 ? 1.0f : 0.0f;
            rp.rl1[0] = g_gReliefNear; rp.rl1[1] = g_gReliefFar > g_gReliefNear ? g_gReliefFar : g_gReliefNear + 0.01f;
            rp.rl1[2] = g_gReliefEdge > 0.005f ? g_gReliefEdge : 0.005f; rp.rl1[3] = g_gReliefEdgePerM;
            rp.rl2[0] = g_gReliefStrength; rp.rl2[1] = (float)g_gReliefGpu.n; rp.rl2[2] = g_gReliefMax;
            rp.rl2[3] = (float)g_gReliefDebug;
            memcpy(rp.afgh, g_gReliefAfgh, sizeof(rp.afgh));
            memcpy(rp.mafr, g_gReliefMafr, sizeof(rp.mafr));
            rp.rl3[0] = proj[0]; rp.rl3[1] = proj[1];
            rp.rl3[2] = proj[2] > 0.0f ? 1.0f / proj[2] : 0.0f; rp.rl3[3] = proj[3] > 0.0f ? 1.0f / proj[3] : 0.0f;
            rp.rl4[0] = reliefLive == 2 ? 1.0f : 0.0f; rp.rl4[1] = g_gReliefPomSteps; rp.rl4[2] = g_gReliefPomTravel;
            rp.rl4[3] = balance;
            rp.rl5[0] = g_gRoadTopOrigin[0]; rp.rl5[1] = g_gRoadTopOrigin[1];
            rp.rl5[2] = GROUND_ROADTOP_N * GROUND_ROADTOP_CELL; rp.rl5[3] = roadsNow ? 1.0f : 0.0f;
            rp.rl6[0] = detailLive ? 1.0f : 0.0f;
            for (int k = 0; k < 16; ++k)
            {
                rp.lift[k] = g_gReliefSigmaOk ? balance * g_gReliefTop * g_gReliefSigma[k] : 0.0f;
            }
            ctx->UpdateSubresource(g_gReliefCb, 0, NULL, &rp, 0, 0);
            // diagnosis (2026-10-26, ADR-0069 am. 6): the "dark ground in some frames" fault needs 3D Terrain + the shadow-map
            // sun path; count how often each per-frame input of the carved surface flips, logged every 5 s
            static int s_prev[4] = { -1, -1, -1, -1 };
            static float s_prevLift = -1.0f;
            static LONG s_flips[5] = { 0, 0, 0, 0, 0 };
            static LONG s_frames = 0;
            static DWORD s_logT = 0;
            const int cur[4] = { reliefLive, roadsNow, g_gReliefSigmaOk, detailLive };
            for (int k = 0; k < 4; ++k)
            {
                if (s_prev[k] >= 0 && s_prev[k] != cur[k]) ++s_flips[k];
                s_prev[k] = cur[k];
            }
            if (s_prevLift >= 0.0f && fabsf(s_prevLift - rp.lift[0]) > 1e-4f) ++s_flips[4];
            s_prevLift = rp.lift[0];
            ++s_frames;
            const DWORD nowT = GetTickCount();
            if (nowT - s_logT > 5000u)
            {
                char line[300];
                _snprintf_s(line, sizeof(line), _TRUNCATE,
                    "mgsvcs_core: ground relief per-frame inputs, last %ld frames: flips: live %ld (now %d), roads %ld (now %d), lift "
                    "stats %ld (now %d), detail %ld (now %d), lift value %ld (now %.4f m)", (long)s_frames, (long)s_flips[0], cur[0],
                    (long)s_flips[1], cur[1], (long)s_flips[2], cur[2], (long)s_flips[3], cur[3], (long)s_flips[4], (double)rp.lift[0]);
                log_core(line);
                s_logT = nowT;
                s_frames = 0;
                memset(s_flips, 0, sizeof(s_flips));
            }
        }
        // road mask log: a copy of the mask round the camera every 5 s, counted once it is read back
        ground_rb_tick(g_gRbRoad);
        if (const unsigned char* md = ground_rb_data(g_gRbRoad))
        {
            long disc = 0, flat = 0, touched = 0;
            for (int y = 0; y < 2 * GROUND_ROADDIAG_R; ++y)
            {
                const unsigned char* row = md + (size_t)y * g_gRbRoad.rowBytes;
                for (int x = 0; x < 2 * GROUND_ROADDIAG_R; ++x)
                {
                    const int dx = x - GROUND_ROADDIAG_R, dy = y - GROUND_ROADDIAG_R;
                    if (dx * dx + dy * dy > GROUND_ROADDIAG_R * GROUND_ROADDIAG_R) continue;
                    const unsigned char a = row[x * 4 + 3];
                    ++disc;
                    flat += a >= 13;      // the shader flattens fully from 5 % opacity
                    touched += a > 0;
                }
            }
            ground_rb_release(g_gRbRoad);
            char line[240];
            _snprintf_s(line, sizeof(line), _TRUNCATE, "mgsvcs_core: ground relief road mask: %ld + %ld decal draws "
                "(NewTerrain_Decal + _DecalOrthogonal); ground within 6 m of the camera: %.0f %% flattened (decal >= 5 %%), "
                "%.0f %% under any decal", g_gRoadDiagFam[0], g_gRoadDiagFam[1], disc ? 100.0 * flat / disc : 0.0,
                disc ? 100.0 * touched / disc : 0.0);
            log_core(line);
        }
        if (reliefLive == 1 && g_gRoadTopTex != NULL && g_gRbRoad.state == 0 && now - g_gRoadDiagT > 5.0)
        {
            g_gRoadDiagT = now;
            if (!roadsNow)
            {
                log_core("mgsvcs_core: ground relief road mask: no Fox road decal drawn this frame, nothing flattened");
            }
            else if (ground_rb_texture(dev, g_gRbRoad, 2 * GROUND_ROADDIAG_R, 2 * GROUND_ROADDIAG_R, DXGI_FORMAT_R8G8B8A8_UNORM, 4))
            {
                const UINT c = GROUND_ROADTOP_N / 2;
                D3D11_BOX box = { c - GROUND_ROADDIAG_R, c - GROUND_ROADDIAG_R, 0, c + GROUND_ROADDIAG_R, c + GROUND_ROADDIAG_R, 1 };
                ctx->CopySubresourceRegion(g_gRbRoad.st, 0, 0, 0, 0, g_gRoadTopTex, 0, &box);
                g_gRoadDiagFam[0] = g_gRoadTopFam[0];
                g_gRoadDiagFam[1] = g_gRoadTopFam[1];
                ground_rb_copied(g_gRbRoad);
            }
        }
        if (reliefLive != (int)g_gReliefLive)
        {
            char line[120];
            _snprintf_s(line, sizeof(line), _TRUNCATE, "mgsvcs_core: ground relief %s", reliefLive == 2 ? "live (parallax)" :
                (reliefLive ? "live (geometry)" : "not live"));
            log_core(line);
        }
        InterlockedExchange(&g_gReliefLive, reliefLive);
        if (reliefLive) InterlockedIncrement(&g_gReliefLiveFrames);
        else InterlockedExchange(&g_gReliefLiveFrames, 0);
        nextPom = reliefLive == 2;
        nextDetail = detailLive;
        nextLive = nextLive || reliefLive == 1;
        // grass bend (ADR-0051): our grass VS compiled once the switch is on; latched for the next frame
        if (g_gGrass && g_gGrassVs == NULL && !g_gGrassFailed)
        {
            static const D3D_SHADER_MACRO gm[] = { { "GRASS_BEND", "1" }, { NULL, NULL } };
            ID3DBlob* gb = water_compile_entry("ground_grass_vs.hlsl", "vs_5_0", gm, "vs_main");
            g_inCreateMagenta = 1;
            if (gb != NULL) dev->CreateVertexShader(gb->GetBufferPointer(), gb->GetBufferSize(), NULL, &g_gGrassVs);
            g_inCreateMagenta = 0;
            if (gb != NULL) gb->Release();
            g_gGrassFailed = g_gGrassVs == NULL;
            log_core(g_gGrassVs != NULL ? "mgsvcs_core: ground grass bend ready" : "mgsvcs_core: ground grass bend FAILED to compile");
        }
        nextGrass = g_gGrass && g_gGrassVs != NULL;
        // amendment 6: contact from below, when this frame's map was drawn
        LONG under = InterlockedExchange(&g_gUnderDraws, 0);
        // `frame` was just incremented: the map of this frame was prepared under frame - 1
        int underNow = g_gUnderLive && under > 0 && g_gUnderPrepFrame == frame - 1 && g_gUnderSrv != NULL;
        p.g8[0] = underNow ? 1.0f : 0.0f;
        if (g_gUnderLive)
        {
            if (underNow) ++g_gUnderUsed;
            else ++g_gUnderUnused;
        }
        p.g8[1] = g_gUnderOrigin[0];
        p.g8[2] = g_gUnderOrigin[1];
        p.g8[3] = g_gUnderOrigin[2];
        if ((now - g_gUnderLogT) > 30.0 && g_gUnder)
        {
            g_gUnderLogT = now;
            char line[200];
            _snprintf_s(line, sizeof(line), _TRUNCATE, "mgsvcs_core: ground contact from below: map used in %ld of %ld frames "
                "(last 30 s), %ld model draws replayed in all", g_gUnderUsed, g_gUnderUsed + g_gUnderUnused, (long)g_gUnderTotal);
            g_gUnderUsed = 0;
            g_gUnderUnused = 0;
            log_core(line);
        }
        // amendment 5: low bodies, rain, terrain layer tables
        p.g7[0] = g_gLieHeight;
        p.g7[1] = g_gLiePress;
        p.g7[2] = g_waterRainLevel < 0.0f ? 0.0f : (g_waterRainLevel > 1.0f ? 1.0f : g_waterRainLevel);
        AcquireSRWLockShared(&g_groundLock);
        int terrOk = g_gTerrSeen && g_gTerrSrv[0] != NULL && g_gTerrSrv[1] != NULL && g_gTerrSrv[2] != NULL && g_gTerrSrv[3] != NULL;
        ReleaseSRWLockShared(&g_groundLock);
        p.g7[3] = (g_gLayers && terrOk) ? 1.0f : 0.0f;
        memcpy(p.layAfgh, g_gLayerAfgh, sizeof(p.layAfgh));
        memcpy(p.layMafr, g_gLayerMafr, sizeof(p.layMafr));
        p.g6[0] = g_gGrassAngle; p.g6[1] = g_gGrassRadius; p.g6[2] = nextGrass ? 1.0f : 0.0f; p.g6[3] = g_gGrassRecover;
        p.g4[0] = (float)dd.Width; p.g4[1] = (float)dd.Height; p.g4[2] = 1.0f / dd.Width; p.g4[3] = 1.0f / dd.Height;
        memcpy(p.soft, g_gSoftExtra, sizeof(p.soft));
        p.soft[20] = g_gSoftSand;
        p.soft[21] = g_gSoftSoil;
        p.soft[19] = g_gSoftRock;
        p.soft[42] = g_gSoftGrass;
        p.soft[25] = g_gSoftOther;
        ctx->UpdateSubresource(g_gCb, 0, NULL, &p, 0, 0);
        D3D11_BOX box = { sFirst * 16, 0, 0, sFirst * 16 + 480, 1, 1 };
        ctx->CopySubresourceRegion(g_gScene, 0, 0, 0, 0, scene, 0, &box);
        if (prints)
        {

            // G-buffer copies first: the contact pass reads the normals (low bodies), the decal both
            ID3D11Resource* r0 = NULL;
            ID3D11Resource* r1 = NULL;
            gb[0]->GetResource(&r0);
            gb[1]->GetResource(&r1);
            ctx->CopyResource(g_gAlbCopy, r0);
            ctx->CopyResource(g_gNrmCopy, r1);
            ground_rel(r0);
            ground_rel(r1);

            // compute: reset -> contact -> cell
            ID3D11Buffer* cbs[1] = { g_gScene };
            ctx->CSSetConstantBuffers(2, 1, cbs);
            ctx->CSSetConstantBuffers(12, 1, &g_gCb);
            ctx->CSSetConstantBuffers(3, 1, &g_gTerrPsCb);
            ctx->CSSetConstantBuffers(5, 1, &g_gTerrVsCb);
            ctx->CSSetSamplers(0, 3, g_gSmp);
            ID3D11ShaderResourceView* terr[4] = {};
            AcquireSRWLockShared(&g_groundLock);
            for (int k = 0; k < 4; ++k)
            {
                terr[k] = p.g7[3] > 0.0f ? g_gTerrSrv[k] : NULL;
                if (terr[k] != NULL) terr[k]->AddRef();
            }
            ReleaseSRWLockShared(&g_groundLock);
            ID3D11ShaderResourceView* in[10] = { g_gDepthS, p.g5[1] > 0.0f ? g_gRoadSrv : NULL, objVel, g_gNrmCopyS, terr[0], terr[1],
                terr[2], terr[3], g_gMatS, p.g8[0] > 0.0f ? g_gUnderSrv : NULL };
            ID3D11ShaderResourceView* none[10] = {};
            ID3D11UnorderedAccessView* uav[7] = { g_gGround.u, g_gPrint.u, g_gMeta.u, g_gPrintF.u, g_gTiles.u, g_gTrample.u,
                g_gTrampleF.u };
            ID3D11UnorderedAccessView* nu[7] = {};
            ctx->CSSetShaderResources(0, 10, in);
            ctx->CSSetUnorderedAccessViews(0, 7, uav, NULL);
            ctx->CSSetShader(g_gCs[0], NULL, 0);
            ctx->Dispatch(GROUND_GN / 8, GROUND_GN / 8, 1);
            ctx->CSSetShader(g_gCs[1], NULL, 0);
            ctx->Dispatch((dd.Width + 7) / 8, (dd.Height + 7) / 8, 1);
            if (p.g8[0] > 0.0f)
            {
                ctx->CSSetShader(g_gCs[3], NULL, 0);
                ctx->Dispatch(GROUND_UNDER_N / 8, GROUND_UNDER_N / 8, 1);
            }
            const UINT zero4[4] = { 0, 0, 0, 0 };
            ctx->ClearUnorderedAccessViewUint(g_gTiles.u, zero4);
            ctx->CSSetShader(g_gCs[2], NULL, 0);
            ctx->Dispatch(GROUND_GN / 8, GROUND_GN / 8, 1);
            ctx->CSSetUnorderedAccessViews(0, 7, nu, NULL);
            ctx->CSSetShaderResources(0, 10, none);
            for (int k = 0; k < 4; ++k) ground_rel(terr[k]);

            // decal into Fox's G-buffer RT0 / RT1, from the copies taken above
            ID3D11RenderTargetView* outs[2] = { gb[0], gb[1] };
            ctx->OMSetRenderTargets(2, outs, NULL);
            ctx->OMSetBlendState(NULL, NULL, 0xffffffff);
            ctx->OMSetDepthStencilState(NULL, 0);
            ctx->RSSetState(g_gRs);
            D3D11_VIEWPORT vp = { 0.0f, 0.0f, (float)dd.Width, (float)dd.Height, 0.0f, 1.0f };
            ctx->RSSetViewports(1, &vp);
            ctx->IASetInputLayout(NULL);
            ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
            ctx->VSSetShader(g_gVs, NULL, 0);
            ctx->GSSetShader(NULL, NULL, 0);
            ctx->HSSetShader(NULL, NULL, 0);
            ctx->DSSetShader(NULL, NULL, 0);
            ctx->PSSetShader(g_gPs, NULL, 0);
            ctx->PSSetConstantBuffers(2, 1, cbs);
            ctx->PSSetConstantBuffers(12, 1, &g_gCb);
            ID3D11ShaderResourceView* ps[9] = { g_gDepthS, p.g5[1] > 0.0f ? g_gRoadSrv : NULL, objVel, g_gAlbCopyS, g_gNrmCopyS, g_gPrintF.s, g_gTiles.s,
                g_gMeta.s, g_gMatS };
            ctx->PSSetShaderResources(0, 9, ps);
            ctx->PSSetSamplers(0, 2, g_gSmp);
            orig(ctx, 3, 0);
            ctx->PSSetShaderResources(0, 9, none);

            if (g_gRoadRtv != NULL)
            {
                const float zero[4] = { 0.0f, 0.0f, 0.0f, 0.0f };
                ctx->ClearRenderTargetView(g_gRoadRtv, zero);   // next frame's decals start from an empty mask
                InterlockedExchange(&g_gRoadNeedClear, 0);
            }
        }   // prints
        ground_restore(ctx, saved);

        if (!g_gLoggedFirst)
        {
            g_gLoggedFirst = 1;
            D3D11_SHADER_RESOURCE_VIEW_DESC od = {};
            objVel->GetDesc(&od);
            D3D11_RENDER_TARGET_VIEW_DESC v0 = {}, v1 = {};
            gb[0]->GetDesc(&v0);
            gb[1]->GetDesc(&v1);
            char line[260];
            sprintf_s(line, sizeof(line), "mgsvcs_core: ground first frame: %ux%u, depth format %d, object velocity view %d, "
                "G-buffer views %d / %d, scene cb at constant %u", dd.Width, dd.Height, (int)dd.Format, (int)od.Format,
                (int)v0.Format, (int)v1.Format, sFirst);
            log_core(line);
        }
        if ((now - g_gLogT) > 30.0)
        {
            g_gLogT = now;
            char line[160];
            sprintf_s(line, sizeof(line), "mgsvcs_core: ground running, %ld frames", (long)frame);
            log_core(line);
        }
    }
    ground_rel(curRtv);
    ground_rel(dsv);
    ground_rel(objVel);
    ground_rel(scene);
    ground_rel(depthRes);
    for (int i = 0; i < 3; ++i) ground_rel(gb[i]);
    dev->Release();
    InterlockedExchange(&g_gTessLive, nextLive);   // the next frame's terrain draws: all ours or all Fox's
    InterlockedExchange(&g_gPomLive, nextPom);
    InterlockedExchange(&g_gPomDetailLive, nextDetail);
    InterlockedExchange(&g_gGrassLive, nextGrass);
    InterlockedExchange(&g_gUnderLive, (g_gUnder && g_groundOn && g_gReady && g_gUnderDsv != NULL && !g_gIdle) ? 1 : 0);
}

static void ground_menu_section(void)
{
    if (!ground_armed())
    {
        menu_off_note("[ground] enable = 1");
        return;
    }
    menu_reset_button("ground");
    menu_about("Everything that moves presses the soft ground it touches: boots, hooves, tyres, a body lying in the dirt. "
        "The print stays where it was made (a world map round you), has a raised rim, darker compacted soil and real depth "
        "when seen at an angle. Rocks, roads you set aside and anything that never moves are left alone. Needs Fox's "
        "Motion Blur on (its motion pass tells what moves).",
        "Tracks behind you in sand and dirt, and readable trails of soldiers and animals.");
    bool on = g_groundOn != 0;
    if (ImGui::Checkbox("On##ground_on", &on))
    {
        g_groundOn = on ? 1 : 0;
    }
    if (g_gFailed)
    {
        ImGui::TextDisabled("Shaders failed to load: see mgsvcs_core.log.");
    }
    ImGui::SliderFloat("Print depth (m)##ground", &g_gDepth, 0.0f, 0.08f, "%.3f");
    ImGui::SliderFloat("Rim##ground", &g_gRim, 0.0f, 1.5f, "%.2f");
    ImGui::SliderFloat("Compacted colour##ground", &g_gCompact, 0.5f, 1.0f, "%.2f");
    ImGui::SliderFloat("Prints last (s)##ground", &g_gFade, 10.0f, 1200.0f, "%.0f");
    bool under = g_gUnder != 0;
    if (ImGui::Checkbox("Contact from below (3D)##ground", &under))
    {
        g_gUnder = under ? 1 : 0;
    }
    menu_help("Every moving model (Snake, soldiers, animals, vehicles) is also drawn from under the ground, so prints get "
        "the real sole, hoof, tyre or body shape and appear even where the camera cannot see the feet (grass, behind "
        "Snake). Off: prints from what the camera sees.");
    if (g_gUnder)
    {
        ImGui::TextDisabled("%ld model draws so far", (long)g_gUnderTotal);
    }
    ImGui::SliderFloat("Crawling / lying bodies press##ground", &g_gLiePress, 0.0f, 1.0f, "%.2f");
    menu_help("A crawling or lying body (its back up to the height below) presses a whole trough, not only its outline. "
        "0 = off.");
    ImGui::SliderFloat("Body height (m)##ground_lie", &g_gLieHeight, 0.2f, 0.8f, "%.2f");
    bool tess = g_gTess != 0;
    if (ImGui::Checkbox("Real depth (tessellation)##ground", &tess))
    {
        g_gTess = tess ? 1 : 0;
    }
    menu_help("The ground itself is split into small triangles where there are prints, so the dents have real depth: "
        "they cast shadows, Snake's feet sink in, and they hold up seen along the ground. Only near you and only where "
        "something was pressed; the rest of the terrain is Fox's. Turns on from the next frame.");
    // Grass bend (ADR-0051) ARCHIVED 2026-10-17 (human: "still doesn't work, remove it for now"): off, kept behind a
    // collapsed node per the keep-old-work rule; nothing runs unless it is switched on here or in the INI.
    if (ImGui::TreeNode("Archived: grass bend (not working)##ground_grass"))
    {
        bool grass = g_gGrass != 0;
        if (ImGui::Checkbox("Grass bends and stays flattened##ground", &grass))
        {
            g_gGrass = grass ? 1 : 0;
        }
        ImGui::TextDisabled("Archived: bushes and swaying foliage still disturb it. Off by default.");
        if (g_gGrass)
        {
            ImGui::SliderFloat("Flattened up to (rad)##grass", &g_gGrassAngle, 0.2f, 1.5f, "%.2f");
            ImGui::SliderFloat("Rises again in (s)##grass", &g_gGrassRecover, 3.0f, 300.0f, "%.0f");
        }
        ImGui::TreePop();
    }
    if (g_gTess)
    {
        ImGui::SliderFloat("Detail (m)##ground_tess", &g_gTessEdge, 0.02f, 0.15f, "%.3f");
        if (g_gTessFailed)
        {
            ImGui::TextDisabled("Tessellation shaders failed to load: see mgsvcs_core.log.");
        }
        else
        {
            ImGui::TextDisabled("%ld terrain draws through it so far", (long)g_gTessDraws);
        }
    }
    // Ground relief (ADR-0054): new layer, off by default; also in the player menu (WORLD > Ground relief)
    ImGui::SeparatorText("NOW TESTING: ground relief (ADR-0054)");
    const char* modes[] = { "Off", "Real geometry (tessellation)", "Parallax (picture only)" };
    if (ImGui::Combo("Ground relief##ground", &g_gRelief, modes, 3) && g_gRelief)
    {
        g_gReliefTech = g_gRelief;   // the player menu's Technique row follows
    }
    menu_help("The terrain near you gets shape: sand ripples, ruts, stones and rock plates, rebuilt from the bumps Fox's "
        "own ground textures already describe (no texture changed). Real geometry reshapes the ground (outlines, contact "
        "shadows; roads stay flat); parallax shifts the ground's picture so it looks carved while the shape stays flat. "
        "Works with footprints off. Built once per map in the first quarter second, then live.");
    if (g_gRelief)
    {
        ImGui::SliderFloat("Strength##relief", &g_gReliefStrength, 0.0f, 3.0f, "%.2f");
        menu_help("1 = the depth the textures describe (sand ripples about 2 cm, rock plates up to about 10 cm).");
        if (g_gRelief == 1)
        {
            ImGui::SliderFloat("Up / down balance##relief", &g_gReliefBalance, 0.0f, 1.0f, "%.2f");
            menu_help("0 = only pressed down (things standing on the ground float over the dips). 1 = centred: half up, "
                "half down, so things float half as much and sink a little into the bumps instead. Roads stay flat "
                "either way (Fox's road decals are drawn from above into a mask).");
            bool detail = g_gReliefTessDetail != 0;
            if (ImGui::Checkbox("Parallax detail on the geometry##relief", &detail))
            {
                g_gReliefTessDetail = detail ? 1 : 0;
            }
            menu_help("Amendment 4: the triangles cannot be finer than about 3 cm, so pebbles smaller than that come out as "
                "random lumps. With this on, the ground's pixel shader adds the detail the triangles miss (a parallax march "
                "over the difference only). Off = triangles alone, for comparing.");
            if (g_gPomDetailFailed) ImGui::TextDisabled("The detail shaders failed to load (see mgsvcs_core.log).");
        }
        else
        {
            ImGui::SliderFloat("Parallax steps##relief", &g_gReliefPomSteps, 4.0f, 48.0f, "%.0f");
            ImGui::SliderFloat("Parallax sideways limit##relief", &g_gReliefPomTravel, 1.0f, 10.0f, "%.1f");
            menu_help("More steps = cleaner carved edges, more work. The limit stops a very low view from smearing the "
                "ground into long streaks.");
        }
        ImGui::SliderFloat("Deepest (m)##relief", &g_gReliefMax, 0.01f, 0.25f, "%.2f");
        ImGui::SliderFloat("Full depth up to (m)##relief", &g_gReliefNear, 2.0f, 40.0f, "%.0f");
        ImGui::SliderFloat("Gone at (m)##relief", &g_gReliefFar, 4.0f, 60.0f, "%.0f");
        ImGui::SliderFloat("Finest triangle (m)##relief", &g_gReliefEdge, 0.01f, 0.10f, "%.3f");
        ImGui::SliderFloat("Triangle growth per m##relief", &g_gReliefEdgePerM, 0.001f, 0.03f, "%.4f");
        menu_help("Smaller = finer shapes and more triangles. Farther than 'gone at' the ground is Fox's own.");
        if (ImGui::TreeNode("Height build##relief"))
        {
            ImGui::SliderFloat("Steepest slope kept##relief", &g_gReliefSlope, 0.5f, 5.0f, "%.2f");
            ImGui::SliderFloat("Longest wave kept (x 4 m)##relief", &g_gReliefCutoff, 0.05f, 1.0f, "%.2f");
            ImGui::SliderFloat("Flat top above (sigma)##relief", &g_gReliefTop, 0.5f, 4.0f, "%.2f");
            ImGui::SliderFloat("Top rounding (sigma)##relief", &g_gReliefSoft, 0.1f, 2.0f, "%.2f");
            menu_help("Changing these rebuilds the heights (a quarter second).");
            bool nocull = g_gReliefDebug != 0;
            if (ImGui::Checkbox("Debug: no view culling##relief", &nocull))
            {
                g_gReliefDebug = nocull ? 1 : 0;
            }
            ImGui::TreePop();
        }
        if (g_gReliefFailed)
        {
            ImGui::TextDisabled("Relief shaders failed to load: see mgsvcs_core.log.");
        }
        else if (g_gReliefLive)
        {
            ImGui::TextDisabled("Live, %s (%u layers of %u texels; %ld parallax draws).", g_gReliefLive == 2 ? "parallax" :
                "geometry", (unsigned)RELIEF_BUILT_LAYERS, g_gReliefGpu.n, (long)g_gPomDraws);
        }
        else
        {
            ImGui::TextDisabled("Not live yet: building (layer %u of %d) or waiting for Fox's terrain (needs Motion Blur on).",
                g_gReliefLayer < (UINT)RELIEF_BUILT_LAYERS ? g_gReliefLayer : (UINT)RELIEF_BUILT_LAYERS, RELIEF_BUILT_LAYERS);
        }
    }
    ImGui::SeparatorText("How soft each ground is (0 = no prints)");
    bool layers = g_gLayers != 0;
    if (ImGui::Checkbox("Ground types from the terrain layers (sand, mud, rock)##ground", &layers))
    {
        g_gLayers = layers ? 1 : 0;
    }
    menu_help("Reads which of the map's terrain textures is on top at each spot (as Fox's terrain shader does): mud prints "
        "deeper and darker than dry earth, sand deeper than gravel, bare rock and stones take none. Afghanistan and Africa "
        "tables in mgsvcs.ini (layers_afgh / layers_mafr, 16 values, +2 = mud). Off: the coarse classes below.");
    ImGui::SliderFloat("Sand / dusty dirt##ground", &g_gSoftSand, 0.0f, 1.0f, "%.2f");
    ImGui::SliderFloat("Soil / earth / mud##ground", &g_gSoftSoil, 0.0f, 1.0f, "%.2f");
    ImGui::SliderFloat("Grass##ground", &g_gSoftGrass, 0.0f, 1.0f, "%.2f");
    ImGui::SliderFloat("Rock / stones / gravel##ground", &g_gSoftRock, 0.0f, 1.0f, "%.2f");
    ImGui::SliderFloat("Other ground (index 25)##ground", &g_gSoftOther, 0.0f, 1.0f, "%.2f");
    ImGui::SliderFloat("Roads, paths, pads (Fox decals)##ground", &g_gSoftRoad, 0.0f, 1.0f, "%.2f");
    menu_help("Fox's terrain tags each spot with the class of its top layer (sand / dirt, soil, rock, grass). "
        "Concrete, buildings, rock models and everything else are never pressed.");
    if (ImGui::TreeNode("Advanced##ground"))
    {
        ImGui::SliderFloat("Contact height (m)##ground", &g_gContactH, 0.02f, 0.3f, "%.2f");
        menu_help("How close above the ground a moving surface must be to press it.");
        ImGui::SliderFloat("Below-ground tolerance (m)##ground", &g_gBelow, 0.0f, 0.3f, "%.2f");
        ImGui::SliderFloat("Slope strength##ground", &g_gBump, 0.0f, 3.0f, "%.2f");
        ImGui::SliderInt("Parallax steps##ground", &g_gSteps, 0, 16);
        ImGui::SliderFloat("Range (m)##ground", &g_gRange, 5.0f, 25.0f, "%.0f");
        ImGui::SliderFloat("Block height (m)##ground", &g_gBlockH, 0.1f, 2.0f, "%.2f");
        menu_help("Ground with something moving below this height is not marked 'seen free' (keeps trees from printing).");
        const char* tests[] = { "Ground classes (softness above)", "Any static surface" };
        ImGui::Combo("Soft ground is##ground", &g_gTest, tests, 2);
        const char* views[] = { "Off (the look)", "Prints in red", "Contact map (blue free, green moving)", "Ground test (blue hard .. yellow soft, red moving)" };
        ImGui::Combo("Debug view##ground", &g_gDebug, views, 4);
        ImGui::TreePop();
    }
}
