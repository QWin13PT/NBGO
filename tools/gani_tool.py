"""Read MGSV TPP motion archives (.mtar type 2) and decode player clips (.gani) to poses (no game needed).

Format (worked out 2026-10-14 on player2_vehicle / player2_horse / player2_resident; every channel of every test clip
ends exactly on the clip's last frame):
  mtar: u32 sig, u32 count, u16 units (18), u16 channels (56), ..., u32 track offset @0x14; count x 0x20 entries
        {u64 hash, u32 offset, u16 size/16, u16, u16 extra chunk/16, ...}. hash = 0xFC5 << 52 |
        (CityHash64WithSeeds(path without "/Assets/", k2, last 8 chars reversed) & 0x3FFFFFFFFFFFF) (MtarTool).
        The track block (PES-style motion header) lists the 18 units / 56 channels with bit sizes (12 rot, 32 pos).
  gani (body): u32 frames, u32 0, 18 unit bytes, 56 x u32 {u8 bits (0x0c rot / 0x20 pos), u24 offset from THIS entry}.
        rot channel: PES key format (3 x 12-bit fraction, 3 sign bits, 8-bit frame step between keys, last key no
        step), padded to 2 bytes; quaternion as pes-gani (MIT): frac0 * pi/2 = half angle, frac1/frac2 = L1 axis parts.
        pos channel: float32 x 3 per key, u8 frame step between keys.
  Rig: /Assets/tpp/rig/frig/human_finger.frig (in resident00.fpk): 18 units, channel order = unit order:
        ch0/1 root rot/pos (actor space), ch2/3 hips rot / pos (pos relative to root), ch4-7 spine, chest, neck, head,
        ch8-10 L arm (clavicle rot, hand IK target pos in actor space, elbow swivel rot), ch11 L hand,
        ch12-15 R arm + hand, ch16/17 L leg (ankle IK target pos, knee swivel rot), ch18 L foot,
        ch19-21 R leg + foot, ch22/23 toes, ch24-55 fingers. Bone numbers = sna*_main0_def.fmdl.

Usage: python tools/gani_tool.py list <archive.mtar> [--names mtar_dictionary.txt] [--grep text]
       python tools/gani_tool.py dump <archive.mtar> <clip name> [--frame N]
Third-party: the key bit layout and quaternion rule follow pes-gani (MIT, github.com/jhnzbdev/pes-gani); clip
names / hash rule follow MtarTool (github.com/BobDoleOwndU/MtarTool).
"""
from __future__ import annotations

import argparse
import math
import os
import struct

M64 = 0xFFFFFFFFFFFFFFFF
K0, K1, K2, K3 = 0xc3a5c85c97cb3127, 0xb492b66fbe98f273, 0x9ae16a3b2f90404f, 0xc949d7c7509e6557
CLIP_ROOT = "/Assets/tpp/motion/SI_game/fani/bodies/"


# ---- CityHash64 (v1.0.3), as in GzsTool / pes-gani ---------------------------------------------------------------
def _f64(s, i): return struct.unpack_from("<Q", s, i)[0]
def _f32(s, i): return struct.unpack_from("<I", s, i)[0]
def _rot(v, n): return v if n == 0 else ((v >> n) | (v << (64 - n))) & M64
def _smix(v): return v ^ (v >> 47)


def _h16(u, v):
    km = 0x9ddfea08eb382d69
    a = ((u ^ v) * km) & M64
    a ^= a >> 47
    b = ((v ^ a) * km) & M64
    b ^= b >> 47
    return (b * km) & M64


def _l0_16(s, n):
    if n > 8:
        a, b = _f64(s, 0), _f64(s, n - 8)
        return _h16(a, ((b + n) & M64) >> n | (((b + n) & M64) << (64 - n)) & M64) ^ b
    if n >= 4:
        return _h16((n + (_f32(s, 0) << 3)) & M64, _f32(s, n - 4))
    if n > 0:
        y = (s[0] + (s[n >> 1] << 8)) & 0xFFFFFFFF
        z = (n + (s[n - 1] << 2)) & 0xFFFFFFFF
        return (_smix(((y * K2) ^ (z * K3)) & M64) * K2) & M64
    return K2


def _l17_32(s, n):
    a = (_f64(s, 0) * K1) & M64
    b = _f64(s, 8)
    c = (_f64(s, n - 8) * K2) & M64
    d = (_f64(s, n - 16) * K0) & M64
    return _h16((_rot((a - b) & M64, 43) + _rot(c, 30) + d) & M64, (a + _rot(b ^ K3, 20) - c + n) & M64)


