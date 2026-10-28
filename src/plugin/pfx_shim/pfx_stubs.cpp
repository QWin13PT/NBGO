// Stand-ins for the Phantom FX modules their upscaler configures but our build does not run (ADR-0069 am. 16 step 2). Their
// headers are vendored unchanged; only the functions the upscaler calls are here, doing nothing:
// - shadows: their PCSS is ported into our sun pass (am. 12), the rays' sun shadow is applied by mgsvcs_rt4.h, and Bend's
//   screen-space shadows are not taken.
// - indirect_light: our mgsvcs_rt4.h applies the ray-traced GI (rt4_gi_upscale / rt4_gi_resolve); GTVBAO and SSILVB are not
//   taken. Its specularTarget is in pfx_bridge.cpp.
// - photo_mode: ours (ADR-0045).
// - hdr: a later step of am. 16 (their real file replaces this then). Until then HDR is off and the scene target keeps the
//   game's format. (The atmosphere's stand-in left in step 3: their atmosphere.cpp is built.)
#include "hdr.hpp"
#include "indirect_light.hpp"
#include "photo_mode.hpp"
#include "shadows.hpp"

namespace phantom_fx
{
namespace shadows
{
void configure(const Options&) noexcept {}
}

namespace indirect_light
{
void configure(const Options&) noexcept {}
}

namespace photo_mode
{
void setFNumber(float) noexcept {}
}

namespace hdr
{
bool active() noexcept
{
    return false;
}

void configure(const Options&) noexcept {}

// Their hdr.cpp: the game's scene target format while HDR is off.
DXGI_FORMAT sceneFormat() noexcept
{
    return DXGI_FORMAT_B8G8R8A8_TYPELESS;
}

OutputShader::OutputShader(ID3D11DeviceContext*) noexcept {}

OutputShader::~OutputShader() = default;
}
}
