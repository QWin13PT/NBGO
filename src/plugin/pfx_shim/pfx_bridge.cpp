// The bridge (pfx_bridge.hpp): our hooks -> the vendored Phantom FX ray-tracing core.
#include "pfx_bridge.hpp"

#include "atmosphere.hpp"
#include "device_check.hpp"
#include "draw_distance.hpp"
#include "engine_scene.hpp"
#include "frame_rate.hpp"
#include "fxaa.hpp"
#include "game_loop.hpp"
#include "motion_blur.hpp"
#include "render_scale.hpp"
#include "ui_redirect.hpp"
#include "upscaler.hpp"
#include "global_illumination.hpp"
#include "indirect_light.hpp"
#include "local_lights.hpp"
#include "log.hpp"
#include "performance.hpp"
#include "shader_bytecode.hpp"
#include "sun_movement.hpp"

#include <MinHook.h>
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <shared_mutex>
#include <string>
#include <unordered_map>
#include <vector>

namespace
{
std::atomic<pfxb::LogSink> sink{};
std::mutex specularMutex;
Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> specular;

// Fox's passes the ray tracing hears of, by their DXBC checksums (Phantom FX e4af1ef, src/indirect_light.cpp GameShaders).
enum class Role : std::uint8_t
{
    SkyLight, Upscale, Sun, SunShadowMap, SkySpecular, Resolve
};
struct GameShader
{
    Role role;
    const char* checksum;
};
constexpr GameShader GameShaders[]{
    {Role::SkyLight, "ac49de83da6ebb80336de04c4ef7d022"},      // SSLighting2_SH_SkyLight_Encode
    {Role::Upscale, "1314ac1eb31bb06b4e972fdc2c24ccbf"},       // BilateralUpscale2x2
    {Role::Resolve, "00a609370c2e8b47a645263f91f6d3e8"},       // DR_VolFog_TppTonemap
    {Role::Resolve, "79c001e295254d8a749e41d1d7e49de7"},       // DR_VolFog_TppTonemap_MD
    {Role::Resolve, "9a4abc815afc5f121572d695f07af5af"},       // DR_TonemapRainFilter
    {Role::Resolve, "47f52852eaccaa83c25745ce790a212c"},       // DR_TonemapRainFilter_NoIR
    {Role::Resolve, "df87979884e90877ee0337c13e01664f"},       // DeferredRendering
    {Role::Resolve, "322890810465ee05f4895bc69e80a187"},       // DeferredRendering_VolFog
    {Role::Resolve, "47256d38f45b59b6c46cf32bf29564f0"},       // DeferredRenderingTone
    {Role::Resolve, "86a042757928c965fff1c016647c4dfa"},       // DeferredRenderingTone_GVFog
    {Role::Resolve, "586e33bca62435478f23154da9e25187"},       // DeferredRenderingFilmic
    {Role::Resolve, "504b446c3e795d75e6adcd6753c11d12"},       // DeferredRenderingFilmic_VolFog
    {Role::SunShadowMap, "56ed4db892a7940f038146eeb0df0d30"},  // SunLight_DL_CS_ES
    {Role::Sun, "92726e8d231c8ed85f0db90400ef2258"},           // SunLight_DL_ES
    {Role::SunShadowMap, "7e5c2fc99c9d84ddd32df4e789e7082a"},  // SunLight_DL_CS (rain)
    {Role::Sun, "853f56a63e5bc66e6ee301c85ebfeaa8"},           // SunLight_DL (rain)
    {Role::SkySpecular, "367e8f6128befd48f2840ab3d6ed19b4"},   // SunLight_ES (indoors)
};
constexpr UINT NormalSlot = 0, SpecularSlot = 1, DepthSlot = 2, AlbedoSlot = 8;
std::shared_mutex roleMutex;
std::unordered_map<IUnknown*, Role> roles;
std::vector<Microsoft::WRL::ComPtr<IUnknown>> roleOwners;   // held, so a released shader's address is never reused for a role
std::atomic<unsigned> noteCounts[6]{};
std::atomic<bool> lightsWanted{};   // am. 15: the ray-traced lamps are on (configure)

// am. 16 step 2: their upscaler. Its applySettings configures their GI, lamps, frame rate and draw distance from one
// Settings, so while it runs every switch goes through it (apply below); without it, the modules are configured directly.
std::mutex settingsMutex;
phantom_fx::upscaler::Settings wanted;           // the whole of their settings, from our INI and menu
phantom_fx::upscaler::Diagnostics wantedDiagnostics;
bool rayTracingOn = false;                       // our rt4 = 1 (their GI, lamps and sun rays exist)
std::atomic<bool> upscalerOn{};                  // up_start ran: the upscaler is fed and configures the rest
// GammaControl (their upscaler.cpp Pass table): the frame's last pass, into the back buffer. The list holding it ends the
// frame for the upscaler (their present()), as their ReShade present event does after the HUD; it also gives the output size.
constexpr const char* GammaControlChecksum = "12790f061c5f1460aa40c264e4bc9f07";
std::shared_mutex gammaMutex;
std::unordered_map<IUnknown*, bool> gammaShaders;
std::vector<Microsoft::WRL::ComPtr<IUnknown>> gammaOwners;
std::mutex gammaListMutex;
std::unordered_map<std::uint64_t, bool> gammaByContext, gammaByList;
std::atomic<unsigned> gammaOnImmediate{};
// am. 16 step 3: the atmosphere, armed at start-up (the fog texture is made larger at its creation)
std::atomic<bool> atmoArmed{};
Microsoft::WRL::ComPtr<ID3D11DeviceContext> atmoImmediate;
// The game's fog texture once made larger, held so the address their module keeps is never reused for another resource
// (their glue tells it of destruction; ours does not see Release).
Microsoft::WRL::ComPtr<ID3D11Resource> heldFog;
std::mutex heldFogMutex;
// am. 17-18: the post trace, the DLSS input/output pictures and the fog atlas read-back. Off since 2026-10-27 (the fog fix is
// verified, DLSS is parked; the log had grown to 83 MB on a nearly full C:); true brings them back.
constexpr bool TraceDiagnostics = false;
// am. 18 diagnosis (the ground near black with their fog on, 2026-10-27): once a minute the fog atlas as the resolve reads it
// (copied at our frame end, after the frame's fill ran), read back without waiting: its transmittance (alpha) and in-scatter
// (rgb) logged and saved as mgsvcs_pfx/trace_fog_alpha.bmp / trace_fog_rgb.bmp. Immediate context only.
Microsoft::WRL::ComPtr<ID3D11Texture2D> fogStaging;
bool fogCopyPending = false;
unsigned long long fogDumpTick = 0;

// Call with settingsMutex held.
void applyLocked()
{
    namespace up = phantom_fx::upscaler;
    if (upscalerOn.load())
    {
        up::applySettings(wanted);
        up::applyDiagnostics(wantedDiagnostics);
        return;
    }
    phantom_fx::global_illumination::Options options;
    options.shadows = wanted.rayTracedShadows;
    options.enabled = wanted.globalIllumination;
    options.withShadowMap = wanted.vanillaShadowsWithRayTracing;
    options.sunSize = wanted.sunSize;
    options.lightPixelRays = wanted.globalIlluminationRays;
    options.debugShadows = wantedDiagnostics.debugView == up::ShadowRaysView;
    options.localLights = wanted.rayTracedLights;
    if (rayTracingOn)
    {
        phantom_fx::global_illumination::configure(options);
        phantom_fx::local_lights::configure({.enabled = wanted.rayTracedLights, .flashlightBrightness = wanted.flashlightBrightness});
    }
    // their upscaler.cpp configureAtmosphere, without the upscaler's enhancements switch
    if (atmoArmed.load())
        phantom_fx::atmosphere::configure({.volumetricFog = wanted.volumetricFog, .physical = wanted.atmosphereLook == up::AtmosphereLook::Physical,
            .haze = wanted.atmosphereHaze});
    phantom_fx::frame_rate::setUnlocked(wanted.unlockFps);
    // their upscaler.cpp configureDrawDistance: full detail stops at 7 x 7 (9 x 9 overruns a fixed table in the engine)
    if (wanted.drawDistance == up::DrawDistance::Extended)
        phantom_fx::draw_distance::configure({.fullDetail = 7, .coarse = 7, .coarsest = 7, .farDetail = true});
    else if (wanted.drawDistance == up::DrawDistance::Far)
        phantom_fx::draw_distance::configure({.fullDetail = 7, .coarse = 9, .coarsest = 9, .farDetail = true});
    else phantom_fx::draw_distance::configure({});
}
thread_local int inLights = 0;     // their lamp code draws through the context: our hooks see those draws again
std::atomic<pfxb::RawPsSet> rawPsSet{};

// Binds `shader` past our PSSetShader hook (its bind-time swaps would put our replacement back, and it tracks the binds).
void bindPs(ID3D11DeviceContext* context, ID3D11PixelShader* shader)
{
    if (const auto set = rawPsSet.load(std::memory_order_relaxed)) set(context, shader, nullptr, 0);
    else context->PSSetShader(shader, nullptr, 0);
}

// am. 15 diagnosis (lamps flashing, 10 % drawn without their shadow, some lost): where the lists holding lamp draws run
// against the frame's kick (the probe upscale's list) and its draw points (sun pass, sky specular, resolve). Our counts only;
// their code is untouched.
struct LampTrace
{
    unsigned lamps = 0;   // lamp draws their lamp code took
    bool kick = false, point = false;
};
std::mutex traceMutex;
std::unordered_map<std::uint64_t, LampTrace> traceByContext, traceByList;
// immediate context only (executing / present)
bool frameKick = false, framePoint = false;
unsigned frameLamps = 0, frameKicks = 0;
unsigned long long lampsBeforeKick = 0, lampsAfterKick = 0, listsBeforeKick = 0, listsAfterKick = 0, lampsBeforePoint = 0,
    lampsAfterPoint = 0, framesLampsNoKick = 0, framesLampsNoPoint = 0, framesTwoKicks = 0, traceFrames = 0;
unsigned long long traceTick = 0;

// am. 19 (lamps flashing): their lamp code keeps a recording context's notes and a finished list's notes in two maps, so a
// list the game runs inside another list (ExecuteCommandList on a deferred context: ctx2 bundles the frame's lists) kept its
// lamps and its draw point where nothing looks: those lamps were never drawn again, and frames lost their draw point. Each
// finished list gets its own key in their notes (never a pointer value, so no address reuse either); the keys of lists run
// inside another follow it, and when the immediate context runs a list, their executing() hears its nested lists first, in
// the order they ran, then the list itself. Their code is unchanged.
constexpr std::uint64_t LampKeyBase = 0x4C41000000000000ull;   // above any user-mode address
std::mutex lampKeyMutex;
std::uint64_t lampNextKey = 1;
std::unordered_map<std::uint64_t, std::uint64_t> lampKeyOfList;                  // a finished list -> its key in their notes
std::unordered_map<std::uint64_t, std::vector<std::uint64_t>> lampNestedInto;    // a deferred context -> keys run into it so far
std::unordered_map<std::uint64_t, std::vector<std::uint64_t>> lampNestedOf;      // a key -> the keys of the lists run inside it
// am. 19: their lamp frame ends at their present(), which drops the lamps not drawn yet and forgets the draw point. The game's
// frames do not line up with the swap chain's presents (a fifth of the presents saw two kicks; some frames had lamps and no
// draw point before the present), so lamps run before a present whose draw point came after it were never drawn. The lamp
// frame now ends after the first draw point that follows a kick (the game's lighting is done), and at a present only when no
// such end came since the last one. Immediate context only.
bool lampArmed = false, lampEndDue = false, lampEndedSincePresent = false;
unsigned long long lampNestedRun = 0, lampEndsAtPoint = 0, lampEndsAtPresent = 0;

void lampOrder(std::uint64_t key, std::vector<std::uint64_t>& order, int depth)
{
    const auto found = lampNestedOf.find(key);
    if (found != lampNestedOf.end())
    {
        auto inner = std::move(found->second);
        lampNestedOf.erase(found);
        for (const auto each : inner)
        {
            if (depth < 8) lampOrder(each, order, depth + 1);
        }
    }
    order.push_back(key);
}

void traceNote(ID3D11DeviceContext* context, int lamps, bool kick, bool point)
{
    try
    {
        std::lock_guard lock(traceMutex);
        auto& t = traceByContext[reinterpret_cast<std::uint64_t>(context)];
        t.lamps += lamps;
        t.kick |= kick;
        t.point |= point;
    }
    catch (...)
    {
    }
}

void copyOut(const std::string& text, char* out, size_t size)
{
    if (!out || !size) return;
    const size_t n = text.size() < size - 1 ? text.size() : size - 1;
    std::memcpy(out, text.data(), n);
    out[n] = 0;
}

// am. 16 diagnosis (DLSS Performance blurred the whole picture, photo mode, 2026-10-27; DLAA did not): one frame's fullscreen
// draws as the game records them (Fox's shader by our hash, as analysis/frames names them; its target, input t0, blending; who
// drew it: P their post redirect at the output size, U their upscaler's draw, G the game), the clears, and the order the lists
// run in against DLSS. Logged once after each render size change and every two minutes while the upscaler runs. Our notes
// only; their code is untouched.
std::shared_mutex psHashMutex;
std::unordered_map<IUnknown*, std::uint64_t> psHashes;   // Fox's pixel shaders -> FNV-1a 64 of the bytecode (our hash)
std::mutex postMutex;
std::vector<std::string> postLines;
std::unordered_map<std::uint64_t, int> postContexts, postLists;   // -> its number in this trace
std::atomic<int> postActive{};    // presents left in the trace being taken (0 = none)
int postDue = 0;                  // presents until the next trace (0 = none planned); immediate context only
unsigned long long postLastTick = 0, upStatusTick = 0;
std::uint64_t postRenderSize = 0;
constexpr size_t PostMaxLines = 400;
// With each trace, two pictures into the data folder (trace_dlss_in.bmp, trace_dlss_out.bmp, overwritten): the scene target
// as DLSS reads it (FXAA's target, before its list runs) and the UI target DLSS wrote, copied right after the evaluation.
// Whether the picture is blurred before DLSS (the game's own passes at the render size) or by it.
constexpr std::uint64_t FxaaHash = 0xb728ad3ba40157d9ull;   // Fxaa.hlsl (analysis/frames)
std::wstring dataDirectory;
Microsoft::WRL::ComPtr<ID3D11Device> upDevice;
Microsoft::WRL::ComPtr<ID3D11DeviceContext> upImmediate;
Microsoft::WRL::ComPtr<ID3D11Resource> traceFxaaTarget;     // postMutex
bool dumpTaken = !TraceDiagnostics;                                      // immediate context only, from here on
Microsoft::WRL::ComPtr<ID3D11Texture2D> dumpIn, dumpOut;
int dumpTries = 0;

Microsoft::WRL::ComPtr<ID3D11Texture2D> stagingCopy(ID3D11Resource* source)
{
    Microsoft::WRL::ComPtr<ID3D11Texture2D> texture, staging;
    if (!source || !upDevice || FAILED(source->QueryInterface(IID_PPV_ARGS(&texture)))) return nullptr;
    D3D11_TEXTURE2D_DESC desc{};
    texture->GetDesc(&desc);
    if (desc.SampleDesc.Count != 1) return nullptr;
    desc.MipLevels = 1;
    desc.ArraySize = 1;
    desc.Usage = D3D11_USAGE_STAGING;
    desc.BindFlags = 0;
    desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    desc.MiscFlags = 0;
    if (FAILED(upDevice->CreateTexture2D(&desc, nullptr, staging.GetAddressOf()))) return nullptr;
    upImmediate->CopySubresourceRegion(staging.Get(), 0, 0, 0, 0, source, 0, nullptr);
    return staging;
}

float halfToFloat(std::uint16_t h)
{
    const std::uint32_t sign = (h >> 15) & 1, exponent = (h >> 10) & 31, mantissa = h & 1023;
    float value;
    if (exponent == 0) value = std::ldexp(static_cast<float>(mantissa), -24);
    else if (exponent == 31) value = mantissa ? 0.0f : 65504.0f;   // NaN as 0, infinity clamped
    else value = std::ldexp(static_cast<float>(mantissa + 1024), static_cast<int>(exponent) - 25);
    return sign ? -value : value;
}

void writeGreyBmp(const std::wstring& path, UINT width, UINT height, const std::vector<unsigned char>& bgra)
{
    FILE* file = _wfopen(path.c_str(), L"wb");
    if (!file) return;
    const std::uint32_t imageBytes = width * height * 4;
    unsigned char header[54]{};
    auto put32 = [&](int at, std::uint32_t v) { std::memcpy(header + at, &v, 4); };
    header[0] = 'B';
    header[1] = 'M';
    put32(2, 54 + imageBytes);
    put32(10, 54);
    put32(14, 40);
    put32(18, width);
    put32(22, static_cast<std::uint32_t>(-static_cast<std::int32_t>(height)));
    header[26] = 1;
    header[28] = 32;
    put32(34, imageBytes);
    fwrite(header, 1, sizeof(header), file);
    fwrite(bgra.data(), 1, bgra.size(), file);
    fclose(file);
}

// The fog atlas's read-back: 1 done (logged, saved), 0 not ready. R16G16B16A16 float only.
int readFogAtlas(ID3D11DeviceContext* immediate, ID3D11Texture2D* staging)
{
    D3D11_TEXTURE2D_DESC desc{};
    staging->GetDesc(&desc);
    D3D11_MAPPED_SUBRESOURCE mapped{};
    const HRESULT hr = immediate->Map(staging, 0, D3D11_MAP_READ, D3D11_MAP_FLAG_DO_NOT_WAIT, &mapped);
    if (hr == DXGI_ERROR_WAS_STILL_DRAWING) return 0;
    if (FAILED(hr)) return 1;
    std::vector<unsigned char> alpha(static_cast<size_t>(desc.Width) * desc.Height * 4), rgb(alpha.size());
    double sumA = 0, sumL = 0;
    unsigned long long opaque = 0, clear = 0, count = 0, outside = 0, outsideOpaque = 0;
    float minA = 1e9f, maxA = -1e9f, maxL = 0;
    for (UINT y = 0; y < desc.Height; ++y)
    {
        const auto* row = reinterpret_cast<const std::uint16_t*>(static_cast<const unsigned char*>(mapped.pData) + static_cast<size_t>(y) * mapped.RowPitch);
        for (UINT x = 0; x < desc.Width; ++x)
        {
            const float r = halfToFloat(row[x * 4]), g = halfToFloat(row[x * 4 + 1]), b = halfToFloat(row[x * 4 + 2]), a = halfToFloat(row[x * 4 + 3]);
            const float l = 0.2126f * r + 0.7152f * g + 0.0722f * b;
            sumA += a;
            sumL += l;
            minA = std::min(minA, a);
            maxA = std::max(maxA, a);
            maxL = std::max(maxL, l);
            opaque += a < 0.05f;
            clear += a > 0.95f;
            ++count;
            if (x >= 512 || y >= 256)   // past the game's own 512x256 corner: only their fog pass fills it
            {
                ++outside;
                outsideOpaque += a < 0.05f;
            }
            const size_t at = (static_cast<size_t>(y) * desc.Width + x) * 4;
            const auto grey = static_cast<unsigned char>(std::clamp(a, 0.0f, 1.0f) * 255.0f + 0.5f);
            alpha[at] = alpha[at + 1] = alpha[at + 2] = grey;
            alpha[at + 3] = 255;
            auto tone = [](float v) { v = std::max(v, 0.0f); return static_cast<unsigned char>(v / (1.0f + v) * 255.0f + 0.5f); };
            rgb[at] = tone(b);
            rgb[at + 1] = tone(g);
            rgb[at + 2] = tone(r);
            rgb[at + 3] = 255;
        }
    }
    immediate->Unmap(staging, 0);
    char line[400];
    std::snprintf(line, sizeof(line),
        "mgsvcs_core: rt4: fog atlas %ux%u: transmittance (alpha) mean %.3f, min %.3f, max %.3f, %.1f %% below 0.05 (opaque), "
        "%.1f %% above 0.95 (clear); past the game's 512x256 corner %.1f %% opaque; in-scatter (rgb) mean luminance %.4g, max %.4g (mgsvcs_pfx\\trace_fog_*.bmp)",
        desc.Width, desc.Height, count ? sumA / count : 0.0, minA, maxA, count ? opaque * 100.0 / count : 0.0,
        count ? clear * 100.0 / count : 0.0, outside ? outsideOpaque * 100.0 / outside : 0.0, count ? sumL / count : 0.0, maxL);
    pfxb::emit(line);
    static bool pictured = false;   // the pictures once a session (C: is nearly full)
    if (std::exchange(pictured, true)) return 1;
    writeGreyBmp(dataDirectory + L"\\trace_fog_alpha.bmp", desc.Width, desc.Height, alpha);
    writeGreyBmp(dataDirectory + L"\\trace_fog_rgb.bmp", desc.Width, desc.Height, rgb);
    return 1;
}

// 1 written, 0 not ready yet, -1 failed. B8G8R8A8 / R8G8B8A8 only (the scene format), as a top-down 32-bit BMP.
int writeBmp(ID3D11Texture2D* staging, const wchar_t* name)
{
    D3D11_TEXTURE2D_DESC desc{};
    staging->GetDesc(&desc);
    const bool bgra = desc.Format == DXGI_FORMAT_B8G8R8A8_TYPELESS || desc.Format == DXGI_FORMAT_B8G8R8A8_UNORM
        || desc.Format == DXGI_FORMAT_B8G8R8A8_UNORM_SRGB;
    const bool rgba = desc.Format == DXGI_FORMAT_R8G8B8A8_TYPELESS || desc.Format == DXGI_FORMAT_R8G8B8A8_UNORM
        || desc.Format == DXGI_FORMAT_R8G8B8A8_UNORM_SRGB;
    if (!bgra && !rgba) return -1;
    D3D11_MAPPED_SUBRESOURCE mapped{};
    const HRESULT hr = upImmediate->Map(staging, 0, D3D11_MAP_READ, D3D11_MAP_FLAG_DO_NOT_WAIT, &mapped);
    if (hr == DXGI_ERROR_WAS_STILL_DRAWING) return 0;
    if (FAILED(hr)) return -1;
    const std::wstring path = dataDirectory + L"\\" + name;
    FILE* file = _wfopen(path.c_str(), L"wb");
    if (file)
    {
        const std::uint32_t rowBytes = desc.Width * 4, imageBytes = rowBytes * desc.Height;
        unsigned char header[54]{};
        auto put32 = [&](int at, std::uint32_t v) { std::memcpy(header + at, &v, 4); };
        header[0] = 'B';
        header[1] = 'M';
        put32(2, 54 + imageBytes);
        put32(10, 54);
        put32(14, 40);
        put32(18, desc.Width);
        put32(22, static_cast<std::uint32_t>(-static_cast<std::int32_t>(desc.Height)));   // top-down
        header[26] = 1;
        header[28] = 32;
        put32(34, imageBytes);
        fwrite(header, 1, sizeof(header), file);
        std::vector<unsigned char> row(rowBytes);
        for (UINT y = 0; y < desc.Height; ++y)
        {
            std::memcpy(row.data(), static_cast<const unsigned char*>(mapped.pData) + static_cast<size_t>(y) * mapped.RowPitch, rowBytes);
            if (rgba)
                for (UINT x = 0; x < desc.Width; ++x) std::swap(row[x * 4], row[x * 4 + 2]);
            fwrite(row.data(), 1, rowBytes, file);
        }
        fclose(file);
    }
    upImmediate->Unmap(staging, 0);
    return file ? 1 : -1;
}

std::uint64_t fnv1a64(const void* data, size_t size)
{
    const auto* p = static_cast<const unsigned char*>(data);
    std::uint64_t h = 14695981039346656037ull;
    for (size_t i = 0; i < size; ++i)
    {
        h ^= p[i];
        h *= 1099511628211ull;
    }
    return h;
}

std::string viewText(ID3D11View* view)
{
    if (!view) return "none";
    Microsoft::WRL::ComPtr<ID3D11Resource> resource;
    view->GetResource(resource.GetAddressOf());
    Microsoft::WRL::ComPtr<ID3D11Texture2D> texture;
    if (!resource || FAILED(resource.As(&texture))) return "not 2D";
    D3D11_TEXTURE2D_DESC desc{};
    texture->GetDesc(&desc);
    return std::to_string(desc.Width) + "x" + std::to_string(desc.Height) + " f" + std::to_string(static_cast<unsigned>(desc.Format));
}

// Call with postMutex held.
int postNumber(std::unordered_map<std::uint64_t, int>& numbers, std::uint64_t key)
{
    const auto found = numbers.find(key);
    if (found != numbers.end()) return found->second;
    const int n = static_cast<int>(numbers.size()) + 1;
    numbers[key] = n;
    return n;
}

void postPush(std::string line)
{
    std::lock_guard lock(postMutex);
    if (postLines.size() < PostMaxLines) postLines.push_back(std::move(line));
}

// One fullscreen draw: its state before anyone acts on it; `how` is set by the path that handles it.
struct PostNote
{
    ID3D11DeviceContext* context = nullptr;
    std::string text;
    char how = 'G';

