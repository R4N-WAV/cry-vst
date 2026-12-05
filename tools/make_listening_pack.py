#!/usr/bin/env python3
"""Build a blind, level-matched listening pack and a separate answer key.

    python3 tools/make_listening_pack.py [--build build] [--seed N] [--out listening]
    python3 tools/make_listening_pack.py --custom "my_violin:path/to/dry.wav:path/to/curve.csv" ...

The pack (listening/pack/) holds, per item, a non-blind DRY file and blind
variants A, B, C, ... in a random order chosen per item. The answer key goes
to listening/answer_key/ so it can be kept out of sight until the ratings are
written down.

Variants per item (all rendered by the real engine through glide_render,
latency-trimmed, sample-aligned to the dry file):
  glide_max      proposed engine, Max profile (what offline export produces)
  glide_online   proposed engine, Online profile (what playback/monitoring uses)
  frame_const    same analysis/partition, frame-constant translation (reference)
  wsola          time-domain comparator (WSOLA + resampling), offline
  ideal_sampled  SYNTHETIC IDEAL: the fixture re-synthesised with the bend applied
                 exactly (hidden reference; not available for --custom items).
                 Flute: ideal_natural (harmonics bent, breath unbent); 808: inpatch_bend
                 (the patch's own pitch bend before its drive).

Timbre section: Sampled vs Natural (experimental) vs the two synthetic ideals.

Level matching: every file is normalised to the same integrated loudness
(ITU-R BS.1770-4 K-weighting with absolute and relative gating), then each
item is lowered as a block if any of its files would peak above -1 dBFS, so
files within an item stay matched.
"""
import argparse
import json
import os
import random
import secrets
import subprocess
import sys

import numpy as np

sys.path.insert(0, os.path.dirname(__file__))
from fixtures import read_wav  # noqa: E402

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), ".."))
TARGET_LUFS = -20.0
PEAK_CEIL_DB = -1.0

# Order requested by the owner: violin first, then flute, then 808.
ITEMS = [
    ("violin_up3", "Violin A4: slow +3 st bend, hold, return to 0"),
    ("violin_down3", "Violin A4: slow -3 st bend, hold, return to 0"),
    ("violin_newnote", "Violin: +2 st held across a re-bowed new note (A4 -> C5), return to 0"),
    ("violin_scoop", "Violin: fast +2 scoop, abrupt stop, fast -2/+2 reversal, return to 0"),
    ("flute_up", "Flute D5: +2, then +7, return to 0"),
    ("flute_down", "Flute D5: -2, then -7, return to 0"),
    ("bass808_up", "808 at 41 Hz: fast octave rise, re-trigger while held, fall to 0"),
    ("bass808_down", "808 at 41 Hz: -5 st, re-trigger while held, return to 0"),
]
TIMBRE_ITEMS = [
    ("violin_up3", "Violin +3: Timbre Sampled vs Natural"),
    ("flute_up", "Flute +2/+7: Timbre Sampled vs Natural"),
]

ENGINE_VARIANTS = {
    "glide_max": ["--engine", "spectral", "--quality", "max", "--kernel", "sv"],
    "glide_online": ["--engine", "spectral", "--quality", "online", "--kernel", "sv"],
    "frame_const": ["--engine", "spectral", "--quality", "max", "--kernel", "fc"],
    "wsola": ["--engine", "wsola"],
}
TIMBRE_VARIANTS = {
    "glide_max_sampled": ["--engine", "spectral", "--quality", "max", "--timbre", "0"],
    "glide_max_natural": ["--engine", "spectral", "--quality", "max", "--timbre", "1"],
}
DESCRIPTIONS = {
    "glide_max": "Glide, proposed sample-varying engine, Max profile (= offline export)",
    "glide_online": "Glide, proposed engine, Online profile (= live playback)",
    "frame_const": "Frame-constant spectral reference (same analysis, per-frame translation)",
    "wsola": "Time-domain comparator: WSOLA + windowed-sinc resampling (offline only)",
    "ideal_sampled": "SYNTHETIC IDEAL (hidden reference): fixture re-synthesised with the exact bend, body moves with the notes",
    "ideal_natural": "SYNTHETIC IDEAL (hidden reference): fixture re-synthesised with the exact bend, fixed body",
    "inpatch_bend": "IN-PATCH REFERENCE (hidden): the synthetic 808 patch bending its own oscillator before its drive",
    "glide_max_sampled": "Glide Max, Timbre = Sampled (default)",
    "glide_max_natural": "Glide Max, Timbre = Natural (experimental)",
}


