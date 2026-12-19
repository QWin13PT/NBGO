// In-game settings menu (ADR-0028). Dear ImGui 1.92.9 (MIT, third_party/imgui), drawn on the
// game's own context right after Fox's final copy-to-screen draw (blit PS 4ec0a8a72d2b4f2c).
// No Present hook: Present + IHHook crashes (ADR-0007/0008).
//
// Included once by mgsvcs_core.cpp after the feature globals; everything here is file-static.
// Threading: the blit draw runs on a game render thread, window messages on the window thread.
// One critical section guards the ImGui context between them.

#include "imgui.h"
#include "backends/imgui_impl_win32.h"
#include "backends/imgui_impl_dx11.h"
#include "mgsvcs_ffnt.h"

extern IMGUI_IMPL_API LRESULT ImGui_ImplWin32_WndProcHandler(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam);
void mgsvcs_imgui_dx11_set_context(ID3D11DeviceContext* ctx);  // mgsvcs_imgui_dx11.cpp

static CRITICAL_SECTION g_menuLock;
static volatile LONG g_menuLockReady = 0;
static volatile int g_menuVisible = 0;
static int g_menuReady = 0;
static int g_menuFailed = 0;
static HWND g_menuHwnd = NULL;
static WNDPROC g_menuPrevProc = NULL;
static ID3D11DeviceContext* g_menuImmediate = NULL;
static float g_menuScale = 1.0f;
static int g_menuAoDirty = 0;
static char g_menuStatus[128] = "";
static DWORD g_menuStatusTick = 0;

static void menu_lock_init(void)
{
    if (InterlockedCompareExchange(&g_menuLockReady, 1, 0) == 0)
    {
        InitializeCriticalSection(&g_menuLock);
        InterlockedExchange(&g_menuLockReady, 2);
    }
    while (g_menuLockReady != 2)
    {
        Sleep(0);
    }
}

static int is_menu_input_msg(UINT msg)
{
    return (msg >= WM_MOUSEFIRST && msg <= WM_MOUSELAST) || (msg >= WM_KEYFIRST && msg <= WM_KEYLAST) ||
        msg == WM_INPUT;
}

static LRESULT CALLBACK menu_wndproc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    fps_key_message(msg, wp, lp);   // FPS hotkeys latched here (mgsvcs_fps_cam.h): taps survive low frame rates
    if ((g_menuVisible || photo_needs_frame()) && g_menuReady)
    {
        EnterCriticalSection(&g_menuLock);
        ImGui_ImplWin32_WndProcHandler(hwnd, msg, wp, lp);
        LeaveCriticalSection(&g_menuLock);
        if (is_menu_input_msg(msg))
        {
            // Keep mouse/keyboard away from the game while the menu is open. WM_INPUT still needs
            // DefWindowProc so Windows frees the raw-input packet.
            return msg == WM_INPUT ? DefWindowProcW(hwnd, msg, wp, lp) : 0;
        }
    }
    return CallWindowProcW(g_menuPrevProc, hwnd, msg, wp, lp);
}

struct MenuWindowSearch
{
    DWORD pid;
    HWND best;
    LONG area;
};

static BOOL CALLBACK menu_enum_window(HWND hwnd, LPARAM lp)
{
    MenuWindowSearch* s = reinterpret_cast<MenuWindowSearch*>(lp);
    DWORD pid = 0;
    wchar_t cls[64] = {};
    RECT r = {};
    GetWindowThreadProcessId(hwnd, &pid);
    if (pid != s->pid || !IsWindowVisible(hwnd) || GetWindow(hwnd, GW_OWNER) != NULL)
    {
        return TRUE;
    }
    GetClassNameW(hwnd, cls, 63);
    if (wcscmp(cls, L"mgsvcs_dummy_swc") == 0)
    {
        return TRUE;
    }
    GetClientRect(hwnd, &r);
    if ((r.right - r.left) * (r.bottom - r.top) > s->area)
    {
        s->area = (r.right - r.left) * (r.bottom - r.top);
        s->best = hwnd;
    }
    return TRUE;
}

// Size of the render target currently bound on ctx (the swapchain image at the final blit).
static int menu_target_size(ID3D11DeviceContext* ctx, UINT* w, UINT* h)
{
    ID3D11RenderTargetView* rtv = NULL;
    ID3D11Resource* res = NULL;
    ID3D11Texture2D* tex = NULL;
    D3D11_TEXTURE2D_DESC desc = {};
    ctx->OMGetRenderTargets(1, &rtv, NULL);
    if (rtv == NULL)
    {
        return 0;
    }
    rtv->GetResource(&res);
    rtv->Release();
    if (res == NULL)
    {
        return 0;
    }
    if (SUCCEEDED(res->QueryInterface(__uuidof(ID3D11Texture2D), reinterpret_cast<void**>(&tex))) && tex)
    {
        tex->GetDesc(&desc);
        tex->Release();
    }
    res->Release();
    *w = desc.Width;
    *h = desc.Height;
    return desc.Width > 0 && desc.Height > 0;
}

static int menu_init_locked(ID3D11DeviceContext* ctx, UINT height)
{
    ID3D11Device* device = NULL;
    MenuWindowSearch search = { GetCurrentProcessId(), NULL, 0 };
    char line[128];

    EnumWindows(menu_enum_window, reinterpret_cast<LPARAM>(&search));
    if (search.best == NULL)
    {
        log_core("mgsvcs_core: menu: game window not found");
        return 0;
    }
    ctx->GetDevice(&device);
    if (device == NULL)
    {
        return 0;
    }
    device->GetImmediateContext(&g_menuImmediate);
    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = NULL;  // window layout is not saved; settings go to mgsvcs.ini
    io.LogFilename = NULL;
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
    if (g_menuGameFont[0] != 0)
    {
        ffnt_add_menu_font(g_menuGameFont, g_menuGameFontSize > 6.0f ? g_menuGameFontSize : 17.0f);
    }
    ImGui::StyleColorsDark();
    g_menuScale = height > 0 ? (float)height / 1080.0f : 1.0f;
    if (g_menuScale < 1.0f)
    {
        g_menuScale = 1.0f;
    }
    ImGuiStyle& style = ImGui::GetStyle();
    style.ScaleAllSizes(g_menuScale);
    style.FontScaleMain = g_menuScale * 1.25f;
    style.WindowRounding = 6.0f * g_menuScale;
    style.Colors[ImGuiCol_WindowBg].w = 0.92f;
    if (!ImGui_ImplWin32_Init(search.best) || !ImGui_ImplDX11_Init(device, g_menuImmediate))
    {
        device->Release();
        log_core("mgsvcs_core: menu: ImGui backend init failed");
        return 0;
    }
    device->Release();
    g_menuHwnd = search.best;
    g_menuPrevProc = reinterpret_cast<WNDPROC>(
        SetWindowLongPtrW(g_menuHwnd, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(&menu_wndproc)));
    sprintf_s(line, sizeof(line), "mgsvcs_core: menu ready (ImGui %s, hwnd %p, scale %.2f, input %s)",
        ImGui::GetVersion(), (void*)g_menuHwnd, (double)g_menuScale, g_menuPrevProc ? "hooked" : "NOT hooked");
    log_core(line);
    return 1;
}

// ---- mgsvcs.ini writer: replace "key = value" inside [section], or append it to the section ----

static int ini_set_value(const char* section, const char* key, const char* value)
{
    char* src = read_whole_file("mgsvcs.ini");
    FILE* f = NULL;
    char header[64];
    const char* sec;
    const char* p;
    const char* sec_end;
    size_t key_len = strlen(key);
    if (src == NULL)
    {
        return 0;
    }
    sprintf_s(header, sizeof(header), "[%s]", section);
    sec = strstr(src, header);
    if (sec == NULL || fopen_s(&f, "mgsvcs.ini", "wb") != 0 || f == NULL)
    {
        free(src);
        return 0;
    }
    sec_end = strstr(sec + 1, "\n[");
    if (sec_end == NULL)
    {
        sec_end = src + strlen(src);
    }
    // Find a line in the section that starts with key, then spaces, then '='.
    for (p = strchr(sec, '\n'); p != NULL && p < sec_end; p = strchr(p + 1, '\n'))
    {
        const char* q = p + 1;
        if (strncmp(q, key, key_len) == 0)
        {
            const char* r = q + key_len;
            while (*r == ' ' || *r == '\t')
            {
                ++r;
            }
            if (*r == '=')
            {
                const char* eol = q;
                while (*eol != 0 && *eol != '\r' && *eol != '\n')
                {
                    ++eol;
                }
                fwrite(src, 1, (size_t)(q - src), f);
                fprintf(f, "%s = %s", key, value);
                fputs(eol, f);
                fclose(f);
                free(src);
                return 1;
            }
        }
    }
    // Not present: insert after the section header line.
    p = strchr(sec, '\n');
    if (p == NULL)
    {
        fputs(src, f);
        fprintf(f, "\r\n%s = %s\r\n", key, value);
    }
    else
    {
        fwrite(src, 1, (size_t)(p + 1 - src), f);
        fprintf(f, "%s = %s\r\n", key, value);
        fputs(p + 1, f);
    }
    fclose(f);
    free(src);
    return 1;
}

static int ini_set_float(const char* section, const char* key, float v)
{
    char buf[32];
    sprintf_s(buf, sizeof(buf), "%.3f", (double)v);
    return ini_set_value(section, key, buf);
}

static int ini_set_int(const char* section, const char* key, int v)
{
    char buf[32];
    sprintf_s(buf, sizeof(buf), "%d", v);
    return ini_set_value(section, key, buf);
}

// Every setting the menu saves: one table for Save, Reset to defaults and the per-section resets.
struct MenuFloatSetting
{
    const char* section;
    const char* key;
    float* value;
    float builtIn;   // value at start-up before mgsvcs.ini (fallback when mgsvcs_defaults.ini is missing)
};

struct MenuIntSetting
{
    const char* section;
    const char* key;
    int* value;
    int builtIn;
};

static MenuFloatSetting g_menuFloats[] = {
    { "ground", "print_depth", &g_gDepth, 0.0f },
    { "clouds", "cover", &g_cloudsCover, 0.0f },
    { "clouds", "base_offset", &g_cloudsBase, 0.0f },
    { "clouds", "wind", &g_cloudsWind, 0.0f },
    { "clouds", "wind_dir", &g_cloudsWindDir, 0.0f },
    { "clouds", "density", &g_cloudsDensity, 0.0f },
    { "clouds", "erosion", &g_cloudsErosion, 0.0f },
    { "clouds", "ambient", &g_cloudsAmbient, 0.0f },
    { "clouds", "powder", &g_cloudsPowder, 0.0f },
    { "clouds", "brightness", &g_cloudsBright, 0.0f },
    { "probe_gi", "strength", &g_pgStrength, 1.0f },   // ADR-0064
    { "clouds", "step", &g_cloudsStep, 0.0f },
    { "clouds", "fresh", &g_cloudsFresh, 0.0f },
    { "ground", "rim", &g_gRim, 0.0f },
    { "ground", "compact", &g_gCompact, 0.0f },
    { "ground", "recover_seconds", &g_gFade, 0.0f },
    { "ground", "contact_height", &g_gContactH, 0.0f },
    { "ground", "below_ground", &g_gBelow, 0.0f },
    { "ground", "bump", &g_gBump, 0.0f },
    { "ground", "range", &g_gRange, 0.0f },
    { "ground", "block_height", &g_gBlockH, 0.0f },
    { "ground", "soft_sand", &g_gSoftSand, 0.0f },
    { "ground", "soft_soil", &g_gSoftSoil, 0.0f },
    { "ground", "soft_rock", &g_gSoftRock, 0.0f },
    { "ground", "soft_grass", &g_gSoftGrass, 0.0f },
    { "ground", "soft_other", &g_gSoftOther, 0.0f },
    { "ground", "soft_road", &g_gSoftRoad, 0.0f },
    { "ground", "tess_edge", &g_gTessEdge, 0.0f },
    { "ground", "grass_angle", &g_gGrassAngle, 0.0f },
    { "ground", "grass_radius", &g_gGrassRadius, 0.0f },
    { "ground", "grass_recover", &g_gGrassRecover, 0.0f },
    { "ground", "body_height", &g_gLieHeight, 0.0f },
    { "ground", "body_press", &g_gLiePress, 0.0f },
    { "lighting", "contact_radius", &g_lmContactRadius, 1.0f },
    { "lighting", "ray_contact_radius", &g_lmRayContactRadius, 0.1f },
    { "lighting", "interior_lift_max", &g_lmLiftMax, 16.0f },
    { "lighting", "interior_lift_knee", &g_lmLiftKnee, 0.6f },
    { "lighting", "interior_lift_power", &g_lmLiftPower, 0.5f },
    { "ao", "intensity", &g_aoIntensity, 0.0f },
    { "ao", "radius", &g_aoRadius, 0.0f },
    { "contact_shadows", "strength", &g_csStrength, 0.0f },
    { "sun_shadow", "softness", &g_sunSoftness, 0.12f },
    { "sun_shadow", "max_penumbra", &g_sunMaxPen, 0.5f },
    { "sun_shadow", "edge_contrast", &g_sunContrast, 2.0f },
    { "sun_shadow", "bias", &g_sunBias, 0.01f },
    { "sun_brdf", "skin_dual_lobe", &g_brdfSkin, 1.0f },
    { "sun_brdf", "burley_diffuse", &g_brdfBurley, 0.0f },
    { "sun_brdf", "grazing", &g_brdfGrazing, 0.0f },
    { "local_light_shadows", "strength", &g_llsStrength, 1.0f },
    { "local_light_shadows", "voxel_shadows", &g_llsVoxel, 1.0f },
    { "voxel_gi", "rt_ao_strength", &g_vxAoStrength, 1.0f },
    { "voxel_gi", "rt_ao_radius", &g_vxAoRadius, 12.0f },
    { "voxel_gi", "rt_ao_power", &g_vxAoPower, 1.5f },
    { "voxel_gi", "rt_gi_intensity", &g_vxGiIntensity, 1.0f },
    { "voxel_gi", "rt_gi_reach", &g_vxGiReach, 20.0f },
    { "voxel_gi", "rt_sun_scale", &g_vxSunScale, 1.0f },
    { "voxel_gi", "lamp_memory", &g_lampMemSec, 8.0f },
    { "voxel_gi", "contact_ao", &g_vxAoContact, 0.5f },
    { "voxel_gi", "ambient_keep", &g_vxAmbKeep, 1.0f },
    { "voxel_gi", "ambient_takeover", &g_skyTakeover, 0.0f },
    { "voxel_gi", "pt_blend", &g_vxPtBlend, 0.15f },
    { "voxel_gi", "near_field_mix", &g_nfMix, 0.0f },
    { "voxel_gi", "near_field_reach", &g_nfReach, 12.0f },
    { "voxel_gi", "pt_reach", &g_vxPtReach, 40.0f },
    { "exposure", "strength", &g_expStrength, 0.6f },
    { "exposure", "adapt_seconds", &g_expSeconds, 45.0f },
    { "exposure", "max_darken", &g_expMinK, 0.15f },
    { "exposure", "night_strength", &g_expNight, 0.0f },
    { "exposure", "night_allow", &g_expNightAllow, 3.0f },
    { "exposure", "night_darkness", &g_expNightDark, 3.0f },   // ADR-0063 am. 3 (also the menu's [ui] night_stops)
    { "voxel_gi", "rt_gi_ss_share", &g_vxSsShare, 0.6f },
    { "voxel_gi", "multi_bounce", &g_vxMultiBounce, 0.6f },
    { "voxel_gi", "rt_refl_strength", &g_vxReflStrength, 1.0f },
    { "voxel_gi", "rt_refl_max_rough", &g_vxReflMaxRough, 0.7f },
    { "voxel_gi", "rt_refl_cone", &g_vxReflCone, 1.0f },
    { "voxel_gi", "rt_sky_scale", &g_vxSkyScale, 1.0f },
    { "voxel_gi", "rt_lamp_scale", &g_vxLampScale, 1.0f },
    { "local_light_shadows", "light_size", &g_llsLightSize, 0.15f },
    { "radiance_cache", "sky_strength", &g_svStrength, 1.0f },
    { "local_light_shadows", "max_ray", &g_llsRay, 1.0f },
    { "local_light_shadows", "thickness", &g_llsThickness, 0.35f },
    { "local_light_shadows", "light_body", &g_llsBody, 0.3f },
    { "local_light_shadows", "bias", &g_llsBias, 0.03f },
    { "shafts", "intensity", &g_shaftIntensity, 2.0f },
    { "shafts", "density", &g_shaftDensity, 0.0008f },
    { "shafts", "fog_scale", &g_shaftFogScale, 1.5f },
    { "shafts", "night_boost", &g_shaftNight, 0.7f },
    { "shafts", "anisotropy", &g_shaftAniso, 0.55f },
    { "shafts", "max_distance", &g_shaftDist, 80.0f },
    { "shafts", "extinction", &g_shaftExtinction, 0.5f },
    { "gi", "intensity", &g_giIntensity, 0.0f },
    { "gi", "radius", &g_giRadius, 0.0f },
    { "gi", "thickness", &g_giThickness, 0.0f },
    { "gi", "falloff", &g_giExp, 0.0f },
    { "gi", "backface", &g_giBackface, 0.0f },
    { "gi", "saturation", &g_giSaturation, 0.0f },
    { "gi", "ao_strength", &g_giAoStrength, 0.0f },
    { "gi", "multibounce", &g_giMultiBounce, 0.0f },
    { "gi", "ambient_level", &g_giAmbient, 0.0f },
    { "tonemap", "hue", &g_toneHue, 0.0f },
    { "tonemap", "gt_max", &g_gtMax, 0.0f },
    { "tonemap", "gt_contrast", &g_gtContrast, 0.0f },
    { "tonemap", "gt_linear_start", &g_gtLinStart, 0.0f },
    { "tonemap", "gt_linear_length", &g_gtLinLength, 0.0f },
    { "tonemap", "gt_black", &g_gtBlack, 0.0f },
    { "tonemap", "gt_pedestal", &g_gtPedestal, 0.0f },
    { "grade", "contrast", &g_gradeContrast, 0.0f },
    { "grade", "saturation", &g_gradeSaturation, 0.0f },
    { "water", "wave_height", &g_waterHeight, 0.0f },
    { "water", "ocean2_wave_height", &g_o2WaveHeight, 0.5f },
    { "water", "ocean2_waves_to", &g_o2Far, 4000.0f },
    { "water", "ocean2_sun", &g_o2Sun, 1.0f },
    { "water", "ocean2_sky", &g_o2Sky, 1.0f },
    { "water", "ocean2_reflections", &g_o2Refl, 1.0f },
    { "water", "ocean2_contact_foam", &g_o2Contact, 1.0f },
    { "water", "ocean2_wave_size", &g_o2Size, 0.4f },
    { "water", "ocean2_tiling_breakup", &g_o2AntiTile, 1.0f },
    { "water", "ocean2_sun_glint", &g_o2Glint, 1.0f },
    { "water", "ocean2_translucency", &g_o2Transl, 0.0f },
    { "water", "ocean2_scattering", &g_o2Scatter, 1.0f },
    { "water", "ocean2_body_brightness", &g_o2Body, 2.0f },
    { "water", "ocean2_translucency_r", &g_o2TranslCol[0], 0.25f },
    { "water", "ocean2_translucency_g", &g_o2TranslCol[1], 0.7f },
    { "water", "ocean2_translucency_b", &g_o2TranslCol[2], 0.6f },
    { "water", "choppiness", &g_waterChop, 0.0f },
    { "water", "wind_speed", &g_waterWind, 0.0f },
    { "water", "wind_dir", &g_waterWindDir, 0.0f },
    { "water", "fetch", &g_waterFetch, 0.0f },
    { "water", "spread", &g_waterSpread, 0.0f },
    { "water", "impact_foam", &g_waterImpactFoam, 0.0f },
    { "water", "spray", &g_waterSpray, 0.0f },
    { "water", "waterline_weathering", &g_waterWeathering, 0.0f },
    { "water", "wet_dry_speed", &g_waterWetDry, 0.0f },
    { "water", "swell_height", &g_waterSwell, 0.0f },
    { "water", "swell_period", &g_waterSwellPeriod, 0.0f },
    { "water", "swell_dir", &g_waterSwellDir, 0.0f },
    { "water", "body_brightness", &g_waterBodyBright, 0.0f },
    { "water", "fade_end", &g_waterFadeEnd, 0.0f },
    { "water", "detail", &g_waterDetail, 0.0f },
    { "water", "intensity", &g_waterIntensity, 0.0f },
    { "water", "refraction", &g_waterRefraction, 0.0f },
    { "water", "clarity", &g_waterClarity, 0.0f },
    { "water", "depth_scale", &g_waterDepthScale, 2.0f },
    { "water", "subsurface", &g_waterSss, 0.0f },
    { "water", "specular", &g_waterSpec, 0.0f },
    { "water", "glitter", &g_waterGlitter, 0.0f },
    { "water", "foam", &g_waterFoam, 0.0f },
    { "water", "whitecap_threshold", &g_waterFoamBias, 0.0f },
    { "water", "foam_decay", &g_waterFoamDecay, 0.0f },
    { "water", "foam_sharpness", &g_waterFoamSharp, 0.0f },
    { "water", "foam_persistence", &g_waterFoamPersist, 0.0f },
    { "water", "shore_width", &g_waterShore, 0.0f },
    { "water", "river_flow", &g_waterRiverFlow, 0.0f },
    { "water", "river_foam", &g_waterRiverFoam, 0.0f },
    { "water", "river_clarity", &g_waterRiverClarity, 0.0f },
    { "water", "ripples", &g_waterRipple, 0.0f },
    { "water", "river_wave_height", &g_waterRiverWaveAmp, 0.0f },
    { "water", "river_wave_scale", &g_waterRiverWaveScale, 0.0f },
    { "water", "river_flow_speed", &g_waterRiverFlowSpeed, 0.0f },
    { "water", "river_tess_px", &g_waterRiverTessPx, 0.0f },
    { "water", "rain_ripples", &g_waterRainRipples, 0.0f },
    { "water", "caustics_under", &g_waterCausticUnder, 0.0f },
    { "water", "caustics_reflect", &g_waterCausticReflect, 0.0f },
    { "water", "river_interact_height", &g_waterRiverInteractHeight, 0.0f },
    { "water", "river3_bernoulli", &g_river3Bern, 0.0f },
    { "water", "river3_chop", &g_river3Chop, 0.0f },
    { "water", "river3_flow_speed", &g_river3Speed, 0.0f },
    { "water", "river3_wake", &g_river3Wake, 0.0f },
    { "water", "river3_bank_taper", &g_river3Bank, 0.0f },
    { "water", "river3_speed_cap", &g_river3Cap, 0.0f },
    { "water", "river3_displacement", &g_river3Disp, 0.0f },
    { "water", "river3_flow_smooth", &g_river3Smooth, 0.0f },
    { "water", "river3_foam", &g_river3Foam, 0.0f },
    { "water", "river3_foam_decay", &g_river3FoamDecay, 0.0f },
    { "water", "river3_foam_shore", &g_river3FoamShore, 0.0f },
    { "water", "river3_streaks", &g_river3Streaks, 0.0f },
    { "water", "river3_flow_follow", &g_river3FlowFollow, 0.0f },
    { "water", "river3_slope", &g_river3Slope, 0.0f },
    { "water", "river3_wave_source", &g_river3WaveSource, 0.0f },
    { "water", "river3_wave_damp", &g_river3WaveDamp, 0.0f },
    { "water", "river3_reflections", &g_river3Reflect, 0.0f },
    { "water", "river3_reflect_sky", &g_river3SkyRefl, 0.0f },
    { "water", "river3_spray", &g_river3Spray, 0.0f },
    { "water", "river3_ripples", &g_river3Ripples, 0.0f },
    { "water", "river3_fine_ripples", &g_river3FineRipples, 0.0f },
    { "water", "river3_standing_waves", &g_river3Standing, 0.0f },
    { "water", "river3_v_wakes", &g_river3VWake, 0.0f },
    { "water", "river3_plant_foam", &g_river3PlantFoam, 0.0f },
    { "water", "river3_rain_ripples", &g_river3RainRipples, 0.0f },
    { "water", "river3_real_sky", &g_river3RealSky, 0.0f },
    { "water", "river3_splash_drops", &g_river3Splash, 0.0f },
    { "water", "river3_swirl", &g_river3Swirl, 0.0f },
    { "water", "river3_foam_rafts", &g_river3Rafts, 0.0f },
    { "water", "river3_foam_life", &g_river3RaftLife, 0.0f },
    { "water", "river3_foam_size", &g_river3RaftSize, 0.0f },
    { "water", "river3_mud", &g_river3Mud, 0.0f },
    { "water", "river3_mud_settle", &g_river3MudSettle, 0.0f },
    { "water", "river3_swirl_dip", &g_river3SwirlDip, 0.0f },
    { "water", "river3_swirl_friction", &g_river3SwirlFriction, 0.0f },
    { "water", "river3_wet", &g_river3Wet, 0.0f },
    { "water", "river3_look_roughness", &g_river3LookRough, 0.0f },
    { "water", "river3_look_ripple_reflect", &g_river3LookRipRefl, 0.0f },
    { "water", "river3_look_fox_waves", &g_river3LookFoxWaves, 0.0f },
    { "water", "river3_region_afghanistan", &g_river3RegionStrength[1], 0.0f },
    { "water", "river3_region_africa", &g_river3RegionStrength[2], 0.0f },
    { "water", "river3_v_wake_speed", &g_river3VWakeSpeed, 0.0f },
    { "water", "river3_flow_stretch", &g_river3FlowStretch, 0.0f },
    { "water", "river3_flow_phase", &g_river3FlowPhase, 0.0f },
    { "water", "river3_fine_source", &g_river3FineSource, 0.0f },
    { "water", "caustics", &g_waterCaustics, 0.0f },
    { "water", "sim_flowmap", &g_waterSweFlowMap, 0.0f },
    { "water", "sim_waves", &g_waterSweWaves, 0.0f },
    { "water", "sim_foam", &g_waterSweFoam, 0.0f },
};

static MenuIntSetting g_menuInts[] = {
    { "ssgi2", "enable", &g_ss2Enable, 0 },     // ADR-0066 S1 (NOW TESTING, off)
    { "probe_gi", "enable", &g_pgEnable, 0 },   // ADR-0064 P4-1 (archived, off)
    { "vgi2", "enable", &g_vg2Enable, 0 },      // ADR-0068 V2 (Light > Global Illumination: VOXEL 2, off)
    { "probe_gi", "light", &g_pgLight, 0 },     // ADR-0064: the probes' light on screen (NOW TESTING, off)
    { "probe_gi", "quality", &g_pgQuality, 1 },
    { "ground", "footprints", &g_groundOn, 0 },
    { "ground", "tessellation", &g_gTess, 0 },
    { "ground", "grass_bend", &g_gGrass, 0 },
    { "grass", "mode", &g_grMode, 0 },            // ADR-0065 G1 (WIP, off)
    { "grass", "debug_species", &g_grDebug, 0 },
    { "ground", "terrain_layers", &g_gLayers, 0 },
    { "ground", "contact_from_below", &g_gUnder, 0 },
    { "clouds", "clouds_on", &g_cloudsOn, 0 },
    { "clouds", "fox_too", &g_cloudsFoxToo, 0 },
    { "clouds", "stars", &g_cloudsStars, 0 },
    { "ground", "parallax_steps", &g_gSteps, 0 },
    { "ground", "ground_test", &g_gTest, 0 },
    { "ground", "debug", &g_gDebug, 0 },
    { "lighting", "model", &g_lightModel, 1 },
    { "lighting", "interior_lift", &g_lmInteriorLift, 0 },
    { "contact_shadows", "samples", &g_csSamples, 0 },
    { "sun_shadow", "blocker_taps", &g_sunBlockerTaps, 12 },
    { "sun_shadow", "filter_taps", &g_sunFilterTaps, 16 },
    { "sun_brdf", "ggx", &g_brdfGgx, 1 },
    { "shafts", "steps", &g_shaftSteps, 16 },
    { "local_light_shadows", "steps", &g_llsSteps, 24 },
    { "gi", "steps", &g_giSteps, 0 },
    { "gi", "rotations", &g_giRotations, 0 },
    { "gi", "ao_indirect_only", &g_giAoIndirect, 0 },
    { "gi", "ao_source", &g_giAoSource, 0 },
    { "tonemap", "curve", &g_toneCurve, 0 },
    { "water", "waves_3d", &g_waterWaves3d, 0 },
    { "water", "follow_game_wind", &g_waterFollowWind, 0 },
    { "water", "ocean_type", &g_waterOcean, 0 },
    { "water", "ocean_model", &g_ocean2On, 1 },
    { "water", "ocean2_debug_view", &g_o2Debug, 0 },
    { "water", "ocean2_sun_from_sky", &g_o2SkyLight, 1 },
    { "water", "ocean2_weather", &g_o2Weather, 1 },
    { "water", "ocean2_follow_game_wind", &g_o2FollowWind, 1 },
    { "water", "ocean2_physical_light", &g_o2PhysLight, 1 },
    { "water", "hide_fox_splash", &g_waterHideFoxSplash, 0 },
    { "water", "reflection_occlusion", &g_waterReflOcclusion, 0 },
    { "water", "body_physical", &g_waterPhysBody, 0 },
    { "water", "ssr", &g_waterSsr, 0 },
    { "water", "sky_reflection", &g_waterSkyRefl, 0 },
    { "water", "river", &g_waterRiver, 0 },
    { "water", "river_3d", &g_waterRiver3d, 0 },
    { "water", "river_interact", &g_waterRiverInteract, 0 },
    { "water", "river3_enable", &g_river3, 0 },
    { "water", "river3_debug", &g_river3Debug, 0 },
    { "water", "river3_surface", &g_river3Surface, 0 },
    { "water", "river3_whitewater", &g_river3FoxWhitewater, 0 },
    { "water", "river3_hide_fox_spray", &g_river3HideFoxSpray, 0 },
    { "water", "river3_spray_fox_look", &g_river3SprayFoxLook, 0 },
    { "water", "river3_iterations", &g_river3Iter, 0 },
    { "water", "river3_scroll", &g_river3Scroll, 0 },
    { "water", "river3_flow_layer", &g_river3Layer, 0 },
    { "water", "river3_soft_shadow", &g_river3SoftShadow, 0 },
    { "water", "river3_model_rivers", &g_waterRiverModels, 0 },
    { "water", "river3_soft_plants", &g_river3SoftPlants, 0 },
    { "water", "river3_bullet_hits", &g_river3BulletHits, 0 },
    { "water", "river3_region_look", &g_river3RegionLook, 0 },
    { "water", "river3_reflect_chain", &g_river3Chain, 0 },
    { "water", "river3_ray_reflections", &g_river3Rays, 0 },
    { "water", "river3_look", &g_river3Look, 0 },
    { "water", "underwater_photo", &g_waterUnderwater, 0 },
    { "water", "rt_reflections", &g_waterRtRefl, 0 },
    { "water", "river3_flow_jump", &g_river3FlowJump, 0 },
    { "water", "river3_reflect_occlusion", &g_river3ReflOcclusion, 0 },
    { "water", "caustics_light", &g_waterCausticLight, 0 },
    { "water", "caustics_river_sync", &g_waterCaRiverSync, 0 },
    { "water", "caustics_river_waves", &g_waterCaRiverWaves, 0 },
    { "water", "caustics_reflect_sync", &g_waterCaReflSync, 0 },
    { "water", "caustics_reflect_boost", &g_waterCaReflBoost, 0 },
    { "water", "weather_waves", &g_waterWeather, 0 },
    { "water", "weather_test", &g_waterWeatherTest, 0 },
    { "water", "interaction", &g_waterInteract, 0 },
    { "water", "simulation", &g_waterSwe, 0 },
    { "core", "status_hud", &g_statusHud, 0 },
};

