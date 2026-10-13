"""One table from every captures/emu/ref_<capture>/ref_report.txt (ADR-0040 R4).

    python tools/ref_summary.py [capture names...]     (default: every ref_* folder with a report)

Prints a markdown table: gates (sky, sun, lamps) and Fox's ambient as shown (x Fox AO) against the reference per distance
band: median ratio Fox / reference and the share of pixels within +-25 %.
"""

from __future__ import annotations

import os
import re
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
EMU = os.path.join(ROOT, "captures", "emu")


def grab(pat, text, cast=float):
    m = re.search(pat, text)
    return cast(m.group(1)) if m else None


def parse(text):
    r = {}
    r["sky"] = grab(r"R3 sky gate: \d+ open-sky pixels; reference sky / Fox sky\(N\) median ([\d.]+)", text)
    r["sun"] = grab(r"Fox sun / reference sun where both lit: median ([\d.]+)", text)
    r["shadow"] = grab(r"shadow agreement ([\d.]+) %", text)
    r["lamp"] = grab(r"R3 lamp gate: \d+ pixels lit by both; Fox / reference median ([\d.]+)", text)
    m = re.search(r"build in the capture: [^,]*, mode (\w+)", text)
    r["mode"] = m.group(1) if m else "fox"
    r["conv"] = grab(r"convergence \(seed A vs B, ambient\): median ratio ([\d.]+)", text)
    shown = text.split("Fox ambient x Fox AO (as shown)")[-1] if "as shown" in text else ""
    for lo in ("0-10", "10-40", "40-150", "150-inf"):
        m = re.search(r"\s+%s\s+m: n\s+(\d+)\s+median ratio ([\d.]+)\s+within \+-25 %%\s+([\d.]+) %%" % re.escape(lo), shown)
        r[lo] = (int(m.group(1)), float(m.group(2)), float(m.group(3))) if m else None
    m = re.search(r"all\s+: median ratio ([\d.]+), within \+-25 % ([\d.]+) %", shown)
    r["all"] = (float(m.group(1)), float(m.group(2))) if m else None
    return r


def main():
    names = sys.argv[1:] or sorted(d[4:] for d in os.listdir(EMU)
                                   if d.startswith("ref_") and os.path.exists(os.path.join(EMU, d, "ref_report.txt")))
    f = lambda v, fmt="%.2f": "-" if v is None else fmt % v
    print("| Scene | mode | sky gate | sun gate | sun shadow agree | lamp gate | 0-10 m | 10-40 m | 40-150 m | 150 m+ | all |")
    print("|---|---|---|---|---|---|---|---|---|---|---|")
    for n in names:
        r = parse(open(os.path.join(EMU, "ref_" + n, "ref_report.txt"), encoding="utf-8").read())
        band = lambda k: "-" if not r[k] else "%.2f (%.0f %%)" % (r[k][1], r[k][2])
        print("| %s | %s | %s | %s | %s | %s | %s | %s | %s | %s | %s |" % (
            n, r["mode"], f(r["sky"], "%.3f"), f(r["sun"], "%.3f"), f(r["shadow"], "%.0f %%"), f(r["lamp"], "%.2f"),
            band("0-10"), band("10-40"), band("40-150"), band("150-inf"),
            "-" if not r["all"] else "%.2f (%.0f %%)" % r["all"]))


if __name__ == "__main__":
    main()
