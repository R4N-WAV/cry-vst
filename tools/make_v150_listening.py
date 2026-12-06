#!/usr/bin/env python3
"""Cry v1.5.0 blinded listening set, built from identical dry input.

    python3 tools/make_v150_listening.py --v110 V110_RENDER_BIN --v150 V150_RENDER_BIN [--out listening/v1.5.0] [--seed N]

Arms (every arm gets the same unaltered input samples and the same per-sample pitch command):
  v1.1.0        the shipped engine (tag v1.1.0, Max path = what the v1.1.0 plug-in plays and exports)
  v1.5.0-core   v1.5.0 pitch core, private voicing off (the engine change alone)
  v1.5.0        the full v1.5.0 product at MIX 100 % (what the plug-in plays)
  Waves         NOT AVAILABLE on this input: the licensed SoundShifter could not be run here. The owner's
                historical SoundShifter / Cry v1.1.0 WAVs are copied unchanged (level-matched copies too) into
                historical_anchors/ as a non-blind reference only. Apples-to-apples Waves arms are outstanding.

Per item the arms are labelled A/B/C in an order drawn from the seed; the key is written only to
OUT/answer_key/.  Raw renders (original gain, latency removed) go to RAW (not part of the pack).  Pack files:
48 kHz, 24-bit, stereo, each normalised by one constant gain to -23 LUFS integrated (BS.1770-4); if any file
of an item would peak above -1 dBFS the whole item is lowered together.  Before anything is written every render
is screened: finite, peak below 0 dBFS, no output-guard fault (v1.5.0 arms).  A failed screen stops the build.
"""
import argparse
import json
import os
import random
import secrets
import shutil
import subprocess
import sys
import tempfile

import numpy as np
from scipy.io import wavfile

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.normpath(os.path.join(HERE, ".."))
sys.path.insert(0, HERE)
from make_listening_pack import integrated_lufs, write_wav24  # noqa: E402

TARGET, CEIL = -23.0, -1.0
OWNER = "/home/user/fixtures_owner"
DRY = os.path.join(OWNER, "Strings Dry.wav")


def strings_curve(kind):
    """(seconds, semitones) breakpoints."""
    if kind == "m12":
        return [(0, -12.0)]
    if kind == "p12":
        return [(0, 12.0)]
    if kind == "slide":   # the same bow travelling down an octave and back: 0 -> -12 -> 0, with holds
        return [(0, 0.0), (1.5, 0.0), (3.0, -12.0), (6.0, -12.0), (7.5, 0.0), (12, 0.0)]
    if kind == "moves":   # tiny bends, +-6, fast reversals, through zero
        return [(0, 0.0), (1.0, 0.01), (2.0, -0.01), (3.0, 0.0), (3.5, 6.0), (4.5, 6.0), (4.7, -6.0), (5.0, 6.0),
                (5.3, -6.0), (6.5, -6.0), (7.0, 0.0), (8.0, 0.0), (8.4, -3.0), (8.8, 3.0), (9.2, -3.0), (10.0, 0.0)]
    raise ValueError(kind)


ITEMS = [  # folder, source, (start s, length s), curve, timbre, note
    ("01_strings_-12_HOLD", "strings", (0.0, 12.0), "m12", 1, "owner's dry strings, -12 st, FORMANT HOLD"),
    ("02_strings_-12_FOLLOW", "strings", (0.0, 12.0), "m12", 0, "owner's dry strings, -12 st, FORMANT FOLLOW"),
    ("03_strings_slide_HOLD", "strings", (0.0, 12.0), "slide", 1, "0 -> -12 -> 0 st slide with holds, HOLD"),
    ("04_strings_moves_FOLLOW", "strings", (0.0, 12.0), "moves", 0, "+-1 cent, +-6 st, fast reversals through zero, FOLLOW"),
    ("05_strings_+12_FOLLOW", "strings", (0.0, 12.0), "p12", 0, "+12 st, FOLLOW"),
    ("06_flute_HOLD", "fixtures/flute_up", None, "fixture", 1, "synthetic flute with breath, fixture bend (+2, +7, return), HOLD"),
    ("07_808_FOLLOW", "fixtures/bass808_down", None, "fixture", 0, "synthetic 808 with pitch decay, fixture bend, FOLLOW"),
    ("08_HELDOUT_strings_-12_HOLD", "strings", (14.0, 12.0), "m12", 1, "HELD-OUT passage (14-26 s of the dry file), -12 st, HOLD"),
]


def write_curve(path, bp):
    with open(path, "w") as f:
        for t, v in bp:
            f.write("%.6f,%.6f\n" % (t, v))


def render(binary, src, curve, timbre, out, extra):
    cmd = [binary, "--in", src, "--out", out, "--curve", curve, "--timbre", str(timbre), "--quality", "max"] + extra
    res = subprocess.run(cmd, check=True, capture_output=True, text=True).stdout
    return json.loads(res)


def read(path):
    sr, x = wavfile.read(path)
    x = x.astype(np.float64)
    if x.ndim == 1:
        x = np.stack([x, x], 1)
    return sr, x


