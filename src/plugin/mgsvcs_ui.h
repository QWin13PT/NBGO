// End-user settings menu (ADR-0044). The menu a player sees when pressing the menu hotkey: pages of plain choices in the
// game's pause-menu style (the photo panel's colours and chromatic title, mgsvcs_photo.h; the game's own font,
// mgsvcs_ffnt.h), grouped under section titles, one line of help and a cost for each, an Advanced fold per page for
// strengths, a reset per page. The rows scroll when a page is taller than the screen.
//
// Every choice reads and writes the same live switches the developer tools (mgsvcs_menu.h menu_draw_ui) use, so the two
// never disagree; the developer tools open beside this menu (System page, or D) when [ui] developer_tools = 1.
// One owner per light term (ADR-0044): what is not on these pages (the voxel ambient, the ray tracing test, the light cache,
// path tracing, the Unified / Legacy switch) is archived in the developer tools, off by default.
//
// Choices are saved to [ui] in mgsvcs.ini as they are made (choice index; -1 / empty = not set, the INI's own sections
// decide) and applied after the INI is read (ui_load_apply, end of load_config). Included once by mgsvcs_menu.h.

#define UI_N(a) ((int)(sizeof(a) / sizeof((a)[0])))

static int g_uiDeveloper = 0;      // [ui] developer_tools: the developer tools can be opened from this menu
static int g_uiDevOpen = 0;        // the developer tools window is shown beside this menu
static int g_uiPage = 0;
static int g_uiSel = 0;
static int g_uiAdvOpen = 0;        // the Advanced fold of the current page
static int g_uiLastFrame = -10;
static int g_uiSaveFailed = 0;
static int g_uiArmed = -1;         // two-press actions: which one is armed, and when
static DWORD g_uiArmTick = 0;
static int g_uiSelScroll = 1;      // the selection moved by key or page: the rows keep it in view until the mouse is used
static float g_uiTailH = 0.0f;     // the help box and footer last frame; the rows get the rest of the screen

struct UiRow
{
    const char* key;               // [ui] key; NULL = not saved (actions, the original-look switch)
    const char* label;
    const char* help;
    const char* cost;
    const char* const* values;
    int count;
    int best;                      // the choice the page's ENHANCED preset takes; -1 = the preset leaves this row alone
    int (*avail)(void);            // NULL = always there
    int (*get)(void);              // current choice from the live switches; -1 = none of them (shown as CUSTOM)
    void (*set)(int);
    const char* (*note)(void);     // NULL, or a warning shown in the help box (a choice that needs another one)
    int (*ok)(int);                // NULL, or whether a choice is possible here (e.g. DLAA off in the INI)
    const char* (*text)(void);     // NULL, or the value text of an action
    int def;                       // the choice at start-up before [ui] was applied (Reset page / Reset everything)
    const char* section;           // NULL, or the title of the section this row starts (it runs to the next title)
    int (*shown)(void);            // NULL = always listed; else listed only while it returns 1 (e.g. a filter's Intensity)
    float indent;                  // left indent of the label in pixels at 1080p (sub-options of the row above)
};

struct UiSlider
{
    const char* key;
    const char* label;
    const char* help;
    float* v;
    float lo;
    float hi;
    const char* fmt;
    int aoDirty;                   // the AO shader is rebuilt when the slider is let go
    float def;
    const char* section;           // as UiRow::section, inside the Advanced fold
};

struct UiPage
{
    const char* tab;
    const char* title;
    int preset;                    // the page starts with a GAME / ENHANCED preset row
    int resettable;
    UiRow* rows;
    int nRows;
    UiSlider* adv;
    int nAdv;
};

static const char* const kUiOffOn[] = { "OFF", "ON" };
static const char* const kUiDogNames[] = { "D-DOG", "RIDGEBACK" };   // Ridgeback side project (mgsvcs_dog.h)
static const char* const kUiGameSoft[] = { "GAME", "SOFT" };
static const char* const kUiGameImproved[] = { "GAME", "IMPROVED" };
static const char* const kUiGameNatural[] = { "GAME", "NATURAL" };
static const char* const kUiGamePhysical[] = { "GAME", "PHYSICAL" };
// ADR-0030 stage 4 archived 2026-10-19 (human: "it doesn't work very well, let's use vanilla fog"): the game's own fog, with our
// sunbeams or without; our volumetric fog is in the developer tools' archive
static const char* const kUiBeams[] = { "OFF", "SUNBEAMS" };
static const char* const kUiWaterDetail[] = { "PERFORMANCE", "QUALITY" };
static const char* const kUiGameFilmic[] = { "GAME", "FILMIC" };
static const char* const kUiAa[] = { "GAME", "SMAA", "DLAA" };
static const char* const kUiReliefTech[] = { "POM", "TESSELLATION" };   // ADR-0054 amendment 2 (Ground detail)
static const float kUiReliefIntensity[3] = { 0.5f, 1.0f, 1.6f };       // LOW / MEDIUM / HIGH x the depth the textures describe
static const char* const kUiGi[] = { "OFF", "SCREEN-SPACE", "RAY TRACED" };
static const char* const kUiAction[] = { "PRESS" };
static const char* const kUiPreset[] = { "GAME", "ENHANCED" };
static const char* const kUiFilter[] = { "OFF", "80s MOVIE", "E3 2013" };
static const char* const kUiIntensity[] = { "LOW", "MEDIUM", "HIGH" };
static const char* const kUiGrain[] = { "OFF", "FINE", "FILM" };
static void ui_film_save_sliders(void);
static const char* const kUiFixedAuto[] = { "FIXED", "AUTO" };

static int ui_onoff(int live)
{
    return live == 0 ? 0 : (live == 1 ? 1 : -1);   // 2+ = a debug view of the developer tools
}

static int ui_float01(float f)
{
    return f == 0.0f ? 0 : (f == 1.0f ? 1 : -1);
}

// ---- LIGHT: the sun, shade, bounce, lamps, the eye ----

static UiRow g_uiLightRows[] = {
    { "sun_shadows", "Sun shadows",
        "Soft: shadows are sharp where an object meets the ground and soften with distance from it, like real sunlight. "
        "Game: the original shadows.", "low", kUiGameSoft, 2, 1,
        [](void) -> int { return g_sunEnable && !g_sunFailed && g_sunOurPs[0] != NULL; },
        [](void) -> int { return ui_onoff(g_sunLive); },
        [](int v) { g_sunLive = (v && sun_armed()) ? 1 : 0; },
        NULL, NULL, NULL, 0, "SHADOWS" },
    { "contact_shadows", "Contact shadows",
        "Small sharp shadows where things meet the ground: feet, gear, rocks and grass. Stops objects looking like they "
        "float.", "low", kUiOffOn, 2, 1,
        [](void) -> int { return g_csEnable; },
        [](void) -> int { return ui_onoff(g_csLive); },
        [](int v) { g_csLive = (v && cs_armed()) ? 1 : 0; },
        NULL, NULL, NULL, 0 },
    { "lamp_shadows", "Lamp shadows",
        "Lanterns, lamps, campfires and the flashlight cast shadows. In the original game their light passes through "
        "solid objects.", "low", kUiOffOn, 2, 1,
        [](void) -> int { return g_llsEnable && !g_llsFailed && g_llsOurPs != NULL; },
        [](void) -> int { return ui_onoff(g_llsLive); },
        [](int v) { g_llsLive = (v && lls_armed()) ? 1 : 0; },
        NULL, NULL, NULL, 0 },
    { "ambient_occlusion", "Ambient occlusion",
        "Darkens creases, corners and the ground under things, where light from the sky can't reach. Improved replaces "
        "the game's version with a more accurate one.", "medium", kUiGameImproved, 2, 1,
        [](void) -> int { return g_aoEnable && !g_aoProbe && g_aoProbePs != NULL; },
        [](void) -> int { return ui_onoff(g_aoLive); },
        [](int v) { g_aoLive = (v && g_aoEnable && !g_aoProbe) ? 1 : 0; },
        NULL, NULL, NULL, 0, "SHADE AND BOUNCE LIGHT" },
    { "bounce_light", "Global illumination",
        "How the shade is lit: light from the sky and light bounced off the ground and walls, carrying their colour. "
        "Screen-space uses only what is on screen. Ray traced (a test, with the developer tools on) traces real rays through "
        "the scene, so shade under roofs and inside buildings darkens correctly, even from things off screen.",
        "medium; high when ray traced", kUiGi, 3, 1,
        [](void) -> int { return gi_armed(); },
        [](void) -> int { return (g_rtLive && g_rtLight && !g_rtFailed) ? 2 : ui_onoff(g_giLive); },
        [](int v) {
            g_giLive = (v && gi_armed()) ? 1 : 0;   // with rays: the screen-space part keeps only the contact band
            if (v == 2)
            {
                // ADR-0044 B1: sky light + bounce from the rays, no voxel band; the persistent world keeps what is off screen
                g_rtLive = 1;
                g_rtLight = 1;
                g_rtBounce = 1;
                g_rtWorld = 1;
                g_rtDenoise = 1;   // few rays per pixel in dark places with small openings are noisy without it (B1 test)
            }
            else
            {
                g_rtLight = 0;   // the ray test (developer tools) may stay on for its views; it no longer lights
            }
        },
        [](void) -> const char* {
            if (!(g_rtLive && g_rtLight))
            {
                return nullptr;
            }
            return g_rtFailed ? "Ray tracing failed to start (see mgsvcs_core.log)." :
                (GetTickCount() - g_rtResolveTick < 500 ? "Test running: sky light and bounce from the rays." :
                "Test starting: waiting for the first ray results.");
        },
        [](int v) -> int { return v != 2 || (g_uiDeveloper && !g_rtFailed); },
        NULL, 0 },
    { "surface_highlights", "Surface highlights",
        "Improved: a more natural shine on skin, leather, metal and wet surfaces in sunlight. Dry ground and foliage look "
        "the same.", "none", kUiGameImproved, 2, 1,
        [](void) -> int { return g_sunEnable && !g_sunFailed && g_sunOurPs[0] != NULL; },
        [](void) -> int { return g_brdfGgx ? 1 : 0; },
        [](int v) { g_brdfGgx = v ? 1 : 0; },
        [](void) -> const char* { return g_sunLive != 1 ? "Needs Sun shadows: SOFT." : nullptr; },
        NULL, NULL, 0, "SURFACES" },
    { "eye_adaptation", "Eye adaptation",
        "Natural: dark rooms and nights stay dark when you walk in, and your view adjusts over several seconds, like real "
        "eyes. Game: dark places are brightened at once.", "none", kUiGameNatural, 2, 1,
        NULL,
        [](void) -> int { return g_expEnable ? 1 : 0; },
        [](int v) { g_expEnable = v ? 1 : 0; },
        NULL, NULL, NULL, 0, "EXPOSURE" },
};

