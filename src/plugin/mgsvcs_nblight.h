// ADR-0070 amendment 2 (2026-10-28, human: "the entire mod should be controlled on our menu, not the reshade one", then "Yes,
// menu rows next"): NBGO Lighting's options as rows of our Light, Atmosphere and Image pages. While companion mode runs
// they take those pages' place; our old lighting rows stay for the plugin without the add-on (developer tools keep the rest).
//
// The add-on's own settings file (NBGO-Lighting.ini, beside the game) is the one place they live: read here at start into a
// copy (g_nl); a change in the menu is sent to the add-on (its NbgoApplySettingsFile export, in its own file format), which
// applies it live as its overlay did and saves its file. Included at the end of mgsvcs_ui.h.

#include <string>

struct NlSettings
{
    int upscaler = 0;                 // 0 DLSS, 1 FSR
    int mode = 1;                     // 0 off .. 6 custom (ModeKeys)
    int preset = 0;
    float sharpness = 0.33f, customScale = 0.75f, mipBias = 0.0f;
    int unlockFps = 0;
    int frameGen = 0;                 // FrameGenerationKeys
    int softShadows = 0;
    float sunSize = 0.53f;
    int sunContact = 0, lampContact = 0, rtShadows = 0, rtWithMaps = 0, rtLights = 0, rayQuality = 4;
    int rtReflections = 0;            // ADR-0071: our build's ray-traced reflections (with the ray-traced sun shadows)
    // ADR-0070 am. 21 (their 2.0.0): each off by default but short rays (their default): path tracing with Ray Reconstruction, opacity
    // micromaps (restart), the background's Lens blur, their pass over the game's river draws
    int pathTracing = 0, rayRecon = 0, shortRays = 1, micromaps = 0, dofLens = 0, forwardRivers = 0;
    int reflSky = 0, reflSteady = 0;  // ADR-0071 am. 3: misses carry the game's sky; steadier rays (developer tools, testing)
    int drawDistance = 0;             // their draw distance (1.5.0-1.7.0, restored in our build, 2026-10-28): 0 vanilla, 1 extended, 2 far
    // their 1.9.0 (2026-10-29): lamp soft shadows (PCSS), the contact shadows' shape (sun and lamps), the game's motion blur
    int lampSoft = 0;
    float csContrast = 1.0f, csReach = 80.0f, csThickness = 0.005f, csFade = 500.0f;
    int motionBlur = 1;
    float motionBlurStrength = 1.0f;
    float flashlight = 8.0f;
    int ao = 0;
    float aoRadius = 1.0f, aoStrength = 1.0f;
    int indirect = 0;
    float indirectRadius = 2.0f, indirectStrength = 1.0f;
    int gi = 0;
    float giStrength = 1.0f;
    int giRays = 2;
    int fog = 0, fogPhysical = 0;
    float haze = 0.0f, fNumber = 1.4f;
    int hdr = 0;
    float peakNits = 0.0f, paperWhite = 203.0f;
};

static const char* const kNlModeKeys[] = { "off", "dlaa", "quality", "balanced", "performance", "ultra_performance", "custom" };
static const char* const kNlFrameGenKeys[] = { "off", "2x", "3x", "4x", "5x", "6x", "dynamic", "fsr" };
static const char* const kNlDrawDistanceKeys[] = { "vanilla", "extended", "far" };
static NlSettings g_nl;               // what the menu shows and edits
static NlSettings g_nlSent;           // what the add-on was last given
static NlSettings g_nlAtStart;        // frame generation and HDR change at the next start only
static int g_nlLoaded = 0;
static DWORD g_nlChangedTick = 0;
static int g_nlSendFailed = 0;

static int nl_key_index(const char* v, const char* const* keys, int n)
{
    for (int i = 0; i < n; ++i)
    {
        if (_stricmp(v, keys[i]) == 0)
        {
            return i;
        }
    }
    return -1;
}

static std::wstring nl_game_path(const wchar_t* name)
{
    wchar_t dir[MAX_PATH] = L"";
    GetModuleFileNameW(NULL, dir, MAX_PATH);
    wchar_t* slash = wcsrchr(dir, L'\\');
    if (slash != NULL)
    {
        slash[1] = 0;
    }
    return std::wstring(dir) + name;
}

// Their settings format (upscaler_settings.cpp): key=value lines
static void nl_parse(const std::wstring& path, NlSettings& s)
{
    FILE* f = NULL;
    if (_wfopen_s(&f, path.c_str(), L"r") != 0 || f == NULL)
    {
        return;
    }
    char line[256];
    while (fgets(line, sizeof(line), f) != NULL)
    {
        char* eq = strchr(line, '=');
        if (eq == NULL)
        {
            continue;
        }
        *eq = 0;
        char* key = line;
        char* val = eq + 1;
        for (char* e = val + strlen(val); e > val && (e[-1] == '\n' || e[-1] == '\r' || e[-1] == ' '); --e)
        {
            e[-1] = 0;
        }
        const int iv = atoi(val);
        const float fv = (float)atof(val);
        if (strcmp(key, "upscaler") == 0) s.upscaler = _stricmp(val, "fsr") == 0 ? 1 : 0;
        else if (strcmp(key, "mode") == 0) { const int k = nl_key_index(val, kNlModeKeys, 7); if (k >= 0) s.mode = k; }
        else if (strcmp(key, "preset") == 0) s.preset = iv;
        else if (strcmp(key, "sharpness") == 0) s.sharpness = fv;
        else if (strcmp(key, "custom_scale") == 0) s.customScale = fv;
        else if (strcmp(key, "mip_bias_offset") == 0) s.mipBias = fv;
        else if (strcmp(key, "unlock_fps") == 0) s.unlockFps = iv != 0;
        else if (strcmp(key, "frame_generation") == 0) { const int k = nl_key_index(val, kNlFrameGenKeys, 8); if (k >= 0) s.frameGen = k; }
        else if (strcmp(key, "soft_shadows") == 0) s.softShadows = iv != 0;
        else if (strcmp(key, "sun_size") == 0) s.sunSize = fv;
        else if (strcmp(key, "sun_screen_space_shadows") == 0) s.sunContact = iv != 0;
        else if (strcmp(key, "ray_traced_shadows") == 0) s.rtShadows = iv != 0;
        else if (strcmp(key, "vanilla_shadows_with_ray_tracing") == 0) s.rtWithMaps = iv != 0;
        else if (strcmp(key, "ray_traced_lights") == 0) s.rtLights = iv != 0;
        else if (strcmp(key, "ray_traced_reflections") == 0) s.rtReflections = iv != 0;
        else if (strcmp(key, "path_tracing") == 0) s.pathTracing = iv != 0;
        else if (strcmp(key, "ray_reconstruction") == 0) s.rayRecon = iv != 0;
        else if (strcmp(key, "global_illumination_short_rays") == 0) s.shortRays = iv != 0;
        else if (strcmp(key, "opacity_micromaps") == 0) s.micromaps = iv != 0;
        else if (strcmp(key, "depth_of_field_far_blur") == 0) s.dofLens = strstr(val, "lens") != NULL;
        else if (strcmp(key, "nbgo_forward_rivers") == 0) s.forwardRivers = iv != 0;
        else if (strcmp(key, "reflections_sky_in_rays") == 0) s.reflSky = iv != 0;
        else if (strcmp(key, "reflections_steady_rays") == 0) s.reflSteady = iv != 0;
        else if (strcmp(key, "draw_distance") == 0) { const int k = nl_key_index(val, kNlDrawDistanceKeys, 3); if (k >= 0) s.drawDistance = k; }
        else if (strcmp(key, "ray_quality") == 0) s.rayQuality = iv;
        else if (strcmp(key, "flashlight_brightness") == 0) s.flashlight = fv;
        else if (strcmp(key, "ambient_occlusion") == 0) s.ao = iv != 0;
        else if (strcmp(key, "occlusion_radius") == 0) s.aoRadius = fv;
        else if (strcmp(key, "occlusion_strength") == 0) s.aoStrength = fv;
        else if (strcmp(key, "indirect_light") == 0) s.indirect = iv != 0;
        else if (strcmp(key, "indirect_light_radius") == 0) s.indirectRadius = fv;
        else if (strcmp(key, "indirect_light_strength") == 0) s.indirectStrength = fv;
        else if (strcmp(key, "global_illumination") == 0) s.gi = iv != 0;
        else if (strcmp(key, "global_illumination_strength") == 0) s.giStrength = fv;
        else if (strcmp(key, "global_illumination_rays") == 0) s.giRays = iv;
        else if (strcmp(key, "volumetric_fog") == 0) s.fog = iv != 0;
        else if (strcmp(key, "atmosphere_look") == 0) s.fogPhysical = _stricmp(val, "physical") == 0;
        else if (strcmp(key, "atmosphere_haze") == 0) s.haze = fv;
        else if (strcmp(key, "f_number") == 0) s.fNumber = fv;
        else if (strcmp(key, "hdr") == 0) s.hdr = iv != 0;
        else if (strcmp(key, "hdr_peak_nits") == 0) s.peakNits = fv;
        else if (strcmp(key, "hdr_paper_white_nits") == 0) s.paperWhite = fv;
        else if (strcmp(key, "contact_shadow_contrast") == 0) s.csContrast = fv;
        else if (strcmp(key, "contact_shadow_reach") == 0) s.csReach = fv;
        else if (strcmp(key, "contact_shadow_thickness") == 0) s.csThickness = fv;
        else if (strcmp(key, "contact_shadow_fade") == 0) s.csFade = fv;
        else if (strcmp(key, "motion_blur") == 0) s.motionBlur = iv != 0;
        else if (strcmp(key, "motion_blur_strength") == 0) s.motionBlurStrength = fv;
    }
    fclose(f);
}