static const int kMenuFloatCount = (int)(sizeof(g_menuFloats) / sizeof(g_menuFloats[0]));
static const int kMenuIntCount = (int)(sizeof(g_menuInts) / sizeof(g_menuInts[0]));

// Built-in values, captured once before mgsvcs.ini is read (menu_capture_builtins from load_config).
static void menu_capture_builtins(void)
{
    for (int i = 0; i < kMenuFloatCount; ++i)
    {
        g_menuFloats[i].builtIn = *g_menuFloats[i].value;
    }
    for (int i = 0; i < kMenuIntCount; ++i)
    {
        g_menuInts[i].builtIn = *g_menuInts[i].value;
    }
}

static void menu_save(void)
{
    int ok = 1;
    for (int i = 0; i < kMenuFloatCount; ++i)
    {
        ok &= ini_set_float(g_menuFloats[i].section, g_menuFloats[i].key, *g_menuFloats[i].value);
    }
    for (int i = 0; i < kMenuIntCount; ++i)
    {
        ok &= ini_set_int(g_menuInts[i].section, g_menuInts[i].key, *g_menuInts[i].value);
    }
    sprintf_s(g_menuStatus, sizeof(g_menuStatus), ok ? "Saved to mgsvcs.ini" : "Save failed (mgsvcs.ini missing a section?)");
    g_menuStatusTick = GetTickCount();
    log_core(ok ? "mgsvcs_core: menu saved mgsvcs.ini" : "mgsvcs_core: menu save failed");
}


// Reset settings to the shipped defaults (mgsvcs_defaults.ini, the repo INI deployed next to mgsvcs.ini;
// built-in values for keys it lacks). section = NULL: all. Live on/off switches are left alone. Not saved
// until Save.
static void menu_reset(const char* only)
{
    for (int i = 0; i < kMenuFloatCount; ++i)
    {
        if (only == NULL || _stricmp(only, g_menuFloats[i].section) == 0)
        {
            *g_menuFloats[i].value = g_menuFloats[i].builtIn;
        }
    }
    for (int i = 0; i < kMenuIntCount; ++i)
    {
        if (only == NULL || _stricmp(only, g_menuInts[i].section) == 0)
        {
            *g_menuInts[i].value = g_menuInts[i].builtIn;
        }
    }
    FILE* f = NULL;
    int fromFile = 0;
    if (fopen_s(&f, "mgsvcs_defaults.ini", "r") == 0 && f != NULL)
    {
        char line[512];
        char section[64] = "";
        fromFile = 1;
        while (fgets(line, sizeof(line), f))
        {
            if (line[0] == ';' || line[0] == '#')
            {
                continue;
            }
            if (line[0] == '[')
            {
                size_t n = 0;
                while (line[1 + n] != 0 && line[1 + n] != ']' && n < sizeof(section) - 1)
                {
                    section[n] = line[1 + n];
                    n++;
                }
                section[n] = 0;
                continue;
            }
            char* eq = strchr(line, '=');
            if (eq == NULL || (only != NULL && _stricmp(only, section) != 0))
            {
                continue;
            }
            char key[96];
            size_t k = 0;
            for (const char* c = line; c < eq && k < sizeof(key) - 1; ++c)
            {
                if (*c != ' ' && *c != '\t')
                {
                    key[k++] = *c;
                }
            }
            key[k] = 0;
            for (int i = 0; i < kMenuFloatCount; ++i)
            {
                if (_stricmp(section, g_menuFloats[i].section) == 0 && _stricmp(key, g_menuFloats[i].key) == 0)
                {
                    *g_menuFloats[i].value = (float)atof(eq + 1);
                }
            }
            for (int i = 0; i < kMenuIntCount; ++i)
            {
                if (_stricmp(section, g_menuInts[i].section) == 0 && _stricmp(key, g_menuInts[i].key) == 0)
                {
                    *g_menuInts[i].value = atoi(eq + 1);
                }
            }
        }
        fclose(f);
    }
    sprintf_s(g_menuStatus, sizeof(g_menuStatus), "%s reset to %s (Save to keep)", only != NULL ? only : "All settings",
        fromFile ? "the shipped defaults" : "built-in values (mgsvcs_defaults.ini missing)");
    g_menuStatusTick = GetTickCount();
}

// Small "Reset" button for one section (two clicks: the first arms it for 3 s).
static void menu_reset_button(const char* section)
{
    static char armed[64] = "";
    static DWORD armedTick = 0;
    char label[96];
    int isArmed = _stricmp(armed, section) == 0 && GetTickCount() - armedTick < 3000;
    sprintf_s(label, sizeof(label), "%s##reset_%s", isArmed ? "Click again to reset this section" : "Reset section to defaults", section);
    if (ImGui::SmallButton(label))
    {
        if (isArmed)
        {
            menu_reset(section);
            armed[0] = 0;
            if (_stricmp(section, "water") == 0 && g_waterOcean < kWaterOceanCount)
            {
                water_apply_ocean_preset(g_waterOcean);
            }
        }
        else
        {
            strcpy_s(armed, sizeof(armed), section);
            armedTick = GetTickCount();
        }
    }
}

// Master switch: every effect off (the game as Fox renders it) and back to how it was.
// ADR-0044 B3: also the newer layers (ray tracing, weather light, fog, clouds, eye adaptation, footprints), so "all off" and the
// snapshots' Fox pass are the game alone (the physical sky dome follows its own blend slider). ADR-0054: ground relief too
// (its 0 / 1 / 2 mode is saved and put back as is; the build is kept unless the ground goes idle, then ~17 frames to rebuild)
static volatile int* const g_menuLiveSwitches[] = { &g_aoLive, &g_csLive, &g_giLive, &g_waterLive, &g_toneLive,
    &g_gradeLive, &g_smaaLive, &g_dlaaLive, &g_bloomLive, &g_sunLive, &g_shaftLive, &g_llsLive, &g_rcLive, &g_svLive, &g_vxLive, &g_vxAoLive, &g_vxGiLive, &g_vxLightLive, &g_vxReflLive,
    &g_rtLive, &g_atmoOn, &g_atmoFogOn, &g_cloudsOn, &g_expEnable, &g_expFixed, &g_expHuman, &g_groundOn, &g_gRelief, &g_filmOn, &g_e3On,
    &g_wrVisual,
    &g_rt4Gi, &g_rt4SunApply, &g_rt4Debug, &g_rt4Lights };   // ADR-0069 (2026-10-26, human: "cant disable the effects to test")
static int g_menuAllOff = 0;

// ADR-0062 am. 5: the rock relief (mgsvcs_wall_relief.h, included before this file) follows the all-off state without
// being one of the live switches above
static int menu_all_off_now(void)
{
    return g_menuAllOff;
}
static int g_menuSavedLive[sizeof(g_menuLiveSwitches) / sizeof(g_menuLiveSwitches[0])];

static void menu_set_all_off(int off)
{
    const int n = (int)(sizeof(g_menuLiveSwitches) / sizeof(g_menuLiveSwitches[0]));
    if (off && !g_menuAllOff)
    {
        for (int i = 0; i < n; ++i)
        {
            g_menuSavedLive[i] = *g_menuLiveSwitches[i];
            *g_menuLiveSwitches[i] = 0;
        }
    }
    else if (!off && g_menuAllOff)
    {
        for (int i = 0; i < n; ++i)
        {
            *g_menuLiveSwitches[i] = g_menuSavedLive[i];
        }
    }
    g_menuAllOff = off;
    companion_set_enhancements(off ? 0 : 1);   // ADR-0070: the lighting add-on goes off and on with ours
}

// RenderDoc capture cycle (ADR-0040 U2, mgsvcs_lightmodel.h): called by the feature thread every 50 ms.
static int g_capPhase = -1;
static DWORD g_capNext = 0;
static void menu_capture_cycle_tick(void)
{
    if (g_capCycle <= 0 || !g_rdAttached)
    {
        return;
    }
    DWORD now = GetTickCount();
    if (g_capPhase >= 0 && (LONG)(now - g_capNext) < 0)
    {
        return;
    }
    g_capPhase = (g_capPhase + 1) % 3;
    g_capNext = now + (DWORD)g_capCycle * 1000u;
    if (g_capPhase == 0)
    {
        menu_set_all_off(1);
    }
    else
    {
        menu_set_all_off(0);
        g_lightModel = g_capPhase == 1 ? 0 : 1;
    }
    log_core(g_capPhase == 0 ? "mgsvcs_core: capture cycle -> Fox (all effects off), 1 beep" :
        (g_capPhase == 1 ? "mgsvcs_core: capture cycle -> Legacy, 2 beeps" : "mgsvcs_core: capture cycle -> Unified, 3 beeps"));
    for (int i = 0; i <= g_capPhase; ++i)
    {
        MessageBeep(MB_OK);
        Sleep(350);
    }
}

// Once per frame (at Fox's ambient upsample draw): which mode this frame was drawn in, for the scene export.
static void menu_mode_marker(ID3D11DeviceContext* ctx)
{
    lm_marker(ctx, g_menuAllOff ? L"mgsvcs:mode=fox" : (lm_unified() ? L"mgsvcs:mode=unified" : L"mgsvcs:mode=legacy"));
}

// ---- UI ----

// ADR-0071 am. 3: the REFLECTION NOISE switches, in mgsvcs_nblight.h (included at the end of this file)
static int nl_refl(int which);
static void nl_refl_set(int which, int on);
// 2026-10-31: the automatic test started from the menu, as its hotkey does (mgsvcs_autotest.h, included after this file, takes it)
static volatile LONG g_atMenuRun = 0;

static void menu_help(const char* text)
{
    ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.72f, 0.75f, 0.80f, 1.0f));
    ImGui::TextWrapped("%s", text);
    ImGui::PopStyleColor();
}

static void menu_about(const char* what, const char* gain)
{
    ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.72f, 0.75f, 0.80f, 1.0f));
    ImGui::TextWrapped("What it does: %s", what);
    ImGui::PopStyleColor();
    ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.62f, 0.85f, 0.65f, 1.0f));
    ImGui::TextWrapped("What you get: %s", gain);
    ImGui::PopStyleColor();
}

static void menu_off_note(const char* ini_line)
{
    ImGui::TextDisabled("Not loaded. Set %s in mgsvcs.ini and restart.", ini_line);
}

static void menu_live_toggle(const char* label, volatile int* live)
{
    bool on = *live != 0;
    if (ImGui::Checkbox(label, &on))
    {
        *live = on ? 1 : 0;
    }
}

static void menu_restart_tag(void)
{
    ImGui::SameLine();
    ImGui::TextDisabled("(restart)");
    if (ImGui::IsItemHovered())
    {
        ImGui::SetTooltip("Saved with Save; takes effect next launch.");
    }
}

// Water > Rivers > New layers: every water change not yet confirmed in game back to off (the 9 October river and the caustics as
// they were before 12 October: their old pattern and boost). Keep it up to date when a layer is added (feedback: one layer at a time).
// Confirmed in game and so left out: the V of small waves (0.5) and wet banks (1.0), the human's values of 2026-10-20.
static void water_new_layers_off(void)
{
    g_river3SoftShadow = 0;
    g_waterRiverModels = 0;
    g_river3SoftPlants = 0;
    g_river3BulletHits = 0;
    g_river3RainRipples = 0.0f;
    g_river3RegionLook = 0;
    g_river3Chain = 0;
    g_river3Rays = 0;
    g_river3Splash = 0.0f;
    g_river3Swirl = 0.0f;
    g_river3Rafts = 0.0f;
    g_river3Look = 0;
    g_waterUnderwater = 0;
    g_waterRtRefl = 0;
    g_waterCaRiverSync = 0;
    g_waterCaRiverWaves = 0;
    g_waterCaReflSync = 0;
    g_waterCaReflBoost = 1;
}

