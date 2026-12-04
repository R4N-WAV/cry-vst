"""Objective diagnostics for Glide renders (§10). None of these grant listening
approval; they locate mechanisms to listen for."""
import numpy as np

F = 48000


def stft(x, n=4096, hop=240, pad=4):
    w = np.hanning(n)
    frames = []
    centres = []
    xp = np.concatenate([np.zeros(n // 2), x, np.zeros(n)])
    for c in range(0, len(x), hop):
        seg = xp[c:c + n] * w
        frames.append(np.abs(np.fft.rfft(seg, n * pad)))
        centres.append(c)
    return np.array(frames), np.array(centres), n * pad


def harmonic_pitch_track(x, target_hz, n=4096, hop=240, nh=6, search_cents=150, weights=None):
    """Measure f0 near a known target trajectory with a harmonic-sum estimator.
    Returns (centres, measured_hz). target_hz: per-sample expected f0."""
    S, cs, nfft = stft(x, n, hop)
    binhz = F / nfft
    out = np.full(len(cs), np.nan)
    grid = np.linspace(-search_cents, search_cents, 121)
    w = np.ones(nh) if weights is None else np.asarray(weights[:nh])
    for i, c in enumerate(cs):
        tgt = target_hz[min(c, len(target_hz) - 1)]
        if not np.isfinite(tgt) or tgt <= 0:
            continue
        cand = tgt * 2 ** (grid / 1200)
        sc = np.zeros(len(cand))
        for h in range(1, nh + 1):
            k = h * cand / binhz
            ok = k < len(S[i]) - 2
            sc[ok] += w[h - 1] * np.log(np.interp(k[ok], np.arange(len(S[i])), S[i]) + 1e-9)
        j = int(np.argmax(sc))
        if 0 < j < len(sc) - 1:
            a, b, cc = sc[j - 1], sc[j], sc[j + 1]
            den = a - 2 * b + cc
            d = 0.5 * (a - cc) / den if den < 0 else 0.0
            out[i] = tgt * 2 ** ((grid[j] + d * (grid[1] - grid[0])) / 1200)
        if S[i].max() < 1e-4:
            out[i] = np.nan
    return cs, out


def pitch_report(y, truth_f0, p, n=4096, nh=6, settle_s=0.12, ref=None):
    """Cents error of output vs truth_f0 * 2^(p/12). Plateaus exclude a settle
    interval after any command motion; motion segments are reported apart."""
    r = 2 ** (p / 12)
    target = truth_f0 * r
    cs, meas = harmonic_pitch_track(y, target, n=n, nh=nh)
    err = 1200 * np.log2(meas / target[cs])
    dp = np.abs(np.gradient(p))
    moving = dp > 1e-9
    # settle mask: within settle_s after motion or within n/2 of it (window span)
    span = int(settle_s * F) + n // 2
    near = np.convolve(moving.astype(float), np.ones(2 * span + 1), "same") > 0
    plateau = (~near[cs]) & (np.abs(p[cs]) > 1e-9) & np.isfinite(err)
    motion = moving[cs] & np.isfinite(err)
    # lag: shift (ms) that best aligns measured semitone offset with the command
    vs_ref = None
    if ref is not None:
        _, mref = harmonic_pitch_track(ref, target, n=n, nh=nh)
        e2 = 1200 * np.log2(meas / mref)
        okp = plateau & np.isfinite(e2)
        vs_ref = float(np.nanmedian(np.abs(e2[okp]))) if okp.any() else None
    meas_st = 12 * np.log2(meas / truth_f0[cs])
    lag = np.nan
    ok = np.isfinite(meas_st)
    if ok.sum() > 20 and np.ptp(p) > 0:
        best, bl = 1e18, 0
        step = cs[1] - cs[0]
        for L in range(-20, 21):
            idx = np.clip(cs + L * step, 0, len(p) - 1)
            e = np.nanmean((meas_st[ok] - p[idx][ok]) ** 2)
            if e < best:
                best, bl = e, L
        lag = bl * step / F * 1000.0
    return dict(
        plateau_median_abs_cents=float(np.nanmedian(np.abs(err[plateau]))) if plateau.any() else None,
        plateau_p95_abs_cents=float(np.nanpercentile(np.abs(err[plateau]), 95)) if plateau.any() else None,
        motion_median_abs_cents=float(np.nanmedian(np.abs(err[motion]))) if motion.any() else None,
        lag_ms_window_limited=lag,
        plateau_median_abs_cents_vs_ref=vs_ref,
    ), (cs, meas, target[cs])


def band_energies(x, n=2048, hop=512, bpo=6, lo=40.0):
    S, cs, nfft = stft(x, n, hop, pad=1)
    f = np.fft.rfftfreq(nfft, 1 / F)
    edges = lo * 2 ** (np.arange(0, int(np.log2(20000 / lo) * bpo) + 1) / bpo)
    out = np.zeros((len(cs), len(edges) - 1))
    for b in range(len(edges) - 1):
        m = (f >= edges[b]) & (f < edges[b + 1])
        out[:, b] = (S[:, m] ** 2).sum(axis=1)
    return 10 * np.log10(out + 1e-14), cs


def band_distance(y, ref, p, floor_db=-60.0):
    """Mean |dB| difference of 1/6-octave band energies while the command is
    non-zero, bands weighted toward those within 60 dB of the frame maximum."""
    A, cs = band_energies(y)
    B, _ = band_energies(ref)
    sel = np.abs(p[np.minimum(cs, len(p) - 1)]) > 1e-9
    if not sel.any():
        return None
    A, B = A[sel], B[sel]
    mx = B.max(axis=1, keepdims=True)
    w = (B > mx + floor_db).astype(float)
    return float((np.abs(A - B) * w).sum() / max(w.sum(), 1))


def harmonic_amps(x, f0_target, n=4096, hop=480, nh=16, fmax=12000):
    """Amplitude (dB) of harmonics k*f0_target(t) per frame (peak search +-2 bins)."""
    S, cs, nfft = stft(x, n, hop)
    binhz = F / nfft
    A = np.full((len(cs), nh), np.nan)
    for i, c in enumerate(cs):
        f0 = f0_target[min(c, len(f0_target) - 1)]
        for h in range(1, nh + 1):
            f = h * f0
            if f > fmax:
                break
            k = int(round(f / binhz))
            if k + 9 >= len(S[i]):
                break
            A[i, h - 1] = 20 * np.log10(S[i][k - 8:k + 9].max() + 1e-12)
    return A, cs


def harmonic_distance(y, ref, truth_f0, p, nh=16, floor_db=-50):
    """Mean |dB| difference of harmonic amplitudes vs a reference, during held
    bends (command flat across the window), harmonics within 50 dB of the
    reference's strongest. Isolates timbre from noise/vibrato phase."""
    tgt = truth_f0 * 2 ** (p / 12)
    A, cs = harmonic_amps(y, tgt, nh=nh)
    B, _ = harmonic_amps(ref, tgt, nh=nh)
    sel = []
    for i, c in enumerate(cs):
        lo, hi = max(0, c - 2048), min(len(p) - 1, c + 2048)
        sel.append(abs(p[min(c, len(p) - 1)]) > 1e-9 and np.ptp(p[lo:hi]) < 1e-9)
    sel = np.array(sel)
    if not sel.any():
        return None
    A, B = A[sel], B[sel]
    mx = np.nanmax(B, axis=1, keepdims=True)
    w = (B > mx + floor_db) & np.isfinite(A) & np.isfinite(B)
    return float(np.abs(A - B)[w].mean())


def dry_leakage_db(y, truth_f0, p, nh=6, n=4096):
    """Energy left at the unbent harmonic positions relative to the bent ones
    during held, clearly-separated bends ('two simultaneous pitches')."""
    S, cs, nfft = stft(y, n, 480)
    binhz = F / nfft
    r = 2 ** (p / 12)
    vals = []
    for i, c in enumerate(cs):
        c = min(c, len(p) - 1)
        if abs(p[c]) < 0.75:
            continue
        lo, hi = max(0, c - n), min(len(p) - 1, c + n)
        if np.ptp(p[lo:hi]) > 1e-9:
            continue
        f0 = truth_f0[c]
        e_dry = e_wet = 0.0
        wet = [h * f0 * r[c] for h in range(1, 2 * nh + 2)]
        for h in range(1, nh + 1):
            for f, acc in ((h * f0, "d"), (h * f0 * r[c], "w")):
                if acc == "d" and min(abs(f - w) for w in wet) < 40.0:
                    continue  # coincides with a wet harmonic
                k = int(round(f / binhz))
                if k + 8 >= len(S[i]):
                    continue
                e = (S[i][k - 6:k + 7] ** 2).sum()
                if acc == "d":
                    e_dry += e
                else:
                    e_wet += e
        if e_wet > 0:
            vals.append(10 * np.log10(e_dry / e_wet + 1e-14))
    return float(np.median(vals)) if vals else None


def envelope_db(x, hop=240, n=480):
    x = np.asarray(x)
    e = np.array([np.sqrt(np.mean(x[i:i + n] ** 2) + 1e-14) for i in range(0, len(x) - n, hop)])
    return 20 * np.log10(e)


def sub_envelope_report(y, ref, cutoff=150.0):
    """808: compare low-band envelopes; count extra onsets (rises > 4 dB in 10 ms
    that the reference does not show) and the worst LF hole vs the reference."""
    def lp(x):
        X = np.fft.rfft(x)
        f = np.fft.rfftfreq(len(x), 1 / F)
        X[f > cutoff] = 0
        return np.fft.irfft(X, len(x))
    ey, er = envelope_db(lp(y)), envelope_db(lp(ref))
    m = min(len(ey), len(er))
    ey, er = ey[:m], er[:m]
    rise_y = ey[2:] - ey[:-2]
    rise_r = er[2:] - er[:-2]
    active = er[2:] > er.max() - 40
    extra = int(np.sum((rise_y > 4) & (rise_r < 2) & active))
    hole = float(np.min((ey - er)[er > er.max() - 30])) if np.any(er > er.max() - 30) else None
    return dict(extra_onset_frames=extra, worst_lf_hole_db=hole)


def null_db(a, b):
    e = a - b
    return 10 * np.log10(np.mean(e ** 2) + 1e-32)
