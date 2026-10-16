// Offline preview of the end-user menu (src/plugin/mgsvcs_ui.h, ADR-0044): the real menu code in a real ImGui context with
// the game's font (mgsvcs_ffnt.h) and the photo panel's style (mgsvcs_photo.h), drawn by a small software rasterizer over a
// flat stand-in for the game image. The plugin's globals are stand-ins with the shipped defaults. One image per page, plus
// the Light and Image pages with their Advanced folds open (Image scrolled to its hair sliders), as PPM files for
// tests/emu/ui_png.py.
// Usage: ui_emu.exe font.ffnt out_dir
#include <windows.h>
#include <d3d11_1.h>
#include <d3dcompiler.h>
#pragma comment(lib, "d3dcompiler.lib")
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <vector>
#include "imgui.h"

static void log_core(const char* s) { printf("%s\n", s); }
static int ll_readable(const void*, size_t) { return 1; }
static char* read_whole_file(const char*) { return NULL; }
#include "../../src/plugin/mgsvcs_ffnt.h"
#include "../../src/plugin/mgsvcs_photo.h"
#include "../../src/plugin/mgsvcs_lightmodel.h"
// defined in the plugin by mgsvcs_core.cpp / mgsvcs_photolua.h; the menu preview never opens photo mode
static int photo_filter_get(void) { return 0; }
static void photo_filter_set(int) {}
static int photo_intensity_get(void) { return 1; }
static void photo_intensity_set(int) {}
static void photo_film_save(void) {}
static void photo_film_restore(void) {}
static int photo_lua_alive(void) { return 0; }
static int photo_lua_paused(void) { return 0; }

// ---- stand-ins for the plugin's globals (shipped defaults, everything available) ----
static ID3D11PixelShader* const kFakePs = (ID3D11PixelShader*)(uintptr_t)1;
static int g_sunEnable = 1, g_csEnable = 1, g_aoEnable = 1, g_aoProbe = 0, g_llsEnable = 1, g_brdfGgx = 1, g_expEnable = 0;
static volatile int g_sunFailed = 0, g_llsFailed = 0, g_shaftFailed = 0;
static ID3D11PixelShader* g_sunOurPs[2] = { kFakePs, kFakePs };
static ID3D11PixelShader* g_aoProbePs = kFakePs;
static ID3D11PixelShader* g_llsOurPs = kFakePs;
static volatile int g_sunLive = 1, g_csLive = 1, g_aoLive = 1, g_giLive = 1, g_llsLive = 1, g_shaftLive = 1;
static volatile int g_toneLive = 1, g_smaaLive = 0, g_dlaaLive = 1, g_gradeLive = 0, g_waterLive = 1;
static float g_sunSoftness = 0.12f, g_aoIntensity = 1.0f, g_giIntensity = 6.0f, g_llsStrength = 1.0f, g_expStrength = 0.6f,
    g_expNight = 0.0f;
static int g_toneProbe = 1, g_toneCurve = 1, g_smaaEnable = 0, g_dlaaEnable = 1, g_statusHud = 0, g_shaftEnable = 1;
static int g_atmoFailed = 0, g_cloudsEnable = 1, g_cloudsOn = 0, g_cloudFailed = 0, g_waterPreset = 1, g_waterOcean = 0;
static float g_cloudsCover = 1.0f, g_cloudsBright = 1.0f;
static const int kWaterOceanCount = 4;
static int sun_armed(void) { return g_sunEnable; }
static int cs_armed(void) { return g_csEnable; }
static int lls_armed(void) { return g_llsEnable; }
static int tone_armed(void) { return g_toneProbe; }
static int gi_armed(void) { return 1; }
static int grade_armed(void) { return 0; }
static int water_armed(void) { return 1; }
static int g_river3 = 1;   // water page: Rivers (river v3 on / off)
static void water_apply_preset(int) {}
static void water_apply_ocean_preset(int) {}
// mgsvcs_menu.h pieces the menu uses
struct MenuFloatSetting
{
    const char* section;
    const char* key;
    float* value;
    float builtIn;
};
static MenuFloatSetting g_menuFloats[] = { { "sun_shadow", "softness", &g_sunSoftness, 0.12f } };
static const int kMenuFloatCount = 1;
static int g_menuAoDirty = 0, g_menuAllOff = 0;
static char g_menuStatus[128] = "";
static DWORD g_menuStatusTick = 0;
static int ini_set_value(const char*, const char*, const char*) { return 1; }
static int ini_set_int(const char*, const char*, int) { return 1; }
static int ini_set_float(const char*, const char*, float) { return 1; }
static void menu_set_all_off(int off) { g_menuAllOff = off; }
static void menu_reset(const char*) {}
static void menu_draw_ui(void) {}
// ADR-0047 film print (mgsvcs_film.h) stand-ins, shipped defaults
static volatile int g_filmOn = 1;
static int g_filmTiming = 1;
static float g_filmStrength = 1.0f, g_filmExposure = 0.0f, g_filmFoxContrast = 0.0f, g_filmFlash = 0.15f,
    g_filmInterlayer = 0.12f, g_filmPrintContrast = 0.85f, g_filmPointR = 0.0f, g_filmPointG = 0.0f, g_filmPointB = 0.0f;