static UiSlider g_uiLightAdv[] = {
    { "shadow_softness", "Shadow softness", "How fast sun shadows soften with distance. 0.10 matches the real sun; higher "
        "is softer.", &g_sunSoftness, 0.0f, 1.0f, "%.2f", 0, 0.0f, "SHADOWS" },
    { "lamp_shadow_darkness", "Lamp shadow darkness", "How dark the shadows of lamps and fires are.", &g_llsStrength, 0.0f,
        1.0f, "%.2f", 0, 0.0f },
    { "occlusion_strength", "Occlusion strength", "How dark creases and corners get. Applies when you let go.",
        &g_aoIntensity, 0.2f, 2.0f, "%.2f", 1, 0.0f, "SHADE AND BOUNCE LIGHT" },
    { "bounce_strength", "Bounce strength", "How much light bounces into the shade (screen-space GI). 1.5 matches real light; "
        "higher brightens the shade beyond it.", &g_giIntensity, 0.0f, 20.0f, "%.1f", 0,
        0.0f },
    { "adaptation_strength", "Adaptation strength", "0 behaves like the game; 1 never brightens dark places at once. Needs "
        "Eye adaptation: NATURAL.", &g_expStrength, 0.0f, 1.0f, "%.2f", 0, 0.0f, "EXPOSURE" },
    { "night_darkness", "Night darkness", "The game lifts night almost to daylight; higher keeps nights darker. Needs Eye "
        "adaptation: NATURAL.", &g_expNight, 0.0f, 1.0f, "%.2f", 0, 0.0f },
};

// ---- ATMOSPHERE: weather, sky, sunlight, fog, clouds (one air, mgsvcs_atmo.h) ----

static UiRow g_uiAtmoRows[] = {
    { "weather_light", "Weather shapes the light",
        "Overcast, rain, fog and sandstorms soften and fade the sun's shadows, as clouds spread its light. Clear days keep "
        "crisp shadows.", "none", kUiOffOn, 2, 1,
        NULL,
        [](void) -> int { return g_atmoOn ? 1 : 0; },
        [](int v) { g_atmoOn = v ? 1 : 0; },
        [](void) -> const char* { return (g_atmoOn && !g_atmo.known) ?
            "The game's weather can't be read (photo mode hooks off or not found), so this has no effect." : nullptr; },
        NULL, NULL, 0, "WEATHER" },
    { "sky", "Sky",
        "Physical: the sky's shape and glow come from a model of real air: brighter toward the sun, glowing at the "
        "horizon, darker away from it. Its brightness stays the game's.", "low", kUiGamePhysical, 2, 1,
        NULL,
        [](void) -> int { return ui_float01(g_atmoDome); },
        [](int v) { g_atmoDome = v ? 1.0f : 0.0f; g_atmoSkyOn = v ? 1 : g_atmoSkyOn; },
        [](void) -> const char* { return g_atmoFailed ? "The sky model failed to start (see mgsvcs_core.log)." : nullptr; },
        NULL, NULL, 0, "SKY AND SUNLIGHT" },
    { "sunlight_colour", "Sunlight colour",
        "Physical: sunlight turns orange and red near sunset and dims in haze, because it passes through more air.",
        "none", kUiGamePhysical, 2, 1,
        NULL,
        [](void) -> int { return ui_float01(g_atmoSun); },
        [](int v) { g_atmoSun = v ? 1.0f : 0.0f; g_atmoSkyOn = v ? 1 : g_atmoSkyOn; },
        [](void) -> const char* { return g_atmoSun > 0.0f && !g_atmoOn ? "Needs Weather shapes the light: ON." :
            (g_atmoSun > 0.0f && g_sunLive != 1 ? "Needs Light > Sun shadows: SOFT." : nullptr); },
        NULL, NULL, 0 },
    { "fog_and_sunbeams", "Fog and sunbeams",
        "The game's own fog and haze, with sunbeams: light shafts through trees and windows, in the game's fog. Off: the "
        "game's fog alone.", "medium", kUiBeams, 2, 1,
        [](void) -> int { return tone_armed(); },
        [](void) -> int { return g_atmoFogOn ? -1 : (g_shaftLive ? 1 : 0); },   // our archived fog on: CUSTOM
        [](int v) {
            g_atmoFogOn = 0;
            g_shaftLive = (v == 1 && g_shaftEnable && tone_armed()) ? 1 : 0;
        },
        NULL,
        [](int v) -> int { return v != 1 || (g_shaftEnable && !g_shaftFailed); },
        NULL, 0, "FOG AND CLOUDS" },
    { "clouds", "Volumetric clouds",
        "3D clouds that drift with the wind, glow toward the sun and turn orange at sunset, in place of the game's flat "
        "ones. Their shadows move over the ground and a cloud in front of the sun dims it. The weather decides how cloudy "
        "it is.", "high", kUiOffOn, 2, 1,
        [](void) -> int { return g_cloudsEnable; },
        [](void) -> int { return g_cloudsOn ? 1 : 0; },
        [](int v) { g_cloudsOn = v ? 1 : 0; g_atmoSkyOn = v ? 1 : g_atmoSkyOn; },
        [](void) -> const char* { return g_cloudFailed ? "The clouds failed to start (see mgsvcs_core.log)." : nullptr; },
        NULL, NULL, 0 },
};

static UiSlider g_uiAtmoAdv[] = {
    { "sky_colour", "Sky colour", "0 keeps the game's sky colour (only the shape changes); 1 takes the physical colour, in "
        "the sky and in the light from it alike.", &g_atmoColour, 0.0f, 1.0f, "%.2f", 0, 0.0f, "SKY AND SUNLIGHT" },
    // the volumetric fog's sliders (strength, clear-air haze, game fog kept) went to the developer tools' archive with it
    // (2026-10-19): the game's own fog is the fog now
    { "cloud_amount", "Cloud amount", "1 = as cloudy as the weather says; lower for clearer skies, higher for more cloud.",
        &g_cloudsCover, 0.0f, 2.0f, "%.2f", 0, 0.0f, "CLOUDS" },
    { "cloud_brightness", "Cloud brightness", "Overall brightness of the volumetric clouds.", &g_cloudsBright, 0.2f, 3.0f,
        "%.2f", 0, 0.0f },
};

// ---- WATER: the master switch and the water's own preset (the water work owns its detail; ADR-0044) ----

static UiRow g_uiWaterRows[] = {
    { "water", "Water",
        "Improved: rivers and the ocean get moving 3D waves, reflections, clear shallows, foam and sun glitter. Game: the "
        "original water.", "medium", kUiGameImproved, 2, 1,
        [](void) -> int { return water_armed(); },
        [](void) -> int { return ui_onoff(g_waterLive); },
        [](int v) { g_waterLive = v ? 1 : 0; },
        NULL, NULL, NULL, 0, "RIVERS AND OCEAN" },
    { NULL, "Rivers",
        "Improved: the current flows round rocks and legs, the water piles up and dips at rocks, ripples follow the flow and "
        "foam forms where it hits. Game: Fox's rivers.", "medium", kUiGameImproved, 2, 1,
        [](void) -> int { return water_armed(); },
        [](void) -> int { return ui_onoff(g_river3); },
        [](int v) {
            g_river3 = v ? 1 : 0;
            ini_set_int("water", "river3_enable", g_river3);   // the river's own saved switch ([water] river3_enable)
        },
        NULL, NULL, NULL, 1, NULL },
    { NULL, "Water detail",
        "Performance turns off the costly extras: ocean reflections, sun glitter, spray, the legs' wakes and the river's "
        "fine ripples. Quality turns them all on.", "high at QUALITY", kUiWaterDetail, 2, 1,
        [](void) -> int { return water_armed(); },
        [](void) -> int { return (g_waterPreset == 0 || g_waterPreset == 1) ? g_waterPreset : -1; },
        [](int v) {
            g_waterPreset = v;
            water_apply_preset(v);
            ini_set_int("water", "preset", v);   // the water's own saved preset ([water] preset)
        },
        NULL, NULL, NULL, 0, "PERFORMANCE" },
};

