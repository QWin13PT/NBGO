"""Numpy reference for river v3 swirling flow (ADR-0037 amendment 27), mirroring src/shaders/custom/river_swirl_cs.hlsl.

The steady solver (river_sim_cs.hlsl) projects Fox's authored flow around the banks and rocks once and lets it settle: the
current it gives never changes, so nothing swirls. FluidNinja-style 2D grid fluids carry the velocity along with itself
every frame. The swirl layer does that for a perturbation u' of the steady current U (staggered grid, same 256 x 256 x
0.5 m window), with vortex shedding at rocks, and writes U + u' back. u' = 0 gives exactly the steady current.

How the design was reached (prototype runs on the synthetic channel below, 2026-10-18):
  - cell-centred velocities: checkerboard noise -> staggered (MAC) faces
  - carrying the full current: U is not a solution of the full equations (bank taper, wake), so it was pushed around for
    ever (4 m/s spikes) -> carry U + u' and take off what U alone would do
  - no-slip walls: a one-cell shear layer at every bank -> slip walls (closed faces take their open neighbours' value)
  - the steady current's bank taper is a one-cell step -> the swirl feeds on U smoothed over 3 x 3 cells
  - confinement of the total spin: a steady push along every bank -> confinement of u' only
  - at 0.5 m cells the grid is very viscous (Reynolds number ~6, shedding needs ~50): rocks do not shed by themselves, and
    more confinement only gives cell-sized noise -> explicit vortex shedding at rocks (alternating sides, Strouhal 0.2)

Synthetic scene: a curved 12 m channel across the whole window, two boulders (KIND_OBSTACLE) and a groyne (bank).
  python -I tests/river_swirl_ref.py run [--seconds 25] [--out DIR]   # PNGs + statistics
  python -I tests/river_swirl_ref.py prepare DIR                      # inputs for tests/river_swirl_test.cpp
  python -I tests/river_swirl_ref.py check DIR [--frames 60]          # compare the GPU dump with this reference
"""

from __future__ import annotations

import argparse
import os
import sys

import numpy as np

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
G = 9.81
RN = 256
KIND_NONE, KIND_WATER, KIND_BANK, KIND_OBSTACLE = 0.0, 1.0, 2.0, 3.0

# river constants (cRiverSim, river_constants.hlsli) the passes read
RIVER = dict(cell=0.5, gravity=G, min_depth=0.08, omega=1.6, kappa=0.004, bern_scale=4.0, speed_cap=4.0)
# swirl constants (cRiverSwirl): the plugin's defaults
SWIRL = dict(shed=1.0, tau=20.0, eps=0.3, visc=0.005, frac=0.6, dip=1.0, strouhal=0.2, blob=2.0, iters=8)


# --------------------------------------------------------------------------------------------- scene
def make_scene(cell=0.5):
    """Window arrays [z, x] (256 x 256, lo = (0, 0)): H (depth, 0 = not water), kind, u0 (authored flow)."""
    n = RN
    x = (np.arange(n) + 0.5) * cell
    X, Z = np.meshgrid(x, x)
    zc, half = 64.0, 6.0
    bank = zc + 1.5 * np.sin(X / 30.0)
    r = np.abs(Z - bank) / half
    H = np.where(r < 1.0, 0.12 + 0.23 * (1.0 - r ** 2), 0.0)
    kind = np.where(H > 0, KIND_WATER, np.where(r < 1.6, KIND_BANK, KIND_NONE))
    for (bx, bz, rad) in ((30.0, zc + 0.8, 0.8), (55.0, zc - 1.2, 1.3)):
        rock = (X - bx) ** 2 + (Z - (bz + 1.5 * np.sin(bx / 30.0))) ** 2 < rad ** 2
        kind = np.where(rock & (H > 0), KIND_OBSTACLE, kind)
        H = np.where(rock, 0.0, H)
    groyne = (np.abs(X - 75.0) < 0.75) & (Z - bank < -1.5) & (H > 0)
    kind = np.where(groyne, KIND_BANK, kind)
    H = np.where(groyne, 0.0, H)
    u0 = np.zeros(H.shape + (2,))
    u0[..., 0] = np.where(H > 0, 1.2, 0.0)
    return H, kind, u0


