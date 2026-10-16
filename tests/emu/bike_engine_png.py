"""Timeline chart of the engine preview (tests/emu/bike_engine_emu.cpp CSV): revs, gear, speed, throttle / brake.
Usage: python tests/emu/bike_engine_png.py in.csv out.png"""
import csv
import sys

from PIL import Image, ImageDraw

rows = [{k: float(v) for k, v in r.items()} for r in csv.DictReader(open(sys.argv[1]))]
W, H, L, T = 1200, 520, 60, 20
img = Image.new("RGB", (W, H), (250, 250, 248))
d = ImageDraw.Draw(img)
tmax = rows[-1]["t"]


def x(t):
    return L + (W - L - 20) * t / tmax


def lane(y0, h, key, vmax, color, label):
    d.rectangle([L, y0, W - 20, y0 + h], outline=(200, 200, 200))
    d.text((5, y0 + 2), label, fill=(60, 60, 60))
    pts = [(x(r["t"]), y0 + h - h * min(r[key], vmax) / vmax) for r in rows]
    d.line(pts, fill=color, width=2)


lane(T, 160, "rpm", 7500, (200, 60, 40), "rpm (7500)")
lane(T + 175, 70, "gear", 5, (40, 90, 200), "gear")
lane(T + 260, 110, "speed_kmh", 140, (30, 140, 70), "km/h (140)")
lane(T + 385, 50, "throttle", 1, (120, 60, 160), "throttle")
lane(T + 445, 50, "brake", 1, (160, 120, 40), "brake")
for s in range(0, int(tmax) + 1, 2):
    d.text((x(s) - 4, H - 14), str(s), fill=(90, 90, 90))
img.save(sys.argv[2])
print("wrote", sys.argv[2])
