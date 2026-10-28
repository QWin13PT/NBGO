// ADR-0070 (2026-10-28): companion mode's link to ReShade. With Phantom FX (a ReShade add-on) building the final picture
// (DLSS output, the HUD at full size, HDR), what we drew after the game's last 2D pass was drawn over: our menu (Insert),
// photo mode (Delete) and hit marker never showed. ReShade's reshade_present event comes after the add-ons' present work
// and before ReShade's own overlay, on the frame about to be shown: we register our plugin as an add-on and draw there.
// Only ReShade's own headers (third_party/reshade, BSD-3, v6.8.0) and Direct3D 11 here: the core calls the C entry points
// below (it is built without these headers).

#include <windows.h>
#include <d3d11.h>
#include <cstdint>

#include "reshade_events.hpp"

namespace
{
// As reshade.hpp's RESHADE_API_VERSION for these headers (6.8.0); reshade.hpp itself is not included (it needs the overlay
// header, left out)
constexpr uint32_t ApiVersion = 20;

using RegisterAddonFn = bool(__stdcall*)(void* module, uint32_t api_version);
using RegisterEventFn = void(__stdcall*)(reshade::addon_event ev, void* callback);
using PresentCallback = void (*)(ID3D11DeviceContext* context, ID3D11Resource* backBuffer);

PresentCallback presentCallback = nullptr;

// The module that exports ReShade's add-on entry points (its dxgi.dll here); as reshade.hpp finds it
HMODULE reshadeModule()
{
    HMODULE dxgi = GetModuleHandleW(L"dxgi.dll");
    if (dxgi != nullptr && GetProcAddress(dxgi, "ReShadeRegisterAddon") != nullptr) return dxgi;
    HMODULE d3d11 = GetModuleHandleW(L"d3d11.dll");
    if (d3d11 != nullptr && GetProcAddress(d3d11, "ReShadeRegisterAddon") != nullptr) return d3d11;
    return nullptr;
}

void __stdcall onReshadePresent(reshade::api::effect_runtime* runtime)
{
    if (presentCallback == nullptr || runtime == nullptr) return;
    reshade::api::device* device = runtime->get_device();
    if (device == nullptr || device->get_api() != reshade::api::device_api::d3d11) return;
    reshade::api::command_queue* queue = runtime->get_command_queue();
    reshade::api::command_list* list = queue != nullptr ? queue->get_immediate_command_list() : nullptr;
    if (list == nullptr) return;
    auto* context = reinterpret_cast<ID3D11DeviceContext*>(list->get_native());
    auto* backBuffer = reinterpret_cast<ID3D11Resource*>(runtime->get_current_back_buffer().handle);
    if (context != nullptr && backBuffer != nullptr) presentCallback(context, backBuffer);
}
}

// 1 = registered with ReShade (as an add-on of our own module) and the present callback is in place
extern "C" int reshade_glue_register(HMODULE self, PresentCallback callback)
{
    HMODULE reshade = reshadeModule();
    if (reshade == nullptr || self == nullptr || callback == nullptr) return 0;
    auto registerAddon = reinterpret_cast<RegisterAddonFn>(GetProcAddress(reshade, "ReShadeRegisterAddon"));
    auto registerEvent = reinterpret_cast<RegisterEventFn>(GetProcAddress(reshade, "ReShadeRegisterEvent"));
    if (registerAddon == nullptr || registerEvent == nullptr || !registerAddon(self, ApiVersion)) return 0;
    presentCallback = callback;
    registerEvent(reshade::addon_event::reshade_present, reinterpret_cast<void*>(&onReshadePresent));
    return 1;
}
