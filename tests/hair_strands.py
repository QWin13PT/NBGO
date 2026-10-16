"""Strand lab: Snake's hair as real 3D strands, rendered offline into a captured frame next to the game's hair cards.

Data: tools/rdc_export_hair.py exports of one capture (tests/hair_strands_data.py), both under the same lab sun:
  _fox  = the game's hair (reference), _bald = the same frame with the hair cards hidden (background).
Steps:
  1. orientation field of the painted strands in the hair texture (structure tensor of the alpha)
  2. trace the painted strands as curves in texture space
  3. lift every curve onto every hair card that uses that part of the texture (UV -> 3D through the card's triangles),
     then add jittered copies for density / volume
  4. render at SS x SS samples per pixel: thin strands, depth-tested against the frame, lit by a hair model
     (Kajiya diffuse, Marschner-style R / TRT / TT lobes) with self-shadowing from a deep opacity map toward the sun
  5. map the strands' light to screen colour with a curve fitted on the frame itself (Fox's exposure / tone / grade),
     composite over the bald frame, sheet: game | strands
Usage: python tests/hair_strands.py [--seeds 9000] [--copies 2] [--ss 4] [--light side]
Writes captures/results/hair_lab/strands_<light>.png (local only: built from game data).
"""

from __future__ import annotations

import argparse
import sys
import time
from pathlib import Path

import numpy as np
from PIL import Image, ImageDraw

sys.path.insert(0, str(Path(__file__).resolve().parent))
from hair_strands_data import (H, ROOT, W, load_cards, load_frame, load_hair_textures, view_z)  # noqa: E402

CAPTURE = "materials-frame2406"
LIGHTS = {"side": (-0.60, 0.55, -0.55), "back": (0.35, 0.45, 0.82)}
SUN_RGB = np.array([1.243, 1.193, 1.119], np.float32)   # lab sun in light-buffer units (frame sun luminance x 250, white)
CROP = (1150, 0, 1650, 480)
MAX_TURN = 2.2   # radians (~125 degrees) a traced strand may turn in total: real hairs do not loop on a 1 cm scale
rng = np.random.default_rng(7)


# ---------------------------------------------------------------- texture space
def blur(img: np.ndarray, sigma: float) -> np.ndarray:
    r = int(3 * sigma + 0.5)
    k = np.exp(-0.5 * (np.arange(-r, r + 1) / sigma) ** 2)
    k /= k.sum()
    out = np.apply_along_axis(lambda m: np.convolve(m, k, mode="same"), 0, img)
    return np.apply_along_axis(lambda m: np.convolve(m, k, mode="same"), 1, out)


def orientation_field(alpha: np.ndarray, sigma: float = 2.0):
    gy, gx = np.gradient(blur(alpha, 0.8))
    j11, j22, j12 = blur(gx * gx, sigma), blur(gy * gy, sigma), blur(gx * gy, sigma)
    # the strands run perpendicular to the dominant gradient
    theta = 0.5 * np.arctan2(2 * j12, j11 - j22) + np.pi / 2
    tr = j11 + j22
    coh = np.sqrt((j11 - j22) ** 2 + 4 * j12 ** 2) / np.maximum(tr, 1e-9)
    return np.cos(theta), np.sin(theta), coh


def bilinear(img: np.ndarray, x: np.ndarray, y: np.ndarray) -> np.ndarray:
    h, w = img.shape[:2]
    x = np.clip(x, 0, w - 1.001)
    y = np.clip(y, 0, h - 1.001)
    x0, y0 = x.astype(int), y.astype(int)
    fx, fy = x - x0, y - y0
    if img.ndim == 3:
        fx, fy = fx[:, None], fy[:, None]
    return (img[y0, x0] * (1 - fx) * (1 - fy) + img[y0, x0 + 1] * fx * (1 - fy) +
            img[y0 + 1, x0] * (1 - fx) * fy + img[y0 + 1, x0 + 1] * fx * fy)


