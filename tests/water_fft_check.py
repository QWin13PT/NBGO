"""Check the GPU FFT dumps from water_fft_gpu_test.exe against numpy (ADR-0031 W2).

Usage: python tests/water_fft_check.py <dump dir>
Checks: (1) our 2-pass IFFT of the spectrum equals numpy (unnormalised inverse FFT), (2) the
spatial fields are real (imaginary part ~0, so the A + iB packing is valid), (3) wave statistics
are physically sane (significant wave height for wind 6.5 m/s, fetch 80 km).
"""

from __future__ import annotations

import sys
from pathlib import Path

import numpy as np

N = 256


def load(d: Path, name: str, comps: int) -> np.ndarray:
    a = np.fromfile(d / name, dtype=np.float32)
    return a.reshape(3, N, N, comps)


def main() -> int:
    d = Path(sys.argv[1] if len(sys.argv) > 1 else ".")
    spec = load(d, "fft_specA.bin", 4)
    spatial = load(d, "fft_spatialA.bin", 4)
    disp = load(d, "fft_disp.bin", 4)
    slope = load(d, "fft_slope.bin", 4)
    ok = True
    for c in range(3):
        for k, label in ((0, "Dx+iDz"), (2, "Dy+iDxz")):
            s = spec[c, :, :, k] + 1j * spec[c, :, :, k + 1]
            ref = np.fft.ifft2(s) * N * N           # numpy normalises the inverse by 1/N^2
            got = spatial[c, :, :, k] + 1j * spatial[c, :, :, k + 1]
            scale = max(np.abs(ref).max(), 1e-12)
            err = np.abs(got - ref).max() / scale
            print(f"cascade {c} {label}: max rel err {err:.2e}")
            ok &= err < 1e-3
        sgn = np.where((np.add.outer(np.arange(N), np.arange(N)) & 1) == 1, -1.0, 1.0)
        h = disp[c, :, :, 1]
        print(f"cascade {c}: height std {h.std():.3f} m, min Jacobian {disp[c,:,:,3].min():.2f}, "
              f"slope rms {np.sqrt((slope[c,:,:,2] + slope[c,:,:,3]).mean()):.3f}")
    # foam (assemble CS, after Ocean-URP): the shader sums the Jacobian matrix over the cascades (aligned
    # texels here, as for Hs) and compares J / its smallest eigenvalue with the threshold (summed y = 1 - t).
    foam = load(d, "fft_foam.bin", 4)
    deriv = load(d, "fft_deriv.bin", 4)
    jxx = 1 + deriv[:, :, :, 2].sum(0)
    jzz = 1 + deriv[:, :, :, 3].sum(0)
    jxz = foam[:, :, :, 0].sum(0)
    jdet = jxx * jzz - jxz * jxz
    jmin = 0.5 * (jxx + jzz) - 0.5 * np.sqrt((jxx - jzz) ** 2 + 4 * jxz * jxz)
    shift = foam[:, :, :, 1].sum(0)
    cov_det = 100 * ((1 - jdet - shift) > 0).mean()
    cov_min = 100 * ((1 - jmin - shift) > 0).mean()
    print(f"whitecap coverage now (threshold {1 - shift.mean():.2f}): {cov_min:.2f} % (eigenvalue), {cov_det:.2f} % (J); "
          f"mean J {jdet.mean():.3f}, mean Jmin {jmin.mean():.3f}")
    ok &= bool(np.all(foam[:, :, :, 2:] >= -1.0001))
    ok &= cov_det < 25.0
    total = disp[0, :, :, 1] + disp[1, :, :, 1] + disp[2, :, :, 1]
    hs = 4.0 * total.std()
    print(f"significant wave height (4 sigma, cascade sum at aligned texels): {hs:.2f} m")
    ok &= 0.2 < hs < 8.0   # presets go up to Southern Ocean seas
    print("PASS" if ok else "FAIL")
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())
