// RT stage R1 (ray-traced reflections): the reflection ray's direction, shared by the in-game ray pass (rt_vis_cs.hlsl) and the
// offline test (tests/rt/rt_refl_test_cs.hlsl). V = from the eye to the point, n = shading normal, gn = geometric normal, both
// facing the eye; rough = Fox's G-buffer roughness (0 mirror .. 1); u = two uniform randoms in 0..1.
#ifndef RT_REFL_HLSLI
#define RT_REFL_HLSLI

void ReflFrame(float3 n, out float3 t, out float3 b)
{
    float3 up = abs(n.y) < 0.95 ? float3(0, 1, 0) : float3(1, 0, 0);
    t = normalize(cross(up, n));
    b = cross(n, t);
}

// the spread of a rough surface's reflection, as the tangent of the cone's half angle: GGX-like, growing with roughness^2
// (roughness 0.2: ~1.6 deg, 0.4: ~6.4 deg, 0.6: ~14 deg)
float ReflConeTan(float rough)
{
    return 0.7 * rough * rough;
}

// the mirror direction of V about n, spread uniformly over the roughness cone, kept above the geometric surface (a bumpy shading
// normal can tip the mirror direction below it)
float3 ReflRayDir(float3 V, float3 n, float3 gn, float rough, float2 u)
{
    float3 d = reflect(V, n);
    float c = ReflConeTan(rough);
    if (c > 1e-4)
    {
        float3 t, b;
        ReflFrame(d, t, b);
        float rr = sqrt(u.x) * c;
        float ph = 6.28318531 * u.y;
        d = normalize(d + t * (rr * cos(ph)) + b * (rr * sin(ph)));
    }
    if (dot(d, gn) <= 0.0)
    {
        d = normalize(d - gn * (2.0 * dot(d, gn)));
    }
    return d;
}
#endif
