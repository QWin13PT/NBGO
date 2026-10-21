"""Motorcycle side project: engine preview from the ORIGINAL recording, loop-based (human 2026-10-17: the grain
rebuilds "should sound more like the original").

The classic racing-game method: real loops played faster / slower with the revs, nothing rebuilt. Source (local game
audio, never committed): the Truth ending's centre channel (cutscene p61_000030, analysis/motorcycle_recon.md).
  idle loop: the steady idle 179.6-182.5 s (~1100 rpm), cut at firing marks to a whole number of strokes, 40 ms
             crossfade at the seam
  rev loop:  the ride-off rev 189.1-189.9 s (sweeps ~2900 -> 3400 rpm): varispeed so every stroke lasts one 3100 rpm
             period (a steady 3100 rpm), then looped the same way
  playback:  the scripted ride of tests/emu/bike_engine_emu.cpp (its CSV): each loop at speed rpm / its rpm, an
             equal-power crossfade idle -> rev between 1600 and 2600 rpm; level with throttle and revs
Writes game_dumps/bike_build/engine_loops_preview.wav (+ engine_loops.npz: the two loops, for the in-game port).
Usage: python tools/bike_engine_loops.py
"""
from __future__ import annotations

import os
import sys
import wave

import numpy as np

TOOLS = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, TOOLS)
from bike_engine_hybrid import FS, align, load_centre, marks, ride, write  # noqa: E402

ROOT = os.path.dirname(TOOLS)
OUT = os.path.join(ROOT, "game_dumps", "bike_build", "engine_loops_preview.wav")
LOOPS = os.path.join(ROOT, "game_dumps", "bike_build", "engine_loops.npz")
IDLE = (179.6, 182.5, 1100.0)
REV = (189.1, 189.9, 3100.0)
XF_LO, XF_HI = 1400.0, 2000.0   # in SOUND revs (below)
# the recording never goes above ~3400 rpm: played at up to 1.9x (rev loop) / 2.4x (idle loop) it turned chipmunk.
# For the sound only, the engine's revs are squeezed into the recorded range: idle stays idle, the redline sounds like
# the cutscene's ride-off. sound rpm = IDLE_SND + (rpm - IDLE_ENG) x SQUEEZE (5900 rpm -> ~3770)
IDLE_ENG, IDLE_SND, SQUEEZE = 1050.0, 1100.0, 0.55
SEAM = int(0.040 * FS)


def loop_from(x: np.ndarray, mk: list[int]) -> np.ndarray:
    """mk[0]..mk[-1] = a whole number of strokes; the tail's last SEAM samples crossfade into the head"""
    a, b = mk[0], mk[-1]
    seg = x[a:b + SEAM].astype(np.float32).copy()
    fade = np.linspace(0.0, 1.0, SEAM, dtype=np.float32)
    head = seg[:SEAM].copy()
    seg[:SEAM] = head * fade + seg[b - a:b - a + SEAM] * (1.0 - fade)
    return seg[:b - a]


def steady(x: np.ndarray, mk: list[int], rpm: float) -> tuple[np.ndarray, list[int]]:
    """varispeed: every stroke (mark to mark) stretched / squeezed to one period at rpm"""
    T = FS * 60.0 / rpm
    src_pos, out = [], []
    for i in range(len(mk) - 1):
        n = int(round(T))
        src_pos.append(np.linspace(mk[i], mk[i + 1], n, endpoint=False))
    pos = np.concatenate(src_pos)
    y = np.interp(pos, np.arange(len(x)), x).astype(np.float32)
    new_marks = [int(round(i * T)) for i in range(len(mk))]
    return y, new_marks


def main() -> None:
    x = load_centre()
    mi = align(x, marks(x, *IDLE), int(0.45 * FS * 60.0 / IDLE[2]))
    idle = loop_from(x, mi)
    mr = align(x, marks(x, *REV), int(0.45 * FS * 60.0 / REV[2]))
    rev_steady, mrs = steady(x, mr, REV[2])
    # pad so the seam crossfade has material after the last mark
    rev_steady = np.concatenate([rev_steady, rev_steady[:SEAM + 16]])   # +16: rounding of the last mark
    rev = loop_from(rev_steady, mrs)
    # same loudness: level comes from the model below
    rev *= np.sqrt((idle ** 2).mean()) / (np.sqrt((rev ** 2).mean()) + 1e-9)
    np.savez(LOOPS, idle=idle, rev=rev, idle_rpm=IDLE[2], rev_rpm=REV[2])
    print("idle loop %.2f s (%d strokes), rev loop %.2f s (%d strokes)" % (
        len(idle) / FS, len(mi) - 1, len(rev) / FS, len(mrs) - 1))
    t, rpm, thr = ride()
    n = int((t[-1] + 0.05) * FS)
    ts = np.arange(n) / FS
    r_eng = np.interp(ts, t, rpm)
    r = IDLE_SND + np.maximum(r_eng - IDLE_ENG, -300.0) * SQUEEZE   # sound revs
    th = np.interp(ts, t, thr)
    on = (ts >= 0.1).astype(np.float32)

    def play(loop: np.ndarray, src_rpm: float) -> np.ndarray:
        pos = np.cumsum(r / src_rpm) % len(loop)
        i0 = pos.astype(np.int64)
        fr = (pos - i0).astype(np.float32)
        return loop[i0] * (1.0 - fr) + loop[(i0 + 1) % len(loop)] * fr

    k = np.clip((r - XF_LO) / (XF_HI - XF_LO), 0.0, 1.0)
    y = play(idle, IDLE[2]) * np.cos(k * np.pi / 2) + play(rev, REV[2]) * np.sin(k * np.pi / 2)
    gain = (0.5 + 0.5 * th) * (0.65 + 0.35 * np.minimum(r_eng, 7000.0) / 7000.0)
    y = y * gain * on
    write(OUT, y * (0.8 / (np.abs(y).max() + 1e-9)))
    print("wrote", OUT, "%.1f s; sound revs %.0f-%.0f; playback speed idle loop %.2f-%.2f, rev loop %.2f-%.2f" % (
        n / FS, r.min(), r.max(), r.min() / IDLE[2], min(r.max(), XF_HI) / IDLE[2], XF_LO / REV[2], r.max() / REV[2]))


if __name__ == "__main__":
    main()
