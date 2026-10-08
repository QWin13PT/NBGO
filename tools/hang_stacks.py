"""Where is the game stuck? Dump a hung mgsvtpp.exe and print every thread's stack frames.

Usage (leave the hung game running, do not close it):
  python tools\\hang_stacks.py            # dumps the running mgsvtpp.exe, then prints stacks
  python tools\\hang_stacks.py some.dmp   # parse an existing minidump instead

The dump (about 1-2 GB) goes to the system temp folder and is deleted afterwards unless --keep.
Uses only Windows' own comsvcs.dll MiniDump; no downloads, nothing is written to the game folder.
Frames are 'module+offset' (stack scan, so a few are stale). mgsvcs_core.asi frames are marked <<<.
Offsets can be matched to our code with a linker map (build with /MAP) if one is needed.
"""

from __future__ import annotations

import os
import struct
import subprocess
import sys
import tempfile


def find_pid() -> int:
    out = subprocess.run(["tasklist", "/FI", "IMAGENAME eq mgsvtpp.exe", "/FO", "CSV", "/NH"],
                         capture_output=True, text=True).stdout
    for line in out.splitlines():
        parts = [p.strip('"') for p in line.split('","')]
        if len(parts) > 1 and parts[0].lower().startswith("mgsvtpp"):
            return int(parts[1])
    sys.exit("mgsvtpp.exe is not running")


def make_dump() -> str:
    pid = find_pid()
    path = os.path.join(tempfile.gettempdir(), "mgsvtpp_hang_%d.dmp" % pid)
    if os.path.exists(path):
        os.remove(path)
    subprocess.run(["rundll32.exe", r"C:\Windows\System32\comsvcs.dll", "MiniDump", str(pid), path, "full"],
                   check=False)
    if not os.path.exists(path):
        sys.exit("dump failed (try an elevated terminal)")
    return path


def parse(path: str) -> None:
    d = open(path, "rb").read()
    sig, _ver, nstreams, dirrva = struct.unpack_from("<IIII", d, 0)
    if sig != 0x504D444D:
        sys.exit("not a minidump")
    streams = {}
    for i in range(nstreams):
        t, sz, rva = struct.unpack_from("<III", d, dirrva + 12 * i)
        streams[t] = (sz, rva)
    mods = []
    _, rva = streams[4]
    n = struct.unpack_from("<I", d, rva)[0]
    for i in range(n):
        off = rva + 4 + i * 108
        base, msize, _, _, namerva = struct.unpack_from("<QIIII", d, off)
        nl = struct.unpack_from("<I", d, namerva)[0]
        name = d[namerva + 4:namerva + 4 + nl].decode("utf-16le").split(chr(92))[-1]
        mods.append((base, msize, name))

    def mod(a: int):
        for b, s, nm in mods:
            if b <= a < b + s:
                return "%s+0x%x" % (nm, a - b)
        return None

    ranges = []
    if 9 in streams:
        _, rva = streams[9]
        n, base = struct.unpack_from("<QQ", d, rva)
        off = base
        for i in range(n):
            a, s = struct.unpack_from("<QQ", d, rva + 16 + 16 * i)
            ranges.append((a, s, off))
            off += s
    elif 5 in streams:
        _, rva = streams[5]
        n = struct.unpack_from("<I", d, rva)[0]
        for i in range(n):
            a, s, r = struct.unpack_from("<QII", d, rva + 4 + 16 * i)
            ranges.append((a, s, r))

    def read(a: int, n: int) -> bytes:
        for b, s, o in ranges:
            if b <= a < b + s:
                return d[o + (a - b):o + min(s, a - b + n)]
        return b""

    _, rva = streams[3]
    n = struct.unpack_from("<I", d, rva)[0]
    print("threads: %d" % n)
    for i in range(n):
        off = rva + 4 + i * 48
        tid = struct.unpack_from("<I", d, off)[0]
        ctxsz, ctxrva = struct.unpack_from("<II", d, off + 40)
        rip = struct.unpack_from("<Q", d, ctxrva + 0xF8)[0]
        rsp = struct.unpack_from("<Q", d, ctxrva + 0x98)[0]
        stk = read(rsp, 16384)
        frames, seen = [], set()
        for k in range(0, len(stk) - 7, 8):
            m = mod(struct.unpack_from("<Q", stk, k)[0])
            if m and m not in seen and not m.startswith("ntdll") and not m.startswith("KERNEL"):
                seen.add(m)
                frames.append(m + (" <<<" if "mgsvcs_core" in m else ""))
        top = mod(rip) or hex(rip)
        mark = " <<<" if "mgsvcs_core" in top else ""
        print("\nthread %d  rip %s%s" % (tid, top, mark))
        for f in frames[:12]:
            print("    " + f)


def main() -> None:
    args = [a for a in sys.argv[1:] if not a.startswith("--")]
    keep = "--keep" in sys.argv
    path = args[0] if args else make_dump()
    try:
        parse(path)
    finally:
        if not args and not keep and os.path.exists(path):
            os.remove(path)


if __name__ == "__main__":
    main()