    PostNote(ID3D11DeviceContext* drawing, IUnknown* foxPs, unsigned count, unsigned instances, int indexed)
    {
        if (!postActive.load(std::memory_order_relaxed) || indexed || count != 3 || instances != 1) return;
        try
        {
            context = drawing;
            std::uint64_t hash = 0;
            {
                std::shared_lock lock(psHashMutex);
                const auto found = psHashes.find(foxPs);
                if (found != psHashes.end()) hash = found->second;
            }
            Microsoft::WRL::ComPtr<ID3D11PixelShader> bound;
            drawing->PSGetShader(bound.GetAddressOf(), nullptr, nullptr);
            Microsoft::WRL::ComPtr<ID3D11RenderTargetView> target;
            drawing->OMGetRenderTargets(1, target.GetAddressOf(), nullptr);
            Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> input;
            drawing->PSGetShaderResources(0, 1, input.GetAddressOf());
            Microsoft::WRL::ComPtr<ID3D11BlendState> blend;
            drawing->OMGetBlendState(blend.GetAddressOf(), nullptr, nullptr);
            std::string blendText = "off";
            if (blend)
            {
                D3D11_BLEND_DESC desc{};
                blend->GetDesc(&desc);
                const auto& rt = desc.RenderTarget[0];
                if (rt.BlendEnable)
                    blendText = std::to_string(rt.SrcBlend) + "/" + std::to_string(rt.DestBlend) + " op" + std::to_string(rt.BlendOp);
            }
            if (hash == FxaaHash && target)
            {
                Microsoft::WRL::ComPtr<ID3D11Resource> resource;
                target->GetResource(resource.GetAddressOf());
                std::lock_guard lock(postMutex);
                traceFxaaTarget = resource;
            }
            char hashText[24];
            std::snprintf(hashText, sizeof(hashText), "%016llx", static_cast<unsigned long long>(hash));
            text = std::string(hash ? hashText : "unknown").append(foxPs && bound.Get() != foxPs ? " (ours bound)" : "") + " rt "
                + viewText(target.Get()) + " t0 " + viewText(input.Get()) + " blend " + blendText;
        }
        catch (...)
        {
            text.clear();
        }
    }

