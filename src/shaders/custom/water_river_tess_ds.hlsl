// Domain shader for 3D rivers (ADR-0031 amendment 3): displaces Fox's river surface and tilts its tangent
// frame; outputs Fox's river VS signature for Fox's own pixel shader. See water_river_tess.hlsli.
#include "water_river_tess.hlsli"

[domain("tri")]
RiverCP main(RiverPC pc, float3 b : SV_DomainLocation, const OutputPatch<RiverCP, 3> p)
{
    return RiverDomain(pc, b, p);
}
