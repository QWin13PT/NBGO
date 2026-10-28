"""ADR-0057 E0 (2026-10-23): what E1 (environment-BRDF weight) and E3 (diffuse energy) would change, per material class,
on an exported near sun draw + combine + SSR (tools/rdc_export_draws.py), offline.

    python tools/env_e0_predict.py . captures/emu/phase2a_field_exhigh_e0 %TEMP%/mgsvcs_sun_emu

Inputs: the export of draws 13203 (near sun, ES), 13288 (combine), 13719 (SSR) of captures/inbox/phase2a_field_exhigh.rdc
(MGSVCS_EIDS=13203,13288,13719 MGSVCS_EMU_TAG=_e0, tools/rdc_export_draws.py), and tests/emu/run_sun_emu.bat on it twice
(EMU_SUN_MODE=0, EMU_SUN_ES=1 then 0; outputs renamed e0_es<1|0>_<fox|ours>_<diff|spec>.f32). Draw numbers are this capture's.

Fox's sky reflection is rebuilt per pixel from the sun draw's own inputs (G-buffer, material table, Fresnel LUT, sky map,
cPSLight) exactly as sun_light_ps.hlsl's ES branch, and checked against the sun emulator (Fox's DXBC with the term minus our
copy without it). E1 swaps Fox's weight fres(N.V, max(F0, L2.z)) x (1 - r) / 2 for the split sum F0 A + B (GGX, Fox's
lobe width: alpha^2 = 2 / (n + 2), n = 2 exp(7.6 (1 - r))), same reflected light, same occlusion (L2). E3 takes the added
reflectance out of the non-sun diffuse. Changes are relative to the pixel's light before the tone curve at the combine:
albedo x diffuse light + specular light.
"""
import os
import sys

import numpy as np

repo, ex, emu = sys.argv[1], sys.argv[2], sys.argv[3]
LUM = np.array([0.2126, 0.7152, 0.0722])
SUN, COMB, SSR = 13203, 13288, 13719


def scene():
    tex, srv = {}, {}
    cur = None
    for line in open(os.path.join(ex, "scene.txt")):
        f = line.split()
        if not f:
            continue
        if f[0] == "TEX":
            tex[int(f[1])] = (int(f[2]), int(f[3]), int(f[4]))
        elif f[0] == "DRAW":
            cur = int(f[1])
        elif f[0] == "SRV" and f[1] == "PS":
            srv[(cur, int(f[2]))] = int(f[3])
    return tex, srv


TEX, SRV = scene()


def raw(tid, dtype, comps, mip=0):
    fmt, w, h = TEX[tid]
    w, h = max(w >> mip, 1), max(h >> mip, 1)
    a = np.fromfile(os.path.join(ex, "tex_%d_m%d_s0.bin" % (tid, mip)), dtype)
    return a.reshape(h, w, comps) if comps > 1 else a.reshape(h, w)


def bgra(tid, mip=0):
    b = raw(tid, np.uint8, 4, mip).astype(np.float64) / 255.0
    return b[..., [2, 1, 0, 3]]   # -> RGBA


def bilinear(img, u, v):
    """Linear, clamp, texel centres at (i + 0.5) / size."""
    h, w = img.shape[:2]
    x, y = np.clip(u * w - 0.5, 0, w - 1), np.clip(v * h - 0.5, 0, h - 1)
    x0, y0 = np.floor(x).astype(int), np.floor(y).astype(int)
    x1, y1 = np.minimum(x0 + 1, w - 1), np.minimum(y0 + 1, h - 1)
    ax, ay = (x - x0)[..., None], (y - y0)[..., None]
    return (img[y0, x0] * (1 - ax) * (1 - ay) + img[y0, x1] * ax * (1 - ay) + img[y1, x0] * (1 - ax) * ay
            + img[y1, x1] * ax * ay)


def cb(name):
    return np.fromfile(os.path.join(ex, name), np.float32).reshape(-1, 4).astype(np.float64)


def env_lut(n_nv=32, n_r=32, samples=6000, seed=1):
    """Split-sum (A, B) over (N.V, Fox roughness): GGX, height-uncorrelated Smith (tools/env_brdf_vs_fox.py)."""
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