def screen(name, arm, x, info):
    problems = []
    if not np.all(np.isfinite(x)):
        problems.append("non-finite samples")
    pk = 20 * np.log10(max(np.abs(x).max(), 1e-12))
    if pk >= 0.0:
        problems.append("peak %.2f dBFS" % pk)
    st = info.get("stats", {})
    if st.get("guardFaults", 0):
        problems.append("output guard faults %d" % st["guardFaults"])
    if problems:
        raise SystemExit("SCREEN FAILED %s / %s: %s" % (name, arm, "; ".join(problems)))
    return pk


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--v110", required=True)
    ap.add_argument("--v150", required=True)
    ap.add_argument("--out", default=os.path.join(ROOT, "listening", "v1.5.0"))
    ap.add_argument("--raw", default=os.path.join(ROOT, "work", "v150_listening_raw"))
    ap.add_argument("--seed", type=int, default=None)
    a = ap.parse_args()
    seed = a.seed if a.seed is not None else secrets.randbits(32)
    rng = random.Random(seed)
    pack, keyd = os.path.join(a.out, "pack"), os.path.join(a.out, "answer_key")
    for d in (pack, keyd, a.raw):
        os.makedirs(d, exist_ok=True)
    tmp = tempfile.mkdtemp()
    sr, dry = read(DRY)
    arms = [("v1.1.0", a.v110, []), ("v1.5.0-core", a.v150, []), ("v1.5.0", a.v150, ["--voicing", "on", "--mix", "1", "--bpm", "120"])]
    key = {"seed": seed, "target_lufs": TARGET, "items": {}}
    for folder, source, seg, ckind, timbre, note in ITEMS:
        if source == "strings":
            s0, ln = seg
            x = dry[int(s0 * sr):int((s0 + ln) * sr)]
            src = os.path.join(tmp, folder + "_dry.wav")
            wavfile.write(src, sr, x.astype(np.float32))
            curve = os.path.join(tmp, folder + ".csv")
            write_curve(curve, strings_curve(ckind))
        else:
            src = os.path.join(ROOT, source, "source.wav")
            curve = os.path.join(ROOT, source, "curve.csv")
            _, x = read(src)
        sigs, infos = {}, {}
        for arm, binary, extra in arms:
            out = os.path.join(a.raw, "%s__%s.wav" % (folder, arm))
            info = render(binary, src, curve, timbre, out, extra)
            _, y = read(out)
            screen(folder, arm, y, info)
            sigs[arm], infos[arm] = y, info
        # level match: one constant gain per file, common lowering if a peak would exceed the ceiling
        gains = {k: 10 ** ((TARGET - integrated_lufs(v.T, sr)) / 20) for k, v in sigs.items()}
        peak = max(20 * np.log10(np.abs(sigs[k] * gains[k]).max()) for k in sigs)
        common = min(0.0, CEIL - peak)
        os.makedirs(os.path.join(pack, folder), exist_ok=True)
        labels = ["A", "B", "C"]
        order = list(sigs.keys())
        rng.shuffle(order)
        item_key = {"note": note, "curve": ckind, "formant": "HOLD" if timbre else "FOLLOW", "labels": {}, "gain_dB": {}}
        for lab, arm in zip(labels, order):
            g = gains[arm] * 10 ** (common / 20)
            write_wav24(os.path.join(pack, folder, lab + ".wav"), (sigs[arm] * g).T, sr)
            item_key["labels"][lab] = arm
            item_key["gain_dB"][arm] = round(20 * np.log10(g), 2)
        gd = 10 ** ((TARGET - integrated_lufs(x.T, sr)) / 20) * 10 ** (common / 20)
        write_wav24(os.path.join(pack, folder, "00_DRY_not_blind.wav"), (x * gd).T, sr)
        key["items"][folder] = item_key
        print(folder, "written (labels in the answer key only)", flush=True)
    # historical anchors: the owner's files, unchanged + level-matched copies (non-blind)
    hd = os.path.join(a.out, "historical_anchors")
    os.makedirs(hd, exist_ok=True)
    for f in ("SoundShifter Pitch -12 Strings.wav", "Cry -12 Violin (FORMANT HOLD).wav", "Cry -12 Violin (FORMANT FOLLOW).wav"):
        _, y = read(os.path.join(OWNER, f))
        g = 10 ** ((TARGET - integrated_lufs(y.T, sr)) / 20)
        write_wav24(os.path.join(hd, "level_matched_" + f.replace(" ", "_")), (y * g).T, sr)
    with open(os.path.join(keyd, "answer_key.json"), "w") as f:
        json.dump(key, f, indent=1)
    with open(os.path.join(keyd, "ANSWER_KEY.md"), "w") as f:
        f.write("# Cry v1.5.0 listening set: answer key (do not open before rating)\n\nSeed %d.\n\n" % seed)
        f.write("| Item | A | B | C |\n|---|---|---|---|\n")
        for it, v in key["items"].items():
            f.write("| %s | %s | %s | %s |\n" % (it, v["labels"]["A"], v["labels"]["B"], v["labels"]["C"]))
    with open(os.path.join(pack, "RATINGS.csv"), "w") as f:
        f.write("item,session,overall_preference(A/B/C/none),same_player_continuing(A/B/C/none),pitch_continuity_best,attack_best,"
                "body_identity_best,mono_translation_best,width_best,timestamps_and_reasons,confidence(1-5)\n")
        for it in key["items"]:
            for sess in (1, 2):
                f.write("%s,%d,,,,,,,,,\n" % (it, sess))
    print("done; seed and key in", keyd)


if __name__ == "__main__":
    main()