static int nl_write(const std::wstring& path, const NlSettings& s)
{
    FILE* f = NULL;
    if (_wfopen_s(&f, path.c_str(), L"w") != 0 || f == NULL)
    {
        return 0;
    }
    fprintf(f, "upscaler=%s\nmode=%s\npreset=%d\nsharpness=%g\ncustom_scale=%g\nmip_bias_offset=%g\nunlock_fps=%d\n"
        "frame_generation=%s\nsoft_shadows=%d\nsun_size=%g\nsun_screen_space_shadows=%d\n"
        "ray_traced_shadows=%d\nvanilla_shadows_with_ray_tracing=%d\nray_traced_lights=%d\nray_quality=%d\nflashlight_brightness=%g\n"
        "ambient_occlusion=%d\nocclusion_radius=%g\nocclusion_strength=%g\nindirect_light=%d\nindirect_light_radius=%g\n"
        "indirect_light_strength=%g\nglobal_illumination=%d\nglobal_illumination_strength=%g\nglobal_illumination_rays=%d\n"
        "volumetric_fog=%d\natmosphere_look=%s\natmosphere_haze=%g\nf_number=%g\nhdr=%d\nhdr_peak_nits=%g\nhdr_paper_white_nits=%g\n"
        "ray_traced_reflections=%d\ndraw_distance=%s\ncontact_shadow_contrast=%g\ncontact_shadow_reach=%g\n"
        "contact_shadow_thickness=%g\ncontact_shadow_fade=%g\nmotion_blur=%d\nmotion_blur_strength=%g\n"
        "reflections_sky_in_rays=%d\nreflections_steady_rays=%d\npath_tracing=%d\nray_reconstruction=%d\n"
        "global_illumination_short_rays=%d\nopacity_micromaps=%d\ndepth_of_field_far_blur=%s\nnbgo_forward_rivers=%d\nwater_caustics=0\nsea=0\n",
        s.upscaler ? "fsr" : "dlss", kNlModeKeys[s.mode < 0 || s.mode > 6 ? 1 : s.mode], s.preset, s.sharpness, s.customScale,
        s.mipBias, s.unlockFps, kNlFrameGenKeys[s.frameGen < 0 || s.frameGen > 7 ? 0 : s.frameGen], s.softShadows, s.sunSize,
        s.sunContact || (s.lampContact && !s.rtLights), s.rtShadows, s.rtWithMaps, s.rtLights, s.rayQuality, s.flashlight, s.ao, s.aoRadius,
        s.aoStrength, s.indirect, s.indirectRadius, s.indirectStrength, s.gi, s.giStrength, s.giRays, s.fog,
        s.fogPhysical ? "physical" : "mgsv", s.haze, s.fNumber, s.hdr, s.peakNits, s.paperWhite, s.rtReflections,
        kNlDrawDistanceKeys[s.drawDistance < 0 || s.drawDistance > 2 ? 0 : s.drawDistance], s.csContrast, s.csReach,
        s.csThickness, s.csFade, s.motionBlur, s.motionBlurStrength, s.reflSky, s.reflSteady, s.pathTracing, s.rayRecon, s.shortRays, s.micromaps,
        s.dofLens ? "lens" : "mgsv", s.forwardRivers);
    fclose(f);
    return 1;
}

// companion_start: the add-on's saved settings, before it is even loaded
static void nl_start(void)
{
    nl_parse(nl_game_path(L"NBGO-Lighting.ini"), g_nl);
    g_nlSent = g_nl;
    if (g_cloudsOn && !(g_nl.fog && g_nl.fogPhysical))
    {
        // Volumetric Clouds is on: its physical sky with it (sent to the add-on once it is loaded)
        g_nl.fog = 1;
        g_nl.fogPhysical = 1;
        log_core("mgsvcs_core: lighting: Volumetric Clouds is on, so Volumetric Fog goes PHYSICAL (the clouds are part of its sky)");
    }
    g_nlAtStart = g_nl;
    g_nlLoaded = 1;
}

// The feature thread, every 50 ms: a change held for a quarter second (a slider let go, or a row) goes to the add-on
static void nl_tick(void)
{
    if (!g_nlLoaded || memcmp(&g_nl, &g_nlSent, sizeof(NlSettings)) == 0)
    {
        g_nlChangedTick = 0;
        return;
    }
    const DWORD now = GetTickCount();
    if (g_nlChangedTick == 0)
    {
        g_nlChangedTick = now;
        return;
    }
    if (now - g_nlChangedTick < 250)
    {
        return;
    }
    HMODULE addon = GetModuleHandleW(L"NBGO-Lighting.addon64");
    typedef int (*ApplyFn)(const wchar_t*);
    ApplyFn apply = addon != NULL ? reinterpret_cast<ApplyFn>(GetProcAddress(addon, "NbgoApplySettingsFile")) : NULL;
    if (apply == NULL)
    {
        return;   // not loaded yet (the title screen): sent once it is
    }
    wchar_t tmp[MAX_PATH] = L"";
    GetTempPathW(MAX_PATH, tmp);
    const std::wstring path = std::wstring(tmp) + L"nbgo_lighting_apply.ini";
    const NlSettings s = g_nl;
    g_nlSendFailed = !(nl_write(path, s) && apply(path.c_str()));
    DeleteFileW(path.c_str());
    g_nlSent = s;
    g_nlChangedTick = 0;
    log_core(g_nlSendFailed ? "mgsvcs_core: lighting: the add-on did not take the new settings" :
        "mgsvcs_core: lighting: new settings sent to the add-on (menu)");
}

static const char* nl_restart_note(void)
{
    if (g_nl.frameGen != g_nlAtStart.frameGen || g_nl.hdr != g_nlAtStart.hdr || (g_nl.frameGen != 0 && g_nl.upscaler != g_nlAtStart.upscaler))
    {
        return "Applies at the next start: restart the game.";
    }
    return g_nlSendFailed ? "The lighting add-on did not take the change (see NBGO-Lighting.log)." : nullptr;
}

// 2026-10-30 (human: "the hdr should only work when monitor hdr/or windows hdr is turned on"): whether the game's display has
// Windows HDR on, refreshed every 2 s at companion_present (at_display_hdr, as the add-on decides its output); -1 = not known.
// With HDR ON and Windows HDR off the add-on still runs its HDR pipeline, then shows SDR clipped as the game did: cost only.
static int g_nlWinHdr = -1;

// ADR-0071 am. 3: the developer tools' REFLECTION NOISE switches (mgsvcs_menu.h, above this file): 0 the reflections, 1 the sky in
// the rays, 2 the steadier rays
// ADR-0070 am. 21: and their 2.0's: 3 Ray traced: Ultra (path tracing with Ray Reconstruction, which it needs), 4 short rays,
// 5 opacity micromaps, 6 the background's Lens blur, 7 their river pass
static int nl_refl(int which)
{
    switch (which)
    {
    case 0: return g_nl.rtReflections;
    case 1: return g_nl.reflSky;
    case 2: return g_nl.reflSteady;
    case 3: return g_nl.pathTracing && g_nl.rayRecon;
    case 4: return g_nl.shortRays;
    case 5: return g_nl.micromaps;
    case 6: return g_nl.dofLens;
    default: return g_nl.forwardRivers;
    }
}

static void nl_refl_set(int which, int on)
{
    const int v = on ? 1 : 0;
    switch (which)
    {
    case 1: g_nl.reflSky = v; break;
    case 2: g_nl.reflSteady = v; break;
    case 3: g_nl.pathTracing = g_nl.rayRecon = v; break;
    case 4: g_nl.shortRays = v; break;
    case 5: g_nl.micromaps = v; break;
    case 6: g_nl.dofLens = v; break;
    case 7: g_nl.forwardRivers = v; break;
    default: break;
    }
}

static const char* nl_hdr_note(void)
{
    if (g_nl.hdr && g_nlWinHdr == 0)
    {
        return "Windows HDR is off for this display, so the game shows SDR: HDR here only costs. Turn on Use HDR in Windows' "
            "display settings, or set this OFF (restart).";
    }
    if (!g_nl.hdr && g_nlWinHdr == 1)
    {
        return "Windows HDR is on for this display: set this ON (restart) for HDR10 output.";
    }
    return nl_restart_note();
}

