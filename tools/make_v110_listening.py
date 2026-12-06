#!/usr/bin/env python3
"""Cry v1.1.0 listening set: v1.0.0 vs v1.1.0 vs the exact oracle, blind, level-matched.

    python3 tools/make_v110_listening.py [--renders work/v110/m] [--out listening/v1.1.0] [--seed N]

Uses the renders of work/v110/matrix.sh (and <fixture>_dry.wav: cry_bench --scenario zero): for every fixture/gesture/formant, the same input and pitch
command through
  v1.0.0   the released engine (commit 86d4217)
  v1.1.0   this release (shared synthesis, what Cry plays and exports)
  exact    the v1.1.0 engine with every region on the exact per-region path: the offline reference
           (v1.0.0's algorithm with its stale-phasor bug fixed)
plus the dry input (pitch 0: exactly the input, delayed) as a non-blind reference.

Per item the three processed files get the labels A, B, C in an order drawn from the seed; the key is
written to OUT/answer_key/ only. Files: 48 kHz 24-bit, left channel (the right channel of the mono
fixtures is a derived copy), the plug-in latency removed so every file is sample-aligned with the dry
file, each normalised to -20 LUFS integrated (ITU-R BS.1770-4) with one constant gain per file; if a
file would peak above -1 dBFS the whole item is lowered together.
"""
import argparse
import json
import os
import random
import secrets
import sys

import numpy as np

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.normpath(os.path.join(HERE, ".."))
sys.path.insert(0, HERE)
from make_listening_pack import integrated_lufs, write_wav24  # noqa: E402
from null_compare import read_wav  # noqa: E402

LATENCY = 6143
TARGET_LUFS, PEAK_CEIL_DB = -20.0, -1.0
GESTURES = {
    "scoop": "fast scoop: 0 -> +3 st in 100 ms, hold 400 ms, back to 0 in 100 ms, rest 400 ms; repeats each second",
    "sweep": "continuous triangle -3 .. +3 st, 3 st/s, through zero; 4 s period",
    "toggle": "steps: 0 st for 1 s, +3 st for 1 s, repeating",
    "hold3": "+3 st held from the start",
    "first": "0 st for 2 s, then +0.01 st (one cent) held: the smallest bend must not be lost",
}
ITEMS = [   # (folder, fixture, gesture, formant, note)
    ("01_violin_scoop", "violin_up3", "scoop", "follow", "exposed violin A4 with vibrato and bow noise"),
    ("02_violin_sweep", "violin_up3", "sweep", "follow", "exposed violin A4"),
    ("03_violin_scoop_HOLD", "violin_up3", "scoop", "hold", "violin, FORMANT on HOLD"),
    ("04_flute_scoop", "flute_up", "scoop", "follow", "soft flute D5 with breath"),
    ("05_flute_toggle", "flute_up", "toggle", "follow", "flute, abrupt 0/+3 steps"),
    ("06_808_scoop", "bass808_up", "scoop", "follow", "41 Hz 808"),
    ("07_808_toggle", "bass808_up", "toggle", "follow", "808, abrupt 0/+3 steps"),
]


def load_left(path):
    x, sr = read_wav(path)
    return x[LATENCY:, 0], sr


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--renders", default=os.path.join(ROOT, "work", "v110", "m"))
    ap.add_argument("--out", default=os.path.join(ROOT, "listening", "v1.1.0"))
    ap.add_argument("--seed", type=int, default=None)
    a = ap.parse_args()
    seed = a.seed if a.seed is not None else secrets.randbits(32)
    rng = random.Random(seed)
    pack, keyd = os.path.join(a.out, "pack"), os.path.join(a.out, "answer_key")
    os.makedirs(pack, exist_ok=True)
    os.makedirs(keyd, exist_ok=True)
    key = {"seed": seed, "latency_removed_samples": LATENCY, "target_lufs": TARGET_LUFS, "items": {}}
    rows = ["item,file,does it sound like the same instrument making the bend? (1-5),where does an artifact start (s)?,usable in a mix? (y/n),notes"]
    for folder, fx, sc, fm, note in ITEMS:
        tag = "%s_%s_%s" % (fx, sc, fm)
        sig = {v: load_left(os.path.join(a.renders, "%s_%s.wav" % (tag, v))) for v in ("v100", "v110", "exact")}
        # dry: the same harness with pitch 0 (scenario zero), which is the input delayed exactly
        dry, sr = load_left(os.path.join(a.renders, "%s_dry.wav" % fx))
        n = min(len(dry), *(len(s[0]) for s in sig.values()))
        names = ["v100", "v110", "exact"]
        order = names[:]
        rng.shuffle(order)
        labels = dict(zip("ABC", order))
        files = {"DRY": dry[:n]}
        files.update({lab: sig[v][0][:n] for lab, v in labels.items()})
        gains = {k: 10 ** ((TARGET_LUFS - integrated_lufs(x, sr)) / 20) for k, x in files.items()}
        peak = max(np.max(np.abs(x)) * gains[k] for k, x in files.items())
        trim = min(1.0, 10 ** (PEAK_CEIL_DB / 20) / peak)
        d = os.path.join(pack, folder)
        os.makedirs(d, exist_ok=True)
        for k, x in files.items():
            fn = "00_DRY_not_blind.wav" if k == "DRY" else "%s.wav" % k
            write_wav24(os.path.join(d, fn), x * gains[k] * trim, sr)
            if k != "DRY":
                rows.append("%s,%s,,,," % (folder, fn))
        key["items"][folder] = {"labels": labels, "fixture": fx, "gesture": sc, "gesture_def": GESTURES[sc], "formant": fm,
                                "source": "fixtures/%s/source.wav (SYNTHETIC)" % fx, "note": note,
                                "gain_db": {k: 20 * np.log10(g * trim) for k, g in gains.items()},
                                "item_trim_db": 20 * np.log10(trim)}
        print("%-22s %s" % (folder, "  ".join("%s=?" % l for l in "ABC")))
    with open(os.path.join(pack, "RATINGS.csv"), "w") as f:
        f.write("\n".join(rows) + "\n")
    with open(os.path.join(keyd, "answer_key.json"), "w") as f:
        json.dump(key, f, indent=1)
    with open(os.path.join(keyd, "ANSWER_KEY.md"), "w") as f:
        f.write("# Cry v1.1.0 listening set: answer key (open only after rating)\n\nseed %d\n\n| item | A | B | C | gesture | formant |\n|---|---|---|---|---|---|\n" % seed)
        for folder, it in key["items"].items():
            nm = {"v100": "v1.0.0", "v110": "v1.1.0", "exact": "exact oracle"}
            f.write("| %s | %s | %s | %s | %s | %s |\n" % (folder, nm[it["labels"]["A"]], nm[it["labels"]["B"]], nm[it["labels"]["C"]], it["gesture"], it["formant"]))
    print("seed", seed, "->", a.out)


main()
