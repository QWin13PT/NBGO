"""ADR-0057 R-a + E2a (2026-10-23): what a sky reflection consistent with the game's own ambient, occluded per pixel by the AO,
would change against Fox's today, per material class, sun and shade, on exported near sun (ES) + combine draws, offline.

    python tools/env_ra_predict.py <export>=<fox sun diffuse .f32> [...]
    python tools/env_ra_predict.py captures/emu/phase2a_field_exhigh_e0=%TEMP%/mgsvcs_sun_emu/e0_es1_fox_diff.f32 ^
        captures/emu/africa_water_ra=%TEMP%/mgsvcs_sun_emu/sun_africa_water_ra_fox_diff.f32

Each export: tools/rdc_export_draws.py with MGSVCS_EIDS = the near sun draw (SunLight_DL_CS_ES_ps 94ebfbaef8847e35) and the
combine (b94d5406d4afc98b); the .f32 is tests/emu/run_sun_emu.bat's Fox output on it (EMU_SUN_MODE=0), so the sun's diffuse
can be split from the ambient in the light buffer. Draw numbers and texture ids are read from the export's scene.txt.

Fox's sky reflection is rebuilt per pixel from the sun draw's inputs exactly as tools/env_e0_predict.py (checked there against
the emulator: correlation 1.0000). Today on screen: env_fox x L2.y, then x AO in the combine (with the light split: the sun's
diffuse is not AO'd). R-a replaces it with
    reflectance (split sum F0 A + B, GGX at Fox's lobe width) x spec colour x spec map
    x sky map (mirror direction, Fox's two blur levels) x tint, scaled so the sky is the one the game's ambient implies,
    x SO (E2a, Frostbite computeSpecOcclusion from the AO, alpha from Fox's roughness) instead of L2.y x AO.
Two scalings of the sky are compared: one constant per frame (the median ratio on rough open ground, as amendment 3) and per
pixel: the pixel's own ambient diffuse light / the map's blurriest level in the normal direction (probe normalisation,
Lagarde & de Rousiers 2014 section 4.9; needs no per-frame constant, follows cover, weather and time of day). Shares and
changes are against the pixel's light before the tone curve at the combine.

R-a v2 (amendment 5), when a third part names an export of the frame's sky-light draw (SSLighting2_SH_SkyLight_Encode_ps
0e9ee951836c5a19, tag _sky): the reflected sky comes from Fox's own sky irradiance map (g_sphericalMaps, equal-area, view
space, x cPSObject[9].zw; the open-sky ambient is that map at the normal, FINDINGS), projected on order-2 SH and deconvolved
to radiance in light-buffer units (bands x 1, 3/2, 4: an open surface under a uniform sky then reads the sky's radiance, as
the ambient does). Predicted k = that radiance / the sky map, (a) per pixel in the mirror direction on rough open ground, (b)
one constant per frame from the upper hemisphere (what a small GPU pass would compute); scored against the measured k.

    python tools/env_ra_predict.py <export>=<fox sun diffuse .f32>=<sky-light export> [...]

A plugin snapshot's 'fox' half (tools/snap_import.py --no-run) works as one argument, with everything above inside it
(the snapshot saves the sun draw's sky map, Fresnel LUT, material table and the combine's specular since 2026-10-23):

    python tools/env_ra_predict.py captures/emu/ref_snap_<time>_fox
"""
import os
import sys

import numpy as np

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from ref_io import Scene  # noqa: E402

LUM = np.array([0.2126, 0.7152, 0.0722])
SUN_PS, COMB_PS = "94ebfbaef8847e35", "b94d5406d4afc98b"
CLASSES = [("ground / rock", {19, 20, 21, 25, 42}), ("foliage", {43}), ("hard surfaces", {100}),
           ("characters + gear", {110, 109, 140, 129, 164, 107, 135, 114, 134, 118}), ("everything", None)]


def scene(ex):
    tex, srv, draw_ps, cbs = {}, {}, {}, {}
    cur = None
    for line in open(os.path.join(ex, "scene.txt")):
        f = line.split()
        if not f:
            continue
        if f[0] == "TEX":
            tex[int(f[1])] = (int(f[2]), int(f[3]), int(f[4]))
        elif f[0] == "DRAW":
            cur = int(f[1])
        elif f[0] == "SHADER" and f[1] == "PS":
            draw_ps[f[2]] = cur
        elif f[0] == "SRV" and f[1] == "PS":
            srv[(cur, int(f[2]))] = int(f[3])
        elif f[0] == "CB" and f[1] == "PS":
            cbs[(cur, int(f[2]))] = f[3]
    return tex, srv, draw_ps, cbs