def nb(a, dz, dx, fill=0.0):
    """a at (z + dz, x + dx); outside the window -> fill."""
    out = np.full_like(a, fill)
    zs = slice(max(dz, 0), a.shape[0] + min(dz, 0))
    zd = slice(max(-dz, 0), a.shape[0] + min(-dz, 0))
    xs = slice(max(dx, 0), a.shape[1] + min(dx, 0))
    xd = slice(max(-dx, 0), a.shape[1] + min(-dx, 0))
    out[zd, xd] = a[zs, xs]
    return out


def smoothstep(a, b, x):
    t = np.clip((x - a) / (b - a), 0.0, 1.0)
    return t * t * (3 - 2 * t)


DIRS = ((0, -1), (0, 1), (-1, 0), (1, 0))   # (dz, dx): L R B T


def steady(H, kind, u0, cell, iters=3000, wake_strength=0.8, min_depth=0.08):
    """The steady current, like vel_main (collocated discharge projection, window ends open, bank taper, wake)."""
    fl = H > 0
    opens = []
    for (dz, dx) in DIRS:
        inside = nb(np.ones_like(H), dz, dx, 0.0) > 0
        nfl = nb(fl.astype(float), dz, dx, 0.0) > 0
        opens.append(fl & (nfl | (~inside & (dx != 0))))
    q = H[..., None] * u0
    f = []
    for k, (dz, dx) in enumerate(DIRS):
        comp = 0 if dx != 0 else 1
        qn = nb(q[..., comp], dz, dx, np.nan)
        qf = np.where(np.isnan(qn), q[..., comp], 0.5 * (q[..., comp] + np.nan_to_num(qn)))
        f.append(np.where(opens[k], qf, 0.0))
    rhs = (f[1] - f[0] + f[3] - f[2]) * cell
    nbc = sum(o.astype(float) for o in opens)
    zz, xx = np.indices(H.shape)
    red = ((zz + xx) & 1) == 0
    p = np.zeros_like(H)
    for _ in range(iters):
        for col in (red, ~red):
            s = sum(np.where(opens[k], nb(p, dz, dx, 0.0), 0.0) for k, (dz, dx) in enumerate(DIRS))
            pn = (s - rhs) / (nbc + 0.004)
            p = np.where(col & (nbc > 0.5), p + 1.6 * (pn - p), p)
    qf = []
    for k, (dz, dx) in enumerate(DIRS):
        pn = nb(p, dz, dx, 0.0)
        g = (pn - p) / cell if (k & 1) else (p - pn) / cell
        qf.append(np.where(opens[k], f[k] - g, 0.0))
    u = np.stack([0.5 * (qf[0] + qf[1]), 0.5 * (qf[2] + qf[3])], -1) / np.maximum(H, min_depth)[..., None]
    cnt = sum(nb(fl.astype(float), dz, dx, 1.0) for dz in range(-2, 3) for dx in range(-2, 3))
    u *= (smoothstep(0.30, 0.75, cnt / 25.0) * smoothstep(0.03, 0.15, H))[..., None]
    wake = np.zeros_like(H)
    obs = (kind == KIND_OBSTACLE).astype(float)
    for m in range(1, 9):
        wake = np.maximum(wake, np.where(nb(obs, 0, -m, 0) > 0, np.exp(-0.25 * m), 0.0))
    u *= (1.0 - wake_strength * wake * fl)[..., None]
    u = u * fl[..., None]
    return u.astype(np.float16).astype(np.float64)   # the flow texture is RGBA16F


# --------------------------------------------------------------------------------------------- the swirl passes
def hash01(x, z):
    """SwirlHash in river_swirl_cs.hlsl (uint arithmetic)."""
    h = ((np.asarray(x, np.int64) * 73856093) ^ (np.asarray(z, np.int64) * 19349663)) & 0xFFFFFFFF
    h = ((h ^ (h >> 13)) * 1274126177) & 0xFFFFFFFF
    h = h ^ (h >> 16)
    return (h & 0xFFFF) / 65536.0


def catrom(f):
    f2, f3 = f * f, f * f * f
    return (-0.5 * f3 + f2 - 0.5 * f, 1.5 * f3 - 2.5 * f2 + 1.0, -1.5 * f3 + 2.0 * f2 + 0.5 * f, 0.5 * f3 - 0.5 * f2)