# ---------------------------------------------------------------- loudness
def _biquad(b, a, x):
    y = np.zeros_like(x)
    x1 = x2 = y1 = y2 = 0.0
    b0, b1, b2 = b
    _, a1, a2 = a
    # vectorising an IIR is awkward; files are short, use scipy when present
    try:
        from scipy.signal import lfilter
        return lfilter(b, a, x)
    except ImportError:
        pass
    for i, v in enumerate(x):
        o = b0 * v + b1 * x1 + b2 * x2 - a1 * y1 - a2 * y2
        x2, x1, y2, y1 = x1, v, y1, o
        y[i] = o
    return y


def k_weight(x, sr):
    """BS.1770 K-weighting filters, re-derived for the sample rate."""
    # stage 1: high shelf
    f0, G, Q = 1681.974450955533, 3.999843853973347, 0.7071752369554196
    K = np.tan(np.pi * f0 / sr)
    Vh, Vb = 10 ** (G / 20), (10 ** (G / 20)) ** 0.4996667741545416
    a0 = 1 + K / Q + K * K
    b = [(Vh + Vb * K / Q + K * K) / a0, 2 * (K * K - Vh) / a0, (Vh - Vb * K / Q + K * K) / a0]
    a = [1.0, 2 * (K * K - 1) / a0, (1 - K / Q + K * K) / a0]
    y = _biquad(b, a, x)
    # stage 2: high pass
    f0, Q = 38.13547087602444, 0.5003270373238773
    K = np.tan(np.pi * f0 / sr)
    a = [1.0, 2 * (K * K - 1) / (1 + K / Q + K * K), (1 - K / Q + K * K) / (1 + K / Q + K * K)]
    return _biquad([1.0, -2.0, 1.0], a, y)


def integrated_lufs(x, sr):
    """x: [ch, n]. Mono files are measured as a single channel."""
    x = np.atleast_2d(x)
    z = np.stack([k_weight(c, sr) for c in x])
    blk, hop = int(0.4 * sr), int(0.1 * sr)
    if x.shape[1] < blk:
        blk = hop = x.shape[1]
    starts = range(0, x.shape[1] - blk + 1, hop)
    ms = np.array([np.sum(np.mean(z[:, s:s + blk] ** 2, axis=1)) for s in starts])
    L = -0.691 + 10 * np.log10(ms + 1e-30)
    g = ms[L > -70.0]
    if len(g) == 0:
        return -np.inf
    rel = -0.691 + 10 * np.log10(np.mean(g)) - 10.0
    g = ms[(L > -70.0) & (L > rel)]
    return float(-0.691 + 10 * np.log10(np.mean(g)))


# ---------------------------------------------------------------- io
def write_wav24(path, x, sr):
    x = np.atleast_2d(x)
    nch, n = x.shape
    v = np.clip(np.round(x.T * 8388607.0), -8388608, 8388607).astype(np.int32).reshape(-1)
    b = np.empty((v.size, 3), np.uint8)
    b[:, 0] = v & 0xFF
    b[:, 1] = (v >> 8) & 0xFF
    b[:, 2] = (v >> 16) & 0xFF
    data = b.tobytes()
    with open(path, "wb") as f:
        f.write(b"RIFF" + (36 + len(data)).to_bytes(4, "little") + b"WAVE")
        f.write(b"fmt " + (16).to_bytes(4, "little") + (1).to_bytes(2, "little") + nch.to_bytes(2, "little"))
        f.write(int(sr).to_bytes(4, "little") + int(sr * nch * 3).to_bytes(4, "little"))
        f.write((nch * 3).to_bytes(2, "little") + (24).to_bytes(2, "little"))
        f.write(b"data" + len(data).to_bytes(4, "little") + data)