class Export:
    def __init__(self, ex):
        self.ex = ex
        self.tex, self.srv, ps, self.cbs = scene(ex)
        self.sun, self.comb = ps[SUN_PS], ps[COMB_PS]

    def raw(self, tid, dtype, comps, mip=0):
        fmt, w, h = self.tex[tid]
        w, h = max(w >> mip, 1), max(h >> mip, 1)
        a = np.fromfile(os.path.join(self.ex, "tex_%d_m%d_s0.bin" % (tid, mip)), dtype)
        return a.reshape(h, w, comps) if comps > 1 else a.reshape(h, w)

    def bgra(self, tid):
        b = self.raw(tid, np.uint8, 4).astype(np.float64) / 255.0
        return b[..., [2, 1, 0, 3]]   # -> RGBA

    def cb(self, draw, slot):
        return np.fromfile(os.path.join(self.ex, self.cbs[(draw, slot)]), np.float32).reshape(-1, 4).astype(np.float64)


def bilinear(img, u, v):
    """Linear, clamp, texel centres at (i + 0.5) / size."""
    h, w = img.shape[:2]
    x, y = np.clip(u * w - 0.5, 0, w - 1), np.clip(v * h - 0.5, 0, h - 1)
    x0, y0 = np.floor(x).astype(int), np.floor(y).astype(int)
    x1, y1 = np.minimum(x0 + 1, w - 1), np.minimum(y0 + 1, h - 1)
    ax, ay = (x - x0)[..., None], (y - y0)[..., None]
    return (img[y0, x0] * (1 - ax) * (1 - ay) + img[y0, x1] * ax * (1 - ay) + img[y1, x0] * (1 - ax) * ay
            + img[y1, x1] * ax * ay)


def env_lut(n_nv=32, n_r=32, samples=6000, seed=1):
    """Split-sum (A, B) over (N.V, Fox roughness): GGX, height-uncorrelated Smith (as tools/env_e0_predict.py)."""
    rng = np.random.default_rng(seed)
    A = np.zeros((n_r, n_nv))
    B = np.zeros((n_r, n_nv))
    for j, r in enumerate(np.linspace(0, 1, n_r)):
        n = 2.0 * np.exp(7.6 * (1.0 - r))
        a2 = 2.0 / (n + 2.0)
        for i, nv in enumerate(np.linspace(0.02, 1, n_nv)):
            v = np.array([np.sqrt(1.0 - nv * nv), 0.0, nv])
            u1, u2 = rng.random(samples), rng.random(samples)
            phi = 2.0 * np.pi * u1
            ct = np.sqrt((1.0 - u2) / (1.0 + (a2 - 1.0) * u2))
            st = np.sqrt(1.0 - ct * ct)
            hh = np.stack([st * np.cos(phi), st * np.sin(phi), ct], 1)
            vh = hh @ v
            l = 2.0 * vh[:, None] * hh - v
            nl, nh = l[:, 2], hh[:, 2]
            g1 = lambda x: 2.0 * x / (x + np.sqrt(a2 + (1.0 - a2) * x * x))
            gv = np.where(nl > 0.0, g1(np.maximum(nl, 1e-6)) * g1(nv) * vh / (nh * nv), 0.0)
            fc = (1.0 - vh) ** 5
            A[j, i], B[j, i] = np.mean((1.0 - fc) * gv), np.mean(fc * gv)
    return A, B


def fox_alpha(rough):
    n = 2.0 * np.exp(7.6 * (1.0 - rough))
    return np.sqrt(2.0 / (n + 2.0))


def env_approx(F0, rough, nv):
    """Karis 2014 analytic split sum (UE4 EnvBRDFApprox, 'Physically Based Shading on Mobile'); its roughness = sqrt(alpha)."""
    r = np.sqrt(fox_alpha(rough))
    c0, c1 = np.array([-1.0, -0.0275, -0.572, 0.022]), np.array([1.0, 0.0425, 1.04, -0.04])
    rr = r[..., None] * c0 + c1
    a004 = np.minimum(rr[..., 0] ** 2, np.exp2(-9.28 * nv)) * rr[..., 0] + rr[..., 1]
    return F0 * (-1.04 * a004 + rr[..., 2]) + (1.04 * a004 + rr[..., 3])


