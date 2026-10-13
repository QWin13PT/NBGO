"""Offline material census for an exported sun-light draw (captures/emu/<name>/, see tools/rdc_export_draws.py).

Decodes Fox's G-buffer 'specular' target (SunLight PS t1) and the material table (t10), and characterises the
specular LUT (t8 g_lut2) against normalized Blinn-Phong. Pure numpy, no game or RenderDoc needed.

Usage: python tools/material_census.py [emu_dir] [spec_id] [table_id] [lut_id] [width] [height]
Defaults match captures/emu/water_River_africa_sun (2183 / 5100 / 139, 2560x1440).
Channel meaning (from src/shaders/custom/sun_light_ps.hlsl): t1 = (roughness, specularMap, materialIndex, translucent);
table row 0 = (specColor.rgb, translucency scale), row 1 = (F0, ?, ?, anisoRoughness), indexed by materialIndex.
"""
import sys
import os
import numpy as np

d = sys.argv[1] if len(sys.argv) > 1 else r"captures\emu\water_River_africa_sun"
sid, tid, lid = (sys.argv[2:5] + ["2183", "5100", "139"][len(sys.argv[2:5]):])[:3]
W, H = (int(sys.argv[5]), int(sys.argv[6])) if len(sys.argv) > 6 else (2560, 1440)
ld = lambda i: np.fromfile(os.path.join(d, f"tex_{i}_m0_s0.bin"), np.uint8)

s = ld(sid).reshape(H, W, 4)                     # BGRA bytes
rough, smap, idx, trans = s[..., 2], s[..., 1], s[..., 0], s[..., 3]
tab = ld(tid).reshape(2, 256, 4)
v, c = np.unique(idx, return_counts=True)
print("materialIndex  share  specRGB  translScale  F0  aniso | mean roughness / specMap / translucent (bytes)")
for i in np.argsort(-c)[:25]:
    k = v[i]; m = idx == k; r0, r1 = tab[0, k], tab[1, k]
    print(f"{k:4d} {100*c[i]/idx.size:6.2f}%  ({r0[2]},{r0[1]},{r0[0]}) {r0[3]:3d}  {r1[2]:3d}  {r1[3]:3d} | "
          f"{rough[m].mean():5.1f} {smap[m].mean():5.1f} {trans[m].mean():5.1f}")

t = ld(lid).reshape(16, 16, 64, 4).astype(float) / 255   # [aniso][roughness][HN]
x, y = t[..., 2] ** 2, t[..., 1] ** 2
tx = lambda hn: (hn ** 2 * 0.984375 + 0.0078125) * 64 - 0.5
ty = lambda r: (r ** 2 * 0.9375 + 0.03125) * 16 - 0.5
def samp(hn, r, z=0):
    fx, fy = tx(hn), ty(r); x0 = int(np.clip(fx // 1, 0, 62)); y0 = int(np.clip(fy // 1, 0, 14)); ax, ay = fx - x0, fy - y0
    b = lambda a: (a[z, y0, x0] * (1 - ax) * (1 - ay) + a[z, y0, x0 + 1] * ax * (1 - ay)
                   + a[z, y0 + 1, x0] * (1 - ax) * ay + a[z, y0 + 1, x0 + 1] * ax * ay)
    return b(x) / max(b(y), 1e-6)
print("\nroughness  lobe peak (HN=1)  half-peak HN  Blinn n  normalized-Blinn peak (n+2)/2pi")
for r in np.arange(0.4, 1.01, 0.1):
    hs = np.linspace(0.5, 1, 2001); vv = np.array([samp(h, r) for h in hs]); pk = vv.max(); hh = hs[np.argmax(vv >= pk / 2)]
    n = np.log(.5) / np.log(hh)
    print(f"{r:5.2f} {pk:12.3f} {hh:12.4f} {n:9.1f} {(n+2)/(2*np.pi):12.3f}")