def render(build, src, curve, args, out):
    cmd = [os.path.join(build, "glide_render"), "--in", src, "--out", out, "--curve", curve] + args
    r = subprocess.run(cmd, capture_output=True, text=True)
    if r.returncode != 0:
        raise RuntimeError(" ".join(cmd) + "\n" + r.stderr)
    return json.loads(r.stdout), cmd


def rel(p):
    return os.path.relpath(p, ROOT)


def build_item(build, tmp, name, src, curve, variants, ideals):
    """Returns {variant: (signal[ch,n], sr, provenance)}."""
    out = {}
    for v, args in variants.items():
        path = os.path.join(tmp, "%s__%s.wav" % (name, v))
        stats, cmd = render(build, src, curve, args, path)
        x, sr = read_wav(path)
        out[v] = (x, sr, {"command": " ".join(rel(c) if c.startswith(ROOT) else c for c in cmd), "engine_stats": stats})
    for v, path in ideals.items():
        if os.path.exists(path):
            x, sr = read_wav(path)
            out[v] = (x, sr, {"file": rel(path)})
    return out


def level_match(sigs):
    """Normalise each to TARGET_LUFS, then lower the block to keep peaks <= ceiling."""
    gains, louds = {}, {}
    for v, (x, sr, _) in sigs.items():
        L = integrated_lufs(x, sr)
        louds[v] = L
        gains[v] = 10 ** ((TARGET_LUFS - L) / 20)
    peak = max(np.max(np.abs(x)) * gains[v] for v, (x, _, _) in sigs.items())
    trim = min(1.0, 10 ** (PEAK_CEIL_DB / 20) / peak)
    return {v: g * trim for v, g in gains.items()}, louds, 20 * np.log10(trim)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--build", default=os.path.join(ROOT, "build"))
    ap.add_argument("--out", default=os.path.join(ROOT, "listening"))
    ap.add_argument("--seed", type=int, default=None, help="shuffle seed (default: random, recorded in the key)")
    ap.add_argument("--custom", action="append", default=[], help="name:dry.wav:curve.csv (curve: seconds,semitones)")
    ap.add_argument("--no-fixtures", action="store_true")
    a = ap.parse_args()

    seed = a.seed if a.seed is not None else secrets.randbits(32)
    rng = random.Random(seed)
    pack = os.path.join(a.out, "pack")
    keydir = os.path.join(a.out, "answer_key")
    tmp = os.path.join(ROOT, "work", "listening_tmp")
    for d in (pack, keydir, tmp):
        os.makedirs(d, exist_ok=True)
    commit = subprocess.check_output(["git", "-C", ROOT, "rev-parse", "--short", "HEAD"], text=True).strip()

    jobs = []   # (folder, title, src, curve, variants, ideals, synthetic)
    n = 0
    if not a.no_fixtures:
        for fx, title in ITEMS:
            d = os.path.join(ROOT, "fixtures", fx)
            n += 1
            # hidden reference: the Sampled ideal where the fixture has one; otherwise the
            # instrument's own bend (808: the patch's in-patch pitch bend; flute: harmonics bent
            # at synthesis, breath noise unbent)
            ideal = {"ideal_sampled": os.path.join(d, "ref_sampled.wav")}
            if not os.path.exists(ideal["ideal_sampled"]):
                ideal = {("inpatch_bend" if fx.startswith("bass808") else "ideal_natural"): os.path.join(d, "ref_natural.wav")}
            jobs.append(("%02d_%s" % (n, fx), title, os.path.join(d, "source.wav"), os.path.join(d, "curve.csv"),
                         ENGINE_VARIANTS, ideal, True))
        for fx, title in TIMBRE_ITEMS:
            d = os.path.join(ROOT, "fixtures", fx)
            n += 1
            jobs.append(("%02d_timbre_%s" % (n, fx), title, os.path.join(d, "source.wav"), os.path.join(d, "curve.csv"),
                         TIMBRE_VARIANTS, {"ideal_sampled": os.path.join(d, "ref_sampled.wav"),
                                           "ideal_natural": os.path.join(d, "ref_natural.wav")}, True))
    for spec in a.custom:
        name, src, curve = spec.split(":", 2)
        n += 1
        jobs.append(("%02d_%s" % (n, name), "Owner material: %s" % name, os.path.abspath(src), os.path.abspath(curve),
                     ENGINE_VARIANTS, {}, False))

    key = {"seed": seed, "commit": commit, "target_lufs": TARGET_LUFS, "peak_ceiling_dbfs": PEAK_CEIL_DB, "items": []}
    for folder, title, src, curve, variants, ideals, synthetic in jobs:
        sigs = build_item(a.build, tmp, folder, src, curve, variants, ideals)
        dry, sr = read_wav(src)
        sigs_all = dict(sigs)
        sigs_all["__dry"] = (dry, sr, {})
        gains, louds, trim_db = level_match(sigs_all)
        names = [v for v in sigs if v != "__dry"]
        rng.shuffle(names)
        idir = os.path.join(pack, folder)
        os.makedirs(idir, exist_ok=True)
        for f in os.listdir(idir):
            os.remove(os.path.join(idir, f))
        tag = "SYNTHETIC_" if synthetic else ""
        write_wav24(os.path.join(idir, "%s00_DRY_not_blind.wav" % tag), dry * gains["__dry"], sr)
        entry = {"folder": folder, "title": title, "synthetic_source": synthetic, "dry": rel(src), "curve": rel(curve),
                 "block_trim_db": round(trim_db, 2), "dry_lufs_before": round(louds["__dry"], 2), "letters": {}}
        for i, v in enumerate(names):
            letter = chr(ord("A") + i)
            x, sr2, prov = sigs[v]
            fn = "%s%s.wav" % (tag, letter)
            write_wav24(os.path.join(idir, fn), x * gains[v], sr2)
            entry["letters"][letter] = {"variant": v, "description": DESCRIPTIONS.get(v, v),
                                        "lufs_before_matching": round(louds[v], 2),
                                        "gain_db": round(20 * np.log10(gains[v]), 2), **prov}
        key["items"].append(entry)
        print("item", folder, "->", ", ".join("%s" % l for l in entry["letters"]))

    json.dump(key, open(os.path.join(keydir, "answer_key.json"), "w"), indent=2)
    with open(os.path.join(keydir, "ANSWER_KEY.md"), "w") as f:
        f.write("# Glide listening pack - ANSWER KEY\n\nDo not open until your ratings are written down.\n\n")
        f.write("Shuffle seed %d, built from commit %s. All files normalised to %.0f LUFS (BS.1770), "
                "then each item lowered as a block if needed to stay at or below %.0f dBFS peak.\n\n"
                % (seed, commit, TARGET_LUFS, PEAK_CEIL_DB))
        for it in key["items"]:
            f.write("## %s - %s\n\n| file | variant | what it is |\n|---|---|---|\n" % (it["folder"], it["title"]))
            for l, e in it["letters"].items():
                f.write("| %s | `%s` | %s |\n" % (l, e["variant"], e["description"]))
            f.write("\n")
    with open(os.path.join(pack, "RATINGS.csv"), "w") as f:
        f.write("item,file,rating_0_to_100,sounds_synthetic(yes/no),artefacts(warble/smear/pre-echo/zipper/level-dip/other),notes\n")
        for it in key["items"]:
            for l in it["letters"]:
                f.write("%s,%s,,,,\n" % (it["folder"], l))
    print("seed", seed, "->", rel(keydir))


if __name__ == "__main__":
    main()
