"""Prepare the reference tracer's input from a scene export (ADR-0040 R2).

    python tools/ref_prepare.py captures/emu/ref_sky_sun_clear_day

Needs tris.npy (tools/ref_scene_build.py). Writes <dir>/ref_in/ (raw float32 + params.txt) for tests/ref/ref_trace.cpp
and <dir>/ref_in/fox_*.npy (Fox's own terms at the traced pixels, for the comparison in tools/ref_compare.py).

Everything is relative to the eye (float precision). Fox's own data, decoded exactly as Fox's shaders do:
  position   cPSScene[21] depth decode + [28] centre offset, inverse view rows 8..10 (deferred passes hold camera -> world)
  normal     g_NormalTexture: xy = rg*2-1, z = 2b^2-1, xy rescaled to sqrt(1-z^2) (view space)
  sky        g_sphericalMaps at SkyLight_Encode, equal-area lookup scaled by cPSObject[9].zw (FINDINGS, sky ambient)
  sun        direction cPSLight[0].xyz (view space, toward the sun); colour FITTED to Fox's own sun pass output
             (light buffer after the sun draws minus after the ambient upsample = shadow x N.L x colour)
  Fox terms  ambient = light buffer after BilateralUpscale2x2; sun = after the sun draws - ambient; lamps = rest
"""

from __future__ import annotations

import os
import sys

import numpy as np

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from ref_io import Scene  # noqa: E402

CUTOUT = 0.8  # a material whose measured coverage is below this is a card (leaves, grass)


def measure_opacity(folder, tris, cat, eid, sc, depth):
    """Opacity per triangle, MEASURED from Fox's own frame, pooled per pixel shader (material). 12 random points of every
    on-screen G-buffer triangle are projected; where nothing nearer hides them, Fox's depth either lies on the triangle
    (covered) or behind it (a hole the shader cut out). Solid materials measure 0.87-0.99 (pixel rounding at edges), grass /
    leaf cards 0.45-0.75 (sky_sun_low_day). Below CUTOUT the material is a card: opacity = coverage / the solid materials'
    median coverage. Triangles seen only by the shadow pass get the median card opacity when their pixel shader can
    discard (tri_alpha.npy), else stay solid. (A 3x3-neighbourhood test was tried: blade gaps narrower than 3 pixels vanish.)"""
    H, W = depth.shape
    ps_of = {}
    for line in open(os.path.join(folder, "scene.txt")):
        f = line.split()
        if f and f[0] == "GEOM":
            ps_of[int(f[1])] = f[15]
    tri_ps = np.array([ps_of.get(int(k), "0") for k in eid])
    g = cat == 0
    t = tris[g]
    rng = np.random.default_rng(0)
    b = rng.random((len(t), 12, 2))
    flip = b.sum(-1) > 1
    b[flip] = 1 - b[flip]
    pts = (t[:, None, 0] * (1 - b[..., :1] - b[..., 1:]) + t[:, None, 1] * b[..., :1] + t[:, None, 2] * b[..., 1:]).reshape(-1, 3)
    clip = np.c_[pts, np.ones(len(pts))] @ sc[0:4].T
    ok = clip[:, 3] > 1e-3
    ndc = np.zeros((len(pts), 3))
    ndc[ok] = clip[ok, :3] / clip[ok, 3:4]
    x = ((ndc[:, 0] * 0.5 + 0.5) * W).astype(np.int64)
    y = ((0.5 - ndc[:, 1] * 0.5) * H).astype(np.int64)
    ok &= (x >= 0) & (x < W) & (y >= 0) & (y < H) & (ndc[:, 2] > 0)
    d = np.zeros(len(pts))
    d[ok] = depth[y[ok], x[ok]]
    z = ndc[:, 2]
    tol = np.maximum(z * 0.003, 1e-7)
    covered = ok & (np.abs(d - z) <= tol)
    hole = ok & (d < z - tol)  # reversed-Z: stored farther than the card
    e = np.repeat(tri_ps[g], 12)
    cov = {}
    for k in np.unique(tri_ps[g]):
        m = e == k
        c, h = covered[m].sum(), hole[m].sum()
        if c + h >= 30:
            cov[k] = c / (c + h)
    solid = [v for v in cov.values() if v >= CUTOUT]
    base = float(np.median(solid)) if solid else 1.0
    cards = {k: min(v / base, 1.0) for k, v in cov.items() if v < CUTOUT}
    typical = float(np.median(list(cards.values()))) if cards else 1.0
    op = np.ones(len(tris))
    for k, v in cards.items():
        op[(tri_ps == k) & g] = max(v, 0.05)
    ap = os.path.join(folder, "tri_alpha.npy")
    flag = np.load(ap) if os.path.exists(ap) else np.zeros(len(tris), np.uint8)
    op[(~g) & (flag > 0)] = typical
    print("opacity: %d materials measured, solid baseline coverage %.2f, %d cards (opacity %s); %d G and %d shadow-only "
          "triangles partly see-through" % (len(cov), base, len(cards),
                                            " ".join("%.2f" % v for v in sorted(cards.values())), ((op < 1) & g).sum(),
                                            ((op < 1) & ~g).sum()))
    return op