def cubic_clamped(a, px, pz):
    """FaceCubic: Catmull-Rom over 4 x 4 (taps clamped to the window), clamped to the 2 x 2 round the point."""
    n = a.shape[0]
    qx = np.clip(px, 0.0, n - 1.001)
    qz = np.clip(pz, 0.0, n - 1.001)
    ix, iz = np.floor(qx).astype(int), np.floor(qz).astype(int)
    wx, wz = catrom(qx - ix), catrom(qz - iz)
    acc = np.zeros_like(qx)
    mn = np.full_like(qx, 1e9)
    mx = np.full_like(qx, -1e9)
    for j in range(4):
        zz = np.clip(iz + j - 1, 0, n - 1)
        row = np.zeros_like(qx)
        for i in range(4):
            xx = np.clip(ix + i - 1, 0, n - 1)
            v = a[zz, xx]
            row += wx[i] * v
            if 1 <= i <= 2 and 1 <= j <= 2:
                mn = np.minimum(mn, v)
                mx = np.maximum(mx, v)
        acc += wz[j] * row
    return np.clip(acc, mn, mx)


class SwirlRef:
    def __init__(self, H, kind, U, river=RIVER, swirl=SWIRL):
        self.H, self.kind, self.U = H, kind, U
        self.R, self.S = dict(river), dict(swirl)
        fl = H > 0
        self.fl = fl
        self.ox = fl & (nb(fl.astype(float), 0, 1, 0) > 0)
        self.oz = fl & (nb(fl.astype(float), 1, 0, 0) > 0)
        self.hx = np.where(self.ox, 0.5 * (H + nb(H, 0, 1, 0)), 0.0)
        self.hz = np.where(self.oz, 0.5 * (H + nb(H, 1, 0, 0)), 0.0)
        self.state = np.zeros(H.shape + (4,))   # x X', y Z', z clock, w stamp (0 = never written)
        self.p = np.zeros_like(H)
        zz, xx = np.indices(H.shape)
        self.zz, self.xx = zz, xx
        self.red = ((zz + xx) & 1) == 0          # world parity with lo = (0, 0)
        self.stamp = 1.0 + float(2048 * 4096 + 2048)   # tile (0, 0)
        self.t = 0.0

    # ---- base_main
    def base(self, dt):
        H, fl, cell, S = self.H, self.fl, self.R["cell"], self.S
        Uw = self.U * fl[..., None]
        ub = sum(nb(Uw, dz, dx, 0.0) for dz in (-1, 0, 1) for dx in (-1, 0, 1))
        ws = sum(nb(fl.astype(float), dz, dx, 0.0) for dz in (-1, 0, 1) for dx in (-1, 0, 1))
        ub = np.where(fl[..., None], ub / np.maximum(ws, 1.0)[..., None], 0.0)
        sp = np.linalg.norm(ub, axis=-1)
        obs = (self.kind == KIND_OBSTACLE).astype(float)
        cnt = np.zeros_like(H)
        cx = np.zeros_like(H)
        cz = np.zeros_like(H)
        for dz in (-1, 0, 1):
            for dx in (-1, 0, 1):
                v = nb(obs, dz, dx, 0.0)
                cnt += v
                cx += v * dx
                cz += v * dz
        d = ub / np.maximum(sp, 1e-30)[..., None]
        nlx, nlz = -d[..., 1], d[..., 0]
        rx, rz = -cx, -cz
        lat = (rx * nlx + rz * nlz) / (np.sqrt(rx * rx + rz * rz) + 1e-6)
        src = fl & (sp > 0.2) & (S["shed"] > 0) & (cnt > 0) & (np.abs(lat) > 0.5)
        side = np.where(lat > 0, 1.0, -1.0)
        D = np.zeros_like(H)
        inside = np.ones(H.shape, bool)
        n = H.shape[0]
        for k in range(1, 13):
            qx = np.round(self.xx - side * nlx * k).astype(int)
            qz = np.round(self.zz - side * nlz * k).astype(int)
            ok = (qx >= 0) & (qx < n) & (qz >= 0) & (qz < n)
            inside &= ok & (obs[np.clip(qz, 0, n - 1), np.clip(qx, 0, n - 1)] > 0)
            D += inside
        D = np.maximum(D, 1.0) * cell
        st = self.state
        valid = (np.abs(st[..., 3] - self.stamp) < 0.5) & (st[..., 2] >= 0.0)
        ccx = (self.xx + 0.5) * cell - side * nlx * (0.5 * D + 0.5 * cell)
        ccz = (self.zz + 0.5) * cell - side * nlz * (0.5 * D + 0.5 * cell)
        ph0 = hash01(np.floor(ccx / 2.0).astype(np.int64), np.floor(ccz / 2.0).astype(np.int64)) + np.where(side > 0, 0.0, 0.5)
        ph = np.where(valid, st[..., 2] + S["strouhal"] * sp / D * dt, ph0)
        clock = np.where(src, ph - np.floor(ph), -1.0)
        g = np.maximum(np.sin(6.2831853 * clock), 0.0)
        s = np.where(src, -side * g * g * sp * sp * cell * S["shed"], 0.0)
        return ub, s, clock

    # ---- face_main
    def faces(self, ub):
        valid = np.abs(self.state[..., 3] - self.stamp) < 0.5
        X = np.where(valid, self.state[..., 0], 0.0)
        Z = np.where(valid, self.state[..., 1], 0.0)
        bx = np.where(self.ox, 0.5 * (ub[..., 0] + nb(ub[..., 0], 0, 1, 0)), 0.0)
        bz = np.where(self.oz, 0.5 * (ub[..., 1] + nb(ub[..., 1], 1, 0, 0)), 0.0)
        raw = [np.where(self.ox, bx + X, 0.0), np.where(self.oz, bz + Z, 0.0), bx, bz]   # TX TZ BX BZ
        opens = [self.ox, self.oz, self.ox, self.oz]
        out = []
        for F, o in zip(raw, opens):
            s = sum(nb(F, dz, dx, 0.0) * nb(o.astype(float), dz, dx, 0.0) for (dz, dx) in DIRS)
            m = sum(nb(o.astype(float), dz, dx, 0.0) for (dz, dx) in DIRS)
            out.append(np.where(o, F, np.where(m > 0, s / np.maximum(m, 1.0), 0.0)))
        return out

    # ---- adv_main
    def adv(self, faces, src, dt):
        TX, TZ, BX, BZ = faces
        cell, S = self.R["cell"], self.S
        s = dt / cell
        zt = 0.25 * (TZ + nb(TZ, 0, 1) + nb(TZ, -1, 0) + nb(TZ, -1, 1))
        zb = 0.25 * (BZ + nb(BZ, 0, 1) + nb(BZ, -1, 0) + nb(BZ, -1, 1))
        xt = 0.25 * (TX + nb(TX, 0, -1) + nb(TX, 1, 0) + nb(TX, 1, -1))
        xb = 0.25 * (BX + nb(BX, 0, -1) + nb(BX, 1, 0) + nb(BX, 1, -1))
        xx, zz = self.xx.astype(float), self.zz.astype(float)
        X = cubic_clamped(TX, xx - TX * s, zz - zt * s) - cubic_clamped(BX, xx - BX * s, zz - zb * s)
        Z = cubic_clamped(TZ, xx - xt * s, zz - TZ * s) - cubic_clamped(BZ, xx - xb * s, zz - BZ * s)
        if S["shed"] > 0:
            cs = 0.25 * (src + nb(src, 0, 1) + nb(src, 1, 0) + nb(src, 1, 1))
            psi = sum(wa * wb * nb(cs, b, a) for a, wa in ((-1, 0.25), (0, 0.5), (1, 0.25)) for b, wb in ((-1, 0.25), (0, 0.5), (1, 0.25)))
            g = dt * S["blob"] / cell
            X = X + g * (psi - nb(psi, -1, 0))
            Z = Z - g * (psi - nb(psi, 0, -1))
        return np.where(self.ox, X, 0.0), np.where(self.oz, Z, 0.0)

    # ---- curl_main + conf_main
    def conf(self, X, Z, ub, dt):
        cell, S, fl = self.R["cell"], self.S, self.fl
        du_x = np.where(fl, 0.5 * (X + nb(X, 0, -1)), 0.0)
        du_z = np.where(fl, 0.5 * (Z + nb(Z, -1, 0)), 0.0)
        w = np.where(fl, (nb(du_z, 0, 1) - nb(du_z, 0, -1)) / (2 * cell) - (nb(du_x, 1, 0) - nb(du_x, -1, 0)) / (2 * cell), 0.0)
        aw = np.abs(w)
        gx = (nb(aw, 0, 1) - nb(aw, 0, -1)) / (2 * cell)
        gz = (nb(aw, 1, 0) - nb(aw, -1, 0)) / (2 * cell)
        gl = np.sqrt(gx * gx + gz * gz) + 1e-6
        fxc = np.where(fl, (gz / gl) * w * S["eps"] * cell, 0.0)
        fzc = np.where(fl, (-gx / gl) * w * S["eps"] * cell, 0.0)
        a = min(S["visc"] * dt / (cell * cell), 0.2)
        lapx = sum((nb(X, dz, dx) - X) * nb(self.ox.astype(float), dz, dx) for (dz, dx) in DIRS)
        lapz = sum((nb(Z, dz, dx) - Z) * nb(self.oz.astype(float), dz, dx) for (dz, dx) in DIRS)
        x = X + a * lapx + dt * 0.5 * (fxc + nb(fxc, 0, 1))
        z = Z + a * lapz + dt * 0.5 * (fzc + nb(fzc, 1, 0))
        x = x * np.exp(-dt / (S["tau"] * np.clip(self.hx / 0.3, 0.15, 1.5)))
        z = z * np.exp(-dt / (S["tau"] * np.clip(self.hz / 0.3, 0.15, 1.5)))
        capx = S["frac"] * np.linalg.norm(0.5 * (ub + nb(ub, 0, 1)), axis=-1) + 0.15
        capz = S["frac"] * np.linalg.norm(0.5 * (ub + nb(ub, 1, 0)), axis=-1) + 0.15
        return np.where(self.ox, np.clip(x, -capx, capx), 0.0), np.where(self.oz, np.clip(z, -capz, capz), 0.0)

    # ---- div_main + gs_main + fin_main
    def project(self, X, Z):
        cell, R, fl = self.R["cell"], self.R, self.fl
        hx, hz = self.hx, self.hz
        div = np.where(fl, (hx * X - nb(hx * X, 0, -1) + hz * Z - nb(hz * Z, -1, 0)) * cell, 0.0)
        valid = np.abs(self.state[..., 3] - self.stamp) < 0.5
        p = np.where(valid & fl, self.p, 0.0)
        hxl, hzb = nb(hx, 0, -1), nb(hz, -1, 0)
        diag = hx + hxl + hz + hzb + R["kappa"] * 0.3
        for _ in range(self.S["iters"]):
            for col in (self.red, ~self.red):
                s = hx * nb(p, 0, 1) + hxl * nb(p, 0, -1) + hz * nb(p, 1, 0) + hzb * nb(p, -1, 0)
                pn = (s - div) / diag
                p = np.where(col & fl, p + R["omega"] * (pn - p), p)
        self.p = p
        X = np.where(self.ox, X - (nb(p, 0, 1) - p) / cell, 0.0)
        Z = np.where(self.oz, Z - (nb(p, 1, 0) - p) / cell, 0.0)
        return X, Z

    def step(self, dt):
        ub, src, clock = self.base(dt)
        fc = self.faces(ub)
        X, Z = self.adv(fc, src, dt)
        X, Z = self.conf(X, Z, ub, dt)
        X, Z = self.project(X, Z)
        fl = self.fl
        u = np.where(fl[..., None], self.U + np.stack([0.5 * (X + nb(X, 0, -1)), 0.5 * (Z + nb(Z, -1, 0))], -1), 0.0)
        sp = np.linalg.norm(u, axis=-1, keepdims=True)
        cap = self.R["speed_cap"]
        u = np.where(sp > cap, u * cap / np.maximum(sp, 1e-30), u)
        self.state = np.stack([X, Z, clock, np.full_like(X, self.stamp)], -1)
        self.u = u
        self.src = src
        self.t += dt
        return u

    def output(self):
        """out_main: xy velocity, z Bernoulli (steady 0 here) + eddy-core dip, w Froude."""
        u, cell, fl = self.u, self.R["cell"], self.fl
        ux = (nb(u[..., 0], 0, 1) - nb(u[..., 0], 0, -1)) / (2 * cell)
        uz = (nb(u[..., 0], 1, 0) - nb(u[..., 0], -1, 0)) / (2 * cell)
        vx = (nb(u[..., 1], 0, 1) - nb(u[..., 1], 0, -1)) / (2 * cell)
        vz = (nb(u[..., 1], 1, 0) - nb(u[..., 1], -1, 0)) / (2 * cell)
        q = np.maximum(0.5 * (0.5 * (vx - uz) ** 2 - (ux * ux + vz * vz + 0.5 * (uz + vx) ** 2)), 0.0) * fl
        b = sum(nb(q, dz, dx) for dz in (-1, 0, 1) for dx in (-1, 0, 1)) / 9.0
        dip = -b / (2 * self.R["gravity"])
        bern = np.clip(dip * self.R["bern_scale"] * self.S["dip"], -0.7 * self.H, 0.35)
        fr = np.linalg.norm(u, axis=-1) / np.sqrt(self.R["gravity"] * np.maximum(self.H, self.R["min_depth"]))
        return np.where(fl[..., None], np.stack([u[..., 0], u[..., 1], bern, fr], -1), 0.0), dip