static void menu_draw_ui(void)
{
    // ADR-0044: this window is the developer tools, opened beside the end-user menu (mgsvcs_ui.h), on the right
    ImGui::SetNextWindowPos(ImVec2(ImGui::GetIO().DisplaySize.x - 600.0f * g_menuScale, 40.0f * g_menuScale),
        ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowSize(ImVec2(560.0f * g_menuScale, 640.0f * g_menuScale), ImGuiCond_FirstUseEver);
    if (!ImGui::Begin("MGSV-CS developer tools", NULL, ImGuiWindowFlags_NoCollapse))
    {
        ImGui::End();
        return;
    }
    menu_help("Changes to on/off apply instantly. Sliders marked (restart) are saved with Save and "
        "used next launch. Insert closes this menu.");
    {
        bool allOff = g_menuAllOff != 0;
        if (ImGui::Checkbox("All effects off (the game as Fox renders it)##all", &allOff))
        {
            menu_set_all_off(allOff ? 1 : 0);
        }
        ImGui::SameLine();
        static DWORD resetArmed = 0;
        int armedAll = resetArmed != 0 && GetTickCount() - resetArmed < 3000;
        if (ImGui::Button(armedAll ? "Click again to reset ALL##resetall" : "Reset all to defaults##resetall"))
        {
            if (armedAll)
            {
                menu_reset(NULL);
                if (g_waterOcean < kWaterOceanCount)
                {
                    water_apply_ocean_preset(g_waterOcean);
                }
                resetArmed = 0;
            }
            else
            {
                resetArmed = GetTickCount();
            }
        }
    }
    ImGui::Separator();

    // ADR-0062 (2026-10-24): wall relief, work in progress, off by default (mgsvcs_wall_relief.h); near the top (it was
    // missed under SIDE PROJECTS); the end-user menu has it as WORLD > 3D Walls (WIP)
    if (ImGui::CollapsingHeader("WALL RELIEF (WIP, ADR-0062): depth on the picked brick / stone walls"))
    {
        wall_relief_menu_section();
    }
    // ADR-0072 (2026-10-28): terrain blending (mgsvcs_terrain_blend.h), ARCHIVED 2026-10-29 (amendment 9): off, out of the
    // end-user menu, [terrain_blend] enable = 0 (restart to arm it again)
    if (ImGui::CollapsingHeader("TERRAIN BLEND (ARCHIVED, ADR-0072): rock feet take the ground's material"))
    {
        tblend_menu_section();
    }
    // ADR-0075 (2026-10-29): character light (mgsvcs_charlight.h), ARCHIVED 2026-10-30 (amendment 5): off, out of the end-user
    // menu, not saved; live from here
    if (ImGui::CollapsingHeader("CHARACTER LIGHT (ARCHIVED, ADR-0075): a kicker from behind the characters"))
    {
        bool on = g_clEnable != 0;
        if (ImGui::Checkbox("Character light (kicker)##clight", &on))
        {
            g_clEnable = on ? 1 : 0;
        }
        menu_help("A light from behind Snake and the other characters (Horizon / The Last of Us), its side following the sun, "
            "with a highlight into the specular light. Mask: the meshes the velocity pass draws, replayed depth-only from their "
            "G-buffer draws. Archived: not working in the human's test (2026-10-30). Live, not saved.");
        if (g_clFailed)
        {
            ImGui::TextDisabled("  The pass failed to build (see mgsvcs_core.log).");
        }
        ImGui::BeginDisabled(!on);
        ImGui::SliderFloat("Strength##clight", &g_clStrength, 0.0f, 2.0f, "%.2f");
        ImGui::SliderFloat("Width (Fresnel power)##clight", &g_clWidth, 1.5f, 8.0f, "%.1f");
        bool dbg = g_clDebug != 0;
        if (ImGui::Checkbox("Debug: the mask alone, bright green##clight", &dbg))
        {
            g_clDebug = dbg ? 1 : 0;
        }
        ImGui::EndDisabled();
    }
    // ADR-0071 am. 3 (2026-10-30): the ray-traced reflections' noise, two switches A/B'd one at a time (the add-on's
    // reflections_sky_in_rays / reflections_steady_rays); the automatic test's refl0-refl3 variants measure them
    // ADR-0070 am. 21 (2026-11-06): what the add-on's merge with Phantom FX 2.0.0 brings, one switch each
    if (ImGui::CollapsingHeader("PHANTOM FX 2.0 (NOW TESTING, ADR-0070 am. 21)", ImGuiTreeNodeFlags_DefaultOpen))
    {
        static const struct { int which; const char* label; const char* help; } kPfx2[] = {
            { 3, "Ray traced: Ultra (path tracing + Ray Reconstruction)##pfx2", "Their path tracing: traced reflections on every surface, "
                "glass and mirrors, and the sun and lamps from the rays, denoised by DLSS Ray Reconstruction. Replaces the Reflections row "
                "and the ray-traced sun and lamp shadows while on. Needs Global Illumination: RAY TRACED and DLSS running on an NVIDIA RTX "
                "GPU. Cost unmeasured here. Off = as before." },
            { 4, "Short rays##pfx2", "Global illumination's rays look 100 m and take the sky's light past that (their default; on). Off = the "
                "full length, slower." },
            { 5, "Opacity micromaps (restart)##pfx2", "Faster rays through foliage on RTX 40 and newer, from another Direct3D 12 runtime "
                "(NBGO-Lighting\\D3D12). Takes effect at the next start." },
            { 6, "Background blur: Lens##pfx2", "Their lens-shaped background blur in place of the game's. Off = the game's." },
            { 7, "Their river pass##pfx2", "Their pass over the game's river draws: traced shadow and light on the river, their caustics' "
                "hook. May fight our river: leave off unless comparing." },
        };
        for (const auto& row : kPfx2)
        {
            bool on = nl_refl(row.which) != 0;
            if (ImGui::Checkbox(row.label, &on))
            {
                nl_refl_set(row.which, on);
            }
            menu_help(row.help);
        }
    }
    if (ImGui::CollapsingHeader("REFLECTION NOISE (NOW TESTING, ADR-0071 am. 3): calmer ray-traced reflections",
            ImGuiTreeNodeFlags_DefaultOpen))
    {
        bool sky = nl_refl(1) != 0;
        if (ImGui::Checkbox("The sky in the rays##reflnoise", &sky))
        {
            nl_refl_set(1, sky);
        }
        menu_help("A reflection ray that misses carries the game's sky (its sky reflection map, with our clouds), so the "
            "denoiser cleans one signal instead of the light and a separate hit / sky share that never agreed: less flicker where "
            "a glossy surface mirrors both things and the sky. Off = as before. Needs Light > Reflections: RAY TRACED. Live.");
        bool steady = nl_refl(2) != 0;
        if (ImGui::Checkbox("Steadier rays##reflnoise", &steady))
        {
            nl_refl_set(2, steady);
        }
        menu_help("Ray directions spread evenly over the screen and from frame to frame (interleaved gradient noise + the R2 "
            "sequence) instead of plain random, and any one ray's light capped at 8x white, so the denoiser settles sooner "
            "and sparkles in the shade go. Off = as before (the water's rays too, ADR-0071 am. 4). Live.");
        bool river = g_river3Rays != 0;
        if (ImGui::Checkbox("The river in the rays##reflnoise", &river))
        {
            g_river3Rays = river ? 1 : 0;
        }
        menu_help("The river (Fox's look, as approved) takes the ray-traced reflections where the screen has nothing: banks off "
            "screen, trees behind the camera. Same switch as Water > Ray-traced reflections. The first time: ~2 s pause (two "
            "shaders compile). The sea at Mother Base reads the rays already.");
        if (!nl_refl(0))
        {
            ImGui::TextDisabled("  Light > Reflections is GAME: these do nothing until it is RAY TRACED.");
        }
        if (ImGui::Button("Run the test now##reflnoise"))
        {
            InterlockedExchange(&g_atMenuRun, 1);
        }
        menu_help("Starts the automatic test (as its hotkey does): photo mode and the game's pause on their own, then each "
            "variant in [autotest] variants (refl0 = the game's reflection, refl1 = ray traced as before, refl2 = + the sky in "
            "the rays, refl3 = + steadier rays) with still frames saved. Stand where shiny ground, metal or a vehicle is in "
            "view, close the menu, and touch nothing for about a minute and a half. Needs [autotest] enable = 1.");
    }
    // ADR-0070 am. 14 (2026-10-30): cloud shape light, ON by default since the human's A/B (mgsvcs_clouds.h g_cloudsShape)
    if (ImGui::CollapsingHeader("CLOUD SHAPE LIGHT (ON, ADR-0070 am. 14): clouds lit by their depth"))
    {
        bool shapeOn = g_cloudsShape > 0.0f;
        if (ImGui::Checkbox("Cloud shape light##shapel", &shapeOn))
        {
            g_cloudsShape = shapeOn ? 1.0f : 0.0f;
        }
        menu_help("Each cloud's soft light is weighted by how deep a point sits inside it (Guerrilla's Nubis, 2022): darker "
            "outlines and bases, lit insides, less sky light deep in, so puffs read as rounded volumes instead of flat white "
            "shapes. Overcast and rain decks are unchanged. Off = the clouds exactly as before. NBGO Lighting's clouds only; "
            "live, no restart.");
        ImGui::BeginDisabled(!shapeOn);
        ImGui::SliderFloat("Strength##shapel", &g_cloudsShape, 0.0f, 1.0f, "%.2f");
        ImGui::SliderFloat("Outline light (x)##shapel", &g_cloudsShapeEdge, 0.0f, 1.0f, "%.2f");
        ImGui::SliderFloat("Inside light (x)##shapel", &g_cloudsShapeCore, 1.0f, 2.0f, "%.2f");
        bool dbg = g_cloudsShapeDebug != 0;
        if (ImGui::Checkbox("Debug: show the depth inside the clouds (grey)##shapel", &dbg))
        {
            g_cloudsShapeDebug = dbg ? 1 : 0;
        }
        if (ImGui::Button("Back to the tested values (0.5 / 1.5)##shapel"))
        {
            g_cloudsShapeEdge = 0.5f;
            g_cloudsShapeCore = 1.5f;
        }
        ImGui::EndDisabled();
    }
    // ADR-0070 am. 15 (2026-10-30): cloud droplet phase, off by default, A/B it alone (mgsvcs_clouds.h g_cloudsMie)
    if (ImGui::CollapsingHeader("CLOUD SILVER LINING (NOW TESTING, ADR-0070 am. 15): the droplets' own scattering",
            ImGuiTreeNodeFlags_DefaultOpen))
    {
        bool mieOn = g_cloudsMie > 0.0f;
        if (ImGui::Checkbox("Droplet phase (silver lining)##mie", &mieOn))
        {
            g_cloudsMie = mieOn ? 1.0f : 0.0f;
        }
        menu_help("How sunlight bounces once off the clouds' water droplets, from NVIDIA's 2023 fit to real droplet "
            "scattering, in place of the old two-lobe guess: thin cloud near the sun glows much brighter and cloud edges "
            "within ~10 degrees of it get a brighter silver lining; real droplets scatter little sideways. Away from the sun "
            "and in overcast nothing changes. Off = exactly as before. Look toward the sun with broken cloud around it. Live.");
        ImGui::BeginDisabled(!mieOn);
        ImGui::SliderFloat("Strength##mie", &g_cloudsMie, 0.0f, 1.0f, "%.2f");
        ImGui::SliderFloat("Droplet size (micrometres)##mie", &g_cloudsMieDrop, 5.0f, 50.0f, "%.0f");
        ImGui::SliderFloat("Glow width (lower = wider)##mie", &g_cloudsMieCap, 0.90f, 0.99f, "%.3f");
        if (ImGui::Button("Back to the tested values (20 / 0.95)##mie"))
        {
            g_cloudsMieDrop = 20.0f;
            g_cloudsMieCap = 0.95f;
        }
        ImGui::EndDisabled();
    }
    // ADR-0070 am. 18 (2026-10-30): the weather's light from our clouds (W1 sky light, W2 exposure), off by default, A/B singly
    if (ImGui::CollapsingHeader("CLOUD WEATHER LIGHT (NOW TESTING, ADR-0070 am. 18): the clouds make the weather's light",
            ImGuiTreeNodeFlags_DefaultOpen))
    {
        bool w1 = g_cloudsSkyLight > 0.0f;
        if (ImGui::Checkbox("W1: sky light through our clouds##wl1", &w1))
        {
            g_cloudsSkyLight = w1 ? 1.0f : 0.0f;
        }
        menu_help("The soft light in every shade (the game's baked light and sky light) follows our clouds: more clouds than the "
            "game's weather makes = dimmer and greyer shade, fewer = brighter. With the photo-mode Clouds slider on Clear: 100 % "
            "looks overcast, not a clear day with the sun blocked. NBGO Lighting with GI and screen-space bounce off. Live.");
        ImGui::BeginDisabled(!w1);
        ImGui::SliderFloat("W1 strength##wl1", &g_cloudsSkyLight, 0.0f, 1.0f, "%.2f");
        ImGui::EndDisabled();
        bool w2 = g_cloudsExposureV2 != 0;
        if (ImGui::Checkbox("W2: the sky as bright as in clear weather##wl2", &w2))
        {
            g_cloudsExposureV2 = w2 ? 1 : 0;
        }
        menu_help("By day the sky keeps the brightness clear weather shows at this time of day, in every weather and under any "
            "amount of our clouds; the land darkens under them instead of the picture brightening. It learns clear weather's level "
            "per half hour as you play (or scrub photo mode's time on Clear). Replaces the Clouds Darken the Land hold while on. Live.");
        float wl[8] = {};
        const int got = clouds_weather_light(wl);
        ImGui::Text("Shade light x %.2f %.2f %.2f (%s) | sky lock x %.2f (weight %.2f, %d half hours known)", wl[0], wl[1], wl[2],
            got >= 8 && wl[3] > 0.5f ? "live" : "not running", g_eyeLockShown, g_eyeLockWeight, g_eyeLockBins);
        bool dbg = g_cloudsShadowDebug != 0;
        if (ImGui::Checkbox("Debug: show only the sun through our clouds (no other shadow)##wldbg", &dbg))
        {
            g_cloudsShadowDebug = dbg ? 1 : 0;
        }
        menu_help("ADR-0070 am. 20, for finding the cloud shadow fault: the lighting add-on's sun pass draws only the sun times our "
            "clouds' shadow. Where clouds cover the sun the ground is black (only the sky's soft light); object shadows vanish. "
            "If the ground stays sunlit under 100 % clouds with this on, the add-on's lookup misses; if it goes dark but the picture "
            "is still sunlit with it off, another sun light adds on top. Not saved.");
    }
    // ADR-0070 am. 16 (2026-10-30): the mid-level sheet v2, off by default, A/B it alone (mgsvcs_clouds.h g_cloudsSheetV2)
    if (ImGui::CollapsingHeader("CLOUD SHEET v2 (NOW TESTING, ADR-0070 am. 16): no white patches in clear skies",
            ImGuiTreeNodeFlags_DefaultOpen))
    {
        bool sheetV2 = g_cloudsSheetV2 != 0;
        if (ImGui::Checkbox("Mid-level sheet v2##sheet2", &sheetV2))
        {
            g_cloudsSheetV2 = sheetV2 ? 1 : 0;
        }
        menu_help("The flat altocumulus layer at 4-6 km: off in clear weather and sandstorm, where only a few flat white "
            "patches with holes showed over the cumulus; in cloudy and rain it stays behind the deck, and its soft light now "
            "falls with the sun's height like the big clouds' (it stayed white at dawn). The cirrus streaks are unchanged. "
            "Off = as before. Live.");
    }

    // Lighting v1, frozen 2026-10-21 (ADR-0044 amendment): every switch here as ticked is the frozen look (code defaults = INI).
    // The next step's switches under test go in a new NOW TESTING block above this one; everything else stays collapsed.
    if (ImGui::CollapsingHeader("NOW TESTING (after the Lighting v1 freeze): the recommended state ticked",
            ImGuiTreeNodeFlags_DefaultOpen))
    {
        // ADR-0069 (2026-10-26): ray-traced lighting v4, Phantom FX's core (MIT) inside our pipeline
        {
            char st[260];
            rt4_menu_status(st, sizeof(st));
            ImGui::TextUnformatted("RAY-TRACED LIGHTING v4 (Phantom FX core, ADR-0069): ARCHIVED 2026-10-27 (ADR-0070: their own add-on in its place)");
            if (g_companion)
            {
                ImGui::TextDisabled("  Companion mode: Phantom FX is installed, this built-in copy stays off.");
            }
            ImGui::TextDisabled("Status: %s", st);
            // 2026-10-27: the box shows what the NEXT start uses (it showed this session's, so a click looked like nothing and
            // the human clicked it 8 times: rt4 = 0 each time)
            int& s_rt4Next = g_rt4Next;   // am. 19: shared with the player menu's Ray Tracing row
            if (s_rt4Next < 0)
            {
                s_rt4Next = g_rt4On != 0;
            }
            bool on = s_rt4Next != 0;
            if (s_rt4Next != (g_rt4On != 0))
            {
                ImGui::TextColored(ImVec4(1.0f, 0.8f, 0.3f, 1.0f), "  Ray tracing core: %s from the next start (restart the game)",
                    s_rt4Next ? "ON" : "OFF");
            }
            if (ImGui::Checkbox("Ray tracing core (from the NEXT start: to compare, untick PHANTOM FX LIGHTING or press End)##rt4", &on))
            {
                s_rt4Next = on ? 1 : 0;
                ini_set_int("rt_world", "rt4", on ? 1 : 0);   // the hooks go in at start-up: the switch takes a restart
                // 2026-10-26: found 0 three times without the human meaning to (keyboard / pad navigation toggles the
                // focused row): every write is logged
                log_core(on ? "mgsvcs_core: menu: ray tracing core ticked (rt4 = 1 from the next start)"
                            : "mgsvcs_core: menu: ray tracing core UNticked (rt4 = 0 from the next start)");
            }
            menu_help("The ray tracing of Phantom FX (Nexus 2672, MIT) in our mod: every model the game has loaded, on screen or "
                "not, its vegetation, characters and terrain, traced on your RTX card. Needs a DXR GPU. Saved to the INI; the game "
                "reads it at start-up, so restart after changing. Off: none of it runs.");
            ImGui::BeginDisabled(!g_rt4On);
            bool pfxLook = g_rt4PfxLook != 0;
            if (ImGui::Checkbox("PHANTOM FX LIGHTING: their lighting, ours off##rt4pfx", &pfxLook))
            {
                g_rt4PfxLook = pfxLook ? 1 : 0;
                ini_set_int("rt_world", "rt4_pfx_look", g_rt4PfxLook);
            }
            menu_help("ADR-0069 am. 14, for testing. One switch: the sun's shadow from the rays and the ray-traced GI, as in Phantom "
                "FX, their ray-traced lamps, and our own lighting off (GI, GTAO, voxel world, contact / lamp / far shadows, light "
                "shafts, sky shadowing, weather light and fog). The game's own light fills what is not copied from them yet: their "
                "sun shader and fog. Your settings come back when it is off. Live, no restart.");
            bool smooth = (g_rt4SmoothNext < 0 ? g_rt4SmoothSun : g_rt4SmoothNext) != 0;   // am. 19: the next start's
            if (ImGui::Checkbox("Smooth sun movement (restart the game after changing)##rt4smooth", &smooth))
            {
                g_rt4SmoothNext = smooth ? 1 : 0;
                ini_set_int("rt_world", "rt4_smooth_sun", smooth ? 1 : 0);   // a patch made once at start-up
            }
            menu_help("ADR-0069 am. 15, Phantom FX's patch: the game moves its sun and moon in steps, so every shadow ticks forward "
                "about once a second; with this they follow the sky every frame. Exe 1.0.15.4 only (checked first). Restart.");
            ImGui::BeginDisabled(g_rt4PfxLook != 0);   // the switches below are set by it while it is on
            bool lamps = g_rt4Lights != 0;
            if (ImGui::Checkbox("Ray-traced lamps and flashlights##rt4lamps", &lamps))
            {
                g_rt4Lights = lamps ? 1 : 0;
                ini_set_int("rt_world", "rt4_lights", g_rt4Lights);
                rt4_configure();
            }
            menu_help("ADR-0069 am. 15 (L3), Phantom FX's ray-traced lights: the game's point and spot lights, flashlights among them, "
                "shadowed by rays through the whole scene in place of their shadow maps (or of none), with specular. Up to the "
                "rays' limit of lights a frame, the largest on screen first. Live.");
            bool gi = g_rt4Gi != 0;
            if (ImGui::Checkbox("Ray-traced GI: bounce light from the rays (our GI and AO step aside)##rt4gi", &gi))
            {
                g_rt4Gi = gi ? 1 : 0;
                ini_set_int("rt_world", "rt4_gi", g_rt4Gi);
                rt4_configure();
            }
            menu_help("NOW TESTING (ADR-0069 L4). The light that bounces off surfaces, traced with rays (NVIDIA NRD denoiser) in "
                "place of the game's baked probe light and its occlusion, as in Phantom FX. While it is on our own GI (Light > "
                "Global Illumination), GTAO and the voxel world are switched off so the light is not counted twice; they come back "
                "as you had them when it is off. Live, no restart.");
            if (g_rt4Gi)
            {
                if (ImGui::SliderFloat("GI strength##rt4gis", &g_rt4GiStrength, 0.0f, 2.0f, "%.2f"))
                {
                    ini_set_float("rt_world", "rt4_gi_strength", g_rt4GiStrength);
                }
                ImGui::TextUnformatted("GI rays per pixel:");
                for (int r = 1; r <= 4; r *= 2)
                {
                    char label[24];
                    _snprintf_s(label, sizeof(label), _TRUNCATE, "%d##rt4gr%d", r, r);
                    ImGui::SameLine();
                    if (ImGui::RadioButton(label, g_rt4GiRays == r))
                    {
                        g_rt4GiRays = r;
                        ini_set_int("rt_world", "rt4_gi_rays", r);
                    }
                }
                menu_help("Rays traced for each light pixel (a 2 x 2 of screen pixels). The light's GPU cost grows with it (measured "
                    "2026-10-26 at 2560 x 1440 on the RTX 4060 Laptop: 18-20 ms at 2). Fewer rays = more noise for the denoiser.");
            }
            ImGui::TextUnformatted("Sun shadows:");
            ImGui::SameLine();
            int mode = g_rt4SunApply;
            const bool m0 = ImGui::RadioButton("game##rt4s0", &mode, 0);
            ImGui::SameLine();
            const bool m1 = ImGui::RadioButton("ray-traced##rt4s1", &mode, 1);
            ImGui::SameLine();
            const bool m2 = ImGui::RadioButton("darker of both##rt4s2", &mode, 2);
            if (m0 || m1 || m2)
            {
                g_rt4SunApply = mode;
                ini_set_int("rt_world", "rt4_sun_apply", mode);
                if (mode > 0 && !g_sunLive && sun_armed())
                {
                    g_sunLive = 1;   // the rays shade through our sun pass: Light > PCSS Soft Shadows = Soft
                    ini_set_int("ui", "sun_shadows", 1);
                }
            }
            if (g_rt4SunApply > 0 && !g_sunLive)
            {
                ImGui::TextDisabled("  (the ray-traced sun needs Light > PCSS Soft Shadows = Soft; it is Game now)");
            }
            menu_help("ADR-0069 L2b. ray-traced: the sun's shadow from the rays (every object on or off screen, leaves with their real "
                "shapes, terrain to 16 km) in place of the game's shadow map and our far / terrain shadows. darker of both: keeps the "
                "map's fine contact detail near you. game: today's shadows. Live.");
            ImGui::EndDisabled();
            bool dbg = g_rt4Debug != 0;
            if (ImGui::Checkbox("Show what blocks the sun (debug tint)##rt4d", &dbg))
            {
                g_rt4Debug = dbg ? 1 : 0;
                ini_set_int("rt_world", "rt4_debug", g_rt4Debug);
                rt4_configure();
            }
            ImGui::EndDisabled();
            ImGui::Separator();
        }
        // ADR-0069 am. 16: Phantom FX's game hooks beyond the lighting
        {
            ImGui::TextUnformatted("PHANTOM FX EXTRAS (ADR-0069 am. 16)");
            if (!g_pfxHooked)
            {
                ImGui::TextDisabled("  not hooked this session: turn one on, then restart (live after that)");
            }
            bool fps = g_pfxFps != 0;
            if (ImGui::Checkbox("Uncapped frame rate##pfxfps", &fps))
            {
                g_pfxFps = fps ? 1 : 0;
                ini_set_int("phantom_fx", "unlock_fps", g_pfxFps);
                if (g_pfxHooked)
                {
                    pfx_set_fps(g_pfxFps);
                }
            }
            menu_help("Phantom FX's hook on the game's frame wait: the main loop runs as with the game's framerate_control "
                "\"Variable\" instead of waiting for the next 60 fps tick, without editing its config file. Off gives the wait back.");
            ImGui::TextUnformatted("Draw distance:");
            const char* const dd[] = { "game##pfxdd0", "Extended##pfxdd1", "Far##pfxdd2" };
            for (int i = 0; i < 3; ++i)
            {
                ImGui::SameLine();
                if (ImGui::RadioButton(dd[i], g_pfxDrawDist == i))
                {
                    g_pfxDrawDist = i;
                    ini_set_int("phantom_fx", "draw_distance", i);
                    if (g_pfxHooked)
                    {
                        pfx_set_draw_distance(i);
                    }
                }
            }
            if (g_pfxHooked)
            {
                char why[200];
                pfx_draw_distance_problem(why, sizeof(why));
                if (why[0] != 0)
                {
                    ImGui::TextDisabled("  %s", why);
                }
            }
            menu_help("Phantom FX's draw distance: Extended loads full detail in 7 x 7 blocks of 128 m (the game: 5 x 5) and both "
                "coarser copies of the world 7 x 7, with more detail and longer draw lengths for models and plants; Far loads the "
                "coarser copies 9 x 9. The detail applies at once; the loaded area when a location loads (Continue). More memory "
                "and GPU time.");
            // am. 16 step 2: their upscaler
            ImGui::TextUnformatted("Upscaling (Phantom FX's DLSS / FSR, in place of the game's FXAA):");
            const char* const um[] = { "off##pfxum0", "DLAA##pfxum1", "Quality##pfxum2", "Balanced##pfxum3", "Performance##pfxum4",
                "Ultra Perf.##pfxum5", "Custom##pfxum6" };
            bool upChanged = false;
            for (int i = 0; i < 7; ++i)
            {
                if (i != 0 && i != 4)
                {
                    ImGui::SameLine();
                }
                if (ImGui::RadioButton(um[i], g_upMode == i))
                {
                    g_upMode = i;
                    ini_set_int("phantom_fx", "upscale_mode", i);
                    upChanged = true;
                }
            }
            bool fsr = g_upFsr != 0;
            if (ImGui::Checkbox("FSR in place of DLSS##pfxfsr", &fsr))
            {
                g_upFsr = fsr ? 1 : 0;
                ini_set_int("phantom_fx", "upscaler", g_upFsr);
                upChanged = true;
            }
            if (ImGui::SliderFloat("Sharpening##pfxsharp", &g_upSharpness, 0.0f, 1.0f, "%.2f"))
            {
                ini_set_float("phantom_fx", "sharpness", g_upSharpness);
                upChanged = true;
            }
            if (g_upMode == 6 && ImGui::SliderFloat("Render scale (Custom)##pfxscale", &g_upScale, 0.33f, 1.0f, "%.2f"))
            {
                ini_set_float("phantom_fx", "custom_scale", g_upScale);
                upChanged = true;
            }
            if (upChanged && g_upOn)
            {
                pfx_up_options();
            }
            if (!g_upOn)
            {
                ImGui::TextDisabled("  not started this session: pick a mode, then restart (live after that; our DLAA steps aside)");
            }
            else
            {
                char st[400];
                pfx_up_status(st, sizeof(st));
                ImGui::TextWrapped("  %s", st);
            }
            menu_help("Phantom FX's upscaler (MIT), copied unchanged: DLSS (NVIDIA RTX) or FSR (any GPU) after the game's depth of "
                "field and before its grading, in place of its FXAA. DLAA keeps the full resolution; the other modes render smaller "
                "and upscale, with the HUD kept at full size. Starting it takes a restart (our DLAA is off that session); the mode, "
                "DLSS / FSR and sharpening then switch live.");
            // am. 16 step 3: their volumetric fog, light shafts and physical sky
            bool fog = g_pfxFog != 0;
            if (ImGui::Checkbox("Volumetric fog + light shafts##pfxfog", &fog))
            {
                g_pfxFog = fog ? 1 : 0;
                ini_set_int("phantom_fx", "volumetric_fog", g_pfxFog);
                log_core(g_pfxFog ? "mgsvcs_core: menu: Phantom FX volumetric fog ticked" : "mgsvcs_core: menu: Phantom FX volumetric fog UNticked");
                pfx_atmo_options();
            }
            ImGui::TextUnformatted("Fog look:");
            ImGui::SameLine();
            if (ImGui::RadioButton("the game's colours##pfxlook0", g_pfxFogLook == 0))
            {
                g_pfxFogLook = 0;
                ini_set_int("phantom_fx", "atmosphere_look", 0);
                pfx_atmo_options();
            }
            ImGui::SameLine();
            if (ImGui::RadioButton("physical sky and air##pfxlook1", g_pfxFogLook == 1))
            {
                g_pfxFogLook = 1;
                ini_set_int("phantom_fx", "atmosphere_look", 1);
                pfx_atmo_options();
            }
            if (g_pfxFogLook == 1 && ImGui::SliderFloat("Haze (physical)##pfxhaze", &g_pfxFogHaze, 0.0f, 1.0f, "%.2f"))
            {
                ini_set_float("phantom_fx", "atmosphere_haze", g_pfxFogHaze);
                pfx_atmo_options();
            }
            {
                char why[200];
                pfx_atmo_problem(why, sizeof(why));
                if (why[0] != 0)
                {
                    ImGui::TextDisabled("  %s", why);
                }
                else if (g_pfxFogArmed && g_pfxFog)
                {
                    ImGui::TextDisabled("  running (our fog steps aside while it is on)");
                }
            }
            menu_help("Phantom FX's volumetric fog (MIT), copied unchanged: the game's fog texture is made larger, then filled again "
                "at the resolve with the sun's share shadowed by its shadow map, which gives light shafts. The physical look uses "
                "Hillaire's sky and air (2020) for the fog and draws the sky from the same atmosphere in place of the game's sky; "
                "Haze is how much of the game's haze it keeps on a clear day. The first tick takes a restart (the fog texture is "
                "made larger as the game creates it); after that on / off, the look and the haze switch live.");
            ImGui::Separator();
        }
        // ADR-0068 V2 (2026-10-26): voxel GI v2 is Light > Global Illumination: VOXEL 2 (off by default); its status and views
        ImGui::TextDisabled("Voxel GI v2 (ADR-0068): Light > Global Illumination: VOXEL 2 (%s; %ld updates, %ld of %u cells)%s%s",
            vg2_wanted() ? "on" : "off", (long)g_vg2Updates, (long)g_vg2Used, g_vg2Capacity,
            g_vg2WhyNot[0] != 0 && g_vg2Enable ? " - waiting: " : "", g_vg2Enable ? g_vg2WhyNot : "");
        if (vg2_wanted())
        {
            ImGui::RadioButton("normal##vg2v", &g_vg2View, 0);
            ImGui::SameLine();
            ImGui::RadioButton("its light alone##vg2v", &g_vg2View, 1);
            ImGui::SameLine();
            ImGui::RadioButton("its light on grey##vg2v", &g_vg2View, 2);
        }
        // ADR-0066 (2026-10-25): screen-space GI v2 moved to the Light menu (Global Illumination: SCREEN), off by default
        ImGui::TextDisabled("Screen-space GI v2: now in Light > Global Illumination: SCREEN (%s, %ld frames)%s",
            g_ss2Enable && g_giLive ? "on" : "off", (long)g_ss2Runs, g_ss2WhyNot[0] != 0 && g_ss2Enable ? " - waiting" : "");
        // ADR-0064 probe GI: ARCHIVED 2026-10-25 (human: "Is nto working propelrly ... Lets instead just have a screenspace
        // solution"): kept, off by default, folded away here (keep old work); amendments 10-15
        if (ImGui::TreeNode("Probe GI (ADR-0064): ARCHIVED 2026-10-25, off##pgarch"))
        {
            bool pg = g_pgEnable != 0;
            if (ImGui::Checkbox("Probe GI, step 1: 6 cm voxel bricks (ADR-0064 P4-1)##pg", &pg))
            {
                g_pgEnable = pg ? 1 : 0;
            }
            menu_help("ARCHIVED 2026-10-25 (ADR-0064 P4-1), OFF BY DEFAULT. The first step of the new indoor / outdoor light "
                "(probe GI): nothing changes in the picture yet. On: the voxel world (the game's world as blocks, for our "
                "light) also stores which 6 cm pieces of each 25 cm and 50 cm block near you are filled, so window bars and narrow "
                "gaps stay open for the light later. Also (2026-10-25): buildings and props the game draws with its bone-capable mesh "
                "shaders (all of Mother Base) join the lasting voxel world once they have kept their place and pose for 3 frames; "
                "before, only what was on screen that frame. Needs the voxel world on. Costs some GPU time (see Performance: "
                "whole frame on the GPU, on vs off). Off: exactly as before.");
            if (g_pgEnable)
            {
                static int pgPrevGi = -1;
                bool view = g_pgBrickView != 0;
                if (ImGui::Checkbox("Show the bricks (debug view)##pg", &view))
                {
                    g_pgBrickView = view ? 1 : 0;
                    if (view)
                    {
                        pgPrevGi = g_giLive;
                        g_vxDebug = 1;
                        g_giLive = 2;   // the debug view paints into the GI's bounce-only view
                    }
                    else
                    {
                        g_vxDebug = 0;
                        if (pgPrevGi >= 0)
                        {
                            g_giLive = pgPrevGi;
                        }
                    }
                }
                ImGui::TextDisabled("Bricks: %s, %ld draws wrote bricks%s", g_pgBrickFailed ? "failed (see the log)" :
                    (g_pgBrickBuf != NULL ? "on" : "starting"), (long)g_pgBrickDraws, g_vxLive ? "" : " (the voxel world is off)");
                menu_help("The debug view, near you (the two finest block sizes): GREEN = the 6 cm piece under the surface is filled "
                    "(right), CYAN = a neighbouring piece of the same block is (close), BLUE = the block is filled but has no "
                    "pieces yet (filled before the bricks were on, a character, or ground drawn with tessellation: it counts as "
                    "solid), RED = a hole. Farther away: grey. The view replaces the picture; untick to get it back. Walk round a "
                    "window or a fence: its bars should show green with gaps between them.");
                // ADR-0064 (2026-10-25): probe GI, the first visible version (mgsvcs_probe_light.h), OFF BY DEFAULT
                bool pgl = g_pgLight != 0;
                if (ImGui::Checkbox("Probe GI, step 2: the probes' light on screen (ADR-0064)##pgl", &pgl))
                {
                    g_pgLight = pgl ? 1 : 0;
                }
                menu_help("ARCHIVED 2026-10-25 (ADR-0064), OFF BY DEFAULT. Light points (probes) fixed in the world around you, "
                    "1 m apart up close, 2 m and 4 m farther out (up to ~64 m away), shoot rays through the voxel world and its 6 cm "
                    "pieces to measure the light coming from every direction: the sky through windows and doors, sunlit walls and "
                    "floors bouncing their colour. Where they reach, their light REPLACES the game's flat ambient light (the sun and "
                    "lamps stay the game's), and the screen-space AO and the older bounce are not added on top. Needs the voxel "
                    "lighting (Voxel GI) on: the rays read its lit voxels. It settles over about 2 seconds when you arrive somewhere "
                    "new. Off: exactly as before. First version: walls the camera never saw are not known yet.");
                if (g_pgLight)
                {
                    static const char* const kPgQ[3] = { "Low (1024 probes a frame)", "Medium (2048)", "High (4096)" };
                    int q = g_pgQuality < 0 ? 0 : (g_pgQuality > 2 ? 2 : g_pgQuality);
                    if (ImGui::Combo("Probe updates per frame##pgl", &q, kPgQ, 3))
                    {
                        g_pgQuality = q;
                    }
                    menu_help("How many probes get new rays each frame (128 rays each). More = the light catches up faster after a "
                        "change (about 1 s at High, 4 s at Low) and costs more GPU time (see Performance: Probe GI). The look when "
                        "nothing changes is the same.");
                    ImGui::SliderFloat("Probe light strength##pgl", &g_pgStrength, 0.25f, 2.0f, "%.2f");
                    menu_help("1 = as measured. Only for comparing; tell me if you needed to move it, and where.");
                    ImGui::Text("View:");
                    ImGui::SameLine();
                    ImGui::RadioButton("Normal##pgv", &g_pgView, 0);
                    ImGui::SameLine();
                    ImGui::RadioButton("Probe light alone##pgv", &g_pgView, 1);
                    ImGui::SameLine();
                    ImGui::RadioButton("... on grey##pgv", &g_pgView, 2);
                    menu_help("Developer views (not saved): the probes' light alone, on the surfaces' own colours or on plain grey. "
                        "Black = no probe reaches there (the game's ambient is used there).");
                    const DWORD age = GetTickCount() - g_pgUpdateTick;
                    if (g_pgLightFailed)
                    {
                        ImGui::TextColored(ImVec4(1.0f, 0.7f, 0.3f, 1.0f), "Probe GI: failed to build (see the log).");
                    }
                    else if (g_pgWhyNot[0] != 0)
                    {
                        ImGui::TextColored(ImVec4(1.0f, 0.7f, 0.3f, 1.0f), "Probe GI waiting: %s", g_pgWhyNot);
                    }
                    else
                    {
                        ImGui::TextDisabled("Probes: %ld updates, %ld frames drawn%s", (long)g_pgUpdates, (long)g_pgApplies,
                            g_pgUpdateTick != 0 && age < 500 ? "" : " (not running)");
                    }
                }
            }
            ImGui::TreePop();
        }
        // ADR-0061 X1 (2026-10-23): screen-space far sun shadows, off by default (mgsvcs_ssfar.h)
        bool ssf = g_ssfOn != 0;
        if (ImGui::Checkbox("Far sun shadows from the screen (ADR-0061 X1)##ssf", &ssf))
        {
            g_ssfOn = ssf ? 1 : 0;
        }
        ImGui::SliderFloat("Far shadows start at (m)##ssf", &g_ssfStart, 20.0f, 200.0f, "%.0f");
        ImGui::SliderFloat("Far shadow strength##ssf", &g_ssfStrength, 0.0f, 1.0f, "%.2f");
        menu_help("NOW TESTING 2026-10-23 (ADR-0061 X1; human: \"build the screen-space far sun shadows ... so I can judge them "
            "in game\"; OFF BY DEFAULT). Past the game's own shadow maps nothing but the terrain casts a sun shadow. On: the "
            "contact shadows' screen-space march runs once more with a longer reach, and from 'start at' on (fading in over the "
            "next 40 m) the darker of it and the sun pass's own shadow is used: buildings, rocks and trees on screen shade the "
            "land behind them. Offline (path-traced truth, canyon at 100-200 m): 72 -> 82 % of the far shade right (its gate was "
            "90 %), most of the missing far shadows appear, about 4 % new false ones. Only what is on screen can cast: a caster "
            "leaving the picture takes its shadow with it, and the hidden parts of rocks do not count. About 0.7 ms on this "
            "laptop; the first switch-on compiles it (~0.3 s). Needs Sun shadows: SOFT. Off: as before. Human 2026-10-23: \"The "
            "far shadows work great!\"; since then also the end-user menu's Light > Screen-Space Shadows > Distant Shadows "
            "(the same switch, saved there as [ui] distant_shadows).");
        ImGui::TextDisabled("Screen-space far shadows: %s (%ld masks made)", g_ssfFailed ? "not available (see the log)" :
            (!g_ssfOn ? "off" : (GetTickCount() - g_ssfTick < 1000 ? "running" : "waiting for our sun pass (Sun shadows: SOFT)")),
            (long)g_ssfRuns);
        ImGui::Separator();
        ImGui::TextDisabled("The game's own sun shadow range: x %.2f (ADR-0056 N1, [sun_shadow] range_mult, read at start-up)",
            (double)(g_spRangeMul > 0.0f ? g_spRangeMul : 1.0f));
        // diagnostics build 2026-10-22 (tests/human/stability_bisection_card.md)
        ImGui::Text("Game's sun shadow set-up: fade %.0f -> %.0f m, nearest cascade %.1f m, FOV %.1f deg (changed %ld times)",
            (double)g_diagLast.fadeStart, (double)g_diagLast.fadeGone, (double)g_diagLast.casc0, (double)g_diagLast.fov,
            (long)g_diagChanges);
        if (!g_photoActive)
        {
            ImGui::TextDisabled("Flicker meter: open photo mode and keep the camera still");
        }
        else if (g_diagReadingTick == 0 || GetTickCount() - g_diagReadingTick > 2500)
        {
            ImGui::Text("Flicker meter: measuring (keep the camera still for a second)...");
        }
        else
        {
            ImGui::Text("Flicker meter: %.2f %% of the picture changes per frame (> 3 %%), %.2f %% strongly (> 10 %%)%s",
                (double)g_diagPct3, (double)g_diagPct10, g_diagJitterMode ? "" : " [no DLAA jitter]");
        }
        bool svt = g_svtTerrain != 0;
        if (ImGui::Checkbox("Terrain shadows at every distance (ADR-0056 T1)##svt", &svt))
        {
            g_svtTerrain = svt ? 1 : 0;
        }
        ImGui::SliderFloat("Terrain shadow softness (1 = the real sun)##svt", &g_svtSoft, 0.25f, 4.0f, "%.2f");
        menu_help("NOW TESTING 2026-10-22 (ADR-0056, human: terrain shadows seen from afar \"flicker\", appear and vanish when "
            "aiming or zooming). The game's own shadow map holds no terrain, so no hill ever shaded the land inside its range, "
            "and past it only the per-frame rays did, which moved with the view. On: the terrain shades by itself at every "
            "distance from a world-anchored map round the camera (2 m detail within 0.5 km, 8 m within 2 km, 16 m within 4 km), "
            "rebuilt in the background as the sun moves: the same shadows from any view, zoom or aim, on the ground and on "
            "everything standing in them. The far sun rays then leave terrain to it. Needs the water on (it reads the game's "
            "terrain through the river code); off by itself where no terrain is drawn (Mother Base), rebuilt after a load, and "
            "off for the moment it takes to rebuild when the light jumps (the moon taking over, the photo-mode time slider). "
            "Off: as before.");
        static const char* const kSvtState[5] = { "waiting for the sun pass", "no terrain here (or the water is off)",
            "building", "in the light", "the light moved: rebuilding" };
        const LONG svtSt = g_svtState;
        ImGui::TextDisabled("Terrain shadows: %s, %ld level builds, %ld height bakes, %ld resets", !g_svtOk ? (g_svtTerrain ?
            "starting (or see the log)" : "off") : (!g_svtTerrain ? "off" : (sunvis_terrain_live() ? "in the light" :
            kSvtState[svtSt >= 0 && svtSt < 5 ? (svtSt == 3 ? 0 : svtSt) : 0])), (long)g_svtBuilds, (long)g_svtBakes,
            (long)g_svtResets);
        bool ssv = g_sunSourceView != 0;
        if (ImGui::Checkbox("Test view: where each sun shadow comes from##ssv", &ssv))
        {
            g_sunSourceView = ssv ? 1 : 0;
        }
        menu_help("Developer test view, not saved (2026-10-22). Sun shade by source: RED = the far shadows (the cached world map, or the far rays where it does not reach), GREEN = the "
            "game's own shadow map, BLUE = the terrain (T1), WHITE = the far rays were wanted there but had no answer (that "
            "part shows lit, which is what flickers). Sunlit ground stays dark. Mixed colours = two sources blending (yellow: "
            "the hand-over from the game's map to the rays). Take a screenshot (F12) where it flickers and tell me the colours.");
        ImGui::SliderFloat("Haze in front of our clouds (0 = off)##hzc", &g_cloudHorizonHaze, 0.0f, 0.3f, "%.3f");
        menu_help("NOW TESTING 2026-10-21 (dawn seam: at 06:54 the far ridge sat in the game's near-white haze in its frame, "
            "under peach clouds in ours). Our clear sky there was as white as the game's; the clouds were not: a cloud deck 1-3 deg "
            "up is 30-50 km away and was as crisp as overhead. On: the haze below the clouds' base, exp(-depth / sin(elevation)), "
            "with the game's own sky in that direction as its light (its white dawn horizon, its grey overcast, its night sky): "
            "low clouds fade into the game's horizon, high ones keep their colour. 0.08 ~ 40 km visibility; x the weather's haze "
            "(cloudy x2, rain x3). Needs our clouds. 0 = as before.");
    }

    // ADR-0060 (2026-10-23): its ray-traced part (RT STAGE: RTGI v2 / v3, relief lift, R2a, R1, the far rays' leaf share)
    // is under ARCHIVED > Ray-traced lighting
    if (ImGui::CollapsingHeader("LIGHTING V1 (frozen 2026-10-21): every switch as ticked here is the frozen look",
            ImGuiTreeNodeFlags_DefaultOpen))
    {
        ImGui::SeparatorText("FREEZE CARD FIXES 2026-10-21: the sky behind far mountains, far foliage");
        bool bde = g_backdropExposure != 0;
        if (ImGui::Checkbox("The far mountain backdrop takes our eye adaptation (as the land and sky do)##cgl", &bde))
        {
            g_backdropExposure = bde ? 1 : 0;
        }
        menu_help("NOW TESTING 2026-10-21 (snapshot 13:02, clear night: the ridge the same in the game's frame and ours, the hills "
            "in front of it half as bright in ours). The far ridge is a separate game draw (a mountain panorama on a cylinder "
            "~3.7 km out, after the sky). Our eye adaptation (Eye adaptation NATURAL, Night darkness) darkens the land in our "
            "combine and the sky dome by the same factor (x0.61 in that frame), but not this draw, so at night the ridge glowed "
            "above a darker land. On: the same factor on it, and at night also the sunbeams' haze dimming our combine gives the "
            "land behind it (x0.52 at ~4 km; by day the sunbeams add that light back): x0.31 at night (13:36 snapshot), where the "
            "game's ridge is as bright as the land just below it, ours then too. Off: as before.");
        ImGui::TextDisabled("Backdrop: %s", g_backdropPsN == 0 ? "the game's shader not captured yet" :
            (GetTickCount() - g_backdropTick < 1000 ? "darkened with the land" : "not darkened (factor 1, or our sky copy / sky_curve off)"));
        if (GetTickCount() - g_backdropTick < 1000)
        {
            ImGui::SameLine();
            ImGui::TextDisabled("x%.2f", g_backdropK);
        }
        bool sng = g_skyNightGame != 0;
        if (ImGui::Checkbox("At night the sky is the game's night sky (our sky model is black there)##cgl", &sng))
        {
            g_skyNightGame = sng ? 1 : 0;
        }
        menu_help("NOW TESTING 2026-10-21 (freeze card: clear 21:54, a near-black sky behind the pale far ridge). The far ridge "
            "is the game's own fog, which we do not change. Our sky model is lit by the real sun, so it is black once that sun has "
            "set, and the sky used it whenever the moon was up. On: by the game's day factor (0 from 18:14 to 06:04, 1 a quarter "
            "hour inside the day) the visible sky hands back to the game's own moonlit night sky, as the rays' sky light already "
            "does. Daytime unchanged. Off: as before 2026-10-21.");
        bool cgl = g_cloudGameLevel != 0;
        if (ImGui::Checkbox("Our cloud deck at the game's sky level (overcast, night)##cgl", &cgl))
        {
            g_cloudGameLevel = cgl ? 1 : 0;
        }
        menu_help("NOW TESTING 2026-10-21 (freeze card: far mountains wrong at cloudy 17:46 and 20:04). The game's fog on the far "
            "ridge fits its grey overcast sky, which is as bright as the fog. Our deck was far darker: at dusk it takes only the "
            "low sun's light, at night only half the clear weather's night glow (about a third of the game's overcast night sky; "
            "at a clear night ~7x darker than the moonlit sky). On: in the game's overcast (cloudy, rain), and at night with the "
            "switch above, the clouds' light is lifted until the sky's broad level equals the game's own sky in that direction; "
            "never lowered, so a bright noon deck stays as it was; a clear day is unchanged. Our clouds keep their shapes. Off: as "
            "before 2026-10-21.");
        ImGui::SliderFloat("Largest lift##cgl", &g_cloudGameLiftMax, 1.0f, 32.0f, "x%.1f");
        ImGui::SeparatorText("S7: one curve (the sky finished like the land)");
        menu_help("The 'one air' half of S7 (our haze on the sky, from the game's fog thickness and light) needs our volumetric "
            "fog, archived 2026-10-19: see ARCHIVED > Our volumetric fog. With the game's fog the sky has the game's own fog over it.");
        bool s7c = g_s7Curve != 0;
        if (ImGui::Checkbox("The sky gets the land's eye adaptation and tone curve##s7", &s7c))
        {
            g_s7Curve = s7c ? 1 : 0;
        }
        menu_help("The sky is finished like the land: the same slow eye adaptation and the same tone curve (the GT curve when "
            "the land uses it). With the game's curve and eye adaptation off it changes almost nothing.");

        ImGui::SeparatorText("CLOUDS (S4 / S5)");
        bool cloudsOn = g_cloudsOn != 0;
        if (ImGui::Checkbox("Volumetric clouds##nt", &cloudsOn))
        {
            g_cloudsOn = cloudsOn ? 1 : 0;
            g_atmoSkyOn = cloudsOn ? 1 : g_atmoSkyOn;
        }
        ImGui::SliderFloat("Amount (1 = as the weather and map say)##nt", &g_cloudsCover, 0.0f, 2.0f, "%.2f");
        ImGui::SliderFloat("Brightness (1 = matched to the game's sky)##nt", &g_cloudsBright, 0.1f, 2.0f, "%.2f");
        if (g_cloudsCover != 1.0f || g_cloudsBright != 1.0f)
        {
            ImGui::SameLine();
            if (ImGui::SmallButton("1 / 1##nt"))
            {
                g_cloudsCover = 1.0f;
                g_cloudsBright = 1.0f;
            }
        }
        bool ownHaze = g_cloudsOwnHaze != 0;
        if (ImGui::Checkbox("The haze is ours: lit by our clouds, not the weather##nt", &ownHaze))
        {
            g_cloudsOwnHaze = ownHaze ? 1 : 0;
        }
        menu_help("On: while our clouds draw, the distant haze takes its sky light from our clouds over the clear sky (traced "
            "each frame), its sunlight through the clouds' shadows, and the game's own weather-coloured fog is not mixed in. "
            "Off: the game's fog kept and its grey take-over in bad weather.");
        bool distant = g_sunDistantCopy != 0;
        if (ImGui::Checkbox("Cloud shadows past ~100 m (our copy of the game's distant sun)##nt", &distant))
        {
            g_sunDistantCopy = distant ? 1 : 0;
        }
        bool clearSky = g_cloudsClearSky != 0;
        if (ImGui::Checkbox("Clear sky behind our clouds in every weather (off = the game's grey weather sky)##s4", &clearSky))
        {
            g_cloudsClearSky = clearSky ? 1 : 0;
        }
        menu_help("The game re-bakes its sky grey in overcast and rain. On: the sky behind our clouds stays the clear-weather "
            "sky (a copy taken while the weather was clear), so bad weather is our clouds covering a clear sky, and the clouds' "
            "brightness keeps its clear-weather match. Needs one clear moment after starting the game for the copy.");
        if (g_cloudsClearSky && g_skyClearTick == 0)
        {
            ImGui::TextDisabled("No clear-sky copy yet: it is taken the first time the weather is clear.");
        }
        {
            static const char* const kRegionName[4] = { "unknown (x1)", "Afghanistan (dry: x0.6, higher)",
                "Africa (humid: x1.35, lower)", "Mother Base (sea: x1.1, low)" };
            const int noWx = !g_atmo.known;   // the title / ACC helicopter: the sea's row (mgsvcs_clouds.h)
            const LONG rg = noWx ? 3 : g_skyRegion;
            ImGui::Text("Cloud cover: weather x region | region: %s%s | cover now %.2f", kRegionName[rg >= 0 && rg < 4 ? rg : 0],
                noWx ? ", no weather (title / ACC helicopter)" : "", g_cloudCoverNow < 0.0f ? 0.0f : g_cloudCoverNow);
            bool test = g_cloudsCoverTest >= 0.0f;
            if (ImGui::Checkbox("Override the cloud cover (testing)##s4", &test))
            {
                g_cloudsCoverTest = test ? 0.3f : -1.0f;
            }
            if (test)
            {
                ImGui::SliderFloat("Cover everywhere (0 = none)##s4", &g_cloudsCoverTest, 0.0f, 1.0f, "%.2f");
            }
            menu_help("Off: the cover follows the weather (clear: a few small clouds .. cloudy: a deck .. rain) and the map "
                "(Afghanistan dry, Africa humid, Mother Base sea), and a clearing takes about a minute. On: this cover everywhere, "
                "at once, for testing. The amount slider in AIR AND WEATHER multiplies the automatic cover (0 = no clouds at all).");
        }
        bool formation = g_cloudsFormation != 0;
        if (ImGui::Checkbox("Cloud formation v2: evolving, varied, follows the weather##s4", &formation))
        {
            g_cloudsFormation = formation ? 1 : 0;
        }
        bool scale3 = g_cloudsScale != 0;
        if (ImGui::Checkbox("Cloud scale v3: real-size fair-weather cumulus (wide, flat-based, spaced by the base height)##s4", &scale3))
        {
            g_cloudsScale = scale3 ? 1 : 0;
        }
        menu_help("Fair-weather cumulus at real dimensions: one cloud per convection cell, spaced about 2.5x the base height "
            "above the ground (shown below), 0.3-0.6 km deep (deeper as the afternoon builds), wider than deep, with one hard "
            "flat base; the clear-weather base per map at the condensation level (Afghanistan ~2.25 km above the ground, Africa "
            "~0.9 km, the sea ~0.65 km). Off: round puffs about as deep as wide, packed every 1-2 km, which read as small and "
            "near. Overcast and rain decks are the same either way.");
        ImGui::Text("Cloud base now %.0f m (world), cell spacing %.1f km", g_cloudBaseNow, g_cloudSpacing * 0.001f);
        bool syncFade = g_cloudsSyncFade != 0;
        if (ImGui::Checkbox("Clouds come and go with the game's weather fade (no lead / lag)##s4", &syncFade))
        {
            g_cloudsSyncFade = syncFade ? 1 : 0;
        }
        menu_help("On: the cloud cover changes exactly as the game fades its weather (about 20 s; at once in photo mode), so the game's fog and haze, "
            "which follow only that fade, always match the clouds. Off: clouds arrive before bad weather and clear about a "
            "minute after it, which left an overcast sky over the game's clear-blue haze (photo mode cloudy -> clear, "
            "2026-10-19).");
        menu_help("Cells that form and dissolve, cumulus that boils, cloud banks tens of km wide, towers in the densest parts, "
            "anvils on storm clouds, a mid-level sheet (altocumulus / altostratus) set per weather, cumulus that builds through "
            "the afternoon, and clouds that arrive before the rain and leave after it. Off: the clouds as before.");
        ImGui::SliderFloat("Formation speed (x real time)##s4", &g_cloudsEvolve, 0.0f, 20.0f, "%.1f");
        ImGui::SeparatorText("S3: the light in shade comes from our sky");
        bool s3 = g_atmoSkyLight != 0;
        if (ImGui::Checkbox("Sky light from our sky (off = the game's painted sky map)##s3", &s3))
        {
            g_atmoSkyLight = s3 ? 1 : 0;
        }
        bool s6 = g_cloudShade != 0;
        if (ImGui::Checkbox("S6: the shade is lit by our clouds' sky, near and far (not the weather's)##s6", &s6))
        {
            g_cloudShade = s6 ? 1 : 0;
        }
        bool s6lv = g_cloudShadeLevel != 0;
        if (ImGui::Checkbox("... at the game's sky level (not the physical one)##s6", &s6lv))
        {
            g_cloudShadeLevel = s6lv ? 1 : 0;
        }
        menu_help("NOW TESTING 2026-10-20 (dark shade under our clouds at dusk). S6 lit the shade with our clear sky at its physical level, which needs the clear-noon calibration (often not measured yet in a session) and is far darker than the game's sky at dusk (the game keeps its sun >= 24 deg up while the real one has set): a snapshot at 17:58, cloudy, had the shade at 0.046x the game's. On: the game's sky level, our clouds only shade and colour it. Off: the physical level (before 2026-10-20).");
        bool s6ss = g_cloudShadeSs != 0;
        if (ImGui::Checkbox("... also without the rays (Global illumination SCREEN-SPACE or off)##s6", &s6ss))
        {
            g_cloudShadeSs = s6ss ? 1 : 0;
        }
        menu_help("NOW TESTING 2026-10-20. With S6 on and the GI not RAY TRACED: the game's ambient is re-coloured to the sky under "
            "our clouds (our sky / the game's weather sky at each surface's facing), as RAY TRACED does past the rays' reach, so "
            "both GI modes light the shade from the same sky. Off: the game's weather ambient (before 2026-10-20).");
        ImGui::TextDisabled("Without the rays: %s", GetTickCount() - g_s6GuessTick < 500 ? "running (shade re-coloured to our clouds' sky)" :
            "idle (needs our clouds drawing, daytime, and the GI not RAY TRACED)");
        menu_help("With our clouds drawing and the ray-traced GI on: the sky light the rays carry is our clear sky at its physical "
            "level x what our clouds let through and add (the same sky the haze uses), and past the rays' reach the game's "
            "ambient is re-coloured to that sky. Off: our sky matched to the game's weather sky, handing back to it in bad "
            "weather, and the game's own ambient far away.");
        {
            const int raysOn = g_rtLive && g_rtLight && !g_rtFailed && GetTickCount() - g_rtResolveTick < 500;
            if (!raysOn)
            {
                ImGui::TextColored(ImVec4(1.0f, 0.7f, 0.3f, 1.0f),
                    "Needs Global illumination = Ray traced (Insert menu, Light): the rays carry the sky light today.");
            }
            else
            {
                ImGui::Text("Ray sky light: %s | in bad weather the game's sky takes %.0f%% (%s)",
                    atmo_sky_for_light() ? "ours" : "the game's", 100.0f * g_rtSkyHandBack, atmo_weather_name(g_atmo.weather[0]));
            }
        }
        {
            bool fill = g_rtFillNearest != 0;
            bool night = g_rtNightSky != 0;
            if (ImGui::Checkbox("At night the rays see the game's night sky (our sky model is black after sunset)##s3", &night))
            {
                g_rtNightSky = night ? 1 : 0;
            }
            menu_help("NOW TESTING 2026-10-20 (dark scenes looked bad in the shade). Our sky model follows the sun below the horizon and goes black, so at night and late dusk the ray-traced shade got almost no sky light (a snapshot with no direct light: the game's ambient 0.29, ours 0.013). On: the rays' sky light gives way to the game's own sky map by the game's day factor, so the night shade is lit like the game's. Off: our model sky at every hour (before 2026-10-20).");
            if (ImGui::Checkbox("Fill the turn edges from the nearest rays (one rule for every light)##s3", &fill))
            {
                g_rtFillNearest = fill ? 1 : 0;
            }
            menu_help("The rays are a few frames late, so a fast turn uncovers a strip they have not reached yet. On: that strip "
                "takes what the rays found on the nearest pixels (shelter, bounce), at any distance, on top of its own sky, so "
                "it matches in daylight, at dusk, at night and in weather. Off: the older fill (128 px at most) and a sky guess "
                "at the screen edge (right at noon and night, not at dusk).");
            if (g_rtFillNearest && g_rtPyrLevels == 0)
            {
                ImGui::TextColored(ImVec4(1.0f, 0.7f, 0.3f, 1.0f), "Not available: the fill pyramid did not build (see the log).");
            }
            bool surf = g_rtFillSurface != 0;
            if (ImGui::Checkbox("... from the same surface first (no trail behind moving edges)##s3", &surf))
            {
                g_rtFillSurface = surf ? 1 : 0;
            }
            menu_help("NOW TESTING 2026-10-20 (RTGI v2 trail). With the fill above on: a surface the camera uncovers behind a "
                "pole, a box or a character takes the rays' light from its own visible part (same plane, same facing, up to 64 "
                "pixels away) before the nearest-rays mean, which dragged the edge's own light along behind it. Off: the mean "
                "only (before 2026-10-20).");
        }
        ImGui::SliderFloat("Sky level: the game's (0) .. physical, from the sun (1)##s3", &g_atmoBalance, 0.0f, 1.0f, "%.2f");
        ImGui::TextWrapped("At clear noon our sky equals the game's in brightness by design (S1), so look at the colour and "
            "direction of the shade, and at dawn / dusk. In rain the game's sky takes over (our sky has no clouds yet).");
        ImGui::SeparatorText("S2: our lighting in rain");
        bool rainCopy = g_rainCopy != 0;
        if (ImGui::Checkbox("Our copy of Fox's rain combine (off = the game's own)##s2", &rainCopy))
        {
            g_rainCopy = rainCopy ? 1 : 0;
        }
        if (g_rainCompiled != 0)
        {
            ImGui::Text("Compiled: rain %s, rain without shelter map %s | in use now: %s", (g_rainCompiled & 1) ? "yes" : "no",
                (g_rainCompiled & 2) ? "yes" : "no", g_rainCopy ? "ours" : "Fox's");
        }
        else
        {
            ImGui::TextDisabled("Not compiled yet: it compiles when the game creates its rain shader (at start). See the log.");
        }
        ImGui::TextWrapped("In rain, switch it on and off: nothing may change on screen (it is Fox's maths), except that our "
            "lighting layers keep working instead of switching back to the game's.");
        bool fogOv = g_atmoFogOvercast != 0;
        if (ImGui::Checkbox("Fog: give way to the game's fog in bad weather (grey rain)##s2", &fogOv))
        {
            g_atmoFogOvercast = fogOv ? 1 : 0;
        }
        ImGui::Text("Now: our fog x%.2f, the game's fog kept %.0f%% (%s)", 1.0f - atmo_fog_overcast(),
            100.0f * (g_atmoFoxFogKeep + (1.0f - g_atmoFoxFogKeep) * atmo_fog_overcast()), atmo_weather_name(g_atmo.weather[0]));
        ImGui::SeparatorText("S1: sun anchor");
        ImGui::TextWrapped("In clear weather by day the anchor measures Fox's sun, and with the switch on it also calibrates "
            "the physical sky to equal Fox's at clear high sun. The physical level reaches the picture only through the "
            "model sky as sky light (step S3), so Sky level shows nothing on screen yet; the numbers below and the log do.");
        if (!g_atmoSkyOn)
        {
            ImGui::TextColored(ImVec4(1.0f, 0.7f, 0.3f, 1.0f),
                "The physical sky model is off: AIR AND WEATHER > Weather and atmosphere > Compute the physical sky model");
        }
        ImGui::SliderFloat("Sky level: Fox's (0) .. from the sun (1)##s1", &g_atmoBalance, 0.0f, 1.0f, "%.2f");
        ImGui::SliderFloat("Physical sky level correction##s1", &g_atmoPhysMul, 0.05f, 4.0f, "%.2f");
        bool anchorHold = g_atmoAnchorHold != 0;
        if (ImGui::Checkbox("S1 anchor: hold the clear-day sun and calibrate to Fox at clear high sun##s1", &anchorHold))
        {
            g_atmoAnchorHold = anchorHold ? 1 : 0;
        }
        if (g_atmoFox.anchor[3] > 0.5f)
        {
            ImGui::Text("Anchor %.4g (now %.4g, %s) | calibration x%.3g%s", g_atmoFox.anchor[0], g_atmoFox.anchor[1],
                g_atmoFox.anchor[2] > 0.5f ? "updating" : "held", g_atmoFox.cal[0],
                g_atmoFox.cal[3] > 0.5f ? "" : " (not measured yet: clear, sun above 30 deg)");
            ImGui::Text("Sky share M3: Fox %.0f%%, physical %.0f%% (real 15-35%%)", 100.0f * g_atmoFox.m3[0],
                100.0f * g_atmoFox.m3[1]);
        }
        else
        {
            ImGui::TextDisabled("Anchor: not measured yet (needs clear weather, daytime, sun above 15 deg)");
        }
        bool trueSun = g_atmoTrueSun != 0;
        if (ImGui::Checkbox("Our sky follows the visible sun (the game's light stops ~24 deg up)##s1", &trueSun))
        {
            g_atmoTrueSun = trueSun ? 1 : 0;
        }
        menu_help("The game keeps its light (and so its shadows) at least ~24 deg above the horizon and only dims and reddens it "
            "toward dusk, while the sun in its sky goes down. On: our sky, the anchor, the clouds' light and the sunlight colour "
            "through our air follow the visible sun, so dusk gets a dusk sky and the anchor is right at every hour (it drifted "
            "12x from noon to 17:50 against the game's light). Shadow directions stay the game's.");
        ImGui::SliderFloat("Lowest sun for our light while the game's sun is up (deg)##s1floor", &g_atmoSunFloor, 0.0f, 10.0f,
            "%.1f");
        menu_help("The game keeps its day light until 18:14 (from 06:04), when the visible sun is already ~3.5 deg below the "
            "horizon. Below this height our air would turn that light deep red and our sky dark under the game's still-lit day, "
            "so our model is lit by a sun at least this high until the game switches to the moon. 4 deg = the game's own dusk "
            "colour (recommended). 0 = the visible sun all the way down (the red dawn of the 2026-10-19 test).");
        ImGui::Text("Our model's sun: %.1f deg | the game's light is the sun: %.2f (0 = the moon)",
            (float)(asin(g_atmoFox.useSun[1] > 1.0f ? 1.0f : (g_atmoFox.useSun[1] < -1.0f ? -1.0f : g_atmoFox.useSun[1])) * 57.29578),
            g_atmo.day);
        if (g_atmoFox.skySun[3] > 0.5f)
        {
            ImGui::Text("Sun height: the game's light %.1f deg, the visible sun %.1f deg | anchor vs light %.4g, vs visible sun %.4g",
                (float)(asin(g_atmoFox.kPair[2] > 1.0f ? 1.0f : (g_atmoFox.kPair[2] < -1.0f ? -1.0f : g_atmoFox.kPair[2])) * 57.29578),
                (float)(asin(g_atmoFox.skySun[1] > 1.0f ? 1.0f : (g_atmoFox.skySun[1] < -1.0f ? -1.0f : g_atmoFox.skySun[1])) * 57.29578),
                g_atmoFox.kPair[0], g_atmoFox.kPair[1]);
        }
        else
        {
            ImGui::TextDisabled("Visible sun: not seen yet (the game's sky has not drawn with the plugin's sky hook)");
        }
    }

    ImGui::SeparatorText("LIGHT");

    if (ImGui::CollapsingHeader("Lighting model"))
    {
        menu_about("Unified (ADR-0040): every kind of light has one owner, split by distance: screen-space effects only for "
            "contact detail, the traced voxel world for the rest up close, Fox's ambient far away. Legacy: the older stack of "
            "effects as before (kept to compare; its extra controls are in 'Older lighting experiments').",
            "Unified avoids corners and bounce being counted two or three times. Switch and compare in the same spot.");
        int model = g_lightModel;
        ImGui::Combo("Lighting model##lm", &model, "Legacy stack (deprecated)\0Unified (ADR-0040)\0");
        g_lightModel = model;
        {
            bool lock = g_expLock != 0;
            if (ImGui::Checkbox("Lock exposure (for A/B tests)##lm", &lock))
            {
                g_expLock = lock ? 1 : 0;
            }
            if (g_expLock)
            {
                ImGui::Text("Locked at %.3g (Fox's own now %.3g)", (double)(g_expLockHave ? g_expLockRow[2] : 0.0f),
                    (double)g_expLiveZ);
            }
            menu_help("Freezes the brightness the game picked (Fox's auto exposure) at this moment, so switching the lighting "
                "model or a slider does not get evened out by the eyes adapting. For comparisons only: unlock before moving "
                "somewhere much brighter or darker (night / day / indoors), or it stays too dark or too bright there.");
        }
        {
            if (g_snapBusy)
            {
                ImGui::TextDisabled("Snapshot running (Fox, Legacy, Unified)...");
            }
            else if (ImGui::Button("Take snapshot (Fox / Legacy / Unified)##snap"))
            {
                InterlockedExchange(&g_snapRequest, 1);
            }
            ImGui::TextWrapped("Last snapshot: %s", g_snapStatus);
            menu_help("Records this spot three times (all effects off, Legacy, Unified; about half a second each, the image "
                "flickers and the game stutters for a moment) into mgsvcs_snapshots in the game folder, for the offline "
                "light reference. Stand still while it runs. Hotkey: [lighting] snapshot_hotkey (Home); automatic every N "
                "minutes: [lighting] auto_snapshot_minutes.");
        }
        ImGui::SeparatorText("Hardware ray tracing test (ARCHIVED 2026-10-23, ADR-0060: off by default; see ARCHIVED > Ray-traced lighting)");
        {
            bool rt = g_rtLive != 0;
            if (ImGui::Checkbox("Hardware ray tracing test (debug view)##rt", &rt))
            {
                g_rtLive = rt ? 1 : 0;
            }
            if (g_rtLive)
            {
                bool lt = g_rtLight != 0;
                if (ImGui::Checkbox("Use the rays as light (sky + bounce; voxel band optional)##rt", &lt))
                {
                    g_rtLight = lt ? 1 : 0;
                }
                ImGui::SliderFloat("Ray light reach (m)##rt", &g_rtReach, 10.0f, 5000.0f, "%.0f");
                ImGui::Text("Ray light applied: %s", GetTickCount() - g_rtResolveTick < 500 ? "yes" :
                    "no (waiting for the first ray results)");
                ImGui::Text("Ambient factor vs Fox: median %.2f (10%%: %.2f, 90%%: %.2f) over %.0f%% of the screen",
                    (double)g_rtAmbStats[1], (double)g_rtAmbStats[0], (double)g_rtAmbStats[2], (double)(g_rtAmbStats[3] * 100.0f));
                menu_help("How much the ambient light is multiplied compared with the game's own (1 = unchanged). With physical "
                    "ambient at 0 it is the rays' reshaping (near 1, lower in corners); at 1 it is ours / Fox's. Far from 1 "
                    "everywhere = a scale problem (calibration), not a shape problem.");
                bool wo = g_rtWorld != 0;
                if (ImGui::Checkbox("Remember off-screen geometry (persistent world)##rt", &wo))
                {
                    g_rtWorld = wo ? 1 : 0;
                }
                if (g_rtWorld)
                {
                    ImGui::SliderFloat("Remembered radius (m)##rt", &g_rtWorldRadius, 50.0f, 1500.0f, "%.0f");
                    ImGui::SliderInt("Rebuild every N frames##rt", &g_rtWorldRebuild, 1, 60);
                    menu_help("Static geometry the camera has seen (buildings, rocks, terrain, trees) stays in the ray tracer "
                        "while it is off screen, so things behind you still cast shadows and block light. Forgotten when its "
                        "place is in view again and something else is there (it moved or broke), when far away, or after 2 "
                        "minutes unseen. Look around once after arriving somewhere so it learns the area.");
                }
                ImGui::SliderFloat("Foliage density for rays##rt", &g_rtLeaf, 0.0f, 1.0f, "%.2f");
                menu_help("Leaves and grass are flat cards whose holes the rays cannot see yet: each card stops this share of "
                    "the rays that cross it, so trees cast a soft partial shade (0 = rays ignore foliage, 1 = solid cards).");
                bool sf = g_rtSameFrame != 0;
                if (ImGui::Checkbox("Same-frame rays (no lag; slower)##rt", &sf))
                {
                    g_rtSameFrame = sf ? 1 : 0;
                }
                if (g_rtSameFrame)
                {
                    bool cc = g_rtCharCast != 0;
                    if (ImGui::Checkbox("Characters cast ray shadows##rt", &cc))
                    {
                        g_rtCharCast = cc ? 1 : 0;
                    }
                }
                menu_help("Off: the rays use a frame from a moment ago (checked point by point; nothing visible lags, but "
                    "characters cannot cast ray shadows). On: sun and lamp shadows wait for this frame's rays, so characters "
                    "can cast them too; the game's GPU work waits for the rays, so it costs frame rate. The status line says "
                    "whether it is working here.");
                bool dn = g_rtDenoise != 0;
                if (ImGui::Checkbox("Denoise the ray results##rt", &dn))
                {
                    g_rtDenoise = dn ? 1 : 0;
                }
                menu_help("Smooths the grain of the rays over neighbouring pixels of the same surface (never across edges), in the "
                    "same frame: no smearing when things move.");
                bool bounce = g_rtBounce != 0;
                if (ImGui::Checkbox("Ray-traced bounce light##rt", &bounce))
                {
                    g_rtBounce = bounce ? 1 : 0;
                }
                if (g_rtBounce)
                {
                    ImGui::SliderFloat("Bounce strength##rt", &g_rtBounceGain, 0.0f, 3.0f, "%.2f");
                    menu_help("Light bouncing off lit surfaces: a ray that lands on a surface the camera sees brings back the "
                        "light leaving it (its colour x the sun, lamps and sky on it). Where it lands out of view, the voxel "
                        "band's bounce is used for that share.");
                }
                bool lampOn = g_rtLamp != 0;
                if (ImGui::Checkbox("Ray-traced lamp shadows##rt", &lampOn))
                {
                    g_rtLamp = lampOn ? 1 : 0;
                }
                if (g_rtLamp)
                {
                    ImGui::SliderInt("Rays per lamp##rt", &g_rtLampRays, 1, 8);
                    menu_help("Lamps, fires and the flashlight (the ones the game draws without its own shadow map): every pixel "
                        "traces toward the 4 lamps that light it most; buildings, rocks and terrain block them. Combined with the "
                        "existing lamp shadows (the darker wins). Needs the lamp shadows (Lighting > Lamp shadows) and the voxel "
                        "world (its lamp memory).");
                }
                bool sun = g_rtSun != 0;
                if (ImGui::Checkbox("Ray-traced sun shadows##rt", &sun))
                {
                    g_rtSun = sun ? 1 : 0;
                }
                if (g_rtSun)
                {
                    ImGui::SliderInt("Sun rays per pixel##rt", &g_rtSunRays, 1, 16);
                    ImGui::SliderFloat("Sun shadow softness##rt", &g_rtSunCone, 0.002f, 0.05f, "%.3f");
                    menu_help("Shadows of buildings, rocks and terrain traced toward the sun (or moon) at any distance, combined "
                        "with the game's shadow maps (the darker wins). Leaves, grass and characters keep the shadow-map shadows. "
                        "Softness = the size of the sun as the rays see it.");
                }
                bool view = g_rtView != 0;
                if (ImGui::Checkbox("Show the grey test view##rt", &view))
                {
                    g_rtView = view ? 1 : 0;
                }
                if (g_rtView)
                {
                    ImGui::Combo("Test view shows##rt", &g_rtViewSun,
                        "Sky visibility (grey)\0Sun visibility (grey)\0Ambient factor (blue darker / red brighter than Fox)\0");
                }
                bool split = g_rtSplit != 0;
                if (ImGui::Checkbox("Left half only (compare with the game)##rt", &split))
                {
                    g_rtSplit = split ? 1 : 0;
                }
                ImGui::SliderInt("Rays per pixel##rt", &g_rtRays, 1, 32);
                bool pause = g_rtPause != 0;
                if (ImGui::Checkbox("Pause the ray pass (measure the triangle collection alone)##rt", &pause))
                {
                    g_rtPause = pause ? 1 : 0;
                }
                bool fb = g_rtFastBuild != 0;
                if (ImGui::Checkbox("Build for speed of building (not of tracing)##rt", &fb))
                {
                    g_rtFastBuild = fb ? 1 : 0;
                }
            }
            if (ImGui::Button("Reset ray tracing + atmosphere to safe defaults##rt"))
            {
                lm_safe_defaults();
                g_pgEnable = 0;   // ADR-0064 P4-1: the probe GI's voxel bricks off too
                g_pgBrickView = 0;
                g_pgLight = 0;    // ... and the probes' light
                g_pgView = 0;
                g_ss2Enable = 0;  // ADR-0066 screen-space GI v2 off
                g_expHuman = 0;   // ADR-0063 H1 HUMAN eye adaptation off
                g_vg2Enable = 0;  // ADR-0068 V2 voxel GI v2 off
            }
            menu_help("Turns every newer layer off (ray sun / lamp shadows, bounce, persistent world, denoiser, leaf share, "
                "same-frame, weather shadows, physical sky / sunlight / fog / ambient) so the ray tracing looks like the version "
                "of 12 October. Then switch them on one at a time to see what each does.");
            if (g_rtFailed)
            {
                ImGui::TextColored(ImVec4(1.0f, 0.35f, 0.3f, 1.0f), "RAY TRACING FAILED - nothing ray-traced is running. Restart the "
                    "game to retry; details below.");
            }
            if (g_rtLive && strcmp(g_rtStatus, "off") == 0 && !g_rtFailed && !g_vxEnable)
            {
                // ADR-0044 B1: the voxel world itself is no longer needed, only its sorting of Fox's vertex shaders
                ImGui::TextColored(ImVec4(1.0f, 0.7f, 0.3f, 1.0f), "Ray tracing is WAITING: [voxel_gi] enable = 0 in the INI, "
                    "and the ray triangles use the voxel code's sorting of the game's shaders. Set it to 1 and restart.");
            }
            ImGui::TextWrapped("Ray tracing: %s", g_rtStatus);
            if (g_rtLive && g_rtLight)
            {
                menu_help("Light from the rays: each point gets the share of the sky it really sees through the scene's "
                    "triangles, from the direction it sees it, plus the light of the surfaces its rays land on (bounce). With the "
                    "voxel band on, it fills pixels the rays have no result for; without it (ADR-0044 B1, the default) those pixels "
                    "take their neighbours' result, or the game's ambient. ARCHIVED > Ray-traced lighting sets this up (it was Light > Global illumination: RAY TRACED).");
            }
            menu_help("ADR-0042 step 1b. Real hardware ray tracing (DXR) on the RTX, beside the game's own renderer: every frame "
                "the scene's triangles go into a ray tracing structure and rays look for open sky from every pixel. Shown in "
                "grey (white = open sky, black = covered; blue = sky) over the image. With 'use the rays as light' the shade "
                "uses it. The first switch-on stutters once; the timing line shows its cost.");
        }
        if (lm_unified())
        {
            ImGui::SliderFloat("Contact band (m)##lm", &g_lmContactRadius, 0.25f, 5.0f, "%.2f");
            ImGui::Text("Screen-space GI reach used: %.2f m (your GI radius %.1f m)",
                (double)lm_gi_radius(g_giRadius, GetTickCount() - g_nfRanTick < 500 || GetTickCount() - g_rtResolveTick < 500),
                (double)g_giRadius);
            menu_help("Screen-space GI bounce and its AO only reach this far; beyond it the voxel band below owns ambient "
                "light and bounce. Smaller = less double counting, larger = more screen-space detail.");
            ImGui::SliderFloat("Ray contact band (m)##lm", &g_lmRayContactRadius, 0.0f, 1.0f, "%.2f");
            ImGui::Text("Rays own the shade now: %s", lm_rays_own() ? "yes (AO = this band only)" : "no");
            menu_help("ADR-0044 A2. While the ray-traced GI lights the shade, the screen-space AO and bounce only count what is "
                "nearer than this (a hard limit), because the rays already see everything from 2 cm out; the game's GTAO is "
                "left out of the shade then. 0 = as before (contact band above, your AO source).");
            bool il = g_lmInteriorLift != 0;
            if (ImGui::Checkbox("Deliberate interior lift##lm", &il))
            {
                g_lmInteriorLift = il ? 1 : 0;
            }
            ImGui::SameLine();
            ImGui::Text("(lifting now: %s)", g_lmLiftNow ? "yes" : "no");
            ImGui::SliderFloat("Interior lift: most##lm", &g_lmLiftMax, 1.0f, 64.0f, "%.1f");
            ImGui::SliderFloat("Interior lift: starts below this much sky##lm", &g_lmLiftKnee, 0.05f, 1.0f, "%.2f");
            ImGui::SliderFloat("Interior lift: power##lm", &g_lmLiftPower, 0.0f, 1.5f, "%.2f");
            menu_help("ADR-0044 A2 step 3, ray-traced GI on its own. Off = as before: the bounce carries the game's own ambient, "
                "so interiors are lifted by its probe light, by accident. On = the bounce reads physical light and the shade "
                "is lifted on purpose where the rays see little sky: x (starts / sky seen)^power, at most 'most'. 0.6 / 0.5 / "
                "16 reproduce today's look as measured; flip it in a room and outside: it should look about the same.");
            if (g_vxEnable && !g_vxFailed)
            {
                menu_live_toggle("Voxel world (needed by the voxel band)##lm", &g_vxLive);
                menu_live_toggle("Voxel ambient tracing (needed by the voxel band)##lm", &g_vxAoLive);
                menu_live_toggle("Voxel band: near-field traced ambient##lm", &g_nfLive);
                ImGui::SliderFloat("Voxel band reach (m)##lm", &g_nfReach, 2.0f, 32.0f, "%.1f");
                ImGui::SliderFloat("Voxel band mix (0 = Fox shaped, 1 = traced light)##lm", &g_nfMix, 0.0f, 1.0f, "%.2f");
                int nfOn = GetTickCount() - g_nfRanTick < 500;
                ImGui::Text("Voxel band running: %s", nfOn ? "yes" : "no");
                if (!nfOn)
                {
                    menu_help("Not running: it needs the voxel world and its ray-traced ambient on (Older lighting "
                        "experiments > Voxel world probe: 'On' and 'Ray-traced shadowing of ambient light').");
                }
            }
            else
            {
                menu_off_note("[voxel_gi] enable = 1 (voxel band)");
            }
            menu_help("Held off in Unified (deprecated): path-traced ambient on screen, ambient takeover, the world light "
                "cache and its sky shadowing. They still work in Legacy.");
        }
    }

    if (ImGui::CollapsingHeader("Indirect light (GI)"))
    {
        menu_reset_button("gi");
        menu_about("One bounce of sunlight and lamp light from nearby on-screen surfaces onto shaded ones (screen-space GI). F3 = same switch.",
            "Shade stops being flat: lit ground warms nearby walls and colour bleeds between surfaces.");
        if (gi_armed())
        {
            int mode = g_giLive;
            ImGui::RadioButton("On##gi", &mode, 1);
            ImGui::SameLine();
            ImGui::RadioButton("Off##gi", &mode, 0);
            ImGui::SameLine();
            ImGui::RadioButton("Bounce only##gi", &mode, 2);
            ImGui::SameLine();
            ImGui::RadioButton("AO only##gi", &mode, 3);
            ImGui::SameLine();
            ImGui::RadioButton("Normal check##gi", &mode, 4);
            ImGui::SameLine();
            ImGui::RadioButton("Validate##gi", &mode, 5);
            g_giLive = mode;
            ImGui::SliderFloat("Strength##gi", &g_giIntensity, 0.0f, 20.0f, "%.1f");
            if (ImGui::TreeNode("Advanced##gi"))
            {
                ImGui::SliderFloat("Radius (m)##gi", &g_giRadius, 0.5f, 25.0f, "%.1f");
                ImGui::SliderFloat("Object thickness (m)##gi", &g_giThickness, 0.05f, 5.0f, "%.2f");
                ImGui::SliderFloat("Sample spacing##gi", &g_giExp, 1.0f, 3.0f, "%.2f");
                ImGui::SliderInt("Steps##gi", &g_giSteps, 4, 32);
                ImGui::SliderInt("Directions##gi", &g_giRotations, 1, 8);
                ImGui::SliderFloat("Light through leaves##gi", &g_giBackface, 0.0f, 1.0f, "%.2f");
                ImGui::SliderFloat("Bounce saturation##gi", &g_giSaturation, 0.0f, 4.0f, "%.2f");
                ImGui::SliderFloat("Multi-bounce##gi", &g_giMultiBounce, 0.0f, 1.0f, "%.2f");
                ImGui::Combo("AO source##gi", &g_giAoSource, "Fox / GTAO\0Bitmask (GI pass)\0Both\0");
                ImGui::SliderFloat("AO strength##gi", &g_giAoStrength, 0.0f, 4.0f, "%.2f");
                ImGui::SliderFloat("Ambient level##gi", &g_giAmbient, 0.5f, 1.5f, "%.2f");
                menu_help("Ambient level scales Fox's sky/probe ambient (and lamps), never sunlight. Lower "
                    "it a little (0.8-0.9) if GI makes shade too bright. Needs AO only on indirect light "
                    "and contact shadows on.");
                menu_help("Bounce only = exactly the light GI adds to the final picture (surface colour, "
                    "tonemap and grade included), no direct light. AO only = the darkening applied to ambient "
                    "light. Saturation > 1 makes colour bleed read more strongly; 1 = physical. Multi-bounce "
                    "feeds last frame's bounce back in (brighter enclosed spaces, slight lag on fast turns). "
                    "AO source: Bitmask = the GI pass's own occlusion (handles thin objects), Both = GTAO x "
                    "bitmask.");
                bool aoInd = g_giAoIndirect != 0;
                if (ImGui::Checkbox("AO only on indirect light##gi", &aoInd))
                {
                    g_giAoIndirect = aoInd ? 1 : 0;
                }
                menu_help("Fox darkens direct sunlight with AO too, which makes sunlit cracks look dirty. "
                    "On: AO only darkens ambient, lamps and bounce; the sun stays unoccluded. Needs "
                    "contact shadows on (they provide the sun-only light).");
                ImGui::TreePop();
            }
        }
        else
        {
            menu_off_note("[gi] enable = 1 (and [tonemap] probe = 1)");
        }
    }

    if (ImGui::CollapsingHeader("Ambient occlusion (GTAO)"))
    {
        menu_reset_button("ao");
        menu_about("Darkens creases, corners and the ground under objects where sky light cannot reach (GTAO replaces Fox's SSAO). F8 = same switch.",
            "Objects sit on the ground instead of floating; rock joints, foliage and clothing get depth.");
        if (g_aoEnable && !g_aoProbe && g_aoProbePs != NULL)
        {
            menu_live_toggle("On (off = Fox SSAO)##ao", &g_aoLive);
            ImGui::SliderFloat("Strength##ao", &g_aoIntensity, 0.2f, 2.0f, "%.2f");
            if (ImGui::IsItemDeactivatedAfterEdit())
            {
                g_menuAoDirty = 1;
            }
            ImGui::SliderFloat("Radius (m)##ao", &g_aoRadius, 0.25f, 8.0f, "%.2f");
            if (ImGui::IsItemDeactivatedAfterEdit())
            {
                g_menuAoDirty = 1;
            }
            menu_help("Strength: lower = lighter. Radius: how far around each point to look for "
                "blockers; small = tight contact, large = broad shading. Both apply on release.");
            // AO stand-in (2026-10-23): our GTAO lives in the game's own AO pass; when the game does not draw it, the GI pass's AO
            ImGui::TextDisabled("%s", !g_aoLive ? "Off: the game's own SSAO (when it draws it)" : (g_aoStandIn ?
                "The game draws no AO pass here: the GI pass's bitmask AO stands in ([gi] ao_strength)" :
                "Running in the game's AO pass (with the GI pass's AO too when [gi] ao_source = 2)"));
        }
        else
        {
            menu_off_note("[ao] enable = 1");
        }
    }

    if (ImGui::CollapsingHeader("Sun shadows (soft)"))
    {
        menu_reset_button("sun_shadow");
        menu_about("Our copy of Fox's sun pass. Soft = contact-hardening shadows: sharp where an object touches a surface, softer with the distance between the object and what it shades, like a real sun. Fox = Fox's pass; Copy of Fox = ours with Fox's maths (must look identical).",
            "Shadows that read like sunlight instead of one razor edge everywhere: a tree's canopy shadow softens with height, its trunk base stays sharp.");
        if (g_sunEnable && !g_sunFailed && g_sunOurPs[0] != NULL)
        {
            int mode = g_sunLive;
            ImGui::RadioButton("Soft##sun", &mode, 1);
            ImGui::SameLine();
            ImGui::RadioButton("Fox##sun", &mode, 0);
            ImGui::SameLine();
            ImGui::RadioButton("Copy of Fox (A/B)##sun", &mode, 2);
            g_sunLive = mode;
            ImGui::SliderFloat("Softness##sun", &g_sunSoftness, 0.0f, 1.0f, "%.2f");
            if (ImGui::TreeNode("Advanced##sun"))
            {
                ImGui::SliderFloat("Widest penumbra (m)##sun", &g_sunMaxPen, 0.1f, 3.0f, "%.2f");
                ImGui::SliderFloat("Edge contrast##sun", &g_sunContrast, 1.0f, 3.0f, "%.2f");
                ImGui::SliderInt("Blocker taps##sun", &g_sunBlockerTaps, 4, 32);
                ImGui::SliderInt("Filter taps##sun", &g_sunFilterTaps, 8, 48);
                ImGui::SliderFloat("Bias (m)##sun", &g_sunBias, 0.0f, 0.1f, "%.3f");
                menu_help("Softness 0.1 = a real sun (penumbra = 1 cm per metre between object and surface); 1 = Fox's own "
                    "sun disc (about 10x real, very soft, loses fine leaf shadows). Edge contrast 2 = Fox's darker edges, 1 = linear. Raise the taps if the soft edge "
                    "looks grainy; lower them for speed. Bias: raise if flat ground shows stripes.");
                ImGui::TreePop();
            }
        }
        else
        {
            menu_off_note("[sun_shadow] enable = 1");
        }
    }

    if (ImGui::CollapsingHeader("Contact shadows"))
    {
        menu_reset_button("contact_shadows");
        menu_about("Adds small sharp sun shadows under grass, rocks, feet and gear that the shadow map is too coarse to catch (Bend Studio screen-space shadows). F4 = same switch.",
            "Things visibly touch the ground; the tiny shadows Fox is missing.");
        if (g_csEnable)
        {
            int mode = g_csLive;
            ImGui::RadioButton("Ours##cs", &mode, 1);
            ImGui::SameLine();
            ImGui::RadioButton("Fox##cs", &mode, 0);
            ImGui::SameLine();
            ImGui::RadioButton("Debug mask##cs", &mode, 2);
            g_csLive = mode;
            ImGui::SliderFloat("Darkness##cs", &g_csStrength, 0.0f, 1.0f, "%.2f");
            menu_restart_tag();
            ImGui::SliderInt("Length (px)##cs", &g_csSamples, 16, 120);
            menu_restart_tag();
        }
        else
        {
            menu_off_note("[contact_shadows] enable = 1");
        }
    }

    if (ImGui::CollapsingHeader("Sun materials (BRDF)"))
    {
        menu_reset_button("sun_brdf");
        menu_about("Specular and diffuse model of the sun pass and of the lamps we draw ([local_light_shadows]). GGX is matched to Fox's own lobe (same width and energy) with a longer tail; skin gets a second, sharper lobe for an oily sheen; Burley adds retro-reflective rim light on rough surfaces. Hair and metals with Fox's anisotropy keep Fox's lobe. Needs Soft mode above (the A/B copy stays exact).",
            "Faces, hands, leather and wet surfaces get a more natural highlight; dry ground and foliage look the same as before.");
        if (g_sunEnable && !g_sunFailed && g_sunOurPs[0] != NULL && g_sunLive == 1)
        {
            bool ggx = g_brdfGgx != 0;
            ImGui::Checkbox("GGX specular (matched to Fox)##brdf", &ggx);
            g_brdfGgx = ggx ? 1 : 0;
            ImGui::SliderFloat("Skin dual lobe##brdf", &g_brdfSkin, 0.0f, 1.0f, "%.2f");
            ImGui::SliderFloat("Burley diffuse##brdf", &g_brdfBurley, 0.0f, 1.0f, "%.2f");
            ImGui::SliderFloat("Grazing highlights##brdf", &g_brdfGrazing, 0.0f, 1.0f, "%.2f");
            menu_help("Grazing highlights: 0 keeps Fox's view-independent look; higher brightens highlights seen at a shallow angle "
                "(rough ground gets up to 2x brighter at 1). Burley 0 = Fox's Lambert.");
        }
        else
        {
            menu_off_note("[sun_shadow] enable = 1 and Soft mode");
        }
    }

    if (ImGui::CollapsingHeader("Lantern and lamp shadows"))
    {
        menu_reset_button("local_light_shadows");
        menu_about("Lanterns, lamps and fires that Fox draws without a shadow map get shadows from what is on screen: a short march through the depth buffer toward each light.",
            "A lantern on a table darkens the ground under the table and throws shadows of the chair, boxes and Snake, instead of lighting everything through solid objects.");
        if (g_llsEnable && !g_llsFailed && g_llsOurPs != NULL)
        {
            menu_live_toggle("On##lls", &g_llsLive);
            ImGui::SliderFloat("Darkness##lls", &g_llsStrength, 0.0f, 1.0f, "%.2f");
            ImGui::SliderFloat("Voxel shadows (needs Voxel world probe)##lls", &g_llsVoxel, 0.0f, 1.0f, "%.2f");
            ImGui::SliderFloat("Flame size (m)##lls", &g_llsLightSize, 0.0f, 1.0f, "%.2f");
            {
                bool sp = g_llsSpot != 0;
                if (ImGui::Checkbox("Spot lights too (flashlight; restart)##lls", &sp))
                {
                    g_llsSpot = sp ? 1 : 0;
                }
            }
            menu_help("Also traces each lamp's shadow through the voxelized world, so things off screen and characters walking past the light cast shadows too (resolution 0.5 m: thin objects become soft blobs, the screen-space part keeps fine detail). 0 = screen-space only.");
            if (ImGui::TreeNode("Advanced##lls"))
            {
                ImGui::SliderFloat("Longest shadow (m)##lls", &g_llsRay, 0.5f, 20.0f, "%.1f");
                ImGui::SliderFloat("Thickest blocker (m)##lls", &g_llsThickness, 0.05f, 3.0f, "%.2f");
                ImGui::SliderFloat("Light body (m)##lls", &g_llsBody, 0.0f, 2.0f, "%.2f");
                ImGui::SliderFloat("Bias (m)##lls", &g_llsBias, 0.005f, 0.3f, "%.3f");
                ImGui::SliderInt("Steps##lls", &g_llsSteps, 4, 48);
                menu_help("Longest shadow: how far from a surface toward the light the search goes. Thickest blocker: things thicker than this are treated as too big to be in front (walls far behind). Light body: the lantern housing around the flame never shadows. Raise Bias if surfaces shadow themselves.");
                ImGui::TreePop();
            }
        }
        else
        {
            menu_off_note("[local_light_shadows] enable = 1");
        }
    }

    ImGui::SeparatorText("AIR AND WEATHER");

    if (ImGui::CollapsingHeader("Weather and atmosphere"))
    {
        menu_about("One description of the air, from the game's own weather (clear, cloudy, rain, sandstorm, fog) and time of "
            "day, that every light effect follows. Now: how spread the sun's light is (diffuseness) softens and weakens the sun "
            "shadows, ray-traced and shadow-map alike. Later: the sky, fog and clouds from the same state.",
            "Overcast, rain and fog no longer cast clear-day shadows; weather changes blend smoothly.");
        bool on = g_atmoOn != 0;
        if (ImGui::Checkbox("Weather-aware shadows##atmo", &on))
        {
            g_atmoOn = on ? 1 : 0;
        }
        {
            // ADR-0044 B2 (mgsvcs_cloudlight.h): the volumetric clouds' own shadows in the sun pass
            bool cs = g_cloudShadowOn != 0;
            if (ImGui::Checkbox("Cloud shadows from the volumetric clouds##atmo", &cs))
            {
                g_cloudShadowOn = cs ? 1 : 0;
            }
            ImGui::SameLine();
            ImGui::TextDisabled("%s", cloud_shadow_valid() ? "(in use)" :
                (!g_cloudsOn ? "(volumetric clouds off)" : "(waiting for the clouds)"));
            bool dbg = g_cloudShadowDebug != 0;
            if (ImGui::Checkbox("Debug: sun pass shows the cloud lookup (take a snapshot)##atmo", &dbg))
            {
                g_cloudShadowDebug = dbg ? 1 : 0;
            }
        }
        if (g_atmo.known)
        {
            ImGui::Text("Weather: %s -> %s (%.0f %%), time %.1f h, diffuseness %.2f", atmo_weather_name(g_atmo.weather[0]),
                atmo_weather_name(g_atmo.weather[2]), (double)(g_atmo.blend * 100.0f), (double)g_atmo.todHours,
                (double)g_atmo.diffuse);
        }
        else
        {
            ImGui::TextDisabled("Weather: not read (the photo-mode hooks are off or not found)");
        }
        if (g_atmoFox.tick != 0 && GetTickCount() - g_atmoFox.tick < 2000 && g_atmoFox.lightDir[3] > 0.5f)
        {
            // world state S0 (log only): what Fox's frame says
            const float* R = g_atmoFox.lightRaw;
            ImGui::Text("Fox light: up %.2f, raw %.4g, exposure %.4g; fog rows %.3g %.3g / %.3g %.3g",
                (double)g_atmoFox.lightDir[1], (double)(0.2126f * R[0] + 0.7152f * R[1] + 0.0722f * R[2]), (double)R[3],
                (double)g_atmoFox.fog[0], (double)g_atmoFox.fog[1], (double)g_atmoFox.fog[4], (double)g_atmoFox.fog[5]);
        }
        if (g_atmoOn)
        {
            ImGui::SliderFloat("Diffuseness: cloudy##atmo", &g_atmoWx[1].diffuse, 0.0f, 1.0f, "%.2f");
            ImGui::SliderFloat("Diffuseness: rain##atmo", &g_atmoWx[2].diffuse, 0.0f, 1.0f, "%.2f");
            ImGui::SliderFloat("Diffuseness: sandstorm##atmo", &g_atmoWx[3].diffuse, 0.0f, 1.0f, "%.2f");
            ImGui::SliderFloat("Diffuseness: fog##atmo", &g_atmoWx[4].diffuse, 0.0f, 1.0f, "%.2f");
            ImGui::SliderFloat("Diffuseness: pouring##atmo", &g_atmoWx[5].diffuse, 0.0f, 1.0f, "%.2f");
            ImGui::SliderFloat("Softest ray sun size (rad)##atmo", &g_atmoConeMax, 0.02f, 0.6f, "%.2f");
            ImGui::SliderFloat("Softest shadow-map blur (x)##atmo", &g_atmoSoftMax, 1.0f, 12.0f, "%.1f");
            ImGui::SliderFloat("Shadow fade when fully diffuse##atmo", &g_atmoFadeMax, 0.0f, 1.0f, "%.2f");
            menu_help("Diffuseness: 0 = the sun is a sharp disc (crisp shadows), 1 = its light is spread over the whole sky. "
                "Each weather has its own value; during a weather change they blend. At full diffuseness the sun looks as "
                "large as 'softest ray sun size', the shadow-map blur is multiplied by its slider, and shadows lose 'shadow "
                "fade' of their strength. Clear weather is always 0.");
        }
        ImGui::SeparatorText("Physical sky (stage 3)");
        {
            bool sk = g_atmoSkyOn != 0;
            if (ImGui::Checkbox("Compute the physical sky model##atmo", &sk))
            {
                g_atmoSkyOn = sk ? 1 : 0;
            }
            if (g_atmoSkyOn)
            {
                bool sl = g_atmoSkyLight != 0;
                if (ImGui::Checkbox("Use it for sky light (voxel band and rays)##atmo", &sl))
                {
                    g_atmoSkyLight = sl ? 1 : 0;
                }
                bool sv = g_atmoSkyView != 0;
                if (ImGui::Checkbox("Show the model sky next to Fox's (top right)##atmo", &sv))
                {
                    g_atmoSkyView = sv ? 1 : 0;
                }
                ImGui::SeparatorText("Physical mode");
                ImGui::SliderFloat("Ambient: Fox reshaped (0) .. physical (1)##atmo", &g_atmoTakeover, 0.0f, 1.0f, "%.2f");
                {
                    const int rtOn = g_rtLive && !g_rtFailed && GetTickCount() - g_rtResolveTick < 500;
                    if (rtOn)
                    {
                        ImGui::Text("Physical ambient: running (ray traced)");
                    }
                    else
                    {
                        ImGui::TextColored(ImVec4(1.0f, 0.7f, 0.3f, 1.0f), "Physical ambient: NOT running - %s",
                            g_rtFailed ? "ray tracing failed (see Lighting model)" :
                            (!g_rtLive ? "turn on Lighting model > Hardware ray tracing test" : "waiting for the ray pass"));
                    }
                }
                ImGui::SliderFloat("Sky level: Fox's (0) .. from the sun (1)##atmo", &g_atmoBalance, 0.0f, 1.0f, "%.2f");
                ImGui::SliderFloat("Physical sky level correction##atmo", &g_atmoPhysMul, 0.05f, 4.0f, "%.2f");
                menu_help("Ambient 1: the light in shade is ours (ray-traced bounce + the physical sky seen through the rays), "
                    "not the game's ambient reshaped; needs the hardware ray tracing test on (otherwise the game's stays). Sky "
                    "level 1: the sky's brightness follows the sun's real strength (the physical sun-to-sky balance: deep "
                    "contrast on clear days, soft light in overcast), not the game's sky brightness. The correction factor is "
                    "there until the offline reference calibrates it: raise it if shade looks too dark, lower if too bright.");
                ImGui::SeparatorText("Sky and sunlight");
                ImGui::SliderFloat("Visible sky: Fox (0) .. physical (1)##atmo", &g_atmoDome, 0.0f, 1.0f, "%.2f");
                ImGui::SliderFloat("Sky colour: Fox (0) .. physical (1)##atmo", &g_atmoColour, 0.0f, 1.0f, "%.2f");
                ImGui::SliderFloat("Sunlight colour: Fox (0) .. physical (1)##atmo", &g_atmoSun, 0.0f, 1.0f, "%.2f");
                menu_help("Sunlight colour: the sun's light as it reaches the ground through the model's air: orange-red when "
                    "low, near white when high, dimmer in haze, sandstorm and fog. Brightness stays the game's (except the "
                    "extra haze of bad weather). Applies only while the sun is up (the moon keeps the game's colour); the "
                    "switch uses the time of day.");
                ImGui::Text("Visible sky: %s", g_skyDomeOurPs == NULL ? "Fox's sky shader not captured yet (restart or load an area)" :
                    (GetTickCount() - g_atmoDomeTick < 500 ? "physical model drawn" :
                    (g_skyDomeSeen ? "Fox's (blend 0, or no sky in view)" : "Fox has not drawn its sky yet")));
                menu_help("Visible sky: how much of the sky you see comes from the physical model (0 = the game's own sky). Moon, "
                    "stars, fog and the game's colour grading stay. Sky colour: 0 keeps the game's sky colour (only the shape "
                    "changes), 1 takes the physical colour (bluer shade under a clear sky, warm glow toward a low sun, cooler "
                    "on the other side); it applies to the visible sky and to the sky light alike, so they always agree. "
                    "Brightness stays matched to the game's.");
                ImGui::SliderFloat("Haze: cloudy##atmo", &g_atmoWx[1].haze, 1.0f, 20.0f, "%.1f");
                ImGui::SliderFloat("Haze: rain##atmo", &g_atmoWx[2].haze, 1.0f, 20.0f, "%.1f");
                ImGui::SliderFloat("Haze: sandstorm##atmo", &g_atmoWx[3].haze, 1.0f, 30.0f, "%.1f");
                ImGui::SliderFloat("Haze: fog##atmo", &g_atmoWx[4].haze, 1.0f, 30.0f, "%.1f");
                ImGui::SliderFloat("Haze: pouring##atmo", &g_atmoWx[5].haze, 1.0f, 30.0f, "%.1f");
                bool ovc = g_atmoSkyOvercast != 0;
                if (ImGui::Checkbox("Overcast hands the sky back to the game's##atmo", &ovc))
                {
                    g_atmoSkyOvercast = ovc ? 1 : 0;
                }
                ImGui::SliderFloat("Overcast: cloudy##atmo", &g_atmoWx[1].overcast, 0.0f, 1.0f, "%.2f");
                ImGui::SliderFloat("Overcast: rain##atmo", &g_atmoWx[2].overcast, 0.0f, 1.0f, "%.2f");
                ImGui::SliderFloat("Overcast: sandstorm##atmo", &g_atmoWx[3].overcast, 0.0f, 1.0f, "%.2f");
                ImGui::SliderFloat("Overcast: fog##atmo", &g_atmoWx[4].overcast, 0.0f, 1.0f, "%.2f");
                ImGui::SliderFloat("Overcast: pouring##atmo", &g_atmoWx[5].overcast, 0.0f, 1.0f, "%.2f");
                menu_help("ADR-0044 A3. The physical sky has no clouds, so in bad weather it drew a clear sky (blue top, a yellow "
                    "band in rain). It now hands back to the game's own overcast sky by this much per weather (or by the game's own "
                    "overcast value, if larger). Not while the volumetric clouds draw: they are the overcast then.");
                ImGui::Text("Model sky: %s, matched to Fox x (%.3g, %.3g, %.3g)",
                    g_atmoReady && GetTickCount() - g_atmoSkyTick < 500 ? "running" : (g_atmoFailed ? "failed" : "waiting"),
                    (double)g_atmoGain[0], (double)g_atmoGain[1], (double)g_atmoGain[2]);
                menu_help("A physical sky (air, haze, ozone, light scattered many times; Hillaire 2020) computed every frame "
                    "from the real sun direction, with more haze in bad weather. It is scaled to the same overall brightness "
                    "and tint as the game's own sky, so only its SHAPE is new: brighter toward the sun, the glow at the "
                    "horizon, the darker side away from the sun. With 'use it for sky light' the ambient light follows that "
                    "shape. The discs show it (left) next to the game's sky (right), seen from below, straight up in the "
                    "centre.");
            }
        }
    }

    if (ImGui::CollapsingHeader("Volumetric clouds"))
    {
        menu_about("Real 3D clouds (stage 5 of the atmosphere, RDR2 look) in place of the game's flat cloud layers: cumulus with "
            "flat bases and sunlit tops, dark rain decks, thin cirrus high up. Lit by the same sun and sky as everything else, "
            "the weather sets how cloudy it is. Drawn at a quarter of the pixels each frame and carried over between frames.",
            "Puffy clouds with depth, glowing edges toward the sun, orange-lit clouds at sunset, grey overcast in rain.");
        if (!g_cloudsEnable)
        {
            menu_off_note("[clouds] enable = 1");
        }
        else
        {
            bool co = g_cloudsOn != 0;
            if (ImGui::Checkbox("Volumetric clouds (replace the game's)##clouds", &co))
            {
                g_cloudsOn = co ? 1 : 0;
            }
            if (g_cloudsOn)
            {
                DWORD now = GetTickCount();
                ImGui::Text("Clouds: %s", g_cloudFailed ? "FAILED (see mgsvcs_core.log)" :
                    (now - g_cloudTick < 500 ? "drawing" :
                    (g_skyDomeOurPs == NULL ? "waiting for the game's sky shader (load an area)" :
                    (now - g_atmoSkyTick > 500 ? "not drawing: the physical sky model is off" : "waiting for the sky to be drawn"))));
                if (now - g_cloudTick < 500)
                {
                    ImGui::Text("Image %ux%u, game's cloud layers %s", g_cloudW, g_cloudH,
                        g_cloudFoxPsN > 0 ? (g_cloudsFoxToo ? "also drawn" : "hidden") : "not seen yet");
                }
                bool ft = g_cloudsFoxToo != 0;
                if (ImGui::Checkbox("Game's clouds too (old, for comparison)##clouds", &ft))
                {
                    g_cloudsFoxToo = ft ? 1 : 0;
                }
                bool st = g_cloudsStars != 0;
                if (ImGui::Checkbox("Stars hidden behind clouds##clouds", &st))
                {
                    g_cloudsStars = st ? 1 : 0;
                }
                ImGui::SliderFloat("Amount of cloud (x weather)##clouds", &g_cloudsCover, 0.0f, 2.0f, "%.2f");
                ImGui::SliderFloat("Cloud base height (+ m)##clouds", &g_cloudsBase, -1000.0f, 3000.0f, "%.0f");
                ImGui::SliderFloat("Brightness##clouds", &g_cloudsBright, 0.2f, 3.0f, "%.2f");
                ImGui::SliderFloat("Density##clouds", &g_cloudsDensity, 0.2f, 3.0f, "%.2f");
                ImGui::SliderFloat("Wispy edges##clouds", &g_cloudsErosion, 0.0f, 1.0f, "%.2f");
                ImGui::SliderFloat("Sky light on clouds##clouds", &g_cloudsAmbient, 0.0f, 2.0f, "%.2f");
                ImGui::SliderFloat("Dark rims (powder)##clouds", &g_cloudsPowder, 0.0f, 2.0f, "%.2f");
                ImGui::SliderFloat("Wind (m/s)##clouds", &g_cloudsWind, 0.0f, 60.0f, "%.1f");
                ImGui::SliderFloat("Wind direction (deg)##clouds", &g_cloudsWindDir, 0.0f, 360.0f, "%.0f");
                ImGui::SliderFloat("Step length (m)##clouds", &g_cloudsStep, 50.0f, 600.0f, "%.0f");
                ImGui::SliderFloat("New-sample share##clouds", &g_cloudsFresh, 0.05f, 1.0f, "%.2f");
                if (ImGui::TreeNode("Per weather##clouds"))
                {
                    static const char* names[kAtmoWxCount] = { "Clear", "Cloudy", "Rain", "Sandstorm", "Fog", "Pouring" };
                    for (int k = 0; k < kAtmoWxCount; ++k)
                    {
                        char lab[64];
                        ImGui::Text("%s", names[k]);
                        sprintf_s(lab, sizeof(lab), "Coverage##cw%d", k);
                        ImGui::SliderFloat(lab, &g_atmoWx[k].cloud[0], 0.0f, 1.0f, "%.2f");
                        sprintf_s(lab, sizeof(lab), "Type (flat .. towering)##cw%d", k);
                        ImGui::SliderFloat(lab, &g_atmoWx[k].cloud[1], 0.0f, 1.0f, "%.2f");
                        sprintf_s(lab, sizeof(lab), "Rain darkness##cw%d", k);
                        ImGui::SliderFloat(lab, &g_atmoWx[k].cloud[2], 0.0f, 1.0f, "%.2f");
                        sprintf_s(lab, sizeof(lab), "Cirrus##cw%d", k);
                        ImGui::SliderFloat(lab, &g_atmoWx[k].cloud[3], 0.0f, 1.0f, "%.2f");
                        sprintf_s(lab, sizeof(lab), "Base height (m)##cw%d", k);
                        ImGui::SliderFloat(lab, &g_atmoWx[k].cloud[4], 200.0f, 4000.0f, "%.0f");
                        sprintf_s(lab, sizeof(lab), "Mid-level sheet (formation v2)##cw%d", k);
                        ImGui::SliderFloat(lab, &g_atmoWx[k].cloud[5], 0.0f, 1.0f, "%.2f");
                        sprintf_s(lab, sizeof(lab), "Mid-level sheet height (m)##cw%d", k);
                        ImGui::SliderFloat(lab, &g_atmoWx[k].cloud[6], 2500.0f, 8000.0f, "%.0f");
                    }
                    ImGui::TreePop();
                }
                menu_help("Amount of cloud: scales the weather's cloud cover (1 = as the weather says). Cloud base height: "
                    "raise it if clouds sit on mountain tops. Brightness / density: overall look. Wispy edges: how much fine "
                    "detail eats into the cloud edges. Step length: smaller = finer clouds far away, but slower. New-sample "
                    "share: lower = smoother but slower to follow fast camera turns. Needs the physical sky model "
                    "(Weather and atmosphere) running.");
            }
        }
    }

    if (ImGui::CollapsingHeader("Light shafts"))
    {
        menu_reset_button("shafts");
        menu_about("Sunlight (and moonlight) scattered by haze: bright beams where light gets through, dark where trees, rocks or buildings block it. The haze follows Fox's own fog for the place, time of day and weather.",
            "Depth and atmosphere, strongest when you look toward the light; foggy or dusty places get thicker beams.");
        if (g_shaftEnable && !g_shaftFailed && g_shaftCs != NULL)
        {
            menu_live_toggle("On##shafts", &g_shaftLive);
            ImGui::SliderFloat("Strength##shafts", &g_shaftIntensity, 0.0f, 4.0f, "%.2f");
            ImGui::SliderFloat("Follow Fox fog##shafts", &g_shaftFogScale, 0.0f, 4.0f, "%.2f");
            if (ImGui::TreeNode("Advanced##shafts"))
            {
                ImGui::SliderFloat("Clear-air haze (1/m)##shafts", &g_shaftDensity, 0.0f, 0.01f, "%.4f");
                ImGui::SliderFloat("Moonlight boost##shafts", &g_shaftNight, 0.0f, 1.0f, "%.2f");
                ImGui::SliderFloat("Forward scattering##shafts", &g_shaftAniso, 0.0f, 0.9f, "%.2f");
                ImGui::SliderFloat("Reach (m)##shafts", &g_shaftDist, 20.0f, 200.0f, "%.0f");
                ImGui::SliderFloat("Scene dimming##shafts", &g_shaftExtinction, 0.0f, 1.0f, "%.2f");
                ImGui::SliderInt("Steps##shafts", &g_shaftSteps, 4, 48);
                menu_help("Follow Fox fog: the haze is as thick as Fox's own fog of the place, time and weather (1 = Fox, 2 = twice as thick); clear-air haze adds a little everywhere. Forward scattering: higher = beams only toward the sun. Scene dimming: how much of the haze's own extinction also darkens distant objects. Independent of GI; needs [tonemap] probe = 1 (it is drawn inside our lighting-combine copy).");
                ImGui::TreePop();
            }
        }
        else
        {
            menu_off_note("[shafts] enable = 1 (and [tonemap] probe = 1)");
        }
    }

    ImGui::SeparatorText("WATER");

    if (ImGui::CollapsingHeader("Water"))
    {
        // Developer tools > Water, reorganised 2026-10-18 (human: "the menu is a mess, too much outdated water stuff"): rivers first
        // (what you use), then the sea, caustics and the debug views; everything superseded or switched off is under Archived at the
        // bottom (kept, off by default: feedback "keep old work"). Every control of before is still here.
        menu_reset_button("water");
        {
            // the in-game cost test of the river surface (ADR-0037 amendment 39)
            if (g_r3CostPhase >= 0)
            {
                ImGui::Text("Measuring the river: %s (%d of %d) - stand still", kR3CostNames[g_r3CostPhase], g_r3CostPhase + 1, kR3CostPhases);
            }
            else if (ImGui::Button("Measure the river's cost (~20 s, stand still at a river)##water"))
            {
                river3_cost_start();
            }
            menu_help("Times the river surface for 2.5 s with each costly part switched off in turn (voxel reflections, the blocked-ray "
                "test, the screen-space march, the soft sun shadow, fine ripples, foam rafts and mud), then puts everything back. Close the "
                "menu and keep the camera still while it runs; the table is written to the log and shown here.");
            if (g_r3CostDone)
            {
                for (int k = 0; k < kR3CostPhases; ++k)
                {
                    ImGui::Text("  %-42s %.2f ms", kR3CostNames[k], g_r3CostMs[k]);
                }
            }
        }
        menu_about("Rivers: river v3 (flow round rocks, ripples, foam, wakes) with our own look on Fox's meshes; the sea: FFT waves, "
            "reflections, foam and glitter. F2 = ours / Fox.", "Water that reacts to the current, the weather and you.");
        if (water_armed())
        {
            int live = g_waterLive;
            ImGui::RadioButton("Ours##water", &live, 1);
            ImGui::SameLine();
            ImGui::RadioButton("Fox##water", &live, 0);
            g_waterLive = live;
            if (g_waterFailed)
            {
                ImGui::TextColored(ImVec4(1.0f, 0.4f, 0.3f, 1.0f), "Water setup failed - see mgsvcs_core.log");
            }
            {
                int preset = g_waterPreset;
                if (ImGui::Combo("Preset##water", &preset, "Performance (reflections, glitter, spray, legs, fine ripples off)\0Quality (all on)\0Custom (the sliders below)\0"))
                {
                    g_waterPreset = preset;
                    water_apply_preset(preset);
                }
                menu_help("Performance switches off the costly optional parts (ocean reflections, sun glitter, spray, the legs' "
                    "interaction, reflection occlusion, the river's fine ripples and scene reflections, half the flow sweeps). "
                    "Quality turns them all on. Measure the difference in Performance (GPU time per pass).");
            }

            // ---------------------------------------------------------------- rivers
            if (ImGui::TreeNodeEx("Rivers##water", ImGuiTreeNodeFlags_DefaultOpen))
            {
                bool v3 = g_river3 != 0;
                if (ImGui::Checkbox("River v3 (flow, ripples, foam that follow the terrain)##water", &v3))
                {
                    g_river3 = v3 ? 1 : 0;
                }
                if (g_river3)
                {
                    bool sf = g_river3Surface != 0;
                    if (ImGui::Checkbox("Surface reacts: ripples follow the current, rocks and bodies deform it##water", &sf))
                    {
                        g_river3Surface = sf ? 1 : 0;
                    }
                    if (g_river3Surface)
                    {
                        // the look first: it decides how everything below is lit
                        {
                            bool lk = g_river3Look != 0;
                            if (ImGui::Checkbox("Our river look: reflections, sun on the ripples, depth colour##water", &lk))
                            {
                                g_river3Look = lk ? 1 : 0;
                            }
                            menu_help("The river keeps Fox's surface (its shape, small waves, flow, foam, whitewater) but is lit like real "
                                "water: it mirrors the banks, Snake and the sky by Fresnel's law (more at low angles), every ripple bends "
                                "that reflection and catches the sun (not behind a mountain or a cliff), the bed is refracted, and the "
                                "water darkens and colours with depth (Afghanistan clear and blue-green, Africa silty brown). Off = Fox's "
                                "look. The first time it is switched on the game pauses ~2 s (two shaders compile).");
                            if (g_river3Look)
                            {
                                ImGui::SliderFloat("Look: sun highlight roughness##water", &g_river3LookRough, 0.01f, 0.4f, "%.3f");
                                menu_help("Small = sharp sun sparkles on the ripples; large = a soft sheen.");
                                ImGui::SliderFloat("Look: ripples in the reflection##water", &g_river3LookRipRefl, 0.0f, 1.0f, "%.2f");
                                menu_help("How much the waves and ripples break up the mirrored banks and sky (0 = a flat mirror).");
                                ImGui::SliderFloat("Look: Fox's small waves##water", &g_river3LookFoxWaves, 0.0f, 2.0f, "%.2f");
                                menu_help("Strength of Fox's scrolling small-wave pattern under our light (1 = as Fox draws it).");
                                bool ro = g_river3ReflOcclusion != 0;
                                if (ImGui::Checkbox("Look: blocked rays mirror the underside##water", &ro))
                                {
                                    g_river3ReflOcclusion = ro ? 1 : 0;
                                }
                                ImGui::Combo("Look: view##water", &g_river3LookDebug,
                                    "The look\0Fresnel (how much it mirrors)\0Reflection only\0The water below only\0Sun highlight only\0");
                            }
                        }
                        ImGui::SeparatorText("The river you approved");
                        ImGui::SliderFloat("Ripples follow the current##water", &g_river3FlowFollow, 0.0f, 1.0f, "%.2f");
                        {
                            bool fj = g_river3FlowJump != 0;
                            if (ImGui::Checkbox("New ripple pattern every cycle (no back and forth)##water", &fj))
                            {
                                g_river3FlowJump = fj ? 1 : 0;
                            }
                            menu_help("The ripples that follow the current are a pattern dragged along for 2 s and faded into a fresh "
                                "copy. Off (as before 19 October): every cycle starts from the same spot, so the water swaps back and forth "
                                "between the same patterns, most visible in the reflections. On: each cycle starts from a new spot.");
                        }
                        ImGui::SliderFloat("Surface deformation (rocks, legs)##water", &g_river3Slope, 0.0f, 4.0f, "%.2f");
                        ImGui::SliderFloat("Ripples (waves from bodies)##water", &g_river3Ripples, 0.0f, 4.0f, "%.2f");
                        ImGui::SliderFloat("Fine ripples (2 cm near Snake, bounce off rocks)##water", &g_river3FineRipples, 0.0f, 16.0f, "%.1f");
                        menu_help("The centimetre rings round the legs, splash drops, raindrops and bullet rings, on a 2 cm grid round "
                            "Snake and an 8 cm grid out to ~18 m; they reflect off rocks, banks and legs that stand still. 0 = off.");
                        if (!g_river3Look)
                        {
                            ImGui::SliderFloat("Reflections of the scene (Fox's look)##water", &g_river3Reflect, 0.0f, 1.0f, "%.2f");
                            ImGui::SliderFloat("Sky in the reflections (Fox's look)##water", &g_river3SkyRefl, 0.0f, 1.0f, "%.2f");
                        }
                        bool ww = g_river3FoxWhitewater != 0;
                        if (ImGui::Checkbox("Foam with Fox's whitewater, at every rock and at the legs##water", &ww))
                        {
                            g_river3FoxWhitewater = ww ? 1 : 0;
                        }
                        ImGui::SliderFloat("Foam##water", &g_river3Foam, 0.0f, 1.0f, "%.2f");
                        ImGui::SliderFloat("Mud stirred up when wading##water", &g_river3Mud, 0.0f, 3.0f, "%.2f");
                        menu_help("Walking, a horse or a vehicle through shallow water stirs silt up from the bed: a brown cloud that "
                            "hangs round you in calm water and is drawn out into a plume by a current, then settles. More in Africa's "
                            "muddy rivers than on Afghanistan's gravel. 0.10 = the amount you chose (2026-10-24), 0 = off.");
                        if (g_river3Mud > 0.0f)
                        {
                            ImGui::SliderFloat("Mud: settles in (s)##water", &g_river3MudSettle, 5.0f, 120.0f, "%.0f");
                        }
                        if (ImGui::TreeNodeEx("New layers: try them one at a time##water", ImGuiTreeNodeFlags_DefaultOpen))
                        {
                            ImGui::TextWrapped("Not yet confirmed in the game. Turn one on, look at the same spot with it on and off, then go "
                                "to the next.");
                            if (ImGui::Button("Turn all new layers off (the last look you approved)##water"))
                            {
                                water_new_layers_off();
                            }
                            {
                                bool bh = g_river3BulletHits != 0;
                                if (ImGui::Checkbox("Bullets and grenades make rings##water", &bh))
                                {
                                    g_river3BulletHits = bh ? 1 : 0;
                                }
                                menu_help("Where a shot or an explosion splashes into a river, a small round crater rings out thin waves "
                                    "from the exact impact point (with Fox's own splash). Needs Fine ripples on. Paused while it rains (the game "
                                    "draws raindrop splashes like a shot's). Off = Fox's splash only.");
                            }
                            ImGui::SliderFloat("Splash droplets round moving legs##water", &g_river3Splash, 0.0f, 4.0f, "%.2f");
                            menu_help("Water thrown up by a moving leg falls back as drops: small sharp rings beside Snake while he wades. "
                                "1 = natural, more = a messier wade, 0 = off. Needs Fine ripples on.");
                            ImGui::SliderFloat("Raindrops ring on the river##water", &g_river3RainRipples, 0.0f, 4.0f, "%.2f");
                            menu_help("While it rains, small rings (up to ~12 cm) dot the river, drawn per pixel so they show far away "
                                "too. 1 = steady rain, more = a downpour. 0 = off.");
                            ImGui::SliderFloat("Swirling flow: eddies behind rocks##water", &g_river3Swirl, 0.0f, 3.0f, "%.2f");
                            menu_help("Rocks in a current shed eddies from alternate sides, and the current carries and mixes them "
                                "downstream: the ripples, foam and wakes swirl with them. 1 = natural, 0 = off (the steady current).");
                            ImGui::SliderFloat("Travelling foam (bubble rafts on the current)##water", &g_river3Rafts, 0.0f, 3.0f, "%.2f");
                            menu_help("What breaks off the foam at rocks and legs floats away: patches of bubbles carried by the current, "
                                "stretched into lines behind rocks, gathering in eddies and along the banks, their bubbles popping until "
                                "only a lace is left. 1 = natural, 0 = off. Needs foam on; best with Swirling flow.");
                            if (g_river3Rafts > 0.0f)
                            {
                                ImGui::SliderFloat("Travelling foam: lasts (s)##water", &g_river3RaftLife, 3.0f, 120.0f, "%.0f");
                                ImGui::SliderFloat("Travelling foam: patch size##water", &g_river3RaftSize, 0.3f, 3.0f, "%.2f");
                            }
                            ImGui::SliderFloat("Wet banks and rocks##water", &g_river3Wet, 0.0f, 2.0f, "%.2f");
                            menu_help("Ground, rocks and roots above the river are soaked dark and glossy where the water reaches, drying "
                                "slowly. 1 = natural, 0 = off.");
                            ImGui::SliderFloat("Wakes: V behind rocks and legs##water", &g_river3VWake, 0.0f, 16.0f, "%.1f");
                            menu_help("A V of small waves opens downstream from every rock and from Snake's legs, out of a wave simulation "
                                "carried by the current. 0 = off.");
                            {
                                bool sp = g_river3SoftPlants != 0;
                                if (ImGui::Checkbox("Plants in the water are soft (no ripples, little foam)##water", &sp))
                                {
                                    g_river3SoftPlants = sp ? 1 : 0;
                                }
                                menu_help("Grass, reeds and foliage standing in the river let the water flow through them. Off = they "
                                    "count as rocks.");
                            }
                            {
                                bool rm = g_waterRiverModels != 0;
                                if (ImGui::Checkbox("Also the rivers and ponds built as models##water", &rm))
                                {
                                    g_waterRiverModels = rm ? 1 : 0;
                                }
                                menu_help("Some water in Africa (ponds, slow stretches) is a model mesh with its own Fox shader. On = river "
                                    "v3 there too. Off = Fox's own.");
                            }
                            {
                                bool ss = g_river3SoftShadow != 0;
                                if (ImGui::Checkbox("Shadows on the water like on the ground##water", &ss))
                                {
                                    g_river3SoftShadow = ss ? 1 : 0;
                                }
                                menu_help("The sun shadow on the river is filtered like the ground beside it. Off = Fox's single-tap shadow.");
                            }
                            ImGui::TreePop();
                        }
                    }
                    if (ImGui::TreeNodeEx("Tuning##riverlayers", 0))
                    {
                        if (g_river3Swirl > 0.0f)
                        {
                            ImGui::SliderFloat("Swirling flow: eddy dimples##water", &g_river3SwirlDip, 0.0f, 4.0f, "%.2f");
                            ImGui::SliderFloat("Swirling flow: how long eddies last (s)##water", &g_river3SwirlFriction, 2.0f, 120.0f, "%.0f");
                        }
                        ImGui::SliderFloat("Wakes: V width (wave speed)##water", &g_river3VWakeSpeed, 0.1f, 1.5f, "%.2f");
                        if (g_river3SoftPlants)
                        {
                            ImGui::SliderFloat("Foam through plants##water", &g_river3PlantFoam, 0.0f, 1.0f, "%.2f");
                        }
                        if (g_river3RegionLook || g_river3Look)
                        {
                            ImGui::SliderFloat("Afghanistan water: amount##water", &g_river3RegionStrength[1], 0.0f, 2.0f, "%.2f");
                            ImGui::SliderFloat("Africa water: amount##water", &g_river3RegionStrength[2], 0.0f, 2.0f, "%.2f");
                            ImGui::Text("This map: %s", g_river3Region == 1 ? "Afghanistan" : (g_river3Region == 2 ? "Africa" : "not known yet"));
                        }
                        ImGui::SliderFloat("Fine ripples: how strongly legs make them##water", &g_river3FineSource, 0.0f, 4.0f, "%.2f");
                        ImGui::SliderFloat("Wake from bodies in the water##water", &g_river3WaveSource, 0.0f, 0.6f, "%.2f");
                        ImGui::SliderFloat("Wave damping##water", &g_river3WaveDamp, 0.3f, 4.0f, "%.2f");
                        ImGui::SliderFloat("Foam lasts (s)##water", &g_river3FoamDecay, 0.3f, 4.0f, "%.1f");
                        ImGui::SliderFloat("Foam along the shore (off by default)##water", &g_river3FoamShore, 0.0f, 1.0f, "%.2f");
                        ImGui::SliderFloat("Streaks in fast water##water", &g_river3Streaks, 0.0f, 1.0f, "%.2f");
                        ImGui::SliderFloat("Dead water behind rocks##water", &g_river3Wake, 0.0f, 1.0f, "%.2f");
                        ImGui::SliderFloat("Bank friction##water", &g_river3Bank, 0.0f, 1.0f, "%.2f");
                        ImGui::SliderFloat("Flow speed x##water", &g_river3Speed, 0.0f, 4.0f, "%.2f");
                        ImGui::SliderInt("Solver iterations per frame##water", &g_river3Iter, 1, 32);
                        ImGui::SliderFloat("Flow smoothing (s)##water", &g_river3Smooth, 0.1f, 5.0f, "%.1f");
                        ImGui::SliderFloat("Speed limit (m/s)##water", &g_river3Cap, 0.5f, 10.0f, "%.1f");
                        ImGui::Combo("Flow follows Fox's normal map##water", &g_river3Layer, "First layer\0Second layer\0Mean of both\0");
                        ImGui::TreePop();
                    }
                }
                ImGui::TreePop();
            }

            // ---------------------------------------------------------------- sea
            if (ImGui::TreeNodeEx("Sea (Mother Base)##water", 0))
            {
                // ocean v2 (mgsvcs_ocean2.h): the GodotOceanWaves port; the previous sea's rows below only with it off
                {
                    int model = g_ocean2On ? 0 : 1;
                    if (ImGui::Combo("Sea##water", &model, "Ocean v2 (GodotOceanWaves)\0Previous sea (archived)\0"))
                    {
                        g_ocean2On = model == 0 ? 1 : 0;
                    }
                    menu_help("Ocean v2 is a port of GodotOceanWaves (MIT): steep, separate waves with whitecaps that build and fade, "
                        "light through the crests. Its finer settings are ocean2_* in mgsvcs.ini; tune them in the ocean lab "
                        "(tests\\run_ocean_lab.bat, model 'v2 with the game's shaders') and paste them there.");
                }
                if (g_ocean2On)
                {
                    if (g_o2Failed)
                    {
                        ImGui::TextColored(ImVec4(1.0f, 0.5f, 0.3f, 1.0f), "Ocean v2 did not start (see the log): the previous sea is drawn.");
                    }
                    ImGui::SliderFloat("Wave height##o2", &g_o2WaveHeight, 0.0f, 2.0f, "%.2f");
                    menu_help("Multiplies every wave layer's height, slopes and whitecaps. 0.5 with wave size 0.4 = Mother Base's calm sea "
                        "(~1.4 m); 1 with size 1 = the port's demo storm (~6-8 m). Fox's boats and swimming do not see these waves.");
                    ImGui::SliderFloat("Wave size##o2", &g_o2Size, 0.25f, 4.0f, "%.2f", ImGuiSliderFlags_Logarithmic);
                    menu_help("Scales every wave's length and height together (bigger waves also move slower): match the sea to "
                        "Mother Base's size.");
                    ImGui::SliderFloat("Tiling breakup##o2", &g_o2AntiTile, 0.0f, 1.0f, "%.2f");
                    menu_help("Hides the repeating wave tiles: each wave layer is mixed with a turned copy of itself across the sea, "
                        "with slow swells in height (wave groups). 0 = the port's exact tiles.");
                    ImGui::SliderFloat("Waves to (m)##o2", &g_o2Far, 0.0f, 20000.0f, g_o2Far > 0.0f ? "%.0f" : "150 (the port's own)",
                        ImGuiSliderFlags_Logarithmic);
                    menu_help("How far the waves reach: full height to half this distance, gone at it. The port itself flattens the sea "
                        "past 150 m and hides it in fog; Mother Base has no such fog.");
                    bool skyLit = g_o2SkyLight != 0;
                    if (ImGui::Checkbox("Sun strength follows the sky##o2", &skyLit))
                    {
                        g_o2SkyLight = skyLit ? 1 : 0;
                    }
                    menu_help("On: the sun on the water is set from the game's own sky brightness at the port's sun : sky balance "
                        "(follows the time of day, weather and exposure). Off: the game's sun colour as is (much dimmer).");
                    ImGui::SliderFloat("Sun on the water##o2", &g_o2Sun, 0.0f, 3.0f, "%.2f");
                    ImGui::SliderFloat("Sky light on the water##o2", &g_o2Sky, 0.0f, 3.0f, "%.2f");
                    ImGui::SliderFloat("Reflections##o2", &g_o2Refl, 0.0f, 3.0f, "%.2f");
                    ImGui::SliderFloat("Foam at the legs##o2", &g_o2Contact, 0.0f, 2.0f, "%.2f");
                    menu_help("The legs' foam is the waves' own: added into the same foam, the same look, thrown higher when a crest "
                        "reaches a leg. From low down the crests in front of a leg can hide it, as in reality.");
                    ImGui::SliderFloat("Sun glint##o2", &g_o2Glint, 0.0f, 4.0f, "%.2f");
                    menu_help("The sun's mirror path on the sea and the sparkle of the facets that catch it near you.");
                    bool phys = g_o2PhysLight != 0;
                    if (ImGui::Checkbox("Physical water light##o2", &phys))
                    {
                        g_o2PhysLight = phys ? 1 : 0;
                    }
                    menu_help("Sunlight scattered inside the water, traced through the real wave shapes: thin crests glow blue-green "
                        "toward the sun, troughs stay dark, shadows fall into the water. Off: the port's own shading.");
                    if (g_o2PhysLight)
                    {
                        ImGui::SliderFloat("Glow through the waves##o2", &g_o2Scatter, 0.0f, 10.0f, "%.2f");
                        menu_help("1 = the water as measured (the ocean type's scattering): the glow is subtle at Mother Base's calm "
                            "scale, as in reality. Sea of Thieves exaggerates it: try 4-8.");
                        ImGui::SliderFloat("Deep water brightness##o2", &g_o2Body, 0.0f, 6.0f, "%.2f");
                    }
                    else
                    {
                        ImGui::SliderFloat("Translucency (archived)##o2", &g_o2Transl, 0.0f, 4.0f, "%.2f");
                        ImGui::ColorEdit3("Translucency colour##o2", g_o2TranslCol, ImGuiColorEditFlags_NoInputs);
                    }
                    bool fw2 = g_o2FollowWind != 0;
                    if (ImGui::Checkbox("Waves follow the game's wind##o2", &fw2))
                    {
                        g_o2FollowWind = fw2 ? 1 : 0;
                    }
                    menu_help("The waves travel the way the game's sea wind blows (its ocean material), as the previous sea and Fox's own "
                        "sea do. Off: the port's demo directions.");
                    bool wx = g_o2Weather != 0;
                    if (ImGui::Checkbox("Weather changes the sea##o2", &wx))
                    {
                        g_o2Weather = wx ? 1 : 0;
                    }
                    menu_help("Storms blow up to 1.6 x harder plus slow gusts: bigger, steeper waves and more whitecaps; rain rings and "
                        "a duller, rougher sea in rain. Follows the game's rain (or the water's test weather in the developer tools).");
                    ImGui::Combo("View##o2", &g_o2Debug, "Final\0Normals\0Foam\0Height\0Sun shadow\0");
                }
                if (!g_ocean2On)
                {
                {
                    const char* cur = g_waterOcean < kWaterOceanCount ? kWaterOceans[g_waterOcean].name : "Custom (sliders)";
                    if (ImGui::BeginCombo("Ocean##water", cur))
                    {
                        for (int i = 0; i <= kWaterOceanCount; ++i)
                        {
                            const char* n = i < kWaterOceanCount ? kWaterOceans[i].name : "Custom (sliders)";
                            if (ImGui::Selectable(n, g_waterOcean == i))
                            {
                                g_waterOcean = i;
                                water_apply_ocean_preset(i);
                            }
                        }
                        ImGui::EndCombo();
                    }
                    menu_help("Real typical conditions per ocean: wind, fetch and swell (wave size and rhythm) and the water "
                        "type (Jerlov: how clear, how blue / green). Mother Base is off the Seychelles: Indian Ocean.");
                }
                if (ImGui::TreeNodeEx("Waves##water", 0))
                {
                    bool w3 = g_waterWaves3d != 0;
                    if (ImGui::Checkbox("3D waves (our dense surface)##water", &w3))
                    {
                        g_waterWaves3d = w3 ? 1 : 0;
                    }
                    ImGui::SliderFloat("Wave height##water", &g_waterHeight, 0.0f, 3.0f, "%.2f");
                    ImGui::SliderFloat("Choppiness##water", &g_waterChop, 0.0f, 2.0f, "%.2f");
                    ImGui::SliderFloat("Wind speed (m/s)##water", &g_waterWind, 0.5f, 25.0f, "%.1f");
                    bool fw = g_waterFollowWind != 0;
                    if (ImGui::Checkbox("Wind direction from the game##water", &fw))
                    {
                        g_waterFollowWind = fw ? 1 : 0;
                    }
                    if (!g_waterFollowWind)
                    {
                        ImGui::SliderFloat("Wind direction##water", &g_waterWindDir, -180.0f, 180.0f, "%.0f deg");
                    }
                    ImGui::SliderFloat("Fetch (km)##water", &g_waterFetch, 1.0f, 500.0f, "%.0f");
                    ImGui::SliderFloat("Directional spread##water", &g_waterSpread, 1.0f, 30.0f, "%.1f");
                    ImGui::SliderFloat("Swell height (m)##water", &g_waterSwell, 0.0f, 5.0f, "%.2f");
                    ImGui::SliderFloat("Swell period (s)##water", &g_waterSwellPeriod, 5.0f, 20.0f, "%.1f");
                    ImGui::SliderFloat("Swell direction (deg off wind)##water", &g_waterSwellDir, -180.0f, 180.0f, "%.0f");
                    ImGui::SliderFloat("Wave fade distance (m)##water", &g_waterFadeEnd, 50.0f, 3000.0f, "%.0f");
                    ImGui::SliderFloat("Fine ripples##water", &g_waterDetail, 0.0f, 2.0f, "%.2f");
                    menu_help("Wind, fetch (distance the wind blows over open water), spread and swell rebuild "
                        "the wave spectrum. Fox's boats, buoyancy and swimming do not see our waves: big waves "
                        "can clip through objects. Height 1 with wind 6-8 is calm and safe.");
                    ImGui::TreePop();
                }
                if (ImGui::TreeNodeEx("Look##water", 0))
                {
                    ImGui::SliderFloat("Brightness##water", &g_waterIntensity, 0.2f, 2.0f, "%.2f");
                    bool ssr = g_waterSsr != 0;
                    if (ImGui::Checkbox("Reflect nearby objects (SSR)##water", &ssr))
                    {
                        g_waterSsr = ssr ? 1 : 0;
                    }
                    bool skr = g_waterSkyRefl != 0;
                    if (ImGui::Checkbox("Reflect the real sky (sun glow, clouds, dusk)##water", &skr))
                    {
                        g_waterSkyRefl = skr ? 1 : 0;
                    }
                    menu_help("The sea mirrors the sky the game drew (gathered from what you have looked at; directions never seen use the "
                        "sea's own sky colours). Off: Fox's hand-tuned sky colours only.");
                    bool ro = g_waterReflOcclusion != 0;
                    if (ImGui::Checkbox("Reflections blocked by the platform (shadow map)##water", &ro))
                    {
                        g_waterReflOcclusion = ro ? 1 : 0;
                    }
                    ImGui::SliderFloat("Refraction##water", &g_waterRefraction, 0.0f, 3.0f, "%.2f");
                    ImGui::SliderFloat("Clarity (m)##water", &g_waterClarity, 0.5f, 40.0f, "%.1f");
                    ImGui::SliderFloat("Depth exaggeration##water", &g_waterDepthScale, 1.0f, 6.0f, "%.1f");
                    menu_help("Multiplies the light path below the surface: submerged things fade into the deep colour as if they went deeper. 1 = physical; about 2-3 gives Mother Base's legs the long, dark gradient they should have.");
                    bool pb = g_waterPhysBody != 0;
                    if (ImGui::Checkbox("Physical water colour (light absorbed / scattered)##water", &pb))
                    {
                        g_waterPhysBody = pb ? 1 : 0;
                    }
                    ImGui::SliderFloat("Water body brightness##water", &g_waterBodyBright, 0.2f, 5.0f, "%.2f");
                    ImGui::SliderFloat("Subsurface glow##water", &g_waterSss, 0.0f, 4.0f, "%.2f");
                    ImGui::SliderFloat("Sun specular##water", &g_waterSpec, 0.0f, 4.0f, "%.2f");
                    ImGui::SliderFloat("Glitter + aureole##water", &g_waterGlitter, 0.0f, 4.0f, "%.2f");
                    ImGui::SliderFloat("Caustics (sea)##water", &g_waterCaustics, 0.0f, 3.0f, "%.2f");
                    ImGui::TreePop();
                }
                if (ImGui::TreeNodeEx("Foam, legs and spray##water", 0))
                {
                    ImGui::SliderFloat("Foam amount##water", &g_waterFoam, 0.0f, 3.0f, "%.2f");
                    ImGui::SliderFloat("Whitecap threshold##water", &g_waterFoamBias, 0.0f, 1.2f, "%.2f");
                    ImGui::SliderFloat("Foam lifetime (s)##water", &g_waterFoamDecay, 0.1f, 10.0f, "%.1f");
                    ImGui::SliderFloat("Foam sharpness (crest lines)##water", &g_waterFoamSharp, 0.0f, 1.0f, "%.2f");
                    ImGui::SliderFloat("Foam persistence (trails)##water", &g_waterFoamPersist, 0.0f, 1.0f, "%.2f");
                    ImGui::SliderFloat("Shore / contact foam width (m)##water", &g_waterShore, 0.05f, 6.0f, "%.2f");
                    bool inter = g_waterInteract != 0;
                    if (ImGui::Checkbox("Interaction (ripples, wakes, contact foam)##water", &inter))
                    {
                        g_waterInteract = inter ? 1 : 0;
                    }
                    ImGui::SliderFloat("Waves hitting the legs (foam)##water", &g_waterImpactFoam, 0.0f, 3.0f, "%.2f");
                    ImGui::SliderFloat("Spray when waves hit##water", &g_waterSpray, 0.0f, 3.0f, "%.2f");
                    bool hs = g_waterHideFoxSplash != 0;
                    if (ImGui::Checkbox("Hide Fox's leg splashes at sea##water", &hs))
                    {
                        g_waterHideFoxSplash = hs ? 1 : 0;
                    }
                    ImGui::SliderFloat("Rust / sea growth on the legs##water", &g_waterWeathering, 0.0f, 2.0f, "%.2f");
                    ImGui::SliderFloat("Wet legs: drying speed (cm/s, none in rain)##water", &g_waterWetDry, 0.0f, 20.0f, "%.1f");
                    ImGui::TreePop();
                }
                if (ImGui::TreeNodeEx("Weather##water", 0))
                {
                    bool ww = g_waterWeather != 0;
                    if (ImGui::Checkbox("Follow the game's weather (rain, clouds, gusts)##water", &ww))
                    {
                        g_waterWeather = ww ? 1 : 0;
                    }
                    if (ww)
                    {
                        ImGui::BeginDisabled();
                    }
                    ImGui::Combo("Test weather##water", &g_waterWeatherTest, "Clear\0Overcast\0Rain\0Storm\0");
                    if (ww)
                    {
                        ImGui::EndDisabled();
                    }
                    ImGui::SliderFloat("Rain drops on water##water", &g_waterRainRipples, 0.0f, 3.0f, "%.2f");
                    ImGui::Text("Rain now: %.0f%% (game %.0f%%)", water_eff_rain() * 100.0f, g_waterRainLevel * 100.0f);
                    menu_help("Fox's ocean does not change with the weather. Ours: rain storms build up the wind (x1.6) and "
                        "the waves with it, overcast skies a little more, slow gusts; rain drops ring the sea.");
                    ImGui::TreePop();
                }
                }   // previous sea (archived)
                menu_help("Shadows on the sea and on the rivers use the Sun shadows setting (Soft / Fox), so a shadow edge is the same "
                    "on the water as on the bank or the strut beside it.");
                ImGui::TreePop();
            }

            // ---------------------------------------------------------------- caustics
            if (ImGui::TreeNodeEx("Caustics##water", 0))
            {
                bool cl = g_waterCausticLight != 0;
                if (ImGui::Checkbox("Caustics on everything near water##water", &cl))
                {
                    g_waterCausticLight = cl ? 1 : 0;
                }
                ImGui::SliderFloat("Under water (riverbed, sea floor)##water", &g_waterCausticUnder, 0.0f, 3.0f, "%.2f");
                ImGui::SliderFloat("Reflected (bridges, rocks, hulls)##water", &g_waterCausticReflect, 0.0f, 3.0f, "%.2f");
                menu_help("Light focused by the moving water surface: refracted sun on what is under the water, and sun "
                    "reflected by the waves onto what is above and beside it. 1 = physical; under water 0.5 by default since our "
                    "river look shows the bed clearly. Needs GI and contact shadows on (the lighting combine).");
                bool rs = g_waterCaRiverSync != 0, rw = g_waterCaRiverWaves != 0, ls = g_waterCaReflSync != 0;
                if (ImGui::Checkbox("Move with the river's ripples##water", &rs))
                {
                    g_waterCaRiverSync = rs ? 1 : 0;
                }
                if (ImGui::Checkbox("React to waves, wakes and wading##water", &rw))
                {
                    g_waterCaRiverWaves = rw ? 1 : 0;
                }
                if (ImGui::Checkbox("Reflected caustics follow our lighting##water", &ls))
                {
                    g_waterCaReflSync = ls ? 1 : 0;
                }
                menu_help("The light net on the bed carried by the river's current and its waves and rings; the reflected light with "
                    "the ground's shadow filter and the atmosphere's sun colour, fading under a cloudy sky.");
                ImGui::TreePop();
            }

            // ---------------------------------------------------------------- under water (photo mode)
            {
                bool uw = g_waterUnderwater != 0;
                if (ImGui::Checkbox("Under water view (photo mode)##water", &uw))
                {
                    g_waterUnderwater = uw ? 1 : 0;
                }
                menu_help("Snake can't dive, but the photo camera can go below a river's surface or the sea. With this on, the camera "
                    "under water sees the water's colour close in with distance (each map's water), and looking up the bright circle "
                    "of the world above (Snell's window) with the surface mirroring the water around it. Photo mode only (new, off).");
            }

            // ---------------------------------------------------------------- debug views
            if (ImGui::TreeNodeEx("Debug views##water", 0))
            {
                ImGui::Combo("View##water", &g_waterDebug, "Final\0Normals\0Foam\0Reflection (red = SSR hit)\0Water transmittance\0Slope variance (ocean)\0River simulation (R foam, G speed, B active)\0Ripple field foam (river)\0Sun shadow (ocean)\0Reflection: R sky visible, G SSR hit (ocean)\0Reflection chain: R SSR, G voxel, B real sky (sea + rivers)\0");
                ImGui::Combo("River solution##water", &g_river3Debug,
                    "Normal (foam and streaks)\0Depth\0Flow speed and direction (solved)\0Froude number (rapids)\0Cell kinds (water, obstacle, bank)\0Bernoulli surface\0Fox's own measured flow\0Foam amount\0");
                menu_help("The hidden maps painted over the water to check them. River solution 2 = flow speed (shows the eddies of "
                    "the swirling flow).");
                ImGui::TreePop();
            }

            // ---------------------------------------------------------------- archived (hidden unless asked for)
            // Menu cleanup 2026-10-24 (human: "a lot of older stuff that we no longer need there, it only complicates things"): what was
            // superseded or switched off after testing is drawn only while this tick is on (off at every launch). Code and INI keys stay
            // (feedback "keep old work").
            static bool s_waterShowArchived = false;
            ImGui::Separator();
            ImGui::Checkbox("Show archived water settings##water", &s_waterShowArchived);
            menu_help("Older water experiments and rows that no longer apply (the v1 / v2 rivers, standing waves, river spray, the "
                "ray-traced water rays, Fox's-look extras). Kept so they can be compared; hidden so they do not crowd the menu.");
            if (s_waterShowArchived)
            {
                ImGui::TextWrapped("Superseded or switched off after testing. Kept so they can be compared; leave them off.");
                ImGui::SeparatorText("Moved here 2026-10-24 (menu cleanup)");
                if (!g_river3Look)
                {
                    bool rl = g_river3RegionLook != 0;
                    if (ImGui::Checkbox("Region look: each map's own water (Fox's look)##water", &rl))
                    {
                        g_river3RegionLook = rl ? 1 : 0;
                    }
                    menu_help("The bed seen through the water's depth with each map's water, on Fox's look (our look always "
                        "does this).");
                    bool rc = g_river3Chain != 0;
                    if (ImGui::Checkbox("Reflection chain: the real sky, blocked rays (Fox's look)##water", &rc))
                    {
                        g_river3Chain = rc ? 1 : 0;
                    }
                    menu_help("Fox's look reflecting through the chain shared with the sea (screen, voxel world, real sky); "
                        "our look always does. The first time: ~2 s pause (two shaders compile).");
                    bool rr = g_river3Rays != 0;
                    if (ImGui::Checkbox("Ray-traced reflections (Fox's look)##water", &rr))
                    {
                        g_river3Rays = rr ? 1 : 0;
                    }
                    menu_help("Fox's look with the lighting add-on's reflection rays where the screen has nothing (banks off "
                        "screen, behind the camera); the rest as approved. Needs Light > Reflections: RAY TRACED. The reflection "
                        "chain and our look read the rays already. The first time: ~2 s pause (two shaders compile).");
                }
                if (g_river3Chain && !g_river3Look)
                {
                    ImGui::SliderFloat("Real sky in the reflection##water", &g_river3RealSky, 0.0f, 1.0f, "%.2f");
                    bool ro = g_river3ReflOcclusion != 0;
                    if (ImGui::Checkbox("Blocked rays mirror the underside##water", &ro))
                    {
                        g_river3ReflOcclusion = ro ? 1 : 0;
                    }
                }
                ImGui::SliderFloat("Spray at rocks and legs##water", &g_river3Spray, 0.0f, 3.0f, "%.2f");
                bool sfl = g_river3SprayFoxLook != 0;
                if (ImGui::Checkbox("Spray drawn with Fox's own liquid look##water", &sfl))
                {
                    g_river3SprayFoxLook = sfl ? 1 : 0;
                }
                bool hfs = g_river3HideFoxSpray != 0;
                if (ImGui::Checkbox("Hide Fox's spray (painted at a few rocks; also its waterfall mist)##water", &hfs))
                {
                    g_river3HideFoxSpray = hfs ? 1 : 0;
                }
                ImGui::SliderFloat("Vertex displacement (experimental)##water", &g_river3Disp, 0.0f, 3.0f, "%.2f");
                ImGui::TextWrapped("Ray-traced lighting was archived on 2026-10-23 (ADR-0060): the row below does nothing until it comes back.");
                {
                    bool rr = g_waterRtRefl != 0;
                    if (ImGui::Checkbox("The water takes part in RT stage R1 (ray-traced reflections)##water", &rr))
                    {
                        g_waterRtRefl = rr ? 1 : 0;
                    }
                    menu_help("The sea and the rivers send their own reflection rays through the ray pass: what the screen cannot show - "
                        "the far bank behind the camera, a cliff off screen, the open sky - comes from the rays, after the screen-space "
                        "reflection. On by itself whenever Lighting > RT STAGE R1 'Ray-traced reflections' is on (it needs Global "
                        "illumination: RAY TRACED); untick to keep the water on screen space only. Limits: what is reflected shows its "
                        "diffuse light only (no highlights in it), surfaces never seen give no answer (the old reflection stays there), "
                        "the answer is about 2 frames old.");
                    ImGui::Text("Water rays: %s", water_rt_on() ? (g_rtLive ? "on (with R1)" : "waiting (needs Global illumination: RAY "
                        "TRACED)") : (g_waterRtRefl ? "off (R1 is off)" : "off (unticked)"));
                }
                ImGui::SeparatorText("River layers you preferred without");
                ImGui::SliderFloat("Standing waves at rocks##water", &g_river3Standing, 0.0f, 6.0f, "%.2f");
                ImGui::SliderFloat("Ripples stretched along fast water##water", &g_river3FlowStretch, 0.0f, 3.0f, "%.2f");
                ImGui::SliderFloat("Ripple cycle varies by place##water", &g_river3FlowPhase, 0.0f, 1.0f, "%.2f");
                {
                    bool lb = g_waterCaReflBoost != 0;
                    if (ImGui::Checkbox("Old 3 x boost of the reflected caustic net##water", &lb))
                    {
                        g_waterCaReflBoost = lb ? 1 : 0;
                    }
                }
                ImGui::SeparatorText("Old river experiments (superseded by river v3)");
                bool rv = g_waterRiver != 0;
                if (ImGui::Checkbox("v1: our river shading instead of Fox's##water", &rv))
                {
                    g_waterRiver = rv ? 1 : 0;
                }
                ImGui::SliderFloat("v1 flow detail##water", &g_waterRiverFlow, 0.0f, 3.0f, "%.2f");
                ImGui::SliderFloat("v1 white water##water", &g_waterRiverFoam, 0.0f, 3.0f, "%.2f");
                ImGui::SliderFloat("v1 river clarity##water", &g_waterRiverClarity, 0.2f, 4.0f, "%.2f");
                ImGui::SliderFloat("Ripples (older river field)##water", &g_waterRipple, 0.0f, 3.0f, "%.2f");
                bool r3 = g_waterRiver3d != 0;
                if (ImGui::Checkbox("v2: 3D river surface (tessellated waves)##water", &r3))
                {
                    g_waterRiver3d = r3 ? 1 : 0;
                }
                if (g_waterRiver3d)
                {
                    ImGui::SliderFloat("v2 wave height (m)##water", &g_waterRiverWaveAmp, 0.0f, 0.6f, "%.2f");
                    ImGui::SliderFloat("v2 wave size##water", &g_waterRiverWaveScale, 0.25f, 4.0f, "%.2f");
                    ImGui::SliderFloat("v2 wave speed (m/s)##water", &g_waterRiverFlowSpeed, 0.0f, 4.0f, "%.2f");
                    ImGui::SliderFloat("v2 mesh detail (px per triangle)##water", &g_waterRiverTessPx, 4.0f, 40.0f, "%.0f");
                    bool ri = g_waterRiverInteract != 0;
                    if (ImGui::Checkbox("v2 river reacts (wakes, waves at rocks)##water", &ri))
                    {
                        g_waterRiverInteract = ri ? 1 : 0;
                    }
                    if (g_waterRiverInteract)
                    {
                        ImGui::SliderFloat("v2 wake / ripple height##water", &g_waterRiverInteractHeight, 0.0f, 3.0f, "%.2f");
                    }
                    ImGui::Combo("v2 debug view##water", &g_waterRiver3dDebug,
                        "Off\0Red tint, big waves everywhere\0Gates (green = waves on, blue = faded)\0Flow map (green = found, red = missing)\0");
                }
                bool sim = g_waterSwe != 0;
                if (ImGui::Checkbox("v1b: river simulation (flow around rocks)##water", &sim))
                {
                    g_waterSwe = sim ? 1 : 0;
                }
                if (g_waterSwe)
                {
                    ImGui::SliderFloat("v1b flowing ripples##water", &g_waterSweFlowMap, 0.0f, 2.0f, "%.2f");
                    ImGui::SliderFloat("v1b standing waves##water", &g_waterSweWaves, 0.0f, 3.0f, "%.2f");
                    ImGui::SliderFloat("v1b simulated white water##water", &g_waterSweFoam, 0.0f, 3.0f, "%.2f");
                }
            }
        }
        else
        {
            menu_off_note("[water] enable = 1");
        }
    }

    ImGui::SeparatorText("IMAGE");

    if (ImGui::CollapsingHeader("Tonemap"))
    {
        menu_reset_button("tonemap");
        menu_about("Turns the HDR lighting into screen colours, with an optional Gran Turismo curve and hue fix. Fox only switches the curve back to Fox's; GI, shafts and water caustics keep working. F11 = same switch.",
            "Brighter highlights that keep their colour and deeper blacks.");
        if (g_toneProbe)
        {
            int mode = g_toneLive;
            ImGui::RadioButton("Ours##tone", &mode, 1);
            ImGui::SameLine();
            ImGui::RadioButton("Fox##tone", &mode, 0);
            ImGui::SameLine();
            ImGui::RadioButton("Debug view##tone", &mode, 2);
            g_toneLive = mode;
            ImGui::SliderFloat("Hue preservation##tone", &g_toneHue, 0.0f, 1.0f, "%.2f");
            menu_restart_tag();
            ImGui::Combo("Curve##tone", &g_toneCurve, "Fox (original)\0Gran Turismo (Uchimura)\0");
            if (g_toneCurve == 1)
            {
                ImGui::SliderFloat("Max brightness##gt", &g_gtMax, 0.5f, 2.0f, "%.2f");
                ImGui::SliderFloat("Contrast##gt", &g_gtContrast, 0.5f, 2.0f, "%.2f");
                ImGui::SliderFloat("Linear start##gt", &g_gtLinStart, 0.05f, 0.6f, "%.2f");
                ImGui::SliderFloat("Linear length##gt", &g_gtLinLength, 0.0f, 0.9f, "%.2f");
                ImGui::SliderFloat("Black tightness##gt", &g_gtBlack, 1.0f, 3.0f, "%.2f");
                ImGui::SliderFloat("Pedestal##gt", &g_gtPedestal, 0.0f, 0.1f, "%.3f");
                if (ImGui::Button("Reset GT defaults##gt"))
                {
                    g_gtMax = 1.0f;
                    g_gtContrast = 1.0f;
                    g_gtLinStart = 0.22f;
                    g_gtLinLength = 0.4f;
                    g_gtBlack = 1.33f;
                    g_gtPedestal = 0.0f;
                }
                menu_help("Gran Turismo's published curve (Uchimura, CEDEC 2017): a toe that deepens blacks, "
                    "a straight middle, a soft shoulder. Fox's colour grade was made on Fox's curve, so "
                    "compare both. Sky is drawn later by Fox and is not affected yet (Phase 6.2).");
            }
        }
        else
        {
            menu_off_note("[tonemap] probe = 1");
        }
    }

    if (ImGui::CollapsingHeader("Eye adaptation (slower, darker interiors)"))
    {
        menu_about("Fox brightens dark places at once (auto exposure), so interiors and night never look dark. This keeps a slow average of Fox's exposure, like your eyes' long-term adaptation, and darkens the image by how far the exposure jumped above it. Stay in the dark and your eyes slowly adapt.",
            "Dark rooms, caves and shade read as dark when you enter them; light shafts and lamps stand out. Fox's own exposure meter is left untouched, so it does not fight back.");
        bool expOn = g_expEnable != 0;
        if (ImGui::Checkbox("On##exp", &expOn))
        {
            g_expEnable = expOn ? 1 : 0;
        }
        bool expFixed = g_expFixed != 0;
        if (ImGui::Checkbox("Fixed exposure (Eye adaptation OFF)##exp", &expFixed))
        {
            g_expFixed = expFixed ? 1 : 0;
        }
        ImGui::SliderFloat("Fixed exposure (EV)##exp", &g_expFixedEv, -4.0f, 8.0f, "%+.1f");
        ImGui::SliderFloat("Strength##exp", &g_expStrength, 0.0f, 1.0f, "%.2f");
        ImGui::SliderFloat("Adaptation time (s)##exp", &g_expSeconds, 1.0f, 600.0f, "%.0f");
        ImGui::SliderFloat("Darkest factor##exp", &g_expMinK, 0.02f, 1.0f, "%.2f");
        ImGui::SliderFloat("Night darkness##exp", &g_expNight, 0.0f, 1.0f, "%.2f");
        ImGui::SliderFloat("Night allowance (x daytime)##exp", &g_expNightAllow, 1.0f, 50.0f, "%.1f");
        ImGui::Text("Fox exposure %.3f (daytime %.3f), darkening x%.2f", g_expFox, g_expDay, g_expK > 0.0f ? g_expK : 1.0f);
        menu_help("Strength 0 = Fox's behaviour, 1 = no instant adaptation at all. Adaptation time = how long the eyes take to settle. Darkest factor = the most it may darken (0.15 = down to 15 %). Night darkness: Fox lifts night to almost day brightness; this darkens once its exposure goes past the allowance (x the daytime exposure, learned as the lowest seen this session, or [exposure] day_exposure).");
    }

    if (ImGui::CollapsingHeader("Colour grade"))
    {
        menu_reset_button("grade");
        menu_about("Fox's colour-grading LUT plus extra contrast and saturation (1.0 / 1.0 = vanilla). F10 = same switch.",
            "A look adjustment on top of Fox's grade.");
        if (grade_armed())
        {
            menu_live_toggle("On (off = Fox)##grade", &g_gradeLive);
            ImGui::SliderFloat("Contrast##grade", &g_gradeContrast, 0.5f, 1.5f, "%.2f");
            menu_restart_tag();
            ImGui::SliderFloat("Saturation##grade", &g_gradeSaturation, 0.0f, 2.0f, "%.2f");
            menu_restart_tag();
        }
        else
        {
            menu_off_note("[grade] probe = 1");
        }
    }

    if (ImGui::CollapsingHeader("Anti-aliasing"))
    {
        menu_about("SMAA replaces Fox's FXAA (needs Post Processing High or above in the game). F5 = same switch.",
            "Cleaner edges with less blur.");
        if (g_smaaEnable)
        {
            menu_live_toggle("SMAA (off = Fox FXAA)##smaa", &g_smaaLive);
        }
        else
        {
            menu_off_note("[smaa] enable = 1");
        }
        if (g_dlaaEnable)
        {
            menu_live_toggle("DLAA (NVIDIA RTX)##dlaa", &g_dlaaLive);
        }
        else
        {
            ImGui::TextDisabled("DLAA: paused (ADR-0024).");
        }
    }

    if (ImGui::CollapsingHeader("Bloom"))
    {
        menu_help("Glow around bright lights. Our version is shelved (ADR-0021); Fox's bloom is used.");
        if (bloom_armed())
        {
            menu_live_toggle("Ours (off = Fox)##bloom", &g_bloomLive);
        }
    }

    ImGui::SeparatorText("TOOLS");

    if (ImGui::CollapsingHeader("Photo mode"))
    {
        photo_menu_section();
    }

    if (ImGui::CollapsingHeader("Performance (GPU time per pass)"))
    {
        bool on = g_profOn != 0;
        if (ImGui::Checkbox("Measure##prof", &on))
        {
            g_profOn = on ? 1 : 0;
        }
        menu_help("Times our own passes on the GPU (milliseconds per frame, smoothed). Turn an effect off and "
            "watch its line go to zero. Fox's own passes are not in this list; at 60 FPS the "
            "whole frame has 16.7 ms. Water lines appear while water is in view (river lines at a river, ocean lines at sea).");
        if (on)
        {
            float total = 0.0f;
            for (int i = 0; i < PROF_COUNT; ++i)
            {
                int fresh = g_profLastSample[i] != 0 && GetTickCount() - g_profLastSample[i] < 1500;
                float ms = fresh ? g_profMs[i] : 0.0f;
                total += ms;
                ImGui::Text("%-38s %6.2f ms", kProfNames[i], (double)ms);
            }
            for (int i = 0; i < R3_PROF_SLOTS - 1; ++i)
            {
                // the water's own timestamps (mgsvcs_river.h): per sample, i.e. per frame for the compute / copy / grid slots,
                // per draw for the river surface and flow-map slots
                int fresh = g_r3ProfLast[i] != 0 && GetTickCount() - g_r3ProfLast[i] < 1500;
                float ms = fresh ? g_r3ProfMs[i] : 0.0f;
                total += ms;
                ImGui::Text("%-38s %6.2f ms", kWaterProfNames[i], (double)ms);
            }
            ImGui::Separator();
            ImGui::Text("%-38s %6.2f ms", "Sum of the above", (double)total);
            {
                // ADR-0064 P4-1: everything the GPU did between two presents (ours and the game's): compare a layer on vs off
                const int fresh = g_pgFrameLast != 0 && GetTickCount() - g_pgFrameLast < 1500;
                ImGui::Text("%-38s %6.2f ms", "Whole frame on the GPU (all of it)", fresh ? (double)g_pgFrameMs : 0.0);
            }
        }
    }

    if (ImGui::CollapsingHeader("Interface"))
    {
        bool hud = g_statusHud != 0;
        if (ImGui::Checkbox("Corner status text (AO / BLOOM / GRADE)", &hud))
        {
            g_statusHud = hud ? 1 : 0;
        }
    }

    ImGui::SeparatorText("SIDE PROJECTS");

    if (ImGui::CollapsingHeader("Footprints and tracks"))
    {
        ground_menu_section();   // ADR-0043
        grass_menu_section();    // ADR-0065 grass (archived 2026-10-25)
    }

    if (ImGui::CollapsingHeader("Motorcycle (side project)"))
    {
        bike_menu_section();
    }

    ImGui::SeparatorText("ARCHIVED (off by default, kept for reference)");
    // ADR-0060 (2026-10-23): every hardware ray-traced feature archived (human: "I meant every ray tracing feature, let's
    // archive it for now"): ADR-0042's RT stage (sky light + bounce, RTGI v2 / v3, R2a far sun shadows, R1 reflections), the
    // ray parts of ADR-0056 (S1, the far-ray fixes) and ADR-0058. Off by default; the Light page's Global illumination no longer
    // offers RAY TRACED. The switches below were moved here unchanged from NOW TESTING and LIGHTING V1.
    if (ImGui::CollapsingHeader("Ray-traced lighting (archived 2026-10-23): GI, far sun shadows, reflections"))
    {
        bool rtArch = g_rtLive && g_rtLight;
        if (ImGui::Checkbox("Ray-traced lighting on (what Global illumination: RAY TRACED was)##rtarch", &rtArch))
        {
            if (rtArch)
            {
                // the old RAY TRACED choice (mgsvcs_ui.h before 2026-10-23): sky light + bounce from the rays, persistent world
                g_giLive = gi_armed() ? 1 : 0;
                g_rtLive = 1;
                g_rtLight = 1;
                g_rtBounce = 1;
                g_rtWorld = 1;
                g_rtDenoise = 1;
            }
            else
            {
                g_rtLight = 0;
                g_rtLive = 0;
            }
        }
        menu_help("ARCHIVED 2026-10-23 (human, after the first RTGI v3 test: the ray-traced light \"not working correctly yet, "
            "still lots of issues\"; then \"every ray tracing feature, let's archive it for now\"). Off at every start, and no "
            "longer in the Light page. On: the D3D12 ray pass lights the shade again (sky light + bounce) and every switch below "
            "works as it did on 2026-10-23; the Light page then shows Global illumination SCREEN-SPACE (its contact band stays "
            "under the rays). The raw ray test and its views: Lighting model.");
        ImGui::TextWrapped("Ray tracing: %s", g_rtStatus);
        ImGui::SeparatorText("Far sun shadows from the rays (were in NOW TESTING)");
        bool s1c = g_rtSunCache != 0;
        if (ImGui::Checkbox("Far shadows from a cached world map (ADR-0056 S1)##s1c", &s1c))
        {
            g_rtSunCache = s1c ? 1 : 0;
        }
        menu_help("NOW TESTING 2026-10-22 (human: far shadows \"still flicker\", \"a ray tracing issue overall\"). The far sun "
            "rays answered per screen pixel and re-traced every frame, so their samples slid over the land whenever the view "
            "moved, zoomed or aimed. On: the far shadows of trees, props and buildings come from a map kept in the world "
            "(seen from the sun: 0.5 m detail within ~500 m, 2 m within ~2 km), each spot traced once and refreshed in the "
            "background: the same shadows from any view. Shadows appear at once and fade out only after two refreshes found "
            "nothing. Rebuilt for a new sun direction in about a second (the time slider). Needs Global illumination RAY "
            "TRACED. Off: the per-pixel far rays as before. OFF BY DEFAULT since 2026-10-22 (human: \"make it stable now\"): "
            "re-traced from each frame's draws whenever the sun moved (every 10-15 s), it still popped; it comes back on top of "
            "the persistent ray world (ADR-0056 W1).");
        ImGui::TextDisabled("Cached far sun map: %s, %ld passes, %ld light directions, %ld window steps", !g_rtSunCacheOk ?
            (g_rtSunCache ? "not running (GI RAY TRACED? see the log)" : "off") : (!g_rtSunCache ? "off" : (g_s1Live ?
            "in use" : "building (or the light just moved)")), (long)g_s1Runs, (long)g_s1Gens, (long)g_s1Moves);
        bool fsk = g_rtSunFarSkinned != 0;
        if (ImGui::Checkbox("Far sun shadows from trees and props (bone-weighted meshes)##fsk", &fsk))
        {
            g_rtSunFarSkinned = fsk ? 1 : 0;
        }
        menu_help("NOW TESTING 2026-10-21 (human: \"it should have more distant shadows\"). The far sun rays (R2a, past ~50 m) "
            "skipped every mesh with bone weights as if it were a moving character, to avoid shadows trailing behind people. "
            "Fox draws its trees and many props that way (wind sway, shared vertex format): 69 % of the triangles the rays "
            "saw, so in game no far tree ever cast a shadow (0 % of far pixels shaded; offline on the same frame 37 % / 19 % / "
            "11 % at 50-100 / 100-200 / 200-400 m). On: those meshes cast far sun shadows, their two-sided cards (leaves) "
            "letting the leaf share below through. Off: as before.");
        bool flf = g_rtSunFarLeafFixed != 0;
        if (ImGui::Checkbox("Far leaf shadows hold still (each leaf's choice fixed)##flf", &flf))
        {
            g_rtSunFarLeafFixed = flf ? 1 : 0;
        }
        menu_help("NOW TESTING 2026-10-21 (human: \"I aim down the sights, and the shadows flicker right away\"). Leaf cards let "
            "a share of the far sun rays through. Which ones did was decided by each triangle's place in this frame's list and by "
            "the ray, so whenever the game drew a different set (aiming, turning) or the sampled points moved, every leaf threw "
            "new dice: offline, draw order alone changed 4-5 % of the pixels past 200 m by more than a quarter. On: each leaf "
            "card blocks the sun or not by where it is in the world (the leaf share of them, 25 cm cells), the same every frame: "
            "dappled, and still. Off: as before.");
        bool lfx = g_rtLeafFixed != 0;
        if (ImGui::Checkbox("Leaves hold still for the GI and sky rays too##lfx", &lfx))
        {
            g_rtLeafFixed = lfx ? 1 : 0;
        }
        menu_help("NOW TESTING 2026-10-22 (ADR-0056 G1; human: the global illumination flickers too while moving). The same rule "
            "as the far leaf shadows above, for the rays of the global illumination, the sky light and the lamps: each leaf card "
            "blocks them or not by where it is in the world, the same card for the sun and the sky, instead of dice keyed by its "
            "place in this frame's list (which re-rolled every leaf in view whenever the game drew a different set while the "
            "camera moved). Off: as before.");
        bool fst = g_rtSunFarSteady != 0;
        if (ImGui::Checkbox("Steady far shadows (kept over a few frames)##fst", &fst))
        {
            g_rtSunFarSteady = fst ? 1 : 0;
        }
        ImGui::SliderFloat("Share of each new frame##fst", &g_rtSunFarSteadyNew, 0.05f, 1.0f, "%.2f");
        menu_help("NOW TESTING 2026-10-21 (human: far terrain shadows \"flicker\" as the camera moves or zooms). The far sun rays "
            "start fresh every frame at half resolution; seen from afar one ray pixel covers metres of ground, so while the view "
            "moves a shadow edge flips between shade and sun. On: each far point keeps its sun visibility from the frames before "
            "(found where it was on screen then and checked to be the same surface point) and takes this share of each new "
            "frame (0.25: about four frames). A point seen for the first time, or the sun moving more than half a degree, starts "
            "afresh, so still land never smears; far shadows of moving things lag those few frames. 1 = per frame, as before.");
        ImGui::TextDisabled("Steady far shadows: %s, %ld passes", !g_rtSunHistOk ? "not available (ray tracing off, or see the log)" :
            "ready", (long)g_rtSunHistRuns);
        bool tsh = g_rtTerrainShadows != 0;
        if (ImGui::Checkbox("Far sun shadows from terrain off screen (ridges behind the camera)##terr", &tsh))
        {
            g_rtTerrainShadows = tsh ? 1 : 0;
        }
        bool trf = g_rtTerrainRefl != 0;
        if (ImGui::Checkbox("Reflections see off screen (terrain behind the camera, unseen surfaces lit)##terr", &trf))
        {
            g_rtTerrainRefl = trf ? 1 : 0;
        }
        menu_help("NOW TESTING 2026-10-21 (human: \"far sun shadows, part 2 and reflections that see off-screen\"). The rays "
            "saw only what this frame draws: a ridge behind the camera never shaded the valley ahead, and a reflection that "
            "left the screen fell back to the game's sky. On: the game's own terrain is baked around the camera (8 km, 16 m) "
            "for the rays; far sun rays (R2a, from 48 m) also test it, and reflection rays find it; surfaces no pixel shows "
            "are lit by the sun and sky as RTGI v2 lights them. Needs Global illumination RAY TRACED and the water on.");
        ImGui::TextDisabled("Terrain: %s", !g_rtTerrOk ? "not ready (ray tracing off, or see the log)" :
            (g_rtTerrBaked ? "baked around the camera" : "waiting for the game's terrain (water on?)"));
        ImGui::SeparatorText("Leaf share of the far sun rays (was in LIGHTING V1)");
        ImGui::SliderFloat("Leaves stop this share of the far sun rays (R2a; 1 = solid)##cgl", &g_rtSunFarLeaf, 0.0f, 1.0f, "%.2f");
        menu_help("NOW TESTING 2026-10-21 (freeze card: cloudy 17:49, trees 50-200 m away near black). Past ~50 m the sun is "
            "traced (R2a) and leaf cards were solid, so a canopy shaded itself: on the pixels leaves decide, the path-traced truth "
            "(cards at their real opacity) is 23-41 % sunlit (30 % on average, four snapshots), solid cards gave 2-4 %, 0.5 gives "
            "29-34 % (30 %). Below 1 the rays are also steady (fixed per surface point, so a still view does not shimmer). "
            "1 = solid, as before.");
        ImGui::SeparatorText("RT STAGE: RTGI v2 (screen probes + light memory v2 + contact rays)");
        bool v2 = g_rtgi2 != 0;
        if (ImGui::Checkbox("RTGI v2: the ray-traced GI from screen probes##rtgi2", &v2))
        {
            g_rtgi2 = v2 ? 1 : 0;
        }
        menu_help("Replaces the RTGI v1 gather (8 rays per pixel, then a blur: blotches, grey bounce) with three parts: probes every "
            "16 screen pixels, 256 rays each, sharing with their neighbours on the same surface (clean light, no blotches); a "
            "light memory that keeps each surface's own colour and direct light and relights itself every few frames, so light "
            "bouncing between walls carries their colour (the warm bounce of a wooden room, from our light, not the game's flat "
            "ambient); short contact rays per pixel for corners and things standing on surfaces. Scored offline against a "
            "path-traced truth on three snapshots: the shed 45 -> 96 % of the light within 25 %, the truth's colour; outdoors "
            "unchanged. Needs Global illumination: RAY TRACED. Off = the RTGI v1 gather (ARCHIVED).");
        bool v2n = g_rtgi2Near != 0;
        ImGui::SliderFloat("Leaves stop this share of RTGI v2's rays##rtgi2", &g_rtgi2Leaf, 0.0f, 1.0f, "%.2f");
        menu_help("NOW TESTING 2026-10-21. 1 = leaf and grass cards block every ray (solid canopies: dark under trees). The path-traced truth lets 20-60 % through by the cards' own opacity; 0.6 placed 90 % of the light right among trees at dusk (64 % at 1). Costs ~1-2 ms (cards need the slower ray kind).");
        bool v2l = g_rtgi2Lamps != 0;
        if (ImGui::Checkbox("Lamps light the surfaces the camera does not see (light memory)##rtgi2", &v2l))
        {
            g_rtgi2Lamps = v2l ? 1 : 0;
        }
        menu_help("NOW TESTING 2026-10-20 (night). The light memory knew the lamps' light only from the pixels on screen; a surface out of view (a crate's back, the inside of a fire barrel, a tent's underside) had the sun only, so at night lamps brought no bounce from there. On: the 4 lamps lighting such a surface most, a shadow ray each. Needs the lamp memory (it is filled with the ray-traced lamp shadows on).");
        bool v2t = g_rtgi2Strict != 0;
        if (ImGui::Checkbox("Strict hits: a ray takes a visible pixel's light only on the same surface##rtgi2", &v2t))
        {
            g_rtgi2Strict = v2t ? 1 : 0;
        }
        menu_help("NOW TESTING 2026-10-20 (night, fire and lamp snapshot). A ray landing on a surface the frame shows reads that pixel's light; the match allowed 5 cm + 2 % of the distance and any facing, so a hidden face next to a lit one (the outside of a fire barrel by its rim, the back of a crate) took the lit face's light: orange glows and smudges. On: 2 cm + 1 % and the same facing; otherwise the light memory answers. Off: the loose match (before 2026-10-20).");
        bool v2s = g_rtgi2Steady != 0;
        if (ImGui::Checkbox("Steady rays: the same ray pattern every frame (no flicker)##rtgi2", &v2s))
        {
            g_rtgi2Steady = v2s ? 1 : 0;
        }
        menu_help("NOW TESTING 2026-10-20 (light flickering, dark scenes). On: the probes, contact rays and leaf decisions use one fixed ray pattern, so a still view gets the same light every frame (any noise stays put instead of flickering), and the light memory averages its last ~12 relights instead of ~4 (a lamp switched on settles in about half a second). Off: new random rays every frame (before 2026-10-20). No history on screen either way.");
        if (ImGui::Checkbox("Contact rays (corners, things on surfaces)##rtgi2", &v2n))
        {
            g_rtgi2Near = v2n ? 1 : 0;
        }
        ImGui::SliderInt("Probe rays (x 64)##rtgi2", &g_rtgi2ProbeRays, 1, 8);
        ImGui::SliderInt("Contact rays per pixel##rtgi2", &g_rtgi2NearRays, 1, 8);
        ImGui::SliderFloat("Contact radius (probe tiles)##rtgi2", &g_rtgi2NearRadius, 2.0f, 30.0f, "%.0f");
        ImGui::SliderInt("Light memory: rays per cell##rtgi2", &g_rtgi2CellRays, 1, 16);
        ImGui::SliderInt("Light memory: relight every N frames##rtgi2", &g_rtgi2CellEvery, 1, 8);
        menu_help("Probe rays: 4 (256) scored clean; fewer shows blotches. Contact radius: 10 tiles is about 25 cm at 2 m, growing "
            "with distance. Light memory: each used cell is relit every N frames with this many rays; a change of light (a lamp "
            "switched on) reaches the bounce over a few relights.");
        ImGui::TextWrapped("RTGI v2: %s", GetTickCount() - g_rtgi2Tick < 500 ? g_rtgi2Status :
            GetTickCount() - g_rtgi3Tick < 500 ? "paused: RTGI v3 runs in its place (NOW TESTING)" : (!g_rtgi2Ok && strcmp(g_rtgi2Status, "not started") != 0 ? g_rtgi2Status : (g_rtgi2 ? "waiting (needs Global illumination: RAY TRACED, and a ray result)" :
            "off (the RTGI v1 gather)")));
        // RTGI v3 (ADR-0058 V3-2): PAUSED 2026-10-23 (human: "not working correctly yet, still lots of issues, light not
        // behaving properly. Let's pause"), off by default; moved here from NOW TESTING
        ImGui::SeparatorText("RTGI v3 (paused 2026-10-23, then archived with the rest)");
        bool v3 = g_rtgi3 != 0;
        if (ImGui::Checkbox("RTGI v3: surface probes fixed in the world, in place of RTGI v2 (round 3, Balanced)##rtgi3", &v3))
        {
            g_rtgi3 = v3 ? 1 : 0;
        }
        menu_help("PAUSED 2026-10-23 after the first in-game A/B (light not behaving properly; the log showed 19-28 ms, full "
            "probe tables and a fifth of the screen on the coarse moving-object path). OFF BY DEFAULT. RTGI v2 puts its probes on "
            "a grid fixed to the screen and starts them from zero every frame, so its light swims when the view moves. v3 keeps "
            "its probes on the surfaces in the world: each gathers its light 16 rays at a time and keeps it, so a turn, a step or "
            "DLAA's jitter reads the same probes. Where none is ready yet (a surface just come into view) a light volume round "
            "the camera answers; corners get a contact pass. Offline against a path-traced truth on six snapshots: as accurate "
            "as v2 or better everywhere (the night fire scene 83 against 70 % of the light within 25 %), 10-100x steadier "
            "standing and walking, and cheaper (6.8-10 ms against 8-22 ms on this laptop). Not yet tested in game. The first "
            "switch-on makes its buffers (~300 MB of video memory, one short hitch). Needs Global illumination: RAY TRACED and "
            "RTGI v2's inputs; v2 itself pauses while v3 runs. Off = RTGI v2, as before.");
        bool v3o = g_rtgi3Objects != 0;
        if (ImGui::Checkbox("RTGI v3: moving characters take the light volume, not probes fixed in the world##rtgi3o", &v3o))
        {
            g_rtgi3Objects = v3o ? 1 : 0;
        }
        menu_help("A probe fixed in the world does not follow Snake or a soldier. On: the pixels the game marks as moving objects "
            "(its object velocity map, the one DLAA reads: characters, and also trees swaying in the wind) make no probe and take "
            "the light volume with the contact pass. Off: they take the probes like everything else.");
        ImGui::TextWrapped("RTGI v3: %s", GetTickCount() - g_rtgi3Tick < 500 ? g_rtgi3Status : (!g_rtgi3 ? "off (RTGI v2 runs)" :
            (strncmp(g_rtgi3Status, "not available", 13) == 0 ? g_rtgi3Status :
            "waiting (needs Global illumination: RAY TRACED, and a ray result)")));
        {
            bool lift = g_rtReliefLift != 0;
            if (ImGui::Checkbox("Rays start above the game's flat ground under 3D ground relief##lift", &lift))
            {
                g_rtReliefLift = lift ? 1 : 0;
            }
            menu_help("NOW TESTING 2026-10-20. The rays trace the game's own ground, which stays flat; WORLD > Ground relief: 3D "
                "GEOMETRY carves the ground you see up to a few cm below it, so rays from the dips started under the flat ground "
                "and saw no sky (dark blotches in the shape of the dips). On: before the rays, each pixel within the relief's "
                "reach that has the flat ground just over it starts its rays from just above it. Does nothing with the relief "
                "off or on PARALLAX (v1 and v2 alike).");
            ImGui::TextDisabled("Relief lift: %s", !g_rtLiftOk ? "not available (see the log)" : (g_gReliefLive == 1 ?
                (g_rtReliefLift ? "running (3D relief live)" : "off") : "idle (no 3D relief live)"));
        }

        ImGui::SeparatorText("RT STAGE R2a: ray-traced sun shadows past the shadow maps");
        {
            bool far2 = g_rtSunFar != 0;
            if (ImGui::Checkbox("Ray-traced sun shadows where the game has none (past ~100 m)##r2a", &far2))
            {
                g_rtSunFar = far2 ? 1 : 0;
            }
            ImGui::SliderFloat("Rays start at (m)##r2a", &g_rtSunFarStart, 20.0f, 150.0f, "%.0f");
            menu_help("NOW TESTING 2026-10-20 (RT stage R2a). The game's sun shadows end ~100 m away (its 4 shadow maps cover 13-97 m; past them its distant pass has no shadow at all). On: past that, the sun is traced (4 rays per pixel against the frame's buildings, rocks, terrain and leaves), so far cliffs, ridges and buildings shade what lies behind them; where the game fades its shadows out, it fades to the rays' shadow instead of to sunlit, so near and far join without stacking. Offline (path-traced truth, canyon at 100-200 m): 72 -> 98 % of the far pixels right. Needs Global illumination: RAY TRACED and 'Cloud shadows past ~100 m' (our copy of the game's distant sun). Leaves: the far sun rays' leaf share at the top of NOW TESTING (no exact cut-outs yet); casters behind the camera are not seen yet. Off for an hour on 2026-10-22 (\"make it stable now\"), back on: the flicker meter put the flicker in the ray-traced GI, and without this the land past the game's own map (52 m at the test outpost) had no object shadows.");
            if (g_rtSunFar && !g_sunDistantCopy)
            {
                ImGui::TextColored(ImVec4(1.0f, 0.7f, 0.3f, 1.0f), "Past the shadow maps it needs 'Cloud shadows past ~100 m' on.");
            }
            if (g_rtSun)
            {
                ImGui::TextDisabled("The archived all-distance ray sun shadows are on: they take over (darker of rays and maps).");
            }
        }

        ImGui::SeparatorText("RT STAGE R1: ray-traced reflections");
        bool rtRefl = g_rtRefl != 0;
        if (ImGui::Checkbox("Ray-traced reflections (water, wet ground, glass, metal, vehicles)##r1", &rtRefl))
        {
            g_rtRefl = rtRefl ? 1 : 0;
        }
        menu_help("One ray per reflective pixel (half resolution) along the mirror direction, spread by the surface's roughness. "
            "Where it lands on something the frame sees (or the light memory has seen in the last ~30 s), that thing's light "
            "replaces the game's sky / cubemap reflection through the game's own material factor; a miss keeps the game's sky. "
            "Rough surfaces average their neighbours' rays (no history, no smear). Needs Global illumination: RAY TRACED.");
        ImGui::SliderFloat("Strength##r1", &g_rtReflStrength, 0.0f, 2.0f, "%.2f");
        ImGui::SliderFloat("Roughest surface reflected##r1", &g_rtReflMaxRough, 0.05f, 1.0f, "%.2f");
        ImGui::SliderFloat("Blur of rough reflections##r1", &g_rtReflBlur, 0.0f, 1.5f, "%.2f");
        ImGui::Text("Reflections: %s", GetTickCount() - g_rtReflTick < 500 ? "running" :
            (g_rtRefl ? "waiting (needs Global illumination: RAY TRACED, and a ray result)" : "off (the game's reflections)"));
    }

    if (ImGui::CollapsingHeader("Physical cloud level (archived 2026-10-21, Lighting v1 freeze)"))
    {
        menu_help("Archived at the Lighting v1 freeze (freeze card: \"experimental, known too dark; leave it off\"). The clouds' "
            "brightness from the S1 sun anchor instead of the match to the game's clear sky; kept for the later air work.");
        bool cloudSun = g_cloudsSunLevel != 0;
        if (ImGui::Checkbox("Physical cloud level from the sun anchor (experimental: darker than the game's sky)##s4", &cloudSun))
        {
            g_cloudsSunLevel = cloudSun ? 1 : 0;
        }
        menu_help("Off (recommended): the clouds' brightness is matched to the game's clear sky. On: the S1 anchor's physical "
            "sun level; the game's sky is brighter than physical, so the clouds come out too dark, most of all far away "
            "(human 2026-10-19). Kept for the later air work.");
        if (g_cloudsSunLevel && !(g_atmoFox.anchor[3] > 0.5f))
        {
            ImGui::TextColored(ImVec4(1.0f, 0.7f, 0.3f, 1.0f), "No anchor yet: clear daytime once, until then the old match is used.");
        }
    }

    if (ImGui::CollapsingHeader("RTGI v1 gather (archived 2026-10-20)"))
    {
        menu_help("Archived 2026-10-20 for RTGI v2 (NOW TESTING; human: \"vastly improving/remaking our rtgi\"). v1: 8 rays per "
            "half-res pixel, three a-trous passes, the bounce from the game's own light (its flat ambient indoors) and the v1 "
            "light memory. Scored offline against a path-traced truth (analysis/rtgi_v2.md): the shed 45 % of the light within "
            "25 %, grey where the truth is warm, blotches the size of the filter. Ticking this runs it again in place of v2.");
        bool v1 = g_rtgi2 == 0;
        if (ImGui::Checkbox("Use the RTGI v1 gather (in place of RTGI v2)##rtgi1", &v1))
        {
            g_rtgi2 = v1 ? 0 : 1;
        }
    }

    if (ImGui::CollapsingHeader("Our volumetric fog (archived 2026-10-19)"))
    {
        menu_help("Archived 2026-10-19 (human: \"it doesn't work very well, let's use vanilla fog\"). The game's own fog is "
            "volumetric too (128 depth slices; it carries the weather's, the places' and the missions' fogs and matches its own "
            "sky and distant backdrop mountains); ours was 10-20x thinner (measured on two captures), and with the game's "
            "thickness its light made a white veil. Default: the game's fog + our sunbeams (player menu). Kept here to compare; "
            "analysis/lighting_v1_progress.md has the measurements.");
        menu_about("Fog and distance haze from the same air as the sky (stage 4 of the atmosphere): haze everywhere, thicker with "
            "bad weather, ground fog in fog / rain, dust in sandstorms. Lit by the sun with real shadows (sunbeams appear by "
            "themselves), by the sky and by lamps (fog glows around them). Replaces the light shafts while on.",
            "Distance fades into the sky's colour, sunbeams through trees, glowing fog around lamps at night.");
        bool fo = g_atmoFogOn != 0;
        if (ImGui::Checkbox("Volumetric fog (replaces the light shafts)##fog", &fo))
        {
            g_atmoFogOn = fo ? 1 : 0;
        }
        if (g_atmoFogOn)
        {
            ImGui::Text("Fog: %s", GetTickCount() - g_atmoFogTick < 500 ? "running" :
                "not running (needs the lighting combine extras, the physical sky and the sun's shadows)");
            ImGui::SliderFloat("Strength##fog", &g_atmoFogStrength, 0.0f, 3.0f, "%.2f");
            ImGui::SliderFloat("Clear-air haze##fog", &g_atmoFogHaze, 0.0f, 30.0f, "%.1f");
            ImGui::SliderFloat("Game's own fog kept##fog", &g_atmoFoxFogKeep, 0.0f, 1.0f, "%.2f");
            ImGui::SliderFloat("Ground fog: cloudy##fog", &g_atmoWx[1].fogGround, 0.0f, 30.0f, "%.1f");
            ImGui::SliderFloat("Ground fog: rain##fog", &g_atmoWx[2].fogGround, 0.0f, 30.0f, "%.1f");
            ImGui::SliderFloat("Ground fog: sandstorm##fog", &g_atmoWx[3].fogGround, 0.0f, 50.0f, "%.1f");
            ImGui::SliderFloat("Ground fog: fog##fog", &g_atmoWx[4].fogGround, 0.0f, 50.0f, "%.1f");
            ImGui::SliderFloat("Ground fog: pouring##fog", &g_atmoWx[5].fogGround, 0.0f, 50.0f, "%.1f");
            ImGui::SliderFloat("Sun glow (forward scattering)##fog", &g_atmoFogG, 0.0f, 0.95f, "%.2f");
            ImGui::SliderFloat("Lamps in fog##fog", &g_atmoFogLamps, 0.0f, 3.0f, "%.2f");
            ImGui::SliderFloat("Sky light in fog##fog", &g_atmoFogSky, 0.0f, 3.0f, "%.2f");
            ImGui::SliderFloat("Traced distance (m)##fog", &g_atmoFogDist, 30.0f, 3000.0f, "%.0f");
            ImGui::SliderInt("Steps##fog", &g_atmoFogSteps, 8, 64);
            menu_help("Clear-air haze: how hazy the air is in clear weather (more = far mountains fade more). Game's own fog "
                "kept: 1 = the game's fog stays on top of ours, 0 = only ours. Ground fog per weather: thickness of the low "
                "fog. Sun glow: how much brighter the haze is toward the sun. Traced distance: how far the shadowed fog "
                "(sunbeams) is computed; beyond it the haze is smooth.");
        }
        if (g_atmoFogOn)
        {
            ImGui::SeparatorText("S7 one air (with this fog only)");
            bool s7h = g_s7Haze != 0;
            if (ImGui::Checkbox("The sky gets the land's haze (in place of the game's fog over the sky)##s7", &s7h))
            {
                g_s7Haze = s7h ? 1 : 0;
            }
            menu_help("Our fog (the haze on the land) is carried on along every view ray to the end of the air and laid over the sky "
                "and the clouds, in place of the game's own weather fog over the sky. Far mountains and the sky behind them then end "
                "in the same haze: no bright or blue band where the land meets the sky. Needs our fog (AIR AND WEATHER).");
            bool fogFox = g_atmoFogFox != 0;
            if (ImGui::Checkbox("Haze thickness from the game's own fog (our light on it)##s7", &fogFox))
            {
                g_atmoFogFox = fogFox ? 1 : 0;
            }
            menu_help("How thick the fog and the distance haze are comes from the game's own fog, pixel by pixel (its weather, places "
                "and mission fogs); how they are lit stays ours (sunbeams, cloud shadows, our sky). Off: our own clear-air haze, which "
                "measured 10-20x thinner than the game's at 0.3-4 km, so the distance looked crisp. The fog strength in AIR AND "
                "WEATHER then scales the game's thickness: 1.0 = exactly the game's.");
            bool fogFoxL = g_atmoFogFoxLight != 0;
            if (ImGui::Checkbox("Haze colour and brightness from the game's fog too (ours as beams and shadows in it)##s7", &fogFoxL))
            {
                g_atmoFogFoxLight = fogFoxL ? 1 : 0;
            }
            menu_help("With the game's thickness: the haze has the game's own colour and brightness (so far land, the sky and the "
                "game's distant backdrop mountains match as in the original), and our lighting shapes it: sunbeams through the "
                "game's shadows, cloud shadows in the air, darker under our clouds; the more our clouds cover the sky, the more it "
                "takes their grey. Our lamps glow in it on top. Off: our own light at its own level (a white veil with the game's "
                "thickness, screenshots 2026-10-19).");
            ImGui::Text("Haze on the sky: %s", atmo_s7_haze_live() ? "running" :
                (g_s7Haze ? "waiting for our fog (AIR AND WEATHER > fog on)" : "off (the game's fog over the sky)"));
        }
    }

    bool lmOld = !lm_unified() || ImGui::CollapsingHeader("Older lighting experiments (deprecated)##lm");
    if (lm_unified() && lmOld)
    {
        ImGui::Indent();
        menu_help("Deprecated by the Unified lighting model (ADR-0040), kept to compare. Still running in Unified because the "
            "voxel band uses them: the voxel world, its ambient tracing, lighting the voxels (lamp memory, second bounce) and "
            "voxel reflections; the RTGI gather adds nothing while the voxel band runs. Marked '(held off in Unified)': "
            "path-traced pixels, ambient takeover, the world light cache and its sky shadowing.");
    }
    if (lmOld && ImGui::CollapsingHeader("Voxel world probe (experimental, ADR-0038)"))
    {
        menu_about("Feasibility test for ray-traced-style lighting: re-draws the static world (walls, floors, terrain, props) into a 3D grid so light can later be traced against geometry that is off screen or behind other things. Nothing is lit with it yet.",
            "Not visible by itself. The debug view shows how complete the voxelized world is.");
        if (g_vxEnable && !g_vxFailed && g_vxDebugCs != NULL)
        {
            menu_live_toggle("On##vx", &g_vxLive);
            menu_live_toggle("Ray-traced shadowing of ambient light (AO + sky)##vxao", &g_vxAoLive);
            ImGui::SliderFloat("Shadowing strength##vxao", &g_vxAoStrength, 0.0f, 1.0f, "%.2f");
            ImGui::SliderFloat("Reach (m)##vxao", &g_vxAoRadius, 1.0f, 60.0f, "%.1f");
            ImGui::SliderFloat("Contrast##vxao", &g_vxAoPower, 0.5f, 4.0f, "%.2f");
            ImGui::Text("Ambient passes run: %ld, skipped: %ld", (long)g_ambRuns, (long)g_ambMiss);
            ImGui::SliderFloat("Screen-space AO kept (contact)##vxao", &g_vxAoContact, 0.0f, 1.0f, "%.2f");
            menu_help("While the voxel AO runs it already darkens the ambient light at large scale; the screen-space AO (GTAO / GI bitmask) then only adds this much, for contact detail. 1 = both in full (corners darkened twice).");
            menu_live_toggle("Near-field traced ambient##vxnf", &g_nfLive);
            menu_help("Replaces the voxel AO: cones traced through the fine voxels (up to the reach) decide how much of Fox's ambient a spot gets, and bring back the bounce of what they hit. Beyond the reach and far from the camera Fox's ambient is kept. Needs the voxel AO on.");
            ImGui::SliderFloat("Near-field mix (0 = Fox shaped, 1 = traced light)##vxnf", &g_nfMix, 0.0f, 1.0f, "%.2f");
            menu_help("0: Fox's ambient, made darker or brighter by how much light the traced cones say reaches the spot (keeps Fox's colours). 1: the traced light itself up close (sky blocked, bounce of what the cones hit), Fox's ambient only for what lies beyond.");
            ImGui::SliderFloat("Near-field reach (m)##vxnf", &g_nfReach, 2.0f, 32.0f, "%.1f");
            menu_live_toggle("Ray-traced bounce light (RTGI)##vxgi", &g_vxGiLive);
            ImGui::SliderFloat("Bounce intensity##vxgi", &g_vxGiIntensity, 0.0f, 8.0f, "%.2f");
            ImGui::SliderFloat("Bounce reach (m)##vxgi", &g_vxGiReach, 2.0f, 60.0f, "%.1f");
            ImGui::SliderFloat("Screen-space bounce kept##vxgi", &g_vxSsShare, 0.0f, 1.0f, "%.2f");
            menu_live_toggle("Light the voxel world (off-screen bounce)##vxl", &g_vxLightLive);
            ImGui::SliderFloat("Fox ambient kept##vxl", &g_vxAmbKeep, 0.0f, 1.0f, "%.2f");
            menu_help("Fox's baked ambient already contains bounce light. With the traced bounce on, this much of it is kept (needs the voxel AO on, which applies it).");
            ImGui::SliderFloat("Fox ambient takeover##vxl", &g_skyTakeover, 0.0f, 1.0f, "%.2f");
            if (lm_unified())
            {
                ImGui::SameLine();
                ImGui::TextDisabled("(held off in Unified)");
            }
            menu_live_toggle("Path-traced voxel light##vxpt", &g_vxPathTrace);
            menu_help("The voxel world is lit by rays: sky where they escape, the light of whatever they hit (which already holds its own bounce, so light bounces again and again). Fox's ambient is not used for it. Needs 'Light the voxel world'.");
            menu_live_toggle("Path-traced ambient on screen##vxpt", &g_vxPtPixels);
            if (lm_unified())
            {
                ImGui::SameLine();
                ImGui::TextDisabled("(held off in Unified)");
            }
            menu_help("Fox's ambient light is switched off; every pixel's ambient comes from cones traced through the voxel world: the sky where they escape, the path-traced voxels where they hit. Needs the voxel world, its lighting with path tracing, and RTGI on (otherwise Fox's ambient stays).");
            ImGui::SliderFloat("Path tracing response##vxpt", &g_vxPtBlend, 0.02f, 1.0f, "%.2f");
            menu_help("Share of each new frame in the average kept on every surface in the world (not on screen: no trails). Higher = reacts faster to lights switching, more flicker. 0.15 = about 0.1 s.");
            ImGui::SliderFloat("Path tracing ray length (m)##vxpt", &g_vxPtReach, 4.0f, 120.0f, "%.0f");
            menu_help("0 = Fox's ambient as the game made it. 1 = Fox's baked indoor / sheltered ambient (light probes) is replaced by its live sky light; the voxel AO then decides how much sky reaches each place and the traced bounce (RTGI) adds the bounce. Outdoors in the open nothing changes.");
            ImGui::SliderFloat("Sun on voxels##vxl", &g_vxSunScale, 0.0f, 4.0f, "%.2f");
            ImGui::SliderFloat("Sky on voxels##vxl", &g_vxSkyScale, 0.0f, 4.0f, "%.2f");
            ImGui::SliderFloat("Lamps on voxels##vxl", &g_vxLampScale, 0.0f, 4.0f, "%.2f");
            ImGui::Text("Lamps captured: %ld (spot lights %ld)", (long)g_lampSeen, (long)g_lampSeenSpot);
            ImGui::SliderFloat("Lamp memory (s)##vxl", &g_lampMemSec, 0.0f, 60.0f, "%.0f");
            ImGui::SliderFloat("Second bounce##vxl", &g_vxMultiBounce, 0.0f, 1.0f, "%.2f");
            menu_help("Lamp memory: a lamp keeps lighting the voxel world this many seconds after it leaves the view (Fox stops drawing it). A remembered lamp that is on screen but not drawn is dropped at once (switched off). Second bounce: light that bounced once bounces again in the same frame (no history), so rooms lit only indirectly get brighter and more colourful.");
            menu_live_toggle("Ray-traced reflections (needs RTGI)##vxr", &g_vxReflLive);
            {
                bool wr = g_vxWaterRefl != 0;
                if (ImGui::Checkbox("Also on water (behind the ocean / river SSR)##vxr", &wr))
                {
                    g_vxWaterRefl = wr ? 1 : 0;
                }
            }
            ImGui::SliderFloat("Reflection strength##vxr", &g_vxReflStrength, 0.0f, 2.0f, "%.2f");
            ImGui::SliderFloat("Roughest reflecting surface##vxr", &g_vxReflMaxRough, 0.05f, 1.0f, "%.2f");
            ImGui::SliderFloat("Reflection blur##vxr", &g_vxReflCone, 0.25f, 3.0f, "%.2f");
            menu_help("Reflections traced through the lit voxel world: shiny and wet surfaces reflect walls, buildings and props that are off screen or hidden, and stop reflecting open sky under roofs and cover. Uses Fox's own material response (gloss, fresnel), so rougher surfaces get blurrier reflections. Voxels are coarse: sharp mirrors stay as Fox draws them.");
            menu_help("The voxel world remembers the colour and direction of every surface you have seen (surface data only, never light) and lights it every frame with the sun (shadows traced through the voxels), the sky and every lamp Fox draws this frame. Bounce light then also comes from surfaces behind you or off screen. Surfaces on screen keep Fox's exact light.");
            menu_help("Bounce rays are traced through the voxelized world: lantern and sun light bounce off walls, floors and props onto nearby surfaces, and walls or roofs block it even when they are off screen. Cone-traced (6 wide cones through the pre-averaged voxel light): smooth, no grain, no history. Screen-space bounce kept = how much of the screen-space GI bounce stays on top (it sees the same light; 1 = both in full, too bright). GI hotkey bounce-only view shows it.");
            menu_help("Rays are traced from every pixel against the voxelized world, so ground under roofs, overhangs, canopy and walls that are off screen or hidden still get darker ambient light (Fox's baked ambient does not know about them). No history: nothing smears. Reach = how far a blocker still counts. It darkens only Fox's ambient light (lamps and the sun are not touched) and works with GI on or off. Contrast sharpens the shadowing. Resolution is 0.5 m, so fine contact shadows still come from the screen-space AO.");
            bool vdbg = g_vxDebug != 0;
            if (ImGui::Checkbox("Show the voxels (debug)##vx", &vdbg))
            {
                g_vxDebug = vdbg ? 1 : 0;
            }
            {
                bool carve = g_vxCarve != 0;
                if (ImGui::Checkbox("Keep voxels behind the camera (carving)##vx", &carve))
                {
                    g_vxCarve = carve ? 1 : 0;
                }
            }
            ImGui::Text("Draws voxelized: %ld (instanced %ld, tessellated %ld), no camera copy: %ld, no GS: %ld", (long)g_vxDraws,
                (long)g_vxInstanced, (long)g_vxTess, (long)g_vxMissNoUpload, (long)g_vxNoGs);
            menu_help("Needs Indirect light (GI) on. Press the GI hotkey (F3) until the view shows only the bounce light. Green = the visible surface sits in a filled voxel (good), yellow = a neighbouring voxel is filled (off by one), red = hole (the voxelizer missed it), black = sky or beyond 512 m. Brighter = finer level (0.25 m near you), darker = coarser (out to 8 m cells). Characters are not voxelized, so they show red. Walk around and turn: the colours must stay glued to the world.");
        }
        else
        {
            menu_off_note("[voxel_gi] enable = 1 (and [gi] enable = 1)");
        }
    }

    if (lmOld && ImGui::CollapsingHeader("World light cache (experimental)"))
    {
        menu_about("A 3D map of the lit world around you that stays glued to the world (no history, no smear). This first step only fills it; later steps use it for sky shadowing under roofs and trees and for light bouncing from off screen.",
            "Not visible yet. Turn on the debug view to check it.");
        if (g_rcEnable && !g_rcFailed && g_rcInjectCs != NULL)
        {
            menu_live_toggle("On##rc", &g_rcLive);
            if (lm_unified())
            {
                ImGui::SameLine();
                ImGui::TextDisabled("(held off in Unified)");
            }
            if (g_svEnable && !g_svFailed && g_svBuildCs != NULL)
            {
                menu_live_toggle("Sky shadowing under roofs and trees##sv", &g_svLive);
                if (lm_unified())
                {
                    ImGui::SameLine();
                    ImGui::TextDisabled("(held off in Unified)");
                }
                ImGui::SliderFloat("Sky shadowing strength##sv", &g_svStrength, 0.0f, 1.0f, "%.2f");
                menu_help("Ground and walls under roofs, overhangs and tree canopy get darker ambient light because less sky reaches them (Fox's baked ambient does not follow them). Only surfaces visible on screen count (nothing is remembered), so a roof above the top of the screen is not seen. Use the GI hotkey AO-only view to see it.");
            }
            bool dbg = g_rcDebug != 0;
            if (ImGui::Checkbox("Show the cache (debug)##rc", &dbg))
            {
                g_rcDebug = dbg ? 1 : 0;
            }
            menu_help("Needs Indirect light (GI) on. Press the GI hotkey (F3) until the view shows only the bounce light: you see the cache painted on the world with 1 m grid lines. The lines must stay stuck to the ground and walls when you walk and turn. Magenta = a surface the cache has no voxel for; green/blue tint = coarser 3 m / 9 m levels farther away.");
        }
        else
        {
            menu_off_note("[radiance_cache] enable = 1 (and [gi] enable = 1)");
        }
    }
    if (lm_unified() && lmOld)
    {
        ImGui::Unindent();
    }

    if (ImGui::CollapsingHeader("Hair (archived)"))
    {
        hair_menu_section();   // ADR-0048 / 0049 / 0052, archived 2026-10-17 (mgsvcs_hairgroom.h)
    }

    ImGui::Separator();
    if (ImGui::Button("Save"))
    {
        menu_save();
    }
    ImGui::SameLine();
    if (ImGui::Button("Close"))
    {
        g_menuVisible = 0;
    }
    if (g_menuStatus[0] != 0 && GetTickCount() - g_menuStatusTick < 4000)
    {
        ImGui::SameLine();
        ImGui::TextUnformatted(g_menuStatus);
    }
    ImGui::End();
}

#include "mgsvcs_logo.h"   // the NBGO logo as the end-user menu's title
#include "mgsvcs_ui.h"   // ADR-0044: the end-user menu; the window above is its developer tools
#include "mgsvcs_nblight.h"   // ADR-0070: the lighting add-on's options as rows of that menu

// Live AO recompile after a slider release. The old shader object is kept (not released): another
// render thread may be between reading g_aoProbePs and binding it. A few KB per change.
static void menu_apply_ao(ID3D11DeviceContext* ctx)
{
    ID3D11Device* device = NULL;
    char line[96];
    if (!g_menuAoDirty || !g_aoEnable || g_aoProbe)
    {
        return;
    }
    g_menuAoDirty = 0;
    ctx->GetDevice(&device);
    if (device == NULL)
    {
        return;
    }
    g_aoProbePs = NULL;  // retire (leak) the old one; ao_gtao_ps_for_device compiles a new one
    ao_gtao_ps_for_device(device);
    device->Release();
    sprintf_s(line, sizeof(line), "mgsvcs_core: menu ao intensity=%.2f radius=%.2f", (double)g_aoIntensity,
        (double)g_aoRadius);
    log_core(line);
}

// Called right after Fox's final blit draw on ctx (the swapchain image is bound).
static void menu_after_blit(ID3D11DeviceContext* ctx)
{
    UINT w = 0;
    UINT h = 0;
    if (!g_menuEnable || !(g_menuVisible || photo_needs_frame()) || g_menuFailed || !menu_target_size(ctx, &w, &h))
    {
        return;
    }
    if (g_profOn)
    {
        ID3D11Device* pd = NULL;
        ctx->GetDevice(&pd);
        prof_poll(pd);
        if (pd != NULL)
        {
            pd->Release();
        }
    }
    menu_lock_init();
    EnterCriticalSection(&g_menuLock);
    if (!g_menuReady)
    {
        g_menuReady = menu_init_locked(ctx, h);
        if (!g_menuReady)
        {
            g_menuFailed = 1;
            LeaveCriticalSection(&g_menuLock);
            return;
        }
    }
    ImGuiIO& io = ImGui::GetIO();
    io.MouseDrawCursor = g_menuVisible || photo_wants_cursor();  // the game hides the OS cursor
    mgsvcs_imgui_dx11_set_context(ctx);
    ImGui_ImplDX11_NewFrame();
    ImGui_ImplWin32_NewFrame();
    // Draw in render-target pixels. HYPOTHESIS: client area == render target (fullscreen); if
    // not, the mouse is offset by the ratio (keyboard navigation still works).
    io.DisplaySize = ImVec2((float)w, (float)h);
    io.DisplayFramebufferScale = ImVec2(1.0f, 1.0f);
    ImGui::NewFrame();
    if (g_menuVisible)
    {
        ui_draw();   // ADR-0044 end-user menu (opens the developer tools, menu_draw_ui, beside it)
    }
    photo_draw();   // ADR-0045 photo mode window + free camera
    ImGui::Render();
    ImGui_ImplDX11_RenderDrawData(ImGui::GetDrawData());
    mgsvcs_imgui_dx11_set_context(g_menuImmediate);
    LeaveCriticalSection(&g_menuLock);
    menu_apply_ao(ctx);
}

static void menu_toggle(void)
{
    char line[64];
    g_menuVisible = g_menuVisible ? 0 : 1;
    sprintf_s(line, sizeof(line), "mgsvcs_core: menu visible=%d (hotkey)", g_menuVisible);
    log_core(line);
}
