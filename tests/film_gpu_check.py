"""Compare the game's film shader run offline on the GPU (tests/film_gpu_test.cpp) with the Python reference
(tests/film_preview.py film_grade, no halation / grain, the GPU meter's timing) on dumped grade inputs. ADR-0047."""
import os
import sys

import numpy as np
from PIL import Image

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, os.path.join(ROOT, "tests"))
sys.path.insert(0, os.path.join(ROOT, "tools"))
import film_preview as fp  # noqa: E402
import film_model as fm  # noqa: E402

out, cap = sys.argv[1], sys.argv[2]
stops, log2avg = [float(v) for v in open(os.path.join(out, "film_gpu_%s.timing" % cap)).read().split()]
raw = os.path.join(ROOT, "analysis", "raw")
d = np.fromfile(os.path.join(out, "film_gpu_%s.rgba" % cap), np.uint8)
w, h = d[:8].view(np.uint32)
gpu = d[8:].reshape(h, w, 4)[..., :3].astype(np.float64) / 255.0
img, _ = fp.load_bgra(os.path.join(raw, "post_%s_image.bin" % cap), 1920, 1080)
bloom, _ = fp.load_bgra(os.path.join(raw, "post_%s_bloom.bin" % cap), 480, 270)
strip, _ = fp.load_bgra(os.path.join(raw, "post_%s_lutstrip.bin" % cap), 256, 16)
fox, pre = fp.fox_grade(img, bloom, strip)
lut = fm.build_lut(n=65)
ref = fp.film_grade(pre, fox, lut, strip, hal=False, grain=False, stops=stops)
e = np.abs(gpu - ref) * 255
print("%s: GPU film shader vs Python reference: mean %.2f  p99 %.1f  max %.0f (8-bit levels), timing %+.2f stops" % (
    cap, e.mean(), np.percentile(e, 99), e.max(), stops))
os.makedirs(os.path.join(ROOT, "captures", "results", "film"), exist_ok=True)
Image.fromarray(np.round(gpu * 255).astype(np.uint8)).save(os.path.join(ROOT, "captures", "results", "film", "%s_gpu.png" % cap))
if not (e.mean() < 1.5 and np.percentile(e, 99) < 8):
    sys.exit(1)


# Halation (F2) and grain (F3), run by the GPU test with the plugin's defaults.
def load(name):
    d = np.fromfile(os.path.join(out, "%s_%s.rgba" % (name, cap)), np.uint8)
    w, h = d[:8].view(np.uint32)
    return d[8:].reshape(h, w, 4)[..., :3].astype(np.float64) / 255.0


hal = load("film_gpu_hal")
grain = load("film_gpu_grain")
dh = (hal - gpu) * 255
print("    halation: mean added R %.2f G %.2f B %.2f levels, max %.0f (red-weighted: R > G > B)" % (
    dh[..., 0].mean(), dh[..., 1].mean(), dh[..., 2].mean(), dh.max()))
lin = fm.srgb_decode(hal)
st, f = fp.film_grey_curve(lut)
slope = np.gradient(f, st * np.log10(2.0))
sig = 0.0045 * 48.0 * 1920 / 22000.0
layer = np.array([1.0, 0.9, 1.4]) / np.array([0.60, 0.62, 0.66])
k = np.interp(lin, f, slope) * sig * layer                       # expected std of display-linear noise per channel
enc = (fm.srgb_encode(np.minimum(lin + 1e-3, 1)) - fm.srgb_encode(lin)) / 1e-3
expect = k * enc * 255
mid = (lin[..., 1] > 0.05) & (lin[..., 1] < 0.5)
measured = (grain - hal)[mid] * 255
ratio = measured.std(0) / np.sqrt((expect[mid] ** 2).mean(0))
print("    grain: mid-tone std %.2f / %.2f / %.2f levels, %.2f / %.2f / %.2f x the model's expectation" % (
    *measured.std(0), *ratio))
cy, cx = 540, 960
crop = lambda a: a[cy - 200:cy + 200, cx - 300:cx + 300]
sheet = np.concatenate([crop(gpu), crop(hal), crop(grain)], 1)
Image.fromarray(np.round(np.clip(sheet, 0, 1) * 255).astype(np.uint8)).save(
    os.path.join(ROOT, "captures", "results", "film", "%s_gpu_layers.png" % cap))
Image.fromarray(np.round(grain * 255).astype(np.uint8)).save(
    os.path.join(ROOT, "captures", "results", "film", "%s_gpu_full.png" % cap))
ok_layers = 0.8 < ratio.min() and ratio.max() < 1.25 and dh[..., 0].mean() >= dh[..., 2].mean() - 1e-3
print("    layers", "PASS" if ok_layers else "FAIL")
if not ok_layers:
    sys.exit(1)


# E3 2013 filter: the game's shader vs tests/e3_preview.py e3_grade (full intensity)
import e3_preview  # noqa: E402
e3_gpu = load("film_gpu_e3")
e3_ref = e3_preview.e3_grade(pre, strip, 2.0 ** log2avg)
print("    meter average: GPU %.4f, Python %.4f" % (2.0 ** log2avg, e3_preview.meter_avg(img)))
ee = np.abs(e3_gpu - e3_ref) * 255
print("    E3 2013: GPU vs reference mean %.2f p99 %.1f max %.0f levels" % (ee.mean(), np.percentile(ee, 99), ee.max()))
if not (ee.mean() < 1.0 and np.percentile(ee, 99) < 4):
    sys.exit(1)