def curl(u, cell):
    return (nb(u[..., 1], 0, 1) - nb(u[..., 1], 0, -1)) / (2 * cell) - (nb(u[..., 0], 1, 0) - nb(u[..., 0], -1, 0)) / (2 * cell)


# --------------------------------------------------------------------------------------------- run / pictures
def run(seconds, dt, out_dir=None, swirl=SWIRL, name="swirl", quiet=False):
    H, kind, u0 = make_scene()
    U = steady(H, kind, u0, RIVER["cell"])
    s = SwirlRef(H, kind, U, swirl=swirl)
    cell = RIVER["cell"]
    px = int(36.0 / cell)
    pz = int((64.0 + 0.8 + 1.5 * np.sin(36.0 / 30.0)) / cell)
    probe, maxsp = [], 0.0
    steps = int(round(seconds / dt))
    for i in range(steps):
        u = s.step(dt)
        if not np.isfinite(u).all():
            return dict(ok=False, why="non-finite at step %d" % i)
        maxsp = max(maxsp, float(np.linalg.norm(u, axis=-1).max()))
        probe.append(u[pz, px, 1])
    probe = np.array(probe[int(5.0 / dt):])
    out, dip = s.output()
    dev = np.linalg.norm(s.u - U, axis=-1)[s.fl]
    flux = lambda v, x: float((H[:, x] * v[:, x, 0]).sum() * cell)
    zc = np.sum(np.diff(np.sign(probe - probe.mean())) != 0) / 2.0 / max(len(probe) * dt, 1e-6) if len(probe) else 0.0
    res = dict(ok=True, max_speed=maxsp, steady_max=float(np.linalg.norm(U, axis=-1).max()), dev_mean=float(dev.mean()),
               dev_p95=float(np.percentile(dev, 95)), probe_rms=float(probe.std()) if len(probe) else 0.0, shed_hz=float(zc),
               sources=int((s.src != 0).sum()), flux_in=flux(s.u, 4), flux_out=flux(s.u, RN - 5), flux_steady=flux(U, 4),
               dip_p1=float(np.percentile(dip[s.fl], 1)), bern_p1=float(np.percentile(out[..., 2][s.fl], 1)))
    if not quiet:
        for k, v in res.items():
            print("  %-12s %s" % (k, ("%.4f" % v) if isinstance(v, float) else v))
    if out_dir:
        save_pngs(out_dir, name, H, U, s.u, dip)
    return res


