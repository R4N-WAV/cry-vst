#!/usr/bin/env python3
"""Cry v1.6.0 stage probe: stereo width, mono fold and per-stage contribution of the private voicing.

Renders one stereo source through glide_render with: pitch only (voicing off), full voicing, and the full
voicing with one stage switched off at a time.  Reports side/mid energy ratio (S/M, dB) overall and above
1 kHz, mono-fold level relative to the stereo sum, and each stage's isolated difference level (full minus
stage-off) relative to the pitch-only output.  Sources (synthetic, deterministic):
  center  : the violin fixture as dual mono (S = 0)
  natural : violin with a 0.4 ms / -1 dB right copy, independent bow noise and a decorrelated room tail
  wide    : natural, with a deliberately strong side-only ambience (side > mid above 2 kHz)

    python3 tools/stage_probe.py RENDER_BIN [--st 7] [--bpm 120]
"""
import argparse, os, subprocess, sys, tempfile
import numpy as np
from scipy.io import wavfile
from scipy import signal
sys.path.insert(0, os.path.dirname(__file__))
from fixtures import read_wav
F = 48000
ROOT = os.path.join(os.path.dirname(__file__), "..")


def sources():
    x, _ = read_wav(os.path.join(ROOT, "fixtures/violin_scoop/source.wav"))
    x = x if x.ndim == 1 else x.mean(0)
    rng = np.random.default_rng(7)
    out = {"center": np.stack([x, x])}
    d = 19
    r = np.concatenate([np.zeros(d), x[:-d]]) * 10 ** (-1 / 20)
    def tail(seed):
        g = np.random.default_rng(seed).standard_normal(int(0.8 * F)) * np.exp(-np.arange(int(0.8 * F)) / (0.25 * F))
        return g / np.sqrt(np.sum(g ** 2))
    amb = 0.25 * np.std(x)
    L = x + amb * signal.fftconvolve(x, tail(1))[:len(x)] / np.std(x) * np.std(x) + 0.01 * np.std(x) * rng.standard_normal(len(x))
    R = r + amb * signal.fftconvolve(x, tail(2))[:len(x)] / np.std(x) * np.std(x) + 0.01 * np.std(x) * rng.standard_normal(len(x))
    out["natural"] = np.stack([L, R])
    hs = signal.sosfilt(signal.butter(4, 2000, "hp", fs=F, output="sos"), signal.fftconvolve(x, tail(3))[:len(x)])
    out["wide"] = np.stack([L + 0.6 * hs, R - 0.6 * hs])
    for k in out:
        out[k] = 0.25 * out[k] / np.abs(out[k]).max()
    return out


def render(b, x, st, voicing, taps_off, bpm):
    d = tempfile.mkdtemp()
    i, o = os.path.join(d, "i.wav"), os.path.join(d, "o.wav")
    wavfile.write(i, F, x.T.astype(np.float32))
    cmd = [b, "--in", i, "--out", o, "--const", str(st), "--quality", "max", "--voicing", "on" if voicing else "off", "--bpm", str(bpm)]
    if taps_off:
        cmd += ["--taps-off", taps_off]
    subprocess.run(cmd, check=True, capture_output=True)
    return wavfile.read(o)[1].astype(np.float64).T


def hp(x, fc):
    return signal.sosfilt(signal.butter(4, fc, "hp", fs=F, output="sos"), x, axis=-1)


def sm_db(y, fc=None):
    z = hp(y, fc) if fc else y
    z = z[:, int(0.5 * F):int(3.5 * F)]
    m, s = 0.5 * (z[0] + z[1]), 0.5 * (z[0] - z[1])
    return 10 * np.log10((np.sum(s ** 2) + 1e-30) / (np.sum(m ** 2) + 1e-30))


def lvl(y):
    y = y[..., int(0.5 * F):int(3.5 * F)]
    return 10 * np.log10(np.mean(y ** 2) + 1e-30)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("binary")
    ap.add_argument("--st", type=float, default=7.0)
    ap.add_argument("--bpm", type=float, default=120.0)
    a = ap.parse_args()
    for name, x in sources().items():
        base = render(a.binary, x, a.st, False, "", a.bpm)
        full = render(a.binary, x, a.st, True, "", a.bpm)
        print(f"[{name}] S/M dB (all / >1 kHz): dry {sm_db(x):+.2f}/{sm_db(x, 1000):+.2f}  pitch-only {sm_db(base):+.2f}/{sm_db(base, 1000):+.2f}  "
              f"full {sm_db(full):+.2f}/{sm_db(full, 1000):+.2f}")
        fold = lambda y: lvl(0.5 * (y[0] + y[1])) - lvl(y)
        print(f"   mono fold vs stereo level: dry {fold(x):+.2f}  pitch-only {fold(base):+.2f}  full {fold(full):+.2f} dB")
        for st in ("width", "echo", "sat", "eq"):
            off = render(a.binary, x, a.st, True, st, a.bpm)
            diff = full - off
            print(f"   {st:5s}: isolated contribution {lvl(diff) - lvl(base):+7.1f} dB re pitch-only;  S/M without it {sm_db(off):+.2f}/{sm_db(off, 1000):+.2f}")


if __name__ == "__main__":
    main()
