#!/usr/bin/env python3
"""Hold / Follow oracle with a known body (engineering pack §3, "Hold and Follow without an octave-sized EQ error").

A harmonic excitation (145 Hz, vibrato +-18 cents at 5 Hz, 1/h amplitudes) is filtered by a fixed body of three
resonators (450 / 1250 / 2600 Hz, known bandwidths).  Independent targets are synthesised directly:
  HOLD   : excitation at r*145 Hz through the SAME body
  FOLLOW : excitation at r*145 Hz through the body with centres and bandwidths scaled by r
The renderer transposes the 145 Hz input by -12 / +12 st with FORMANT Follow (timbre 0) or Hold (timbre 1).
Harmonic amplitudes are measured by complex demodulation along the known phase of each target harmonic
(phase-independent), in 50 ms windows over the sustained middle, and compared in dB, weighted by reference
energy with a -60 dB floor.  Reported: weighted median / 95th percentile |error| and the error by band.

    python3 tools/hold_oracle.py RENDER_BIN [--set key=value ...] [--tag name]
"""
import json
import os
import subprocess
import sys
import tempfile

import numpy as np
from scipy import signal
from scipy.io import wavfile

F = 48000
DUR = 4.0
F0 = 145.0
BODY = [(450.0, 60.0, 1.0), (1250.0, 110.0, 0.8), (2600.0, 220.0, 0.6)]   # centre, bandwidth, gain


def phase(r):
    t = np.arange(int(DUR * F)) / F
    f = r * F0 * 2 ** (18 / 1200 * np.sin(2 * np.pi * 5 * t))
    return 2 * np.pi * np.cumsum(f) / F, f


def excitation(r):
    ph, f = phase(r)
    x = np.zeros_like(ph)
    h = 1
    while True:
        fmax = h * f.max()
        if fmax > 0.45 * F:
            break
        taper = 1.0 if fmax < 0.40 * F else 0.5 * (1 + np.cos(np.pi * (fmax - 0.40 * F) / (0.05 * F)))
        x += taper * np.sin(h * ph) / h
        h += 1
    return x


def body(x, scale=1.0):
    y = 0.12 * x
    for fc, bw, g in BODY:
        fc2, bw2 = fc * scale, bw * scale
        b, a = signal.iirpeak(fc2, fc2 / bw2, fs=F)
        y += g * signal.lfilter(b, a, x)
    return y


def harmonic_amps(y, r, nh_max=60):
    """Amplitude of each harmonic k of the r-transposed excitation, per 50 ms window."""
    ph, f = phase(r)
    win = int(0.05 * F)
    a0, a1 = int(1.0 * F), int(3.5 * F)
    out = []
    for k in range(1, nh_max + 1):
        if k * r * F0 * 2 ** (18 / 1200) > 0.45 * F:
            break
        z = y[a0:a1] * np.exp(-1j * k * ph[a0:a1])
        n = (len(z) // win) * win
        m = np.abs(z[:n].reshape(-1, win).mean(1)) * 2
        out.append(m)
    return np.array(out)   # [harmonic, window]


def render(binary, x, const_st, timbre, sets):
    d = tempfile.mkdtemp()
    src, dst = os.path.join(d, "in.wav"), os.path.join(d, "out.wav")
    wavfile.write(src, F, (0.25 * x / np.abs(x).max()).astype(np.float32))
    cmd = [binary, "--in", src, "--out", dst, "--const", str(const_st), "--timbre", str(timbre), "--quality", "max"]
    for s in sets:
        cmd += ["--set", s]
    subprocess.run(cmd, check=True, capture_output=True)
    _, y = wavfile.read(dst)
    return y.astype(np.float64)


def compare(y, target, r):
    A = harmonic_amps(y, r)
    T = harmonic_amps(target, r)
    # global level: the shifter has no make-up gain; compare shapes after the best constant gain
    w = T ** 2
    floor = w.max() * 1e-6
    mask = w > floor
    g = np.sum(w[mask] * (20 * np.log10(T[mask] + 1e-12) - 20 * np.log10(A[mask] + 1e-12))) / np.sum(w[mask])
    err = 20 * np.log10(A + 1e-12) + g - 20 * np.log10(T + 1e-12)
    e = np.abs(err[mask]); ww = w[mask]
    o = np.argsort(e)
    cw = np.cumsum(ww[o]) / ww.sum()
    med = e[o][np.searchsorted(cw, 0.5)]
    p95 = e[o][np.searchsorted(cw, 0.95)]
    # by band of the target harmonic frequency
    bands = {}
    fk = np.arange(1, A.shape[0] + 1) * r * F0
    for lo, hi in [(0, 350), (350, 1000), (1000, 2500), (2500, 5000), (5000, 24000)]:
        sel = (fk >= lo) & (fk < hi)
        if sel.any():
            mm = mask[sel]
            if mm.any():
                bands["%d-%d" % (lo, hi)] = float(np.sum((err[sel] * w[sel])[mm]) / np.sum(w[sel][mm]))
    return float(med), float(p95), bands


def main():
    binary = sys.argv[1]
    sets, tag = [], "current"
    a = sys.argv[2:]
    i = 0
    while i < len(a):
        if a[i] == "--set":
            sets.append(a[i + 1]); i += 2
        elif a[i] == "--tag":
            tag = a[i + 1]; i += 2
        else:
            i += 1
    x = body(excitation(1.0))
    res = {"tag": tag, "sets": sets}
    for st, r in ((-12, 0.5), (12, 2.0)):
        tgt_hold = body(excitation(r))
        tgt_follow = body(excitation(r), scale=r)
        for mode, timbre in (("follow", 0.0), ("hold", 1.0)):
            y = render(binary, x, st, timbre, sets)
            yy = y if y.ndim == 1 else y.mean(1)
            for name, tgt in (("vsHoldTarget", tgt_hold), ("vsFollowTarget", tgt_follow)):
                med, p95, bands = compare(yy, tgt, r)
                res["%+d_%s_%s" % (st, mode, name)] = {"median_dB": round(med, 2), "p95_dB": round(p95, 2),
                                                       "band_mean_err_dB": {k: round(v, 2) for k, v in bands.items()}}
    print(json.dumps(res, indent=1))


if __name__ == "__main__":
    main()
