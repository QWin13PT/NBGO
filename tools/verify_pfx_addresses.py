"""Static check of Phantom FX's (Nexus 2672, MIT) engine addresses against our mgsvtpp.exe (read-only, no disassembler).

The engine-scene port (ADR-0069 L1) and the frame-generation route (ADR-0059 U4) reuse their addresses. They were found on
Steam 1.0.15.4; this checks that our exe is byte-for-byte the build they describe at each one:
  code     the function's first bytes match their signature, and the RVA starts a function in .pdata
  vtable   the RVA lies in a read-only data section and its first slots point into executable code
  global   the RVA lies in a writable data section

Usage: python -I tools/verify_pfx_addresses.py [<exe>] [--md analysis/pfx_address_check.md]
Default exe: <game_dir>/mgsvtpp.exe from config.local.json.
"""
import argparse
import json
import struct
import sys
from pathlib import Path

REPO = Path(__file__).resolve().parent.parent

# (name, rva, first bytes) from their sources at e4af1ef (src/<file>.cpp, constexpr ...Start / ...Code).
CODE = [
    ("engine_scene visibility test A", 0x22C6F0, "48 89 5C 24 18 55 56 57 41 54 41 55 41 56 41 57 48 81 EC 40 0C 00 00"),
    ("engine_scene visibility test B", 0x22C8B0, "48 89 5C 24 18 55 56 57 41 54 41 55 41 56 41 57 48 81 EC 40 0C 00 00"),
    ("engine_brush brush ctor 1", 0x483460, "48 89 4C 24 08 55 56 57 48 83 EC 30"),
    ("engine_brush brush ctor 2", 0x483550, "48 89 4C 24 08 56 57 41 56 48 83 EC"),
    ("engine_brush brush dtor", 0x483A80, "48 89 4C 24 08 53 48 83 EC 30 48 C7"),
    ("engine_brush block ctor 1", 0x483650, "48 89 4C 24 08 55 56 57 48 83 EC 30"),
    ("engine_brush block ctor 2", 0x483730, "48 89 4C 24 08 53 56 57 48 83 EC 40"),
    ("engine_brush block ctor 3", 0x483860, "48 89 4C 24 08 55 56 57 48 83 EC 30"),
    ("engine_brush block dtor", 0x483B20, "48 89 4C 24 08 57 48 83 EC 30 48 C7"),
    ("game_loop frame start", 0x7F840, "40 53 56 57 48 83 EC 60 48 C7 44 24 20 FE FF FF FF"),
    ("game_loop frame end", 0x7FDB0, "48 83 EC 28 C7 81 A8 00 00 00 00 00 00 00"),
    ("render_scale renderer step", 0x24C220, "40 53 48 83 EC 20 48 8B D9 8B 89 98 01 00 00"),
    ("frame_rate SetGameFrameWaitType", 0x81090, "40 53 48 83 EC 20 48 B8 12 8E 7A 39 D6 A5 00 00"),
    # ADR-0069 am. 15-16
    ("draw_distance stream controller creation", 0x15F010, "40 53 48 83 EC 30 48 C7 44 24 20 FE FF FF FF"),
    ("draw_distance level of detail select", 0x205AF0, "4C 8B DC 55 56 57 48 83 EC 50 49 C7 43 B8 FE FF FF FF"),
    ("draw_distance LOD resolution setter (leaf)", 0x1BB2D0, "89 0D 5E 81 9B 02 C3"),
    ("sun_movement step test (mid-function)", 0x79D51D, "8B 87 CC 00 00 00 40 B6 01 C1 E8 03 40 84 C6 0F 84 28 02 00 00"),
]
VTABLES = [
    ("visibility manager", 0x21065C8), ("instance group", 0x2106720), ("model", 0x20F4D90), ("model resource", 0x21027C0),
    ("texture manager", 0x21046E8), ("texture handle", 0x2104710), ("object registry", 0x20F08C8),
    ("object brush", 0x2165200), ("object brush block", 0x2165350),
]
GLOBALS = [
    ("texture manager global", 0x2B79B18), ("object registry global", 0x2BA04A8), ("model type number", 0x29E51B4),
]

IMAGE_SCN_MEM_EXECUTE = 0x20000000
IMAGE_SCN_MEM_WRITE = 0x80000000


