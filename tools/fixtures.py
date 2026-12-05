#!/usr/bin/env python3
"""Synthetic fixtures with exact native-bend references.

Every fixture writes, under fixtures/<name>/:
  source.wav            the held (unbent) performance that Glide processes
  curve.csv             the pitch command (seconds, semitones)
  ref_natural.wav       the same synthesis with the bend performed *inside*
                        the instrument, harmonics moving through a fixed body
  ref_sampled.wav       (harmonic fixtures) the bend with every resonance
                        moving in lockstep: the brighter 'pitched-up sample'
  truth_f0.npy          the source's instantaneous fundamental (Hz, per sample)
  meta.json             description, seed, labels

These are SYNTHETIC. They are labelled as such everywhere; they are not a
substitute for a performed violin slide (see docs/LISTENING.md).
"""
import json
import os
import sys

import numpy as np

F = 48000
ROOT = os.path.join(os.path.dirname(__file__), "..", "fixtures")


def write_wav(path, x, sr=F):
    """Write float32 WAV (mono or [ch, n])."""
    x = np.atleast_2d(np.asarray(x, dtype=np.float64))
    if x.shape[0] > x.shape[1]:
        x = x.T
    nch, n = x.shape
    data = x.T.astype("<f4").tobytes()
    with open(path, "wb") as f:
        f.write(b"RIFF" + (36 + len(data)).to_bytes(4, "little") + b"WAVE")
        f.write(b"fmt " + (16).to_bytes(4, "little") + (3).to_bytes(2, "little") + nch.to_bytes(2, "little"))
        f.write(int(sr).to_bytes(4, "little") + int(sr * nch * 4).to_bytes(4, "little"))
        f.write((nch * 4).to_bytes(2, "little") + (32).to_bytes(2, "little"))
        f.write(b"data" + len(data).to_bytes(4, "little") + data)


def read_wav(path):
    with open(path, "rb") as f:
        d = f.read()
    assert d[:4] == b"RIFF" and d[8:12] == b"WAVE"
    pos, fmt, nch, sr, bits, data = 12, None, None, None, None, None
    while pos + 8 <= len(d):
        cid, ln = d[pos:pos + 4], int.from_bytes(d[pos + 4:pos + 8], "little")
        body = d[pos + 8:pos + 8 + ln]
        if cid == b"fmt ":
            fmt = int.from_bytes(body[0:2], "little"); nch = int.from_bytes(body[2:4], "little")
            sr = int.from_bytes(body[4:8], "little"); bits = int.from_bytes(body[14:16], "little")
            if fmt == 0xFFFE:
                fmt = int.from_bytes(body[24:26], "little")
        elif cid == b"data":
            data = body
        pos += 8 + ln + (ln & 1)
    if fmt == 3 and bits == 32:
        x = np.frombuffer(data, "<f4").astype(np.float64)
    elif fmt == 3 and bits == 64:
        x = np.frombuffer(data, "<f8")
    elif fmt == 1 and bits == 16:
        x = np.frombuffer(data, "<i2") / 32768.0
    elif fmt == 1 and bits == 24:
        b = np.frombuffer(data, np.uint8).reshape(-1, 3)
        v = (b[:, 0].astype(np.int32) << 8) | (b[:, 1].astype(np.int32) << 16) | (b[:, 2].astype(np.int32) << 24)
        x = (v >> 8) / 8388608.0
    else:
        raise ValueError("unsupported wav")
    return x.reshape(-1, nch).T.copy(), sr


def curve_samples(bp, n, sr=F):
    t = np.arange(n) / sr
    ts = np.array([b[0] for b in bp]); ps = np.array([b[1] for b in bp])
    return np.interp(t, ts, ps, left=ps[0], right=ps[-1])


def write_curve(path, bp, note=""):
    with open(path, "w") as f:
        f.write("# seconds,semitones %s\n" % note)
        for t, p in bp:
            f.write("%.6f,%.6f\n" % (t, p))


def envelope(n, attack, release_at, release, sr=F):
    t = np.arange(n) / sr
    a = np.clip(t / attack, 0, 1)
    a = np.sin(0.5 * np.pi * a) ** 2
    r = np.clip((release_at - t) / release + 1.0, 0, 1) if release_at is not None else 1.0
    return a * r