def save_pngs(out_dir, name, H, U, u, dip, crop=(100, 156)):
    from PIL import Image
    os.makedirs(out_dir, exist_ok=True)
    fl = H > 0
    z0, z1 = crop
    land = np.array([0.4, 0.25, 0.1])

    def img(rgb):
        a = (np.clip(rgb[z0:z1], 0, 1) * 255).astype(np.uint8)[::-1]
        return Image.fromarray(a).resize((a.shape[1] * 4, a.shape[0] * 4), Image.NEAREST)

    w = curl(u - U, RIVER["cell"]) * fl
    lim = max(np.percentile(np.abs(w[fl]), 99), 1e-3)
    v = np.clip(w / lim, -1, 1)
    img(np.stack([np.maximum(v, 0), np.zeros_like(v), np.maximum(-v, 0)], -1) * fl[..., None] + (~fl)[..., None] * 0.35).save(
        os.path.join(out_dir, name + "_vorticity.png"))
    for tag, vel in (("steady", U), ("swirl", u)):
        sp = np.linalg.norm(vel, axis=-1) / 2.0
        img(np.stack([sp, sp, sp], -1) * fl[..., None] + (~fl)[..., None] * land).save(os.path.join(out_dir, "%s_speed_%s.png" % (name, tag)))
    d = np.clip(-dip / 0.02, 0, 1)
    img(np.stack([d, d, d], -1) * fl[..., None] + (~fl)[..., None] * land).save(os.path.join(out_dir, name + "_dip.png"))


