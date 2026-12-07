#!/usr/bin/env python3
"""Measures the pitch of every file in listening/cry/ against the PITCH lane and draws pitch_plot.png per item.

    python3 tools/check_cry_listening.py [listening/cry]

Sines are measured exactly from the phase of the analytic signal (5 ms average). The violin is measured with a harmonic-sum tracker (tools/glide_metrics.py, 4096-point windows, so fast
slides look smoothed by the window: compare Cry with the reference, which goes through the same tracker).
Cry's error is reported against the reference (the synthesiser playing the slide itself), which carries the
same vibrato, so vibrato cancels out of the comparison.
"""
import json
import os
import sys

import numpy as np

sys.path.insert(0, os.path.dirname(__file__))
import fixtures  # noqa: E402
from glide_metrics import harmonic_pitch_track  # noqa: E402

import matplotlib  # noqa: E402
matplotlib.use("Agg")
import matplotlib.pyplot as plt  # noqa: E402

F = 48000
D = sys.argv[1] if len(sys.argv) > 1 else os.path.join(os.path.dirname(__file__), "..", "listening", "cry")


def sine_track(x, hop=240, smooth=0.005):
    """Instantaneous frequency of a single sine from the analytic signal's phase (exact for a sine),
    averaged over 5 ms. Returns (centres, semitones re 440 Hz)."""
    X = np.fft.fft(x)
    h = np.zeros(len(x)); h[0] = 1; h[1:(len(x) + 1) // 2] = 2
    if len(x) % 2 == 0:
        h[len(x) // 2] = 1
    ph = np.unwrap(np.angle(np.fft.ifft(X * h)))
    f = np.gradient(ph) * F / (2 * np.pi)
    k = int(smooth * F)
    f = np.convolve(f, np.ones(k) / k, "same")
    cs = np.arange(2048, len(x) - 2048, hop)
    return cs, 12 * np.log2(np.maximum(f[cs], 1.0) / 440.0)


def load_curve(p, n):
    bp = np.loadtxt(p, delimiter=",", comments="#")
    t = np.arange(n) / F
    return np.interp(t, bp[:, 0], bp[:, 1])


report = []
for item in sorted(x for x in os.listdir(D) if os.path.isdir(os.path.join(D, x))):
    d = os.path.join(D, item)
    files = {k: fixtures.read_wav(os.path.join(d, k + ".wav"))[0][0] for k in
             ("00_dry", "01_cry_formant_follow", "02_cry_formant_hold", "03_reference_played_slide")}
    n = len(files["00_dry"])
    p = load_curve(os.path.join(d, "pitch_curve.csv"), n)
    target = 440.0 * 2 ** (p / 12)
    tracks = {}
    for k, x in files.items():
        tgt = np.full(n, 440.0) if k == "00_dry" else target
        if "sine" in item:
            tracks[k] = sine_track(x)
        else:
            cs, hz = harmonic_pitch_track(x, tgt, nh=4)
            tracks[k] = (cs, 12 * np.log2(hz / 440.0))
    cs = tracks["03_reference_played_slide"][0]
    ref = tracks["03_reference_played_slide"][1]
    loud = np.array([np.sqrt(np.mean(files["00_dry"][max(0, c - 2048):c + 2048] ** 2)) for c in cs])
    valid = loud > 0.1 * loud.max()   # skip the fade in/out
    moving = np.convolve((np.abs(np.gradient(p)) > 1e-9).astype(float), np.ones(4097), "same")[cs] > 0
    row = {"item": item}
    for k in ("01_cry_formant_follow", "02_cry_formant_hold"):
        e = 100 * (tracks[k][1] - ref)
        ok = valid & np.isfinite(e)
        row[k] = {"held_median_cents": round(float(np.nanmedian(np.abs(e[ok & ~moving]))), 2),
                  "held_p95_cents": round(float(np.nanpercentile(np.abs(e[ok & ~moving]), 95)), 2),
                  "sliding_median_cents": round(float(np.nanmedian(np.abs(e[ok & moving]))), 2) if (ok & moving).any() else None}
    report.append(row)
    print(json.dumps(row))
    fig, ax = plt.subplots(figsize=(10, 3.6), dpi=110)
    t = cs / F
    ax.plot(np.arange(n) / F, p, color="#999999", lw=4, alpha=0.5, label="PITCH lane (automation)")
    for k, c, lab in (("00_dry", "#bbbbbb", "dry (held note)"), ("03_reference_played_slide", "#2b6cb0", "reference: slide played by the synth"),
                      ("01_cry_formant_follow", "#e07b00", "Cry, FORMANT FOLLOW"), ("02_cry_formant_hold", "#7a3db8", "Cry, FORMANT HOLD")):
        y = np.where(valid, tracks[k][1], np.nan)
        ax.plot(t, y, color=c, lw=1.2, ls="--" if k == "02_cry_formant_hold" else "-", label=lab)
    ax.set_xlabel("seconds"); ax.set_ylabel("semitones from A4 (440 Hz)")
    ax.set_title(item.replace("_", " "))
    ax.grid(alpha=0.3); ax.legend(fontsize=7, loc="best")
    fig.tight_layout(); fig.savefig(os.path.join(d, "pitch_plot.png")); plt.close(fig)
with open(os.path.join(D, "pitch_check.json"), "w") as f:
    json.dump(report, f, indent=2)
