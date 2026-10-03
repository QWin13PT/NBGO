// ORIGINAL_HASH: 627c7dcb7f702d48
// GAME_BUILD: 1.0.15.4
// Probe only: zero the SSAO upsample UAV (EID 8688 resultBuffer R8).
// Keep in sync with kAoProbeCsSrc in mgsvcs_core.cpp.

RWTexture2D<float> resultBuffer : register(u0);

[numthreads(16, 16, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
    resultBuffer[id.xy] = 0.0;
}
