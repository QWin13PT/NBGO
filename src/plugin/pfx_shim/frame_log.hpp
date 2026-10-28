#pragma once
// Shim for Phantom FX's frame_log.hpp (ADR-0069 am. 15): their F10 frame recording is not part of our plugin, so no frame
// is ever being recorded (local_lights.cpp asks).
#include <filesystem>

namespace phantom_fx::frame_log
{
inline std::filesystem::path recordingDirectory()
{
    return {};
}
}