class Pe:
    def __init__(self, data: bytes):
        self.data = data
        e_lfanew = struct.unpack_from("<I", data, 0x3C)[0]
        if data[e_lfanew:e_lfanew + 4] != b"PE\0\0":
            raise ValueError("not a PE file")
        nsec, opt_size = struct.unpack_from("<H", data, e_lfanew + 6)[0], struct.unpack_from("<H", data, e_lfanew + 20)[0]
        opt = e_lfanew + 24
        self.image_base = struct.unpack_from("<Q", data, opt + 24)[0]
        self.timestamp = struct.unpack_from("<I", data, e_lfanew + 8)[0]
        exc_rva, exc_size = struct.unpack_from("<II", data, opt + 112 + 3 * 8)
        self.sections = []
        for i in range(nsec):
            o = opt + opt_size + i * 40
            name = data[o:o + 8].rstrip(b"\0").decode(errors="replace")
            vsize, va, rsize, rptr = struct.unpack_from("<IIII", data, o + 8)
            chars = struct.unpack_from("<I", data, o + 36)[0]
            self.sections.append((name, va, max(vsize, rsize), rptr, rsize, chars))
        self.func_starts = set()
        off = self.offset(exc_rva)
        if off is not None:
            for k in range(exc_size // 12):
                self.func_starts.add(struct.unpack_from("<I", data, off + k * 12)[0])

    def section(self, rva):
        for s in self.sections:
            if s[1] <= rva < s[1] + s[2]:
                return s
        return None

    def offset(self, rva):
        s = self.section(rva)
        if s is None or rva - s[1] >= s[4]:
            return None
        return s[3] + rva - s[1]

    def read(self, rva, n):
        off = self.offset(rva)
        return None if off is None else self.data[off:off + n]


def check(pe: Pe):
    rows = []
    for name, rva, sig in CODE:
        want = bytes.fromhex(sig)
        got = pe.read(rva, len(want))
        ok = got == want
        start = rva in pe.func_starts
        rows.append(("code", name, rva, ok and start, f"bytes {'match' if ok else 'DIFFER'}; {'function start' if start else 'NOT a .pdata start'}"))
    for name, rva in VTABLES:
        s = pe.section(rva)
        ro = s is not None and not (s[5] & (IMAGE_SCN_MEM_WRITE | IMAGE_SCN_MEM_EXECUTE))
        slots = 0
        for k in range(4):
            b = pe.read(rva + 8 * k, 8)
            if b is None:
                break
            target = struct.unpack("<Q", b)[0] - pe.image_base
            t = pe.section(target) if 0 <= target < 1 << 32 else None
            # leaf functions (a bare ret, mov eax / ret) have no .pdata entry: executable code is enough
            if t is None or not (t[5] & IMAGE_SCN_MEM_EXECUTE):
                break
            slots += 1
        ok = ro and slots == 4
        rows.append(("vtable", name, rva, ok, f"section {s[0] if s else '?'}{' (read-only)' if ro else ''}; {slots}/4 first slots point into code"))
    for name, rva in GLOBALS:
        s = pe.section(rva)
        ok = s is not None and bool(s[5] & IMAGE_SCN_MEM_WRITE)
        rows.append(("global", name, rva, ok, f"section {s[0] if s else '?'}{' (writable)' if ok else ''}"))
    return rows


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("exe", nargs="?", type=Path)
    ap.add_argument("--md", type=Path)
    a = ap.parse_args()
    exe = a.exe
    if exe is None:
        cfg = json.loads((REPO / "config.local.json").read_text())
        exe = Path(cfg["game_dir"]) / "mgsvtpp.exe"
    pe = Pe(exe.read_bytes())
    rows = check(pe)
    passed = sum(1 for r in rows if r[3])
    lines = [f"exe: {exe} (PE timestamp 0x{pe.timestamp:08X}, {len(pe.func_starts)} .pdata functions)",
             f"result: {passed} / {len(rows)} pass", "",
             "| kind | what | RVA | pass | detail |", "|---|---|---|---|---|"]
    lines += [f"| {k} | {n} | `0x{r:X}` | {'yes' if ok else '**NO**'} | {d} |" for k, n, r, ok, d in rows]
    text = "\n".join(lines)
    print(text)
    if a.md:
        a.md.write_text(text + "\n", encoding="utf-8")
    return 0 if passed == len(rows) else 1


if __name__ == "__main__":
    sys.exit(main())
