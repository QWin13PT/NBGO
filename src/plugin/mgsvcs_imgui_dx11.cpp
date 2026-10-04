// Dear ImGui DX11 backend (third_party/imgui, MIT), compiled here so the menu can point it at the
// game's deferred context for one draw. The vendored file is not modified.
#include "backends/imgui_impl_dx11.cpp"

void mgsvcs_imgui_dx11_set_context(ID3D11DeviceContext* ctx)
{
    ImGui_ImplDX11_Data* bd = ImGui_ImplDX11_GetBackendData();
    if (bd != nullptr)
    {
        bd->pd3dDeviceContext = ctx;  // no AddRef: the menu restores the immediate context after drawing
    }
}