static int g_filmHalOn = 1, g_filmGrainOn = 1;
static int g_filmGrainStyle = 0;
static float g_filmHalStrength = 0.015f, g_filmGrainAmount = 1.0f;
static int film_available(void) { return 1; }
static float g_filmTimingStrength = 0.6f;
static int film_look_get(void) { return g_filmOn ? 1 : 0; }   // stand-in: SUBTLE
static void film_look_set(int v) { g_filmOn = v > 0; }
static volatile int g_e3On = 0;
static int film_filter_get(void) { return g_filmOn ? 1 : (g_e3On ? 2 : 0); }
static void film_filter_set(int v) { g_filmOn = v == 1; g_e3On = v == 2; }
static int film_intensity_get(void) { return 1; }   // stand-in: MEDIUM
static void film_intensity_set(int) {}
// hair (mgsvcs_hair.h, ADR-0048 / 0049) stand-ins, shipped defaults
static int g_hairSoftEdges = 0, g_hairLook = 0, g_hairGlowOn = 0;
static volatile int g_hairShadeFailed = 0;
static float g_hairSoftness = 1.0f, g_hairCut = 0.25f, g_hairGain = 1.0f, g_hairSecond = 0.35f, g_hairGlow = 0.8f,
    g_hairGlowPow = 4.0f;
static int hair_armed(void) { return 1; }
// hitmarker (mgsvcs_hitlua.h, ADR-0046) stand-ins, shipped defaults, bridge installed
static int g_hmMarkerEnable = 1;
static volatile LONG g_hlSitesPatched = 5;
static float g_hmSize = 1.0f, g_hmOpacity = 1.0f;
// Ridgeback side project (mgsvcs_dog.h) stand-ins: the pack is installed and the table found
static int g_dogEnable = 1, g_dogChoice = 0;
static unsigned long long g_dogFakeTable[8];
static unsigned long long* dog_table(void) { return g_dogFakeTable; }
static int dog_pack_installed(void) { return 1; }
static void dog_set_choice(int v) { g_dogChoice = v ? 1 : 0; }
#include "../../src/plugin/mgsvcs_ui.h"

