"""ADR-0073 gates G1-G4, offline, on the grade's real inputs (tools/filter_system.py).

  python -I tests/filter_gates.py            -> gate table + captures/results/filters/gates_<frame>.png (gitignored)

Frames: the horse spot under the new lighting (S0 dump, HDR scene light) and the older SDR dumps (analysis/raw).
  G1 shade   every filter at every intensity keeps >= 85 % of the game's shade detail (darkest fifth of the game's
             picture: luma std of the encoded picture) and turns <= game + 1 point of pixels black (max channel < 2/255)
  G2 HDR sky in HDR, sky pixels keep >= 70 % of their SDR saturation (Oklab C / L) and their hue within 5 deg, or a
             hue closer to the scene light's own (marked *: the SDR shoulder bent it, ADR-0073 am. 2)
  G3 look    80s MOVIE: mean Oklab dE x100 <= 2 to today's print (SDR); E3 2013: closer to the demo frame's statistics
             than today's E3 filter (horse spot); MGS Delta: band chroma / tint vs the Delta frames (reported)
  G4 SDR = HDR below the knee: dE <= 2 where the SDR picture is below half paper white
"""
from __future__ import annotations

import math
import os
import sys

import numpy as np
from PIL import Image

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, os.path.join(ROOT, "tools"))
sys.path.insert(0, os.path.join(ROOT, "tests"))
import filter_system as fs  # noqa: E402
import film_preview as fp  # noqa: E402
import film_model as fm  # noqa: E402
import e3_preview as e3p  # noqa: E402

DEMO = os.path.join(ROOT, "captures", "reference", "e3_2013", "demo_horse_frame6242.jpg")
DELTA = os.path.join(ROOT, "captures", "reference", "mgs_delta")
_FILM_LUT = None


def film_lut():
    global _FILM_LUT
    if _FILM_LUT is None:
        _FILM_LUT = fm.build_lut(n=65)
    return _FILM_LUT


# --- today's filters (the old paths), SDR and the add-on's HDR form -------------------------------------------------------

def old_sdr(name, f):
    fox = fp.sample_strip(f.strip, f.c)
    if name == "e3_2013":
        return fs.dec(e3p.e3_grade(f.c, f.strip, f.avg))
    if name == "80s_movie":
        return fs.dec(fp.film_grade(f.c, fox, film_lut(), f.strip, hal=False, grain=False))
    return None


def upgrade(sdr, f):
    """The add-on's HDR form of an SDR grade (grade copy MGSVCS_HDR): the light the curve took added to the luminance."""
    a, t, b = f.curve
    toned = np.clip(fs.tpp(f.L, a, t, b), 0, 1)
    taken = np.maximum(f.L @ fs.LUMA - toned @ fs.LUMA, 0.0)
    gl = sdr @ fs.LUMA
    return sdr * np.where(gl > 0, (gl + taken) / np.maximum(gl, 1e-9), 0.0)[..., None]


# --- measures ------------------------------------------------------------------------------------------------------------

def g1(game, out):
    ge = fs.enc(np.clip(game, 0, 1)) @ fs.LUMA
    oe_rgb = fs.enc(np.clip(out, 0, 1))
    oe = oe_rgb @ fs.LUMA
    m = ge <= np.percentile(ge, 20)
    detail = oe[m].std() / max(ge[m].std(), 1e-6)
    crushed = (oe_rgb.max(-1)[m] < 2 / 255).mean() * 100
    game_crushed = (fs.enc(np.clip(game, 0, 1)).max(-1)[m] < 2 / 255).mean() * 100
    return detail * 100, crushed, game_crushed


def sky_mask(f):
    h = f.L.shape[0]
    L = f.L
    y = L @ fs.LUMA
    top = np.zeros(L.shape[:2], bool)
    top[: int(h * 0.4)] = True
    return top & (L[..., 2] > L[..., 0] * 1.05) & (y > f.avg)


def _hue(lab):
    return math.degrees(math.atan2(lab[:, 2].mean(), lab[:, 1].mean()))


def _dh(a, b):
    return abs((b - a + 180) % 360 - 180)