def resonance_db(f, peaks, tilt_db_per_oct=0.0, ref=1000.0):
    """Log-magnitude of a fixed 'body': sum of resonant peaks on a tilt (dB)."""
    f = np.maximum(np.asarray(f, dtype=np.float64), 1.0)
    lin = np.zeros_like(f)
    for fc, q, g in peaks:
        lin += (10 ** (g / 20)) / np.sqrt(1 + (q * (f / fc - fc / f)) ** 2)
    return 20 * np.log10(lin + 1e-4) + tilt_db_per_oct * np.log2(f / ref)


def additive(f0_inst, amps_fn, nh, sr=F, phase_seed=0, inharm=0.0):
    """Sum of harmonics with instantaneous frequency h*f0(t)*(1+inharm h^2)^.5,
    amplitude amps_fn(h, f_h(t)) per sample; harmonics above 0.45 sr are muted
    smoothly (bandlimited)."""
    rng = np.random.default_rng(phase_seed)
    n = len(f0_inst)
    y = np.zeros(n)
    for h in range(1, nh + 1):
        fh = h * f0_inst * np.sqrt(1 + inharm * h * h)
        if fh.min() > 0.47 * sr:
            break
        guard = np.clip((0.47 * sr - fh) / (0.02 * sr), 0, 1)
        ph = 2 * np.pi * np.cumsum(fh) / sr + rng.uniform(0, 2 * np.pi)
        y += amps_fn(h, fh) * guard * np.sin(ph)
    return y


def lowpass_noise(n, lo, hi, seed, sr=F):
    rng = np.random.default_rng(seed)
    w = rng.standard_normal(n)
    W = np.fft.rfft(w)
    f = np.fft.rfftfreq(n, 1 / sr)
    mask = np.exp(-0.5 * (np.log2(np.maximum(f, 1) / np.sqrt(lo * hi)) / (0.5 * np.log2(hi / lo))) ** 2)
    return np.fft.irfft(W * mask, n) / np.sqrt(np.mean(mask ** 2) + 1e-12)


def save(name, source, bp, refs, f0, meta):
    d = os.path.join(ROOT, name)
    os.makedirs(d, exist_ok=True)
    write_wav(os.path.join(d, "source.wav"), source)
    write_curve(os.path.join(d, "curve.csv"), bp, meta.get("gesture", ""))
    for k, v in refs.items():
        write_wav(os.path.join(d, "ref_%s.wav" % k), v)
    if f0 is not None:
        np.save(os.path.join(d, "truth_f0.npy"), f0.astype(np.float32))
    meta = dict(meta, name=name, sample_rate=F, synthetic=True, bend_curve=bp)
    with open(os.path.join(d, "meta.json"), "w") as f:
        json.dump(meta, f, indent=2)
    print("wrote", d)


# --------------------------------------------------------------------------
VIOLIN_BODY = [(280, 4, 0), (460, 6, 2), (540, 6, 1), (1000, 3, -6), (2500, 1.6, 4), (3300, 3, -2), (5000, 2, -10)]


def violin(name, bp, f0=440.0, dur=4.0, vib_start=0.35, seed=1, gesture="", next_notes=()):
    """next_notes: [(time_s, f0_hz), ...] new notes (re-bowed: 40 ms dip, 90 ms re-attack,
    vibrato restarts) played while the bend curve keeps its value."""
    n = int(dur * F)
    t = np.arange(n) / F
    base = np.full(n, f0)
    note_start = np.zeros(n)
    for (tn, fn) in next_notes:
        base[t >= tn] = fn
        note_start[t >= tn] = tn
    vib = 12.0 * np.sin(2 * np.pi * 5.6 * t) * np.clip((t - note_start - vib_start) / 0.4, 0, 1)   # existing vibrato (cents)
    drift = 3.0 * np.sin(2 * np.pi * 0.37 * t + 1)  # slow bow/intonation wander
    f0_inst = base * 2 ** ((vib + drift) / 1200)
    p = curve_samples(bp, n)
    r = 2 ** (p / 12)
    env = envelope(n, 0.09, dur - 0.35, 0.3)
    for (tn, _) in next_notes:   # bow change: short dip, then re-attack
        x = t - tn
        dip = np.where(x < -0.04, 1.0, np.where(x < 0, 1 + x / 0.04 * 0.85, 0.15 + 0.85 * np.sin(0.5 * np.pi * np.clip(x / 0.09, 0, 1)) ** 2))
        env = env * dip
    # bow-pressure shimmer: small slow amplitude wobble common to all harmonics
    shimmer = 1 + 0.04 * np.sin(2 * np.pi * 3.1 * t + 0.4)
    src = lambda h: (1.0 / h) * (1.0 if h % 7 else 0.6)       # bowed Helmholtz-like source slope
    body = lambda f: 10 ** (resonance_db(f, VIOLIN_BODY, -3.0) / 20)
    held = additive(f0_inst, lambda h, fh: src(h) * body(fh), 60, phase_seed=seed)
    natural = additive(f0_inst * r, lambda h, fh: src(h) * body(fh), 60, phase_seed=seed)
    sampled = additive(f0_inst * r, lambda h, fh: src(h) * body(fh / r), 60, phase_seed=seed)
    noise = 0.02 * lowpass_noise(n, 1500, 7000, seed + 10) * shimmer
    k = 0.12 / np.sqrt(np.mean(held[F:2 * F] ** 2))
    mk = lambda x: (k * x * shimmer + noise) * env
    save(name, mk(held), bp, {"natural": mk(natural), "sampled": mk(sampled)}, f0_inst,
         dict(instrument="synthetic bowed string (fixed body resonances, vibrato, bow noise)", f0=f0, gesture=gesture,
              note="ref_natural: harmonics move through a fixed body (the 'Natural' target). "
                   "ref_sampled: the body moves with the harmonics (the 'Sampled' target)."))


