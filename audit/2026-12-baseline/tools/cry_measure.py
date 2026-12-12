#!/usr/bin/env python3
"""Cry baseline: pitch trajectory following an automation curve (glide_render = engine harness)."""
import json, os, subprocess, sys, time, wave
import numpy as np
import matplotlib; matplotlib.use("Agg"); import matplotlib.pyplot as plt
R, OUT = sys.argv[1], sys.argv[2]; T = OUT + "/tmp"; os.makedirs(T, exist_ok=True); FS = 48000

def wr(path, x):
    with wave.open(path, "wb") as w:
        w.setnchannels(1); w.setsampwidth(2); w.setframerate(FS); w.writeframes((np.clip(x, -1, 1) * 32767).astype("<i2").tobytes())
def rd(path):
    from scipy.io import wavfile
    sr, x = wavfile.read(path); x = x.astype(float)
    if x.dtype.kind != "f" and np.max(np.abs(x)) > 2: x /= 32768.0
    return x[:, 0] if x.ndim > 1 else x

def f0_track(x, hop=480, win=2048, fmin=80, fmax=900):
    out = []
    for s in range(0, len(x) - win, hop):
        f = x[s:s + win] * np.hanning(win); ac = np.fft.irfft(np.abs(np.fft.rfft(f, 2 * win)) ** 2)[:win]
        lo, hi = int(FS / fmax), int(FS / fmin); k = lo + np.argmax(ac[lo:hi])
        if 1 <= k < win - 1:
            a, b, c = ac[k - 1], ac[k], ac[k + 1]; k = k + 0.5 * (a - c) / (a - 2 * b + c + 1e-20)
        out.append(((s + win / 2) / FS, FS / k if ac[0] > 1e-9 else np.nan))
    return np.array(out)

t = np.arange(int(5 * FS)) / FS
x = sum(0.15 / k * np.sin(2 * np.pi * 220 * k * t) for k in range(1, 7))
wr(T + "/in.wav", x)
curve = [(0, 0), (1, 0), (2, 7), (3, 7), (3, -5), (5, -5)]
open(T + "/curve.csv", "w").write("\n".join(f"{a},{b}" for a, b in curve) + "\n")
def expected(tt):
    xs = [c[0] for c in curve]; ys = [c[1] for c in curve]
    return np.array([ys[max(i for i in range(len(xs)) if xs[i] <= v)] if v >= 3 else np.interp(v, xs[:4], ys[:4]) for v in tt])
res = {}
fig, ax = plt.subplots(figsize=(8, 3.3))
for q in ("online", "max"):
    t0 = time.time()
    r = subprocess.run([R, "--in", T + "/in.wav", "--out", T + f"/out_{q}.wav", "--curve", T + "/curve.csv", "--quality", q], capture_output=True, text=True)
    el = time.time() - t0
    if r.returncode != 0: res[q] = dict(error=r.stderr[-400:]); continue
    y = rd(T + f"/out_{q}.wav"); tr = f0_track(y)
    st = 12 * np.log2(tr[:, 1] / 220.0); ex = expected(tr[:, 0])
    def err(a, b):
        m = (tr[:, 0] >= a) & (tr[:, 0] <= b) & np.isfinite(st); return float(np.max(np.abs(st[m] - ex[m]))) * 100
    res[q] = dict(render_seconds=round(el, 2), realtime_factor=round(el / 5.0, 3), steady0_max_err_cents=round(err(0.2, 0.95), 1),
                  ramp_max_err_cents=round(err(1.1, 1.9), 1), hold_p7_max_err_cents=round(err(2.1, 2.95), 1), after_step_m5_max_err_cents=round(err(3.15, 4.8), 1),
                  stderr=r.stderr.strip()[-300:])
    ax.plot(tr[:, 0], st, lw=1.2, label=f"output f0, quality={q}")
ax.plot(t[::480], expected(t[::480]), "k--", lw=0.8, label="automation curve")
ax.set_xlabel("time (s)"); ax.set_ylabel("semitones re 220 Hz"); ax.grid(alpha=.3); ax.legend(fontsize=7)
ax.set_title("Cry engine: harmonic tone 220 Hz, curve 0 → +7 (ramp 1–2 s) → step to −5 at 3 s")
fig.tight_layout(); fig.savefig(OUT + "/cry_pitch.png", dpi=150)
json.dump(res, open(OUT + "/cry_measure.json", "w"), indent=1); print(json.dumps(res, indent=1))
