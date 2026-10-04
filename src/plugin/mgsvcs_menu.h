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
    if (g_menuVisible && g_menuReady)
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

static void menu_save(void)
{
    int ok = 1;
    ok &= ini_set_float("ao", "intensity", g_aoIntensity);
    ok &= ini_set_float("ao", "radius", g_aoRadius);
    ok &= ini_set_int("contact_shadows", "samples", g_csSamples);
    ok &= ini_set_float("contact_shadows", "strength", g_csStrength);
    ok &= ini_set_float("gi", "intensity", g_giIntensity);
    ok &= ini_set_float("gi", "radius", g_giRadius);
    ok &= ini_set_float("gi", "thickness", g_giThickness);
    ok &= ini_set_float("gi", "falloff", g_giExp);
    ok &= ini_set_float("gi", "backface", g_giBackface);
    ok &= ini_set_int("gi", "steps", g_giSteps);
    ok &= ini_set_int("gi", "rotations", g_giRotations);
    ok &= ini_set_int("gi", "ao_indirect_only", g_giAoIndirect);
    ok &= ini_set_float("gi", "saturation", g_giSaturation);
    ok &= ini_set_int("gi", "ao_source", g_giAoSource);
    ok &= ini_set_float("gi", "ao_strength", g_giAoStrength);
    ok &= ini_set_float("gi", "multibounce", g_giMultiBounce);
    ok &= ini_set_float("gi", "ambient_level", g_giAmbient);
    ok &= ini_set_float("tonemap", "hue", g_toneHue);
    ok &= ini_set_int("tonemap", "curve", g_toneCurve);
    ok &= ini_set_float("tonemap", "gt_max", g_gtMax);
    ok &= ini_set_float("tonemap", "gt_contrast", g_gtContrast);
    ok &= ini_set_float("tonemap", "gt_linear_start", g_gtLinStart);
    ok &= ini_set_float("tonemap", "gt_linear_length", g_gtLinLength);
    ok &= ini_set_float("tonemap", "gt_black", g_gtBlack);
    ok &= ini_set_float("tonemap", "gt_pedestal", g_gtPedestal);
    ok &= ini_set_float("grade", "contrast", g_gradeContrast);
    ok &= ini_set_float("grade", "saturation", g_gradeSaturation);
    ok &= ini_set_int("core", "status_hud", g_statusHud);
    sprintf_s(g_menuStatus, sizeof(g_menuStatus), ok ? "Saved to mgsvcs.ini" : "Save failed (mgsvcs.ini missing a section?)");
    g_menuStatusTick = GetTickCount();
    log_core(ok ? "mgsvcs_core: menu saved mgsvcs.ini" : "mgsvcs_core: menu save failed");
}

// ---- UI ----

static void menu_help(const char* text)
{
    ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.72f, 0.75f, 0.80f, 1.0f));
    ImGui::TextWrapped("%s", text);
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

static void menu_draw_ui(void)
{
    ImGui::SetNextWindowPos(ImVec2(40.0f * g_menuScale, 40.0f * g_menuScale), ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowSize(ImVec2(560.0f * g_menuScale, 640.0f * g_menuScale), ImGuiCond_FirstUseEver);
    if (!ImGui::Begin("MGSV-CS", NULL, ImGuiWindowFlags_NoCollapse))
    {
        ImGui::End();
        return;
    }
    menu_help("Changes to on/off apply instantly. Sliders marked (restart) are saved with Save and "
        "used next launch. Insert closes this menu.");
    ImGui::Separator();

    if (ImGui::CollapsingHeader("Ambient occlusion (GTAO)", ImGuiTreeNodeFlags_DefaultOpen))
    {
        menu_help("Darkens creases, corners and the ground under objects, where light from the sky "
            "is blocked. Replaces Fox's SSAO with a horizon-based method (GTAO). F8 = same toggle.");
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
        }
        else
        {
            menu_off_note("[ao] enable = 1");
        }
    }

    if (ImGui::CollapsingHeader("Contact shadows", ImGuiTreeNodeFlags_DefaultOpen))
    {
        menu_help("Small sharp sun shadows under grass, rocks, feet and gear that the shadow map is "
            "too coarse to catch (Bend Studio screen-space shadows). F4 = same switch.");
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

    if (ImGui::CollapsingHeader("Indirect light (GI)", ImGuiTreeNodeFlags_DefaultOpen))
    {
        menu_help("One bounce of sunlight and lamp light from nearby on-screen surfaces onto shaded "
            "ones (visibility-bitmask screen-space GI, from SSRT3). Strongest in shade next to sunlit "
            "ground or walls. Needs Tonemap on Ours. All sliders apply live. F3 = same switch.");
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
        }
        else
        {
            menu_off_note("[gi] enable = 1 (and [tonemap] probe = 1)");
        }
    }

    if (ImGui::CollapsingHeader("Tonemap"))
    {
        menu_help("Turns the HDR lighting into screen colours. Ours is an exact copy of Fox's curve "
            "plus an optional hue fix for bright saturated colours. F11 = same switch.");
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

    if (ImGui::CollapsingHeader("Colour grade"))
    {
        menu_help("Fox's colour-grading LUT plus a little extra contrast and saturation. "
            "1.0 / 1.0 = vanilla. F10 = same toggle.");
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
        menu_help("SMAA smooths jagged edges with less blur than Fox's FXAA. Needs in-game Post "
            "Processing High or above. F5 = same toggle.");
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

    if (ImGui::CollapsingHeader("Interface"))
    {
        bool hud = g_statusHud != 0;
        if (ImGui::Checkbox("Corner status text (AO / BLOOM / GRADE)", &hud))
        {
            g_statusHud = hud ? 1 : 0;
        }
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
    if (!g_menuEnable || !g_menuVisible || g_menuFailed || !menu_target_size(ctx, &w, &h))
    {
        return;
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
    io.MouseDrawCursor = true;  // the game hides the OS cursor
    mgsvcs_imgui_dx11_set_context(ctx);
    ImGui_ImplDX11_NewFrame();
    ImGui_ImplWin32_NewFrame();
    // Draw in render-target pixels. HYPOTHESIS: client area == render target (fullscreen); if
    // not, the mouse is offset by the ratio (keyboard navigation still works).
    io.DisplaySize = ImVec2((float)w, (float)h);
    io.DisplayFramebufferScale = ImVec2(1.0f, 1.0f);
    ImGui::NewFrame();
    menu_draw_ui();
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