// ---- IMAGE: tone curve, edges, the film print (ADR-0047) ----
// The old "Colour grade" row (grade v1: extra contrast / saturation) was archived 2026-10-14 (human): developer tools only.

static UiRow g_uiImageRows[] = {
    { "tone_curve", "Tone curve",
        "How bright light is fitted to your screen. Filmic (Gran Turismo's curve) keeps colour in bright highlights and "
        "deepens blacks.", "none", kUiGameFilmic, 2, 1,
        [](void) -> int { return g_toneProbe; },
        [](void) -> int { return g_toneLive == 0 ? 0 : (g_toneLive == 1 && g_toneCurve == 1 ? 1 : -1); },
        [](int v) {
            g_toneLive = (v && tone_armed()) ? 1 : 0;   // 0 = Fox's curve (GI, fog and water keep working)
            g_toneCurve = v ? 1 : g_toneCurve;
        },
        NULL, NULL, NULL, 0, "TONE AND ANTI-ALIASING" },
    { "anti_aliasing", "Anti-aliasing",
        "Smooths jagged edges on fences, wires and leaves. Game: the original FXAA. SMAA: sharper. DLAA: NVIDIA RTX cards, "
        "the cleanest.", "low", kUiAa, 3, 2,
        [](void) -> int { return g_smaaEnable || g_dlaaEnable; },
        [](void) -> int { return g_dlaaLive ? 2 : (g_smaaLive ? 1 : 0); },
        [](int v) {
            g_smaaLive = (v == 1 && g_smaaEnable) ? 1 : 0;
            g_dlaaLive = (v == 2 && g_dlaaEnable) ? 1 : 0;
        },
        NULL,
        [](int v) -> int { return v == 0 || (v == 1 && g_smaaEnable) || (v == 2 && g_dlaaEnable); },
        NULL, 0 },
    { "film_print", "Filter",
        "A look over the whole image. 80s MOVIE: the filter Kojima wanted for MGSV and had to cut in 2014, his \"80s movie "
        "filter\" or \"Apocalypse Now filter\" (the full-screen effect was too heavy for the consoles of the time). The game "
        "is shown as if shot on Eastman Color Negative 5247, the film Vittorio Storaro shot Apocalypse Now on, and "
        "projected from a Kodak 2383 cinema print, built from Kodak's published measurements. E3 2013: the colours of the "
        "June 2013 demo, before the release's warm desert tint: neutral light, deeper blue skies, a little more contrast. "
        "The game's own colour grade for each area stays under both.", "low", kUiFilter, 3, -1,
        [](void) -> int { return film_available(); },
        [](void) -> int { return film_filter_get(); },
        [](int v) { film_filter_set(v); },
        NULL, NULL, NULL, 0, "FILTERS" },
    { "filter_intensity", "Intensity",
        "How strong the filter is. 80s MOVIE: Low is the soft print at half strength, Medium the soft print (open shadows, "
        "gentle colour), High the print as measured (deepest blacks, richest reds). E3 2013: how far the image goes "
        "toward the demo's look.", "none", kUiIntensity, 3, -1,
        [](void) -> int { return film_available(); },
        [](void) -> int { return film_intensity_get(); },
        [](int v) {
            film_intensity_set(v);
            ui_film_save_sliders();   // the film sliders this choice moved, so the next start does not undo it
        },
        NULL, NULL, NULL, 0, NULL, [](void) -> int { return film_filter_get() != 0; }, 24.0f },
    { "print_timing", "Print timing",
        "Film labs timed every scene of a print by hand. Auto does the same: each moment is printed about as bright as "
        "the game shows it, so nights stay dark and bright days are not blown out. Fixed: one exposure for everything, "
        "as the negative was shot (dark scenes get much darker). 80s MOVIE only.", "none", kUiFixedAuto, 2, -1,
        [](void) -> int { return film_available(); },
        [](void) -> int { return g_filmTiming ? 1 : 0; },
        [](int v) { g_filmTiming = v ? 1 : 0; },
        NULL, NULL, NULL, 0, NULL, [](void) -> int { return g_filmOn ? 1 : 0; }, 24.0f },
    { "halation", "Halation",
        "The soft red-orange glow film gives around bright lights, fire and the sun: light that passes the film, bounces "
        "off its base and exposes the red layer a second time. 5247 had a black backing that kept it subtle. 80s "
        "MOVIE only.", "low", kUiOffOn, 2, -1,
        [](void) -> int { return film_available(); },
        [](void) -> int { return g_filmHalOn ? 1 : 0; },
        [](int v) { g_filmHalOn = v ? 1 : 0; },
        NULL, NULL, NULL, 0, NULL, [](void) -> int { return g_filmOn ? 1 : 0; }, 24.0f },
    { "film_grain", "Film grain",
        "A fine moving texture over the image. Fine: brightness only, pixel-fine and new every frame, like The Last of "
        "Us Part II; strongest in the mid-tones, faint in highlights and deep shadow. Film: the real 35 mm grain of the "
        "5247 stock, coloured and clumped, changing 24 times a second like a projected film; much stronger. Drawn after "
        "anti-aliasing so it stays sharp, and under the HUD. 80s MOVIE only.", "low", kUiGrain, 3, -1,
        [](void) -> int { return film_available(); },
        [](void) -> int { return g_filmGrainOn ? 1 + (g_filmGrainStyle ? 1 : 0) : 0; },
        [](int v) {
            g_filmGrainOn = v > 0 ? 1 : 0;
            g_filmGrainStyle = v == 2 ? 1 : 0;
        },
        NULL, NULL, NULL, 0, NULL, [](void) -> int { return g_filmOn ? 1 : 0; }, 24.0f },
    // HAIR (ADR-0048 / 0049 / 0052): archived 2026-10-17, in the developer tools only (mgsvcs_hairgroom.h hair_menu_section)
    { "dof_bright_bokeh", "Bright bokeh",
        "Cutscenes blur their backgrounds with real lens bokeh, but the game flattens every blurred light to the brightness "
        "of white, so lamps and glints behind a character become dull grey discs. On lets them keep their real brightness "
        "(the game's own feature, shipped switched off). Most visible on small lights at night. Cutscenes only.",
        "none", kUiOffOn, 2, -1,
        [](void) -> int { return dof_armed() && !g_dofPsFailed; },
        [](void) -> int { return g_dofHdr ? 1 : 0; },
        [](int v) { g_dofHdr = v ? 1 : 0; },
        NULL, NULL, NULL, 0, "CUTSCENE LENS" },
    { "dof_oval_bokeh", "Oval bokeh",
        "An anamorphic film lens squeezes the picture sideways, so its out-of-focus lights come out as tall ovals instead "
        "of circles: a classic widescreen-movie look. On stretches the cutscene bokeh into ovals of the same brightness. "
        "Shows in close-ups, where the background is blurred. Cutscenes only.",
        "none", kUiOffOn, 2, -1,
        [](void) -> int { return dof_armed() && !g_dofVsFailed; },
        [](void) -> int { return g_dofOval ? 1 : 0; },
        [](int v) { g_dofOval = v ? 1 : 0; },
        NULL, NULL, NULL, 0 },
};

