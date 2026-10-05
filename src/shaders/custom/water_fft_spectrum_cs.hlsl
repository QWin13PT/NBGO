// Per-frame ocean spectrum: h(k,t) and the seven derived spectra, packed two-per-complex for the IFFT
// (ADR-0031 W2). Tessendorf 2001: h(k,t) = h0(k) e^{i w t} + conj(h0(-k)) e^{-i w t};
// horizontal displacement D = -i k/|k| h; slopes i k h. Two real fields share one complex
// signal (A + iB) because each spectrum is Hermitian, so the IFFT returns a + i b.
//
// t0 h0 (256x256x3, from water_fft_init_cs)
// u0 spectrum A: (Dx + i Dz, Dy + i dDx/dz)       u1 spectrum B: (dDy/dx + i dDy/dz, dDx/dx + i dDz/dz)

#define N 256

cbuffer cMgsvcsWaterFft : register(b13)
{
    float4 g_tile;     // tile size (m) per cascade; w seed
    float4 g_wind;
    float4 g_cut;
    float4 g_shape;
    float4 g_time;     // x time (s, wrapped at g_time.y), y loop period (s)
};

Texture2DArray<float4> g_h0 : register(t0);
RWTexture2DArray<float4> g_specA : register(u0);
RWTexture2DArray<float4> g_specB : register(u1);

static const float G = 9.81;
static const float PI = 3.14159265;

float2 CMul(float2 a, float2 b) { return float2(a.x * b.x - a.y * b.y, a.x * b.y + a.y * b.x); }
float2 CMulI(float2 a) { return float2(-a.y, a.x); }

[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
    uint c = id.z;
    float L = c == 0 ? g_tile.x : (c == 1 ? g_tile.y : g_tile.z);
    float2 k = (2.0 * PI / L) * float2(int2(id.xy) - N / 2);
    float kl = length(k);
    float4 h0 = g_h0[id];
    // Quantised dispersion so the animation loops exactly every g_time.y seconds (no float drift).
    float w0 = 2.0 * PI / max(g_time.y, 1.0);
    float omega = floor(sqrt(G * kl) / w0) * w0;
    float ph = omega * g_time.x;
    float2 e = float2(cos(ph), sin(ph));
    float2 h = CMul(h0.xy, e) + CMul(h0.zw, float2(e.x, -e.y));
    float2 kn = kl > 1e-6 ? k / kl : 0.0;
    float2 dx = CMulI(h) * -kn.x;          // -i kx/k h
    float2 dz = CMulI(h) * -kn.y;
    float2 dydx = CMulI(h) * k.x;          // i kx h
    float2 dydz = CMulI(h) * k.y;
    float invk = kl > 1e-6 ? 1.0 / kl : 0.0;
    float2 dxdx = h * (k.x * k.x * invk);  // (i kx)(-i kx/k) h
    float2 dzdz = h * (k.y * k.y * invk);
    float2 dxdz = h * (k.x * k.y * invk);
    // pack A + iB
    float2 p0 = dx + CMulI(dz);
    float2 p1 = h + CMulI(dxdz);
    float2 p2 = dydx + CMulI(dydz);
    float2 p3 = dxdx + CMulI(dzdz);
    g_specA[id] = float4(p0, p1);
    g_specB[id] = float4(p2, p3);
}
