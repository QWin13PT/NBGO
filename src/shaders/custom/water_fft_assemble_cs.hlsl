// Unpack the inverse FFTs into the textures the water shaders sample (ADR-0031 W2/W4).
//   u0 displacement (RGBA16F x3): xyz = (Dx, Dy, Dz) metres, w = Jacobian of the horizontal map
//   u1 slopes       (RGBA16F x3): (sx, sz, sx^2, sz^2) -> mipmapped by the plugin; a filtered mip gives
//                    mean and variance of the slope (LEAN mapping, Olano & Baker 2010), which is how
//                    distant water keeps the right sun glitter / aureole width instead of aliasing.
//   u2 foam         (RGBA16F x3, mipmapped): whitecaps after Ocean-URP (Ivan Pensionerov, MIT, 2023), see below:
//                    x = dDx/dz, y = threshold term, zw = remembered squeeze (1 - Jminus, 1 - J) of cascade 0.
//   u3 derivatives  (RGBA16F x3, mipmapped): (dDy/dx, dDy/dz, dDx/dx, dDz/dz) -> normals from the SUM of all
//                    cascades: slope = sum(dDy) / (1 + sum(dDx/dx, dDz/dz)) (a crest squeezed by the long waves
//                    steepens the short ones riding on it).
// The (-1)^(x+y) factor undoes the centred spectrum layout (k index - N/2).

#define N 256

cbuffer cMgsvcsWaterFft : register(b13)
{
    float4 g_tile;
    float4 g_wind;
    float4 g_cut;
    float4 g_shape;
    float4 g_time;     // x time, y loop period, z dt (s), w unused
    float4 g_post;     // x height scale, y choppiness, z foam bias (J), w foam decay (s)
    float4 g_post2;    // x foam persistence (0..1), y foam on (0/1)
};

Texture2DArray<float4> g_a : register(t0);
Texture2DArray<float4> g_b : register(t1);
Texture2DArray<float4> g_foamPrev : register(t2);
RWTexture2DArray<float4> g_disp : register(u0);
RWTexture2DArray<float4> g_slope : register(u1);
RWTexture2DArray<float4> g_foam : register(u2);
RWTexture2DArray<float4> g_deriv : register(u3);

[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
    float sgn = ((id.x + id.y) & 1) ? -1.0 : 1.0;
    float4 a = g_a[id] * sgn;
    float4 b = g_b[id] * sgn;
    float hs = g_post.x;
    float lam = g_post.y;
    float dx = a.x * hs * lam;
    float dz = a.y * hs * lam;
    float dy = a.z * hs;
    float dxdz = a.w * hs * lam;
    float dydx = b.x * hs;
    float dydz = b.y * hs;
    float dxdx = b.z * hs * lam;
    float dzdz = b.w * hs * lam;
    float jac = (1.0 + dxdx) * (1.0 + dzdz) - dxdz * dxdz;
    float sx = dydx / max(1.0 + dxdx, 0.2);
    float sz = dydz / max(1.0 + dzdz, 0.2);
    g_disp[id] = float4(dx, dy, dz, jac);
    g_slope[id] = float4(sx, sz, sx * sx, sz * sz);

    g_deriv[id] = float4(dydx, dydz, dxdx, dzdz);

    float jxx = 1.0 + dxdx;
    float jzz = 1.0 + dzdz;
    float jminus = 0.5 * (jxx + jzz) - 0.5 * sqrt((jxx - jzz) * (jxx - jzz) + 4.0 * dxdz * dxdz);
    // x: dDx/dz for the pixel shader, which sums the Jacobian MATRIX over the cascades (with dDx/dx, dDz/dz from
    // u3) and takes J and its smallest eigenvalue once, for the real summed surface. (Per-cascade eigenvalues
    // carry a positive bias each, ~0.1: summed, the whole sea sat at the threshold.) y: 1 - threshold on
    // cascade 0 (always fully weighted), 0 elsewhere: the summed y is the threshold the shader needs.
    // zw: trails. Only breakers of the long waves are remembered (cascade 0 holds every wave over 10.5 m,
    // where real whitecaps come from; summing remembered maxima of several cascades never coincide), at the
    // same threshold loosened by persistence x 0.1, decaying over the foam lifetime (slower with persistence).
    // A looser memory sat near the threshold everywhere: a crest passes every few seconds and refreshed it.
    float persist = saturate(g_post2.x);
    float2 squeeze = float2(1.0 - jminus, 1.0 - jac);
    float shiftKept = 1.0 - g_post.z - 0.1 * persist;
    float rate = 0.25 / max(g_post.w, 0.1) * (1.5 - persist);
    float2 kept = g_foamPrev[id].zw - rate * g_time.z;
    kept = id.z == 0 ? max(max(squeeze - shiftKept, kept), -1.0) : 0.0;
    float2 now = float2(dxdz, id.z == 0 ? 1.0 - g_post.z : 0.0);
    g_foam[id] = g_post2.y > 0.5 ? float4(now, kept) : float4(now, -1.0, -1.0);
}