    ~PostNote()
    {
        if (text.empty()) return;
        try
        {
            std::lock_guard lock(postMutex);
            if (postLines.size() < PostMaxLines)
                postLines.push_back("ctx" + std::to_string(postNumber(postContexts, reinterpret_cast<std::uint64_t>(context))) + " " + how + " "
                    + text);
        }
        catch (...)
        {
        }
    }
};
}

namespace phantom_fx::performance
{
void timedOnDirect3D12(const Milliseconds&) noexcept {}
}

namespace phantom_fx::indirect_light
{
Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> specularTarget(UINT, UINT) noexcept
{
    std::lock_guard lock(specularMutex);
    return specular;
}
}

namespace pfxb
{
namespace gi = phantom_fx::global_illumination;

void set_raw_ps_set(RawPsSet set)
{
    rawPsSet = set;
}

void set_log(LogSink s)
{
    sink = s;
}

void emit(const char* line)
{
    if (const auto s = sink.load()) s(line);
}

const char* hook_scene()
{
    static std::string result;
    const auto status = MH_Initialize();
    if (status != MH_OK && status != MH_ERROR_ALREADY_INITIALIZED)
    {
        result = std::string("mgsvcs_core: rt4: MinHook did not start (") + MH_StatusToString(status) + "), no engine scene";
        return result.c_str();
    }
    result = "mgsvcs_core: rt4: " + phantom_fx::engine_scene::hook();
    return result.c_str();
}

int hook_function(void* target, void* detour, void** original)
{
    const auto status = MH_Initialize();
    if (status != MH_OK && status != MH_ERROR_ALREADY_INITIALIZED) return 0;
    if (MH_CreateHook(target, detour, original) != MH_OK) return 0;
    return MH_EnableHook(target) == MH_OK ? 1 : 0;
}

namespace
{
bool startMinHook(std::string& why)
{
    const auto status = MH_Initialize();
    if (status == MH_OK || status == MH_ERROR_ALREADY_INITIALIZED) return true;
    why = std::string("MinHook did not start (") + MH_StatusToString(status) + ")";
    return false;
}
}

const char* hook_frame_rate()
{
    static std::string result;
    std::string why;
    result = "mgsvcs_core: pfx: " + (startMinHook(why) ? phantom_fx::frame_rate::hook() : why);
    return result.c_str();
}

void set_fps_unlocked(int on)
{
    std::lock_guard lock(settingsMutex);
    wanted.unlockFps = on != 0;
    applyLocked();
}

const char* hook_draw_distance()
{
    static std::string result;
    std::string why;
    if (!startMinHook(why))
    {
        result = "mgsvcs_core: pfx: " + why;
        return result.c_str();
    }
    result = "mgsvcs_core: pfx: " + phantom_fx::draw_distance::hook() + " " + phantom_fx::game_loop::hook();
    return result.c_str();
}

void set_draw_distance(int mode)
{
    std::lock_guard lock(settingsMutex);
    wanted.drawDistance = mode == 1 ? phantom_fx::upscaler::DrawDistance::Extended
        : (mode == 2 ? phantom_fx::upscaler::DrawDistance::Far : phantom_fx::upscaler::DrawDistance::Vanilla);
    applyLocked();
}

const char* up_start(const wchar_t* directory, const UpOptions& options)
{
    static std::string result;
    std::string why;
    if (!startMinHook(why))
    {
        result = "mgsvcs_core: pfx: upscaler: " + why;
        return result.c_str();
    }
    // their upscaler_addon.cpp at load: the engine hooks the upscaler needs, then its settings
    result = "mgsvcs_core: pfx: upscaler: " + phantom_fx::motion_blur::hook() + " " + phantom_fx::fxaa::hook() + " "
        + phantom_fx::render_scale::hook();
    phantom_fx::upscaler::initialize(directory, phantom_fx::supportedBuild());
    if (directory) dataDirectory = directory;
    upscalerOn = true;
    up_options(options);
    return result.c_str();
}

void up_attach(ID3D11Device* device, ID3D11DeviceContext* immediate)
{
    if (!upscalerOn.load()) return;
    phantom_fx::upscaler::attach(device, immediate, nullptr);
    upDevice = device;
    upImmediate = immediate;
}

void up_options(const UpOptions& o)
{
    namespace up = phantom_fx::upscaler;
    std::lock_guard lock(settingsMutex);
    wanted.mode = o.mode >= 0 && o.mode < static_cast<int>(up::Mode::Count) ? static_cast<up::Mode>(o.mode) : up::Mode::Off;
    wanted.upscaler = o.fsr ? up::Upscaler::Fsr : up::Upscaler::Dlss;
    wanted.preset = o.preset == 10 || o.preset == 11 || o.preset == 12 || o.preset == 13 ? static_cast<up::Preset>(o.preset) : up::Preset::Default;
    wanted.sharpness = o.sharpness < 0.0f ? 0.0f : (o.sharpness > up::Settings::MaxSharpness ? up::Settings::MaxSharpness : o.sharpness);
    wanted.customScale = o.customScale < up::Settings::MinScale ? up::Settings::MinScale
        : (o.customScale > up::Settings::MaxScale ? up::Settings::MaxScale : o.customScale);
    wanted.mipBiasOffset = o.mipBiasOffset;
    applyLocked();
}

int up_clear_target(ID3D11DeviceContext* context, ID3D11RenderTargetView* view, const float color[4])
{
    const int taken = upscalerOn.load(std::memory_order_relaxed) && phantom_fx::upscaler::clearTarget(context, view, color) ? 1 : 0;
    if (postActive.load(std::memory_order_relaxed))
    {
        try
        {
            std::lock_guard lock(postMutex);
            if (postLines.size() < PostMaxLines)
                postLines.push_back("ctx" + std::to_string(postNumber(postContexts, reinterpret_cast<std::uint64_t>(context))) + " clear "
                    + viewText(view) + (taken ? " -> made on the output target" : ""));
        }
        catch (...)
        {
        }
    }
    return taken;
}

void up_depth_cleared(ID3D11DeviceContext* context, ID3D11DepthStencilView* view, UINT flags, float depth, UINT8 stencil)
{
    if (upscalerOn.load(std::memory_order_relaxed)) phantom_fx::upscaler::depthStencilCleared(context, view, flags, depth, stencil);
}

int up_bias_samplers(ID3D11DeviceContext* context, unsigned count, ID3D11SamplerState* const* samplers, ID3D11SamplerState** biased)
{
    return upscalerOn.load(std::memory_order_relaxed) && phantom_fx::upscaler::biasSamplers(context, count, samplers, biased) ? 1 : 0;
}

void up_status(char* out, size_t size)
{
    if (!upscalerOn.load())
    {
        copyOut("off", out, size);
        return;
    }
    try
    {
        const auto s = phantom_fx::upscaler::status();
        std::string text = s.upscalerName + (s.running ? " running" : " not running") + ", render " + std::to_string(s.renderWidth) + " x "
            + std::to_string(s.renderHeight) + " -> " + std::to_string(s.outputWidth) + " x " + std::to_string(s.outputHeight) + ", "
            + std::to_string(s.evaluations) + " frames upscaled, " + std::to_string(s.fallbacks) + " without, FXAA pass "
            + (s.fxaaRecognised ? "found" : "not found yet") + ", render scale hook " + (s.upscalingAvailable ? "in" : "missing")
            + ", GammaControl on the immediate context " + std::to_string(gammaOnImmediate.load());
        if (!s.failure.empty()) text += "; FAILED: " + s.failure;
        else if (!s.lastFallback.empty()) text += "; last fallback: " + s.lastFallback;
        copyOut(text, out, size);
    }
    catch (...)
    {
        copyOut("", out, size);
    }
}

const char* atmo_start(int on, int look, float haze)
{
    static std::string result;
    if (!phantom_fx::supportedBuild())
    {
        result = "mgsvcs_core: pfx: volumetric fog: unknown game build, left out";
        return result.c_str();
    }
    atmoArmed = true;
    if (dataDirectory.empty())
    {
        // the data folder beside the game's exe (the upscaler's, when it runs): the fog atlas pictures go there
        wchar_t exe[MAX_PATH] = L"";
        GetModuleFileNameW(nullptr, exe, MAX_PATH);
        std::wstring dir(exe);
        const auto slash = dir.find_last_of(L'\\');
        if (slash != std::wstring::npos) dir.resize(slash + 1);
        dataDirectory = dir + L"mgsvcs_pfx";
    }
    atmo_options(on, look, haze);
    result = std::string("mgsvcs_core: pfx: volumetric fog armed (the game's fog texture is made larger when the game creates it); ")
        + (on ? "on" : "off") + ", " + (look ? "physical sky and air" : "the game's colours");
    return result.c_str();
}

void atmo_options(int on, int look, float haze)
{
    namespace up = phantom_fx::upscaler;
    std::lock_guard lock(settingsMutex);
    wanted.volumetricFog = on != 0;
    wanted.atmosphereLook = look ? up::AtmosphereLook::Physical : up::AtmosphereLook::Mgsv;
    wanted.atmosphereHaze = haze < 0.0f ? 0.0f : (haze > 1.0f ? 1.0f : haze);
    applyLocked();
}

void atmo_attach(ID3D11Device* device, ID3D11DeviceContext* immediate)
{
    if (!atmoArmed.load()) return;
    atmoImmediate = immediate;
    phantom_fx::atmosphere::attach(device);
}

int atmo_creating(UINT* width, UINT* height, DXGI_FORMAT format, int renderTarget)
{
    if (!atmoArmed.load(std::memory_order_relaxed) || !width || !height) return 0;
    return phantom_fx::atmosphere::upgradeTexture(*width, *height, format, renderTarget != 0) ? 1 : 0;
}

void atmo_created(ID3D11Resource* texture)
{
    phantom_fx::atmosphere::textureCreated(texture);
    if (!texture) return;
    std::lock_guard lock(heldFogMutex);
    heldFog = texture;   // the one before it is released here: their module keeps only the newest
}

void atmo_problem(char* out, size_t size)
{
    if (!atmoArmed.load())
    {
        copyOut("not armed this session: tick it, then restart", out, size);
        return;
    }
    try
    {
        copyOut(phantom_fx::atmosphere::problem(), out, size);
    }
    catch (...)
    {
        copyOut("", out, size);
    }
}

void after_executing(ID3D11DeviceContext* context, ID3D11CommandList* list)
{
    if (!upscalerOn.load(std::memory_order_relaxed) || context->GetType() != D3D11_DEVICE_CONTEXT_IMMEDIATE) return;

    bool gamma = false;
    {
        std::lock_guard lock(gammaListMutex);
        const auto found = gammaByList.find(reinterpret_cast<std::uint64_t>(list));
        if (found != gammaByList.end())
        {
            gamma = true;
            gammaByList.erase(found);
        }
    }
    if (!gamma) return;
    ++inLights;
    phantom_fx::upscaler::present();   // the frame's end for the upscaler (their ReShade present event)
    --inLights;
}

void draw_distance_problem(char* out, size_t size)
{
    try
    {
        copyOut(phantom_fx::draw_distance::problem(), out, size);
    }
    catch (...)
    {
        copyOut("", out, size);
    }
}

const char* smooth_sun()
{
    static std::string result;
    result = "mgsvcs_core: rt4: " + phantom_fx::sun_movement::makeSmooth();
    return result.c_str();
}

void set_hooks_enabled(int on)
{
    if (on) MH_EnableHook(MH_ALL_HOOKS);
    else MH_DisableHook(MH_ALL_HOOKS);
}

void attach(ID3D11Device* device, ID3D11DeviceContext* immediate)
{
    gi::attach(device, immediate);
    phantom_fx::local_lights::attach(device, immediate);
}

void configure(const Options& o)
{
    std::lock_guard lock(settingsMutex);
    rayTracingOn = true;
    wanted.rayTracedShadows = o.shadows != 0;
    wanted.globalIllumination = o.light != 0;
    wanted.vanillaShadowsWithRayTracing = o.withShadowMap != 0;
    wanted.sunSize = o.sunSize > 0.0f ? o.sunSize : 0.53f;
    wanted.globalIlluminationRays = o.lightPixelRays == 1 || o.lightPixelRays == 4 ? o.lightPixelRays : 2;
    wanted.rayTracedLights = o.localLights != 0;
    wanted.flashlightBrightness = o.flashlightBrightness > 0.0f ? o.flashlightBrightness : 1.0f;
    // their GTVBAO, SSILVB, soft and screen-space shadows are not in this build (pfx_stubs.cpp): kept off
    wanted.softShadows = wanted.sunScreenSpaceShadows = wanted.lightScreenSpaceShadows = false;
    wanted.ambientOcclusion = wanted.indirectLight = wanted.hdr = false;   // the fog is the atmosphere's own switch (atmo_*)
    wantedDiagnostics.debugView = o.debugShadows ? (o.shadowStarts ? phantom_fx::upscaler::ShadowStartsView : phantom_fx::upscaler::ShadowRaysView) : 0;
    lightsWanted = o.localLights != 0;
    applyLocked();
}

void pixel_shader_created(const void* code, size_t size, IUnknown* shader)
{
    if (upscalerOn.load()) phantom_fx::upscaler::shaderCreated(code, size, shader);
    gi::pixelShaderCreated(code, size, shader);
    phantom_fx::local_lights::pixelShaderCreated(code, size, shader);
    // am. 18: their fog knows its passes by these (the fog pass, sun, resolves, sky); without them the game's fog pass filled
    // only its own 512x256 corner of the larger texture and the rest read as opaque fog (the black ground, 2026-10-27)
    if (atmoArmed.load(std::memory_order_relaxed)) phantom_fx::atmosphere::shaderCreated(code, size, shader);
    if (code && shader)
    {
        try
        {
            std::unique_lock lock(psHashMutex);
            psHashes[shader] = fnv1a64(code, size);
        }
        catch (...)
        {
        }
    }
    const auto checksum = phantom_fx::dxbcHashOf(code, size);
    if (!checksum || !shader) return;

    const auto name = phantom_fx::toHex(*checksum);
    if (name == GammaControlChecksum)
    {
        try
        {
            std::unique_lock lock(gammaMutex);
            gammaShaders[shader] = true;
            gammaOwners.emplace_back(shader);
        }
        catch (...)
        {
        }
        return;
    }
    for (const auto& game : GameShaders)
    {
        if (name != game.checksum) continue;

        try
        {
            std::unique_lock lock(roleMutex);
            roles[shader] = game.role;
            roleOwners.emplace_back(shader);
        }
        catch (...)
        {
        }
        return;
    }
}

void vertex_shader_created(const void* code, size_t size, IUnknown* shader)
{
    if (upscalerOn.load()) phantom_fx::ui_redirect::vertexShaderCreated(code, size, shader);
    gi::vertexShaderCreated(code, size, shader);
}

void vertex_shader_bound(ID3D11DeviceContext* context, IUnknown* shader)
{
    if (upscalerOn.load(std::memory_order_relaxed)) phantom_fx::ui_redirect::vertexShaderBound(context, shader);
    gi::vertexShaderBound(context, shader);
}

void buffer_mapped(ID3D11Resource* buffer, void* data)
{
    if (upscalerOn.load(std::memory_order_relaxed)) phantom_fx::upscaler::bufferMapped(buffer, data);   // the scene constants' jitter
    gi::bufferMapped(buffer, data);
}

void buffer_unmapped(ID3D11Resource* buffer)
{
    if (upscalerOn.load(std::memory_order_relaxed)) phantom_fx::upscaler::bufferUnmapped(buffer);
    gi::bufferUnmapped(buffer);
}

static void noteGamma(ID3D11DeviceContext* context);
// The upscaler's draw step may make the draw itself (on the output target): those draws reach our hooks again, unfed.
static bool upDraw(ID3D11DeviceContext* context, const phantom_fx::ui_redirect::DrawCall& call)
{
    ++inLights;
    const bool taken = phantom_fx::upscaler::draw(context, call);
    --inLights;
    return taken;
}
static int noteRole(ID3D11DeviceContext* context, IUnknown* foxPs);

int draw(ID3D11DeviceContext* context, IUnknown* foxPs, unsigned count, unsigned instances, unsigned first, unsigned firstInstance,
    int vertexOffset, int indexed)
{
    phantom_fx::ui_redirect::DrawCall call;
    call.count = count;
    call.instances = instances;
    call.first = first;
    call.firstInstance = firstInstance;
    call.vertexOffset = vertexOffset;
    call.indexed = indexed != 0;
    if (inLights) return -1;   // a draw their lamp code makes itself: seen once already, by the call that made it
    PostNote note(context, foxPs, count, instances, indexed);
    gi::draw(context, call);
    if (indexed)
    {
        if (!lightsWanted.load(std::memory_order_relaxed) || instances != 1) return -1;
        // Their lamp code knows a lamp by the pixel shader bound. Our plugin may have bound a replacement in place of Fox's
        // (the bind-time swaps): Fox's is bound for it, and ours put back after.
        Microsoft::WRL::ComPtr<ID3D11PixelShader> bound;
        context->PSGetShader(bound.GetAddressOf(), nullptr, nullptr);
        Microsoft::WRL::ComPtr<ID3D11PixelShader> fox;
        if (foxPs) foxPs->QueryInterface(IID_PPV_ARGS(&fox));
        const bool swap = fox && fox.Get() != bound.Get();
        if (swap) bindPs(context, fox.Get());
        ++inLights;
        const bool taken = phantom_fx::local_lights::draw(context, call);
        --inLights;
        if (swap) bindPs(context, bound.Get());
        if (taken) traceNote(context, 1, false, false);
        if (taken) return kTaken;
        // their upscaler_addon.cpp onDrawIndexed: lamps, then the upscaler (the 2D pass's indexed draws at the output size)
        if (upscalerOn.load(std::memory_order_relaxed) && upDraw(context, call)) return kTakenOther;
        return -1;
    }
    if (upscalerOn.load(std::memory_order_relaxed))
    {
        // their onDraw: while upscaling, the grading's full-size draws are made at the output size, by us here
        if (phantom_fx::upscaler::beforePostDraw(context, call))
        {
            ++inLights;
            context->DrawInstanced(count, instances, first, firstInstance);
            --inLights;
            phantom_fx::upscaler::afterPostDraw(context);
            note.how = 'P';
            return kTakenOther;
        }
        bool gamma = false;
        if (foxPs)
        {
            std::shared_lock lock(gammaMutex);
            gamma = gammaShaders.count(foxPs) != 0;
        }
        if (gamma) noteGamma(context);
    }
    // their onDraw: the atmosphere before the others. It knows the game's passes by the pixel shader bound, and our plugin
    // binds its own in place of some (the resolve, the sun, the sky): Fox's is bound for it, and ours put back after. It
    // fills the fog at the resolve and notes the sun pass (the game's draw follows), or draws the fog pass at its larger size
    // and the physical sky itself.
    if (atmoArmed.load(std::memory_order_relaxed))
    {
        Microsoft::WRL::ComPtr<ID3D11PixelShader> bound;
        context->PSGetShader(bound.GetAddressOf(), nullptr, nullptr);
        Microsoft::WRL::ComPtr<ID3D11PixelShader> fox;
        if (foxPs) foxPs->QueryInterface(IID_PPV_ARGS(&fox));
        const bool swap = fox && fox.Get() != bound.Get();
        if (swap) bindPs(context, fox.Get());
        ++inLights;
        const bool taken = phantom_fx::atmosphere::draw(context, call);
        --inLights;
        if (swap) bindPs(context, bound.Get());
        if (taken)
        {
            note.how = 'A';
            return kTakenOther;
        }
    }
    const int role = noteRole(context, foxPs);
    // their onDraw ends with the upscaler: FXAA left out (DLSS ran before the grading), the 2D pass and GammaControl at the
    // output size
    if (upscalerOn.load(std::memory_order_relaxed) && upDraw(context, call))
    {
        note.how = 'U';
        return kTakenOther;
    }
    return role;
}

// GammaControl writes the back buffer: its size is the upscaler's output size, and its list ends the frame (after_executing).
static void noteGamma(ID3D11DeviceContext* context)
{
    Microsoft::WRL::ComPtr<ID3D11RenderTargetView> target;
    context->OMGetRenderTargets(1, target.GetAddressOf(), nullptr);
    if (target)
    {
        Microsoft::WRL::ComPtr<ID3D11Resource> resource;
        target->GetResource(resource.GetAddressOf());
        Microsoft::WRL::ComPtr<ID3D11Texture2D> texture;
        if (resource && SUCCEEDED(resource.As(&texture)))
        {
            D3D11_TEXTURE2D_DESC desc{};
            texture->GetDesc(&desc);
            phantom_fx::upscaler::setOutputSize(desc.Width, desc.Height);
        }
    }
    if (context->GetType() == D3D11_DEVICE_CONTEXT_IMMEDIATE)
    {
        ++gammaOnImmediate;
        return;
    }
    try
    {
        std::lock_guard lock(gammaListMutex);
        gammaByContext[reinterpret_cast<std::uint64_t>(context)] = true;
    }
    catch (...)
    {
    }
}

// Fox's passes the ray tracing hears of (their indirect_light.cpp draw): the role, or -1.
static int noteRole(ID3D11DeviceContext* context, IUnknown* foxPs)
{
    if (!foxPs || !gi::active()) return -1;

    Role role{};
    {
        std::shared_lock lock(roleMutex);
        const auto found = roles.find(foxPs);
        if (found == roles.end()) return -1;
        role = found->second;
    }
    ++noteCounts[static_cast<int>(role)];
    Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> view;
    switch (role)
    {
    case Role::SkyLight:
        context->PSGetShaderResources(NormalSlot, 1, view.GetAddressOf());
        gi::noteNormals(context, view.Get());
        return static_cast<int>(role);
    case Role::Upscale:
        context->PSGetShaderResources(DepthSlot, 1, view.GetAddressOf());
        gi::noteUpscale(context, view.Get());
        if (lightsWanted.load(std::memory_order_relaxed)) traceNote(context, 0, true, false);
        return static_cast<int>(role);
    case Role::Resolve:
        context->PSGetShaderResources(AlbedoSlot, 1, view.GetAddressOf());
        gi::noteResolve(context, view.Get());
        phantom_fx::local_lights::noteDrawPoint(context);   // as their indirect_light.cpp: lamps drawn again before it
        if (lightsWanted.load(std::memory_order_relaxed)) traceNote(context, 0, false, true);
        return static_cast<int>(role);
    case Role::Sun:
    case Role::SunShadowMap:
        context->PSGetShaderResources(SpecularSlot, 1, view.GetAddressOf());
        {
            std::lock_guard lock(specularMutex);
            specular = view;
        }
        gi::noteSun(context, role == Role::SunShadowMap);
        phantom_fx::local_lights::noteDrawPoint(context);
        if (lightsWanted.load(std::memory_order_relaxed)) traceNote(context, 0, false, true);
        return static_cast<int>(role);
    case Role::SkySpecular:
        gi::noteSkySpecular(context);
        phantom_fx::local_lights::noteDrawPoint(context);
        if (lightsWanted.load(std::memory_order_relaxed)) traceNote(context, 0, false, true);
        return static_cast<int>(role);
    }
    return -1;
}

void take_note_counts(unsigned counts[6])
{
    for (int i = 0; i < 6; ++i) counts[i] = noteCounts[i].exchange(0);
}

void recorded(ID3D11CommandList* list, ID3D11DeviceContext* context)
{
    if (upscalerOn.load(std::memory_order_relaxed))
    {
        // their onExecuteSecondary for FinishCommandList: upscaler, then the GI and lamps, then the HUD redirect's context state
        phantom_fx::upscaler::recorded(reinterpret_cast<std::uint64_t>(list), reinterpret_cast<std::uint64_t>(context));
        try
        {
            std::lock_guard lock(gammaListMutex);
            const auto found = gammaByContext.find(reinterpret_cast<std::uint64_t>(context));
            if (found != gammaByContext.end())
            {
                gammaByList[reinterpret_cast<std::uint64_t>(list)] = true;
                gammaByContext.erase(found);
            }
        }
        catch (...)
        {
        }
    }
    gi::recorded(reinterpret_cast<std::uint64_t>(list), reinterpret_cast<std::uint64_t>(context));
    std::uint64_t lampKey = 0;
    try
    {
        // am. 19: the list's own key in their lamp notes; the lists run into this context so far now belong to it
        std::lock_guard lock(lampKeyMutex);
        if (lampKeyOfList.size() > 16384 || lampNestedOf.size() > 16384)
        {
            lampKeyOfList.clear();
            lampNestedOf.clear();
            lampNestedInto.clear();
        }
        lampKey = LampKeyBase | lampNextKey++;
        lampKeyOfList[reinterpret_cast<std::uint64_t>(list)] = lampKey;
        const auto found = lampNestedInto.find(reinterpret_cast<std::uint64_t>(context));
        if (found != lampNestedInto.end())
        {
            if (!found->second.empty()) lampNestedOf[lampKey] = std::move(found->second);
            lampNestedInto.erase(found);
        }
    }
    catch (...)
    {
    }
    if (lampKey) phantom_fx::local_lights::recorded(lampKey, reinterpret_cast<std::uint64_t>(context));
    try
    {
        std::lock_guard lock(traceMutex);
        const auto found = traceByContext.find(reinterpret_cast<std::uint64_t>(context));
        if (found != traceByContext.end())
        {
            traceByList[reinterpret_cast<std::uint64_t>(list)] = found->second;
            traceByContext.erase(found);
        }
    }
    catch (...)
    {
    }
    if (upscalerOn.load(std::memory_order_relaxed)) phantom_fx::ui_redirect::contextFinished(context);
    if (postActive.load(std::memory_order_relaxed))
    {
        try
        {
            std::lock_guard lock(postMutex);
            const auto found = postContexts.find(reinterpret_cast<std::uint64_t>(context));
            if (found != postContexts.end() && postLines.size() < PostMaxLines)
                postLines.push_back("ctx" + std::to_string(found->second) + " finished as list"
                    + std::to_string(postNumber(postLists, reinterpret_cast<std::uint64_t>(list))));
        }
        catch (...)
        {
        }
    }
}

void nested(ID3D11DeviceContext* context, ID3D11CommandList* list)
{
    const auto contextKey = reinterpret_cast<std::uint64_t>(context);
    const auto listKey = reinterpret_cast<std::uint64_t>(list);
    // their onExecuteSecondary when the executing context is not the immediate one: the same calls as FinishCommandList's,
    // with the context as the receiver and the list as the source
    if (upscalerOn.load(std::memory_order_relaxed))
    {
        phantom_fx::upscaler::recorded(contextKey, listKey);
        try
        {
            std::lock_guard lock(gammaListMutex);
            const auto found = gammaByList.find(listKey);
            if (found != gammaByList.end())
            {
                gammaByContext[contextKey] = true;
                gammaByList.erase(found);
            }
        }
        catch (...)
        {
        }
    }
    gi::recorded(contextKey, listKey);
    try
    {
        // am. 19: their local_lights::recorded would look for the list among the recording contexts and find nothing; the
        // list's key follows the context instead, to the list it finishes as
        std::lock_guard lock(lampKeyMutex);
        const auto found = lampKeyOfList.find(listKey);
        if (found != lampKeyOfList.end())
        {
            lampNestedInto[contextKey].push_back(found->second);
            lampKeyOfList.erase(found);
        }
    }
    catch (...)
    {
    }
    try
    {
        std::lock_guard lock(traceMutex);
        const auto found = traceByList.find(listKey);
        if (found != traceByList.end())
        {
            auto& t = traceByContext[contextKey];
            t.lamps += found->second.lamps;
            t.kick |= found->second.kick;
            t.point |= found->second.point;
            traceByList.erase(found);
        }
    }
    catch (...)
    {
    }
    if (postActive.load(std::memory_order_relaxed))
    {
        try
        {
            std::lock_guard lock(postMutex);
            const auto found = postLists.find(listKey);
            if (postLines.size() < PostMaxLines)
                postLines.push_back((found != postLists.end() ? "list" + std::to_string(found->second) : std::string("list ?")) + " executed into ctx"
                    + std::to_string(postNumber(postContexts, contextKey)));
        }
        catch (...)
        {
        }
    }
}

void forget(ID3D11CommandList* list)
{
    if (upscalerOn.load(std::memory_order_relaxed))
    {
        phantom_fx::upscaler::forget(reinterpret_cast<std::uint64_t>(list));
        std::lock_guard lock(gammaListMutex);
        gammaByList.erase(reinterpret_cast<std::uint64_t>(list));
    }
    gi::forget(reinterpret_cast<std::uint64_t>(list));
    {
        // am. 19: a list released before it ran (one already run or run inside another has no key here any more)
        std::uint64_t lampKey = 0;
        {
            std::lock_guard lock(lampKeyMutex);
            const auto found = lampKeyOfList.find(reinterpret_cast<std::uint64_t>(list));
            if (found != lampKeyOfList.end())
            {
                lampKey = found->second;
                lampNestedOf.erase(lampKey);
                lampKeyOfList.erase(found);
            }
        }
        if (lampKey) phantom_fx::local_lights::forget(lampKey);
    }
    std::lock_guard lock(traceMutex);
    traceByList.erase(reinterpret_cast<std::uint64_t>(list));
}

void executing(ID3D11DeviceContext* context, ID3D11CommandList* list)
{
    bool listKick = false, listPoint = false;   // this list (with the lists run inside it) has the kick / a draw point
    if (lightsWanted.load(std::memory_order_relaxed))
    {
        LampTrace t;
        {
            std::lock_guard lock(traceMutex);
            const auto found = traceByList.find(reinterpret_cast<std::uint64_t>(list));
            if (found != traceByList.end())
            {
                t = found->second;
                traceByList.erase(found);
            }
        }
        // the kick is made before its own list runs, so that list's lamps are traced too (their takeForTrace reads the lists
        // not run yet); the draw point likewise draws the lamps of its own list
        if (t.lamps)
        {
            const bool kicked = frameKick || t.kick;
            const bool pointed = framePoint || t.point;
            (kicked ? lampsAfterKick : lampsBeforeKick) += t.lamps;
            ++(kicked ? listsAfterKick : listsBeforeKick);
            (pointed ? lampsAfterPoint : lampsBeforePoint) += t.lamps;
            frameLamps += t.lamps;
        }
        if (t.kick)
        {
            frameKick = true;
            ++frameKicks;
        }
        framePoint |= t.point;
        listKick = t.kick;
        listPoint = t.point;
    }
    // their order: the upscaler (DLSS runs here, on the immediate context), then the GI's kick / wait, then the lamps
    if (upscalerOn.load(std::memory_order_relaxed))
    {
        const bool tracing = postActive.load(std::memory_order_relaxed) != 0;
        phantom_fx::upscaler::Status before;
        if (tracing) before = phantom_fx::upscaler::status();
        ++inLights;   // DLSS / FSR and the upscaler's copies draw through our hooks: not fed back to it
        phantom_fx::upscaler::executing(context, reinterpret_cast<std::uint64_t>(list));
        --inLights;
        if (tracing)
        {
            try
            {
                const auto after = phantom_fx::upscaler::status();
                std::string line;
                if (after.evaluations != before.evaluations) line = "DLSS / FSR ran before this list; ";
                if (after.evaluations != before.evaluations && !dumpTaken && !dumpIn && upImmediate && context == upImmediate.Get())
                {
                    Microsoft::WRL::ComPtr<ID3D11Resource> fxaa;
                    {
                        std::lock_guard lock(postMutex);
                        fxaa = traceFxaaTarget;
                    }
                    const auto output = phantom_fx::ui_redirect::output();
                    Microsoft::WRL::ComPtr<ID3D11Resource> outputResource;
                    if (output.target) output.target->GetResource(outputResource.GetAddressOf());
                    if (fxaa && outputResource)
                    {
                        dumpIn = stagingCopy(fxaa.Get());
                        dumpOut = stagingCopy(outputResource.Get());
                        dumpTaken = true;
                        dumpTries = 0;
                        line += "pictures copied (DLSS input and output); ";
                    }
                }
                if (after.fallbacks != before.fallbacks) line += "not upscaled before this list (" + after.lastFallback + "); ";
                std::lock_guard lock(postMutex);
                const auto found = postLists.find(reinterpret_cast<std::uint64_t>(list));
                if ((found != postLists.end() || !line.empty()) && postLines.size() < PostMaxLines)
                    postLines.push_back(line + "list" + (found != postLists.end() ? std::to_string(found->second) : std::string("?")) + " runs");
            }
            catch (...)
            {
            }
        }
    }
    gi::executing(context, reinterpret_cast<std::uint64_t>(list));
    // am. 19: the last list was the lamp frame's first draw point after a kick: the game's lighting is done, the lamp frame ends
    if (lampEndDue)
    {
        phantom_fx::local_lights::present();
        lampEndDue = false;
        lampEndedSincePresent = true;
        ++lampEndsAtPoint;
    }
    std::vector<std::uint64_t> order;
    try
    {
        std::lock_guard lock(lampKeyMutex);
        const auto found = lampKeyOfList.find(reinterpret_cast<std::uint64_t>(list));
        if (found != lampKeyOfList.end())
        {
            const auto key = found->second;
            lampKeyOfList.erase(found);
            lampOrder(key, order, 0);
        }
    }
    catch (...)
    {
        order.clear();
    }
    // after the global illumination's wait: the lamps read their shadows (their upscaler_addon.cpp order); the lists run
    // inside this one first, as they ran
    ++inLights;
    for (const auto key : order) phantom_fx::local_lights::executing(context, key);
    --inLights;
    if (!order.empty()) lampNestedRun += order.size() - 1;
    if (listKick) lampArmed = true;
    if (listPoint && lampArmed)
    {
        lampEndDue = true;
        lampArmed = false;
    }
}

void present()
{
    bool tracing;
    {
        std::lock_guard lock(settingsMutex);
        tracing = rayTracingOn;
    }
    if (tracing)
    {
        gi::present();
        // am. 19: the lamp frame ends here only when no draw point ended it since the last present (or one is still due)
        if (lampEndDue || !lampEndedSincePresent)
        {
            phantom_fx::local_lights::present();
            ++(lampEndDue ? lampEndsAtPoint : lampEndsAtPresent);
        }
        lampEndDue = false;
        lampEndedSincePresent = false;
    }
    if (atmoArmed.load(std::memory_order_relaxed))
    {
        phantom_fx::atmosphere::present(atmoImmediate.Get());   // applies its settings
        bool fogOn;
        {
            std::lock_guard lock(settingsMutex);
            fogOn = wanted.volumetricFog;
        }
        const unsigned long long now = GetTickCount64();
        if (fogCopyPending && fogStaging && atmoImmediate)
        {
            if (readFogAtlas(atmoImmediate.Get(), fogStaging.Get())) fogCopyPending = false;
        }
        else if (TraceDiagnostics && fogOn && atmoImmediate && now - fogDumpTick >= 60000)
        {
            Microsoft::WRL::ComPtr<ID3D11Resource> fog;
            {
                std::lock_guard lock(heldFogMutex);
                fog = heldFog;
            }
            Microsoft::WRL::ComPtr<ID3D11Texture2D> texture;
            if (fog && SUCCEEDED(fog.As(&texture)))
            {
                D3D11_TEXTURE2D_DESC desc{};
                texture->GetDesc(&desc);
                const bool half = desc.Format == DXGI_FORMAT_R16G16B16A16_TYPELESS || desc.Format == DXGI_FORMAT_R16G16B16A16_FLOAT;
                if (half && !fogStaging)
                {
                    Microsoft::WRL::ComPtr<ID3D11Device> device;
                    atmoImmediate->GetDevice(device.GetAddressOf());
                    D3D11_TEXTURE2D_DESC s = desc;
                    s.MipLevels = 1;
                    s.ArraySize = 1;
                    s.Usage = D3D11_USAGE_STAGING;
                    s.BindFlags = 0;
                    s.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
                    s.MiscFlags = 0;
                    if (device) device->CreateTexture2D(&s, nullptr, fogStaging.GetAddressOf());
                }
                if (half && fogStaging)
                {
                    atmoImmediate->CopySubresourceRegion(fogStaging.Get(), 0, 0, 0, 0, texture.Get(), 0, nullptr);
                    fogCopyPending = true;
                }
            }
            fogDumpTick = now;
        }
    }
    if (upscalerOn.load(std::memory_order_relaxed))
    {
        const unsigned long long now = GetTickCount64();
        if (now - upStatusTick >= 10000)
        {
            upStatusTick = now;
            char text[512];
            up_status(text, sizeof(text));
            emit(("mgsvcs_core: rt4: upscaler: " + std::string(text)).c_str());
        }
        // the post trace: 60 frames after the render size changes (the engine has rebuilt its targets), and every minute
        const auto size = phantom_fx::render_scale::current();
        const std::uint64_t packed = size.width | static_cast<std::uint64_t>(size.height) << 32;
        if (packed != postRenderSize)
        {
            postRenderSize = packed;
            if (packed && TraceDiagnostics) postDue = 60;
        }
        else if (TraceDiagnostics && !postDue && !postActive.load() && now - postLastTick >= 60000) postDue = 1;
        if (const int left = postActive.load())
        {
            postActive = left - 1;
            if (left == 1)
            {
                std::vector<std::string> lines;
                {
                    std::lock_guard lock(postMutex);
                    lines.swap(postLines);
                    postContexts.clear();
                    postLists.clear();
                }
                emit(("mgsvcs_core: rt4: post trace (render " + std::to_string(size.width) + "x" + std::to_string(size.height) + ", "
                    + std::to_string(lines.size()) + " notes; P = their post redirect at the output size, U = their upscaler drew it, "
                    + "G = the game's draw; f = DXGI format; blend = src/dest op):").c_str());
                for (const auto& line : lines) emit(("mgsvcs_core: rt4: post | " + line).c_str());
            }
        }
        else if (postDue && --postDue == 0)
        {
            {
                std::lock_guard lock(postMutex);
                postLines.clear();
                postContexts.clear();
                postLists.clear();
            }
            postLastTick = now;
            postActive = 3;   // through two whole frames
            dumpTaken = false;
        }
        if (dumpIn || dumpOut)
        {
            int in = dumpIn ? writeBmp(dumpIn.Get(), L"trace_dlss_in.bmp") : 1;
            int out = dumpOut ? writeBmp(dumpOut.Get(), L"trace_dlss_out.bmp") : 1;
            if (in != 0) dumpIn.Reset();
            if (out != 0) dumpOut.Reset();
            if ((in != 0 && out != 0) || ++dumpTries > 30)
            {
                emit(("mgsvcs_core: rt4: post trace pictures: DLSS input " + std::string(in == 1 ? "saved" : in == 0 ? "not ready" : "failed")
                    + ", output " + (out == 1 ? "saved" : out == 0 ? "not ready" : "failed") + " (mgsvcs_pfx\\trace_dlss_*.bmp)").c_str());
                dumpIn.Reset();
                dumpOut.Reset();
            }
        }
    }
    if (!lightsWanted.load(std::memory_order_relaxed)) return;

    ++traceFrames;
    if (frameLamps && !frameKick) ++framesLampsNoKick;
    if (frameLamps && !framePoint) ++framesLampsNoPoint;
    if (frameKicks > 1) ++framesTwoKicks;
    frameKick = framePoint = false;
    frameLamps = frameKicks = 0;
    const unsigned long long now = GetTickCount64();
    if (now - traceTick < 10000) return;

    traceTick = now;
    const std::string line = "mgsvcs_core: rt4: lamp lists, " + std::to_string(traceFrames) + " frames: lamp draws run before the frame's kick "
        + std::to_string(lampsBeforeKick) + " (" + std::to_string(listsBeforeKick) + " lists), after it " + std::to_string(lampsAfterKick) + " ("
        + std::to_string(listsAfterKick) + " lists); after a draw point " + std::to_string(lampsAfterPoint) + ", before " + std::to_string(lampsBeforePoint)
        + "; frames with lamps and no kick " + std::to_string(framesLampsNoKick) + ", no draw point " + std::to_string(framesLampsNoPoint)
        + "; frames with 2+ kicks " + std::to_string(framesTwoKicks) + "; lists run inside others " + std::to_string(lampNestedRun)
        + "; lamp frames ended at a draw point " + std::to_string(lampEndsAtPoint) + ", at a present " + std::to_string(lampEndsAtPresent);
    emit(line.c_str());
    lampsBeforeKick = lampsAfterKick = listsBeforeKick = listsAfterKick = lampsBeforePoint = lampsAfterPoint = 0;
    framesLampsNoKick = framesLampsNoPoint = framesTwoKicks = traceFrames = 0;
    lampNestedRun = lampEndsAtPoint = lampEndsAtPresent = 0;
}

ID3D11ShaderResourceView* sun_shadow(UINT width, UINT height)
{
    return gi::sunShadow(width, height);
}

int gi_running()
{
    return gi::running() ? 1 : 0;
}

ID3D11ShaderResourceView* gi_light(UINT width, UINT height)
{
    return gi::light(width, height);
}

ID3D11ShaderResourceView* shadow_debug(UINT width, UINT height)
{
    return gi::shadowDebug(width, height);
}

void status(char* out, size_t size)
{
    try
    {
        copyOut(gi::status(), out, size);
    }
    catch (...)
    {
        copyOut("", out, size);
    }
}

void problem(char* out, size_t size)
{
    try
    {
        copyOut(gi::problem(), out, size);
    }
    catch (...)
    {
        copyOut("", out, size);
    }
}

void lights_problem(char* out, size_t size)
{
    try
    {
        copyOut(phantom_fx::local_lights::problem(), out, size);
    }
    catch (...)
    {
        copyOut("", out, size);
    }
}

void probe(char* out, size_t size)
{
    try
    {
        copyOut(gi::shadowProbe(), out, size);
    }
    catch (...)
    {
        copyOut("", out, size);
    }
}
}
