#pragma once
// Shim for Phantom FX's performance.hpp (ADR-0069): the vendored ray-tracing core names its passes for the cost table;
// our plugin times its own way, so timing here does nothing. Same names and enum order as Phantom FX e4af1ef.
#include <d3d11.h>
#include <array>
#include <cstddef>
#include <cstdint>

namespace phantom_fx::performance
{
enum class Pass : std::size_t
{
    UpscalerInputs, Upscaler, UpscalerOutput,
    SunTrace, SunLight, LampTraces, LampShadows,
    OcclusionPrefilter, OcclusionMarch, OcclusionDenoise, OcclusionApply,
    LightPrefilter, LightMarch, LightDenoise, LightUpsample,
    FogPass, SkyTables, FogShadow, FogScattering, FogIntegration, Sky,
    GiInputs, GiProbeLight, GiCombine, GiWait, LocalLights,
    RayTracedScene, SunShadowRays, SunShadowDenoiser, LightShadowRays, LightShadowFilter, GiRays, GiDenoiser,
    HdrEncode, HdrDecode, HdrGrade,
    Count
};

using Milliseconds = std::array<float, static_cast<std::size_t>(Pass::Count)>;

class Timed
{
public:
    Timed(ID3D11DeviceContext*, Pass) noexcept {}
    void next(Pass) noexcept {}
    void end() noexcept {}
};

// The D3D12 queue's per-pass times; kept for our log (pfx_bridge.hpp).
void timedOnDirect3D12(const Milliseconds& passes) noexcept;
}
