// Ocean lab (human 2026-10-25: "can you create a small simulation with our ocean water system for me to play with settings?").
// A window that runs the game's own sea every frame - the FFT chain (water_fft_*_cs.hlsl), our camera-centred grid
// (water_ocean_grid_vs.hlsl) and our sea pixel shader (a0f7776719426909-ps_replace.hlsl -> water_ocean.hlsli) - with the
// constants filled the way the plugin fills them (mgsvcs_water.h water_run_fft / water_fill_params), over a synthetic scene
// drawn on the GPU (sky with sun and clouds, a sandy sea floor, Mother-Base-like struts and a deck). Every sea setting of the
// developer menu is a slider; the starting values are read from the game's mgsvcs.ini [water]; "Write to the game's INI"
// puts the sliders back there (with the game closed).
// Controls: right mouse drag = look, WASD = move, Q / E = down / up, Shift = fast. Build + run: tests\run_ocean_lab.bat
//
// What it is not: Fox's own lighting, fog, shadows and tone curve are stood in for (constants from the water_ocean_mb
// capture, everything sunlit, no fog); the boats / buoyancy and the legs' interaction field are not simulated.

#include <windows.h>
#include <d3d11.h>
#include <d3dcompiler.h>
#include <dxgi.h>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>
#include <fstream>
#include <sstream>

#include "imgui.h"
#include "backends/imgui_impl_win32.h"
#include "backends/imgui_impl_dx11.h"

#pragma comment(lib, "d3d11.lib")
#pragma comment(lib, "d3dcompiler.lib")
#pragma comment(lib, "dxgi.lib")
#pragma comment(lib, "user32.lib")
#pragma comment(lib, "gdi32.lib")

extern IMGUI_IMPL_API LRESULT ImGui_ImplWin32_WndProcHandler(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam);

static ID3D11Device* g_dev = nullptr;
static ID3D11DeviceContext* g_ctx = nullptr;
static const UINT N = 256;
static UINT W = 1600, H = 900;
static const float kPi = 3.14159265f;
static const char* kGameIni = "C:\\Program Files (x86)\\Steam\\steamapps\\common\\MGS_TPP\\mgsvcs.ini";