def g2(sdr, hdr, mask, scene):
    """(saturation kept %, hue change deg, hue moved toward the scene light's hue). Amendment 2: the SDR shoulder bends
    a bright sky's hue; an HDR hue closer to the scene's own hue passes even past 5 deg."""
    if mask.sum() < 50:
        return None
    a = fs.oklab(np.maximum(sdr[mask], 0))
    b = fs.oklab(np.maximum(hdr[mask], 0))
    sa = np.hypot(a[:, 1], a[:, 2]) / np.maximum(a[:, 0], 1e-6)
    sb = np.hypot(b[:, 1], b[:, 2]) / np.maximum(b[:, 0], 1e-6)
    keep = sb.mean() / max(sa.mean(), 1e-9) * 100
    hs = _hue(fs.oklab(np.maximum(scene[mask], 0)))
    ha, hb = _hue(a), _hue(b)
    return keep, _dh(ha, hb), _dh(hs, hb) < _dh(hs, ha)


def g4(sdr, hdr):
    m = (sdr @ fs.LUMA) < 0.5
    d = np.linalg.norm(fs.oklab(np.maximum(sdr[m], 0)) - fs.oklab(np.maximum(hdr[m], 0)), axis=-1) * 100
    return d.mean(), np.percentile(d, 99)


def stats(lin):
    """The am. 1 statistics on the encoded picture: luma p5/p50/p95, saturation, warmth, shade luma."""
    e = fs.enc(np.clip(lin, 0, 1))
    y = e @ np.array([0.2126, 0.7152, 0.0722])
    q = np.percentile(y, [5, 50, 95])
    sat = (e.max(-1) - e.min(-1)).mean()
    warm = (e[..., 0] - e[..., 2]).mean()
    return {"p5": q[0], "p50": q[1], "p95": q[2], "sat": sat, "warm": warm}


def demo_stats():
    a = np.asarray(Image.open(DEMO).convert("RGB")).astype(np.float64) / 255
    return stats(fs.dec(a))


E3_WEIGHTS = {"p5": 1.0, "p50": 1.0, "p95": 1.0, "sat": 2.0, "warm": 1.0}

# ADR-0073 am. 3 (human 2026-10-29: "the e3 is not really the same. look at the shadows and the sky mostly"): the demo
# frame and dof_cut_frame6242 share the composition (horse spot, arch on the right, hills), so E3 is judged by region:
# sky, far hills, the ground's cast shadows (darkest 15 % of the lower right) and sunlit ground (brightest 20 %).
REGION_W, REGION_H = 640, 360


def region_colours(lin):
    """Oklab mean per region of a display-linear picture (any size; resized to 640 x 360)."""
    e = np.asarray(Image.fromarray(np.round(fs.enc(np.clip(lin, 0, 1)) * 255).astype(np.uint8)).resize(
        (REGION_W, REGION_H), Image.BILINEAR)).astype(np.float64) / 255
    y = e @ np.array([0.2126, 0.7152, 0.0722])
    rows = (np.arange(REGION_H) / REGION_H)[:, None] * np.ones((1, REGION_W))
    cols = np.ones((REGION_H, 1)) * (np.arange(REGION_W) / REGION_W)[None, :]
    low = (rows > 0.62) & (cols > 0.45)
    lo, hi = np.percentile(y[low], [15, 80])
    masks = {"sky": (rows < 0.18) & (cols > 0.1) & (cols < 0.8), "hills": (rows > 0.24) & (rows < 0.32) & (cols > 0.1) & (cols < 0.6),
             "shadow": low & (y <= lo), "sunlit": low & (y >= hi),
             "grass": (rows > 0.7) & (cols < 0.3)}   # dry grass and rocks, lower left (tan in the demo)
    return {k: fs.oklab(fs.dec(e[m].mean(0))[None])[0] for k, m in masks.items()}


def content_regions(lin_game, lin):
    """am. 4: regions found by content in the game's own picture (any composition, e.g. the new lighting's horse-spot
    frames, which hold clouds and a different view): blue sky between the clouds, cast shadow (darkest 15 % of the lower
    40 %), sunlit ground (brightest 20 % there), dry grass (tan, mid brightness). Colours taken from `lin`."""
    g = fs.oklab(np.clip(lin_game, 0, None))
    H = g.shape[0]
    rows = (np.arange(H) / H)[:, None] * np.ones((1, g.shape[1]))
    C = np.hypot(g[..., 1], g[..., 2])
    hue = np.degrees(np.arctan2(g[..., 2], g[..., 1])) % 360
    low = rows > 0.6
    Lg = g[..., 0]
    lo, hi = np.percentile(Lg[low], [15, 80])
    m = {"sky": (rows < 0.35) & (hue > 200) & (hue < 280) & (C > 0.02),
         "shadow": low & (Lg <= lo), "sunlit": low & (Lg >= hi),
         "grass": (rows > 0.45) & (hue > 60) & (hue < 100) & (C > 0.035) & (Lg > lo) & (Lg < hi)}
    lab = fs.oklab(np.clip(lin, 0, None))
    return {k: lab[v].mean(0) for k, v in m.items() if v.sum() > 50}