def spec_occlusion(nv, ao, rough):
    """Frostbite computeSpecOcclusion (Lagarde & de Rousiers 2014), alpha = Fox's roughness through the lobe match."""
    return np.clip((nv + ao) ** np.exp2(-16.0 * fox_alpha(rough) - 1.0) - 1.0 + ao, 0.0, 1.0)


def sky_lookup(sky, D, rough_lerp):
    """Fox's sky map at direction D (view space, dual paraboloid in the top-left quarter), the two blur levels x 4."""
    cc = -D[..., :2] * 0.96875 * 0.5 + 0.5
    su, sv = cc[..., 0] * 0.25 + np.where(D[..., 2] > 0, 0.25, 0.0), cc[..., 1] * 0.125
    srate = bilinear(sky[..., :2], su, sv) * 4.0
    return srate[..., 0] + rough_lerp * (srate[..., 1] - srate[..., 0]), srate[..., 1]


SKY_ENCODE_PS = "0e9ee951836c5a19"


def sh9(d):
    """Real spherical harmonics, bands 0..2, unit directions (..., 3) -> (..., 9) (order of tools/ref_prepare.py)."""
    x, y, z = d[..., 0], d[..., 1], d[..., 2]
    return np.stack([np.full_like(x, 0.282095), 0.488603 * y, 0.488603 * z, 0.488603 * x, 1.092548 * x * y,
                     1.092548 * y * z, 0.315392 * (3 * z * z - 1), 1.092548 * x * z, 0.546274 * (x * x - y * y)], -1)


class SkyIrradiance:
    """Fox's sky irradiance map at the frame's SkyLight_Encode draw, and the sky radiance it implies (order-2 SH)."""

    @staticmethod
    def from_rdc(sky_dir):
        x = Export.__new__(Export)
        x.ex = sky_dir
        x.tex, x.srv, ps, x.cbs = scene(sky_dir)
        eid = ps[SKY_ENCODE_PS]
        # m_localParam[0].zw = cPSObject b5 + 144 (row 9)
        return SkyIrradiance(x.raw(x.srv[(eid, 3)], np.float16, 4).astype(np.float64)[..., :3], x.cb(eid, 5)[9, 2:4])

    def __init__(self, sky_map, scale):
        self.map = sky_map
        self.scale = scale
        k = 4096
        i = np.arange(k) + 0.5
        zz = 1 - 2 * i / k
        ph = np.pi * (1.0 + 5.0 ** 0.5) * i
        dirs = np.stack([np.sqrt(1 - zz * zz) * np.cos(ph), np.sqrt(1 - zz * zz) * np.sin(ph), zz], -1)
        e = self.lookup(dirs)
        basis = sh9(dirs)
        self.e_sh = (4.0 * np.pi / k) * basis.T @ e                                    # (9, 3), map units
        self.l_sh = self.e_sh * np.array([1.0] + [1.5] * 3 + [4.0] * 5)[:, None]          # radiance, light-buffer units
        self.fit_err = np.mean(np.abs((basis @ self.e_sh).sum(-1) - e.sum(-1)) / np.maximum(e.sum(-1), 1e-9))

    def lookup(self, d):
        """The map at view-space unit directions d (..., 3): equal-area, bilinear wrap (SkyLight_Encode's own lookup)."""
        r = np.sqrt(np.clip(0.5 * d[..., 2] + 0.5, 0, 1))
        l = np.linalg.norm(d[..., :2], axis=-1)
        dxy = np.where(l[..., None] > 1e-6, d[..., :2] / np.maximum(l, 1e-6)[..., None], np.array([1.0, 0.0]))
        u = (-dxy[..., 0] * r * 0.40625 + 0.5) * self.scale[0]
        v = (-dxy[..., 1] * r * 0.40625 + 0.5) * self.scale[1]
        kh, kw = self.map.shape[:2]
        fx, fy = u * kw - 0.5, v * kh - 0.5
        x0, y0 = np.floor(fx).astype(int), np.floor(fy).astype(int)
        ax, ay = (fx - x0)[..., None], (fy - y0)[..., None]
        g = lambda yy, xx: self.map[yy % kh, xx % kw]
        return (g(y0, x0) * (1 - ax) * (1 - ay) + g(y0, x0 + 1) * ax * (1 - ay) + g(y0 + 1, x0) * (1 - ax) * ay +
                g(y0 + 1, x0 + 1) * ax * ay)

    def radiance(self, d):
        return np.maximum(sh9(d) @ self.l_sh, 0.0)