// ------------------------------------------------------------------ small helpers
struct V3 { float x, y, z; };
static V3 operator-(V3 a, V3 b) { return { a.x - b.x, a.y - b.y, a.z - b.z }; }
static V3 operator+(V3 a, V3 b) { return { a.x + b.x, a.y + b.y, a.z + b.z }; }
static V3 operator*(V3 a, float s) { return { a.x * s, a.y * s, a.z * s }; }
static float Dot(V3 a, V3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
static V3 Cross(V3 a, V3 b) { return { a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x }; }
static V3 Norm(V3 a) { float l = sqrtf(Dot(a, a)); return a * (1.0f / l); }

// includes resolve next to the file, then in src\shaders\common (the plugin compiles from the flat dist folder)
struct Inc : ID3DInclude
{
    std::string dir;
    std::vector<std::vector<char>> keep;
    HRESULT __stdcall Open(D3D_INCLUDE_TYPE, LPCSTR name, LPCVOID, LPCVOID* data, UINT* bytes) override
    {
        const char* tries[3] = { "", "src\\shaders\\common\\", "src\\shaders\\custom\\" };
        for (int k = 0; k < 3; ++k)
        {
            std::string p = (k == 0 ? dir : std::string(tries[k])) + name;
            std::ifstream f(p, std::ios::binary);
            if (f)
            {
                keep.emplace_back((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
                *data = keep.back().data();
                *bytes = (UINT)keep.back().size();
                return S_OK;
            }
        }
        return E_FAIL;
    }
    HRESULT __stdcall Close(LPCVOID) override { return S_OK; }
};

static ID3DBlob* Compile(const char* path, const char* target, const D3D_SHADER_MACRO* m = nullptr, const char* entry = "main")
{
    std::ifstream f(path, std::ios::binary);
    if (!f)
    {
        printf("missing %s (run from the repository root)\n", path);
        return nullptr;
    }
    std::string src((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    Inc inc;
    std::string sp(path);
    size_t sl = sp.find_last_of("\\/");
    inc.dir = sl == std::string::npos ? "" : sp.substr(0, sl + 1);
    ID3DBlob* b = nullptr;
    ID3DBlob* e = nullptr;
    if (FAILED(D3DCompile(src.data(), src.size(), path, m, &inc, entry, target, D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &b, &e)))
    {
        printf("compile failed %s\n%s\n", path, e ? (const char*)e->GetBufferPointer() : "");
        return nullptr;
    }
    return b;
}

static ID3DBlob* CompileText(const char* text, const char* target, const char* entry)
{
    ID3DBlob* b = nullptr;
    ID3DBlob* e = nullptr;
    if (FAILED(D3DCompile(text, strlen(text), "ocean_lab_scene", nullptr, nullptr, entry, target, D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &b, &e)))
    {
        printf("scene shader compile failed\n%s\n", e ? (const char*)e->GetBufferPointer() : "");
        return nullptr;
    }
    return b;
}

struct Arr { ID3D11Texture2D* tex; ID3D11ShaderResourceView* srv; ID3D11UnorderedAccessView* uav; };
static Arr MakeArr(DXGI_FORMAT fmt, bool mips)
{
    Arr a = {};
    D3D11_TEXTURE2D_DESC td = {};
    td.Width = N; td.Height = N; td.MipLevels = mips ? 0 : 1; td.ArraySize = 3; td.Format = fmt; td.SampleDesc.Count = 1;
    td.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS | (mips ? D3D11_BIND_RENDER_TARGET : 0);
    td.MiscFlags = mips ? D3D11_RESOURCE_MISC_GENERATE_MIPS : 0;
    g_dev->CreateTexture2D(&td, nullptr, &a.tex);
    g_dev->CreateShaderResourceView(a.tex, nullptr, &a.srv);
    D3D11_UNORDERED_ACCESS_VIEW_DESC ud = {};
    ud.Format = fmt; ud.ViewDimension = D3D11_UAV_DIMENSION_TEXTURE2DARRAY; ud.Texture2DArray.ArraySize = 3;
    g_dev->CreateUnorderedAccessView(a.tex, &ud, &a.uav);
    return a;
}

static ID3D11ShaderResourceView* Tex2D(UINT w, UINT h, DXGI_FORMAT fmt, const void* data, UINT pitch)
{
    D3D11_TEXTURE2D_DESC td = {};
    td.Width = w; td.Height = h; td.MipLevels = 1; td.ArraySize = 1; td.Format = fmt; td.SampleDesc.Count = 1;
    td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    D3D11_SUBRESOURCE_DATA sd = { data, pitch, 0 };
    ID3D11Texture2D* t = nullptr;
    g_dev->CreateTexture2D(&td, &sd, &t);
    ID3D11ShaderResourceView* s = nullptr;
    g_dev->CreateShaderResourceView(t, nullptr, &s);
    t->Release();
    return s;
}

static ID3D11Buffer* Cb(UINT bytes)
{
    D3D11_BUFFER_DESC bd = {};
    bd.ByteWidth = (bytes + 15) & ~15u;
    bd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    ID3D11Buffer* b = nullptr;
    g_dev->CreateBuffer(&bd, nullptr, &b);
    return b;
}

// ------------------------------------------------------------------ the settings (the plugin's [water] sea keys)
struct Ocean
{
    const char* name;
    float wind, fetch, swellHs, swellT, swellDir, spread;
    float a[3], b[3];
};
// mgsvcs_water.h kWaterOceans
static const Ocean kOceans[] = {
    { "Indian Ocean (Seychelles)", 5.5f, 400.0f, 0.6f, 11.0f, 40.0f, 6.0f, { 0.40f, 0.065f, 0.022f }, { 0.045f, 0.055f, 0.065f } },
    { "Tropical Pacific", 7.0f, 800.0f, 1.2f, 13.0f, 25.0f, 6.0f, { 0.38f, 0.062f, 0.018f }, { 0.035f, 0.040f, 0.050f } },
    { "North Atlantic", 10.0f, 600.0f, 2.0f, 12.0f, 20.0f, 5.0f, { 0.43f, 0.100f, 0.080f }, { 0.160f, 0.190f, 0.210f } },
    { "Mediterranean", 5.0f, 150.0f, 0.3f, 7.0f, 10.0f, 7.0f, { 0.38f, 0.063f, 0.020f }, { 0.030f, 0.035f, 0.045f } },
    { "Caribbean", 4.5f, 300.0f, 0.4f, 9.0f, 30.0f, 7.0f, { 0.38f, 0.062f, 0.018f }, { 0.050f, 0.060f, 0.070f } },
    { "Southern Ocean", 12.0f, 1000.0f, 3.0f, 15.0f, 15.0f, 4.0f, { 0.42f, 0.085f, 0.060f }, { 0.120f, 0.140f, 0.160f } },
    { "Coastal (murky)", 7.0f, 60.0f, 0.5f, 8.0f, 30.0f, 6.0f, { 0.48f, 0.170f, 0.320f }, { 0.550f, 0.600f, 0.650f } },
};
static const int kOceanCount = (int)(sizeof(kOceans) / sizeof(kOceans[0]));

struct Settings
{
    int ocean = 0;                          // kOceanCount = custom
    float wind = 5.5f, windDir = 37.0f, fetch = 400.0f, spread = 6.0f;
    float swell = 0.6f, swellPeriod = 11.0f, swellDir = 40.0f;
    float height = 1.0f, chop = 1.1f, detail = 0.35f, fadeEnd = 600.0f;
    int waves3d = 1;
    float intensity = 1.0f, refraction = 1.0f, clarity = 8.0f, depthScale = 2.0f, bodyBright = 2.0f;
    int ssr = 1, skyRefl = 1, physBody = 1;
    float sss = 1.0f, spec = 1.0f, glitter = 1.0f, caustics = 1.0f, shore = 1.5f;
    float foam = 1.0f, foamBias = 0.65f, foamDecay = 2.5f, foamSharp = 0.7f, foamPersist = 0.5f;
    float absorb[3] = { 0.40f, 0.065f, 0.022f }, scatter[3] = { 0.045f, 0.055f, 0.065f };
    // wave shape (step 1 of the Crest-style look; lab only until a look is picked): water_fft_init_cs g_band / g_shape2
    int peakSet = 0;
    float peakWl = 60.0f;                   // m
    int bands = 0;
    // sea look (step 3; lab only): water_sea_look.hlsli cMgsvcsSeaLook, every control off at 0
    float glow = 0.0f, crestStart = 0.1f, crestFull = 1.2f, towardPow = 3.0f;
    float glowCol[3] = { 0.15f, 0.85f, 0.65f };
    float steepW = 0.4f;
    float tint[3] = { 0.04f, 0.42f, 0.38f };
    float tintMix = 0.0f, tintBright = 1.0f, trough = 0.0f, crestLight = 0.0f;
    float sparkCells = 9.0f, sparkLobe = 1.0f, sparkK = 1.0f, skew = 0.0f, reflK = 1.0f;
    float crestSize = 0.0f;   // m: glow and crest shading follow only the waves shorter than this (0 = the whole height)
    float gain[16] = { 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1 };   // amplitude per octave, node o at 2^(o-4) m
};

static const char* kBandNames[16] = { "6cm", "12cm", "25cm", "50cm", "1m", "2m", "4m", "8m", "16m", "32m", "64m", "128m", "256m", "512m", "1km", "2km" };
struct BandPreset { const char* name; float g[16]; };
static const BandPreset kBandPresets[] = {
    { "Physical (all 1)", { 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1 } },
    // more energy in the 4-64 m waves that read as wave shapes from a deck or the shore, fewer fine ripples
    { "Steeper waves", { 0.6f, 0.6f, 0.6f, 0.7f, 0.8f, 1.0f, 1.4f, 2.0f, 2.4f, 2.2f, 1.6f, 1.1f, 0.8f, 0.7f, 0.7f, 0.7f } },
    { "Big rollers", { 0.5f, 0.5f, 0.5f, 0.6f, 0.7f, 0.8f, 1.0f, 1.3f, 1.8f, 2.4f, 2.6f, 2.0f, 1.2f, 0.8f, 0.7f, 0.7f } },
    // smooth and steep (human's Sea of Thieves frames, 2026-10-25): few ripples, the energy in 8-32 m waves; pair with
    // spread 20 (long crests), choppiness 1.9, fine ripples 0.1
    { "SoT-like", { 0.15f, 0.2f, 0.25f, 0.35f, 0.5f, 0.8f, 1.2f, 1.8f, 2.4f, 2.4f, 1.6f, 1.0f, 0.7f, 0.6f, 0.6f, 0.6f } },
    { "Glassy", { 0.2f, 0.25f, 0.3f, 0.4f, 0.6f, 0.8f, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1 } },
};
static const int kBandPresetCount = (int)(sizeof(kBandPresets) / sizeof(kBandPresets[0]));

static float BandGainCpu(const Settings& s, float lambda)
{
    if (!s.bands) return 1.0f;
    float o = fminf(fmaxf(log2f(lambda) + 4.0f, 0.0f), 15.0f);
    int i = (int)fminf(o, 14.0f);
    return fmaxf(s.gain[i] + (s.gain[i + 1] - s.gain[i]) * (o - i), 0.0f);
}

// water_fft_init_cs.hlsl Jonswap() on the CPU (same constants), for the chart and the natural peak
static float NaturalPeakOmega(float U, float fetchKm)
{
    const float G = 9.81f;
    float fetchM = fminf(fmaxf(fetchKm, 1.0f) * 1000.0f, 2.2e4f * U * U / G);
    return 22.0f * powf(G * G / (U * fetchM), 1.0f / 3.0f);
}

static float JonswapCpu(float omega, float U, float fetchKm, float wpSet)
{
    const float G = 9.81f;
    float fetchM = fmaxf(fetchKm, 1.0f) * 1000.0f;
    if (wpSet > 0.0f) fetchM = powf(22.0f / wpSet, 3.0f) * G * G / U;
    float devel = fminf(fetchM * G / (U * U) / 2.2e4f, 1.0f);
    fetchM = fminf(fetchM, 2.2e4f * U * U / G);
    float alpha = 0.076f * powf(U * U / (fetchM * G), 0.22f);
    float wp = wpSet > 0.0f ? wpSet : 22.0f * powf(G * G / (U * fetchM), 1.0f / 3.0f);
    float gamma = 3.3f + (1.0f - 3.3f) * devel * devel;
    float sigma = omega <= wp ? 0.07f : 0.09f;
    float r = expf(-(omega - wp) * (omega - wp) / (2.0f * sigma * sigma * wp * wp));
    float w4 = powf(wp / omega, 4.0f);
    return alpha * G * G / powf(omega, 5.0f) * expf(-1.25f * w4) * powf(gamma, r);
}

static float SwellCpu(float omega, float hs, float period)
{
    if (hs <= 0.0f) return 0.0f;
    float wps = 2.0f * kPi / fminf(fmaxf(period, 5.0f), 20.0f);
    float w4s = powf(wps / omega, 4.0f);
    float sig = omega <= wps ? 0.07f : 0.09f;
    float rS = expf(-(omega - wps) * (omega - wps) / (2.0f * sig * sig * wps * wps));
    return (5.0f / 16.0f) * hs * hs * w4s / omega * expf(-1.25f * w4s) * powf(5.0f, rS) * (1.0f - 0.287f * logf(5.0f));
}

// per octave (node wavelengths 2^(o-4) m, octave o spans [2^(o-4.5), 2^(o-3.5))): height (4 sigma) and steepness
static void OctaveChart(const Settings& s, float hs[16], float steep[16], float& hsTotal)
{
    float U = fmaxf(s.wind, 0.5f);
    float wpSet = s.peakSet ? sqrtf(2.0f * kPi * 9.81f / fmaxf(s.peakWl, 1.0f)) : 0.0f;
    double tot = 0.0;
    for (int o = 0; o < 16; ++o)
    {
        double var = 0.0;
        const int steps = 48;
        float l0 = powf(2.0f, o - 4.5f), l1 = powf(2.0f, o - 3.5f);
        l0 = fmaxf(l0, 5.5f / 128.0f);   // the finest wave the cascades hold
        l1 = fminf(l1, 1000.0f);         // the longest
        for (int i = 0; l1 > l0 && i < steps; ++i)
        {
            float la = l0 * powf(l1 / l0, (i + 0.0f) / steps), lb = l0 * powf(l1 / l0, (i + 1.0f) / steps);
            float wa = sqrtf(2.0f * kPi * 9.81f / la), wb = sqrtf(2.0f * kPi * 9.81f / lb);
            float w = 0.5f * (wa + wb), lm = sqrtf(la * lb);
            float S = JonswapCpu(w, U, s.fetch, wpSet) + SwellCpu(w, s.swell, s.swellPeriod);
            float g = BandGainCpu(s, lm) * s.height;
            var += S * g * g * fabsf(wa - wb);
        }
        hs[o] = 4.0f * (float)sqrt(var);
        steep[o] = hs[o] / powf(2.0f, o - 4.0f);
        tot += var;
    }
    hsTotal = 4.0f * (float)sqrt(tot);
}

struct IniKey { const char* key; float* f; int* i; };

static std::vector<IniKey> Keys(Settings& s)
{
    return {
        { "ocean_type", nullptr, &s.ocean }, { "wind_speed", &s.wind, nullptr }, { "wind_dir", &s.windDir, nullptr },
        { "fetch", &s.fetch, nullptr }, { "spread", &s.spread, nullptr }, { "swell_height", &s.swell, nullptr },
        { "swell_period", &s.swellPeriod, nullptr }, { "swell_dir", &s.swellDir, nullptr }, { "wave_height", &s.height, nullptr },
        { "choppiness", &s.chop, nullptr }, { "detail", &s.detail, nullptr }, { "fade_end", &s.fadeEnd, nullptr },
        { "waves_3d", nullptr, &s.waves3d }, { "intensity", &s.intensity, nullptr }, { "ssr", nullptr, &s.ssr },
        { "sky_reflection", nullptr, &s.skyRefl }, { "refraction", &s.refraction, nullptr }, { "clarity", &s.clarity, nullptr },
        { "depth_scale", &s.depthScale, nullptr }, { "body_physical", nullptr, &s.physBody }, { "body_brightness", &s.bodyBright, nullptr },
        { "subsurface", &s.sss, nullptr }, { "specular", &s.spec, nullptr }, { "glitter", &s.glitter, nullptr },
        { "caustics", &s.caustics, nullptr }, { "shore_width", &s.shore, nullptr }, { "foam", &s.foam, nullptr },
        { "whitecap_threshold", &s.foamBias, nullptr }, { "foam_decay", &s.foamDecay, nullptr },
        { "foam_sharpness", &s.foamSharp, nullptr }, { "foam_persistence", &s.foamPersist, nullptr },
    };
}

// the sea-look controls (lab only: the game does not read them yet); OCEAN_LAB_SET and Copy as INI text use these names
static std::vector<IniKey> LookKeys(Settings& s)
{
    return {
        { "sea_crest_sharpness", &s.skew, nullptr }, { "sea_crest_glow", &s.glow, nullptr },
        { "sea_glow_r", &s.glowCol[0], nullptr }, { "sea_glow_g", &s.glowCol[1], nullptr }, { "sea_glow_b", &s.glowCol[2], nullptr },
        { "sea_glow_start", &s.crestStart, nullptr }, { "sea_glow_full", &s.crestFull, nullptr },
        { "sea_glow_steep_faces", &s.steepW, nullptr }, { "sea_glow_sun_focus", &s.towardPow, nullptr },
        { "sea_colour_mix", &s.tintMix, nullptr }, { "sea_colour_r", &s.tint[0], nullptr }, { "sea_colour_g", &s.tint[1], nullptr },
        { "sea_colour_b", &s.tint[2], nullptr }, { "sea_colour_brightness", &s.tintBright, nullptr },
        { "sea_trough_dark", &s.trough, nullptr }, { "sea_crest_light", &s.crestLight, nullptr },
        { "sea_sparkle_cells", &s.sparkCells, nullptr }, { "sea_sparkle_width", &s.sparkLobe, nullptr },
        { "sea_sparkle_strength", &s.sparkK, nullptr }, { "sea_reflection", &s.reflK, nullptr }, { "sea_crest_size", &s.crestSize, nullptr },
    };
}

static void LookCopy(Settings& dst, Settings& src)
{
    std::vector<IniKey> a = LookKeys(dst), b = LookKeys(src);
    for (size_t i = 0; i < a.size(); ++i) *a[i].f = *b[i].f;
}

// a starting point fitted by eye to the human's Sea of Thieves frames (Rare's talk, the beta shot): teal body, glowing
// crests, sharp peaks, big sparse sparkles
static void LookSoT(Settings& s)
{
    s.skew = 0.35f;
    s.glow = 1.5f; s.glowCol[0] = 0.15f; s.glowCol[1] = 0.85f; s.glowCol[2] = 0.65f;
    s.crestStart = 0.7f; s.crestFull = 1.6f; s.steepW = 0.7f; s.towardPow = 3.0f;   // the top band of each crest, not its whole hump
    s.tintMix = 0.8f; s.tint[0] = 0.04f; s.tint[1] = 0.42f; s.tint[2] = 0.38f; s.tintBright = 1.4f;
    s.trough = 0.3f; s.crestLight = 0.25f;
    s.sparkCells = 3.0f; s.sparkLobe = 3.0f; s.sparkK = 1.5f;
    s.reflK = 0.55f;
    s.crestSize = 40.0f;
}

static void ApplyOcean(Settings& s, int i)
{
    if (i < 0 || i >= kOceanCount)
    {
        return;
    }
    const Ocean& o = kOceans[i];
    s.wind = o.wind; s.fetch = o.fetch; s.swell = o.swellHs; s.swellPeriod = o.swellT; s.swellDir = o.swellDir; s.spread = o.spread;
    for (int k = 0; k < 3; ++k) { s.absorb[k] = o.a[k]; s.scatter[k] = o.b[k]; }
}

// the [water] section of the game's INI: "key = value" lines (the same exact-key match the lab writes back)
static bool ReadGameIni(Settings& s)
{
    std::ifstream f(kGameIni);
    if (!f)
    {
        return false;
    }
    std::string line;
    bool inWater = false;
    std::vector<IniKey> keys = Keys(s);
    while (std::getline(f, line))
    {
        if (!line.empty() && line[0] == '[')
        {
            inWater = line.rfind("[water]", 0) == 0;
            continue;
        }
        if (!inWater || line.empty() || line[0] == ';')
        {
            continue;
        }
        size_t eq = line.find('=');
        if (eq == std::string::npos)
        {
            continue;
        }
        std::string k = line.substr(0, eq);
        while (!k.empty() && (k.back() == ' ' || k.back() == '\t')) k.pop_back();
        float v = (float)atof(line.c_str() + eq + 1);
        for (auto& key : keys)
        {
            if (k == key.key)
            {
                if (key.f) *key.f = v; else *key.i = (int)v;
            }
        }
    }
    if (s.ocean >= 0 && s.ocean < kOceanCount)
    {
        for (int k = 0; k < 3; ++k) { s.absorb[k] = kOceans[s.ocean].a[k]; s.scatter[k] = kOceans[s.ocean].b[k]; }
    }
    return true;
}

static std::string FormatKey(const IniKey& k)
{
    char buf[96];
    if (k.f) _snprintf_s(buf, sizeof(buf), _TRUNCATE, "%s = %.3f", k.key, *k.f);
    else _snprintf_s(buf, sizeof(buf), _TRUNCATE, "%s = %d", k.key, *k.i);
    return buf;
}

// replaces the lab's keys inside [water] (adds the missing ones at the end of the section); a backup is kept next to it
static std::string WriteGameIni(Settings& s)
{
    std::ifstream f(kGameIni, std::ios::binary);
    if (!f)
    {
        return "cannot read the game's mgsvcs.ini";
    }
    std::string all((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    f.close();
    { std::ofstream bk(std::string(kGameIni) + ".bak_ocean_lab", std::ios::binary); bk << all; }
    std::vector<std::string> lines;
    { std::stringstream ss(all); std::string l; while (std::getline(ss, l)) lines.push_back(l); }
    std::vector<IniKey> keys = Keys(s);
    std::vector<bool> done(keys.size(), false);
    int waterStart = -1, waterEnd = -1;
    for (int i = 0; i < (int)lines.size(); ++i)
    {
        std::string l = lines[i];
        if (!l.empty() && l.back() == '\r') l.pop_back();
        if (!l.empty() && l[0] == '[')
        {
            if (waterStart >= 0 && waterEnd < 0) waterEnd = i;
            if (l.rfind("[water]", 0) == 0) waterStart = i;
            continue;
        }
        if (waterStart < 0 || waterEnd >= 0 || l.empty() || l[0] == ';') continue;
        size_t eq = l.find('=');
        if (eq == std::string::npos) continue;
        std::string k = l.substr(0, eq);
        while (!k.empty() && (k.back() == ' ' || k.back() == '\t')) k.pop_back();
        for (size_t j = 0; j < keys.size(); ++j)
        {
            if (k == keys[j].key)
            {
                lines[i] = FormatKey(keys[j]) + "\r";
                done[j] = true;
            }
        }
    }
    if (waterStart < 0)
    {
        return "no [water] section in the game's mgsvcs.ini";
    }
    if (waterEnd < 0) waterEnd = (int)lines.size();
    std::vector<std::string> add;
    add.push_back("preset = 2\r");   // Custom: the sliders (not the Performance / Quality preset)
    for (size_t j = 0; j < keys.size(); ++j) if (!done[j]) add.push_back(FormatKey(keys[j]) + "\r");
    lines.insert(lines.begin() + waterEnd, add.begin(), add.end());
    std::ofstream o(kGameIni, std::ios::binary);
    for (auto& l : lines) o << l << "\n";
    return "written to the game's mgsvcs.ini (backup: mgsvcs.ini.bak_ocean_lab); start the game to see it";
}

// the frame (R8G8B8A8, panel not included) as a 24-bit BMP
static std::string SaveShot(ID3D11Texture2D* src, const std::string& path)
{
    D3D11_TEXTURE2D_DESC td;
    src->GetDesc(&td);
    td.BindFlags = 0; td.Usage = D3D11_USAGE_STAGING; td.CPUAccessFlags = D3D11_CPU_ACCESS_READ; td.MiscFlags = 0;
    ID3D11Texture2D* st = nullptr;
    if (FAILED(g_dev->CreateTexture2D(&td, nullptr, &st)))
    {
        return "screenshot failed";
    }
    g_ctx->CopyResource(st, src);
    D3D11_MAPPED_SUBRESOURCE m;
    g_ctx->Map(st, 0, D3D11_MAP_READ, 0, &m);
    UINT rowBytes = (td.Width * 3 + 3) & ~3u;
    std::vector<unsigned char> px(rowBytes * td.Height, 0);
    for (UINT y = 0; y < td.Height; ++y)
    {
        const unsigned char* s = (const unsigned char*)m.pData + (td.Height - 1 - y) * m.RowPitch;
        for (UINT x = 0; x < td.Width; ++x)
        {
            px[y * rowBytes + x * 3 + 0] = s[x * 4 + 2];
            px[y * rowBytes + x * 3 + 1] = s[x * 4 + 1];
            px[y * rowBytes + x * 3 + 2] = s[x * 4 + 0];
        }
    }
    g_ctx->Unmap(st, 0);
    st->Release();
    BITMAPFILEHEADER fh = {};
    BITMAPINFOHEADER ih = {};
    fh.bfType = 0x4d42; fh.bfOffBits = sizeof(fh) + sizeof(ih); fh.bfSize = fh.bfOffBits + (DWORD)px.size();
    ih.biSize = sizeof(ih); ih.biWidth = td.Width; ih.biHeight = td.Height; ih.biPlanes = 1; ih.biBitCount = 24; ih.biSizeImage = (DWORD)px.size();
    std::ofstream f(path, std::ios::binary);
    if (!f)
    {
        return "screenshot failed: " + path;
    }
    f.write((const char*)&fh, sizeof(fh));
    f.write((const char*)&ih, sizeof(ih));
    f.write((const char*)px.data(), px.size());
    return "saved " + path;
}

#include "ocean2_godot.h"   // ocean v2: the GodotOceanWaves port (its own sim, shading, sky, fog, tone)
#include "leg_waves_sim.h"  // leg waves (ADR-0077): Crest's ripples + foam around the legs, ocean model 2 only

static ID3DBlob* LegCompile(const char* path, const char* target, const char* entry) { return Compile(path, target, nullptr, entry); }

// ------------------------------------------------------------------ the synthetic scene (sky, sea floor, struts, deck)
static const char* kSceneHlsl = R"(
cbuffer C : register(b0)
{
    float4 g_eye;      // xyz, w near plane
    float4 g_right;    // xyz, w 1/fx
    float4 g_up;       // xyz, w 1/fy
    float4 g_fwd;
    float4 g_sun;      // xyz sun direction
    float4 g_floor;    // x sea floor depth (m), y time
};
struct VO { float4 pos : SV_Position; float2 ndc : TEXCOORD0; };
VO vs(uint id : SV_VertexID)
{
    VO o;
    float2 uv = float2((id << 1) & 2, id & 2);
    o.pos = float4(uv * float2(2.0, -2.0) + float2(-1.0, 1.0), 0.0, 1.0);
    o.ndc = o.pos.xy;
    return o;
}
float3 Sky(float3 d)
{
    float el = max(d.y, 0.0);
    float az = atan2(d.z, d.x);
    float t = sqrt(el);
    float3 c = float3(0.75, 0.72, 0.68) * (1.0 - t) + float3(0.25, 0.42, 0.75) * t;
    float sd = max(dot(d, g_sun.xyz), 0.0);
    c += float3(0.25, 0.2, 0.1) * pow(sd, 64.0) + pow(sd, 2000.0) * 2.0;
    float band = 0.5 + 0.5 * sin(az * 7.0) * sin(el * 25.0 + 1.0);
    float cloud = saturate((band - 0.6) / 0.15);
    return lerp(c, float3(0.92, 0.92, 0.94), cloud);
}
// a box [lo, hi]: entry distance and the face normal, or -1
float Box(float3 o, float3 d, float3 lo, float3 hi, out float3 n)
{
    float3 inv = 1.0 / d;
    float3 t0 = (lo - o) * inv, t1 = (hi - o) * inv;
    float3 tmin = min(t0, t1), tmax = max(t0, t1);
    float tn = max(max(tmin.x, tmin.y), tmin.z), tf = min(min(tmax.x, tmax.y), tmax.z);
    n = 0.0;
    if (tn > tf || tf < 0.0 || tn < 0.0) return -1.0;
    n = tn == tmin.x ? float3(-sign(d.x), 0, 0) : (tn == tmin.y ? float3(0, -sign(d.y), 0) : float3(0, 0, -sign(d.z)));
    return tn;
}
struct PO { float4 c : SV_Target0; float d : SV_Target1; float depth : SV_Depth; };
PO ps(VO i)
{
    float3 dir = normalize(g_fwd.xyz + g_right.xyz * (i.ndc.x * g_right.w) + g_up.xyz * (i.ndc.y * g_up.w));
    float3 o = g_eye.xyz;
    float tBest = 1e9;
    float3 c = Sky(dir);
    float3 n = float3(0, 1, 0);
    float3 alb = 0.0;
    if (dir.y < 0.0)
    {
        float t = (-g_floor.x - o.y) / dir.y;
        if (t < tBest)
        {
            tBest = t;
            float3 p = o + dir * t;
            float chk = ((int(floor(p.x * 0.5)) ^ int(floor(p.z * 0.5))) & 1) ? 0.05 : 0.0;
            alb = float3(0.62 + chk, 0.55 + chk, 0.40 + chk);
            n = float3(0, 1, 0);
        }
    }
    // Mother-Base-like: four struts (8 x 8 m) from the floor to 22 m, a deck 22-24 m between them
    const float2 legs[4] = { float2(-20, 40), float2(20, 40), float2(-20, 80), float2(20, 80) };
    [unroll] for (int k = 0; k < 4; ++k)
    {
        float3 nb;
        float t = Box(o, dir, float3(legs[k].x - 4, -g_floor.x, legs[k].y - 4), float3(legs[k].x + 4, 22, legs[k].y + 4), nb);
        if (t > 0.0 && t < tBest) { tBest = t; n = nb; alb = float3(0.78, 0.42, 0.2); }
    }
    {
        float3 nb;
        float t = Box(o, dir, float3(-30, 22, 30), float3(30, 24, 90), nb);
        if (t > 0.0 && t < tBest) { tBest = t; n = nb; alb = float3(0.55, 0.55, 0.55); }
    }
    PO r;
    r.depth = 0.0;
    if (tBest < 1e8)
    {
        float3 p = o + dir * tBest;
        float ndl = saturate(dot(n, g_sun.xyz));
        c = alb * (0.35 + 0.75 * ndl);
        if (p.y < 0.6 && p.y > -0.3 && alb.r > 0.7) c *= 0.6;   // the wet band at the sea line
        float vz = dot(dir * tBest, g_fwd.xyz);
        r.depth = g_eye.w / vz;
    }
    r.c = float4(saturate(c), 1.0);
    r.d = r.depth;
    return r;
}
)";

// ------------------------------------------------------------------ window
static bool g_quit = false;
static LRESULT CALLBACK WndProc(HWND h, UINT m, WPARAM w, LPARAM l)
{
    if (ImGui_ImplWin32_WndProcHandler(h, m, w, l))
    {
        return 1;
    }
    if (m == WM_DESTROY)
    {
        g_quit = true;
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcA(h, m, w, l);
}

int main(int argc, char** argv)
{
    if (argc > 2)
    {
        W = (UINT)atoi(argv[1]);
        H = (UINT)atoi(argv[2]);
    }
    WNDCLASSA wc = {};
    wc.lpfnWndProc = WndProc;
    wc.hInstance = GetModuleHandleA(nullptr);
    wc.lpszClassName = "OceanLab";
    wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
    RegisterClassA(&wc);
    RECT rc = { 0, 0, (LONG)W, (LONG)H };
    AdjustWindowRect(&rc, WS_OVERLAPPEDWINDOW & ~WS_THICKFRAME & ~WS_MAXIMIZEBOX, FALSE);
    HWND hwnd = CreateWindowA("OceanLab", "Ocean lab - the game's sea, live", WS_OVERLAPPEDWINDOW & ~WS_THICKFRAME & ~WS_MAXIMIZEBOX,
        CW_USEDEFAULT, CW_USEDEFAULT, rc.right - rc.left, rc.bottom - rc.top, nullptr, nullptr, wc.hInstance, nullptr);
    ShowWindow(hwnd, SW_SHOW);

    // the adapter with the most video memory (the RTX on a laptop, like the game)
    IDXGIFactory1* fac = nullptr;
    CreateDXGIFactory1(__uuidof(IDXGIFactory1), (void**)&fac);
    IDXGIAdapter1* best = nullptr;
    SIZE_T bestMem = 0;
    for (UINT i = 0;; ++i)
    {
        IDXGIAdapter1* a = nullptr;
        if (fac->EnumAdapters1(i, &a) != S_OK) break;
        DXGI_ADAPTER_DESC1 d;
        a->GetDesc1(&d);
        if (d.DedicatedVideoMemory > bestMem) { bestMem = d.DedicatedVideoMemory; if (best) best->Release(); best = a; } else a->Release();
    }
    DXGI_SWAP_CHAIN_DESC scd = {};
    scd.BufferCount = 2;
    scd.BufferDesc.Width = W; scd.BufferDesc.Height = H; scd.BufferDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    scd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    scd.OutputWindow = hwnd; scd.SampleDesc.Count = 1; scd.Windowed = TRUE; scd.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
    IDXGISwapChain* sc = nullptr;
    D3D_FEATURE_LEVEL fl = D3D_FEATURE_LEVEL_11_0;
    if (FAILED(D3D11CreateDeviceAndSwapChain(best, D3D_DRIVER_TYPE_UNKNOWN, nullptr, 0, &fl, 1, D3D11_SDK_VERSION, &scd, &sc, &g_dev, nullptr, &g_ctx)))
    {
        printf("no D3D11 device\n");
        return 1;
    }
    DXGI_ADAPTER_DESC1 ad;
    best->GetDesc1(&ad);
    char gpuName[128];
    WideCharToMultiByte(CP_UTF8, 0, ad.Description, -1, gpuName, sizeof(gpuName), nullptr, nullptr);
    ID3D11Texture2D* backTex = nullptr;
    sc->GetBuffer(0, __uuidof(ID3D11Texture2D), (void**)&backTex);
    ID3D11RenderTargetView* backRtv = nullptr;
    g_dev->CreateRenderTargetView(backTex, nullptr, &backRtv);

    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGui::GetIO().IniFilename = nullptr;
    ImGui::StyleColorsDark();
    ImGui_ImplWin32_Init(hwnd);
    ImGui_ImplDX11_Init(g_dev, g_ctx);

    // ---------------- the FFT (mgsvcs_water.h water_run_fft)
    D3D_SHADER_MACRO vert[2] = { { "MGSVCS_FFT_VERTICAL", "1" }, { nullptr, nullptr } };
    ID3D11ComputeShader *csInit, *csSpec, *csH, *csV, *csAsm;
    ID3DBlob* b;
    b = Compile("src\\shaders\\custom\\water_fft_init_cs.hlsl", "cs_5_0"); if (!b) return 1; g_dev->CreateComputeShader(b->GetBufferPointer(), b->GetBufferSize(), nullptr, &csInit);
    b = Compile("src\\shaders\\custom\\water_fft_spectrum_cs.hlsl", "cs_5_0"); if (!b) return 1; g_dev->CreateComputeShader(b->GetBufferPointer(), b->GetBufferSize(), nullptr, &csSpec);
    b = Compile("src\\shaders\\custom\\water_fft_cs.hlsl", "cs_5_0"); if (!b) return 1; g_dev->CreateComputeShader(b->GetBufferPointer(), b->GetBufferSize(), nullptr, &csH);
    b = Compile("src\\shaders\\custom\\water_fft_cs.hlsl", "cs_5_0", vert); if (!b) return 1; g_dev->CreateComputeShader(b->GetBufferPointer(), b->GetBufferSize(), nullptr, &csV);
    b = Compile("src\\shaders\\custom\\water_fft_assemble_cs.hlsl", "cs_5_0"); if (!b) return 1; g_dev->CreateComputeShader(b->GetBufferPointer(), b->GetBufferSize(), nullptr, &csAsm);
    Arr h0 = MakeArr(DXGI_FORMAT_R32G32B32A32_FLOAT, false), a0 = MakeArr(DXGI_FORMAT_R32G32B32A32_FLOAT, false),
        b0 = MakeArr(DXGI_FORMAT_R32G32B32A32_FLOAT, false), a1 = MakeArr(DXGI_FORMAT_R32G32B32A32_FLOAT, false),
        b1 = MakeArr(DXGI_FORMAT_R32G32B32A32_FLOAT, false), disp = MakeArr(DXGI_FORMAT_R16G16B16A16_FLOAT, true),
        slope = MakeArr(DXGI_FORMAT_R16G16B16A16_FLOAT, true), deriv = MakeArr(DXGI_FORMAT_R16G16B16A16_FLOAT, true);
    Arr foam[2] = { MakeArr(DXGI_FORMAT_R16G16B16A16_FLOAT, true), MakeArr(DXGI_FORMAT_R16G16B16A16_FLOAT, true) };
    { const FLOAT none[4] = { -1, -1, -1, -1 }; g_ctx->ClearUnorderedAccessViewFloat(foam[0].uav, none); g_ctx->ClearUnorderedAccessViewFloat(foam[1].uav, none); }
    ID3D11Buffer* fftCb = Cb(64 * 4);

    // ---------------- the sea's shaders, as the plugin compiles them
    // with the sea look compiled in (MGSVCS_SEA_LOOK, b11): the game builds them without it
    D3D_SHADER_MACRO look[2] = { { "MGSVCS_SEA_LOOK", "1" }, { nullptr, nullptr } };
    ID3DBlob* vsb = Compile("src\\shaders\\custom\\water_ocean_grid_vs.hlsl", "vs_5_0", look);
    ID3DBlob* psb = Compile("src\\shaders\\replacements\\a0f7776719426909-ps_replace.hlsl", "ps_5_0", look);
    ID3DBlob* pano0 = Compile("src\\shaders\\custom\\water_skypano_cs.hlsl", "cs_5_0");
    ID3DBlob* pano1 = Compile("src\\shaders\\custom\\water_skypano_cs.hlsl", "cs_5_0", nullptr, "rows_main");
    ID3DBlob* svs = CompileText(kSceneHlsl, "vs_5_0", "vs");
    ID3DBlob* sps = CompileText(kSceneHlsl, "ps_5_0", "ps");
    if (!vsb || !psb || !pano0 || !pano1 || !svs || !sps)
    {
        if (!getenv("OCEAN_LAB_FRAMES")) MessageBoxA(hwnd, "A shader did not compile: see the console. Run tests\\run_ocean_lab.bat from the repository.", "Ocean lab", MB_OK);
        return 1;
    }
    ID3D11VertexShader* oceanVs; g_dev->CreateVertexShader(vsb->GetBufferPointer(), vsb->GetBufferSize(), nullptr, &oceanVs);
    ID3D11PixelShader* oceanPs; g_dev->CreatePixelShader(psb->GetBufferPointer(), psb->GetBufferSize(), nullptr, &oceanPs);
    ID3D11ComputeShader* panoCs; g_dev->CreateComputeShader(pano0->GetBufferPointer(), pano0->GetBufferSize(), nullptr, &panoCs);
    ID3D11ComputeShader* rowsCs; g_dev->CreateComputeShader(pano1->GetBufferPointer(), pano1->GetBufferSize(), nullptr, &rowsCs);
    ID3D11VertexShader* sceneVs; g_dev->CreateVertexShader(svs->GetBufferPointer(), svs->GetBufferSize(), nullptr, &sceneVs);
    ID3D11PixelShader* scenePs; g_dev->CreatePixelShader(sps->GetBufferPointer(), sps->GetBufferSize(), nullptr, &scenePs);

    // ---------------- frame targets: the scene / sea colour, a copy of it (refraction, reflections), its depth (R32 + D32)
    auto makeTex = [&](DXGI_FORMAT fmt, UINT bind) {
        D3D11_TEXTURE2D_DESC td = {};
        td.Width = W; td.Height = H; td.MipLevels = 1; td.ArraySize = 1; td.Format = fmt; td.SampleDesc.Count = 1; td.BindFlags = bind;
        ID3D11Texture2D* t = nullptr;
        g_dev->CreateTexture2D(&td, nullptr, &t);
        return t;
    };
    ID3D11Texture2D* colTex = makeTex(DXGI_FORMAT_R8G8B8A8_UNORM, D3D11_BIND_RENDER_TARGET);
    ID3D11RenderTargetView* colRtv; g_dev->CreateRenderTargetView(colTex, nullptr, &colRtv);
    ID3D11Texture2D* copyTex = makeTex(DXGI_FORMAT_R8G8B8A8_UNORM, D3D11_BIND_SHADER_RESOURCE);
    ID3D11ShaderResourceView* copySrv; g_dev->CreateShaderResourceView(copyTex, nullptr, &copySrv);
    ID3D11Texture2D* depTex = makeTex(DXGI_FORMAT_R32_FLOAT, D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE);
    ID3D11RenderTargetView* depRtv; g_dev->CreateRenderTargetView(depTex, nullptr, &depRtv);
    ID3D11ShaderResourceView* depSrv; g_dev->CreateShaderResourceView(depTex, nullptr, &depSrv);
    ID3D11Texture2D* dsTex = makeTex(DXGI_FORMAT_D32_FLOAT, D3D11_BIND_DEPTH_STENCIL);
    ID3D11DepthStencilView* dsv; g_dev->CreateDepthStencilView(dsTex, nullptr, &dsv);

    // the sky map (water_skypano_cs.hlsl): 512 x 128, ping-pong, plus its rows
    D3D11_TEXTURE2D_DESC pd = {};
    pd.Width = 512; pd.Height = 128; pd.MipLevels = pd.ArraySize = 1; pd.Format = DXGI_FORMAT_R16G16B16A16_FLOAT; pd.SampleDesc.Count = 1;
    pd.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS;
    ID3D11Texture2D* panoT[2]; ID3D11ShaderResourceView* panoS[2]; ID3D11UnorderedAccessView* panoU[2];
    for (int i = 0; i < 2; ++i)
    {
        g_dev->CreateTexture2D(&pd, nullptr, &panoT[i]);
        g_dev->CreateShaderResourceView(panoT[i], nullptr, &panoS[i]);
        g_dev->CreateUnorderedAccessView(panoT[i], nullptr, &panoU[i]);
    }
    pd.Width = 1;
    ID3D11Texture2D* rowsT; ID3D11ShaderResourceView* rowsS; ID3D11UnorderedAccessView* rowsU;
    g_dev->CreateTexture2D(&pd, nullptr, &rowsT);
    g_dev->CreateShaderResourceView(rowsT, nullptr, &rowsS);
    g_dev->CreateUnorderedAccessView(rowsT, nullptr, &rowsU);
    ID3D11Buffer* panoCb = Cb(16);

    // Fox's inputs stood in for (the preview's: constants from the water_ocean_mb capture), everything lit, no fog
    std::vector<unsigned short> fog(512 * 256 * 4, 0);
    for (size_t i = 0; i < fog.size(); i += 4) fog[i + 3] = 0x3c00;   // half 1.0: no fog
    ID3D11ShaderResourceView* fogSrv = Tex2D(512, 256, DXGI_FORMAT_R16G16B16A16_FLOAT, fog.data(), 512 * 8);
    std::vector<float> sh(64 * 64, 0.0f);
    ID3D11ShaderResourceView* shadowSrv = Tex2D(64, 64, DXGI_FORMAT_R32_FLOAT, sh.data(), 64 * 4);
    std::vector<unsigned> flat(64 * 64, 0x80808080u);
    ID3D11ShaderResourceView* flatSrv = Tex2D(64, 64, DXGI_FORMAT_R8G8B8A8_UNORM, flat.data(), 64 * 4);
    std::vector<unsigned> noise(256 * 256);
    unsigned seed = 12345;
    for (auto& n : noise) { seed = seed * 1664525u + 1013904223u; unsigned v = (seed >> 24); n = 0xff000000u | (v << 16) | (((v * 7) & 255) << 8) | ((v * 13) & 255); }
    ID3D11ShaderResourceView* noiseSrv = Tex2D(256, 256, DXGI_FORMAT_R8G8B8A8_UNORM, noise.data(), 256 * 4);

    ID3D11SamplerState *sPoint, *sLinWrap, *sLinClamp, *sAniso, *sCmp;
    D3D11_SAMPLER_DESC sdsc = {};
    sdsc.Filter = D3D11_FILTER_MIN_MAG_MIP_POINT; sdsc.AddressU = sdsc.AddressV = sdsc.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP; sdsc.MaxLOD = D3D11_FLOAT32_MAX;
    g_dev->CreateSamplerState(&sdsc, &sPoint);
    sdsc.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR; g_dev->CreateSamplerState(&sdsc, &sLinClamp);
    sdsc.AddressU = sdsc.AddressV = sdsc.AddressW = D3D11_TEXTURE_ADDRESS_WRAP; g_dev->CreateSamplerState(&sdsc, &sLinWrap);
    sdsc.Filter = D3D11_FILTER_ANISOTROPIC; sdsc.MaxAnisotropy = 8; g_dev->CreateSamplerState(&sdsc, &sAniso);
    sdsc.Filter = D3D11_FILTER_COMPARISON_MIN_MAG_LINEAR_MIP_POINT; sdsc.ComparisonFunc = D3D11_COMPARISON_LESS;
    sdsc.AddressU = sdsc.AddressV = sdsc.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
    g_dev->CreateSamplerState(&sdsc, &sCmp);
    ID3D11SamplerState* smp[16] = {}; smp[9] = sPoint; smp[10] = sLinWrap; smp[11] = sLinClamp; smp[12] = sAniso; smp[15] = sCmp;

    D3D11_BLEND_DESC bdsc = {};
    bdsc.RenderTarget[0].BlendEnable = TRUE; bdsc.RenderTarget[0].SrcBlend = D3D11_BLEND_ONE; bdsc.RenderTarget[0].DestBlend = D3D11_BLEND_INV_SRC_ALPHA;
    bdsc.RenderTarget[0].BlendOp = D3D11_BLEND_OP_ADD; bdsc.RenderTarget[0].SrcBlendAlpha = D3D11_BLEND_ONE; bdsc.RenderTarget[0].DestBlendAlpha = D3D11_BLEND_INV_SRC_ALPHA;
    bdsc.RenderTarget[0].BlendOpAlpha = D3D11_BLEND_OP_ADD; bdsc.RenderTarget[0].RenderTargetWriteMask = 15;
    ID3D11BlendState* seaBlend; g_dev->CreateBlendState(&bdsc, &seaBlend);
    D3D11_DEPTH_STENCIL_DESC dsd = {}; dsd.DepthEnable = TRUE; dsd.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ALL; dsd.DepthFunc = D3D11_COMPARISON_GREATER_EQUAL;
    ID3D11DepthStencilState* seaDepth; g_dev->CreateDepthStencilState(&dsd, &seaDepth);
    dsd.DepthFunc = D3D11_COMPARISON_ALWAYS;
    ID3D11DepthStencilState* sceneDepth; g_dev->CreateDepthStencilState(&dsd, &sceneDepth);
    D3D11_RASTERIZER_DESC rsd = {}; rsd.FillMode = D3D11_FILL_SOLID; rsd.CullMode = D3D11_CULL_NONE; rsd.DepthClipEnable = TRUE;
    ID3D11RasterizerState* rs; g_dev->CreateRasterizerState(&rsd, &rs);
    rsd.FillMode = D3D11_FILL_WIREFRAME;
    ID3D11RasterizerState* rsWire; g_dev->CreateRasterizerState(&rsd, &rsWire);

    ID3D11Buffer* sceneCb = Cb(30 * 16);   // cPSScene / cVSScene
    ID3D11Buffer* sysCb = Cb(64);
    ID3D11Buffer* lightCb = Cb(11 * 16);
    ID3D11Buffer* matCb = Cb(8 * 16);
    ID3D11Buffer* objCb = Cb(13 * 16);
    ID3D11Buffer* waterCb = Cb(64 * 4);
    ID3D11Buffer* labCb = Cb(6 * 16);
    ID3D11Buffer* lookCb = Cb(6 * 16);
    // the game's v2 sea shaders (ocean model 2), compiled as the plugin compiles them
    ID3D11Buffer* o2Cb = Cb(16 * 16);   // the plugin's 15 rows + the leg waves' strengths (g_o2J)
    ID3D11VertexShader* o2Vs = nullptr;
    ID3D11PixelShader* o2Ps = nullptr;
    {
        ID3DBlob* vb = Compile("src\\shaders\\custom\\ocean2_grid_vs.hlsl", "vs_5_0");
        ID3DBlob* pb = Compile("src\\shaders\\custom\\ocean2_ps.hlsl", "ps_5_0");
        if (vb) g_dev->CreateVertexShader(vb->GetBufferPointer(), vb->GetBufferSize(), nullptr, &o2Vs);
        if (pb) g_dev->CreatePixelShader(pb->GetBufferPointer(), pb->GetBufferSize(), nullptr, &o2Ps);
    }
    { float light[11][4] = {}; g_ctx->UpdateSubresource(lightCb, 0, nullptr, light, 0, 0); }
    { float sys[4][4] = { { 0 }, { (float)W, (float)H, 0, 0 }, { (float)W, (float)H, 1.0f / W, 1.0f / H }, { 0 } }; g_ctx->UpdateSubresource(sysCb, 0, nullptr, sys, 0, 0); }

    // GPU timing (3 frames in flight)
    D3D11_QUERY_DESC qd = { D3D11_QUERY_TIMESTAMP_DISJOINT, 0 };
    ID3D11Query* qDis[3]; ID3D11Query* qT[3][3];
    for (int i = 0; i < 3; ++i)
    {
        g_dev->CreateQuery(&qd, &qDis[i]);
        D3D11_QUERY_DESC tq = { D3D11_QUERY_TIMESTAMP, 0 };
        for (int j = 0; j < 3; ++j) g_dev->CreateQuery(&tq, &qT[i][j]);
    }
    float msFft = 0.0f, msSea = 0.0f;

    // ---------------- settings, camera
    Settings s;
    bool fromGame = ReadGameIni(s);
    // ocean model: 0 = ours (to be archived), 1 = ocean v2, the GodotOceanWaves port (tests/ocean2_godot.h, built on first use)
    Ocean2Lab godot;
    bool godotInit = false;
    // leg waves (ADR-0077; model 2): OCEAN_LAB_LEGWAVES="on push impact_foam pinch_foam" (self-tests)
    LegWavesSim legw;
    bool legInit = false, legOk = false, legOn = false;
    float legNormal = 1.0f, legFoam = 1.0f, legHeight = 1.0f;
    if (const char* lw = getenv("OCEAN_LAB_LEGWAVES"))
    {
        int on = 0;
        sscanf_s(lw, "%d %f %f %f", &on, &legw.push, &legw.impactFoam, &legw.pinchFoam);
        legOn = on != 0;
    }
    int model = !getenv("OCEAN_LAB_MODEL") ? 0 : (strcmp(getenv("OCEAN_LAB_MODEL"), "godot") == 0 ? 1 : (strcmp(getenv("OCEAN_LAB_MODEL"), "game") == 0 ? 2 : 0));
    // OCEAN_LAB_SET="wind_speed=15;choppiness=1.5": INI keys over the game's values (self-tests)
    if (const char* ov = getenv("OCEAN_LAB_SET"))
    {
        std::stringstream ss(ov);
        std::string kv;
        std::vector<IniKey> keys = Keys(s);
        std::vector<IniKey> lk = LookKeys(s);
        keys.insert(keys.end(), lk.begin(), lk.end());
        while (std::getline(ss, kv, ';'))
        {
            size_t eq = kv.find('=');
            if (eq == std::string::npos) continue;
            for (auto& key : keys)
                if (kv.substr(0, eq) == key.key) { float v = (float)atof(kv.c_str() + eq + 1); if (key.f) *key.f = v; else *key.i = (int)v; }
            // the wave-shape values (lab only): wave_peak_wavelength = m (0 = off), wave_bands = 16 gains, comma separated
            if (kv.substr(0, eq) == "wave_peak_wavelength") { s.peakWl = (float)atof(kv.c_str() + eq + 1); s.peakSet = s.peakWl > 0.0f; }
            if (kv.substr(0, eq) == "wave_bands")
            {
                std::stringstream gs(kv.substr(eq + 1));
                std::string g;
                for (int i = 0; i < 16 && std::getline(gs, g, ','); ++i) s.gain[i] = (float)atof(g.c_str());
                s.bands = 1;
            }
        }
    }
    Settings startS = s;
    float sunEl = 30.0f, sunAz = 160.0f, floorDepth = 60.0f, timeScale = 1.0f;
    if (getenv("OCEAN_LAB_SUN")) sscanf_s(getenv("OCEAN_LAB_SUN"), "%f %f", &sunEl, &sunAz);   // self-test: "elevation azimuth"
    int debugView = 0;
    bool wire = false, vsync = true, paused = false, wantShot = false;
    if (getenv("OCEAN_LAB_FRAMES")) vsync = false;   // self-test: a hidden window's vsync can stall the frames
    int shotN = 0;
    // self-test camera / shot: OCEAN_LAB_CAM="x y z yaw pitch", OCEAN_LAB_SHOT=file.bmp (taken on the last frame)
    V3 eye = { 0, 26, 28 };   // the deck edge, looking out to sea
    float yaw = kPi, pitch = -0.3f;
    if (getenv("OCEAN_LAB_CAM")) sscanf_s(getenv("OCEAN_LAB_CAM"), "%f %f %f %f %f", &eye.x, &eye.y, &eye.z, &yaw, &pitch);
    std::string status = fromGame ? "settings read from the game's mgsvcs.ini" : "the game's INI was not found: the plugin's defaults";
    std::string hsText = "-";
    float simTime = 10.0f;
    LARGE_INTEGER qf, t0;
    QueryPerformanceFrequency(&qf);
    QueryPerformanceCounter(&t0);
    double lastT = 0.0, fpsAcc = 0.0;
    int fpsN = 0, frame = 0;
    float fps = 0.0f;
    bool panoValid = false;
    int panoCur = 0, ping = 0;
    float h0Key[27] = {};
    bool h0Valid = false;
    POINT lastMouse = {};
    bool dragging = false;
    ID3D11Texture2D* hsStage = nullptr;
    {
        D3D11_TEXTURE2D_DESC td = {};
        td.Width = N; td.Height = N; td.MipLevels = 1; td.ArraySize = 3; td.Format = DXGI_FORMAT_R16G16B16A16_FLOAT; td.SampleDesc.Count = 1;
        td.Usage = D3D11_USAGE_STAGING; td.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        g_dev->CreateTexture2D(&td, nullptr, &hsStage);
    }

    while (!g_quit)
    {
        MSG msg;
        while (PeekMessageA(&msg, nullptr, 0, 0, PM_REMOVE))
        {
            TranslateMessage(&msg);
            DispatchMessageA(&msg);
        }
        if (g_quit) break;
        LARGE_INTEGER tn;
        QueryPerformanceCounter(&tn);
        double now = (double)(tn.QuadPart - t0.QuadPart) / (double)qf.QuadPart;
        float dt = (float)fmin(now - lastT, 0.1);
        static float fixedDt = getenv("OCEAN_LAB_DT") ? (float)atof(getenv("OCEAN_LAB_DT")) : 0.0f;   // self-test: a fixed step (s)
        if (fixedDt > 0.0f) dt = fixedDt;
        lastT = now;
        fpsAcc += dt; ++fpsN;
        if (fpsAcc > 0.5) { fps = (float)(fpsN / fpsAcc); fpsAcc = 0.0; fpsN = 0; }
        if (!paused) simTime += dt * timeScale;

        ImGui_ImplDX11_NewFrame();
        ImGui_ImplWin32_NewFrame();
        ImGui::NewFrame();
        ImGuiIO& io = ImGui::GetIO();

        // ---- camera: right drag looks, WASD moves, Q / E down / up
        if (GetForegroundWindow() == hwnd)
        {
            POINT mp;
            GetCursorPos(&mp);
            bool rmb = (GetAsyncKeyState(VK_RBUTTON) & 0x8000) != 0;
            if (rmb && !io.WantCaptureMouse)
            {
                if (dragging)
                {
                    yaw += (mp.x - lastMouse.x) * 0.004f;
                    pitch = fminf(fmaxf(pitch - (mp.y - lastMouse.y) * 0.004f, -1.5f), 1.5f);
                }
                dragging = true;
            }
            else
            {
                dragging = false;
            }
            lastMouse = mp;
            if (!io.WantCaptureKeyboard)
            {
                V3 f = { sinf(yaw) * cosf(pitch), sinf(pitch), cosf(yaw) * cosf(pitch) };
                V3 r = Norm(Cross(V3{ 0, 1, 0 }, f));
                float sp = ((GetAsyncKeyState(VK_SHIFT) & 0x8000) ? 60.0f : 12.0f) * dt;
                if (GetAsyncKeyState('W') & 0x8000) eye = eye + f * sp;
                if (GetAsyncKeyState('S') & 0x8000) eye = eye - f * sp;
                if (GetAsyncKeyState('D') & 0x8000) eye = eye + r * sp;
                if (GetAsyncKeyState('A') & 0x8000) eye = eye - r * sp;
                if (GetAsyncKeyState('E') & 0x8000) eye.y += sp;
                if (GetAsyncKeyState('Q') & 0x8000) eye.y -= sp;
                eye.y = fmaxf(eye.y, 0.5f);
            }
        }

        // ---- the panel
        ImGui::SetNextWindowPos(ImVec2(10, 10), ImGuiCond_FirstUseEver);
        ImGui::SetNextWindowSize(ImVec2(470, (float)H - 20), ImGuiCond_FirstUseEver);
        // the spectrum per octave (chart) and its Hs (the sea look's crest amplitude = Hs / 2)
        float hsO[16], stO[16], hsCpu = 0.0f;
        OctaveChart(s, hsO, stO, hsCpu);
        // crest size: cascade 0's mip whose box spans the cutoff, and the crest amplitude of the octaves shorter than it
        float crestLod = 0.0f, crestAmp = 0.0f;
        if (s.crestSize > 0.0f)
        {
            crestLod = fminf(fmaxf(log2f(s.crestSize / (1000.0f / 256.0f)), 0.5f), 8.0f);
            double v = 0.0;
            for (int o = 0; o < 16; ++o)
            {
                float w = fminf(fmaxf(log2f(s.crestSize) - (o - 4.0f) + 0.5f, 0.0f), 1.0f);   // share of the octave below the cutoff
                v += w * (hsO[o] / 4.0) * (hsO[o] / 4.0);
            }
            crestAmp = 0.5f * 4.0f * (float)sqrt(v);
        }
        ImGui::Begin("Ocean lab");
        ImGui::Text("%.0f fps   GPU: FFT %.2f ms, sea %.2f ms", fps, msFft, msSea);
        ImGui::TextDisabled("%s", gpuName);
        ImGui::Text("Significant wave height now: %s", hsText.c_str());
        ImGui::TextWrapped("Right mouse: look. WASD: move, Q / E: down / up, Shift: fast. The sea is the game's (FFT, grid, sea shader).");
        if (ImGui::Button("Camera: deck (26 m)")) { eye = { 0, 26, 28 }; yaw = kPi; pitch = -0.3f; }
        ImGui::SameLine();
        if (ImGui::Button("Low, legs (3 m)")) { eye = { 0, 3, 0 }; yaw = 0.0f; pitch = -0.05f; }
        ImGui::SameLine();
        if (ImGui::Button("High (120 m)")) { eye = { 0, 120, -60 }; yaw = kPi; pitch = -0.5f; }
        ImGui::Checkbox("Vsync", &vsync);
        ImGui::SameLine();
        ImGui::Checkbox("Pause", &paused);
        ImGui::SameLine();
        ImGui::Checkbox("Wireframe", &wire);
        ImGui::SliderFloat("Time speed", &timeScale, 0.0f, 3.0f, "%.2f");
        {
            int was = model;
            ImGui::Combo("Ocean model", &model, "Ours (to be archived)\0GodotOceanWaves port (ocean v2)\0v2 with the game's shaders (Fox stand-in)\0");
            if (model >= 1 && was == 0)
            {
                // the demo's camera (main.tscn: 10 m up, looking +z, 10 deg down) and sun (10.5 deg up, ahead)
                eye = { 0, 10, -25 }; yaw = -0.087f; pitch = -0.1745f;
                sunEl = 10.5f; sunAz = 19.1f;
            }
        }
        if (model >= 1)
        {
            ImGui::TextWrapped("GodotOceanWaves (2Retr0, MIT): its wave sim, water shader, sky, fog and tone curve, ported. FFT ms = its wave sim, sea ms = sky + water.");
            ImGui::SliderFloat("Sun elevation##o2", &sunEl, 1.0f, 89.0f, "%.1f deg");
            ImGui::SliderFloat("Sun azimuth##o2", &sunAz, -180.0f, 180.0f, "%.1f deg");
            godot.Ui();
            if (model == 2 && ImGui::CollapsingHeader("Leg waves (ADR-0077, Crest)", ImGuiTreeNodeFlags_DefaultOpen))
            {
                ImGui::TextWrapped("Crest Ocean System 4 (MIT): ripples pushed out where the waves run past the legs, reflecting off "
                    "them, and foam that lingers. %s", legInit && !legOk ? "DID NOT START (see the console)" : "");
                ImGui::Checkbox("Leg waves", &legOn);
                ImGui::SliderFloat("Push (ripples from the legs)", &legw.push, 0.0f, 20.0f, "%.2f");
                ImGui::SliderFloat("Damping (1/s)", &legw.damping, 0.0f, 1.0f, "%.3f");
                ImGui::SliderFloat("Impact foam", &legw.impactFoam, 0.0f, 10.0f, "%.2f");
                ImGui::SliderFloat("Pinch foam", &legw.pinchFoam, 0.0f, 10.0f, "%.2f");
                ImGui::SliderFloat("Foam fade (1/s)", &legw.foamFade, 0.05f, 4.0f, "%.2f");
                ImGui::SliderFloat("Impact band (m)", &legw.impactBand, 0.25f, 4.0f, "%.2f");
                ImGui::SliderFloat("Sharp crests", &legw.horizDisp, 0.0f, 10.0f, "%.1f");
                ImGui::SliderFloat("Ripple height x", &legHeight, 0.0f, 4.0f, "%.2f");
                ImGui::SliderFloat("Ripple tilt x", &legNormal, 0.0f, 4.0f, "%.2f");
                ImGui::SliderFloat("Foam x", &legFoam, 0.0f, 4.0f, "%.2f");
                if (ImGui::Button("Reset ripples")) legw.Reset();
                ImGui::Text("wave speed %.2f m/s, %d steps this frame", legw.WaveSpeed(), legw.stepsLast);
            }
        }
        else
        {

        if (ImGui::CollapsingHeader("Waves", ImGuiTreeNodeFlags_DefaultOpen))
        {
            const char* cur = s.ocean < kOceanCount ? kOceans[s.ocean].name : "Custom (sliders)";
            if (ImGui::BeginCombo("Ocean", cur))
            {
                for (int i = 0; i <= kOceanCount; ++i)
                {
                    const char* n = i < kOceanCount ? kOceans[i].name : "Custom (sliders)";
                    if (ImGui::Selectable(n, s.ocean == i))
                    {
                        s.ocean = i;
                        ApplyOcean(s, i);
                    }
                }
                ImGui::EndCombo();
            }
            bool w3 = s.waves3d != 0;
            if (ImGui::Checkbox("3D waves (the grid moves)", &w3)) s.waves3d = w3 ? 1 : 0;
            bool ch = false;
            ch |= ImGui::SliderFloat("Wind speed (m/s)", &s.wind, 0.5f, 25.0f, "%.1f");
            ch |= ImGui::SliderFloat("Wind direction", &s.windDir, -180.0f, 180.0f, "%.0f deg");
            ch |= ImGui::SliderFloat("Fetch (km)", &s.fetch, 1.0f, 1000.0f, "%.0f");
            ch |= ImGui::SliderFloat("Directional spread", &s.spread, 1.0f, 30.0f, "%.1f");
            ch |= ImGui::SliderFloat("Swell height (m)", &s.swell, 0.0f, 5.0f, "%.2f");
            ch |= ImGui::SliderFloat("Swell period (s)", &s.swellPeriod, 5.0f, 20.0f, "%.1f");
            ch |= ImGui::SliderFloat("Swell direction (off wind)", &s.swellDir, -180.0f, 180.0f, "%.0f deg");
            if (ch) s.ocean = kOceanCount;
            ImGui::SliderFloat("Wave height", &s.height, 0.0f, 3.0f, "%.2f");
            ImGui::SliderFloat("Choppiness (sharp crests)", &s.chop, 0.0f, 2.0f, "%.2f");
            ImGui::SliderFloat("Waves fade out by (m)", &s.fadeEnd, 50.0f, 3000.0f, "%.0f");
            ImGui::SliderFloat("Fine ripples", &s.detail, 0.0f, 2.0f, "%.2f");
        }
        if (ImGui::CollapsingHeader("Wave shape (new, lab only)", ImGuiTreeNodeFlags_DefaultOpen))
        {
            float natWl = 2.0f * kPi * 9.81f / powf(NaturalPeakOmega(fmaxf(s.wind, 0.5f), s.fetch), 2.0f);
            ImGui::TextWrapped("Wind + fetch put the peak at %.0f m. Water Pro sets the peak directly (70 m default); Crest gives every octave its own slider.", natWl);
            bool pk = s.peakSet != 0;
            if (ImGui::Checkbox("Set the peak wavelength", &pk)) s.peakSet = pk ? 1 : 0;
            if (s.peakSet)
            {
                ImGui::SliderFloat("Peak wavelength (m)", &s.peakWl, 5.0f, 400.0f, "%.0f", ImGuiSliderFlags_Logarithmic);
            }
            bool bd = s.bands != 0;
            if (ImGui::Checkbox("Per-octave wave sliders", &bd)) s.bands = bd ? 1 : 0;
            if (s.bands)
            {
                for (int p = 0; p < kBandPresetCount; ++p)
                {
                    if (p > 0) ImGui::SameLine();
                    if (ImGui::SmallButton(kBandPresets[p].name)) memcpy(s.gain, kBandPresets[p].g, sizeof(s.gain));
                }
                ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(2, 2));
                float x0 = ImGui::GetCursorPosX();
                for (int i = 0; i < 16; ++i)
                {
                    if (i > 0) ImGui::SameLine();
                    ImGui::PushID(i);
                    ImGui::VSliderFloat("##g", ImVec2(19, 110), &s.gain[i], 0.0f, 4.0f, "");
                    if (ImGui::IsItemHovered() || ImGui::IsItemActive()) ImGui::SetTooltip("%s waves: x%.2f height", kBandNames[i], s.gain[i]);
                    ImGui::PopID();
                }
                // wavelength labels under every fourth slider (and the last)
                const int lab[5] = { 0, 4, 8, 12, 15 };
                for (int k = 0; k < 5; ++k)
                {
                    if (k > 0) ImGui::SameLine();
                    ImGui::SetCursorPosX(x0 + lab[k] * 21.0f - (k == 4 ? 8.0f : 0.0f));
                    ImGui::TextDisabled("%s", kBandNames[lab[k]]);
                }
                ImGui::PopStyleVar();
            }
            // where the height is: per octave, from the spectrum (CPU copy of the shader's)
            char ov[96];
            _snprintf_s(ov, sizeof(ov), _TRUNCATE, "height per octave (spectrum): Hs %.2f m", hsCpu);
            float mx = 0.0f;
            for (int i = 0; i < 16; ++i) mx = fmaxf(mx, hsO[i]);
            ImGui::PlotHistogram("##hs", hsO, 16, 0, ov, 0.0f, fmaxf(mx * 1.1f, 0.01f), ImVec2(16 * 21.0f, 60));
            float mxs = 0.0f;
            int steepest = 0;
            for (int i = 0; i < 16; ++i) if (stO[i] > mxs) { mxs = stO[i]; steepest = i; }
            _snprintf_s(ov, sizeof(ov), _TRUNCATE, "steepness per octave: steepest %s, 1:%.0f", kBandNames[steepest], mxs > 0 ? 1.0f / mxs : 0.0f);
            ImGui::PlotHistogram("##st", stO, 16, 0, ov, 0.0f, fmaxf(mxs * 1.1f, 1e-4f), ImVec2(16 * 21.0f, 60));
            ImGui::TextDisabled("Height = 4 x the octave's standard deviation; steepness = that / the octave's wavelength.");
        }
        if (ImGui::CollapsingHeader("Sea look (new, lab only)", ImGuiTreeNodeFlags_DefaultOpen))
        {
            if (ImGui::SmallButton("Off (the game now)")) { Settings d; LookCopy(s, d); }
            ImGui::SameLine();
            if (ImGui::SmallButton("Sea of Thieves-like")) LookSoT(s);
            ImGui::SliderFloat("Crest sharpness", &s.skew, 0.0f, 0.8f, "%.2f");
            ImGui::TextDisabled("Peaked crests, flat troughs (real waves; the FFT alone is symmetric).");
            ImGui::SliderFloat("Crest size (m)", &s.crestSize, 0.0f, 200.0f, s.crestSize > 0.0f ? "%.0f" : "whole wave");
            ImGui::TextWrapped("Glow and crest shading follow the waves shorter than this (the ones you see as individual crests), not the long swell under them.");
            ImGui::SliderFloat("Crest glow", &s.glow, 0.0f, 4.0f, "%.2f");
            if (s.glow > 0.0f)
            {
                ImGui::ColorEdit3("Glow colour", s.glowCol, ImGuiColorEditFlags_NoInputs);
                ImGui::SliderFloat("Glow starts at (crest height)", &s.crestStart, -1.0f, 1.5f, "%.2f");
                ImGui::SliderFloat("Full glow at (crest height)", &s.crestFull, -0.5f, 2.5f, "%.2f");
                ImGui::SliderFloat("Only the steep faces", &s.steepW, 0.0f, 1.0f, "%.2f");
                ImGui::SliderFloat("Sun-behind focus", &s.towardPow, 0.5f, 16.0f, "%.1f");
            }
            ImGui::SliderFloat("Water colour mix", &s.tintMix, 0.0f, 1.0f, "%.2f");
            if (s.tintMix > 0.0f)
            {
                ImGui::ColorEdit3("Water colour", s.tint, ImGuiColorEditFlags_NoInputs);
                ImGui::SliderFloat("Water colour brightness", &s.tintBright, 0.2f, 4.0f, "%.2f");
            }
            ImGui::SliderFloat("Reflection strength", &s.reflK, 0.1f, 1.0f, "%.2f");
            ImGui::SliderFloat("Darker troughs", &s.trough, 0.0f, 0.9f, "%.2f");
            ImGui::SliderFloat("Lighter crests", &s.crestLight, 0.0f, 2.0f, "%.2f");
            ImGui::SliderFloat("Sparkle cells per m", &s.sparkCells, 1.0f, 20.0f, "%.1f");
            ImGui::SliderFloat("Sparkle width", &s.sparkLobe, 0.25f, 10.0f, "%.2f", ImGuiSliderFlags_Logarithmic);
            ImGui::SliderFloat("Sparkle strength", &s.sparkK, 0.0f, 5.0f, "%.2f");
        }
        if (ImGui::CollapsingHeader("Look", ImGuiTreeNodeFlags_DefaultOpen))
        {
            ImGui::SliderFloat("Brightness", &s.intensity, 0.2f, 2.0f, "%.2f");
            bool b1 = s.ssr != 0, b2 = s.skyRefl != 0, b3 = s.physBody != 0;
            if (ImGui::Checkbox("Reflect nearby objects (SSR)", &b1)) s.ssr = b1;
            if (ImGui::Checkbox("Reflect the real sky", &b2)) s.skyRefl = b2;
            if (ImGui::Checkbox("Physical water colour", &b3)) s.physBody = b3;
            ImGui::SliderFloat("Refraction", &s.refraction, 0.0f, 3.0f, "%.2f");
            ImGui::SliderFloat("Clarity (m)", &s.clarity, 0.5f, 40.0f, "%.1f");
            ImGui::SliderFloat("Depth exaggeration", &s.depthScale, 1.0f, 6.0f, "%.1f");
            ImGui::SliderFloat("Water body brightness", &s.bodyBright, 0.2f, 5.0f, "%.2f");
            ImGui::SliderFloat("Subsurface glow", &s.sss, 0.0f, 4.0f, "%.2f");
            ImGui::SliderFloat("Sun specular", &s.spec, 0.0f, 4.0f, "%.2f");
            ImGui::SliderFloat("Glitter + aureole", &s.glitter, 0.0f, 4.0f, "%.2f");
            ImGui::SliderFloat("Caustics", &s.caustics, 0.0f, 3.0f, "%.2f");
        }
        if (ImGui::CollapsingHeader("Foam"))
        {
            ImGui::SliderFloat("Foam amount", &s.foam, 0.0f, 3.0f, "%.2f");
            ImGui::SliderFloat("Whitecap threshold", &s.foamBias, 0.0f, 1.2f, "%.2f");
            ImGui::SliderFloat("Foam lifetime (s)", &s.foamDecay, 0.1f, 10.0f, "%.1f");
            ImGui::SliderFloat("Foam sharpness (crest lines)", &s.foamSharp, 0.0f, 1.0f, "%.2f");
            ImGui::SliderFloat("Foam persistence (trails)", &s.foamPersist, 0.0f, 1.0f, "%.2f");
            ImGui::SliderFloat("Contact foam width (m)", &s.shore, 0.05f, 6.0f, "%.2f");
        }
        if (ImGui::CollapsingHeader("Sun and scene"))
        {
            ImGui::SliderFloat("Sun elevation", &sunEl, 1.0f, 89.0f, "%.0f deg");
            ImGui::SliderFloat("Sun azimuth", &sunAz, -180.0f, 180.0f, "%.0f deg");
            ImGui::SliderFloat("Sea floor depth (m)", &floorDepth, 2.0f, 200.0f, "%.0f");
            ImGui::Combo("Debug view", &debugView, "Final\0Normals\0Foam\0Reflection (red = SSR hit)\0Water transmittance\0Slope variance\0-\0-\0Sun shadow\0Reflection: sky visible / SSR\0Reflection chain links\0");
        }
        }   // model 0
        ImGui::Separator();
        if (ImGui::Button("Write to the game's INI"))
        {
            status = WriteGameIni(s);
        }
        ImGui::SameLine();
        bool copyPressed = ImGui::Button("Copy as INI text");
        if (copyPressed && model == 1)
        {
            ImGui::SetClipboardText(godot.SettingsText().c_str());
            status = "copied the ocean v2 settings (paste them to me)";
        }
        else if (copyPressed)
        {
            std::string t = "[water]\npreset = 2\n";
            for (auto& k : Keys(s)) t += FormatKey(k) + "\n";
            // the wave shape: the lab reads these back (OCEAN_LAB_SET); the game does not read them yet
            char wl[48];
            _snprintf_s(wl, sizeof(wl), _TRUNCATE, "wave_peak_wavelength = %.1f\n", s.peakSet ? s.peakWl : 0.0f);
            t += "; wave shape (ocean lab, not read by the game yet)\n";
            t += wl;
            if (s.bands)
            {
                t += "wave_bands = ";
                for (int i = 0; i < 16; ++i)
                {
                    _snprintf_s(wl, sizeof(wl), _TRUNCATE, i < 15 ? "%.2f," : "%.2f\n", s.gain[i]);
                    t += wl;
                }
            }
            t += "; sea look (ocean lab, not read by the game yet)\n";
            for (auto& k : LookKeys(s)) t += FormatKey(k) + "\n";
            ImGui::SetClipboardText(t.c_str());
            status = "copied: paste into the [water] section of mgsvcs.ini";
        }
        if (ImGui::Button("Screenshot (F12)") || ImGui::IsKeyPressed(ImGuiKey_F12, false)) wantShot = true;
        if (ImGui::Button("Back to the start values")) { s = startS; }
        ImGui::SameLine();
        if (ImGui::Button("Plugin defaults")) { s = Settings(); }
        ImGui::TextWrapped("%s", status.c_str());
        ImGui::TextDisabled("Write to the game's INI with the game closed (it saves its own menu values when it exits).");
        ImGui::End();

        // ---- camera matrices (reversed infinite Z, as Fox)
        V3 fwd = { sinf(yaw) * cosf(pitch), sinf(pitch), cosf(yaw) * cosf(pitch) };
        V3 right = Norm(Cross(V3{ 0, 1, 0 }, fwd));
        V3 up = Cross(fwd, right);
        float fovY = 55.0f * kPi / 180.0f, fy = 1.0f / tanf(fovY * 0.5f), fx = fy * H / W, zn = 0.1f;
        float view[4][4] = { { right.x, right.y, right.z, -Dot(right, eye) }, { up.x, up.y, up.z, -Dot(up, eye) },
            { fwd.x, fwd.y, fwd.z, -Dot(fwd, eye) }, { 0, 0, 0, 1 } };
        float proj[4][4] = { { fx, 0, 0, 0 }, { 0, fy, 0, 0 }, { 0, 0, 0, zn }, { 0, 0, 1, 0 } };
        float pv[4][4];
        for (int i = 0; i < 4; ++i) for (int j = 0; j < 4; ++j) { pv[i][j] = 0; for (int k = 0; k < 4; ++k) pv[i][j] += proj[i][k] * view[k][j]; }
        float scene[30][4] = {};
        memcpy(scene[0], pv, 64); memcpy(scene[4], proj, 64); memcpy(scene[8], view, 64);
        scene[14][3] = 0.5f; scene[15][3] = 1; scene[16][3] = 0.5f;   // shadow: everything at the centre of cascade 0 (lit)
        scene[20][0] = eye.x; scene[20][1] = eye.y; scene[20][2] = eye.z; scene[20][3] = 1;
        scene[21][2] = zn;
        scene[22][0] = (float)W; scene[22][1] = (float)H;
        scene[23][2] = 9.6342e-05f;
        scene[25][0] = 1.0f / log2f(4000.0f); scene[25][1] = 1;
        scene[29][0] = 2048;
        g_ctx->UpdateSubresource(sceneCb, 0, nullptr, scene, 0, 0);
        float se = sunEl * kPi / 180.0f, sa = sunAz * kPi / 180.0f;
        V3 sun = Norm(V3{ cosf(se) * sinf(sa), sinf(se), cosf(se) * cosf(sa) });
        // cPSMaterial (= cVSMaterial) from the capture, its sun direction replaced by the slider's
        float mat[8][4] = { { -0.5322f, -0.39915f, -23.4f, 1.75f }, { 0.8f, 0.6f, 1, 32 }, { 0.018f, 0.8f, 5, 2 }, { sun.x, sun.y, sun.z, 0 },
            { 4.8659f, 0.6f, 0.45333f, 0.60289f }, { 50, 220, 100, 0.55556f }, { 0.605f, 16.234f, 32.149f, 0 }, { 1812.6f, 1812.6f, 1812.6f, 0 } };
        g_ctx->UpdateSubresource(matCb, 0, nullptr, mat, 0, 0);
        float obj[13][4] = {};
        obj[4][0] = 1; obj[5][1] = 1; obj[6][2] = 1; obj[7][3] = 1;   // sea level 0
        obj[9][0] = sun.x; obj[9][1] = sun.y; obj[9][2] = sun.z;
        g_ctx->UpdateSubresource(objCb, 0, nullptr, obj, 0, 0);
        float lab[6][4] = { { eye.x, eye.y, eye.z, zn }, { right.x, right.y, right.z, 1.0f / fx }, { up.x, up.y, up.z, 1.0f / fy },
            { fwd.x, fwd.y, fwd.z, 0 }, { sun.x, sun.y, sun.z, 0 }, { floorDepth, simTime, 0, 0 } };
        g_ctx->UpdateSubresource(labCb, 0, nullptr, lab, 0, 0);

        static int shotAt = getenv("OCEAN_LAB_SHOT") && getenv("OCEAN_LAB_FRAMES") ? atoi(getenv("OCEAN_LAB_FRAMES")) - 1 : -1;
        if (frame == shotAt) wantShot = true;
        int qi = frame % 3;
        g_ctx->Begin(qDis[qi]);
        g_ctx->End(qT[qi][0]);

        if (model >= 1 && !godotInit)
        {
            godotInit = true;
            if (!godot.Init()) status = "ocean v2 did not start: " + godot.status;
        }
        if (model == 1)
        {
            if (!paused) godot.Update(dt);
            g_ctx->End(qT[qi][1]);
            godot.Render(colRtv, dsv, pv, view, eye, right, up, fwd, 1.0f / fx, 1.0f / fy, sun, wire, (float)W, (float)H);
        }
        else
        {
        if (model == 2 && !paused) godot.Update(dt);   // v2 waves, drawn below by the game's v2 shaders
        if (model == 2 && legOn)
        {
            if (!legInit)
            {
                legInit = true;
                legOk = legw.Init(g_dev, g_ctx, LegCompile);
                const float legs[16] = { -24, 36, -16, 44, 16, 36, 24, 44, -24, 76, -16, 84, 16, 76, 24, 84 };   // kSceneHlsl's struts
                legw.boxes.assign(legs, legs + 16);
            }
            if (legOk && !paused)
            {
                float gc[16][4] = {};
                godot.GameCb(gc);
                g_ctx->UpdateSubresource(o2Cb, 0, nullptr, gc, 0, 0);
                ID3D11ShaderResourceView* nv = nullptr;
                g_ctx->VSSetShaderResources(33, 1, &nv);
                g_ctx->PSSetShaderResources(33, 1, &nv);
                legw.Frame(dt, eye.x, eye.z, godot.dispSrv, o2Cb, smp[10]);
            }
        }
        // ---- 1. the scene: colour + depth (R32 for the sea shader, D32 for the depth test)
        {
            D3D11_VIEWPORT vp = { 0, 0, (float)W, (float)H, 0, 1 };
            g_ctx->RSSetViewports(1, &vp);
            g_ctx->RSSetState(rs);
            ID3D11RenderTargetView* rt[2] = { colRtv, depRtv };
            g_ctx->OMSetRenderTargets(2, rt, dsv);
            g_ctx->OMSetBlendState(nullptr, nullptr, 0xffffffff);
            g_ctx->OMSetDepthStencilState(sceneDepth, 0);
            g_ctx->IASetInputLayout(nullptr);
            g_ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
            g_ctx->VSSetShader(sceneVs, nullptr, 0);
            g_ctx->PSSetShader(scenePs, nullptr, 0);
            g_ctx->PSSetConstantBuffers(0, 1, &labCb);
            g_ctx->Draw(3, 0);
            ID3D11RenderTargetView* none[2] = {};
            g_ctx->OMSetRenderTargets(2, none, nullptr);
            g_ctx->CopyResource(copyTex, colTex);
        }

        // ---- 2. the FFT (water_run_fft)
        {
            float cb[64] = {};
            float dirRad = s.windDir * kPi / 180.0f;
            cb[0] = 1000.0f; cb[1] = 37.0f; cb[2] = 5.5f; cb[3] = 1337.0f;
            cb[4] = cosf(dirRad); cb[5] = sinf(dirRad); cb[6] = s.wind; cb[7] = s.fetch;
            cb[8] = 0.0f; cb[9] = 0.6f; cb[10] = 2.0f * kPi / 5.5f * 6.0f; cb[11] = 1e6f;
            cb[12] = s.spread; cb[13] = s.swell; cb[14] = 0.01f; cb[15] = 1.0f;
            cb[16] = simTime; cb[17] = 256.0f; cb[18] = paused ? 0.0f : dt * timeScale;
            cb[20] = s.height; cb[21] = s.chop; cb[22] = s.foamBias; cb[23] = s.foamDecay;
            cb[24] = s.foamPersist; cb[25] = s.foam > 0.0f ? 1.0f : 0.0f;
            cb[26] = 0.0f;   // our wind direction (not the game's)
            cb[27] = 0.3f;
            cb[28] = s.swellPeriod; cb[29] = s.swellDir;
            g_ctx->UpdateSubresource(fftCb, 0, nullptr, cb, 0, 0);
            g_ctx->CSSetConstantBuffers(13, 1, &fftCb);
            g_ctx->CSSetConstantBuffers(4, 1, &matCb);
            ID3D11UnorderedAccessView* nu[4] = {};
            ID3D11ShaderResourceView* ns[3] = {};
            for (int i = 0; i < 16; ++i) cb[32 + i] = s.gain[i];
            cb[48] = s.bands ? 1.0f : 0.0f;
            cb[49] = s.peakSet ? sqrtf(2.0f * kPi * 9.81f / fmaxf(s.peakWl, 1.0f)) : 0.0f;
            g_ctx->UpdateSubresource(fftCb, 0, nullptr, cb, 0, 0);
            float key[27] = { s.wind, s.windDir, s.fetch, s.spread, s.swell, 1.0f, s.swellPeriod, s.swellDir, cb[48], cb[49], s.peakWl };
            for (int i = 0; i < 16; ++i) key[11 + i] = s.bands ? s.gain[i] : 1.0f;
            if (!h0Valid || memcmp(key, h0Key, sizeof(key)) != 0)
            {
                g_ctx->CSSetShader(csInit, nullptr, 0);
                g_ctx->CSSetUnorderedAccessViews(0, 1, &h0.uav, nullptr);
                g_ctx->Dispatch(N / 8, N / 8, 3);
                g_ctx->CSSetUnorderedAccessViews(0, 4, nu, nullptr);
                memcpy(h0Key, key, sizeof(key));
                h0Valid = true;
            }
            { ID3D11UnorderedAccessView* u[2] = { a0.uav, b0.uav }; g_ctx->CSSetShader(csSpec, nullptr, 0); g_ctx->CSSetShaderResources(0, 1, &h0.srv); g_ctx->CSSetUnorderedAccessViews(0, 2, u, nullptr); g_ctx->Dispatch(N / 8, N / 8, 3); g_ctx->CSSetUnorderedAccessViews(0, 4, nu, nullptr); g_ctx->CSSetShaderResources(0, 3, ns); }
            { ID3D11ShaderResourceView* sr[2] = { a0.srv, b0.srv }; ID3D11UnorderedAccessView* u[2] = { a1.uav, b1.uav }; g_ctx->CSSetShader(csH, nullptr, 0); g_ctx->CSSetShaderResources(0, 2, sr); g_ctx->CSSetUnorderedAccessViews(0, 2, u, nullptr); g_ctx->Dispatch(1, N, 3); g_ctx->CSSetUnorderedAccessViews(0, 4, nu, nullptr); g_ctx->CSSetShaderResources(0, 3, ns); }
            { ID3D11ShaderResourceView* sr[2] = { a1.srv, b1.srv }; ID3D11UnorderedAccessView* u[2] = { a0.uav, b0.uav }; g_ctx->CSSetShader(csV, nullptr, 0); g_ctx->CSSetShaderResources(0, 2, sr); g_ctx->CSSetUnorderedAccessViews(0, 2, u, nullptr); g_ctx->Dispatch(1, N, 3); g_ctx->CSSetUnorderedAccessViews(0, 4, nu, nullptr); g_ctx->CSSetShaderResources(0, 3, ns); }
            { ID3D11ShaderResourceView* sr[3] = { a0.srv, b0.srv, foam[ping].srv }; ID3D11UnorderedAccessView* u[4] = { disp.uav, slope.uav, foam[ping ^ 1].uav, deriv.uav }; g_ctx->CSSetShader(csAsm, nullptr, 0); g_ctx->CSSetShaderResources(0, 3, sr); g_ctx->CSSetUnorderedAccessViews(0, 4, u, nullptr); g_ctx->Dispatch(N / 8, N / 8, 3); g_ctx->CSSetUnorderedAccessViews(0, 4, nu, nullptr); g_ctx->CSSetShaderResources(0, 3, ns); ping ^= 1; }
            g_ctx->GenerateMips(disp.srv);
            g_ctx->GenerateMips(slope.srv);
            g_ctx->GenerateMips(deriv.srv);
            g_ctx->GenerateMips(foam[ping].srv);
        }
        g_ctx->End(qT[qi][1]);

        // ---- 3. the sky map from the frame copy (water_sky_pano)
        if (s.skyRefl)
        {
            float pc[4] = { 0.25f, 1.0f / 3600.0f, panoValid ? 0.0f : 1.0f, 0.0f };
            g_ctx->UpdateSubresource(panoCb, 0, nullptr, pc, 0, 0);
            int prev = panoCur, next = 1 - panoCur;
            ID3D11Buffer* cbs[11] = {}; cbs[0] = sysCb; cbs[2] = sceneCb; cbs[10] = panoCb;
            g_ctx->CSSetConstantBuffers(0, 11, cbs);
            ID3D11ShaderResourceView* in[3] = { copySrv, depSrv, panoS[prev] };
            g_ctx->CSSetShader(panoCs, nullptr, 0);
            g_ctx->CSSetShaderResources(0, 3, in);
            g_ctx->CSSetSamplers(0, 1, &sLinClamp);
            g_ctx->CSSetUnorderedAccessViews(0, 1, &panoU[next], nullptr);
            g_ctx->Dispatch(512 / 8, 128 / 8, 1);
            ID3D11UnorderedAccessView* nu = nullptr;
            ID3D11ShaderResourceView* ns[3] = {};
            g_ctx->CSSetUnorderedAccessViews(0, 1, &nu, nullptr);
            g_ctx->CSSetShaderResources(0, 3, ns);
            g_ctx->CSSetShader(rowsCs, nullptr, 0);
            g_ctx->CSSetShaderResources(0, 1, &panoS[next]);
            g_ctx->CSSetUnorderedAccessViews(0, 1, &rowsU, nullptr);
            g_ctx->Dispatch(1, 1, 1);
            g_ctx->CSSetUnorderedAccessViews(0, 1, &nu, nullptr);
            g_ctx->CSSetShaderResources(0, 3, ns);
            panoCur = next;
            panoValid = true;
        }

        // ---- 4. the sea (water_fill_params + the grid draw)
        {
            float p[64] = {};
            p[0] = 31.0f; p[1] = fmodf(simTime, 256.0f); p[2] = (float)debugView; p[3] = s.intensity;
            p[4] = s.height; p[5] = s.chop; p[6] = s.detail; p[7] = (float)s.waves3d;
            p[8] = (float)s.ssr; p[9] = s.refraction; p[10] = s.foam; p[11] = s.sss;
            p[12] = s.glitter; p[13] = s.clarity; p[14] = s.shore; p[15] = s.spec;
            p[16] = 1000.0f; p[17] = 37.0f; p[18] = 5.5f; p[19] = s.fadeEnd;
            p[21] = s.caustics; p[23] = 64.0f; p[28] = (float)frame; p[29] = 1.0f; p[30] = 1.0f;
            p[41] = s.foamSharp;
            p[53] = s.depthScale;   // ocean present, value = depth exaggeration
            p[56] = s.absorb[0]; p[57] = s.absorb[1]; p[58] = s.absorb[2]; p[59] = (float)s.physBody;
            p[60] = s.scatter[0]; p[61] = s.scatter[1]; p[62] = s.scatter[2]; p[63] = s.bodyBright;
            g_ctx->UpdateSubresource(waterCb, 0, nullptr, p, 0, 0);
            float lk[6][4] = { { s.glow, s.crestStart, s.crestFull, s.towardPow }, { s.glowCol[0], s.glowCol[1], s.glowCol[2], s.steepW },
                { s.tint[0], s.tint[1], s.tint[2], s.tintMix }, { s.tintBright, s.trough, s.crestLight, hsCpu },
                { s.sparkCells, s.sparkLobe, s.sparkK, s.skew }, { s.reflK, crestLod, crestAmp, 0.0f } };
            g_ctx->UpdateSubresource(lookCb, 0, nullptr, lk, 0, 0);
            if (model == 2)
            {
                float gc[16][4] = {};
                godot.GameCb(gc);
                if (legOn && legOk) legw.DrawCb(&gc[14], 1.0f, legNormal, legFoam, legHeight);
                g_ctx->UpdateSubresource(o2Cb, 0, nullptr, gc, 0, 0);
            }
            ID3D11Buffer* b11 = model == 2 ? o2Cb : lookCb;
            ID3D11Buffer* vsCbs[13] = {}; vsCbs[2] = sceneCb; vsCbs[4] = matCb; vsCbs[5] = objCb; vsCbs[11] = b11; vsCbs[12] = waterCb;
            g_ctx->VSSetConstantBuffers(0, 13, vsCbs);
            ID3D11Buffer* psCbs[13] = {}; psCbs[0] = sysCb; psCbs[2] = sceneCb; psCbs[3] = lightCb; psCbs[4] = matCb; psCbs[5] = objCb; psCbs[11] = b11; psCbs[12] = waterCb;
            g_ctx->PSSetConstantBuffers(0, 13, psCbs);
            g_ctx->VSSetShaderResources(21, 1, model == 2 ? &godot.dispSrv : &disp.srv);
            g_ctx->VSSetSamplers(0, 16, smp);
            g_ctx->PSSetSamplers(0, 16, smp);
            ID3D11ShaderResourceView* srv[29] = {};
            srv[1] = flatSrv; srv[2] = noiseSrv; srv[3] = noiseSrv; srv[4] = flatSrv; srv[5] = noiseSrv;
            srv[12] = fogSrv; srv[13] = depSrv; srv[14] = shadowSrv;
            srv[20] = copySrv; srv[21] = disp.srv; srv[22] = slope.srv; srv[23] = foam[ping].srv; srv[26] = deriv.srv;
            srv[27] = (s.skyRefl && panoValid) ? panoS[panoCur] : nullptr;
            srv[28] = (s.skyRefl && panoValid) ? rowsS : nullptr;
            g_ctx->PSSetShaderResources(0, 29, srv);
            if (model == 2) { g_ctx->PSSetShaderResources(31, 1, &godot.normSrv); g_ctx->PSSetShaderResources(32, 1, &godot.dispSrv); }
            if (model == 2 && legOn && legOk) { g_ctx->VSSetShaderResources(33, 1, &legw.out.srv); g_ctx->PSSetShaderResources(33, 1, &legw.out.srv); }
            g_ctx->RSSetState(wire ? rsWire : rs);
            g_ctx->OMSetRenderTargets(1, &colRtv, dsv);
            float bf[4] = {};
            g_ctx->OMSetBlendState(seaBlend, bf, 0xffffffff);
            g_ctx->OMSetDepthStencilState(seaDepth, 0);
            g_ctx->IASetInputLayout(nullptr);
            g_ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
            g_ctx->VSSetShader(model == 2 && o2Vs ? o2Vs : oceanVs, nullptr, 0);
            g_ctx->PSSetShader(model == 2 && o2Ps ? o2Ps : oceanPs, nullptr, 0);
            g_ctx->Draw((200u - 1u) * 192u * 6u, 0);
            ID3D11ShaderResourceView* nsrv[34] = {};
            g_ctx->PSSetShaderResources(0, 34, nsrv);
            ID3D11ShaderResourceView* nv = nullptr;
            g_ctx->VSSetShaderResources(21, 1, &nv);
            g_ctx->VSSetShaderResources(33, 1, &nv);
            g_ctx->RSSetState(rs);
        }
        }   // model 0
        g_ctx->End(qT[qi][2]);
        g_ctx->End(qDis[qi]);

        // ---- 5. to the window, the panel over it
        if (wantShot)
        {
            char name[64];
            _snprintf_s(name, sizeof(name), _TRUNCATE, "build\\ocean_lab\\shot_%03d.bmp", shotN++);
            status = SaveShot(colTex, getenv("OCEAN_LAB_SHOT") ? getenv("OCEAN_LAB_SHOT") : name);
            wantShot = false;
        }
        g_ctx->CopyResource(backTex, colTex);
        g_ctx->OMSetRenderTargets(1, &backRtv, nullptr);
        ImGui::Render();
        ImGui_ImplDX11_RenderDrawData(ImGui::GetDrawData());
        if (getenv("OCEAN_LAB_SHOTUI") && frame == shotAt) SaveShot(backTex, getenv("OCEAN_LAB_SHOTUI"));   // self-test: with the panel
        sc->Present(vsync ? 1 : 0, 0);

        // ---- self-test (OCEAN_LAB_DUMP=prefix): cascade 0's height (mip 0) at frames 100 and 101 + the simulation time, so the
        // direction the waves travel can be measured (tools: phase of the cross-spectrum)
        if (getenv("OCEAN_LAB_DUMP") && (frame == 100 || frame == 101))
        {
            ID3D11Texture2D* src = model >= 1 ? godot.dispTex : disp.tex;
            D3D11_TEXTURE2D_DESC td;
            src->GetDesc(&td);
            UINT mips = td.MipLevels;
            td.ArraySize = 1; td.MipLevels = 1; td.BindFlags = 0; td.MiscFlags = 0; td.Usage = D3D11_USAGE_STAGING; td.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
            ID3D11Texture2D* st = nullptr;
            g_dev->CreateTexture2D(&td, nullptr, &st);
            g_ctx->CopySubresourceRegion(st, 0, 0, 0, 0, src, D3D11CalcSubresource(0, 0, mips), nullptr);
            D3D11_MAPPED_SUBRESOURCE m;
            if (SUCCEEDED(g_ctx->Map(st, 0, D3D11_MAP_READ, 0, &m)))
            {
                char path[260];
                _snprintf_s(path, sizeof(path), _TRUNCATE, "%s_%d.bin", getenv("OCEAN_LAB_DUMP"), frame);
                FILE* f = nullptr;
                fopen_s(&f, path, "wb");
                if (f)
                {
                    float t = model >= 1 ? godot.c[0].time : simTime;
                    fwrite(&t, 4, 1, f);
                    fwrite(&td.Width, 4, 1, f);
                    for (UINT y = 0; y < td.Height; ++y) fwrite((const char*)m.pData + y * m.RowPitch, 8, td.Width, f);
                    fclose(f);
                }
                g_ctx->Unmap(st, 0);
            }
            st->Release();
        }
        // ---- the timings of two frames ago
        if (frame >= 2)
        {
            int pi = (frame - 2) % 3;
            D3D11_QUERY_DATA_TIMESTAMP_DISJOINT dd;
            UINT64 t[3];
            if (g_ctx->GetData(qDis[pi], &dd, sizeof(dd), 0) == S_OK && !dd.Disjoint && dd.Frequency &&
                g_ctx->GetData(qT[pi][0], &t[0], 8, 0) == S_OK && g_ctx->GetData(qT[pi][1], &t[1], 8, 0) == S_OK &&
                g_ctx->GetData(qT[pi][2], &t[2], 8, 0) == S_OK)
            {
                float a = (float)((t[1] - t[0]) * 1000.0 / dd.Frequency), c = (float)((t[2] - t[1]) * 1000.0 / dd.Frequency);
                msFft = msFft * 0.9f + a * 0.1f;
                msSea = msSea * 0.9f + c * 0.1f;
            }
        }
        // ---- significant wave height: 4 x the standard deviation of the summed cascades' height (every ~1 s)
        if (frame % 60 == 30)
        {
            D3D11_TEXTURE2D_DESC dsc;
            disp.tex->GetDesc(&dsc);
            for (int c = 0; c < 3; ++c)
                g_ctx->CopySubresourceRegion(hsStage, D3D11CalcSubresource(0, c, 1), 0, 0, 0, disp.tex, D3D11CalcSubresource(0, c, dsc.MipLevels), nullptr);
            D3D11_MAPPED_SUBRESOURCE m[3];
            double sum = 0.0, sum2 = 0.0;
            bool ok = true;
            for (int c = 0; c < 3; ++c) ok = ok && SUCCEEDED(g_ctx->Map(hsStage, D3D11CalcSubresource(0, c, 1), D3D11_MAP_READ, 0, &m[c]));
            if (ok)
            {
                auto h2f = [](unsigned short h) { unsigned e = (h >> 10) & 31, f = h & 1023; float v = e == 0 ? f / 1024.0f * powf(2.0f, -14.0f) : (1 + f / 1024.0f) * powf(2.0f, (float)e - 15.0f); return (h & 0x8000) ? -v : v; };
                for (UINT y = 0; y < N; ++y)
                    for (UINT x = 0; x < N; ++x)
                    {
                        double hgt = 0.0;
                        for (int c = 0; c < 3; ++c) hgt += h2f(((const unsigned short*)((const char*)m[c].pData + y * m[c].RowPitch))[x * 4 + 1]);
                        sum += hgt; sum2 += hgt * hgt;
                    }
                double n = (double)N * N, var = sum2 / n - (sum / n) * (sum / n);
                char buf[64];
                _snprintf_s(buf, sizeof(buf), _TRUNCATE, "%.2f m", 4.0 * sqrt(fmax(var, 0.0)));
                hsText = buf;
            }
            for (int c = 0; c < 3; ++c) if (ok) g_ctx->Unmap(hsStage, D3D11CalcSubresource(0, c, 1));
        }
        ++frame;
        // self-test (OCEAN_LAB_FRAMES=n): quit after n frames, print what the panel shows
        static int quitAt = getenv("OCEAN_LAB_FRAMES") ? atoi(getenv("OCEAN_LAB_FRAMES")) : 0;
        if (quitAt > 0 && frame >= quitAt)
        {
            if (getenv("OCEAN_LAB_O2DEBUG") && godotInit) godot.DebugStats();
            if (model == 1) { char hb[32]; _snprintf_s(hb, sizeof(hb), _TRUNCATE, "%.2f m (v2)", godot.hs); hsText = hb; }
            printf("ocean lab self-test: %d frames, %.0f fps, FFT %.2f ms, sea %.2f ms, Hs %s, %s\n", frame, fps, msFft, msSea, hsText.c_str(), status.c_str());
            break;
        }
    }
    ImGui_ImplDX11_Shutdown();
    ImGui_ImplWin32_Shutdown();
    ImGui::DestroyContext();
    return 0;
}
