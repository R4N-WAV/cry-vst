#!/usr/bin/env python3
"""Render every fixture through each candidate and measure it.

    python3 tools/compare.py [--build build] [--only violin_up3,...] [--candidates sv,fc,wsola]

Results: work/results/<commit>/results.json and a markdown table on stdout.
Each render is identified by commit, sample rate, candidate settings and the
source file's SHA-256 (manifest.json next to the renders).
"""
import argparse
import hashlib
import json
import os
import subprocess
import sys
from concurrent.futures import ThreadPoolExecutor

import numpy as np

sys.path.insert(0, os.path.dirname(__file__))
from fixtures import read_wav, curve_samples  # noqa: E402
import glide_metrics as gm  # noqa: E402

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), ".."))

CANDIDATES = {
    "sv": ["--engine", "spectral", "--quality", "max", "--kernel", "sv"],
    "sv_online": ["--engine", "spectral", "--quality", "online", "--kernel", "sv"],
    "fc": ["--engine", "spectral", "--quality", "max", "--kernel", "fc"],
    "wsola": ["--engine", "wsola"],
    "sv_natural": ["--engine", "spectral", "--quality", "max", "--kernel", "sv", "--timbre", "1"],
}


def sha256(path):
    h = hashlib.sha256()
    with open(path, "rb") as f:
        h.update(f.read())
    return h.hexdigest()


def commit():
    try:
        c = subprocess.check_output(["git", "-C", ROOT, "rev-parse", "--short", "HEAD"], text=True).strip()
        dirty = subprocess.call(["git", "-C", ROOT, "diff", "--quiet"]) != 0
        return c + ("-dirty" if dirty else "")
    except Exception:
        return "unknown"


def render(build, fx, cand, outdir, extra=()):
    src = os.path.join(ROOT, "fixtures", fx, "source.wav")
    out = os.path.join(outdir, "%s__%s.wav" % (fx, cand))
    cmd = [os.path.join(build, "glide_render"), "--in", src, "--out", out,
           "--curve", os.path.join(ROOT, "fixtures", fx, "curve.csv")] + CANDIDATES[cand] + list(extra)
    res = subprocess.run(cmd, capture_output=True, text=True)
    if res.returncode != 0:
        raise RuntimeError(res.stderr)
    return out, json.loads(res.stdout), cmd


