#!/usr/bin/env python3
"""Turn a compare.py results.json into the comparison tables used in docs/RESULTS.md.

    python3 tools/summarize.py work/results/<tag>/results.json > docs/RESULTS_TABLES.md

The algorithm comparison is between the three offline-quality candidates:
  sv    proposed sample-varying translation kernel (Max profile, 4096/512)
  fc    frame-constant phase-coherent reference (same analysis, same profile)
  wsola time-domain comparator (WSOLA + windowed-sinc resampling)
Online (sv, 2048/512) and Natural timbre are reported separately: they are
different operating points of the proposed engine, not competing algorithms.
"""
import json
import sys

ALGOS = ["sv", "fc", "wsola"]
NAMES = {"sv": "proposed (sample-varying)", "fc": "frame-constant reference", "wsola": "WSOLA (time-domain)"}

# metric, label, better ("low" | "abs0" | "high"), note
METRICS = [
    ("plateau_median_abs_cents_vs_ref", "held-pitch error vs reference render (cents)", "low",
     "median |pitch(out) - pitch(reference)| on held plateaus"),
    ("plateau_median_abs_cents", "held-pitch error vs ground-truth f0 x curve (cents)", "low",
     "used instead of the reference-based value for pure tones"),
    ("motion_median_abs_cents", "pitch error while the bend moves (cents)", "low", ""),
    ("band_dist_sampled_db", "band-energy distance to the Sampled ideal (dB)", "low", "1/3-octave band energies over time"),
    ("band_dist_natural_db", "band-energy distance to the natural/in-patch reference (dB)", "low", ""),
    ("extra_onset_frames", "extra onset frames (808)", "low", "attacks not present in the reference"),
    ("worst_lf_hole_db", "worst low-frequency envelope hole (808, dB)", "abs0", "0 dB = no dip in the sub"),
]
# pure tones: the reference-based tracker looks for harmonics a sine does not have
TRUTH_ONLY = {"sine440"}


def better(kind, a, b):
    if kind == "low":
        return a < b
    if kind == "abs0":
        return abs(a) < abs(b)
    return a > b


def fmt(v):
    return "-" if v is None else ("%.2f" % v if isinstance(v, float) else str(v))


def main():
    res = json.load(open(sys.argv[1]))
    out = []
    w = out.append
    w("## Algorithm comparison: winner per fixture and metric\n")
    w("Candidates: " + ", ".join("`%s` = %s" % (k, NAMES[k]) for k in ALGOS) + ".")
    w("Ties within 0.05 (cents/dB) are reported as ties. Lower is better unless noted.\n")
    tally = {k: 0 for k in ALGOS}
    for fx in sorted(res):
        rows = []
        for m, label, kind, _ in METRICS:
            if fx in TRUTH_ONLY and m == "plateau_median_abs_cents_vs_ref":
                continue
            if fx not in TRUTH_ONLY and m == "plateau_median_abs_cents":
                continue
            vals = {k: res[fx].get(k, {}).get("metrics", {}).get(m) for k in ALGOS}
            if any(v is None for v in vals.values()):
                continue
            best = None
            for k in ALGOS:
                if best is None or better(kind, vals[k], vals[best]):
                    best = k
            key = (lambda v: abs(v)) if kind == "abs0" else (lambda v: v)
            ties = [k for k in ALGOS if abs(key(vals[k]) - key(vals[best])) <= 0.05]
            win = "tie (" + ", ".join(ties) + ")" if len(ties) > 1 else best
            if len(ties) == 1:
                tally[best] += 1
            rows.append("| %s | %s | %s |" % (label, " | ".join(fmt(vals[k]) for k in ALGOS), win))
        if rows:
            w("### %s\n" % fx)
            w("| metric | " + " | ".join(ALGOS) + " | winner |")
            w("|---|---|---|---|---|")
            out.extend(rows)
            w("")
    w("Outright wins across all rows: " + ", ".join("%s %d" % (k, v) for k, v in tally.items()) + ".\n")

    w("## Online vs Max (same proposed engine)\n")
    w("| fixture | held error vs ref, Max | held error vs ref, Online | band distance (Sampled or natural ref), Max | Online |")
    w("|---|---|---|---|---|")
    for fx in sorted(res):
        mx, on = res[fx].get("sv", {}).get("metrics", {}), res[fx].get("sv_online", {}).get("metrics", {})
        pk = "plateau_median_abs_cents" if fx in TRUTH_ONLY else "plateau_median_abs_cents_vs_ref"
        bk = "band_dist_sampled_db" if "band_dist_sampled_db" in mx else "band_dist_natural_db"
        w("| %s | %s | %s | %s | %s |" % (fx, fmt(mx.get(pk)), fmt(on.get(pk)), fmt(mx.get(bk)), fmt(on.get(bk))))
    w("")
    w("## Timbre: Sampled (q=0) vs Natural (q=1), Max\n")
    w("Harmonic-amplitude distance (dB) to the two synthetic ideals, where the fixture has both.\n")
    w("| fixture | Sampled -> Sampled ideal | Sampled -> Natural ideal | Natural -> Sampled ideal | Natural -> Natural ideal |")
    w("|---|---|---|---|---|")
    for fx in sorted(res):
        s, n = res[fx].get("sv", {}).get("metrics", {}), res[fx].get("sv_natural", {}).get("metrics", {})
        if s.get("harm_dist_sampled_db") is None:
            continue
        w("| %s | %s | %s | %s | %s |" % (fx, fmt(s.get("harm_dist_sampled_db")), fmt(s.get("harm_dist_natural_db")),
                                          fmt(n.get("harm_dist_sampled_db")), fmt(n.get("harm_dist_natural_db"))))
    w("")
    print("\n".join(out))


if __name__ == "__main__":
    main()