def load_rdc(ex_dir, diff_f32, sky_dir=None):
    """A frame from RenderDoc exports: the near sun + combine export, the emulator's Fox sun diffuse, the sky-light export."""
    x = Export(ex_dir)
    fr = {"name": os.path.basename(ex_dir.rstrip("/\\")), "sc": x.cb(x.sun, 2), "lt": x.cb(x.sun, 3),
          "nrm": x.bgra(x.srv[(x.sun, 0)]), "spec": x.bgra(x.srv[(x.sun, 1)]),
          "depth": x.raw(x.srv[(x.sun, 2)], np.float32, 2)[..., 0], "lut1": x.bgra(x.srv[(x.sun, 9)]),
          "mat": x.bgra(x.srv[(x.sun, 10)]), "sky": x.raw(x.srv[(x.sun, 15)], np.float16, 4).astype(np.float64),
          "scc": x.cb(x.comb, 2)}
    alb = x.bgra(x.srv[(x.comb, 8)])[..., :3]
    fr["alb"] = np.where(alb <= 0.04045, alb / 12.92, ((alb + 0.055) / 1.055) ** 2.4)
    fr["dl"] = x.raw(x.srv[(x.comb, 9)], np.float16, 4).astype(np.float64)[..., :3]
    fr["sl"] = x.raw(x.srv[(x.comb, 10)], np.float16, 4).astype(np.float64)[..., :3]
    ao_id = x.srv[(x.comb, 13)]
    if x.tex[ao_id][0] == 60:   # R8 (the game's SSAO chain)
        fr["ao"] = x.raw(ao_id, np.uint8, 1).astype(np.float64) / 255.0
    else:                       # some sessions bind a BGRA8 target there; the shader reads .x
        fr["ao"] = x.bgra(ao_id)[..., 0]
    H, W = fr["depth"].shape
    sun_diff = np.fromfile(diff_f32, np.float32)[2:].reshape(H, W, 4)[..., :3].astype(np.float64)
    fr["sun_diff"] = np.minimum(sun_diff, fr["dl"])
    fr["irr"] = SkyIrradiance.from_rdc(sky_dir) if sky_dir else None
    return fr


def load_snap(folder):
    """A frame from a plugin snapshot (mgsvcs_snapshot.h, its 'fox' half: the game with every effect off). Needs the sun
    draw's t9 / t10 / t15 and the combine's t10, saved since 2026-10-23. The sun's diffuse = the final diffuse light minus the
    light buffer after Fox's ambient upsample (lamps drawn before the sun then count as sun: fine by day, not at night)."""
    s = Scene(folder)
    sun, comb, enc = s.event("SUN"), s.event("COMBINE"), s.event("SKY_ENCODE")
    missing = [n for n, e, t in (("sun t9", sun, 9), ("sun t10", sun, 10), ("sun t15", sun, 15), ("combine t10", comb, 10))
               if t not in s.srvs.get(e, {})]
    if missing or s.event("UPSAMPLE") is None or enc is None:
        raise SystemExit("%s: snapshot without %s (taken before the 2026-10-23 snapshot extension, or the sun drew "
                         "without its sky term)" % (folder, ", ".join(missing) or "the ambient / sky-light events"))
    f64 = lambda a: np.asarray(a, np.float64)
    fr = {"name": os.path.basename(folder.rstrip("/\\")), "sc": f64(s.cb(sun, "cPSScene")), "lt": f64(s.cb(sun, "cPSLight")),
          "nrm": f64(s.srv_texture(sun, 0)), "spec": f64(s.srv_texture(sun, 1)),
          "depth": f64(s.srv_texture(comb, 11)[..., 0]), "lut1": f64(s.srv_texture(sun, 9)),
          "mat": f64(s.srv_texture(sun, 10)), "sky": f64(s.srv_texture(sun, 15)), "scc": f64(s.cb(comb, "cPSScene")),
          "alb": f64(s.srv_texture(comb, 8)[..., :3]), "dl": f64(s.srv_texture(comb, 9)[..., :3]),
          "sl": f64(s.srv_texture(comb, 10)[..., :3]), "ao": f64(s.srv_texture(comb, 13)[..., 0])}
    amb = f64(s.rt("UPSAMPLE")[..., :3])
    fr["sun_diff"] = np.clip(fr["dl"] - amb, 0, None)
    fr["irr"] = SkyIrradiance(f64(s.srv_texture(enc, 3)[..., :3]), f64(s.cb(enc, "cPSObject"))[9, 2:4])
    return fr


