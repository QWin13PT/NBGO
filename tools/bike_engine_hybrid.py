"""Motorcycle side project: hybrid engine preview - the real Triumph's firing strokes, driven by our engine model.

Source (local game audio, never committed): the "The Truth" ending's 7.1 track (cutscene p61_000030, decoded from its
demo stream, analysis/motorcycle_recon.md); its CENTRE channel holds the bike with no music, 178.5-191.5 s.
  1. firing marks: pitch-synchronous, from a strong pulse each next mark is the strongest low-passed peak 0.8-1.25
     periods on (the period from the stretch's measured revs)
  2. grains (TD-PSOLA): two periods around each mark, Hann-windowed; two banks: idle (~1100 rpm, 179.5-182.6 and
     184.1-185.6 s) and rev (~2900-3400 rpm, 189.1-189.9 s), each grain normalised to the bank's mean level
  3. resynthesis: the scripted ride of tests/emu/bike_engine_emu.cpp (its CSV: revs + the engine's throttle); one
     grain per firing (360-degree twin: one per revolution); a grain longer than two output periods keeps its centre
     and is re-windowed (= the pitch rises, the tone stays); idle bank below ~1600 rpm, rev bank above ~2800, a
     crossfade between; level with throttle and revs like the synth
  4. blend (human 2026-10-17: "the low grunt is great, but when it revs it is awful, doesn't sound like a bike"): the
     real grains below ~1800 rpm, the approved synth (game_dumps/bike_build/engine_preview.wav, same ride, same
     timeline) above ~3000 rpm, an equal-power crossfade between, levels matched in the crossfade band
Writes game_dumps/bike_build/engine_hybrid_preview.wav (the blend), engine_grains_only.wav (real grains alone) and
engine_hybrid_grains.npz (for the in-game port later).
Usage: python tools/bike_engine_hybrid.py   (run tests\\emu\\run_bike_engine_emu.bat first for the ride CSV)
"""
from __future__ import annotations

import csv
import os
import wave

import numpy as np

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
SRC = os.path.join(ROOT, "game_dumps", "bike_cutscene", "wem", "p61_000030.wav")
RIDE = os.path.join(ROOT, "game_dumps", "bike_build", "engine_preview.csv")
OUT = os.path.join(ROOT, "game_dumps", "bike_build", "engine_hybrid_preview.wav")
OUT_GRAINS = os.path.join(ROOT, "game_dumps", "bike_build", "engine_grains_only.wav")
SYNTH = os.path.join(ROOT, "game_dumps", "bike_build", "engine_preview.wav")
BLEND_LO, BLEND_HI = 1800.0, 3000.0   # real grains below, synth above
GRAINS = os.path.join(ROOT, "game_dumps", "bike_build", "engine_hybrid_grains.npz")
FS = 48000
IDLE_SPANS = ((179.5, 182.6, 1100.0), (184.1, 185.6, 1110.0))   # (from, to, revs)
REV_SPANS = ((189.1, 189.9, 3100.0),)
REV_LO, REV_HI = 2000.0, 3200.0   # crossfade idle bank -> rev bank (1600-2800 before the 3rd preview)
# 3rd preview (human: the blend with the synth "doesn't match, let's use more of the original sound"): real grains only,
# played in their RECORDED order - the twin's two cylinders alternate A-B-A-B and the recording keeps that rhythm and its
# natural cycle-to-cycle variation; the 1st preview skipped 1-3 grains at random, breaking it (lumpy, "not a bike")
SEQUENTIAL = True
MIX_SYNTH = False   # the 2nd preview's blend with the synth (kept, off)
# tone vs revs: each grain is also played faster by (rpm / its source rpm) ** alpha before the PSOLA respacing, so the
# engine's resonances rise with the revs (a real engine gets brighter; alpha 0 = fixed tone = a buzzy "fast idle")
IDLE_RPM, REV_RPM = 1100.0, 3100.0


def load_centre() -> np.ndarray:
    w = wave.open(SRC)
    n, ch = w.getnframes(), w.getnchannels()
    x = np.frombuffer(w.readframes(n), np.int16).reshape(-1, ch)[:, 2].astype(np.float32) / 32768
    # gentle high-pass (~25 Hz): the recording's rumble below the engine
    y = np.empty_like(x)
    a = np.exp(-2 * np.pi * 25 / FS)
    prev_x = prev_y = 0.0
    for i in range(len(x)):   # one pass over 3 min of audio (fine for a preview tool)
        prev_y = a * (prev_y + x[i] - prev_x)
        prev_x = x[i]
        y[i] = prev_y
    return y


def lowpass(x: np.ndarray, hz: float) -> np.ndarray:
    k = int(FS / hz)
    c = np.cumsum(np.concatenate([[0.0], x]))
    return ((c[k:] - c[:-k]) / k).astype(np.float32)