static const char* const kNlSun[] = { "GAME", "SOFT", "RAY TRACED" };
static const char* const kNlLamp[] = { "GAME", "CONTACT", "RAY TRACED" };
static const char* const kNlAo[] = { "GAME", "GTVBAO" };
static const char* const kNlGi[] = { "GAME", "SCREEN-SPACE", "RAY TRACED" };
static const char* const kNlRays[] = { "1", "2", "4", "8" };
static const char* const kNlGiRays[] = { "1", "2", "4" };
static const char* const kNlDrawDistance[] = { "GAME", "EXTENDED", "FAR" };
static const char* const kNlFog[] = { "GAME", "VOLUMETRIC", "PHYSICAL" };
static const char* const kNlMode[] = { "GAME", "DLAA", "QUALITY", "BALANCED", "PERFORMANCE", "ULTRA PERFORMANCE", "CUSTOM" };
static const char* const kNlUpscaler[] = { "DLSS", "FSR" };
static const char* const kNlFrameGen[] = { "OFF", "2X", "3X", "4X", "5X", "6X", "DYNAMIC", "FSR 2X" };
static const char* const kNlFps[] = { "60 FPS", "UNLOCKED" };

// DLSS's model presets as the add-on keeps them (upscaler_settings.hpp Preset: Default 0, J 10 .. M 13)
static const char* const kNlPreset[] = { "DEFAULT", "J", "K", "L", "M" };
static const int kNlPresetValue[] = { 0, 10, 11, 12, 13 };

static int nl_rays_index(int rays)
{
    return rays >= 8 ? 3 : (rays >= 4 ? 2 : (rays >= 2 ? 1 : 0));
}

static UiRow g_nlLightRows[] = {
    { NULL, "Sun Shadows",
        "Ray traced: the sun's shadow traced through the whole world by your RTX card: every object on or off screen, leaves "
        "with their real shapes, the land out to the horizon. Soft: contact-hardening soft shadows (PCSS) from the game's "
        "shadow maps, at the real sun's size. Game: the original shadows.", "RAY TRACED: high", kNlSun, 3, 2,
        NULL,
        [](void) -> int { return g_nl.rtShadows ? 2 : (g_nl.softShadows ? 1 : 0); },
        [](int v) {
            g_nl.rtShadows = v == 2;
            g_nl.softShadows = v >= 1;
        },
        NULL, NULL, NULL, 0, "SHADOWS" },
    { NULL, "Shadow Map Detail",
        "With ray-traced sun shadows: the game's shadow maps add their fine detail near you as well (the darker of the "
        "two).", "low", kUiOffOn, 2, -1,
        NULL,
        [](void) -> int { return g_nl.rtWithMaps; },
        [](int v) { g_nl.rtWithMaps = v; },
        NULL, NULL, NULL, 0, NULL, [](void) -> int { return g_nl.rtShadows; }, 24.0f },
    { NULL, "Contact Shadows",
        "Small sharp shadows where things meet the ground and each other, from the picture itself (Bend Studio's "
        "screen-space shadows). With ray-traced sun shadows the rays do this.", "low", kUiOffOn, 2, 1,
        NULL,
        [](void) -> int { return g_nl.sunContact; },
        [](int v) { g_nl.sunContact = v; },
        [](void) -> const char* { return g_nl.rtShadows ? "Off while Sun Shadows: RAY TRACED." : nullptr; },
        NULL, NULL, 0 },
    { NULL, "Lamp Shadows",
        "Lanterns, lamps, campfires and flashlights cast shadows. Ray traced: traced through the whole world, with their "
        "shine on wet and metal surfaces. Contact: short screen-space shadows. Game: their light passes through walls.",
        "RAY TRACED: medium", kNlLamp, 3, 2,
        NULL,
        [](void) -> int { return g_nl.rtLights ? 2 : (g_nl.lampContact ? 1 : 0); },
        [](int v) {
            g_nl.rtLights = v == 2;
            g_nl.lampContact = v >= 1;
        },
        NULL, NULL, NULL, 0 },
    // their 2.0.0 (ADR-0070 am. 21): one soft shadow switch for the sun and the lamps, so the Lamp Soft Shadows row of 1.9 is gone
    { NULL, "Ambient Occlusion",
        "Darkens creases, corners and the ground under things where light from the sky can't reach. GTVBAO: a more "
        "accurate one in place of the game's.", "medium", kNlAo, 2, 1,
        NULL,
        [](void) -> int { return g_nl.ao; },
        [](int v) { g_nl.ao = v; },
        [](void) -> const char* { return g_nl.gi ? "Off while Global Illumination: RAY TRACED (it brings its own)." : nullptr; },
        NULL, NULL, 0, "SHADE AND BOUNCE LIGHT" },
    { NULL, "Global Illumination",
        "Light bounced into the shade off the ground, walls and objects, carrying their colour. Ray traced: traced through "
        "the whole world with NVIDIA's denoiser, in place of the game's baked light. Screen-space: from the picture itself "
        "(SSILVB). Game: the game's own.", "RAY TRACED: high", kNlGi, 3, 2,
        NULL,
        [](void) -> int { return g_nl.gi ? 2 : (g_nl.indirect ? 1 : 0); },
        [](int v) {
            g_nl.gi = v == 2;
            g_nl.indirect = v >= 1;
        },
        NULL, NULL, NULL, 0 },
    { NULL, "Lamp Shadow Rays",
        "Rays per pixel for the lamps' ray-traced shadows: more is smoother and costs more.", "grows with rays", kNlRays, 4, -1,
        NULL,
        [](void) -> int { return nl_rays_index(g_nl.rayQuality); },
        [](int v) { g_nl.rayQuality = 1 << v; },
        NULL, NULL, NULL, 0, "RAY TRACING QUALITY", [](void) -> int { return g_nl.rtLights; } },
    { NULL, "Bounce Light Rays",
        "Rays for each 2 x 2 pixels of ray-traced Global Illumination: fewer is noisier and cheaper.", "grows with rays",
        kNlGiRays, 3, -1,
        NULL,
        [](void) -> int { return g_nl.giRays >= 4 ? 2 : (g_nl.giRays >= 2 ? 1 : 0); },
        [](int v) { g_nl.giRays = 1 << v; },
        NULL, NULL, NULL, 0, NULL, [](void) -> int { return g_nl.gi; } },
    // ADR-0071 (2026-10-28, human: "work on ray traced reflections"): our build's own, off by default (one layer at a time)
    { NULL, "Reflections",
        "Ray traced: wet, polished and metal surfaces mirror what is really around them (buildings, rocks, vehicles, the "
        "terrain), lit as you see it, and stop reflecting the sky under roofs and in rooms. Game: they reflect a picture of "
        "the sky only. Smooth and glossy surfaces; the roughest keep the game's.", "RAY TRACED: medium", kUiGameRt, 2, -1,
        NULL,
        [](void) -> int { return g_nl.rtReflections; },
        [](int v) { g_nl.rtReflections = v; },
        NULL, NULL, NULL, 0, "REFLECTIONS" },
    // ADR-0075 Character Light: ARCHIVED 2026-10-30 (amendment 5, human: "the player accent light is not working, archive it
    // for now"): developer tools only (CHARACTER LIGHT (ARCHIVED)), off, not saved.
};

static UiSlider g_nlLightAdv[] = {
    { "light_sun_size", "Sun size", "The sun's angular diameter in degrees: 0.53 is the real sun; bigger gives softer "
        "shadows.", &g_nl.sunSize, 0.1f, 4.0f, "%.2f", 0, 0.53f, "SHADOWS" },
    // their 1.9.0: the shape of the contact shadows, the sun's and the lamps' alike
    { "light_cs_contrast", "Contact shadow contrast", "How dark and hard the contact shadows are; 1 is their default.",
        &g_nl.csContrast, 0.5f, 4.0f, "%.2f", 0, 1.0f },
    { "light_cs_reach", "Contact shadow reach", "How far along the screen they march, in pixels.", &g_nl.csReach, 8.0f, 120.0f,
        "%.0f", 0, 80.0f },
    { "light_cs_thickness", "Contact shadow thickness", "How deep a surface counts as touching, as a share of its distance (the "
        "sun's contact shadows only).", &g_nl.csThickness, 0.002f, 0.025f, "%.3f", 0, 0.005f },
    { "light_cs_fade", "Contact shadow fade", "How far away they still show, in metres (full strength to 60 % of it).",
        &g_nl.csFade, 50.0f, 700.0f, "%.0f", 0, 500.0f },
    { "light_flashlight", "Flashlight brightness", "Multiplies the flashlights' light; 8 is about a real weapon light "
        "against the game's night.", &g_nl.flashlight, 1.0f, 16.0f, "%.1f", 0, 8.0f },
    { "light_ao_radius", "Occlusion radius", "How far ambient occlusion looks, in metres.", &g_nl.aoRadius, 0.25f, 4.0f, "%.2f",
        0, 1.0f, "SHADE AND BOUNCE LIGHT" },
    { "light_ao_strength", "Occlusion strength", "How dark the occlusion gets.", &g_nl.aoStrength, 0.0f, 3.0f, "%.2f", 0, 1.0f },
    { "light_indirect_radius", "Screen-space bounce radius", "How far the screen-space bounce light reaches, in metres.",
        &g_nl.indirectRadius, 0.25f, 4.0f, "%.2f", 0, 2.0f },
    { "light_indirect_strength", "Screen-space bounce strength", "Multiplies the screen-space bounce light.",
        &g_nl.indirectStrength, 0.0f, 3.0f, "%.2f", 0, 1.0f },
    { "light_gi_strength", "Ray-traced bounce strength", "Multiplies the ray-traced bounce light.", &g_nl.giStrength, 0.0f,
        3.0f, "%.2f", 0, 1.0f },
};

