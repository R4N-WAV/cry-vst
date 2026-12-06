#!/usr/bin/env python3
"""Hold variants on the owner's dry strings: band energy shares and time stability.

Renders 'Strings Dry.wav' at a constant transposition through the neutral core (no voicing) for FOLLOW and
several HOLD configurations, then reports per output band:
  share_dB   : 10 log10(band energy / total energy), Welch 8192 / half overlap, channel mean
  hold-follow: share difference vs FOLLOW (what the body correction adds or removes)
  mod_dB     : std over 100 ms frames of (HOLD band level - FOLLOW band level) in active frames: a proxy for
               pumping / instability of the correction (lower = steadier)
Stereo: side/mid power ratio per band (should stay near FOLLOW's: the correction is shared across channels).

    python3 tools/hold_real.py RENDER_BIN DRY.wav ST OUTDIR  name:set1,set2 ...
"""
import json
import os
import subprocess
import sys

import numpy as np
from scipy import signal
from scipy.io import wavfile

BANDS = [(25, 120), (120, 350), (350, 1000), (1000, 2500), (2500, 5000), (5000, 10000)]


def render(binary, src, dst, st, timbre, sets):
    cmd = [binary, "--in", src, "--out", dst, "--const", str(st), "--timbre", str(timbre), "--quality", "max"]
    for s in sets:
        cmd += ["--set", s]
    out = subprocess.run(cmd, check=True, capture_output=True, text=True).stdout
    return json.loads(out)["realtimeFactor"]


def shares(x, F):
    hz, p = signal.welch(x, fs=F, nperseg=8192, noverlap=4096, axis=0)
    p = p.mean(1)
    tot = p.sum()
    return [10 * np.log10(p[(hz >= lo) & (hz < hi)].sum() / tot) for lo, hi in BANDS]


def frame_levels(x, F):
    n = int(0.1 * F)
    f, t, Z = signal.stft(x.mean(1), fs=F, nperseg=4096, noverlap=4096 - n // 4)
    P = np.abs(Z) ** 2
    out = []
    for lo, hi in BANDS:
        out.append(10 * np.log10(P[(f >= lo) & (f < hi)].sum(0) + 1e-20))
    return np.array(out), P.sum(0)


def side_mid(x, F):
    res = []
    for lo, hi in BANDS:
        sos = signal.butter(4, [lo, hi], fs=F, btype="bandpass", output="sos")
        y = signal.sosfilt(sos, x, axis=0)
        m = y.mean(1); s = (y[:, 0] - y[:, 1]) / 2
        res.append(10 * np.log10((s @ s) / (m @ m)))
    return res


def main():
    binary, dry, st, outdir = sys.argv[1], sys.argv[2], float(sys.argv[3]), sys.argv[4]
    variants = [("follow", 0.0, [])]
    for v in sys.argv[5:]:
        name, _, sets = v.partition(":")
        variants.append((name, 1.0, [s for s in sets.split(",") if s]))
    os.makedirs(outdir, exist_ok=True)
    F, _ = wavfile.read(dry)
    res = {}
    lv = {}
    for name, timbre, sets in variants:
        dst = os.path.join(outdir, "%s_%+g.wav" % (name, st))
        rtf = render(binary, dry, dst, st, timbre, sets)
        _, y = wavfile.read(dst)
        y = y.astype(np.float64)
        lv[name], tot = frame_levels(y, F)
        res[name] = {"rtf": round(rtf, 3), "share_dB": [round(v, 2) for v in shares(y, F)],
                     "side_mid_dB": [round(v, 2) for v in side_mid(y, F)],
                     "peak_dBFS": round(20 * np.log10(np.abs(y).max()), 2), "rms_dBFS": round(10 * np.log10((y * y).mean()), 2)}
        if name == "follow":
            active = tot > tot.max() * 1e-4
    for name in res:
        if name == "follow":
            continue
        res[name]["hold_minus_follow_dB"] = [round(a - b, 2) for a, b in zip(res[name]["share_dB"], res["follow"]["share_dB"])]
        d = lv[name][:, active] - lv["follow"][:, active]
        res[name]["mod_dB"] = [round(float(np.std(r)), 2) for r in d]
    print(json.dumps({"bands": BANDS, "st": st, "results": res}, indent=1))


if __name__ == "__main__":
    main()
