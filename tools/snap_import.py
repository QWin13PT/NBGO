"""Import the plugin's own snapshots (ADR-0040 U2b) and score them against the offline reference.

    python tools/snap_import.py            # every snapshot not imported yet
    python tools/snap_import.py --list     # what is in the game folder
    python tools/snap_import.py --no-run   # copy only

The plugin writes <game>/mgsvcs_snapshots/<time>_<mode>/ (mode = fox / legacy / unified) in the same format as
tools/rdc_export_scene.py. This copies each into captures/emu/ref_snap_<time>_<mode>/ (gitignored: game data) and runs
tools/ref_run.py on it; the table then comes from tools/ref_summary.py.
"""

from __future__ import annotations

import argparse
import json
import os
import shutil
import subprocess
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
EMU = os.path.join(ROOT, "captures", "emu")


def game_dir():
    cfg = os.path.join(ROOT, "config.local.json")
    if os.path.exists(cfg):
        g = json.load(open(cfg)).get("game_dir")
        if g:
            return g
    return r"C:\Program Files (x86)\Steam\steamapps\common\MGS_TPP"


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--list", action="store_true")
    ap.add_argument("--no-run", action="store_true")
    ap.add_argument("--spp", type=int, default=128)
    a = ap.parse_args()
    src = os.path.join(game_dir(), "mgsvcs_snapshots")
    if not os.path.isdir(src):
        print("no snapshots yet (%s)" % src)
        return
    snaps = sorted(d for d in os.listdir(src) if os.path.exists(os.path.join(src, d, "scene.txt")))
    if a.list:
        for d in snaps:
            print(d, "imported" if os.path.isdir(os.path.join(EMU, "ref_snap_" + d)) else "")
        return
    new = []
    for d in snaps:
        dst = os.path.join(EMU, "ref_snap_" + d)
        if os.path.isdir(dst):
            continue
        shutil.copytree(os.path.join(src, d), dst)
        new.append("snap_" + d)
        print("imported", d)
    if new and not a.no_run:
        subprocess.run([sys.executable, os.path.join(ROOT, "tools", "ref_run.py")] + new + ["--spp", str(a.spp)], check=False)
        subprocess.run([sys.executable, os.path.join(ROOT, "tools", "ref_summary.py")] + new, check=False)
    elif not new:
        print("nothing new")


if __name__ == "__main__":
    main()
