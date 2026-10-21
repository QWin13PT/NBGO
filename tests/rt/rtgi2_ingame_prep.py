"""RTGI v2 in-game check: the inputs of src/shaders/custom/rtgi_v2_cs.hlsl in the game's own layout, from a reference bundle.

    python tests/rt/rtgi2_ingame_prep.py captures/emu/ref_snap_<time>_ours

Needs tests/rt/rtgi_prep.py's outputs (gi_*.bin). Writes <dir>/ref_in/ig_*.bin for tests/rt/rtgi2_ingame.cpp, laid out as
mgsvcs_rt.h hands them to the ray pass (rt_prep_cs.hlsl): pitch-strided half-res rows (pitch = width rounded up to 32), the
positions' extra row (0 sun, 1..3 camera rows = the combine's cPSScene rows 8..10, 4 its row 21, 5 (row 28 xy, full-res size),
6 camera - E, 7 sun colour, 8..16 the sky light as irradiance SH, 17.x = 1), normals as two octahedral pairs (shading, geometric),
this frame's vertices with flag w = 1, albedo / direct as halves. E = the eye (positions are eye-relative already).
The sky: Fox's sky (the reference's radiance SH) turned into irradiance SH (bands x pi, 2pi/3, pi/4): what the game's resolve
would give as its sky light with the model sky off.
"""

import os
import sys

import numpy as np

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..", "tools"))
from ref_io import Scene  # noqa: E402


def oct_encode(n):
    n = n / np.maximum(np.abs(n).sum(-1, keepdims=True), 1e-12)
    e = n[..., :2].copy()
    neg = n[..., 2] < 0
    sx = np.where(n[..., 0] >= 0, 1.0, -1.0)
    sy = np.where(n[..., 1] >= 0, 1.0, -1.0)
    ex = (1.0 - np.abs(n[..., 1])) * sx
    ey = (1.0 - np.abs(n[..., 0])) * sy
    e[..., 0] = np.where(neg, ex, e[..., 0])
    e[..., 1] = np.where(neg, ey, e[..., 1])
    return e


def pack2(a, b):
    return (a.astype(np.float16).view(np.uint16).astype(np.uint32)) | (b.astype(np.float16).view(np.uint16).astype(np.uint32) << 16)