def run(fr, A, B, rows):
    name, sc, lt = fr["name"], fr["sc"], fr["lt"]
    nrm, spec, depth, lut1, mat, sky = fr["nrm"], fr["spec"], fr["depth"], fr["lut1"], fr["mat"], fr["sky"]
    H, W = depth.shape
    rough, smap, midx = spec[..., 0], spec[..., 1], spec[..., 2]
    idx = np.rint(midx * 255).astype(int)
    m1, m0 = mat[0][np.minimum((midx * 256).astype(int), 255)], mat[1][np.minimum((midx * 256).astype(int), 255)]
    spec_col, F0, aniso = m1[..., :3], m0[..., 0], m0[..., 3]
    nxy = nrm[..., :2] * 2 - 1
    nz = 2 * nrm[..., 2] ** 2 - 1
    omz = 1 - nz * nz
    N = np.dstack([omz[..., None] * nxy / np.sqrt(np.maximum((nxy ** 2).sum(-1) * omz, 1e-20))[..., None], nz])
    yy, xx = np.mgrid[0:H, 0:W]
    ndc = np.dstack([(xx + 0.5) / W * 2 - 1, 1 - (yy + 0.5) / H * 2])
    proj = sc[21]
    vz = proj[2] / (depth - proj[3])
    vp = np.dstack([(ndc - sc[28, :2]) * proj[:2] * vz[..., None], vz])
    E = vp / np.linalg.norm(vp, axis=-1, keepdims=True)
    geo = depth > 0
    R = E - 2 * (E * N).sum(-1, keepdims=True) * N
    nv = np.clip((-E * N).sum(-1), 0, 1)
    rsky = np.clip(rough * 1.428 - 0.3, 0, 1)
    sky_r, _ = sky_lookup(sky, R, rsky)
    _, sky_n = sky_lookup(sky, N, rsky)
    tint = lt[3, :3]
    sky_ref = sky_r[..., None] * tint
    fres = bilinear(lut1, nv, np.maximum(F0, lt[2, 2]))[..., 0]
    env_fox = spec_col * (smap * fres * (1 - rough) * 0.5)[..., None] * sky_ref * lt[2, 1]   # x max(shadow, L2.x) = 1

    # the combine's inputs
    alb, dl, sl, ao, sun_diff = fr["alb"], fr["dl"], fr["sl"], fr["ao"], fr["sun_diff"]
    amb = np.maximum(dl - sun_diff, 0)
    # today, with the light split (contact shadows' path): spec x AO, sun diffuse not AO'd
    today = (ao[..., None] * sl + (sun_diff + ao[..., None] * amb) * alb) @ LUM

    # R-a: split-sum reflectance on the same sky; hair / anisotropic keeps Fox's weight
    ABl = bilinear(np.dstack([A, B]), ((np.clip(nv, 0.02, 1) - 0.02) / 0.98 * 31 + 0.5) / 32, (rough * 31 + 0.5) / 32)
    refl = smap * (F0 * ABl[..., 0] + ABl[..., 1])
    refl_ap = smap * env_approx(F0, rough, nv)
    keep_fox = aniso >= 0.02
    so = spec_occlusion(nv, ao, rough)
    up = geo & np.isin(idx, [19, 20, 21, 25, 42]) & (rough > 0.85)
    k_frame = np.median((amb @ LUM)[up] / np.maximum((sky_ref @ LUM)[up], 1e-9)) if up.sum() > 2000 else np.nan
    norm_px = np.clip((amb @ LUM) / np.maximum(sky_n * (tint @ LUM), 1e-6), 0, 4.0)   # per-pixel probe normalisation
    variants = {}
    for vname, scale in (("R-a, one k per frame", k_frame), ("R-a, per pixel", norm_px)):
        env = spec_col * (refl * scale)[..., None] * sky_ref
        env = np.where(keep_fox[..., None], env_fox, env)
        variants[vname] = env
    env_ap = np.where(keep_fox[..., None], env_fox, spec_col * (refl_ap * norm_px)[..., None] * sky_ref)

    print("\n== %s (%dx%d): L2 = %s, tint %s, AO mean %.2f" % (name, W, H, np.round(lt[2], 3), np.round(tint, 3),
                                                              ao[geo].mean()))
    print("   sky map vs the ambient on rough open ground: one k = %.4f (map %.1fx the ambient's sky; Fox shows it at "
          "x L2.y = %.2fx); per-pixel scale median %.4f, p10 %.4f, p90 %.4f" % (
              k_frame, 1 / k_frame if k_frame > 0 else np.nan, lt[2, 1] / k_frame if k_frame > 0 else np.nan,
              np.median(norm_px[up]) if up.sum() else np.nan, np.percentile(norm_px[geo], 10),
              np.percentile(norm_px[geo], 90)))
    a, b = (spec_col * refl[..., None])[geo] @ LUM, (spec_col * refl_ap[..., None])[geo] @ LUM
    print("   analytic split sum (Karis 2014) vs the LUT: mean %.5f vs %.5f, median |rel| %.3f, p95 |rel| %.3f" % (
        b.mean(), a.mean(), np.median(np.abs(b - a) / np.maximum(a, 1e-6)),
        np.percentile(np.abs(b - a) / np.maximum(a, 1e-6), 95)))
    L = lt[0, :3]
    ndl = (N * L).sum(-1)
    lc = sc[23, 2] * lt[1, :3]
    sunlit = (sun_diff @ LUM) > 0.3 * np.clip(ndl, 0, 1) * (lc @ LUM)
    ao_today = ao * lt[2, 1]
    print("   %-18s %-5s %6s | %-15s | %-27s | %-27s | %s" % (
        "class", "light", "pixels", "Fox today share", "R-a one k: share / change", "R-a per pixel: share / change",
        "SO vs AO x L2.y"))
    for cname, ids in CLASSES:
        m = geo & (np.isin(idx, list(ids)) if ids else True)
        for lab, mm in (("sun", m & sunlit), ("shade", m & ~sunlit)):
            if mm.sum() < 2000:
                continue
            t = np.maximum(today[mm], 1e-6)
            fox_on = (ao[..., None] * env_fox)[mm] @ LUM
            cells = ["%5.1f %% (p95 %4.0f)" % (100 * (fox_on / t).mean(), 100 * np.percentile(fox_on / t, 95))]
            for vname in ("R-a, one k per frame", "R-a, per pixel"):
                new = (so[..., None] * variants[vname])[mm] @ LUM
                t2 = np.maximum(t - fox_on + new, 1e-6)
                chg = (t2 - t) / t
                cells.append("%5.1f %% / %+5.1f %% (p5 %+4.0f)" % (100 * (new / t2).mean(), 100 * chg.mean(),
                                                                  100 * np.percentile(chg, 5)))
                rows.append((name, cname, lab, vname, mm.sum(), chg.mean(), (fox_on / t).mean(), (new / t2).mean()))
            print("   %-18s %-5s %5.1f%% | %-15s | %-27s | %-27s | %.2f vs %.2f" % (
                cname, lab, 100 * mm.sum() / geo.sum(), cells[0], cells[1], cells[2], so[mm].mean(), ao_today[mm].mean()))
    new_px = (so[..., None] * variants["R-a, per pixel"]) @ LUM
    new_ap = (so[..., None] * env_ap) @ LUM
    print("   per pixel, analytic split sum instead of the LUT: on-screen reflection mean %.5f vs %.5f (%+.1f %%)" % (
        new_ap[geo].mean(), new_px[geo].mean(), 100 * (new_ap[geo].mean() / max(new_px[geo].mean(), 1e-12) - 1)))
    if fr["irr"] is None:
        return

    # R-a v2: the reflected sky from Fox's own sky irradiance map
    sk = fr["irr"]
    scc = fr["scc"]
    inv_ok = np.allclose(scc[8:11, 3], scc[20, :3], atol=0.05)
    up_v = scc[9, :3] / np.linalg.norm(scc[9, :3])   # world up in view space (rows 8..10 = camera -> world)
    m_n = sk.lookup(N)
    open_amb = np.median((amb @ LUM)[up] / np.maximum((m_n @ LUM)[up], 1e-9)) if up.sum() > 2000 else np.nan
    Lr = sk.radiance(R)
    k_px = np.median((Lr @ LUM)[up] / np.maximum((sky_ref @ LUM)[up], 1e-9)) if up.sum() > 2000 else np.nan
    k = 4096
    i = np.arange(k) + 0.5
    zz = 1 - 2 * i / k
    ph = np.pi * (1.0 + 5.0 ** 0.5) * i
    dirs = np.stack([np.sqrt(1 - zz * zz) * np.cos(ph), np.sqrt(1 - zz * zz) * np.sin(ph), zz], -1)
    hemi = dirs[dirs @ up_v > 0.0]
    _, s_y = sky_lookup(sky, hemi, 1.0)
    k_hemi = np.mean(sk.radiance(hemi) @ LUM) / max(np.mean(s_y * (tint @ LUM)), 1e-12)
    # irradiance against irradiance, no deconvolution: the sky map's light on flat open ground (cosine-weighted over the
    # upper hemisphere, / pi = the light-buffer unit) against Fox's irradiance map at world up (= the ambient there)
    s_all, _ = sky_lookup(sky, dirs, 1.0)
    cos_up = np.maximum(dirs @ up_v, 0.0)
    e_skymap = (4.0 * np.pi / len(dirs)) * np.sum(s_all * (tint @ LUM) * cos_up) / np.pi
    k_e = (sk.lookup(up_v[None, :])[0] @ LUM) / max(e_skymap, 1e-12)
    # the low sky only (what rough ground and side-facing surfaces mostly reflect): elevation bands
    el = np.degrees(np.arcsin(np.clip(dirs @ up_v, -1, 1)))
    k_band = {}
    for lo, hi in ((0, 30), (0, 45), (10, 40)):
        bd = dirs[(el > lo) & (el <= hi)]
        _, b_y = sky_lookup(sky, bd, 1.0)
        k_band[(lo, hi)] = np.mean(sk.radiance(bd) @ LUM) / max(np.mean(b_y * (tint @ LUM)), 1e-12)
    print("   k from the low sky (radiance / sky map, elevation band): %s" % ", ".join(
        "%d-%d deg %.4f = %.2fx" % (lo, hi, v, v / k_frame if k_frame > 0 else np.nan) for (lo, hi), v in k_band.items()))
    print("   R-a v2: rows 8..10 = camera -> world: %s; SH fit error of the irradiance map %.1f %%; ambient / irradiance map "
          "at the normal on rough open ground %.3f (1 = open sky)" % (inv_ok, 100 * sk.fit_err, open_amb))
    print("   k measured %.4f | predicted from the irradiance map: per pixel (mirror direction) %.4f = %.2fx, one constant "
          "(upper hemisphere) %.4f = %.2fx, irradiance at up %.4f = %.2fx" % (
              k_frame, k_px, k_px / k_frame if k_frame > 0 else np.nan, k_hemi, k_hemi / k_frame if k_frame > 0 else np.nan,
              k_e, k_e / k_frame if k_frame > 0 else np.nan))
    rows.append((name, "k", "", "v2", 0, k_frame, k_px, k_hemi, k_e))
    env_v2 = np.where(keep_fox[..., None], env_fox, spec_col * refl[..., None] * Lr)
    env_v2b = np.where(keep_fox[..., None], env_fox, spec_col * (refl * k_hemi)[..., None] * sky_ref)
    # cover: how much of the open-sky ambient this pixel gets (Fox's probes and sky mask replace the sky term under cover);
    # the pixel's ambient / the irradiance map's SH at the normal, at most 1 (lamps drawn into the same buffer do not count)
    e_n = np.maximum(sh9(N) @ sk.e_sh, 1e-6)
    cover = np.clip((amb @ LUM) / np.maximum(e_n @ LUM, 1e-6), 0.0, 1.0)
    env_v2c = np.where(keep_fox[..., None], env_fox, spec_col * (refl * cover)[..., None] * Lr)
    env_v2e = np.where(keep_fox[..., None], env_fox, spec_col * (refl * k_e)[..., None] * sky_ref)
    env_v2f = np.where(keep_fox[..., None], env_fox, spec_col * (refl * k_band[(0, 45)])[..., None] * sky_ref)
    print("   cover (ambient / open-sky irradiance at the normal, max 1): mean %.2f, open rough ground %.2f, characters %.2f" % (
        cover[geo].mean(), cover[up].mean() if up.sum() else np.nan,
        cover[geo & np.isin(idx, list(CLASSES[3][1]))].mean()))
    print("   %-18s %-5s %6s | %-15s | %-27s | %-27s | %-27s | %-27s | %-27s" % (
        "class", "light", "pixels", "Fox today share", "v2 SH radiance: share / chg", "v2 map x one k: share / chg",
        "v2 SH x cover: share / chg", "v2 map x k at up: share / chg", "v2 map x k 0-45: share / chg"))
    for cname, ids in CLASSES:
        m = geo & (np.isin(idx, list(ids)) if ids else True)
        for lab, mm in (("sun", m & sunlit), ("shade", m & ~sunlit)):
            if mm.sum() < 2000:
                continue
            t = np.maximum(today[mm], 1e-6)
            fox_on = (ao[..., None] * env_fox)[mm] @ LUM
            cells = ["%5.1f %% (p95 %4.0f)" % (100 * (fox_on / t).mean(), 100 * np.percentile(fox_on / t, 95))]
            for vname, env in (("v2 SH radiance", env_v2), ("v2 map x one k", env_v2b), ("v2 SH x cover", env_v2c),
                               ("v2 map x k at up", env_v2e), ("v2 map x k 0-45", env_v2f)):
                new = (so[..., None] * env)[mm] @ LUM
                t2 = np.maximum(t - fox_on + new, 1e-6)
                chg = (t2 - t) / t
                cells.append("%5.1f %% / %+5.1f %% (p5 %+4.0f)" % (100 * (new / t2).mean(), 100 * chg.mean(),
                                                                  100 * np.percentile(chg, 5)))
                rows.append((name, cname, lab, vname, mm.sum(), chg.mean(), (fox_on / t).mean(), (new / t2).mean()))
            print("   %-18s %-5s %5.1f%% | %-15s | %-27s | %-27s | %-27s | %-27s | %-27s" % (
                cname, lab, 100 * mm.sum() / geo.sum(), *cells))
    col_fox = (env_fox[geo]).mean(0)
    col_v2 = (env_v2[geo]).mean(0)
    print("   reflected colour (mean rgb / its luminance): Fox %s, v2 SH radiance %s" % (
        np.round(col_fox / max(col_fox @ LUM, 1e-12), 2), np.round(col_v2 / max(col_v2 @ LUM, 1e-12), 2)))