static UiRow g_nlAtmoRows[] = {
    { NULL, "Volumetric Fog",
        "Fog that fills the air in 3D with the sun's shadow in it: light shafts through trees, windows and dust. Physical: "
        "the sky and the air from a model of the real atmosphere, with height fog as thick as the weather makes the "
        "game's fog. Volumetric: in the game's own colours. Game: the game's flat fog.", "medium", kNlFog, 3, 2,
        NULL,
        [](void) -> int { return g_nl.fog ? (g_nl.fogPhysical ? 2 : 1) : 0; },
        [](int v) {
            g_nl.fog = v >= 1;
            if (v >= 1)
            {
                g_nl.fogPhysical = v == 2;
            }
        },
        NULL, NULL, NULL, 0, "FOG AND SKY" },
    // ADR-0070 am. 3 (C0): our volumetric clouds, marched by the plugin and drawn in the physical sky, lit by its sun and air
    { "clouds", "Volumetric Clouds",
        "3D clouds that drift with the wind and form and dissolve, in the physical sky and lit by the same sun and air: "
        "bright tops, grey bases, orange at sunset, fading into the distant haze. The weather and the region decide how cloudy "
        "it is. Replaces the game's flat cloud layers.", "high", kUiOffOn, 2, -1,
        [](void) -> int { return g_cloudsEnable; },
        [](void) -> int { return g_cloudsOn ? 1 : 0; },
        [](int v) {
            g_cloudsOn = v ? 1 : 0;
            if (v)
            {
                g_nl.fog = 1;           // they are part of the physical sky: it comes on with them (human 2026-10-28: "Not
                g_nl.fogPhysical = 1;   // working" with the fog still in the game's colours)
            }
        },
        [](void) -> const char* {
            if (g_cloudFailed)
            {
                return "The clouds failed to start (see mgsvcs_core.log).";
            }
            return g_cloudsOn && !(g_nl.fog && g_nl.fogPhysical) ? "Off while Volumetric Fog is not PHYSICAL (they are part of its sky)." : nullptr;
        },
        NULL, NULL, 0 },
};

static UiSlider g_nlAtmoAdv[] = {
    { "light_haze", "Physical haze", "Volumetric Fog: PHYSICAL on a clear day: 0 a thin layer of haze, 1 all of the game's "
        "haze, in a deeper layer.", &g_nl.haze, 0.0f, 1.0f, "%.2f", 0, 0.0f, "FOG AND SKY" },
    { "cloud_amount", "Cloud amount", "1 = as cloudy as the weather and region say; lower for clearer skies, higher for more "
        "cloud.", &g_cloudsCover, 0.0f, 2.0f, "%.2f", 0, 1.0f, "CLOUDS" },
    { "cloud_light", "Cloud brightness", "1 = lit exactly as the physical sky is; a little lower or higher to taste.",
        &g_cloudsNbBright, 0.25f, 2.0f, "%.2f", 0, 1.0f },
};

// How far the world is drawn and loaded: the lighting add-on's draw distance (their 1.5.0-1.7.0 setting, removed in their
// 1.8.0 without a stated reason; restored in our build 2026-10-28, human: "the mod had a option to chanve distance view")
static UiRow g_nlWorldRows[] = {
    { NULL, "View Distance",
        "How far the world is drawn. Extended: full detail (props, bushes, trees, rocks) loads out to about 450 m instead of "
        "320 m, the distant world to about 1.8 km instead of 1.3 km, with more detail far away and models and plants drawn "
        "farther. Far: the distant world out to about 2.3 km. Loading farther takes effect when a location loads (Continue "
        "from the title screen); the detail at once. Costs memory and CPU time.", "CPU and memory", kNlDrawDistance, 3, -1,
        NULL,
        [](void) -> int { return g_nl.drawDistance; },
        [](int v) { g_nl.drawDistance = v; },
        [](void) -> const char* { return g_nl.drawDistance != 0 ? "Loading farther or nearer takes effect when a location "
            "loads (Continue from the title screen). Not tested by its makers in Central Africa or at Mother Base." : nullptr; },
        NULL, NULL, 0, "VIEW DISTANCE" },
};

static UiRow g_nlImageRows[] = {
    { NULL, "Upscaling",
        "DLAA: anti-aliasing at full resolution. Quality to Ultra Performance: the game renders smaller and is upscaled, for "
        "more frames per second (the HUD stays sharp). Game: the game's own FXAA.", "DLAA: medium", kNlMode, 7, 1,
        NULL,
        [](void) -> int { return g_nl.mode; },
        [](int v) { g_nl.mode = v; },
        NULL, NULL, NULL, 0, "UPSCALING AND FRAMES" },
    { NULL, "Upscaler",
        "DLSS: NVIDIA RTX cards. FSR: AMD's, on any card (FSR 4 on Radeon RX 7000 and 9000).", "none", kNlUpscaler, 2, -1,
        NULL,
        [](void) -> int { return g_nl.upscaler; },
        [](int v) { g_nl.upscaler = v; },
        nl_restart_note, NULL, NULL, 0, NULL, [](void) -> int { return g_nl.mode != 0; }, 24.0f },
    // ADR-0070 am. 9 (2026-10-28, human: "add them"): the add-on's settings that had no row
    { NULL, "DLSS Preset",
        "Which DLSS model upscales the picture. Default lets DLSS choose for the mode. J and K are the transformer models "
        "(sharper, steadier in motion); L and M the newest, for the strongest upscaling modes.", "none", kNlPreset, 5, -1,
        NULL,
        [](void) -> int {
            for (int i = 0; i < 5; ++i)
            {
                if (g_nl.preset == kNlPresetValue[i]) return i;
            }
            return -1;
        },
        [](int v) { g_nl.preset = kNlPresetValue[v < 0 ? 0 : (v > 4 ? 4 : v)]; },
        NULL, NULL, NULL, 0, NULL, [](void) -> int { return g_nl.mode != 0 && g_nl.upscaler == 0; }, 24.0f },
    { NULL, "Frame Generation",
        "Frames generated between the rendered ones: 2x to 6x with DLSS (RTX 40 / 50, with NVIDIA Reflex), or FSR 2x on any "
        "card. Dynamic chooses them to reach your display's refresh rate. Takes a restart.", "low", kNlFrameGen, 8, -1,
        NULL,
        [](void) -> int { return g_nl.frameGen; },
        [](int v) { g_nl.frameGen = v; },
        nl_restart_note, NULL, NULL, 0 },
    { NULL, "Frame Rate",
        "Unlocked: the game runs past its 60 fps cap.", "none", kNlFps, 2, -1,
        NULL,
        [](void) -> int { return g_nl.unlockFps; },
        [](int v) { g_nl.unlockFps = v; },
        NULL, NULL, NULL, 0 },
    { NULL, "HDR",
        "HDR10 output (turn HDR on in Windows' display settings). Takes a restart.", "none", kUiOffOn, 2, -1,
        NULL,
        [](void) -> int { return g_nl.hdr; },
        [](int v) { g_nl.hdr = v; },
        nl_hdr_note, NULL, NULL, 0, "HDR" },
    // their 1.9.0: the game's own motion blur, now with the upscaler on too
    { NULL, "Motion Blur",
        "The game's own motion blur, also while upscaling (no longer pixelated), and with HDR it keeps highlights bright. Off "
        "leaves it out whatever the game's setting says.", "low", kUiOffOn, 2, -1,
        NULL,
        [](void) -> int { return g_nl.motionBlur; },
        [](int v) { g_nl.motionBlur = v; },
        NULL, NULL, NULL, 0, "MOTION BLUR" },
};

static UiSlider g_nlImageAdv[] = {
    { "light_sharpness", "Sharpening", "Sharpens the upscaled picture (RCAS); 0 leaves it as it is.", &g_nl.sharpness, 0.0f,
        1.0f, "%.2f", 0, 0.33f, "UPSCALING AND FRAMES" },
    { "light_custom_scale", "Custom render scale", "Upscaling: CUSTOM renders at this share of the screen's size.",
        &g_nl.customScale, 0.33f, 1.0f, "%.2f", 0, 0.75f },
    { "light_motion_blur", "Motion blur strength", "How far each pixel's motion smears: 1 the game's own, 0 none, 2 twice it.",
        &g_nl.motionBlurStrength, 0.0f, 2.0f, "%.2f", 0, 1.0f },
    { "light_paper_white", "HDR paper white", "HDR: how bright white paper and the HUD are, in nits.", &g_nl.paperWhite,
        80.0f, 500.0f, "%.0f", 0, 203.0f, "HDR" },
    // am. 9: the add-on's settings that had no row
    { "light_mip_bias", "Texture detail", "Upscaling: how sharp textures are drawn, on top of the upscaler's own setting. "
        "Lower is sharper (fine patterns may shimmer), higher is softer. 0 = the upscaler's own.", &g_nl.mipBias, -2.0f, 1.0f,
        "%+.2f", 0, 0.0f },
    { "light_peak_nits", "HDR peak brightness", "HDR: the brightest your display can show, in nits. 0 = what the display "
        "reports to Windows; set it if highlights look clipped or dull.", &g_nl.peakNits, 0.0f, 4000.0f, "%.0f", 0, 0.0f },
    { "light_f_number", "Free camera f-stop", "The lighting add-on's own free camera (F2) blurs with the game's depth of "
        "field: a lower f-stop blurs more of what is out of focus. Our photo mode (Delete) has its own lens.", &g_nl.fNumber,
        0.7f, 32.0f, "f/%.1f", 0, 1.4f },
};