// ---- rasterizer: ImGui draw data -> RGB image (vertex colour x font atlas, alpha blend, clip rects) ----
static void raster(const ImDrawData* dd, std::vector<float>& img, int W, int H)
{
    ImTextureData* tex = ImGui::GetIO().Fonts->TexData;
    for (int n = 0; n < dd->CmdLists.Size; n++)
    {
        const ImDrawList* dl = dd->CmdLists[n];
        for (const ImDrawCmd& cmd : dl->CmdBuffer)
        {
            if (cmd.UserCallback != NULL)
            {
                continue;
            }
            const int cx0 = ImMax(0, (int)cmd.ClipRect.x), cy0 = ImMax(0, (int)cmd.ClipRect.y);
            const int cx1 = ImMin(W, (int)cmd.ClipRect.z), cy1 = ImMin(H, (int)cmd.ClipRect.w);
            for (unsigned int i = 0; i + 2 < cmd.ElemCount; i += 3)
            {
                const ImDrawVert* v[3];
                for (int k = 0; k < 3; k++)
                {
                    v[k] = &dl->VtxBuffer[cmd.VtxOffset + dl->IdxBuffer[cmd.IdxOffset + i + k]];
                }
                const float area = (v[1]->pos.x - v[0]->pos.x) * (v[2]->pos.y - v[0]->pos.y) -
                    (v[2]->pos.x - v[0]->pos.x) * (v[1]->pos.y - v[0]->pos.y);
                if (fabsf(area) < 1e-6f)
                {
                    continue;
                }
                const int x0 = ImMax(cx0, (int)floorf(ImMin(v[0]->pos.x, ImMin(v[1]->pos.x, v[2]->pos.x))));
                const int x1 = ImMin(cx1, (int)ceilf(ImMax(v[0]->pos.x, ImMax(v[1]->pos.x, v[2]->pos.x))));
                const int y0 = ImMax(cy0, (int)floorf(ImMin(v[0]->pos.y, ImMin(v[1]->pos.y, v[2]->pos.y))));
                const int y1 = ImMin(cy1, (int)ceilf(ImMax(v[0]->pos.y, ImMax(v[1]->pos.y, v[2]->pos.y))));
                for (int y = y0; y < y1; y++)
                {
                    for (int x = x0; x < x1; x++)
                    {
                        const float px = x + 0.5f, py = y + 0.5f;
                        float w0 = ((v[1]->pos.x - px) * (v[2]->pos.y - py) - (v[2]->pos.x - px) * (v[1]->pos.y - py)) / area;
                        float w1 = ((v[2]->pos.x - px) * (v[0]->pos.y - py) - (v[0]->pos.x - px) * (v[2]->pos.y - py)) / area;
                        float w2 = 1.0f - w0 - w1;
                        if (w0 < -1e-4f || w1 < -1e-4f || w2 < -1e-4f)
                        {
                            continue;
                        }
                        const float u = w0 * v[0]->uv.x + w1 * v[1]->uv.x + w2 * v[2]->uv.x;
                        const float t = w0 * v[0]->uv.y + w1 * v[1]->uv.y + w2 * v[2]->uv.y;
                        const int tx = ImClamp((int)(u * tex->Width), 0, tex->Width - 1);
                        const int ty = ImClamp((int)(t * tex->Height), 0, tex->Height - 1);
                        const unsigned char* tp = (const unsigned char*)tex->GetPixelsAt(tx, ty);
                        float tr = 1.0f, tg = 1.0f, tb = 1.0f, ta;
                        if (tex->Format == ImTextureFormat_RGBA32)
                        {
                            tr = tp[0] / 255.0f; tg = tp[1] / 255.0f; tb = tp[2] / 255.0f; ta = tp[3] / 255.0f;
                        }
                        else
                        {
                            ta = tp[0] / 255.0f;
                        }
                        float c[4];
                        for (int k = 0; k < 4; k++)
                        {
                            c[k] = (w0 * ((v[0]->col >> (8 * k)) & 255) + w1 * ((v[1]->col >> (8 * k)) & 255) +
                                w2 * ((v[2]->col >> (8 * k)) & 255)) / 255.0f;
                        }
                        const float a = c[3] * ta;
                        float* d = &img[(y * W + x) * 3];
                        d[0] = c[0] * tr * a + d[0] * (1.0f - a);
                        d[1] = c[1] * tg * a + d[1] * (1.0f - a);
                        d[2] = c[2] * tb * a + d[2] * (1.0f - a);
                    }
                }
            }
        }
    }
}