# --------------------------------------------------------------------------------------------- GPU test I/O
def prepare(d):
    os.makedirs(d, exist_ok=True)
    H, kind, u0 = make_scene()
    U = steady(H, kind, u0, RIVER["cell"])
    geom = np.stack([H, kind, u0[..., 0], u0[..., 1]], -1).astype(np.float32)
    flow = np.stack([U[..., 0], U[..., 1], np.zeros_like(H), np.zeros_like(H)], -1).astype(np.float16)
    geom.tofile(os.path.join(d, "swirl_geom.f32"))
    flow.tofile(os.path.join(d, "swirl_steady.f16"))
    p = dict(RIVER, **SWIRL)
    with open(os.path.join(d, "swirl_params.txt"), "w") as f:
        for k in ("cell", "gravity", "min_depth", "omega", "kappa", "bern_scale", "speed_cap", "shed", "tau", "eps", "visc", "frac",
                  "dip", "strouhal", "blob", "iters"):
            f.write("%s %r\n" % (k, float(p[k])))
    print("wrote", d)


def load_dump(d, name, ch, dtype=np.float32):
    return np.fromfile(os.path.join(d, name), dtype=dtype).astype(np.float64).reshape(RN, RN, ch)


def check(d, frames, dt):
    H, kind, u0 = make_scene()
    U = steady(H, kind, u0, RIVER["cell"])
    s = SwirlRef(H, kind, U)
    for _ in range(frames):
        s.step(dt)
    out, _ = s.output()
    gs = load_dump(d, "swirl_state_%d.f32" % frames, 4)
    gf = load_dump(d, "swirl_flow_%d.f16" % frames, 4, np.float16)
    fl = H > 0
    ok = True

    def cmp(label, a, b, tol):
        nonlocal ok
        e = np.abs(a - b)[fl]
        good = np.percentile(e, 99.9) <= tol
        ok &= good
        print("  %-14s max %.2e  p99.9 %.2e  mean %.2e  ref range %.3f  %s" % (label, e.max(), np.percentile(e, 99.9), e.mean(),
              np.abs(b[fl]).max(), "PASS" if good else "FAIL"))

    print("frame %d:" % frames)
    cmp("state u'_x", gs[..., 0], s.state[..., 0], 1e-3)
    cmp("state u'_z", gs[..., 1], s.state[..., 1], 1e-3)
    src = s.state[..., 2] >= 0
    e = np.abs(gs[..., 2] - s.state[..., 2])[src]
    print("  %-14s sources %d (gpu %d), max clock diff %.2e" % ("clock", int(src.sum()), int((gs[..., 2] >= 0).sum()), e.max() if e.size else 0))
    ok &= int(src.sum()) == int((gs[..., 2] >= 0).sum())
    cmp("flow x", gf[..., 0], out[..., 0], 4e-3)
    cmp("flow z", gf[..., 1], out[..., 1], 4e-3)
    cmp("flow dip", gf[..., 2], out[..., 2], 1e-3)
    cmp("flow Froude", gf[..., 3], out[..., 3], 1e-2)
    print("PASS" if ok else "FAIL")
    return 0 if ok else 1


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("cmd", choices=["run", "prepare", "check"])
    ap.add_argument("dir", nargs="?")
    ap.add_argument("--seconds", type=float, default=25.0)
    ap.add_argument("--dt", type=float, default=1.0 / 60.0)
    ap.add_argument("--frames", type=int, default=60)
    ap.add_argument("--out", default=None)
    for k, v in SWIRL.items():
        ap.add_argument("--" + k, type=type(v), default=v)
    a = ap.parse_args()
    sw = {k: getattr(a, k) for k in SWIRL}
    if a.cmd == "run":
        r = run(a.seconds, a.dt, a.out or a.dir, sw, "swirl")
        return 0 if r["ok"] else 1
    if a.cmd == "prepare":
        prepare(a.dir)
        return 0
    return check(a.dir, a.frames, a.dt)


if __name__ == "__main__":
    sys.exit(main())