def _l33_64(s, n):
    z = _f64(s, 24)
    a = (_f64(s, 0) + ((n + _f64(s, n - 16)) * K0)) & M64
    b = _rot((a + z) & M64, 52)
    c = _rot(a, 37)
    a = (a + _f64(s, 8)) & M64
    c = (c + _rot(a, 7)) & M64
    a = (a + _f64(s, 16)) & M64
    vf = (a + z) & M64
    vs = (b + _rot(a, 31) + c) & M64
    a = (_f64(s, 16) + _f64(s, n - 32)) & M64
    z = _f64(s, n - 8)
    b = _rot((a + z) & M64, 52)
    c = _rot(a, 37)
    a = (a + _f64(s, n - 24)) & M64
    c = (c + _rot(a, 7)) & M64
    a = (a + _f64(s, n - 16)) & M64
    wf = (a + z) & M64
    ws = (b + _rot(a, 31) + c) & M64
    r = _smix(((vf + ws) * K2 + (wf + vs) * K0) & M64)
    return (_smix((r * K0 + vs) & M64) * K2) & M64


def _weak(s, i, a, b):
    w, x, y, z = _f64(s, i), _f64(s, i + 8), _f64(s, i + 16), _f64(s, i + 24)
    a = (a + w) & M64
    b = _rot((b + a + z) & M64, 21)
    c = a
    a = (a + x + y) & M64
    b = (b + _rot(a, 44)) & M64
    return (a + z) & M64, (b + c) & M64


def city64(s: bytes) -> int:
    n = len(s)
    if n <= 16:
        return _l0_16(s, n)
    if n <= 32:
        return _l17_32(s, n)
    if n <= 64:
        return _l33_64(s, n)
    x = _f64(s, n - 40)
    y = (_f64(s, n - 16) + _f64(s, n - 56)) & M64
    z = _h16((_f64(s, n - 48) + n) & M64, _f64(s, n - 24))
    v = _weak(s, n - 64, n, z)
    w = _weak(s, n - 32, (y + K1) & M64, x)
    x = (x * K1 + _f64(s, 0)) & M64
    ln = (n - 1) & ~63
    i = 0
    while True:
        x = (_rot((x + y + v[0] + _f64(s, i + 8)) & M64, 37) * K1) & M64
        y = (_rot((y + v[1] + _f64(s, i + 48)) & M64, 42) * K1) & M64
        x ^= w[1]
        y = (y + v[0] + _f64(s, i + 40)) & M64
        z = (_rot((z + w[0]) & M64, 33) * K1) & M64
        v = _weak(s, i, (v[1] * K1) & M64, (x + w[0]) & M64)
        w = _weak(s, i + 32, (z + w[1]) & M64, (y + _f64(s, i + 16)) & M64)
        z, x = x, z
        i += 64
        ln -= 64
        if ln == 0:
            break
    return _h16((_h16(v[0], w[0]) + _smix(y) * K1 + z) & M64, (_h16(v[1], w[1]) + x) & M64)


def city64_seeds(s: bytes, a: int, b: int) -> int:
    return _h16((city64(s) - a) & M64, b)


def clip_hash(path: str) -> int:
    """mtar entry hash of a clip path like /Assets/tpp/motion/SI_game/fani/bodies/snap/snapplv/snapplv_s_dve_lp."""
    b = (path[len("/Assets/"):] if path.startswith("/Assets/") else path).encode()
    seed = bytearray(8)
    for j, i in enumerate(range(len(b) - 1, -1, -1)):
        if j >= 8:
            break
        seed[j] = b[i]
    return (0xFC5 << 52) | (city64_seeds(b, K2, struct.unpack("<Q", bytes(seed))[0]) & 0x3FFFFFFFFFFFF)


def clip_path(name: str) -> str:
    """'snapplv_s_dve_lp' -> full path (family folder = name up to the first '_', group = first 4 letters)."""
    fam = name.split("_")[0]
    return f"{CLIP_ROOT}{fam[:4]}/{fam}/{name}"


# ---- archive ----------------------------------------------------------------------------------------------------
class Mtar:
    def __init__(self, path: str):
        self.d = open(path, "rb").read()
        self.count = struct.unpack_from("<I", self.d, 4)[0]
        self.entries = {}
        for i in range(self.count):
            e = 0x20 + i * 0x20
            h, off, size = struct.unpack_from("<QIH", self.d, e)
            self.entries[h] = (off, size * 16)

    def clip(self, name: str) -> bytes | None:
        hit = self.entries.get(clip_hash(clip_path(name)))
        return None if hit is None else self.d[hit[0]:hit[0] + hit[1]]


