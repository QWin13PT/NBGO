// Hull shader for 3D rivers (ADR-0031 amendment 3): passes Fox's river VS output through, tessellation
// factors from the screen-space edge length near the camera. See water_river_tess.hlsli.
#include "water_river_tess.hlsli"

[domain("tri")]
[partitioning("fractional_odd")]
[outputtopology("triangle_cw")]
[outputcontrolpoints(3)]
[patchconstantfunc("RiverPatchConstants")]
[maxtessfactor(32.0)]
RiverCP main(InputPatch<RiverCP, 3> p, uint i : SV_OutputControlPointID)
{
    return p[i];
}
