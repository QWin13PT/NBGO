"""Pull the embedded HLSL text out of a DXBC blob that carries SDBG debug info (Fox shaders do).

Usage: python tools/dxbc_source.py <blob.dxbc> [...]   -> writes <blob>.hlsl next to each blob.

The SDBG chunk stores every source file as plain text; Fox's comments are Shift-JIS, so the text is
decoded as cp932. Each NUL-free run longer than MIN_RUN bytes inside the chunk is written out, longest
first, separated by a banner (the main file plus #included headers).
"""

import struct
import sys

MIN_RUN = 200


def chunks(blob):
    if blob[:4] != b"DXBC":
        raise ValueError("not DXBC")
    n = struct.unpack_from("<I", blob, 28)[0]
    for k in range(n):
        off = struct.unpack_from("<I", blob, 32 + 4 * k)[0]
        tag = blob[off:off + 4]
        size = struct.unpack_from("<I", blob, off + 4)[0]
        yield tag, blob[off + 8:off + 8 + size]


def main(paths):
    for p in paths:
        blob = open(p, "rb").read()
        sdbg = next((d for t, d in chunks(blob) if t == b"SDBG"), None)
        if sdbg is None:
            print("%s: no SDBG chunk" % p)
            continue
        runs = [r for r in sdbg.split(b"\0") if len(r) > MIN_RUN and (b";" in r or b"#" in r)]
        runs.sort(key=len, reverse=True)
        out = p.rsplit(".", 1)[0] + ".hlsl"
        with open(out, "w", encoding="utf-8") as f:
            for r in runs:
                f.write("// ===== run of %d bytes =====\n" % len(r))
                f.write(r.decode("cp932", errors="replace"))
                f.write("\n")
        print("%s -> %s (%d runs)" % (p, out, len(runs)))


if __name__ == "__main__":
    main(sys.argv[1:])
