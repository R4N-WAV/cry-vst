#!/usr/bin/env python3
"""Cry v1.6.0 Hold/Follow dual-template fixture (Data Pack §5, "Executed check", extended).

A stationary harmonic comb (off-bin fundamentals 97 / 137 Hz, optional vibrato) is shaped by a known body
    Edb(f) = 14 exp(-0.5((f-700)/100)^2) + 12 exp(-0.5((f-1800)/180)^2)        (dB amplitude)
and rendered through the engine at constant shifts with FORMANT Follow (timbre 0) and Hold (timbre 1).
For every destination partial F = r k f0 the rendered amplitude is fitted by complex demodulation along the
known destination phase (0.5 s windows over the sustained middle).  Two templates:
    Follow target (moving body):   Edb(F / r)
    Hold   target (stationary):    Edb(F)
Each error is the RMS over supported partials (200..4000 Hz) after removing one common gain.
Also reports Hold-Follow contrast at the 700 Hz and 1400 Hz destinations, the resonance location
(destination frequency of the strongest partial near the first formant) and the expected contrast.

    python3 tools/formant_fixture.py RENDER_BIN [--f0 97] [--shifts -12,-7,7,12] [--vibrato 0] [--set k=v]
"""
import argparse
import json
import os
import subprocess
import tempfile

import numpy as np
from scipy.io import wavfile

F = 48000
DUR = 3.0


def edb(f):
    return 14 * np.exp(-0.5 * ((f - 700) / 100) ** 2) + 12 * np.exp(-0.5 * ((f - 1800) / 180) ** 2)


def phase(f0, r, vib_cents):
    t = np.arange(int(DUR * F)) / F
    f = r * f0 * 2 ** (vib_cents / 1200 * np.sin(2 * np.pi * 5.3 * t))
    return 2 * np.pi * np.cumsum(f) / F


def source(f0, vib, noise=0.0, tilt_db_oct=0.0, seed=1):
    ph = phase(f0, 1.0, vib)
    x = np.zeros_like(ph)
    k = 1
    rng = np.random.default_rng(seed)
    while k * f0 < 0.40 * F:
        a = 10 ** ((edb(k * f0) + tilt_db_oct * np.log2(k)) / 20)
        x += a * np.sin(k * ph + rng.uniform(0, 2 * np.pi))
        k += 1
    if noise > 0:
        x += noise * rng.standard_normal(len(x)) * np.std(x)
    return 0.125 * x / np.abs(x).max()


def render(binary, x, st, timbre, sets, voicing=False):
    d = tempfile.mkdtemp()
    src, dst = os.path.join(d, "in.wav"), os.path.join(d, "out.wav")
    wavfile.write(src, F, np.stack([x, x], 1).astype(np.float32))
    cmd = [binary, "--in", src, "--out", dst, "--const", str(st), "--timbre", str(timbre), "--quality", "max"]
    if voicing:
        cmd += ["--voicing", "on"]
    for s in sets:
        cmd += ["--set", s]
    subprocess.run(cmd, check=True, capture_output=True)
    _, y = wavfile.read(dst)
    y = y.astype(np.float64)
    return y.mean(1) if y.ndim == 2 else y


def partial_db(y, f0, r, vib):
    ph = phase(f0, r, vib)
    a0, a1 = int(1.0 * F), int(2.5 * F)
    out, fk = [], []
    k = 1
    while k * r * f0 < 0.40 * F:
        z = y[a0:a1] * np.exp(-1j * k * ph[a0:a1])
        out.append(20 * np.log10(2 * np.abs(z.mean()) + 1e-12))
        fk.append(k * r * f0)
        k += 1
    return np.array(fk), np.array(out)


def rms_err(meas, target, sel):
    d = meas[sel] - target[sel]
    d = d - d.mean()
    return float(np.sqrt(np.mean(d ** 2)))


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("binary")
    ap.add_argument("--f0", type=float, default=97.0)
    ap.add_argument("--shifts", default="-12,-7,7,12")
    ap.add_argument("--vibrato", type=float, default=0.0)
    ap.add_argument("--noise", type=float, default=0.0)
    ap.add_argument("--tilt", type=float, default=0.0)
    ap.add_argument("--voicing", action="store_true")
    ap.add_argument("--set", action="append", default=[])
    a = ap.parse_args()
    x = source(a.f0, a.vibrato, a.noise, a.tilt)
    res = {"f0": a.f0, "vibrato_cents": a.vibrato, "noise": a.noise, "tilt_db_oct": a.tilt, "sets": a.set, "shifts": {}}
    for st in [float(s) for s in a.shifts.split(",")]:
        r = 2 ** (st / 12)
        row = {}
        meas = {}
        for mode, q in (("follow", 0.0), ("hold", 1.0)):
            y = render(a.binary, x, st, q, a.set, a.voicing)
            fk, db = partial_db(y, a.f0, r, a.vibrato)
            meas[mode] = db
        sel = (fk >= 200) & (fk <= 4000)
        exc = a.tilt * np.log2(fk / (r * a.f0))   # excitation tilt travels with the harmonic number
        t_follow, t_hold = edb(fk / r) + exc, edb(fk) + exc
        for mode in ("follow", "hold"):
            row[mode] = {"err_vs_follow_template_dB": round(rms_err(meas[mode], t_follow, sel), 3),
                         "err_vs_hold_template_dB": round(rms_err(meas[mode], t_hold, sel), 3)}
        diff = meas["hold"] - meas["follow"]
        exp = t_hold - t_follow
        row["hold_minus_follow_rms_dB"] = round(float(np.sqrt(np.mean((diff[sel] - diff[sel].mean()) ** 2))), 3)
        row["expected_contrast_rms_dB"] = round(float(np.sqrt(np.mean((exp[sel] - exp[sel].mean()) ** 2))), 3)
        # where is the first resonance? strongest partial in 300..2000 Hz, per mode
        band = (fk > 300) & (fk < 1500)
        for mode in ("follow", "hold"):
            row[mode]["resonance_Hz"] = round(float(fk[band][np.argmax(meas[mode][band])]), 1)
        res["shifts"]["%+g" % st] = row
    print(json.dumps(res, indent=1))


if __name__ == "__main__":
    main()
