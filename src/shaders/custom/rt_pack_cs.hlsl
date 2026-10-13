// Hardware ray tracing test (ADR-0042 step 1b): copies one frame's stream-out triangles (float4 per vertex, world - E) into the
// texture shared with the D3D12 device, 4096 vertices per row. D3D11 cannot share or copy a buffer into a texture, so this pass
// does it; the D3D12 side copies the rows back into a plain vertex buffer for the BLAS build.
// t0 stream-out buffer (R32G32B32A32_FLOAT view), u0 shared texture, b0 x = vertex count.

cbuffer cMgsvcsRtPack : register(b0)
{
    uint4 g_pack;
};

Buffer<float4> g_so : register(t0);
RWTexture2D<float4> g_geom : register(u0);

[numthreads(256, 1, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
    uint i = id.y * 65535u * 256u + id.x;
    if (i >= g_pack.x)
    {
        return;
    }
    g_geom[uint2(i & 4095u, i >> 12)] = g_so[i];
}
