// Domain shader for river v3 (ADR-0037): displaces Fox's tessellated river surface from the flow solution.
// Pair: water_river_tess_hs.hlsl (hull shader, unchanged). See river_tess3.hlsli.
#include "river_tess3.hlsli"

[domain("tri")]
RiverCP main(RiverPC pc, float3 b : SV_DomainLocation, const OutputPatch<RiverCP, 3> p)
{
    return RiverDomain3(pc, b, p);
}
