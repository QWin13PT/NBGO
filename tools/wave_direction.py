"""Direction the waves travel in two height dumps of the ocean lab (OCEAN_LAB_DUMP=prefix -> prefix_100.bin, prefix_101.bin).

Each dump: float32 simulation time, uint32 width, then width x width RGBA16F texels (displacement x, y = height, z, w).
For every wave vector k the phase of the cross-spectrum F2 conj(F1) turns by -omega dt for a wave travelling along +k (numpy's
FFT kernel e^-ikx: a wave e^i(kx - wt) sits at bin +k with factor e^-iwt). Summing k x sign(-phase) weighted by |F|^2 gives the
mean travel direction in texture axes: columns = u = world x, rows = v = world z (the lab and the game sample uv = xz / tile).
Prints that direction as world (x, z) and its angle atan2(z, x) in degrees.
"""
import sys

import numpy as np


def load(path):
    raw = open(path, 'rb').read()
    t = np.frombuffer(raw[0:4], np.float32)[0]
    n = int(np.frombuffer(raw[4:8], np.uint32)[0])
    tex = np.frombuffer(raw[8:8 + n * n * 8], np.float16).reshape(n, n, 4).astype(np.float64)
    return t, tex[:, :, 1]


def main():
    prefix = sys.argv[1]
    t1, h1 = load(prefix + '_100.bin')
    t2, h2 = load(prefix + '_101.bin')
    f1 = np.fft.fft2(h1)
    f2 = np.fft.fft2(h2)
    c = f2 * np.conj(f1)
    n = h1.shape[0]
    kz = np.fft.fftfreq(n)[:, None] * np.ones((1, n))   # rows: v = world z
    kx = np.fft.fftfreq(n)[None, :] * np.ones((n, 1))   # cols: u = world x
    ph = np.angle(c)
    w = np.abs(c)
    ok = (np.abs(ph) > 1e-6) & (np.abs(ph) < 1.5) & ((kx != 0) | (kz != 0))
    s = -np.sign(ph)
    vx = np.sum((kx * s * w)[ok])
    vz = np.sum((kz * s * w)[ok])
    norm = np.hypot(vx, vz)
    print('dt %.4f s; waves travel toward world (x, z) = (%.3f, %.3f), angle %.1f deg' %
          (t2 - t1, vx / norm, vz / norm, np.degrees(np.arctan2(vz, vx))))


if __name__ == '__main__':
    main()