def marks(x: np.ndarray, t0: float, t1: float, rpm: float) -> list[int]:
    lp = lowpass(np.abs(x), 300.0)
    period = FS * 60.0 / rpm
    a, b = int(t0 * FS), int(t1 * FS)
    m = a + int(np.argmax(lp[a:a + int(period)]))
    out = [m]
    while True:
        lo, hi = int(out[-1] + 0.8 * period), int(out[-1] + 1.25 * period)
        if hi >= b:
            break
        nxt = lo + int(np.argmax(lp[lo:hi]))
        period = 0.7 * period + 0.3 * (nxt - out[-1])   # follow slow rev changes
        out.append(nxt)
    return out


def align(x: np.ndarray, mk: list[int], half: int, rounds: int = 3) -> list[int]:
    """move every mark onto the same point of its stroke: cross-correlate a window around it with the mean stroke
    (envelope peaks wander a few ms inside a stroke; at 2000 rpm strokes are 30 ms apart = lumpy rhythm, 3rd preview)"""
    mk = list(mk)
    for _ in range(rounds):
        segs = np.array([x[m - half:m + half] for m in mk if m - half >= 0 and m + half < len(x)])
        tmpl = segs.mean(0) * np.hanning(2 * half)
        tmpl /= np.sqrt((tmpl ** 2).sum()) + 1e-9
        reach = half // 3
        new = []
        for m in mk:
            best, bs = -1e9, 0
            for sh in range(-reach, reach + 1, 2):
                a = m + sh - half
                if a < 0 or a + 2 * half >= len(x):
                    continue
                w = x[a:a + 2 * half]
                c = float(np.dot(w, tmpl)) / (np.sqrt(float(np.dot(w, w))) + 1e-9)
                if c > best:
                    best, bs = c, sh
            new.append(m + bs)
        mk = new
    return mk


def grains(x: np.ndarray, spans) -> list[np.ndarray]:
    bank = []
    for t0, t1, rpm in spans:
        mk = marks(x, t0, t1, rpm)
        mk = align(x, mk, int(0.45 * FS * 60.0 / rpm))
        for i in range(1, len(mk) - 1):
            T = (mk[i + 1] - mk[i - 1]) // 2
            if T < 8:
                continue
            g = x[mk[i] - T:mk[i] + T] * np.hanning(2 * T)
            bank.append(g.astype(np.float32))
    level = np.mean([np.sqrt((g ** 2).mean()) for g in bank])
    return [g / (np.sqrt((g ** 2).mean()) + 1e-9) * level for g in bank]


def ride():
    rows = list(csv.DictReader(open(RIDE)))
    t = np.array([float(r["t"]) for r in rows])
    rpm = np.array([float(r["rpm"]) for r in rows])
    thr = np.array([float(r["engine_throttle"]) for r in rows])
    return t, rpm, thr


def resample(g: np.ndarray, rate: float) -> np.ndarray:
    if abs(rate - 1.0) < 0.01:
        return g
    n = max(8, int(len(g) / rate))
    return np.interp(np.arange(n) * rate, np.arange(len(g)), g).astype(np.float32)


def render(idle, rev, events, rpm_s, thr_s, n, alpha: float) -> np.ndarray:
    out = np.zeros(n + FS, np.float32)
    ki = kr = 0
    for e in events:
        r = rpm_s[e]
        T = int(FS * 60.0 / r)
        wrev = float(np.clip((r - REV_LO) / (REV_HI - REV_LO), 0.0, 1.0))
        gain = (0.45 + 0.55 * thr_s[e]) * (0.6 + 0.4 * min(r, 7000.0) / 7000.0)
        for bank, wgt, which in ((idle, 1.0 - wrev, 0), (rev, wrev, 1)):
            if wgt < 0.02:
                continue
            if which == 0:
                ki = (ki + 1) % len(bank)
                g = bank[ki]
                g = resample(g, (r / IDLE_RPM) ** alpha)
            else:
                kr = (kr + 1) % len(bank)
                g = bank[kr]
                g = resample(g, (r / REV_RPM) ** alpha)
            if len(g) > 2 * T:   # PSOLA: keep the centre two periods, re-window
                c = len(g) // 2
                g = g[c - T:c + T] * np.hanning(2 * T) / (np.hanning(len(g))[c - T:c + T] + 1e-3).clip(0.25, 1.0)
            start = e - len(g) // 2
            if start < 0:
                continue
            out[start:start + len(g)] += g * (wgt * gain)
    return out[:n]


