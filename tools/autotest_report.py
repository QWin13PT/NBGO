"""Measure the automatic in-game test runs (ADR-0069 amendment 4; src/plugin/mgsvcs_autotest.h).

Each run folder (<game>/mgsvcs_autotest/<time>/) holds report.txt and <variant>_<n>.png: frames 200 ms apart of a paused
world with a held camera, per variant. Per variant:
  flicker   share of pixels whose luminance changes by more than 3 % (of white) between consecutive frames (a still frame
            should give 0; the gate of tools/rt_stability.py is <= 0.5 %), and the largest such change
  vs sun0   share of pixels darker / lighter by more than 3 % than the game's own shadows (each variant's frame with the
            brightest ground against sun0's), and the mean change
  dark      frames whose lower half (the ground) is more than 10 % darker than the variant's brightest frame (the 2026-10-26
            "ground fully shaded in some frames" fault), out of the frames taken
  realism   sun0 / pcss_ours / pcss_pfx against sun1 (the rays at the real 0.53 deg sun) in the lower two thirds: the
            closer, the more physically right the soft shadow (same frame, same pass, only the shadow differs)
  black     frames whose lower two thirds have 2 points more near-black pixels (all channels < 0.03) than the variant's
            cleanest frame (the "terrain drawn black" fault, 2026-10-26 run 154622), and the largest such share
A contact sheet (frame 0 of each variant, then |variant - sun0| x4) is written as sheet.png next to the frames, small enough
to look at. --clean deletes the run's PNG frames afterwards (disk: C: is nearly full), keeping report.txt, summary.txt and
sheet.png.

Usage: python -I tools/autotest_report.py [<run dir or the mgsvcs_autotest dir>] [--clean]
Default: the newest runs in <game_dir>/mgsvcs_autotest (config.local.json).
"""
import argparse
import json
import sys
from pathlib import Path

import numpy as np
from PIL import Image

REPO = Path(__file__).resolve().parent.parent
THRESH = 0.03


def luminance(path: Path) -> np.ndarray:
    a = np.asarray(Image.open(path).convert("RGB"), dtype=np.float32) / 255.0
    return a @ np.array([0.2126, 0.7152, 0.0722], dtype=np.float32)


def filter_lines(run: Path, order: list) -> list:
    """Filters under the new lighting (2026-10-28): each filter's frame 0 against the game's grade (flt0) in its darkest
    fifth (the shade, picked on flt0): how much detail survives (std of luminance there, as a share of flt0's; the Munich
    filter lesson) and how much turns crushed (max channel < 2/255); over the whole frame the mean luminance change, the
    mean saturation (max-min of the channels) and the warm shift (mean red - blue)."""
    if "flt0" not in order:
        return []
    def rgb(v):
        p = run / f"{v}_0.png"
        return np.asarray(Image.open(p).convert("RGB"), dtype=np.float32) / 255.0 if p.is_file() else None
    ref = rgb("flt0")
    lum_w = np.array([0.2126, 0.7152, 0.0722], dtype=np.float32)
    ref_l = ref @ lum_w
    shade = ref_l <= np.percentile(ref_l, 20)
    out = ["  filters (frame 0 vs flt0; shade = flt0's darkest 20 %):"]
    for v in ("flt0", "flt80", "flte3", "flte3h"):
        a = rgb(v) if v in order else None
        if a is None or a.shape != ref.shape:
            continue
        l = a @ lum_w
        detail = float(l[shade].std() / max(ref_l[shade].std(), 1e-6) * 100)
        crushed = float((a[shade].max(axis=1) < 2 / 255).mean() * 100)
        sat = float((a.max(axis=2) - a.min(axis=2)).mean())
        warm = float((a[..., 0] - a[..., 2]).mean())
        out.append(f"    {v}: shade detail {detail:.0f} % | shade crushed {crushed:.2f} % | shade mean {float(l[shade].mean()):.4f}"
                   f" | mean lum {float(l.mean()):.4f} ({float(l.mean() - ref_l.mean()):+.4f}) | saturation {sat:.4f} | warm {warm:+.4f}")
    return out