def flute(name, bp, f0=587.33, dur=4.0, seed=2, gesture=""):
    n = int(dur * F)
    t = np.arange(n) / F
    vib = 8.0 * np.sin(2 * np.pi * 4.8 * t) * np.clip((t - 0.5) / 0.6, 0, 1)
    f0_inst = f0 * 2 ** (vib / 1200)
    p = curve_samples(bp, n)
    r = 2 ** (p / 12)
    amps = [1.0, 0.32, 0.14, 0.06, 0.035, 0.02, 0.01, 0.006]
    trem = 1 + 0.05 * np.sin(2 * np.pi * 4.8 * t + 0.7)
    a = lambda h, fh: amps[h - 1] if h <= len(amps) else 0.0
    held = additive(f0_inst, a, len(amps), phase_seed=seed)
    bent = additive(f0_inst * r, a, len(amps), phase_seed=seed)
    breath = 0.018 * lowpass_noise(n, 1800, 9000, seed + 5) * (1 + 0.3 * np.sin(2 * np.pi * 0.7 * t))
    env = envelope(n, 0.12, dur - 0.4, 0.35)
    k = 0.1 / np.sqrt(np.mean(held[F:2 * F] ** 2))
    mk = lambda x: (k * x * trem + breath) * env
    save(name, mk(held), bp, {"natural": mk(bent)}, f0_inst,
         dict(instrument="synthetic flute (8 harmonics, vibrato, unbent breath noise)", f0=f0, gesture=gesture,
              note="ref_natural: harmonics bend, breath noise continues unchanged"))


def bass808(name, bp, f0=41.2, dur=3.2, second=1.4, seed=3, gesture=""):
    n = int(dur * F)
    t = np.arange(n) / F
    p = curve_samples(bp, n)
    r = 2 ** (p / 12)

    def voice(t0, rr):
        tt = t - t0
        on = tt >= 0
        ttp = np.maximum(tt, 0)
        f_env = f0 * (1 + 1.2 * np.exp(-ttp / 0.025))       # the patch's own pitch drop
        f_inst = f_env * rr * on
        ph = 2 * np.pi * np.cumsum(f_inst) / F
        amp = np.exp(-ttp / 1.6) * np.clip(ttp / 0.002, 0, 1) * on
        return amp * np.sin(ph)

    def render(rr):
        x = voice(0.0, rr) * (t < second + 0.01) * np.clip((second + 0.01 - t) / 0.01, 0, 1) + voice(second, rr)
        return np.tanh(1.8 * x) / np.tanh(1.8)

    env = envelope(n, 0.001, dur - 0.25, 0.2)
    held = render(np.ones(n)) * env * 0.5
    bent = render(r) * env * 0.5
    f0_truth = np.where(t < second, f0 * (1 + 1.2 * np.exp(-t / 0.025)), f0 * (1 + 1.2 * np.exp(-(t - second) / 0.025)))
    save(name, held, bp, {"natural": bent}, f0_truth,
         dict(instrument="synthetic 808 (sine + own pitch drop + tanh drive, second attack)", f0=f0, gesture=gesture,
              note="ref_natural: the patch's own pitch bend (frequency multiplied before the drive)"))