// ADR-0070 am. 6 (2026-10-28, human: "Adapt the filters for hdr too, so they can work simultaneously"): with the add-on's HDR
// on, its own grade replaces the game's at the draw. For each grade copy of ours (grade v1, the film print / E3 filter, the eye
// step) the same copy compiled with MGSVCS_HDR goes to the add-on (NbgoHdrTwin), which draws it in place of its grade while
// ours is bound. Compiled once per copy at its first bind (~0.1 s, then from the shader cache).
struct NlHdrTwin
{
    ID3D11PixelShader* ours;
    ID3D11PixelShader* twin;
};
static NlHdrTwin g_nlHdrTwins[8] = {};
static int g_nlHdrTwinCount = 0;

// ADR-0070 am. 10: our copy's HDR form and the filter's inputs to the add-on, which draws every HDR grade with them while sent
static void nl_send_grade_override(ID3D11PixelShader* twin)
{
    static HMODULE addon = NULL;
    typedef void (*OverrideFn)(ID3D11PixelShader*, ID3D11ShaderResourceView* const*, ID3D11Buffer*);
    static OverrideFn send = NULL;
    if (addon == NULL && (addon = GetModuleHandleW(L"NBGO-Lighting.addon64")) != NULL)
    {
        send = reinterpret_cast<OverrideFn>(GetProcAddress(addon, "NbgoHdrGradeOverride"));
    }
    if (send == NULL || twin == NULL)
    {
        return;
    }
    // ADR-0073: t20 = what the grade bound (the print LUT or a filter system look table); the look's HDR roll-off ends at
    // the display's peak (0 = the add-on's own reading of it: taken as 1000 nits here)
    g_filmHdrPeak = (g_nl.peakNits > 0.0f ? g_nl.peakNits : 1000.0f) / (g_nl.paperWhite > 1.0f ? g_nl.paperWhite : 203.0f);
    ID3D11ShaderResourceView* views[5] = { g_filmBoundLutSrv != NULL ? g_filmBoundLutSrv : g_filmLutSrv, g_filmTabSrv,
        g_filmStateSrv, g_filmHalSrv[0], eye_grade_on() ? g_eyeCurveSrv : NULL };
    send(twin, views, g_filmCb);
}

static void companion_grade_twin(ID3D11DeviceContext* ctx, ID3D11PixelShader* ours)
{
    if (!g_companion || !g_nl.hdr || ours == NULL || g_origCreatePs == NULL)
    {
        return;
    }
    for (int i = 0; i < g_nlHdrTwinCount; ++i)
    {
        if (g_nlHdrTwins[i].ours == ours)
        {
            nl_send_grade_override(g_nlHdrTwins[i].twin);   // am. 10: every bind
            // am. 9: sent again every 3 s (after the alias, which companion_alias resends on the same clock)
            static DWORD lastResend = 0;
            const DWORD now = GetTickCount();
            if (g_nlHdrTwins[i].twin != NULL && now - lastResend > 3000)
            {
                lastResend = now;
                HMODULE addon = GetModuleHandleW(L"NBGO-Lighting.addon64");
                typedef void (*TwinFn)(IUnknown*, IUnknown*);
                TwinFn send = addon != NULL ? reinterpret_cast<TwinFn>(GetProcAddress(addon, "NbgoHdrTwin")) : NULL;
                if (send != NULL)
                {
                    send(ours, g_nlHdrTwins[i].twin);
                }
            }
            return;
        }
    }
    if (g_nlHdrTwinCount >= 8)
    {
        return;
    }
    const int film = ours == g_filmPs;
    const int v1 = ours == g_bloomGradeAltPs;
    if (!film && !v1 && ours != g_eyeGradePs)
    {
        return;   // not a grade copy of ours
    }
    NlHdrTwin& slot = g_nlHdrTwins[g_nlHdrTwinCount++];
    slot.ours = ours;
    slot.twin = NULL;
    ID3D11Device* dev = NULL;
    ctx->GetDevice(&dev);
    char* src = read_whole_file("mgsvcs_shaders\\47d41359f6b415ce-ps_replace.hlsl");
    if (dev != NULL && src != NULL)
    {
        char slots[4][16], contrast[16], saturation[16];
        sprintf_s(slots[0], sizeof(slots[0]), "%u", (unsigned)g_bloomImageSlot);
        sprintf_s(slots[1], sizeof(slots[1]), "%u", (unsigned)g_bloomTexSlot);
        sprintf_s(slots[2], sizeof(slots[2]), "%u", (unsigned)g_gradeLutSlot);
        sprintf_s(slots[3], sizeof(slots[3]), "%u", (unsigned)g_gradeSamplerSlot);
        sprintf_s(contrast, sizeof(contrast), "%.3f", v1 ? (double)g_gradeContrast : 1.0);
        sprintf_s(saturation, sizeof(saturation), "%.3f", v1 ? (double)g_gradeSaturation : 1.0);
        D3D_SHADER_MACRO macros[] = {
            { "MGSVCS_IMAGE_SLOT", slots[0] }, { "MGSVCS_BLOOM_SLOT", slots[1] }, { "MGSVCS_LUT_SLOT", slots[2] },
            { "MGSVCS_SAMPLER_SLOT", slots[3] }, { "MGSVCS_GRADE_CONTRAST", contrast }, { "MGSVCS_GRADE_SATURATION", saturation },
            { "MGSVCS_GRADE_DITHER", "0" }, { "MGSVCS_FILM", film ? "1" : "0" }, { "MGSVCS_EYE", "1" }, { "MGSVCS_HDR", "1" },
            { NULL, NULL } };
        ID3DBlob* blob = NULL;
        ID3DBlob* err = NULL;
        if (SUCCEEDED(sc_D3DCompile(src, strlen(src), film ? "47d41359f6b415ce-ps_replace.hlsl (film, HDR)" :
                (v1 ? "47d41359f6b415ce-ps_replace.hlsl (grade, HDR)" : "47d41359f6b415ce-ps_replace.hlsl (eye, HDR)"), macros, NULL,
                "main", "ps_5_0", D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &blob, &err)))
        {
            g_inCreateMagenta = 1;
            if (FAILED(g_origCreatePs(dev, blob->GetBufferPointer(), blob->GetBufferSize(), NULL, &slot.twin)))
            {
                slot.twin = NULL;
            }
            g_inCreateMagenta = 0;
        }
        else if (err != NULL)
        {
            log_core((const char*)err->GetBufferPointer());
        }
        gi_release((IUnknown**)&blob);
        gi_release((IUnknown**)&err);
    }
    free(src);
    gi_release((IUnknown**)&dev);
    HMODULE addon = GetModuleHandleW(L"NBGO-Lighting.addon64");
    typedef void (*TwinFn)(IUnknown*, IUnknown*);
    TwinFn send = addon != NULL ? reinterpret_cast<TwinFn>(GetProcAddress(addon, "NbgoHdrTwin")) : NULL;
    if (send != NULL && slot.twin != NULL)
    {
        send(ours, slot.twin);
        nl_send_grade_override(slot.twin);   // am. 10
    }
    log_core(slot.twin == NULL ? "mgsvcs_core: HDR: our grade copy's HDR form did not build; the add-on's own HDR grade draws" :
        (send == NULL ? "mgsvcs_core: HDR: the lighting add-on has no NbgoHdrTwin (an older build?); its own HDR grade draws" :
        (film ? "mgsvcs_core: HDR: the filter's HDR form goes to the lighting add-on (am. 6)" :
        "mgsvcs_core: HDR: our grade copy's HDR form goes to the lighting add-on (am. 6)")));
}

// ---- which options do nothing under another choice (human 2026-10-28: "improve the menu so options look disabled (for example
// when ray tracing shadows are enabled, the gtbao and screen space stuff should be disabled right)"). The rules are the add-on's
// own (its overlay's help, upscaler_menu.cpp): ray-traced sun shadows replace soft shadows and the sun's contact shadows;
// ray-traced lamp shadows the lamps' contact shadows; ray-traced global illumination replaces GTVBAO and the screen-space
// bounce (and the game's SSAO and baked light). A row or slider that does nothing is drawn greyed and locked (UiRow::off), its
// choice kept for when it applies again.
static const char* nl_off_contact(void)
{
    return g_nl.rtShadows ? "Replaced while Sun Shadows is RAY TRACED: the rays make the contact shadows too." : NULL;
}

static const char* nl_off_reflections(void)
{
    return g_nl.rtShadows ? NULL : "Needs Sun Shadows: RAY TRACED (the reflections are traced with them).";
}

static const char* nl_off_ao(void)
{
    return g_nl.gi ? "Replaced while Global Illumination is RAY TRACED: it brings its own shade where surfaces meet." : NULL;
}

static const char* nl_off_sun_size(void)
{
    return g_nl.softShadows || g_nl.rtShadows || g_nl.gi ? NULL :
        "Used by Sun Shadows SOFT or RAY TRACED and by ray-traced Global Illumination; both are off.";
}

