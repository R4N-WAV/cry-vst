#!/usr/bin/env python3
"""Cry listening test: a held note, automated by Cry's PITCH lane into a finger slide.

    python3 tools/make_cry_listening.py [--plugin build-plugin/VST3/Release/Cry.vst3]
                                         [--render build-plugin/bin/Release/cry_render] [--out listening/cry]

For every item it writes into listening/cry/<item>/:
  00_dry.wav                     the held note, as recorded (Cry's input)
  01_cry_formant_follow.wav      through the real Cry.vst3, PITCH automated, FORMANT = FOLLOW (default)
  02_cry_formant_hold.wav        same, FORMANT = HOLD
  03_reference_played_slide.wav  the synthesiser itself playing the slide (see README: what it is)
  pitch_curve.csv                the automation lane (seconds, semitones)
All files of one item are sample-aligned and normalised together to -20 LUFS (BS.1770), 48 kHz 24-bit.

The violin and the sine are SYNTHETIC (tools/fixtures.py); no performed recording is used.
"""
import argparse
import json
import os
import subprocess
import sys
import tempfile

import numpy as np

sys.path.insert(0, os.path.dirname(__file__))
import fixtures  # noqa: E402
from make_listening_pack import integrated_lufs  # noqa: E402

ROOT = os.path.normpath(os.path.join(os.path.dirname(__file__), ".."))
F = fixtures.F
TARGET_LUFS, PEAK_CEIL = -20.0, -1.0


def slide_curve(moves, step=0.004):
    """moves: [(start_s, duration_s, to_semitones), ...] from 0 st. Each slide follows the S-shape of a
    finger shift (slow off the note, fastest in the middle, easing onto the target), sampled every 4 ms."""
    bp, cur = [(0.0, 0.0)], 0.0
    for t0, d, to in moves:
        bp.append((t0, cur))
        n = max(2, int(round(d / step)))
        for i in range(1, n + 1):
            x = i / n
            bp.append((t0 + d * x, cur + (to - cur) * (1 - np.cos(np.pi * x)) / 2))
        cur = to
    return bp


def vibrato_curve(t0, dur, depth, rate, then=()):
    """Automated vibrato (+-depth st at rate Hz) from t0 for dur, then optional slides."""
    bp = [(0.0, 0.0), (t0, 0.0)]
    for i in range(1, int(dur / 0.004) + 1):
        t = i * 0.004
        fade = min(1.0, t / 0.3, (dur - t) / 0.3)
        bp.append((t0 + t, depth * fade * np.sin(2 * np.pi * rate * t)))
    if then:
        bp += slide_curve(then)[1:]
    return bp


ITEMS = [
    # name, instrument, duration, curve, what to listen for
    ("01_violin_slide_up_whole_step", "violin", 5.5, slide_curve([(1.6, 0.18, 2.0), (3.8, 0.18, 0.0)]),
     "A4 held. At 1.6 s the finger slides up a whole step to B4 (180 ms), holds, and slides back at 3.8 s."),
    ("02_violin_shift_up_a_fourth", "violin", 5.5, slide_curve([(1.5, 0.32, 5.0), (4.0, 0.3, 0.0)]),
     "A4 held. At 1.5 s a slow, expressive shift up a fourth to D5 (320 ms), the kind a player audibly glides through; back at 4.0 s."),
    ("03_violin_slide_down_minor_third", "violin", 5.0, slide_curve([(1.5, 0.22, -3.0), (3.6, 0.2, 0.0)]),
     "A4 held. At 1.5 s a slide down a minor third to F#4 (220 ms); back up at 3.6 s."),
    ("04_violin_melody_with_slides", "violin", 7.5,
     slide_curve([(0.9, 0.14, 2.0), (1.7, 0.12, 3.0), (2.5, 0.26, 7.0), (3.7, 0.16, 5.0), (4.6, 0.12, 3.0),
                  (5.4, 0.3, 0.0)]),
     "One bowed A4 turned into a little melody: A, B, C, E, D, C, A, connected by finger slides of 120 to 300 ms."),
    ("05_sine_slow_octave_glide", "sine", 6.0, slide_curve([(1.0, 2.0, 12.0), (4.0, 1.5, 0.0)]),
     "440 Hz sine. A slow two-second glide up an octave, hold, then 1.5 s back down."),
    ("06_sine_fast_slides", "sine", 5.0, slide_curve([(0.8, 0.08, 7.0), (1.8, 0.12, -5.0), (2.9, 0.06, 0.0),
                                                       (3.6, 0.2, 12.0)]),
     "440 Hz sine. Quick slides: +7 in 80 ms, down to -5 in 120 ms, back to 0 in 60 ms, then +12 in 200 ms."),
    ("07_sine_automated_vibrato", "sine", 5.0, vibrato_curve(0.8, 2.2, 0.5, 5.5, then=[(3.4, 0.3, 4.0)]),
     "440 Hz sine. Vibrato drawn on the PITCH lane (+-0.5 st at 5.5 Hz), then a slide up a major third."),
]