def trace_strands(alpha, dx, dy, n_seeds, step=0.75, max_steps=500, stop=0.12):
    """Streamlines of the orientation field from seeds on painted hair; returns a list of (n, 3) arrays (x, y, alpha)."""
    h, w = alpha.shape
    ys, xs = np.nonzero(alpha > 0.45)
    pick = rng.choice(len(xs), size=min(n_seeds * 3, len(xs)), replace=False)
    occ = np.zeros((h // 2 + 1, w // 2 + 1), bool)   # 2 px occupancy: one strand per painted line
    sx, sy = xs[pick] + rng.random(len(pick)), ys[pick] + rng.random(len(pick))
    keep = []
    for x, y in zip(sx, sy):
        if not occ[int(y) // 2, int(x) // 2]:
            keep.append((x, y))
            occ[int(y) // 2, int(x) // 2] = True
        if len(keep) >= n_seeds:
            break
    return _trace(alpha, dx, dy, np.array(keep), None, step, max_steps, stop)


def _trace(alpha, dx, dy, seeds, occ, step, max_steps, stop):
    """Streamlines both ways from every seed (vectorised); a line stops where the paint fades, at the border, or (occ
    given) when it runs into the footprint of strands already kept, after leaving its own first 2 px."""
    h, w = alpha.shape
    halves = []
    for sign in (1.0, -1.0):
        x, y = seeds[:, 0].copy(), seeds[:, 1].copy()
        pdx = bilinear(dx, x, y) * sign
        pdy = bilinear(dy, x, y) * sign
        alive = np.ones(len(x), bool)
        turned = np.zeros(len(x))   # total turning so far: swirls in the paint would otherwise trace closed loops
        pts = [np.stack([x, y, bilinear(alpha, x, y)], -1)]
        for k in range(max_steps):
            ddx, ddy = bilinear(dx, x, y), bilinear(dy, x, y)
            flip = (ddx * pdx + ddy * pdy) < 0
            ddx, ddy = np.where(flip, -ddx, ddx), np.where(flip, -ddy, ddy)
            n = np.maximum(np.hypot(ddx, ddy), 1e-6)
            ddx, ddy = ddx / n, ddy / n
            pn = np.maximum(np.hypot(pdx, pdy), 1e-6)
            turned += np.arccos(np.clip((ddx * pdx + ddy * pdy) / pn, -1.0, 1.0))
            alive &= turned < MAX_TURN
            x = np.where(alive, x + ddx * step, x)
            y = np.where(alive, y + ddy * step, y)
            a = bilinear(alpha, x, y)
            alive &= (a > stop) & (x > 1) & (y > 1) & (x < w - 2) & (y < h - 2)
            if occ is not None and k * step > 2.0:
                alive &= ~occ[np.clip(y.astype(int), 0, h - 1), np.clip(x.astype(int), 0, w - 1)]
            pdx, pdy = ddx, ddy
            pts.append(np.where(alive[:, None], np.stack([x, y, a], -1), np.nan))
            if not alive.any():
                break
        halves.append(np.stack(pts, 1))   # (seeds, steps, 3)
    strands = []
    for i in range(len(seeds)):
        fwd = halves[0][i][~np.isnan(halves[0][i][:, 0])]
        bwd = halves[1][i][1:][~np.isnan(halves[1][i][1:, 0])][::-1]
        s = np.concatenate([bwd, fwd])
        if len(s) >= 8:
            strands.append(s)
    return strands


def trace_even(alpha, dx, dy, rounds=6, per_round=5000, sep_px=1.0, step=0.75, max_steps=500, stop=0.12):
    """Evenly spaced strands (after Jobard & Lefer): in rounds, seed only on painted hair not yet covered, stop a new
    strand where it meets a kept one, and keep only the stretches of each new strand that do not overlap kept strands
    (longest first). Converging streamlines no longer pile up into one thick, extra-bright strand."""
    h, w = alpha.shape
    occ = np.zeros((h, w), bool)
    r = int(sep_px)   # footprint half-width: 0 = strands may run in neighbouring texels
    painted = alpha > 0.45
    out = []
    for _ in range(rounds):
        fy, fx = np.nonzero(painted & ~occ)
        if len(fx) == 0:
            break
        pick = rng.choice(len(fx), size=min(per_round, len(fx)), replace=False)
        seeds = np.stack([fx[pick] + rng.random(len(pick)), fy[pick] + rng.random(len(pick))], -1)
        for s in sorted(_trace(alpha, dx, dy, seeds, occ, step, max_steps, stop), key=len, reverse=True):
            x = np.clip(s[:, 0].astype(int), 0, w - 1)
            y = np.clip(s[:, 1].astype(int), 0, h - 1)
            free = ~occ[y, x]
            edges = np.flatnonzero(np.diff(np.concatenate([[0], free.astype(np.int8), [0]])))
            for a0, a1 in zip(edges[0::2], edges[1::2]):
                if a1 - a0 < 8:
                    continue
                out.append(s[a0:a1])
                for oy in range(-r, r + 1):
                    for ox in range(-r, r + 1):
                        occ[np.clip(y[a0:a1] + oy, 0, h - 1), np.clip(x[a0:a1] + ox, 0, w - 1)] = True
    return out


def thin_texture_strands(strands, shape, sep_px=1.0, max_overlap=0.5):
    """Streamlines from different seeds on one painted line converge onto the same curve; overlapping copies would come
    out as one thick, extra-bright strand. Longest first, a strand is kept only if at most max_overlap of its points lie
    within sep_px of strands already kept (occupancy raster)."""
    h, w = shape
    occ = np.zeros((h, w), bool)
    r = int(np.ceil(sep_px))
    keep = []
    for s in sorted(strands, key=len, reverse=True):
        x = np.clip(s[:, 0].astype(int), 0, w - 1)
        y = np.clip(s[:, 1].astype(int), 0, h - 1)
        if occ[y, x].mean() > max_overlap:
            continue
        keep.append(s)
        for oy in range(-r, r + 1):
            for ox in range(-r, r + 1):
                occ[np.clip(y + oy, 0, h - 1), np.clip(x + ox, 0, w - 1)] = True
    return keep


# ---------------------------------------------------------------- texture -> cards
def card_ids(tris: np.ndarray, nverts: int) -> np.ndarray:
    parent = np.arange(nverts)

    def find(a):
        while parent[a] != a:
            parent[a] = parent[parent[a]]
            a = parent[a]
        return a
    for t in tris:
        r0 = find(t[0])
        for v in t[1:]:
            r = find(v)
            if r != r0:
                parent[r] = r0
    return np.array([find(t[0]) for t in tris])


def lift_to_cards(strands, cards, tex_w, tex_h):
    """Every texture-space strand point inside a card triangle -> a 3D point on that card. Returns 3D polylines."""
    tris = cards["tris"]
    uvpx = cards["uv"] * np.array([tex_w, tex_h])
    cid = card_ids(tris, len(uvpx))
    # all strand points with (strand, index)
    sid = np.concatenate([np.full(len(s), i) for i, s in enumerate(strands)])
    sidx = np.concatenate([np.arange(len(s)) for s in strands])
    P = np.concatenate(strands)
    cell = 16
    gx, gy = (P[:, 0] // cell).astype(int), (P[:, 1] // cell).astype(int)
    order = np.lexsort((gx, gy))
    keyed = gy[order] * 10000 + gx[order]
    hits = []   # (card, strand, idx, tri, b0, b1, b2)
    for t, tri in enumerate(tris):
        a, b, c = uvpx[tri]
        lo, hi = np.minimum(np.minimum(a, b), c), np.maximum(np.maximum(a, b), c)
        cand = []
        for cy in range(int(lo[1] // cell), int(hi[1] // cell) + 1):
            k0, k1 = cy * 10000 + int(lo[0] // cell), cy * 10000 + int(hi[0] // cell)
            i0, i1 = np.searchsorted(keyed, k0), np.searchsorted(keyed, k1, side="right")
            cand.append(order[i0:i1])
        if not cand:
            continue
        cand = np.concatenate(cand)
        if len(cand) == 0:
            continue
        p = P[cand, :2]
        v0, v1, v2 = b - a, c - a, p - a
        d00, d01, d11 = v0 @ v0, v0 @ v1, v1 @ v1
        den = d00 * d11 - d01 * d01
        if abs(den) < 1e-9:
            continue
        d20, d21 = v2 @ v0, v2 @ v1
        w1 = (d11 * d20 - d01 * d21) / den
        w2 = (d00 * d21 - d01 * d20) / den
        w0 = 1 - w1 - w2
        inside = (w0 >= -1e-4) & (w1 >= -1e-4) & (w2 >= -1e-4)
        j = np.nonzero(inside)[0]
        if len(j):
            hits.append(np.stack([np.full(len(j), cid[t]), sid[cand[j]], sidx[cand[j]], np.full(len(j), t),
                                  w0[j], w1[j], w2[j]], -1))
    hits = np.concatenate(hits)
    order = np.lexsort((hits[:, 2], hits[:, 1], hits[:, 0]))
    hits = hits[order]
    same = (np.diff(hits[:, 0]) == 0) & (np.diff(hits[:, 1]) == 0) & (np.diff(hits[:, 2]) == 0)
    hits = hits[np.concatenate([[True], ~same])]   # one hit per (card, strand, point)
    out = []
    brk = np.nonzero((np.diff(hits[:, 0]) != 0) | (np.diff(hits[:, 1]) != 0) | (np.diff(hits[:, 2]) != 1))[0] + 1
    for run in np.split(np.arange(len(hits)), brk):
        if len(run) < 6:
            continue
        h = hits[run]
        tv = tris[h[:, 3].astype(int)]
        w = h[:, 4:7]
        pos = (cards["view"][tv] * w[:, :, None]).sum(1)
        nrm = (cards["nrm"][tv] * w[:, :, None]).sum(1)
        uv = (cards["uv"][tv] * w[:, :, None]).sum(1)
        a = strands[int(h[0, 1])][h[:, 2].astype(int), 2]
        out.append({"pos": pos, "nrm": nrm / np.linalg.norm(nrm, axis=1, keepdims=True), "uv": uv, "alpha": a,
                    "tsid": int(h[0, 1])})
    return out


def dedupe(polys, min_mm=1.5):
    """Stacked hair cards reuse the same texture patch a fraction of a millimetre apart, so one painted strand comes out
    several times in nearly the same place (measured: 77 % of lifted strands within 1 mm of such a twin) and the twins add
    up into thick bright bundles. Keep one strand per painted strand and place: a later copy whose midpoint lies within
    min_mm of a kept copy's polyline is a twin (cards cut a strand at different points, so the ends need not match)."""
    by_tex = {}
    for i, p in enumerate(polys):
        by_tex.setdefault(p["tsid"], []).append(i)
    keep = []
    lim = min_mm * 1e-3
    for idx in by_tex.values():
        idx = sorted(idx, key=lambda i: -len(polys[i]["pos"]))   # keep the longest piece first
        kept = []
        for i in idx:
            q = polys[i]["pos"]
            mid = q[len(q) // 2]
            if all(np.linalg.norm(k - mid, axis=1).min() > lim for k in kept):
                kept.append(q)
                keep.append(i)
    return [polys[i] for i in sorted(keep)]


def orient_roots(polys, centre):
    """Root first: the end nearer the head's centre (hair grows out of the scalp). Adds t = 0 at the root .. 1 at the tip."""
    for p in polys:
        if np.linalg.norm(p["pos"][0] - centre) > np.linalg.norm(p["pos"][-1] - centre):
            for k in ("pos", "nrm", "uv", "alpha"):
                p[k] = p[k][::-1].copy()
        p["t"] = np.linspace(0.0, 1.0, len(p["pos"]))
    return polys


def densify(polys, copies, normal_mm=2.0, side_mm=0.6, fly_mm=0.0, clump=0.0, trim=0.0):
    """Copies of every strand for density and volume: lifted off the card (mostly outward, so the hair gets body) and
    moved sideways; fly_mm > 0 lets the copies' tips drift away (stray hairs), growing with the square of the length.
    clump (0..1): the copies converge on their parent toward the tip, so the hair forms defined clumps with tapered ends
    instead of parallel tubes; trim (0..1): copies lose up to that share of their tip (uneven lengths)."""
    out = list(polys)
    for p in polys:
        t = np.gradient(p["pos"], axis=0)
        t /= np.maximum(np.linalg.norm(t, axis=1, keepdims=True), 1e-9)
        side = np.cross(p["nrm"], t)
        u = p["t"][:, None] if "t" in p else np.linspace(0.0, 1.0, len(p["pos"]))[:, None]
        towards = 1.0 - clump * u ** 2
        for _ in range(copies):
            lift = (abs(rng.normal()) * 0.7 + rng.normal() * 0.3) * normal_mm * 1e-3
            off = (p["nrm"] * lift + side * (rng.normal() * side_mm * 1e-3)) * towards
            q = dict(p)
            q["pos"] = p["pos"] + off
            if fly_mm > 0 and rng.random() < 0.25:
                d = rng.normal(size=3)
                d -= t.mean(0) * (d @ t.mean(0))
                q["pos"] = q["pos"] + d / max(np.linalg.norm(d), 1e-9) * fly_mm * 1e-3 * u ** 2
            q["alpha"] = p["alpha"] * (0.7 + 0.3 * rng.random())
            if trim > 0:
                n = max(6, int(len(q["pos"]) * (1.0 - trim * rng.random())))
                for k in ("pos", "nrm", "uv", "alpha", "t"):
                    if k in q:
                        q[k] = q[k][:n]
            out.append(q)
    return out


# ---------------------------------------------------------------- rendering
def sample_polylines(polys, proj, ss, crop, max_step_px=1.0):
    """Dense samples along every strand (all strands at once): position, tangent, normal, uv, opacity, strand id,
    sub-pixel x / y in the crop at ss x ss, and the step length in metres (float32 arrays)."""
    x0, y0 = crop[0], crop[1]
    pos = np.concatenate([p["pos"] for p in polys])
    nrm = np.concatenate([p["nrm"] for p in polys])
    uv = np.concatenate([p["uv"] for p in polys])
    alp = np.concatenate([p["alpha"] for p in polys])
    tt = np.concatenate([p["t"] if "t" in p else np.linspace(0.0, 1.0, len(p["pos"])) for p in polys])
    lens = np.array([len(p["pos"]) for p in polys])
    sid_pt = np.repeat(np.arange(len(polys)), lens)
    last = np.cumsum(lens) - 1
    segs = np.setdiff1d(np.arange(len(pos) - 1), last[:-1])   # segment i joins point i and i + 1 of one strand
    segs = segs[segs != last[-1]]
    c = np.concatenate([pos, np.ones((len(pos), 1))], -1) @ proj.T
    px = np.stack([(c[:, 0] / c[:, 3] * 0.5 + 0.5) * W, (0.5 - c[:, 1] / c[:, 3] * 0.5) * H], -1)
    seglen = np.linalg.norm(px[segs + 1] - px[segs], axis=1) * ss
    n = np.maximum(np.ceil(seglen / max_step_px).astype(int), 1)
    idx = np.repeat(segs, n)
    f = np.arange(len(idx)) - np.repeat(np.cumsum(n) - n, n)
    f = (f / np.repeat(n, n))[:, None]
    lerp = lambda a: a[idx] * (1 - f) + a[idx + 1] * f  # noqa: E731
    tan = pos[idx + 1] - pos[idx]
    step = np.linalg.norm(tan, axis=1) / np.repeat(n, n)
    spx = lerp(px)
    return {
        "pos": lerp(pos).astype(np.float32),
        "tan": (tan / np.maximum(np.linalg.norm(tan, axis=1, keepdims=True), 1e-9)).astype(np.float32),
        "nrm": lerp(nrm).astype(np.float32),
        "uv": lerp(uv).astype(np.float32),
        "op": lerp(alp[:, None])[:, 0].astype(np.float32),
        "t": lerp(tt[:, None])[:, 0].astype(np.float32),
        "sid": sid_pt[idx].astype(np.float32),
        "sx": ((spx[:, 0] - x0) * ss).astype(np.float32),
        "sy": ((spx[:, 1] - y0) * ss).astype(np.float32),
        "step_m": np.minimum(step, 2e-3).astype(np.float32),
    }


def deep_opacity(S, L, res=768, slab_mm=1.5, slabs=24):
    """Light-space opacity in front of every sample (Yuksel & Keyser deep opacity maps, CPU). Returns the samples' values
    and a query for any other view-space points (the skin under the hair), 0 where no hair is between them and the sun."""
    lz = np.asarray(L, np.float64) / np.linalg.norm(L)
    ax = np.cross(lz, [0, 1, 0]) if abs(lz[1]) < 0.9 else np.cross(lz, [1, 0, 0])
    ax /= np.linalg.norm(ax)
    ay = np.cross(lz, ax)
    P = S["pos"].astype(np.float64)
    u, v, d = P @ ax, P @ ay, -(P @ lz)   # d grows away from the light
    u0, v0 = u.min(), v.min()
    scale = (res - 1) / max(u.max() - u0, v.max() - v0)
    iu, iv = ((u - u0) * scale).astype(int), ((v - v0) * scale).astype(int)
    cell = iv * res + iu
    first = np.full(res * res, np.inf)
    np.minimum.at(first, cell, d)
    slab = slab_mm * 1e-3
    k = np.clip(((d - first[cell]) / slab).astype(int), 0, slabs - 1)
    cell_m = 1.0 / scale
    contrib = S["op"] * S["step_m"] / cell_m   # strand crossings per cell
    acc = np.zeros(res * res * slabs)
    np.add.at(acc, cell * slabs + k, contrib)
    acc = acc.reshape(-1, slabs)
    cum = np.cumsum(acc, axis=1) - acc   # opacity strictly in front of each slab
    total = cum[:, -1] + acc[:, -1]

    def query(Q):
        Q = np.asarray(Q, np.float64)
        qu, qv, qd = Q @ ax, Q @ ay, -(Q @ lz)
        qi, qj = ((qu - u0) * scale).astype(int), ((qv - v0) * scale).astype(int)
        inside = (qi >= 0) & (qj >= 0) & (qi < res) & (qj < res)
        c = np.where(inside, qj * res + qi, 0)
        f = first[c]
        gap = np.where(np.isfinite(f), qd - f, -1.0)   # no hair in that cell: nothing in front
        kk = np.clip((gap / slab).astype(int), 0, slabs - 1)
        beyond = gap >= slabs * slab
        val = np.where(beyond, total[c], cum[c, kk] + 0.5 * acc[c, kk])
        return np.where(inside & np.isfinite(f) & (qd > f), val, 0.0)

    return cum[cell, k] + 0.5 * acc[cell, k], query


def shade(S, tex, frame_bald, cb, L, sun_rgb, k):
    L = np.asarray(L, np.float32) / np.linalg.norm(L)
    P, T, N = S["pos"], S["tan"], S["nrm"]
    V = -P / np.linalg.norm(P, axis=1, keepdims=True)
    H_ = (L + V) / np.linalg.norm(L + V, axis=1, keepdims=True)
    th, tw = tex["diffuse"].shape[:2]
    uvx, uvy = S["uv"][:, 0] * tw, S["uv"][:, 1] * th
    albedo = bilinear(tex["diffuse"][..., :3], uvx, uvy)
    shift = bilinear(tex["shift"][..., 0], uvx, uvy) * 2 - 1
    # the game's per-texel shine mask (srm.x, mean 0.12 on painted hair): used as relative variation only
    spec_mask = np.clip(bilinear(tex["srm"][..., 0], uvx, uvy) / 0.12, 0.0, 2.0)
    sid = S["sid"]
    rnd = (np.sin(sid * 12.9898) * 43758.5453) % 1.0   # per strand variation
    rnd2 = (np.sin(sid * 78.233) * 12543.123) % 1.0
    albedo = albedo * (0.85 + 0.3 * rnd[:, None])
    # roots a little darker (shaded inside the hair, newer growth), tips a little lighter (sun, wear)
    albedo = albedo * (k.root + (k.tip - k.root) * S["t"])[:, None]
    glint = (rnd2 - 0.5) * k.glint   # each strand's cuticle tilt differs a little: highlights break into glints

    def kk(Tt, n):
        th_ = np.sum(Tt * H_, 1)
        return np.clip((th_ + 1), 0, 1) ** 2 * (3 - 2 * np.clip(th_ + 1, 0, 1)) * np.sqrt(np.clip(1 - th_ * th_, 0, 1)) ** n

    def sh(off):
        t = T + (shift * 0.15 + glint + off)[:, None] * N
        return t / np.linalg.norm(t, axis=1, keepdims=True)
    tl = np.sum(T * L, 1)
    sin_tl = np.sqrt(np.clip(1 - tl * tl, 0, 1))
    nl = np.sum(N * L, 1)
    diffuse = sin_tl * np.clip(nl * 0.5 + 0.5, 0, 1)
    R = k.spec * kk(sh(-0.07), k.spec_exp)
    TRT = k.second * kk(sh(0.12), k.spec_exp / 4)[:, None] * albedo * (0.4 + 1.2 * rnd[:, None])
    back = np.clip(-np.sum(V * L, 1), 0, 1)
    TT = (back ** 6)[:, None] * np.sqrt(np.clip(albedo, 0, 1)) * 1.2
    shadow = np.exp(-k.shadow * S["opacity_in_front"])[:, None]
    # ambient: the frame's own ambient (sky + lamps, no sun) at the strand's pixel, dimmed by the hair over it
    fx = np.clip(S["px"].astype(int), 0, W - 1)
    fy = np.clip(S["py"].astype(int), 0, H - 1)
    amb = frame_bald["ambient_d"][fy, fx, :3]
    ao = ((1 - k.ao) + k.ao * np.exp(-0.25 * k.shadow * S["opacity_in_front"]))[:, None]
    # macro shadowing: the surface under the strand (scalp / face in the frame without hair) lit by the sun or not; the
    # lab sun has no shadow map, so its sun term there is the skin's own N.L (beard on the dark side of the face stays dark)
    sun_skin = (frame_bald["light_d"][fy, fx, :3] - amb) @ np.array([0.2126, 0.7152, 0.0722]) / float(
        sun_rgb @ np.array([0.2126, 0.7152, 0.0722]))
    gate_skin = np.clip(sun_skin * 2.5 + 0.1, 0.0, 1.0)
    # only where that surface is right under the strand (scalp, face); hair hanging free (behind the ear, over the collar)
    # has the jacket or the background behind it: there the strand's own card normal decides
    near = np.clip(1.0 - (S["zbg"] - P[:, 2]) / 0.015, 0.0, 1.0)
    gate = (near * gate_skin + (1 - near) * np.clip(nl * 0.5 + 0.5, 0.0, 1.0))[:, None]
    # light passing through the hair from behind (TT) is blocked by the head: strands lying on skin that faces away from
    # the sun get none, strands at the outline (normal across the light) and hair hanging free keep it
    tt_gate = ((1 - near) * np.clip(1.0 + nl * 1.5, 0.0, 1.0) + near * np.clip(1.0 + nl * 3.0, 0.0, 1.0))[:, None]
    # light scattered through many hairs (multiple scattering): keeps hair away from the sun from going black, hair-tinted;
    # it needs light to enter the hair first (front: the gate, behind: the outline)
    ms = (k.ms * albedo * sun_rgb * np.maximum(gate, 0.5 * tt_gate * back[:, None]) *
          np.exp(-0.15 * k.shadow * S["opacity_in_front"])[:, None])
    C = (albedo * (amb * ao + sun_rgb * diffuse[:, None] * shadow * gate) + ms +
         sun_rgb * shadow * gate * spec_mask[:, None] * (R[:, None] + TRT) + sun_rgb * TT * tt_gate * shadow ** 0.3)
    return C


def relight_skin(bald, cards, crop, query, cov, curves, k):
    """The skin under and next to the hair, which the frame without hair shows fully lit: the sun share is dimmed by the
    hair between it and the sun (the deep opacity map, queried at the skin's own 3D position), the ambient share by the
    hair close to it (blurred strand coverage, ~0.5 cm). Applied as a darkening ratio in screen colour, through the same
    light -> screen curve as the strands, so the rest of the frame stays exactly as the game drew it."""
    x0, y0, x1, y1 = crop
    d = bald["depth"][y0:y1, x0:x1].astype(np.float64)
    valid = d > 0
    z = view_z(np.where(valid, d, 1.0), cards["cb"])
    ys, xs = np.mgrid[y0:y1, x0:x1]
    nx, ny = (xs + 0.5) / W * 2 - 1, 1 - (ys + 0.5) / H * 2
    clip = np.stack([nx * z, ny * z, d * z, z], -1)
    vh = clip @ np.linalg.inv(cards["proj"]).T
    P = vh[..., :3] / vh[..., 3:4]
    dens = query(P.reshape(-1, 3)).reshape(d.shape)
    # light scatters through hair, so its shadow on skin is soft: no print of single strands (blurred ~3 mm)
    sh = blur(np.where(valid, np.exp(-k.skin * k.shadow * dens), 1.0), 2.0)[..., None]
    ao = (1.0 - k.skin_ao * np.clip(blur(cov, 1.5) * 1.5, 0.0, 1.0))[..., None]   # ~2.5 mm: under / right next to strands
    A = bald["albedo"][y0:y1, x0:x1, :3]
    Ld, Ls = bald["light_d"][y0:y1, x0:x1, :3], bald["light_s"][y0:y1, x0:x1, :3]
    amb = bald["ambient_d"][y0:y1, x0:x1, :3]
    sun = np.maximum(Ld - amb, 0.0)
    C0 = A * Ld + Ls
    C1 = A * (amb * ao + sun * sh) + Ls * sh
    T0 = apply_tone(C0.reshape(-1, 3), curves).reshape(C0.shape)
    T1 = apply_tone(C1.reshape(-1, 3), curves).reshape(C1.shape)
    w = np.array([0.2126, 0.7152, 0.0722])
    r = np.clip((T1 @ w + 1e-3) / (T0 @ w + 1e-3), 0.0, 1.0)[..., None]   # brightness only: no hue shift on the skin
    return bald["final"][y0:y1, x0:x1] * r


def tone_curve(frame_fox, crop):
    """Per channel monotone map light (albedo x diffuse light + specular light) -> final screen colour, from the frame."""
    x0, y0, x1, y1 = crop
    A = frame_fox["albedo"][y0:y1, x0:x1, :3]
    C = A * frame_fox["light_d"][y0:y1, x0:x1, :3] + frame_fox["light_s"][y0:y1, x0:x1, :3]
    F = frame_fox["final"][y0:y1, x0:x1]
    curves = []
    for ch in range(3):
        x = np.log(np.maximum(C[..., ch].reshape(-1), 1e-5))
        y = F[..., ch].reshape(-1)
        ok = np.isfinite(x)
        x, y = x[ok], y[ok]
        bins = np.linspace(np.percentile(x, 0.5), np.percentile(x, 99.9), 48)
        xc, yc = [], []
        for i in range(len(bins) - 1):
            m = (x >= bins[i]) & (x < bins[i + 1])
            if m.sum() > 30:
                xc.append(np.median(x[m]))
                yc.append(np.median(y[m]))
        curves.append((np.array(xc), np.maximum.accumulate(np.array(yc))))
    return curves


def apply_tone(C, curves):
    out = np.empty_like(C)
    for ch in range(3):
        xc, yc = curves[ch]
        out[:, ch] = np.interp(np.log(np.maximum(C[:, ch], 1e-5)), xc, yc)
    return out


def render_and_save(polys, cards, tex, fox, bald, a, t0):
    """Strands -> samples at ss x ss -> deep opacity -> depth test -> hair shading -> screen colour -> composite over the
    frame without hair (skin relit under the hair); saves the sheet, zoom and gap map; returns the composited crop."""
    ss, crop = a.ss, CROP
    S = sample_polylines(polys, cards["proj"], ss, crop)
    S["px"] = S["sx"] / ss + crop[0]
    S["py"] = S["sy"] / ss + crop[1]
    S["op"] = np.clip(S["op"] * a.opacity, 0, 1)
    print(f"{len(S['op'])} samples ({time.time() - t0:.0f} s)")
    L = LIGHTS[a.light]
    op_front, op_query = deep_opacity(S, L)
    S["opacity_in_front"] = op_front.astype(np.float32)
    # depth test against the frame without hair, then stochastic coverage, then nearest sample per sub-pixel
    zbg = view_z(bald["depth"], cards["cb"])
    fx = np.clip(S["px"].astype(int), 0, W - 1)
    fy = np.clip(S["py"].astype(int), 0, H - 1)
    S["zbg"] = zbg[fy, fx].astype(np.float32)
    vis = S["pos"][:, 2] < S["zbg"] + 0.004
    vis &= rng.random(len(vis)) < S["op"]
    cw, ch_ = (crop[2] - crop[0]) * ss, (crop[3] - crop[1]) * ss
    ix, iy = S["sx"].astype(int), S["sy"].astype(int)
    vis &= (ix >= 0) & (iy >= 0) & (ix < cw) & (iy < ch_)
    sel = np.nonzero(vis)[0]
    pix = iy[sel] * cw + ix[sel]
    o = np.lexsort((S["pos"][sel, 2], pix))
    sel, pix = sel[o], pix[o]
    first = np.concatenate([[True], np.diff(pix) != 0])
    sel, pix = sel[first], pix[first]
    Ssel = {k: v[sel] for k, v in S.items()}
    C = shade(Ssel, tex, bald, cards["cb"], L, SUN_RGB, a)
    curves = tone_curve(fox, crop)
    col = apply_tone(C, curves)
    buf = np.zeros((ch_ * cw, 3), np.float32)
    cov = np.zeros(ch_ * cw, np.float32)
    buf[pix] = col
    cov[pix] = 1.0
    buf = buf.reshape(ch_ // ss, ss, cw // ss, ss, 3).sum((1, 3))
    cov = cov.reshape(ch_ // ss, ss, cw // ss, ss).sum((1, 3))
    color = buf / np.maximum(cov[..., None], 1e-6)
    cov = cov / (ss * ss)
    x0, y0, x1, y1 = crop
    bg0 = bald["final"][y0:y1, x0:x1]
    bg = relight_skin(bald, cards, crop, op_query, cov, curves, a) if a.skin > 0 else bg0
    out = bg * (1 - cov[..., None]) + color * cov[..., None]
    print(f"rendered ({time.time() - t0:.0f} s)")
    game = fox["final"][y0:y1, x0:x1]
    # where the game draws hair (it differs from the frame without hair): brightness and coverage there
    mask = np.abs(game - bg0).max(-1) > 0.03
    # gap map (local debug): red = game hair the strands miss (coverage < 0.5), green = covered
    gap = np.zeros(mask.shape + (3,), np.uint8)
    gap[mask & (cov < 0.5)] = (255, 40, 40)
    gap[mask & (cov >= 0.5)] = (40, 200, 40)
    Image.fromarray(gap).save(ROOT / "captures" / "results" / "hair_lab" / f"strands_{a.light}{a.tag}_gaps.png")
    lum = lambda im: im @ np.array([0.2126, 0.7152, 0.0722])  # noqa: E731
    print(f"hair area {mask.sum()} px: luminance game {lum(game)[mask].mean():.3f} ours {lum(out)[mask].mean():.3f} "
          f"bald {lum(bg0)[mask].mean():.3f}; our strand coverage there {cov[mask].mean():.2f}")
    zx0, zy0, zx1, zy1 = 80, 10, 330, 200   # top of the head, inside the crop
    zoom = []
    for img, name in ((game, "game"), (out, "strands")):
        im = Image.fromarray((np.clip(img[zy0:zy1, zx0:zx1], 0, 1) * 255).astype(np.uint8))
        zoom.append(im.resize((im.width * 3, im.height * 3), Image.NEAREST))
    zs = Image.new("RGB", (zoom[0].width * 2 + 6, zoom[0].height), (150, 150, 150))
    zs.paste(zoom[0], (0, 0))
    zs.paste(zoom[1], (zoom[0].width + 6, 0))
    zs.save(ROOT / "captures" / "results" / "hair_lab" / f"strands_{a.light}{a.tag}_zoom.png")
    panels = []
    for img, name in ((game, "game: hair cards"), (out, "strand prototype"), (bg, "frame without hair")):
        im = Image.fromarray((np.clip(img, 0, 1) * 255).astype(np.uint8))
        c = Image.new("RGB", (im.width, im.height + 22), (255, 255, 255))
        c.paste(im, (0, 22))
        ImageDraw.Draw(c).text((4, 5), name, fill=(0, 0, 0))
        panels.append(c)
    sheet = Image.new("RGB", (sum(p.width for p in panels) + 12, panels[0].height), (150, 150, 150))
    x = 0
    for p in panels:
        sheet.paste(p, (x, 0))
        x += p.width + 6
    out_dir = ROOT / "captures" / "results" / "hair_lab"
    out_dir.mkdir(parents=True, exist_ok=True)
    path = out_dir / f"strands_{a.light}{a.tag}.png"
    sheet.save(path)
    print(path)
    return out


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--seeds", type=int, default=9000)
    ap.add_argument("--copies", type=int, default=2)
    ap.add_argument("--ss", type=int, default=4)
    ap.add_argument("--light", default="side")
    ap.add_argument("--opacity", type=float, default=0.55, help="strand opacity scale (per sample)")
    ap.add_argument("--shadow", type=float, default=0.3, help="self-shadow strength per strand crossing")
    ap.add_argument("--ao", type=float, default=0.3, help="how much the hair above dims the ambient (0..1)")
    ap.add_argument("--spec", type=float, default=0.2, help="primary (white) highlight strength")
    ap.add_argument("--spec-exp", type=float, default=60.0, help="primary highlight sharpness")
    ap.add_argument("--second", type=float, default=0.6, help="secondary (hair-coloured) highlight strength")
    ap.add_argument("--ms", type=float, default=0.25, help="light scattered through many hairs (keeps the far side lit)")
    ap.add_argument("--volume", type=float, default=2.0, help="mm the copies lift off the cards")
    ap.add_argument("--fly", type=float, default=0.0, help="mm stray hairs drift at the tips (0 = none)")
    ap.add_argument("--even", type=int, default=1, help="1 = evenly spaced strands in rounds (no pile-ups)")
    ap.add_argument("--rounds", type=int, default=6, help="seeding rounds for --even")
    ap.add_argument("--thin", type=float, default=1.0, help="texture px: traced strands overlapping a kept one within this are dropped (0 = off)")
    ap.add_argument("--export", default="", help="write the strands for tests/emu/hair_strand_bench.cpp (local file)")
    ap.add_argument("--clump", type=float, default=0.0, help="0..1: copies converge on their strand toward the tip")
    ap.add_argument("--trim", type=float, default=0.0, help="0..1: copies lose up to this share of their tip")
    ap.add_argument("--root", type=float, default=1.0, help="albedo scale at the root")
    ap.add_argument("--tip", type=float, default=1.0, help="albedo scale at the tip")
    ap.add_argument("--glint", type=float, default=0.0, help="per-strand highlight tilt spread (0 = none)")
    ap.add_argument("--skin", type=float, default=0.0, help="hair shadow on the skin (x the self-shadow strength; 0 = off)")
    ap.add_argument("--skin-ao", type=float, default=0.5, help="how much the hair darkens the skin next to and under it")
    ap.add_argument("--tag", default="", help="suffix of the output images")
    ap.add_argument("--dedupe", type=float, default=1.5, help="mm: twins of one painted strand closer than this are merged (0 = off)")
    a = ap.parse_args()
    t0 = time.time()
    cards = load_cards(CAPTURE)
    tex = load_hair_textures(CAPTURE)
    sfx = "" if a.light == "side" else "_" + a.light   # exports made under that light (tools/rdc_export_hair.py)
    fox = load_frame(CAPTURE, "fox" + sfx)
    bald = load_frame(CAPTURE, "bald" + sfx)
    alpha = tex["diffuse"][..., 3]
    dx, dy, coh = orientation_field(alpha)
    if a.even:
        strands = trace_even(alpha, dx, dy, rounds=a.rounds, per_round=a.seeds // max(a.rounds, 1),
                             sep_px=a.thin)
    else:
        strands = trace_strands(alpha, dx, dy, a.seeds)
    print(f"traced {len(strands)} texture strands ({time.time() - t0:.0f} s)")
    if a.thin > 0 and not a.even:
        strands = thin_texture_strands(strands, alpha.shape, a.thin)
        print(f"{len(strands)} after merging converged copies")
    polys = lift_to_cards(strands, cards, alpha.shape[1], alpha.shape[0])
    print(f"lifted to {len(polys)} 3D strands on the cards ({time.time() - t0:.0f} s)")
    if a.dedupe > 0:
        polys = dedupe(polys, a.dedupe)
        print(f"{len(polys)} after removing stacked-card twins")
    polys = orient_roots(polys, cards["view"].mean(0))
    polys = densify(polys, a.copies, normal_mm=a.volume, fly_mm=a.fly, clump=a.clump, trim=a.trim)
    if a.export:
        # for tests/emu/hair_strand_bench.cpp: header (strands, points), per strand the first point index, then per point
        # view-space position (3 float), normal (3), uv (2), opacity (1); and the camera projection rows (16 floats)
        lens = np.array([len(p["pos"]) for p in polys], np.int32)
        pts = np.concatenate([np.concatenate([p["pos"], p["nrm"], p["uv"], p["alpha"][:, None]], 1) for p in polys])
        with open(a.export, "wb") as f:
            np.array([len(polys), len(pts)], np.int32).tofile(f)
            (np.cumsum(lens) - lens).astype(np.int32).tofile(f)
            pts.astype(np.float32).tofile(f)
            cards["proj"].astype(np.float32).tofile(f)
        print(f"exported {len(polys)} strands, {len(pts)} points to {a.export}")
    print(f"{len(polys)} strands after densify")
    render_and_save(polys, cards, tex, fox, bald, a, t0)
    return 0


if __name__ == "__main__":
    sys.exit(main())