static const char* nl_off_flashlight(void)
{
    return g_nl.rtLights ? NULL : "Only with Lamp Shadows: RAY TRACED.";
}

static const char* nl_off_ao_sliders(void)
{
    return g_nl.gi ? "Replaced while Global Illumination is RAY TRACED." : (g_nl.ao ? NULL : "Only with Ambient Occlusion: GTVBAO.");
}

static const char* nl_off_indirect_sliders(void)
{
    return g_nl.gi ? "Replaced while Global Illumination is RAY TRACED." : (g_nl.indirect ? NULL : "Only with Global Illumination: SCREEN-SPACE.");
}

static const char* nl_off_gi_sliders(void)
{
    return g_nl.gi ? NULL : "Only with Global Illumination: RAY TRACED.";
}

static const char* nl_off_haze(void)
{
    return g_nl.fog && g_nl.fogPhysical ? NULL : "Only with Volumetric Fog: PHYSICAL.";
}

static const char* nl_off_clouds(void)
{
    return g_cloudsOn && g_nl.fog && g_nl.fogPhysical ? NULL : "Only with Volumetric Clouds on.";
}

static const char* nl_off_sharpness(void)
{
    return g_nl.mode != 0 ? NULL : "Only with Upscaling (DLAA or an upscaling mode).";
}

static const char* nl_off_custom_scale(void)
{
    return g_nl.mode == 6 ? NULL : "Only with Upscaling: CUSTOM.";
}

static const char* nl_off_paper_white(void)
{
    return g_nl.hdr ? NULL : "Only with HDR on.";
}

static const char* nl_off_exposure(void)
{
    return g_expFixed || g_expHuman ? NULL : "Only with Eye Adaptation: OFF or HUMAN.";
}

static const char* nl_off_natural(void)
{
    return g_expEnable ? NULL : "Only with Eye Adaptation: NATURAL.";
}

static const char* nl_off_eye_night(void)   // ADR-0063 am. 3
{
    return (g_expEnable || g_expHuman) ? NULL : "Only with Eye Adaptation: NATURAL or HUMAN.";
}

static const char* nl_off_film(void)
{
    return g_filmOn ? NULL : "Only with Filter: 80s MOVIE.";
}

static const char* nl_off_halation(void)
{
    return !g_filmOn ? "Only with Filter: 80s MOVIE." : (g_filmHalOn ? NULL : "Only with Halation on.");
}

static const char* nl_off_grain(void)
{
    return !g_filmOn ? "Only with Filter: 80s MOVIE." : (g_filmGrainOn ? NULL : "Only with Film grain on.");
}

static const char* nl_off_dof_cap(void)
{
    return g_dofHdr ? NULL : "Only with HDR Bokeh on.";
}

static const char* nl_off_dof_squeeze(void)
{
    return g_dofOval ? NULL : "Only with Anamorphic Bokeh on.";
}

struct NlOffRule
{
    const char* name;   // a row's key or label, a slider's key
    const char* (*off)(void);
};
static const NlOffRule kNlOffRows[] = {
    { "Contact Shadows", nl_off_contact }, { "Ambient Occlusion", nl_off_ao }, { "Reflections", nl_off_reflections } };
static const NlOffRule kNlOffSliders[] = {
    { "light_sun_size", nl_off_sun_size }, { "light_flashlight", nl_off_flashlight },
    { "light_ao_radius", nl_off_ao_sliders }, { "light_ao_strength", nl_off_ao_sliders },
    { "light_indirect_radius", nl_off_indirect_sliders }, { "light_indirect_strength", nl_off_indirect_sliders },
    { "light_gi_strength", nl_off_gi_sliders },
    { "light_haze", nl_off_haze }, { "cloud_amount", nl_off_clouds }, { "cloud_light", nl_off_clouds },
    { "light_sharpness", nl_off_sharpness }, { "light_custom_scale", nl_off_custom_scale }, { "light_paper_white", nl_off_paper_white },
    { "light_mip_bias", nl_off_sharpness }, { "light_peak_nits", nl_off_paper_white },
    { "exposure_ev", nl_off_exposure }, { "adaptation_strength", nl_off_natural }, { "night_stops", nl_off_eye_night },
    { "film_strength", nl_off_film }, { "film_exposure", nl_off_film }, { "film_flash", nl_off_film },
    { "film_saturation", nl_off_film }, { "print_contrast", nl_off_film }, { "printer_red", nl_off_film },
    { "printer_green", nl_off_film }, { "printer_blue", nl_off_film }, { "game_contrast_kept", nl_off_film },
    { "halation_strength", nl_off_halation }, { "grain_amount", nl_off_grain },
    { "dof_hdr_cap", nl_off_dof_cap }, { "dof_squeeze", nl_off_dof_squeeze } };

static void nl_wire_off(UiPage* pg)
{
    for (int i = 0; i < pg->nRows; ++i)
    {
        UiRow* r = &pg->rows[i];
        for (int k = 0; k < UI_N(kNlOffRows); ++k)
        {
            if ((r->key != NULL && strcmp(r->key, kNlOffRows[k].name) == 0) || strcmp(r->label, kNlOffRows[k].name) == 0)
            {
                r->off = kNlOffRows[k].off;
            }
        }
    }
    for (int i = 0; i < pg->nAdv; ++i)
    {
        UiSlider* sl = &pg->adv[i];
        for (int k = 0; k < UI_N(kNlOffSliders); ++k)
        {
            if (sl->key != NULL && strcmp(sl->key, kNlOffSliders[k].name) == 0)
            {
                sl->off = kNlOffSliders[k].off;
            }
        }
    }
}

// ---- ADR-0070 amendment 8 (2026-10-28, human: "improve the menu organization as well, to something more simple, appealing
// and easier to understand", then "Replace 'CAMERA' with 'IMAGE' and its good. Also for the top header, instead of repeating
// the name of the section, have the NBGO text instead"): with the lighting add-on the menu is six pages named for what they
// change: HOME (one quality choice for everything, the original look, photo mode), LIGHT, SKY & WEATHER, WORLD, IMAGE, MORE.
// One row per feature; what only matters while it is on is indented under it and listed only then; each feature's sliders sit
// under its own Tune sub-row (UiSlider::owner). The rows are copies of the add-on's and our own (same keys and switches: the
// saved choices are applied through our original pages before this runs, and keep saving under their keys); the merged rows
// (Water, 3D Terrain) set the rows they stand for, which save as before.
static const char* const kNlWater[] = { "GAME", "HIGH", "ULTRA" };
static const char* const kNlTerrain[] = { "OFF", "PARALLAX", "GEOMETRY" };
static const char* const kNlQuality[] = { "ORIGINAL", "BALANCED", "HIGH", "ULTRA" };

static UiRow* nl_orig(UiRow* arr, int n, const char* name)
{
    for (int i = 0; i < n; ++i)
    {
        if ((arr[i].key != NULL && strcmp(arr[i].key, name) == 0) || strcmp(arr[i].label, name) == 0)
        {
            return &arr[i];
        }
    }
    return NULL;
}

// Water: GAME / HIGH / ULTRA = the overhaul off; on at PERFORMANCE; on at QUALITY (our Water page's two rows)
static int nl_water_get(void)
{
    return !g_waterLive ? 0 : (g_waterPreset == 1 ? 2 : (g_waterPreset == 0 ? 1 : -1));
}

static void nl_water_set(int v)
{
    UiRow* on = nl_orig(g_uiWaterRows, UI_N(g_uiWaterRows), "water");
    UiRow* quality = nl_orig(g_uiWaterRows, UI_N(g_uiWaterRows), "Water Quality");
    if (v > 0 && quality != NULL)
    {
        ui_set_row(quality, v - 1);
    }
    if (on != NULL)
    {
        ui_set_row(on, v > 0 ? 1 : 0);
    }
}

static int nl_water_on(void)
{
    return g_waterLive ? 1 : 0;
}

// 3D Terrain: OFF / PARALLAX / GEOMETRY = our World page's 3D Terrain off; on with POM; on with tessellation
static int nl_terrain_get(void)
{
    return !g_gRelief ? 0 : (g_gRelief == 2 ? 1 : 2);
}

static void nl_terrain_set(int v)
{
    UiRow* on = nl_orig(g_uiWorldRows, UI_N(g_uiWorldRows), "ground_detail");
    UiRow* tech = nl_orig(g_uiWorldRows, UI_N(g_uiWorldRows), "ground_detail_tech");
    if (v > 0 && tech != NULL)
    {
        ui_set_row(tech, v == 2 ? 1 : 0);
    }
    if (on != NULL)
    {
        ui_set_row(on, v > 0 ? 1 : 0);
    }
}

static int nl_terrain_ok(int v)
{
    return v == 0 || (v == 1 ? !g_gPomFailed : !g_gTessFailed);
}

static const char* nl_terrain_note(void)
{
    return g_gRelief == 2 && g_gPomFailed ? "The parallax shaders failed to load (see mgsvcs_core.log)." :
        (g_gRelief == 1 && g_gTessFailed ? "The geometry (tessellation) shaders failed to load (see mgsvcs_core.log)." : nullptr);
}