def synth(kind, dur, bp, tmp):
    """Returns (dry, reference) from the fixture synthesisers, with the bend played inside the instrument."""
    fixtures.ROOT = tmp
    name = "x"
    if kind == "violin":
        fixtures.violin(name, bp, f0=440.0, dur=dur, seed=11)
    else:
        fixtures.sine(name, bp, f0=440.0, dur=dur)
    d = os.path.join(tmp, name)
    return fixtures.read_wav(os.path.join(d, "source.wav")), fixtures.read_wav(os.path.join(d, "ref_natural.wav"))


def mono(x):
    x = np.asarray(x[0] if isinstance(x, tuple) else x, dtype=np.float64)
    return x if x.ndim == 1 else x[0]


def write24(path, x):
    import wave
    y = np.clip(np.round(x * 8388607.0), -8388608, 8388607).astype(np.int32)
    b = np.zeros((len(y), 3), np.uint8)
    b[:, 0], b[:, 1], b[:, 2] = y & 255, (y >> 8) & 255, (y >> 16) & 255
    with wave.open(path, "wb") as w:
        w.setnchannels(1); w.setsampwidth(3); w.setframerate(F); w.writeframes(b.tobytes())


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--plugin", default=os.path.join(ROOT, "build-plugin/VST3/Release/Cry.vst3"))
    ap.add_argument("--render", default=os.path.join(ROOT, "build-plugin/bin/Release/cry_render"))
    ap.add_argument("--out", default=os.path.join(ROOT, "listening/cry"))
    a = ap.parse_args()
    index = []
    with tempfile.TemporaryDirectory() as tmp:
        for name, kind, dur, bp, what in ITEMS:
            d = os.path.join(a.out, name)
            os.makedirs(d, exist_ok=True)
            dry, ref = synth(kind, dur, bp, tmp)
            dry, ref = mono(dry), mono(ref)
            src = os.path.join(tmp, "dry.wav")
            fixtures.write_wav(src, dry)
            curve = os.path.join(d, "pitch_curve.csv")
            fixtures.write_curve(curve, bp, "Cry PITCH lane")
            files = {"00_dry": dry}
            for formant in ("follow", "hold"):
                o = os.path.join(tmp, "cry_%s.wav" % formant)
                r = subprocess.run([a.render, a.plugin, src, o, curve, formant], capture_output=True, text=True)
                if r.returncode:
                    sys.exit(r.stdout + r.stderr)
                files["0%d_cry_formant_%s" % (1 if formant == "follow" else 2, formant)] = mono(fixtures.read_wav(o))
            files["03_reference_played_slide"] = ref
            # one gain per file to -20 LUFS, then the whole item lowered together if a peak would pass -1 dBFS
            g = {k: 10 ** ((TARGET_LUFS - integrated_lufs(v, F)) / 20) for k, v in files.items()}
            peak = max(np.max(np.abs(v)) * g[k] for k, v in files.items())
            trim = min(1.0, 10 ** (PEAK_CEIL / 20) / peak)
            for k, v in files.items():
                write24(os.path.join(d, k + ".wav"), v * g[k] * trim)
            index.append({"item": name, "instrument": kind, "seconds": dur, "listen_for": what})
            print("wrote", d)
    with open(os.path.join(a.out, "items.json"), "w") as f:
        json.dump(index, f, indent=2)


main()
