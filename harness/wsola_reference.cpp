#include "wsola_reference.h"
#include <algorithm>
#include <cmath>
#include <numbers>

namespace glide {

void renderWsola(const WavData& in, const std::vector<double>& pitchSt, const WsolaParams& P, WavData& out) {
    const size_t len = in.frames();
    const int nch = int(in.ch.size());
    const int N = P.frame, Hs = N / 2;
    // monotone intermediate coordinate v[n] = sum_{k<n} r[k]
    std::vector<double> v(len + 1, 0.0), r(len);
    for (size_t n = 0; n < len; ++n) { r[n] = std::exp2(pitchSt[n] / 12.0); v[n + 1] = v[n] + r[n]; }
    const double V = v[len];
    auto invV = [&](double tau) {  // source time for intermediate time tau (piecewise linear)
        if (tau <= 0) return tau;
        if (tau >= V) return double(len) + (tau - V);
        size_t k = size_t(std::upper_bound(v.begin(), v.end(), tau) - v.begin()) - 1;
        return double(k) + (tau - v[k]) / (v[k + 1] - v[k]);
    };
    auto X = [&](int c, long long i) { return (i >= 0 && size_t(i) < len) ? in.ch[c][size_t(i)] : 0.0; };
    std::vector<double> win(N);
    for (int j = 0; j < N; ++j) win[j] = 0.5 - 0.5 * std::cos(2.0 * std::numbers::pi * j / N);  // periodic Hann, hop N/2 -> sums to 1
    const size_t U = size_t(std::ceil(V)) + 2 * N;
    std::vector<std::vector<double>> u(nch, std::vector<double>(U, 0.0));
    long long prevStart = -(1LL << 40);
    const double silence = std::pow(10.0, P.silenceDb / 10.0) * N;
    for (long long k = -1;; ++k) {
        const double tau = double(k * Hs);       // frame start in intermediate time
        if (tau > V + N) break;
        // nominal source position of the frame start (frame centred mapping)
        const double centre = invV(tau + N / 2.0);
        long long nominal = llround(centre - N / 2.0);
        long long best = nominal;
        if (prevStart > -(1LL << 39)) {
            const long long natural = prevStart + Hs;  // natural continuation of the previous segment
            double refE = 0.0;
            for (int c = 0; c < nch; ++c) for (int j = 0; j < N; ++j) refE += X(c, natural + j) * X(c, natural + j);
            if (refE > silence) {
                double bestScore = -1e300;
                for (long long d = -P.searchRadius; d <= P.searchRadius; ++d) {
                    double num = 0.0, e = 0.0;
                    const long long s = nominal + d;
                    for (int c = 0; c < nch; ++c)
                        for (int j = 0; j < N; j += 2) {   // decimated correlation, shared across channels
                            const double a = X(c, natural + j) * win[j], b = X(c, s + j) * win[j];
                            num += a * b; e += b * b;
                        }
                    const double score = e > 0 ? num / std::sqrt(e) : -1e300;
                    if (score > bestScore) { bestScore = score; best = s; }
                }
            }
        }
        prevStart = best;
        for (int c = 0; c < nch; ++c)
            for (int j = 0; j < N; ++j) {
                const long long o = k * Hs + j;
                if (o < 0 || size_t(o) >= U) continue;
                u[c][size_t(o)] += X(c, best + j) * win[j];
            }
    }
    // bandlimited read y[n] = u(v[n]) with anti-alias cutoff min(1, 1/r)
    out.sampleRate = in.sampleRate;
    out.ch.assign(nch, std::vector<double>(len, 0.0));
    const int Z = P.sincZeros;
    for (size_t n = 0; n < len; ++n) {
        const double pos = v[n];
        const double fc = std::min(1.0, 1.0 / r[n]);
        const int half = int(std::ceil(Z / fc));
        const long long i0 = (long long)std::floor(pos);
        for (int c = 0; c < nch; ++c) {
            double acc = 0.0, wsum = 0.0;
            for (long long i = i0 - half + 1; i <= i0 + half; ++i) {
                const double x = pos - double(i);
                const double t = x * fc;
                const double sinc = std::abs(t) < 1e-12 ? 1.0 : std::sin(std::numbers::pi * t) / (std::numbers::pi * t);
                const double wx = x / (half + 1.0);
                const double w = std::abs(wx) >= 1.0 ? 0.0 : 0.5 + 0.5 * std::cos(std::numbers::pi * wx);
                const double kk = fc * sinc * w;
                wsum += kk;
                if (i >= 0 && size_t(i) < U) acc += u[c][size_t(i)] * kk;
            }
            out.ch[c][n] = wsum != 0.0 ? acc / wsum * 1.0 : 0.0;
        }
    }
}

}
