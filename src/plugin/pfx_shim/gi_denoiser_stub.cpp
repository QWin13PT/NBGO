// Stand-in for Phantom FX's gi_denoiser.cpp (ADR-0069) until NVIDIA's NRD library is built (layer L4, the light). Making the
// denoiser fails, so the global illumination's light cannot start; the sun's ray-traced shadows do not use it.
#include "gi_denoiser.hpp"

#include <stdexcept>

namespace phantom_fx::gi_denoiser
{
Denoiser::Denoiser(ID3D12Device* device, UINT width, UINT height) : device(device), width(width), height(height)
{
    throw std::runtime_error("the light's denoiser (NVIDIA NRD) is not built yet (ADR-0069 L4)");
}

Denoiser::~Denoiser() = default;

void Denoiser::record(ID3D12GraphicsCommandList4&, const Camera&, const Textures&, std::uint32_t, float) {}

D3D12_CPU_DESCRIPTOR_HANDLE Denoiser::cpuAt(UINT) const
{
    return {};
}

D3D12_GPU_DESCRIPTOR_HANDLE Denoiser::gpuAt(UINT) const
{
    return {};
}
}