def main():
    sc, lt = cb("cb_%d_PS_2.bin" % SUN), cb("cb_%d_PS_3.bin" % SUN)
    nrm = bgra(SRV[(SUN, 0)])
    spec = bgra(SRV[(SUN, 1)])
    depth = raw(SRV[(SUN, 2)], np.float32, 2)[..., 0]
    lut1 = bgra(SRV[(SUN, 9)])
    mat = bgra(SRV[(SUN, 10)])
    sky = raw(SRV[(SUN, 15)], np.float16, 4).astype(np.float64)
    H, W = depth.shape
    rough, smap, midx = spec[..., 0], spec[..., 1], spec[..., 2]
    idx = np.rint(midx * 255).astype(int)
    m1, m0 = mat[0][np.minimum((midx * 256).astype(int), 255)], mat[1][np.minimum((midx * 256).astype(int), 255)]
    spec_col, F0 = m1[..., :3], m0[..., 0]
    # normal (view space)
    nxy = nrm[..., :2] * 2 - 1
    nz = 2 * nrm[..., 2] ** 2 - 1
    omz = 1 - nz * nz
    N2 = omz[..., None] * nxy / np.sqrt(np.maximum((nxy ** 2).sum(-1) * omz, 1e-20))[..., None]
    N = np.dstack([N2, nz])
    # view position
    yy, xx = np.mgrid[0:H, 0:W]
    ndc = np.dstack([(xx + 0.5) / W * 2 - 1, 1 - (yy + 0.5) / H * 2])
    screen = ndc - sc[28, :2]
    proj = sc[21]
    vz = proj[2] / (depth - proj[3])
    vp = np.dstack([screen * proj[:2] * vz[..., None], vz])
    E = vp / np.linalg.norm(vp, axis=-1, keepdims=True)
    geo = depth > 0   # Fox: reversed depth? checked below by the emulator match
    # Fox's ES term
    R = E - 2 * (E * N).sum(-1, keepdims=True) * N
    EH = np.clip((-E * N).sum(-1), 0, 1)
    fres = bilinear(lut1, EH, np.maximum(F0, lt[2, 2]))[..., 0]
    cc = -R[..., :2] * 0.96875 * 0.5 + 0.5
    su, sv = cc[..., 0] * 0.25 + np.where(R[..., 2] > 0, 0.25, 0.0), cc[..., 1] * 0.125
    srate = bilinear(sky[..., :2], su, sv) * 4.0
    rsky = np.clip(rough * 1.428 - 0.3, 0, 1)
    sky_ref = (srate[..., 0] + rsky * (srate[..., 1] - srate[..., 0]))[..., None] * lt[3, :3]
    env_rate = lt[2, 1]   # max(shadow, L2.x) x L2.y, L2.x = 1 in every capture
    fox_w = smap * fres * (1 - rough) * 0.5
    env_fox = spec_col * (fox_w[..., None] * sky_ref) * env_rate

    def emu_img(n):
        return np.fromfile(os.path.join(emu, n), np.float32)[2:].reshape(H, W, 4)[..., :3].astype(np.float64)
    env_emu = emu_img("e0_es0_fox_spec.f32") - emu_img("e0_es0_ours_spec.f32")
    sun_diff = emu_img("e0_es1_fox_diff.f32")
    a, b = env_fox[geo] @ LUM, env_emu[geo] @ LUM
    print("check: Fox's sky reflection rebuilt vs the emulator: mean %.5f vs %.5f, corr %.4f, median |rel| %.4f" % (
        a.mean(), b.mean(), np.corrcoef(a, b)[0, 1], np.median(np.abs(a - b) / np.maximum(b, 1e-6))))
    print("constants: cPSLight[2] %s, cPSLight[3] %s" % (np.round(lt[2], 3), np.round(lt[3], 3)))

    # E1
    A, B = env_lut()
    nv = np.clip(EH, 0.02, 1)
    ab_u, ab_v = (nv - 0.02) / 0.98, rough
    AB = bilinear(np.dstack([A, B]), (ab_u * 31 + 0.5) / 32, (ab_v * 31 + 0.5) / 32)
    e1_w = smap * (F0 * AB[..., 0] + AB[..., 1])
    env_e1 = spec_col * (e1_w[..., None] * sky_ref) * env_rate
    e1_w21 = smap * (np.maximum(F0, lt[2, 2]) * AB[..., 0] + AB[..., 1])
    env_e1f = spec_col * (e1_w21[..., None] * sky_ref) * env_rate

    # the combine's light
    alb = bgra(SRV[(COMB, 8)])[..., :3]
    alb = np.where(alb <= 0.04045, alb / 12.92, ((alb + 0.055) / 1.055) ** 2.4)
    dl = raw(SRV[(COMB, 9)], np.float16, 4).astype(np.float64)[..., :3]
    sl = raw(SRV[(COMB, 10)], np.float16, 4).astype(np.float64)[..., :3]
    total = (alb * dl + sl) @ LUM
    amb_diff = np.maximum(dl - sun_diff, 0)
    e_spec = (spec_col * e1_w[..., None]) @ LUM
    d_e1 = (env_e1 - env_fox) @ LUM
    d_e3 = -(e_spec[..., None] * alb * amb_diff) @ LUM
    lc = sc[23, 2] * lt[1, :3]
    L = lt[0, :3]
    ndl = (N * L).sum(-1)
    sunlit = (sun_diff @ LUM) > 0.3 * np.clip(ndl, 0, 1) * (lc @ LUM)
    classes = [("ground / rock", {19, 20, 21, 25, 42}), ("foliage", {43}), ("hard surfaces", {100}),
               ("characters + gear", {110, 109, 140, 129, 164, 107, 135, 114, 134, 118}), ("everything", None)]
    print("\n%-18s %-6s %6s | %-24s | %-24s | %-24s | %s" % ("class", "light", "pixels", "E1 change mean / p95",
                                                             "E1 (F0 floor 0.21)", "E1 + E3 mean / p95",
                                                             "Fox keeps of E1 (median)"))
    for name, ids in classes:
        m = geo & (np.isin(idx, list(ids)) if ids else True)
        for lab, mm in (("sun", m & sunlit), ("shade", m & ~sunlit)):
            if mm.sum() < 2000:
                continue
            t = np.maximum(total[mm], 1e-6)
            r1 = d_e1[mm] / t
            r1f = ((env_e1f - env_fox) @ LUM)[mm] / t
            r13 = (d_e1[mm] + d_e3[mm]) / t
            keep = (env_fox @ LUM)[mm] / np.maximum((env_e1 @ LUM)[mm], 1e-9)
            print("%-18s %-6s %5.1f%% | %+6.1f %% / %+6.1f %%       | %+6.1f %% / %+6.1f %%       | %+6.1f %% / %+6.1f %%       | %.2f" % (
                name, lab, 100 * mm.sum() / geo.sum(), 100 * r1.mean(), 100 * np.percentile(r1, 95),
                100 * r1f.mean(), 100 * np.percentile(r1f, 95), 100 * r13.mean(), 100 * np.percentile(r13, 95),
                np.median(keep)))
    share = (env_fox @ LUM)[geo] / np.maximum(total[geo], 1e-6)
    print("\nFox's sky reflection as a share of the light today: mean %.2f %%, p95 %.2f %%" % (100 * share.mean(),
                                                                                         100 * np.percentile(share, 95)))
    # SSR
    lp = cb("cb_%d_PS_5.bin" % SSR)[9 + 3]
    ssr_mat = bgra(SRV[(SSR, 2)])
    mip = np.clip(ssr_mat[..., 0] + lp[1], 0, 1) * 5.0
    alpha = np.zeros((H, W))
    for k in range(5):
        try:
            am = raw(SRV[(SSR, 1)], np.uint8, 4, k)[..., 3].astype(np.float64) / 255.0
        except (FileNotFoundError, ValueError):
            break
        sel = np.rint(np.minimum(mip, 4)) == k
        alpha[sel] = bilinear(am[..., None], (xx[sel] + 0.5) / W, (yy[sel] + 0.5) / H)[..., 0]
    w = ssr_mat[..., 1] * alpha * lp[0]
    for name, ids in classes[:4]:
        m = geo & np.isin(idx, list(ids))
        print("  SSR weight on %-18s mean %.4f, pixels > 0.05: %.1f %%; E1 reflectance (no light) mean %.4f, Fox %.4f" % (
            name, w[m].mean(), 100 * (w[m] > 0.05).mean(), (spec_col * e1_w[..., None])[m].mean(),
            (spec_col * fox_w[..., None])[m].mean()))
    # the sky map's scale: on rough ground open to the sky, its radiance vs the ambient light / pi at the same pixel
    up = geo & np.isin(idx, [19, 20, 21, 25, 42]) & (rough > 0.85)
    ratio = (sky_ref @ LUM)[up] / np.maximum((amb_diff @ LUM)[up] / np.pi, 1e-9)
    print("sky map scale: on rough ground the reflected sky radiance / (ambient diffuse light / pi): median %.2f (p25 %.2f, "
          "p75 %.2f); 1 = the same sky as the ambient" % (np.median(ratio), np.percentile(ratio, 25),
                                                          np.percentile(ratio, 75)))
    print("SSR (LocalReflectionAddBuffer): localParam[3] %s; weight = specMap x hit x %.3f: pixels > 0.05: %.1f %%, "
          "mean %.4f, p99 %.3f" % (np.round(lp, 3), lp[0], 100 * (w[geo] > 0.05).mean(), w[geo].mean(),
                                   np.percentile(w[geo], 99)))
    lit_up = up & sunlit & (ndl > 0.6)
    print("units: exposure cPSScene[23].z %.5f; sun colour x exposure lum %.4f; on rough ground: sun diffuse / N.L median %.4f "
          "(lit, N.L > 0.6), ambient diffuse median %.4f, ambient / sun %.3f; reflected sky radiance median %.4f; "
          "sky map raw .xy medians %.4f %.4f" % (
              sc[23, 2], lc @ LUM, np.median((sun_diff @ LUM)[lit_up] / ndl[lit_up]), np.median((amb_diff @ LUM)[up]),
              np.median((amb_diff @ LUM)[up]) / np.median((sun_diff @ LUM)[lit_up] / ndl[lit_up]),
              np.median((sky_ref @ LUM)[up]), np.median(srate[..., 0][up] / 4), np.median(srate[..., 1][up] / 4)))
    print("sky map texture: .x range %.4f..%.4f, .y range %.4f..%.4f (top-left 64 x 32 used)" % (
        sky[:32, :64, 0].min(), sky[:32, :64, 0].max(), sky[:32, :64, 1].min(), sky[:32, :64, 1].max()))
    # E1 with the reflected sky made consistent with the game's own ambient: scale the map so that on rough open ground its
    # radiance equals the ambient diffuse light (Fox: outgoing = albedo x light buffer, so an open surface's buffer = the
    # sky radiance); without L2.y (an art / cover factor whose meaning is open)
    ksky = np.median((amb_diff @ LUM)[up] / np.maximum((sky_ref @ LUM)[up], 1e-9))
    env_c = spec_col * (e1_w[..., None] * sky_ref * ksky)
    print()
    print("sky made consistent with the ambient: scale %.4f (the map is %.1fx the ambient's sky)" % (ksky, 1 / ksky))
    print("%-18s %-6s | %-22s | %-22s | %-22s" % ("class", "light", "Fox today: share", "E1 as designed: share",
                                                  "E1, consistent sky: share"))
    for name, ids in classes:
        m = geo & (np.isin(idx, list(ids)) if ids else True)
        for lab, mm in (("sun", m & sunlit), ("shade", m & ~sunlit)):
            if mm.sum() < 2000:
                continue
            t = np.maximum(total[mm], 1e-6)
            f = lambda e: "%5.2f %% (p95 %5.1f %%)" % (100 * ((e @ LUM)[mm] / t).mean(),
                                                       100 * np.percentile((e @ LUM)[mm] / t, 95))
            print("%-18s %-6s | %-22s | %-22s | %-22s" % (name, lab, f(env_fox), f(env_e1), f(env_c)))
    np.save(os.path.join(emu, "e0_d_e1.npy"), (d_e1 / np.maximum(total, 1e-6)).astype(np.float32))


if __name__ == "__main__":
    main()
