"""RTGI v2 offline (G0 / G2): the GPU inputs of tests/rt/rtgi_v2.cpp from a reference bundle.

    python tests/rt/rtgi_prep.py captures/emu/ref_snap_<time>_ours

Needs <dir>/ref_in/ from tools/ref_prepare.py (tools/ref_run.py runs it). Writes, next to it, in <dir>/ref_in/:
  gi_pos.bin    H x W float4  position relative to the eye (xyz), distance (w; 0 = sky): the traced grid (half res)
  gi_nrm.bin    H x W float4  shading normal (world), w unused
  gi_gnrm.bin   H x W float4  geometric normal (world), w unused
  gi_trialb.bin N float4      triangle albedo for hits that are not on screen (tools/ref_prepare.py's choice)
  gi_rad.bin    H x W float4  the light leaving each traced pixel, as the game's ray pass sees it (rt_rad_cs.hlsl):
                              albedo x the game's diffuse light = everything but the ambient (the combine's diffuse input
                              minus the light buffer right after our ambient pass: sun, lamps; the snapshot does not keep
                              the sun pass's own output) + Fox's OWN ambient (the light buffer at Fox's ambient upsample,
                              before our ambient pass: the in-game bounce undoes our change, AMB_CAP); w = 1 surface, 0 sky
  gi_rad_ref.bin H x W float4 the same with the reference's ambient (sky + bounce, mean of the traced seeds) in place of
                              Fox's: what the hits would bring if the bounce were fed our own light (the G1 target), so the
                              gather (G2) can be judged apart from the light it is fed. Only when <dir>/ref_out exists.
  gi_alb.bin    H x W float4  albedo of each traced pixel (G1: the light memory's cells take it from the visible pixels)
  gi_direct.bin H x W float4  its direct light (sun, lamps: the combine's diffuse input minus our ambient)
  gi_scene.bin  float4 rows   0 (W, H, screen W, screen H), 1 sun direction (w 1), 2 sun colour, 3..6 projection x view
                              rows (eye-relative world -> clip, full-res screen), 7..15 sky radiance SH order 2 (rgb),
                              16 (ray bias abs, rel)
All in the reference's units (Fox's light buffer), so the estimators and tests/ref/ref_trace.cpp measure the same thing.
"""

import os
import sys

import numpy as np

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..", "tools"))
from ref_io import Scene  # noqa: E402


def read_params(path):
    p = {}
    for line in open(path):
        parts = line.split()
        if parts:
            p[parts[0]] = [float(x) for x in parts[1:]]
    return p


