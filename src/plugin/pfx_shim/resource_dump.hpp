#pragma once
// Shim for Phantom FX's resource_dump.hpp (ADR-0069 am. 15): their developer dumps of textures. local_lights.cpp names
// saveTexture for its frame recording, which never runs here (frame_log.hpp), so it saves nothing.
#include <dxgiformat.h>
#include <filesystem>

struct ID3D11DeviceContext;
struct ID3D11Resource;

namespace phantom_fx
{
inline bool saveTexture(ID3D11DeviceContext*, ID3D11Resource*, DXGI_FORMAT, const std::filesystem::path&)
{
    return false;
}
}