def main():
    folder = sys.argv[1]
    ri = os.path.join(folder, "ref_in")
    p = {}
    for line in open(os.path.join(ri, "params.txt")):
        s = line.split()
        if s:
            p[s[0]] = [float(x) for x in s[1:]]
    W, H = int(p["trace_size"][0]), int(p["trace_size"][1])
    SW, SH = int(p["screen_size"][0]), int(p["screen_size"][1])
    pitch = (W + 31) // 32 * 32
    ntri = int(p["ntri"][0])
    gpos = np.fromfile(os.path.join(ri, "gi_pos.bin"), np.float32).reshape(H, W, 4)
    gn = np.fromfile(os.path.join(ri, "gi_gnrm.bin"), np.float32).reshape(H, W, 4)[..., :3]
    sn = np.fromfile(os.path.join(ri, "gi_nrm.bin"), np.float32).reshape(H, W, 4)[..., :3]
    alb = np.fromfile(os.path.join(ri, "gi_alb.bin"), np.float32).reshape(H, W, 4)[..., :3]
    dire = np.fromfile(os.path.join(ri, "gi_direct.bin"), np.float32).reshape(H, W, 4)[..., :3]
    s = Scene(folder)
    sc = s.cb(s.event("COMBINE"), "cPSScene").astype(np.float64)

    pos = np.zeros((H + 1, pitch, 4), np.float32)
    pos[:H, :W] = gpos
    er = pos[H]
    er[0, :3] = p["sun_dir"]
    er[0, 3] = 1.0
    er[1:4] = sc[8:11]
    er[1:4, 3] = 0.0           # camera - E = 0 (E = the eye): the rows' w are not used by the ray pass
    er[4] = sc[21]
    er[5] = [sc[28, 0], sc[28, 1], SW, SH]
    er[6] = [0.0, 0.0, 0.0, 1.0]
    er[7, :3] = p["sun_col"]
    er[7, 3] = 1.0
    shL = np.array(p["sky_sh"], np.float32).reshape(9, 3)
    band = np.array([np.pi, 2 * np.pi / 3, 2 * np.pi / 3, 2 * np.pi / 3] + [np.pi / 4] * 5, np.float32)
    er[8:17, :3] = shL * band[:, None]
    er[17, 0] = 1.0
    er[18] = [1.0, 0.0, 0.0, 1.0]   # exposure (the lamp table's colours already carry it)

    nrm = np.zeros((H, pitch, 4), np.float32)
    nrm[:, :W, :2] = oct_encode(sn.astype(np.float64))
    nrm[:, :W, 2:] = oct_encode(gn.astype(np.float64))
    ad = np.zeros((H, pitch, 4), np.uint32)
    ad[:, :W, 0] = pack2(alb[..., 0], alb[..., 1])
    ad[:, :W, 1] = pack2(alb[..., 2], dire[..., 0])
    ad[:, :W, 2] = pack2(dire[..., 1], dire[..., 2])
    tris = np.fromfile(os.path.join(ri, "tris.bin"), np.float32).reshape(ntri * 3, 3)
    vb = np.concatenate([tris, np.ones((ntri * 3, 1), np.float32)], -1)
    # leaf / grass cards (the reference's measured opacity below 1) get flag 2 as in game (two-sided draws: the leaf share
    # g_leaf decides how many rays they stop)
    op_path = os.path.join(ri, "tri_op.bin")
    if os.path.exists(op_path):
        op = np.fromfile(op_path, np.float32)
        if op.size == ntri:
            vb.reshape(ntri, 3, 4)[op < 0.99, :, 3] = 2.0
    # Fox's terrain gets flag 1.25 as in game (mgsvcs_rt.h g_rtDrawCb[4]: the relief lift's only lids). The snapshot names each
    # draw's VS by pointer only (scene.txt GEOM), so the terrain VS is taken as the one whose G-buffer triangles cover the most
    # ground facing up (one VS for every terrain patch of a frame)
    try:
        eids = np.load(os.path.join(folder, "tri_eid.npy"))
        cats = np.load(os.path.join(folder, "tri_cat.npy"))
        vs_of = {}
        for line in open(os.path.join(folder, "scene.txt")):
            t = line.split()
            if t and t[0] == "GEOM":
                vs_of[int(t[1])] = t[-2]
        if len(eids) == ntri:
            tri = tris.reshape(ntri, 3, 3).astype(np.float64)
            cr = np.cross(tri[:, 1] - tri[:, 0], tri[:, 2] - tri[:, 0])
            area = 0.5 * np.linalg.norm(cr, axis=-1)
            up = np.abs(cr[:, 1]) / np.maximum(2.0 * area, 1e-12)
            vsp = np.array([vs_of.get(int(e), "") for e in eids])
            best, best_a = None, 0.0
            for v in set(vsp[cats == 0]):
                m = (vsp == v) & (cats == 0)
                a = area[m].sum()
                if a > best_a and (area[m] * up[m]).sum() > 0.6 * a:
                    best, best_a = v, a
            if best is not None:
                terr = vsp == best
                vb.reshape(ntri, 3, 4)[terr, :, 3] = 1.25
                print("terrain (flag 1.25): VS %s, %d triangles, %.0f m2" % (best, int(terr.sum()), best_a))
    except (OSError, ValueError) as e:
        print("terrain flag skipped: %s" % e)
    eye = sc[20, :3].astype(np.float32)
    for name, arr in (("ig_pos", pos), ("ig_nrm", nrm), ("ig_ad", ad), ("ig_vb", vb)):
        np.ascontiguousarray(arr).tofile(os.path.join(ri, name + ".bin"))
    with open(os.path.join(ri, "ig_params.txt"), "w") as f:
        f.write("size %d %d %d\nntri %d\neye %.6f %.6f %.6f\n" % (W, H, pitch, ntri, eye[0], eye[1], eye[2]))
    # the lamp memory as the game keeps it (rt_vis_cs t5 / rtgi_v2_cs t8: 128 x 6 float4, world space) from the reference's
    # lamp list (params.txt "lamp": family, position from the eye, colour, att[4], min distance, max attenuation, direction,
    # cone[3]): [0] position, game type (0 SS point, 1 SS spot, 2 NA spot, 3 NA point; the reference's families 2 / 3 are
    # NA point / spot), [1] colour, weight 1, [2] spot direction, [3] att, [4] cone, [5] housing exit point (unknown: 0)
    lamps = np.zeros((128, 6, 4), np.float32)
    n = 0
    for line in open(os.path.join(ri, "params.txt")):
        t = line.split()
        if not t or t[0] != "lamp" or n >= 128:
            continue
        v = [float(x) for x in t[1:20]]
        fam = int(v[0])
        lamps[n, 0] = [v[1] + eye[0], v[2] + eye[1], v[3] + eye[2], {0: 0, 1: 1, 2: 3, 3: 2}.get(fam, 0)]
        lamps[n, 1] = [v[4], v[5], v[6], 1.0]
        lamps[n, 2] = [v[13], v[14], v[15], 0.0]
        lamps[n, 3] = [v[7], v[8], v[9], v[10]]
        lamps[n, 4] = [v[16], v[17], v[18], 0.0]
        n += 1
    lamps.tofile(os.path.join(ri, "ig_lamps.bin"))
    print("rtgi2_ingame_prep %s: %dx%d (pitch %d), %d triangles, %d lamps, eye %s" % (folder, W, H, pitch, ntri, n,
                                                                                     np.round(eye, 1)))


if __name__ == "__main__":
    main()
