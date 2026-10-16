"""Procedural groom (UE5-groom style) for the strand lab: long hair strands grown from the scalp, not copied from the cards.

The game's hair cards are used only as a guide: they give the hair's volume and its flow (the painted strand directions
lifted to 3D through each card's UV frame, oriented root -> tip by the card's binormal, which points down the strand in
this asset). Then, like a groom tool:
  1. a 3D flow field on a 1.5 mm grid over the cards, dilated into the hair volume around them (a few mm)
  2. roots spread over the skin under the hair (the frame without hair, at the pixels where the game draws hair)
  3. every strand grows from its root, 1 mm per step, along the flow (with some inertia), staying inside the volume and
     outside the head (the frame's depth), up to a random length
  4. clumps: a few strands are clump guides, the others are pulled toward their nearest guide more toward the tip
  5. rendered with exactly the strand lab's renderer (tests/hair_strands.py render_and_save)
Usage: python tests/hair_groom.py [--strands 30000] [--light side] [--tag _groom] (+ any hair_strands.py look option)
"""

from __future__ import annotations

import argparse
import sys
import time
from pathlib import Path

import numpy as np

sys.path.insert(0, str(Path(__file__).resolve().parent))
import hair_strands as hs  # noqa: E402
from hair_strands_data import H, W, load_cards, load_frame, load_hair_textures, view_z  # noqa: E402

rng = np.random.default_rng(11)
CELL = 0.0015   # flow grid cell (m)
TOUSLE = 0.12   # scalp strands' slow random wander (0 = combed flat)


def card_flow_samples(cards, tex, n=500000, alpha_min=0.3):
    """Points on the cards where hair is painted, with the painted strand direction in 3D (root -> tip)."""
    tris, P, UV = cards["tris"], cards["view"], cards["uv"]
    alpha = tex["diffuse"][..., 3]
    th, tw = alpha.shape
    dxf, dyf, _ = hs.orientation_field(alpha)
    p0, p1, p2 = P[tris[:, 0]], P[tris[:, 1]], P[tris[:, 2]]
    area = 0.5 * np.linalg.norm(np.cross(p1 - p0, p2 - p0), axis=1)
    # dP/d(uv) per triangle: [p1 - p0, p2 - p0] = J [uv1 - uv0, uv2 - uv0]
    E = np.stack([p1 - p0, p2 - p0], -1)                                       # (t, 3, 2)
    D = np.stack([UV[tris[:, 1]] - UV[tris[:, 0]], UV[tris[:, 2]] - UV[tris[:, 0]]], -1)   # (t, 2, 2)
    det = D[:, 0, 0] * D[:, 1, 1] - D[:, 0, 1] * D[:, 1, 0]
    ok_t = np.abs(det) > 1e-9
    Dinv = np.zeros_like(D)
    Dinv[ok_t] = np.linalg.inv(D[ok_t])
    J = E @ Dinv                                                               # (t, 3, 2)
    w = np.where(ok_t, area, 0.0)
    t = np.repeat(np.arange(len(tris)), rng.multinomial(n, w / w.sum()))
    r1, r2 = rng.random(len(t)), rng.random(len(t))
    s = np.sqrt(r1)
    bc = np.stack([1 - s, s * (1 - r2), s * r2], 1)
    tv = tris[t]
    pos = (P[tv] * bc[:, :, None]).sum(1)
    uv = (UV[tv] * bc[:, :, None]).sum(1)
    bn = (cards["bin"][tv] * bc[:, :, None]).sum(1)
    nrm = (cards["nrm"][tv] * bc[:, :, None]).sum(1)
    nrm /= np.linalg.norm(nrm, axis=1, keepdims=True)
    a = hs.bilinear(alpha, uv[:, 0] * tw, uv[:, 1] * th)
    ddx = hs.bilinear(dxf, uv[:, 0] * tw, uv[:, 1] * th) / tw
    ddy = hs.bilinear(dyf, uv[:, 0] * tw, uv[:, 1] * th) / th
    d3 = (J[t] @ np.stack([ddx, ddy], -1)[:, :, None])[:, :, 0]
    d3 /= np.maximum(np.linalg.norm(d3, axis=1, keepdims=True), 1e-12)
    d3 *= np.sign(np.sum(d3 * bn, 1) + 1e-9)[:, None]   # root -> tip: along the card's binormal
    keep = a > alpha_min
    return pos[keep], d3[keep], nrm[keep], uv[keep]


