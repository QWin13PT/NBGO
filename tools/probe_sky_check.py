"""ADR-0064 amendment 12: why the probes must turn Fox's sky map back into radiance.

Fox's sky irradiance map holds, for each direction, the light on a surface facing that way (cosine mean, an order-2 SH
fit, FINDINGS 2026-10-23). probe_update_cs.hlsl SkyRadiance: L(d) = 4 e(d) + 1.5 o(d) - 3 E0. This checks, on a made-up sky,
that a probe under open sky then gives back Fox's own ambient (and that reading the map as radiance does not).
Run: python tools/probe_sky_check.py"""
import numpy as np
rng = np.random.default_rng(1)
def sh9(d):
    x, y, z = d[..., 0], d[..., 1], d[..., 2]
    return np.stack([0.282095*np.ones_like(x), 0.488603*y, 0.488603*z, 0.488603*x,
                     1.092548*x*y, 1.092548*y*z, 0.315392*(3*z*z-1), 1.092548*x*z, 0.546274*(x*x-y*y)], -1)
# a "sky": bright above (y up), sun lobe, dark below
def sky(d):
    s = np.array([0.4, 0.7, 0.3]); s /= np.linalg.norm(s)
    return np.where(d[..., 1] > 0, 1.0 + 0.6*d[..., 1], 0.15) + 8.0*np.maximum(d @ s, 0)**16
N = 400000
d = rng.normal(size=(N, 3)); d /= np.linalg.norm(d, axis=1, keepdims=True)
Lc = (sky(d)[:, None] * sh9(d)).mean(0) * 4*np.pi          # radiance SH (order 2)
A = np.array([1, 2/3, 2/3, 2/3, 1/4, 1/4, 1/4, 1/4, 1/4])   # cosine-mean kernel per band (Fox units = E / pi)
Ec = Lc * A
E = lambda v: sh9(v) @ Ec
axes = np.array([[1,0,0],[-1,0,0],[0,1,0],[0,-1,0],[0,0,1],[0,0,-1.]])
E0 = E(axes).mean()
def Lfix(v):
    a, b = E(v), E(-v)
    return np.maximum(4*(a+b)/2 + 1.5*(a-b)/2 - 3*E0, 0)
for name, Lf in [("old L = E", E), ("fixed", Lfix), ("exact SH radiance", lambda v: sh9(v) @ Lc)]:
    out = []
    for n in [np.array([0,1.,0]), np.array([1.,0,0]), np.array([0,0.6,0.8]), np.array([0,-1.,0])]:
        c = np.maximum(d @ n, 0)
        Ep = (Lf(d) * c).mean() * 4           # cosine mean: (1/pi) * integral = 4 * mean(L c) over the sphere
        out.append(f"{Ep / E(n[None])[0]:.3f}")
    print(f"{name:18s} probe / Fox at up, side, tilted, down: {' '.join(out)}")