static UiSlider g_uiImageAdv[] = {
    { "film_strength", "Film strength", "Film print: 0 shows the game's image, 1 the full film print.", &g_filmStrength,
        0.0f, 1.0f, "%.2f", 0, 0.0f, "80s MOVIE FILTER" },
    { "film_exposure", "Film exposure", "Film print: camera exposure on the negative, in stops. Higher is brighter.",
        &g_filmExposure, -2.0f, 2.0f, "%+.2f", 0, 0.0f },
    { "film_flash", "Shadow flashing", "Film print: a faint even exposure of the negative, as 1970s cinematographers did "
        "to see into the shadows. 0 is the stock as it is; higher lifts the darkest parts.", &g_filmFlash, 0.0f, 0.4f, "%.2f",
        0, 0.0f },
    { "film_saturation", "Film saturation", "Film print: how strongly the negative's colour layers push each other apart. "
        "0.22 is 5247-like; 0 is flat, higher is richer.", &g_filmInterlayer, 0.0f, 0.6f, "%.2f", 0, 0.0f },
    { "print_contrast", "Print contrast", "Film print: 1 is Kodak 2383 as measured. Lower keeps more detail in the "
        "shadows, higher is harder.", &g_filmPrintContrast, 0.6f, 1.3f, "%.2f", 0, 0.0f },
    { "printer_red", "Printer light red", "Film print: the lab's red light, in printer points (as prints were colour "
        "corrected). +1 point = a little less red on screen (more cyan).", &g_filmPointR, -12.0f, 12.0f, "%+.1f", 0, 0.0f },
    { "printer_green", "Printer light green", "Film print: the lab's green light, in printer points. +1 point = a little "
        "less green on screen (more magenta).", &g_filmPointG, -12.0f, 12.0f, "%+.1f", 0, 0.0f },
    { "printer_blue", "Printer light blue", "Film print: the lab's blue light, in printer points. +1 point = a little less "
        "blue on screen (more yellow, warmer); -1 = cooler.", &g_filmPointB, -12.0f, 12.0f, "%+.1f", 0, 0.0f },
    { "halation_strength", "Halation strength", "Halation: how much light comes back as glow. 0.015 is a stock with an "
        "anti-halation backing like 5247; 0.04 and up looks like film without one.", &g_filmHalStrength, 0.0f, 0.06f, "%.3f",
        0, 0.0f },
    { "grain_amount", "Grain amount", "Film grain strength, on top of the Fine or Film choice: 1 is the default; 2 to 3 "
        "looks like a fast or pushed stock.", &g_filmGrainAmount, 0.0f, 3.0f, "%.2f", 0, 0.0f },
    { "game_contrast_kept", "Game contrast kept", "Film print: 0 = only the game's colours are kept and the film makes all "
        "the contrast (the accurate look); 1 = the game's own contrast curve is added on top (harder).", &g_filmFoxContrast,
        0.0f, 1.0f, "%.2f", 0, 0.0f },
    // HAIR sliders: archived 2026-10-17 with the rows (developer tools)
    { "dof_hdr_cap", "Bokeh brightness cap", "Bright bokeh: the brightest a blurred light can get, in multiples of white. "
        "Lower it if blurred lights turn into blown-out blobs.", &g_dofCap, 1.0f, 32.0f, "%.1f", 0, 0.0f, "CUTSCENE LENS" },
    { "dof_squeeze", "Oval squeeze", "Oval bokeh: height of a blurred light divided by its width. 1.33 to 2 is typical "
        "of anamorphic lenses.", &g_dofSqueeze, 1.0f, 3.0f, "%.2f", 0, 0.0f },
};

// ---- GAMEPLAY: the hitmarker (ADR-0046) ----

static UiRow g_uiGameplayRows[] = {
    { "hitmarker", "Hitmarker",
        "An X at the crosshair when your shots land. White: a hit. Red: a kill. Blue: knocked out. A gold ring flying "
        "out: a headshot. Starts at the next mission start or checkpoint load.", "none", kUiOffOn, 2, -1,
        NULL,
        [](void) -> int { return g_hmMarkerEnable ? 1 : 0; },
        [](int v) { g_hmMarkerEnable = v ? 1 : 0; },
        [](void) -> const char* {
            // the Lua bridge is only installed at start-up when the hitmarker (or its log) was on
            return g_hmMarkerEnable && g_hlSitesPatched == 0 ? "Restart the game to start the hitmarker." : nullptr;
        },
        NULL, NULL, 0, "HITMARKER" },
    { "buddy_dog", "Buddy dog",
        "Which dog comes when you take D-Dog on a mission: D-Dog, or the Ridgeback (the Ground Zeroes guard dog, cut "
        "from this game). Same orders, spotting and attacks. Takes effect the next time the dog is deployed. D-Dog's "
        "suits stay yours; the Ridgeback wears none.", "none", kUiDogNames, 2, -1,
        NULL,
        [](void) -> int { return g_dogChoice; },
        [](int v) { dog_set_choice(v); },
        [](void) -> const char* {
            if (!g_dogEnable)
            {
                return "Off in mgsvcs.ini ([ridgeback] enable = 0).";
            }
            if (dog_table() == NULL)
            {
                return "Not available on this game version.";
            }
            if (!dog_pack_installed())
            {
                return "Install the Ridgeback pack with SnakeBite first.";
            }
            return g_dogChoice ? "Redeploy the dog (or start a mission) to see the Ridgeback." : nullptr;
        },
        [](int v) -> int { return v == 0 || (g_dogEnable && dog_table() != NULL && dog_pack_installed()); },
        NULL, 0, "BUDDY" },
};

static UiSlider g_uiGameplayAdv[] = {
    { "hitmarker_size", "Hitmarker size", "1 is the standard size at any resolution; 1.5 is half again as big.", &g_hmSize,
        0.5f, 2.0f, "%.2f", 0, 1.0f, "HITMARKER" },
    { "hitmarker_opacity", "Hitmarker opacity", "How solid the marker is. 1 is fully solid.", &g_hmOpacity, 0.2f, 1.0f,
        "%.2f", 0, 1.0f },
};

// ---- SYSTEM: compare, photo mode, reset, developer tools ----

static void ui_reset_everything(void);
static int ui_arm(int id);
static int ui_is_armed(int id);

static UiRow g_uiSystemRows[] = {
    { NULL, "Original game look",
        "On: everything this mod changes is switched off, to compare with the original game. Switch it off again to get "
        "your settings back. Not saved.", "none", kUiOffOn, 2, -1,
        NULL,
        [](void) -> int { return g_menuAllOff ? 1 : 0; },
        [](int v) { menu_set_all_off(v); },
        NULL, NULL, NULL, 0, "COMPARE" },
    { "status_text", "Corner status text",
        "A small line in the corner of the screen naming which effects are on.", "none", kUiOffOn, 2, -1,
        NULL,
        [](void) -> int { return g_statusHud ? 1 : 0; },
        [](int v) { g_statusHud = v ? 1 : 0; },
        NULL, NULL, NULL, 0 },
    { NULL, "Photo mode",
        "A free camera to frame and take shots, with time of day, weather and lens controls. You can also press Delete "
        "during play.", "none", kUiAction, 1, -1,
        [](void) -> int { return g_photoEnable; },
        [](void) -> int { return 0; },
        [](int) { photo_toggle(); },
        NULL, NULL,
        [](void) -> const char* { return g_photoActive ? "LEAVE" : "OPEN"; }, 0, "TOOLS" },
    { NULL, "Developer tools",
        "Every switch, debug view, measurement and archived experiment, in a second window. Shortcut: D.", "none",
        kUiAction, 1, -1,
        [](void) -> int { return g_uiDeveloper; },
        [](void) -> int { return 0; },
        [](int) { g_uiDevOpen = !g_uiDevOpen; },
        NULL, NULL,
        [](void) -> const char* { return g_uiDevOpen ? "CLOSE" : "OPEN"; }, 0 },
    { NULL, "Reset everything",
        "Returns every option, on these pages and in the developer tools, to the shipped defaults. Press twice.", "none",
        kUiAction, 1, -1,
        NULL,
        [](void) -> int { return 0; },
        [](int) {
            if (ui_arm(1000))   // the first press arms it for 3 s
            {
                ui_reset_everything();
            }
        },
        NULL, NULL,
        [](void) -> const char* { return ui_is_armed(1000) ? "PRESS AGAIN" : "PRESS"; }, 0, "RESET" },
};

