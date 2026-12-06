#include "glide/input_align.h"
#include "glide/fft.h"
#include <algorithm>
#include <cmath>
#include <complex>
#include <cstdio>
#include <numbers>

namespace glide {

namespace {
double medianOf(std::vector<double> v) {
    if (v.empty()) return 0.0;
    const size_t m = v.size() / 2;
    std::nth_element(v.begin(), v.begin() + long(m), v.end());
    return v[m];
}
// normalised error of the best non-negative gain fit: 1 - max(rho, 0)^2
double fitError(const float* l, const float* r, size_t a, size_t b, int lag, bool inv) {
    double sxy = 0, sxx = 0, syy = 0;
    for (size_t i = a; i < b; ++i) {
        const long il = lag > 0 ? long(i) - lag : long(i);
        const long ir = lag < 0 ? long(i) + lag : long(i);
        if (il < 0 || ir < 0) continue;
        const double x = l[il], y = (inv ? -1.0 : 1.0) * r[ir];
        sxy += x * y; sxx += x * x; syy += y * y;
    }
    if (sxx <= 0 || syy <= 0) return 1.0;
    const double rho = sxy / std::sqrt(sxx * syy);
    return std::max(1e-12, 1.0 - std::pow(std::max(rho, 0.0), 2));
}
} // namespace

AlignProposal estimateAlignment(const float* l, const float* r, size_t n, double fs, const AlignEstimatorConfig& cfg) {
    AlignProposal p;
    int N = 4096;
    while (fs > 48000.0 * (N / 4096) * 1.4) N *= 2;
    const int H = N / 2, B = N / 2 + 1;
    const size_t estEnd = n * 2 / 3;
    if (!l || !r || estEnd < size_t(N + 4 * H) || n - estEnd < size_t(N / 2)) { p.reason = "not enough buffered audio (play 1 s of the source)"; return p; }
    const int M = int(std::ceil(cfg.maxLagMs * 1e-3 * fs));
    FFT fft; fft.prepare(N);
    std::vector<double> win(N);
    for (int i = 0; i < N; ++i) win[size_t(i)] = 0.5 - 0.5 * std::cos(2.0 * std::numbers::pi * i / N);
    std::vector<std::complex<double>> XL(N), XR(N), G(N);
    std::vector<double> Sxx(B, 0.0), Syy(B, 0.0);
    std::vector<std::complex<double>> Sxy(B, 0.0);
    const double floorRms = std::pow(10.0, cfg.silenceDb / 20.0);
    std::vector<size_t> frames;
    auto load = [&](size_t a) {
        double el = 0, er = 0;
        for (int i = 0; i < N; ++i) {
            const double w = win[size_t(i)], x = l[a + size_t(i)], y = r[a + size_t(i)];
            XL[size_t(i)] = w * x; XR[size_t(i)] = w * y; el += x * x; er += y * y;
        }
        return std::make_pair(std::sqrt(el / N), std::sqrt(er / N));
    };
    // pass 1: active frames, averaged spectra
    bool anyL = false, anyR = false;
    for (size_t a = 0; a + size_t(N) <= estEnd; a += size_t(H)) {
        const auto [rl, rr] = load(a);
        anyL = anyL || rl >= floorRms; anyR = anyR || rr >= floorRms;
        if (rl < floorRms || rr < floorRms) continue;
        fft.forward(XL.data()); fft.forward(XR.data());
        for (int k = 0; k < B; ++k) {
            Sxx[size_t(k)] += std::norm(XL[size_t(k)]); Syy[size_t(k)] += std::norm(XR[size_t(k)]);
            Sxy[size_t(k)] += XR[size_t(k)] * std::conj(XL[size_t(k)]);
        }
        frames.push_back(a);
    }
    if (!anyL || !anyR) { p.reason = anyL || anyR ? "one channel is silent (hard pan or mono on one side): nothing to align" : "input is silent"; return p; }
    if (frames.size() < size_t(cfg.minWindows)) { p.reason = "too few frames with both channels active"; return p; }
    // informative bins: in band, both channels well above their floors
    const int kLo = std::max(1, int(std::ceil(80.0 * N / fs))), kHi = std::min(B - 1, int(std::floor(std::min(16000.0, 0.45 * fs) * N / fs)));
    double mx = 0, my = 0;
    for (int k = kLo; k <= kHi; ++k) { mx = std::max(mx, Sxx[size_t(k)]); my = std::max(my, Syy[size_t(k)]); }
    std::vector<uint8_t> info(B, 0);
    std::vector<double> coh;
    for (int k = kLo; k <= kHi; ++k)
        if (Sxx[size_t(k)] > 1e-6 * mx && Syy[size_t(k)] > 1e-6 * my) {
            const double c = std::norm(Sxy[size_t(k)]) / (Sxx[size_t(k)] * Syy[size_t(k)] + 1e-300);
            coh.push_back(c);
            info[size_t(k)] = c > 0.5 ? 1 : 0;
        }
    p.coherence = medianOf(coh);
    // broadband occupancy: both channels present in at least three separated octave bands
    const double bands[4][2] = {{125, 250}, {500, 1000}, {2000, 4000}, {8000, 16000}};
    double bx[4] = {}, by[4] = {}, bxm = 0, bym = 0;
    for (int b = 0; b < 4; ++b) {
        for (int k = int(bands[b][0] * N / fs); k <= std::min(B - 1, int(bands[b][1] * N / fs)); ++k) { bx[b] += Sxx[size_t(k)]; by[b] += Syy[size_t(k)]; }
        bxm = std::max(bxm, bx[b]); bym = std::max(bym, by[b]);
    }
    int occupied = 0;
    for (int b = 0; b < 4; ++b) occupied += (bx[b] > 1e-4 * bxm && by[b] > 1e-4 * bym) ? 1 : 0;
    if (occupied < 3) { p.reason = "source is not broadband enough (tonal or band-limited): no reliable alignment"; return p; }
    if (coh.empty() || p.coherence < cfg.minCoherence) {
        char b[160]; std::snprintf(b, sizeof b, "channels are not the same source (coherence %.2f < %.2f): stereo kept as is", p.coherence, cfg.minCoherence);
        p.reason = b; return p;
    }
    // pass 2: per-window phase-transform correlation
    std::vector<double> lags; std::vector<int> signs;
    for (size_t a : frames) {
        load(a);
        fft.forward(XL.data()); fft.forward(XR.data());
        std::fill(G.begin(), G.end(), std::complex<double>(0.0));
        for (int k = 1; k < B; ++k) {
            if (!info[size_t(k)]) continue;
            const std::complex<double> g = XR[size_t(k)] * std::conj(XL[size_t(k)]);
            const std::complex<double> w = g / (std::abs(g) + 1e-300);
            G[size_t(k)] = w;
            if (k < N / 2) G[size_t(N - k)] = std::conj(w);
        }
        fft.inverse(G.data());
        auto at = [&](int lag) { return G[size_t((lag + N) % N)].real(); };
        int best = 0; double bv = 0;
        for (int lag = -M; lag <= M; ++lag) if (std::abs(at(lag)) > bv) { bv = std::abs(at(lag)); best = lag; }
        if (bv <= 0 || best == -M || best == M) continue;   // not an interior maximum: wrap/alias candidate
        double ru = 0;
        for (int lag = -M; lag <= M; ++lag) if (std::abs(lag - best) > 2) ru = std::max(ru, std::abs(at(lag)));
        if (ru >= cfg.runnerUpMax * bv) continue;
        const double y0 = std::abs(at(best - 1)), y1 = bv, y2 = std::abs(at(best + 1));
        const double den = y0 - 2 * y1 + y2;
        double frac = 0.0;
        if (den < -0.05 * y1) frac = std::clamp(0.5 * (y0 - y2) / den, -0.5, 0.5);
        lags.push_back(best + frac);
        signs.push_back(at(best) < 0 ? -1 : 1);
    }
    p.windows = int(lags.size());
    if (p.windows < cfg.minWindows) { p.reason = "no clear single correlation peak (periodic tone, reverb or unrelated sources)"; return p; }
    const double med = medianOf(lags);
    int neg = 0; for (int s : signs) neg += s < 0;
    const int sgn = 2 * neg > p.windows ? -1 : 1;
    for (size_t i = 0; i < lags.size(); ++i) p.consistent += (std::abs(lags[i] - med) <= cfg.lagTolerance && signs[i] == sgn) ? 1 : 0;
    p.lagFrac = med; p.lagMs = 1000.0 * med / fs;
    if (p.consistent < cfg.minWindows || 4 * p.consistent < 3 * p.windows) {
        char b[160]; std::snprintf(b, sizeof b, "lag/polarity not consistent across windows (%d of %d agree)", p.consistent, p.windows);
        p.reason = b; return p;
    }
    p.setting.lag = int(std::lround(med));
    p.setting.invertR = sgn < 0;
    if (!p.setting.active()) {
        p.alreadyAligned = true;
        char b[160]; std::snprintf(b, sizeof b, "channels already aligned (lag %.2f samples, same polarity): nothing to repair", med);
        p.reason = b; return p;
    }
    // held-out validation on the last third
    const double e0 = fitError(l, r, estEnd, n, 0, false), e1 = fitError(l, r, estEnd, n, p.setting.lag, p.setting.invertR);
    p.improveDb = 10.0 * std::log10(e0 / e1);
    if (p.improveDb < cfg.minImproveDb) {
        char b[200]; std::snprintf(b, sizeof b, "repair would improve the held-out match by only %.1f dB (< %.0f dB; lag %.2f samples): no proposal",
                                   p.improveDb, cfg.minImproveDb, med);
        p.reason = b; return p;
    }
    p.ok = true;
    p.reason = describeAlignment(p.setting, fs);
    return p;
}

std::string describeAlignment(const AlignSetting& s, double fs) {
    if (!s.active()) return "Preserve (input unchanged)";
    char b[160];
    std::string t;
    if (s.lag != 0) {
        std::snprintf(b, sizeof b, "%s %.3f ms (%d samples) late", s.lag > 0 ? "R" : "L", 1000.0 * std::abs(s.lag) / fs, std::abs(s.lag));
        t = b;
    }
    if (s.invertR) t += t.empty() ? "R polarity inverted" : ", R polarity inverted";
    return t;
}

void InputAligner::prepare(double fs, int maxLag) {
    len_ = std::max(1, maxLag) + 1;
    for (auto& r : ring_) r.assign(size_t(len_), 0.0);
    fadeLen_ = std::max(16, int(0.020 * fs));
    reset();
}

void InputAligner::reset() {
    for (auto& r : ring_) std::fill(r.begin(), r.end(), 0.0);
    pos_ = 0; fade_ = 0; prev_ = cur_;
}

void InputAligner::setTarget(const AlignSetting& s) noexcept {
    AlignSetting t = s;
    t.lag = std::clamp(t.lag, -(len_ - 1), len_ - 1);
    if (t == cur_) return;
    prev_ = cur_; cur_ = t; fade_ = fadeLen_;
}

double InputAligner::read(int ch, const AlignSetting& s, int64_t i) const noexcept {
    int d = 0;
    if (ch == 0 && s.lag > 0) d = s.lag;
    if (ch == 1 && s.lag < 0) d = -s.lag;
    const double v = ring_[ch][size_t((i - d + int64_t(len_) * 4) % len_)];
    return (ch == 1 && s.invertR) ? -v : v;
}

void InputAligner::process(double* l, double* r, int n) noexcept {
    double* io[2] = {l, r};
    for (int i = 0; i < n; ++i, ++pos_) {
        const size_t w = size_t(pos_ % len_);
        ring_[0][w] = l[i]; ring_[1][w] = r[i];
        for (int c = 0; c < 2; ++c) {
            double y = read(c, cur_, pos_);
            if (fade_ > 0) {
                const double g = 0.5 - 0.5 * std::cos(std::numbers::pi * double(fadeLen_ - fade_) / fadeLen_);
                y = g * y + (1.0 - g) * read(c, prev_, pos_);
            }
            io[c][i] = y;
        }
        if (fade_ > 0) --fade_;
    }
}

} // namespace glide