class FlowField:
    """Sparse 1.5 mm grid: summed flow of the card samples, then dilated layer by layer into the hair volume (each new
    cell takes the mean flow of its occupied neighbours). level = 0 on the cards .. dilate at the volume's edge."""

    def __init__(self, pos, d3, uv, dilate=4):
        self.o = pos.min(0) - (dilate + 3) * CELL
        ijk = np.floor((pos - self.o) / CELL).astype(np.int64)
        self.dim = ijk.max(0) + dilate + 4
        key = self.key(ijk)
        uk, inv = np.unique(key, return_inverse=True)
        D = np.zeros((len(uk), 3))
        np.add.at(D, inv, d3)
        U = np.zeros((len(uk), 2))
        U[inv] = uv   # one representative texture position per cell (for the hair colour)
        keys, dirs, uvs, lev = [uk], [D], [U], [np.zeros(len(uk), int)]
        cur_k, cur_d, cur_u = uk, D, U
        offs = np.array([(1, 0, 0), (-1, 0, 0), (0, 1, 0), (0, -1, 0), (0, 0, 1), (0, 0, -1)])
        known = uk
        for r in range(1, dilate + 1):
            ci = self.unkey(cur_k)
            nk = np.concatenate([self.key(ci + o) for o in offs])
            nd = np.concatenate([cur_d] * 6)
            nu = np.concatenate([cur_u] * 6)
            uk2, inv2 = np.unique(nk, return_inverse=True)
            D2 = np.zeros((len(uk2), 3))
            np.add.at(D2, inv2, nd)
            U2 = np.zeros((len(uk2), 2))
            U2[inv2] = nu
            new = ~np.isin(uk2, known)
            cur_k, cur_d, cur_u = uk2[new], D2[new], U2[new]
            known = np.union1d(known, cur_k)
            keys.append(cur_k), dirs.append(cur_d), uvs.append(cur_u), lev.append(np.full(len(cur_k), r))
        k = np.concatenate(keys)
        o = np.argsort(k)
        self.keys = k[o]
        d = np.concatenate(dirs)[o]
        self.dir = d / np.maximum(np.linalg.norm(d, axis=1, keepdims=True), 1e-12)
        self.strength = np.linalg.norm(d, axis=1)
        self.uv = np.concatenate(uvs)[o]
        self.level = np.concatenate(lev)[o]
        self.dilate = dilate

    def key(self, ijk):
        return (ijk[:, 0] * self.dim[1] + ijk[:, 1]) * self.dim[2] + ijk[:, 2]

    def unkey(self, k):
        return np.stack([k // (self.dim[1] * self.dim[2]), (k // self.dim[2]) % self.dim[1], k % self.dim[2]], 1)

    def query(self, pos):
        ijk = np.floor((pos - self.o) / CELL).astype(np.int64)
        inb = np.all((ijk >= 0) & (ijk < self.dim), 1)
        k = self.key(np.clip(ijk, 0, self.dim - 1))
        i = np.clip(np.searchsorted(self.keys, k), 0, len(self.keys) - 1)
        found = inb & (self.keys[i] == k)
        return found, self.dir[i], self.level[i], self.uv[i]


def painted_lengths(cards, tex, field):
    """Hair length per place, from the game's own painting: the painted strands traced and lifted onto the cards (the
    strand lab's steps 1-2) give a 3D length; each 1.5 mm cell they pass keeps the mean. Short on the beard, long on top."""
    alpha = tex["diffuse"][..., 3]
    dx, dy, _ = hs.orientation_field(alpha)
    tstr = hs.trace_even(alpha, dx, dy, rounds=6, per_round=4000, sep_px=0)
    polys = hs.dedupe(hs.lift_to_cards(tstr, cards, alpha.shape[1], alpha.shape[0]), 1.5)
    pts = np.concatenate([p["pos"] for p in polys])
    lens = np.concatenate([np.full(len(p["pos"]), np.linalg.norm(np.diff(p["pos"], axis=0), axis=1).sum()) for p in polys])
    ijk = np.floor((pts - field.o) / CELL).astype(np.int64)
    ok = np.all((ijk >= 0) & (ijk < field.dim), 1)
    k = field.key(ijk[ok])
    uk, inv = np.unique(k, return_inverse=True)
    s = np.zeros(len(uk))
    np.add.at(s, inv, lens[ok])
    return uk, s / np.bincount(inv), np.median(lens)


def length_at(field, lk, lv, default, pos):
    """Mean painted length in the 3 x 3 x 3 cells round each position (default where no painted strand passes)."""
    acc, cnt = np.zeros(len(pos)), np.zeros(len(pos))
    base = np.floor((pos - field.o) / CELL).astype(np.int64)
    for ox in (-1, 0, 1):
        for oy in (-1, 0, 1):
            for oz in (-1, 0, 1):
                k = field.key(np.clip(base + (ox, oy, oz), 0, field.dim - 1))
                i = np.clip(np.searchsorted(lk, k), 0, len(lk) - 1)
                hit = lk[i] == k
                acc += np.where(hit, lv[i], 0.0)
                cnt += hit
    return np.where(cnt > 0, acc / np.maximum(cnt, 1), default)


def frame_points(bald, cards, x0, y0, x1, y1):
    """View-space positions and normals of the frame without hair (the skin, the scalp)."""
    d = bald["depth"][y0:y1, x0:x1].astype(np.float64)
    valid = d > 0
    z = view_z(np.where(valid, d, 1.0), cards["cb"])
    ys, xs = np.mgrid[y0:y1, x0:x1]
    nx, ny = (xs + 0.5) / W * 2 - 1, 1 - (ys + 0.5) / H * 2
    vh = np.stack([nx * z, ny * z, d * z, z], -1) @ np.linalg.inv(cards["proj"]).T
    P = vh[..., :3] / vh[..., 3:4]
    gx = np.gradient(P, axis=1)
    gy = np.gradient(P, axis=0)
    N = np.cross(gx, gy)
    N /= np.maximum(np.linalg.norm(N, axis=-1, keepdims=True), 1e-12)
    N *= -np.sign(np.sum(N * P, -1, keepdims=True))   # facing the camera
    return P, N, valid


def classify_roots(roots, cards):
    """Hair type per root, from where it sits on Snake's head IN THIS FRAME (materials-frame2406, pixel coordinates read
    off the image: eyes at y ~ 250, the ear's front edge at x ~ 1500). 0 = scalp, 1 = beard / moustache, 2 = sideburn.
    The game version needs a per-asset region map of the hair texture instead (drawn once, our own data)."""
    c = np.concatenate([roots, np.ones((len(roots), 1))], 1) @ cards["proj"].T
    px = (c[:, 0] / c[:, 3] * 0.5 + 0.5) * W
    py = (0.5 - c[:, 1] / c[:, 3] * 0.5) * H
    cls = np.zeros(len(roots), int)
    face = (py > 250) & (px < 1500)
    side = (py > 175) & (py <= 250) & (px > 1430) & (px < 1500)
    cls[face] = 1
    cls[side] = 2
    return cls


def grow(field, roots, rnrm, bald_z, cards, limit, cls=None, n_steps=200, step=0.001, inertia=0.65, flyaway=0.0):
    """Grow all strands at once along the flow, each to its own length limit (m); inside the hair volume, outside the
    head; returns (root index, points) per strand and the roots' texture positions. Beard roots (cls 1) start more
    off the skin, follow the flow less and curl a little (stiff short hair); scalp roots comb along the flow."""
    n = len(roots)
    cls = np.zeros(n, int) if cls is None else cls
    beard = cls == 1
    found, f, lev, uv = field.query(roots)
    pos = roots + rnrm * 0.0005
    stand = np.where(beard, 0.9, 0.45)[:, None]
    d = f * np.where(beard, 0.5, 0.75)[:, None] + rnrm * stand
    d /= np.linalg.norm(d, axis=1, keepdims=True)
    inert = np.where(beard, 0.85, inertia)[:, None]
    curl = np.where(beard, 0.25, 0.0)[:, None]
    length = np.zeros(n)
    # scalp strands wander a little (slowly changing random push): tousled instead of combed flat
    wander = rng.normal(size=(n, 3))
    wander /= np.linalg.norm(wander, axis=1, keepdims=True)
    tousle = np.where(beard, 0.0, TOUSLE)[:, None]
    # stray hairs: a few scalp strands may leave the hair's outline (they still stop at their length), stiffer and
    # wandering more, so the top edge is uneven instead of a smooth outline
    fly = (~beard) & (rng.random(n) < flyaway)
    tousle = np.where(fly[:, None], TOUSLE * 2.5, tousle)
    inert = np.where(fly[:, None], 0.85, inert)
    outside = np.zeros(n)   # mm a stray hair has gone past the outline
    alive = found.copy()
    pts = [pos.copy()]
    for _ in range(n_steps):
        fo, f, lev, _ = field.query(pos)
        f *= np.sign(np.sum(f * d, 1) + 1e-9)[:, None]   # the field is root -> tip, but keep going the way we go
        wander = wander * 0.92 + rng.normal(size=(n, 3)) * 0.08
        wander /= np.linalg.norm(wander, axis=1, keepdims=True)
        nd = d * inert + f * (1 - inert) * fo[:, None] + curl * rng.normal(size=(n, 3)) * 0.35 + tousle * wander
        nd /= np.maximum(np.linalg.norm(nd, axis=1, keepdims=True), 1e-12)
        newp = pos + nd * step
        # outside the head: a point that would sit behind the visible skin (within 3 cm of it) is put back on it
        c = np.concatenate([newp, np.ones((n, 1))], 1) @ cards["proj"].T
        px = np.clip(((c[:, 0] / c[:, 3]) * 0.5 + 0.5) * W, 0, W - 1).astype(int)
        py = np.clip((0.5 - (c[:, 1] / c[:, 3]) * 0.5) * H, 0, H - 1).astype(int)
        zb = bald_z[py, px]
        inside = (newp[:, 2] > zb + 0.0008) & (newp[:, 2] < zb + 0.03)
        newp[inside, 2] = zb[inside] + 0.0005
        fo2, _, lev2, _ = field.query(newp)
        outside = np.where(fo2, 0.0, outside + step * 1000)
        alive &= (fo2 | (fly & (outside <= 4.0))) & (length < limit)   # strays: at most 4 mm past the outline
        pos = np.where(alive[:, None], newp, pos)
        d = np.where(alive[:, None], nd, d)
        length += step * alive
        pts.append(np.where(alive[:, None], pos, np.nan))
        if not alive.any():
            break
    pts = np.stack(pts, 1)
    out = []
    for i in range(n):
        q = pts[i][~np.isnan(pts[i][:, 0])]
        if len(q) >= 8:
            out.append((i, q))
    return out, uv


def clump(strands, frac=0.04, amount=0.6):
    """Clump guides (a few strands); the rest are pulled toward their nearest guide, more toward the tip."""
    roots = np.array([q[0] for _, q in strands])
    gi = rng.choice(len(strands), size=max(1, int(len(strands) * frac)), replace=False)
    groots = roots[gi]
    out = []
    for k in range(0, len(strands), 4000):
        d2 = ((roots[k:k + 4000, None, :] - groots[None, :, :]) ** 2).sum(-1)
        near = gi[np.argmin(d2, 1)]
        for j, g in zip(range(k, min(k + 4000, len(strands))), near):
            i, q = strands[j]
            gq = strands[g][1]
            m = min(len(q), len(gq))
            t = np.linspace(0, 1, len(q))[:, None]
            pull = np.zeros_like(q)
            pull[:m] = (gq[:m] - gq[0]) - (q[:m] - q[0])   # follow the guide's shape, from this strand's own root
            out.append((i, q + amount * t ** 1.5 * pull))
    return out


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--strands", type=int, default=30000)
    ap.add_argument("--dilate", type=int, default=4, help="cells (1.5 mm) the hair volume reaches beyond the cards")
    ap.add_argument("--inertia", type=float, default=0.65)
    ap.add_argument("--clump-frac", type=float, default=0.04)
    ap.add_argument("--clump-amount", type=float, default=0.6)
    ap.add_argument("--min-len", type=float, default=0.003, help="m")
    ap.add_argument("--max-len", type=float, default=0.15, help="m")
    ap.add_argument("--len-scale", type=float, default=2.5, help="scalp hair: x the painted length")
    ap.add_argument("--beard-len", type=float, nargs=2, default=(0.006, 0.014), help="m, beard hair length range")
    ap.add_argument("--beard-density", type=float, default=0.5, help="share of beard roots kept")
    ap.add_argument("--beard-opacity", type=float, default=0.6, help="beard strands opacity x")
    ap.add_argument("--tousle", type=float, default=0.12, help="scalp strands wander (0 = combed flat)")
    ap.add_argument("--flyaway", type=float, default=0.0, help="share of scalp strands allowed past the outline")
    # the renderer's options (tests/hair_strands.py)
    for name, val in (("--ss", 4), ("--opacity", 0.5), ("--shadow", 0.3), ("--ao", 0.3), ("--spec", 0.2), ("--spec-exp", 60.0),
                      ("--second", 0.6), ("--ms", 0.15), ("--root", 0.8), ("--tip", 1.12), ("--glint", 0.04), ("--skin", 0.6),
                      ("--skin-ao", 0.35)):
        ap.add_argument(name, type=type(val), default=val)
    ap.add_argument("--light", default="side")
    ap.add_argument("--tag", default="_groom")
    a = ap.parse_args()
    global TOUSLE
    TOUSLE = a.tousle
    t0 = time.time()
    cards = hs.load_cards(hs.CAPTURE) if hasattr(hs, "load_cards") else load_cards()
    tex = load_hair_textures()
    sfx = "" if a.light == "side" else "_" + a.light
    fox = load_frame(hs.CAPTURE, "fox" + sfx)
    bald = load_frame(hs.CAPTURE, "bald" + sfx)
    pos, d3, nrm, uv = card_flow_samples(cards, tex)
    field = FlowField(pos, d3, uv, a.dilate)
    print(f"flow field: {len(pos)} card samples, {len(field.keys)} cells ({time.time() - t0:.0f} s)")
    # roots: skin under the game's hair (where the game draws hair and the skin is inside the hair volume)
    x0, y0, x1, y1 = hs.CROP
    P, N, valid = frame_points(bald, cards, x0, y0, x1, y1)
    hair = np.abs(fox["final"][y0:y1, x0:x1] - bald["final"][y0:y1, x0:x1]).max(-1) > 0.03
    cand = valid & hair
    fo, _, lev, _ = field.query(P[cand])
    cp, cn = P[cand][fo], N[cand][fo]
    pick = rng.choice(len(cp), size=min(a.strands, len(cp) * 4), replace=True)
    jit = (rng.random((len(pick), 3)) - 0.5) * 0.0012   # roots spread within a pixel's footprint
    roots, rn = cp[pick] + jit, cn[pick]
    bald_z = view_z(np.where(bald["depth"] > 0, bald["depth"], 1e-6), cards["cb"])
    lk, lv, lmed = painted_lengths(cards, tex, field)
    cls = classify_roots(roots, cards)
    keep = (cls != 1) | (rng.random(len(roots)) < a.beard_density)
    roots, rn, cls = roots[keep], rn[keep], cls[keep]
    painted = length_at(field, lk, lv, lmed, roots) * rng.uniform(0.7, 1.25, len(roots))
    # scalp: the painted length under-reads (cards cut strands short), so it is scaled up; beard: short, stiff; sideburn: between
    want = np.where(cls == 0, np.clip(painted * a.len_scale, 0.03, a.max_len),
                    np.where(cls == 1, rng.uniform(a.beard_len[0], a.beard_len[1], len(roots)),
                             rng.uniform(a.beard_len[0], a.beard_len[1] * 1.3, len(roots))))
    print(f"roots: {np.sum(cls == 0)} scalp, {np.sum(cls == 1)} beard, {np.sum(cls == 2)} sideburn")
    print(f"painted hair length at the roots: median {np.median(want) * 1000:.0f} mm, 10-90 % "
          f"{np.percentile(want, 10) * 1000:.0f}-{np.percentile(want, 90) * 1000:.0f} mm")
    strands, ruv = grow(field, roots, rn, bald_z, cards, want, cls=cls, inertia=a.inertia, flyaway=a.flyaway)
    print(f"grew {len(strands)} strands, mean {np.mean([len(q) for _, q in strands]):.0f} mm ({time.time() - t0:.0f} s)")
    strands = clump(strands, a.clump_frac, a.clump_amount)
    centre = cards["view"].mean(0)
    polys = []
    for i, q in strands:
        short = cls[i] != 0
        t = np.linspace(0.6 if short else 0.0, 1.0, len(q))   # short hair: no darker root (it would cover it all)
        out_n = q - centre
        out_n = 0.5 * out_n / np.linalg.norm(out_n, axis=1, keepdims=True) + 0.5 * rn[i]
        out_n /= np.linalg.norm(out_n, axis=1, keepdims=True)
        alpha = np.clip(1.0 - np.maximum(t - 0.6, 0) / 0.4 * 0.8, 0.2, 1.0)   # thinner toward the tip
        alpha = alpha * (a.beard_opacity if short else 1.0)
        polys.append({"pos": q, "nrm": out_n, "uv": np.repeat(ruv[i][None], len(q), 0), "alpha": alpha, "t": t})
    hs.render_and_save(polys, cards, tex, fox, bald, a, t0)
    return 0


if __name__ == "__main__":
    sys.exit(main())
