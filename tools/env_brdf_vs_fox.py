"""Fox's sky-reflection weight vs a modern split-sum environment BRDF, per Fox G-buffer roughness (analysis/materials.md).

Fox (sun pass ES, our copy in src/shaders/custom/sun_light_ps.hlsl): specularMap * F(N.V, F0) * (1 - r) / 2, before the
sun-shadow scale. Modern: F0 * A + B (Karis' split sum, GGX + height-uncorrelated Smith, importance sampled), with
alpha^2 = 2 / (n + 2) and n = 2 exp(7.6 (1 - r)) (the GGX that matches Fox's lobe width, src/shaders/common/sun_brdf.hlsli).
Both weights multiply the same reflected light, so the ratio says how much of a modern reflection Fox keeps.
Offline, no inputs: python tools/env_brdf_vs_fox.py
"""
import numpy as np

F0 = 0.04
SAMPLES = 400000
# name, G-buffer roughness, specular map (typical values, analysis/materials.md tables)
SURFACES = [("terrain", 0.96, 0.9), ("rock", 0.82, 0.9), ("skin", 0.66, 0.66), ("rifle", 0.55, 0.9)]


def env_brdf(a2, nv, rng):
    v = np.array([np.sqrt(1.0 - nv * nv), 0.0, nv])
    u1, u2 = rng.random(SAMPLES), rng.random(SAMPLES)
    phi = 2.0 * np.pi * u1
    ct = np.sqrt((1.0 - u2) / (1.0 + (a2 - 1.0) * u2))
    st = np.sqrt(1.0 - ct * ct)
    h = np.stack([st * np.cos(phi), st * np.sin(phi), ct], 1)
    vh = h @ v
    l = 2.0 * vh[:, None] * h - v
    nl, nh = l[:, 2], h[:, 2]

    def g1(x):
        return 2.0 * x / (x + np.sqrt(a2 + (1.0 - a2) * x * x))

    gvis = np.where(nl > 0.0, g1(np.maximum(nl, 1e-6)) * g1(nv) * vh / (nh * nv), 0.0)
    fc = (1.0 - vh) ** 5
    return np.mean((1.0 - fc) * gvis), np.mean(fc * gvis)


def main():
    rng = np.random.default_rng(1)
    for name, r, spec in SURFACES:
        n = 2.0 * np.exp(7.6 * (1.0 - r))
        a2 = 2.0 / (n + 2.0)
        for nv in (1.0, 0.5, 0.2):
            a, b = env_brdf(a2, nv, rng)
            modern = F0 * a + b
            fox = spec * (F0 + (1.0 - F0) * (1.0 - nv) ** 5) * (1.0 - r) * 0.5
            print(f"{name:8s} r={r:.2f} alpha={np.sqrt(a2):.2f} N.V={nv:.1f}  modern={modern:.4f}  fox={fox:.4f}  "
                  f"fox/modern={fox / modern:.2f}")


if __name__ == "__main__":
    main()