// A flat stand-in for the game image: sky, hills, ground.
static void backdrop(std::vector<float>& img, int W, int H)
{
    for (int y = 0; y < H; y++)
    {
        for (int x = 0; x < W; x++)
        {
            float* d = &img[(y * W + x) * 3];
            const float hill = H * (0.55f + 0.04f * sinf(x * 0.004f) + 0.02f * sinf(x * 0.013f + 1.0f));
            if (y < hill)
            {
                const float k = (float)y / hill;
                d[0] = 0.33f + 0.25f * k; d[1] = 0.42f + 0.22f * k; d[2] = 0.52f + 0.15f * k;
            }
            else
            {
                const float k = (float)(y - hill) / (H - hill);
                d[0] = 0.36f - 0.12f * k; d[1] = 0.33f - 0.11f * k; d[2] = 0.25f - 0.09f * k;
            }
        }
    }
}

static int frame_and_save(const char* path, int W, int H, int page, int sel, int adv)
{
    g_uiPage = page;
    g_uiSel = sel;
    g_uiAdvOpen = adv;
    ImGuiIO& io = ImGui::GetIO();
    for (int frame = 0; frame < 6; frame++)   // frames to bake glyphs and settle the auto-sized window
    {
        io.DeltaTime = 1.0f / 60.0f;
        io.MousePos = ImVec2(-1.0f, -1.0f);
        ImGui::NewFrame();
        g_uiSel = sel;
        g_uiSelScroll = 1;   // as if moved there by key: the rows scroll to show it
        ui_draw();
        ImGui::Render();
        for (ImTextureData* t : *ImGui::GetDrawData()->Textures)
        {
            if (t->Status != ImTextureStatus_OK)
            {
                t->SetTexID((ImTextureID)1);
                t->SetStatus(ImTextureStatus_OK);
            }
        }
    }
    std::vector<float> img((size_t)W * H * 3);
    backdrop(img, W, H);
    raster(ImGui::GetDrawData(), img, W, H);
    FILE* f = NULL;
    if (fopen_s(&f, path, "wb") != 0 || f == NULL)
    {
        return 0;
    }
    fprintf(f, "P6\n%d %d\n255\n", W, H);
    std::vector<unsigned char> b((size_t)W * H * 3);
    for (size_t i = 0; i < b.size(); i++)
    {
        b[i] = (unsigned char)ImClamp((int)(img[i] * 255.0f + 0.5f), 0, 255);
    }
    fwrite(b.data(), 1, b.size(), f);
    fclose(f);
    printf("wrote %s\n", path);
    return 1;
}

int main(int argc, char** argv)
{
    if (argc < 3)
    {
        printf("usage: ui_emu font.ffnt out_dir\n");
        return 2;
    }
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = NULL;
    io.DisplaySize = ImVec2(1920, 1080);
    io.BackendFlags |= ImGuiBackendFlags_RendererHasTextures;
    if (!ffnt_add_menu_font(argv[1], 17.0f))
    {
        printf("FAIL: font not loaded\n");
        return 1;
    }
    ImGui::StyleColorsDark();
    ImGui::GetStyle().FontScaleMain = 1.25f;   // the menu's scale at 1080p (mgsvcs_menu.h menu_init_locked)
    g_uiDeveloper = 1;
    ui_load_apply();
    char path[MAX_PATH];
    const int W = 1920, H = 1080;
    int ok = 1;
    for (int p = 0; p < kUiPageCount; p++)
    {
        sprintf_s(path, sizeof(path), "%s\\ui_page%d.ppm", argv[2], p);
        ok &= frame_and_save(path, W, H, p, p == 0 ? 2 : 1, 0);
    }
    sprintf_s(path, sizeof(path), "%s\\ui_page3_film.ppm", argv[2]);   // Image page, Film print selected
    ok &= frame_and_save(path, W, H, 3, 3, 0);
    sprintf_s(path, sizeof(path), "%s\\ui_page3_film_advanced.ppm", argv[2]);
    ok &= frame_and_save(path, W, H, 3, 11, 1);
    sprintf_s(path, sizeof(path), "%s\\ui_page3_hair_advanced.ppm", argv[2]);   // taller than the screen: scrolled down
    ok &= frame_and_save(path, W, H, 3, 26, 1);
    sprintf_s(path, sizeof(path), "%s\\ui_page0_advanced.ppm", argv[2]);
    ok &= frame_and_save(path, W, H, 0, 10, 1);
    ImGui::DestroyContext();
    return ok ? 0 : 1;
}
