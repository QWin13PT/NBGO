"""Loaders for the strand lab (tests/hair_strands.py): one capture's hair cards and frame buffers, exported by
tools/rdc_export_hair.py into captures/emu/hair_<capture>_fox and _bald (gitignored game data).

Conventions (FINDINGS "G-buffer" / analysis/materials.md "Hair"): view space x right, y up, z away from the camera;
clip = M_proj . view (rows = cVSScene m_projection); depth -> view z = p.z / (depth - p.w) with p = m_projectionParam.
"""

from __future__ import annotations

from pathlib import Path

import numpy as np
from PIL import Image

ROOT = Path(__file__).resolve().parents[1]
W, H = 1920, 1080
# post-VS layout of fox3ddf_hair_vs (stride 100): SV_Position 4, COLOR0 4, TEXCOORD0 2, TEXCOORD3 3, TEXCOORD4 3 (surface ->
# eye, view space), TEXCOORD5 3 (tangent), TEXCOORD6 3 (binormal = strand), TEXCOORD7 3 (normal)
VS_FIELDS = {"pos": (0, 4), "color": (4, 4), "uv": (8, 2), "t3": (10, 3), "eye": (13, 3), "tan": (16, 3), "bin": (19, 3),
             "nrm": (22, 3)}


def export_dir(capture: str, kind: str) -> Path:
    return ROOT / "captures" / "emu" / f"hair_{capture}_{kind}"


def load_cards(capture: str = "materials-frame2406", eids=(1962, 1973, 1984)) -> dict:
    """All hair draws as one triangle mesh: per-vertex fields + view-space position, triangles (n, 3)."""
    d = export_dir(capture, "fox")
    cb = np.frombuffer((d / "cvsscene.bin").read_bytes(), dtype=np.float32).reshape(-1, 4)
    proj = cb[4:8].astype(np.float64)
    inv = np.linalg.inv(proj)
    fields = {k: [] for k in VS_FIELDS}
    tris = []
    base = 0
    for eid in eids:
        v = np.frombuffer((d / f"hair_{eid}_vs.bin").read_bytes(), dtype=np.float32).reshape(-1, 25)
        ib = np.frombuffer((d / f"hair_{eid}_ib.bin").read_bytes(), dtype=np.uint16).astype(np.int64)
        for k, (o, n) in VS_FIELDS.items():
            fields[k].append(v[:, o:o + n])
        tris.append(ib.reshape(-1, 3) + base)
        base += len(v)
    out = {k: np.concatenate(fields[k]).astype(np.float64) for k in fields}
    out["tris"] = np.concatenate(tris)
    vh = out["pos"] @ inv.T
    out["view"] = vh[:, :3] / vh[:, 3:4]
    out["proj"] = proj
    out["cb"] = cb
    return out


def to_pixels(clip: np.ndarray) -> np.ndarray:
    ndc = clip[:, :2] / clip[:, 3:4]
    return np.stack([(ndc[:, 0] * 0.5 + 0.5) * W, (0.5 - ndc[:, 1] * 0.5) * H], -1)


def project(view: np.ndarray, proj: np.ndarray) -> np.ndarray:
    """view-space points (n, 3) -> pixel xy (n, 2) and clip w."""
    c = np.concatenate([view, np.ones((len(view), 1))], -1) @ proj.T
    return to_pixels(c), c[:, 3]


def load_rgba16f(path: Path) -> np.ndarray:
    return np.frombuffer(path.read_bytes(), dtype=np.float16).reshape(H, W, 4).astype(np.float32)


def load_depth(path: Path) -> np.ndarray:
    """D32_FLOAT_S8X24: 8 bytes per texel, float depth first."""
    return np.frombuffer(path.read_bytes(), dtype=np.float32).reshape(H, W, 2)[..., 0].copy()


def view_z(depth: np.ndarray, cb: np.ndarray) -> np.ndarray:
    p = cb[21]
    with np.errstate(divide="ignore"):
        return p[2] / (depth - p[3])


def load_frame(capture: str, kind: str) -> dict:
    d = export_dir(capture, kind)
    f = {
        "final": np.asarray(Image.open(d / "final.png").convert("RGB")).astype(np.float32) / 255.0,
        "albedo": np.frombuffer((d / "combine_t8.bin").read_bytes(), dtype=np.uint8).reshape(H, W, 4)[..., [2, 1, 0, 3]]
        .astype(np.float32) / 255.0,
        "light_d": load_rgba16f(d / "combine_t9.bin"),
        "light_s": load_rgba16f(d / "combine_t10.bin"),
        "ambient_d": load_rgba16f(d / "ambient_diffuse.bin"),
        "depth": load_depth(d / "combine_t11.bin"),
    }
    return f


def load_hair_textures(capture: str = "materials-frame2406") -> dict:
    d = export_dir(capture, "fox")
    t = {}
    for k, name in (("t0", "diffuse"), ("t1", "srm"), ("t2", "translucent"), ("t3", "shift")):
        t[name] = np.asarray(Image.open(d / f"tex_{k}.png").convert("RGBA")).astype(np.float32) / 255.0
    return t