def guitar(name, bp, dur=3.5, seed=4, gesture=""):
    n = int(dur * F)
    t = np.arange(n) / F
    p = curve_samples(bp, n)
    r = 2 ** (p / 12)
    body = lambda f: 10 ** (resonance_db(f, [(100, 3, 0), (200, 4, 3), (400, 3, 0), (2500, 1, -6)], -4) / 20)

    def note(f0, t0, rr, s):
        tt = np.maximum(t - t0, 0); on = (t >= t0).astype(float)
        a = lambda h, fh: (1 / h) * np.exp(-tt * (0.6 + 0.35 * h)) * body(fh / rr) * on
        return additive(np.full(n, f0) * rr, a, 40, phase_seed=s, inharm=1e-4)

    held = note(164.81, 0.05, 1.0, seed) + note(246.94, 0.07, 1.0, seed + 1)
    bent = note(164.81, 0.05, r, seed) + note(246.94, 0.07, r, seed + 1)
    k = 0.3 / np.max(np.abs(held))
    save(name, held * k, bp, {"natural": bent * k}, None,
         dict(instrument="synthetic plucked double-stop E3+B3 (guard fixture)", gesture=gesture))


def stereo_guard(name, bp, dur=3.0, seed=5, gesture=""):
    n = int(dur * F)
    t = np.arange(n) / F
    p = curve_samples(bp, n)
    r = 2 ** (p / 12)
    saw = lambda h, fh: 1.0 / h * np.exp(-((fh / 6000) ** 2))
    def make(rr):
        L = additive(np.full(n, 220 * 2 ** (-7 / 1200)) * rr, saw, 60, phase_seed=seed)
        R = additive(np.full(n, 220 * 2 ** (7 / 1200)) * rr, saw, 60, phase_seed=seed + 1)
        hard = additive(np.full(n, 330.0) * rr, lambda h, fh: 0.5 / h, 8, phase_seed=seed + 2)
        anti = additive(np.full(n, 110.0) * rr, lambda h, fh: 0.3 / h, 4, phase_seed=seed + 3)
        return np.stack([L + hard + anti, R - anti])
    env = envelope(n, 0.05, dur - 0.3, 0.25)
    held = make(np.ones(n)) * env
    bent = make(r) * env
    k = 0.25 / np.max(np.abs(held))
    save(name, held * k, bp, {"natural": bent * k}, None,
         dict(instrument="synthetic stereo pad: detuned L/R, hard-panned part on L, anti-phase 110 Hz part", gesture=gesture))


def sine(name, bp, f0=440.0, dur=3.0, gesture=""):
    n = int(dur * F)
    t = np.arange(n) / F
    p = curve_samples(bp, n)
    held = 0.5 * np.sin(2 * np.pi * f0 * t)
    bent = 0.5 * np.sin(2 * np.pi * f0 * np.concatenate([[0], np.cumsum(2 ** (p[:-1] / 12))]) / F)
    save(name, held, bp, {"natural": bent}, np.full(n, f0), dict(instrument="sine", f0=f0, gesture=gesture))


def chirp_input(name, bp, dur=3.0, gesture=""):
    """Input that already has its own portamento (220->330 Hz) plus 4 harmonics."""
    n = int(dur * F)
    t = np.arange(n) / F
    f0 = 220 * 2 ** (np.clip((t - 0.8) / 1.0, 0, 1) * 7 / 12)
    p = curve_samples(bp, n)
    r = 2 ** (p / 12)
    a = lambda h, fh: [1, 0.5, 0.3, 0.2][h - 1]
    held = additive(f0, a, 4, phase_seed=9)
    bent = additive(f0 * r, a, 4, phase_seed=9)
    k = 0.3 / np.max(np.abs(held))
    save(name, held * k, bp, {"natural": bent * k}, f0, dict(instrument="harmonic tone with its own portamento", gesture=gesture))


RES_BODY = [(500, 9, 6), (1250, 8, 8), (2100, 10, 5), (3400, 7, 7), (5200, 6, 3)]


