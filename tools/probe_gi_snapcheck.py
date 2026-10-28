"""ADR-0064: what the probe GI light did to a Home snapshot (in-game, mgsvcs_probe_light.h).

A snapshot keeps Fox's ambient light buffer right after its upsample (UPSAMPLE) and the buffer after our ambient passes
(AMB_OURS: our cloud-shade recolour and, with the probe light on, Fox x (1 - coverage) + probes x coverage), plus the
combine's inputs (diffuse light, albedo, the GI target t14, the settings row 9 = probe flag). This prints, over the
surface pixels, how our ambient compares with Fox's and how big the bounce term is, in bands of distance, so a probe-on
and a probe-off snapshot (and the vanilla "_fox" frame) can be read side by side.

    python tools/probe_gi_snapcheck.py <snapshot folder> [<snapshot folder> ...]
"""

import os
import sys

import numpy as np

sys.path.insert(0, os.path.dirname(__file__))
from ref_io import Scene  # noqa: E402

LUMA = np.array([0.2126, 0.7152, 0.0722], np.float32)


def lum(a):
    return a[..., :3] @ LUMA


def half_to_full(t, h, w):
    return np.repeat(np.repeat(t, 2, 0), 2, 1)[:h, :w]


def report(folder):
    s = Scene(folder)
    # the two light buffers recorded at the UPSAMPLE / AMB_OURS events (TEX lines right after each event)
    rids = {}
    tag = None
    for line in open(os.path.join(folder, "scene.txt"), encoding="utf-8", errors="replace"):
        p = line.split()
        if not p:
            continue
        if p[0] == "EVENT":
            tag = p[1]
        elif p[0] == "TEX" and tag in ("UPSAMPLE", "AMB_OURS") and tag not in rids:
            rids[tag] = int(p[1])
    up = s.texture(rids["UPSAMPLE"])
    amb = s.texture(rids["AMB_OURS"])
    depth = s.srv_texture("COMBINE", 11)[..., 0]
    diff = s.srv_texture("COMBINE", 9)
    alb = s.srv_texture("COMBINE", 8)
    h, w = depth.shape
    try:
        gi = half_to_full(s.srv_texture("COMBINE", 14), h, w)
    except Exception:
        gi = np.zeros((h, w, 4), np.float32)
    try:
        prm = s.cb("COMBINE", "cMgsvcsParams").reshape(-1)
    except Exception:
        prm = np.zeros(40, np.float32)
    sc = s.cb("COMBINE", "cPSScene")
    proj = sc[21]
    surf = depth > 0.0
    vz = np.where(surf, proj[2] / np.maximum(depth - proj[3], 1e-9), 1e9)
    print(f"== {os.path.basename(folder.rstrip('/\\\\'))}: {w}x{h}, surface pixels {surf.mean() * 100:.1f} %")
    pg = prm[36:40] if prm.size >= 40 else np.zeros(4)
    print(f"   combine row 9 (probe GI): light {pg[0]:.0f} view {pg[1]:.0f} | GI intensity {prm[0]:.2f}, ambient level {prm[13]:.2f}")
    lu, la, ld, lg = lum(up), lum(amb), lum(diff), lum(gi)
    for name, m in (("all", surf), ("0-5 m", surf & (vz < 5)), ("5-15 m", surf & (vz >= 5) & (vz < 15)),
                    ("15-40 m", surf & (vz >= 15) & (vz < 40)), ("40 m +", surf & (vz >= 40))):
        if m.sum() < 100:
            continue
        r = la[m] / np.maximum(lu[m], 1e-6)
        # bounce term relative to the ambient it is added to (t14 is added before the albedo multiply)
        g = lg[m] / np.maximum(la[m], 1e-6)
        print(f"   {name:8s} {m.mean() * 100:5.1f} % px | Fox ambient mean {lu[m].mean():.4f} -> ours {la[m].mean():.4f} "
              f"(x{la[m].mean() / max(lu[m].mean(), 1e-9):.2f}; median ratio {np.median(r):.2f}, p10 {np.percentile(r, 10):.2f}, "
              f"p90 {np.percentile(r, 90):.2f}) | bounce t14 / ambient median {np.median(g):.2f} | diffuse light mean {ld[m].mean():.4f}")
    # colour of the ambient (chromaticity of the mean), Fox vs ours
    m = surf
    cu = up[m][:, :3].mean(0)
    ca = amb[m][:, :3].mean(0)
    print(f"   ambient colour (mean rgb / its luminance): Fox {np.round(cu / max(cu @ LUMA, 1e-9), 2)} ours {np.round(ca / max(ca @ LUMA, 1e-9), 2)}")
    return up, amb, depth, alb


if __name__ == "__main__":
    for f in sys.argv[1:]:
        report(f)
