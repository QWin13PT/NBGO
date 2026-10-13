"""Readers for a reference-scene export (tools/rdc_export_scene.py, ADR-0040 R1).

    from ref_io import Scene
    s = Scene("captures/emu/ref_sky_sun_clear_day")
    depth = s.texture(s.srv("COMBINE", 11))       # float32 HxW (reversed-Z)
    cb = s.cb("SUN", "cPSScene")                   # float32 (rows, 4)
"""

from __future__ import annotations

import os

import numpy as np


def _r11g11b10(raw):
    v = raw.view(np.uint32)

    def f(bits, mbits):
        e = (bits >> mbits) & 0x1F
        m = bits & ((1 << mbits) - 1)
        out = np.where(e == 0, m / float(1 << mbits) * 2.0 ** -14,
                       (1.0 + m / float(1 << mbits)) * np.exp2(e.astype(np.float64) - 15))
        return out.astype(np.float32)

    r = f(v & 0x7FF, 6)
    g = f((v >> 11) & 0x7FF, 6)
    b = f((v >> 22) & 0x3FF, 5)
    return np.stack([r, g, b], -1)


def decode(raw: bytes, fmt: str, w: int, h: int, d: int = 1) -> np.ndarray:
    """Raw mip-0 bytes -> float array (h, w, channels) (or (d, h, w, c) for 3D). Unknown formats raise."""
    a = np.frombuffer(raw, np.uint8)
    n = w * h * d
    shape = (d, h, w) if d > 1 else (h, w)
    if fmt in ("R16G16B16A16_FLOAT", "R16G16B16A16_TYPELESS"):
        out = a[: n * 8].view(np.float16).astype(np.float32).reshape(*shape, 4)
    elif fmt in ("R32G32B32A32_FLOAT", "R32G32B32A32_TYPELESS"):
        out = a[: n * 16].view(np.float32).reshape(*shape, 4)
    elif fmt in ("R16G16_FLOAT", "R16G16_TYPELESS"):
        out = a[: n * 4].view(np.float16).astype(np.float32).reshape(*shape, 2)
    elif fmt in ("R16_FLOAT",):
        out = a[: n * 2].view(np.float16).astype(np.float32).reshape(*shape, 1)
    elif fmt in ("R32_FLOAT", "R32_TYPELESS", "D32_FLOAT"):
        out = a[: n * 4].view(np.float32).reshape(*shape, 1)
    elif fmt in ("R32G8X24_TYPELESS", "D32S8_TYPELESS", "D32_FLOAT_S8X24_UINT", "R32_FLOAT_X8X24_TYPELESS", "D32S8"):
        out = a[: n * 8].view(np.float32).reshape(*shape, 2)[..., :1]
    elif fmt in ("R24G8_TYPELESS", "D24S8_TYPELESS", "D24_UNORM_S8_UINT", "D24S8", "R24_UNORM_X8_TYPELESS"):
        out = ((a[: n * 4].view(np.uint32) & 0xFFFFFF) / 16777215.0).astype(np.float32).reshape(*shape, 1)
    elif fmt in ("B8G8R8A8_UNORM", "B8G8R8A8_TYPELESS", "B8G8R8X8_UNORM", "B8G8R8A8_SRGB"):
        out = (a[: n * 4].reshape(*shape, 4)[..., [2, 1, 0, 3]] / 255.0).astype(np.float32)
    elif fmt in ("R8G8B8A8_UNORM", "R8G8B8A8_TYPELESS", "R8G8B8A8_SRGB"):
        out = (a[: n * 4].reshape(*shape, 4) / 255.0).astype(np.float32)
    elif fmt in ("R10G10B10A2_UNORM", "R10G10B10A2_TYPELESS"):
        v = a[: n * 4].view(np.uint32)
        out = np.stack([(v & 1023) / 1023.0, ((v >> 10) & 1023) / 1023.0, ((v >> 20) & 1023) / 1023.0,
                        (v >> 30) / 3.0], -1).astype(np.float32).reshape(*shape, 4)
    elif fmt in ("R11G11B10_FLOAT",):
        out = _r11g11b10(a[: n * 4]).reshape(*shape, 3)
    elif fmt in ("R8G8_UNORM",):
        out = (a[: n * 2].reshape(*shape, 2) / 255.0).astype(np.float32)
    elif fmt in ("R8_UNORM", "R8_TYPELESS", "A8_UNORM"):
        out = (a[:n].reshape(*shape, 1) / 255.0).astype(np.float32)
    else:
        raise ValueError("unknown format " + fmt)
    return out