def main():
    A, B = env_lut()
    rows = []
    for arg in sys.argv[1:]:
        parts = arg.split("=")
        if len(parts) == 1:
            fr = load_snap(parts[0])
        else:
            fr = load_rdc(parts[0], os.path.expandvars(parts[1]), parts[2] if len(parts) > 2 else None)
        run(fr, A, B, rows)
    krows = [r for r in rows if r[1] == "k"]
    if krows:
        print("\nR-a v2 gate (amendment 5): predicted k within +-25 % of the measured k:")
        for r in krows:
            ok = lambda p: ("PASS" if abs(p / r[5] - 1) <= 0.25 else "MISS") if r[5] > 0 else "n/a "
            print("   %-24s measured %.4f | per pixel %.4f (%+5.0f %%) %s | one constant %.4f (%+5.0f %%) %s | "
                  "irradiance at up %.4f (%+5.0f %%) %s" % (
                      r[0], r[5], r[6], 100 * (r[6] / r[5] - 1), ok(r[6]), r[7], 100 * (r[7] / r[5] - 1), ok(r[7]),
                      r[8], 100 * (r[8] / r[5] - 1), ok(r[8])))
    print("\nGo / no-go (ADR-0057 E0 gate: > 2 % mean change on shaded ground or > 5 % on characters), per scene:")
    for vname in ("R-a, one k per frame", "R-a, per pixel", "v2 SH radiance", "v2 map x one k", "v2 SH x cover",
                  "v2 map x k at up", "v2 map x k 0-45"):
        for scn in sorted({r[0] for r in rows}):
            got = {(r[1], r[2]): r for r in rows if r[0] == scn and r[3] == vname}
            g, c = got.get(("ground / rock", "shade")), got.get(("characters + gear", "shade"))
            print("   %-21s %-24s shaded ground %s, characters in shade %s" % (
                vname, scn, ("%+5.1f %%" % (100 * g[5])) if g else "  n/a ", ("%+5.1f %%" % (100 * c[5])) if c else "  n/a "))


if __name__ == "__main__":
    main()