def measure(run: Path) -> str:
    variants = []
    for p in sorted(run.glob("*_0.png")):
        variants.append(p.name[:-6])
    known = ("sun0", "sun1", "sun2", "debug", "norelief", "not1", "off", "alloff", "x_ground", "x_water", "x_sun", "x_gi", "x_air", "x_post", "only_ground", "only_water", "only_sun", "only_gi", "only_air", "only_post", "nohooks", "nofeed", "bare", "nogi", "gi", "gi_sun1", "gi_r1", "gi_r4", "pcss_ours", "pcss_pfx",
             "fog0", "fog1", "fogphys", "lamp0", "lamp1", "flt0", "flt80", "flte3", "flte3h")
    order = [v for v in known if v in variants] + [v for v in variants if v not in known]
    lines = [f"run {run.name}"]
    # the base: sun0's frame with the brightest ground (a dark-ground frame must not be the reference); without sun0, fog0
    # (ADR-0069 am. 18: their fog off), else the first variant
    base_name = next((b for b in ("sun0", "fog0", "lamp0", "flt0") if b in variants), order[0] if order else "sun0")
    base = None
    first = sorted(run.glob(f"{base_name}_[0-9]*.png"))
    if first:
        lums = [luminance(f) for f in first]
        base = max(lums, key=lambda l: float(l[l.shape[0] // 2:].mean()))
    thumbs = []
    picked = {}   # each variant's brightest-ground frame (luminance), for the realism measure
    for v in order:
        have = sorted(run.glob(f"{v}_[0-9]*.png"), key=lambda f: int(f.stem.rsplit("_", 1)[1]))
        if len(have) < 2:
            lines.append(f"  {v}: {len(have)} frame(s) only")
            continue
        lum = [luminance(f) for f in have]
        flick = []
        peak = 0.0
        for a, b in zip(lum, lum[1:]):
            d = np.abs(a - b)
            flick.append(float((d > THRESH).mean() * 100.0))
            peak = max(peak, float(d.max()))
        ground = [float(l[l.shape[0] // 2:].mean()) for l in lum]
        black = []
        for f in have:
            rgb = np.asarray(Image.open(f).convert("RGB"), dtype=np.uint8)
            low = rgb[rgb.shape[0] // 3:]
            black.append(float((low.max(axis=2) < 8).mean() * 100.0))
        nblack = sum(1 for b in black if b > min(black) + 2.0)
        dark = sum(1 for g in ground if g < 0.9 * max(ground))
        text = (f"  {v}: flicker {max(flick):.3f} % of pixels > 3 % (frames {', '.join(f'{x:.3f}' for x in flick)}), peak change {peak:.3f}"
                f" | dark ground {dark}/{len(lum)} | BLACK {nblack}/{len(lum)} (max {max(black):.1f} %)"
                f" (lower-half means {' '.join(f'{g:.3f}' for g in ground)})")
        pick = max(range(len(lum)), key=lambda i: ground[i])   # this variant's brightest-ground frame
        if base is not None and v != base_name and lum[pick].shape == base.shape:
            d = lum[pick] - base
            text += (f" | vs {base_name}: darker {float((d < -THRESH).mean() * 100):.2f} %, lighter {float((d > THRESH).mean() * 100):.2f} %,"
                     f" mean {float(d.mean()):+.4f}")
        lines.append(text)
        picked[v] = lum[pick]
        img = Image.open(have[pick]).convert("RGB")
        thumbs.append((v, img, lum[pick]))
    # realism (2026-10-26, ADR-0069 am. 12): the sun's shadow against the rays at the real sun size (sun1) in the same frame of our
    # pass; the lower two thirds (where the shadows fall), mean |difference| and the share of pixels off by more than 3 %
    report_txt = run / "report.txt"
    no_rays = report_txt.is_file() and "ray tracing off (rt4 = 0)" in report_txt.read_text(errors="replace")
    if no_rays and "sun1" in picked:
        lines.append("  realism: no reference (ray tracing was off, rt4 = 0: sun1 is not the rays)")
    elif "sun1" in picked:
        ref = picked["sun1"]
        h0 = ref.shape[0] // 3
        for v in ("sun0", "pcss_ours", "pcss_pfx"):
            if v in picked and picked[v].shape == ref.shape:
                d = np.abs(picked[v][h0:] - ref[h0:])
                lines.append(f"  realism {v} vs rays (sun1): mean |diff| {float(d.mean()):.4f}, {float((d > THRESH).mean() * 100):.2f} % of pixels off by > 3 %")
    lines += filter_lines(run, order)
    if thumbs:
        w = 640
        h = int(thumbs[0][1].height * w / thumbs[0][1].width)
        rows = 2 if base is not None else 1
        sheet = Image.new("RGB", (w * len(thumbs), h * rows), (0, 0, 0))
        for i, (v, img, lum0) in enumerate(thumbs):
            sheet.paste(img.resize((w, h)), (i * w, 0))
            if base is not None and lum0.shape == base.shape:
                diff = np.clip(np.abs(lum0 - base) * 4.0, 0.0, 1.0)
                heat = Image.fromarray((diff * 255).astype(np.uint8), "L").resize((w, h)).convert("RGB")
                sheet.paste(heat, (i * w, h))
        sheet.save(run / "sheet.png")
        lines.append(f"  sheet: {run / 'sheet.png'} (top: frame 0 of {', '.join(v for v, _, _ in thumbs)}; bottom: |x - {base_name}| x 4)")
    report = run / "report.txt"
    if report.is_file():
        import re
        for l in report.read_text(encoding="utf-8", errors="replace").splitlines():
            m = re.match(r"variant (\S+) .*GPU frame ([0-9.]+) ms \((\d+) frames\)", l)
            if m:
                lines.append(f"  cost {m.group(1)}: GPU frame {m.group(2)} ms over {m.group(3)} frames")
    if report.is_file():
        lines.append("  report.txt:")
        lines += ["    " + l for l in report.read_text(encoding="utf-8", errors="replace").splitlines()]
    return "\n".join(lines)


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("path", nargs="?", type=Path)
    ap.add_argument("--clean", action="store_true")
    a = ap.parse_args()
    root = a.path
    if root is None:
        cfg = json.loads((REPO / "config.local.json").read_text())
        root = Path(cfg["game_dir"]) / "mgsvcs_autotest"
    runs = [root] if (root / "report.txt").is_file() else sorted(p for p in root.iterdir() if p.is_dir())
    if not runs:
        print(f"no runs in {root}")
        return 1
    for run in runs:
        text = measure(run)
        (run / "summary.txt").write_text(text + "\n", encoding="utf-8")
        print(text)
        if a.clean:
            for p in run.glob("*_[0-9]*.png"):
                p.unlink()
    return 0


if __name__ == "__main__":
    sys.exit(main())