// WORLD (2026-10-17, human: footprints in the menu with real depth on or off; ADR-0043)
static UiRow g_uiWorldRows[] = {
    { NULL, "Footprints",
        "Everything that moves presses the soft ground it touches: boots, hooves, tyres, a body lying in the dirt. The "
        "prints stay where they were made and fade slowly; sand and mud take deep prints, rock and roads none.", "low",
        kUiOffOn, 2, 1,
        [](void) -> int { return ground_armed(); },
        [](void) -> int { return g_groundOn ? 1 : 0; },
        [](int v) {
            g_groundOn = v ? 1 : 0;
            ini_set_int("ground", "footprints", g_groundOn);   // the footprints' own saved switch ([ground] footprints)
        },
        [](void) -> const char* { return g_gFailed ? "The footprints failed to start (see mgsvcs_core.log)." : nullptr; },
        NULL, NULL, 1, "FOOTPRINTS" },
    { NULL, "Real depth",
        "On: the ground itself is reshaped where there are prints, so they have real depth, cast shadows and Snake's feet "
        "sink in. Off: the prints are painted into the ground's shading only (lighter on the graphics card).", "low",
        kUiOffOn, 2, 1,
        [](void) -> int { return ground_armed() && !g_gTessFailed; },
        [](void) -> int { return g_gTess ? 1 : 0; },
        [](int v) {
            g_gTess = v ? 1 : 0;
            ini_set_int("ground", "tessellation", g_gTess);
        },
        NULL, NULL, NULL, 1, NULL,
        [](void) -> int { return g_groundOn ? 1 : 0; }, 24.0f },
    // ADR-0054 amendment 2 (2026-10-20, human: "Ground Detail an on/off switch; when on, below it the technique (pom or
    // tessellation) and intensity"). Off by default, the ENHANCED preset leaves all three alone (one new layer at a time).
    // Saved as [ui] keys; [ground] relief / relief_tech / relief_strength are kept in step for the developer tools.
    { "ground_detail", "Ground detail",
        "Sand ripples, ruts, stones and rock plates in the ground near you, rebuilt from the shapes the ground's own textures "
        "already describe (no texture is changed). Works with footprints off.", "medium",
        kUiOffOn, 2, -1,
        [](void) -> int { return ground_armed() && !g_gReliefFailed; },
        [](void) -> int { return g_gRelief ? 1 : 0; },
        [](int v) {
            g_gRelief = v ? g_gReliefTech : 0;
            ini_set_int("ground", "relief", g_gRelief);
        },
        [](void) -> const char* {
            return g_gRelief == 2 && g_gPomFailed ? "The POM shaders failed to load (see mgsvcs_core.log)." :
                (g_gRelief == 1 && g_gTessFailed ? "The tessellation shaders failed to load (see mgsvcs_core.log)." : nullptr);
        },
        NULL, NULL, 0, "GROUND DETAIL" },
    { "ground_detail_tech", "Technique",
        "POM (parallax occlusion): the ground's picture is shifted so it looks carved; its shape stays flat, so nothing floats "
        "or sinks, and it is lighter on the graphics card. TESSELLATION: the ground itself is reshaped into small triangles, "
        "with real outlines and contact shading; roads stay flat.", "medium",
        kUiReliefTech, 2, -1,
        [](void) -> int { return ground_armed() && !g_gReliefFailed; },
        [](void) -> int { return g_gReliefTech == 2 ? 0 : 1; },
        [](int v) {
            g_gReliefTech = v ? 1 : 2;
            if (g_gRelief) g_gRelief = g_gReliefTech;
            ini_set_int("ground", "relief_tech", g_gReliefTech);
            ini_set_int("ground", "relief", g_gRelief);
        },
        NULL,
        [](int v) -> int { return v ? !g_gTessFailed : !g_gPomFailed; },
        NULL, 1, NULL, [](void) -> int { return g_gRelief ? 1 : 0; }, 24.0f },
    { "ground_detail_intensity", "Intensity",
        "How deep the shapes are. Medium is the depth the ground's textures describe (sand ripples about 2 cm, rock plates "
        "up to about 10 cm); Low is half of that, High about one and a half times.", "none",
        kUiIntensity, 3, -1,
        [](void) -> int { return ground_armed() && !g_gReliefFailed; },
        [](void) -> int {
            for (int k = 0; k < 3; ++k)
            {
                if (fabsf(g_gReliefStrength - kUiReliefIntensity[k]) < 0.05f) return k;
            }
            return -1;   // set in the developer tools: CUSTOM
        },
        [](int v) { g_gReliefStrength = kUiReliefIntensity[v < 0 ? 1 : (v > 2 ? 2 : v)]; },
        NULL, NULL, NULL, 1, NULL, [](void) -> int { return g_gRelief ? 1 : 0; }, 24.0f },
    // ADR-0062 W5 (2026-10-24, human: "Add that to the menu, with a wip tag/note"): the wall relief, work in progress. Off
    // by default, the ENHANCED preset leaves it alone. Saved as [ui] keys; [wall_relief] visual / strength kept in step
    // for the developer tools (NOW TESTING > Wall relief).
    { "wall_detail", "3D Walls (WIP)",
        "WORK IN PROGRESS. The brick, stone and mud-plaster walls of villages and outposts get depth: the bricks stand out "
        "and hide the mortar as you walk past, rebuilt from the shapes the walls' own textures describe (no texture is "
        "changed). Not finished yet: 74 wall textures are covered so far, the mortar can smear when you look along a wall, "
        "and the cost on the graphics card is not measured.", "medium",
        kUiOffOn, 2, -1,
        [](void) -> int { return g_wrEnable && g_wrLoaded != -1; },
        [](void) -> int { return g_wrVisual ? 1 : 0; },
        [](int v) {
            g_wrVisual = v ? 1 : 0;
            ini_set_int("wall_relief", "visual", g_wrVisual);
        },
        [](void) -> const char* {
            for (int k = 0; k < (int)WR_PS_KINDS; ++k)
            {
                if (g_wrPatchState[k] == -1) return "A wall shader could not be rebuilt (see mgsvcs_core.log): those walls stay flat.";
            }
            return g_wrGpuState == -1 ? "The wall heights could not be made (see mgsvcs_core.log)." : nullptr;
        },
        NULL, NULL, 0, "3D WALLS (WIP)" },
    { "wall_detail_intensity", "Intensity",
        "How deep the bricks and stones are. Medium is the depth the walls' textures describe; Low is half of that, High "
        "about one and a half times.", "none",
        kUiIntensity, 3, -1,
        [](void) -> int { return g_wrEnable && g_wrLoaded != -1; },
        [](void) -> int {
            for (int k = 0; k < 3; ++k)
            {
                if (fabsf(g_wrStrength - kUiReliefIntensity[k]) < 0.05f) return k;
            }
            return -1;   // set in the developer tools: CUSTOM
        },
        [](int v) {
            g_wrStrength = kUiReliefIntensity[v < 0 ? 1 : (v > 2 ? 2 : v)];
            ini_set_float("wall_relief", "strength", g_wrStrength);
        },
        NULL, NULL, NULL, 1, NULL, [](void) -> int { return g_wrVisual ? 1 : 0; }, 24.0f },
};

static UiPage g_uiPages[] = {
    { "LIGHT", "LIGHTING", 1, 1, g_uiLightRows, UI_N(g_uiLightRows), g_uiLightAdv, UI_N(g_uiLightAdv) },
    { "ATMOSPHERE", "ATMOSPHERE", 1, 1, g_uiAtmoRows, UI_N(g_uiAtmoRows), g_uiAtmoAdv, UI_N(g_uiAtmoAdv) },
    { "WATER", "WATER", 0, 1, g_uiWaterRows, UI_N(g_uiWaterRows), NULL, 0 },
    { "WORLD", "WORLD", 0, 1, g_uiWorldRows, UI_N(g_uiWorldRows), NULL, 0 },
    { "IMAGE", "IMAGE", 1, 1, g_uiImageRows, UI_N(g_uiImageRows), g_uiImageAdv, UI_N(g_uiImageAdv) },
    { "GAMEPLAY", "GAMEPLAY", 0, 1, g_uiGameplayRows, UI_N(g_uiGameplayRows), g_uiGameplayAdv, UI_N(g_uiGameplayAdv) },
    { "SYSTEM", "SYSTEM", 0, 0, g_uiSystemRows, UI_N(g_uiSystemRows), NULL, 0 },
};
static const int kUiPageCount = UI_N(g_uiPages);

// ---- logic ----

static int ui_avail(const UiRow* r)
{
    return r->avail == NULL || r->avail();
}

static int ui_choice_ok(const UiRow* r, int v)
{
    return r->ok == NULL || r->ok(v);
}

// The ENHANCED choice of a row: its best, or the next lower one that is possible here.
static int ui_best(const UiRow* r)
{
    for (int v = r->best; v > 0; --v)
    {
        if (ui_choice_ok(r, v))
        {
            return v;
        }
    }
    return 0;
}

static void ui_note_save(int ok)
{
    g_uiSaveFailed = ok ? 0 : 1;
}

static void ui_save_row(const UiRow* r)
{
    if (r->key != NULL)
    {
        ui_note_save(ini_set_int("ui", r->key, r->get()));
    }
}

static void ui_save_slider(const UiSlider* sl)
{
    int ok = ini_set_float("ui", sl->key, *sl->v);
    for (int i = 0; i < kMenuFloatCount; ++i)
    {
        if (g_menuFloats[i].value == sl->v)   // the developer tools' own key too, so both show the same after a restart
        {
            ok &= ini_set_float(g_menuFloats[i].section, g_menuFloats[i].key, *sl->v);
        }
    }
    ui_note_save(ok);
    if (sl->aoDirty)
    {
        g_menuAoDirty = 1;
    }
}

// Image > Intensity moves film sliders (strength, flashing, saturation, print contrast): save them with the choice,
// or the slider values saved earlier would undo it at the next start (sliders are applied after rows).
static void ui_film_save_sliders(void)
{
    for (int k = 0; k < UI_N(g_uiImageAdv); ++k)
    {
        const UiSlider* sl = &g_uiImageAdv[k];
        if (sl->v == &g_filmStrength || sl->v == &g_filmFlash || sl->v == &g_filmInterlayer || sl->v == &g_filmPrintContrast)
        {
            ui_save_slider(sl);
        }
    }
}

static void ui_set_row(UiRow* r, int v)
{
    if (r->get() != v || r->count == 1)
    {
        r->set(v);
        ui_save_row(r);
    }
}

static void ui_step_row(UiRow* r, int dir)
{
    if (!ui_avail(r))
    {
        return;
    }
    if (r->count == 1)
    {
        r->set(0);   // an action
        return;
    }
    const int cur = r->get();
    int v = cur;
    for (int k = 0; k < r->count; ++k)
    {
        v = v < 0 ? (dir > 0 ? 0 : r->count - 1) : (v + dir + r->count) % r->count;
        if (ui_choice_ok(r, v))
        {
            break;
        }
    }
    if (v != cur && ui_choice_ok(r, v))
    {
        ui_set_row(r, v);
    }
}

static int ui_preset_get(const UiPage* pg)
{
    int any = 0;
    int allGame = 1;
    int allBest = 1;
    for (int i = 0; i < pg->nRows; ++i)
    {
        const UiRow* r = &pg->rows[i];
        if (r->best < 0 || r->count < 2 || !ui_avail(r))
        {
            continue;
        }
        const int v = r->get();
        any = 1;
        allGame &= v == 0;
        allBest &= v == ui_best(r);
    }
    return !any ? -1 : (allGame ? 0 : (allBest ? 1 : -1));
}

