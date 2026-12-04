#!/usr/bin/env python3
"""plot_compare.py FIXTURE RENDERDIR cand1,cand2 t0 t1 out.png  - waveform, sub envelope, spectrogram."""
import sys, os
sys.path.insert(0, os.path.dirname(__file__))
import numpy as np, matplotlib; matplotlib.use('Agg'); import matplotlib.pyplot as plt
from fixtures import read_wav
import glide_metrics as gm
fx, rd, cands, t0, t1, out = sys.argv[1], sys.argv[2], sys.argv[3].split(','), float(sys.argv[4]), float(sys.argv[5]), sys.argv[6]
ref, _ = read_wav(f'fixtures/{fx}/ref_natural.wav')
sigs = [('ref', ref[0])] + [(c, read_wav(f'{rd}/{fx}__{c}.wav')[0][0]) for c in cands]
fig, ax = plt.subplots(2 + len(sigs), 1, figsize=(13, 3 + 2.2 * (len(sigs) + 1)))
t = np.arange(len(ref[0])) / 48000
a, b = int(t0 * 48000), int(t1 * 48000)
for name, x in sigs:
    ax[0].plot(t[a:b], x[a:b], lw=0.6, label=name)
    e = gm.envelope_db(x[a:b], hop=120, n=480); ax[1].plot(t0 + np.arange(len(e)) * 120 / 48000, e, lw=0.8, label=name)
ax[0].legend(); ax[1].legend(); ax[1].set_ylabel('dB (10 ms rms)')
for i, (name, x) in enumerate(sigs):
    ax[2 + i].specgram(x[a:b], NFFT=2048, Fs=48000, noverlap=2048 - 128, cmap='magma', vmin=-140)
    ax[2 + i].set_ylim(0, 3000 if 'bass' not in fx else 600); ax[2 + i].set_title(name, fontsize=9)
plt.tight_layout(); plt.savefig(out, dpi=72)