def main() -> None:
    x = load_centre()
    idle, rev = grains(x, IDLE_SPANS), grains(x, REV_SPANS)
    li = np.sqrt(np.mean([(g ** 2).mean() for g in idle]))
    lr = np.sqrt(np.mean([(g ** 2).mean() for g in rev]))
    rev = [g * (li / lr) for g in rev]   # same level: loudness comes from the model, not the bank
    print("grains: idle %d (%.0f-%.0f ms), rev %d (%.0f-%.0f ms)" % (
        len(idle), min(len(g) for g in idle) / FS * 1000, max(len(g) for g in idle) / FS * 1000,
        len(rev), min(len(g) for g in rev) / FS * 1000, max(len(g) for g in rev) / FS * 1000))
    np.savez(GRAINS, idle=np.array(idle, dtype=object), rev=np.array(rev, dtype=object))
    t, rpm, thr = ride()
    dur = t[-1] + 0.05
    n = int(dur * FS)
    ts = np.arange(n) / FS
    rpm_s = np.interp(ts, t, rpm)
    thr_s = np.interp(ts, t, thr)
    on = ts >= 0.1   # the key, as in the synth preview
    phase = np.cumsum(rpm_s / 60.0 / FS)
    events = np.nonzero(np.diff(np.floor(phase)) > 0)[0] + 1
    events = events[on[events]]
    out = np.zeros(n + FS, np.float32)
    rng = np.random.default_rng(7)
    ki = kr = 0
    for e in events:
        r = rpm_s[e]
        T = int(FS * 60.0 / r)
        wrev = float(np.clip((r - REV_LO) / (REV_HI - REV_LO), 0.0, 1.0))
        gain = (0.45 + 0.55 * thr_s[e]) * (0.6 + 0.4 * min(r, 7000.0) / 7000.0)
        for bank, wgt, which in ((idle, 1.0 - wrev, 0), (rev, wrev, 1)):
            if wgt < 0.02:
                continue
            skip = 1 if SEQUENTIAL else 1 + int(rng.integers(0, 3))
            if which == 0:
                ki = (ki + skip) % len(bank)
                g = bank[ki]
            else:
                kr = (kr + skip) % len(bank)
                g = bank[kr]
            if len(g) > 2 * T:   # PSOLA: keep the centre two periods, re-window
                c = len(g) // 2
                g = g[c - T:c + T] * np.hanning(2 * T) / (np.hanning(len(g))[c - T:c + T] + 1e-3).clip(0.25, 1.0)
            start = e - len(g) // 2
            if start < 0:
                continue
            out[start:start + len(g)] += g * (wgt * gain)
    out = out[:n]
    write(OUT_GRAINS, out * (0.8 / (np.abs(out).max() + 1e-9)))
    if not MIX_SYNTH:
        # 4th preview: A = respacing only (tone fixed), B = tone rising with the revs (alpha 0.5)
        for alpha, tag in ((0.0, "A_fixed_tone"), (0.5, "B_tone_rises")):
            y = render(idle, rev, events, rpm_s, thr_s, n, alpha)
            path = OUT.replace(".wav", "_%s.wav" % tag)
            write(path, y * (0.8 / (np.abs(y).max() + 1e-9)))
            print("wrote", path)
        write(OUT, out * (0.8 / (np.abs(out).max() + 1e-9)))
        print("wrote", OUT, "%.1f s, %d firings, real grains only (recorded order)" % (n / FS, len(events)))
        return
    # the blend: real grains low, the synth high
    sw = wave.open(SYNTH)
    syn = np.frombuffer(sw.readframes(sw.getnframes()), np.int16).reshape(-1, 2)[:, 0].astype(np.float32) / 32768
    m = min(len(syn), n)
    syn, real, r = syn[:m], out[:m], rpm_s[:m]
    k = np.clip((r - BLEND_LO) / (BLEND_HI - BLEND_LO), 0.0, 1.0)
    w_syn = np.sin(k * np.pi / 2)
    w_real = np.cos(k * np.pi / 2)
    band = (r > BLEND_LO) & (r < BLEND_HI)
    if band.sum() > FS // 10:
        scale = np.sqrt((syn[band] ** 2).mean()) / (np.sqrt((real[band] ** 2).mean()) + 1e-9)
    else:
        scale = np.sqrt((syn ** 2).mean()) / (np.sqrt((real ** 2).mean()) + 1e-9)
    mix = w_real * real * scale + w_syn * syn
    write(OUT, mix * (0.8 / (np.abs(mix).max() + 1e-9)))
    print("wrote", OUT, "%.1f s, %d firings, real grains x%.2f to meet the synth in %.0f-%.0f rpm" % (
        m / FS, len(events), scale, BLEND_LO, BLEND_HI))


def write(path: str, y: np.ndarray) -> None:
    st = np.repeat((np.clip(y, -1, 1) * 32767).astype(np.int16)[:, None], 2, axis=1)
    o = wave.open(path, "wb")
    o.setnchannels(2)
    o.setsampwidth(2)
    o.setframerate(FS)
    o.writeframes(st.tobytes())
    o.close()


if __name__ == "__main__":
    main()
