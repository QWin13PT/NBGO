"""Turn an in-game water simulation dump (End key, ADR-0031 W9) into images + numbers.

Usage: python tools/water_dump_view.py <game folder or dir with mgsvcs_water_dumpN_*.bin> [N] [out dir]
Writes captures/results/water_dumpN_*.png:
  depth     Fox surface - bed where the river is known (blue = deep, white = 0), red = bed above surface (dry/obstacle)
  flow      simulated velocity (hue = direction, brightness = speed), grey = no river
  foam      simulated foam (white)
  foxflow   Fox flow target reported by the river shader (same colouring as flow)
Prints statistics (how much of the river is dry / foamed, speeds, flow-target spread).
The grid is toroidal (cell = world / 0.25 m mod 512), so the river can appear split across edges.
"""

from __future__ import annotations

import sys
from pathlib import Path

import numpy as np
from PIL import Image

N = 512


def load(d: Path, n: int, name: str, comps: int, dtype, size: int = N) -> np.ndarray | None:
    p = d / f"mgsvcs_water_dump{n}_{name}.bin"
    if not p.is_file():
        return None
    return np.fromfile(p, dtype=dtype).reshape(size, size, comps).astype(np.float32)


def hsv_flow(u: np.ndarray, v: np.ndarray, mask: np.ndarray, scale: float = 3.0) -> np.ndarray:
    ang = (np.arctan2(v, u) / (2 * np.pi)) % 1.0
    mag = np.clip(np.hypot(u, v) / scale, 0, 1)
    h6 = ang * 6
    i = np.floor(h6).astype(int) % 6
    f = h6 - np.floor(h6)
    p, q, t = np.zeros_like(f), 1 - f, f
    r = np.choose(i, [1, q, p, p, t, 1])
    g = np.choose(i, [t, 1, 1, q, p, p])
    b = np.choose(i, [p, p, t, 1, 1, q])
    rgb = np.stack([r, g, b], -1) * mag[..., None]
    rgb[~mask] = 0.25
    return rgb


def main() -> int:
    d = Path(sys.argv[1]) if len(sys.argv) > 1 else Path(".")
    n = int(sys.argv[2]) if len(sys.argv) > 2 else 1
    out = Path(sys.argv[3]) if len(sys.argv) > 3 else Path("captures/results")
    out.mkdir(parents=True, exist_ok=True)
    ter = load(d, n, "terrain_rgba32f_512", 4, np.float32)
    o = load(d, n, "out_rgba16f_512", 4, np.float16)
    st = load(d, n, "state_rgba16f_512", 4, np.float16)
    if ter is None or o is None or st is None:
        print("dump files not found in", d)
        return 1
    bed, surf, ages, flowbits = ter[..., 0], ter[..., 1], ter[..., 2].astype(np.int64), ter[..., 3]
    surf_age = ages & 4095
    bed_age = ages >> 12
    river = surf_age < 120
    depth = surf - bed
    h = st[..., 0]
    vel_u, vel_v, foam = o[..., 1], o[..., 2], o[..., 3]
    fb = flowbits.view(np.uint32)
    fu = (fb & 0xFFFF).astype(np.uint16).view(np.float16).astype(np.float32)
    fv = (fb >> 16).astype(np.uint16).view(np.float16).astype(np.float32)
    has_fox = river & (fb != 0)

    img = np.ones((N, N, 3), np.float32) * 0.2
    dd = np.clip(depth / 2.0, 0, 1)
    img[river] = np.stack([1 - dd, 1 - dd, np.ones_like(dd)], -1)[river]
    img[river & (depth <= 0.02)] = [1, 0, 0]
    Image.fromarray((img * 255).astype(np.uint8)).save(out / f"water_dump{n}_depth.png")
    Image.fromarray((hsv_flow(vel_u, vel_v, river) * 255).astype(np.uint8)).save(out / f"water_dump{n}_flow.png")
    Image.fromarray((hsv_flow(fu, fv, has_fox) * 255).astype(np.uint8)).save(out / f"water_dump{n}_foxflow.png")
    fimg = np.repeat(np.clip(foam, 0, 1)[..., None], 3, -1)
    fimg[~river] = [0.2, 0.0, 0.0]
    Image.fromarray((fimg * 255).astype(np.uint8)).save(out / f"water_dump{n}_foam.png")

    rc = max(int(river.sum()), 1)
    for name, arr in (("terrain", ter), ("state", st), ("out", o)):
        bad = ~np.isfinite(arr)
        if bad.any():
            print(f"NaN/Inf in {name}: {bad.any(-1).sum()} cells (channels {np.where(bad.any((0, 1)))[0].tolist()})")
    sp = np.hypot(vel_u, vel_v)[river]
    fsp = np.hypot(fu, fv)[has_fox]
    print(f"river cells {river.sum()} ({river.sum() * 0.0625:.0f} m^2), bed seen recently {(river & (bed_age < 60)).sum()}")
    print(f"dry (bed above surface) {(river & (depth <= 0.02)).sum() / rc:.1%}, depth median {np.median(depth[river]):.2f} m")
    print(f"water depth h: median {np.median(h[river]):.2f}, max {h[river].max():.2f}")
    print(f"sim speed median {np.median(sp):.2f} m/s, p95 {np.percentile(sp, 95):.2f}")
    if fsp.size:
        print(f"Fox flow target: cells {fsp.size}, speed median {np.median(fsp):.2f}, p95 {np.percentile(fsp, 95):.2f}")
    print(f"foam > 0.5 on {(foam[river] > 0.5).mean():.1%} of the river, mean {foam[river].mean():.2f}")
    print("wrote", out / f"water_dump{n}_*.png")
    return 0


if __name__ == "__main__":
    sys.exit(main())