def view_pos(depth, sc, px, py, w, h):
    proj = sc[21]
    vz = proj[2] / (depth - proj[3])
    cx = (px + 0.5) / w * 2.0 - 1.0
    cy = 1.0 - (py + 0.5) / h * 2.0
    return np.stack([(cx - sc[28, 0]) * proj[0] * vz, (cy - sc[28, 1]) * proj[1] * vz, vz], -1)


def decode_normal(enc):
    nxy = enc[..., :2] * 2.0 - 1.0
    nz = 2.0 * enc[..., 2] ** 2 - 1.0
    k = 1.0 - nz * nz
    l2 = np.maximum((nxy ** 2).sum(-1) * k, 1e-12)
    n2 = (k[..., None] * nxy) / np.sqrt(l2)[..., None]
    return np.concatenate([n2, nz[..., None]], -1)


def to_world_dir(rot, v):
    return v @ rot.T  # rot rows = inverse-view rows 8..10 xyz


def sky_lookup(sky, sky_scale, rot, d):
    """Fox's sky irradiance map for world directions d (..., 3): view space, equal-area map, bilinear wrap (FoxSky)."""
    nv = d @ rot  # world -> view
    r = np.sqrt(np.clip(0.5 * nv[..., 2] + 0.5, 0, 1))
    l = np.linalg.norm(nv[..., :2], axis=-1)
    dxy = np.where(l[..., None] > 1e-6, nv[..., :2] / np.maximum(l, 1e-6)[..., None], np.array([1.0, 0.0]))
    u = (-dxy[..., 0] * r * 0.40625 + 0.5) * sky_scale[0]
    w_ = (-dxy[..., 1] * r * 0.40625 + 0.5) * sky_scale[1]
    kh, kw = sky.shape[:2]
    fx, fy = u * kw - 0.5, w_ * kh - 0.5
    x0, y0 = np.floor(fx).astype(int), np.floor(fy).astype(int)
    ax, ay = (fx - x0)[..., None], (fy - y0)[..., None]
    g = lambda yy, xx: sky[yy % kh, xx % kw]
    return (g(y0, x0) * (1 - ax) * (1 - ay) + g(y0, x0 + 1) * ax * (1 - ay) + g(y0 + 1, x0) * (1 - ax) * ay +
            g(y0 + 1, x0 + 1) * ax * ay)


def sh9(d):
    """Real spherical harmonics, bands 0..2, for unit directions d (N, 3) -> (N, 9). Same order as ref_trace.cpp."""
    x, y, z = d[:, 0], d[:, 1], d[:, 2]
    return np.stack([np.full_like(x, 0.282095), 0.488603 * y, 0.488603 * z, 0.488603 * x, 1.092548 * x * y,
                     1.092548 * y * z, 0.315392 * (3 * z * z - 1), 1.092548 * x * z, 0.546274 * (x * x - y * y)], -1)