_DEMO_CONTENT = None


def e3_content_de(lin_game, lin):
    """Oklab dE x100 per content region to the demo frame (its own regions found the same way)."""
    global _DEMO_CONTENT
    if _DEMO_CONTENT is None:
        d = fs.dec(np.asarray(Image.open(DEMO).convert("RGB")).astype(np.float64) / 255)
        _DEMO_CONTENT = content_regions(d, d)
    r = content_regions(lin_game, lin)
    de = {k: float(np.linalg.norm(r[k] - _DEMO_CONTENT[k]) * 100) for k in r if k in _DEMO_CONTENT}
    de["mean"] = float(np.mean(list(de.values())))
    return de


_DEMO_REG = None


def demo_regions():
    global _DEMO_REG
    if _DEMO_REG is None:
        _DEMO_REG = region_colours(fs.dec(np.asarray(Image.open(DEMO).convert("RGB")).astype(np.float64) / 255))
    return _DEMO_REG


def e3_region_de(lin):
    """Oklab dE x100 per region to the demo frame, and their mean."""
    d, r = demo_regions(), region_colours(lin)
    de = {k: float(np.linalg.norm(r[k] - d[k]) * 100) for k in d}
    de["mean"] = float(np.mean(list(de.values())))
    return de


def e3_distance(s, d):
    return math.sqrt(sum(E3_WEIGHTS[k] * (s[k] - d[k]) ** 2 for k in E3_WEIGHTS))


def band_stats(lin):
    """Oklab chroma and tint in the dark / middle / bright thirds (the Delta frames' measure)."""
    lab = fs.oklab(np.maximum(lin, 0)).reshape(-1, 3)
    q = np.percentile(lab[:, 0], [33, 66])
    out = []
    for m in (lab[:, 0] < q[0], (lab[:, 0] >= q[0]) & (lab[:, 0] < q[1]), lab[:, 0] >= q[1]):
        s = lab[m]
        out.append((np.hypot(s[:, 1], s[:, 2]).mean(), s[:, 1].mean(), s[:, 2].mean()))
    return np.array(out)


def delta_target():
    rows = []
    for n in sorted(os.listdir(DELTA)):
        a = np.asarray(Image.open(os.path.join(DELTA, n)).convert("RGB")).astype(np.float64) / 255
        a = a[: int(a.shape[0] * 0.85)]          # the HUD strip
        rows.append(band_stats(fs.dec(a)))
    return np.mean(rows, 0)


# --- run -----------------------------------------------------------------------------------------------------------------

