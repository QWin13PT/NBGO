// MGSV-CS motorcycle layer (side project, analysis/motorcycle_recon.md "Plugin layer"). Included once in
// mgsvcs_core.cpp after mgsvcs_ground.h (same translation unit: uses log_core, water_now).
//
// P1: the bike and its rider lean into turns. The game's physics body (a light vehicle, tuned to stay upright) is not
// touched; only what is drawn changes, in every pass (G-buffer, object velocity, sun shadow cascades).
//
// How Fox feeds a skinned draw (VERIFIED in bike_turn.rdc, tools/rdc_find_bike.py): on its deferred context it Maps
// (WRITE_DISCARD) a few cbuffers in this order, then draws:
//   cVSObject b5, 208 B: rows 0-3 view x world, rows 4-7 world (3x4, translation in column 3), row 9 eye
//   VSBones   b6, 3072 B: g_vsBone 32 x 3x4 model-space bone matrices at 0, g_vsPrevBone (previous frame) at 1536
// Later draws of the same object reuse those buffers, so an edit at the bones' Unmap covers all its meshes.
//
// The bike = the object drawn with the bike body's index count (19305, bik0_main0_def.fmdl mesh 0); its world is
// latched at that draw (the one nearest the camera when several are on screen). On later uploads an object whose world
// sits on the bike's predicted position with the same heading is the bike; another object within kBikeRiderRadius with
// nearly the same heading is the rider (Snake's body, head, hands, gear are separate draws sharing one world).
// Lean = atan(speed * yaw rate / g) * gain, clamped, smoothed; bone' = L * bone with L the rotation about the bike's
// forward axis through its ground point (bike: model space directly; rider: the same world rotation moved into his
// model space). Previous-frame bones get the previous lean so motion vectors stay right.

// ---- settings ([bike])
static int g_bikeEnable = 0;          // arms the upload hooks (restart)
static int g_bikeLean = 1;            // live switch (menu); on since 2026-10-15 (tested in game, human: "works great")
static float g_bikeGain = 0.75f;      // x the physical lean angle (1.0 before the 6th test: "better with less")
static float g_bikeMaxDeg = 52.0f;    // clamp (40 before the 4th test)
static float g_bikeSmooth = 0.10f;    // s, time constant of the lean (0.15 before the physics-body source)
static float g_bikeMinSpeed = 1.5f;   // m/s below which the lean fades to 0
static int g_bikeDebug = 0;           // log detections
static int g_bikeGrip = 1;            // (on since 2026-10-15, tested) R2 handling layer: no sideways sliding, turn rate limited by speed (menu)
static float g_bikeGripSide = 15.0f;  // m/s^2: the most sideways velocity removed per second (tyre grip ~1.5 g)
static float g_bikeSlipTime = 0.08f;  // s: time constant of the sideways-slip removal
static float g_bikeTurnLatG = 1.0f;   // g: lateral acceleration a turn may reach (1 g = 45 deg lean)
static float g_bikeTurnLow = 0.47f;   // rad/s per m/s: low-speed turn rate from the steering geometry (35 deg, 1.5 m)
static float g_bikeSlipFade = 3.0f;   // m/s: the slide removal fades in from 1 m/s up to this speed
static int g_bikePushKey = VK_F1;     // write test: a forward shove of 4 m/s
static int g_bikeSpawnProbe = 1;      // spawn recon (mgsvcs_bikespawn.h): its Lua module is loaded; acts only on the dev button
// the spawn module (mgsvcs_bikespawn.h, needs the Lua bridge mgsvcs_hitlua.h) fills these in when it is compiled in;
// without it the bike layer builds and runs, just without the spawn menu
static void (*g_bikeSpawnMenuFn)(void) = NULL;       // developer tests: the spawn probe
static void (*g_bikeSpawnMainMenuFn)(void) = NULL;   // main section: "Spawn the motorcycle"
static int g_bikeEngineSound = 1;     // [bike] engine_sound: the synthesized engine (mgsvcs_bike_audio.h), menu, saved
static float g_bikeEngineVol = 0.7f;  // [bike] engine_volume
static int g_bikeEngineCrank = 0;     // [bike] engine_crank: starter-motor crank before the engine catches (off: human
                                      // 2026-10-17 "the previous sound was better"; the key delay stays)
static void bike_audio_frame(double now, float v, float eyeDist);
static void bike_audio_menu(void);
static void bike_icon_menu(void);
static int g_bikeIcon = 1;            // [bike] icon: our motorcycle icon at the bike's prompt (mgsvcs_bike_icon.h)
static double g_biNearT = -100.0;     // last time the bike was drawn within 9 m of the camera
static int g_bikeIdroid = 0;          // [bike] idroid_bike: the 4WD the iDroid brings is the motorcycle (mgsvcs_bike_idroid.h)
static int g_bsExtra = 1;             // [bike] extra: free roam loads the map's bike pack when installed (mgsvcs_bikespawn.h)
static int g_bikeDevTests = 0;        // F1 push / Shift+F1 tip-over only when on (review: F1 by accident shoved the bike)
static float g_bikeBrake = 8.0f;      // m/s^2 while S / left trigger is held and moving forward (0 = game brakes only)
static int g_bikeRecon = 0;           // run the memory / input recon by itself once per session (no menu steps)
static int g_bikeReconStarted = 0;
static float g_bikeAccel = 3.0f;      // m/s^2 extra pull at full throttle (W / right trigger), fading to 0 at accel_vmax
static float g_bikeAccelVmax = 25.0f; // m/s (90 km/h; 35 = 126 km/h before 2026-10-17: at ~100 km/h the game froze the bike)
static int g_bikeFrozen = 0;          // the game stopped simulating the body (position not following its velocity)
static double g_bikeFrozenT0 = -100.0;
static float g_bikeFrozenPos[3] = { 0, 0, 0 };
static float g_bikeFrozenSpeed = 0.0f;
static int g_bikeFrozenN = 0;
static float g_bikeSlide = 0.5f;      // 0..1: throttle + steering lets the rear step out (Days Gone-style power slide)
// lean limits and falls (design B, tools/bike_lean_sim.py, human chose B 2026-10-15): the surface's grip sets the lean
// a turn may use (atan(mu) minus ground falling away from the turn); full stick asks for grip_safe of it, so steering
// alone never falls; a front tuck (beyond the grip without throttle) falls after 0.25 s or > 125 %, a throttle drift
// after 1 s or > 130 %; upright wheelspin / lock-up is only a warning. Warning = the drawn bike wobbles; a fall drops
// it onto its inside, slides it to a stop and ignores the driving inputs until it is picked up again.
static int g_bikeGripModel = 0;       // ARCHIVED 2026-10-15 (human: "too buggy, not worth it"): INI grip_model only, no menu
static float g_bikeMu = 0.75f;        // ground grip until surface detection exists (0.75 = packed dirt, 37 deg)
static float g_bikeGripSafe = 0.85f;  // share of the grip full stick asks for
static float g_bikeSafeG = 0.64f;     // = grip_safe x mu after slope, per frame (the assist's full-stick limit)
static float g_bikeGripUsed = 0.0f, g_bikeLeanAllow = 37.0f, g_bikeLeanNeed = 0.0f;   // for the menu / log
static int g_bikeGripState = 0;       // 0 grip, 1 warning, 2 sliding, 3 falling (rolled over, scraping), 4 picked up,
                                      // 5 lying with Snake off it (drawn down until he gets back on)
static int g_bikeFallRoll = 0;        // state 3: still rolling the carrier over (tip test: past ~105 deg the game throws
                                      // Snake off by itself and later stands the empty vehicle up again)
static double g_bikeGripT = 0.0;      // when the current state began (down / pick-up)
static float g_bikeSlideTime = 0.0f, g_bikeASide = 0.0f, g_bikeALon = 0.0f, g_bikeVfPrev = 0.0f;
static float g_bikeCrashSide = 1.0f;  // + = falls onto its left (+X)
static float g_bikeWobble = 0.0f;     // warning: wobble amplitude (rad) for the drawn lean
static volatile LONG g_bikeSuppressDrive = 0;   // while down: W / S / A / D, triggers and stick hidden from the game
// the hiding only counts while confirmed within the last 0.15 s (review 2026-10-15: the flags were set inside the
// handling block, which stops running when the body is lost, the carrier tips or the menu switch goes off -> S stayed
// hidden from the game, even on foot)
static int bike_sup_rev(void);
static int bike_sup_drive(void);
static volatile LONG g_bikeFalls = 0;
static int g_bikeRevPlugin = 1;       // reverse by the plugin: when stopped, S / left trigger are hidden from the game (so
                                      // its look-back reverse animation never starts) and the plugin paddles backwards
static volatile LONG g_bikeSuppressRev = 0;   // hide S / left trigger from the game right now
static volatile double g_bikeSuppressRevT = -100.0, g_bikeSuppressDriveT = -100.0;   // last confirmed (watchdog)
static int g_bikeRevPose = 0;         // P2: riding pose kept while the GAME reverses. Off by default since 2026-10-15: parts
                                      // missing from the cache (other LODs) floated / flashed; the plugin reverse avoids the case
static int g_bikeAssist = 1;          // R2: steer like a motorcycle from the stick / A-D (else only the turn-rate limit)
static float g_bikeAssistLow = 0.5f;  // rad/s per m/s at low speed (0.5 = 2 m tightest circle; 0.4 before the 4th test)
static float g_bikeAssistG = 1.25f;   // g at speed (1.25 g = 51 deg lean; 1.0 before the 4th test: "should curve more")
static float g_bikeSteerTau = 0.15f;  // s: how fast the turn rate follows the input
static float g_bikeRevMax = 1.5f;     // m/s: reverse no faster than paddling with the feet
static float g_bikePaddleV = 0.0f;    // the plugin reverse's current paddle speed (m/s, negative)
static float g_bikeEngineBrake = 0.8f;   // m/s^2 off the throttle (+ air drag), the pack's engine braking is weak
static int g_bikeLegs = 1;            // (on since 2026-10-15, tested) P2: feet on the pegs, left foot down when stopped, both when reversing (menu)
static int g_bikeSpin = 1;            // roll the front wheel (the game spins only driven wheels; the bike is rear-drive)
// passengers (human 2026-10-17: "D-Dog jumps on the bike ... but when it leans it doesn't sync"; asked for one rule for
// every buddy and outfit): anything that RIDES WITH the bike - inside its outline and not drifting through it for
// kBikePaxAge s while it moves - leans with it, like the rider. Speed is the filter: at kBikeMinPaxSpeed a passer-by
// drifts kBikePaxDrift m in well under kBikePaxAge. On by default since 2026-10-21 (tested by the human 10-17 / 10-18:
// "a lot better"); menu toggle
static int g_bikeLeanPax = 1;
// bike lights recon L1 (mgsvcs_bike_lights.h, analysis/bike_lights_native.md): [bike] light_probe = 1, read-only, INI only
static int g_bikeLightProbe = 0;
static void bike_lp_mark(void);
static void bike_lp_frame(double now);
// NATIVE lean (mgsvcs_bike_native.h, analysis/bike_lights_native.md): the lean goes into Fox's own pose (the bike model's
// world matrix), so its lights, glows, smoke and attachments lean with it; the draw-time palette lean is skipped then
static int g_bikeNativeLean = 0;    // [bike] native_lean (menu, saved; off by default: one layer at a time)
static int g_bikeNativeRider = 0;   // [bike] native_rider (mode 1 only): the rider and passengers leaned by the game too
static int g_bikeNativeMode = 2;    // [bike] native_mode: 2 = bone pose (default), 1 = model world (archived: no effect)
static int g_bikeNativeAllBones = 1;   // [bike] native_pose_all: 0 = only the root bone (if the pose is parent-relative)
static float g_nlLean = 0.0f;       // the lean the game's pose got last (rad), and when
static double g_nlT = -100.0;
static volatile LONG g_nlState = 0;   // 0 not tried, 1 installing, 2 installed, 3 refused (logged)
static volatile LONG g_nlHits = 0, g_nlBikes = 0;
static int bike_nl_active(void);
static void bike_nl_frame(double now);
// lights follow the lean (mgsvcs_bike_lightsfollow.h): the bike's object world is leaned (glow meshes included) and its
// lights (beam, tail) turned with it; the bone lean is then for the rider / passengers only
static int g_bikeLightsFollow = 0;   // [bike] lights_follow (menu, saved; off by default: one layer at a time)
static const UINT kBikeLightBytes = 176;   // Fox's material buffer b3 (a local light's position / direction / colour)
static int bike_lf_active(void);
static volatile LONG g_lfObjects = 0, g_lfLights = 0, g_lfLightSeen = 0;
static void bike_lf_object(float* f);
static void bike_lf_light(float* f);
static void bike_lf_frame(double now);
static volatile LONG g_lfViaMap = 0;
static const float kBikePaxLat = 0.8f, kBikePaxAlongLo = -2.0f, kBikePaxAlongHi = 0.9f;   // m, bike frame (origin
static const float kBikePaxUpLo = -0.6f, kBikePaxUpHi = 1.8f;                              // centre or front axle: both fit)
static const float kBikePaxAge = 0.2f, kBikePaxDrift = 0.3f, kBikePaxMatch = 0.25f, kBikeMinPaxSpeed = 1.5f;
struct BikePax
{
    float first[3], pos[3];   // bike frame: where it was first seen, where it was last seen
    double firstT, lastT;
    int ok;                   // accepted: kept with a looser match until it leaves (no dropping out in hard turns)
};
static BikePax g_bikePax[24];
static SRWLOCK g_bikePaxLock = SRWLOCK_INIT;
static volatile LONG g_bikePaxHits = 0;
// why objects near the bike were not passengers (the 2 s log line): outside the outline / bike too slow / not settled
// yet; and the last object within 3 m outside the outline, in the bike frame (where a buddy really sits)
static volatile LONG g_bikePaxOut = 0, g_bikePaxSlow = 0, g_bikePaxYoung = 0;
static float g_bikePaxLastOut[4];   // lat, along, up, side-axis cos

static const UINT kBikeBodyIndices = 19305;
static const UINT kBikeObjBytes = 208;
static const UINT kBikeBoneBytes = 3072;
static const int kBikeBones = 32;
static const float kBikeMatchPos = 0.35f;      // m: an upload on the bike's predicted position
static const float kBikeRiderRadius = 1.5f;    // m: rider objects round the bike
static const float kBikeRiderCosHeading = 0.95f;   // ~18 deg
// front wheel: SKL_110_WHEELLF = bike bone 15 = slot 12 of bone group 0 (tools/bike_build_test.py GROUPS); the game
// turns that bone for steering and suspension only since the bike went rear-wheel drive (T6), so the plugin rolls it.
// Every bike palette gets it; slot 12 of the one-bone group-1 palette is not read by its meshes.
static const int kBikeFrontWheelSlot = 12;
static const float kBikeFrontAxle[2] = { 0.330f, 0.785f };   // y, z of the axle in model space
static const float kBikeFrontRadius = 0.33f;

#include "mgsvcs_bike_legs.h"   // generated by tools/bike_legs.py --emit-header
// P2 targets in the bike frame (+X left, +Y up, +Z forward, origin on the ground), ankle positions (tools/bike_legs.py)
static const float kBikePeg[2][3] = { { 0.275f, 0.406f, -0.272f }, { -0.275f, 0.406f, -0.272f } };   // CNP_FOOTSTEP + ankle above / behind
static const float kBikeGround[2][3] = { { 0.40f, 0.09f, 0.06f }, { -0.40f, 0.09f, 0.06f } };       // stopped: ankle 9 cm up, a little ahead of the peg (legs_helpers.png)
static const float kBikeStopLean = 0.105f;   // rad (6 deg): a stopped bike rests on the planted foot
static float g_bikeFootDown[2] = { 0.0f, 0.0f };   // 0 = on the peg, 1 = on the ground (smoothed)
// Snake is drawn BEFORE the bike each frame, so the bike's latched world is a frame old at his draws (at 80 km/h
// 0.37 m: legs dragged backwards, human "legs / clothes try to leave the skeleton when fast"). The rider's world is
// kept at his upload and paired with the bike's at its latch in the same frame: rel = Ws^-1 * Wb, which barely
// changes from frame to frame (the rider rides with the bike).
static float g_bikeRiderW[12];
static double g_bikeRiderT = -100.0;
static double g_bikeFrameDt = 1.0 / 60.0;   // measured time between the bike's frames (any frame rate: 30, 60, 144 ...)
static float g_bikeRel[12];
static int g_bikeRelValid = 0;
static volatile LONG g_bikeRelRejects = 0;   // rider / bike pairings refused as a frame mix-up (see the latch)
static int g_bikeRelRejectRun = 0;
static float g_bikeRelJumpMax = 0.0f;       // largest accepted change of the pairing in the last log second (m)
// seated = the rider's root sits where Snake sits on this bike (capture: (0.01, 0.11, -0.84) in the bike frame), not
// just someone standing next to it; the plugin reverse only hides S from the game while he is seated
static int g_bikeRiderSeated = 0;
static double g_bikeSeatInT = -100.0, g_bikeSeatOutT = -100.0;
static int bike_rider_seated(void);
// the physics body's own motion for the drawn lean (no measuring lag): forward speed, turn rate (heading convention)
static float g_bikeBodyFwd = 0.0f, g_bikeBodyYaw = 0.0f;
static double g_bikeBodyMotionT = -100.0;
static volatile LONG g_bikeLegWrites = 0, g_bikeLegRejects = 0;

// ---- state
static SRWLOCK g_bikeLock = SRWLOCK_INIT;
struct BikeState
{
    int valid;
    float world[12];         // latched world of the bike (3x4)
    double t;                // when it was latched
    float vel[3];            // m/s, smoothed
    float yawRate;           // rad/s, smoothed
    float lean;              // rad, current (+ = leaning left, the bike's +X)
    float leanPrev;          // rad, last frame's (for g_vsPrevBone)
    float leanPrev2;         // rad, the frame before (uploads after this frame's update use leanPrev / leanPrev2)
    float spin, spinPrev;    // rad, front wheel roll angle (distance / radius), this and last frame
    LONG frameLatches;       // latches since the last state update
    float bestEyeDist;       // nearest bike to the camera this frame
};
static BikeState g_bike = {};
static float g_bikePred[3];       // where the latched bike should be this frame (last latch + velocity)
static int g_bikePredValid = 0;
static float g_bikeBestPred = 0.0f;
static volatile LONG g_bikeObjSeen = 0, g_bikeBikeHits = 0, g_bikeRiderHits = 0;
static double g_bikeLogT = -100.0;

struct BikeOpenMap
{
    ID3D11DeviceContext* ctx;
    ID3D11Resource* res;
    void* data;
    UINT bytes;
};
static __declspec(thread) BikeOpenMap t_bikeMaps[16];   // 4 before lights_follow (Fox may hold several maps open)
static __declspec(thread) int t_bikeMapCount = 0;
// last cVSObject upload on this thread (Fox records each deferred context on one thread)
static __declspec(thread) ID3D11DeviceContext* t_bikeObjCtx = NULL;
static __declspec(thread) float t_bikeObj[12];
static __declspec(thread) float t_bikeEye[3];
static __declspec(thread) int t_bikeObjKind = 0;   // 0 other, 1 bike, 2 rider, 3 passenger (g_bikeLeanPax)
// P2 legs: the rider's last bone palette (as uploaded, lean included), re-written at the first draw of a leg mesh
static __declspec(thread) float t_bikePal[kBikeBones * 12 * 2];
static __declspec(thread) ID3D11Resource* t_bikePalRes = NULL;
static __declspec(thread) ID3D11DeviceContext* t_bikePalCtx = NULL;
static __declspec(thread) int t_bikePalState = 0;      // 0 none, 1 rider palette held, 2 legs written for it
static __declspec(thread) float t_bikePalLean[12];     // the rider-space lean already applied to that palette
static __declspec(thread) int t_bikeRemap = 0;         // our own Map / Unmap of the palette: hooks stay out
static __declspec(thread) int t_bikePalFirst = 0;      // the palette's first draw not handled yet (riding-pose cache)

static void bike_ini_line(const char* line, const char* val)
{
    float f = (float)atof(val);
    int i = atoi(val);
    if (strstr(line, "enable")) g_bikeEnable = i != 0;
    else if (strstr(line, "light_probe")) g_bikeLightProbe = i != 0;
    else if (strstr(line, "spawn_probe")) g_bikeSpawnProbe = i != 0;
    else if (strstr(line, "icon")) g_bikeIcon = i != 0;
    else if (strstr(line, "engine_sound")) g_bikeEngineSound = i != 0;
    else if (strstr(line, "engine_volume")) g_bikeEngineVol = f;
    else if (strstr(line, "engine_crank")) g_bikeEngineCrank = i != 0;
    else if (strstr(line, "idroid_bike")) g_bikeIdroid = i != 0;
    else if (strstr(line, "extra")) g_bsExtra = i != 0;
    else if (strstr(line, "lean_passengers")) g_bikeLeanPax = i != 0;
    else if (strstr(line, "native_lean")) g_bikeNativeLean = i != 0;
    else if (strstr(line, "lights_follow")) g_bikeLightsFollow = i != 0;
    else if (strstr(line, "native_rider")) g_bikeNativeRider = i != 0;
    else if (strstr(line, "native_mode")) g_bikeNativeMode = i;
    else if (strstr(line, "native_pose_all")) g_bikeNativeAllBones = i != 0;
    else if (strstr(line, "lean_gain")) g_bikeGain = f;
    else if (strstr(line, "lean_max")) g_bikeMaxDeg = f;
    else if (strstr(line, "lean_smooth")) g_bikeSmooth = f;
    else if (strstr(line, "min_speed")) g_bikeMinSpeed = f;
    else if (strstr(line, "grip_side")) g_bikeGripSide = f;
    else if (strstr(line, "engine_brake")) g_bikeEngineBrake = f;
    else if (strstr(line, "brake")) g_bikeBrake = f;
    else if (strstr(line, "slip_time")) g_bikeSlipTime = f;
    else if (strstr(line, "slip_fade")) g_bikeSlipFade = f;
    else if (strstr(line, "turn_lat_g")) g_bikeTurnLatG = f;
    else if (strstr(line, "turn_low")) g_bikeTurnLow = f;
    else if (strstr(line, "push_key")) g_bikePushKey = parse_hotkey(val);
    else if (strstr(line, "dev_tests")) g_bikeDevTests = i != 0;
    else if (strstr(line, "recon")) g_bikeRecon = i != 0;
    else if (strstr(line, "legs")) g_bikeLegs = i != 0;
    else if (strstr(line, "rev_pose")) g_bikeRevPose = i != 0;
    else if (strstr(line, "rev_plugin")) g_bikeRevPlugin = i != 0;
    else if (strstr(line, "grip_model")) g_bikeGripModel = i != 0;
    else if (strstr(line, "grip_safe")) g_bikeGripSafe = f;
    else if (strstr(line, "ground_mu")) g_bikeMu = f;
    else if (strstr(line, "grip")) g_bikeGrip = i != 0;
    else if (strstr(line, "accel_vmax")) g_bikeAccelVmax = f;
    else if (strstr(line, "accel")) g_bikeAccel = f;
    else if (strstr(line, "slide")) g_bikeSlide = f;
    else if (strstr(line, "rev_max")) g_bikeRevMax = f;
    else if (strstr(line, "assist_low")) g_bikeAssistLow = f;
    else if (strstr(line, "assist_g")) g_bikeAssistG = f;
    else if (strstr(line, "steer_tau")) g_bikeSteerTau = f;
    else if (strstr(line, "assist")) g_bikeAssist = i != 0;
    else if (strstr(line, "spin")) g_bikeSpin = i != 0;
    else if (strstr(line, "lean")) g_bikeLean = i != 0;
    else if (strstr(line, "debug")) g_bikeDebug = i;
}

// 3x4 affine helpers (row-major rows {r0, r1, r2, t})
static void bike_mul34(const float* a, const float* b, float* out)
{
    float r[12];
    for (int i = 0; i < 3; ++i)
    {
        for (int j = 0; j < 4; ++j)
        {
            float v = a[i * 4 + 0] * b[0 * 4 + j] + a[i * 4 + 1] * b[1 * 4 + j] + a[i * 4 + 2] * b[2 * 4 + j];
            if (j == 3) v += a[i * 4 + 3];
            r[i * 4 + j] = v;
        }
    }
    memcpy(out, r, sizeof(r));
}

static void bike_inv34(const float* m, float* out)
{
    // rigid world matrices (rotation + translation; Fox's object matrices are unscaled)
    float r[12];
    for (int i = 0; i < 3; ++i)
    {
        for (int j = 0; j < 3; ++j) r[i * 4 + j] = m[j * 4 + i];
    }
    for (int i = 0; i < 3; ++i)
    {
        r[i * 4 + 3] = -(r[i * 4 + 0] * m[3] + r[i * 4 + 1] * m[7] + r[i * 4 + 2] * m[11]);
    }
    memcpy(out, r, sizeof(r));
}

static void bike_rotz34(float a, float* out)   // rotation about the model +Z axis (the bike's forward) through 0
{
    float c = cosf(a), s = sinf(a);
    const float m[12] = { c, -s, 0, 0, s, c, 0, 0, 0, 0, 1, 0 };
    memcpy(out, m, sizeof(m));
}

static void bike_spin34(float a, float* out)   // rotation about the model +X axis through the front axle
{
    float c = cosf(a), s = sinf(a), y = kBikeFrontAxle[0], z = kBikeFrontAxle[1];
    const float m[12] = { 1, 0, 0, 0, 0, c, -s, y - y * c + z * s, 0, s, c, z - y * s - z * c };
    memcpy(out, m, sizeof(m));
}

static int bike_armed(void)
{
    return g_bikeEnable;
}