static void ui_preset_set(UiPage* pg, int v)
{
    for (int i = 0; i < pg->nRows; ++i)
    {
        UiRow* r = &pg->rows[i];
        if (r->best >= 0 && r->count >= 2 && ui_avail(r))
        {
            ui_set_row(r, v == 0 ? 0 : ui_best(r));
        }
    }
}

static void ui_reset_page(UiPage* pg)
{
    for (int i = 0; i < pg->nRows; ++i)
    {
        UiRow* r = &pg->rows[i];
        if (r->count >= 2 && r->def >= 0 && ui_avail(r) && r->key != NULL)
        {
            ui_set_row(r, r->def);
        }
    }
    for (int k = 0; k < pg->nAdv; ++k)
    {
        *pg->adv[k].v = pg->adv[k].def;
        ui_save_slider(&pg->adv[k]);
    }
}

// System > Reset everything: the developer tools' reset (shipped defaults), then every row and slider back to how the INI
// started them, and every [ui] key cleared so nothing of ours is applied at the next start.
static void ui_reset_everything(void)
{
    menu_reset(NULL);
    if (g_waterOcean < kWaterOceanCount)
    {
        water_apply_ocean_preset(g_waterOcean);
    }
    int ok = 1;
    for (int p = 0; p < kUiPageCount; ++p)
    {
        UiPage* pg = &g_uiPages[p];
        for (int i = 0; i < pg->nRows; ++i)
        {
            UiRow* r = &pg->rows[i];
            if (r->key != NULL)
            {
                if (r->def >= 0 && ui_avail(r))
                {
                    r->set(r->def);
                }
                ok &= ini_set_value("ui", r->key, "-1");
            }
        }
        for (int k = 0; k < pg->nAdv; ++k)
        {
            *pg->adv[k].v = pg->adv[k].def;
            ok &= ini_set_value("ui", pg->adv[k].key, "");
            if (pg->adv[k].aoDirty)
            {
                g_menuAoDirty = 1;
            }
        }
    }
    ui_note_save(ok);
}

// One value of [ui] in an INI text: 1 when found and not empty.
static int ui_ini_value(const char* src, const char* key, char* out, size_t outSize)
{
    const char* sec = strstr(src, "[ui]");
    if (sec == NULL)
    {
        return 0;
    }
    const size_t keyLen = strlen(key);
    for (const char* p = strchr(sec, '\n'); p != NULL; p = strchr(p + 1, '\n'))
    {
        const char* q = p + 1;
        while (*q == ' ' || *q == '\t')
        {
            ++q;
        }
        if (*q == '[')
        {
            return 0;   // next section
        }
        if (_strnicmp(q, key, keyLen) != 0)
        {
            continue;
        }
        const char* r = q + keyLen;
        while (*r == ' ' || *r == '\t')
        {
            ++r;
        }
        if (*r != '=')
        {
            continue;
        }
        ++r;
        while (*r == ' ' || *r == '\t')
        {
            ++r;
        }
        size_t n = 0;
        while (r[n] != 0 && r[n] != '\r' && r[n] != '\n' && r[n] != ';' && n + 1 < outSize)
        {
            out[n] = r[n];
            ++n;
        }
        while (n > 0 && (out[n - 1] == ' ' || out[n - 1] == '\t'))
        {
            --n;
        }
        out[n] = 0;
        return n > 0;
    }
    return 0;
}

// End of load_config: remember how the INI started every row and slider (for the resets), then apply [ui].
static void ui_load_apply(void)
{
    for (int p = 0; p < kUiPageCount; ++p)
    {
        UiPage* pg = &g_uiPages[p];
        for (int i = 0; i < pg->nRows; ++i)
        {
            pg->rows[i].def = pg->rows[i].get();
        }
        for (int k = 0; k < pg->nAdv; ++k)
        {
            pg->adv[k].def = *pg->adv[k].v;
        }
    }
    char* src = read_whole_file("mgsvcs.ini");
    if (src == NULL)
    {
        return;
    }
    char val[64];
    int applied = 0;
    if (ui_ini_value(src, "developer_tools", val, sizeof(val)))
    {
        g_uiDeveloper = atoi(val) != 0 ? 1 : 0;
    }
    for (int p = 0; p < kUiPageCount; ++p)
    {
        UiPage* pg = &g_uiPages[p];
        for (int i = 0; i < pg->nRows; ++i)
        {
            UiRow* r = &pg->rows[i];
            if (r->key != NULL && r->count >= 2 && ui_ini_value(src, r->key, val, sizeof(val)))
            {
                // a choice saved past the end (an option retired since, e.g. VOLUMETRIC fog 2026-10-19) takes the last one
                int v = atoi(val);
                v = v >= r->count ? r->count - 1 : v;
                if (v >= 0 && v < r->count && ui_choice_ok(r, v))
                {
                    r->set(v);
                    ++applied;
                }
            }
        }
        for (int k = 0; k < pg->nAdv; ++k)
        {
            UiSlider* sl = &pg->adv[k];
            if (ui_ini_value(src, sl->key, val, sizeof(val)))
            {
                float f = (float)atof(val);
                *sl->v = f < sl->lo ? sl->lo : (f > sl->hi ? sl->hi : f);
                ++applied;
            }
        }
    }
    free(src);
    char line[96];
    sprintf_s(line, sizeof(line), "mgsvcs_core: menu: %d saved choices applied from [ui]; developer tools %s", applied,
        g_uiDeveloper ? "available" : "hidden");
    log_core(line);
}

// ---- drawing ----

enum
{
    UI_PRESET,
    UI_ROW,
    UI_ADV,
    UI_SLIDER,
    UI_RESET
};

struct UiItem
{
    int type;
    int i;
};

static int ui_arm(int id)
{
    if (g_uiArmed == id && GetTickCount() - g_uiArmTick < 3000)
    {
        g_uiArmed = -1;
        return 1;   // second press: do it
    }
    g_uiArmed = id;
    g_uiArmTick = GetTickCount();
    return 0;
}

static int ui_is_armed(int id)
{
    return g_uiArmed == id && GetTickCount() - g_uiArmTick < 3000;
}

// Act on an item: dir -1 / +1 = left / right, 0 = enter / click.
static void ui_activate(UiPage* pg, const UiItem& it, int dir)
{
    if (it.type == UI_PRESET)
    {
        int v = ui_preset_get(pg);
        v = v < 0 ? (dir < 0 ? 0 : 1) : (dir == 0 ? 1 - v : (v + dir + 2) % 2);
        ui_preset_set(pg, v);
    }
    else if (it.type == UI_ROW)
    {
        ui_step_row(&pg->rows[it.i], dir < 0 ? -1 : 1);
    }
    else if (it.type == UI_ADV)
    {
        g_uiAdvOpen = !g_uiAdvOpen;
    }
    else if (it.type == UI_SLIDER && dir != 0)
    {
        UiSlider* sl = &pg->adv[it.i];
        float f = *sl->v + (sl->hi - sl->lo) * 0.02f * (float)dir;
        *sl->v = f < sl->lo ? sl->lo : (f > sl->hi ? sl->hi : f);
        ui_save_slider(sl);
    }
    else if (it.type == UI_RESET)
    {
        if (ui_arm(2000 + g_uiPage))
        {
            ui_reset_page(pg);
        }
    }
}

// One row frame: background (white cursor bar when selected, the game's grey otherwise) and the label. Returns the colour
// for the rest of the row's text.
static ImU32 ui_row_frame(ImDrawList* dl, ImVec2 p, float w, float h, float s, int selected, int enabled, float indent,
    const char* label)
{
    const ImVec4 bg = selected ? kSysCursor : kSysFrameGrey;
    dl->AddRectFilled(p, ImVec2(p.x + w, p.y + h), ImGui::GetColorU32(bg));
    const ImU32 col = selected ? IM_COL32(0, 0, 0, enabled ? 235 : 120) :
        ImGui::GetColorU32(enabled ? kSysTxt : kSysTxtDim);
    const float fs = ImGui::GetFontSize();
    dl->AddText(ImGui::GetFont(), fs, ImVec2(p.x + (10.0f + indent) * s, p.y + (h - fs) * 0.5f), col, label);
    return col;
}

// The value of a choice row: < VALUE > on the right, or the plain text of an action.
static void ui_row_value(ImDrawList* dl, ImVec2 p, float w, float h, float s, ImU32 col, const char* text, int arrows)
{
    const float fs = ImGui::GetFontSize();
    const float vw = 200.0f * s;
    const float x0 = p.x + w - vw;
    const float x1 = p.x + w - 12.0f * s;
    const float cy = p.y + h * 0.5f;
    const float t = h * 0.2f;
    const ImVec2 ts = ImGui::CalcTextSize(text);
    if (arrows)
    {
        dl->AddTriangleFilled(ImVec2(x0 + t * 1.6f, cy - t), ImVec2(x0 + t * 1.6f, cy + t), ImVec2(x0, cy), col);
        dl->AddTriangleFilled(ImVec2(x1 - t * 1.6f, cy - t), ImVec2(x1 - t * 1.6f, cy + t), ImVec2(x1, cy), col);
        dl->AddText(ImGui::GetFont(), fs, ImVec2((x0 + x1 - ts.x) * 0.5f, p.y + (h - fs) * 0.5f), col, text);
    }
    else
    {
        dl->AddText(ImGui::GetFont(), fs, ImVec2(x1 - ts.x, p.y + (h - fs) * 0.5f), col, text);
    }
}

