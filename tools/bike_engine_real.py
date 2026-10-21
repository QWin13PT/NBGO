"""Motorcycle side project: engine preview from a REAL Triumph Bonneville recording, multi-loop.

Source: freesound pack 41640 "triumph bonneville speedmaster motorcycle" by fluctuating_frequency, CC0 (HQ preview MP3s
622418 / 622419, downloaded with the human's OK to game_dumps/real_triumph/, decoded with vgmstream). A modern
Bonneville: 270-degree crank = the firing pattern repeats every 2 revolutions, so the cycle rate is rpm / 120; revs
measured with a harmonic-sum estimator down to 6 Hz (analysis/motorcycle_recon.md).
  loops: steady stretches at ~1110 / ~1870 / ~2440 / ~3730 / ~5400 rpm; each pitch-tracked every 25 ms, varispeeded to
         a constant rev (removes the pass-by's Doppler bend), cut to a whole number of engine cycles, 30 ms seam
         crossfade, level-matched
  play:  the scripted ride of tests/emu/bike_engine_emu.cpp (its CSV); the two loops around the current revs, each at
         speed rpm / its rpm, equal-power crossfade on a log-rev scale; level with throttle and revs
Writes game_dumps/bike_build/engine_real_preview.wav (+ engine_real_loops.npz).
Usage: python tools/bike_engine_real.py
"""
from __future__ import annotations

import csv
import os
import wave

import numpy as np

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
REAL = os.path.join(ROOT, "game_dumps", "real_triumph")
RIDE = os.path.join(ROOT, "game_dumps", "bike_build", "engine_preview.csv")
OUT = os.path.join(ROOT, "game_dumps", "bike_build", "engine_real_preview.wav")
NPZ = os.path.join(ROOT, "game_dumps", "bike_build", "engine_real_loops.npz")
FS = 48000
SEAM = int(0.030 * FS)
# (file, from s, to s, rough rpm) - steady stretches found by the harmonic-sum scan
LOOPS = (
    ("speedmaster_standing_stereo_33s.wav", 24.0, 31.0, 1110.0),
    ("speedmaster_standing_169s.wav", 8.8, 9.5, 1870.0),
    ("speedmaster_standing_169s.wav", 12.6, 13.6, 2440.0),
    ("speedmaster_standing_169s.wav", 80.1, 80.9, 3730.0),
    ("speedmaster_standing_stereo_33s.wav", 5.5, 6.6, 5400.0),
)


def load(name: str) -> np.ndarray:
    w = wave.open(os.path.join(REAL, name))
    n, ch = w.getnframes(), w.getnchannels()
    return np.frombuffer(w.readframes(n), np.int16).reshape(-1, ch).astype(np.float32).mean(1) / 32768


def f0_near(seg: np.ndarray, guess: float, nh: int = 24, span: float = 0.12) -> float:
    """cycle rate (rpm / 120) by harmonic sum, searched within +-span of the guess (a wider, drifting search slid onto
    a sub-harmonic: the idle came out 675 rpm instead of ~1110)"""
    N = 1 << 16
    sp = np.abs(np.fft.rfft(seg * np.hanning(len(seg)), n=N))
    df = FS / N
    sp = np.log1p(sp / (np.median(sp) + 1e-12))
    best, bf = -1e9, guess
    for f0 in np.arange(guess * (1 - span), guess * (1 + span), max(0.02, guess * 0.002)):
        idx = (np.arange(1, nh + 1) * f0 / df).astype(int)
        mid = (idx + int(f0 / 2 / df))
        ok = mid < len(sp)
        s = sp[idx[idx < len(sp)]].mean() - 0.5 * sp[mid[ok]].mean()
        if s > best:
            best, bf = s, f0
    return bf


