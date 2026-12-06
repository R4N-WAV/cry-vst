#!/usr/bin/env python3
"""Pack Appendix E (single analytic grain, octave down, N=2048, F=48 kHz) reproduced, plus Cry's existing kernel.

Methods, all on the same Hann-windowed analytic partial and the same frame-centre phase convention:
  truncated DFT kernel (K taps)      - pack, first approximation
  Hann-weighted least-squares (K)    - pack, second approximation (offline QR fit of K integer shifts)
  Cry v1.1.0 shared kernel (M terms) - the engine's actual method: integer bin shift s = round(d) (exact, a pure
                                       spectral relabel) times a Chebyshev series of the residual phasor
                                       rho(l) = exp(i 2 pi (d - s) l / N), interpolated at M Chebyshev nodes over the
                                       grain (what SpectralEngine::synthesizeShared does per region and piece)
Error: 10 log10(sum |candidate - oracle|^2 / sum |oracle|^2), oracle = direct time-domain modulation.
Cost per populated bin: K scatter contributions (pack) vs M accumulations into M shared spectra (Cry; the M
inverse transforms are shared by every region of the grain).
"""
import numpy as np

N, F = 2048, 48000
l = np.arange(N)
c = (N - 1) / 2
w = .5 - .5 * np.cos(2 * np.pi * l / N)


def err(y, ref):
    return 10 * np.log10(max(1e-32, np.vdot(y - ref, y - ref).real / np.vdot(ref, ref).real))


def truncated(z, d, taps):
    k = np.arange(N)
    source = np.fft.fft(z)
    out = np.zeros_like(source)
    base = int(np.floor(d))
    for j in range(-(taps // 2) + 1, taps // 2 + 1):
        offset = base + j
        v = d - offset
        kernel = np.exp(1j * np.pi * v * (N - 1) / N) * np.sinc(v) / np.sinc(v / N)
        out[(k + offset) % N] += kernel * source
    return np.fft.ifft(out) * np.exp(-2j * np.pi * d * c / N)


def hann_fit(z, d, taps):
    m = int(np.floor(d)) + np.arange(-(taps // 2) + 1, taps // 2 + 1)
    basis = np.exp(2j * np.pi * np.outer(l / N, m))
    wanted = np.exp(2j * np.pi * d * l / N)
    coeff = np.linalg.lstsq(w[:, None] * basis, w * wanted, rcond=1e-12)[0]
    return z * (basis @ coeff) * np.exp(-2j * np.pi * d * c / N)


def cry_kernel(z, d, M):
    s = int(np.round(d))
    # exact integer relabel: IFFT(shift(FFT(z), s)) = z * exp(i 2 pi s l / N)
    shifted = np.fft.ifft(np.roll(np.fft.fft(z), s))
    rho = lambda x: np.exp(2j * np.pi * (d - s) * x / N)
    # Chebyshev interpolation on [0, N) at M nodes (rounded to samples, as the engine does)
    mid, hw = (N - 1) / 2, N / 2
    nodes = np.clip(np.round(mid + np.cos(np.pi * (np.arange(M) + 0.5) / M) * hw), 0, N - 1)
    xs = (nodes - mid) / hw
    T = np.polynomial.chebyshev.chebvander(xs, M - 1)
    coef = np.linalg.solve(T, rho(nodes))
    approx = np.polynomial.chebyshev.chebvander((l - mid) / hw, M - 1) @ coef
    return shifted * approx * np.exp(-2j * np.pi * d * c / N)


rows = []
for freq in (440.0, 1931.25):
    z = w * np.exp(2j * np.pi * freq * (l - c) / F)
    d = -.5 * freq * N / F
    target = z * np.exp(2j * np.pi * d * (l - c) / N)
    for K in (4, 8, 16, 32):
        rows.append((freq, d, "truncated DFT", K, err(truncated(z, d, K), target)))
        rows.append((freq, d, "Hann-weighted fit", K, err(hann_fit(z, d, K), target)))
        rows.append((freq, d, "Cry shared kernel (Chebyshev)", K, err(cry_kernel(z, d, K), target)))
print("| Partial | Method | 4 | 8 | 16 | 32 |")
print("|---|---|---:|---:|---:|---:|")
for freq in (440.0, 1931.25):
    for meth in ("truncated DFT", "Hann-weighted fit", "Cry shared kernel (Chebyshev)"):
        vals = [r[4] for r in rows if r[0] == freq and r[2] == meth]
        print("| %.2f Hz | %s | %s |" % (freq, meth, " | ".join("%.2f" % v for v in vals)))