// The section a row or slider is in: the title on it, or on the nearest one above that has one.
static const char* ui_row_section(const UiPage* pg, int i)
{
    for (; i >= 0; --i)
    {
        if (pg->rows[i].section != NULL)
        {
            return pg->rows[i].section;
        }
    }
    return NULL;
}

static const char* ui_slider_section(const UiPage* pg, int k)
{
    for (; k >= 0; --k)
    {
        if (pg->adv[k].section != NULL)
        {
            return pg->adv[k].section;
        }
    }
    return NULL;
}

// A section title over a group of rows, level with the row frames (indent for the Advanced fold), and a thin line from
// it to the right edge. NULL = the line alone, which sets the page's own rows (Advanced, Reset this page) apart.
static void ui_section(const char* title, float s, float indent, int gap)
{
    ImDrawList* dl = ImGui::GetWindowDrawList();
    if (gap)
    {
        ImGui::Dummy(ImVec2(1.0f, 6.0f * s));
    }
    const ImVec2 p = ImGui::GetCursorScreenPos();
    const float w = ImGui::GetContentRegionAvail().x;
    if (title == NULL)
    {
        dl->AddLine(ImVec2(p.x, p.y + 2.0f * s), ImVec2(p.x + w, p.y + 2.0f * s), IM_COL32(255, 255, 255, 90), 1.0f);
        ImGui::Dummy(ImVec2(w, 4.0f * s));
        return;
    }
    const float fs = ImGui::GetFontSize() * 0.82f;
    const ImVec2 ts = ImGui::GetFont()->CalcTextSizeA(fs, FLT_MAX, 0.0f, title);
    const float x = p.x + indent * s;
    const float cy = p.y + ts.y * 0.5f + 1.0f * s;
    dl->AddText(ImGui::GetFont(), fs, ImVec2(x + 1.0f, p.y + 1.0f), IM_COL32(0, 0, 0, 120), title);   // drop shadow
    dl->AddText(ImGui::GetFont(), fs, ImVec2(x, p.y), ImGui::GetColorU32(kSysTxt), title);
    dl->AddLine(ImVec2(x + ts.x + 8.0f * s, cy), ImVec2(p.x + w, cy), IM_COL32(255, 255, 255, 90), 1.0f);
    ImGui::Dummy(ImVec2(w, ts.y + 2.0f * s));
}

// The game's chromatic title (mgsvcs_photo.h ph_title) and the page tabs under it, Q / E at either end like the
// shoulder-button hints of the game's menus.
static void ui_tabs(float s)
{
    ImDrawList* dl = ImGui::GetWindowDrawList();
    ImGui::TextDisabled("Q");
    ImGui::SameLine(0.0f, 14.0f * s);
    for (int p = 0; p < kUiPageCount; ++p)
    {
        const int cur = p == g_uiPage;
        ImGui::PushID(p);
        ImGui::PushStyleColor(ImGuiCol_Text, cur ? kSysTxt : kSysTxtDim);
        if (ImGui::Selectable(g_uiPages[p].tab, false, ImGuiSelectableFlags_None, ImGui::CalcTextSize(g_uiPages[p].tab)) &&
            !cur)
        {
            g_uiPage = p;
            g_uiSel = 0;
            g_uiAdvOpen = 0;
            g_uiSelScroll = 1;
        }
        ImGui::PopStyleColor();
        if (cur)
        {
            const ImVec2 a = ImGui::GetItemRectMin();
            const ImVec2 b = ImGui::GetItemRectMax();
            dl->AddLine(ImVec2(a.x, b.y + 2.0f * s), ImVec2(b.x, b.y + 2.0f * s), ImGui::GetColorU32(kSysTxt), 1.0f);
        }
        ImGui::PopID();
        ImGui::SameLine(0.0f, 16.0f * s);
    }
    ImGui::TextDisabled("E");
    ImGui::Dummy(ImVec2(1.0f, 6.0f * s));
}