def measure(fx, path):
    d = os.path.join(ROOT, "fixtures", fx)
    meta = json.load(open(os.path.join(d, "meta.json")))
    x, sr = read_wav(path)
    src, _ = read_wav(os.path.join(d, "source.wav"))
    ref, _ = read_wav(os.path.join(d, "ref_natural.wav"))
    p = curve_samples(meta["bend_curve"], x.shape[1], sr)
    y = x.mean(axis=0)
    m = {}
    if os.path.exists(os.path.join(d, "truth_f0.npy")):
        f0 = np.load(os.path.join(d, "truth_f0.npy")).astype(np.float64)
        nfft = 8192 if f0.mean() < 80 else 4096
        nh = 3 if f0.mean() < 80 else 6
        rep, _ = gm.pitch_report(y, f0, p, n=nfft, nh=nh, ref=ref.mean(axis=0))
        m.update(rep)
        if f0.mean() >= 80:
            m["dry_leakage_db"] = gm.dry_leakage_db(y, f0, p)
            m["harm_dist_natural_db"] = gm.harmonic_distance(y, ref.mean(axis=0), f0, p)
            if os.path.exists(os.path.join(d, "ref_sampled.wav")):
                m["harm_dist_sampled_db"] = gm.harmonic_distance(y, read_wav(os.path.join(d, "ref_sampled.wav"))[0].mean(axis=0), f0, p)
    m["band_dist_natural_db"] = gm.band_distance(y, ref.mean(axis=0), p)
    sp = os.path.join(d, "ref_sampled.wav")
    if os.path.exists(sp):
        refs, _ = read_wav(sp)
        m["band_dist_sampled_db"] = gm.band_distance(y, refs.mean(axis=0), p)
    if fx.startswith("bass808"):
        m.update(gm.sub_envelope_report(y, ref.mean(axis=0)))
    if x.shape[0] == 2:
        # stereo image: correlation of L/R vs reference's
        def corr(a):
            return float(np.sum(a[0] * a[1]) / np.sqrt(np.sum(a[0] ** 2) * np.sum(a[1] ** 2) + 1e-20))
        m["lr_corr"] = corr(x)
        m["lr_corr_ref"] = corr(ref)
    # level change vs source during gesture (dB)
    sel = np.abs(p) > 1e-9
    m["gesture_level_db_vs_ref"] = float(10 * np.log10(np.mean(x[:, sel] ** 2) / np.mean(ref[:, sel] ** 2)))
    return m


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--build", default=os.path.join(ROOT, "build"))
    ap.add_argument("--only", default="")
    ap.add_argument("--candidates", default="sv,fc,wsola,sv_online,sv_natural")
    ap.add_argument("--tag", default="")
    ap.add_argument("--extra", default="", help="extra args for spectral candidates, space separated")
    a = ap.parse_args()
    fixtures = sorted(os.listdir(os.path.join(ROOT, "fixtures")))
    fixtures = [f for f in fixtures if os.path.isdir(os.path.join(ROOT, "fixtures", f))]
    if a.only:
        fixtures = [f for f in fixtures if f in a.only.split(",")]
    cands = a.candidates.split(",")
    tag = commit() + (("_" + a.tag) if a.tag else "")
    outdir = os.path.join(ROOT, "work", "renders", tag)
    os.makedirs(outdir, exist_ok=True)
    jobs = [(f, c) for f in fixtures for c in cands]
    manifest = {"commit": tag, "sample_rate": 48000, "renders": []}

    def run(job):
        f, c = job
        extra = a.extra.split() if (a.extra and c != "wsola") else []
        out, stats, cmd = render(a.build, f, c, outdir, extra)
        return f, c, out, stats, cmd, measure(f, out)

    results = {}
    with ThreadPoolExecutor(max_workers=os.cpu_count()) as ex:
        for f, c, out, stats, cmd, m in ex.map(run, jobs):
            results.setdefault(f, {})[c] = dict(metrics=m, stats=stats)
            manifest["renders"].append(dict(fixture=f, candidate=c, file=os.path.relpath(out, ROOT),
                                            source_sha256=sha256(os.path.join(ROOT, "fixtures", f, "source.wav")),
                                            command=" ".join(os.path.relpath(x, ROOT) if x.startswith(ROOT) else x for x in cmd),
                                            stats=stats))
    resdir = os.path.join(ROOT, "work", "results", tag)
    os.makedirs(resdir, exist_ok=True)
    json.dump(results, open(os.path.join(resdir, "results.json"), "w"), indent=2)
    json.dump(manifest, open(os.path.join(outdir, "manifest.json"), "w"), indent=2)

    keys = ["plateau_median_abs_cents", "plateau_median_abs_cents_vs_ref", "motion_median_abs_cents", "dry_leakage_db",
            "harm_dist_natural_db", "harm_dist_sampled_db", "band_dist_natural_db", "band_dist_sampled_db", "extra_onset_frames", "worst_lf_hole_db", "lr_corr",
            "gesture_level_db_vs_ref"]
    print("commit", tag)
    for f in fixtures:
        print("\n### %s" % f)
        present = [k for k in keys if any(results[f][c]["metrics"].get(k) is not None for c in cands)]
        print("| candidate | " + " | ".join(present) + " | rt factor |")
        print("|---" * (len(present) + 2) + "|")
        for c in cands:
            m = results[f][c]["metrics"]
            vals = []
            for k in present:
                v = m.get(k)
                vals.append("-" if v is None else ("%.2f" % v if isinstance(v, float) else str(v)))
            print("| %s | %s | %.3f |" % (c, " | ".join(vals), results[f][c]["stats"]["realtimeFactor"]))


if __name__ == "__main__":
    main()