def prepare(folder, step=2):
    s = Scene(folder)
    tris = np.load(os.path.join(folder, "tris.npy")).astype(np.float64)
    tri_cat = np.load(os.path.join(folder, "tri_cat.npy"))
    tri_eid = np.load(os.path.join(folder, "tri_eid.npy"))
    ce, se, ae = s.event("COMBINE"), s.event("SUN"), s.event("UPSAMPLE")
    sc = s.cb(ce, "cPSScene").astype(np.float64)
    eye = sc[20, :3].copy()
    inv_is_inverse = np.allclose(sc[8:11, 3], eye, atol=0.05)
    print("eye %s, combine cPSScene rows 8..10 hold the inverse view: %s" % (np.round(eye, 2), inv_is_inverse))
    if not inv_is_inverse:
        raise SystemExit("rows 8..10 are not the inverse view here: stop (FINDINGS: deferred passes hold camera -> world)")
    rot = sc[8:11, :3]

    depth = s.srv_texture(ce, 11)[..., 0].astype(np.float64)
    alb = s.srv_texture(ce, 8)[..., :3].astype(np.float32)
    nrm_enc = s.srv_texture(se, 0)[..., :3].astype(np.float64)
    H, W = depth.shape
    ys, xs = np.mgrid[0:H:step, 0:W:step]
    px, py = np.minimum(xs + step // 2, W - 1), np.minimum(ys + step // 2, H - 1)
    d = depth[py, px]
    valid = d > 0.0
    v = view_pos(np.where(valid, d, 1.0), sc, px, py, W, H)
    pos = to_world_dir(rot, v)  # relative to the eye (rotation only)
    n = to_world_dir(rot, decode_normal(nrm_enc[py, px]))
    n /= np.maximum(np.linalg.norm(n, axis=-1, keepdims=True), 1e-9)
    # geometric normal from Fox's depth (full-res neighbours, the side with the smaller step so edges do not bend it):
    # rays leave along it, so a normal-mapped shading normal cannot send them into their own surface
    yy, xx = np.mgrid[0:H, 0:W]
    vfull = view_pos(np.where(depth > 0, depth, 1.0), sc, xx, yy, W, H)

    def nb(dy, dx):
        y2, x2 = np.clip(py + dy, 0, H - 1), np.clip(px + dx, 0, W - 1)
        return vfull[y2, x2]

    c0 = vfull[py, px]
    dxp, dxm, dyp, dym = nb(0, 1) - c0, c0 - nb(0, -1), nb(1, 0) - c0, c0 - nb(-1, 0)
    ddx = np.where((np.abs(dxp[..., 2]) < np.abs(dxm[..., 2]))[..., None], dxp, dxm)
    ddy = np.where((np.abs(dyp[..., 2]) < np.abs(dym[..., 2]))[..., None], dyp, dym)
    gn = np.cross(ddx, ddy)
    gn = to_world_dir(rot, gn)
    gn /= np.maximum(np.linalg.norm(gn, axis=-1, keepdims=True), 1e-12)
    gn *= np.where((gn * n).sum(-1) < 0, -1.0, 1.0)[..., None]  # same side as the shading normal
    pos[~valid] = 0.0
    n[~valid] = 0.0
    gn[~valid] = 0.0
    th, tw = pos.shape[:2]

    # projection x view for "relative to eye" points: clip = M (p + eye, 1)
    M = sc[0:4].copy()
    M[:, 3] += M[:, :3] @ eye

    # sky irradiance map
    ke = s.event("SKY_ENCODE")
    sky = s.srv_texture(ke, 3)[..., :3].astype(np.float32)
    sky_obj = s.cb(ke, "cPSObject")
    sky_scale = sky_obj[9, 2:4]

    # Fox's light buffers. Each lighting event's change of the diffuse buffer, in draw order: lamps are often drawn BEFORE
    # the sun pass (night scenes), so "after the sun minus ambient" would count them as sunlight.
    # with our mod in the capture (ADR-0040 U2) the ambient is the light buffer after OUR ambient passes (voxel band etc.)
    ours_eid = s.event("AMB_OURS")
    amb = s.rt(ours_eid if ours_eid is not None else ae)[..., :3].astype(np.float64)
    if s.mod_active:
        print("capture of OUR build: ambient taken after our ambient passes (event %s)" % ours_eid)
    order = sorted((eid, tag) for tag, eid, _, _ in s.events if tag in ("SUN", "SUN_EXTRA", "LAMP", "LAMP_OURS")
                   and eid in s.rts)
    prev = amb
    sun_d, lamp_d = np.zeros_like(amb), np.zeros_like(amb)
    lamp_delta = {}
    for eid, tag in order:
        cur = s.rt(eid)[..., :3].astype(np.float64)
        dlt = cur - prev
        if tag in ("LAMP", "LAMP_OURS"):
            lamp_d += dlt
            lamp_delta[eid] = float(np.abs(dlt).sum())
        else:
            sun_d += dlt
        prev = cur
    final = s.srv_texture(ce, 9)[..., :3].astype(np.float64)
    rest = final - prev  # light drawn after the last exported event (not found as a lamp / sun): reported, not scored
    print("Fox light after the last lighting event: mean %.4f (lamps not recognised would show here)" % rest.sum(-1).mean())
    fox_amb = amb[py, px]
    fox_sun = sun_d[py, px]
    fox_lamps = lamp_d[py, px]

    # sun: direction from cPSLight[0] (view space), colour fitted to Fox's sun output where it is lit
    light = s.cb(se, "cPSLight").astype(np.float64)
    ldir = to_world_dir(rot, light[0, :3])
    ldir /= np.linalg.norm(ldir)
    ndl = np.einsum("hwc,c->hw", n, ldir)
    lum = fox_sun.sum(-1)
    m = valid & (ndl > 0.3) & (lum > 0)
    corr = np.corrcoef(ndl[valid & (lum > 0)], lum[valid & (lum > 0)])[0, 1] if m.any() else 0.0
    if m.sum() > 100:
        ratio = fox_sun[m] / ndl[m][:, None]
        top = ratio.sum(-1) > np.percentile(ratio.sum(-1), 60)  # lit pixels (Fox shadow ~1) dominate the top
        sun_col = np.median(ratio[top], axis=0)
    else:
        sun_col = np.zeros(3)
    print("sun dir (world, toward sun) %s, elevation %.1f deg; corr(N.L, Fox sun) %.3f" % (
        np.round(ldir, 3), np.degrees(np.arcsin(np.clip(ldir[1], -1, 1))), corr))
    fit = sun_col
    sun_col = light[1, :3] * sc[23, 2]  # Fox's own: cPSLight[1] x exposure cPSScene[23].z (sun_light_ps.hlsl lightColor)
    print("sun colour %s (Fox's constant x exposure); fitted from Fox's light buffer %s (ratio %s)" % (
        np.round(sun_col, 4), np.round(fit, 4), np.round(fit / np.maximum(sun_col, 1e-9), 4)))

    # lamps: every lamp draw's own constants (FINDINGS / ADR-0039 cPSLight decode), family from the shader's source name
    lamp_lines = []
    seen_lamps = set()
    for tag, eid, psh, src in s.events:
        if tag not in ("LAMP", "LAMP_OURS"):
            continue
        # Fox draws each light volume twice with the same constants (a stencil-marking pass that writes no light, then the
        # lighting pass): keep only the draw that changed the light buffer
        if lamp_delta.get(eid, 1.0) <= 0.0:
            continue
        lt = s.cb(eid, "cPSLight").astype(np.float64)
        # plugin snapshots have no light buffer per lamp: the stencil draw is dropped as an exact repeat of the lamp before it
        key = lt[:9].tobytes()
        if key in seen_lamps:
            continue
        seen_lamps.add(key)
        mat = s.cb(eid, "cPSMaterial").astype(np.float64) if "cPSMaterial" in s.cbs.get(eid, {}) else None
        if "SSLighting2_Point" in src:
            fam = 0
        elif "SSLighting2_Spot" in src:
            fam = 1
        elif src.startswith("Lighting_Point"):
            fam = 2
        elif src.startswith("Lighting_Spot"):
            fam = 3
        elif tag == "LAMP_OURS":
            # our local_light_ps copy (no debug names): Fox's no-shadow point lamp, or the spot (flashlight) when it has a cone
            fam = 1 if lt.shape[0] > 7 and lt[7, 2] > 0.0 else 0
        else:
            print("lamp %d: unknown family (%s), skipped" % (eid, src))
            continue
        pos_w = rot @ lt[3, :3]
        col = lt[4, :3] * sc[23, 2] * lt[8, 1]
        sdir = rot @ lt[5, :3]
        sdir /= max(np.linalg.norm(sdir), 1e-9)
        min_d, max_a = (mat[7, 0], mat[7, 3]) if mat is not None else (0.0, 0.0)
        lamp_lines.append("lamp %d %s %s %s %.9g %.9g %s %s\n" % (
            fam, " ".join("%.9g" % x for x in pos_w), " ".join("%.9g" % x for x in col),
            " ".join("%.9g" % x for x in lt[6]), min_d, max_a, " ".join("%.9g" % x for x in sdir),
            " ".join("%.9g" % x for x in lt[7, :3])))
        print("lamp %d %s: family %d at %s m from the eye, colour %s" % (eid, src, fam, np.round(pos_w, 2), np.round(col, 3)))

    # albedo for hits off screen: mean on-screen albedo of the same draw, else the screen median
    alb_tri = np.empty((len(tris), 3), np.float32)
    med = np.median(alb[depth > 0], axis=0)
    alb_tri[:] = med
    cen = tris.mean(1)
    clip = np.c_[cen, np.ones(len(cen))] @ sc[0:4].T
    fr = clip[:, 3] > 1e-3
    ndc = np.zeros((len(cen), 3))
    ndc[fr] = clip[fr, :3] / clip[fr, 3:4]
    cx = ((ndc[:, 0] * 0.5 + 0.5) * W).astype(np.int64)
    cy = ((0.5 - ndc[:, 1] * 0.5) * H).astype(np.int64)
    on = fr & (cx >= 0) & (cx < W) & (cy >= 0) & (cy < H) & (ndc[:, 2] > 0)
    seen = np.zeros(len(cen), bool)
    seen[on] = np.abs(depth[cy[on], cx[on]] - ndc[on, 2]) <= depth[cy[on], cx[on]] * 0.01
    sums = {}
    for e, a in zip(tri_eid[seen], alb[cy[seen], cx[seen]]):
        t = sums.setdefault(int(e), [np.zeros(3), 0])
        t[0] += a
        t[1] += 1
    for e, (acc, k) in sums.items():
        alb_tri[tri_eid == e] = acc / k
    print("triangle albedo: %d draws seen on screen, screen median %s; %d of %d triangles use the median" % (
        len(sums), np.round(med, 3), int(np.isin(tri_eid, list(sums), invert=True).sum()), len(tris)))

    out = os.path.join(folder, "ref_in")
    os.makedirs(out, exist_ok=True)
    os.makedirs(os.path.join(folder, "ref_out"), exist_ok=True)
    (tris - eye).astype(np.float32).tofile(os.path.join(out, "tris.bin"))
    alb_tri.astype(np.float32).tofile(os.path.join(out, "tri_alb.bin"))
    opacity = measure_opacity(folder, tris, tri_cat, tri_eid, sc, depth)
    opacity.astype(np.float32).tofile(os.path.join(out, "tri_op.bin"))
    pos.astype(np.float32).tofile(os.path.join(out, "px_pos.bin"))
    n.astype(np.float32).tofile(os.path.join(out, "px_nrm.bin"))
    gn.astype(np.float32).tofile(os.path.join(out, "px_gnrm.bin"))
    depth.astype(np.float32).tofile(os.path.join(out, "scr_depth.bin"))
    alb.astype(np.float32).tofile(os.path.join(out, "scr_alb.bin"))
    sky.astype(np.float32).tofile(os.path.join(out, "sky.bin"))
    # Fox applies its AO (min(GTAO slot, line-integral AO), combine t13 .x) to all light in the combine
    fox_ao = s.srv_texture(ce, 13)[..., 0][py, px]
    # ambient as the combine SHOWS it: Fox = ambient x AO; ours = the combine copy's own maths
    # (b94d5406d4afc98b-ps_replace.hlsl: AO source / contact share / screen-space GI / ambient level)
    if s.mod_active and 12 in s.cb_slots.get(ce, {}) and 14 in s.srvs.get(ce, {}):
        P = s.cb_raw(s.cb_slots[ce][12]).astype(np.float64)   # giP0, giP1, giP2, giP3, toneP0, toneP1, shaftP0, shaftP1, vxP0
        gi4 = s.srv_texture(ce, 14).astype(np.float64)
        gh, gw = gi4.shape[:2]
        g = gi4[np.minimum(py * gh // H, gh - 1), np.minimum(px * gw // W, gw - 1)]
        gi = g[..., :3]
        lum = gi @ np.array([0.2125, 0.7154, 0.0721])
        gi = np.maximum(lum[..., None] + (gi - lum[..., None]) * P[2, 1], 0.0)
        ao_bit = np.clip(1.0 - g[..., 3], 0, 1) ** P[2, 2]
        ao_use = fox_ao if P[2, 3] < 0.5 else (ao_bit if P[2, 3] < 1.5 else fox_ao * ao_bit)
        share = P[8, 0] if P[8, 0] > 0 else 1.0
        ao_use = 1.0 + (ao_use - 1.0) * share
        level = np.ones_like(ao_use)
        if P[1, 3] > 0.5 and 16 in s.srvs.get(ce, {}):
            dark = s.srv_texture(ce, 16)[..., 1][py, px]
            level = np.where(dark > 0.5, P[3, 1], 1.0)
        if P[8, 1] > 0.5:
            gi = gi * ao_use[..., None]
        amb_shown = ao_use[..., None] * level[..., None] * fox_amb + gi
        print("ours as shown: AO source %d, contact share %.2f, GI mean %.4f, ambient level %.2f" % (
            int(P[2, 3] + 0.5), share, gi[valid].sum(-1).mean(), P[3, 1]))
    else:
        amb_shown = fox_amb * fox_ao[..., None]
    np.save(os.path.join(out, "amb_shown.npy"), amb_shown)
    np.save(os.path.join(out, "mod_active.npy"), np.array([1 if s.mod_active else 0]))
    open(os.path.join(out, "mode.txt"), "w").write(s.mode)
    for name, arr in (("fox_amb", fox_amb), ("fox_sun", fox_sun), ("fox_lamps", fox_lamps), ("valid", valid),
                      ("fox_ao", fox_ao),
                      ("px_alb", alb[py, px]), ("ndl", ndl), ("px_nrm", n), ("px_dist", np.linalg.norm(pos, axis=-1))):
        np.save(os.path.join(out, name + ".npy"), arr)
    # Fox's own sky term at the pixel normal: the open-sky value of its ambient (calibration gate R3)
    sky_n = sky_lookup(sky, sky_scale, rot, n)
    # Sky RADIANCE for escaped rays: Fox's map is irradiance (cosine-blurred). Project it on order-2 spherical harmonics and
    # divide each band by the cosine kernel (pi, 2pi/3, pi/4; Ramamoorthi & Hanrahan 2001): integrating that radiance over a
    # clear hemisphere gives Fox's map back, where E / pi (blurred twice) came out ~9 % low under an overcast sky.
    k = 4096
    i = np.arange(k) + 0.5
    zz = 1.0 - 2.0 * i / k
    ph = np.pi * (1.0 + 5.0 ** 0.5) * i
    dirs = np.stack([np.sqrt(1 - zz * zz) * np.cos(ph), zz, np.sqrt(1 - zz * zz) * np.sin(ph)], -1)
    e_dirs = sky_lookup(sky, sky_scale, rot, dirs)
    basis = sh9(dirs)
    e_sh = (4.0 * np.pi / k) * basis.T @ e_dirs           # (9, 3)
    band = np.array([np.pi] + [2 * np.pi / 3] * 3 + [np.pi / 4] * 5)
    l_sh = e_sh / band[:, None]
    fit = basis @ e_sh
    print("sky map as order-2 SH: irradiance fit error %.1f %% (mean |rel|)" % (
        100 * np.mean(np.abs(fit.sum(-1) - e_dirs.sum(-1)) / np.maximum(e_dirs.sum(-1), 1e-6))))
    np.save(os.path.join(out, "fox_sky_n.npy"), sky_n)
    acc = s.srv_texture(ke, 4)
    mask = s.srv_texture(ke, 1)[..., 0]
    hy, hx = np.minimum(py // 2, acc.shape[0] - 1), np.minimum(px // 2, acc.shape[1] - 1)
    np.save(os.path.join(out, "fox_probe_w.npy"), np.clip(acc[hy, hx, 3], 0, 1))
    np.save(os.path.join(out, "fox_sh_mask.npy"), mask[hy, hx])

    with open(os.path.join(out, "params.txt"), "w") as f:
        f.write("ntri %d\ntrace_size %d %d\nscreen_size %d %d\nsky_size %d %d\n" % (len(tris), tw, th, W, H,
                                                                                  sky.shape[1], sky.shape[0]))
        f.write("sky_scale %.9g %.9g\n" % tuple(sky_scale))
        f.write("proj_view " + " ".join("%.9g" % x for x in M.reshape(-1)) + "\n")
        f.write("inv_view_rot " + " ".join("%.9g" % x for x in rot.reshape(-1)) + "\n")
        f.write("sun_dir %.9g %.9g %.9g\n" % tuple(ldir))
        f.write("sun_col %.9g %.9g %.9g\n" % tuple(sun_col))
        f.write("ray_bias 0.005 0.001\n")
        f.write("sky_sh " + " ".join("%.9g" % x for x in l_sh.reshape(-1)) + "\n")
        f.writelines(lamp_lines)  # metres + share of distance, along the geometric normal
    print("wrote %s: %d triangles, %dx%d traced pixels (%d with a surface)" % (out, len(tris), tw, th, valid.sum()))


if __name__ == "__main__":
    prepare(sys.argv[1] if len(sys.argv) > 1 else os.path.join("captures", "emu", "ref_sky_sun_clear_day"))