static UiRow g_nlWaterRow = { "nbgo_water", "Water",
    "Rivers and the ocean as real moving water. High: 3D waves, clear shallows and foam. Ultra: also the ocean's reflections, "
    "sun glitter, spray, the wakes round legs and the river's fine ripples. Game: the original water.", "medium (high at ULTRA)",
    kNlWater, 3, -1,
    [](void) -> int { return water_armed(); },
    nl_water_get, nl_water_set, NULL, NULL, NULL, 0, "WATER" };

static UiRow g_nlTerrainRow = { "nbgo_terrain", "3D Terrain",
    "Sand ripples, ruts, stones and rock plates in the ground near you, rebuilt from the shapes the ground's own textures "
    "describe. Parallax: the ground's picture is shifted so it looks carved; its shape stays flat (lighter on the graphics card). "
    "Geometry: the ground itself is reshaped, with real outlines and contact shading; roads stay flat.", "medium",
    kNlTerrain, 3, -1,
    [](void) -> int { return ground_armed() && !g_gReliefFailed; },
    nl_terrain_get, nl_terrain_set, nl_terrain_note, nl_terrain_ok, NULL, 0, "GROUND" };

// am. 7's weather exposure hold as a switch of its own ([clouds] weather_exposure)
static UiRow g_nlCloudsDarkRow = { NULL, "Clouds Darken the Land",
    "Under a cloudy sky the land gets darker while the sky keeps its brightness, as the clouds take the sun's light. Off: the "
    "game brightens the whole picture to make up for it, so a cloudy sky looks brighter than a clear one.", "none",
    kUiOffOn, 2, -1, NULL,
    [](void) -> int { return g_cloudsWeatherExposure ? 1 : 0; },
    [](int v) {
        g_cloudsWeatherExposure = v ? 1 : 0;
        ini_set_int("clouds", "weather_exposure", g_cloudsWeatherExposure);
    },
    NULL, NULL, NULL, 1, NULL, [](void) -> int { return g_cloudsOn ? 1 : 0; }, 24.0f };

// ADR-0070 am. 22 Local Air (human 2026-11-06: "Do it, and add that note on the menu, so users know how much we go into
// detail"): the physical sky's haze and ground per map (mgsvcs_clouds.h kLocalAir). Off by default, not in HOME's Quality (one
// layer at a time).
static UiRow g_nlLocalAirRow = { NULL, "Local Air",
    "The air changes with where you are, as it does on Earth. The gases that make the sky blue are the same everywhere; the "
    "haze in the air and the ground under it are not. Afghanistan: high, dry country (the real land is about 1.8 km up), so "
    "thinner air, a deeper blue overhead, a little dust, warm rock below. Central Africa: humid savanna and the dry season's "
    "grass-fire smoke: a paler, milky sky, a warm horizon, redder sunsets, green and brown ground. Mother Base: sea salt "
    "low over the open ocean: a bright white horizon under clean blue, and water that reflects little light. Off: one air "
    "for every map. The sun's path and the time of day stay the game's.", "none",
    kUiOffOn, 2, -1, NULL,
    [](void) -> int { return g_localAir ? 1 : 0; },
    [](int v) {
        g_localAir = v ? 1 : 0;
        ini_set_int("phantom_fx", "local_air", g_localAir);
    },
    NULL, NULL, NULL, 0, NULL, NULL, 24.0f, nl_off_haze };

// HOME > Quality: the Light, Sky & Weather and World pages at once (Image, 3D Walls and the frame options are left alone).
// Values per level, -1 = left alone; rows by label (the add-on's have no key) or key.
struct NlLevel
{
    const char* name;
    signed char v[4];   // ORIGINAL, BALANCED, HIGH, ULTRA
};
static const NlLevel kNlLevels[] = {
    { "Sun Shadows", { 0, 1, 2, 2 } }, { "Shadow Map Detail", { -1, -1, 0, 1 } }, { "Contact Shadows", { 0, 1, 1, 1 } },
    { "Lamp Shadows", { 0, 1, 2, 2 } }, { "Lamp Shadow Rays", { -1, -1, 0, 2 } }, { "Global Illumination", { 0, 1, 2, 2 } },
    { "Bounce Light Rays", { -1, -1, 0, 1 } }, { "Ambient Occlusion", { 0, 1, 1, 1 } }, { "eye_adaptation", { 0, 1, 1, 1 } },
    { "Sky & Fog", { 0, 2, 2, 2 } }, { "clouds", { 0, 1, 1, 1 } }, { "nbgo_water", { 0, 1, 1, 2 } },
    { "nbgo_terrain", { 0, 1, 1, 2 } }, { "Footprints", { 0, 1, 1, 1 } }, { "Deep Prints", { -1, 0, 1, 1 } } };

static UiRow* nl_find(const char* name)
{
    for (int p = 0; p < kUiPageCount; ++p)
    {
        UiRow* r = nl_orig(g_uiPages[p].rows, g_uiPages[p].nRows, name);
        if (r != NULL)
        {
            return r;
        }
    }
    return NULL;
}

static int nl_quality_get(void)
{
    for (int level = 0; level < 4; ++level)
    {
        int match = 1;
        for (int e = 0; e < UI_N(kNlLevels) && match; ++e)
        {
            const int v = kNlLevels[e].v[level];
            UiRow* r = v >= 0 ? nl_find(kNlLevels[e].name) : NULL;
            match = r == NULL || !ui_avail(r) || r->get() == v;
        }
        if (match)
        {
            return level;
        }
    }
    return -1;   // CUSTOM
}

static void nl_quality_set(int level)
{
    for (int e = 0; e < UI_N(kNlLevels); ++e)
    {
        const int v = kNlLevels[e].v[level < 0 ? 0 : (level > 3 ? 3 : level)];
        UiRow* r = v >= 0 ? nl_find(kNlLevels[e].name) : NULL;
        if (r != NULL && ui_avail(r) && ui_choice_ok(r, v))
        {
            ui_set_row(r, v);
        }
    }
}

static UiRow g_nlQualityRow = { NULL, "Quality",
    "Sets the Light, Sky & Weather and World pages at once. Original: the game as it shipped. Balanced: our effects without ray "
    "tracing. High: ray-traced sun and lamp shadows and bounce light. Ultra: more rays, the full water and 3D terrain as real "
    "geometry. The Image page and 3D Walls are left as they are; change anything afterwards and this shows CUSTOM.",
    "the sum of the options", kNlQuality, 4, -1, NULL, nl_quality_get, nl_quality_set, NULL, NULL, NULL, -1, "QUALITY" };

// the page being built: copies of rows (a section title, or indented under the row above) and their sliders
static UiRow g_nlPageRows[6][24];
static UiSlider g_nlPageAdv[6][40];

struct NlPageBuild
{
    UiRow* rows;
    int n;
    UiSlider* adv;
    int nAdv;
};

static UiRow* nl_add(NlPageBuild& b, const UiRow* src, const char* section, int sub = 0, const char* label = NULL)
{
    if (src == NULL || b.n >= 24)
    {
        return NULL;
    }
    UiRow* r = &b.rows[b.n++];
    *r = *src;
    r->section = section;
    r->indent = sub ? 24.0f : 0.0f;
    r->tuneOpen = 0;
    if (label != NULL)
    {
        r->label = label;
    }
    return r;
}

// every slider of `src` whose key is in the table, under the row named beside it (its Tune)
struct NlTune
{
    const char* slider;
    const char* owner;
};
static const NlTune kNlTunes[] = {
    { "light_sun_size", "Sun Shadows" }, { "light_flashlight", "Lamp Shadows" },
    { "light_cs_contrast", "Contact Shadows" }, { "light_cs_reach", "Contact Shadows" }, { "light_cs_thickness", "Contact Shadows" },
    { "light_cs_fade", "Contact Shadows" }, { "light_motion_blur", "Motion Blur" },
    { "light_ao_radius", "Ambient Occlusion" }, { "light_ao_strength", "Ambient Occlusion" },
    { "light_indirect_radius", "Global Illumination" }, { "light_indirect_strength", "Global Illumination" },
    { "light_gi_strength", "Global Illumination" },
    { "exposure_ev", "eye_adaptation" }, { "adaptation_strength", "eye_adaptation" }, { "night_stops", "eye_adaptation" },
    { "light_haze", "Sky & Fog" }, { "cloud_amount", "clouds" }, { "cloud_light", "clouds" },
    { "light_sharpness", "Upscaling" }, { "light_custom_scale", "Upscaling" }, { "light_paper_white", "HDR" },
    { "light_mip_bias", "Upscaling" }, { "light_peak_nits", "HDR" }, { "light_f_number", "Photo mode" },
    { "film_strength", "film_print" }, { "film_exposure", "film_print" }, { "film_flash", "film_print" },
    { "film_saturation", "film_print" }, { "print_contrast", "film_print" }, { "printer_red", "film_print" },
    { "printer_green", "film_print" }, { "printer_blue", "film_print" }, { "game_contrast_kept", "film_print" },
    { "halation_strength", "halation" }, { "grain_amount", "film_grain" },
    { "dof_hdr_cap", "dof_bright_bokeh" }, { "dof_squeeze", "dof_oval_bokeh" },
    { "hitmarker_size", "hitmarker" }, { "hitmarker_opacity", "hitmarker" } };

