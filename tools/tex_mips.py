"""Write every mip of unpacked Fox textures as raw blocks for the offline tests (game data: a temp folder only):
<out>/<name>.mip<N> (N = mip index, the top one first) and <out>/<name>.desc ("width height mips bc", bc 1 or 3).

Usage: python -I tools/tex_mips.py <texture folder> <out folder> <texture name> [...]
"""
from __future__ import annotations

import os
import struct
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from ftex_tool import read_mip_bytes  # noqa: E402


def main(folder: str, out: str, names: list[str]) -> int:
    want = {n.lower() for n in names}
    found = set()
    for root, _, fs in os.walk(folder):
        for f in fs:
            if not f.endswith(".ftex") or f[:-5].lower() not in want:
                continue
            p = os.path.join(root, f)
            d = open(p, "rb").read()
            fmt, w, h = struct.unpack_from("<HHH", d, 8)
            mips = d[0x10]
            name = f[:-5]
            for m in range(mips):
                raw, _, _, _ = read_mip_bytes(p, m)
                open(os.path.join(out, "%s.mip%d" % (name, m)), "wb").write(raw)
            open(os.path.join(out, name + ".desc"), "w").write("%d %d %d %d\n" % (w, h, mips, 1 if fmt == 2 else 3))
            found.add(name.lower())
    missing = want - found
    print("%d textures written to %s%s" % (len(found), out, ("; missing " + ", ".join(sorted(missing))) if missing else ""))
    return 1 if missing else 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1], sys.argv[2], sys.argv[3:]))
