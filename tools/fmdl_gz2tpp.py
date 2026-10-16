"""Convert a Ground Zeroes model (FMDL 2.03) to the Phantom Pain layout (FMDL 2.04), from your own GZ files.

2.03 and 2.04 share every block except the names: GZ keeps plain strings (sec0 block 12 -> sec1 block 3), TPP keeps
hashes (verified on D-Dog ddg0_main0_def.fmdl, 2026-10-14):
  block 22  one u64 per string = GzsTool Hashing.HashFileNameLegacy(string)   (bones, meshes, shaders, params, '*.psd')
  block 21  one u64 per texture = Hashing.HashFileNameWithExtension(dir + stem + '.ftex')
  block 6   texture {u16 name -> block 22, u16 path -> block 21} (GZ: both point at strings)
String indices stay the same (block 22 has one hash per old string), so every other block is copied unchanged.
Layout as in TPP files: blocks packed in id order, block 13 16-aligned, 21/22 last, sec0 padded to 16;
flags0 drops bit 12 and gains bits 21/22; sec1 drops block 3. Vertex/index buffers are copied byte for byte.

Usage: python tools/fmdl_gz2tpp.py in_gz.fmdl out_tpp.fmdl
Hashes come from game_dumps/tools/GzsTool/GzsTool.Core.dll through PowerShell (same as tools/fmdl_names.ps1).
"""
from __future__ import annotations

import os
import struct
import subprocess
import sys
import tempfile

GZS = os.path.join(os.path.dirname(__file__), "..", "game_dumps", "tools", "GzsTool", "GzsTool.Core.dll")


def gzs_hashes(strings: list[str], with_ext: bool) -> list[int]:
    fn = "HashFileNameWithExtension([string]$_)" if with_ext else "HashFileNameLegacy([string]$_, $false)"
    with tempfile.NamedTemporaryFile("w", suffix=".txt", delete=False, encoding="ascii") as t:
        t.write("\n".join(s if s else "<EMPTY>" for s in strings) + "\n")
        path = t.name
    ps = (f'[Reflection.Assembly]::LoadFrom("{os.path.abspath(GZS)}") | Out-Null; '
          f'Get-Content "{path}" | % {{ if ($_ -eq "<EMPTY>") {{ $_ = "" }}; '
          f'"{{0:x}}" -f [GzsTool.Core.Utility.Hashing]::{fn} }}')
    out = subprocess.run(["powershell", "-NoProfile", "-Command", ps], capture_output=True, text=True, check=True)
    os.unlink(path)
    vals = [int(x, 16) for x in out.stdout.split()]
    if len(vals) != len(strings):
        raise SystemExit(f"hash helper returned {len(vals)} values for {len(strings)} strings: {out.stderr}")
    return vals


def convert(src: bytes) -> bytes:
    if src[:4] != b"FMDL" or abs(struct.unpack_from("<f", src, 4)[0] - 2.03) > 1e-4:
        raise SystemExit("not an FMDL 2.03 (Ground Zeroes) model")
    _, table, f0, f1, c0, c1, s0, l0, s1, l1 = struct.unpack_from("<fQQQIIIIII", src, 4)
    o, e0, e1 = table, [], {}
    for _ in range(c0):
        bid, n, off = struct.unpack_from("<HHI", src, o)
        o += 8
        e0.append((off, bid, n))
    for _ in range(c1):
        bid, off, ln = struct.unpack_from("<III", src, o)
        o += 12
        e1[bid] = (off, ln)
    e0.sort()
    raw = {}  # block id -> (count, bytes) without trailing padding
    sizes = {0: 0x30, 1: 8, 2: 0x20, 3: 0x30, 4: 0x10, 5: 0x44, 6: 4, 7: 4, 8: 4, 9: 8, 10: 8, 11: 4, 12: 8,
             13: 0x20, 14: 0x10, 16: 0x10, 17: 8, 18: 8, 20: 0x80}
    for off, bid, n in e0:
        if bid not in sizes:
            raise SystemExit(f"unknown sec0 block {bid}")
        raw[bid] = (n, bytearray(src[s0 + off: s0 + off + n * sizes[bid]]))
    if set(e1) != {0, 2, 3}:
        raise SystemExit(f"unexpected sec1 blocks {sorted(e1)}")

    # strings -> block 22
    soff = s1 + e1[3][0]
    n12, b12 = raw.pop(12)
    strings = []
    for i in range(n12):
        _, ln, off = struct.unpack_from("<HHI", b12, i * 8)
        strings.append(src[soff + off: soff + off + ln].decode("ascii"))
    names = gzs_hashes(strings, with_ext=False)

    # texture paths -> block 21, block 6 path index -> texture index
    n6, b6 = raw[6]
    paths = []
    for t in range(n6):
        name_i, dir_i = struct.unpack_from("<HH", b6, t * 4)
        stem = os.path.splitext(strings[name_i])[0]
        paths.append(strings[dir_i] + stem + ".ftex")
        struct.pack_into("<HH", b6, t * 4, name_i, t)
    tex = gzs_hashes(paths, with_ext=True)
    raw[21] = (n6, bytearray(struct.pack(f"<{n6}Q", *tex)))
    raw[22] = (n12, bytearray(struct.pack(f"<{n12}Q", *names)))

    sec0, table0 = bytearray(), []
    for bid in sorted(raw):
        n, b = raw[bid]
        align = 16 if bid == 13 else (8 if bid in (21, 22) else 1)
        sec0 += b"\0" * (-len(sec0) % align)
        table0.append((bid, n, len(sec0)))
        sec0 += b
    sec0 += b"\0" * (-len(sec0) % 16)

    # sec1 without block 3 (keeps blocks 0 and 2 at their offsets)
    end1 = max(off + ln for bid, (off, ln) in e1.items() if bid != 3)
    if e1[3][0] < end1:
        raise SystemExit("sec1 block 3 is not last; layout not handled")
    sec1 = src[s1: s1 + end1]

    c0n, c1n = len(table0), 2
    new_s0 = 0x40 + c0n * 8 + c1n * 12
    new_s0 += -new_s0 % 16
    new_s1 = new_s0 + len(sec0)
    flags0 = (f0 & ~(1 << 12)) | (1 << 21) | (1 << 22)
    flags1 = f1 & ~(1 << 3)
    out = bytearray(b"FMDL" + struct.pack("<fQQQIIIIII", 2.04, 0x40, flags0, flags1, c0n, c1n,
                                           new_s0, len(sec0), new_s1, len(sec1)))
    out += b"\0" * (0x40 - len(out))
    for bid, n, off in table0:
        out += struct.pack("<HHI", bid, n, off)
    for bid in (0, 2):
        out += struct.pack("<III", bid, *e1[bid])
    out += b"\0" * (new_s0 - len(out))
    out += sec0 + sec1
    return bytes(out)


def main() -> None:
    if len(sys.argv) != 3:
        raise SystemExit(__doc__)
    data = convert(open(sys.argv[1], "rb").read())
    open(sys.argv[2], "wb").write(data)
    print(f"wrote {sys.argv[2]} ({len(data)} bytes)")


if __name__ == "__main__":
    main()