static void bike_track_map(ID3D11DeviceContext* ctx, ID3D11Resource* res, D3D11_MAP type, void* data)
{
    if (!bike_armed() || data == NULL || type == D3D11_MAP_READ || t_bikeMapCount >= 16 || t_bikeRemap)
    {
        return;
    }
    D3D11_RESOURCE_DIMENSION kind = D3D11_RESOURCE_DIMENSION_UNKNOWN;
    res->GetType(&kind);
    if (kind != D3D11_RESOURCE_DIMENSION_BUFFER)
    {
        return;
    }
    D3D11_BUFFER_DESC bd = {};
    static_cast<ID3D11Buffer*>(res)->GetDesc(&bd);
    if ((bd.BindFlags & D3D11_BIND_CONSTANT_BUFFER) == 0 || (bd.ByteWidth != kBikeObjBytes && bd.ByteWidth != kBikeBoneBytes &&
        !(bd.ByteWidth == kBikeLightBytes && g_bikeLightsFollow && g_bike.valid)))
    {
        return;
    }
    BikeOpenMap& m = t_bikeMaps[t_bikeMapCount++];
    m.ctx = ctx;
    m.res = res;
    m.data = data;
    m.bytes = bd.ByteWidth;
}

// half a frame (any frame rate): an upload this soon after the bike's latch belongs to the frame that latched it
static int bike_same_frame(double since)
{
    double same = g_bikeFrameDt * 0.5;
    same = same > 0.02 ? 0.02 : (same < 0.002 ? 0.002 : same);
    return since < same;
}

// the bike's world for a passenger upload (lock held: shared): this frame's latch, or the last one moved ahead by one
// whole frame if the upload comes before this frame's latch. Whole frames, not the clock: a CPU-time guess was off by
// up to ~15 cm at 100 km/h and shook the passenger test and lean
static void bike_pax_bike_world(float* bw)
{
    if (bike_same_frame(water_now() - g_bike.t))
    {
        return;
    }
    float dt = (float)g_bikeFrameDt;
    bw[3] += g_bike.vel[0] * dt;
    bw[7] += g_bike.vel[1] * dt;
    bw[11] += g_bike.vel[2] * dt;
}

// passenger test (bike-frame offset of an object round the moving bike): 1 once something has stayed near the same
// spot for kBikePaxAge s; a passer-by or the ground drifts through the outline at the bike's speed and never ages
static int bike_pax_track(float lat, float along, float up, int moving)
{
    double now = water_now();
    int best = -1, oldest = 0;
    float bestD = 1e9f;
    AcquireSRWLockExclusive(&g_bikePaxLock);
    for (int k = 0; k < (int)(sizeof(g_bikePax) / sizeof(g_bikePax[0])); ++k)
    {
        BikePax& e = g_bikePax[k];
        if (e.lastT < g_bikePax[oldest].lastT)
        {
            oldest = k;
        }
        if (now - e.lastT > (e.ok ? 0.3 : 0.15))
        {
            continue;
        }
        float a = e.pos[0] - lat, b = e.pos[1] - along, c = e.pos[2] - up, d = a * a + b * b + c * c;
        float r = e.ok ? 2.0f * kBikePaxMatch : kBikePaxMatch;
        if (d < r * r && (best < 0 || d < bestD))
        {
            bestD = d;
            best = k;
        }
    }
    int ok = 0;
    if (!moving && (best < 0 || !g_bikePax[best].ok))
    {
        ReleaseSRWLockExclusive(&g_bikePaxLock);
        return 0;   // slow: no new passengers (anyone standing by would settle), accepted ones are kept below
    }
    if (best < 0)
    {
        BikePax& e = g_bikePax[oldest];
        e.first[0] = e.pos[0] = lat;
        e.first[1] = e.pos[1] = along;
        e.first[2] = e.pos[2] = up;
        e.firstT = e.lastT = now;
        e.ok = 0;
    }
    else
    {
        BikePax& e = g_bikePax[best];
        e.pos[0] = lat;
        e.pos[1] = along;
        e.pos[2] = up;
        e.lastT = now;
        float a = lat - e.first[0], b = along - e.first[1], c = up - e.first[2];
        if (!e.ok && a * a + b * b + c * c > kBikePaxDrift * kBikePaxDrift)
        {
            e.first[0] = lat;   // drifting through: start again
            e.first[1] = along;
            e.first[2] = up;
            e.firstT = now;
        }
        e.ok = e.ok || now - e.firstT >= kBikePaxAge;
        ok = e.ok;
    }
    ReleaseSRWLockExclusive(&g_bikePaxLock);
    return ok;
}

// classify the object upload against the latched bike (lock held by caller: shared)
static int bike_classify(const float* w)
{
    if (!g_bike.valid)
    {
        return 0;
    }
    double dt = water_now() - g_bike.t;
    if (dt < 0.0 || dt > 0.5)
    {
        return 0;
    }
    float px = g_bike.world[3] + g_bike.vel[0] * (float)dt;
    float py = g_bike.world[7] + g_bike.vel[1] * (float)dt;
    float pz = g_bike.world[11] + g_bike.vel[2] * (float)dt;
    float dx = w[3] - px, dy = w[7] - py, dz = w[11] - pz;
    float d2 = dx * dx + dy * dy + dz * dz;
    // the bike: same place, same forward axis (model +Z in world = column 2)
    float hb = g_bike.world[2] * w[2] + g_bike.world[6] * w[6] + g_bike.world[10] * w[10];
    if (d2 < kBikeMatchPos * kBikeMatchPos && hb > 0.995f)
    {
        return 1;
    }
    // the rider: his object frame is the bike's pitched ~26 deg forward about its side axis (bike_turn.rdc EID 1184 vs
    // 1712: column 0 identical, columns 1-2 rotated), so compare the side axes (model +X = column 0), which a pitch keeps
    float hx = g_bike.world[0] * w[0] + g_bike.world[4] * w[4] + g_bike.world[8] * w[8];
    float lat = dx * g_bike.world[0] + dy * g_bike.world[4] + dz * g_bike.world[8];
    float along = dx * g_bike.world[2] + dy * g_bike.world[6] + dz * g_bike.world[10];
    float up = dx * g_bike.world[1] + dy * g_bike.world[5] + dz * g_bike.world[9];
    if (hx > kBikeRiderCosHeading && d2 < kBikeRiderRadius * kBikeRiderRadius)
    {
        // ... and only on the driver's seat (capture: root at (0.01, 0.11, -0.84) in the bike frame); looser bounds once
        // he has been seated in the last 0.3 s so animation sway does not flip him in and out (flashing lean / legs)
        int recent = water_now() - g_bikeRiderT < 0.3;
        float latMax = recent ? 0.45f : 0.30f, aLo = recent ? -1.35f : -1.10f, aHi = recent ? -0.35f : -0.55f;
        float uLo = recent ? -0.5f : -0.3f, uHi = recent ? 0.7f : 0.5f;
        if (fabsf(lat) < latMax && along > aLo && along < aHi && up > uLo && up < uHi)
        {
            return 2;
        }
    }
    // a passenger: any facing (a dog sits sideways), inside the bike's outline, riding along (bike_pax_track)
    if (!g_bikeLeanPax || d2 > 9.0f)
    {
        return 0;
    }
    {
        float bw[12];
        memcpy(bw, g_bike.world, sizeof(bw));
        bike_pax_bike_world(bw);
        float qx = w[3] - bw[3], qy = w[7] - bw[7], qz = w[11] - bw[11];
        lat = qx * bw[0] + qy * bw[4] + qz * bw[8];
        along = qx * bw[2] + qy * bw[6] + qz * bw[10];
        up = qx * bw[1] + qy * bw[5] + qz * bw[9];
    }
    if (!(fabsf(lat) < kBikePaxLat && along > kBikePaxAlongLo && along < kBikePaxAlongHi && up > kBikePaxUpLo && up < kBikePaxUpHi))
    {
        InterlockedIncrement(&g_bikePaxOut);
        g_bikePaxLastOut[0] = lat;   // diagnostics only: a torn write is harmless
        g_bikePaxLastOut[1] = along;
        g_bikePaxLastOut[2] = up;
        g_bikePaxLastOut[3] = hx;
        return 0;
    }
    // stopped / reversing an accepted passenger stays one (human 2026-10-17: D-Dog twitched while reversing - he
    // dropped out below 1.5 m/s while the bike kept its stop / steering lean)
    int moving = g_bike.vel[0] * g_bike.vel[0] + g_bike.vel[2] * g_bike.vel[2] > kBikeMinPaxSpeed * kBikeMinPaxSpeed;
    if (!bike_pax_track(lat, along, up, moving))
    {
        if (!moving)
        {
            InterlockedIncrement(&g_bikePaxSlow);
            return 0;
        }
        InterlockedIncrement(&g_bikePaxYoung);
        return 0;
    }
    return 3;
}

static void bike_lean_bones(float* bones, const float* L)
{
    for (int b = 0; b < kBikeBones; ++b)
    {
        bike_mul34(L, bones + b * 12, bones + b * 12);
    }
}

// From HookUnmap, before the game's Unmap (the mapped pointer is still valid).
static void bike_on_unmap(ID3D11DeviceContext* ctx, ID3D11Resource* res)
{
    if (!bike_armed() || t_bikeMapCount == 0 || t_bikeRemap)
    {
        return;
    }
    int k = t_bikeMapCount - 1;
    for (; k >= 0; --k)
    {
        if (t_bikeMaps[k].res == res && t_bikeMaps[k].ctx == ctx)
        {
            break;
        }
    }
    if (k < 0)
    {
        return;
    }
    BikeOpenMap m = t_bikeMaps[k];
    for (; k + 1 < t_bikeMapCount; ++k)
    {
        t_bikeMaps[k] = t_bikeMaps[k + 1];
    }
    --t_bikeMapCount;
    float* f = static_cast<float*>(m.data);
    if (m.bytes == kBikeLightBytes)
    {
        InterlockedIncrement(&g_lfViaMap);
        bike_lf_light(f);   // a local light on the bike turns with it (lights_follow)
        return;
    }
    if (m.bytes == kBikeObjBytes)
    {
        memcpy(t_bikeObj, f + 16, sizeof(t_bikeObj));   // rows 4-6 = world 3x4
        t_bikeEye[0] = f[36];
        t_bikeEye[1] = f[37];
        t_bikeEye[2] = f[38];   // row 9
        t_bikeObjCtx = ctx;
        t_bikePalState = 0;
        InterlockedIncrement(&g_bikeObjSeen);
        AcquireSRWLockShared(&g_bikeLock);
        t_bikeObjKind = bike_classify(t_bikeObj);
        ReleaseSRWLockShared(&g_bikeLock);
        if (t_bikeObjKind == 1 && bike_lf_active())
        {
            bike_lf_object(f);   // classified on the upright copy above; the GPU gets the leaned world
        }
        if (t_bikeObjKind == 2)
        {
            AcquireSRWLockExclusive(&g_bikeLock);
            memcpy(g_bikeRiderW, t_bikeObj, sizeof(g_bikeRiderW));
            g_bikeRiderT = water_now();
            ReleaseSRWLockExclusive(&g_bikeLock);
        }
        return;
    }
    // bones: roll the bike's front wheel, lean the bike's and the rider's
    if (t_bikeObjCtx != ctx || t_bikeObjKind == 0)
    {
        return;
    }
    float lean, leanPrev, spin, spinPrev, bw[12];
    AcquireSRWLockShared(&g_bikeLock);
    // ONE lean per frame for every piece (human 2026-10-17: "on bigger turns ... even Snake trembles a bit"): the lean
    // steps at the bike's first draw, but Snake's ~40 pieces and a buddy's are recorded on other threads, some after
    // that step - pieces of one frame were drawn up to a frame's lean change apart (~2 deg in a hard turn). An upload
    // within half a frame after the step belongs to the frame that made it and gets the value from before the step,
    // like everything drawn before it (the bike's own upload included)
    int stepped = bike_same_frame(water_now() - g_bike.t);
    lean = stepped ? g_bike.leanPrev : g_bike.lean;
    leanPrev = stepped ? g_bike.leanPrev2 : g_bike.leanPrev;
    spin = g_bike.spin;
    spinPrev = g_bike.spinPrev;
    memcpy(bw, g_bike.world, sizeof(bw));
    if (t_bikeObjKind == 3)
    {
        bike_pax_bike_world(bw);   // a passenger has no same-frame pairing like the rider
    }
    ReleaseSRWLockShared(&g_bikeLock);
    if (t_bikeObjKind == 1 && g_bikeSpin)
    {
        float S[12];
        bike_spin34(spin, S);
        bike_mul34(f + kBikeFrontWheelSlot * 12, S, f + kBikeFrontWheelSlot * 12);
        bike_spin34(spinPrev, S);
        bike_mul34(f + (kBikeBones + kBikeFrontWheelSlot) * 12, S, f + (kBikeBones + kBikeFrontWheelSlot) * 12);
    }
    float L[12], Lp[12];
    bike_rotz34(0.0f, L);
    bike_rotz34(0.0f, Lp);
    // native lean: the game's pose already leans the bike (and, native_rider, the rider and passengers): no palette lean
    int nativeHere = (bike_nl_active() && (t_bikeObjKind == 1 || (g_bikeNativeRider && g_bikeNativeMode == 1))) ||
                     (t_bikeObjKind == 1 && bike_lf_active());   // lights_follow: the world is leaned instead
    if (g_bikeLean && !nativeHere && (fabsf(lean) >= 1e-4f || fabsf(leanPrev) >= 1e-4f) && (t_bikeObjKind != 2 || bike_rider_seated()))
    {
    bike_rotz34(-lean, L);       // + lean = top towards the bike's +X (left): rotation about +Z by -lean
    bike_rotz34(-leanPrev, Lp);
    if (t_bikeObjKind == 3)
    {
        // passenger: the same tilt about the bike's ground line, moved into its own model space (rel = Ws^-1 * Wb)
        float rel[12], relInv[12], wsInv[12], t[12];
        bike_inv34(t_bikeObj, wsInv);
        bike_mul34(wsInv, bw, rel);
        bike_inv34(rel, relInv);
        bike_mul34(L, relInv, t);
        bike_mul34(rel, t, L);
        bike_mul34(Lp, relInv, t);
        bike_mul34(rel, t, Lp);
        InterlockedIncrement(&g_bikePaxHits);
    }
    else if (t_bikeObjKind == 2)
    {
        // rider: rel * Rz * rel^-1 with rel = Ws^-1 * Wb paired in one frame (the bike's own world here is a frame old:
        // Snake is drawn before the bike; review 2026-10-15); fallback Ws^-1 * Wb * Rz * Wb^-1 * Ws
        float rel[12], relInv[12], t[12];
        int relOk;
        AcquireSRWLockShared(&g_bikeLock);
        memcpy(rel, g_bikeRel, sizeof(rel));
        relOk = g_bikeRelValid;
        ReleaseSRWLockShared(&g_bikeLock);
        if (!relOk)
        {
            float wsInv[12];
            bike_inv34(t_bikeObj, wsInv);
            bike_mul34(wsInv, bw, rel);
        }
        bike_inv34(rel, relInv);
        bike_mul34(L, relInv, t);
        bike_mul34(rel, t, L);
        bike_mul34(Lp, relInv, t);
        bike_mul34(rel, t, Lp);
        InterlockedIncrement(&g_bikeRiderHits);
    }
    else
    {
        InterlockedIncrement(&g_bikeBikeHits);
        bike_lp_mark();   // lights recon: the render side's moment in the write-watch sequence
    }
    bike_lean_bones(f, L);
    bike_lean_bones(f + kBikeBones * 12, Lp);
    }
    if (t_bikeObjKind == 2 && g_bikeLegs && bike_rider_seated())
    {
        memcpy(t_bikePal, f, sizeof(t_bikePal));
        memcpy(t_bikePalLean, L, sizeof(t_bikePalLean));
        t_bikePalRes = res;
        t_bikePalCtx = ctx;
        t_bikePalState = 1;
        t_bikePalFirst = 1;
    }
}

// ---- P2 legs (analysis/motorcycle_recon.md "P2 legs", preview tools/bike_legs.py): at the first draw of a known leg
// mesh after a rider palette upload, the leg slots get a two-bone IK (hip -> knee -> ankle, knee kept in its bending
// plane, foot carried with its animated orientation) towards the footpeg or the ground, and the palette is uploaded
// again (WRITE_DISCARD) before the draw; the group's later meshes reuse it. The slots are checked first: thigh /
// shin 0.43 / 0.44 m long, or the mesh is left alone.
static void bike_pt34(const float* m, const float* p, float* o)
{
    for (int i = 0; i < 3; ++i)
    {
        o[i] = m[i * 4 + 0] * p[0] + m[i * 4 + 1] * p[1] + m[i * 4 + 2] * p[2] + m[i * 4 + 3];
    }
}

