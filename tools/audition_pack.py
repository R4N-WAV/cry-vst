#!/usr/bin/env python3
"""Cry v1.6.0 blinded owner audition pack (Data Pack §9).

Renders every excerpt through two engine builds (v1.5.0 baseline and the v1.6.0 candidate) with the same
automation curve, aligns them (the harness trims the reported latency, identical in both: 6167 samples),
applies ONE fixed gain per file so the active-region loudness agrees (RMS over samples above -50 dBFS
of the louder render, within 0.2 dB), and writes shuffled A/B files plus one A/A catch item.  The answer key
goes to a separate folder.  Test-only stems (v1.6.0, one voicing stage at a time) are written openly labelled.

    python3 tools/audition_pack.py BASE_RENDER CAND_RENDER OUTDIR [--seed N]
"""
import argparse
import json
import os
import random
import subprocess
import tempfile

import numpy as np
from scipy.io import wavfile

F = 48000
FIX = os.path.join(os.path.dirname(__file__), "..", "fixtures")

# name, fixture, formant (1 Hold, 0 Follow), question
ITEMS = [
    ("01_violin_scoop_hold", "violin_scoop", 1, "Which sounds more like the player slid to this note? Where do you first hear the processor?"),
    ("02_violin_up3_hold", "violin_up3", 1, "Which preserves the body / vowel of the violin while the pitch moves?"),
    ("03_violin_up3_follow", "violin_up3", 0, "Which sounds more like the player slid? (Follow: body moves with the pitch in both)"),
    ("04_flute_up_follow", "flute_up", 0, "Which has the clearer tape repeat without losing the next attack?"),
    ("05_808_up_hold", "bass808_up", 1, "Which is fuller without sounding distorted or losing the sub?"),
    ("06_stereo_pad_hold", "stereo_guard", 1, "Where did the stereo image move? Which keeps the image you would expect?"),
    ("07_guitar_doublestop_hold", "guitar_doublestop", 1, "Which sounds more like a real bend of both strings?"),
]


def render(binary, fixture, formant, extra=()):
    d = tempfile.mkdtemp()
    out = os.path.join(d, "o.wav")
    cmd = [binary, "--in", os.path.join(FIX, fixture, "source.wav"), "--out", out, "--curve",
           os.path.join(FIX, fixture, "curve.csv"), "--timbre", str(formant), "--quality", "max",
           "--voicing", "on", "--bpm", "120", "--bits", "32", *extra]
    subprocess.run(cmd, check=True, capture_output=True)
    _, y = wavfile.read(out)
    y = y.astype(np.float64)
    return y if y.ndim == 2 else np.stack([y, y], 1)


def active_rms(y, ref):
    a = np.abs(ref).max(1) > 10 ** (-50 / 20)
    return float(np.sqrt(np.mean(y[a] ** 2)))


def write(path, y):
    wavfile.write(path, F, np.clip(y, -1, 1).astype(np.float32))


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("base"); ap.add_argument("cand"); ap.add_argument("out")
    ap.add_argument("--seed", type=int, default=160)
    a = ap.parse_args()
    rng = random.Random(a.seed)
    pack, key, stems = (os.path.join(a.out, s) for s in ("pack", "answer_key", "stems_test_only"))
    for p in (pack, key, stems):
        os.makedirs(p, exist_ok=True)
    answers, ratings = {}, ["item,file,question,preference (A/B/same),first time you hear the processor (s),notes"]
    items = list(ITEMS)
    catch = rng.choice(items)
    items.append(("08_" + catch[0][3:] + "_catch", catch[1], catch[2], catch[3]))
    for name, fx, q, question in items:
        base = render(a.base, fx, q)
        cand = render(a.cand, fx, q)
        if name.endswith("_catch"):
            base = cand.copy()   # A/A: both files are the v1.6.0 render
        n = min(len(base), len(cand))
        base, cand = base[:n], cand[:n]
        ref = np.maximum(np.abs(base), np.abs(cand))
        target = max(active_rms(base, ref), active_rms(cand, ref))
        gains = {}
        for tag, y in (("v1.5.0", base), ("v1.6.0", cand)):
            g = target / max(active_rms(y, ref), 1e-12)
            gains[tag] = g
        peak = max(np.abs(base).max() * gains["v1.5.0"], np.abs(cand).max() * gains["v1.6.0"])
        trim = min(1.0, 10 ** (-1 / 20) / peak)   # common trim keeps both under -1 dBFS
        order = ["v1.5.0", "v1.6.0"]
        rng.shuffle(order)
        d = os.path.join(pack, name)
        os.makedirs(d, exist_ok=True)
        _, dry = wavfile.read(os.path.join(FIX, fx, "source.wav"))
        dry = dry.astype(np.float64)
        dry = dry if dry.ndim == 2 else np.stack([dry, dry], 1)
        write(os.path.join(d, "00_DRY_not_blind.wav"), dry * trim)
        for letter, tag in zip("AB", order):
            y = (base if tag == "v1.5.0" else cand) * gains[tag] * trim
            write(os.path.join(d, letter + ".wav"), y)
            ratings.append(f"{name},{letter}.wav,\"{question}\",,,")
        answers[name] = {"A": order[0], "B": order[1], "catch_A_A": name.endswith("_catch"),
                         "gain_dB": {k: round(20 * np.log10(v * trim), 2) for k, v in gains.items()},
                         "fixture": fx, "formant": "Hold" if q else "Follow", "curve": f"fixtures/{fx}/curve.csv"}
        if name.endswith("_catch"):
            answers[name]["A"] = answers[name]["B"] = "v1.6.0"
    with open(os.path.join(pack, "RATINGS.csv"), "w") as f:
        f.write("\n".join(ratings) + "\n")
    with open(os.path.join(key, "answer_key.json"), "w") as f:
        json.dump(answers, f, indent=1)
    # test-only stems: v1.6.0 violin scoop, Hold; full voicing, pitch only, and each stage alone
    fx = "violin_scoop"
    full = render(a.cand, fx, 1)
    write(os.path.join(stems, "violin_scoop_full_v160.wav"), full)
    write(os.path.join(stems, "violin_scoop_pitch_only_v160.wav"), render(a.cand, fx, 1, ("--taps-off", "sat,eq,echo,width")))
    for stage in ("sat", "eq", "echo"):
        others = ",".join(s for s in ("sat", "eq", "echo", "width") if s != stage)
        write(os.path.join(stems, f"violin_scoop_{stage}_only_v160.wav"), render(a.cand, fx, 1, ("--taps-off", others)))
    print(json.dumps({k: (v["A"], v["B"]) for k, v in answers.items()}))


if __name__ == "__main__":
    main()