class Scene:
    def __init__(self, folder: str):
        self.dir = folder
        self.tex = {}       # rid -> (fmt, w, h, d)
        self.events = []    # (tag, eid, pshash, source)
        self.cbs = {}       # eid -> {name: file}
        self.cb_slots = {}  # eid -> {slot: file}
        self.srvs = {}      # eid -> {slot: (name, rid, viewfmt, dumped)}
        self.rts = {}       # eid -> (rid, fmt, w, h, file)
        self.geom = []      # dicts
        self.main_depth = self.sun_atlas = 0
        self.mod_active = False   # capture taken with our plugin active (ADR-0040 U2)
        self.mode = "fox"
        for line in open(os.path.join(folder, "scene.txt")):
            f = line.split()
            if not f:
                continue
            k = f[0]
            if k == "TEX":
                self.tex[int(f[1])] = (f[2], int(f[3]), int(f[4]), int(f[5]))
            elif k == "EVENT":
                self.events.append((f[1], int(f[2]), f[3], f[4]))
            elif k == "CB":
                self.cbs.setdefault(int(f[1]), {})[f[2]] = f[5]
                self.cb_slots.setdefault(int(f[1]), {})[int(f[3])] = f[5]
            elif k == "SRV":
                self.srvs.setdefault(int(f[1]), {})[int(f[2])] = (f[3], int(f[4]), f[5], int(f[6]))
            elif k == "RT":
                self.rts[int(f[1])] = (int(f[2]), f[3], int(f[4]), int(f[5]), f[6])
            elif k == "MODE":
                self.mode = f[1]   # fox / legacy / unified (ADR-0040 U2 capture cycle)
            elif k == "MOD_ACTIVE":
                self.mod_active = int(f[1]) != 0
            elif k == "MAIN_DEPTH":
                self.main_depth = int(f[1])
            elif k == "SUN_ATLAS":
                self.sun_atlas = int(f[1])
            elif k == "GEOM":
                self.geom.append({
                    "eid": int(f[1]), "cat": f[2], "inst": int(f[3]), "voff": int(f[4]), "vbytes": int(f[5]),
                    "stride": int(f[6]), "ioff": int(f[7]), "nidx": int(f[8]), "istride": int(f[9]),
                    "base": int(f[10]), "dsv": int(f[11]), "topo": f[12], "cb": f[13], "vs": f[14], "ps": f[15]})

    def event(self, tag, n=0):
        ev = [e for e in self.events if e[0] == tag]
        return ev[n][1] if len(ev) > n else None

    def event_list(self, tag):
        return [e[1] for e in self.events if e[0] == tag]

    def srv(self, tag_or_eid, slot):
        eid = tag_or_eid if isinstance(tag_or_eid, int) else self.event(tag_or_eid)
        return self.srvs[eid][slot][1]

    def texture(self, rid, view_fmt=None) -> np.ndarray:
        """view_fmt: the SRV's format (e.g. B8G8R8A8_SRGB -> converted to linear, as the shader sees it)."""
        fmt, w, h, d = self.tex[rid]
        raw = open(os.path.join(self.dir, "tex_%d.bin" % rid), "rb").read()
        out = decode(raw, view_fmt if view_fmt and "TYPELESS" in fmt else fmt, w, h, d)
        if view_fmt and view_fmt.endswith("_SRGB"):
            c = out[..., :3]
            out[..., :3] = np.where(c <= 0.04045, c / 12.92, ((c + 0.055) / 1.055) ** 2.4)
        return out

    def srv_texture(self, tag_or_eid, slot) -> np.ndarray:
        """Texture bound at a lighting event's PS slot, decoded with the SRV's own view format."""
        eid = tag_or_eid if isinstance(tag_or_eid, int) else self.event(tag_or_eid)
        name, rid, vfmt, ok = self.srvs[eid][slot]
        return self.texture(rid, vfmt)

    def rt(self, tag_or_eid) -> np.ndarray:
        eid = tag_or_eid if isinstance(tag_or_eid, int) else self.event(tag_or_eid)
        rid, fmt, w, h, fn = self.rts[eid]
        return decode(open(os.path.join(self.dir, fn), "rb").read(), fmt, w, h)

    def cb(self, tag_or_eid, name) -> np.ndarray:
        eid = tag_or_eid if isinstance(tag_or_eid, int) else self.event(tag_or_eid)
        fn = self.cbs[eid][name]
        return np.fromfile(os.path.join(self.dir, fn), np.float32).reshape(-1, 4)

    def cb_raw(self, fn) -> np.ndarray:
        return np.fromfile(os.path.join(self.dir, fn), np.float32).reshape(-1, 4)