def make_loop(x: np.ndarray, t0: float, t1: float, rpm: float) -> tuple[np.ndarray, float]:
    """pitch-track every 25 ms, varispeed to the median rev, cut to whole cycles, seam crossfade"""
    a, b = int(t0 * FS), int(t1 * FS)
    hop = int(0.025 * FS)
    win = int(0.2 * FS)
    centre = rpm / 120.0   # fixed search centre: the track may wander +-12 % but cannot walk away
    track = []
    for c in range(a, b, hop):
        s0 = max(0, c - win // 2)
        track.append(f0_near(x[s0:s0 + win], centre))
    track = np.array(track)
    target = float(np.median(track))
    # varispeed: read speed = local f0 / target, so the output's cycle rate is constant
    centres = np.arange(a, b, hop)
    rate = np.interp(np.arange(a, b), centres, track / target)
    pos = a + np.concatenate([[0.0], np.cumsum(1.0 / rate[:-1])])
    pos = pos[pos < b - 2]
    y = np.interp(pos, np.arange(len(x)), x).astype(np.float32)
    cycle = FS / target
    ncyc = int((len(y) - SEAM) / cycle)
    L = int(round(ncyc * cycle))
    seg = y[:L + SEAM].copy()
    fade = np.linspace(0, 1, SEAM, dtype=np.float32)
    seg[:SEAM] = seg[:SEAM] * fade + seg[L:L + SEAM] * (1 - fade)
    loop = seg[:L]
    loop = loop / (np.sqrt((loop ** 2).mean()) + 1e-9) * 0.1
    return loop, target * 120.0


def write(path: str, y: np.ndarray) -> None:
    st = np.repeat((np.clip(y, -1, 1) * 32767).astype(np.int16)[:, None], 2, axis=1)
    o = wave.open(path, "wb")
    o.setnchannels(2)
    o.setsampwidth(2)
    o.setframerate(FS)
    o.writeframes(st.tobytes())
    o.close()


def main() -> None:
    cache = {}
    loops, rpms = [], []
    for name, t0, t1, rpm in LOOPS:
        if name not in cache:
            cache[name] = load(name)
        lp, r = make_loop(cache[name], t0, t1, rpm)
        loops.append(lp)
        rpms.append(r)
        print("loop %-38s %5.1f-%5.1f s: %5.0f rpm, %.2f s" % (name, t0, t1, r, len(lp) / FS))
    order = np.argsort(rpms)
    loops = [loops[i] for i in order]
    rpms = np.array([rpms[i] for i in order])
    np.savez(NPZ, rpms=rpms, **{"loop%d" % i: l for i, l in enumerate(loops)})
    rows = list(csv.DictReader(open(RIDE)))
    t = np.array([float(r["t"]) for r in rows])
    rpm = np.array([float(r["rpm"]) for r in rows])
    thr = np.array([float(r["engine_throttle"]) for r in rows])
    n = int((t[-1] + 0.05) * FS)
    ts = np.arange(n) / FS
    r = np.interp(ts, t, rpm)
    th = np.interp(ts, t, thr)
    lr = np.log(np.clip(r, rpms[0], rpms[-1]))
    lrp = np.log(rpms)
    y = np.zeros(n, np.float32)
    for i, lp in enumerate(loops):
        # weight: tent on the log-rev axis between the neighbouring loops, equal power
        w = np.zeros(n)
        if i > 0:
            k = (lr - lrp[i - 1]) / (lrp[i] - lrp[i - 1])
            m = (lr >= lrp[i - 1]) & (lr <= lrp[i])
            w[m] = np.sin(np.clip(k[m], 0, 1) * np.pi / 2)
        if i < len(loops) - 1:
            k = (lr - lrp[i]) / (lrp[i + 1] - lrp[i])
            m = (lr >= lrp[i]) & (lr <= lrp[i + 1])
            w[m] = np.cos(np.clip(k[m], 0, 1) * np.pi / 2)
        if i == 0:
            w[lr <= lrp[0]] = 1.0
        if i == len(loops) - 1:
            w[lr >= lrp[-1]] = 1.0
        if w.max() < 1e-3:
            continue
        pos = np.cumsum(r / rpms[i]) % len(lp)
        i0 = pos.astype(np.int64)
        fr = (pos - i0).astype(np.float32)
        y += (lp[i0] * (1 - fr) + lp[(i0 + 1) % len(lp)] * fr) * w.astype(np.float32)
    gain = (0.5 + 0.5 * th) * (0.6 + 0.4 * np.minimum(r, 7000.0) / 7000.0)
    y *= gain * (ts >= 0.1)
    write(OUT, y * (0.8 / (np.abs(y).max() + 1e-9)))
    print("wrote", OUT, "%.1f s; playback speed range %.2f-%.2f" % (
        n / FS, (r / rpms[np.clip(np.searchsorted(rpms, r) - 1, 0, len(rpms) - 1)]).min(),
        (r / rpms[np.clip(np.searchsorted(rpms, r), 0, len(rpms) - 1)]).max()))


if __name__ == "__main__":
    main()