static float bike_len3(const float* v)
{
    return sqrtf(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
}

// 3x4 rotating a onto b (shortest arc) about the point c
static void bike_rot_about(const float* a, const float* b, const float* c, float* out)
{
    float la = bike_len3(a), lb = bike_len3(b);
    float u[3] = { a[0] / la, a[1] / la, a[2] / la }, w[3] = { b[0] / lb, b[1] / lb, b[2] / lb };
    float v[3] = { u[1] * w[2] - u[2] * w[1], u[2] * w[0] - u[0] * w[2], u[0] * w[1] - u[1] * w[0] };
    float cs = u[0] * w[0] + u[1] * w[1] + u[2] * w[2];
    float R[9] = { 1, 0, 0, 0, 1, 0, 0, 0, 1 };
    if (bike_len3(v) > 1e-7f && cs > -0.9999f)
    {
        float k = 1.0f / (1.0f + cs);
        float K[9] = { 0, -v[2], v[1], v[2], 0, -v[0], -v[1], v[0], 0 };
        for (int i = 0; i < 3; ++i)
        {
            for (int j = 0; j < 3; ++j)
            {
                float kk = K[i * 3 + 0] * K[0 * 3 + j] + K[i * 3 + 1] * K[1 * 3 + j] + K[i * 3 + 2] * K[2 * 3 + j];
                R[i * 3 + j] += K[i * 3 + j] + kk * k;
            }
        }
    }
    for (int i = 0; i < 3; ++i)
    {
        out[i * 4 + 0] = R[i * 3 + 0];
        out[i * 4 + 1] = R[i * 3 + 1];
        out[i * 4 + 2] = R[i * 3 + 2];
        out[i * 4 + 3] = c[i] - (R[i * 3 + 0] * c[0] + R[i * 3 + 1] * c[1] + R[i * 3 + 2] * c[2]);
    }
}

// one leg: slots s[0..3] = hip, knee, ankle, toe (toe may be -1); bind[0..3]; target = new ankle (model space)
static int bike_leg_ik(float* pal, const signed char* s, const float (*bind)[3], const float* target, const float* toeDir, float* dOut,
    float* jOut)
{
    float H[3], K[3], A[3];
    bike_pt34(pal + s[0] * 12, bind[0], H);
    bike_pt34(pal + s[1] * 12, bind[1], K);
    bike_pt34(pal + s[2] * 12, bind[2], A);
    float hk[3] = { K[0] - H[0], K[1] - H[1], K[2] - H[2] }, ka[3] = { A[0] - K[0], A[1] - K[1], A[2] - K[2] };
    float l1 = bike_len3(hk), l2 = bike_len3(ka);
    // thigh / shin lengths (capture: 0.430 / 0.440 m); the hip itself is ~1 m from the model origin in game, so no
    // position test (the first build's "within 0.35 m of the pelvis" rejected every palette)
    if (fabsf(l1 - 0.429f) > 0.03f || fabsf(l2 - 0.439f) > 0.03f)
    {
        return 0;   // not Snake's leg in these slots
    }
    // and actually posed: unanimated (identity) slots reproduce the rest lengths exactly and would pass; a real rider's
    // hip sits ~1 m from its rest position (capture: 0.999 / 1.105 m; the bike's own palette: 0.000)
    float hr[3] = { H[0] - bind[0][0], H[1] - bind[0][1], H[2] - bind[0][2] };
    if (bike_len3(hr) < 0.3f)
    {
        return 0;
    }
    // and articulated: a rigid piece (every bone the same matrix, e.g. a head-attached face / mouth mesh) keeps the rest
    // lengths too and passes both tests above. Seated, the knee is bent: thigh vs shin skin rotation differ (capture leg
    // palette cos 0.51 / 0.55; palette 288 = draw 1241: 1.000 -> its "helpers" swung out = the pink rod, human: "the tongue?")
    const float* Mh = pal + s[0] * 12;
    const float* Mk = pal + s[1] * 12;
    float tr = 0.0f;
    for (int r = 0; r < 3; ++r)
    {
        for (int c = 0; c < 3; ++c)
        {
            tr += Mh[r * 4 + c] * Mk[r * 4 + c];
        }
    }
    if ((tr - 1.0f) * 0.5f > 0.985f)
    {
        return 0;
    }
    memcpy(jOut, H, sizeof(H));
    memcpy(jOut + 3, K, sizeof(K));
    memcpy(jOut + 6, A, sizeof(A));
    float to[3] = { target[0] - H[0], target[1] - H[1], target[2] - H[2] };
    float dl = bike_len3(to);
    if (dl < 1e-4f)
    {
        return 0;
    }
    float u[3] = { to[0] / dl, to[1] / dl, to[2] / dl };
    float lo = fabsf(l1 - l2) + 1e-3f, hi = l1 + l2 - 1e-3f;
    float d = dl < lo ? lo : (dl > hi ? hi : dl);
    float dot = hk[0] * u[0] + hk[1] * u[1] + hk[2] * u[2];
    float pole[3] = { hk[0] - dot * u[0], hk[1] - dot * u[1], hk[2] - dot * u[2] };
    float pl = bike_len3(pole);
    if (pl < 1e-5f)
    {
        return 0;
    }
    for (int i = 0; i < 3; ++i) pole[i] /= pl;
    float ca = (l1 * l1 + d * d - l2 * l2) / (2.0f * l1 * d);
    ca = ca > 1.0f ? 1.0f : (ca < -1.0f ? -1.0f : ca);
    float sa = sqrtf(1.0f - ca * ca);
    float Kn[3], Tn[3];
    for (int i = 0; i < 3; ++i)
    {
        Kn[i] = H[i] + l1 * (ca * u[i] + sa * pole[i]);
        Tn[i] = H[i] + u[i] * d;
    }
    float T1[12], T2[12], T21[12], A1[3];
    float knew[3] = { Kn[0] - H[0], Kn[1] - H[1], Kn[2] - H[2] };
    bike_rot_about(hk, knew, H, T1);
    bike_pt34(T1, A, A1);
    float s1[3] = { A1[0] - Kn[0], A1[1] - Kn[1], A1[2] - Kn[2] }, s2[3] = { Tn[0] - Kn[0], Tn[1] - Kn[1], Tn[2] - Kn[2] };
    bike_rot_about(s1, s2, Kn, T2);
    bike_mul34(T2, T1, T21);
    float carry[12] = { 1, 0, 0, Tn[0] - A[0], 0, 1, 0, Tn[1] - A[1], 0, 0, 1, Tn[2] - A[2] };
    if (toeDir != NULL && s[3] >= 0)
    {
        // foot: turned about the new ankle so ankle -> toe points along toeDir (4th test: the left foot kept the 4WD
        // pedal angle, toes up)
        float m[12], toe[3], ft[3], Rf[12];
        bike_mul34(carry, pal + s[3] * 12, m);
        bike_pt34(m, bind[3], toe);
        for (int i = 0; i < 3; ++i) ft[i] = toe[i] - Tn[i];
        bike_rot_about(ft, toeDir, Tn, Rf);
        bike_mul34(Rf, carry, carry);
    }
    for (int half = 0; half < 2; ++half)   // this frame's bones, then the previous frame's (same change)
    {
        float* q = pal + half * kBikeBones * 12;
        bike_mul34(T1, q + s[0] * 12, q + s[0] * 12);
        bike_mul34(T21, q + s[1] * 12, q + s[1] * 12);
        bike_mul34(carry, q + s[2] * 12, q + s[2] * 12);
        if (s[3] >= 0)
        {
            bike_mul34(carry, q + s[3] * 12, q + s[3] * 12);
        }
    }
    memcpy(dOut, T1, sizeof(T1));          // thigh
    memcpy(dOut + 12, T21, sizeof(T21));   // shin
    memcpy(dOut + 24, carry, sizeof(carry));   // foot
    return 1;
}

// helper bones follow their leg segment's change; palettes holding only helpers (pouches) use the changes computed
// for the leg palette just before them in the same pass (first in-game test: trousers stayed, boots moved)
static __declspec(thread) float t_bikeLegDelta[6][12];
static __declspec(thread) double t_bikeLegDeltaT[6];
static __declspec(thread) float t_bikeLegJoint[2][9];   // hip, knee, ankle before the IK, per side (helper check)
// the leg palette of this pass, by bone id: each leg / helper bone's matrix before and after the change. Another palette
// is only touched when one of its bones matches a "before" EXACTLY (same bone, same pass) and those bones then get the
// very same "after" (review 2: a distance check let the rifle's palette take a leg change = thin rods on Snake's back)
static __declspec(thread) int t_bikeChainN = 0;
static __declspec(thread) unsigned char t_bikeChainBone[40];
static __declspec(thread) signed char t_bikeChainSlot[40];   // the bone's slot in the leg palette
// Fox writes only a group's own bones into a palette; the slots after them keep LEFTOVERS of the previous upload at the
// same slot numbers (bike_turn.rdc: the pouch palettes 1608 / 1620 hold the leg palette's slots 2-20 verbatim). A
// leftover equals the leg palette at the SAME slot; a real bone equals it at ITS OWN slot. So a match only counts when
// the slot differs from the bone's leg-palette slot (8th test: a leftover anchored a row whose slots were real shoulder
// bones in that palette -> skin stretched from the right shoulder to the leg)
static __declspec(thread) float t_bikeChainPre[40][12];
static __declspec(thread) float t_bikeChainPost[40][24];   // this frame's half, then the previous frame's half
static __declspec(thread) double t_bikeChainT = -100.0;
// the object world (b5) the leg palette was drawn with: Snake's body. Other palettes are only touched when drawn with the
// SAME world (bike_turn.rdc: draw 1782, 444 indices, sits 0.85 m away in its own frame yet its index count is a table row;
// human guess 2026-10-15: the pink rod could be the tongue / a face piece)
static __declspec(thread) float t_bikeChainObj[12];
// the leg palette's own draw (index count, start, base vertex): seeing it again = a new pass, never a leftover of itself.
// The time windows below (0.1 s) are only backups: exact matrix matches decide, so any frame rate works (first build
// compared with the last pass within 0.02 s = longer than a frame above 50 fps: every other frame skipped = flicker)
static __declspec(thread) UINT t_bikeChainDraw[3] = { 0, 0, 0 };
static const double kBikePassWindow = 0.1;
static __declspec(thread) double t_bikeLegJointT[2];
// each segment's skin matrix before the IK (thigh = hip, shin = knee, foot = ankle). A helper rigidly on a leg segment has
// (almost) the SAME skin matrix as that segment (skin = world x bind^-1, the local offset cancels); twist / cloth bones turn
// a little. A pelvis / spine bone near the hip passes the 0.25 m position check but is turned far away from a thigh on the
// bike: it must not take the thigh's change (9th test: rod from the shoulder with the feet on the pegs, the leftover fix
// did not remove it)
static __declspec(thread) float t_bikeSegPre[6][12];
static volatile LONG g_bikeHelperTurned = 0;
static volatile LONG g_bikePartsMask = 7;   // dev: 1 leg chain IK, 2 its helpers, 4 the other palettes (pouches, holsters)
static volatile LONG g_bikeSlotLogN = 0;
static unsigned int g_bikeSlotLog[256];

// first time a palette (index count) gets a slot changed, one log line: which mesh / slot / bone / why (dev evidence for
// the rod: the log names the mesh and bone that moved)
static void bike_slot_note(UINT count, int slot, int bone, const char* why)
{
    unsigned int key = (count << 8) | (unsigned int)(slot & 0xff);
    LONG n = g_bikeSlotLogN;
    for (LONG i = 0; i < n && i < 256; ++i)
    {
        if (g_bikeSlotLog[i] == key)
        {
            return;
        }
    }
    LONG k = InterlockedIncrement(&g_bikeSlotLogN) - 1;
    if (k >= 256)
    {
        return;
    }
    g_bikeSlotLog[k] = key;
    float dx = t_bikeObj[3] - t_bikeChainObj[3], dy = t_bikeObj[7] - t_bikeChainObj[7], dz = t_bikeObj[11] - t_bikeChainObj[11];
    char line[200];
    _snprintf_s(line, sizeof(line), _TRUNCATE, "mgsvcs_core: bike legs: mesh %u slot %d (bone %d) moved: %s (object %.2f m from the body's)",
        count, slot, bone, why, sqrtf(dx * dx + dy * dy + dz * dz));
    log_core(line);
}

// angle between two skin matrices' rotations, as its cosine
static float bike_rot_cos(const float* a, const float* b)
{
    float tr = 0.0f;
    for (int r = 0; r < 3; ++r)
    {
        for (int c = 0; c < 3; ++c)
        {
            tr += a[r * 4 + c] * b[r * 4 + c];
        }
    }
    return (tr - 1.0f) * 0.5f;
}
// toe directions in the bike frame (tools/bike_legs.py TOE_DIR_*): on the peg forward, a bit down and out; on the ground
// forward and flat
static const float kBikeToePeg[2][3] = { { 0.15f, -0.30f, 1.0f }, { -0.15f, -0.30f, 1.0f } };
static const float kBikeToeGround[2][3] = { { 0.20f, -0.05f, 1.0f }, { -0.20f, -0.05f, 1.0f } };

static void bike_dir34(const float* m, const float* v, float* o)
{
    for (int i = 0; i < 3; ++i)
    {
        o[i] = m[i * 4 + 0] * v[0] + m[i * 4 + 1] * v[1] + m[i * 4 + 2] * v[2];
    }
}

static float bike_dist_seg(const float* p, const float* a, const float* b)
{
    float ab[3] = { b[0] - a[0], b[1] - a[1], b[2] - a[2] }, ap[3] = { p[0] - a[0], p[1] - a[1], p[2] - a[2] };
    float l2 = ab[0] * ab[0] + ab[1] * ab[1] + ab[2] * ab[2];
    float t = l2 > 1e-8f ? (ap[0] * ab[0] + ap[1] * ab[1] + ap[2] * ab[2]) / l2 : 0.0f;
    t = t < 0.0f ? 0.0f : (t > 1.0f ? 1.0f : t);
    float d[3] = { ap[0] - ab[0] * t, ap[1] - ab[1] * t, ap[2] - ab[2] * t };
    return bike_len3(d);
}
static volatile LONG g_bikeHelperRejects = 0;

// reverse: the riding pose. While riding forward upright the rider's palettes are kept per mesh (index count, start,
// base vertex = unique per mesh); while reversing every non-leg slot of a palette is taken from the kept copy, so the
// 4WD's look-back / arm-up animation does not show; the legs then get the IK as usual.
struct BikePoseEntry
{
    UINT count, start;
    INT base;
    float rel[12];   // rider model space <- bike frame when kept (the pose is put back where it was on the bike)
    float pal[kBikeBones * 12 * 2];
};
static const int kBikePoseMax = 64;
static BikePoseEntry* g_bikePose = NULL;
static int g_bikePoseN = 0;
static SRWLOCK g_bikePoseLock = SRWLOCK_INIT;
static volatile LONG g_bikePoseUsed = 0;

static void bike_pose_store(UINT count, UINT start, INT base, const float* rel)
{
    AcquireSRWLockExclusive(&g_bikePoseLock);
    if (g_bikePose == NULL)
    {
        g_bikePose = (BikePoseEntry*)VirtualAlloc(NULL, sizeof(BikePoseEntry) * kBikePoseMax, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    }
    if (g_bikePose != NULL)
    {
        int k = 0;
        for (; k < g_bikePoseN; ++k)
        {
            if (g_bikePose[k].count == count && g_bikePose[k].start == start && g_bikePose[k].base == base)
            {
                break;
            }
        }
        if (k == g_bikePoseN && g_bikePoseN < kBikePoseMax)
        {
            ++g_bikePoseN;
        }
        if (k < g_bikePoseN)
        {
            g_bikePose[k].count = count;
            g_bikePose[k].start = start;
            g_bikePose[k].base = base;
            memcpy(g_bikePose[k].rel, rel, sizeof(g_bikePose[k].rel));
            memcpy(g_bikePose[k].pal, t_bikePal, sizeof(t_bikePal));
        }
    }
    ReleaseSRWLockExclusive(&g_bikePoseLock);
}

static int bike_is_leg_slot(const BikeLegMesh* e, int slot)
{
    if (e == NULL)
    {
        return 0;
    }
    for (int i = 0; i < 8; ++i)
    {
        if (e->slot[i] == slot)
        {
            return 1;
        }
    }
    for (int i = 0; i < e->nh; ++i)
    {
        if (e->hslot[i] == slot)
        {
            return 1;
        }
    }
    return 0;
}

// the WHOLE kept palette (legs included, then the IK puts the feet down), moved so it sits where it was on the bike:
// M = rel_now * rel_kept^-1 * M_kept (first reverse build kept the legs / hips of the reverse animation under a kept
// upper body and only in the rider's own space: parts came off the rig, human)
static int bike_pose_apply(UINT count, UINT start, INT base, const float* relNow)
{
    int done = 0;
    AcquireSRWLockShared(&g_bikePoseLock);
    for (int k = 0; g_bikePose != NULL && k < g_bikePoseN; ++k)
    {
        if (g_bikePose[k].count == count && g_bikePose[k].start == start && g_bikePose[k].base == base)
        {
            float inv[12], R[12];
            bike_inv34(g_bikePose[k].rel, inv);
            bike_mul34(relNow, inv, R);
            for (int sl = 0; sl < kBikeBones * 2; ++sl)
            {
                bike_mul34(R, g_bikePose[k].pal + sl * 12, t_bikePal + sl * 12);
            }
            done = 1;
            break;
        }
    }
    ReleaseSRWLockShared(&g_bikePoseLock);
    return done;
}

// one bone that follows a leg segment's change (a helper, or a leg bone in a palette without its whole chain): only if
// that segment's change is fresh, its own palette's IK ran when it holds that side's chain, and the bone sits on the
// segment (4th test: a neck bone matched by index count got a leg change -> a rod from the neck)
static int bike_follow_ok(int seg, int sl, const float* bind, const int* sideHas, const int* sideDone, double now)
{
    if (sl < 0 || sl >= kBikeBones || seg < 0 || seg > 5 || now - t_bikeLegDeltaT[seg] > kBikePassWindow || now - t_bikeLegJointT[seg / 3] > kBikePassWindow)
    {
        return 0;
    }
    if (sideHas[seg / 3] && !sideDone[seg / 3])
    {
        return 0;
    }
    int part = seg % 3;
    const float* J = t_bikeLegJoint[seg / 3];
    float hp[3];
    bike_pt34(t_bikePal + sl * 12, bind, hp);
    float dist = part == 0 ? bike_dist_seg(hp, J, J + 3) : (part == 1 ? bike_dist_seg(hp, J + 3, J + 6) : bike_dist_seg(hp, J + 6, J + 6));
    if (dist > (part == 2 ? 0.35f : 0.25f))
    {
        return 0;
    }
    if (bike_rot_cos(t_bikePal + sl * 12, t_bikeSegPre[seg]) < 0.87f)   // ~30 deg: bike_turn.rdc helpers >= 0.93, pelvis cloth 0.81-0.86, pelvis 0.58
    {
        InterlockedIncrement(&g_bikeHelperTurned);   // near the leg but turned like another body part (pelvis, spine)
        return 0;
    }
    return 1;
}

static void bike_follow_apply(int seg, int sl)
{
    for (int half = 0; half < 2; ++half)
    {
        float* q = t_bikePal + (half * kBikeBones + sl) * 12;
        bike_mul34(t_bikeLegDelta[seg], q, q);
    }
}

// the bones of entry e that follow a segment: its helpers, and its leg bones on a side without the full chain
static int bike_follow_list(const BikeLegMesh* e, const int* sideHas, int* seg, int* sl, const float** bind)
{
    int n = 0;
    for (int h = 0; h < e->nh && n < 24; ++h)
    {
        seg[n] = e->hseg[h];
        sl[n] = e->hslot[h];
        bind[n] = e->hbind[h];
        ++n;
    }
    for (int k = 0; k < 8 && n < 24; ++k)
    {
        int side = k / 4, part = k % 4;
        if (e->slot[k] < 0 || sideHas[side])
        {
            continue;
        }
        seg[n] = side * 3 + (part == 0 ? 0 : (part == 1 ? 1 : 2));   // hip -> thigh, knee -> shin, ankle / toe -> foot
        sl[n] = e->slot[k];
        bind[n] = kBikeLegBind[k];
        ++n;
    }
    return n;
}

// the planted foot's target (rider model space): the ground spot kBikeGround, pulled in towards the hip until the leg
// reaches it (human 2026-10-17: "when stopped the left leg should stand on the ground, it looks a bit floating" - a
// fixed spot 40 cm out could be past thigh + shin, 0.87 m, so the stretched leg stopped short in the air). Works out
// from this palette's own hip, so any outfit / pose. Never nearer the bike than kBikeFootOut (test 2026-10-18: a foot
// straight under the hip hung by the engine); too high there -> tiptoe; still short -> g_bikeFootShort counts it;
// the left hip's height over the ground spot and the leg's reach are logged (g_bikeFootH / g_bikeFootReach) to size
// the real fix (hip slide / more stop lean / toes down)
static volatile LONG g_bikeFootShort = 0;
static float g_bikeFootH = 0.0f, g_bikeFootReach = 0.0f;
// tiptoe: when the flat foot cannot reach, the ankle rises up to kBikeTiptoe and the toes point down to the ground (a
// short rider on a real bike; the 4WD drive pose sits the hips ~1 m up - recon gani: hips 0.938 over the root - vs a
// 0.87 m leg); kBikeFootLen = ankle to toe tip
static const float kBikeTiptoe = 0.08f, kBikeFootLen = 0.14f, kBikeFootOut = 0.30f;
static void bike_foot_ground(const float* flat, const float* pal, const signed char* sl, int side, float* out, float* toeOut)
{
    float H[3], K[3], A[3], flatInv[12], hb[3];
    bike_pt34(pal + sl[0] * 12, kBikeLegBind[side * 4 + 0], H);
    bike_pt34(pal + sl[1] * 12, kBikeLegBind[side * 4 + 1], K);
    bike_pt34(pal + sl[2] * 12, kBikeLegBind[side * 4 + 2], A);
    float hk[3] = { K[0] - H[0], K[1] - H[1], K[2] - H[2] }, ka[3] = { A[0] - K[0], A[1] - K[1], A[2] - K[2] };
    float reach = 0.97f * (bike_len3(hk) + bike_len3(ka));   // not quite straight: a locked knee looks wrong
    bike_inv34(flat, flatInv);
    bike_pt34(flatInv, H, hb);   // the hip in the (unleaned) bike frame
    float g[3] = { kBikeGround[side][0], kBikeGround[side][1], kBikeGround[side][2] };
    float toe[3] = { kBikeToeGround[side][0], kBikeToeGround[side][1], kBikeToeGround[side][2] };
    float h = hb[1] - g[1];
    if (side == 0)
    {
        g_bikeFootH = h;   // before any tiptoe; diagnostics only: a torn write is harmless
        g_bikeFootReach = reach;
    }
    // B: on the ground beside the hip, just outside the bike (|x| = kBikeFootOut) - the nearest place the foot may go
    // (straight under the hip is inside the engine: test 2026-10-18 screenshot)
    float bx = g[0] < 0.0f ? -kBikeFootOut : kBikeFootOut, bz = hb[2];
    float dB = fabsf(bx - hb[0]);
    float needV = reach > dB ? sqrtf(reach * reach - dB * dB) : 0.0f;   // the deepest the ankle reaches at B
    if (h > needV)
    {
        // too high for a flat foot even at B: tiptoe there (ankle up, toes down), up to kBikeTiptoe
        float lift = h - needV > kBikeTiptoe ? kBikeTiptoe : h - needV;
        g[0] = bx;
        g[2] = bz;
        g[1] += lift;
        float sp = lift / kBikeFootLen;   // toes down: sin(pitch) = lift / foot length
        toe[1] = -sp / sqrtf(1.0f - sp * sp) * sqrtf(toe[0] * toe[0] + toe[2] * toe[2]);
        if (side == 0 && h - lift > needV + 0.005f)
        {
            InterlockedIncrement(&g_bikeFootShort);   // still short on tiptoe: floats by the rest
        }
    }
    else
    {
        // flat foot: from B out towards the ground spot as far as the leg reaches
        float r2 = reach * reach - h * h;
        float px = bx, pz = bz;
        for (int k = 10; k >= 0; --k)
        {
            float t = k * 0.1f;
            float qx = bx + (g[0] - bx) * t, qz = bz + (g[2] - bz) * t;
            float ex = qx - hb[0], ez = qz - hb[2];
            if (ex * ex + ez * ez <= r2)
            {
                px = qx;
                pz = qz;
                break;
            }
        }
        g[0] = px;
        g[2] = pz;
    }
    bike_pt34(flat, g, out);
    memcpy(toeOut, toe, sizeof(toe));
}

static void bike_legs_draw(ID3D11DeviceContext* ctx, UINT count, UINT start, INT base)
{
    // every table row for this index count (a count two outfits use differently has one row per variant)
    const BikeLegMesh* cands[8];
    int nc = 0;
    for (size_t i = 0; i < sizeof(kBikeLegMeshes) / sizeof(kBikeLegMeshes[0]) && nc < 8; ++i)
    {
        if (kBikeLegMeshes[i].idx == count)
        {
            cands[nc++] = &kBikeLegMeshes[i];
        }
    }
    int first = t_bikePalFirst;
    t_bikePalFirst = 0;
    if (nc == 0 && !(first && g_bikeRevPose))
    {
        return;   // not a leg mesh: the palette's later draws are tried too (which mesh draws first varies: flashing)
    }
    float bw[12], down[2], vf, lean, rel[12];
    int relValid;
    AcquireSRWLockShared(&g_bikeLock);
    memcpy(bw, g_bike.world, sizeof(bw));
    down[0] = g_bikeFootDown[0];
    down[1] = g_bikeFootDown[1];
    vf = g_bike.vel[0] * bw[2] + g_bike.vel[1] * bw[6] + g_bike.vel[2] * bw[10];
    lean = g_bike.lean;
    memcpy(rel, g_bikeRel, sizeof(rel));
    relValid = g_bikeRelValid;
    ReleaseSRWLockShared(&g_bikeLock);
    if (!relValid)
    {
        float wsInv[12];
        bike_inv34(t_bikeObj, wsInv);
        bike_mul34(wsInv, bw, rel);   // fallback until the first same-frame pair (a frame old at speed)
    }
    int changed = 0;
    if (first && g_bikeRevPose)
    {
        if (vf > 2.0f && fabsf(lean) < 0.05f)
        {
            bike_pose_store(count, start, base, rel);
        }
        // only while the GAME reverses: while the plugin paddles the game shows its stopped pose, and kept riding
        // parts mixed with it flashed (human 2026-10-17 screenshots: Snake doubled while reversing)
        else if (vf < -0.3f && !g_bikeSuppressRev && bike_pose_apply(count, start, base, rel))
        {
            changed = 1;
            InterlockedIncrement(&g_bikePoseUsed);
        }
    }
    if (nc > 0)
    {
        t_bikePalState = 2;
        float pre[kBikeBones * 12];
        memcpy(pre, t_bikePal, sizeof(pre));
        // bike frame -> rider model space (same-frame pair): pegs move with the drawn lean, the ground does not
        float flat[12], leaned[12];
        memcpy(flat, rel, sizeof(flat));
        bike_mul34(t_bikePalLean, flat, leaned);
        if (bike_nl_active() && g_bikeNativeMode == 1 && g_bikeNativeRider && fabsf(g_nlLean) > 1e-5f)
        {
            // native lean: rel already holds the leaned bike (pegs lean with it); the ground is its upright frame
            float Rz[12];
            bike_rotz34(g_nlLean, Rz);
            bike_mul34(rel, Rz, flat);
        }
        double now = water_now();
        const BikeLegMesh* use = NULL;
        int sideHas[2] = { 0, 0 }, sideDone[2] = { 0, 0 }, anyChain = 0;
        // rows with a whole leg chain: the first whose leg IK passes the bone-length check is this palette
        for (int c = 0; c < nc && use == NULL; ++c)
        {
            const BikeLegMesh* e = cands[c];
            int has[2] = { 0, 0 }, done[2] = { 0, 0 };
            int leftover = 0;
            int sameDraw = t_bikeChainDraw[0] == count && t_bikeChainDraw[1] == start && t_bikeChainDraw[2] == (UINT)base;
            if (now - t_bikeChainT < kBikePassWindow && !sameDraw)
            {
                for (int side = 0; side < 2 && !leftover; ++side)
                {
                    int hip = e->slot[side * 4];
                    for (int j = 0; j < t_bikeChainN && hip >= 0; ++j)
                    {
                        if (t_bikeChainBone[j] == 13 + side * 4 && t_bikeChainSlot[j] == hip &&
                            memcmp(t_bikeChainPre[j], t_bikePal + hip * 12, 12 * sizeof(float)) == 0)
                        {
                            leftover = 1;   // the leg palette's hip at the same slot: a leftover, not this palette's legs
                        }
                    }
                }
            }
            if (leftover)
            {
                continue;
            }
            for (int side = 0; side < 2; ++side)
            {
                const signed char* sl = e->slot + side * 4;
                if (sl[0] < 0 || sl[1] < 0 || sl[2] < 0 || sl[0] >= kBikeBones || sl[1] >= kBikeBones || sl[2] >= kBikeBones || sl[3] >= kBikeBones)
                {
                    continue;
                }
                has[side] = 1;
                anyChain = 1;
                float tp[3], tg[3], t[3], dp[3], dg[3], dir[3];
                bike_pt34(leaned, kBikePeg[side], tp);
                float toeB[3];
                bike_foot_ground(flat, t_bikePal, sl, side, tg, toeB);
                bike_dir34(leaned, kBikeToePeg[side], dp);
                bike_dir34(flat, toeB, dg);
                for (int i = 0; i < 3; ++i)
                {
                    t[i] = tp[i] + (tg[i] - tp[i]) * down[side];
                    dir[i] = dp[i] + (dg[i] - dp[i]) * down[side];
                }
                float d[36], jt[9];
                if (!(g_bikePartsMask & 1))
                {
                    continue;
                }
                if (bike_leg_ik(t_bikePal, sl, kBikeLegBind + side * 4, t, dir, d, jt))
                {
                    for (int j = 0; j < 3; ++j)
                    {
                        memcpy(t_bikeSegPre[side * 3 + j], pre + sl[j] * 12, 12 * sizeof(float));
                        bike_slot_note(count, sl[j], 13 + side * 4 + j, "leg chain IK");
                    }
                    for (int j = 0; j < 3; ++j)
                    {
                        memcpy(t_bikeLegDelta[side * 3 + j], d + j * 12, 12 * sizeof(float));
                        t_bikeLegDeltaT[side * 3 + j] = now;
                    }
                    memcpy(t_bikeLegJoint[side], jt, sizeof(jt));
                    t_bikeLegJointT[side] = now;
                    done[side] = 1;
                    changed = 1;
                }
            }
            if (done[0] || done[1])
            {
                use = e;
                sideHas[0] = has[0];
                sideHas[1] = has[1];
                sideDone[0] = done[0];
                sideDone[1] = done[1];
            }
        }
        if (use != NULL)
        {
            // the chain palette: its helpers follow their segment (position-checked), then every leg / helper bone is
            // remembered before / after for the other palettes of this pass
            int seg[24], sl[24];
            const float* bind[24];
            int n = bike_follow_list(use, sideHas, seg, sl, bind);
            for (int k = 0; k < n; ++k)
            {
                if ((g_bikePartsMask & 2) && bike_follow_ok(seg[k], sl[k], bind[k], sideHas, sideDone, now))
                {
                    bike_follow_apply(seg[k], sl[k]);
                    bike_slot_note(count, sl[k], k < use->nh ? use->hbone[k] : -1, "helper follows its leg segment");
                    changed = 1;
                }
                else
                {
                    InterlockedIncrement(&g_bikeHelperRejects);
                }
            }
            t_bikeChainN = 0;
            for (int k = 0; k < 8 + use->nh && t_bikeChainN < 40; ++k)
            {
                int slot = k < 8 ? use->slot[k] : use->hslot[k - 8];
                int bone = k < 8 ? 13 + k : use->hbone[k - 8];
                if (slot < 0 || slot >= kBikeBones)
                {
                    continue;
                }
                t_bikeChainBone[t_bikeChainN] = (unsigned char)bone;
                t_bikeChainSlot[t_bikeChainN] = (signed char)slot;
                memcpy(t_bikeChainPre[t_bikeChainN], pre + slot * 12, 12 * sizeof(float));
                memcpy(t_bikeChainPost[t_bikeChainN], t_bikePal + slot * 12, 12 * sizeof(float));
                memcpy(t_bikeChainPost[t_bikeChainN] + 12, t_bikePal + (kBikeBones + slot) * 12, 12 * sizeof(float));
                ++t_bikeChainN;
            }
            t_bikeChainT = now;
            memcpy(t_bikeChainObj, t_bikeObj, sizeof(t_bikeChainObj));
            t_bikeChainDraw[0] = count;
            t_bikeChainDraw[1] = start;
            t_bikeChainDraw[2] = (UINT)base;
        }
        else if (now - t_bikeChainT < kBikePassWindow && t_bikeChainN > 0 && memcmp(t_bikeObj, t_bikeChainObj, sizeof(t_bikeChainObj)) == 0)
        {
            // rows without a working chain (pouches, holsters): only a row with a bone that EXACTLY matches the leg
            // palette's "before" for that bone id (same bone, same pass = Snake's body); its matched bones take the
            // leg palette's "after", its other helpers follow their segment (position-checked)
            for (int c = 0; c < nc && use == NULL; ++c)
            {
                const BikeLegMesh* e = cands[c];
                int real = 0, contra = 0;
                for (int k = 0; k < 8 + e->nh; ++k)
                {
                    int slot = k < 8 ? e->slot[k] : e->hslot[k - 8];
                    int bone = k < 8 ? 13 + k : e->hbone[k - 8];
                    if (slot < 0 || slot >= kBikeBones)
                    {
                        continue;
                    }
                    for (int j = 0; j < t_bikeChainN; ++j)
                    {
                        if (t_bikeChainBone[j] != bone)
                        {
                            continue;
                        }
                        int same = memcmp(t_bikeChainPre[j], t_bikePal + slot * 12, 12 * sizeof(float)) == 0;
                        if (!same)
                        {
                            ++contra;   // the row says bone X sits here, but this slot holds something else
                        }
                        else if (t_bikeChainSlot[j] != slot)
                        {
                            ++real;     // bone X at its own slot in this palette (a leftover would sit at X's leg slot)
                        }
                        break;
                    }
                }
                if (real > 0 && contra == 0)
                {
                    use = e;
                }
            }
            if (use != NULL && !(g_bikePartsMask & 4))
            {
                use = NULL;
            }
            if (use != NULL)
            {
                const int none[2] = { 0, 0 };
                for (int k = 0; k < 8 + use->nh; ++k)
                {
                    int slot = k < 8 ? use->slot[k] : use->hslot[k - 8];
                    int bone = k < 8 ? 13 + k : use->hbone[k - 8];
                    if (slot < 0 || slot >= kBikeBones)
                    {
                        continue;
                    }
                    int j = 0;
                    for (; j < t_bikeChainN && t_bikeChainBone[j] != bone; ++j)
                    {
                    }
                    if (j < t_bikeChainN)
                    {
                        memcpy(t_bikePal + slot * 12, t_bikeChainPost[j], 12 * sizeof(float));
                        memcpy(t_bikePal + (kBikeBones + slot) * 12, t_bikeChainPost[j] + 12, 12 * sizeof(float));
                        bike_slot_note(count, slot, bone, "other palette, exact copy of the leg palette's bone");
                        changed = 1;
                    }
                    else if (k >= 8 && bike_follow_ok(use->hseg[k - 8], slot, use->hbind[k - 8], none, none, now))
                    {
                        bike_follow_apply(use->hseg[k - 8], slot);   // a helper only this palette has (e.g. 123)
                        bike_slot_note(count, slot, bone, "other palette, helper follows its leg segment");
                        changed = 1;
                    }
                }
            }
        }
        if (use == NULL && anyChain)
        {
            InterlockedIncrement(&g_bikeLegRejects);
        }
    }
    if (!changed)
    {
        return;
    }
    D3D11_MAPPED_SUBRESOURCE ms = {};
    t_bikeRemap = 1;
    if (SUCCEEDED(ctx->Map(t_bikePalRes, 0, D3D11_MAP_WRITE_DISCARD, 0, &ms)) && ms.pData != NULL)
    {
        memcpy(ms.pData, t_bikePal, sizeof(t_bikePal));
        ctx->Unmap(t_bikePalRes, 0);
        InterlockedIncrement(&g_bikeLegWrites);
    }
    t_bikeRemap = 0;
}

static void bike_scan_track(const float* w, const float* vel, float yawRate);
static void bike_body_frame(const float* w);

// From the DrawIndexed hook: the bike body draw latches the bike's world; once per frame the motion and lean update.
static void bike_note_draw(ID3D11DeviceContext* ctx, UINT count, UINT start, INT base)
{
    if (bike_armed() && g_bikeLegs && t_bikePalState == 1 && t_bikePalCtx == ctx && t_bikeObjKind == 2 && t_bikeObjCtx == ctx)
    {
        bike_legs_draw(ctx, count, start, base);
    }
    if (!bike_armed() || count != kBikeBodyIndices || t_bikeObjCtx != ctx)
    {
        return;
    }
    double now = water_now();
    float ex = t_bikeObj[3] - t_bikeEye[0], ey = t_bikeObj[7] - t_bikeEye[1], ez = t_bikeObj[11] - t_bikeEye[2];
    float eyeDist = sqrtf(ex * ex + ey * ey + ez * ez);
    if (eyeDist < 9.0f)
    {
        g_biNearT = now;   // the HUD icon swap: Snake is at the bike (shadow passes see it from far away)
    }
    AcquireSRWLockExclusive(&g_bikeLock);
    double dt = now - g_bike.t;
    float pd = 0.0f;
    if (g_bikePredValid)
    {
        float px = t_bikeObj[3] - g_bikePred[0], py = t_bikeObj[7] - g_bikePred[1], pz = t_bikeObj[11] - g_bikePred[2];
        pd = sqrtf(px * px + py * py + pz * pz);
    }
    if (g_bike.valid && dt < 0.004)
    {
        // same frame (other passes, other bikes): keep the bike that continues the last frame's (review: several
        // bikes of this type on the map, the first drawn won); with no history, the one nearest the camera
        int better = g_bikePredValid ? pd < g_bikeBestPred - 0.3f : eyeDist < g_bike.bestEyeDist - 0.5f;
        if (better)
        {
            memcpy(g_bike.world, t_bikeObj, sizeof(g_bike.world));
            g_bike.bestEyeDist = eyeDist;
            g_bikeBestPred = pd;
        }
        ReleaseSRWLockExclusive(&g_bikeLock);
        return;
    }
    if (g_bike.valid && dt < 0.5)
    {
        float v[3] = { (t_bikeObj[3] - g_bike.world[3]) / (float)dt, (t_bikeObj[7] - g_bike.world[7]) / (float)dt,
                       (t_bikeObj[11] - g_bike.world[11]) / (float)dt };
        float speed = sqrtf(v[0] * v[0] + v[2] * v[2]);
        float jump = speed * (float)dt;
        if (jump < 3.0f)   // not a teleport / another bike
        {
            float h0 = atan2f(g_bike.world[2], g_bike.world[10]);
            float h1 = atan2f(t_bikeObj[2], t_bikeObj[10]);
            float dh = h1 - h0;
            while (dh > 3.14159265f) dh -= 6.2831853f;
            while (dh < -3.14159265f) dh += 6.2831853f;
            float a = (float)(dt / (0.1 + dt));   // light smoothing of the measured motion
            for (int i = 0; i < 3; ++i) g_bike.vel[i] += (v[i] - g_bike.vel[i]) * a;
            g_bike.yawRate += (dh / (float)dt - g_bike.yawRate) * a;
            // forward speed (signed: reversing leans the other way, as a real bike would steer)
            float fwd = g_bike.vel[0] * t_bikeObj[2] + g_bike.vel[2] * t_bikeObj[10];
            float yawForLean = g_bike.yawRate, fwdForLean = fwd;
            if (now - g_bikeBodyMotionT < 0.1)
            {
                yawForLean = g_bikeBodyYaw;   // the physics body's own turn rate and speed: in step with the turning
                fwdForLean = g_bikeBodyFwd;
            }
            float target = atanf(fwdForLean * yawForLean / 9.81f) * g_bikeGain;
            float fade = fabsf(fwd) < g_bikeMinSpeed ? fabsf(fwd) / g_bikeMinSpeed : 1.0f;
            float lim = g_bikeMaxDeg * 3.14159265f / 180.0f;
            target = (target > lim ? lim : (target < -lim ? -lim : target)) * fade;
            // stopped: rest on the planted foot (+ = top towards the bike's left, the usual foot)
            target += kBikeStopLean * (g_bikeFootDown[0] - g_bikeFootDown[1]) * (g_bikeLegs ? 1.0f : 0.0f);
            float b = (float)(dt / (g_bikeSmooth + dt));
            if (g_bikeGripModel)
            {
                target += g_bikeWobble * sinf((float)(now * 6.2831853 * 7.0));   // warning: a 7 Hz wobble
                if (g_bikeGripState == 3 || g_bikeGripState == 5)
                {
                    // while the carrier itself is rolled over the physics shows the fall (drawn lean 0); once the game
                    // stands the empty vehicle up again, it is drawn lying on its side until Snake gets back on
                    int carrierUp = t_bikeObj[5] > 0.9f;
                    target = carrierUp && !g_bikeFallRoll ? g_bikeCrashSide * 1.48f : 0.0f;
                    b = (float)(dt / (0.12 + dt));
                }
                else if (g_bikeGripState == 4)
                {
                    b = (float)(dt / (0.35 + dt));      // picked up again
                }
            }
            g_bike.leanPrev2 = g_bike.leanPrev;
            g_bike.leanPrev = g_bike.lean;
            g_bike.lean += (target - g_bike.lean) * b;
            // front wheel: the distance moved along the bike's forward axis this frame / radius (top rolls forward)
            float ds = (t_bikeObj[3] - g_bike.world[3]) * t_bikeObj[2] + (t_bikeObj[7] - g_bike.world[7]) * t_bikeObj[6] +
                (t_bikeObj[11] - g_bike.world[11]) * t_bikeObj[10];
            // feet: left down when stopped, both when reversing (hysteresis 0.8 / 1.5 m/s), eased over 0.25 s
            float fwdRaw = fwd;
            int stopped = fabsf(fwdRaw) < (g_bikeFootDown[0] > 0.5f ? 1.5f : 0.8f);
            int reversing = fwdRaw < -0.3f;
            float e = (float)(dt / (0.25 + dt));
            g_bikeFootDown[0] += ((stopped || reversing ? 1.0f : 0.0f) - g_bikeFootDown[0]) * e;
            g_bikeFootDown[1] += ((reversing ? 1.0f : 0.0f) - g_bikeFootDown[1]) * e;
            g_bike.spinPrev = g_bike.spin;
            g_bike.spin = fmodf(g_bike.spin + ds / kBikeFrontRadius, 6.2831853f);
        }
    }
    // the prediction for the next frame's candidates (from the previous latch, before it is replaced)
    if (g_bike.valid && dt < 0.5)
    {
        g_bikeBestPred = pd;
    }
    if (g_bike.valid && dt > 0.004 && dt < 0.2)
    {
        g_bikeFrameDt += (dt - g_bikeFrameDt) * 0.1;   // a new frame: smoothed frame time
    }
    memcpy(g_bike.world, t_bikeObj, sizeof(g_bike.world));
    g_bike.t = now;
    float fdt = (float)g_bikeFrameDt;
    g_bikePred[0] = g_bike.world[3] + g_bike.vel[0] * fdt;
    g_bikePred[1] = g_bike.world[7] + g_bike.vel[1] * fdt;
    g_bikePred[2] = g_bike.world[11] + g_bike.vel[2] * fdt;
    g_bikePredValid = 1;
    // the rider's world from this same frame: within half a frame (a fixed 12 ms paired the previous frame above 83 fps
    // = legs a frame behind at speed)
    double same = g_bikeFrameDt * 0.5;
    same = same > 0.012 ? 0.012 : (same < 0.002 ? 0.002 : same);
    if (now - g_bikeRiderT < same)
    {
        float wsInv[12];
        bike_inv34(g_bikeRiderW, wsInv);
        // seated, the bike sits still in the rider's frame: a pairing that jumps is a rider world from the other frame
        // (2026-10-17, human: "skeleton issues when reaching high speeds", 150 km/h = 0.7 m per frame; the time window
        // above can still mix two frames). Above 5 m/s a jump over 12 cm is refused and the last pairing kept; 30 in a row
        // (getting on / off) are taken anyway
        float relNew[12];
        bike_mul34(wsInv, g_bike.world, relNew);
        float jx = relNew[3] - g_bikeRel[3], jy = relNew[7] - g_bikeRel[7], jz = relNew[11] - g_bikeRel[11];
        float jump = sqrtf(jx * jx + jy * jy + jz * jz);
        float spd = sqrtf(g_bike.vel[0] * g_bike.vel[0] + g_bike.vel[1] * g_bike.vel[1] + g_bike.vel[2] * g_bike.vel[2]);
        if (g_bikeRelValid && spd > 5.0f && jump > 0.12f && g_bikeRelRejectRun < 30)
        {
            ++g_bikeRelRejectRun;
            InterlockedIncrement(&g_bikeRelRejects);
        }
        else
        {
            g_bikeRelJumpMax = g_bikeRelValid && jump > g_bikeRelJumpMax ? jump : g_bikeRelJumpMax;
            memcpy(g_bikeRel, relNew, sizeof(relNew));
            g_bikeRelRejectRun = 0;
        }
        g_bikeRelValid = 1;
        float dlt[3] = { g_bikeRiderW[3] - g_bike.world[3], g_bikeRiderW[7] - g_bike.world[7], g_bikeRiderW[11] - g_bike.world[11] };
        float lat = dlt[0] * g_bike.world[0] + dlt[1] * g_bike.world[4] + dlt[2] * g_bike.world[8];
        float along = dlt[0] * g_bike.world[2] + dlt[1] * g_bike.world[6] + dlt[2] * g_bike.world[10];
        float up = dlt[0] * g_bike.world[1] + dlt[1] * g_bike.world[5] + dlt[2] * g_bike.world[9];
        (void)lat;
        (void)along;
        (void)up;
        g_bikeRiderSeated = 1;   // kind 2 is only given on the seat now (bike_classify)
    }
    g_bike.valid = 1;
    g_bike.bestEyeDist = eyeDist;
    float lean = g_bike.lean, yr = g_bike.yawRate, sp = sqrtf(g_bike.vel[0] * g_bike.vel[0] + g_bike.vel[2] * g_bike.vel[2]);
    float vel[3] = { g_bike.vel[0], g_bike.vel[1], g_bike.vel[2] };
    ReleaseSRWLockExclusive(&g_bikeLock);
    bike_scan_track(t_bikeObj, vel, yr);
    if (bike_nl_active() && g_bikeNativeMode == 1 && fabsf(g_nlLean) > 1e-5f)
    {
        // native lean (mode 1): the drawn world is rolled; the handling (side / up axes, the body check) needs it upright
        float Rz[12], up[12];
        bike_rotz34(g_nlLean, Rz);
        bike_mul34(t_bikeObj, Rz, up);
        bike_body_frame(up);
    }
    else
    {
        bike_body_frame(t_bikeObj);
    }
    bike_audio_frame(now, vel[0] * t_bikeObj[2] + vel[1] * t_bikeObj[6] + vel[2] * t_bikeObj[10], eyeDist);
    bike_lp_frame(now);
    bike_nl_frame(now);
    bike_lf_frame(now);
    if ((g_bikeDebug || g_bikeLeanPax) && now - g_bikeLogT > 2.0)   // passengers: logged while that test is on
    {
        g_bikeLogT = now;
        char line[400];
        _snprintf_s(line, sizeof(line), _TRUNCATE, "mgsvcs_core: bike at (%.1f, %.1f, %.1f) speed %.1f m/s yaw rate %.2f rad/s lean %.1f deg; "
            "uploads seen %ld, bike %ld, rider %ld, passenger %ld (not: outside %ld, slow %ld, settling %ld; last outside at lat %.2f "
            "along %.2f up %.2f side cos %.2f)", t_bikeObj[3], t_bikeObj[7], t_bikeObj[11], sp, yr, lean * 57.2958f,
            (long)g_bikeObjSeen, (long)g_bikeBikeHits, (long)g_bikeRiderHits, (long)g_bikePaxHits, (long)g_bikePaxOut,
            (long)g_bikePaxSlow, (long)g_bikePaxYoung, g_bikePaxLastOut[0], g_bikePaxLastOut[1], g_bikePaxLastOut[2],
            g_bikePaxLastOut[3]);
        log_core(line);
    }
}

// ---- recon R1 (analysis/motorcycle_recon.md "Own bike physics: recon R1"): where the game keeps the vehicle's
// physics body, and how the steering input arrives. Read-only towards the game, started from the menu:
//   A. positions: with the bike stopped, every float triple in the game's private read/write memory within 1 m of the
//      bike's drawn origin (x, y, z contiguous, or 16 bytes apart = a 3x4 translation column) is noted with its offset
//      in the bike's frame; over 40 m of riding only those that stay rigid with the bike survive. All survivors are
//      logged one line each; those near the origin / centre of mass, or ahead of the drawing, with 512 bytes around.
//   B. velocity: riding straight at a steady speed, every float triple matching the bike's measured velocity (world,
//      or in the bike's frame) is noted; over 150 m with 90 deg of turning only those that keep matching survive;
//      logged with 512 bytes around and the nearest surviving position in the same allocation.
//   C. input: the exe's pointers to XInputGetState (xinput1_3 ordinals 2 / 100), GetRawInputData and
//      GetKeyboardState are swapped for passthroughs that count calls and log (stick, triggers, keys) on the bike.
// Run 1 (2026-10-14): 2853 -> 346 position survivors; the first 48 by address were Snake's bones (pitched frame),
// copies of the drawn matrix and a bounding box, none with a velocity within 256 bytes; no input line (only
// successful XInput reads were logged).
struct BikeCand
{
    const float* p;
    int stride;           // floats between x, y, z: 1 (vector) or 4 (3x4 translation column)
    int kind;             // 0 position, 1 velocity in world, 2 velocity in the bike's frame
    float off[3];         // position: offset from the bike's origin in the bike's frame, at the scan
    float maxErr;         // worst mismatch: m (position) or m/s (velocity)
    float vl0[3];         // position: the bike's velocity in its own frame when this one was found (scan while riding)
    float leadSum;        // position: lead fit, sum of e.d with d = v - R vl0 (the part of the error a time lead explains)
    float leadDen;        // sum of d.d; lead = leadSum / leadDen (s, + = ahead of the drawn bike)
    int samples;
};
static const int kBikeScanMax = 16384;
static BikeCand* g_bikeScanP = NULL;   // position candidates
static BikeCand* g_bikeScanV = NULL;   // velocity candidates
static int g_bikeScanNP = 0, g_bikeScanNV = 0, g_bikeAliveP = 0, g_bikeAliveV = 0, g_bikeScanOverflow = 0;
// 0 idle, 1 scanning positions, 2 sorting positions, 3 waiting for a straight steady ride, 4 scanning velocity,
// 5 sorting velocity, 6 done, 7 pointer search (after the positions)
static volatile LONG g_bikeScanState = 0;
static const float* g_bikePtrT[4];      // pointer search targets: the positions furthest ahead of the drawing
static int g_bikePtrN = 0;
static volatile LONG g_bikeScanBusy = 0;
static float g_bikeScanW[12];        // the bike's world for the chunk being scanned (refreshed per 4 MB: works while riding)
static float g_bikeScanVel[6];       // velocity at the velocity scan: world, then in the bike's frame
static float g_bikeScanTol = 1.0f;
static float g_bikeScanSpeed = 0.0f;   // m/s while the position scan runs
static float g_bikeScanVelNow[3];      // world velocity for the chunk being scanned
static float g_bikeScanMoved = 0.0f, g_bikeScanTurned = 0.0f, g_bikeScanSteady = 0.0f, g_bikeScanLast[3];
static double g_bikeScanLastT = 0.0;

static int bike_on_screen(void)
{
    return g_bike.valid && water_now() - g_bike.t < 0.5;
}

static void bike_scan_add(const float* p, int stride, int kind)
{
    BikeCand* arr = kind == 0 ? g_bikeScanP : g_bikeScanV;
    int& n = kind == 0 ? g_bikeScanNP : g_bikeScanNV;
    if (n >= kBikeScanMax)
    {
        g_bikeScanOverflow = 1;
        return;
    }
    BikeCand& c = arr[n++];
    memset(&c, 0, sizeof(c));
    c.p = p;
    c.stride = stride;
    c.kind = kind;
    if (kind == 0)
    {
        float d[3] = { p[0] - g_bikeScanW[3], p[stride] - g_bikeScanW[7], p[2 * stride] - g_bikeScanW[11] };
        for (int i = 0; i < 3; ++i)   // R^T d (rows of the 3x4 are the rotation's rows)
        {
            c.off[i] = g_bikeScanW[0 * 4 + i] * d[0] + g_bikeScanW[1 * 4 + i] * d[1] + g_bikeScanW[2 * 4 + i] * d[2];
            c.vl0[i] = g_bikeScanW[0 * 4 + i] * g_bikeScanVelNow[0] + g_bikeScanW[1 * 4 + i] * g_bikeScanVelNow[1] +
                g_bikeScanW[2 * 4 + i] * g_bikeScanVelNow[2];
        }
    }
}

static int bike_scan_region(const unsigned char* base, size_t bytes, int velocity)
{
    float t[6];
    int nt = velocity ? 2 : 1;
    if (velocity)
    {
        memcpy(t, g_bikeScanVel, sizeof(t));
    }
    else
    {
        t[0] = g_bikeScanW[3];
        t[1] = g_bikeScanW[7];
        t[2] = g_bikeScanW[11];
    }
    const float tol = velocity ? g_bikeScanTol : 1.0f + 0.1f * g_bikeScanSpeed;
    __try
    {
        const float* f = (const float*)base;
        size_t n = bytes / 4;
        for (size_t i = 0; i + 10 < n; ++i)
        {
            float x = f[i];
            for (int k = 0; k < nt; ++k)
            {
                const float* q = t + 3 * k;
                if (!(fabsf(x - q[0]) < tol))
                {
                    continue;
                }
                if (fabsf(f[i + 1] - q[1]) < tol && fabsf(f[i + 2] - q[2]) < tol)
                {
                    bike_scan_add(f + i, 1, velocity ? 1 + k : 0);
                }
                if (!velocity && fabsf(f[i + 4] - q[1]) < tol && fabsf(f[i + 8] - q[2]) < tol)
                {
                    bike_scan_add(f + i, 4, 0);
                }
            }
        }
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        return 0;
    }
    return 1;
}

static DWORD WINAPI bike_scan_thread(LPVOID param)
{
    int velocity = param != NULL;
    double t0 = water_now();
    unsigned long long bytes = 0;
    int faults = 0;
    unsigned char* a = (unsigned char*)0x10000;
    MEMORY_BASIC_INFORMATION mbi;
    while ((unsigned long long)a < 0x7fffffff0000ull && VirtualQuery(a, &mbi, sizeof(mbi)) == sizeof(mbi))
    {
        unsigned char* next = (unsigned char*)mbi.BaseAddress + mbi.RegionSize;
        DWORD prot = mbi.Protect & 0xff;
        if (mbi.State == MEM_COMMIT && mbi.Type == MEM_PRIVATE && (prot == PAGE_READWRITE || prot == PAGE_EXECUTE_READWRITE) &&
            (mbi.Protect & (PAGE_GUARD | PAGE_NOCACHE | PAGE_WRITECOMBINE)) == 0 &&
            (void*)g_bikeScanP != mbi.AllocationBase && (void*)g_bikeScanV != mbi.AllocationBase)
        {
            for (size_t off = 0; off < mbi.RegionSize; off += 0x400000)
            {
                size_t len = mbi.RegionSize - off < 0x400000 ? mbi.RegionSize - off : 0x400000;
                if (!velocity)
                {
                    AcquireSRWLockShared(&g_bikeLock);
                    memcpy(g_bikeScanW, g_bike.world, sizeof(g_bikeScanW));
                    g_bikeScanSpeed = sqrtf(g_bike.vel[0] * g_bike.vel[0] + g_bike.vel[1] * g_bike.vel[1] + g_bike.vel[2] * g_bike.vel[2]);
                    memcpy(g_bikeScanVelNow, g_bike.vel, sizeof(g_bikeScanVelNow));
                    ReleaseSRWLockShared(&g_bikeLock);
                }
                // overlap 40 bytes so a triple across the chunk border is still seen
                size_t span = len + (off + len < mbi.RegionSize ? 40 : 0);
                if (!bike_scan_region((const unsigned char*)mbi.BaseAddress + off, span, velocity))
                {
                    ++faults;
                }
            }
            bytes += mbi.RegionSize;
        }
        if (next <= a)
        {
            break;
        }
        a = next;
    }
    char line[300];
    if (!velocity)
    {
        _snprintf_s(line, sizeof(line), _TRUNCATE, "mgsvcs_core: bike recon A: scanned %.0f MB in %.1f s (%d regions faulted), %d position candidates within "
            "1 m of (%.2f, %.2f, %.2f)%s", bytes / 1048576.0, water_now() - t0, faults, g_bikeScanNP, g_bikeScanW[3], g_bikeScanW[7],
            g_bikeScanW[11], g_bikeScanOverflow ? " (LIST FULL)" : "");
    }
    else
    {
        _snprintf_s(line, sizeof(line), _TRUNCATE, "mgsvcs_core: bike recon B: scanned %.0f MB in %.1f s (%d regions faulted), %d velocity candidates within "
            "%.2f m/s of world (%.2f, %.2f, %.2f) or bike frame (%.2f, %.2f, %.2f)%s", bytes / 1048576.0, water_now() - t0, faults,
            g_bikeScanNV, g_bikeScanTol, g_bikeScanVel[0], g_bikeScanVel[1], g_bikeScanVel[2], g_bikeScanVel[3], g_bikeScanVel[4],
            g_bikeScanVel[5], g_bikeScanOverflow ? " (LIST FULL)" : "");
    }
    log_core(line);
    g_bikeScanMoved = 0.0f;
    g_bikeScanTurned = 0.0f;
    g_bikeScanLastT = 0.0;
    if (!velocity)
    {
        g_bikeAliveP = g_bikeScanNP;
        InterlockedExchange(&g_bikeScanState, 2);
    }
    else
    {
        g_bikeAliveV = g_bikeScanNV;
        InterlockedExchange(&g_bikeScanState, 5);
    }
    return 0;
}

static int bike_read3(const float* p, int stride, float* out)
{
    __try
    {
        out[0] = p[0];
        out[1] = p[stride];
        out[2] = p[2 * stride];
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        return 0;
    }
    return 1;
}

static const void* bike_alloc_base(const void* p)
{
    MEMORY_BASIC_INFORMATION mbi;
    return VirtualQuery(p, &mbi, sizeof(mbi)) == sizeof(mbi) ? mbi.AllocationBase : NULL;
}

static void bike_local(const float* w, const float* v, float* out)   // world vector -> the bike's frame
{
    for (int i = 0; i < 3; ++i)
    {
        out[i] = w[0 * 4 + i] * v[0] + w[1 * 4 + i] * v[1] + w[2 * 4 + i] * v[2];
    }
}

// 512 bytes of floats around a candidate; positions also get the velocity matches within +-2 KB
static void bike_scan_dump(const BikeCand& c, const char* tag, const float* w, const float* vel, int rowsBefore = 8, int rowsAfter = 8)
{
    char line[1400];
    int n;
    if (c.kind == 0)
    {
        float sp = sqrtf(vel[0] * vel[0] + vel[1] * vel[1] + vel[2] * vel[2]);
        float tol = 0.5f + 0.25f * sp;
        float vl[3];
        bike_local(w, vel, vl);
        n = _snprintf_s(line, sizeof(line), _TRUNCATE, "mgsvcs_core: bike recon %s velocity (%.2f, %.2f, %.2f) local (%.2f, %.2f, %.2f) within 2 KB at:",
            tag, vel[0], vel[1], vel[2], vl[0], vl[1], vl[2]);
        for (int o = -512; o <= 509 && n < (int)sizeof(line) - 40; ++o)
        {
            float v[3];
            if (sp < 2.0f || !bike_read3(c.p + o, 1, v))
            {
                continue;
            }
            if (fabsf(v[0] - vel[0]) + fabsf(v[1] - vel[1]) + fabsf(v[2] - vel[2]) < tol)
            {
                n += _snprintf_s(line + n, sizeof(line) - n, _TRUNCATE, " %+d world", o * 4);
            }
            if (fabsf(v[0] - vl[0]) + fabsf(v[1] - vl[1]) + fabsf(v[2] - vl[2]) < tol)
            {
                n += _snprintf_s(line + n, sizeof(line) - n, _TRUNCATE, " %+d local", o * 4);
            }
        }
        log_core(line);
    }
    for (int row = -rowsBefore; row < rowsAfter; ++row)   // 8 floats a line
    {
        n = _snprintf_s(line, sizeof(line), _TRUNCATE, "mgsvcs_core: bike recon %s %+5d:", tag, row * 32);
        for (int i = 0; i < 8; ++i)
        {
            float v[3];
            unsigned u = 0;
            if (!bike_read3(c.p + row * 8 + i, 0, v))
            {
                n += _snprintf_s(line + n, sizeof(line) - n, _TRUNCATE, " ??");
                continue;
            }
            memcpy(&u, v, 4);
            if (u == 0)
            {
                n += _snprintf_s(line + n, sizeof(line) - n, _TRUNCATE, " 0");
            }
            else if (fabsf(v[0]) > 1e-5f && fabsf(v[0]) < 1e6f)
            {
                n += _snprintf_s(line + n, sizeof(line) - n, _TRUNCATE, " %.4g", (double)v[0]);
            }
            else
            {
                n += _snprintf_s(line + n, sizeof(line) - n, _TRUNCATE, " #%08x", u);
            }
        }
        log_core(line);
    }
}

// ---- input passthroughs (count + log only)
struct BikeXiState
{
    DWORD packet;
    WORD buttons;
    BYTE lt, rt;
    SHORT lx, ly, rx, ry;
};
typedef DWORD(WINAPI* BikeXiFn)(DWORD, BikeXiState*);
typedef UINT(WINAPI* BikeRawFn)(HRAWINPUT, UINT, LPVOID, PUINT, UINT);
typedef BOOL(WINAPI* BikeKbFn)(PBYTE);
static BikeXiFn g_bikeXiOrig[2] = { NULL, NULL };
static BikeRawFn g_bikeRawOrig = NULL;
static BikeKbFn g_bikeKbOrig = NULL;
static volatile LONG g_bikeXiCalls = 0, g_bikeXiOk = 0, g_bikeRawCalls = 0, g_bikeRawKeys = 0, g_bikeKbCalls = 0;
static DWORD g_bikeXiLast = 0;
static double g_bikeXiLogT = -100.0, g_bikeRawLogT = -100.0, g_bikeKbLogT = -100.0;
static int g_bikeInputSlots = -1;   // -1 not installed

static void bike_xi_note(DWORD r, const BikeXiState* s, int which)
{
    InterlockedIncrement(&g_bikeXiCalls);
    g_bikeXiLast = r;
    if (r != 0 || s == NULL)
    {
        return;
    }
    InterlockedIncrement(&g_bikeXiOk);
    double now = water_now();
    if (now - g_bikeXiLogT < 1.0 || !bike_on_screen() || !g_bikeRecon)
    {
        return;
    }
    g_bikeXiLogT = now;
    char line[220];
    _snprintf_s(line, sizeof(line), _TRUNCATE, "mgsvcs_core: bike recon input (XInputGetState%s): left stick %d %d, triggers L %u R %u, buttons %04x; "
        "bike yaw rate %.2f rad/s", which ? "Ex" : "", s->lx, s->ly, s->lt, s->rt, s->buttons, g_bike.yawRate);
    log_core(line);
}

static DWORD WINAPI bike_xi_get_state(DWORD user, BikeXiState* s)
{
    DWORD r = g_bikeXiOrig[0](user, s);
    if (r == 0 && s != NULL && bike_sup_rev())
    {
        s->lt = 0;   // the game must not start its own reverse (look-back animation); the plugin paddles instead
    }
    if (r == 0 && s != NULL && bike_sup_drive())
    {
        s->lt = s->rt = 0;   // down: the bike does not drive
        s->lx = s->ly = 0;
    }
    bike_xi_note(r, s, 0);
    return r;
}

static DWORD WINAPI bike_xi_get_state_ex(DWORD user, BikeXiState* s)
{
    DWORD r = g_bikeXiOrig[1](user, s);
    if (r == 0 && s != NULL && bike_sup_rev())
    {
        s->lt = 0;
    }
    if (r == 0 && s != NULL && bike_sup_drive())
    {
        s->lt = s->rt = 0;
        s->lx = s->ly = 0;
    }
    bike_xi_note(r, s, 1);
    return r;
}

static UINT WINAPI bike_raw_input(HRAWINPUT h, UINT cmd, LPVOID data, PUINT size, UINT hdr)
{
    UINT r = g_bikeRawOrig(h, cmd, data, size, hdr);
    InterlockedIncrement(&g_bikeRawCalls);
    if (cmd == RID_INPUT && data != NULL && r != (UINT)-1 && r >= sizeof(RAWINPUTHEADER) + sizeof(RAWKEYBOARD))
    {
        RAWINPUT* rw = (RAWINPUT*)data;
        USHORT vk = rw->data.keyboard.VKey;
        // only key PRESSES are hidden, never releases: a hidden release left the key held down in the game for good
        // (human 2026-10-15: "walks by itself, even after getting off the bike")
        int press = rw->header.dwType == RIM_TYPEKEYBOARD && !(rw->data.keyboard.Flags & RI_KEY_BREAK);
        if (bike_sup_drive() && press && (vk == 'W' || vk == 'A' || vk == 'S' || vk == 'D'))
        {
            rw->data.keyboard.VKey = VK_NONAME;   // down: the bike does not drive
            rw->data.keyboard.MakeCode = 0;
        }
        else if (bike_sup_rev() && press && rw->data.keyboard.VKey == 'S')
        {
            rw->data.keyboard.VKey = VK_NONAME;   // S hidden from the game while the plugin reverses
            rw->data.keyboard.MakeCode = 0;
        }
        const RAWINPUT* ri = (const RAWINPUT*)data;
        if (ri->header.dwType == RIM_TYPEKEYBOARD && bike_on_screen())
        {
            InterlockedIncrement(&g_bikeRawKeys);
            double now = water_now();
            if (now - g_bikeRawLogT > 0.25 && g_bikeRecon)
            {
                g_bikeRawLogT = now;
                char line[160];
                _snprintf_s(line, sizeof(line), _TRUNCATE, "mgsvcs_core: bike recon input (raw keyboard): vk %02x %s; bike yaw rate %.2f rad/s",
                    ri->data.keyboard.VKey, (ri->data.keyboard.Flags & RI_KEY_BREAK) ? "up" : "down", g_bike.yawRate);
                log_core(line);
            }
        }
    }
    return r;
}

static BOOL WINAPI bike_kb_state(PBYTE keys)
{
    BOOL r = g_bikeKbOrig(keys);
    InterlockedIncrement(&g_bikeKbCalls);
    if (r && keys != NULL && bike_sup_rev())
    {
        keys['S'] = 0;
    }
    if (r && keys != NULL && bike_sup_drive())
    {
        keys['W'] = keys['A'] = keys['S'] = keys['D'] = 0;
    }
    double now = water_now();
    if (r && keys != NULL && now - g_bikeKbLogT > 1.0 && bike_on_screen() && g_bikeRecon)
    {
        static const BYTE vks[] = { 'W', 'A', 'S', 'D', VK_UP, VK_DOWN, VK_LEFT, VK_RIGHT, VK_SHIFT, VK_SPACE, VK_CONTROL };
        static const char* names[] = { "W", "A", "S", "D", "up", "down", "left", "right", "shift", "space", "ctrl" };
        char line[200];
        int n = _snprintf_s(line, sizeof(line), _TRUNCATE, "mgsvcs_core: bike recon input (GetKeyboardState): down:");
        int any = 0;
        for (int i = 0; i < (int)sizeof(vks); ++i)
        {
            if (keys[vks[i]] & 0x80)
            {
                n += _snprintf_s(line + n, sizeof(line) - n, _TRUNCATE, " %s", names[i]);
                any = 1;
            }
        }
        if (any)
        {
            g_bikeKbLogT = now;
            _snprintf_s(line + n, sizeof(line) - n, _TRUNCATE, "; bike yaw rate %.2f rad/s", g_bike.yawRate);
            log_core(line);
        }
    }
    return r;
}

// the exe's import / function-pointer slots holding `target` (data of the image) -> `mine`; returns how many
static int bike_swap_exe_slots(void* target, void* mine)
{
    if (target == NULL)
    {
        return 0;
    }
    unsigned char* base = (unsigned char*)GetModuleHandleW(NULL);
    unsigned char* a = base;
    MEMORY_BASIC_INFORMATION mbi;
    int found = 0;
    while (VirtualQuery(a, &mbi, sizeof(mbi)) == sizeof(mbi) && mbi.AllocationBase == base)
    {
        DWORD prot = mbi.Protect & 0xff;
        if (mbi.State == MEM_COMMIT && (prot == PAGE_READONLY || prot == PAGE_READWRITE || prot == PAGE_WRITECOPY) &&
            (mbi.Protect & PAGE_GUARD) == 0)
        {
            void** p = (void**)mbi.BaseAddress;
            size_t n = mbi.RegionSize / sizeof(void*);
            for (size_t i = 0; i < n; ++i)
            {
                if (p[i] == target)
                {
                    DWORD old = 0;
                    if (VirtualProtect(&p[i], sizeof(void*), PAGE_READWRITE, &old))
                    {
                        p[i] = mine;
                        VirtualProtect(&p[i], sizeof(void*), old, &old);
                        ++found;
                    }
                }
            }
        }
        a = (unsigned char*)mbi.BaseAddress + mbi.RegionSize;
    }
    return found;
}

static void bike_input_install(void)
{
    if (g_bikeInputSlots >= 0)
    {
        return;
    }
    int n[4] = { 0, 0, 0, 0 };
    HMODULE xi = GetModuleHandleW(L"xinput1_3.dll");
    if (xi != NULL)
    {
        g_bikeXiOrig[0] = (BikeXiFn)(void*)GetProcAddress(xi, MAKEINTRESOURCEA(2));
        g_bikeXiOrig[1] = (BikeXiFn)(void*)GetProcAddress(xi, MAKEINTRESOURCEA(100));
        n[0] = bike_swap_exe_slots((void*)g_bikeXiOrig[0], (void*)&bike_xi_get_state);
        n[1] = bike_swap_exe_slots((void*)g_bikeXiOrig[1], (void*)&bike_xi_get_state_ex);
    }
    HMODULE u32 = GetModuleHandleW(L"user32.dll");
    if (u32 != NULL)
    {
        g_bikeRawOrig = (BikeRawFn)(void*)GetProcAddress(u32, "GetRawInputData");
        g_bikeKbOrig = (BikeKbFn)(void*)GetProcAddress(u32, "GetKeyboardState");
        n[2] = bike_swap_exe_slots((void*)g_bikeRawOrig, (void*)&bike_raw_input);
        n[3] = bike_swap_exe_slots((void*)g_bikeKbOrig, (void*)&bike_kb_state);
    }
    g_bikeInputSlots = n[0] + n[1] + n[2] + n[3];
    char line[220];
    _snprintf_s(line, sizeof(line), _TRUNCATE, "mgsvcs_core: bike recon input: exe slots swapped: XInputGetState %d, ordinal 100 %d, GetRawInputData %d, "
        "GetKeyboardState %d%s", n[0], n[1], n[2], n[3], xi == NULL ? " (xinput1_3.dll not loaded)" : "");
    log_core(line);
}

static void bike_input_summary(const char* when)
{
    char line[260];
    _snprintf_s(line, sizeof(line), _TRUNCATE, "mgsvcs_core: bike recon input %s: XInputGetState calls %ld (ok %ld, last result %lu), GetRawInputData "
        "calls %ld (keyboard events on the bike %ld), GetKeyboardState calls %ld", when, (long)g_bikeXiCalls, (long)g_bikeXiOk,
        (unsigned long)g_bikeXiLast, (long)g_bikeRawCalls, (long)g_bikeRawKeys, (long)g_bikeKbCalls);
    log_core(line);
}

// ---- reports
static void bike_report_positions(const float* w, const float* vel)
{
    char line[300];
    _snprintf_s(line, sizeof(line), _TRUNCATE, "mgsvcs_core: bike recon A: after %.0f m, %d of %d position candidates moved rigidly with the bike "
        "(columns: address, allocation, stride, offset in the bike frame, max err m, lead s)", g_bikeScanMoved, g_bikeAliveP, g_bikeScanNP);
    log_core(line);
    int k = 0, dumped = 0;
    for (int i = 0; i < g_bikeScanNP; ++i)
    {
        const BikeCand& c = g_bikeScanP[i];
        if (c.p == NULL)
        {
            continue;
        }
        float lead = c.leadDen > 0.0f ? c.leadSum / c.leadDen : 0.0f;
        _snprintf_s(line, sizeof(line), _TRUNCATE, "mgsvcs_core: bike recon P%d %p alloc %p s%d (%.2f, %.2f, %.2f) err %.3f lead %+.4f", k, (const void*)c.p,
            bike_alloc_base(c.p), c.stride, c.off[0], c.off[1], c.off[2], c.maxErr, lead);
        log_core(line);
        float d0 = sqrtf(c.off[0] * c.off[0] + c.off[1] * c.off[1] + c.off[2] * c.off[2]);
        float d1 = sqrtf(c.off[0] * c.off[0] + (c.off[1] + 0.6f) * (c.off[1] + 0.6f) + c.off[2] * c.off[2]);
        if (dumped < 24 && (d0 < 0.2f || d1 < 0.2f || lead > 0.01f))
        {
            char tag[16];
            _snprintf_s(tag, sizeof(tag), _TRUNCATE, "P%d", k);
            bike_scan_dump(c, tag, w, vel);
            ++dumped;
        }
        ++k;
    }
    bike_input_summary("after A");
}

// pointers into the physics data (8-byte values up to 4 KB below a target): who owns it; image holders = static anchors
static int bike_ptr_region(const unsigned char* base, size_t bytes, int image, int* hits)
{
    unsigned char* exe = (unsigned char*)GetModuleHandleW(NULL);
    __try
    {
        const unsigned long long* q = (const unsigned long long*)base;
        size_t n = bytes / 8;
        for (size_t i = 0; i < n; ++i)
        {
            unsigned long long v = q[i];
            for (int k = 0; k < g_bikePtrN; ++k)
            {
                unsigned long long t = (unsigned long long)g_bikePtrT[k];
                if (v <= t && t - v < 0x1000 && hits[k] < 48)
                {
                    ++hits[k];
                    char line[220];
                    if (image)
                    {
                        _snprintf_s(line, sizeof(line), _TRUNCATE, "mgsvcs_core: bike recon ptr T%d (%p): holder %p = exe+0x%llx (static) -> target - 0x%llx", k,
                            (const void*)t, (const void*)(q + i), (unsigned long long)((const unsigned char*)(q + i) - exe), t - v);
                    }
                    else
                    {
                        _snprintf_s(line, sizeof(line), _TRUNCATE, "mgsvcs_core: bike recon ptr T%d (%p): holder %p (alloc %p) -> target - 0x%llx", k,
                            (const void*)t, (const void*)(q + i), bike_alloc_base(q + i), t - v);
                    }
                    log_core(line);
                }
            }
        }
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        return 0;
    }
    return 1;
}

static DWORD WINAPI bike_ptr_thread(LPVOID param)
{
    (void)param;
    int hits[4] = { 0, 0, 0, 0 };
    double t0 = water_now();
    unsigned char* exe = (unsigned char*)GetModuleHandleW(NULL);
    unsigned char* a = (unsigned char*)0x10000;
    MEMORY_BASIC_INFORMATION mbi;
    while ((unsigned long long)a < 0x7fffffff0000ull && VirtualQuery(a, &mbi, sizeof(mbi)) == sizeof(mbi))
    {
        unsigned char* next = (unsigned char*)mbi.BaseAddress + mbi.RegionSize;
        DWORD prot = mbi.Protect & 0xff;
        int rw = prot == PAGE_READWRITE || prot == PAGE_EXECUTE_READWRITE || prot == PAGE_WRITECOPY;
        int image = mbi.Type == MEM_IMAGE && mbi.AllocationBase == exe && (rw || prot == PAGE_READONLY);
        if (mbi.State == MEM_COMMIT && (image || (mbi.Type == MEM_PRIVATE && rw)) &&
            (mbi.Protect & (PAGE_GUARD | PAGE_NOCACHE | PAGE_WRITECOMBINE)) == 0 &&
            (void*)g_bikeScanP != mbi.AllocationBase && (void*)g_bikeScanV != mbi.AllocationBase)
        {
            bike_ptr_region((const unsigned char*)mbi.BaseAddress, mbi.RegionSize, image, hits);
        }
        if (next <= a)
        {
            break;
        }
        a = next;
    }
    char line[200];
    _snprintf_s(line, sizeof(line), _TRUNCATE, "mgsvcs_core: bike recon ptr: done in %.1f s, hits per target %d %d %d %d (max 48 each)", water_now() - t0,
        hits[0], hits[1], hits[2], hits[3]);
    log_core(line);
    InterlockedExchange(&g_bikeScanState, 3);
    return 0;
}

static void bike_report_velocity(void)
{
    char line[300];
    _snprintf_s(line, sizeof(line), _TRUNCATE, "mgsvcs_core: bike recon B: after %.0f m and %.0f deg of turning, %d of %d velocity candidates kept "
        "matching (columns: address, allocation, world / bike frame, max err m/s, nearest position survivor in the same allocation)",
        g_bikeScanMoved, g_bikeScanTurned * 57.2958f, g_bikeAliveV, g_bikeScanNV);
    log_core(line);
    int k = 0;
    for (int i = 0; i < g_bikeScanNV && k < 400; ++i)
    {
        const BikeCand& c = g_bikeScanV[i];
        if (c.p == NULL)
        {
            continue;
        }
        const void* ab = bike_alloc_base(c.p);
        long long best = 0x7fffffffffffll;
        int bestJ = -1;
        for (int j = 0; j < g_bikeScanNP; ++j)
        {
            const BikeCand& q = g_bikeScanP[j];
            if (q.p == NULL || bike_alloc_base(q.p) != ab)
            {
                continue;
            }
            long long d = (long long)((const char*)q.p - (const char*)c.p);
            if ((d < 0 ? -d : d) < (best < 0 ? -best : best))
            {
                best = d;
                bestJ = j;
            }
        }
        if (bestJ >= 0)
        {
            const BikeCand& q = g_bikeScanP[bestJ];
            _snprintf_s(line, sizeof(line), _TRUNCATE, "mgsvcs_core: bike recon V%d %p alloc %p %s err %.2f; position %p at %+lld bytes (offset %.2f, %.2f, %.2f "
                "lead %+.4f)", k, (const void*)c.p, ab, c.kind == 1 ? "world" : "bike", c.maxErr, (const void*)q.p, best, q.off[0], q.off[1],
                q.off[2], q.leadDen > 0.0f ? q.leadSum / q.leadDen : 0.0f);
        }
        else
        {
            _snprintf_s(line, sizeof(line), _TRUNCATE, "mgsvcs_core: bike recon V%d %p alloc %p %s err %.2f; no position survivor in that allocation", k,
                (const void*)c.p, ab, c.kind == 1 ? "world" : "bike", c.maxErr);
        }
        log_core(line);
        if (k < 24)
        {
            char tag[16];
            _snprintf_s(tag, sizeof(tag), _TRUNCATE, "V%d", k);
            bike_scan_dump(c, tag, NULL, NULL);
        }
        ++k;
    }
    bike_input_summary("after B");
}

// ---- per frame, from bike_note_draw (lock not held)
static void bike_track_positions(const float* w, const float* vel, float sp)
{
    float vl[3];
    bike_local(w, vel, vl);
    int alive = 0;
    for (int k = 0; k < g_bikeScanNP; ++k)
    {
        BikeCand& c = g_bikeScanP[k];
        float v[3], e[3];
        if (c.p == NULL)
        {
            continue;
        }
        if (!bike_read3(c.p, c.stride, v))
        {
            c.p = NULL;
            continue;
        }
        for (int i = 0; i < 3; ++i)
        {
            e[i] = v[i] - (w[i * 4 + 3] + w[i * 4 + 0] * c.off[0] + w[i * 4 + 1] * c.off[1] + w[i * 4 + 2] * c.off[2]);
        }
        float err = sqrtf(e[0] * e[0] + e[1] * e[1] + e[2] * e[2]);
        // up to 0.1 s of lead / lag (run 2: +0.057 s seen) against the speed change since the scan
        float dv[3] = { vl[0] - c.vl0[0], vl[1] - c.vl0[1], vl[2] - c.vl0[2] };
        float dvl = sqrtf(dv[0] * dv[0] + dv[1] * dv[1] + dv[2] * dv[2]);
        if (err > 0.3f + 0.1f * sp + 0.1f * dvl)
        {
            c.p = NULL;
            continue;
        }
        if (err > c.maxErr)
        {
            c.maxErr = err;
        }
        if (dvl > 2.0f)
        {
            // d = (v - R vl0) in world
            float d[3];
            for (int i = 0; i < 3; ++i)
            {
                d[i] = w[i * 4 + 0] * dv[0] + w[i * 4 + 1] * dv[1] + w[i * 4 + 2] * dv[2];
            }
            c.leadSum += e[0] * d[0] + e[1] * d[1] + e[2] * d[2];
            c.leadDen += d[0] * d[0] + d[1] * d[1] + d[2] * d[2];
            ++c.samples;
        }
        ++alive;
    }
    g_bikeAliveP = alive;
}

static void bike_track_velocity(const float* w, const float* vel, float sp)
{
    float tol = 0.5f + 0.1f * sp;
    float vl[3];
    bike_local(w, vel, vl);
    int alive = 0;
    for (int k = 0; k < g_bikeScanNV; ++k)
    {
        BikeCand& c = g_bikeScanV[k];
        float v[3];
        if (c.p == NULL)
        {
            continue;
        }
        if (!bike_read3(c.p, 1, v))
        {
            c.p = NULL;
            continue;
        }
        const float* r = c.kind == 1 ? vel : vl;
        float err = sqrtf((v[0] - r[0]) * (v[0] - r[0]) + (v[1] - r[1]) * (v[1] - r[1]) + (v[2] - r[2]) * (v[2] - r[2]));
        if (err > tol)
        {
            c.p = NULL;
            continue;
        }
        if (err > c.maxErr)
        {
            c.maxErr = err;
        }
        ++alive;
    }
    g_bikeAliveV = alive;
}

// ---- C: the vehicle's physics block, found by our bike's wheel layout (runs 2 and 4: front physics wheel row at
// (0, -0.18, 0.78) in the bike frame, rear rows +-0.60 / 0.85 and -0.15 / -0.72 right after it, a body point
// (0, 0.71, 0) 0x450 bytes on). Every float in +-4 KB of it is compared each frame with the bike's measured velocity
// (world and bike frame) and turn rate; what keeps matching is the body's velocity / angular velocity.
static const int kBikeCorrN = 2048;   // floats: anchor - 4 KB .. anchor + 4 KB
static const unsigned char* g_bikeAnchor = NULL;
static unsigned short g_bikeCorrW[kBikeCorrN], g_bikeCorrL[kBikeCorrN], g_bikeCorrYp[kBikeCorrN], g_bikeCorrYn[kBikeCorrN];
static unsigned short g_bikeCorrAp[kBikeCorrN], g_bikeCorrAn[kBikeCorrN];
static int g_bikeCorrFramesV = 0, g_bikeCorrFramesY = 0;
static double g_bikeCorrT0 = 0.0;
static float g_bikeCorrBuf[kBikeCorrN];

static int bike_read_block(const void* src, void* dst, size_t n)
{
    __try
    {
        memcpy(dst, src, n);
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        return 0;
    }
    return 1;
}

static int bike_find_anchor(void)
{
    for (int i = 0; i < g_bikeScanNP; ++i)
    {
        const BikeCand& c = g_bikeScanP[i];
        if (c.p != NULL && c.stride == 1 && fabsf(c.off[0]) < 0.06f && fabsf(c.off[1] + 0.18f) < 0.06f && fabsf(c.off[2] - 0.78f) < 0.06f)
        {
            g_bikeAnchor = (const unsigned char*)c.p;
            return 1;
        }
    }
    return 0;
}

static void bike_dump_block(const char* tag, const float* w, const float* vel)
{
    BikeCand c;
    memset(&c, 0, sizeof(c));
    c.p = (const float*)g_bikeAnchor;
    c.stride = 1;
    bike_scan_dump(c, tag, w, vel, 128, 128);
}

static void bike_correlate(const float* w, const float* vel, float sp, float yr)
{
    if (!bike_read_block(g_bikeAnchor - 4096, g_bikeCorrBuf, sizeof(g_bikeCorrBuf)))
    {
        return;
    }
    const float* f = g_bikeCorrBuf;
    float vl[3];
    bike_local(w, vel, vl);
    if (sp > 3.0f)
    {
        float tol = 0.5f + 0.1f * sp;
        ++g_bikeCorrFramesV;
        for (int i = 0; i + 2 < kBikeCorrN; ++i)
        {
            if (fabsf(f[i] - vel[0]) + fabsf(f[i + 1] - vel[1]) + fabsf(f[i + 2] - vel[2]) < tol)
            {
                ++g_bikeCorrW[i];
            }
            if (fabsf(f[i] - vl[0]) + fabsf(f[i + 1] - vl[1]) + fabsf(f[i + 2] - vl[2]) < tol)
            {
                ++g_bikeCorrL[i];
            }
        }
    }
    if (fabsf(yr) > 0.2f)
    {
        float tol = 0.05f + 0.2f * fabsf(yr);
        ++g_bikeCorrFramesY;
        for (int i = 0; i < kBikeCorrN; ++i)
        {
            if (fabsf(f[i] - yr) < tol)
            {
                ++g_bikeCorrYp[i];
            }
            if (fabsf(f[i] + yr) < tol)
            {
                ++g_bikeCorrYn[i];
            }
            if (i + 2 < kBikeCorrN && fabsf(f[i]) < tol && fabsf(f[i + 2]) < tol)   // (0, +-yaw rate, 0): angular velocity
            {
                if (fabsf(f[i + 1] - yr) < tol)
                {
                    ++g_bikeCorrAp[i];
                }
                if (fabsf(f[i + 1] + yr) < tol)
                {
                    ++g_bikeCorrAn[i];
                }
            }
        }
    }
}

static void bike_report_corr(const float* w, const float* vel)
{
    char line[300];
    _snprintf_s(line, sizeof(line), _TRUNCATE, "mgsvcs_core: bike recon C: block at %p, %d moving frames, %d turning frames; offsets from the front "
        "wheel row that matched in over 70%% of them:", (const void*)g_bikeAnchor, g_bikeCorrFramesV, g_bikeCorrFramesY);
    log_core(line);
    struct Kind
    {
        const unsigned short* cnt;
        int frames;
        const char* what;
    } kinds[6] = {
        { g_bikeCorrW, g_bikeCorrFramesV, "velocity (world)" },
        { g_bikeCorrL, g_bikeCorrFramesV, "velocity (bike frame)" },
        { g_bikeCorrYp, g_bikeCorrFramesY, "turn rate (+)" },
        { g_bikeCorrYn, g_bikeCorrFramesY, "turn rate (-)" },
        { g_bikeCorrAp, g_bikeCorrFramesY, "angular velocity (0, +rate, 0)" },
        { g_bikeCorrAn, g_bikeCorrFramesY, "angular velocity (0, -rate, 0)" },
    };
    for (int k = 0; k < 6; ++k)
    {
        int shown = 0;
        for (int i = 0; i < kBikeCorrN && shown < 40; ++i)
        {
            if (kinds[k].frames >= 20 && kinds[k].cnt[i] * 10 > kinds[k].frames * 7)
            {
                _snprintf_s(line, sizeof(line), _TRUNCATE, "mgsvcs_core: bike recon C %s at %+d: %d of %d frames, now %.3f %.3f %.3f", kinds[k].what,
                    (i - 1024) * 4, kinds[k].cnt[i], kinds[k].frames, g_bikeCorrBuf[i], i + 1 < kBikeCorrN ? g_bikeCorrBuf[i + 1] : 0.0f,
                    i + 2 < kBikeCorrN ? g_bikeCorrBuf[i + 2] : 0.0f);
                log_core(line);
                ++shown;
            }
        }
    }
    bike_dump_block("VE", w, vel);
    bike_input_summary("after C");
}

// ---- Q (run 6): find the vehicle's rigid body by its ORIENTATION. Fox's rigid-body records (seen on Snake's ragdoll
// parts in run 4) hold a position (x, y, z, w) followed by a rotation quaternion; the vehicle block found in runs 2-5
// was the wheel raycast request list (rays 1 m down, one set per vehicle on the map), not the body. A float4 that
// is a unit quaternion equal to the bike's drawn orientation (any of 8 conventions) right after a position within
// 3 m of the bike is a candidate; it must keep matching through 60 m and 90 deg of turning. The survivors' records
// are dumped and +-0.25 / +0.75 KB around each is correlated with the measured velocity and turn rate.
struct BikeQCand
{
    const float* q;       // the quaternion; the position is q - 4
    int variant;          // which convention matched (bit 0: conjugate, bit 1: w first, bit 2: negated)
    float maxQ, maxP;     // worst quaternion component error, worst position distance (m)
    float off[3];         // position offset in the bike frame at the scan
};
static const int kBikeQMax = 512;
static BikeQCand* g_bikeQ = NULL;
static int g_bikeQN = 0, g_bikeQAlive = 0;
static float g_bikeQb[4];       // the bike's orientation for the chunk being scanned (x, y, z, w)
static int g_bikeQWin = 0;      // survivors being correlated (<= 4), windows of 256 floats from q - 4 - 64
static const float* g_bikeQWinBase[4];

static void bike_quat(const float* w, float* q)   // rotation part of a row-major 3x4 -> (x, y, z, w)
{
    float r00 = w[0], r01 = w[1], r02 = w[2], r10 = w[4], r11 = w[5], r12 = w[6], r20 = w[8], r21 = w[9], r22 = w[10];
    float tr = r00 + r11 + r22;
    if (tr > 0.0f)
    {
        float k = sqrtf(tr + 1.0f) * 2.0f;
        q[3] = 0.25f * k; q[0] = (r21 - r12) / k; q[1] = (r02 - r20) / k; q[2] = (r10 - r01) / k;
    }
    else if (r00 > r11 && r00 > r22)
    {
        float k = sqrtf(1.0f + r00 - r11 - r22) * 2.0f;
        q[3] = (r21 - r12) / k; q[0] = 0.25f * k; q[1] = (r01 + r10) / k; q[2] = (r02 + r20) / k;
    }
    else if (r11 > r22)
    {
        float k = sqrtf(1.0f + r11 - r00 - r22) * 2.0f;
        q[3] = (r02 - r20) / k; q[0] = (r01 + r10) / k; q[1] = 0.25f * k; q[2] = (r12 + r21) / k;
    }
    else
    {
        float k = sqrtf(1.0f + r22 - r00 - r11) * 2.0f;
        q[3] = (r10 - r01) / k; q[0] = (r02 + r20) / k; q[1] = (r12 + r21) / k; q[2] = 0.25f * k;
    }
}

static float bike_qerr(const float* f, const float* qb, int variant)
{
    float v[4] = { qb[0], qb[1], qb[2], qb[3] };
    if (variant & 1)
    {
        v[0] = -v[0]; v[1] = -v[1]; v[2] = -v[2];
    }
    if (variant & 4)
    {
        v[0] = -v[0]; v[1] = -v[1]; v[2] = -v[2]; v[3] = -v[3];
    }
    float o[4];
    if (variant & 2)
    {
        o[0] = v[3]; o[1] = v[0]; o[2] = v[1]; o[3] = v[2];
    }
    else
    {
        memcpy(o, v, sizeof(o));
    }
    float e = 0.0f;
    for (int i = 0; i < 4; ++i)
    {
        float d = fabsf(f[i] - o[i]);
        e = d > e ? d : e;
    }
    return e;
}

static void bike_q_region(const unsigned char* base, size_t bytes)
{
    const float px = g_bikeScanW[3], py = g_bikeScanW[7], pz = g_bikeScanW[11];
    const float ptol = 3.0f + 0.1f * g_bikeScanSpeed;
    __try
    {
        const float* f = (const float*)base;
        size_t n = bytes / 4;
        for (size_t i = 4; i + 4 <= n; i += 4)   // 16-byte records
        {
            const float* q = f + i;
            float len = q[0] * q[0] + q[1] * q[1] + q[2] * q[2] + q[3] * q[3];
            if (!(fabsf(len - 1.0f) < 0.01f))
            {
                continue;
            }
            const float* pp = q - 4;
            if (!(fabsf(pp[0] - px) < ptol && fabsf(pp[1] - py) < ptol && fabsf(pp[2] - pz) < ptol))
            {
                continue;
            }
            for (int v = 0; v < 8; ++v)
            {
                if (bike_qerr(q, g_bikeQb, v) < 0.06f)
                {
                    if (g_bikeQN < kBikeQMax)
                    {
                        BikeQCand& c = g_bikeQ[g_bikeQN++];
                        memset(&c, 0, sizeof(c));
                        c.q = q;
                        c.variant = v;
                        float d[3] = { pp[0] - px, pp[1] - py, pp[2] - pz };
                        for (int k = 0; k < 3; ++k)
                        {
                            c.off[k] = g_bikeScanW[0 * 4 + k] * d[0] + g_bikeScanW[1 * 4 + k] * d[1] + g_bikeScanW[2 * 4 + k] * d[2];
                        }
                    }
                    else
                    {
                        g_bikeScanOverflow = 1;
                    }
                    break;
                }
            }
        }
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
    }
}

static DWORD WINAPI bike_q_thread(LPVOID param)
{
    (void)param;
    double t0 = water_now();
    unsigned long long bytes = 0;
    unsigned char* a = (unsigned char*)0x10000;
    MEMORY_BASIC_INFORMATION mbi;
    while ((unsigned long long)a < 0x7fffffff0000ull && VirtualQuery(a, &mbi, sizeof(mbi)) == sizeof(mbi))
    {
        unsigned char* next = (unsigned char*)mbi.BaseAddress + mbi.RegionSize;
        DWORD prot = mbi.Protect & 0xff;
        if (mbi.State == MEM_COMMIT && mbi.Type == MEM_PRIVATE && (prot == PAGE_READWRITE || prot == PAGE_EXECUTE_READWRITE) &&
            (mbi.Protect & (PAGE_GUARD | PAGE_NOCACHE | PAGE_WRITECOMBINE)) == 0 && (void*)g_bikeQ != mbi.AllocationBase)
        {
            for (size_t off = 0; off < mbi.RegionSize; off += 0x400000)
            {
                size_t len = mbi.RegionSize - off < 0x400000 ? mbi.RegionSize - off : 0x400000;
                AcquireSRWLockShared(&g_bikeLock);
                memcpy(g_bikeScanW, g_bike.world, sizeof(g_bikeScanW));
                g_bikeScanSpeed = sqrtf(g_bike.vel[0] * g_bike.vel[0] + g_bike.vel[1] * g_bike.vel[1] + g_bike.vel[2] * g_bike.vel[2]);
                ReleaseSRWLockShared(&g_bikeLock);
                bike_quat(g_bikeScanW, g_bikeQb);
                bike_q_region((const unsigned char*)mbi.BaseAddress + off, len);
            }
            bytes += mbi.RegionSize;
        }
        if (next <= a)
        {
            break;
        }
        a = next;
    }
    g_bikeQAlive = g_bikeQN;
    char line[260];
    _snprintf_s(line, sizeof(line), _TRUNCATE, "mgsvcs_core: bike recon Q: scanned %.0f MB in %.1f s, %d records with the bike's orientation within 3 m%s",
        bytes / 1048576.0, water_now() - t0, g_bikeQN, g_bikeScanOverflow ? " (LIST FULL)" : "");
    log_core(line);
    g_bikeScanMoved = 0.0f;
    g_bikeScanTurned = 0.0f;
    g_bikeScanLastT = 0.0;
    InterlockedExchange(&g_bikeScanState, 11);
    return 0;
}

static void bike_q_start(void)
{
    if (g_bikeQ == NULL)
    {
        g_bikeQ = (BikeQCand*)VirtualAlloc(NULL, sizeof(BikeQCand) * kBikeQMax, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
        if (g_bikeQ == NULL)
        {
            return;
        }
    }
    g_bikeQN = g_bikeQAlive = 0;
    g_bikeScanOverflow = 0;
    InterlockedExchange(&g_bikeScanState, 10);
    bike_input_install();
    HANDLE th = CreateThread(NULL, 0, bike_q_thread, NULL, 0, NULL);
    if (th == NULL)
    {
        InterlockedExchange(&g_bikeScanState, 0);
        return;
    }
    SetThreadPriority(th, THREAD_PRIORITY_BELOW_NORMAL);
    CloseHandle(th);
}

static void bike_q_track(const float* w, float sp)
{
    float qb[4];
    bike_quat(w, qb);
    int alive = 0;
    for (int k = 0; k < g_bikeQN; ++k)
    {
        BikeQCand& c = g_bikeQ[k];
        float buf[8];
        if (c.q == NULL)
        {
            continue;
        }
        if (!bike_read_block(c.q - 4, buf, sizeof(buf)))
        {
            c.q = NULL;
            continue;
        }
        float eq = bike_qerr(buf + 4, qb, c.variant);
        float d[3] = { buf[0] - w[3], buf[1] - w[7], buf[2] - w[11] };
        float ep = sqrtf(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
        if (eq > 0.12f || ep > 3.0f + 0.15f * sp)
        {
            c.q = NULL;
            continue;
        }
        c.maxQ = eq > c.maxQ ? eq : c.maxQ;
        c.maxP = ep > c.maxP ? ep : c.maxP;
        ++alive;
    }
    g_bikeQAlive = alive;
}

static void bike_q_report(const float* w, const float* vel)
{
    char line[300];
    _snprintf_s(line, sizeof(line), _TRUNCATE, "mgsvcs_core: bike recon Q: after %.0f m and %.0f deg of turning, %d of %d records kept the bike's orientation",
        g_bikeScanMoved, g_bikeScanTurned * 57.2958f, g_bikeQAlive, g_bikeQN);
    log_core(line);
    g_bikeQWin = 0;
    int shown = 0;
    for (int k = 0; k < g_bikeQN && shown < 12; ++k)
    {
        const BikeQCand& c = g_bikeQ[k];
        if (c.q == NULL)
        {
            continue;
        }
        _snprintf_s(line, sizeof(line), _TRUNCATE, "mgsvcs_core: bike recon Q%d position %p (alloc %p) offset (%.2f, %.2f, %.2f) convention %d, worst quat err %.3f, "
            "worst position %.2f m", shown, (const void*)(c.q - 4), bike_alloc_base(c.q), c.off[0], c.off[1], c.off[2], c.variant, c.maxQ, c.maxP);
        log_core(line);
        BikeCand d;
        memset(&d, 0, sizeof(d));
        d.p = c.q - 4;
        d.stride = 1;
        char tag[16];
        _snprintf_s(tag, sizeof(tag), _TRUNCATE, "Q%d", shown);
        bike_scan_dump(d, tag, w, vel, 8, 24);
        if (g_bikeQWin < 4)
        {
            g_bikeQWinBase[g_bikeQWin++] = c.q - 4 - 64;
        }
        ++shown;
    }
}

// correlation over the survivors' windows (reuses the C counters: window k = floats k * 256 .. k * 256 + 255)
static void bike_q_correlate(const float* w, const float* vel, float sp, float yr)
{
    for (int k = 0; k < g_bikeQWin; ++k)
    {
        if (!bike_read_block(g_bikeQWinBase[k], g_bikeCorrBuf + k * 256, 256 * sizeof(float)))
        {
            memset(g_bikeCorrBuf + k * 256, 0, 256 * sizeof(float));
        }
    }
    const float* f = g_bikeCorrBuf;
    int n = g_bikeQWin * 256;
    float vl[3];
    bike_local(w, vel, vl);
    if (sp > 3.0f)
    {
        float tol = 0.5f + 0.1f * sp;
        ++g_bikeCorrFramesV;
        for (int i = 0; i + 2 < n; ++i)
        {
            if (fabsf(f[i] - vel[0]) + fabsf(f[i + 1] - vel[1]) + fabsf(f[i + 2] - vel[2]) < tol)
            {
                ++g_bikeCorrW[i];
            }
            if (fabsf(f[i] - vl[0]) + fabsf(f[i + 1] - vl[1]) + fabsf(f[i + 2] - vl[2]) < tol)
            {
                ++g_bikeCorrL[i];
            }
        }
    }
    if (fabsf(yr) > 0.2f)
    {
        float tol = 0.05f + 0.2f * fabsf(yr);
        ++g_bikeCorrFramesY;
        for (int i = 0; i < n; ++i)
        {
            if (fabsf(f[i] - yr) < tol)
            {
                ++g_bikeCorrYp[i];
            }
            if (fabsf(f[i] + yr) < tol)
            {
                ++g_bikeCorrYn[i];
            }
            if (i + 2 < n && fabsf(f[i]) < tol && fabsf(f[i + 2]) < tol)
            {
                if (fabsf(f[i + 1] - yr) < tol)
                {
                    ++g_bikeCorrAp[i];
                }
                if (fabsf(f[i + 1] + yr) < tol)
                {
                    ++g_bikeCorrAn[i];
                }
            }
        }
    }
}

static void bike_q_report_corr(const float* w, const float* vel)
{
    char line[300];
    _snprintf_s(line, sizeof(line), _TRUNCATE, "mgsvcs_core: bike recon QC: %d moving frames, %d turning frames; byte offsets from each record's position "
        "that matched in over 70%% of them:", g_bikeCorrFramesV, g_bikeCorrFramesY);
    log_core(line);
    const unsigned short* cnt[6] = { g_bikeCorrW, g_bikeCorrL, g_bikeCorrYp, g_bikeCorrYn, g_bikeCorrAp, g_bikeCorrAn };
    const int frames[6] = { g_bikeCorrFramesV, g_bikeCorrFramesV, g_bikeCorrFramesY, g_bikeCorrFramesY, g_bikeCorrFramesY, g_bikeCorrFramesY };
    const char* what[6] = { "velocity (world)", "velocity (bike frame)", "turn rate (+)", "turn rate (-)", "angular velocity (0, +rate, 0)",
        "angular velocity (0, -rate, 0)" };
    for (int k = 0; k < 6; ++k)
    {
        int shown = 0;
        for (int i = 0; i < g_bikeQWin * 256 && shown < 40; ++i)
        {
            if (frames[k] >= 20 && cnt[k][i] * 10 > frames[k] * 7)
            {
                _snprintf_s(line, sizeof(line), _TRUNCATE, "mgsvcs_core: bike recon QC Q%d %s at %+d: %d of %d frames, now %.3f %.3f %.3f", i / 256, what[k],
                    (i % 256 - 16) * 4, cnt[k][i], frames[k], g_bikeCorrBuf[i], i + 1 < 1024 ? g_bikeCorrBuf[i + 1] : 0.0f,
                    i + 2 < 1024 ? g_bikeCorrBuf[i + 2] : 0.0f);
                log_core(line);
                ++shown;
            }
        }
    }
    for (int k = 0; k < g_bikeQWin; ++k)   // the records again, to compare with the first dump
    {
        BikeCand d;
        memset(&d, 0, sizeof(d));
        d.p = g_bikeQWinBase[k] + 16;
        d.stride = 1;
        char tag[16];
        _snprintf_s(tag, sizeof(tag), _TRUNCATE, "QE%d", k);
        bike_scan_dump(d, tag, w, vel, 8, 24);
    }
    bike_input_summary("after Q");
}

static void bike_scan_start(void);

static void bike_scan_track(const float* w, const float* vel, float yawRate)
{
    if (g_bikeRecon && !g_bikeReconStarted && vel[0] * vel[0] + vel[2] * vel[2] > 4.0f)   // ridden, not parked
    {
        g_bikeReconStarted = 1;
        log_core("mgsvcs_core: bike recon: started by itself ([bike] recon = 1), orientation search (Q)");
        bike_q_start();
        return;
    }
    LONG st = g_bikeScanState;
    if ((st != 2 && st != 3 && st != 5 && st != 8 && st != 11 && st != 12) || InterlockedCompareExchange(&g_bikeScanBusy, 1, 0) != 0)
    {
        return;
    }
    double now = water_now();
    float dt = g_bikeScanLastT > 0.0 ? (float)(now - g_bikeScanLastT) : 0.0f;
    if (dt > 0.5f)
    {
        dt = 0.0f;
    }
    if (g_bikeScanLastT <= 0.0)
    {
        g_bikeScanLast[0] = w[3];
        g_bikeScanLast[1] = w[7];
        g_bikeScanLast[2] = w[11];
    }
    g_bikeScanLastT = now;
    float sp = sqrtf(vel[0] * vel[0] + vel[1] * vel[1] + vel[2] * vel[2]);
    float step[3] = { w[3] - g_bikeScanLast[0], w[7] - g_bikeScanLast[1], w[11] - g_bikeScanLast[2] };
    g_bikeScanMoved += sqrtf(step[0] * step[0] + step[1] * step[1] + step[2] * step[2]);
    g_bikeScanTurned += fabsf(yawRate) * dt;
    g_bikeScanLast[0] = w[3];
    g_bikeScanLast[1] = w[7];
    g_bikeScanLast[2] = w[11];
    if (st == 2)
    {
        bike_track_positions(w, vel, sp);
        if (g_bikeScanMoved >= 40.0f || g_bikeAliveP == 0)
        {
            bike_report_positions(w, vel);
            // run 4: the pointer search and the global velocity scan (states 7, 3-5) found nothing useful; go straight
            // to the vehicle block
            if (bike_find_anchor())
            {
                log_core("mgsvcs_core: bike recon C: vehicle physics block found by the wheel layout; 8 KB at the start:");
                bike_dump_block("VB", w, vel);
                memset(g_bikeCorrW, 0, sizeof(g_bikeCorrW));
                memset(g_bikeCorrL, 0, sizeof(g_bikeCorrL));
                memset(g_bikeCorrYp, 0, sizeof(g_bikeCorrYp));
                memset(g_bikeCorrYn, 0, sizeof(g_bikeCorrYn));
                memset(g_bikeCorrAp, 0, sizeof(g_bikeCorrAp));
                memset(g_bikeCorrAn, 0, sizeof(g_bikeCorrAn));
                g_bikeCorrFramesV = g_bikeCorrFramesY = 0;
                g_bikeCorrT0 = now;
                InterlockedExchange(&g_bikeScanState, 8);
            }
            else
            {
                log_core("mgsvcs_core: bike recon C: no position survivor at the front wheel row (0, -0.18, 0.78): block not found");
                InterlockedExchange(&g_bikeScanState, 6);
            }
        }
    }
    else if (st == 11)
    {
        bike_q_track(w, sp);
        if ((g_bikeScanMoved >= 60.0f && g_bikeScanTurned >= 1.5708f) || g_bikeQAlive == 0)
        {
            bike_q_report(w, vel);
            if (g_bikeQWin > 0)
            {
                memset(g_bikeCorrW, 0, sizeof(g_bikeCorrW));
                memset(g_bikeCorrL, 0, sizeof(g_bikeCorrL));
                memset(g_bikeCorrYp, 0, sizeof(g_bikeCorrYp));
                memset(g_bikeCorrYn, 0, sizeof(g_bikeCorrYn));
                memset(g_bikeCorrAp, 0, sizeof(g_bikeCorrAp));
                memset(g_bikeCorrAn, 0, sizeof(g_bikeCorrAn));
                g_bikeCorrFramesV = g_bikeCorrFramesY = 0;
                g_bikeCorrT0 = now;
                InterlockedExchange(&g_bikeScanState, 12);
            }
            else
            {
                InterlockedExchange(&g_bikeScanState, 6);
            }
        }
    }
    else if (st == 12)
    {
        bike_q_correlate(w, vel, sp, yawRate);
        if (g_bikeCorrFramesV >= 1200 || now - g_bikeCorrT0 > 150.0)
        {
            bike_q_report_corr(w, vel);
            InterlockedExchange(&g_bikeScanState, 6);
        }
    }
    else if (st == 8)
    {
        bike_correlate(w, vel, sp, yawRate);
        if (g_bikeCorrFramesV >= 1500 || now - g_bikeCorrT0 > 150.0)
        {
            bike_report_corr(w, vel);
            InterlockedExchange(&g_bikeScanState, 6);
        }
    }
    else if (st == 3)
    {
        bike_track_positions(w, vel, sp);   // keep weeding the positions while waiting
        // run 2: 0.05 rad/s for 1 s never held when steering with keys
        g_bikeScanSteady = (sp > 5.0f && fabsf(yawRate) < 0.15f) ? g_bikeScanSteady + dt : 0.0f;
        if (g_bikeScanSteady > 0.5f)
        {
            memcpy(g_bikeScanVel, vel, 3 * sizeof(float));
            bike_local(w, vel, g_bikeScanVel + 3);
            g_bikeScanTol = 0.3f + 0.05f * sp;
            g_bikeScanNV = 0;
            g_bikeScanOverflow = 0;
            InterlockedExchange(&g_bikeScanState, 4);
            HANDLE th = CreateThread(NULL, 0, bike_scan_thread, (LPVOID)1, 0, NULL);
            if (th == NULL)
            {
                InterlockedExchange(&g_bikeScanState, 3);
            }
            else
            {
                SetThreadPriority(th, THREAD_PRIORITY_BELOW_NORMAL);
                CloseHandle(th);
            }
        }
    }
    else
    {
        bike_track_positions(w, vel, sp);
        bike_track_velocity(w, vel, sp);
        if ((g_bikeScanMoved >= 150.0f && g_bikeScanTurned >= 1.5708f) || g_bikeAliveV == 0)
        {
            bike_report_velocity();
            InterlockedExchange(&g_bikeScanState, 6);
        }
    }
    InterlockedExchange(&g_bikeScanBusy, 0);
}

static void bike_scan_start(void)
{
    if (g_bikeScanState == 1 || g_bikeScanState == 4)
    {
        return;
    }
    if (g_bikeScanP == NULL)
    {
        g_bikeScanP = (BikeCand*)VirtualAlloc(NULL, sizeof(BikeCand) * kBikeScanMax, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
        g_bikeScanV = (BikeCand*)VirtualAlloc(NULL, sizeof(BikeCand) * kBikeScanMax, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
        if (g_bikeScanP == NULL || g_bikeScanV == NULL)
        {
            return;
        }
    }
    AcquireSRWLockShared(&g_bikeLock);
    memcpy(g_bikeScanW, g_bike.world, sizeof(g_bikeScanW));
    ReleaseSRWLockShared(&g_bikeLock);
    g_bikeScanNP = g_bikeScanNV = g_bikeAliveP = g_bikeAliveV = 0;
    g_bikeScanOverflow = 0;
    g_bikeScanTol = 1.0f;
    InterlockedExchange(&g_bikeScanState, 1);
    bike_input_install();
    bike_input_summary("at start");
    HANDLE th = CreateThread(NULL, 0, bike_scan_thread, NULL, 0, NULL);
    if (th == NULL)
    {
        InterlockedExchange(&g_bikeScanState, 0);
        return;
    }
    SetThreadPriority(th, THREAD_PRIORITY_BELOW_NORMAL);
    CloseHandle(th);
}

static void bike_recon_menu(int valid, float sp)
{
    ImGui::Separator();
    ImGui::TextDisabled("Recon (read-only): find the vehicle's physics in memory");
    LONG st = g_bikeScanState;
    switch (st)
    {
    case 1:
        ImGui::Text("Step 1: scanning memory... (keep riding)");
        break;
    case 2:
        ImGui::Text("Step 2: sorting positions: %.0f / 40 m, %d of %d left", g_bikeScanMoved, g_bikeAliveP, g_bikeScanNP);
        break;
    case 3:
        ImGui::Text("Step 3: waiting for half a second of fairly straight riding over 20 km/h.");
        break;
    case 10:
        ImGui::Text("Step 1: searching memory for the bike's orientation... (keep riding)");
        break;
    case 11:
        ImGui::Text("Step 2: sorting: %.0f / 60 m, turned %.0f / 90 deg, %d of %d left", g_bikeScanMoved, g_bikeScanTurned * 57.2958f,
            g_bikeQAlive, g_bikeQN);
        break;
    case 12:
        ImGui::Text("Step 3: watching the bike's physics record: %d / 1200 moving frames", g_bikeCorrFramesV);
        break;
    case 8:
        ImGui::Text("Step 3: watching the vehicle's physics block: %d / 1500 moving frames", g_bikeCorrFramesV);
        break;
    case 7:
        ImGui::Text("Step 2b: searching what owns the physics data... (keep riding)");
        break;
    case 4:
        ImGui::Text("Step 4: scanning for the speed... (keep riding)");
        break;
    case 5:
        ImGui::Text("Step 5: sorting speeds: %.0f / 150 m, turned %.0f / 90 deg, %d of %d left",
            g_bikeScanMoved, g_bikeScanTurned * 57.2958f, g_bikeAliveV, g_bikeScanNV);
        break;
    default:
        if (st == 6)
        {
            ImGui::Text("Done (written to the log).");
        }

        if (!valid)
        {
            ImGui::TextDisabled("Starts by itself with [bike] recon = 1 once the bike is ridden.");
        }
        else if (ImGui::Button(st == 6 ? "Scan again##bikescan" : "Start scan##bikescan"))
        {
            bike_scan_start();
        }
        break;
    }
    if (g_bikeInputSlots >= 0)
    {
        ImGui::TextDisabled("input: XInput %ld calls (%ld ok), raw input %ld (keys on the bike %ld), keyboard state %ld",
            (long)g_bikeXiCalls, (long)g_bikeXiOk, (long)g_bikeRawCalls, (long)g_bikeRawKeys, (long)g_bikeKbCalls);
    }
}

// ---- R2: the bike's physics body (analysis/motorcycle_recon.md "R1 run 6"). Fox rigid-body record, byte offsets
// from P: +0 position, +16 quaternion, +32 / +48 linear / angular velocity; +176 / +208 position + quaternion again,
// +272 / +288 and +304 / +320 linear / angular velocity again; +384 centre of mass; +496 mass, +500 1 / mass.
// Which velocity copy the solver integrates is not known yet, so every change is applied as the same delta to all
// three (the push test logs all three for a few frames to tell). Found each session by a background scan: mass
// 350 followed by 1 / 350, then checked against the drawn bike (position within 5 m, same orientation).
static float* g_bikeBody = NULL;
static volatile LONG g_bikeFindState = 0;   // 0 not found, 1 searching
static double g_bikeFindNext = 0.0;
static int g_bikeBodyBad = 0, g_bikeFindCount = 0;
static int g_bikePushLog = 0, g_bikePushPrev = 0;
static double g_bikeTipT0 = -100.0, g_bikeTipLogT = 0.0;   // tip-over test (Shift + push key)
static double g_bikeBodyT = 0.0;
static volatile LONG g_bikeBodyBusy = 0;
static float g_bikeOmegaMax = 0.0f, g_bikeSideRemoved = 0.0f;   // last frame, for the menu
static float g_bikeLastClampW = 0.0f, g_bikeClampLeak = 0.0f;    // turn-rate clamp: last value written, leak estimate
// steering assist state: the turn rate it follows, the game's push between frames, the last value written
static float g_bikeAssistWant = 0.0f, g_bikeAssistPush = 0.0f, g_bikeAssistLastW = 0.0f, g_bikeKeySteer = 0.0f, g_bikeSteerIn = 0.0f;
static int g_bikeAssistHave = 0;
// the physics turn rate (body angular velocity Y) vs the turn rate measured from the drawn heading: their sign
// relation is checked on real turns before the assist steers (wrong-way steering would be dangerous)
static float g_bikeSignCorr = 0.0f;
static int g_bikeSignN = 0, g_bikeOmSign = 0;   // 0 = not known yet
static int g_bikeLastClampValid = 0;
static const int kBikeVelCopies[3] = { 8, 68, 76 };   // float index of each linear velocity copy (angular = +4)

static int bike_body_check(const float* P, const float* w, float* outPos)
{
    float b[8];
    if (!bike_read_block(P, b, sizeof(b)))
    {
        return 0;
    }
    float qb[4];
    bike_quat(w, qb);
    float d[3] = { b[0] - w[3], b[1] - w[7], b[2] - w[11] };
    if (outPos != NULL)
    {
        memcpy(outPos, b, 3 * sizeof(float));
    }
    // q and -q are the same rotation (first in-game test: found, then lost / not found for minutes with one sign)
    float eq = bike_qerr(b + 4, qb, 0), en = bike_qerr(b + 4, qb, 4);
    return d[0] * d[0] + d[1] * d[1] + d[2] * d[2] < 25.0f && (eq < en ? eq : en) < 0.15f;
}

// once found, the record stays valid while it still carries the bike's mass signature and sits near the bike
static int bike_body_still(const float* P, const float* w)
{
    float b[3], m[2];
    if (!bike_read_block(P, b, sizeof(b)) || !bike_read_block(P + 124, m, sizeof(m)))
    {
        return 0;
    }
    float d[3] = { b[0] - w[3], b[1] - w[7], b[2] - w[11] };
    // the mass signature AND this bike's place + orientation (either quaternion sign): a parked bike of the same type
    // within 10 m used to pass (review 2026-10-15)
    return m[0] == 350.0f && fabsf(m[1] - 1.0f / 350.0f) < 1e-6f && d[0] * d[0] + d[1] * d[1] + d[2] * d[2] < 100.0f &&
        bike_body_check(P, w, NULL);
}

static DWORD WINAPI bike_find_thread(LPVOID param)
{
    (void)param;
    double t0 = water_now();
    const float mass = 350.0f, inv = 1.0f / 350.0f;
    unsigned massBits;
    memcpy(&massBits, &mass, 4);
    float* found = NULL;
    int hits = 0;
    unsigned char* a = (unsigned char*)0x10000;
    MEMORY_BASIC_INFORMATION mbi;
    while ((unsigned long long)a < 0x7fffffff0000ull && VirtualQuery(a, &mbi, sizeof(mbi)) == sizeof(mbi))
    {
        unsigned char* next = (unsigned char*)mbi.BaseAddress + mbi.RegionSize;
        DWORD prot = mbi.Protect & 0xff;
        if (mbi.State == MEM_COMMIT && mbi.Type == MEM_PRIVATE && (prot == PAGE_READWRITE || prot == PAGE_EXECUTE_READWRITE) &&
            (mbi.Protect & (PAGE_GUARD | PAGE_NOCACHE | PAGE_WRITECOMBINE)) == 0)
        {
            const unsigned* u = (const unsigned*)mbi.BaseAddress;
            size_t n = mbi.RegionSize / 4;
            __try
            {
                for (size_t i = 124; i + 2 < n; i += 4)   // records are 16-byte aligned; mass at P+496 = float 124
                {
                    if (u[i] != massBits)
                    {
                        continue;
                    }
                    float fi;
                    memcpy(&fi, &u[i + 1], 4);
                    if (fabsf(fi - inv) > 1e-6f)
                    {
                        continue;
                    }
                    float* P = (float*)(u + i - 124);
                    float w[12];
                    AcquireSRWLockShared(&g_bikeLock);
                    memcpy(w, g_bike.world, sizeof(w));
                    ReleaseSRWLockShared(&g_bikeLock);
                    ++hits;
                    if (bike_body_check(P, w, NULL))
                    {
                        found = P;
                    }
                }
            }
            __except (EXCEPTION_EXECUTE_HANDLER)
            {
            }
        }
        if (next <= a)
        {
            break;
        }
        a = next;
    }
    char line[220];
    ++g_bikeFindCount;
    if (found != NULL)
    {
        g_bikeBody = found;
        g_bikeBodyBad = 0;
        _snprintf_s(line, sizeof(line), _TRUNCATE, "mgsvcs_core: bike body found at %p in %.1f s (%d records with mass 350; centre of mass %.4f %.4f %.4f)",
            (void*)found, water_now() - t0, hits, found[96], found[97], found[98]);
    }
    else
    {
        g_bikeFindNext = water_now() + 10.0;
        _snprintf_s(line, sizeof(line), _TRUNCATE, "mgsvcs_core: bike body not found (%d records with mass 350, none at the drawn bike); retry in 10 s", hits);
    }
    log_core(line);
    InterlockedExchange(&g_bikeFindState, 0);
    return 0;
}

// brake input without hooks: keyboard S, or the gamepad's left trigger (xinput1_3 ordinal 2, called directly)
typedef DWORD(WINAPI* BikeXiPoll)(DWORD, void*);
static BikeXiPoll g_bikeXiPoll = NULL;
static int g_bikeXiPollTried = 0;

static float bike_brake_input(void)
{
    float b = (GetAsyncKeyState('S') & 0x8000) ? 1.0f : 0.0f;
    if (!g_bikeXiPollTried)
    {
        g_bikeXiPollTried = 1;
        HMODULE xi = GetModuleHandleW(L"xinput1_3.dll");
        if (xi != NULL)
        {
            g_bikeXiPoll = (BikeXiPoll)(void*)GetProcAddress(xi, MAKEINTRESOURCEA(2));
        }
    }
    if (g_bikeXiPoll != NULL)
    {
        unsigned char st[16] = {};   // XINPUT_STATE: packet, buttons, left trigger at byte 6
        if (g_bikeXiPoll(0, st) == 0)
        {
            float lt = st[6] / 255.0f;
            b = lt > b ? lt : b;
        }
    }
    return b;
}

static double g_bikeHandLogT = -100.0;

// throttle: W or the right trigger (XINPUT_STATE byte 7)
static float bike_throttle_input(void)
{
    float t = (GetAsyncKeyState('W') & 0x8000) ? 1.0f : 0.0f;
    if (g_bikeXiPoll != NULL)
    {
        unsigned char st[16] = {};
        if (g_bikeXiPoll(0, st) == 0)
        {
            float rt = st[7] / 255.0f;
            t = rt > t ? rt : t;
        }
    }
    return t;
}

// steering input, + = left: the gamepad's left stick (right = negative), else A / D ramped at 4 / s (the game ramps its
// own steering on keys too)
static float bike_steer_input(float dt)
{
    float stick = 0.0f;
    if (g_bikeXiPoll != NULL)
    {
        unsigned char st[16] = {};   // XINPUT_STATE: packet 4, buttons 2, triggers 2, then sThumbLX
        if (g_bikeXiPoll(0, st) == 0)
        {
            short lx;
            memcpy(&lx, st + 8, 2);
            float x = lx / 32767.0f;
            const float dz = 0.24f;
            stick = fabsf(x) < dz ? 0.0f : (x - (x > 0 ? dz : -dz)) / (1.0f - dz);
            stick = -(stick > 1.0f ? 1.0f : (stick < -1.0f ? -1.0f : stick));
        }
    }
    float kb = ((GetAsyncKeyState('A') & 0x8000) ? 1.0f : 0.0f) - ((GetAsyncKeyState('D') & 0x8000) ? 1.0f : 0.0f);
    float stp = 4.0f * dt;
    g_bikeKeySteer += kb - g_bikeKeySteer > stp ? stp : (kb - g_bikeKeySteer < -stp ? -stp : kb - g_bikeKeySteer);
    return stick != 0.0f ? stick : g_bikeKeySteer;
}

static void bike_body_log(const char* when)
{
    char line[300];
    float c[24];
    if (g_bikeBody == NULL || !bike_read_block(g_bikeBody + 8, c, 8 * sizeof(float)) ||
        !bike_read_block(g_bikeBody + 68, c + 8, 16 * sizeof(float)))
    {
        return;
    }
    _snprintf_s(line, sizeof(line), _TRUNCATE, "mgsvcs_core: bike push test %s: v@32 (%.2f %.2f %.2f) v@272 (%.2f %.2f %.2f) v@304 (%.2f %.2f %.2f) "
        "w@48 (%.2f %.2f %.2f) w@288 (%.2f %.2f %.2f)", when, c[0], c[1], c[2], c[8], c[9], c[10], c[16], c[17], c[18], c[4], c[5], c[6],
        c[12], c[13], c[14]);
    log_core(line);
}

// add dv / dw (world) to every velocity copy
static void bike_body_add(const float* dv, const float* dw)
{
    for (int k = 0; k < 3; ++k)
    {
        float v[8];
        float* q = g_bikeBody + kBikeVelCopies[k];
        if (!bike_read_block(q, v, sizeof(v)))
        {
            return;
        }
        for (int i = 0; i < 3; ++i)
        {
            v[i] += dv[i];
            v[4 + i] += dw[i];
        }
        __try
        {
            memcpy(q, v, 3 * sizeof(float));
            memcpy(q + 4, v + 4, 3 * sizeof(float));
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
            return;
        }
    }
}

// once per frame from bike_note_draw (lock not held)
static void bike_body_frame(const float* w)
{
    if (InterlockedCompareExchange(&g_bikeBodyBusy, 1, 0) != 0)
    {
        return;
    }
    double now = water_now();
    float dt = g_bikeBodyT > 0.0 ? (float)(now - g_bikeBodyT) : 0.0f;
    g_bikeBodyT = now;
    if (dt > 0.1f)
    {
        dt = 0.0f;
    }
    if (g_bikeBody == NULL)
    {
        if (g_bikeFindState == 0 && now >= g_bikeFindNext)
        {
            InterlockedExchange(&g_bikeFindState, 1);
            HANDLE th = CreateThread(NULL, 0, bike_find_thread, NULL, 0, NULL);
            if (th == NULL)
            {
                InterlockedExchange(&g_bikeFindState, 0);
            }
            else
            {
                SetThreadPriority(th, THREAD_PRIORITY_BELOW_NORMAL);
                CloseHandle(th);
            }
        }
        InterlockedExchange(&g_bikeBodyBusy, 0);
        return;
    }
    if (!bike_body_still(g_bikeBody, w))
    {
        if (++g_bikeBodyBad > 30)   // the vehicle despawned / the record moved: search again
        {
            log_core("mgsvcs_core: bike body lost (no longer at the drawn bike); searching again");
            g_bikeBody = NULL;
            g_bikeFindNext = now + 5.0;
        }
        InterlockedExchange(&g_bikeBodyBusy, 0);
        return;
    }
    g_bikeBodyBad = 0;
    const float fwd[3] = { w[2], w[6], w[10] }, side[3] = { w[0], w[4], w[8] }, up[3] = { w[1], w[5], w[9] };

    // frozen vehicle (2026-10-17, human: at ~100 km/h "the bike and player stop completely, like frozen"; the log then
    // showed the speed falling only by the plugin's own braking = nothing simulated the body any more). Every 0.5 s: did
    // the body's position follow its velocity? If not, log it once and leave the body alone until it moves again
    {
        float pos[4], vel[4];
        if (bike_read_block(g_bikeBody, pos, sizeof(pos)) && bike_read_block(g_bikeBody + 68, vel, sizeof(vel)))
        {
            float sp = sqrtf(vel[0] * vel[0] + vel[1] * vel[1] + vel[2] * vel[2]);
            if (g_bikeFrozenT0 < 0.0 || now - g_bikeFrozenT0 > 2.0)
            {
                g_bikeFrozenT0 = now;   // (re)start a window
                memcpy(g_bikeFrozenPos, pos, sizeof(g_bikeFrozenPos));
                g_bikeFrozenSpeed = 0.0f;
                g_bikeFrozenN = 0;
            }
            g_bikeFrozenSpeed += sp;
            ++g_bikeFrozenN;
            double span = now - g_bikeFrozenT0;
            if (span >= 0.5)
            {
                float dx = pos[0] - g_bikeFrozenPos[0], dy = pos[1] - g_bikeFrozenPos[1], dz = pos[2] - g_bikeFrozenPos[2];
                float moved = sqrtf(dx * dx + dy * dy + dz * dz);
                float vmean = g_bikeFrozenSpeed / (float)(g_bikeFrozenN > 0 ? g_bikeFrozenN : 1);
                float expect = vmean * (float)span;
                int frozen = vmean > 5.0f && moved < 0.1f * expect;
                if (frozen != g_bikeFrozen)
                {
                    char line[240];
                    _snprintf_s(line, sizeof(line), _TRUNCATE,
                        frozen ? "mgsvcs_core: bike FROZEN by the game: body moved %.2f m in %.2f s at a recorded %.1f m/s (%.0f km/h), "
                                 "at (%.1f, %.1f, %.1f) - the plugin leaves the body alone until it moves again"
                               : "mgsvcs_core: bike moving again: %.2f m in %.2f s (recorded %.1f m/s, %.0f km/h) at (%.1f, %.1f, %.1f)",
                        moved, span, vmean, vmean * 3.6f, pos[0], pos[1], pos[2]);
                    log_core(line);
                    g_bikeFrozen = frozen;
                }
                g_bikeFrozenT0 = now;
                memcpy(g_bikeFrozenPos, pos, sizeof(g_bikeFrozenPos));
                g_bikeFrozenSpeed = 0.0f;
                g_bikeFrozenN = 0;
            }
        }
        if (g_bikeFrozen)
        {
            InterlockedExchange(&g_bikeBodyBusy, 0);
            return;
        }
    }

    // write test: a forward shove, the three copies logged for a few frames to see which one the solver keeps;
    // Shift + the key = tip-over test (does the game throw Snake off a vehicle lying on its side?): the body is rolled
    // about its forward axis for 0.35 s, then its tilt, speed and whether Snake is still seated are logged for 4 s
    int down = g_bikeDevTests && (GetAsyncKeyState(g_bikePushKey) & 0x8000) != 0;
    int shift = (GetAsyncKeyState(VK_SHIFT) & 0x8000) != 0;
    if (down && !g_bikePushPrev && shift)
    {
        g_bikeTipT0 = now;
        g_bikeTipLogT = 0.0;
        log_core("mgsvcs_core: bike tip test: rolling the body onto its left side");
    }
    else if (down && !g_bikePushPrev)
    {
        bike_body_log("before");
        float dv[3] = { fwd[0] * 4.0f, fwd[1] * 4.0f, fwd[2] * 4.0f }, dw[3] = { 0, 0, 0 };
        bike_body_add(dv, dw);
        bike_body_log("written");
        g_bikePushLog = 6;
    }
    else if (g_bikePushLog > 0)
    {
        char when[24];
        _snprintf_s(when, sizeof(when), _TRUNCATE, "frame +%d", 7 - g_bikePushLog);
        bike_body_log(when);
        --g_bikePushLog;
    }
    g_bikePushPrev = down;
    if (now - g_bikeTipT0 < 0.35)
    {
        float wv[4];
        if (bike_read_block(g_bikeBody + 72, wv, sizeof(wv)))   // angular velocity (copy at P+288)
        {
            float wr = wv[0] * fwd[0] + wv[1] * fwd[1] + wv[2] * fwd[2];
            float dw[3] = { fwd[0] * (-6.0f - wr), fwd[1] * (-6.0f - wr), fwd[2] * (-6.0f - wr) }, dv[3] = { 0, 0, 0 };
            bike_body_add(dv, dw);
        }
    }
    if (now - g_bikeTipT0 < 4.0 && now - g_bikeTipLogT > 0.2)
    {
        g_bikeTipLogT = now;
        float vw[4];
        float spd = bike_read_block(g_bikeBody + 68, vw, sizeof(vw)) ? sqrtf(vw[0] * vw[0] + vw[1] * vw[1] + vw[2] * vw[2]) : -1.0f;
        float tilt = acosf(up[1] > 1.0f ? 1.0f : (up[1] < -1.0f ? -1.0f : up[1])) * 57.2958f;
        char line[220];
        _snprintf_s(line, sizeof(line), _TRUNCATE, "mgsvcs_core: bike tip test +%.1f s: tilt %.0f deg (up %.2f %.2f %.2f), speed %.1f m/s, Snake seated %d, "
            "rider last seen %.2f s ago", now - g_bikeTipT0, tilt, up[0], up[1], up[2], spd, g_bikeRiderSeated, now - g_bikeRiderT);
        log_core(line);
    }

    // handling: sideways slip removed (up to the tyres' grip), turn rate limited by speed, like a motorcycle
    if (g_bikeGrip && dt > 0.0f && up[1] > 0.8f)
    {
        float vw[8];
        if (bike_read_block(g_bikeBody + 68, vw, sizeof(vw)))
        {
            const float* v = vw;
            const float* om = vw + 4;
            float vf = v[0] * fwd[0] + v[1] * fwd[1] + v[2] * fwd[2];
            float vs = v[0] * side[0] + v[1] * side[1] + v[2] * side[2];
            float sp = fabsf(vf);
            float dv[3] = { 0, 0, 0 }, dw[3] = { 0, 0, 0 };
            // review 2026-10-15: the boost, brake, slide and steering read W / S / A / D directly, so walking next to
            // a rolling empty bike pushed it; they act only with Snake on the seat. The steering input is read every
            // frame (it was only read above 1 m/s: a key pressed while stopped steered the first metres)
            int riderOn = bike_rider_seated();
            bike_brake_input();   // also finds XInputGetState for the stick
            g_bikeSteerIn = riderOn ? bike_steer_input(dt) : 0.0f;
            if (sp > 1.0f)
            {
                // sideways: exponential decay with time constant slip_time, at most grip_side * dt per frame; faded in
                // from 1 m/s to slip_fade (tools/bike_ride_sim.py: at walking pace it only drained speed in U-turns)
                float fade = g_bikeSlipFade > 1.0f ? (sp - 1.0f) / (g_bikeSlipFade - 1.0f) : 1.0f;
                fade = fade > 1.0f ? 1.0f : fade;
                // power slide: throttle + steering lets the rear step out (less of the slide removed); easing off the
                // throttle straightens it again
                float thr = riderOn ? bike_throttle_input() : 0.0f;
                float slideAmt = g_bikeSlide * thr * fabsf(g_bikeSteerIn) * (sp > 5.0f ? 1.0f : sp / 5.0f);
                fade *= 1.0f - 0.85f * (slideAmt > 1.0f ? 1.0f : slideAmt);
                float cut = vs * (1.0f - expf(-dt / (g_bikeSlipTime > 0.005f ? g_bikeSlipTime : 0.005f))) * fade;
                float lim = g_bikeGripSide * dt;
                cut = cut > lim ? lim : (cut < -lim ? -lim : cut);
                for (int i = 0; i < 3; ++i)
                {
                    dv[i] = -side[i] * cut;
                }
                g_bikeSideRemoved = cut / dt;
                // reverse: no faster than paddling with the feet (S still brakes while rolling forward)
                if (vf < -g_bikeRevMax)
                {
                    for (int i = 0; i < 3; ++i)
                    {
                        dv[i] -= fwd[i] * (vf + g_bikeRevMax);
                    }
                }
                // which way the physics turn rate counts, from real turns (heading measured from the drawing)
                float yrMeas;
                AcquireSRWLockShared(&g_bikeLock);
                yrMeas = g_bike.yawRate;
                ReleaseSRWLockShared(&g_bikeLock);
                if (g_bikeOmSign == 0 && fabsf(yrMeas) > 0.3f && fabsf(om[1]) > 0.3f)
                {
                    g_bikeSignCorr += om[1] * yrMeas > 0.0f ? 1.0f : -1.0f;
                    if (++g_bikeSignN >= 30)
                    {
                        g_bikeOmSign = g_bikeSignCorr > 0.0f ? 1 : -1;
                        char line[160];
                        _snprintf_s(line, sizeof(line), _TRUNCATE, "mgsvcs_core: bike steering assist armed: physics turn rate sign %+d (%.0f of %d samples agree)",
                            g_bikeOmSign, fabsf(g_bikeSignCorr) * 0.5f + g_bikeSignN * 0.5f, g_bikeSignN);
                        log_core(line);
                    }
                }
                (void)0;   // steering input read above, every frame
                // turn rate (about world up): steering geometry at low speed, lateral grip (lean) at speed
                float omMax = g_bikeTurnLow * sp;
                float omGrip = g_bikeTurnLatG * 9.81f / sp;
                omMax = omGrip < omMax ? omGrip : omMax;
                g_bikeOmegaMax = omMax;
                if (g_bikeAssist && g_bikeOmSign != 0 && riderOn)
                {
                    // steer like a motorcycle: follow input x min(assist_low x speed, assist_g x g / speed); the game's
                    // tyres keep turning the bike between writes, so half of what they added since the last write is
                    // taken off (tools/bike_ride_sim.py: on target, 1.01 g for 1 g)
                    float cap = g_bikeAssistLow * sp;
                    float capG = (g_bikeGripModel ? g_bikeSafeG : g_bikeAssistG) * 9.81f / sp;
                    cap = capG < cap ? capG : cap;
                    float omT = g_bikeOmSign * g_bikeSteerIn * cap * (vf >= 0.0f ? 1.0f : -1.0f) * (1.0f + 0.35f * slideAmt);
                    if (g_bikeAssistHave)
                    {
                        g_bikeAssistPush += ((om[1] - g_bikeAssistLastW) - g_bikeAssistPush) * 0.3f;
                    }
                    else
                    {
                        g_bikeAssistPush = 0.0f;
                        g_bikeAssistWant = om[1];
                    }
                    g_bikeAssistWant += (omT - g_bikeAssistWant) * (1.0f - expf(-dt / (g_bikeSteerTau > 0.01f ? g_bikeSteerTau : 0.01f)));
                    float wNew = g_bikeAssistWant - 0.5f * g_bikeAssistPush;
                    dw[1] = wNew - om[1];
                    g_bikeAssistLastW = wNew;
                    g_bikeAssistHave = 1;
                    g_bikeOmegaMax = cap;
                }
                else if (fabsf(om[1]) > omMax)
                {
                    // between two writes the tyres turn the bike further (sim: a plain clamp averaged ~1.3 g for 1 g);
                    // aim lower by half of what the turn rate gained since the last write -> the frame's average sits
                    // on the limit (sim: 1.02 g)
                    if (g_bikeLastClampValid && g_bikeLastClampW * om[1] > 0.0f)
                    {
                        float gained = fabsf(om[1]) - fabsf(g_bikeLastClampW);
                        g_bikeClampLeak += ((gained > 0.0f ? gained : 0.0f) - g_bikeClampLeak) * 0.3f;
                    }
                    else
                    {
                        g_bikeClampLeak = 0.0f;
                    }
                    float target = omMax - 0.5f * g_bikeClampLeak;
                    target = target > 0.0f ? target : 0.0f;
                    float wNew = om[1] > 0.0f ? target : -target;
                    dw[1] = wNew - om[1];
                    g_bikeLastClampW = wNew;
                    g_bikeLastClampValid = 1;
                }
                else
                {
                    g_bikeLastClampValid = 0;
                    g_bikeClampLeak = 0.0f;
                }
            }
            else
            {
                g_bikeLastClampValid = 0;
                g_bikeAssistHave = 0;
            }
            // throttle boost: extra pull, fading out toward accel_vmax (Days Gone bikes pull hard)
            if (g_bikeAccel > 0.0f && vf > -0.5f && riderOn)
            {
                float thr = bike_throttle_input();
                float k = 1.0f - vf / (g_bikeAccelVmax > 1.0f ? g_bikeAccelVmax : 1.0f);
                if (thr > 0.05f && k > 0.0f)
                {
                    for (int i = 0; i < 3; ++i)
                    {
                        dv[i] += fwd[i] * g_bikeAccel * thr * k * dt;
                    }
                }
            }
            // off the throttle (and not braking): engine braking + air drag, like a bike rolling off the gas (the T9
            // pack halved the game's engine braking: the bike kept rolling, 6th test)
            if (riderOn && vf > 1.0f && g_bikeEngineBrake > 0.0f && bike_throttle_input() < 0.05f && bike_brake_input() < 0.05f)
            {
                float dec = (g_bikeEngineBrake + 0.0015f * vf * vf) * dt;
                dec = dec > vf - 0.5f ? vf - 0.5f : dec;
                for (int i = 0; i < 3; ++i)
                {
                    dv[i] -= fwd[i] * dec;
                }
            }
            // the drawn lean follows the body's own motion (heading convention: OmSign maps it)
            if (g_bikeOmSign != 0)
            {
                g_bikeBodyFwd = vf;
                g_bikeBodyYaw = g_bikeOmSign * (g_bikeAssist && g_bikeAssistHave ? g_bikeAssistWant : om[1]);
                g_bikeBodyMotionT = now;
            }
            // brake: up to g_bikeBrake m/s^2 against forward motion while the brake input is held
            float brk = riderOn && (g_bikeBrake > 0.0f || g_bikeRevPlugin) ? bike_brake_input() : 0.0f;
            // reverse by the plugin: below 0.8 m/s forward (and while rolling back) S / left trigger are hidden from
            // the game and the plugin paddles backwards at up to rev_max; above 1.5 m/s the game gets S again (brake)
            {
                int onBike = bike_rider_seated();
                LONG sup = g_bikeSuppressRev;
                if (!g_bikeRevPlugin || !onBike)
                {
                    sup = 0;
                }
                else if (vf < 0.8f)
                {
                    sup = 1;
                }
                else if (vf > 1.5f)
                {
                    sup = 0;
                }
                if (sup && g_bikeInputSlots < 0)
                {
                    bike_input_install();
                }
                if (sup && !bike_sup_rev() && (GetAsyncKeyState('S') & 0x8000))
                {
                    // S was pressed while still rolling (a brake for the game) and is still held: the game would turn
                    // it into its own reverse (look-back animation, human screenshots 2026-10-15 15:15), so it gets
                    // one key-up; the held key's repeats stay hidden until the bike rolls forward again
                    INPUT in = {};
                    in.type = INPUT_KEYBOARD;
                    in.ki.wVk = 'S';
                    in.ki.wScan = (WORD)MapVirtualKeyW('S', MAPVK_VK_TO_VSC);
                    in.ki.dwFlags = KEYEVENTF_KEYUP;
                    SendInput(1, &in, sizeof(in));
                    log_core("mgsvcs_core: bike reverse: S held through the stop -> key-up sent to the game, the plugin paddles");
                }
                InterlockedExchange(&g_bikeSuppressRev, sup);
                g_bikeSuppressRevT = now;
                if (sup && vf < 0.8f && (brk > 0.05f || vf < -0.05f))
                {
                    // the paddle speed ramps at 2 m/s^2 toward rev_max x input, and the body is SET to it each frame:
                    // the game holds a stopped vehicle in place every physics step, so adding a little per frame
                    // (first version) never moved it
                    float want = -g_bikeRevMax * brk;
                    float step = 2.0f * dt;
                    float d = want - g_bikePaddleV;
                    g_bikePaddleV += d > step ? step : (d < -step ? -step : d);
                    for (int i = 0; i < 3; ++i)
                    {
                        dv[i] += fwd[i] * (g_bikePaddleV - vf);
                    }
                }
                else
                {
                    g_bikePaddleV = vf < 0.0f ? vf : 0.0f;
                }
            }
            if (g_bikeBrake <= 0.0f)
            {
                brk = 0.0f;
            }
            if (brk > 0.05f && vf > 0.5f)
            {
                float brakeA = g_bikeBrake * brk;
                if (g_bikeGripModel)
                {
                    // cornering ABS: while leaned, brake only as hard as the grip left over from the turn allows (first
                    // falls test: braking at 30 of 35 deg lean "fell" at 131 %)
                    float muE = g_bikeSafeG / (g_bikeGripSafe > 0.05f ? g_bikeGripSafe : 0.05f);
                    float lim = 0.95f * muE * 9.81f;
                    float room = lim * lim - g_bikeASide * g_bikeASide;
                    float amax = room > 0.0f ? sqrtf(room) : 0.0f;
                    brakeA = brakeA > amax ? amax : brakeA;
                }
                float dec = brakeA * dt;
                dec = dec > vf - 0.3f ? vf - 0.3f : dec;
                for (int i = 0; i < 3; ++i)
                {
                    dv[i] -= fwd[i] * dec;
                }
            }
            if (g_bikeGripModel)
            {
                // lean allowed: the surface, minus ground falling away from the turn (the carrier's own roll follows
                // the ground: its left axis rising while turning left = off-camber)
                float yawH = g_bikeOmSign != 0 ? g_bikeOmSign * om[1] : 0.0f;
                float sideUp = side[1];
                float offCamber = asinf(sideUp > 1.0f ? 1.0f : (sideUp < -1.0f ? -1.0f : sideUp)) * (yawH >= 0.0f ? 1.0f : -1.0f);
                float allow = atanf(g_bikeMu) - offCamber;
                allow = allow < 0.02f ? 0.02f : allow;
                float muEff = tanf(allow);
                g_bikeSafeG = g_bikeGripSafe * muEff;
                g_bikeLeanAllow = allow * 57.2958f;
                // grip used: the friction circle, side force over ~100 ms and braking / driving over ~50 ms (the sim's
                // windows), as the plugin sees the body once per frame
                float aS = fabsf(vf * yawH);
                g_bikeASide += (aS - g_bikeASide) * (float)(dt / (0.10 + dt));
                float aL = fabsf(vf - g_bikeVfPrev) / (dt > 1e-4f ? dt : 1e-4f);
                g_bikeALon += (aL - g_bikeALon) * (float)(dt / (0.05 + dt));
                g_bikeVfPrev = vf;
                float used = sqrtf(g_bikeASide * g_bikeASide + g_bikeALon * g_bikeALon) / (muEff * 9.81f);
                int leaning = g_bikeASide > 0.5f * muEff * 9.81f;
                g_bikeGripUsed = used;
                g_bikeLeanNeed = atanf(g_bikeASide / 9.81f) * 57.2958f;
                float thr = bike_throttle_input();
                if (g_bikeGripState <= 2)
                {
                    int st = used < 0.85f ? 0 : (used < 1.0f ? 1 : 2);
                    if (st == 2 && !leaning)
                    {
                        st = 1;   // upright wheelspin / lock-up: a warning, not a fall
                    }
                    g_bikeSlideTime = st == 2 ? g_bikeSlideTime + dt : 0.0f;
                    int drift = thr > 0.1f;
                    // an instant fall only from the side force (cornering past the grip); too much braking / driving has
                    // to last (first falls test: a braking spike at 30 of 35 deg lean dropped the bike at once)
                    float usedSide = g_bikeASide / (muEff * 9.81f);
                    if (st == 2 && ((!drift && (g_bikeSlideTime > 0.25f || usedSide > 1.25f)) || (drift && (g_bikeSlideTime > 1.0f || usedSide > 1.30f))))
                    {
                        g_bikeGripState = 3;
                        g_bikeFallRoll = 1;
                        g_bikeGripT = now;
                        g_bikeCrashSide = yawH >= 0.0f ? 1.0f : -1.0f;   // a lowside drops it onto the inside of the turn
                        InterlockedIncrement(&g_bikeFalls);
                        char line[200];
                        _snprintf_s(line, sizeof(line), _TRUNCATE, "mgsvcs_core: bike FELL (%s): %.0f km/h, grip used %.0f%%, lean needed %.0f / allowed %.0f deg, slide %.2f s",
                            drift ? "throttle drift held" : "front tuck", vf * 3.6f, used * 100.0f, g_bikeLeanNeed, g_bikeLeanAllow, g_bikeSlideTime);
                        log_core(line);
                    }
                    else
                    {
                        g_bikeGripState = st;
                    }
                    float k = (used - 0.85f) / 0.15f;
                    k = k < 0.0f ? 0.0f : (k > 1.0f ? 1.0f : k);
                    g_bikeWobble = (st >= 1 ? 0.035f + 0.05f * k : 0.0f);   // 2-5 deg
                }
                if (g_bikeGripState <= 2)
                {
                    InterlockedExchange(&g_bikeSuppressDrive, 0);
                }
            }
            else
            {
                g_bikeGripState = 0;
                g_bikeWobble = 0.0f;
                InterlockedExchange(&g_bikeSuppressDrive, 0);
            }
            if (g_bikeGripModel && g_bikeGripState >= 3)
            {
                dv[0] = dv[1] = dv[2] = dw[0] = dw[1] = dw[2] = 0.0f;   // falling: the block below drives the body
            }
            bike_body_add(dv, dw);
            if (now - g_bikeHandLogT > 1.0)
            {
                g_bikeHandLogT = now;
                char line[512];
                _snprintf_s(line, sizeof(line), _TRUNCATE, "mgsvcs_core: bike handling: %.0f km/h, sideways %.1f m/s, turn %.0f deg/s (limit %.0f), steer %.2f "
                    "(assist %s), brake %.2f, grip used %.0f%% (lean %.0f / %.0f deg, state %d), legs %ld re-posed / %ld skipped, riding pose reused %ld, planted foot out of reach %ld (left hip %.2f m over the ground spot, leg reach %.2f m), rider pairing refused %ld (largest kept change %.2f m)",
                    vf * 3.6f, vs, om[1] * 57.2958f,
                    g_bikeOmegaMax * 57.2958f, g_bikeSteerIn, g_bikeAssist ? (g_bikeOmSign ? "on" : "arming") : "off", brk,
                    g_bikeGripUsed * 100.0f, g_bikeLeanNeed, g_bikeLeanAllow, g_bikeGripState, (long)g_bikeLegWrites,
                    (long)g_bikeLegRejects, (long)g_bikePoseUsed, (long)g_bikeFootShort, g_bikeFootH, g_bikeFootReach, (long)g_bikeRelRejects, g_bikeRelJumpMax);
                log_core(line);
                g_bikeRelJumpMax = 0.0f;
            }
        }
    }
    if (g_bikeGripModel && g_bikeGripState >= 3 && dt > 0.0f)
    {
        float vw[8];
        if (bike_read_block(g_bikeBody + 68, vw, sizeof(vw)))
        {
            const float* v = vw;
            const float* om = vw + 4;
            float dv[3] = { 0, 0, 0 }, dw[3] = { 0, 0, 0 };
            float tilt = acosf(up[1] > 1.0f ? 1.0f : (up[1] < -1.0f ? -1.0f : up[1]));
            int seated = bike_rider_seated();
            float spd = sqrtf(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
            if (g_bikeGripState == 3)
            {
                if (g_bikeFallRoll)
                {
                    // roll the carrier over onto the inside of the turn until past ~105 deg (tip test 2026-10-15: one
                    // 0.35 s push only reached 45 deg and it righted itself; past ~105 deg the game threw Snake off)
                    float wr = om[0] * fwd[0] + om[1] * fwd[1] + om[2] * fwd[2];
                    float want = -8.0f * g_bikeCrashSide;
                    for (int i = 0; i < 3; ++i)
                    {
                        dw[i] = fwd[i] * (want - wr);
                    }
                    if (tilt > 1.83f || now - g_bikeGripT > 1.5)
                    {
                        g_bikeFallRoll = 0;
                        char line[160];
                        _snprintf_s(line, sizeof(line), _TRUNCATE, "mgsvcs_core: bike rolled over: tilt %.0f deg after %.2f s, Snake seated %d",
                            tilt * 57.2958f, now - g_bikeGripT, seated);
                        log_core(line);
                    }
                }
                // scraping along: ~0.55 g
                float dec = 0.55f * 9.81f * dt;
                dec = dec > spd ? spd : dec;
                for (int i = 0; i < 3; ++i)
                {
                    dv[i] = spd > 1e-3f ? -v[i] / spd * dec : 0.0f;
                }
                g_bikeWobble = 0.0f;
                if (seated && g_bikeInputSlots < 0)
                {
                    bike_input_install();
                }
                InterlockedExchange(&g_bikeSuppressDrive, seated ? 1 : 0);   // never while Snake is off the bike
                if (!seated && !g_bikeFallRoll)
                {
                    g_bikeGripState = 5;
                    g_bikeGripT = now;
                    log_core("mgsvcs_core: bike down, Snake off it (the bike stays drawn on its side until he gets back on)");
                }
                else if (seated && !g_bikeFallRoll && spd < 0.5f && now - g_bikeGripT > 3.0)
                {
                    g_bikeGripState = 4;   // the game kept him on: pick the bike up as before
                    g_bikeGripT = now;
                    log_core("mgsvcs_core: bike picked up (Snake stayed on)");
                }
            }
            else if (g_bikeGripState == 5)
            {
                InterlockedExchange(&g_bikeSuppressDrive, 0);
                if (seated)
                {
                    g_bikeGripState = 4;
                    g_bikeGripT = now;
                    log_core("mgsvcs_core: Snake back on: bike picked up");
                }
            }
            else if (g_bikeGripState == 4)
            {
                InterlockedExchange(&g_bikeSuppressDrive, seated && now - g_bikeGripT < 1.2 ? 1 : 0);
                if (now - g_bikeGripT >= 1.2)
                {
                    g_bikeGripState = 0;
                    g_bikeSlideTime = 0.0f;
                }
            }
            bike_body_add(dv, dw);
        }
    }
    InterlockedExchange(&g_bikeBodyBusy, 0);
}

static int bike_rider_seated(void)
{
    return water_now() - g_bikeRiderT < 0.3;   // a rider object (= on the seat) was uploaded recently
}

static int bike_sup_rev(void)
{
    return g_bikeSuppressRev && water_now() - g_bikeSuppressRevT < 0.15;
}

static int bike_sup_drive(void)
{
    return g_bikeSuppressDrive && water_now() - g_bikeSuppressDriveT < 0.15;
}

static int ini_set_float(const char* section, const char* key, float v);   // mgsvcs_menu.h
static int ini_set_int(const char* section, const char* key, int v);

// menu controls that save to [bike] as they change (before 2026-10-15 nothing was saved: every session started with the
// switches off again)
static bool bike_check(const char* label, const char* key, int* v)
{
    bool b = *v != 0;
    if (!ImGui::Checkbox(label, &b))
    {
        return false;
    }
    *v = b ? 1 : 0;
    ini_set_int("bike", key, *v);
    return true;
}

static void bike_slider(const char* label, const char* key, float* v, float lo, float hi, const char* fmt)
{
    ImGui::SliderFloat(label, v, lo, hi, fmt);
    if (ImGui::IsItemDeactivatedAfterEdit())
    {
        ini_set_float("bike", key, *v);
    }
}

static void bike_body_menu(void)
{
    ImGui::Separator();
    if (g_bikeBody != NULL)
    {
        ImGui::Text("Physics body: found (%p)", (void*)g_bikeBody);
    }
    else
    {
        ImGui::TextDisabled(g_bikeFindState ? "Physics body: searching (about 15 s)..." : "Physics body: not found yet (searches while the bike is on screen)");
    }
    bike_check("Motorcycle handling (no sliding, turns limited by speed)##bike", "grip", &g_bikeGrip);
    bike_slider("Tyre grip (m/s2)##bike", "grip_side", &g_bikeGripSide, 2.0f, 40.0f, "%.0f");
    bike_slider("Slide removal (s)##bike", "slip_time", &g_bikeSlipTime, 0.01f, 0.5f, "%.2f");
    bike_slider("Corner force (g)##bike", "turn_lat_g", &g_bikeTurnLatG, 0.3f, 2.0f, "%.2f");
    bike_slider("Low-speed turning##bike", "turn_low", &g_bikeTurnLow, 0.1f, 1.5f, "%.2f");
    bike_slider("Brake (m/s2, S / left trigger)##bike", "brake", &g_bikeBrake, 0.0f, 12.0f, "%.1f");
    bike_check("Steer like a motorcycle (sharper when slow)##bike", "assist", &g_bikeAssist);
    bike_slider("Tightest turn (rad/s per m/s)##bike", "assist_low", &g_bikeAssistLow, 0.1f, 1.0f, "%.2f");
    bike_slider("Corner force at speed (g)##bike", "assist_g", &g_bikeAssistG, 0.3f, 2.0f, "%.2f");
    bike_slider("Reverse speed max (m/s)##bike", "rev_max", &g_bikeRevMax, 0.5f, 5.0f, "%.1f");
    bike_check("Reverse by paddling (no look-back animation)##bike", "rev_plugin", &g_bikeRevPlugin);
    bike_slider("Extra acceleration (m/s2)##bike", "accel", &g_bikeAccel, 0.0f, 8.0f, "%.1f");
    bike_slider("Power slide (throttle + steer)##bike", "slide", &g_bikeSlide, 0.0f, 1.0f, "%.2f");
    if (g_bikeAssist)
    {
        ImGui::TextDisabled(g_bikeOmSign ? "steering assist: on" : "steering assist: arming (turn a little first)");
    }
    if (g_bikeGrip && g_bikeBody != NULL)
    {
        ImGui::TextDisabled("turn rate limit %.0f deg/s, slide removed %.1f m/s2", g_bikeOmegaMax * 57.2958f, g_bikeSideRemoved);
    }
    bike_check("Developer tests (F1 push, Shift+F1 tip-over)##bike", "dev_tests", &g_bikeDevTests);
    if (g_bikeDevTests && g_bikeSpawnMenuFn != NULL)
    {
        g_bikeSpawnMenuFn();
    }
}

static void bike_menu_section(void)
{
    if (!bike_armed())
    {
        menu_off_note("[bike] enable = 1");
        return;
    }
    menu_reset_button("bike");
    if (g_bikeSpawnMainMenuFn != NULL)
    {
        g_bikeSpawnMainMenuFn();
    }
    menu_about("The motorcycle (side project) leans into turns like a real bike, rider included: lean = "
        "atan(speed x turn rate / g). Only the drawing changes; the game's vehicle physics stay as they are.",
        "Bike and rider lean into corners, more at speed, upright when stopped.");
    bike_check("Lean into turns##bike", "lean", &g_bikeLean);
    bike_check("Lights follow the lean (ARCHIVED: turning felt worse)##bike", "lights_follow", &g_bikeLightsFollow);
    if (g_bikeLightsFollow)
    {
        ImGui::TextDisabled("lights follow: bike uploads leaned %ld, lights seen %ld, turned %ld", (long)g_lfObjects,
            (long)g_lfLightSeen, (long)g_lfLights);
    }
    bike_check("Native lean (archived test: no effect in game)##bike", "native_lean", &g_bikeNativeLean);
    if (g_bikeNativeLean)
    {
        bike_check("   ... all bones (off: root bone only)##bike", "native_pose_all", &g_bikeNativeAllBones);
        ImGui::TextDisabled("native lean (mode %d, restart to change): %s; bike poses %ld, leaned %ld", g_bikeNativeMode,
            g_nlState == 2 ? "hooked" : (g_nlState == 3 ? "REFUSED (see log)" : "waiting for the bike"), (long)g_nlBikes,
            (long)g_nlHits);
    }
    bike_slider("Lean amount (x physics)##bike", "lean_gain", &g_bikeGain, 0.0f, 2.0f, "%.2f");
    bike_slider("Max lean (deg)##bike", "lean_max", &g_bikeMaxDeg, 5.0f, 60.0f, "%.0f");
    bike_slider("Smoothing (s)##bike", "lean_smooth", &g_bikeSmooth, 0.02f, 0.6f, "%.2f");
    bike_check("Passengers lean too (D-Dog, buddies)##bike", "lean_passengers", &g_bikeLeanPax);
    if (g_bikeLeanPax)
    {
        ImGui::TextDisabled("passenger palettes leaned: %ld (anything riding inside the bike's outline)", (long)g_bikePaxHits);
    }
    bike_check("Feet on the pegs, foot down when stopped##bike", "legs", &g_bikeLegs);
    if (g_bikeLegs)
    {
        bike_check("Keep the riding pose when reversing##bike", "rev_pose", &g_bikeRevPose);
        ImGui::TextDisabled("legs: %ld palettes re-posed, %ld skipped (not legs); feet down L %.0f%% R %.0f%%; riding pose reused %ld; "
            "planted foot out of reach %ld", (long)g_bikeLegWrites, (long)g_bikeLegRejects, g_bikeFootDown[0] * 100.0f,
            g_bikeFootDown[1] * 100.0f, (long)g_bikePoseUsed, (long)g_bikeFootShort);
        ImGui::TextDisabled("helper bones left alone (not on a leg): %ld, turned unlike the leg: %ld (dev tests: switch parts off)", (long)g_bikeHelperRejects,
            (long)g_bikeHelperTurned);
        if (g_bikeDevTests)
        {
            // dev: switch each part of the leg change off alone (which one draws a rod)
            bool p1 = (g_bikePartsMask & 1) != 0, p2 = (g_bikePartsMask & 2) != 0, p4 = (g_bikePartsMask & 4) != 0;
            bool c1 = ImGui::Checkbox("legs: leg bones##bikep1", &p1);
            ImGui::SameLine();
            bool c2 = ImGui::Checkbox("trouser helpers##bikep2", &p2);
            ImGui::SameLine();
            bool c4 = ImGui::Checkbox("pouches / holsters##bikep4", &p4);
            if (c1 || c2 || c4)
            {
                InterlockedExchange(&g_bikePartsMask, (p1 ? 1 : 0) | (p2 ? 2 : 0) | (p4 ? 4 : 0));
            }
        }
    }
    bike_check("Roll the front wheel##bike", "spin", &g_bikeSpin);
    bike_audio_menu();
    bike_icon_menu();
    AcquireSRWLockShared(&g_bikeLock);
    float lean = g_bike.lean, sp = sqrtf(g_bike.vel[0] * g_bike.vel[0] + g_bike.vel[2] * g_bike.vel[2]);
    float yr = g_bike.yawRate;
    int valid = g_bike.valid && water_now() - g_bike.t < 0.5;
    ReleaseSRWLockShared(&g_bikeLock);
    if (valid)
    {
        ImGui::Text("Bike: %.0f km/h, turning %.0f deg/s, lean %.1f deg", sp * 3.6f, yr * 57.2958f, lean * 57.2958f);
    }
    else
    {
        ImGui::TextDisabled("No bike on screen.");
    }
    ImGui::TextDisabled("uploads %ld, bike %ld, rider %ld", (long)g_bikeObjSeen, (long)g_bikeBikeHits, (long)g_bikeRiderHits);
    bike_body_menu();
    bike_recon_menu(valid, sp);
}

#include "mgsvcs_bike_engine.h"   // the synthesized engine (shared with tests/emu/bike_engine_emu.cpp)
#include "mgsvcs_bike_audio.h"    // ... played in game
#include "mgsvcs_bike_icon.h"     // the motorcycle icon at the bike's prompt
#include "mgsvcs_bike_lights.h"   // lights recon L1 (read-only probe)
#include "mgsvcs_bike_native.h"   // native lean (archived: no effect in game)
#include "mgsvcs_bike_lightsfollow.h"   // the bike's lights follow its drawn lean