static void nl_add_sliders(NlPageBuild& b, const UiSlider* src, int n)
{
    for (int k = 0; k < n && b.nAdv < 40; ++k)
    {
        for (int t = 0; t < UI_N(kNlTunes); ++t)
        {
            if (src[k].key == NULL || strcmp(src[k].key, kNlTunes[t].slider) != 0)
            {
                continue;
            }
            int owner = 0;
            for (int i = 0; i < b.n; ++i)
            {
                if ((b.rows[i].key != NULL && strcmp(b.rows[i].key, kNlTunes[t].owner) == 0) ||
                    strcmp(b.rows[i].label, kNlTunes[t].owner) == 0)
                {
                    owner = i + 1;
                    break;
                }
            }
            if (owner != 0)   // its row is on this page
            {
                UiSlider* sl = &b.adv[b.nAdv++];
                *sl = src[k];
                sl->owner = owner;
            }
            break;
        }
    }
}

static NlPageBuild nl_page(int p)
{
    NlPageBuild b = { g_nlPageRows[p], 0, g_nlPageAdv[p], 0 };
    return b;
}

static void nl_put_page(int p, const char* tab, int resettable, const NlPageBuild& b)
{
    UiPage* pg = &g_uiPages[p];
    pg->tab = tab;
    pg->title = "NBGO";
    pg->preset = 0;   // HOME's Quality does it for every page
    pg->resettable = resettable;
    pg->rows = b.rows;
    pg->nRows = b.n;
    pg->adv = b.adv;
    pg->nAdv = b.nAdv;
    nl_wire_off(pg);   // what does nothing under another choice
}

// companion_start, after the saved choices were applied through our original pages: the companion layout
static void nl_install_pages(void)
{
    const UiRow* L = g_nlLightRows;
    const int nL = UI_N(g_nlLightRows);
    const UiRow* A = g_nlAtmoRows;
    const int nA = UI_N(g_nlAtmoRows);
    const UiRow* I = g_nlImageRows;
    const int nI = UI_N(g_nlImageRows);

    NlPageBuild home = nl_page(0);
    nl_add(home, &g_nlQualityRow, "QUALITY");
    nl_add(home, nl_orig(g_uiSystemRows, UI_N(g_uiSystemRows), "Original game look"), "COMPARE");
    nl_add(home, nl_orig(g_uiSystemRows, UI_N(g_uiSystemRows), "Photo mode"), "PHOTO MODE");
    g_nlQualityRow.def = -1;
    nl_add_sliders(home, g_nlImageAdv, UI_N(g_nlImageAdv));   // the free camera's f-stop, under Photo mode

    NlPageBuild light = nl_page(1);
    nl_add(light, nl_orig(const_cast<UiRow*>(L), nL, "Sun Shadows"), "SHADOWS");
    nl_add(light, nl_orig(const_cast<UiRow*>(L), nL, "Shadow Map Detail"), NULL, 1);
    nl_add(light, nl_orig(const_cast<UiRow*>(L), nL, "Contact Shadows"), NULL);
    nl_add(light, nl_orig(const_cast<UiRow*>(L), nL, "Lamp Shadows"), NULL);
    nl_add(light, nl_orig(const_cast<UiRow*>(L), nL, "Lamp Shadow Rays"), NULL, 1);
    nl_add(light, nl_orig(const_cast<UiRow*>(L), nL, "Global Illumination"), "BOUNCE LIGHT AND SHADE");
    nl_add(light, nl_orig(const_cast<UiRow*>(L), nL, "Bounce Light Rays"), NULL, 1);
    nl_add(light, nl_orig(const_cast<UiRow*>(L), nL, "Ambient Occlusion"), NULL);
    nl_add(light, nl_orig(const_cast<UiRow*>(L), nL, "Reflections"), "REFLECTIONS");
    nl_add(light, nl_orig(g_uiLightRows, UI_N(g_uiLightRows), "eye_adaptation"), "EXPOSURE");
    nl_add_sliders(light, g_nlLightAdv, UI_N(g_nlLightAdv));
    nl_add_sliders(light, g_uiLightAdv, UI_N(g_uiLightAdv));

    NlPageBuild sky = nl_page(2);
    nl_add(sky, nl_orig(const_cast<UiRow*>(A), nA, "Volumetric Fog"), "SKY AND FOG", 0, "Sky & Fog");
    nl_add(sky, &g_nlLocalAirRow, NULL, 1);
    nl_add(sky, nl_orig(const_cast<UiRow*>(A), nA, "clouds"), "CLOUDS", 0, "Clouds");
    nl_add(sky, &g_nlCloudsDarkRow, NULL, 1);
    nl_add_sliders(sky, g_nlAtmoAdv, UI_N(g_nlAtmoAdv));

    NlPageBuild world = nl_page(3);
    nl_add(world, nl_orig(g_nlWorldRows, UI_N(g_nlWorldRows), "View Distance"), "VIEW DISTANCE");
    g_nlWaterRow.def = nl_water_get();
    g_nlTerrainRow.def = nl_terrain_get();
    nl_add(world, &g_nlWaterRow, "WATER");
    UiRow* river = nl_add(world, nl_orig(g_uiWaterRows, UI_N(g_uiWaterRows), "Dynamic River Flow"), NULL, 1, "River Flow");
    if (river != NULL)
    {
        river->shown = nl_water_on;
    }
    nl_add(world, &g_nlTerrainRow, "GROUND");
    nl_add(world, nl_orig(g_uiWorldRows, UI_N(g_uiWorldRows), "ground_detail_intensity"), NULL, 1);
    nl_add(world, nl_orig(g_uiWorldRows, UI_N(g_uiWorldRows), "Footprints"), NULL);
    nl_add(world, nl_orig(g_uiWorldRows, UI_N(g_uiWorldRows), "Tessellated Depth"), NULL, 1, "Deep Prints");
    nl_add(world, nl_orig(g_uiWorldRows, UI_N(g_uiWorldRows), "wall_detail"), "WALLS");
    nl_add(world, nl_orig(g_uiWorldRows, UI_N(g_uiWorldRows), "wall_detail_intensity"), NULL, 1);

    NlPageBuild image = nl_page(4);
    nl_add(image, nl_orig(const_cast<UiRow*>(I), nI, "Upscaling"), "UPSCALING AND FRAMES");
    nl_add(image, nl_orig(const_cast<UiRow*>(I), nI, "Upscaler"), NULL, 1);
    nl_add(image, nl_orig(const_cast<UiRow*>(I), nI, "DLSS Preset"), NULL, 1);
    nl_add(image, nl_orig(const_cast<UiRow*>(I), nI, "Frame Generation"), NULL);
    nl_add(image, nl_orig(const_cast<UiRow*>(I), nI, "Frame Rate"), NULL);
    nl_add(image, nl_orig(const_cast<UiRow*>(I), nI, "HDR"), "HDR");
    nl_add(image, nl_orig(const_cast<UiRow*>(I), nI, "Motion Blur"), "MOTION BLUR");
    nl_add(image, nl_orig(g_uiImageRows, UI_N(g_uiImageRows), "film_print"), "FILTERS");
    nl_add(image, nl_orig(g_uiImageRows, UI_N(g_uiImageRows), "filter_intensity"), NULL, 1);
    nl_add(image, nl_orig(g_uiImageRows, UI_N(g_uiImageRows), "print_timing"), NULL, 1);
    nl_add(image, nl_orig(g_uiImageRows, UI_N(g_uiImageRows), "halation"), NULL, 1);
    nl_add(image, nl_orig(g_uiImageRows, UI_N(g_uiImageRows), "film_grain"), NULL, 1);
    nl_add(image, nl_orig(g_uiImageRows, UI_N(g_uiImageRows), "dof_bright_bokeh"), "CUTSCENE LENS");
    nl_add(image, nl_orig(g_uiImageRows, UI_N(g_uiImageRows), "dof_oval_bokeh"), NULL);
    nl_add_sliders(image, g_nlImageAdv, UI_N(g_nlImageAdv));
    nl_add_sliders(image, g_uiImageAdv, UI_N(g_uiImageAdv));

    NlPageBuild more = nl_page(5);
    nl_add(more, nl_orig(g_uiGameplayRows, UI_N(g_uiGameplayRows), "hitmarker"), "GAMEPLAY");
    nl_add(more, nl_orig(g_uiGameplayRows, UI_N(g_uiGameplayRows), "buddy_dog"), NULL);
    nl_add(more, nl_orig(g_uiSystemRows, UI_N(g_uiSystemRows), "status_text"), "SYSTEM");
    nl_add(more, nl_orig(g_uiSystemRows, UI_N(g_uiSystemRows), "Developer tools"), NULL);
    nl_add(more, nl_orig(g_uiSystemRows, UI_N(g_uiSystemRows), "Credits"), "ABOUT");
    nl_add(more, nl_orig(g_uiSystemRows, UI_N(g_uiSystemRows), "Reset everything"), "RESET");
    nl_add_sliders(more, g_uiGameplayAdv, UI_N(g_uiGameplayAdv));

    nl_put_page(0, "HOME", 0, home);
    nl_put_page(1, "LIGHT", 1, light);
    nl_put_page(2, "SKY & WEATHER", 1, sky);
    nl_put_page(3, "WORLD", 1, world);
    nl_put_page(4, "IMAGE", 1, image);
    nl_put_page(5, "MORE", 0, more);
    kUiPageCount = 6;
    g_uiPage = 0;
    g_uiSel = 0;
}