# ---- clip -------------------------------------------------------------------------------------------------------
def _bits_reader(b: bytes):
    state = {"n": 0}

    def take(k):
        v = 0
        for i in range(k):
            n = state["n"]
            v |= ((b[n >> 3] >> (n & 7)) & 1) << i
            state["n"] = n + 1
        return v
    return take, state


def _quat(frac, signs):
    a, b = frac[1], frac[2]
    c = 1.0 - a - b
    n = math.sqrt(a * a + b * b + c * c)
    h = frac[0] * (math.pi / 2.0)
    s = math.sin(h) / n if n > 1e-9 else 0.0
    x, y, z = a * s, b * s, c * s
    return (-x if signs[0] else x, -y if signs[1] else y, -z if signs[2] else z, math.cos(h))


def _rot_keys(d: bytes, bits: int = 12):
    take, st = _bits_reader(d)
    total = len(d) * 8
    keys, f = [], 0
    while st["n"] + 3 * bits + 3 <= total:
        frac = [take(bits) / float(1 << bits) for _ in range(3)]
        sg = [take(1) for _ in range(3)]
        keys.append((f, _quat(frac, sg)))
        if st["n"] + 8 > total:
            break
        step = take(8)
        if step == 0:
            break
        f += step
    return keys


def _pos_keys(d: bytes):
    keys, p, f = [], 0, 0
    while p + 12 <= len(d):
        keys.append((f, struct.unpack_from("<3f", d, p)))
        p += 12
        if p >= len(d):
            break
        step = d[p]
        p += 1
        if step == 0:
            break
        f += step
    return keys


class Clip:
    def __init__(self, data: bytes, channels: int = 56):
        self.frames = struct.unpack_from("<I", data, 0)[0]
        self.tracks = []
        ents = []
        for i in range(channels):
            e = 0x1c + 4 * i
            ents.append((data[e], e + (data[e + 1] | data[e + 2] << 8 | data[e + 3] << 16)))
        for i, (bits, a) in enumerate(ents):
            b = ents[i + 1][1] if i + 1 < channels else len(data)
            if bits == 0x20:
                self.tracks.append(("pos", _pos_keys(data[a:b])))
            else:
                self.tracks.append(("rot", _rot_keys(data[a:b], bits)))

    def sample(self, ch: int, frame: float):
        kind, keys = self.tracks[ch]
        if len(keys) == 1 or frame <= keys[0][0]:
            return keys[0][1]
        for (f0, v0), (f1, v1) in zip(keys, keys[1:]):
            if frame <= f1:
                t = (frame - f0) / max(1, f1 - f0)
                if kind == "pos":
                    return tuple(a + (b - a) * t for a, b in zip(v0, v1))
                if sum(a * b for a, b in zip(v0, v1)) < 0:
                    v1 = tuple(-x for x in v1)
                q = [a + (b - a) * t for a, b in zip(v0, v1)]
                n = math.sqrt(sum(x * x for x in q)) or 1.0
                return tuple(x / n for x in q)
        return keys[-1][1]


def main() -> None:
    ap = argparse.ArgumentParser()
    ap.add_argument("cmd", choices=["list", "dump"])
    ap.add_argument("mtar")
    ap.add_argument("clip", nargs="?")
    ap.add_argument("--names", default=os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "game_dumps",
                                                   "tools", "mtar_dictionary.txt"))
    ap.add_argument("--grep", default="")
    ap.add_argument("--frame", type=float, default=0.0)
    a = ap.parse_args()
    m = Mtar(a.mtar)
    if a.cmd == "list":
        names = {}
        if os.path.exists(a.names):
            for line in open(a.names, encoding="utf-8", errors="replace"):
                line = line.strip()
                if line:
                    names[clip_hash(line)] = line.split("/")[-1]
        for h, (off, size) in m.entries.items():
            n = names.get(h, "#%x" % h)
            if a.grep in n:
                print("%7d  %s" % (size, n))
    else:
        c = Clip(m.clip(a.clip))
        print(a.clip, "frames", c.frames)
        for i, (kind, keys) in enumerate(c.tracks[:24]):
            v = c.sample(i, a.frame)
            print("  ch%2d %s keys %3d  (%s)" % (i, kind, len(keys), ", ".join("%.3f" % x for x in v)))


if __name__ == "__main__":
    main()
