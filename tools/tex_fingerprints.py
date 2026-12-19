"""Fingerprints of unpacked Fox textures (.ftex + .N.ftexs): FNV-1a 64 of the raw block bytes of the mip 16 texels wide
(or the first narrower one), the same as tools/rdc_tex_fingerprints.py takes from a capture and the plugin from the
GPU copy. Prints / writes "<fingerprint> <width>x<height> <asset path>" per texture.

Usage: python -I tools/tex_fingerprints.py <texture folder> <out.txt> [name filter file]
       (filter: texture names, one per line, '#' comments; e.g. analysis/surface_relief/picks_20261023.txt)
       python -I tools/tex_fingerprints.py --match <out.txt> <analysis/frames/rdc_texfp_*.txt>
       python -I tools/tex_fingerprints.py --allowlist <texture folder> <picks.txt> [<picks.txt> ...] <src/ini/mgsvcs_wall_relief.txt>
       (the plugin's list, ADR-0062: "<fingerprint> <gain> <name>" per picked texture; numbers and names only)
"""
from __future__ import annotations

import os
import struct
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from ftex_tool import read_mip_bytes  # noqa: E402

FP_W = 16


def fnv1a64(data: bytes) -> int:
    h = 14695981039346656037
    for b in data:
        h ^= b
        h = (h * 1099511628211) & 0xFFFFFFFFFFFFFFFF
    return h


def fingerprint(path: str) -> tuple[int, int, int]:
    d = open(path, "rb").read()
    _, w, h = struct.unpack_from("<HHH", d, 8)
    mips = d[0x10]
    mip = 0
    while mip + 1 < mips and (w >> mip) > FP_W:
        mip += 1
    raw, _, _, _ = read_mip_bytes(path, mip)
    return fnv1a64(raw), w, h


def build(folder: str, out: str, filt: str = "") -> None:
    names = None
    if filt:
        names = {l.strip().lower() for l in open(filt) if l.strip() and not l.startswith("#")}
    rows = []
    for root, _, fs in os.walk(folder):
        for f in fs:
            if not f.endswith(".ftex") or (names is not None and f[:-5].lower() not in names):
                continue
            p = os.path.join(root, f)
            try:
                fp, w, h = fingerprint(p)
            except Exception as e:
                print("skip", f, e)
                continue
            rows.append("%016x %dx%d /%s" % (fp, w, h, os.path.relpath(p, folder).replace("\\", "/")[:-5]))
    rows.sort(key=lambda r: r.split(" ")[2])
    open(out, "w").write("\n".join(rows) + "\n")
    fps = [r.split(" ")[0] for r in rows]
    print("%d textures, %d distinct fingerprints -> %s" % (len(rows), len(set(fps)), out))


def match(table: str, capture: str) -> None:
    known = {}
    for l in open(table):
        p = l.split(" ")
        if len(p) >= 3:
            known.setdefault(p[0], []).append((p[1], p[2].strip()))
    hit = total = 0
    for l in open(capture):
        if " fp " not in l:
            continue
        total += 1
        fp = l.split(" fp ")[1].strip()
        size = l.split(" ")[1]
        if fp in known:
            hit += 1
            print("%s %-10s -> %s" % (fp, size, ", ".join("%s %s" % k for k in known[fp])[:140]))
    print("capture textures %d, found in the table %d" % (total, hit))


def allowlist(folder: str, picks: list[str], out: str) -> None:
    names = []
    for pf in picks:   # several picks files (10-23 walls, 10-29 second page): one list, in file order
        names += [l.strip() for l in open(pf) if l.strip() and not l.startswith("#") and l.strip() not in names]
    found = {}
    for root, _, fs in os.walk(folder):
        for f in fs:
            if f.endswith(".ftex") and f[:-5].lower() in {n.lower() for n in names}:
                fp, w, h = fingerprint(os.path.join(root, f))
                found[f[:-5].lower()] = (fp, w, h)
    lines = ["# Wall relief allow-list (ADR-0062), from %s by tools/tex_fingerprints.py --allowlist." %
             " + ".join(os.path.basename(pf) for pf in picks),
             "# <fingerprint> <gain> <name>: FNV-1a 64 of the texture's 16-texel-wide mip (raw BC blocks, as uploaded), the",
             "# relief gain (1 = the depth the normal map describes), the texture name (for the log). No game data."]
    for n in names:
        if n.lower() in found:
            fp, w, h = found[n.lower()]
            lines.append("%016x 1.0 %s" % (fp, n))
    open(out, "w", newline="\n").write("\n".join(lines) + "\n")
    print("%d of %d picks -> %s" % (len(found), len(names), out))


if __name__ == "__main__":
    if sys.argv[1] == "--allowlist":
        allowlist(sys.argv[2], sys.argv[3:-1], sys.argv[-1])
    elif sys.argv[1] == "--match":
        match(sys.argv[2], sys.argv[3])
    else:
        build(sys.argv[1], sys.argv[2], sys.argv[3] if len(sys.argv) > 3 else "")