def frames(step=2):
    out = [fs.Frame.hdr("horse_20261028_224600", step=step), fs.Frame.hdr("sdrdisplay_20261029_094252", step=max(1, step // 2)),
           fs.Frame.hdr("horse_20261029_112735", step=max(1, step // 2))]
    for cap in ["dof_cut_frame6242", "sky_sun_clear_day", "sky_sun_low_day", "sky_twilight_africa", "light_campfire_night",
                "river_africa_walking", "materials-frame2406"]:
        out.append(fs.Frame.sdr(cap, step=step * (2 if cap == "dof_cut_frame6242" else 1) if step > 1 else 1))
    return out


def run(step=2, sheet=True):
    looks = {n: c() for n, c in fs.LOOKS.items()}
    demo = demo_stats()
    dtarget = delta_target()
    res = {}
    os.makedirs(fs.OUT, exist_ok=True)
    for f in frames(step):
        game = fs.dec(f.game)
        game_h = upgrade(game, f)
        sky = sky_mask(f)
        tiles = [("GAME", game)]
        for name, lk in looks.items():
            new = fs.grade(lk, f)
            new_h = fs.grade(lk, f, hdr=True)
            r = {}
            r["g1"] = [g1(game, fs.mix(game, new, a)) for a in fs.INTENSITY.values()]
            r["g2"] = g2(new, new_h, sky, f.L)
            r["g4"] = g4(new, new_h)
            old = old_sdr(name, f)
            if old is not None:
                r["old_g1"] = [g1(game, fs.mix(game, old, a)) for a in fs.INTENSITY.values()]
                r["old_g2"] = g2(old, upgrade(old, f), sky, f.L)
                r["dE_old"] = float((np.linalg.norm(fs.oklab(new) - fs.oklab(old), axis=-1) * 100).mean())
            if name == "e3_2013" and f.name.startswith("dof_cut"):
                r["e3"] = (e3_region_de(new), e3_region_de(old), e3_region_de(game))
            if name == "e3_2013" and f.name.startswith(("horse", "sdrdisplay")):
                r["e3"] = (e3_content_de(game, new), e3_content_de(game, old), e3_content_de(game, game))
            if name == "mgs_delta":
                r["delta"] = band_stats(new)
            res[(f.name, name)] = r
            tiles.append((name, new))
            if old is not None:
                tiles.append((name + " (today)", old))
        if sheet:
            W, H = 480, 270
            im = Image.new("RGB", (W * len(tiles), H + 16), (16, 16, 16))
            from PIL import ImageDraw
            dr = ImageDraw.Draw(im)
            for i, (t, x) in enumerate(tiles):
                im.paste(Image.fromarray(np.round(fs.enc(np.clip(x, 0, 1)) * 255).astype(np.uint8)).resize((W, H)), (i * W, 16))
                dr.text((i * W + 4, 2), t, fill=(230, 230, 230))
            im.save(os.path.join(fs.OUT, "gates_%s.png" % f.name))
    return res, demo, dtarget


def report(res, demo, dtarget):
    ok = True
    print("G1 shade (detail %% / black %% vs game +1) LOW MEDIUM HIGH; G2 sky keep %% / hue deg; G4 dE mean / p99")
    for (fn, name), r in res.items():
        g1s = r["g1"]
        p1 = all(d >= 85 and c <= gc + 1 for d, c, gc in g1s)
        p2 = r["g2"] is None or (r["g2"][0] >= 70 and (r["g2"][1] <= 5 or r["g2"][2]))
        p4 = r["g4"][0] <= 2
        ok &= p1 and p2 and p4
        line = "%-24s %-10s G1 %s %s" % (fn[:24], name, " ".join("%3.0f/%4.1f" % (d, c) for d, c, _ in g1s), "PASS" if p1 else "FAIL")
        line += " | G2 %s %s" % ("-" if r["g2"] is None else "%3.0f/%3.1f%s" % (r["g2"][0], r["g2"][1], "*" if r["g2"][2] else ""),
                                 "PASS" if p2 else "FAIL")
        line += " | G4 %.2f/%.1f %s" % (r["g4"][0], r["g4"][1], "PASS" if p4 else "FAIL")
        if "old_g1" in r:
            line += " || today G1 %s G2 %s dE-to-today %.1f" % (" ".join("%3.0f/%4.1f" % (d, c) for d, c, _ in r["old_g1"]),
                                                                   "-" if r["old_g2"] is None else "%3.0f/%3.1f" % r["old_g2"][:2], r["dE_old"])
        print(line)
    print("G3 80s MOVIE (dE to today's print, <= 2):")
    for (fn, name), r in res.items():
        if name == "80s_movie":
            print("   %-24s %.2f %s" % (fn, r["dE_old"], "PASS" if r["dE_old"] <= 2 else "FAIL"))
    print("G3 E3 2013 (Oklab dE x100 to the demo frame by region; new / today / game). dof_cut: same composition, old "
          "lighting; horse / sdrdisplay: new lighting, regions by content (am. 4):")
    for (fn, name), r in res.items():
        if "e3" in r:
            e = r["e3"]
            print("   %s" % fn)
            for k in e[0]:
                print("   %-8s %5.1f / %5.1f / %5.1f" % (k, e[0][k], e[1].get(k, float("nan")), e[2].get(k, float("nan"))))
            print("   %s" % ("PASS" if e[0]["mean"] < e[1]["mean"] else "FAIL"))
    print("G3 MGS Delta (Oklab C / a / b by dark, middle, bright third); target from the Delta frames:")
    print("   %-24s %s" % ("Delta frames", "  ".join("%.3f %+.3f %+.3f" % tuple(x) for x in dtarget)))
    for (fn, name), r in res.items():
        if "delta" in r:
            print("   %-24s %s" % (fn, "  ".join("%.3f %+.3f %+.3f" % tuple(x) for x in r["delta"])))
    print("demo statistics:", " ".join("%s %.3f" % kv for kv in demo.items()))
    print("ALL G1 G2 G4:", "PASS" if ok else "FAIL")
    return ok


if __name__ == "__main__":
    res, demo, dt = run(step=int(sys.argv[1]) if len(sys.argv) > 1 else 2)
    report(res, demo, dt)