def main():
    folder = sys.argv[1]
    ri = os.path.join(folder, "ref_in")
    p = read_params(os.path.join(ri, "params.txt"))
    W, H = int(p["trace_size"][0]), int(p["trace_size"][1])
    SW, SH = int(p["screen_size"][0]), int(p["screen_size"][1])
    step = SW // W
    pos = np.fromfile(os.path.join(ri, "px_pos.bin"), np.float32).reshape(H, W, 3)
    nrm = np.fromfile(os.path.join(ri, "px_nrm.bin"), np.float32).reshape(H, W, 3)
    gnrm = np.fromfile(os.path.join(ri, "px_gnrm.bin"), np.float32).reshape(H, W, 3)
    valid = np.load(os.path.join(ri, "valid.npy"))
    alb = np.load(os.path.join(ri, "px_alb.npy")).astype(np.float32)
    # Fox's own ambient (before our ambient pass) and everything else (combine input - our ambient) at the traced pixels
    s = Scene(folder)
    ae, ce = s.event("UPSAMPLE"), s.event("COMBINE")
    oe = s.event("AMB_OURS")
    ys, xs = np.mgrid[0:SH:step, 0:SW:step]
    px, py = np.minimum(xs + step // 2, SW - 1), np.minimum(ys + step // 2, SH - 1)
    amb = s.rt(ae)[..., :3].astype(np.float32)[py, px]
    final = s.srv_texture(ce, 9)[..., :3].astype(np.float32)[py, px]
    ours_amb = s.rt(oe if oe is not None else ae)[..., :3].astype(np.float32)[py, px]
    direct = np.maximum(final - ours_amb, 0.0)

    # a geometric normal from the depth can come out zero (degenerate neighbours: 1655 pixels in 20261018_215005): the shading
    # normal stands in, or every estimator that normalizes it gets NaN
    bad = np.linalg.norm(gnrm, axis=-1) < 1e-6
    gnrm = np.where(bad[..., None], nrm, gnrm)
    dist = np.linalg.norm(pos, axis=-1)
    g_pos = np.concatenate([np.where(valid[..., None], pos, 0.0), np.where(valid, dist, 0.0)[..., None]], -1)
    g_nrm = np.concatenate([nrm, np.zeros((H, W, 1), np.float32)], -1)
    g_gnrm = np.concatenate([gnrm, np.zeros((H, W, 1), np.float32)], -1)
    light = np.maximum(direct + amb, 0.0)
    rad = np.where(valid[..., None], alb * light, 0.0)
    g_rad = np.concatenate([rad, valid[..., None].astype(np.float32)], -1)

    ntri = int(p["ntri"][0])
    tri_alb = np.fromfile(os.path.join(ri, "tri_alb.bin"), np.float32).reshape(ntri, 3)
    g_trialb = np.concatenate([tri_alb, np.zeros((ntri, 1), np.float32)], -1)

    rows = np.zeros((17, 4), np.float32)
    rows[0] = [W, H, SW, SH]
    rows[1, :3] = p["sun_dir"]
    rows[1, 3] = 1.0
    rows[2, :3] = p["sun_col"]
    rows[3:7] = np.array(p["proj_view"], np.float32).reshape(4, 4)
    sh = np.array(p["sky_sh"], np.float32).reshape(9, 3)
    rows[7:16, :3] = sh
    rows[16, :2] = p.get("ray_bias", [0.005, 0.001])[:2]

    g_alb = np.concatenate([np.where(valid[..., None], alb, 0.0), valid[..., None].astype(np.float32)], -1)
    g_dir = np.concatenate([np.where(valid[..., None], direct, 0.0), valid[..., None].astype(np.float32)], -1)
    for name, arr in (("gi_pos", g_pos), ("gi_nrm", g_nrm), ("gi_gnrm", g_gnrm), ("gi_trialb", g_trialb), ("gi_rad", g_rad),
                      ("gi_alb", g_alb), ("gi_direct", g_dir), ("gi_scene", rows)):
        np.ascontiguousarray(arr, np.float32).tofile(os.path.join(ri, name + ".bin"))
    outs = [d for d in ("ref_out", "ref_out_s2") if os.path.exists(os.path.join(folder, d, "bounce.bin"))]
    if outs:
        ref = np.mean([np.fromfile(os.path.join(folder, d, "sky.bin"), np.float32).reshape(H, W, 3) +
                       np.fromfile(os.path.join(folder, d, "bounce.bin"), np.float32).reshape(H, W, 3) for d in outs], 0)
        rad_ref = np.where(valid[..., None], alb * np.maximum(direct + ref, 0.0), 0.0)
        np.ascontiguousarray(np.concatenate([rad_ref, valid[..., None].astype(np.float32)], -1), np.float32).tofile(
            os.path.join(ri, "gi_rad_ref.bin"))
        print("gi_rad_ref.bin from %s" % ", ".join(outs))
    lum = np.array([0.2126, 0.7152, 0.0722], np.float32)
    print("rtgi_prep %s: %dx%d traced pixels (%.0f %% surface), %d triangles; on-screen light mean: direct (sun, lamps) %.3f, "
          "Fox ambient %.3f" % (folder, W, H, 100 * valid.mean(), ntri, (direct @ lum)[valid].mean(), (amb @ lum)[valid].mean()))


if __name__ == "__main__":
    main()