static void ui_draw(void)
{
    ImGuiIO& io = ImGui::GetIO();
    const float s = ImGui::GetFontSize() / 17.0f;
    const int frame = ImGui::GetFrameCount();
    const int opened = frame != g_uiLastFrame + 1;
    g_uiLastFrame = frame;
    if (g_uiDevOpen && g_uiDeveloper)
    {
        menu_draw_ui();   // the developer tools, beside this menu
    }
    if (g_uiPage < 0 || g_uiPage >= kUiPageCount)
    {
        g_uiPage = 0;
    }
    UiPage* pg = &g_uiPages[g_uiPage];

    // the items of this page, in order
    UiItem items[48];
    int n = 0;
    if (pg->preset)
    {
        items[n++] = { UI_PRESET, 0 };
    }
    for (int i = 0; i < pg->nRows && n < 40; ++i)
    {
        if ((ui_avail(&pg->rows[i]) || g_uiDeveloper) && (pg->rows[i].shown == NULL || pg->rows[i].shown()))
        {
            items[n++] = { UI_ROW, i };
        }
    }
    if (pg->nAdv > 0)
    {
        items[n++] = { UI_ADV, 0 };
        for (int k = 0; g_uiAdvOpen && k < pg->nAdv && n < 46; ++k)
        {
            items[n++] = { UI_SLIDER, k };
        }
    }
    if (pg->resettable)
    {
        items[n++] = { UI_RESET, 0 };
    }
    g_uiSel = g_uiSel < 0 ? 0 : (g_uiSel >= n ? n - 1 : g_uiSel);

    const float width = 540.0f * s;
    const float maxH = io.DisplaySize.y - 72.0f * s;
    ImGui::SetNextWindowPos(ImVec2(48.0f * s, 36.0f * s), ImGuiCond_Always);
    ImGui::SetNextWindowSizeConstraints(ImVec2(width, 0.0f), ImVec2(width, maxH));
    if (opened)
    {
        ImGui::SetNextWindowFocus();
        g_uiSelScroll = 1;
    }
    ph_push_style(s);
    if (ImGui::Begin("MGSV-CS##ui", NULL,
            ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoCollapse |
            ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoNav |
            ImGuiWindowFlags_NoScrollbar))
    {
        // keys (only while this window has focus, so the developer tools keep theirs)
        if (ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows) && !io.WantTextInput)
        {
            if (ImGui::IsKeyPressed(ImGuiKey_Q, false) || ImGui::IsKeyPressed(ImGuiKey_E, false))
            {
                g_uiPage = (g_uiPage + (ImGui::IsKeyPressed(ImGuiKey_E, false) ? 1 : kUiPageCount - 1)) % kUiPageCount;
                g_uiSel = 0;
                g_uiAdvOpen = 0;
                g_uiSelScroll = 1;
                ImGui::End();
                ph_pop_style();
                return;   // the item list belongs to the old page; next frame draws the new one
            }
            if (ImGui::IsKeyPressed(ImGuiKey_UpArrow, true))
            {
                g_uiSel = (g_uiSel + n - 1) % n;
                g_uiSelScroll = 1;
            }
            if (ImGui::IsKeyPressed(ImGuiKey_DownArrow, true))
            {
                g_uiSel = (g_uiSel + 1) % n;
                g_uiSelScroll = 1;
            }
            if (ImGui::IsKeyPressed(ImGuiKey_LeftArrow, true))
            {
                ui_activate(pg, items[g_uiSel], -1);
            }
            if (ImGui::IsKeyPressed(ImGuiKey_RightArrow, true))
            {
                ui_activate(pg, items[g_uiSel], 1);
            }
            if (ImGui::IsKeyPressed(ImGuiKey_Enter, false) || ImGui::IsKeyPressed(ImGuiKey_Space, false))
            {
                ui_activate(pg, items[g_uiSel], 0);
            }
            if (g_uiDeveloper && ImGui::IsKeyPressed(ImGuiKey_D, false))
            {
                g_uiDevOpen = !g_uiDevOpen;
            }
        }

        ph_title(pg->title, s);
        ui_tabs(s);

        // the rows, under their section titles, in a region that scrolls when the page is taller than the screen
        // (the help box and footer stay in view)
        const float rowH = ImGui::GetFontSize() + 8.0f * s;
        const float vw = 200.0f * s;
        const int mouseMoved = io.MouseDelta.x != 0.0f || io.MouseDelta.y != 0.0f;
        const char* hTitle = "";
        const char* hText = "";
        const char* hCost = NULL;
        const char* hNote = NULL;
        const float listMax = maxH - ImGui::GetStyle().WindowPadding.y - ImGui::GetCursorPosY() - g_uiTailH;
        if (mouseMoved || io.MouseWheel != 0.0f)
        {
            g_uiSelScroll = 0;   // the mouse points and scrolls by itself
        }
        ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(10.0f * s, 3.0f * s));
        ImGui::PushStyleVar(ImGuiStyleVar_ScrollbarSize, 4.0f * s);
        ImGui::PushStyleVar(ImGuiStyleVar_ScrollbarRounding, 0.0f);
        ImGui::PushStyleColor(ImGuiCol_ScrollbarGrab, kSysTxtDim);
        ImGui::PushStyleColor(ImGuiCol_ScrollbarGrabHovered, kSysCursor);
        ImGui::PushStyleColor(ImGuiCol_ScrollbarGrabActive, kSysTxt);
        ImGui::SetNextWindowSizeConstraints(ImVec2(0.0f, 0.0f),
            ImVec2(FLT_MAX, listMax > rowH * 4.0f ? listMax : rowH * 4.0f));
        ImGui::PushID(g_uiPage);   // each page keeps its own scroll
        ImGui::BeginChild("##rows", ImVec2(0.0f, 0.0f), ImGuiChildFlags_AutoResizeY, ImGuiWindowFlags_NoNav);
        ImDrawList* dl = ImGui::GetWindowDrawList();
        const char* sec = NULL;   // the section of the item above
        for (int k = 0; k < n; ++k)
        {
            const UiItem& it = items[k];
            const int sel = k == g_uiSel;
            const float yTop = ImGui::GetCursorPosY();
            // a title where a section starts; a bare line before the page's own rows (Advanced, Reset this page)
            const char* itSec = it.type == UI_ROW ? ui_row_section(pg, it.i) :
                (it.type == UI_SLIDER ? ui_slider_section(pg, it.i) : NULL);
            if (itSec != NULL && (sec == NULL || strcmp(itSec, sec) != 0))
            {
                ui_section(itSec, s, it.type == UI_SLIDER ? 16.0f : 0.0f, k > 0);
            }
            else if (it.type == UI_ADV || (it.type == UI_RESET && k > 0 && items[k - 1].type != UI_ADV))
            {
                ui_section(NULL, s, 0.0f, 1);
            }
            sec = itSec;
            const ImVec2 p = ImGui::GetCursorScreenPos();
            const float w = ImGui::GetContentRegionAvail().x;
            ImGui::PushID(k);
            if (it.type == UI_SLIDER)
            {
                UiSlider* sl = &pg->adv[it.i];
                const ImU32 col = ui_row_frame(dl, p, w, rowH, s, sel, 1, 16.0f, sl->label);
                (void)col;
                ImGui::SetCursorScreenPos(ImVec2(p.x + w - vw - 4.0f * s, p.y + (rowH - ImGui::GetFrameHeight()) * 0.5f));
                ImGui::SetNextItemWidth(vw);
                ImGui::SliderFloat("##v", sl->v, sl->lo, sl->hi, sl->fmt);
                if (ImGui::IsItemDeactivatedAfterEdit())
                {
                    ui_save_slider(sl);
                }
                ImGui::SetCursorScreenPos(ImVec2(p.x, p.y + rowH));
                ImGui::Dummy(ImVec2(w, 0.0f));
                if (mouseMoved && ImGui::IsMouseHoveringRect(p, ImVec2(p.x + w, p.y + rowH)))
                {
                    g_uiSel = k;
                }
                if (sel)
                {
                    hTitle = sl->label;
                    hText = sl->help;
                }
            }
            else
            {
                ImGui::InvisibleButton("##row", ImVec2(w, rowH));
                const int clicked = ImGui::IsItemClicked(ImGuiMouseButton_Left);
                if (mouseMoved && ImGui::IsItemHovered())
                {
                    g_uiSel = k;
                }
                // click: left of the value's middle = previous, right of it (or on the label) = next
                const int dir = io.MousePos.x < p.x + w - vw * 0.5f - 6.0f * s && io.MousePos.x > p.x + w - vw ? -1 : 1;
                if (it.type == UI_PRESET)
                {
                    const int v = ui_preset_get(pg);
                    const ImU32 col = ui_row_frame(dl, p, w, rowH, s, sel, 1, 0.0f, "Preset");
                    ui_row_value(dl, p, w, rowH, s, col, v < 0 ? "CUSTOM" : kUiPreset[v], 1);
                    if (sel)
                    {
                        hTitle = "Preset";
                        hText = "Sets every option on this page at once. Game: as the original game. Enhanced: everything "
                            "on. Change any option afterwards and the preset shows CUSTOM.";
                        hCost = "the sum of the options";
                    }
                }
                else if (it.type == UI_ROW)
                {
                    UiRow* r = &pg->rows[it.i];
                    const int av = ui_avail(r);
                    const ImU32 col = ui_row_frame(dl, p, w, rowH, s, sel, av, r->indent, r->label);
                    if (r->count == 1)
                    {
                        ui_row_value(dl, p, w, rowH, s, col, !av ? "N/A" : (r->text != NULL ? r->text() : "PRESS"), 0);
                    }
                    else
                    {
                        const int v = r->get();
                        ui_row_value(dl, p, w, rowH, s, col, !av ? "OFF IN INI" : (v < 0 ? "CUSTOM" : r->values[v]), av);
                    }
                    if (sel)
                    {
                        hTitle = r->label;
                        hText = r->help;
                        hCost = r->cost;
                        hNote = !av ?
                            "Not available: switched off in mgsvcs.ini, or it failed to start (see mgsvcs_core.log)." :
                            (r->note != NULL ? r->note() : NULL);
                    }
                }
                else if (it.type == UI_ADV)
                {
                    const ImU32 col = ui_row_frame(dl, p, w, rowH, s, sel, 1, 0.0f, "Advanced");
                    ui_row_value(dl, p, w, rowH, s, col, g_uiAdvOpen ? "HIDE" : "SHOW", 0);
                    if (sel)
                    {
                        hTitle = "Advanced";
                        hText = "Strengths and distances for the options above. The defaults are tuned; change them only "
                            "for a different look.";
                    }
                }
                else if (it.type == UI_RESET)
                {
                    const ImU32 col = ui_row_frame(dl, p, w, rowH, s, sel, 1, 0.0f, "Reset this page");
                    ui_row_value(dl, p, w, rowH, s, col, ui_is_armed(2000 + g_uiPage) ? "PRESS AGAIN" : "PRESS", 0);
                    if (sel)
                    {
                        hTitle = "Reset this page";
                        hText = "Returns the options on this page to the shipped defaults. Press twice.";
                    }
                }
                if (clicked)
                {
                    g_uiSel = k;
                    ui_activate(pg, it, it.type == UI_ROW || it.type == UI_PRESET ? dir : 0);
                }
            }
            ImGui::PopID();
            if (sel && g_uiSelScroll)   // keep it (and its section title) in view, also when a longer help shrinks the rows
            {
                const float yBot = ImGui::GetCursorPosY();
                const float sy = ImGui::GetScrollY();
                const float vh = ImGui::GetWindowHeight();
                if (yTop < sy)
                {
                    ImGui::SetScrollY(yTop);
                }
                else if (yBot > sy + vh)
                {
                    ImGui::SetScrollY(yBot - vh);
                }
            }
        }
        ImGui::EndChild();
        ImGui::PopID();
        ImGui::PopStyleColor(3);
        ImGui::PopStyleVar(3);
        const float tailY0 = ImGui::GetCursorPosY();

        // the help box: what the selected option does, its cost, and what it needs
        ImGui::Dummy(ImVec2(1.0f, 6.0f * s));
        {
            const ImVec2 a = ImGui::GetCursorScreenPos();
            const float w = ImGui::GetContentRegionAvail().x;
            ImGui::GetWindowDrawList()->AddLine(a, ImVec2(a.x + w, a.y), IM_COL32(255, 255, 255, 200), 1.0f);
            ImGui::Dummy(ImVec2(w, 4.0f * s));
            const float y0 = ImGui::GetCursorPosY();
            ImGui::TextUnformatted(hTitle);
            ImGui::PushTextWrapPos(0.0f);
            ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1.0f, 1.0f, 1.0f, 0.75f));
            ImGui::TextUnformatted(hText);
            ImGui::PopStyleColor();
            if (hNote != NULL)
            {
                ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1.0f, 0.72f, 0.35f, 0.95f));
                ImGui::TextUnformatted(hNote);
                ImGui::PopStyleColor();
            }
            ImGui::PopTextWrapPos();
            if (hCost != NULL)
            {
                ImGui::TextDisabled("Cost: %s", hCost);
            }
            const float used = ImGui::GetCursorPosY() - y0;
            const float minH = ImGui::GetTextLineHeightWithSpacing() * 4.0f;
            if (used < minH)
            {
                ImGui::Dummy(ImVec2(1.0f, minH - used));
            }
        }

        // footer: keys, save state, developer tools
        ImGui::Separator();
        ImGui::TextDisabled("UP/DOWN select   LEFT/RIGHT change   Q/E page   INSERT close");
        if (g_uiSaveFailed)
        {
            ImGui::TextColored(ImVec4(1.0f, 0.45f, 0.35f, 1.0f), "Not saved: mgsvcs.ini is missing its [ui] section (deploy again).");
        }
        else if (g_menuStatus[0] != 0 && GetTickCount() - g_menuStatusTick < 4000)
        {
            ImGui::TextDisabled("%s", g_menuStatus);
        }
        else
        {
            ImGui::TextDisabled("%s", g_uiDeveloper ? "Changes are saved as you make them.   D: developer tools" :
                "Changes are saved as you make them.");
        }
        g_uiTailH = ImGui::GetCursorPosY() - tailY0;
    }
    ImGui::End();
    ph_pop_style();
}