def resonant_string(name, bp, f0=220.0, dur=4.0, seed=6, gesture=""):
    """Exact timbre test: steady harmonic source through strong fixed
    resonances, no vibrato or noise, so Natural vs Sampled differ clearly."""
    n = int(dur * F)
    p = curve_samples(bp, n)
    r = 2 ** (p / 12)
    f0_inst = np.full(n, f0)
    src = lambda h: 1.0 / h ** 0.8
    body = lambda f: 10 ** (resonance_db(f, RES_BODY, -2.0) / 20)
    held = additive(f0_inst, lambda h, fh: src(h) * body(fh), 80, phase_seed=seed)
    natural = additive(f0_inst * r, lambda h, fh: src(h) * body(fh), 80, phase_seed=seed)
    sampled = additive(f0_inst * r, lambda h, fh: src(h) * body(fh / r), 80, phase_seed=seed)
    env = envelope(n, 0.05, dur - 0.3, 0.25)
    k = 0.12 / np.sqrt(np.mean(held[F:2 * F] ** 2))
    save(name, held * k * env, bp, {"natural": natural * k * env, "sampled": sampled * k * env}, f0_inst,
         dict(instrument="synthetic resonant string: fixed strong resonances (exact Natural/Sampled references)",
              f0=f0, gesture=gesture))


GESTURES = {
    "resonant": [(0, 0), (0.6, 0), (1.4, 5), (2.4, 5), (2.8, -4), (3.5, -4)],
    # exposed violin A->C slide (+3) during one bow stroke, hold, return to zero
    "violin_up3": [(0, 0), (1.0, 0), (1.4, 3), (2.4, 3), (2.75, 0)],
    "violin_down3": [(0, 0), (1.0, 0), (1.4, -3), (2.4, -3), (2.75, 0)],
    # bend held at +2 across a re-bowed note change (A4 -> C5), then return to zero
    "violin_newnote": [(0, 0), (0.8, 0), (1.1, 2), (3.0, 2), (3.35, 0)],
    "violin_scoop": [(0, 0), (0.9, 0), (0.98, 2), (1.6, 2), (1.6001, 0), (2.2, 0), (2.3, -2), (2.4, 2), (2.5, 0)],
    "flute": [(0, 0), (0.8, 0), (1.1, 2), (1.6, 2), (2.0, 7), (2.7, 7), (3.1, 0)],
    "flute_down": [(0, 0), (0.8, 0), (1.2, -2), (1.8, -2), (2.2, -7), (2.8, -7), (3.2, 0)],
    "808": [(0, 0), (0.5, 0), (0.55, 12), (1.9, 12), (1.98, 0)],
    "808_down": [(0, 0), (0.5, 0), (0.58, -5), (1.9, -5), (1.98, 0)],
    "guitar": [(0, 0), (0.6, 0), (0.9, 2), (2.0, 2), (2.3, 0)],
    "stereo": [(0, 0), (0.6, 0), (1.0, 5), (1.8, 5), (2.1, -2), (2.5, 0)],
    "sine": [(0, 0), (0.5, 0), (0.55, 12), (1.0, 12), (1.08, 0), (1.5, 0), (1.9, -7), (2.3, -7), (2.4, 0)],
    "chirp": [(0, 0), (0.4, 0), (0.6, 4), (2.4, 4), (2.6, 0)],
}

if __name__ == "__main__":
    violin("violin_up3", GESTURES["violin_up3"], gesture="A4, slow +3 over 400 ms, hold, return to 0 over 350 ms")
    violin("violin_down3", GESTURES["violin_down3"], gesture="A4, slow -3 over 400 ms, hold, return")
    violin("violin_newnote", GESTURES["violin_newnote"], dur=4.2, next_notes=[(1.9, 523.25)],
           gesture="A4 then re-bowed C5 at 1.9 s while +2 is held (value holds across the new note), return to 0")
    violin("violin_scoop", GESTURES["violin_scoop"], gesture="fast scoop +2 in 80 ms, abrupt stop to 0, fast reversal -2/+2")
    flute("flute_up", GESTURES["flute"], gesture="D5 soft: +2, then +7, return to 0")
    flute("flute_down", GESTURES["flute_down"], gesture="D5 soft: -2, then -7, return to 0")
    bass808("bass808_up", GESTURES["808"], gesture="41 Hz: 50 ms octave rise, second attack while holding +12, 80 ms fall")
    bass808("bass808_down", GESTURES["808_down"], gesture="41 Hz: -5 st, second attack while holding, return")
    guitar("guitar_doublestop", GESTURES["guitar"], gesture="+2 bend on a double-stop, release")
    stereo_guard("stereo_guard", GESTURES["stereo"], gesture="+5, reversal to -2, return")
    resonant_string("resonant_string", GESTURES["resonant"], gesture="220 Hz through fixed resonances: +5 slow, hold, to -4, hold")
    sine("sine440", GESTURES["sine"], gesture="octave rise in 50 ms, hold, fall, -7 down and back")
    chirp_input("chirp_input", GESTURES["chirp"], gesture="+4 over an input that has its own 220->330 Hz portamento")
